#include "gir_module.h"

#include <string.h>

typedef struct GirCompileFrame GirCompileFrame;
struct GirCompileFrame {
    GirInstrId id;
    usize next_operand;
};

typedef struct GirCompileWalk GirCompileWalk;
struct GirCompileWalk {
    const GirIR *instructions;
    usize instructions_len;
    GirCompileFrame *stack;
    u8 *state;
    GirInstrId *order;
    usize order_len;
};

enum {
    GIR_COMPILE_UNVISITED,
    GIR_COMPILE_VISITING,
    GIR_COMPILE_DONE,
};

static GIR_BOOL
gir_compile_operand(const GirIR *ir, usize index, GirInstrId *operand) {
    GirInstrId operands[2];
    usize operands_len = sizeof operands / sizeof operands[0];
    switch (ir->kind) {
    case GIR_IR_ARRAY: {
        if (index == 0) {
            *operand = ir->array.ty;
            return true;
        }

        if (index - 1 < ir->array.elements_len) {
            *operand = ir->array.elements[index - 1];
            return true;
        }

        return false;
    }
    case GIR_IR_INDEX: {
        operands[0] = ir->index.array;
        operands[1] = ir->index.index;
        break;
    }
    case GIR_IR_EXPORT: {
        operands[0] = ir->export.resource;
        operands[1] = ir->export.access;
        break;
    }
    case GIR_IR_CONSTRUCT_BUFFER: {
        operands[0] = ir->construct_buffer.size;
        operands[1] = ir->construct_buffer.initial_access;
        break;
    }
    case GIR_IR_COPY_BUFFER: {
        operands[0] = ir->copy_buffer.src;
        operands[1] = ir->copy_buffer.dst;
        break;
    }
    case GIR_IR_FILL_BUFFER: {
        operands[0] = ir->fill_buffer.buffer;
        operands_len = 1;
        break;
    }
    case GIR_IR_PHI: {
        if (index < ir->phi.incoming_len) {
            *operand = ir->phi.incoming[index].value;
            return true;
        }

        return false;
    }
    case GIR_IR_BRANCH_CONDITIONAL: {
        operands[0] = ir->branch_conditional.condition;
        operands_len = 1;
        break;
    }
    case GIR_IR_LABEL:
    case GIR_IR_SELECTION_MERGE:
    case GIR_IR_BRANCH:
    case GIR_IR_RETURN:
    case GIR_IR_NOOP:
    case GIR_IR_CONST:
    case GIR_IR_TYPE:
    case GIR_IR_VARIABLE:
    default: return false;
    }

    if (index >= operands_len) {
        return false;
    }

    *operand = operands[index];

    return true;
}

