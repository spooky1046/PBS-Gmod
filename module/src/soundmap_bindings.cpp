// Lua bindings for the sound map (PBS 2): bake it (in pbs_baker.exe, round 12; on a low-priority
// worker when the baker is missing), save and load it (data/pbs/soundmaps/<map>.dat, checked
// against the map), estimate a bake, take one shared by the host, and query rooms and portals.
//
//   pbs.SoundMapBake( { voxel = 24, quality = 1, gapRescue = true, rays = 0, maxAir = 40e6, seeds = { x, y, z, ... },
//                       people = { x, y, z, ... }, doors = { { id, class, x0, y0, z0, x1, y1, z1 }, ... }, process = true } ) -> ok, error
//       While it runs the map in use (if any) stays; the new one replaces it when ready.
//   pbs.SoundMapStatus() -> phase ("none", "baking", "ready", "failed", "cancelled"), progress 0..1, step, error,
//                           hasMap, generation (changes whenever the map in use changes), bake memory (bytes, so far)
//   pbs.SoundMapCancel()
//   pbs.SoundMapLoad( { doors = { ... } }? ) -> ok, error, stale, quality   (the saved bake of the current map; doors linked now;
//                           stale: made by an older bake, still usable until a new one replaces it)
//   pbs.SoundMapShared( bytes, { doors = { ... } }? ) -> ok, error   (a bake sent by the host: checked like a file, then saved as ours)
//   pbs.SoundMapEstimate( { seeds, people } ) -> ok, error; pbs.SoundMapEstimateResult() -> nil (running) | { air, voxel, seconds, error }
//   pbs.SoundMapMemory() -> free bytes, total bytes (physical memory)
//   pbs.SoundMapInfo() -> { regions, spaces, portals, doors, doorsLinked, doorsUnlinked, voxel, voxelAsked, quality, stale, airVoxels,
//                           seconds, bytes, bakePeakBytes, processPeakBytes, sealedRooms, largestRoom, outdoorShare, phaseSeconds = {...} } | nil
//   pbs.SoundMapRegions() -> { { mins = {3}, maxs = {3}, centroid = {3}, volume, rt60 = {3}, outdoor, sky, peak, space, portals = {...} }, ... }
//   pbs.SoundMapPortals() -> { { a, b, center = {3}, normal = {3}, u = {3}, v = {3}, width, height, area, door, leaves, joint }, ... }
//   pbs.SoundMapRegionAt( x, y, z ) -> region (1-based) | nil
//   pbs.SoundMapClear()

#include "soundmap_bindings.h"

#include "cache/cache_file.h"
#include "soundmap/bake.h"
#include "soundmap/bake_process.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

using namespace GarrysMod::Lua;

namespace pbs
{
    namespace
    {
        struct SoundMapState
        {
            std::thread thread;
            std::atomic<bool> cancel{ false };
            std::atomic<float> progress{ 0.0f };
            std::atomic<int> phase{ 0 };   // 0 none, 1 baking, 2 ready, 3 failed, 4 cancelled
            std::atomic<int> generation{ 0 };
            std::atomic<uint64_t> bakeBytes{ 0 };
            std::mutex mutex;              // map, step, error
            std::shared_ptr<const soundmap::SoundMap> map;
            std::string step, error;

            // The estimate (its own worker).
            std::thread estimateThread;
            std::atomic<bool> estimateCancel{ false };
            std::atomic<bool> estimateRunning{ false };
            bool estimateDone = false;
            uint64_t estimateAir = 0;
            float estimateVoxel = 0.0f;
            double estimateSeconds = 0.0;
            std::string estimateError;
        };
        SoundMapState g_sm;
        const char* const kPhase[] = { "none", "baking", "ready", "failed", "cancelled" };

        SoundMapSource g_source;

        void Join()
        {
            g_sm.cancel = true;
            g_sm.estimateCancel = true;
            if ( g_sm.thread.joinable() ) g_sm.thread.join();
            if ( g_sm.estimateThread.joinable() ) g_sm.estimateThread.join();
            g_sm.cancel = false;
            g_sm.estimateCancel = false;
        }

        std::wstring FilePath()
        {
            if ( !g_source.dataFolder || !g_source.mapName ) return L"";
            const std::string name = g_source.mapName();
            return g_source.dataFolder( "soundmaps" ) + std::wstring( name.begin(), name.end() ) + L".dat";
        }

        cache::Key KeyFor( const geo::World& world )
        {
            return soundmap::SoundMapKey( g_source.checksum ? g_source.checksum( world ) : 0 );
        }

        // pbs_baker.exe sits next to this module (garrysmod/lua/bin, or the build folder).
        std::wstring BakerPath()
        {
            HMODULE self = nullptr;
            GetModuleHandleExW( GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                reinterpret_cast<LPCWSTR>( &ShutdownSoundMap ), &self );
            wchar_t path[ MAX_PATH ] = {};
            GetModuleFileNameW( self, path, MAX_PATH );
            std::wstring dir( path );
            const size_t slash = dir.find_last_of( L"\\/" );
            return ( slash == std::wstring::npos ? std::wstring() : dir.substr( 0, slash + 1 ) ) + L"pbs_baker.exe";
        }

