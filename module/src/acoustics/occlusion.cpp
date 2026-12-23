#include "occlusion.h"

#include "../engine/coords.h"
#include "wall_sound.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>

namespace pbs
{
    namespace
    {
        constexpr int kMaxSamples = 64;
        constexpr float kProbeOffsetUnits = 8.0f;   // sound probes start this far towards the listener
        // Whether a line going along d goes into the ground at this triangle, or comes out of it.
        bool EntersTerrain( const geo::World& w, int tri, Vec3 d )
        {
            const auto& idx = w.terrain.triangles[ size_t( tri ) ];
            const Vec3 p0 = w.terrain.vertices[ size_t( idx[ 0 ] ) ], p1 = w.terrain.vertices[ size_t( idx[ 1 ] ) ], p2 = w.terrain.vertices[ size_t( idx[ 2 ] ) ];
            const Vec3 e1 = p1 - p0, e2 = p2 - p0;
            const Vec3 n{ e1.y * e2.z - e1.z * e2.y, e1.z * e2.x - e1.x * e2.z, e1.x * e2.y - e1.y * e2.x };
            return Dot( n, d ) < 0.0f;
        }

        constexpr float kNoWayDb[ 3 ] = { 23.0f, 30.0f, 40.0f };   // what the way round costs when none was found
        constexpr float kEndSlack = 0.999f;         // hits at the very end of a ray don't count

        // Evenly spread unit directions (Fibonacci sphere); index 0 is the centre (no offset).
        std::vector<Vec3> SamplePattern()
        {
            std::vector<Vec3> p;
            p.push_back( { 0.0f, 0.0f, 0.0f } );
            const float golden = 3.14159265f * ( 3.0f - std::sqrt( 5.0f ) );
            const int n = kMaxSamples - 1;
            for ( int i = 0; i < n; i++ )
            {
                const float z = 1.0f - 2.0f * ( float( i ) + 0.5f ) / float( n );
                const float r = std::sqrt( std::max( 0.0f, 1.0f - z * z ) );
                const float a = golden * float( i );
                p.push_back( { r * std::cos( a ), r * std::sin( a ), z } );
            }
            return p;
        }

        float Length( Vec3 v ) { return std::sqrt( Dot( v, v ) ); }

        // Where the corner search starts for a sound: its position, or, when that sits inside a
        // solid (an origin 1 unit into a floor or displacement, a sound in a wall), a point just out
        // of it. Every leg from inside a solid is blocked.
        Vec3 OutOfSolid( const geo::World& w, Vec3 listener, Vec3 source )
        {
            // Just under the ground (terrain has no inside; places come rounded to half a unit): on top.
            if ( !w.terrain.triangles.empty() )
            {
                const Vec3 ways[] = { { 0, 0, 8 }, { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 } };
                for ( const Vec3& way : ways )
                    if ( const float t = w.OutOfGround( source, source + way ); t >= 0.0f ) return source + way * t + way * ( 1.0f / Length( way ) );
            }
            // (A little margin: a point a hair's breadth inside a face blocks every ray, too.)
            constexpr float kFace = 0.05f;
            if ( !w.InsideBlockingSolid( source, kFace ) ) return source;
            // The shortest way out, so a sound sunk a little into a floor comes out on top of it, not
            // under it because you are down there: up first, then whichever way is most towards you (a
            // sound in the middle of a wall is on your side of it).
            const Vec3 d = listener - source;
            const float dist = std::sqrt( Dot( d, d ) );
            const Vec3 toward = dist > 1.0f ? d * ( 1.0f / dist ) : Vec3{ 0, 0, 1 };
            const Vec3 ways[] = { toward, { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, -1 } };
            for ( float step : { 2.0f, 4.0f, 8.0f, 16.0f, 24.0f, 32.0f, 40.0f, 48.0f, 56.0f, 64.0f } )
            {
                const Vec3 up = source + Vec3{ 0, 0, step };
                if ( !w.InsideBlockingSolid( up, kFace ) ) return up;
                const Vec3* best = nullptr;
                for ( const Vec3& way : ways )
                    if ( ( !best || Dot( way, toward ) > Dot( *best, toward ) ) && !w.InsideBlockingSolid( source + way * step, kFace ) ) best = &way;
                if ( best ) return source + *best * step;
            }
            return source;
        }

        constexpr float kBendRange = 1200.0f;            // units (30 m) the fans reach
        constexpr float kBendMaxDetour = 1000.0f;        // units: longer detours aren't looked for
        constexpr float kLegDetour = 1500.0f;            // ... on a way through the rooms
        constexpr int kLegCubes = 6000, kLegRays = 500;  // a pass's search for ways round, in cubes looked at; what the rays of one search count for
        constexpr float kBandHz[ 3 ] = { 400.0f, 2500.0f, 10000.0f };   // the bands' middles

        // Whether the segment a-b passes through the box (slabs), to skip a moving object's own tests
        // when a ray misses it: most are nowhere near a given ray (round 14: 120 props made a clear
        // line 80 times dearer).
        bool SegmentMeetsBox( Vec3 a, Vec3 b, Vec3 mins, Vec3 maxs, float& t0, float& t1 )
        {
            t0 = 0.0f;
            t1 = 1.0f;
            const float o[ 3 ] = { a.x, a.y, a.z }, d[ 3 ] = { b.x - a.x, b.y - a.y, b.z - a.z };
            const float lo[ 3 ] = { mins.x, mins.y, mins.z }, hi[ 3 ] = { maxs.x, maxs.y, maxs.z };
            for ( int i = 0; i < 3; i++ )
            {
                if ( std::fabs( d[ i ] ) < 1e-12f )
                {
                    if ( o[ i ] < lo[ i ] || o[ i ] > hi[ i ] ) return false;
                    continue;
                }
                const float inv = 1.0f / d[ i ];
                float ta = ( lo[ i ] - o[ i ] ) * inv, tb = ( hi[ i ] - o[ i ] ) * inv;
                if ( ta > tb ) std::swap( ta, tb );
                t0 = std::max( t0, ta );
                t1 = std::min( t1, tb );
                if ( t0 > t1 ) return false;
            }
            return true;
        }

        bool SegmentMeetsBox( Vec3 a, Vec3 b, Vec3 mins, Vec3 maxs )
        {
            float t0, t1;
            return SegmentMeetsBox( a, b, mins, maxs, t0, t1 );
        }

        bool InBox( Vec3 p, Vec3 mins, Vec3 maxs, float margin )
        {
            return p.x > mins.x - margin && p.x < maxs.x + margin && p.y > mins.y - margin && p.y < maxs.y + margin && p.z > mins.z - margin && p.z < maxs.z + margin;
        }

        constexpr float kTouching = 4.0f;    // units between two objects that stand as one
        constexpr float kInside = 4.0f;      // units: your ear this near an object counts as in it; a sound this deep in one doesn't come out
        constexpr size_t kFewObjects = 8;    // so many are looked at one by one
    }

    void Occlusion::ObjectSet::Finish()
    {
        const size_t n = items.size();
        std::vector<Vec3> mins( n ), maxs( n );
        for ( size_t i = 0; i < n; i++ ) { mins[ i ] = items[ i ].mins; maxs[ i ] = items[ i ].maxs; items[ i ].clustered = false; }
        if ( n > kFewObjects ) bvh.Build( mins, maxs );
        // What touches what: swept along x, joined up. Doors and other parts of the map stay out of it.
        std::vector<int> parent( n ), order;
        for ( size_t i = 0; i < n; i++ )
        {
            parent[ i ] = int( i );
            if ( items[ i ].model < 0 ) order.push_back( int( i ) );
        }
        auto root = [ & ]( int i )
        {
            while ( parent[ size_t( i ) ] != i ) { parent[ size_t( i ) ] = parent[ size_t( parent[ size_t( i ) ] ) ]; i = parent[ size_t( i ) ]; }
            return i;
        };
        std::sort( order.begin(), order.end(), [ & ]( int a, int b ) { return items[ size_t( a ) ].mins.x < items[ size_t( b ) ].mins.x; } );
        for ( size_t i = 0; i < order.size(); i++ )
        {
            const Object& a = items[ size_t( order[ i ] ) ];
            for ( size_t j = i + 1; j < order.size(); j++ )
            {
                const Object& b = items[ size_t( order[ j ] ) ];
                if ( b.mins.x > a.maxs.x + kTouching ) break;
                if ( b.mins.y > a.maxs.y + kTouching || b.maxs.y < a.mins.y - kTouching || b.mins.z > a.maxs.z + kTouching || b.maxs.z < a.mins.z - kTouching ) continue;
                parent[ size_t( root( order[ j ] ) ) ] = root( order[ i ] );
            }
        }
        for ( size_t i = 0; i < n; i++ )
        {
            const size_t r = size_t( root( int( i ) ) );
            if ( r == i ) continue;
            const Object& o = items[ i ];
            mins[ r ] = { std::min( mins[ r ].x, o.mins.x ), std::min( mins[ r ].y, o.mins.y ), std::min( mins[ r ].z, o.mins.z ) };
            maxs[ r ] = { std::max( maxs[ r ].x, o.maxs.x ), std::max( maxs[ r ].y, o.maxs.y ), std::max( maxs[ r ].z, o.maxs.z ) };
            items[ r ].clustered = items[ i ].clustered = true;
        }
        for ( size_t i = 0; i < n; i++ )
        {
            const size_t r = size_t( root( int( i ) ) );
            items[ i ].clusterMins = mins[ r ];
            items[ i ].clusterMaxs = maxs[ r ];
        }
    }

    int Occlusion::ObjectSet::Find( int key ) const
    {
        for ( size_t i = 0; i < items.size(); i++ ) if ( items[ i ].key == key ) return int( i );
        return -1;
    }

    template <class F> void Occlusion::EachCrossed( const Snapshot& s, Vec3 a, Vec3 b, F&& visit )
    {
        if ( !s.objects || s.objects->items.empty() ) return;
        const std::vector<Object>& items = s.objects->items;
        auto one = [ & ]( int i )
        {
            const Object& o = items[ size_t( i ) ];
            if ( !SegmentMeetsBox( a, b, o.mins, o.maxs ) ) return;
            if ( o.group != 0 && ( o.group == s.group || o.group == s.ownGroup ) ) return;
            if ( std::find( s.inside.begin(), s.inside.end(), i ) != s.inside.end() ) return;
            const geo::ModelGeometry* g = o.model > 0 ? &s.world->models[ size_t( o.model ) ] : o.hulls.get();
            if ( g ) visit( o, *g );
        };
        if ( items.size() <= kFewObjects ) for ( size_t i = 0; i < items.size(); i++ ) one( int( i ) );
        else s.objects->bvh.Query( a, b, one );
    }

    bool Occlusion::InsideObject( const Snapshot& s, Vec3 p )
    {
        bool in = false;
        EachCrossed( s, p, p + Vec3{ 0.01f, 0.01f, 0.01f }, [ & ]( const Object& o, const geo::ModelGeometry& g )
        {
            const Vec3 lp = o.transform.ApplyInverse( p );
            for ( size_t k = 0; k < g.solids.size() && !in; k++ ) in = g.solids[ k ].kind == geo::SolidKind::Block && geo::PointInside( g.solids[ k ], lp );
        } );
        return in;
    }

    bool Occlusion::OnlyThings( const Snapshot& s, Vec3 a, Vec3 b )
    {
        if ( !s.objects || s.objects->items.empty() || s.world->Blocked( a, b, kEndSlack ) ) return false;
        bool only = true;
        EachCrossed( s, a, b, [ & ]( const Object& o, const geo::ModelGeometry& g )
        {
            if ( o.thing || !only ) return;
            const Vec3 la = o.transform.ApplyInverse( a ), lb = o.transform.ApplyInverse( b );
            float t0, t1;
            for ( const geo::ConvexSolid& solid : g.solids )
                if ( solid.kind == geo::SolidKind::Block && geo::ClipSegment( solid, la, lb, t0, t1 ) ) { only = false; return; }
        } );
        return only;
    }

    bool Occlusion::Blockers( const Snapshot& s, Vec3 a, Vec3 b, std::vector<std::pair<float, float>>& out )
    {
        out.clear();
        bool things = false;
        s.world->TraceSolids( a, b, [ & ]( const geo::ConvexSolid& solid, float t0, float t1 )
        {
            if ( solid.kind != geo::SolidKind::Block || t0 >= kEndSlack ) return;
            if ( solid.thing ) things = true; else out.push_back( { t0, t1 } );
        } );
        // Hills are their surface alone: each from where the line goes in to where it comes out.
        std::vector<std::pair<float, bool>> ground;
        s.world->TraceTerrain( a, b, [ & ]( int tri, float t ) { if ( t < kEndSlack ) ground.push_back( { t, EntersTerrain( *s.world, tri, b - a ) } ); } );
        std::sort( ground.begin(), ground.end() );
        float in = -1.0f;
        for ( const auto& [ t, enters ] : ground )
            if ( enters ) { if ( in < 0.0f ) in = t; }
            else { out.push_back( { std::max( 0.0f, in ), t } ); in = -1.0f; }
        if ( in >= 0.0f ) out.push_back( { in, 1.0f } );
        EachCrossed( s, a, b, [ & ]( const Object& o, const geo::ModelGeometry& g )
        {
            const Vec3 la = o.transform.ApplyInverse( a ), lb = o.transform.ApplyInverse( b );
            g.bvh.Query( la, lb, [ & ]( int i )
            {
                float t0, t1;
                const geo::ConvexSolid& solid = g.solids[ size_t( i ) ];
                if ( solid.kind != geo::SolidKind::Block || !geo::ClipSegment( solid, la, lb, t0, t1 ) || t0 >= kEndSlack ) return;
                if ( o.thing ) things = true; else out.push_back( { t0, t1 } );
            } );
        } );
        // Less than 0.3 m apart: one obstacle.
        std::sort( out.begin(), out.end() );
        const float gap = 0.3f / std::max( 0.3f, UnitsToMetres( Length( b - a ) ) );
        size_t n = 0;
        for ( const auto& span : out )
            if ( n > 0 && span.first <= out[ n - 1 ].second + gap ) out[ n - 1 ].second = std::max( out[ n - 1 ].second, span.second );
            else out[ n++ ] = span;
        out.resize( n );
        return things;
    }

