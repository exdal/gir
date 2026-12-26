#ifndef GIR_CONFIG_H
#define GIR_CONFIG_H

#include "gir/gir_common.h"

#define GIR_VERSION_MAJOR 0
#define GIR_VERSION_MINOR 1
#define GIR_VERSION_PATCH 0

// wasm takes all that is reserved, so there arenas start small and chain blocks as they grow
#if defined(__EMSCRIPTEN__)
#define GIR_DEFAULT_ARENA_RESERVE GIR_MB(1)
#else
#define GIR_DEFAULT_ARENA_RESERVE GIR_MB(32)
#endif
// pages commit in steps as an arena grows, since a cached plan holds its arena for many frames
#define GIR_DEFAULT_ARENA_COMMIT GIR_MB(1)

// how many compiled plans a GirContext keeps, the least recently used is dropped first
#define GIR_PLAN_CACHE_SIZE 8
// frame arenas reserve address space no frame outgrows, so none chains a block
// pages commit as frames reach them and stay committed
#if defined(__EMSCRIPTEN__)
#define GIR_FRAME_ARENA_RESERVE GIR_MB(4)
#else
#define GIR_FRAME_ARENA_RESERVE GIR_GB(1)
#endif
#define GIR_FRAME_ARENA_COMMIT GIR_MB(1)

#endif
