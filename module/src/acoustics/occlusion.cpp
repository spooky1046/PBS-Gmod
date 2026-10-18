#include "occlusion.h"

#include "../engine/coords.h"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace pbs
{
    namespace
    {
        constexpr int kMaxSamples = 64;
        constexpr float kProbeOffsetUnits = 8.0f;   // sound probes start this far towards the listener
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

        constexpr float kBendRange = 1200.0f;            // units (30 m) the fans reach
        constexpr float kBendMaxDetour = 1000.0f;        // units: longer detours aren't looked for
        constexpr float kBandHz[ 3 ] = { 400.0f, 2500.0f, 10000.0f };   // the bands' middles

        struct Interval
        {
            float t0, t1;
            int material;
        };
    }

    void MaterialTransmission( const AcousticMaterial& m, float metres, float out[ 3 ] )
    {
        // Steam Audio's material values are fractions of energy; the direct effect takes
        // amplitude coefficients, hence the square root. Thicker than the reference loses
        // 6 dB per doubling (mass law); thinner gains back up to no loss at all.
        for ( int b = 0; b < 3; b++ )
        {
            const float amp = std::sqrt( std::clamp( m.transmission[ b ], 0.0f, 1.0f ) );
            if ( m.open )
            {
                out[ b ] = amp;
                continue;
            }
            const float t = std::max( metres, 0.005f );
            out[ b ] = std::min( 1.0f, amp * ( m.referenceMetres / t ) );
        }
    }

    Occlusion::Occlusion( int slots ) : m_inputs( size_t( slots ) ), m_slots( size_t( slots ) ), m_pattern( SamplePattern() ), m_bendCache( size_t( slots ) ),
        m_propagation( std::make_unique<PropagationSlot[]>( size_t( slots ) ) ) {}

    void Occlusion::SetSoundMap( std::shared_ptr<const soundmap::SoundMap> map )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        m_doorOpen.assign( map ? map->doors.size() : 0, 1.0f );
        m_soundMap = std::move( map );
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
            if ( g != generation || !copy.valid ) return false;
            out = copy;
            return true;
        }
        return false;
    }

    float EdgeLossDb( float excessMetres, float hz )
    {
        const float n = 2.0f * std::max( 0.0f, excessMetres ) * hz / 343.0f;
        return std::clamp( 10.0f * std::log10( 3.0f + 20.0f * n ), 0.0f, 25.0f );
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
        m_objects = std::make_shared<const std::unordered_map<int, Object>>();
        for ( auto& s : m_slots ) s.valid = false;
        m_worldFlag = m_world != nullptr;
    }

    void Occlusion::ClearWorld()
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        m_world.reset();
        m_objects.reset();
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

    void Occlusion::SetSource( uint32_t slot, uint16_t generation, Vec3 position )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        if ( slot >= m_inputs.size() ) return;
        SourceInput& in = m_inputs[ slot ];
        if ( in.generation != generation )
        {
            m_slots[ slot ].valid = false;
            m_newSource = true;   // a new sound: a pass now, not at the next tick (it may be waiting for it)
            m_cv.notify_all();
        }
        in.active = true;
        in.generation = generation;
        in.position = position;
    }

    void Occlusion::ClearSource( uint32_t slot )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        if ( slot < m_inputs.size() ) m_inputs[ slot ].active = false;
    }

    void Occlusion::SetModelObject( int key, int model, const geo::Transform& transform )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        if ( !m_world || model <= 0 || model >= int( m_world->models.size() ) || m_world->models[ size_t( model ) ].solids.empty() ) return;
        auto objects = std::make_shared<std::unordered_map<int, Object>>( m_objects ? *m_objects : std::unordered_map<int, Object>{} );
        Object o;
        o.model = model;
        o.transform = transform;
        ( *objects )[ key ] = o;
        m_objects = objects;
    }

    void Occlusion::SetHullObject( int key, const std::vector<std::vector<Vec3>>& hulls, int material, const geo::Transform& transform )
    {
        auto g = std::make_shared<geo::ModelGeometry>();
        for ( const auto& h : hulls )
        {
            geo::ConvexSolid s;
            if ( geo::SolidFromHull( h, -1, s ) ) g->solids.push_back( std::move( s ) );
        }
        if ( g->solids.empty() ) return;
        std::vector<Vec3> mins, maxs;
        for ( const auto& s : g->solids ) { mins.push_back( s.mins ); maxs.push_back( s.maxs ); }
        g->bvh.Build( mins, maxs );

        std::lock_guard<std::mutex> lock( m_mutex );
        if ( !m_world ) return;
        auto objects = std::make_shared<std::unordered_map<int, Object>>( m_objects ? *m_objects : std::unordered_map<int, Object>{} );
        Object o;
        o.hulls = g;
        o.material = material;
        o.transform = transform;
        ( *objects )[ key ] = o;
        m_objects = objects;
    }

    void Occlusion::MoveObject( int key, const geo::Transform& transform )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        if ( !m_objects ) return;
        const auto it = m_objects->find( key );
        if ( it == m_objects->end() ) return;
        auto objects = std::make_shared<std::unordered_map<int, Object>>( *m_objects );
        ( *objects )[ key ].transform = transform;
        m_objects = objects;
    }

    void Occlusion::RemoveObject( int key )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        if ( !m_objects || !m_objects->count( key ) ) return;
        auto objects = std::make_shared<std::unordered_map<int, Object>>( *m_objects );
        objects->erase( key );
        m_objects = objects;
    }

    Occlusion::Snapshot Occlusion::Take() const
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        return { m_world, m_materials, m_objects, m_settings, m_grateMaterial };
    }

    // 1 when nothing blocks the segment, 0 when something does.
    float Occlusion::Visibility( const Snapshot& s, Vec3 a, Vec3 b ) const
    {
        if ( s.world->FirstHit( a, b ) < kEndSlack ) return 0.0f;
        if ( s.objects )
        {
            for ( const auto& [ key, o ] : *s.objects )
            {
                const geo::ModelGeometry* g = o.model > 0 ? &s.world->models[ size_t( o.model ) ] : o.hulls.get();
                if ( !g ) continue;
                const Vec3 la = o.transform.ApplyInverse( a ), lb = o.transform.ApplyInverse( b );
                bool blocked = false;
                g->bvh.Query( la, lb, [ & ]( int i )
                {
                    float t0, t1;
                    const geo::ConvexSolid& solid = g->solids[ size_t( i ) ];
                    if ( !blocked && solid.kind == geo::SolidKind::Block && geo::ClipSegment( solid, la, lb, t0, t1 ) && t0 < kEndSlack ) blocked = true;
                } );
                if ( blocked ) return 0.0f;
            }
        }
        return 1.0f;
    }

    void Occlusion::Transmission( const Snapshot& s, Vec3 a, Vec3 b, float out[ 3 ], std::vector<Crossing>* crossings ) const
    {
        out[ 0 ] = out[ 1 ] = out[ 2 ] = 1.0f;
        const geo::World& w = *s.world;
        const auto& materials = *s.materials;
        auto materialOf = [ & ]( int surface ) -> int
        {
            if ( surface < 0 || surface >= int( w.surfaceMaterial.size() ) ) return 0;
            const int m = w.surfaceMaterial[ size_t( surface ) ];
            return ( m >= 0 && m < int( materials.size() ) ) ? m : 0;
        };

        std::vector<Interval> intervals;
        w.TraceSolids( a, b, [ & ]( const geo::ConvexSolid& solid, float t0, float t1 )
        {
            if ( solid.kind == geo::SolidKind::Block ) intervals.push_back( { t0, t1, materialOf( solid.surface ) } );
            else if ( solid.kind == geo::SolidKind::Grate ) intervals.push_back( { t0, t1, s.grateMaterial } );
        } );
        if ( s.objects )
        {
            for ( const auto& [ key, o ] : *s.objects )
            {
                const geo::ModelGeometry* g = o.model > 0 ? &w.models[ size_t( o.model ) ] : o.hulls.get();
                if ( !g ) continue;
                const Vec3 la = o.transform.ApplyInverse( a ), lb = o.transform.ApplyInverse( b );
                g->bvh.Query( la, lb, [ & ]( int i )
                {
                    const geo::ConvexSolid& solid = g->solids[ size_t( i ) ];
                    float t0, t1;
                    if ( solid.kind != geo::SolidKind::Water && geo::ClipSegment( solid, la, lb, t0, t1 ) )
                    {
                        const int m = ( o.material >= 0 && o.material < int( materials.size() ) ) ? o.material : materialOf( solid.surface );
                        intervals.push_back( { t0, t1, m } );
                    }
                } );
            }
        }

        // Terrain is an open surface: pair the crossings into stretches below the ground.
        {
            struct Hit { float t; bool entering; int material; };
            std::vector<Hit> hits;
            const Vec3 d = b - a;
            w.TraceTerrain( a, b, [ & ]( int tri, float t )
            {
                const auto& idx = w.terrain.triangles[ size_t( tri ) ];
                const Vec3 p0 = w.terrain.vertices[ size_t( idx[ 0 ] ) ], p1 = w.terrain.vertices[ size_t( idx[ 1 ] ) ], p2 = w.terrain.vertices[ size_t( idx[ 2 ] ) ];
                const Vec3 e1 = p1 - p0, e2 = p2 - p0;
                const Vec3 n{ e1.y * e2.z - e1.z * e2.y, e1.z * e2.x - e1.x * e2.z, e1.x * e2.y - e1.y * e2.x };
                hits.push_back( { t, Dot( n, d ) < 0.0f, materialOf( w.terrain.surfaces[ size_t( tri ) ] ) } );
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
                    intervals.push_back( { enter < 0.0f ? 0.0f : enter, hits[ i ].t, hits[ i ].material } );
                    enter = -1.0f;
                }
            }
            if ( enter >= 0.0f ) intervals.push_back( { enter, 1.0f, material } );
        }
        if ( intervals.empty() ) return;

        // Overlapping solids are one wall; each separate wall loses on its own.
        std::sort( intervals.begin(), intervals.end(), []( const Interval& x, const Interval& y ) { return x.t0 < y.t0; } );
        const float lengthMetres = UnitsToMetres( Length( b - a ) );
        auto close = [ & ]( const Interval& run )
        {
            const float metres = ( run.t1 - run.t0 ) * lengthMetres;
            if ( metres <= 0.0f ) return;
            float t[ 3 ];
            MaterialTransmission( materials[ size_t( run.material ) ], metres, t );
            for ( int k = 0; k < 3; k++ ) out[ k ] *= t[ k ];
            if ( crossings ) crossings->push_back( { run.material, metres } );
        };
        Interval run = intervals[ 0 ];
        for ( size_t i = 1; i < intervals.size(); i++ )
        {
            if ( intervals[ i ].t0 <= run.t1 + 1e-4f ) run.t1 = std::max( run.t1, intervals[ i ].t1 );
            else
            {
                close( run );
                run = intervals[ i ];
            }
        }
        close( run );
    }

    DirectPath Occlusion::ComputeWith( const Snapshot& s, Vec3 listener, Vec3 source, int samples, bool floor ) const
    {
        DirectPath r;
        if ( !s.world || !s.settings.enabled ) return r;

        // Inside a wall (noclip, a camera in the floor): nothing sensible to compute.
        if ( s.world->InsideBlockingSolid( listener ) ) return r;

        // Probe a little towards the listener, out of whatever the sound sits on.
        const Vec3 toListener = listener - source;
        const float dist = Length( toListener );
        if ( dist < 1.0f ) return r;
        const Vec3 dir = toListener * ( 1.0f / dist );
        Vec3 probe = source + dir * std::min( kProbeOffsetUnits, dist * 0.5f );
        for ( int i = 0; i < 8 && s.world->InsideBlockingSolid( probe ); i++ ) probe = probe + dir * 8.0f;

        const float radius = s.settings.radiusMetres / kMetresPerUnit;
        const int n = std::clamp( samples, 1, kMaxSamples );
        float visible = 0.0f;
        for ( int i = 0; i < n; i++ ) visible += Visibility( s, listener, probe + m_pattern[ size_t( i ) ] * radius );
        r.occlusion = visible / float( n );

        if ( r.occlusion < 1.0f )
        {
            if ( s.settings.thickness ) Transmission( s, listener, probe, r.transmission, nullptr );
            else r.transmission[ 0 ] = r.transmission[ 1 ] = r.transmission[ 2 ] = 0.0f;
            if ( floor )
                for ( int k = 0; k < 3; k++ ) r.transmission[ k ] = std::max( r.transmission[ k ], s.settings.floor[ k ] );
        }
        return r;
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

    void Occlusion::Bend( const Snapshot& s, Vec3 listener, Vec3 source, const std::vector<Vec3>& near, DirectPath& r ) const
    {
        r.bent = false;
        const float direct = Length( source - listener );
        auto clear = [ & ]( Vec3 a, Vec3 b ) { return Visibility( s, a, b ) > 0.5f; };

        // One corner: the shortest listener -> point -> sound with both legs clear. Only points
        // at least halfway to where the straight line is blocked can see round it, so the many
        // points between the listener and the wall aren't tried.
        const Vec3 along = ( source - listener ) * ( 1.0f / std::max( 1.0f, direct ) );
        const float blockedAt = s.world->FirstHit( listener, source ) * direct;
        struct Cand { float length; Vec3 p, q; };
        std::vector<Cand> one;
        one.reserve( near.size() );
        for ( const Vec3& p : near )
        {
            if ( Dot( p - listener, along ) < 0.5f * blockedAt ) continue;
            const float l = Length( p - listener ) + Length( source - p );
            if ( l < direct + kBendMaxDetour ) one.push_back( { l, p, p } );
        }
        // And the edges of what blocks the straight line: the corners of each blocking brush
        // (its vertical edges at the line's height, and over its top), just outside it. Doorways
        // and corners far away fall between the fanned rays; these don't.
        s.world->TraceSolids( listener, source, [ & ]( const geo::ConvexSolid& solid, float t0, float )
        {
            if ( solid.kind != geo::SolidKind::Block ) return;
            const Vec3 at = listener + ( source - listener ) * t0;
            const Vec3 mid = ( solid.mins + solid.maxs ) * 0.5f;
            for ( float m : { 8.0f, 32.0f } )   // just outside, and a little further (thick walls)
            {
                const Vec3 corners[] = {
                    { solid.mins.x - m, solid.mins.y - m, at.z }, { solid.maxs.x + m, solid.mins.y - m, at.z },
                    { solid.mins.x - m, solid.maxs.y + m, at.z }, { solid.maxs.x + m, solid.maxs.y + m, at.z },
                    { mid.x, solid.mins.y - m, at.z }, { mid.x, solid.maxs.y + m, at.z },
                    { solid.mins.x - m, mid.y, at.z }, { solid.maxs.x + m, mid.y, at.z },
                    { at.x, at.y, solid.maxs.z + m },
                };
                for ( const Vec3& c : corners )
                {
                    const float l = Length( c - listener ) + Length( source - c );
                    if ( l < direct + kBendMaxDetour ) one.push_back( { l, c, c } );
                }
            }
        } );
        std::sort( one.begin(), one.end(), []( const Cand& a, const Cand& b ) { return a.length < b.length; } );
        int checks = 0;
        const Cand* found = nullptr;
        for ( const Cand& c : one )
        {
            if ( ++checks > 64 ) break;
            if ( clear( c.p, source ) && clear( listener, c.p ) ) { found = &c; break; }
        }
        Vec3 p, q;
        bool two = false;
        if ( found ) p = q = found->p;
        else
        {
            // Two corners: a point the listener sees and one the sound sees, that see each other.
            std::vector<Vec3> far;
            Fan( s, source, 16, false, far );
            std::vector<Cand> pairs;
            const size_t nearCount = std::min<size_t>( one.size(), 48 );
            for ( size_t i = 0; i < nearCount; i++ )
                for ( const Vec3& f : far )
                {
                    const float l = Length( one[ i ].p - listener ) + Length( f - one[ i ].p ) + Length( source - f );
                    if ( l < direct + kBendMaxDetour ) pairs.push_back( { l, one[ i ].p, f } );
                }
            const size_t keep = std::min<size_t>( pairs.size(), 64 );
            std::partial_sort( pairs.begin(), pairs.begin() + std::ptrdiff_t( keep ), pairs.end(), []( const Cand& a, const Cand& b ) { return a.length < b.length; } );
            for ( size_t i = 0; i < keep; i++ )
            {
                const Cand& c = pairs[ i ];
                if ( clear( c.p, c.q ) && clear( listener, c.p ) && clear( c.q, source ) ) { p = c.p; q = c.q; two = true; found = &c; break; }
            }
            if ( !found ) return;
        }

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
        float excess[ 2 ] = { 0.0f, 0.0f };
        if ( !two )
        {
            p = tighten( p, listener, source );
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
            p = q = la <= lb ? a : b;
            r.bendLength = Length( p - listener ) + Length( source - p );
            excess[ 0 ] = r.bendLength - direct;
        }
        else
        {
            p = tighten( p, listener, q );
            q = tighten( q, p, source );
            r.bendLength = Length( p - listener ) + Length( q - p ) + Length( source - q );
            excess[ 0 ] = Length( p - listener ) + Length( q - p ) - Length( q - listener );
            excess[ 1 ] = Length( q - p ) + Length( source - q ) - Length( source - p );
        }
        // How sharply the way turns at each corner (source -> corner -> listener), degrees.
        auto turn = []( Vec3 from, Vec3 at, Vec3 to )
        {
            const Vec3 a = at - from, b = to - at;
            const float la = Length( a ), lb = Length( b );
            if ( la < 1e-3f || lb < 1e-3f ) return 0.0f;
            return std::acos( std::clamp( Dot( a, b ) / ( la * lb ), -1.0f, 1.0f ) ) * 57.29578f;
        };
        const float turn0 = two ? turn( q, p, listener ) : turn( source, p, listener );
        const float turn1 = two ? turn( source, q, p ) : 0.0f;
        for ( int k = 0; k < 3; k++ )
        {
            // Each edge: diffraction by the detour, at most the turn's cap (no step at the shadow line).
            float db = std::min( EdgeLossDb( UnitsToMetres( excess[ 0 ] ), kBandHz[ k ] ), soundmap::TurnLossCapDb( turn0, k ) );
            if ( two ) db = std::min( 40.0f, db + std::min( EdgeLossDb( UnitsToMetres( excess[ 1 ] ), kBandHz[ k ] ), soundmap::TurnLossCapDb( turn1, k ) ) );
            r.bend[ k ] = std::pow( 10.0f, -db / 20.0f );
        }
        r.bendFrom = p;
        r.bent = true;
    }

    DirectPath Occlusion::Estimate( Vec3 listener, Vec3 source ) const
    {
        const Snapshot s = Take();
        return ComputeWith( s, listener, source, 1 );
    }

    bool Occlusion::InWater( Vec3 p ) const
    {
        const Snapshot s = Take();
        return s.world && s.world->InWater( p );
    }

    DirectPath Occlusion::Compute( Vec3 listener, Vec3 source ) const
    {
        const Snapshot s = Take();
        DirectPath r = ComputeWith( s, listener, source, s.settings.samples );
        if ( s.world && s.settings.bending && r.occlusion < 1.0f )
        {
            std::vector<Vec3> near;
            Fan( s, listener, 24, true, near );
            Bend( s, listener, source, near, r );
        }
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
            st.objects = m_objects ? int( m_objects->size() ) : 0;
        }
        st.updates = m_updates.load();
        st.lastPassMs = m_lastPassMs.load();
        st.maxPassMs = m_maxPassMs.load();
        st.activeSources = m_active.load();
        return st;
    }

    void Occlusion::Worker()
    {
        std::vector<SourceInput> inputs;
        std::vector<Vec3> near;              // what the listener sees, for bending
        std::shared_ptr<const soundmap::SoundMap> propagationMap;
        std::unique_ptr<soundmap::Propagator> propagator;
        Vec3 nearFrom{ 1e9f, 1e9f, 1e9f };
        auto nearTime = std::chrono::steady_clock::now();
        uint64_t pass = 0;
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
                s = { m_world, m_materials, m_objects, m_settings, m_grateMaterial, m_soundMap, m_doorOpen };
                listener = m_listener;
                inputs = m_inputs;
            }
            if ( !s.world ) continue;

            const auto t0 = std::chrono::steady_clock::now();
            pass++;
            if ( s.soundMap != propagationMap )
            {
                propagationMap = s.soundMap;
                propagator = propagationMap ? std::make_unique<soundmap::Propagator>( *propagationMap ) : nullptr;
            }
            if ( propagator )
            {
                for ( size_t d = 0; d < s.doorOpen.size(); d++ ) propagator->SetDoorOpen( int( d ), s.doorOpen[ d ] );
                m_listenerRegion = propagationMap->RegionAt( listener );
            }
            // The listener's fan: again when they moved 16 units or after a quarter second.
            if ( s.settings.bending && ( Length( listener - nearFrom ) > 16.0f || t0 - nearTime > std::chrono::milliseconds( 250 ) ) )
            {
                near.clear();
                Fan( s, listener, 24, true, near );
                nearFrom = listener;
                nearTime = t0;
            }
            int active = 0;
            for ( size_t i = 0; i < inputs.size(); i++ )
            {
                const SourceInput& in = inputs[ i ];
                if ( !in.active ) continue;
                active++;
                soundmap::Propagation prop;
                if ( propagator ) prop = propagator->Compute( listener, in.position );
                const bool otherRoom = prop.valid && prop.sourceRegion != prop.listenerRegion;
                // In another room with a way through the openings, that way (and the rooms' reverb)
                // carries what the floor stood in for: no floor, or it would be counted twice.
                DirectPath r = ComputeWith( s, listener, in.position, s.settings.samples, !( otherRoom && prop.wayCount > 0 ) );
                // Bending: searched for each sound about ten times a second (every fourth pass,
                // spread over the sounds), the last result kept in between. Not for a sound in
                // another room of the sound map: its ways through the openings replace it.
                BendCache& cache = m_bendCache[ i ];
                if ( cache.generation != in.generation ) cache = BendCache{ in.generation, false, {} };
                if ( s.settings.bending && r.occlusion < 1.0f && !otherRoom )
                {
                    if ( !cache.has || ( pass + i ) % 4 == 0 )
                    {
                        Bend( s, listener, in.position, near, r );
                        cache.path = r;
                        cache.has = true;
                    }
                    r.bent = cache.path.bent;
                    std::copy( cache.path.bend, cache.path.bend + 3, r.bend );
                    r.bendLength = cache.path.bendLength;
                    r.bendFrom = cache.path.bendFrom;
                }
                else cache.has = false;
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
            }
            const double ms = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - t0 ).count();
            m_lastPassMs = ms;
            if ( ms > m_maxPassMs.load() ) m_maxPassMs = ms;
            m_active = active;
        }
    }
}
