// the public layer and the SSA layer have to do the same work for the same frame

#include "compiler/gir_program.h"
#include "compiler/gir_shape.h"
#include "gir/gir_context.h"
#include "gir/gir_driver.h"
#include "gir/gir_module.h"
#include "gir/gir_recorder.h"
#include "gir_recording_driver.h"
#include "ir/gir_module.h"
#include "ir/gir_ssa.h"

#include "test.h"
#include <stdlib.h>
#include <string.h>

#define GRAPHICS_PIPELINE 1
#define ASYNC_PIPELINE    2
#define POST_PIPELINE     3
// a graphics pipeline that binds nothing
#define DRAW_PIPELINE 4
// a compute pipeline that samples an image at binding 0 and writes a storage buffer at 1
#define SAMPLE_PIPELINE 5

// a compute pipeline with a storage image, a storage buffer, a texel buffer and a structure
#define BIND_PIPELINE 6

#define COUNT_OF(a) (sizeof(a) / sizeof((a)[0]))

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

static const GirDescriptorBinding SAMPLE_BINDINGS[] = {
    {
        .set = 0,
        .binding = 0,
        .type = GIR_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
        .count = 1,
        .stages = GIR_SHADER_STAGE_COMPUTE,
        .access = GIR_ACCESS_COMPUTE_SAMPLED,
    },
    {
        .set = 0,
        .binding = 1,
        .type = GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        .count = 1,
        .stages = GIR_SHADER_STAGE_COMPUTE,
        .access = GIR_ACCESS_COMPUTE_WRITE,
    },
};