        // 2-4 threads for the baker: a quarter of the PC's.
        int BakerThreads() { return std::clamp( int( std::thread::hardware_concurrency() ) / 4, 2, 4 ); }

        std::vector<soundmap::BakedMaterial> CurrentMaterials()
        {
            std::vector<soundmap::BakedMaterial> out;
            if ( !g_source.materials ) return out;
            for ( const AcousticMaterial& m : g_source.materials() )
            {
                soundmap::BakedMaterial b;
                b.name = m.name;
                for ( int k = 0; k < 3; k++ ) b.absorption[ k ] = m.absorption[ k ];
                out.push_back( b );
            }
            return out;
        }

        bool Stale( const soundmap::SoundMap& map ) { return map.record.geometryVersion != soundmap::kBakeVersion; }

        void PushVec( ILuaBase* LUA, Vec3 v )
        {
            LUA->CreateTable();
            LUA->PushNumber( v.x ); LUA->SetField( -2, "x" );
            LUA->PushNumber( v.y ); LUA->SetField( -2, "y" );
            LUA->PushNumber( v.z ); LUA->SetField( -2, "z" );
        }

        float FieldNumber( ILuaBase* LUA, int table, const char* key, float fallback )
        {
            LUA->GetField( table, key );
            const float v = LUA->IsType( -1, Type::Number ) ? float( LUA->GetNumber( -1 ) ) : fallback;
            LUA->Pop();
            return v;
        }

        bool FieldBool( ILuaBase* LUA, int table, const char* key, bool fallback )
        {
            LUA->GetField( table, key );
            const bool v = LUA->IsType( -1, Type::Bool ) ? LUA->GetBool( -1 ) : fallback;
            LUA->Pop();
            return v;
        }

        // The `doors` field of a table at `table`: { { id, class, x0, y0, z0, x1, y1, z1 }, ... }, the
        // boxes in each door's closed pose (sv_doors.lua). Malformed entries are skipped.
        std::vector<soundmap::Door> ReadDoors( ILuaBase* LUA, int table )
        {
            std::vector<soundmap::Door> doors;
            LUA->GetField( table, "doors" );
            if ( LUA->IsType( -1, Type::Table ) )
            {
                const int n = std::min( int( LUA->ObjLen( -1 ) ), 100000 );
                for ( int i = 1; i <= n; i++ )
                {
                    LUA->PushNumber( double( i ) );
                    LUA->GetTable( -2 );
                    if ( LUA->IsType( -1, Type::Table ) )
                    {
                        soundmap::Door d;
                        float v[ 8 ] = {};
                        bool ok = true;
                        for ( int k = 0; k < 8; k++ )
                        {
                            LUA->PushNumber( double( k + 1 ) );
                            LUA->GetTable( -2 );
                            if ( k == 1 ) { if ( LUA->IsType( -1, Type::String ) ) d.classname = LUA->GetString( -1 ); }
                            else if ( LUA->IsType( -1, Type::Number ) ) v[ k ] = float( LUA->GetNumber( -1 ) );
                            else ok = false;
                            LUA->Pop();
                        }
                        d.entIndex = int( v[ 0 ] );
                        d.mins = { std::min( v[ 2 ], v[ 5 ] ), std::min( v[ 3 ], v[ 6 ] ), std::min( v[ 4 ], v[ 7 ] ) };
                        d.maxs = { std::max( v[ 2 ], v[ 5 ] ), std::max( v[ 3 ], v[ 6 ] ), std::max( v[ 4 ], v[ 7 ] ) };
                        if ( ok ) doors.push_back( d );
                    }
                    LUA->Pop();
                }
            }
            LUA->Pop();
            return doors;
        }

        // { x, y, z, x, y, z, ... } in field `field` of the table at 1.
        void ReadPoints( ILuaBase* LUA, const char* field, std::vector<Vec3>& out )
        {
            LUA->GetField( 1, field );
            if ( LUA->IsType( -1, Type::Table ) )
            {
                const int n = std::min( int( LUA->ObjLen( -1 ) ), 3000000 );
                for ( int i = 1; i + 2 <= n; i += 3 )
                {
                    float c[ 3 ];
                    for ( int k = 0; k < 3; k++ )
                    {
                        LUA->PushNumber( double( i + k ) );
                        LUA->GetTable( -2 );
                        c[ k ] = LUA->IsType( -1, Type::Number ) ? float( LUA->GetNumber( -1 ) ) : 0.0f;
                        LUA->Pop();
                    }
                    out.push_back( { c[ 0 ], c[ 1 ], c[ 2 ] } );
                }
            }
            LUA->Pop();
        }

        std::shared_ptr<const soundmap::SoundMap> Current()
        {
            std::lock_guard<std::mutex> lock( g_sm.mutex );
            return g_sm.map;
        }

        // A new map in use (from any thread): the engine gets it at the next Sync.
        void Adopt( std::shared_ptr<const soundmap::SoundMap> map )
        {
            std::lock_guard<std::mutex> lock( g_sm.mutex );
            g_sm.map = std::move( map );
            g_sm.generation++;
        }

        // The engine gets the map on the game thread, the next time Lua looks at it after a bake
        // finished (the bake's own thread may not talk to the engine).
        std::weak_ptr<const soundmap::SoundMap> g_handed;
        bool g_handedAny = false;
        void Sync()
        {
            const auto map = Current();
            if ( g_handedAny && g_handed.lock() == map ) return;
            g_handed = map;
            g_handedAny = true;
            if ( g_source.onChange ) g_source.onChange( map );
        }

