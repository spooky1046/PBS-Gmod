#include "room_rays.h"

#include "../engine/coords.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <cmath>
#include <limits>
#include <string>
#include <thread>

#include <windows.h>

namespace pbs::soundmap
{
    namespace
    {
        constexpr float kInf = std::numeric_limits<float>::infinity();
        // Air absorption, intensity per metre: the same as step 7 (ISO 9613-1, 20 C, 50 %).
        constexpr float kAirM[ 3 ] = { 0.0003f, 0.0011f, 0.0076f };
        constexpr float kDbPerNeper = 4.3429448f;   // 10 log10(e)

        // How a hit behaves: absorption per band, diffuse share, or the sky (the ray ends).
        struct Surface
        {
            float alpha[ 3 ] = { 0.1f, 0.1f, 0.1f };
            float scatter = 0.3f;
            bool sky = false;
        };

        struct Hit
        {
            float t = kInf;     // units along the (unit) direction
            Vec3 normal;        // facing the ray
            uint32_t surface = 0;
        };

        // Small, fast closest-hit ray tracer over the world's blocking brushes and terrain triangles
        // (World::FirstHit visits every box along the whole segment through std::function; rays here
        // need the nearest hit only, a few hundred thousand times per space).
        class Tracer
        {
        public:
            Tracer( const geo::World& world, const std::vector<AcousticMaterial>& materials )
            {
                // Surfaces: one per acoustic material, then "unknown", then the sky.
                m_surfaces.resize( materials.size() + 2 );
                for ( size_t m = 0; m < materials.size(); m++ )
                {
                    Surface& s = m_surfaces[ m ];
                    const AcousticMaterial& a = materials[ m ];
                    for ( int b = 0; b < 3; b++ ) s.alpha[ b ] = std::clamp( a.absorption[ b ], 0.0f, 1.0f );
                    s.scatter = std::clamp( a.scattering, 0.0f, 1.0f );
                    // As the bake's IsSky: the sky, or anything that swallows sound outright.
                    s.sky = a.name == "sky" || a.absorption[ 1 ] >= 0.995f;
                }
                m_unknown = uint32_t( materials.size() );
                m_sky = m_unknown + 1;
                m_surfaces[ m_sky ].sky = true;
                auto surfaceOf = [ & ]( int surface ) -> uint32_t
                {
                    if ( surface < 0 || size_t( surface ) >= world.surfaces.size() ) return m_unknown;
                    // As the bake's Unseen: a brush that is nodraw all over seals the map (often a
                    // ceiling far above the outdoors), an edge of the world.
                    const std::string& name = world.surfaces[ size_t( surface ) ];
                    static const char kNodraw[] = "TOOLS/TOOLSNODRAW";
                    if ( name.size() == sizeof( kNodraw ) - 1 )
                    {
                        bool same = true;
                        for ( size_t k = 0; k < name.size() && same; k++ )
                            same = std::toupper( static_cast<unsigned char>( name[ k ] ) ) == kNodraw[ k ];
                        if ( same ) return m_sky;
                    }
                    if ( size_t( surface ) >= world.surfaceMaterial.size() ) return m_unknown;
                    const int m = world.surfaceMaterial[ size_t( surface ) ];
                    return m < 0 || size_t( m ) >= materials.size() ? m_unknown : uint32_t( m );
                };

                std::vector<Vec3> lo, hi;
                for ( const geo::ConvexSolid& s : world.solids )
                {
                    if ( s.kind != geo::SolidKind::Block || s.planes.size() < 4 ) continue;
                    Brush b;
                    b.first = uint32_t( m_planes.size() );
                    b.count = uint32_t( s.planes.size() );
                    b.surface = surfaceOf( s.surface );
                    for ( const auto& p : s.planes ) m_planes.push_back( { p.normal.x, p.normal.y, p.normal.z, p.dist } );
                    m_items.push_back( uint32_t( m_brushes.size() ) );
                    m_brushes.push_back( b );
                    lo.push_back( s.mins );
                    hi.push_back( s.maxs );
                }
                const geo::TriangleMesh& t = world.terrain;
                for ( size_t i = 0; i < t.triangles.size(); i++ )
                {
                    const auto& tri = t.triangles[ i ];
                    if ( tri[ 0 ] < 0 || tri[ 1 ] < 0 || tri[ 2 ] < 0 || size_t( std::max( { tri[ 0 ], tri[ 1 ], tri[ 2 ] } ) ) >= t.vertices.size() ) continue;
                    const Vec3 a = t.vertices[ size_t( tri[ 0 ] ) ], b = t.vertices[ size_t( tri[ 1 ] ) ], c = t.vertices[ size_t( tri[ 2 ] ) ];
                    Triangle k;
                    k.a = a;
                    k.e1 = b - a;
                    k.e2 = c - a;
                    Vec3 n = Cross( k.e1, k.e2 );
                    const float len = std::sqrt( Dot( n, n ) );
                    if ( len < 1e-6f ) continue;
                    k.n = n * ( 1.0f / len );
                    k.surface = i < t.surfaces.size() ? surfaceOf( t.surfaces[ i ] ) : m_unknown;
                    m_items.push_back( kTriangleBit | uint32_t( m_triangles.size() ) );
                    m_triangles.push_back( k );
                    lo.push_back( { std::min( { a.x, b.x, c.x } ), std::min( { a.y, b.y, c.y } ), std::min( { a.z, b.z, c.z } ) } );
                    hi.push_back( { std::max( { a.x, b.x, c.x } ), std::max( { a.y, b.y, c.y } ), std::max( { a.z, b.z, c.z } ) } );
                }
                Build( lo, hi );
            }

