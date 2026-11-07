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

#include <string>

namespace
{
    void Report( const pbs::bake::Status& status, void* user )
    {
        pbs::bake::WriteStatus( *static_cast<const std::wstring*>( user ), status );
    }

    int SoundMap( const std::wstring& jobPath, const std::wstring& outPath, const std::wstring& statusPath )
    {
        // Also an "efficiency" process (EcoQoS): Windows 11 runs it on a hybrid CPU's efficiency
        // cores and at a lower clock, away from the game's. Measured with a stand-in game (4 threads
        // of 4 ms a frame, gm_construct at 16 units, pbs_soundmap_tests frametime): at BelowNormal
        // alone the game's 95th percentile frame went from 4.3 to 5.6 ms.
        PROCESS_POWER_THROTTLING_STATE eco{};
        eco.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
        eco.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
        eco.StateMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
        SetProcessInformation( GetCurrentProcess(), ProcessPowerThrottling, &eco, sizeof( eco ) );
        pbs::soundmap::BakeJob job;
        pbs::geo::World world;
        std::string error;
        pbs::soundmap::BakeProcessStatus status;
        bool ok = pbs::soundmap::ReadBakeJob( jobPath, job, world, error );
        if ( ok ) ok = pbs::soundmap::RunBakeJob( job, outPath, statusPath, error );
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
