#include "gir_arena.h"

#include "gir_os.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void
gir_arena_assert_fail(const char *file, int line, const char *cond) {
    fprintf(stderr, "gir: assertion failed: %s (%s:%d)\n", cond, file, line);
    abort();
}

#define GIR_ASSERT_ALWAYS(cond)                                                                    \
    do {                                                                                           \
        if (!(cond))                                                                               \
            gir_arena_assert_fail(__FILE__, __LINE__, #cond);                                      \
    } while (0)

static void
gir_arena_panic(void) {
    fprintf(stderr, "gir: fatal allocation failure\n");
    abort();
}

Arena *
arena_alloc(ArenaInfo *info) {
    u64 reserve_size = info->reserve_size;
    u64 commit_size = info->commit_size;

    u64 page_size = gir_get_system_info()->page_size;
    reserve_size = GIR_ALIGN_UP(reserve_size, page_size);
    commit_size = GIR_ALIGN_UP(commit_size, page_size);

    void *base = gir_reserve_memory(reserve_size);
    if (base == 0)
        gir_arena_panic();
    gir_commit_memory(base, commit_size);

    Arena *arena = base;
    arena->prev = 0;
    arena->current = arena;
    arena->committed_size = info->commit_size;
    arena->reserved_size = info->reserve_size;
    arena->base_pos = 0;
    arena->pos = ARENA_HEADER_SIZE;
    arena->committed = commit_size;
    arena->reserved = reserve_size;
    arena->alloc_file = info->alloc_file;
    arena->alloc_file_line = info->alloc_file_line;

    return arena;
}

void
arena_release(Arena *arena) {
    for (Arena *n = arena->current, *prev = 0; n != 0; n = prev) {
        prev = n->prev;
        gir_release_memory(n, n->reserved);
    }
}

void *
arena_push(Arena *arena, u64 size, u64 align, GIR_BOOL zero) {
    Arena *current = arena->current;
    u64 pos_pre = GIR_ALIGN_UP(current->pos, align);
    u64 pos_pst = pos_pre + size;

    u64 size_to_zero = 0;
    if (zero) {
        size_to_zero =
            pos_pre < current->committed ? GIR_MIN(current->committed, pos_pst) - pos_pre : 0;
    }

    if (current->reserved < pos_pst) {
        u64 res_size = arena->reserved_size;
        u64 cmt_size = arena->committed_size;
        if (size + ARENA_HEADER_SIZE > res_size) {
            res_size = GIR_ALIGN_UP(size + ARENA_HEADER_SIZE, align);
            cmt_size = res_size;
        }

        Arena *new_block = arena_alloc(&(ArenaInfo){.reserve_size = res_size,
                                                    .commit_size = cmt_size,
                                                    .alloc_file = arena->alloc_file,
                                                    .alloc_file_line = arena->alloc_file_line});

        size_to_zero = 0;

        new_block->base_pos = current->base_pos + current->reserved;
        new_block->prev = current;
        arena->current = new_block;
        current = new_block;

        pos_pre = GIR_ALIGN_UP(current->pos, align);
        pos_pst = pos_pre + size;
    }

    if (current->committed < pos_pst) {
        u64 cmt_pst_aligned = pos_pst + current->committed_size - 1;
        cmt_pst_aligned -= cmt_pst_aligned % current->committed_size;
        u64 cmt_pst_clamped = GIR_MIN(cmt_pst_aligned, current->reserved);
        u64 cmt_size = cmt_pst_clamped - current->committed;
        u8 *cmt_ptr = (u8 *)current + current->committed;
        if (gir_commit_memory(cmt_ptr, cmt_size)) {
            current->committed = cmt_pst_clamped;
        }
    }

    void *result = 0;
    if (current->committed >= pos_pst) {
        result = (u8 *)current + pos_pre;
        current->pos = pos_pst;
        memset(result, 0, size_to_zero);
    }

    if (result == 0)
        gir_arena_panic();

    return result;
}

u64
arena_pos(Arena *arena) {
    Arena *current = arena->current;
    u64 pos = current->base_pos + current->pos;
    return pos;
}

void
arena_pop_to(Arena *arena, u64 pos) {
    u64 big_pos = GIR_MAX(ARENA_HEADER_SIZE, pos);
    Arena *current = arena->current;

    for (Arena *prev = 0; current->base_pos >= big_pos; current = prev) {
        prev = current->prev;
        gir_release_memory(current, current->reserved);
    }

    arena->current = current;
    u64 new_pos = big_pos - current->base_pos;
    GIR_ASSERT_ALWAYS(new_pos <= current->pos);
    current->pos = new_pos;
}

void
arena_clear(Arena *arena) {
    arena_pop_to(arena, 0);
}

void
arena_pop(Arena *arena, u64 amount) {
    u64 pos_old = arena_pos(arena);
    u64 pos_new = amount < pos_old ? pos_old - amount : pos_old;
    arena_pop_to(arena, pos_new);
}

Temp
temp_begin(Arena *arena) {
    Temp temp = {arena, arena_pos(arena)};
    return temp;
}

void
temp_end(Temp temp) {
    arena_pop_to(temp.arena, temp.pos);
}
