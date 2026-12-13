#ifndef GIR_VIRTUAL_BLOCK_H
#define GIR_VIRTUAL_BLOCK_H

#include "gir/gir_common.h"

// Hands out ranges of a block of size bytes without touching any memory: the TLSF and linear
// algorithms of the Vulkan Memory Allocator's virtual blocks.
typedef struct GirVirtualBlock GirVirtualBlock;

enum GirVirtualAlgorithm {
    GIR_VIRTUAL_ALGORITHM_TLSF,
    GIR_VIRTUAL_ALGORITHM_LINEAR,
};
typedef enum GirVirtualAlgorithm GirVirtualAlgorithm;

// TLSF only.
enum GirVirtualStrategy {
    GIR_VIRTUAL_STRATEGY_DEFAULT,
    GIR_VIRTUAL_STRATEGY_MIN_MEMORY,
    GIR_VIRTUAL_STRATEGY_MIN_TIME,
    GIR_VIRTUAL_STRATEGY_MIN_OFFSET,
};
typedef enum GirVirtualStrategy GirVirtualStrategy;

typedef struct GirVirtualAllocationInfo GirVirtualAllocationInfo;
struct GirVirtualAllocationInfo {
    u64 size;
    // A power of two, 0 means 1.
    u64 alignment;
    GirVirtualStrategy strategy;
    // Linear only.
    GIR_BOOL is_upper_address;
};

// 0 is no allocation.
typedef u64 GirVirtualAllocation;

GirVirtualBlock *gir_virtual_block_new(u64 size, GirVirtualAlgorithm algorithm);
void gir_virtual_block_free(GirVirtualBlock *block);

// Returns false when the block has no room.
GIR_BOOL gir_virtual_allocate(
    GirVirtualBlock *block, const GirVirtualAllocationInfo *info, GirVirtualAllocation *allocation,
    u64 *offset
);
void gir_virtual_free(GirVirtualBlock *block, GirVirtualAllocation allocation);
// Frees every allocation at once.
void gir_virtual_block_clear(GirVirtualBlock *block);

u64 gir_virtual_allocation_offset(const GirVirtualBlock *block, GirVirtualAllocation allocation);
u64 gir_virtual_block_size(const GirVirtualBlock *block);
u64 gir_virtual_block_free_size(const GirVirtualBlock *block);
GIR_BOOL gir_virtual_block_is_empty(const GirVirtualBlock *block);
GIR_BOOL gir_virtual_block_validate(const GirVirtualBlock *block);

#endif
