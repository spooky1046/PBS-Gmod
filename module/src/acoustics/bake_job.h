#pragma once

// A pathing bake handed to pbs_baker.exe (plan A15/A16).
//
// Steam Audio's iplPathBakerCancelBake crashes its own bake threads when it cancels a running
// bake (offline repro, 2026-10-12: two access violations in phonon.dll worker threads within
// a second of the cancel, with nothing released yet). Map changes and quitting have to stop a
// bake, so bakes run in a separate process: stopping one is ending that process, and nothing a
// bake does can take the game down.
//
// The game writes a job file (settings, the tile's box, the cache key and the scene's
// triangles) and starts the baker; the baker writes progress to a status file and the result
// as a regular cache file (cache_file.h), which the game then loads like any cached tile.

#include "../cache/cache_file.h"

#include <phonon.h>

#include <cstdint>
#include <string>
#include <vector>

namespace pbs::bake
{
    struct Job
    {
        float spacing = 3.0f;
        float height = 1.5f;
        float visRange = 50.0f;
        float pathRange = 150.0f;
        int32_t maxProbes = 8000;
        int32_t threads = 2;
        IPLVector3 boxLo{}, boxHi{};          // Steam Audio space, metres
        cache::Key key;
        std::vector<IPLVector3> vertices;     // Steam Audio space
        std::vector<IPLTriangle> triangles;
        std::vector<IPLint32> materialIndices;
        std::vector<IPLMaterial> materials;
    };

    bool WriteJob( const std::wstring& path, const Job& job, std::string& error );
    bool ReadJob( const std::wstring& path, Job& job, std::string& error );

    // Status lines the baker writes: "<phase> <progress 0..1> <probes> <spacing> <message>".
    struct Status
    {
        std::string phase;    // starting, probes, baking, saving, done, failed
        float progress = 0.0f;
        int probes = 0;
        float spacing = 0.0f;
        std::string message;
    };
    bool WriteStatus( const std::wstring& path, const Status& status );
    bool ReadStatus( const std::wstring& path, Status& status );

    // The whole bake, as the baker runs it: scene, probes (spacing widened while a tile is too
    // crowded), paths, then the cache file. `report` is called with progress along the way.
    bool Run( const Job& job, const std::wstring& outPath, void ( *report )( const Status&, void* ), void* user, std::string& error );
}
