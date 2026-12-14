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

    // Parts hashed one after another in increasing index (value = Hash( part, value ^ index ), empty
    // parts left out), each as it arrives (round 14: the map's version, map_bindings.cpp, lump by lump
    // instead of all at once in MapParse's frame: 35 ms on toska). A part at or below the last
    // index clears `ordered`: the parts must then be hashed again all together.
    struct HashChain
    {
        uint64_t value = 0;
        int last = -1;
        bool ordered = false;
        void Start( uint64_t seed ) { value = seed; last = -1; ordered = true; }
        void Add( int index, const uint8_t* data, size_t size )
        {
            if ( index <= last ) ordered = false;
            if ( index > last ) last = index;
            if ( ordered && size ) value = Hash( data, size, value ^ uint64_t( index ) );
        }
    };

    bool Write( const std::wstring& path, const Key& key, const std::vector<uint8_t>& payload, std::string& error, Fault fault = Fault::None );

    // Reads and validates. On failure, `error` says why ("missing", "corrupt", "other map", ...).
    bool Read( const std::wstring& path, const Key& key, std::vector<uint8_t>& payload, std::string& error );
}
