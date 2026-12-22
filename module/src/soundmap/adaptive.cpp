#include "adaptive.h"

#include "door_split.h"
#include "room_rays.h"
#include "../engine/coords.h"

#include <algorithm>
#include <bitset>
#include <chrono>
#include <cmath>
#include <map>
#include <memory>
#include <numeric>
#include <unordered_map>

namespace pbs::soundmap
{
    //
    // Zone masks.
    //
    void ZoneMask::Allocate( int cellScale, int sizeX, int sizeY, int sizeZ )
    {
        scale = std::max( 1, cellScale );
        nx = std::max( 0, sizeX );
        ny = std::max( 0, sizeY );
        nz = std::max( 0, sizeZ );
        words = ( nx + 63 ) / 64;
        ty = ( ny + 7 ) / 8;
        tz = ( nz + 7 ) / 8;
        tiles.assign( size_t( words ) * size_t( ty ) * size_t( tz ), -1 );
        blocks.clear();
    }

    uint64_t& ZoneMask::WordRef( int w, int y, int z )
    {
        int32_t& t = tiles[ TileOf( w, y, z ) ];
        if ( t < 0 )
        {
            t = int32_t( blocks.size() / kTileWords );
            blocks.resize( blocks.size() + kTileWords, 0 );
        }
        return blocks[ size_t( t ) * kTileWords + InTile( y, z ) ];
    }

    void ZoneMask::Dilate( int cells )
    {
        if ( cells <= 0 || tiles.empty() ) return;
        const size_t W = size_t( words );
        const uint64_t tail = ( nx & 63 ) ? ( uint64_t( 1 ) << ( nx & 63 ) ) - 1 : ~uint64_t( 0 );
        auto made = [ & ]( int w, int gy, int gz ) { return tiles[ size_t( w ) + W * ( size_t( gy ) + size_t( ty ) * size_t( gz ) ) ] >= 0; };
        // Along x, within each row: shifted one cell at a time, both ways (rows of made tiles only).
        std::vector<uint64_t> row( W ), up( W ), down( W ), grown( W );
        for ( int gz = 0; gz < tz; gz++ )
            for ( int gy = 0; gy < ty; gy++ )
            {
                bool any = false;
                for ( int w = 0; w < words && !any; w++ ) any = made( w, gy, gz );
                if ( !any ) continue;
                for ( int z = gz * 8; z < std::min( nz, gz * 8 + 8 ); z++ )
                    for ( int y = gy * 8; y < std::min( ny, gy * 8 + 8 ); y++ )
                    {
                        bool set = false;
                        for ( size_t w = 0; w < W; w++ ) { row[ w ] = Word( int( w ), y, z ); set = set || row[ w ] != 0; }
                        if ( !set ) continue;
                        up = row;
                        down = row;
                        grown = row;
                        for ( int d = 0; d < cells; d++ )
                        {
                            for ( size_t w = W; w-- > 0; ) up[ w ] = ( up[ w ] << 1 ) | ( w > 0 ? up[ w - 1 ] >> 63 : 0 );
                            for ( size_t w = 0; w < W; w++ ) down[ w ] = ( down[ w ] >> 1 ) | ( w + 1 < W ? down[ w + 1 ] << 63 : 0 );
                            for ( size_t w = 0; w < W; w++ ) grown[ w ] |= up[ w ] | down[ w ];
                        }
                        grown[ W - 1 ] &= tail;
                        for ( size_t w = 0; w < W; w++ ) if ( grown[ w ] != row[ w ] ) WordRef( int( w ), y, z ) = grown[ w ];
                    }
            }
        // Along y, then along z: each line of words (one word of a row, across rows) ORs its neighbours
        // within `cells` (lines through made tiles only).
        std::vector<uint64_t> line( size_t( std::max( ny, nz ) ) ), out( line.size() );
        auto dilateLine = [ & ]( int n, auto&& word, auto&& wordRef )
        {
            bool set = false;
            for ( int i = 0; i < n; i++ ) { line[ size_t( i ) ] = word( i ); set = set || line[ size_t( i ) ] != 0; }
            if ( !set ) return;
            std::fill( out.begin(), out.begin() + n, 0 );
            for ( int i = 0; i < n; i++ )
            {
                if ( !line[ size_t( i ) ] ) continue;
                for ( int j = std::max( 0, i - cells ); j <= std::min( n - 1, i + cells ); j++ ) out[ size_t( j ) ] |= line[ size_t( i ) ];
            }
            for ( int i = 0; i < n; i++ ) if ( out[ size_t( i ) ] != line[ size_t( i ) ] ) wordRef( i ) = out[ size_t( i ) ];
        };
        for ( int gz = 0; gz < tz; gz++ )
            for ( int w = 0; w < words; w++ )
            {
                bool any = false;
                for ( int gy = 0; gy < ty && !any; gy++ ) any = made( w, gy, gz );
                if ( !any ) continue;
                for ( int z = gz * 8; z < std::min( nz, gz * 8 + 8 ); z++ )
                    dilateLine( ny, [ & ]( int y ) { return Word( w, y, z ); }, [ & ]( int y ) -> uint64_t& { return WordRef( w, y, z ); } );
            }
        for ( int gy = 0; gy < ty; gy++ )
            for ( int w = 0; w < words; w++ )
            {
                bool any = false;
                for ( int gz = 0; gz < tz && !any; gz++ ) any = made( w, gy, gz );
                if ( !any ) continue;
                for ( int y = gy * 8; y < std::min( ny, gy * 8 + 8 ); y++ )
                    dilateLine( nz, [ & ]( int z ) { return Word( w, y, z ); }, [ & ]( int z ) -> uint64_t& { return WordRef( w, y, z ); } );
            }
    }

    void ZoneMask::Add( const ZoneMask& other )
    {
        for ( size_t i = 0; i < other.tiles.size() && i < tiles.size(); i++ )
        {
            if ( other.tiles[ i ] < 0 ) continue;
            const uint64_t* from = other.blocks.data() + size_t( other.tiles[ i ] ) * kTileWords;
            bool any = false;
            for ( size_t k = 0; k < kTileWords && !any; k++ ) any = from[ k ] != 0;
            if ( !any ) continue;
            if ( tiles[ i ] < 0 )
            {
                tiles[ i ] = int32_t( blocks.size() / kTileWords );
                blocks.resize( blocks.size() + kTileWords, 0 );
                from = other.blocks.data() + size_t( other.tiles[ i ] ) * kTileWords;
            }
            uint64_t* to = blocks.data() + size_t( tiles[ i ] ) * kTileWords;
            for ( size_t k = 0; k < kTileWords; k++ ) to[ k ] |= from[ k ];
        }
    }

    void ZoneMask::Remove( const ZoneMask& other )
    {
        for ( size_t i = 0; i < other.tiles.size() && i < tiles.size(); i++ )
        {
            if ( other.tiles[ i ] < 0 || tiles[ i ] < 0 ) continue;
            const uint64_t* from = other.blocks.data() + size_t( other.tiles[ i ] ) * kTileWords;
            uint64_t* to = blocks.data() + size_t( tiles[ i ] ) * kTileWords;
            for ( size_t k = 0; k < kTileWords; k++ ) to[ k ] &= ~from[ k ];
        }
    }

    uint64_t ZoneMask::Count() const
    {
        uint64_t n = 0;
        for ( uint64_t w : blocks ) n += std::bitset<64>( w ).count();
        return n;
    }

    bool ZoneMask::Empty() const
    {
        for ( uint64_t w : blocks ) if ( w ) return false;
        return true;
    }

    //
    // Cube sizes.
    //
    float OpenAirVoxel( float asked, uint64_t budget, double airAtAsked, float maxVoxel )
    {
        // As bake.cpp PickBakeVoxel from a full count: the size where the air just fits 0.9 of the budget.
        const double fits = 0.9 * double( std::max<uint64_t>( 1, budget ) );
        if ( airAtAsked <= fits ) return asked;
        return std::clamp( asked * float( std::cbrt( airAtAsked / fits ) ), asked, std::max( asked, maxVoxel ) );
    }

    int FinestScale( float coarse ) { return std::min( 16, int( std::floor( coarse / 8.0f + 1e-4f ) ) ); }

    int WantedScale( float coarse, float fineWanted )
    {
        // The coarsest at most 10 % past the size wanted (36.4-unit open air: 12.1 in the zones, not 9.1).
        const int finest = FinestScale( coarse );
        if ( finest < 2 ) return finest;
        return std::clamp( int( std::ceil( coarse / ( 1.1f * fineWanted ) - 1e-4f ) ), 2, finest );
    }

