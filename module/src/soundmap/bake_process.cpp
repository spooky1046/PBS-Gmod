#include "bake_process.h"

#include "../version.h"

#include <windows.h>
#include <psapi.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <type_traits>

namespace pbs::soundmap
{
    namespace
    {
        constexpr char kJobMagic[ 8 ] = { 'P', 'B', 'S', 'S', 'M', 'A', 'P', '1' };
        constexpr uint32_t kJobVersion = 3;   // 2: the map's tree (beta9); 3: teleport destinations
        constexpr uint32_t kJobEnd = 0x21444E45;   // "END!"

        // The settings and the record travel as raw bytes: the job only ever goes to the baker of the
        // same build (the PBS version is checked), and these must stay plain data for that.
        static_assert( std::is_trivially_copyable_v<BakeSettings>, "BakeSettings is copied into the bake job as raw bytes: keep it plain data" );
        static_assert( std::is_trivially_copyable_v<BakeRecord>, "BakeRecord is copied into the bake job as raw bytes" );

        // Writes through a 4 MB buffer straight to the file, so a job of tens of MB never sits in
        // the game's memory whole.
        struct FileWriter
        {
            HANDLE h = INVALID_HANDLE_VALUE;
            std::vector<uint8_t> buffer;
            bool ok = true;
            explicit FileWriter( HANDLE file ) : h( file ) { buffer.reserve( 4u << 20 ); }
            void Flush()
            {
                if ( buffer.empty() || !ok ) { buffer.clear(); return; }
                DWORD written = 0;
                ok = WriteFile( h, buffer.data(), DWORD( buffer.size() ), &written, nullptr ) && written == buffer.size();
                buffer.clear();
            }
            void Bytes( const void* p, size_t n )
            {
                const auto* b = static_cast<const uint8_t*>( p );
                while ( n > 0 )
                {
                    const size_t room = buffer.capacity() - buffer.size();
                    const size_t take = std::min( n, room );
                    buffer.insert( buffer.end(), b, b + take );
                    b += take;
                    n -= take;
                    if ( buffer.size() == buffer.capacity() ) Flush();
                }
            }
            template <typename T> void Put( const T& v ) { Bytes( &v, sizeof( T ) ); }
            void PutString( const std::string& s ) { Put( uint32_t( s.size() ) ); Bytes( s.data(), s.size() ); }
            template <typename T> void PutArray( const std::vector<T>& v ) { Put( uint32_t( v.size() ) ); Bytes( v.data(), v.size() * sizeof( T ) ); }
        };

        struct Reader
        {
            const std::vector<uint8_t>& bytes;
            size_t at = 0;
            bool ok = true;
            template <typename T> void Get( T& v )
            {
                if ( !ok || at + sizeof( T ) > bytes.size() ) { ok = false; v = T{}; return; }
                std::memcpy( &v, bytes.data() + at, sizeof( T ) );
                at += sizeof( T );
            }
            void GetString( std::string& s )
            {
                uint32_t n = 0;
                Get( n );
                if ( !ok || n > ( 1u << 20 ) || at + n > bytes.size() ) { ok = false; return; }
                s.assign( reinterpret_cast<const char*>( bytes.data() + at ), n );
                at += n;
            }
            template <typename T> void GetArray( std::vector<T>& v, size_t maxCount )
            {
                uint32_t n = 0;
                Get( n );
                if ( !ok || n > maxCount || at + size_t( n ) * sizeof( T ) > bytes.size() ) { ok = false; return; }
                v.resize( n );
                std::memcpy( v.data(), bytes.data() + at, size_t( n ) * sizeof( T ) );
                at += size_t( n ) * sizeof( T );
            }
        };

        bool ReadFileAll( const std::wstring& path, std::vector<uint8_t>& out )
        {
            HANDLE h = CreateFileW( path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr );
            if ( h == INVALID_HANDLE_VALUE ) return false;
            LARGE_INTEGER size{};
            GetFileSizeEx( h, &size );
            if ( size.QuadPart < 0 || size.QuadPart > ( LONGLONG( 4 ) << 30 ) ) { CloseHandle( h ); return false; }
            out.resize( size_t( size.QuadPart ) );
            size_t done = 0;
            bool ok = true;
            while ( done < out.size() )
            {
                const DWORD chunk = DWORD( std::min<size_t>( out.size() - done, size_t( 1 ) << 30 ) );
                DWORD read = 0;
                if ( !ReadFile( h, out.data() + done, chunk, &read, nullptr ) || read == 0 ) { ok = false; break; }
                done += read;
            }
            CloseHandle( h );
            return ok;
        }

