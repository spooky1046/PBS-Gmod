#pragma once

// Round 13 (the 669 ms frame at the end of a bake): what runs on the GAME thread when a finished
// bake, a saved file or the host's bake becomes the sound map in use, step by step.
//   pbs_soundmap_tests handover <bsp> [voxel] [rays]   a real map: baked once in pbs_baker.exe (the
//                                                      file is kept next to the BSP), then each step
//                                                      timed, as beta5 ran it and now
//   pbs_soundmap_tests handover                        the offline test (TestHandover, also in the full run)
//   pbs_soundmap_tests contention [seconds]            the bake worker's lock against a busy PC
// Included by soundmap_tests.cpp after bake_process_tests.h (Check, Fmt, bakeprocess helpers).

#include "soundmap/handover.h"

#include <functional>

namespace handover
{
    using Clock = std::chrono::steady_clock;
    inline double Ms( Clock::time_point t0 ) { return std::chrono::duration<double, std::milli>( Clock::now() - t0 ).count(); }

    // The best of a few runs of `fn` (ms): the step's own cost, without the first run's page faults.
    inline double Best( int runs, const std::function<void()>& fn )
    {
        double best = 1e30;
        for ( int i = 0; i < runs; i++ )
        {
            const auto t0 = Clock::now();
            fn();
            best = std::min( best, Ms( t0 ) );
        }
        return best;
    }

    // The doors of a map file as sv_doors.lua would list them (brush doors at their spawn pose; prop
    // doors are entities the BSP keeps elsewhere and are left out here).
    inline std::vector<Door> MapDoors( const geo::Bsp& bsp )
    {
        static const char* const kClasses[] = { "func_door", "func_door_rotating", "func_movelinear", "func_breakable", "func_breakable_surf",
                                               "func_wall_toggle", "func_physbox", "func_tracktrain", "func_train" };
        std::vector<Door> doors;
        int id = 1000;
        for ( const auto& e : bsp.brushEntities )
        {
            if ( e.model <= 0 || size_t( e.model ) >= bsp.models.size() ) continue;
            bool listed = false;
            for ( const char* c : kClasses ) listed = listed || e.classname == c;
            if ( !listed ) continue;
            Door d;
            d.entIndex = id++;
            d.classname = e.classname;
            d.mins = bsp.models[ size_t( e.model ) ].mins + e.origin;
            d.maxs = bsp.models[ size_t( e.model ) ].maxs + e.origin;
            doors.push_back( d );
        }
        return doors;
    }

    // What the Lua side builds from a map when it changes (cl_soundmap.lua Refresh: SoundMapRegions,
    // SoundMapPortals, SoundMapInfo, SoundMapDoors; LinkDoors): Lua C API calls, counted from
    // soundmap_bindings.cpp (a table, a push, a set field: one each).
    inline uint64_t RegionCalls( const Region& r ) { return 51 + 3 * r.portals.size(); }
    inline uint64_t PortalCalls( const Portal& p ) { return 47 + ( p.door >= 0 ? 4 : 0 ) + ( p.doors.size() > 1 ? 2 : 0 ); }
    inline uint64_t LuaCalls( const SoundMap& m )
    {
        uint64_t n = 0;
        for ( const Region& r : m.regions ) n += RegionCalls( r );
        for ( const Portal& p : m.portals ) n += PortalCalls( p );
        n += 18 * m.doors.size() + 60;
        return n;
    }
    // Round 13 (cl_soundmap.lua FetchStep): rooms and portals come in parts of 64, as many parts a
    // frame as fit in a millisecond. The most calls one part takes.
    constexpr int kLuaPart = 64;
    inline uint64_t LuaPartCalls( const SoundMap& m )
    {
        uint64_t most = 0;
        for ( size_t i = 0; i < m.regions.size(); i += kLuaPart )
        {
            uint64_t n = 0;
            for ( size_t k = i; k < std::min( m.regions.size(), i + kLuaPart ); k++ ) n += RegionCalls( m.regions[ k ] );
            most = std::max( most, n );
        }
        for ( size_t i = 0; i < m.portals.size(); i += kLuaPart )
        {
            uint64_t n = 0;
            for ( size_t k = i; k < std::min( m.portals.size(), i + kLuaPart ); k++ ) n += PortalCalls( m.portals[ k ] );
            most = std::max( most, n );
        }
        return most;
    }

