// the cached plan has to log what compiling the frame afresh logs

#include "base/gir_arena.h"
#include "gir/gir_allocator.h"
#include "gir/gir_context.h"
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
    GIR_BOOL has_fill;
    GirDomainFlag fill_domain;
    GIR_BOOL is_texture_concurrent;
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

// not const: the reflection test changes a binding the way a recreated pipeline would
static GirDescriptorBinding graphics_bindings[] = {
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
        *len = (u32)COUNT_OF(graphics_bindings);

        return graphics_bindings;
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

// exercises every kind of payload
static void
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
        .is_concurrent = structure->is_texture_concurrent,
    };
    const GirValueId texture = gir_import_image(module, &imported, GIR_ACCESS_FRAGMENT_SAMPLED);
    const GirValueId staging =
        gir_transient_buffer(module, &(GirBufferInfo){.size = payload->staging_size});
    gir_update_buffer(module, staging, sizeof(payload->upload), payload->upload, 0);
    if (structure->has_fill) {
        gir_fill_buffer(module, staging, 0, 0, GIR_WHOLE_SIZE);
        gir_with_domain(module, structure->fill_domain);
    }

    const GirBufferImageCopy region = {
        .image_offset = payload->region_offset,
        .image_extent = payload->region_extent,
        .mip_level = structure->region_mip,
        .layer_count = 1,
    };
    gir_copy_buffer_to_image_region(module, staging, texture, &region);

    const GirValueId storage =
        gir_transient_buffer(module, &(GirBufferInfo){.size = payload->storage_size});
    const GirResourceAccess async_attachments[] = {{storage, GIR_ACCESS_COMPUTE_WRITE}};
    gir_begin_compute(module, async_attachments, 1);
    gir_with_domain(module, structure->async_domain);
    gir_with_name(module, payload->name);
    gir_bind_compute_pipeline(module, ASYNC_PIPELINE);
    gir_bind_buffer(module, 0, 0, storage);
    gir_dispatch(module, payload->groups[0], payload->groups[1], payload->groups[2]);
    gir_end_compute(module);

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
    gir_clear(module, target, &payload->clear);
    const GirResourceAccess attachments[] = {
        {target, GIR_ACCESS_COLOR_RW},
        {texture, GIR_ACCESS_FRAGMENT_SAMPLED},
        {storage, GIR_ACCESS_FRAGMENT_READ},
    };
    GirExtent2D area = {payload->extent.width, payload->extent.height};
    if (structure->is_area_partial) {
        area.width /= 2;
    }

    const GirExternalSampler sampler = {.handle = structure->is_sampler_null ? 0 : payload->sampler};
    gir_begin_rendering_area(module, attachments, 3, &area, 1, 0);
    gir_with_name(module, payload->name);
    gir_bind_graphics_pipeline(module, GRAPHICS_PIPELINE);
    gir_push_constant_bytes(module, 0, sizeof(payload->push), payload->push);
    gir_bind_texture(module, 0, 0, texture, &sampler);
    gir_bind_buffer(module, 0, 1, storage);
    gir_draw(module, payload->vertex_count, payload->instance_count);
    gir_record(module, draw_from_user, &payload->callback_draws, sizeof(payload->callback_draws));
    gir_end_rendering(module);

    const GirResourceAccess post_attachments[] = {{target, GIR_ACCESS_COMPUTE_RW}};
    gir_begin_compute(module, post_attachments, 1);
    gir_bind_compute_pipeline(module, POST_PIPELINE);
    gir_dispatch_invocations_per_pixel(module, target, payload->scale);
    gir_end_compute(module);

    const GirExternalSwapchain swapchain = {.handle = payload->swapchain};
    const GirValueId backbuffer = gir_acquire_next_image(
        module,
        &swapchain,
        GIR_FORMAT_BGRA8_UNORM,
        GIR_SAMPLES_1,
        &payload->swapchain_extent
    );
    gir_blit(module, target, backbuffer, GIR_FILTER_LINEAR);
    gir_present(module, backbuffer);
}

static GirContext *
context_new(GirRecordingDriver *recording) {
    gir_recording_driver_init(recording);
    gir_recording_driver_enable_rings(recording);
    recording->driver.pipelines = PIPELINES;
    GirContext *context = gir_context_new(&recording->driver);
    CHECK(context != GIR_NULLPTR);

    return context;
}

static GirModule *
begin(GirContext *context) {
    GirModule *module = GIR_NULLPTR;
    CHECK(gir_begin(context, &module) == GIR_SUCCESS);
    CHECK(module != GIR_NULLPTR);

    return module;
}

static GirResult
run_frame(GirContext *context, const Payload *payload, const Structure *structure) {
    GirModule *module = begin(context);
    record_frame(module, payload, structure);

    return gir_submit(context, GIR_NULLPTR);
}

typedef struct Expected Expected;
struct Expected {
    u64 frames;
    u64 hits;
    u64 misses;
    u64 failures;
    u32 cached;
};

#define CHECK_STATS(context, ...) check_stats(__LINE__, (context), (Expected){__VA_ARGS__})

