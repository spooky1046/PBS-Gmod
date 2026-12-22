#pragma once

// The sound map bake in its own process (round 12, stage C; baking.md C3): pbs_baker.exe, as the
// pathing bake already is (acoustics/bake_job.h).
//
// A bake holds 20-30 bytes per air cube at its peak (gm_construct at 16 units: about 1 GB), and a
// crash in it would take the game down. In its own process the game's memory is untouched, a
// cancel is ending that process, and it runs at BelowNormal priority on 2-4 threads.
//
// The game writes a job file (everything Bake reads: the world's solids, terrain and surfaces, the
// materials, seeds, people, sky cameras, doors and settings, plus the cache key and the record),
// starts the baker and reads its status file (step, progress, memory). The baker writes the sound
// map as a regular cache file (cache_file.h; the payload is SoundMap::Pack), which the game then
// loads like a saved bake. Without pbs_baker.exe the game bakes on a worker thread, as before.

#include "bake.h"
#include "../cache/cache_file.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace pbs::soundmap
{
    // The versions a bake is made with (BakeRecord). Bump kBakeVersion when rooms and portals come
    // out differently (old bakes keep working until a new one replaces them), kAcousticsVersion when
    // the reverb maths change in a way RecomputeAcoustics follows, kDoorsVersion when door linking
    // changes (linked at every load anyway).
    inline constexpr uint32_t kBakeVersion = 13;       // geometry (3: doors by map creation ID; 4: hallways as one space, skybox flood; 5: roof cover, wide openings, areaportals, gap rescue, shut doors split rooms, ray reverb; 6: func_brush "Solidity" key read, Ultra adaptive cubes; 7: paired narrow door leaves split rooms; 8: Ultra's fine pass runs on maps its brick table used to refuse; 9: narrow doorways and vents the cubes closed or folded away as specks; 10: thin walls and flat terrain between two cubes, no air outside the map; 11: halls only a teleport reaches; 12: a door parts the room it stands in though another way leads round it; 13: the emptiness round a map isn't its outdoors, small cubes in and round buildings on maps too big for the level)
    inline constexpr uint32_t kAcousticsVersion = 1;
    inline constexpr uint32_t kDoorsVersion = 1;
    // The cache file's settings field for sound maps: fixed at 4 (what beta4 wrote), so every bake
    // since passes the header check and the versions above, inside the payload, decide.
    inline constexpr uint32_t kSoundMapFileKey = 4;

    // The cache key of a sound map file.
    cache::Key SoundMapKey( uint64_t mapChecksum );

    struct BakeJob
    {
        BakeInput input;                // input.world points at the World ReadBakeJob filled
        cache::Key key;
        BakeRecord record;
        int threads = 2;
        bool estimate = false;          // only count the air (EstimateBake), no file
    };

    bool WriteBakeJob( const std::wstring& path, const BakeJob& job, std::string& error );
    bool ReadBakeJob( const std::wstring& path, BakeJob& job, geo::World& world, std::string& error );

    // The baker's status file: one line, rewritten as it goes.
    struct BakeProcessStatus
    {
        std::string step;               // the bake's step; "done" or "failed" at the end
        float progress = 0.0f;
        uint64_t peakBytes = 0;         // the baker's peak memory so far
        uint64_t loadedBytes = 0;       // what it held once the job and its world were read, before any work
        float voxel = 0.0f;
        uint64_t airVoxels = 0;         // estimate jobs: the air counted
        uint64_t zoneAirVoxels = 0;     // ... of it in Ultra's zones (round 13, adaptive.h)
        std::string message;
    };
    bool WriteBakeStatus( const std::wstring& path, const BakeProcessStatus& status );
    bool ReadBakeStatus( const std::wstring& path, BakeProcessStatus& status );

    // A baked map made ready for its file: its record and checksum set, packed.
    void FinishForFile( SoundMap& map, const cache::Key& key, const BakeRecord& record, std::vector<uint8_t>& payload );

    // The baker's side: bake, then write the file (or, for an estimate, only the status).
    bool RunBakeJob( const BakeJob& job, const std::wstring& outPath, const std::wstring& statusPath, std::string& error );

    // The game's side: start the baker on a written job and wait (a worker thread). Each new status
    // goes to onStatus; cancel ends the process. The baker runs in a job object, so it also ends
    // when the game does.
    enum class BakerResult { Done, Failed, Cancelled, Missing };
    BakerResult RunBaker( const std::wstring& exe, const std::wstring& jobPath, const std::wstring& outPath, const std::wstring& statusPath,
                          const std::atomic<bool>& cancel, const std::function<void( const BakeProcessStatus& )>& onStatus,
                          BakeProcessStatus& last, std::string& error );

    // The peak memory (commit) of this process so far.
    uint64_t ProcessPeakBytes();
    uint64_t ProcessBytes();        // ... and what it holds now

    //
    // Estimates (round 12, stage C): time and peak memory of each quality level for this map,
    // before baking. The air is counted with a quick coarse flood; time and memory follow from the
    // air at each level's cube size, with rates measured on real bakes.
    //
    // The same rates are in cl_soundmap.lua (SoundMap.RATES), which makes the estimates.
    struct BakeRates
    {
        // s per air cube in pbs_baker.exe at BelowNormal + EcoQoS (gm_construct at 16: 25 M cubes in
        // 36-39 s; beta4 in game, a worker with EcoQoS: 1.4-1.7 us), after baseSeconds per map.
        double secondsPerAir = 1.5e-6;
        double bytesPerAir = 32.0;      // peak bytes per air cube (baker's peak commit: 28-43 on four maps)
        double baseBytes = 20.0e6;      // whatever the map and its air (beta9: seven maps in the baker)
        double loadedBytes = 44.0e6;    // the map as the baker reads it, when no estimate job said (BakeProcessStatus: 9-35 MB)
        double baseSeconds = 5.0;       // the job, the count, door splits, writing the file
        // Ultra (round 14): its fine pass costs fineBytes times bytesPerAir a cube (its zones' edges cut
        // bricks: 1.16 times the coarse pass's on gm_construct, 1.07 on toska; the larger, as a figure
        // shown too low is the risky one: gm_construct -10 %, toska +13 % against the bake's peak, where
        // 1.1 had -14 % and +9 %; beta9: 1.25, as maps of rooms and halls need more, gm_bigmaze and
        // de_school2 14-17 % over what 1.16 showed, gm_construct_north 8 % under), and keeps the coarse pass meanwhile: heldPerAir bytes a coarse cube of
        // air and heldPerZoneAir a coarse cube of the zones' air (cl_soundmap.lua FINE_BYTES and
        // UltraHeld; TestUltraEstimateRates checks they are the same).
        double fineBytes = 1.25;
        double heldPerAir = 4.0, heldPerZoneAir = 12.0;
    };
    // Air cubes at `voxel`, from a count at `countedVoxel` (volume scaling; within about 5 % on
    // gm_construct between 32 and 16, baking.md).
    double AirAt( double countedAir, float countedVoxel, float voxel );
    // The air count of an estimate job: the bake's quick air estimate (bake.h EstimateAir) when the
    // rooms work provides (a flood at twice the cube size), coarser for big maps. Sets voxelCounted;
    // with zoneAir, also how much of that air lies in Ultra's zones (round 13, adaptive.h).
    bool EstimateAirCount( const BakeInput& in, uint64_t& air, float& voxelCounted, std::string& error, uint64_t* zoneAir = nullptr );
}
