#include "base/gir_array.h"
#include "base/gir_hash.h"
#include "base/gir_map.h"

#include "test.h"
#include <string.h>

static void
test_arena_push_array_zeroes(void) {
    Arena *arena = ARENA_ALLOC();
    u8 *dirty = push_array_no_zero(arena, u8, 4096);
    memset(dirty, 0xff, 4096);
    arena_pop(arena, 4096);

    const u8 *zeroed = push_array(arena, u8, 4096);
    GIR_BOOL is_zero = true;
    for (u32 i = 0; i < 4096; i++) {
        is_zero &= zeroed[i] == 0;
    }

    CHECK(is_zero);
    arena_release(arena);
}

static void
test_arena_temp(void) {
    Arena *arena = ARENA_ALLOC();
    push_array(arena, u32, 16);
    const u64 pos = arena_pos(arena);

    const Temp temp = temp_begin(arena);
    push_array(arena, u32, 1024);
    CHECK(arena_pos(arena) > pos);
    temp_end(temp);
    CHECK(arena_pos(arena) == pos);
    arena_release(arena);
}

static void
test_arena_large_push(void) {
    Arena *arena = ARENA_ALLOC();
    const u64 pos = arena_pos(arena);
    const u64 size = GIR_MB(64);

    u8 *big = arena_push(arena, size, 64, false);
    big[0] = 1;
    big[size - 1] = 2;
    CHECK(big[0] == 1 && big[size - 1] == 2);
    CHECK(arena->current != arena);
    CHECK(arena_pos(arena) >= pos + size);

    arena_pop_to(arena, pos);
    CHECK(arena->current == arena);
    CHECK(arena_pos(arena) == pos);
    arena_release(arena);
}

typedef GIR_ARRAY(int) IntArray;

static void
test_array_push(void) {
    Arena *arena = ARENA_ALLOC();
    IntArray array = {0};
    CHECK(array.len == 0);

    for (int i = 0; i < 1000; i++) {
        gir_array_push(arena, &array, i * 7);
    }

    CHECK(array.len == 1000);
    GIR_BOOL is_intact = true;
    for (int i = 0; i < 1000; i++) {
        is_intact &= array.data[i] == i * 7;
    }

    CHECK(is_intact);
    arena_release(arena);
}

static void
test_array_reserve(void) {
    Arena *arena = ARENA_ALLOC();
    IntArray array = {0};
    for (int i = 0; i < 10; i++) {
        gir_array_push(arena, &array, i);
    }

    gir_array_reserve(arena, &array, 5000);
    CHECK(array.cap >= 5000);
    CHECK(array.len == 10);
    GIR_BOOL is_intact = true;
    for (int i = 0; i < 10; i++) {
        is_intact &= array.data[i] == i;
    }

    CHECK(is_intact);
    arena_release(arena);
}

static void
test_map_basic(void) {
    Arena *arena = ARENA_ALLOC();
    GirMap map = {0};
    CHECK(gir_map_get(&map, 1) == GIR_NULLPTR);

    gir_map_set(arena, &map, 1, 100);
    gir_map_set(arena, &map, 2, 200);
    CHECK(map.len == 2);
    CHECK(*gir_map_get(&map, 1) == 100);
    CHECK(*gir_map_get(&map, 2) == 200);
    CHECK(gir_map_get(&map, 3) == GIR_NULLPTR);

    gir_map_set(arena, &map, 1, 111);
    CHECK(map.len == 2);
    CHECK(*gir_map_get(&map, 1) == 111);
    arena_release(arena);
}

static void
test_map_extreme_keys(void) {
    Arena *arena = ARENA_ALLOC();
    GirMap map = {0};
    gir_map_set(arena, &map, 0, 10);
    gir_map_set(arena, &map, (u64)-1, 20);
    CHECK(map.len == 2);
    CHECK(*gir_map_get(&map, 0) == 10);
    CHECK(*gir_map_get(&map, (u64)-1) == 20);
    arena_release(arena);
}

static void
test_map_growth(void) {
    Arena *arena = ARENA_ALLOC();
    GirMap map = {0};
    for (u64 i = 0; i < 10000; i++) {
        gir_map_set(arena, &map, i, i * 3);
    }

    CHECK(map.len == 10000);
    GIR_BOOL is_intact = true;
    for (u64 i = 0; i < 10000; i++) {
        const u64 *value = gir_map_get(&map, i);
        is_intact &= value && *value == i * 3;
    }

    CHECK(is_intact);
    arena_release(arena);
}

static void
test_map_clear(void) {
    Arena *arena = ARENA_ALLOC();
    GirMap map = {0};
    for (u64 i = 0; i < 100; i++) {
        gir_map_set(arena, &map, i, i);
    }

    gir_map_clear(&map);
    CHECK(map.len == 0);
    CHECK(gir_map_get(&map, 5) == GIR_NULLPTR);

    gir_map_set(arena, &map, 5, 50);
    CHECK(*gir_map_get(&map, 5) == 50);
    arena_release(arena);
}

typedef struct Item Item;
struct Item {
    u64 hash;
    u32 id;
};

typedef GIR_ARRAY(Item) ItemArray;

static u32
intern_item(Arena *arena, GirMap *map, ItemArray *items, Item item) {
    u64 key = item.hash;
    while (true) {
        const u64 *index = gir_map_get(map, key);
        if (!index) {
            break;
        }

        if (items->data[*index].id == item.id) {
            return (u32)*index;
        }

        key++;
    }

    const u32 index = items->len;
    gir_array_push(arena, items, item);
    gir_map_set(arena, map, key, index);

    return index;
}

static void
test_map_chained_keys(void) {
    Arena *arena = ARENA_ALLOC();
    GirMap map = {0};
    ItemArray items = {0};
    const u64 shared_hash = gir_hash_u64(GIR_HASH_SEED, 42);

    const u32 a = intern_item(arena, &map, &items, (Item){.hash = shared_hash, .id = 1});
    const u32 b = intern_item(arena, &map, &items, (Item){.hash = shared_hash, .id = 2});
    const u32 c = intern_item(arena, &map, &items, (Item){.hash = shared_hash + 1, .id = 3});
    CHECK(a != b);
    CHECK(c != a && c != b);
    CHECK(items.len == 3);

    CHECK(intern_item(arena, &map, &items, (Item){.hash = shared_hash, .id = 1}) == a);
    CHECK(intern_item(arena, &map, &items, (Item){.hash = shared_hash, .id = 2}) == b);
    CHECK(intern_item(arena, &map, &items, (Item){.hash = shared_hash + 1, .id = 3}) == c);
    CHECK(items.len == 3);
    arena_release(arena);
}

int
main(void) {
    test_arena_push_array_zeroes();
    test_arena_temp();
    test_arena_large_push();
    test_array_push();
    test_array_reserve();
    test_map_basic();
    test_map_extreme_keys();
    test_map_growth();
    test_map_clear();
    test_map_chained_keys();

    return gir_test_failed;
}
