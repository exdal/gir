// A plan compiled from one recording has to run on any recording of the same shape exactly as a
// plan compiled from that recording would. The recording driver logs every call with every
// argument, so equal logs mean equal work.

#include "compiler/gir_program.h"
#include "compiler/gir_shape.h"
#include "gir/gir_driver.h"
#include "gir/gir_module.h"
#include "gir/gir_recorder.h"
#include "gir_recording_driver.h"
#include "ir/gir_module.h"

#include "test.h"
#include <string.h>

#define GRAPHICS_PIPELINE 1
#define ASYNC_PIPELINE    2
#define POST_PIPELINE     3

#define COUNT_OF(a) (sizeof(a) / sizeof((a)[0]))

// the values a frame carries that are not part of its structure
typedef struct Payload Payload;
struct Payload {
    u64 imported_handle;
    GirExtent3D imported_extent;
    u64 sampler;
    u64 staging_size;
    u64 storage_size;
    u8 upload[16];
    GirOffset3D region_offset;
    GirExtent3D region_extent;
    GirExtent3D extent;
    GirClearValue clear;
    u32 push[4];
    u32 vertex_count;
    u32 instance_count;
    u32 callback_draws;
    u32 groups[3];
    f32 scale[3];
    u64 swapchain;
    GirExtent2D swapchain_extent;
    const char *name;
};

// what a frame's structure varies in
typedef struct Structure Structure;
struct Structure {
    GIR_BOOL is_area_partial;
    u32 imported_levels;
    u32 region_mip;
    GirDomainFlag async_domain;
    GIR_BOOL is_sampler_null;
};

static const Payload FIRST = {
    .imported_handle = 100,
    .imported_extent = {256, 256, 1},
    .sampler = 7,
    .staging_size = 256,
    .storage_size = 1024,
    .upload = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16},
    .region_offset = {0, 0, 0},
    .region_extent = {16, 16, 1},
    .extent = {64, 32, 1},
    .clear = {.color_f32 = {0.0f, 0.0f, 0.0f, 1.0f}},
    .push = {1, 2, 3, 4},
    .vertex_count = 3,
    .instance_count = 1,
    .callback_draws = 6,
    .groups = {4, 2, 1},
    .scale = {1.0f, 1.0f, 1.0f},
    .swapchain = 40,
    .swapchain_extent = {800, 600},
    .name = "first",
};

static const Payload SECOND = {
    .imported_handle = 200,
    .imported_extent = {512, 512, 1},
    .sampler = 9,
    .staging_size = 4096,
    .storage_size = 2048,
    .upload = {16, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1},
    .region_offset = {8, 4, 0},
    .region_extent = {32, 8, 1},
    .extent = {1920, 1080, 1},
    .clear = {.color_f32 = {1.0f, 0.5f, 0.25f, 0.0f}},
    .push = {9, 8, 7, 6},
    .vertex_count = 36,
    .instance_count = 128,
    .callback_draws = 12,
    .groups = {240, 135, 1},
    .scale = {0.5f, 0.5f, 1.0f},
    .swapchain = 41,
    .swapchain_extent = {1280, 720},
    .name = "second",
};

static const Structure BASE = {
    .imported_levels = 3,
    .region_mip = 1,
    .async_domain = GIR_DOMAIN_COMPUTE,
};

static const GirDescriptorBinding GRAPHICS_BINDINGS[] = {
    {
        .set = 0,
        .binding = 0,
        .type = GIR_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        .count = 1,
        .stages = GIR_SHADER_STAGE_FRAGMENT,
        .access = GIR_ACCESS_FRAGMENT_SAMPLED,
    },
    {
        .set = 0,
        .binding = 1,
        .type = GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        .count = 1,
        .stages = GIR_SHADER_STAGE_FRAGMENT,
        .access = GIR_ACCESS_FRAGMENT_READ,
    },
};

