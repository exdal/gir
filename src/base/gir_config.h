#ifndef GIR_CONFIG_H
#define GIR_CONFIG_H

#include "gir/gir_common.h"

#define GIR_VERSION_MAJOR 0
#define GIR_VERSION_MINOR 1
#define GIR_VERSION_PATCH 0

#define GIR_DEFAULT_ARENA_RESERVE GIR_MB(32)
// pages are committed in steps of this as an arena grows, not up front: a cached plan holds its
// arena for many frames
#define GIR_DEFAULT_ARENA_COMMIT GIR_MB(1)

// how many compiled plans a GirContext keeps, the least recently used is dropped first
#define GIR_PLAN_CACHE_SIZE 8
// a GirContext's frame arenas reserve address space no frame outgrows, so they never chain a
// block, which popping back would release and the next frame would reserve again. pages are
// committed as frames reach them and stay committed
#define GIR_FRAME_ARENA_RESERVE GIR_GB(1)
#define GIR_FRAME_ARENA_COMMIT  GIR_MB(1)

#endif
