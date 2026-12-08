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
    gir_vec_new(arena, module->variables, GIR_TABLE_MINIMUM);
    gir_set_new(&module->strings, arena);

    return module;
}

void
gir_module_free(GirModule *module) {
    arena_release(module->arena);
}

const GirIR *
gir_module_get(const GirModule *module, GirInstrId id) {
    return &module->instructions[id];
}

GirInstrId
gir_module_emit(GirModule *module, GirIR ir) {
    const usize index = gir_vec_length(module->instructions);
    if (!gir_vec_push(module->arena, module->instructions, ir)) {
        gir_module_panic();
    }

    return (GirInstrId)index;
}

GirInstrId
gir_module_emit_phi(GirModule *module, u32 incoming_len, const GirPhiIncoming *incoming) {
    GirPhiIncoming *copied = GIR_NULLPTR;
    if (incoming_len != 0) {
        copied = push_array(module->arena, GirPhiIncoming, incoming_len);
        memcpy(copied, incoming, sizeof(GirPhiIncoming) * incoming_len);
    }

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_PHI, //
            .phi = {.incoming_len = incoming_len, .incoming = copied}
        }
    );
}

GirStringId
gir_module_intern_string(GirModule *module, const char *str) {
    u32 index;
    if (gir_set_find(string, &module->strings, str, &index)) {
        return (GirStringId)index;
    }

    const usize len = strlen(str) + 1;
    char *copied = push_array(module->arena, char, len);
    memcpy(copied, str, len);

    const GirStringId id = (GirStringId)gir_vec_length(module->strings.keys);
    gir_set_insert(string, &module->strings, module->arena, copied);
    return id;
}

const char *
gir_module_get_string(const GirModule *module, GirStringId id) {
    return module->strings.keys[id];
}

GirInstrId
gir_module_lower_type(GirModule *module, GirType type) {
    u32 index;
    if (gir_map_find(gir_type, &module->types, type, &index)) {
        return module->types.values[index];
    }

    const GirInstrId id = gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_TYPE, //
            .type = type
        }
    );

    gir_map_insert(gir_type, &module->types, module->arena, type, id);

    return id;
}

GirInstrId
gir_module_lower_constant(GirModule *module, GirConstant constant) {
    u32 index;
    if (gir_map_find(gir_constant, &module->constants, constant, &index)) {
        return module->constants.values[index];
    }

    const GirInstrId id = gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_CONST, //
            .constant = constant
        }
    );

    gir_map_insert(gir_constant, &module->constants, module->arena, constant, id);

    return id;
}

GirInstrId
gir_module_lower_i32(GirModule *module, i32 value) {
    return gir_module_lower_constant(
        module,
        (GirConstant){
            .kind = GIR_CONST_I32, //
            .i32 = value
        }
    );
}

GirInstrId
gir_module_lower_u32(GirModule *module, u32 value) {
    return gir_module_lower_constant(
        module,
        (GirConstant){
            .kind = GIR_CONST_U32, //
            .u32 = value
        }
    );
}

GirInstrId
gir_module_lower_u64(GirModule *module, u64 value) {
    return gir_module_lower_constant(
        module,
        (GirConstant){
            .kind = GIR_CONST_U64, //
            .u64 = value
        }
    );
}

GirInstrId
gir_module_lower_access(GirModule *module, GirAccess access) {
    return gir_module_lower_constant(
        module,
        (GirConstant){
            .kind = GIR_CONST_ACCESS, //
            .access = access
        }
    );
}

GirInstrId
gir_module_lower_str(GirModule *module, const char *str) {
    const GirStringId id = gir_module_intern_string(module, str);
    return gir_module_lower_constant(
        module,
        (GirConstant){
            .kind = GIR_CONST_STRING, //
            .string = id
        }
    );
}

GirInstrId
gir_module_lower_noop(GirModule *module) {
    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_NOOP //
        }
    );
}

GirInstrId
gir_module_lower_array(
    GirModule *module, GirInstrId ty, u32 elements_len, const GirInstrId *elements
) {
    GirInstrId *copied = GIR_NULLPTR;
    if (elements_len != 0) {
        copied = push_array(module->arena, GirInstrId, elements_len);
        memcpy(copied, elements, sizeof(GirInstrId) * elements_len);
    }

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_ARRAY, //
            .array = {.ty = ty, .elements_len = elements_len, .elements = copied}
        }
    );
}

