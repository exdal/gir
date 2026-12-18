#include "compiler/gir_program.h"

#include "ir/gir_module.h"

#include <stdio.h>
#include <string.h>

typedef struct GirCompileFrame GirCompileFrame;
struct GirCompileFrame {
    GirValueId id;
    u32 cursor;
    // how many of the instruction's `after` entries were visited, once its operands were
    u32 after_cursor;
};

typedef struct GirCompileWalk GirCompileWalk;
struct GirCompileWalk {
    const GirIR *instructions;
    usize instructions_len;
    GirCompileFrame *stack;
    u8 *state;
    GirValueId *order;
    usize order_len;
    // null, or per instruction what it is visited after besides its operands
    GirValueArray *after;
};

enum {
    GIR_COMPILE_UNVISITED,
    GIR_COMPILE_VISITING,
    GIR_COMPILE_DONE,
};

static GIR_BOOL
gir_compile_next_after(const GirCompileWalk *walk, GirCompileFrame *frame, GirValueId *operand) {
    if (!walk->after || frame->after_cursor == walk->after[frame->id].len) {
        return false;
    }

    *operand = walk->after[frame->id].data[frame->after_cursor++];

    return true;
}

static GIR_BOOL
gir_compile_visit(GirCompileWalk *walk, GirValueId root) {
    if (root >= walk->instructions_len) {
        return false;
    }

    if (walk->state[root] == GIR_COMPILE_DONE) {
        return true;
    }

    usize depth = 1;
    walk->stack[0] = (GirCompileFrame){.id = root};
    walk->state[root] = GIR_COMPILE_VISITING;
    while (depth != 0) {
        GirCompileFrame *frame = &walk->stack[depth - 1];
        GirValueId operand;
        if (!gir_ir_next_operand(&walk->instructions[frame->id], &frame->cursor, &operand) &&
            !gir_compile_next_after(walk, frame, &operand)) {
            walk->state[frame->id] = GIR_COMPILE_DONE;
            walk->order[walk->order_len++] = frame->id;
            --depth;
            continue;
        }

        if (operand >= walk->instructions_len || walk->state[operand] == GIR_COMPILE_VISITING) {
            return false;
        }

        if (walk->state[operand] == GIR_COMPILE_UNVISITED) {
            walk->state[operand] = GIR_COMPILE_VISITING;
            walk->stack[depth++] = (GirCompileFrame){.id = operand};
        }
    }

    return true;
}

static GIR_BOOL
gir_compile_roots(
    GirCompileWalk *walk, usize roots_len, const GirValueId *roots, const GirValueArray *kept
) {
    for (usize i = 0; i < roots_len; ++i) {
        if (!gir_compile_visit(walk, roots[i])) {
            return false;
        }
    }

    for (u32 i = 0; i < kept->len; ++i) {
        if (!gir_compile_visit(walk, kept->data[i])) {
            return false;
        }
    }

    for (usize i = 0; i < walk->instructions_len; ++i) {
        const GirIR *ir = &walk->instructions[i];

        GirValueId root;
        switch (ir->kind) {
        case GIR_IR_TYPE: {
            root = (GirValueId)i;
        } break;
        case GIR_IR_BRANCH_CONDITIONAL: {
            root = ir->branch_conditional.condition;
        } break;
        default: continue;
        }

        if (!gir_compile_visit(walk, root)) {
            return false;
        }
    }

    return true;
}

