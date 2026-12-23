#include "world.h"

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace pbs::geo
{
    namespace
    {
        struct DVec
        {
            double x = 0, y = 0, z = 0;
        };
        DVec operator+( DVec a, DVec b ) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
        DVec operator-( DVec a, DVec b ) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
        DVec operator*( DVec a, double s ) { return { a.x * s, a.y * s, a.z * s }; }
        double Dot( DVec a, DVec b ) { return a.x * b.x + a.y * b.y + a.z * b.z; }
        DVec Cross( DVec a, DVec b ) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
        DVec ToD( Vec3 v ) { return { v.x, v.y, v.z }; }
        Vec3 ToF( DVec v ) { return { float( v.x ), float( v.y ), float( v.z ) }; }
        Vec3 CrossF( Vec3 a, Vec3 b ) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }

        constexpr double kOnEpsilon = 0.01;     // as Source's ON_EPSILON for windings
        constexpr double kBaseSize = 65536.0;   // larger than any map

        // A huge quad on the plane, wound counter-clockwise around the normal (Steam Audio's
        // front-face order).
        std::vector<DVec> BaseWinding( DVec n, double dist )
        {
            const double ax = std::fabs( n.x ), ay = std::fabs( n.y ), az = std::fabs( n.z );
            DVec up = ( az >= ax && az >= ay ) ? DVec{ 1, 0, 0 } : DVec{ 0, 0, 1 };
            up = up - n * Dot( up, n );
            up = up * ( 1.0 / std::sqrt( Dot( up, up ) ) );
            const DVec right = Cross( up, n );
            const DVec org = n * dist;
            const DVec u = up * kBaseSize, r = right * kBaseSize;
            // Source's order (org-r+u, org+r+u, org+r-u, org-r-u) faces the other way; reversed.
            return { org - r - u, org + r - u, org + r + u, org - r + u };
        }

        // Keeps the part of the polygon behind the plane (dot(n, p) <= dist).
        void ClipBehind( std::vector<DVec>& poly, DVec n, double dist )
        {
            if ( poly.empty() ) return;
            std::vector<DVec> out;
            out.reserve( poly.size() + 1 );
            const size_t count = poly.size();
            for ( size_t i = 0; i < count; i++ )
            {
                const DVec p = poly[ i ], q = poly[ ( i + 1 ) % count ];
                const double dp = Dot( n, p ) - dist, dq = Dot( n, q ) - dist;
                const bool pIn = dp <= kOnEpsilon, qIn = dq <= kOnEpsilon;
                if ( pIn ) out.push_back( p );
                if ( pIn != qIn && std::fabs( dp - dq ) > 1e-12 )
                {
                    const double t = dp / ( dp - dq );
                    if ( t > 0.0 && t < 1.0 ) out.push_back( p + ( q - p ) * t );
                }
            }
            poly.swap( out );
        }

        double PolygonArea( const std::vector<DVec>& poly )
        {
            DVec sum;
            for ( size_t i = 2; i < poly.size(); i++ ) sum = sum + Cross( poly[ i - 1 ] - poly[ 0 ], poly[ i ] - poly[ 0 ] );
            return 0.5 * std::sqrt( Dot( sum, sum ) );
        }

        void Grow( Vec3& mins, Vec3& maxs, Vec3 p )
        {
            mins = { std::min( mins.x, p.x ), std::min( mins.y, p.y ), std::min( mins.z, p.z ) };
            maxs = { std::max( maxs.x, p.x ), std::max( maxs.y, p.y ), std::max( maxs.z, p.z ) };
        }

        constexpr float kHuge = 1e30f;

        // Moller-Trumbore; returns the fraction along a->b, or -1.
        float SegmentTriangle( Vec3 a, Vec3 d, Vec3 p0, Vec3 p1, Vec3 p2 )
        {
            const Vec3 e1 = p1 - p0, e2 = p2 - p0;
            const Vec3 h = CrossF( d, e2 );
            const float det = Dot( e1, h );
            if ( std::fabs( det ) < 1e-9f ) return -1.0f;
            const float inv = 1.0f / det;
            const Vec3 s = a - p0;
            const float u = Dot( s, h ) * inv;
            if ( u < 0.0f || u > 1.0f ) return -1.0f;
            const Vec3 q = CrossF( s, e1 );
            const float v = Dot( d, q ) * inv;
            if ( v < 0.0f || u + v > 1.0f ) return -1.0f;
            const float t = Dot( e2, q ) * inv;
            return ( t >= 0.0f && t <= 1.0f ) ? t : -1.0f;
        }

        bool IsToolTexture( const std::string& name )
        {
            return name.size() >= 6 && ( name.compare( 0, 6, "TOOLS/" ) == 0 || name.compare( 0, 6, "tools/" ) == 0 );
        }

        Plane TransformPlane( const Plane& p, const Transform& t )
        {
            const Vec3 n = t.Rotate( p.normal );
            return { n, p.dist + Dot( n, t.origin ) };
        }

        // Turns one brush into a solid and, when it blocks, its side polygons.
        bool BrushToSolid( const Bsp& bsp, World& world, const Brush& brush, SolidKind kind, const Transform* t,
                           ConvexSolid& solid, std::vector<std::pair<std::vector<Vec3>, int>>* polygons )
        {
            solid = ConvexSolid{};
            solid.kind = kind;
            solid.mins = { kHuge, kHuge, kHuge };
            solid.maxs = { -kHuge, -kHuge, -kHuge };
            std::unordered_map<int, double> areaBySurface;
            bool any = false;

            for ( int s = 0; s < brush.numSides; s++ )
            {
                const BrushSide& side = bsp.sides[ size_t( brush.firstSide + s ) ];
                const Plane& plane = bsp.planes[ side.plane ];
                solid.planes.push_back( t ? TransformPlane( plane, *t ) : plane );
                if ( side.bevel ) continue;

                std::vector<DVec> poly = BaseWinding( ToD( plane.normal ), double( plane.dist ) );
                for ( int o = 0; o < brush.numSides && !poly.empty(); o++ )
                {
                    if ( o == s ) continue;
                    const BrushSide& other = bsp.sides[ size_t( brush.firstSide + o ) ];
                    if ( other.plane == side.plane ) continue;
                    const Plane& op = bsp.planes[ other.plane ];
                    ClipBehind( poly, ToD( op.normal ), double( op.dist ) );
                }
                if ( poly.size() < 3 ) continue;
                const double area = PolygonArea( poly );
                if ( area < 1e-3 ) continue;

                const std::string& tex = bsp.SideTexture( side );
                const int surface = world.SurfaceId( tex.empty() ? "TOOLS/TOOLSNODRAW" : tex );
                areaBySurface[ surface ] += IsToolTexture( tex ) ? area * 1e-6 : area;   // real materials win

                std::vector<Vec3> verts;
                verts.reserve( poly.size() );
                for ( const DVec& p : poly )
                {
                    const Vec3 v = t ? t->Apply( ToF( p ) ) : ToF( p );
                    verts.push_back( v );
                    Grow( solid.mins, solid.maxs, v );
                }
                any = true;
                if ( polygons ) polygons->emplace_back( std::move( verts ), surface );
            }
            if ( !any ) return false;

            double best = -1.0;
            for ( const auto& [ surface, area ] : areaBySurface )
            {
                if ( area > best ) { best = area; solid.surface = surface; }
            }
            return true;
        }

        void AddPolygons( TriangleMesh& mesh, std::vector<std::pair<std::vector<Vec3>, int>>& polygons )
        {
            for ( auto& [ poly, surface ] : polygons ) mesh.AddPolygon( poly, surface );
            polygons.clear();
        }

        bool Cancelled( const BuildInput& in ) { return in.cancel && in.cancel->load(); }
    }

    //
    // Transform
    //

    Vec3 Transform::Rotate( Vec3 v ) const
    {
        return { m[ 0 ][ 0 ] * v.x + m[ 0 ][ 1 ] * v.y + m[ 0 ][ 2 ] * v.z,
                 m[ 1 ][ 0 ] * v.x + m[ 1 ][ 1 ] * v.y + m[ 1 ][ 2 ] * v.z,
                 m[ 2 ][ 0 ] * v.x + m[ 2 ][ 1 ] * v.y + m[ 2 ][ 2 ] * v.z };
    }

    Vec3 Transform::RotateInverse( Vec3 v ) const
    {
        return { m[ 0 ][ 0 ] * v.x + m[ 1 ][ 0 ] * v.y + m[ 2 ][ 0 ] * v.z,
                 m[ 0 ][ 1 ] * v.x + m[ 1 ][ 1 ] * v.y + m[ 2 ][ 1 ] * v.z,
                 m[ 0 ][ 2 ] * v.x + m[ 1 ][ 2 ] * v.y + m[ 2 ][ 2 ] * v.z };
    }

    // Source SDK mathlib AngleMatrix: angles are pitch, yaw, roll.
    Transform Transform::FromAngles( Vec3 origin, Vec3 a )
    {
        constexpr double kDeg = 3.14159265358979323846 / 180.0;
        const double sp = std::sin( a.x * kDeg ), cp = std::cos( a.x * kDeg );
        const double sy = std::sin( a.y * kDeg ), cy = std::cos( a.y * kDeg );
        const double sr = std::sin( a.z * kDeg ), cr = std::cos( a.z * kDeg );
        Transform t;
        t.m[ 0 ][ 0 ] = float( cp * cy );
        t.m[ 1 ][ 0 ] = float( cp * sy );
        t.m[ 2 ][ 0 ] = float( -sp );
        t.m[ 0 ][ 1 ] = float( sr * sp * cy - cr * sy );
        t.m[ 1 ][ 1 ] = float( sr * sp * sy + cr * cy );
        t.m[ 2 ][ 1 ] = float( sr * cp );
        t.m[ 0 ][ 2 ] = float( cr * sp * cy + sr * sy );
        t.m[ 1 ][ 2 ] = float( cr * sp * sy - sr * cy );
        t.m[ 2 ][ 2 ] = float( cr * cp );
        t.origin = origin;
        return t;
    }

    //
    // Meshes
    //

    void TriangleMesh::AddPolygon( const std::vector<Vec3>& polygon, int surface )
    {
        if ( polygon.size() < 3 ) return;
        const int32_t base = int32_t( vertices.size() );
        vertices.insert( vertices.end(), polygon.begin(), polygon.end() );
        for ( size_t i = 2; i < polygon.size(); i++ )
        {
            triangles.push_back( { base, base + int32_t( i - 1 ), base + int32_t( i ) } );
            surfaces.push_back( surface );
        }
    }

    void TriangleMesh::Append( const TriangleMesh& other, const Transform* transform )
    {
        const int32_t base = int32_t( vertices.size() );
        for ( const Vec3& v : other.vertices ) vertices.push_back( transform ? transform->Apply( v ) : v );
        for ( const auto& tri : other.triangles ) triangles.push_back( { tri[ 0 ] + base, tri[ 1 ] + base, tri[ 2 ] + base } );
        surfaces.insert( surfaces.end(), other.surfaces.begin(), other.surfaces.end() );
    }

    void TriangleMesh::Bounds( Vec3& mins, Vec3& maxs ) const
    {
        mins = { kHuge, kHuge, kHuge };
        maxs = { -kHuge, -kHuge, -kHuge };
        for ( const Vec3& v : vertices ) Grow( mins, maxs, v );
    }

    //
    // BVH
    //

    void Bvh::Build( const std::vector<Vec3>& mins, const std::vector<Vec3>& maxs )
    {
        m_nodes.clear();
        m_items.resize( mins.size() );
        for ( size_t i = 0; i < mins.size(); i++ ) m_items[ i ] = int( i );
        if ( !m_items.empty() ) BuildNode( m_items, 0, int( m_items.size() ), mins, maxs );
    }

    int Bvh::BuildNode( std::vector<int>& items, int first, int count, const std::vector<Vec3>& mins, const std::vector<Vec3>& maxs )
    {
        const int index = int( m_nodes.size() );
        m_nodes.push_back( {} );
        Vec3 lo{ kHuge, kHuge, kHuge }, hi{ -kHuge, -kHuge, -kHuge };
        Vec3 clo{ kHuge, kHuge, kHuge }, chi{ -kHuge, -kHuge, -kHuge };
        for ( int i = first; i < first + count; i++ )
        {
            const int it = items[ size_t( i ) ];
            Grow( lo, hi, mins[ size_t( it ) ] );
            Grow( lo, hi, maxs[ size_t( it ) ] );
            Grow( clo, chi, ( mins[ size_t( it ) ] + maxs[ size_t( it ) ] ) * 0.5f );
        }
        m_nodes[ size_t( index ) ].mins = lo;
        m_nodes[ size_t( index ) ].maxs = hi;
        if ( count <= 4 )
        {
            m_nodes[ size_t( index ) ].first = first;
            m_nodes[ size_t( index ) ].count = count;
            return index;
        }
        const Vec3 ext = chi - clo;
        const int axis = ( ext.x >= ext.y && ext.x >= ext.z ) ? 0 : ( ext.y >= ext.z ? 1 : 2 );
        auto key = [ & ]( int it )
        {
            const Vec3 c = ( mins[ size_t( it ) ] + maxs[ size_t( it ) ] ) * 0.5f;
            return axis == 0 ? c.x : ( axis == 1 ? c.y : c.z );
        };
        const int mid = first + count / 2;
        std::nth_element( items.begin() + first, items.begin() + mid, items.begin() + first + count,
                          [ & ]( int a, int b ) { return key( a ) < key( b ); } );
        const int left = BuildNode( items, first, mid - first, mins, maxs );
        const int right = BuildNode( items, mid, first + count - mid, mins, maxs );
        m_nodes[ size_t( index ) ].left = left;
        m_nodes[ size_t( index ) ].right = right;
        return index;
    }

    void Bvh::Query( Vec3 a, Vec3 b, const std::function<void( int )>& visit ) const
    {
        const float all = 1.0f;
        Each( a, b, all, [ & ]( int i ) { visit( i ); return false; } );
    }

    void Bvh::QueryBox( Vec3 lo, Vec3 hi, const std::function<void( int )>& visit ) const
    {
        if ( m_nodes.empty() ) return;
        int stack[ 128 ];
        int top = 0;
        stack[ top++ ] = 0;
        while ( top > 0 )
        {
            const Node& n = m_nodes[ size_t( stack[ --top ] ) ];
            if ( n.maxs.x < lo.x || n.mins.x > hi.x || n.maxs.y < lo.y || n.mins.y > hi.y || n.maxs.z < lo.z || n.mins.z > hi.z ) continue;
            if ( n.left < 0 )
            {
                for ( int i = n.first; i < n.first + n.count; i++ ) visit( m_items[ size_t( i ) ] );
                continue;
            }
            if ( top + 2 <= 128 )
            {
                stack[ top++ ] = n.left;
                stack[ top++ ] = n.right;
            }
        }
    }

    //
    // Solids
    //

    bool ClipSegment( const ConvexSolid& solid, Vec3 a, Vec3 b, float& enter, float& exit )
    {
        double t0 = 0.0, t1 = 1.0;
        const DVec da = ToD( a ), d = ToD( b ) - ToD( a );
        for ( const Plane& p : solid.planes )
        {
            const DVec n = ToD( p.normal );
            const double denom = Dot( n, d );
            const double dist = Dot( n, da ) - double( p.dist );
            if ( std::fabs( denom ) < 1e-12 )
            {
                if ( dist > 0.0 ) return false;
                continue;
            }
            const double t = -dist / denom;
            if ( denom < 0.0 ) t0 = std::max( t0, t );
            else t1 = std::min( t1, t );
            if ( t0 > t1 ) return false;
        }
        enter = float( t0 );
        exit = float( t1 );
        return exit > enter;
    }

    float Squareness( const ConvexSolid& solid, Vec3 a, Vec3 b, float enter, float exit )
    {
        const Vec3 d = b - a;
        const float length = std::sqrt( Dot( d, d ) );
        if ( length < 1e-6f ) return 1.0f;
        // The face it goes in by and the one it comes out of. Starting or ending inside, that end has
        // none; the straighter of the two counts.
        float best = -1.0f;
        for ( int end = 0; end < 2; end++ )
        {
            const float t = end == 0 ? enter : exit;
            if ( end == 0 ? t <= 0.0f : t >= 1.0f ) continue;
            const Vec3 p = a + d * t;
            for ( const Plane& pl : solid.planes )
            {
                const float along = Dot( pl.normal, d ) / length;
                if ( ( end == 0 ? along < 0.0f : along > 0.0f ) && std::fabs( Dot( pl.normal, p ) - pl.dist ) < 0.05f ) best = std::max( best, std::fabs( along ) );
            }
        }
        return best < 0.0f ? 1.0f : std::min( 1.0f, best );
    }

    bool PointInside( const ConvexSolid& solid, Vec3 p, float epsilon )
    {
        for ( const Plane& pl : solid.planes )
            if ( Dot( pl.normal, p ) - pl.dist > epsilon ) return false;
        return true;
    }

    bool SolidFromHull( const std::vector<Vec3>& soup, int surface, ConvexSolid& out )
    {
        out = ConvexSolid{};
        out.surface = surface;
        out.kind = SolidKind::Block;
        if ( soup.size() < 12 ) return false;   // a tetrahedron at least
        out.mins = { kHuge, kHuge, kHuge };
        out.maxs = { -kHuge, -kHuge, -kHuge };
        DVec centre;
        for ( const Vec3& v : soup )
        {
            centre = centre + ToD( v );
            Grow( out.mins, out.maxs, v );
        }
        centre = centre * ( 1.0 / double( soup.size() ) );
        for ( size_t i = 0; i + 2 < soup.size(); i += 3 )
        {
            const DVec a = ToD( soup[ i ] ), b = ToD( soup[ i + 1 ] ), c = ToD( soup[ i + 2 ] );
            DVec n = Cross( b - a, c - a );
            const double len = std::sqrt( Dot( n, n ) );
            if ( len < 1e-9 ) continue;
            n = n * ( 1.0 / len );
            double dist = Dot( n, a );
            if ( Dot( n, centre ) > dist ) { n = n * -1.0; dist = -dist; }
            bool duplicate = false;
            for ( const Plane& p : out.planes )
            {
                if ( Dot( ToD( p.normal ), n ) > 0.9999 && std::fabs( double( p.dist ) - dist ) < 0.01 ) { duplicate = true; break; }
            }
            if ( !duplicate ) out.planes.push_back( { ToF( n ), float( dist ) } );
        }
        return out.planes.size() >= 4;
    }

    //
    // World
    //

    int World::SurfaceId( const std::string& name )
    {
        const auto it = surfaceIndex.find( name );
        if ( it != surfaceIndex.end() ) return it->second;
        surfaces.push_back( name );
        surfaceIndex[ name ] = int( surfaces.size() - 1 );
        return int( surfaces.size() - 1 );
    }

    void World::TraceSolids( Vec3 a, Vec3 b, const std::function<void( const ConvexSolid&, float, float )>& visit ) const
    {
        solidBvh.Query( a, b, [ & ]( int i )
        {
            const ConvexSolid& s = solids[ size_t( i ) ];
            float t0, t1;
            if ( ClipSegment( s, a, b, t0, t1 ) ) visit( s, t0, t1 );
        } );
    }

    void World::TraceTerrain( Vec3 a, Vec3 b, const std::function<void( int, float )>& visit ) const
    {
        const Vec3 d = b - a;
        terrainBvh.Query( a, b, [ & ]( int i )
        {
            const auto& tri = terrain.triangles[ size_t( i ) ];
            const float t = SegmentTriangle( a, d, terrain.vertices[ size_t( tri[ 0 ] ) ], terrain.vertices[ size_t( tri[ 1 ] ) ], terrain.vertices[ size_t( tri[ 2 ] ) ] );
            if ( t >= 0.0f ) visit( i, t );
        } );
    }

    float World::FirstHit( Vec3 a, Vec3 b, int* solid, int* ground ) const
    {
        float best = 1.0f;
        int which = -1, tri = -1;
        solidBvh.Each( a, b, best, [ & ]( int i )
        {
            const ConvexSolid& s = solids[ size_t( i ) ];
            float t0, t1;
            if ( s.kind == SolidKind::Block && ClipSegment( s, a, b, t0, t1 ) && t0 < best ) { best = t0; which = i; }
            return false;
        } );
        const Vec3 d = b - a;
        terrainBvh.Each( a, b, best, [ & ]( int i )
        {
            const auto& v = terrain.triangles[ size_t( i ) ];
            const float t = SegmentTriangle( a, d, terrain.vertices[ size_t( v[ 0 ] ) ], terrain.vertices[ size_t( v[ 1 ] ) ], terrain.vertices[ size_t( v[ 2 ] ) ] );
            if ( t >= 0.0f && t < best ) { best = t; which = -1; tri = i; }
            return false;
        } );
        if ( solid ) *solid = which;
        if ( ground ) *ground = tri;
        return best;
    }

    bool World::Blocked( Vec3 a, Vec3 b, float before ) const
    {
        if ( solidBvh.Each( a, b, before, [ & ]( int i )
        {
            const ConvexSolid& s = solids[ size_t( i ) ];
            float t0, t1;
            return s.kind == SolidKind::Block && ClipSegment( s, a, b, t0, t1 ) && t0 < before;
        } ) ) return true;
        const Vec3 d = b - a;
        return terrainBvh.Each( a, b, before, [ & ]( int i )
        {
            const auto& v = terrain.triangles[ size_t( i ) ];
            const float t = SegmentTriangle( a, d, terrain.vertices[ size_t( v[ 0 ] ) ], terrain.vertices[ size_t( v[ 1 ] ) ], terrain.vertices[ size_t( v[ 2 ] ) ] );
            return t >= 0.0f && t < before;
        } );
    }

    float World::OutOfGround( Vec3 a, Vec3 b ) const
    {
        if ( terrain.triangles.empty() ) return -1.0f;
        int tri = -1;
        const float t = FirstHit( a, b, nullptr, &tri );
        if ( tri < 0 ) return -1.0f;
        const auto& v = terrain.triangles[ size_t( tri ) ];
        const Vec3 p0 = terrain.vertices[ size_t( v[ 0 ] ) ];
        const Vec3 n = CrossF( terrain.vertices[ size_t( v[ 1 ] ) ] - p0, terrain.vertices[ size_t( v[ 2 ] ) ] - p0 );
        return Dot( n, b - a ) > 0.0f ? t : -1.0f;
    }

    bool World::InsideBlockingSolid( Vec3 p, float margin ) const
    {
        const float all = 1.0f;
        return solidBvh.Each( p, p, all, [ & ]( int i )
        {
            const ConvexSolid& s = solids[ size_t( i ) ];
            return s.kind == SolidKind::Block && PointInside( s, p, margin );
        } );
    }

    bool World::InWater( Vec3 p ) const
    {
        bool inside = false;
        solidBvh.Query( p, p, [ & ]( int i )
        {
            const ConvexSolid& s = solids[ size_t( i ) ];
            if ( !inside && s.kind == SolidKind::Water && PointInside( s, p, 0.0f ) ) inside = true;
        } );
        return inside;
    }

    bool IsDynamicBrushClass( const std::string& c )
    {
        static const std::unordered_set<std::string> k = {
            "func_door", "func_door_rotating", "func_movelinear", "func_rotating", "func_tracktrain", "func_train",
            "func_tanktrain", "func_breakable", "func_breakable_surf", "func_physbox", "func_physbox_multiplayer",
            "func_button", "func_rot_button", "momentary_rot_button", "func_platrot", "func_plat", "func_wall_toggle",
            "func_door_movelinear", "func_pushable", "func_conveyor",
        };
        return k.count( c ) != 0;
    }

    bool IsStaticBrushClass( const std::string& c )
    {
        static const std::unordered_set<std::string> k = { "func_brush", "func_wall", "func_lod", "func_reflective_glass", "func_monitor" };
        return k.count( c ) != 0;
    }

    bool World::InSolidLeaf( Vec3 p, int32_t from ) const
    {
        if ( tree.empty() ) return false;
        int32_t at = from;
        // The step count bounds a damaged map's loop.
        for ( size_t steps = 0; at >= 0 && steps <= tree.size(); steps++ )
        {
            const TreeNode& n = tree[ size_t( at ) ];
            at = n.children[ Dot( n.plane.normal, p ) - n.plane.dist >= 0.0f ? 0 : 1 ];
        }
        return at == TreeNode::kSolidLeaf;
    }

    int32_t World::TreeUnder( Vec3 lo, Vec3 hi ) const
    {
        if ( tree.empty() ) return TreeNode::kOpenLeaf;
        const Vec3 c = ( lo + hi ) * 0.5f, h = ( hi - lo ) * 0.5f;
        int32_t at = 0;
        for ( size_t steps = 0; at >= 0 && steps <= tree.size(); steps++ )
        {
            const TreeNode& n = tree[ size_t( at ) ];
            const float d = Dot( n.plane.normal, c ) - n.plane.dist;
            const float r = h.x * std::fabs( n.plane.normal.x ) + h.y * std::fabs( n.plane.normal.y ) + h.z * std::fabs( n.plane.normal.z );
            if ( d >= r ) at = n.children[ 0 ];
            else if ( d < -r ) at = n.children[ 1 ];
            else break;
        }
        return at;
    }

    bool BuildWorld( const BuildInput& in, World& out, std::string& error )
    {
        out = World{};
        if ( !in.bsp || in.bsp->models.empty() || in.bsp->modelBrushes.empty() )
        {
            error = "no map data";
            return false;
        }
        const Bsp& bsp = *in.bsp;
        out.mins = bsp.models[ 0 ].mins;
        out.maxs = bsp.models[ 0 ].maxs;
        auto progress = [ & ]( float f ) { if ( in.progress ) in.progress( f ); };

        std::vector<std::pair<std::vector<Vec3>, int>> polygons;

        auto classify = []( uint32_t c, SolidKind& kind ) -> bool
        {
            if ( c & ( CONTENTS_SOLID | CONTENTS_WINDOW ) ) { kind = SolidKind::Block; return true; }
            if ( c & CONTENTS_GRATE ) { kind = SolidKind::Grate; return true; }
            if ( c & ( CONTENTS_WATER | CONTENTS_SLIME ) ) { kind = SolidKind::Water; return true; }
            return false;   // clips, areaportals, hints and other tool volumes
        };
        auto addBrushes = [ & ]( const std::vector<int>& brushes, const Transform* t, std::vector<ConvexSolid>& solidsOut,
                                 TriangleMesh& meshOut, bool count ) -> bool
        {
            for ( size_t i = 0; i < brushes.size(); i++ )
            {
                if ( ( i & 255 ) == 0 && Cancelled( in ) ) return false;
                const Brush& b = bsp.brushes[ size_t( brushes[ i ] ) ];
                SolidKind kind;
                // Brushes that carry a displacement are compiled with empty contents, so they
                // fall out here too (the brush side's dispinfo field is 0 in practice, not -1).
                if ( !classify( b.contents, kind ) )
                {
                    if ( count ) out.stats.brushesSkipped++;
                    continue;
                }
                ConvexSolid solid;
                const bool made = BrushToSolid( bsp, out, b, kind, t, solid, kind == SolidKind::Block ? &polygons : nullptr );
                solid.brush = brushes[ i ];
                solid.contents = b.contents;
                if ( !made )
                {
                    if ( count ) out.stats.brushesSkipped++;
                    continue;
                }
                if ( count )
                {
                    if ( kind == SolidKind::Block ) out.stats.brushesBlock++;
                    else if ( kind == SolidKind::Grate ) out.stats.brushesGrate++;
                    else out.stats.brushesWater++;
                }
                solidsOut.push_back( std::move( solid ) );
                AddPolygons( meshOut, polygons );
            }
            return true;
        };

        // The world's tree, from its head node on.
        if ( const int head = bsp.models[ 0 ].headnode; head >= 0 && head < int( bsp.nodes.size() ) )
        {
            auto child = [ & ]( int c ) -> int32_t
            {
                if ( c >= 0 ) return c < int( bsp.nodes.size() ) ? c : TreeNode::kOpenLeaf;
                const size_t leaf = size_t( -1 - c );
                return leaf < bsp.leafs.size() && ( bsp.leafs[ leaf ].contents & CONTENTS_SOLID ) ? TreeNode::kSolidLeaf : TreeNode::kOpenLeaf;
            };
            out.tree.resize( bsp.nodes.size() );
            for ( size_t i = 0; i < bsp.nodes.size(); i++ )
            {
                const Node& n = bsp.nodes[ i ];
                if ( n.plane < 0 || size_t( n.plane ) >= bsp.planes.size() ) { out.tree.clear(); break; }
                out.tree[ i ].plane = bsp.planes[ size_t( n.plane ) ];
                out.tree[ i ].children[ 0 ] = child( n.children[ 0 ] );
                out.tree[ i ].children[ 1 ] = child( n.children[ 1 ] );
            }
            if ( !out.tree.empty() && head != 0 ) std::swap( out.tree[ 0 ], out.tree[ size_t( head ) ] );
            if ( head != 0 )
                for ( TreeNode& t : out.tree )
                    for ( int32_t& c : t.children ) if ( c == 0 || c == head ) c = c == 0 ? int32_t( head ) : 0;
        }

        // 1. World brushes.
        if ( !addBrushes( bsp.modelBrushes[ 0 ], nullptr, out.solids, out.mesh, true ) ) { error = "cancelled"; return false; }
        progress( 0.4f );

        // 2. Brush entities: static walls go into the world at their placement; moving ones
        //    keep their own geometry for the instancing at runtime.
        out.models.resize( bsp.models.size() );
        for ( const BrushEntity& e : bsp.brushEntities )
        {
            if ( Cancelled( in ) ) { error = "cancelled"; return false; }
            if ( e.model <= 0 || e.model >= int( bsp.modelBrushes.size() ) ) continue;
            // A func_brush the map turns on and off (and solid only while on) and shaped like a door
            // leaf is a door, like a func_wall_toggle: no wall in the sound map, its state comes from
            // the server (round 12; beta4 baked it as a wall for good, so a shutter of this kind
            // never opened). A thick one stays a wall: only a leaf can shut a doorway (the rule of
            // soundmap::DoorLeafAxis: at most 0.35 of its middle side thick, or 24 units).
            bool toggledBrush = e.classname == "func_brush" && e.toggled && e.solidity == 0 && size_t( e.model ) < bsp.models.size();
            if ( toggledBrush )
            {
                const Vec3 d = bsp.models[ size_t( e.model ) ].maxs - bsp.models[ size_t( e.model ) ].mins;
                float s[ 3 ] = { d.x, d.y, d.z };
                std::sort( s, s + 3 );
                toggledBrush = s[ 1 ] >= 32.0f && s[ 0 ] <= std::max( 0.35f * s[ 1 ], 24.0f );
            }
            if ( IsStaticBrushClass( e.classname ) && !( e.classname == "func_brush" && ( e.solidity == 1 || toggledBrush ) ) )
            {
                const Transform t = Transform::FromAngles( e.origin, e.angles );
                addBrushes( bsp.modelBrushes[ size_t( e.model ) ], &t, out.solids, out.mesh, true );
                out.stats.staticEntities++;
            }
            else if ( ( IsDynamicBrushClass( e.classname ) || toggledBrush ) && out.models[ size_t( e.model ) ].solids.empty() )
            {
                ModelGeometry& g = out.models[ size_t( e.model ) ];
                addBrushes( bsp.modelBrushes[ size_t( e.model ) ], nullptr, g.solids, g.mesh, false );
                if ( g.solids.empty() ) continue;
                std::vector<Vec3> mins, maxs;
                for ( const ConvexSolid& s : g.solids ) { mins.push_back( s.mins ); maxs.push_back( s.maxs ); }
                g.bvh.Build( mins, maxs );
                out.dynamicModelIndices.push_back( e.model );
                out.stats.dynamicModels++;
            }
        }
        progress( 0.5f );

        // 3. Displacements: open surfaces, wound to face the same way as their base face.
        for ( const DispInfo& d : bsp.dispInfos )
        {
            if ( Cancelled( in ) ) { error = "cancelled"; return false; }
            if ( d.mapFace < 0 || d.mapFace >= int( bsp.faces.size() ) || d.power < 2 || d.power > 4 ) continue;
            const Face& f = bsp.faces[ size_t( d.mapFace ) ];
            if ( f.numEdges != 4 ) continue;
            Vec3 corners[ 4 ];
            bool ok = true;
            for ( int i = 0; i < 4 && ok; i++ )
            {
                const size_t se = size_t( f.firstEdge + i );
                if ( se >= bsp.surfEdges.size() ) { ok = false; break; }
                const int e = bsp.surfEdges[ se ];
                const size_t ei = size_t( e >= 0 ? e : -e );
                if ( ei >= bsp.edges.size() ) { ok = false; break; }
                const uint16_t vi = e >= 0 ? bsp.edges[ ei ][ 0 ] : bsp.edges[ ei ][ 1 ];
                if ( vi >= bsp.vertices.size() ) { ok = false; break; }
                corners[ i ] = bsp.vertices[ vi ];
            }
            if ( !ok ) continue;
            int start = 0;
            float bestDist = kHuge;
            for ( int i = 0; i < 4; i++ )
            {
                const Vec3 dv = corners[ i ] - d.start;
                const float dd = Dot( dv, dv );
                if ( dd < bestDist ) { bestDist = dd; start = i; }
            }
            const Vec3 p0 = corners[ start ], p1 = corners[ ( start + 1 ) % 4 ], p2 = corners[ ( start + 2 ) % 4 ], p3 = corners[ ( start + 3 ) % 4 ];
            const int n = ( 1 << d.power ) + 1;
            if ( d.vertStart < 0 || size_t( d.vertStart ) + size_t( n * n ) > bsp.dispVerts.size() ) continue;

            std::vector<Vec3> grid( size_t( n * n ) );
            for ( int y = 0; y < n; y++ )
            {
                const float fy = float( y ) / float( n - 1 );
                const Vec3 a = p0 + ( p1 - p0 ) * fy;
                const Vec3 b = p3 + ( p2 - p3 ) * fy;
                for ( int x = 0; x < n; x++ )
                {
                    const float fx = float( x ) / float( n - 1 );
                    const DispVert& dv = bsp.dispVerts[ size_t( d.vertStart + y * n + x ) ];
                    grid[ size_t( y * n + x ) ] = a + ( b - a ) * fx + dv.vec * dv.dist;
                }
            }

            // Which way the base face points: its first three corners (Source winds faces clockwise).
            const Vec3 faceNormal = CrossF( corners[ 2 ] - corners[ 0 ], corners[ 1 ] - corners[ 0 ] );
            const int surface = out.SurfaceId( [ & ]() -> std::string
            {
                if ( f.texinfo < 0 || f.texinfo >= int( bsp.texinfo.size() ) ) return "TOOLS/TOOLSNODRAW";
                BrushSide fake;
                fake.texinfo = int16_t( f.texinfo );
                const std::string& t = bsp.SideTexture( fake );
                return t.empty() ? std::string( "TOOLS/TOOLSNODRAW" ) : t;
            }() );
            for ( int y = 0; y + 1 < n; y++ )
            {
                for ( int x = 0; x + 1 < n; x++ )
                {
                    const Vec3 a = grid[ size_t( y * n + x ) ], b = grid[ size_t( y * n + x + 1 ) ];
                    const Vec3 c = grid[ size_t( ( y + 1 ) * n + x + 1 ) ], e = grid[ size_t( ( y + 1 ) * n + x ) ];
                    // Source alternates the diagonal by vertex index, as its collision does.
                    const bool odd = ( ( y * n + x ) % 2 ) == 1;
                    const std::array<std::array<Vec3, 3>, 2> tris = odd
                        ? std::array<std::array<Vec3, 3>, 2>{ std::array<Vec3, 3>{ a, e, b }, std::array<Vec3, 3>{ b, e, c } }
                        : std::array<std::array<Vec3, 3>, 2>{ std::array<Vec3, 3>{ a, e, c }, std::array<Vec3, 3>{ a, c, b } };
                    for ( const auto& tri : tris )
                    {
                        std::vector<Vec3> poly( tri.begin(), tri.end() );
                        if ( Dot( CrossF( poly[ 1 ] - poly[ 0 ], poly[ 2 ] - poly[ 0 ] ), faceNormal ) < 0.0f ) std::swap( poly[ 1 ], poly[ 2 ] );
                        out.terrain.AddPolygon( poly, surface );
                    }
                }
            }
            out.stats.displacements++;
        }
        out.mesh.Append( out.terrain, nullptr );
        progress( 0.6f );

        // 4. Static props: collision hulls placed at each prop.
        for ( size_t i = 0; i < bsp.props.size(); i++ )
        {
            if ( ( i & 63 ) == 0 )
            {
                if ( Cancelled( in ) ) { error = "cancelled"; return false; }
                progress( 0.6f + 0.35f * float( i ) / float( std::max<size_t>( 1, bsp.props.size() ) ) );
            }
            const StaticProp& p = bsp.props[ i ];
            if ( p.solid == 0 ) { out.stats.propsSkipped++; continue; }   // SOLID_NONE: foliage, decor
            const auto it = in.propModels.find( bsp.propModels[ size_t( p.model ) ] );
            if ( it == in.propModels.end() || it->second.hulls.empty() ) { out.stats.propsMissing++; continue; }
            const Transform t = Transform::FromAngles( p.origin, p.angles );
            const int surface = out.SurfaceId( "prop:" + it->second.surface );
            Vec3 lo{ 1e30f, 1e30f, 1e30f }, hi{ -1e30f, -1e30f, -1e30f };   // the model's own box
            for ( const auto& hull : it->second.hulls )
                for ( const Vec3& v : hull )
                {
                    lo = { std::min( lo.x, v.x ), std::min( lo.y, v.y ), std::min( lo.z, v.z ) };
                    hi = { std::max( hi.x, v.x ), std::max( hi.y, v.y ), std::max( hi.z, v.z ) };
                }
            const bool thing = std::max( hi.x - lo.x, hi.y - lo.y ) < 240.0f && hi.z - lo.z < 120.0f;
            for ( const auto& hull : it->second.hulls )
            {
                std::vector<Vec3> world( hull.size() );
                for ( size_t v = 0; v < hull.size(); v++ ) world[ v ] = t.Apply( hull[ v ] );
                ConvexSolid solid;
                if ( !SolidFromHull( world, surface, solid ) ) continue;
                solid.thing = thing;
                for ( size_t v = 0; v + 2 < world.size(); v += 3 )
                {
                    std::vector<Vec3> tri{ world[ v ], world[ v + 1 ], world[ v + 2 ] };
                    const Vec3 c = ( solid.mins + solid.maxs ) * 0.5f;
                    if ( Dot( CrossF( tri[ 1 ] - tri[ 0 ], tri[ 2 ] - tri[ 0 ] ), tri[ 0 ] - c ) < 0.0f ) std::swap( tri[ 1 ], tri[ 2 ] );
                    out.mesh.AddPolygon( tri, surface );
                }
                out.solids.push_back( std::move( solid ) );
            }
            out.stats.propsPlaced++;
        }

        // 5. Acceleration structures.
        {
            std::vector<Vec3> mins, maxs;
            for ( const ConvexSolid& s : out.solids ) { mins.push_back( s.mins ); maxs.push_back( s.maxs ); }
            out.solidBvh.Build( mins, maxs );
            mins.clear();
            maxs.clear();
            for ( const auto& tri : out.terrain.triangles )
            {
                Vec3 lo{ kHuge, kHuge, kHuge }, hi{ -kHuge, -kHuge, -kHuge };
                for ( int k = 0; k < 3; k++ ) Grow( lo, hi, out.terrain.vertices[ size_t( tri[ size_t( k ) ] ) ] );
                mins.push_back( lo );
                maxs.push_back( hi );
            }
            out.terrainBvh.Build( mins, maxs );
        }
        out.stats.triangles = int( out.mesh.triangles.size() );
        out.surfaceMaterial.assign( out.surfaces.size(), 0 );
        progress( 1.0f );
        return true;
    }
}
