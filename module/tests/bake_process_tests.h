#pragma once

// Round 12, stages C and D (the bake-process work): the file format (compact, packed, the beta4
// layout still read, appended fields), the runtime grid, reverb recomputed from the walls at load,
// the bake in pbs_baker.exe (same map as baking in the game, cancel, a job from another version),
// estimates, and two map modes for measurements:
//   pbs_soundmap_tests format <bsp> [voxel]      sizes, times and memory of the file and grid
//   pbs_soundmap_tests frametime <bsp> [voxel]   a game's frame times with no bake, a bake in the
//                                                game (worker thread) and one in pbs_baker.exe
// Included by soundmap_tests.cpp, which provides Check, Fmt, Scene and Describe.

#include "soundmap/bake_process.h"
#include "cache/cache_file.h"

#include <windows.h>

#include <barrier>

namespace bakeprocess
{
    inline std::wstring ExeDir()
    {
        wchar_t path[ MAX_PATH ] = {};
        GetModuleFileNameW( nullptr, path, MAX_PATH );
        std::wstring dir( path );
        return dir.substr( 0, dir.find_last_of( L"\\/" ) + 1 );
    }

    inline std::wstring Scratch()
    {
        wchar_t temp[ MAX_PATH ] = {};
        GetTempPathW( MAX_PATH, temp );
        // A folder of its own per process (a second test run at the same time, such as another session's,
        // must not touch this one's job and status files); removed when the process ends.
        struct Folder
        {
            std::wstring dir;
            ~Folder()
            {
                if ( dir.empty() ) return;
                WIN32_FIND_DATAW fd;
                HANDLE f = FindFirstFileW( ( dir + L"*" ).c_str(), &fd );
                if ( f != INVALID_HANDLE_VALUE )
                {
                    do { if ( !( fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ) ) DeleteFileW( ( dir + fd.cFileName ).c_str() ); } while ( FindNextFileW( f, &fd ) );
                    FindClose( f );
                }
                RemoveDirectoryW( dir.substr( 0, dir.size() - 1 ).c_str() );
            }
        };
        static Folder folder;
        if ( folder.dir.empty() )
        {
            std::wstring dir = std::wstring( temp ) + L"pbs_r12_bake_tests_" + std::to_wstring( GetCurrentProcessId() ) + L"\\";
            CreateDirectoryW( dir.c_str(), nullptr );
            folder.dir = dir;
        }
        return folder.dir;
    }

    // The beta4 writer (kFormatVersion 2), from the public grid: a file such as beta4 saved.
    inline void SerializeV2( const SoundMap& m, std::vector<uint8_t>& out )
    {
        out.clear();
        auto put = [ & ]( const auto& v ) { const auto* p = reinterpret_cast<const uint8_t*>( &v ); out.insert( out.end(), p, p + sizeof( v ) ); };
        auto vec = [ & ]( Vec3 v ) { put( v.x ); put( v.y ); put( v.z ); };
        put( uint32_t( 2 ) ); put( m.mapChecksum ); put( m.voxel ); vec( m.origin ); put( m.nx ); put( m.ny ); put( m.nz );
        put( uint32_t( m.regions.size() ) );
        for ( const Region& r : m.regions )
        {
            vec( r.mins ); vec( r.maxs ); vec( r.centroid );
            put( r.volume ); put( r.surface ); put( r.openings ); put( r.skyFraction );
            for ( float a : r.absorption ) put( a );
            for ( float t : r.reverbTime ) put( t );
            put( r.meanFreePath ); put( r.peak ); put( r.voxels ); put( uint8_t( r.outdoor ? 1 : 0 ) ); put( int32_t( r.space ) );
            put( uint32_t( r.portals.size() ) );
            for ( int p : r.portals ) put( int32_t( p ) );
        }
        put( uint32_t( m.portals.size() ) );
        for ( const Portal& p : m.portals )
        {
            put( int32_t( p.a ) ); put( int32_t( p.b ) ); vec( p.center ); vec( p.normal ); vec( p.axisU ); vec( p.axisV );
            put( p.width ); put( p.height ); put( p.area ); put( p.saddle ); put( int32_t( p.door ) );
        }
        put( uint32_t( m.doors.size() ) );
        for ( const Door& d : m.doors )
        {
            put( int32_t( d.entIndex ) ); put( uint32_t( d.classname.size() ) ); out.insert( out.end(), d.classname.begin(), d.classname.end() );
            vec( d.mins ); vec( d.maxs );
        }
        put( m.stats.voxelSize ); put( m.stats.airVoxels ); put( m.stats.solidVoxels ); put( m.stats.basins ); put( m.stats.seconds );
        const int bx = ( m.nx + 7 ) / 8, by = ( m.ny + 7 ) / 8, bz = ( m.nz + 7 ) / 8;
        std::vector<int32_t> table( size_t( bx ) * by * bz, -1 );
        std::vector<std::array<uint16_t, kBrickVoxels>> bricks;
        for ( int k = 0; k < bz; k++ )
            for ( int j = 0; j < by; j++ )
                for ( int i = 0; i < bx; i++ )
                {
                    std::array<uint16_t, kBrickVoxels> v{};
                    bool any = false;
                    for ( int z = 0; z < 8; z++ )
                        for ( int y = 0; y < 8; y++ )
                            for ( int x = 0; x < 8; x++ )
                            {
                                const uint16_t id = m.VoxelRegion( i * 8 + x, j * 8 + y, k * 8 + z );
                                v[ size_t( x + 8 * ( y + 8 * z ) ) ] = id;
                                any = any || id != 0;
                            }
                    if ( !any ) continue;
                    table[ size_t( i ) + size_t( bx ) * ( size_t( j ) + size_t( by ) * size_t( k ) ) ] = int32_t( bricks.size() );
                    bricks.push_back( v );
                }
        put( uint32_t( table.size() ) );
        for ( int32_t t : table ) put( t );
        put( uint32_t( bricks.size() ) );
        for ( const auto& v : bricks )
        {
            std::vector<std::pair<uint16_t, uint16_t>> runs;
            for ( int a = 0; a < kBrickVoxels; )
            {
                int b = a;
                while ( b < kBrickVoxels && v[ size_t( b ) ] == v[ size_t( a ) ] ) b++;
                runs.push_back( { v[ size_t( a ) ], uint16_t( b - a ) } );
                a = b;
            }
            put( uint16_t( runs.size() ) );
            for ( const auto& [ value, length ] : runs ) { put( value ); put( length ); }
        }
    }