    // The game thread taking a map over (Engine::SetSoundMap, on an engine with no device), as beta5
    // did it (the engine builds the Propagator) and now (it comes built from the load's worker):
    // the first map, and a map replacing it (the old one freed here: nothing else holds it).
    struct Handover { double oldFirst = 0, oldReplace = 0, newFirst = 0, newReplace = 0; };
    inline Handover TimeHandover( const std::function<ReadyMap()>& load )
    {
        Handover h;
        Engine engine;
        EngineConfig config;
        config.openDevice = false;
        std::string error;
        if ( !engine.Init( config, error ) ) { std::printf( "    engine init failed: %s\n", error.c_str() ); return h; }
        for ( int now = 0; now < 2; now++ )
        {
            ReadyMap a = load(), b = load();
            auto t0 = Clock::now();
            engine.SetSoundMap( a.map, now ? a.propagator : nullptr );
            ( now ? h.newFirst : h.oldFirst ) = Ms( t0 );
            a = ReadyMap{};
            t0 = Clock::now();
            engine.SetSoundMap( b.map, now ? b.propagator : nullptr );
            ( now ? h.newReplace : h.oldReplace ) = Ms( t0 );
            b = ReadyMap{};
            engine.SetSoundMap( nullptr );
        }
        engine.Shutdown();
        return h;
    }

