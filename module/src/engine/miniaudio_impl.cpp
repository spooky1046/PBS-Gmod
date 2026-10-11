// The single translation unit that compiles miniaudio. Only the WASAPI and null backends
// are built: PBS is Windows-only, and the null backend lets tests run without a device.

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
#include <miniaudio.h>
#pragma warning( pop )