            const Surface& SurfaceAt( uint32_t s ) const { return m_surfaces[ s ]; }
            bool Empty() const { return m_nodes.empty(); }

            // The nearest hit along o + d t, 0 < t <= tMax (d a unit vector). `inside` counts a start
            // inside a brush (the ray passes out of it, as from any start).
            bool Trace( Vec3 o, Vec3 d, float tMax, Hit& hit, bool* inside = nullptr ) const
            {
                if ( m_nodes.empty() ) return false;
                const float inv[ 3 ] = { 1.0f / ( std::fabs( d.x ) > 1e-12f ? d.x : 1e-12f ), 1.0f / ( std::fabs( d.y ) > 1e-12f ? d.y : 1e-12f ), 1.0f / ( std::fabs( d.z ) > 1e-12f ? d.z : 1e-12f ) };
                const float oo[ 3 ] = { o.x, o.y, o.z };
                float best = tMax;
                bool found = false;
                int stack[ 96 ];
                int top = 0;
                if ( Enter( m_nodes[ 0 ], oo, inv, best ) < kInf ) stack[ top++ ] = 0;
                while ( top > 0 )
                {
                    const Node& n = m_nodes[ size_t( stack[ --top ] ) ];
                    if ( n.count > 0 )
                    {
                        for ( uint32_t k = n.first; k < n.first + n.count; k++ )
                        {
                            const uint32_t item = m_items[ k ];
                            if ( item & kTriangleBit ) found |= HitTriangle( m_triangles[ item & ~kTriangleBit ], o, d, best, hit );
                            else found |= HitBrush( m_brushes[ item ], o, d, best, hit, inside );
                        }
                        continue;
                    }
                    // Near child last (popped first); a child is only pushed if its box is nearer than the best hit.
                    const float tl = Enter( m_nodes[ n.first ], oo, inv, best ), tr = Enter( m_nodes[ n.first + 1 ], oo, inv, best );
                    if ( top + 2 > 96 ) continue;
                    if ( tl <= tr )
                    {
                        if ( tr < kInf ) stack[ top++ ] = int( n.first + 1 );
                        if ( tl < kInf ) stack[ top++ ] = int( n.first );
                    }
                    else
                    {
                        if ( tl < kInf ) stack[ top++ ] = int( n.first );
                        if ( tr < kInf ) stack[ top++ ] = int( n.first + 1 );
                    }
                }
                if ( found ) hit.t = best;
                return found;
            }

        private:
            static constexpr uint32_t kTriangleBit = 0x80000000u;
            struct Node { float lo[ 3 ], hi[ 3 ]; uint32_t first = 0, count = 0; };   // count 0: children first, first + 1
            struct Brush { uint32_t first = 0, count = 0, surface = 0; };
            struct Plane4 { float x, y, z, d; };
            struct Triangle { Vec3 a, e1, e2, n; uint32_t surface = 0; };

            std::vector<Node> m_nodes;
            std::vector<uint32_t> m_items;
            std::vector<Brush> m_brushes;
            std::vector<Plane4> m_planes;
            std::vector<Triangle> m_triangles;
            std::vector<Surface> m_surfaces;
            uint32_t m_unknown = 0, m_sky = 0;

            static Vec3 Cross( Vec3 a, Vec3 b ) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }

            // Where the ray enters a node's box (kInf: misses it, or only beyond `best`).
            static float Enter( const Node& n, const float o[ 3 ], const float inv[ 3 ], float best )
            {
                float t0 = 0.0f, t1 = best;
                for ( int a = 0; a < 3; a++ )
                {
                    float ta = ( n.lo[ a ] - o[ a ] ) * inv[ a ], tb = ( n.hi[ a ] - o[ a ] ) * inv[ a ];
                    if ( ta > tb ) std::swap( ta, tb );
                    t0 = std::max( t0, ta );
                    t1 = std::min( t1, tb );
                    if ( t0 > t1 ) return kInf;
                }
                return t0;
            }

