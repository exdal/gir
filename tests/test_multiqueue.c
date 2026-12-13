#include "gir_access.h"
#include "gir_module.h"

#include "test.h"

#define MAX_FOUND 16

static GirImageInfo
image_info(void) {
    return (GirImageInfo){
        .extent = {64, 32, 1},
        .format = GIR_FORMAT_RGBA8_SRGB,
        .image_type = GIR_IMAGE_TYPE_2D,
        .mip_levels = 1,
        .array_layers = 1,
        .samples = GIR_SAMPLES_1,
        .location = GIR_MEMORY_LOCATION_GPU_ONLY,
    };
}

static GirValueId
transient_image(GirModule *module) {
    const GirImageInfo info = image_info();
    return gir_transient_image(module, &info);
}

static GirValueId
imported_image(GirModule *module, GirAccess access) {
    const GirImage image = {
        .external = {.handle = 7, .view = 8},
        .extent = {64, 32, 1},
        .format = GIR_FORMAT_RGBA8_SRGB,
        .samples = GIR_SAMPLES_1,
        .image_type = GIR_IMAGE_TYPE_2D,
        .view_type = GIR_IMAGE_VIEW_TYPE_2D,
        .usage = GIR_IMAGE_USAGE_SAMPLED,
        .level_count = 1,
        .layer_count = 1,
    };

    return gir_import_image(module, &image, access);
}

static GirValueId
transient_buffer(GirModule *module) {
    return gir_transient_buffer(module, &(GirBufferInfo){.size = 256});
}

static GirValueId
fill(GirModule *module, GirValueId buffer) {
    return gir_fill_buffer(module, buffer, 0, 0, GIR_WHOLE_SIZE);
}

static GirValueId
clear(GirModule *module, GirValueId image) {
    const GirClearValue black = {.color_f32 = {0.0f, 0.0f, 0.0f, 1.0f}};
    return gir_clear(module, image, &black);
}

// Returns the id of the begin, `result` takes the value the pass gives back.
static GirValueId
compute_pass(
    GirModule *module, const GirResourceAccess *attachments, u32 attachments_len,
    GirDomainFlag domain, GirValueId *result
) {
    gir_begin_compute(module, attachments, attachments_len);
    const GirValueId begin = module->pass.begin;
    gir_with_domain(module, domain);
    gir_bind_compute_pipeline(module, 0);
    gir_dispatch(module, GIR_COUNT(1), GIR_COUNT(1), GIR_COUNT(1));
    GirValueId results[2];
    gir_end_compute(module, results);
    if (result) {
        *result = results[0];
    }

    return begin;
}

static GirValueId
pass_on(
    GirModule *module, GirValueId resource, GirAccess access, GirDomainFlag domain,
    GirValueId *result
) {
    const GirResourceAccess attachments[] = {{resource, access}};
    return compute_pass(module, attachments, 1, domain, result);
}

static GirProgram *
compile(GirModule *module, usize roots_len, const GirValueId *roots) {
    GirProgram *program = gir_module_compile(module, GIR_NULLPTR, roots_len, roots);
    CHECK(program != GIR_NULLPTR);

    return program;
}

static usize
position_of(const GirProgram *program, GirValueId id) {
    for (usize i = 0; i < program->instructions_len; ++i) {
        if (program->instructions[i] == id) {
            return i;
        }
    }

    return ~(usize)0;
}

typedef struct Found Found;
struct Found {
    GirValueId ids[MAX_FOUND];
    usize len;
};

static Found
all_of(const GirModule *module, const GirProgram *program, GirIRKind kind) {
    Found found = {0};
    for (usize i = 0; i < program->instructions_len; ++i) {
        const GirValueId id = program->instructions[i];
        if (gir_module_get(module, id)->kind == kind && found.len < MAX_FOUND) {
            found.ids[found.len++] = id;
        }
    }

    return found;
}

static GirValueId
first_of(const GirModule *module, const GirProgram *program, GirIRKind kind) {
    const Found found = all_of(module, program, kind);

    return found.len != 0 ? found.ids[0] : GIR_INVALID_VALUE;
}

