#pragma once

// A sound map made ready for use off the game thread (round 13).
//
// In beta5 a saved bake was read, unpacked and linked on the game thread (pbs.SoundMapLoad: about
// 185 ms on gm_mallparking_plus at 16 units and gm_boreas at 36, nearly all of it unpacking the
// grid), and every map in use got its Propagator built on the game thread when the engine took it
// (Engine::SetSoundMap). Now the worker that loads the map does all of that, Propagator included,
// and hands over a ready map: the game thread only takes copies of the Propagator (the engine's and
// the occlusion worker's own, for their door states), which is a few small arrays.

#include "propagation.h"
#include "../cache/cache_file.h"

#include <memory>
#include <string>
#include <vector>

namespace pbs::soundmap
{
    struct ReadyMap
    {
        std::shared_ptr<const SoundMap> map;
        // Built from `map` with every door open, and never changed afterwards: take a copy to use it
        // (Engine::SetSoundMap, Occlusion::SetSoundMap). It reads `map`, which must outlive it.
        std::shared_ptr<const Propagator> propagator;
    };

    // Builds the map's Propagator (any thread).
    ReadyMap Prepare( std::shared_ptr<const SoundMap> map );

    // A whole load, for a worker thread: the file read and checked (header, this map, payload hash),
    // unpacked (every index checked, the grid compacted), its doors linked (to `doors`, the doors as
    // the server lists them this session; null: the bake's own), its reverb recomputed for the
    // materials as they are now, and prepared. False with `error` when the file is missing or bad.
    bool LoadReady( const std::wstring& path, const cache::Key& key, const std::vector<Door>* doors,
                    const std::vector<BakedMaterial>& materials, ReadyMap& out, std::string& error );
}
