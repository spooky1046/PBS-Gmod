#include "way_round.h"

#include "../geometry/world.h"
#include "../soundmap/sound_map.h"

#include <algorithm>
#include <cmath>

namespace pbs::way
{
    namespace
    {
        constexpr float kEndSlack = 0.999f;      // hits at the very end of a ray don't count
        constexpr int kMostCubes = 40000;        // looked at in one search
        constexpr float kFine = 16.0f, kWide = 32.0f;   // units from cube to cube: indoors, under the sky
        // How much the way left counts against the way behind: the search goes for the end, over 3 to 8
        // times fewer cubes, and the ways come out 0.3 % longer (measured on four maps).
        constexpr float kGreed = 1.3f;

        float Length( Vec3 v ) { return std::sqrt( Dot( v, v ) ); }

        // The 26 cubes round one, and which of the 27 must be air to go there: all in the box the
        // step spans, so that it doesn't cut a wall's corner.
        struct Step { int x, y, z; float length; uint32_t needs; };
        const std::vector<Step>& Steps()
        {
            static const std::vector<Step> steps = []
            {
                std::vector<Step> out;
                for ( int z = -1; z <= 1; z++ )
                    for ( int y = -1; y <= 1; y++ )
                        for ( int x = -1; x <= 1; x++ )
                        {
                            if ( !x && !y && !z ) continue;
                            uint32_t needs = 0;
                            for ( int c = std::min( z, 0 ); c <= std::max( z, 0 ); c++ )
                                for ( int b = std::min( y, 0 ); b <= std::max( y, 0 ); b++ )
                                    for ( int a = std::min( x, 0 ); a <= std::max( x, 0 ); a++ ) needs |= 1u << ( ( c + 1 ) * 9 + ( b + 1 ) * 3 + a + 1 );
                            out.push_back( { x, y, z, std::sqrt( float( x * x + y * y + z * z ) ), needs } );
                        }
                return out;
            }();
            return steps;
        }

        uint64_t Key( int x, int y, int z ) { return uint64_t( uint32_t( x ) ) | uint64_t( uint32_t( y ) ) << 21 | uint64_t( uint32_t( z ) ) << 42; }
        int KeyX( uint64_t k ) { return int( k & 0x1FFFFF ); }
        int KeyY( uint64_t k ) { return int( k >> 21 & 0x1FFFFF ); }
        int KeyZ( uint64_t k ) { return int( k >> 42 & 0x1FFFFF ); }

        // The shortest way between two cubes with nothing in between, by such steps.
        float Left( int dx, int dy, int dz )
        {
            float a = float( std::abs( dx ) ), b = float( std::abs( dy ) ), c = float( std::abs( dz ) );
            if ( a < b ) std::swap( a, b );
            if ( b < c ) std::swap( b, c );
            if ( a < b ) std::swap( a, b );
            return a + 0.41421356f * b + 0.31783725f * c;
        }
    }

    bool Search::Clear( const geo::World& world, Vec3 a, Vec3 b )
    {
        m_rays++;
        return !world.Blocked( a, b, kEndSlack );
    }

    int Search::Put( uint64_t key )
    {
        const size_t mask = m_table.size() - 1;
        size_t at = size_t( ( key * 0x9E3779B97F4A7C15ull ) >> 40 ) & mask;
        while ( m_table[ at ] >= 0 )
        {
            if ( m_nodes[ size_t( m_table[ at ] ) ].key == key ) return m_table[ at ];
            at = ( at + 1 ) & mask;
        }
        m_table[ at ] = int( m_nodes.size() );
        m_used.push_back( uint32_t( at ) );
        m_nodes.push_back( { key, 1e30f, -1 } );
        m_done.push_back( 0 );
        return m_table[ at ];
    }