    bool NextFine( float coarse, AdaptiveSizes& s )
    {
        if ( s.scale <= 2 ) return false;
        s.scale--;
        s.fine = coarse / float( s.scale );
        return true;
    }

    AdaptiveSizes PickFineVoxel( float coarse, float fineWanted, uint64_t budget, double zoneCoarseAir, bool cheapFinest )
    {
        AdaptiveSizes s;
        s.coarse = coarse;
        const int finest = FinestScale( coarse );
        if ( finest < 2 ) { s.scale = 0; s.fine = coarse; return s; }
        auto fineAir = [ & ]( int k ) { return zoneCoarseAir * double( k ) * k * k * kZoneFineSlack; };
        auto take = [ & ]( int k ) { s.scale = k; s.fine = coarse / float( k ); return s; };
        // 8 or so where it is cheap, else the size wanted or the next coarser ones that fit; failing
        // that, the coarsest (the bake steps on, then bakes the open air alone).
        if ( cheapFinest && coarse / float( finest ) <= kCheapFineMax && fineAir( finest ) <= kCheapShare * double( budget ) ) return take( finest );
        for ( int k = WantedScale( coarse, fineWanted ); k >= 2; k-- )
            if ( fineAir( k ) <= kFineShare * double( budget ) ) return take( k );
        return take( 2 );
    }

    //
    // Covered parts.
    //
    namespace
    {
        // Clears the part of `mask` 6-connected to (x, y, z); returns its cells.
        uint64_t TakePart( ZoneMask& mask, int x0, int y0, int z0 )
        {
            uint64_t cells = 0;
            std::vector<std::array<int, 3>> stack;
            auto take = [ & ]( int x, int y, int z )
            {
                if ( !mask.Cell( x, y, z ) ) return;
                mask.Clear( x, y, z );
                cells++;
                stack.push_back( { x, y, z } );
            };
            take( x0, y0, z0 );
            while ( !stack.empty() )
            {
                const auto c = stack.back();
                stack.pop_back();
                take( c[ 0 ] + 1, c[ 1 ], c[ 2 ] ); take( c[ 0 ] - 1, c[ 1 ], c[ 2 ] );
                take( c[ 0 ], c[ 1 ] + 1, c[ 2 ] ); take( c[ 0 ], c[ 1 ] - 1, c[ 2 ] );
                take( c[ 0 ], c[ 1 ], c[ 2 ] + 1 ); take( c[ 0 ], c[ 1 ], c[ 2 ] - 1 );
            }
            return cells;
        }
    }

    std::vector<CoveredPart> CoveredParts( const ZoneMask& covered )
    {
        std::vector<CoveredPart> parts;
        ZoneMask left = covered;
        // Cell by cell (z, y, then x) as a dense mask was, so each part's cell and the order of parts
        // of the same size stay as they were: rows without a made tile are skipped.
        for ( int z = 0; z < left.nz; z++ )
            for ( int y = 0; y < left.ny; y++ )
                for ( int w = 0; w < left.words; w++ )
                {
                    const int32_t t = left.tiles[ left.TileOf( w, y, z ) ];
                    if ( t < 0 ) continue;
                    const uint64_t& word = left.blocks[ size_t( t ) * ZoneMask::kTileWords + ZoneMask::InTile( y, z ) ];   // TakePart never makes a tile
                    while ( word )   // TakePart clears the part's bits, this word's among them
                    {
                        CoveredPart part;
                        part.x = w * 64 + int( std::bitset<64>( ( word & ( ~word + 1 ) ) - 1 ).count() );
                        part.y = y;
                        part.z = z;
                        part.cells = TakePart( left, part.x, part.y, part.z );
                        parts.push_back( part );
                    }
                }
        std::sort( parts.begin(), parts.end(), []( const CoveredPart& a, const CoveredPart& b ) { return a.cells > b.cells; } );
        return parts;
    }

    void ClearPart( ZoneMask& mask, const CoveredPart& part ) { TakePart( mask, part.x, part.y, part.z ); }

    bool DropGiants( const std::vector<CoveredPart>& parts, uint64_t coveredCells, double zoneAir, float cell, float fine, uint64_t budget,
                     std::vector<char>& dropped, double& restAir )
    {
        // The zones' air per covered cell (their margin), in fine cubes per cell.
        const double perCell = zoneAir / double( std::max<uint64_t>( 1, coveredCells ) );
        const double r = double( cell ) / double( fine ), fineOf = r * r * r * kZoneFineSlack;
        const double allowed = kFineShare * double( budget ) / fineOf;   // zone air (cells) that fits
        dropped.assign( parts.size(), 0 );
        restAir = zoneAir;
        for ( size_t i = 0; i < parts.size(); i++ )
        {
            const double air = double( parts[ i ].cells ) * perCell;
            if ( air <= 0.25 * allowed ) break;   // largest first: the rest are smaller
            dropped[ i ] = 1;
            restAir -= air;
        }
        return restAir <= allowed;
    }

    AdaptiveSizes PickZoneSizes( float coarse, float fineWanted, uint64_t budget, double zoneAir, float cell, uint64_t coveredCells,
                                 const std::function<const std::vector<CoveredPart>&()>& parts, std::vector<char>& dropped, bool finest )
    {
        dropped.clear();
        const double r = double( cell ) / double( coarse ), zoneCoarseAir = zoneAir * r * r * r;
        AdaptiveSizes s = PickFineVoxel( coarse, fineWanted, budget, zoneCoarseAir, finest );
        const int wanted = WantedScale( coarse, fineWanted );
        auto fits = [ & ]( int k ) { return zoneCoarseAir * double( k ) * k * k * kZoneFineSlack <= kFineShare * double( budget ); };
        if ( s.scale < 2 || ( s.scale >= wanted && fits( s.scale ) ) ) return s;
        // Coarser than wanted, or no fit: the finest from the size wanted on at which the zones fit whole,
        // or without their giant parts (which then stay coarse).
        for ( int k = wanted; k >= 2; k-- )
        {
            const float fine = coarse / float( k );
            if ( fits( k ) ) { s.scale = k; s.fine = fine; return s; }
            double rest = 0.0;
            std::vector<char> giant;
            if ( !DropGiants( parts(), coveredCells, zoneAir, cell, fine, budget, giant, rest ) ) continue;
            s.scale = k;
            s.fine = fine;
            if ( std::find( giant.begin(), giant.end(), char( 1 ) ) != giant.end() ) dropped = std::move( giant );
            return s;
        }
        return s;
    }

    //
    // The stitch.
    //
    namespace
    {
        constexpr int kDir[ 6 ][ 3 ] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };

        struct Union
        {
            std::vector<uint32_t> parent;
            explicit Union( size_t n ) : parent( n ) { std::iota( parent.begin(), parent.end(), 0u ); }
            uint32_t Find( uint32_t a )
            {
                while ( parent[ a ] != a ) { parent[ a ] = parent[ parent[ a ] ]; a = parent[ a ]; }
                return a;
            }
            void Join( uint32_t a, uint32_t b ) { a = Find( a ); b = Find( b ); if ( a != b ) parent[ b ] = a; }
        };

        // A face where a fine room meets coarse air across a zone's border.
        struct SeamFace { uint32_t fineRoom, coarseRoom; int x, y, z; int dir; };
        constexpr size_t kMaxSeamFaces = 8000000;   // 190 MB at most; past it the last seams get no portal