        // Reads and checks a sound map file (header, map, payload), unpacks it (bounds checks) and
        // links the doors: what a saved bake and a shared one both go through.
        std::shared_ptr<soundmap::SoundMap> ReadMapFile( const std::wstring& path, const cache::Key& key, const std::vector<soundmap::Door>* doors, std::string& error )
        {
            std::vector<uint8_t> payload;
            if ( !cache::Read( path, key, payload, error ) ) return nullptr;
            auto map = std::make_shared<soundmap::SoundMap>();
            if ( !map->Unpack( payload, error ) ) return nullptr;
            // Doors are linked now, with the doors as the server lists them this session (closed
            // pose), not as they were at bake time: a door that spawned open, or a changed door,
            // never needs a new bake (round 11, A6). Without a list, the bake's own doors relink.
            if ( doors ) map->doors = *doors;
            map->LinkDoors();
            // Materials changed since the bake: their reverb follows without a re-bake (round 12, B6).
            map->RecomputeAcoustics( CurrentMaterials() );
            return map;
        }

        LUA_FUNCTION( SoundMapBake )
        {
            std::shared_ptr<const geo::World> world = g_source.world ? g_source.world() : nullptr;
            if ( !world ) { LUA->PushBool( false ); LUA->PushString( "the map isn't processed yet" ); return 2; }
            if ( g_sm.phase == 1 ) { LUA->PushBool( false ); LUA->PushString( "already baking" ); return 2; }
            if ( g_sm.thread.joinable() ) g_sm.thread.join();   // finished: its result is in already

            auto job = std::make_shared<soundmap::BakeJob>();
            soundmap::BakeInput& input = job->input;
            input.materials = g_source.materials ? g_source.materials() : std::vector<AcousticMaterial>{};
            bool process = true;
            if ( LUA->IsType( 1, Type::Table ) )
            {
                input.settings.voxel = std::clamp( FieldNumber( LUA, 1, "voxel", input.settings.voxel ), 8.0f, 64.0f );
                input.settings.capHeight = std::clamp( FieldNumber( LUA, 1, "cap", input.settings.capHeight ), 128.0f, 4096.0f );
                input.settings.maxAirVoxels = uint64_t( std::clamp( FieldNumber( LUA, 1, "maxAir", float( input.settings.maxAirVoxels ) ), 1.0e6f, 4.0e8f ) );
                input.reverbRays = int( std::clamp( FieldNumber( LUA, 1, "rays", 0.0f ), 0.0f, 100000.0f ) );
                const bool gapRescue = FieldBool( LUA, 1, "gapRescue", input.settings.gapRescue );
                input.settings.gapRescue = gapRescue;
                job->record.quality = int32_t( std::clamp( FieldNumber( LUA, 1, "quality", -1.0f ), -1.0f, 3.0f ) );
                job->record.options = ( gapRescue ? soundmap::kOptionGapRescue : 0u ) | ( input.reverbRays > 0 ? soundmap::kOptionRayReverb : 0u );
                process = FieldBool( LUA, 1, "process", true );
                ReadPoints( LUA, "seeds", input.seeds );
                ReadPoints( LUA, "people", input.people );
                input.doors = ReadDoors( LUA, 1 );
            }
            job->record.voxelAsked = input.settings.voxel;
            if ( g_source.mapSeeds )
                for ( const Vec3& seed : g_source.mapSeeds() ) input.seeds.push_back( seed );
            if ( g_source.skyCameras ) input.skyCameras = g_source.skyCameras();
            if ( g_source.areaPortals ) input.areaPortals = g_source.areaPortals();
            if ( input.seeds.empty() ) { LUA->PushBool( false ); LUA->PushString( "no seeds" ); return 2; }

            const std::wstring path = FilePath();
            job->key = KeyFor( *world );
            job->threads = BakerThreads();
            g_sm.progress = 0.0f;
            g_sm.bakeBytes = 0;
            g_sm.phase = 1;
            {
                std::lock_guard<std::mutex> lock( g_sm.mutex );
                g_sm.step = "starting";
                g_sm.error.clear();
            }
            g_sm.thread = std::thread( [ job, world, path, process ]()
            {
                // Below the game's threads: a bake must never make it stutter. Background mode also
                // lowers its memory and disk priority, and as an "efficiency" thread (EcoQoS) Windows 11
                // runs it on the efficiency cores of a hybrid CPU, away from the game's. Measured on
                // Fazbear's Forgotten with only the lowest priority: 31 ms a frame before, 39 during.
                SetThreadPriority( GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN );
                SetThreadPriority( GetCurrentThread(), THREAD_PRIORITY_LOWEST );
                THREAD_POWER_THROTTLING_STATE eco{};
                eco.Version = THREAD_POWER_THROTTLING_CURRENT_VERSION;
                eco.ControlMask = THREAD_POWER_THROTTLING_EXECUTION_SPEED;
                eco.StateMask = THREAD_POWER_THROTTLING_EXECUTION_SPEED;
                SetThreadInformation( GetCurrentThread(), ThreadPowerThrottling, &eco, sizeof( eco ) );
                job->input.world = world.get();
                auto fail = [ & ]( const std::string& error, int phase )
                {
                    std::lock_guard<std::mutex> lock( g_sm.mutex );
                    g_sm.error = error;
                    g_sm.phase = phase;
                };
                auto setStep = []( const std::string& step, float p )
                {
                    g_sm.progress = p;
                    std::lock_guard<std::mutex> lock( g_sm.mutex );
                    g_sm.step = step;
                };

                // 1. In pbs_baker.exe: the game's memory is untouched and a cancel ends that process.
                if ( process && !path.empty() )
                {
                    const std::wstring exe = BakerPath();
                    const std::wstring jobPath = path + L".job", statusPath = path + L".status", outPath = path + L".new";
                    auto cleanup = [ & ]() { DeleteFileW( jobPath.c_str() ); DeleteFileW( statusPath.c_str() ); DeleteFileW( outPath.c_str() ); };
                    std::string error;
                    bool missing = GetFileAttributesW( exe.c_str() ) == INVALID_FILE_ATTRIBUTES;
                    if ( !missing )
                    {
                        setStep( "writing the job", 0.0f );
                        if ( !soundmap::WriteBakeJob( jobPath, *job, error ) ) { cleanup(); fail( error, 3 ); return; }
                        if ( g_sm.cancel ) { cleanup(); fail( "", 4 ); return; }
                        soundmap::BakeProcessStatus last;
                        const auto result = soundmap::RunBaker( exe, jobPath, outPath, statusPath, g_sm.cancel,
                            [ & ]( const soundmap::BakeProcessStatus& st )
                            {
                                g_sm.bakeBytes = st.peakBytes;
                                if ( st.step != "done" && st.step != "failed" ) setStep( st.step, st.progress );
                            }, last, error );
                        if ( result == soundmap::BakerResult::Cancelled ) { cleanup(); fail( "", 4 ); return; }
                        if ( result == soundmap::BakerResult::Failed ) { cleanup(); fail( error, 3 ); return; }
                        if ( result == soundmap::BakerResult::Done )
                        {
                            setStep( "loading", 1.0f );
                            auto map = ReadMapFile( outPath, job->key, &job->input.doors, error );
                            if ( !map ) { cleanup(); fail( "the baked map didn't load: " + error, 3 ); return; }
                            // Only a bake that loads replaces the saved one.
                            std::string note;
                            if ( !MoveFileExW( outPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH ) )
                                note = "baked, but not saved (Windows error " + std::to_string( GetLastError() ) + ")";
                            cleanup();
                            Adopt( map );
                            std::lock_guard<std::mutex> lock( g_sm.mutex );
                            g_sm.error = note;
                            g_sm.step = "done";
                            g_sm.phase = 2;
                            return;
                        }
                        missing = true;   // couldn't start it: bake here instead
                    }
                    cleanup();
                }

                // 2. Here, on this worker (no baker, or asked to).
                job->input.cancel = &g_sm.cancel;
                job->input.progress = [ & ]( const char* step, float p ) { setStep( step, p ); };
                auto map = std::make_shared<soundmap::SoundMap>();
                std::string error;
                if ( !soundmap::Bake( job->input, *map, error ) ) { fail( error, g_sm.cancel ? 4 : 3 ); return; }
                g_sm.bakeBytes = map->stats.peakBytes;
                std::vector<uint8_t> payload;
                soundmap::FinishForFile( *map, job->key, job->record, payload );
                map->Compact();
                std::string writeError;
                if ( !path.empty() && !cache::Write( path, job->key, payload, writeError ) ) writeError = "baked, but not saved: " + writeError;
                Adopt( map );
                std::lock_guard<std::mutex> lock( g_sm.mutex );
                g_sm.error = writeError;
                g_sm.step = "done";
                g_sm.phase = 2;
            } );
            LUA->PushBool( true );
            return 1;
        }