    End Search::Cubewise( const geo::World& world, const soundmap::SoundMap& map, int region, int step, Vec3 from, Vec3 to, float most )
    {
        m_path.clear();
        m_nodes.clear();
        m_done.clear();
        m_open.clear();
        if ( m_table.empty() ) m_table.assign( 1u << 18, -1 );   // the cubes beside the ones looked at are in it too
        for ( const uint32_t u : m_used ) m_table[ u ] = -1;
        m_used.clear();

        const int space = map.regions[ size_t( region ) ].space;
        int lastId = 0;
        bool lastIn = false;
        // Air of this room, by the map's own cubes.
        const auto air = [ & ]( int x, int y, int z )
        {
            const int id = map.VoxelRegion( x, y, z );
            if ( id == 0 ) return false;
            if ( id != lastId )
            {
                lastId = id;
                lastIn = id - 1 == region || ( space >= 0 && map.regions[ size_t( id - 1 ) ].space == space );
            }
            return lastIn;
        };
        const float unit = map.voxel * float( step );
        const int half = step / 2;
        const auto middle = [ & ]( uint64_t k )
        {
            return map.origin + Vec3{ float( KeyX( k ) * step + half ) + 0.5f, float( KeyY( k ) * step + half ) + 0.5f, float( KeyZ( k ) * step + half ) + 0.5f } * map.voxel;
        };
        // The nearest cube round a place that it sees.
        const auto seen = [ & ]( Vec3 p, uint64_t& key )
        {
            const Vec3 q = ( p - map.origin ) * ( 1.0f / unit );
            const int cx = int( std::floor( q.x ) ), cy = int( std::floor( q.y ) ), cz = int( std::floor( q.z ) );
            struct Close { float d; uint64_t key; };
            Close close[ 125 ];
            int count = 0;
            for ( int z = std::max( 0, cz - 2 ); z <= cz + 2; z++ )
                for ( int y = std::max( 0, cy - 2 ); y <= cy + 2; y++ )
                    for ( int x = std::max( 0, cx - 2 ); x <= cx + 2; x++ )
                        if ( air( x * step + half, y * step + half, z * step + half ) )
                        {
                            const uint64_t k = Key( x, y, z );
                            close[ count++ ] = { Length( middle( k ) - p ), k };
                        }
            std::sort( close, close + count, []( const Close& a, const Close& b ) { return a.d < b.d; } );
            for ( int i = 0; i < count; i++ )
                if ( Clear( world, p, middle( close[ i ].key ) ) ) { key = close[ i ].key; return true; }
            return false;
        };
        uint64_t start = 0, goal = 0;
        // In a nook narrower than a cube (under a shelf, between a crate and a wall) it may see none: then
        // from a place a little way out of it.
        const auto beside = [ & ]( Vec3 p, uint64_t& key, Vec3& out )
        {
            out = p;
            if ( seen( p, key ) ) return true;
            float best = 1e30f;
            for ( int i = 0; i < 26; i++ )
            {
                const Step& go = Steps()[ size_t( i ) ];
                const Vec3 far_ = p + Vec3{ float( go.x ), float( go.y ), float( go.z ) } * ( 96.0f / go.length );
                m_rays++;
                const float free = world.FirstHit( p, far_ ) * 96.0f - 4.0f;
                for ( const float d : { 24.0f, 48.0f, 92.0f } )
                {
                    if ( d > free ) break;
                    const Vec3 q = p + ( far_ - p ) * ( d / 96.0f );
                    uint64_t k = 0;
                    if ( d >= best || !seen( q, k ) ) continue;
                    best = d;
                    key = k;
                    out = q;
                }
            }
            return best < 1e29f;
        };
        Vec3 first, last;
        if ( !beside( from, start, first ) || !beside( to, goal, last ) ) return End::Shut;
        const int gx = KeyX( goal ), gy = KeyY( goal ), gz = KeyZ( goal );
        const auto left = [ & ]( uint64_t k ) { return Left( KeyX( k ) - gx, KeyY( k ) - gy, KeyZ( k ) - gz ); };
        const auto after = []( const Item& a, const Item& b ) { return a.whole > b.whole || ( a.whole == b.whole && a.left > b.left ); };
        const float mostSteps = most / unit;
        bool cut = false;

        const int s = Put( start );
        m_nodes[ size_t( s ) ].way = 0.0f;
        m_open.push_back( { left( start ), left( start ), s } );
        int found = -1;
        while ( !m_open.empty() )
        {
            std::pop_heap( m_open.begin(), m_open.end(), after );
            const int at = m_open.back().node;
            m_open.pop_back();
            if ( m_done[ size_t( at ) ] ) continue;
            m_done[ size_t( at ) ] = 1;
            const Node here = m_nodes[ size_t( at ) ];
            if ( here.key == goal ) { found = at; break; }
            if ( ++m_cubes > kMostCubes || m_nodes.size() > m_table.size() / 2 ) return End::GaveUp;
            const int x = KeyX( here.key ), y = KeyY( here.key ), z = KeyZ( here.key );
            uint32_t open = 1u << 13;
            for ( int c = -1, bit = 0; c <= 1; c++ )
                for ( int b = -1; b <= 1; b++ )
                    for ( int a = -1; a <= 1; a++, bit++ )
                        if ( bit != 13 && air( ( x + a ) * step + half, ( y + b ) * step + half, ( z + c ) * step + half ) ) open |= 1u << bit;
            for ( const Step& go : Steps() )
            {
                if ( ( open & go.needs ) != go.needs ) continue;
                // Between two middles, the cubes passed over.
                bool through = true;
                for ( int i = 1; i < step && through; i++ ) through = air( x * step + half + go.x * i, y * step + half + go.y * i, z * step + half + go.z * i );
                if ( !through ) continue;
                const uint64_t key = Key( x + go.x, y + go.y, z + go.z );
                const float way = here.way + go.length, rest = left( key );
                if ( way + rest > mostSteps ) { cut = true; continue; }
                const int n = Put( key );
                if ( m_done[ size_t( n ) ] || way >= m_nodes[ size_t( n ) ].way - 1e-4f ) continue;
                m_nodes[ size_t( n ) ].way = way;
                m_nodes[ size_t( n ) ].before = at;
                m_open.push_back( { way + kGreed * rest, rest, n } );
                std::push_heap( m_open.begin(), m_open.end(), after );
            }
        }
        if ( found < 0 ) return cut ? End::TooLong : End::Shut;
        m_path.push_back( to );
        if ( Length( last - to ) > 1.0f ) m_path.push_back( last );
        for ( int i = found; i >= 0; i = m_nodes[ size_t( i ) ].before ) m_path.push_back( middle( m_nodes[ size_t( i ) ].key ) );
        if ( Length( first - from ) > 1.0f ) m_path.push_back( first );
        m_path.push_back( from );
        std::reverse( m_path.begin(), m_path.end() );
        return End::Found;
    }

