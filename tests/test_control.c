#include "compiler/gir_program.h"
#include "ir/gir_module.h"

#include "test.h"

static usize
position_of(const GirProgram *program, GirValueId id) {
    for (usize i = 0; i < program->instructions_len; i++) {
        if (program->instructions[i] == id) {
            return i;
        }
    }

    return ~(usize)0;
}

static usize
count_kind(const GirProgram *program, GirIRKind kind) {
    usize count = 0;
    for (usize i = 0; i < program->instructions_len; i++) {
        count += gir_program_get(program, program->instructions[i])->kind == kind;
    }

    return count;
}

static GirValueId
find_label(const GirModule *module, GirLabelId label) {
    for (u32 i = 0; i < module->instructions.len; i++) {
        const GirIR *ir = &module->instructions.data[i];
        if (ir->kind == GIR_IR_LABEL && ir->label.label == label) {
            return i;
        }
    }

    return GIR_INVALID_VALUE;
}

static GirValueId
write_in_compute(GirModule *module, GirValueId buffer) {
    const GirResourceAccess attachments[] = {{buffer, GIR_ACCESS_COMPUTE_WRITE}};
    GirValueId written;
    gir_begin_compute(module, attachments, 1);
    gir_bind_compute_pipeline(module, 0);
    gir_dispatch(module, GIR_COUNT(1), GIR_COUNT(1), GIR_COUNT(1));
    gir_end_compute(module, &written);

    return written;
}