static const GirDescriptorBinding ASYNC_BINDINGS[] = {
    {
        .set = 0,
        .binding = 0,
        .type = GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        .count = 1,
        .stages = GIR_SHADER_STAGE_COMPUTE,
        .access = GIR_ACCESS_COMPUTE_WRITE,
    },
};

static const GirDescriptorBinding *
bindings_of(const void *user, GirPipelineId pipeline, u32 *len) {
    (void)user;
    switch (pipeline) {
    case GRAPHICS_PIPELINE: {
        *len = (u32)COUNT_OF(GRAPHICS_BINDINGS);

        return GRAPHICS_BINDINGS;
    }
    case ASYNC_PIPELINE: {
        *len = (u32)COUNT_OF(ASYNC_BINDINGS);

        return ASYNC_BINDINGS;
    }
    case POST_PIPELINE: {
        *len = 0;

        return ASYNC_BINDINGS;
    }
    default: return GIR_NULLPTR;
    }
}

static GIR_BOOL
bindless_set_of(const void *user, GirPipelineId pipeline, u32 *set) {
    (void)user;
    (void)pipeline;
    (void)set;

    return false;
}

static const GirPipelineBindings PIPELINES = {
    .bindings = bindings_of,
    .bindless_set = bindless_set_of,
};

// the draw count reaches the callback through its copied user bytes
static void
draw_from_user(void *user, GirRecorder *recorder) {
    const u32 *draws = user;
    gir_recorder_draw(recorder, *draws, 1, 0, 0);
}

// Records a frame that exercises every kind of payload: an imported mipped image filled through a
// region copy and sampled, a cleared target the clear folds into, an async compute producer read
// by the rendering pass, a callback, a per-pixel dispatch, and a blit into a presented swapchain
// image. Returns the root.
static GirValueId
record_frame(GirModule *module, const Payload *payload, const Structure *structure) {
    const GirImage imported = {
        .external = {.handle = payload->imported_handle, .view = payload->imported_handle + 1},
        .extent = payload->imported_extent,
        .format = GIR_FORMAT_RGBA8_UNORM,
        .samples = GIR_SAMPLES_1,
        .image_type = GIR_IMAGE_TYPE_2D,
        .view_type = GIR_IMAGE_VIEW_TYPE_2D,
        .usage = GIR_IMAGE_USAGE_SAMPLED | GIR_IMAGE_USAGE_TRANSFER_DST,
        .base_level = 0,
        .level_count = structure->imported_levels,
        .base_layer = 0,
        .layer_count = 1,
    };
    const GirValueId texture = gir_import_image(module, &imported, GIR_ACCESS_FRAGMENT_SAMPLED);
    const GirValueId staging =
        gir_transient_buffer(module, &(GirBufferInfo){.size = payload->staging_size});
    const GirValueId uploaded =
        gir_update_buffer(module, staging, sizeof(payload->upload), payload->upload, 0);
    const GirBufferImageCopy region = {
        .image_offset = payload->region_offset,
        .image_extent = payload->region_extent,
        .mip_level = structure->region_mip,
        .layer_count = 1,
    };
    const GirValueId filled = gir_copy_buffer_to_image_region(module, uploaded, texture, &region);

    const GirValueId storage =
        gir_transient_buffer(module, &(GirBufferInfo){.size = payload->storage_size});
    const GirResourceAccess async_attachments[] = {{storage, GIR_ACCESS_COMPUTE_WRITE}};
    GirValueId produced;
    gir_begin_compute(module, async_attachments, 1);
    gir_with_domain(module, structure->async_domain);
    gir_with_name(module, payload->name);
    gir_bind_compute_pipeline(module, ASYNC_PIPELINE);
    gir_bind_buffer(module, 0, 0, storage);
    gir_dispatch(module, payload->groups[0], payload->groups[1], payload->groups[2]);
    gir_end_compute(module, &produced);

    const GirImageInfo info = {
        .extent = payload->extent,
        .format = GIR_FORMAT_RGBA8_UNORM,
        .image_type = GIR_IMAGE_TYPE_2D,
        .mip_levels = 1,
        .array_layers = 1,
        .samples = GIR_SAMPLES_1,
        .location = GIR_MEMORY_LOCATION_GPU_ONLY,
        .name = payload->name,
    };
    const GirValueId target = gir_transient_image(module, &info);
    const GirValueId cleared = gir_clear(module, target, &payload->clear);
    const GirResourceAccess attachments[] = {
        {cleared, GIR_ACCESS_COLOR_RW},
        {filled, GIR_ACCESS_FRAGMENT_SAMPLED},
        {produced, GIR_ACCESS_FRAGMENT_READ},
    };
    GirExtent2D area = {payload->extent.width, payload->extent.height};
    if (structure->is_area_partial) {
        area.width /= 2;
    }

    const GirExternalSampler sampler = {.handle = structure->is_sampler_null ? 0 : payload->sampler};
    GirValueId rendered[3];
    gir_begin_rendering_area(module, attachments, 3, &area, 1, 0);
    gir_with_name(module, payload->name);
    gir_bind_graphics_pipeline(module, GRAPHICS_PIPELINE);
    gir_push_constant_bytes(module, 0, sizeof(payload->push), payload->push);
    gir_bind_texture(module, 0, 0, filled, &sampler);
    gir_bind_buffer(module, 0, 1, produced);
    gir_draw(module, payload->vertex_count, payload->instance_count);
    gir_record(module, draw_from_user, &payload->callback_draws, sizeof(payload->callback_draws));
    gir_end_rendering(module, rendered);

    const GirResourceAccess post_attachments[] = {{rendered[0], GIR_ACCESS_COMPUTE_RW}};
    GirValueId post;
    gir_begin_compute(module, post_attachments, 1);
    gir_bind_compute_pipeline(module, POST_PIPELINE);
    gir_dispatch_invocations_per_pixel(module, rendered[0], payload->scale);
    gir_end_compute(module, &post);

    const GirExternalSwapchain swapchain = {.handle = payload->swapchain};
    const GirValueId backbuffer = gir_acquire_next_image(
        module,
        &swapchain,
        GIR_FORMAT_BGRA8_UNORM,
        GIR_SAMPLES_1,
        &payload->swapchain_extent
    );
    const GirValueId blitted = gir_blit(module, post, backbuffer, GIR_FILTER_LINEAR);

    return gir_present(module, blitted);
}

