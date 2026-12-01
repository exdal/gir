#include "gir_module.h"

#include "gir_arena.h"

#include <stdio.h>
#include <stdlib.h>

static void
gir_module_panic(void) {
    fprintf(stderr, "gir: fatal instruction allocation failure\n");
    abort();
}

GirModule *
gir_module_new(void) {
    Arena *arena = ARENA_ALLOC();
    GirModule *module = push_array(arena, GirModule, 1);
    module->arena = arena;
    gir_map_new(&module->constants, arena);
    gir_map_new(&module->types, arena);
    gir_vec_new(arena, module->instructions, GIR_TABLE_MINIMUM);

    return module;
}

void
gir_module_free(GirModule *module) {
    arena_release(module->arena);
}

const GirIR *
gir_module_get(const GirModule *module, GirValueId id) {
    return &module->instructions[id];
}

GirValueId
gir_module_emit(GirModule *module, GirIR ir) {
    const usize index = gir_vec_length(module->instructions);
    if (!gir_vec_push(module->arena, module->instructions, ir)) {
        gir_module_panic();
    }

    return (GirValueId)index;
}
