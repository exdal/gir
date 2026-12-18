#ifndef GIR_SHAPE_H
#define GIR_SHAPE_H

#include "base/gir_arena.h"
#include "ir/gir_module.h"

// What compiling a recording depends on: each instruction's structure, the kept values and the
// roots. Payload is left out. Compile either never reads a payload field, reads it only through a
// predicate the shape records in its place, or carries it into the plan as the id of the
// instruction that holds it. So recordings with equal shapes compile to plans that run the same on
// either of them.
typedef struct GirShape GirShape;
struct GirShape {
    const u8 *bytes;
    usize len;
    u64 hash;
};

GirShape
gir_module_shape(const GirModule *module, u32 roots_len, const GirValueId *roots, Arena *arena);
GIR_BOOL gir_shape_equal(const GirShape *a, const GirShape *b);

#endif
