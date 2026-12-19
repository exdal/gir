#include "compiler/gir_program.h"
#include "ir/gir_access.h"
#include "ir/gir_module.h"
#include "ir/gir_ssa.h"

#include "test.h"
#include "test_view.h"
#include <string.h>

#define FORMAT       GIR_FORMAT_RGBA8_SRGB
#define DEPTH_FORMAT GIR_FORMAT_D32_FLOAT
#define MAX_IDS      64

static GirImageInfo
image_info(u32 mip_levels, u32 array_layers, GirFormat format) {
    return (GirImageInfo){
        .extent = {64, 32, 1},
        .format = format,
        .image_type = GIR_IMAGE_TYPE_2D,
        .mip_levels = mip_levels,
        .array_layers = array_layers,
        .samples = GIR_SAMPLES_1,
        .location = GIR_MEMORY_LOCATION_GPU_ONLY,
    };
}

static GirValueId
transient_image(GirModule *module) {
    const GirImageInfo info = image_info(1, 1, FORMAT);

    return gir_ssa_transient_image(module, &info);
}

static GirValueId
transient_buffer(GirModule *module) {
    return gir_ssa_transient_buffer(module, &(GirBufferInfo){.size = 256});
}

static GirValueId
imported_buffer(GirModule *module, GirAccess access) {
    const GirBuffer buffer = {.external = {.handle = 1}, .size = 256};

    return gir_ssa_import_buffer(module, &buffer, access);
}

static GirValueId
clear(GirModule *module, GirValueId image) {
    const GirClearValue black = {.color_f32 = {0.0f, 0.0f, 0.0f, 1.0f}};

    return gir_ssa_clear(module, image, &black);
}

static GirProgram *
compile_all(GirModule *module, usize roots_len, const GirValueId *roots) {
    GirProgram *program = gir_module_compile_roots(module, GIR_NULLPTR, roots_len, roots);
    CHECK(program != GIR_NULLPTR);

    return program;
}

static GirProgram *
compile(GirModule *module, GirValueId root) {
    return compile_all(module, 1, &root);
}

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
count_kind(const GirModule *module, const GirProgram *program, GirIRKind kind) {
    const GirProgramView view = view_of(module, program);
    usize count = 0;
    for (usize i = 0; i < program->instructions_len; i++) {
        count += gir_program_view_get(&view, program->instructions[i])->kind == kind;
    }

    return count;
}

static GirValueId
first_of(const GirModule *module, const GirProgram *program, GirIRKind kind) {
    const GirProgramView view = view_of(module, program);
    for (usize i = 0; i < program->instructions_len; i++) {
        if (gir_program_view_get(&view, program->instructions[i])->kind == kind) {
            return program->instructions[i];
        }
    }

    return GIR_INVALID_VALUE;
}

typedef struct Barriers Barriers;
struct Barriers {
    GirValueId ids[MAX_IDS];
    usize len;
};

// every barrier for GIR_INVALID_VALUE, else only those of the resource's root
static Barriers
barriers_of(const GirModule *module, const GirProgram *program, GirValueId resource) {
    const GirProgramView view = view_of(module, program);
    Barriers found = {0};
    for (usize i = 0; i < program->instructions_len; i++) {
        const GirValueId id = program->instructions[i];
        const GirIR *ir = gir_program_view_get(&view, id);
        if (ir->kind != GIR_IR_BARRIER) {
            continue;
        }

        const GIR_BOOL is_wanted =
            resource == GIR_INVALID_VALUE || ir->barrier.resource == resource;
        if (is_wanted && found.len < MAX_IDS) {
            found.ids[found.len++] = id;
        }
    }

    return found;
}

static usize
count_memory_barriers(const GirModule *module, const GirProgram *program) {
    const GirProgramView view = view_of(module, program);
    usize count = 0;
    for (usize i = 0; i < program->instructions_len; i++) {
        const GirIR *ir = gir_program_view_get(&view, program->instructions[i]);
        count += ir->kind == GIR_IR_BARRIER && gir_barrier_is_memory(&ir->barrier);
    }

    return count;
}

static GirValueId
first_memory_barrier(const GirModule *module, const GirProgram *program) {
    const GirProgramView view = view_of(module, program);
    for (usize i = 0; i < program->instructions_len; i++) {
        const GirIR *ir = gir_program_view_get(&view, program->instructions[i]);
        if (ir->kind == GIR_IR_BARRIER && gir_barrier_is_memory(&ir->barrier)) {
            return program->instructions[i];
        }
    }

    return GIR_INVALID_VALUE;
}

static usize
runs_between(const GirModule *module, const GirProgram *program, usize lo, usize hi) {
    const GirProgramView view = view_of(module, program);
    usize runs = 0;
    GIR_BOOL is_open = false;
    for (usize i = lo + 1; i < hi; i++) {
        const GIR_BOOL is_barrier =
            gir_program_view_get(&view, program->instructions[i])->kind == GIR_IR_BARRIER;
        runs += is_barrier && !is_open;
        is_open = is_barrier;
    }

    return runs;
}

static GirValueId
draw_into(GirModule *module, GirValueId target) {
    const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COLOR_RW}};
    GirValueId end;
    gir_ssa_begin_rendering(module, attachments, 1);
    gir_bind_graphics_pipeline(module, 0);
    gir_draw(module, 3, 1);
    gir_ssa_end_rendering(module, &end);

    return end;
}

static GirValueId
write_pass(GirModule *module, GirValueId target, GirValueId *begin) {
    const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COMPUTE_WRITE}};
    GirValueId results[1];
    gir_ssa_begin_compute(module, attachments, 1);
    *begin = module->pass.begin;
    gir_bind_compute_pipeline(module, 0);
    gir_dispatch(module, 1, 1, 1);
    gir_ssa_end_compute(module, results);

    return results[0];
}

static GirValueId
chain_pass(GirModule *module, GirValueId source, GirValueId target, GirValueId *begin) {
    const GirResourceAccess attachments[] = {
        {source, GIR_ACCESS_COMPUTE_SAMPLED},
        {target, GIR_ACCESS_COMPUTE_WRITE},
    };
    GirValueId results[2];
    gir_ssa_begin_compute(module, attachments, 2);
    *begin = module->pass.begin;
    gir_bind_compute_pipeline(module, 0);
    gir_dispatch(module, 1, 1, 1);
    gir_ssa_end_compute(module, results);

    return results[1];
}

static usize
min_of(usize a, usize b) {
    return a < b ? a : b;
}

static usize
max_of(usize a, usize b) {
    return a > b ? a : b;
}

