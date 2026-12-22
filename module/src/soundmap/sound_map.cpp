#include "sound_map.h"

#include "../engine/coords.h"

#include <windows.h>
#include <compressapi.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

#pragma comment( lib, "Cabinet.lib" )

namespace pbs::soundmap
{
    namespace
    {
        constexpr uint32_t kPackMagic = 0x5A534250;   // "PBSZ": a compressed payload follows
        // The most a loaded grid may take: real bakes are tens to a few hundred MB, so more means a
        // damaged or hostile file (a shared bake), refused before it takes the game's memory.
        constexpr uint64_t kMaxLoadedGridBytes = uint64_t( 2 ) << 30;
        // The most cubes a grid has along one side: a 65,536-unit map at 4-unit cubes, past any real
        // bake (gm_boreas at Ultra's 12: 2,704). A side near INT_MAX would wrap the brick and coarse
        // counts (nx + kBrick - 1) and throw out of Allocate, on the load's worker (review 2026-11-23).
        constexpr int kMaxGridSide = 1 << 16;

        // Little-endian binary writer/reader for the payload.
        struct Writer
        {
            std::vector<uint8_t>& out;
            template <typename T> void Put( const T& v )
            {
                const size_t at = out.size();
                out.resize( at + sizeof( T ) );
                std::memcpy( out.data() + at, &v, sizeof( T ) );
            }
            void PutVec( Vec3 v ) { Put( v.x ); Put( v.y ); Put( v.z ); }
            void PutString( const std::string& s ) { Put( uint32_t( s.size() ) ); out.insert( out.end(), s.begin(), s.end() ); }
            void PutVarint( uint64_t v )
            {
                while ( v >= 0x80 ) { out.push_back( uint8_t( v | 0x80 ) ); v >>= 7; }
                out.push_back( uint8_t( v ) );
            }
        };

        // A record: its length, then its fields. Fields added later go at the end; a reader of an
        // older, shorter record leaves them at their defaults (Reader::More).
        struct Record
        {
            Writer& w;
            size_t at;
            explicit Record( Writer& writer ) : w( writer ), at( writer.out.size() ) { w.Put( uint32_t( 0 ) ); }
            ~Record()
            {
                const uint32_t n = uint32_t( w.out.size() - at - sizeof( uint32_t ) );
                std::memcpy( w.out.data() + at, &n, sizeof( n ) );
            }
        };

        struct Reader
        {
            const uint8_t* data = nullptr;
            size_t size = 0;
            size_t at = 0;
            bool ok = true;
            Reader( const uint8_t* d, size_t n ) : data( d ), size( n ) {}
            explicit Reader( const std::vector<uint8_t>& in ) : data( in.data() ), size( in.size() ) {}
            template <typename T> void Get( T& v )
            {
                if ( !ok || at + sizeof( T ) > size ) { ok = false; v = T{}; return; }
                std::memcpy( &v, data + at, sizeof( T ) );
                at += sizeof( T );
            }
            void GetVec( Vec3& v ) { Get( v.x ); Get( v.y ); Get( v.z ); }
            void GetString( std::string& s )
            {
                uint32_t n = 0;
                Get( n );
                if ( !ok || n > 4096 || at + n > size ) { ok = false; return; }
                s.assign( reinterpret_cast<const char*>( data + at ), n );
                at += n;
            }
            uint64_t GetVarint()
            {
                uint64_t v = 0;
                for ( int shift = 0; shift < 64; shift += 7 )
                {
                    uint8_t b = 0;
                    Get( b );
                    if ( !ok ) return 0;
                    v |= uint64_t( b & 0x7F ) << shift;
                    if ( !( b & 0x80 ) ) return v;
                }
                ok = false;
                return 0;
            }
            // Fields left in the current record (one written by a newer PBS can hold more).
            bool More() const { return ok && at < size; }
            // The next record, as a reader of its own; this one moves past it.
            Reader Next()
            {
                uint32_t n = 0;
                Get( n );
                if ( !ok || at + n > size ) { ok = false; Reader bad( nullptr, 0 ); bad.ok = false; return bad; }
                Reader r( data + at, n );
                at += n;
                return r;
            }
        };

        bool Finite( Vec3 v ) { return std::isfinite( v.x ) && std::isfinite( v.y ) && std::isfinite( v.z ); }
    }

    //
    // The grid.
    //
    void SoundMap::Allocate( float voxelSize, Vec3 gridOrigin, int sizeX, int sizeY, int sizeZ )
    {
        voxel = voxelSize;
        origin = gridOrigin;
        nx = sizeX;
        ny = sizeY;
        nz = sizeZ;
        bx = ( nx + kBrick - 1 ) / kBrick;
        by = ( ny + kBrick - 1 ) / kBrick;
        bz = ( nz + kBrick - 1 ) / kBrick;
        sx = ( bx + kSuper - 1 ) / kSuper;
        sy = ( by + kSuper - 1 ) / kSuper;
        sz = ( bz + kSuper - 1 ) / kSuper;
        m_top.assign( size_t( sx ) * sy * sz, -1 );
        m_mid.clear();
        m_bricks.clear();
        coarseScale = 0;
        m_coarse.reset();
        m_zone.clear();
    }

    int32_t SoundMap::EntryAt( int bxi, int byi, int bzi ) const
    {
        const int32_t t = m_top[ size_t( bxi / kSuper ) + size_t( sx ) * ( size_t( byi / kSuper ) + size_t( sy ) * size_t( bzi / kSuper ) ) ];
        if ( t < 0 ) return -1;
        return m_mid[ size_t( t ) + size_t( bxi % kSuper ) + kSuper * ( size_t( byi % kSuper ) + kSuper * size_t( bzi % kSuper ) ) ];
    }

    int32_t* SoundMap::Entry( int bxi, int byi, int bzi, bool create )
    {
        int32_t& t = m_top[ size_t( bxi / kSuper ) + size_t( sx ) * ( size_t( byi / kSuper ) + size_t( sy ) * size_t( bzi / kSuper ) ) ];
        if ( t < 0 )
        {
            if ( !create ) return nullptr;
            t = int32_t( m_mid.size() );
            m_mid.resize( m_mid.size() + kSuper * kSuper * kSuper, -1 );
        }
        return &m_mid[ size_t( t ) + size_t( bxi % kSuper ) + kSuper * ( size_t( byi % kSuper ) + kSuper * size_t( bzi % kSuper ) ) ];
    }

    uint16_t SoundMap::VoxelRegion( int x, int y, int z ) const
    {
        if ( x < 0 || y < 0 || z < 0 || x >= nx || y >= ny || z >= nz ) return 0;
        if ( m_coarse ) return VoxelRegionZoned( x, y, z );   // Ultra (round 13)
        const int32_t e = EntryAt( x / kBrick, y / kBrick, z / kBrick );
        if ( e < 0 ) return uint16_t( -( e + 1 ) );   // one room for the whole brick (-1: no air)
        return m_bricks[ size_t( e ) * kBrickVoxels + size_t( x % kBrick ) + kBrick * ( size_t( y % kBrick ) + kBrick * size_t( z % kBrick ) ) ];
    }

    void SoundMap::SetVoxelRegion( int x, int y, int z, uint16_t id )
    {
        if ( x < 0 || y < 0 || z < 0 || x >= nx || y >= ny || z >= nz ) return;
        int32_t* e = Entry( x / kBrick, y / kBrick, z / kBrick, id != 0 );
        if ( !e ) return;
        if ( *e < 0 )
        {
            const uint16_t all = uint16_t( -( *e + 1 ) );
            if ( all == id ) return;
            *e = int32_t( m_bricks.size() / kBrickVoxels );
            m_bricks.resize( m_bricks.size() + kBrickVoxels, all );
        }
        m_bricks[ size_t( *e ) * kBrickVoxels + size_t( x % kBrick ) + kBrick * ( size_t( y % kBrick ) + kBrick * size_t( z % kBrick ) ) ] = id;
    }

