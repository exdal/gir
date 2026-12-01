#include "gir_vec.h"

#include "gir_os.h"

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

static usize
gir_vec_array_reserved(usize elem_size, usize capacity) {
    return GIR_ALIGN_UP(gir_vec_array_bytes(elem_size, capacity), gir_get_system_info()->page_size);
}

GIR_BOOL
gir_vec_new_(void *vec, usize elem_size, usize capacity) {
    usize reserved = gir_vec_array_reserved(elem_size, capacity);
    u8 *base = capacity <= gir_vec_array_limit(elem_size) ? (u8 *)gir_reserve_memory(reserved) : 0;
    *(void **)vec = 0;
    if (base == 0 || !gir_commit_memory(base, reserved)) {
        gir_vec_panic();
    }
    const GirVecHeader header = {.length = 0, .capacity = capacity};
    memcpy(base, &header, sizeof header);
    *(void **)vec = base + GIR_VEC_HEADER_SIZE;
    return true;
}

GIR_BOOL
gir_vec_reserve_(void *vec, usize elem_size, usize capacity) {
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
    const usize old_bytes = gir_vec_array_bytes(elem_size, header->capacity);
    const usize reserved = gir_vec_array_reserved(elem_size, grown);
    u8 *base = (u8 *)gir_reserve_memory(reserved);
    if (base == 0 || !gir_commit_memory(base, reserved)) {
        gir_vec_panic();
    }
    memcpy(base, header, sizeof *header);
    memcpy(base + GIR_VEC_HEADER_SIZE, (u8 *)header + GIR_VEC_HEADER_SIZE, elem_size * header->length);
    ((GirVecHeader *)base)->capacity = grown;
    gir_release_memory((void *)header, GIR_ALIGN_UP(old_bytes, gir_get_system_info()->page_size));
    *(void **)vec = base + GIR_VEC_HEADER_SIZE;
    return true;
}

GIR_BOOL
gir_vec_resize_(void *vec, usize elem_size, usize length) {
    if (!gir_vec_reserve_(vec, elem_size, length)) {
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
    u8 *data = (u8 *)*(void **)vec;
    *(void **)vec = 0;
    if (data == 0) {
        return;
    }
    GirVecHeader *header = GIR_VEC_HEADER(data);
    gir_release_memory((void *)header, gir_vec_array_reserved(elem_size, header->capacity));
}
