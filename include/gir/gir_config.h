#ifndef GIR_CONFIG_H
#define GIR_CONFIG_H

#include "gir_common.h"

#define GIR_VERSION_MAJOR 0
#define GIR_VERSION_MINOR 1
#define GIR_VERSION_PATCH 0

#define GIR_DEFAULT_ARENA_RESERVE GIR_MB(32)
#define GIR_DEFAULT_ARENA_COMMIT  GIR_MB(31)

// Minimum number of slots a table should start with.
#define GIR_TABLE_MINIMUM 16

// Ratio of slots to entries above which clearing a table frees the slots.
#define GIR_TABLE_SHRINK_FACTOR 8

#endif