    void SoundMap::PutBrick( int bxi, int byi, int bzi, const uint16_t* v )
    {
        bool uniform = true;
        for ( int i = 1; i < kBrickVoxels && uniform; i++ ) uniform = v[ i ] == v[ 0 ];
        if ( uniform && v[ 0 ] == 0 ) return;
        int32_t* e = Entry( bxi, byi, bzi, true );
        if ( uniform ) { *e = -( int32_t( v[ 0 ] ) + 1 ); return; }
        *e = int32_t( m_bricks.size() / kBrickVoxels );
        m_bricks.insert( m_bricks.end(), v, v + kBrickVoxels );
    }

    void SoundMap::Compact()
    {
        // Each stored brick's entry (every brick has exactly one: SetVoxelRegion and PutBrick make
        // them so); then, in brick order, a brick of one room becomes its entry, and the others move
        // down over the gaps (in place: no second copy of the grid).
        const size_t count = m_bricks.size() / kBrickVoxels;
        std::vector<int32_t*> owner( count, nullptr );
        for ( int32_t& e : m_mid )
            if ( e >= 0 && size_t( e ) < count ) owner[ size_t( e ) ] = &e;
        size_t kept = 0;
        for ( size_t b = 0; b < count; b++ )
        {
            if ( !owner[ b ] ) continue;   // not reachable (never happens)
            const uint16_t* v = m_bricks.data() + b * kBrickVoxels;
            bool uniform = true;
            for ( int i = 1; i < kBrickVoxels && uniform; i++ ) uniform = v[ i ] == v[ 0 ];
            if ( uniform ) { *owner[ b ] = -( int32_t( v[ 0 ] ) + 1 ); continue; }
            if ( kept != b ) std::memmove( m_bricks.data() + kept * kBrickVoxels, v, kBrickVoxels * sizeof( uint16_t ) );
            *owner[ b ] = int32_t( kept++ );
        }
        m_bricks.resize( kept * kBrickVoxels );
        m_bricks.shrink_to_fit();
        // Superbricks with no air left are dropped. Their blocks lie in m_mid in the order they were
        // made, not in grid order, so they move down in the order they lie (a block never lands on
        // one not yet moved).
        constexpr size_t kBlock = size_t( kSuper ) * kSuper * kSuper;
        std::vector<int32_t*> order;
        for ( int32_t& t : m_top )
            if ( t >= 0 ) order.push_back( &t );
        std::sort( order.begin(), order.end(), []( const int32_t* a, const int32_t* b ) { return *a < *b; } );
        size_t keptBlocks = 0;
        for ( int32_t* t : order )
        {
            const int32_t* block = m_mid.data() + size_t( *t );
            bool empty = true;
            for ( size_t i = 0; i < kBlock && empty; i++ ) empty = block[ i ] == -1;
            if ( empty ) { *t = -1; continue; }
            if ( size_t( *t ) != keptBlocks * kBlock ) std::memmove( m_mid.data() + keptBlocks * kBlock, block, kBlock * sizeof( int32_t ) );
            *t = int32_t( keptBlocks++ * kBlock );
        }
        m_mid.resize( keptBlocks * kBlock );
        m_mid.shrink_to_fit();
        if ( m_coarse ) m_coarse->Compact();   // Ultra's coarse level (round 13)
    }

    int SoundMap::RegionAt( Vec3 p, int search ) const
    {
        if ( regions.empty() || voxel <= 0.0f ) return -1;
        const int x = int( std::floor( ( p.x - origin.x ) / voxel ) );
        const int y = int( std::floor( ( p.y - origin.y ) / voxel ) );
        const int z = int( std::floor( ( p.z - origin.z ) / voxel ) );
        if ( const uint16_t id = VoxelRegion( x, y, z ) ) return int( id ) - 1;
        // Inside a wall, prop or a voxel the bake counted as solid: the nearest air around it, by
        // true (Euclidean) distance, not by which shell or direction we happened to scan first
        // (round 11, directions.md 4b). Ties go to the lower region id, so it is deterministic.
        int best = -1;
        float bestD2 = 1e30f;
        for ( int dz = -search; dz <= search; dz++ )
            for ( int dy = -search; dy <= search; dy++ )
                for ( int dx = -search; dx <= search; dx++ )
                {
                    const uint16_t id = VoxelRegion( x + dx, y + dy, z + dz );
                    if ( !id ) continue;
                    const float d2 = float( dx * dx + dy * dy + dz * dz );
                    if ( d2 < bestD2 || ( d2 == bestD2 && int( id ) - 1 < best ) ) { bestD2 = d2; best = int( id ) - 1; }
                }
        // Ultra (round 13): where the coarse grid answers (the open air out of the zones), as far round
        // as a bake at the coarse size looks, `search` coarse cubes. A point in a coarse cube the bake
        // counted as solid (the ground under open air) is a coarse cube from the air above it, more
        // than `search` fine cubes when it lies low in that cube (review 2026-11-23).
        if ( best < 0 && m_coarse && CoarseAnswers( x, y, z ) )
        {
            const int k = coarseScale;
            for ( int dz = -search; dz <= search; dz++ )
                for ( int dy = -search; dy <= search; dy++ )
                    for ( int dx = -search; dx <= search; dx++ )
                    {
                        const uint16_t id = VoxelRegion( x + dx * k, y + dy * k, z + dz * k );
                        if ( !id ) continue;
                        const float d2 = float( dx * dx + dy * dy + dz * dz );
                        if ( d2 < bestD2 || ( d2 == bestD2 && int( id ) - 1 < best ) ) { bestD2 = d2; best = int( id ) - 1; }
                    }
        }
        return best;
    }

    bool SoundMap::CoarseAnswers( int x, int y, int z ) const
    {
        if ( !m_coarse || x < 0 || y < 0 || z < 0 || x >= nx || y >= ny || z >= nz ) return false;
        const int bxi = x / kBrick, byi = y / kBrick, bzi = z / kBrick;
        if ( !ZoneBrick( bxi, byi, bzi ) ) return true;
        const int32_t e = EntryAt( bxi, byi, bzi );
        const uint16_t id = e < 0 ? uint16_t( -( e + 1 ) ) : m_bricks[ size_t( e ) * kBrickVoxels + size_t( x % kBrick ) + kBrick * ( size_t( y % kBrick ) + kBrick * size_t( z % kBrick ) ) ];
        return id == kCoarseHere;
    }

    uint64_t SoundMap::MemoryBytes() const
    {
        uint64_t bytes = m_top.size() * sizeof( int32_t ) + m_mid.size() * sizeof( int32_t ) + m_bricks.size() * sizeof( uint16_t );
        bytes += regions.size() * sizeof( Region ) + portals.size() * sizeof( Portal ) + doors.size() * sizeof( Door );
        for ( const Region& r : regions ) bytes += r.portals.size() * sizeof( int ) + r.wallFaces.size() * sizeof( r.wallFaces[ 0 ] );
        bytes += m_zone.size() * sizeof( uint64_t ) + ( m_coarse ? m_coarse->MemoryBytes() : 0 );   // Ultra (round 13)
        return bytes;
    }

    //
    // Ultra's coarse level (round 13, soundmap/adaptive.h): zones of fine cubes, the open air coarse.
    //
    namespace
    {
        constexpr uint32_t kCoarseMagic = 0x43534250;   // "PBSC"
        constexpr int kCoarseMaxScale = 16;
    }

    uint16_t SoundMap::VoxelRegionZoned( int x, int y, int z ) const
    {
        const int bxi = x / kBrick, byi = y / kBrick, bzi = z / kBrick;
        if ( ZoneBrick( bxi, byi, bzi ) )
        {
            const int32_t e = EntryAt( bxi, byi, bzi );
            const uint16_t id = e < 0 ? uint16_t( -( e + 1 ) ) : m_bricks[ size_t( e ) * kBrickVoxels + size_t( x % kBrick ) + kBrick * ( size_t( y % kBrick ) + kBrick * size_t( z % kBrick ) ) ];
            if ( id != kCoarseHere ) return id;
        }
        return m_coarse->VoxelRegion( x / coarseScale, y / coarseScale, z / coarseScale );
    }

