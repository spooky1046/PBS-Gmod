#pragma once

// LZMA unpacking for compressed maps (beta9). bspzip -repack packs a map's lumps one by one, each
// behind Valve's own header (lzma_header_t, Source SDK 2013 public/tier1/lzmaDecoder.h): "LZMA",
// the unpacked size, the packed size, 5 bytes of LZMA properties, then a plain LZMA stream.

#include <cstddef>
#include <cstdint>
#include <vector>

namespace pbs::geo
{
    // Whether the bytes start with Valve's header.
    bool IsPackedLump( const uint8_t* data, size_t size );
    // Unpacks one. False when it is damaged or says it is bigger than maxSize; never reads or writes
    // out of bounds, whatever the bytes are.
    bool UnpackLump( const uint8_t* data, size_t size, size_t maxSize, std::vector<uint8_t>& out );
}
