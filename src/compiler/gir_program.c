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

// other live uses of an exported value, and the ends of passes holding them, go before the export
// returns whether any export has such uses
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

static GIR_BOOL
gir_compile_is_ready(const GirCompileWalk *walk, const u8 *is_placed, GirValueId id) {
    u32 cursor = 0;
    GirValueId operand;
    while (gir_ir_next_operand(&walk->instructions[id], &cursor, &operand)) {
        if (!is_placed[operand]) {
            return false;
        }
    }

    if (walk->after) {
        const GirValueArray *after = &walk->after[id];
        for (u32 i = 0; i < after->len; i++) {
            if (!is_placed[after->data[i]]) {
                return false;
            }
        }
    }

    return true;
}

// whether an instruction in an open pass builds on its begin or on what does
static GIR_BOOL
gir_compile_is_member(const GirIR *ir, GirValueId begin, const u8 *is_member) {
    u32 cursor = 0;
    GirValueId operand;
    while (gir_ir_next_operand(ir, &cursor, &operand)) {
        if (operand == begin || (operand > begin && is_member[operand])) {
            return true;
        }
    }

    return false;
}

// a value made while a pass is open (a view, a bind's array) goes before the pass's begin
// it has no effect and inside the pass it would split the pass for the schedule
static usize
gir_compile_sequence(Arena *arena, const GirCompileWalk *walk, GirValueId *sequence) {
    const usize len = walk->instructions_len;
    u8 *is_member = push_array(arena, u8, GIR_MAX(len, 1));
    usize sequence_len = 0;
    usize i = 0;
    while (i < len) {
        const GirIR *ir = &walk->instructions[i];
        if (!gir_ir_opens_region(ir)) {
            sequence[sequence_len++] = (GirValueId)i;
            i++;
            continue;
        }

        const GirValueId begin = (GirValueId)i;
        usize end = i + 1;
        while (end < len && !gir_ir_opens_region(&walk->instructions[end]) &&
               !gir_ir_closes_region(&walk->instructions[end])) {
            end++;
        }

        // an unclosed or interleaved pass keeps the order it was recorded in
        const GIR_BOOL is_closed = end < len && gir_ir_closes_region(&walk->instructions[end]);
        for (usize at = i + 1; is_closed && at < end; at++) {
            const GirIR *inner = &walk->instructions[at];
            is_member[at] = gir_compile_is_member(inner, begin, is_member);
            if (!is_member[at] && gir_ir_side_effects(inner) == GIR_SIDE_EFFECT_EMPTY) {
                sequence[sequence_len++] = (GirValueId)at;
            }
        }

        sequence[sequence_len++] = begin;
        for (usize at = i + 1; at < end; at++) {
            const GIR_BOOL is_hoisted =
                is_closed && !is_member[at] &&
                gir_ir_side_effects(&walk->instructions[at]) == GIR_SIDE_EFFECT_EMPTY;
            if (!is_hoisted) {
                sequence[sequence_len++] = (GirValueId)at;
            }
        }

        i = end;
    }

    return sequence_len;
}

// keeps recording order, so a read recorded before a write runs first
// an export waits for its later uses
static usize
gir_compile_recorded_order(Arena *arena, const GirCompileWalk *walk, GirValueId *order) {
    u8 *is_placed = push_array(arena, u8, GIR_MAX(walk->instructions_len, 1));
    GirValueId *sequence =
        push_array_no_zero(arena, GirValueId, GIR_MAX(walk->instructions_len, 1));
    const usize sequence_len = gir_compile_sequence(arena, walk, sequence);
    GirValueArray waiting = {0};
    usize order_len = 0;
    for (usize s = 0; s < sequence_len; s++) {
        const GirValueId i = sequence[s];
        if (walk->state[i] != GIR_COMPILE_DONE) {
            continue;
        }

        if (!gir_compile_is_ready(walk, is_placed, i)) {
            gir_array_push(arena, &waiting, i);
            continue;
        }

        is_placed[i] = 1;
        order[order_len++] = i;
        // placing one can ready another, and the earliest recorded goes first
        u32 next = 0;
        while (next < waiting.len) {
            const GirValueId id = waiting.data[next];
            if (!gir_compile_is_ready(walk, is_placed, id)) {
                next++;
                continue;
            }

            is_placed[id] = 1;
            order[order_len++] = id;
            memmove(
                &waiting.data[next],
                &waiting.data[next + 1],
                (usize)(waiting.len - next - 1) * sizeof(*waiting.data)
            );
            waiting.len--;
            next = 0;
        }
    }

    GIR_ASSERT(waiting.len == 0);

    return order_len;
}

