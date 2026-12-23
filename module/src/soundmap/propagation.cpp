#include "propagation.h"

#include "../engine/coords.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <queue>

namespace pbs::soundmap
{
    namespace
    {
        constexpr float kPi = 3.14159265f;

        float Length( Vec3 v ) { return std::sqrt( Dot( v, v ) ); }

        // The point of a portal's opening where a straight line from a to b crosses it, kept a
        // little inside the opening; `clamped` when the line misses the opening and the way has to
        // bend round its edge.
        Vec3 Through( const Portal& p, Vec3 a, Vec3 b, bool& clamped )
        {
            const Vec3 d = b - a;
            const float denom = Dot( d, p.normal );
            Vec3 x;
            if ( std::fabs( denom ) > 1e-4f )
            {
                const float t = std::clamp( Dot( p.center - a, p.normal ) / denom, 0.0f, 1.0f );
                x = a + d * t;
            }
            else
            {
                x = ( a + b ) * 0.5f;
            }
            // In the opening's own axes.
            const Vec3 rel = x - p.center;
            const float halfU = std::max( 0.0f, p.width * 0.5f - 8.0f ), halfV = std::max( 0.0f, p.height * 0.5f - 8.0f );
            const float u = Dot( rel, p.axisU ), v = Dot( rel, p.axisV );
            const float cu = std::clamp( u, -halfU, halfU ), cv = std::clamp( v, -halfV, halfV );
            const float off = Dot( rel, p.normal );
            clamped = std::fabs( cu - u ) > 1.0f || std::fabs( cv - v ) > 1.0f || std::fabs( off ) > 1.0f;
            return p.center + p.axisU * cu + p.axisV * cv;
        }

        // Loss of a bend at an opening, dB: diffraction round its edge from the extra length of the
        // bend (Maekawa), but at most a few dB per 90 degrees of turn (3 / 6 / 12 dB per band, plan
        // section 4): an edge alone gives 17 to 25 dB even through a doorway, while real walls
        // also reflect sound round corners and through doorways (in-engine test: a doorway
        // barely leaned, a corridor corner lost 19 dB). Per-turn values: hypothesis, to tune by
        // ear (milestone 7).
        float BendLoss( float excessUnits, float turnDegrees, int band )
        {
            if ( excessUnits <= 0.0f ) return 0.0f;
            constexpr float kCap[ 3 ] = { 25.0f, 30.0f, 35.0f };
            const float lambda = kSpeedOfSound / kBandHz[ band ];
            const float n = 2.0f * excessUnits * kMetresPerUnit / lambda;
            const float edge = std::min( kCap[ band ], 10.0f * std::log10( 1.0f + 20.0f * n ) );
            return std::min( edge, TurnLossCapDb( turnDegrees, band ) );
        }
    }

    float OutdoorEdgeDb( float excessMetres, int band )
    {
        const float n = 2.0f * std::max( 0.0f, excessMetres ) * kBandHz[ band ] / kSpeedOfSound;
        return std::min( kOutdoorEdgeDb[ band ], 10.0f * std::log10( 1.0f + 20.0f * n ) );
    }

    std::vector<float> OutdoorPlaces( const SoundMap& map )
    {
        const size_t n = map.regions.size();
        const auto weight = []( float open ) { return std::clamp( ( open - 0.1f ) / 0.3f, 0.0f, 1.0f ); };
        const auto spaceOf = [ & ]( int r ) { const int space = map.regions[ size_t( r ) ].space; return size_t( space >= 0 && size_t( space ) < n ? space : r ); };
        struct Space { float boundary = 0.0f, open = 0.0f, area = 0.0f, outside = 0.0f; };
        std::vector<Space> spaces( n );
        for ( size_t r = 0; r < n; r++ )
        {
            Space& s = spaces[ spaceOf( int( r ) ) ];
            s.boundary += map.regions[ r ].surface + map.regions[ r ].openings;
            s.open += map.regions[ r ].openings;
        }
        for ( const Portal& p : map.portals )
        {
            const size_t a = spaceOf( p.a ), b = spaceOf( p.b );
            if ( a == b ) continue;
            spaces[ a ].area += p.area;
            spaces[ b ].area += p.area;
            spaces[ a ].outside += p.area * weight( map.regions[ size_t( p.b ) ].skyFraction );
            spaces[ b ].outside += p.area * weight( map.regions[ size_t( p.a ) ].skyFraction );
        }
        std::vector<float> out( n );
        for ( size_t r = 0; r < n; r++ )
        {
            const Space& s = spaces[ spaceOf( int( r ) ) ];
            const float sky = map.regions[ r ].skyFraction, open = s.boundary > 0.0f ? std::max( 0.0f, s.open / s.boundary - sky ) : 0.0f;
            out[ r ] = weight( sky + ( s.area > 0.0f ? open * s.outside / s.area : 0.0f ) );
        }
        return out;
    }

    void Propagator::Turn( const Portal& p, float excessUnits, float degrees, float out[ 3 ], float outdoor[ 3 ] ) const
    {
        const float open = farCorners <= 0.0f ? 0.0f : farCorners * std::min( Outdoors( p.a ), Outdoors( p.b ) );
        for ( int band = 0; band < 3; band++ )
        {
            out[ band ] = ( 1.0f - open ) * BendLoss( excessUnits, degrees, band );
            outdoor[ band ] = open > 0.0f ? open * OutdoorEdgeDb( excessUnits * kMetresPerUnit, band ) : 0.0f;
        }
    }

    Propagator::Propagator( const SoundMap& map ) : m_map( map )
    {
        const size_t n = map.regions.size();
        m_absorption.resize( n * 3 );
        m_cellAbsorption.resize( n * 3 );
        // A cell's own absorption, and its acoustic space's (round 11, A1): a hallway's stretches
        // are one space, so a sound in one of them fills the whole hallway, damped by all its walls.
        std::vector<float> space( n * 3, 0.0f );
        for ( size_t r = 0; r < n; r++ )
        {
            const Region& g = map.regions[ r ];
            for ( int b = 0; b < 3; b++ )
            {
                // (The air in it too, as in its ring time: a big hall's highs are gone before they fill it.)
                const float own = g.surface * g.absorption[ b ] + g.openings + 4.0f * kAirEnergyPerMetre[ b ] * g.volume;
                m_cellAbsorption[ r * 3 + size_t( b ) ] = std::max( 0.5f, own );
                if ( g.space >= 0 && size_t( g.space ) < n ) space[ size_t( g.space ) * 3 + size_t( b ) ] += own;
            }
        }
        for ( size_t r = 0; r < n; r++ )
        {
            const Region& g = map.regions[ r ];
            for ( int b = 0; b < 3; b++ )
                m_absorption[ r * 3 + size_t( b ) ] = g.space >= 0 && size_t( g.space ) < n ? std::max( 0.5f, space[ size_t( g.space ) * 3 + size_t( b ) ] ) : m_cellAbsorption[ r * 3 + size_t( b ) ];
        }
        m_doorOpen.assign( map.doors.size(), 1.0f );
        m_outdoors = OutdoorPlaces( map );
        BuildDucts();
        m_exits.resize( n );
        for ( size_t i = 0; i < map.portals.size(); i++ )
        {
            const Portal& p = map.portals[ i ];
            if ( Internal( p ) || IsDuct( p.a ) || IsDuct( p.b ) ) continue;
            for ( int side : { p.a, p.b } )
                if ( const int of = map.regions[ size_t( side ) ].space; of >= 0 && size_t( of ) < n ) m_exits[ size_t( of ) ].push_back( int( i ) );
        }
    }