            bool HitBrush( const Brush& b, Vec3 o, Vec3 d, float& best, Hit& hit, bool* inside ) const
            {
                float t0 = -kInf, t1 = best;
                uint32_t enter = 0xFFFFFFFFu;
                for ( uint32_t k = b.first; k < b.first + b.count; k++ )
                {
                    const Plane4& p = m_planes[ k ];
                    const float denom = p.x * d.x + p.y * d.y + p.z * d.z;
                    const float dist = p.x * o.x + p.y * o.y + p.z * o.z - p.d;
                    if ( std::fabs( denom ) < 1e-9f )
                    {
                        if ( dist > 0.0f ) return false;
                        continue;
                    }
                    const float t = -dist / denom;
                    if ( denom < 0.0f ) { if ( t > t0 ) { t0 = t; enter = k; } }
                    else if ( t < t1 ) t1 = t;
                    if ( t0 > t1 ) return false;
                }
                if ( t1 <= 1e-3f ) return false;                  // behind
                if ( enter == 0xFFFFFFFFu || t0 <= 1e-3f )
                {
                    if ( inside && t0 < -0.01f ) *inside = true;  // started inside: pass out of it
                    return false;
                }
                best = t0;
                const Plane4& p = m_planes[ enter ];
                hit.normal = { p.x, p.y, p.z };
                hit.surface = b.surface;
                return true;
            }

            static bool HitTriangle( const Triangle& k, Vec3 o, Vec3 d, float& best, Hit& hit )
            {
                // Möller-Trumbore, both sides.
                const Vec3 p = Cross( d, k.e2 );
                const float det = Dot( k.e1, p );
                if ( std::fabs( det ) < 1e-9f ) return false;
                const float invDet = 1.0f / det;
                const Vec3 s = o - k.a;
                const float u = Dot( s, p ) * invDet;
                if ( u < 0.0f || u > 1.0f ) return false;
                const Vec3 q = Cross( s, k.e1 );
                const float v = Dot( d, q ) * invDet;
                if ( v < 0.0f || u + v > 1.0f ) return false;
                const float t = Dot( k.e2, q ) * invDet;
                if ( t <= 1e-3f || t >= best ) return false;
                best = t;
                hit.normal = Dot( k.n, d ) > 0.0f ? k.n * -1.0f : k.n;
                hit.surface = k.surface;
                return true;
            }