    float Occlusion::Broad( const Snapshot& s, Vec3 a, Vec3 b, Vec3 corner, const std::vector<std::pair<float, float>>& blockers ) const
    {
        const Vec3 d = b - a;
        const float flat = std::sqrt( d.x * d.x + d.y * d.y ), length = Length( d );
        if ( length < 1.0f ) return 0.0f;
        const Vec3 side = flat > 1.0f ? Vec3{ -d.y / flat, d.x / flat, 0.0f } : Vec3{ 1.0f, 0.0f, 0.0f };
        const Vec3 up = Vec3{ -d.z * side.y, d.z * side.x, d.x * side.y - d.y * side.x } * ( 1.0f / length );
        // Each obstacle by itself, from 4 m before it to 4 m behind it but no more than halfway to the next (two
        // trunks one behind the other are two trunks, not a house), and the broadest counts. From closer by, the
        // end of a fence at an angle would lie further along the line than either point, and hide them from
        // each other however far to the side. Beyond sixteen on a line: the first sixteen.
        const float metre = 1.0f / ( length * kMetresPerUnit );
        float broadest = 0.0f;
        std::vector<std::pair<float, float>> own;
        for ( size_t i = 0; i < blockers.size() && i < 16 && broadest < 1.0f; i++ )
        {
            const auto [ in, out ] = blockers[ i ];
            const float before = i > 0 ? 0.5f * ( blockers[ i - 1 ].second + in ) : 0.0f, after = i + 1 < blockers.size() ? 0.5f * ( out + blockers[ i + 1 ].first ) : 1.0f;
            const Vec3 from = a + d * std::max( in - 4.0f * metre, before ), to = a + d * std::min( out + 4.0f * metre, after );
            const Vec3 middle = a + d * ( 0.5f * ( in + out ) );
            const auto open = [ & ]( Vec3 p, Vec3 q ) { Blockers( s, p, q, own ); return own.empty(); };   // (cars and crates aside)
            const auto past = [ & ]( Vec3 way, float metres )
            {
                const Vec3 p = middle + way * ( metres / kMetresPerUnit );
                return open( from, p ) && open( p, to );
            };
            if ( past( side, 0.5f ) && past( side * -1.0f, 0.5f ) ) continue;   // a trunk, a post: 1 m at most
            // How far it goes that way, in metres, looking no further than `most`.
            const auto reach = [ & ]( Vec3 way, float most )
            {
                float blocked = 0.0f, clear = 0.0f;
                for ( const float at : { 0.5f, 1.0f, 2.0f, 4.0f } )
                {
                    if ( at > most ) break;
                    if ( past( way, at ) ) { clear = at; break; }
                    blocked = at;
                }
                if ( clear <= 0.0f ) return 4.0f;
                for ( int k = 0; k < 2; k++ ) { const float mid = 0.5f * ( blocked + clear ); ( past( way, mid ) ? clear : blocked ) = mid; }
                return 0.5f * ( blocked + clear );
            };
            const auto size = []( float width ) { return std::clamp( ( width - 1.0f ) / 3.0f, 0.0f, 1.0f ); };
            // Sideways first away from the corner: a building goes on there. The nearer end counts too: a trunk
            // against a house wall, or the last bit of a corner, still lets sound past on that side.
            const Vec3 away = side * ( Dot( corner - middle, side ) > 0.0f ? -1.0f : 1.0f );
            const float one = reach( away, 4.0f ), other = reach( away * -1.0f, one >= 4.0f ? 1.0f : 4.0f );
            float here = std::min( size( one + other ), std::clamp( std::min( one, other ), 0.0f, 1.0f ) );
            // Up and down one end is enough: things stand on the ground.
            if ( here > broadest )
            {
                const float down = reach( up * -1.0f, 4.0f );
                if ( down < 4.0f ) here = std::min( here, size( down + reach( up, 4.0f ) ) );
            }
            broadest = std::max( broadest, here );
        }
        return broadest;
    }

    float Occlusion::BroadHeld( const Snapshot& s, Vec3 a, Vec3 b, Vec3 corner, const std::vector<std::pair<float, float>>& blockers, float& place ) const
    {
        if ( !s.width ) return Broad( s, a, b, corner, blockers );
        Width& w = *s.width;
        const bool first = w.value < 0.0f;
        if ( first || w.pass - w.looked >= 4 )
        {
            w.seen = Broad( s, a, b, corner, blockers );
            w.seenPlace = place;
            w.looked = w.pass;
        }
        if ( first ) { w.value = w.seen; w.place = w.seenPlace; }
        else if ( w.followed != w.pass )
        {
            w.value += 0.085f * ( w.seen - w.value );
            w.place += 0.085f * ( w.seenPlace - w.place );
        }
        w.followed = w.pass;
        place = w.place;
        return w.value;
    }

    void Occlusion::Aim( Snapshot& s, Vec3& listener, Vec3& source, int group )
    {
        s.group = group;
        s.inside.clear();
        if ( !s.world ) return;
        // An ear in a wall (noclip, a camera in the floor): just out of it.
        if ( s.world->InsideBlockingSolid( listener ) ) listener = OutOfSolid( *s.world, source, listener );
        source = OutOfSolid( *s.world, listener, source );
        if ( !s.objects ) return;
        const std::vector<Object>& items = s.objects->items;
        for ( size_t i = 0; i < items.size(); i++ )
        {
            const Object& o = items[ i ];
            const bool ear = InBox( listener, o.mins, o.maxs, kInside ), sound = InBox( source, o.mins, o.maxs, 0.0f );
            if ( !ear && !sound ) continue;
            if ( o.group != 0 && ( o.group == s.group || o.group == s.ownGroup ) ) continue;   // never counts for it
            const geo::ModelGeometry* g = o.model > 0 ? &s.world->models[ size_t( o.model ) ] : o.hulls.get();
            if ( !g ) continue;
            auto in = [ & ]( Vec3 p, float margin )
            {
                const Vec3 lp = o.transform.ApplyInverse( p );
                for ( const geo::ConvexSolid& solid : g->solids )
                    if ( solid.kind == geo::SolidKind::Block && geo::PointInside( solid, lp, margin ) ) return true;
                return false;
            };
            if ( ear && in( listener, kInside ) ) { s.inside.push_back( int( i ) ); continue; }
            if ( !sound || !in( source, 0.05f ) ) continue;
            // Feet a little into a lift's floor or a crate's lid: on top of it. (Until beta13 a sound
            // within 4 units of an object counted as in it, and steps on a lift came through its floor.)
            const Vec3 d = listener - source;
            const Vec3 toward = d * ( 1.0f / std::max( 1.0f, Length( d ) ) );
            bool out = false;
            for ( float step : { 2.0f, kInside } )
                for ( const Vec3& way : { Vec3{ 0, 0, 1 }, toward, Vec3{ 1, 0, 0 }, Vec3{ -1, 0, 0 }, Vec3{ 0, 1, 0 }, Vec3{ 0, -1, 0 } } )
                    if ( !out && !in( source + way * step, 0.05f ) && !s.world->InsideBlockingSolid( source + way * step ) ) { source = source + way * step; out = true; }
            if ( !out ) s.inside.push_back( int( i ) );   // deep in it: a radio in a car, a door's own lock
        }
    }

    // First thing in the way along a->b, the world's and moving ones alike; 1 when clear.
    float Occlusion::FirstHit( const Snapshot& s, Vec3 a, Vec3 b )
    {
        float best = s.world->FirstHit( a, b );
        EachCrossed( s, a, b, [ & ]( const Object& o, const geo::ModelGeometry& g )
        {
            const Vec3 la = o.transform.ApplyInverse( a ), lb = o.transform.ApplyInverse( b );
            g.bvh.Each( la, lb, best, [ & ]( int i )
            {
                float t0, t1;
                const geo::ConvexSolid& solid = g.solids[ size_t( i ) ];
                if ( solid.kind == geo::SolidKind::Block && geo::ClipSegment( solid, la, lb, t0, t1 ) && t0 < best ) best = t0;
                return false;
            } );
        } );
        return best;
    }

    // Where a sound is looked for from the listener: a little towards them, off what it sits on or
    // leans against, with room round it for the sample points (radius) - always on its own side of a
    // floor or a wall. (Until beta12 it stepped towards the listener till it was in the open: through
    // the floor for someone below, and entities' sounds are at their feet, so steps and shots upstairs
    // came down as if there were no floor.) source: as Aim placed it.
    Vec3 Occlusion::ProbePoint( const Snapshot& s, Vec3 listener, Vec3 source, float radius )
    {
        // How far `way` (unit) goes from p before something solid, at most `most`.
        auto room = [ & ]( Vec3 p, Vec3 way, float most )
        {
            const float t = FirstHit( s, p, p + way * ( most + 1.0f ) );
            return t >= 1.0f ? most : std::clamp( t * ( most + 1.0f ) - 1.0f, 0.0f, most );
        };
        Vec3 p = source;
        const Vec3 d = listener - p;
        const float dist = std::sqrt( Dot( d, d ) );
        if ( dist > 1.0f )
        {
            const float step = std::min( kProbeOffsetUnits, dist * 0.5f );
            const float t = FirstHit( s, p, p + d * ( step / dist ) );
            p = p + d * ( ( t >= 1.0f ? step : std::max( 0.0f, step * t - 0.5f ) ) / dist );
        }
        const float want = radius + 1.0f;
        for ( const Vec3 axis : { Vec3{ 0, 0, 1 }, Vec3{ 1, 0, 0 }, Vec3{ 0, 1, 0 } } )
        {
            const float back = FirstHit( s, p, p - axis * want ), ahead = FirstHit( s, p, p + axis * want );
            if ( back >= 1.0f && ahead >= 1.0f ) continue;
            // Off the one it touches as far as there is room; in the middle between two.
            p = p + axis * ( back < 1.0f && ahead < 1.0f ? 0.5f * want * ( ahead - back ) : back < 1.0f ? room( p, axis, want * ( 1.0f - back ) ) : -room( p, axis * -1.0f, want * ( 1.0f - ahead ) ) );
        }
        return p;
    }

    void Occlusion::Place( Object& o, const geo::Transform& transform )
    {
        o.transform = transform;
        // The 8 corners of its own box placed, a unit wider than that (rounding in the transforms).
        o.mins = { 1e30f, 1e30f, 1e30f };
        o.maxs = { -1e30f, -1e30f, -1e30f };
        for ( int c = 0; c < 8; c++ )
        {
            const Vec3 w = transform.Apply( { ( c & 1 ) ? o.localMaxs.x : o.localMins.x, ( c & 2 ) ? o.localMaxs.y : o.localMins.y, ( c & 4 ) ? o.localMaxs.z : o.localMins.z } );
            o.mins = { std::min( o.mins.x, w.x ), std::min( o.mins.y, w.y ), std::min( o.mins.z, w.z ) };
            o.maxs = { std::max( o.maxs.x, w.x ), std::max( o.maxs.y, w.y ), std::max( o.maxs.z, w.z ) };
        }
        o.mins = o.mins - Vec3{ 1.0f, 1.0f, 1.0f };
        o.maxs = o.maxs + Vec3{ 1.0f, 1.0f, 1.0f };
    }

    namespace
    {
        // Through a wall of the reference thickness (amplitude).
        float AtReference( const AcousticMaterial& m, int band, bool quiet )
        {
            return quiet && m.quiet[ band ] >= 0.0f ? std::min( 1.0f, m.quiet[ band ] ) : std::sqrt( std::clamp( m.transmission[ band ], 0.0f, 1.0f ) );
        }
    }

    float LoudShare( int level ) { return std::clamp( float( level - 75 ) / 65.0f, 0.0f, 1.0f ); }

    void WallPasses( const float loud[ 3 ], const float quiet[ 3 ], float loudShare, float through, float out[ 3 ] )
    {
        for ( int b = 0; b < 3; b++ )
        {
            const float any = std::min( 1.0f, loud[ b ] * through );
            const float real = through > 1.0f ? std::pow( quiet[ b ], 1.0f / through ) : quiet[ b ] * through;
            out[ b ] = real >= any || loudShare >= 1.0f ? any : loudShare <= 0.0f ? real : any * std::pow( real / any, 1.0f - loudShare );
        }
    }

    void MaterialTransmission( const AcousticMaterial& m, float metres, float out[ 3 ], bool quiet )
    {
        // Steam Audio's material values are fractions of energy; the direct effect takes
        // amplitude coefficients, hence the square root. Thicker than the reference loses
        // 6 dB per doubling (mass law); thinner gains back up to no loss at all.
        for ( int b = 0; b < 3; b++ )
        {
            const float amp = AtReference( m, b, quiet );
            if ( m.open )
            {
                out[ b ] = amp;
                continue;
            }
            // (Map brushes are often far thicker than the wall they stand for: a pane of glass, a steel
            // plate, a board. For quiet sounds only so much of it counts.)
            const float t = std::max( quiet && m.most > 0.0f ? std::min( metres, m.most * m.referenceMetres ) : metres, 0.005f );
            out[ b ] = std::min( 1.0f, amp * ( m.referenceMetres / t ) );
        }
    }