    // Every voxel of two maps' grids the same (and the same size).
    inline bool SameGrid( const SoundMap& a, const SoundMap& b )
    {
        if ( a.nx != b.nx || a.ny != b.ny || a.nz != b.nz || a.voxel != b.voxel ) return false;
        for ( int z = 0; z < a.nz; z++ )
            for ( int y = 0; y < a.ny; y++ )
                for ( int x = 0; x < a.nx; x++ )
                    if ( a.VoxelRegion( x, y, z ) != b.VoxelRegion( x, y, z ) ) return false;
        return true;
    }

    // The map's bytes without what differs between two bakes of the same input (their timing).
    inline std::vector<uint8_t> Timeless( SoundMap m )
    {
        m.stats.seconds = 0.0;
        for ( double& s : m.stats.phaseSeconds ) s = 0.0;
        m.stats.processPeakBytes = 0;
        std::vector<uint8_t> bytes;
        m.Serialize( bytes );
        return bytes;
    }

    // Two rooms with a doorway and its door (as TestBakeFileChecks), concrete.
    inline void TwoRooms( Scene& s )
    {
        s.Shell( { 0, 0, 0 }, { 816, 400, 144 } );
        s.Add( { 400, 0, 0 }, { 416, 180, 144 } );
        s.Add( { 400, 228, 0 }, { 416, 400, 144 } );
        s.Add( { 400, 180, 96 }, { 416, 228, 144 } );
        s.Finish();
    }

    inline BakeInput InputFor( Scene& s, std::vector<Vec3> seeds, std::vector<Door> doors, float voxel )
    {
        BakeInput in;
        in.world = s.world.get();
        in.materials = s.materials;
        in.seeds = std::move( seeds );
        in.doors = std::move( doors );
        in.settings.voxel = voxel;
        return in;
    }