static void
check_stats(int line, const GirContext *context, Expected expected) {
    const GirContextStats stats = gir_context_stats(context);
    if (stats.frames != expected.frames || stats.hits != expected.hits ||
        stats.misses != expected.misses || stats.failures != expected.failures ||
        stats.cached != expected.cached) {
        fprintf(
            stderr,
            "%s:%d: stats are frames %llu hits %llu misses %llu failures %llu cached %u, expected "
            "frames %llu hits %llu misses %llu failures %llu cached %u\n",
            __FILE__,
            line,
            (unsigned long long)stats.frames,
            (unsigned long long)stats.hits,
            (unsigned long long)stats.misses,
            (unsigned long long)stats.failures,
            stats.cached,
            (unsigned long long)expected.frames,
            (unsigned long long)expected.hits,
            (unsigned long long)expected.misses,
            (unsigned long long)expected.failures,
            expected.cached
        );
        gir_test_failed = 1;
    }
}

static void
test_hit_runs_the_new_payload(void) {
    GirRecordingDriver recording;
    GirContext *context = context_new(&recording);
    CHECK(run_frame(context, &FIRST, &BASE) == GIR_SUCCESS);
    const GirContextStats first = gir_context_stats(context);
    CHECK(first.compile_ns != 0 && first.last_compile_ns == first.compile_ns);

    // the second frame on a driver as fresh as the standalone run's, so the logs line up
    gir_recording_driver_free(&recording);
    gir_recording_driver_init(&recording);
    gir_recording_driver_enable_rings(&recording);
    recording.driver.pipelines = PIPELINES;
    CHECK(run_frame(context, &SECOND, &BASE) == GIR_SUCCESS);
    CHECK_STATS(context, .frames = 2, .hits = 1, .misses = 1, .cached = 1);
    CHECK(gir_context_stats(context).compile_ns == first.compile_ns);

    GirModule *module = gir_module_new();
    record_frame(module, &SECOND, &BASE);
    GirProgram *program = gir_module_compile(module, &PIPELINES);
    CHECK(program != GIR_NULLPTR);
    GirRecordingDriver alone;
    gir_recording_driver_init(&alone);
    if (program) {
        CHECK(gir_execute(program, module, &alone.driver, GIR_NULLPTR) == GIR_SUCCESS);
        gir_program_free(program);
    }

    // past the first line, a begin_frame which names the context's ring and not the driver's
    const char *log = strchr(gir_recording_driver_log(&recording), '\n');
    const char *alone_log = strchr(gir_recording_driver_log(&alone), '\n');
    CHECK(log != GIR_NULLPTR && alone_log != GIR_NULLPTR);
    CHECK(gir_recording_logs_equal(log, alone_log));

    gir_recording_driver_free(&alone);
    gir_module_free(module);
    gir_context_free(context);
    gir_recording_driver_free(&recording);
}

static void
test_a_fill_domain_misses(void) {
    Structure on_graphics = BASE;
    on_graphics.has_fill = true;
    on_graphics.fill_domain = GIR_DOMAIN_GRAPHICS;
    Structure on_transfer = on_graphics;
    on_transfer.fill_domain = GIR_DOMAIN_TRANSFER;

    GirRecordingDriver recording;
    GirContext *context = context_new(&recording);
    CHECK(run_frame(context, &FIRST, &on_graphics) == GIR_SUCCESS);
    CHECK(run_frame(context, &FIRST, &on_transfer) == GIR_SUCCESS);
    CHECK_STATS(context, .frames = 2, .misses = 2, .cached = 2);

    CHECK(run_frame(context, &SECOND, &on_graphics) == GIR_SUCCESS);
    CHECK_STATS(context, .frames = 3, .hits = 1, .misses = 2, .cached = 2);

    gir_context_free(context);
    gir_recording_driver_free(&recording);
}

// a concurrent image needs no ownership transfers, so the two are different plans
static void
test_a_concurrent_import_misses(void) {
    Structure concurrent = BASE;
    Structure exclusive = concurrent;
    concurrent.is_texture_concurrent = true;

    GirRecordingDriver recording;
    GirContext *context = context_new(&recording);
    CHECK(run_frame(context, &FIRST, &exclusive) == GIR_SUCCESS);
    CHECK(run_frame(context, &FIRST, &concurrent) == GIR_SUCCESS);
    CHECK_STATS(context, .frames = 2, .misses = 2, .cached = 2);

    gir_context_free(context);
    gir_recording_driver_free(&recording);
}

static void
test_structure_misses(void) {
    Structure partial = BASE;
    partial.is_area_partial = true;

    GirRecordingDriver recording;
    GirContext *context = context_new(&recording);
    CHECK(run_frame(context, &FIRST, &BASE) == GIR_SUCCESS);
    CHECK(run_frame(context, &FIRST, &partial) == GIR_SUCCESS);
    CHECK_STATS(context, .frames = 2, .misses = 2, .cached = 2);

    CHECK(run_frame(context, &SECOND, &BASE) == GIR_SUCCESS);
    CHECK_STATS(context, .frames = 3, .hits = 1, .misses = 2, .cached = 2);

    gir_context_free(context);
    gir_recording_driver_free(&recording);
}

