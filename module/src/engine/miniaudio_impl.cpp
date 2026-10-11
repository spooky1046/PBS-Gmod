// The single translation unit that compiles miniaudio. Only the WASAPI and null backends
// are built: PBS is Windows-only, and the null backend lets tests run without a device.
// OGG Vorbis decoding comes from stb_vorbis, included around miniaudio as its docs describe.

#define MA_ENABLE_ONLY_SPECIFIC_BACKENDS
#define MA_ENABLE_WASAPI
#define MA_ENABLE_NULL
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE
#define MINIAUDIO_IMPLEMENTATION

#pragma warning( push, 0 )
#define STB_VORBIS_HEADER_ONLY
#include <extras/stb_vorbis.c>
#include <miniaudio.h>
#undef STB_VORBIS_HEADER_ONLY
#include <extras/stb_vorbis.c>
#pragma warning( pop )
