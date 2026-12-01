#ifndef GIR_VEC_H
#define GIR_VEC_H

#include "gir/gir_common.h"

typedef struct GirVecHeader GirVecHeader;
struct GirVecHeader {
    usize length;
    usize capacity;
};

#define GIR_VEC_ALIGNMENT 8
#define GIR_VEC_HEADER_SIZE GIR_ALIGN_UP(sizeof(GirVecHeader), GIR_VEC_ALIGNMENT)
#define GIR_VEC_HEADER(vec) ((GirVecHeader *)(((u8 *)(vec)) - GIR_VEC_HEADER_SIZE))

#define GIRVec(T) T *

GIR_BOOL gir_vec_new_(void *vec, usize elem_size, usize capacity);
GIR_BOOL gir_vec_reserve_(void *vec, usize elem_size, usize capacity);
GIR_BOOL gir_vec_resize_(void *vec, usize elem_size, usize length);
void gir_vec_delete_(void *vec, usize elem_size);

#define gir_vec_new(vec, capacity) gir_vec_new_(&(vec), sizeof *(vec), (capacity))
#define gir_vec_push(vec, value)                                                                           \
    (gir_vec_reserve_(&(vec), sizeof *(vec), GIR_VEC_HEADER(vec)->length + 1)                            \
         ? ((vec)[GIR_VEC_HEADER(vec)->length++] = (value), true)                                        \
         : false)
#define gir_vec_length(vec) ((vec) ? GIR_VEC_HEADER(vec)->length : (usize)0)
#define gir_vec_begin(vec) (vec)
#define gir_vec_end(vec) ((vec) + gir_vec_length(vec))
#define gir_vec_pop(vec) ((vec)[--GIR_VEC_HEADER(vec)->length])
#define gir_vec_last(vec) ((vec)[GIR_VEC_HEADER(vec)->length - 1])
#define gir_vec_clear(vec) ((void)(((vec) != 0) ? (GIR_VEC_HEADER(vec)->length = 0) : 0))
#define gir_vec_delete(vec) gir_vec_delete_(&(vec), sizeof *(vec))

#endif