static void
test_clears_gather_their_barriers(void) {
    GirModule *module = gir_module_new();
    const GirValueId output = transient_image(module);
    GirValueId cleared[3];
    for (usize i = 0; i < 3; i++) {
        cleared[i] = clear(module, transient_image(module));
    }

    const GirResourceAccess attachments[] = {
        {output, GIR_ACCESS_COLOR_RW},
        {cleared[0], GIR_ACCESS_FRAGMENT_SAMPLED},
        {cleared[1], GIR_ACCESS_FRAGMENT_SAMPLED},
        {cleared[2], GIR_ACCESS_FRAGMENT_SAMPLED},
    };
    GirValueId results[4];
    gir_ssa_begin_rendering(module, attachments, 4);
    gir_bind_graphics_pipeline(module, 0);
    gir_draw(module, 3, 1);
    gir_ssa_end_rendering(module, results);

    GirProgram *program = compile(module, results[0]);
    if (program) {
        CHECK(position_of(program, cleared[1]) == position_of(program, cleared[0]) + 1);
        CHECK(position_of(program, cleared[2]) == position_of(program, cleared[0]) + 2);

        const usize first_clear = position_of(program, cleared[0]);
        const Barriers all = barriers_of(module, program, GIR_INVALID_VALUE);
        CHECK(all.len == 7);
        CHECK(first_clear >= 4);
        if (all.len == 7 && first_clear >= 4) {
            for (usize i = 0; i < 4; i++) {
                CHECK(position_of(program, all.ids[i]) == first_clear - 4 + i);
            }

            const usize begin_at =
                position_of(program, first_of(module, program, GIR_IR_BEGIN_RENDERING));
            for (usize i = 4; i < 7; i++) {
                CHECK(position_of(program, all.ids[i]) == begin_at - 7 + i);
            }
        }

        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_barrier_does_not_climb_above_a_pass(void) {
    GirModule *module = gir_module_new();
    const GirValueId first = transient_image(module);
    const GirValueId second = transient_image(module);
    const GirValueId drawn = draw_into(module, first);
    const GirResourceAccess attachments[] = {
        {second, GIR_ACCESS_COLOR_RW},
        {drawn, GIR_ACCESS_COLOR_RW},
    };
    GirValueId results[2];
    gir_ssa_begin_rendering(module, attachments, 2);
    gir_bind_graphics_pipeline(module, 0);
    gir_draw(module, 3, 1);
    gir_ssa_end_rendering(module, results);

    GirProgram *program = compile(module, results[1]);
    if (program) {
        const usize first_end =
            position_of(program, first_of(module, program, GIR_IR_END_RENDERING));
        const Barriers on_second = barriers_of(module, program, second);
        CHECK(on_second.len == 1);
        if (on_second.len == 1) {
            CHECK(position_of(program, on_second.ids[0]) > first_end);
        }

        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_buffer_barrier_does_not_climb_above_its_own_use(void) {
    GirModule *module = gir_module_new();
    const GirValueId staging = imported_buffer(module, GIR_ACCESS_HOST_WRITE);
    const GirValueId vertices = transient_buffer(module);
    const GirValueId target = transient_image(module);
    const GirValueId copied = gir_ssa_copy_buffer(module, staging, vertices, GIR_NULLPTR);
    const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COLOR_RW}};
    GirValueId end;
    gir_ssa_begin_rendering(module, attachments, 1);
    gir_bind_graphics_pipeline(module, 0);
    gir_ssa_bind_vertex_buffer(module, 0, copied, 0);
    gir_draw(module, 3, 1);
    gir_ssa_end_rendering(module, &end);

    GirProgram *program = compile(module, end);
    if (program) {
        const usize copy_at = position_of(program, copied);
        const usize begin_at =
            position_of(program, first_of(module, program, GIR_IR_BEGIN_RENDERING));
        const Barriers on_staging = barriers_of(module, program, staging);
        const Barriers on_vertices = barriers_of(module, program, vertices);
        CHECK(on_staging.len == 1 && on_vertices.len == 1);
        if (on_staging.len == 1 && on_vertices.len == 1) {
            CHECK(position_of(program, on_staging.ids[0]) < copy_at);
            CHECK(position_of(program, on_vertices.ids[0]) > copy_at);
            CHECK(position_of(program, on_vertices.ids[0]) < begin_at);
        }

        CHECK(count_memory_barriers(module, program) == 0);
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_unrelated_buffer_barriers_fold_into_one_memory_barrier(void) {
    GirModule *module = gir_module_new();
    const GirValueId staging = imported_buffer(module, GIR_ACCESS_HOST_WRITE);
    const GirValueId vertices = imported_buffer(module, GIR_ACCESS_HOST_WRITE);
    const GirValueId target = transient_image(module);
    const GirValueId copied = gir_ssa_copy_buffer_to_image(module, staging, target);
    const GirResourceAccess attachments[] = {{copied, GIR_ACCESS_COLOR_RW}};
    GirValueId end;
    gir_ssa_begin_rendering(module, attachments, 1);
    gir_bind_graphics_pipeline(module, 0);
    gir_ssa_bind_vertex_buffer(module, 0, vertices, 0);
    gir_draw(module, 3, 1);
    gir_ssa_end_rendering(module, &end);

    GirProgram *program = compile(module, end);
    if (program) {
        CHECK(count_memory_barriers(module, program) == 1);
        CHECK(barriers_of(module, program, staging).len == 0);
        CHECK(barriers_of(module, program, vertices).len == 0);

        const GirValueId memory = first_memory_barrier(module, program);
        if (memory != GIR_INVALID_VALUE) {
            const GirBarrier *barrier = &program_get(module, program, memory)->barrier;
            CHECK(position_of(program, memory) < position_of(program, copied));
            CHECK(barrier->src_access == GIR_ACCESS_HOST_WRITE);
            CHECK(barrier->dst_access == (GIR_ACCESS_COPY_READ | GIR_ACCESS_ATTRIBUTE_READ));
            CHECK(gir_subresource_is_whole(barrier->range));
            CHECK(!barrier->is_discard);
            CHECK(barrier->src_owner == GIR_DOMAIN_NONE && barrier->dst_owner == GIR_DOMAIN_NONE);
            CHECK(barrier->domain == GIR_DOMAIN_GRAPHICS);
        }

        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_barriers_sharing_a_source_merge_their_destinations(void) {
    for (u32 is_mixed = 0; is_mixed <= 1; is_mixed++) {
        GirModule *module = gir_module_new();
        const GirValueId target = transient_image(module);
        const GirValueId vertices = imported_buffer(module, GIR_ACCESS_HOST_WRITE);
        const GirValueId indices =
            imported_buffer(module, is_mixed ? GIR_ACCESS_COPY_WRITE : GIR_ACCESS_HOST_WRITE);
        const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COLOR_RW}};
        GirValueId end;
        gir_ssa_begin_rendering(module, attachments, 1);
        gir_bind_graphics_pipeline(module, 0);
        gir_ssa_bind_vertex_buffer(module, 0, vertices, 0);
        gir_ssa_bind_index_buffer(module, indices, GIR_INDEX_TYPE_U32, 0);
        gir_draw_indexed(module, 3, 1);
        gir_ssa_end_rendering(module, &end);

        GirProgram *program = compile(module, end);
        if (program) {
            CHECK(count_memory_barriers(module, program) == 1);
            const GirValueId memory = first_memory_barrier(module, program);
            if (memory != GIR_INVALID_VALUE) {
                const GirBarrier *barrier = &program_get(module, program, memory)->barrier;
                const GirAccess src = is_mixed ? GIR_ACCESS_HOST_WRITE | GIR_ACCESS_COPY_WRITE
                                               : GIR_ACCESS_HOST_WRITE;
                CHECK(barrier->src_access == src);
                CHECK(barrier->dst_access == (GIR_ACCESS_ATTRIBUTE_READ | GIR_ACCESS_INDEX_READ));
            }

            gir_program_free(program);
        }

        gir_module_free(module);
    }
}

static void
test_a_pass_between_barriers_keeps_them_separate(void) {
    GirModule *module = gir_module_new();
    const GirValueId first = transient_buffer(module);
    const GirValueId second = transient_buffer(module);
    const GirResourceAccess both[] = {
        {first, GIR_ACCESS_COMPUTE_WRITE},
        {second, GIR_ACCESS_COMPUTE_WRITE},
    };
    GirValueId written[2];
    gir_ssa_begin_compute(module, both, 2);
    gir_bind_compute_pipeline(module, 0);
    gir_dispatch(module, 1, 1, 1);
    gir_ssa_end_compute(module, written);

    GirValueId rewritten_begin;
    const GirValueId rewritten = write_pass(module, written[0], &rewritten_begin);
    const GirResourceAccess reads[] = {
        {written[1], GIR_ACCESS_COMPUTE_READ},
        {rewritten, GIR_ACCESS_COMPUTE_READ},
    };
    GirValueId end[2];
    gir_ssa_begin_compute(module, reads, 2);
    gir_bind_compute_pipeline(module, 0);
    gir_dispatch(module, 1, 1, 1);
    gir_ssa_end_compute(module, end);

    GirProgram *program = compile(module, end[0]);
    if (program) {
        CHECK(count_memory_barriers(module, program) == 1);
        CHECK(barriers_of(module, program, GIR_INVALID_VALUE).len == 2);
        const GirValueId memory = first_memory_barrier(module, program);
        CHECK(position_of(program, memory) > position_of(program, rewritten_begin));
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_folded_color_clear_becomes_a_load_op(void) {
    GirModule *module = gir_module_new();
    const GirValueId target = transient_image(module);
    const GirValueId end = draw_into(module, clear(module, target));

    GirProgram *program = compile(module, end);
    if (program) {
        CHECK(count_kind(module, program, GIR_IR_CLEAR) == 0);
        CHECK(count_kind(module, program, GIR_IR_BEGIN_RENDERING) == 1);
        const GirBeginRendering *begin =
            &program_get(module, program, first_of(module, program, GIR_IR_BEGIN_RENDERING))
                 ->begin_rendering;
        CHECK(begin->clears_len == 1);
        CHECK(begin->attachments_len == 1 && begin->attachments[0].resource == target);
        if (begin->clears_len == 1) {
            CHECK(begin->clears[0].attachment == target);
            CHECK(begin->clears[0].color.color_f32[3] == 1.0f);
        }

        const Barriers all = barriers_of(module, program, GIR_INVALID_VALUE);
        CHECK(all.len == 1);
        if (all.len == 1) {
            const GirBarrier *barrier = &program_get(module, program, all.ids[0])->barrier;
            CHECK(barrier->resource == target);
            CHECK(barrier->src_access == GIR_ACCESS_NONE);
            CHECK(barrier->dst_access == GIR_ACCESS_COLOR_RW);
            CHECK(barrier->is_discard);
        }

        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_folded_depth_clear_still_waits_on_the_previous_writer(void) {
    GirModule *module = gir_module_new();
    const GirValueId color = transient_image(module);
    const GirImage image = {
        .external = {.handle = 7, .view = 8},
        .extent = {64, 32, 1},
        .format = DEPTH_FORMAT,
        .samples = GIR_SAMPLES_1,
        .image_type = GIR_IMAGE_TYPE_2D,
        .view_type = GIR_IMAGE_VIEW_TYPE_2D,
        .usage = GIR_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT,
        .level_count = 1,
        .layer_count = 1,
    };
    const GirValueId depth = gir_ssa_import_image(module, &image, GIR_ACCESS_DEPTH_STENCIL_RW);
    const GirClearValue far = {.depth_stencil = {.depth = 1.0f}};
    const GirValueId cleared = gir_ssa_clear(module, depth, &far);
    const GirResourceAccess attachments[] = {
        {color, GIR_ACCESS_COLOR_RW},
        {cleared, GIR_ACCESS_DEPTH_STENCIL_RW},
    };
    GirValueId results[2];
    gir_ssa_begin_rendering(module, attachments, 2);
    gir_bind_graphics_pipeline(module, 0);
    gir_draw(module, 3, 1);
    gir_ssa_end_rendering(module, results);

    GirProgram *program = compile(module, results[0]);
    if (program) {
        CHECK(count_kind(module, program, GIR_IR_CLEAR) == 0);
        const Barriers on_depth = barriers_of(module, program, depth);
        CHECK(on_depth.len == 1);
        if (on_depth.len == 1) {
            const GirBarrier *barrier = &program_get(module, program, on_depth.ids[0])->barrier;
            CHECK(barrier->src_access == GIR_ACCESS_DEPTH_STENCIL_RW);
            CHECK(barrier->dst_access == GIR_ACCESS_DEPTH_STENCIL_RW);
            CHECK(barrier->is_discard);
        }

        gir_program_free(program);
    }

    gir_module_free(module);
}

// a load op clears just the mip a view renders to, unless the view reads the image as another format
static void
test_a_clear_of_one_mip_folds_unless_reformatted(void) {
    for (u32 is_reformatted = 0; is_reformatted <= 1; is_reformatted++) {
        GirModule *module = gir_module_new();
        const GirImageInfo info = image_info(3, 1, FORMAT);
        const GirValueId target = gir_ssa_transient_image(module, &info);
        const GirSubresource range = gir_subresource_mip(1);
        const GirFormat format = is_reformatted ? GIR_FORMAT_RGBA8_UNORM : GIR_FORMAT_UNDEFINED;
        const GirValueId mip =
            gir_ssa_view(module, target, &range, format, GIR_IMAGE_VIEW_TYPE_AUTO);
        const GirValueId end = draw_into(module, clear(module, mip));

        GirProgram *program = compile(module, end);
        if (program) {
            CHECK(count_kind(module, program, GIR_IR_CLEAR) == (is_reformatted ? 1u : 0u));
            const GirBeginRendering *begin =
                &program_get(module, program, first_of(module, program, GIR_IR_BEGIN_RENDERING))
                     ->begin_rendering;
            CHECK(begin->clears_len == (is_reformatted ? 0u : 1u));
            gir_program_free(program);
        }

        gir_module_free(module);
    }
}

static void
test_clear_read_by_a_non_rendering_user_stays_a_transfer_command(void) {
    GirModule *module = gir_module_new();
    const GirValueId target = transient_image(module);
    const GirValueId sink = transient_image(module);
    const GirValueId cleared = clear(module, target);
    const GirValueId copied = gir_ssa_copy_image(module, cleared, sink);
    const GirValueId drawn = draw_into(module, cleared);
    const GirValueId roots[] = {copied, drawn};

    GirProgram *program = compile_all(module, 2, roots);
    if (program) {
        CHECK(count_kind(module, program, GIR_IR_CLEAR) == 1);
        const GirBeginRendering *begin =
            &program_get(module, program, first_of(module, program, GIR_IR_BEGIN_RENDERING))
                 ->begin_rendering;
        CHECK(begin->clears_len == 0);
        gir_program_free(program);
    }

    gir_module_free(module);
}

enum Coverage {
    COVERAGE_STENCIL,
    COVERAGE_PARTIAL_AREA,
    COVERAGE_MIPS,
    COVERAGE_LAYERS,
};
typedef enum Coverage Coverage;

static void
test_clears_covering_more_than_the_pass_keep_their_transfer(void) {
    const Coverage scenarios[] = {
        COVERAGE_STENCIL,
        COVERAGE_PARTIAL_AREA,
        COVERAGE_MIPS,
        COVERAGE_LAYERS,
    };
    for (usize i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++) {
        const Coverage scenario = scenarios[i];
        GirModule *module = gir_module_new();
        const GirFormat format =
            scenario == COVERAGE_STENCIL ? GIR_FORMAT_D24_PLUS_S8_UINT : FORMAT;
        const GirImageInfo info = image_info(
            scenario == COVERAGE_MIPS ? 3 : 1,
            scenario == COVERAGE_LAYERS ? 4 : 1,
            format
        );
        const GirValueId target = gir_ssa_transient_image(module, &info);
        const GirValueId cleared =
            scenario == COVERAGE_STENCIL
                ? gir_ssa_clear(module, target, &(GirClearValue){.depth_stencil = {.depth = 1.0f}})
                : clear(module, target);
        const GirAccess access =
            scenario == COVERAGE_STENCIL ? GIR_ACCESS_DEPTH_STENCIL_RW : GIR_ACCESS_COLOR_RW;
        const GirResourceAccess attachments[] = {{cleared, access}};
        const GirExtent2D half = {32, 16};
        const GirExtent2D full = {64, 32};
        gir_ssa_begin_rendering_area(
            module,
            attachments,
            1,
            scenario == COVERAGE_PARTIAL_AREA ? &half : &full,
            1,
            0
        );
        gir_bind_graphics_pipeline(module, 0);
        gir_draw(module, 3, 1);
        GirValueId end;
        gir_ssa_end_rendering(module, &end);

        GirProgram *program = compile(module, end);
        if (program) {
            CHECK(count_kind(module, program, GIR_IR_CLEAR) == 1);
            const GirBeginRendering *begin =
                &program_get(module, program, first_of(module, program, GIR_IR_BEGIN_RENDERING))
                     ->begin_rendering;
            CHECK(begin->clears_len == 0);
            gir_program_free(program);
        }

        gir_module_free(module);
    }
}

typedef struct Manual Manual;
struct Manual {
    Arena *arena;
    GirProgram program;
};

static Manual
manual_program(const GirValueId *ids, usize len) {
    Manual manual = {.arena = ARENA_ALLOC()};
    GirValueId *copied = push_array_no_zero(manual.arena, GirValueId, len);
    memcpy(copied, ids, len * sizeof(*ids));
    manual.program = (GirProgram){
        .arena = manual.arena,
        .instructions = copied,
        .instructions_len = len,
    };

    return manual;
}

static GirValueId
emit_barrier(
    GirModule *module, GirValueId resource, GirSubresource range, GirAccess src, GirAccess dst,
    GirDomainFlag domain
) {
    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_BARRIER,
            .barrier = {
                .resource = resource,
                .range = range,
                .src_access = src,
                .dst_access = dst,
                .domain = domain,
            },
        }
    );
}

static GirValueId
emit_buffer_barrier(
    GirModule *module, GirValueId buffer, GirAccess src, GirAccess dst, GirDomainFlag domain
) {
    return emit_barrier(module, buffer, gir_subresource_whole(), src, dst, domain);
}

static GirSubresource
mip_range(u32 level) {
    return (
        GirSubresource
    ){.base_level = level, .level_count = 1, .base_layer = 0, .layer_count = 1};
}

static GIR_BOOL
has_ids(const Manual *manual, const GirValueId *ids, usize len) {
    if (manual->program.instructions_len != len) {
        return false;
    }

    for (usize i = 0; i < len; i++) {
        if (manual->program.instructions[i] != ids[i]) {
            return false;
        }
    }

    return true;
}

static void
test_ownership_transfer_barrier_does_not_move(void) {
    GirModule *module = gir_module_new();
    const GirValueId first = transient_buffer(module);
    const GirValueId second = transient_buffer(module);
    const GirValueId third = transient_buffer(module);
    const GirValueId filled = gir_ssa_fill_buffer(module, first, 0, 0, GIR_WHOLE_SIZE);
    const GirValueId held = emit_buffer_barrier(
        module,
        second,
        GIR_ACCESS_CLEAR,
        GIR_ACCESS_COPY_READ,
        GIR_DOMAIN_GRAPHICS
    );
    const GirValueId refilled = gir_ssa_fill_buffer(module, second, 0, 0, GIR_WHOLE_SIZE);
    const GirValueId transfer = emit_buffer_barrier(
        module,
        third,
        GIR_ACCESS_CLEAR,
        GIR_ACCESS_COPY_READ,
        GIR_DOMAIN_GRAPHICS
    );
    module->instructions.data[transfer].barrier.src_owner = GIR_DOMAIN_COMPUTE;
    module->instructions.data[transfer].barrier.dst_owner = GIR_DOMAIN_GRAPHICS;

    const GirValueId ids[] = {first, second, third, filled, held, refilled, transfer};
    Manual manual = manual_program(ids, 7);
    gir_program_schedule_barriers(&manual.program, module);
    CHECK(has_ids(&manual, ids, 7));
    arena_release(manual.arena);

    gir_module_free(module);
}

static void
test_barrier_climbs_to_join_a_run_of_its_own_domain_only(void) {
    for (u32 is_same_domain = 0; is_same_domain <= 1; is_same_domain++) {
        GirModule *module = gir_module_new();
        const GirValueId first = transient_buffer(module);
        const GirValueId second = transient_buffer(module);
        const GirValueId third = transient_buffer(module);
        const GirValueId start = gir_ssa_fill_buffer(module, first, 0, 0, GIR_WHOLE_SIZE);
        const GirValueId run = emit_buffer_barrier(
            module,
            second,
            GIR_ACCESS_CLEAR,
            GIR_ACCESS_COPY_READ,
            GIR_DOMAIN_GRAPHICS
        );
        const GirValueId use = gir_ssa_fill_buffer(module, second, 0, 0, GIR_WHOLE_SIZE);
        const GirValueId late = emit_buffer_barrier(
            module,
            third,
            GIR_ACCESS_CLEAR,
            GIR_ACCESS_COPY_READ,
            is_same_domain ? GIR_DOMAIN_GRAPHICS : GIR_DOMAIN_COMPUTE
        );

        const GirValueId ids[] = {first, second, third, start, run, use, late};
        const GirValueId joined[] = {first, second, third, start, run, late, use};
        Manual manual = manual_program(ids, 7);
        gir_program_schedule_barriers(&manual.program, module);
        CHECK(has_ids(&manual, is_same_domain ? joined : ids, 7));
        arena_release(manual.arena);

        gir_module_free(module);
    }
}

static void
test_barrier_does_not_join_a_run_holding_an_ownership_transfer(void) {
    GirModule *module = gir_module_new();
    const GirValueId first = transient_buffer(module);
    const GirValueId second = transient_buffer(module);
    const GirValueId third = transient_buffer(module);
    const GirValueId transfer = emit_buffer_barrier(
        module,
        second,
        GIR_ACCESS_CLEAR,
        GIR_ACCESS_COPY_READ,
        GIR_DOMAIN_GRAPHICS
    );
    module->instructions.data[transfer].barrier.dst_owner = GIR_DOMAIN_GRAPHICS;
    const GirValueId use = gir_ssa_fill_buffer(module, second, 0, 0, GIR_WHOLE_SIZE);
    const GirValueId late = emit_buffer_barrier(
        module,
        third,
        GIR_ACCESS_CLEAR,
        GIR_ACCESS_COPY_READ,
        GIR_DOMAIN_GRAPHICS
    );
    (void)first;

    const GirValueId ids[] = {first, second, third, transfer, use, late};
    Manual manual = manual_program(ids, 6);
    gir_program_schedule_barriers(&manual.program, module);
    CHECK(has_ids(&manual, ids, 6));
    arena_release(manual.arena);

    gir_module_free(module);
}

static void
test_fold_combines_a_run_into_the_first_barrier(void) {
    GirModule *module = gir_module_new();
    const GirValueId first = transient_buffer(module);
    const GirValueId second = transient_buffer(module);
    const GirValueId image = transient_image(module);
    const GirValueId x = emit_buffer_barrier(
        module,
        first,
        GIR_ACCESS_CLEAR,
        GIR_ACCESS_COPY_READ,
        GIR_DOMAIN_GRAPHICS
    );
    const GirValueId transition = emit_barrier(
        module,
        image,
        mip_range(0),
        GIR_ACCESS_NONE,
        GIR_ACCESS_COLOR_RW,
        GIR_DOMAIN_GRAPHICS
    );
    const GirValueId y = emit_buffer_barrier(
        module,
        second,
        GIR_ACCESS_COPY_WRITE,
        GIR_ACCESS_ATTRIBUTE_READ,
        GIR_DOMAIN_GRAPHICS
    );

    const GirValueId ids[] = {first, second, image, x, transition, y};
    Manual manual = manual_program(ids, 6);
    gir_program_fold_barriers(&manual.program, module);
    const GirValueId folded[] = {first, second, image, x, transition};
    CHECK(has_ids(&manual, folded, 5));

    const GirBarrier *memory = &gir_module_get(module, x)->barrier;
    CHECK(gir_barrier_is_memory(memory));
    CHECK(gir_subresource_is_whole(memory->range));
    CHECK(memory->src_access == (GIR_ACCESS_CLEAR | GIR_ACCESS_COPY_WRITE));
    CHECK(memory->dst_access == (GIR_ACCESS_COPY_READ | GIR_ACCESS_ATTRIBUTE_READ));
    CHECK(!gir_barrier_is_memory(&gir_module_get(module, transition)->barrier));
    arena_release(manual.arena);

    gir_module_free(module);
}

static void
test_fold_keeps_barriers_of_different_domains_apart(void) {
    GirModule *module = gir_module_new();
    const GirValueId first = transient_buffer(module);
    const GirValueId second = transient_buffer(module);
    const GirValueId x = emit_buffer_barrier(
        module,
        first,
        GIR_ACCESS_CLEAR,
        GIR_ACCESS_COPY_READ,
        GIR_DOMAIN_GRAPHICS
    );
    const GirValueId y = emit_buffer_barrier(
        module,
        second,
        GIR_ACCESS_CLEAR,
        GIR_ACCESS_COPY_READ,
        GIR_DOMAIN_COMPUTE
    );

    const GirValueId ids[] = {first, second, x, y};
    Manual manual = manual_program(ids, 4);
    gir_program_fold_barriers(&manual.program, module);
    CHECK(has_ids(&manual, ids, 4));
    CHECK(!gir_barrier_is_memory(&gir_module_get(module, x)->barrier));
    CHECK(!gir_barrier_is_memory(&gir_module_get(module, y)->barrier));
    arena_release(manual.arena);

    gir_module_free(module);
}

static void
test_fold_run_is_closed_by_a_command(void) {
    GirModule *module = gir_module_new();
    const GirValueId first = transient_buffer(module);
    const GirValueId second = transient_buffer(module);
    const GirValueId x = emit_buffer_barrier(
        module,
        first,
        GIR_ACCESS_CLEAR,
        GIR_ACCESS_COPY_READ,
        GIR_DOMAIN_GRAPHICS
    );
    const GirValueId between = gir_ssa_fill_buffer(module, first, 0, 0, GIR_WHOLE_SIZE);
    const GirValueId y = emit_buffer_barrier(
        module,
        second,
        GIR_ACCESS_CLEAR,
        GIR_ACCESS_COPY_READ,
        GIR_DOMAIN_GRAPHICS
    );

    const GirValueId ids[] = {first, second, x, between, y};
    Manual manual = manual_program(ids, 5);
    gir_program_fold_barriers(&manual.program, module);
    CHECK(has_ids(&manual, ids, 5));
    CHECK(!gir_barrier_is_memory(&gir_module_get(module, x)->barrier));
    CHECK(!gir_barrier_is_memory(&gir_module_get(module, y)->barrier));
    arena_release(manual.arena);

    gir_module_free(module);
}

static void
test_fold_leaves_a_single_barrier_and_barriers_that_cannot_fold(void) {
    GirModule *module = gir_module_new();
    const GirValueId first = transient_buffer(module);
    const GirValueId second = transient_buffer(module);
    const GirValueId third = transient_buffer(module);
    const GirValueId single = emit_buffer_barrier(
        module,
        first,
        GIR_ACCESS_CLEAR,
        GIR_ACCESS_COPY_READ,
        GIR_DOMAIN_GRAPHICS
    );
    const GirValueId use = gir_ssa_fill_buffer(module, first, 0, 0, GIR_WHOLE_SIZE);
    const GirValueId discarded = emit_buffer_barrier(
        module,
        second,
        GIR_ACCESS_NONE,
        GIR_ACCESS_COPY_READ,
        GIR_DOMAIN_GRAPHICS
    );
    module->instructions.data[discarded].barrier.is_discard = true;
    const GirValueId owned = emit_buffer_barrier(
        module,
        third,
        GIR_ACCESS_CLEAR,
        GIR_ACCESS_COPY_READ,
        GIR_DOMAIN_GRAPHICS
    );
    module->instructions.data[owned].barrier.dst_owner = GIR_DOMAIN_GRAPHICS;

    const GirValueId ids[] = {first, second, third, single, use, discarded, owned};
    Manual manual = manual_program(ids, 7);
    gir_program_fold_barriers(&manual.program, module);
    CHECK(has_ids(&manual, ids, 7));
    for (usize i = 3; i < 7; i++) {
        if (module->instructions.data[ids[i]].kind == GIR_IR_BARRIER) {
            CHECK(!gir_barrier_is_memory(&module->instructions.data[ids[i]].barrier));
        }
    }

    arena_release(manual.arena);

    gir_module_free(module);
}

static void
test_neighbouring_ranges_and_duplicates_fold_inside_the_run(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = transient_image(module);
    GirValueId ids[MAX_IDS] = {image};
    usize len = 1;
    const u32 levels[] = {0, 0, 2, 1, 1, 0};
    for (usize i = 0; i < sizeof(levels) / sizeof(levels[0]); i++) {
        ids[len++] = emit_barrier(
            module,
            image,
            mip_range(levels[i]),
            GIR_ACCESS_NONE,
            GIR_ACCESS_COMPUTE_WRITE,
            GIR_DOMAIN_GRAPHICS
        );
    }

    Manual manual = manual_program(ids, len);
    gir_program_normalize_barriers(&manual.program, module);
    CHECK(manual.program.instructions_len == 2);
    if (manual.program.instructions_len == 2) {
        const GirBarrier *barrier =
            &gir_module_get(module, manual.program.instructions[1])->barrier;
        CHECK(barrier->resource == image);
        CHECK(gir_subresource_equal(barrier->range, (GirSubresource){0, 3, 0, 1}));
    }

    arena_release(manual.arena);

    gir_module_free(module);
}

static void
test_barriers_that_differ_in_more_than_range_are_not_merged(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = transient_image(module);
    const GirValueId plain = emit_barrier(
        module,
        image,
        mip_range(0),
        GIR_ACCESS_NONE,
        GIR_ACCESS_COMPUTE_WRITE,
        GIR_DOMAIN_GRAPHICS
    );
    const GirValueId discarded = emit_barrier(
        module,
        image,
        mip_range(1),
        GIR_ACCESS_NONE,
        GIR_ACCESS_COMPUTE_WRITE,
        GIR_DOMAIN_GRAPHICS
    );
    module->instructions.data[discarded].barrier.is_discard = true;
    const GirValueId owned = emit_barrier(
        module,
        image,
        mip_range(2),
        GIR_ACCESS_NONE,
        GIR_ACCESS_COMPUTE_WRITE,
        GIR_DOMAIN_GRAPHICS
    );
    module->instructions.data[owned].barrier.src_owner = GIR_DOMAIN_COMPUTE;
    const GirValueId other_domain = emit_barrier(
        module,
        image,
        mip_range(3),
        GIR_ACCESS_NONE,
        GIR_ACCESS_COMPUTE_WRITE,
        GIR_DOMAIN_COMPUTE
    );

    const GirValueId ids[] = {image, plain, discarded, owned, other_domain};
    Manual manual = manual_program(ids, 5);
    gir_program_normalize_barriers(&manual.program, module);
    CHECK(has_ids(&manual, ids, 5));
    arena_release(manual.arena);

    gir_module_free(module);
}

static void
test_overlapping_transitions_stay_ordered(void) {
    for (u32 is_whole = 0; is_whole <= 1; is_whole++) {
        GirModule *module = gir_module_new();
        const GirValueId image = transient_image(module);
        const GirSubresource range = is_whole ? gir_subresource_whole() : mip_range(0);
        const GirValueId first = emit_barrier(
            module,
            image,
            range,
            GIR_ACCESS_COMPUTE_WRITE,
            GIR_ACCESS_COMPUTE_WRITE,
            GIR_DOMAIN_GRAPHICS
        );
        const GirValueId second = emit_barrier(
            module,
            image,
            mip_range(0),
            GIR_ACCESS_COMPUTE_WRITE,
            GIR_ACCESS_COMPUTE_SAMPLED,
            GIR_DOMAIN_GRAPHICS
        );
        const GirValueId third = emit_barrier(
            module,
            image,
            mip_range(0),
            GIR_ACCESS_COMPUTE_WRITE,
            GIR_ACCESS_COMPUTE_WRITE,
            GIR_DOMAIN_GRAPHICS
        );

        const GirValueId ids[] = {image, first, second, third};
        Manual manual = manual_program(ids, 4);
        gir_program_normalize_barriers(&manual.program, module);
        CHECK(has_ids(&manual, ids, 4));
        arena_release(manual.arena);

        gir_module_free(module);
    }
}

static void
test_memory_barriers_precede_consecutive_resource_barriers(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = transient_image(module);
    const GirValueId first = emit_barrier(
        module,
        image,
        (GirSubresource){0, GIR_REMAINING, 0, 1},
        GIR_ACCESS_COMPUTE_WRITE,
        GIR_ACCESS_COMPUTE_READ,
        GIR_DOMAIN_GRAPHICS
    );
    const GirValueId memory = emit_barrier(
        module,
        GIR_INVALID_VALUE,
        gir_subresource_whole(),
        GIR_ACCESS_COMPUTE_WRITE,
        GIR_ACCESS_COMPUTE_WRITE,
        GIR_DOMAIN_GRAPHICS
    );
    const GirValueId second = emit_barrier(
        module,
        image,
        (GirSubresource){0, GIR_REMAINING, 1, 1},
        GIR_ACCESS_COMPUTE_WRITE,
        GIR_ACCESS_COMPUTE_SAMPLED,
        GIR_DOMAIN_GRAPHICS
    );

    const GirValueId ids[] = {image, first, memory, second};
    const GirValueId expected[] = {image, memory, first, second};
    Manual manual = manual_program(ids, 4);
    gir_program_normalize_barriers(&manual.program, module);
    CHECK(has_ids(&manual, expected, 4));
    arena_release(manual.arena);

    gir_module_free(module);
}

static void
test_equal_memory_barriers_dedupe_and_never_merge_ranges(void) {
    GirModule *module = gir_module_new();
    const GirValueId first = emit_barrier(
        module,
        GIR_INVALID_VALUE,
        gir_subresource_whole(),
        GIR_ACCESS_COMPUTE_WRITE,
        GIR_ACCESS_COMPUTE_READ,
        GIR_DOMAIN_GRAPHICS
    );
    const GirValueId duplicate = emit_barrier(
        module,
        GIR_INVALID_VALUE,
        gir_subresource_whole(),
        GIR_ACCESS_COMPUTE_WRITE,
        GIR_ACCESS_COMPUTE_READ,
        GIR_DOMAIN_GRAPHICS
    );
    const GirValueId other_access = emit_barrier(
        module,
        GIR_INVALID_VALUE,
        gir_subresource_whole(),
        GIR_ACCESS_COMPUTE_WRITE,
        GIR_ACCESS_COPY_READ,
        GIR_DOMAIN_GRAPHICS
    );
    const GirValueId other_domain = emit_barrier(
        module,
        GIR_INVALID_VALUE,
        gir_subresource_whole(),
        GIR_ACCESS_COMPUTE_WRITE,
        GIR_ACCESS_COMPUTE_READ,
        GIR_DOMAIN_COMPUTE
    );
    (void)duplicate;

    const GirValueId ids[] = {first, duplicate, other_access, other_domain};
    const GirValueId expected[] = {first, other_access, other_domain};
    Manual manual = manual_program(ids, 4);
    gir_program_normalize_barriers(&manual.program, module);
    CHECK(has_ids(&manual, expected, 3));
    arena_release(manual.arena);

    gir_module_free(module);
}

static void
test_independent_chains_gather_their_barriers_per_batch(void) {
    GirModule *module = gir_module_new();
    GirValueId a1, a2, b1, b2;
    const GirValueId a = write_pass(module, transient_image(module), &a1);
    const GirValueId a_end = chain_pass(module, a, transient_image(module), &a2);
    const GirValueId b = write_pass(module, transient_image(module), &b1);
    const GirValueId b_end = chain_pass(module, b, transient_image(module), &b2);

    const GirValueId roots[] = {a_end, b_end};
    GirProgram *program = compile_all(module, 2, roots);
    if (program) {
        const usize a1_at = position_of(program, a1);
        const usize a2_at = position_of(program, a2);
        const usize b1_at = position_of(program, b1);
        const usize b2_at = position_of(program, b2);
        const usize first_lo = min_of(a1_at, b1_at);
        const usize first_hi = max_of(a1_at, b1_at);
        const usize second_lo = min_of(a2_at, b2_at);
        const usize second_hi = max_of(a2_at, b2_at);
        CHECK(first_hi < second_lo);
        CHECK(runs_between(module, program, first_lo, first_hi) == 0);
        CHECK(runs_between(module, program, first_hi, second_lo) == 1);
        CHECK(runs_between(module, program, second_lo, second_hi) == 0);
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_three_independent_chains_interleave_by_batch(void) {
    enum { CHAINS = 3, STEPS = 3 };
    GirModule *module = gir_module_new();
    GirValueId begins[CHAINS][STEPS];
    GirValueId roots[CHAINS];
    for (usize chain = 0; chain < CHAINS; chain++) {
        GirValueId current = write_pass(module, transient_image(module), &begins[chain][0]);
        for (usize step = 1; step < STEPS; step++) {
            current = chain_pass(module, current, transient_image(module), &begins[chain][step]);
        }

        roots[chain] = current;
    }

    GirProgram *program = compile_all(module, CHAINS, roots);
    if (program) {
        usize lo[STEPS];
        usize hi[STEPS];
        for (usize step = 0; step < STEPS; step++) {
            lo[step] = ~(usize)0;
            hi[step] = 0;
            for (usize chain = 0; chain < CHAINS; chain++) {
                const usize at = position_of(program, begins[chain][step]);
                lo[step] = min_of(lo[step], at);
                hi[step] = max_of(hi[step], at);
            }

            CHECK(runs_between(module, program, lo[step], hi[step]) == 0);
        }

        CHECK(hi[0] < lo[1]);
        CHECK(hi[1] < lo[2]);
        CHECK(runs_between(module, program, lo[0], hi[2]) == 2);
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_a_write_stays_behind_the_pass_that_read_the_image(void) {
    for (u32 is_color = 0; is_color <= 1; is_color++) {
        GirModule *module = gir_module_new();
        GirValueId init, read_begin, other, write_begin;
        const GirValueId image = write_pass(module, transient_image(module), &init);
        const GirResourceAccess reads[] = {{image, GIR_ACCESS_COMPUTE_SAMPLED}};
        GirValueId read[1];
        gir_ssa_begin_compute(module, reads, 1);
        read_begin = module->pass.begin;
        gir_bind_compute_pipeline(module, 0);
        gir_dispatch(module, 1, 1, 1);
        gir_ssa_end_compute(module, read);
        const GirValueId unrelated = write_pass(module, transient_image(module), &other);
        GirValueId written;
        if (is_color) {
            const GirResourceAccess writes[] = {{read[0], GIR_ACCESS_COLOR_WRITE}};
            gir_ssa_begin_rendering(module, writes, 1);
            write_begin = module->pass.begin;
            gir_bind_graphics_pipeline(module, 0);
            gir_draw(module, 3, 1);
            gir_ssa_end_rendering(module, &written);
        } else {
            written = write_pass(module, read[0], &write_begin);
        }

        const GirValueId roots[] = {written, unrelated};
        GirProgram *program = compile_all(module, 2, roots);
        if (program) {
            const usize read_at = position_of(program, read_begin);
            const usize write_at = position_of(program, write_begin);
            CHECK(read_at < write_at);
            CHECK(runs_between(module, program, read_at, write_at) >= 1);
            gir_program_free(program);
        }

        gir_module_free(module);
    }
}

static void
test_buffer_and_image_barriers_of_one_batch_share_a_run(void) {
    GirModule *module = gir_module_new();
    GirValueId a1, a2, b1, b2;
    const GirValueId image = write_pass(module, transient_image(module), &a1);
    const GirValueId buffer = write_pass(module, transient_buffer(module), &b1);
    const GirValueId a_end = chain_pass(module, image, transient_image(module), &a2);
    const GirResourceAccess attachments[] = {
        {buffer, GIR_ACCESS_COMPUTE_READ},
        {transient_image(module), GIR_ACCESS_COMPUTE_WRITE},
    };
    GirValueId results[2];
    gir_ssa_begin_compute(module, attachments, 2);
    b2 = module->pass.begin;
    gir_bind_compute_pipeline(module, 0);
    gir_dispatch(module, 1, 1, 1);
    gir_ssa_end_compute(module, results);

    const GirValueId roots[] = {a_end, results[1]};
    GirProgram *program = compile_all(module, 2, roots);
    if (program) {
        const usize first_hi = max_of(position_of(program, a1), position_of(program, b1));
        const usize second_lo = min_of(position_of(program, a2), position_of(program, b2));
        CHECK(runs_between(module, program, first_hi, second_lo) == 1);

        usize between = 0;
        for (usize i = first_hi + 1; i < second_lo; i++) {
            between +=
                program_get(module, program, program->instructions[i])->kind == GIR_IR_BARRIER;
        }

        CHECK(between >= 2);
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
host_callback(void *user, GirRecorder *recorder) {
    (void)user;
    (void)recorder;
}

static void
test_host_callback_passes_keep_their_relative_order(void) {
    GirModule *module = gir_module_new();
    GirValueId begins[4];
    GirValueId results[2];
    GirValueId previous = GIR_INVALID_VALUE;
    GirValueId chain_end = GIR_INVALID_VALUE;
    GirValueId other_end = GIR_INVALID_VALUE;
    for (usize i = 0; i < 4; i++) {
        const GirValueId target = transient_image(module);
        const GirResourceAccess first[] = {{target, GIR_ACCESS_COMPUTE_WRITE}};
        const GirResourceAccess next[] = {
            {previous, GIR_ACCESS_COMPUTE_SAMPLED},
            {target, GIR_ACCESS_COMPUTE_WRITE},
        };
        const GIR_BOOL is_first = i == 0 || i == 3;
        gir_ssa_begin_compute(module, is_first ? first : next, is_first ? 1 : 2);
        begins[i] = module->pass.begin;
        gir_record(module, host_callback, GIR_NULLPTR, 0);
        gir_ssa_end_compute(module, results);
        previous = results[is_first ? 0 : 1];
        if (i == 2) {
            chain_end = previous;
        }

        if (i == 3) {
            other_end = previous;
        }

        if (i == 2) {
            previous = GIR_INVALID_VALUE;
        }
    }

    const GirValueId roots[] = {chain_end, other_end};
    GirProgram *program = compile_all(module, 2, roots);
    if (program) {
        for (usize i = 1; i < 4; i++) {
            CHECK(position_of(program, begins[i - 1]) < position_of(program, begins[i]));
        }

        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_a_per_mip_chain_keeps_its_order(void) {
    GirModule *module = gir_module_new();
    const GirImageInfo info = image_info(4, 1, FORMAT);
    const GirValueId pyramid = gir_ssa_transient_image(module, &info);
    GirValueId begins[3];
    GirValueId current = pyramid;
    for (u32 level = 1; level < 4; level++) {
        const GirResourceAccess attachments[] = {
            {gir_ssa_mip(module, current, level - 1), GIR_ACCESS_COMPUTE_SAMPLED},
            {gir_ssa_mip(module, current, level), GIR_ACCESS_COMPUTE_WRITE},
        };
        GirValueId results[2];
        gir_ssa_begin_compute(module, attachments, 2);
        begins[level - 1] = module->pass.begin;
        gir_bind_compute_pipeline(module, 0);
        gir_dispatch(module, 1, 1, 1);
        gir_ssa_end_compute(module, results);
        current = results[1];
    }

    const GirValueId exported = gir_ssa_export_to(
        module,
        gir_ssa_whole(module, current),
        GIR_ACCESS_FRAGMENT_SAMPLED,
        GIR_DOMAIN_GRAPHICS
    );
    GirProgram *program = compile(module, exported);
    if (program) {
        for (usize i = 1; i < 3; i++) {
            const usize previous = position_of(program, begins[i - 1]);
            const usize next = position_of(program, begins[i]);
            CHECK(previous < next);
            CHECK(runs_between(module, program, previous, next) >= 1);
        }

        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_barriers_on_an_acquired_image_follow_the_acquire(void) {
    GirModule *module = gir_module_new();
    const GirExternalSwapchain swapchain = {.handle = 3};
    const GirExtent2D extent = {64, 32};
    const GirImage panel_image = {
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
    const GirValueId panel =
        gir_ssa_import_image(module, &panel_image, GIR_ACCESS_FRAGMENT_SAMPLED);
    const GirValueId image =
        gir_ssa_acquire_next_image(module, &swapchain, FORMAT, GIR_SAMPLES_1, &extent);
    const GirResourceAccess attachments[] = {
        {image, GIR_ACCESS_COLOR_RW},
        {panel, GIR_ACCESS_FRAGMENT_SAMPLED},
    };
    GirValueId results[2];
    gir_ssa_begin_rendering(module, attachments, 2);
    gir_bind_graphics_pipeline(module, 0);
    gir_draw(module, 3, 1);
    gir_ssa_end_rendering(module, results);

    GirProgram *program = compile(module, gir_ssa_present(module, results[0]));
    if (program) {
        const usize defined_at = position_of(program, image);
        const Barriers on_image = barriers_of(module, program, image);
        CHECK(defined_at != ~(usize)0);
        CHECK(on_image.len >= 1);
        for (usize i = 0; i < on_image.len; i++) {
            CHECK(position_of(program, on_image.ids[i]) > defined_at);
        }

        gir_program_free(program);
    }

    gir_module_free(module);
}

typedef struct Built Built;
struct Built {
    GirValueId redrawn;
    GirValueId copied;
};

static Built
build_module(GirModule *module) {
    const GirValueId target = transient_image(module);
    const GirValueId sink = transient_image(module);
    const GirValueId vertices = imported_buffer(module, GIR_ACCESS_HOST_WRITE);
    const GirValueId indices = imported_buffer(module, GIR_ACCESS_COPY_WRITE);
    const GirValueId cleared = clear(module, target);

    const GirResourceAccess attachments[] = {{cleared, GIR_ACCESS_COLOR_RW}};
    GirValueId drawn;
    gir_ssa_begin_rendering(module, attachments, 1);
    gir_bind_graphics_pipeline(module, 0);
    gir_ssa_bind_vertex_buffer(module, 0, vertices, 0);
    gir_ssa_bind_index_buffer(module, indices, GIR_INDEX_TYPE_U32, 0);
    gir_draw_indexed(module, 3, 1);
    gir_ssa_end_rendering(module, &drawn);

    const GirValueId redrawn = draw_into(module, drawn);

    return (Built){.redrawn = redrawn, .copied = gir_ssa_copy_image(module, cleared, sink)};
}

// view resolves the values a and b refer to, which the caller has found equal in both
static GIR_BOOL
is_same_ir(const GirProgramView *view, const GirIR *a, const GirIR *b) {
    if (a->kind != b->kind) {
        return false;
    }

    // field by field where padding or bytes past a union's member hold whatever was left there
    switch (a->kind) {
    case GIR_IR_TYPE:
        return a->type.kind == b->type.kind && a->type.format == b->type.format &&
               a->type.samples == b->type.samples;
    case GIR_IR_CONST:
        return a->constant.kind == b->constant.kind && a->constant.access == b->constant.access;
    case GIR_IR_BARRIER:
        return a->barrier.resource == b->barrier.resource &&
               gir_subresource_equal(a->barrier.range, b->barrier.range) &&
               a->barrier.src_access == b->barrier.src_access &&
               a->barrier.dst_access == b->barrier.dst_access &&
               a->barrier.is_discard == b->barrier.is_discard &&
               a->barrier.domain == b->barrier.domain &&
               a->barrier.src_owner == b->barrier.src_owner &&
               a->barrier.dst_owner == b->barrier.dst_owner;
    case GIR_IR_QUEUE_SYNC:
        return a->queue_sync.src == b->queue_sync.src && a->queue_sync.dst == b->queue_sync.dst &&
               a->queue_sync.dst_access == b->queue_sync.dst_access;
    case GIR_IR_BEGIN_RENDERING: {
        const GirBeginRendering *x = &a->begin_rendering;
        const GirBeginRendering *y = &b->begin_rendering;
        if (x->attachments_len != y->attachments_len || x->clears_len != y->clears_len ||
            x->has_render_area != y->has_render_area ||
            x->render_area.width != y->render_area.width ||
            x->render_area.height != y->render_area.height || x->layer_count != y->layer_count) {
            return false;
        }

        for (u32 i = 0; i < x->attachments_len; i++) {
            if (x->attachments[i].resource != y->attachments[i].resource ||
                x->attachments[i].access != y->attachments[i].access) {
                return false;
            }
        }

        for (u32 i = 0; i < x->clears_len; i++) {
            if (x->clears[i].attachment != y->clears[i].attachment ||
                memcmp(&x->clears[i].color, &y->clears[i].color, sizeof(x->clears[i].color)) != 0) {
                return false;
            }
        }

        return true;
    }
    case GIR_IR_ARRAY: {
        if (a->array.ty != b->array.ty || a->array.elements_len != b->array.elements_len) {
            return false;
        }

        for (u32 i = 0; i < a->array.elements_len; i++) {
            if (a->array.elements[i] != b->array.elements[i]) {
                return false;
            }
        }

        return true;
    }
    case GIR_IR_BIND_VERTEX_BUFFERS: {
        // offsets live in each module's arena, so their contents are what must match
        const GirBindVertexBuffers *x = &a->bind_vertex_buffers;
        const GirBindVertexBuffers *y = &b->bind_vertex_buffers;
        const GirIR *buffers = gir_program_view_get(view, x->buffers);
        if (x->pass != y->pass || x->first_binding != y->first_binding ||
            x->buffers != y->buffers) {
            return false;
        }

        return memcmp(x->offsets, y->offsets, sizeof(u64) * buffers->array.elements_len) == 0;
    }
    case GIR_IR_DRAW:
        return a->draw.pass == b->draw.pass && a->draw.vertex_count == b->draw.vertex_count &&
               a->draw.instance_count == b->draw.instance_count &&
               a->draw.context.pipeline == b->draw.context.pipeline;
    case GIR_IR_DRAW_INDEXED:
        return a->draw_indexed.pass == b->draw_indexed.pass &&
               a->draw_indexed.index_count == b->draw_indexed.index_count &&
               a->draw_indexed.instance_count == b->draw_indexed.instance_count &&
               a->draw_indexed.context.pipeline == b->draw_indexed.context.pipeline;
    case GIR_IR_CONSTRUCT_IMAGE:
        return a->construct_image.is_concurrent == b->construct_image.is_concurrent &&
               a->construct_image.extent.width == b->construct_image.extent.width &&
               a->construct_image.extent.height == b->construct_image.extent.height &&
               a->construct_image.extent.depth == b->construct_image.extent.depth &&
               a->construct_image.format == b->construct_image.format;
    case GIR_IR_PASS_RESULT:
        return a->pass_result.completion == b->pass_result.completion &&
               a->pass_result.resource == b->pass_result.resource;
    case GIR_IR_CLEAR:
        return a->clear.attachment == b->clear.attachment &&
               memcmp(&a->clear.color, &b->clear.color, sizeof(a->clear.color)) == 0;
    default: return memcmp(a, b, sizeof(*a)) == 0;
    }
}

static GIR_BOOL
is_same_program(
    const GirModule *a_module, const GirProgram *a, const GirModule *b_module, const GirProgram *b
) {
    const GirProgramView a_view = view_of(a_module, a);
    const GirProgramView b_view = view_of(b_module, b);
    if (a->instructions_len != b->instructions_len || a_view.len != b_view.len) {
        return false;
    }

    for (usize i = 0; i < a->instructions_len; i++) {
        const GirIR *x = gir_program_view_get(&a_view, a->instructions[i]);
        const GirIR *y = gir_program_view_get(&b_view, b->instructions[i]);
        if (a->instructions[i] != b->instructions[i] || !is_same_ir(&a_view, x, y)) {
            return false;
        }
    }

    return true;
}

static void
test_compile_leaves_the_module_untouched(void) {
    GirModule *module = gir_module_new();
    const Built built = build_module(module);
    const GirValueId roots[] = {built.redrawn, built.copied};

    Arena *scratch = ARENA_ALLOC();
    const u32 len = module->instructions.len;
    GirIR *snapshot = push_array_no_zero(scratch, GirIR, len);
    memcpy(snapshot, module->instructions.data, len * sizeof(*snapshot));
    GirResourceResolution *resolutions = push_array_no_zero(scratch, GirResourceResolution, len);
    memcpy(resolutions, module->resolutions.data, len * sizeof(*resolutions));
    u32 renderings = 0;
    GirAttachment attachments[2];
    for (u32 i = 0; i < len; i++) {
        if (snapshot[i].kind == GIR_IR_BEGIN_RENDERING && renderings < 2) {
            attachments[renderings++] = snapshot[i].begin_rendering.attachments[0];
        }
    }

    for (u32 pass = 0; pass < 2; pass++) {
        GirProgram *program = compile_all(module, pass == 0 ? 1 : 2, roots);
        if (program) {
            // what compile added is the program's own, the module keeps its instructions
            CHECK(program->module_len == len);
            CHECK(program->own_len > 0);
            gir_program_free(program);
        }

        CHECK(module->instructions.len == len);
        CHECK(module->resolutions.len == len);
        CHECK(memcmp(snapshot, module->instructions.data, len * sizeof(*snapshot)) == 0);
        CHECK(memcmp(resolutions, module->resolutions.data, len * sizeof(*resolutions)) == 0);
        u32 seen = 0;
        for (u32 i = 0; i < len; i++) {
            const GirIR *ir = gir_module_get(module, i);
            if (ir->kind == GIR_IR_BEGIN_RENDERING && seen < renderings) {
                CHECK(ir->begin_rendering.clears_len == 0);
                CHECK(ir->begin_rendering.attachments[0].resource == attachments[seen].resource);
                seen++;
            }

            CHECK(ir->kind != GIR_IR_BARRIER && ir->kind != GIR_IR_QUEUE_SYNC);
            CHECK(ir->kind != GIR_IR_CONSTRUCT_IMAGE || !ir->construct_image.is_concurrent);
        }
    }

    arena_release(scratch);
    gir_module_free(module);
}

static void
test_compiling_twice_gives_the_same_program(void) {
    GirModule *module = gir_module_new();
    const Built built = build_module(module);
    const GirValueId roots[] = {built.redrawn, built.copied};

    for (u32 count = 1; count <= 2; count++) {
        GirProgram *first = compile_all(module, count, roots);
        GirProgram *second = compile_all(module, count, roots);
        if (first && second) {
            CHECK(is_same_program(module, first, module, second));
            if (count == 1) {
                CHECK(count_kind(module, first, GIR_IR_CLEAR) == 0);
                CHECK(count_memory_barriers(module, first) == 1);
            } else {
                CHECK(count_kind(module, first, GIR_IR_CLEAR) == 1);
            }
        }

        if (first) {
            gir_program_free(first);
        }

        if (second) {
            gir_program_free(second);
        }
    }

    gir_module_free(module);
}

static void
test_compile_does_not_depend_on_earlier_compiles(void) {
    GirModule *reused = gir_module_new();
    const Built first = build_module(reused);
    GirModule *fresh = gir_module_new();
    const Built second = build_module(fresh);
    CHECK(first.redrawn == second.redrawn && first.copied == second.copied);

    const GirValueId roots[] = {first.redrawn, first.copied};
    GirProgram *warmup = compile_all(reused, 1, roots);
    GirProgram *again = compile_all(reused, 2, roots);
    GirProgram *clean = compile_all(fresh, 2, roots);
    if (warmup && again && clean) {
        CHECK(count_kind(reused, warmup, GIR_IR_CLEAR) == 0);
        CHECK(count_kind(reused, again, GIR_IR_CLEAR) == 1);
        CHECK(is_same_program(reused, again, fresh, clean));
    }

    if (warmup) {
        gir_program_free(warmup);
    }

    if (again) {
        gir_program_free(again);
    }

    if (clean) {
        gir_program_free(clean);
    }

    gir_module_free(reused);
    gir_module_free(fresh);
}

int
main(void) {
    test_clears_gather_their_barriers();
    test_barrier_does_not_climb_above_a_pass();
    test_buffer_barrier_does_not_climb_above_its_own_use();
    test_unrelated_buffer_barriers_fold_into_one_memory_barrier();
    test_barriers_sharing_a_source_merge_their_destinations();
    test_a_pass_between_barriers_keeps_them_separate();
    test_folded_color_clear_becomes_a_load_op();
    test_a_clear_of_one_mip_folds_unless_reformatted();
    test_folded_depth_clear_still_waits_on_the_previous_writer();
    test_clear_read_by_a_non_rendering_user_stays_a_transfer_command();
    test_clears_covering_more_than_the_pass_keep_their_transfer();
    test_ownership_transfer_barrier_does_not_move();
    test_barrier_climbs_to_join_a_run_of_its_own_domain_only();
    test_barrier_does_not_join_a_run_holding_an_ownership_transfer();
    test_fold_combines_a_run_into_the_first_barrier();
    test_fold_keeps_barriers_of_different_domains_apart();
    test_fold_run_is_closed_by_a_command();
    test_fold_leaves_a_single_barrier_and_barriers_that_cannot_fold();
    test_neighbouring_ranges_and_duplicates_fold_inside_the_run();
    test_barriers_that_differ_in_more_than_range_are_not_merged();
    test_overlapping_transitions_stay_ordered();
    test_memory_barriers_precede_consecutive_resource_barriers();
    test_equal_memory_barriers_dedupe_and_never_merge_ranges();
    test_independent_chains_gather_their_barriers_per_batch();
    test_three_independent_chains_interleave_by_batch();
    test_a_write_stays_behind_the_pass_that_read_the_image();
    test_buffer_and_image_barriers_of_one_batch_share_a_run();
    test_host_callback_passes_keep_their_relative_order();
    test_a_per_mip_chain_keeps_its_order();
    test_barriers_on_an_acquired_image_follow_the_acquire();
    test_compile_leaves_the_module_untouched();
    test_compiling_twice_gives_the_same_program();
    test_compile_does_not_depend_on_earlier_compiles();

    return gir_test_failed;
}
