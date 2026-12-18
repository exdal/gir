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
            depth--;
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
    for (usize i = 0; i < roots_len; i++) {
        if (!gir_compile_visit(walk, roots[i])) {
            return false;
        }
    }

    for (u32 i = 0; i < kept->len; i++) {
        if (!gir_compile_visit(walk, kept->data[i])) {
            return false;
        }
    }

    for (usize i = 0; i < walk->instructions_len; i++) {
        const GirIR *ir = &walk->instructions[i];
        if (ir->kind == GIR_IR_TYPE && !gir_compile_visit(walk, (GirValueId)i)) {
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
    for (usize i = len; i > 0; i--) {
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
    for (usize x = 0; x < len; x++) {
        const GirIR *exported = &instructions[x];
        if (walk->state[x] != GIR_COMPILE_DONE || exported->kind != GIR_IR_EXPORT) {
            continue;
        }

        // views come after what they view, so one pass in order finds views of views
        memset(is_alias, 0, len);
        is_alias[exported->export.resource] = 1;
        for (usize i = exported->export.resource + 1; i < len; i++) {
            const GirIR *ir = &instructions[i];
            if (ir->kind == GIR_IR_VIEW && is_alias[ir->view.image]) {
                is_alias[i] = 1;
            }
        }

        for (usize i = 0; i < len; i++) {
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
            for (u32 j = 0; is_use && j < list->len && !is_listed; j++) {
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
gir_compile_is_global(const GirIR *ir, const u8 *is_global) {
    switch (ir->kind) {
    case GIR_IR_TYPE:
    case GIR_IR_CONST: return true;
    case GIR_IR_ARRAY:
    case GIR_IR_CONSTRUCT_BUFFER:
    case GIR_IR_CONSTRUCT_IMAGE:
    case GIR_IR_CONSTRUCT_QUERY_POOL: {
        u32 cursor = 0;
        GirValueId operand;
        while (gir_ir_next_operand(ir, &cursor, &operand)) {
            if (!is_global[operand]) {
                return false;
            }
        }

        return true;
    }
    default:;
    }

    return false;
}

// globals lead so the schedule sees the rest as one run, and a return ends the program. the walk
// visits operands first, so a global's operands are known to be global by the time it is reached
static usize
gir_compile_layout(Arena *arena, const GirCompileWalk *walk, GirValueId *instructions) {
    u8 *is_global = push_array(arena, u8, GIR_MAX(walk->instructions_len, 1));
    usize len = 0;
    for (usize i = 0; i < walk->order_len; i++) {
        const GirValueId id = walk->order[i];
        if (gir_compile_is_global(&walk->instructions[id], is_global)) {
            is_global[id] = 1;
            instructions[len++] = id;
        }
    }

    for (usize i = 0; i < walk->order_len; i++) {
        const GirValueId id = walk->order[i];
        if (!is_global[id] && walk->instructions[id].kind != GIR_IR_RETURN) {
            instructions[len++] = id;
        }
    }

    for (usize i = 0; i < walk->order_len; i++) {
        const GirValueId id = walk->order[i];
        if (walk->instructions[id].kind == GIR_IR_RETURN) {
            instructions[len++] = id;
        }
    }

    return len;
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
        .instructions_len = gir_compile_layout(arena, &walk, instructions),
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

    gir_program_schedule_barriers(program, ir);
    gir_program_fold_barriers(program, ir);
    gir_program_normalize_barriers(program, ir);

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
