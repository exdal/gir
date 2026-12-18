#include "base/gir_os.h"

#include <sys/mman.h>

#include <time.h>
#include <unistd.h>

static GirSystemInfo gir_system_info;

GirSystemInfo *
gir_get_system_info(void) {
    if (gir_system_info.page_size == 0) {
        u64 page_size = (u64)sysconf(_SC_PAGESIZE);
        if (page_size == 0) {
            page_size = 4096;
        }

        u32 logical_processor_count = (u32)sysconf(_SC_NPROCESSORS_ONLN);
        if (logical_processor_count == 0) {
            logical_processor_count = 1;
        }

        u64 physical_pages = (u64)sysconf(_SC_PHYS_PAGES);

        gir_system_info.logical_processor_count = logical_processor_count;
        gir_system_info.page_size = page_size;
        gir_system_info.allocation_granularity = page_size;
        gir_system_info.physical_memory_size = physical_pages * page_size;
    }

    return &gir_system_info;
}

void *
gir_reserve_memory(u64 size) {
    void *result = mmap(0, size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (result == MAP_FAILED) {
        result = 0;
    }

    return result;
}

GIR_BOOL
gir_commit_memory(void *ptr, u64 size) {
    return mprotect(ptr, size, PROT_READ | PROT_WRITE) == 0;
}

void
gir_decommit_memory(void *ptr, u64 size) {
    madvise(ptr, size, MADV_DONTNEED);
    mprotect(ptr, size, PROT_NONE);
}

void
gir_release_memory(void *ptr, u64 size) {
    munmap(ptr, size);
}

u64
gir_time_ns(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);

    return (u64)now.tv_sec * 1000000000ull + (u64)now.tv_nsec;
}