static GirShape
shape_of(const Payload *payload, const Structure *structure, Arena *arena) {
    GirModule *module = gir_module_new();
    const GirValueId root = record_frame(module, payload, structure);
    const GirShape shape = gir_module_shape(module, 1, &root, arena);
    gir_module_free(module);

    return shape;
}

static void
test_payload_leaves_the_shape_alone(void) {
    Arena *arena = ARENA_ALLOC();
    const GirShape first = shape_of(&FIRST, &BASE, arena);
    const GirShape second = shape_of(&SECOND, &BASE, arena);
    CHECK(first.len != 0);
    CHECK(gir_shape_equal(&first, &second));
    CHECK(first.hash == second.hash);
    arena_release(arena);
}

static void
test_structure_changes_the_shape(void) {
    Structure partial = BASE;
    partial.is_area_partial = true;
    Structure deeper = BASE;
    deeper.imported_levels = 4;
    Structure lower = BASE;
    lower.region_mip = 2;
    Structure graphics = BASE;
    graphics.async_domain = GIR_DOMAIN_GRAPHICS;
    Structure unsampled = BASE;
    unsampled.is_sampler_null = true;
    const Structure *changes[] = {&partial, &deeper, &lower, &graphics, &unsampled};

    Arena *arena = ARENA_ALLOC();
    const GirShape base = shape_of(&FIRST, &BASE, arena);
    for (u32 i = 0; i < (u32)COUNT_OF(changes); i++) {
        const GirShape changed = shape_of(&FIRST, changes[i], arena);
        if (gir_shape_equal(&base, &changed)) {
            fprintf(stderr, "structure change %u kept the shape\n", i);
            gir_test_failed = 1;
        }
    }

    // the roots are part of the shape too
    GirModule *module = gir_module_new();
    const GirValueId root = record_frame(module, &FIRST, &BASE);
    const GirShape rooted = gir_module_shape(module, 1, &root, arena);
    const GirShape unrooted = gir_module_shape(module, 0, GIR_NULLPTR, arena);
    CHECK(!gir_shape_equal(&rooted, &unrooted));
    gir_module_free(module);
    arena_release(arena);
}

