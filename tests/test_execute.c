#include "compiler/gir_program.h"
#include "gir/gir_driver.h"
#include "gir/gir_module.h"
#include "gir/gir_recorder.h"
#include "ir/gir_ssa.h"

#include "test.h"
#include <string.h>

#define MAX_EVENTS 64

enum EventKind {
    EVENT_CREATE_BUFFER,
    EVENT_CREATE_IMAGE,
    EVENT_BEGIN_COMMANDS,
    EVENT_BARRIERS,
    EVENT_CLEAR,
    EVENT_BLIT,
    EVENT_COPY_BUFFER,
    EVENT_FILL,
    EVENT_UPDATE,
    EVENT_COPY_BUFFER_TO_IMAGE,
    EVENT_COPY_IMAGE_TO_BUFFER,
    EVENT_COPY_IMAGE,
    EVENT_RESOLVE,
    EVENT_BEGIN_LABEL,
    EVENT_END_LABEL,
    EVENT_BEGIN_RENDERING,
    EVENT_END_RENDERING,
    EVENT_BIND_GRAPHICS_PIPELINE,
    EVENT_BIND_PIPELINE,
    EVENT_SET_DESCRIPTORS,
    EVENT_PUSH_CONSTANTS,
    EVENT_SET_VIEWPORTS,
    EVENT_SET_SCISSORS,
    EVENT_DRAW,
    EVENT_CREATE_QUERY_POOL,
    EVENT_BUILD_ACCELERATION_STRUCTURE,
    EVENT_WRITE_PROPERTIES,
    EVENT_COPY_ACCELERATION_STRUCTURE,
    EVENT_DISPATCH,
};
typedef enum EventKind EventKind;

typedef struct Event Event;
struct Event {
    EventKind kind;
    GirCommandList list;
    GirDomainFlag domain;
    GirBufferInfo buffer_info;
    GirImageInfo image_info;
    GirBuffer buffers[2];
    GirImageView images[2];
    GirDriverBarrier barrier;
    u32 barriers_len;
    GirBufferCopy buffer_copy;
    GirBufferImageCopy buffer_image_copy;
    GirImageCopy image_copy;
    GirClearValue clear;
    u64 offset;
    u64 size;
    u32 data;
    const char *label;
    GirRenderingInfo rendering;
    GirRenderingAttachment color;
    GirPipelineId pipeline;
    u32 counts[4];
    u8 push[32];
    GirDriverDescriptor descriptors[4];
    u32 descriptors_len;
    GirResolvedViewport viewport;
    GirRect2D scissor;
    GirQueryPool query_pool;
    const void *builds;
    GirAccelerationStructurePatch patch;
    u32 patches_len;
    u64 structures[2];
};

typedef struct Mock Mock;
struct Mock {
    Event events[MAX_EVENTS];
    u32 events_len;
    u64 next_handle;
    u32 submits_len;
    GirSubmit submits[8];
    u32 lists_len[8];
    GirSubmitWait first_waits[8];
    u32 begins_len;
    GirDriverRing *begin_ring;
    u32 frame_waits_len;
    GirSyncPoint frame_waits[4];
    GirAcquireWait acquire_waits[8];
    GirPresent presents[8];
    u32 acquires_len;
    GIR_BOOL is_begun;
    GIR_BOOL is_submitted;
    GIR_BOOL is_aborted;
    u32 local_size[3];
};

struct GirDriverFrame {
    Mock *mock;
};

static GirDriverFrame frame_storage;

static Event *
push_event(GirDriverFrame *frame, EventKind kind, GirCommandList list) {
    Mock *mock = frame->mock;
    CHECK(mock->events_len < MAX_EVENTS);
    Event *event = &mock->events[mock->events_len++ % MAX_EVENTS];
    *event = (Event){.kind = kind, .list = list};

    return event;
}

static GirResult
mock_begin_frame(void *user, GirDriverRing *ring, GirDriverFrame **frame) {
    Mock *mock = user;
    mock->begins_len++;
    mock->begin_ring = ring;
    mock->is_begun = true;
    frame_storage.mock = mock;
    *frame = &frame_storage;

    return GIR_SUCCESS;
}

static GirResult
mock_submit_frame(
    GirDriverFrame *frame, const GirSubmit *submits, u32 submits_len, const GirSyncPoint *waits,
    u32 waits_len, GirSyncPoint *sync_point
) {
    Mock *mock = frame->mock;
    mock->frame_waits_len = waits_len;
    for (u32 i = 0; i < waits_len && i < 4; i++) {
        mock->frame_waits[i] = waits[i];
    }

    *sync_point = (GirSyncPoint){.queue = 0, .value = 1};
    mock->is_submitted = true;
    mock->submits_len = submits_len;
    for (u32 i = 0; i < submits_len && i < 8; i++) {
        mock->submits[i] = submits[i];
        if (submits[i].waits_len != 0) {
            mock->first_waits[i] = submits[i].waits[0];
        }

        mock->submits[i].command_lists = GIR_NULLPTR;
        mock->submits[i].waits = GIR_NULLPTR;
        mock->submits[i].acquire_waits = GIR_NULLPTR;
        mock->submits[i].presents = GIR_NULLPTR;
        if (submits[i].acquire_waits_len != 0) {
            mock->acquire_waits[i] = submits[i].acquire_waits[0];
        }

        if (submits[i].presents_len != 0) {
            mock->presents[i] = submits[i].presents[0];
        }

        mock->lists_len[i] = submits[i].command_lists_len;
    }

    return GIR_SUCCESS;
}

static void
mock_abort_frame(GirDriverFrame *frame) {
    frame->mock->is_aborted = true;
}

static GirResult
mock_create_buffer(GirDriverFrame *frame, const GirBufferInfo *info, GirBuffer *buffer) {
    Event *event = push_event(frame, EVENT_CREATE_BUFFER, 0);
    event->buffer_info = *info;
    frame->mock->next_handle++;
    buffer->external.handle = frame->mock->next_handle;

    return GIR_SUCCESS;
}

static GirResult
mock_create_image(GirDriverFrame *frame, const GirImageInfo *info, GirImage *image) {
    Event *event = push_event(frame, EVENT_CREATE_IMAGE, 0);
    event->image_info = *info;
    frame->mock->next_handle++;
    image->external.handle = frame->mock->next_handle;

    return GIR_SUCCESS;
}

static GirResult
mock_acquire_next_image(
    GirDriverFrame *frame, const GirExternalSwapchain *swapchain, u32 *image_index
) {
    (void)swapchain;
    *image_index = 2 + frame->mock->acquires_len++;

    return GIR_SUCCESS;
}

static GirResult
mock_swapchain_image(
    GirDriverFrame *frame, const GirExternalSwapchain *swapchain, u32 image_index, GirImage *image
) {
    (void)frame;
    *image = (GirImage){
        .external = {.handle = swapchain->handle * 100 + image_index},
        .extent = {64, 32, 1},
        .format = GIR_FORMAT_BGRA8_UNORM,
        .samples = GIR_SAMPLES_1,
        .image_type = GIR_IMAGE_TYPE_2D,
        .view_type = GIR_IMAGE_VIEW_TYPE_2D,
        .usage = GIR_IMAGE_USAGE_COLOR_ATTACHMENT | GIR_IMAGE_USAGE_TRANSFER_DST,
        .level_count = 1,
        .layer_count = 1,
    };

    return GIR_SUCCESS;
}

static GirResult
mock_create_query_pool(GirDriverFrame *frame, GirQueryType type, u32 count, GirQueryPool *pool) {
    Event *event = push_event(frame, EVENT_CREATE_QUERY_POOL, 0);
    pool->external.handle = 300;
    pool->type = type;
    pool->count = count;
    event->query_pool = *pool;

    return GIR_SUCCESS;
}

static GirResult
mock_build_acceleration_structure(
    GirDriverFrame *frame, GirCommandList list, const void *builds, u32 build_index,
    const GirAccelerationStructurePatch *patches, u32 patches_len
) {
    Event *event = push_event(frame, EVENT_BUILD_ACCELERATION_STRUCTURE, list);
    event->builds = builds;
    event->data = build_index;
    event->patches_len = patches_len;
    if (patches_len != 0) {
        event->patch = patches[0];
    }

    return GIR_SUCCESS;
}

static void
mock_write_properties(
    GirDriverFrame *frame, GirCommandList list, const GirExternalAccelerationStructure *structure,
    const GirQueryPool *pool, u32 query
) {
    Event *event = push_event(frame, EVENT_WRITE_PROPERTIES, list);
    event->structures[0] = structure->handle;
    event->query_pool = *pool;
    event->data = query;
}

static void
mock_copy_acceleration_structure(
    GirDriverFrame *frame, GirCommandList list, const GirExternalAccelerationStructure *src,
    const GirExternalAccelerationStructure *dst, GirAccelerationStructureCopyMode mode
) {
    Event *event = push_event(frame, EVENT_COPY_ACCELERATION_STRUCTURE, list);
    event->structures[0] = src->handle;
    event->structures[1] = dst->handle;
    event->data = mode;
}

static GirResult
mock_begin_commands(GirDriverFrame *frame, GirDomainFlag domain, GirCommandList *list) {
    frame->mock->next_handle++;
    *list = 100 + frame->mock->next_handle;
    Event *event = push_event(frame, EVENT_BEGIN_COMMANDS, *list);
    event->domain = domain;

    return GIR_SUCCESS;
}

