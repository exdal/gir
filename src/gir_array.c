#include "gir_array.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void *
gir_array_grow(Arena *arena, void *data, u32 len, u32 *cap, u32 min_cap, usize elem_size) {
    u64 new_cap = GIR_MAX((u64)*cap * 2, 8);
    new_cap = GIR_MAX(new_cap, min_cap);
    new_cap = GIR_MIN(new_cap, (u32)-1);
    if (new_cap < min_cap) {
        fprintf(stderr, "gir: array capacity overflow\n");
        abort();
    }

    void *new_data = arena_push(arena, new_cap * elem_size, 16, false);
    if (len != 0) {
        memcpy(new_data, data, (usize)len * elem_size);
    }

    *cap = (u32)new_cap;
    return new_data;
}