static void
test_least_recently_used_goes(void) {
    // nine structures that differ and all compile
    Structure structures[GIR_PLAN_CACHE_SIZE + 1];
    for (u32 i = 0; i < GIR_PLAN_CACHE_SIZE; i++) {
        structures[i] = BASE;
        structures[i].imported_levels = 2 + i;
    }

    structures[GIR_PLAN_CACHE_SIZE] = BASE;
    structures[GIR_PLAN_CACHE_SIZE].is_area_partial = true;

    GirRecordingDriver recording;
    GirContext *context = context_new(&recording);
    for (u32 i = 0; i < GIR_PLAN_CACHE_SIZE; i++) {
        CHECK(run_frame(context, &FIRST, &structures[i]) == GIR_SUCCESS);
    }

    const u64 full = GIR_PLAN_CACHE_SIZE;
    CHECK_STATS(context, .frames = full, .misses = full, .cached = GIR_PLAN_CACHE_SIZE);

    // the first becomes the most recent, which leaves the second the least
    CHECK(run_frame(context, &SECOND, &structures[0]) == GIR_SUCCESS);
    CHECK_STATS(
        context,
        .frames = full + 1,
        .hits = 1,
        .misses = full,
        .cached = GIR_PLAN_CACHE_SIZE
    );

    CHECK(run_frame(context, &FIRST, &structures[GIR_PLAN_CACHE_SIZE]) == GIR_SUCCESS);
    CHECK_STATS(
        context,
        .frames = full + 2,
        .hits = 1,
        .misses = full + 1,
        .cached = GIR_PLAN_CACHE_SIZE
    );

    CHECK(run_frame(context, &FIRST, &structures[0]) == GIR_SUCCESS);
    CHECK_STATS(
        context,
        .frames = full + 3,
        .hits = 2,
        .misses = full + 1,
        .cached = GIR_PLAN_CACHE_SIZE
    );

    CHECK(run_frame(context, &FIRST, &structures[1]) == GIR_SUCCESS);
    CHECK_STATS(
        context,
        .frames = full + 4,
        .hits = 2,
        .misses = full + 2,
        .cached = GIR_PLAN_CACHE_SIZE
    );

    gir_context_free(context);
    gir_recording_driver_free(&recording);
}

static void
test_reflection_misses(void) {
    GirRecordingDriver recording;
    GirContext *context = context_new(&recording);
    CHECK(run_frame(context, &FIRST, &BASE) == GIR_SUCCESS);

    // the graphics pipeline recreated under its id, now reading the buffer in the vertex stage too
    const GirDescriptorBinding original = graphics_bindings[1];
    graphics_bindings[1].stages = GIR_SHADER_STAGE_VERTEX | GIR_SHADER_STAGE_FRAGMENT;
    graphics_bindings[1].access = GIR_ACCESS_VERTEX_READ | GIR_ACCESS_FRAGMENT_READ;
    CHECK(run_frame(context, &FIRST, &BASE) == GIR_SUCCESS);
    CHECK_STATS(context, .frames = 2, .misses = 2, .cached = 2);

    graphics_bindings[1] = original;
    CHECK(run_frame(context, &SECOND, &BASE) == GIR_SUCCESS);
    CHECK_STATS(context, .frames = 3, .hits = 1, .misses = 2, .cached = 2);

    gir_context_free(context);
    gir_recording_driver_free(&recording);
}

static void
test_flush_empties_the_cache(void) {
    GirRecordingDriver recording;
    GirContext *context = context_new(&recording);
    CHECK(run_frame(context, &FIRST, &BASE) == GIR_SUCCESS);
    CHECK(run_frame(context, &SECOND, &BASE) == GIR_SUCCESS);
    CHECK_STATS(context, .frames = 2, .hits = 1, .misses = 1, .cached = 1);

    gir_context_flush(context);
    CHECK_STATS(context, .frames = 2, .hits = 1, .misses = 1, .cached = 0);

    CHECK(run_frame(context, &FIRST, &BASE) == GIR_SUCCESS);
    CHECK_STATS(context, .frames = 3, .hits = 1, .misses = 2, .cached = 1);

    gir_context_free(context);
    gir_recording_driver_free(&recording);
}

static void
test_failed_compile_caches_nothing(void) {
    Structure unsampled = BASE;
    unsampled.is_sampler_null = true;

    GirRecordingDriver recording;
    GirContext *context = context_new(&recording);
    CHECK(run_frame(context, &FIRST, &unsampled) == GIR_ERROR_INVALID_PROGRAM);
    CHECK_STATS(context, .frames = 1, .misses = 1, .failures = 1, .cached = 0);
    // begin claimed the frame, and the failed compile gave it back without running anything
    CHECK(strstr(gir_recording_driver_log(&recording), "abort_frame") != GIR_NULLPTR);
    CHECK(strstr(gir_recording_driver_log(&recording), "submit_frame") == GIR_NULLPTR);
    CHECK(strstr(gir_recording_driver_log(&recording), "cmd_") == GIR_NULLPTR);

    CHECK(run_frame(context, &FIRST, &unsampled) == GIR_ERROR_INVALID_PROGRAM);
    CHECK_STATS(context, .frames = 2, .misses = 2, .failures = 2, .cached = 0);

    CHECK(run_frame(context, &FIRST, &BASE) == GIR_SUCCESS);
    CHECK(run_frame(context, &SECOND, &BASE) == GIR_SUCCESS);
    CHECK_STATS(context, .frames = 4, .hits = 1, .misses = 3, .failures = 2, .cached = 1);

    gir_context_free(context);
    gir_recording_driver_free(&recording);
}