        bool WriteFileAtomic( const std::wstring& path, const void* data, size_t size )
        {
            const std::wstring temp = path + L".part";
            HANDLE h = CreateFileW( temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr );
            if ( h == INVALID_HANDLE_VALUE ) return false;
            DWORD written = 0;
            const bool ok = WriteFile( h, data, DWORD( size ), &written, nullptr ) && written == size;
            CloseHandle( h );
            if ( !ok ) { DeleteFileW( temp.c_str() ); return false; }
            return MoveFileExW( temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING ) != 0;
        }

        void PutMesh( FileWriter& w, const geo::TriangleMesh& m )
        {
            w.PutArray( m.vertices );
            w.PutArray( m.triangles );
            w.PutArray( m.surfaces );
        }

        bool GetMesh( Reader& r, geo::TriangleMesh& m )
        {
            r.GetArray( m.vertices, 50000000 );
            r.GetArray( m.triangles, 50000000 );
            r.GetArray( m.surfaces, 50000000 );
            if ( !r.ok ) return false;
            for ( const auto& t : m.triangles )
                for ( int32_t i : t )
                    if ( i < 0 || size_t( i ) >= m.vertices.size() ) return false;
            return true;
        }
    }

    cache::Key SoundMapKey( uint64_t mapChecksum )
    {
        cache::Key k;
        k.kind = "soundmap";
        k.mapChecksum = mapChecksum;
        k.settingsVersion = kSoundMapFileKey;
        return k;
    }

    //
    // The job file.
    //
    bool WriteBakeJob( const std::wstring& path, const BakeJob& job, std::string& error )
    {
        const BakeInput& in = job.input;
        if ( !in.world ) { error = "no world"; return false; }
        const geo::World& world = *in.world;
        const std::wstring temp = path + L".part";
        HANDLE h = CreateFileW( temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr );
        if ( h == INVALID_HANDLE_VALUE ) { error = "couldn't write the bake job (Windows error " + std::to_string( GetLastError() ) + ")"; return false; }
        FileWriter w( h );
        w.Bytes( kJobMagic, sizeof( kJobMagic ) );
        w.Put( kJobVersion );
        w.PutString( PBS_VERSION );
        w.Put( uint32_t( sizeof( BakeSettings ) ) );
        w.Put( uint32_t( sizeof( BakeRecord ) ) );
        w.PutString( job.key.kind );
        w.Put( job.key.mapChecksum );
        w.Put( job.key.settingsVersion );
        w.Put( job.key.steamAudioVersion );
        w.Put( job.record );
        w.Put( int32_t( job.threads ) );
        w.Put( uint8_t( job.estimate ? 1 : 0 ) );
        w.Put( in.settings );
        w.Put( int32_t( in.reverbRays ) );

        w.Put( uint32_t( in.materials.size() ) );
        for ( const AcousticMaterial& m : in.materials )
        {
            w.PutString( m.name );
            for ( float a : m.absorption ) w.Put( a );
            w.Put( m.scattering );
            for ( float t : m.transmission ) w.Put( t );
            w.Put( m.referenceMetres );
            w.Put( uint8_t( m.open ? 1 : 0 ) );
        }
        w.PutArray( in.seeds );
        w.PutArray( in.people );
        w.PutArray( in.teleports );
        w.PutArray( in.skyCameras );
        w.Put( uint32_t( in.doors.size() ) );
        for ( const Door& d : in.doors )
        {
            w.Put( int32_t( d.entIndex ) );
            w.PutString( d.classname );
            w.Put( d.mins );
            w.Put( d.maxs );
        }
        w.Put( uint32_t( in.areaPortals.size() ) );
        for ( const geo::AreaPortal& p : in.areaPortals )
        {
            w.Put( int32_t( p.key ) );
            w.Put( uint8_t( p.window ? 1 : 0 ) );
            w.PutString( p.target );
            w.Put( p.normal );
            w.PutArray( p.polygon );
            w.PutArray( p.targetBoxes );
        }

        // The world: what Bake and its queries read (World::FirstHit and InsideBlockingSolid use the
        // solids and the terrain; the BVHs are rebuilt from them in the same order, so the baker's
        // answers are the game's).
        w.Put( uint32_t( world.surfaces.size() ) );
        for ( const std::string& s : world.surfaces ) w.PutString( s );
        w.PutArray( world.surfaceMaterial );
        w.Put( uint32_t( world.solids.size() ) );
        for ( const geo::ConvexSolid& s : world.solids )
        {
            w.PutArray( s.planes );
            w.Put( s.mins );
            w.Put( s.maxs );
            w.Put( int32_t( s.surface ) );
            w.Put( uint8_t( s.kind ) );
            w.Put( int32_t( s.brush ) );
            w.Put( s.contents );
        }
        PutMesh( w, world.terrain );
        PutMesh( w, world.mesh );
        w.PutArray( world.tree );
        w.Put( world.mins );
        w.Put( world.maxs );
        w.Put( kJobEnd );
        w.Flush();
        const bool ok = w.ok && FlushFileBuffers( h );
        CloseHandle( h );
        if ( !ok || !MoveFileExW( temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING ) )
        {
            DeleteFileW( temp.c_str() );
            error = "couldn't write the bake job (disk full?)";
            return false;
        }
        return true;
    }

