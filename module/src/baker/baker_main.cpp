// pbs_baker.exe <job file> <output cache file> <status file>
//
// Bakes one pathing tile for the PBS module in its own process (see acoustics/bake_job.h for
// why). Exit code 0 when the cache file was written, 1 otherwise; the status file carries the
// progress and, on failure, the reason. The game may end this process at any time.

#include "acoustics/bake_job.h"

#include <windows.h>

#include <string>

namespace
{
    void Report( const pbs::bake::Status& status, void* user )
    {
        pbs::bake::WriteStatus( *static_cast<const std::wstring*>( user ), status );
    }
}

int wmain( int argc, wchar_t** argv )
{
    if ( argc < 4 ) return 2;
    // A background job: it shouldn't compete with the game.
    SetPriorityClass( GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS );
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