static void
mock_barriers(
    GirDriverFrame *frame, GirCommandList list, const GirDriverBarrier *barriers, u32 barriers_len
) {
    Event *event = push_event(frame, EVENT_BARRIERS, list);
    event->barrier = barriers[0];
    event->barriers_len = barriers_len;
}

static void
mock_clear(
    GirDriverFrame *frame, GirCommandList list, const GirImageView *image,
    const GirClearValue *value
) {
    Event *event = push_event(frame, EVENT_CLEAR, list);
    event->images[0] = *image;
    event->clear = *value;
}

static void
mock_blit(
    GirDriverFrame *frame, GirCommandList list, const GirImageView *src, const GirImageView *dst,
    GirFilter filter
) {
    (void)filter;
    Event *event = push_event(frame, EVENT_BLIT, list);
    event->images[0] = *src;
    event->images[1] = *dst;
}

static void
mock_copy_buffer(
    GirDriverFrame *frame, GirCommandList list, const GirBuffer *src, const GirBuffer *dst,
    const GirBufferCopy *region
) {
    Event *event = push_event(frame, EVENT_COPY_BUFFER, list);
    event->buffers[0] = *src;
    event->buffers[1] = *dst;
    event->buffer_copy = *region;
}

static void
mock_fill(
    GirDriverFrame *frame, GirCommandList list, const GirBuffer *buffer, u64 offset, u64 size,
    u32 data
) {
    Event *event = push_event(frame, EVENT_FILL, list);
    event->buffers[0] = *buffer;
    event->offset = offset;
    event->size = size;
    event->data = data;
}

static void
mock_update(
    GirDriverFrame *frame, GirCommandList list, const GirBuffer *buffer, u64 offset,
    const void *data, u32 size
) {
    Event *event = push_event(frame, EVENT_UPDATE, list);
    event->buffers[0] = *buffer;
    event->offset = offset;
    event->size = size;
    event->data = *(const u32 *)data;
}

static void
mock_copy_buffer_to_image(
    GirDriverFrame *frame, GirCommandList list, const GirBuffer *buffer, const GirImageView *image,
    const GirBufferImageCopy *region
) {
    Event *event = push_event(frame, EVENT_COPY_BUFFER_TO_IMAGE, list);
    event->buffers[0] = *buffer;
    event->images[0] = *image;
    event->buffer_image_copy = *region;
}

static void
mock_copy_image_to_buffer(
    GirDriverFrame *frame, GirCommandList list, const GirImageView *image, const GirBuffer *buffer,
    const GirBufferImageCopy *region
) {
    Event *event = push_event(frame, EVENT_COPY_IMAGE_TO_BUFFER, list);
    event->buffers[0] = *buffer;
    event->images[0] = *image;
    event->buffer_image_copy = *region;
}

static void
mock_copy_image(
    GirDriverFrame *frame, GirCommandList list, const GirImageView *src, const GirImageView *dst,
    const GirImageCopy *region
) {
    Event *event = push_event(frame, EVENT_COPY_IMAGE, list);
    event->images[0] = *src;
    event->images[1] = *dst;
    event->image_copy = *region;
}

static void
mock_resolve(
    GirDriverFrame *frame, GirCommandList list, const GirImageView *src, const GirImageView *dst,
    const GirImageCopy *region
) {
    Event *event = push_event(frame, EVENT_RESOLVE, list);
    event->images[0] = *src;
    event->images[1] = *dst;
    event->image_copy = *region;
}

static void
mock_local_size(
    GirDriverFrame *frame, GirPipelineId pipeline, const GirSpecEntry *specialization,
    u32 specialization_len, u32 size[3]
) {
    (void)pipeline;
    (void)specialization;
    (void)specialization_len;
    memcpy(size, frame->mock->local_size, sizeof(frame->mock->local_size));
}

static u64
mock_buffer_address(GirDriverFrame *frame, const GirBuffer *buffer) {
    (void)frame;

    return buffer->external.handle * 0x1000;
}

static void
mock_begin_label(GirDriverFrame *frame, GirCommandList list, const char *name) {
    push_event(frame, EVENT_BEGIN_LABEL, list)->label = name;
}

static void
mock_end_label(GirDriverFrame *frame, GirCommandList list) {
    push_event(frame, EVENT_END_LABEL, list);
}

static void
mock_begin_rendering(GirDriverFrame *frame, GirCommandList list, const GirRenderingInfo *info) {
    Event *event = push_event(frame, EVENT_BEGIN_RENDERING, list);
    event->rendering = *info;
    event->rendering.colors = GIR_NULLPTR;
    if (info->colors_len != 0) {
        event->color = info->colors[0];
    }
}

static void
mock_end_rendering(GirDriverFrame *frame, GirCommandList list) {
    push_event(frame, EVENT_END_RENDERING, list);
}

static GirResult
mock_bind_graphics_pipeline(
    GirDriverFrame *frame, GirCommandList list, const GirGraphicsPipelineState *state
) {
    push_event(frame, EVENT_BIND_GRAPHICS_PIPELINE, list)->pipeline = state->pipeline;

    return GIR_SUCCESS;
}

static GirResult
mock_bind_pipeline(
    GirDriverFrame *frame, GirCommandList list, GirPipelineId pipeline,
    const GirSpecEntry *specialization, u32 specialization_len
) {
    (void)specialization;
    (void)specialization_len;
    push_event(frame, EVENT_BIND_PIPELINE, list)->pipeline = pipeline;

    return GIR_SUCCESS;
}

static GirResult
mock_set_descriptors(
    GirDriverFrame *frame, GirCommandList list, GirPipelineId pipeline,
    const GirDriverDescriptor *descriptors, u32 descriptors_len
) {
    Event *event = push_event(frame, EVENT_SET_DESCRIPTORS, list);
    event->pipeline = pipeline;
    event->descriptors_len = descriptors_len;
    for (u32 i = 0; i < descriptors_len && i < 4; i++) {
        event->descriptors[i] = descriptors[i];
    }

    return GIR_SUCCESS;
}

static void
mock_push_constants(
    GirDriverFrame *frame, GirCommandList list, GirPipelineId pipeline, u32 offset,
    const void *data, u32 size
) {
    Event *event = push_event(frame, EVENT_PUSH_CONSTANTS, list);
    event->pipeline = pipeline;
    event->offset = offset;
    event->size = size;
    memcpy(event->push, data, GIR_MIN(size, sizeof(event->push)));
}

static void
mock_set_viewports(
    GirDriverFrame *frame, GirCommandList list, u32 first, const GirResolvedViewport *viewports,
    u32 viewports_len
) {
    Event *event = push_event(frame, EVENT_SET_VIEWPORTS, list);
    event->data = first;
    event->counts[0] = viewports_len;
    event->viewport = viewports[0];
}

static void
mock_set_scissors(
    GirDriverFrame *frame, GirCommandList list, u32 first, const GirRect2D *scissors,
    u32 scissors_len
) {
    Event *event = push_event(frame, EVENT_SET_SCISSORS, list);
    event->data = first;
    event->counts[0] = scissors_len;
    event->scissor = scissors[0];
}

static void
mock_draw(
    GirDriverFrame *frame, GirCommandList list, u32 vertex_count, u32 instance_count,
    u32 first_vertex, u32 first_instance
) {
    Event *event = push_event(frame, EVENT_DRAW, list);
    event->counts[0] = vertex_count;
    event->counts[1] = instance_count;
    event->counts[2] = first_vertex;
    event->counts[3] = first_instance;
}

static void
mock_dispatch(GirDriverFrame *frame, GirCommandList list, u32 x, u32 y, u32 z) {
    Event *event = push_event(frame, EVENT_DISPATCH, list);
    event->counts[0] = x;
    event->counts[1] = y;
    event->counts[2] = z;
}

static GirDriver
mock_driver(Mock *mock) {
    *mock = (Mock){.local_size = {8, 8, 1}};

    return (GirDriver){
        .user = mock,
        .begin_frame = mock_begin_frame,
        .submit_frame = mock_submit_frame,
        .abort_frame = mock_abort_frame,
        .create_buffer = mock_create_buffer,
        .create_image = mock_create_image,
        .acquire_next_image = mock_acquire_next_image,
        .swapchain_image = mock_swapchain_image,
        .create_query_pool = mock_create_query_pool,
        .cmd_build_acceleration_structure = mock_build_acceleration_structure,
        .cmd_write_acceleration_structure_properties = mock_write_properties,
        .cmd_copy_acceleration_structure = mock_copy_acceleration_structure,
        .begin_commands = mock_begin_commands,
        .cmd_barriers = mock_barriers,
        .cmd_clear_image = mock_clear,
        .cmd_blit_image = mock_blit,
        .cmd_copy_buffer = mock_copy_buffer,
        .cmd_fill_buffer = mock_fill,
        .cmd_update_buffer = mock_update,
        .cmd_copy_buffer_to_image = mock_copy_buffer_to_image,
        .cmd_copy_image_to_buffer = mock_copy_image_to_buffer,
        .cmd_copy_image = mock_copy_image,
        .cmd_resolve_image = mock_resolve,
        .local_size = mock_local_size,
        .buffer_address = mock_buffer_address,
        .cmd_begin_label = mock_begin_label,
        .cmd_end_label = mock_end_label,
        .cmd_begin_rendering = mock_begin_rendering,
        .cmd_end_rendering = mock_end_rendering,
        .cmd_bind_graphics_pipeline = mock_bind_graphics_pipeline,
        .cmd_bind_pipeline = mock_bind_pipeline,
        .cmd_set_descriptors = mock_set_descriptors,
        .cmd_push_constants = mock_push_constants,
        .cmd_set_viewports = mock_set_viewports,
        .cmd_set_scissors = mock_set_scissors,
        .cmd_draw = mock_draw,
        .cmd_dispatch = mock_dispatch,
    };
}

