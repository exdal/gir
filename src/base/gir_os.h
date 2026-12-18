#ifndef GIR_OS_H
#define GIR_OS_H

#include "gir/gir_common.h"

typedef struct GirSystemInfo GirSystemInfo;
struct GirSystemInfo {
    u32 logical_processor_count;
    u64 page_size;
    u64 allocation_granularity;
    u64 physical_memory_size;
};

GirSystemInfo *gir_get_system_info(void);

void *gir_reserve_memory(u64 size);
GIR_BOOL gir_commit_memory(void *ptr, u64 size);
void gir_decommit_memory(void *ptr, u64 size);
void gir_release_memory(void *ptr, u64 size);

// A monotonic clock in nanoseconds, for measuring how long something took.
u64 gir_time_ns(void);

#endif