// An export hands its value away, so the walk visits every other live use of the value, directly
// or through views of it, before the export. A use inside a pass brings the pass's end along,
// which the pass's instructions chain to, so the pass stays in one piece. Returns whether any
// export has such uses.
static GIR_BOOL
gir_compile_order_exports(Arena *arena, GirCompileWalk *walk) {
    const usize len = walk->instructions_len;
    const GirIR *instructions = walk->instructions;
    // a module builds one pass at a time, so a pass is a contiguous span ending at its end
    GirValueId *unit = push_array_no_zero(arena, GirValueId, GIR_MAX(len, 1));
    GirValueId end = GIR_INVALID_VALUE;
    for (usize i = len; i > 0; --i) {
        const GirIR *ir = &instructions[i - 1];
        if (gir_ir_closes_region(ir)) {
            end = (GirValueId)(i - 1);
        }

        unit[i - 1] = end != GIR_INVALID_VALUE ? end : (GirValueId)(i - 1);
        if (gir_ir_opens_region(ir)) {
            end = GIR_INVALID_VALUE;
        }
    }

    u8 *is_alias = push_array(arena, u8, GIR_MAX(len, 1));
    GirValueArray *after = push_array(arena, GirValueArray, GIR_MAX(len, 1));
    GIR_BOOL has_after = false;
    for (usize x = 0; x < len; ++x) {
        const GirIR *exported = &instructions[x];
        if (walk->state[x] != GIR_COMPILE_DONE || exported->kind != GIR_IR_EXPORT) {
            continue;
        }

        // views come after what they view, so one pass in order finds views of views
        memset(is_alias, 0, len);
        is_alias[exported->export.resource] = 1;
        for (usize i = exported->export.resource + 1; i < len; ++i) {
            const GirIR *ir = &instructions[i];
            if (ir->kind == GIR_IR_VIEW && is_alias[ir->view.image]) {
                is_alias[i] = 1;
            }
        }

        for (usize i = 0; i < len; ++i) {
            const GirIR *ir = &instructions[i];
            if (i == x || walk->state[i] != GIR_COMPILE_DONE || is_alias[i] ||
                ir->kind == GIR_IR_EXPORT) {
                continue;
            }

            GIR_BOOL is_use = false;
            u32 cursor = 0;
            GirValueId operand;
            while (!is_use && gir_ir_next_operand(ir, &cursor, &operand)) {
                is_use = operand < len && is_alias[operand];
            }

            GirValueArray *list = &after[x];
            GIR_BOOL is_listed = false;
            for (u32 j = 0; is_use && j < list->len && !is_listed; ++j) {
                is_listed = list->data[j] == unit[i];
            }

            if (is_use && !is_listed) {
                gir_array_push(arena, list, unit[i]);
                has_after = true;
            }
        }
    }

    walk->after = after;

    return has_after;
}

static GIR_BOOL
gir_compile_is_block_marker(GirIRKind kind) {
    switch (kind) {
    case GIR_IR_LABEL:
    case GIR_IR_SELECTION_MERGE:
    case GIR_IR_BRANCH:
    case GIR_IR_BRANCH_CONDITIONAL:
    case GIR_IR_RETURN: return true;
    default:;
    }

    return false;
}

static GIR_BOOL
gir_compile_is_global(const GirIR *ir, const usize *span_of) {
    switch (ir->kind) {
    case GIR_IR_TYPE:
    case GIR_IR_CONST:
    case GIR_IR_VARIABLE: return true;
    case GIR_IR_ARRAY:
    case GIR_IR_CONSTRUCT_BUFFER:
    case GIR_IR_CONSTRUCT_IMAGE:
    case GIR_IR_CONSTRUCT_QUERY_POOL: {
        u32 cursor = 0;
        GirValueId operand;
        while (gir_ir_next_operand(ir, &cursor, &operand)) {
            if (span_of[operand] != 0) {
                return false;
            }
        }

        return true;
    }
    default:;
    }

    return false;
}

typedef struct GirLayoutSpan GirLayoutSpan;
struct GirLayoutSpan {
    usize count;
    usize next;
    GirValueId marker;
};

static usize
gir_compile_layout_blocks(Arena *arena, const GirCompileWalk *walk, GirValueId *instructions) {
    usize markers_len = 0;
    for (usize i = 0; i < walk->instructions_len; ++i) {
        markers_len += gir_compile_is_block_marker(walk->instructions[i].kind);
    }

    const usize spans_len = markers_len + 2;
    GirLayoutSpan *spans = push_array(arena, GirLayoutSpan, spans_len);
    usize *span_of = push_array_no_zero(arena, usize, walk->instructions_len);
    usize span = 1;
    for (usize i = 0; i < walk->instructions_len; ++i) {
        span_of[i] = span;
        if (gir_compile_is_block_marker(walk->instructions[i].kind)) {
            spans[span++].marker = (GirValueId)i;
        }
    }

    for (usize i = 0; i < walk->order_len; ++i) {
        const GirValueId id = walk->order[i];
        const GirIR *ir = &walk->instructions[id];
        if (gir_compile_is_block_marker(ir->kind)) {
            continue;
        }

        if (gir_compile_is_global(ir, span_of)) {
            span_of[id] = 0;
        }

        ++spans[span_of[id]].count;
    }

    usize length = spans[0].count;
    for (usize i = 1; i < spans_len; ++i) {
        const GIR_BOOL has_marker = i <= markers_len;
        spans[i].next = length;
        length += spans[i].count;
        if (has_marker) {
            instructions[length++] = spans[i].marker;
        }
    }

    for (usize i = 0; i < walk->order_len; ++i) {
        const GirValueId id = walk->order[i];
        if (!gir_compile_is_block_marker(walk->instructions[id].kind)) {
            instructions[spans[span_of[id]].next++] = id;
        }
    }
    return length;
}

