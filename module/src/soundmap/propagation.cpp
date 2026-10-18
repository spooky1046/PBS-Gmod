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
            constexpr float kPer90[ 3 ] = { 3.0f, 6.0f, 12.0f };
            const float lambda = kSpeedOfSound / kBandHz[ band ];
            const float n = 2.0f * excessUnits * kMetresPerUnit / lambda;
            const float edge = std::min( kCap[ band ], 10.0f * std::log10( 1.0f + 20.0f * n ) );
            return std::min( edge, kPer90[ band ] * std::max( 0.0f, turnDegrees ) / 90.0f );
        }
    }

    Propagator::Propagator( const SoundMap& map ) : m_map( map )
    {
        m_absorption.resize( map.regions.size() * 3 );
        for ( size_t r = 0; r < map.regions.size(); r++ )
        {
            const Region& g = map.regions[ r ];
            for ( int b = 0; b < 3; b++ ) m_absorption[ r * 3 + size_t( b ) ] = std::max( 0.5f, g.surface * g.absorption[ b ] + g.openings );
        }
        m_doorOpen.assign( map.doors.size(), 1.0f );
    }

    void Propagator::SetDoorOpen( int door, float open )
    {
        if ( door >= 0 && size_t( door ) < m_doorOpen.size() ) m_doorOpen[ size_t( door ) ] = std::clamp( open, 0.0f, 1.0f );
    }

    float Propagator::DoorOpen( int door ) const
    {
        return door >= 0 && size_t( door ) < m_doorOpen.size() ? m_doorOpen[ size_t( door ) ] : 1.0f;
    }

    Propagation Propagator::Compute( Vec3 listener, Vec3 source ) const
    {
        Propagation out;
        out.listenerRegion = m_map.RegionAt( listener );
        out.sourceRegion = m_map.RegionAt( source );
        if ( out.listenerRegion < 0 || out.sourceRegion < 0 ) return out;
        out.valid = true;
        const int rl = out.listenerRegion, rs = out.sourceRegion;
        const size_t regionCount = m_map.regions.size(), portalCount = m_map.portals.size();

        // How much of a portal passes: open, or through its shut door.
        auto passes = [ & ]( const Portal& p, int band ) -> float
        {
            if ( p.door < 0 ) return 1.0f;
            const float open = DoorOpen( p.door );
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
                    for ( int b = 0; b < 3; b++ ) next[ b ] = energy[ size_t( r ) * 3 + size_t( b ) ] * p.area * passes( p, b ) / Absorption( q, b );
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
        auto penalty = [ & ]( const Portal& p ) { return p.door < 0 ? 1.0f : 1.0f + 10.0f * ( 1.0f - DoorOpen( p.door ) ); };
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
                for ( int band = 0; band < 3; band++ )
                {
                    if ( bent[ i ] ) w.loss[ band ] += BendLoss( excess, turn, band );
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
