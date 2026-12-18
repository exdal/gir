// Ported from the Vulkan Memory Allocator 3.4.0:
//
// Copyright (c) 2017-2026 Advanced Micro Devices, Inc. All rights reserved.
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.

#include "base/gir_virtual_block.h"

#include "base/gir_arena.h"
#include "base/gir_array.h"

#include <stdint.h>
#include <string.h>

#if defined(_MSC_VER)
#include <intrin.h>
#endif

// M. Masmano, I. Ripoll, A. Crespo, and J. Real, "TLSF: a New Dynamic Memory Allocator for
// Real-Time Systems", which finds 4 or 5 second level bits preferable.
#define GIR_TLSF_SECOND_LEVEL_INDEX 5
#define GIR_TLSF_SMALL_BUFFER_SIZE  256
#define GIR_TLSF_MEMORY_CLASS_SHIFT 7
#define GIR_TLSF_MAX_MEMORY_CLASSES (65 - GIR_TLSF_MEMORY_CLASS_SHIFT)
#define GIR_TLSF_SECOND_LEVEL_LISTS (1u << GIR_TLSF_SECOND_LEVEL_INDEX)
#define GIR_TLSF_SMALL_SIZE_STEP    (GIR_TLSF_SMALL_BUFFER_SIZE / GIR_TLSF_SECOND_LEVEL_LISTS)
#define GIR_LINEAR_COMPACT_MIN_LEN  32

typedef struct GirTlsfBlock GirTlsfBlock;
struct GirTlsfBlock {
    u64 offset;
    u64 size;
    GirTlsfBlock *prev_physical;
    GirTlsfBlock *next_physical;
    // the block itself while it is taken
    GirTlsfBlock *prev_free;
    GirTlsfBlock *next_free;
};

typedef struct GirTlsf GirTlsf;
struct GirTlsf {
    u32 alloc_count;
    // free blocks besides the null block, which is the free tail of the block
    u32 free_count;
    u64 free_size;
    u64 is_free_bitmap;
    u32 inner_is_free_bitmap[GIR_TLSF_MAX_MEMORY_CLASSES];
    u8 memory_classes;
    u32 lists_len;
    // 0: the lists of small sizes, 1+: GIR_TLSF_SECOND_LEVEL_LISTS lists of each memory class
    GirTlsfBlock **free_lists;
    GirTlsfBlock *null_block;
    // blocks to reuse, linked by next_physical
    GirTlsfBlock *spare;
};

typedef struct GirSuballocation GirSuballocation;
struct GirSuballocation {
    u64 offset;
    u64 size;
    GIR_BOOL is_free;
};

typedef GIR_ARRAY(GirSuballocation) GirSuballocationArray;

enum GirLinearSecondMode {
    GIR_LINEAR_SECOND_EMPTY,
    // allocated after the 1st vector but placed before it
    GIR_LINEAR_SECOND_RING_BUFFER,
    // the upper stack, above the 1st vector, growing down as the vector grows
    GIR_LINEAR_SECOND_DOUBLE_STACK,
};
typedef enum GirLinearSecondMode GirLinearSecondMode;

// Two vectors used in turn: the one at first is the 1st, the other the 2nd, which holds
// allocations only while the 1st does.
typedef struct GirLinear GirLinear;
struct GirLinear {
    u64 free_size;
    GirSuballocationArray suballocations[2];
    u32 first;
    GirLinearSecondMode second_mode;
    u32 first_null_begin;
    u32 first_null_middle;
    u32 second_null;
};

struct GirVirtualBlock {
    Arena *arena;
    u64 size;
    GirVirtualAlgorithm algorithm;
    union {
        GirTlsf tlsf;
        GirLinear linear;
    };
};

static u8
gir_bitscan_msb(u64 value) {
    GIR_ASSERT(value != 0);
#if defined(_MSC_VER)
    unsigned long index;
    _BitScanReverse64(&index, value);

    return (u8)index;
#else
    return (u8)(63 - __builtin_clzll(value));
#endif
}

static u8
gir_bitscan_lsb(u64 value) {
    GIR_ASSERT(value != 0);
#if defined(_MSC_VER)
    unsigned long index;
    _BitScanForward64(&index, value);

    return (u8)index;
#else
    return (u8)__builtin_ctzll(value);
#endif
}

static u64
gir_virtual_align_up(u64 value, u64 alignment) {
    return (value + alignment - 1) & ~(alignment - 1);
}

static u64
gir_virtual_align_down(u64 value, u64 alignment) {
    return value & ~(alignment - 1);
}

static GIR_BOOL
gir_tlsf_is_free(const GirTlsfBlock *block) {
    return block->prev_free != block;
}

static void
gir_tlsf_mark_taken(GirTlsfBlock *block) {
    block->prev_free = block;
}

static void
gir_tlsf_mark_free(GirTlsfBlock *block) {
    block->prev_free = GIR_NULLPTR;
}

static GirTlsfBlock *
gir_tlsf_new_block(GirVirtualBlock *block) {
    GirTlsf *tlsf = &block->tlsf;
    GirTlsfBlock *spare = tlsf->spare;
    if (spare) {
        tlsf->spare = spare->next_physical;

        return spare;
    }

    return push_array_no_zero(block->arena, GirTlsfBlock, 1);
}

