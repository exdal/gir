#include "compiler/gir_program.h"
#include "ir/gir_access.h"
#include "ir/gir_module.h"

#include "test.h"

#define FORMAT       GIR_FORMAT_RGBA8_SRGB
#define MAX_BARRIERS 32

static GirImageInfo
image_info(u32 mip_levels) {
    return (GirImageInfo){
        .extent = {64, 32, 1},
        .format = FORMAT,
        .image_type = GIR_IMAGE_TYPE_2D,
        .mip_levels = mip_levels,
        .array_layers = 1,
        .samples = GIR_SAMPLES_1,
        .location = GIR_MEMORY_LOCATION_GPU_ONLY,
    };
}

static GirValueId
transient_image(GirModule *module, u32 mip_levels) {
    const GirImageInfo info = image_info(mip_levels);
    return gir_transient_image(module, &info);
}

static GirValueId
imported_image(GirModule *module, GirAccess access) {
    const GirImage image = {
        .external = {.handle = 7, .view = 8},
        .extent = {64, 32, 1},
        .format = FORMAT,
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
imported_buffer(GirModule *module, GirAccess access) {
    const GirBuffer buffer = {.external = {.handle = 1}, .size = 256};
    return gir_import_buffer(module, &buffer, access);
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

static GirProgram *
compile_with(
    GirModule *module, const GirPipelineBindings *pipelines, usize roots_len,
    const GirValueId *roots
) {
    GirProgram *program = gir_module_compile(module, pipelines, roots_len, roots);
    CHECK(program != GIR_NULLPTR);

    return program;
}

static GirProgram *
compile(GirModule *module, GirValueId root) {
    return compile_with(module, GIR_NULLPTR, 1, &root);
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

static GirValueId
first_of(const GirProgram *program, GirIRKind kind) {
    for (usize i = 0; i < program->instructions_len; ++i) {
        if (gir_program_get(program, program->instructions[i])->kind == kind) {
            return program->instructions[i];
        }
    }

    return GIR_INVALID_VALUE;
}

typedef struct Barriers Barriers;
struct Barriers {
    GirValueId ids[MAX_BARRIERS];
    usize len;
};

// Pass GIR_INVALID_VALUE to list the barriers of every resource.
static Barriers
barriers_of(const GirProgram *program, GirValueId resource) {
    Barriers found = {0};
    for (usize i = 0; i < program->instructions_len; ++i) {
        const GirValueId id = program->instructions[i];
        const GirIR *ir = gir_program_get(program, id);
        if (ir->kind != GIR_IR_BARRIER) {
            continue;
        }

        const GIR_BOOL is_wanted =
            resource == GIR_INVALID_VALUE || ir->barrier.resource == resource;
        if (is_wanted && found.len < MAX_BARRIERS) {
            found.ids[found.len++] = id;
        }
    }

    return found;
}

static GIR_BOOL
is_barrier(
    const GirProgram *program, GirValueId id, GirValueId resource, GirSubresource range,
    GirAccess src, GirAccess dst, GIR_BOOL is_discard
) {
    const GirIR *ir = gir_program_get(program, id);
    if (ir->kind != GIR_IR_BARRIER) {
        return false;
    }

    const GirBarrier *barrier = &ir->barrier;

    return barrier->resource == resource && gir_subresource_equal(barrier->range, range) &&
           barrier->src_access == src && barrier->dst_access == dst &&
           barrier->is_discard == is_discard && barrier->domain == GIR_DOMAIN_GRAPHICS;
}

static GIR_BOOL
is_whole(
    const GirProgram *program, GirValueId id, GirValueId resource, GirAccess src, GirAccess dst,
    GIR_BOOL is_discard
) {
    return is_barrier(program, id, resource, gir_subresource_whole(), src, dst, is_discard);
}

static GirSubresource
mip_range(u32 level) {
    return (
        GirSubresource
    ){.base_level = level, .level_count = 1, .base_layer = 0, .layer_count = 1};
}

static GIR_BOOL
is_mip0(
    const GirProgram *program, GirValueId id, GirValueId resource, GirAccess src, GirAccess dst,
    GIR_BOOL is_discard
) {
    return is_barrier(program, id, resource, mip_range(0), src, dst, is_discard);
}

typedef struct Declared Declared;
struct Declared {
    GirDescriptorBinding bindings[2];
    u32 bindings_len;
};

static const GirDescriptorBinding *
declared_bindings(const void *user, GirPipelineId pipeline, u32 *len) {
    (void)pipeline;
    const Declared *declared = user;
    *len = declared->bindings_len;

    return declared->bindings;
}

static GIR_BOOL
declared_bindless_set(const void *user, GirPipelineId pipeline, u32 *set) {
    (void)user;
    (void)pipeline;
    (void)set;

    return false;
}

static GirPipelineBindings
declared_pipelines(const Declared *declared) {
    return (GirPipelineBindings){
        .user = declared,
        .bindings = declared_bindings,
        .bindless_set = declared_bindless_set,
    };
}

static Declared
sampled_image_and_uniform_buffer(void) {
    return (Declared){
        .bindings =
            {
                {
                    .set = 0,
                    .binding = 0,
                    .type = GIR_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
                    .count = 1,
                    .stages = GIR_SHADER_STAGE_FRAGMENT,
                    .access = GIR_ACCESS_FRAGMENT_SAMPLED,
                },
                {
                    .set = 0,
                    .binding = 1,
                    .type = GIR_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                    .count = 1,
                    .stages = GIR_SHADER_STAGE_FRAGMENT,
                    .access = GIR_ACCESS_FRAGMENT_UNIFORM_READ,
                },
            },
        .bindings_len = 2,
    };
}

static void
test_barrier_is_an_ordinary_instruction(void) {
    const GirIR ir = {.kind = GIR_IR_BARRIER, .barrier = {.resource = 5}};
    GirValueId operand;
    u32 cursor = 0;
    CHECK(gir_ir_next_operand(&ir, &cursor, &operand) && operand == 5);
    CHECK(!gir_ir_next_operand(&ir, &cursor, &operand));

    GirResourceEffect effect;
    cursor = 0;
    CHECK(!gir_ir_next_resource_effect(&ir, &cursor, &effect));
    CHECK(gir_ir_underlying_object(&ir).kind == GIR_UNDERLYING_NONE);
    CHECK(gir_ir_side_effects(&ir) == (GIR_SIDE_EFFECT_SYNC | GIR_SIDE_EFFECT_COMMAND));
}

static void
test_transient_image_first_write(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = transient_image(module, 1);
    const GirValueId cleared = clear(module, image);

    GirProgram *program = compile(module, cleared);
    if (program) {
        const Barriers all = barriers_of(program, GIR_INVALID_VALUE);
        CHECK(all.len == 1);
        CHECK(is_mip0(program, all.ids[0], image, GIR_ACCESS_NONE, GIR_ACCESS_CLEAR, true));
        CHECK(position_of(program, all.ids[0]) + 1 == position_of(program, cleared));
        CHECK(
            gir_module_block_of(program->ir, all.ids[0]) ==
            gir_module_block_of(program->ir, cleared)
        );
        gir_program_free(program);
    }

    program = compile(module, cleared);
    if (program) {
        const Barriers again = barriers_of(program, GIR_INVALID_VALUE);
        CHECK(again.len == 1);
        CHECK(is_mip0(program, again.ids[0], image, GIR_ACCESS_NONE, GIR_ACCESS_CLEAR, true));
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_write_then_read(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = transient_image(module, 1);
    const GirValueId other = transient_image(module, 1);
    const GirValueId cleared = clear(module, image);
    const GirValueId blit = gir_blit(module, cleared, other, GIR_FILTER_LINEAR);

    GirProgram *program = compile(module, blit);
    if (program) {
        const Barriers on_image = barriers_of(program, image);
        CHECK(on_image.len == 2);
        CHECK(is_mip0(program, on_image.ids[0], image, GIR_ACCESS_NONE, GIR_ACCESS_CLEAR, true));
        CHECK(
            is_mip0(program, on_image.ids[1], image, GIR_ACCESS_CLEAR, GIR_ACCESS_BLIT_READ, false)
        );

        const Barriers on_other = barriers_of(program, other);
        CHECK(on_other.len == 1);
        const GirValueId barrier = on_other.ids[0];
        CHECK(is_mip0(program, barrier, other, GIR_ACCESS_NONE, GIR_ACCESS_BLIT_WRITE, true));

        const usize blit_at = position_of(program, blit);
        CHECK(position_of(program, cleared) < position_of(program, on_image.ids[1]));
        CHECK(position_of(program, on_image.ids[1]) < blit_at);
        CHECK(position_of(program, on_other.ids[0]) < blit_at);
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_second_read_widens_the_first_barrier(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = imported_image(module, GIR_ACCESS_FRAGMENT_SAMPLED);
    const GirValueId first = transient_image(module, 1);
    const GirValueId blit = gir_blit(module, image, first, GIR_FILTER_LINEAR);
    const GirValueId copy = gir_copy_image(module, image, blit);
    const GirValueId again = gir_blit(module, image, copy, GIR_FILTER_LINEAR);

    GirProgram *program = compile(module, again);
    if (program) {
        const Barriers on_image = barriers_of(program, image);
        CHECK(on_image.len == 1);
        CHECK(is_mip0(
            program,
            on_image.ids[0],
            image,
            GIR_ACCESS_FRAGMENT_SAMPLED,
            GIR_ACCESS_BLIT_READ | GIR_ACCESS_COPY_READ,
            false
        ));
        CHECK(position_of(program, on_image.ids[0]) < position_of(program, blit));
        CHECK(position_of(program, blit) < position_of(program, copy));
        CHECK(position_of(program, copy) < position_of(program, again));
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_export_does_not_widen(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = imported_image(module, GIR_ACCESS_FRAGMENT_SAMPLED);
    const GirValueId target = transient_image(module, 1);
    const GirValueId blit = gir_blit(module, image, target, GIR_FILTER_LINEAR);
    const GirValueId exported =
        gir_export_to(module, image, GIR_ACCESS_COPY_READ, GIR_DOMAIN_COMPUTE);

    const GirValueId roots[] = {blit, exported};
    GirProgram *program = compile_with(module, GIR_NULLPTR, 2, roots);
    if (program) {
        const Barriers on_image = barriers_of(program, image);
        CHECK(on_image.len == 2);
        CHECK(is_mip0(
            program,
            on_image.ids[0],
            image,
            GIR_ACCESS_FRAGMENT_SAMPLED,
            GIR_ACCESS_BLIT_READ,
            false
        ));
        CHECK(is_mip0(
            program,
            on_image.ids[1],
            image,
            GIR_ACCESS_FRAGMENT_SAMPLED | GIR_ACCESS_BLIT_READ,
            GIR_ACCESS_COPY_READ,
            false
        ));
        CHECK(position_of(program, on_image.ids[1]) + 1 == position_of(program, exported));
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_covered_read_adds_nothing(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = imported_image(module, GIR_ACCESS_MEMORY_READ);
    const GirValueId target = transient_image(module, 1);
    const GirValueId blit = gir_blit(module, image, target, GIR_FILTER_LINEAR);
    const GirValueId copy = gir_copy_image(module, image, blit);

    GirProgram *program = compile(module, copy);
    if (program) {
        CHECK(barriers_of(program, image).len == 0);

        const Barriers on_dst = barriers_of(program, target);
        CHECK(on_dst.len == 2);
        const GirValueId *at = on_dst.ids;
        CHECK(is_mip0(program, at[0], target, GIR_ACCESS_NONE, GIR_ACCESS_BLIT_WRITE, true));
        CHECK(is_mip0(program, at[1], target, GIR_ACCESS_BLIT_WRITE, GIR_ACCESS_COPY_WRITE, false));
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_covered_read_of_the_same_access(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = imported_image(module, GIR_ACCESS_NONE);
    const GirValueId target = transient_image(module, 1);
    const GirValueId written = clear(module, image);
    const GirValueId first = gir_blit(module, written, target, GIR_FILTER_LINEAR);
    const GirValueId second = gir_blit(module, image, first, GIR_FILTER_LINEAR);

    GirProgram *program = compile(module, second);
    if (program) {
        const Barriers on_image = barriers_of(program, image);
        CHECK(on_image.len == 2);
        CHECK(is_mip0(program, on_image.ids[0], image, GIR_ACCESS_NONE, GIR_ACCESS_CLEAR, true));
        CHECK(
            is_mip0(program, on_image.ids[1], image, GIR_ACCESS_CLEAR, GIR_ACCESS_BLIT_READ, false)
        );
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_imported_image_without_an_access_is_undefined(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = imported_image(module, GIR_ACCESS_NONE);
    const GirValueId held = imported_image(module, GIR_ACCESS_FRAGMENT_SAMPLED);
    const GirValueId first = clear(module, image);
    const GirValueId second = clear(module, held);

    const GirValueId roots[] = {first, second};
    GirProgram *program = compile_with(module, GIR_NULLPTR, 2, roots);
    if (program) {
        const Barriers on_image = barriers_of(program, image);
        CHECK(on_image.len == 1);
        CHECK(is_mip0(program, on_image.ids[0], image, GIR_ACCESS_NONE, GIR_ACCESS_CLEAR, true));

        const Barriers on_held = barriers_of(program, held);
        CHECK(on_held.len == 1);
        CHECK(is_mip0(
            program,
            on_held.ids[0],
            held,
            GIR_ACCESS_FRAGMENT_SAMPLED,
            GIR_ACCESS_CLEAR,
            false
        ));
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_mip_views_carry_their_own_range(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = transient_image(module, 4);
    const GirValueId first = clear(module, gir_mip(module, image, 1));
    const GirValueId second = clear(module, gir_mip(module, first, 2));

    GirProgram *program = compile(module, second);
    if (program) {
        const Barriers on_image = barriers_of(program, image);
        CHECK(on_image.len == 1);
        CHECK(is_barrier(
            program,
            on_image.ids[0],
            image,
            (GirSubresource){1, 2, 0, 1},
            GIR_ACCESS_NONE,
            GIR_ACCESS_CLEAR,
            true
        ));
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_whole_access_merges_equal_mips(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = transient_image(module, 2);
    const GirValueId target = transient_image(module, 1);
    const GirValueId first = clear(module, gir_mip(module, image, 0));
    const GirValueId second = clear(module, gir_mip(module, first, 1));
    const GirValueId copy = gir_copy_image(module, gir_whole(module, second), target);

    GirProgram *program = compile(module, copy);
    if (program) {
        const Barriers on_image = barriers_of(program, image);
        CHECK(on_image.len == 2);
        if (on_image.len == 2) {
            CHECK(is_barrier(
                program,
                on_image.ids[0],
                image,
                (GirSubresource){0, 2, 0, 1},
                GIR_ACCESS_NONE,
                GIR_ACCESS_CLEAR,
                true
            ));
            CHECK(is_barrier(
                program,
                on_image.ids[1],
                image,
                (GirSubresource){0, 2, 0, 1},
                GIR_ACCESS_CLEAR,
                GIR_ACCESS_COPY_READ,
                false
            ));
        }

        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_generated_mips_wait_per_level(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = transient_image(module, 3);
    const GirValueId target = transient_image(module, 1);
    const GirValueId cleared = clear(module, image);
    const GirValueId generated = gir_generate_mips(module, cleared, 0, 3);
    const GirValueId copied = gir_copy_image(module, generated, target);

    GirProgram *program = compile(module, copied);
    if (program) {
        const Barriers on_image = barriers_of(program, image);
        CHECK(on_image.len == 7);
        if (on_image.len == 7) {
            const GirSubresource all = {0, 3, 0, 1};
            const GirSubresource head = {0, 2, 0, 1};
            const GirAccess cl = GIR_ACCESS_CLEAR;
            const GirAccess rd = GIR_ACCESS_BLIT_READ;
            const GirAccess wr = GIR_ACCESS_BLIT_WRITE;
            const GirValueId *ids = on_image.ids;
            CHECK(is_barrier(program, ids[0], image, all, GIR_ACCESS_NONE, cl, true));
            CHECK(is_barrier(program, ids[1], image, mip_range(0), cl, rd, false));
            CHECK(is_barrier(program, ids[2], image, mip_range(1), cl, wr, false));
            CHECK(is_barrier(program, ids[3], image, mip_range(1), wr, rd, false));
            CHECK(is_barrier(program, ids[4], image, mip_range(2), cl, wr, false));
            CHECK(is_barrier(program, ids[5], image, mip_range(2), wr, GIR_ACCESS_COPY_READ, false));
            CHECK(is_barrier(program, ids[6], image, head, rd, GIR_ACCESS_COPY_READ, false));
        }

        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_transient_buffer_first_use_has_no_barrier(void) {
    GirModule *module = gir_module_new();
    const GirValueId buffer = transient_buffer(module);
    const GirValueId filled = fill(module, buffer);

    GirProgram *program = compile(module, filled);
    if (program) {
        CHECK(barriers_of(program, GIR_INVALID_VALUE).len == 0);
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_fill_then_copy_read(void) {
    GirModule *module = gir_module_new();
    const GirValueId buffer = transient_buffer(module);
    const GirValueId target = transient_buffer(module);
    const GirValueId filled = fill(module, buffer);
    const GirValueId copy = gir_copy_buffer(module, filled, target, GIR_NULLPTR);
    const GirValueId refilled = fill(module, copy);

    GirProgram *program = compile(module, refilled);
    if (program) {
        const Barriers on_src = barriers_of(program, buffer);
        CHECK(on_src.len == 1);
        CHECK(
            is_whole(program, on_src.ids[0], buffer, GIR_ACCESS_CLEAR, GIR_ACCESS_COPY_READ, false)
        );
        CHECK(position_of(program, on_src.ids[0]) + 1 == position_of(program, copy));

        const Barriers on_dst = barriers_of(program, target);
        CHECK(on_dst.len == 1);
        CHECK(
            is_whole(program, on_dst.ids[0], target, GIR_ACCESS_COPY_WRITE, GIR_ACCESS_CLEAR, false)
        );
        CHECK(position_of(program, on_dst.ids[0]) + 1 == position_of(program, refilled));
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_imported_buffer_starts_at_its_access(void) {
    GirModule *module = gir_module_new();
    const GirValueId uploaded = imported_buffer(module, GIR_ACCESS_HOST_WRITE);
    const GirValueId resting = imported_buffer(module, GIR_ACCESS_MEMORY_READ);
    const GirValueId target = transient_buffer(module);
    const GirValueId first = gir_copy_buffer(module, uploaded, target, GIR_NULLPTR);
    const GirValueId second = gir_copy_buffer(module, resting, first, GIR_NULLPTR);

    GirProgram *program = compile(module, second);
    if (program) {
        const Barriers on_uploaded = barriers_of(program, uploaded);
        CHECK(on_uploaded.len == 1);
        CHECK(is_whole(
            program,
            on_uploaded.ids[0],
            uploaded,
            GIR_ACCESS_HOST_WRITE,
            GIR_ACCESS_COPY_READ,
            false
        ));
        CHECK(barriers_of(program, resting).len == 0);
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_unknown_buffer_root_starts_at_host_write(void) {
    GirModule *module = gir_module_new();
    const GirValueId source = transient_buffer(module);
    const GirValueId target = transient_buffer(module);
    const GirValueId copy = gir_copy_buffer(module, source, target, GIR_NULLPTR);

    GirProgram *program = compile(module, copy);
    if (program) {
        CHECK(barriers_of(program, GIR_INVALID_VALUE).len == 0);

        GirValueId without_constructs[MAX_BARRIERS];
        usize without_constructs_len = 0;
        for (usize i = 0; i < program->instructions_len; ++i) {
            const GirValueId id = program->instructions[i];
            if (gir_program_get(program, id)->kind != GIR_IR_CONSTRUCT_BUFFER) {
                without_constructs[without_constructs_len++] = id;
            }
        }

        GirProgram unknown = {
            .arena = ARENA_ALLOC(),
            .instructions = without_constructs,
            .instructions_len = without_constructs_len,
        };
        unknown.ir = push_array(unknown.arena, GirModule, 1);
        *unknown.ir = *program->ir;
        unknown.ir->arena = unknown.arena;
        gir_array_copy(unknown.arena, &unknown.ir->instructions, &program->ir->instructions);
        gir_array_copy(unknown.arena, &unknown.ir->resolutions, &program->ir->resolutions);
        gir_array_copy(
            unknown.arena,
            &unknown.ir->instruction_block,
            &program->ir->instruction_block
        );
        const GirMap batches = {0};
        CHECK(gir_program_sync(&unknown, unknown.ir, &batches));

        const Barriers on_source = barriers_of(&unknown, source);
        CHECK(on_source.len == 1);
        CHECK(is_whole(
            &unknown,
            on_source.ids[0],
            source,
            GIR_ACCESS_HOST_WRITE,
            GIR_ACCESS_COPY_READ,
            false
        ));
        const Barriers on_dst = barriers_of(&unknown, target);
        CHECK(on_dst.len == 1);
        CHECK(is_whole(
            &unknown,
            on_dst.ids[0],
            target,
            GIR_ACCESS_HOST_WRITE,
            GIR_ACCESS_COPY_WRITE,
            false
        ));
        arena_release(unknown.arena);
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_buffer_read_widens_across_a_pass(void) {
    GirModule *module = gir_module_new();
    const GirValueId buffer = transient_buffer(module);
    const GirValueId target = transient_buffer(module);
    const GirValueId filled = fill(module, buffer);
    const GirValueId copy = gir_copy_buffer(module, filled, target, GIR_NULLPTR);
    const GirResourceAccess attachments[] = {{filled, GIR_ACCESS_COMPUTE_READ}};
    GirValueId results[1];
    gir_begin_compute(module, attachments, 1);
    gir_bind_compute_pipeline(module, 0);
    gir_dispatch(module, GIR_COUNT(1), GIR_COUNT(1), GIR_COUNT(1));
    gir_end_compute(module, results);

    const GirValueId roots[] = {copy, results[0]};
    GirProgram *program = compile_with(module, GIR_NULLPTR, 2, roots);
    if (program) {
        const Barriers on_src = barriers_of(program, buffer);
        CHECK(on_src.len == 1);
        CHECK(is_whole(
            program,
            on_src.ids[0],
            buffer,
            GIR_ACCESS_CLEAR,
            GIR_ACCESS_COPY_READ | GIR_ACCESS_COMPUTE_READ,
            false
        ));
        CHECK(
            position_of(program, copy) <
            position_of(program, first_of(program, GIR_IR_BEGIN_COMPUTE))
        );
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_buffer_export_does_not_widen(void) {
    GirModule *module = gir_module_new();
    const GirValueId buffer = transient_buffer(module);
    const GirValueId target = transient_buffer(module);
    const GirValueId filled = fill(module, buffer);
    const GirValueId copy = gir_copy_buffer(module, filled, target, GIR_NULLPTR);
    const GirValueId exported =
        gir_export_to(module, filled, GIR_ACCESS_HOST_READ, GIR_DOMAIN_HOST);

    const GirValueId roots[] = {copy, exported};
    GirProgram *program = compile_with(module, GIR_NULLPTR, 2, roots);
    if (program) {
        const Barriers on_src = barriers_of(program, buffer);
        CHECK(on_src.len == 2);
        const GirValueId *ids = on_src.ids;
        CHECK(is_whole(program, ids[0], buffer, GIR_ACCESS_CLEAR, GIR_ACCESS_COPY_READ, false));
        CHECK(is_whole(program, ids[1], buffer, GIR_ACCESS_COPY_READ, GIR_ACCESS_HOST_READ, false));
        CHECK(position_of(program, ids[1]) + 1 == position_of(program, exported));
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_pass_syncs_descriptor_resources_before_it_begins(void) {
    GirModule *module = gir_module_new();
    const GirValueId sampled = transient_image(module, 1);
    const GirValueId uniforms = transient_buffer(module);
    const GirValueId target = transient_image(module, 1);
    const GirValueId written = clear(module, sampled);
    const GirValueId filled = fill(module, uniforms);
    const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COLOR_RW}};
    GirValueId end;
    gir_begin_rendering(module, attachments, 1);
    gir_bind_graphics_pipeline(module, 0);
    gir_bind_image(module, 0, 0, written);
    gir_bind_buffer(module, 0, 1, filled);
    gir_draw(module, GIR_COUNT(3), GIR_COUNT(1));
    gir_end_rendering(module, &end);

    const Declared declared = sampled_image_and_uniform_buffer();
    const GirPipelineBindings pipelines = declared_pipelines(&declared);
    GirProgram *program = compile_with(module, &pipelines, 1, &end);
    if (program) {
        const GirValueId begin = first_of(program, GIR_IR_BEGIN_RENDERING);
        const usize begin_at = position_of(program, begin);
        const Barriers all = barriers_of(program, GIR_INVALID_VALUE);
        CHECK(all.len == 4);
        CHECK(begin_at >= 3);
        if (all.len == 4 && begin_at >= 3) {
            CHECK(is_mip0(program, all.ids[0], sampled, GIR_ACCESS_NONE, GIR_ACCESS_CLEAR, true));
            CHECK(is_mip0(program, all.ids[1], target, GIR_ACCESS_NONE, GIR_ACCESS_COLOR_RW, true));
            CHECK(is_whole(
                program,
                all.ids[2],
                uniforms,
                GIR_ACCESS_CLEAR,
                GIR_ACCESS_FRAGMENT_UNIFORM_READ,
                false
            ));
            CHECK(program->instructions[begin_at - 1] == all.ids[3]);
            CHECK(is_mip0(
                program,
                all.ids[3],
                sampled,
                GIR_ACCESS_CLEAR,
                GIR_ACCESS_FRAGMENT_SAMPLED,
                false
            ));
            CHECK(position_of(program, all.ids[0]) == position_of(program, all.ids[1]) - 1);
            CHECK(position_of(program, all.ids[1]) == position_of(program, all.ids[2]) - 1);
            CHECK(position_of(program, filled) < position_of(program, all.ids[2]));
            CHECK(position_of(program, all.ids[2]) < position_of(program, written));
        }

        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_declared_and_descriptor_images_share_one_transition(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = transient_image(module, 1);
    const GirResourceAccess attachments[] = {{image, GIR_ACCESS_COLOR_RW}};
    GirValueId end;
    gir_begin_rendering(module, attachments, 1);
    gir_bind_graphics_pipeline(module, 0);
    gir_bind_image(module, 0, 0, image);
    gir_draw(module, GIR_COUNT(3), GIR_COUNT(1));
    gir_end_rendering(module, &end);

    Declared declared = sampled_image_and_uniform_buffer();
    declared.bindings_len = 1;
    const GirPipelineBindings pipelines = declared_pipelines(&declared);
    GirProgram *program = compile_with(module, &pipelines, 1, &end);
    if (program) {
        const Barriers all = barriers_of(program, GIR_INVALID_VALUE);
        CHECK(all.len == 1);
        CHECK(is_mip0(
            program,
            all.ids[0],
            image,
            GIR_ACCESS_NONE,
            GIR_ACCESS_FRAGMENT_SAMPLED | GIR_ACCESS_COLOR_RW,
            true
        ));
        CHECK(
            position_of(program, all.ids[0]) + 1 ==
            position_of(program, first_of(program, GIR_IR_BEGIN_RENDERING))
        );
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_vertex_index_and_indirect_buffers(void) {
    GirModule *module = gir_module_new();
    const GirValueId target = transient_image(module, 1);
    const GirValueId vb = transient_buffer(module);
    const GirValueId ib = transient_buffer(module);
    const GirValueId db = transient_buffer(module);
    const GirValueId nb = transient_buffer(module);
    const GirValueId filled_vb = fill(module, vb);
    const GirValueId filled_ib = fill(module, ib);
    const GirValueId filled_db = fill(module, db);
    const GirValueId filled_nb = fill(module, nb);
    const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COLOR_RW}};
    GirValueId end;
    gir_begin_rendering(module, attachments, 1);
    gir_bind_graphics_pipeline(module, 0);
    gir_bind_vertex_buffer(module, 0, filled_vb, 0);
    gir_bind_index_buffer(module, filled_ib, GIR_INDEX_TYPE_U16, 0);
    gir_draw_indexed_indirect_count(
        module,
        filled_db,
        0,
        filled_nb,
        0,
        GIR_COUNT(4),
        GIR_DRAW_INDEXED_INDIRECT_STRIDE
    );
    gir_end_rendering(module, &end);

    GirProgram *program = compile(module, end);
    if (program) {
        const usize begin_at = position_of(program, first_of(program, GIR_IR_BEGIN_RENDERING));
        const Barriers all = barriers_of(program, GIR_INVALID_VALUE);
        CHECK(all.len == 2);
        CHECK(begin_at >= 2);
        if (all.len == 2 && begin_at >= 2) {
            for (usize i = 0; i < 2; ++i) {
                CHECK(program->instructions[begin_at - 2 + i] == all.ids[i]);
            }

            const GirIR *memory = gir_program_get(program, all.ids[0]);
            CHECK(gir_barrier_is_memory(&memory->barrier));
            CHECK(memory->barrier.src_access == GIR_ACCESS_CLEAR);
            CHECK(
                memory->barrier.dst_access ==
                (GIR_ACCESS_ATTRIBUTE_READ | GIR_ACCESS_INDEX_READ | GIR_ACCESS_INDIRECT_READ)
            );
            CHECK(memory->barrier.domain == GIR_DOMAIN_GRAPHICS);
            CHECK(is_mip0(program, all.ids[1], target, GIR_ACCESS_NONE, GIR_ACCESS_COLOR_RW, true));
        }

        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_indirect_dispatch_reads_before_the_pass(void) {
    GirModule *module = gir_module_new();
    const GirValueId db = transient_buffer(module);
    const GirValueId output = transient_buffer(module);
    const GirValueId filled = fill(module, db);
    const GirResourceAccess attachments[] = {{output, GIR_ACCESS_COMPUTE_WRITE}};
    GirValueId results[1];
    gir_begin_compute(module, attachments, 1);
    gir_bind_compute_pipeline(module, 0);
    gir_dispatch_indirect(module, filled, 0);
    gir_end_compute(module, results);

    GirProgram *program = compile(module, results[0]);
    if (program) {
        const Barriers all = barriers_of(program, GIR_INVALID_VALUE);
        const GirValueId begin = first_of(program, GIR_IR_BEGIN_COMPUTE);
        CHECK(all.len == 1);
        const GirValueId *ids = all.ids;
        CHECK(is_whole(program, ids[0], db, GIR_ACCESS_CLEAR, GIR_ACCESS_INDIRECT_READ, false));
        CHECK(position_of(program, ids[0]) + 1 == position_of(program, begin));
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_load_clear_discards_the_old_contents(void) {
    for (u32 is_load_clear = 0; is_load_clear <= 1; ++is_load_clear) {
        GirModule *module = gir_module_new();
        const GirValueId target = transient_image(module, 2);
        const GirValueId written = clear(module, gir_mip(module, target, 0));
        const GirResourceAccess attachments[] = {{written, GIR_ACCESS_COLOR_RW}};
        GirValueId end;
        gir_begin_rendering(module, attachments, 1);
        gir_bind_graphics_pipeline(module, 0);
        gir_draw(module, GIR_COUNT(3), GIR_COUNT(1));
        gir_end_rendering(module, &end);

        if (is_load_clear) {
            GirAttachmentClear *clears = push_array(module->arena, GirAttachmentClear, 1);
            clears[0] = (GirAttachmentClear){.attachment = target, .color = GIR_INVALID_VALUE};
            for (u32 i = 0; i < module->instructions.len; ++i) {
                GirIR *ir = &module->instructions.data[i];
                if (ir->kind == GIR_IR_BEGIN_RENDERING) {
                    ir->begin_rendering.clears = clears;
                    ir->begin_rendering.clears_len = 1;
                }
            }
        }

        GirProgram *program = compile(module, end);
        if (program) {
            const Barriers all = barriers_of(program, GIR_INVALID_VALUE);
            CHECK(all.len == 2);
            if (all.len == 2) {
                CHECK(is_mip0(
                    program,
                    all.ids[1],
                    target,
                    GIR_ACCESS_CLEAR,
                    GIR_ACCESS_COLOR_RW,
                    is_load_clear != 0
                ));
            }

            gir_program_free(program);
        }

        gir_module_free(module);
    }
}

static void
test_present_transitions_to_present(void) {
    GirModule *module = gir_module_new();
    const GirExternalSwapchain swapchain = {.handle = 3};
    const GirExtent2D extent = {64, 32};
    const GirValueId image =
        gir_acquire_next_image(module, &swapchain, FORMAT, GIR_SAMPLES_1, &extent);
    const GirResourceAccess attachments[] = {{image, GIR_ACCESS_COLOR_RW}};
    GirValueId end;
    gir_begin_rendering(module, attachments, 1);
    gir_bind_graphics_pipeline(module, 0);
    gir_draw(module, GIR_COUNT(3), GIR_COUNT(1));
    gir_end_rendering(module, &end);
    const GirValueId presented = gir_present(module, end);

    GirProgram *program = compile(module, presented);
    if (program) {
        const Barriers all = barriers_of(program, GIR_INVALID_VALUE);
        CHECK(all.len == 2);
        if (all.len == 2) {
            CHECK(is_whole(program, all.ids[0], image, GIR_ACCESS_NONE, GIR_ACCESS_COLOR_RW, true));
            CHECK(
                is_whole(program, all.ids[1], image, GIR_ACCESS_COLOR_RW, GIR_ACCESS_PRESENT, false)
            );
            CHECK(position_of(program, all.ids[1]) + 1 == position_of(program, presented));
            CHECK(
                position_of(program, all.ids[0]) + 1 ==
                position_of(program, first_of(program, GIR_IR_BEGIN_RENDERING))
            );
        }

        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_barriers_sit_in_the_block_of_their_instruction(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = transient_image(module, 1);
    const GirValueId condition = gir_declare_bool_var(module, "condition", true);

    gir_if(module, condition);
    const GirValueId written = clear(module, image);
    gir_else(module, &written, 1);
    GirValueId merged;
    gir_end_if(module, &image, 1, &merged);

    GirProgram *program = compile(module, merged);
    if (program) {
        const Barriers all = barriers_of(program, GIR_INVALID_VALUE);
        CHECK(all.len == 1);
        if (all.len == 1) {
            CHECK(gir_module_block_of(program->ir, written) != 0);
            CHECK(
                gir_module_block_of(program->ir, all.ids[0]) ==
                gir_module_block_of(program->ir, written)
            );
            CHECK(position_of(program, all.ids[0]) + 1 == position_of(program, written));
        }

        gir_program_free(program);
    }

    gir_module_free(module);
}

static GirValueId
branch_in_block(const GirProgram *program, GirLabelId block) {
    for (usize i = 0; i < program->instructions_len; ++i) {
        const GirValueId id = program->instructions[i];
        if (gir_program_get(program, id)->kind == GIR_IR_BRANCH &&
            gir_module_block_of(program->ir, id) == block) {
            return id;
        }
    }

    return GIR_INVALID_VALUE;
}

static void
test_arms_writing_differently_patch_the_later_arm(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = transient_image(module, 1);
    const GirValueId source = transient_image(module, 1);
    const GirValueId sink = transient_image(module, 1);
    const GirValueId condition = gir_declare_bool_var(module, "condition", true);
    const GirAccess blit_write = GIR_ACCESS_BLIT_WRITE;
    const GirAccess blit_read = GIR_ACCESS_BLIT_READ;

    gir_if(module, condition);
    const GirValueId cleared = clear(module, image);
    gir_else(module, &cleared, 1);
    const GirValueId written = gir_blit(module, source, image, GIR_FILTER_LINEAR);
    GirValueId merged;
    gir_end_if(module, &written, 1, &merged);
    const GirValueId read = gir_blit(module, merged, sink, GIR_FILTER_LINEAR);

    GirProgram *program = compile(module, read);
    if (program) {
        const Barriers on_image = barriers_of(program, image);
        CHECK(on_image.len == 4);
        if (on_image.len == 4) {
            CHECK(is_mip0(program, on_image.ids[0], image, GIR_ACCESS_NONE, GIR_ACCESS_CLEAR, true));
            CHECK(is_mip0(program, on_image.ids[1], image, GIR_ACCESS_NONE, blit_write, true));
            CHECK(is_mip0(program, on_image.ids[2], image, blit_write, GIR_ACCESS_CLEAR, false));
            CHECK(is_mip0(program, on_image.ids[3], image, GIR_ACCESS_CLEAR, blit_read, false));

            const GirValueId first_branch = branch_in_block(program, 2);
            const GirValueId second_branch = branch_in_block(program, 3);
            CHECK(first_branch != GIR_INVALID_VALUE && second_branch != GIR_INVALID_VALUE);
            CHECK(position_of(program, on_image.ids[2]) + 1 == position_of(program, second_branch));
            CHECK(position_of(program, written) < position_of(program, on_image.ids[2]));
            CHECK(gir_module_block_of(program->ir, on_image.ids[2]) == 3);
            CHECK(position_of(program, cleared) + 1 == position_of(program, first_branch));
            CHECK(position_of(program, on_image.ids[3]) < position_of(program, read));
        }

        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_untouched_arm_is_discarded_toward_the_written_one(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = transient_image(module, 1);
    const GirValueId sink = transient_image(module, 1);
    const GirValueId condition = gir_declare_bool_var(module, "condition", true);
    const GirAccess blit_read = GIR_ACCESS_BLIT_READ;

    gir_if(module, condition);
    gir_else(module, &image, 1);
    const GirValueId cleared = clear(module, image);
    GirValueId merged;
    gir_end_if(module, &cleared, 1, &merged);
    const GirValueId read = gir_blit(module, merged, sink, GIR_FILTER_LINEAR);

    GirProgram *program = compile(module, read);
    if (program) {
        const Barriers on_image = barriers_of(program, image);
        CHECK(on_image.len == 3);
        if (on_image.len == 3) {
            const GirValueId first_branch = branch_in_block(program, 2);
            CHECK(is_mip0(program, on_image.ids[0], image, GIR_ACCESS_NONE, GIR_ACCESS_CLEAR, true));
            CHECK(position_of(program, on_image.ids[0]) + 1 == position_of(program, first_branch));
            CHECK(gir_module_block_of(program->ir, on_image.ids[0]) == 2);
            CHECK(is_mip0(program, on_image.ids[1], image, GIR_ACCESS_NONE, GIR_ACCESS_CLEAR, true));
            CHECK(position_of(program, on_image.ids[1]) + 1 == position_of(program, cleared));
            CHECK(is_mip0(program, on_image.ids[2], image, GIR_ACCESS_CLEAR, blit_read, false));
        }

        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_arms_sharing_a_read_need_no_patch(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = imported_image(module, GIR_ACCESS_FRAGMENT_SAMPLED);
    const GirValueId first = transient_image(module, 1);
    const GirValueId second = transient_image(module, 1);
    const GirValueId third = transient_image(module, 1);
    const GirValueId fourth = transient_image(module, 1);
    const GirValueId condition = gir_declare_bool_var(module, "condition", true);

    const GirValueId opened = gir_copy_image(module, image, first);
    gir_if(module, condition);
    const GirValueId blit = gir_blit(module, image, second, GIR_FILTER_LINEAR);
    const GirValueId taken[] = {blit, image};
    gir_else(module, taken, 2);
    const GirValueId copy = gir_copy_image(module, image, third);
    const GirValueId skipped[] = {copy, image};
    GirValueId merged[2];
    gir_end_if(module, skipped, 2, merged);
    const GirValueId again = gir_blit(module, merged[1], fourth, GIR_FILTER_LINEAR);

    const GirValueId roots[] = {again, merged[0], opened};
    GirProgram *program = compile_with(module, GIR_NULLPTR, 3, roots);
    if (program) {
        const Barriers on_image = barriers_of(program, image);
        CHECK(on_image.len == 1);
        if (on_image.len == 1) {
            CHECK(is_mip0(
                program,
                on_image.ids[0],
                image,
                GIR_ACCESS_FRAGMENT_SAMPLED,
                GIR_ACCESS_COPY_READ | GIR_ACCESS_BLIT_READ,
                false
            ));
            CHECK(position_of(program, on_image.ids[0]) < position_of(program, opened));
        }

        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_root_dead_after_the_merge_is_not_patched(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = transient_image(module, 1);
    const GirValueId source = transient_image(module, 1);
    const GirValueId condition = gir_declare_bool_var(module, "condition", true);

    gir_if(module, condition);
    const GirValueId cleared = clear(module, image);
    gir_else(module, &cleared, 1);
    const GirValueId written = gir_blit(module, source, image, GIR_FILTER_LINEAR);
    GirValueId merged;
    gir_end_if(module, &written, 1, &merged);

    GirProgram *program = compile(module, merged);
    if (program) {
        CHECK(barriers_of(program, image).len == 2);
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_barrier_from_an_arm_is_not_widened_after_the_merge(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = imported_image(module, GIR_ACCESS_FRAGMENT_SAMPLED);
    const GirValueId first = transient_image(module, 1);
    const GirValueId second = transient_image(module, 1);
    const GirValueId third = transient_image(module, 1);
    const GirValueId condition = gir_declare_bool_var(module, "condition", true);

    gir_if(module, condition);
    const GirValueId taken[] = {gir_blit(module, image, first, GIR_FILTER_LINEAR), image};
    gir_else(module, taken, 2);
    const GirValueId skipped[] = {gir_blit(module, image, second, GIR_FILTER_LINEAR), image};
    GirValueId merged[2];
    gir_end_if(module, skipped, 2, merged);
    const GirValueId copy = gir_copy_image(module, merged[1], third);

    const GirValueId roots[] = {copy, merged[0]};
    GirProgram *program = compile_with(module, GIR_NULLPTR, 2, roots);
    if (program) {
        const Barriers on_image = barriers_of(program, image);
        CHECK(on_image.len == 3);
        if (on_image.len == 3) {
            const GirAccess from = GIR_ACCESS_FRAGMENT_SAMPLED;
            CHECK(is_mip0(program, on_image.ids[0], image, from, GIR_ACCESS_BLIT_READ, false));
            CHECK(is_mip0(program, on_image.ids[1], image, from, GIR_ACCESS_BLIT_READ, false));
            CHECK(is_mip0(
                program,
                on_image.ids[2],
                image,
                from | GIR_ACCESS_BLIT_READ,
                GIR_ACCESS_COPY_READ,
                false
            ));
            CHECK(position_of(program, on_image.ids[2]) > position_of(program, on_image.ids[1]));
            CHECK(position_of(program, on_image.ids[2]) < position_of(program, copy));
        }

        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_barrier_before_the_selection_is_widened_after_the_merge(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = imported_image(module, GIR_ACCESS_FRAGMENT_SAMPLED);
    const GirValueId first = transient_image(module, 1);
    const GirValueId second = transient_image(module, 1);
    const GirValueId condition = gir_declare_bool_var(module, "condition", true);

    const GirValueId opened = gir_copy_image(module, image, first);
    gir_if(module, condition);
    gir_else(module, &image, 1);
    GirValueId merged;
    gir_end_if(module, &image, 1, &merged);
    const GirValueId blit = gir_blit(module, merged, second, GIR_FILTER_LINEAR);

    const GirValueId roots[] = {blit, opened};
    GirProgram *program = compile_with(module, GIR_NULLPTR, 2, roots);
    if (program) {
        const Barriers on_image = barriers_of(program, image);
        CHECK(on_image.len == 1);
        if (on_image.len == 1) {
            CHECK(is_mip0(
                program,
                on_image.ids[0],
                image,
                GIR_ACCESS_FRAGMENT_SAMPLED,
                GIR_ACCESS_COPY_READ | GIR_ACCESS_BLIT_READ,
                false
            ));
            CHECK(position_of(program, on_image.ids[0]) < position_of(program, opened));
        }

        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_nested_selections_patch_each_level(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = transient_image(module, 1);
    const GirValueId source = transient_image(module, 1);
    const GirValueId other = transient_image(module, 1);
    const GirValueId sink = transient_image(module, 1);
    const GirValueId outer_condition = gir_declare_bool_var(module, "outer", true);
    const GirValueId inner_condition = gir_declare_bool_var(module, "inner", false);

    gir_if(module, outer_condition);
    gir_if(module, inner_condition);
    const GirValueId cleared = clear(module, image);
    gir_else(module, &cleared, 1);
    const GirValueId blitted = gir_blit(module, source, image, GIR_FILTER_LINEAR);
    GirValueId inner;
    gir_end_if(module, &blitted, 1, &inner);
    gir_else(module, &inner, 1);
    const GirValueId copied = gir_copy_image(module, other, image);
    GirValueId outer;
    gir_end_if(module, &copied, 1, &outer);
    const GirValueId read = gir_blit(module, outer, sink, GIR_FILTER_LINEAR);

    GirProgram *program = compile(module, read);
    if (program) {
        const Barriers on_image = barriers_of(program, image);
        CHECK(on_image.len == 6);
        if (on_image.len == 6) {
            const GirValueId *ids = on_image.ids;
            CHECK(is_mip0(program, ids[0], image, GIR_ACCESS_NONE, GIR_ACCESS_CLEAR, true));
            CHECK(is_mip0(program, ids[1], image, GIR_ACCESS_NONE, GIR_ACCESS_BLIT_WRITE, true));
            CHECK(is_mip0(program, ids[2], image, GIR_ACCESS_BLIT_WRITE, GIR_ACCESS_CLEAR, false));
            CHECK(is_mip0(program, ids[3], image, GIR_ACCESS_NONE, GIR_ACCESS_COPY_WRITE, true));
            CHECK(is_mip0(program, ids[4], image, GIR_ACCESS_COPY_WRITE, GIR_ACCESS_CLEAR, false));
            CHECK(is_mip0(program, ids[5], image, GIR_ACCESS_CLEAR, GIR_ACCESS_BLIT_READ, false));

            const GirLabelId inner_else = gir_module_block_of(program->ir, blitted);
            const GirLabelId outer_else = gir_module_block_of(program->ir, copied);
            const GirValueId inner_branch = branch_in_block(program, inner_else);
            const GirValueId outer_branch = branch_in_block(program, outer_else);
            CHECK(inner_branch != GIR_INVALID_VALUE && outer_branch != GIR_INVALID_VALUE);
            CHECK(position_of(program, ids[2]) + 1 == position_of(program, inner_branch));
            CHECK(gir_module_block_of(program->ir, ids[2]) == inner_else);
            CHECK(position_of(program, ids[4]) + 1 == position_of(program, outer_branch));
            CHECK(gir_module_block_of(program->ir, ids[4]) == outer_else);
            CHECK(position_of(program, ids[5]) > position_of(program, outer_branch));
            CHECK(position_of(program, ids[5]) < position_of(program, read));
        }

        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_buffer_arms_are_patched_toward_the_join(void) {
    GirModule *module = gir_module_new();
    const GirValueId buffer = imported_buffer(module, GIR_ACCESS_COPY_READ);
    const GirValueId target = transient_buffer(module);
    const GirValueId condition = gir_declare_bool_var(module, "condition", true);

    gir_if(module, condition);
    const GirValueId filled = fill(module, buffer);
    gir_else(module, &filled, 1);
    GirValueId merged;
    gir_end_if(module, &buffer, 1, &merged);
    const GirValueId copy = gir_copy_buffer(module, merged, target, GIR_NULLPTR);

    GirProgram *program = compile(module, copy);
    if (program) {
        const Barriers on_buffer = barriers_of(program, buffer);
        CHECK(on_buffer.len == 3);
        if (on_buffer.len == 3) {
            CHECK(is_whole(
                program,
                on_buffer.ids[0],
                buffer,
                GIR_ACCESS_COPY_READ,
                GIR_ACCESS_CLEAR,
                false
            ));
            CHECK(position_of(program, on_buffer.ids[0]) + 1 == position_of(program, filled));
            CHECK(is_whole(
                program,
                on_buffer.ids[1],
                buffer,
                GIR_ACCESS_COPY_READ,
                GIR_ACCESS_CLEAR,
                false
            ));
            const GirValueId else_branch = branch_in_block(program, 3);
            CHECK(position_of(program, on_buffer.ids[1]) + 1 == position_of(program, else_branch));
            CHECK(gir_module_block_of(program->ir, on_buffer.ids[1]) == 3);
            CHECK(is_whole(
                program,
                on_buffer.ids[2],
                buffer,
                GIR_ACCESS_CLEAR,
                GIR_ACCESS_COPY_READ,
                false
            ));
            CHECK(position_of(program, on_buffer.ids[2]) + 1 == position_of(program, copy));
        }

        gir_program_free(program);
    }

    gir_module_free(module);
}

int
main(void) {
    test_barrier_is_an_ordinary_instruction();
    test_transient_image_first_write();
    test_write_then_read();
    test_second_read_widens_the_first_barrier();
    test_export_does_not_widen();
    test_covered_read_adds_nothing();
    test_covered_read_of_the_same_access();
    test_imported_image_without_an_access_is_undefined();
    test_mip_views_carry_their_own_range();
    test_whole_access_merges_equal_mips();
    test_generated_mips_wait_per_level();
    test_transient_buffer_first_use_has_no_barrier();
    test_fill_then_copy_read();
    test_imported_buffer_starts_at_its_access();
    test_unknown_buffer_root_starts_at_host_write();
    test_buffer_read_widens_across_a_pass();
    test_buffer_export_does_not_widen();
    test_pass_syncs_descriptor_resources_before_it_begins();
    test_declared_and_descriptor_images_share_one_transition();
    test_vertex_index_and_indirect_buffers();
    test_indirect_dispatch_reads_before_the_pass();
    test_load_clear_discards_the_old_contents();
    test_present_transitions_to_present();
    test_barriers_sit_in_the_block_of_their_instruction();
    test_arms_writing_differently_patch_the_later_arm();
    test_untouched_arm_is_discarded_toward_the_written_one();
    test_arms_sharing_a_read_need_no_patch();
    test_root_dead_after_the_merge_is_not_patched();
    test_barrier_from_an_arm_is_not_widened_after_the_merge();
    test_barrier_before_the_selection_is_widened_after_the_merge();
    test_nested_selections_patch_each_level();
    test_buffer_arms_are_patched_toward_the_join();

    return gir_test_failed;
}
