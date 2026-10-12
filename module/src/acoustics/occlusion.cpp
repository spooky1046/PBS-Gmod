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

    Occlusion::Occlusion( int slots ) : m_inputs( size_t( slots ) ), m_slots( size_t( slots ) ), m_pattern( SamplePattern() ) {}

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
        if ( in.generation != generation ) m_slots[ slot ].valid = false;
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

    DirectPath Occlusion::ComputeWith( const Snapshot& s, Vec3 listener, Vec3 source, int samples ) const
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
            for ( int k = 0; k < 3; k++ ) r.transmission[ k ] = std::max( r.transmission[ k ], s.settings.floor[ k ] );
        }
        return r;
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
        return ComputeWith( s, listener, source, s.settings.samples );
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
        for ( ;; )
        {
            Snapshot s;
            Vec3 listener;
            {
                std::unique_lock<std::mutex> lock( m_mutex );
                const auto wait = std::chrono::duration<double>( 1.0 / double( m_settings.rateHz ) );
                m_cv.wait_for( lock, wait, [ this ] { return m_stop; } );
                if ( m_stop ) return;
                s = { m_world, m_materials, m_objects, m_settings, m_grateMaterial };
                listener = m_listener;
                inputs = m_inputs;
            }
            if ( !s.world ) continue;

            const auto t0 = std::chrono::steady_clock::now();
            int active = 0;
            for ( size_t i = 0; i < inputs.size(); i++ )
            {
                const SourceInput& in = inputs[ i ];
                if ( !in.active ) continue;
                active++;
                const DirectPath r = ComputeWith( s, listener, in.position, s.settings.samples );
                Slot& slot = m_slots[ i ];
                slot.valid.store( false, std::memory_order_relaxed );
                slot.generation.store( in.generation, std::memory_order_relaxed );
                slot.occlusion.store( r.occlusion, std::memory_order_relaxed );
                slot.t0.store( r.transmission[ 0 ], std::memory_order_relaxed );
                slot.t1.store( r.transmission[ 1 ], std::memory_order_relaxed );
                slot.t2.store( r.transmission[ 2 ], std::memory_order_relaxed );
                slot.valid.store( true, std::memory_order_release );
                m_updates++;
            }
            const double ms = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - t0 ).count();
            m_lastPassMs = ms;
            if ( ms > m_maxPassMs.load() ) m_maxPassMs = ms;
            m_active = active;
        }
    }
}