    bool ReadBakeJob( const std::wstring& path, BakeJob& job, geo::World& world, std::string& error )
    {
        std::vector<uint8_t> bytes;
        if ( !ReadFileAll( path, bytes ) ) { error = "couldn't read the bake job"; return false; }
        Reader r{ bytes };
        char magic[ 8 ] = {};
        for ( char& c : magic ) r.Get( c );
        uint32_t version = 0, settingsSize = 0, recordSize = 0;
        std::string pbs;
        r.Get( version );
        r.GetString( pbs );
        r.Get( settingsSize );
        r.Get( recordSize );
        if ( !r.ok || std::memcmp( magic, kJobMagic, 8 ) != 0 ) { error = "not a sound map bake job"; return false; }
        if ( version != kJobVersion || pbs != PBS_VERSION || settingsSize != sizeof( BakeSettings ) || recordSize != sizeof( BakeRecord ) )
        {
            error = "the bake job is from another version of PBS (" + pbs + "; this baker is " PBS_VERSION ")";
            return false;
        }
        r.GetString( job.key.kind );
        r.Get( job.key.mapChecksum );
        r.Get( job.key.settingsVersion );
        r.Get( job.key.steamAudioVersion );
        r.Get( job.record );
        int32_t threads = 2;
        r.Get( threads );
        job.threads = std::clamp( int( threads ), 1, 16 );
        uint8_t estimate = 0;
        r.Get( estimate );
        job.estimate = estimate != 0;
        BakeInput& in = job.input;
        r.Get( in.settings );
        int32_t reverbRays = 0;
        r.Get( reverbRays );
        in.reverbRays = std::clamp( int( reverbRays ), 0, 1000000 );

        uint32_t n = 0;
        r.Get( n );
        if ( !r.ok || n > 65535 ) { error = "the bake job is damaged (materials)"; return false; }
        in.materials.assign( n, AcousticMaterial{} );
        for ( AcousticMaterial& m : in.materials )
        {
            r.GetString( m.name );
            for ( float& a : m.absorption ) r.Get( a );
            r.Get( m.scattering );
            for ( float& t : m.transmission ) r.Get( t );
            r.Get( m.referenceMetres );
            uint8_t open = 0;
            r.Get( open );
            m.open = open != 0;
        }
        r.GetArray( in.seeds, 10000000 );
        r.GetArray( in.people, 1000000 );
        r.GetArray( in.teleports, 1000000 );
        r.GetArray( in.skyCameras, 1000 );
        r.Get( n );
        if ( !r.ok || n > 1000000 ) { error = "the bake job is damaged (doors)"; return false; }
        in.doors.assign( n, Door{} );
        for ( Door& d : in.doors )
        {
            int32_t e = 0;
            r.Get( e );
            d.entIndex = e;
            r.GetString( d.classname );
            r.Get( d.mins );
            r.Get( d.maxs );
        }
        r.Get( n );
        if ( !r.ok || n > 100000 ) { error = "the bake job is damaged (areaportals)"; return false; }
        in.areaPortals.assign( n, geo::AreaPortal{} );
        for ( geo::AreaPortal& p : in.areaPortals )
        {
            int32_t key = 0;
            uint8_t window = 0;
            r.Get( key );
            r.Get( window );
            p.key = key;
            p.window = window != 0;
            r.GetString( p.target );
            r.Get( p.normal );
            r.GetArray( p.polygon, 4096 );
            r.GetArray( p.targetBoxes, 4096 );
        }

        world = geo::World{};
        r.Get( n );
        if ( !r.ok || n > 10000000 ) { error = "the bake job is damaged (surfaces)"; return false; }
        world.surfaces.resize( n );
        for ( size_t i = 0; i < world.surfaces.size(); i++ )
        {
            r.GetString( world.surfaces[ i ] );
            world.surfaceIndex[ world.surfaces[ i ] ] = int( i );
        }
        r.GetArray( world.surfaceMaterial, 10000000 );
        r.Get( n );
        if ( !r.ok || n > 50000000 ) { error = "the bake job is damaged (solids)"; return false; }
        world.solids.resize( n );
        for ( geo::ConvexSolid& s : world.solids )
        {
            r.GetArray( s.planes, 100000 );
            r.Get( s.mins );
            r.Get( s.maxs );
            int32_t surface = -1, brush = -1;
            uint8_t kind = 0;
            r.Get( surface );
            r.Get( kind );
            r.Get( brush );
            r.Get( s.contents );
            s.surface = surface;
            s.kind = kind <= uint8_t( geo::SolidKind::Water ) ? geo::SolidKind( kind ) : geo::SolidKind::Block;
            s.brush = brush;
            if ( !r.ok ) break;
        }
        if ( !r.ok || !GetMesh( r, world.terrain ) || !GetMesh( r, world.mesh ) ) { error = "the bake job is damaged (world)"; return false; }
        r.GetArray( world.tree, 10000000 );
        for ( const geo::TreeNode& t : world.tree )
            for ( int32_t c : t.children )
                if ( c < geo::TreeNode::kSolidLeaf || c >= int32_t( world.tree.size() ) ) { error = "the bake job is damaged (tree)"; return false; }
        r.Get( world.mins );
        r.Get( world.maxs );
        uint32_t end = 0;
        r.Get( end );
        if ( !r.ok || end != kJobEnd || r.at != bytes.size() ) { error = "the bake job is damaged (end)"; return false; }

        // The acceleration structures, as BuildWorld makes them (world.cpp, step 5).
        {
            std::vector<Vec3> mins, maxs;
            mins.reserve( world.solids.size() );
            maxs.reserve( world.solids.size() );
            for ( const geo::ConvexSolid& s : world.solids ) { mins.push_back( s.mins ); maxs.push_back( s.maxs ); }
            world.solidBvh.Build( mins, maxs );
            mins.clear();
            maxs.clear();
            for ( const auto& tri : world.terrain.triangles )
            {
                Vec3 lo{ 1e30f, 1e30f, 1e30f }, hi{ -1e30f, -1e30f, -1e30f };
                for ( int k = 0; k < 3; k++ )
                {
                    const Vec3 p = world.terrain.vertices[ size_t( tri[ size_t( k ) ] ) ];
                    lo = { std::min( lo.x, p.x ), std::min( lo.y, p.y ), std::min( lo.z, p.z ) };
                    hi = { std::max( hi.x, p.x ), std::max( hi.y, p.y ), std::max( hi.z, p.z ) };
                }
                mins.push_back( lo );
                maxs.push_back( hi );
            }
            world.terrainBvh.Build( mins, maxs );
        }
        in.world = &world;
        return true;
    }

