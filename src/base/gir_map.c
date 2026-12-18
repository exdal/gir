#include "base/gir_map.h"

#include "base/gir_hash.h"

#include <string.h>

static GirMapSlot *
gir_map_find_slot(GirMapSlot *slots, u32 cap, u64 key) {
    const u32 mask = cap - 1;
    for (u32 i = (u32)gir_hash_mix(key) & mask;; i = (i + 1) & mask) {
        GirMapSlot *slot = &slots[i];
        if (!slot->is_used || slot->key == key) {
            return slot;
        }
    }
}

u64 *
gir_map_get(const GirMap *map, u64 key) {
    if (map->len == 0) {
        return GIR_NULLPTR;
    }

    GirMapSlot *slot = gir_map_find_slot(map->slots, map->cap, key);

    return slot->is_used ? &slot->value : GIR_NULLPTR;
}

static void
gir_map_grow(Arena *arena, GirMap *map) {
    const u32 cap = map->cap ? map->cap * 2 : 16;
    GirMapSlot *slots = arena_push(arena, sizeof(GirMapSlot) * cap, GIR_ALIGNOF(GirMapSlot), true);
    for (u32 i = 0; i < map->cap; i++) {
        const GirMapSlot *old = &map->slots[i];
        if (old->is_used) {
            *gir_map_find_slot(slots, cap, old->key) = *old;
        }
    }

    map->slots = slots;
    map->cap = cap;
}

void
gir_map_set(Arena *arena, GirMap *map, u64 key, u64 value) {
    if ((map->len + 1) * 4 > map->cap * 3) {
        gir_map_grow(arena, map);
    }

    GirMapSlot *slot = gir_map_find_slot(map->slots, map->cap, key);
    if (!slot->is_used) {
        map->len++;
    }

    *slot = (GirMapSlot){.key = key, .value = value, .is_used = true};
}

void
gir_map_clear(GirMap *map) {
    if (map->cap != 0) {
        memset(map->slots, 0, sizeof(GirMapSlot) * map->cap);
    }

    map->len = 0;
}