static void
test_if_else_places_labels_and_phi(void) {
    GirModule *module = gir_module_new();
    const GirValueId target = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirValueId condition = gir_declare_bool_var(module, "condition", true);

    gir_if(module, condition);
    const GirValueId written = write_in_compute(module, target);
    gir_else(module, &written, 1);
    GirValueId merged;
    gir_end_if(module, &target, 1, &merged);

    enum { ENTRY = 0, MERGE = 1, THEN = 2, ELSE = 3 };
    CHECK(module->label_count == 4 && module->selections.len == 0);
    CHECK(gir_module_block_of(module, written) == THEN);
    CHECK(gir_module_block_of(module, merged) == MERGE);
    CHECK(gir_module_block_of(module, target) == ENTRY);

    const GirIR *phi = gir_module_get(module, merged);
    CHECK(phi->kind == GIR_IR_PHI && phi->phi.incoming_len == 2);
    CHECK(phi->phi.incoming[0].value == written && phi->phi.incoming[0].label == THEN);
    CHECK(phi->phi.incoming[1].value == target && phi->phi.incoming[1].label == ELSE);
    CHECK(gir_ir_underlying_object(phi).next == written);

    CHECK(find_label(module, ENTRY) == GIR_INVALID_VALUE);
    const GirValueId then_label = find_label(module, THEN);
    const GirValueId selection = then_label - 2;
    const GirValueId else_label = find_label(module, ELSE);
    const GirValueId merge_label = find_label(module, MERGE);
    CHECK(selection < then_label && then_label < else_label && else_label < merge_label);
    CHECK(module->instructions.data[then_label - 1].kind == GIR_IR_BRANCH_CONDITIONAL);
    CHECK(module->instructions.data[then_label - 2].kind == GIR_IR_SELECTION_MERGE);
    CHECK(module->instructions.data[else_label - 1].kind == GIR_IR_BRANCH);
    CHECK(module->instructions.data[else_label - 1].branch.target == MERGE);
    CHECK(module->instructions.data[merge_label - 1].kind == GIR_IR_BRANCH);
    CHECK(module->instructions.data[merge_label - 1].branch.target == MERGE);
    CHECK(module->instructions.data[then_label - 1].branch_conditional.true_label == THEN);
    CHECK(module->instructions.data[then_label - 1].branch_conditional.false_label == ELSE);
    CHECK(module->instructions.data[then_label - 2].selection_merge.merge == MERGE);

    GirProgram *program = gir_module_compile(module, GIR_NULLPTR, 1, &merged);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        CHECK(position_of(program, selection) < position_of(program, then_label));
        CHECK(position_of(program, then_label) < position_of(program, written));
        CHECK(position_of(program, written) < position_of(program, merge_label));
        CHECK(position_of(program, else_label) == ~(usize)0);
        CHECK(position_of(program, merge_label) < position_of(program, merged));
        CHECK(position_of(program, condition) < position_of(program, selection));
        CHECK(position_of(program, target) < position_of(program, selection));
        CHECK(count_kind(program, GIR_IR_LABEL) == 2);
        CHECK(count_kind(program, GIR_IR_BEGIN_COMPUTE) == 1);
        for (usize i = 0; i < program->instructions_len; i++) {
            if (gir_program_get(program, program->instructions[i])->kind == GIR_IR_BEGIN_COMPUTE) {
                CHECK(i > position_of(program, then_label) && i < position_of(program, merge_label));
            }
        }

        u32 index;
        CHECK(gir_program_label_index(program, MERGE, &index));
        CHECK(gir_program_label_index(program, THEN, &index));
        CHECK(!gir_program_label_index(program, ELSE, &index));
        const GirBranchConditional *branch =
            &gir_program_get(program, then_label - 1)->branch_conditional;
        CHECK(branch->true_label == THEN && branch->false_label == MERGE);
        const GirPhi *rewired = &gir_program_get(program, merged)->phi;
        CHECK(rewired->incoming[0].label == THEN && rewired->incoming[1].label == ENTRY);

        CHECK(!gir_program_label_index(program, ENTRY, &index));

        CHECK(gir_program_label_index(program, MERGE, &index));
        CHECK(program->instructions[index] == merge_label);
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_nested_selections(void) {
    GirModule *module = gir_module_new();
    const GirValueId target = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirValueId outer_condition = gir_declare_bool_var(module, "outer", true);
    const GirValueId inner_condition = gir_declare_bool_var(module, "inner", false);

    gir_if(module, outer_condition);
    CHECK(module->selections.len == 1);
    gir_if(module, inner_condition);
    CHECK(module->selections.len == 2);
    const GirValueId written = write_in_compute(module, target);
    gir_else(module, &written, 1);
    GirValueId inner;
    gir_end_if(module, &target, 1, &inner);
    CHECK(module->selections.len == 1);
    gir_else(module, &inner, 1);
    GirValueId outer;
    gir_end_if(module, &target, 1, &outer);
    CHECK(module->selections.len == 0);

    enum {
        OUTER_MERGE = 1,
        OUTER_THEN = 2,
        OUTER_ELSE = 3,
        INNER_MERGE = 4,
        INNER_THEN = 5,
        INNER_ELSE = 6,
    };
    CHECK(module->label_count == 7);
    CHECK(gir_module_block_of(module, written) == INNER_THEN);
    CHECK(gir_module_block_of(module, inner) == INNER_MERGE);
    CHECK(gir_module_block_of(module, outer) == OUTER_MERGE);

    const GirPhi *inner_phi = &gir_module_get(module, inner)->phi;
    CHECK(inner_phi->incoming[0].value == written && inner_phi->incoming[0].label == INNER_THEN);
    CHECK(inner_phi->incoming[1].value == target && inner_phi->incoming[1].label == INNER_ELSE);
    const GirPhi *outer_phi = &gir_module_get(module, outer)->phi;
    CHECK(outer_phi->incoming[0].value == inner && outer_phi->incoming[0].label == INNER_MERGE);
    CHECK(outer_phi->incoming[1].value == target && outer_phi->incoming[1].label == OUTER_ELSE);

    GirProgram *program = gir_module_compile(module, GIR_NULLPTR, 1, &outer);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        const GirLabelId order[] = {OUTER_THEN, INNER_THEN, INNER_MERGE, OUTER_MERGE};
        usize previous = 0;
        for (usize i = 0; i < sizeof order / sizeof order[0]; i++) {
            u32 index;
            CHECK(gir_program_label_index(program, order[i], &index));
            CHECK(i == 0 || index > previous);
            previous = index;
        }

        CHECK(count_kind(program, GIR_IR_LABEL) == 4);
        CHECK(find_label(module, 0) == GIR_INVALID_VALUE);
        CHECK(count_kind(program, GIR_IR_SELECTION_MERGE) == 2);
        CHECK(count_kind(program, GIR_IR_BRANCH_CONDITIONAL) == 2);
        CHECK(count_kind(program, GIR_IR_BRANCH) == 2);
        CHECK(count_kind(program, GIR_IR_PHI) == 2);
        CHECK(position_of(program, written) > position_of(program, find_label(module, INNER_THEN)));
        CHECK(position_of(program, written) < position_of(program, find_label(module, INNER_MERGE)));
        CHECK(find_label(module, INNER_ELSE) != GIR_INVALID_VALUE);
        CHECK(position_of(program, find_label(module, INNER_ELSE)) == ~(usize)0);
        CHECK(position_of(program, find_label(module, OUTER_ELSE)) == ~(usize)0);
        CHECK(position_of(program, inner) > position_of(program, find_label(module, INNER_MERGE)));
        CHECK(position_of(program, inner) < position_of(program, find_label(module, OUTER_MERGE)));
        CHECK(position_of(program, outer) > position_of(program, find_label(module, OUTER_MERGE)));
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_sequential_selections_declare_fresh_labels(void) {
    GirModule *module = gir_module_new();
    const GirValueId condition = gir_declare_bool_var(module, "condition", true);
    for (u32 i = 0; i < 3; i++) {
        gir_if(module, condition);
        gir_else(module, GIR_NULLPTR, 0);
        gir_end_if(module, GIR_NULLPTR, 0, GIR_NULLPTR);
    }

    CHECK(module->label_count == 10 && module->selections.len == 0);
    const GirValueId last = module->instructions.len - 1;
    CHECK(module->instructions.data[last].kind == GIR_IR_LABEL);
    CHECK(module->instructions.data[last].label.label == 7);
    for (u32 i = 0; i < module->instructions.len; i++) {
        CHECK(module->instructions.data[i].kind != GIR_IR_PHI);
    }

    GirProgram *program = gir_module_compile(module, GIR_NULLPTR, 1, &last);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        CHECK(count_kind(program, GIR_IR_LABEL) == 1);
        CHECK(count_kind(program, GIR_IR_BRANCH) == 1);
        CHECK(count_kind(program, GIR_IR_BRANCH_CONDITIONAL) == 0);
        CHECK(count_kind(program, GIR_IR_SELECTION_MERGE) == 0);
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_several_values_merge_in_order(void) {
    GirModule *module = gir_module_new();
    const GirValueId first = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirValueId second = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirValueId condition = gir_declare_bool_var(module, "condition", false);

    gir_if(module, condition);
    const GirValueId taken[] = {write_in_compute(module, first), second};
    gir_else(module, taken, 2);
    const GirValueId skipped[] = {first, write_in_compute(module, second)};
    GirValueId merged[2];
    gir_end_if(module, skipped, 2, merged);

    const GirPhi *first_phi = &gir_module_get(module, merged[0])->phi;
    const GirPhi *second_phi = &gir_module_get(module, merged[1])->phi;
    CHECK(merged[0] + 1 == merged[1]);
    CHECK(first_phi->incoming[0].value == taken[0] && first_phi->incoming[1].value == first);
    CHECK(second_phi->incoming[0].value == second);
    CHECK(second_phi->incoming[1].value == skipped[1]);
    CHECK(second_phi->incoming[0].label == 2 && second_phi->incoming[1].label == 3);
    CHECK(gir_module_resource_root(module, merged[0]) == first);
    CHECK(gir_module_resource_root(module, merged[1]) == second);

    GirProgram *program = gir_module_compile(module, GIR_NULLPTR, 2, merged);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        CHECK(count_kind(program, GIR_IR_BEGIN_COMPUTE) == 2);
        CHECK(position_of(program, merged[0]) < position_of(program, merged[1]));
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_entry_block_is_implicit(void) {
    GirModule *module = gir_module_new();
    const GirValueId buffer = gir_transient_buffer(module, &(GirBufferInfo){.size = 8});
    const GirValueId before = write_in_compute(module, buffer);
    const GirValueId condition = gir_declare_bool_var(module, "condition", true);
    CHECK(gir_module_block_of(module, before) == 0);
    CHECK(gir_module_block_of(module, condition) == 0);

    gir_if(module, condition);
    const GirValueId inside = write_in_compute(module, before);
    gir_else(module, &inside, 1);
    GirValueId merged;
    gir_end_if(module, &before, 1, &merged);
    CHECK(gir_module_block_of(module, before) == 0);
    CHECK(gir_module_block_of(module, inside) == 2);
    CHECK(gir_module_block_of(module, merged) == 1);
    CHECK(gir_module_block_of(module, module->instructions.len) == GIR_INVALID_LABEL);
    CHECK(gir_module_get(module, merged)->phi.incoming[1].label == 3);

    for (u32 i = 0; i < module->instructions.len; i++) {
        const GirIR *ir = &module->instructions.data[i];
        CHECK(ir->kind != GIR_IR_LABEL || ir->label.label != 0);
    }

    GirProgram *program = gir_module_compile(module, GIR_NULLPTR, 1, &merged);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        u32 index;
        CHECK(!gir_program_label_index(program, 0, &index));
        const usize selection = position_of(program, find_label(module, 2) - 2);
        CHECK(position_of(program, before) < selection);
        CHECK(position_of(program, condition) < selection);
        for (usize i = 0; i < selection; i++) {
            const GirIRKind kind = gir_program_get(program, program->instructions[i])->kind;
            CHECK(kind != GIR_IR_LABEL && kind != GIR_IR_BRANCH);
            CHECK(kind != GIR_IR_BRANCH_CONDITIONAL && kind != GIR_IR_PHI);
        }

        CHECK(count_kind(program, GIR_IR_LABEL) == 2);
        CHECK(gir_program_get(program, merged)->phi.incoming[1].label == 0);
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_misplaced_blocks_are_logged_and_dropped(void) {
    GirModule *module = gir_module_new();
    const GirValueId condition = gir_declare_bool_var(module, "condition", true);
    gir_if(module, condition);
    const u32 len = module->instructions.len;
    gir_module_place_label(module, 2);
    gir_module_place_label(module, 0);
    CHECK(module->instructions.len == len && module->current_block == 2);

    gir_module_close_arm(module, 1);
    CHECK(module->instructions.len == len + 1);
    gir_module_close_arm(module, 1);
    CHECK(module->instructions.len == len + 1);
    CHECK(module->blocks.len == 2);
    gir_module_free(module);
}

static void
test_modules_without_selections_have_no_labels(void) {
    GirModule *module = gir_module_new();
    const GirValueId buffer = gir_transient_buffer(module, &(GirBufferInfo){.size = 8});
    const GirValueId written = write_in_compute(module, buffer);
    for (u32 i = 0; i < module->instructions.len; i++) {
        CHECK(module->instructions.data[i].kind != GIR_IR_LABEL);
    }

    CHECK(gir_module_block_of(module, written) == 0);
    CHECK(gir_module_block_of(module, module->instructions.len + 5) == GIR_INVALID_LABEL);
    GirProgram *program = gir_module_compile(module, GIR_NULLPTR, 1, &written);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        CHECK(count_kind(program, GIR_IR_LABEL) == 0);
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_selection_closes_an_open_pass(void) {
    GirModule *module = gir_module_new();
    const GirValueId buffer = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirValueId condition = gir_declare_bool_var(module, "condition", true);
    const GirResourceAccess attachments[] = {{buffer, GIR_ACCESS_COMPUTE_WRITE}};

    gir_begin_compute(module, attachments, 1);
    CHECK(module->pass.is_open);
    gir_if(module, condition);
    CHECK(!module->pass.is_open);
    gir_begin_compute(module, attachments, 1);
    CHECK(module->pass.is_open);
    gir_else(module, GIR_NULLPTR, 0);
    CHECK(!module->pass.is_open);
    gir_begin_compute(module, attachments, 1);
    gir_end_if(module, GIR_NULLPTR, 0, GIR_NULLPTR);
    CHECK(!module->pass.is_open && module->selections.len == 0);

    usize begins = 0;
    for (u32 i = 0; i < module->instructions.len; i++) {
        const GirIRKind kind = module->instructions.data[i].kind;
        begins += kind == GIR_IR_BEGIN_COMPUTE;
        CHECK(kind != GIR_IR_END_COMPUTE);
    }

    CHECK(begins == 3);
    gir_module_free(module);
}

int
main(void) {
    test_if_else_places_labels_and_phi();
    test_nested_selections();
    test_sequential_selections_declare_fresh_labels();
    test_several_values_merge_in_order();
    test_entry_block_is_implicit();
    test_misplaced_blocks_are_logged_and_dropped();
    test_modules_without_selections_have_no_labels();
    test_selection_closes_an_open_pass();

    return gir_test_failed;
}
