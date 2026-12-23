#include "reflections.h"

#include "../engine/coords.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>

namespace pbs
{
    namespace
    {
        IPLCoordinateSpace3 Space( const ListenerState& l )
        {
            IPLCoordinateSpace3 s{};
            s.origin = ToSteamAudioPoint( l.position );
            s.ahead = ToSteamAudioDirection( l.forward );
            s.up = ToSteamAudioDirection( l.up );
            // Right-handed: right = ahead x up.
            s.right = { s.ahead.y * s.up.z - s.ahead.z * s.up.y, s.ahead.z * s.up.x - s.ahead.x * s.up.z, s.ahead.x * s.up.y - s.ahead.y * s.up.x };
            return s;
        }

        // The late tail's level against the convolution's (the omni channel feeds a two-output FDN;
        // set so the tail meets the response where the convolution ends, P6-style test in
        // pbs_tests).
        constexpr double kLateCalibration = 1.5;

        IPLMaterial ToIpl( const AcousticMaterial& m )
        {
            IPLMaterial i{};
            for ( int b = 0; b < 3; b++ )
            {
                i.absorption[ b ] = std::clamp( m.absorption[ b ], 0.0f, 1.0f );
                i.transmission[ b ] = std::clamp( m.transmission[ b ], 0.0f, 1.0f );
            }
            i.scattering = std::clamp( m.scattering, 0.0f, 1.0f );
            return i;
        }
    }

    Reflections::Reflections() = default;

    Reflections::~Reflections()
    {
        Shutdown();
    }

    bool Reflections::Init( IPLContext context, IPLHRTF hrtf, int sampleRate, int frameSize, std::string& error, bool startWorker, int slots )
    {
        m_context = context;
        m_slots = std::max( 0, slots );
        m_hrtf = hrtf;
        m_sampleRate = sampleRate;
        m_frameSize = frameSize;

        // Embree ray tracing when the Steam Audio build has it (2.5x faster in the box-room
        // test), Steam Audio's own otherwise. PBS_NO_EMBREE=1 forces the latter, for diagnosis.
        if ( !std::getenv( "PBS_NO_EMBREE" ) && iplEmbreeDeviceCreate( m_context, nullptr, &m_embree ) == IPL_STATUS_SUCCESS ) m_sceneType = IPL_SCENETYPE_EMBREE;
        else
        {
            m_embree = nullptr;
            m_sceneType = IPL_SCENETYPE_DEFAULT;
        }

        IPLSimulationSettings sim{};
        sim.flags = IPLSimulationFlags( IPL_SIMULATIONFLAGS_REFLECTIONS | IPL_SIMULATIONFLAGS_PATHING );
        sim.sceneType = m_sceneType;
        sim.reflectionType = IPL_REFLECTIONEFFECTTYPE_HYBRID;
        sim.maxNumOcclusionSamples = 1;
        sim.maxNumRays = kMaxRays;
        sim.numDiffuseSamples = 32;
        sim.maxDuration = kMaxDuration;
        sim.maxOrder = 1;
        sim.maxNumSources = 1 + kSpots + m_slots;
        sim.numThreads = 2;
        sim.rayBatchSize = 1;
        sim.numVisSamples = 4;   // pathing validation
        sim.samplingRate = sampleRate;
        sim.frameSize = frameSize;
        if ( iplSimulatorCreate( m_context, &sim, &m_simulator ) != IPL_STATUS_SUCCESS )
        {
            error = "iplSimulatorCreate failed";
            Shutdown();
            return false;
        }

        IPLSourceSettings src{};
        src.flags = IPL_SIMULATIONFLAGS_REFLECTIONS;
        if ( iplSourceCreate( m_simulator, &src, &m_source ) != IPL_STATUS_SUCCESS )
        {
            error = "iplSourceCreate failed";
            Shutdown();
            return false;
        }
        iplSourceAdd( m_source, m_simulator );
        iplSimulatorCommit( m_simulator );

        // One pathing source per voice, added to the simulator only while its voice plays.
        m_pathSlots = std::make_unique<PathSlot[]>( size_t( m_slots ) );
        m_pathInputs.assign( size_t( m_slots ), PathInput{} );
        m_pathAdded.assign( size_t( m_slots ), 0 );
        m_pathGeneration.assign( size_t( m_slots ), 0 );
        m_lastPath.assign( size_t( m_slots ), LastPath{} );
        m_callbackData.assign( size_t( m_slots ), PathCallbackData{} );
        m_pathSources.assign( size_t( m_slots ), nullptr );
        for ( int i = 0; i < m_slots; i++ )
        {
            IPLSourceSettings ps{};
            ps.flags = IPL_SIMULATIONFLAGS_PATHING;
            if ( iplSourceCreate( m_simulator, &ps, &m_pathSources[ size_t( i ) ] ) != IPL_STATUS_SUCCESS )
            {
                error = "iplSourceCreate (pathing) failed";
                Shutdown();
                return false;
            }
        }

        IPLAudioSettings audio{ sampleRate, frameSize };
        m_irSize = int( kMaxDuration * float( sampleRate ) );
        IPLReflectionEffectSettings effect{};
        effect.type = IPL_REFLECTIONEFFECTTYPE_HYBRID;
        effect.irSize = m_irSize;
        effect.numChannels = 4;   // first-order Ambisonics
        IPLAmbisonicsDecodeEffectSettings decode{};
        decode.speakerLayout.type = IPL_SPEAKERLAYOUTTYPE_STEREO;
        decode.hrtf = m_hrtf;
        decode.maxOrder = 1;
        if ( iplReflectionEffectCreate( m_context, &audio, &effect, &m_effect ) != IPL_STATUS_SUCCESS ||
             iplAmbisonicsDecodeEffectCreate( m_context, &audio, &decode, &m_decode ) != IPL_STATUS_SUCCESS ||
             AllocateSilent( m_context, 1, frameSize, &m_in ) != IPL_STATUS_SUCCESS ||
             AllocateSilent( m_context, 4, frameSize, &m_ambi ) != IPL_STATUS_SUCCESS ||
             AllocateSilent( m_context, 2, frameSize, &m_out ) != IPL_STATUS_SUCCESS )
        {
            error = "could not create the reverb effects";
            Shutdown();
            return false;
        }

        for ( int k = 0; k < kSpots; k++ )
        {
            IPLSourceSettings ss{};
            ss.flags = IPL_SIMULATIONFLAGS_REFLECTIONS;
            if ( iplSourceCreate( m_simulator, &ss, &m_spotSource[ k ] ) != IPL_STATUS_SUCCESS ||
                 iplReflectionEffectCreate( m_context, &audio, &effect, &m_spotEffect[ k ] ) != IPL_STATUS_SUCCESS ||
                 AllocateSilent( m_context, 1, frameSize, &m_spotIn[ k ] ) != IPL_STATUS_SUCCESS ||
                 AllocateSilent( m_context, 4, frameSize, &m_spotAmbi[ k ] ) != IPL_STATUS_SUCCESS )
            {
                error = "could not create the reverb spots";
                Shutdown();
                return false;
            }
        }

        // Far echo: without it the reverb still works.
        m_farReady = m_farEcho.Init( m_context, m_hrtf, sampleRate, frameSize );

        // The late tail's FDN: long lines, enough of them for a hall that rings 8 s (lines for a mid-sized
        // room rang like metal in one); its times follow the room (Retune). In a small room it never
        // matters: that is silent when this takes over.
        const float lateStart[ 3 ] = { 1.0f, 1.0f, 1.0f };
        m_late.Init( sampleRate );
        m_late.Configure( lateStart, 24.0f, 3u );
        m_lateIn.assign( size_t( frameSize ), 0.0f );
        for ( int b = 0; b < 3; b++ ) m_lateApplied[ b ] = 1.0f;
        m_lateFeedApplied = 0.0f;

        if ( startWorker )
        {
            m_stop = false;
            m_thread = std::thread( [ this ] { Worker(); } );
        }
        return true;
    }

