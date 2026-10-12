// Pathing part of Reflections (see reflections.h): probe generation, the bake on its own
// thread with the cache, and per-sound pathing on the simulation worker.

#include "reflections.h"

#include "../cache/cache_file.h"
#include "../engine/coords.h"
#include "bake_job.h"

#include <windows.h>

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
        m_bakeCancel = true;   // the bake thread ends the baker process
    }

    void Reflections::StopBake()
    {
        if ( m_bakeThread.joinable() )
        {
            m_bakeCancel = true;   // never iplPathBakerCancelBake: see bake_job.h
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

    std::wstring Reflections::BakerPath()
    {
        // pbs_baker.exe sits next to this module (garrysmod/lua/bin, or the test build folder).
        HMODULE self = nullptr;
        GetModuleHandleExW( GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>( &PathDistance ), &self );
        wchar_t path[ MAX_PATH ] = {};
        GetModuleFileNameW( self, path, MAX_PATH );
        std::wstring dir( path );
        const size_t slash = dir.find_last_of( L"\\/" );
        return ( slash == std::wstring::npos ? std::wstring() : dir.substr( 0, slash + 1 ) ) + L"pbs_baker.exe";
    }

    void Reflections::BakeJob( IPLScene scene, PathingSettings settings, std::wstring cachePath, uint64_t checksum, geo::World const* world, Vec3 boxMins, Vec3 boxMaxs )
    {
        iplSceneRelease( &scene );   // the baker builds its own scene from the job
        const auto t0 = std::chrono::steady_clock::now();
        auto setPhase = [ & ]( const std::string& phase, const std::string& error = "" )
        {
            std::lock_guard<std::mutex> lock( m_bakeMutex );
            m_bakeStatus.phase = phase;
            if ( !error.empty() ) m_bakeStatus.error = error;
            m_bakeStatus.seconds = std::chrono::duration<double>( std::chrono::steady_clock::now() - t0 ).count();
        };
        auto fail = [ & ]( const std::string& phase, const std::string& error )
        {
            setPhase( phase, error );
            m_baking = false;
        };

        cache::Key key;
        key.kind = "pathing";
        key.mapChecksum = checksum ? checksum : WorldChecksum( *world );
        key.settingsVersion = SettingsVersion( settings ) ^ uint32_t( cache::Hash( reinterpret_cast<const uint8_t*>( &boxMins ), sizeof( Vec3 ) ) );
        key.steamAudioVersion = STEAMAUDIO_VERSION;

        // Loads a finished tile from a cache file into a probe batch.
        auto load = [ & ]( const std::wstring& path, IPLProbeBatch& batch, std::string& why ) -> bool
        {
            std::vector<uint8_t> payload;
            if ( !cache::Read( path, key, payload, why ) ) return false;
            IPLSerializedObjectSettings so{ payload.data(), payload.size() };
            IPLSerializedObject object = nullptr;
            batch = nullptr;
            const bool ok = iplSerializedObjectCreate( m_context, &so, &object ) == IPL_STATUS_SUCCESS &&
                            iplProbeBatchLoad( m_context, object, &batch ) == IPL_STATUS_SUCCESS;
            if ( object ) iplSerializedObjectRelease( &object );
            if ( !ok ) { why = "Steam Audio couldn't load it"; return false; }
            iplProbeBatchCommit( batch );
            return true;
        };
        auto finish = [ & ]( IPLProbeBatch batch, bool fromCache, float spacing )
        {
            std::lock_guard<std::mutex> lock( m_bakeMutex );
            if ( m_bakedProbes ) iplProbeBatchRelease( &m_bakedProbes );
            m_bakedProbes = batch;
            m_bakeStatus.phase = "ready";
            m_bakeStatus.probes = iplProbeBatchGetNumProbes( batch );
            m_bakeStatus.fromCache = fromCache;
            if ( spacing > 0.0f ) m_bakeStatus.spacing = spacing;
            m_bakeStatus.progress = 1.0f;
            m_bakeStatus.seconds = std::chrono::duration<double>( std::chrono::steady_clock::now() - t0 ).count();
            m_baking = false;
        };

        // 1. The cache.
        if ( !cachePath.empty() )
        {
            IPLProbeBatch batch = nullptr;
            std::string why;
            if ( load( cachePath, batch, why ) )
            {
                finish( batch, true, 0.0f );
                return;
            }
            std::lock_guard<std::mutex> lock( m_bakeMutex );
            m_bakeStatus.cacheNote = why;
        }

        // 2. The job for the baker: settings, the tile, and the scene's triangles (pathing only
        //    needs to know what blocks, so one material for all).
        bake::Job job;
        job.spacing = settings.spacing;
        job.height = settings.height;
        job.visRange = settings.visRange;
        job.pathRange = settings.pathRange;
        job.maxProbes = settings.maxProbes;
        job.threads = 2;
        const IPLVector3 a = ToSteamAudioPoint( boxMins ), b = ToSteamAudioPoint( boxMaxs );
        job.boxLo = { std::min( a.x, b.x ), std::min( a.y, b.y ), std::min( a.z, b.z ) };
        job.boxHi = { std::max( a.x, b.x ), std::max( a.y, b.y ), std::max( a.z, b.z ) };
        job.key = key;
        job.vertices.resize( world->mesh.vertices.size() );
        for ( size_t i = 0; i < job.vertices.size(); i++ ) job.vertices[ i ] = ToSteamAudioPoint( world->mesh.vertices[ i ] );
        job.triangles.resize( world->mesh.triangles.size() );
        for ( size_t i = 0; i < job.triangles.size(); i++ )
            for ( int k = 0; k < 3; k++ ) job.triangles[ i ].indices[ k ] = world->mesh.triangles[ i ][ size_t( k ) ];
        job.materialIndices.assign( job.triangles.size(), 0 );
        IPLMaterial generic{};
        generic.absorption[ 0 ] = 0.1f; generic.absorption[ 1 ] = 0.2f; generic.absorption[ 2 ] = 0.3f;
        generic.scattering = 0.05f;
        job.materials = { generic };

        std::wstring outPath = cachePath;
        if ( outPath.empty() )
        {
            wchar_t temp[ MAX_PATH ] = {};
            GetTempPathW( MAX_PATH, temp );
            outPath = std::wstring( temp ) + L"pbs_bake_" + std::to_wstring( GetCurrentProcessId() ) + L"_" + std::to_wstring( uintptr_t( this ) ) + L".dat";
        }
        const std::wstring jobPath = outPath + L".job", statusPath = outPath + L".status";
        auto cleanup = [ & ]()
        {
            DeleteFileW( jobPath.c_str() );
            DeleteFileW( statusPath.c_str() );
            if ( cachePath.empty() ) DeleteFileW( outPath.c_str() );
        };
        std::string error;
        if ( !bake::WriteJob( jobPath, job, error ) ) { cleanup(); fail( "failed", error ); return; }
        if ( m_bakeCancel ) { cleanup(); fail( "cancelled", "" ); return; }

        // 3. The baker, in a job object so it ends with the game even if the game is killed.
        const std::wstring exe = BakerPath();
        if ( GetFileAttributesW( exe.c_str() ) == INVALID_FILE_ATTRIBUTES ) { cleanup(); fail( "failed", "pbs_baker.exe is missing" ); return; }
        std::wstring cmd = L"\"" + exe + L"\" \"" + jobPath + L"\" \"" + outPath + L"\" \"" + statusPath + L"\"";
        STARTUPINFOW si{};
        si.cb = sizeof( si );
        PROCESS_INFORMATION pi{};
        if ( !CreateProcessW( exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr, &si, &pi ) )
        {
            cleanup();
            fail( "failed", "couldn't start pbs_baker.exe (Windows error " + std::to_string( GetLastError() ) + ")" );
            return;
        }
        HANDLE jobObject = CreateJobObjectW( nullptr, nullptr );
        if ( jobObject )
        {
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
            limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            SetInformationJobObject( jobObject, JobObjectExtendedLimitInformation, &limits, sizeof( limits ) );
            AssignProcessToJobObject( jobObject, pi.hProcess );
        }
        ResumeThread( pi.hThread );
        CloseHandle( pi.hThread );

        bool cancelled = false;
        while ( WaitForSingleObject( pi.hProcess, 100 ) == WAIT_TIMEOUT )
        {
            if ( m_bakeCancel )
            {
                // Ending the process is the cancel: nothing inside the game is touched.
                TerminateProcess( pi.hProcess, 1 );
                WaitForSingleObject( pi.hProcess, 5000 );
                cancelled = true;
                break;
            }
            bake::Status st;
            if ( bake::ReadStatus( statusPath, st ) )
            {
                std::lock_guard<std::mutex> lock( m_bakeMutex );
                if ( st.phase != "done" && st.phase != "failed" ) m_bakeStatus.phase = st.phase == "starting" ? "probes" : st.phase;
                m_bakeStatus.progress = st.progress;
                m_bakeStatus.probes = st.probes;
                m_bakeStatus.spacing = st.spacing;
                m_bakeStatus.seconds = std::chrono::duration<double>( std::chrono::steady_clock::now() - t0 ).count();
            }
        }
        DWORD exitCode = 1;
        GetExitCodeProcess( pi.hProcess, &exitCode );
        CloseHandle( pi.hProcess );
        if ( jobObject ) CloseHandle( jobObject );
        bake::Status last;
        const bool haveStatus = bake::ReadStatus( statusPath, last );
        if ( cancelled )
        {
            cleanup();
            fail( "cancelled", "" );
            return;
        }
        if ( exitCode != 0 )
        {
            cleanup();
            fail( "failed", haveStatus && !last.message.empty() ? last.message : "pbs_baker.exe failed (exit " + std::to_string( exitCode ) + ")" );
            return;
        }

        // 4. Load what the baker wrote.
        IPLProbeBatch batch = nullptr;
        std::string why;
        const bool loaded = load( outPath, batch, why );
        cleanup();
        if ( !loaded ) { fail( "failed", "the baked tile didn't load: " + why ); return; }
        finish( batch, false, haveStatus ? last.spacing : 0.0f );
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