static void
test_calls_out_of_order(void) {
    GirRecordingDriver recording;
    GirContext *context = context_new(&recording);
    CHECK(gir_submit(context, GIR_NULLPTR) == GIR_ERROR_INVALID_PROGRAM);
    CHECK_STATS(context, .frames = 0);

    // beginning again drops what was recorded
    GirModule *module = begin(context);
    record_frame(module, &FIRST, &BASE);
    CHECK(begin(context) == module);
    CHECK(module->instructions.len == 0);
    record_frame(module, &SECOND, &BASE);
    // the present is the last instruction the frame records
    const u32 recorded = module->instructions.len;
    CHECK(gir_submit(context, GIR_NULLPTR) == GIR_SUCCESS);
    CHECK_STATS(context, .frames = 1, .misses = 1, .cached = 1);

    // a submitted frame stays readable until the next begin, and cannot be submitted twice
    CHECK(recorded != 0 && module->instructions.len == recorded);
    CHECK(gir_module_get(module, recorded - 1)->kind == GIR_IR_EXPORT);
    CHECK(gir_submit(context, GIR_NULLPTR) == GIR_ERROR_INVALID_PROGRAM);
    CHECK_STATS(context, .frames = 1, .misses = 1, .cached = 1);

    // a pass left open is dropped and the rest of the frame runs
    module = begin(context);
    const GirValueId buffer = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirResourceAccess attachments[] = {{buffer, GIR_ACCESS_COMPUTE_WRITE}};
    gir_begin_compute(module, attachments, 1);
    CHECK(gir_submit(context, GIR_NULLPTR) == GIR_SUCCESS);
    CHECK_STATS(context, .frames = 2, .misses = 2, .cached = 2);
    CHECK(gir_context_stats(context).record_errors == 1);

    gir_context_free(context);
    gir_recording_driver_free(&recording);
}

typedef struct ArenaSize ArenaSize;
struct ArenaSize {
    u64 pos;
    u64 committed;
    u64 reserved;
    u32 blocks;
};

static ArenaSize
arena_size(Arena *arena) {
    ArenaSize size = {.pos = arena_pos(arena)};
    for (const Arena *block = arena->current; block; block = block->prev) {
        size.committed += block->committed;
        size.reserved += block->reserved;
        size.blocks++;
    }

    return size;
}

static void
test_frames_reuse_the_module(void) {
    GirRecordingDriver recording;
    GirContext *context = context_new(&recording);
    for (u32 i = 0; i < 3; i++) {
        CHECK(run_frame(context, &FIRST, &BASE) == GIR_SUCCESS);
    }

    Arena *arena = begin(context)->arena;
    CHECK(run_frame(context, &FIRST, &BASE) == GIR_SUCCESS);
    const ArenaSize warm = arena_size(arena);
    CHECK(warm.pos > ARENA_HEADER_SIZE);

    GIR_BOOL is_same = true;
    for (u32 i = 0; i < 100; i++) {
        CHECK(run_frame(context, &FIRST, &BASE) == GIR_SUCCESS);
        const ArenaSize size = arena_size(arena);
        is_same = is_same && size.pos == warm.pos && size.committed == warm.committed &&
                  size.reserved == warm.reserved && size.blocks == warm.blocks;
    }

    CHECK(is_same);
    CHECK_STATS(context, .frames = 104, .hits = 103, .misses = 1, .cached = 1);

    gir_context_free(context);
    gir_recording_driver_free(&recording);
}

static GirResult
run_frame_sync_point(GirContext *context, const Structure *structure, GirSyncPoint *sync_point) {
    GirModule *module = begin(context);
    record_frame(module, &FIRST, structure);

    return gir_submit(context, sync_point);
}

static void
test_submits_hand_out_increasing_sync_points(void) {
    GirRecordingDriver recording;
    GirContext *context = context_new(&recording);
    GirSyncPoint sync_point = {0};
    for (u64 i = 1; i <= 3; i++) {
        CHECK(run_frame_sync_point(context, &BASE, &sync_point) == GIR_SUCCESS);
        CHECK(sync_point.queue == 0 && sync_point.value == i);
    }

    const GirSyncPoint last = gir_last_sync_point(&recording.driver, GIR_DOMAIN_GRAPHICS);
    CHECK(last.queue == sync_point.queue && last.value == sync_point.value);

    gir_context_free(context);
    gir_recording_driver_free(&recording);
}

static void
test_a_failed_compile_gives_a_zero_sync_point(void) {
    Structure unsampled = BASE;
    unsampled.is_sampler_null = true;

    GirRecordingDriver recording;
    GirContext *context = context_new(&recording);
    GirSyncPoint sync_point = {0};
    CHECK(run_frame_sync_point(context, &BASE, &sync_point) == GIR_SUCCESS);
    CHECK(sync_point.value == 1);

    // the point held a value before
    CHECK(run_frame_sync_point(context, &unsampled, &sync_point) == GIR_ERROR_INVALID_PROGRAM);
    CHECK(sync_point.value == 0);
    CHECK(gir_last_sync_point(&recording.driver, GIR_DOMAIN_GRAPHICS).value == 1);

    gir_context_free(context);
    gir_recording_driver_free(&recording);
}