    void Reflections::Shutdown()
    {
        {
            std::lock_guard<std::mutex> lock( m_mutex );
            m_stop = true;
        }
        m_cv.notify_all();
        if ( m_thread.joinable() ) m_thread.join();
        m_ready = false;
        StopBake();
        if ( m_simulator ) DropProbes();
        for ( auto& src : m_pathSources )
            if ( src ) iplSourceRelease( &src );
        m_pathSources.clear();

        m_farEcho.Shutdown();
        m_farReady = false;
        if ( m_in.data ) iplAudioBufferFree( m_context, &m_in );
        if ( m_ambi.data ) iplAudioBufferFree( m_context, &m_ambi );
        if ( m_out.data ) iplAudioBufferFree( m_context, &m_out );
        m_in = m_ambi = m_out = IPLAudioBuffer{};
        for ( int k = 0; k < kSpots; k++ )
        {
            if ( m_spotIn[ k ].data ) iplAudioBufferFree( m_context, &m_spotIn[ k ] );
            if ( m_spotAmbi[ k ].data ) iplAudioBufferFree( m_context, &m_spotAmbi[ k ] );
            m_spotIn[ k ] = m_spotAmbi[ k ] = IPLAudioBuffer{};
            if ( m_spotEffect[ k ] ) iplReflectionEffectRelease( &m_spotEffect[ k ] );
            if ( m_spotSource[ k ] )
            {
                if ( m_spotAdded[ k ] && m_simulator ) iplSourceRemove( m_spotSource[ k ], m_simulator );
                iplSourceRelease( &m_spotSource[ k ] );
            }
            m_spotAdded[ k ] = false;
            m_spotEffect[ k ] = nullptr;
            m_spotSource[ k ] = nullptr;
            m_spots[ k ] = SpotState{};
        }
        if ( m_effect ) iplReflectionEffectRelease( &m_effect );
        if ( m_decode ) iplAmbisonicsDecodeEffectRelease( &m_decode );
        if ( m_source )
        {
            if ( m_simulator ) iplSourceRemove( m_source, m_simulator );
            iplSourceRelease( &m_source );
        }
        ReleaseScene();
        if ( m_simulator ) iplSimulatorRelease( &m_simulator );
        if ( m_embree ) iplEmbreeDeviceRelease( &m_embree );
        m_effect = nullptr;
        m_decode = nullptr;
        m_source = nullptr;
        m_simulator = nullptr;
        m_embree = nullptr;
    }

    namespace
    {
        void ReleaseObjectMesh( IPLScene scene, IPLStaticMesh& mesh )
        {
            if ( mesh && scene ) iplStaticMeshRemove( mesh, scene );
            if ( mesh ) iplStaticMeshRelease( &mesh );
            mesh = nullptr;
        }
    }