    // From the cubes to a string: past each place straight on to the furthest one it still sees, then
    // every corner in turn drawn in until it lies against an edge.
    void Search::Pull( const geo::World& world, std::vector<Vec3>& string )
    {
        const auto clear = [ & ]( Vec3 a, Vec3 b ) { return Clear( world, a, b ); };
        const std::vector<Vec3>& p = m_path;
        string.assign( 1, p.front() );
        for ( size_t i = 0; i + 1 < p.size(); )
        {
            if ( clear( p[ i ], p.back() ) ) break;
            size_t seen = i + 1, step = 1, lost = p.size() - 1;
            while ( seen + step < p.size() - 1 )
            {
                if ( !clear( p[ i ], p[ seen + step ] ) ) { lost = seen + step; break; }
                seen += step;
                step *= 2;
            }
            while ( lost - seen > 1 )
            {
                const size_t mid = ( seen + lost ) / 2;
                if ( clear( p[ i ], p[ mid ] ) ) seen = mid; else lost = mid;
            }
            string.push_back( p[ seen ] );
            i = seen;
        }
        string.push_back( p.back() );

        // As far along a leg as it can go (0: at c, 1: at the leg's other end) while the way stays open.
        const auto furthest = [ & ]( float length, const auto& open )
        {
            float lo = 0.0f, hi = 1.0f;
            for ( float left = length; left > 2.0f; left *= 0.5f )
            {
                const float mid = 0.5f * ( lo + hi );
                if ( open( mid ) ) lo = mid; else hi = mid;
            }
            return lo;
        };
        const auto whole = []( Vec3 a, Vec3 c, Vec3 b ) { return Length( c - a ) + Length( b - c ); };
        for ( int round = 0; round < 6; round++ )
        {
            bool moved = false;
            for ( size_t i = 1; i + 1 < string.size(); i++ )
            {
                const Vec3 a = string[ i - 1 ], b = string[ i + 1 ];
                Vec3 c = string[ i ];
                if ( clear( a, b ) )
                {
                    string.erase( string.begin() + std::ptrdiff_t( i-- ) );
                    moved = true;
                    continue;
                }
                const float before = whole( a, c, b );
                // Back along either leg to where the other side just comes into view.
                const float ta = furthest( Length( c - a ), [ & ]( float t ) { return clear( c + ( a - c ) * t, b ); } );
                const float tb = furthest( Length( c - b ), [ & ]( float t ) { return clear( a, c + ( b - c ) * t ); } );
                const Vec3 ca = c + ( a - c ) * ta, cb = c + ( b - c ) * tb;
                c = whole( a, ca, b ) <= whole( a, cb, b ) ? ca : cb;
                // Along the edge it lies on: sideways out of the plane of its legs.
                const Vec3 u = a - c, v = b - c;
                Vec3 side{ u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x };
                const float wide = Length( side );
                if ( wide > 1e-3f )
                {
                    side = side * ( 1.0f / wide );
                    for ( float d = 64.0f; d > 6.0f; d *= 0.5f )
                        for ( const float way : { d, -d } )
                        {
                            const Vec3 x = c + side * way;
                            if ( whole( a, x, b ) < whole( a, c, b ) - 0.5f && clear( a, x ) && clear( x, b ) ) { c = x; break; }
                        }
                }
                string[ i ] = c;
                // Two corners where the way wraps round something wide.
                const float la = Length( a - c ), lb = Length( b - c ), most = std::min( la, lb );
                if ( most > 24.0f )
                {
                    const Vec3 ua = ( a - c ) * ( 1.0f / la ), ub = ( b - c ) * ( 1.0f / lb );
                    const float t = furthest( most, [ & ]( float f ) { return clear( c + ua * ( most * f ), c + ub * ( most * f ) ); } ) * most;
                    const Vec3 x = c + ua * t, y = c + ub * t;
                    if ( 2.0f * t - Length( y - x ) > 4.0f )
                    {
                        string[ i ] = x;
                        string.insert( string.begin() + std::ptrdiff_t( i ) + 1, y );
                        i++;
                        moved = true;
                    }
                }
                if ( before - whole( a, c, b ) > 1.0f ) moved = true;
            }
            if ( !moved ) break;
        }
    }

