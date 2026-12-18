#include "compiler/gir_program.h"
#include "ir/gir_access.h"
#include "ir/gir_module.h"

#include <string.h>

enum {
    GIR_OPT_RENDERED = 1 << 0,
    GIR_OPT_BLOCKED = 1 << 1,
};

static void
gir_opt_store(GirProgram *program, const GirValueId *ids, usize len) {
    program->instructions = gir_array_clone(program->arena, ids, (u32)len, sizeof *ids);
    program->instructions_len = len;
}

static void
gir_opt_erase(GirValueId *ids, usize *len, usize first, usize count) {
    memmove(&ids[first], &ids[first + count], (*len - first - count) * sizeof *ids);
    *len -= count;
}

static void
gir_opt_insert(GirValueId *ids, usize *len, usize at, GirValueId id) {
    memmove(&ids[at + 1], &ids[at], (*len - at) * sizeof *ids);
    ids[at] = id;
    (*len)++;
}

static GirValueId
gir_opt_first_element(const GirModule *module, GirValueId id) {
    const GirValueId root = gir_module_resource_root(module, id);
    if (root >= module->instructions.len || gir_module_get(module, root)->kind != GIR_IR_ARRAY) {
        return id;
    }

    const GirArray *array = &gir_module_get(module, root)->array;
    for (u32 i = 0; i < array->elements_len; i++) {
        const GirValueId element = gir_opt_first_element(module, array->elements[i]);
        if (element != GIR_INVALID_VALUE) {
            return element;
        }
    }

    return GIR_INVALID_VALUE;
}

static GIR_BOOL
gir_opt_is_one(const GirModule *module, GirValueId id) {
    if (id == GIR_INVALID_VALUE) {
        return false;
    }

    const GirIR *ir = gir_module_get(module, id);

    return ir->kind == GIR_IR_CONST && ir->constant.kind == GIR_CONST_U32 && ir->constant.u32 == 1;
}

// a load op clears the one mip and layer the view renders to, and only the depth aspect
static GIR_BOOL
gir_opt_is_single_image(const GirModule *module, GirValueId source) {
    const GirValueId root = gir_module_resource_root(module, source);
    if (root < module->instructions.len && gir_module_get(module, root)->kind == GIR_IR_ARRAY) {
        return false;
    }

    const GirIR *resource = gir_module_resolve_resource(module, source);
    if (!resource) {
        return false;
    }

    switch (resource->kind) {
    case GIR_IR_SWAPCHAIN_IMAGE: return true;
    case GIR_IR_CONSTRUCT_IMAGE: {
        const GirConstructImage *construct = &resource->construct_image;

        return gir_opt_is_one(module, construct->level_count) &&
               gir_opt_is_one(module, construct->layer_count) &&
               (gir_format_aspect(construct->format) & GIR_ASPECT_STENCIL) == 0 &&
               gir_subresource_is_whole(gir_module_resource_range(module, source));
    }
    default: return false;
    }
}

// the attachment the executor sizes a rendering pass from when the pass names no area
static GIR_BOOL
gir_opt_sizing_attachment(
    const GirModule *module, const GirBeginRendering *pass, GirValueId *sizing
) {
    const GirAccess ranges[] = {GIR_ACCESS_COLOR_RW, GIR_ACCESS_DEPTH_STENCIL_RW};
    for (u32 range = 0; range < 2; range++) {
        for (u32 i = 0; i < pass->attachments_len; i++) {
            const GirAttachment *attachment = &pass->attachments[i];
            if ((gir_module_resolve_access(module, attachment->access) & ranges[range]) == 0) {
                continue;
            }

            const GirValueId element = gir_opt_first_element(module, attachment->resource);
            if (element != GIR_INVALID_VALUE) {
                *sizing = element;

                return true;
            }
        }
    }

    return false;
}

