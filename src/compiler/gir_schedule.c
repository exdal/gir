#include "compiler/gir_program.h"
#include "ir/gir_access.h"
#include "ir/gir_module.h"

#include <stdio.h>
#include <string.h>

enum GirScheduleKind {
    GIR_SCHEDULE_VALUE,
    GIR_SCHEDULE_COMPUTE,
    GIR_SCHEDULE_GRAPHICS,
    GIR_SCHEDULE_TRANSFER,
};
typedef enum GirScheduleKind GirScheduleKind;

enum GirScheduleRoot {
    GIR_SCHEDULE_ROOT_UNKNOWN,
    GIR_SCHEDULE_ROOT_IMAGE,
    GIR_SCHEDULE_ROOT_BUFFER,
};
typedef enum GirScheduleRoot GirScheduleRoot;

typedef struct GirScheduleAccess GirScheduleAccess;
struct GirScheduleAccess {
    GirValueId root;
    GirSubresource range;
    GirAccess access;
    GIR_BOOL is_exclusive;
};

typedef struct GirScheduleUse GirScheduleUse;
struct GirScheduleUse {
    u32 unit;
    GirSubresource range;
    GIR_BOOL is_exclusive;
};

typedef GIR_ARRAY(u32) GirIndexArray;
typedef GIR_ARRAY(GirScheduleAccess) GirScheduleAccessArray;
typedef GIR_ARRAY(GirScheduleUse) GirScheduleUseArray;
typedef GIR_ARRAY(GirScheduleUseArray) GirScheduleUseTable;

typedef struct GirScheduleUnit GirScheduleUnit;
struct GirScheduleUnit {
    usize first;
    usize last;
    GirScheduleKind kind;
    GirDomainFlag domain;
    GIR_BOOL is_host;
    GIR_BOOL is_fence;
    u32 batch;
    GirScheduleAccessArray accesses;
    GirIndexArray order;
};

typedef GIR_ARRAY(GirScheduleUnit) GirScheduleUnitArray;

// the batches an image is used in, as scheduled
typedef struct GirScheduleSpan GirScheduleSpan;
struct GirScheduleSpan {
    GirValueId root;
    u32 first_batch;
    u32 last_batch;
    GirDomainFlag domains;
    // used where no batch orders it, or kept past the frame
    GIR_BOOL is_pinned;
};

typedef GIR_ARRAY(GirScheduleSpan) GirScheduleSpanArray;

// an image of a shape that transients take over one after another
typedef struct GirScheduleSlot GirScheduleSlot;
struct GirScheduleSlot {
    GirValueId tenant;
    u32 last_batch;
    GirDomainFlag domain;
};

typedef GIR_ARRAY(GirScheduleSlot) GirScheduleSlotArray;

typedef struct GirSchedule GirSchedule;
struct GirSchedule {
    Arena *arena;
    const GirProgram *program;
    GirModule *module;
    GirMap *batches;
    GirValueArray result;
    GirValueArray elements;
    u32 next_batch;
    // in order of first use, indexed by span_of
    GirScheduleSpanArray spans;
    GirMap span_of;
    // a run kept its recorded order, so its uses have no batches
    GIR_BOOL is_unbatched;
};

static GirScheduleRoot
gir_schedule_root_kind(const GirModule *module, GirValueId root) {
    if (root == GIR_INVALID_VALUE || root >= module->instructions.len) {
        return GIR_SCHEDULE_ROOT_UNKNOWN;
    }

    switch (gir_module_get(module, root)->kind) {
    case GIR_IR_CONSTRUCT_BUFFER: return GIR_SCHEDULE_ROOT_BUFFER;
    case GIR_IR_CONSTRUCT_IMAGE:
    case GIR_IR_SWAPCHAIN_IMAGE: return GIR_SCHEDULE_ROOT_IMAGE;
    default:;
    }

    return GIR_SCHEDULE_ROOT_UNKNOWN;
}