        // A portal made from seam faces (one connected patch): its centre, facing and size as the bake's
        // step 6 measures a patch (main direction of its faces in its plane).
        Portal SeamPortal( const SoundMap& fine, const std::vector<const SeamFace*>& faces, int a, int b )
        {
            const float v = fine.voxel, vm = v * kMetresPerUnit;
            Portal p;
            p.a = a;
            p.b = b;
            Vec3 sum, normal;
            std::vector<Vec3> points;
            points.reserve( faces.size() );
            for ( const SeamFace* f : faces )
            {
                const Vec3 dir{ float( kDir[ f->dir ][ 0 ] ), float( kDir[ f->dir ][ 1 ] ), float( kDir[ f->dir ][ 2 ] ) };
                const Vec3 c = Vec3{ fine.origin.x + ( f->x + 0.5f ) * v, fine.origin.y + ( f->y + 0.5f ) * v, fine.origin.z + ( f->z + 0.5f ) * v } + dir * ( 0.5f * v );
                normal = normal + dir;   // from the fine room (a) to the coarse air (b)
                sum = sum + c;
                points.push_back( c );
            }
            p.center = sum * ( 1.0f / float( points.size() ) );
            const float nl = std::sqrt( Dot( normal, normal ) );
            p.normal = nl > 1e-6f ? normal * ( 1.0f / nl ) : Vec3{ 1, 0, 0 };
            for ( int k = 0; k < 3; k++ )
            {
                const float c = k == 0 ? p.normal.x : ( k == 1 ? p.normal.y : p.normal.z );
                if ( std::fabs( c ) >= 0.95f ) { p.normal = { k == 0 ? ( c > 0 ? 1.0f : -1.0f ) : 0.0f, k == 1 ? ( c > 0 ? 1.0f : -1.0f ) : 0.0f, k == 2 ? ( c > 0 ? 1.0f : -1.0f ) : 0.0f }; break; }
            }
            const Vec3 helper = std::fabs( p.normal.z ) < 0.9f ? Vec3{ 0, 0, 1 } : Vec3{ 1, 0, 0 };
            Vec3 u{ helper.y * p.normal.z - helper.z * p.normal.y, helper.z * p.normal.x - helper.x * p.normal.z, helper.x * p.normal.y - helper.y * p.normal.x };
            u = u * ( 1.0f / std::max( 1e-6f, std::sqrt( Dot( u, u ) ) ) );
            const Vec3 w{ p.normal.y * u.z - p.normal.z * u.y, p.normal.z * u.x - p.normal.x * u.z, p.normal.x * u.y - p.normal.y * u.x };
            double suu = 0, svv = 0, suv = 0;
            for ( const Vec3& q : points )
            {
                const Vec3 d = q - p.center;
                const double du = Dot( d, u ), dv = Dot( d, w );
                suu += du * du; svv += dv * dv; suv += du * dv;
            }
            const double angle = 0.5 * std::atan2( 2.0 * suv, suu - svv );
            const Vec3 au = u * float( std::cos( angle ) ) + w * float( std::sin( angle ) );
            const Vec3 av = w * float( std::cos( angle ) ) - u * float( std::sin( angle ) );
            float umin = 1e30f, umax = -1e30f, vmin = 1e30f, vmax = -1e30f;
            for ( const Vec3& q : points )
            {
                const Vec3 d = q - p.center;
                umin = std::min( umin, Dot( d, au ) ); umax = std::max( umax, Dot( d, au ) );
                vmin = std::min( vmin, Dot( d, av ) ); vmax = std::max( vmax, Dot( d, av ) );
            }
            const float pw = umax - umin + v, ph = vmax - vmin + v;
            p.width = std::max( pw, ph );
            p.height = std::min( pw, ph );
            p.axisU = pw >= ph ? au : av;
            p.axisV = pw >= ph ? av : au;
            p.area = float( faces.size() ) * vm * vm;
            p.saddle = 0.5f * p.height;
            return p;
        }

        // The axis (0-2) a unit normal lies along, or -1.
        int AxisOf( Vec3 n )
        {
            if ( std::fabs( n.x ) >= 0.95f ) return 0;
            if ( std::fabs( n.y ) >= 0.95f ) return 1;
            if ( std::fabs( n.z ) >= 0.95f ) return 2;
            return -1;
        }
        float Along( Vec3 v, int k ) { return k == 0 ? v.x : ( k == 1 ? v.y : v.z ); }

        // Portals between the same two rooms (one of them a joined room, `joined`), facing along one
        // axis, in one plane and touching (both within `gap`): merged into one, as the bake would have
        // measured the whole opening. The rest stay as they are, in order.
        std::vector<Portal> MergePieces( std::vector<Portal> portals, const std::vector<char>& joined, float gap )
        {
            const size_t n = portals.size();
            struct Box { float lo[ 3 ], hi[ 3 ]; };
            std::vector<Box> box( n );
            std::vector<int> axis( n, -1 );
            std::map<std::pair<int, int>, std::vector<uint32_t>> byPair;
            for ( size_t i = 0; i < n; i++ )
            {
                const Portal& p = portals[ i ];
                const Vec3 u = p.axisU * ( 0.5f * p.width ), w = p.axisV * ( 0.5f * p.height );
                for ( int k = 0; k < 3; k++ )
                {
                    const float e = std::fabs( Along( u, k ) ) + std::fabs( Along( w, k ) );
                    box[ i ].lo[ k ] = Along( p.center, k ) - e;
                    box[ i ].hi[ k ] = Along( p.center, k ) + e;
                }
                axis[ i ] = AxisOf( p.normal );
                if ( axis[ i ] < 0 || p.a < 0 || p.b < 0 || size_t( p.a ) >= joined.size() || size_t( p.b ) >= joined.size() ) continue;
                if ( !joined[ size_t( p.a ) ] && !joined[ size_t( p.b ) ] ) continue;
                byPair[ { std::min( p.a, p.b ), std::max( p.a, p.b ) } ].push_back( uint32_t( i ) );
            }
            Union uf( n );
            bool any = false;
            for ( const auto& [ pair, list ] : byPair )
            {
                (void)pair;
                if ( list.size() < 2 || list.size() > 4000 ) continue;
                for ( size_t x = 0; x < list.size(); x++ )
                    for ( size_t y = x + 1; y < list.size(); y++ )
                    {
                        const uint32_t i = list[ x ], j = list[ y ];
                        const int k = axis[ i ];
                        if ( axis[ j ] != k || std::fabs( Along( portals[ i ].center, k ) - Along( portals[ j ].center, k ) ) > gap ) continue;
                        bool touch = true;
                        for ( int q = 0; q < 3 && touch; q++ )
                            if ( q != k ) touch = box[ i ].lo[ q ] <= box[ j ].hi[ q ] + gap && box[ j ].lo[ q ] <= box[ i ].hi[ q ] + gap;
                        if ( touch ) { uf.Join( i, j ); any = true; }
                    }
            }
            if ( !any ) return portals;
            std::map<uint32_t, std::vector<uint32_t>> groups;
            for ( uint32_t i = 0; i < n; i++ ) groups[ uf.Find( i ) ].push_back( i );
            std::vector<Portal> out;
            out.reserve( n );
            std::vector<char> done( n, 0 );
            for ( uint32_t i = 0; i < n; i++ )
            {
                if ( done[ i ] ) continue;
                const std::vector<uint32_t>& g = groups[ uf.Find( i ) ];
                for ( uint32_t m : g ) done[ m ] = 1;
                if ( g.size() == 1 ) { out.push_back( std::move( portals[ i ] ) ); continue; }
                uint32_t rep = g[ 0 ];
                for ( uint32_t m : g ) if ( portals[ m ].area > portals[ rep ].area ) rep = m;
                Portal q = portals[ rep ];
                const int k = axis[ rep ];
                Box all = box[ g[ 0 ] ];
                double area = 0, cx = 0, cy = 0, cz = 0;
                for ( uint32_t m : g )
                {
                    const Portal& p = portals[ m ];
                    for ( int a = 0; a < 3; a++ ) { all.lo[ a ] = std::min( all.lo[ a ], box[ m ].lo[ a ] ); all.hi[ a ] = std::max( all.hi[ a ], box[ m ].hi[ a ] ); }
                    const double wgt = std::max( 1e-4f, p.area );
                    area += p.area;
                    cx += p.center.x * wgt; cy += p.center.y * wgt; cz += p.center.z * wgt;
                    q.saddle = std::max( q.saddle, p.saddle );
                    q.doorCover = std::max( q.doorCover, p.doorCover );
                    q.areaportal = q.areaportal || p.areaportal;
                    for ( int d : p.areaportalDoors ) if ( std::find( q.areaportalDoors.begin(), q.areaportalDoors.end(), d ) == q.areaportalDoors.end() ) q.areaportalDoors.push_back( d );
                }
                double wsum = 0;
                for ( uint32_t m : g ) wsum += std::max( 1e-4f, portals[ m ].area );
                q.center = { float( cx / wsum ), float( cy / wsum ), float( cz / wsum ) };
                q.area = float( area );
                const int e1 = k == 0 ? 1 : 0, e2 = k == 2 ? 1 : 2;
                const float l1 = all.hi[ e1 ] - all.lo[ e1 ], l2 = all.hi[ e2 ] - all.lo[ e2 ];
                const Vec3 a1{ e1 == 0 ? 1.0f : 0.0f, e1 == 1 ? 1.0f : 0.0f, 0.0f }, a2{ 0.0f, e2 == 1 ? 1.0f : 0.0f, e2 == 2 ? 1.0f : 0.0f };
                q.width = std::max( l1, l2 );
                q.height = std::min( l1, l2 );
                q.axisU = l1 >= l2 ? a1 : a2;
                q.axisV = l1 >= l2 ? a2 : a1;
                q.door = -1;
                q.doors.clear();
                q.doorShut.clear();
                out.push_back( std::move( q ) );
            }
            return out;
        }