    //
    // Ducts (round 12, corners.md F8).
    //

    float DuctSpread( const DuctLegSpread* legs, int count )
    {
        float spread = 0.0f, rate = 1.0f, r0 = 0.0f;
        bool inDuct = false;
        for ( int i = 0; i < count; i++ )
        {
            const DuctLegSpread& g = legs[ i ];
            if ( g.r0 > 0.0f )
            {
                // A source in it starts r0 away; from the open, the mouth takes what reaches it.
                if ( !inDuct ) spread = std::max( spread, g.r0 );
                inDuct = true;
                r0 = g.r0;
                continue;
            }
            // Out of a mouth: it spreads again from there, at the rate of what came out.
            if ( inDuct ) { rate = spread / std::max( 1e-3f, r0 ); inDuct = false; }
            spread += rate * g.length;
        }
        return spread;
    }

    void Propagator::BuildDucts()
    {
        m_ductOf.assign( m_map.regions.size(), -1 );
        const float v = m_map.voxel;
        if ( v <= 0.0f ) return;
        std::vector<Duct> ducts;
        constexpr int kSteps[ 26 ][ 4 ] = {   // dx, dy, dz, chamfer weight (thirds of a voxel)
            { 1, 0, 0, 3 }, { -1, 0, 0, 3 }, { 0, 1, 0, 3 }, { 0, -1, 0, 3 }, { 0, 0, 1, 3 }, { 0, 0, -1, 3 },
            { 1, 1, 0, 4 }, { 1, -1, 0, 4 }, { -1, 1, 0, 4 }, { -1, -1, 0, 4 }, { 1, 0, 1, 4 }, { 1, 0, -1, 4 },
            { -1, 0, 1, 4 }, { -1, 0, -1, 4 }, { 0, 1, 1, 4 }, { 0, 1, -1, 4 }, { 0, -1, 1, 4 }, { 0, -1, -1, 4 },
            { 1, 1, 1, 5 }, { 1, 1, -1, 5 }, { 1, -1, 1, 5 }, { 1, -1, -1, 5 }, { -1, 1, 1, 5 }, { -1, 1, -1, 5 }, { -1, -1, 1, 5 }, { -1, -1, -1, 5 } };
        for ( size_t r = 0; r < m_map.regions.size(); r++ )
        {
            const Region& g = m_map.regions[ r ];
            if ( !g.duct || g.crossSection <= 0.0f || g.portals.empty() ) continue;
            Duct d;
            d.region = int( r );
            d.x0 = int( std::floor( ( g.mins.x - m_map.origin.x ) / v ) ) - 1;
            d.y0 = int( std::floor( ( g.mins.y - m_map.origin.y ) / v ) ) - 1;
            d.z0 = int( std::floor( ( g.mins.z - m_map.origin.z ) / v ) ) - 1;
            d.nx = int( std::ceil( ( g.maxs.x - m_map.origin.x ) / v ) ) + 1 - d.x0;
            d.ny = int( std::ceil( ( g.maxs.y - m_map.origin.y ) / v ) ) + 1 - d.y0;
            d.nz = int( std::ceil( ( g.maxs.z - m_map.origin.z ) / v ) ) + 1 - d.z0;
            if ( d.nx <= 0 || d.ny <= 0 || d.nz <= 0 || int64_t( d.nx ) * d.ny * d.nz > ( int64_t( 1 ) << 22 ) ) continue;   // no duct is that big
            d.cell.assign( size_t( d.nx ) * d.ny * d.nz, -1 );
            for ( int z = 0; z < d.nz; z++ )
                for ( int y = 0; y < d.ny; y++ )
                    for ( int x = 0; x < d.nx; x++ )
                        if ( m_map.VoxelRegion( d.x0 + x, d.y0 + y, d.z0 + z ) == uint16_t( r + 1 ) )
                        {
                            d.cell[ size_t( x ) + size_t( d.nx ) * ( size_t( y ) + size_t( d.ny ) * size_t( z ) ) ] = int32_t( d.voxels.size() );
                            d.voxels.push_back( { d.x0 + x, d.y0 + y, d.z0 + z } );
                        }
            if ( d.voxels.empty() ) continue;
            d.r0 = std::sqrt( g.crossSection / ( 2.0f * kPi ) ) / kMetresPerUnit;
            d.portals = g.portals;
            auto centre = [ & ]( const std::array<int, 3>& c ) { return Vec3{ m_map.origin.x + ( c[ 0 ] + 0.5f ) * v, m_map.origin.y + ( c[ 1 ] + 0.5f ) * v, m_map.origin.z + ( c[ 2 ] + 0.5f ) * v }; };
            for ( int pi : d.portals )
            {
                // The opening's own voxel in the duct: the nearest to its centre.
                const Vec3 pc = pi >= 0 && size_t( pi ) < m_map.portals.size() ? m_map.portals[ size_t( pi ) ].center : g.centroid;
                int best = 0;
                float bestD = 1e30f;
                for ( size_t k = 0; k < d.voxels.size(); k++ )
                {
                    const Vec3 c = centre( d.voxels[ k ] ) - pc;
                    const float dd = Dot( c, c );
                    if ( dd < bestD ) { bestD = dd; best = int( k ); }
                }
                d.anchor.push_back( best );
                // Chamfer distance (3-4-5) through the duct's voxels from it.
                std::vector<uint32_t> field( d.voxels.size(), UINT32_MAX );
                using Item = std::pair<uint32_t, int>;
                std::priority_queue<Item, std::vector<Item>, std::greater<Item>> queue;
                field[ size_t( best ) ] = 0;
                queue.push( { 0u, best } );
                while ( !queue.empty() )
                {
                    const auto [ dist, k ] = queue.top();
                    queue.pop();
                    if ( dist > field[ size_t( k ) ] ) continue;
                    const auto& c = d.voxels[ size_t( k ) ];
                    for ( const auto& s : kSteps )
                    {
                        const int x = c[ 0 ] + s[ 0 ] - d.x0, y = c[ 1 ] + s[ 1 ] - d.y0, z = c[ 2 ] + s[ 2 ] - d.z0;
                        if ( x < 0 || y < 0 || z < 0 || x >= d.nx || y >= d.ny || z >= d.nz ) continue;
                        const int32_t q = d.cell[ size_t( x ) + size_t( d.nx ) * ( size_t( y ) + size_t( d.ny ) * size_t( z ) ) ];
                        if ( q < 0 ) continue;
                        const uint32_t nd = dist + uint32_t( s[ 3 ] );
                        if ( nd < field[ size_t( q ) ] ) { field[ size_t( q ) ] = nd; queue.push( { nd, q } ); }
                    }
                }
                d.field.push_back( std::move( field ) );
            }
            // The legs between its openings, once.
            const size_t np = d.portals.size();
            d.between.resize( np * np );
            for ( size_t i = 0; i < np; i++ )
                for ( size_t j = 0; j < np; j++ )
                    if ( i != j ) d.between[ i * np + j ] = DuctWalk( d, d.anchor[ i ], m_map.portals[ size_t( d.portals[ i ] ) ].center, j );
            m_ductOf[ r ] = int( ducts.size() );
            ducts.push_back( std::move( d ) );
        }
        m_ducts = std::make_shared<const std::vector<Duct>>( std::move( ducts ) );
    }

