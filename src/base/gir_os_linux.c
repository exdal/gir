#include "base/gir_os.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#if !defined(__EMSCRIPTEN__)
#include <sys/mman.h>
#endif

// more than any type needs
#define GIR_MEMORY_ALIGNMENT 64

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

#if defined(__EMSCRIPTEN__)

// wasm has no address space apart from its memory, so what is reserved is there from the start
void *
gir_reserve_memory(u64 size) {
    if (size > SIZE_MAX - GIR_MEMORY_ALIGNMENT) {
        return GIR_NULLPTR;
    }

    const usize aligned = (usize)GIR_ALIGN_UP(size, (u64)GIR_MEMORY_ALIGNMENT);
    void *result = aligned_alloc(GIR_MEMORY_ALIGNMENT, aligned);
    if (result) {
        memset(result, 0, aligned);
    }

    return result;
}

GIR_BOOL
gir_commit_memory(void *ptr, u64 size) {
    (void)ptr;
    (void)size;

    return true;
}

// what is committed again reads as zero, as it does elsewhere
void
gir_decommit_memory(void *ptr, u64 size) {
    memset(ptr, 0, (usize)size);
}

void
gir_release_memory(void *ptr, u64 size) {
    (void)size;
    free(ptr);
}

#else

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

#endif

u64
gir_time_ns(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);

    return (u64)now.tv_sec * 1000000000ull + (u64)now.tv_nsec;
}

void
gir_sleep_ns(u64 ns) {
    const struct timespec duration = {
        .tv_sec = (time_t)(ns / 1000000000ull),
        .tv_nsec = (long)(ns % 1000000000ull),
    };
    nanosleep(&duration, GIR_NULLPTR);
}

struct GirMutex {
    pthread_mutex_t lock;
};

GirMutex *
gir_mutex_new(void) {
    GirMutex *mutex = (GirMutex *)malloc(sizeof(*mutex));
    if (mutex && pthread_mutex_init(&mutex->lock, GIR_NULLPTR) != 0) {
        free(mutex);

        return GIR_NULLPTR;
    }

    return mutex;
}

void
gir_mutex_free(GirMutex *mutex) {
    if (mutex) {
        pthread_mutex_destroy(&mutex->lock);
        free(mutex);
    }
}

void
gir_mutex_lock(GirMutex *mutex) {
    pthread_mutex_lock(&mutex->lock);
}

void
gir_mutex_unlock(GirMutex *mutex) {
    pthread_mutex_unlock(&mutex->lock);
}

struct GirThread {
    pthread_t handle;
    GirThreadFunction function;
    void *user;
};

static void *
gir_thread_main(void *parameter) {
    GirThread *thread = (GirThread *)parameter;
    thread->function(thread->user);

    return GIR_NULLPTR;
}

GirThread *
gir_thread_start(GirThreadFunction function, void *user) {
    GirThread *thread = (GirThread *)malloc(sizeof(*thread));
    if (!thread) {
        return GIR_NULLPTR;
    }

    thread->function = function;
    thread->user = user;
    if (pthread_create(&thread->handle, GIR_NULLPTR, gir_thread_main, thread) != 0) {
        free(thread);

        return GIR_NULLPTR;
    }

    return thread;
}

void
gir_thread_join(GirThread *thread) {
    if (!thread) {
        return;
    }

    pthread_join(thread->handle, GIR_NULLPTR);
    free(thread);
}
