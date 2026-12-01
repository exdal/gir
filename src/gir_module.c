#include "gir_module.h"

#include "gir_arena.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

GirValueId
gir_module_emit_phi(GirModule *module, u32 incoming_len, const GirPhiIncoming *incoming) {
    GirPhiIncoming *copied = push_array(module->arena, GirPhiIncoming, incoming_len);
    memcpy(copied, incoming, sizeof(GirPhiIncoming) * incoming_len);

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_PHI, //
            .phi = {.incoming_len = incoming_len, .incoming = copied}
        }
    );
}

GirValueId
gir_module_lower_type(GirModule *module, GirType type) {
    u32 index;
    if (gir_map_find(gir_type, &module->types, type, &index)) {
        return module->types.values[index];
    }

    const GirValueId id = gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_TYPE, //
            .type = type
        }
    );
    gir_map_insert(gir_type, &module->types, module->arena, type, id);
    return id;
}

GirValueId
gir_module_lower_constant(GirModule *module, GirConstant constant) {
    u32 index;
    if (gir_map_find(gir_constant, &module->constants, constant, &index)) {
        return module->constants.values[index];
    }

    const GirValueId id = gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_CONST, //
            .constant = constant
        }
    );
    gir_map_insert(gir_constant, &module->constants, module->arena, constant, id);
    return id;
}

GirValueId
gir_module_lower_i32(GirModule *module, i32 value) {
    return gir_module_lower_constant(
        module,
        (GirConstant){
            .kind = GIR_CONST_I32, //
            .i32 = value
        }
    );
}

GirValueId
gir_module_lower_u32(GirModule *module, u32 value) {
    return gir_module_lower_constant(
        module,
        (GirConstant){
            .kind = GIR_CONST_U32, //
            .u32 = value
        }
    );
}

GirValueId
gir_module_lower_u64(GirModule *module, u64 value) {
    return gir_module_lower_constant(
        module,
        (GirConstant){
            .kind = GIR_CONST_U64, //
            .u64 = value
        }
    );
}

GirValueId
gir_module_lower_access(GirModule *module, GirAccess access) {
    return gir_module_lower_constant(
        module,
        (GirConstant){
            .kind = GIR_CONST_ACCESS, //
            .access = access
        }
    );
}

GirValueId
gir_module_lower_noop(GirModule *module) {
    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_NOOP //
        }
    );
}

GirValueId
gir_module_lower_array(
    GirModule *module, GirValueId ty, u32 elements_len, const GirValueId *elements
) {
    GirValueId *copied = push_array(module->arena, GirValueId, elements_len);
    memcpy(copied, elements, sizeof(GirValueId) * elements_len);

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_ARRAY, //
            .array = {.ty = ty, .elements_len = elements_len, .elements = copied}
        }
    );
}

GirValueId
gir_module_lower_index(GirModule *module, GirValueId array, GirValueId index) {
    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_INDEX, //
            .index = {.array = array, .index = index}
        }
    );
}

GirValueId
gir_module_lower_variable(GirModule *module, u32 slot, GirType kind, GirValueId name) {
    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_VARIABLE, //
            .variable = {.slot = slot, .kind = kind, .name = name}
        }
    );
}

GirValueId
gir_module_lower_export(
    GirModule *module, GirValueId resource, GirValueId access, GirDomainFlag dst_domain
) {
    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_EXPORT, //
            .export = {.resource = resource, .access = access, .dst_domain = dst_domain}
        }
    );
}

GirValueId
gir_module_lower_return(GirModule *module) {
    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_RETURN //
        }
    );
}

GirValueId
gir_module_lower_label(GirModule *module, GirValueId label) {
    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_LABEL, //
            .label = label
        }
    );
}

GirValueId
gir_module_lower_selection_merge(GirModule *module, GirValueId merge) {
    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_SELECTION_MERGE, //
            .selection_merge = {.merge = merge}
        }
    );
}

GirValueId
gir_module_lower_branch(GirModule *module, GirValueId target) {
    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_BRANCH, //
            .branch = {.target = target}
        }
    );
}

GirValueId
gir_module_lower_branch_conditional(
    GirModule *module, GirValueId condition, GirValueId merge, GirValueId true_label,
    GirValueId false_label
) {
    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_BRANCH_CONDITIONAL, //
            .branch_conditional = {
                .condition = condition,
                .merge = merge,
                .true_label = true_label,
                .false_label = false_label
            }
        }
    );
}