    void SoundMap::AttachCoarse( std::shared_ptr<SoundMap> coarse, int scale )
    {
        if ( !coarse || scale < 2 || scale > kCoarseMaxScale ) { m_coarse.reset(); m_zone.clear(); coarseScale = 0; return; }
        m_coarse = std::move( coarse );
        coarseScale = scale;
        m_zone.assign( ( size_t( bx ) * by * bz + 63 ) / 64, 0 );
    }

    void SoundMap::MarkZoneBrick( int bxi, int byi, int bzi )
    {
        if ( m_zone.empty() || bxi < 0 || byi < 0 || bzi < 0 || bxi >= bx || byi >= by || bzi >= bz ) return;
        const size_t i = size_t( bxi ) + size_t( bx ) * ( size_t( byi ) + size_t( by ) * size_t( bzi ) );
        m_zone[ i >> 6 ] |= uint64_t( 1 ) << ( i & 63 );
    }

    bool SoundMap::ZoneBrick( int bxi, int byi, int bzi ) const
    {
        if ( m_zone.empty() ) return !m_coarse;   // one grid: every brick is its own
        const size_t i = size_t( bxi ) + size_t( bx ) * ( size_t( byi ) + size_t( by ) * size_t( bzi ) );
        return ( ( m_zone[ i >> 6 ] >> ( i & 63 ) ) & 1 ) != 0;
    }

    void SoundMap::ForEachAir( const std::function<void( int, int, int, uint16_t )>& f ) const
    {
        for ( int sk = 0; sk < sz; sk++ )
            for ( int sj = 0; sj < sy; sj++ )
                for ( int si = 0; si < sx; si++ )
                {
                    const int32_t t = m_top[ size_t( si ) + size_t( sx ) * ( size_t( sj ) + size_t( sy ) * size_t( sk ) ) ];
                    if ( t < 0 ) continue;
                    for ( int k = 0; k < kSuper; k++ )
                        for ( int j = 0; j < kSuper; j++ )
                            for ( int i = 0; i < kSuper; i++ )
                            {
                                const int bxi = si * kSuper + i, byi = sj * kSuper + j, bzi = sk * kSuper + k;
                                if ( bxi >= bx || byi >= by || bzi >= bz ) continue;
                                const int32_t e = m_mid[ size_t( t ) + size_t( i ) + kSuper * ( size_t( j ) + kSuper * size_t( k ) ) ];
                                if ( e == -1 ) continue;
                                const uint16_t all = e < 0 ? uint16_t( -( e + 1 ) ) : 0;
                                if ( e < 0 && ( all == 0 || all == kCoarseHere ) ) continue;
                                for ( int l = 0; l < kBrickVoxels; l++ )
                                {
                                    const uint16_t id = e < 0 ? all : m_bricks[ size_t( e ) * kBrickVoxels + size_t( l ) ];
                                    if ( id == 0 || id == kCoarseHere ) continue;
                                    const int x = bxi * kBrick + ( l & ( kBrick - 1 ) ), y = byi * kBrick + ( ( l / kBrick ) & ( kBrick - 1 ) ), z = bzi * kBrick + l / ( kBrick * kBrick );
                                    if ( x < nx && y < ny && z < nz ) f( x, y, z, id );
                                }
                            }
                }
    }

    void SoundMap::RemapRegions( const std::vector<uint16_t>& to )
    {
        auto map = [ & ]( uint16_t id ) -> uint16_t { return id == 0 || id == kCoarseHere ? id : ( id < to.size() ? to[ id ] : uint16_t( 0 ) ); };
        for ( int32_t& e : m_mid )
            if ( e < -1 ) e = -( int32_t( map( uint16_t( -( e + 1 ) ) ) ) + 1 );
        for ( uint16_t& v : m_bricks ) v = map( v );
    }

    void SoundMap::GetBrick( int bxi, int byi, int bzi, uint16_t* v ) const
    {
        const int32_t e = bxi < 0 || byi < 0 || bzi < 0 || bxi >= bx || byi >= by || bzi >= bz ? -1 : EntryAt( bxi, byi, bzi );
        if ( e < 0 ) { std::fill( v, v + kBrickVoxels, uint16_t( -( e + 1 ) ) ); return; }
        std::memcpy( v, m_bricks.data() + size_t( e ) * kBrickVoxels, kBrickVoxels * sizeof( uint16_t ) );
    }

    void SoundMap::SetBrick( int bxi, int byi, int bzi, const uint16_t* v )
    {
        if ( bxi < 0 || byi < 0 || bzi < 0 || bxi >= bx || byi >= by || bzi >= bz ) return;
        bool zero = true;
        for ( int i = 0; i < kBrickVoxels && zero; i++ ) zero = v[ i ] == 0;
        if ( zero )
        {
            if ( int32_t* e = Entry( bxi, byi, bzi, false ) ) *e = -1;   // a stored brick left behind goes at the next Compact
            return;
        }
        PutBrick( bxi, byi, bzi, v );
    }

    // After the fine bricks: the zone bits, then the coarse grid's bricks, coded as the fine ones.
    void SoundMap::AppendCoarse( std::vector<uint8_t>& out ) const
    {
        Writer w{ out };
        const SoundMap& c = *m_coarse;
        w.Put( kCoarseMagic );
        w.Put( int32_t( coarseScale ) );
        w.Put( c.nx ); w.Put( c.ny ); w.Put( c.nz );
        w.Put( uint32_t( m_zone.size() ) );
        for ( uint64_t word : m_zone ) w.Put( word );
        const size_t countAt = out.size();
        w.Put( uint32_t( 0 ) );
        uint32_t count = 0;
        int64_t previous = -1;
        std::vector<std::pair<uint16_t, uint16_t>> runs;
        for ( int k = 0; k < c.bz; k++ )
            for ( int j = 0; j < c.by; j++ )
                for ( int i = 0; i < c.bx; i++ )
                {
                    const int32_t e = c.EntryAt( i, j, k );
                    if ( e == -1 ) continue;
                    const int64_t index = int64_t( i ) + int64_t( c.bx ) * ( int64_t( j ) + int64_t( c.by ) * k );
                    w.PutVarint( uint64_t( index - previous - 1 ) );
                    previous = index;
                    count++;
                    if ( e < 0 ) { w.Put( uint8_t( 0 ) ); w.Put( uint16_t( -( e + 1 ) ) ); continue; }
                    const uint16_t* v = c.m_bricks.data() + size_t( e ) * kBrickVoxels;
                    runs.clear();
                    for ( int a = 0; a < kBrickVoxels; )
                    {
                        int b = a;
                        while ( b < kBrickVoxels && v[ b ] == v[ a ] ) b++;
                        runs.push_back( { v[ a ], uint16_t( b - a ) } );
                        a = b;
                    }
                    w.Put( uint8_t( 1 ) );
                    w.Put( uint16_t( runs.size() ) );
                    for ( const auto& [ value, length ] : runs ) { w.Put( value ); w.Put( length ); }
                }
        std::memcpy( out.data() + countAt, &count, sizeof( count ) );
    }

