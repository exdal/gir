#ifndef GIR_PROGRAM_H
#define GIR_PROGRAM_H

#include "gir/gir_module.h"
#include "gir_ir.h"
#include "gir_map.h"

struct GirProgram {
    Arena *arena;
    const GirValueId *instructions;
    usize instructions_len;
    GirMap labels;
};

// Pass NULL for index to test whether the label exists.
GIR_BOOL gir_program_label_index(const GirProgram *program, GirLabelId label, u32 *index);

#endif