    void LayersTransmission( const std::vector<AcousticMaterial>& materials, const Layer* layers, size_t count, float metres, float out[ 3 ], bool quiet )
    {
        if ( count == 1 )
        {
            MaterialTransmission( materials[ size_t( layers[ 0 ].material ) ], ( layers[ 0 ].t1 - layers[ 0 ].t0 ) * metres * layers[ 0 ].square, out, quiet );
            return;
        }
        // Between every two edges, the heaviest layer there is.
        double heavy[ 3 ] = { 0.0, 0.0, 0.0 }, thick = 0.0;
        float open[ 3 ] = { 1.0f, 1.0f, 1.0f };   // grates and the like: the most closed of them, once
        for ( size_t i = 0; i < count; i++ )
        {
            const AcousticMaterial& m = materials[ size_t( layers[ i ].material ) ];
            if ( m.open )
                for ( int b = 0; b < 3; b++ ) open[ b ] = std::min( open[ b ], AtReference( m, b, quiet ) );
        }
        float at = -1.0f;
        for ( ;; )
        {
            float from = 2.0f, to = 2.0f;   // the next stretch between two edges
            for ( size_t i = 0; i < count; i++ )
                for ( const float edge : { layers[ i ].t0, layers[ i ].t1 } )
                    if ( edge > at ) from = std::min( from, edge );
            for ( size_t i = 0; i < count; i++ )
                for ( const float edge : { layers[ i ].t0, layers[ i ].t1 } )
                    if ( edge > from ) to = std::min( to, edge );
            if ( to > 1.5f ) break;
            double most[ 3 ] = { 0.0, 0.0, 0.0 }, square = 0.0;
            for ( size_t i = 0; i < count; i++ )
            {
                const Layer& l = layers[ i ];
                const AcousticMaterial& m = materials[ size_t( l.material ) ];
                if ( m.open || l.t0 > from || l.t1 < to ) continue;
                // (Only so much of a layer counts for quiet sounds, spread over all of it.)
                const double own = double( l.t1 - l.t0 ) * metres * double( l.square );
                const double counts = quiet && m.most > 0.0f ? std::min( 1.0, double( m.most * m.referenceMetres ) / std::max( 1e-6, own ) ) : 1.0;
                for ( int b = 0; b < 3; b++ )
                {
                    const double amp = std::max( 1e-6, double( AtReference( m, b, quiet ) ) );
                    most[ b ] = std::max( most[ b ], double( l.square ) * counts / ( amp * double( m.referenceMetres ) ) );
                }
                square = std::max( square, double( l.square ) );
            }
            const double length = double( to - from ) * metres;
            for ( int b = 0; b < 3; b++ ) heavy[ b ] += most[ b ] * length;
            thick += square * length;
            at = from;
        }
        const double least = thick > 0.0 ? std::max( 1.0, 0.005 / thick ) : 1.0;   // as MaterialTransmission: 5 mm at least
        for ( int b = 0; b < 3; b++ ) out[ b ] = open[ b ] * float( heavy[ b ] > 0.0 ? std::min( 1.0, 1.0 / ( heavy[ b ] * least ) ) : 1.0 );
    }

    Occlusion::Occlusion( int slots ) : m_inputs( size_t( slots ) ), m_slots( size_t( slots ) ), m_pattern( SamplePattern() ), m_bendCache( size_t( slots ) ),
        m_propagation( std::make_unique<PropagationSlot[]>( size_t( slots ) ) ), m_early( std::make_unique<EarlySlot[]>( size_t( slots ) ) ) {}

    void Occlusion::SetSoundMap( std::shared_ptr<const soundmap::SoundMap> map, std::shared_ptr<const soundmap::Propagator> built )
    {
        if ( built && ( !map || &built->Map() != map.get() ) ) built.reset();
        auto outdoors = map ? std::make_shared<const std::vector<float>>( soundmap::OutdoorPlaces( *map ) ) : nullptr;
        std::lock_guard<std::mutex> lock( m_mutex );
        m_doorOpen.assign( map ? map->doors.size() : 0, 1.0f );
        m_builtPropagator = std::move( built );
        m_soundMap = std::move( map );
        m_outdoors = std::move( outdoors );
        if ( !m_soundMap ) m_listenerRegion = -1;
    }

