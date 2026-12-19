#ifndef GIR_ARENA_H
#define GIR_ARENA_H

#include "base/gir_config.h"
#include "gir/gir_common.h"

#define ARENA_HEADER_SIZE 128

#define ARENA_ALLOC(...)                                                                           \
    arena_alloc(&(ArenaInfo){                                                                      \
        .reserve_size = GIR_DEFAULT_ARENA_RESERVE,                                                 \
        .commit_size = GIR_DEFAULT_ARENA_COMMIT,                                                   \
        .alloc_file = __FILE__,                                                                    \
        .alloc_file_line = __LINE__,                                                               \
        __VA_ARGS__                                                                                \
    })

typedef struct ArenaInfo ArenaInfo;
struct ArenaInfo {
    u64 reserve_size;
    u64 commit_size;
    const char *alloc_file;
    i32 alloc_file_line;
};

typedef struct Arena Arena;
struct Arena {
    Arena *prev;
    Arena *current;
    u64 committed_size;
    u64 reserved_size;
    u64 base_pos;
    u64 pos;
    u64 committed;
    u64 reserved;
    const char *alloc_file;
    i32 alloc_file_line;
};
GIR_STATIC_ASSERT(sizeof(Arena) <= ARENA_HEADER_SIZE, arena_header_size_check);

typedef struct Temp Temp;
struct Temp {
    Arena *arena;
    u64 pos;
};

Arena *arena_alloc(ArenaInfo *info);
void arena_release(Arena *arena);

void *arena_push(Arena *arena, u64 size, u64 align, GIR_BOOL zero);
u64 arena_pos(Arena *arena);
void arena_pop_to(Arena *arena, u64 pos);

void arena_clear(Arena *arena);
void arena_pop(Arena *arena, u64 amount);

Temp temp_begin(Arena *arena);
void temp_end(Temp temp);

// has max_align_t's alignment, which MSVC's C headers do not define
typedef union ArenaMaxAlign ArenaMaxAlign;
union ArenaMaxAlign {
    long double long_double;
    long long long_long;
    void *pointer;
    void (*function)(void);
};
#define ARENA_MAX_ALIGN GIR_ALIGNOF(ArenaMaxAlign)

#define push_array(a, T, c)                                                                        \
    (T *)arena_push((a), sizeof(T) * (c), (8 > GIR_ALIGNOF(T) ? 8 : GIR_ALIGNOF(T)), (GIR_BOOL)1)
#define push_array_no_zero(a, T, c)                                                                \
    (T *)arena_push((a), sizeof(T) * (c), (8 > GIR_ALIGNOF(T) ? 8 : GIR_ALIGNOF(T)), (GIR_BOOL)0)

#endif