    inline void TestFileFormat()
    {
        std::puts( "sound map files (round 12, B5/B6)" );
        Scene s;
        TwoRooms( s );
        SoundMap m;
        std::string error;
        const bool baked = soundmap::Bake( InputFor( s, { { 200, 200, 64 } }, { Door{ 42, "prop_door_rotating", { 398, 178, 0 }, { 418, 230, 96 } } }, 16.0f ), m, error );
        m.mapChecksum = 1234;
        m.record.geometryVersion = soundmap::kBakeVersion;
        m.record.quality = soundmap::kQualityAccurate;
        m.record.voxelAsked = 16.0f;
        SoundMap full = m;   // before compacting

        // The grid: compacting keeps every voxel and frees the bricks of one room (a hall, mostly
        // whole bricks of air).
        {
            Scene h;
            h.Shell( { 0, 0, 0 }, { 3000, 2000, 500 } );
            h.Finish();
            SoundMap hall;
            soundmap::Bake( InputFor( h, { { 1500, 1000, 64 } }, {}, 16.0f ), hall, error );
            SoundMap hallFull = hall;
            const uint64_t before = hall.MemoryBytes();
            hall.Compact();
            const uint64_t after = hall.MemoryBytes();
            const bool same = SameGrid( hallFull, hall );
            Check( baked && same && after * 3 < before * 2, Fmt( "compacting keeps every voxel of a 76 x 51 x 13 m hall (%s); its grid %.0f KB -> %.0f KB", same ? "all the same" : "SOME DIFFER",
                                                                double( before ) / 1024.0, double( after ) / 1024.0 ) );
        }
        m.Compact();
        Check( SameGrid( full, m ), "and of the two rooms" );

        // The new layout, then packed: everything comes back.
        std::vector<uint8_t> raw, packed;
        m.Serialize( raw );
        m.Pack( packed );
        SoundMap back, unpacked;
        std::string e1, e2;
        const bool read = back.Deserialize( raw, e1 ), read2 = unpacked.Unpack( packed, e2 );
        bool same = read && read2 && back.regions.size() == m.regions.size() && back.portals.size() == m.portals.size() && SameGrid( back, m ) && SameGrid( unpacked, m );
        for ( size_t i = 0; same && i < m.regions.size(); i++ )
            same = back.regions[ i ].reverbTime[ 1 ] == m.regions[ i ].reverbTime[ 1 ] && back.regions[ i ].wallFaces == m.regions[ i ].wallFaces && back.regions[ i ].space == m.regions[ i ].space;
        same = same && back.record.quality == soundmap::kQualityAccurate && back.record.voxelAsked == 16.0f && back.materials.size() == m.materials.size() && Timeless( back ) == Timeless( m );
        Check( same, Fmt( "a bake comes back whole from its file: rooms, walls by material, record (%zu bytes, packed %zu)%s%s", raw.size(), packed.size(), e1.c_str(), e2.c_str() ) );

        // A beta4 file still loads (and counts as geometry 4, so it is stale only when that changes).
        std::vector<uint8_t> v2;
        SerializeV2( m, v2 );
        SoundMap old;
        std::string e3;
        const bool legacy = old.Unpack( v2, e3 );
        Check( legacy && SameGrid( old, m ) && old.regions.size() == m.regions.size() && old.record.geometryVersion == 4 && old.materials.empty(),
               Fmt( "a beta4 file (%zu bytes) still loads, every voxel the same, as geometry version 4%s", v2.size(), e3.c_str() ) );

        // A record written by a newer PBS (longer: a field appended) still reads.
        {
            std::vector<uint8_t> longer = raw;
            // The header record is the first after magic and layout: grow it by 4 bytes of a "new field".
            uint32_t n = 0;
            std::memcpy( &n, longer.data() + 8, 4 );
            const uint32_t grown = n + 4;
            std::memcpy( longer.data() + 8, &grown, 4 );
            const uint32_t extra = 0xDEADBEEF;
            longer.insert( longer.begin() + 12 + n, reinterpret_cast<const uint8_t*>( &extra ), reinterpret_cast<const uint8_t*>( &extra ) + 4 );
            SoundMap newer;
            std::string e4;
            Check( newer.Deserialize( longer, e4 ) && SameGrid( newer, m ), "a record with a field added later is read, the field skipped" + e4 );
        }

        // Damaged packed files never load wrong data (the checks behind them are those of the raw file).
        // The map without its timings: they are packed too, and differ from run to run.
        std::vector<uint8_t> steady;
        {
            SoundMap untimed = m;
            untimed.stats.seconds = 0.0;
            for ( double& t : untimed.stats.phaseSeconds ) t = 0.0;
            untimed.stats.peakBytes = untimed.stats.processPeakBytes = 0;
            untimed.Pack( steady );
        }
        std::mt19937 rng( 12 );
        int loaded = 0;
        for ( int round = 0; round < 400; round++ )
        {
            std::vector<uint8_t> b = steady;
            b[ rng() % b.size() ] = uint8_t( rng() );
            SoundMap x;
            std::string e;
            if ( !x.Unpack( b, e ) ) continue;
            loaded++;
            x.LinkDoors();
            Propagator prop( x );
            (void)prop.Compute( { 100, 100, 50 }, { 700, 60, 64 } );
        }
        Check( true, Fmt( "400 damaged packed files: %d loaded, none read past an array", loaded ) );
        // A packed header that claims a huge size is refused before anything is allocated.
        {
            std::vector<uint8_t> b = packed;
            const uint64_t huge = 1ull << 40;
            std::memcpy( b.data() + 8, &huge, 8 );
            SoundMap x;
            std::string e;
            const bool refused = !x.Unpack( b, e );
            Check( refused, "a packed file claiming 1 TB is refused (" + e + ")" );
        }
    }