        // Joins the coarse pass (whole map) and the fine pass (zones) into one map: `fine` becomes it.
        bool Stitch( const BakeInput& in, std::shared_ptr<SoundMap> coarse, SoundMap& fine, const ZoneMask& zone, int k, std::string& error )
        {
            const geo::World& world = *in.world;
            const size_t nF = fine.regions.size(), nC = coarse->regions.size();
            const float C = coarse->voxel;
            // A fine cube the coarse grid answers for: out of the zone, and not flooded by the fine pass
            // (which went beyond the zone only under a roof).
            auto deferred = [ & ]( int x, int y, int z )
            {
                return x >= 0 && y >= 0 && z >= 0 && x < fine.nx && y < fine.ny && z < fine.nz && !zone.Fine( x, y, z ) && fine.VoxelRegion( x, y, z ) == 0;
            };

            // 1. Where the fine rooms meet coarse air across the zones' border; and the fine grid's
            // bricks that hold air (they are zone bricks).
            const int fbx = fine.BricksX(), fby = fine.BricksY(), fbz = fine.BricksZ();
            std::vector<uint64_t> zoneBricks( ( size_t( fbx ) * fby * fbz + 63 ) / 64, 0 );
            auto markBrick = [ & ]( int i, int j, int l )
            {
                if ( i < 0 || j < 0 || l < 0 || i >= fbx || j >= fby || l >= fbz ) return;
                const size_t b = size_t( i ) + size_t( fbx ) * ( size_t( j ) + size_t( fby ) * size_t( l ) );
                zoneBricks[ b >> 6 ] |= uint64_t( 1 ) << ( b & 63 );
            };
            std::unordered_map<uint64_t, uint64_t> contact;   // fine room << 32 | coarse room -> faces
            std::vector<SeamFace> seam;
            fine.ForEachAir( [ & ]( int x, int y, int z, uint16_t id )
            {
                markBrick( x / kBrick, y / kBrick, z / kBrick );
                for ( int f = 0; f < 6; f++ )
                {
                    const int xx = x + kDir[ f ][ 0 ], yy = y + kDir[ f ][ 1 ], zz = z + kDir[ f ][ 2 ];
                    if ( !deferred( xx, yy, zz ) ) continue;
                    const uint16_t c = coarse->VoxelRegion( xx / k, yy / k, zz / k );
                    if ( !c || size_t( c ) > nC || size_t( id ) > nF ) continue;
                    // Only where the cube beyond is open: a wall there (thinner than a coarse cube, which
                    // the coarse air ran through) is no seam.
                    const float v = fine.voxel;
                    const Vec3 from{ fine.origin.x + ( x + 0.5f ) * v, fine.origin.y + ( y + 0.5f ) * v, fine.origin.z + ( z + 0.5f ) * v };
                    if ( world.FirstHit( from, from + Vec3{ float( kDir[ f ][ 0 ] ), float( kDir[ f ][ 1 ] ), float( kDir[ f ][ 2 ] ) } * v ) < 1.0f ) continue;
                    contact[ ( uint64_t( id - 1 ) << 32 ) | uint64_t( c - 1 ) ]++;
                    if ( seam.size() < kMaxSeamFaces ) seam.push_back( { uint32_t( id - 1 ), uint32_t( c - 1 ), x, y, z, f } );
                }
            } );

            // 2. Each coarse room's part out of the zones (what it still answers for).
            struct Part { uint64_t cubes = 0; double sx = 0, sy = 0, sz = 0; Vec3 lo{ 1e30f, 1e30f, 1e30f }, hi{ -1e30f, -1e30f, -1e30f }; };
            std::vector<Part> part( nC );
            coarse->ForEachAir( [ & ]( int x, int y, int z, uint16_t id )
            {
                if ( zone.Cell( x, y, z ) || size_t( id ) > nC ) return;
                Part& p = part[ size_t( id - 1 ) ];
                const Vec3 c{ coarse->origin.x + ( x + 0.5f ) * C, coarse->origin.y + ( y + 0.5f ) * C, coarse->origin.z + ( z + 0.5f ) * C };
                p.cubes++;
                p.sx += c.x; p.sy += c.y; p.sz += c.z;
                p.lo = { std::min( p.lo.x, c.x - 0.5f * C ), std::min( p.lo.y, c.y - 0.5f * C ), std::min( p.lo.z, c.z - 0.5f * C ) };
                p.hi = { std::max( p.hi.x, c.x + 0.5f * C ), std::max( p.hi.y, c.y + 0.5f * C ), std::max( p.hi.z, c.z + 0.5f * C ) };
            } );

            // 3. Rooms joined across the seam: a fine room joins the coarse room of its kind (both outdoors:
            // the street in a zone's margin is the street outside it; or both indoors) it touches most,
            // and only that one: two coarse rooms the coarse pass kept apart (a yard and the field behind
            // its gate) stay apart. Every other contact is a seam portal (below). A piece too small to be a
            // room (under finalMinRegionM3) with none of its kind to join takes the one it touches most, as
            // the bake's small pieces do across indoor and open air: a sliver of a cave the border cut off
            // is too small to be indoors itself, and touches the cave by too few faces for a seam portal
            // (gm_boreas at 12/36: 3 such slivers; round 13).
            Union uf( nF + nC );
            {
                std::vector<uint64_t> most( nF, 0 ), mostAny( nF, 0 );
                std::vector<int64_t> into( nF, -1 ), intoAny( nF, -1 );
                for ( const auto& [ key, faces ] : contact )
                {
                    const uint32_t a = uint32_t( key >> 32 ), c = uint32_t( key & 0xFFFFFFFFu );
                    if ( faces > mostAny[ a ] || ( faces == mostAny[ a ] && int64_t( c ) < intoAny[ a ] ) ) { mostAny[ a ] = faces; intoAny[ a ] = int64_t( c ); }
                    if ( fine.regions[ a ].indoor != coarse->regions[ c ].indoor ) continue;
                    if ( faces > most[ a ] || ( faces == most[ a ] && int64_t( c ) < into[ a ] ) ) { most[ a ] = faces; into[ a ] = int64_t( c ); }
                }
                for ( uint32_t a = 0; a < nF; a++ )
                {
                    if ( into[ a ] < 0 && fine.regions[ a ].volume < in.settings.finalMinRegionM3 ) into[ a ] = intoAny[ a ];
                    if ( into[ a ] >= 0 ) uf.Join( uint32_t( nF + uint32_t( into[ a ] ) ), a );
                }
            }

            // A fine room with no doorway that touches no coarse air and holds no person or seed came from
            // a zone seed alone: a pocket the coarse cubes leaked into (a wall in a coarse cube's outer
            // eighth doesn't count, bake.cpp Rasterize) that is sealed at the fine size. A uniform bake at that size
            // never reaches it, so it is left out (round 13: 6 of toska's 9 sealed rooms, 6-43 m3).
            // A room only props or brush entities seeded (not people) is as good as no room while it is
            // this small: a cavity under terrain, or a gap beside a brush, that holds a prop's origin (gm_boreas
            // at 12/36: 30 of 35 sealed rooms are under 5 m3).
            constexpr float kPocketSeedM3 = 12.0f;
            std::vector<char> pocket( nF, 0 );
            {
                std::vector<char> linked( nF, 0 ), seeded( nF, 0 );
                for ( const Portal& p : fine.portals )
                    for ( int r : { p.a, p.b } ) if ( r >= 0 && size_t( r ) < nF ) linked[ size_t( r ) ] = 1;
                for ( const auto& [ key, faces ] : contact ) { (void)faces; linked[ size_t( key >> 32 ) ] = 1; }
                auto seededAt = [ & ]( Vec3 p, std::vector<char>& mark )   // the room a seed floods, as FloodAir places it (bake.cpp)
                {
                    const float v = fine.voxel;
                    const int sx = int( std::floor( ( p.x - fine.origin.x ) / v ) ), sy = int( std::floor( ( p.y - fine.origin.y ) / v ) ), sz = int( std::floor( ( p.z - fine.origin.z ) / v ) );
                    for ( int r = 0; r <= 3; r++ )
                        for ( int dz = -r; dz <= r; dz++ )
                            for ( int dy = -r; dy <= r; dy++ )
                                for ( int dx = -r; dx <= r; dx++ )
                                {
                                    const uint16_t id = fine.VoxelRegion( sx + dx, sy + dy, sz + dz );
                                    if ( id > 0 && size_t( id ) <= nF ) { mark[ size_t( id - 1 ) ] = 1; return; }
                                }
                };
                for ( const Vec3& p : in.people ) seededAt( p, linked );
                for ( const Vec3& p : in.teleports ) seededAt( p, linked );
                for ( const Vec3& p : in.seeds ) seededAt( p, seeded );
                for ( size_t a = 0; a < nF; a++ ) pocket[ a ] = !linked[ a ] && ( !seeded[ a ] || fine.regions[ a ].volume < kPocketSeedM3 );
            }

            // 4. The rooms: the fine pass's first, in order, then the coarse rooms with air out of the zones.
            std::vector<int> finalOf( nF + nC, -1 ), rootFinal( nF + nC, -1 );
            int count = 0;
            auto assign = [ & ]( uint32_t node ) { const uint32_t r = uf.Find( node ); if ( rootFinal[ r ] < 0 ) rootFinal[ r ] = count++; finalOf[ node ] = rootFinal[ r ]; };
            for ( uint32_t a = 0; a < nF; a++ ) if ( !pocket[ a ] ) assign( a );
            for ( uint32_t c = 0; c < nC; c++ ) if ( part[ c ].cubes > 0 ) assign( uint32_t( nF + c ) );
            if ( count > 65000 ) { error = "too many rooms"; return false; }
            std::vector<std::vector<uint32_t>> members( static_cast<size_t>( count ) );
            for ( uint32_t node = 0; node < nF + nC; node++ ) if ( finalOf[ node ] >= 0 ) members[ size_t( finalOf[ node ] ) ].push_back( node );

            // 5. Each room: a fine room as it was; a room with coarse parts takes its acoustics from the
            // coarse room with the most air out of the zones (outdoors: the open air's), and its size,
            // bounds, centroid and faces from all its parts (the coarse ones' share out of the zones, in
            // fine cubes).
            const double k3 = double( k ) * k * k, k2 = double( k ) * k;
            std::vector<Region> regions( static_cast<size_t>( count ) );
            std::vector<std::pair<int, int>> spaceKey( static_cast<size_t>( count ) );
            for ( int r = 0; r < count; r++ )
            {
                int base = -1;
                uint64_t most = 0;
                for ( uint32_t node : members[ size_t( r ) ] )
                    if ( node >= nF && part[ node - nF ].cubes > most ) { most = part[ node - nF ].cubes; base = int( node ); }
                if ( base < 0 )
                {
                    const uint32_t a = members[ size_t( r ) ][ 0 ];
                    regions[ size_t( r ) ] = fine.regions[ a ];
                    spaceKey[ size_t( r ) ] = { 0, fine.regions[ a ].space >= 0 ? fine.regions[ a ].space : -1 - int( a ) };
                    continue;
                }
                const Region& b = coarse->regions[ size_t( base ) - nF ];
                Region g = b;
                double voxels = 0, volume = 0, surface = 0, openings = 0, cx = 0, cy = 0, cz = 0, sky = 0, open = 0;
                std::map<uint16_t, double> walls;
                Vec3 lo{ 1e30f, 1e30f, 1e30f }, hi{ -1e30f, -1e30f, -1e30f };
                auto grow = [ & ]( Vec3 a, Vec3 c )
                {
                    lo = { std::min( lo.x, a.x ), std::min( lo.y, a.y ), std::min( lo.z, a.z ) };
                    hi = { std::max( hi.x, c.x ), std::max( hi.y, c.y ), std::max( hi.z, c.z ) };
                };
                for ( uint32_t node : members[ size_t( r ) ] )
                {
                    if ( node >= nF )
                    {
                        const Region& c = coarse->regions[ node - nF ];
                        const Part& p = part[ node - nF ];
                        const double share = double( p.cubes ) / double( std::max<uint32_t>( 1, c.voxels ) );
                        voxels += double( p.cubes ) * k3;
                        volume += c.volume * share;
                        surface += c.surface * share;
                        openings += c.openings * share;
                        cx += p.sx * k3; cy += p.sy * k3; cz += p.sz * k3;
                        grow( p.lo, p.hi );
                        for ( const auto& [ m, n ] : c.wallFaces ) walls[ m ] += double( n ) * share * k2;
                        sky += double( c.skyFaces ) * share * k2;
                        open += double( c.openFaces ) * share * k2;
                        g.peak = std::max( g.peak, c.peak );
                    }
                    else
                    {
                        const Region& f = fine.regions[ node ];
                        voxels += f.voxels;
                        volume += f.volume;
                        surface += f.surface;
                        openings += f.openings;
                        cx += double( f.centroid.x ) * f.voxels; cy += double( f.centroid.y ) * f.voxels; cz += double( f.centroid.z ) * f.voxels;
                        grow( f.mins, f.maxs );
                        for ( const auto& [ m, n ] : f.wallFaces ) walls[ m ] += double( n );
                        sky += f.skyFaces;
                        open += f.openFaces;
                        g.peak = std::max( g.peak, f.peak );
                    }
                }
                const double n = std::max( 1.0, voxels );
                g.voxels = uint32_t( std::min( voxels, 4.0e9 ) );
                g.volume = float( volume );
                g.surface = float( surface );
                g.openings = float( openings );
                g.centroid = { float( cx / n ), float( cy / n ), float( cz / n ) };
                g.mins = lo;
                g.maxs = hi;
                g.wallFaces.clear();
                for ( const auto& [ m, faces ] : walls ) if ( faces >= 0.5 ) g.wallFaces.push_back( { m, uint32_t( std::min( faces + 0.5, 4.0e9 ) ) } );
                g.skyFaces = uint32_t( std::min( sky + 0.5, 4.0e9 ) );
                g.openFaces = uint32_t( std::min( open + 0.5, 4.0e9 ) );
                regions[ size_t( r ) ] = g;
                spaceKey[ size_t( r ) ] = { 1, b.space >= 0 ? b.space : -1 - base };
            }
            {
                std::map<std::pair<int, int>, int> spaces;
                for ( int r = 0; r < count; r++ )
                {
                    const auto it = spaces.try_emplace( spaceKey[ size_t( r ) ], int( spaces.size() ) ).first;
                    regions[ size_t( r ) ].space = it->second;
                    regions[ size_t( r ) ].portals.clear();
                }
            }

            // 6. Portals: the fine pass's between rooms still apart; the coarse pass's out of the zones;
            // and the seam's (an indoor room meeting outdoor air across the border, or the other way).
            std::vector<Portal> portals;
            for ( const Portal& p : fine.portals )
            {
                if ( p.a < 0 || p.b < 0 || size_t( p.a ) >= nF || size_t( p.b ) >= nF ) continue;
                const int a = finalOf[ size_t( p.a ) ], b = finalOf[ size_t( p.b ) ];
                if ( a == b ) continue;
                Portal q = p;
                q.a = a;
                q.b = b;
                portals.push_back( q );
            }
            auto coarseOutside = [ & ]( const Portal& p )   // a coarse portal between two rooms out of the zones
            {
                if ( !part[ size_t( p.a ) ].cubes || !part[ size_t( p.b ) ].cubes ) return false;
                const int cx = int( std::floor( ( p.center.x - coarse->origin.x ) / C ) ), cy = int( std::floor( ( p.center.y - coarse->origin.y ) / C ) ), cz = int( std::floor( ( p.center.z - coarse->origin.z ) / C ) );
                return !zone.Cell( cx, cy, cz );
            };
            for ( const Portal& p : coarse->portals )
            {
                if ( p.a < 0 || p.b < 0 || size_t( p.a ) >= nC || size_t( p.b ) >= nC || !coarseOutside( p ) ) continue;
                const int a = finalOf[ nF + size_t( p.a ) ], b = finalOf[ nF + size_t( p.b ) ];
                if ( a == b ) continue;
                Portal q = p;
                q.a = a;
                q.b = b;
                portals.push_back( q );
            }
            if ( !seam.empty() )
            {
                std::sort( seam.begin(), seam.end(), [ & ]( const SeamFace& p, const SeamFace& q )
                {
                    const int pa = finalOf[ p.fineRoom ], pb = finalOf[ nF + p.coarseRoom ], qa = finalOf[ q.fineRoom ], qb = finalOf[ nF + q.coarseRoom ];
                    return pa < qa || ( pa == qa && ( pb < qb || ( pb == qb && ( p.z < q.z || ( p.z == q.z && ( p.y < q.y || ( p.y == q.y && p.x < q.x ) ) ) ) ) ) );
                } );
                auto key = []( int x, int y, int z ) { return ( uint64_t( uint32_t( x ) & 0x1FFFFFu ) << 42 ) | ( uint64_t( uint32_t( y ) & 0x1FFFFFu ) << 21 ) | uint64_t( uint32_t( z ) & 0x1FFFFFu ); };
                for ( size_t i = 0; i < seam.size(); )
                {
                    const int a = finalOf[ seam[ i ].fineRoom ], b = finalOf[ nF + seam[ i ].coarseRoom ];
                    size_t j = i;
                    while ( j < seam.size() && finalOf[ seam[ j ].fineRoom ] == a && finalOf[ nF + seam[ j ].coarseRoom ] == b ) j++;
                    if ( a != b )
                    {
                        // Connected patches (cubes touching, corners too), as the bake's step 6.
                        const size_t n = j - i;
                        Union patch( n );
                        std::unordered_map<uint64_t, uint32_t> cell;
                        for ( size_t q = 0; q < n; q++ ) cell[ key( seam[ i + q ].x, seam[ i + q ].y, seam[ i + q ].z ) ] = uint32_t( q );
                        for ( size_t q = 0; q < n; q++ )
                            for ( int dz = -1; dz <= 1; dz++ )
                                for ( int dy = -1; dy <= 1; dy++ )
                                    for ( int dx = -1; dx <= 1; dx++ )
                                    {
                                        const auto it = cell.find( key( seam[ i + q ].x + dx, seam[ i + q ].y + dy, seam[ i + q ].z + dz ) );
                                        if ( it != cell.end() ) patch.Join( uint32_t( q ), it->second );
                                    }
                        std::map<uint32_t, std::vector<const SeamFace*>> groups;
                        for ( size_t q = 0; q < n; q++ ) groups[ patch.Find( uint32_t( q ) ) ].push_back( &seam[ i + q ] );
                        for ( const auto& [ root, faces ] : groups )
                        {
                            (void)root;
                            if ( faces.size() <= 2 ) continue;   // a speck (the bake folds those too)
                            portals.push_back( SeamPortal( fine, faces, a, b ) );
                        }
                    }
                    i = j;
                }
            }
            // A room with coarse parts left with no doorway keeps its coarse doorways into the zones, as the
            // coarse pass found them: the fine pass has no air on that side (its column cap is lower than
            // the coarse one beside a tall building, or a slit only the coarse gap rescue opened), so the
            // fine rooms it joined don't reach on (toska: a 30,000 m3 outdoor room above a block of
            // flats). The other side is that coarse room's, or the fine room its air becomes there.
            {
                std::vector<char> linked( static_cast<size_t>( count ), 0 );
                for ( const Portal& p : portals ) { linked[ size_t( p.a ) ] = 1; linked[ size_t( p.b ) ] = 1; }
                auto sideOf = [ & ]( const Portal& p, int c, float sign ) -> int
                {
                    if ( part[ size_t( c ) ].cubes > 0 ) return finalOf[ nF + size_t( c ) ];
                    // The fine room most cubes on that side hold, up to a coarse cube into it.
                    std::map<int, int> votes;
                    const float v = fine.voxel;
                    for ( float s = 0.25f; s <= 1.01f; s += 0.25f )
                    {
                        const Vec3 q = p.center + p.normal * ( sign * s * C );
                        const int x = int( std::floor( ( q.x - fine.origin.x ) / v ) ), y = int( std::floor( ( q.y - fine.origin.y ) / v ) ), z = int( std::floor( ( q.z - fine.origin.z ) / v ) );
                        for ( int dz = -1; dz <= 1; dz++ )
                            for ( int dy = -1; dy <= 1; dy++ )
                                for ( int dx = -1; dx <= 1; dx++ )
                                {
                                    const uint16_t id = fine.VoxelRegion( x + dx, y + dy, z + dz );
                                    if ( id > 0 && size_t( id ) <= nF && finalOf[ id - 1 ] >= 0 ) votes[ finalOf[ id - 1 ] ]++;
                                }
                    }
                    int best = -1, most = 0;
                    for ( const auto& [ room, n ] : votes ) if ( n > most ) { most = n; best = room; }
                    return best;
                };
                auto cut = [ & ]( int c ) { return part[ size_t( c ) ].cubes > 0 && !linked[ size_t( finalOf[ nF + size_t( c ) ] ) ]; };
                for ( const Portal& p : coarse->portals )
                {
                    if ( p.a < 0 || p.b < 0 || size_t( p.a ) >= nC || size_t( p.b ) >= nC || coarseOutside( p ) || ( !cut( p.a ) && !cut( p.b ) ) ) continue;
                    const int a = sideOf( p, p.a, -1.0f ), b = sideOf( p, p.b, 1.0f );
                    if ( a < 0 || b < 0 || a == b ) continue;
                    Portal q = p;
                    q.a = a;
                    q.b = b;
                    portals.push_back( q );
                }
            }
            // One opening in pieces: where the zone's border cuts an opening, each side can be several
            // fine rooms (a tall gate's air cut in floors), each joined to the room beyond, so the
            // pieces become portals between the same two rooms, side by side in one plane. They are one
            // doorway again (LinkDoors then finds its door over the whole of it).
            {
                std::vector<char> joined( static_cast<size_t>( count ), 0 );
                for ( int r = 0; r < count; r++ ) joined[ size_t( r ) ] = members[ size_t( r ) ].size() > 1 || members[ size_t( r ) ][ 0 ] >= nF;
                portals = MergePieces( std::move( portals ), joined, 0.5f * fine.voxel );
            }
            for ( size_t pi = 0; pi < portals.size(); pi++ )
            {
                regions[ size_t( portals[ pi ].a ) ].portals.push_back( int( pi ) );
                regions[ size_t( portals[ pi ].b ) ].portals.push_back( int( pi ) );
            }

            // 7. The grid. Zone bricks: those with a cube in the zone or with fine air. In them, a cube
            // out of the zone that the fine pass didn't flood is the coarse grid's (kCoarseHere).
            zone.ForEachCell( [ & ]( int cx, int cy, int cz )
            {
                for ( int l = ( cz * k ) / kBrick; l <= ( cz * k + k - 1 ) / kBrick; l++ )
                    for ( int j = ( cy * k ) / kBrick; j <= ( cy * k + k - 1 ) / kBrick; j++ )
                        for ( int i = ( cx * k ) / kBrick; i <= ( cx * k + k - 1 ) / kBrick; i++ ) markBrick( i, j, l );
            } );
            std::vector<uint16_t> cubes( kBrickVoxels );
            for ( int l = 0; l < fbz; l++ )
                for ( int j = 0; j < fby; j++ )
                    for ( int i = 0; i < fbx; i++ )
                    {
                        const size_t b = size_t( i ) + size_t( fbx ) * ( size_t( j ) + size_t( fby ) * size_t( l ) );
                        if ( !( ( zoneBricks[ b >> 6 ] >> ( b & 63 ) ) & 1 ) ) continue;
                        // Wholly in the zone: nothing to mark.
                        bool whole = true;
                        for ( int cz = ( l * kBrick ) / k; cz <= ( l * kBrick + kBrick - 1 ) / k && whole; cz++ )
                            for ( int cy = ( j * kBrick ) / k; cy <= ( j * kBrick + kBrick - 1 ) / k && whole; cy++ )
                                for ( int cx = ( i * kBrick ) / k; cx <= ( i * kBrick + kBrick - 1 ) / k && whole; cx++ )
                                    whole = zone.Cell( cx, cy, cz );
                        if ( whole ) continue;
                        fine.GetBrick( i, j, l, cubes.data() );
                        bool changed = false;
                        for ( int q = 0; q < kBrickVoxels; q++ )
                        {
                            const int x = i * kBrick + ( q & ( kBrick - 1 ) ), y = j * kBrick + ( ( q / kBrick ) & ( kBrick - 1 ) ), z = l * kBrick + q / ( kBrick * kBrick );
                            if ( cubes[ size_t( q ) ] != 0 || x >= fine.nx || y >= fine.ny || z >= fine.nz || zone.Fine( x, y, z ) ) continue;
                            cubes[ size_t( q ) ] = SoundMap::kCoarseHere;
                            changed = true;
                        }
                        if ( changed ) fine.SetBrick( i, j, l, cubes.data() );
                    }
            std::vector<uint16_t> fineTo( nF + 1, 0 ), coarseTo( nC + 1, 0 );
            for ( size_t a = 0; a < nF; a++ ) fineTo[ a + 1 ] = uint16_t( finalOf[ a ] + 1 );
            for ( size_t c = 0; c < nC; c++ ) if ( finalOf[ nF + c ] >= 0 ) coarseTo[ c + 1 ] = uint16_t( finalOf[ nF + c ] + 1 );
            fine.RemapRegions( fineTo );
            coarse->RemapRegions( coarseTo );

            // Door cuts (for LinkDoors): the fine pass's, and the coarse pass's out of the zones.
            for ( const DoorCut& cut : coarse->doorCuts )
            {
                const Vec3 c = ( cut.mins + cut.maxs ) * 0.5f;
                if ( !zone.Cell( int( std::floor( ( c.x - coarse->origin.x ) / C ) ), int( std::floor( ( c.y - coarse->origin.y ) / C ) ), int( std::floor( ( c.z - coarse->origin.z ) / C ) ) ) ) fine.doorCuts.push_back( cut );
            }
            fine.regions = std::move( regions );
            fine.portals = std::move( portals );
            // The coarse grid keeps only its cubes.
            coarse->regions = {};
            coarse->portals = {};
            coarse->doors = {};
            coarse->doorCuts = {};
            coarse->materials = {};
            fine.AttachCoarse( coarse, k );
            for ( int l = 0; l < fbz; l++ )
                for ( int j = 0; j < fby; j++ )
                    for ( int i = 0; i < fbx; i++ )
                    {
                        const size_t b = size_t( i ) + size_t( fbx ) * ( size_t( j ) + size_t( fby ) * size_t( l ) );
                        if ( ( zoneBricks[ b >> 6 ] >> ( b & 63 ) ) & 1 ) fine.MarkZoneBrick( i, j, l );
                    }
            fine.Compact();
            return true;
        }