static GIR_BOOL
gir_opt_extent_of(const GirModule *module, GirValueId image, GirExtent2D *extent) {
    GirExtent3D full;
    if (!gir_module_image_extent(module, image, &full)) {
        return false;
    }

    *extent = (GirExtent2D){.width = full.width, .height = full.height};

    return true;
}

// a load op clears only the render area, so the area has to be the whole image
static GIR_BOOL
gir_opt_pass_covers(
    const GirModule *module, const GirBeginRendering *pass, GirValueId cleared, GirValueId source
) {
    if (pass->layer_count != 1) {
        return false;
    }

    GirValueId sizing = GIR_INVALID_VALUE;
    const GIR_BOOL has_sizing = gir_opt_sizing_attachment(module, pass, &sizing);
    if (pass->render_area == GIR_INVALID_VALUE && has_sizing && sizing == cleared) {
        return true;
    }

    GirExtent2D area;
    GIR_BOOL has_area = false;
    if (pass->render_area != GIR_INVALID_VALUE) {
        has_area = gir_module_extent_2d(module, pass->render_area, &area);
    } else if (has_sizing) {
        has_area = gir_opt_extent_of(module, sizing, &area);
    }

    GirExtent2D image;

    return has_area && gir_opt_extent_of(module, source, &image) && area.width == image.width &&
           area.height == image.height;
}

static GIR_BOOL
gir_opt_is_written_by(const GirModule *module, const GirBeginRendering *pass, GirValueId cleared) {
    for (u32 i = 0; i < pass->attachments_len; i++) {
        const GirAttachment *attachment = &pass->attachments[i];
        if (attachment->resource != cleared) {
            continue;
        }

        const GirAccess access = gir_module_resolve_access(module, attachment->access);
        const GIR_BOOL is_attachment_write =
            gir_access_writes(access) &&
            (access & (GIR_ACCESS_COLOR_RW | GIR_ACCESS_DEPTH_STENCIL_RW)) != 0;
        if (!is_attachment_write) {
            return false;
        }
    }

    return true;
}

static GIR_BOOL
gir_opt_is_folded(const GirModule *module, const u8 *state, GirValueId id) {
    return id < module->instructions.len && module->instructions.data[id].kind == GIR_IR_CLEAR &&
           state[id] == GIR_OPT_RENDERED;
}

static void
gir_opt_fold_rendering(GirModule *module, const u8 *state, GirBeginRendering *begin) {
    u32 folded_len = 0;
    for (u32 i = 0; i < begin->attachments_len; i++) {
        folded_len += gir_opt_is_folded(module, state, begin->attachments[i].resource);
    }

    if (folded_len == 0) {
        return;
    }

    GirAttachment *attachments = gir_array_clone(
        module->arena,
        begin->attachments,
        begin->attachments_len,
        sizeof *attachments
    );
    GirAttachmentClear *clears =
        push_array_no_zero(module->arena, GirAttachmentClear, begin->clears_len + folded_len);
    if (begin->clears_len != 0) {
        memcpy(clears, begin->clears, begin->clears_len * sizeof *clears);
    }

    u32 clears_len = begin->clears_len;
    for (u32 i = 0; i < begin->attachments_len; i++) {
        if (!gir_opt_is_folded(module, state, attachments[i].resource)) {
            continue;
        }

        const GirClear *clear = &module->instructions.data[attachments[i].resource].clear;
        attachments[i].resource = clear->attachment;
        clears[clears_len++] =
            (GirAttachmentClear){.attachment = clear->attachment, .color = clear->color};
    }

    begin->attachments = attachments;
    begin->clears = clears;
    begin->clears_len = clears_len;
}

