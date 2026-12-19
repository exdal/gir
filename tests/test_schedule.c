#include "compiler/gir_program.h"
#include "ir/gir_access.h"
#include "ir/gir_module.h"
#include "ir/gir_ssa.h"

#include "test.h"
#include <string.h>

#define MAX_IDS  256
#define NO_BATCH (~(u32)0)

typedef struct Scheduled Scheduled;
struct Scheduled {
    Arena *arena;
    GirProgram program;
    GirMap batches;
    GIR_BOOL is_ok;
};

// an array or construct is global only when what it holds is
static GIR_BOOL
is_global(const GirModule *module, GirValueId id) {
    const GirIR *ir = gir_module_get(module, id);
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
            if (!is_global(module, operand)) {
                return false;
            }
        }

        return true;
    }
    default:;
    }

    return false;
}

// globals first, then everything else as recorded, like a compiled program
static usize
recorded_order(const GirModule *module, GirValueId *ids) {
    usize len = 0;
    for (u32 i = 0; i < module->instructions.len; i++) {
        if (is_global(module, i)) {
            ids[len++] = i;
        }
    }

    for (u32 i = 0; i < module->instructions.len; i++) {
        if (!is_global(module, i)) {
            ids[len++] = i;
        }
    }

    return len;
}

static Scheduled
schedule_ids(GirModule *module, const GirValueId *ids, usize ids_len) {
    Scheduled scheduled = {.arena = ARENA_ALLOC()};
    GirValueId *copied = push_array_no_zero(scheduled.arena, GirValueId, ids_len);
    memcpy(copied, ids, ids_len * sizeof(*ids));
    scheduled.program = (GirProgram){
        .arena = scheduled.arena,
        .instructions = copied,
        .instructions_len = ids_len,
    };
    scheduled.is_ok =
        gir_program_schedule(&scheduled.program, module, scheduled.arena, &scheduled.batches);
    CHECK(scheduled.is_ok);

    return scheduled;
}

static Scheduled
schedule(GirModule *module) {
    GirValueId ids[MAX_IDS];
    const usize ids_len = recorded_order(module, ids);

    return schedule_ids(module, ids, ids_len);
}

static void
release(Scheduled *scheduled) {
    arena_release(scheduled->arena);
}

static usize
position_of(const Scheduled *scheduled, GirValueId id) {
    for (usize i = 0; i < scheduled->program.instructions_len; i++) {
        if (scheduled->program.instructions[i] == id) {
            return i;
        }
    }

    return ~(usize)0;
}

static GIR_BOOL
is_before(const Scheduled *scheduled, GirValueId first, GirValueId second) {
    return position_of(scheduled, first) < position_of(scheduled, second);
}

static u32
batch_of(const Scheduled *scheduled, GirValueId id) {
    const u64 *found = gir_map_get(&scheduled->batches, id);

    return found ? gir_batch_unpack(*found).index : NO_BATCH;
}

static GirDomainFlag
domain_of(const Scheduled *scheduled, GirValueId id) {
    const u64 *found = gir_map_get(&scheduled->batches, id);

    return found ? gir_batch_unpack(*found).domain : GIR_DOMAIN_NONE;
}

static GirValueId
transient_buffer(GirModule *module) {
    return gir_ssa_transient_buffer(module, &(GirBufferInfo){.size = 256});
}

static GirValueId
transient_image(GirModule *module, u32 mip_levels) {
    const GirImageInfo info = {
        .extent = {64, 32, 1},
        .format = GIR_FORMAT_RGBA8_SRGB,
        .image_type = GIR_IMAGE_TYPE_2D,
        .mip_levels = mip_levels,
        .array_layers = 1,
        .samples = GIR_SAMPLES_1,
        .location = GIR_MEMORY_LOCATION_GPU_ONLY,
    };

    return gir_ssa_transient_image(module, &info);
}

static GirValueId
fill(GirModule *module, GirValueId buffer) {
    return gir_ssa_fill_buffer(module, buffer, 0, 0, GIR_WHOLE_SIZE);
}

static GirValueId
clear(GirModule *module, GirValueId image) {
    const GirClearValue black = {.color_f32 = {0.0f, 0.0f, 0.0f, 1.0f}};

    return gir_ssa_clear(module, image, &black);
}