static const Event *
find_event(const Mock *mock, EventKind kind, u32 nth) {
    for (u32 i = 0; i < mock->events_len; i++) {
        if (mock->events[i].kind == kind && nth-- == 0) {
            return &mock->events[i];
        }
    }

    return GIR_NULLPTR;
}

static u32
count_events(const Mock *mock, EventKind kind) {
    u32 count = 0;
    for (u32 i = 0; i < mock->events_len; i++) {
        count += mock->events[i].kind == kind;
    }

    return count;
}

static GirResult
compile_and_execute_with(
    GirModule *module, const GirPipelineBindings *pipelines, GirValueId root, Mock *mock
) {
    const GirDriver driver = mock_driver(mock);
    GirProgram *program = gir_module_compile_roots(module, pipelines, 1, &root);
    CHECK(program != GIR_NULLPTR);
    if (!program) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    const GirResult result = gir_execute(program, module, &driver, GIR_NULLPTR);
    gir_program_free(program);

    return result;
}

static GirResult
compile_and_execute(GirModule *module, GirValueId root, Mock *mock) {
    return compile_and_execute_with(module, GIR_NULLPTR, root, mock);
}

static GirValueId
imported_buffer(GirModule *module, u64 handle, u64 size) {
    const GirBuffer buffer = {.external = {.handle = handle}, .size = size};

    return gir_ssa_import_buffer(module, &buffer, GIR_ACCESS_NONE);
}

static GirValueId
imported_image(GirModule *module, u32 base_level, u32 level_count) {
    const GirImage image = {
        .external = {.handle = 9},
        .extent = {64, 32, 1},
        .format = GIR_FORMAT_RGBA8_UNORM,
        .samples = GIR_SAMPLES_1,
        .image_type = GIR_IMAGE_TYPE_2D,
        .view_type = GIR_IMAGE_VIEW_TYPE_2D,
        .usage = GIR_IMAGE_USAGE_TRANSFER_DST | GIR_IMAGE_USAGE_COLOR_ATTACHMENT,
        .base_level = base_level,
        .level_count = level_count,
        .layer_count = 1,
    };

    return gir_ssa_import_image(module, &image, GIR_ACCESS_NONE);
}

static GirValueId
imported_image_with(GirModule *module, u64 handle, GIR_BOOL is_concurrent) {
    const GirImage image = {
        .external = {.handle = handle},
        .extent = {64, 32, 1},
        .format = GIR_FORMAT_RGBA8_UNORM,
        .samples = GIR_SAMPLES_1,
        .image_type = GIR_IMAGE_TYPE_2D,
        .view_type = GIR_IMAGE_VIEW_TYPE_2D,
        .usage = GIR_IMAGE_USAGE_TRANSFER_SRC | GIR_IMAGE_USAGE_TRANSFER_DST,
        .level_count = 1,
        .layer_count = 1,
        .is_concurrent = is_concurrent,
    };

    return gir_ssa_import_image(module, &image, GIR_ACCESS_NONE);
}

// an upload on transfer into an imported image
static GirResult
upload_on_transfer(GIR_BOOL is_concurrent, Mock *mock) {
    GirModule *module = gir_module_new();
    const GirValueId buffer = imported_buffer(module, 1, 4096);
    const GirValueId image = imported_image_with(module, 9, is_concurrent);
    const GirValueId uploaded = gir_ssa_copy_buffer_to_image(module, buffer, image);
    gir_with_domain(module, GIR_DOMAIN_TRANSFER);
    const GirResult result = compile_and_execute(module, uploaded, mock);
    gir_module_free(module);

    return result;
}

static void
test_a_fill_on_transfer_is_one_transfer_submit(void) {
    GirModule *module = gir_module_new();
    const GirValueId buffer = imported_buffer(module, 1, 64);
    const GirValueId filled = gir_ssa_fill_buffer(module, buffer, 7, 0, GIR_WHOLE_SIZE);
    gir_with_domain(module, GIR_DOMAIN_TRANSFER);

    Mock mock;
    CHECK(compile_and_execute(module, filled, &mock) == GIR_SUCCESS);
    CHECK(mock.submits_len == 1);
    if (mock.submits_len == 1) {
        CHECK(mock.submits[0].domain == GIR_DOMAIN_TRANSFER);
        CHECK(mock.lists_len[0] == 1);
        CHECK(mock.submits[0].waits_len == 0);
    }

    gir_module_free(module);
}

static void
test_a_copy_into_a_concurrent_image_stays_on_transfer(void) {
    Mock mock;
    CHECK(upload_on_transfer(true, &mock) == GIR_SUCCESS);
    CHECK(mock.submits_len == 1);
    if (mock.submits_len == 1) {
        CHECK(mock.submits[0].domain == GIR_DOMAIN_TRANSFER);
    }
}

// the exclusive image is handed back to graphics at the frame's end, with no return asked for
static void
test_a_copy_into_an_exclusive_image_goes_back_to_graphics(void) {
    Mock mock;
    CHECK(upload_on_transfer(false, &mock) == GIR_SUCCESS);
    CHECK(mock.submits_len >= 2);
    if (mock.submits_len >= 2) {
        CHECK(mock.submits[0].domain == GIR_DOMAIN_TRANSFER);
    }

    GIR_BOOL is_on_graphics = false;
    for (u32 i = 0; i < mock.submits_len; i++) {
        is_on_graphics = is_on_graphics || mock.submits[i].domain == GIR_DOMAIN_GRAPHICS;
    }

    CHECK(is_on_graphics);
    CHECK(mock.submits_len > 0);
    if (mock.submits_len > 0) {
        CHECK(mock.submits[mock.submits_len - 1].domain == GIR_DOMAIN_GRAPHICS);
    }
}

static void
test_a_domain_after_a_blit_moves_nothing(void) {
    GirModule *module = gir_module_new();
    const GirValueId buffer = imported_buffer(module, 1, 4096);
    const GirValueId source = imported_image_with(module, 9, true);
    const GirValueId target = imported_image_with(module, 10, true);
    const GirValueId uploaded = gir_ssa_copy_buffer_to_image(module, buffer, source);
    const GirValueId blitted = gir_ssa_blit(module, uploaded, target, GIR_FILTER_LINEAR);
    gir_with_domain(module, GIR_DOMAIN_TRANSFER);

    Mock mock;
    CHECK(compile_and_execute(module, blitted, &mock) == GIR_SUCCESS);
    CHECK(mock.submits_len >= 1);
    for (u32 i = 0; i < mock.submits_len; i++) {
        CHECK(mock.submits[i].domain == GIR_DOMAIN_GRAPHICS);
    }

    gir_module_free(module);
}

static void
test_whole_buffer_copy_takes_the_smaller_size(void) {
    GirModule *module = gir_module_new();
    const GirValueId src = imported_buffer(module, 1, 256);
    const GirValueId dst = imported_buffer(module, 2, 128);
    const GirBufferCopy region = {.src_offset = 64, .size = GIR_WHOLE_SIZE};
    const GirValueId copied = gir_ssa_copy_buffer(module, src, dst, &region);

    Mock mock;
    CHECK(compile_and_execute(module, copied, &mock) == GIR_SUCCESS);
    const Event *copy = find_event(&mock, EVENT_COPY_BUFFER, 0);
    CHECK(copy != GIR_NULLPTR);
    if (copy) {
        CHECK(copy->buffers[0].external.handle == 1 && copy->buffers[1].external.handle == 2);
        CHECK(copy->buffer_copy.src_offset == 64 && copy->buffer_copy.size == 128);
    }

    CHECK(count_events(&mock, EVENT_BEGIN_COMMANDS) == 1);
    CHECK(mock.is_submitted && !mock.is_aborted);
    CHECK(mock.submits_len == 1);
    CHECK(mock.submits[0].domain == GIR_DOMAIN_GRAPHICS && mock.lists_len[0] == 1);
    gir_module_free(module);
}

static void
test_transient_buffer_is_created_and_filled_whole(void) {
    GirModule *module = gir_module_new();
    const GirBufferInfo info = {.size = 103, .usage = GIR_BUFFER_USAGE_STORAGE};
    const GirValueId buffer = gir_ssa_transient_buffer(module, &info);
    const GirValueId filled = gir_ssa_fill_buffer(module, buffer, 7, 0, GIR_WHOLE_SIZE);

    Mock mock;
    CHECK(compile_and_execute(module, filled, &mock) == GIR_SUCCESS);
    const Event *created = find_event(&mock, EVENT_CREATE_BUFFER, 0);
    const Event *fill = find_event(&mock, EVENT_FILL, 0);
    CHECK(created && created->buffer_info.size == 103);
    CHECK(fill && fill->size == 100 && fill->data == 7);
    CHECK(fill && fill->buffers[0].external.handle == 1 && fill->buffers[0].size == 103);
    gir_module_free(module);
}