void
gir_program_fold_clears(GirProgram *program, GirModule *module) {
    Arena *scratch = ARENA_ALLOC();
    u8 *state = push_array(scratch, u8, module->instructions.len);
    GIR_BOOL is_clear_present = false;
    for (usize i = 0; i < program->instructions_len; i++) {
        const GirValueId id = program->instructions[i];
        const GirIR *ir = &module->instructions.data[id];
        if (ir->kind == GIR_IR_CLEAR) {
            is_clear_present = true;
            if (!gir_opt_is_single_image(module, ir->clear.attachment)) {
                state[id] |= GIR_OPT_BLOCKED;
            }
        }
    }

    if (!is_clear_present) {
        arena_release(scratch);

        return;
    }

    for (usize i = 0; i < program->instructions_len; i++) {
        const GirIR *ir = &module->instructions.data[program->instructions[i]];
        u32 cursor = 0;
        GirValueId operand;
        while (gir_ir_next_operand(ir, &cursor, &operand)) {
            const GirIR *used = &module->instructions.data[operand];
            if (used->kind != GIR_IR_CLEAR || (state[operand] & GIR_OPT_BLOCKED) != 0) {
                continue;
            }

            GIR_BOOL is_allowed = false;
            switch (ir->kind) {
            case GIR_IR_BEGIN_RENDERING: {
                state[operand] |= GIR_OPT_RENDERED;
                is_allowed = gir_opt_is_written_by(module, &ir->begin_rendering, operand) &&
                             gir_opt_pass_covers(
                                 module,
                                 &ir->begin_rendering,
                                 operand,
                                 used->clear.attachment
                             );
            } break;
            case GIR_IR_PASS_RESULT: is_allowed = ir->pass_result.resource == operand; break;
            default:;
            }

            if (!is_allowed) {
                state[operand] |= GIR_OPT_BLOCKED;
            }
        }
    }

    GirValueId *kept = push_array_no_zero(scratch, GirValueId, program->instructions_len);
    usize kept_len = 0;
    for (usize i = 0; i < program->instructions_len; i++) {
        const GirValueId id = program->instructions[i];
        if (!gir_opt_is_folded(module, state, id)) {
            kept[kept_len++] = id;
        }
    }

    if (kept_len == program->instructions_len) {
        arena_release(scratch);

        return;
    }

    for (usize i = 0; i < kept_len; i++) {
        GirIR *ir = &module->instructions.data[kept[i]];
        switch (ir->kind) {
        case GIR_IR_BEGIN_RENDERING: {
            gir_opt_fold_rendering(module, state, &ir->begin_rendering);
        } break;
        case GIR_IR_PASS_RESULT: {
            if (gir_opt_is_folded(module, state, ir->pass_result.resource)) {
                ir->pass_result.resource =
                    module->instructions.data[ir->pass_result.resource].clear.attachment;
            }
        } break;
        default:;
        }
    }

    gir_opt_store(program, kept, kept_len);
    arena_release(scratch);
}

typedef struct GirOptBlock GirOptBlock;
struct GirOptBlock {
    GirLabelId label;
    usize start;
    usize terminator;
};

typedef struct GirOptPhi GirOptPhi;
struct GirOptPhi {
    GirValueId id;
    u32 incoming_len;
    GirPhiIncoming *incoming;
};

static usize
gir_opt_find_blocks(const GirModule *module, const GirValueId *ids, usize len, GirOptBlock *blocks) {
    usize blocks_len = 0;
    GIR_BOOL is_open = true;
    GirOptBlock open = {.label = GIR_ENTRY_LABEL};
    for (usize i = 0; i < len; i++) {
        const GirIR *ir = &module->instructions.data[ids[i]];
        if (ir->kind == GIR_IR_LABEL) {
            open = (GirOptBlock){.label = ir->label.label, .start = i};
            is_open = true;
        } else if (is_open && gir_ir_is_terminator(ir)) {
            open.terminator = i;
            blocks[blocks_len++] = open;
            is_open = false;
        }
    }

    return blocks_len;
}