// returns the id of the begin, `result` takes the value the pass gives back
static GirValueId
compute_pass(
    GirModule *module, GirValueId resource, GirAccess access, GirDomainFlag domain,
    GirValueId *result
) {
    const GirResourceAccess attachments[] = {{resource, access}};
    gir_ssa_begin_compute(module, attachments, 1);
    const GirValueId begin = module->pass.begin;
    gir_with_domain(module, domain);
    gir_bind_compute_pipeline(module, 0);
    gir_dispatch(module, 1, 1, 1);
    GirValueId results[1];
    gir_ssa_end_compute(module, results);
    if (result) {
        *result = results[0];
    }

    return begin;
}

static void
test_independent_passes_keep_order(void) {
    GirModule *module = gir_module_new();
    const GirValueId a = transient_buffer(module);
    const GirValueId b = transient_buffer(module);
    const GirValueId first =
        compute_pass(module, a, GIR_ACCESS_COMPUTE_WRITE, GIR_DOMAIN_GRAPHICS, GIR_NULLPTR);
    const GirValueId second =
        compute_pass(module, b, GIR_ACCESS_COMPUTE_WRITE, GIR_DOMAIN_GRAPHICS, GIR_NULLPTR);

    Scheduled scheduled = schedule(module);
    CHECK(is_before(&scheduled, first, second));
    CHECK(batch_of(&scheduled, first) == 0);
    CHECK(batch_of(&scheduled, second) == 0);
    CHECK(scheduled.program.instructions_len == module->instructions.len);
    release(&scheduled);

    gir_module_free(module);
}

static void
test_dependent_pass_is_placed_after_its_source(void) {
    GirModule *module = gir_module_new();
    const GirValueId a = transient_buffer(module);
    const GirValueId b = transient_buffer(module);
    GirValueId written;
    const GirValueId first =
        compute_pass(module, a, GIR_ACCESS_COMPUTE_WRITE, GIR_DOMAIN_GRAPHICS, &written);
    const GirValueId dependent =
        compute_pass(module, written, GIR_ACCESS_COMPUTE_READ, GIR_DOMAIN_GRAPHICS, GIR_NULLPTR);
    const GirValueId independent =
        compute_pass(module, b, GIR_ACCESS_COMPUTE_WRITE, GIR_DOMAIN_GRAPHICS, GIR_NULLPTR);

    Scheduled scheduled = schedule(module);
    CHECK(batch_of(&scheduled, first) == 0);
    CHECK(batch_of(&scheduled, independent) == 0);
    CHECK(batch_of(&scheduled, dependent) == 1);
    CHECK(is_before(&scheduled, first, independent));
    CHECK(is_before(&scheduled, independent, dependent));
    CHECK(is_before(&scheduled, first, dependent));
    release(&scheduled);

    gir_module_free(module);
}

static void
test_value_units_come_before_commands(void) {
    GirModule *module = gir_module_new();
    const GirValueId buffer = transient_buffer(module);
    const GirValueId image = transient_image(module, 1);
    const GirValueId filled = fill(module, buffer);
    const GirValueId view = gir_ssa_mip(module, image, 0);
    const GirValueId cleared = clear(module, view);

    Scheduled scheduled = schedule(module);
    CHECK(is_before(&scheduled, view, filled));
    CHECK(is_before(&scheduled, filled, cleared));
    CHECK(batch_of(&scheduled, view) == NO_BATCH);
    CHECK(batch_of(&scheduled, filled) == 0);
    CHECK(batch_of(&scheduled, cleared) == 0);
    release(&scheduled);

    gir_module_free(module);
}

static void
test_write_then_read_splits_batches(void) {
    GirModule *module = gir_module_new();
    const GirValueId buffer = transient_buffer(module);
    const GirValueId target = transient_buffer(module);
    const GirValueId filled = fill(module, buffer);
    const GirValueId copy = gir_ssa_copy_buffer(module, filled, target, GIR_NULLPTR);

    Scheduled scheduled = schedule(module);
    CHECK(batch_of(&scheduled, filled) == 0);
    CHECK(batch_of(&scheduled, copy) == 1);
    CHECK(is_before(&scheduled, filled, copy));
    release(&scheduled);

    gir_module_free(module);
}