static void
test_plan_runs_on_another_payload(void) {
    GirModule *first = gir_module_new();
    const GirValueId first_root = record_frame(first, &FIRST, &BASE);
    GirProgram *plan = gir_module_compile(first, &PIPELINES, 1, &first_root);
    CHECK(plan != GIR_NULLPTR);
    // the plan keeps nothing of the recording it came from
    gir_module_free(first);

    GirModule *second = gir_module_new();
    const GirValueId second_root = record_frame(second, &SECOND, &BASE);
    CHECK(second_root == first_root);
    GirProgram *fresh = gir_module_compile(second, &PIPELINES, 1, &second_root);
    CHECK(fresh != GIR_NULLPTR);
    if (!plan || !fresh) {
        gir_module_free(second);

        return;
    }

    CHECK(plan->instructions_len == fresh->instructions_len);
    if (plan->instructions_len == fresh->instructions_len) {
        CHECK(
            memcmp(
                plan->instructions,
                fresh->instructions,
                plan->instructions_len * sizeof(*plan->instructions)
            ) == 0
        );
    }

    GirRecordingDriver reused;
    GirRecordingDriver compiled;
    gir_recording_driver_init(&reused);
    gir_recording_driver_init(&compiled);
    CHECK(gir_execute(plan, second, &reused.driver) == GIR_SUCCESS);
    CHECK(gir_execute(fresh, second, &compiled.driver) == GIR_SUCCESS);
    CHECK(gir_recording_logs_equal(
        gir_recording_driver_log(&reused),
        gir_recording_driver_log(&compiled)
    ));

    // the log carries the payload, so running the plan on the first payload again records
    // something else
    GirModule *again = gir_module_new();
    record_frame(again, &FIRST, &BASE);
    GirRecordingDriver original;
    gir_recording_driver_init(&original);
    CHECK(gir_execute(plan, again, &original.driver) == GIR_SUCCESS);
    CHECK(strcmp(gir_recording_driver_log(&original), gir_recording_driver_log(&reused)) != 0);

    gir_recording_driver_free(&original);
    gir_recording_driver_free(&compiled);
    gir_recording_driver_free(&reused);
    gir_module_free(again);
    gir_program_free(fresh);
    gir_program_free(plan);
    gir_module_free(second);
}

static void
test_plan_refuses_a_module_of_another_length(void) {
    GirModule *module = gir_module_new();
    const GirValueId root = record_frame(module, &FIRST, &BASE);
    GirProgram *plan = gir_module_compile(module, &PIPELINES, 1, &root);
    CHECK(plan != GIR_NULLPTR);

    GirModule *longer = gir_module_new();
    record_frame(longer, &FIRST, &BASE);
    gir_transient_buffer(longer, &(GirBufferInfo){.size = 64});
    GirRecordingDriver driver;
    gir_recording_driver_init(&driver);
    if (plan) {
        CHECK(gir_execute(plan, longer, &driver.driver) == GIR_ERROR_INVALID_PROGRAM);
        gir_program_free(plan);
    }

    gir_recording_driver_free(&driver);
    gir_module_free(longer);
    gir_module_free(module);
}

int
main(void) {
    test_payload_leaves_the_shape_alone();
    test_structure_changes_the_shape();
    test_plan_runs_on_another_payload();
    test_plan_refuses_a_module_of_another_length();

    return gir_test_failed;
}