static void
test_views_are_absolute_within_the_image(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = imported_image(module, 1, 3);
    const GirClearValue color = {.color_f32 = {1, 0, 0, 1}};
    const GirValueId cleared = gir_ssa_clear(module, gir_ssa_mip(module, image, 1), &color);

    Mock mock;
    CHECK(compile_and_execute(module, cleared, &mock) == GIR_SUCCESS);
    const Event *clear = find_event(&mock, EVENT_CLEAR, 0);
    CHECK(clear != GIR_NULLPTR);
    if (clear) {
        const GirSubresource range = clear->images[0].range;
        CHECK(range.base_level == 2 && range.level_count == 1);
        CHECK(range.base_layer == 0 && range.layer_count == 1);
        CHECK(clear->images[0].view_type == GIR_IMAGE_VIEW_TYPE_2D);
        CHECK(clear->clear.color_f32[0] == 1);
    }

    const Event *barrier = find_event(&mock, EVENT_BARRIERS, 0);
    CHECK(barrier && barrier->barrier.target == GIR_BARRIER_TARGET_IMAGE);
    CHECK(barrier && barrier->barrier.image.range.base_level == 2);
    CHECK(barrier && barrier->barrier.image.range.level_count == 1);
    CHECK(barrier && barrier->barrier.dst_access == GIR_ACCESS_CLEAR);
    gir_module_free(module);
}

static void
test_whole_upload_covers_the_view(void) {
    GirModule *module = gir_module_new();
    const GirValueId buffer = imported_buffer(module, 1, 4096);
    const GirValueId image = imported_image(module, 0, 2);
    const GirValueId uploaded =
        gir_ssa_copy_buffer_to_image(module, buffer, gir_ssa_mip(module, image, 1));

    Mock mock;
    CHECK(compile_and_execute(module, uploaded, &mock) == GIR_SUCCESS);
    const Event *copy = find_event(&mock, EVENT_COPY_BUFFER_TO_IMAGE, 0);
    CHECK(copy != GIR_NULLPTR);
    if (copy) {
        const GirBufferImageCopy *region = &copy->buffer_image_copy;
        CHECK(region->mip_level == 0 && region->base_layer == 0 && region->layer_count == 1);
        CHECK(region->image_extent.width == 32 && region->image_extent.height == 16);
        CHECK(region->image_extent.depth == 1 && region->aspect == GIR_ASPECT_COLOR);
        CHECK(copy->images[0].range.base_level == 1);
    }

    gir_module_free(module);
}

static void
test_buffer_barriers_fold_into_one_memory_barrier(void) {
    GirModule *module = gir_module_new();
    const GirValueId first = imported_buffer(module, 1, 64);
    const GirValueId second = imported_buffer(module, 2, 64);
    const GirValueId filled_first = gir_ssa_fill_buffer(module, first, 1, 0, GIR_WHOLE_SIZE);
    const GirValueId filled_second = gir_ssa_fill_buffer(module, second, 2, 0, GIR_WHOLE_SIZE);
    const GirBufferCopy region = {.size = GIR_WHOLE_SIZE};
    const GirValueId copied = gir_ssa_copy_buffer(module, filled_first, filled_second, &region);

    Mock mock;
    CHECK(compile_and_execute(module, copied, &mock) == GIR_SUCCESS);
    const Event *barrier = find_event(&mock, EVENT_BARRIERS, 0);
    CHECK(barrier != GIR_NULLPTR);
    if (barrier) {
        CHECK(barrier->barriers_len == 1);
        CHECK(barrier->barrier.target == GIR_BARRIER_TARGET_MEMORY);
        CHECK(barrier->barrier.src_access == GIR_ACCESS_CLEAR);
        CHECK(barrier->barrier.dst_access == GIR_ACCESS_COPY_RW);
    }

    gir_module_free(module);
}

static void
test_out_of_range_copy_aborts_the_frame(void) {
    GirModule *module = gir_module_new();
    const GirValueId src = imported_buffer(module, 1, 64);
    const GirValueId dst = imported_buffer(module, 2, 64);
    const GirBufferCopy region = {.src_offset = 128, .size = 4};
    const GirValueId copied = gir_ssa_copy_buffer(module, src, dst, &region);

    Mock mock;
    CHECK(compile_and_execute(module, copied, &mock) == GIR_ERROR_INVALID_PROGRAM);
    CHECK(mock.is_aborted && !mock.is_submitted);
    CHECK(count_events(&mock, EVENT_COPY_BUFFER) == 0);
    gir_module_free(module);
}

static void
test_rendering_binds_the_pipeline_once(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = imported_image(module, 0, 1);
    const GirResourceAccess attachments[] = {{image, GIR_ACCESS_COLOR_RW}};
    GirValueId end;
    gir_ssa_begin_rendering(module, attachments, 1);
    gir_with_name(module, "main");
    gir_bind_graphics_pipeline(module, 3);
    gir_draw(module, 3, 1);
    gir_draw(module, 6, 2);
    gir_ssa_end_rendering(module, &end);

    Mock mock;
    CHECK(compile_and_execute(module, end, &mock) == GIR_SUCCESS);
    const Event *begin = find_event(&mock, EVENT_BEGIN_RENDERING, 0);
    CHECK(begin != GIR_NULLPTR);
    if (begin) {
        CHECK(begin->rendering.area.width == 64 && begin->rendering.area.height == 32);
        CHECK(begin->rendering.colors_len == 1 && !begin->rendering.has_depth);
        CHECK(begin->color.load_op == GIR_LOAD_OP_LOAD);
        CHECK(begin->color.image.image.external.handle == 9);
    }

    const Event *label = find_event(&mock, EVENT_BEGIN_LABEL, 0);
    CHECK(label && strcmp(label->label, "main") == 0);
    CHECK(count_events(&mock, EVENT_END_LABEL) == 1);
    CHECK(count_events(&mock, EVENT_BIND_GRAPHICS_PIPELINE) == 1);
    const Event *bind = find_event(&mock, EVENT_BIND_GRAPHICS_PIPELINE, 0);
    CHECK(bind && bind->pipeline == 3);
    const Event *second = find_event(&mock, EVENT_DRAW, 1);
    CHECK(count_events(&mock, EVENT_DRAW) == 2);
    CHECK(second && second->counts[0] == 6 && second->counts[1] == 2);
    const Event *viewport = find_event(&mock, EVENT_SET_VIEWPORTS, 0);
    const Event *scissor = find_event(&mock, EVENT_SET_SCISSORS, 0);
    CHECK(count_events(&mock, EVENT_SET_VIEWPORTS) == 1);
    CHECK(count_events(&mock, EVENT_SET_SCISSORS) == 1);
    CHECK(viewport && viewport->viewport.width == 64 && viewport->viewport.height == 32);
    CHECK(scissor && scissor->scissor.width == 64 && scissor->scissor.height == 32);
    CHECK(count_events(&mock, EVENT_END_RENDERING) == 1);
    CHECK(count_events(&mock, EVENT_BEGIN_COMMANDS) == 1);
    CHECK(mock.submits_len == 1 && mock.submits[0].domain == GIR_DOMAIN_GRAPHICS);
    gir_module_free(module);
}

static void
test_a_clear_before_rendering_becomes_the_load_op(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = imported_image(module, 0, 1);
    const GirClearValue color = {.color_f32 = {0, 1, 0, 1}};
    const GirValueId cleared = gir_ssa_clear(module, image, &color);
    const GirResourceAccess attachments[] = {{cleared, GIR_ACCESS_COLOR_WRITE}};
    GirValueId end;
    gir_ssa_begin_rendering(module, attachments, 1);
    gir_bind_graphics_pipeline(module, 1);
    gir_draw(module, 3, 1);
    gir_ssa_end_rendering(module, &end);

    Mock mock;
    CHECK(compile_and_execute(module, end, &mock) == GIR_SUCCESS);
    CHECK(count_events(&mock, EVENT_CLEAR) == 0);
    const Event *begin = find_event(&mock, EVENT_BEGIN_RENDERING, 0);
    CHECK(begin && begin->color.load_op == GIR_LOAD_OP_CLEAR);
    CHECK(begin && begin->color.clear.color_f32[1] == 1);
    gir_module_free(module);
}

static GirValueId
compute_pass(GirModule *module, GirValueId buffer, GirDomainFlag domain) {
    const GirResourceAccess attachments[] = {{buffer, GIR_ACCESS_COMPUTE_RW}};
    gir_ssa_begin_compute(module, attachments, 1);
    gir_with_domain(module, domain);
    gir_bind_compute_pipeline(module, 5);
    gir_dispatch_invocations(module, 20, 9, 1);
    GirValueId end;
    gir_ssa_end_compute(module, &end);

    return end;
}