static void
gir_tlsf_release_block(GirTlsf *tlsf, GirTlsfBlock *released) {
    released->next_physical = tlsf->spare;
    tlsf->spare = released;
}

static u8
gir_tlsf_memory_class(u64 size) {
    if (size > GIR_TLSF_SMALL_BUFFER_SIZE) {
        return (u8)(gir_bitscan_msb(size) - GIR_TLSF_MEMORY_CLASS_SHIFT);
    }

    return 0;
}

static u16
gir_tlsf_second_index(u64 size, u8 memory_class) {
    if (memory_class == 0) {
        return (u16)((size - 1) / 8);
    }

    const u32 shift = memory_class + GIR_TLSF_MEMORY_CLASS_SHIFT - GIR_TLSF_SECOND_LEVEL_INDEX;

    return (u16)((size >> shift) ^ GIR_TLSF_SECOND_LEVEL_LISTS);
}

static u32
gir_tlsf_list_index(u8 memory_class, u16 second_index) {
    if (memory_class == 0) {
        return second_index;
    }

    return (u32)(memory_class - 1) * GIR_TLSF_SECOND_LEVEL_LISTS + second_index +
           GIR_TLSF_SECOND_LEVEL_LISTS;
}

static u32
gir_tlsf_list_index_of(u64 size) {
    const u8 memory_class = gir_tlsf_memory_class(size);

    return gir_tlsf_list_index(memory_class, gir_tlsf_second_index(size, memory_class));
}

static void
gir_tlsf_init(GirVirtualBlock *block) {
    GirTlsf *tlsf = &block->tlsf;
    GirTlsfBlock *null_block = gir_tlsf_new_block(block);
    *null_block = (GirTlsfBlock){.size = block->size};
    tlsf->null_block = null_block;

    const u8 memory_class = gir_tlsf_memory_class(block->size);
    const u16 second_index = gir_tlsf_second_index(block->size, memory_class);
    tlsf->lists_len =
        (memory_class == 0 ? 0
                           : (u32)(memory_class - 1) * GIR_TLSF_SECOND_LEVEL_LISTS + second_index) +
        1 + GIR_TLSF_SECOND_LEVEL_LISTS;
    tlsf->memory_classes = (u8)(memory_class + 2);
    tlsf->free_lists = push_array(block->arena, GirTlsfBlock *, tlsf->lists_len);
}

static void
gir_tlsf_remove_free(GirTlsf *tlsf, GirTlsfBlock *block) {
    GIR_ASSERT(block != tlsf->null_block);
    GIR_ASSERT(gir_tlsf_is_free(block));

    if (block->next_free) {
        block->next_free->prev_free = block->prev_free;
    }

    if (block->prev_free) {
        block->prev_free->next_free = block->next_free;
    } else {
        const u8 memory_class = gir_tlsf_memory_class(block->size);
        const u16 second_index = gir_tlsf_second_index(block->size, memory_class);
        const u32 index = gir_tlsf_list_index(memory_class, second_index);
        GIR_ASSERT(tlsf->free_lists[index] == block);
        tlsf->free_lists[index] = block->next_free;
        if (!block->next_free) {
            tlsf->inner_is_free_bitmap[memory_class] &= ~(1u << second_index);
            if (tlsf->inner_is_free_bitmap[memory_class] == 0) {
                tlsf->is_free_bitmap &= ~((u64)1 << memory_class);
            }
        }
    }

    gir_tlsf_mark_taken(block);
    block->next_free = GIR_NULLPTR;
    --tlsf->free_count;
    tlsf->free_size -= block->size;
}

static void
gir_tlsf_insert_free(GirTlsf *tlsf, GirTlsfBlock *block) {
    GIR_ASSERT(block != tlsf->null_block);
    GIR_ASSERT(!gir_tlsf_is_free(block));

    const u8 memory_class = gir_tlsf_memory_class(block->size);
    const u16 second_index = gir_tlsf_second_index(block->size, memory_class);
    const u32 index = gir_tlsf_list_index(memory_class, second_index);
    GIR_ASSERT(index < tlsf->lists_len);
    block->prev_free = GIR_NULLPTR;
    block->next_free = tlsf->free_lists[index];
    tlsf->free_lists[index] = block;
    if (block->next_free) {
        block->next_free->prev_free = block;
    } else {
        tlsf->inner_is_free_bitmap[memory_class] |= 1u << second_index;
        tlsf->is_free_bitmap |= (u64)1 << memory_class;
    }

    ++tlsf->free_count;
    tlsf->free_size += block->size;
}

// prev is folded into block, which takes its place
static void
gir_tlsf_merge(GirTlsf *tlsf, GirTlsfBlock *block, GirTlsfBlock *prev) {
    GIR_ASSERT(block->prev_physical == prev);
    GIR_ASSERT(!gir_tlsf_is_free(prev));

    block->offset = prev->offset;
    block->size += prev->size;
    block->prev_physical = prev->prev_physical;
    if (block->prev_physical) {
        block->prev_physical->next_physical = block;
    }

    gir_tlsf_release_block(tlsf, prev);
}