        LUA_FUNCTION( SoundMapStatus )
        {
            Sync();
            LUA->PushString( kPhase[ std::clamp( g_sm.phase.load(), 0, 4 ) ] );
            LUA->PushNumber( g_sm.progress.load() );
            std::lock_guard<std::mutex> lock( g_sm.mutex );
            LUA->PushString( g_sm.step.c_str() );
            LUA->PushString( g_sm.error.c_str() );
            LUA->PushBool( g_sm.map != nullptr );
            LUA->PushNumber( g_sm.generation.load() );
            LUA->PushNumber( double( g_sm.bakeBytes.load() ) );
            return 7;
        }

        LUA_FUNCTION( SoundMapCancel )
        {
            (void)LUA;
            if ( g_sm.phase == 1 )
            {
                g_sm.cancel = true;
                if ( g_sm.thread.joinable() ) g_sm.thread.join();
                g_sm.cancel = false;
                // Cancelled with a map still in use (an older or coarser bake): that one stays.
                if ( Current() && g_sm.phase == 4 ) { g_sm.phase = 2; std::lock_guard<std::mutex> lock( g_sm.mutex ); g_sm.step = "cancelled"; }
            }
            return 0;
        }

        std::vector<soundmap::Door> OptionalDoors( ILuaBase* LUA, int table, bool& given )
        {
            given = false;
            if ( !LUA->IsType( table, Type::Table ) ) return {};
            LUA->GetField( table, "doors" );
            given = LUA->IsType( -1, Type::Table );
            LUA->Pop();
            return given ? ReadDoors( LUA, table ) : std::vector<soundmap::Door>{};
        }

