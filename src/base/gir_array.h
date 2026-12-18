#ifndef GIR_ARRAY_H
#define GIR_ARRAY_H

#include "base/gir_arena.h"
#include "gir/gir_common.h"

// A growable array in an arena. Growing copies into a new block and leaves the old one to the
// arena, so pointers into `data` are invalidated by a push.
//
//     typedef GIR_ARRAY(GirIR) GirIRArray;
//     gir_array_push(arena, &instructions, ir);
#define GIR_ARRAY(T)                                                                               \
    struct {                                                                                       \
        T *data;                                                                                   \
        u32 len;                                                                                   \
        u32 cap;                                                                                   \
    }

void *gir_array_grow(Arena *arena, void *data, u32 len, u32 *cap, u32 min_cap, usize elem_size);

// Returns GIR_NULLPTR for an empty array.
void *gir_array_clone(Arena *arena, const void *data, u32 len, usize elem_size);

#define gir_array_reserve(arena, array, min_cap)                                                   \
    ((min_cap) > (array)->cap ? (void)((array)->data = gir_array_grow(                             \
                                           (arena),                                                \
                                           (array)->data,                                          \
                                           (array)->len,                                           \
                                           &(array)->cap,                                          \
                                           (min_cap),                                              \
                                           sizeof *(array)->data                                   \
                                       ))                                                          \
                              : (void)0)

#define gir_array_push(arena, array, value)                                                        \
    (gir_array_reserve((arena), (array), (array)->len + 1), (array)->data[(array)->len++] = (value))

#define gir_array_copy(arena, dst, src)                                                            \
    ((dst)->data = gir_array_clone((arena), (src)->data, (src)->len, sizeof *(src)->data),         \
     (dst)->len = (src)->len,                                                                      \
     (dst)->cap = (src)->len)

#endif