    inline void TestRecomputeAcoustics()
    {
        std::puts( "reverb from the walls at load (round 12, B6)" );
        auto bake = []( float alpha, SoundMap& out )
        {
            Scene s( alpha );
            s.Shell( { 0, 0, 0 }, { 384, 312, 168 } );
            s.Finish();
            std::string error;
            return soundmap::Bake( InputFor( s, { { 200, 150, 64 } }, {}, 16.0f ), out, error );
        };
        SoundMap soft, hard;
        const bool ok = bake( 0.03f, hard ) && bake( 0.3f, soft );
        SoundMap moved = hard;
        std::vector<BakedMaterial> now( 1 );
        now[ 0 ].name = "concrete";
        for ( float& a : now[ 0 ].absorption ) a = 0.3f;
        const bool changed = moved.RecomputeAcoustics( now );
        const bool again = moved.RecomputeAcoustics( now );
        const float want = ok ? soft.regions[ 0 ].reverbTime[ 1 ] : 0.0f, got = moved.regions.empty() ? 0.0f : moved.regions[ 0 ].reverbTime[ 1 ], was = hard.regions.empty() ? 0.0f : hard.regions[ 0 ].reverbTime[ 1 ];
        Check( ok && changed && !again && std::fabs( got - want ) <= 0.02f * want && std::fabs( moved.regions[ 0 ].absorption[ 1 ] - 0.3f ) < 1e-3f,
               Fmt( "concrete from 0.03 to 0.3 absorption at load: the room rings %.2f s (was %.2f; baked at 0.3: %.2f), a second time changes nothing", got, was, want ) );
        // One baked before beta14 had the air of 250 Hz, 1 kHz and 4 kHz in it: put right at load.
        SoundMap old = hard;
        const float oldAir[ 3 ] = { 0.0003f, 0.0011f, 0.0076f };
        for ( int b = 0; ok && b < 3; b++ ) old.regions[ 0 ].reverbTime[ b ] = 1.0f / ( 1.0f / hard.regions[ 0 ].reverbTime[ b ] - ( kAirEnergyPerMetre[ b ] - oldAir[ b ] ) * kSpeedOfSound / 13.8155f );
        old.record.acousticsVersion = 1;
        const float rang = ok ? old.regions[ 0 ].reverbTime[ 2 ] : 0.0f;
        const bool righted = old.RecomputeAcoustics( {} ), twice = old.RecomputeAcoustics( {} );
        float apart = 0.0f;
        for ( int b = 0; ok && b < 3; b++ ) apart = std::max( apart, std::fabs( old.regions[ 0 ].reverbTime[ b ] / hard.regions[ 0 ].reverbTime[ b ] - 1.0f ) );
        Check( ok && righted && !twice && apart < 0.001f, Fmt( "a bake from before beta14: its treble rang %.2f s and rings %.2f s now, as in a new bake", rang, ok ? old.regions[ 0 ].reverbTime[ 2 ] : 0.0f ) );
        // A beta4 file has no wall record: nothing to redo.
        SoundMap none = hard;
        none.materials.clear();
        Check( !none.RecomputeAcoustics( now ), "without a wall record (a beta4 file) the stored reverb stays" );
    }

    inline void TestBakerProcess()
    {
        std::puts( "the bake in pbs_baker.exe (round 12, C3)" );
        const std::wstring exe = ExeDir() + L"pbs_baker.exe", dir = Scratch();
        Scene s;
        TwoRooms( s );
        BakeJob job;
        job.input = InputFor( s, { { 200, 200, 64 } }, { Door{ 42, "prop_door_rotating", { 398, 178, 0 }, { 418, 230, 96 } } }, 16.0f );
        job.input.reverbRays = 500;   // reverb measured with rays too: the job carries it and the materials' scattering
        job.key = SoundMapKey( 777 );
        job.record.quality = soundmap::kQualityAccurate;
        job.record.voxelAsked = 16.0f;
        // In the game (the fallback), then in the baker: the same map.
        SoundMap here;
        std::string error;
        const bool bakedHere = soundmap::Bake( job.input, here, error );
        std::vector<uint8_t> payloadHere;
        soundmap::FinishForFile( here, job.key, job.record, payloadHere );
        SoundMap fromHere;
        fromHere.Unpack( payloadHere, error );

        const std::wstring jobPath = dir + L"two.job", outPath = dir + L"two.dat", statusPath = dir + L"two.status";
        DeleteFileW( outPath.c_str() );
        std::atomic<bool> cancel{ false };
        int statuses = 0;
        BakeProcessStatus last;
        const auto t0 = std::chrono::steady_clock::now();
        const bool wrote = WriteBakeJob( jobPath, job, error );
        const BakerResult result = RunBaker( exe, jobPath, outPath, statusPath, cancel, [ & ]( const BakeProcessStatus& ) { statuses++; }, last, error );
        const double seconds = std::chrono::duration<double>( std::chrono::steady_clock::now() - t0 ).count();
        std::vector<uint8_t> payload;
        SoundMap there;
        std::string e2;
        const bool read = cache::Read( outPath, job.key, payload, e2 ) && there.Unpack( payload, e2 );
        Check( bakedHere && wrote && result == BakerResult::Done && read && Timeless( there ) == Timeless( fromHere ) && there.record.quality == soundmap::kQualityAccurate,
               Fmt( "the baker's map is the game's, byte for byte (%zu rooms, %zu portals, in %.2f s with the process start; %d status updates)%s%s",
                    there.regions.size(), there.portals.size(), seconds, statuses, error.c_str(), e2.c_str() ) );
        Check( there.stats.processPeakBytes > 0 && last.peakBytes > 0, Fmt( "it reports its peak memory: %.1f MB", double( there.stats.processPeakBytes ) / 1048576.0 ) );

        // A job from another version of PBS is refused by the baker, with the reason.
        {
            std::vector<uint8_t> bytes;
            HANDLE h = CreateFileW( jobPath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr );
            LARGE_INTEGER size{};
            GetFileSizeEx( h, &size );
            bytes.resize( size_t( size.QuadPart ) );
            DWORD got = 0;
            ReadFile( h, bytes.data(), DWORD( bytes.size() ), &got, nullptr );
            CloseHandle( h );
            bytes[ 16 ] ^= 0x20;   // a letter of the PBS version string (after magic, job version and its length)
            const std::wstring badJob = dir + L"bad.job";
            h = CreateFileW( badJob.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr );
            WriteFile( h, bytes.data(), DWORD( bytes.size() ), &got, nullptr );
            CloseHandle( h );
            std::string why;
            BakeProcessStatus st;
            const BakerResult r = RunBaker( exe, badJob, dir + L"bad.dat", dir + L"bad.status", cancel, nullptr, st, why );
            Check( r == BakerResult::Failed && why.find( "another version" ) != std::string::npos, "a job from another version of PBS is refused: " + why );
            DeleteFileW( badJob.c_str() );
        }

        // Cancel: the process, at work, ends at once and writes nothing. (Not after a fixed time: on a
        // busy PC it may take half a minute to start at all.)
        {
            Scene big;
            big.Shell( { 0, 0, 0 }, { 6000, 6000, 600 } );
            big.Finish();
            BakeJob bj;
            bj.input = InputFor( big, { { 3000, 3000, 64 } }, {}, 8.0f );
            bj.input.settings.maxAirVoxels = 400000000;
            bj.key = SoundMapKey( 1 );
            const std::wstring bigJob = dir + L"big.job", bigOut = dir + L"big.dat", bigStatus = dir + L"big.status";
            DeleteFileW( bigOut.c_str() );
            WriteBakeJob( bigJob, bj, error );
            std::atomic<bool> stop{ false };
            const auto c0 = std::chrono::steady_clock::now();
            auto asked = c0;
            const auto seen = [ & ]( const BakeProcessStatus& now ) { if ( !stop && now.step != "starting" ) { asked = std::chrono::steady_clock::now(); stop = true; } };
            std::string why;
            BakeProcessStatus st;
            const BakerResult r = RunBaker( exe, bigJob, bigOut, bigStatus, stop, seen, st, why );
            const double took = std::chrono::duration<double>( std::chrono::steady_clock::now() - asked ).count(), before = std::chrono::duration<double>( asked - c0 ).count();
            Check( r == BakerResult::Cancelled && GetFileAttributesW( bigOut.c_str() ) == INVALID_FILE_ATTRIBUTES && took < 1.5,
                   Fmt( "a cancel ends the baker (in %.2f s, asked %.1f s after its start at step \"%s\"); no file is written", took, before, st.step.c_str() ) );
            DeleteFileW( bigJob.c_str() );
            DeleteFileW( bigStatus.c_str() );
        }
        // No baker: the caller is told, and bakes in the game instead (soundmap_bindings.cpp).
        {
            std::string why;
            BakeProcessStatus st;
            Check( RunBaker( dir + L"no_such_baker.exe", jobPath, outPath, statusPath, cancel, nullptr, st, why ) == BakerResult::Missing, "a missing pbs_baker.exe is reported as missing (the game then bakes on its own thread)" );
        }
        DeleteFileW( jobPath.c_str() );
        DeleteFileW( outPath.c_str() );
        DeleteFileW( statusPath.c_str() );
    }