GIR_BOOL
gir_program_label_index(const GirProgram *program, GirLabelId label, u32 *index) {
    const u64 *found = gir_map_get(&program->labels, label);
    if (!found) {
        return false;
    }

    if (index) {
        *index = (u32)*found;
    }

    return true;
}

static GIR_BOOL
gir_compile_targets_exist(const GirProgram *program, const GirIR *ir) {
    switch (ir->kind) {
    case GIR_IR_BRANCH: return gir_program_label_index(program, ir->branch.target, GIR_NULLPTR);
    case GIR_IR_BRANCH_CONDITIONAL:
        return gir_program_label_index(program, ir->branch_conditional.true_label, GIR_NULLPTR) &&
               gir_program_label_index(program, ir->branch_conditional.false_label, GIR_NULLPTR);
    case GIR_IR_SELECTION_MERGE:
        return gir_program_label_index(program, ir->selection_merge.merge, GIR_NULLPTR);
    case GIR_IR_PHI: {
        for (u32 i = 0; i < ir->phi.incoming_len; ++i) {
            const GirLabelId label = ir->phi.incoming[i].label;
            if (label != GIR_ENTRY_LABEL && !gir_program_label_index(program, label, GIR_NULLPTR)) {
                return false;
            }
        }

        return true;
    }
    default:;
    }

    return true;
}

static GIR_BOOL
gir_compile_resolve_labels(GirProgram *program, const GirIR *instructions) {
    for (usize i = 0; i < program->instructions_len; ++i) {
        const GirIR *ir = &instructions[program->instructions[i]];
        if (ir->kind != GIR_IR_LABEL) {
            continue;
        }

        if (gir_program_label_index(program, ir->label.label, GIR_NULLPTR)) {
            return false;
        }

        gir_map_set(program->arena, &program->labels, ir->label.label, i);
    }

    for (usize i = 0; i < program->instructions_len; ++i) {
        if (!gir_compile_targets_exist(program, &instructions[program->instructions[i]])) {
            return false;
        }
    }

    return true;
}