    bool SoundMap::ReadCoarse( const uint8_t* data, size_t size, size_t& at, int scale, std::string& error )
    {
        Reader r( data, size );
        r.at = at;
        uint32_t magic = 0, words = 0;
        int32_t s = 0, cx = 0, cy = 0, cz = 0;
        r.Get( magic ); r.Get( s ); r.Get( cx ); r.Get( cy ); r.Get( cz );
        // In 64 bits, and at least a cube a side: a side near INT_MAX must not wrap into a size that
        // passes (the header refuses those too).
        if ( !r.ok || magic != kCoarseMagic || s != scale || scale < 2 || scale > kCoarseMaxScale || cx < 1 || cy < 1 || cz < 1
             || int64_t( cx ) != ( int64_t( nx ) + scale - 1 ) / scale || int64_t( cy ) != ( int64_t( ny ) + scale - 1 ) / scale
             || int64_t( cz ) != ( int64_t( nz ) + scale - 1 ) / scale ) { error = "corrupt coarse grid"; return false; }
        r.Get( words );
        if ( !r.ok || uint64_t( words ) != ( uint64_t( bx ) * by * bz + 63 ) / 64 ) { error = "corrupt zones"; return false; }
        if ( uint64_t( words ) * sizeof( uint64_t ) > r.size - r.at ) { error = "truncated zones"; return false; }   // round 14: no allocation past the payload
        auto coarse = std::make_shared<SoundMap>();
        coarse->Allocate( voxel * float( scale ), origin, cx, cy, cz );
        std::vector<uint64_t> zone( words );
        for ( uint64_t& word : zone ) r.Get( word );
        const uint64_t total = uint64_t( coarse->bx ) * coarse->by * coarse->bz;
        uint32_t count = 0;
        r.Get( count );
        if ( !r.ok || count > total ) { error = "corrupt coarse bricks"; return false; }
        int64_t previous = -1;
        std::array<uint16_t, kBrickVoxels> v{};
        for ( uint32_t b = 0; b < count; b++ )
        {
            const uint64_t gap = r.GetVarint();
            if ( !r.ok || gap >= total ) { error = "corrupt coarse brick index"; return false; }
            const int64_t index = previous + 1 + int64_t( gap );
            if ( index < 0 || uint64_t( index ) >= total ) { error = "corrupt coarse brick index"; return false; }
            previous = index;
            uint8_t kind = 0;
            r.Get( kind );
            if ( kind == 0 )
            {
                uint16_t value = 0;
                r.Get( value );
                if ( !r.ok || value > regions.size() ) { error = "corrupt coarse brick"; return false; }
                v.fill( value );
            }
            else if ( kind == 1 )
            {
                uint16_t runs = 0;
                r.Get( runs );
                int filled = 0;
                for ( uint16_t k = 0; k < runs && r.ok; k++ )
                {
                    uint16_t value = 0, length = 0;
                    r.Get( value ); r.Get( length );
                    if ( filled + length > kBrickVoxels || value > regions.size() ) { error = "corrupt coarse brick"; return false; }
                    std::fill( v.begin() + filled, v.begin() + filled + length, value );
                    filled += length;
                }
                if ( !r.ok || filled != kBrickVoxels ) { error = "corrupt coarse brick length"; return false; }
            }
            else { error = "corrupt coarse brick kind"; return false; }
            const int i = int( index % coarse->bx ), j = int( ( index / coarse->bx ) % coarse->by ), k = int( index / ( int64_t( coarse->bx ) * coarse->by ) );
            coarse->PutBrick( i, j, k, v.data() );
            if ( ( b & 1023 ) == 1023 && MemoryBytes() + coarse->MemoryBytes() > kMaxLoadedGridBytes ) { error = "grid too big"; return false; }
        }
        if ( !r.ok ) { error = "truncated coarse grid"; return false; }
        AttachCoarse( std::move( coarse ), scale );
        m_zone = std::move( zone );
        at = r.at;
        return true;
    }

    //
    // The payload.
    //
    void SoundMap::Serialize( std::vector<uint8_t>& out ) const
    {
        out.clear();
        Writer w{ out };
        w.Put( kPayloadMagic );
        w.Put( m_coarse ? kPayloadLayoutUltra : kPayloadLayout );
        {
            Record rec( w );   // header
            w.Put( record.geometryVersion ); w.Put( record.acousticsVersion ); w.Put( record.doorsVersion );
            w.Put( record.quality ); w.Put( record.voxelAsked ); w.Put( record.options );
            w.Put( mapChecksum );
            w.Put( voxel );
            w.PutVec( origin );
            w.Put( nx ); w.Put( ny ); w.Put( nz );
            w.Put( int32_t( m_coarse ? coarseScale : 0 ) );   // Ultra (round 13): its section follows the bricks
        }
        {
            Record rec( w );   // stats
            w.Put( stats.voxelSize ); w.Put( stats.airVoxels ); w.Put( stats.solidVoxels ); w.Put( stats.basins ); w.Put( stats.skyboxes );
            w.Put( stats.openMerges ); w.Put( stats.spaces ); w.Put( stats.seconds );
            for ( double s : stats.phaseSeconds ) w.Put( s );
            w.Put( stats.peakBytes ); w.Put( stats.processPeakBytes );
            w.Put( stats.doorCuts );
            w.Put( stats.rescuedVoxels ); w.Put( stats.pocketVoxelsLeftOut ); w.Put( stats.pocketsLeftOut );
            w.Put( stats.areaportals ); w.Put( stats.ducts ); w.Put( stats.indoorRooms );
            w.Put( stats.coarseVoxelSize ); w.Put( stats.fineAirVoxels ); w.Put( stats.coarseAirVoxels );   // round 13
        }
        w.Put( uint32_t( materials.size() ) );
        for ( const BakedMaterial& m : materials )
        {
            Record rec( w );
            w.PutString( m.name );
            for ( float a : m.absorption ) w.Put( a );
        }
        w.Put( uint32_t( regions.size() ) );
        for ( const Region& r : regions )
        {
            Record rec( w );
            w.PutVec( r.mins ); w.PutVec( r.maxs ); w.PutVec( r.centroid );
            w.Put( r.volume ); w.Put( r.surface ); w.Put( r.openings ); w.Put( r.skyFraction );
            for ( float a : r.absorption ) w.Put( a );
            for ( float t : r.reverbTime ) w.Put( t );
            w.Put( r.meanFreePath ); w.Put( r.peak ); w.Put( r.voxels ); w.Put( uint8_t( r.outdoor ? 1 : 0 ) );
            w.Put( int32_t( r.space ) );
            w.Put( uint32_t( r.portals.size() ) );
            for ( int p : r.portals ) w.Put( int32_t( p ) );
            w.Put( r.skyFaces ); w.Put( r.openFaces );
            w.Put( uint32_t( r.wallFaces.size() ) );
            for ( const auto& [ m, faces ] : r.wallFaces ) { w.Put( m ); w.Put( faces ); }
            w.Put( uint8_t( r.duct ? 1 : 0 ) ); w.Put( r.crossSection ); w.Put( r.length ); w.Put( uint8_t( r.indoor ? 1 : 0 ) );
        }
        w.Put( uint32_t( portals.size() ) );
        for ( const Portal& p : portals )
        {
            Record rec( w );
            w.Put( int32_t( p.a ) ); w.Put( int32_t( p.b ) );
            w.PutVec( p.center ); w.PutVec( p.normal ); w.PutVec( p.axisU ); w.PutVec( p.axisV );
            w.Put( p.width ); w.Put( p.height ); w.Put( p.area ); w.Put( p.saddle ); w.Put( int32_t( p.door ) );
            w.Put( p.doorCover );
            w.Put( uint8_t( p.areaportal ? 1 : 0 ) );
            w.Put( uint32_t( p.areaportalDoors.size() ) );
            for ( int d : p.areaportalDoors ) w.Put( int32_t( d ) );
        }
        w.Put( uint32_t( doors.size() ) );
        for ( const Door& d : doors )
        {
            Record rec( w );
            w.Put( int32_t( d.entIndex ) );
            w.PutString( d.classname );
            w.PutVec( d.mins ); w.PutVec( d.maxs );
        }

        // Voxels: only bricks with air, in brick order (the gap to the previous one as a varint);
        // a brick of one room is one value, any other is run-length coded (rooms are long runs).
        const uint64_t total = uint64_t( bx ) * by * bz;
        const size_t countAt = out.size();
        w.Put( uint32_t( 0 ) );
        uint32_t count = 0;
        int64_t previous = -1;
        std::vector<std::pair<uint16_t, uint16_t>> runs;   // (value, length)
        for ( int k = 0; k < bz; k++ )
            for ( int j = 0; j < by; j++ )
                for ( int i = 0; i < bx; i++ )
                {
                    const int32_t e = EntryAt( i, j, k );
                    if ( e == -1 ) continue;
                    const int64_t index = int64_t( i ) + int64_t( bx ) * ( int64_t( j ) + int64_t( by ) * k );
                    w.PutVarint( uint64_t( index - previous - 1 ) );
                    previous = index;
                    count++;
                    if ( e < 0 )
                    {
                        w.Put( uint8_t( 0 ) );
                        w.Put( uint16_t( -( e + 1 ) ) );
                        continue;
                    }
                    const uint16_t* v = m_bricks.data() + size_t( e ) * kBrickVoxels;
                    runs.clear();
                    for ( int a = 0; a < kBrickVoxels; )
                    {
                        int b = a;
                        while ( b < kBrickVoxels && v[ b ] == v[ a ] ) b++;
                        runs.push_back( { v[ a ], uint16_t( b - a ) } );
                        a = b;
                    }
                    w.Put( uint8_t( 1 ) );
                    w.Put( uint16_t( runs.size() ) );
                    for ( const auto& [ value, length ] : runs ) { w.Put( value ); w.Put( length ); }
                }
        (void)total;
        std::memcpy( out.data() + countAt, &count, sizeof( count ) );
        if ( m_coarse ) AppendCoarse( out );   // Ultra (round 13)
    }