        void AddStats( BakeStats& s, const BakeStats& c )
        {
            s.solidVoxels += c.solidVoxels;
            s.basins += c.basins;
            s.skyboxes = std::max( s.skyboxes, c.skyboxes );
            s.openMerges += c.openMerges;
            s.doorCuts += c.doorCuts;
            s.doorCutSeconds += c.doorCutSeconds;
            s.rescuedVoxels += c.rescuedVoxels;
            s.gapDoorways += c.gapDoorways;
            s.pocketVoxelsLeftOut += c.pocketVoxelsLeftOut;
            s.pocketsLeftOut += c.pocketsLeftOut;
            for ( int i = 0; i < 8; i++ ) s.phaseSeconds[ i ] += c.phaseSeconds[ i ];
            s.peakBytes = std::max( s.peakBytes, c.peakBytes );
        }
    }

    //
    // Ultra.
    //
    bool BakeAdaptive( const BakeInput& in, SoundMap& out, std::string& error )
    {
        if ( !in.world ) { error = "no world"; return false; }
        // 1. The open air's cube size: Accurate's for this map (its quick counts of the air, as Bake picks
        // it with the same budget), so Ultra's open air is never coarser than Accurate's. Both passes then
        // fit the budget (the memory), and together take at most about twice Accurate's air (the time).
        if ( in.progress ) in.progress( "counting the air", 0.0f );
        const BakeSettings& set = in.settings;
        ZonePlan plan;
        plan.fineWanted = std::clamp( set.voxel, 8.0f, 32.0f );
        plan.fineBudget = std::max<uint64_t>( 1000000, set.maxAirVoxels );
        BakeInput acc = in;
        acc.settings.adaptive = false;
        acc.settings.maxVoxel = std::max( 16.0f, set.maxVoxel );
        acc.settings.voxel = std::clamp( set.accurateVoxel, 16.0f, acc.settings.maxVoxel );   // at least two 8-unit cubes a side
        acc.settings.maxAirVoxels = plan.fineBudget;
        plan.coarse = PickBakeVoxel( acc, plan.countSeconds );
        bool zoned = false;
        return BakeZones( in, plan, out, error, zoned );
    }

    bool PlanZones( const BakeInput& in, float voxel, ZonePlan& plan )
    {
        const auto start = std::chrono::steady_clock::now();
        const double budget = double( std::max<uint64_t>( 1, in.settings.maxAirVoxels ) );
        const float asked = in.settings.voxel;
        ZoneCount count;
        const AirEstimate e = EstimateAir( in, voxel, 0, false, &count );
        if ( !e.error.empty() || count.air <= 0.0 || count.zoneAir <= 0.0 ) return false;
        auto parts = [ & ]() -> const std::vector<CoveredPart>& { return count.parts; };
        // The open air no coarser than it must be: the first size from `voxel` on at which both passes
        // take together what the one took. Zones no finer than 8 units (FinestScale).
        const float most = std::max( voxel, std::min( std::max( 4.0f, in.settings.maxVoxel ), 2.0f * asked ) );
        for ( float coarse = voxel; ; coarse = std::min( most, coarse * 1.04f ) )
        {
            const double r = double( count.cell ) / double( coarse ), left = budget - count.air * r * r * r;
            const int wanted = WantedScale( coarse, asked );
            if ( left > 0.0 && wanted >= 2 )
            {
                std::vector<char> dropped;
                double rest = count.zoneAir;
                const float fine = coarse / float( wanted );
                const double f = double( count.cell ) / double( fine );
                if ( count.zoneAir * f * f * f * kZoneFineSlack <= kFineShare * left || DropGiants( parts(), count.coveredCells, count.zoneAir, count.cell, fine, uint64_t( left ), dropped, rest ) )
                {
                    if ( rest <= 0.0 ) return false;   // nothing but giants (the air under a map's terrain)
                    plan.coarse = coarse;
                    plan.fineWanted = std::max( 8.0f, asked );
                    plan.fineBudget = uint64_t( left );
                    plan.finest = false;
                    plan.countSeconds = std::chrono::duration<double>( std::chrono::steady_clock::now() - start ).count();
                    return true;
                }
            }
            if ( coarse >= most ) return false;
        }
    }

    bool BakeZones( const BakeInput& in, const ZonePlan& plan, SoundMap& out, std::string& error, bool& zoned )
    {
        const auto start = std::chrono::steady_clock::now();
        auto since = []( std::chrono::steady_clock::time_point t ) { return std::chrono::duration<double>( std::chrono::steady_clock::now() - t ).count(); };
        zoned = false;
        if ( !in.world ) { error = "no world"; return false; }
        const BakeSettings& set = in.settings;
        auto cancelled = [ & ] { return in.cancel && in.cancel->load( std::memory_order_relaxed ); };
        auto progress = [ & ]( const char* phase, float p ) { if ( in.progress ) in.progress( phase, std::clamp( p, 0.0f, 1.0f ) ); };
        const uint64_t budget = std::max<uint64_t>( set.adaptive ? 1000000 : 1, set.maxAirVoxels );
        const float fineWanted = plan.fineWanted, maxVoxel = std::max( 16.0f, set.maxVoxel );
        float coarseVoxel = plan.coarse;
        if ( cancelled() ) { error = "cancelled"; return false; }

        // 2. The coarse pass, over the whole map: the open air, and where the roofs are. If the count was
        // a little off, small steps coarser, as Accurate's bake takes them.
        auto coarse = std::make_shared<SoundMap>();
        ZoneMask zone;
        for ( ;; )
        {
            BakeInput pass = in;
            pass.settings.adaptive = false;
            pass.settings.maxAirVoxels = budget;
            pass.reverbRays = 0;
            pass.progress = [ & ]( const char* phase, float p ) { const std::string s = std::string( "open air: " ) + phase; progress( s.c_str(), 0.02f + 0.33f * p ); };
            BakePassOptions opt;
            opt.covered = &zone;
            opt.rays = false;
            opt.doors = false;
            if ( BakePass( pass, coarseVoxel, opt, *coarse, error ) ) break;
            if ( error.rfind( "too big", 0 ) != 0 ) return false;
            if ( coarseVoxel >= maxVoxel - 0.01f ) { error = "the map is too big to bake (" + error + ")"; return false; }
            coarseVoxel = std::min( coarseVoxel * 1.12f, maxVoxel );
        }
        error.clear();
        const BakeStats coarseStats = coarse->stats;

        // 3. The zones: the covered air, grown by the margin.
        const ZoneMask covered = zone;
        const uint64_t coveredCells = covered.Count();
        const int margin = int( std::ceil( set.zoneMarginUnits / coarseVoxel - 1e-3f ) );
        // A door at a zone lies wholly in it, with two cells of air on each side: the fine pass cuts at
        // it (or finds it doesn't seal) with the room round it, never across a zone's border.
        const std::vector<int> leafAxes = DoorLeafAxes( in.doors );
        auto doorRule = [ & ]( ZoneMask& z )
        {
            for ( int round = 0; round < 2; round++ )
                for ( size_t di = 0; di < in.doors.size(); di++ )
                {
                    const Door& door = in.doors[ di ];
                    if ( leafAxes[ di ] < 0 ) continue;
                    int c0[ 3 ], c1[ 3 ];
                    const float lo[ 3 ] = { door.mins.x - coarse->origin.x, door.mins.y - coarse->origin.y, door.mins.z - coarse->origin.z };
                    const float hi[ 3 ] = { door.maxs.x - coarse->origin.x, door.maxs.y - coarse->origin.y, door.maxs.z - coarse->origin.z };
                    bool small = true;
                    for ( int a = 0; a < 3; a++ )
                    {
                        c0[ a ] = int( std::floor( lo[ a ] / coarseVoxel ) );
                        c1[ a ] = int( std::floor( hi[ a ] / coarseVoxel ) );
                        small = small && c1[ a ] - c0[ a ] <= 64;
                    }
                    if ( !small ) continue;
                    bool atZone = false;
                    for ( int cz = c0[ 2 ] - 1; cz <= c1[ 2 ] + 1 && !atZone; cz++ )
                        for ( int cy = c0[ 1 ] - 1; cy <= c1[ 1 ] + 1 && !atZone; cy++ )
                            for ( int cx = c0[ 0 ] - 1; cx <= c1[ 0 ] + 1 && !atZone; cx++ ) atZone = z.Cell( cx, cy, cz );
                    if ( !atZone ) continue;
                    for ( int cz = c0[ 2 ] - 2; cz <= c1[ 2 ] + 2; cz++ )
                        for ( int cy = c0[ 1 ] - 2; cy <= c1[ 1 ] + 2; cy++ )
                            for ( int cx = c0[ 0 ] - 2; cx <= c1[ 0 ] + 2; cx++ ) z.Set( cx, cy, cz );
                }
        };
        auto zoneAirOf = [ & ]( const ZoneMask& z )
        {
            uint64_t n = 0;
            coarse->ForEachAir( [ & ]( int x, int y, int cz, uint16_t ) { n += z.Cell( x, y, cz ) ? 1 : 0; } );
            return n;
        };
        zone.Dilate( margin );
        doorRule( zone );
        const uint64_t zoneAirAll = zoneAirOf( zone );

        // 4. The zones' cube size: a whole number of them to an open-air cube, the finest where it is cheap,
        // else about the size wanted, at which they fit whole, or without their giant parts (CoveredPart),
        // which then stay coarse.
        std::vector<CoveredPart> parts;
        bool partsMade = false;
        auto coveredParts = [ & ]() -> const std::vector<CoveredPart>& { if ( !partsMade ) { parts = CoveredParts( covered ); partsMade = true; } return parts; };
        std::vector<char> dropped;
        AdaptiveSizes sizes = PickZoneSizes( coarseVoxel, fineWanted, plan.fineBudget, double( zoneAirAll ), coarseVoxel, coveredCells, coveredParts, dropped, plan.finest );
        ZoneMask giants;   // the covered cells of giant parts left coarse
        if ( !dropped.empty() )
        {
            ZoneMask kept = covered;
            for ( size_t i = 0; i < parts.size() && i < dropped.size(); i++ ) if ( dropped[ i ] ) ClearPart( kept, parts[ i ] );
            giants = covered;
            giants.Remove( kept );
            zone = std::move( kept );
            zone.Dilate( margin );
            doorRule( zone );
        }
        const uint64_t zoneAir = zoneAirOf( zone );   // coarse air cubes in the zones
        // The coarse pass's air: the fine pass never floods it outside the zones (the coarse grid
        // answers there). Nor the cells next to a giant part: the fine cubes along its walls (under
        // gm_boreas' terrain, a film of air the coarse cubes there had closed) would run on over the
        // whole map in thousands of slivers of rooms.
        ZoneMask coarseAir;
        coarseAir.Allocate( 1, coarse->nx, coarse->ny, coarse->nz );
        coarse->ForEachAir( [ & ]( int x, int y, int z, uint16_t ) { coarseAir.Set( x, y, z ); } );
        if ( giants.Allocated() )
        {
            giants.Dilate( 1 );
            coarseAir.Add( giants );
        }

        // 5. The fine pass in the zones (a coarser one if it doesn't fit after all).
        SoundMap fine;
        bool fineDone = false;
        uint64_t extended = 0;
        while ( zoneAir > 0 && sizes.scale >= 2 )
        {
            const int k = sizes.scale;
            zone.scale = k;
            coarseAir.scale = k;
            BakeInput pass = in;
            pass.settings.adaptive = false;
            pass.settings.maxAirVoxels = budget;
            pass.reverbRays = 0;
            pass.progress = [ & ]( const char* phase, float p ) { const std::string s = std::string( "rooms: " ) + phase; progress( s.c_str(), 0.35f + 0.5f * p ); };
            BakePassOptions opt;
            opt.fixedGrid = true;
            opt.origin = coarse->origin;
            opt.nx = coarse->nx * k;
            opt.ny = coarse->ny * k;
            opt.nz = coarse->nz * k;
            opt.zone = &zone;
            opt.coarseAir = &coarseAir;
            opt.zoneSeeds.reserve( size_t( zoneAir ) );
            coarse->ForEachAir( [ & ]( int x, int y, int z, uint16_t ) { if ( zone.Cell( x, y, z ) ) opt.zoneSeeds.push_back( { x * k + k / 2, y * k + k / 2, z * k + k / 2 } ); } );
            opt.extendMax = budget / 4;
            opt.extended = &extended;
            opt.rays = false;
            opt.doors = false;
            if ( BakePass( pass, sizes.fine, opt, fine, error ) ) { fineDone = zoned = true; break; }
            if ( error == "cancelled" ) return false;
            if ( ( error.rfind( "too big", 0 ) != 0 && error != "too many rooms" ) || !NextFine( coarseVoxel, sizes ) ) break;   // the open-air bake alone
        }
        error.clear();
        if ( cancelled() ) { error = "cancelled"; return false; }
        if ( !fineDone && !set.adaptive ) return true;   // Bake makes the whole map at one size instead (PlanZones)

        // 6. The stitch (without zones, or if the zones never fit: Ultra's coarse pass is the bake).
        progress( "stitching", 0.86f );
        if ( fineDone )
        {
            const BakeStats fineStats = fine.stats;
            if ( !Stitch( in, coarse, fine, zone, sizes.scale, error ) ) return false;
            out = std::move( fine );
            BakeStats s = fineStats;
            AddStats( s, coarseStats );
            s.voxelSize = sizes.fine;
            s.coarseVoxelSize = coarseVoxel;
            s.fineAirVoxels = fineStats.airVoxels;
            s.coarseAirVoxels = coarseStats.airVoxels;
            s.airVoxels = fineStats.airVoxels + coarseStats.airVoxels;
            out.stats = s;
        }
        else
        {
            out = std::move( *coarse );
            out.stats.coarseVoxelSize = 0.0f;
            out.stats.coarseAirVoxels = 0;
            out.stats.fineAirVoxels = 0;
        }
        out.stats.spaces = 0;
        out.stats.ducts = out.stats.indoorRooms = out.stats.areaportals = 0;
        for ( const Region& r : out.regions )
        {
            out.stats.spaces = std::max<uint32_t>( out.stats.spaces, uint32_t( r.space + 1 ) );
            out.stats.ducts += r.duct ? 1 : 0;
            out.stats.indoorRooms += r.indoor ? 1 : 0;
        }
        for ( const Portal& p : out.portals ) out.stats.areaportals += p.areaportal ? 1 : 0;
        out.stats.phaseSeconds[ 0 ] += plan.countSeconds;   // the counts that picked the open air's size

        // 7. Reverb measured with rays, on the whole map (room_rays.h), and the doors.
        if ( in.reverbRays > 0 )
        {
            const auto t0 = std::chrono::steady_clock::now();
            progress( "reverb rays", 0.9f );
            RoomRaySettings rs;
            rs.rays = in.reverbRays;
            if ( !MeasureRoomReverb( *in.world, in.materials, out, rs, nullptr, nullptr, in.cancel ) ) { error = "cancelled"; return false; }
            out.stats.phaseSeconds[ 6 ] += since( t0 );
        }
        const auto t0 = std::chrono::steady_clock::now();
        progress( "doors", 0.97f );
        out.doors = in.doors;
        out.stats.doorways = AddDoorways( out, *in.world );
        out.stats.phaseSeconds[ 7 ] += since( t0 );
        out.stats.seconds = since( start ) + plan.countSeconds;
        progress( "done", 1.0f );
        return true;
    }
}