static void
test_reads_of_one_image_share_a_batch(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = transient_image(module, 1);
    const GirValueId first_target = transient_buffer(module);
    const GirValueId second_target = transient_buffer(module);
    const GirValueId first = gir_ssa_copy_image_to_buffer(module, image, first_target);
    const GirValueId second = gir_ssa_copy_image_to_buffer(module, image, second_target);

    Scheduled scheduled = schedule(module);
    CHECK(batch_of(&scheduled, first) == 0);
    CHECK(batch_of(&scheduled, second) == 0);
    CHECK(is_before(&scheduled, first, second));
    release(&scheduled);

    gir_module_free(module);
}

static void
test_writes_to_separate_mips_share_a_batch(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = transient_image(module, 2);
    const GirValueId mip0 = gir_ssa_mip(module, image, 0);
    const GirValueId mip1 = gir_ssa_mip(module, image, 1);
    const GirValueId first = clear(module, mip0);
    const GirValueId second = clear(module, mip1);
    const GirValueId again = clear(module, mip0);

    Scheduled scheduled = schedule(module);
    CHECK(batch_of(&scheduled, first) == 0);
    CHECK(batch_of(&scheduled, second) == 0);
    CHECK(batch_of(&scheduled, again) == 1);
    release(&scheduled);

    gir_module_free(module);
}

static void
test_compute_domain_is_recorded_in_the_batch(void) {
    GirModule *module = gir_module_new();
    const GirValueId a = transient_buffer(module);
    const GirValueId b = transient_buffer(module);
    const GirValueId c = transient_buffer(module);
    const GirValueId graphics =
        compute_pass(module, a, GIR_ACCESS_COMPUTE_WRITE, GIR_DOMAIN_GRAPHICS, GIR_NULLPTR);
    const GirValueId async =
        compute_pass(module, b, GIR_ACCESS_COMPUTE_WRITE, GIR_DOMAIN_COMPUTE, GIR_NULLPTR);
    const GirValueId transfer =
        compute_pass(module, c, GIR_ACCESS_COMPUTE_WRITE, GIR_DOMAIN_TRANSFER, GIR_NULLPTR);

    Scheduled scheduled = schedule(module);
    CHECK(domain_of(&scheduled, graphics) == GIR_DOMAIN_GRAPHICS);
    CHECK(domain_of(&scheduled, async) == GIR_DOMAIN_COMPUTE);
    CHECK(domain_of(&scheduled, transfer) == GIR_DOMAIN_TRANSFER);
    CHECK(batch_of(&scheduled, async) == 0);
    release(&scheduled);

    gir_module_free(module);
}

static void
test_a_queue_stays_together_within_a_batch(void) {
    GirModule *module = gir_module_new();
    const GirValueId a = transient_buffer(module);
    const GirValueId b = transient_buffer(module);
    const GirValueId c = transient_buffer(module);
    const GirValueId first = fill(module, a);
    const GirValueId async =
        compute_pass(module, b, GIR_ACCESS_COMPUTE_WRITE, GIR_DOMAIN_COMPUTE, GIR_NULLPTR);
    const GirValueId second = fill(module, c);

    Scheduled scheduled = schedule(module);
    CHECK(is_before(&scheduled, first, second));
    CHECK(is_before(&scheduled, second, async));
    CHECK(batch_of(&scheduled, first) == 0);
    CHECK(batch_of(&scheduled, second) == 0);
    CHECK(batch_of(&scheduled, async) == 0);
    release(&scheduled);

    gir_module_free(module);
}