    inline void TestEstimate()
    {
        std::puts( "bake estimates (round 12, stage C)" );
        Scene s;
        s.Shell( { 0, 0, 0 }, { 2400, 1600, 400 } );
        s.Add( { 1200, 0, 0 }, { 1216, 700, 400 } );
        s.Add( { 1200, 900, 0 }, { 1216, 1600, 400 } );
        s.Finish();
        BakeInput in = InputFor( s, { { 300, 300, 64 } }, {}, 24.0f );
        uint64_t air = 0;
        float counted = 0.0f;
        std::string error;
        const auto t0 = std::chrono::steady_clock::now();
        const bool ok = EstimateAirCount( in, air, counted, error );
        const double took = std::chrono::duration<double>( std::chrono::steady_clock::now() - t0 ).count();
        SoundMap real;
        soundmap::Bake( in, real, error );
        const double guess = AirAt( double( air ), counted, 24.0f );
        const double off = real.stats.airVoxels ? guess / double( real.stats.airVoxels ) - 1.0 : 1.0;
        Check( ok && std::fabs( off ) < 0.25, Fmt( "counted at %.0f units in %.3f s: %.0f air cubes at 24 expected, %llu baked (%+.0f %%)", counted, took, guess,
                                               (unsigned long long)real.stats.airVoxels, off * 100.0 ) );

        // The same count in the baker, which also says how much memory the map takes there: the memory
        // shown before a bake starts from it (beta9; a fixed 64 MB was far too much on small maps).
        const std::wstring exe = ExeDir() + L"pbs_baker.exe";
        if ( GetFileAttributesW( exe.c_str() ) == INVALID_FILE_ATTRIBUTES ) return;   // TestBaker says so
        const std::wstring dir = Scratch(), jobPath = dir + L"count.job", statusPath = dir + L"count.status";
        BakeJob job;
        job.estimate = true;
        job.input = in;
        job.key = SoundMapKey( 1 );
        std::atomic<bool> cancel{ false };
        BakeProcessStatus last;
        const bool ran = WriteBakeJob( jobPath, job, error ) && RunBaker( exe, jobPath, L"-", statusPath, cancel, nullptr, last, error ) == BakerResult::Done;
        // (The baker counts Ultra's zones too, and small maps with finer cells for them: beta12.)
        uint64_t zoneAir = 0;
        const bool okZones = EstimateAirCount( in, air, counted, error, &zoneAir );
        Check( ran && okZones && counted == 8.0f && last.airVoxels == air && last.zoneAirVoxels == zoneAir && zoneAir > 0 && last.loadedBytes > 500000 && last.loadedBytes <= last.peakBytes,
               Fmt( "the baker counts the same air and says what the map takes in it: %.1f MB (its peak %.1f MB)", double( last.loadedBytes ) / 1e6, double( last.peakBytes ) / 1e6 ) );
        DeleteFileW( jobPath.c_str() );
        DeleteFileW( statusPath.c_str() );
    }