// as the layout has it, an array of what a frame writes is no global and stays in its run
static GIR_BOOL
gir_schedule_is_global(const GirModule *module, const GirIR *ir) {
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
            if (!gir_schedule_is_global(module, gir_module_get(module, operand))) {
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
gir_schedule_is_pinned(const GirModule *module, const GirIR *ir) {
    return gir_schedule_is_global(module, ir) ||
           (gir_ir_side_effects(ir) & GIR_SIDE_EFFECT_CONTROL) != 0;
}

static GIR_BOOL
gir_schedule_is_command(const GirIR *ir) {
    return (gir_ir_side_effects(ir) & (GIR_SIDE_EFFECT_COMMAND | GIR_SIDE_EFFECT_EXTERNAL)) != 0;
}

static GIR_BOOL
gir_schedule_has_index(const GirIndexArray *indices, u32 index) {
    for (u32 i = 0; i < indices->len; i++) {
        if (indices->data[i] == index) {
            return true;
        }
    }

    return false;
}

static void
gir_schedule_set_batch(GirSchedule *schedule, GirValueId id, u32 index, GirDomainFlag domain) {
    const GirBatch batch = {.index = index, .domain = domain};
    gir_map_set(schedule->arena, schedule->batches, id, gir_batch_pack(batch));
}

static GIR_BOOL
gir_schedule_is_member(const GirMap *position, const GirIR *ir, usize begin, usize end) {
    u32 cursor = 0;
    GirValueId operand;
    while (gir_ir_next_operand(ir, &cursor, &operand)) {
        const u64 *found = gir_map_get(position, operand);
        if (found && *found >= begin && *found < end) {
            return true;
        }
    }

    return false;
}

// every instruction between a begin and its end belongs to the pass, so a unit can move it as one
static GIR_BOOL
gir_schedule_build_units(
    GirSchedule *schedule, const GirValueId *run, usize run_len, const GirMap *position,
    GirScheduleUnitArray *units
) {
    const GirModule *module = schedule->module;
    for (usize index = 0; index < run_len; index++) {
        const GirIR *ir = gir_module_get(module, run[index]);
        if (gir_ir_closes_region(ir)) {
            return false;
        }

        GirScheduleUnit unit = {
            .first = index,
            .last = index,
            .kind = GIR_SCHEDULE_VALUE,
            .domain = GIR_DOMAIN_GRAPHICS,
        };
        if (gir_ir_opens_region(ir)) {
            GIR_BOOL is_closed = false;
            for (usize next = index + 1; next < run_len && !is_closed; next++) {
                const GirIR *member = gir_module_get(module, run[next]);
                if (gir_ir_opens_region(member) ||
                    !gir_schedule_is_member(position, member, index, next)) {
                    return false;
                }

                unit.last = next;
                is_closed = gir_ir_closes_region(member);
            }

            if (!is_closed) {
                return false;
            }

            unit.kind =
                ir->kind == GIR_IR_BEGIN_COMPUTE ? GIR_SCHEDULE_COMPUTE : GIR_SCHEDULE_GRAPHICS;
            unit.domain = gir_ir_domain(ir);
        } else if (gir_schedule_is_command(ir)) {
            unit.kind = GIR_SCHEDULE_TRANSFER;
            unit.domain = gir_ir_domain(ir);
        }

        for (usize at = unit.first; at <= unit.last; at++) {
            const GirSideEffect effects = gir_ir_side_effects(gir_module_get(module, run[at]));
            unit.is_host |= (effects & (GIR_SIDE_EFFECT_HOST | GIR_SIDE_EFFECT_EXTERNAL)) != 0;
        }

        index = unit.last;
        gir_array_push(schedule->arena, units, unit);
    }

    return true;
}

static void
gir_schedule_skip_run(GirSchedule *schedule, const GirValueId *run, usize run_len) {
    schedule->is_unbatched = true;
    for (usize i = 0; i < run_len; i++) {
        const GirIR *ir = gir_module_get(schedule->module, run[i]);
        if (gir_schedule_is_command(ir)) {
            gir_schedule_set_batch(schedule, run[i], schedule->next_batch++, gir_ir_domain(ir));
        }

        gir_array_push(schedule->arena, &schedule->result, run[i]);
    }
}

static void
gir_schedule_add_access(
    GirScheduleUnit *unit, Arena *arena, GirValueId root, GirSubresource range, GirAccess access,
    GIR_BOOL is_export
) {
    GirScheduleAccess *held = GIR_NULLPTR;
    for (u32 i = 0; i < unit->accesses.len && !held; i++) {
        GirScheduleAccess *other = &unit->accesses.data[i];
        if (other->root == root && gir_subresource_equal(other->range, range)) {
            held = other;
        }
    }

    if (!held) {
        gir_array_push(arena, &unit->accesses, ((GirScheduleAccess){.root = root, .range = range}));
        held = &unit->accesses.data[unit->accesses.len - 1];
    }

    held->access |= access;
    held->is_exclusive |= is_export;
}

static void
gir_schedule_collect(
    GirSchedule *schedule, const GirValueId *run, const GirMap *unit_of, u32 unit_index,
    GirScheduleUnit *unit
) {
    const GirModule *module = schedule->module;
    for (usize at = unit->first; at <= unit->last; at++) {
        const GirValueId id = run[at];
        const GirIR *ir = gir_module_get(module, id);

        u32 cursor = 0;
        GirValueId operand;
        while (gir_ir_next_operand(ir, &cursor, &operand)) {
            const u64 *found = gir_map_get(unit_of, operand);
            if (found && *found != unit_index &&
                !gir_schedule_has_index(&unit->order, (u32)*found)) {
                gir_array_push(schedule->arena, &unit->order, (u32)*found);
            }
        }

        cursor = 0;
        GirResourceEffect effect;
        while (gir_ir_next_resource_effect(ir, &cursor, &effect)) {
            GirAccess access = effect.access;
            if (ir->kind == GIR_IR_WRITE_DESCRIPTOR) {
                if (!gir_program_write_access(schedule->program, id, &access)) {
                    continue;
                }
            } else if (effect.access_operand != GIR_INVALID_VALUE) {
                access = gir_module_resolve_access(module, effect.access_operand);
            }

            if (access == GIR_ACCESS_NONE || access == GIR_ACCESS_EMPTY) {
                continue;
            }

            const GIR_BOOL is_export = ir->kind == GIR_IR_EXPORT;
            schedule->elements.len = 0;
            gir_module_resource_elements(schedule->module, effect.resource, &schedule->elements);
            for (u32 i = 0; i < schedule->elements.len; i++) {
                const GirValueId element = schedule->elements.data[i];
                const GirValueId root = gir_module_resource_root(module, element);
                const GirScheduleRoot kind = gir_schedule_root_kind(module, root);
                if (kind == GIR_SCHEDULE_ROOT_UNKNOWN) {
                    unit->is_fence = true;
                    continue;
                }

                const GirSubresource range = kind == GIR_SCHEDULE_ROOT_BUFFER
                                                 ? gir_subresource_whole()
                                                 : gir_module_resource_range(module, element);
                gir_schedule_add_access(unit, schedule->arena, root, range, access, is_export);
            }
        }
    }
}

static u32
gir_schedule_pick(
    const GirScheduleUnit *units, const GirIndexArray *ready, GirScheduleKind last_kind,
    GirDomainFlag last_domain
) {
    for (u32 i = 0; i < ready->len; i++) {
        if (units[ready->data[i]].kind == GIR_SCHEDULE_VALUE) {
            return i;
        }
    }

    for (u32 i = 0; i < ready->len; i++) {
        const GirScheduleUnit *unit = &units[ready->data[i]];
        if (unit->kind == last_kind && unit->domain == last_domain) {
            return i;
        }
    }

    // a queue's units stay together so each queue's batch opens with one run of barriers
    for (u32 i = 0; i < ready->len; i++) {
        if (units[ready->data[i]].domain == last_domain) {
            return i;
        }
    }

    // async work is recorded first so its submission splits off before graphics waits on it
    for (u32 i = 0; i < ready->len; i++) {
        if (units[ready->data[i]].domain != GIR_DOMAIN_GRAPHICS) {
            return i;
        }
    }

    return 0;
}

static void
gir_schedule_insert_ready(Arena *arena, GirIndexArray *ready, u32 unit_index) {
    u32 at = 0;
    while (at < ready->len && ready->data[at] <= unit_index) {
        at++;
    }

    gir_array_push(arena, ready, unit_index);
    memmove(
        &ready->data[at + 1],
        &ready->data[at],
        (usize)(ready->len - 1 - at) * sizeof(*ready->data)
    );
    ready->data[at] = unit_index;
}

static u32
gir_schedule_assign_batches(
    GirSchedule *schedule, GirScheduleUnit *units, u32 units_len, const GirMap *unit_of
) {
    Arena *arena = schedule->arena;
    GirMap use_index = {0};
    GirScheduleUseTable use_lists = {0};
    GIR_BOOL has_last_host = false;
    u32 last_host = 0;
    GIR_BOOL has_last_fence = false;
    u32 last_fence = 0;
    GIR_BOOL has_max_command_batch = false;
    u32 max_command_batch = 0;
    u32 max_batch = 0;
    for (u32 unit_index = 0; unit_index < units_len; unit_index++) {
        GirScheduleUnit *unit = &units[unit_index];
        if (unit->is_host) {
            if (has_last_host && !gir_schedule_has_index(&unit->order, last_host)) {
                gir_array_push(arena, &unit->order, last_host);
            }

            has_last_host = true;
            last_host = unit_index;
        }

        u32 batch = 0;
        for (u32 i = 0; i < unit->order.len; i++) {
            batch = GIR_MAX(batch, units[unit->order.data[i]].batch);
        }

        for (u32 i = 0; i < unit->accesses.len; i++) {
            GirScheduleAccess *held = &unit->accesses.data[i];
            held->is_exclusive |= gir_access_writes(held->access);
        }

        if (unit->kind != GIR_SCHEDULE_VALUE) {
            for (u32 i = 0; i < unit->accesses.len; i++) {
                const GirScheduleAccess *held = &unit->accesses.data[i];

                // a root defined in this run (an acquired image) must exist before its waiting batch
                const u64 *defined = gir_map_get(unit_of, held->root);
                if (defined && *defined != unit_index) {
                    batch = GIR_MAX(batch, units[*defined].batch + 1);
                }

                const GIR_BOOL is_image =
                    gir_schedule_root_kind(schedule->module, held->root) == GIR_SCHEDULE_ROOT_IMAGE;
                const u64 *list_index = gir_map_get(&use_index, held->root);
                if (!list_index) {
                    continue;
                }

                const GirScheduleUseArray *earlier_uses = &use_lists.data[*list_index];
                for (u32 j = 0; j < earlier_uses->len; j++) {
                    const GirScheduleUse *earlier = &earlier_uses->data[j];
                    if (is_image && !gir_subresource_overlaps(earlier->range, held->range)) {
                        continue;
                    }

                    if (held->is_exclusive || earlier->is_exclusive) {
                        batch = GIR_MAX(batch, units[earlier->unit].batch + 1);
                    }
                }
            }

            if (unit->is_fence && has_max_command_batch) {
                batch = GIR_MAX(batch, max_command_batch + 1);
            }

            if (has_last_fence) {
                batch = GIR_MAX(batch, units[last_fence].batch + 1);
            }

            for (u32 i = 0; i < unit->accesses.len; i++) {
                const GirScheduleAccess *held = &unit->accesses.data[i];
                const u64 *list_index = gir_map_get(&use_index, held->root);
                if (!list_index) {
                    gir_map_set(arena, &use_index, held->root, use_lists.len);
                    gir_array_push(arena, &use_lists, ((GirScheduleUseArray){0}));
                    list_index = gir_map_get(&use_index, held->root);
                }

                const GirScheduleUse use = {
                    .unit = unit_index,
                    .range = held->range,
                    .is_exclusive = held->is_exclusive,
                };
                gir_array_push(arena, &use_lists.data[*list_index], use);
            }

            if (unit->is_fence) {
                has_last_fence = true;
                last_fence = unit_index;
            }

            max_command_batch = GIR_MAX(max_command_batch, batch);
            has_max_command_batch = true;
        }

        unit->batch = batch;
        max_batch = GIR_MAX(max_batch, batch);
    }

    return max_batch;
}

static GirScheduleSpan *
gir_schedule_span(GirSchedule *schedule, GirValueId root) {
    const u64 *found = gir_map_get(&schedule->span_of, root);
    if (found) {
        return &schedule->spans.data[*found];
    }

    gir_map_set(schedule->arena, &schedule->span_of, root, schedule->spans.len);
    gir_array_push(schedule->arena, &schedule->spans, ((GirScheduleSpan){.root = root}));

    return &schedule->spans.data[schedule->spans.len - 1];
}

static void
gir_schedule_note_uses(GirSchedule *schedule, const GirScheduleUnit *unit, u32 batch) {
    for (u32 i = 0; i < unit->accesses.len; i++) {
        const GirValueId root = unit->accesses.data[i].root;
        if (gir_schedule_root_kind(schedule->module, root) != GIR_SCHEDULE_ROOT_IMAGE) {
            continue;
        }

        GirScheduleSpan *span = gir_schedule_span(schedule, root);
        if (span->domains == GIR_DOMAIN_NONE) {
            span->first_batch = batch;
        }

        span->last_batch = batch;
        span->domains |= unit->domain;
        // a value has no batch of its own, and sync places its barriers wherever it lands
        span->is_pinned |= unit->kind == GIR_SCHEDULE_VALUE;
    }
}

static void
gir_schedule_pin(GirSchedule *schedule, GirValueId resource) {
    schedule->elements.len = 0;
    gir_module_resource_elements(schedule->module, resource, &schedule->elements);
    for (u32 i = 0; i < schedule->elements.len; i++) {
        const GirValueId root =
            gir_module_resource_root(schedule->module, schedule->elements.data[i]);
        const u64 *found = gir_map_get(&schedule->span_of, root);
        if (found) {
            schedule->spans.data[*found].is_pinned = true;
        }
    }
}

// whether b can take over a's image: the same image as far as the program's shape tells
static GIR_BOOL
gir_schedule_is_same_shape(const GirConstructImage *a, const GirConstructImage *b) {
    GIR_BOOL is_same = a->view_type == b->view_type && a->image_type == b->image_type &&
                       a->flags == b->flags && a->format == b->format && a->samples == b->samples &&
                       a->base_level == b->base_level && a->level_count == b->level_count &&
                       a->base_layer == b->base_layer && a->layer_count == b->layer_count &&
                       a->usage == b->usage && a->view_formats_len == b->view_formats_len;
    for (u32 i = 0; is_same && i < a->view_formats_len; i++) {
        is_same = a->view_formats[i] == b->view_formats[i];
    }

    return is_same;
}

static const GirConstructImage *
gir_schedule_transient(const GirModule *module, const GirScheduleSpan *span) {
    const GirIR *ir = gir_module_get(module, span->root);
    if (ir->kind != GIR_IR_CONSTRUCT_IMAGE) {
        return GIR_NULLPTR;
    }

    const GirConstructImage *image = &ir->construct_image;
    const GIR_BOOL is_single = (span->domains & (span->domains - 1)) == 0;
    const GIR_BOOL is_shareable =
        !image->is_imported && !image->is_concurrent && !span->is_pinned && is_single &&
        gir_module_resolve_access(module, image->initial_access) == GIR_ACCESS_NONE;

    return is_shareable ? image : GIR_NULLPTR;
}

// a transient takes over a same shaped one's image once that one's uses ended in an earlier batch
// on the same queue, as a batch's barriers open it and so follow everything before it
static void
gir_schedule_share_images(GirSchedule *schedule, GirProgram *program) {
    if (schedule->is_unbatched) {
        return;
    }

    const GirModule *module = schedule->module;
    for (usize i = 0; i < program->instructions_len; i++) {
        const GirIR *ir = gir_module_get(module, program->instructions[i]);
        if (ir->kind == GIR_IR_EXPORT) {
            gir_schedule_pin(schedule, ir->export.resource);
        }
    }

    for (u32 i = 0; i < module->kept.len; i++) {
        gir_schedule_pin(schedule, module->kept.data[i]);
    }

    GirScheduleSlotArray slots = {0};
    for (u32 i = 0; i < schedule->spans.len; i++) {
        const GirScheduleSpan *span = &schedule->spans.data[i];
        const GirConstructImage *image = gir_schedule_transient(module, span);
        if (!image) {
            continue;
        }

        GirScheduleSlot *slot = GIR_NULLPTR;
        for (u32 j = 0; j < slots.len && !slot; j++) {
            GirScheduleSlot *held = &slots.data[j];
            const GirConstructImage *tenant =
                &gir_module_get(module, held->tenant)->construct_image;
            if (held->domain == span->domains && held->last_batch < span->first_batch &&
                gir_schedule_is_same_shape(tenant, image)) {
                slot = held;
            }
        }

        if (!slot) {
            gir_array_push(schedule->arena, &slots, ((GirScheduleSlot){.domain = span->domains}));
            slot = &slots.data[slots.len - 1];
        } else {
            gir_map_set(program->arena, &program->shared_images, span->root, slot->tenant);
        }

        slot->tenant = span->root;
        slot->last_batch = span->last_batch;
    }
}

static void
gir_schedule_run(GirSchedule *schedule, const GirValueId *run, usize run_len) {
    if (run_len == 0) {
        return;
    }

    Arena *arena = schedule->arena;
    GirMap position = {0};
    for (usize i = 0; i < run_len; i++) {
        gir_map_set(arena, &position, run[i], i);
    }

    GirScheduleUnitArray units_array = {0};
    if (!gir_schedule_build_units(schedule, run, run_len, &position, &units_array)) {
        fprintf(stderr, "gir: a pass is not contiguous in its block, keeping the order recorded\n");
        gir_schedule_skip_run(schedule, run, run_len);

        return;
    }

    GirScheduleUnit *units = units_array.data;
    const u32 units_len = units_array.len;
    GirMap unit_of = {0};
    for (u32 unit_index = 0; unit_index < units_len; unit_index++) {
        for (usize at = units[unit_index].first; at <= units[unit_index].last; at++) {
            gir_map_set(arena, &unit_of, run[at], unit_index);
        }
    }

    for (u32 unit_index = 0; unit_index < units_len; unit_index++) {
        gir_schedule_collect(schedule, run, &unit_of, unit_index, &units[unit_index]);
    }

    const u32 max_batch = gir_schedule_assign_batches(schedule, units, units_len, &unit_of);

    GirIndexArray *batch_units = push_array(arena, GirIndexArray, (usize)max_batch + 1);
    for (u32 unit_index = 0; unit_index < units_len; unit_index++) {
        gir_array_push(arena, &batch_units[units[unit_index].batch], unit_index);
    }

    GirIndexArray *dependents = push_array(arena, GirIndexArray, units_len);
    u32 *waiting = push_array(arena, u32, units_len);
    for (u32 unit_index = 0; unit_index < units_len; unit_index++) {
        const GirIndexArray *order = &units[unit_index].order;
        for (u32 i = 0; i < order->len; i++) {
            const u32 dependency = order->data[i];
            if (units[dependency].batch == units[unit_index].batch) {
                gir_array_push(arena, &dependents[dependency], unit_index);
                waiting[unit_index] += 1;
            }
        }
    }

    GirIndexArray ready = {0};
    // carried across batches so a batch opens with the kind and queue the previous one ended on
    GirScheduleKind last_kind = GIR_SCHEDULE_VALUE;
    GirDomainFlag last_domain = GIR_DOMAIN_GRAPHICS;
    for (u32 batch = 0; batch <= max_batch; batch++) {
        ready.len = 0;
        for (u32 i = 0; i < batch_units[batch].len; i++) {
            const u32 unit_index = batch_units[batch].data[i];
            if (waiting[unit_index] == 0) {
                gir_array_push(arena, &ready, unit_index);
            }
        }

        // ready stays sorted by body order, so the first match is the earliest one
        while (ready.len != 0) {
            const u32 pick = gir_schedule_pick(units, &ready, last_kind, last_domain);
            const u32 unit_index = ready.data[pick];
            memmove(
                &ready.data[pick],
                &ready.data[pick + 1],
                (usize)(ready.len - 1 - pick) * sizeof(*ready.data)
            );
            ready.len--;

            const GirScheduleUnit *unit = &units[unit_index];
            if (unit->kind != GIR_SCHEDULE_VALUE) {
                last_kind = unit->kind;
                last_domain = unit->domain;
                gir_schedule_set_batch(
                    schedule,
                    run[unit->first],
                    schedule->next_batch + batch,
                    unit->domain
                );
            }

            for (usize at = unit->first; at <= unit->last; at++) {
                gir_array_push(arena, &schedule->result, run[at]);
            }

            gir_schedule_note_uses(schedule, unit, schedule->next_batch + batch);

            for (u32 i = 0; i < dependents[unit_index].len; i++) {
                const u32 dependent = dependents[unit_index].data[i];
                waiting[dependent] -= 1;
                if (waiting[dependent] == 0) {
                    gir_schedule_insert_ready(arena, &ready, dependent);
                }
            }
        }
    }

    schedule->next_batch += max_batch + 1;
}

GIR_BOOL
gir_program_schedule(GirProgram *program, GirModule *module, Arena *arena, GirMap *batches) {
    for (usize i = 0; i < program->instructions_len; i++) {
        if (program->instructions[i] >= module->instructions.len) {
            return false;
        }
    }

    GirSchedule schedule = {
        .arena = arena,
        .program = program,
        .module = module,
        .batches = batches,
    };
    if (program->instructions_len == 0) {
        return true;
    }

    gir_array_reserve(arena, &schedule.result, (u32)program->instructions_len);

    const GirValueId *instructions = program->instructions;
    usize run_begin = 0;
    for (usize i = 0; i < program->instructions_len; i++) {
        if (!gir_schedule_is_pinned(module, gir_module_get(module, instructions[i]))) {
            continue;
        }

        gir_schedule_run(&schedule, &instructions[run_begin], i - run_begin);
        gir_array_push(arena, &schedule.result, instructions[i]);
        run_begin = i + 1;
    }

    gir_schedule_run(&schedule, &instructions[run_begin], program->instructions_len - run_begin);
    gir_schedule_share_images(&schedule, program);

    if (schedule.result.len != 0) {
        program->instructions = gir_array_clone(
            program->arena,
            schedule.result.data,
            schedule.result.len,
            sizeof(GirValueId)
        );
        program->instructions_len = schedule.result.len;
    }

    return true;
}