static GIR_BOOL
gir_opt_targets(const GirIR *terminator, GirLabelId label) {
    switch (terminator->kind) {
    case GIR_IR_BRANCH: return terminator->branch.target == label;
    case GIR_IR_BRANCH_CONDITIONAL: {
        return terminator->branch_conditional.true_label == label ||
               terminator->branch_conditional.false_label == label;
    }
    default: return false;
    }
}

static GIR_BOOL
gir_opt_is_empty_block(
    const GirModule *module, const GirValueId *ids, const GirOptBlock *block, const u8 *is_used
) {
    for (usize i = block->start + 1; i < block->terminator; i++) {
        const GirIR *ir = &module->instructions.data[ids[i]];
        if ((gir_ir_side_effects(ir) & GIR_SIDE_EFFECT_OBSERVABLE) != 0 || is_used[ids[i]]) {
            return false;
        }
    }

    return true;
}

static GIR_BOOL
gir_opt_wire_phis(
    Arena *arena, const GirModule *module, const GirValueId *ids, usize len, GirLabelId from,
    GirLabelId to, GirOptPhi *phis, usize *phis_len
) {
    *phis_len = 0;
    for (usize i = 0; i < len; i++) {
        const GirIR *ir = &module->instructions.data[ids[i]];
        if (ir->kind != GIR_IR_PHI) {
            continue;
        }

        const GirPhi *phi = &ir->phi;

        GIR_BOOL is_rewired = false;
        for (u32 j = 0; j < phi->incoming_len; j++) {
            is_rewired |= phi->incoming[j].label == from;
        }

        if (!is_rewired) {
            continue;
        }

        GirPhiIncoming *merged = push_array_no_zero(arena, GirPhiIncoming, phi->incoming_len);
        u32 merged_len = 0;
        for (u32 j = 0; j < phi->incoming_len; j++) {
            const GirLabelId target = phi->incoming[j].label == from ? to : phi->incoming[j].label;
            u32 found = 0;
            while (found < merged_len && merged[found].label != target) {
                found++;
            }

            if (found == merged_len) {
                merged[merged_len++] = (GirPhiIncoming){phi->incoming[j].value, target};
            } else if (merged[found].value != phi->incoming[j].value) {
                return false;
            }
        }

        phis[(*phis_len)++] =
            (GirOptPhi){.id = ids[i], .incoming_len = merged_len, .incoming = merged};
    }

    return true;
}

static GIR_BOOL
gir_opt_wire_empty_block_in(Arena *arena, GirModule *module, GirValueId *ids, usize *len) {
    GirIR *data = module->instructions.data;
    GirOptBlock *blocks = push_array_no_zero(arena, GirOptBlock, *len);
    const usize blocks_len = gir_opt_find_blocks(module, ids, *len, blocks);
    u8 *is_used = push_array(arena, u8, module->instructions.len);
    u8 *is_pinned = push_array(arena, u8, module->label_count);
    for (usize i = 0; i < *len; i++) {
        const GirIR *ir = &data[ids[i]];
        u32 cursor = 0;
        GirValueId operand;
        while (gir_ir_next_operand(ir, &cursor, &operand)) {
            is_used[operand] = 1;
        }

        if (ir->kind == GIR_IR_SELECTION_MERGE) {
            is_pinned[ir->selection_merge.merge] = 1;
        }
    }

    GirOptPhi *phis = push_array_no_zero(arena, GirOptPhi, *len);
    for (usize b = 0; b < blocks_len; b++) {
        const GirOptBlock *block = &blocks[b];
        const GirIR *branch = &data[ids[block->terminator]];
        if (block->label == GIR_ENTRY_LABEL || branch->kind != GIR_IR_BRANCH ||
            branch->branch.target == block->label || is_pinned[block->label] ||
            !gir_opt_is_empty_block(module, ids, block, is_used)) {
            continue;
        }

        usize predecessors_len = 0;
        usize predecessor = 0;
        for (usize p = 0; p < blocks_len; p++) {
            if (gir_opt_targets(&data[ids[blocks[p].terminator]], block->label)) {
                predecessors_len++;
                predecessor = p;
            }
        }

        if (predecessors_len != 1) {
            continue;
        }

        const GirLabelId from = blocks[predecessor].label;
        usize phis_len;
        if (!gir_opt_wire_phis(arena, module, ids, *len, block->label, from, phis, &phis_len)) {
            continue;
        }

        GirIR *edge = &data[ids[blocks[predecessor].terminator]];
        const GirLabelId target = branch->branch.target;
        switch (edge->kind) {
        case GIR_IR_BRANCH: edge->branch.target = target; break;
        case GIR_IR_BRANCH_CONDITIONAL: {
            if (edge->branch_conditional.true_label == block->label) {
                edge->branch_conditional.true_label = target;
            }

            if (edge->branch_conditional.false_label == block->label) {
                edge->branch_conditional.false_label = target;
            }
        } break;
        default: GIR_ASSERT(false); break;
        }

        for (usize i = 0; i < phis_len; i++) {
            GirPhi *phi = &data[phis[i].id].phi;
            phi->incoming = gir_array_clone(
                module->arena,
                phis[i].incoming,
                phis[i].incoming_len,
                sizeof *phi->incoming
            );
            phi->incoming_len = phis[i].incoming_len;
        }

        gir_opt_erase(ids, len, block->start, block->terminator - block->start + 1);

        return true;
    }

    return false;
}