    //
    // Map modes (measurements for the report).
    //
    inline bool LoadWorld( const std::string& path, geo::Bsp& bsp, geo::World& world, std::vector<AcousticMaterial>& materials, std::vector<Vec3>& seeds )
    {
        std::ifstream file( path, std::ios::binary );
        if ( !file ) { std::printf( "no %s\n", path.c_str() ); return false; }
        const std::vector<uint8_t> bytes( ( std::istreambuf_iterator<char>( file ) ), std::istreambuf_iterator<char>() );
        std::string error;
        if ( !geo::ParseBspFile( bytes, bsp, error ) ) { std::printf( "parse: %s\n", error.c_str() ); return false; }
        geo::BuildInput bi;
        bi.bsp = &bsp;
        if ( !geo::BuildWorld( bi, world, error ) ) { std::printf( "build: %s\n", error.c_str() ); return false; }
        materials.assign( 2, AcousticMaterial{} );
        materials[ 0 ].name = "concrete";
        for ( int b = 0; b < 3; b++ ) materials[ 0 ].absorption[ b ] = 0.05f;
        materials[ 1 ].name = "sky";
        for ( int b = 0; b < 3; b++ ) materials[ 1 ].absorption[ b ] = 1.0f;
        world.surfaceMaterial.assign( world.surfaces.size(), 0 );
        for ( size_t i = 0; i < world.surfaces.size(); i++ )
        {
            std::string up = world.surfaces[ i ];
            for ( char& c : up ) c = char( std::toupper( static_cast<unsigned char>( c ) ) );
            if ( up.find( "TOOLS/TOOLSSKY" ) == 0 ) world.surfaceMaterial[ i ] = 1;
        }
        for ( const Vec3& p : bsp.spawnPoints ) seeds.push_back( p + Vec3{ 0, 0, 40 } );
        for ( const auto& prop : bsp.props ) seeds.push_back( prop.origin + Vec3{ 0, 0, 16 } );
        for ( const auto& e : bsp.brushEntities )
            if ( e.model > 0 && size_t( e.model ) < bsp.models.size() )
                seeds.push_back( ( bsp.models[ size_t( e.model ) ].mins + bsp.models[ size_t( e.model ) ].maxs ) * 0.5f + e.origin );
        return true;
    }

    inline BakeInput MapInput( const geo::Bsp& bsp, const geo::World& world, const std::vector<AcousticMaterial>& materials, const std::vector<Vec3>& seeds, float voxel )
    {
        BakeInput in;
        in.world = &world;
        in.materials = materials;
        in.seeds = seeds;
        for ( const Vec3& p : bsp.spawnPoints ) in.people.push_back( p + Vec3{ 0, 0, 40 } );
        for ( const Vec3& p : bsp.teleports ) in.teleports.push_back( p + Vec3{ 0, 0, 16 } );
        in.skyCameras = bsp.skyCameras;
        in.settings.voxel = voxel;
        in.settings.maxAirVoxels = 200000000;
        return in;
    }

