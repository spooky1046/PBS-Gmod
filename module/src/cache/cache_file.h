#pragma once

// Baked-data cache files (plan A15), written by the module itself with C++ file IO under
// garrysmod/data/pbs/cache/ as .dat (Lua's file.Write rejects .bin; .dat names keep the files
// listable and deletable from Lua).
//
// - Atomic: written to <name>.tmp, flushed to disk, then renamed over the old file. A write
//   that fails or is interrupted never replaces a good cache.
// - Validated before use: magic, format version, map checksum, settings/material version,
//   Steam Audio version, payload size and a payload hash. Anything off -> rebuild.

#include <cstdint>
#include <string>
#include <vector>

namespace pbs::cache
{
    constexpr uint32_t kFormatVersion = 1;

    struct Key
    {
        std::string kind;                // "pathing", ...
        uint64_t mapChecksum = 0;        // of the BSP lumps PBS reads
        uint32_t settingsVersion = 0;    // bake settings and material table
        uint32_t steamAudioVersion = 0;
    };

    // Test hooks: make the next write fail part-way.
    enum class Fault
    {
        None,
        Interrupt,   // stop after half the payload, as if the game were closed mid-write
        DiskFull,    // the write comes up short
    };

    uint64_t Hash( const uint8_t* data, size_t size, uint64_t seed = 0xcbf29ce484222325ull );

    bool Write( const std::wstring& path, const Key& key, const std::vector<uint8_t>& payload, std::string& error, Fault fault = Fault::None );

    // Reads and validates. On failure, `error` says why ("missing", "corrupt", "other map", ...).
    bool Read( const std::wstring& path, const Key& key, std::vector<uint8_t>& payload, std::string& error );
}