static void
test_a_submit_takes_no_sync_point(void) {
    GirRecordingDriver recording;
    GirContext *context = context_new(&recording);
    CHECK(run_frame_sync_point(context, &BASE, GIR_NULLPTR) == GIR_SUCCESS);
    CHECK(gir_last_sync_point(&recording.driver, GIR_DOMAIN_GRAPHICS).value == 1);

    gir_context_free(context);
    gir_recording_driver_free(&recording);
}

static void
test_waits_forward_to_the_driver(void) {
    GirRecordingDriver recording;
    GirContext *context = context_new(&recording);
    GirSyncPoint sync_point = {0};
    CHECK(run_frame_sync_point(context, &BASE, &sync_point) == GIR_SUCCESS);

    // a zero point is always reached and never goes to the driver
    CHECK(gir_wait(&recording.driver, (GirSyncPoint){0}, 0) == GIR_SUCCESS);
    CHECK(strstr(gir_recording_driver_log(&recording), "wait queue=") == GIR_NULLPTR);

    CHECK(gir_wait(&recording.driver, sync_point, 123) == GIR_SUCCESS);
    CHECK(
        strstr(gir_recording_driver_log(&recording), "wait queue=0 value=1 timeout_ns=123") !=
        GIR_NULLPTR
    );

    GirDriver without_wait = recording.driver;
    without_wait.wait = GIR_NULLPTR;
    CHECK(gir_wait(&without_wait, sync_point, 0) == GIR_ERROR_UNSUPPORTED);
    CHECK(gir_wait(&without_wait, (GirSyncPoint){0}, 0) == GIR_SUCCESS);

    gir_context_free(context);
    gir_recording_driver_free(&recording);
}

static u32
count_of(const char *text, const char *needle) {
    u32 count = 0;
    for (const char *at = strstr(text, needle); at != GIR_NULLPTR; at = strstr(at + 1, needle)) {
        count++;
    }

    return count;
}

static void
test_a_context_frames_in_its_own_ring(void) {
    GirRecordingDriver recording;
    gir_recording_driver_init(&recording);
    gir_recording_driver_enable_rings(&recording);
    recording.driver.pipelines = PIPELINES;
    GirContext *first = gir_context_new(&recording.driver);
    GirContext *second = gir_context_new(&recording.driver);
    CHECK(first && second);
    CHECK(count_of(gir_recording_driver_log(&recording), "create_ring out_ring=") == 2);
    CHECK(strstr(gir_recording_driver_log(&recording), "create_ring out_ring=1\n") != GIR_NULLPTR);
    CHECK(strstr(gir_recording_driver_log(&recording), "create_ring out_ring=2\n") != GIR_NULLPTR);

    for (u32 i = 0; i < 2; i++) {
        CHECK(run_frame(first, &FIRST, &BASE) == GIR_SUCCESS);
    }

    CHECK(run_frame(second, &FIRST, &BASE) == GIR_SUCCESS);
    const char *log = gir_recording_driver_log(&recording);
    CHECK(count_of(log, "begin_frame ring=1 ") == 2);
    CHECK(count_of(log, "begin_frame ring=2 ") == 1);
    CHECK(count_of(log, "begin_frame out_frame=") == 0);
    CHECK(count_of(log, "destroy_ring") == 0);

    gir_context_free(first);
    CHECK(count_of(gir_recording_driver_log(&recording), "destroy_ring ring=1\n") == 1);
    CHECK(count_of(gir_recording_driver_log(&recording), "destroy_ring ring=2\n") == 0);
    gir_context_free(second);
    CHECK(count_of(gir_recording_driver_log(&recording), "destroy_ring ring=2\n") == 1);
    gir_recording_driver_free(&recording);
}

static void
test_after_reaches_the_driver_for_one_frame(void) {
    GirRecordingDriver recording;
    GirContext *context = context_new(&recording);
    GirModule *module = begin(context);
    record_frame(module, &FIRST, &BASE);
    gir_after(module, (GirSyncPoint){.queue = 0, .value = 5});
    CHECK(gir_submit(context, GIR_NULLPTR) == GIR_SUCCESS);
    CHECK(count_of(gir_recording_driver_log(&recording), " waits=[{0,5}]\n") == 1);

    const usize before = strlen(gir_recording_driver_log(&recording));
    CHECK(run_frame(context, &FIRST, &BASE) == GIR_SUCCESS);
    CHECK(strstr(gir_recording_driver_log(&recording) + before, "submit_frame") != GIR_NULLPTR);
    CHECK(strstr(gir_recording_driver_log(&recording) + before, " waits=") == GIR_NULLPTR);

    gir_context_free(context);
    gir_recording_driver_free(&recording);
}

static void
test_frames_differing_in_waits_hit_the_cache(void) {
    GirRecordingDriver recording;
    GirContext *context = context_new(&recording);
    for (u64 i = 0; i < 2; i++) {
        GirModule *module = begin(context);
        record_frame(module, &FIRST, &BASE);
        gir_after(module, (GirSyncPoint){.queue = 0, .value = 5 + 4 * i});
        CHECK(gir_submit(context, GIR_NULLPTR) == GIR_SUCCESS);
    }

    CHECK_STATS(context, .frames = 2, .hits = 1, .misses = 1, .cached = 1);
    CHECK(count_of(gir_recording_driver_log(&recording), " waits=[{0,5}]\n") == 1);
    CHECK(count_of(gir_recording_driver_log(&recording), " waits=[{0,9}]\n") == 1);

    gir_context_free(context);
    gir_recording_driver_free(&recording);
}