static const GirBarrier *
barrier_at(const GirModule *module, GirValueId id) {
    const GirIR *ir = gir_module_get(module, id);
    CHECK(ir->kind == GIR_IR_BARRIER);

    return &ir->barrier;
}

static const GirQueueSync *
sync_at(const GirModule *module, GirValueId id) {
    const GirIR *ir = gir_module_get(module, id);
    CHECK(ir->kind == GIR_IR_QUEUE_SYNC);

    return &ir->queue_sync;
}

static usize
count_owner_barriers(const GirModule *module, const GirProgram *program) {
    usize count = 0;
    const Found barriers = all_of(module, program, GIR_IR_BARRIER);
    for (usize i = 0; i < barriers.len; ++i) {
        const GirBarrier *barrier = barrier_at(module, barriers.ids[i]);
        count += barrier->src_owner != GIR_DOMAIN_NONE || barrier->dst_owner != GIR_DOMAIN_NONE;
    }

    return count;
}

static GIR_BOOL
is_concurrent(const GirModule *module, GirValueId image) {
    return gir_module_get(module, image)->construct_image.is_concurrent;
}

static usize
count_syncs(
    const GirModule *module, const GirProgram *program, GirDomainFlag src, GirDomainFlag dst
) {
    usize count = 0;
    const Found syncs = all_of(module, program, GIR_IR_QUEUE_SYNC);
    for (usize i = 0; i < syncs.len; ++i) {
        const GirQueueSync *queue_sync = sync_at(module, syncs.ids[i]);
        count += queue_sync->src == src && queue_sync->dst == dst;
    }

    return count;
}

static GirValueId
sync_between(
    const GirModule *module, const GirProgram *program, GirDomainFlag src, GirDomainFlag dst
) {
    const Found syncs = all_of(module, program, GIR_IR_QUEUE_SYNC);
    for (usize i = 0; i < syncs.len; ++i) {
        const GirQueueSync *queue_sync = sync_at(module, syncs.ids[i]);
        if (queue_sync->src == src && queue_sync->dst == dst) {
            return syncs.ids[i];
        }
    }

    return GIR_INVALID_VALUE;
}

static void
test_queue_sync_is_an_ordinary_instruction(void) {
    const GirIR ir = {.kind = GIR_IR_QUEUE_SYNC};
    GirValueId operand;
    u32 cursor = 0;
    CHECK(!gir_ir_next_operand(&ir, &cursor, &operand));

    GirResourceEffect effect;
    cursor = 0;
    CHECK(!gir_ir_next_resource_effect(&ir, &cursor, &effect));
    CHECK(gir_ir_underlying_object(&ir).kind == GIR_UNDERLYING_NONE);
    CHECK(gir_ir_side_effects(&ir) == (GIR_SIDE_EFFECT_SYNC | GIR_SIDE_EFFECT_COMMAND));
}

