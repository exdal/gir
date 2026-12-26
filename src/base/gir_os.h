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

u64 gir_time_ns(void);
// may return early or late
void gir_sleep_ns(u64 ns);

// null when out of memory
typedef struct GirMutex GirMutex;
GirMutex *gir_mutex_new(void);
void gir_mutex_free(GirMutex *mutex);
void gir_mutex_lock(GirMutex *mutex);
void gir_mutex_unlock(GirMutex *mutex);

// null when the thread did not start, join waits for it and frees it
typedef struct GirThread GirThread;
typedef void (*GirThreadFunction)(void *user);
GirThread *gir_thread_start(GirThreadFunction function, void *user);
void gir_thread_join(GirThread *thread);

#endif
