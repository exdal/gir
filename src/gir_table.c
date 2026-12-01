#include "gir_table.h"

#include "gir/gir_config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const u64 GIR_SIPHASH_START[4] = {
    0x736f6d6570736575ull, 0x646f72616e646f6dull, 0x6c7967656e657261ull, 0x7465646279746573ull
};

static u64
gir_siphash_rotate(u64 value, u32 by) {
    return value << by | value >> (64 - by);
}

static void
gir_siphash_round(u64 *v) {
    v[0] += v[1];
    v[1] = gir_siphash_rotate(v[1], 13) ^ v[0];
    v[0] = gir_siphash_rotate(v[0], 32);
    v[2] += v[3];
    v[3] = gir_siphash_rotate(v[3], 16) ^ v[2];
    v[0] += v[3];
    v[3] = gir_siphash_rotate(v[3], 21) ^ v[0];
    v[2] += v[1];
    v[1] = gir_siphash_rotate(v[1], 17) ^ v[2];
    v[2] = gir_siphash_rotate(v[2], 32);
}

static void
gir_siphash_word(u64 *v, u64 word) {
    v[3] ^= word;
    gir_siphash_round(v);
    v[0] ^= word;
}

static void
gir_table_panic(void) {
    fprintf(stderr, "gir: fatal table allocation failure\n");
    abort();
}

usize
gir_table_spread(GirHashSeed seed, u64 hash) {
    u64 v[4];
    for (u32 i = 0; i < 4; i++) {
        v[i] = GIR_SIPHASH_START[i] ^ (i & 1 ? seed.k1 : seed.k0);
    }
    gir_siphash_word(v, hash);
    gir_siphash_word(v, 8ull << 56);
    v[2] ^= 0xff;
    for (u32 i = 0; i < 3; i++) {
        gir_siphash_round(v);
    }
    return (usize)(v[0] ^ v[1] ^ v[2] ^ v[3]);
}

void
gir_table_init(GirTable *table, GirHashSeed seed) {
    memset(table, 0, sizeof *table);
    table->seed = seed;
}

static void
gir_table_place(GirTableSlot *slots, usize capacity, u64 hash, u32 spread, u32 value) {
    const usize mask = capacity - 1;
    usize slot = spread & mask;
    while (slots[slot].value != 0) {
        slot = (slot + 1) & mask;
    }
    slots[slot].hash = hash;
    slots[slot].value = value;
    slots[slot].spread = spread;
}

GIR_BOOL
gir_table_insert(Arena *arena, GirTable *table, u64 hash, u32 index) {
    if (index == 0xffffffffu) {
        gir_table_panic();
    }

    if ((table->count + 1) * 2 > table->capacity) {
        const usize old = table->capacity;
        const usize size = old ? old * 2 : GIR_TABLE_MINIMUM;
        GirTableSlot *slots = (GirTableSlot *)
            arena_push(arena, sizeof(GirTableSlot) * size, __alignof__(GirTableSlot), (GIR_BOOL)1);
        usize empty = 0;
        for (; empty < old && table->slots[empty].value != 0; empty++) {}
        for (usize i = 1; i <= old; i++) {
            const GirTableSlot *entry = &table->slots[(empty + i) & (old - 1)];
            if (entry->value == 0) {
                continue;
            }
            gir_table_place(slots, size, entry->hash, entry->spread, entry->value);
        }

        table->slots = slots;
        table->capacity = size;
    }

    const u32 spread = (u32)gir_table_spread(table->seed, hash);
    gir_table_place(table->slots, table->capacity, hash, spread, index + 1);
    table->count++;

    return true;
}

void
gir_table_replace(GirTable *table, usize cursor, u32 index) {
    table->slots[cursor].value = index + 1;
}

void
gir_table_clear(GirTable *table) {
    if (table->capacity != 0) {
        memset(table->slots, 0, sizeof(GirTableSlot) * table->capacity);
    }

    table->count = 0;
}

void
gir_table_free(GirTable *table) {
    // The backing block is arena-owned; memory is reclaimed by arena_clear/arena_release.
    gir_table_init(table, table->seed);
}
