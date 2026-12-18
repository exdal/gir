#ifndef GIR_MAP_H
#define GIR_MAP_H

#include "base/gir_arena.h"
#include "gir/gir_common.h"

// Open addressing u64 -> u64 map in an arena. There is no removal.
//
// To deduplicate values that only have a hash, store hash -> index and on a mismatching index
// probe the next key (hash + 1, hash + 2, ...) until the key is missing:
//
//     for (u64 key = hash;; key++) {
//         u64 *index = gir_map_get(&map, key);
//         if (!index) { gir_map_set(arena, &map, key, new_index); break; }
//         if (equal(items[*index], item)) return *index;
//     }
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