    End Search::Find( const geo::World& world, const soundmap::SoundMap& map, int region, Vec3 from, Vec3 to, float detour, std::vector<Vec3>& corners )
    {
        corners.clear();
        m_cubes = m_rays = 0;
        if ( Clear( world, from, to ) ) return End::Straight;
        if ( region < 0 || size_t( region ) >= map.regions.size() || map.voxel <= 0.0f ) return End::Shut;
        const float most = Length( to - from ) + detour;
        const auto stepOf = [ & ]( float units ) { return std::max( 1, int( units / map.voxel + 0.01f ) ); };
        const int fine = stepOf( kFine ), wide = stepOf( kWide );
        // Steps make a way up to an eighth longer than the string.
        End end = End::Shut;
        if ( map.regions[ size_t( region ) ].skyFraction > 0.1f && wide > fine ) end = Cubewise( world, map, region, wide, from, to, most * 1.13f );
        // A gap one cube wide falls between the wide steps, whatever else there was to walk.
        if ( end == End::Shut || end == End::TooLong ) end = Cubewise( world, map, region, fine, from, to, most * 1.13f );
        if ( end != End::Found ) return end;
        std::vector<Vec3> string;
        Pull( world, string );
        float length = 0.0f;
        for ( size_t i = 1; i < string.size(); i++ ) length += Length( string[ i ] - string[ i - 1 ] );
        m_units = length;
        if ( length > most ) return End::TooLong;
        // A little out into the open, so that they stay in sight while either end moves.
        for ( size_t i = 1; i + 1 < string.size(); i++ )
        {
            const Vec3 at = string[ i ], u = string[ i - 1 ] - at, v = string[ i + 1 ] - at;
            const float lu = Length( u ), lv = Length( v );
            Vec3 put = at;
            if ( lu > 1.0f && lv > 1.0f )
            {
                const Vec3 in = u * ( 1.0f / lu ) + v * ( 1.0f / lv );
                const float l = Length( in );
                for ( float d = 16.0f; l > 1e-3f && d > 1.0f; d *= 0.5f )
                {
                    const Vec3 out = at - in * ( d / l );
                    if ( Clear( world, string[ i - 1 ], out ) && Clear( world, out, string[ i + 1 ] ) ) { put = out; break; }
                }
            }
            string[ i ] = put;
            corners.push_back( put );
        }
        return corners.empty() ? End::Straight : End::Found;
    }
}