static GIR_BOOL
gir_opt_wire_empty_block(Arena *arena, GirModule *module, GirValueId *ids, usize *len) {
    const Temp temp = temp_begin(arena);
    const GIR_BOOL is_changed = gir_opt_wire_empty_block_in(arena, module, ids, len);
    temp_end(temp);

    return is_changed;
}

static GIR_BOOL
gir_opt_fold_equal_targets(GirModule *module, GirValueId *ids, usize *len) {
    for (usize i = 0; i < *len; i++) {
        GirIR *ir = &module->instructions.data[ids[i]];
        if (ir->kind != GIR_IR_BRANCH_CONDITIONAL ||
            ir->branch_conditional.true_label != ir->branch_conditional.false_label) {
            continue;
        }

        const GirLabelId target = ir->branch_conditional.true_label;
        *ir = (GirIR){.kind = GIR_IR_BRANCH, .branch = {.target = target}};
        if (i > 0 && module->instructions.data[ids[i - 1]].kind == GIR_IR_SELECTION_MERGE) {
            gir_opt_erase(ids, len, i - 1, 1);
        }

        return true;
    }

    return false;
}

void
gir_program_simplify_cfg(GirProgram *program, GirModule *module) {
    Arena *scratch = ARENA_ALLOC();
    GirValueId *ids = push_array_no_zero(scratch, GirValueId, program->instructions_len);
    memcpy(ids, program->instructions, program->instructions_len * sizeof *ids);

    usize len = program->instructions_len;
    GIR_BOOL is_changed = false;
    for (;;) {
        GIR_BOOL is_step = gir_opt_wire_empty_block(scratch, module, ids, &len);
        is_step |= gir_opt_fold_equal_targets(module, ids, &len);
        if (!is_step) {
            break;
        }

        is_changed = true;
    }

    if (is_changed) {
        gir_opt_store(program, ids, len);
    }

    arena_release(scratch);
}

static GIR_BOOL
gir_opt_is_ownership_transfer(const GirIR *ir) {
    return ir->kind == GIR_IR_BARRIER &&
           (ir->barrier.src_owner != GIR_DOMAIN_NONE || ir->barrier.dst_owner != GIR_DOMAIN_NONE);
}

