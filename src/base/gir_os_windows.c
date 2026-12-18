#include "base/gir_os.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static GirSystemInfo gir_system_info;

GirSystemInfo *
gir_get_system_info(void) {
    if (gir_system_info.page_size == 0) {
        SYSTEM_INFO sys_info;
        GetSystemInfo(&sys_info);

        MEMORYSTATUSEX mem_status = {sizeof(MEMORYSTATUSEX), .dwMemoryLoad = 0};
        GlobalMemoryStatusEx(&mem_status);

        gir_system_info.logical_processor_count = sys_info.dwNumberOfProcessors;
        gir_system_info.page_size = sys_info.dwPageSize;
        gir_system_info.allocation_granularity = sys_info.dwAllocationGranularity;
        gir_system_info.physical_memory_size = mem_status.ullTotalPhys;
    }

    return &gir_system_info;
}

void *
gir_reserve_memory(u64 size) {
    void *result = VirtualAlloc(0, (SIZE_T)size, MEM_RESERVE, PAGE_NOACCESS);
    if (result == 0) {
        return 0;
    }

    return result;
}

GIR_BOOL
gir_commit_memory(void *ptr, u64 size) {
    return VirtualAlloc(ptr, (SIZE_T)size, MEM_COMMIT, PAGE_READWRITE) == ptr;
}

void
gir_decommit_memory(void *ptr, u64 size) {
    VirtualFree(ptr, (SIZE_T)size, MEM_DECOMMIT);
}

void
gir_release_memory(void *ptr, u64 size) {
    (void)size;
    VirtualFree(ptr, 0, MEM_RELEASE);
}

u64
gir_time_ns(void) {
    static LARGE_INTEGER frequency;
    if (frequency.QuadPart == 0) {
        QueryPerformanceFrequency(&frequency);
    }

    LARGE_INTEGER counter;
    QueryPerformanceCounter(&counter);
    const u64 ticks = (u64)counter.QuadPart;
    const u64 rate = (u64)frequency.QuadPart;

    // whole seconds apart from the rest, as ticks times 1e9 overflows within an hour of uptime
    return ticks / rate * 1000000000ull + ticks % rate * 1000000000ull / rate;
}