    void Occlusion::SetDoorOpen( int door, float open )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        if ( door >= 0 && size_t( door ) < m_doorOpen.size() ) m_doorOpen[ size_t( door ) ] = std::clamp( open, 0.0f, 1.0f );
    }

    bool Occlusion::PropagationFor( uint32_t slot, uint16_t generation, soundmap::Propagation& out ) const
    {
        if ( slot >= m_slots.size() ) return false;
        const PropagationSlot& ps = m_propagation[ slot ];
        for ( int attempt = 0; attempt < 3; attempt++ )
        {
            const uint32_t before = ps.sequence.load( std::memory_order_acquire );
            if ( before & 1u ) continue;   // being written
            const uint16_t g = ps.generation;
            const soundmap::Propagation copy = ps.data;
            std::atomic_thread_fence( std::memory_order_acquire );
            if ( ps.sequence.load( std::memory_order_relaxed ) != before ) continue;
            if ( g != generation ) return false;
            out = copy;   // not valid: outside the map now (until beta13 the last way in it stayed for good)
            return true;
        }
        return false;
    }

    bool Occlusion::EarlyFor( uint32_t slot, uint16_t generation, early::Paths& out ) const
    {
        if ( slot >= m_slots.size() ) return false;
        const EarlySlot& es = m_early[ slot ];
        for ( int attempt = 0; attempt < 3; attempt++ )
        {
            const uint32_t before = es.sequence.load( std::memory_order_acquire );
            if ( before & 1u ) continue;   // being written
            const uint16_t g = es.generation;
            const early::Paths copy = es.data;
            std::atomic_thread_fence( std::memory_order_acquire );
            if ( es.sequence.load( std::memory_order_relaxed ) != before ) continue;
            if ( g != generation || copy.count < 0 || copy.count > early::kMaxPaths ) return false;
            out = copy;
            return true;
        }
        return false;
    }

    early::Paths Occlusion::ComputeEarly( Vec3 listener, Vec3 source ) const
    {
        Snapshot s = Take();
        if ( !s.world || !s.materials ) return {};
        Aim( s, listener, source, 0 );
        std::vector<early::Surface> surfaces;
        for ( int turn = 0; turn < early::kTurns; turn++ ) early::FindSurfaces( *s.world, *s.materials, listener, surfaces, turn );
        return early::Reflect( *s.world, *s.materials, surfaces, listener, source,
            [ & ]( Vec3 a, Vec3 b ) { return Visibility( s, a, b ) > 0.5f; } );
    }

    float EdgeLossDb( float excessMetres, float hz )
    {
        const float n = 2.0f * std::max( 0.0f, excessMetres ) * hz / 343.0f;
        return std::clamp( 10.0f * std::log10( 3.0f + 20.0f * n ), 0.0f, 25.0f );
    }

    float ThingLossDb( float excessMetres, float turnDegrees, int band, float strength )
    {
        constexpr float kMost[ 3 ] = { 3.0f, 6.0f, 12.0f };
        const float edge = std::max( 0.0f, EdgeLossDb( excessMetres, kBandHz[ band ] ) - 4.0f );
        return std::min( edge, kMost[ band ] * strength ) * std::clamp( turnDegrees / 25.0f, 0.0f, 1.0f );
    }

    Occlusion::~Occlusion()
    {
        Stop();
    }

    void Occlusion::Start()
    {
        if ( m_thread.joinable() ) return;
        {
            std::lock_guard<std::mutex> lock( m_mutex );
            m_stop = false;
            m_running = true;
        }
        m_thread = std::thread( [ this ] { Worker(); } );
    }

    void Occlusion::Stop()
    {
        {
            std::lock_guard<std::mutex> lock( m_mutex );
            m_stop = true;
        }
        m_cv.notify_all();
        if ( m_thread.joinable() ) m_thread.join();
        std::lock_guard<std::mutex> lock( m_mutex );
        m_running = false;
    }

    void Occlusion::SetWorld( std::shared_ptr<const geo::World> world, std::vector<AcousticMaterial> materials )
    {
        if ( materials.empty() ) materials.push_back( AcousticMaterial{ "generic" } );
        AcousticMaterial grate;
        grate.name = "grate";
        grate.open = true;
        grate.transmission[ 0 ] = 0.8f;   // a fence or grille: a small, slightly bright loss
        grate.transmission[ 1 ] = 0.7f;
        grate.transmission[ 2 ] = 0.6f;
        materials.push_back( grate );
        std::lock_guard<std::mutex> lock( m_mutex );
        m_grateMaterial = int( materials.size() - 1 );
        m_world = std::move( world );
        m_materials = std::make_shared<const std::vector<AcousticMaterial>>( std::move( materials ) );
        m_objects = std::make_shared<const ObjectSet>();
        m_moved.clear();
        m_shapes.clear();
        for ( auto& s : m_slots ) s.valid = false;
        m_worldFlag = m_world != nullptr;
    }

    void Occlusion::ClearWorld()
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        m_world.reset();
        m_objects.reset();
        m_moved.clear();
        m_shapes.clear();
        for ( auto& s : m_slots ) s.valid = false;
        m_worldFlag = false;
    }

    bool Occlusion::HasWorld() const
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        return m_world != nullptr;
    }

    void Occlusion::SetSettings( const OcclusionSettings& settings )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        m_settings = settings;
        m_settings.samples = std::clamp( m_settings.samples, 1, kMaxSamples );
        m_settings.rateHz = std::clamp( m_settings.rateHz, 5.0f, 120.0f );
    }

    void Occlusion::SetListener( Vec3 ear )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        m_listener = ear;
    }

    void Occlusion::SetSource( uint32_t slot, uint16_t generation, Vec3 position, int group, int level )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        if ( slot >= m_inputs.size() ) return;
        SourceInput& in = m_inputs[ slot ];
        if ( in.generation != generation )
        {
            m_slots[ slot ].valid = false;
            in.group = 0;
            in.level = 75;
            m_newSource = true;   // a new sound: a pass now, not at the next tick (it may be waiting for it)
            m_cv.notify_all();
        }
        if ( group >= 0 ) in.group = group;   // it can change: a friend who talks gets into a car
        if ( level >= 0 ) in.level = level;
        in.active = true;
        in.generation = generation;
        in.position = position;
    }

    void Occlusion::ClearSource( uint32_t slot )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        if ( slot < m_inputs.size() ) m_inputs[ slot ].active = false;
    }

    void Occlusion::SetModelObject( int key, int model, const geo::Transform& transform, int group )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        if ( !m_world || model <= 0 || model >= int( m_world->models.size() ) || m_world->models[ size_t( model ) ].solids.empty() ) return;
        Object o;
        o.key = key;
        o.group = group;
        o.model = model;
        o.localMins = { 1e30f, 1e30f, 1e30f };
        o.localMaxs = { -1e30f, -1e30f, -1e30f };
        for ( const geo::ConvexSolid& solid : m_world->models[ size_t( model ) ].solids )
        {
            o.localMins = { std::min( o.localMins.x, solid.mins.x ), std::min( o.localMins.y, solid.mins.y ), std::min( o.localMins.z, solid.mins.z ) };
            o.localMaxs = { std::max( o.localMaxs.x, solid.maxs.x ), std::max( o.localMaxs.y, solid.maxs.y ), std::max( o.localMaxs.z, solid.maxs.z ) };
        }
        Place( o, transform );
        PutObject( std::move( o ) );
    }

    void Occlusion::PutObject( Object&& o )
    {
        m_moved.erase( o.key );
        const auto current = Objects();
        auto objects = std::make_shared<ObjectSet>();
        if ( current ) objects->items = current->items;
        const int at = objects->Find( o.key );
        if ( at >= 0 ) objects->items[ size_t( at ) ] = std::move( o );
        else objects->items.push_back( std::move( o ) );
        objects->Finish();
        m_objects = objects;
    }

    bool Occlusion::MakeShape( const std::vector<std::vector<Vec3>>& hulls, int material, Shape& out )
    {
        auto g = std::make_shared<geo::ModelGeometry>();
        for ( const auto& h : hulls )
        {
            geo::ConvexSolid s;
            if ( geo::SolidFromHull( h, -1, s ) ) g->solids.push_back( std::move( s ) );
        }
        if ( g->solids.empty() ) return false;
        std::vector<Vec3> mins, maxs;
        out.mins = { 1e30f, 1e30f, 1e30f };
        out.maxs = { -1e30f, -1e30f, -1e30f };
        for ( const auto& s : g->solids )
        {
            mins.push_back( s.mins );
            maxs.push_back( s.maxs );
            out.mins = { std::min( out.mins.x, s.mins.x ), std::min( out.mins.y, s.mins.y ), std::min( out.mins.z, s.mins.z ) };
            out.maxs = { std::max( out.maxs.x, s.maxs.x ), std::max( out.maxs.y, s.maxs.y ), std::max( out.maxs.z, s.maxs.z ) };
        }
        g->bvh.Build( mins, maxs );
        out.hulls = g;
        out.material = material;
        return true;
    }

    void Occlusion::SetHullObject( int key, const std::vector<std::vector<Vec3>>& hulls, int material, const geo::Transform& transform )
    {
        Shape shape;
        if ( !MakeShape( hulls, material, shape ) ) return;
        Object o;
        o.key = key;
        o.hulls = shape.hulls;
        o.material = material;
        o.localMins = shape.mins;
        o.localMaxs = shape.maxs;
        Place( o, transform );
        std::lock_guard<std::mutex> lock( m_mutex );
        if ( m_world ) PutObject( std::move( o ) );
    }

    void Occlusion::SetShape( const std::string& name, const std::vector<std::vector<Vec3>>& hulls, int material )
    {
        Shape shape;
        if ( !MakeShape( hulls, material, shape ) ) return;
        std::lock_guard<std::mutex> lock( m_mutex );
        if ( m_world ) m_shapes[ name ] = shape;
    }

    bool Occlusion::SetShapeObject( int key, const std::string& name, int group, const geo::Transform& transform )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        const auto it = m_shapes.find( name );
        if ( !m_world || it == m_shapes.end() ) return false;
        Object o;
        o.key = key;
        o.group = group;
        o.thing = true;
        o.hulls = it->second.hulls;
        o.material = it->second.material;
        o.localMins = it->second.mins;
        o.localMaxs = it->second.maxs;
        Place( o, transform );
        PutObject( std::move( o ) );
        return true;
    }

    void Occlusion::SetOwnGroup( int group )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        m_ownGroup = group;
    }

    void Occlusion::MoveObject( int key, const geo::Transform& transform )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        if ( !m_objects || m_objects->Find( key ) < 0 ) return;
        m_moved[ key ] = transform;   // folded in by the next reader (Objects)
    }

    void Occlusion::RemoveObject( int key )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        m_moved.erase( key );
        const auto current = Objects();
        const int at = current ? current->Find( key ) : -1;
        if ( at < 0 ) return;
        auto objects = std::make_shared<ObjectSet>();
        objects->items = current->items;
        objects->items.erase( objects->items.begin() + at );
        objects->Finish();
        m_objects = objects;
    }

    std::shared_ptr<const Occlusion::ObjectSet> Occlusion::Objects() const
    {
        if ( m_moved.empty() ) return m_objects;
        if ( m_objects )
        {
            auto objects = std::make_shared<ObjectSet>();
            objects->items = m_objects->items;
            for ( Object& o : objects->items )
                if ( const auto it = m_moved.find( o.key ); it != m_moved.end() ) Place( o, it->second );
            objects->Finish();
            m_objects = objects;
        }
        m_moved.clear();
        return m_objects;
    }

    Occlusion::Snapshot Occlusion::Take( bool fold ) const
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        Snapshot s{ m_world, m_materials, fold || !m_running ? Objects() : m_objects, m_settings, m_grateMaterial, m_ownGroup };
        s.blocks = m_settings.blocks && m_settings.walls && m_soundMap;
        s.soundMap = m_soundMap;
        s.outdoors = m_outdoors;
        return s;
    }

    // 1 when nothing blocks the segment, 0 when something does.
    float Occlusion::Visibility( const Snapshot& s, Vec3 a, Vec3 b ) const
    {
        if ( s.world->Blocked( a, b, kEndSlack ) ) return 0.0f;
        bool blocked = false;
        EachCrossed( s, a, b, [ & ]( const Object& o, const geo::ModelGeometry& g )
        {
            if ( blocked ) return;
            const Vec3 la = o.transform.ApplyInverse( a ), lb = o.transform.ApplyInverse( b );
            blocked = g.bvh.Each( la, lb, kEndSlack, [ & ]( int i )
            {
                float t0, t1;
                const geo::ConvexSolid& solid = g.solids[ size_t( i ) ];
                return solid.kind == geo::SolidKind::Block && geo::ClipSegment( solid, la, lb, t0, t1 ) && t0 < kEndSlack;
            } );
        } );
        return blocked ? 0.0f : 1.0f;
    }

    void Occlusion::Transmission( const Snapshot& s, Vec3 a, Vec3 b, float out[ 3 ], std::vector<Crossing>* crossings, float* quiet ) const
    {
        out[ 0 ] = out[ 1 ] = out[ 2 ] = 1.0f;
        if ( quiet ) quiet[ 0 ] = quiet[ 1 ] = quiet[ 2 ] = 1.0f;
        const geo::World& w = *s.world;
        const auto& materials = *s.materials;
        auto materialOf = [ & ]( int surface ) -> int
        {
            if ( surface < 0 || surface >= int( w.surfaceMaterial.size() ) ) return 0;
            const int m = w.surfaceMaterial[ size_t( surface ) ];
            return ( m >= 0 && m < int( materials.size() ) ) ? m : 0;
        };

        std::vector<Layer> layers;
        w.TraceSolids( a, b, [ & ]( const geo::ConvexSolid& solid, float t0, float t1 )
        {
            if ( solid.kind == geo::SolidKind::Block ) layers.push_back( { t0, t1, materialOf( solid.surface ), geo::Squareness( solid, a, b, t0, t1 ) } );
            else if ( solid.kind == geo::SolidKind::Grate ) layers.push_back( { t0, t1, s.grateMaterial, geo::Squareness( solid, a, b, t0, t1 ) } );
        } );
        EachCrossed( s, a, b, [ & ]( const Object& o, const geo::ModelGeometry& g )
        {
            const Vec3 la = o.transform.ApplyInverse( a ), lb = o.transform.ApplyInverse( b );
            g.bvh.Query( la, lb, [ & ]( int i )
            {
                const geo::ConvexSolid& solid = g.solids[ size_t( i ) ];
                float t0, t1;
                if ( solid.kind != geo::SolidKind::Water && geo::ClipSegment( solid, la, lb, t0, t1 ) )
                {
                    const int m = ( o.material >= 0 && o.material < int( materials.size() ) ) ? o.material : materialOf( solid.surface );
                    layers.push_back( { t0, t1, m, geo::Squareness( solid, la, lb, t0, t1 ) } );
                }
            } );
        } );

        // Terrain is an open surface: pair the crossings into stretches below the ground.
        {
            struct Hit { float t; bool entering; int material; };
            std::vector<Hit> hits;
            const Vec3 d = b - a;
            w.TraceTerrain( a, b, [ & ]( int tri, float t )
            {
                hits.push_back( { t, EntersTerrain( w, tri, d ), materialOf( w.terrain.surfaces[ size_t( tri ) ] ) } );
            } );
            std::sort( hits.begin(), hits.end(), []( const Hit& x, const Hit& y ) { return x.t < y.t; } );
            float enter = -1.0f;
            int material = 0;
            for ( size_t i = 0; i < hits.size(); i++ )
            {
                if ( hits[ i ].entering )
                {
                    if ( enter < 0.0f ) { enter = hits[ i ].t; material = hits[ i ].material; }
                }
                else
                {
                    layers.push_back( { enter < 0.0f ? 0.0f : enter, hits[ i ].t, hits[ i ].material } );
                    enter = -1.0f;
                }
            }
            if ( enter >= 0.0f ) layers.push_back( { enter, 1.0f, material } );
        }
        if ( layers.empty() ) return;

        // Solids that overlap or touch are one wall; each separate wall loses on its own.
        std::sort( layers.begin(), layers.end(), []( const Layer& x, const Layer& y ) { return x.t0 < y.t0; } );
        const float lengthMetres = UnitsToMetres( Length( b - a ) );
        for ( size_t first = 0; first < layers.size(); )
        {
            float end = layers[ first ].t1;
            size_t last = first + 1, thickest = first;
            for ( ; last < layers.size() && layers[ last ].t0 <= end + 1e-4f; last++ )
            {
                end = std::max( end, layers[ last ].t1 );
                if ( layers[ last ].t1 - layers[ last ].t0 > layers[ thickest ].t1 - layers[ thickest ].t0 ) thickest = last;
            }
            if ( end > layers[ first ].t0 )
            {
                float t[ 3 ];
                LayersTransmission( materials, &layers[ first ], last - first, lengthMetres, t );
                for ( int k = 0; k < 3; k++ ) out[ k ] *= t[ k ];
                if ( quiet )
                {
                    LayersTransmission( materials, &layers[ first ], last - first, lengthMetres, t, true );
                    for ( int k = 0; k < 3; k++ ) quiet[ k ] *= t[ k ];
                }
                if ( crossings ) crossings->push_back( { layers[ thickest ].material, ( end - layers[ first ].t0 ) * lengthMetres } );
            }
            first = last;
        }
    }

    DirectPath Occlusion::ComputeWith( const Snapshot& s, Vec3 listener, Vec3 source, int samples, int level, bool floor ) const
    {
        DirectPath r;
        if ( !s.world || !s.settings.enabled ) return r;

        // Deep inside a wall (Aim found no way out): nothing sensible to compute.
        if ( s.world->InsideBlockingSolid( listener ) ) return r;

        if ( Length( listener - source ) < 1.0f ) return r;
        const float radius = s.settings.radiusMetres / kMetresPerUnit;
        const Vec3 probe = ProbePoint( s, listener, source, radius );
        const int n = std::clamp( samples, 1, kMaxSamples );
        float visible = 0.0f;
        for ( int i = 0; i < n; i++ ) visible += Visibility( s, listener, probe + m_pattern[ size_t( i ) ] * radius );
        r.occlusion = visible / float( n );

        if ( r.occlusion < 1.0f )
        {
            if ( s.settings.thickness )
            {
                const float loud = s.blocks ? LoudShare( level ) : 1.0f;
                float quiet[ 3 ] = { 1.0f, 1.0f, 1.0f };
                Transmission( s, listener, probe, r.transmission, nullptr, loud < 1.0f ? quiet : nullptr );
                WallPasses( r.transmission, quiet, loud, s.settings.through, r.transmission );
            }
            else r.transmission[ 0 ] = r.transmission[ 1 ] = r.transmission[ 2 ] = 0.0f;
            if ( floor )
                for ( int k = 0; k < 3; k++ ) r.transmission[ k ] = std::max( r.transmission[ k ], s.settings.floor[ k ] );
        }
        return r;
    }

    // In one room there is always a way round, behind a hill as behind a wall. When none was found (stairs
    // round three corners, a detour of more than kBendMaxDetour), it is taken for one just too long to find: out
    // in the open what buildings take, indoors what BendLegs gives a way it can't work out and 10 m more to go.
    // Only behind the map itself: what players or props close off may have none.
    void Occlusion::StandIn( const Snapshot& s, Vec3 listener, Vec3 source, DirectPath& r ) const
    {
        if ( !s.blocks || !s.soundMap || r.bent || r.occlusion >= 1.0f || !s.settings.thickness ) return;
        const int room = s.soundMap->RegionAt( listener );
        if ( room < 0 || s.soundMap->RegionAt( source ) != room || !s.world->Blocked( listener, source, kEndSlack ) ) return;
        const float beyond = s.outdoors && size_t( room ) < s.outdoors->size() ? s.settings.farCorners * ( *s.outdoors )[ size_t( room ) ] : 0.0f;
        const float share = soundmap::OutdoorShare( s.level );
        for ( int k = 0; k < 3; k++ )
        {
            r.bendIn[ k ] = ( 1.0f - beyond ) * kNoWayDb[ k ];
            r.bendOut[ k ] = beyond * soundmap::kOutdoorWayDb[ k ];
            r.bend[ k ] = std::pow( 10.0f, -( r.bendIn[ k ] + share * r.bendOut[ k ] ) / 20.0f );
        }
        r.bendLength = Length( source - listener ) + ( 0.4f + 0.6f * beyond ) * kBendMaxDetour;
        r.bendFrom = source;
        r.bent = true;
    }

    void Occlusion::Fan( const Snapshot& s, Vec3 origin, int azimuths, bool elevations, std::vector<Vec3>& out ) const
    {
        static const float kElev[] = { -0.25f, 0.0f, 0.45f };   // radians
        static const float kSteps[] = { 48.0f, 128.0f, 256.0f, 512.0f, 1024.0f };
        const int nElev = elevations ? 3 : 1;
        for ( int a = 0; a < azimuths; a++ )
        {
            const float yaw = 6.2831853f * ( float( a ) + 0.5f ) / float( azimuths );
            for ( int e = 0; e < nElev; e++ )
            {
                const float pitch = elevations ? kElev[ e ] : 0.0f;
                const Vec3 dir{ std::cos( yaw ) * std::cos( pitch ), std::sin( yaw ) * std::cos( pitch ), std::sin( pitch ) };
                const float free = s.world->FirstHit( origin, origin + dir * kBendRange ) * kBendRange - 24.0f;
                for ( float d : kSteps )
                    if ( d < free ) out.push_back( origin + dir * d );
                if ( free > 48.0f ) out.push_back( origin + dir * free );   // up to the wall: corners and doorways are there
            }
        }
    }

    void Occlusion::Bend( const Snapshot& s, Vec3 listener, Vec3 source, const std::vector<Vec3>& near, DirectPath& r, std::vector<Vec3>* foundCorners ) const
    {
        r.bent = false;
        const bool thorough = s.settings.cornerSearch >= 1;
        const int oneBudget = thorough ? 128 : 64;     // one-corner candidates checked
        const int edgeBudget = thorough ? 64 : 32;     // brush edges checked on their own
        const int pairBudget = thorough ? 256 : 128;   // two-corner pairs checked
        const int srcFan = thorough ? 48 : 32;          // azimuths of the fan around the sound
        const size_t pairEdges = thorough ? 128 : 64;   // nearest brush edges paired for two corners
        const float direct = Length( source - listener );
        auto clear = [ & ]( Vec3 a, Vec3 b ) { return Visibility( s, a, b ) > 0.5f; };

        // One corner: the shortest listener -> point -> sound with both legs clear. Only points
        // at least halfway to where the straight line is blocked can see round it, so the many
        // points between the listener and the wall aren't tried.
        const Vec3 along = ( source - listener ) * ( 1.0f / std::max( 1.0f, direct ) );
        const float blockedAt = s.world->FirstHit( listener, source ) * direct;
        struct Cand { float length; Vec3 p, q; };
        std::vector<Cand> one;
        std::vector<Vec3> edges;   // corners of the blocking brushes, kept apart for their own budget
        one.reserve( near.size() );
        for ( const Vec3& p : near )
        {
            if ( Dot( p - listener, along ) < 0.5f * blockedAt ) continue;
            const float l = Length( p - listener ) + Length( source - p );
            if ( l < direct + kBendMaxDetour ) one.push_back( { l, p, p } );
        }
        // And the edges of what blocks the straight line: the corners of each blocking brush (its
        // vertical edges at the line's height) just outside it, plus points over its top above both
        // where the line enters and where it leaves the brush (a roof or wall-top bend then lands at
        // the straight azimuth). Doorways and corners far away fall between the fanned rays; these don't.
        auto addEdges = [ & ]( Vec3 mins, Vec3 maxs, float t0, float t1, bool amongOthers )
        {
            const Vec3 at = listener + ( source - listener ) * t0;
            const Vec3 atOut = listener + ( source - listener ) * t1;
            const Vec3 mid = ( mins + maxs ) * 0.5f;
            auto add = [ & ]( Vec3 c )
            {
                const float l = Length( c - listener ) + Length( source - c );
                // Beside one crate of a wall of them is inside the next: not worth a try.
                if ( l >= direct + kBendMaxDetour || ( amongOthers && InsideObject( s, c ) ) ) return;
                one.push_back( { l, c, c } );
                edges.push_back( c );
            };
            // Up through a floor or a roof: the way round is over its rim, not beside it at the line's
            // height (which is inside the slab there).
            const bool flat = std::min( std::fabs( at.z - mins.z ), std::fabs( at.z - maxs.z ) ) < 1.0f && std::min( std::fabs( atOut.z - mins.z ), std::fabs( atOut.z - maxs.z ) ) < 1.0f;
            if ( flat )
                for ( float m : { 8.0f, 32.0f } )
                    for ( const Vec3& c : { Vec3{ at.x, mins.y - m, maxs.z + m }, Vec3{ at.x, maxs.y + m, maxs.z + m }, Vec3{ mins.x - m, at.y, maxs.z + m }, Vec3{ maxs.x + m, at.y, maxs.z + m } } ) add( c );
            for ( float m : { 8.0f, 32.0f } )   // just outside, and a little further (thick walls)
            {
                const Vec3 corners[] = {
                    { mins.x - m, mins.y - m, at.z }, { maxs.x + m, mins.y - m, at.z },
                    { mins.x - m, maxs.y + m, at.z }, { maxs.x + m, maxs.y + m, at.z },
                    { mid.x, mins.y - m, at.z }, { mid.x, maxs.y + m, at.z },
                    { mins.x - m, mid.y, at.z }, { maxs.x + m, mid.y, at.z },
                    { at.x, at.y, maxs.z + m }, { atOut.x, atOut.y, maxs.z + m },
                };
                for ( const Vec3& c : corners ) add( c );
            }
        };
        s.world->TraceSolids( listener, source, [ & ]( const geo::ConvexSolid& solid, float t0, float t1 )
        {
            if ( solid.kind == geo::SolidKind::Block ) addEdges( solid.mins, solid.maxs, t0, t1, false );
        } );
        // Doors and props that cross the line: the corners of their boxes (in the world) too, and of
        // all that stands together with them.
        Vec3 lastCluster{ 1e9f, 1e9f, 1e9f };
        EachCrossed( s, listener, source, [ & ]( const Object& o, const geo::ModelGeometry& g )
        {
            const Vec3 la = o.transform.ApplyInverse( listener ), lb = o.transform.ApplyInverse( source );
            const bool single = g.solids.size() == 1 && !o.clustered;
            bool crossed = false;
            g.bvh.Query( la, lb, [ & ]( int i )
            {
                const geo::ConvexSolid& solid = g.solids[ size_t( i ) ];
                float t0, t1;
                if ( solid.kind != geo::SolidKind::Block || !geo::ClipSegment( solid, la, lb, t0, t1 ) ) return;
                Vec3 mn{ 1e9f, 1e9f, 1e9f }, mx{ -1e9f, -1e9f, -1e9f };
                for ( int c = 0; c < 8; c++ )
                {
                    const Vec3 w = o.transform.Apply( { ( c & 1 ) ? solid.maxs.x : solid.mins.x, ( c & 2 ) ? solid.maxs.y : solid.mins.y, ( c & 4 ) ? solid.maxs.z : solid.mins.z } );
                    mn = { std::min( mn.x, w.x ), std::min( mn.y, w.y ), std::min( mn.z, w.z ) };
                    mx = { std::max( mx.x, w.x ), std::max( mx.y, w.y ), std::max( mx.z, w.z ) };
                }
                crossed = true;
                addEdges( mn, mx, t0, t1, !single );
            } );
            float t0, t1;
            if ( !crossed || single || Length( o.clusterMins - lastCluster ) < 0.01f || !SegmentMeetsBox( listener, source, o.clusterMins, o.clusterMaxs, t0, t1 ) ) return;
            lastCluster = o.clusterMins;
            addEdges( o.clusterMins, o.clusterMaxs, t0, t1, false );
        } );
        std::sort( one.begin(), one.end(), []( const Cand& a, const Cand& b ) { return a.length < b.length; } );
        int checks = 0;
        const Cand* found = nullptr;
        for ( const Cand& c : one )
        {
            if ( ++checks > oneBudget ) break;
            if ( clear( c.p, source ) && clear( listener, c.p ) ) { found = &c; break; }
        }
        Vec3 p, q;
        bool two = false, got = false;
        if ( found ) { p = q = found->p; got = true; }
        else
        {
            // The brush edges with their own budget (a dense fan must not crowd them out).
            std::vector<std::pair<float, Vec3>> byLength;
            for ( const Vec3& e : edges )
            {
                const float l = Length( e - listener ) + Length( source - e );
                if ( l < direct + kBendMaxDetour ) byLength.push_back( { l, e } );
            }
            std::sort( byLength.begin(), byLength.end(), []( const auto& a, const auto& b ) { return a.first < b.first; } );
            int edgeChecks = 0;
            for ( const auto& [ l, e ] : byLength )
            {
                if ( ++edgeChecks > edgeBudget ) break;
                if ( clear( e, source ) && clear( listener, e ) ) { p = q = e; got = true; break; }
            }
            if ( !got )
            {
                // Two corners: a point the listener sees and one the sound sees, that see each other.
                // First the edges the listener sees against the edges the sound sees (their own
                // budget), then a point from the fan/edges paired with the sound's fan and edges.
                // Only the edges on the shortest ways (walls in many pieces give hundreds).
                std::vector<Vec3> nearEdges;
                for ( size_t i = 0; i < byLength.size() && i < pairEdges; i++ ) nearEdges.push_back( byLength[ i ].second );
                std::vector<Vec3> le, se;
                for ( const Vec3& e : nearEdges )
                {
                    if ( clear( listener, e ) ) le.push_back( e );
                    if ( clear( e, source ) ) se.push_back( e );
                }
                std::vector<Cand> edgePairs;
                for ( const Vec3& a : le )
                    for ( const Vec3& b : se )
                    {
                        const float l = Length( a - listener ) + Length( b - a ) + Length( source - b );
                        if ( l < direct + kBendMaxDetour ) edgePairs.push_back( { l, a, b } );
                    }
                std::sort( edgePairs.begin(), edgePairs.end(), []( const Cand& a, const Cand& b ) { return a.length < b.length; } );
                int pairChecks = 0;
                for ( const Cand& c : edgePairs )
                {
                    if ( ++pairChecks > pairBudget ) break;
                    if ( clear( c.p, c.q ) ) { p = c.p; q = c.q; two = got = true; break; }
                }
                if ( !got )
                {
                    std::vector<Vec3> far;
                    Fan( s, source, srcFan, false, far );
                    far.insert( far.end(), nearEdges.begin(), nearEdges.end() );
                    std::vector<Vec3> seen = le;
                    int looks = 0;
                    for ( const Cand& c : one )
                    {
                        if ( seen.size() >= 48 || ++looks > 128 ) break;
                        if ( clear( listener, c.p ) ) seen.push_back( c.p );
                    }
                    std::vector<Cand> pairs;
                    for ( const Vec3& x : seen )
                        for ( const Vec3& f : far )
                        {
                            const float l = Length( x - listener ) + Length( f - x ) + Length( source - f );
                            if ( l < direct + kBendMaxDetour ) pairs.push_back( { l, x, f } );
                        }
                    const size_t keep = std::min<size_t>( pairs.size(), size_t( pairBudget ) );
                    std::partial_sort( pairs.begin(), pairs.begin() + std::ptrdiff_t( keep ), pairs.end(), []( const Cand& a, const Cand& b ) { return a.length < b.length; } );
                    for ( size_t i = 0; i < keep; i++ )
                    {
                        const Cand& c = pairs[ i ];
                        if ( clear( c.p, c.q ) && clear( listener, c.p ) && clear( c.q, source ) ) { p = c.p; q = c.q; two = got = true; break; }
                    }
                }
            }
        }
        if ( !got ) return;

        std::vector<Vec3> cs;
        if ( two ) cs = { p, q }; else cs = { p };
        Finish( s, listener, source, cs, r, foundCorners );
    }

    void Occlusion::Finish( const Snapshot& s, Vec3 listener, Vec3 source, const std::vector<Vec3>& cornersIn, DirectPath& r, std::vector<Vec3>* foundCorners, float open ) const
    {
        const float direct = Length( source - listener );
        auto clear = [ & ]( Vec3 a, Vec3 b ) { return Visibility( s, a, b ) > 0.5f; };
        // Pull the corner towards the straight line while the way stays open: the fanned points
        // sit out in the open, the real bend is at the edge (6 halvings, within ~2%).
        auto tighten = [ & ]( Vec3 corner, Vec3 a, Vec3 b ) -> Vec3
        {
            const Vec3 ab = b - a;
            const float t = std::clamp( Dot( corner - a, ab ) / std::max( 1.0f, Dot( ab, ab ) ), 0.0f, 1.0f );
            const Vec3 line = a + ab * t;
            float lo = 0.0f, hi = 1.0f;   // 0 = the found corner (open), 1 = on the line (blocked)
            for ( int i = 0; i < 6; i++ )
            {
                const float mid = 0.5f * ( lo + hi );
                const Vec3 c = corner + ( line - corner ) * mid;
                if ( clear( a, c ) && clear( c, b ) ) lo = mid; else hi = mid;
            }
            return corner + ( line - corner ) * lo;
        };
        // How sharply the way turns at a corner (from -> at -> to), degrees.
        auto turn = []( Vec3 from, Vec3 at, Vec3 to )
        {
            const Vec3 a = at - from, b = to - at;
            const float la = Length( a ), lb = Length( b );
            if ( la < 1e-3f || lb < 1e-3f ) return 0.0f;
            return std::acos( std::clamp( Dot( a, b ) / ( la * lb ), -1.0f, 1.0f ) ) * 57.29578f;
        };

        std::vector<Vec3> cs = cornersIn;
        const size_t n = cs.size();
        // What each corner costs: as one indoors, and out in the open as the edge of a building.
        float today[ 3 ] = { 0.0f, 0.0f, 0.0f };
        for ( int k = 0; k < 3; k++ ) r.bendIn[ k ] = r.bendOut[ k ] = 0.0f;
        const auto outdoors = [ & ]( Vec3 p )
        {
            const int region = s.soundMap->RegionAt( p );
            return region < 0 ? 0.0f : ( *s.outdoors )[ size_t( region ) ];
        };
        // A door between inside and outside costs what it always did: both ends have to be out there.
        const float ends = s.settings.farCorners <= 0.0f ? 0.0f : open >= 0.0f ? open * s.settings.farCorners
            : s.outdoors ? s.settings.farCorners * std::min( outdoors( listener ), outdoors( source ) ) : 0.0f;
        // How far the way is out in the open (a way through a house isn't: by where its corners are, each by
        // its part of the detour), and how much of a building's edge its corners are.
        float beyond = 0.0f, w = 0.0f, broad = 0.0f;
        bool among = false;   // a car or a crate on the line too, a player's or the map's
        const auto weigh = [ & ]( const std::vector<float>& excess )
        {
            if ( ends <= 0.0f ) return;
            float place = 1.0f;
            if ( open < 0.0f )
            {
                float sum = 0.0f, all = 0.0f;
                for ( size_t i = 0; i < n; i++ ) { const float part = std::max( 0.0f, excess[ i ] ) + 0.01f; sum += part * outdoors( cs[ i ] ); all += part; }
                place = sum / all;
            }
            std::vector<std::pair<float, float>> blockers;
            among = Blockers( s, listener, source, blockers );
            broad = BroadHeld( s, listener, source, cs[ 0 ], blockers, place );
            beyond = std::min( ends, s.settings.farCorners * place );
            w = beyond * broad;
        };
        const auto edge = [ & ]( float excess, float turned )
        {
            for ( int k = 0; k < 3; k++ )
            {
                const float indoors = std::min( EdgeLossDb( UnitsToMetres( excess ), kBandHz[ k ] ), soundmap::TurnLossCapDb( turned, k ) );
                today[ k ] += indoors;
                r.bendIn[ k ] += ( 1.0f - w ) * indoors;
                if ( w > 0.0f ) r.bendOut[ k ] += w * soundmap::OutdoorEdgeDb( UnitsToMetres( excess ), k );
            }
        };
        if ( n == 1 )
        {
            Vec3 p = tighten( cs[ 0 ], listener, source );
            // Then find the edge itself, on one of the two legs: back along the listener's line
            // of sight to where the sound just comes into view, or along the sound's side to where
            // the listener just loses sight. The shorter way is the one round the edge.
            float lo = 0.0f, hi = 1.0f;   // listener (blocked) .. point (clear)
            for ( int i = 0; i < 6; i++ )
            {
                const float mid = 0.5f * ( lo + hi );
                if ( clear( listener + ( p - listener ) * mid, source ) ) hi = mid; else lo = mid;
            }
            const Vec3 a = listener + ( p - listener ) * hi;
            lo = 0.0f; hi = 1.0f;         // point (seen) .. sound (not seen)
            for ( int i = 0; i < 6; i++ )
            {
                const float mid = 0.5f * ( lo + hi );
                if ( clear( listener, p + ( source - p ) * mid ) ) lo = mid; else hi = mid;
            }
            const Vec3 b = p + ( source - p ) * lo;
            const float la = Length( a - listener ) + Length( source - a ), lb = Length( b - listener ) + Length( source - b );
            p = la <= lb ? a : b;
            cs[ 0 ] = p;
            r.bendLength = Length( p - listener ) + Length( source - p );
            weigh( { r.bendLength - direct } );
            edge( r.bendLength - direct, turn( source, p, listener ) );
            if ( r.bendOut[ 1 ] > 0.0f )
            {
                // Over a flat roof one point high above it sees both sides, but sound wraps round both of its
                // edges: cut that corner as far as it is clear. (A ridge or a thin wall leaves nothing to cut.)
                float cut = 0.0f, solid = 1.0f;
                for ( int i = 0; i < 6; i++ )
                {
                    const float mid = 0.5f * ( cut + solid );
                    if ( clear( p + ( listener - p ) * mid, p + ( source - p ) * mid ) ) cut = mid; else solid = mid;
                }
                const Vec3 one = p + ( listener - p ) * cut, two = p + ( source - p ) * cut;
                const float across = Length( two - one );
                const float over[ 2 ] = { Length( one - listener ) + across - Length( two - listener ), across + Length( source - two ) - Length( source - one ) };
                for ( int k = 0; k < 3; k++ )
                    r.bendOut[ k ] = std::max( r.bendOut[ k ], w * ( soundmap::OutdoorEdgeDb( UnitsToMetres( over[ 0 ] ), k ) + soundmap::OutdoorEdgeDb( UnitsToMetres( over[ 1 ] ), k ) ) );
            }
        }
        else
        {
            for ( size_t i = 0; i < n; i++ )
            {
                const Vec3 prev = i == 0 ? listener : cs[ i - 1 ];
                const Vec3 next = i + 1 < n ? cs[ i + 1 ] : source;
                cs[ i ] = tighten( cs[ i ], prev, next );
            }
            r.bendLength = Length( cs[ 0 ] - listener ) + Length( source - cs[ n - 1 ] );
            for ( size_t i = 0; i + 1 < n; i++ ) r.bendLength += Length( cs[ i + 1 ] - cs[ i ] );
            float turnedAll = 0.0f;
            std::vector<float> excess( n ), turned( n );
            for ( size_t i = 0; i < n; i++ )
            {
                const Vec3 prev = i == 0 ? listener : cs[ i - 1 ];
                const Vec3 next = i + 1 < n ? cs[ i + 1 ] : source;
                excess[ i ] = Length( cs[ i ] - prev ) + Length( next - cs[ i ] ) - Length( next - prev );
                turned[ i ] = turn( prev, cs[ i ], next );
                turnedAll += turned[ i ];
            }
            weigh( excess );
            for ( size_t i = 0; i < n; i++ ) edge( excess[ i ], turned[ i ] );
            // Corners close together hardly lie off the line between their neighbours, so each costs next to
            // nothing; but the way round them all costs at least what one edge with the whole detour does.
            const float detour = UnitsToMetres( r.bendLength - direct );
            for ( int k = 0; k < 3; k++ )
            {
                const float indoors = std::min( EdgeLossDb( detour, kBandHz[ k ] ), soundmap::TurnLossCapDb( turnedAll, k ) );
                today[ k ] = std::max( today[ k ], indoors );
                r.bendIn[ k ] = std::max( r.bendIn[ k ], ( 1.0f - w ) * indoors );
                if ( w > 0.0f ) r.bendOut[ k ] = std::max( r.bendOut[ k ], w * soundmap::OutdoorEdgeDb( detour, k ) );
            }
        }
        const bool things = OnlyThings( s, listener, source );
        if ( things || ( beyond > 0.0f && among && broad < 1.0f ) )
        {
            // The map's own cars and crates too, out in the open; beside a trunk or a lamp post as well, and
            // the less the more of a building's edge there is.
            const float share = things ? 1.0f : beyond * ( 1.0f - broad );
            float turned = 0.0f;
            for ( size_t i = 0; i < n; i++ ) turned += turn( i == 0 ? listener : cs[ i - 1 ], cs[ i ], i + 1 < n ? cs[ i + 1 ] : source );
            for ( int k = 0; k < 3; k++ )
            {
                const float thing = ThingLossDb( UnitsToMetres( r.bendLength - direct ), turned, k, s.settings.things );
                if ( things ) { r.bendIn[ k ] = thing; r.bendOut[ k ] = 0.0f; }
                else r.bendIn[ k ] = std::max( 0.0f, r.bendIn[ k ] + share * ( thing - today[ k ] ) );
            }
        }
        // Each edge: diffraction by the detour, at most the turn's cap (no step at the shadow line).
        const float share = soundmap::OutdoorShare( s.level );
        for ( int k = 0; k < 3; k++ ) r.bend[ k ] = std::pow( 10.0f, -std::min( 40.0f, r.bendIn[ k ] + share * std::min( r.bendOut[ k ], soundmap::kOutdoorWayDb[ k ] ) ) / 20.0f );
        r.bendFrom = cs[ 0 ];
        r.bent = true;

        if ( foundCorners )
        {
            // Each corner moved 16 units out into the open (away from the edge the way wraps round):
            // it stays in sight of both its neighbours while either moves.
            auto push = [ & ]( Vec3 at, Vec3 a, Vec3 b ) -> Vec3
            {
                const Vec3 u = a - at, v = b - at;
                const float lu = Length( u ), lv = Length( v );
                if ( lu < 1.0f || lv < 1.0f ) return at;
                const Vec3 bis = u * ( 1.0f / lu ) + v * ( 1.0f / lv );
                const float lb = Length( bis );
                if ( lb < 1e-3f ) return at;
                const Vec3 out = at - bis * ( 16.0f / lb );
                return ( clear( a, out ) && clear( out, b ) ) ? out : at;
            };
            foundCorners->resize( n );
            for ( size_t i = 0; i < n; i++ )
            {
                const Vec3 prev = i == 0 ? listener : cs[ i - 1 ];
                const Vec3 next = i + 1 < n ? cs[ i + 1 ] : source;
                ( *foundCorners )[ i ] = push( cs[ i ], prev, next );
            }
        }
    }

    bool Occlusion::Rebend( const Snapshot& s, Vec3 listener, Vec3 source, const std::vector<Vec3>& corners, DirectPath& r, float open ) const
    {
        if ( corners.empty() ) return false;
        Vec3 prev = listener;
        for ( const Vec3& c : corners ) { if ( Visibility( s, prev, c ) <= 0.5f ) return false; prev = c; }
        if ( Visibility( s, prev, source ) <= 0.5f ) return false;
        Finish( s, listener, source, corners, r, nullptr, open );
        return true;
    }

    bool Occlusion::ExtendChain( const Snapshot& s, Vec3 listener, Vec3 source, const std::vector<Vec3>& near, std::vector<Vec3>& held, DirectPath& r, int cap, float direct ) const
    {
        if ( held.empty() || int( held.size() ) >= cap ) return false;
        auto clear = [ & ]( Vec3 a, Vec3 b ) { return Visibility( s, a, b ) > 0.5f; };
        // The held chain from its first corner on to the source must still be clear (only the
        // listener's leg broke, because the listener walked past a new corner).
        Vec3 prev = held[ 0 ];
        for ( size_t i = 1; i < held.size(); i++ ) { if ( !clear( prev, held[ i ] ) ) return false; prev = held[ i ]; }
        if ( !clear( prev, source ) ) return false;
        // A single new corner between the listener and the first held corner.
        DirectPath sub = r;
        std::vector<Vec3> subCorners;
        // (Not the sound's own line: how broad what hides it is stays as it is. Only the corner counts here, so
        // it needn't be measured.)
        Width none;
        none.value = 0.0f;
        Width* const width = std::exchange( s.width, &none );
        Bend( s, listener, held[ 0 ], near, sub, &subCorners );
        s.width = width;
        if ( !sub.bent || subCorners.size() != 1 ) return false;
        std::vector<Vec3> chain;
        chain.reserve( held.size() + 1 );
        chain.push_back( subCorners[ 0 ] );
        chain.insert( chain.end(), held.begin(), held.end() );
        DirectPath test = r;
        if ( !Rebend( s, listener, source, chain, test ) ) return false;
        if ( test.bendLength > direct + kBendMaxDetour ) return false;   // length check
        r = test;
        held = chain;
        return true;
    }

    void Occlusion::HeldBend( const Snapshot& s, Vec3 listener, Vec3 source, const std::vector<Vec3>& near, std::vector<Vec3>& held, bool& has, DirectPath& r, bool full ) const
    {
        const int cap = s.settings.cornerSearch >= 1 ? 5 : 3;
        const float direct = Length( source - listener );
        // Corners you or the sound have passed since (each sees the one after): gone, as in LegAlong.
        while ( has && held.size() > 1 && Visibility( s, listener, held[ 1 ] ) > 0.5f ) held.erase( held.begin() );
        while ( has && held.size() > 1 && Visibility( s, held[ held.size() - 2 ], source ) > 0.5f ) held.pop_back();
        if ( full )
        {
            std::vector<Vec3> freshCorners;
            DirectPath fresh = r;
            Bend( s, listener, source, near, fresh, &freshCorners );
            DirectPath old = r;
            const bool oldOk = has && Rebend( s, listener, source, held, old );
            // Keep the path we already had unless the new one is clearly shorter (>= 5 %) or clearly
            // louder, so a corner found a little differently each pass does not make the direction flip.
            const auto level = []( const DirectPath& way ) { return 20.0f * std::log10( std::max( 1e-6f, way.bend[ 1 ] ) / std::max( 1.0f, way.bendLength ) ); };
            if ( fresh.bent && ( !oldOk || fresh.bendLength <= 0.95f * old.bendLength || level( fresh ) > level( old ) + 1.0f ) )
            {
                r = fresh;
                held = freshCorners;
                has = true;
                return;
            }
            if ( oldOk ) { r = old; return; }
            if ( has && ExtendChain( s, listener, source, near, held, r, cap, direct ) ) return;
            has = false;
        }
        else
        {
            // Cheap pass: re-check the held corners (2-3 rays); grow the chain if they just broke.
            if ( has && Rebend( s, listener, source, held, r ) ) return;
            if ( has && ExtendChain( s, listener, source, near, held, r, cap, direct ) ) return;
            has = false;
        }
    }

    bool Occlusion::LegAlong( const Snapshot& bare, Vec3 end, Vec3 mouth, const Vec3* corners, int count, float open, LegBend& out ) const
    {
        if ( count <= 0 || count > kLegCorners ) return false;
        // A corner the free end has walked past (it sees the next one) is no corner any more: pulled
        // tight it would sit at that end's ear, behind it, and still cost its whole turn.
        while ( count > 1 && Visibility( bare, end, corners[ 1 ] ) > 0.5f ) { corners++; count--; }
        DirectPath r;
        if ( !Rebend( bare, end, mouth, { corners, corners + count }, r, open ) || r.bendLength > Length( mouth - end ) + kLegDetour ) return false;
        out.count = count;
        for ( int i = 0; i < count; i++ ) out.corners[ i ] = corners[ i ];
        for ( int c = 0; c < 3; c++ )
        {
            out.loss[ c ] = std::min( 40.0f, r.bendIn[ c ] );
            out.outdoor[ c ] = r.bendOut[ c ];
        }
        out.extra = std::max( 0.0f, r.bendLength - Length( mouth - end ) );
        return true;
    }

    bool Occlusion::LegRound( const Snapshot& bare, const soundmap::SoundMap& map, int region, Vec3 end, Vec3 mouth, const LegBend* held, way::Search& search, float open, LegBend& out ) const
    {
        LegBend old, fresh;
        const bool still = held && LegAlong( bare, end, mouth, held->corners, held->count, open, old );
        std::vector<Vec3> corners;
        const bool found = search.Find( *bare.world, map, region, end, mouth, kLegDetour, corners ) == way::End::Found && LegAlong( bare, end, mouth, corners.data(), int( corners.size() ), open, fresh );
        const float straight = Length( mouth - end );
        // The new way when it is clearly shorter, or clearly louder: of two as long, the one that turns less.
        const auto level = [ & ]( const LegBend& way ) { return -way.loss[ 1 ] - std::min( way.outdoor[ 1 ], soundmap::kOutdoorWayDb[ 1 ] ) - 20.0f * std::log10( std::max( 1.0f, straight + way.extra ) ); };
        const bool better = found && ( straight + fresh.extra <= 0.95f * ( straight + old.extra ) || level( fresh ) > level( old ) + 1.0f );
        if ( still && !better ) out = old;
        else if ( found ) out = fresh;
        else return false;
        return true;
    }

    void Occlusion::BendLegs( const Snapshot& bare, const soundmap::Propagator& rooms, Vec3 listener, Vec3 source, soundmap::WayLegs& legs, soundmap::Propagation& prop, LegCache& cache, uint32_t who, int level, int& searches ) const
    {
        if ( !bare.world || legs.count == 0 ) return;
        const geo::World& world = *bare.world;
        const soundmap::SoundMap& map = rooms.Map();
        const auto clear = [ & ]( Vec3 a, Vec3 b ) { return !world.Blocked( a, b, kEndSlack ); };
        if ( cache.legs.size() > 4096 ) { cache.older = std::move( cache.legs ); cache.legs.clear(); }
        if ( cache.holds.size() > 2048 ) cache.holds.clear();
        if ( cache.mouths.size() > 1024 ) cache.mouths.clear();
        const auto sideOf = [ & ]( int portal, int region ) { return portal * 2 + ( map.portals[ size_t( portal ) ].b == region ? 1 : 0 ); };
        const auto mouthOf = [ & ]( int side ) -> Mouth&
        {
            const auto [ it, added ] = cache.mouths.try_emplace( side );
            Mouth& mouth = it->second;
            if ( added )
            {
                const soundmap::Portal& p = map.portals[ size_t( side / 2 ) ];
                const Vec3 u = p.axisU * ( 0.25f * p.width ), v = p.axisV * ( 0.25f * p.height );
                for ( const Vec3 at : { p.center, p.center + u, p.center - u, p.center + v, p.center - v } )
                    if ( !world.InsideBlockingSolid( at ) ) mouth.spots.push_back( at );
                if ( !mouth.spots.empty() )
                {
                    // Out of the frame, where the corners of the wall it is in can be seen from.
                    const Vec3 out = p.normal * ( side % 2 ? 32.0f : -32.0f );   // normal: a -> b
                    mouth.front = mouth.spots[ 0 ] + out * std::max( 0.0f, world.FirstHit( mouth.spots[ 0 ], mouth.spots[ 0 ] + out ) - 0.25f );
                }
            }
            return mouth;
        };
        // The way passes an opening at its very edge, in the frame: a little towards its middle.
        const auto inside = [ & ]( int portal, Vec3 at )
        {
            const Vec3 to = map.portals[ size_t( portal ) ].center - at;
            const float d = Length( to );
            return d > 1.0f ? at + to * std::min( 1.0f, 8.0f / d ) : at;
        };
        const auto cell = []( Vec3 p )
        {
            const auto c = []( float x ) { return uint64_t( int64_t( std::floor( x / 16.0f ) ) & 0xFFFF ); };
            return c( p.x ) | c( p.y ) << 16 | c( p.z ) << 32;
        };
        // dB where no way round is found: about three square corners, or the settings' least for a
        // blocked sound where that is louder. (In the game that least is off with ways through the
        // rooms on, and such a way was 60 dB down, gone.)
        float nothing[ 3 ] = { kNoWayDb[ 0 ], kNoWayDb[ 1 ], kNoWayDb[ 2 ] };
        for ( int c = 0; c < 3; c++ ) nothing[ c ] = std::min( nothing[ c ], -20.0f * std::log10( std::max( 1e-3f, bare.settings.floor[ c ] ) ) );

        const float share = soundmap::OutdoorShare( level );
        soundmap::Way ready[ soundmap::WayLegs::kWays ];
        int readyCount = 0;
        for ( int w = 0; w < legs.count; w++ )
        {
            soundmap::Way way = legs.ways[ w ];
            const soundmap::WayLegs::Openings& o = legs.openings[ w ];
            // What stands in a way only makes it weaker: done once three are stronger than the rest.
            if ( readyCount >= 3 )
            {
                int stronger = 0;
                for ( int i = 0; i < readyCount; i++ ) stronger += soundmap::Propagator::Strength( ready[ i ] ) >= soundmap::Propagator::Strength( way );
                if ( stronger >= 3 ) break;
            }
            LegBend round[ soundmap::WayLegs::kMost + 1 ];
            bool shut = false, cornered = false;
            for ( int k = 0; k <= o.count; k++ )
            {
                if ( o.ducts >> k & 1 ) continue;
                // From b (further from you) to a.
                const bool first = k == 0, last = k == o.count;
                const int pa = last ? -1 : o.portal[ k ], pb = first ? -1 : o.portal[ k - 1 ];
                const Vec3 a = last ? listener : inside( pa, o.at[ k ] ), b = first ? source : inside( pb, o.at[ k - 1 ] );
                if ( clear( a, b ) ) continue;
                const int sa = last ? -1 : sideOf( pa, o.region[ k ] ), sb = first ? -1 : sideOf( pb, o.region[ k ] );
                Mouth* ma = last ? nullptr : &mouthOf( sa );
                Mouth* mb = first ? nullptr : &mouthOf( sb );
                if ( ( ma && ma->spots.empty() ) || ( mb && mb->spots.empty() ) ) continue;   // an opening in a wall: can't tell
                bool open = false;
                if ( last || first )
                {
                    const Mouth& m = last ? *mb : *ma;
                    const Vec3 end = last ? a : b;
                    open = clear( end, m.front );
                    for ( const Vec3& q : m.spots ) open = open || clear( end, q );
                }
                else open = clear( ma->front, mb->front ) || clear( ma->spots[ 0 ], mb->spots[ 0 ] ) || clear( ma->spots[ 0 ], b ) || clear( a, mb->spots[ 0 ] );
                if ( open ) continue;

                // Openings by number, places by cell; bit 63 tells one opening and a place from two.
                const Vec3 end = last ? a : first ? b : mb->front;
                const Vec3 mouth = last ? mb->front : ma->front;
                const int side = last ? sb : sa;
                uint64_t key = 0;
                if ( last || first ) key = ( cell( end ) * 0x9E3779B97F4A7C15ull ^ uint64_t( side ) * 0xC2B2AE3D27D4EB4Full ) | 1ull << 63;
                else key = ( uint64_t( sa ) << 28 | uint64_t( sb ) ) & ~( 1ull << 63 );
                LegHold* hold = last || first ? &cache.holds[ uint64_t( side ) << 32 | ( last ? 0u : who ) ] : nullptr;
                LegBend found;
                const float outside = rooms.Outdoors( o.region[ k ] );
                auto it = cache.legs.find( key );
                if ( it == cache.legs.end() )
                {
                    if ( const auto old = cache.older.find( key ); old != cache.older.end() ) it = cache.legs.emplace( key, old->second ).first;
                }
                if ( it != cache.legs.end() ) found = it->second;
                else if ( !bare.settings.bending ) {}
                else if ( searches > 0 )
                {
                    LegRound( bare, map, o.region[ k ], end, mouth, hold && hold->known ? &hold->last : nullptr, cache.search, outside, found );
                    searches -= kLegRays + cache.search.Rays() + cache.search.Cubes();
                    cache.legs.emplace( key, found );
                }
                // No time left to look: the corners held from the place before, or what was last found;
                // for a new sound two square corners (out in the open a building's), until its turn comes.
                // (Once a pass for all sounds: they share your end of the way.)
                else if ( const auto now = cache.rough.find( key ); now != cache.rough.end() ) found = now->second;
                else if ( hold && hold->known )
                {
                    if ( !LegAlong( bare, end, mouth, hold->last.corners, hold->last.count, outside, found ) ) found = hold->last;
                    cache.rough.emplace( key, found );
                }
                else
                {
                    const float beyond = outside * bare.settings.farCorners;
                    float edges[ 3 ];
                    for ( int c = 0; c < 3; c++ )
                    {
                        way.loss[ c ] += ( 1.0f - beyond ) * soundmap::TurnLossCapDb( 180.0f, c );
                        edges[ c ] = beyond * soundmap::kOutdoorWayDb[ c ];
                    }
                    way.AddOutdoor( edges, share );
                    // The turn at the openings next to it was worked out straight through the wall; round it,
                    // it is a square one at most.
                    for ( int i = std::max( 0, k - 1 ); i <= std::min( k, o.count - 1 ); i++ )
                        for ( int c = 0; c < 3; c++ ) way.loss[ c ] = std::max( 0.0f, way.loss[ c ] - std::max( 0.0f, o.turn[ i ][ c ] - soundmap::TurnLossCapDb( 90.0f, c ) ) );
                    continue;
                }
                if ( hold ) *hold = { found, true };
                if ( found.count == 0 )
                {
                    // As quiet as it gets behind something, however often that happens on the way.
                    if ( !shut ) for ( int c = 0; c < 3; c++ ) way.loss[ c ] += nothing[ c ];
                    shut = true;
                    continue;
                }
                for ( int c = 0; c < 3; c++ ) way.loss[ c ] += std::min( found.loss[ c ], nothing[ c ] );
                way.AddOutdoor( found.outdoor, share );
                way.length += found.extra;
                way.spread += found.extra;
                round[ k ] = found;
                cornered = true;
                if ( last )   // round the corner in your own room
                {
                    way.via = found.count > 1 ? found.corners[ 1 ] : way.from;   // where it reaches that corner from
                    way.from = found.corners[ 0 ];
                    way.entryHalfWidth = 48.0f;
                }
                else if ( k == o.count - 1 ) way.via = found.corners[ found.count - 1 ];
            }
            // Next to a leg with corners the way turns at the opening towards the corner, not straight
            // at what is behind the wall.
            for ( int i = 0; cornered && i < o.count; i++ )
            {
                const LegBend& before = round[ i ];
                const LegBend& after = round[ i + 1 ];
                if ( ( before.count == 0 && after.count == 0 ) || ( o.ducts >> i & 3 ) ) continue;
                const Vec3 a = before.count ? before.corners[ before.count - 1 ] : i == 0 ? source : o.at[ i - 1 ];
                const Vec3 b = after.count ? after.corners[ i + 1 == o.count ? after.count - 1 : 0 ] : i + 1 == o.count ? listener : o.at[ i + 1 ];
                float turn[ 3 ], edges[ 3 ];
                rooms.TurnLoss( o.portal[ i ], a, b, turn, edges );
                for ( int c = 0; c < 3; c++ ) edges[ c ] -= o.turnOutdoor[ i ][ c ];
                way.AddOutdoor( edges, share );
                for ( int c = 0; c < 3; c++ ) way.loss[ c ] = std::max( 0.0f, way.loss[ c ] + turn[ c ] - o.turn[ i ][ c ] );
            }
            ready[ readyCount++ ] = way;
        }
        soundmap::Propagator::SortWays( ready, readyCount, nullptr );
        prop.wayCount = std::min( readyCount, 3 );
        for ( int i = 0; i < prop.wayCount; i++ ) prop.ways[ i ] = ready[ i ];
    }

    struct Occlusion::Walk { LegCache cache; };

    soundmap::Propagation Occlusion::Travel( const soundmap::Propagator& rooms, Vec3 listener, Vec3 source, std::shared_ptr<Walk>* walk, int level, int searches ) const
    {
        soundmap::WayLegs legs;
        soundmap::Propagation prop = rooms.Compute( listener, source, -1, -1, &legs, level );
        const Snapshot s = Take( false );
        if ( !s.world ) return prop;
        Snapshot bare{ s.world, nullptr, nullptr, s.settings };
        LegCache own;
        if ( walk && !*walk ) *walk = std::make_shared<Walk>();
        LegCache& cache = walk ? ( *walk )->cache : own;
        cache.rough.clear();
        BendLegs( bare, rooms, s.world->InsideBlockingSolid( listener ) ? OutOfSolid( *s.world, source, listener ) : listener, OutOfSolid( *s.world, listener, source ), legs, prop, cache, 1, level, searches );
        return prop;
    }

    DirectPath Occlusion::Estimate( Vec3 listener, Vec3 source, int group, int level ) const
    {
        Snapshot s = Take( false );   // the game's thread: the worker folds the moves in, 40 times a second
        Aim( s, listener, source, group );
        return ComputeWith( s, listener, source, 1, level );
    }

    bool Occlusion::InWater( Vec3 p ) const
    {
        std::shared_ptr<const geo::World> world;   // the world alone: no need to fold the moves in
        {
            std::lock_guard<std::mutex> lock( m_mutex );
            world = m_world;
        }
        return world && world->InWater( p );
    }

    DirectPath Occlusion::Compute( Vec3 listener, Vec3 source, int group, int level ) const
    {
        Snapshot s = Take();
        Aim( s, listener, source, group );
        s.level = level;
        DirectPath r = ComputeWith( s, listener, source, s.settings.samples, level );
        if ( s.world && s.settings.bending && r.occlusion < 1.0f )
        {
            std::vector<Vec3> near;
            Fan( s, listener, 24, true, near );
            Bend( s, listener, source, near, r );
            StandIn( s, listener, source, r );
        }
        return r;
    }

    DirectPath Occlusion::ComputeHold( Vec3 listener, Vec3 source, BendHold& hold, bool full ) const
    {
        Snapshot s = Take();
        Aim( s, listener, source, 0 );
        DirectPath r = ComputeWith( s, listener, source, s.settings.samples, 75 );
        if ( s.world && s.settings.bending && r.occlusion < 1.0f )
        {
            std::vector<Vec3> near;
            Fan( s, listener, 24, true, near );
            hold.width.pass++;
            s.width = &hold.width;
            HeldBend( s, listener, source, near, hold.corners, hold.has, r, full );
            StandIn( s, listener, source, r );
        }
        else hold.has = false;
        return r;
    }

    std::vector<Occlusion::Crossing> Occlusion::Crossings( Vec3 a, Vec3 b ) const
    {
        const Snapshot s = Take();
        std::vector<Crossing> out;
        if ( !s.world ) return out;
        float t[ 3 ];
        Transmission( s, a, b, t, &out );
        return out;
    }

    bool Occlusion::Result( uint32_t slot, uint16_t generation, DirectPath& out ) const
    {
        if ( slot >= m_slots.size() ) return false;
        const Slot& s = m_slots[ slot ];
        if ( !s.valid.load( std::memory_order_acquire ) || s.generation.load( std::memory_order_relaxed ) != generation ) return false;
        out.occlusion = s.occlusion.load( std::memory_order_relaxed );
        out.transmission[ 0 ] = s.t0.load( std::memory_order_relaxed );
        out.transmission[ 1 ] = s.t1.load( std::memory_order_relaxed );
        out.transmission[ 2 ] = s.t2.load( std::memory_order_relaxed );
        out.bent = s.bent.load( std::memory_order_relaxed );
        out.bend[ 0 ] = s.b0.load( std::memory_order_relaxed );
        out.bend[ 1 ] = s.b1.load( std::memory_order_relaxed );
        out.bend[ 2 ] = s.b2.load( std::memory_order_relaxed );
        out.bendLength = s.bendLength.load( std::memory_order_relaxed );
        out.bendFrom = { s.fromX.load( std::memory_order_relaxed ), s.fromY.load( std::memory_order_relaxed ), s.fromZ.load( std::memory_order_relaxed ) };
        return true;
    }

    OcclusionStats Occlusion::Stats() const
    {
        OcclusionStats st;
        {
            std::lock_guard<std::mutex> lock( m_mutex );
            st.worldLoaded = m_world != nullptr;
            st.objects = m_objects ? int( m_objects->items.size() ) : 0;
        }
        st.updates = m_updates.load();
        st.lastPassMs = m_lastPassMs.load();
        st.maxPassMs = m_maxPassMs.load();
        st.earlyMs = m_earlyMs.load();
        st.wallMs = m_wallMs.load();
        st.earlySurfaces = m_earlySurfaces.load();
        st.earlyPaths = m_earlyPaths.load();
        st.activeSources = m_active.load();
        return st;
    }

    void Occlusion::Worker()
    {
        std::vector<SourceInput> inputs;
        std::vector<Vec3> near;              // what the listener sees, for bending
        std::shared_ptr<const soundmap::SoundMap> propagationMap;
        std::unique_ptr<soundmap::Propagator> propagator;
        // Rooms with hysteresis (directions.md 4.3): the listener's, and each sound's (per slot, reset
        // for a new sound), so standing in a doorway's plane doesn't flip the room and every way.
        soundmap::Propagator::RegionHold listenerHold;
        struct SourceHold { uint16_t generation = 0; soundmap::Propagator::RegionHold hold; };
        std::vector<SourceHold> sourceHold( m_bendCache.size() );
        Vec3 nearFrom{ 1e9f, 1e9f, 1e9f };
        auto nearTime = std::chrono::steady_clock::now();
        uint64_t pass = 0;
        // The first bounces: the surfaces round the listener, and each sound's last result.
        std::vector<early::Surface> surfaces;
        const geo::World* surfacesWorld = nullptr;
        int surfacesTurn = 0;
        Vec3 surfacesFrom{ 1e9f, 1e9f, 1e9f };
        auto surfacesTime = std::chrono::steady_clock::now();
        struct EarlyHold { uint16_t generation = 0; int count = 0; };
        std::vector<EarlyHold> earlyHold( m_bendCache.size() );
        // Which rooms lie behind the walls round the listener (wall_sound.h).
        std::vector<walls::Ray> wallRays;
        Vec3 wallsFrom{ 1e9f, 1e9f, 1e9f };
        int wallsSpace = -1;
        auto wallsTime = std::chrono::steady_clock::now();
        Vec3 openEar;                        // where the listener last was in the open...
        bool earWasOpen = false;             // ... if they ever were
        LegCache legCache;                   // ways through the rooms that meet a wall in one of them
        std::shared_ptr<const geo::World> legWorld;
        float legFar = -1.0f;                // OcclusionSettings::farCorners they were found with
        int searches = 0;   // what looking for ways round may cost this pass; below zero: what earlier ones still owe
        std::vector<size_t> order, late;     // a pass's sounds in turn; those started during it
        std::vector<bool> done;
        for ( ;; )
        {
            Snapshot s;
            Vec3 listener;
            {
                std::unique_lock<std::mutex> lock( m_mutex );
                const auto wait = std::chrono::duration<double>( 1.0 / double( m_settings.rateHz ) );
                m_cv.wait_for( lock, wait, [ this ] { return m_stop || m_newSource; } );
                m_newSource = false;
                if ( m_stop ) return;
                s = { m_world, m_materials, Objects(), m_settings, m_grateMaterial, m_ownGroup, m_soundMap, m_doorOpen, m_builtPropagator };
                s.blocks = m_settings.blocks && m_settings.walls && m_soundMap;
                s.outdoors = m_outdoors;
                listener = m_listener;
                inputs = m_inputs;
            }
            if ( !s.world ) continue;

            const auto t0 = std::chrono::steady_clock::now();
            pass++;
            // An ear in a wall or a floor (noclip, a camera) hears from just out of it, on the side it
            // came from. (Until beta13 nothing was blocked for it: everything jumped to full level.)
            // Deep in a solid (a cliff, a foundation) there is no way out near: from where it went in.
            if ( !s.world->InsideBlockingSolid( listener ) ) { openEar = listener; earWasOpen = true; }
            else
            {
                listener = OutOfSolid( *s.world, openEar, listener );
                if ( earWasOpen && s.world->InsideBlockingSolid( listener ) ) listener = openEar;
            }
            if ( s.soundMap != propagationMap )
            {
                propagationMap = s.soundMap;
                // A copy of the one built where the map was loaded (round 13), else one of its own.
                if ( !propagationMap ) propagator = nullptr;
                else if ( s.builtPropagator && &s.builtPropagator->Map() == propagationMap.get() ) propagator = std::make_unique<soundmap::Propagator>( *s.builtPropagator );
                else propagator = std::make_unique<soundmap::Propagator>( *propagationMap );
                listenerHold = {};   // another map: its rooms mean nothing here
                for ( auto& h : sourceHold ) h.hold = {};
                wallRays.clear();
                legCache.Clear();
            }
            if ( legFar != s.settings.farCorners ) { legFar = s.settings.farCorners; legCache.Clear(); }
            if ( legWorld != s.world ) { legWorld = s.world; legCache.Clear(); earWasOpen = earWasOpen && !s.world->InsideBlockingSolid( openEar ); }
            const Snapshot bare{ s.world, nullptr, nullptr, s.settings };
            legCache.rough.clear();
            searches = std::min( kLegCubes, searches + kLegCubes );   // a hard search is paid off over the next passes
            int listenerRegion = -1;
            if ( propagator )
            {
                propagator->farCorners = s.settings.farCorners;
                for ( size_t d = 0; d < s.doorOpen.size(); d++ ) propagator->SetDoorOpen( int( d ), s.doorOpen[ d ] );
                listenerRegion = propagator->HoldRegion( listener, listenerHold );
                m_listenerRegion = listenerRegion;
            }
            // The listener's fan: again when they moved 16 units or after a quarter second.
            if ( s.settings.bending && ( Length( listener - nearFrom ) > 16.0f || t0 - nearTime > std::chrono::milliseconds( 250 ) ) )
            {
                near.clear();
                Fan( s, listener, 24, true, near );
                nearFrom = listener;
                nearTime = t0;
            }
            // The surfaces that can mirror a sound to the listener: again when they moved 32 units or
            // after a quarter second (doors, a car driving past don't count: only the map's own).
            const bool early = s.settings.early != EARLY_OFF && propagator && s.materials;
            double earlyMs = 0.0;
            if ( !early || surfacesWorld != s.world.get() ) { surfaces.clear(); surfacesWorld = nullptr; }
            if ( early && ( !surfacesWorld || Length( listener - surfacesFrom ) > 32.0f || t0 - surfacesTime > std::chrono::milliseconds( 250 ) ) )
            {
                const auto e0 = std::chrono::steady_clock::now();
                // A new map, or somewhere else at once (a teleport): every direction now.
                const bool all = !surfacesWorld || Length( listener - surfacesFrom ) > 400.0f;
                for ( int k = 0; k < ( all ? early::kTurns : 1 ); k++ ) early::FindSurfaces( *s.world, *s.materials, listener, surfaces, surfacesTurn++ );
                surfacesWorld = s.world.get();
                surfacesFrom = listener;
                surfacesTime = t0;
                earlyMs += std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - e0 ).count();
            }
            m_earlySurfaces = int( surfaces.size() );
            // The walls round the listener: again when they moved 32 units, came into another room, or
            // after a quarter second (doors).
            auto spaceOf = [ & ]( int region )
            {
                if ( !propagationMap || region < 0 || size_t( region ) >= propagationMap->regions.size() ) return -1;
                const int space = propagationMap->regions[ size_t( region ) ].space;
                return space >= 0 ? space : region;
            };
            const auto clear = [ & ]( Vec3 a, Vec3 b ) { return Visibility( s, a, b ) > 0.5f; };
            const auto solid = [ & ]( Vec3 p ) { return s.world->InsideBlockingSolid( p ); };
            const int listenerSpace = spaceOf( listenerRegion );
            if ( !s.settings.walls || !propagator || !s.materials || s.materials->empty() || listenerSpace < 0 ) { wallRays.clear(); wallsSpace = -1; }
            else if ( wallRays.empty() || listenerSpace != wallsSpace || Length( listener - wallsFrom ) > 32.0f || t0 - wallsTime > std::chrono::milliseconds( 250 ) )
            {
                const auto w0 = std::chrono::steady_clock::now();
                walls::Look( *s.world, *s.materials, *propagationMap, listener, listenerSpace, clear, wallRays, s.settings.through, s.blocks,
                    propagator->Outdoors( listenerRegion ) * s.settings.farCorners );
                wallsFrom = listener;
                wallsSpace = listenerSpace;
                wallsTime = t0;
                m_wallMs = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - w0 ).count();
            }
            // A sound's first bounces, when it starts and then ten times a second (every fourth pass);
            // the audio thread follows both ends in between.
            auto bounces = [ & ]( size_t i, Vec3 source )
            {
                const SourceInput& in = inputs[ i ];
                EarlyHold& held = earlyHold[ i ];
                const bool fresh = held.generation != in.generation;
                if ( !fresh && ( !early ? held.count == 0 : ( pass + i ) % 4 != 0 ) ) return;
                early::Paths paths;
                if ( early && ( s.settings.early == EARLY_ALL || Length( in.position - listener ) <= early::kNearSounds ) )
                {
                    const auto e0 = std::chrono::steady_clock::now();
                    paths = early::Reflect( *s.world, *s.materials, surfaces, listener, source,
                        [ & ]( Vec3 a, Vec3 b ) { return Visibility( s, a, b ) > 0.5f; } );
                    earlyMs += std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - e0 ).count();
                }
                held = { in.generation, paths.count };
                EarlySlot& es = m_early[ i ];
                const uint32_t sequence = es.sequence.load( std::memory_order_relaxed );
                es.sequence.store( sequence + 1, std::memory_order_relaxed );
                std::atomic_thread_fence( std::memory_order_release );
                es.generation = in.generation;
                es.data = paths;
                es.sequence.store( sequence + 2, std::memory_order_release );
            };
            auto run = [ & ]( size_t i )
            {
                Vec3 ear = listener, source = inputs[ i ].position;   // Aim puts it out of what it touches
                Aim( s, ear, source, inputs[ i ].group );
                s.level = inputs[ i ].level;
                bounces( i, source );   // first: a shot's own bounce is only a few ms behind it
                const SourceInput& in = inputs[ i ];
                soundmap::Propagation prop;
                SourceHold& held = sourceHold[ i ];
                if ( held.generation != in.generation ) held = SourceHold{ in.generation };   // a new sound
                if ( propagator )
                {
                    soundmap::WayLegs legs;
                    prop = propagator->Compute( listener, in.position, listenerRegion, propagator->HoldRegion( in.position, held.hold ), &legs, in.level );
                    BendLegs( bare, *propagator, listener, source, legs, prop, legCache, uint32_t( i + 1 ) << 16 | in.generation, in.level, searches );
                }
                const bool otherRoom = prop.valid && prop.sourceRegion != prop.listenerRegion;
                if ( otherRoom && !wallRays.empty() ) prop.wall = walls::Hear( wallRays, spaceOf( prop.sourceRegion ), listener, in.position, clear, in.level, solid );
                // In another room with a way through the openings, that way (and the rooms' reverb)
                // carries what the floor stood in for: no floor, or it would be counted twice.
                DirectPath r = ComputeWith( s, listener, source, s.settings.samples, in.level, !( otherRoom && prop.wayCount > 0 ) );
                // On a roof over you, both of you out in the open: its thump comes through that roof, as
                // the way round its edge now costs what it should.
                if ( !otherRoom && prop.valid && !wallRays.empty() && r.occlusion < 0.5f && s.settings.farCorners > 0.0f )
                    prop.wall = walls::Hear( wallRays, spaceOf( prop.sourceRegion ), listener, in.position, clear, in.level, solid );
                // Bending: searched for each sound about ten times a second (every fourth pass,
                // spread over the sounds), the last result kept in between. Not for a sound in
                // another room of the sound map: its ways through the openings replace it.
                BendCache& cache = m_bendCache[ i ];
                if ( cache.generation != in.generation ) cache = BendCache{ in.generation };
                if ( s.settings.bending && r.occlusion < 1.0f && !otherRoom )
                {
                    // A fresh search about ten times a second (every fourth pass, spread over the
                    // sounds), or 2.5 times while a held corner still works (only to find a clearly
                    // shorter way); in between, the held corner(s) are re-checked with 2-3 rays.
                    const bool full = !cache.searched || ( pass + i ) % ( cache.hasCorner ? 16 : 4 ) == 0;
                    cache.width.pass++;
                    s.width = &cache.width;
                    HeldBend( s, listener, source, near, cache.corners, cache.hasCorner, r, full );
                    s.width = nullptr;
                    StandIn( s, listener, source, r );
                    cache.searched = true;
                }
                else cache = BendCache{ in.generation, false, false, {}, cache.width };
                Slot& slot = m_slots[ i ];
                slot.valid.store( false, std::memory_order_relaxed );
                slot.generation.store( in.generation, std::memory_order_relaxed );
                slot.occlusion.store( r.occlusion, std::memory_order_relaxed );
                slot.t0.store( r.transmission[ 0 ], std::memory_order_relaxed );
                slot.t1.store( r.transmission[ 1 ], std::memory_order_relaxed );
                slot.t2.store( r.transmission[ 2 ], std::memory_order_relaxed );
                slot.bent.store( r.bent, std::memory_order_relaxed );
                slot.b0.store( r.bend[ 0 ], std::memory_order_relaxed );
                slot.b1.store( r.bend[ 1 ], std::memory_order_relaxed );
                slot.b2.store( r.bend[ 2 ], std::memory_order_relaxed );
                slot.bendLength.store( r.bendLength, std::memory_order_relaxed );
                slot.fromX.store( r.bendFrom.x, std::memory_order_relaxed );
                slot.fromY.store( r.bendFrom.y, std::memory_order_relaxed );
                slot.fromZ.store( r.bendFrom.z, std::memory_order_relaxed );
                slot.valid.store( true, std::memory_order_release );
                {
                    PropagationSlot& ps = m_propagation[ i ];
                    const uint32_t sequence = ps.sequence.load( std::memory_order_relaxed );
                    ps.sequence.store( sequence + 1, std::memory_order_relaxed );
                    std::atomic_thread_fence( std::memory_order_release );
                    ps.generation = in.generation;
                    ps.data = prop;
                    ps.sequence.store( sequence + 2, std::memory_order_release );
                }
                m_updates++;
            };
            // New sounds first, then the others (round 14): a sound started in another room waits
            // for its first travel through the rooms from here (Engine::Play no longer works it out),
            // and one that starts while the pass runs is taken in after the sound at hand, not after
            // the whole pass. Another one begins each pass, so that the searches it has time for
            // (BendLegs) don't always go to the same sounds; else the order changes nothing.
            order.clear();
            for ( int fresh = 1; fresh >= 0; fresh-- )
                for ( size_t k = 0; k < inputs.size(); k++ )
                {
                    const size_t i = ( k + size_t( pass ) * 7 ) % inputs.size();
                    if ( inputs[ i ].active && ( sourceHold[ i ].generation != inputs[ i ].generation ) == bool( fresh ) ) order.push_back( i );
                }
            done.assign( inputs.size(), false );
            for ( size_t k = 0; k < order.size(); k++ )
            {
                if ( m_newSource.load( std::memory_order_relaxed ) )
                {
                    late.clear();
                    {
                        std::lock_guard<std::mutex> lock( m_mutex );
                        m_newSource = false;
                        for ( size_t i = 0; i < inputs.size() && i < m_inputs.size(); i++ )
                            if ( m_inputs[ i ].active && m_inputs[ i ].generation != inputs[ i ].generation ) { inputs[ i ] = m_inputs[ i ]; late.push_back( i ); }
                    }
                    for ( size_t i : late ) { run( i ); done[ i ] = true; }
                }
                if ( !done[ order[ k ] ] ) run( order[ k ] );
                done[ order[ k ] ] = true;
            }
            const double ms = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - t0 ).count();
            m_lastPassMs = ms;
            m_earlyMs = earlyMs;
            {
                int paths = 0;
                for ( size_t i = 0; i < inputs.size(); i++ )
                    if ( inputs[ i ].active && earlyHold[ i ].generation == inputs[ i ].generation ) paths += earlyHold[ i ].count;
                m_earlyPaths = paths;
            }
            if ( ms > m_maxPassMs.load() ) m_maxPassMs = ms;
            m_active = int( std::count( done.begin(), done.end(), true ) );   // a sound replaced mid-pass counts once
        }
    }
}