    // A big map made by hand (no bake): cols x rows rooms of room x room x height cubes of 16 units,
    // walls a cube thick, each room joined to the next on x by two doorways and on y by one, a door
    // in the first doorway; every ductEvery-th room a duct (its Propagator works out a chamfer field
    // per opening over its cubes, the costly part of building one).
    inline std::shared_ptr<SoundMap> BigMap( int cols, int rows, int room, int height, int ductEvery )
    {
        auto m = std::make_shared<SoundMap>();
        const float v = 16.0f, vm = v * kMetresPerUnit;
        const int pitch = room + 1;
        m->Allocate( v, { 0, 0, 0 }, cols * pitch + 1, rows * pitch + 1, height + 2 );
        m->regions.resize( size_t( cols ) * size_t( rows ) );
        auto id = [ & ]( int c, int r ) { return r * cols + c; };
        uint64_t air = 0;
        for ( int r = 0; r < rows; r++ )
            for ( int c = 0; c < cols; c++ )
            {
                const int x0 = c * pitch + 1, y0 = r * pitch + 1, z0 = 1, i = id( c, r );
                for ( int z = z0; z < z0 + height; z++ )
                    for ( int y = y0; y < y0 + room; y++ )
                        for ( int x = x0; x < x0 + room; x++ ) m->SetVoxelRegion( x, y, z, uint16_t( i + 1 ) );
                Region& g = m->regions[ size_t( i ) ];
                g.mins = { x0 * v, y0 * v, z0 * v };
                g.maxs = { ( x0 + room ) * v, ( y0 + room ) * v, ( z0 + height ) * v };
                g.centroid = ( g.mins + g.maxs ) * 0.5f;
                g.voxels = uint32_t( room * room * height );
                g.volume = float( g.voxels ) * vm * vm * vm;
                g.surface = 2.0f * float( room * room + 2 * room * height ) * vm * vm;
                for ( int b = 0; b < 3; b++ ) { g.absorption[ b ] = 0.1f; g.reverbTime[ b ] = 0.161f * g.volume / ( g.surface * 0.1f ); }
                g.meanFreePath = 4.0f * g.volume / g.surface;
                g.peak = room * v * 0.5f;
                g.space = i;
                g.indoor = true;
                if ( ductEvery > 0 && i % ductEvery == ductEvery / 2 )
                {
                    g.duct = true;
                    g.crossSection = float( room * height ) * vm * vm;
                    g.length = room * vm;
                }
                air += g.voxels;
            }
        // Doorways: the wall's cubes in them are the first room's air.
        auto doorway = [ & ]( int a, int b, int axis, int wall, int u0, int width, int doorHeight )
        {
            Portal p;
            p.a = a;
            p.b = b;
            for ( int z = 1; z < 1 + doorHeight; z++ )
                for ( int u = u0; u < u0 + width; u++ )
                    if ( axis == 0 ) m->SetVoxelRegion( wall, u, z, uint16_t( a + 1 ) );
                    else m->SetVoxelRegion( u, wall, z, uint16_t( a + 1 ) );
            const float along = ( u0 + width * 0.5f ) * v, across = ( wall + 0.5f ) * v, up = ( 1 + doorHeight * 0.5f ) * v;
            p.center = axis == 0 ? Vec3{ across, along, up } : Vec3{ along, across, up };
            p.normal = axis == 0 ? Vec3{ 1, 0, 0 } : Vec3{ 0, 1, 0 };
            p.axisU = axis == 0 ? Vec3{ 0, 1, 0 } : Vec3{ 1, 0, 0 };
            p.axisV = { 0, 0, 1 };
            p.width = width * v;
            p.height = doorHeight * v;
            p.area = p.width * p.height * kMetresPerUnit * kMetresPerUnit;
            p.saddle = width * v * 0.5f;
            const int k = int( m->portals.size() );
            m->regions[ size_t( a ) ].portals.push_back( k );
            m->regions[ size_t( b ) ].portals.push_back( k );
            m->regions[ size_t( a ) ].openings += p.area;
            m->regions[ size_t( b ) ].openings += p.area;
            m->portals.push_back( p );
            air += uint64_t( width * doorHeight );
        };
        for ( int r = 0; r < rows; r++ )
            for ( int c = 0; c < cols; c++ )
            {
                const int x0 = c * pitch + 1, y0 = r * pitch + 1;
                if ( c + 1 < cols )
                {
                    doorway( id( c, r ), id( c + 1, r ), 0, x0 + room, y0 + 2, 3, 6 );
                    doorway( id( c, r ), id( c + 1, r ), 0, x0 + room, y0 + room - 5, 3, 6 );
                }
                if ( r + 1 < rows ) doorway( id( c, r ), id( c, r + 1 ), 1, y0 + room, x0 + room / 2, 4, 6 );
            }
        // A door in the very first doorway (its leaf in the wall's cubes, closed pose).
        const Portal& first = m->portals[ 0 ];
        Door d;
        d.entIndex = 4242;
        d.classname = "prop_door_rotating";
        d.mins = first.center - Vec3{ v * 0.5f, first.width * 0.5f, first.height * 0.5f };
        d.maxs = first.center + Vec3{ v * 0.5f, first.width * 0.5f, first.height * 0.5f };
        m->doors.push_back( d );
        m->stats.airVoxels = air;
        m->stats.voxelSize = v;
        m->Compact();
        return m;
    }

