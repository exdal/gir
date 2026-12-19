#ifndef GIR_MAP_H
#define GIR_MAP_H

#include "base/gir_arena.h"
#include "gir/gir_common.h"

// open addressing u64 -> u64 map in an arena, no removal
// to dedupe by hash, store hash -> index and on a mismatch probe key + 1 until the key is missing
typedef struct GirMapSlot GirMapSlot;
struct GirMapSlot {
    u64 key;
    u64 value;
    GIR_BOOL is_used;
};

typedef struct GirMap GirMap;
struct GirMap {
    GirMapSlot *slots;
    u32 cap;
    u32 len;
};

u64 *gir_map_get(const GirMap *map, u64 key);
void gir_map_set(Arena *arena, GirMap *map, u64 key, u64 value);
void gir_map_clear(GirMap *map);

#endif