static GirTlsfBlock *
gir_tlsf_find_free(const GirTlsf *tlsf, u64 size, u32 *list_index) {
    u8 memory_class = gir_tlsf_memory_class(size);
    u32 inner_free_map = tlsf->inner_is_free_bitmap[memory_class] &
                         (~0u << gir_tlsf_second_index(size, memory_class));
    if (!inner_free_map) {
        const u64 free_map = tlsf->is_free_bitmap & (~(u64)0 << (memory_class + 1));
        if (!free_map) {
            return GIR_NULLPTR;
        }

        memory_class = gir_bitscan_lsb(free_map);
        inner_free_map = tlsf->inner_is_free_bitmap[memory_class];
        GIR_ASSERT(inner_free_map != 0);
    }

    *list_index = gir_tlsf_list_index(memory_class, gir_bitscan_lsb(inner_free_map));
    GIR_ASSERT(tlsf->free_lists[*list_index]);

    return tlsf->free_lists[*list_index];
}

typedef struct GirTlsfRequest GirTlsfRequest;
struct GirTlsfRequest {
    GirTlsfBlock *block;
    u64 offset;
};

static GIR_BOOL
gir_tlsf_check(
    GirTlsf *tlsf, GirTlsfBlock *block, u32 list_index, u64 size, u64 alignment,
    GirTlsfRequest *request
) {
    GIR_ASSERT(gir_tlsf_is_free(block));

    const u64 aligned_offset = gir_virtual_align_up(block->offset, alignment);
    if (block->size < size + aligned_offset - block->offset) {
        return false;
    }

    request->block = block;
    request->offset = aligned_offset;

    // a block that fits goes to the front of its list
    if (list_index != tlsf->lists_len && block->prev_free) {
        block->prev_free->next_free = block->next_free;
        if (block->next_free) {
            block->next_free->prev_free = block->prev_free;
        }

        block->prev_free = GIR_NULLPTR;
        block->next_free = tlsf->free_lists[list_index];
        tlsf->free_lists[list_index] = block;
        if (block->next_free) {
            block->next_free->prev_free = block;
        }
    }

    return true;
}

static GIR_BOOL
gir_tlsf_check_list(
    GirTlsf *tlsf, GirTlsfBlock *block, u32 list_index, u64 size, u64 alignment,
    GirTlsfRequest *request
) {
    for (; block; block = block->next_free) {
        if (gir_tlsf_check(tlsf, block, list_index, size, alignment, request)) {
            return true;
        }
    }

    return false;
}

static GIR_BOOL
gir_tlsf_check_null(GirTlsf *tlsf, u64 size, u64 alignment, GirTlsfRequest *request) {
    return gir_tlsf_check(tlsf, tlsf->null_block, tlsf->lists_len, size, alignment, request);
}

static GIR_BOOL
gir_tlsf_request(
    GirVirtualBlock *virtual_block, u64 size, u64 alignment, GirVirtualStrategy strategy,
    GirTlsfRequest *request
) {
    GirTlsf *tlsf = &virtual_block->tlsf;
    if (size > tlsf->free_size + tlsf->null_block->size) {
        return false;
    }

    if (tlsf->free_count == 0) {
        return gir_tlsf_check_null(tlsf, size, alignment, request);
    }

    // the next list up holds only blocks large enough for any alignment-free request
    u64 size_for_next_list = size;
    if (size > GIR_TLSF_SMALL_BUFFER_SIZE) {
        size_for_next_list += (u64)1 << (gir_bitscan_msb(size) - GIR_TLSF_SECOND_LEVEL_INDEX);
    } else if (size > GIR_TLSF_SMALL_BUFFER_SIZE - GIR_TLSF_SMALL_SIZE_STEP) {
        size_for_next_list = GIR_TLSF_SMALL_BUFFER_SIZE + 1;
    } else {
        size_for_next_list += GIR_TLSF_SMALL_SIZE_STEP;
    }

    u32 next_list_index = tlsf->lists_len;
    u32 prev_list_index = tlsf->lists_len;
    GirTlsfBlock *next_list_block = GIR_NULLPTR;
    GirTlsfBlock *prev_list_block = GIR_NULLPTR;
    switch (strategy) {
    case GIR_VIRTUAL_STRATEGY_MIN_TIME: {
        next_list_block = gir_tlsf_find_free(tlsf, size_for_next_list, &next_list_index);
        if (next_list_block &&
            gir_tlsf_check(tlsf, next_list_block, next_list_index, size, alignment, request)) {
            return true;
        }

        if (gir_tlsf_check_null(tlsf, size, alignment, request)) {
            return true;
        }

        if (gir_tlsf_check_list(tlsf, next_list_block, next_list_index, size, alignment, request)) {
            return true;
        }

        prev_list_block = gir_tlsf_find_free(tlsf, size, &prev_list_index);
        if (gir_tlsf_check_list(tlsf, prev_list_block, prev_list_index, size, alignment, request)) {
            return true;
        }
    } break;
    case GIR_VIRTUAL_STRATEGY_MIN_MEMORY: {
        prev_list_block = gir_tlsf_find_free(tlsf, size, &prev_list_index);
        if (gir_tlsf_check_list(tlsf, prev_list_block, prev_list_index, size, alignment, request)) {
            return true;
        }

        if (gir_tlsf_check_null(tlsf, size, alignment, request)) {
            return true;
        }

        next_list_block = gir_tlsf_find_free(tlsf, size_for_next_list, &next_list_index);
        if (gir_tlsf_check_list(tlsf, next_list_block, next_list_index, size, alignment, request)) {
            return true;
        }
    } break;
    case GIR_VIRTUAL_STRATEGY_MIN_OFFSET: {
        // the free blocks from the start of the block on
        Temp scratch = temp_begin(virtual_block->arena);
        GirTlsfBlock **blocks = push_array_no_zero(scratch.arena, GirTlsfBlock *, tlsf->free_count);
        u32 i = tlsf->free_count;
        for (GirTlsfBlock *block = tlsf->null_block->prev_physical; block;
             block = block->prev_physical) {
            if (gir_tlsf_is_free(block) && block->size >= size) {
                blocks[--i] = block;
            }
        }

        GIR_BOOL is_found = false;
        for (; i < tlsf->free_count && !is_found; ++i) {
            GirTlsfBlock *block = blocks[i];
            is_found = gir_tlsf_check(
                tlsf,
                block,
                gir_tlsf_list_index_of(block->size),
                size,
                alignment,
                request
            );
        }

        temp_end(scratch);

        return is_found || gir_tlsf_check_null(tlsf, size, alignment, request);
    }
    case GIR_VIRTUAL_STRATEGY_DEFAULT: {
        next_list_block = gir_tlsf_find_free(tlsf, size_for_next_list, &next_list_index);
        if (gir_tlsf_check_list(tlsf, next_list_block, next_list_index, size, alignment, request)) {
            return true;
        }

        if (gir_tlsf_check_null(tlsf, size, alignment, request)) {
            return true;
        }

        prev_list_block = gir_tlsf_find_free(tlsf, size, &prev_list_index);
        if (gir_tlsf_check_list(tlsf, prev_list_block, prev_list_index, size, alignment, request)) {
            return true;
        }
    } break;
    }

    // the worst case searches every larger list
    while (++next_list_index < tlsf->lists_len) {
        if (gir_tlsf_check_list(
                tlsf,
                tlsf->free_lists[next_list_index],
                next_list_index,
                size,
                alignment,
                request
            )) {
            return true;
        }
    }

    return false;
}