GirProgram *
gir_module_compile(
    const GirModule *module, const GirPipelineBindings *pipelines, usize roots_len,
    const GirValueId *roots
) {
    if (!module || (roots_len != 0 && !roots)) {
        return GIR_NULLPTR;
    }

    GIR_ASSERT(!module->pass.is_open);

    Arena *arena = ARENA_ALLOC();
    GirProgram *program = push_array(arena, GirProgram, 1);
    const usize instructions_len = module->instructions.len;
    GirValueId *instructions = push_array_no_zero(arena, GirValueId, instructions_len);

    Temp scratch = temp_begin(arena);
    GirCompileWalk walk = {
        .instructions = module->instructions.data,
        .instructions_len = instructions_len,
        .stack = push_array_no_zero(arena, GirCompileFrame, instructions_len),
        .state = push_array(arena, u8, instructions_len),
        .order = push_array_no_zero(arena, GirValueId, instructions_len),
    };
    if (!gir_compile_roots(&walk, roots_len, roots, &module->kept)) {
        arena_release(arena);
        return GIR_NULLPTR;
    }

    // the first walk found what is live, the second orders exports after the other uses
    if (gir_compile_order_exports(arena, &walk)) {
        memset(walk.state, 0, instructions_len);
        walk.order_len = 0;
        if (!gir_compile_roots(&walk, roots_len, roots, &module->kept)) {
            fprintf(stderr, "gir: a value is used after it is exported\n");
            arena_release(arena);

            return GIR_NULLPTR;
        }
    }

    *program = (GirProgram){
        .arena = arena,
        .instructions = instructions,
        .instructions_len = gir_compile_layout_blocks(arena, &walk, instructions),
    };
    if (pipelines) {
        program->pipelines = *pipelines;
    }

    temp_end(scratch);

    GirModule *ir = push_array(arena, GirModule, 1);
    program->ir = ir;
    *ir = *module;
    ir->arena = arena;
    gir_array_copy(arena, &ir->instructions, &module->instructions);
    gir_array_copy(arena, &ir->resolutions, &module->resolutions);
    gir_array_copy(arena, &ir->instruction_block, &module->instruction_block);
    gir_array_copy(arena, &ir->variables, &module->variables);

    Arena *schedule_arena = ARENA_ALLOC();
    GirMap batches = {0};
    GIR_BOOL is_ready = gir_program_analyze(program, ir, pipelines);
    if (is_ready) {
        gir_program_fold_clears(program, ir);
        is_ready = gir_program_schedule(program, ir, schedule_arena, &batches) &&
                   gir_program_sync(program, ir, &batches);
    }

    arena_release(schedule_arena);
    if (!is_ready) {
        gir_program_free(program);
        return GIR_NULLPTR;
    }

    gir_program_simplify_cfg(program, ir);
    gir_program_schedule_barriers(program, ir);
    gir_program_fold_barriers(program, ir);
    gir_program_normalize_barriers(program, ir);

    if (!gir_compile_resolve_labels(program, ir->instructions.data)) {
        gir_program_free(program);
        return GIR_NULLPTR;
    }

    return program;
}

const GirIR *
gir_program_get(const GirProgram *program, GirValueId id) {
    return gir_module_get(program->ir, id);
}

void
gir_program_free(GirProgram *program) {
    arena_release(program->arena);
}

GIR_BOOL
gir_program_write_access(const GirProgram *program, GirValueId id, GirAccess *access) {
    const u64 *found = gir_map_get(&program->write_accesses, id);
    if (!found) {
        return false;
    }

    *access = *found;

    return true;
}

GIR_BOOL
gir_program_write_type(const GirProgram *program, GirValueId id, GirDescriptorType *type) {
    const u64 *found = gir_map_get(&program->write_types, id);
    if (!found) {
        return false;
    }

    *type = (GirDescriptorType)*found;

    return true;
}

static GirVariableDecl *
gir_program_variable(GirProgram *program, GirValueId variable, GirVariableTag tag) {
    GirVariableArray *variables = &program->ir->variables;
    for (u32 i = 0; i < variables->len; ++i) {
        GirVariableDecl *decl = &variables->data[i];
        if (decl->id == variable) {
            return decl->kind.tag == tag ? decl : GIR_NULLPTR;
        }
    }

    return GIR_NULLPTR;
}

GIR_BOOL
gir_program_set_bool(GirProgram *program, GirValueId variable, GIR_BOOL value) {
    GirVariableDecl *decl = gir_program_variable(program, variable, GIR_VARIABLE_TAG_BOOL);
    if (!decl) {
        return false;
    }

    decl->value.flag = value;

    return true;
}

GIR_BOOL
gir_program_set_i32(GirProgram *program, GirValueId variable, i32 value) {
    GirVariableDecl *decl = gir_program_variable(program, variable, GIR_VARIABLE_TAG_I32);
    if (!decl) {
        return false;
    }

    decl->value.i32 = value;

    return true;
}

GIR_BOOL
gir_program_set_u32(GirProgram *program, GirValueId variable, u32 value) {
    GirVariableDecl *decl = gir_program_variable(program, variable, GIR_VARIABLE_TAG_U32);
    if (!decl) {
        return false;
    }

    decl->value.u32 = value;

    return true;
}

GIR_BOOL
gir_program_set_extent_2d(GirProgram *program, GirValueId variable, const GirExtent2D *value) {
    GirVariableDecl *decl = gir_program_variable(program, variable, GIR_VARIABLE_TAG_EXTENT_2D);
    if (!decl) {
        return false;
    }

    decl->value.extent2d = *value;

    return true;
}

