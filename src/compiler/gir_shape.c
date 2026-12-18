#include "compiler/gir_shape.h"

#include "base/gir_hash.h"

#include <string.h>

// the final module is what compile reads, so the shape is taken from it rather than as each
// instruction is emitted, which a later gir_with_domain or gir_set_name would leave behind
GirShape
gir_module_shape(const GirModule *module, u32 roots_len, const GirValueId *roots, Arena *arena) {
    GirShapeWriter writer = {.arena = arena};
    gir_shape_write_u32(&writer, module->instructions.len);
    for (u32 i = 0; i < module->instructions.len; i++) {
        gir_ir_write_shape(&writer, &module->instructions.data[i]);
    }

    gir_shape_write_u32(&writer, module->kept.len);
    for (u32 i = 0; i < module->kept.len; i++) {
        gir_shape_write_u32(&writer, module->kept.data[i]);
    }

    gir_shape_write_u32(&writer, roots_len);
    for (u32 i = 0; i < roots_len; i++) {
        gir_shape_write_u32(&writer, roots[i]);
    }

    return (GirShape){
        .bytes = writer.bytes.data,
        .len = writer.bytes.len,
        .hash = gir_hash_bytes(GIR_HASH_SEED, writer.bytes.data, writer.bytes.len),
    };
}

GIR_BOOL
gir_shape_equal(const GirShape *a, const GirShape *b) {
    return a->len == b->len && a->hash == b->hash && memcmp(a->bytes, b->bytes, a->len) == 0;
}