        LUA_FUNCTION( SoundMapLoad )
        {
            std::shared_ptr<const geo::World> world = g_source.world ? g_source.world() : nullptr;
            if ( !world ) { LUA->PushBool( false ); LUA->PushString( "the map isn't processed yet" ); return 2; }
            bool given = false;
            const std::vector<soundmap::Door> doors = OptionalDoors( LUA, 1, given );
            std::string error;
            auto map = ReadMapFile( FilePath(), KeyFor( *world ), given ? &doors : nullptr, error );
            if ( !map ) { LUA->PushBool( false ); LUA->PushString( error.c_str() ); return 2; }
            const bool stale = Stale( *map );
            const int quality = map->record.quality;
            Adopt( map );
            if ( g_sm.phase != 1 )
            {
                std::lock_guard<std::mutex> lock( g_sm.mutex );
                g_sm.error.clear();
                g_sm.step = "loaded";
                g_sm.phase = 2;
                g_sm.progress = 1.0f;
            }
            Sync();
            LUA->PushBool( true );
            LUA->PushString( "" );
            LUA->PushBool( stale );
            LUA->PushNumber( quality );
            return 4;
        }

        // pbs.SoundMapShared( bytes, { doors }? ): a bake the host sent (sv_bakeshare.lua). Checked as a
        // saved file is (header, this map's version, payload hash, every index), and only a bake of the
        // current kind (not stale) is taken; then it is saved as this map's bake.
        LUA_FUNCTION( SoundMapShared )
        {
            std::shared_ptr<const geo::World> world = g_source.world ? g_source.world() : nullptr;
            if ( !world ) { LUA->PushBool( false ); LUA->PushString( "the map isn't processed yet" ); return 2; }
            unsigned int size = 0;
            const char* data = LUA->GetString( 1, &size );
            if ( !data || size == 0 ) { LUA->PushBool( false ); LUA->PushString( "no data" ); return 2; }
            if ( size > ( 64u << 20 ) ) { LUA->PushBool( false ); LUA->PushString( "too big" ); return 2; }
            bool given = false;
            const std::vector<soundmap::Door> doors = OptionalDoors( LUA, 2, given );
            const std::wstring path = FilePath();
            if ( path.empty() ) { LUA->PushBool( false ); LUA->PushString( "no data folder" ); return 2; }
            const std::wstring temp = path + L".shared";
            HANDLE h = CreateFileW( temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr );
            DWORD written = 0;
            const bool wrote = h != INVALID_HANDLE_VALUE && WriteFile( h, data, size, &written, nullptr ) && written == size;
            if ( h != INVALID_HANDLE_VALUE ) CloseHandle( h );
            if ( !wrote ) { DeleteFileW( temp.c_str() ); LUA->PushBool( false ); LUA->PushString( "couldn't write it" ); return 2; }
            std::string error;
            auto map = ReadMapFile( temp, KeyFor( *world ), given ? &doors : nullptr, error );
            if ( map && Stale( *map ) ) { map.reset(); error = "made by another version of PBS"; }
            if ( !map ) { DeleteFileW( temp.c_str() ); LUA->PushBool( false ); LUA->PushString( error.c_str() ); return 2; }
            MoveFileExW( temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH );
            DeleteFileW( temp.c_str() );
            Adopt( map );
            if ( g_sm.phase != 1 )
            {
                std::lock_guard<std::mutex> lock( g_sm.mutex );
                g_sm.error.clear();
                g_sm.step = "from the host";
                g_sm.phase = 2;
                g_sm.progress = 1.0f;
            }
            Sync();
            LUA->PushBool( true );
            return 1;
        }

