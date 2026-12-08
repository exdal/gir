#ifndef GIR_PROGRAM_H
#define GIR_PROGRAM_H

#include "gir/gir_ir.h"
#include "gir_table.h"

typedef struct GirProgram GirProgram;
struct GirProgram {
    Arena *arena;
    const GirInstrId *instructions;
    usize instructions_len;
    GirTable labels;
};

// Pass NULL for index to test whether the label exists.
GIR_BOOL gir_program_label_index(const GirProgram *program, GirInstrId label, u32 *index);
void gir_program_free(GirProgram *program);

#endif
