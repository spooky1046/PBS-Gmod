#pragma once

#include <string>

namespace pbs
{
    // Loads phonon.dll from the folder this module was loaded from (garrysmod/lua/bin), by
    // full path, before any delay-loaded Steam Audio call runs. Returns false and fills
    // `error` if the file is missing or fails to load.
    bool LoadSteamAudio( std::string& error );

    // Called after every Steam Audio object has been released. Keeps the library loaded: its
    // ray tracer's worker threads outlive those objects (loader.cpp).
    void UnloadSteamAudio();

    bool IsSteamAudioLoaded();

    // Full path of the folder containing this module, with a trailing backslash.
    std::wstring ModuleDirectory();

    // Process-wide counter that survives this DLL being unloaded and reloaded (kept in an
    // environment variable of the GMod process). Used to tell whether GMod reloads client
    // modules on map change (hypothesis H-23).
    int BumpProcessOpenCount();
}
