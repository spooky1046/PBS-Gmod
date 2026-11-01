#include "bake.h"

#include "../engine/coords.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <array>
#include <chrono>
#include <cmath>
#include <memory>
#include <numeric>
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
        };

        constexpr uint16_t kNoMaterial = 0xFFFF;
        constexpr uint16_t kFar = 0xFFFF;   // no wall within reach

        struct Brick
        {
            int x0 = 0, y0 = 0, z0 = 0;      // first voxel
            std::array<uint8_t, kBrickVoxels> state{};
            std::array<uint16_t, kBrickVoxels> material{};   // solids: material index (kNoMaterial: unknown)
            // Air bricks only (allocated on the first air voxel):
            std::unique_ptr<uint16_t[]> dist;                 // chamfer 3-4-5 (thirds of a voxel)
            std::unique_ptr<uint32_t[]> label;                // basin, then room (low 16 bits) + geodesic steps (high)
        };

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
            Grid( const BakeInput& in, float voxelSize ) : m_in( in ), m_world( *in.world ), voxel( voxelSize )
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
                if ( lo.x > hi.x ) { lo = { -1024, -1024, -1024 }; hi = { 1024, 1024, 1024 }; }
                const float pad = 2.0f * voxel;
                origin = { lo.x - pad, lo.y - pad, lo.z - pad };
                nx = int( std::ceil( ( hi.x - lo.x + 2 * pad ) / voxel ) );
                ny = int( std::ceil( ( hi.y - lo.y + 2 * pad ) / voxel ) );
                nz = int( std::ceil( ( hi.z - lo.z + 2 * pad ) / voxel ) );
                bx = ( nx + kBrick - 1 ) / kBrick;
                by = ( ny + kBrick - 1 ) / kBrick;
                bz = ( nz + kBrick - 1 ) / kBrick;
                m_table.assign( size_t( bx ) * by * bz, -1 );

                // Which solids are sky, and every solid's material.
                m_solidSky.resize( m_world.solids.size(), false );
                m_solidMaterial.resize( m_world.solids.size(), kNoMaterial );
                for ( size_t i = 0; i < m_world.solids.size(); i++ )
                {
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

            Brick* Find( int x, int y, int z ) const
            {
                const int32_t b = m_table[ size_t( x / kBrick ) + size_t( bx ) * ( size_t( y / kBrick ) + size_t( by ) * size_t( z / kBrick ) ) ];
                return b < 0 ? nullptr : bricks[ size_t( b ) ].get();
            }

            // The brick holding a voxel, rasterizing the world into it the first time.
            Brick* Get( int x, int y, int z )
            {
                int32_t& b = m_table[ size_t( x / kBrick ) + size_t( bx ) * ( size_t( y / kBrick ) + size_t( by ) * size_t( z / kBrick ) ) ];
                if ( b >= 0 ) return bricks[ size_t( b ) ].get();
                b = int32_t( bricks.size() );
                auto brick = std::make_unique<Brick>();
                brick->x0 = ( x / kBrick ) * kBrick;
                brick->y0 = ( y / kBrick ) * kBrick;
                brick->z0 = ( z / kBrick ) * kBrick;
                brick->material.fill( kNoMaterial );
                Rasterize( *brick );
                bricks.push_back( std::move( brick ) );
                return bricks.back().get();
            }

            void MakeAirBrick( Brick& b )
            {
                if ( b.dist ) return;
                b.dist.reset( new uint16_t[ kBrickVoxels ] );
                b.label.reset( new uint32_t[ kBrickVoxels ] );
                std::fill( b.dist.get(), b.dist.get() + kBrickVoxels, kFar );
                std::fill( b.label.get(), b.label.get() + kBrickVoxels, 0u );
                airBricks++;
            }

            // Packed voxel id: brick index * 512 + local index.
            static uint32_t Pack( int32_t brick, int local ) { return uint32_t( brick ) * kBrickVoxels + uint32_t( local ); }
            int32_t BrickIndex( int x, int y, int z ) const { return m_table[ size_t( x / kBrick ) + size_t( bx ) * ( size_t( y / kBrick ) + size_t( by ) * size_t( z / kBrick ) ) ]; }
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
            std::vector<int32_t> m_table;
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
                // walls of 6 units and more always show, gaps of about a voxel stay open.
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
                                bool overlap = true;
                                for ( const auto& p : s.planes )
                                {
                                    const float r = h * ( std::fabs( p.normal.x ) + std::fabs( p.normal.y ) + std::fabs( p.normal.z ) );
                                    if ( Dot( p.normal, c ) - r > p.dist ) { overlap = false; break; }
                                }
                                if ( !overlap ) continue;
                                const int l = Local( x, y, z );
                                if ( sky ) { if ( b.state[ size_t( l ) ] == kUnknown ) b.state[ size_t( l ) ] = kSky; }
                                else
                                {
                                    b.state[ size_t( l ) ] = kSolid;
                                    if ( b.material[ size_t( l ) ] == kNoMaterial ) b.material[ size_t( l ) ] = material;
                                }
                            }
                } );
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
                                if ( b.material[ size_t( l ) ] == kNoMaterial ) b.material[ size_t( l ) ] = material;
                            }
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

        // One attempt at a given voxel size. Returns false with error "too big" when the air
        // has more voxels than allowed (the caller retries larger).
        bool BakeAt( const BakeInput& in, float voxelSize, SoundMap& out, std::string& error )
        {
            const auto start = std::chrono::steady_clock::now();
            const BakeSettings& set = in.settings;
            auto cancelled = [ & ] { return in.cancel && in.cancel->load( std::memory_order_relaxed ); };
            auto progress = [ & ]( const char* phase, float p ) { if ( in.progress ) in.progress( phase, std::clamp( p, 0.0f, 1.0f ) ); };
            BakeStats stats;
            stats.voxelSize = voxelSize;

            Grid g( in, voxelSize );
            if ( uint64_t( g.bx ) * g.by * g.bz > 50000000ull ) { error = "too big"; return false; }
            const float v = g.voxel;
            const float vm = v * kMetresPerUnit;   // voxel edge in metres

            //
            // 1. Air: flood fill from the seeds.
            //
            auto t0 = std::chrono::steady_clock::now();
            progress( "air", 0.0f );
            std::vector<uint32_t> air;
            air.reserve( 1 << 20 );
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
                s = kAir;
                g.MakeAirBrick( *b );
                air.push_back( Grid::Pack( g.BrickIndex( x, y, z ), Local( x, y, z ) ) );
                return true;
            };
            for ( const Vec3& seed : in.seeds )
            {
                const int sx = int( std::floor( ( seed.x - g.origin.x ) / v ) ), sy = int( std::floor( ( seed.y - g.origin.y ) / v ) ), sz = int( std::floor( ( seed.z - g.origin.z ) / v ) );
                // A seed on the floor or in a prop: the nearest open voxel around it.
                bool placed = false;
                for ( int r = 0; r <= 3 && !placed; r++ )
                    for ( int dz = -r; dz <= r && !placed; dz++ )
                        for ( int dy = -r; dy <= r && !placed; dy++ )
                            for ( int dx = -r; dx <= r && !placed; dx++ )
                            {
                                const int x = sx + dx, y = sy + dy, z = sz + dz;
                                if ( !g.In( x, y, z ) ) continue;
                                const uint8_t s = g.Get( x, y, z )->state[ size_t( Local( x, y, z ) ) ];
                                if ( s == kAir ) placed = true;
                                else if ( s == kUnknown ) placed = tryAir( x, y, z );
                            }
            }
            if ( air.empty() ) { error = "no air around the spawn points"; return false; }
            for ( size_t head = 0; head < air.size(); head++ )
            {
                int x, y, z;
                g.Unpack( air[ head ], x, y, z );
                for ( const auto& f : kFace ) tryAir( x + f[ 0 ], y + f[ 1 ], z + f[ 2 ] );
                if ( air.size() > set.maxAirVoxels )
                {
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
                        (unsigned long long)set.maxAirVoxels, v, g.origin.x + lo[ 0 ] * v, g.origin.x + ( hi[ 0 ] + 1 ) * v, g.origin.y + lo[ 1 ] * v, g.origin.y + ( hi[ 1 ] + 1 ) * v,
                        g.origin.z + lo[ 2 ] * v, g.origin.z + ( hi[ 2 ] + 1 ) * v );
                    error = buf;
                    return false;
                }
                if ( ( head & 0xFFFFF ) == 0 )
                {
                    if ( cancelled() ) { error = "cancelled"; return false; }
                    progress( "air", 0.25f * float( head ) / float( std::max<size_t>( air.size(), 1 ) ) );
                }
            }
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
            std::vector<uint32_t> buckets[ 8 ];
            for ( uint32_t id : air )
            {
                int x, y, z;
                g.Unpack( id, x, y, z );
                for ( int f = 0; f < 4; f++ )
                    if ( stateAt( x + kFace[ f ][ 0 ], y + kFace[ f ][ 1 ], z ) == kSolid )
                    {
                        g.BrickOf( id ).dist[ id % kBrickVoxels ] = 2;
                        buckets[ 2 ].push_back( id );
                        break;
                    }
            }
            {
                uint32_t d = 2;
                size_t pending = buckets[ 2 ].size(), done = 0;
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
                                const int l = at( x + dx, y + dy, z, b );
                                if ( l < 0 ) continue;
                                const uint32_t nd = d + uint32_t( dx != 0 && dy != 0 ? 4 : 3 );
                                if ( nd < b->dist[ size_t( l ) ] )
                                {
                                    b->dist[ size_t( l ) ] = uint16_t( nd );
                                    buckets[ nd % 8 ].push_back( Grid::Pack( g.BrickIndex( x + dx, y + dy, z ), l ) );
                                    pending++;
                                }
                            }
                        if ( ( ++done & 0xFFFFF ) == 0 )
                        {
                            if ( cancelled() ) { error = "cancelled"; return false; }
                            progress( "distance", 0.25f + 0.15f * float( std::min<size_t>( done, air.size() ) ) / float( air.size() ) );
                        }
                    }
                    d++;
                }
            }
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
                        for ( const auto& f : kFace )
                        {
                            Brick* b;
                            const int l = at( x + f[ 0 ], y + f[ 1 ], z + f[ 2 ], b );
                            if ( l >= 0 && b->label[ size_t( l ) ] != 0 ) { queue.push_back( order[ k ] ); break; }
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
                        for ( const auto& f : kFace )
                        {
                            Brick* b;
                            const int l = at( x + f[ 0 ], y + f[ 1 ], z + f[ 2 ], b );
                            if ( l < 0 ) continue;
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
                                if ( l < 0 ) continue;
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
                (void)hi;
                // Apart only where they meet in a place clearly narrower than the narrower room.
                if ( float( e.saddle ) > set.doorwayRatio * lo ) join( ra, rb );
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
                            if ( l < 0 ) continue;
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
                                if ( !joins( lab, b->dist[ size_t( l ) ], room ) || !thin( lab & ~kSeen, b->dist[ size_t( l ) ] ) ) continue;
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
                    if ( lengthM < set.corridorMinLengthM || contactM2 > set.corridorMaxContact * crossM2 ) continue;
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
            // Pieces too small to be rooms (left by the cuts) join the neighbour they touch most.
            {
                const uint64_t smallVoxels = uint64_t( std::ceil( set.finalMinRegionM3 / voxelM3 ) );
                for ( int pass = 0; pass < 3; pass++ )
                {
                    std::vector<uint64_t> count( rooms + 1, 0 );
                    for ( uint32_t id : air ) count[ labelOf( id ) ]++;
                    std::unordered_map<uint64_t, uint32_t> contact;   // (small room, neighbour) -> faces
                    bool any = false;
                    for ( uint32_t id : air )
                    {
                        const uint32_t room = labelOf( id );
                        if ( count[ room ] >= smallVoxels ) continue;
                        any = true;
                        int x, y, z;
                        g.Unpack( id, x, y, z );
                        for ( const auto& f : kFace )
                        {
                            Brick* b;
                            const int l = at( x + f[ 0 ], y + f[ 1 ], z + f[ 2 ], b );
                            if ( l < 0 ) continue;
                            const uint32_t other = b->label[ size_t( l ) ];
                            if ( other != room ) contact[ ( uint64_t( room ) << 32 ) | other ]++;
                        }
                    }
                    if ( !any ) break;
                    std::vector<uint32_t> target( rooms + 1, 0 ), best( rooms + 1, 0 );
                    for ( const auto& [ key, faces ] : contact )
                    {
                        const uint32_t room = uint32_t( key >> 32 ), other = uint32_t( key & 0xFFFFFFFFu );
                        // Into the bigger side only, so two small pieces don't swap.
                        if ( faces > best[ room ] && count[ other ] >= count[ room ] ) { best[ room ] = faces; target[ room ] = other; }
                    }
                    bool moved = false;
                    for ( uint32_t id : air )
                    {
                        uint32_t& lab = labelOf( id );
                        if ( target[ lab ] ) { lab = target[ lab ]; moved = true; }
                    }
                    if ( !moved ) break;
                }
                std::vector<uint32_t> remap( size_t( rooms ) + 1, 0 );
                rooms = 0;
                for ( uint32_t id : air )
                {
                    uint32_t& lab = labelOf( id );
                    if ( remap[ lab ] == 0 ) remap[ lab ] = ++rooms;
                    lab = remap[ lab ];
                }
            }
            // Rooms joined by an opening that is a large part of the smaller one's whole boundary are
            // one space, not two (a doorway is a few percent of a room's boundary, a corridor's joint
            // under a tenth of a stretch's): above all outdoors, where the open air above the ground
            // otherwise comes apart in layers, the lowest one counted as a closed room.
            if ( set.mergeOpenRatio > 0.0f )
            {
                for ( int pass = 0; pass < 4; pass++ )
                {
                    std::vector<uint64_t> boundary( rooms + 1, 0 );
                    std::unordered_map<uint64_t, uint64_t> contact;   // (low, high) -> faces
                    for ( uint32_t id : air )
                    {
                        const uint32_t room = labelOf( id );
                        int x, y, z;
                        g.Unpack( id, x, y, z );
                        for ( const auto& f : kFace )
                        {
                            const int xx = x + f[ 0 ], yy = y + f[ 1 ], zz = z + f[ 2 ];
                            Brick* b = nullptr;
                            const int l = stateAt( xx, yy, zz ) == kAir ? at( xx, yy, zz, b ) : -1;
                            const uint32_t other = l >= 0 ? b->label[ size_t( l ) ] : 0;
                            if ( other == room ) continue;
                            boundary[ room ]++;
                            if ( other != 0 && room < other ) contact[ ( uint64_t( room ) << 32 ) | other ]++;
                        }
                    }
                    UnionFind together( size_t( rooms ) + 1 );
                    bool any = false;
                    for ( const auto& [ key, faces ] : contact )
                    {
                        const uint32_t a = uint32_t( key >> 32 ), b = uint32_t( key & 0xFFFFFFFFu );
                        if ( double( faces ) >= double( set.mergeOpenRatio ) * double( std::min( boundary[ a ], boundary[ b ] ) ) )
                        {
                            const uint32_t ra = together.Find( a ), rb = together.Find( b );
                            if ( ra != rb ) { together.parent[ rb ] = ra; any = true; }
                        }
                    }
                    if ( !any ) break;
                    std::vector<uint32_t> remap( size_t( rooms ) + 1, 0 );
                    uint32_t next = 0;
                    for ( uint32_t id : air )
                    {
                        uint32_t& lab = labelOf( id );
                        const uint32_t root = together.Find( lab );
                        if ( remap[ root ] == 0 ) remap[ root ] = ++next;
                        lab = remap[ root ];
                    }
                    stats.openMerges += rooms - next;
                    rooms = next;
                }
            }
            stats.phaseSeconds[ 4 ] = Since( t0 );

            //
            // 6. Portals: connected patches of faces between two rooms.
            //
            t0 = std::chrono::steady_clock::now();
            progress( "portals", 0.75f );
            struct Face { uint32_t a, b; int x, y, z; uint8_t axis; uint16_t dist; };
            std::vector<Face> faces;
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
                    faces.push_back( { ra, rb, x, y, z, uint8_t( axis ), std::max( distOf( id ), b->dist[ size_t( l ) ] ) } );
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
                for ( auto& [ root, members ] : groups )
                {
                    (void)root;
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
                    p.area = float( members.size() ) * vm * vm;
                    p.saddle = float( maxDist ) / 3.0f * v;
                    // The real opening: from its middle to the jambs, lintel and sill, by rays in
                    // its plane (voxels lose up to a voxel of a doorway's width).
                    {
                        // Measured at the narrowest place within two voxels either side (the
                        // patch can sit just inside a room, behind the doorway itself).
                        const geo::World& world = *in.world;
                        const float reach = std::max( p.width, p.height ) + 4.0f * v;
                        float ow = p.width, oh = p.height, best = 1e30f;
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
                            if ( ( up + un ) * ( vp + vn ) < best ) { best = ( up + un ) * ( vp + vn ); ow = up + un; oh = vp + vn; }
                        }
                        if ( best < 1e29f && ow >= v * 0.5f && oh >= v * 0.5f )
                        {
                            const float faceArea = p.area;
                            p.width = std::max( ow, oh );
                            p.height = std::min( ow, oh );
                            if ( oh > ow ) std::swap( p.axisU, p.axisV );
                            p.area = std::clamp( ow * oh * kMetresPerUnit * kMetresPerUnit, faceArea, faceArea * 4.0f );
                        }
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
            }
            // Spaces: thin corridor cells that meet over (nearly) their full cross-section are one
            // acoustic space, so a hallway rings as one room (round 11, A1). A doorway (narrow) or a
            // mouth into a wide room (that room isn't thin) keeps them apart.
            UnionFind spaceUf( rooms );
            for ( const auto& [ key, shared ] : nbr )
            {
                const uint32_t a = uint32_t( key >> 20 ), b = uint32_t( key & 0xFFFFFu );
                if ( a >= b ) continue;
                if ( !roomThin[ a ] || !roomThin[ b ] ) continue;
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
            }
            stats.phaseSeconds[ 6 ] = Since( t0 );

            // The map file's grid: region per air voxel.
            out.Allocate( v, g.origin, g.nx, g.ny, g.nz );
            for ( uint32_t id : air )
            {
                int x, y, z;
                g.Unpack( id, x, y, z );
                out.SetVoxelRegion( x, y, z, uint16_t( labelOf( id ) ) );
            }
            uint64_t solids = 0;
            for ( const auto& b : g.bricks )
                for ( uint8_t s : b->state ) solids += s == kSolid ? 1 : 0;
            stats.solidVoxels = solids;
            stats.peakBytes = uint64_t( g.bricks.size() ) * sizeof( Brick ) + g.airBricks * kBrickVoxels * ( sizeof( uint16_t ) + sizeof( uint32_t ) )
                              + air.size() * sizeof( uint32_t ) * 2 + faces.size() * sizeof( Face );
            out.stats = stats;

            //
            // 8. Doors in portals (the same linking runs again when a saved bake loads, with the
            // doors as they are then: SoundMap::LinkDoors).
            //
            t0 = std::chrono::steady_clock::now();
            progress( "doors", 0.95f );
            out.doors = in.doors;
            out.LinkDoors();
            out.stats.phaseSeconds[ 7 ] = Since( t0 );
            out.stats.seconds = Since( start );
            progress( "done", 1.0f );
            return true;
        }
    }

    void SoundMap::LinkDoors( float coverageMin )
    {
        std::vector<uint8_t> linked( doors.size(), 0 );
        for ( Portal& p : portals )
        {
            p.doors.clear();
            p.door = -1;
            if ( p.width <= 0.0f || p.height <= 0.0f ) continue;
            const float halfW = p.width * 0.5f, halfH = p.height * 0.5f;
            std::vector<std::pair<float, int>> cover;   // (share of the opening covered, door)
            for ( size_t d = 0; d < doors.size(); d++ )
            {
                const Door& door = doors[ d ];
                const Vec3 c = ( door.mins + door.maxs ) * 0.5f, h = ( door.maxs - door.mins ) * 0.5f;
                if ( h.x < 0.0f || h.y < 0.0f || h.z < 0.0f ) continue;
                auto extent = [ & ]( Vec3 ax ) { return std::fabs( h.x * ax.x ) + std::fabs( h.y * ax.y ) + std::fabs( h.z * ax.z ); };
                const Vec3 rel = c - p.center;
                // The leaf must lie in the opening's plane (within a voxel), not beside it.
                if ( std::fabs( Dot( rel, p.normal ) ) > extent( p.normal ) + voxel ) continue;
                const float cu = Dot( rel, p.axisU ), cv = Dot( rel, p.axisV ), eu = extent( p.axisU ), ev = extent( p.axisV );
                const float ou = std::min( halfW, cu + eu ) - std::max( -halfW, cu - eu );
                const float ov = std::min( halfH, cv + ev ) - std::max( -halfH, cv - ev );
                if ( ou <= 0.0f || ov <= 0.0f ) continue;
                const float share = ( ou * ov ) / ( p.width * p.height );
                if ( share >= coverageMin ) cover.push_back( { share, int( d ) } );
            }
            // Double doors: two leaves each covering about half the opening are both linked; the
            // primary is the one that covers most.
            std::sort( cover.begin(), cover.end(), []( const auto& a, const auto& b ) { return a.first > b.first || ( a.first == b.first && a.second < b.second ); } );
            for ( const auto& [ share, d ] : cover ) { p.doors.push_back( d ); linked[ size_t( d ) ] = 1; }
            if ( !p.doors.empty() ) p.door = p.doors.front();
        }
        uint32_t n = 0;
        for ( uint8_t l : linked ) n += l;
        stats.doorsLinked = n;
        stats.doorsUnlinked = uint32_t( doors.size() ) - n;
    }

    bool Bake( const BakeInput& in, SoundMap& out, std::string& error )
    {
        if ( !in.world ) { error = "no world"; return false; }
        const float maxVoxel = std::max( 4.0f, in.settings.maxVoxel );
        float voxel = std::clamp( in.settings.voxel, 4.0f, maxVoxel );
        for ( ;; )
        {
            out = SoundMap{};
            error.clear();
            if ( BakeAt( in, voxel, out, error ) ) return true;
            if ( error.rfind( "too big", 0 ) != 0 ) return false;
            // Too much air at this size: coarser. The last step lands exactly on maxVoxel, so a map
            // that fits only at the coarsest size (gm_nihility at 64) still bakes (round 11, C2).
            if ( voxel >= maxVoxel - 0.01f ) { error = "the map is too big to bake (" + error + ")"; return false; }
            voxel = std::min( voxel * 1.33f, maxVoxel );
        }
    }
}
