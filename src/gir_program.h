#ifndef GIR_PROGRAM_H
#define GIR_PROGRAM_H

#include "gir/gir_ir.h"
#include "gir_arena.h"

typedef struct GirProgram GirProgram;
struct GirProgram {
    Arena *arena;
    const GirInstrId *instructions;
    usize instructions_len;
};

void gir_program_free(GirProgram *program);

#endif