static GIR_BOOL
gir_compile_visit(GirCompileWalk *walk, GirInstrId root) {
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
        GirInstrId operand;
        if (!gir_compile_operand(&walk->instructions[frame->id], frame->next_operand, &operand)) {
            walk->state[frame->id] = GIR_COMPILE_DONE;
            walk->order[walk->order_len++] = frame->id;
            --depth;
            continue;
        }

        ++frame->next_operand;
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
gir_compile_roots(GirCompileWalk *walk, usize roots_len, const GirInstrId *roots) {
    for (usize i = 0; i < roots_len; ++i) {
        if (!gir_compile_visit(walk, roots[i])) {
            return false;
        }
    }

    for (usize i = 0; i < walk->instructions_len; ++i) {
        const GirIR *ir = &walk->instructions[i];

        GirInstrId root;
        switch (ir->kind) {
        case GIR_IR_TYPE: {
            root = (GirInstrId)i;
            break;
        }
        case GIR_IR_BRANCH_CONDITIONAL: {
            root = ir->branch_conditional.condition;
            break;
        }
        default: continue;
        }

        if (!gir_compile_visit(walk, root)) {
            return false;
        }
    }

    return true;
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
    case GIR_IR_CONSTRUCT_BUFFER: {
        return span_of[ir->construct_buffer.size] == 0 &&
               span_of[ir->construct_buffer.initial_access] == 0;
    }
    case GIR_IR_ARRAY: {
        if (span_of[ir->array.ty] != 0) {
            return false;
        }

        for (u32 i = 0; i < ir->array.elements_len; ++i) {
            if (span_of[ir->array.elements[i]] != 0) {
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
    GirInstrId marker;
};

static usize
gir_compile_layout_blocks(Arena *arena, const GirCompileWalk *walk, GirInstrId *instructions) {
    usize markers_len = 0;
    for (usize i = 0; i < walk->instructions_len; ++i) {
        markers_len += gir_compile_is_block_marker(walk->instructions[i].kind);
    }
    if (markers_len == 0) {
        memcpy(instructions, walk->order, walk->order_len * sizeof *instructions);
        return walk->order_len;
    }

    const usize spans_len = markers_len + 2;
    GirLayoutSpan *spans = push_array(arena, GirLayoutSpan, spans_len);
    usize *span_of = push_array_no_zero(arena, usize, walk->instructions_len);
    usize span = 1;
    for (usize i = 0; i < walk->instructions_len; ++i) {
        span_of[i] = span;
        if (gir_compile_is_block_marker(walk->instructions[i].kind)) {
            spans[span++].marker = (GirInstrId)i;
        }
    }

    for (usize i = 0; i < walk->order_len; ++i) {
        const GirInstrId id = walk->order[i];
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
        spans[i].next = length;
        length += spans[i].count;
        if (i <= markers_len) {
            instructions[length++] = spans[i].marker;
        }
    }

    for (usize i = 0; i < walk->order_len; ++i) {
        const GirInstrId id = walk->order[i];
        if (!gir_compile_is_block_marker(walk->instructions[id].kind)) {
            instructions[spans[span_of[id]].next++] = id;
        }
    }
    return length;
}

GIR_BOOL
gir_program_label_index(const GirProgram *program, GirInstrId label, u32 *index) {
    u32 ignored;
    return gir_table_find(&program->labels, label, index ? index : &ignored);
}

static GIR_BOOL
gir_compile_targets_exist(const GirProgram *program, const GirIR *ir) {
    switch (ir->kind) {
    case GIR_IR_BRANCH: return gir_program_label_index(program, ir->branch.target, GIR_NULLPTR);
    case GIR_IR_BRANCH_CONDITIONAL:
        return gir_program_label_index(program, ir->branch_conditional.merge, GIR_NULLPTR) &&
               gir_program_label_index(program, ir->branch_conditional.true_label, GIR_NULLPTR) &&
               gir_program_label_index(program, ir->branch_conditional.false_label, GIR_NULLPTR);
    case GIR_IR_SELECTION_MERGE:
        return gir_program_label_index(program, ir->selection_merge.merge, GIR_NULLPTR);
    case GIR_IR_PHI: {
        for (u32 i = 0; i < ir->phi.incoming_len; ++i) {
            if (!gir_program_label_index(program, ir->phi.incoming[i].label, GIR_NULLPTR)) {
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
    gir_table_init(&program->labels, (GirHashSeed){GIR_HASH_SEED, GIR_HASH_SEED});
    for (usize i = 0; i < program->instructions_len; ++i) {
        const GirIR *ir = &instructions[program->instructions[i]];
        if (ir->kind == GIR_IR_LABEL &&
            (gir_program_label_index(program, ir->label, GIR_NULLPTR) ||
             !gir_table_insert(program->arena, &program->labels, ir->label, (u32)i))) {
            return false;
        }
    }

    for (usize i = 0; i < program->instructions_len; ++i) {
        if (!gir_compile_targets_exist(program, &instructions[program->instructions[i]])) {
            return false;
        }
    }

    return true;
}

GirProgram *
gir_module_compile(const GirModule *module, usize roots_len, const GirInstrId *roots) {
    if (!module || (roots_len != 0 && !roots)) {
        return GIR_NULLPTR;
    }

    Arena *arena = ARENA_ALLOC();
    GirProgram *program = push_array(arena, GirProgram, 1);
    const usize instructions_len = gir_vec_length(module->instructions);
    GirInstrId *instructions = push_array_no_zero(arena, GirInstrId, instructions_len);

    Temp scratch = temp_begin(arena);
    GirCompileWalk walk = {
        .instructions = module->instructions,
        .instructions_len = instructions_len,
        .stack = push_array_no_zero(arena, GirCompileFrame, instructions_len),
        .state = push_array(arena, u8, instructions_len),
        .order = push_array_no_zero(arena, GirInstrId, instructions_len),
    };
    if (!gir_compile_roots(&walk, roots_len, roots)) {
        arena_release(arena);
        return GIR_NULLPTR;
    }

    *program = (GirProgram){
        .arena = arena,
        .instructions = instructions,
        .instructions_len = gir_compile_layout_blocks(arena, &walk, instructions),
    };
    temp_end(scratch);

    if (!gir_compile_resolve_labels(program, module->instructions)) {
        gir_program_free(program);
        return GIR_NULLPTR;
    }
    return program;
}

void
gir_program_free(GirProgram *program) {
    arena_release(program->arena);
}