#define MAPPED_BYTES 16

// a frame buffer's id and the bytes the host wrote, checked against its memory at execute
typedef struct MappedCheck MappedCheck;
struct MappedCheck {
    GirValueId buffer;
    u8 expected[MAPPED_BYTES];
    u32 *matched;
};

static void
check_mapped(void *user, GirRecorder *recorder) {
    const MappedCheck *check = user;
    GirBuffer buffer;
    if (!gir_recorder_buffer(recorder, check->buffer, &buffer)) {
        return;
    }

    if (buffer.mapped != GIR_NULLPTR &&
        memcmp(buffer.mapped, check->expected, sizeof(check->expected)) == 0) {
        (*check->matched)++;
    }
}

// two frame buffers of seed's size and bytes, which a compute pass reads and checks
static void
record_mapped_frame(GirContext *context, GirModule *module, u8 seed, u32 *matched) {
    const GirAllocator frame = gir_frame_allocator(context);
    GirValueId ids[2] = {GIR_INVALID_VALUE, GIR_INVALID_VALUE};
    MappedCheck checks[2];
    for (u32 i = 0; i < 2; i++) {
        const GirBufferInfo info = {
            .size = MAPPED_BYTES + seed * (i + 1),
            .usage = GIR_BUFFER_USAGE_STORAGE,
            .location = GIR_MEMORY_LOCATION_CPU_TO_GPU,
        };
        GirBuffer buffer;
        CHECK(gir_allocate_buffer(&frame, &info, &buffer) == GIR_SUCCESS);
        CHECK(buffer.mapped != GIR_NULLPTR);
        ids[i] = gir_import_buffer(module, &buffer, GIR_ACCESS_HOST_WRITE);
        checks[i] = (MappedCheck){.buffer = ids[i], .matched = matched};
        for (u32 b = 0; b < MAPPED_BYTES; b++) {
            checks[i].expected[b] = (u8)(seed * 32 + i * MAPPED_BYTES + b);
        }

        if (buffer.mapped != GIR_NULLPTR) {
            memcpy(buffer.mapped, checks[i].expected, sizeof(checks[i].expected));
        }
    }

    const GirResourceAccess attachments[] = {
        {ids[0], GIR_ACCESS_COMPUTE_READ},
        {ids[1], GIR_ACCESS_COMPUTE_RW},
    };
    gir_begin_compute(module, attachments, 2);
    gir_record(module, check_mapped, &checks[0], sizeof(checks[0]));
    gir_record(module, check_mapped, &checks[1], sizeof(checks[1]));
    gir_end_compute(module);
}

static GirResult
run_mapped_frame(GirContext *context, u8 seed, u32 *matched) {
    record_mapped_frame(context, begin(context), seed, matched);

    return gir_submit(context, GIR_NULLPTR);
}

static void
test_frame_buffers_hold_what_the_host_wrote(void) {
    GirRecordingDriver recording;
    GirContext *context = context_new(&recording);
    u32 matched = 0;
    CHECK(run_mapped_frame(context, 1, &matched) == GIR_SUCCESS);
    CHECK(matched == 2);
    CHECK(gir_context_stats(context).record_errors == 0);

    // gir_begin claims the frame, which the allocations and the submit use
    const char *log = gir_recording_driver_log(&recording);
    CHECK(strstr(log, "begin_frame ring=1 out_frame=1\ncreate_buffer frame=1 ") != GIR_NULLPTR);
    CHECK(count_of(log, "begin_frame") == 1);
    CHECK(count_of(log, "create_buffer frame=1 ") == 2);
    CHECK(count_of(log, "submit_frame frame=1 ") == 1);
    CHECK(count_of(log, "abort_frame") == 0);

    gir_context_free(context);
    gir_recording_driver_free(&recording);
}

static void
test_frames_differing_in_frame_buffers_hit_the_cache(void) {
    GirRecordingDriver recording;
    GirContext *context = context_new(&recording);
    u32 matched = 0;
    for (u8 seed = 1; seed <= 3; seed++) {
        CHECK(run_mapped_frame(context, seed, &matched) == GIR_SUCCESS);
    }

    // other handles, sizes and bytes each frame, one plan
    CHECK(matched == 6);
    CHECK_STATS(context, .frames = 3, .hits = 2, .misses = 1, .cached = 1);
    const char *log = gir_recording_driver_log(&recording);
    CHECK(count_of(log, "begin_frame ring=1 ") == 3);
    CHECK(count_of(log, "submit_frame") == 3);

    gir_context_free(context);
    gir_recording_driver_free(&recording);
}

static GirResult
allocate_bytes(GirContext *context, u64 size) {
    const GirAllocator frame = gir_frame_allocator(context);
    const GirBufferInfo info = {.size = size, .location = GIR_MEMORY_LOCATION_CPU_TO_GPU};
    GirBuffer buffer = {.size = 1};
    const GirResult result = gir_allocate_buffer(&frame, &info, &buffer);
    CHECK((result == GIR_SUCCESS) == (buffer.mapped != GIR_NULLPTR));

    return result;
}