    //
    // The status file.
    //
    bool WriteBakeStatus( const std::wstring& path, const BakeProcessStatus& s )
    {
        char line[ 768 ];
        std::string message = s.message;
        for ( char& c : message ) if ( c == '\n' || c == '\r' ) c = ' ';
        // A step of several words ("reverb rays", Ultra's "rooms: air") travels with '_' for its spaces.
        std::string step = s.step.empty() ? "starting" : s.step;
        for ( char& c : step ) if ( c == ' ' ) c = '_';
        const int n = std::snprintf( line, sizeof( line ), "%s %.4f %llu %.3f %llu %llu %llu %s", step.c_str(), s.progress,
                                     (unsigned long long)s.peakBytes, s.voxel, (unsigned long long)s.airVoxels, (unsigned long long)s.zoneAirVoxels,
                                     (unsigned long long)s.loadedBytes, message.c_str() );
        return n > 0 && WriteFileAtomic( path, line, size_t( std::min( n, int( sizeof( line ) - 1 ) ) ) );
    }

    bool ReadBakeStatus( const std::wstring& path, BakeProcessStatus& s )
    {
        std::vector<uint8_t> bytes;
        if ( !ReadFileAll( path, bytes ) || bytes.empty() || bytes.size() > 4096 ) return false;
        const std::string text( bytes.begin(), bytes.end() );
        char step[ 64 ] = {};
        unsigned long long peak = 0, air = 0, zone = 0, loaded = 0;
        int consumed = 0;
        if ( std::sscanf( text.c_str(), "%63s %f %llu %f %llu %llu %llu %n", step, &s.progress, &peak, &s.voxel, &air, &zone, &loaded, &consumed ) < 7 ) return false;
        s.step = step;
        for ( char& c : s.step ) if ( c == '_' ) c = ' ';
        s.peakBytes = peak;
        s.airVoxels = air;
        s.zoneAirVoxels = zone;
        s.loadedBytes = loaded;
        s.message = consumed > 0 && size_t( consumed ) <= text.size() ? text.substr( size_t( consumed ) ) : "";
        return true;
    }