static void
test_async_work_is_recorded_before_graphics(void) {
    GirModule *module = gir_module_new();
    const GirValueId a = transient_buffer(module);
    const GirValueId b = transient_buffer(module);
    const GirValueId target = transient_buffer(module);
    const GirValueId filled = fill(module, a);
    const GirValueId first_async =
        compute_pass(module, b, GIR_ACCESS_COMPUTE_WRITE, GIR_DOMAIN_COMPUTE, GIR_NULLPTR);
    const GirValueId copy = gir_ssa_copy_buffer(module, filled, target, GIR_NULLPTR);
    const GirValueId second_async =
        compute_pass(module, filled, GIR_ACCESS_COMPUTE_READ, GIR_DOMAIN_TRANSFER, GIR_NULLPTR);

    Scheduled scheduled = schedule(module);
    CHECK(batch_of(&scheduled, filled) == 0);
    CHECK(batch_of(&scheduled, first_async) == 0);
    CHECK(is_before(&scheduled, filled, first_async));
    CHECK(batch_of(&scheduled, copy) == 1);
    CHECK(batch_of(&scheduled, second_async) == 1);
    CHECK(is_before(&scheduled, second_async, copy));
    release(&scheduled);

    gir_module_free(module);
}

static void
test_host_units_keep_recorded_order(void) {
    GirModule *module = gir_module_new();
    const GirValueId a = transient_buffer(module);
    const GirValueId b = transient_buffer(module);
    const GirValueId filled = fill(module, a);
    const GirValueId first =
        gir_ssa_export_to(module, filled, GIR_ACCESS_HOST_READ, GIR_DOMAIN_HOST);
    const GirValueId second = gir_ssa_export_to(module, b, GIR_ACCESS_HOST_READ, GIR_DOMAIN_HOST);

    Scheduled scheduled = schedule(module);
    CHECK(batch_of(&scheduled, filled) == 0);
    CHECK(batch_of(&scheduled, first) == 1);
    CHECK(batch_of(&scheduled, second) == 1);
    CHECK(is_before(&scheduled, filled, first));
    CHECK(is_before(&scheduled, first, second));
    release(&scheduled);

    gir_module_free(module);
}

static void
test_fence_orders_after_every_earlier_command(void) {
    GirModule *module = gir_module_new();
    const GirValueId a = transient_buffer(module);
    const GirValueId b = transient_buffer(module);
    const GirValueId c = transient_buffer(module);
    const GirValueId loose = transient_buffer(module);
    const GirValueId first = fill(module, a);
    const GirValueId second = fill(module, b);
    const GirValueId fenced = fill(module, loose);
    const GirValueId after = fill(module, c);
    module->resolutions.data[loose].root = GIR_INVALID_VALUE;

    Scheduled scheduled = schedule(module);
    CHECK(batch_of(&scheduled, first) == 0);
    CHECK(batch_of(&scheduled, second) == 0);
    CHECK(batch_of(&scheduled, fenced) == 1);
    CHECK(batch_of(&scheduled, after) == 2);
    CHECK(is_before(&scheduled, second, fenced));
    CHECK(is_before(&scheduled, fenced, after));
    release(&scheduled);

    gir_module_free(module);
}

static void
test_a_pass_that_is_not_contiguous_keeps_recorded_order(void) {
    GirModule *module = gir_module_new();
    const GirValueId a = transient_buffer(module);
    const GirValueId b = transient_buffer(module);
    const GirValueId pass =
        compute_pass(module, a, GIR_ACCESS_COMPUTE_WRITE, GIR_DOMAIN_GRAPHICS, GIR_NULLPTR);
    const GirValueId stray = fill(module, b);

    GirValueId ids[MAX_IDS];
    const usize ids_len = recorded_order(module, ids);
    usize begin_at = 0;
    usize stray_at = 0;
    for (usize i = 0; i < ids_len; i++) {
        begin_at = ids[i] == pass ? i : begin_at;
        stray_at = ids[i] == stray ? i : stray_at;
    }

    memmove(&ids[begin_at + 2], &ids[begin_at + 1], (stray_at - begin_at - 1) * sizeof(*ids));
    ids[begin_at + 1] = stray;

    Scheduled scheduled = schedule_ids(module, ids, ids_len);
    CHECK(scheduled.program.instructions_len == ids_len);
    CHECK(memcmp(scheduled.program.instructions, ids, ids_len * sizeof(*ids)) == 0);

    u32 expected = 0;
    for (usize i = 0; i < ids_len; i++) {
        const GirIR *ir = gir_module_get(module, ids[i]);
        if ((gir_ir_side_effects(ir) & GIR_SIDE_EFFECT_COMMAND) != 0) {
            CHECK(batch_of(&scheduled, ids[i]) == expected++);
        }
    }

    CHECK(expected == 4);
    release(&scheduled);

    gir_module_free(module);
}