static void
test_invocations_round_up_to_groups(void) {
    GirModule *module = gir_module_new();
    const GirValueId buffer = imported_buffer(module, 1, 64);
    const GirValueId end = compute_pass(module, buffer, GIR_DOMAIN_GRAPHICS);

    Mock mock;
    CHECK(compile_and_execute(module, end, &mock) == GIR_SUCCESS);
    const Event *bind = find_event(&mock, EVENT_BIND_PIPELINE, 0);
    CHECK(bind && bind->pipeline == 5);
    const Event *dispatch = find_event(&mock, EVENT_DISPATCH, 0);
    CHECK(dispatch != GIR_NULLPTR);
    if (dispatch) {
        CHECK(dispatch->counts[0] == 3 && dispatch->counts[1] == 2 && dispatch->counts[2] == 1);
    }

    gir_module_free(module);
}

static void
test_compute_alone_gets_no_join(void) {
    GirModule *module = gir_module_new();
    const GirValueId buffer = imported_buffer(module, 1, 64);
    const GirValueId end = compute_pass(module, buffer, GIR_DOMAIN_COMPUTE);

    Mock mock;
    CHECK(compile_and_execute(module, end, &mock) == GIR_SUCCESS);
    const Event *dispatch = find_event(&mock, EVENT_DISPATCH, 0);
    const Event *begin = find_event(&mock, EVENT_BEGIN_COMMANDS, 0);
    CHECK(begin && begin->domain == GIR_DOMAIN_COMPUTE);
    CHECK(dispatch && begin && dispatch->list == begin->list);
    CHECK(mock.submits_len == 1);
    CHECK(mock.submits[0].domain == GIR_DOMAIN_COMPUTE && mock.lists_len[0] == 1);
    CHECK(mock.submits[0].waits_len == 0);
    gir_module_free(module);
}

static GirResult
compile_and_execute_pair(GirModule *module, GirValueId first, GirValueId second, Mock *mock) {
    const GirDriver driver = mock_driver(mock);
    const GirValueId roots[2] = {first, second};
    GirProgram *program = gir_module_compile_roots(module, GIR_NULLPTR, 2, roots);
    CHECK(program != GIR_NULLPTR);
    if (!program) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    const GirResult result = gir_execute(program, module, &driver, GIR_NULLPTR);
    gir_program_free(program);

    return result;
}

static void
test_compute_and_graphics_join_on_graphics(void) {
    GirModule *module = gir_module_new();
    const GirValueId first = imported_buffer(module, 1, 64);
    const GirValueId second = imported_buffer(module, 2, 64);
    const GirValueId compute = compute_pass(module, first, GIR_DOMAIN_COMPUTE);
    const GirValueId graphics = compute_pass(module, second, GIR_DOMAIN_GRAPHICS);

    Mock mock;
    CHECK(compile_and_execute_pair(module, compute, graphics, &mock) == GIR_SUCCESS);
    CHECK(mock.submits_len >= 2);
    if (mock.submits_len >= 2) {
        const u32 last = mock.submits_len - 1;
        u32 compute_submit = last;
        for (u32 i = 0; i < last; i++) {
            if (mock.submits[i].domain == GIR_DOMAIN_COMPUTE) {
                compute_submit = i;
            }
        }

        CHECK(compute_submit < last);
        CHECK(mock.submits[last].domain == GIR_DOMAIN_GRAPHICS);
        CHECK(mock.lists_len[last] == 0);
        CHECK(mock.submits[last].waits_len == 1);
        CHECK(mock.first_waits[last].submit == compute_submit);
    }

    gir_module_free(module);
}

static void
test_compute_and_transfer_join_on_compute(void) {
    GirModule *module = gir_module_new();
    const GirValueId first = imported_buffer(module, 1, 64);
    const GirValueId second = imported_buffer(module, 2, 64);
    const GirValueId compute = compute_pass(module, first, GIR_DOMAIN_COMPUTE);
    const GirValueId transfer = compute_pass(module, second, GIR_DOMAIN_TRANSFER);

    Mock mock;
    CHECK(compile_and_execute_pair(module, compute, transfer, &mock) == GIR_SUCCESS);
    CHECK(mock.submits_len >= 2);
    if (mock.submits_len >= 2) {
        const u32 last = mock.submits_len - 1;
        u32 transfer_submit = last;
        for (u32 i = 0; i < last; i++) {
            CHECK(mock.submits[i].domain != GIR_DOMAIN_GRAPHICS);
            if (mock.submits[i].domain == GIR_DOMAIN_TRANSFER) {
                transfer_submit = i;
            }
        }

        CHECK(transfer_submit < last);
        CHECK(mock.submits[last].domain == GIR_DOMAIN_COMPUTE);
        CHECK(mock.lists_len[last] == 0);
        CHECK(mock.submits[last].waits_len == 1);
        CHECK(mock.first_waits[last].submit == transfer_submit);
    }

    gir_module_free(module);
}

static GirValueId
filled_buffer(GirModule *module) {
    const GirValueId buffer = imported_buffer(module, 1, 64);

    return gir_ssa_fill_buffer(module, buffer, 1, 0, GIR_WHOLE_SIZE);
}

static void
test_execute_uses_the_default_ring_and_no_waits(void) {
    GirModule *module = gir_module_new();
    const GirValueId filled = filled_buffer(module);

    Mock mock;
    CHECK(compile_and_execute(module, filled, &mock) == GIR_SUCCESS);
    CHECK(mock.begins_len == 1 && mock.begin_ring == GIR_NULLPTR);
    CHECK(mock.frame_waits_len == 0);
    gir_module_free(module);
}

static void
test_after_points_reach_submit_frame_deduplicated(void) {
    GirModule *module = gir_module_new();
    const GirValueId filled = filled_buffer(module);
    gir_after(module, (GirSyncPoint){.queue = 0, .value = 5});
    gir_after(module, (GirSyncPoint){.queue = 0, .value = 3});
    gir_after(module, (GirSyncPoint){.queue = 2, .value = 7});
    gir_after(module, (GirSyncPoint){.queue = 1, .value = 0});

    Mock mock;
    CHECK(compile_and_execute(module, filled, &mock) == GIR_SUCCESS);
    CHECK(mock.frame_waits_len == 2);
    if (mock.frame_waits_len == 2) {
        CHECK(mock.frame_waits[0].queue == 0 && mock.frame_waits[0].value == 5);
        CHECK(mock.frame_waits[1].queue == 2 && mock.frame_waits[1].value == 7);
    }

    gir_module_free(module);
}

static void
test_push_constant_address_is_patched_in(void) {
    GirModule *module = gir_module_new();
    const GirValueId buffer = imported_buffer(module, 1, 64);
    const GirValueId target = imported_buffer(module, 4, 64);
    const GirResourceAccess attachments[] = {
        {buffer, GIR_ACCESS_COMPUTE_RW},
        {target, GIR_ACCESS_COMPUTE_READ},
    };
    gir_ssa_begin_compute(module, attachments, 2);
    gir_bind_compute_pipeline(module, 5);
    const u32 value = 0xabcd;
    gir_push_constant_bytes(module, 0, sizeof(value), &value);
    gir_ssa_push_constant_address(module, 8, target);
    gir_dispatch(module, 1, 1, 1);
    gir_dispatch(module, 2, 1, 1);
    GirValueId ends[2];
    gir_ssa_end_compute(module, ends);

    Mock mock;
    CHECK(compile_and_execute(module, ends[0], &mock) == GIR_SUCCESS);
    CHECK(count_events(&mock, EVENT_PUSH_CONSTANTS) == 1);
    CHECK(count_events(&mock, EVENT_DISPATCH) == 2);
    const Event *push = find_event(&mock, EVENT_PUSH_CONSTANTS, 0);
    CHECK(push != GIR_NULLPTR);
    if (push) {
        u32 pushed;
        u64 address;
        memcpy(&pushed, push->push, sizeof(pushed));
        memcpy(&address, push->push + 8, sizeof(address));
        CHECK(push->offset == 0 && push->size == 16);
        CHECK(pushed == value && address == 4 * 0x1000);
    }

    gir_module_free(module);
}

typedef struct Declared Declared;
struct Declared {
    GirDescriptorBinding bindings[2];
};

static const GirDescriptorBinding *
declared_bindings(const void *user, GirPipelineId pipeline, u32 *len) {
    (void)pipeline;
    *len = 2;

    return ((const Declared *)user)->bindings;
}

static GIR_BOOL
declared_bindless_set(const void *user, GirPipelineId pipeline, u32 *set) {
    (void)user;
    (void)pipeline;
    (void)set;

    return false;
}