    uint64_t ProcessPeakBytes()
    {
        PROCESS_MEMORY_COUNTERS_EX pmc{};
        pmc.cb = sizeof( pmc );
        if ( !GetProcessMemoryInfo( GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>( &pmc ), sizeof( pmc ) ) ) return 0;
        return uint64_t( pmc.PeakPagefileUsage );
    }

    uint64_t ProcessBytes()
    {
        PROCESS_MEMORY_COUNTERS_EX pmc{};
        pmc.cb = sizeof( pmc );
        if ( !GetProcessMemoryInfo( GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>( &pmc ), sizeof( pmc ) ) ) return 0;
        return uint64_t( pmc.PagefileUsage );
    }

    void FinishForFile( SoundMap& map, const cache::Key& key, const BakeRecord& record, std::vector<uint8_t>& payload )
    {
        map.mapChecksum = key.mapChecksum;
        map.record = record;
        map.record.geometryVersion = kBakeVersion;
        map.record.acousticsVersion = kAcousticsVersion;
        map.record.doorsVersion = kDoorsVersion;
        map.record.voxelAsked = record.voxelAsked;
        map.Pack( payload );
    }

    //
    // The baker's side.
    //
    bool RunBakeJob( const BakeJob& job, const std::wstring& outPath, const std::wstring& statusPath, std::string& error )
    {
        BakeProcessStatus st;
        st.loadedBytes = ProcessBytes();
        auto last = std::chrono::steady_clock::now() - std::chrono::seconds( 1 );
        auto report = [ & ]( const char* step, float p, bool force )
        {
            const auto now = std::chrono::steady_clock::now();
            if ( !force && now - last < std::chrono::milliseconds( 200 ) && st.step == step ) return;
            last = now;
            st.step = step;
            st.progress = p;
            st.peakBytes = ProcessPeakBytes();
            WriteBakeStatus( statusPath, st );
        };
        if ( job.estimate )
        {
            report( "estimate", 0.0f, true );
            uint64_t air = 0, zoneAir = 0;
            float voxel = 0.0f;
            if ( !EstimateAirCount( job.input, air, voxel, error, &zoneAir ) ) return false;
            st.airVoxels = air;
            st.zoneAirVoxels = zoneAir;
            st.voxel = voxel;
            report( "done", 1.0f, true );
            return true;
        }
        BakeInput in = job.input;
        in.cancel = nullptr;   // a cancel ends this process
        in.progress = [ & ]( const char* step, float p ) { report( step, p, false ); };
        SoundMap map;
        report( "starting", 0.0f, true );
        if ( !Bake( in, map, error ) ) return false;
        map.stats.processPeakBytes = ProcessPeakBytes();
        st.voxel = map.voxel;
        st.airVoxels = map.stats.airVoxels;
        report( "saving", 0.99f, true );
        std::vector<uint8_t> payload;
        FinishForFile( map, job.key, job.record, payload );
        if ( !cache::Write( outPath, job.key, payload, error ) ) return false;
        report( "done", 1.0f, true );
        return true;
    }

