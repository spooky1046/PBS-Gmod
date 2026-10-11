#pragma once

// Lua bindings for map processing (plan A14, A15): reading the BSP, building the world on a
// worker thread, materials, occlusion queries and moving objects.

#include "GarrysMod/Lua/Interface.h"

namespace pbs
{
    class Engine;

    // Adds the map functions to the table on top of the Lua stack.
    void RegisterMapFunctions( GarrysMod::Lua::ILuaBase* LUA );

    // Which engine the bindings talk to (nullptr when there is none).
    void SetMapEngine( Engine* engine );

    // Cancels and joins a running build and drops all map state. Called before the engine
    // shuts down.
    void ShutdownMaps();
}