static void
gir_tlsf_alloc(GirVirtualBlock *virtual_block, const GirTlsfRequest *request, u64 size) {
    GirTlsf *tlsf = &virtual_block->tlsf;
    GirTlsfBlock *current = request->block;
    GIR_ASSERT(current->offset <= request->offset);
    if (current != tlsf->null_block) {
        gir_tlsf_remove_free(tlsf, current);
    }

    // the space alignment skips goes to the block before, or becomes a free block of its own
    const u64 missing_alignment = request->offset - current->offset;
    if (missing_alignment) {
        GirTlsfBlock *prev = current->prev_physical;
        GIR_ASSERT(prev && "there is no missing alignment at offset 0");
        if (gir_tlsf_is_free(prev)) {
            const u32 old_list = gir_tlsf_list_index_of(prev->size);
            prev->size += missing_alignment;
            if (old_list != gir_tlsf_list_index_of(prev->size)) {
                prev->size -= missing_alignment;
                gir_tlsf_remove_free(tlsf, prev);
                prev->size += missing_alignment;
                gir_tlsf_insert_free(tlsf, prev);
            } else {
                tlsf->free_size += missing_alignment;
            }
        } else {
            GirTlsfBlock *gap = gir_tlsf_new_block(virtual_block);
            *gap = (GirTlsfBlock){
                .offset = current->offset,
                .size = missing_alignment,
                .prev_physical = prev,
                .next_physical = current,
            };
            current->prev_physical = gap;
            prev->next_physical = gap;
            gir_tlsf_mark_taken(gap);
            gir_tlsf_insert_free(tlsf, gap);
        }

        current->size -= missing_alignment;
        current->offset += missing_alignment;
    }

    if (current->size == size) {
        if (current == tlsf->null_block) {
            GirTlsfBlock *null_block = gir_tlsf_new_block(virtual_block);
            *null_block = (GirTlsfBlock){
                .offset = current->offset + size,
                .prev_physical = current,
            };
            tlsf->null_block = null_block;
            current->next_physical = null_block;
            gir_tlsf_mark_taken(current);
        }
    } else {
        GIR_ASSERT(current->size > size);
        GirTlsfBlock *rest = gir_tlsf_new_block(virtual_block);
        *rest = (GirTlsfBlock){
            .offset = current->offset + size,
            .size = current->size - size,
            .prev_physical = current,
            .next_physical = current->next_physical,
        };
        current->next_physical = rest;
        current->size = size;
        if (current == tlsf->null_block) {
            tlsf->null_block = rest;
            gir_tlsf_mark_free(rest);
            gir_tlsf_mark_taken(current);
        } else {
            rest->next_physical->prev_physical = rest;
            gir_tlsf_mark_taken(rest);
            gir_tlsf_insert_free(tlsf, rest);
        }
    }

    ++tlsf->alloc_count;
}

