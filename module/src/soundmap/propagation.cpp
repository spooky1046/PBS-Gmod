#include "propagation.h"

#include "../engine/coords.h"

#include <algorithm>
#include <cmath>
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
                const float own = g.surface * g.absorption[ b ] + g.openings;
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
    }

    bool Propagator::Internal( const Portal& p ) const
    {
        const Region& a = m_map.regions[ size_t( p.a ) ];
        const Region& b = m_map.regions[ size_t( p.b ) ];
        return a.space >= 0 && a.space == b.space;
    }

    float Propagator::PortalOpen( const Portal& p ) const
    {
        // Double doors: the opening is as open as its most open leaf.
        if ( !p.doors.empty() )
        {
            float open = 0.0f;
            for ( int d : p.doors ) open = std::max( open, DoorOpen( d ) );
            return open;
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

    Propagation Propagator::Compute( Vec3 listener, Vec3 source, int listenerRegion, int sourceRegion ) const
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
            while ( !queue.empty() )
            {
                const auto [ e, r ] = queue.top();
                queue.pop();
                if ( done[ size_t( r ) ] ) continue;
                done[ size_t( r ) ] = true;
                if ( r == rl || hops[ size_t( r ) ] >= maxHops ) continue;
                for ( int pi : m_map.regions[ size_t( r ) ].portals )
                {
                    const Portal& p = m_map.portals[ size_t( pi ) ];
                    const int q = p.a == r ? p.b : p.a;
                    if ( done[ size_t( q ) ] ) continue;
                    float next[ 3 ];
                    // A joint inside one space (a hallway's stretches) is no opening: nearly all of
                    // it passes (the cut faces are no absorbers, corners.md F9), but each cell still
                    // takes its own step so the level falls along a long hallway.
                    const bool internal = Internal( p );
                    for ( int b = 0; b < 3; b++ )
                        next[ b ] = energy[ size_t( r ) * 3 + size_t( b ) ] * passes( p, b ) *
                                    ( internal ? std::min( 1.0f, p.area / m_cellAbsorption[ size_t( q ) * 3 + size_t( b ) ] ) : p.area / Absorption( q, b ) );
                    if ( next[ 1 ] > energy[ size_t( q ) * 3 + 1 ] && next[ 1 ] > 1e-8f )
                    {
                        for ( int b = 0; b < 3; b++ ) energy[ size_t( q ) * 3 + size_t( b ) ] = next[ b ];
                        entry[ size_t( q ) ] = pi;
                        hops[ size_t( q ) ] = hops[ size_t( r ) ] + 1;
                        queue.push( { next[ 1 ], q } );
                    }
                }
            }
            for ( int b = 0; b < 3; b++ )
            {
                out.reverberant[ b ] = energy[ size_t( rl ) * 3 + size_t( b ) ];
                out.sourceRoomReverberant[ b ] = energy[ size_t( rs ) * 3 + size_t( b ) ];
            }
            out.reverberantEntry = rl == rs ? -1 : entry[ size_t( rl ) ];
            if ( out.reverberantEntry >= 0 )
            {
                const Portal& p = m_map.portals[ size_t( out.reverberantEntry ) ];
                out.neighborRegion = p.a == rl ? p.b : p.a;
                for ( int b = 0; b < 3; b++ ) out.neighborReverberant[ b ] = energy[ size_t( out.neighborRegion ) * 3 + size_t( b ) ];
                out.entryCenter = p.center;
                out.entryHalfWidth = std::max( 48.0f, 0.5f * p.width );
                out.entryVia = p.center + p.normal * ( out.neighborRegion == p.b ? out.entryHalfWidth : -out.entryHalfWidth );   // normal: a -> b
                out.entryArea = p.area;
                for ( int b = 0; b < 3; b++ ) out.entryPasses[ b ] = passes( p, b );
            }
        }

        if ( rs == rl ) return out;

        //
        // Ways through the openings: Dijkstra over portals (by length through their middles,
        // shut doors made much longer so open ways win), then each candidate pulled tight.
        //
        std::vector<float> dist( portalCount, 1e30f );
        std::vector<int> prev( portalCount, -1 );
        using Item = std::pair<float, int>;   // negative cost for a max-heap, portal
        std::priority_queue<Item> queue;
        auto penalty = [ & ]( const Portal& p ) { return p.door < 0 && p.doors.empty() ? 1.0f : 1.0f + 10.0f * ( 1.0f - PortalOpen( p ) ); };
        for ( int pi : m_map.regions[ size_t( rs ) ].portals )
        {
            const Portal& p = m_map.portals[ size_t( pi ) ];
            const float c = Length( p.center - source ) * penalty( p );
            if ( c < dist[ size_t( pi ) ] ) { dist[ size_t( pi ) ] = c; queue.push( { -c, pi } ); }
        }
        std::vector<int> hopsTo( portalCount, 0 );
        while ( !queue.empty() )
        {
            const auto [ negCost, pi ] = queue.top();
            queue.pop();
            const float cost = -negCost;
            if ( cost > dist[ size_t( pi ) ] ) continue;
            if ( hopsTo[ size_t( pi ) ] >= maxHops ) continue;
            const Portal& p = m_map.portals[ size_t( pi ) ];
            for ( int side : { p.a, p.b } )
            {
                if ( side == rl ) continue;   // arriving: the listener's own room ends the way
                for ( int qi : m_map.regions[ size_t( side ) ].portals )
                {
                    if ( qi == pi ) continue;
                    const Portal& q = m_map.portals[ size_t( qi ) ];
                    const float c = cost + Length( q.center - p.center ) * penalty( q );
                    if ( c < dist[ size_t( qi ) ] )
                    {
                        dist[ size_t( qi ) ] = c;
                        prev[ size_t( qi ) ] = pi;
                        hopsTo[ size_t( qi ) ] = hopsTo[ size_t( pi ) ] + 1;
                        queue.push( { -c, qi } );
                    }
                }
            }
        }
        // Candidates: each opening into the listener's room.
        std::vector<std::pair<float, int>> entries;
        for ( int pi : m_map.regions[ size_t( rl ) ].portals )
            if ( dist[ size_t( pi ) ] < 1e29f ) entries.push_back( { dist[ size_t( pi ) ] + Length( listener - m_map.portals[ size_t( pi ) ].center ), pi } );
        std::sort( entries.begin(), entries.end() );
        for ( const auto& [ total, last ] : entries )
        {
            (void)total;
            if ( out.wayCount >= 3 ) break;
            std::vector<int> chain;
            for ( int pi = last; pi >= 0; pi = prev[ size_t( pi ) ] )
            {
                chain.push_back( pi );
                if ( chain.size() > size_t( maxHops ) + 2 ) break;
            }
            std::reverse( chain.begin(), chain.end() );
            // Pull tight: each opening's point on the line between its neighbours' points.
            const size_t n = chain.size();
            std::vector<Vec3> x( n );
            std::vector<bool> bent( n, false );
            for ( size_t i = 0; i < n; i++ ) x[ i ] = m_map.portals[ size_t( chain[ i ] ) ].center;
            for ( int iteration = 0; iteration < 6; iteration++ )
                for ( size_t i = 0; i < n; i++ )
                {
                    const Vec3 a = i == 0 ? source : x[ i - 1 ];
                    const Vec3 b = i + 1 == n ? listener : x[ i + 1 ];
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
            w.via = n >= 2 ? x[ n - 2 ] : source;
            w.entryHalfWidth = std::max( 48.0f, 0.5f * m_map.portals[ size_t( last ) ].width );
            Vec3 at = source;
            for ( size_t i = 0; i < n; i++ )
            {
                w.length += Length( x[ i ] - at );
                at = x[ i ];
                const Vec3 a = i == 0 ? source : x[ i - 1 ];
                const Vec3 b = i + 1 == n ? listener : x[ i + 1 ];
                const float excess = Length( x[ i ] - a ) + Length( b - x[ i ] ) - Length( b - a );
                const Vec3 in = x[ i ] - a, outDir = b - x[ i ];
                const float lin = Length( in ), lout = Length( outDir );
                const float turn = lin > 1e-3f && lout > 1e-3f ? std::acos( std::clamp( Dot( in, outDir ) / ( lin * lout ), -1.0f, 1.0f ) ) * 57.29578f : 0.0f;
                const Portal& p = m_map.portals[ size_t( chain[ i ] ) ];
                // A joint inside one space costs nothing when the way goes on (nearly) straight: the
                // cut is the bake's, not a wall's edge (round 11, A1; corners.md C4 b). A real turn
                // there (an L-shaped corridor) still costs its bend.
                const bool freeJoint = Internal( p ) && turn < 20.0f;
                for ( int band = 0; band < 3; band++ )
                {
                    if ( bent[ i ] && !freeJoint ) w.loss[ band ] += BendLoss( excess, turn, band );
                    w.loss[ band ] += -10.0f * std::log10( std::max( 1e-6f, passes( p, band ) ) );
                }
            }
            w.length += Length( listener - at );
            out.ways[ out.wayCount++ ] = w;
        }
        // Strongest first (spreading over the way's length and the mid-band loss).
        std::sort( out.ways, out.ways + out.wayCount, []( const Way& a, const Way& b )
        {
            const float ea = std::pow( 10.0f, -a.loss[ 1 ] / 10.0f ) / std::max( 1.0f, a.length * a.length );
            const float eb = std::pow( 10.0f, -b.loss[ 1 ] / 10.0f ) / std::max( 1.0f, b.length * b.length );
            return ea > eb;
        } );
        return out;
    }
}