    int Propagator::DuctVoxel( const Duct& d, Vec3 p ) const
    {
        const float v = m_map.voxel;
        const int x = int( std::floor( ( p.x - m_map.origin.x ) / v ) ) - d.x0, y = int( std::floor( ( p.y - m_map.origin.y ) / v ) ) - d.y0, z = int( std::floor( ( p.z - m_map.origin.z ) / v ) ) - d.z0;
        auto at = [ & ]( int xx, int yy, int zz ) -> int32_t
        {
            if ( xx < 0 || yy < 0 || zz < 0 || xx >= d.nx || yy >= d.ny || zz >= d.nz ) return -1;
            return d.cell[ size_t( xx ) + size_t( d.nx ) * ( size_t( yy ) + size_t( d.ny ) * size_t( zz ) ) ];
        };
        if ( const int32_t k = at( x, y, z ); k >= 0 ) return k;
        // In a wall beside it (RegionAt looks 2 voxels round): the nearest of its voxels.
        int best = -1, bestD = 1 << 30;
        for ( int dz = -2; dz <= 2; dz++ )
            for ( int dy = -2; dy <= 2; dy++ )
                for ( int dx = -2; dx <= 2; dx++ )
                {
                    const int32_t k = at( x + dx, y + dy, z + dz );
                    const int dd = dx * dx + dy * dy + dz * dz;
                    if ( k >= 0 && dd < bestD ) { bestD = dd; best = k; }
                }
        return best;
    }

    float Propagator::DuctDistance( const Duct& d, Vec3 from, size_t slot ) const
    {
        const Vec3 target = m_map.portals[ size_t( d.portals[ slot ] ) ].center;
        const int k = DuctVoxel( d, from );
        if ( k < 0 || d.field[ slot ][ size_t( k ) ] == UINT32_MAX ) return Length( target - from );
        const float v = m_map.voxel;
        const auto& c = d.voxels[ size_t( k ) ];
        const Vec3 centre{ m_map.origin.x + ( c[ 0 ] + 0.5f ) * v, m_map.origin.y + ( c[ 1 ] + 0.5f ) * v, m_map.origin.z + ( c[ 2 ] + 0.5f ) * v };
        return float( d.field[ slot ][ size_t( k ) ] ) / 3.0f * v + Length( centre - from );
    }

    Propagator::DuctLeg Propagator::DuctWalk( const Duct& d, int from, Vec3 fromPoint, size_t slot ) const
    {
        DuctLeg leg;
        const std::vector<uint32_t>& field = d.field[ slot ];
        if ( from < 0 || field[ size_t( from ) ] == UINT32_MAX ) return leg;
        const float v = m_map.voxel;
        auto centre = [ & ]( int k ) { const auto& c = d.voxels[ size_t( k ) ]; return Vec3{ m_map.origin.x + ( c[ 0 ] + 0.5f ) * v, m_map.origin.y + ( c[ 1 ] + 0.5f ) * v, m_map.origin.z + ( c[ 2 ] + 0.5f ) * v }; };
        auto cellAt = [ & ]( int x, int y, int z ) -> int32_t
        {
            x -= d.x0; y -= d.y0; z -= d.z0;
            if ( x < 0 || y < 0 || z < 0 || x >= d.nx || y >= d.ny || z >= d.nz ) return -1;
            return d.cell[ size_t( x ) + size_t( d.nx ) * ( size_t( y ) + size_t( d.ny ) * size_t( z ) ) ];
        };
        // Down the field to the opening: the voxels of the shortest way.
        std::vector<Vec3> points{ fromPoint };
        int k = from;
        for ( size_t guard = 0; guard < d.voxels.size() && field[ size_t( k ) ] > 0; guard++ )
        {
            const auto& c = d.voxels[ size_t( k ) ];
            int next = -1;
            uint32_t best = field[ size_t( k ) ];
            for ( int dz = -1; dz <= 1; dz++ )
                for ( int dy = -1; dy <= 1; dy++ )
                    for ( int dx = -1; dx <= 1; dx++ )
                    {
                        const int32_t q = cellAt( c[ 0 ] + dx, c[ 1 ] + dy, c[ 2 ] + dz );
                        if ( q >= 0 && field[ size_t( q ) ] < best ) { best = field[ size_t( q ) ]; next = q; }
                    }
            if ( next < 0 ) break;
            k = next;
            points.push_back( centre( k ) );
        }
        points.push_back( m_map.portals[ size_t( d.portals[ slot ] ) ].center );
        // Pulled tight: from each corner, the farthest point still in sight through the duct (a
        // point counts as inside when its voxel, or one a third of a voxel off along an axis, is the
        // duct's, so a diagonal duct's staircase of voxels is one straight run).
        auto inside = [ & ]( Vec3 p )
        {
            const float o = 0.35f * v;
            const Vec3 offs[ 7 ] = { { 0, 0, 0 }, { o, 0, 0 }, { -o, 0, 0 }, { 0, o, 0 }, { 0, -o, 0 }, { 0, 0, o }, { 0, 0, -o } };
            for ( const Vec3& f : offs )
            {
                const Vec3 q = p + f;
                if ( cellAt( int( std::floor( ( q.x - m_map.origin.x ) / v ) ), int( std::floor( ( q.y - m_map.origin.y ) / v ) ), int( std::floor( ( q.z - m_map.origin.z ) / v ) ) ) >= 0 ) return true;
            }
            return false;
        };
        auto sight = [ & ]( Vec3 a, Vec3 b )
        {
            const float len = Length( b - a );
            const int steps = std::max( 2, int( std::ceil( len / ( 0.5f * v ) ) ) );
            for ( int s = 1; s < steps; s++ )
                if ( !inside( a + ( b - a ) * ( float( s ) / float( steps ) ) ) ) return false;
            return true;
        };
        std::vector<Vec3> line{ points[ 0 ] };
        const size_t last = points.size() - 1;
        for ( size_t i = 0; i < last; )
        {
            size_t lo = i + 1, hi = last;
            if ( !sight( points[ i ], points[ hi ] ) )
            {
                while ( hi - lo > 1 )
                {
                    const size_t mid = ( lo + hi ) / 2;
                    if ( sight( points[ i ], points[ mid ] ) ) lo = mid;
                    else hi = mid;
                }
                hi = lo;
            }
            line.push_back( points[ hi ] );
            i = hi;
        }
        for ( size_t i = 0; i + 1 < line.size(); i++ ) leg.length += Length( line[ i + 1 ] - line[ i ] );
        std::vector<Vec3> dirs;
        for ( size_t i = 0; i + 1 < line.size(); i++ )
        {
            const Vec3 s = line[ i + 1 ] - line[ i ];
            const float l = Length( s );
            if ( l > 1e-3f ) dirs.push_back( s * ( 1.0f / l ) );
        }
        if ( dirs.empty() ) return leg;
        for ( size_t i = 0; i + 1 < dirs.size(); i++ )
        {
            const float turn = std::acos( std::clamp( Dot( dirs[ i ], dirs[ i + 1 ] ), -1.0f, 1.0f ) ) * 57.29578f;
            if ( turn >= 10.0f ) leg.turn += turn;
        }
        leg.depart = dirs.front();
        leg.arrive = dirs.back();
        leg.ok = true;
        return leg;
    }

