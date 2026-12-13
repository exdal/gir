#include "gir/gir_driver.h"
#include "gir/gir_module.h"

#include "test.h"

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
};

typedef struct Mock Mock;
struct Mock {
    Event events[MAX_EVENTS];
    u32 events_len;
    u64 next_handle;
    u32 submits_len;
    GirSubmit submits[8];
    u32 lists_len[8];
    GIR_BOOL is_begun;
    GIR_BOOL is_submitted;
    GIR_BOOL is_aborted;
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
mock_begin_frame(void *user, GirDriverFrame **frame) {
    Mock *mock = user;
    mock->is_begun = true;
    frame_storage.mock = mock;
    *frame = &frame_storage;

    return GIR_SUCCESS;
}

static GirResult
mock_submit_frame(GirDriverFrame *frame, const GirSubmit *submits, u32 submits_len) {
    Mock *mock = frame->mock;
    mock->is_submitted = true;
    mock->submits_len = submits_len;
    for (u32 i = 0; i < submits_len && i < 8; ++i) {
        mock->submits[i] = submits[i];
        mock->submits[i].command_lists = GIR_NULLPTR;
        mock->submits[i].waits = GIR_NULLPTR;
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
    buffer->external.handle = ++frame->mock->next_handle;

    return GIR_SUCCESS;
}

static GirResult
mock_create_image(GirDriverFrame *frame, const GirImageInfo *info, GirImage *image) {
    Event *event = push_event(frame, EVENT_CREATE_IMAGE, 0);
    event->image_info = *info;
    image->external.handle = ++frame->mock->next_handle;

    return GIR_SUCCESS;
}

static GirResult
mock_begin_commands(GirDriverFrame *frame, GirDomainFlag domain, GirCommandList *list) {
    *list = 100 + ++frame->mock->next_handle;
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

static GirDriver
mock_driver(Mock *mock) {
    *mock = (Mock){0};

    return (GirDriver){
        .user = mock,
        .begin_frame = mock_begin_frame,
        .submit_frame = mock_submit_frame,
        .abort_frame = mock_abort_frame,
        .create_buffer = mock_create_buffer,
        .create_image = mock_create_image,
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
    };
}

static const Event *
find_event(const Mock *mock, EventKind kind, u32 nth) {
    for (u32 i = 0; i < mock->events_len; ++i) {
        if (mock->events[i].kind == kind && nth-- == 0) {
            return &mock->events[i];
        }
    }

    return GIR_NULLPTR;
}

static u32
count_events(const Mock *mock, EventKind kind) {
    u32 count = 0;
    for (u32 i = 0; i < mock->events_len; ++i) {
        count += mock->events[i].kind == kind;
    }

    return count;
}

static GirResult
compile_and_execute(GirModule *module, GirValueId root, Mock *mock) {
    const GirDriver driver = mock_driver(mock);
    GirProgram *program = gir_module_compile(module, GIR_NULLPTR, 1, &root);
    CHECK(program != GIR_NULLPTR);
    if (!program) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    const GirResult result = gir_execute(program, &driver);
    gir_program_free(program);

    return result;
}

static GirValueId
imported_buffer(GirModule *module, u64 handle, u64 size) {
    const GirBuffer buffer = {.external = {.handle = handle}, .size = size};

    return gir_import_buffer(module, &buffer, GIR_ACCESS_NONE);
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
        .usage = GIR_IMAGE_USAGE_TRANSFER_DST,
        .base_level = base_level,
        .level_count = level_count,
        .layer_count = 1,
    };

    return gir_import_image(module, &image, GIR_ACCESS_NONE);
}

static void
test_whole_buffer_copy_takes_the_smaller_size(void) {
    GirModule *module = gir_module_new();
    const GirValueId src = imported_buffer(module, 1, 256);
    const GirValueId dst = imported_buffer(module, 2, 128);
    const GirBufferCopy region = {.src_offset = 64, .size = GIR_WHOLE_SIZE};
    const GirValueId copied = gir_copy_buffer(module, src, dst, &region);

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
    const GirValueId buffer = gir_transient_buffer(module, &info);
    const GirValueId filled = gir_fill_buffer(module, buffer, 7, 0, GIR_WHOLE_SIZE);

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
    const GirValueId cleared = gir_clear(module, gir_mip(module, image, 1), &color);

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
    const GirValueId uploaded = gir_copy_buffer_to_image(module, buffer, gir_mip(module, image, 1));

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
    const GirValueId filled_first = gir_fill_buffer(module, first, 1, 0, GIR_WHOLE_SIZE);
    const GirValueId filled_second = gir_fill_buffer(module, second, 2, 0, GIR_WHOLE_SIZE);
    const GirBufferCopy region = {.size = GIR_WHOLE_SIZE};
    const GirValueId copied = gir_copy_buffer(module, filled_first, filled_second, &region);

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

static GirModule *
selected_fill(GIR_BOOL is_taken, GirValueId *root) {
    GirModule *module = gir_module_new();
    const GirValueId buffer = imported_buffer(module, 1, 64);
    const GirValueId condition = gir_declare_bool_var(module, "condition", is_taken);
    gir_if(module, condition);
    const GirValueId filled = gir_fill_buffer(module, buffer, 5, 0, GIR_WHOLE_SIZE);
    gir_else(module, &filled, 1);
    GirValueId merged;
    gir_end_if(module, &buffer, 1, &merged);
    *root = gir_fill_buffer(module, merged, 6, 0, GIR_WHOLE_SIZE);

    return module;
}

static void
test_selection_follows_the_condition(void) {
    GirValueId root;
    GirModule *taken = selected_fill(true, &root);
    Mock mock;
    CHECK(compile_and_execute(taken, root, &mock) == GIR_SUCCESS);
    CHECK(count_events(&mock, EVENT_FILL) == 2);
    const Event *first = find_event(&mock, EVENT_FILL, 0);
    const Event *last = find_event(&mock, EVENT_FILL, 1);
    CHECK(first && first->data == 5);
    CHECK(last && last->data == 6 && last->buffers[0].external.handle == 1);
    gir_module_free(taken);

    GirModule *skipped = selected_fill(false, &root);
    CHECK(compile_and_execute(skipped, root, &mock) == GIR_SUCCESS);
    CHECK(count_events(&mock, EVENT_FILL) == 1);
    const Event *only = find_event(&mock, EVENT_FILL, 0);
    CHECK(only && only->data == 6 && only->buffers[0].external.handle == 1);
    gir_module_free(skipped);
}

static void
test_unbound_buffer_variable_aborts_the_frame(void) {
    GirModule *module = gir_module_new();
    const GirValueId buffer = gir_declare_buffer_var(module, "data", GIR_ACCESS_NONE);
    const GirValueId filled = gir_fill_buffer(module, buffer, 1, 0, GIR_WHOLE_SIZE);

    Mock mock;
    CHECK(compile_and_execute(module, filled, &mock) == GIR_ERROR_UNBOUND_VARIABLE);
    CHECK(mock.is_begun && mock.is_aborted && !mock.is_submitted);
    gir_module_free(module);
}

static void
test_out_of_range_copy_aborts_the_frame(void) {
    GirModule *module = gir_module_new();
    const GirValueId src = imported_buffer(module, 1, 64);
    const GirValueId dst = imported_buffer(module, 2, 64);
    const GirBufferCopy region = {.src_offset = 128, .size = 4};
    const GirValueId copied = gir_copy_buffer(module, src, dst, &region);

    Mock mock;
    CHECK(compile_and_execute(module, copied, &mock) == GIR_ERROR_INVALID_PROGRAM);
    CHECK(mock.is_aborted && !mock.is_submitted);
    CHECK(count_events(&mock, EVENT_COPY_BUFFER) == 0);
    gir_module_free(module);
}

int
main(void) {
    test_whole_buffer_copy_takes_the_smaller_size();
    test_transient_buffer_is_created_and_filled_whole();
    test_views_are_absolute_within_the_image();
    test_whole_upload_covers_the_view();
    test_buffer_barriers_fold_into_one_memory_barrier();
    test_selection_follows_the_condition();
    test_unbound_buffer_variable_aborts_the_frame();
    test_out_of_range_copy_aborts_the_frame();

    return gir_test_failed;
}