// globals lead so the schedule sees the rest as one run, and a return ends the program
// operands are placed first, so a global's operands are known to be global when it is reached
static usize
gir_compile_layout(Arena *arena, const GirCompileWalk *walk, GirValueId *instructions) {
    GirValueId *order = push_array_no_zero(arena, GirValueId, GIR_MAX(walk->order_len, 1));
    const usize order_len = gir_compile_recorded_order(arena, walk, order);
    u8 *is_global = push_array(arena, u8, GIR_MAX(walk->instructions_len, 1));
    usize len = 0;
    for (usize i = 0; i < order_len; i++) {
        const GirValueId id = order[i];
        if (gir_compile_is_global(&walk->instructions[id], is_global)) {
            is_global[id] = 1;
            instructions[len++] = id;
        }
    }

    for (usize i = 0; i < order_len; i++) {
        const GirValueId id = order[i];
        if (!is_global[id] && walk->instructions[id].kind != GIR_IR_RETURN) {
            instructions[len++] = id;
        }
    }

    for (usize i = 0; i < order_len; i++) {
        const GirValueId id = order[i];
        if (walk->instructions[id].kind == GIR_IR_RETURN) {
            instructions[len++] = id;
        }
    }

    return len;
}

GirProgram *
gir_module_compile_roots(
    const GirModule *module, const GirPipelineBindings *pipelines, usize roots_len,
    const GirValueId *roots
) {
    if (!module || (roots_len != 0 && !roots)) {
        return GIR_NULLPTR;
    }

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
        .module_len = module->instructions.len,
    };
    if (pipelines) {
        program->pipelines = *pipelines;
    }

    temp_end(scratch);

    // the passes change a copy that dies with the compile and record their changes into the program
    Arena *copy_arena = ARENA_ALLOC();
    GirModule copy = *module;
    copy.arena = copy_arena;
    gir_array_copy(copy_arena, &copy.instructions, &module->instructions);
    gir_array_copy(copy_arena, &copy.resolutions, &module->resolutions);

    GirMap batches = {0};
    GIR_BOOL is_ready = gir_program_analyze(program, &copy, pipelines);
    if (is_ready) {
        gir_program_fold_clears(program, &copy);
        is_ready = gir_program_schedule(program, &copy, copy_arena, &batches) &&
                   gir_program_sync(program, &copy, &batches);
    }

    if (is_ready) {
        gir_program_schedule_barriers(program, &copy);
        gir_program_fold_barriers(program, &copy);
        gir_program_normalize_barriers(program, &copy);
        gir_program_take_own(program, &copy);
    }

    arena_release(copy_arena);
    if (!is_ready) {
        gir_program_free(program);

        return GIR_NULLPTR;
    }

    return program;
}

GirProgram *
gir_module_compile(const GirModule *module, const GirPipelineBindings *pipelines) {
    if (!module) {
        return GIR_NULLPTR;
    }

    gir_module_has_unended_pass(module);
    Arena *arena = ARENA_ALLOC();
    const GirValueArray roots = gir_module_roots(module, arena);
    GirProgram *program = gir_module_compile_roots(module, pipelines, roots.len, roots.data);
    arena_release(arena);

    return program;
}

void
gir_program_take_own(GirProgram *program, const GirModule *module) {
    GIR_ASSERT(module->instructions.len >= program->module_len);

    const u32 own_len = module->instructions.len - program->module_len;
    const GirIR *own = &module->instructions.data[program->module_len];
    for (u32 i = 0; i < own_len; i++) {
        // these hold no pointers, so a copy owns all of them
        GIR_ASSERT(own[i].kind == GIR_IR_BARRIER || own[i].kind == GIR_IR_QUEUE_SYNC);
    }

    program->own = gir_array_clone(program->arena, own, own_len, sizeof(*own));
    program->own_len = own_len;
}