    // The rooms and openings read from a file make sense: the propagator indexes portals[] with a
    // region's list directly, so a damaged or hostile one must not reach past the arrays (round 11).
    // Beta14: nor bring in a number that isn't one, an opening listed at a room it doesn't touch, or
    // more openings on one duct than its table of every two of them can hold.
    bool SoundMap::SoundRooms( std::string& error ) const
    {
        constexpr float kFar = 1.0e7f, kBig = 1.0e12f;
        auto place = []( Vec3 v ) { return std::fabs( v.x ) < kFar && std::fabs( v.y ) < kFar && std::fabs( v.z ) < kFar; };   // false for NaN too
        auto amount = []( float v ) { return v >= 0.0f && v < kBig; };
        for ( const Portal& p : portals )
            if ( !place( p.center ) || !place( p.normal ) || !place( p.axisU ) || !place( p.axisV ) || !amount( p.width ) || !amount( p.height ) || !amount( p.area ) || !std::isfinite( p.saddle ) )
            {
                error = "corrupt portal numbers";
                return false;
            }
        for ( size_t i = 0; i < regions.size(); i++ )
        {
            const Region& g = regions[ i ];
            if ( g.space < -1 || int64_t( g.space ) >= int64_t( regions.size() ) ) { error = "corrupt region space"; return false; }
            bool fine = place( g.mins ) && place( g.maxs ) && place( g.centroid ) && amount( g.peak ) && amount( g.volume ) && amount( g.surface ) && amount( g.openings ) && amount( g.skyFraction ) && amount( g.meanFreePath );
            for ( int b = 0; b < 3; b++ ) fine = fine && amount( g.absorption[ b ] ) && amount( g.reverbTime[ b ] );
            if ( !fine ) { error = "corrupt region numbers"; return false; }
            if ( g.duct && g.portals.size() > 512 ) { error = "corrupt duct"; return false; }
            for ( int p : g.portals )
            {
                if ( p < 0 || size_t( p ) >= portals.size() ) { error = "corrupt region portal index"; return false; }
                if ( portals[ size_t( p ) ].a != int( i ) && portals[ size_t( p ) ].b != int( i ) ) { error = "corrupt region portal list"; return false; }
            }
        }
        return true;
    }