    // Round 13: a big map is taken over by the game thread in well under 10 ms, after its load (or a
    // bake's) ran on a worker; the engine's ways are those of a Propagator of its own, doors included.
    inline void TestHandover()
    {
        std::printf( "Hand-over of a big sound map to the game thread (round 13)\n" );
        const auto tb = Clock::now();
        const std::shared_ptr<SoundMap> big = BigMap( 40, 36, 24, 12, 40 );
        const double buildMs = Ms( tb );
        const std::wstring path = bakeprocess::Scratch() + L"handover.dat";
        const cache::Key key = SoundMapKey( 0x1313 );
        std::vector<uint8_t> packed;
        big->Pack( packed );
        std::string error;
        if ( !cache::Write( path, key, packed, error ) ) { Check( false, "the test map is written: " + error ); return; }

        // beta5, all on the game thread: read, unpack, link the doors, then the engine builds the Propagator.
        auto oldLoad = [ & ]() -> ReadyMap
        {
            std::vector<uint8_t> payload;
            std::string e;
            auto m = std::make_shared<SoundMap>();
            if ( !cache::Read( path, key, payload, e ) || !m->Unpack( payload, e ) ) return {};
            m->LinkDoors();
            m->RecomputeAcoustics( {} );
            return { m, nullptr };
        };
        // Now: all of it on the load's worker, Propagator included.
        auto newLoad = [ & ]() -> ReadyMap
        {
            ReadyMap r;
            std::string e;
            LoadReady( path, key, nullptr, {}, r, e );
            return r;
        };
        double oldLoadMs = 1e30, newLoadMs = 1e30;
        ReadyMap probe;
        for ( int i = 0; i < 2; i++ )
        {
            auto t0 = Clock::now();
            oldLoad();
            oldLoadMs = std::min( oldLoadMs, Ms( t0 ) );
            t0 = Clock::now();
            probe = newLoad();
            newLoadMs = std::min( newLoadMs, Ms( t0 ) );
        }
        if ( !probe.map || !probe.propagator ) { Check( false, "the test map loads" ); return; }
        const double propagatorMs = Best( 2, [ & ] { Propagator p( *probe.map ); } );
        const Handover h = TimeHandover( newLoad );
        std::printf( "    %zu rooms (%d ducts), %zu portals, %.1f M air cubes, grid %.1f MB, file %.2f MB (made in %.0f ms)\n", probe.map->regions.size(),
            int( std::count_if( probe.map->regions.begin(), probe.map->regions.end(), []( const Region& r ) { return r.duct; } ) ), probe.map->portals.size(),
            double( probe.map->stats.airVoxels ) / 1e6, double( probe.map->MemoryBytes() ) / 1048576.0, double( packed.size() ) / 1048576.0, buildMs );
        std::printf( "    beta5 on the game thread: load %.1f ms + the engine taking it %.1f ms (its Propagator %.1f ms)\n", oldLoadMs, h.oldFirst, propagatorMs );
        std::printf( "    now: the load's worker %.1f ms; the game thread %.2f ms (replacing a map %.2f ms)\n", newLoadMs, h.newFirst, h.newReplace );
        Check( oldLoadMs + h.oldFirst > 10.0, Fmt( "the test map is big enough to matter: beta5 took it over in %.0f ms on the game thread", oldLoadMs + h.oldFirst ) );
        Check( h.newFirst < 10.0 && h.newReplace < 10.0, Fmt( "now the game thread takes it over in %.2f ms, and replacing a map in %.2f ms (under 10 ms)", h.newFirst, h.newReplace ) );
        Check( probe.map->stats.doorsLinked == 1 && !probe.map->portals[ 0 ].doors.empty(), "the door is linked to its doorway at load" );

        // The engine's ways are those of a Propagator of its own (copied, not built): door open, then shut.
        Engine engine;
        EngineConfig config;
        config.openDevice = false;
        if ( !engine.Init( config, error ) ) { Check( false, "engine init: " + error ); return; }
        engine.SetSoundMap( probe.map, probe.propagator );
        const SoundMap& m = *probe.map;
        const Vec3 pairs[][ 2 ] = { { m.regions[ 0 ].centroid, m.regions[ 1 ].centroid }, { m.regions[ 0 ].centroid, m.regions[ 41 ].centroid },
                                    { m.regions[ 20 ].centroid, m.regions[ 20 ].centroid + Vec3{ 0, 0, 40 } }, { m.regions[ 100 ].centroid, m.regions[ 500 ].centroid } };
        auto same = [ & ]( const Propagator& own, const char* what )
        {
            bool ok = true;
            for ( const auto& pq : pairs )
            {
                const Propagation a = engine.Travel( pq[ 0 ], pq[ 1 ] ), b = own.Compute( pq[ 0 ], pq[ 1 ] );
                ok = ok && a.valid == b.valid && a.wayCount == b.wayCount && a.sourceRegion == b.sourceRegion && a.listenerRegion == b.listenerRegion;
                for ( int w = 0; ok && w < a.wayCount; w++ )
                    for ( int k = 0; k < 3; k++ ) ok = ok && a.ways[ w ].loss[ k ] == b.ways[ w ].loss[ k ] && a.ways[ w ].length == b.ways[ w ].length;
                for ( int k = 0; ok && k < 3; k++ ) ok = ok && a.reverberant[ k ] == b.reverberant[ k ];
            }
            Check( ok, Fmt( "the engine's ways and echoes are those of a Propagator of its own (%s)", what ) );
        };
        Propagator own( m );
        same( own, "door open" );
        // The way in by the door's doorway (portal 0; the rooms have a second doorway beside it).
        auto via = []( const Propagation& p, int portal ) -> const Way*
        {
            for ( int w = 0; w < p.wayCount; w++ )
                if ( p.ways[ w ].entry == portal ) return &p.ways[ w ];
            return nullptr;
        };
        const Propagation before = engine.Travel( pairs[ 0 ][ 0 ], pairs[ 0 ][ 1 ] );
        engine.SetDoorOpen( 0, 0.0f );
        own.SetDoorOpen( 0, 0.0f );
        same( own, "door shut" );
        const Propagation after = engine.Travel( pairs[ 0 ][ 0 ], pairs[ 0 ][ 1 ] );
        const Way* open = via( before, 0 );
        const Way* shut = via( after, 0 );
        Check( open && after.wayCount > 0 && ( !shut || shut->loss[ 1 ] > open->loss[ 1 ] + 10.0f ),
            Fmt( "shutting the door works on the engine's copy: the way through its doorway %.1f dB -> %s", open ? open->loss[ 1 ] : -1.0f,
                 shut ? Fmt( "%.1f dB", shut->loss[ 1 ] ).c_str() : "gone (the other doorway's is the way)" ) );
        engine.Shutdown();
        DeleteFileW( path.c_str() );
    }