static void
test_compiled_program_follows_the_schedule(void) {
    GirModule *module = gir_module_new();
    const GirValueId a = transient_buffer(module);
    const GirValueId b = transient_buffer(module);

    GirValueId written;
    GirValueId last;
    GirValueId other;
    const GirValueId first =
        compute_pass(module, a, GIR_ACCESS_COMPUTE_WRITE, GIR_DOMAIN_GRAPHICS, &written);
    const GirValueId dependent =
        compute_pass(module, written, GIR_ACCESS_COMPUTE_READ, GIR_DOMAIN_GRAPHICS, &last);
    const GirValueId independent =
        compute_pass(module, b, GIR_ACCESS_COMPUTE_WRITE, GIR_DOMAIN_GRAPHICS, &other);

    const GirValueId roots[] = {last, other};
    GirProgram *program = gir_module_compile_roots(module, GIR_NULLPTR, 2, roots);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        usize first_at = ~(usize)0;
        usize dependent_at = ~(usize)0;
        usize independent_at = ~(usize)0;
        for (usize i = 0; i < program->instructions_len; i++) {
            first_at = program->instructions[i] == first ? i : first_at;
            dependent_at = program->instructions[i] == dependent ? i : dependent_at;
            independent_at = program->instructions[i] == independent ? i : independent_at;
        }

        CHECK(first_at < independent_at);
        CHECK(independent_at < dependent_at);
        gir_program_free(program);
    }

    gir_module_free(module);
}

static usize
compiled_position_of(const GirProgram *program, GirValueId id) {
    for (usize i = 0; i < program->instructions_len; i++) {
        if (program->instructions[i] == id) {
            return i;
        }
    }

    return ~(usize)0;
}

// whichever the walk reaches first, the earlier read must run before the write
static void
test_a_read_recorded_before_a_write_runs_before_it(void) {
    for (u32 is_swapped = 0; is_swapped < 2; is_swapped++) {
        GirModule *module = gir_module_new();
        const GirValueId shared = transient_buffer(module);
        const GirValueId scratch = transient_buffer(module);
        const GirValueId output = transient_buffer(module);
        GirValueId results[3];

        const GirResourceAccess read_first[] = {
            {shared, GIR_ACCESS_COMPUTE_READ},
            {scratch, GIR_ACCESS_COMPUTE_WRITE},
        };
        gir_ssa_begin_compute(module, read_first, 2);
        const GirValueId reader = module->pass.begin;
        gir_bind_compute_pipeline(module, 0);
        gir_dispatch(module, 1, 1, 1);
        gir_ssa_end_compute(module, results);
        const GirValueId scratched = results[1];

        const GirValueId writer =
            compute_pass(module, shared, GIR_ACCESS_COMPUTE_WRITE, GIR_DOMAIN_GRAPHICS, &results[0]);
        const GirValueId rewritten = results[0];

        const GirResourceAccess plain[] = {
            {rewritten, GIR_ACCESS_COMPUTE_READ},
            {scratched, GIR_ACCESS_COMPUTE_READ},
            {output, GIR_ACCESS_COMPUTE_WRITE},
        };
        const GirResourceAccess swapped[] = {
            {scratched, GIR_ACCESS_COMPUTE_READ},
            {rewritten, GIR_ACCESS_COMPUTE_READ},
            {output, GIR_ACCESS_COMPUTE_WRITE},
        };
        gir_ssa_begin_compute(module, is_swapped ? swapped : plain, 3);
        gir_bind_compute_pipeline(module, 0);
        gir_dispatch(module, 1, 1, 1);
        gir_ssa_end_compute(module, results);

        const GirValueId root = results[2];
        GirProgram *program = gir_module_compile_roots(module, GIR_NULLPTR, 1, &root);
        CHECK(program != GIR_NULLPTR);
        if (program) {
            CHECK(compiled_position_of(program, reader) < compiled_position_of(program, writer));
            gir_program_free(program);
        }

        gir_module_free(module);
    }
}