GirInstrId
gir_module_lower_index(GirModule *module, GirInstrId array, GirInstrId index) {
    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_INDEX, //
            .index = {.array = array, .index = index}
        }
    );
}

GirInstrId
gir_module_lower_variable(GirModule *module, u32 slot, GirType kind, const char *name) {
    const GirStringId name_id = gir_module_intern_string(module, name);
    const GirVariable variable = (GirVariable){.slot = slot, .kind = kind, .name = name_id};
    gir_vec_push(module->arena, module->variables, variable);

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_VARIABLE, //
            .variable = variable
        }
    );
}

GirInstrId
gir_module_transient_buffer(GirModule *module, GirBufferInfo info) {
    const GirInstrId size = gir_module_lower_u64(module, info.size);
    const GirInstrId initial_access = gir_module_lower_access(module, GIR_ACCESS_NONE);
    const GirStringId name = gir_module_intern_string(module, info.name ? info.name : "");
    gir_module_lower_type(module, GIR_TYPE_BUFFER);

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_CONSTRUCT_BUFFER,
            .construct_buffer = {
                .size = size,
                .initial_access = initial_access,
                .name = name,
                .usage = info.usage,
                .location = info.location,
            },
        }
    );
}

static GIR_BOOL
gir_module_is_buffer(const GirModule *module, GirInstrId id) {
    const usize instructions_len = gir_vec_length(module->instructions);
    // Each step follows one resource reference. Bound the walk for cyclic input.
    for (usize remaining = instructions_len; remaining != 0 && id < instructions_len; --remaining) {
        const GirIR *ir = gir_module_get(module, id);
        if (ir->kind == GIR_IR_CONSTRUCT_BUFFER || ir->kind == GIR_IR_COPY_BUFFER ||
            ir->kind == GIR_IR_FILL_BUFFER) {
            return true;
        }

        const GirUnderlying underlying = gir_underlying(ir);
        if (underlying.kind != GIR_UNDERLYING_FORWARDS) {
            return false;
        }

        id = underlying.forwards;
    }

    return false;
}

GirInstrId
gir_module_copy_buffer(
    GirModule *module, GirInstrId src, GirInstrId dst, u32 regions_len, const GirBufferCopy *regions
) {
    if (regions_len == 0 || !regions || !gir_module_is_buffer(module, src) ||
        !gir_module_is_buffer(module, dst)) {
        return dst;
    }

    u32 count = 0;
    for (u32 i = 0; i < regions_len; ++i) {
        count += regions[i].size != 0;
    }
    if (count == 0) {
        return dst;
    }

    GirBufferCopy *copied = push_array_no_zero(module->arena, GirBufferCopy, count);
    u32 next = 0;
    for (u32 i = 0; i < regions_len; ++i) {
        if (regions[i].size != 0) {
            copied[next++] = regions[i];
        }
    }

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_COPY_BUFFER,
            .copy_buffer = {.src = src, .dst = dst, .regions_len = count, .regions = copied},
        }
    );
}

GirInstrId
gir_module_fill_buffer(GirModule *module, GirInstrId buffer, u32 data, u64 offset, u64 size) {
    if (!gir_module_is_buffer(module, buffer)) {
        return buffer;
    }

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_FILL_BUFFER,
            .fill_buffer = {.buffer = buffer, .data = data, .offset = offset, .size = size},
        }
    );
}

GirInstrId
gir_module_lower_export(
    GirModule *module, GirInstrId resource, GirInstrId access, GirDomainFlag dst_domain
) {
    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_EXPORT, //
            .export = {.resource = resource, .access = access, .dst_domain = dst_domain}
        }
    );
}

GirInstrId
gir_module_lower_return(GirModule *module) {
    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_RETURN //
        }
    );
}

GirInstrId
gir_module_lower_label(GirModule *module, GirInstrId label) {
    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_LABEL, //
            .label = label
        }
    );
}

GirInstrId
gir_module_lower_selection_merge(GirModule *module, GirInstrId merge) {
    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_SELECTION_MERGE, //
            .selection_merge = {.merge = merge}
        }
    );
}

GirInstrId
gir_module_lower_branch(GirModule *module, GirInstrId target) {
    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_BRANCH, //
            .branch = {.target = target}
        }
    );
}

GirInstrId
gir_module_lower_branch_conditional(
    GirModule *module, GirInstrId condition, GirInstrId merge, GirInstrId true_label,
    GirInstrId false_label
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
