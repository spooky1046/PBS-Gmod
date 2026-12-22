#include "bake.h"

#include "adaptive.h"
#include "door_split.h"
#include "room_rays.h"
#include "../engine/coords.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <array>
#include <chrono>
#include <cmath>
#include <memory>
#include <new>
#include <limits>
#include <numeric>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace pbs::soundmap
{
    namespace
    {
        enum : uint8_t
        {
            kUnknown = 0,   // not solid, not reached (yet)
            kSolid = 1,
            kSky = 2,       // sky brushes: an edge of the world that swallows sound
            kAir = 3,       // reached from a seed
            kOpen = 4,      // open air above the cap: counted as sky
            kExcluded = 5,  // air of an unreachable place, left out (round 12, C4)
        };

        // Air cube flags (round 12).
        constexpr uint16_t kFlagCovered = 1;    // a solid above it in its column (A2)
        constexpr uint16_t kFlagIndoor = 2;     // covered, in a covered space deep and big enough: never one room with open air
        constexpr uint16_t kFlagRescued = 4;    // opened by the gap rescue (A4); bits 8-13: the faces it leads on through
        constexpr uint16_t kFlagBarrier = 8;    // on an areaportal's outline while the rooms are cut there (A3)
        constexpr int kFlagFaceShift = 8;

        constexpr uint16_t kNoMaterial = 0xFFFF;
        constexpr uint16_t kFar = 0xFFFF;   // no wall within reach

        struct Brick
        {
            int x0 = 0, y0 = 0, z0 = 0;      // first voxel
            std::array<uint8_t, kBrickVoxels> state{};
            std::array<uint16_t, kBrickVoxels> material{};   // solids: material index (kNoMaterial: unknown)
            // Cubes whose centre is inside a brush, or that terrain touches: no channel runs through
            // them (the gap rescue's first test, round 12 A4).
            std::array<uint64_t, kBrickVoxels / 64> core{};
            // ... and those whose centre lies on a brush's face (within half a unit): a ray from there
            // may graze it (the rescue then looks a little to the side).
            std::array<uint64_t, kBrickVoxels / 64> onFace{};
            // Air bricks only (allocated on the first air voxel):
            std::unique_ptr<uint16_t[]> dist;                 // chamfer 3-4-5 (thirds of a voxel)
            std::unique_ptr<uint32_t[]> label;                // basin, then room (low 16 bits) + geodesic steps (high)
            std::unique_ptr<uint16_t[]> flags;                // kFlag* (round 12)
        };

        inline bool IsCore( const Brick& b, int l ) { return ( ( b.core[ size_t( l ) >> 6 ] >> ( l & 63 ) ) & 1 ) != 0; }
        inline bool IsOnFace( const Brick& b, int l ) { return ( ( b.onFace[ size_t( l ) >> 6 ] >> ( l & 63 ) ) & 1 ) != 0; }

        inline int Local( int x, int y, int z ) { return ( x & ( kBrick - 1 ) ) + kBrick * ( ( y & ( kBrick - 1 ) ) + kBrick * ( z & ( kBrick - 1 ) ) ); }

        // Akenine-Möller triangle / box overlap (box centred at c, half size h).
        bool TriangleBox( Vec3 c, float h, Vec3 a, Vec3 b, Vec3 d )
        {
            const Vec3 v0 = a - c, v1 = b - c, v2 = d - c;
            const Vec3 e0 = v1 - v0, e1 = v2 - v1, e2 = v0 - v2;
            auto axis = [ & ]( Vec3 ax )
            {
                const float p0 = Dot( v0, ax ), p1 = Dot( v1, ax ), p2 = Dot( v2, ax );
                const float r = h * ( std::fabs( ax.x ) + std::fabs( ax.y ) + std::fabs( ax.z ) );
                return !( std::min( { p0, p1, p2 } ) > r || std::max( { p0, p1, p2 } ) < -r );
            };
            const Vec3 edges[ 3 ] = { e0, e1, e2 };
            const Vec3 units[ 3 ] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
            for ( const Vec3& e : edges )
                for ( const Vec3& u : units )
                {
                    const Vec3 ax{ u.y * e.z - u.z * e.y, u.z * e.x - u.x * e.z, u.x * e.y - u.y * e.x };
                    if ( Dot( ax, ax ) > 1e-12f && !axis( ax ) ) return false;
                }
            for ( const Vec3& u : units )
                if ( !axis( u ) ) return false;
            const Vec3 n{ e0.y * e1.z - e0.z * e1.y, e0.z * e1.x - e0.x * e1.z, e0.x * e1.y - e0.y * e1.x };
            return Dot( n, n ) < 1e-12f || axis( n );
        }

        class Grid
        {
        public:
            Grid( const BakeInput& in, float voxelSize, const BakePassOptions* pass = nullptr ) : m_in( in ), m_world( *in.world ), voxel( voxelSize )
            {
                // Bounds: everything solid (sky included), padded.
                Vec3 lo{ 1e30f, 1e30f, 1e30f }, hi{ -1e30f, -1e30f, -1e30f };
                auto grow = [ & ]( Vec3 a, Vec3 b )
                {
                    lo = { std::min( lo.x, a.x ), std::min( lo.y, a.y ), std::min( lo.z, a.z ) };
                    hi = { std::max( hi.x, b.x ), std::max( hi.y, b.y ), std::max( hi.z, b.z ) };
                };
                for ( const auto& s : m_world.solids ) grow( s.mins, s.maxs );
                for ( const Vec3& v : m_world.terrain.vertices ) grow( v, v );
                for ( const Vec3& s : in.seeds ) grow( s, s );
                for ( const Vec3& s : in.teleports ) grow( s, s );
                if ( lo.x > hi.x ) { lo = { -1024, -1024, -1024 }; hi = { 1024, 1024, 1024 }; }
                const float pad = 2.0f * voxel;
                origin = { lo.x - pad, lo.y - pad, lo.z - pad };
                nx = int( std::ceil( ( hi.x - lo.x + 2 * pad ) / voxel ) );
                ny = int( std::ceil( ( hi.y - lo.y + 2 * pad ) / voxel ) );
                nz = int( std::ceil( ( hi.z - lo.z + 2 * pad ) / voxel ) );
                // Ultra's fine pass (round 13): the coarse pass's grid, k times the cubes.
                if ( pass && pass->fixedGrid ) { origin = pass->origin; nx = pass->nx; ny = pass->ny; nz = pass->nz; }
                bx = ( nx + kBrick - 1 ) / kBrick;
                by = ( ny + kBrick - 1 ) / kBrick;
                bz = ( nz + kBrick - 1 ) / kBrick;
                tbx = ( bx + kTableBlock - 1 ) / kTableBlock;
                tby = ( by + kTableBlock - 1 ) / kTableBlock;
                tbz = ( bz + kTableBlock - 1 ) / kTableBlock;
                m_tableBlocks.assign( size_t( tbx ) * tby * tbz, -1 );

                // Which solids are sky, and every solid's material.
                m_solidSky.resize( m_world.solids.size(), false );
                m_solidMaterial.resize( m_world.solids.size(), kNoMaterial );
                m_solidPlate.resize( m_world.solids.size(), -1 );
                for ( size_t i = 0; i < m_world.solids.size(); i++ )
                {
                    m_solidPlate[ i ] = int8_t( PlateAxis( m_world.solids[ i ] ) );
                    const uint16_t m = MaterialOf( m_world.solids[ i ].surface );
                    m_solidMaterial[ i ] = m;
                    m_solidSky[ i ] = ( m != kNoMaterial && IsSky( m ) ) || Unseen( m_world.solids[ i ].surface );
                }
            }

            float voxel;
            Vec3 origin;
            int nx = 0, ny = 0, nz = 0, bx = 0, by = 0, bz = 0;
            std::vector<std::unique_ptr<Brick>> bricks;
            uint64_t airBricks = 0;

            // The 3D skybox as a sealed space: flood the air round the sky camera at coarse cubes
            // (it is bounded by its own sky walls) and take its bounds. Casting 6 rays instead, on
            // gm_flatgrass the box grew across the whole map because one face was not sky-textured
            // (round 11, A5). A skybox can be as wide as the map (gm_construct's: 30,000 x 30,000
            // units, 5,000 high), so the cube size follows the map's size. Each cube is entered along
            // a ray, so a sky wall thinner than a cube still stops the flood, and the box is made of
            // the air points reached and the exact points where those rays hit the walls (tight
            // whatever the cube size). The caller refuses a box people are in (the play area).
            bool SkyboxFlood( Vec3 cam, Vec3& lo, Vec3& hi ) const
            {
                if ( m_world.InsideBlockingSolid( cam ) ) return false;
                // About 100,000 cubes over the whole map; more if the flood still gets too big.
                const double mapVolume = double( nx ) * ny * nz * double( voxel ) * voxel * voxel;
                float coarse = std::max( 64.0f, float( std::cbrt( mapVolume / 100000.0 ) ) );
                constexpr size_t kCapCells = 400000;
                constexpr int kSteps[ 6 ][ 3 ] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
                auto key = []( int x, int y, int z ) { return ( uint64_t( uint32_t( x ) & 0x1FFFFFu ) << 42 ) | ( uint64_t( uint32_t( y ) & 0x1FFFFFu ) << 21 ) | uint64_t( uint32_t( z ) & 0x1FFFFFu ); };
                for ( int attempt = 0; attempt < 6; attempt++, coarse *= 2.0f )
                {
                    auto centre = [ & ]( int x, int y, int z ) { return Vec3{ ( x + 0.5f ) * coarse, ( y + 0.5f ) * coarse, ( z + 0.5f ) * coarse }; };
                    const int sx = int( std::floor( cam.x / coarse ) ), sy = int( std::floor( cam.y / coarse ) ), sz = int( std::floor( cam.z / coarse ) );
                    struct Cell { int x, y, z; Vec3 at; };
                    std::unordered_set<uint64_t> seen;
                    std::vector<Cell> stack;
                    seen.insert( key( sx, sy, sz ) );
                    stack.push_back( { sx, sy, sz, cam } );
                    Vec3 blo = cam, bhi = cam;
                    auto grow = [ & ]( Vec3 p )
                    {
                        blo = { std::min( blo.x, p.x ), std::min( blo.y, p.y ), std::min( blo.z, p.z ) };
                        bhi = { std::max( bhi.x, p.x ), std::max( bhi.y, p.y ), std::max( bhi.z, p.z ) };
                    };
                    bool tooBig = false;
                    while ( !stack.empty() && !tooBig )
                    {
                        const Cell c = stack.back();
                        stack.pop_back();
                        for ( const auto& f : kSteps )
                        {
                            const int qx = c.x + f[ 0 ], qy = c.y + f[ 1 ], qz = c.z + f[ 2 ];
                            const uint64_t k = key( qx, qy, qz );
                            if ( seen.count( k ) ) continue;
                            const Vec3 to = centre( qx, qy, qz );
                            const float t = m_world.FirstHit( c.at, to );
                            if ( t < 1.0f ) { grow( c.at + ( to - c.at ) * t ); continue; }   // a wall: where it is
                            if ( m_world.InsideBlockingSolid( to ) ) continue;
                            seen.insert( k );
                            grow( to );
                            if ( seen.size() > kCapCells ) { tooBig = true; break; }
                            stack.push_back( { qx, qy, qz, to } );
                        }
                    }
                    if ( tooBig ) continue;
                    lo = blo;
                    hi = bhi;
                    return true;
                }
                return false;
            }

            bool In( int x, int y, int z ) const { return x >= 0 && y >= 0 && z >= 0 && x < nx && y < ny && z < nz; }

            // Callers pass cubes in the grid (x, y, z >= 0). The last brick found is kept: the bake is
            // bound by these lookups, and most neighbours lie in the same brick (round 14, with the
            // rescue test in FloodAir: a fifth less bake time on gm_construct at Normal).
            Brick* Find( int x, int y, int z ) const
            {
                const size_t key = Key( x, y, z );
                if ( key == m_lastKey ) return m_lastBrick;
                const int32_t b = TableAt( x, y, z );
                if ( b < 0 ) return nullptr;
                Remember( key, b );
                return m_lastBrick;
            }

            // The brick holding a voxel, rasterizing the world into it the first time.
            Brick* Get( int x, int y, int z )
            {
                const size_t key = Key( x, y, z );
                if ( key == m_lastKey ) return m_lastBrick;
                const unsigned ix = unsigned( x ) / kBrick, iy = unsigned( y ) / kBrick, iz = unsigned( z ) / kBrick;
                int32_t& block = m_tableBlocks[ size_t( ix / kTableBlock ) + size_t( tbx ) * ( size_t( iy / kTableBlock ) + size_t( tby ) * size_t( iz / kTableBlock ) ) ];
                if ( block < 0 )
                {
                    block = int32_t( m_table.size() / kTableEntries );
                    m_table.resize( m_table.size() + kTableEntries, -1 );
                }
                int32_t& b = m_table[ size_t( block ) * kTableEntries + TableLocal( ix, iy, iz ) ];
                if ( b >= 0 ) { Remember( key, b ); return m_lastBrick; }
                b = int32_t( bricks.size() );
                auto brick = std::make_unique<Brick>();
                brick->x0 = ( x / kBrick ) * kBrick;
                brick->y0 = ( y / kBrick ) * kBrick;
                brick->z0 = ( z / kBrick ) * kBrick;
                brick->material.fill( kNoMaterial );
                Rasterize( *brick );
                bricks.push_back( std::move( brick ) );
                Remember( key, b );
                return m_lastBrick;
            }

            void MakeAirBrick( Brick& b )
            {
                if ( b.dist ) return;
                b.dist.reset( new uint16_t[ kBrickVoxels ] );
                b.label.reset( new uint32_t[ kBrickVoxels ] );
                b.flags.reset( new uint16_t[ kBrickVoxels ] );
                std::fill( b.dist.get(), b.dist.get() + kBrickVoxels, kFar );
                std::fill( b.label.get(), b.label.get() + kBrickVoxels, 0u );
                std::fill( b.flags.get(), b.flags.get() + kBrickVoxels, uint16_t( 0 ) );
                airBricks++;
            }

            // Packed voxel id: brick index * 512 + local index.
            static uint32_t Pack( int32_t brick, int local ) { return uint32_t( brick ) * kBrickVoxels + uint32_t( local ); }
            int32_t BrickIndex( int x, int y, int z ) const { return Key( x, y, z ) == m_lastKey ? m_lastIndex : TableAt( x, y, z ); }
            // Find and BrickIndex without the last brick: safe on several threads at once while no
            // brick is made (round 14: the clearance).
            Brick* Peek( int x, int y, int z ) const { const int32_t b = TableAt( x, y, z ); return b < 0 ? nullptr : bricks[ size_t( b ) ].get(); }
            int32_t PeekIndex( int x, int y, int z ) const { return TableAt( x, y, z ); }
            void Unpack( uint32_t id, int& x, int& y, int& z ) const
            {
                const Brick& b = *bricks[ id / kBrickVoxels ];
                const int l = int( id % kBrickVoxels );
                x = b.x0 + ( l & ( kBrick - 1 ) );
                y = b.y0 + ( ( l / kBrick ) & ( kBrick - 1 ) );
                z = b.z0 + l / ( kBrick * kBrick );
            }
            Brick& BrickOf( uint32_t id ) const { return *bricks[ id / kBrickVoxels ]; }

            int CapZ( int x, int y ) const { return m_cap[ size_t( x ) + size_t( nx ) * size_t( y ) ]; }
            const geo::World& World() const { return m_world; }
            bool SolidSky( int i ) const { return i >= 0 && size_t( i ) < m_solidSky.size() && m_solidSky[ size_t( i ) ]; }

            Vec3 Center( int x, int y, int z ) const { return { origin.x + ( x + 0.5f ) * voxel, origin.y + ( y + 0.5f ) * voxel, origin.z + ( z + 0.5f ) * voxel }; }

            // A brush that is nodraw on every face (a solid takes its visible material when it has
            // one) is never seen: maps seal themselves with these, often as a ceiling far above
            // the outdoors (gm_construct: 10,000 units up). It is no real surface, so it counts as
            // sky, as an edge of the world.
            bool Unseen( int surface ) const
            {
                if ( surface < 0 || size_t( surface ) >= m_world.surfaces.size() ) return false;
                const std::string& name = m_world.surfaces[ size_t( surface ) ];
                static const char kNodraw[] = "TOOLS/TOOLSNODRAW";
                if ( name.size() != sizeof( kNodraw ) - 1 ) return false;
                for ( size_t k = 0; k < name.size(); k++ )
                    if ( std::toupper( static_cast<unsigned char>( name[ k ] ) ) != kNodraw[ k ] ) return false;
                return true;
            }

            bool IsSky( uint16_t material ) const
            {
                if ( material >= m_in.materials.size() ) return false;
                const AcousticMaterial& m = m_in.materials[ material ];
                return m.name == "sky" || m.absorption[ 1 ] >= 0.995f;
            }

            uint16_t MaterialOf( int surface ) const
            {
                if ( surface < 0 || size_t( surface ) >= m_world.surfaceMaterial.size() ) return kNoMaterial;
                const int m = m_world.surfaceMaterial[ size_t( surface ) ];
                return m < 0 || size_t( m ) >= m_in.materials.size() ? kNoMaterial : uint16_t( m );
            }

        private:
            const BakeInput& m_in;
            const geo::World& m_world;
            // A wall so thin that it can fall between two cubes' middle three quarters (Rasterize): two
            // opposite faces less than a quarter of a cube apart (and a bit), at least a cube wide and
            // high. The axis it stands across, or -1.
            int PlateAxis( const geo::ConvexSolid& s ) const
            {
                if ( s.kind != geo::SolidKind::Block || s.planes.size() > 64 ) return -1;
                const Vec3 size = s.maxs - s.mins;
                if ( int( size.x >= voxel ) + int( size.y >= voxel ) + int( size.z >= voxel ) < 2 ) return -1;
                for ( size_t i = 0; i < s.planes.size(); i++ )
                    for ( size_t j = i + 1; j < s.planes.size(); j++ )
                    {
                        if ( Dot( s.planes[ i ].normal, s.planes[ j ].normal ) > -0.999f ) continue;
                        const float ax = std::fabs( s.planes[ i ].normal.x ), ay = std::fabs( s.planes[ i ].normal.y ), az = std::fabs( s.planes[ i ].normal.z );
                        if ( s.planes[ i ].dist + s.planes[ j ].dist < 0.3f * voxel ) return ax >= ay && ax >= az ? 0 : ( ay >= az ? 1 : 2 );
                    }
                return -1;
            }
            // The cubes whose centre lines along `axis` run through a box, one per line: visit( cube,
            // u, w ) with the line's place on the other two axes, returning where along the axis the
            // wall is (NaN: this line misses it). That cube is marked, so no step from one cube's
            // centre to the next crosses the wall unseen.
            template <typename Where>
            void MarkCrossed( Brick& b, int axis, Vec3 mins, Vec3 maxs, bool sky, bool core, uint16_t material, const Where& where )
            {
                const int k1 = axis == 0 ? 1 : 0, k2 = axis == 2 ? 1 : 2;
                const float o[ 3 ] = { origin.x, origin.y, origin.z }, lo[ 3 ] = { mins.x, mins.y, mins.z }, hi[ 3 ] = { maxs.x, maxs.y, maxs.z };
                const int b0[ 3 ] = { b.x0, b.y0, b.z0 };
                auto first = [ & ]( int k ) { return std::max( b0[ k ], int( std::floor( ( lo[ k ] - o[ k ] ) / voxel ) ) ); };
                auto last = [ & ]( int k ) { return std::min( b0[ k ] + kBrick - 1, int( std::floor( ( hi[ k ] - o[ k ] ) / voxel ) ) ); };
                for ( int i = first( k1 ); i <= last( k1 ); i++ )
                    for ( int j = first( k2 ); j <= last( k2 ); j++ )
                    {
                        const float at = where( o[ k1 ] + ( float( i ) + 0.5f ) * voxel, o[ k2 ] + ( float( j ) + 0.5f ) * voxel );
                        if ( !std::isfinite( at ) ) continue;
                        int c[ 3 ];
                        c[ axis ] = int( std::floor( ( at - o[ axis ] ) / voxel ) );
                        c[ k1 ] = i;
                        c[ k2 ] = j;
                        if ( c[ axis ] < b0[ axis ] || c[ axis ] >= b0[ axis ] + kBrick ) continue;
                        const size_t l = size_t( Local( c[ 0 ], c[ 1 ], c[ 2 ] ) );
                        if ( core ) b.core[ l >> 6 ] |= uint64_t( 1 ) << ( l & 63 );
                        if ( sky ) { if ( b.state[ l ] == kUnknown ) b.state[ l ] = kSky; continue; }
                        b.state[ l ] = kSolid;
                        if ( b.material[ l ] == kNoMaterial ) b.material[ l ] = material;
                    }
            }
            std::vector<int8_t> m_solidPlate;        // PlateAxis per solid
            // The brick table in two levels (round 14): 8 x 8 x 8 bricks to a block, each block's entries
            // made the first time one of its bricks is. Ultra's fine pass spans the whole coarse grid at
            // k times the cubes (gm_construct: 60 M bricks, 242 MB as one dense table, which BakeAt
            // then refused) while its air is in a few places.
            static constexpr int kTableBlock = 8;
            static constexpr size_t kTableEntries = size_t( kTableBlock ) * kTableBlock * kTableBlock;
            static size_t TableLocal( unsigned ix, unsigned iy, unsigned iz ) { return size_t( ix % kTableBlock ) + size_t( kTableBlock ) * ( size_t( iy % kTableBlock ) + size_t( kTableBlock ) * size_t( iz % kTableBlock ) ); }
            int tbx = 0, tby = 0, tbz = 0;           // blocks per side
            std::vector<int32_t> m_tableBlocks;      // per block: its entries' place in m_table / kTableEntries (-1: none yet)
            std::vector<int32_t> m_table;            // the made blocks' entries: a brick's index in `bricks` (-1: none)
            // The last brick found (Find, Get, BrickIndex): its brick key (Key), index and brick.
            mutable size_t m_lastKey = ~size_t( 0 );
            mutable int32_t m_lastIndex = -1;
            mutable Brick* m_lastBrick = nullptr;
            size_t Key( int x, int y, int z ) const { return size_t( unsigned( x ) / kBrick ) + size_t( bx ) * ( size_t( unsigned( y ) / kBrick ) + size_t( by ) * size_t( unsigned( z ) / kBrick ) ); }
            int32_t TableAt( int x, int y, int z ) const
            {
                const unsigned ix = unsigned( x ) / kBrick, iy = unsigned( y ) / kBrick, iz = unsigned( z ) / kBrick;
                const int32_t block = m_tableBlocks[ size_t( ix / kTableBlock ) + size_t( tbx ) * ( size_t( iy / kTableBlock ) + size_t( tby ) * size_t( iz / kTableBlock ) ) ];
                return block < 0 ? -1 : m_table[ size_t( block ) * kTableEntries + TableLocal( ix, iy, iz ) ];
            }
            void Remember( size_t key, int32_t b ) const
            {
                m_lastKey = key;
                m_lastIndex = b;
                m_lastBrick = bricks[ size_t( b ) ].get();
            }
            std::vector<bool> m_solidSky;
            std::vector<uint16_t> m_solidMaterial;
            std::vector<int32_t> m_cap;   // per column: highest voxel z kept as air

        public:
            // The column cap; surfaces inside a 3D skybox (world units) don't count.
            void BuildCap( const std::vector<std::pair<Vec3, Vec3>>& skyboxes )
            {
                std::vector<int32_t> top( size_t( nx ) * ny, -1 );
                auto raise = [ & ]( Vec3 lo, Vec3 hi )
                {
                    const Vec3 c = ( lo + hi ) * 0.5f;
                    for ( const auto& [ bl, bh ] : skyboxes )
                        if ( c.x >= bl.x && c.x <= bh.x && c.y >= bl.y && c.y <= bh.y && c.z >= bl.z && c.z <= bh.z ) return;
                    const int x0 = std::clamp( int( std::floor( ( lo.x - origin.x ) / voxel ) ), 0, nx - 1 );
                    const int x1 = std::clamp( int( std::floor( ( hi.x - origin.x ) / voxel ) ), 0, nx - 1 );
                    const int y0 = std::clamp( int( std::floor( ( lo.y - origin.y ) / voxel ) ), 0, ny - 1 );
                    const int y1 = std::clamp( int( std::floor( ( hi.y - origin.y ) / voxel ) ), 0, ny - 1 );
                    const int z = std::clamp( int( std::floor( ( hi.z - origin.z ) / voxel ) ), 0, nz - 1 );
                    for ( int y = y0; y <= y1; y++ )
                        for ( int x = x0; x <= x1; x++ )
                        {
                            int32_t& t = top[ size_t( x ) + size_t( nx ) * size_t( y ) ];
                            t = std::max( t, int32_t( z ) );
                        }
                };
                for ( size_t i = 0; i < m_world.solids.size(); i++ )
                {
                    const auto& s = m_world.solids[ i ];
                    if ( s.kind != geo::SolidKind::Block || m_solidSky[ i ] ) continue;
                    raise( s.mins, s.maxs );
                }
                for ( const auto& t : m_world.terrain.triangles )
                {
                    const Vec3 a = m_world.terrain.vertices[ size_t( t[ 0 ] ) ], b = m_world.terrain.vertices[ size_t( t[ 1 ] ) ], c = m_world.terrain.vertices[ size_t( t[ 2 ] ) ];
                    raise( { std::min( { a.x, b.x, c.x } ), std::min( { a.y, b.y, c.y } ), std::min( { a.z, b.z, c.z } ) },
                           { std::max( { a.x, b.x, c.x } ), std::max( { a.y, b.y, c.y } ), std::max( { a.z, b.z, c.z } ) } );
                }
                const int capVoxels = std::max( 2, int( std::ceil( m_in.settings.capHeight / voxel ) ) );
                m_cap.assign( size_t( nx ) * ny, -1 );
                // The highest surface within a voxel or two around each column, so a column over a
                // gap between brushes doesn't fall to the floor.
                for ( int y = 0; y < ny; y++ )
                    for ( int x = 0; x < nx; x++ )
                    {
                        int32_t t = -1;
                        for ( int dy = -2; dy <= 2; dy++ )
                            for ( int dx = -2; dx <= 2; dx++ )
                            {
                                const int xx = x + dx, yy = y + dy;
                                if ( xx >= 0 && yy >= 0 && xx < nx && yy < ny ) t = std::max( t, top[ size_t( xx ) + size_t( nx ) * size_t( yy ) ] );
                            }
                        m_cap[ size_t( x ) + size_t( nx ) * size_t( y ) ] = t < 0 ? -1 : std::min( nz - 1, t + capVoxels );
                    }
            }

        private:
            void Rasterize( Brick& b )
            {
                const Vec3 lo = Center( b.x0, b.y0, b.z0 ) - Vec3{ voxel * 0.5f, voxel * 0.5f, voxel * 0.5f };
                const Vec3 hi = lo + Vec3{ voxel * kBrick, voxel * kBrick, voxel * kBrick };
                // A voxel counts as solid when the middle three quarters of it overlap a solid:
                // walls of a quarter of a cube and more always show, gaps of about a voxel stay open.
                const float h = voxel * 0.375f;
                m_world.solidBvh.QueryBox( lo, hi, [ & ]( int i )
                {
                    const geo::ConvexSolid& s = m_world.solids[ size_t( i ) ];
                    if ( s.kind != geo::SolidKind::Block ) return;   // water and grates let sound through
                    if ( s.maxs.x < lo.x || s.mins.x > hi.x || s.maxs.y < lo.y || s.mins.y > hi.y || s.maxs.z < lo.z || s.mins.z > hi.z ) return;
                    const bool sky = m_solidSky[ size_t( i ) ];
                    const uint16_t material = m_solidMaterial[ size_t( i ) ];
                    const int x0 = std::max( b.x0, int( std::floor( ( s.mins.x - origin.x ) / voxel ) ) ), x1 = std::min( b.x0 + kBrick - 1, int( std::floor( ( s.maxs.x - origin.x ) / voxel ) ) );
                    const int y0 = std::max( b.y0, int( std::floor( ( s.mins.y - origin.y ) / voxel ) ) ), y1 = std::min( b.y0 + kBrick - 1, int( std::floor( ( s.maxs.y - origin.y ) / voxel ) ) );
                    const int z0 = std::max( b.z0, int( std::floor( ( s.mins.z - origin.z ) / voxel ) ) ), z1 = std::min( b.z0 + kBrick - 1, int( std::floor( ( s.maxs.z - origin.z ) / voxel ) ) );
                    for ( int z = z0; z <= z1; z++ )
                        for ( int y = y0; y <= y1; y++ )
                            for ( int x = x0; x <= x1; x++ )
                            {
                                const Vec3 c = Center( x, y, z );
                                bool overlap = true, inside = true, touch = true;
                                for ( const auto& p : s.planes )
                                {
                                    const float r = h * ( std::fabs( p.normal.x ) + std::fabs( p.normal.y ) + std::fabs( p.normal.z ) );
                                    const float d = Dot( p.normal, c ) - p.dist;
                                    if ( d - r > 0.0f ) { overlap = false; break; }
                                    if ( d > -0.5f ) inside = false;   // on a face is not inside (a duct's wall on a cube's centre)
                                    if ( d > 0.5f ) touch = false;
                                }
                                if ( !overlap ) continue;
                                const int l = Local( x, y, z );
                                if ( inside ) b.core[ size_t( l ) >> 6 ] |= uint64_t( 1 ) << ( l & 63 );
                                else if ( touch ) b.onFace[ size_t( l ) >> 6 ] |= uint64_t( 1 ) << ( l & 63 );
                                if ( sky ) { if ( b.state[ size_t( l ) ] == kUnknown ) b.state[ size_t( l ) ] = kSky; }
                                else
                                {
                                    b.state[ size_t( l ) ] = kSolid;
                                    if ( b.material[ size_t( l ) ] == kNoMaterial ) b.material[ size_t( l ) ] = material;
                                }
                            }
                    // A thin wall between two cubes' middles touched neither, and the air ran straight
                    // through it (beta9: walls under 6 units at Normal, 8 at Fast, 15 on the biggest maps).
                    const int axis = m_solidPlate[ size_t( i ) ];
                    if ( axis < 0 ) return;
                    const int k1 = axis == 0 ? 1 : 0, k2 = axis == 2 ? 1 : 2;
                    MarkCrossed( b, axis, s.mins, s.maxs, sky, false, material, [ & ]( float u, float w ) -> float
                    {
                        float enter = -1e30f, exit = 1e30f;
                        for ( const auto& p : s.planes )
                        {
                            const float n[ 3 ] = { p.normal.x, p.normal.y, p.normal.z };
                            const float rest = p.dist - n[ k1 ] * u - n[ k2 ] * w;
                            if ( std::fabs( n[ axis ] ) < 1e-4f ) { if ( rest < 0.0f ) return std::numeric_limits<float>::quiet_NaN(); continue; }
                            const float t = rest / n[ axis ];
                            if ( n[ axis ] > 0.0f ) exit = std::min( exit, t ); else enter = std::max( enter, t );
                        }
                        return enter <= exit ? ( enter + exit ) * 0.5f : std::numeric_limits<float>::quiet_NaN();
                    } );
                } );
                RasterizeTerrain( b, lo, hi, h );
                // Out of the map (its own tree says so, and no brush is there): a wall. A gap in the
                // map's shell let the air out into the emptiness round it, which then counted as
                // outdoors (gm_poolrooms_brutalist, a map without a sky; beta9).
                // Eighths of the brick that lie in one leaf (most of open air) are answered at once.
                const int32_t under = m_world.TreeUnder( lo, hi );
                if ( under == geo::TreeNode::kOpenLeaf ) return;
                constexpr int kHalf = kBrick / 2;
                for ( int part = 0; part < 8; part++ )
                {
                    const int px = ( part & 1 ) * kHalf, py = ( ( part >> 1 ) & 1 ) * kHalf, pz = ( part >> 2 ) * kHalf;
                    const Vec3 plo = lo + Vec3{ px * voxel, py * voxel, pz * voxel };
                    const int32_t at = under < 0 ? under : m_world.TreeUnder( plo, plo + Vec3{ kHalf * voxel, kHalf * voxel, kHalf * voxel } );
                    if ( at == geo::TreeNode::kOpenLeaf ) continue;
                    for ( int z = pz; z < pz + kHalf; z++ )
                        for ( int y = py; y < py + kHalf; y++ )
                            for ( int x = px; x < px + kHalf; x++ )
                            {
                                const size_t l = size_t( x + kBrick * ( y + kBrick * z ) );
                                if ( b.state[ l ] != kUnknown || !m_world.InSolidLeaf( Center( b.x0 + x, b.y0 + y, b.z0 + z ), at ) ) continue;
                                b.state[ l ] = kSolid;
                                b.core[ l >> 6 ] |= uint64_t( 1 ) << ( l & 63 );
                            }
                }
            }

            void RasterizeTerrain( Brick& b, Vec3 lo, Vec3 hi, float h )
            {
                if ( m_world.terrain.triangles.empty() ) return;
                m_world.terrainBvh.QueryBox( lo, hi, [ & ]( int i )
                {
                    const auto& t = m_world.terrain.triangles[ size_t( i ) ];
                    const Vec3 a = m_world.terrain.vertices[ size_t( t[ 0 ] ) ], c2 = m_world.terrain.vertices[ size_t( t[ 1 ] ) ], d = m_world.terrain.vertices[ size_t( t[ 2 ] ) ];
                    const Vec3 tlo{ std::min( { a.x, c2.x, d.x } ), std::min( { a.y, c2.y, d.y } ), std::min( { a.z, c2.z, d.z } ) };
                    const Vec3 thi{ std::max( { a.x, c2.x, d.x } ), std::max( { a.y, c2.y, d.y } ), std::max( { a.z, c2.z, d.z } ) };
                    const int x0 = std::max( b.x0, int( std::floor( ( tlo.x - origin.x ) / voxel ) ) ), x1 = std::min( b.x0 + kBrick - 1, int( std::floor( ( thi.x - origin.x ) / voxel ) ) );
                    const int y0 = std::max( b.y0, int( std::floor( ( tlo.y - origin.y ) / voxel ) ) ), y1 = std::min( b.y0 + kBrick - 1, int( std::floor( ( thi.y - origin.y ) / voxel ) ) );
                    const int z0 = std::max( b.z0, int( std::floor( ( tlo.z - origin.z ) / voxel ) ) ), z1 = std::min( b.z0 + kBrick - 1, int( std::floor( ( thi.z - origin.z ) / voxel ) ) );
                    const int surface = i < int( m_world.terrain.surfaces.size() ) ? m_world.terrain.surfaces[ size_t( i ) ] : -1;
                    const uint16_t material = MaterialOf( surface );
                    for ( int z = z0; z <= z1; z++ )
                        for ( int y = y0; y <= y1; y++ )
                            for ( int x = x0; x <= x1; x++ )
                            {
                                if ( !TriangleBox( Center( x, y, z ), h, a, c2, d ) ) continue;
                                const int l = Local( x, y, z );
                                b.state[ size_t( l ) ] = kSolid;
                                b.core[ size_t( l ) >> 6 ] |= uint64_t( 1 ) << ( l & 63 );
                                if ( b.material[ size_t( l ) ] == kNoMaterial ) b.material[ size_t( l ) ] = material;
                            }
                    // The same for a sheet of terrain lying between two layers of cubes.
                    const Vec3 e1 = c2 - a, e2 = d - a;
                    const Vec3 n{ e1.y * e2.z - e1.z * e2.y, e1.z * e2.x - e1.x * e2.z, e1.x * e2.y - e1.y * e2.x };
                    const float nn[ 3 ] = { n.x, n.y, n.z }, an[ 3 ] = { std::fabs( n.x ), std::fabs( n.y ), std::fabs( n.z ) };
                    const int axis = an[ 0 ] >= an[ 1 ] && an[ 0 ] >= an[ 2 ] ? 0 : ( an[ 1 ] >= an[ 2 ] ? 1 : 2 );
                    if ( !( an[ axis ] > 1e-6f ) ) return;
                    const int k1 = axis == 0 ? 1 : 0, k2 = axis == 2 ? 1 : 2;
                    const float pa[ 3 ] = { a.x, a.y, a.z }, pb[ 3 ] = { c2.x, c2.y, c2.z }, pc[ 3 ] = { d.x, d.y, d.z };
                    MarkCrossed( b, axis, tlo, thi, false, true, material, [ & ]( float u, float w ) -> float
                    {
                        auto edge = [ & ]( const float* p, const float* q ) { return ( q[ k1 ] - p[ k1 ] ) * ( w - p[ k2 ] ) - ( q[ k2 ] - p[ k2 ] ) * ( u - p[ k1 ] ); };
                        const float x = edge( pa, pb ), y = edge( pb, pc ), z = edge( pc, pa );
                        const float eps = 1e-3f * voxel * voxel;   // on an edge counts for both triangles: no crack between them
                        if ( !( ( x >= -eps && y >= -eps && z >= -eps ) || ( x <= eps && y <= eps && z <= eps ) ) ) return std::numeric_limits<float>::quiet_NaN();
                        return pa[ axis ] - ( nn[ k1 ] * ( u - pa[ k1 ] ) + nn[ k2 ] * ( w - pa[ k2 ] ) ) / nn[ axis ];
                    } );
                } );
            }
        };

        constexpr int kFace[ 6 ][ 3 ] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };

        struct UnionFind
        {
            std::vector<uint32_t> parent;
            explicit UnionFind( size_t n ) : parent( n ) { std::iota( parent.begin(), parent.end(), 0u ); }
            uint32_t Find( uint32_t a )
            {
                while ( parent[ a ] != a ) { parent[ a ] = parent[ parent[ a ] ]; a = parent[ a ]; }
                return a;
            }
        };

        double Since( std::chrono::steady_clock::time_point t ) { return std::chrono::duration<double>( std::chrono::steady_clock::now() - t ).count(); }

        // A solid cube a clear way leads straight through along `axis`, with air on both sides that the
        // flood reached anyway: a doorway or gap in a wall that the cubes there closed (beta9).
        struct ClosedGap { int x, y, z, axis; };

        // Step 1 of a bake, and the quick count (EstimateAir): the air flooded from the seeds into
        // g; `closed` (optional) the gaps the cubes closed; `air` gets the packed ids of its cubes. False with `error`: "too big: ..." past maxAir,
        // "cancelled", "no air around the spawn points".
        bool FloodAir( const BakeInput& in, Grid& g, bool rescue, uint64_t maxAir, std::vector<uint32_t>& air, BakeStats& stats, std::string& error,
                       const std::function<bool()>& cancelled, const std::function<void( float )>& report, const BakePassOptions* pass = nullptr,
                       std::vector<ClosedGap>* closed = nullptr )
        {
            const BakeSettings& set = in.settings;
            const float v = g.voxel;
            // Ultra's fine pass (round 13, adaptive.h): air only in the zone, or outside it under a roof
            // (a ray straight up meets a solid that isn't sky; one ray per zone cell, kept) where the
            // coarse pass found no air.
            const ZoneMask* zone = pass ? pass->zone : nullptr;
            ZoneMask roofTested, roofed;
            uint64_t extended = 0;
            if ( zone )
            {
                roofTested.Allocate( zone->scale, zone->nx, zone->ny, zone->nz );
                roofed.Allocate( zone->scale, zone->nx, zone->ny, zone->nz );
            }
            // A cube out of the zone the fine pass may still take: under a roof, not the coarse grid's air,
            // and the extension not used up. The flood and the gap rescue's walks both go by it, so a
            // vent from a building runs on past the zone's border to the room it leads to (review
            // 2026-11-23: the walk stopped there, and the room behind was lost).
            auto extendable = [ & ]( int x, int y, int z ) -> bool
            {
                if ( extended >= pass->extendMax || ( pass->coarseAir && pass->coarseAir->Fine( x, y, z ) ) ) return false;   // the coarse grid's air
                const int cx = x / zone->scale, cy = y / zone->scale, cz = z / zone->scale;
                if ( !roofTested.Cell( cx, cy, cz ) )
                {
                    roofTested.Set( cx, cy, cz );
                    const Vec3 c = g.Center( x, y, z );
                    int solid = -1;
                    const float t = g.World().FirstHit( c, { c.x, c.y, g.origin.z + float( g.nz ) * v }, &solid );
                    // A roof is a brush, not the terrain (solid -1): a displacement floats over the
                    // ground brush it was made on, and the fine cubes find the gap between them that
                    // the coarse ones closed (toska: 16 units over the whole map), a film under the
                    // open air that ran on out of the zones in 210 slivers of rooms (round 13).
                    if ( t < 1.0f && solid >= 0 && !g.SolidSky( solid ) ) roofed.Set( cx, cy, cz );
                }
                return roofed.Cell( cx, cy, cz );
            };
            auto inZone = [ & ]( int x, int y, int z ) -> bool
            {
                if ( zone->Fine( x, y, z ) ) return true;
                if ( !extendable( x, y, z ) ) return false;
                extended++;
                return true;
            };
            // The 3D skybox, as voxel ranges, left out (and out of the column cap).
            struct Box { int lo[ 3 ], hi[ 3 ]; };
            std::vector<Box> skyboxes;
            std::vector<std::pair<Vec3, Vec3>> skyboxWorld;
            for ( const Vec3& cam : in.skyCameras )
            {
                Vec3 lo, hi;
                if ( !g.SkyboxFlood( cam, lo, hi ) ) continue;
                // Never exclude a box people are in: that box is the play area, not a 3D skybox
                // (gm_flatgrass, where the skybox walls ran down over the spawns; round 11, A5). Static
                // props inside a real skybox are seeds too, so they don't count; without people
                // given, a box holding every seed is the play area.
                auto inBox = [ & ]( Vec3 s ) { return s.x >= lo.x && s.x <= hi.x && s.y >= lo.y && s.y <= hi.y && s.z >= lo.z && s.z <= hi.z; };
                bool playArea = false;
                if ( !in.people.empty() )
                {
                    for ( const Vec3& s : in.people ) if ( inBox( s ) ) { playArea = true; break; }
                }
                else
                {
                    playArea = !in.seeds.empty();
                    for ( const Vec3& s : in.seeds ) if ( !inBox( s ) ) { playArea = false; break; }
                }
                if ( playArea ) continue;
                skyboxWorld.push_back( { lo, hi } );
                Box b;
                const float l[ 3 ] = { lo.x - g.origin.x, lo.y - g.origin.y, lo.z - g.origin.z }, h[ 3 ] = { hi.x - g.origin.x, hi.y - g.origin.y, hi.z - g.origin.z };
                for ( int k = 0; k < 3; k++ ) { b.lo[ k ] = int( std::floor( l[ k ] / v ) ); b.hi[ k ] = int( std::floor( h[ k ] / v ) ); }
                skyboxes.push_back( b );
                stats.skyboxes++;
            }
            g.BuildCap( skyboxWorld );
            auto inSkybox = [ & ]( int x, int y, int z )
            {
                for ( const Box& b : skyboxes )
                    if ( x >= b.lo[ 0 ] && x <= b.hi[ 0 ] && y >= b.lo[ 1 ] && y <= b.hi[ 1 ] && z >= b.lo[ 2 ] && z <= b.hi[ 2 ] ) return true;
                return false;
            };
            auto tryAir = [ & ]( int x, int y, int z ) -> bool
            {
                if ( !g.In( x, y, z ) ) return false;
                const int cap = g.CapZ( x, y );
                Brick* b = g.Get( x, y, z );
                uint8_t& s = b->state[ size_t( Local( x, y, z ) ) ];
                if ( s != kUnknown ) return false;
                if ( cap < 0 || z > cap || ( !skyboxes.empty() && inSkybox( x, y, z ) ) ) { s = kOpen; return false; }
                if ( zone && !inZone( x, y, z ) ) { s = kOpen; return false; }   // out of Ultra's zones: open sky (round 13)
                s = kAir;
                g.MakeAirBrick( *b );
                air.push_back( Grid::Pack( g.BrickIndex( x, y, z ), Local( x, y, z ) ) );
                return true;
            };

            //
            // Gap rescue (round 12, A4). A cube is solid when the middle three quarters of it touch
            // a brush, so a duct a cube wide is open only when the grid happens to line up with it
            // (24-unit ducts: never at 24-unit cubes). From an air cube into a solid one whose centre
            // is free, a walk follows the channel: straight on where a ray from cube centre to cube
            // centre is clear (with room beside it: a crack is no duct), else the one way it turns,
            // until it comes out into air. Every open cube beside the walk must be reached by such a
            // ray too, or the walk stops: so it never joins air through a wall. The cubes walked
            // become air that leads on only along the walk.
            //
            const geo::World& world = *in.world;
            // 0 a wall (a solid its centre is in, sky, out of the grid, over the cap), 1 a solid a
            // channel may run through, 2 open (air, not reached yet, open sky), 3 left out.
            // Not in a doorway with a door: its cubes keep the size the grid gives them, as the rooms
            // round doors were tuned to (opened to its full size, an elevator's doorway made its car
            // part of the corridor, and the door had no doorway to link to: toska, 28 doors).
            std::unordered_set<uint64_t> doorway;
            auto cubeKey = []( int x, int y, int z ) { return ( uint64_t( uint32_t( x ) ) << 42 ) | ( uint64_t( uint32_t( y ) ) << 21 ) | uint64_t( uint32_t( z ) ); };
            const std::vector<int> leafAxes = rescue ? DoorLeafAxes( in.doors ) : std::vector<int>{};
            if ( rescue )
                for ( size_t di = 0; di < in.doors.size(); di++ )
                {
                    const Door& door = in.doors[ di ];
                    if ( leafAxes[ di ] < 0 ) continue;
                    const int x0 = std::max( 0, int( std::floor( ( door.mins.x - v - g.origin.x ) / v ) ) ), x1 = std::min( g.nx - 1, int( std::floor( ( door.maxs.x + v - g.origin.x ) / v ) ) );
                    const int y0 = std::max( 0, int( std::floor( ( door.mins.y - v - g.origin.y ) / v ) ) ), y1 = std::min( g.ny - 1, int( std::floor( ( door.maxs.y + v - g.origin.y ) / v ) ) );
                    const int z0 = std::max( 0, int( std::floor( ( door.mins.z - v - g.origin.z ) / v ) ) ), z1 = std::min( g.nz - 1, int( std::floor( ( door.maxs.z + v - g.origin.z ) / v ) ) );
                    if ( int64_t( x1 - x0 + 1 ) * ( y1 - y0 + 1 ) * ( z1 - z0 + 1 ) > 100000 ) continue;
                    for ( int z = z0; z <= z1; z++ )
                        for ( int y = y0; y <= y1; y++ )
                            for ( int x = x0; x <= x1; x++ ) doorway.insert( cubeKey( x, y, z ) );
                }
            auto kind = [ & ]( int x, int y, int z ) -> int
            {
                if ( !g.In( x, y, z ) ) return 0;
                Brick* b = g.Get( x, y, z );
                const int l = Local( x, y, z );
                const uint8_t st = b->state[ size_t( l ) ];
                if ( st == kExcluded ) return 3;
                // Out of Ultra's zones (round 13): no walks there, but where the fine pass may extend.
                if ( zone && !zone->Fine( x, y, z ) && !extendable( x, y, z ) ) return st == kAir ? 2 : 0;
                if ( st == kAir || st == kUnknown || st == kOpen ) return 2;
                if ( st != kSolid || IsCore( *b, l ) ) return 0;
                if ( !doorway.empty() && doorway.count( cubeKey( x, y, z ) ) ) return 0;
                const int cap = g.CapZ( x, y );
                if ( cap < 0 || z > cap || ( !skyboxes.empty() && inSkybox( x, y, z ) ) ) return 0;
                return 1;
            };
            // A channel from cube centre a to the next cube's centre b along `axis`: the ray between
            // them is clear, and so is one of two rays beside it on each side axis (0.3 of a cube off).
            // A centre right on a duct's wall grazes it: then the same a little off the centre.
            const float side = 0.3f * v, nudge = 0.15f * v;
            auto channelAt = [ & ]( Vec3 a, Vec3 b, int axis ) -> bool
            {
                if ( world.FirstHit( a, b ) < 1.0f ) return false;
                for ( int k = 0; k < 3; k++ )
                {
                    if ( k == axis ) continue;
                    const Vec3 off{ k == 0 ? side : 0.0f, k == 1 ? side : 0.0f, k == 2 ? side : 0.0f };
                    if ( world.FirstHit( a + off, b + off ) < 1.0f && world.FirstHit( a - off, b - off ) < 1.0f ) return false;
                }
                return true;
            };
            auto onFace = [ & ]( Vec3 c ) -> bool
            {
                const int x = int( std::floor( ( c.x - g.origin.x ) / v ) ), y = int( std::floor( ( c.y - g.origin.y ) / v ) ), z = int( std::floor( ( c.z - g.origin.z ) / v ) );
                if ( !g.In( x, y, z ) ) return false;
                const Brick* b = g.Find( x, y, z );
                return b && IsOnFace( *b, Local( x, y, z ) );
            };
            auto channel = [ & ]( Vec3 a, Vec3 b, int axis ) -> bool
            {
                if ( channelAt( a, b, axis ) ) return true;
                // Nudged only when a centre lies on a brush's face: its ray may only graze the face.
                if ( !onFace( a ) && !onFace( b ) ) return false;
                const int k1 = axis == 0 ? 1 : 0, k2 = axis == 2 ? 1 : 2;
                for ( int i = -1; i <= 1; i++ )
                    for ( int j = -1; j <= 1; j++ )
                    {
                        if ( !i && !j ) continue;
                        Vec3 off;
                        ( k1 == 0 ? off.x : ( k1 == 1 ? off.y : off.z ) ) = float( i ) * nudge;
                        ( k2 == 0 ? off.x : ( k2 == 1 ? off.y : off.z ) ) = float( j ) * nudge;
                        if ( channelAt( a + off, b + off, axis ) ) return true;
                    }
                return false;
            };
            struct Step { int x, y, z, dir; };
            std::vector<Step> path;
            struct Waiting { Step cube; uint16_t exits; };
            std::vector<Waiting> deferred;
            std::function<void( const std::vector<Step>&, uint16_t )> open;
            auto rescueFrom = [ & ]( int ax, int ay, int az, int f )
            {
                const int x = ax + kFace[ f ][ 0 ], y = ay + kFace[ f ][ 1 ], z = az + kFace[ f ][ 2 ];
                if ( kind( x, y, z ) != 1 ) return;
                // Its first cube goes straight on (a cube in front of a wall turns at once).
                if ( kind( x + kFace[ f ][ 0 ], y + kFace[ f ][ 1 ], z + kFace[ f ][ 2 ] ) == 0 ) return;
                if ( !channel( g.Center( ax, ay, az ), g.Center( x, y, z ), f / 2 ) ) return;
                path.clear();
                path.push_back( { x, y, z, f } );
                uint16_t exits = 0;
                for ( int steps = 0; steps < set.gapMaxCubes && !exits; steps++ )
                {
                    const Step cur = path.back();
                    const Vec3 c = g.Center( cur.x, cur.y, cur.z );
                    const int back = cur.dir ^ 1;
                    int kinds[ 6 ];
                    for ( int k = 0; k < 6; k++ ) kinds[ k ] = k == back ? -1 : kind( cur.x + kFace[ k ][ 0 ], cur.y + kFace[ k ][ 1 ], cur.z + kFace[ k ][ 2 ] );
                    auto centre = [ & ]( int k ) { return g.Center( cur.x + kFace[ k ][ 0 ], cur.y + kFace[ k ][ 1 ], cur.z + kFace[ k ][ 2 ] ); };
                    // Every open cube beside it is reached through the channel, or it is no channel.
                    for ( int k = 0; k < 6; k++ )
                    {
                        if ( kinds[ k ] == 3 ) return;
                        if ( kinds[ k ] != 2 ) continue;
                        if ( !channel( c, centre( k ), k / 2 ) ) return;
                        exits = uint16_t( exits | ( 1 << k ) );
                    }
                    if ( exits ) break;   // out into air
                    // On: straight if it can, else the one way it turns.
                    int next = -1;
                    if ( kinds[ cur.dir ] == 1 && channel( c, centre( cur.dir ), cur.dir / 2 ) ) next = cur.dir;
                    else if ( path.size() > 1 )
                        for ( int k = 0; k < 6; k++ )
                        {
                            if ( k == back || k == cur.dir || kinds[ k ] != 1 || !channel( c, centre( k ), k / 2 ) ) continue;
                            if ( next >= 0 ) return;   // a fork, or a sheet in front of a wall: not a channel
                            next = k;
                        }
                    if ( next < 0 ) return;
                    const Step n{ cur.x + kFace[ next ][ 0 ], cur.y + kFace[ next ][ 1 ], cur.z + kFace[ next ][ 2 ], next };
                    for ( const Step& q : path ) if ( q.x == n.x && q.y == n.y && q.z == n.z ) return;
                    path.push_back( n );
                }
                if ( !exits ) return;
                // A walk of one cube is mostly a doorway's or a window's edge between two parts of
                // the air the flood reaches anyway (toska lost 22 door links to them at 24 units):
                // it waits until the flood is done, and opens only if it still leads into air no
                // seed reached (a gap in a duct). At coarse cubes, which close most doorways, one is
                // enough at once (gm_boreas at 50 units: 54 sealed rooms with two cubes, 17 with one).
                if ( v < 40.0f && path.size() < size_t( std::max( 1, set.gapMinCubes ) ) ) { deferred.push_back( { path[ 0 ], exits } ); return; }
                open( path, exits );
            };
            // Opens a walk: each cube leads back the way the walk came and on the way it went.
            open = [ & ]( const std::vector<Step>& walk, uint16_t out )
            {
                for ( size_t i = 0; i < walk.size(); i++ )
                {
                    const Step& q = walk[ i ];
                    uint16_t faces = uint16_t( 1 << ( q.dir ^ 1 ) );
                    faces = uint16_t( faces | ( i + 1 < walk.size() ? ( 1 << walk[ i + 1 ].dir ) : out ) );
                    Brick* b = g.Get( q.x, q.y, q.z );
                    const int l = Local( q.x, q.y, q.z );
                    b->state[ size_t( l ) ] = kAir;
                    g.MakeAirBrick( *b );
                    b->flags[ size_t( l ) ] = uint16_t( kFlagRescued | ( faces << kFlagFaceShift ) );
                    air.push_back( Grid::Pack( g.BrickIndex( q.x, q.y, q.z ), l ) );
                    if ( zone && !zone->Fine( q.x, q.y, q.z ) ) extended++;   // Ultra: walked out of the zone (round 13)
                }
                stats.rescuedVoxels += walk.size();
            };

            // The one-cube walks that waited: those that still lead into air no seed reached.
            auto openDeferred = [ & ]() -> bool
            {
                bool any = false;
                std::vector<Waiting> list;
                list.swap( deferred );
                for ( const Waiting& w : list )
                {
                    const Step& q = w.cube;
                    if ( g.Get( q.x, q.y, q.z )->state[ size_t( Local( q.x, q.y, q.z ) ) ] != kSolid ) continue;
                    bool fresh = false;
                    for ( int k = 0; k < 6 && !fresh; k++ )
                    {
                        if ( !( ( w.exits >> k ) & 1 ) ) continue;
                        const int ex = q.x + kFace[ k ][ 0 ], ey = q.y + kFace[ k ][ 1 ], ez = q.z + kFace[ k ][ 2 ];
                        const uint8_t st = g.Get( ex, ey, ez )->state[ size_t( Local( ex, ey, ez ) ) ];
                        fresh = st == kUnknown || st == kOpen;
                    }
                    if ( !fresh )
                    {
                        if ( closed && ( ( w.exits >> q.dir ) & 1 ) ) closed->push_back( { q.x, q.y, q.z, q.dir / 2 } );
                        continue;
                    }
                    open( { q }, w.exits );
                    any = true;
                }
                return any;
            };

            // A seed on the floor or in a prop: the nearest open voxel around it. 1: new air there,
            // 0: already air, -1: none.
            auto place = [ & ]( const Vec3& seed ) -> int
            {
                const int sx = int( std::floor( ( seed.x - g.origin.x ) / v ) ), sy = int( std::floor( ( seed.y - g.origin.y ) / v ) ), sz = int( std::floor( ( seed.z - g.origin.z ) / v ) );
                for ( int r = 0; r <= 3; r++ )
                    for ( int dz = -r; dz <= r; dz++ )
                        for ( int dy = -r; dy <= r; dy++ )
                            for ( int dx = -r; dx <= r; dx++ )
                            {
                                const int x = sx + dx, y = sy + dy, z = sz + dz;
                                if ( !g.In( x, y, z ) ) continue;
                                const uint8_t st = g.Get( x, y, z )->state[ size_t( Local( x, y, z ) ) ];
                                if ( st == kAir ) return 0;
                                if ( st == kUnknown && tryAir( x, y, z ) ) return 1;
                            }
                return -1;
            };
            // Grows the air from air[head]. 0 done, 1 too big, 2 cancelled, 3 more than `limit`
            // cubes from air[from] on (a pocket: see below).
            size_t head = 0;
            auto grow = [ & ]( size_t from, uint64_t limit ) -> int
            {
                for ( ; head < air.size(); head++ )
                {
                    const uint32_t id = air[ head ];
                    int x, y, z;
                    g.Unpack( id, x, y, z );
                    const uint16_t fl = g.BrickOf( id ).flags[ id % kBrickVoxels ];
                    for ( int f = 0; f < 6; f++ )
                    {
                        if ( ( fl & kFlagRescued ) && !( ( fl >> ( kFlagFaceShift + f ) ) & 1 ) ) continue;
                        const int qx = x + kFace[ f ][ 0 ], qy = y + kFace[ f ][ 1 ], qz = z + kFace[ f ][ 2 ];
                        if ( tryAir( qx, qy, qz ) || !rescue ) continue;
                        // A walk starts only into a solid cube (kind() is 1 for kSolid alone): most faces
                        // lead into air, and the walk's first tests cost more than this (round 14).
                        const Brick* nb = g.In( qx, qy, qz ) ? g.Find( qx, qy, qz ) : nullptr;
                        if ( nb && nb->state[ size_t( Local( qx, qy, qz ) ) ] == kSolid ) rescueFrom( x, y, z, f );
                    }
                    if ( air.size() > maxAir ) return 1;
                    if ( limit && air.size() - from > limit ) return 3;
                    if ( ( head & 0xFFFFF ) == 0 )
                    {
                        if ( cancelled() ) return 2;
                        if ( report ) report( float( head ) / float( std::max<size_t>( air.size(), 1 ) ) );
                    }
                }
                return 0;
            };
            auto fail = [ & ]( int status ) -> bool
            {
                if ( status == 2 ) { error = "cancelled"; return false; }
                // Where the air got to (a leak out of the map shows as a box much bigger than it).
                int lo[ 3 ] = { 1 << 30, 1 << 30, 1 << 30 }, hi[ 3 ] = { -1, -1, -1 };
                for ( size_t k = 0; k < air.size(); k += 7 )
                {
                    int ax, ay, az;
                    g.Unpack( air[ k ], ax, ay, az );
                    const int c[ 3 ] = { ax, ay, az };
                    for ( int d = 0; d < 3; d++ ) { lo[ d ] = std::min( lo[ d ], c[ d ] ); hi[ d ] = std::max( hi[ d ], c[ d ] ); }
                }
                char buf[ 256 ];
                std::snprintf( buf, sizeof( buf ), "too big: over %llu air cubes of %.0f units, reaching x %.0f..%.0f, y %.0f..%.0f, z %.0f..%.0f",
                    (unsigned long long)maxAir, v, g.origin.x + lo[ 0 ] * v, g.origin.x + ( hi[ 0 ] + 1 ) * v, g.origin.y + lo[ 1 ] * v, g.origin.y + ( hi[ 1 ] + 1 ) * v,
                    g.origin.z + lo[ 2 ] * v, g.origin.z + ( hi[ 2 ] + 1 ) * v );
                error = buf;
                return false;
            };

            // Where people are first (spawn points, players: round 12, C4), so every player's bake
            // finds the same air; then every other seed. A place only another seed reaches (a prop
            // or brush entity in a sealed part of the map) that holds more than pocketShare of the
            // people's air, but less than all of it, is left out: no one can get there. A smaller
            // pocket is kept (a closet a player may stand in), and so is a bigger one (the people
            // may be in a sealed spawn room, and the map lies beyond), if the map's things are there
            // too: the empty box round a map's tunnels is bigger than they are, and one prop in a wall
            // led into it (ph_ratrun_sewers: 1 of its 110 seeds in there, 70 in the tunnels; gm_k9's
            // real map beyond the spawn: 96 against 19; beta12).
            // Ultra's fine pass (round 13): the coarse pass's air in the zones comes first, as people do.
            const bool zoneSeeded = pass && !pass->zoneSeeds.empty();
            const bool people = ( !in.people.empty() || zoneSeeded ) && set.pocketShare > 0.0f;
            if ( zoneSeeded ) for ( const auto& c : pass->zoneSeeds ) tryAir( c[ 0 ], c[ 1 ], c[ 2 ] );
            if ( people ) for ( const Vec3& p : in.people ) place( p );
            if ( people ) for ( const Vec3& p : in.teleports ) place( p );
            if ( air.empty() || !people )
            {
                for ( const Vec3& s : in.seeds ) place( s );
                for ( const Vec3& s : in.teleports ) place( s );
                if ( air.empty() ) { error = "no air around the spawn points"; return false; }
                if ( const int st = grow( 0, 0 ) ) return fail( st );
            }
            else
            {
                if ( const int st = grow( 0, 0 ) ) return fail( st );
                while ( rescue && openDeferred() )
                    if ( const int st = grow( 0, 0 ) ) return fail( st );
                const uint64_t primary = air.size();
                const uint64_t keepUnder = uint64_t( double( set.pocketShare ) * double( primary ) );
                // Seeds whose own cube is air by now.
                auto seedsInAir = [ & ]() -> size_t
                {
                    size_t n = 0;
                    for ( const Vec3& s : in.seeds )
                    {
                        const int x = int( std::floor( ( s.x - g.origin.x ) / v ) ), y = int( std::floor( ( s.y - g.origin.y ) / v ) ), z = int( std::floor( ( s.z - g.origin.z ) / v ) );
                        if ( !g.In( x, y, z ) ) continue;
                        const Brick* b = g.Find( x, y, z );
                        n += b && b->state[ size_t( Local( x, y, z ) ) ] == kAir ? 1 : 0;
                    }
                    return n;
                };
                const size_t withPeople = seedsInAir();
                size_t inAir = withPeople;
                for ( const Vec3& s : in.seeds )
                {
                    const size_t from = air.size();
                    if ( place( s ) != 1 ) continue;
                    int st = grow( from, primary );
                    bool leave = st == 0 && air.size() - from > keepUnder;
                    if ( st == 3 )   // bigger than the people's air
                    {
                        st = grow( from, 0 );
                        leave = st == 0 && float( seedsInAir() - inAir ) < set.pocketSeedShare * float( withPeople );
                    }
                    if ( leave )
                    {
                        // Left out: its cubes stay out of every later step (and are never flooded again).
                        for ( size_t k = from; k < air.size(); k++ ) g.BrickOf( air[ k ] ).state[ air[ k ] % kBrickVoxels ] = kExcluded;
                        stats.pocketsLeftOut++;
                        stats.pocketVoxelsLeftOut += air.size() - from;
                        air.resize( from );
                        head = from;
                    }
                    else inAir = seedsInAir();
                    if ( st ) return fail( st );
                }
            }
            while ( rescue && openDeferred() )
                if ( const int st = grow( 0, 0 ) ) return fail( st );
            if ( pass && pass->extended ) *pass->extended = extended;
            return true;
        }

        // One attempt at a given voxel size. Returns false with error "too big" when the air
        // has more voxels than allowed (the caller retries larger).
        bool BakeAt( const BakeInput& in, float voxelSize, SoundMap& out, std::string& error, const BakePassOptions* passOptions = nullptr )
        {
            const auto start = std::chrono::steady_clock::now();
            const BakeSettings& set = in.settings;
            auto cancelled = [ & ] { return in.cancel && in.cancel->load( std::memory_order_relaxed ); };
            auto progress = [ & ]( const char* phase, float p ) { if ( in.progress ) in.progress( phase, std::clamp( p, 0.0f, 1.0f ) ); };
            BakeStats stats;
            stats.voxelSize = voxelSize;

            Grid g( in, voxelSize, passOptions );
            // A plain bake's size ladder steps up from here. Ultra's fine pass (a fixed grid) only holds
            // bricks where its zones are (round 14: gm_construct's 60 M were refused, and Ultra quietly
            // saved the Accurate bake); its air budget bounds it.
            const uint64_t gridBricks = uint64_t( g.bx ) * g.by * g.bz;
            if ( gridBricks > ( passOptions && passOptions->fixedGrid ? ( uint64_t( 1 ) << 28 ) : 50000000ull ) ) { error = "too big"; return false; }   // 2^28: what a file may hold (sound_map.cpp)
            if ( passOptions && passOptions->covered ) passOptions->covered->Allocate( 1, g.nx, g.ny, g.nz );
            const float v = g.voxel;
            const float vm = v * kMetresPerUnit;   // voxel edge in metres

            //
            // 1. Air: flood fill from the seeds.
            //
            auto t0 = std::chrono::steady_clock::now();
            progress( "air", 0.0f );
            std::vector<uint32_t> air;
            air.reserve( 1 << 20 );
            std::vector<ClosedGap> closedGaps;
            if ( !FloodAir( in, g, set.gapRescue, set.maxAirVoxels, air, stats, error, cancelled, [ & ]( float p ) { progress( "air", 0.25f * p ); }, passOptions, &closedGaps ) ) return false;
            stats.airVoxels = air.size();
            stats.phaseSeconds[ 0 ] = Since( t0 );

            //
            // 2. Horizontal clearance: each air voxel's distance to the nearest wall in its own
            // horizontal slice (chamfer 3-4, Dial's buckets). Floors and ceilings don't count, so
            // a room and a corridor of the same height still differ: rooms are wide, corridors
            // and doorways narrow.
            //
            t0 = std::chrono::steady_clock::now();
            progress( "distance", 0.25f );
            auto at = [ & ]( int x, int y, int z, Brick*& b ) -> int   // local index, or -1 if not air
            {
                if ( !g.In( x, y, z ) ) return -1;
                b = g.Find( x, y, z );
                if ( !b ) return -1;
                const int l = Local( x, y, z );
                return b->state[ size_t( l ) ] == kAir ? l : -1;
            };
            auto stateAt = [ & ]( int x, int y, int z ) -> uint8_t
            {
                if ( !g.In( x, y, z ) ) return kOpen;
                Brick* b = g.Find( x, y, z );
                return b ? b->state[ size_t( Local( x, y, z ) ) ] : kUnknown;
            };
            // Indoors (round 12, A2): never one room with open air.
            auto indoorAt = []( const Brick* b, int l ) -> uint16_t { return uint16_t( b->flags[ size_t( l ) ] & kFlagIndoor ); };
            auto indoorOf = [ & ]( uint32_t id ) -> uint16_t { return indoorAt( &g.BrickOf( id ), int( id % kBrickVoxels ) ); };

            //
            // 1b. Roof cover (round 12, A2). An air cube is covered when the first cube above it
            // that isn't air is a solid (not sky, not open air over the cap). Covered air that
            // reaches coverMinDepthM in from open air somewhere, in a covered space of at least
            // coverMinM3, is indoors: a hangar, a garage, an open-sided hall, a house. Eaves,
            // balconies, a bus stop stay with the open air. The rooms below never mix the two, so a
            // wide door into the open is a doorway in the plane where the roof ends.
            //
            if ( set.coverSplit )
            {
                auto labelAt = [ & ]( uint32_t id ) -> uint32_t& { return g.BrickOf( id ).label[ id % kBrickVoxels ]; };
                // (Lists only of the floods' edges, not of all the covered air: on Ultra's zones three of
                // those were the bake's peak, 190 MB of de_school2's 800: beta12.)
                auto flagsAt = [ & ]( uint32_t id ) -> uint16_t& { return g.BrickOf( id ).flags[ id % kBrickVoxels ]; };
                for ( uint32_t id : air )
                {
                    int x, y, z;
                    g.Unpack( id, x, y, z );
                    if ( stateAt( x, y, z + 1 ) != kSolid ) continue;   // a run's top under air, sky or open air
                    for ( int zz = z; ; zz-- )                         // the run of air under it
                    {
                        Brick* b;
                        const int l = at( x, y, zz, b );
                        if ( l < 0 ) break;
                        b->flags[ size_t( l ) ] |= kFlagCovered;
                        if ( passOptions && passOptions->covered ) passOptions->covered->Set( x, y, zz );   // Ultra's zones (round 13)
                    }
                }
                // Steps in from open air (in the label word for now): a cube k steps in has its
                // centre (k - 0.5) cubes inside; those within coverMinDepthM are shallow.
                const int shallow = std::max( 1, int( std::ceil( set.coverMinDepthM / vm + 0.5f ) ) - 1 );
                std::vector<uint32_t> frontier, next;
                for ( uint32_t id : air )
                {
                    if ( !( flagsAt( id ) & kFlagCovered ) ) continue;
                    int x, y, z;
                    g.Unpack( id, x, y, z );
                    for ( const auto& f : kFace )
                    {
                        Brick* b;
                        const int l = at( x + f[ 0 ], y + f[ 1 ], z + f[ 2 ], b );
                        if ( l >= 0 && !( b->flags[ size_t( l ) ] & kFlagCovered ) ) { labelAt( id ) = 1; frontier.push_back( id ); break; }
                    }
                }
                for ( uint32_t d = 2; d <= uint32_t( shallow ) && !frontier.empty(); d++ )
                {
                    next.clear();
                    for ( uint32_t id : frontier )
                    {
                        int x, y, z;
                        g.Unpack( id, x, y, z );
                        for ( const auto& f : kFace )
                        {
                            Brick* b;
                            const int l = at( x + f[ 0 ], y + f[ 1 ], z + f[ 2 ], b );
                            if ( l < 0 || !( b->flags[ size_t( l ) ] & kFlagCovered ) || b->label[ size_t( l ) ] != 0 ) continue;
                            b->label[ size_t( l ) ] = d;
                            next.push_back( Grid::Pack( g.BrickIndex( x + f[ 0 ], y + f[ 1 ], z + f[ 2 ] ), l ) );
                        }
                    }
                    frontier.swap( next );
                }
                // Indoors: the deep cubes, and the shallow ones a path down the depth leads to from
                // them: the band inside a hangar's door, out to where its roof ends; not the eaves along
                // a wall, which no deeper cube leads to (a doorway passes one cube of them on).
                std::vector<uint32_t> grow;
                for ( uint32_t id : air )
                {
                    if ( !( flagsAt( id ) & kFlagCovered ) || labelAt( id ) != 0 ) continue;
                    flagsAt( id ) |= kFlagIndoor;
                    int x, y, z;
                    g.Unpack( id, x, y, z );
                    for ( const auto& f : kFace )
                    {
                        Brick* b;
                        const int l = at( x + f[ 0 ], y + f[ 1 ], z + f[ 2 ], b );
                        if ( l >= 0 && ( b->flags[ size_t( l ) ] & kFlagCovered ) && b->label[ size_t( l ) ] == uint32_t( shallow ) ) { grow.push_back( id ); break; }
                    }
                }
                for ( size_t q = 0; q < grow.size(); q++ )
                {
                    const uint32_t d = labelAt( grow[ q ] ) == 0 ? uint32_t( shallow ) + 1 : labelAt( grow[ q ] );
                    if ( d <= 1 ) continue;
                    int x, y, z;
                    g.Unpack( grow[ q ], x, y, z );
                    for ( const auto& f : kFace )
                    {
                        Brick* b;
                        const int l = at( x + f[ 0 ], y + f[ 1 ], z + f[ 2 ], b );
                        if ( l < 0 || ( b->flags[ size_t( l ) ] & ( kFlagIndoor ) ) || !( b->flags[ size_t( l ) ] & kFlagCovered ) || b->label[ size_t( l ) ] != d - 1 ) continue;
                        b->flags[ size_t( l ) ] |= kFlagIndoor;
                        grow.push_back( Grid::Pack( g.BrickIndex( x + f[ 0 ], y + f[ 1 ], z + f[ 2 ] ), l ) );
                    }
                }
                // ... in a covered space of at least coverMinM3 (a bus stop's roof is no room).
                const uint64_t minCubes = uint64_t( std::ceil( set.coverMinM3 / ( vm * vm * vm ) ) );
                constexpr uint32_t kSeenBit = 0x80000000u;
                std::vector<uint32_t>().swap( grow );
                std::vector<uint32_t> part;   // its first minCubes cubes: all of a space too small
                for ( uint32_t seed : air )
                {
                    if ( !( flagsAt( seed ) & kFlagIndoor ) || ( labelAt( seed ) & kSeenBit ) ) continue;
                    part.assign( 1, seed );
                    frontier.assign( 1, seed );
                    labelAt( seed ) |= kSeenBit;
                    uint64_t cubes = 1;
                    while ( !frontier.empty() )
                    {
                        next.clear();
                        for ( uint32_t id : frontier )
                        {
                            int x, y, z;
                            g.Unpack( id, x, y, z );
                            for ( const auto& f : kFace )
                            {
                                Brick* b;
                                const int l = at( x + f[ 0 ], y + f[ 1 ], z + f[ 2 ], b );
                                if ( l < 0 || !( b->flags[ size_t( l ) ] & kFlagIndoor ) || ( b->label[ size_t( l ) ] & kSeenBit ) ) continue;
                                b->label[ size_t( l ) ] |= kSeenBit;
                                next.push_back( Grid::Pack( g.BrickIndex( x + f[ 0 ], y + f[ 1 ], z + f[ 2 ] ), l ) );
                                if ( ++cubes < minCubes ) part.push_back( next.back() );
                            }
                        }
                        frontier.swap( next );
                    }
                    if ( cubes < minCubes )
                        for ( uint32_t id : part ) flagsAt( id ) &= uint16_t( ~kFlagIndoor );
                }
                for ( uint32_t id : air ) labelAt( id ) = 0;
                if ( cancelled() ) { error = "cancelled"; return false; }
            }
            // Each slice on its own (the chamfer only moves in x and y), so its layers of bricks are
            // shared out among up to 4 threads, as the rays are (round 14: on one thread this step and
            // 1b took a sixth of the bake; gm_construct at Accurate 5.2 -> 2.9 s, toska 10.4 -> 3.7 s).
            // A thread writes its own layers' cubes alone and looks bricks up without the grid's last
            // brick (Peek); every cube gets the same distance.
            const int layers = std::max( 1, g.bz );
            const unsigned hardware = std::max( 1u, std::thread::hardware_concurrency() );
            const int threads = std::clamp( int( std::min( 4u, std::max( 1u, hardware - 1 ) ) ), 1, layers );
            const int callerPriority = CallerPriority();
            std::atomic<size_t> done{ 0 };
            std::atomic<bool> stopped{ false }, outOfMemory{ false };
            auto clearance = [ & ]( int part, bool worker )
            {
                if ( worker ) MatchCallerPriority( callerPriority );
                auto airAt = [ & ]( int x, int y, int z, Brick*& b ) -> int   // `at` without the grid's last brick
                {
                    if ( !g.In( x, y, z ) ) return -1;
                    b = g.Peek( x, y, z );
                    if ( !b ) return -1;
                    const int l = Local( x, y, z );
                    return b->state[ size_t( l ) ] == kAir ? l : -1;
                };
                std::vector<uint32_t> buckets[ 8 ];
                for ( uint32_t id : air )
                {
                    Brick& b0 = g.BrickOf( id );
                    if ( ( b0.z0 / kBrick ) % threads != part ) continue;
                    int x, y, z;
                    g.Unpack( id, x, y, z );
                    for ( int f = 0; f < 4; f++ )
                    {
                        const int xx = x + kFace[ f ][ 0 ], yy = y + kFace[ f ][ 1 ];
                        const Brick* b = g.In( xx, yy, z ) ? g.Peek( xx, yy, z ) : nullptr;
                        if ( b && b->state[ size_t( Local( xx, yy, z ) ) ] == kSolid )
                        {
                            b0.dist[ id % kBrickVoxels ] = 2;
                            buckets[ 2 ].push_back( id );
                            break;
                        }
                    }
                }
                uint32_t d = 2;
                size_t pending = buckets[ 2 ].size(), mine = 0;
                while ( pending > 0 && d < 65000 )
                {
                    std::vector<uint32_t> list;
                    list.swap( buckets[ d % 8 ] );
                    pending -= list.size();
                    for ( uint32_t id : list )
                    {
                        Brick& b0 = g.BrickOf( id );
                        if ( b0.dist[ id % kBrickVoxels ] != d ) continue;
                        int x, y, z;
                        g.Unpack( id, x, y, z );
                        for ( int dy = -1; dy <= 1; dy++ )
                            for ( int dx = -1; dx <= 1; dx++ )
                            {
                                if ( dx == 0 && dy == 0 ) continue;
                                Brick* b;
                                const int l = airAt( x + dx, y + dy, z, b );
                                if ( l < 0 ) continue;
                                const uint32_t nd = d + uint32_t( dx != 0 && dy != 0 ? 4 : 3 );
                                if ( nd < b->dist[ size_t( l ) ] )
                                {
                                    b->dist[ size_t( l ) ] = uint16_t( nd );
                                    buckets[ nd % 8 ].push_back( Grid::Pack( g.PeekIndex( x + dx, y + dy, z ), l ) );
                                    pending++;
                                }
                            }
                        if ( ( ++mine & 0xFFFF ) == 0 )
                        {
                            done += 0x10000;
                            if ( stopped || cancelled() ) { stopped = true; return; }
                            // Progress and its status line from the calling thread only.
                            if ( !worker && ( mine & 0x3FFFF ) == 0 )
                                progress( "distance", 0.25f + 0.15f * float( std::min<size_t>( done, air.size() ) ) / float( air.size() ) );
                        }
                    }
                    d++;
                }
            };
            {
                // Out of memory on a worker ends the bake as it would on one thread (not the process).
                auto guarded = [ & ]( int part, bool worker )
                {
                    try { clearance( part, worker ); }
                    catch ( const std::bad_alloc& ) { outOfMemory = true; stopped = true; }
                };
                std::vector<std::thread> pool;
                for ( int k = 1; k < threads; k++ ) pool.emplace_back( guarded, k, true );
                guarded( 0, false );
                for ( std::thread& t : pool ) t.join();
            }
            if ( outOfMemory ) throw std::bad_alloc();
            if ( stopped ) { error = "cancelled"; return false; }
            stats.phaseSeconds[ 1 ] = Since( t0 );

            //
            // 3. Watershed from the most open points down.
            //
            t0 = std::chrono::steady_clock::now();
            progress( "rooms", 0.40f );
            auto distOf = [ & ]( uint32_t id ) -> uint16_t { return g.BrickOf( id ).dist[ id % kBrickVoxels ]; };
            auto labelOf = [ & ]( uint32_t id ) -> uint32_t& { return g.BrickOf( id ).label[ id % kBrickVoxels ]; };
            // Voxels far from any wall (open ground) all share the top level.
            std::vector<uint32_t> order( air.size() );
            {
                std::vector<uint32_t> count( 65537, 0 );
                for ( uint32_t id : air ) count[ distOf( id ) ]++;
                // Descending: positions per level.
                std::vector<uint32_t> levelStart( 65537, 0 );
                uint32_t pos = 0;
                for ( int d = 65535; d >= 0; d-- ) { levelStart[ size_t( d ) ] = pos; pos += count[ size_t( d ) ]; }
                for ( uint32_t id : air ) order[ levelStart[ distOf( id ) ]++ ] = id;
            }
            std::vector<uint16_t> peak( 1, 0 );       // basin -> its seed level (basin 0 unused)
            std::vector<uint32_t> basinVoxels( 1, 0 );
            std::vector<uint8_t> basinIndoor( 1, 0 );   // round 12, A2
            std::unordered_map<uint64_t, uint16_t> saddles;   // pair -> highest level where they touch
            auto edge = [ & ]( uint32_t a, uint32_t b, uint16_t d )
            {
                if ( a == b ) return;
                const uint64_t key = a < b ? ( uint64_t( a ) << 32 ) | b : ( uint64_t( b ) << 32 ) | a;
                auto [ it, inserted ] = saddles.try_emplace( key, d );
                if ( !inserted && d > it->second ) it->second = d;
            };
            {
                std::vector<uint32_t> queue;
                size_t i = 0;
                while ( i < order.size() )
                {
                    const uint16_t d = distOf( order[ i ] );
                    size_t j = i;
                    while ( j < order.size() && distOf( order[ j ] ) == d ) j++;
                    // Existing basins grow into this level first.
                    queue.clear();
                    for ( size_t k = i; k < j; k++ )
                    {
                        int x, y, z;
                        g.Unpack( order[ k ], x, y, z );
                        const uint16_t mine = indoorOf( order[ k ] );
                        for ( const auto& f : kFace )
                        {
                            Brick* b;
                            const int l = at( x + f[ 0 ], y + f[ 1 ], z + f[ 2 ], b );
                            if ( l >= 0 && b->label[ size_t( l ) ] != 0 && indoorAt( b, l ) == mine ) { queue.push_back( order[ k ] ); break; }
                        }
                    }
                    for ( size_t q = 0; q < queue.size(); q++ )
                    {
                        const uint32_t id = queue[ q ];
                        if ( labelOf( id ) != 0 ) continue;
                        int x, y, z;
                        g.Unpack( id, x, y, z );
                        uint32_t best = 0;
                        uint16_t bestDist = 0;
                        uint32_t seen[ 6 ];
                        int nseen = 0;
                        const uint16_t mine = indoorOf( id );
                        for ( const auto& f : kFace )
                        {
                            Brick* b;
                            const int l = at( x + f[ 0 ], y + f[ 1 ], z + f[ 2 ], b );
                            if ( l < 0 || indoorAt( b, l ) != mine ) continue;
                            const uint32_t lab = b->label[ size_t( l ) ];
                            if ( lab == 0 )
                            {
                                if ( b->dist[ size_t( l ) ] == d ) queue.push_back( Grid::Pack( g.BrickIndex( x + f[ 0 ], y + f[ 1 ], z + f[ 2 ] ), l ) );
                                continue;
                            }
                            seen[ nseen++ ] = lab;
                            const uint16_t nd = b->dist[ size_t( l ) ];
                            if ( best == 0 || nd > bestDist || ( nd == bestDist && lab < best ) ) { best = lab; bestDist = nd; }
                        }
                        if ( best == 0 ) continue;
                        labelOf( id ) = best;
                        basinVoxels[ best ]++;
                        for ( int s = 0; s < nseen; s++ ) edge( best, seen[ s ], d );
                    }
                    // What is left of this level starts new basins (plateaus flood together).
                    for ( size_t k = i; k < j; k++ )
                    {
                        if ( labelOf( order[ k ] ) != 0 ) continue;
                        const uint32_t basin = uint32_t( peak.size() );
                        peak.push_back( d );
                        basinVoxels.push_back( 0 );
                        const uint16_t mine = indoorOf( order[ k ] );
                        basinIndoor.push_back( uint8_t( mine ? 1 : 0 ) );
                        queue.clear();
                        queue.push_back( order[ k ] );
                        labelOf( order[ k ] ) = basin;
                        for ( size_t q = 0; q < queue.size(); q++ )
                        {
                            basinVoxels[ basin ]++;
                            int x, y, z;
                            g.Unpack( queue[ q ], x, y, z );
                            for ( const auto& f : kFace )
                            {
                                Brick* b;
                                const int l = at( x + f[ 0 ], y + f[ 1 ], z + f[ 2 ], b );
                                if ( l < 0 || indoorAt( b, l ) != mine ) continue;
                                uint32_t& lab = b->label[ size_t( l ) ];
                                if ( lab == 0 && b->dist[ size_t( l ) ] == d )
                                {
                                    lab = basin;
                                    queue.push_back( Grid::Pack( g.BrickIndex( x + f[ 0 ], y + f[ 1 ], z + f[ 2 ] ), l ) );
                                }
                                else if ( lab != 0 && lab != basin ) edge( basin, lab, d );
                            }
                        }
                    }
                    i = j;
                    if ( cancelled() ) { error = "cancelled"; return false; }
                    progress( "rooms", 0.40f + 0.20f * float( i ) / float( order.size() ) );
                }
            }
            stats.basins = uint32_t( peak.size() - 1 );
            stats.phaseSeconds[ 2 ] = Since( t0 );
            std::vector<uint32_t>().swap( order );   // as large as the air list, and done with

            //
            // 4. Merge basins that don't meet in a narrow place.
            //
            t0 = std::chrono::steady_clock::now();
            progress( "merge", 0.60f );
            UnionFind uf( peak.size() );
            std::vector<uint16_t> rootPeak = peak;
            std::vector<uint64_t> rootVoxels( basinVoxels.begin(), basinVoxels.end() );
            struct Edge { uint32_t a, b; uint16_t saddle; };
            std::vector<Edge> edges;
            edges.reserve( saddles.size() );
            for ( const auto& [ key, s ] : saddles ) edges.push_back( { uint32_t( key >> 32 ), uint32_t( key & 0xFFFFFFFFu ), s } );
            std::sort( edges.begin(), edges.end(), []( const Edge& a, const Edge& b ) { return a.saddle > b.saddle || ( a.saddle == b.saddle && ( a.a < b.a || ( a.a == b.a && a.b < b.b ) ) ); } );
            const float voxelM3 = vm * vm * vm;
            auto join = [ & ]( uint32_t ra, uint32_t rb )
            {
                if ( rootPeak[ rb ] > rootPeak[ ra ] ) std::swap( ra, rb );
                uf.parent[ rb ] = ra;
                rootVoxels[ ra ] += rootVoxels[ rb ];
            };
            for ( const Edge& e : edges )
            {
                const uint32_t ra = uf.Find( e.a ), rb = uf.Find( e.b );
                if ( ra == rb ) continue;
                const float lo = float( std::min( rootPeak[ ra ], rootPeak[ rb ] ) ), hi = float( std::max( rootPeak[ ra ], rootPeak[ rb ] ) );
                // Apart only where they meet in a place clearly narrower than the narrower room...
                bool together = float( e.saddle ) > set.doorwayRatio * lo;
                // ... or, indoors, than the wider one, when the narrower is a room in its own right
                // (round 12, A3: a garage open across most of its front into a hall). Outdoors the
                // roof cover (A2) already keeps a garage apart from the street.
                if ( together && set.wideRatio > 0.0f && basinIndoor[ e.a ] && float( e.saddle ) < set.wideRatio * hi )
                {
                    const uint32_t narrow = rootPeak[ ra ] <= rootPeak[ rb ] ? ra : rb;
                    if ( double( rootVoxels[ narrow ] ) * double( voxelM3 ) >= double( set.wideMinM3 ) ) together = false;
                }
                if ( together ) join( ra, rb );
            }
            // Leftovers too small to be rooms join the neighbour they touch most openly.
            const uint64_t minVoxels = uint64_t( std::ceil( set.minRegionM3 / voxelM3 ) );
            for ( const Edge& e : edges )
            {
                const uint32_t ra = uf.Find( e.a ), rb = uf.Find( e.b );
                if ( ra == rb ) continue;
                if ( rootVoxels[ ra ] < minVoxels || rootVoxels[ rb ] < minVoxels ) join( ra, rb );
            }
            // Rooms: compact ids from 1.
            std::vector<uint32_t> roomOf( peak.size(), 0 );
            uint32_t rooms = 0;
            for ( uint32_t id : air )
            {
                uint32_t& lab = labelOf( id );
                const uint32_t r = uf.Find( lab );
                if ( roomOf[ r ] == 0 ) roomOf[ r ] = ++rooms;
                lab = roomOf[ r ];
            }
            stats.phaseSeconds[ 3 ] = Since( t0 );
            if ( rooms > 65000 ) { error = "too many rooms"; return false; }
            if ( cancelled() ) { error = "cancelled"; return false; }

            //
            // 4b. Corridors. A corridor drains into the rooms at its ends in the watershed (it has
            // no peak of its own), so it is found by thickness instead: the widest horizontal disc
            // of air each voxel sits in (capped at thinMax). A voxel near the wall of a big room
            // sits in one of the room's wide discs; a voxel in a corridor only in narrow ones.
            // Connected thin parts of a room, long enough and open only at their ends (not a
            // strip along a colonnade), become rooms of their own.
            //
            t0 = std::chrono::steady_clock::now();
            progress( "corridors", 0.62f );
            {
                const uint32_t thinThirds = uint32_t( std::max( 3.0f, set.corridorMaxHalfWidthM / vm * 3.0f ) );
                const uint32_t capThirds = thinThirds + 3;
                const int capVox = int( capThirds / 3 ) + 1;
                // Disc offsets per radius in voxels.
                std::vector<std::vector<std::pair<int, int>>> disc( size_t( capVox ) + 1 );
                for ( int r = 0; r <= capVox; r++ )
                    for ( int dy = -r; dy <= r; dy++ )
                        for ( int dx = -r; dx <= r; dx++ )
                            if ( dx * dx + dy * dy <= r * r ) disc[ size_t( r ) ].push_back( { dx, dy } );
                // Thickness in the label's high bits (thirds of a voxel, capped).
                for ( uint32_t id : air ) labelOf( id ) &= 0xFFFFu;
                // Discs are centred on the clearance's ridges (the middle of each space, in its
                // slice) and on the edge of the wide-open zone (clearance at the cap next to less).
                for ( uint32_t id : air )
                    if ( distOf( id ) >= capThirds ) labelOf( id ) = ( labelOf( id ) & 0xFFFFu ) | ( capThirds << 16 );
                for ( uint32_t id : air )
                {
                    const uint16_t h = distOf( id );
                    int x, y, z;
                    g.Unpack( id, x, y, z );
                    bool ridge = true, nearWide = false;
                    for ( int dy = -1; dy <= 1; dy++ )
                        for ( int dx = -1; dx <= 1; dx++ )
                        {
                            if ( dx == 0 && dy == 0 ) continue;
                            Brick* b;
                            const int l = at( x + dx, y + dy, z, b );
                            if ( l < 0 ) continue;
                            const uint16_t nh = b->dist[ size_t( l ) ];
                            if ( nh > h ) ridge = false;
                            if ( nh < capThirds ) nearWide = true;
                        }
                    if ( h >= capThirds ? !nearWide : !ridge ) continue;
                    const uint32_t r = std::min<uint32_t>( h, capThirds );
                    const int rv = int( r / 3 );
                    for ( const auto& [ dx, dy ] : disc[ size_t( std::min( rv, capVox ) ) ] )
                    {
                        Brick* b;
                        const int l = at( x + dx, y + dy, z, b );
                        if ( l < 0 ) continue;
                        uint32_t& lab = b->label[ size_t( l ) ];
                        if ( ( lab >> 16 ) < r ) lab = ( lab & 0xFFFFu ) | ( r << 16 );
                    }
                }
                // Each room's widest clearance.
                std::vector<uint32_t> roomPeak( rooms + 1, 0 );
                for ( uint32_t id : air ) roomPeak[ labelOf( id ) & 0xFFFFu ] = std::max<uint32_t>( roomPeak[ labelOf( id ) & 0xFFFFu ], distOf( id ) );
                auto thin = [ & ]( uint32_t lab, uint16_t ) -> bool
                {
                    const uint32_t t = lab >> 16, room = lab & 0xFFFFu;
                    return t <= thinThirds && float( t ) <= set.corridorRatio * float( roomPeak[ room ] );
                };
                // Thin parts: flood each one, measure it, keep it if it is a corridor.
                uint32_t next = rooms;
                std::vector<uint32_t> part, queue;
                std::vector<uint8_t> visited;   // per position in `air` would need an index: mark with a spare bit instead
                (void)visited;
                // Bit 15 of the thickness field marks voxels already looked at.
                constexpr uint32_t kSeen = 0x80000000u;
                // Room ids from the watershed; corridors already cut get ids above this.
                const uint32_t baseRooms = rooms;
                // May the flood go on into this voxel? Within the room, or (round 11, A1) across into
                // the next watershed room when that side is thin too: a hallway drains into the rooms
                // at both its ends, so its two halves carry two labels but are one corridor.
                auto joins = [ & ]( uint32_t lab, uint16_t d, uint32_t room ) -> bool
                {
                    const uint32_t r = lab & 0xFFFFu;
                    if ( r == 0 || r > baseRooms ) return false;
                    if ( r == room ) return true;
                    return thin( lab & ~kSeen, d );
                };
                for ( uint32_t seed : air )
                {
                    const uint32_t lab0 = labelOf( seed );
                    if ( ( lab0 & kSeen ) || ( lab0 & 0xFFFFu ) > baseRooms || !thin( lab0, distOf( seed ) ) ) continue;
                    const uint32_t room = lab0 & 0xFFFFu;
                    const uint16_t partIndoor = indoorOf( seed );
                    part.clear();
                    part.push_back( seed );
                    labelOf( seed ) |= kSeen;
                    uint64_t contact = 0;
                    for ( size_t q = 0; q < part.size(); q++ )
                    {
                        int x, y, z;
                        g.Unpack( part[ q ], x, y, z );
                        for ( const auto& f : kFace )
                        {
                            Brick* b;
                            const int l = at( x + f[ 0 ], y + f[ 1 ], z + f[ 2 ], b );
                            if ( l < 0 || indoorAt( b, l ) != partIndoor ) continue;
                            uint32_t& lab = b->label[ size_t( l ) ];
                            if ( !joins( lab, b->dist[ size_t( l ) ], room ) ) continue;
                            if ( !thin( lab & ~kSeen, b->dist[ size_t( l ) ] ) ) { contact++; continue; }
                            if ( lab & kSeen ) continue;
                            lab |= kSeen;
                            part.push_back( Grid::Pack( g.BrickIndex( x + f[ 0 ], y + f[ 1 ], z + f[ 2 ] ), l ) );
                        }
                    }
                    // Its length: the longest of two breadth-first sweeps (steps along it).
                    auto sweep = [ & ]( uint32_t from, uint32_t& farthest ) -> uint32_t
                    {
                        std::unordered_map<uint32_t, uint32_t> stepsOf;
                        stepsOf.reserve( part.size() * 2 );
                        queue.clear();
                        queue.push_back( from );
                        stepsOf[ from ] = 0;
                        uint32_t maxSteps = 0;
                        farthest = from;
                        for ( size_t q = 0; q < queue.size(); q++ )
                        {
                            const uint32_t sNow = stepsOf[ queue[ q ] ];
                            if ( sNow > maxSteps ) { maxSteps = sNow; farthest = queue[ q ]; }
                            int x, y, z;
                            g.Unpack( queue[ q ], x, y, z );
                            for ( const auto& f : kFace )
                            {
                                Brick* b;
                                const int l = at( x + f[ 0 ], y + f[ 1 ], z + f[ 2 ], b );
                                if ( l < 0 ) continue;
                                const uint32_t lab = b->label[ size_t( l ) ];
                                if ( indoorAt( b, l ) != partIndoor || !joins( lab, b->dist[ size_t( l ) ], room ) || !thin( lab & ~kSeen, b->dist[ size_t( l ) ] ) ) continue;
                                const uint32_t nid = Grid::Pack( g.BrickIndex( x + f[ 0 ], y + f[ 1 ], z + f[ 2 ] ), l );
                                if ( stepsOf.count( nid ) ) continue;
                                stepsOf[ nid ] = sNow + 1;
                                queue.push_back( nid );
                            }
                        }
                        return maxSteps;
                    };
                    const float volumeM3 = float( part.size() ) * voxelM3;
                    if ( volumeM3 < set.minRegionM3 ) continue;
                    uint32_t a, b2;
                    sweep( part[ 0 ], a );
                    const float lengthM = float( sweep( a, b2 ) + 1 ) * vm;
                    const float crossM2 = volumeM3 / std::max( vm, lengthM );
                    const float contactM2 = float( contact ) * vm * vm;
                    // (Plus a few faces: a duct a cube wide touches the rooms at its ends over more than
                    // three of its own cross-sections; round 12, A4.)
                    if ( lengthM < set.corridorMinLengthM || contactM2 > set.corridorMaxContact * crossM2 + 6.0f * vm * vm ) continue;
                    if ( next >= 65000 ) { error = "too many rooms"; return false; }
                    const uint32_t id = ++next;
                    for ( uint32_t v2 : part ) labelOf( v2 ) = ( labelOf( v2 ) & 0xFFFF0000u ) | id;
                    if ( cancelled() ) { error = "cancelled"; return false; }
                }
                for ( uint32_t id : air ) labelOf( id ) &= 0xFFFFu;
                rooms = next;
            }
            stats.phaseSeconds[ 3 ] += Since( t0 );

            //
            // 5. Long corridors become stretches.
            //
            t0 = std::chrono::steady_clock::now();
            progress( "corridors", 0.65f );
            {
                if ( rooms > 65000 ) { error = "too many rooms"; return false; }
                // Air grouped by room.
                std::vector<uint32_t> first( rooms + 2, 0 );
                for ( uint32_t id : air ) first[ labelOf( id ) + 1 ]++;
                for ( uint32_t r = 1; r <= rooms + 1; r++ ) first[ r ] += first[ r - 1 ];
                std::vector<uint32_t> byRoom( air.size() );
                {
                    std::vector<uint32_t> fill( first.begin(), first.end() );
                    for ( uint32_t id : air ) byRoom[ fill[ labelOf( id ) ]++ ] = id;
                }
                // Geodesic distance within one room (chamfer 3-4-5, Dial's buckets), kept in the
                // label's high 16 bits (0xFFFF: not reached). Returns the farthest voxel.
                std::vector<uint32_t> geoBuckets[ 8 ];
                auto geodesic = [ & ]( uint32_t room, uint32_t from, uint32_t& farthest ) -> uint32_t
                {
                    for ( uint32_t k = first[ room ]; k < first[ room + 1 ]; k++ ) labelOf( byRoom[ k ] ) = room | 0xFFFF0000u;
                    for ( auto& b : geoBuckets ) b.clear();
                    labelOf( from ) = room;
                    geoBuckets[ 0 ].push_back( from );
                    size_t pending = 1;
                    uint32_t d = 0, maxD = 0;
                    farthest = from;
                    while ( pending > 0 && d < 65000 )
                    {
                        std::vector<uint32_t> list;
                        list.swap( geoBuckets[ d % 8 ] );
                        pending -= list.size();
                        for ( uint32_t id : list )
                        {
                            if ( ( labelOf( id ) >> 16 ) != d ) continue;
                            if ( d > maxD ) { maxD = d; farthest = id; }
                            int x, y, z;
                            g.Unpack( id, x, y, z );
                            for ( int dz = -1; dz <= 1; dz++ )
                                for ( int dy = -1; dy <= 1; dy++ )
                                    for ( int dx = -1; dx <= 1; dx++ )
                                    {
                                        const int nstep = std::abs( dx ) + std::abs( dy ) + std::abs( dz );
                                        if ( nstep == 0 ) continue;
                                        Brick* b;
                                        const int l = at( x + dx, y + dy, z + dz, b );
                                        if ( l < 0 ) continue;
                                        uint32_t& lab = b->label[ size_t( l ) ];
                                        if ( ( lab & 0xFFFFu ) != room ) continue;
                                        const uint32_t nd = d + uint32_t( nstep == 1 ? 3 : ( nstep == 2 ? 4 : 5 ) );
                                        if ( nd < ( lab >> 16 ) )
                                        {
                                            lab = room | ( nd << 16 );
                                            geoBuckets[ nd % 8 ].push_back( Grid::Pack( g.BrickIndex( x + dx, y + dy, z + dz ), l ) );
                                            pending++;
                                        }
                                    }
                        }
                        d++;
                    }
                    return maxD;
                };
                uint32_t next = rooms;
                std::vector<uint32_t> queue;
                for ( uint32_t room = 1; room <= rooms; room++ )
                {
                    const uint32_t n = first[ room + 1 ] - first[ room ];
                    if ( n < 8 ) continue;
                    const float volumeM3 = float( n ) * voxelM3;
                    // Quick reject without walking it: far too much volume for its size to be a
                    // corridor (a winding corridor is at most ~4x longer than its bounding box).
                    {
                        Vec3 lo{ 1e30f, 1e30f, 1e30f }, hi{ -1e30f, -1e30f, -1e30f };
                        for ( uint32_t k = first[ room ]; k < first[ room + 1 ]; k += std::max( 1u, n / 4096 ) )
                        {
                            int x, y, z;
                            g.Unpack( byRoom[ k ], x, y, z );
                            const Vec3 c = g.Center( x, y, z );
                            lo = { std::min( lo.x, c.x ), std::min( lo.y, c.y ), std::min( lo.z, c.z ) };
                            hi = { std::max( hi.x, c.x ), std::max( hi.y, c.y ), std::max( hi.z, c.z ) };
                        }
                        const Vec3 d = hi - lo;
                        const float diagonalM = std::sqrt( Dot( d, d ) ) * kMetresPerUnit + vm;
                        if ( volumeM3 / ( 4.0f * diagonalM ) > set.tubeMaxCrossM2 || 4.0f * diagonalM < set.tubeMinLengthM ) continue;
                    }
                    uint32_t far1, far2;
                    geodesic( room, byRoom[ first[ room ] ], far1 );
                    const uint32_t lengthThirds = geodesic( room, far1, far2 );
                    const float lengthM = float( lengthThirds ) / 3.0f * vm;
                    const float crossM2 = volumeM3 / std::max( 0.01f, lengthM );
                    const float slender = std::pow( lengthM, 1.5f ) / std::sqrt( std::max( 0.01f, volumeM3 ) );
                    const bool tube = lengthM >= set.tubeMinLengthM && crossM2 <= set.tubeMaxCrossM2 && slender >= set.tubeRatio;
                    if ( !tube )
                    {
                        for ( uint32_t k = first[ room ]; k < first[ room + 1 ]; k++ ) labelOf( byRoom[ k ] ) &= 0xFFFFu;
                        continue;
                    }
                    // Stretches of segmentM along the corridor from one end; each connected piece
                    // of a stretch is a room of its own (branches stay apart).
                    const uint32_t stretchThirds = std::max( 6u, uint32_t( set.segmentM / vm * 3.0f ) );
                    auto stretch = [ & ]( uint32_t lab ) { return ( lab >> 16 ) == 0xFFFFu ? 0u : ( lab >> 16 ) / stretchThirds; };
                    for ( uint32_t k = first[ room ]; k < first[ room + 1 ]; k++ )
                    {
                        const uint32_t seed = byRoom[ k ];
                        if ( ( labelOf( seed ) & 0xFFFFu ) != room ) continue;   // already in a piece
                        const uint32_t id = ++next;
                        if ( next >= 65000 ) { error = "too many rooms"; return false; }
                        const uint32_t piece = stretch( labelOf( seed ) );
                        labelOf( seed ) = id | ( labelOf( seed ) & 0xFFFF0000u );
                        queue.clear();
                        queue.push_back( seed );
                        for ( size_t q = 0; q < queue.size(); q++ )
                        {
                            int x, y, z;
                            g.Unpack( queue[ q ], x, y, z );
                            for ( const auto& f : kFace )
                            {
                                Brick* b;
                                const int l = at( x + f[ 0 ], y + f[ 1 ], z + f[ 2 ], b );
                                if ( l < 0 ) continue;
                                uint32_t& lab = b->label[ size_t( l ) ];
                                if ( ( lab & 0xFFFFu ) != room || stretch( lab ) != piece ) continue;
                                lab = id | ( lab & 0xFFFF0000u );
                                queue.push_back( Grid::Pack( g.BrickIndex( x + f[ 0 ], y + f[ 1 ], z + f[ 2 ] ), l ) );
                            }
                        }
                    }
                    for ( uint32_t k = first[ room ]; k < first[ room + 1 ]; k++ ) labelOf( byRoom[ k ] ) &= 0xFFFFu;
                    if ( cancelled() ) { error = "cancelled"; return false; }
                }
                // Compact ids again (split rooms left their old id unused).
                std::vector<uint32_t> remap( size_t( next ) + 1, 0 );
                rooms = 0;
                for ( uint32_t id : air )
                {
                    uint32_t& lab = labelOf( id );
                    if ( remap[ lab ] == 0 ) remap[ lab ] = ++rooms;
                    lab = remap[ lab ];
                }
            }
            // Then, on the room graph (round 12, C1: each room's cubes and boundary faces, and the
            // faces it shares with each neighbour, counted once; the passes below used to rescan
            // every cube, up to 7 times, a third of the bake):
            //  - pieces too small to be rooms (left by the cuts) join the neighbour they touch most
            //    (indoors to indoors, open air to open air, if they can);
            //  - rooms joined by an opening that is a large part of the smaller one's whole boundary
            //    are one space, not two (a doorway is a few percent of a room's boundary, a corridor's
            //    joint under a tenth of a stretch's): above all outdoors;
            //  - open-air rooms one above the other across a broad horizontal contact are one: the
            //    outdoor layers (round 12, A7; gm_construct had 450 portals between two).
            // Never indoor air with open air (A2).
            {
                struct Link { uint64_t faces = 0, above = 0, door = 0; };   // faces shared; of them, those where the neighbour is above, and those in a door's leaf
                struct Node
                {
                    uint64_t voxels = 0, indoorVoxels = 0, boundary = 0, top = 0, bottom = 0;
                    uint16_t peak = 0;                        // its widest clearance (thirds of a cube)
                    std::unordered_map<uint32_t, Link> links;
                };
                std::vector<Node> nodes( size_t( rooms ) + 1 );
                // Cubes in a door's shut leaf (grown half a cube): an opening with a door in it is a
                // doorway, however wide (an elevator's door across its whole side, round 12).
                std::unordered_set<uint32_t> doorCubes;
                const std::vector<int> leafAxes = DoorLeafAxes( in.doors );
                for ( size_t di = 0; di < in.doors.size(); di++ )
                {
                    const Door& door = in.doors[ di ];
                    if ( leafAxes[ di ] < 0 ) continue;
                    const Vec3 lo = door.mins - Vec3{ 0.5f * v, 0.5f * v, 0.5f * v }, hi = door.maxs + Vec3{ 0.5f * v, 0.5f * v, 0.5f * v };
                    const int x0 = std::max( 0, int( std::floor( ( lo.x - g.origin.x ) / v ) ) ), x1 = std::min( g.nx - 1, int( std::floor( ( hi.x - g.origin.x ) / v ) ) );
                    const int y0 = std::max( 0, int( std::floor( ( lo.y - g.origin.y ) / v ) ) ), y1 = std::min( g.ny - 1, int( std::floor( ( hi.y - g.origin.y ) / v ) ) );
                    const int z0 = std::max( 0, int( std::floor( ( lo.z - g.origin.z ) / v ) ) ), z1 = std::min( g.nz - 1, int( std::floor( ( hi.z - g.origin.z ) / v ) ) );
                    if ( int64_t( x1 - x0 + 1 ) * ( y1 - y0 + 1 ) * ( z1 - z0 + 1 ) > 200000 ) continue;
                    for ( int z = z0; z <= z1; z++ )
                        for ( int y = y0; y <= y1; y++ )
                            for ( int x = x0; x <= x1; x++ )
                            {
                                Brick* b;
                                const int l = at( x, y, z, b );
                                if ( l >= 0 ) doorCubes.insert( Grid::Pack( g.BrickIndex( x, y, z ), l ) );
                            }
                }
                for ( uint32_t id : air )
                {
                    const uint32_t room = labelOf( id );
                    Node& n = nodes[ room ];
                    n.voxels++;
                    if ( indoorOf( id ) ) n.indoorVoxels++;
                    n.peak = std::max( n.peak, distOf( id ) );
                    int x, y, z;
                    g.Unpack( id, x, y, z );
                    for ( int f = 0; f < 6; f++ )
                    {
                        Brick* b;
                        const int l = at( x + kFace[ f ][ 0 ], y + kFace[ f ][ 1 ], z + kFace[ f ][ 2 ], b );
                        const uint32_t other = l >= 0 ? b->label[ size_t( l ) ] : 0;
                        if ( other == room ) continue;
                        n.boundary++;
                        if ( f == 4 ) n.top++;
                        else if ( f == 5 ) n.bottom++;
                        if ( other )
                        {
                            Link& k = n.links[ other ];
                            k.faces++;
                            if ( f == 4 ) k.above++;
                            if ( !doorCubes.empty() && ( doorCubes.count( id ) || doorCubes.count( Grid::Pack( g.BrickIndex( x + kFace[ f ][ 0 ], y + kFace[ f ][ 1 ], z + kFace[ f ][ 2 ] ), l ) ) ) ) k.door++;
                        }
                    }
                }
                UnionFind joined( nodes.size() );
                auto indoor = [ & ]( uint32_t r ) { return nodes[ r ].indoorVoxels * 2 > nodes[ r ].voxels; };
                // b into a (both roots); their sums as if counted again.
                auto merge = [ & ]( uint32_t a, uint32_t b )
                {
                    if ( nodes[ b ].links.size() > nodes[ a ].links.size() ) std::swap( a, b );
                    Node& A = nodes[ a ];
                    Node& B = nodes[ b ];
                    const Link ab = A.links.count( b ) ? A.links[ b ] : Link{};
                    const Link ba = B.links.count( a ) ? B.links[ a ] : Link{};
                    A.voxels += B.voxels;
                    A.indoorVoxels += B.indoorVoxels;
                    A.peak = std::max( A.peak, B.peak );
                    A.boundary = A.boundary + B.boundary - 2 * ab.faces;
                    A.top = A.top + B.top - ab.above - ba.above;
                    A.bottom = A.bottom + B.bottom - ab.above - ba.above;
                    A.links.erase( b );
                    for ( const auto& [ c, k ] : B.links )
                    {
                        if ( c == a ) continue;
                        Link& mine = A.links[ c ];
                        mine.faces += k.faces;
                        mine.above += k.above;
                        mine.door += k.door;
                        Node& C = nodes[ c ];
                        const auto it = C.links.find( b );
                        if ( it == C.links.end() ) continue;
                        const Link moved = it->second;
                        C.links.erase( it );
                        Link& theirs = C.links[ a ];
                        theirs.faces += moved.faces;
                        theirs.above += moved.above;
                        theirs.door += moved.door;
                    }
                    B = Node{};
                    joined.parent[ b ] = a;
                };
                auto apply = [ & ]( const std::vector<std::pair<uint32_t, uint32_t>>& pairs ) -> uint32_t
                {
                    uint32_t n = 0;
                    for ( const auto& [ x, y ] : pairs )
                    {
                        const uint32_t a = joined.Find( x ), b = joined.Find( y );
                        if ( a != b && indoor( a ) == indoor( b ) ) { merge( a, b ); n++; }
                    }
                    return n;
                };
                std::vector<std::pair<uint32_t, uint32_t>> pairs;
                const uint16_t thinThirds = uint16_t( std::min( 65535.0f, set.corridorMaxHalfWidthM / vm * 3.0f ) );
                // Small pieces: into the bigger side only, so two small pieces don't swap.
                const uint64_t smallVoxels = uint64_t( std::ceil( set.finalMinRegionM3 / voxelM3 ) );
                for ( int pass = 0; pass < 3; pass++ )
                {
                    pairs.clear();
                    for ( uint32_t r = 1; r <= rooms; r++ )
                    {
                        if ( joined.parent[ r ] != r || nodes[ r ].voxels >= smallVoxels ) continue;
                        // A duct a cube or two wide is small but a way between rooms: kept (round 12, A4).
                        if ( nodes[ r ].links.size() >= 2 && nodes[ r ].voxels >= 8 && nodes[ r ].peak <= thinThirds && double( nodes[ r ].boundary ) >= 3.5 * double( nodes[ r ].voxels ) ) continue;
                        uint32_t best = 0;
                        uint64_t bestFaces = 0;
                        bool bestSame = false;
                        for ( const auto& [ o, k ] : nodes[ r ].links )
                        {
                            if ( nodes[ o ].voxels < nodes[ r ].voxels ) continue;
                            const bool same = indoor( o ) == indoor( r );
                            if ( best == 0 || ( same && !bestSame ) || ( same == bestSame && ( k.faces > bestFaces || ( k.faces == bestFaces && o < best ) ) ) )
                            {
                                best = o;
                                bestFaces = k.faces;
                                bestSame = same;
                            }
                        }
                        if ( best ) pairs.push_back( { r, best } );
                    }
                    if ( pairs.empty() ) break;
                    uint32_t n = 0;
                    for ( const auto& [ x, y ] : pairs )
                    {
                        const uint32_t a = joined.Find( x ), b = joined.Find( y );
                        if ( a != b ) { merge( b, a ); n++; }   // a tiny piece may join across indoor / open
                    }
                    if ( !n ) break;
                }
                // Indoors, a room open to the rooms round it over more than enclosedMax of its boundary
                // is no room of its own but a bay of the one it is most open to (round 12, A3: the
                // two-sided test above keeps a shop open across its front from the mall's hall; this
                // joins the bays between a hall's pillars it would leave). Not corridor cells.
                if ( set.enclosedMax > 0.0f )
                    for ( int pass = 0; pass < 4; pass++ )
                    {
                        pairs.clear();
                        for ( uint32_t r = 1; r <= rooms; r++ )
                        {
                            if ( joined.parent[ r ] != r || !indoor( r ) || nodes[ r ].peak <= thinThirds ) continue;
                            uint64_t open = 0, bestFaces = 0;
                            uint32_t best = 0;
                            for ( const auto& [ o, k ] : nodes[ r ].links )
                            {
                                open += k.faces;
                                if ( !indoor( o ) || nodes[ o ].peak <= thinThirds || k.door ) continue;
                                if ( k.faces > bestFaces || ( k.faces == bestFaces && o < best ) ) { bestFaces = k.faces; best = o; }
                            }
                            if ( best && double( open ) >= double( set.enclosedMax ) * double( nodes[ r ].boundary ) ) pairs.push_back( { r, best } );
                        }
                        const uint32_t n = apply( pairs );
                        stats.openMerges += n;
                        if ( !n ) break;
                    }
                // Wide openings.
                if ( set.mergeOpenRatio > 0.0f )
                    for ( int pass = 0; pass < 4; pass++ )
                    {
                        pairs.clear();
                        for ( uint32_t r = 1; r <= rooms; r++ )
                        {
                            if ( joined.parent[ r ] != r ) continue;
                            for ( const auto& [ o, k ] : nodes[ r ].links )
                                if ( o > r && !k.door && double( k.faces ) >= double( set.mergeOpenRatio ) * double( std::min( nodes[ r ].boundary, nodes[ o ].boundary ) ) )
                                    pairs.push_back( { r, o } );
                        }
                        std::sort( pairs.begin(), pairs.end() );
                        const uint32_t n = apply( pairs );
                        stats.openMerges += n;
                        if ( !n ) break;
                    }
                // Open-air layers.
                if ( set.stackRatio > 0.0f )
                    for ( int pass = 0; pass < 3; pass++ )
                    {
                        pairs.clear();
                        for ( uint32_t r = 1; r <= rooms; r++ )
                        {
                            if ( joined.parent[ r ] != r || indoor( r ) ) continue;
                            for ( const auto& [ o, k ] : nodes[ r ].links )   // o above r
                                if ( k.above > 0 && !k.door && !indoor( o ) && double( k.above ) >= double( set.stackRatio ) * double( std::min( nodes[ r ].top, nodes[ o ].bottom ) ) )
                                    pairs.push_back( { r, o } );
                        }
                        std::sort( pairs.begin(), pairs.end() );
                        const uint32_t n = apply( pairs );
                        stats.openMerges += n;
                        if ( !n ) break;
                    }
                std::vector<uint32_t> remap( size_t( rooms ) + 1, 0 );
                uint32_t next = 0;
                for ( uint32_t id : air )
                {
                    uint32_t& lab = labelOf( id );
                    const uint32_t root = joined.Find( lab );
                    if ( remap[ root ] == 0 ) remap[ root ] = ++next;
                    lab = remap[ root ];
                }
                rooms = next;
            }
            if ( cancelled() ) { error = "cancelled"; return false; }
            // 5a. The map's own areaportals (round 12, A3). Each one's outline becomes a wall one
            // cube thick for a moment, and the air is cut into the parts they leave (the map's
            // areas: an areaportal seals one from the next, which is what the compiler checks). An
            // areaportal with a different part on each side really parts two air regions: every
            // room across it is cut there, and the slivers a cut leaves join the room beside them
            // on their side. The portal step then makes the doorway the outline's exact size.
            std::unordered_map<uint32_t, int> barrierOf;   // barrier cube -> areaportal
            std::vector<uint8_t> parting( in.areaPortals.size(), 0 );
            if ( !in.areaPortals.empty() )
            {
                for ( size_t k = 0; k < in.areaPortals.size(); k++ )
                {
                    const geo::AreaPortal& ap = in.areaPortals[ k ];
                    if ( ap.polygon.size() < 3 ) continue;
                    const Vec3 n = ap.normal;
                    const float d = Dot( n, ap.polygon[ 0 ] );
                    const Vec3 helper = std::fabs( n.z ) < 0.9f ? Vec3{ 0, 0, 1 } : Vec3{ 1, 0, 0 };
                    Vec3 u{ helper.y * n.z - helper.z * n.y, helper.z * n.x - helper.x * n.z, helper.x * n.y - helper.y * n.x };
                    u = u * ( 1.0f / std::max( 1e-6f, std::sqrt( Dot( u, u ) ) ) );
                    const Vec3 w{ n.y * u.z - n.z * u.y, n.z * u.x - n.x * u.z, n.x * u.y - n.y * u.x };
                    std::vector<std::pair<float, float>> poly;
                    Vec3 lo{ 1e30f, 1e30f, 1e30f }, hi{ -1e30f, -1e30f, -1e30f };
                    for ( const Vec3& q : ap.polygon )
                    {
                        poly.push_back( { Dot( q, u ), Dot( q, w ) } );
                        lo = { std::min( lo.x, q.x ), std::min( lo.y, q.y ), std::min( lo.z, q.z ) };
                        hi = { std::max( hi.x, q.x ), std::max( hi.y, q.y ), std::max( hi.z, q.z ) };
                    }
                    double area2 = 0.0;
                    for ( size_t i = 0; i < poly.size(); i++ )
                    {
                        const auto& a2 = poly[ i ];
                        const auto& b2 = poly[ ( i + 1 ) % poly.size() ];
                        area2 += double( a2.first ) * b2.second - double( b2.first ) * a2.second;
                    }
                    const float orient = area2 >= 0.0 ? 1.0f : -1.0f;
                    const float margin = 0.5f * v;
                    auto inside = [ & ]( float pu, float pw )
                    {
                        for ( size_t i = 0; i < poly.size(); i++ )
                        {
                            const auto& a2 = poly[ i ];
                            const auto& b2 = poly[ ( i + 1 ) % poly.size() ];
                            const float ex = b2.first - a2.first, ey = b2.second - a2.second;
                            const float len = std::sqrt( ex * ex + ey * ey );
                            if ( len < 1e-4f ) continue;
                            if ( orient * ( ex * ( pw - a2.second ) - ey * ( pu - a2.first ) ) / len < -margin ) return false;
                        }
                        return true;
                    };
                    const int x0 = std::max( 0, int( std::floor( ( lo.x - g.origin.x ) / v ) ) - 1 ), x1 = std::min( g.nx - 1, int( std::floor( ( hi.x - g.origin.x ) / v ) ) + 1 );
                    const int y0 = std::max( 0, int( std::floor( ( lo.y - g.origin.y ) / v ) ) - 1 ), y1 = std::min( g.ny - 1, int( std::floor( ( hi.y - g.origin.y ) / v ) ) + 1 );
                    const int z0 = std::max( 0, int( std::floor( ( lo.z - g.origin.z ) / v ) ) - 1 ), z1 = std::min( g.nz - 1, int( std::floor( ( hi.z - g.origin.z ) / v ) ) + 1 );
                    if ( int64_t( x1 - x0 + 1 ) * ( y1 - y0 + 1 ) * ( z1 - z0 + 1 ) > 4000000 ) continue;   // a map-sized one: no doorway
                    for ( int z = z0; z <= z1; z++ )
                        for ( int y = y0; y <= y1; y++ )
                            for ( int x = x0; x <= x1; x++ )
                            {
                                Brick* b;
                                const int l = at( x, y, z, b );
                                if ( l < 0 ) continue;
                                const Vec3 c = g.Center( x, y, z );
                                const float sd = Dot( n, c ) - d;
                                if ( sd < -0.5f * v || sd >= 0.5f * v || !inside( Dot( c, u ), Dot( c, w ) ) ) continue;
                                const uint32_t id = Grid::Pack( g.BrickIndex( x, y, z ), l );
                                if ( barrierOf.count( id ) ) continue;
                                barrierOf[ id ] = int( k );
                                b->flags[ size_t( l ) ] |= kFlagBarrier;
                            }
                }
                // The parts the outlines leave (in the label's bits 16-28 for now).
                constexpr uint32_t kPartShift = 16, kPartMask = 0x1FFFu << kPartShift;
                uint32_t parts = 0;
                bool tooMany = false;
                std::vector<uint32_t> queue;
                for ( uint32_t seed : air )
                {
                    if ( ( labelOf( seed ) & kPartMask ) || ( g.BrickOf( seed ).flags[ seed % kBrickVoxels ] & kFlagBarrier ) ) continue;
                    if ( ++parts >= 0x1FFFu ) { tooMany = true; break; }
                    labelOf( seed ) |= parts << kPartShift;
                    queue.clear();
                    queue.push_back( seed );
                    for ( size_t q = 0; q < queue.size(); q++ )
                    {
                        int x, y, z;
                        g.Unpack( queue[ q ], x, y, z );
                        for ( const auto& f : kFace )
                        {
                            Brick* b;
                            const int l = at( x + f[ 0 ], y + f[ 1 ], z + f[ 2 ], b );
                            if ( l < 0 || ( b->label[ size_t( l ) ] & kPartMask ) || ( b->flags[ size_t( l ) ] & kFlagBarrier ) ) continue;
                            b->label[ size_t( l ) ] |= parts << kPartShift;
                            queue.push_back( Grid::Pack( g.BrickIndex( x + f[ 0 ], y + f[ 1 ], z + f[ 2 ] ), l ) );
                        }
                    }
                }
                auto partOf = [ & ]( uint32_t lab ) { return ( lab & kPartMask ) >> kPartShift; };
                if ( !tooMany )
                {
                    // Which part lies on each side of each areaportal (a vote of the cubes beside its
                    // outline, along the axis its plane faces most).
                    std::vector<std::unordered_map<uint32_t, uint32_t>> front( in.areaPortals.size() ), behind( in.areaPortals.size() );
                    for ( const auto& [ id, k ] : barrierOf )
                    {
                        const Vec3 n = in.areaPortals[ size_t( k ) ].normal;
                        const int axis = std::fabs( n.x ) >= std::fabs( n.y ) && std::fabs( n.x ) >= std::fabs( n.z ) ? 0 : ( std::fabs( n.y ) >= std::fabs( n.z ) ? 1 : 2 );
                        const float comp = axis == 0 ? n.x : ( axis == 1 ? n.y : n.z );
                        const int face = axis * 2 + ( comp >= 0.0f ? 0 : 1 );   // the face towards the normal
                        int x, y, z;
                        g.Unpack( id, x, y, z );
                        for ( int sideK = 0; sideK < 2; sideK++ )
                        {
                            const int f = sideK == 0 ? face : ( face ^ 1 );
                            Brick* b;
                            const int l = at( x + kFace[ f ][ 0 ], y + kFace[ f ][ 1 ], z + kFace[ f ][ 2 ], b );
                            if ( l < 0 || ( b->flags[ size_t( l ) ] & kFlagBarrier ) ) continue;
                            const uint32_t pt = partOf( b->label[ size_t( l ) ] );
                            if ( pt ) ( sideK == 0 ? front : behind )[ size_t( k ) ][ pt ]++;
                        }
                    }
                    auto top = []( const std::unordered_map<uint32_t, uint32_t>& votes )
                    {
                        uint32_t best = 0, n = 0;
                        for ( const auto& [ pt, c ] : votes ) if ( c > n || ( c == n && pt < best ) ) { best = pt; n = c; }
                        return best;
                    };
                    std::vector<uint32_t> frontPart( in.areaPortals.size(), 0 );
                    for ( size_t k = 0; k < in.areaPortals.size(); k++ )
                    {
                        const uint32_t a = top( front[ k ] ), b = top( behind[ k ] );
                        frontPart[ k ] = a;
                        parting[ k ] = a && b && a != b ? 1 : 0;
                    }
                    // Outline cubes join the part in front (where the normal points), or, for one
                    // that parts nothing, the part around it.
                    for ( const auto& [ id, k ] : barrierOf )
                    {
                        uint32_t pt = parting[ size_t( k ) ] ? frontPart[ size_t( k ) ] : 0;
                        if ( !pt )
                        {
                            int x, y, z;
                            g.Unpack( id, x, y, z );
                            for ( const auto& f : kFace )
                            {
                                Brick* b;
                                const int l = at( x + f[ 0 ], y + f[ 1 ], z + f[ 2 ], b );
                                if ( l >= 0 && !( b->flags[ size_t( l ) ] & kFlagBarrier ) && partOf( b->label[ size_t( l ) ] ) ) { pt = partOf( b->label[ size_t( l ) ] ); break; }
                            }
                        }
                        uint32_t& lab = labelOf( id );
                        lab = ( lab & ~kPartMask ) | ( pt << kPartShift );
                    }
                    // Rooms cut by part: (room, part) is a room. Unparted outline cubes (part 0) stay
                    // with their room.
                    std::unordered_map<uint64_t, uint32_t> cutRoom;
                    std::vector<uint32_t> partOfPiece( 1, 0 );
                    uint32_t pieces = 0;
                    for ( uint32_t id : air )
                    {
                        uint32_t& lab = labelOf( id );
                        const uint64_t key = ( uint64_t( lab & 0xFFFFu ) << 32 ) | partOf( lab );
                        auto [ it, added ] = cutRoom.try_emplace( key, 0 );
                        if ( added )
                        {
                            it->second = ++pieces;
                            partOfPiece.push_back( partOf( lab ) );
                        }
                        lab = ( lab & kPartMask ) | it->second;
                    }
                    if ( pieces >= 65000 ) { error = "too many rooms"; return false; }
                    // Slivers (under finalMinRegionM3) join the piece on their own side they touch most.
                    std::vector<uint64_t> count( size_t( pieces ) + 1, 0 );
                    for ( uint32_t id : air ) count[ labelOf( id ) & 0xFFFFu ]++;
                    const uint64_t sliver = uint64_t( std::ceil( set.finalMinRegionM3 / voxelM3 ) );
                    std::unordered_map<uint64_t, uint32_t> touch;
                    for ( uint32_t id : air )
                    {
                        const uint32_t pc = labelOf( id ) & 0xFFFFu;
                        if ( count[ pc ] >= sliver ) continue;
                        int x, y, z;
                        g.Unpack( id, x, y, z );
                        for ( const auto& f : kFace )
                        {
                            Brick* b;
                            const int l = at( x + f[ 0 ], y + f[ 1 ], z + f[ 2 ], b );
                            if ( l < 0 ) continue;
                            const uint32_t o = b->label[ size_t( l ) ] & 0xFFFFu;
                            if ( o != pc && ( partOfPiece[ o ] == partOfPiece[ pc ] || partOfPiece[ pc ] == 0 ) && count[ o ] >= sliver ) touch[ ( uint64_t( pc ) << 32 ) | o ]++;
                        }
                    }
                    std::vector<uint32_t> into( size_t( pieces ) + 1, 0 ), most( size_t( pieces ) + 1, 0 );
                    for ( const auto& [ key, c ] : touch )
                    {
                        const uint32_t pc = uint32_t( key >> 32 ), o = uint32_t( key & 0xFFFFFFFFu );
                        if ( c > most[ pc ] || ( c == most[ pc ] && o < into[ pc ] ) ) { most[ pc ] = c; into[ pc ] = o; }
                    }
                    std::vector<uint32_t> remap( size_t( pieces ) + 1, 0 );
                    uint32_t next = 0;
                    for ( uint32_t id : air )
                    {
                        uint32_t& lab = labelOf( id );
                        uint32_t pc = lab & 0xFFFFu;
                        if ( into[ pc ] ) pc = into[ pc ];
                        if ( remap[ pc ] == 0 ) remap[ pc ] = ++next;
                        lab = remap[ pc ];
                    }
                    rooms = next;
                }
                for ( uint32_t id : air ) labelOf( id ) &= 0xFFFFu;
            }
            // 5b. Shut doors split rooms (round 12, stage A: door_split.h); after every merge, so
            // nothing joins the pieces again.
            {
                DoorSplitGrid view{ v, g.origin, g.nx, g.ny, g.nz,
                    [ & ]( int x, int y, int z ) -> uint32_t* { Brick* b; const int l = at( x, y, z, b ); return l < 0 ? nullptr : &b->label[ size_t( l ) ]; },
                    [ & ]( const std::function<void( uint32_t& )>& visit ) { for ( uint32_t id : air ) visit( labelOf( id ) ); } };
                DoorSplitSettings split;
                split.minRegionM3 = set.finalMinRegionM3;
                const DoorSplitResult cut = SplitRoomsAtDoors( view, in.doors, split, rooms, out.doorCuts, in.cancel );
                rooms = cut.rooms;
                stats.doorCuts = cut.cuts;
                stats.doorCutSeconds = cut.seconds;
                if ( cancelled() ) { error = "cancelled"; return false; }
            }
            stats.phaseSeconds[ 4 ] = Since( t0 );

            //
            // 6. Portals: connected patches of faces between two rooms.
            //
            t0 = std::chrono::steady_clock::now();
            progress( "portals", 0.75f );
            struct Face { uint32_t a, b; int x, y, z; uint8_t axis; uint16_t dist; int ap; bool gap = false; };   // ap: the areaportal it lies on, or -1; gap: through a cube that closed a doorway
            std::vector<Face> faces;
            auto apOf = [ & ]( uint32_t id ) -> int
            {
                if ( barrierOf.empty() ) return -1;
                const auto it = barrierOf.find( id );
                return it != barrierOf.end() && parting[ size_t( it->second ) ] ? it->second : -1;
            };
            for ( uint32_t id : air )
            {
                const uint32_t ra = labelOf( id );
                int x, y, z;
                g.Unpack( id, x, y, z );
                for ( int axis = 0; axis < 3; axis++ )
                {
                    const int dx = axis == 0, dy = axis == 1, dz = axis == 2;
                    Brick* b;
                    const int l = at( x + dx, y + dy, z + dz, b );
                    if ( l < 0 ) continue;
                    const uint32_t rb = b->label[ size_t( l ) ];
                    if ( rb == ra ) continue;
                    int ap = apOf( id );
                    if ( ap < 0 ) ap = apOf( Grid::Pack( g.BrickIndex( x + dx, y + dy, z + dz ), l ) );
                    faces.push_back( { ra, rb, x, y, z, uint8_t( axis ), std::max( distOf( id ), b->dist[ size_t( l ) ] ), ap } );
                }
            }
            // Doorways the cubes closed between two rooms the flood reached both (beta9): the way
            // between them was silent, or led the long way round (at Fast, toska's 48-unit doorways).
            {
                std::unordered_set<uint64_t> seen;
                for ( const ClosedGap& c : closedGaps )
                {
                    const int dx = c.axis == 0, dy = c.axis == 1, dz = c.axis == 2;
                    Brick *ba, *bb;
                    const int la = at( c.x - dx, c.y - dy, c.z - dz, ba ), lb = at( c.x + dx, c.y + dy, c.z + dz, bb );
                    if ( la < 0 || lb < 0 ) continue;
                    const uint32_t ra = ba->label[ size_t( la ) ], rb = bb->label[ size_t( lb ) ];
                    if ( ra == rb || !seen.insert( ( uint64_t( c.axis ) << 60 ) | ( uint64_t( c.x ) << 40 ) | ( uint64_t( c.y ) << 20 ) | uint64_t( c.z ) ).second ) continue;
                    faces.push_back( { ra, rb, c.x, c.y, c.z, uint8_t( c.axis ), 3, -1, true } );
                }
            }
            std::sort( faces.begin(), faces.end(), []( const Face& p, const Face& q )
            {
                const uint32_t pa = std::min( p.a, p.b ), pb = std::max( p.a, p.b ), qa = std::min( q.a, q.b ), qb = std::max( q.a, q.b );
                return pa < qa || ( pa == qa && pb < qb );
            } );
            out.regions.assign( rooms, Region{} );
            out.portals.clear();
            for ( size_t i = 0; i < faces.size(); )
            {
                const uint32_t pa = std::min( faces[ i ].a, faces[ i ].b ), pb = std::max( faces[ i ].a, faces[ i ].b );
                size_t j = i;
                while ( j < faces.size() && std::min( faces[ j ].a, faces[ j ].b ) == pa && std::max( faces[ j ].a, faces[ j ].b ) == pb ) j++;
                // Connected patches among this pair's faces.
                const size_t n = j - i;
                UnionFind patch( n );
                std::unordered_map<uint64_t, uint32_t> cell;
                cell.reserve( n * 2 );
                auto key = [ & ]( int x, int y, int z ) { return ( uint64_t( uint32_t( x ) ) << 42 ) | ( uint64_t( uint32_t( y ) ) << 21 ) | uint64_t( uint32_t( z ) ); };
                for ( size_t k = 0; k < n; k++ ) cell[ key( faces[ i + k ].x, faces[ i + k ].y, faces[ i + k ].z ) ] = uint32_t( k );
                for ( size_t k = 0; k < n; k++ )
                {
                    const Face& f = faces[ i + k ];
                    for ( int dz = -1; dz <= 1; dz++ )
                        for ( int dy = -1; dy <= 1; dy++ )
                            for ( int dx = -1; dx <= 1; dx++ )
                            {
                                auto it = cell.find( key( f.x + dx, f.y + dy, f.z + dz ) );
                                if ( it == cell.end() ) continue;
                                const uint32_t ra = patch.Find( uint32_t( k ) ), rb = patch.Find( it->second );
                                if ( ra != rb ) patch.parent[ rb ] = ra;
                            }
                }
                std::unordered_map<uint32_t, std::vector<uint32_t>> groups;
                for ( size_t k = 0; k < n; k++ ) groups[ patch.Find( uint32_t( k ) ) ].push_back( uint32_t( k ) );
                // Round 12: the patches on one areaportal's outline are one portal (A3); specks of at
                // most speckFaces faces fold into the largest other patch between the same two rooms
                // (A7: gm_construct's outdoor layers had hundreds of one-face portals).
                std::vector<std::vector<uint32_t>> patches;
                std::vector<int> patchPortal;
                std::vector<uint64_t> extraFaces;
                {
                    std::vector<std::vector<uint32_t>> raw;
                    raw.reserve( groups.size() );
                    for ( auto& [ root, members ] : groups )
                    {
                        (void)root;
                        // A closed cube at the edge of an opening that is there anyway adds nothing.
                        const size_t real = size_t( std::count_if( members.begin(), members.end(), [ & ]( uint32_t k ) { return !faces[ i + k ].gap; } ) );
                        if ( real > 0 && real < members.size() ) members.erase( std::remove_if( members.begin(), members.end(), [ & ]( uint32_t k ) { return faces[ i + k ].gap; } ), members.end() );
                        if ( real == 0 ) stats.gapDoorways++;
                        raw.push_back( std::move( members ) );
                    }
                    std::sort( raw.begin(), raw.end(), []( const std::vector<uint32_t>& x, const std::vector<uint32_t>& y ) { return x.size() > y.size() || ( x.size() == y.size() && x.front() < y.front() ); } );
                    for ( std::vector<uint32_t>& m : raw )
                    {
                        std::unordered_map<int, uint32_t> votes;
                        for ( uint32_t k : m ) if ( faces[ i + k ].ap >= 0 ) votes[ faces[ i + k ].ap ]++;
                        int ap = -1;
                        uint32_t most = 0;
                        for ( const auto& [ a, c ] : votes ) if ( c > most || ( c == most && a < ap ) ) { most = c; ap = a; }
                        if ( size_t( most ) * 2 < m.size() ) ap = -1;
                        patches.push_back( std::move( m ) );
                        patchPortal.push_back( ap );
                        extraFaces.push_back( 0 );
                    }
                    if ( set.speckFaces > 0 && patches.size() > 1 )
                    {
                        // Not a hole in a wall, however few its faces (beta9): a doorway is two faces at
                        // 32-unit cubes, a vent one, and they were lost to the same rooms' other opening.
                        // A hole has something solid close by on all four sides in its plane.
                        auto speck = [ & ]( const std::vector<uint32_t>& m )
                        {
                            if ( m.size() > size_t( set.speckFaces ) ) return false;
                            const int axis = faces[ i + m[ 0 ] ].axis;
                            Vec3 c;
                            for ( uint32_t k : m )
                            {
                                const Face& f = faces[ i + k ];
                                if ( f.axis != axis ) return true;   // round a corner of the air: no hole
                                c = c + g.Center( f.x, f.y, f.z );
                            }
                            c = c * ( 1.0f / float( m.size() ) );
                            // In the plane of the face, or half a cube either side (the wall may be there).
                            const Vec3 n{ float( axis == 0 ), float( axis == 1 ), float( axis == 2 ) };
                            for ( float t : { 0.5f, 0.0f, 1.0f } )
                            {
                                const Vec3 o = c + n * ( t * v );
                                if ( in.world->InsideBlockingSolid( o ) ) continue;
                                bool closed = true;
                                for ( int d = 0; d < 6 && closed; d++ )
                                    if ( d / 2 != axis ) closed = in.world->FirstHit( o, o + Vec3{ float( kFace[ d ][ 0 ] ), float( kFace[ d ][ 1 ] ), float( kFace[ d ][ 2 ] ) } * ( 2.5f * v ) ) < 1.0f;
                                if ( closed ) return false;
                            }
                            return true;
                        };
                        size_t into = 0;
                        for ( size_t q = 0; q < patches.size(); q++ )
                            if ( !speck( patches[ q ] ) ) { into = q; break; }
                        for ( size_t q = 0; q < patches.size(); q++ )
                            if ( q != into && speck( patches[ q ] ) ) { extraFaces[ into ] += patches[ q ].size(); patches[ q ].clear(); }
                    }
                }
                for ( size_t pi = 0; pi < patches.size(); pi++ )
                {
                    const std::vector<uint32_t>& members = patches[ pi ];
                    if ( members.empty() ) continue;
                    Portal p;
                    p.a = int( pa ) - 1;
                    p.b = int( pb ) - 1;
                    Vec3 sum, normal;
                    uint16_t maxDist = 0;
                    std::vector<Vec3> points;
                    points.reserve( members.size() );
                    for ( uint32_t k : members )
                    {
                        const Face& f = faces[ i + k ];
                        Vec3 c = g.Center( f.x, f.y, f.z );
                        Vec3 axis{ float( f.axis == 0 ), float( f.axis == 1 ), float( f.axis == 2 ) };
                        c = c + axis * ( v * 0.5f );
                        // Facing from region a to b: the face's voxel is on side f.a.
                        normal = normal + axis * ( f.a == pa ? 1.0f : -1.0f );
                        sum = sum + c;
                        points.push_back( c );
                        maxDist = std::max( maxDist, f.dist );
                    }
                    p.center = sum * ( 1.0f / float( members.size() ) );
                    const float nl = std::sqrt( Dot( normal, normal ) );
                    p.normal = nl > 1e-6f ? normal * ( 1.0f / nl ) : Vec3{ 1, 0, 0 };
                    // Nearly along an axis: along it (a few faces round a corner of the patch tilt the
                    // sum, and the rays that measure the opening then miss its jambs; round 12, A8).
                    for ( int k = 0; k < 3; k++ )
                    {
                        const float c = k == 0 ? p.normal.x : ( k == 1 ? p.normal.y : p.normal.z );
                        if ( std::fabs( c ) >= 0.95f ) { p.normal = { k == 0 ? ( c > 0 ? 1.0f : -1.0f ) : 0.0f, k == 1 ? ( c > 0 ? 1.0f : -1.0f ) : 0.0f, k == 2 ? ( c > 0 ? 1.0f : -1.0f ) : 0.0f }; break; }
                    }
                    // The opening's long side: the main direction of its faces within the plane.
                    Vec3 helper = std::fabs( p.normal.z ) < 0.9f ? Vec3{ 0, 0, 1 } : Vec3{ 1, 0, 0 };
                    Vec3 u{ helper.y * p.normal.z - helper.z * p.normal.y, helper.z * p.normal.x - helper.x * p.normal.z, helper.x * p.normal.y - helper.y * p.normal.x };
                    u = u * ( 1.0f / std::max( 1e-6f, std::sqrt( Dot( u, u ) ) ) );
                    Vec3 w{ p.normal.y * u.z - p.normal.z * u.y, p.normal.z * u.x - p.normal.x * u.z, p.normal.x * u.y - p.normal.y * u.x };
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
                    p.width = umax - umin + v;
                    p.height = vmax - vmin + v;
                    p.axisU = p.width >= p.height ? au : av;
                    p.axisV = p.width >= p.height ? av : au;
                    if ( p.height > p.width ) std::swap( p.width, p.height );
                    p.area = float( members.size() + extraFaces[ pi ] ) * vm * vm;
                    p.saddle = float( maxDist ) / 3.0f * v;
                    // The real opening: from its middle to the jambs, lintel and sill, by rays in
                    // its plane (voxels lose up to a voxel of a doorway's width).
                    {
                        // Measured at the narrowest place within two voxels either side (the
                        // patch can sit just inside a room, behind the doorway itself).
                        const geo::World& world = *in.world;
                        const float reach = std::max( p.width, p.height ) + 4.0f * v;
                        float ow = p.width, oh = p.height, best = 1e30f;
                        const float w0 = p.width, h0 = p.height;
                        const Vec3 u0 = p.axisU, v0 = p.axisV;
                        Vec3 narrowest = p.center;
                        for ( float t = -2.0f * v; t <= 2.0f * v + 0.1f; t += v * 0.5f )
                        {
                            const Vec3 o = p.center + p.normal * t;
                            if ( world.InsideBlockingSolid( o ) ) continue;
                            auto toWall = [ & ]( Vec3 dir ) -> float
                            {
                                const float hit = world.FirstHit( o, o + dir * reach );
                                return hit >= 1.0f ? -1.0f : hit * reach;
                            };
                            const float up = toWall( p.axisU ), un = toWall( p.axisU * -1.0f ), vp = toWall( p.axisV ), vn = toWall( p.axisV * -1.0f );
                            if ( up <= 0.0f || un <= 0.0f || vp <= 0.0f || vn <= 0.0f ) continue;
                            if ( ( up + un ) * ( vp + vn ) < best )
                            {
                                best = ( up + un ) * ( vp + vn );
                                ow = up + un;
                                oh = vp + vn;
                                narrowest = o + p.axisU * ( 0.5f * ( up - un ) ) + p.axisV * ( 0.5f * ( vp - vn ) );
                            }
                        }
                        if ( best < 1e29f && ow >= v * 0.5f && oh >= v * 0.5f )
                        {
                            const float faceArea = p.area;
                            p.width = std::max( ow, oh );
                            p.height = std::min( ow, oh );
                            if ( oh > ow ) std::swap( p.axisU, p.axisV );
                            p.area = std::clamp( ow * oh * kMetresPerUnit * kMetresPerUnit, faceArea, faceArea * 4.0f );
                            // Its centre where it was measured: at the narrowest place, between its
                            // jambs (round 12, A8; it sat up to two cubes inside a room). Not when the
                            // middle of the walls round it is far off the patch (an odd opening).
                            const Vec3 shift = narrowest - p.center;
                            if ( std::fabs( Dot( shift, u0 ) ) <= 0.5f * w0 + v && std::fabs( Dot( shift, v0 ) ) <= 0.5f * h0 + v ) p.center = narrowest;
                        }
                    }
                    if ( patchPortal[ pi ] >= 0 )
                    {
                        // On one of the map's areaportals (round 12, A3). Its outline is the opening
                        // when it is about the patch's size; several doors and windows of one facade
                        // between the same two areas share one outline (the compiler's portal between
                        // the areas: toska's 16 doors of one building), and then each patch keeps its
                        // own measured opening.
                        const geo::AreaPortal& ap = in.areaPortals[ size_t( patchPortal[ pi ] ) ];
                        const float faceArea = float( members.size() + extraFaces[ pi ] ) * vm * vm;
                        Vec3 c;
                        for ( const Vec3& q : ap.polygon ) c = c + q;
                        c = c * ( 1.0f / float( ap.polygon.size() ) );
                        const Vec3 an = Dot( ap.normal, p.normal ) >= 0.0f ? ap.normal : ap.normal * -1.0f;
                        Vec3 longest;
                        float longestLen = 0.0f;
                        for ( size_t q = 0; q < ap.polygon.size(); q++ )
                        {
                            Vec3 e = ap.polygon[ ( q + 1 ) % ap.polygon.size() ] - ap.polygon[ q ];
                            e = e - an * Dot( e, an );
                            const float len = std::sqrt( Dot( e, e ) );
                            if ( len > longestLen ) { longestLen = len; longest = e * ( 1.0f / len ); }
                        }
                        double outline = 0.0;
                        for ( size_t q = 1; q + 1 < ap.polygon.size(); q++ )
                        {
                            const Vec3 e1 = ap.polygon[ q ] - ap.polygon[ 0 ], e2 = ap.polygon[ q + 1 ] - ap.polygon[ 0 ];
                            const Vec3 cr{ e1.y * e2.z - e1.z * e2.y, e1.z * e2.x - e1.x * e2.z, e1.x * e2.y - e1.y * e2.x };
                            outline += 0.5 * std::sqrt( double( Dot( cr, cr ) ) );
                        }
                        const bool tight = outline * double( kMetresPerUnit ) * kMetresPerUnit <= 2.0 * double( faceArea );
                        if ( tight && longestLen > 1e-3f )
                        {
                            const Vec3 au2 = longest;
                            const Vec3 av2{ an.y * au2.z - an.z * au2.y, an.z * au2.x - an.x * au2.z, an.x * au2.y - an.y * au2.x };
                            float u1 = 1e30f, u2 = -1e30f, v1 = 1e30f, v2 = -1e30f;
                            double area2 = 0.0;
                            for ( size_t q = 0; q < ap.polygon.size(); q++ )
                            {
                                const Vec3 a2 = ap.polygon[ q ] - c, b2 = ap.polygon[ ( q + 1 ) % ap.polygon.size() ] - c;
                                u1 = std::min( u1, Dot( a2, au2 ) ); u2 = std::max( u2, Dot( a2, au2 ) );
                                v1 = std::min( v1, Dot( a2, av2 ) ); v2 = std::max( v2, Dot( a2, av2 ) );
                                area2 += double( Dot( a2, au2 ) ) * Dot( b2, av2 ) - double( Dot( b2, au2 ) ) * Dot( a2, av2 );
                            }
                            p.center = c;
                            p.normal = an;
                            p.axisU = u2 - u1 >= v2 - v1 ? au2 : av2;
                            p.axisV = u2 - u1 >= v2 - v1 ? av2 : au2;
                            p.width = std::max( u2 - u1, v2 - v1 );
                            p.height = std::min( u2 - u1, v2 - v1 );
                            p.area = float( std::fabs( area2 ) * 0.5 ) * kMetresPerUnit * kMetresPerUnit;
                        }
                        p.areaportal = tight;
                        // The doors the areaportals here name (their Hammer boxes; of every areaportal
                        // whose outline holds this opening): the doors of the list in this opening.
                        const float halfW = 0.5f * p.width + v, halfH = 0.5f * p.height + v;
                        auto inOpening = [ & ]( Vec3 q ) { const Vec3 d = q - p.center; return std::fabs( Dot( d, p.normal ) ) <= 1.5f * v && std::fabs( Dot( d, p.axisU ) ) <= halfW && std::fabs( Dot( d, p.axisV ) ) <= halfH; };
                        for ( const geo::AreaPortal& other : in.areaPortals )
                        {
                            if ( other.targetBoxes.empty() || other.polygon.size() < 3 || std::fabs( Dot( other.normal, p.center - other.polygon[ 0 ] ) ) > 1.5f * v ) continue;
                            for ( const auto& [ lo, hi ] : other.targetBoxes )
                                for ( const Door& door : in.doors )
                                {
                                    const Vec3 dc = ( door.mins + door.maxs ) * 0.5f, tc = ( lo + hi ) * 0.5f;
                                    auto within = []( Vec3 q, Vec3 a, Vec3 b ) { return q.x >= a.x - 16 && q.y >= a.y - 16 && q.z >= a.z - 16 && q.x <= b.x + 16 && q.y <= b.y + 16 && q.z <= b.z + 16; };
                                    if ( ( !within( dc, lo, hi ) && !within( tc, door.mins, door.maxs ) ) || !inOpening( dc ) ) continue;
                                    if ( std::find( p.areaportalDoors.begin(), p.areaportalDoors.end(), door.entIndex ) == p.areaportalDoors.end() ) p.areaportalDoors.push_back( door.entIndex );
                                }
                        }
                        if ( !p.areaportalDoors.empty() ) p.areaportal = true;
                        stats.areaportals += p.areaportal ? 1 : 0;
                    }
                    const int index = int( out.portals.size() );
                    out.portals.push_back( p );
                    out.regions[ size_t( p.a ) ].portals.push_back( index );
                    out.regions[ size_t( p.b ) ].portals.push_back( index );
                }
                i = j;
            }
            stats.phaseSeconds[ 5 ] = Since( t0 );
            if ( cancelled() ) { error = "cancelled"; return false; }

            //
            // 7. Room acoustics.
            //
            t0 = std::chrono::steady_clock::now();
            progress( "acoustics", 0.85f );
            const size_t materials = in.materials.size();
            std::vector<uint32_t> wallFaces( size_t( rooms ) * ( materials + 1 ), 0 );   // last: unknown material
            std::vector<uint32_t> skyFaces( rooms, 0 );
            std::vector<double> sx( rooms, 0 ), sy( rooms, 0 ), sz( rooms, 0 );
            std::vector<uint32_t> indoorCubes( rooms, 0 );
            // Faces between two rooms, by room (both directions): used to group a hallway's stretches
            // into one acoustic space, and then to tell a space's own joints from its openings.
            std::unordered_map<uint64_t, uint32_t> nbr;
            auto nkey = []( uint32_t a, uint32_t b ) { return ( uint64_t( a ) << 20 ) | uint64_t( b ); };
            for ( Region& r : out.regions ) { r.mins = { 1e30f, 1e30f, 1e30f }; r.maxs = { -1e30f, -1e30f, -1e30f }; }
            for ( uint32_t id : air )
            {
                const uint32_t room = labelOf( id ) - 1;
                int x, y, z;
                g.Unpack( id, x, y, z );
                Region& r = out.regions[ room ];
                const Vec3 c = g.Center( x, y, z );
                r.voxels++;
                if ( indoorOf( id ) ) indoorCubes[ room ]++;
                r.peak = std::max( r.peak, float( distOf( id ) ) / 3.0f * v );
                sx[ room ] += c.x; sy[ room ] += c.y; sz[ room ] += c.z;
                r.mins = { std::min( r.mins.x, c.x - v * 0.5f ), std::min( r.mins.y, c.y - v * 0.5f ), std::min( r.mins.z, c.z - v * 0.5f ) };
                r.maxs = { std::max( r.maxs.x, c.x + v * 0.5f ), std::max( r.maxs.y, c.y + v * 0.5f ), std::max( r.maxs.z, c.z + v * 0.5f ) };
                for ( const auto& f : kFace )
                {
                    const int xx = x + f[ 0 ], yy = y + f[ 1 ], zz = z + f[ 2 ];
                    const uint8_t s = stateAt( xx, yy, zz );
                    if ( s == kAir )
                    {
                        Brick* b;
                        const int l = at( xx, yy, zz, b );
                        if ( l >= 0 && b->label[ size_t( l ) ] != room + 1 ) nbr[ nkey( room, b->label[ size_t( l ) ] - 1 ) ]++;
                    }
                    else if ( s == kSolid )
                    {
                        const uint16_t m = g.Find( xx, yy, zz )->material[ size_t( Local( xx, yy, zz ) ) ];
                        wallFaces[ size_t( room ) * ( materials + 1 ) + ( m < materials ? m : materials ) ]++;
                    }
                    else skyFaces[ room ]++;
                }
            }
            // Per-room totals: air volume, walls, absorbed energy per band, and a length/cross-section
            // for the "thin corridor cell" test.
            std::vector<double> airVol( rooms, 0 ), roomAbsorbed( size_t( rooms ) * 3, 0 );
            std::vector<uint32_t> roomWalls( rooms, 0 );
            std::vector<float> crossM2( rooms, 0 );
            std::vector<uint8_t> roomThin( rooms, 0 );
            const float thinPeak = set.corridorMaxHalfWidthM / kMetresPerUnit;   // units
            for ( uint32_t room = 0; room < rooms; room++ )
            {
                Region& r = out.regions[ room ];
                airVol[ room ] = double( r.voxels ) * voxelM3;
                uint32_t walls = 0;
                for ( size_t m = 0; m <= materials; m++ )
                {
                    const uint32_t c = wallFaces[ size_t( room ) * ( materials + 1 ) + m ];
                    if ( !c ) continue;
                    walls += c;
                    for ( int band = 0; band < 3; band++ )
                        roomAbsorbed[ size_t( room ) * 3 + size_t( band ) ] += double( c ) * ( m < materials ? in.materials[ m ].absorption[ band ] : 0.1 );
                }
                roomWalls[ room ] = walls;
                const Vec3 d = r.maxs - r.mins;
                const float lengthM = std::max( vm, std::max( { d.x, d.y, d.z } ) * kMetresPerUnit );
                crossM2[ room ] = float( airVol[ room ] ) / lengthM;
                roomThin[ room ] = r.peak <= thinPeak ? 1 : 0;
                // Round 12: indoors (A2), and a vent or duct: a tube of small cross-section, a few
                // times longer than wide (A4; for the duct model).
                r.indoor = indoorCubes[ room ] * 2 > r.voxels;
                r.crossSection = crossM2[ room ];
                r.length = lengthM;
                r.duct = crossM2[ room ] <= set.ductMaxCrossM2 && r.peak * kMetresPerUnit <= set.ductMaxPeakM && lengthM >= std::max( 1.5f, 3.0f * std::sqrt( crossM2[ room ] ) );
                stats.ducts += r.duct ? 1 : 0;
                stats.indoorRooms += r.indoor ? 1 : 0;
            }
            // Spaces: thin corridor cells that meet over (nearly) their full cross-section are one
            // acoustic space, so a hallway rings as one room (round 11, A1). A doorway (narrow) or a
            // mouth into a wide room (that room isn't thin) keeps them apart.
            UnionFind spaceUf( rooms );
            for ( const auto& [ key, shared ] : nbr )
            {
                const uint32_t a = uint32_t( key >> 20 ), b = uint32_t( key & 0xFFFFFu );
                if ( a >= b ) continue;
                if ( !roomThin[ a ] || !roomThin[ b ] || out.regions[ a ].indoor != out.regions[ b ].indoor ) continue;
                const float area = float( shared ) * vm * vm;
                if ( area >= 0.6f * std::min( crossM2[ a ], crossM2[ b ] ) )
                {
                    const uint32_t ra = spaceUf.Find( a ), rb = spaceUf.Find( b );
                    if ( ra != rb ) spaceUf.parent[ rb ] = ra;
                }
            }
            std::vector<int> spaceId( rooms, -1 );
            uint32_t spaceCount = 0;
            for ( uint32_t room = 0; room < rooms; room++ )
            {
                const uint32_t root = spaceUf.Find( room );
                if ( spaceId[ root ] < 0 ) spaceId[ root ] = int( spaceCount++ );
                out.regions[ room ].space = spaceId[ root ];
            }
            stats.spaces = spaceCount;
            // Per-room openings: only faces to a room in a DIFFERENT space count (a space's own
            // joints are neither wall nor opening). Then sum walls, openings and sky per space.
            std::vector<uint32_t> roomOpen( rooms, 0 );
            for ( const auto& [ key, shared ] : nbr )
            {
                const uint32_t a = uint32_t( key >> 20 ), b = uint32_t( key & 0xFFFFFu );
                if ( out.regions[ a ].space != out.regions[ b ].space ) roomOpen[ a ] += shared;
            }
            std::vector<double> spAir( spaceCount, 0 ), spAbsorbed( size_t( spaceCount ) * 3, 0 );
            std::vector<uint64_t> spWalls( spaceCount, 0 ), spSky( spaceCount, 0 ), spOpen( spaceCount, 0 );
            for ( uint32_t room = 0; room < rooms; room++ )
            {
                const int sp = out.regions[ room ].space;
                spAir[ size_t( sp ) ] += airVol[ room ];
                spWalls[ size_t( sp ) ] += roomWalls[ room ];
                spSky[ size_t( sp ) ] += skyFaces[ room ];
                spOpen[ size_t( sp ) ] += roomOpen[ room ];
                for ( int band = 0; band < 3; band++ ) spAbsorbed[ size_t( sp ) * 3 + size_t( band ) ] += roomAbsorbed[ size_t( room ) * 3 + size_t( band ) ];
            }
            // Air absorption, intensity per metre (ISO 9613-1 at 20 C and 50 % humidity, roughly
            // 250 Hz, 1 kHz, 4 kHz): 0.0003, 0.0011, 0.0076 (4m in Sabine's formula).
            const float airM[ 3 ] = { 0.0003f, 0.0011f, 0.0076f };
            // Each space's acoustics (Eyring over the whole space), shared by all its cells.
            std::vector<float> spReverb( size_t( spaceCount ) * 3, 0 );
            std::vector<float> spMfp( spaceCount, 0 ), spSkyFrac( spaceCount, 0 );
            std::vector<uint8_t> spOutdoor( spaceCount, 0 );
            for ( uint32_t sp = 0; sp < spaceCount; sp++ )
            {
                const double air0 = std::max( 1e-6, spAir[ sp ] );
                const double volume = air0 + double( spWalls[ sp ] ) * vm * vm * 0.5 * vm;
                const double grow = std::pow( volume / air0, 2.0 / 3.0 );
                const double faceM2 = double( vm ) * vm * grow;
                const double surface = double( spWalls[ sp ] ) * faceM2;
                const double openings = double( spSky[ sp ] + spOpen[ sp ] ) * faceM2;
                const double total = surface + openings;
                const float skyFrac = total > 0.0 ? float( double( spSky[ sp ] ) * faceM2 / total ) : 0.0f;
                spSkyFrac[ sp ] = skyFrac;
                spOutdoor[ sp ] = skyFrac > 0.2f ? 1 : 0;
                spMfp[ sp ] = total > 0.0 ? float( 4.0 * volume / total ) : 0.0f;
                for ( int band = 0; band < 3; band++ )
                {
                    const double alpha = total > 0.0 ? ( spAbsorbed[ size_t( sp ) * 3 + size_t( band ) ] * faceM2 + openings ) / total : 1.0;
                    const double a = std::clamp( alpha, 1e-4, 0.9999 );
                    const double sabins = -total * std::log( 1.0 - a ) + 4.0 * double( airM[ band ] ) * volume;
                    float rt = sabins > 0.0 ? float( std::min( 20.0, 0.161 * volume / sabins ) ) : 0.0f;
                    if ( spOutdoor[ sp ] ) rt *= ( 1.0f - skyFrac ) * ( 1.0f - skyFrac );
                    spReverb[ size_t( sp ) * 3 + size_t( band ) ] = rt;
                }
            }
            // Fill each region: its own size and surfaces, but its space's reverb time.
            for ( uint32_t room = 0; room < rooms; room++ )
            {
                Region& r = out.regions[ room ];
                const int sp = r.space;
                const double n = std::max<uint32_t>( 1, r.voxels );
                r.centroid = { float( sx[ room ] / n ), float( sy[ room ] / n ), float( sz[ room ] / n ) };
                const double airVolume = airVol[ room ];
                r.volume = float( airVolume + double( roomWalls[ room ] ) * vm * vm * 0.5 * vm );
                const float grow = airVolume > 0.0 ? float( std::pow( r.volume / airVolume, 2.0f / 3.0f ) ) : 1.0f;
                const float faceM2 = vm * vm * grow;
                r.surface = float( roomWalls[ room ] ) * faceM2;
                r.openings = float( skyFaces[ room ] + roomOpen[ room ] ) * faceM2;
                for ( int band = 0; band < 3; band++ )
                    r.absorption[ band ] = roomWalls[ room ] ? float( roomAbsorbed[ size_t( room ) * 3 + size_t( band ) ] / roomWalls[ room ] ) : 0.0f;
                r.skyFraction = spSkyFrac[ size_t( sp ) ];
                r.outdoor = spOutdoor[ size_t( sp ) ] != 0;
                r.meanFreePath = spMfp[ size_t( sp ) ];
                for ( int band = 0; band < 3; band++ ) r.reverbTime[ band ] = spReverb[ size_t( sp ) * 3 + size_t( band ) ];
                // Its walls by material, kept in the file: reverb is redone at load when the materials
                // or the reverb maths change, without a re-bake (round 12, B6: SoundMap::RecomputeAcoustics).
                r.wallFaces.clear();
                for ( size_t m = 0; m <= materials; m++ )
                    if ( const uint32_t c = wallFaces[ size_t( room ) * ( materials + 1 ) + m ] ) r.wallFaces.push_back( { uint16_t( m ), c } );
                r.skyFaces = skyFaces[ room ];
                r.openFaces = roomOpen[ room ];
            }
            // The materials those index (the last: unknown, counted as 0.1 above).
            out.materials.assign( materials + 1, BakedMaterial{} );
            for ( size_t m = 0; m < materials; m++ )
            {
                out.materials[ m ].name = in.materials[ m ].name;
                for ( int band = 0; band < 3; band++ ) out.materials[ m ].absorption[ band ] = in.materials[ m ].absorption[ band ];
            }
            stats.phaseSeconds[ 6 ] = Since( t0 );

            // The map file's grid: region per air voxel. (The distances and flags are done with: their
            // memory pays for it.)
            for ( auto& b : g.bricks ) { b->dist.reset(); b->flags.reset(); }
            out.Allocate( v, g.origin, g.nx, g.ny, g.nz );
            for ( uint32_t id : air )
            {
                int x, y, z;
                g.Unpack( id, x, y, z );
                out.SetVoxelRegion( x, y, z, uint16_t( labelOf( id ) ) );
            }
            // 7b. Reverb times measured with rays through the map, per space (room_rays.h); the
            // Eyring times above stay where a space can't be measured.
            if ( in.reverbRays > 0 && ( !passOptions || passOptions->rays ) )
            {
                t0 = std::chrono::steady_clock::now();
                progress( "rays", 0.9f );   // one word: the baker status line is space-separated
                RoomRaySettings rs;
                rs.rays = in.reverbRays;
                if ( !MeasureRoomReverb( *in.world, in.materials, out, rs, nullptr, nullptr, in.cancel ) ) { error = "cancelled"; return false; }
                stats.phaseSeconds[ 6 ] += Since( t0 );
            }
            uint64_t solids = 0;
            for ( const auto& b : g.bricks )
                for ( uint8_t s : b->state ) solids += s == kSolid ? 1 : 0;
            stats.solidVoxels = solids;
            stats.peakBytes = uint64_t( g.bricks.size() ) * sizeof( Brick ) + g.airBricks * kBrickVoxels * ( sizeof( uint16_t ) * 2 + sizeof( uint32_t ) )
                              + air.size() * sizeof( uint32_t ) * 2 + faces.size() * sizeof( Face );
            out.stats = stats;

            //
            // 8. Doors in portals (the same linking runs again when a saved bake loads, with the
            // doors as they are then: SoundMap::LinkDoors).
            //
            t0 = std::chrono::steady_clock::now();
            progress( "doors", 0.95f );
            out.doors = in.doors;
            if ( !passOptions || passOptions->doors ) out.stats.doorways = AddDoorways( out, *in.world );
            out.stats.phaseSeconds[ 7 ] = Since( t0 );
            out.stats.seconds = Since( start );
            progress( "done", 1.0f );
            return true;
        }
    }

    // SoundMap::LinkDoors is in door_split.cpp (round 12).

    // What a bake costs per air cube (round 12, C2; measured offline with a probe on toska,
    // Fazbear's, gm_boreas and rp_southside at below-normal priority on the user's PC, i5-12600KF):
    // peak commit 28-34 bytes, 0.8-1.4 us, and the fine count against eight times the coarse one
    // (toska 0.84, Fazbear's 0.94).
    namespace
    {
        constexpr double kBytesPerAir = 32.0;
        constexpr double kSecondsPerAir = 1.2e-6;
        constexpr double kCoarseToFine = 0.95;   // small test rooms undercount (-12 %), big open maps over
    }

    bool BakePass( const BakeInput& in, float voxel, const BakePassOptions& options, SoundMap& out, std::string& error )
    {
        if ( !in.world ) { error = "no world"; return false; }
        out = SoundMap{};
        return BakeAt( in, voxel, out, error, &options );
    }

    AirEstimate EstimateAir( const BakeInput& in, float voxel, uint64_t maxCoarseVoxels, bool zones, ZoneCount* count )
    {
        const auto start = std::chrono::steady_clock::now();
        AirEstimate e;
        e.voxel = voxel;
        if ( !in.world ) { e.error = "no world"; return e; }
        Grid g( in, voxel * 2.0f );
        if ( uint64_t( g.bx ) * g.by * g.bz > 50000000ull ) { e.complete = false; e.airVoxels = ~uint64_t( 0 ) / 64; }
        else
        {
            std::vector<uint32_t> air;
            BakeStats stats;
            std::string error;
            auto cancelled = [ & ] { return in.cancel && in.cancel->load( std::memory_order_relaxed ); };
            const uint64_t cap = maxCoarseVoxels ? maxCoarseVoxels : ~uint64_t( 0 );
            if ( !FloodAir( in, g, false, cap, air, stats, error, cancelled, {} ) )
            {
                if ( error.rfind( "too big", 0 ) == 0 ) e.complete = false;
                else e.error = error;
            }
            e.airVoxels = uint64_t( double( air.size() ) * 8.0 * kCoarseToFine );
            // Ultra's zones (round 13, adaptive.h): the covered air (a solid right above its run of
            // air), grown by the zone margin, as the bake makes them from its coarse pass.
            if ( ( zones || count ) && e.complete && e.error.empty() && !air.empty() )
            {
                ZoneMask covered;
                covered.Allocate( 1, g.nx, g.ny, g.nz );
                auto state = [ & ]( int x, int y, int z ) -> uint8_t
                {
                    if ( !g.In( x, y, z ) ) return kOpen;
                    const Brick* b = g.Find( x, y, z );
                    return b ? b->state[ size_t( Local( x, y, z ) ) ] : kUnknown;
                };
                for ( uint32_t id : air )
                {
                    int x, y, z;
                    g.Unpack( id, x, y, z );
                    if ( state( x, y, z + 1 ) != kSolid ) continue;
                    for ( int zz = z; zz >= 0 && state( x, y, zz ) == kAir; zz-- ) covered.Set( x, y, zz );
                }
                const ZoneMask coveredOnly = covered;
                const int margin = int( std::ceil( in.settings.zoneMarginUnits / g.voxel ) );
                auto zoneAir = [ & ]( ZoneMask& mask )
                {
                    mask.Dilate( margin );
                    uint64_t inZones = 0;
                    for ( uint32_t id : air )
                    {
                        int x, y, z;
                        g.Unpack( id, x, y, z );
                        inZones += mask.Cell( x, y, z ) ? 1 : 0;
                    }
                    return inZones;
                };
                uint64_t inZones = zoneAir( covered );
                if ( count )
                {
                    count->cell = g.voxel;
                    count->air = double( air.size() );
                    count->zoneAir = double( inZones );
                    count->coveredCells = coveredOnly.Count();
                    count->parts = CoveredParts( coveredOnly );
                }
                // As the bake (adaptive.cpp BakeAdaptive): the open air at Accurate's size (from this
                // count), the zones' size at it, and, when they fit only without them, their giant parts
                // left coarse (adaptive.h PickZoneSizes).
                const uint64_t budget = std::max<uint64_t>( 1000000, in.settings.maxAirVoxels );
                const float accurate = std::max( 16.0f, in.settings.accurateVoxel );
                const double r = double( voxel ) / double( accurate );
                const float coarse = OpenAirVoxel( accurate, budget, double( e.airVoxels ) * r * r * r, std::max( 16.0f, in.settings.maxVoxel ) );
                std::vector<CoveredPart> parts;
                bool partsMade = false;
                auto coveredParts = [ & ]() -> const std::vector<CoveredPart>& { if ( !partsMade ) { parts = CoveredParts( coveredOnly ); partsMade = true; } return parts; };
                std::vector<char> dropped;
                PickZoneSizes( coarse, kUltraFineVoxel, budget, double( inZones ) * kCoarseToFine, g.voxel, coveredOnly.Count(), coveredParts, dropped );
                if ( !dropped.empty() )
                {
                    ZoneMask kept = coveredOnly;
                    for ( size_t i = 0; i < parts.size() && i < dropped.size(); i++ ) if ( dropped[ i ] ) ClearPart( kept, parts[ i ] );
                    inZones = zoneAir( kept );
                }
                e.zoneAirVoxels = uint64_t( double( inZones ) * 8.0 * kCoarseToFine );
            }
        }
        e.peakBytes = uint64_t( double( e.airVoxels ) * kBytesPerAir );
        e.seconds = double( e.airVoxels ) * kSecondsPerAir;
        e.estimateSeconds = Since( start );
        return e;
    }

    float PickBakeVoxel( const BakeInput& in, double& estimateSeconds )
    {
        const float maxVoxel = std::max( 4.0f, in.settings.maxVoxel );
        float voxel = std::clamp( in.settings.voxel, 4.0f, maxVoxel );
        // The cube size from a quick count of the air (round 12, C2), instead of whole bakes that
        // ran out of room one after another (gm_boreas lost a third of its bake to them).
        estimateSeconds = 0.0;
        const uint64_t maxAir = std::max<uint64_t>( 1, in.settings.maxAirVoxels );
        const float asked = voxel;
        for ( int tries = 0; tries < 5 && voxel < maxVoxel - 0.01f; tries++ )
        {
            const AirEstimate e = EstimateAir( in, voxel, maxAir / 4 );   // counts up to twice the limit
            estimateSeconds += e.estimateSeconds;
            if ( !e.error.empty() ) break;   // the bake says what is wrong
            if ( !e.complete ) { voxel = std::min( maxVoxel, voxel * 1.26f * 1.26f ); continue; }   // more than twice: a coarser count
            // A full count: the size where the air just fits (air goes with the cube of the size),
            // back down from a coarser count too (rp_southside: 60 units counted, 55 baked).
            const double fits = 0.9 * double( maxAir );
            if ( double( e.airVoxels ) > fits || voxel > asked )
                voxel = std::clamp( voxel * float( std::cbrt( double( e.airVoxels ) / fits ) ), asked, maxVoxel );
            break;
        }
        return voxel;
    }

    bool Bake( const BakeInput& in, SoundMap& out, std::string& error )
    {
        if ( !in.world ) { error = "no world"; return false; }
        if ( in.settings.adaptive ) return BakeAdaptive( in, out, error );   // Ultra (round 13, adaptive.h)
        const float maxVoxel = std::max( 4.0f, in.settings.maxVoxel );
        double estimateSeconds = 0.0;
        float voxel = PickBakeVoxel( in, estimateSeconds );
        // Too big for the size asked: small cubes in and round buildings all the same (beta12, adaptive.h).
        ZonePlan plan;
        if ( in.settings.bigMapZones && voxel > kZonesAbove * in.settings.voxel && PlanZones( in, voxel, plan ) )
        {
            plan.countSeconds += estimateSeconds;
            bool zoned = false;
            if ( BakeZones( in, plan, out, error, zoned ) && zoned ) return true;
            if ( error == "cancelled" ) return false;
            estimateSeconds = 0.0;   // the zones didn't fit after all: the whole map at one size
        }
        for ( ;; )
        {
            out = SoundMap{};
            error.clear();
            if ( BakeAt( in, voxel, out, error ) )
            {
                out.stats.seconds += estimateSeconds;
                out.stats.phaseSeconds[ 0 ] += estimateSeconds;
                return true;
            }
            if ( error.rfind( "too big", 0 ) != 0 ) return false;
            // The count was a little off: small steps coarser. The last lands exactly on maxVoxel, so
            // a map that fits only at the coarsest size (gm_nihility at 64) still bakes.
            if ( voxel >= maxVoxel - 0.01f ) { error = "the map is too big to bake (" + error + ")"; return false; }
            voxel = std::min( voxel * 1.12f, maxVoxel );
        }
    }
}
