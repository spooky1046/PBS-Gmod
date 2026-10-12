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
        sim.maxNumSources = 2 + m_slots;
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
             iplAudioBufferAllocate( m_context, 1, frameSize, &m_in ) != IPL_STATUS_SUCCESS ||
             iplAudioBufferAllocate( m_context, 4, frameSize, &m_ambi ) != IPL_STATUS_SUCCESS ||
             iplAudioBufferAllocate( m_context, 2, frameSize, &m_out ) != IPL_STATUS_SUCCESS )
        {
            error = "could not create the reverb effects";
            Shutdown();
            return false;
        }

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

        if ( m_in.data ) iplAudioBufferFree( m_context, &m_in );
        if ( m_ambi.data ) iplAudioBufferFree( m_context, &m_ambi );
        if ( m_out.data ) iplAudioBufferFree( m_context, &m_out );
        m_in = m_ambi = m_out = IPLAudioBuffer{};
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
        if ( !m_scene || m_baking ) return;   // the bake is reading the scene: no commits (A16 gate)
        bool changed = false;
        std::lock_guard<std::mutex> lock( m_mutex );
        for ( auto it = m_objects.begin(); it != m_objects.end(); )
        {
            Object& o = it->second;
            if ( o.removed )
            {
                if ( o.mesh ) changed = true;
                ReleaseObjectMesh( m_scene, o.mesh );
                o.removed = false;
                if ( o.model == -2 ) { it = m_objects.erase( it ); continue; }
                o.moved = true;
            }
            if ( !o.moved && o.mesh ) { ++it; continue; }

            // The object's triangles in its own space, then placed where its entity is.
            geo::TriangleMesh local;
            if ( o.model > 0 && m_world && o.model < int( m_world->models.size() ) ) local = m_world->models[ size_t( o.model ) ].mesh;
            else
                for ( const auto& hull : o.hulls )
                    for ( size_t v = 0; v + 2 < hull.size(); v += 3 ) local.AddPolygon( { hull[ v ], hull[ v + 1 ], hull[ v + 2 ] }, -1 );

            ReleaseObjectMesh( m_scene, o.mesh );
            o.moved = false;
            changed = true;
            if ( local.triangles.empty() ) { ++it; continue; }

            std::vector<IPLVector3> vertices( local.vertices.size() );
            for ( size_t i = 0; i < vertices.size(); i++ ) vertices[ i ] = ToSteamAudioPoint( o.transform.Apply( local.vertices[ i ] ) );
            std::vector<IPLTriangle> triangles( local.triangles.size() );
            std::vector<IPLint32> indices( local.triangles.size() );
            std::vector<IPLMaterial> table;
            for ( const AcousticMaterial& m : m_materials ) table.push_back( ToIpl( m ) );
            if ( table.empty() ) table.push_back( ToIpl( AcousticMaterial{} ) );
            for ( size_t i = 0; i < triangles.size(); i++ )
            {
                for ( int k = 0; k < 3; k++ ) triangles[ i ].indices[ k ] = local.triangles[ i ][ size_t( k ) ];
                const int s = local.surfaces[ i ];
                int m = o.material;
                if ( s >= 0 && m_world && s < int( m_world->surfaceMaterial.size() ) ) m = m_world->surfaceMaterial[ size_t( s ) ];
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
            if ( iplStaticMeshCreate( m_scene, &settings, &o.mesh ) == IPL_STATUS_SUCCESS ) iplStaticMeshAdd( o.mesh, m_scene );
            else o.mesh = nullptr;
            ++it;
        }
        if ( changed ) iplSceneCommit( m_scene );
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

        iplSimulatorRunReflections( m_simulator );
        m_simulations++;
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
            if ( clear )
            {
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
            ApplyObjects();

            const auto now = std::chrono::steady_clock::now();
            const double reflPeriod = 1.0 / std::clamp( double( settings.rateHz ), 1.0, 30.0 );
            if ( settings.enabled && std::chrono::duration<double>( now - m_lastReflections ).count() >= reflPeriod * 0.9 )
            {
                RunOnce( listener, settings );
                m_lastReflections = now;
                m_ready.store( true, std::memory_order_release );
            }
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
        IPLSimulationOutputs out{};
        iplSourceGetOutputs( m_source, IPL_SIMULATIONFLAGS_REFLECTIONS, &out );
        IPLReflectionEffectParams p = out.reflections;
        p.type = IPL_REFLECTIONEFFECTTYPE_HYBRID;
        p.numChannels = 4;
        p.irSize = m_irSize;
        p.tanDevice = nullptr;
        m_rt0 = p.reverbTimes[ 0 ];
        m_rt1 = p.reverbTimes[ 1 ];
        m_rt2 = p.reverbTimes[ 2 ];
        std::lock_guard<std::mutex> lock( m_paramsMutex );
        m_params = p;
        m_hasParams = p.ir != nullptr;
    }

    void Reflections::Process( const float* send, float* left, float* right, const ListenerState& listener )
    {
        if ( m_resetEffect.exchange( false ) )
        {
            iplReflectionEffectReset( m_effect );
            iplAmbisonicsDecodeEffectReset( m_decode );
        }
        if ( !Active() || !m_effect ) return;

        // Never wait on the game thread: if it's writing right now, use the last copy.
        if ( m_paramsMutex.try_lock() )
        {
            m_audioParams = m_params;
            m_audioHasParams = m_hasParams;
            m_paramsMutex.unlock();
        }
        if ( !m_audioHasParams ) return;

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

        IPLAmbisonicsDecodeEffectParams d{};
        d.order = 1;
        d.hrtf = m_hrtf;
        d.orientation = Space( listener );
        d.binaural = IPL_TRUE;
        iplAmbisonicsDecodeEffectApply( m_decode, &d, &m_ambi, &m_out );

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
        s.sceneLoaded = m_sceneLoaded.load();
        s.embree = m_sceneType == IPL_SCENETYPE_EMBREE;
        s.simulations = m_simulations.load();
        s.lastSimMs = m_lastSimMs.load();
        s.maxSimMs = m_maxSimMs.load();
        s.lastBuildMs = m_lastBuildMs.load();
        s.reverbTimes[ 0 ] = m_rt0.load();
        s.reverbTimes[ 1 ] = m_rt1.load();
        s.reverbTimes[ 2 ] = m_rt2.load();
        return s;
    }
}