// a release has to stay ahead of the queue wait that hands its image over, and the acquire behind it
static GIR_BOOL
gir_opt_is_fixed(const GirIR *ir) {
    // moving a barrier above a pass would make the pass wait on the barrier's source
    const GirSideEffect fixed =
        GIR_SIDE_EFFECT_CONTROL | GIR_SIDE_EFFECT_EXTERNAL | GIR_SIDE_EFFECT_HOST;

    return (gir_ir_side_effects(ir) & fixed) != 0 || gir_ir_opens_region(ir) ||
           gir_ir_closes_region(ir) || ir->kind == GIR_IR_QUEUE_SYNC ||
           gir_opt_is_ownership_transfer(ir);
}

static GIR_BOOL
gir_opt_is_root_of(const GirModule *module, GirValueId resource, GirValueId root) {
    const GirValueId found = gir_module_resource_root(module, resource);
    if (found == root) {
        return true;
    }

    if (found >= module->instructions.len || gir_module_get(module, found)->kind != GIR_IR_ARRAY) {
        return false;
    }

    const GirArray *array = &gir_module_get(module, found)->array;
    for (u32 i = 0; i < array->elements_len; i++) {
        if (gir_opt_is_root_of(module, array->elements[i], root)) {
            return true;
        }
    }

    return false;
}

static GIR_BOOL
gir_opt_touches(const GirModule *module, GirValueId root, const GirIR *ir) {
    if (ir->kind == GIR_IR_BARRIER) {
        return gir_opt_is_root_of(module, ir->barrier.resource, root);
    }

    u32 cursor = 0;
    GirResourceEffect effect;
    while (gir_ir_next_resource_effect(ir, &cursor, &effect)) {
        if (gir_opt_is_root_of(module, effect.resource, root)) {
            return true;
        }
    }

    return false;
}

static GIR_BOOL
gir_opt_is_barrier(const GirModule *module, GirValueId id) {
    return module->instructions.data[id].kind == GIR_IR_BARRIER;
}

void
gir_program_schedule_barriers(GirProgram *program, const GirModule *module) {
    Arena *scratch = ARENA_ALLOC();
    GirValueId *result = push_array_no_zero(scratch, GirValueId, program->instructions_len);
    usize len = 0;
    for (usize n = 0; n < program->instructions_len; n++) {
        const GirValueId id = program->instructions[n];
        const GirIR *ir = &module->instructions.data[id];
        if (ir->kind != GIR_IR_BARRIER) {
            // a command no pending barrier is for goes ahead of them, so the barriers it lets
            // through can join the ones the next command needs
            usize run = 0;
            while (run < len && gir_opt_is_barrier(module, result[len - 1 - run])) {
                run++;
            }

            const usize start = len - run;
            GIR_BOOL is_free = run > 0 && !gir_opt_is_fixed(ir);
            for (usize i = start; is_free && i < len; i++) {
                const GirIR *barrier = &module->instructions.data[result[i]];
                is_free = !gir_opt_touches(module, barrier->barrier.resource, ir);
            }

            gir_opt_insert(result, &len, is_free ? start : len, id);

            continue;
        }

        if (gir_opt_is_ownership_transfer(ir)) {
            result[len++] = id;

            continue;
        }

        // a barrier moves only to join an earlier run, moving alone batches nothing
        usize after = 0;
        for (usize i = len; i > 0; i--) {
            const GirValueId held_id = result[i - 1];
            const GirIR *held = &module->instructions.data[held_id];
            const GIR_BOOL is_held_back = held_id == ir->barrier.resource ||
                                          gir_opt_is_fixed(held) ||
                                          gir_opt_touches(module, ir->barrier.resource, held);
            if (is_held_back) {
                after = i;
                break;
            }
        }

        // a run is recorded into one queue's command buffer, so a barrier joins only a run of its
        // own queue
        usize at = len;
        for (usize i = after; i < len; i++) {
            if (!gir_opt_is_barrier(module, result[i])) {
                continue;
            }

            usize end = i;
            GIR_BOOL is_joinable = true;
            while (end < len && gir_opt_is_barrier(module, result[end])) {
                const GirIR *held = &module->instructions.data[result[end]];
                is_joinable &= held->barrier.domain == ir->barrier.domain &&
                               !gir_opt_is_ownership_transfer(held);
                end++;
            }

            if (is_joinable) {
                at = end;
                break;
            }

            i = end;
        }

        gir_opt_insert(result, &len, at, id);
    }

    gir_opt_store(program, result, len);
    arena_release(scratch);
}