    //
    // The game's side.
    //
    BakerResult RunBaker( const std::wstring& exe, const std::wstring& jobPath, const std::wstring& outPath, const std::wstring& statusPath,
                          const std::atomic<bool>& cancel, const std::function<void( const BakeProcessStatus& )>& onStatus,
                          BakeProcessStatus& last, std::string& error )
    {
        if ( exe.empty() || GetFileAttributesW( exe.c_str() ) == INVALID_FILE_ATTRIBUTES ) { error = "pbs_baker.exe is missing"; return BakerResult::Missing; }
        DeleteFileW( statusPath.c_str() );
        std::wstring cmd = L"\"" + exe + L"\" soundmap \"" + jobPath + L"\" \"" + outPath + L"\" \"" + statusPath + L"\"";
        STARTUPINFOW si{};
        si.cb = sizeof( si );
        PROCESS_INFORMATION pi{};
        if ( !CreateProcessW( exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED | BELOW_NORMAL_PRIORITY_CLASS, nullptr, nullptr, &si, &pi ) )
        {
            error = "couldn't start pbs_baker.exe (Windows error " + std::to_string( GetLastError() ) + ")";
            return BakerResult::Missing;
        }
        // In a job object that ends it when the game ends, even if the game is killed.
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
        std::string seen;
        auto poll = [ & ]()
        {
            BakeProcessStatus st;
            if ( !ReadBakeStatus( statusPath, st ) ) return;
            const std::string key = st.step + std::to_string( st.progress ) + std::to_string( st.peakBytes );
            last = st;
            if ( key == seen ) return;
            seen = key;
            if ( onStatus ) onStatus( st );
        };
        while ( WaitForSingleObject( pi.hProcess, 100 ) == WAIT_TIMEOUT )
        {
            if ( cancel.load() )
            {
                // Ending the process is the cancel: nothing inside the game is touched.
                TerminateProcess( pi.hProcess, 1 );
                WaitForSingleObject( pi.hProcess, 5000 );
                cancelled = true;
                break;
            }
            poll();
        }
        DWORD exitCode = 1;
        GetExitCodeProcess( pi.hProcess, &exitCode );
        CloseHandle( pi.hProcess );
        if ( jobObject ) CloseHandle( jobObject );
        poll();
        if ( cancelled ) return BakerResult::Cancelled;
        if ( exitCode != 0 )
        {
            error = last.step == "failed" && !last.message.empty() ? last.message : "pbs_baker.exe stopped (exit code " + std::to_string( exitCode ) + ")";
            return BakerResult::Failed;
        }
        return BakerResult::Done;
    }

    //
    // Estimates.
    //
    double AirAt( double countedAir, float countedVoxel, float voxel )
    {
        if ( countedVoxel <= 0.0f || voxel <= 0.0f ) return 0.0;
        const double r = double( countedVoxel ) / double( voxel );
        return countedAir * r * r * r;
    }

    bool EstimateAirCount( const BakeInput& in, uint64_t& air, float& voxelCounted, std::string& error, uint64_t* zoneAir )
    {
        // The bake's own quick count (bake.h EstimateAir: its flood at twice the cube size), for
        // 16-unit cubes (a flood at 32: about 5 M cubes on gm_construct), coarser while the flood
        // would pass 6 M cubes (about 200 MB; 16 M at 16 units when Ultra's zones are counted).
        for ( float voxel = 16.0f; voxel <= 256.0f; voxel *= 2.0f )
        {
            // Ultra's zones are counted too, and their count is much coarser at twice the size (round 13:
            // toska's 1.2 M zone cubes at 32, 2.3 times too many for its 8-unit cubes, 0.5 s): at 16 a few more
            // cells are worth the 300 MB they take.
            const AirEstimate e = EstimateAir( in, voxel, zoneAir && voxel <= 16.0f ? 16000000 : 6000000, zoneAir != nullptr );
            if ( !e.error.empty() ) { error = e.error; return false; }
            if ( !e.complete ) continue;
            // Ultra's zones again with cells of 16 units, the size its open air has, where that is no more
            // than a small bake's work: cells of 32 miss the narrow rooms and corridors (a third of
            // de_school2's zones, half of gm_bigmaze's, and the memory shown was up to 18 % low: beta12).
            if ( zoneAir && voxel <= 16.0f && e.airVoxels < 16000000 )
            {
                const AirEstimate f = EstimateAir( in, 8.0f, 20000000, true );
                if ( f.error.empty() && f.complete && f.airVoxels > 0 )
                {
                    air = f.airVoxels;
                    *zoneAir = f.zoneAirVoxels;
                    voxelCounted = 8.0f;
                    return true;
                }
            }
            air = e.airVoxels;
            if ( zoneAir ) *zoneAir = e.zoneAirVoxels;   // Ultra's zones (round 13)
            voxelCounted = voxel;
            return true;
        }
        error = "the map is too big to count";
        return false;
    }
}
