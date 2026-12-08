#include "gir_module.h"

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
    GirInstrId pair[2];
    switch (ir->kind) {
    case GIR_IR_ARRAY:
        if (index == 0) {
            *operand = ir->array.ty;
            return true;
        }
        if (index - 1 < ir->array.elements_len) {
            *operand = ir->array.elements[index - 1];
            return true;
        }
        return false;
    case GIR_IR_INDEX:
        pair[0] = ir->index.array;
        pair[1] = ir->index.index;
        break;
    case GIR_IR_EXPORT:
        pair[0] = ir->export.resource;
        pair[1] = ir->export.access;
        break;
    case GIR_IR_PHI:
        if (index < ir->phi.incoming_len) {
            *operand = ir->phi.incoming[index].value;
            return true;
        }
        return false;
    case GIR_IR_BRANCH_CONDITIONAL:
        if (index == 0) {
            *operand = ir->branch_conditional.condition;
            return true;
        }
        return false;
    // Block labels are resolved during control-flow layout.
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

    if (index >= sizeof pair / sizeof pair[0]) {
        return false;
    }

    *operand = pair[index];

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
        if (ir->kind == GIR_IR_BRANCH_CONDITIONAL &&
            !gir_compile_visit(walk, ir->branch_conditional.condition)) {
            return false;
        }
    }

    for (usize i = 0; i < walk->instructions_len; ++i) {
        if (walk->instructions[i].kind == GIR_IR_TYPE && !gir_compile_visit(walk, (GirInstrId)i)) {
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
    GirInstrId *order = push_array_no_zero(arena, GirInstrId, instructions_len);

    Temp scratch = temp_begin(arena);
    GirCompileWalk walk = {
        .instructions = module->instructions,
        .instructions_len = instructions_len,
        .stack = push_array_no_zero(arena, GirCompileFrame, instructions_len),
        .state = push_array(arena, u8, instructions_len),
        .order = order,
    };
    if (!gir_compile_roots(&walk, roots_len, roots)) {
        arena_release(arena);
        return GIR_NULLPTR;
    }

    temp_end(scratch);

    *program = (GirProgram){
        .arena = arena,
        .instructions = order,
        .instructions_len = walk.order_len,
    };

    return program;
}

void
gir_program_free(GirProgram *program) {
    arena_release(program->arena);
}
