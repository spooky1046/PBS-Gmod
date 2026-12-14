#pragma once

// Reverb times measured with rays during the bake (round 12, stage B4; reverb_rays.md option 5).
//
// Step 7 of the bake gives every acoustic space an analytic reverb time: Eyring on the voxel model
// (volume, cube faces by material, every opening and sky face a perfect absorber). That is right
// for a closed, simple room and wrong for odd ones: a courtyard (sound leaves upwards, but the walls
// keep some of it), an open-sided hall, a room opening into another (energy comes back), slanted or
// curved walls (cube stairs count too much surface), mixed materials (where sound really lands).
//
// Here, from a few points in each acoustic space (Region::space, not its cells), rays bounce through
// the whole map's real geometry (brushes, prop hulls, terrain): each hit takes the material's
// absorption per band and reflects diffusely by its scattering, specularly otherwise; the sky and the
// world's edge swallow them. Each ray travels about `window` mean free paths. Measured per space
// (Kuttruff, Room Acoustics, ch. 4.3 and 9.6):
//  - the decay curve: the energy still inside the space over time (a ray that leaves stops counting,
//    and counts again if it comes back), its slope fitted from the first reflections on; that gives
//    the reverb time (the default);
//  - the statistics: the mean free path inside the space and the mean absorption per event (a wall
//    hit, or leaving: a full absorber; coming back: one less), then Eyring on those.
// Air absorption is added to both as in step 7. Outdoor spaces (and open air whose boundary is
// mostly openings), and any space without a usable measurement, keep their analytic time, so this
// only ever refines step 7.
//
// Measured (rays_probe, round 12): closed boxes within 1-5 % of a 400-mean-free-path trace's T20;
// Fazbear's Forgotten (158 spaces) 1.5 s on 4 threads, toska (197) 2.3 s.

#include "sound_map.h"
#include "../acoustics/occlusion.h"
#include "../geometry/world.h"

#include <atomic>
#include <cstdint>
#include <vector>

namespace pbs::soundmap
{
    struct RoomRaySettings
    {
        int rays = 2000;            // per acoustic space, spread over the start points
        int points = 8;             // start points per space: random air cubes in it
        float window = 24.0f;       // how far each ray travels, in the space's mean free paths (step 7's 4V/S)
        int maxBounces = 96;        // per ray, at most
        int threads = 0;            // 0: up to 4 (and at most the hardware threads less one)
        // How a space's time is taken from the trace: its decay curve's slope (true), or Kuttruff's
        // statistics with Eyring (false).
        bool decayFit = true;
        bool outdoors = false;      // measure outdoor spaces too (probes; they keep step 7's time otherwise)
        bool keepCurves = false;    // fill SpaceRays::curve (probes)
    };

    // One space's measurement (optional output, for probes and tests).
    struct SpaceRays
    {
        int space = -1;
        bool measured = false;
        float eyring[ 3 ] = { 0, 0, 0 };        // s, step 7's analytic time (before)
        float decayFit[ 3 ] = { 0, 0, 0 };      // s, from the decay curve's slope
        float statistics[ 3 ] = { 0, 0, 0 };    // s, Eyring on the measured mean free path and absorption
        float meanFreePath = 0.0f;              // m, inside the space, measured
        float fallDb = 0.0f;                    // dB the mid-band curve fell within the window
        float windowMetres = 0.0f;
        uint64_t segments = 0;
        float binMetres = 0.0f;
        std::vector<float> curve[ 3 ];          // dB per bin, energy inside the space (keepCurves)
    };

    struct RoomRayStats
    {
        double seconds = 0.0;
        uint64_t segments = 0;      // ray segments traced
        uint32_t spaces = 0, measured = 0;
        uint32_t startedInside = 0; // reflections that began inside a solid (geometry leaks), counted
        int threads = 0;
    };

    // Measures every acoustic space of a baked map (regions, voxel grid and Region::space set) and
    // writes the result into each of its cells: reverbTime (per band) and meanFreePath. Spaces it
    // can't measure keep what they had. Returns false only when cancelled.
    bool MeasureRoomReverb( const geo::World& world, const std::vector<AcousticMaterial>& materials, SoundMap& map,
                            const RoomRaySettings& settings, RoomRayStats* stats = nullptr,
                            std::vector<SpaceRays>* details = nullptr, const std::atomic<bool>* cancel = nullptr );

    // The bake's extra threads (these rays; the clearance, bake.cpp: round 14) take the calling
    // thread's priority: CallerPriority on it, MatchCallerPriority on each worker.
    int CallerPriority();
    void MatchCallerPriority( int callerPriority );
}
