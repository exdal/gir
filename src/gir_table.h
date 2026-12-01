#ifndef GIR_TABLE_H
#define GIR_TABLE_H

#include "gir/gir_common.h"
#include "gir/gir_config.h"
#include "gir_arena.h"
#include "gir_hash.h"
#include "gir_vec.h"

typedef struct GirTable GirTable;
typedef struct GirTableSlot GirTableSlot;

#define GIR_TABLE_START ((usize) - 1)

struct GirTableSlot {
    u64 hash;
    u32 value;
    u32 spread;
};
GIR_STATIC_ASSERT(sizeof(GirTableSlot) == 16, gir_table_slot_size);

struct GirTable {
    GirTableSlot *slots;
    usize capacity;
    usize count;
    GirHashSeed seed;
};

usize gir_table_spread(GirHashSeed seed, u64 hash);
void gir_table_init(GirTable *table, GirHashSeed seed);
GIR_BOOL gir_table_insert(Arena *arena, GirTable *table, u64 hash, u32 index);
void gir_table_replace(GirTable *table, usize cursor, u32 index);
void gir_table_clear(GirTable *table);
void gir_table_free(GirTable *table);

static inline GIR_BOOL
gir_table_next(const GirTable *table, u64 hash, usize *cursor, u32 *index) {
    if (table->capacity == 0) {
        return false;
    }

    const usize mask = table->capacity - 1;
    const GIR_BOOL first = *cursor == GIR_TABLE_START;
    usize slot = (first ? gir_table_spread(table->seed, hash) : *cursor + 1) & mask;
    for (;; slot = (slot + 1) & mask) {
        const GirTableSlot *entry = &table->slots[slot];
        if (entry->value == 0) {
            return false;
        } else if (entry->hash == hash) {
            *cursor = slot;
            *index = entry->value - 1;
            return true;
        }
    }
}

static inline GIR_BOOL
gir_table_find(const GirTable *table, u64 hash, u32 *index) {
    usize cursor = GIR_TABLE_START;
    return gir_table_next(table, hash, &cursor, index);
}

static inline GIR_BOOL
gir_table_append(Arena *arena, GirTable *table, GIR_BOOL pushed, u64 hash, const void *keys) {
    return pushed &&
           gir_table_insert(arena, table, hash, (u32)gir_vec_length(*(void *const *)keys) - 1);
}

#define GIR_MAP(K, V)                                                                              \
    struct {                                                                                       \
        GirTable table;                                                                            \
        K *keys;                                                                                   \
        V *values;                                                                                 \
    }
#define GIR_SET(K)                                                                                 \
    struct {                                                                                       \
        GirTable table;                                                                            \
        K *keys;                                                                                   \
    }

#define gir_map_new(map, arena)                                                                    \
    (gir_table_init(&(map)->table, ((GirHashSeed){GIR_HASH_SEED, GIR_HASH_SEED})),                 \
     gir_vec_new((arena), (map)->keys, GIR_TABLE_MINIMUM) &&                                       \
         gir_vec_new((arena), (map)->values, GIR_TABLE_MINIMUM))
#define gir_set_new(set, arena)                                                                    \
    (gir_table_init(&(set)->table, ((GirHashSeed){GIR_HASH_SEED, GIR_HASH_SEED})),                 \
     gir_vec_new((arena), (set)->keys, GIR_TABLE_MINIMUM))
#define gir_map_find(id, map, key, index)                                                          \
    gir_table_find(&(map)->table, id##_table_hash(key), (index))
#define gir_map_insert(id, map, arena, key, value)                                                 \
    gir_table_append(                                                                              \
        (arena),                                                                                   \
        &(map)->table,                                                                             \
        gir_vec_push((arena), (map)->keys, (key)) &&                                               \
            gir_vec_push((arena), (map)->values, (value)),                                         \
        id##_table_hash(key),                                                                      \
        &(map)->keys                                                                               \
    )
#define gir_map_delete(map)                                                                        \
    (gir_table_free(&(map)->table), gir_vec_delete((map)->keys), gir_vec_delete((map)->values))
#define gir_map_clear(map)                                                                         \
    (gir_table_clear(&(map)->table), gir_vec_clear((map)->keys), gir_vec_clear((map)->values))
#define gir_set_find gir_map_find
#define gir_set_insert(id, set, arena, key)                                                        \
    gir_table_append(                                                                              \
        (arena),                                                                                   \
        &(set)->table,                                                                             \
        gir_vec_push((arena), (set)->keys, (key)),                                                 \
        id##_table_hash(key),                                                                      \
        &(set)->keys                                                                               \
    )
#define gir_set_delete(set) (gir_table_free(&(set)->table), gir_vec_delete((set)->keys))
#define gir_set_clear(set)  (gir_table_clear(&(set)->table), gir_vec_clear((set)->keys))

static inline u64
gir_pointer_table_hash(const void *key) {
    return gir_hash_key(key);
}

static inline u64
gir_u64_table_hash(u64 key) {
    return key;
}

#endif