static void
test_a_begin_without_a_submit_is_aborted(void) {
    GirRecordingDriver recording;
    GirContext *context = context_new(&recording);
    GirModule *module = begin(context);
    CHECK(allocate_bytes(context, 64) == GIR_SUCCESS);
    CHECK(count_of(gir_recording_driver_log(&recording), "begin_frame") == 1);

    // a module begun again drops its frame and claims another, which runs
    CHECK(begin(context) == module);
    CHECK(count_of(gir_recording_driver_log(&recording), "abort_frame frame=1\n") == 1);
    u32 matched = 0;
    record_mapped_frame(context, module, 2, &matched);
    CHECK(gir_submit(context, GIR_NULLPTR) == GIR_SUCCESS);
    CHECK(matched == 2);
    CHECK(count_of(gir_recording_driver_log(&recording), "submit_frame frame=2 ") == 1);

    // a frame that fails to compile runs nothing on its frame
    Structure unsampled = BASE;
    unsampled.is_sampler_null = true;
    module = begin(context);
    CHECK(allocate_bytes(context, 64) == GIR_SUCCESS);
    record_frame(module, &FIRST, &unsampled);
    CHECK(gir_submit(context, GIR_NULLPTR) == GIR_ERROR_INVALID_PROGRAM);
    CHECK(count_of(gir_recording_driver_log(&recording), "abort_frame frame=3\n") == 1);

    CHECK(run_frame(context, &FIRST, &BASE) == GIR_SUCCESS);
    CHECK(count_of(gir_recording_driver_log(&recording), "submit_frame frame=4 ") == 1);

    // freeing the context drops its frame
    begin(context);
    CHECK(allocate_bytes(context, 64) == GIR_SUCCESS);
    gir_context_free(context);
    const char *log = gir_recording_driver_log(&recording);
    CHECK(count_of(log, "abort_frame frame=5\n") == 1);
    CHECK(count_of(log, "abort_frame") == 3);
    CHECK(count_of(log, "submit_frame") == 2);
    gir_recording_driver_free(&recording);
}

static void
test_frame_allocations_refused_outside_a_frame(void) {
    GirRecordingDriver recording;
    GirContext *context = context_new(&recording);
    const usize before = strlen(gir_recording_driver_log(&recording));
    CHECK(allocate_bytes(context, 64) == GIR_ERROR_INVALID_PROGRAM);
    const GirAllocator frame = gir_frame_allocator(context);
    const GirImageInfo image_info = {
        .extent = {4, 4, 1},
        .format = GIR_FORMAT_RGBA8_UNORM,
        .usage = GIR_IMAGE_USAGE_SAMPLED,
    };
    GirImage image;
    CHECK(gir_allocate_image(&frame, &image_info, &image) == GIR_ERROR_INVALID_PROGRAM);
    CHECK(strlen(gir_recording_driver_log(&recording)) == before);

    // allocations hold between begin and submit, and frees of them do nothing
    begin(context);
    CHECK(allocate_bytes(context, 64) == GIR_SUCCESS);
    CHECK(gir_allocate_image(&frame, &image_info, &image) == GIR_SUCCESS);
    CHECK(image.extent.width == 4 && image.layer_count == 1 && image.level_count == 1);
    gir_free_image(&frame, &image);
    CHECK(count_of(gir_recording_driver_log(&recording), "destroy_device") == 0);
    record_frame(begin(context), &FIRST, &BASE);
    CHECK(gir_submit(context, GIR_NULLPTR) == GIR_SUCCESS);
    CHECK(allocate_bytes(context, 64) == GIR_ERROR_INVALID_PROGRAM);

    // null arguments, and a driver without device hooks
    GirBuffer buffer;
    CHECK(gir_allocate_buffer(GIR_NULLPTR, &(GirBufferInfo){.size = 4}, &buffer) != GIR_SUCCESS);
    CHECK(gir_allocate_buffer(&frame, GIR_NULLPTR, &buffer) != GIR_SUCCESS);
    GirDriver without_hooks = recording.driver;
    without_hooks.create_persistent_buffer = GIR_NULLPTR;
    const GirAllocator persistent = gir_persistent_allocator(&without_hooks);
    CHECK(
        gir_allocate_buffer(&persistent, &(GirBufferInfo){.size = 4}, &buffer) ==
        GIR_ERROR_UNSUPPORTED
    );
    gir_context_free(context);
    gir_recording_driver_free(&recording);
}

static void
test_a_driver_without_rings_gives_no_context(void) {
    GirRecordingDriver recording;
    gir_recording_driver_init(&recording);
    CHECK(gir_context_new(&recording.driver) == GIR_NULLPTR);
    CHECK(gir_context_new(GIR_NULLPTR) == GIR_NULLPTR);
    CHECK(strlen(gir_recording_driver_log(&recording)) == 0);
    gir_recording_driver_free(&recording);
}