            // Binned SAH build (12 bins on the widest centroid axis), leaves of up to 4.
            void Build( const std::vector<Vec3>& lo, const std::vector<Vec3>& hi )
            {
                if ( m_items.empty() ) return;
                std::vector<Vec3> centre( m_items.size() );
                for ( size_t i = 0; i < m_items.size(); i++ ) centre[ i ] = ( lo[ i ] + hi[ i ] ) * 0.5f;
                std::vector<uint32_t> order( m_items.size() );
                for ( size_t i = 0; i < order.size(); i++ ) order[ i ] = uint32_t( i );
                m_nodes.reserve( 2 * m_items.size() );
                m_nodes.push_back( {} );
                struct Task { uint32_t node, first, count; };
                std::vector<Task> tasks{ { 0, 0, uint32_t( order.size() ) } };
                auto area = []( const float a[ 3 ], const float b[ 3 ] )
                {
                    const float x = std::max( 0.0f, b[ 0 ] - a[ 0 ] ), y = std::max( 0.0f, b[ 1 ] - a[ 1 ] ), z = std::max( 0.0f, b[ 2 ] - a[ 2 ] );
                    return x * y + y * z + z * x;
                };
                while ( !tasks.empty() )
                {
                    const Task task = tasks.back();
                    tasks.pop_back();
                    Node& node = m_nodes[ task.node ];
                    float blo[ 3 ] = { kInf, kInf, kInf }, bhi[ 3 ] = { -kInf, -kInf, -kInf }, clo[ 3 ] = { kInf, kInf, kInf }, chi[ 3 ] = { -kInf, -kInf, -kInf };
                    for ( uint32_t k = task.first; k < task.first + task.count; k++ )
                    {
                        const uint32_t i = order[ k ];
                        const float l[ 3 ] = { lo[ i ].x, lo[ i ].y, lo[ i ].z }, h[ 3 ] = { hi[ i ].x, hi[ i ].y, hi[ i ].z }, c[ 3 ] = { centre[ i ].x, centre[ i ].y, centre[ i ].z };
                        for ( int a = 0; a < 3; a++ )
                        {
                            blo[ a ] = std::min( blo[ a ], l[ a ] ); bhi[ a ] = std::max( bhi[ a ], h[ a ] );
                            clo[ a ] = std::min( clo[ a ], c[ a ] ); chi[ a ] = std::max( chi[ a ], c[ a ] );
                        }
                    }
                    for ( int a = 0; a < 3; a++ ) { node.lo[ a ] = blo[ a ] - 0.01f; node.hi[ a ] = bhi[ a ] + 0.01f; }
                    int axis = 0;
                    for ( int a = 1; a < 3; a++ )
                        if ( chi[ a ] - clo[ a ] > chi[ axis ] - clo[ axis ] ) axis = a;
                    const float extent = chi[ axis ] - clo[ axis ];
                    auto leaf = [ & ]()
                    {
                        Node& n = m_nodes[ task.node ];
                        n.first = task.first;
                        n.count = task.count;
                    };
                    if ( task.count <= 4 || extent <= 1e-3f ) { leaf(); continue; }
                    constexpr int kBins = 12;
                    struct Bin { float lo[ 3 ] = { kInf, kInf, kInf }, hi[ 3 ] = { -kInf, -kInf, -kInf }; uint32_t n = 0; };
                    Bin bins[ kBins ];
                    auto binOf = [ & ]( uint32_t i )
                    {
                        const float c = axis == 0 ? centre[ i ].x : ( axis == 1 ? centre[ i ].y : centre[ i ].z );
                        return std::clamp( int( ( c - clo[ axis ] ) / extent * kBins ), 0, kBins - 1 );
                    };
                    for ( uint32_t k = task.first; k < task.first + task.count; k++ )
                    {
                        const uint32_t i = order[ k ];
                        Bin& b = bins[ binOf( i ) ];
                        b.n++;
                        const float l[ 3 ] = { lo[ i ].x, lo[ i ].y, lo[ i ].z }, h[ 3 ] = { hi[ i ].x, hi[ i ].y, hi[ i ].z };
                        for ( int a = 0; a < 3; a++ ) { b.lo[ a ] = std::min( b.lo[ a ], l[ a ] ); b.hi[ a ] = std::max( b.hi[ a ], h[ a ] ); }
                    }
                    // Sweep: cost of splitting after bin s.
                    float rightArea[ kBins ];
                    uint32_t rightCount[ kBins ];
                    {
                        float l[ 3 ] = { kInf, kInf, kInf }, h[ 3 ] = { -kInf, -kInf, -kInf };
                        uint32_t n = 0;
                        for ( int s = kBins - 1; s > 0; s-- )
                        {
                            n += bins[ s ].n;
                            for ( int a = 0; a < 3; a++ ) { l[ a ] = std::min( l[ a ], bins[ s ].lo[ a ] ); h[ a ] = std::max( h[ a ], bins[ s ].hi[ a ] ); }
                            rightArea[ s ] = n ? area( l, h ) : 0.0f;
                            rightCount[ s ] = n;
                        }
                    }
                    float bestCost = kInf;
                    int bestSplit = -1;
                    {
                        float l[ 3 ] = { kInf, kInf, kInf }, h[ 3 ] = { -kInf, -kInf, -kInf };
                        uint32_t n = 0;
                        for ( int s = 0; s < kBins - 1; s++ )
                        {
                            n += bins[ s ].n;
                            for ( int a = 0; a < 3; a++ ) { l[ a ] = std::min( l[ a ], bins[ s ].lo[ a ] ); h[ a ] = std::max( h[ a ], bins[ s ].hi[ a ] ); }
                            if ( !n || !rightCount[ s + 1 ] ) continue;
                            const float cost = ( n ? area( l, h ) : 0.0f ) * float( n ) + rightArea[ s + 1 ] * float( rightCount[ s + 1 ] );
                            if ( cost < bestCost ) { bestCost = cost; bestSplit = s; }
                        }
                    }
                    uint32_t mid = task.first;
                    if ( bestSplit >= 0 )
                    {
                        auto it = std::partition( order.begin() + task.first, order.begin() + task.first + task.count, [ & ]( uint32_t i ) { return binOf( i ) <= bestSplit; } );
                        mid = uint32_t( it - order.begin() );
                    }
                    if ( mid == task.first || mid == task.first + task.count )
                    {
                        // Everything in one bin: halve by the centre's order.
                        mid = task.first + task.count / 2;
                        std::nth_element( order.begin() + task.first, order.begin() + mid, order.begin() + task.first + task.count, [ & ]( uint32_t a, uint32_t b )
                        {
                            return ( axis == 0 ? centre[ a ].x : ( axis == 1 ? centre[ a ].y : centre[ a ].z ) ) < ( axis == 0 ? centre[ b ].x : ( axis == 1 ? centre[ b ].y : centre[ b ].z ) );
                        } );
                    }
                    const uint32_t left = uint32_t( m_nodes.size() );
                    m_nodes.push_back( {} );
                    m_nodes.push_back( {} );
                    m_nodes[ task.node ].first = left;
                    m_nodes[ task.node ].count = 0;
                    tasks.push_back( { left, task.first, mid - task.first } );
                    tasks.push_back( { left + 1, mid, task.first + task.count - mid } );
                }
                // Leaves index m_items through `order`.
                std::vector<uint32_t> items( m_items.size() );
                for ( size_t k = 0; k < order.size(); k++ ) items[ k ] = m_items[ order[ k ] ];
                m_items.swap( items );
            }
        };