    Propagator::DuctLeg Propagator::DuctPath( int region, Vec3 from, int portal ) const
    {
        const Duct* d = DuctOf( region );
        if ( !d ) return {};
        for ( size_t s = 0; s < d->portals.size(); s++ )
            if ( d->portals[ s ] == portal ) return DuctWalk( *d, DuctVoxel( *d, from ), from, s );
        return {};
    }

    bool Propagator::Internal( const Portal& p ) const
    {
        const Region& a = m_map.regions[ size_t( p.a ) ];
        const Region& b = m_map.regions[ size_t( p.b ) ];
        return a.space >= 0 && a.space == b.space;
    }

    float Propagator::PortalOpen( const Portal& p ) const
    {
        // Round 12: each leaf shuts its share of the opening (LinkDoors: Portal::doorShut) as far as
        // it is shut (the server sends how much of its shut place each leaf still covers), so one
        // leaf of a double door open leaves half of it open, and a door with a gap beside it never
        // shuts all of it. Without shares (a portal made by hand), the leaves share it equally.
        if ( !p.doors.empty() )
        {
            const bool shares = p.doorShut.size() == p.doors.size();
            float shut = 0.0f;
            for ( size_t k = 0; k < p.doors.size(); k++ )
                shut += ( shares ? p.doorShut[ k ] : 1.0f / float( p.doors.size() ) ) * ( 1.0f - DoorOpen( p.doors[ k ] ) );
            return std::clamp( 1.0f - shut, 0.0f, 1.0f );
        }
        return p.door >= 0 ? DoorOpen( p.door ) : 1.0f;
    }

    void Propagator::SetDoorOpen( int door, float open )
    {
        if ( door >= 0 && size_t( door ) < m_doorOpen.size() ) m_doorOpen[ size_t( door ) ] = std::clamp( open, 0.0f, 1.0f );
    }

    float Propagator::DoorOpen( int door ) const
    {
        return door >= 0 && size_t( door ) < m_doorOpen.size() ? m_doorOpen[ size_t( door ) ] : 1.0f;
    }

    int Propagator::HoldRegion( Vec3 p, RegionHold& hold ) const
    {
        const int now = m_map.RegionAt( p );
        if ( now < 0 )
        {
            hold = RegionHold{};
            return -1;
        }
        if ( hold.region < 0 || now == hold.region || size_t( hold.region ) >= m_map.regions.size() )
        {
            hold.region = now;
            hold.candidate = -1;
            hold.passes = 0;
            return now;
        }
        if ( now != hold.candidate )
        {
            hold.candidate = now;
            hold.passes = 0;
        }
        hold.passes++;
        // A voxel deep: no voxel next to it (one voxel away on each axis) is still the old room.
        const float d = m_map.voxel;
        const Vec3 around[ 6 ] = { { d, 0, 0 }, { -d, 0, 0 }, { 0, d, 0 }, { 0, -d, 0 }, { 0, 0, d }, { 0, 0, -d } };
        bool deep = true;
        for ( const Vec3& o : around )
            if ( m_map.RegionAt( p + o, 0 ) == hold.region ) { deep = false; break; }
        if ( hold.passes >= 2 || deep )
        {
            hold.region = now;
            hold.candidate = -1;
            hold.passes = 0;
        }
        return hold.region;
    }

    Propagation Propagator::Compute( Vec3 listener, Vec3 source ) const
    {
        return Compute( listener, source, -1, -1 );
    }

    float Propagator::Strength( const Way& w )
    {
        return std::pow( 10.0f, -w.loss[ 1 ] / 10.0f ) / std::max( 1.0f, w.spread * w.spread );
    }

    void Propagator::SortWays( Way* ways, int count, WayLegs::Openings* openings )
    {
        for ( int i = 1; i < count; i++ )
            for ( int k = i; k > 0 && Strength( ways[ k ] ) > Strength( ways[ k - 1 ] ); k-- )
            {
                std::swap( ways[ k ], ways[ k - 1 ] );
                if ( openings ) std::swap( openings[ k ], openings[ k - 1 ] );
            }
    }

    // A joint inside one space is free up to 20 degrees; out in the open its edge comes in from there to 40.
    void Propagator::FadeJoint( const Portal& p, float turn, float outdoor[ 3 ] ) const
    {
        if ( !Internal( p ) ) return;
        const float in = std::clamp( ( turn - 20.0f ) / 20.0f, 0.0f, 1.0f );
        for ( int k = 0; k < 3; k++ ) outdoor[ k ] *= in;
    }

    void Propagator::TurnLoss( int portal, Vec3 a, Vec3 b, float out[ 3 ], float outdoor[ 3 ] ) const
    {
        for ( int band = 0; band < 3; band++ ) out[ band ] = outdoor[ band ] = 0.0f;
        const Portal& p = m_map.portals[ size_t( portal ) ];
        bool clamped = false;
        const Vec3 x = Through( p, a, b, clamped ), in = x - a, on = b - x;
        const float lin = Length( in ), lon = Length( on );
        if ( !clamped || lin < 1e-3f || lon < 1e-3f ) return;
        const float turn = std::acos( std::clamp( Dot( in, on ) / ( lin * lon ), -1.0f, 1.0f ) ) * 57.29578f;
        if ( Internal( p ) && turn < 20.0f ) return;   // a joint inside one space, as in Compute
        Turn( p, lin + lon - Length( b - a ), turn, out, outdoor );
        FadeJoint( p, turn, outdoor );
    }