static void
gir_tlsf_free(GirTlsf *tlsf, GirTlsfBlock *block) {
    GIR_ASSERT(!gir_tlsf_is_free(block) && "the block is already free");
    GirTlsfBlock *next = block->next_physical;
    --tlsf->alloc_count;

    GirTlsfBlock *prev = block->prev_physical;
    if (prev && gir_tlsf_is_free(prev)) {
        gir_tlsf_remove_free(tlsf, prev);
        gir_tlsf_merge(tlsf, block, prev);
    }

    if (!gir_tlsf_is_free(next)) {
        gir_tlsf_insert_free(tlsf, block);
    } else if (next == tlsf->null_block) {
        gir_tlsf_merge(tlsf, tlsf->null_block, block);
    } else {
        gir_tlsf_remove_free(tlsf, next);
        gir_tlsf_merge(tlsf, next, block);
        gir_tlsf_insert_free(tlsf, next);
    }
}

static void
gir_tlsf_clear(GirVirtualBlock *virtual_block) {
    GirTlsf *tlsf = &virtual_block->tlsf;
    tlsf->alloc_count = 0;
    tlsf->free_count = 0;
    tlsf->free_size = 0;
    tlsf->is_free_bitmap = 0;
    tlsf->null_block->offset = 0;
    tlsf->null_block->size = virtual_block->size;
    GirTlsfBlock *block = tlsf->null_block->prev_physical;
    tlsf->null_block->prev_physical = GIR_NULLPTR;
    while (block) {
        GirTlsfBlock *prev = block->prev_physical;
        gir_tlsf_release_block(tlsf, block);
        block = prev;
    }

    memset(tlsf->free_lists, 0, tlsf->lists_len * sizeof *tlsf->free_lists);
    memset(tlsf->inner_is_free_bitmap, 0, tlsf->memory_classes * sizeof(u32));
}

static GIR_BOOL
gir_tlsf_validate(const GirVirtualBlock *virtual_block) {
    const GirTlsf *tlsf = &virtual_block->tlsf;
    if (tlsf->free_size + tlsf->null_block->size > virtual_block->size) {
        return false;
    }

    for (u32 list = 0; list < tlsf->lists_len; ++list) {
        const GirTlsfBlock *block = tlsf->free_lists[list];
        if (!block) {
            continue;
        }

        if (!gir_tlsf_is_free(block) || block->prev_free) {
            return false;
        }

        for (; block->next_free; block = block->next_free) {
            if (!gir_tlsf_is_free(block->next_free) || block->next_free->prev_free != block) {
                return false;
            }
        }
    }

    if (tlsf->null_block->next_physical ||
        (tlsf->null_block->prev_physical &&
         tlsf->null_block->prev_physical->next_physical != tlsf->null_block)) {
        return false;
    }

    u64 next_offset = tlsf->null_block->offset;
    u64 size = tlsf->null_block->size;
    u64 free_size = tlsf->null_block->size;
    u32 alloc_count = 0;
    u32 free_count = 0;
    for (const GirTlsfBlock *prev = tlsf->null_block->prev_physical; prev;
         prev = prev->prev_physical) {
        if (prev->offset + prev->size != next_offset) {
            return false;
        }

        next_offset = prev->offset;
        size += prev->size;
        GIR_BOOL is_listed = false;
        for (const GirTlsfBlock *listed = tlsf->free_lists[gir_tlsf_list_index_of(prev->size)];
             listed && !is_listed;
             listed = listed->next_free) {
            is_listed = listed == prev;
        }

        if (gir_tlsf_is_free(prev)) {
            ++free_count;
            free_size += prev->size;
        } else {
            ++alloc_count;
        }

        if (is_listed != gir_tlsf_is_free(prev) ||
            (prev->prev_physical && prev->prev_physical->next_physical != prev)) {
            return false;
        }
    }

    return next_offset == 0 && size == virtual_block->size &&
           free_size == tlsf->free_size + tlsf->null_block->size &&
           alloc_count == tlsf->alloc_count && free_count == tlsf->free_count;
}

static GirSuballocationArray *
gir_linear_1st(GirLinear *linear) {
    return &linear->suballocations[linear->first];
}

static GirSuballocationArray *
gir_linear_2nd(GirLinear *linear) {
    return &linear->suballocations[linear->first ^ 1];
}

static u32
gir_linear_alloc_count(const GirLinear *linear) {
    const GirSuballocationArray *first = &linear->suballocations[linear->first];
    const GirSuballocationArray *second = &linear->suballocations[linear->first ^ 1];

    return first->len - (linear->first_null_begin + linear->first_null_middle) + second->len -
           linear->second_null;
}

enum GirLinearPlace {
    GIR_LINEAR_PLACE_END_OF_1ST,
    GIR_LINEAR_PLACE_END_OF_2ND,
    GIR_LINEAR_PLACE_UPPER_ADDRESS,
};
typedef enum GirLinearPlace GirLinearPlace;

