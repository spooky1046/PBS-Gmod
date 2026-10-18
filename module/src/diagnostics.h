#pragma once

// Test diagnostics for the map-change crashes (2026-10-18): GMod sometimes died while loading
// the next map, after PBS had unloaded, with signs of a damaged heap. These checks say whether
// the process's heaps are intact at a given moment and whether any thread this module started
// is still running after it shut down. Windows' heap check walks every block (slow on a big
// game), so only the in-game tests turn it on.

#include <string>

namespace pbs::diag
{
    struct HeapReport
    {
        int heaps = 0;      // heaps in the process
        int bad = 0;        // heaps Windows found damaged
        double ms = 0.0;    // how long the check took
    };
    HeapReport CheckHeaps();

    struct ThreadReport
    {
        int total = 0;      // threads in the process
        int module = 0;     // started in this module (should be none once it shut down)
        int phonon = 0;     // started in phonon.dll (its ray tracer keeps some)
    };
    ThreadReport CountThreads();

    // The log the tests asked for (garrysmod/data/<relative>), kept in an environment variable
    // of the process so it outlives this DLL being unloaded at a map change. Empty: off.
    void SetLog( const std::string& relative );
    std::string Log();

    // Appends one line to the log (when set).
    void Append( const std::string& line );

    std::string ToJson( const HeapReport& h );
    std::string ToJson( const ThreadReport& t );
}
