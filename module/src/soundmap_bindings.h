#pragma once

// Lua bindings for the sound map (PBS 2): baking, saving, loading and queries
// (soundmap_bindings.cpp lists the functions).

#include "GarrysMod/Lua/Interface.h"
#include "acoustics/occlusion.h"
#include "geometry/world.h"
#include "soundmap/handover.h"
#include "soundmap/sound_map.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace pbs
{
    // Where the bindings get the current map from (map_bindings.cpp provides it).
    struct SoundMapSource
    {
        std::function<std::shared_ptr<const geo::World>()> world;   // null until the map is active
        std::function<std::vector<AcousticMaterial>()> materials;
        std::function<std::string()> mapName;
        std::function<std::wstring( const char* )> dataFolder;      // data/pbs/<sub>/ with a trailing slash
        std::function<uint64_t( const geo::World& )> checksum;
        std::function<std::vector<Vec3>()> mapSeeds;                 // places people can be, from the map file (spawn points, static props, brush entities)
        std::function<std::vector<Vec3>()> teleports;                // where the map teleports people to (beta9)
        std::function<std::vector<Vec3>()> skyCameras;               // the 3D skybox's camera(s), from the map file
        std::function<std::vector<geo::AreaPortal>()> areaPortals;   // the map's own areaportals (round 12, A3), from the map file
        // The sound map in use changed (null: none): hand it to the engine, with its Propagator built
        // where it was loaded (round 13: copy it, don't build one). Game thread.
        std::function<void( std::shared_ptr<const soundmap::SoundMap>, std::shared_ptr<const soundmap::Propagator> )> onChange;
        // A door of the sound map opened or shut (its index there, 0 shut .. 1 open). Game thread.
        std::function<void( int, float )> setDoor;
    };
    void SetSoundMapSource( const SoundMapSource& source );

    void RegisterSoundMapFunctions( GarrysMod::Lua::ILuaBase* LUA );

    // The loaded or freshly baked sound map (null when there is none), and with its Propagator.
    std::shared_ptr<const soundmap::SoundMap> CurrentSoundMap();
    soundmap::ReadyMap CurrentReadySoundMap();

    // Cancels a running bake and forgets the map (map change, engine shutdown).
    void ShutdownSoundMap();
}