        // pbs.SoundMapEstimate( { seeds, people } ): counts the map's air with a quick coarse flood,
        // in pbs_baker.exe when it is there (a big map's flood is no small allocation either).
        LUA_FUNCTION( SoundMapEstimate )
        {
            std::shared_ptr<const geo::World> world = g_source.world ? g_source.world() : nullptr;
            if ( !world ) { LUA->PushBool( false ); LUA->PushString( "the map isn't processed yet" ); return 2; }
            if ( g_sm.estimateRunning ) { LUA->PushBool( true ); return 1; }
            if ( g_sm.estimateThread.joinable() ) g_sm.estimateThread.join();
            auto job = std::make_shared<soundmap::BakeJob>();
            job->estimate = true;
            job->input.materials = g_source.materials ? g_source.materials() : std::vector<AcousticMaterial>{};
            if ( LUA->IsType( 1, Type::Table ) )
            {
                ReadPoints( LUA, "seeds", job->input.seeds );
                ReadPoints( LUA, "people", job->input.people );
            }
            if ( g_source.mapSeeds )
                for ( const Vec3& seed : g_source.mapSeeds() ) job->input.seeds.push_back( seed );
            if ( g_source.skyCameras ) job->input.skyCameras = g_source.skyCameras();
            if ( job->input.seeds.empty() ) { LUA->PushBool( false ); LUA->PushString( "no seeds" ); return 2; }
            job->key = KeyFor( *world );
            const std::wstring path = FilePath();
            {
                std::lock_guard<std::mutex> lock( g_sm.mutex );
                g_sm.estimateDone = false;
                g_sm.estimateError.clear();
            }
            g_sm.estimateRunning = true;
            g_sm.estimateThread = std::thread( [ job, world, path ]()
            {
                SetThreadPriority( GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN );
                const auto t0 = std::chrono::steady_clock::now();
                job->input.world = world.get();
                uint64_t air = 0;
                float voxel = 0.0f;
                std::string error;
                bool ok = false, done = false;
                const std::wstring exe = BakerPath();
                if ( !path.empty() && GetFileAttributesW( exe.c_str() ) != INVALID_FILE_ATTRIBUTES )
                {
                    const std::wstring jobPath = path + L".estimate.job", statusPath = path + L".estimate.status";
                    if ( soundmap::WriteBakeJob( jobPath, *job, error ) )
                    {
                        soundmap::BakeProcessStatus last;
                        const auto result = soundmap::RunBaker( exe, jobPath, L"-", statusPath, g_sm.estimateCancel, nullptr, last, error );
                        if ( result != soundmap::BakerResult::Missing )
                        {
                            done = true;
                            ok = result == soundmap::BakerResult::Done && last.step == "done";
                            air = last.airVoxels;
                            voxel = last.voxel;
                            if ( !ok && error.empty() ) error = result == soundmap::BakerResult::Cancelled ? "cancelled" : "the estimate failed";
                        }
                    }
                    DeleteFileW( jobPath.c_str() );
                    DeleteFileW( statusPath.c_str() );
                }
                if ( !done )
                {
                    job->input.cancel = &g_sm.estimateCancel;
                    error.clear();
                    ok = soundmap::EstimateAirCount( job->input, air, voxel, error );
                }
                std::lock_guard<std::mutex> lock( g_sm.mutex );
                g_sm.estimateAir = ok ? air : 0;
                g_sm.estimateVoxel = ok ? voxel : 0.0f;
                g_sm.estimateSeconds = std::chrono::duration<double>( std::chrono::steady_clock::now() - t0 ).count();
                g_sm.estimateError = ok ? "" : error;
                g_sm.estimateDone = true;
                g_sm.estimateRunning = false;
            } );
            LUA->PushBool( true );
            return 1;
        }

        LUA_FUNCTION( SoundMapEstimateResult )
        {
            std::lock_guard<std::mutex> lock( g_sm.mutex );
            if ( !g_sm.estimateDone ) { LUA->PushNil(); return 1; }
            LUA->CreateTable();
            LUA->PushNumber( double( g_sm.estimateAir ) ); LUA->SetField( -2, "air" );
            LUA->PushNumber( g_sm.estimateVoxel ); LUA->SetField( -2, "voxel" );
            LUA->PushNumber( g_sm.estimateSeconds ); LUA->SetField( -2, "seconds" );
            if ( !g_sm.estimateError.empty() ) { LUA->PushString( g_sm.estimateError.c_str() ); LUA->SetField( -2, "error" ); }
            return 1;
        }

        LUA_FUNCTION( SoundMapMemory )
        {
            MEMORYSTATUSEX m{};
            m.dwLength = sizeof( m );
            if ( !GlobalMemoryStatusEx( &m ) ) { LUA->PushNil(); return 1; }
            LUA->PushNumber( double( m.ullAvailPhys ) );
            LUA->PushNumber( double( m.ullTotalPhys ) );
            return 2;
        }