static GIR_BOOL
gir_opt_is_foldable(const GirModule *module, const GirIR *ir) {
    return ir->kind == GIR_IR_BARRIER && !gir_barrier_is_memory(&ir->barrier) &&
           ir->barrier.src_owner == GIR_DOMAIN_NONE && ir->barrier.dst_owner == GIR_DOMAIN_NONE &&
           !ir->barrier.is_discard && gir_module_is_buffer(module, ir->barrier.resource);
}

typedef struct GirOptFold GirOptFold;
struct GirOptFold {
    usize first;
    usize len;
    GirAccess src;
    GirAccess dst;
    GirDomainFlag domain;
};

static void
gir_opt_close_fold(GirModule *module, const GirValueId *ids, GirOptFold *fold) {
    if (fold->len > 1) {
        GirBarrier *barrier = &module->instructions.data[ids[fold->first]].barrier;
        barrier->resource = GIR_INVALID_VALUE;
        barrier->range = gir_subresource_whole();
        barrier->src_access = fold->src;
        barrier->dst_access = fold->dst;
    }

    fold->len = 0;
}

void
gir_program_fold_barriers(GirProgram *program, GirModule *module) {
    Arena *scratch = ARENA_ALLOC();
    GirValueId *kept = push_array_no_zero(scratch, GirValueId, program->instructions_len);
    u8 *is_dropped = push_array(scratch, u8, program->instructions_len);
    GirOptFold fold = {0};
    GIR_BOOL is_folded = false;
    for (usize i = 0; i < program->instructions_len; i++) {
        const GirIR *ir = &module->instructions.data[program->instructions[i]];
        if (!gir_opt_is_foldable(module, ir)) {
            const GIR_BOOL is_transparent =
                ir->kind == GIR_IR_BARRIER ||
                (gir_ir_side_effects(ir) & GIR_SIDE_EFFECT_OBSERVABLE) == 0;
            if (!is_transparent) {
                gir_opt_close_fold(module, program->instructions, &fold);
            }

            continue;
        }

        if (fold.len != 0 && fold.domain != ir->barrier.domain) {
            gir_opt_close_fold(module, program->instructions, &fold);
        }

        if (fold.len == 0) {
            fold = (GirOptFold){
                .first = i,
                .len = 1,
                .src = ir->barrier.src_access,
                .dst = ir->barrier.dst_access,
                .domain = ir->barrier.domain,
            };

            continue;
        }

        fold.len++;
        fold.src |= ir->barrier.src_access;
        fold.dst |= ir->barrier.dst_access;
        is_dropped[i] = 1;
        is_folded = true;
    }

    gir_opt_close_fold(module, program->instructions, &fold);
    if (is_folded) {
        usize kept_len = 0;
        for (usize i = 0; i < program->instructions_len; i++) {
            if (!is_dropped[i]) {
                kept[kept_len++] = program->instructions[i];
            }
        }

        gir_opt_store(program, kept, kept_len);
    }

    arena_release(scratch);
}

