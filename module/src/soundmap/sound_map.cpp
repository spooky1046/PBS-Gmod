#include "sound_map.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace pbs::soundmap
{
    namespace
    {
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
        };

        struct Reader
        {
            const std::vector<uint8_t>& in;
            size_t at = 0;
            bool ok = true;
            template <typename T> void Get( T& v )
            {
                if ( at + sizeof( T ) > in.size() ) { ok = false; v = T{}; return; }
                std::memcpy( &v, in.data() + at, sizeof( T ) );
                at += sizeof( T );
            }
            void GetVec( Vec3& v ) { Get( v.x ); Get( v.y ); Get( v.z ); }
            void GetString( std::string& s )
            {
                uint32_t n = 0;
                Get( n );
                if ( !ok || n > 4096 || at + n > in.size() ) { ok = false; return; }
                s.assign( reinterpret_cast<const char*>( in.data() + at ), n );
                at += n;
            }
        };
    }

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
        m_brickIndex.assign( size_t( bx ) * by * bz, -1 );
        m_bricks.clear();
    }

    uint16_t SoundMap::VoxelRegion( int x, int y, int z ) const
    {
        if ( x < 0 || y < 0 || z < 0 || x >= nx || y >= ny || z >= nz ) return 0;
        const int32_t b = m_brickIndex[ size_t( x / kBrick ) + size_t( bx ) * ( size_t( y / kBrick ) + size_t( by ) * size_t( z / kBrick ) ) ];
        if ( b < 0 ) return 0;
        return m_bricks[ size_t( b ) * kBrickVoxels + size_t( x % kBrick ) + kBrick * ( size_t( y % kBrick ) + kBrick * size_t( z % kBrick ) ) ];
    }

    void SoundMap::SetVoxelRegion( int x, int y, int z, uint16_t id )
    {
        if ( x < 0 || y < 0 || z < 0 || x >= nx || y >= ny || z >= nz ) return;
        int32_t& b = m_brickIndex[ size_t( x / kBrick ) + size_t( bx ) * ( size_t( y / kBrick ) + size_t( by ) * size_t( z / kBrick ) ) ];
        if ( b < 0 )
        {
            if ( id == 0 ) return;
            b = int32_t( m_bricks.size() / kBrickVoxels );
            m_bricks.resize( m_bricks.size() + kBrickVoxels, 0 );
        }
        m_bricks[ size_t( b ) * kBrickVoxels + size_t( x % kBrick ) + kBrick * ( size_t( y % kBrick ) + kBrick * size_t( z % kBrick ) ) ] = id;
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
        return best;
    }

    uint64_t SoundMap::MemoryBytes() const
    {
        uint64_t bytes = m_brickIndex.size() * sizeof( int32_t ) + m_bricks.size() * sizeof( uint16_t );
        bytes += regions.size() * sizeof( Region ) + portals.size() * sizeof( Portal ) + doors.size() * sizeof( Door );
        return bytes;
    }

    void SoundMap::Serialize( std::vector<uint8_t>& out ) const
    {
        out.clear();
        Writer w{ out };
        w.Put( kFormatVersion );
        w.Put( mapChecksum );
        w.Put( voxel );
        w.PutVec( origin );
        w.Put( nx ); w.Put( ny ); w.Put( nz );

        w.Put( uint32_t( regions.size() ) );
        for ( const Region& r : regions )
        {
            w.PutVec( r.mins ); w.PutVec( r.maxs ); w.PutVec( r.centroid );
            w.Put( r.volume ); w.Put( r.surface ); w.Put( r.openings ); w.Put( r.skyFraction );
            for ( float a : r.absorption ) w.Put( a );
            for ( float t : r.reverbTime ) w.Put( t );
            w.Put( r.meanFreePath ); w.Put( r.peak ); w.Put( r.voxels ); w.Put( uint8_t( r.outdoor ? 1 : 0 ) );
            w.Put( int32_t( r.space ) );
            w.Put( uint32_t( r.portals.size() ) );
            for ( int p : r.portals ) w.Put( int32_t( p ) );
        }
        w.Put( uint32_t( portals.size() ) );
        for ( const Portal& p : portals )
        {
            w.Put( int32_t( p.a ) ); w.Put( int32_t( p.b ) );
            w.PutVec( p.center ); w.PutVec( p.normal ); w.PutVec( p.axisU ); w.PutVec( p.axisV );
            w.Put( p.width ); w.Put( p.height ); w.Put( p.area ); w.Put( p.saddle ); w.Put( int32_t( p.door ) );
        }
        w.Put( uint32_t( doors.size() ) );
        for ( const Door& d : doors )
        {
            w.Put( int32_t( d.entIndex ) );
            w.PutString( d.classname );
            w.PutVec( d.mins ); w.PutVec( d.maxs );
        }
        w.Put( stats.voxelSize ); w.Put( stats.airVoxels ); w.Put( stats.solidVoxels ); w.Put( stats.basins ); w.Put( stats.seconds );

        // Voxels: the brick table, then each brick run-length coded (rooms are large runs).
        w.Put( uint32_t( m_brickIndex.size() ) );
        for ( int32_t b : m_brickIndex ) w.Put( b );
        const uint32_t count = uint32_t( m_bricks.size() / kBrickVoxels );
        w.Put( count );
        for ( uint32_t b = 0; b < count; b++ )
        {
            const uint16_t* v = m_bricks.data() + size_t( b ) * kBrickVoxels;
            std::vector<std::pair<uint16_t, uint16_t>> runs;   // (value, length)
            for ( int i = 0; i < kBrickVoxels; )
            {
                int j = i;
                while ( j < kBrickVoxels && v[ j ] == v[ i ] ) j++;
                runs.push_back( { v[ i ], uint16_t( j - i ) } );
                i = j;
            }
            w.Put( uint16_t( runs.size() ) );
            for ( const auto& [ value, length ] : runs ) { w.Put( value ); w.Put( length ); }
        }
    }

    bool SoundMap::Deserialize( const std::vector<uint8_t>& in, std::string& error )
    {
        Reader r{ in };
        uint32_t version = 0;
        r.Get( version );
        if ( !r.ok || version != kFormatVersion ) { error = "old format"; return false; }
        r.Get( mapChecksum );
        r.Get( voxel );
        r.GetVec( origin );
        r.Get( nx ); r.Get( ny ); r.Get( nz );
        if ( !r.ok || voxel <= 0.0f || nx <= 0 || ny <= 0 || nz <= 0 || int64_t( nx ) * ny * nz > ( int64_t( 1 ) << 34 ) ) { error = "corrupt grid"; return false; }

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
        // Every region's portal indices and space are in range: the propagator indexes portals[]
        // with them directly, so a damaged or hostile file must not reach past the arrays (round 11).
        for ( const Region& g : regions )
        {
            if ( g.space < -1 || int64_t( g.space ) >= int64_t( regions.size() ) ) { error = "corrupt region space"; return false; }
            for ( int p : g.portals )
                if ( p < 0 || size_t( p ) >= portals.size() ) { error = "corrupt region portal index"; return false; }
        }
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

        bx = ( nx + kBrick - 1 ) / kBrick;
        by = ( ny + kBrick - 1 ) / kBrick;
        bz = ( nz + kBrick - 1 ) / kBrick;
        uint32_t tableSize = 0;
        r.Get( tableSize );
        if ( !r.ok || uint64_t( tableSize ) != uint64_t( bx ) * by * bz ) { error = "corrupt brick table"; return false; }
        m_brickIndex.resize( tableSize );
        for ( int32_t& b : m_brickIndex ) r.Get( b );
        uint32_t count = 0;
        r.Get( count );
        if ( !r.ok || count > tableSize ) { error = "corrupt bricks"; return false; }
        m_bricks.assign( size_t( count ) * kBrickVoxels, 0 );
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
                std::fill( m_bricks.begin() + size_t( b ) * kBrickVoxels + at, m_bricks.begin() + size_t( b ) * kBrickVoxels + at + length, value );
                at += length;
            }
            if ( at != kBrickVoxels ) { error = "corrupt brick length"; return false; }
        }
        for ( int32_t b : m_brickIndex )
            if ( b >= int32_t( count ) ) { error = "corrupt brick index"; return false; }
        if ( !r.ok ) { error = "truncated"; return false; }
        return true;
    }
}