static GIR_BOOL
gir_linear_request_lower(
    GirVirtualBlock *block, u64 size, u64 alignment, u64 *offset, GirLinearPlace *place
) {
    GirLinear *linear = &block->linear;
    GirSuballocationArray *first = gir_linear_1st(linear);
    GirSuballocationArray *second = gir_linear_2nd(linear);
    if (linear->second_mode == GIR_LINEAR_SECOND_EMPTY ||
        linear->second_mode == GIR_LINEAR_SECOND_DOUBLE_STACK) {
        u64 result = 0;
        if (first->len != 0) {
            const GirSuballocation *last = &first->data[first->len - 1];
            result = last->offset + last->size;
        }

        result = gir_virtual_align_up(result, alignment);
        const u64 free_end = linear->second_mode == GIR_LINEAR_SECOND_DOUBLE_STACK
                                 ? second->data[second->len - 1].offset
                                 : block->size;
        if (result + size <= free_end) {
            *offset = result;
            *place = GIR_LINEAR_PLACE_END_OF_1ST;

            return true;
        }
    }

    // wrap around to before the start of the 1st vector
    if ((linear->second_mode == GIR_LINEAR_SECOND_EMPTY ||
         linear->second_mode == GIR_LINEAR_SECOND_RING_BUFFER) &&
        first->len != 0) {
        u64 result = 0;
        if (second->len != 0) {
            const GirSuballocation *last = &second->data[second->len - 1];
            result = last->offset + last->size;
        }

        result = gir_virtual_align_up(result, alignment);
        const u32 index = linear->first_null_begin;
        const u64 free_end = index == first->len ? block->size : first->data[index].offset;
        if (result + size <= free_end) {
            *offset = result;
            *place = GIR_LINEAR_PLACE_END_OF_2ND;

            return true;
        }
    }

    return false;
}

static GIR_BOOL
gir_linear_request_upper(
    GirVirtualBlock *block, u64 size, u64 alignment, u64 *offset, GirLinearPlace *place
) {
    GirLinear *linear = &block->linear;
    GirSuballocationArray *first = gir_linear_1st(linear);
    GirSuballocationArray *second = gir_linear_2nd(linear);
    GIR_ASSERT(
        linear->second_mode != GIR_LINEAR_SECOND_RING_BUFFER &&
        "a block used as a ring buffer cannot be a double stack"
    );
    if (linear->second_mode == GIR_LINEAR_SECOND_RING_BUFFER || size > block->size) {
        return false;
    }

    u64 result = block->size - size;
    if (second->len != 0) {
        const GirSuballocation *last = &second->data[second->len - 1];
        if (size > last->offset) {
            return false;
        }

        result = last->offset - size;
    }

    result = gir_virtual_align_down(result, alignment);
    const u64 end_of_1st =
        first->len != 0 ? first->data[first->len - 1].offset + first->data[first->len - 1].size : 0;
    if (end_of_1st > result) {
        return false;
    }

    *offset = result;
    *place = GIR_LINEAR_PLACE_UPPER_ADDRESS;

    return true;
}

static void
gir_linear_alloc(GirVirtualBlock *block, u64 offset, u64 size, GirLinearPlace place) {
    GirLinear *linear = &block->linear;
    const GirSuballocation allocated = {.offset = offset, .size = size};
    switch (place) {
    case GIR_LINEAR_PLACE_UPPER_ADDRESS: {
        GIR_ASSERT(linear->second_mode != GIR_LINEAR_SECOND_RING_BUFFER);
        gir_array_push(block->arena, gir_linear_2nd(linear), allocated);
        linear->second_mode = GIR_LINEAR_SECOND_DOUBLE_STACK;
    } break;
    case GIR_LINEAR_PLACE_END_OF_1ST: {
        GIR_ASSERT(offset + size <= block->size);
        gir_array_push(block->arena, gir_linear_1st(linear), allocated);
    } break;
    case GIR_LINEAR_PLACE_END_OF_2ND: {
        GIR_ASSERT(linear->second_mode != GIR_LINEAR_SECOND_DOUBLE_STACK);
        gir_array_push(block->arena, gir_linear_2nd(linear), allocated);
        linear->second_mode = GIR_LINEAR_SECOND_RING_BUFFER;
    } break;
    }

    linear->free_size -= size;
}

static GIR_BOOL
gir_linear_should_compact_1st(GirLinear *linear) {
    const u32 null_count = linear->first_null_begin + linear->first_null_middle;
    const u32 len = gir_linear_1st(linear)->len;

    return len > GIR_LINEAR_COMPACT_MIN_LEN && null_count * 2 >= (len - null_count) * 3;
}