        // A small, fast generator (PCG32), one per space, so results don't depend on threads.
        struct Random
        {
            uint64_t state;
            explicit Random( uint64_t seed ) : state( seed * 6364136223846793005ull + 1442695040888963407ull ) { Next(); }
            uint32_t Next()
            {
                const uint64_t old = state;
                state = old * 6364136223846793005ull + 1442695040888963407ull;
                const uint32_t x = uint32_t( ( ( old >> 18u ) ^ old ) >> 27u ), r = uint32_t( old >> 59u );
                return ( x >> r ) | ( x << ( ( 32u - r ) & 31u ) );
            }
            float Uniform() { return float( Next() >> 8 ) * ( 1.0f / 16777216.0f ); }
        };

        Vec3 Normalize( Vec3 v )
        {
            const float l = std::sqrt( Dot( v, v ) );
            return l > 1e-12f ? v * ( 1.0f / l ) : Vec3{ 0, 0, 1 };
        }

        // Cosine-weighted about n (Lambert).
        Vec3 Diffuse( Vec3 n, Random& rng )
        {
            const Vec3 helper = std::fabs( n.x ) < 0.9f ? Vec3{ 1, 0, 0 } : Vec3{ 0, 1, 0 };
            const Vec3 t = Normalize( { n.y * helper.z - n.z * helper.y, n.z * helper.x - n.x * helper.z, n.x * helper.y - n.y * helper.x } );
            const Vec3 b{ n.y * t.z - n.z * t.y, n.z * t.x - n.x * t.z, n.x * t.y - n.y * t.x };
            const float u1 = rng.Uniform(), u2 = rng.Uniform();
            const float r = std::sqrt( u1 ), th = 6.2831853f * u2;
            return Normalize( t * ( r * std::cos( th ) ) + b * ( r * std::sin( th ) ) + n * std::sqrt( std::max( 0.0f, 1.0f - u1 ) ) );
        }

        // Least-squares slope of y over x (per unit of x); false with too few points.
        bool Slope( const std::vector<float>& x, const std::vector<float>& y, float& slope )
        {
            const size_t n = x.size();
            if ( n < 4 ) return false;
            double sx = 0, sy = 0, sxx = 0, sxy = 0;
            for ( size_t i = 0; i < n; i++ ) { sx += x[ i ]; sy += y[ i ]; sxx += double( x[ i ] ) * x[ i ]; sxy += double( x[ i ] ) * y[ i ]; }
            const double den = double( n ) * sxx - sx * sx;
            if ( std::fabs( den ) < 1e-12 ) return false;
            slope = float( ( double( n ) * sxy - sx * sy ) / den );
            return true;
        }