    Propagation Propagator::Compute( Vec3 listener, Vec3 source, int listenerRegion, int sourceRegion, WayLegs* legs, int level ) const
    {
        Propagation out;
        const int regions = int( m_map.regions.size() );
        out.listenerRegion = listenerRegion >= 0 && listenerRegion < regions ? listenerRegion : m_map.RegionAt( listener );
        out.sourceRegion = sourceRegion >= 0 && sourceRegion < regions ? sourceRegion : m_map.RegionAt( source );
        if ( out.listenerRegion < 0 || out.sourceRegion < 0 ) return out;
        out.valid = true;
        const int rl = out.listenerRegion, rs = out.sourceRegion;
        const size_t regionCount = m_map.regions.size(), portalCount = m_map.portals.size();

        // How much of a portal passes: open, or through its shut door.
        auto passes = [ & ]( const Portal& p, int band ) -> float
        {
            if ( p.door < 0 && p.doors.empty() ) return 1.0f;
            const float open = PortalOpen( p );
            return open + ( 1.0f - open ) * std::pow( 10.0f, -closedDoorLoss[ band ] / 10.0f );
        };

        //
        // Reverberant energy, room to room (strongest chain, mid band decides the route).
        //
        {
            std::vector<float> energy( regionCount * 3, 0.0f );
            std::vector<int> entry( regionCount, -1 ), hops( regionCount, 0 );
            for ( int b = 0; b < 3; b++ ) energy[ size_t( rs ) * 3 + size_t( b ) ] = 16.0f * kPi / Absorption( rs, b );
            using Item = std::pair<float, int>;   // mid-band energy, region
            std::priority_queue<Item> queue;
            queue.push( { energy[ size_t( rs ) * 3 + 1 ], rs } );
            std::vector<bool> done( regionCount, false );
            // Two doorways into the same room bring twice the energy of one.
            struct Into { int region, portal; float best; float energy[ 3 ]; bool internal; };
            std::vector<Into> into;
            // Through a duct (beta9) the energy isn't shared out over a room's absorption: what goes
            // in at one mouth runs along it and comes out at the next, less the duct's loss per metre
            // and per bend (as its ways). A duct's energy here is that at the opening it came in by.
            // Until then a vent took its share like a small room (2.6 dB more on a 13 m one).
            auto along = [ & ]( int region, int from, int to, int band ) -> float
            {
                const Duct* d = DuctOf( region );
                if ( !d || from < 0 ) return 1.0f;
                const size_t np = d->portals.size();
                size_t i = np, j = np;
                for ( size_t k = 0; k < np; k++ )
                {
                    if ( d->portals[ k ] == from ) i = k;
                    if ( d->portals[ k ] == to ) j = k;
                }
                if ( i >= np || j >= np || i == j ) return 1.0f;
                const DuctLeg& leg = d->between[ i * np + j ];
                const float db = leg.ok ? kDuctLossDbPerM[ band ] * leg.length * kMetresPerUnit + kDuctBendDbPer90[ band ] * leg.turn / 90.0f : 0.0f;
                return std::pow( 10.0f, -db / 10.0f );
            };
            // What of the sound itself goes straight out through an opening (beta14, review 4): its share of
            // all the sound makes (the opening's solid angle, half at most). Indoors the room's ringing
            // carries far more through; from a yard, where nothing rings, it is all there is: a shot 5 m
            // in front of an open garage hardly made it ring. Only with a clear line to the opening.
            const int sourceSpace = m_map.regions[ size_t( rs ) ].space;
            // Feet and grenades are on the ground, and mostly in a cube the bake counts as ground: the
            // line starts in the air next to it (review 5: over half of the lines were refused there).
            auto inAir = [ & ]( Vec3 at ) -> Vec3
            {
                Vec3 air = at;
                for ( int k = 1; k <= 2 * std::max( 1, m_map.coarseScale ) && m_map.RegionAt( air, 0 ) < 0; k++ )
                    for ( float up : { 1.0f, -1.0f } )
                    {
                        air = at + Vec3{ 0.0f, 0.0f, up * float( k ) * m_map.voxel };
                        if ( m_map.RegionAt( air, 0 ) >= 0 ) break;
                    }
                return air;
            };
            const Vec3 air = inAir( source );
            auto clear = [ & ]( Vec3 from, Vec3 at ) -> bool
            {
                if ( m_map.voxel <= 0.0f ) return false;
                const Vec3 to = at - from;
                const int steps = int( Length( to ) / m_map.voxel );
                for ( int k = 1; k < steps; k++ )
                    if ( m_map.RegionAt( from + to * ( float( k ) / float( steps ) ), 0 ) < 0 ) return false;
                return true;
            };
            // The rectangle's solid angle over the sphere: up to a half, right in it.
            auto shareOf = [ & ]( const Portal& p ) -> float
            {
                const Vec3 rel = source - p.center;
                const float u = Dot( rel, p.axisU ), v = Dot( rel, p.axisV ), h = std::max( 1.0f, std::fabs( Dot( rel, p.normal ) ) );
                const float w2 = 0.5f * std::max( 1.0f, p.width ), h2 = 0.5f * std::max( 1.0f, p.height );
                const auto corner = [ h ]( float a, float b ) { return std::atan2( a * b, h * std::sqrt( a * a + b * b + h * h ) ); };
                const float whole = ( corner( w2 - u, h2 - v ) + corner( w2 + u, h2 - v ) + corner( w2 - u, h2 + v ) + corner( w2 + u, h2 + v ) ) / ( 4.0f * kPi );
                const float filled = std::min( 1.0f, p.area / ( 4.0f * w2 * h2 * kMetresPerUnit * kMetresPerUnit ) );   // (it isn't always a rectangle)
                return std::clamp( whole * filled, 0.0f, 0.5f );
            };
            auto straightOut = [ & ]( const Portal& p, float ringing ) -> float
            {
                const float share = shareOf( p );
                return share >= 0.1f * ringing && clear( air, p.center ) ? share : 0.0f;   // (less: not worth a look)
            };
            while ( !queue.empty() )
            {
                const auto [ e, r ] = queue.top();
                queue.pop();
                if ( done[ size_t( r ) ] ) continue;
                done[ size_t( r ) ] = true;
                // Your room settled: nothing read below changes any more (its energy and entry, the
                // room before it and the sound's own are all settled), so the rest of the map is
                // left alone (round 14).
                if ( r == rl ) break;
                if ( hops[ size_t( r ) ] >= maxHops ) continue;
                into.clear();
                for ( int pi : m_map.regions[ size_t( r ) ].portals )
                {
                    const Portal& p = m_map.portals[ size_t( pi ) ];
                    const int q = p.a == r ? p.b : p.a;
                    if ( done[ size_t( q ) ] ) continue;
                    float next[ 3 ];
                    // A joint inside one space (a hallway's stretches) is no opening: nearly all of
                    // it passes (the cut faces are no absorbers, corners.md F9), but each cell still
                    // takes its own step so the level falls along a long hallway.
                    const bool internal = Internal( p ), intoDuct = IsDuct( q );
                    const bool fromHere = r == rs || ( sourceSpace >= 0 && m_map.regions[ size_t( r ) ].space == sourceSpace );
                    const float straight = fromHere && !internal && !intoDuct ? straightOut( p, p.area / Absorption( r, 1 ) ) : 0.0f;
                    for ( int b = 0; b < 3; b++ )
                    {
                        const float share = intoDuct ? std::min( 1.0f, p.area / std::max( 0.01f, m_map.regions[ size_t( q ) ].crossSection ) )
                                          : internal ? std::min( 1.0f, p.area / m_cellAbsorption[ size_t( q ) * 3 + size_t( b ) ] ) : p.area / Absorption( q, b );
                        next[ b ] = energy[ size_t( r ) * 3 + size_t( b ) ] * along( r, entry[ size_t( r ) ], pi, b ) * passes( p, b ) * share
                            + straight * passes( p, b ) * 16.0f * kPi / Absorption( q, b );
                    }
                    Into* same = nullptr;
                    for ( Into& i : into )
                        if ( i.region == q ) { same = &i; break; }
                    if ( !same ) { into.push_back( { q, pi, next[ 1 ], { next[ 0 ], next[ 1 ], next[ 2 ] }, internal || intoDuct } ); continue; }
                    for ( int b = 0; b < 3; b++ ) same->energy[ b ] += next[ b ];
                    same->internal = same->internal || internal || intoDuct;
                    if ( next[ 1 ] > same->best ) { same->best = next[ 1 ]; same->portal = pi; }
                }
                for ( Into& i : into )
                {
                    const size_t q = size_t( i.region ) * 3;
                    // Along one hallway, or into a duct, never more than there was.
                    if ( i.internal ) for ( int b = 0; b < 3; b++ ) i.energy[ b ] = std::min( i.energy[ b ], energy[ size_t( r ) * 3 + size_t( b ) ] );
                    if ( i.energy[ 1 ] <= energy[ q + 1 ] || i.energy[ 1 ] <= 1e-8f ) continue;
                    for ( int b = 0; b < 3; b++ ) energy[ q + size_t( b ) ] = i.energy[ b ];
                    entry[ size_t( i.region ) ] = i.portal;
                    hops[ size_t( i.region ) ] = hops[ size_t( r ) ] + 1;
                    queue.push( { i.energy[ 1 ], i.region } );
                }
            }
            for ( int b = 0; b < 3; b++ )
            {
                out.reverberant[ b ] = energy[ size_t( rl ) * 3 + size_t( b ) ];
                out.sourceRoomReverberant[ b ] = energy[ size_t( rs ) * 3 + size_t( b ) ];
            }
            out.reverberantEntry = rl == rs ? -1 : entry[ size_t( rl ) ];
            auto comesBy = [ & ]( const Portal& p, int next )
            {
                out.neighborRegion = next;
                out.entryCenter = p.center;
                out.entryHalfWidth = std::max( 48.0f, 0.5f * p.width );
                out.entryVia = p.center + p.normal * ( next == p.b ? out.entryHalfWidth : -out.entryHalfWidth );   // normal: a -> b
                out.entryArea = p.area;
                for ( int b = 0; b < 3; b++ ) out.entryPasses[ b ] = passes( p, b );
            };
            if ( out.reverberantEntry >= 0 )
            {
                const Portal& p = m_map.portals[ size_t( out.reverberantEntry ) ];
                comesBy( p, p.a == rl ? p.b : p.a );
                for ( int b = 0; b < 3; b++ )   // at the opening it is heard from (a duct's: past its loss)
                    out.neighborReverberant[ b ] = energy[ size_t( out.neighborRegion ) * 3 + size_t( b ) ] * along( out.neighborRegion, entry[ size_t( out.neighborRegion ) ], out.reverberantEntry, b );
            }

            // You both are in one room (or in stretches of one hallway): the room next to it that answers
            // best (beta15, docs/BETA14_PLAN.md, F). What gets in there is what gets in for someone standing
            // in it (above); it comes back out of the opening as RenderRoomBuses plays it.
            const int mySpace = m_map.regions[ size_t( rl ) ].space;
            const bool together = mySpace >= 0 && size_t( mySpace ) < m_exits.size() && mySpace == sourceSpace
                && ( out.neighborRegion < 0 || m_map.regions[ size_t( out.neighborRegion ) ].space == mySpace );
            if ( together )
            {
                constexpr float kFar = 30.0f / kMetresPerUnit;   // from you to the opening
                constexpr float kLeast = -13.8f;                 // -60 dB: too faint to give it a reverb
                // How fast a room's ring dies (its energy falls by e^-this in a second).
                auto dies = [ & ]( int region )
                {
                    const Region& g = m_map.regions[ size_t( region ) ];
                    return 13.8155f / std::max( 0.05f, g.reverbTime[ 1 ] * OutdoorRing( g ) );
                };
                const float ownDies = dies( rl ), under = std::log( std::max( 1e-20f, 0.1f * out.reverberant[ 1 ] ) );
                // How loud it is when you hear it (the energy's logarithm): at once, unless your own room
                // rings over it by more than 10 dB; then once that has died down so far. A room that doesn't
                // ring longer than yours never comes out.
                auto comesOut = [ & ]( float heard, int region ) -> float
                {
                    const float level = std::log( std::max( 1e-20f, heard ) );
                    if ( level >= under ) return level;
                    const float slower = ownDies - dies( region );
                    return slower < 0.5f ? -1e9f : level - dies( region ) * ( under - level ) / slower;
                };
                struct Next { const Portal* p = nullptr; int region = -1, from = -1; float straight = 0.0f, out = 0.0f, rated = -1e9f; };
                auto fills = [ & ]( const Next& n, float straight, int b )
                {
                    const float ringing = energy[ size_t( n.from ) * 3 + size_t( b ) ] > 0.0f ? energy[ size_t( n.from ) * 3 + size_t( b ) ] : out.reverberant[ b ];
                    return ( ringing * n.p->area + straight * 16.0f * kPi ) / Absorption( n.region, b ) * passes( *n.p, b );
                };
                // All of them as if nothing stood in between; then a look at the best, till one holds.
                Next best[ 4 ];
                for ( int pi : m_exits[ size_t( mySpace ) ] )
                {
                    Next n;
                    n.p = &m_map.portals[ size_t( pi ) ];
                    const Vec3 to = n.p->center - listener;
                    const float d2 = Dot( to, to );
                    if ( d2 > kFar * kFar ) continue;
                    n.from = m_map.regions[ size_t( n.p->a ) ].space == mySpace ? n.p->a : n.p->b;
                    n.region = n.from == n.p->a ? n.p->b : n.p->a;
                    n.straight = shareOf( *n.p );
                    n.out = passes( *n.p, 1 ) * n.p->area / ( 4.0f * kPi * std::max( d2 * kMetresPerUnit * kMetresPerUnit, std::max( 0.05f, n.p->area ) / ( 2.0f * kPi ) ) );
                    n.rated = comesOut( fills( n, n.straight, 1 ) * n.out, n.region );
                    if ( n.rated < kLeast ) continue;
                    for ( Next& b : best )
                        if ( n.rated > b.rated ) std::swap( n, b );
                }
                Next found;
                float seen = 0.0f;
                const Vec3 ears = best[ 0 ].p ? inAir( listener ) : listener;
                for ( Next& n : best )
                {
                    if ( !n.p || n.rated <= found.rated ) break;
                    // From round a corner of the building you don't hear it: how much of the opening you see
                    // (its middle and, of a wide one, near both sides; not in the cubes its frame is in).
                    const Vec3 side = n.p->axisU * std::clamp( 0.5f * n.p->width - 1.5f * m_map.voxel, 0.0f, 0.35f * n.p->width );
                    const float open = ( float( clear( ears, n.p->center ) ) + float( clear( ears, n.p->center + side ) ) + float( clear( ears, n.p->center - side ) ) ) / 3.0f;
                    if ( open <= 0.0f ) continue;
                    n.straight = straightOut( *n.p, n.p->area / Absorption( n.from, 1 ) );
                    n.rated = comesOut( fills( n, n.straight, 1 ) * n.out * open, n.region );
                    if ( n.rated >= kLeast && n.rated > found.rated ) { found = n; seen = open; }
                }
                if ( found.p )
                {
                    out.answers = true;
                    comesBy( *found.p, found.region );
                    for ( int b = 0; b < 3; b++ ) out.neighborReverberant[ b ] = fills( found, found.straight, b ) * seen;
                }
            }
        }

        if ( rs == rl ) return out;

        //
        // Ways through the openings: Dijkstra over portals (by length through their middles,
        // shut doors made much longer so open ways win), then each candidate pulled tight.
        //
        std::vector<float> dist( portalCount, 1e30f );
        std::vector<int> prev( portalCount, -1 );
        std::vector<int> cameBy( portalCount, -1 );   // the room the best way so far came to it through
        using Item = std::pair<float, int>;   // negative cost for a max-heap, portal
        std::priority_queue<Item> queue;
        auto penalty = [ & ]( const Portal& p ) { return p.door < 0 && p.doors.empty() ? 1.0f : 1.0f + 10.0f * ( 1.0f - PortalOpen( p ) ); };
        // Each portal's penalty, once per search, and the heaviest of a room's (when first asked).
        std::vector<float> weight( portalCount );
        for ( size_t i = 0; i < portalCount; i++ ) weight[ i ] = penalty( m_map.portals[ i ] );
        std::vector<float> roomWeight( regionCount, -1.0f );
        auto heaviest = [ & ]( int region )
        {
            float& w = roomWeight[ size_t( region ) ];
            if ( w < 0.0f )
            {
                w = 1.0f;
                for ( int qi : m_map.regions[ size_t( region ) ].portals ) w = std::max( w, weight[ size_t( qi ) ] );
            }
            return w;
        };
        // Ducts (round 12): a leg inside one runs along it, not through its walls.
        auto slotOf = [ & ]( const Duct& d, int pi ) -> size_t
        {
            for ( size_t s = 0; s < d.portals.size(); s++ )
                if ( d.portals[ s ] == pi ) return s;
            return SIZE_MAX;
        };
        auto pointToPortal = [ & ]( int region, Vec3 from, int pi ) -> float
        {
            if ( const Duct* d = DuctOf( region ) )
                if ( const size_t s = slotOf( *d, pi ); s != SIZE_MAX ) return DuctDistance( *d, from, s );
            return Length( m_map.portals[ size_t( pi ) ].center - from );
        };
        auto portalToPortal = [ & ]( int region, int pi, int qi ) -> DuctLeg
        {
            if ( const Duct* d = DuctOf( region ) )
            {
                const size_t s = slotOf( *d, pi ), t = slotOf( *d, qi );
                if ( s != SIZE_MAX && t != SIZE_MAX ) return d->between[ s * d->portals.size() + t ];
            }
            return {};
        };
        for ( int pi : m_map.regions[ size_t( rs ) ].portals )
        {
            const float c = pointToPortal( rs, source, pi ) * weight[ size_t( pi ) ];
            if ( c < dist[ size_t( pi ) ] ) { dist[ size_t( pi ) ] = c; cameBy[ size_t( pi ) ] = rs; queue.push( { -c, pi } ); }
        }
        std::vector<int> hopsTo( portalCount, 0 );
        // Only the shortest ways into your room are used (three, six when the caller looks at their
        // legs; all of them when it has fewer openings), so the search ends once the next opening is already further than the last of
        // those: any way not settled yet is at least that long (round 14; on a big map most of it
        // was searched for every sound). A settled opening is final, so no leg to one is measured.
        std::vector<char> isEntry( portalCount, 0 ), settled( portalCount, 0 );
        int entryCount = 0;
        for ( int pi : m_map.regions[ size_t( rl ) ].portals )
            if ( !isEntry[ size_t( pi ) ] ) { isEntry[ size_t( pi ) ] = 1; entryCount++; }
        const int most = legs ? WayLegs::kWays : 3;
        float shortest[ WayLegs::kWays ];   // the totals of the entries settled so far, shortest first
        for ( float& s : shortest ) s = 1e30f;
        const float& enough = shortest[ std::clamp( entryCount, 1, most ) - 1 ];
        while ( !queue.empty() )
        {
            const auto [ negCost, pi ] = queue.top();
            queue.pop();
            const float cost = -negCost;
            if ( cost > dist[ size_t( pi ) ] ) continue;
            if ( cost > enough ) break;
            settled[ size_t( pi ) ] = 1;
            if ( isEntry[ size_t( pi ) ] )
            {
                float total = dist[ size_t( pi ) ] + pointToPortal( rl, listener, pi );
                for ( float& s : shortest )
                    if ( total < s ) std::swap( total, s );
            }
            if ( hopsTo[ size_t( pi ) ] >= maxHops ) continue;
            const Portal& p = m_map.portals[ size_t( pi ) ];
            const float own = weight[ size_t( pi ) ];
            for ( int side : { p.a, p.b } )
            {
                if ( side == rl ) continue;   // arriving: the listener's own room ends the way
                // Back into the room the way came in by (round 14): from where it came (the sound, or
                // the opening before), every opening of that room was already offered the straight
                // leg, never longer than the two legs through this one (the triangle inequality). So
                // only an opening whose door weighs more than this one's can gain; the others are
                // skipped, which makes a settled opening cost its far room's openings, not both rooms'
                // (an outdoor room with hundreds of openings made the search quadratic). A duct's legs
                // run along it, not straight: all are tried there.
                const Duct* duct = DuctOf( side );
                const bool back = side == cameBy[ size_t( pi ) ] && !duct;
                if ( back && heaviest( side ) <= own ) continue;
                for ( int qi : m_map.regions[ size_t( side ) ].portals )
                {
                    if ( settled[ size_t( qi ) ] || ( back && weight[ size_t( qi ) ] <= own ) ) continue;
                    const Portal& q = m_map.portals[ size_t( qi ) ];
                    const DuctLeg along = duct ? portalToPortal( side, pi, qi ) : DuctLeg{};
                    const float c = cost + ( along.ok ? along.length : Length( q.center - p.center ) ) * weight[ size_t( qi ) ];
                    if ( c < dist[ size_t( qi ) ] )
                    {
                        dist[ size_t( qi ) ] = c;
                        prev[ size_t( qi ) ] = pi;
                        cameBy[ size_t( qi ) ] = side;
                        hopsTo[ size_t( qi ) ] = hopsTo[ size_t( pi ) ] + 1;
                        queue.push( { -c, qi } );
                    }
                }
            }
        }
        // Candidates: each opening into the listener's room.
        std::vector<std::pair<float, int>> entries;
        for ( int pi : m_map.regions[ size_t( rl ) ].portals )
            if ( dist[ size_t( pi ) ] < 1e29f ) entries.push_back( { dist[ size_t( pi ) ] + pointToPortal( rl, listener, pi ), pi } );
        std::sort( entries.begin(), entries.end() );
        Way ways[ WayLegs::kWays ];
        int count = 0;
        for ( const auto& [ total, last ] : entries )
        {
            (void)total;
            if ( count >= most ) break;
            std::vector<int> chain;
            for ( int pi = last; pi >= 0; pi = prev[ size_t( pi ) ] )
            {
                chain.push_back( pi );
                if ( chain.size() > size_t( maxHops ) + 2 ) break;
            }
            std::reverse( chain.begin(), chain.end() );
            const size_t n = chain.size();
            // The legs: 0 from the sound to the first opening, i to opening i, n from the last one
            // to you, each in one room. One in a duct runs along it (round 12): its length, bends and
            // the directions it leaves and arrives in stand for the straight line's.
            std::vector<DuctLeg> duct( n + 1 );
            std::vector<int> room( n + 1 );
            std::vector<float> ductR0( n + 1, 0.0f );
            bool anyDuct = false;
            for ( size_t k = 0; k <= n; k++ )
            {
                int region = rs;
                if ( k == n ) region = rl;
                else if ( k > 0 )
                {
                    const Portal& p = m_map.portals[ size_t( chain[ k - 1 ] ) ];
                    const Portal& q = m_map.portals[ size_t( chain[ k ] ) ];
                    region = p.a == q.a || p.a == q.b ? p.a : p.b;
                }
                room[ k ] = region;
                if ( !IsDuct( region ) ) continue;
                if ( k == 0 ) duct[ k ] = DuctPath( region, source, chain[ 0 ] );
                else if ( k == n )
                {
                    // Walked from you to the opening: turned round.
                    const DuctLeg back = DuctPath( region, listener, chain[ n - 1 ] );
                    duct[ k ] = back;
                    duct[ k ].depart = back.arrive * -1.0f;
                    duct[ k ].arrive = back.depart * -1.0f;
                }
                else duct[ k ] = portalToPortal( region, chain[ k - 1 ], chain[ k ] );
                if ( duct[ k ].ok ) { anyDuct = true; ductR0[ k ] = DuctOf( region )->r0; }
            }
            // The points before and after opening i: the neighbours' points, or along a duct leg,
            // where the leg would start or end if the duct were straight (so a bend inside the duct
            // is no bend at the opening, and the turn at a vent's mouth is from the duct's axis).
            std::vector<Vec3> x( n );
            auto ends = [ & ]( size_t i, Vec3& a, Vec3& b )
            {
                a = duct[ i ].ok ? x[ i ] - duct[ i ].arrive * duct[ i ].length : ( i == 0 ? source : x[ i - 1 ] );
                b = duct[ i + 1 ].ok ? x[ i ] + duct[ i + 1 ].depart * duct[ i + 1 ].length : ( i + 1 == n ? listener : x[ i + 1 ] );
            };
            // Pull tight: each opening's point on the line between its neighbours' points.
            std::vector<bool> bent( n, false );
            for ( size_t i = 0; i < n; i++ ) x[ i ] = m_map.portals[ size_t( chain[ i ] ) ].center;
            for ( int iteration = 0; iteration < 6; iteration++ )
                for ( size_t i = 0; i < n; i++ )
                {
                    Vec3 a, b;
                    ends( i, a, b );
                    bool clamped = false;
                    x[ i ] = Through( m_map.portals[ size_t( chain[ i ] ) ], a, b, clamped );
                    bent[ i ] = clamped;
                }
            Way w;
            w.portals = int( n );
            w.entry = last;
            w.from = x[ n - 1 ];
            // Where it passes through the entry from (the opening before it, or the sound), and the
            // entry's half-width: the engine crossfades toward `via` while you stand in the opening.
            {
                Vec3 a, b;
                ends( n - 1, a, b );
                w.via = a;
            }
            w.entryHalfWidth = std::max( 48.0f, 0.5f * m_map.portals[ size_t( last ) ].width );
            std::vector<DuctLegSpread> spread( n + 1 );
            std::vector<std::array<float, 3>> turned( n, { 0.0f, 0.0f, 0.0f } ), edges( n, { 0.0f, 0.0f, 0.0f } );
            float ductTurn = 0.0f;
            Vec3 at = source;
            for ( size_t i = 0; i < n; i++ )
            {
                const float leg = duct[ i ].ok ? duct[ i ].length : Length( x[ i ] - at );
                w.length += leg;
                spread[ i ] = { leg, ductR0[ i ] };
                at = x[ i ];
                Vec3 a, b;
                ends( i, a, b );
                const float excess = Length( x[ i ] - a ) + Length( b - x[ i ] ) - Length( b - a );
                const Vec3 in = x[ i ] - a, outDir = b - x[ i ];
                const float lin = Length( in ), lout = Length( outDir );
                const float turn = lin > 1e-3f && lout > 1e-3f ? std::acos( std::clamp( Dot( in, outDir ) / ( lin * lout ), -1.0f, 1.0f ) ) * 57.29578f : 0.0f;
                const Portal& p = m_map.portals[ size_t( chain[ i ] ) ];
                // A joint inside one space costs nothing when the way goes on (nearly) straight: the
                // cut is the bake's, not a wall's edge (round 11, A1; corners.md C4 b). A real turn
                // there (an L-shaped corridor) still costs its bend. A joint between two duct cells
                // is a bend of the duct, costed as one (below).
                const bool freeJoint = Internal( p ) && turn < 20.0f;
                const bool ductJoint = duct[ i ].ok && duct[ i + 1 ].ok;
                if ( ductJoint && turn >= 10.0f ) ductTurn += turn;
                if ( bent[ i ] && !freeJoint && !ductJoint )
                {
                    Turn( p, excess, turn, turned[ i ].data(), edges[ i ].data() );
                    FadeJoint( p, turn, edges[ i ].data() );
                }
                w.AddOutdoor( edges[ i ].data(), OutdoorShare( level ) );
                for ( int band = 0; band < 3; band++ )
                {
                    w.loss[ band ] += turned[ i ][ size_t( band ) ];
                    w.loss[ band ] += -10.0f * std::log10( std::max( 1e-6f, passes( p, band ) ) );
                }
            }
            const float lastLeg = duct[ n ].ok ? duct[ n ].length : Length( listener - at );
            w.length += lastLeg;
            spread[ n ] = { lastLeg, ductR0[ n ] };
            w.spread = w.length;
            if ( anyDuct )
            {
                // Inside the ducts: no spreading, a little lost per metre and per bend.
                float ductUnits = 0.0f;
                for ( size_t k = 0; k <= n; k++ )
                    if ( duct[ k ].ok ) { ductUnits += duct[ k ].length; ductTurn += duct[ k ].turn; }
                for ( int band = 0; band < 3; band++ )
                    w.loss[ band ] += kDuctLossDbPerM[ band ] * ductUnits * kMetresPerUnit + kDuctBendDbPer90[ band ] * ductTurn / 90.0f;
                w.spread = DuctSpread( spread.data(), int( spread.size() ) );
            }
            if ( legs )
            {
                WayLegs::Openings& o = legs->openings[ count ];
                o = {};
                o.count = int( std::min<size_t>( n, WayLegs::kMost ) );
                for ( int i = 0; i < o.count; i++ )
                {
                    o.portal[ i ] = chain[ size_t( i ) ];
                    o.at[ i ] = x[ size_t( i ) ];
                    for ( int band = 0; band < 3; band++ )
                    {
                        o.turn[ i ][ band ] = turned[ size_t( i ) ][ size_t( band ) ];
                        o.turnOutdoor[ i ][ band ] = edges[ size_t( i ) ][ size_t( band ) ];
                    }
                }
                for ( int i = 0; i <= o.count; i++ )
                {
                    o.region[ i ] = room[ size_t( i ) ];
                    if ( duct[ size_t( i ) ].ok ) o.ducts |= 1u << i;
                }
            }
            ways[ count++ ] = w;
        }
        SortWays( ways, count, legs ? legs->openings : nullptr );
        out.wayCount = std::min( count, 3 );
        for ( int i = 0; i < out.wayCount; i++ ) out.ways[ i ] = ways[ i ];
        if ( legs )
        {
            legs->count = count;
            for ( int i = 0; i < count; i++ ) legs->ways[ i ] = ways[ i ];
        }
        return out;
    }
}