static void
test_descriptors_are_sorted_and_set_once(void) {
    GirModule *module = gir_module_new();
    const GirValueId first = imported_buffer(module, 1, 64);
    const GirValueId second = imported_buffer(module, 2, 64);
    const GirResourceAccess attachments[] = {
        {first, GIR_ACCESS_COMPUTE_RW},
        {second, GIR_ACCESS_COMPUTE_RW},
    };
    gir_ssa_begin_compute(module, attachments, 2);
    gir_bind_compute_pipeline(module, 5);
    gir_ssa_bind_buffer(module, 0, 1, first);
    gir_ssa_bind_buffer(module, 0, 0, second);
    gir_dispatch(module, 1, 1, 1);
    gir_dispatch(module, 1, 1, 1);
    GirValueId ends[2];
    gir_ssa_end_compute(module, ends);

    Declared declared = {0};
    for (u32 i = 0; i < 2; i++) {
        declared.bindings[i] = (GirDescriptorBinding){
            .binding = i,
            .type = GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .count = 1,
            .stages = GIR_SHADER_STAGE_COMPUTE,
            .access = GIR_ACCESS_COMPUTE_RW,
        };
    }

    const GirPipelineBindings pipelines = {
        .user = &declared,
        .bindings = declared_bindings,
        .bindless_set = declared_bindless_set,
    };
    Mock mock;
    CHECK(compile_and_execute_with(module, &pipelines, ends[0], &mock) == GIR_SUCCESS);
    CHECK(count_events(&mock, EVENT_SET_DESCRIPTORS) == 1);
    const Event *set = find_event(&mock, EVENT_SET_DESCRIPTORS, 0);
    CHECK(set != GIR_NULLPTR);
    if (set) {
        CHECK(set->pipeline == 5 && set->descriptors_len == 2);
        CHECK(set->descriptors[0].binding == 0 && set->descriptors[0].buffer.external.handle == 2);
        CHECK(set->descriptors[1].binding == 1 && set->descriptors[1].buffer.external.handle == 1);
        CHECK(set->descriptors[0].type == GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        CHECK(set->descriptors[0].access == GIR_ACCESS_COMPUTE_RW);
    }

    gir_module_free(module);
}

typedef struct Callback Callback;
struct Callback {
    GirValueId resource;
    u32 binding;
    GIR_BOOL is_called;
    GIR_BOOL is_found;
    GIR_BOOL is_transferring;
    GirImageView image;
    GirAccess access;
    GirRect2D area;
};

static void
record_dispatch(void *user, GirRecorder *recorder) {
    Callback *callback = user;
    callback->is_called = true;
    GirBuffer buffer;
    callback->is_found = gir_recorder_buffer(recorder, callback->resource, &buffer);
    if (callback->is_found) {
        gir_recorder_bind_buffer(recorder, 0, callback->binding, &buffer, 0, GIR_WHOLE_SIZE);
    }

    gir_recorder_dispatch(recorder, 4, 1, 1);
}

static GirModule *
callback_compute(Callback *callback, GirValueId *end) {
    GirModule *module = gir_module_new();
    const GirValueId first = imported_buffer(module, 1, 64);
    const GirValueId second = imported_buffer(module, 2, 64);
    const GirResourceAccess attachments[] = {
        {first, GIR_ACCESS_COMPUTE_RW},
        {second, GIR_ACCESS_COMPUTE_RW},
    };
    callback->resource = second;
    gir_ssa_begin_compute(module, attachments, 2);
    gir_bind_compute_pipeline(module, 5);
    gir_ssa_bind_buffer(module, 0, 0, first);
    gir_record(module, record_dispatch, callback, 0);
    GirValueId ends[2];
    gir_ssa_end_compute(module, ends);
    *end = ends[0];

    return module;
}

static Declared
two_storage_buffers(void) {
    Declared declared = {0};
    for (u32 i = 0; i < 2; i++) {
        declared.bindings[i] = (GirDescriptorBinding){
            .binding = i,
            .type = GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .count = 1,
            .stages = GIR_SHADER_STAGE_COMPUTE,
            .access = GIR_ACCESS_COMPUTE_RW,
        };
    }

    return declared;
}

static void
test_callback_adds_to_the_pass_descriptors(void) {
    Callback callback = {.binding = 1};
    GirValueId end;
    GirModule *module = callback_compute(&callback, &end);
    const Declared declared = two_storage_buffers();
    const GirPipelineBindings pipelines = {
        .user = &declared,
        .bindings = declared_bindings,
        .bindless_set = declared_bindless_set,
    };

    Mock mock;
    CHECK(compile_and_execute_with(module, &pipelines, end, &mock) == GIR_SUCCESS);
    CHECK(callback.is_called && callback.is_found);
    CHECK(count_events(&mock, EVENT_BIND_PIPELINE) == 1);
    CHECK(count_events(&mock, EVENT_SET_DESCRIPTORS) == 1);
    const Event *set = find_event(&mock, EVENT_SET_DESCRIPTORS, 0);
    CHECK(set != GIR_NULLPTR);
    if (set) {
        CHECK(set->pipeline == 5 && set->descriptors_len == 2);
        CHECK(set->descriptors[0].buffer.external.handle == 1);
        CHECK(set->descriptors[1].buffer.external.handle == 2);
        CHECK(set->descriptors[1].access == GIR_ACCESS_COMPUTE_RW);
    }

    const Event *dispatch = find_event(&mock, EVENT_DISPATCH, 0);
    CHECK(dispatch && dispatch->counts[0] == 4 && dispatch->counts[1] == 1);
    gir_module_free(module);
}

static void
test_callback_binding_an_undeclared_slot_aborts(void) {
    Callback callback = {.binding = 7};
    GirValueId end;
    GirModule *module = callback_compute(&callback, &end);
    const Declared declared = two_storage_buffers();
    const GirPipelineBindings pipelines = {
        .user = &declared,
        .bindings = declared_bindings,
        .bindless_set = declared_bindless_set,
    };

    Mock mock;
    CHECK(compile_and_execute_with(module, &pipelines, end, &mock) == GIR_ERROR_INVALID_PROGRAM);
    CHECK(callback.is_called && mock.is_aborted);
    CHECK(count_events(&mock, EVENT_DISPATCH) == 0);
    gir_module_free(module);
}

static void
record_transfers(void *user, GirRecorder *recorder) {
    Callback *callback = user;
    callback->is_called = true;
    GirBuffer buffer;
    callback->is_found = gir_recorder_buffer(recorder, callback->resource, &buffer);
    if (callback->is_found) {
        gir_recorder_fill_buffer(recorder, &buffer, 3, 0, GIR_WHOLE_SIZE);
        gir_recorder_copy_buffer(
            recorder,
            &buffer,
            &buffer,
            &(GirBufferCopy){.dst_offset = 32, .size = 32}
        );
    }
}

static void
test_callback_transfers_wait_on_each_other(void) {
    GirModule *module = gir_module_new();
    const GirValueId buffer = imported_buffer(module, 1, 64);
    Callback callback = {.resource = buffer};
    const GirResourceAccess attachments[] = {{buffer, GIR_ACCESS_TRANSFER_RW}};
    gir_ssa_begin_compute(module, attachments, 1);
    gir_record(module, record_transfers, &callback, 0);
    GirValueId end;
    gir_ssa_end_compute(module, &end);

    Mock mock;
    CHECK(compile_and_execute(module, end, &mock) == GIR_SUCCESS);
    CHECK(callback.is_called && callback.is_found);
    const Event *fill = find_event(&mock, EVENT_FILL, 0);
    const Event *copy = find_event(&mock, EVENT_COPY_BUFFER, 0);
    CHECK(fill && fill->size == 64 && fill->data == 3);
    CHECK(copy && copy->buffer_copy.dst_offset == 32 && copy->buffer_copy.size == 32);
    const Event *barrier = GIR_NULLPTR;
    for (u32 i = 0; i < mock.events_len; i++) {
        if (&mock.events[i] == copy) {
            break;
        }

        if (mock.events[i].kind == EVENT_BARRIERS) {
            barrier = &mock.events[i];
        }
    }

    CHECK(barrier && fill && barrier > fill);
    CHECK(barrier && barrier->barrier.target == GIR_BARRIER_TARGET_MEMORY);
    CHECK(barrier && barrier->barrier.src_access == GIR_ACCESS_TRANSFER_RW);
    gir_module_free(module);
}

static void
record_in_rendering(void *user, GirRecorder *recorder) {
    Callback *callback = user;
    callback->is_called = true;
    callback->is_found =
        gir_recorder_image(recorder, callback->resource, &callback->image, &callback->access);
    callback->area = gir_recorder_render_area(recorder);
    const GirRect2DSpec half = {
        .kind = GIR_RECT2D_RELATIVE,
        .data.relative = {.width = 0.5f, .height = 1.0f},
    };
    gir_recorder_set_scissor(recorder, 1, &half);
    gir_recorder_draw(recorder, 3, 1, 0, 0);
    if (callback->is_transferring) {
        GirBuffer buffer = {.external = {.handle = 4}, .size = 16};
        gir_recorder_fill_buffer(recorder, &buffer, 0, 0, GIR_WHOLE_SIZE);
    }
}

static GirResult
run_callback_in_rendering(Callback *callback, Mock *mock) {
    GirModule *module = gir_module_new();
    const GirValueId image = imported_image(module, 0, 1);
    callback->resource = image;
    const GirResourceAccess attachments[] = {{image, GIR_ACCESS_COLOR_RW}};
    gir_ssa_begin_rendering(module, attachments, 1);
    gir_bind_graphics_pipeline(module, 2);
    gir_record(module, record_in_rendering, callback, 0);
    GirValueId end;
    gir_ssa_end_rendering(module, &end);
    const GirResult result = compile_and_execute(module, end, mock);
    gir_module_free(module);

    return result;
}

static void
test_callback_sees_the_pass_it_records_into(void) {
    Callback callback = {0};
    Mock mock;
    CHECK(run_callback_in_rendering(&callback, &mock) == GIR_SUCCESS);
    CHECK(callback.is_called && callback.is_found);
    CHECK(callback.image.image.external.handle == 9);
    CHECK(callback.access == GIR_ACCESS_COLOR_RW);
    CHECK(callback.area.width == 64 && callback.area.height == 32);
    CHECK(count_events(&mock, EVENT_BIND_GRAPHICS_PIPELINE) == 1);
    CHECK(count_events(&mock, EVENT_DRAW) == 1);
    const Event *scissor = find_event(&mock, EVENT_SET_SCISSORS, 1);
    CHECK(scissor && scissor->data == 1 && scissor->scissor.width == 32);
}

static void
test_callback_transfer_inside_rendering_aborts(void) {
    Callback callback = {.is_transferring = true};
    Mock mock;
    CHECK(run_callback_in_rendering(&callback, &mock) == GIR_ERROR_INVALID_PROGRAM);
    CHECK(mock.is_aborted && count_events(&mock, EVENT_FILL) == 0);
}

static void
test_callback_without_a_function_does_nothing(void) {
    GirModule *module = gir_module_new();
    const GirValueId buffer = imported_buffer(module, 1, 64);
    const GirResourceAccess attachments[] = {{buffer, GIR_ACCESS_COMPUTE_RW}};
    gir_ssa_begin_compute(module, attachments, 1);
    gir_bind_compute_pipeline(module, 5);
    gir_record(module, GIR_NULLPTR, GIR_NULLPTR, 0);
    GirValueId end;
    gir_ssa_end_compute(module, &end);

    Mock mock;
    CHECK(compile_and_execute(module, end, &mock) == GIR_SUCCESS);
    CHECK(count_events(&mock, EVENT_DISPATCH) == 0);
    gir_module_free(module);
}

static void
test_imported_buffer_fills_its_construct(void) {
    GirModule *module = gir_module_new();
    const GirBuffer imported = {.external = {.handle = 7}, .size = 32};
    const GirValueId buffer = gir_ssa_import_buffer(module, &imported, GIR_ACCESS_NONE);
    const GirValueId filled = gir_ssa_fill_buffer(module, buffer, 1, 0, GIR_WHOLE_SIZE);

    Mock mock;
    CHECK(compile_and_execute(module, filled, &mock) == GIR_SUCCESS);
    const Event *fill = find_event(&mock, EVENT_FILL, 0);
    CHECK(fill && fill->buffers[0].external.handle == 7 && fill->size == 32);
    CHECK(count_events(&mock, EVENT_CREATE_BUFFER) == 0);
    gir_module_free(module);
}

static void
test_imported_image_range_reaches_the_clear(void) {
    GirModule *module = gir_module_new();
    const GirImage imported = {
        .external = {.handle = 5},
        .extent = {16, 16, 1},
        .format = GIR_FORMAT_RGBA8_UNORM,
        .samples = GIR_SAMPLES_1,
        .image_type = GIR_IMAGE_TYPE_2D,
        .view_type = GIR_IMAGE_VIEW_TYPE_2D,
        .usage = GIR_IMAGE_USAGE_TRANSFER_DST,
        .base_level = 1,
        .level_count = 2,
        .layer_count = 1,
    };
    const GirValueId image = gir_ssa_import_image(module, &imported, GIR_ACCESS_NONE);
    const GirClearValue color = {.color_f32 = {1, 1, 1, 1}};
    const GirValueId cleared = gir_ssa_clear(module, image, &color);

    Mock mock;
    CHECK(compile_and_execute(module, cleared, &mock) == GIR_SUCCESS);
    const Event *clear = find_event(&mock, EVENT_CLEAR, 0);
    CHECK(clear && clear->images[0].image.external.handle == 5);
    CHECK(
        clear && clear->images[0].range.base_level == 1 && clear->images[0].range.level_count == 2
    );
    gir_module_free(module);
}

static void
test_update_buffer_carries_its_bytes(void) {
    GirModule *module = gir_module_new();
    const GirValueId buffer = imported_buffer(module, 1, 64);
    const u32 data[2] = {0x1234, 0x5678};
    const GirValueId updated = gir_ssa_update_buffer(module, buffer, sizeof(data), data, 16);

    Mock mock;
    CHECK(compile_and_execute(module, updated, &mock) == GIR_SUCCESS);
    const Event *update = find_event(&mock, EVENT_UPDATE, 0);
    CHECK(update && update->offset == 16 && update->size == 8 && update->data == 0x1234);
    gir_module_free(module);
}

static void
test_push_constants_carry_their_bytes(void) {
    GirModule *module = gir_module_new();
    const GirValueId buffer = imported_buffer(module, 1, 64);
    const GirResourceAccess attachments[] = {{buffer, GIR_ACCESS_COMPUTE_RW}};
    const u32 data[2] = {11, 22};
    gir_ssa_begin_compute(module, attachments, 1);
    gir_bind_compute_pipeline(module, 5);
    gir_push_constant_bytes(module, 4, sizeof(data), data);
    gir_dispatch(module, 1, 1, 1);
    GirValueId end;
    gir_ssa_end_compute(module, &end);

    Mock mock;
    CHECK(compile_and_execute(module, end, &mock) == GIR_SUCCESS);
    const Event *push = find_event(&mock, EVENT_PUSH_CONSTANTS, 0);
    CHECK(push && push->offset == 4 && push->size == 8);
    if (push) {
        u32 pushed[2];
        memcpy(pushed, push->push, sizeof(pushed));
        CHECK(pushed[0] == 11 && pushed[1] == 22);
    }

    gir_module_free(module);
}

static void
test_dispatch_counts_reach_the_driver(void) {
    const u32 counts[] = {2, 9};
    for (u32 i = 0; i < 2; i++) {
        GirModule *module = gir_module_new();
        const GirValueId buffer = imported_buffer(module, 1, 64);
        const GirResourceAccess attachments[] = {{buffer, GIR_ACCESS_COMPUTE_RW}};
        gir_ssa_begin_compute(module, attachments, 1);
        gir_bind_compute_pipeline(module, 5);
        gir_dispatch(module, counts[i], 1, 1);
        GirValueId end;
        gir_ssa_end_compute(module, &end);

        Mock mock;
        CHECK(compile_and_execute(module, end, &mock) == GIR_SUCCESS);
        const Event *dispatch = find_event(&mock, EVENT_DISPATCH, 0);
        CHECK(dispatch && dispatch->counts[0] == counts[i]);
        gir_module_free(module);
    }
}

static const GirExternalSwapchain test_swapchain = {.handle = 5};
static const GirExtent2D test_swapchain_extent = {64, 32};

static void
test_acquired_image_is_waited_for_and_presented(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = gir_ssa_acquire_next_image(
        module,
        &test_swapchain,
        GIR_FORMAT_BGRA8_UNORM,
        GIR_SAMPLES_1,
        &test_swapchain_extent
    );
    const GirClearValue color = {.color_f32 = {0, 0, 1, 1}};
    const GirValueId cleared = gir_ssa_clear(module, image, &color);
    const GirValueId presented =
        gir_ssa_export_to(module, cleared, GIR_ACCESS_PRESENT, GIR_DOMAIN_PRESENT);

    Mock mock;
    CHECK(compile_and_execute(module, presented, &mock) == GIR_SUCCESS);
    const Event *clear = find_event(&mock, EVENT_CLEAR, 0);
    CHECK(clear && clear->images[0].image.external.handle == 502);
    CHECK(mock.submits_len == 1 && mock.lists_len[0] == 1);
    CHECK(mock.submits[0].acquire_waits_len == 1 && mock.submits[0].presents_len == 1);
    CHECK(mock.acquire_waits[0].acquire == 0);
    CHECK(mock.acquire_waits[0].access == GIR_ACCESS_CLEAR);
    CHECK(mock.presents[0].swapchain.handle == 5 && mock.presents[0].image_index == 2);
    gir_module_free(module);
}

static void
test_only_acquired_images_can_be_presented(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = imported_image(module, 0, 1);
    const GirValueId presented =
        gir_ssa_export_to(module, image, GIR_ACCESS_PRESENT, GIR_DOMAIN_PRESENT);

    Mock mock;
    CHECK(compile_and_execute(module, presented, &mock) == GIR_ERROR_INVALID_PROGRAM);
    CHECK(mock.is_aborted && !mock.is_submitted);
    gir_module_free(module);
}

static void
test_untouched_acquire_is_still_waited_for(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = gir_ssa_acquire_next_image(
        module,
        &test_swapchain,
        GIR_FORMAT_BGRA8_UNORM,
        GIR_SAMPLES_1,
        &test_swapchain_extent
    );

    Mock mock;
    CHECK(compile_and_execute(module, image, &mock) == GIR_SUCCESS);
    CHECK(mock.submits_len == 1 && mock.lists_len[0] == 0);
    CHECK(mock.submits[0].acquire_waits_len == 1 && mock.submits[0].presents_len == 0);
    CHECK(mock.acquire_waits[0].access == GIR_ACCESS_MEMORY_RW);
    gir_module_free(module);
}

static void
test_acquire_uses_the_given_swapchain(void) {
    GirModule *module = gir_module_new();
    const GirExternalSwapchain window = {.handle = 7};
    const GirValueId image = gir_ssa_acquire_next_image(
        module,
        &window,
        GIR_FORMAT_BGRA8_UNORM,
        GIR_SAMPLES_1,
        &test_swapchain_extent
    );
    const GirValueId presented =
        gir_ssa_export_to(module, image, GIR_ACCESS_PRESENT, GIR_DOMAIN_PRESENT);

    Mock mock;
    CHECK(compile_and_execute(module, presented, &mock) == GIR_SUCCESS);
    CHECK(mock.submits_len == 1 && mock.presents[0].swapchain.handle == 7);
    CHECK(mock.acquire_waits[0].access == GIR_ACCESS_PRESENT);
    gir_module_free(module);
}

static GirModule *
two_builds(const void *builds, u32 builds_len, GirValueId *root) {
    GirModule *module = gir_module_new();
    const GirValueId scratch = imported_buffer(module, 3, 256);
    const GirValueId vertices = imported_buffer(module, 4, 128);
    const GirValueId structure = imported_buffer(module, 6, 512);
    const GirAccelerationStructureAddress addresses[] = {
        {.build_index = 0,
         .kind = GIR_ACCELERATION_STRUCTURE_ADDRESS_VERTICES,
         .buffer = vertices,
         .offset = 16},
        {.build_index = 1, .kind = GIR_ACCELERATION_STRUCTURE_ADDRESS_SCRATCH, .buffer = scratch},
    };
    const GirResourceAccess resources[] = {
        {structure, GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_WRITE},
    };
    gir_ssa_build_acceleration_structures(
        module,
        builds,
        builds_len,
        addresses,
        2,
        resources,
        1,
        root
    );

    return module;
}

static void
test_builds_run_one_at_a_time_with_addresses(void) {
    const int descriptions[2] = {0};
    GirValueId built;
    GirModule *module = two_builds(descriptions, 2, &built);

    Mock mock;
    CHECK(compile_and_execute(module, built, &mock) == GIR_SUCCESS);
    CHECK(count_events(&mock, EVENT_BUILD_ACCELERATION_STRUCTURE) == 2);
    const Event *first = find_event(&mock, EVENT_BUILD_ACCELERATION_STRUCTURE, 0);
    const Event *second = find_event(&mock, EVENT_BUILD_ACCELERATION_STRUCTURE, 1);
    CHECK(first && first->builds == descriptions && first->data == 0 && first->patches_len == 1);
    CHECK(first && first->patch.kind == GIR_ACCELERATION_STRUCTURE_ADDRESS_VERTICES);
    CHECK(first && first->patch.address == 4 * 0x1000 + 16);
    CHECK(second && second->data == 1 && second->patch.address == 3 * 0x1000);
    const Event *between = GIR_NULLPTR;
    for (const Event *event = first; event && event < second; event++) {
        if (event->kind == EVENT_BARRIERS) {
            between = event;
        }
    }

    CHECK(between && between->barrier.target == GIR_BARRIER_TARGET_MEMORY);
    CHECK(between && between->barrier.src_access == GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_RW);
    gir_module_free(module);
}

static void
test_no_builds_run_nothing(void) {
    GirModule *module = gir_module_new();
    const GirValueId structure = imported_buffer(module, 6, 512);
    const GirResourceAccess resources[] = {
        {structure, GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_WRITE},
    };
    GirValueId built;
    gir_ssa_build_acceleration_structures(
        module,
        GIR_NULLPTR,
        0,
        GIR_NULLPTR,
        0,
        resources,
        1,
        &built
    );

    Mock mock;
    CHECK(compile_and_execute(module, built, &mock) == GIR_SUCCESS);
    CHECK(count_events(&mock, EVENT_BUILD_ACCELERATION_STRUCTURE) == 0);
    gir_module_free(module);
}

static void
test_properties_are_written_into_a_property_pool(void) {
    for (u32 is_timestamp = 0; is_timestamp <= 1; is_timestamp++) {
        GirModule *module = gir_module_new();
        const GirValueId source = imported_buffer(module, 6, 512);
        const GirValueId queries = gir_ssa_transient_query_pool(
            module,
            is_timestamp ? GIR_QUERY_TYPE_TIMESTAMP
                         : GIR_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE,
            4
        );
        const GirExternalAccelerationStructure structure = {.handle = 9};
        const GirValueId written =
            gir_ssa_write_acceleration_structure_properties(module, source, &structure, queries, 2);

        Mock mock;
        if (is_timestamp) {
            CHECK(compile_and_execute(module, written, &mock) == GIR_ERROR_INVALID_PROGRAM);
            CHECK(count_events(&mock, EVENT_WRITE_PROPERTIES) == 0);
        } else {
            CHECK(compile_and_execute(module, written, &mock) == GIR_SUCCESS);
            const Event *created = find_event(&mock, EVENT_CREATE_QUERY_POOL, 0);
            const Event *write = find_event(&mock, EVENT_WRITE_PROPERTIES, 0);
            CHECK(created && created->query_pool.count == 4);
            CHECK(write && write->structures[0] == 9 && write->data == 2);
            CHECK(write && write->query_pool.external.handle == 300);
        }

        gir_module_free(module);
    }
}

static void
test_imported_query_pool_is_written(void) {
    GirModule *module = gir_module_new();
    const GirValueId source = imported_buffer(module, 6, 512);
    const GirQueryPool pool = {
        .external = {.handle = 77},
        .type = GIR_QUERY_TYPE_ACCELERATION_STRUCTURE_SERIALIZATION_SIZE,
        .count = 1,
    };
    const GirValueId queries = gir_ssa_import_query_pool(module, &pool);
    const GirExternalAccelerationStructure structure = {.handle = 9};
    const GirValueId written =
        gir_ssa_write_acceleration_structure_properties(module, source, &structure, queries, 0);

    Mock mock;
    CHECK(compile_and_execute(module, written, &mock) == GIR_SUCCESS);
    const Event *write = find_event(&mock, EVENT_WRITE_PROPERTIES, 0);
    CHECK(write && write->query_pool.external.handle == 77 && write->data == 0);
    CHECK(count_events(&mock, EVENT_CREATE_QUERY_POOL) == 0);
    gir_module_free(module);
}

static void
test_acceleration_structure_copy_is_recorded(void) {
    GirModule *module = gir_module_new();
    const GirValueId src = imported_buffer(module, 6, 512);
    const GirValueId dst = imported_buffer(module, 7, 256);
    const GirExternalAccelerationStructure source = {.handle = 10};
    const GirExternalAccelerationStructure destination = {.handle = 11};
    const GirValueId copied = gir_ssa_copy_acceleration_structure(
        module,
        src,
        dst,
        &source,
        &destination,
        GIR_ACCELERATION_STRUCTURE_COPY_MODE_COMPACT
    );

    Mock mock;
    CHECK(compile_and_execute(module, copied, &mock) == GIR_SUCCESS);
    const Event *copy = find_event(&mock, EVENT_COPY_ACCELERATION_STRUCTURE, 0);
    CHECK(copy && copy->structures[0] == 10 && copy->structures[1] == 11);
    CHECK(copy && copy->data == GIR_ACCELERATION_STRUCTURE_COPY_MODE_COMPACT);
    gir_module_free(module);
}

int
main(void) {
    test_whole_buffer_copy_takes_the_smaller_size();
    test_a_fill_on_transfer_is_one_transfer_submit();
    test_a_copy_into_a_concurrent_image_stays_on_transfer();
    test_a_copy_into_an_exclusive_image_goes_back_to_graphics();
    test_a_domain_after_a_blit_moves_nothing();
    test_transient_buffer_is_created_and_filled_whole();
    test_views_are_absolute_within_the_image();
    test_whole_upload_covers_the_view();
    test_buffer_barriers_fold_into_one_memory_barrier();
    test_out_of_range_copy_aborts_the_frame();
    test_rendering_binds_the_pipeline_once();
    test_a_clear_before_rendering_becomes_the_load_op();
    test_invocations_round_up_to_groups();
    test_compute_alone_gets_no_join();
    test_compute_and_graphics_join_on_graphics();
    test_compute_and_transfer_join_on_compute();
    test_execute_uses_the_default_ring_and_no_waits();
    test_after_points_reach_submit_frame_deduplicated();
    test_push_constant_address_is_patched_in();
    test_descriptors_are_sorted_and_set_once();
    test_callback_adds_to_the_pass_descriptors();
    test_callback_binding_an_undeclared_slot_aborts();
    test_callback_transfers_wait_on_each_other();
    test_callback_sees_the_pass_it_records_into();
    test_callback_transfer_inside_rendering_aborts();
    test_callback_without_a_function_does_nothing();
    test_imported_buffer_fills_its_construct();
    test_imported_image_range_reaches_the_clear();
    test_update_buffer_carries_its_bytes();
    test_push_constants_carry_their_bytes();
    test_dispatch_counts_reach_the_driver();
    test_acquired_image_is_waited_for_and_presented();
    test_only_acquired_images_can_be_presented();
    test_untouched_acquire_is_still_waited_for();
    test_acquire_uses_the_given_swapchain();
    test_builds_run_one_at_a_time_with_addresses();
    test_no_builds_run_nothing();
    test_properties_are_written_into_a_property_pool();
    test_imported_query_pool_is_written();
    test_acceleration_structure_copy_is_recorded();

    return gir_test_failed;
}