    // pbs_soundmap_tests contention [seconds]: can the bake's worker (background mode, lowest
    // priority, EcoQoS, as soundmap_bindings.cpp runs it) hold the game thread up through the lock
    // they share (the status the game reads every frame) when every core is busy? A stand-in game
    // thread locks it once a frame and works 4 ms; the worker sets its step under the lock and
    // allocates and touches memory as a load does; the other cores run busy threads at normal
    // priority. Worst frames with a blocking lock and with a try-lock.
    inline int ContentionMode( double seconds )
    {
        auto work = []( uint64_t n ) { volatile double x = 1.0; for ( uint64_t i = 0; i < n; i++ ) x = x * 1.0000001 + 1e-9; return double( x ); };
        uint64_t perMs = 100000;
        {
            const auto t0 = Clock::now();
            work( perMs );
            perMs = uint64_t( double( perMs ) / std::max( 0.001, Ms( t0 ) ) );
        }
        const int cores = int( std::max( 2u, std::thread::hardware_concurrency() ) );
        for ( int mode = 0; mode < 2; mode++ )
        {
            std::mutex mutex;
            std::string step = "starting";
            std::atomic<bool> stop{ false };
            std::vector<std::thread> busy;
            for ( int i = 0; i < cores; i++ ) busy.emplace_back( [ & ] { while ( !stop ) work( perMs ); } );
            std::thread worker( [ & ]()
            {
                SetThreadPriority( GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN );
                SetThreadPriority( GetCurrentThread(), THREAD_PRIORITY_LOWEST );
                THREAD_POWER_THROTTLING_STATE eco{};
                eco.Version = THREAD_POWER_THROTTLING_CURRENT_VERSION;
                eco.ControlMask = THREAD_POWER_THROTTLING_EXECUTION_SPEED;
                eco.StateMask = THREAD_POWER_THROTTLING_EXECUTION_SPEED;
                SetThreadInformation( GetCurrentThread(), ThreadPowerThrottling, &eco, sizeof( eco ) );
                int k = 0;
                while ( !stop )
                {
                    {
                        // As setStep does: only the step's text under the lock.
                        std::lock_guard<std::mutex> lock( mutex );
                        step = ( k++ & 1 ) ? "loading the sound map file" : "unpacking the rooms and portals";
                    }
                    std::vector<uint8_t> block( size_t( 4 ) << 20 );   // a load's allocations, touched
                    for ( size_t i = 0; i < block.size(); i += 4096 ) block[ i ] = uint8_t( i );
                    work( perMs / 2 );
                }
            } );
            std::vector<double> frames;
            const auto start = Clock::now();
            std::string seen;
            while ( Ms( start ) < seconds * 1000.0 )
            {
                const auto f0 = Clock::now();
                if ( mode == 0 )
                {
                    std::lock_guard<std::mutex> lock( mutex );
                    seen = step;
                }
                else if ( mutex.try_lock() )
                {
                    seen = step;
                    mutex.unlock();
                }
                work( perMs * 4 );
                frames.push_back( Ms( f0 ) );
            }
            stop = true;
            worker.join();
            for ( auto& t : busy ) t.join();
            std::sort( frames.begin(), frames.end() );
            std::printf( "  %s, %d busy threads: %zu frames, median %.2f ms, 99.9 %% %.2f, worst %.2f\n", mode == 0 ? "lock every frame" : "try-lock every frame", cores, frames.size(),
                frames[ frames.size() / 2 ], frames[ std::min( frames.size() - 1, size_t( double( frames.size() ) * 0.999 ) ) ], frames.back() );
        }
        return 0;
    }