GIR_BOOL
gir_program_set_extent_3d(GirProgram *program, GirValueId variable, const GirExtent3D *value) {
    GirVariableDecl *decl = gir_program_variable(program, variable, GIR_VARIABLE_TAG_EXTENT_3D);
    if (!decl) {
        return false;
    }

    decl->value.extent3d = *value;

    return true;
}

GIR_BOOL
gir_program_set_clear(GirProgram *program, GirValueId variable, const GirClearValue *value) {
    GirVariableDecl *decl = gir_program_variable(program, variable, GIR_VARIABLE_TAG_CLEAR_VALUE);
    if (!decl) {
        return false;
    }

    decl->value.clear = *value;

    return true;
}

GIR_BOOL
gir_program_set_bytes(GirProgram *program, GirValueId variable, const void *data, u32 size) {
    GirVariableDecl *decl = gir_program_variable(program, variable, GIR_VARIABLE_TAG_BYTES);
    if (!decl || decl->kind.size != size) {
        return false;
    }

    // most runs rewrite the same block, so the storage it already has is reused
    if (!decl->is_bound) {
        decl->value.bytes = push_array_no_zero(program->arena, u8, GIR_MAX(size, 1));
        decl->is_bound = true;
    }

    memcpy(decl->value.bytes, data, size);

    return true;
}

GIR_BOOL
gir_program_set_callback(GirProgram *program, GirValueId variable, GirCallbackFn fn, void *user) {
    GirVariableDecl *decl = gir_program_variable(program, variable, GIR_VARIABLE_TAG_CALLBACK);
    if (!decl) {
        return false;
    }

    decl->value.callback.fn = fn;
    decl->value.callback.user = user;

    return true;
}

GIR_BOOL
gir_program_set_buffer(GirProgram *program, GirValueId variable, const GirBuffer *buffer) {
    GirVariableDecl *decl = gir_program_variable(program, variable, GIR_VARIABLE_TAG_BUFFER);
    if (!decl) {
        return false;
    }

    decl->value.buffer = *buffer;
    decl->is_bound = true;

    return true;
}

GIR_BOOL
gir_program_set_image(GirProgram *program, GirValueId variable, const GirImage *image) {
    GirVariableDecl *decl =
        gir_program_variable(program, variable, GIR_VARIABLE_TAG_IMAGE_ATTACHMENT);
    if (!decl) {
        return false;
    }

    const GirConstructImage *construct =
        &program->ir->instructions.data[decl->resource].construct_image;
    if (image->format != construct->format || image->samples != construct->samples) {
        return false;
    }

    decl->value.image = *image;
    decl->is_bound = true;

    return true;
}

GIR_BOOL
gir_program_set_swapchain(
    GirProgram *program, GirValueId variable, const GirExternalSwapchain *swapchain,
    const GirExtent2D *extent
) {
    GirVariableDecl *decl = gir_program_variable(program, variable, GIR_VARIABLE_TAG_SWAPCHAIN);
    if (!decl) {
        return false;
    }

    decl->value.swapchain.external = *swapchain;
    decl->value.swapchain.extent = *extent;
    decl->is_bound = true;

    return true;
}

GIR_BOOL
gir_program_set_query_pool(GirProgram *program, GirValueId variable, const GirQueryPool *pool) {
    GirVariableDecl *decl = gir_program_variable(program, variable, GIR_VARIABLE_TAG_QUERY_POOL);
    if (!decl) {
        return false;
    }

    decl->value.query_pool = *pool;
    decl->is_bound = true;

    return true;
}

GIR_BOOL
gir_program_set_acceleration_structure_builds(
    GirProgram *program, GirValueId variable, const void *builds, u32 builds_len
) {
    GirVariableDecl *decl =
        gir_program_variable(program, variable, GIR_VARIABLE_TAG_ACCELERATION_STRUCTURE_BUILDS);
    if (!decl || (!builds && builds_len != 0)) {
        return false;
    }

    decl->value.builds.data = builds;
    decl->value.builds.len = builds_len;
    decl->is_bound = true;

    return true;
}