    void Reflections::SetModelObject( int key, int model, const geo::Transform& transform )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        Object& o = m_objects[ key ];
        if ( o.model != model || !o.hulls.empty() ) o.removed = true;   // a different object under this key: rebuild
        o.model = model;
        o.hulls.clear();
        o.transform = transform;
        o.moved = true;
        m_cv.notify_all();
    }

    void Reflections::SetHullObject( int key, const std::vector<std::vector<Vec3>>& hulls, int material, const geo::Transform& transform )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        Object& o = m_objects[ key ];
        o.removed = true;   // rebuild with these hulls
        o.model = -1;
        o.hulls = hulls;
        o.material = material;
        o.transform = transform;
        o.moved = true;
        m_cv.notify_all();
    }

    void Reflections::MoveObject( int key, const geo::Transform& transform )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        const auto it = m_objects.find( key );
        if ( it == m_objects.end() ) return;
        it->second.transform = transform;
        it->second.moved = true;
    }

    void Reflections::RemoveObject( int key )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        const auto it = m_objects.find( key );
        if ( it == m_objects.end() ) return;
        it->second.removed = true;
        it->second.model = -2;   // gone for good once released
    }

    void Reflections::SaveObj( const std::string& path )
    {
        if ( m_scene ) iplSceneSaveOBJ( m_scene, path.c_str() );
    }

    int Reflections::ObjectCount() const
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        int n = 0;
        for ( const auto& [ key, o ] : m_objects )
            if ( o.mesh ) n++;
        return n;
    }

    void Reflections::ApplyObjects()
    {
        if ( !m_scene ) return;
        // What changed is copied under the lock; the meshes are built and the scene committed
        // without it. Committing a big map's scene takes tens of ms, and the game thread waits
        // on this lock for every sound it starts or moves (Fazbear's Forgotten: 65 to 75 ms
        // stalls in Play, Update and SetListener, perf test 2026-10-18).
        struct Job
        {
            int key = 0;
            bool build = false;
            int model = -1;
            std::vector<std::vector<Vec3>> hulls;
            int material = 0;
            geo::Transform transform;
            IPLStaticMesh old = nullptr;
            IPLStaticMesh mesh = nullptr;
        };
        std::vector<Job> jobs;
        {
            std::lock_guard<std::mutex> lock( m_mutex );
            for ( auto it = m_objects.begin(); it != m_objects.end(); )
            {
                Object& o = it->second;
                if ( o.removed )
                {
                    if ( o.mesh ) { Job j; j.key = it->first; j.old = o.mesh; jobs.push_back( std::move( j ) ); o.mesh = nullptr; }
                    o.removed = false;
                    if ( o.model == -2 ) { it = m_objects.erase( it ); continue; }
                    o.moved = true;
                }
                if ( !o.moved && o.mesh ) { ++it; continue; }
                Job j;
                j.key = it->first;
                j.build = true;
                j.model = o.model;
                j.hulls = o.hulls;
                j.material = o.material;
                j.transform = o.transform;
                j.old = o.mesh;
                o.mesh = nullptr;
                o.moved = false;
                jobs.push_back( std::move( j ) );
                ++it;
            }
        }
        if ( jobs.empty() ) return;

        std::vector<IPLMaterial> table;
        for ( const AcousticMaterial& m : m_materials ) table.push_back( ToIpl( m ) );
        if ( table.empty() ) table.push_back( ToIpl( AcousticMaterial{} ) );
        for ( Job& j : jobs )
        {
            ReleaseObjectMesh( m_scene, j.old );
            if ( !j.build ) continue;
            // The object's triangles in its own space, then placed where its entity is.
            geo::TriangleMesh local;
            if ( j.model > 0 && m_world && j.model < int( m_world->models.size() ) ) local = m_world->models[ size_t( j.model ) ].mesh;
            else
                for ( const auto& hull : j.hulls )
                    for ( size_t v = 0; v + 2 < hull.size(); v += 3 ) local.AddPolygon( { hull[ v ], hull[ v + 1 ], hull[ v + 2 ] }, -1 );
            if ( local.triangles.empty() ) continue;

            std::vector<IPLVector3> vertices( local.vertices.size() );
            for ( size_t i = 0; i < vertices.size(); i++ ) vertices[ i ] = ToSteamAudioPoint( j.transform.Apply( local.vertices[ i ] ) );
            std::vector<IPLTriangle> triangles( local.triangles.size() );
            std::vector<IPLint32> indices( local.triangles.size() );
            for ( size_t i = 0; i < triangles.size(); i++ )
            {
                for ( int k = 0; k < 3; k++ ) triangles[ i ].indices[ k ] = local.triangles[ i ][ size_t( k ) ];
                const int sf = local.surfaces[ i ];
                int m = j.material;
                if ( sf >= 0 && m_world && sf < int( m_world->surfaceMaterial.size() ) ) m = m_world->surfaceMaterial[ size_t( sf ) ];
                indices[ i ] = ( m >= 0 && m < int( table.size() ) ) ? m : 0;
            }
            IPLStaticMeshSettings settings{};
            settings.numVertices = int( vertices.size() );
            settings.numTriangles = int( triangles.size() );
            settings.numMaterials = int( table.size() );
            settings.vertices = vertices.data();
            settings.triangles = triangles.data();
            settings.materialIndices = indices.data();
            settings.materials = table.data();
            if ( iplStaticMeshCreate( m_scene, &settings, &j.mesh ) == IPL_STATUS_SUCCESS ) iplStaticMeshAdd( j.mesh, m_scene );
            else j.mesh = nullptr;
        }
        {
            // Hand the new meshes to their objects (one that moved again meanwhile is rebuilt on
            // the next pass, releasing this one then).
            std::lock_guard<std::mutex> lock( m_mutex );
            for ( Job& j : jobs )
            {
                if ( !j.mesh ) continue;
                const auto it = m_objects.find( j.key );
                if ( it != m_objects.end() && !it->second.mesh ) it->second.mesh = j.mesh;
                else ReleaseObjectMesh( m_scene, j.mesh );
            }
        }
        iplSceneCommit( m_scene );
    }

    void Reflections::ReleaseScene()
    {
        {
            // Object meshes belong to the scene being released: drop them, keep the wanted state.
            std::lock_guard<std::mutex> lock( m_mutex );
            for ( auto& [ key, o ] : m_objects )
            {
                ReleaseObjectMesh( m_scene, o.mesh );
                o.moved = true;
            }
        }
        if ( m_mesh && m_scene ) iplStaticMeshRemove( m_mesh, m_scene );
        if ( m_mesh ) iplStaticMeshRelease( &m_mesh );
        if ( m_scene ) iplSceneRelease( &m_scene );
        m_mesh = nullptr;
        m_scene = nullptr;
        m_sceneLoaded = false;
    }

    bool Reflections::BuildScene( const geo::World& w, const std::vector<AcousticMaterial>& materials, std::string& error )
    {
        const auto t0 = std::chrono::steady_clock::now();
        IPLSceneSettings settings{};
        settings.type = m_sceneType;
        settings.embreeDevice = m_embree;
        IPLScene scene = nullptr;
        if ( iplSceneCreate( m_context, &settings, &scene ) != IPL_STATUS_SUCCESS )
        {
            error = "iplSceneCreate failed";
            return false;
        }

        std::vector<IPLVector3> vertices( w.mesh.vertices.size() );
        for ( size_t i = 0; i < vertices.size(); i++ ) vertices[ i ] = ToSteamAudioPoint( w.mesh.vertices[ i ] );
        std::vector<IPLTriangle> triangles( w.mesh.triangles.size() );
        std::vector<IPLint32> indices( w.mesh.triangles.size() );
        std::vector<IPLMaterial> table;
        for ( const AcousticMaterial& m : materials ) table.push_back( ToIpl( m ) );
        if ( table.empty() ) table.push_back( ToIpl( AcousticMaterial{} ) );
        for ( size_t i = 0; i < triangles.size(); i++ )
        {
            for ( int k = 0; k < 3; k++ ) triangles[ i ].indices[ k ] = w.mesh.triangles[ i ][ size_t( k ) ];
            const int s = w.mesh.surfaces[ i ];
            const int m = ( s >= 0 && s < int( w.surfaceMaterial.size() ) ) ? w.surfaceMaterial[ size_t( s ) ] : 0;
            indices[ i ] = ( m >= 0 && m < int( table.size() ) ) ? m : 0;
        }

        IPLStaticMeshSettings mesh{};
        mesh.numVertices = int( vertices.size() );
        mesh.numTriangles = int( triangles.size() );
        mesh.numMaterials = int( table.size() );
        mesh.vertices = vertices.data();
        mesh.triangles = triangles.data();
        mesh.materialIndices = indices.data();
        mesh.materials = table.data();
        IPLStaticMesh staticMesh = nullptr;
        if ( !triangles.empty() && iplStaticMeshCreate( scene, &mesh, &staticMesh ) != IPL_STATUS_SUCCESS )
        {
            iplSceneRelease( &scene );
            error = "iplStaticMeshCreate failed";
            return false;
        }
        if ( staticMesh ) iplStaticMeshAdd( staticMesh, scene );
        iplSceneCommit( scene );

        // Swap scenes. Only this thread runs simulations, so nothing is running now.
        iplSimulatorSetScene( m_simulator, scene );
        iplSimulatorCommit( m_simulator );
        ReleaseScene();
        m_scene = scene;
        m_mesh = staticMesh;
        ApplyObjects();   // put the moving objects into the new scene
        m_sceneLoaded = true;
        m_lastBuildMs = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - t0 ).count();
        return true;
    }

    void Reflections::UpdateSpots( const ListenerState& listener, const ReflectionSettings& settings )
    {
        const auto now = std::chrono::steady_clock::now();
        std::vector<PathInput> inputs;
        if ( settings.perSource )
        {
            std::lock_guard<std::mutex> lock( m_mutex );
            inputs = m_pathInputs;
        }
        const float r2 = kSpotRadius * kSpotRadius, near2 = kSpotMinDistance * kSpotMinDistance;
        auto dist2 = []( Vec3 a, Vec3 b ) { const Vec3 d = a - b; return Dot( d, d ); };

        for ( const PathInput& in : inputs )
        {
            if ( !in.active || dist2( in.position, listener.position ) < near2 ) continue;
            // Any sound near a spot keeps it (it may be using it); a loud one moves it there.
            int nearest = -1;
            float best = r2;
            for ( int k = 0; k < kSpots; k++ )
            {
                const float d = m_spots[ k ].active ? dist2( m_spots[ k ].position, in.position ) : r2 * 4.0f;
                if ( d <= best ) { best = d; nearest = k; }
            }
            if ( nearest >= 0 )
            {
                m_spots[ nearest ].used = now;
                if ( in.level >= kSpotLevel ) m_spots[ nearest ].position = in.position;
                continue;
            }
            if ( in.level < kSpotLevel ) continue;
            // A new place: a free spot, or the one unused the longest (if idle for a second).
            int pick = -1;
            for ( int k = 0; k < kSpots && pick < 0; k++ )
                if ( !m_spots[ k ].active ) pick = k;
            if ( pick < 0 )
            {
                for ( int k = 0; k < kSpots; k++ )
                    if ( now - m_spots[ k ].used > std::chrono::seconds( 1 ) && ( pick < 0 || m_spots[ k ].used < m_spots[ pick ].used ) ) pick = k;
            }
            if ( pick >= 0 ) m_spots[ pick ] = { true, in.position, now };
        }

        // Spots end when nothing has played near them for a while, or the listener walked up
        // to them (the shared reverb is the same then), or the feature is off.
        bool changed = false;
        int count = 0;
        for ( int k = 0; k < kSpots; k++ )
        {
            SpotState& sp = m_spots[ k ];
            if ( sp.active && ( !settings.perSource || now - sp.used > std::chrono::seconds( 4 ) || dist2( sp.position, listener.position ) < near2 * 0.5f ) ) sp.active = false;
            if ( sp.active && !m_spotAdded[ k ] ) { iplSourceAdd( m_spotSource[ k ], m_simulator ); m_spotAdded[ k ] = true; changed = true; }
            if ( !sp.active && m_spotAdded[ k ] ) { iplSourceRemove( m_spotSource[ k ], m_simulator ); m_spotAdded[ k ] = false; changed = true; }
            if ( sp.active ) count++;
        }
        if ( changed ) iplSimulatorCommit( m_simulator );
        m_spotCount = count;
    }

    void Reflections::BeginBlock()
    {
        // Never wait on the game thread: if it's writing right now, keep the last copy.
        if ( !m_paramsMutex.try_lock() ) return;
        m_audioParams = m_params;
        m_audioHasParams = m_hasParams;
        for ( int k = 0; k < kSpots; k++ )
        {
            if ( m_spotPublished[ k ].active && m_spotParams[ k ].ir )
            {
                m_spotAudioParams[ k ] = m_spotParams[ k ];
                m_spotAudio[ k ] = m_spotPublished[ k ];
            }
            else if ( m_spotAudio[ k ].active )
            {
                // Ended: let what's still ringing in it ring out (no new sounds use it).
                m_spotAudio[ k ].active = false;
                m_spotTail[ k ] = m_irSize + m_frameSize;
            }
        }
        m_paramsMutex.unlock();
    }

    int Reflections::SpotFor( Vec3 position ) const
    {
        int best = -1;
        float bestDist = kSpotRadius * kSpotRadius;
        for ( int k = 0; k < kSpots; k++ )
        {
            if ( !m_spotAudio[ k ].active ) continue;
            const Vec3 d = m_spotAudio[ k ].position - position;
            const float dd = Dot( d, d );
            if ( dd <= bestDist ) { bestDist = dd; best = k; }
        }
        return best;
    }

    void Reflections::RunOnce( const ListenerState& listener, const ReflectionSettings& s )
    {
        const auto t0 = std::chrono::steady_clock::now();
        IPLSimulationSharedInputs shared{};
        shared.listener = Space( listener );
        shared.numRays = std::clamp( s.rays, 256, kMaxRays );
        shared.numBounces = std::clamp( s.bounces, 1, 64 );
        shared.duration = std::clamp( s.duration, 0.1f, kMaxDuration );
        shared.order = 1;
        shared.irradianceMinDistance = 1.0f;
        iplSimulatorSetSharedInputs( m_simulator, IPL_SIMULATIONFLAGS_REFLECTIONS, &shared );

        IPLSimulationInputs in{};
        in.flags = IPL_SIMULATIONFLAGS_REFLECTIONS;
        in.source = Space( listener );   // listener-centric: the room around you
        in.distanceAttenuationModel.type = IPL_DISTANCEATTENUATIONTYPE_DEFAULT;
        in.airAbsorptionModel.type = IPL_AIRABSORPTIONTYPE_DEFAULT;
        in.directivity.dipoleWeight = 0.0f;
        in.directivity.dipolePower = 1.0f;
        in.reverbScale[ 0 ] = in.reverbScale[ 1 ] = in.reverbScale[ 2 ] = 1.0f;
        in.hybridReverbTransitionTime = std::clamp( s.transition, 0.1f, shared.duration );
        in.hybridReverbOverlapPercent = 0.25f;
        in.baked = IPL_FALSE;
        iplSourceSetInputs( m_source, IPL_SIMULATIONFLAGS_REFLECTIONS, &in );
        UpdateSpots( listener, s );
        for ( int k = 0; k < kSpots; k++ )
        {
            if ( !m_spots[ k ].active ) continue;
            IPLSimulationInputs si = in;   // same model as the shared reverb, from the spot
            si.source = Space( listener );
            si.source.origin = ToSteamAudioPoint( m_spots[ k ].position );
            iplSourceSetInputs( m_spotSource[ k ], IPL_SIMULATIONFLAGS_REFLECTIONS, &si );
        }

        iplSimulatorRunReflections( m_simulator );
        m_simulations++;
        // The room's own Eyring time, for the late tail (open air: 0).
        if ( s.lateTail && m_world )
        {
            float eyring[ 3 ] = { 0.0f, 0.0f, 0.0f };
            if ( !EstimateRoom( *m_world, m_materials, listener.position, eyring ) ) eyring[ 0 ] = eyring[ 1 ] = eyring[ 2 ] = 0.0f;
            for ( int b = 0; b < 3; b++ ) m_eyring[ b ].store( eyring[ b ], std::memory_order_relaxed );
        }
        {
            std::lock_guard<std::mutex> lock( m_paramsMutex );
            for ( int k = 0; k < kSpots; k++ ) m_spotSimulated[ k ] = { m_spots[ k ].active, m_spots[ k ].position };
            m_spotSequence++;
        }
        const double ms = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - t0 ).count();
        m_lastSimMs = ms;
        if ( ms > m_maxSimMs.load() ) m_maxSimMs = ms;
    }

    void Reflections::SetWorld( std::shared_ptr<const geo::World> world, const std::vector<AcousticMaterial>& materials )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        m_pendingWorld = std::move( world );
        m_pendingMaterials = materials;
        m_worldChanged = true;
        m_clear = false;
        m_cv.notify_all();
    }

    void Reflections::ClearWorld()
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        m_pendingWorld.reset();
        m_clear = true;
        m_worldChanged = false;
        m_ready = false;
        m_cv.notify_all();
    }

    void Reflections::SetListener( const ListenerState& listener )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        m_listener = listener;
    }

    void Reflections::SetSettings( const ReflectionSettings& settings )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        m_settings = settings;
        m_enabled = settings.enabled;
        m_level = std::max( 0.0f, settings.level );
        m_farEcho.SetSettings( { settings.farEcho, settings.horizon } );
    }

    void Reflections::SetSoundMapMode( bool on )
    {
        if ( m_soundMapMode.exchange( on ) != on ) m_resetEffect = true;   // no stale tail when the shared reverb comes back
        std::lock_guard<std::mutex> lock( m_mutex );
        m_cv.notify_all();
    }

    void Reflections::Worker()
    {
        bool pathingOn = false;
        for ( ;; )
        {
            std::shared_ptr<const geo::World> world;
            std::vector<AcousticMaterial> materials;
            bool rebuild = false, clear = false;
            ListenerState listener;
            ReflectionSettings settings;
            PathingSettings pathing;
            {
                std::unique_lock<std::mutex> lock( m_mutex );
                double period = 1.0 / std::clamp( double( m_settings.rateHz ), 1.0, 30.0 );
                if ( m_pathing.enabled && m_pathingReady ) period = std::min( period, 1.0 / std::clamp( double( m_pathing.rateHz ), 1.0, 60.0 ) );
                m_cv.wait_for( lock, std::chrono::duration<double>( period ), [ this ] { return m_stop || m_worldChanged || m_clear; } );
                if ( m_stop ) return;
                if ( m_worldChanged )
                {
                    world = m_pendingWorld;
                    materials = m_pendingMaterials;
                    m_worldChanged = false;
                    rebuild = true;
                }
                clear = m_clear;
                m_clear = false;
                listener = m_listener;
                settings = m_settings;
                pathing = m_pathing;
            }
            const bool mapMode = m_soundMapMode.load( std::memory_order_relaxed );
            if ( mapMode ) pathing.enabled = false;
            if ( clear )
            {
                m_farEcho.Clear();
                StopBake();
                DropProbes();
                m_ready = false;
                m_resetEffect = true;
                continue;
            }
            if ( rebuild && world )
            {
                // A new map: the old bake is useless and must stop reading the old scene first.
                StopBake();
                DropProbes();
                m_ready = false;
                std::string error;
                m_world = world;
                m_materials = materials;
                if ( !BuildScene( *world, materials, error ) ) continue;
                m_resetEffect = true;
                pathingOn = false;
            }
            if ( !m_sceneLoaded ) continue;

            // Pathing switched on or off; with it on, keep a tile baked around the listener.
            if ( pathing.enabled != pathingOn )
            {
                pathingOn = pathing.enabled;
                m_failedX = m_failedY = m_failedZ = kNoTile;
                if ( !pathingOn )
                {
                    StopBake();
                    DropProbes();
                }
            }
            if ( pathingOn )
            {
                // A finished bake that failed: remember the tile so it isn't retried in a loop.
                if ( !m_baking && m_bakeThread.joinable() )
                {
                    const BakeStatus st = GetBakeStatus();
                    if ( st.phase == "failed" )
                    {
                        m_bakeThread.join();
                        m_failedX = m_bakingX;
                        m_failedY = m_bakingY;
                        m_failedZ = m_bakingZ;
                    }
                }
                AdoptProbes();
                UpdateTiles( listener, pathing );
            }
            if ( mapMode )
            {
                // Nothing simulates in the scene: moving objects wait (they stay marked as moved).
                m_ready.store( true, std::memory_order_release );   // the far echo runs
            }
            else
            {
                ApplyObjects();
                const auto now = std::chrono::steady_clock::now();
                const double reflPeriod = 1.0 / std::clamp( double( settings.rateHz ), 1.0, 30.0 );
                if ( settings.enabled && std::chrono::duration<double>( now - m_lastReflections ).count() >= reflPeriod * 0.9 )
                {
                    RunOnce( listener, settings );
                    m_lastReflections = now;
                    m_ready.store( true, std::memory_order_release );
                }
            }
            if ( m_farReady && settings.enabled && settings.farEcho > 0.0f && m_world ) m_farEcho.Update( *m_world, m_materials, listener.position, rebuild );
            if ( m_pathingReady ) RunPathing();
        }
    }

    bool Reflections::SimulateNow( std::shared_ptr<const geo::World> world, const std::vector<AcousticMaterial>& materials,
                                   const ListenerState& listener, float reverbTimes[ 3 ], std::string& error )
    {
        if ( m_thread.joinable() )
        {
            error = "the worker is running";
            return false;
        }
        if ( world )
        {
            m_world = world;
            m_materials = materials;
            if ( !BuildScene( *world, materials, error ) ) return false;
        }
        else if ( !m_scene )
        {
            error = "no scene";
            return false;
        }
        ApplyObjects();
        ReflectionSettings s;
        {
            std::lock_guard<std::mutex> lock( m_mutex );
            s = m_settings;
        }
        RunOnce( listener, s );
        if ( m_farReady && m_world ) m_farEcho.Update( *m_world, m_materials, listener.position, true );
        m_ready = true;
        Update();
        reverbTimes[ 0 ] = m_rt0;
        reverbTimes[ 1 ] = m_rt1;
        reverbTimes[ 2 ] = m_rt2;
        return true;
    }

    void Reflections::Update()
    {
        if ( !m_source || !m_ready.load( std::memory_order_acquire ) ) return;
        ReflectionSettings settings;
        {
            std::lock_guard<std::mutex> lock( m_mutex );
            settings = m_settings;
        }
        IPLSimulationOutputs out{};
        iplSourceGetOutputs( m_source, IPL_SIMULATIONFLAGS_REFLECTIONS, &out );
        IPLReflectionEffectParams p = out.reflections;
        p.type = IPL_REFLECTIONEFFECTTYPE_HYBRID;
        p.numChannels = 4;
        // Only the part of the response that is used is convolved (Steam Audio: fewer samples, less
        // CPU): with the late tail, the convolution part (and its overlap into the tail); else all.
        const float duration = std::clamp( settings.duration, 0.1f, kMaxDuration );
        const float convolved = settings.lateTail ? std::min( duration, std::clamp( settings.transition, 0.1f, duration ) * 1.25f ) : duration;
        p.irSize = std::min( m_irSize, int( convolved * float( m_sampleRate ) ) + m_frameSize );
        p.tanDevice = nullptr;
        m_rt0 = p.reverbTimes[ 0 ];
        m_rt1 = p.reverbTimes[ 1 ];
        m_rt2 = p.reverbTimes[ 2 ];
        {
            // The late tail (round 11): rings at Steam's reverb time x the shortfall its 64 bounces
            // leave (from the room's Eyring time), fed by the convolution so that, past the end of
            // the convolution, it carries on at the level the response had there. For a response
            // decaying at tau_c and a tail at tau_f fed over the first D seconds, the tail meets the
            // response at D when feed^2 = K tau_f k / (e^(k D) - 1), k = 1/tau_c - 1/tau_f.
            const float steam[ 3 ] = { p.reverbTimes[ 0 ], p.reverbTimes[ 1 ], p.reverbTimes[ 2 ] };
            float eyring[ 3 ];
            for ( int b = 0; b < 3; b++ ) eyring[ b ] = m_eyring[ b ].load( std::memory_order_relaxed );
            float late[ 3 ];
            LateTimes( steam, eyring, eyring[ 1 ] > 0.0f, late );
            const bool on = settings.lateTail && steam[ 1 ] > 0.05f;
            float feed = 0.0f;
            if ( on )
            {
                const double tauC = double( steam[ 1 ] ) / 13.8155, tauF = double( late[ 1 ] ) / 13.8155;
                const double D = double( std::clamp( settings.transition, 0.1f, duration ) );
                const double k = 1.0 / tauC - 1.0 / tauF;   // (below 0: a big hall's air, which the response leaves out)
                feed = float( std::sqrt( kLateCalibration * tauF * ( std::fabs( k * D ) < 1e-3 ? 1.0 / D : k / std::expm1( k * D ) ) ) );
            }
            // Steam's own parametric tail (10-15 dB too quiet, P6b) gives way to it.
            if ( on ) p.eq[ 0 ] = p.eq[ 1 ] = p.eq[ 2 ] = 1e-4f;
            for ( int b = 0; b < 3; b++ ) m_lateT60[ b ].store( late[ b ], std::memory_order_relaxed );
            m_lateFeed.store( feed, std::memory_order_relaxed );
            m_lateOn.store( on, std::memory_order_release );
        }
        Spot simulated[ kSpots ];
        uint64_t sequence = 0;
        {
            std::lock_guard<std::mutex> lock( m_paramsMutex );
            for ( int k = 0; k < kSpots; k++ ) simulated[ k ] = m_spotSimulated[ k ];
            sequence = m_spotSequence;
        }
        IPLReflectionEffectParams spot[ kSpots ] = {};
        for ( int k = 0; k < kSpots; k++ )
        {
            if ( !simulated[ k ].active ) continue;
            IPLSimulationOutputs so{};
            iplSourceGetOutputs( m_spotSource[ k ], IPL_SIMULATIONFLAGS_REFLECTIONS, &so );
            spot[ k ] = so.reflections;
            spot[ k ].type = IPL_REFLECTIONEFFECTTYPE_HYBRID;
            spot[ k ].numChannels = 4;
            spot[ k ].irSize = m_irSize;
            spot[ k ].tanDevice = nullptr;
        }
        std::lock_guard<std::mutex> lock( m_paramsMutex );
        m_params = p;
        m_hasParams = p.ir != nullptr;
        // A simulation that finished while collecting may be for other spots: next frame.
        if ( sequence != m_spotSequence ) return;
        for ( int k = 0; k < kSpots; k++ )
        {
            m_spotParams[ k ] = simulated[ k ].active ? spot[ k ] : IPLReflectionEffectParams{};
            m_spotPublished[ k ] = simulated[ k ];
        }
    }

    void Reflections::Process( const float* send, const float* const* spotSends, const float* farSend, float* left, float* right, const ListenerState& listener )
    {
        if ( m_resetEffect.exchange( false ) )
        {
            iplReflectionEffectReset( m_effect );
            iplAmbisonicsDecodeEffectReset( m_decode );
            for ( int k = 0; k < kSpots; k++ )
            {
                iplReflectionEffectReset( m_spotEffect[ k ] );
                m_spotAudio[ k ].active = false;
                m_spotTail[ k ] = 0;
            }
            m_late.Reset();
        }
        if ( m_resetFar.exchange( false ) ) m_farEcho.ResetAudio();
        if ( !Active() ) return;

        // The shared reverb (BeginBlock() took over the latest results), unless the sound map's room
        // reverbs replace it; the far echo either way.
        const bool shared = m_effect && m_audioHasParams && !m_soundMapMode.load( std::memory_order_relaxed );
        if ( !shared )
        {
            if ( !m_farReady || !farSend ) return;
            for ( int c = 0; c < 2; c++ ) std::fill( m_out.data[ c ], m_out.data[ c ] + m_frameSize, 0.0f );
        }
        else
        {
            std::copy( send, send + m_frameSize, m_in.data[ 0 ] );
            if ( m_probeRequest.exchange( false ) )
            {
                m_probeActive = true;
                m_probeSample = 0;
                for ( double& e : m_probeEnergy ) e = 0.0;
                m_in.data[ 0 ][ 0 ] += 1.0f;
            }
            IPLReflectionEffectParams p = m_audioParams;
            iplReflectionEffectApply( m_effect, &p, &m_in, &m_ambi, nullptr );

            // Reverb spots, summed in Ambisonics with the shared reverb and decoded with it.
            for ( int k = 0; k < kSpots; k++ )
            {
                if ( !m_spotAudio[ k ].active && m_spotTail[ k ] <= 0 ) continue;
                if ( !m_spotAudioParams[ k ].ir ) continue;
                if ( spotSends && spotSends[ k ] ) std::copy( spotSends[ k ], spotSends[ k ] + m_frameSize, m_spotIn[ k ].data[ 0 ] );
                else std::fill( m_spotIn[ k ].data[ 0 ], m_spotIn[ k ].data[ 0 ] + m_frameSize, 0.0f );
                IPLReflectionEffectParams sp = m_spotAudioParams[ k ];
                iplReflectionEffectApply( m_spotEffect[ k ], &sp, &m_spotIn[ k ], &m_spotAmbi[ k ], nullptr );
                for ( int c = 0; c < 4; c++ )
                    for ( int i = 0; i < m_frameSize; i++ ) m_ambi.data[ c ][ i ] += m_spotAmbi[ k ].data[ c ][ i ];
                if ( !m_spotAudio[ k ].active )
                {
                    m_spotTail[ k ] -= m_frameSize;
                    if ( m_spotTail[ k ] <= 0 ) iplReflectionEffectReset( m_spotEffect[ k ] );
                }
            }

            IPLAmbisonicsDecodeEffectParams d{};
            d.order = 1;
            d.hrtf = m_hrtf;
            d.orientation = Space( listener );
            d.binaural = IPL_TRUE;
            iplAmbisonicsDecodeEffectApply( m_decode, &d, &m_ambi, &m_out );

            // The late tail (round 11): the convolution's omni channel into PBS's FDN, which rings on
            // at the room's reverb time after the (short) convolution ends. All round you.
            if ( m_lateOn.load( std::memory_order_acquire ) && int( m_lateIn.size() ) >= m_frameSize )
            {
                float t60[ 3 ];
                bool retune = false;
                for ( int b = 0; b < 3; b++ )
                {
                    t60[ b ] = m_lateT60[ b ].load( std::memory_order_relaxed );
                    if ( std::fabs( t60[ b ] - m_lateApplied[ b ] ) > 0.03f * m_lateApplied[ b ] ) retune = true;
                }
                if ( retune )
                {
                    m_late.Retune( t60 );
                    for ( int b = 0; b < 3; b++ ) m_lateApplied[ b ] = t60[ b ];
                }
                const float feed = m_lateFeed.load( std::memory_order_relaxed );
                const float step = ( feed - m_lateFeedApplied ) / float( m_frameSize );
                for ( int i = 0; i < m_frameSize; i++ ) m_lateIn[ size_t( i ) ] = m_ambi.data[ 0 ][ i ] * ( m_lateFeedApplied + step * float( i + 1 ) );
                m_lateFeedApplied = feed;
                m_late.Process( m_lateIn.data(), m_out.data[ 0 ], m_out.data[ 1 ], m_frameSize, true );
            }
        }
        // Far echo, with the reverb (and its level).
        if ( m_farReady && farSend ) m_farEcho.Process( farSend, listener, m_out.data[ 0 ], m_out.data[ 1 ] );

        if ( m_probeActive )
        {
            static constexpr double kEdges[ 7 ] = { 0.0, 0.05, 0.2, 0.5, 1.0, 2.0, 3.0 };
            for ( int i = 0; i < m_frameSize; i++ )
            {
                const double t = double( m_probeSample + i ) / m_sampleRate;
                const double e = double( m_out.data[ 0 ][ i ] ) * m_out.data[ 0 ][ i ] + double( m_out.data[ 1 ][ i ] ) * m_out.data[ 1 ][ i ];
                for ( int w = 0; w < 6; w++ )
                    if ( t >= kEdges[ w ] && t < kEdges[ w + 1 ] ) m_probeEnergy[ w ] += e;
            }
            m_probeSample += m_frameSize;
            if ( m_probeSample >= int64_t( 3 * m_sampleRate ) )
            {
                for ( int w = 0; w < 6; w++ ) m_probeDb[ w ] = float( 10.0 * std::log10( std::max( 1e-12, m_probeEnergy[ w ] ) ) );
                m_probeActive = false;
                m_probeDone.store( true, std::memory_order_release );
            }
        }

        const float target = m_level.load( std::memory_order_relaxed );
        const float start = m_appliedLevel < 0.0f ? target : m_appliedLevel;
        const float step = ( target - start ) / float( m_frameSize );
        for ( int i = 0; i < m_frameSize; i++ )
        {
            const float g = start + step * float( i + 1 );
            left[ i ] += m_out.data[ 0 ][ i ] * g;
            right[ i ] += m_out.data[ 1 ][ i ] * g;
        }
        m_appliedLevel = target;
    }

    bool Reflections::EstimateRoom( const geo::World& world, const std::vector<AcousticMaterial>& materials, Vec3 at, float eyring[ 3 ] )
    {
        constexpr int kRays = 96, kBounces = 16;
        constexpr float kReach = 16384.0f;   // units (~420 m)
        uint32_t seed = 0x9E3779B9u;
        auto random = [ &seed ]() { seed = seed * 1664525u + 1013904223u; return float( seed >> 8 ) / float( 1 << 24 ); };
        double segments = 0.0, absorbed[ 3 ] = { 0.0, 0.0, 0.0 };
        int hits = 0, escapes = 0, segmentCount = 0;
        for ( int r = 0; r < kRays; r++ )
        {
            // Evenly over the sphere (Fibonacci), then diffuse (Lambert) reflections.
            const float z = 1.0f - 2.0f * ( float( r ) + 0.5f ) / float( kRays );
            const float ring = std::sqrt( std::max( 0.0f, 1.0f - z * z ) ), phi = 2.3999632f * float( r );
            Vec3 dir{ ring * std::cos( phi ), ring * std::sin( phi ), z };
            Vec3 p = at;
            for ( int b = 0; b < kBounces; b++ )
            {
                int solid = -1;
                const float t = world.FirstHit( p, p + dir * kReach, &solid );
                if ( t >= 1.0f ) { escapes++; break; }
                const Vec3 hit = p + dir * ( t * kReach );
                float alpha[ 3 ] = { 0.4f, 0.4f, 0.4f };   // terrain: earth and rock (as the far echo)
                Vec3 normal = dir * -1.0f;
                if ( solid >= 0 )
                {
                    const geo::ConvexSolid& s = world.solids[ size_t( solid ) ];
                    const int surface = s.surface;
                    const int material = surface >= 0 && size_t( surface ) < world.surfaceMaterial.size() ? world.surfaceMaterial[ size_t( surface ) ] : -1;
                    if ( material >= 0 && size_t( material ) < materials.size() )
                    {
                        const AcousticMaterial& m = materials[ size_t( material ) ];
                        if ( m.name == "sky" || m.absorption[ 1 ] >= 0.99f ) { escapes++; break; }
                        for ( int k = 0; k < 3; k++ ) alpha[ k ] = std::clamp( m.absorption[ k ], 0.0f, 0.99f );
                    }
                    else for ( int k = 0; k < 3; k++ ) alpha[ k ] = 0.1f;
                    // The face it hit: the plane the point lies on.
                    float best = 1e30f;
                    for ( const auto& plane : s.planes )
                    {
                        const float d = std::fabs( Dot( plane.normal, hit ) - plane.dist );
                        if ( d < best ) { best = d; normal = plane.normal; }
                    }
                }
                if ( Dot( normal, dir ) > 0.0f ) normal = normal * -1.0f;
                segments += double( t * kReach );
                segmentCount++;
                hits++;
                for ( int k = 0; k < 3; k++ ) absorbed[ k ] += alpha[ k ];
                // Lambert: cosine-weighted about the face.
                const Vec3 helper = std::fabs( normal.x ) < 0.9f ? Vec3{ 1, 0, 0 } : Vec3{ 0, 1, 0 };
                Vec3 tangent{ normal.y * helper.z - normal.z * helper.y, normal.z * helper.x - normal.x * helper.z, normal.x * helper.y - normal.y * helper.x };
                tangent = tangent * ( 1.0f / std::max( 1e-6f, std::sqrt( Dot( tangent, tangent ) ) ) );
                const Vec3 bitangent{ normal.y * tangent.z - normal.z * tangent.y, normal.z * tangent.x - normal.x * tangent.z, normal.x * tangent.y - normal.y * tangent.x };
                const float u1 = random(), u2 = random();
                const float rr = std::sqrt( u1 ), th = 6.2831853f * u2;
                dir = tangent * ( rr * std::cos( th ) ) + bitangent * ( rr * std::sin( th ) ) + normal * std::sqrt( std::max( 0.0f, 1.0f - u1 ) );
                p = hit + normal * 0.5f;
            }
        }
        const int events = hits + escapes;
        if ( segmentCount < kRays || events <= 0 || escapes * 2 > events ) return false;   // the open: no room to ring
        const float mfp = float( segments / double( segmentCount ) ) * kMetresPerUnit;
        for ( int k = 0; k < 3; k++ )
        {
            // A ray escaping (an opening, the sky) is absorbed for good.
            const double alpha = std::min( 0.99, ( absorbed[ k ] + double( escapes ) ) / double( events ) );
            // Eyring, per unit area: T = 0.161 V / (-S ln(1 - a) + 4 m V) = 0.04025 mfp / (-ln(1 - a) + m mfp).
            eyring[ k ] = float( 0.04025 * double( mfp ) / ( -std::log( 1.0 - alpha ) + double( kAirEnergyPerMetre[ k ] ) * double( mfp ) ) );
        }
        return true;
    }

    void Reflections::LateTimes( const float steam[ 3 ], const float eyring[ 3 ], bool measured, float out[ 3 ] )
    {
        for ( int b = 0; b < 3; b++ )
        {
            const float s = std::max( 0.05f, steam[ b ] );
            // Steam's rays lose nothing to the air (measured: a 40 x 30 x 12 m hall 7.1 s in every band,
            // where its treble lasts 1.0 s), so the two are compared without it and it is added after.
            const float air = kAirEnergyPerMetre[ b ] * kSpeedOfSound / 13.8155f;   // 1/s
            const float dry = measured && eyring[ b ] > 0.0f ? s * std::clamp( 1.0f / std::max( 0.01f, 1.0f / eyring[ b ] - air ) / s, 1.0f, 1.7f ) : s;
            out[ b ] = 1.0f / ( 1.0f / dry + air );
        }
    }

    void Reflections::RequestImpulse()
    {
        m_probeDone = false;
        m_probeRequest = true;
    }

    bool Reflections::ImpulseResult( float windowsDb[ 6 ] ) const
    {
        if ( !m_probeDone.load( std::memory_order_acquire ) ) return false;
        for ( int w = 0; w < 6; w++ ) windowsDb[ w ] = m_probeDb[ w ].load();
        return true;
    }

    ReflectionStats Reflections::Stats() const
    {
        ReflectionStats s;
        s.spots = m_spotCount.load();
        s.sceneLoaded = m_sceneLoaded.load();
        s.embree = m_sceneType == IPL_SCENETYPE_EMBREE;
        s.simulations = m_simulations.load();
        s.lastSimMs = m_lastSimMs.load();
        s.maxSimMs = m_maxSimMs.load();
        s.lastBuildMs = m_lastBuildMs.load();
        s.reverbTimes[ 0 ] = m_rt0.load();
        s.reverbTimes[ 1 ] = m_rt1.load();
        s.reverbTimes[ 2 ] = m_rt2.load();
        for ( int b = 0; b < 3; b++ )
        {
            s.roomTimes[ b ] = m_eyring[ b ].load( std::memory_order_relaxed );
            s.lateTimes[ b ] = m_lateOn.load( std::memory_order_relaxed ) ? m_lateT60[ b ].load( std::memory_order_relaxed ) : 0.0f;
        }
        const std::vector<FarTap> taps = m_farEcho.Taps();
        s.farTaps = int( taps.size() );
        double energy = 0.0;
        for ( const FarTap& t : taps ) energy += double( t.gain ) * t.gain;
        s.farFirst = taps.empty() ? 0.0f : taps.front().delay;
        s.farDb = float( 10.0 * std::log10( std::max( 1e-12, energy ) ) );
        return s;
    }
}
