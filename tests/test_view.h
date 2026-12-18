#ifndef GIR_TEST_VIEW_H
#define GIR_TEST_VIEW_H

#include "compiler/gir_program.h"

// Tests read a compiled program through the view the executor runs it by. The views live until the
// test exits, so the instructions they hand out stay valid however long a test holds one.
static Arena *gir_test_views;

static inline GirProgramView
view_of(const GirModule *module, const GirProgram *program) {
    if (!gir_test_views) {
        gir_test_views = ARENA_ALLOC();
    }

    return gir_program_view(program, module, gir_test_views);
}

// the instruction id names when program runs on module
static inline const GirIR *
program_get(const GirModule *module, const GirProgram *program, GirValueId id) {
    const GirProgramView view = view_of(module, program);

    return gir_program_view_get(&view, id);
}

#endif