    bool SoundMap::Deserialize( const std::vector<uint8_t>& in, std::string& error )
    {
        Reader r{ in };
        uint32_t magic = 0, layout = 0;
        r.Get( magic );
        if ( !r.ok ) { error = "empty"; return false; }
        if ( magic == kFormatVersion ) return DeserializeV2( in, error );   // a beta4 file
        if ( magic != kPayloadMagic ) { error = "old format"; return false; }
        r.Get( layout );
        if ( !r.ok || ( layout != kPayloadLayout && layout != kPayloadLayoutUltra ) ) { error = "made by a newer PBS"; return false; }
        stats = BakeStats{};
        record = BakeRecord{};
        int32_t scale = 0;   // Ultra's coarse level (round 13)
        {
            Reader h = r.Next();
            h.Get( record.geometryVersion ); h.Get( record.acousticsVersion ); h.Get( record.doorsVersion );
            h.Get( record.quality ); h.Get( record.voxelAsked ); h.Get( record.options );
            h.Get( mapChecksum );
            h.Get( voxel );
            h.GetVec( origin );
            h.Get( nx ); h.Get( ny ); h.Get( nz );
            if ( h.More() ) h.Get( scale );
            // At most what a bake makes (bake.cpp: 50 M bricks of 512 cubes; Ultra's fine grid spans the
            // whole map, at most 2^28 bricks: gm_flatgrass at 8 units, 6.3e10 cubes; round 14). The
            // tables this allocates stay small (2^19 superbricks, 2 MB).
            if ( !h.ok || !r.ok || !std::isfinite( voxel ) || voxel <= 0.0f || !Finite( origin ) || nx <= 0 || ny <= 0 || nz <= 0 || int64_t( nx ) * ny * nz > ( int64_t( 1 ) << 37 )
                 || nx > kMaxGridSide || ny > kMaxGridSide || nz > kMaxGridSide || scale < 0 || scale > 16 )
            {
                error = "corrupt grid";
                return false;
            }
        }
        {
            Reader s = r.Next();
            s.Get( stats.voxelSize ); s.Get( stats.airVoxels ); s.Get( stats.solidVoxels ); s.Get( stats.basins ); s.Get( stats.skyboxes );
            s.Get( stats.openMerges ); s.Get( stats.spaces ); s.Get( stats.seconds );
            for ( double& v : stats.phaseSeconds ) s.Get( v );
            s.Get( stats.peakBytes ); s.Get( stats.processPeakBytes );
            if ( s.More() ) s.Get( stats.doorCuts );
            if ( s.More() )
            {
                s.Get( stats.rescuedVoxels ); s.Get( stats.pocketVoxelsLeftOut ); s.Get( stats.pocketsLeftOut );
                s.Get( stats.areaportals ); s.Get( stats.ducts ); s.Get( stats.indoorRooms );
            }
            if ( s.More() ) { s.Get( stats.coarseVoxelSize ); s.Get( stats.fineAirVoxels ); s.Get( stats.coarseAirVoxels ); }   // round 13
            if ( !s.ok || !r.ok ) { error = "corrupt stats"; return false; }
        }

        uint32_t n = 0;
        r.Get( n );
        if ( !r.ok || n > 4096 ) { error = "corrupt materials"; return false; }
        materials.assign( n, BakedMaterial{} );
        for ( BakedMaterial& m : materials )
        {
            Reader rr = r.Next();
            rr.GetString( m.name );
            for ( float& a : m.absorption ) rr.Get( a );
            if ( !rr.ok || !r.ok ) { error = "corrupt material"; return false; }
            for ( float& a : m.absorption ) if ( !std::isfinite( a ) ) a = 0.1f;
        }

        r.Get( n );
        if ( !r.ok || n > 65534 ) { error = "corrupt regions"; return false; }
        regions.assign( n, Region{} );
        for ( Region& g : regions )
        {
            Reader rr = r.Next();
            rr.GetVec( g.mins ); rr.GetVec( g.maxs ); rr.GetVec( g.centroid );
            rr.Get( g.volume ); rr.Get( g.surface ); rr.Get( g.openings ); rr.Get( g.skyFraction );
            for ( float& a : g.absorption ) rr.Get( a );
            for ( float& t : g.reverbTime ) rr.Get( t );
            rr.Get( g.meanFreePath ); rr.Get( g.peak ); rr.Get( g.voxels );
            uint8_t outdoor = 0;
            rr.Get( outdoor );
            g.outdoor = outdoor != 0;
            int32_t space = -1;
            rr.Get( space );
            g.space = space;
            uint32_t np = 0;
            rr.Get( np );
            if ( !rr.ok || np > 100000 ) { error = "corrupt region portals"; return false; }
            g.portals.resize( np );
            for ( int& p : g.portals ) { int32_t v = 0; rr.Get( v ); p = v; }
            rr.Get( g.skyFaces ); rr.Get( g.openFaces );
            uint32_t nw = 0;
            rr.Get( nw );
            if ( !rr.ok || nw > materials.size() ) { error = "corrupt region walls"; return false; }
            g.wallFaces.resize( nw );
            for ( auto& [ m, faces ] : g.wallFaces )
            {
                rr.Get( m ); rr.Get( faces );
                if ( m >= materials.size() ) { error = "corrupt region wall material"; return false; }
            }
            if ( !rr.ok || !r.ok ) { error = "corrupt region"; return false; }
            // (Fields added later are read here: `if ( rr.More() ) rr.Get( g.newField );`.)
            if ( rr.More() )
            {
                uint8_t duct = 0, indoor = 0;
                rr.Get( duct ); rr.Get( g.crossSection ); rr.Get( g.length ); rr.Get( indoor );
                g.duct = duct != 0;
                g.indoor = indoor != 0;
                if ( !std::isfinite( g.crossSection ) || g.crossSection < 0.0f ) g.crossSection = 0.0f;
                if ( !std::isfinite( g.length ) || g.length < 0.0f ) g.length = 0.0f;
                if ( !rr.ok ) { error = "corrupt region"; return false; }
            }
        }
        r.Get( n );
        if ( !r.ok || n > 1000000 ) { error = "corrupt portals"; return false; }
        portals.assign( n, Portal{} );
        for ( Portal& p : portals )
        {
            Reader rr = r.Next();
            int32_t a = 0, b = 0, door = 0;
            rr.Get( a ); rr.Get( b );
            rr.GetVec( p.center ); rr.GetVec( p.normal ); rr.GetVec( p.axisU ); rr.GetVec( p.axisV );
            rr.Get( p.width ); rr.Get( p.height ); rr.Get( p.area ); rr.Get( p.saddle ); rr.Get( door );
            p.a = a; p.b = b; p.door = door;
            if ( rr.More() ) rr.Get( p.doorCover );
            if ( !std::isfinite( p.doorCover ) ) p.doorCover = 0.0f;
            p.doorCover = std::clamp( p.doorCover, 0.0f, 1.0f );
            if ( rr.More() )
            {
                uint8_t areaportal = 0;
                uint32_t nd = 0;
                rr.Get( areaportal ); rr.Get( nd );
                if ( !rr.ok || nd > 64 ) { error = "corrupt portal areaportal"; return false; }
                p.areaportal = areaportal != 0;
                p.areaportalDoors.resize( nd );
                for ( int& d : p.areaportalDoors ) { int32_t v = 0; rr.Get( v ); d = v; }
            }
            if ( !rr.ok || !r.ok ) { error = "corrupt portal"; return false; }
            if ( a < 0 || b < 0 || size_t( a ) >= regions.size() || size_t( b ) >= regions.size() ) { error = "corrupt portal regions"; return false; }
        }
        if ( !SoundRooms( error ) ) return false;
        r.Get( n );
        if ( !r.ok || n > 100000 ) { error = "corrupt doors"; return false; }
        doors.assign( n, Door{} );
        for ( Door& d : doors )
        {
            Reader rr = r.Next();
            int32_t e = 0;
            rr.Get( e );
            d.entIndex = e;
            rr.GetString( d.classname );
            rr.GetVec( d.mins ); rr.GetVec( d.maxs );
            if ( !rr.ok || !r.ok ) { error = "corrupt door"; return false; }
        }
        for ( Portal& p : portals )
            if ( p.door < -1 || int64_t( p.door ) >= int64_t( doors.size() ) ) { error = "corrupt portal door"; return false; }

        // Voxels.
        Allocate( voxel, origin, nx, ny, nz );
        const uint64_t total = uint64_t( bx ) * by * bz;
        uint32_t count = 0;
        r.Get( count );
        if ( !r.ok || count > total ) { error = "corrupt bricks"; return false; }
        int64_t previous = -1;
        std::array<uint16_t, kBrickVoxels> v{};
        for ( uint32_t b = 0; b < count; b++ )
        {
            const uint64_t gap = r.GetVarint();
            if ( !r.ok || gap >= total ) { error = "corrupt brick index"; return false; }
            const int64_t index = previous + 1 + int64_t( gap );
            if ( index < 0 || uint64_t( index ) >= total ) { error = "corrupt brick index"; return false; }
            previous = index;
            uint8_t kind = 0;
            r.Get( kind );
            // A zone brick's cube the coarse grid answers for (Ultra, round 13).
            auto bad = [ & ]( uint16_t value ) { return value > regions.size() && !( scale > 0 && value == kCoarseHere ); };
            if ( kind == 0 )
            {
                uint16_t value = 0;
                r.Get( value );
                if ( !r.ok || bad( value ) ) { error = "corrupt brick"; return false; }
                v.fill( value );
            }
            else if ( kind == 1 )
            {
                uint16_t runs = 0;
                r.Get( runs );
                int at = 0;
                for ( uint16_t k = 0; k < runs && r.ok; k++ )
                {
                    uint16_t value = 0, length = 0;
                    r.Get( value ); r.Get( length );
                    if ( at + length > kBrickVoxels || bad( value ) ) { error = "corrupt brick"; return false; }
                    std::fill( v.begin() + at, v.begin() + at + length, value );
                    at += length;
                }
                if ( !r.ok || at != kBrickVoxels ) { error = "corrupt brick length"; return false; }
            }
            else { error = "corrupt brick kind"; return false; }
            const int i = int( index % bx ), j = int( ( index / bx ) % by ), k = int( index / ( int64_t( bx ) * by ) );
            PutBrick( i, j, k, v.data() );
            // A few bytes of a hostile file (a shared bake) could otherwise grow the grid to tens of
            // GB: each brick far from the others takes a whole superbrick (review 2026-11-08).
            if ( ( b & 1023 ) == 1023 && MemoryBytes() > kMaxLoadedGridBytes ) { error = "grid too big"; return false; }
        }
        if ( !r.ok ) { error = "truncated"; return false; }
        if ( scale > 0 )   // Ultra's coarse level (round 13)
        {
            size_t at = r.at;
            if ( !ReadCoarse( r.data, r.size, at, scale, error ) ) return false;
        }
        if ( MemoryBytes() > kMaxLoadedGridBytes ) { error = "grid too big"; return false; }
        return true;
    }