        // One space's trace and its two results.
        void MeasureSpace( const Tracer& tracer, const SoundMap& map, const std::vector<int>& spaceOfRegion, const std::vector<std::vector<int>>& cellsOfSpace,
                           int space, const RoomRaySettings& set, SpaceRays& out, uint32_t& startedInside )
        {
            out.space = space;
            const std::vector<int>& cells = cellsOfSpace[ size_t( space ) ];
            if ( cells.empty() ) return;
            const Region& first = map.regions[ size_t( cells[ 0 ] ) ];
            for ( int b = 0; b < 3; b++ ) out.eyring[ b ] = first.reverbTime[ b ];
            // The outdoors keeps step 7's time. There most rays never meet a wall: they run on through
            // the open air until they leave it, and the share still inside falls off as a power of
            // the distance (about 1/d), not as a reverb does. Fitted, that reads as a 0.7-1.4 s
            // "reverb" (open ground, Fazbear's outdoor spaces), which is transit, not ringing. The
            // same for a layer of open air whose boundary is mostly openings to other spaces (toska:
            // 23,000 m2 of openings against 16,000 of walls, 0.75 s analytic, 2.5 s fitted).
            if ( !set.outdoors )
            {
                if ( first.outdoor ) return;
                double walls = 0.0, open = 0.0;
                for ( int c : cells ) { walls += map.regions[ size_t( c ) ].surface; open += map.regions[ size_t( c ) ].openings; }
                if ( open > walls ) return;
            }
            const float v = map.voxel, vm = v * kMetresPerUnit;
            Random rng( 0x9E3779B97F4A7C15ull ^ ( uint64_t( space ) * 0xD1B54A32D192ED03ull ) );

            // Start points: random air cubes of the space, cells picked by their size.
            uint64_t total = 0;
            for ( int c : cells ) total += map.regions[ size_t( c ) ].voxels;
            if ( total == 0 ) return;
            std::vector<Vec3> starts;
            const int points = std::max( 1, set.points );
            for ( int k = 0; k < points; k++ )
            {
                uint64_t pick = uint64_t( rng.Uniform() * double( total ) );
                int cell = cells.back();
                for ( int c : cells )
                {
                    const uint64_t n = map.regions[ size_t( c ) ].voxels;
                    if ( pick < n ) { cell = c; break; }
                    pick -= n;
                }
                const Region& r = map.regions[ size_t( cell ) ];
                for ( int attempt = 0; attempt < 256; attempt++ )
                {
                    const Vec3 p{ r.mins.x + rng.Uniform() * ( r.maxs.x - r.mins.x ), r.mins.y + rng.Uniform() * ( r.maxs.y - r.mins.y ), r.mins.z + rng.Uniform() * ( r.maxs.z - r.mins.z ) };
                    const int x = int( std::floor( ( p.x - map.origin.x ) / v ) ), y = int( std::floor( ( p.y - map.origin.y ) / v ) ), z = int( std::floor( ( p.z - map.origin.z ) / v ) );
                    if ( map.VoxelRegion( x, y, z ) != uint16_t( cell + 1 ) ) continue;
                    // The cube's centre: a cube is air when its middle 3/4 is clear of solids.
                    starts.push_back( { map.origin.x + ( x + 0.5f ) * v, map.origin.y + ( y + 0.5f ) * v, map.origin.z + ( z + 0.5f ) * v } );
                    break;
                }
            }
            if ( starts.empty() ) return;

            // The window: about `window` mean free paths of the space (step 7's 4V/S).
            const float mfp = std::clamp( first.meanFreePath, 0.5f, 200.0f );
            const float window = std::clamp( set.window * mfp, 8.0f, 4000.0f );   // metres
            const int bins = std::clamp( int( window / std::max( 0.25f, vm ) ), 32, 1024 );
            const float binM = window / float( bins );
            std::vector<double> curve[ 3 ];
            for ( auto& c : curve ) c.assign( size_t( bins ), 0.0 );
            double inLength = 0.0, events = 0.0, absorbed[ 3 ] = { 0, 0, 0 };
            uint64_t segments = 0;
            const float slack = 2.0f * v;                              // cubes outside every room a ray may cross and still be inside
            const float windowUnits = window / kMetresPerUnit;
            const int rays = std::max( 1, set.rays );
            const double rayEnergy = 1.0 / double( rays );
            auto spaceAt = [ & ]( Vec3 p ) -> int
            {
                const int x = int( std::floor( ( p.x - map.origin.x ) / v ) ), y = int( std::floor( ( p.y - map.origin.y ) / v ) ), z = int( std::floor( ( p.z - map.origin.z ) / v ) );
                const uint16_t id = map.VoxelRegion( x, y, z );
                return id ? spaceOfRegion[ size_t( id - 1 ) ] : -1;
            };
            for ( int ray = 0; ray < rays; ray++ )
            {
                // Directions evenly over the sphere per start point (Fibonacci), each point turned at random.
                const size_t si = size_t( ray ) % starts.size();
                const int perPoint = ( rays + int( starts.size() ) - 1 ) / int( starts.size() );
                const int j = ray / int( starts.size() );
                const float z = 1.0f - 2.0f * ( float( j ) + rng.Uniform() ) / float( perPoint );
                const float ring = std::sqrt( std::max( 0.0f, 1.0f - z * z ) ), phi = 2.3999632f * float( j ) + 6.2831853f * float( si ) / float( starts.size() ) + rng.Uniform() * 0.5f;
                Vec3 dir{ ring * std::cos( phi ), ring * std::sin( phi ), z };
                Vec3 p = starts[ si ];
                double energy[ 3 ] = { rayEnergy, rayEnergy, rayEnergy };
                float path = 0.0f;           // units travelled
                bool in = true;
                float outside = 0.0f;        // units since the last cube of any room
                for ( int bounce = 0; bounce <= set.maxBounces && path < windowUnits; bounce++ )
                {
                    Hit hit;
                    bool inside = false;
                    const float reach = windowUnits - path;
                    const bool any = tracer.Trace( p, dir, reach, hit, &inside );
                    if ( inside ) startedInside++;
                    segments++;
                    const float length = any ? hit.t : reach;
                    // Walk the segment in steps of at most a cube: inside the space or not, and the
                    // energy inside binned by path length.
                    const int steps = std::max( 1, int( std::ceil( length / v ) ) );
                    const float step = length / float( steps );
                    for ( int s = 0; s < steps; s++ )
                    {
                        const Vec3 mid = p + dir * ( ( float( s ) + 0.5f ) * step );
                        const int sp = spaceAt( mid );
                        if ( sp == space )
                        {
                            if ( !in ) { for ( int b = 0; b < 3; b++ ) absorbed[ b ] -= 1.0; in = true; }   // back: one exit undone
                            outside = 0.0f;
                        }
                        else if ( sp >= 0 )
                        {
                            if ( in ) { events += 1.0; for ( int b = 0; b < 3; b++ ) absorbed[ b ] += 1.0; in = false; }   // into another space
                            outside = 0.0f;
                        }
                        else
                        {
                            outside += step;
                            if ( in && outside > slack ) { events += 1.0; for ( int b = 0; b < 3; b++ ) absorbed[ b ] += 1.0; in = false; }   // into the open (above the air the bake kept)
                        }
                        if ( !in ) continue;
                        const float m = step * kMetresPerUnit;
                        inLength += m;
                        // Deposit E * length over the bins this step covers.
                        const float a0 = ( path + float( s ) * step ) * kMetresPerUnit, a1 = a0 + m;
                        int i0 = int( a0 / binM );
                        for ( int i = std::max( 0, i0 ); i < bins; i++ )
                        {
                            const float lo = std::max( a0, float( i ) * binM ), hi = std::min( a1, float( i + 1 ) * binM );
                            if ( hi <= lo ) { if ( float( i ) * binM >= a1 ) break; continue; }
                            for ( int b = 0; b < 3; b++ ) curve[ b ][ size_t( i ) ] += energy[ b ] * double( hi - lo );
                        }
                    }
                    path += length;
                    if ( !any ) break;
                    const Surface& surf = tracer.SurfaceAt( hit.surface );
                    if ( surf.sky )
                    {
                        if ( in ) { events += 1.0; for ( int b = 0; b < 3; b++ ) absorbed[ b ] += 1.0; }
                        break;
                    }
                    if ( in )
                    {
                        events += 1.0;
                        for ( int b = 0; b < 3; b++ ) absorbed[ b ] += surf.alpha[ b ];
                    }
                    double most = 0.0;
                    for ( int b = 0; b < 3; b++ ) { energy[ b ] *= 1.0 - surf.alpha[ b ]; most = std::max( most, energy[ b ] ); }
                    if ( most < rayEnergy * 1e-7 ) break;   // -70 dB
                    const Vec3 n = hit.normal;
                    const Vec3 at = p + dir * hit.t;
                    if ( rng.Uniform() < surf.scatter ) dir = Diffuse( n, rng );
                    else dir = Normalize( dir - n * ( 2.0f * Dot( dir, n ) ) );
                    if ( Dot( dir, n ) <= 0.0f ) dir = Diffuse( n, rng );
                    p = at + n * 0.25f;
                }
            }
            out.segments = segments;
            out.windowMetres = window;
            out.binMetres = binM;
            if ( events < double( rays ) || inLength <= 0.0 ) return;   // most rays never even met a wall in it
            const float lbar = float( inLength / events );
            out.meanFreePath = lbar;

            // Kuttruff's statistics, then Eyring: T = 13.8 lbar / (c (-ln(1 - a) + m lbar)).
            for ( int b = 0; b < 3; b++ )
            {
                const double a = std::clamp( absorbed[ b ] / events, 1e-4, 0.9999 );
                out.statistics[ b ] = float( std::min( 20.0, 13.8155 / double( kSpeedOfSound ) * double( lbar ) / ( -std::log( 1.0 - a ) + double( kAirM[ b ] ) * double( lbar ) ) ) );
            }

            // The decay curve: energy inside per bin (relative to the start), in dB. Its slope is fitted
            // from where the first reflections have come in (half a mean free path) down to -35 dB or
            // the end of the window, whichever is first; the flat start before any wall is reached is
            // left out.
            for ( int b = 0; b < 3; b++ )
            {
                std::vector<float> db( size_t( bins ), -200.0f );
                for ( int i = 0; i < bins; i++ )
                    if ( curve[ b ][ size_t( i ) ] > 0.0 ) db[ size_t( i ) ] = float( 10.0 * std::log10( curve[ b ][ size_t( i ) ] / double( binM ) ) );
                if ( set.keepCurves ) out.curve[ b ] = db;
                const float from = 0.5f * lbar;
                std::vector<float> xs, ys;
                float fell = 0.0f;
                for ( int i = 0; i < bins; i++ )
                {
                    const float x = ( float( i ) + 0.5f ) * binM;
                    if ( db[ size_t( i ) ] < -35.0f ) break;
                    fell = std::max( fell, -db[ size_t( i ) ] );
                    if ( x < from ) continue;
                    xs.push_back( x );
                    ys.push_back( db[ size_t( i ) ] );
                }
                if ( b == 1 ) out.fallDb = fell;
                float slope = 0.0f;   // dB per metre
                if ( !Slope( xs, ys, slope ) || slope >= -1e-5f )
                {
                    out.decayFit[ b ] = out.statistics[ b ];
                    continue;
                }
                const float rate = -slope + kDbPerNeper * kAirM[ b ];   // dB per metre, with the air
                out.decayFit[ b ] = std::min( 20.0f, 60.0f / ( rate * kSpeedOfSound ) );
            }
            out.measured = true;
        }
    }

    int CallerPriority() { return GetThreadPriority( GetCurrentThread() ); }

    // Workers below normal when the caller is (the in-game bake runs at the lowest priority, in
    // background mode and as an efficiency thread: copy that, so the extra threads never compete
    // with the game).
    void MatchCallerPriority( int callerPriority )
    {
        if ( callerPriority >= THREAD_PRIORITY_NORMAL ) return;
        SetThreadPriority( GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN );
        SetThreadPriority( GetCurrentThread(), callerPriority );
        THREAD_POWER_THROTTLING_STATE eco{};
        eco.Version = THREAD_POWER_THROTTLING_CURRENT_VERSION;
        eco.ControlMask = THREAD_POWER_THROTTLING_EXECUTION_SPEED;
        eco.StateMask = THREAD_POWER_THROTTLING_EXECUTION_SPEED;
        SetThreadInformation( GetCurrentThread(), ThreadPowerThrottling, &eco, sizeof( eco ) );
    }

    bool MeasureRoomReverb( const geo::World& world, const std::vector<AcousticMaterial>& materials, SoundMap& map,
                            const RoomRaySettings& settings, RoomRayStats* stats, std::vector<SpaceRays>* details, const std::atomic<bool>* cancel )
    {
        const auto t0 = std::chrono::steady_clock::now();
        RoomRayStats st;
        // Spaces and their cells.
        int spaces = 0;
        for ( const Region& r : map.regions ) spaces = std::max( spaces, r.space + 1 );
        std::vector<int> spaceOfRegion( map.regions.size(), -1 );
        std::vector<std::vector<int>> cellsOfSpace( static_cast<size_t>( spaces ) );
        for ( size_t i = 0; i < map.regions.size(); i++ )
        {
            const int sp = map.regions[ i ].space;
            spaceOfRegion[ i ] = sp;
            if ( sp >= 0 ) cellsOfSpace[ size_t( sp ) ].push_back( int( i ) );
        }
        st.spaces = uint32_t( spaces );
        std::vector<SpaceRays> results( static_cast<size_t>( spaces ) );
        if ( spaces > 0 && settings.rays > 0 )
        {
            const Tracer tracer( world, materials );
            if ( !tracer.Empty() )
            {
                const unsigned hw = std::max( 1u, std::thread::hardware_concurrency() );
                int threads = settings.threads > 0 ? settings.threads : int( std::min( 4u, std::max( 1u, hw - 1 ) ) );
                threads = std::clamp( threads, 1, std::max( 1, spaces ) );
                st.threads = threads;
                std::atomic<int> next{ 0 };
                std::atomic<uint32_t> leaks{ 0 };
                const int callerPriority = CallerPriority();
                auto work = [ & ]( bool worker )
                {
                    if ( worker ) MatchCallerPriority( callerPriority );
                    uint32_t inside = 0;
                    for ( ;; )
                    {
                        if ( cancel && cancel->load() ) break;
                        const int sp = next.fetch_add( 1 );
                        if ( sp >= spaces ) break;
                        MeasureSpace( tracer, map, spaceOfRegion, cellsOfSpace, sp, settings, results[ size_t( sp ) ], inside );
                    }
                    leaks += inside;
                };
                // Out of memory on a worker ends the bake, not the process.
                std::atomic<bool> outOfMemory{ false };
                auto guarded = [ & ]( bool worker )
                {
                    try { work( worker ); }
                    catch ( const std::bad_alloc& ) { outOfMemory = true; next = spaces; }
                };
                std::vector<std::thread> pool;
                for ( int k = 1; k < threads; k++ ) pool.emplace_back( guarded, true );
                guarded( false );
                for ( std::thread& t : pool ) t.join();
                if ( outOfMemory ) throw std::bad_alloc();
                st.startedInside = leaks.load();
            }
        }
        if ( cancel && cancel->load() ) return false;
        // Every cell of a measured space gets its time and mean free path.
        for ( const SpaceRays& r : results )
        {
            st.segments += r.segments;
            if ( !r.measured ) continue;
            st.measured++;
            for ( int c : cellsOfSpace[ size_t( r.space ) ] )
            {
                Region& g = map.regions[ size_t( c ) ];
                for ( int b = 0; b < 3; b++ ) g.reverbTime[ b ] = std::max( 0.05f, settings.decayFit ? r.decayFit[ b ] : r.statistics[ b ] );
                g.meanFreePath = r.meanFreePath;
            }
        }
        st.seconds = std::chrono::duration<double>( std::chrono::steady_clock::now() - t0 ).count();
        if ( stats ) *stats = st;
        if ( details ) *details = std::move( results );
        return true;
    }
}
