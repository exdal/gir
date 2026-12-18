#include "base/gir_virtual_block.h"

#include "test.h"

#define LIVE_CAP 512

typedef struct Live Live;
struct Live {
    GirVirtualAllocation allocation;
    u64 offset;
    u64 size;
};

typedef struct Lives Lives;
struct Lives {
    Live data[LIVE_CAP];
    u32 len;
};

static u32
next_random(u32 *state) {
    *state = *state * 1664525u + 1013904223u;

    return *state >> 8;
}

static GIR_BOOL
is_disjoint(const Lives *lives, u64 offset, u64 size) {
    for (u32 i = 0; i < lives->len; i++) {
        const Live *live = &lives->data[i];
        if (offset < live->offset + live->size && live->offset < offset + size) {
            return false;
        }
    }

    return true;
}

static GIR_BOOL
allocate(GirVirtualBlock *block, Lives *lives, const GirVirtualAllocationInfo *info) {
    GirVirtualAllocation allocation;
    u64 offset;
    if (!gir_virtual_allocate(block, info, &allocation, &offset)) {
        CHECK(allocation == 0);

        return false;
    }

    const u64 alignment = info->alignment ? info->alignment : 1;
    CHECK(allocation != 0);
    CHECK(offset % alignment == 0);
    CHECK(offset + info->size <= gir_virtual_block_size(block));
    CHECK(gir_virtual_allocation_offset(block, allocation) == offset);
    CHECK(is_disjoint(lives, offset, info->size));
    lives->data[lives->len++] = (Live){allocation, offset, info->size};

    return true;
}

static void
release(GirVirtualBlock *block, Lives *lives, u32 index) {
    gir_virtual_free(block, lives->data[index].allocation);
    lives->len--;
    lives->data[index] = lives->data[lives->len];
}

static u64
live_size(const Lives *lives) {
    u64 size = 0;
    for (u32 i = 0; i < lives->len; i++) {
        size += lives->data[i].size;
    }

    return size;
}

static void
test_tlsf_fill_and_merge(void) {
    GirVirtualBlock *block = gir_virtual_block_new(1024, GIR_VIRTUAL_ALGORITHM_TLSF);
    Lives lives = {0};
    for (u32 i = 0; i < 8; i++) {
        CHECK(allocate(block, &lives, &(GirVirtualAllocationInfo){.size = 128}));
    }

    CHECK(gir_virtual_block_free_size(block) == 0);
    CHECK(!allocate(block, &lives, &(GirVirtualAllocationInfo){.size = 1}));
    CHECK(gir_virtual_block_validate(block));

    release(block, &lives, 3);
    release(block, &lives, 1);
    CHECK(gir_virtual_block_free_size(block) == 256);
    CHECK(gir_virtual_block_validate(block));
    while (lives.len != 0) {
        release(block, &lives, 0);
        CHECK(gir_virtual_block_validate(block));
    }

    CHECK(gir_virtual_block_is_empty(block));
    CHECK(gir_virtual_block_free_size(block) == 1024);
    CHECK(allocate(block, &lives, &(GirVirtualAllocationInfo){.size = 1024}));
    gir_virtual_block_free(block);
}

static void
test_tlsf_alignment(void) {
    GirVirtualBlock *block = gir_virtual_block_new(1 << 20, GIR_VIRTUAL_ALGORITHM_TLSF);
    Lives lives = {0};
    CHECK(allocate(block, &lives, &(GirVirtualAllocationInfo){.size = 3}));
    CHECK(allocate(block, &lives, &(GirVirtualAllocationInfo){.size = 100, .alignment = 256}));
    CHECK(lives.data[1].offset == 256);
    CHECK(allocate(block, &lives, &(GirVirtualAllocationInfo){.size = 5}));
    CHECK(lives.data[2].offset == 3);
    CHECK(gir_virtual_block_validate(block));
    CHECK(gir_virtual_block_free_size(block) == (1 << 20) - live_size(&lives));
    gir_virtual_block_free(block);
}

static void
test_tlsf_random(GirVirtualStrategy strategy) {
    const u64 size = 1 << 22;
    GirVirtualBlock *block = gir_virtual_block_new(size, GIR_VIRTUAL_ALGORITHM_TLSF);
    Lives lives = {0};
    u32 state = 7 + strategy;
    for (u32 step = 0; step < 4000; step++) {
        const GIR_BOOL is_allocating =
            lives.len == 0 || (lives.len < LIVE_CAP && next_random(&state) % 3 != 0);
        if (is_allocating) {
            const GirVirtualAllocationInfo info = {
                .size = 1 + next_random(&state) % (next_random(&state) % 2 ? 300 : 40000),
                .alignment = (u64)1 << (next_random(&state) % 9),
                .strategy = strategy,
            };
            allocate(block, &lives, &info);
        } else {
            release(block, &lives, next_random(&state) % lives.len);
        }

        if (step % 64 == 0) {
            CHECK(gir_virtual_block_validate(block));
        }
    }

    CHECK(gir_virtual_block_validate(block));
    CHECK(gir_virtual_block_free_size(block) == size - live_size(&lives));
    gir_virtual_block_clear(block);
    CHECK(gir_virtual_block_is_empty(block));
    CHECK(gir_virtual_block_validate(block));
    lives.len = 0;
    CHECK(allocate(block, &lives, &(GirVirtualAllocationInfo){.size = size}));
    gir_virtual_block_free(block);
}

