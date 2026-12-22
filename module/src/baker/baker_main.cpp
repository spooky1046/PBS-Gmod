// pbs_baker.exe <job file> <output cache file> <status file>             (a pathing tile)
// pbs_baker.exe soundmap <job file> <output cache file> <status file>    (a sound map, round 12)
//
// Bakes for the PBS module in their own process (see acoustics/bake_job.h and
// soundmap/bake_process.h for why). Exit code 0 when the cache file was written, 1 otherwise; the
// status file carries the progress and, on failure, the reason. The game may end this process at
// any time.

#include "acoustics/bake_job.h"
#include "soundmap/bake_process.h"

#include <windows.h>
#include <tlhelp32.h>

#include <string>

namespace
{
    void Report( const pbs::bake::Status& status, void* user )
    {
        pbs::bake::WriteStatus( *static_cast<const std::wstring*>( user ), status );
    }

    // An "efficiency" process (EcoQoS): Windows 11 runs it on a hybrid CPU's efficiency cores and at
    // a lower clock, away from the game's. Measured with a stand-in game (4 threads of 4 ms a frame,
    // gm_construct at 16 units, pbs_soundmap_tests frametime): at BelowNormal alone the game's 95th
    // percentile frame went from 4.3 to 5.6 ms.
    void Efficient( bool on )
    {
        PROCESS_POWER_THROTTLING_STATE eco{};
        eco.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
        eco.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
        eco.StateMask = on ? PROCESS_POWER_THROTTLING_EXECUTION_SPEED : 0;
        SetProcessInformation( GetCurrentProcess(), ProcessPowerThrottling, &eco, sizeof( eco ) );
    }

    DWORD ParentProcess()
    {
        DWORD parent = 0;
        const HANDLE snap = CreateToolhelp32Snapshot( TH32CS_SNAPPROCESS, 0 );
        if ( snap == INVALID_HANDLE_VALUE ) return 0;
        PROCESSENTRY32W e{};
        e.dwSize = sizeof( e );
        for ( BOOL ok = Process32FirstW( snap, &e ); ok; ok = Process32NextW( snap, &e ) )
            if ( e.th32ProcessID == GetCurrentProcessId() ) { parent = e.th32ParentProcessID; break; }
        CloseHandle( snap );
        return parent;
    }

    // Beta14: other programs can keep those few cores busy, and a bake behind them got no time at all
    // (seen: 13 minutes at 0 %). This thread outranks them. When the bake got next to nothing for a few
    // seconds, or the game isn't the window in front, it may use every core, still after everybody
    // else's work.
    DWORD WINAPI Watch( void* )
    {
        SetThreadPriority( GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL );
        THREAD_POWER_THROTTLING_STATE full{};
        full.Version = THREAD_POWER_THROTTLING_CURRENT_VERSION;
        full.ControlMask = THREAD_POWER_THROTTLING_EXECUTION_SPEED;
        SetThreadInformation( GetCurrentThread(), ThreadPowerThrottling, &full, sizeof( full ) );
        const DWORD game = ParentProcess();
        auto used = []()
        {
            FILETIME made, ended, kernel, user;
            if ( !GetProcessTimes( GetCurrentProcess(), &made, &ended, &kernel, &user ) ) return 0.0;
            auto seconds = []( const FILETIME& t ) { return ( double( t.dwHighDateTime ) * 4294967296.0 + double( t.dwLowDateTime ) ) * 1e-7; };
            return seconds( kernel ) + seconds( user );
        };
        double last = used();
        int hungry = 0, freeFor = 0;   // seconds
        bool efficient = true;
        for ( ;; )
        {
            Sleep( 1000 );
            const double now = used();
            hungry = now - last < 0.2 ? hungry + 1 : 0;
            last = now;
            if ( hungry >= 3 ) freeFor = 30;   // then the slow cores get another try
            else if ( freeFor > 0 ) freeFor--;
            DWORD front = 0;
            GetWindowThreadProcessId( GetForegroundWindow(), &front );
            const bool want = freeFor == 0 && ( front == game || game == 0 );
            if ( want != efficient ) Efficient( efficient = want );
        }
    }

    int SoundMap( const std::wstring& jobPath, const std::wstring& outPath, const std::wstring& statusPath )
    {
        Efficient( true );
        if ( const HANDLE watch = CreateThread( nullptr, 0, Watch, nullptr, 0, nullptr ) ) CloseHandle( watch );
        pbs::soundmap::BakeJob job;
        pbs::geo::World world;
        std::string error;
        pbs::soundmap::BakeProcessStatus status;
        bool ok = false;
        try { ok = pbs::soundmap::ReadBakeJob( jobPath, job, world, error ) && pbs::soundmap::RunBakeJob( job, outPath, statusPath, error ); }
        catch ( const std::bad_alloc& ) { error = "not enough memory for this map at this quality"; }
        catch ( const std::exception& e ) { error = e.what(); }
        if ( !ok )
        {
            pbs::soundmap::ReadBakeStatus( statusPath, status );
            status.step = "failed";
            status.message = error;
            status.peakBytes = pbs::soundmap::ProcessPeakBytes();
            pbs::soundmap::WriteBakeStatus( statusPath, status );
        }
        return ok ? 0 : 1;
    }
}

int wmain( int argc, wchar_t** argv )
{
    // A background job: it shouldn't compete with the game.
    SetPriorityClass( GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS );
    if ( argc >= 5 && std::wstring( argv[ 1 ] ) == L"soundmap" ) return SoundMap( argv[ 2 ], argv[ 3 ], argv[ 4 ] );
    if ( argc < 4 ) return 2;
    const std::wstring jobPath = argv[ 1 ], outPath = argv[ 2 ], statusPath = argv[ 3 ];

    pbs::bake::Job job;
    std::string error;
    pbs::bake::Status status;
    if ( !pbs::bake::ReadJob( jobPath, job, error ) )
    {
        status.phase = "failed";
        status.message = error;
        pbs::bake::WriteStatus( statusPath, status );
        return 1;
    }
    std::wstring statusFile = statusPath;
    const bool ok = pbs::bake::Run( job, outPath, Report, &statusFile, error );
    status.phase = ok ? "done" : "failed";
    status.progress = ok ? 1.0f : 0.0f;
    status.message = error;
    pbs::bake::Status last;
    if ( pbs::bake::ReadStatus( statusPath, last ) )
    {
        status.probes = last.probes;
        status.spacing = last.spacing;
    }
    pbs::bake::WriteStatus( statusPath, status );
    return ok ? 0 : 1;
}