static void
gir_linear_cleanup(GirLinear *linear) {
    GirSuballocationArray *first = gir_linear_1st(linear);
    GirSuballocationArray *second = gir_linear_2nd(linear);
    if (gir_linear_alloc_count(linear) == 0) {
        first->len = 0;
        second->len = 0;
        linear->first_null_begin = 0;
        linear->first_null_middle = 0;
        linear->second_null = 0;
        linear->second_mode = GIR_LINEAR_SECOND_EMPTY;

        return;
    }

    const u32 first_len = first->len;
    const u32 first_null_count = linear->first_null_begin + linear->first_null_middle;
    GIR_ASSERT(first_null_count <= first_len);
    while (linear->first_null_begin < first_len && first->data[linear->first_null_begin].is_free) {
        ++linear->first_null_begin;
        --linear->first_null_middle;
    }

    while (linear->first_null_middle > 0 && first->data[first->len - 1].is_free) {
        --linear->first_null_middle;
        --first->len;
    }

    while (linear->second_null > 0 && second->data[second->len - 1].is_free) {
        --linear->second_null;
        --second->len;
    }

    while (linear->second_null > 0 && second->data[0].is_free) {
        --linear->second_null;
        --second->len;
        memmove(second->data, second->data + 1, second->len * sizeof *second->data);
    }

    if (gir_linear_should_compact_1st(linear)) {
        const u32 kept = first->len - (linear->first_null_begin + linear->first_null_middle);
        u32 src = linear->first_null_begin;
        for (u32 dst = 0; dst < kept; ++dst) {
            while (first->data[src].is_free) {
                ++src;
            }

            first->data[dst] = first->data[src];
            ++src;
        }

        first->len = kept;
        linear->first_null_begin = 0;
        linear->first_null_middle = 0;
    }

    if (second->len == 0) {
        linear->second_mode = GIR_LINEAR_SECOND_EMPTY;
    }

    if (first->len - linear->first_null_begin == 0) {
        first->len = 0;
        linear->first_null_begin = 0;
        // the ring buffer's 2nd part becomes the 1st
        if (second->len != 0 && linear->second_mode == GIR_LINEAR_SECOND_RING_BUFFER) {
            linear->second_mode = GIR_LINEAR_SECOND_EMPTY;
            linear->first_null_middle = linear->second_null;
            while (linear->first_null_begin < second->len &&
                   second->data[linear->first_null_begin].is_free) {
                ++linear->first_null_begin;
                --linear->first_null_middle;
            }

            linear->second_null = 0;
            linear->first ^= 1;
        }
    }
}

static GirSuballocation *
gir_linear_find(GirSuballocationArray *array, u32 begin, u64 offset, GIR_BOOL is_descending) {
    u32 low = begin;
    u32 high = array->len;
    while (low < high) {
        const u32 middle = low + (high - low) / 2;
        const u64 at = array->data[middle].offset;
        if (at == offset) {
            return &array->data[middle];
        }

        if ((at < offset) != is_descending) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }

    return GIR_NULLPTR;
}

static void
gir_linear_free(GirLinear *linear, u64 offset) {
    GirSuballocationArray *first = gir_linear_1st(linear);
    GirSuballocationArray *second = gir_linear_2nd(linear);
    if (first->len != 0) {
        GirSuballocation *oldest = &first->data[linear->first_null_begin];
        if (oldest->offset == offset) {
            oldest->is_free = true;
            linear->free_size += oldest->size;
            ++linear->first_null_begin;
            gir_linear_cleanup(linear);

            return;
        }
    }

    // the newest of a ring buffer or the top of the upper stack, or the newest of the 1st vector
    GirSuballocationArray *newest_of =
        linear->second_mode == GIR_LINEAR_SECOND_EMPTY ? first : second;
    if (newest_of->len != 0 && newest_of->data[newest_of->len - 1].offset == offset) {
        linear->free_size += newest_of->data[newest_of->len - 1].size;
        --newest_of->len;
        gir_linear_cleanup(linear);

        return;
    }

    GirSuballocation *found = gir_linear_find(first, linear->first_null_begin, offset, false);
    if (found) {
        found->is_free = true;
        ++linear->first_null_middle;
        linear->free_size += found->size;
        gir_linear_cleanup(linear);

        return;
    }

    if (linear->second_mode != GIR_LINEAR_SECOND_EMPTY) {
        const GIR_BOOL is_descending = linear->second_mode == GIR_LINEAR_SECOND_DOUBLE_STACK;
        found = gir_linear_find(second, 0, offset, is_descending);
        if (found) {
            found->is_free = true;
            ++linear->second_null;
            linear->free_size += found->size;
            gir_linear_cleanup(linear);

            return;
        }
    }

    GIR_ASSERT(false && "the allocation is not in this block");
}

static GIR_BOOL
gir_linear_validate(const GirVirtualBlock *block) {
    const GirLinear *linear = &block->linear;
    const GirSuballocationArray *first = &linear->suballocations[linear->first];
    const GirSuballocationArray *second = &linear->suballocations[linear->first ^ 1];
    if ((second->len == 0) != (linear->second_mode == GIR_LINEAR_SECOND_EMPTY) ||
        (first->len == 0 && second->len != 0) ||
        linear->first_null_begin + linear->first_null_middle > first->len ||
        linear->second_null > second->len) {
        return false;
    }

    u64 used = 0;
    u32 first_free = 0;
    for (u32 i = 0; i < first->len; ++i) {
        const GirSuballocation *at = &first->data[i];
        if (i < linear->first_null_begin && !at->is_free) {
            return false;
        }

        if (i > 0 && at->offset < first->data[i - 1].offset + first->data[i - 1].size) {
            return false;
        }

        first_free += at->is_free;
        used += at->is_free ? 0 : at->size;
    }

    u32 second_free = 0;
    for (u32 i = 0; i < second->len; ++i) {
        const GirSuballocation *at = &second->data[i];
        second_free += at->is_free;
        used += at->is_free ? 0 : at->size;
    }

    return first_free == linear->first_null_begin + linear->first_null_middle &&
           second_free == linear->second_null && used + linear->free_size == block->size;
}