static void
test_host_visible_transients_are_refused(void) {
    GirRecordingDriver recording;
    GirContext *context = context_new(&recording);
    GirModule *module = begin(context);
    const GirMemoryLocation refused[] = {
        GIR_MEMORY_LOCATION_CPU_TO_GPU,
        GIR_MEMORY_LOCATION_GPU_TO_CPU,
    };
    for (u32 i = 0; i < 2; i++) {
        const GirBufferInfo info = {.size = 64, .location = refused[i]};
        CHECK(gir_transient_buffer(module, &info) == GIR_INVALID_VALUE);
    }

    CHECK(module->errors == 2);
    const GirBufferInfo gpu = {.size = 64, .location = GIR_MEMORY_LOCATION_GPU_ONLY};
    CHECK(gir_transient_buffer(module, &gpu) != GIR_INVALID_VALUE);
    CHECK(gir_transient_buffer(module, &(GirBufferInfo){.size = 64}) != GIR_INVALID_VALUE);
    CHECK(module->errors == 2);

    gir_context_free(context);
    gir_recording_driver_free(&recording);
}

static void
test_a_persistent_free_waits_for_open_frames(void) {
    GirRecordingDriver recording;
    GirContext *first = context_new(&recording);
    GirContext *second = gir_context_new(&recording.driver);
    CHECK(second != GIR_NULLPTR);
    const GirAllocator persistent = gir_persistent_allocator(&recording.driver);
    const GirBufferInfo info = {
        .size = 32,
        .usage = GIR_BUFFER_USAGE_STORAGE,
        .location = GIR_MEMORY_LOCATION_CPU_TO_GPU,
    };

    // no frame open, so the next begin releases it
    GirBuffer idle;
    CHECK(gir_allocate_buffer(&persistent, &info, &idle) == GIR_SUCCESS);
    CHECK(idle.mapped != GIR_NULLPTR);
    gir_free_buffer(&persistent, &idle);
    CHECK(count_of(gir_recording_driver_log(&recording), "destroy_persistent_buffer ") == 1);
    CHECK(count_of(gir_recording_driver_log(&recording), "release_buffer") == 0);
    GirModule *module = begin(first);
    CHECK(count_of(gir_recording_driver_log(&recording), "release_buffer") == 1);

    // freed while both contexts record, so it waits for both
    GirBuffer used;
    CHECK(gir_allocate_buffer(&persistent, &info, &used) == GIR_SUCCESS);
    begin(second);
    const GirValueId value = gir_import_buffer(module, &used, GIR_ACCESS_HOST_WRITE);
    gir_export_to(module, value, GIR_ACCESS_HOST_READ, GIR_DOMAIN_HOST);
    gir_free_buffer(&persistent, &used);
    CHECK(gir_submit(first, GIR_NULLPTR) == GIR_SUCCESS);
    CHECK(count_of(gir_recording_driver_log(&recording), "release_buffer") == 1);
    // a frame begun after the free does not hold it back
    begin(first);
    CHECK(count_of(gir_recording_driver_log(&recording), "release_buffer") == 1);
    // the second context's frame is aborted, and the next begin finds nothing open of before
    begin(second);
    char released[64];
    snprintf(
        released,
        sizeof(released),
        "release_buffer handle=0x%llx\n",
        (unsigned long long)used.external.handle
    );
    CHECK(count_of(gir_recording_driver_log(&recording), released) == 1);

    // persistent images defer the same way
    const GirImageInfo image_info = {
        .extent = {4, 4, 1},
        .format = GIR_FORMAT_RGBA8_UNORM,
        .usage = GIR_IMAGE_USAGE_SAMPLED,
    };
    GirImage image;
    CHECK(gir_allocate_image(&persistent, &image_info, &image) == GIR_SUCCESS);
    CHECK(image.extent.width == 4 && image.level_count == 1 && image.layer_count == 1);
    gir_free_image(&persistent, &image);
    CHECK(count_of(gir_recording_driver_log(&recording), "release_image") == 0);
    gir_context_free(first);
    gir_context_free(second);
    // the frees no open frame holds back go at the next begin
    GirContext *third = gir_context_new(&recording.driver);
    begin(third);
    CHECK(count_of(gir_recording_driver_log(&recording), "release_image") == 1);
    gir_context_free(third);
    gir_recording_driver_free(&recording);
}

int
main(void) {
    test_hit_runs_the_new_payload();
    test_structure_misses();
    test_a_fill_domain_misses();
    test_a_concurrent_import_misses();
    test_least_recently_used_goes();
    test_reflection_misses();
    test_flush_empties_the_cache();
    test_failed_compile_caches_nothing();
    test_calls_out_of_order();
    test_frames_reuse_the_module();
    test_submits_hand_out_increasing_sync_points();
    test_a_failed_compile_gives_a_zero_sync_point();
    test_a_submit_takes_no_sync_point();
    test_waits_forward_to_the_driver();
    test_a_context_frames_in_its_own_ring();
    test_after_reaches_the_driver_for_one_frame();
    test_frames_differing_in_waits_hit_the_cache();
    test_frame_buffers_hold_what_the_host_wrote();
    test_frames_differing_in_frame_buffers_hit_the_cache();
    test_a_begin_without_a_submit_is_aborted();
    test_frame_allocations_refused_outside_a_frame();
    test_a_driver_without_rings_gives_no_context();
    test_host_visible_transients_are_refused();
    test_a_persistent_free_waits_for_open_frames();

    return gir_test_failed;
}