        LUA_FUNCTION( SoundMapInfo )
        {
            auto map = Current();
            if ( !map ) { LUA->PushNil(); return 1; }
            LUA->CreateTable();
            LUA->PushNumber( double( map->regions.size() ) ); LUA->SetField( -2, "regions" );
            LUA->PushNumber( double( map->portals.size() ) ); LUA->SetField( -2, "portals" );
            LUA->PushNumber( double( map->doors.size() ) ); LUA->SetField( -2, "doors" );
            LUA->PushNumber( map->voxel ); LUA->SetField( -2, "voxel" );
            LUA->PushNumber( map->record.voxelAsked > 0.0f ? map->record.voxelAsked : map->voxel ); LUA->SetField( -2, "voxelAsked" );
            LUA->PushNumber( map->record.quality ); LUA->SetField( -2, "quality" );
            LUA->PushNumber( map->record.options ); LUA->SetField( -2, "options" );
            LUA->PushBool( Stale( *map ) ); LUA->SetField( -2, "stale" );
            LUA->PushNumber( map->record.geometryVersion ); LUA->SetField( -2, "geometryVersion" );
            LUA->PushNumber( double( map->stats.airVoxels ) ); LUA->SetField( -2, "airVoxels" );
            LUA->PushNumber( double( map->stats.basins ) ); LUA->SetField( -2, "basins" );
            LUA->PushNumber( map->stats.seconds ); LUA->SetField( -2, "seconds" );
            LUA->PushNumber( double( map->MemoryBytes() ) ); LUA->SetField( -2, "bytes" );
            LUA->PushNumber( double( map->stats.peakBytes ) ); LUA->SetField( -2, "bakePeakBytes" );
            LUA->PushNumber( double( map->stats.processPeakBytes ) ); LUA->SetField( -2, "processPeakBytes" );
            LUA->PushNumber( double( map->stats.doorCuts ) ); LUA->SetField( -2, "doorCuts" );
            LUA->CreateTable();
            for ( int i = 0; i < 8; i++ ) { LUA->PushNumber( i + 1 ); LUA->PushNumber( map->stats.phaseSeconds[ i ] ); LUA->SetTable( -3 ); }
            LUA->SetField( -2, "phaseSeconds" );
            // The quality report (round 12, D3): rooms with no doorway (sealed pockets), the largest
            // space, and how much of the air is outdoors.
            int linked = 0, outdoor = 0, spaces = 0, sealed = 0;
            double outdoorVoxels = 0.0, allVoxels = 0.0;
            std::vector<double> spaceVolume( map->regions.size(), 0.0 );
            for ( const auto& p : map->portals ) linked += p.door >= 0 ? 1 : 0;
            for ( size_t i = 0; i < map->regions.size(); i++ )
            {
                const auto& r = map->regions[ i ];
                outdoor += r.outdoor ? 1 : 0;
                spaces = std::max( spaces, r.space + 1 );
                sealed += r.portals.empty() ? 1 : 0;
                allVoxels += r.voxels;
                if ( r.outdoor ) outdoorVoxels += r.voxels;
                const size_t sp = r.space >= 0 && size_t( r.space ) < map->regions.size() ? size_t( r.space ) : i;
                if ( !r.outdoor ) spaceVolume[ sp ] += r.volume;
            }
            LUA->PushNumber( linked ); LUA->SetField( -2, "portalsWithDoors" );
            LUA->PushNumber( outdoor ); LUA->SetField( -2, "outdoorRegions" );
            LUA->PushNumber( spaces > 0 ? spaces : double( map->regions.size() ) ); LUA->SetField( -2, "spaces" );
            LUA->PushNumber( map->stats.doorsLinked ); LUA->SetField( -2, "doorsLinked" );
            LUA->PushNumber( map->stats.doorsUnlinked ); LUA->SetField( -2, "doorsUnlinked" );
            LUA->PushNumber( map->regions.size() > 1 ? sealed : 0 ); LUA->SetField( -2, "sealedRooms" );
            LUA->PushNumber( spaceVolume.empty() ? 0.0 : *std::max_element( spaceVolume.begin(), spaceVolume.end() ) ); LUA->SetField( -2, "largestRoom" );
            LUA->PushNumber( allVoxels > 0.0 ? outdoorVoxels / allVoxels : 0.0 ); LUA->SetField( -2, "outdoorShare" );
            return 1;
        }

        LUA_FUNCTION( SoundMapRegions )
        {
            auto map = Current();
            LUA->CreateTable();
            if ( !map ) return 1;
            for ( size_t i = 0; i < map->regions.size(); i++ )
            {
                const auto& r = map->regions[ i ];
                LUA->PushNumber( double( i + 1 ) );
                LUA->CreateTable();
                PushVec( LUA, r.mins ); LUA->SetField( -2, "mins" );
                PushVec( LUA, r.maxs ); LUA->SetField( -2, "maxs" );
                PushVec( LUA, r.centroid ); LUA->SetField( -2, "centroid" );
                LUA->PushNumber( r.volume ); LUA->SetField( -2, "volume" );
                LUA->CreateTable();
                for ( int b = 0; b < 3; b++ ) { LUA->PushNumber( b + 1 ); LUA->PushNumber( r.reverbTime[ b ] ); LUA->SetTable( -3 ); }
                LUA->SetField( -2, "rt60" );
                LUA->PushBool( r.outdoor ); LUA->SetField( -2, "outdoor" );
                LUA->PushNumber( r.skyFraction ); LUA->SetField( -2, "sky" );
                LUA->PushNumber( r.peak ); LUA->SetField( -2, "peak" );
                LUA->PushNumber( double( ( r.space >= 0 ? r.space : int( i ) ) + 1 ) ); LUA->SetField( -2, "space" );
                LUA->CreateTable();
                for ( size_t k = 0; k < r.portals.size(); k++ ) { LUA->PushNumber( double( k + 1 ) ); LUA->PushNumber( double( r.portals[ k ] + 1 ) ); LUA->SetTable( -3 ); }
                LUA->SetField( -2, "portals" );
                LUA->SetTable( -3 );
            }
            return 1;
        }