    // The beta4 payload (kFormatVersion 2): a dense brick table, then each brick run-length coded.
    bool SoundMap::DeserializeV2( const std::vector<uint8_t>& in, std::string& error )
    {
        Reader r{ in };
        uint32_t version = 0;
        r.Get( version );
        if ( !r.ok || version != kFormatVersion ) { error = "old format"; return false; }
        stats = BakeStats{};
        record = BakeRecord{};
        record.geometryVersion = 4;   // beta4 wrote this layout (the cache key let only kBakeVersion 4 through)
        materials.clear();
        r.Get( mapChecksum );
        r.Get( voxel );
        r.GetVec( origin );
        r.Get( nx ); r.Get( ny ); r.Get( nz );
        if ( !r.ok || !std::isfinite( voxel ) || voxel <= 0.0f || !Finite( origin ) || nx <= 0 || ny <= 0 || nz <= 0 || int64_t( nx ) * ny * nz > ( int64_t( 1 ) << 34 )
             || nx > kMaxGridSide || ny > kMaxGridSide || nz > kMaxGridSide ) { error = "corrupt grid"; return false; }

        uint32_t n = 0;
        r.Get( n );
        if ( !r.ok || n > 65534 ) { error = "corrupt regions"; return false; }
        regions.assign( n, Region{} );
        for ( Region& g : regions )
        {
            r.GetVec( g.mins ); r.GetVec( g.maxs ); r.GetVec( g.centroid );
            r.Get( g.volume ); r.Get( g.surface ); r.Get( g.openings ); r.Get( g.skyFraction );
            for ( float& a : g.absorption ) r.Get( a );
            for ( float& t : g.reverbTime ) r.Get( t );
            r.Get( g.meanFreePath ); r.Get( g.peak ); r.Get( g.voxels );
            uint8_t outdoor = 0;
            r.Get( outdoor );
            g.outdoor = outdoor != 0;
            int32_t space = -1;
            r.Get( space );
            g.space = space;
            uint32_t np = 0;
            r.Get( np );
            if ( !r.ok || np > 100000 ) { error = "corrupt region portals"; return false; }
            g.portals.resize( np );
            for ( int& p : g.portals ) { int32_t v = 0; r.Get( v ); p = v; }
        }
        r.Get( n );
        if ( !r.ok || n > 1000000 ) { error = "corrupt portals"; return false; }
        portals.assign( n, Portal{} );
        for ( Portal& p : portals )
        {
            int32_t a = 0, b = 0, door = 0;
            r.Get( a ); r.Get( b );
            r.GetVec( p.center ); r.GetVec( p.normal ); r.GetVec( p.axisU ); r.GetVec( p.axisV );
            r.Get( p.width ); r.Get( p.height ); r.Get( p.area ); r.Get( p.saddle ); r.Get( door );
            p.a = a; p.b = b; p.door = door;
            if ( a < 0 || b < 0 || size_t( a ) >= regions.size() || size_t( b ) >= regions.size() ) { error = "corrupt portal regions"; return false; }
        }
        if ( !SoundRooms( error ) ) return false;
        r.Get( n );
        if ( !r.ok || n > 100000 ) { error = "corrupt doors"; return false; }
        doors.assign( n, Door{} );
        for ( Door& d : doors )
        {
            int32_t e = 0;
            r.Get( e );
            d.entIndex = e;
            r.GetString( d.classname );
            r.GetVec( d.mins ); r.GetVec( d.maxs );
        }
        for ( Portal& p : portals )
            if ( p.door < -1 || int64_t( p.door ) >= int64_t( doors.size() ) ) { error = "corrupt portal door"; return false; }
        r.Get( stats.voxelSize ); r.Get( stats.airVoxels ); r.Get( stats.solidVoxels ); r.Get( stats.basins ); r.Get( stats.seconds );

        Allocate( voxel, origin, nx, ny, nz );
        uint32_t tableSize = 0;
        r.Get( tableSize );
        if ( !r.ok || uint64_t( tableSize ) != uint64_t( bx ) * by * bz ) { error = "corrupt brick table"; return false; }
        // Round 14: nothing is allocated for more than the payload holds (4 bytes per table entry,
        // at least 6 per stored brick: its run count and one run).
        if ( uint64_t( tableSize ) * 4 > r.size - r.at ) { error = "truncated"; return false; }
        std::vector<int32_t> table( tableSize );
        for ( int32_t& b : table ) r.Get( b );
        uint32_t count = 0;
        r.Get( count );
        if ( !r.ok || count > tableSize || uint64_t( count ) * kBrickVoxels * sizeof( uint16_t ) > kMaxLoadedGridBytes ) { error = "corrupt bricks"; return false; }
        if ( uint64_t( count ) * 6 > r.size - r.at ) { error = "truncated"; return false; }
        std::vector<uint16_t> bricks( size_t( count ) * kBrickVoxels, 0 );
        for ( uint32_t b = 0; b < count; b++ )
        {
            uint16_t runs = 0;
            r.Get( runs );
            int at = 0;
            for ( uint16_t k = 0; k < runs && r.ok; k++ )
            {
                uint16_t value = 0, length = 0;
                r.Get( value ); r.Get( length );
                if ( at + length > kBrickVoxels || value > regions.size() ) { error = "corrupt brick"; return false; }
                std::fill( bricks.begin() + size_t( b ) * kBrickVoxels + at, bricks.begin() + size_t( b ) * kBrickVoxels + at + length, value );
                at += length;
            }
            if ( at != kBrickVoxels ) { error = "corrupt brick length"; return false; }
        }
        if ( !r.ok ) { error = "truncated"; return false; }
        {
            // Round 14: each table entry that names a stored brick with more than one value gets its
            // own copy (1 KB), so a few KB of payload could ask for tens of GB. Counted first.
            std::vector<bool> mixed( count, false );
            for ( uint32_t b = 0; b < count; b++ )
            {
                const uint16_t* v = bricks.data() + size_t( b ) * kBrickVoxels;
                for ( int i = 1; i < kBrickVoxels && !mixed[ b ]; i++ ) mixed[ b ] = v[ i ] != v[ 0 ];
            }
            uint64_t copies = 0;
            for ( const int32_t b : table )
                if ( b >= 0 && b < int32_t( count ) && mixed[ size_t( b ) ] ) copies++;
            if ( copies * kBrickVoxels * sizeof( uint16_t ) > kMaxLoadedGridBytes ) { error = "grid too big"; return false; }
        }
        for ( uint32_t t = 0; t < tableSize; t++ )
        {
            const int32_t b = table[ t ];
            if ( b < 0 ) continue;
            if ( b >= int32_t( count ) ) { error = "corrupt brick index"; return false; }
            PutBrick( int( t % uint32_t( bx ) ), int( ( t / uint32_t( bx ) ) % uint32_t( by ) ), int( t / ( uint32_t( bx ) * uint32_t( by ) ) ), bricks.data() + size_t( b ) * kBrickVoxels );
            // Round 14: the same cap as the current layout's. A 2 KB beta4 payload whose table points
            // every entry at one stored brick asked for 5 GB here (each entry stores its own copy).
            if ( ( t & 1023 ) == 1023 && MemoryBytes() > kMaxLoadedGridBytes ) { error = "grid too big"; return false; }
        }
        if ( MemoryBytes() > kMaxLoadedGridBytes ) { error = "grid too big"; return false; }
        return true;
    }

    //
    // Compressed files.
    //
    void SoundMap::Pack( std::vector<uint8_t>& out ) const
    {
        std::vector<uint8_t> raw;
        Serialize( raw );
        out.clear();
        COMPRESSOR_HANDLE h = nullptr;
        if ( CreateCompressor( COMPRESS_ALGORITHM_LZMS, nullptr, &h ) )
        {
            SIZE_T needed = 0;
            Compress( h, raw.data(), raw.size(), nullptr, 0, &needed );
            if ( needed > 0 )
            {
                out.resize( 16 + needed );
                SIZE_T written = 0;
                if ( Compress( h, raw.data(), raw.size(), out.data() + 16, needed, &written ) )
                {
                    const uint32_t magic = kPackMagic, algorithm = COMPRESS_ALGORITHM_LZMS;
                    const uint64_t rawSize = raw.size();
                    std::memcpy( out.data(), &magic, 4 );
                    std::memcpy( out.data() + 4, &algorithm, 4 );
                    std::memcpy( out.data() + 8, &rawSize, 8 );
                    out.resize( 16 + written );
                }
                else out.clear();
            }
            CloseCompressor( h );
        }
        if ( out.empty() ) out.swap( raw );   // couldn't compress: stored as it is (Unpack takes both)
    }

