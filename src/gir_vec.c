#include "gir_vec.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void
gir_vec_panic(void) {
    fprintf(stderr, "gir: fatal vector allocation failure\n");
    abort();
}

static usize
gir_vec_array_limit(usize elem_size) {
    return ((usize)-1 - GIR_VEC_HEADER_SIZE) / elem_size;
}

static usize
gir_vec_array_bytes(usize elem_size, usize capacity) {
    return GIR_VEC_HEADER_SIZE + elem_size * capacity;
}

GIR_BOOL
gir_vec_new_(Arena *arena, void *vec, usize elem_size, usize capacity) {
    *(void **)vec = 0;
    if (capacity > gir_vec_array_limit(elem_size)) {
        gir_vec_panic();
    }
    GirVecHeader *header = (GirVecHeader *)arena_push(
        arena, gir_vec_array_bytes(elem_size, capacity), GIR_VEC_ALIGNMENT, (GIR_BOOL)1);
    header->length = 0;
    header->capacity = capacity;
    *(void **)vec = (u8 *)header + GIR_VEC_HEADER_SIZE;
    return true;
}

GIR_BOOL
gir_vec_reserve_(Arena *arena, void *vec, usize elem_size, usize capacity) {
    GirVecHeader *header = GIR_VEC_HEADER(*(void **)vec);
    if (capacity <= header->capacity) {
        return true;
    }
    const usize limit = gir_vec_array_limit(elem_size);
    if (capacity > limit) {
        gir_vec_panic();
    }
    usize grown = header->capacity < limit / 2 ? header->capacity * 2 : limit;
    grown = GIR_MAX(GIR_MAX(grown, capacity), 8);
    GirVecHeader *base = (GirVecHeader *)arena_push(arena, gir_vec_array_bytes(elem_size, grown),
                                                    GIR_VEC_ALIGNMENT, (GIR_BOOL)1);
    memcpy(base, header, sizeof *header);
    memcpy((u8 *)base + GIR_VEC_HEADER_SIZE, (u8 *)header + GIR_VEC_HEADER_SIZE,
           elem_size * header->length);
    base->capacity = grown;
    *(void **)vec = (u8 *)base + GIR_VEC_HEADER_SIZE;
    return true;
}

GIR_BOOL
gir_vec_resize_(Arena *arena, void *vec, usize elem_size, usize length) {
    if (!gir_vec_reserve_(arena, vec, elem_size, length)) {
        return false;
    }
    u8 *data = (u8 *)*(void **)vec;
    GirVecHeader *header = GIR_VEC_HEADER(data);
    if (length > header->length) {
        memset(data + header->length * elem_size, 0, (length - header->length) * elem_size);
    }
    header->length = length;
    return true;
}

void
gir_vec_delete_(void *vec, usize elem_size) {
    (void)elem_size;
    // The backing block is arena-owned; memory is reclaimed by arena_clear/arena_release.
    *(void **)vec = 0;
}