// the array of buffers goes first, or the pass cannot move as one
static void
test_values_made_inside_a_pass_leave_it_whole(void) {
    GirModule *module = gir_module_new();
    const GirValueId vertices = gir_ssa_fill_buffer(module, transient_buffer(module), 0, 0, 64);
    const GirValueId target = transient_image(module, 1);

    const GirResourceAccess attachments[] = {
        {target, GIR_ACCESS_COLOR_RW},
        {vertices, GIR_ACCESS_ATTRIBUTE_READ},
    };
    gir_ssa_begin_rendering(module, attachments, 2);
    const GirValueId begin = module->pass.begin;
    gir_bind_graphics_pipeline(module, 0);
    gir_ssa_bind_vertex_buffer(module, 0, vertices, 0);
    gir_draw(module, 3, 1);
    GirValueId rendered[2];
    gir_ssa_end_rendering(module, rendered);

    GirValueId array = GIR_INVALID_VALUE;
    for (GirValueId id = begin; id < module->instructions.len; id++) {
        if (gir_module_get(module, id)->kind == GIR_IR_ARRAY) {
            array = id;
        }
    }

    CHECK(array != GIR_INVALID_VALUE);

    GirProgram *program = gir_module_compile_roots(module, GIR_NULLPTR, 1, &rendered[0]);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        const usize array_at = compiled_position_of(program, array);
        CHECK(array_at < program->instructions_len);
        CHECK(array_at < compiled_position_of(program, begin));
        gir_program_free(program);
    }

    gir_module_free(module);
}

// the array of a written vertex buffer no longer splits the run, so C2 joins C1's batch ahead of G
static void
test_an_array_of_written_buffers_leaves_the_run_whole(void) {
    GirModule *module = gir_module_new();
    const GirValueId vertices = fill(module, transient_buffer(module));
    GirValueId first;
    compute_pass(
        module,
        transient_buffer(module),
        GIR_ACCESS_COMPUTE_WRITE,
        GIR_DOMAIN_GRAPHICS,
        &first
    );

    const GirValueId target = transient_image(module, 1);
    const GirResourceAccess attachments[] = {
        {target, GIR_ACCESS_COLOR_RW},
        {vertices, GIR_ACCESS_ATTRIBUTE_READ},
    };
    gir_ssa_begin_rendering(module, attachments, 2);
    const GirValueId graphics = module->pass.begin;
    gir_bind_graphics_pipeline(module, 0);
    gir_ssa_bind_vertex_buffer(module, 0, vertices, 0);
    gir_draw(module, 3, 1);
    GirValueId rendered[2];
    gir_ssa_end_rendering(module, rendered);

    GirValueId second;
    const GirValueId independent = compute_pass(
        module,
        transient_buffer(module),
        GIR_ACCESS_COMPUTE_WRITE,
        GIR_DOMAIN_GRAPHICS,
        &second
    );

    const GirValueId roots[] = {first, rendered[0], second};
    GirProgram *program = gir_module_compile_roots(module, GIR_NULLPTR, 3, roots);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        CHECK(compiled_position_of(program, independent) < compiled_position_of(program, graphics));
        gir_program_free(program);
    }

    gir_module_free(module);
}

int
main(void) {
    test_independent_passes_keep_order();
    test_dependent_pass_is_placed_after_its_source();
    test_value_units_come_before_commands();
    test_write_then_read_splits_batches();
    test_reads_of_one_image_share_a_batch();
    test_writes_to_separate_mips_share_a_batch();
    test_compute_domain_is_recorded_in_the_batch();
    test_a_queue_stays_together_within_a_batch();
    test_async_work_is_recorded_before_graphics();
    test_host_units_keep_recorded_order();
    test_fence_orders_after_every_earlier_command();
    test_a_pass_that_is_not_contiguous_keeps_recorded_order();
    test_compiled_program_follows_the_schedule();
    test_a_read_recorded_before_a_write_runs_before_it();
    test_values_made_inside_a_pass_leave_it_whole();
    test_an_array_of_written_buffers_leaves_the_run_whole();

    return gir_test_failed;
}