    bool SoundMap::Unpack( const std::vector<uint8_t>& in, std::string& error, uint64_t maxBytes )
    {
        uint32_t magic = 0;
        if ( in.size() >= 4 ) std::memcpy( &magic, in.data(), 4 );
        if ( magic != kPackMagic ) return Deserialize( in, error );
        if ( in.size() < 16 ) { error = "corrupt (packed header)"; return false; }
        uint32_t algorithm = 0;
        uint64_t rawSize = 0;
        std::memcpy( &algorithm, in.data() + 4, 4 );
        std::memcpy( &rawSize, in.data() + 8, 8 );
        if ( algorithm != COMPRESS_ALGORITHM_LZMS && algorithm != COMPRESS_ALGORITHM_XPRESS_HUFF ) { error = "corrupt (unknown packing)"; return false; }
        if ( rawSize == 0 || rawSize > maxBytes ) { error = "corrupt (unpacked size)"; return false; }
        std::vector<uint8_t> raw( static_cast<size_t>( rawSize ) );
        DECOMPRESSOR_HANDLE h = nullptr;
        if ( !CreateDecompressor( algorithm, nullptr, &h ) ) { error = "can't unpack (Windows error " + std::to_string( GetLastError() ) + ")"; return false; }
        SIZE_T got = 0;
        const bool ok = Decompress( h, in.data() + 16, in.size() - 16, raw.data(), raw.size(), &got ) && got == raw.size();
        CloseDecompressor( h );
        if ( !ok ) { error = "corrupt (unpack)"; return false; }
        return Deserialize( raw, error );
    }

    //
    // Reverb from the walls the file keeps.
    //
    bool SoundMap::RecomputeAcoustics( const std::vector<BakedMaterial>& now )
    {
        if ( regions.empty() ) return false;
        const bool oldAir = record.acousticsVersion < kAcousticsVersion;
        if ( oldAir )
        {
            // Baked with the old air (kAirEnergyPerMetre). What the air takes adds to how fast a room
            // dies away, 13.8 / (c T) per metre, so the difference is all there is to add. (Outdoors
            // the time was then shortened by the sky's share.)
            constexpr double kOldAir[ 3 ] = { 0.0003, 0.0011, 0.0076 };
            for ( Region& g : regions )
            {
                const double sky = g.outdoor ? ( 1.0 - g.skyFraction ) * ( 1.0 - g.skyFraction ) : 1.0;
                for ( int b = 0; b < 3; b++ )
                    if ( g.reverbTime[ b ] > 1e-4f && sky > 1e-4 )
                        g.reverbTime[ b ] = float( sky / ( sky / double( g.reverbTime[ b ] ) + ( double( kAirEnergyPerMetre[ b ] ) - kOldAir[ b ] ) * double( kSpeedOfSound ) / 13.8155 ) );
            }
            record.acousticsVersion = kAcousticsVersion;
        }
        if ( materials.empty() ) return oldAir;
        std::vector<std::array<float, 3>> was( materials.size() ), is( materials.size() );
        bool changed = false;
        for ( size_t m = 0; m < materials.size(); m++ )
        {
            for ( int b = 0; b < 3; b++ ) was[ m ][ size_t( b ) ] = is[ m ][ size_t( b ) ] = materials[ m ].absorption[ b ];
            if ( materials[ m ].name.empty() ) continue;   // "unknown": no name to find it by
            for ( const BakedMaterial& n : now )
                if ( n.name == materials[ m ].name )
                {
                    for ( int b = 0; b < 3; b++ )
                    {
                        const float a = std::isfinite( n.absorption[ b ] ) ? std::clamp( n.absorption[ b ], 0.0f, 1.0f ) : was[ m ][ size_t( b ) ];
                        if ( std::fabs( a - was[ m ][ size_t( b ) ] ) > 1e-6f ) changed = true;
                        is[ m ][ size_t( b ) ] = a;
                    }
                    break;
                }
        }
        if ( !changed ) return oldAir;

        // Per space, as the bake sums them (bake.cpp, step 7): air, walls, absorbed faces, sky, openings.
        const size_t n = regions.size();
        auto spaceOf = [ & ]( size_t r ) { return regions[ r ].space >= 0 && size_t( regions[ r ].space ) < n ? size_t( regions[ r ].space ) : r; };
        std::vector<double> air( n, 0.0 ), absWas( n * 3, 0.0 ), absIs( n * 3, 0.0 );
        std::vector<uint64_t> walls( n, 0 ), sky( n, 0 ), open( n, 0 );
        const double vm = double( voxel ) * kMetresPerUnit;
        for ( size_t r = 0; r < n; r++ )
        {
            const Region& g = regions[ r ];
            const size_t sp = spaceOf( r );
            air[ sp ] += double( g.voxels ) * vm * vm * vm;
            sky[ sp ] += g.skyFaces;
            open[ sp ] += g.openFaces;
            for ( const auto& [ m, faces ] : g.wallFaces )
            {
                walls[ sp ] += faces;
                for ( int b = 0; b < 3; b++ )
                {
                    absWas[ sp * 3 + size_t( b ) ] += double( faces ) * was[ m ][ size_t( b ) ];
                    absIs[ sp * 3 + size_t( b ) ] += double( faces ) * is[ m ][ size_t( b ) ];
                }
            }
        }
        // Eyring, with the bake's air absorption and its outdoor scaling.
        auto eyring = [ & ]( size_t sp, int band, double absorbed, bool outdoor, float skyFraction )
        {
            const double air0 = std::max( 1e-6, air[ sp ] );
            const double volume = air0 + double( walls[ sp ] ) * vm * vm * 0.5 * vm;
            const double grow = std::pow( volume / air0, 2.0 / 3.0 );
            const double faceM2 = vm * vm * grow;
            const double surface = double( walls[ sp ] ) * faceM2;
            const double openings = double( sky[ sp ] + open[ sp ] ) * faceM2;
            const double total = surface + openings;
            const double alpha = total > 0.0 ? ( absorbed * faceM2 + openings ) / total : 1.0;
            const double a = std::clamp( alpha, 1e-4, 0.9999 );
            const double sabins = -total * std::log( 1.0 - a ) + 4.0 * double( kAirEnergyPerMetre[ band ] ) * volume;
            double rt = sabins > 0.0 ? std::min( 20.0, 0.161 * volume / sabins ) : 0.0;
            if ( outdoor ) rt *= ( 1.0 - skyFraction ) * ( 1.0 - skyFraction );
            return rt;
        };
        for ( size_t r = 0; r < n; r++ )
        {
            Region& g = regions[ r ];
            const size_t sp = spaceOf( r );
            uint64_t own = 0;
            double ownAbs[ 3 ] = {};
            for ( const auto& [ m, faces ] : g.wallFaces )
            {
                own += faces;
                for ( int b = 0; b < 3; b++ ) ownAbs[ b ] += double( faces ) * is[ m ][ size_t( b ) ];
            }
            for ( int b = 0; b < 3; b++ )
            {
                const double before = eyring( sp, b, absWas[ sp * 3 + size_t( b ) ], g.outdoor, g.skyFraction );
                const double after = eyring( sp, b, absIs[ sp * 3 + size_t( b ) ], g.outdoor, g.skyFraction );
                if ( before > 1e-6 ) g.reverbTime[ b ] = float( std::min( 20.0, double( g.reverbTime[ b ] ) * after / before ) );
                if ( own ) g.absorption[ b ] = float( ownAbs[ b ] / double( own ) );
            }
        }
        for ( size_t m = 0; m < materials.size(); m++ )
            for ( int b = 0; b < 3; b++ ) materials[ m ].absorption[ b ] = is[ m ][ size_t( b ) ];
        return true;
    }
}