void
gir_program_fold_into(
    Arena *arena, const GirModule *module, GirBeginRendering *begin, const GirFoldedClear *folded,
    u32 folded_len
) {
    GirAttachment *attachments =
        gir_array_clone(arena, begin->attachments, begin->attachments_len, sizeof(*attachments));
    GirAttachmentClear *clears =
        push_array_no_zero(arena, GirAttachmentClear, begin->clears_len + folded_len);
    if (begin->clears_len != 0) {
        memcpy(clears, begin->clears, begin->clears_len * sizeof(*clears));
    }

    for (u32 i = 0; i < folded_len; i++) {
        const GirIR *ir = gir_module_get(module, folded[i].clear);
        GIR_ASSERT(ir->kind == GIR_IR_CLEAR && folded[i].attachment < begin->attachments_len);

        attachments[folded[i].attachment].resource = ir->clear.attachment;
        clears[begin->clears_len + i] =
            (GirAttachmentClear){.attachment = ir->clear.attachment, .color = ir->clear.color};
    }

    begin->attachments = attachments;
    begin->clears = clears;
    begin->clears_len += folded_len;
}

static GirIR *
gir_program_remake(Arena *arena, const GirIR **instructions, GirValueId id) {
    GirIR *remade = push_array_no_zero(arena, GirIR, 1);
    *remade = *instructions[id];
    instructions[id] = remade;

    return remade;
}

GirProgramView
gir_program_view(const GirProgram *program, const GirModule *module, Arena *arena) {
    if (module->instructions.len != program->module_len) {
        return (GirProgramView){0};
    }

    const u32 len = program->module_len + program->own_len;
    const GirIR **instructions = push_array_no_zero(arena, const GirIR *, GIR_MAX(len, 1));
    for (u32 i = 0; i < program->module_len; i++) {
        instructions[i] = gir_module_get(module, i);
    }

    for (u32 i = 0; i < program->own_len; i++) {
        instructions[program->module_len + i] = &program->own[i];
    }

    const GirFoldedClearArray *folded = &program->folded_clears;
    for (u32 first = 0; first < folded->len;) {
        const GirValueId begin = folded->data[first].begin;
        u32 end = first;
        while (end < folded->len && folded->data[end].begin == begin) {
            end++;
        }

        GirIR *remade = gir_program_remake(arena, instructions, begin);
        GIR_ASSERT(remade->kind == GIR_IR_BEGIN_RENDERING);

        gir_program_fold_into(
            arena,
            module,
            &remade->begin_rendering,
            &folded->data[first],
            end - first
        );
        first = end;
    }

    for (u32 i = 0; i < program->rewired_results.len; i++) {
        const GirRewiredResult *rewired = &program->rewired_results.data[i];
        GirIR *remade = gir_program_remake(arena, instructions, rewired->result);
        GIR_ASSERT(remade->kind == GIR_IR_PASS_RESULT);

        remade->pass_result.resource = rewired->resource;
    }

    for (u32 i = 0; i < program->concurrent_images.len; i++) {
        GirIR *remade = gir_program_remake(arena, instructions, program->concurrent_images.data[i]);
        GIR_ASSERT(remade->kind == GIR_IR_CONSTRUCT_IMAGE);

        remade->construct_image.is_concurrent = true;
    }

    return (GirProgramView){.instructions = instructions, .len = len};
}

const GirIR *
gir_program_view_get(const GirProgramView *view, GirValueId id) {
    GIR_ASSERT(id < view->len);

    return view->instructions[id];
}

void
gir_program_free(GirProgram *program) {
    arena_release(program->arena);
}

GirValueId
gir_program_shared_root(const GirProgram *program, GirValueId id) {
    const u64 *previous = gir_map_get(&program->shared_images, id);
    while (previous) {
        id = (GirValueId)*previous;
        previous = gir_map_get(&program->shared_images, id);
    }

    return id;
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