        LUA_FUNCTION( SoundMapPortals )
        {
            auto map = Current();
            LUA->CreateTable();
            if ( !map ) return 1;
            for ( size_t i = 0; i < map->portals.size(); i++ )
            {
                const auto& p = map->portals[ i ];
                LUA->PushNumber( double( i + 1 ) );
                LUA->CreateTable();
                LUA->PushNumber( p.a + 1 ); LUA->SetField( -2, "a" );
                LUA->PushNumber( p.b + 1 ); LUA->SetField( -2, "b" );
                PushVec( LUA, p.center ); LUA->SetField( -2, "center" );
                PushVec( LUA, p.normal ); LUA->SetField( -2, "normal" );
                PushVec( LUA, p.axisU ); LUA->SetField( -2, "u" );
                PushVec( LUA, p.axisV ); LUA->SetField( -2, "v" );
                LUA->PushNumber( p.width ); LUA->SetField( -2, "width" );
                LUA->PushNumber( p.height ); LUA->SetField( -2, "height" );
                LUA->PushNumber( p.area ); LUA->SetField( -2, "area" );
                if ( p.door >= 0 && size_t( p.door ) < map->doors.size() )
                {
                    LUA->PushNumber( map->doors[ size_t( p.door ) ].entIndex ); LUA->SetField( -2, "door" );
                    LUA->PushString( map->doors[ size_t( p.door ) ].classname.c_str() ); LUA->SetField( -2, "doorClass" );
                }
                if ( p.doors.size() > 1 ) { LUA->PushNumber( double( p.doors.size() ) ); LUA->SetField( -2, "leaves" ); }
                if ( p.a >= 0 && p.b >= 0 && size_t( p.a ) < map->regions.size() && size_t( p.b ) < map->regions.size() )
                {
                    const int sa = map->regions[ size_t( p.a ) ].space;
                    LUA->PushBool( sa >= 0 && sa == map->regions[ size_t( p.b ) ].space ); LUA->SetField( -2, "joint" );
                }
                LUA->SetTable( -3 );
            }
            return 1;
        }

        LUA_FUNCTION( SoundMapRegionAt )
        {
            auto map = Current();
            if ( !map ) { LUA->PushNil(); return 1; }
            const int r = map->RegionAt( { float( LUA->CheckNumber( 1 ) ), float( LUA->CheckNumber( 2 ) ), float( LUA->CheckNumber( 3 ) ) } );
            if ( r < 0 ) LUA->PushNil();
            else LUA->PushNumber( r + 1 );
            return 1;
        }

        LUA_FUNCTION( SoundMapClear )
        {
            (void)LUA;
            ShutdownSoundMap();
            return 0;
        }

        // pbs.SoundMapDoors() -> { { ent, class, mins, maxs, linked }, ... } (nil without a map): the doors,
        // windows and breakables of the map, by their index in it (1-based); linked: in a doorway.
        LUA_FUNCTION( SoundMapDoors )
        {
            auto map = Current();
            if ( !map ) { LUA->PushNil(); return 1; }
            std::vector<uint8_t> linked( map->doors.size(), 0 );
            for ( const auto& p : map->portals )
                for ( int d : p.doors )
                    if ( d >= 0 && size_t( d ) < linked.size() ) linked[ size_t( d ) ] = 1;
            LUA->CreateTable();
            for ( size_t i = 0; i < map->doors.size(); i++ )
            {
                const soundmap::Door& d = map->doors[ i ];
                LUA->PushNumber( double( i + 1 ) );
                LUA->CreateTable();
                LUA->PushNumber( d.entIndex ); LUA->SetField( -2, "ent" );
                LUA->PushString( d.classname.c_str() ); LUA->SetField( -2, "class" );
                PushVec( LUA, d.mins ); LUA->SetField( -2, "mins" );
                PushVec( LUA, d.maxs ); LUA->SetField( -2, "maxs" );
                LUA->PushBool( linked[ i ] != 0 ); LUA->SetField( -2, "linked" );
                LUA->SetTable( -3 );
            }
            return 1;
        }

        // pbs.SoundMapSetDoor( index, open ): a door of the map (1-based) is open (1), shut (0) or
        // in between; sound through its portal follows.
        LUA_FUNCTION( SoundMapSetDoor )
        {
            const int index = int( LUA->CheckNumber( 1 ) ) - 1;
            const float open = float( LUA->CheckNumber( 2 ) );
            Sync();
            if ( g_source.setDoor && index >= 0 ) g_source.setDoor( index, std::clamp( open, 0.0f, 1.0f ) );
            return 0;
        }
    }

    void SetSoundMapSource( const SoundMapSource& source ) { g_source = source; }

    std::shared_ptr<const soundmap::SoundMap> CurrentSoundMap() { return Current(); }

    void ShutdownSoundMap()
    {
        Join();
        {
            std::lock_guard<std::mutex> lock( g_sm.mutex );
            g_sm.map.reset();
            g_sm.generation++;
            g_sm.step.clear();
            g_sm.error.clear();
            g_sm.phase = 0;
            g_sm.progress = 0.0f;
            g_sm.estimateDone = false;
        }
        Sync();
    }

    void RegisterSoundMapFunctions( ILuaBase* LUA )
    {
        struct Entry { const char* name; CFunc fn; };
        const Entry functions[] = {
            { "SoundMapBake", SoundMapBake }, { "SoundMapStatus", SoundMapStatus }, { "SoundMapCancel", SoundMapCancel }, { "SoundMapLoad", SoundMapLoad },
            { "SoundMapInfo", SoundMapInfo }, { "SoundMapRegions", SoundMapRegions }, { "SoundMapPortals", SoundMapPortals }, { "SoundMapRegionAt", SoundMapRegionAt },
            { "SoundMapClear", SoundMapClear }, { "SoundMapDoors", SoundMapDoors }, { "SoundMapSetDoor", SoundMapSetDoor },
            { "SoundMapShared", SoundMapShared }, { "SoundMapEstimate", SoundMapEstimate }, { "SoundMapEstimateResult", SoundMapEstimateResult },
            { "SoundMapMemory", SoundMapMemory },
        };
        for ( const Entry& e : functions )
        {
            LUA->PushCFunction( e.fn );
            LUA->SetField( -2, e.name );
        }
    }
}