    // pbs_soundmap_tests format <bsp> [voxel]: the file (beta4 layout, new layout, packed), how long
    // writing and reading take, and the grid's memory before and after compacting; then the bake in
    // pbs_baker.exe (time, peak memory) and the estimate against it.
    inline int FormatMode( const std::string& path, float voxel )
    {
        geo::Bsp bsp;
        geo::World world;
        std::vector<AcousticMaterial> materials;
        std::vector<Vec3> seeds;
        if ( !LoadWorld( path, bsp, world, materials, seeds ) ) return 2;
        BakeInput in = MapInput( bsp, world, materials, seeds, voxel );
        auto now = [] { return std::chrono::steady_clock::now(); };
        auto since = []( auto t ) { return std::chrono::duration<double>( std::chrono::steady_clock::now() - t ).count(); };

        // The estimate first (as the game would, before baking).
        uint64_t estAir = 0;
        float estVoxel = 0.0f;
        std::string error;
        auto t = now();
        EstimateAirCount( in, estAir, estVoxel, error );
        const double estSeconds = since( t );

        // The bake in pbs_baker.exe.
        const std::wstring dir = Scratch(), jobPath = dir + L"map.job", outPath = dir + L"map.dat", statusPath = dir + L"map.status";
        BakeJob job;
        job.input = in;
        job.key = SoundMapKey( 5 );
        job.record.voxelAsked = voxel;
        t = now();
        WriteBakeJob( jobPath, job, error );
        const double jobSeconds = since( t );
        WIN32_FILE_ATTRIBUTE_DATA fa{};
        GetFileAttributesExW( jobPath.c_str(), GetFileExInfoStandard, &fa );
        const double jobMB = double( ( uint64_t( fa.nFileSizeHigh ) << 32 ) | fa.nFileSizeLow ) / 1048576.0;
        std::atomic<bool> cancel{ false };
        BakeProcessStatus last;
        t = now();
        const BakerResult r = RunBaker( ExeDir() + L"pbs_baker.exe", jobPath, outPath, statusPath, cancel, nullptr, last, error );
        const double processSeconds = since( t );
        std::vector<uint8_t> payload;
        SoundMap m;
        std::string e2;
        if ( r != BakerResult::Done || !cache::Read( outPath, job.key, payload, e2 ) || !m.Unpack( payload, e2 ) )
        {
            std::printf( "baker: %s %s\n", error.c_str(), e2.c_str() );
            return 1;
        }
        const double airM = double( m.stats.airVoxels ) / 1e6;
        std::printf( "%s at %.1f (asked %.1f): %.2f M air cubes, %zu rooms, %zu portals\n", path.c_str(), m.voxel, voxel, airM, m.regions.size(), m.portals.size() );
        std::printf( "  job file %.1f MB written in %.2f s; baker %.1f s (bake %.1f s), peak %.0f MB = %.1f bytes per air cube\n", jobMB, jobSeconds, processSeconds, m.stats.seconds,
                     double( m.stats.processPeakBytes ) / 1048576.0, double( m.stats.processPeakBytes ) / double( std::max<uint64_t>( 1, m.stats.airVoxels ) ) );
        std::printf( "  estimate: %.2f s, %llu air at %.1f -> %.2f M at %.1f (%+.0f %% of the bake)\n", estSeconds, (unsigned long long)estAir, estVoxel,
                     AirAt( double( estAir ), estVoxel, m.voxel ) / 1e6, m.voxel, ( AirAt( double( estAir ), estVoxel, m.voxel ) / double( std::max<uint64_t>( 1, m.stats.airVoxels ) ) - 1.0 ) * 100.0 );
        std::printf( "  rate: %.2f us per air cube (bake only), %.2f with the process\n", m.stats.seconds / double( std::max<uint64_t>( 1, m.stats.airVoxels ) ) * 1e6,
                     processSeconds / double( std::max<uint64_t>( 1, m.stats.airVoxels ) ) * 1e6 );

        // The file.
        std::vector<uint8_t> v2, raw, packed;
        SerializeV2( m, v2 );
        t = now();
        m.Serialize( raw );
        const double serSeconds = since( t );
        t = now();
        m.Pack( packed );
        const double packSeconds = since( t );
        SoundMap back;
        t = now();
        const bool ok = back.Unpack( packed, e2 );
        const double unpackSeconds = since( t );
        SoundMap oldLoad;
        oldLoad.Unpack( v2, e2 );
        std::printf( "  file: beta4 layout %.2f MB; new %.2f MB (%.2f s); packed %.3f MB (%.2f s); loads in %.2f s%s\n", double( v2.size() ) / 1048576.0, double( raw.size() ) / 1048576.0, serSeconds,
                     double( packed.size() ) / 1048576.0, packSeconds, unpackSeconds, ok ? "" : " FAILED" );
        // The grid in memory: as beta4 held it (a dense brick table and every brick with air), and now.
        const uint64_t bricksTotal = uint64_t( ( m.nx + 7 ) / 8 ) * ( ( m.ny + 7 ) / 8 ) * ( ( m.nz + 7 ) / 8 );
        uint64_t airBricks = 0;
        {
            for ( int k = 0; k < ( m.nz + 7 ) / 8; k++ )
                for ( int j = 0; j < ( m.ny + 7 ) / 8; j++ )
                    for ( int i = 0; i < ( m.nx + 7 ) / 8; i++ )
                    {
                        bool any = false;
                        for ( int z = 0; z < 8 && !any; z++ )
                            for ( int y = 0; y < 8 && !any; y++ )
                                for ( int x = 0; x < 8 && !any; x++ ) any = m.VoxelRegion( i * 8 + x, j * 8 + y, k * 8 + z ) != 0;
                        airBricks += any ? 1 : 0;
                    }
        }
        const double beta4MB = double( bricksTotal * 4 + airBricks * kBrickVoxels * 2 ) / 1048576.0;
        std::printf( "  grid in memory: beta4 %.1f MB (table %.1f MB + %llu bricks), now %.1f MB\n", beta4MB, double( bricksTotal * 4 ) / 1048576.0, (unsigned long long)airBricks,
                     double( back.MemoryBytes() ) / 1048576.0 );
        DeleteFileW( jobPath.c_str() );
        DeleteFileW( outPath.c_str() );
        DeleteFileW( statusPath.c_str() );
        return ok ? 0 : 1;
    }