static const GirDescriptorBinding BIND_BINDINGS[] = {
    {
        .set = 0,
        .binding = 0,
        .type = GIR_DESCRIPTOR_TYPE_STORAGE_IMAGE,
        .count = 1,
        .stages = GIR_SHADER_STAGE_COMPUTE,
        .access = GIR_ACCESS_COMPUTE_WRITE,
    },
    {
        .set = 0,
        .binding = 1,
        .type = GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        .count = 1,
        .stages = GIR_SHADER_STAGE_COMPUTE,
        .access = GIR_ACCESS_COMPUTE_WRITE,
    },
    {
        .set = 0,
        .binding = 2,
        .type = GIR_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER,
        .count = 1,
        .stages = GIR_SHADER_STAGE_COMPUTE,
        .access = GIR_ACCESS_COMPUTE_WRITE,
    },
    {
        .set = 0,
        .binding = 3,
        .type = GIR_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE,
        .count = 1,
        .stages = GIR_SHADER_STAGE_COMPUTE,
        .access = GIR_ACCESS_COMPUTE_ACCELERATION_STRUCTURE_READ,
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
    case POST_PIPELINE:
    case DRAW_PIPELINE: {
        *len = 0;

        return ASYNC_BINDINGS;
    }
    case SAMPLE_PIPELINE: {
        *len = (u32)COUNT_OF(SAMPLE_BINDINGS);

        return SAMPLE_BINDINGS;
    }
    case BIND_PIPELINE: {
        *len = (u32)COUNT_OF(BIND_BINDINGS);

        return BIND_BINDINGS;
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

// returns a copy of the log of program run on module, which the caller frees
// a null program logs nothing
static char *
run_logged(const GirProgram *program, const GirModule *module) {
    GirRecordingDriver driver;
    gir_recording_driver_init(&driver);
    if (program) {
        CHECK(gir_execute(program, module, &driver.driver, GIR_NULLPTR) == GIR_SUCCESS);
    }

    const char *log = gir_recording_driver_log(&driver);
    const usize len = strlen(log) + 1;
    char *copy = malloc(len);
    memcpy(copy, log, len);
    gir_recording_driver_free(&driver);

    return copy;
}

// compiles module as gir_submit would, runs it, and frees the module
static char *
run_public(GirModule *module) {
    GirProgram *program = gir_module_compile(module, &PIPELINES);
    CHECK(program != GIR_NULLPTR);
    char *log = run_logged(program, module);
    if (program) {
        gir_program_free(program);
    }

    gir_module_free(module);

    return log;
}

static char *
run_ssa(GirModule *module, u32 roots_len, const GirValueId *roots) {
    GirProgram *program = gir_module_compile_roots(module, &PIPELINES, roots_len, roots);
    CHECK(program != GIR_NULLPTR);
    char *log = run_logged(program, module);
    if (program) {
        gir_program_free(program);
    }

    gir_module_free(module);

    return log;
}

// checks both modules hold the same instructions and run alike, then frees them
static void
check_same_as_ssa(
    GirModule *public_module, GirModule *ssa_module, u32 roots_len, const GirValueId *roots
) {
    Arena *arena = ARENA_ALLOC();
    const GirValueArray found = gir_module_roots(public_module, arena);
    const GirShape public_shape = gir_module_shape(public_module, found.len, found.data, arena);
    const GirShape ssa_shape = gir_module_shape(ssa_module, found.len, found.data, arena);
    CHECK(public_module->instructions.len == ssa_module->instructions.len);
    CHECK(gir_shape_equal(&public_shape, &ssa_shape));
    arena_release(arena);

    char *public_log = run_public(public_module);
    char *ssa_log = run_ssa(ssa_module, roots_len, roots);
    CHECK(strlen(public_log) != 0);
    CHECK(gir_recording_logs_equal(public_log, ssa_log) && strcmp(public_log, ssa_log) == 0);
    free(ssa_log);
    free(public_log);
}

// whether from reaches target through operands, so target runs before from
static GIR_BOOL
depends_on(const GirModule *module, GirValueId from, GirValueId target) {
    const u32 len = module->instructions.len;
    u8 *is_seen = calloc(len, 1);
    GirValueId *stack = malloc(len * sizeof(*stack));
    u32 depth = 0;
    stack[depth++] = from;
    is_seen[from] = 1;
    GIR_BOOL is_found = false;
    while (depth != 0 && !is_found) {
        depth--;
        const GirValueId id = stack[depth];
        is_found = id == target;
        u32 cursor = 0;
        GirValueId operand;
        while (gir_ir_next_operand(gir_module_get(module, id), &cursor, &operand)) {
            if (operand < len && !is_seen[operand]) {
                is_seen[operand] = 1;
                stack[depth++] = operand;
            }
        }
    }

    free(stack);
    free(is_seen);

    return is_found;
}

// the id of the nth instruction of kind, from 0
static GirValueId
nth_of_kind(const GirModule *module, GirIRKind kind, u32 nth) {
    for (u32 i = 0; i < module->instructions.len; i++) {
        if (gir_module_get(module, i)->kind != kind) {
            continue;
        }

        if (nth == 0) {
            return i;
        }

        nth--;
    }

    return GIR_INVALID_VALUE;
}

static u32
count_of_kind(const GirModule *module, GirIRKind kind) {
    u32 count = 0;
    for (u32 i = 0; i < module->instructions.len; i++) {
        count += gir_module_get(module, i)->kind == kind ? 1 : 0;
    }

    return count;
}

// where needle first shows in log, -1 for nowhere
static long
position_of(const char *log, const char *needle) {
    const char *found = strstr(log, needle);

    return found ? (long)(found - log) : -1;
}

// whether a line of log in [from, to) starts with prefix and holds needle
static GIR_BOOL
has_line_between(const char *log, long from, long to, const char *prefix, const char *needle) {
    const char *line = log + from;
    while (line < log + to) {
        const char *end = strchr(line, '\n');
        if (!end) {
            end = line + strlen(line);
        }

        const usize line_len = (usize)(end - line);
        const usize prefix_len = strlen(prefix);
        if (line_len >= prefix_len && memcmp(line, prefix, prefix_len) == 0) {
            const char *hit = strstr(line, needle);
            if (hit && hit < end) {
                return true;
            }
        }

        if (*end == '\0') {
            break;
        }

        line = end + 1;
    }

    return false;
}

static GirValueId
import_buffer(GirModule *module, u64 handle, GirAccess access) {
    const GirBuffer buffer = {.external = {.handle = handle}, .size = 1024};

    return gir_import_buffer(module, &buffer, access);
}

static GirValueId
transient_buffer(GirModule *module) {
    return gir_transient_buffer(module, &(GirBufferInfo){.size = 1024});
}

static GirValueId
transient_image(GirModule *module, u32 width, u32 height, u32 mip_levels) {
    const GirImageInfo info = {
        .extent = {width, height, 1},
        .format = GIR_FORMAT_RGBA8_UNORM,
        .usage = GIR_IMAGE_USAGE_COLOR_ATTACHMENT | GIR_IMAGE_USAGE_SAMPLED |
                 GIR_IMAGE_USAGE_STORAGE | GIR_IMAGE_USAGE_TRANSFER_DST,
        .image_type = GIR_IMAGE_TYPE_2D,
        .mip_levels = mip_levels,
        .array_layers = 1,
    };

    return gir_transient_image(module, &info);
}

// a compute pass over attachments that dispatches groups, which tells it apart in a log
static void
compute_pass(
    GirModule *module, const GirResourceAccess *attachments, u32 attachments_len, u32 x, u32 y
) {
    gir_begin_compute(module, attachments, attachments_len);
    gir_dispatch(module, x, y, 1);
    gir_end_compute(module);
}

// the public layer against the SSA layer

// the values a frame carries that are not part of its structure, as test_plan has them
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

static void
draw_from_user(void *user, GirRecorder *recorder) {
    const u32 *draws = user;
    gir_recorder_draw(recorder, *draws, 1, 0, 0);
}

static GirImage
plan_texture(const Payload *payload) {
    return (GirImage){
        .external = {.handle = payload->imported_handle, .view = payload->imported_handle + 1},
        .extent = payload->imported_extent,
        .format = GIR_FORMAT_RGBA8_UNORM,
        .samples = GIR_SAMPLES_1,
        .image_type = GIR_IMAGE_TYPE_2D,
        .view_type = GIR_IMAGE_VIEW_TYPE_2D,
        .usage = GIR_IMAGE_USAGE_SAMPLED | GIR_IMAGE_USAGE_TRANSFER_DST,
        .base_level = 0,
        .level_count = 3,
        .base_layer = 0,
        .layer_count = 1,
    };
}

static GirBufferImageCopy
plan_region(const Payload *payload) {
    return (GirBufferImageCopy){
        .image_offset = payload->region_offset,
        .image_extent = payload->region_extent,
        .mip_level = 1,
        .layer_count = 1,
    };
}

static GirImageInfo
plan_target(const Payload *payload) {
    return (GirImageInfo){
        .extent = payload->extent,
        .format = GIR_FORMAT_RGBA8_UNORM,
        .image_type = GIR_IMAGE_TYPE_2D,
        .mip_levels = 1,
        .array_layers = 1,
        .samples = GIR_SAMPLES_1,
        .location = GIR_MEMORY_LOCATION_GPU_ONLY,
        .name = payload->name,
    };
}

// test_plan's frame through handles
static void
record_plan_public(GirModule *module, const Payload *payload) {
    const GirImage imported = plan_texture(payload);
    const GirValueId texture = gir_import_image(module, &imported, GIR_ACCESS_FRAGMENT_SAMPLED);
    const GirValueId staging =
        gir_transient_buffer(module, &(GirBufferInfo){.size = payload->staging_size});
    gir_update_buffer(module, staging, sizeof(payload->upload), payload->upload, 0);
    const GirBufferImageCopy region = plan_region(payload);
    gir_copy_buffer_to_image_region(module, staging, texture, &region);

    const GirValueId storage =
        gir_transient_buffer(module, &(GirBufferInfo){.size = payload->storage_size});
    const GirResourceAccess async_attachments[] = {{storage, GIR_ACCESS_COMPUTE_WRITE}};
    gir_begin_compute(module, async_attachments, 1);
    gir_with_domain(module, GIR_DOMAIN_COMPUTE);
    gir_with_name(module, payload->name);
    gir_bind_compute_pipeline(module, ASYNC_PIPELINE);
    gir_bind_buffer(module, 0, 0, storage);
    gir_dispatch(module, payload->groups[0], payload->groups[1], payload->groups[2]);
    gir_end_compute(module);

    const GirImageInfo info = plan_target(payload);
    const GirValueId target = gir_transient_image(module, &info);
    gir_clear(module, target, &payload->clear);
    const GirResourceAccess attachments[] = {
        {target, GIR_ACCESS_COLOR_RW},
        {texture, GIR_ACCESS_FRAGMENT_SAMPLED},
        {storage, GIR_ACCESS_FRAGMENT_READ},
    };
    const GirExtent2D area = {payload->extent.width, payload->extent.height};
    const GirExternalSampler sampler = {.handle = payload->sampler};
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

// test_plan's frame as recorded before handles, every version explicit, returns the root
static GirValueId
record_plan_ssa(GirModule *module, const Payload *payload) {
    const GirImage imported = plan_texture(payload);
    const GirValueId texture = gir_ssa_import_image(module, &imported, GIR_ACCESS_FRAGMENT_SAMPLED);
    const GirValueId staging =
        gir_ssa_transient_buffer(module, &(GirBufferInfo){.size = payload->staging_size});
    const GirValueId uploaded =
        gir_ssa_update_buffer(module, staging, sizeof(payload->upload), payload->upload, 0);
    const GirBufferImageCopy region = plan_region(payload);
    const GirValueId filled =
        gir_ssa_copy_buffer_to_image_region(module, uploaded, texture, &region);

    const GirValueId storage =
        gir_ssa_transient_buffer(module, &(GirBufferInfo){.size = payload->storage_size});
    const GirResourceAccess async_attachments[] = {{storage, GIR_ACCESS_COMPUTE_WRITE}};
    GirValueId produced;
    gir_ssa_begin_compute(module, async_attachments, 1);
    gir_with_domain(module, GIR_DOMAIN_COMPUTE);
    gir_with_name(module, payload->name);
    gir_bind_compute_pipeline(module, ASYNC_PIPELINE);
    gir_ssa_bind_buffer(module, 0, 0, storage);
    gir_dispatch(module, payload->groups[0], payload->groups[1], payload->groups[2]);
    gir_ssa_end_compute(module, &produced);

    const GirImageInfo info = plan_target(payload);
    const GirValueId target = gir_ssa_transient_image(module, &info);
    const GirValueId cleared = gir_ssa_clear(module, target, &payload->clear);
    const GirResourceAccess attachments[] = {
        {cleared, GIR_ACCESS_COLOR_RW},
        {filled, GIR_ACCESS_FRAGMENT_SAMPLED},
        {produced, GIR_ACCESS_FRAGMENT_READ},
    };
    const GirExtent2D area = {payload->extent.width, payload->extent.height};
    const GirExternalSampler sampler = {.handle = payload->sampler};
    GirValueId rendered[3];
    gir_ssa_begin_rendering_area(module, attachments, 3, &area, 1, 0);
    gir_with_name(module, payload->name);
    gir_bind_graphics_pipeline(module, GRAPHICS_PIPELINE);
    gir_push_constant_bytes(module, 0, sizeof(payload->push), payload->push);
    gir_ssa_bind_texture(module, 0, 0, filled, &sampler);
    gir_ssa_bind_buffer(module, 0, 1, produced);
    gir_draw(module, payload->vertex_count, payload->instance_count);
    gir_record(module, draw_from_user, &payload->callback_draws, sizeof(payload->callback_draws));
    gir_ssa_end_rendering(module, rendered);

    const GirResourceAccess post_attachments[] = {{rendered[0], GIR_ACCESS_COMPUTE_RW}};
    GirValueId post;
    gir_ssa_begin_compute(module, post_attachments, 1);
    gir_bind_compute_pipeline(module, POST_PIPELINE);
    gir_ssa_dispatch_invocations_per_pixel(module, rendered[0], payload->scale);
    gir_ssa_end_compute(module, &post);

    const GirExternalSwapchain swapchain = {.handle = payload->swapchain};
    const GirValueId backbuffer = gir_ssa_acquire_next_image(
        module,
        &swapchain,
        GIR_FORMAT_BGRA8_UNORM,
        GIR_SAMPLES_1,
        &payload->swapchain_extent
    );
    const GirValueId blitted = gir_ssa_blit(module, post, backbuffer, GIR_FILTER_LINEAR);

    return gir_ssa_present(module, blitted);
}

static void
test_plan_frame_matches_the_ssa_layer(void) {
    const Payload *payloads[] = {&FIRST, &SECOND};
    for (u32 i = 0; i < 2; i++) {
        GirModule *public_module = gir_module_new();
        record_plan_public(public_module, payloads[i]);
        GirModule *ssa_module = gir_module_new();
        const GirValueId root = record_plan_ssa(ssa_module, payloads[i]);
        check_same_as_ssa(public_module, ssa_module, 1, &root);
    }
}

// writes mip 1 through one mip handle and mip 2 through another, then samples the whole image
static void
record_views_public(GirModule *module) {
    const GirValueId out = import_buffer(module, 0x40, GIR_ACCESS_NONE);
    const GirValueId image = transient_image(module, 64, 64, 3);
    const GirValueId first = gir_mip(module, image, 1);
    const GirValueId second = gir_mip(module, image, 2);

    const GirResourceAccess first_attachments[] = {{first, GIR_ACCESS_COLOR_RW}};
    gir_begin_rendering(module, first_attachments, 1);
    gir_bind_graphics_pipeline(module, DRAW_PIPELINE);
    gir_draw(module, 3, 1);
    gir_end_rendering(module);

    const GirResourceAccess second_attachments[] = {{second, GIR_ACCESS_COLOR_RW}};
    gir_begin_rendering(module, second_attachments, 1);
    gir_bind_graphics_pipeline(module, DRAW_PIPELINE);
    gir_draw(module, 6, 1);
    gir_end_rendering(module);

    const GirResourceAccess sample_attachments[] = {
        {image, GIR_ACCESS_COMPUTE_SAMPLED},
        {out, GIR_ACCESS_COMPUTE_WRITE},
    };
    gir_begin_compute(module, sample_attachments, 2);
    gir_bind_compute_pipeline(module, SAMPLE_PIPELINE);
    gir_bind_image(module, 0, 0, image);
    gir_bind_buffer(module, 0, 1, out);
    gir_dispatch(module, 8, 8, 1);
    gir_end_compute(module);
}

// the same through the SSA layer, each view taken of the version it follows, returns the root
static GirValueId
record_views_ssa(GirModule *module) {
    const GirBuffer buffer = {.external = {.handle = 0x40}, .size = 1024};
    const GirValueId out = gir_ssa_import_buffer(module, &buffer, GIR_ACCESS_NONE);
    const GirImageInfo info = {
        .extent = {64, 64, 1},
        .format = GIR_FORMAT_RGBA8_UNORM,
        .usage = GIR_IMAGE_USAGE_COLOR_ATTACHMENT | GIR_IMAGE_USAGE_SAMPLED |
                 GIR_IMAGE_USAGE_STORAGE | GIR_IMAGE_USAGE_TRANSFER_DST,
        .image_type = GIR_IMAGE_TYPE_2D,
        .mip_levels = 3,
        .array_layers = 1,
    };
    const GirValueId image = gir_ssa_transient_image(module, &info);
    const GirValueId first = gir_ssa_mip(module, image, 1);
    gir_ssa_mip(module, image, 2);

    const GirResourceAccess first_attachments[] = {{first, GIR_ACCESS_COLOR_RW}};
    GirValueId first_written;
    gir_ssa_begin_rendering(module, first_attachments, 1);
    gir_bind_graphics_pipeline(module, DRAW_PIPELINE);
    gir_draw(module, 3, 1);
    gir_ssa_end_rendering(module, &first_written);

    const GirValueId second = gir_ssa_mip(module, first_written, 2);
    const GirResourceAccess second_attachments[] = {{second, GIR_ACCESS_COLOR_RW}};
    GirValueId second_written;
    gir_ssa_begin_rendering(module, second_attachments, 1);
    gir_bind_graphics_pipeline(module, DRAW_PIPELINE);
    gir_draw(module, 6, 1);
    gir_ssa_end_rendering(module, &second_written);

    const GirValueId whole = gir_ssa_whole(module, second_written);
    const GirResourceAccess sample_attachments[] = {
        {whole, GIR_ACCESS_COMPUTE_SAMPLED},
        {out, GIR_ACCESS_COMPUTE_WRITE},
    };
    GirValueId sampled[2];
    gir_ssa_begin_compute(module, sample_attachments, 2);
    gir_bind_compute_pipeline(module, SAMPLE_PIPELINE);
    gir_ssa_bind_image(module, 0, 0, whole);
    gir_ssa_bind_buffer(module, 0, 1, out);
    gir_dispatch(module, 8, 8, 1);
    gir_ssa_end_compute(module, sampled);

    return sampled[1];
}

static void
test_views_match_the_ssa_layer(void) {
    GirModule *public_module = gir_module_new();
    record_views_public(public_module);
    GirModule *ssa_module = gir_module_new();
    const GirValueId root = record_views_ssa(ssa_module);
    check_same_as_ssa(public_module, ssa_module, 1, &root);
}

// the handles commands take besides attachments

#define COMMAND_BUFFERS 5

static const int BUILDS[1] = {0};

static const GirExternalAccelerationStructure STRUCTURE = {.handle = 9};
static const GirExternalAccelerationStructure COMPACTED = {.handle = 10};

static const GirQueryPool SIZES = {
    .external = {.handle = 0x4B},
    .type = GIR_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE,
    .count = 2,
};

static const u64 VERTEX_OFFSETS[2] = {0, 64};

static GirResourceAccess
draw_access(u32 buffer) {
    static const GirAccess ACCESSES[COMMAND_BUFFERS] = {
        GIR_ACCESS_ATTRIBUTE_READ,
        GIR_ACCESS_INDEX_READ,
        GIR_ACCESS_INDIRECT_READ,
        GIR_ACCESS_INDIRECT_READ,
        GIR_ACCESS_FRAGMENT_READ,
    };

    return (GirResourceAccess){.access = ACCESSES[buffer]};
}

// commands that take buffers beside the attachments, through the public layer
static void
record_commands_public(GirModule *module) {
    GirValueId buffers[COMMAND_BUFFERS];
    GirResourceAccess attachments[COMMAND_BUFFERS + 1];
    for (u32 i = 0; i < COMMAND_BUFFERS; i++) {
        buffers[i] = transient_buffer(module);
        gir_fill_buffer(module, buffers[i], i + 1, 0, GIR_WHOLE_SIZE);
        attachments[i] = draw_access(i);
        attachments[i].resource = buffers[i];
    }

    const GirValueId target = transient_image(module, 64, 64, 1);
    const GirValueId out = import_buffer(module, 0x48, GIR_ACCESS_NONE);
    attachments[COMMAND_BUFFERS] = (GirResourceAccess){target, GIR_ACCESS_COLOR_RW};
    gir_begin_rendering(module, attachments, COMMAND_BUFFERS + 1);
    gir_bind_graphics_pipeline(module, DRAW_PIPELINE);
    gir_push_constant_address(module, 0, buffers[4]);
    const GirValueId vertices[2] = {buffers[0], buffers[0]};
    gir_bind_vertex_buffers(module, 0, 2, vertices, VERTEX_OFFSETS);
    gir_bind_index_buffer(module, buffers[1], GIR_INDEX_TYPE_U32, 0);
    gir_draw_indexed_indirect_count(module, buffers[2], 0, buffers[3], 0, 4, 20);
    gir_end_rendering(module);

    const GirResourceAccess sample[] = {
        {buffers[2], GIR_ACCESS_INDIRECT_READ},
        {target, GIR_ACCESS_COMPUTE_SAMPLED},
        {out, GIR_ACCESS_COMPUTE_WRITE},
    };
    gir_begin_compute(module, sample, 3);
    gir_bind_compute_pipeline(module, SAMPLE_PIPELINE);
    gir_bind_image(module, 0, 0, target);
    gir_bind_buffer(module, 0, 1, out);
    gir_dispatch_indirect(module, buffers[2], 0);
    gir_end_compute(module);

    const GirValueId scratch = import_buffer(module, 0x4A, GIR_ACCESS_NONE);
    const GirValueId structure = import_buffer(module, 0x49, GIR_ACCESS_NONE);
    const GirAccelerationStructureAddress addresses[] = {
        {.kind = GIR_ACCELERATION_STRUCTURE_ADDRESS_VERTICES, .buffer = buffers[0], .offset = 16},
        {.kind = GIR_ACCELERATION_STRUCTURE_ADDRESS_SCRATCH, .buffer = scratch},
    };
    const GirResourceAccess built[] = {{structure, GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_WRITE}};
    gir_build_acceleration_structures(module, BUILDS, 1, addresses, 2, built, 1);
    const GirValueId sizes = gir_import_query_pool(module, &SIZES);
    gir_write_acceleration_structure_properties(module, structure, &STRUCTURE, sizes, 1);
    const GirValueId compacted = import_buffer(module, 0x4C, GIR_ACCESS_NONE);
    gir_copy_acceleration_structure(
        module,
        structure,
        compacted,
        &STRUCTURE,
        &COMPACTED,
        GIR_ACCELERATION_STRUCTURE_COPY_MODE_COMPACT
    );
}

// the same through the SSA layer, writing its roots to roots and returning their count
static u32
record_commands_ssa(GirModule *module, GirValueId *roots) {
    GirValueId filled[COMMAND_BUFFERS];
    GirResourceAccess attachments[COMMAND_BUFFERS + 1];
    for (u32 i = 0; i < COMMAND_BUFFERS; i++) {
        const GirValueId buffer = gir_ssa_transient_buffer(module, &(GirBufferInfo){.size = 1024});
        filled[i] = gir_ssa_fill_buffer(module, buffer, i + 1, 0, GIR_WHOLE_SIZE);
        attachments[i] = draw_access(i);
        attachments[i].resource = filled[i];
    }

    const GirImageInfo info = {
        .extent = {64, 64, 1},
        .format = GIR_FORMAT_RGBA8_UNORM,
        .usage = GIR_IMAGE_USAGE_COLOR_ATTACHMENT | GIR_IMAGE_USAGE_SAMPLED |
                 GIR_IMAGE_USAGE_STORAGE | GIR_IMAGE_USAGE_TRANSFER_DST,
        .image_type = GIR_IMAGE_TYPE_2D,
        .mip_levels = 1,
        .array_layers = 1,
    };
    const GirValueId target = gir_ssa_transient_image(module, &info);
    const GirBuffer out_buffer = {.external = {.handle = 0x48}, .size = 1024};
    const GirValueId out = gir_ssa_import_buffer(module, &out_buffer, GIR_ACCESS_NONE);
    attachments[COMMAND_BUFFERS] = (GirResourceAccess){target, GIR_ACCESS_COLOR_RW};
    GirValueId rendered[COMMAND_BUFFERS + 1];
    gir_ssa_begin_rendering(module, attachments, COMMAND_BUFFERS + 1);
    gir_bind_graphics_pipeline(module, DRAW_PIPELINE);
    gir_ssa_push_constant_address(module, 0, filled[4]);
    const GirValueId vertices[2] = {filled[0], filled[0]};
    gir_ssa_bind_vertex_buffers(module, 0, 2, vertices, VERTEX_OFFSETS);
    gir_ssa_bind_index_buffer(module, filled[1], GIR_INDEX_TYPE_U32, 0);
    gir_ssa_draw_indexed_indirect_count(module, filled[2], 0, filled[3], 0, 4, 20);
    gir_ssa_end_rendering(module, rendered);

    const GirResourceAccess sample[] = {
        {filled[2], GIR_ACCESS_INDIRECT_READ},
        {rendered[COMMAND_BUFFERS], GIR_ACCESS_COMPUTE_SAMPLED},
        {out, GIR_ACCESS_COMPUTE_WRITE},
    };
    GirValueId sampled[3];
    gir_ssa_begin_compute(module, sample, 3);
    gir_bind_compute_pipeline(module, SAMPLE_PIPELINE);
    gir_ssa_bind_image(module, 0, 0, rendered[COMMAND_BUFFERS]);
    gir_ssa_bind_buffer(module, 0, 1, out);
    gir_ssa_dispatch_indirect(module, filled[2], 0);
    gir_ssa_end_compute(module, sampled);

    const GirBuffer scratch_buffer = {.external = {.handle = 0x4A}, .size = 1024};
    const GirValueId scratch = gir_ssa_import_buffer(module, &scratch_buffer, GIR_ACCESS_NONE);
    const GirBuffer structure_buffer = {.external = {.handle = 0x49}, .size = 1024};
    const GirValueId structure = gir_ssa_import_buffer(module, &structure_buffer, GIR_ACCESS_NONE);
    const GirAccelerationStructureAddress addresses[] = {
        {.kind = GIR_ACCELERATION_STRUCTURE_ADDRESS_VERTICES, .buffer = filled[0], .offset = 16},
        {.kind = GIR_ACCELERATION_STRUCTURE_ADDRESS_SCRATCH, .buffer = scratch},
    };
    const GirResourceAccess resources[] = {
        {structure, GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_WRITE},
    };
    GirValueId built;
    gir_ssa_build_acceleration_structures(module, BUILDS, 1, addresses, 2, resources, 1, &built);
    const GirValueId sizes = gir_ssa_import_query_pool(module, &SIZES);
    const GirValueId measured =
        gir_ssa_write_acceleration_structure_properties(module, built, &STRUCTURE, sizes, 1);
    const GirBuffer compacted_buffer = {.external = {.handle = 0x4C}, .size = 1024};
    const GirValueId compacted = gir_ssa_import_buffer(module, &compacted_buffer, GIR_ACCESS_NONE);
    roots[0] = sampled[2];
    roots[1] = gir_ssa_copy_acceleration_structure(
        module,
        measured,
        compacted,
        &STRUCTURE,
        &COMPACTED,
        GIR_ACCELERATION_STRUCTURE_COPY_MODE_COMPACT
    );

    return 2;
}

static void
test_commands_take_handles_as_the_ssa_layer_takes_values(void) {
    GirModule *public_module = gir_module_new();
    record_commands_public(public_module);
    CHECK(public_module->errors == 0);
    GirModule *ssa_module = gir_module_new();
    GirValueId roots[2];
    const u32 roots_len = record_commands_ssa(ssa_module, roots);
    check_same_as_ssa(public_module, ssa_module, roots_len, roots);
}

// copies, resolves and a query pool between passes

static const GirBufferCopy BUFFER_REGION = {.src_offset = 16, .dst_offset = 32, .size = 64};

static const GirImageCopy IMAGE_REGION = {
    .layer_count = 1,
    .dst_offset = {4, 4, 0},
    .extent = {8, 8, 1},
};

static const GirBufferImageCopy READBACK_REGION = {
    .buffer_offset = 64,
    .image_extent = {8, 8, 1},
    .layer_count = 1,
};

static GirImageInfo
small_image_info(u32 size, u32 mip_levels, GirSamples samples) {
    return (GirImageInfo){
        .extent = {size, size, 1},
        .format = GIR_FORMAT_RGBA8_UNORM,
        .usage = GIR_IMAGE_USAGE_COLOR_ATTACHMENT | GIR_IMAGE_USAGE_SAMPLED |
                 GIR_IMAGE_USAGE_STORAGE | GIR_IMAGE_USAGE_TRANSFER_SRC |
                 GIR_IMAGE_USAGE_TRANSFER_DST,
        .image_type = GIR_IMAGE_TYPE_2D,
        .mip_levels = mip_levels,
        .array_layers = 1,
        .samples = samples,
    };
}

static void
record_copies_public(GirModule *module) {
    const GirValueId source = transient_buffer(module);
    gir_fill_buffer(module, source, 7, 0, GIR_WHOLE_SIZE);
    const GirValueId copied = import_buffer(module, 0x60, GIR_ACCESS_NONE);
    gir_copy_buffer(module, source, copied, GIR_NULLPTR);
    gir_copy_buffer(module, source, copied, &BUFFER_REGION);

    const GirImageInfo info = small_image_info(16, 1, GIR_SAMPLES_1);
    const GirValueId first = gir_transient_image(module, &info);
    gir_clear(module, first, &FIRST.clear);
    const GirValueId second = gir_transient_image(module, &info);
    gir_copy_image(module, first, second);
    gir_copy_image_region(module, first, second, &IMAGE_REGION);
    gir_copy_buffer_to_image(module, source, second);
    const GirValueId readback = import_buffer(module, 0x61, GIR_ACCESS_NONE);
    gir_copy_image_to_buffer_region(module, second, readback, &READBACK_REGION);

    const GirImageInfo multisampled_info = small_image_info(16, 1, GIR_SAMPLES_4);
    const GirValueId multisampled = gir_transient_image(module, &multisampled_info);
    gir_clear(module, multisampled, &FIRST.clear);
    const GirValueId resolved = gir_transient_image(module, &info);
    gir_resolve(module, multisampled, resolved);
    const GirValueId partial = gir_transient_image(module, &info);
    gir_resolve_region(module, multisampled, partial, &IMAGE_REGION);
    gir_keep(module, resolved);
    gir_keep(module, partial);

    const GirValueId pool =
        gir_transient_query_pool(module, GIR_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE, 2);
    const GirValueId structure = import_buffer(module, 0x62, GIR_ACCESS_NONE);
    gir_write_acceleration_structure_properties(module, structure, &STRUCTURE, pool, 0);
    gir_keep(module, pool);
}

static u32
record_copies_ssa(GirModule *module, GirValueId *roots) {
    const GirValueId buffer = gir_ssa_transient_buffer(module, &(GirBufferInfo){.size = 1024});
    const GirValueId source = gir_ssa_fill_buffer(module, buffer, 7, 0, GIR_WHOLE_SIZE);
    const GirBuffer copied_buffer = {.external = {.handle = 0x60}, .size = 1024};
    const GirValueId imported = gir_ssa_import_buffer(module, &copied_buffer, GIR_ACCESS_NONE);
    const GirValueId copied = gir_ssa_copy_buffer(module, source, imported, GIR_NULLPTR);
    const GirValueId copied_region = gir_ssa_copy_buffer(module, source, copied, &BUFFER_REGION);

    const GirImageInfo info = small_image_info(16, 1, GIR_SAMPLES_1);
    const GirValueId first = gir_ssa_transient_image(module, &info);
    const GirValueId cleared = gir_ssa_clear(module, first, &FIRST.clear);
    const GirValueId second = gir_ssa_transient_image(module, &info);
    const GirValueId image_copied = gir_ssa_copy_image(module, cleared, second);
    const GirValueId image_region =
        gir_ssa_copy_image_region(module, cleared, image_copied, &IMAGE_REGION);
    const GirValueId from_buffer = gir_ssa_copy_buffer_to_image(module, source, image_region);
    const GirBuffer readback_buffer = {.external = {.handle = 0x61}, .size = 1024};
    const GirValueId readback_import =
        gir_ssa_import_buffer(module, &readback_buffer, GIR_ACCESS_NONE);
    const GirValueId readback =
        gir_ssa_copy_image_to_buffer_region(module, from_buffer, readback_import, &READBACK_REGION);

    const GirImageInfo multisampled_info = small_image_info(16, 1, GIR_SAMPLES_4);
    const GirValueId multisampled = gir_ssa_transient_image(module, &multisampled_info);
    const GirValueId multisampled_cleared = gir_ssa_clear(module, multisampled, &FIRST.clear);
    const GirValueId target = gir_ssa_transient_image(module, &info);
    const GirValueId resolved = gir_ssa_resolve(module, multisampled_cleared, target);
    const GirValueId partial_target = gir_ssa_transient_image(module, &info);
    const GirValueId partial =
        gir_ssa_resolve_region(module, multisampled_cleared, partial_target, &IMAGE_REGION);

    const GirValueId pool = gir_ssa_transient_query_pool(
        module,
        GIR_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE,
        2
    );
    const GirBuffer structure_buffer = {.external = {.handle = 0x62}, .size = 1024};
    const GirValueId structure = gir_ssa_import_buffer(module, &structure_buffer, GIR_ACCESS_NONE);
    const GirValueId measured =
        gir_ssa_write_acceleration_structure_properties(module, structure, &STRUCTURE, pool, 0);
    roots[0] = copied_region;
    roots[1] = readback;
    roots[2] = resolved;
    roots[3] = partial;
    roots[4] = measured;

    return 5;
}

static void
test_copies_resolves_and_query_pools_match_the_ssa_layer(void) {
    GirModule *public_module = gir_module_new();
    record_copies_public(public_module);
    CHECK(public_module->errors == 0);
    GirModule *ssa_module = gir_module_new();
    GirValueId roots[5];
    const u32 roots_len = record_copies_ssa(ssa_module, roots);
    check_same_as_ssa(public_module, ssa_module, roots_len, roots);
}

// binds of every descriptor kind, a view handle taken before the image is written

static const GirExternalBufferView TEXEL_VIEW = {.handle = 0x6A};

static const GirSubresource FIRST_MIP = {
    .base_level = 0,
    .level_count = 1,
    .base_layer = 0,
    .layer_count = 1,
};

static void
record_binds_public(GirModule *module) {
    const GirImageInfo info = small_image_info(16, 1, GIR_SAMPLES_1);
    const GirValueId image = gir_transient_image(module, &info);
    const GirValueId ranged = import_buffer(module, 0x63, GIR_ACCESS_NONE);
    const GirValueId texels = transient_buffer(module);
    const GirValueId backing = import_buffer(module, 0x64, GIR_ACCESS_NONE);
    const GirValueId view =
        gir_view(module, image, &FIRST_MIP, GIR_FORMAT_RGBA8_UNORM, GIR_IMAGE_VIEW_TYPE_2D);

    const GirResourceAccess attachments[] = {
        {image, GIR_ACCESS_COMPUTE_WRITE},
        {ranged, GIR_ACCESS_COMPUTE_WRITE},
        {texels, GIR_ACCESS_COMPUTE_WRITE},
        {backing, GIR_ACCESS_COMPUTE_ACCELERATION_STRUCTURE_READ},
    };
    gir_begin_compute(module, attachments, 4);
    gir_bind_compute_pipeline(module, BIND_PIPELINE);
    gir_bind_image_format(module, 0, 0, image, GIR_FORMAT_RGBA8_UINT);
    gir_bind_buffer_range(module, 0, 1, ranged, 256, 128);
    gir_bind_texel_buffer(module, 0, 2, texels, &TEXEL_VIEW);
    gir_bind_acceleration_structure(module, 0, 3, backing, &STRUCTURE);
    gir_dispatch_invocations_per_element(module, ranged, 16, 0.5f);
    gir_end_compute(module);
    gir_keep(module, image);
    gir_keep(module, texels);

    // the pass wrote the image, so the view handle lowers to a view of the new version
    const GirValueId out = import_buffer(module, 0x65, GIR_ACCESS_NONE);
    const GirResourceAccess sample[] = {
        {view, GIR_ACCESS_COMPUTE_SAMPLED},
        {out, GIR_ACCESS_COMPUTE_WRITE},
    };
    gir_begin_compute(module, sample, 2);
    gir_bind_compute_pipeline(module, SAMPLE_PIPELINE);
    gir_bind_image(module, 0, 0, view);
    gir_bind_buffer(module, 0, 1, out);
    gir_dispatch(module, 8, 8, 1);
    gir_end_compute(module);
}

static u32
record_binds_ssa(GirModule *module, GirValueId *roots) {
    const GirImageInfo info = small_image_info(16, 1, GIR_SAMPLES_1);
    const GirValueId image = gir_ssa_transient_image(module, &info);
    const GirBuffer ranged_buffer = {.external = {.handle = 0x63}, .size = 1024};
    const GirValueId ranged = gir_ssa_import_buffer(module, &ranged_buffer, GIR_ACCESS_NONE);
    const GirValueId texels = gir_ssa_transient_buffer(module, &(GirBufferInfo){.size = 1024});
    const GirBuffer backing_buffer = {.external = {.handle = 0x64}, .size = 1024};
    const GirValueId backing = gir_ssa_import_buffer(module, &backing_buffer, GIR_ACCESS_NONE);
    gir_ssa_view(module, image, &FIRST_MIP, GIR_FORMAT_RGBA8_UNORM, GIR_IMAGE_VIEW_TYPE_2D);

    const GirResourceAccess attachments[] = {
        {image, GIR_ACCESS_COMPUTE_WRITE},
        {ranged, GIR_ACCESS_COMPUTE_WRITE},
        {texels, GIR_ACCESS_COMPUTE_WRITE},
        {backing, GIR_ACCESS_COMPUTE_ACCELERATION_STRUCTURE_READ},
    };
    GirValueId written[4];
    gir_ssa_begin_compute(module, attachments, 4);
    gir_bind_compute_pipeline(module, BIND_PIPELINE);
    gir_ssa_bind_image_format(module, 0, 0, image, GIR_FORMAT_RGBA8_UINT);
    gir_ssa_bind_buffer_range(module, 0, 1, ranged, 256, 128);
    gir_ssa_bind_texel_buffer(module, 0, 2, texels, &TEXEL_VIEW);
    gir_ssa_bind_acceleration_structure(module, 0, 3, backing, &STRUCTURE);
    gir_ssa_dispatch_invocations_per_element(module, ranged, 16, 0.5f);
    gir_ssa_end_compute(module, written);

    const GirBuffer out_buffer = {.external = {.handle = 0x65}, .size = 1024};
    const GirValueId out = gir_ssa_import_buffer(module, &out_buffer, GIR_ACCESS_NONE);
    const GirValueId view =
        gir_ssa_view(module, written[0], &FIRST_MIP, GIR_FORMAT_RGBA8_UNORM, GIR_IMAGE_VIEW_TYPE_2D);
    const GirResourceAccess sample[] = {
        {view, GIR_ACCESS_COMPUTE_SAMPLED},
        {out, GIR_ACCESS_COMPUTE_WRITE},
    };
    GirValueId sampled[2];
    gir_ssa_begin_compute(module, sample, 2);
    gir_bind_compute_pipeline(module, SAMPLE_PIPELINE);
    gir_ssa_bind_image(module, 0, 0, view);
    gir_ssa_bind_buffer(module, 0, 1, out);
    gir_dispatch(module, 8, 8, 1);
    gir_ssa_end_compute(module, sampled);
    roots[0] = written[0];
    roots[1] = written[1];
    roots[2] = written[2];
    roots[3] = sampled[1];

    return 4;
}

static void
test_binds_and_views_match_the_ssa_layer(void) {
    GirModule *public_module = gir_module_new();
    record_binds_public(public_module);
    CHECK(public_module->errors == 0);
    GirModule *ssa_module = gir_module_new();
    GirValueId roots[4];
    const u32 roots_len = record_binds_ssa(ssa_module, roots);
    check_same_as_ssa(public_module, ssa_module, roots_len, roots);
}

// every indirect draw, with a single vertex buffer bind

#define INDIRECT_BUFFERS 4

static void
record_indirect_public(GirModule *module) {
    GirValueId buffers[INDIRECT_BUFFERS];
    GirResourceAccess attachments[INDIRECT_BUFFERS + 1];
    for (u32 i = 0; i < INDIRECT_BUFFERS; i++) {
        buffers[i] = transient_buffer(module);
        gir_fill_buffer(module, buffers[i], i + 1, 0, GIR_WHOLE_SIZE);
        attachments[i] = draw_access(i);
        attachments[i].resource = buffers[i];
    }

    const GirImageInfo info = small_image_info(64, 1, GIR_SAMPLES_1);
    const GirValueId target = gir_transient_image(module, &info);
    attachments[INDIRECT_BUFFERS] = (GirResourceAccess){target, GIR_ACCESS_COLOR_RW};
    gir_begin_rendering(module, attachments, INDIRECT_BUFFERS + 1);
    gir_bind_graphics_pipeline(module, DRAW_PIPELINE);
    gir_bind_vertex_buffer(module, 1, buffers[0], 32);
    gir_bind_index_buffer(module, buffers[1], GIR_INDEX_TYPE_U32, 0);
    gir_draw_indirect(module, buffers[2], 3, 0, 16);
    gir_draw_indexed_indirect(module, buffers[2], 2, 64, 20);
    gir_draw_indirect_count(module, buffers[2], 128, buffers[3], 8, 4, 16);
    gir_draw_mesh_tasks_indirect(module, buffers[2], 2, 192, 12);
    gir_draw_mesh_tasks_indirect_count(module, buffers[2], 256, buffers[3], 0, 8, 12);
    gir_end_rendering(module);
    gir_keep(module, target);
}

static u32
record_indirect_ssa(GirModule *module, GirValueId *roots) {
    GirValueId filled[INDIRECT_BUFFERS];
    GirResourceAccess attachments[INDIRECT_BUFFERS + 1];
    for (u32 i = 0; i < INDIRECT_BUFFERS; i++) {
        const GirValueId buffer = gir_ssa_transient_buffer(module, &(GirBufferInfo){.size = 1024});
        filled[i] = gir_ssa_fill_buffer(module, buffer, i + 1, 0, GIR_WHOLE_SIZE);
        attachments[i] = draw_access(i);
        attachments[i].resource = filled[i];
    }

    const GirImageInfo info = small_image_info(64, 1, GIR_SAMPLES_1);
    const GirValueId target = gir_ssa_transient_image(module, &info);
    attachments[INDIRECT_BUFFERS] = (GirResourceAccess){target, GIR_ACCESS_COLOR_RW};
    GirValueId rendered[INDIRECT_BUFFERS + 1];
    gir_ssa_begin_rendering(module, attachments, INDIRECT_BUFFERS + 1);
    gir_bind_graphics_pipeline(module, DRAW_PIPELINE);
    gir_ssa_bind_vertex_buffer(module, 1, filled[0], 32);
    gir_ssa_bind_index_buffer(module, filled[1], GIR_INDEX_TYPE_U32, 0);
    gir_ssa_draw_indirect(module, filled[2], 3, 0, 16);
    gir_ssa_draw_indexed_indirect(module, filled[2], 2, 64, 20);
    gir_ssa_draw_indirect_count(module, filled[2], 128, filled[3], 8, 4, 16);
    gir_ssa_draw_mesh_tasks_indirect(module, filled[2], 2, 192, 12);
    gir_ssa_draw_mesh_tasks_indirect_count(module, filled[2], 256, filled[3], 0, 8, 12);
    gir_ssa_end_rendering(module, rendered);
    roots[0] = rendered[INDIRECT_BUFFERS];

    return 1;
}

static void
test_indirect_draws_match_the_ssa_layer(void) {
    GirModule *public_module = gir_module_new();
    record_indirect_public(public_module);
    CHECK(public_module->errors == 0);
    GirModule *ssa_module = gir_module_new();
    GirValueId roots[1];
    const u32 roots_len = record_indirect_ssa(ssa_module, roots);
    check_same_as_ssa(public_module, ssa_module, roots_len, roots);
}

// a write after a read

static char *
run_read_then_write(GIR_BOOL is_write_listed_first) {
    GirModule *module = gir_module_new();
    const GirValueId shared = transient_buffer(module);
    const GirValueId read = transient_buffer(module);
    const GirValueId out = import_buffer(module, 0x41, GIR_ACCESS_NONE);

    const GirResourceAccess produce[] = {{shared, GIR_ACCESS_COMPUTE_WRITE}};
    compute_pass(module, produce, 1, 11, 1);
    const GirResourceAccess reader[] = {
        {shared, GIR_ACCESS_COMPUTE_READ},
        {read, GIR_ACCESS_COMPUTE_WRITE},
    };
    compute_pass(module, reader, 2, 12, 1);
    const GirResourceAccess writer[] = {{shared, GIR_ACCESS_COMPUTE_WRITE}};
    compute_pass(module, writer, 1, 13, 1);

    const GirResourceAccess shared_first[] = {
        {shared, GIR_ACCESS_COMPUTE_READ},
        {read, GIR_ACCESS_COMPUTE_READ},
        {out, GIR_ACCESS_COMPUTE_WRITE},
    };
    const GirResourceAccess read_first[] = {
        {read, GIR_ACCESS_COMPUTE_READ},
        {shared, GIR_ACCESS_COMPUTE_READ},
        {out, GIR_ACCESS_COMPUTE_WRITE},
    };
    compute_pass(module, is_write_listed_first ? shared_first : read_first, 3, 14, 1);

    return run_public(module);
}

static void
test_a_read_runs_before_a_later_write(void) {
    for (u32 i = 0; i < 2; i++) {
        char *log = run_read_then_write(i == 0);
        const long produce = position_of(log, "x=11 y=1 z=1");
        const long reader = position_of(log, "x=12 y=1 z=1");
        const long writer = position_of(log, "x=13 y=1 z=1");
        const long consumer = position_of(log, "x=14 y=1 z=1");
        CHECK(produce >= 0 && reader >= 0 && writer >= 0 && consumer >= 0);
        CHECK(produce < reader && reader < writer && writer < consumer);
        free(log);
    }
}

// reads do not chain

static void
test_reads_do_not_chain(void) {
    GirModule *module = gir_module_new();
    const GirValueId shared = transient_buffer(module);
    const GirValueId first_out = import_buffer(module, 0x42, GIR_ACCESS_NONE);
    const GirValueId second_out = import_buffer(module, 0x43, GIR_ACCESS_NONE);
    const GirResourceAccess produce[] = {{shared, GIR_ACCESS_COMPUTE_WRITE}};
    compute_pass(module, produce, 1, 21, 1);
    const GirResourceAccess first[] = {
        {shared, GIR_ACCESS_COMPUTE_READ},
        {first_out, GIR_ACCESS_COMPUTE_WRITE},
    };
    compute_pass(module, first, 2, 22, 1);
    const GirResourceAccess second[] = {
        {shared, GIR_ACCESS_COMPUTE_READ},
        {second_out, GIR_ACCESS_COMPUTE_WRITE},
    };
    compute_pass(module, second, 2, 23, 1);

    const GirValueId producer = nth_of_kind(module, GIR_IR_BEGIN_COMPUTE, 0);
    const GirValueId first_begin = nth_of_kind(module, GIR_IR_BEGIN_COMPUTE, 1);
    const GirValueId second_begin = nth_of_kind(module, GIR_IR_BEGIN_COMPUTE, 2);
    const GirBeginCompute *a = &gir_module_get(module, first_begin)->begin_compute;
    const GirBeginCompute *b = &gir_module_get(module, second_begin)->begin_compute;
    CHECK(a->attachments_len == 2 && b->attachments_len == 2);
    // both read the version the producer wrote, which neither of them makes anew
    CHECK(a->attachments[0].resource == b->attachments[0].resource);
    CHECK(gir_module_get(module, a->attachments[0].resource)->kind == GIR_IR_PASS_RESULT);
    CHECK(depends_on(module, first_begin, producer));
    CHECK(depends_on(module, second_begin, producer));
    const GirValueId first_end = nth_of_kind(module, GIR_IR_END_COMPUTE, 1);
    const GirValueId second_end = nth_of_kind(module, GIR_IR_END_COMPUTE, 2);
    CHECK(!depends_on(module, second_end, first_begin));
    CHECK(!depends_on(module, first_end, second_begin));

    char *log = run_public(module);
    CHECK(position_of(log, "x=22 y=1 z=1") >= 0 && position_of(log, "x=23 y=1 z=1") >= 0);
    free(log);
}

// view handles

static void
test_a_bound_view_handle_is_the_attachment(void) {
    GirModule *module = gir_module_new();
    const GirValueId out = import_buffer(module, 0x44, GIR_ACCESS_NONE);
    const GirValueId image = transient_image(module, 64, 64, 2);
    const GirValueId mip = gir_mip(module, image, 1);
    // the clear moves the image on, so the pass views the cleared version
    gir_clear(module, image, &(GirClearValue){.color_f32 = {1.0f, 0.0f, 0.0f, 1.0f}});

    const GirResourceAccess attachments[] = {
        {mip, GIR_ACCESS_COMPUTE_SAMPLED},
        {out, GIR_ACCESS_COMPUTE_WRITE},
    };
    gir_begin_compute(module, attachments, 2);
    gir_bind_compute_pipeline(module, SAMPLE_PIPELINE);
    const u32 views = count_of_kind(module, GIR_IR_VIEW);
    gir_bind_image(module, 0, 0, mip);
    gir_bind_buffer(module, 0, 1, out);
    CHECK(count_of_kind(module, GIR_IR_VIEW) == views);
    gir_dispatch(module, 31, 1, 1);
    gir_end_compute(module);

    const GirBeginCompute *begin =
        &gir_module_get(module, nth_of_kind(module, GIR_IR_BEGIN_COMPUTE, 0))->begin_compute;
    const GirValueId attachment = begin->attachments[0].resource;
    const GirIR *viewed = gir_module_get(module, attachment);
    // a view of the clear, not the mip handle's own view of the image as it was made
    CHECK(attachment != mip && viewed->kind == GIR_IR_VIEW);
    CHECK(gir_module_get(module, viewed->view.image)->kind == GIR_IR_CLEAR);
    CHECK(viewed->view.range.base_level == 1 && viewed->view.range.level_count == 1);
    const GirIR *bound = gir_module_get(module, nth_of_kind(module, GIR_IR_WRITE_DESCRIPTOR, 0));
    CHECK(bound->write_descriptor.descriptor.image == attachment);

    char *log = run_public(module);
    CHECK(position_of(log, "x=31 y=1 z=1") >= 0);
    free(log);
}

static void
test_a_whole_read_follows_writes_through_mips(void) {
    GirModule *module = gir_module_new();
    record_views_public(module);
    const GirValueId first_end = nth_of_kind(module, GIR_IR_END_RENDERING, 0);
    const GirValueId second_end = nth_of_kind(module, GIR_IR_END_RENDERING, 1);
    const GirValueId sample = nth_of_kind(module, GIR_IR_BEGIN_COMPUTE, 0);
    CHECK(depends_on(module, sample, first_end));
    CHECK(depends_on(module, sample, second_end));
    gir_module_free(module);
}

// the second pass chains on the first through the image's tip, but the mips don't overlap
static void
test_writes_to_separate_mips_need_no_barrier_between_them(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = transient_image(module, 64, 64, 2);
    GirValueId begins[2];
    for (u32 level = 0; level < 2; level++) {
        const GirResourceAccess attachments[] = {
            {gir_mip(module, image, level), GIR_ACCESS_COMPUTE_WRITE},
        };
        gir_begin_compute(module, attachments, 1);
        begins[level] = module->pass.begin;
        gir_bind_compute_pipeline(module, 63);
        gir_dispatch(module, 1, 1, 1);
        gir_end_compute(module);
    }

    gir_export_to(module, image, GIR_ACCESS_FRAGMENT_SAMPLED, GIR_DOMAIN_GRAPHICS);
    CHECK(depends_on(module, begins[1], nth_of_kind(module, GIR_IR_END_COMPUTE, 0)));

    GirProgram *program = gir_module_compile(module, &PIPELINES);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        GIR_BOOL is_between = false;
        GIR_BOOL has_sync_between = false;
        for (usize i = 0; i < program->instructions_len; i++) {
            const GirValueId id = program->instructions[i];
            if (id == begins[0]) {
                is_between = true;
            } else if (id == begins[1]) {
                is_between = false;
            } else if (is_between && id >= module->instructions.len) {
                has_sync_between = true;
            }
        }

        CHECK(!has_sync_between);
        gir_program_free(program);
    }

    gir_module_free(module);
}

// clear folding

static const GirClearValue GREEN = {.color_f32 = {0.0f, 1.0f, 0.0f, 1.0f}};

// how a clear to GREEN shows in the log once it is folded into the pass that renders the image
static const char *const GREEN_LOAD = "load_op=1,clear=0x000000000000803f000000000000803f";

// the handle a frame clears and renders to, out of an image with mip_levels levels
typedef GirValueId (*TargetFn)(GirModule *module, GirValueId image);

static GirValueId
target_root(GirModule *module, GirValueId image) {
    (void)module;

    return image;
}

static GirValueId
target_mip(GirModule *module, GirValueId image) {
    return gir_mip(module, image, 1);
}

static GirValueId
target_subrange(GirModule *module, GirValueId image) {
    return gir_subrange(module, image, 0, GIR_REMAINING, 0, GIR_REMAINING);
}

// the final sample keeps the rendering
static GirModule *
record_clear_then_render(TargetFn target_of, u32 mip_levels) {
    GirModule *module = gir_module_new();
    const GirValueId out = import_buffer(module, 0x45, GIR_ACCESS_NONE);
    const GirValueId image = transient_image(module, 64, 32, mip_levels);
    const GirValueId target = target_of(module, image);
    gir_clear(module, target, &GREEN);
    const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COLOR_RW}};
    gir_begin_rendering(module, attachments, 1);
    gir_bind_graphics_pipeline(module, DRAW_PIPELINE);
    gir_draw(module, 3, 1);
    gir_end_rendering(module);

    const GirResourceAccess sample[] = {
        {image, GIR_ACCESS_COMPUTE_SAMPLED},
        {out, GIR_ACCESS_COMPUTE_WRITE},
    };
    compute_pass(module, sample, 2, 41, 1);

    return module;
}

// the pass renders to the clear itself, which is what lets the compiler fold it
static void
check_renders_to_the_clear(const GirModule *module) {
    const GirBeginRendering *begin =
        &gir_module_get(module, nth_of_kind(module, GIR_IR_BEGIN_RENDERING, 0))->begin_rendering;
    CHECK(begin->attachments_len == 1 && begin->attachments[0].is_covered);
    CHECK(gir_module_get(module, begin->attachments[0].resource)->kind == GIR_IR_CLEAR);
}

static void
test_a_clear_folds_through_a_handle(void) {
    // the compiler folds a clear of a whole image of one level and one layer
    const TargetFn folded[] = {target_root, target_subrange};
    for (u32 i = 0; i < 2; i++) {
        GirModule *module = record_clear_then_render(folded[i], 1);
        check_renders_to_the_clear(module);
        char *log = run_public(module);
        CHECK(position_of(log, GREEN_LOAD) >= 0);
        CHECK(position_of(log, "cmd_clear_image") < 0);
        free(log);
    }
}

// the mip case through the SSA layer
static GirValueId
record_mip_clear_ssa(GirModule *module) {
    const GirBuffer buffer = {.external = {.handle = 0x45}, .size = 1024};
    const GirValueId out = gir_ssa_import_buffer(module, &buffer, GIR_ACCESS_NONE);
    const GirImageInfo info = {
        .extent = {64, 32, 1},
        .format = GIR_FORMAT_RGBA8_UNORM,
        .usage = GIR_IMAGE_USAGE_COLOR_ATTACHMENT | GIR_IMAGE_USAGE_SAMPLED |
                 GIR_IMAGE_USAGE_STORAGE | GIR_IMAGE_USAGE_TRANSFER_DST,
        .image_type = GIR_IMAGE_TYPE_2D,
        .mip_levels = 2,
        .array_layers = 1,
    };
    const GirValueId image = gir_ssa_transient_image(module, &info);
    const GirValueId cleared = gir_ssa_clear(module, gir_ssa_mip(module, image, 1), &GREEN);
    const GirResourceAccess attachments[] = {{cleared, GIR_ACCESS_COLOR_RW}};
    GirValueId rendered;
    gir_ssa_begin_rendering(module, attachments, 1);
    gir_bind_graphics_pipeline(module, DRAW_PIPELINE);
    gir_draw(module, 3, 1);
    gir_ssa_end_rendering(module, &rendered);

    const GirValueId whole = gir_ssa_whole(module, rendered);
    const GirResourceAccess sample[] = {
        {whole, GIR_ACCESS_COMPUTE_SAMPLED},
        {out, GIR_ACCESS_COMPUTE_WRITE},
    };
    GirValueId sampled[2];
    gir_ssa_begin_compute(module, sample, 2);
    gir_dispatch(module, 41, 1, 1);
    gir_ssa_end_compute(module, sampled);

    return sampled[1];
}

static void
test_a_clear_through_a_mip_handle_is_rendered_to(void) {
    GirModule *module = record_clear_then_render(target_mip, 2);
    check_renders_to_the_clear(module);
    GirModule *ssa_module = gir_module_new();
    const GirValueId root = record_mip_clear_ssa(ssa_module);
    // a clear of one level of a larger image is not folded, by the SSA layer either
    check_same_as_ssa(module, ssa_module, 1, &root);
}

// what a frame keeps

static void
test_an_imported_write_is_kept(void) {
    GirModule *module = gir_module_new();
    const GirValueId imported = import_buffer(module, 0x46, GIR_ACCESS_NONE);
    const GirResourceAccess attachments[] = {{imported, GIR_ACCESS_COMPUTE_WRITE}};
    compute_pass(module, attachments, 1, 51, 7);

    char *log = run_public(module);
    CHECK(position_of(log, "x=51 y=7 z=1") >= 0);
    free(log);
}

static char *
run_transient_write(GIR_BOOL is_kept) {
    GirModule *module = gir_module_new();
    const GirValueId imported = import_buffer(module, 0x47, GIR_ACCESS_NONE);
    const GirValueId transient = transient_buffer(module);
    const GirResourceAccess unread[] = {{transient, GIR_ACCESS_COMPUTE_WRITE}};
    compute_pass(module, unread, 1, 52, 7);
    const GirResourceAccess seen[] = {{imported, GIR_ACCESS_COMPUTE_WRITE}};
    compute_pass(module, seen, 1, 53, 7);
    if (is_kept) {
        gir_keep(module, transient);
    }

    return run_public(module);
}

static void
test_an_unread_transient_write_is_dropped_unless_kept(void) {
    char *dropped = run_transient_write(false);
    CHECK(position_of(dropped, "x=53 y=7 z=1") >= 0);
    CHECK(position_of(dropped, "x=52 y=7 z=1") < 0);
    free(dropped);

    char *kept = run_transient_write(true);
    CHECK(position_of(kept, "x=52 y=7 z=1") >= 0);
    CHECK(position_of(kept, "x=53 y=7 z=1") >= 0);
    free(kept);
}

// imports of one resource

static void
test_an_import_twice_is_one_resource(void) {
    GirModule *module = gir_module_new();
    const GirValueId first = import_buffer(module, 0x77, GIR_ACCESS_NONE);
    const GirValueId out = import_buffer(module, 0x78, GIR_ACCESS_NONE);
    const GirValueId second = import_buffer(module, 0x77, GIR_ACCESS_NONE);
    CHECK(first == second && first != out);
    const GirBuffer offset = {.external = {.handle = 0x77}, .offset = 256, .size = 1024};
    CHECK(gir_import_buffer(module, &offset, GIR_ACCESS_NONE) != first);

    const GirImage image = {
        .external = {.handle = 0x90, .view = 0x91},
        .extent = {16, 16, 0},
        .format = GIR_FORMAT_RGBA8_UNORM,
        .image_type = GIR_IMAGE_TYPE_2D,
        .view_type = GIR_IMAGE_VIEW_TYPE_2D,
        .usage = GIR_IMAGE_USAGE_SAMPLED,
        .level_count = 1,
        .layer_count = 1,
    };
    const GirValueId image_first = gir_import_image(module, &image, GIR_ACCESS_NONE);
    // the defaults filled in make no difference
    GirImage defaulted = image;
    defaulted.extent.depth = 1;
    defaulted.samples = GIR_SAMPLES_1;
    CHECK(gir_import_image(module, &defaulted, GIR_ACCESS_NONE) == image_first);
    const GirQueryPool pool = {.external = {.handle = 0x95}, .type = 1, .count = 4};
    CHECK(gir_import_query_pool(module, &pool) == gir_import_query_pool(module, &pool));

    const GirResourceAccess write[] = {{first, GIR_ACCESS_COMPUTE_WRITE}};
    compute_pass(module, write, 1, 61, 1);
    const GirResourceAccess read[] = {
        {second, GIR_ACCESS_COMPUTE_READ},
        {out, GIR_ACCESS_COMPUTE_WRITE},
    };
    compute_pass(module, read, 2, 62, 1);
    CHECK(module->errors == 0);

    char *log = run_public(module);
    const long written = position_of(log, "x=61 y=1 z=1");
    const long reading = position_of(log, "x=62 y=1 z=1");
    CHECK(written >= 0 && written < reading);
    CHECK(has_line_between(log, written, reading, "cmd_barriers", "buffer={handle=0x77,"));
    free(log);
}

// a pass before and after the error both run, and the dispatches the error dropped (x=99) don't
// absent, if given, is a driver call the error dropped as well
static void
check_dropped(void (*record)(GirModule *module), u32 errors, const char *absent) {
    GirRecordingDriver recording;
    gir_recording_driver_init(&recording);
    recording.driver.pipelines = PIPELINES;
    gir_recording_driver_enable_rings(&recording);
    GirContext *context = gir_context_new(&recording.driver);
    GirModule *module = GIR_NULLPTR;
    CHECK(gir_begin(context, &module) == GIR_SUCCESS);
    const GirResourceAccess before[] = {
        {import_buffer(module, 0x70, GIR_ACCESS_NONE), GIR_ACCESS_COMPUTE_WRITE},
    };
    compute_pass(module, before, 1, 90, 1);
    record(module);
    const GirResourceAccess after[] = {
        {import_buffer(module, 0x71, GIR_ACCESS_NONE), GIR_ACCESS_COMPUTE_WRITE},
    };
    compute_pass(module, after, 1, 91, 1);
    CHECK(module->errors == errors);

    CHECK(gir_submit(context, GIR_NULLPTR) == GIR_SUCCESS);
    CHECK(gir_context_stats(context).record_errors == errors);
    const char *log = gir_recording_driver_log(&recording);
    CHECK(strstr(log, "x=90 y=1 z=1") != GIR_NULLPTR);
    CHECK(strstr(log, "x=91 y=1 z=1") != GIR_NULLPTR);
    CHECK(strstr(log, "x=99 ") == GIR_NULLPTR);
    if (absent) {
        CHECK(strstr(log, absent) == GIR_NULLPTR);
    }

    gir_context_free(context);
    gir_recording_driver_free(&recording);
}

// inside a pass

static GirValueId
open_compute_pass(GirModule *module, u64 handle) {
    const GirValueId buffer = import_buffer(module, handle, GIR_ACCESS_NONE);
    const GirResourceAccess attachments[] = {{buffer, GIR_ACCESS_COMPUTE_WRITE}};
    gir_begin_compute(module, attachments, 1);
    gir_bind_compute_pipeline(module, 63);

    return buffer;
}

static void
record_bogus_bind(GirModule *module) {
    open_compute_pass(module, 0x7C);
    // an id the module made that is no handle
    gir_bind_buffer(module, 0, 0, nth_of_kind(module, GIR_IR_BEGIN_COMPUTE, 1));
    gir_dispatch(module, 99, 1, 1);
    // a command after the error is in the dropped pass too
    gir_fill_buffer(module, import_buffer(module, 0x86, GIR_ACCESS_NONE), 0, 0, GIR_WHOLE_SIZE);
    gir_end_compute(module);
}

static void
record_invalid_attachment(GirModule *module) {
    const GirValueId image = transient_image(module, 16, 16, 2);
    const GirResourceAccess attachments[] = {{GIR_INVALID_VALUE, GIR_ACCESS_COMPUTE_WRITE}};
    gir_begin_compute(module, attachments, 1);
    gir_dispatch(module, 99, 1, 1);
    // making handles is no work, so it goes on in a dropped pass
    CHECK(gir_mip(module, image, 1) != GIR_INVALID_VALUE);
    gir_end_compute(module);
    CHECK(gir_transient_buffer(module, &(GirBufferInfo){.size = 16}) != GIR_INVALID_VALUE);
}

static void
record_exported_attachment(GirModule *module) {
    const GirValueId image = transient_image(module, 16, 16, 2);
    const GirValueId mip = gir_mip(module, image, 1);
    gir_export_to(module, image, GIR_ACCESS_FRAGMENT_SAMPLED, GIR_DOMAIN_GRAPHICS);
    // a view handle names its image too
    const GirResourceAccess attachments[] = {{mip, GIR_ACCESS_COMPUTE_WRITE}};
    gir_begin_compute(module, attachments, 1);
    gir_dispatch(module, 99, 1, 1);
    gir_end_compute(module);
}

static void
record_fill_inside_a_pass(GirModule *module) {
    const GirValueId other = import_buffer(module, 0x7D, GIR_ACCESS_NONE);
    open_compute_pass(module, 0x7E);
    gir_fill_buffer(module, other, 0, 0, GIR_WHOLE_SIZE);
    gir_dispatch(module, 99, 1, 1);
    gir_end_compute(module);
}

static void
record_update_inside_a_pass(GirModule *module) {
    const GirValueId other = import_buffer(module, 0x7F, GIR_ACCESS_NONE);
    open_compute_pass(module, 0x80);
    const u32 data = 1;
    gir_update_buffer(module, other, sizeof(data), &data, 0);
    gir_dispatch(module, 99, 1, 1);
    gir_end_compute(module);
}

static void
record_export_inside_a_pass(GirModule *module) {
    const GirValueId written = open_compute_pass(module, 0x81);
    gir_export_to(module, written, GIR_ACCESS_COPY_READ, GIR_DOMAIN_TRANSFER);
    gir_dispatch(module, 99, 1, 1);
    gir_end_compute(module);
}

// the first end closes the dropped pass, the second has no pass to end
static void
record_pass_inside_a_pass(GirModule *module) {
    const GirValueId other = import_buffer(module, 0x83, GIR_ACCESS_NONE);
    open_compute_pass(module, 0x82);
    const GirResourceAccess attachments[] = {{other, GIR_ACCESS_COMPUTE_WRITE}};
    gir_begin_compute(module, attachments, 1);
    gir_dispatch(module, 99, 1, 1);
    gir_end_compute(module);
    gir_end_compute(module);
}

static void
record_end_of_the_other_kind(GirModule *module) {
    open_compute_pass(module, 0x85);
    gir_dispatch(module, 99, 1, 1);
    gir_end_rendering(module);
}

static void
test_an_error_inside_a_pass_drops_the_pass(void) {
    check_dropped(record_bogus_bind, 1, "cmd_fill_buffer");
    check_dropped(record_invalid_attachment, 1, GIR_NULLPTR);
    check_dropped(record_exported_attachment, 1, GIR_NULLPTR);
    check_dropped(record_fill_inside_a_pass, 1, "cmd_fill_buffer");
    check_dropped(record_update_inside_a_pass, 1, "cmd_update_buffer");
    check_dropped(record_export_inside_a_pass, 1, GIR_NULLPTR);
    check_dropped(record_pass_inside_a_pass, 2, GIR_NULLPTR);
    check_dropped(record_end_of_the_other_kind, 1, GIR_NULLPTR);
}

// outside a pass

static void
record_disagreeing_import(GirModule *module) {
    const GirValueId first = import_buffer(module, 0x79, GIR_ACCESS_NONE);
    const GirResourceAccess write[] = {{first, GIR_ACCESS_COMPUTE_WRITE}};
    compute_pass(module, write, 1, 92, 1);
    // the second import says the buffer starts the frame in another state
    CHECK(import_buffer(module, 0x79, GIR_ACCESS_COMPUTE_READ) == GIR_INVALID_VALUE);
}

static void
record_bogus_fill(GirModule *module) {
    gir_fill_buffer(module, nth_of_kind(module, GIR_IR_BEGIN_COMPUTE, 0), 0, 0, GIR_WHOLE_SIZE);
}

static void
record_fill_after_export(GirModule *module) {
    const GirValueId buffer = import_buffer(module, 0x7B, GIR_ACCESS_NONE);
    gir_export_to(module, buffer, GIR_ACCESS_COPY_READ, GIR_DOMAIN_TRANSFER);
    gir_fill_buffer(module, buffer, 0, 0, GIR_WHOLE_SIZE);
}

static void
record_view_of_a_buffer(GirModule *module) {
    const GirValueId buffer = import_buffer(module, 0x88, GIR_ACCESS_NONE);
    CHECK(gir_mip(module, buffer, 0) == GIR_INVALID_VALUE);
}

static void
record_mips_past_the_image(GirModule *module) {
    const GirValueId image = transient_image(module, 16, 16, 3);
    // one level is no error, there is just nothing to blit
    gir_generate_mips(module, image, 2, 1);
    gir_generate_mips(module, image, 1, 3);
    gir_keep(module, image);
}

static void
record_end_with_no_pass(GirModule *module) {
    gir_end_compute(module);
}

static void
test_an_error_outside_a_pass_drops_the_call(void) {
    check_dropped(record_disagreeing_import, 1, GIR_NULLPTR);
    check_dropped(record_bogus_fill, 1, "cmd_fill_buffer");
    check_dropped(record_fill_after_export, 1, "cmd_fill_buffer");
    check_dropped(record_end_with_no_pass, 1, GIR_NULLPTR);
    check_dropped(record_view_of_a_buffer, 1, GIR_NULLPTR);
    check_dropped(record_mips_past_the_image, 1, "cmd_blit");
}

// naming and keeping do no work on the resource, so an export doesn't stop them
static void
test_an_exported_resource_still_takes_a_name_and_a_keep(void) {
    GirModule *module = gir_module_new();
    const GirValueId buffer = import_buffer(module, 0x87, GIR_ACCESS_NONE);
    gir_fill_buffer(module, buffer, 0, 0, GIR_WHOLE_SIZE);
    gir_export_to(module, buffer, GIR_ACCESS_COPY_READ, GIR_DOMAIN_TRANSFER);
    gir_set_name(module, buffer, "exported");
    gir_keep(module, buffer);
    CHECK(module->errors == 0);
    CHECK(strcmp(gir_module_get(module, buffer)->construct_buffer.name, "exported") == 0);

    GirProgram *program = gir_module_compile(module, &PIPELINES);
    CHECK(program != GIR_NULLPTR);
    gir_program_free(program);
    gir_module_free(module);
}

static void
test_mips_generate_within_the_image(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = transient_image(module, 16, 16, 3);
    gir_generate_mips(module, image, 0, 3);
    gir_keep(module, image);
    CHECK(module->errors == 0);
    CHECK(count_of_kind(module, GIR_IR_BLIT) == 2);

    GirProgram *program = gir_module_compile(module, &PIPELINES);
    CHECK(program != GIR_NULLPTR);
    gir_program_free(program);
    gir_module_free(module);
}

// callbacks

typedef struct Lookup Lookup;
struct Lookup {
    GirValueId buffer;
    GirValueId image;
    GirValueId mip;
};

typedef struct Found Found;
struct Found {
    u32 calls;
    GIR_BOOL has_buffer;
    GIR_BOOL has_image;
    GIR_BOOL has_mip;
    GirBuffer buffer;
    GirImageView image;
    GirImageView mip;
    GirAccess mip_access;
};

static Found found;

static void
look_up(void *user, GirRecorder *recorder) {
    const Lookup *lookup = user;
    found.calls++;
    found.has_buffer = gir_recorder_buffer(recorder, lookup->buffer, &found.buffer);
    found.has_image = gir_recorder_image(recorder, lookup->image, &found.image, GIR_NULLPTR);
    found.has_mip = gir_recorder_image(recorder, lookup->mip, &found.mip, &found.mip_access);
}

static void
record_lookup(GirModule *module, Lookup *lookup) {
    lookup->buffer = import_buffer(module, 0x55, GIR_ACCESS_NONE);
    lookup->image = transient_image(module, 64, 64, 3);
    lookup->mip = gir_mip(module, lookup->image, 1);
    // the clear moves the image on, so the mip handle's own view never runs
    gir_clear(module, lookup->image, &(GirClearValue){.color_u32 = {1, 2, 3, 4}});
    const GirResourceAccess attachments[] = {
        {lookup->buffer, GIR_ACCESS_COMPUTE_WRITE},
        {lookup->mip, GIR_ACCESS_COMPUTE_RW},
    };
    gir_begin_compute(module, attachments, 2);
    gir_record(module, look_up, lookup, sizeof(*lookup));
    gir_end_compute(module);
}

static void
check_found(void) {
    CHECK(found.calls == 1);
    CHECK(found.has_buffer && found.buffer.external.handle == 0x55);
    CHECK(found.has_image && found.image.range.base_level == 0);
    CHECK(found.image.range.level_count == 3);
    CHECK(found.has_mip && found.mip.range.base_level == 1 && found.mip.range.level_count == 1);
    CHECK(found.mip.image.external.handle == found.image.image.external.handle);
    CHECK(found.mip_access == GIR_ACCESS_COMPUTE_RW);
}

static void
test_callbacks_find_handles(void) {
    GirRecordingDriver recording;
    gir_recording_driver_init(&recording);
    recording.driver.pipelines = PIPELINES;
    gir_recording_driver_enable_rings(&recording);
    GirContext *context = gir_context_new(&recording.driver);
    for (u32 frame = 0; frame < 2; frame++) {
        GirModule *module = GIR_NULLPTR;
        CHECK(gir_begin(context, &module) == GIR_SUCCESS);
        Lookup lookup;
        record_lookup(module, &lookup);
        if (frame == 0) {
            GirProgram *program = gir_module_compile(module, &PIPELINES);
            CHECK(program != GIR_NULLPTR);
            GIR_BOOL is_mip_run = false;
            for (usize i = 0; program && i < program->instructions_len; i++) {
                is_mip_run = is_mip_run || program->instructions[i] == lookup.mip;
            }

            CHECK(!is_mip_run);
            if (program) {
                gir_program_free(program);
            }
        }

        found = (Found){0};
        CHECK(gir_submit(context, GIR_NULLPTR) == GIR_SUCCESS);
        check_found();
    }

    const GirContextStats stats = gir_context_stats(context);
    CHECK(stats.misses == 1 && stats.hits == 1);
    gir_context_free(context);
    gir_recording_driver_free(&recording);
}

// the shape

static GirShape
shape_of(u64 handle, u64 size, GIR_BOOL is_written, Arena *arena) {
    GirModule *module = gir_module_new();
    const GirBuffer buffer = {.external = {.handle = handle}, .size = size};
    const GirValueId imported = gir_import_buffer(module, &buffer, GIR_ACCESS_NONE);
    const GirValueId transient = gir_transient_buffer(module, &(GirBufferInfo){.size = size});
    const GirResourceAccess attachments[] = {
        {imported, is_written ? GIR_ACCESS_COMPUTE_WRITE : GIR_ACCESS_COMPUTE_READ},
        {transient, GIR_ACCESS_COMPUTE_WRITE},
    };
    compute_pass(module, attachments, 2, (u32)size, 1);
    gir_keep(module, transient);

    const GirValueArray roots = gir_module_roots(module, arena);
    // the written import is a root of its own, besides what is kept
    CHECK(roots.len == (is_written ? 2u : 1u));
    const GirShape shape = gir_module_shape(module, roots.len, roots.data, arena);
    gir_module_free(module);

    return shape;
}

static void
test_the_shape_follows_what_is_written(void) {
    Arena *arena = ARENA_ALLOC();
    const GirShape first = shape_of(0x10, 64, true, arena);
    const GirShape second = shape_of(0x20, 4096, true, arena);
    const GirShape unwritten = shape_of(0x10, 64, false, arena);
    CHECK(gir_shape_equal(&first, &second));
    CHECK(!gir_shape_equal(&first, &unwritten));
    arena_release(arena);
}

static GirDomainFlag
domain_of_kind(const GirModule *module, GirIRKind kind, u32 nth) {
    return gir_ir_domain(gir_module_get(module, nth_of_kind(module, kind, nth)));
}

static void
test_a_domain_after_a_copy_or_fill_moves_it(void) {
    GirModule *module = gir_module_new();
    const GirValueId src = import_buffer(module, 0x51, GIR_ACCESS_NONE);
    const GirValueId dst = import_buffer(module, 0x52, GIR_ACCESS_NONE);
    gir_copy_buffer(module, src, dst, GIR_NULLPTR);
    gir_with_domain(module, GIR_DOMAIN_TRANSFER);
    gir_fill_buffer(module, dst, 1, 0, GIR_WHOLE_SIZE);
    gir_with_domain(module, GIR_DOMAIN_COMPUTE);
    gir_fill_buffer(module, src, 2, 0, GIR_WHOLE_SIZE);

    CHECK(module->errors == 0);
    CHECK(domain_of_kind(module, GIR_IR_COPY_BUFFER, 0) == GIR_DOMAIN_TRANSFER);
    CHECK(domain_of_kind(module, GIR_IR_FILL_BUFFER, 0) == GIR_DOMAIN_COMPUTE);
    CHECK(domain_of_kind(module, GIR_IR_FILL_BUFFER, 1) == GIR_DOMAIN_GRAPHICS);
    gir_module_free(module);
}

static void
test_a_dropped_call_leaves_the_copy_before_it(void) {
    GirModule *module = gir_module_new();
    const GirValueId src = import_buffer(module, 0x51, GIR_ACCESS_NONE);
    const GirValueId dst = import_buffer(module, 0x52, GIR_ACCESS_NONE);
    gir_copy_buffer(module, src, dst, GIR_NULLPTR);
    const u32 errors = module->errors;
    gir_copy_buffer(module, GIR_INVALID_VALUE, dst, GIR_NULLPTR);
    CHECK(module->errors > errors);
    gir_with_domain(module, GIR_DOMAIN_TRANSFER);

    CHECK(count_of_kind(module, GIR_IR_COPY_BUFFER) == 1);
    CHECK(domain_of_kind(module, GIR_IR_COPY_BUFFER, 0) == GIR_DOMAIN_GRAPHICS);
    gir_module_free(module);
}

static void
test_a_skipped_copy_leaves_the_copy_before_it(void) {
    GirModule *module = gir_module_new();
    const GirValueId src = import_buffer(module, 0x51, GIR_ACCESS_NONE);
    const GirValueId dst = import_buffer(module, 0x52, GIR_ACCESS_NONE);
    const GirValueId image = transient_image(module, 64, 32, 1);
    gir_copy_buffer(module, src, dst, GIR_NULLPTR);
    // an empty region emits nothing and is not an error
    const GirBufferImageCopy empty = {.layer_count = 1};
    gir_copy_buffer_to_image_region(module, src, image, &empty);
    gir_with_domain(module, GIR_DOMAIN_TRANSFER);

    CHECK(module->errors == 0);
    CHECK(count_of_kind(module, GIR_IR_COPY_BUFFER) == 1);
    CHECK(count_of_kind(module, GIR_IR_COPY_BUFFER_TO_IMAGE) == 0);
    CHECK(domain_of_kind(module, GIR_IR_COPY_BUFFER, 0) == GIR_DOMAIN_GRAPHICS);
    gir_module_free(module);
}

static void
test_an_unknown_domain_moves_nothing(void) {
    GirModule *module = gir_module_new();
    const GirValueId src = import_buffer(module, 0x51, GIR_ACCESS_NONE);
    const GirValueId dst = import_buffer(module, 0x52, GIR_ACCESS_NONE);
    gir_copy_buffer(module, src, dst, GIR_NULLPTR);
    gir_with_domain(module, GIR_DOMAIN_NONE);
    CHECK(domain_of_kind(module, GIR_IR_COPY_BUFFER, 0) == GIR_DOMAIN_GRAPHICS);
    gir_with_domain(module, (GirDomainFlag)0x7F);
    CHECK(domain_of_kind(module, GIR_IR_COPY_BUFFER, 0) == GIR_DOMAIN_GRAPHICS);
    gir_module_free(module);
}

// every copy, fill and update entry point is a command gir_with_domain moves
static void
test_a_domain_moves_every_copy_kind(void) {
    const GirIRKind kinds[] = {
        GIR_IR_COPY_BUFFER_TO_IMAGE,
        GIR_IR_COPY_BUFFER_TO_IMAGE,
        GIR_IR_COPY_IMAGE_TO_BUFFER,
        GIR_IR_COPY_IMAGE_TO_BUFFER,
        GIR_IR_UPDATE_BUFFER,
        GIR_IR_COPY_IMAGE,
        GIR_IR_COPY_IMAGE,
    };
    const GirBufferImageCopy texels = {.image_extent = {8, 8, 1}, .layer_count = 1};
    const GirImageCopy pixels = {.extent = {8, 8, 1}, .layer_count = 1};
    const u32 words[4] = {1, 2, 3, 4};
    for (u32 i = 0; i < (u32)(sizeof(kinds) / sizeof(kinds[0])); i++) {
        GirModule *module = gir_module_new();
        const GirValueId buffer = import_buffer(module, 0x51, GIR_ACCESS_NONE);
        const GirValueId image = transient_image(module, 64, 32, 1);
        const GirValueId other = transient_image(module, 64, 32, 1);
        switch (i) {
        case 0: gir_copy_buffer_to_image(module, buffer, image); break;
        case 1: gir_copy_buffer_to_image_region(module, buffer, image, &texels); break;
        case 2: gir_copy_image_to_buffer(module, image, buffer); break;
        case 3: gir_copy_image_to_buffer_region(module, image, buffer, &texels); break;
        case 4: gir_update_buffer(module, buffer, sizeof(words), words, 0); break;
        case 5: gir_copy_image(module, image, other); break;
        default: gir_copy_image_region(module, image, other, &pixels); break;
        }

        gir_with_domain(module, GIR_DOMAIN_TRANSFER);
        CHECK(module->errors == 0);
        CHECK(count_of_kind(module, kinds[i]) == 1);
        if (count_of_kind(module, kinds[i]) == 1) {
            CHECK(domain_of_kind(module, kinds[i], 0) == GIR_DOMAIN_TRANSFER);
        }

        gir_module_free(module);
    }
}

// what an image was made with

static void
test_a_transient_image_tells_what_it_was_made_with(void) {
    GirModule *module = gir_module_new();
    const GirFormat view_formats[] = {GIR_FORMAT_RGBA8_UNORM, GIR_FORMAT_RGBA8_SRGB};
    const GirImageInfo made = {
        .extent = {64, 32, 0},
        .format = GIR_FORMAT_RGBA8_UNORM,
        .usage = GIR_IMAGE_USAGE_COLOR_ATTACHMENT | GIR_IMAGE_USAGE_SAMPLED,
        .flags = GIR_IMAGE_MUTABLE_FORMAT,
        .mip_levels = 4,
        .array_layers = 6,
        .view_formats_len = 2,
        .view_formats = view_formats,
        .name = "target",
    };
    const GirValueId image = gir_transient_image(module, &made);
    const GirImageInfo info = gir_image_info(module, image);
    CHECK(info.extent.width == 64 && info.extent.height == 32 && info.extent.depth == 1);
    CHECK(info.format == made.format && info.usage == made.usage && info.flags == made.flags);
    CHECK(info.samples == GIR_SAMPLES_1);
    CHECK(info.view_type == GIR_IMAGE_VIEW_TYPE_2D_ARRAY);
    CHECK(info.mip_levels == 4 && info.array_layers == 6);
    CHECK(info.view_formats_len == 2 && info.view_formats[1] == GIR_FORMAT_RGBA8_SRGB);
    CHECK(info.name && strcmp(info.name, "target") == 0);

    // it makes another image like it, and asking records nothing
    const u32 instructions = (u32)module->instructions.len;
    const GirImageInfo again = gir_image_info(module, image);
    CHECK(module->instructions.len == instructions);
    const GirImageInfo copy = gir_image_info(module, gir_transient_image(module, &again));
    CHECK(copy.extent.width == 64 && copy.mip_levels == 4 && copy.usage == made.usage);
    CHECK(module->errors == 0);
    gir_module_free(module);
}

static void
test_a_view_tells_its_own_part_of_the_image(void) {
    GirModule *module = gir_module_new();
    const GirImageInfo made = {
        .extent = {64, 20, 1},
        .format = GIR_FORMAT_RGBA8_UNORM,
        .mip_levels = 5,
        .array_layers = 6,
    };
    const GirValueId image = gir_transient_image(module, &made);

    const GirImageInfo mip = gir_image_info(module, gir_mip(module, image, 3));
    CHECK(mip.extent.width == 8 && mip.extent.height == 2 && mip.extent.depth == 1);
    CHECK(mip.mip_levels == 1 && mip.array_layers == 6);
    CHECK(mip.format == GIR_FORMAT_RGBA8_UNORM && mip.view_type == GIR_IMAGE_VIEW_TYPE_AUTO);

    const GirValueId rest = gir_subrange(module, image, 2, GIR_REMAINING, 4, GIR_REMAINING);
    const GirImageInfo tail = gir_image_info(module, rest);
    CHECK(tail.extent.width == 16 && tail.mip_levels == 3 && tail.array_layers == 2);

    const GirSubresource face = {.level_count = 1, .base_layer = 5, .layer_count = 1};
    const GirValueId view =
        gir_view(module, image, &face, GIR_FORMAT_RGBA8_SRGB, GIR_IMAGE_VIEW_TYPE_2D);
    const GirImageInfo srgb = gir_image_info(module, view);
    CHECK(srgb.format == GIR_FORMAT_RGBA8_SRGB && srgb.view_type == GIR_IMAGE_VIEW_TYPE_2D);
    CHECK(srgb.mip_levels == 1 && srgb.array_layers == 1);

    // the image moves on when it is written, what it was made with does not
    gir_clear(module, image, &(GirClearValue){.color_u32 = {1, 2, 3, 4}});
    CHECK(gir_image_info(module, image).mip_levels == 5);
    CHECK(gir_image_info(module, view).format == GIR_FORMAT_RGBA8_SRGB);
    CHECK(module->errors == 0);
    gir_module_free(module);
}

static void
test_imports_and_swapchain_images_tell_what_they_know(void) {
    GirModule *module = gir_module_new();
    const GirImage texture = {
        .external = {.handle = 0x61},
        .extent = {16, 8, 0},
        .format = GIR_FORMAT_RGBA8_SRGB,
        .usage = GIR_IMAGE_USAGE_SAMPLED,
        .level_count = GIR_REMAINING,
        .layer_count = 1,
    };
    const GirValueId imported = gir_import_image(module, &texture, GIR_ACCESS_FRAGMENT_SAMPLED);
    const GirImageInfo open = gir_image_info(module, imported);
    CHECK(open.extent.width == 16 && open.extent.height == 8 && open.extent.depth == 1);
    CHECK(open.format == GIR_FORMAT_RGBA8_SRGB && open.usage == GIR_IMAGE_USAGE_SAMPLED);
    CHECK(open.mip_levels == GIR_REMAINING && open.array_layers == 1);
    CHECK(gir_image_info(module, gir_mip(module, imported, 1)).mip_levels == 1);

    gir_export_to(module, imported, GIR_ACCESS_FRAGMENT_SAMPLED, GIR_DOMAIN_GRAPHICS);
    CHECK(gir_image_info(module, imported).extent.width == 16);

    const GirExternalSwapchain swapchain = {.handle = 0x71};
    const GirExtent2D extent = {1280, 720};
    const GirValueId backbuffer =
        gir_acquire_next_image(module, &swapchain, GIR_FORMAT_BGRA8_SRGB, GIR_SAMPLES_1, &extent);
    const GirImageInfo presented = gir_image_info(module, backbuffer);
    CHECK(presented.extent.width == 1280 && presented.extent.height == 720);
    CHECK(presented.extent.depth == 1 && presented.format == GIR_FORMAT_BGRA8_SRGB);
    CHECK(presented.mip_levels == 1 && presented.array_layers == 1);
    CHECK(module->errors == 0);
    gir_module_free(module);
}

static void
test_what_is_no_image_has_no_image_info(void) {
    GirModule *module = gir_module_new();
    const GirValueId buffer = import_buffer(module, 0x51, GIR_ACCESS_NONE);
    CHECK(gir_image_info(module, buffer).extent.width == 0);
    CHECK(module->errors == 1);
    CHECK(gir_image_info(module, GIR_INVALID_VALUE).extent.width == 0);
    CHECK(module->errors == 2);
    gir_module_free(module);
}

// a view that makes the handles grow has to be written where they moved to
static void
test_views_are_kept_as_the_handles_grow(void) {
    GirModule *module = gir_module_new();
    const GirImageInfo info = {
        .extent = {64, 64, 1},
        .format = GIR_FORMAT_R32_FLOAT,
        .usage = GIR_IMAGE_USAGE_STORAGE,
        .mip_levels = 7,
    };
    const GirValueId image = gir_transient_image(module, &info);
    for (u32 i = 0; i < 100; i++) {
        const GirValueId mip = gir_mip(module, image, i % 7);
        const GirHandle *handle = &module->handles.data[module->handle_of.data[mip]];
        CHECK(handle->id == mip && handle->lowered == mip && handle->lowered_tip == image);
    }

    const GirConstructImage *construct = &gir_module_get(module, image)->construct_image;
    CHECK(gir_module_resolve_access(module, construct->initial_access) == GIR_ACCESS_NONE);
    CHECK(module->errors == 0);
    gir_module_free(module);
}

int
main(void) {
    test_a_transient_image_tells_what_it_was_made_with();
    test_a_view_tells_its_own_part_of_the_image();
    test_imports_and_swapchain_images_tell_what_they_know();
    test_what_is_no_image_has_no_image_info();
    test_views_are_kept_as_the_handles_grow();
    test_a_domain_after_a_copy_or_fill_moves_it();
    test_a_dropped_call_leaves_the_copy_before_it();
    test_a_skipped_copy_leaves_the_copy_before_it();
    test_an_unknown_domain_moves_nothing();
    test_a_domain_moves_every_copy_kind();
    test_plan_frame_matches_the_ssa_layer();
    test_views_match_the_ssa_layer();
    test_commands_take_handles_as_the_ssa_layer_takes_values();
    test_copies_resolves_and_query_pools_match_the_ssa_layer();
    test_binds_and_views_match_the_ssa_layer();
    test_indirect_draws_match_the_ssa_layer();
    test_a_read_runs_before_a_later_write();
    test_reads_do_not_chain();
    test_a_bound_view_handle_is_the_attachment();
    test_a_whole_read_follows_writes_through_mips();
    test_writes_to_separate_mips_need_no_barrier_between_them();
    test_a_clear_folds_through_a_handle();
    test_a_clear_through_a_mip_handle_is_rendered_to();
    test_an_imported_write_is_kept();
    test_an_unread_transient_write_is_dropped_unless_kept();
    test_an_import_twice_is_one_resource();
    test_an_error_inside_a_pass_drops_the_pass();
    test_an_error_outside_a_pass_drops_the_call();
    test_an_exported_resource_still_takes_a_name_and_a_keep();
    test_mips_generate_within_the_image();
    test_callbacks_find_handles();
    test_the_shape_follows_what_is_written();

    return gir_test_failed;
}