static void
test_single_queue_has_no_queue_sync_and_no_owners(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = transient_image(module);
    const GirValueId imported = imported_image(module, GIR_ACCESS_FRAGMENT_SAMPLED);
    const GirValueId cleared = clear(module, image);
    const GirValueId other = clear(module, imported);
    GirValueId result;
    pass_on(module, cleared, GIR_ACCESS_COMPUTE_SAMPLED, GIR_DOMAIN_GRAPHICS, &result);
    const GirValueId roots[] = {result, other};

    GirProgram *program = compile(module, 2, roots);
    if (program) {
        CHECK(all_of(module, program, GIR_IR_QUEUE_SYNC).len == 0);
        CHECK(count_owner_barriers(module, program) == 0);
        const Found barriers = all_of(module, program, GIR_IR_BARRIER);
        CHECK(barriers.len != 0);
        for (usize i = 0; i < barriers.len; ++i) {
            CHECK(barrier_at(module, barriers.ids[i])->domain == GIR_DOMAIN_GRAPHICS);
        }

        CHECK(!is_concurrent(module, image));
        CHECK(!is_concurrent(module, imported));
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_barriers_of_a_batch_open_it(void) {
    GirModule *module = gir_module_new();
    const GirValueId first = transient_image(module);
    const GirValueId second = transient_image(module);
    const GirValueId first_clear = clear(module, first);
    const GirValueId second_clear = clear(module, second);
    const GirValueId roots[] = {first_clear, second_clear};

    GirProgram *program = compile(module, 2, roots);
    if (program) {
        const Found barriers = all_of(module, program, GIR_IR_BARRIER);
        CHECK(barriers.len == 2);
        if (barriers.len == 2) {
            CHECK(barrier_at(module, barriers.ids[0])->resource == first);
            CHECK(barrier_at(module, barriers.ids[1])->resource == second);
            CHECK(position_of(program, barriers.ids[1]) + 1 == position_of(program, first_clear));
            CHECK(position_of(program, first_clear) + 1 == position_of(program, second_clear));
        }

        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_transient_image_read_on_another_queue_is_shared(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = transient_image(module);
    const GirValueId cleared = clear(module, image);
    GirValueId result;
    const GirValueId begin =
        pass_on(module, cleared, GIR_ACCESS_COMPUTE_SAMPLED, GIR_DOMAIN_COMPUTE, &result);

    GirProgram *program = compile(module, 1, &result);
    if (program) {
        const Found syncs = all_of(module, program, GIR_IR_QUEUE_SYNC);
        CHECK(syncs.len == 1);
        if (syncs.len == 1) {
            const GirQueueSync *queue_sync = sync_at(module, syncs.ids[0]);
            CHECK(queue_sync->src == GIR_DOMAIN_GRAPHICS);
            CHECK(queue_sync->dst == GIR_DOMAIN_COMPUTE);
            CHECK(queue_sync->dst_access == GIR_ACCESS_COMPUTE_SAMPLED);
            CHECK(position_of(program, syncs.ids[0]) + 1 == position_of(program, begin));
            CHECK(position_of(program, cleared) < position_of(program, syncs.ids[0]));
        }

        const Found barriers = all_of(module, program, GIR_IR_BARRIER);
        CHECK(barriers.len == 2);
        if (barriers.len == 2) {
            const GirBarrier *release = barrier_at(module, barriers.ids[1]);
            CHECK(release->domain == GIR_DOMAIN_GRAPHICS);
            CHECK(release->src_access == GIR_ACCESS_CLEAR);
            CHECK(release->dst_access == GIR_ACCESS_COMPUTE_SAMPLED);
            CHECK(position_of(program, barriers.ids[1]) < position_of(program, syncs.ids[0]));
        }

        CHECK(count_owner_barriers(module, program) == 0);
        CHECK(is_concurrent(module, image));
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_imported_image_changes_owner_across_queues(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = imported_image(module, GIR_ACCESS_FRAGMENT_SAMPLED);
    const GirValueId cleared = clear(module, image);
    GirValueId result;
    const GirValueId begin =
        pass_on(module, cleared, GIR_ACCESS_COMPUTE_SAMPLED, GIR_DOMAIN_COMPUTE, &result);

    GirProgram *program = compile(module, 1, &result);
    if (program) {
        const GirValueId queue_sync =
            sync_between(module, program, GIR_DOMAIN_GRAPHICS, GIR_DOMAIN_COMPUTE);
        CHECK(all_of(module, program, GIR_IR_QUEUE_SYNC).len == 1);
        CHECK(queue_sync != GIR_INVALID_VALUE);

        const Found barriers = all_of(module, program, GIR_IR_BARRIER);
        CHECK(barriers.len == 3);
        if (barriers.len == 3) {
            const GirBarrier *release = barrier_at(module, barriers.ids[1]);
            CHECK(release->domain == GIR_DOMAIN_GRAPHICS);
            CHECK(release->src_owner == GIR_DOMAIN_GRAPHICS);
            CHECK(release->dst_owner == GIR_DOMAIN_COMPUTE);
            CHECK(release->src_access == GIR_ACCESS_CLEAR);
            CHECK(release->dst_access == GIR_ACCESS_NONE);

            const GirBarrier *acquire = barrier_at(module, barriers.ids[2]);
            CHECK(acquire->domain == GIR_DOMAIN_COMPUTE);
            CHECK(acquire->src_owner == GIR_DOMAIN_GRAPHICS);
            CHECK(acquire->dst_owner == GIR_DOMAIN_COMPUTE);
            CHECK(acquire->dst_access == GIR_ACCESS_COMPUTE_SAMPLED);

            CHECK(position_of(program, barriers.ids[1]) < position_of(program, queue_sync));
            CHECK(position_of(program, queue_sync) < position_of(program, barriers.ids[2]));
            CHECK(position_of(program, barriers.ids[2]) + 1 == position_of(program, begin));
        }

        CHECK(!is_concurrent(module, image));
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_buffers_are_handed_over_by_the_queue_sync_alone(void) {
    GirModule *module = gir_module_new();
    const GirValueId buffer = transient_buffer(module);
    const GirValueId filled = fill(module, buffer);
    GirValueId result;
    pass_on(module, filled, GIR_ACCESS_COMPUTE_READ, GIR_DOMAIN_COMPUTE, &result);

    GirProgram *program = compile(module, 1, &result);
    if (program) {
        const Found syncs = all_of(module, program, GIR_IR_QUEUE_SYNC);
        CHECK(syncs.len == 1);
        if (syncs.len == 1) {
            const GirQueueSync *queue_sync = sync_at(module, syncs.ids[0]);
            CHECK(queue_sync->src == GIR_DOMAIN_GRAPHICS);
            CHECK(queue_sync->dst == GIR_DOMAIN_COMPUTE);
            CHECK(queue_sync->dst_access == GIR_ACCESS_COMPUTE_READ);
        }

        CHECK(all_of(module, program, GIR_IR_BARRIER).len == 0);
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_owner_keeps_a_shared_image(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = transient_image(module);
    const GirValueId cleared = clear(module, image);
    GirValueId async_read;
    const GirValueId async_begin =
        pass_on(module, cleared, GIR_ACCESS_COMPUTE_SAMPLED, GIR_DOMAIN_COMPUTE, &async_read);
    GirValueId owner_read;
    const GirValueId owner_begin =
        pass_on(module, cleared, GIR_ACCESS_COMPUTE_SAMPLED, GIR_DOMAIN_GRAPHICS, &owner_read);
    const GirValueId rewritten = clear(module, cleared);
    const GirValueId roots[] = {async_read, owner_read, rewritten};

    GirProgram *program = compile(module, 3, roots);
    if (program) {
        CHECK(all_of(module, program, GIR_IR_QUEUE_SYNC).len == 2);
        CHECK(count_syncs(module, program, GIR_DOMAIN_GRAPHICS, GIR_DOMAIN_COMPUTE) == 1);
        const GirValueId wait =
            sync_between(module, program, GIR_DOMAIN_COMPUTE, GIR_DOMAIN_GRAPHICS);
        CHECK(wait != GIR_INVALID_VALUE);
        if (wait != GIR_INVALID_VALUE) {
            CHECK(position_of(program, async_begin) < position_of(program, wait));
            CHECK(position_of(program, owner_begin) < position_of(program, wait));
            CHECK(position_of(program, wait) < position_of(program, rewritten));
            CHECK(sync_at(module, wait)->dst_access == GIR_ACCESS_CLEAR);
        }

        CHECK(count_owner_barriers(module, program) == 0);
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_one_queue_sync_collects_every_source(void) {
    GirModule *module = gir_module_new();
    const GirValueId from_graphics = transient_buffer(module);
    const GirValueId from_transfer = transient_buffer(module);
    const GirValueId filled = fill(module, from_graphics);
    GirValueId written;
    pass_on(module, from_transfer, GIR_ACCESS_COMPUTE_WRITE, GIR_DOMAIN_TRANSFER, &written);
    const GirResourceAccess attachments[] = {
        {filled, GIR_ACCESS_COMPUTE_READ},
        {written, GIR_ACCESS_COMPUTE_UNIFORM_READ},
    };
    GirValueId result;
    const GirValueId begin = compute_pass(module, attachments, 2, GIR_DOMAIN_COMPUTE, &result);

    GirProgram *program = compile(module, 1, &result);
    if (program) {
        const Found syncs = all_of(module, program, GIR_IR_QUEUE_SYNC);
        CHECK(syncs.len == 1);
        if (syncs.len == 1) {
            const GirQueueSync *queue_sync = sync_at(module, syncs.ids[0]);
            CHECK(queue_sync->src == (GIR_DOMAIN_GRAPHICS | GIR_DOMAIN_TRANSFER));
            CHECK(queue_sync->dst == GIR_DOMAIN_COMPUTE);
            CHECK(
                queue_sync->dst_access ==
                (GIR_ACCESS_COMPUTE_READ | GIR_ACCESS_COMPUTE_UNIFORM_READ)
            );
            CHECK(position_of(program, syncs.ids[0]) + 1 == position_of(program, begin));
        }

        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_release_then_sync_then_own_barriers(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = imported_image(module, GIR_ACCESS_FRAGMENT_SAMPLED);
    const GirValueId buffer = transient_buffer(module);
    const GirValueId cleared = clear(module, image);
    GirValueId written;
    pass_on(module, buffer, GIR_ACCESS_COMPUTE_WRITE, GIR_DOMAIN_COMPUTE, &written);
    const GirResourceAccess attachments[] = {
        {written, GIR_ACCESS_COMPUTE_READ},
        {cleared, GIR_ACCESS_COMPUTE_SAMPLED},
    };
    GirValueId result;
    const GirValueId begin = compute_pass(module, attachments, 2, GIR_DOMAIN_COMPUTE, &result);

    GirProgram *program = compile(module, 1, &result);
    if (program) {
        const GirValueId queue_sync =
            sync_between(module, program, GIR_DOMAIN_GRAPHICS, GIR_DOMAIN_COMPUTE);
        CHECK(queue_sync != GIR_INVALID_VALUE);

        usize releases = 0;
        usize own = 0;
        const Found barriers = all_of(module, program, GIR_IR_BARRIER);
        for (usize i = 0; i < barriers.len; ++i) {
            const GirBarrier *barrier = barrier_at(module, barriers.ids[i]);
            const usize at = position_of(program, barriers.ids[i]);
            if (at > position_of(program, begin) || at < position_of(program, written)) {
                continue;
            }

            if (barrier->domain == GIR_DOMAIN_GRAPHICS) {
                CHECK(at < position_of(program, queue_sync));
                ++releases;
            } else if (barrier->domain == GIR_DOMAIN_COMPUTE) {
                CHECK(at > position_of(program, queue_sync));
                ++own;
            }
        }

        CHECK(releases == 1);
        CHECK(own == 2);
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_return_hands_an_imported_image_back_to_graphics(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = imported_image(module, GIR_ACCESS_FRAGMENT_SAMPLED);
    const GirValueId cleared = clear(module, image);
    GirValueId result;
    pass_on(module, cleared, GIR_ACCESS_COMPUTE_SAMPLED, GIR_DOMAIN_COMPUTE, &result);
    const GirValueId done = gir_module_lower_return(module);
    const GirValueId roots[] = {result, done};

    GirProgram *program = compile(module, 2, roots);
    if (program) {
        const GirValueId back =
            sync_between(module, program, GIR_DOMAIN_COMPUTE, GIR_DOMAIN_GRAPHICS);
        CHECK(back != GIR_INVALID_VALUE);
        CHECK(all_of(module, program, GIR_IR_QUEUE_SYNC).len == 2);
        if (back != GIR_INVALID_VALUE) {
            CHECK(sync_at(module, back)->dst_access == GIR_ACCESS_COMPUTE_SAMPLED);
        }

        const Found barriers = all_of(module, program, GIR_IR_BARRIER);
        CHECK(barriers.len == 5);
        if (barriers.len == 5) {
            const GirBarrier *release = barrier_at(module, barriers.ids[3]);
            CHECK(release->domain == GIR_DOMAIN_COMPUTE);
            CHECK(release->src_owner == GIR_DOMAIN_COMPUTE);
            CHECK(release->dst_owner == GIR_DOMAIN_GRAPHICS);

            const GirBarrier *acquire = barrier_at(module, barriers.ids[4]);
            CHECK(acquire->domain == GIR_DOMAIN_GRAPHICS);
            CHECK(acquire->src_owner == GIR_DOMAIN_COMPUTE);
            CHECK(acquire->dst_owner == GIR_DOMAIN_GRAPHICS);
            CHECK(position_of(program, barriers.ids[3]) < position_of(program, back));
            CHECK(position_of(program, back) < position_of(program, barriers.ids[4]));
            CHECK(position_of(program, barriers.ids[4]) + 1 == position_of(program, done));
        }

        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_return_leaves_transient_images_alone(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = transient_image(module);
    const GirValueId cleared = clear(module, image);
    GirValueId result;
    pass_on(module, cleared, GIR_ACCESS_COMPUTE_SAMPLED, GIR_DOMAIN_COMPUTE, &result);
    const GirValueId done = gir_module_lower_return(module);
    const GirValueId roots[] = {result, done};

    GirProgram *program = compile(module, 2, roots);
    if (program) {
        CHECK(all_of(module, program, GIR_IR_QUEUE_SYNC).len == 1);
        CHECK(count_owner_barriers(module, program) == 0);
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_owner_waits_on_async_readers_before_a_selection(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = transient_image(module);
    const GirValueId cleared = clear(module, image);
    GirValueId read;
    pass_on(module, cleared, GIR_ACCESS_COMPUTE_SAMPLED, GIR_DOMAIN_COMPUTE, &read);
    const GirValueId condition = gir_declare_bool_var(module, "condition", true);

    gir_if(module, condition);
    const GirValueId written = clear(module, read);
    gir_else(module, &written, 1);
    GirValueId merged;
    gir_end_if(module, &read, 1, &merged);

    GirProgram *program = compile(module, 1, &merged);
    if (program) {
        const GirValueId selection = first_of(module, program, GIR_IR_SELECTION_MERGE);
        const GirValueId settled =
            sync_between(module, program, GIR_DOMAIN_COMPUTE, GIR_DOMAIN_GRAPHICS);
        CHECK(settled != GIR_INVALID_VALUE);
        CHECK(all_of(module, program, GIR_IR_QUEUE_SYNC).len == 2);
        if (settled != GIR_INVALID_VALUE) {
            CHECK(sync_at(module, settled)->dst_access == GIR_ACCESS_MEMORY_READ);
            CHECK(position_of(program, settled) + 1 == position_of(program, selection));
        }

        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_branches_leaving_two_owners_share_a_transient_image(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = transient_image(module);
    const GirValueId cleared = clear(module, image);
    const GirValueId condition = gir_declare_bool_var(module, "condition", true);

    gir_if(module, condition);
    GirValueId read;
    pass_on(module, cleared, GIR_ACCESS_COMPUTE_SAMPLED, GIR_DOMAIN_COMPUTE, &read);
    gir_else(module, &read, 1);
    GirValueId merged;
    gir_end_if(module, &cleared, 1, &merged);

    GirProgram *program = compile(module, 1, &merged);
    if (program) {
        CHECK(is_concurrent(module, image));
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_imported_image_with_two_owners_fails_to_compile(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = imported_image(module, GIR_ACCESS_FRAGMENT_SAMPLED);
    const GirValueId cleared = clear(module, image);
    const GirValueId condition = gir_declare_bool_var(module, "condition", true);

    gir_if(module, condition);
    GirValueId read;
    pass_on(module, cleared, GIR_ACCESS_COMPUTE_SAMPLED, GIR_DOMAIN_COMPUTE, &read);
    gir_else(module, &read, 1);
    GirValueId merged;
    gir_end_if(module, &cleared, 1, &merged);

    CHECK(gir_module_compile(module, GIR_NULLPTR, 1, &merged) == GIR_NULLPTR);
    gir_module_free(module);
}

int
main(void) {
    test_queue_sync_is_an_ordinary_instruction();
    test_single_queue_has_no_queue_sync_and_no_owners();
    test_barriers_of_a_batch_open_it();
    test_transient_image_read_on_another_queue_is_shared();
    test_imported_image_changes_owner_across_queues();
    test_buffers_are_handed_over_by_the_queue_sync_alone();
    test_owner_keeps_a_shared_image();
    test_one_queue_sync_collects_every_source();
    test_release_then_sync_then_own_barriers();
    test_return_hands_an_imported_image_back_to_graphics();
    test_return_leaves_transient_images_alone();
    test_owner_waits_on_async_readers_before_a_selection();
    test_branches_leaving_two_owners_share_a_transient_image();
    test_imported_image_with_two_owners_fails_to_compile();

    return gir_test_failed;
}