    // pbs_soundmap_tests frametime <bsp> [voxel] [threads]: a stand-in for the game, `threads`
    // threads at normal priority each doing a fixed amount of work per frame (a frame ends when the
    // slowest is done), first alone, then while the map bakes in the game's process (a worker as
    // the module runs it: background mode, lowest priority, EcoQoS), then while it bakes in
    // pbs_baker.exe (BelowNormal). Frame times: median, 95th and 99th percentile, worst.
    inline int FrameTimeMode( const std::string& path, float voxel, int threads )
    {
        geo::Bsp bsp;
        geo::World world;
        std::vector<AcousticMaterial> materials;
        std::vector<Vec3> seeds;
        if ( !LoadWorld( path, bsp, world, materials, seeds ) ) return 2;
        BakeInput in = MapInput( bsp, world, materials, seeds, voxel );
        threads = std::clamp( threads, 1, 64 );

        // The work per thread per frame: about 4 ms on this PC when idle.
        auto work = []( uint64_t n ) { volatile double x = 1.0; for ( uint64_t i = 0; i < n; i++ ) x = x * 1.0000001 + 1e-9; return double( x ); };
        uint64_t perFrame = 1000000;
        {
            const auto t0 = std::chrono::steady_clock::now();
            work( perFrame );
            const double ms = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - t0 ).count();
            perFrame = uint64_t( double( perFrame ) * 4.0 / std::max( 0.01, ms ) );
        }
        struct Stats { double p50, p95, p99, worst; int frames; };
        auto run = [ & ]( const std::function<bool()>& busy, double minSeconds ) -> Stats
        {
            std::vector<double> frames;
            std::atomic<bool> stop{ false };
            std::barrier sync( threads + 1 );
            std::vector<std::thread> pool;
            for ( int k = 0; k < threads; k++ )
                pool.emplace_back( [ & ]()
                {
                    for ( ;; )
                    {
                        sync.arrive_and_wait();
                        if ( stop ) return;
                        work( perFrame );
                        sync.arrive_and_wait();
                    }
                } );
            const auto start = std::chrono::steady_clock::now();
            for ( ;; )
            {
                const auto f0 = std::chrono::steady_clock::now();
                sync.arrive_and_wait();
                sync.arrive_and_wait();
                frames.push_back( std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - f0 ).count() );
                const double t = std::chrono::duration<double>( std::chrono::steady_clock::now() - start ).count();
                if ( t >= minSeconds && !busy() ) break;
                if ( t > 900.0 ) break;
            }
            stop = true;
            sync.arrive_and_wait();
            for ( auto& th : pool ) th.join();
            std::sort( frames.begin(), frames.end() );
            auto q = [ & ]( double p ) { return frames[ std::min( frames.size() - 1, size_t( p * double( frames.size() ) ) ) ]; };
            return { q( 0.5 ), q( 0.95 ), q( 0.99 ), frames.back(), int( frames.size() ) };
        };
        auto show = []( const char* what, const Stats& s, double bakeSeconds )
        {
            std::printf( "  %-34s %5d frames: median %.2f ms, 95 %% %.2f, 99 %% %.2f, worst %.2f%s\n", what, s.frames, s.p50, s.p95, s.p99, s.worst,
                         bakeSeconds > 0.0 ? Fmt( " (bake %.1f s)", bakeSeconds ).c_str() : "" );
        };
        std::printf( "%s at %.0f units, %d game threads of about 4 ms per frame, %u hardware threads\n", path.c_str(), voxel, threads, std::thread::hardware_concurrency() );
        const Stats idle = run( [] { return false; }, 10.0 );
        show( "no bake", idle, 0.0 );

        // In the game's process, as the module's worker ran it until beta4.
        std::atomic<bool> busy{ true };
        double seconds = 0.0;
        std::thread worker( [ & ]()
        {
            SetThreadPriority( GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN );
            SetThreadPriority( GetCurrentThread(), THREAD_PRIORITY_LOWEST );
            THREAD_POWER_THROTTLING_STATE eco{};
            eco.Version = THREAD_POWER_THROTTLING_CURRENT_VERSION;
            eco.ControlMask = THREAD_POWER_THROTTLING_EXECUTION_SPEED;
            eco.StateMask = THREAD_POWER_THROTTLING_EXECUTION_SPEED;
            SetThreadInformation( GetCurrentThread(), ThreadPowerThrottling, &eco, sizeof( eco ) );
            const auto t0 = std::chrono::steady_clock::now();
            SoundMap m;
            std::string error;
            soundmap::Bake( in, m, error );
            seconds = std::chrono::duration<double>( std::chrono::steady_clock::now() - t0 ).count();
            busy = false;
        } );
        const Stats inGame = run( [ & ] { return busy.load(); }, 0.0 );
        worker.join();
        show( "bake in the game's process", inGame, seconds );

        // In pbs_baker.exe.
        const std::wstring dir = Scratch(), jobPath = dir + L"frame.job", outPath = dir + L"frame.dat", statusPath = dir + L"frame.status";
        BakeJob job;
        job.input = in;
        job.key = SoundMapKey( 6 );
        busy = true;
        std::thread launcher( [ & ]()
        {
            const auto t0 = std::chrono::steady_clock::now();
            std::string error;
            std::atomic<bool> cancel{ false };
            BakeProcessStatus last;
            WriteBakeJob( jobPath, job, error );
            RunBaker( ExeDir() + L"pbs_baker.exe", jobPath, outPath, statusPath, cancel, nullptr, last, error );
            seconds = std::chrono::duration<double>( std::chrono::steady_clock::now() - t0 ).count();
            busy = false;
        } );
        const Stats inBaker = run( [ & ] { return busy.load(); }, 0.0 );
        launcher.join();
        show( "bake in pbs_baker.exe", inBaker, seconds );
        DeleteFileW( jobPath.c_str() );
        DeleteFileW( outPath.c_str() );
        DeleteFileW( statusPath.c_str() );
        return 0;
    }
}
