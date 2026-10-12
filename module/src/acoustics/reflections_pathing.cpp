// Pathing part of Reflections (see reflections.h): probe generation, the bake on its own
// thread with the cache, and per-sound pathing on the simulation worker.

#include "reflections.h"

#include "../cache/cache_file.h"
#include "../engine/coords.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace pbs
{
    namespace
    {
        IPLCoordinateSpace3 PointSpace( Vec3 p )
        {
            IPLCoordinateSpace3 s{};
            s.origin = ToSteamAudioPoint( p );
            s.ahead = { 0, 0, -1 };
            s.up = { 0, 1, 0 };
            s.right = { 1, 0, 0 };
            return s;
        }

        // Path loudness follows PBS's own distance model (fitted to vanilla), by path length.
        float IPLCALL PathDistance( IPLfloat32 distance, void* userData )
        {
            const auto* d = static_cast<const PathCallbackData*>( userData );
            if ( !d || !d->distance ) return 1.0f;
            return DistanceGain( distance, d->level, *d->distance );
        }

        void IPLCALL BakeProgress( IPLfloat32 progress, void* userData )
        {
            static_cast<std::atomic<float>*>( userData )->store( progress );
        }

        uint32_t SettingsVersion( const PathingSettings& s )
        {
            const float values[] = { s.spacing, s.height, s.visRange, s.pathRange, 1.0f /* bake parameters below, v1 */ };
            return uint32_t( cache::Hash( reinterpret_cast<const uint8_t*>( values ), sizeof( values ) ) );
        }

        uint64_t WorldChecksum( const geo::World& w )
        {
            uint64_t h = cache::Hash( reinterpret_cast<const uint8_t*>( w.mesh.vertices.data() ), w.mesh.vertices.size() * sizeof( Vec3 ) );
            return cache::Hash( reinterpret_cast<const uint8_t*>( w.mesh.triangles.data() ), w.mesh.triangles.size() * sizeof( w.mesh.triangles[ 0 ] ), h );
        }
    }

    void Reflections::SetPathingSettings( const PathingSettings& settings )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        m_pathing = settings;
        m_cv.notify_all();
    }

    void Reflections::SetCache( const std::wstring& path, uint64_t mapChecksum )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        m_cachePath = path;
        m_mapChecksum = mapChecksum;
    }

    void Reflections::SetDistanceSettings( const DistanceSettings& settings )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        m_distance = settings;
    }

    void Reflections::SetPathSource( uint32_t slot, uint16_t generation, Vec3 position, int level )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        if ( slot >= m_pathInputs.size() ) return;
        PathInput& in = m_pathInputs[ slot ];
        if ( in.generation != generation ) m_pathSlots[ slot ].valid = false;
        in.active = true;
        in.generation = generation;
        in.position = position;
        in.level = level;
    }

    void Reflections::ClearPathSource( uint32_t slot )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        if ( slot < m_pathInputs.size() ) m_pathInputs[ slot ].active = false;
    }

    bool Reflections::PathResultFor( uint32_t slot, uint16_t generation, PathResult& out ) const
    {
        if ( int( slot ) >= m_slots || !m_pathingReady.load( std::memory_order_relaxed ) ) return false;
        const PathSlot& s = m_pathSlots[ slot ];
        if ( !s.valid.load( std::memory_order_acquire ) || s.generation.load( std::memory_order_relaxed ) != generation ) return false;
        for ( int k = 0; k < 3; k++ ) out.eq[ k ] = s.eq[ k ].load( std::memory_order_relaxed );
        for ( int k = 0; k < 4; k++ ) out.sh[ k ] = s.sh[ k ].load( std::memory_order_relaxed );
        return true;
    }

    BakeStatus Reflections::GetBakeStatus() const
    {
        std::lock_guard<std::mutex> lock( m_bakeMutex );
        return m_bakeStatus;
    }

    void Reflections::CancelBake()
    {
        if ( m_baking ) iplPathBakerCancelBake( m_context );
        m_bakeCancel = true;
    }

    void Reflections::StopBake()
    {
        if ( m_bakeThread.joinable() )
        {
            m_bakeCancel = true;
            iplPathBakerCancelBake( m_context );
            m_bakeThread.join();
        }
        m_bakeCancel = false;
        m_baking = false;
        m_bakingX = m_bakingY = m_bakingZ = kNoTile;
        std::lock_guard<std::mutex> lock( m_bakeMutex );
        if ( m_bakedProbes ) iplProbeBatchRelease( &m_bakedProbes );
        m_bakedProbes = nullptr;
    }

    void Reflections::DropProbes()
    {
        m_pathingReady = false;
        for ( size_t i = 0; i < m_pathSources.size(); i++ )
        {
            if ( m_pathAdded[ i ] ) iplSourceRemove( m_pathSources[ i ], m_simulator );
            m_pathAdded[ i ] = 0;
            if ( m_pathSlots ) m_pathSlots[ i ].valid = false;
        }
        if ( m_probes )
        {
            iplSimulatorRemoveProbeBatch( m_simulator, m_probes );
            iplProbeBatchRelease( &m_probes );
            m_probes = nullptr;
        }
        m_tileX = m_tileY = m_tileZ = kNoTile;
        if ( m_simulator ) iplSimulatorCommit( m_simulator );
    }

    bool Reflections::TileFor( const ListenerState& listener, const PathingSettings& settings, int& x, int& y, int& z ) const
    {
        // Tiles sit on a grid of half a tile, so the listener is always at least a quarter
        // tile from the edge of the tile it's in (horizontally and vertically).
        const float step = 0.5f * std::max( 20.0f, settings.tileSize ) / kMetresPerUnit;
        const float stepZ = 0.5f * std::max( 10.0f, settings.tileHeight ) / kMetresPerUnit;
        x = int( std::floor( listener.position.x / step + 0.5f ) );
        y = int( std::floor( listener.position.y / step + 0.5f ) );
        z = int( std::floor( listener.position.z / stepZ + 0.5f ) );
        return true;
    }

    void Reflections::StartBake( int tileX, int tileY, int tileZ )
    {
        StopBake();
        PathingSettings settings;
        std::wstring cachePath;
        uint64_t checksum = 0;
        {
            std::lock_guard<std::mutex> lock( m_mutex );
            settings = m_pathing;
            cachePath = m_cachePath;
            checksum = m_mapChecksum;
        }
        if ( !settings.enabled || !m_scene || !m_world || m_slots == 0 ) return;
        const float step = 0.5f * std::max( 20.0f, settings.tileSize ) / kMetresPerUnit;
        const float stepZ = 0.5f * std::max( 10.0f, settings.tileHeight ) / kMetresPerUnit;
        const Vec3 centre{ float( tileX ) * step, float( tileY ) * step, float( tileZ ) * stepZ };
        const Vec3 boxMins{ centre.x - step, centre.y - step, std::max( m_world->mins.z, centre.z - stepZ ) };
        const Vec3 boxMaxs{ centre.x + step, centre.y + step, std::min( m_world->maxs.z, centre.z + stepZ ) };
        if ( !cachePath.empty() ) cachePath += L"_" + std::to_wstring( tileX ) + L"_" + std::to_wstring( tileY ) + L"_" + std::to_wstring( tileZ ) + L".dat";
        {
            std::lock_guard<std::mutex> lock( m_bakeMutex );
            m_bakeStatus = BakeStatus{};
            m_bakeStatus.phase = "loading";
            m_bakeStatus.tileX = tileX;
            m_bakeStatus.tileY = tileY;
            m_bakeStatus.tileZ = tileZ;
        }
        m_bakingX = tileX;
        m_bakingY = tileY;
        m_bakingZ = tileZ;
        m_baking = true;
        IPLScene scene = iplSceneRetain( m_scene );
        // m_world stays this world until StopBake has joined the bake (the worker stops the
        // bake before it changes worlds).
        const geo::World* world = m_world.get();
        m_bakeThread = std::thread( [ this, scene, settings, cachePath, checksum, world, boxMins, boxMaxs ]()
        {
            BakeJob( scene, settings, cachePath, checksum, world, boxMins, boxMaxs );
        } );
    }

    void Reflections::UpdateTiles( const ListenerState& listener, const PathingSettings& settings )
    {
        int x, y, z;
        if ( !TileFor( listener, settings, x, y, z ) ) return;
        if ( x == m_tileX && y == m_tileY && z == m_tileZ ) return;          // already have it
        if ( m_baking || m_bakeThread.joinable() ) return;                    // one bake at a time; the next pass checks again
        if ( x == m_failedX && y == m_failedY && z == m_failedZ ) return;    // it failed: don't loop
        StartBake( x, y, z );
    }

    void Reflections::BakeJob( IPLScene scene, PathingSettings settings, std::wstring cachePath, uint64_t checksum, geo::World const* world, Vec3 boxMins, Vec3 boxMaxs )
    {
        const auto t0 = std::chrono::steady_clock::now();
        auto setPhase = [ & ]( const char* phase, const std::string& error = "" )
        {
            std::lock_guard<std::mutex> lock( m_bakeMutex );
            m_bakeStatus.phase = phase;
            if ( !error.empty() ) m_bakeStatus.error = error;
            m_bakeStatus.seconds = std::chrono::duration<double>( std::chrono::steady_clock::now() - t0 ).count();
        };
        std::atomic<float> progress{ 0.0f };
        auto finish = [ & ]( IPLProbeBatch batch, int probes, bool fromCache )
        {
            std::lock_guard<std::mutex> lock( m_bakeMutex );
            if ( m_bakedProbes ) iplProbeBatchRelease( &m_bakedProbes );
            m_bakedProbes = batch;
            m_bakeStatus.phase = "ready";
            m_bakeStatus.probes = probes;
            m_bakeStatus.fromCache = fromCache;
            m_bakeStatus.progress = 1.0f;
            m_bakeStatus.seconds = std::chrono::duration<double>( std::chrono::steady_clock::now() - t0 ).count();
        };

        cache::Key key;
        key.kind = "pathing";
        key.mapChecksum = checksum ? checksum : WorldChecksum( *world );
        key.settingsVersion = SettingsVersion( settings ) ^ uint32_t( cache::Hash( reinterpret_cast<const uint8_t*>( &boxMins ), sizeof( Vec3 ) ) );
        key.steamAudioVersion = STEAMAUDIO_VERSION;

        // 1. The cache.
        if ( !cachePath.empty() )
        {
            std::vector<uint8_t> payload;
            std::string why;
            if ( cache::Read( cachePath, key, payload, why ) )
            {
                IPLSerializedObjectSettings so{ payload.data(), payload.size() };
                IPLSerializedObject object = nullptr;
                IPLProbeBatch batch = nullptr;
                if ( iplSerializedObjectCreate( m_context, &so, &object ) == IPL_STATUS_SUCCESS &&
                     iplProbeBatchLoad( m_context, object, &batch ) == IPL_STATUS_SUCCESS )
                {
                    iplProbeBatchCommit( batch );
                    iplSerializedObjectRelease( &object );
                    const int n = iplProbeBatchGetNumProbes( batch );
                    finish( batch, n, true );
                    m_baking = false;
                    iplSceneRelease( &scene );
                    return;
                }
                if ( object ) iplSerializedObjectRelease( &object );
                why = "Steam Audio couldn't load it";
            }
            std::lock_guard<std::mutex> lock( m_bakeMutex );
            m_bakeStatus.cacheNote = why;
        }

        // 2. Probes at head height over every floor, inside the map's bounds.
        setPhase( "probes" );
        IPLProbeArray array = nullptr;
        IPLProbeBatch batch = nullptr;
        if ( iplProbeArrayCreate( m_context, &array ) != IPL_STATUS_SUCCESS || iplProbeBatchCreate( m_context, &batch ) != IPL_STATUS_SUCCESS )
        {
            if ( array ) iplProbeArrayRelease( &array );
            setPhase( "failed", "couldn't create probes" );
            m_baking = false;
            iplSceneRelease( &scene );
            return;
        }
        const IPLVector3 a = ToSteamAudioPoint( boxMins ), b = ToSteamAudioPoint( boxMaxs );
        const IPLVector3 lo{ std::min( a.x, b.x ), std::min( a.y, b.y ), std::min( a.z, b.z ) };
        const IPLVector3 hi{ std::max( a.x, b.x ), std::max( a.y, b.y ), std::max( a.z, b.z ) };
        IPLProbeGenerationParams gen{};
        gen.type = IPL_PROBEGENERATIONTYPE_UNIFORMFLOOR;
        gen.spacing = settings.spacing;
        gen.height = settings.height;
        // Unit cube -> the map's box. phonon.h describes the cube as (0,0,0)-(1,1,1), but Steam
        // Audio centres it on the origin: placed by its corner, only the quarter of the floor
        // beyond the centre got probes (pathing test, 2026-10-12). So: scale, then the centre.
        gen.transform.elements[ 0 ][ 0 ] = hi.x - lo.x;
        gen.transform.elements[ 1 ][ 1 ] = hi.y - lo.y;
        gen.transform.elements[ 2 ][ 2 ] = hi.z - lo.z;
        gen.transform.elements[ 0 ][ 3 ] = 0.5f * ( lo.x + hi.x );   // translation in the last column
        gen.transform.elements[ 1 ][ 3 ] = 0.5f * ( lo.y + hi.y );
        gen.transform.elements[ 2 ][ 3 ] = 0.5f * ( lo.z + hi.z );
        gen.transform.elements[ 3 ][ 3 ] = 1.0f;
        iplProbeArrayGenerateProbes( array, scene, &gen );
        const int probes = iplProbeArrayGetNumProbes( array );
        {
            Vec3 pmin{ 1e30f, 1e30f, 1e30f }, pmax{ -1e30f, -1e30f, -1e30f };
            for ( int i = 0; i < probes; i++ )
            {
                const IPLVector3 c = iplProbeArrayGetProbe( array, i ).center;
                const Vec3 p{ -c.z / kMetresPerUnit, -c.x / kMetresPerUnit, c.y / kMetresPerUnit };
                pmin = { std::min( pmin.x, p.x ), std::min( pmin.y, p.y ), std::min( pmin.z, p.z ) };
                pmax = { std::max( pmax.x, p.x ), std::max( pmax.y, p.y ), std::max( pmax.z, p.z ) };
            }
            std::lock_guard<std::mutex> lock( m_bakeMutex );
            m_bakeStatus.probeMins = pmin;
            m_bakeStatus.probeMaxs = pmax;
        }
        iplProbeBatchAddProbeArray( batch, array );
        iplProbeBatchCommit( batch );
        iplProbeArrayRelease( &array );
        {
            std::lock_guard<std::mutex> lock( m_bakeMutex );
            m_bakeStatus.probes = probes;
        }
        if ( probes == 0 || probes > settings.maxProbes || m_bakeCancel )
        {
            iplProbeBatchRelease( &batch );
            setPhase( m_bakeCancel ? "cancelled" : "failed", m_bakeCancel ? ""
                      : probes == 0 ? "no floors found for probes"
                      : "too many probes (" + std::to_string( probes ) + "); raise the probe spacing" );
            m_baking = false;
            iplSceneRelease( &scene );
            return;
        }

        // 3. The paths between every pair of probes that can see each other.
        setPhase( "baking" );
        IPLPathBakeParams bake{};
        bake.scene = scene;
        bake.probeBatch = batch;
        bake.identifier.type = IPL_BAKEDDATATYPE_PATHING;
        bake.identifier.variation = IPL_BAKEDDATAVARIATION_DYNAMIC;
        bake.numSamples = 1;
        bake.radius = 0.5f;
        bake.threshold = 0.5f;
        bake.visRange = settings.visRange;
        bake.pathRange = settings.pathRange;
        bake.numThreads = 2;
        std::thread watcher( [ & ]()
        {
            while ( m_baking && !m_bakeCancel )
            {
                {
                    std::lock_guard<std::mutex> lock( m_bakeMutex );
                    m_bakeStatus.progress = progress.load();
                    m_bakeStatus.seconds = std::chrono::duration<double>( std::chrono::steady_clock::now() - t0 ).count();
                }
                std::this_thread::sleep_for( std::chrono::milliseconds( 100 ) );
            }
        } );
        iplPathBakerBake( m_context, &bake, BakeProgress, &progress );
        const bool cancelled = m_bakeCancel.load();
        m_baking = false;   // the watcher stops; nothing below reads the scene
        watcher.join();
        if ( cancelled )
        {
            iplProbeBatchRelease( &batch );
            setPhase( "cancelled" );
            iplSceneRelease( &scene );
            return;
        }

        // 4. Save, then hand over.
        if ( !cachePath.empty() )
        {
            setPhase( "saving" );
            IPLSerializedObjectSettings so{ nullptr, 0 };
            IPLSerializedObject object = nullptr;
            if ( iplSerializedObjectCreate( m_context, &so, &object ) == IPL_STATUS_SUCCESS )
            {
                iplProbeBatchSave( batch, object );
                const IPLbyte* data = iplSerializedObjectGetData( object );
                const size_t size = size_t( iplSerializedObjectGetSize( object ) );
                std::vector<uint8_t> payload( data, data + size );
                std::string error;
                if ( !cache::Write( cachePath, key, payload, error ) )
                {
                    std::lock_guard<std::mutex> lock( m_bakeMutex );
                    m_bakeStatus.cacheNote = "couldn't save: " + error;
                }
                iplSerializedObjectRelease( &object );
            }
        }
        finish( batch, probes, false );
        iplSceneRelease( &scene );
    }

    void Reflections::AdoptProbes()
    {
        IPLProbeBatch batch = nullptr;
        {
            std::lock_guard<std::mutex> lock( m_bakeMutex );
            batch = m_bakedProbes;
            m_bakedProbes = nullptr;
        }
        if ( !batch ) return;
        if ( m_bakeThread.joinable() ) m_bakeThread.join();   // finished: it handed the batch over last
        DropProbes();
        m_probes = batch;
        m_tileX = m_bakingX;
        m_tileY = m_bakingY;
        m_tileZ = m_bakingZ;
        iplSimulatorAddProbeBatch( m_simulator, m_probes );
        iplSimulatorCommit( m_simulator );
        m_pathingReady = true;
    }

    void Reflections::RunPathing()
    {
        if ( !m_probes || m_slots == 0 ) return;
        std::vector<PathInput> inputs;
        PathingSettings settings;
        ListenerState listener;
        {
            std::lock_guard<std::mutex> lock( m_mutex );
            inputs = m_pathInputs;
            settings = m_pathing;
            listener = m_listener;
            m_workerDistance = m_distance;
        }
        if ( !settings.enabled ) return;

        // Sources follow the voices: added when they start, removed when they end, and a new
        // voice in a slot gets a fresh source (see m_pathGeneration).
        bool changed = false, any = false;
        for ( int i = 0; i < m_slots; i++ )
        {
            const bool want = inputs[ size_t( i ) ].active;
            if ( want && m_pathGeneration[ size_t( i ) ] != inputs[ size_t( i ) ].generation )
            {
                if ( m_pathAdded[ size_t( i ) ] ) iplSourceRemove( m_pathSources[ size_t( i ) ], m_simulator );
                m_pathAdded[ size_t( i ) ] = 0;
                iplSourceRelease( &m_pathSources[ size_t( i ) ] );
                IPLSourceSettings ps{};
                ps.flags = IPL_SIMULATIONFLAGS_PATHING;
                if ( iplSourceCreate( m_simulator, &ps, &m_pathSources[ size_t( i ) ] ) != IPL_STATUS_SUCCESS ) m_pathSources[ size_t( i ) ] = nullptr;
                m_pathGeneration[ size_t( i ) ] = inputs[ size_t( i ) ].generation;
                m_lastPath[ size_t( i ) ] = LastPath{};
                m_pathSlots[ i ].valid = false;
                changed = true;
            }
            if ( want && !m_pathSources[ size_t( i ) ] ) continue;
            if ( want && !m_pathAdded[ size_t( i ) ] ) { iplSourceAdd( m_pathSources[ size_t( i ) ], m_simulator ); m_pathAdded[ size_t( i ) ] = 1; changed = true; }
            if ( !want && m_pathAdded[ size_t( i ) ] )
            {
                iplSourceRemove( m_pathSources[ size_t( i ) ], m_simulator );
                m_pathAdded[ size_t( i ) ] = 0;
                m_pathSlots[ i ].valid = false;
                changed = true;
            }
            any = any || want;
        }
        if ( changed ) iplSimulatorCommit( m_simulator );
        if ( !any ) return;

        IPLSimulationSharedInputs shared{};
        IPLCoordinateSpace3 l{};
        l.origin = ToSteamAudioPoint( listener.position );
        l.ahead = ToSteamAudioDirection( listener.forward );
        l.up = ToSteamAudioDirection( listener.up );
        l.right = { l.ahead.y * l.up.z - l.ahead.z * l.up.y, l.ahead.z * l.up.x - l.ahead.x * l.up.z, l.ahead.x * l.up.y - l.ahead.y * l.up.x };
        shared.listener = l;
        shared.numRays = 1;
        shared.numBounces = 1;
        shared.duration = 0.1f;
        shared.order = 1;
        shared.irradianceMinDistance = 1.0f;
        iplSimulatorSetSharedInputs( m_simulator, IPL_SIMULATIONFLAGS_PATHING, &shared );

        for ( int i = 0; i < m_slots; i++ )
        {
            const PathInput& p = inputs[ size_t( i ) ];
            if ( !p.active || !m_pathAdded[ size_t( i ) ] ) continue;
            m_callbackData[ size_t( i ) ] = { p.level, &m_workerDistance };
            IPLSimulationInputs in{};
            in.flags = IPL_SIMULATIONFLAGS_PATHING;
            in.source = PointSpace( p.position );
            in.distanceAttenuationModel.type = IPL_DISTANCEATTENUATIONTYPE_CALLBACK;
            in.distanceAttenuationModel.callback = PathDistance;
            in.distanceAttenuationModel.userData = &m_callbackData[ size_t( i ) ];
            in.distanceAttenuationModel.dirty = IPL_TRUE;
            in.airAbsorptionModel.type = IPL_AIRABSORPTIONTYPE_DEFAULT;
            in.directivity.dipoleWeight = 0.0f;
            in.directivity.dipolePower = 1.0f;
            in.reverbScale[ 0 ] = in.reverbScale[ 1 ] = in.reverbScale[ 2 ] = 1.0f;
            in.baked = IPL_FALSE;
            in.bakedDataIdentifier.type = IPL_BAKEDDATATYPE_PATHING;
            in.bakedDataIdentifier.variation = IPL_BAKEDDATAVARIATION_DYNAMIC;
            in.pathingProbes = m_probes;
            in.visRadius = 0.5f;
            in.visThreshold = 0.1f;
            in.visRange = settings.visRange;
            in.pathingOrder = 1;
            in.enableValidation = settings.validation ? IPL_TRUE : IPL_FALSE;
            in.findAlternatePaths = settings.validation ? IPL_TRUE : IPL_FALSE;
            in.numTransmissionRays = 1;
            iplSourceSetInputs( m_pathSources[ size_t( i ) ], IPL_SIMULATIONFLAGS_PATHING, &in );
        }

        iplSimulatorRunPathing( m_simulator );

        for ( int i = 0; i < m_slots; i++ )
        {
            const PathInput& p = inputs[ size_t( i ) ];
            if ( !p.active || !m_pathAdded[ size_t( i ) ] ) continue;
            IPLSimulationOutputs out{};
            iplSourceGetOutputs( m_pathSources[ size_t( i ) ], IPL_SIMULATIONFLAGS_PATHING, &out );
            float values[ 7 ];
            for ( int k = 0; k < 3; k++ ) values[ k ] = out.pathing.eqCoeffs[ k ];
            for ( int k = 0; k < 4; k++ ) values[ 3 + k ] = out.pathing.shCoeffs ? out.pathing.shCoeffs[ k ] : 0.0f;

            // Frozen while things moved: Steam Audio found no path and kept the old one.
            LastPath& last = m_lastPath[ size_t( i ) ];
            const Vec3 ds = p.position - last.source, dl = listener.position - last.listener;
            const bool moved = Dot( ds, ds ) > 16.0f * 16.0f || Dot( dl, dl ) > 16.0f * 16.0f;
            const bool same = last.has && std::memcmp( values, last.values, sizeof( values ) ) == 0;
            if ( !same ) last.stale = false;        // fresh data
            else if ( moved ) last.stale = true;    // moved, nothing changed: no path any more
            if ( !last.has || !same || moved )
            {
                std::memcpy( last.values, values, sizeof( values ) );
                last.source = p.position;
                last.listener = listener.position;
                last.has = true;
            }
            if ( last.stale ) values[ 3 ] = values[ 4 ] = values[ 5 ] = values[ 6 ] = 0.0f;

            PathSlot& s = m_pathSlots[ i ];
            s.valid.store( false, std::memory_order_relaxed );
            s.generation.store( p.generation, std::memory_order_relaxed );
            for ( int k = 0; k < 3; k++ ) s.eq[ k ].store( values[ k ], std::memory_order_relaxed );
            for ( int k = 0; k < 4; k++ ) s.sh[ k ].store( values[ 3 + k ], std::memory_order_relaxed );
            s.valid.store( true, std::memory_order_release );
        }
    }

    bool Reflections::BakeNow( std::string& error )
    {
        if ( m_thread.joinable() )
        {
            error = "the worker is running";
            return false;
        }
        ListenerState listener;
        PathingSettings settings;
        {
            std::lock_guard<std::mutex> lock( m_mutex );
            listener = m_listener;
            settings = m_pathing;
        }
        int x = 0, y = 0, z = 0;
        TileFor( listener, settings, x, y, z );
        StartBake( x, y, z );
        if ( m_bakeThread.joinable() ) m_bakeThread.join();
        const BakeStatus st = GetBakeStatus();
        if ( st.phase != "ready" )
        {
            error = st.error.empty() ? st.phase : st.error;
            return false;
        }
        AdoptProbes();
        return m_pathingReady;
    }

    void Reflections::RunPathingNow()
    {
        RunPathing();
    }
}