    inline int HandoverMode( const std::string& path, float voxel, int rays )
    {
        geo::Bsp bsp;
        geo::World world;
        std::vector<AcousticMaterial> materials;
        std::vector<Vec3> seeds;
        if ( !bakeprocess::LoadWorld( path, bsp, world, materials, seeds ) ) return 2;
        const std::vector<Door> doors = MapDoors( bsp );
        const cache::Key key = SoundMapKey( 0x13 );
        const std::string name = path + Fmt( ".v%.0f_r%d.dat", voxel, rays );
        const std::wstring file( name.begin(), name.end() );
        if ( GetFileAttributesW( file.c_str() ) == INVALID_FILE_ATTRIBUTES )
        {
            // Bake it as the game does: Accurate (gap rescue, ray reverb), in pbs_baker.exe.
            BakeJob job;
            job.input = bakeprocess::MapInput( bsp, world, materials, seeds, voxel );
            job.input.settings.gapRescue = true;
            job.input.reverbRays = rays;
            job.input.doors = doors;
            for ( const Vec3& p : bsp.teleports ) job.input.teleports.push_back( p + Vec3{ 0, 0, 16 } );
            job.input.skyCameras = bsp.skyCameras;
            job.input.areaPortals = bsp.areaPortals;
            job.key = key;
            job.record.quality = 2;
            job.record.voxelAsked = voxel;
            job.record.options = kOptionGapRescue | ( rays > 0 ? kOptionRayReverb : 0u );
            job.threads = 4;
            const std::wstring jobPath = file + L".job", statusPath = file + L".status";
            std::string error;
            std::atomic<bool> cancel{ false };
            BakeProcessStatus last;
            const auto t0 = Clock::now();
            std::printf( "baking %s at %.0f units (%d rays) in pbs_baker.exe...\n", path.c_str(), voxel, rays );
            if ( !WriteBakeJob( jobPath, job, error ) ) { std::printf( "job: %s\n", error.c_str() ); return 1; }
            const BakerResult r = RunBaker( bakeprocess::ExeDir() + L"pbs_baker.exe", jobPath, file, statusPath, cancel, nullptr, last, error );
            DeleteFileW( jobPath.c_str() );
            DeleteFileW( statusPath.c_str() );
            if ( r != BakerResult::Done ) { std::printf( "baker: %s\n", error.c_str() ); return 1; }
            std::printf( "  baked in %.1f s\n", Ms( t0 ) / 1000.0 );
        }

        // The steps of a load (pbs.SoundMapLoad, beta5: all of them on the game thread).
        std::vector<uint8_t> payload;
        std::string error;
        double readMs = Best( 3, [ & ] { cache::Read( file, key, payload, error ); } );
        if ( payload.empty() ) { std::printf( "read: %s\n", error.c_str() ); return 1; }
        auto map = std::make_shared<SoundMap>();
        double unpackMs = Best( 3, [ & ] { map = std::make_shared<SoundMap>(); map->Unpack( payload, error ); } );
        map->doors = doors;
        double linkMs = Best( 3, [ & ] { map->LinkDoors(); } );
        std::vector<BakedMaterial> now;
        for ( const AcousticMaterial& mat : materials )
        {
            BakedMaterial b;
            b.name = mat.name;
            for ( int k = 0; k < 3; k++ ) b.absorption[ k ] = mat.absorption[ k ];
            now.push_back( b );
        }
        double recomputeMs = Best( 3, [ & ] { map->RecomputeAcoustics( now ); } );

        // The engine taking it (Engine::SetSoundMap), and in it the Propagator (with its duct paths).
        int ducts = 0;
        uint64_t ductVoxels = 0;
        for ( const Region& r : map->regions )
            if ( r.duct ) { ducts++; ductVoxels += r.voxels; }
        double propMs = Best( 3, [ & ] { Propagator p( *map ); } );
        auto plain = std::make_shared<SoundMap>( *map );
        for ( Region& r : plain->regions ) r.duct = false;
        double propNoDuctMs = Best( 3, [ & ] { Propagator p( *plain ); } );
        plain.reset();
        Propagator built( *map );
        double copyMs = Best( 3, [ & ] { Propagator p( built ); } );
        double destroyPropMs = 1e30;
        for ( int i = 0; i < 3; i++ )
        {
            auto p = std::make_unique<Propagator>( built );
            const auto t0 = Clock::now();
            p.reset();
            destroyPropMs = std::min( destroyPropMs, Ms( t0 ) );
        }
        double destroyMapMs = 1e30;
        for ( int i = 0; i < 2; i++ )
        {
            auto copy = std::make_unique<SoundMap>();
            std::string e2;
            copy->Unpack( payload, e2 );
            const auto t0 = Clock::now();
            copy.reset();
            destroyMapMs = std::min( destroyMapMs, Ms( t0 ) );
        }

        // The game thread's part, beta5 against now (Engine::SetSoundMap, the first map and one
        // replacing it), and the worker's whole load now.
        auto load = [ & ]() { ReadyMap r; std::string e; LoadReady( file, key, &doors, now, r, e ); return r; };
        double workerMs = 1e30;
        for ( int i = 0; i < 2; i++ ) { const auto t0 = Clock::now(); load(); workerMs = std::min( workerMs, Ms( t0 ) ); }
        const Handover h = TimeHandover( load );

        const uint64_t lua = LuaCalls( *map ), part = LuaPartCalls( *map );
        std::printf( "%s at %.0f units: %.1f M air, %zu rooms, %zu portals, %zu doors (%u linked), %d ducts (%llu voxels), grid %.1f MB, file %.1f MB\n",
            path.c_str(), map->voxel, double( map->stats.airVoxels ) / 1e6, map->regions.size(), map->portals.size(), map->doors.size(), map->stats.doorsLinked,
            ducts, (unsigned long long)ductVoxels, double( map->MemoryBytes() ) / 1048576.0, double( payload.size() ) / 1048576.0 );
        std::printf( "  load (beta5: all on the game thread; now on the load worker, %.1f ms in all):\n", workerMs );
        std::printf( "    read + check the file  %8.1f ms\n", readMs );
        std::printf( "    unpack (LZMS, grid)    %8.1f ms\n", unpackMs );
        std::printf( "    link doors             %8.1f ms\n", linkMs );
        std::printf( "    recompute acoustics    %8.1f ms\n", recomputeMs );
        std::printf( "  hand-over, game thread (after a bake, a load or the host's), beta5 -> now:\n" );
        std::printf( "    Engine::SetSoundMap    %6.2f -> %.2f ms (replacing a map: %.2f -> %.2f ms, the old one freed here)\n", h.oldFirst, h.newFirst, h.oldReplace, h.newReplace );
        std::printf( "      Propagator           %6.2f ms (%.2f without the duct paths), now built by the worker: a copy %.3f ms, freeing one %.3f ms; freeing the map %.2f ms\n",
            propMs, propNoDuctMs, copyMs, destroyPropMs, destroyMapMs );
        std::printf( "    Lua tables (Refresh)   %llu C API calls at once -> at most %llu per part of %d, parts until 1 ms a frame: [H] %.1f-%.1f ms -> %.2f-%.2f ms a part at 50-150 ns a call\n",
            (unsigned long long)lua, (unsigned long long)part, kLuaPart, double( lua ) * 50e-6, double( lua ) * 150e-6, double( part ) * 50e-6, double( part ) * 150e-6 );
        return 0;
    }
}
