#ifndef GIR_VEC_H
#define GIR_VEC_H

#include "gir/gir_common.h"
#include "gir_arena.h"

typedef struct GirVecHeader GirVecHeader;
struct GirVecHeader {
    usize length;
    usize capacity;
};

#define GIR_VEC_ALIGNMENT   8
#define GIR_VEC_HEADER_SIZE GIR_ALIGN_UP(sizeof(GirVecHeader), GIR_VEC_ALIGNMENT)
#define GIR_VEC_HEADER(vec) ((GirVecHeader *)(((u8 *)(vec)) - GIR_VEC_HEADER_SIZE))

#define GIR_VEC(T) T *

GIR_BOOL gir_vec_new_(Arena *arena, void *vec, usize elem_size, usize capacity);
GIR_BOOL gir_vec_reserve_(Arena *arena, void *vec, usize elem_size, usize capacity);
GIR_BOOL gir_vec_resize_(Arena *arena, void *vec, usize elem_size, usize length);
void gir_vec_delete_(void *vec, usize elem_size);

#define gir_vec_new(arena, vec, capacity) gir_vec_new_((arena), &(vec), sizeof *(vec), (capacity))
#define gir_vec_push(arena, vec, value)                                                            \
    (gir_vec_reserve_((arena), &(vec), sizeof *(vec), GIR_VEC_HEADER(vec)->length + 1)             \
         ? ((vec)[GIR_VEC_HEADER(vec)->length++] = (value), true)                                  \
         : false)
#define gir_vec_length(vec) ((vec) ? GIR_VEC_HEADER(vec)->length : (usize)0)
#define gir_vec_begin(vec)  (vec)
#define gir_vec_end(vec)    ((vec) + gir_vec_length(vec))
#define gir_vec_pop(vec)    ((vec)[--GIR_VEC_HEADER(vec)->length])
#define gir_vec_last(vec)   ((vec)[GIR_VEC_HEADER(vec)->length - 1])
#define gir_vec_clear(vec)  ((void)(((vec) != 0) ? (GIR_VEC_HEADER(vec)->length = 0) : 0))
#define gir_vec_delete(vec) gir_vec_delete_(&(vec), sizeof *(vec))

#endif