static GIR_BOOL
gir_opt_merge_ranges(GirSubresource *first, GirSubresource second) {
    const GIR_BOOL is_same_layers =
        first->base_layer == second.base_layer && first->layer_count == second.layer_count;
    const GIR_BOOL is_same_levels =
        first->base_level == second.base_level && first->level_count == second.level_count;
    if (is_same_layers && (gir_subresource_level_end(*first) == second.base_level ||
                           gir_subresource_level_end(second) == first->base_level)) {
        const u64 end =
            GIR_MAX(gir_subresource_level_end(*first), gir_subresource_level_end(second));
        first->base_level = GIR_MIN(first->base_level, second.base_level);
        first->level_count = end == GIR_REMAINING ? GIR_REMAINING : (u32)(end - first->base_level);

        return true;
    }

    if (is_same_levels && (gir_subresource_layer_end(*first) == second.base_layer ||
                           gir_subresource_layer_end(second) == first->base_layer)) {
        const u64 end =
            GIR_MAX(gir_subresource_layer_end(*first), gir_subresource_layer_end(second));
        first->base_layer = GIR_MIN(first->base_layer, second.base_layer);
        first->layer_count = end == GIR_REMAINING ? GIR_REMAINING : (u32)(end - first->base_layer);

        return true;
    }

    return false;
}

static GIR_BOOL
gir_opt_is_same_transition(const GirBarrier *a, const GirBarrier *b) {
    return a->resource == b->resource && a->src_access == b->src_access &&
           a->dst_access == b->dst_access && a->is_discard == b->is_discard &&
           a->domain == b->domain && a->src_owner == b->src_owner && a->dst_owner == b->dst_owner;
}

void
gir_program_normalize_barriers(GirProgram *program, GirModule *module) {
    GirIR *data = module->instructions.data;
    Arena *scratch = ARENA_ALLOC();
    GirValueId *result = push_array_no_zero(scratch, GirValueId, program->instructions_len);
    usize len = 0;
    for (usize start = 0; start < program->instructions_len;) {
        if (!gir_opt_is_barrier(module, program->instructions[start])) {
            result[len++] = program->instructions[start++];

            continue;
        }

        usize end = start;
        while (end < program->instructions_len &&
               gir_opt_is_barrier(module, program->instructions[end])) {
            end++;
        }

        // memory dependencies go first so independent resource barriers stay consecutive
        const usize run_begin = len;
        for (usize i = start; i < end; i++) {
            const GirBarrier *barrier = &data[program->instructions[i]].barrier;
            if (!gir_barrier_is_memory(barrier)) {
                continue;
            }

            GIR_BOOL is_duplicate = false;
            for (usize j = run_begin; j < len; j++) {
                is_duplicate |= gir_opt_is_same_transition(&data[result[j]].barrier, barrier);
            }

            if (!is_duplicate) {
                result[len++] = program->instructions[i];
            }
        }

        usize independent = len;
        for (usize i = start; i < end; i++) {
            const GirValueId id = program->instructions[i];
            const GirBarrier *barrier = &data[id].barrier;
            if (gir_barrier_is_memory(barrier)) {
                continue;
            }

            GIR_BOOL is_covered = false;
            GIR_BOOL is_overlapping = false;
            for (usize j = independent; j < len; j++) {
                const GirBarrier *held = &data[result[j]].barrier;
                is_covered |= gir_opt_is_same_transition(held, barrier) &&
                              gir_subresource_contains(held->range, barrier->range);
                is_overlapping |= held->resource == barrier->resource &&
                                  gir_subresource_overlaps(held->range, barrier->range);
            }

            if (is_covered) {
                continue;
            }

            if (is_overlapping) {
                independent = len;
            }

            result[len++] = id;

            // neighbouring ranges may become mergeable after another barrier joins the run
            for (usize first = independent; first < len; first++) {
                for (usize second = first + 1; second < len;) {
                    GirBarrier *held = &data[result[first]].barrier;
                    const GirBarrier *other = &data[result[second]].barrier;
                    GirBarrier probe = *held;
                    probe.range = other->range;
                    if (gir_opt_is_same_transition(&probe, other) &&
                        gir_opt_merge_ranges(&held->range, other->range)) {
                        gir_opt_erase(result, &len, second, 1);
                        second = first + 1;
                    } else {
                        second++;
                    }
                }
            }
        }

        start = end;
    }

    gir_opt_store(program, result, len);
    arena_release(scratch);
}