static void
test_linear_bump(void) {
    GirVirtualBlock *block = gir_virtual_block_new(1024, GIR_VIRTUAL_ALGORITHM_LINEAR);
    Lives lives = {0};
    CHECK(allocate(block, &lives, &(GirVirtualAllocationInfo){.size = 10}));
    CHECK(allocate(block, &lives, &(GirVirtualAllocationInfo){.size = 10, .alignment = 64}));
    CHECK(allocate(block, &lives, &(GirVirtualAllocationInfo){.size = 900}));
    CHECK(lives.data[0].offset == 0);
    CHECK(lives.data[1].offset == 64);
    CHECK(lives.data[2].offset == 74);
    CHECK(!allocate(block, &lives, &(GirVirtualAllocationInfo){.size = 100}));
    CHECK(gir_virtual_block_validate(block));

    // freeing from the middle leaves the space behind the newest allocation
    release(block, &lives, 1);
    CHECK(!allocate(block, &lives, &(GirVirtualAllocationInfo){.size = 100}));
    CHECK(gir_virtual_block_validate(block));

    gir_virtual_block_clear(block);
    lives.len = 0;
    CHECK(gir_virtual_block_is_empty(block));
    CHECK(allocate(block, &lives, &(GirVirtualAllocationInfo){.size = 1024}));
    CHECK(lives.data[0].offset == 0);
    gir_virtual_block_free(block);
}

static void
test_linear_ring_buffer(void) {
    GirVirtualBlock *block = gir_virtual_block_new(1000, GIR_VIRTUAL_ALGORITHM_LINEAR);
    GirVirtualAllocation ring[16];
    u64 offsets[16];
    u32 head = 0;
    u32 tail = 0;
    for (u32 step = 0; step < 200; step++) {
        const GirVirtualAllocationInfo info = {.size = 100};
        while (!gir_virtual_allocate(block, &info, &ring[head % 16], &offsets[head % 16])) {
            CHECK(tail != head);
            gir_virtual_free(block, ring[tail % 16]);
            tail++;
        }

        CHECK(offsets[head % 16] % 100 == 0);
        head++;
        CHECK(gir_virtual_block_validate(block));
    }

    CHECK(head - tail == 10);
    CHECK(gir_virtual_block_free_size(block) == 0);
    while (tail != head) {
        gir_virtual_free(block, ring[tail % 16]);
        tail++;
        CHECK(gir_virtual_block_validate(block));
    }

    CHECK(gir_virtual_block_is_empty(block));
    gir_virtual_block_free(block);
}

static void
test_linear_double_stack(void) {
    GirVirtualBlock *block = gir_virtual_block_new(1024, GIR_VIRTUAL_ALGORITHM_LINEAR);
    Lives lives = {0};
    const GirVirtualAllocationInfo lower = {.size = 100};
    const GirVirtualAllocationInfo upper = {.size = 100, .alignment = 16, .is_upper_address = true};
    CHECK(allocate(block, &lives, &lower));
    CHECK(allocate(block, &lives, &upper));
    CHECK(allocate(block, &lives, &upper));
    CHECK(lives.data[1].offset == 912);
    CHECK(lives.data[2].offset == 800);
    for (u32 i = 0; i < 7; i++) {
        CHECK(allocate(block, &lives, &lower));
    }

    CHECK(!allocate(block, &lives, &lower));
    CHECK(!allocate(block, &lives, &upper));
    CHECK(gir_virtual_block_validate(block));

    // popping the upper stack makes room for the lower one
    release(block, &lives, 2);
    CHECK(allocate(block, &lives, &lower));
    CHECK(gir_virtual_block_validate(block));
    while (lives.len != 0) {
        release(block, &lives, lives.len - 1);
        CHECK(gir_virtual_block_validate(block));
    }

    CHECK(gir_virtual_block_is_empty(block));
    CHECK(gir_virtual_block_free_size(block) == 1024);
    gir_virtual_block_free(block);
}

static void
test_linear_compacts(void) {
    GirVirtualBlock *block = gir_virtual_block_new(1 << 16, GIR_VIRTUAL_ALGORITHM_LINEAR);
    Lives lives = {0};
    for (u32 i = 0; i < 100; i++) {
        CHECK(allocate(block, &lives, &(GirVirtualAllocationInfo){.size = 8}));
    }

    u32 state = 3;
    while (lives.len > 10) {
        release(block, &lives, next_random(&state) % lives.len);
        CHECK(gir_virtual_block_validate(block));
    }

    CHECK(gir_virtual_block_free_size(block) == (1 << 16) - live_size(&lives));
    while (lives.len != 0) {
        release(block, &lives, 0);
    }

    CHECK(gir_virtual_block_is_empty(block));
    CHECK(gir_virtual_block_validate(block));
    gir_virtual_block_free(block);
}

int
main(void) {
    test_tlsf_fill_and_merge();
    test_tlsf_alignment();
    test_tlsf_random(GIR_VIRTUAL_STRATEGY_DEFAULT);
    test_tlsf_random(GIR_VIRTUAL_STRATEGY_MIN_MEMORY);
    test_tlsf_random(GIR_VIRTUAL_STRATEGY_MIN_TIME);
    test_tlsf_random(GIR_VIRTUAL_STRATEGY_MIN_OFFSET);
    test_linear_bump();
    test_linear_ring_buffer();
    test_linear_double_stack();
    test_linear_compacts();

    return gir_test_failed;
}