GirVirtualBlock *
gir_virtual_block_new(u64 size, GirVirtualAlgorithm algorithm) {
    GIR_ASSERT(size != 0);
    Arena *arena = ARENA_ALLOC();
    GirVirtualBlock *block = push_array(arena, GirVirtualBlock, 1);
    block->arena = arena;
    block->size = size;
    block->algorithm = algorithm;
    switch (algorithm) {
    case GIR_VIRTUAL_ALGORITHM_TLSF: gir_tlsf_init(block); break;
    case GIR_VIRTUAL_ALGORITHM_LINEAR: block->linear.free_size = size; break;
    }

    return block;
}

void
gir_virtual_block_free(GirVirtualBlock *block) {
    if (block) {
        arena_release(block->arena);
    }
}

GIR_BOOL
gir_virtual_allocate(
    GirVirtualBlock *block, const GirVirtualAllocationInfo *info, GirVirtualAllocation *allocation,
    u64 *offset
) {
    const u64 alignment = GIR_MAX(info->alignment, 1);
    GIR_ASSERT((alignment & (alignment - 1)) == 0);
    *allocation = 0;
    *offset = ~(u64)0;
    if (info->size == 0) {
        return false;
    }

    switch (block->algorithm) {
    case GIR_VIRTUAL_ALGORITHM_TLSF: {
        GIR_ASSERT(!info->is_upper_address && "only the linear algorithm has an upper address");
        GirTlsfRequest request;
        if (!gir_tlsf_request(block, info->size, alignment, info->strategy, &request)) {
            return false;
        }

        gir_tlsf_alloc(block, &request, info->size);
        *allocation = (GirVirtualAllocation)(uintptr_t)request.block;
        *offset = request.block->offset;
    } break;
    case GIR_VIRTUAL_ALGORITHM_LINEAR: {
        if (info->size > block->size) {
            return false;
        }

        GirLinearPlace place;
        const GIR_BOOL is_placed =
            info->is_upper_address
                ? gir_linear_request_upper(block, info->size, alignment, offset, &place)
                : gir_linear_request_lower(block, info->size, alignment, offset, &place);
        if (!is_placed) {
            *offset = ~(u64)0;
            return false;
        }

        gir_linear_alloc(block, *offset, info->size, place);
        *allocation = *offset + 1;
    } break;
    }

    return true;
}

void
gir_virtual_free(GirVirtualBlock *block, GirVirtualAllocation allocation) {
    if (allocation == 0) {
        return;
    }

    switch (block->algorithm) {
    case GIR_VIRTUAL_ALGORITHM_TLSF:
        gir_tlsf_free(&block->tlsf, (GirTlsfBlock *)(uintptr_t)allocation);
        break;
    case GIR_VIRTUAL_ALGORITHM_LINEAR: gir_linear_free(&block->linear, allocation - 1); break;
    }
}

void
gir_virtual_block_clear(GirVirtualBlock *block) {
    switch (block->algorithm) {
    case GIR_VIRTUAL_ALGORITHM_TLSF: gir_tlsf_clear(block); break;
    case GIR_VIRTUAL_ALGORITHM_LINEAR: {
        GirLinear *linear = &block->linear;
        linear->free_size = block->size;
        linear->suballocations[0].len = 0;
        linear->suballocations[1].len = 0;
        linear->second_mode = GIR_LINEAR_SECOND_EMPTY;
        linear->first_null_begin = 0;
        linear->first_null_middle = 0;
        linear->second_null = 0;
    } break;
    }
}

u64
gir_virtual_allocation_offset(const GirVirtualBlock *block, GirVirtualAllocation allocation) {
    switch (block->algorithm) {
    case GIR_VIRTUAL_ALGORITHM_TLSF: return ((const GirTlsfBlock *)(uintptr_t)allocation)->offset;
    case GIR_VIRTUAL_ALGORITHM_LINEAR: return allocation - 1;
    }

    return ~(u64)0;
}

u64
gir_virtual_block_size(const GirVirtualBlock *block) {
    return block->size;
}

u64
gir_virtual_block_free_size(const GirVirtualBlock *block) {
    switch (block->algorithm) {
    case GIR_VIRTUAL_ALGORITHM_TLSF: return block->tlsf.free_size + block->tlsf.null_block->size;
    case GIR_VIRTUAL_ALGORITHM_LINEAR: return block->linear.free_size;
    }

    return 0;
}

GIR_BOOL
gir_virtual_block_is_empty(const GirVirtualBlock *block) {
    switch (block->algorithm) {
    case GIR_VIRTUAL_ALGORITHM_TLSF: return block->tlsf.null_block->offset == 0;
    case GIR_VIRTUAL_ALGORITHM_LINEAR: return gir_linear_alloc_count(&block->linear) == 0;
    }

    return true;
}

GIR_BOOL
gir_virtual_block_validate(const GirVirtualBlock *block) {
    switch (block->algorithm) {
    case GIR_VIRTUAL_ALGORITHM_TLSF: return gir_tlsf_validate(block);
    case GIR_VIRTUAL_ALGORITHM_LINEAR: return gir_linear_validate(block);
    }

    return false;
}
