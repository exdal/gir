#include "drivers/webgpu/gir_webgpu.h"

#include <string.h>

void
gir_webgpu_fail(GirDriverFrame *frame, GirResult result) {
    if (frame->result == GIR_SUCCESS) {
        frame->result = result;
    }
}

GirWebgpuList *
gir_webgpu_list(GirDriverFrame *frame, GirCommandList list) {
    return &frame->lists.data[list];
}

void
gir_webgpu_end_compute(GirWebgpuList *list) {
    if (list->compute) {
        wgpuComputePassEncoderEnd(list->compute);
        wgpuComputePassEncoderRelease(list->compute);
        list->compute = GIR_NULLPTR;
    }
}

WGPUCommandEncoder
gir_webgpu_encoder(GirDriverFrame *frame, GirCommandList list) {
    GirWebgpuList *recorded = gir_webgpu_list(frame, list);
    if (recorded->render) {
        gir_webgpu_fail(frame, GIR_ERROR_INVALID_PROGRAM);

        return GIR_NULLPTR;
    }

    gir_webgpu_end_compute(recorded);

    return recorded->encoder;
}

// what the frame's commands held, which WebGPU keeps itself once they are submitted
static void
gir_webgpu_release_recorded(GirDriverFrame *frame) {
    GirWebgpuContext *context = frame->context;
    for (u32 i = 0; i < frame->lists.len; i++) {
        GirWebgpuList *list = &frame->lists.data[i];
        gir_webgpu_end_compute(list);
        if (list->render) {
            wgpuRenderPassEncoderEnd(list->render);
            wgpuRenderPassEncoderRelease(list->render);
        }

        if (list->encoder) {
            wgpuCommandEncoderRelease(list->encoder);
        }

        if (list->buffer) {
            wgpuCommandBufferRelease(list->buffer);
        }
    }

    frame->lists.len = 0;
    for (u32 i = 0; i < frame->groups.len; i++) {
        wgpuBindGroupRelease(frame->groups.data[i]);
    }

    frame->groups.len = 0;
    gir_mutex_lock(context->mutex);
    while (frame->views) {
        GirWebgpuView *view = frame->views;
        frame->views = view->next;
        wgpuTextureViewRelease(view->view);
        view->next = context->free_views;
        context->free_views = view;
    }

    gir_mutex_unlock(context->mutex);
    gir_webgpu_release_acquires(frame);
}

static void
gir_webgpu_frame_init(GirDriverRing *ring, GirDriverFrame *frame) {
    *frame = (GirDriverFrame){
        .context = ring->context,
        .ring = ring,
        .arena = ARENA_ALLOC(),
        .cache_arena = ARENA_ALLOC(),
    };
}

static void
gir_webgpu_frame_destroy(GirDriverFrame *frame) {
    gir_webgpu_release_recorded(frame);
    gir_webgpu_close_frame(frame);
    gir_webgpu_trim_frame(frame, true);
    arena_release(frame->arena);
    arena_release(frame->cache_arena);
}

GirDriverRing *
gir_webgpu_ring_new(GirWebgpuContext *context) {
    Arena *arena = ARENA_ALLOC();
    GirDriverRing *ring = push_array(arena, GirDriverRing, 1);
    ring->context = context;
    ring->arena = arena;
    ring->frames_len = context->frames_in_flight;
    ring->frames = push_array(arena, GirDriverFrame, ring->frames_len);
    for (u32 i = 0; i < ring->frames_len; i++) {
        gir_webgpu_frame_init(ring, &ring->frames[i]);
    }

    ring->next = context->rings;
    context->rings = ring;

    return ring;
}

void
gir_webgpu_ring_free(GirDriverRing *ring) {
    for (u32 i = 0; i < ring->frames_len; i++) {
        gir_webgpu_frame_destroy(&ring->frames[i]);
    }

    GirDriverRing **link = &ring->context->rings;
    while (*link != ring) {
        link = &(*link)->next;
    }

    *link = ring->next;
    arena_release(ring->arena);
}

static GirResult
gir_webgpu_create_ring(void *user, GirDriverRing **ring) {
    *ring = gir_webgpu_ring_new(user);

    return GIR_SUCCESS;
}

static void
gir_webgpu_destroy_ring(void *user, GirDriverRing *ring) {
    GirWebgpuContext *context = user;
    // the driver's own lives as long as the context
    if (!ring || ring == context->ring) {
        return;
    }

    // a readback still to come writes to the ring's frames, so one that cannot be waited for is
    // left for the context to free
    for (u32 i = 0; i < ring->frames_len; i++) {
        const GirResult result =
            gir_webgpu_wait_value(context, ring->frames[i].value, GIR_WAIT_FOREVER);
        if (result != GIR_SUCCESS) {
            return;
        }
    }

    gir_webgpu_ring_free(ring);
}

// every domain runs on WebGPU's one queue, whose points count the submits
static GirResult
gir_webgpu_check_point(const GirWebgpuContext *context, GirSyncPoint point) {
    const GIR_BOOL is_given =
        point.value == 0 || (point.queue == 0 && point.value <= context->submitted);

    return is_given ? GIR_SUCCESS : GIR_ERROR_DRIVER;
}

static GirResult
gir_webgpu_wait(void *user, GirSyncPoint sync_point, u64 timeout_ns) {
    GirWebgpuContext *context = user;
    const GirResult result = gir_webgpu_check_point(context, sync_point);
    if (result != GIR_SUCCESS || sync_point.value == 0) {
        return result;
    }

    return gir_webgpu_wait_value(context, sync_point.value, timeout_ns);
}

static GirSyncPoint
gir_webgpu_last_sync_point(void *user, GirDomainFlag domain) {
    (void)domain;
    const GirWebgpuContext *context = user;

    return (GirSyncPoint){.value = context->submitted};
}

static GirResult
gir_webgpu_begin_frame(void *user, GirDriverRing *ring, GirDriverFrame **out) {
    GirWebgpuContext *context = user;
    if (!ring) {
        ring = context->ring;
    }

    gir_webgpu_poll(context);
    GirDriverFrame *frame = &ring->frames[ring->counter % ring->frames_len];
    const GirResult waited = gir_webgpu_wait_value(context, frame->value, GIR_WAIT_FOREVER);
    if (waited != GIR_SUCCESS) {
        return waited;
    }

    // a slot begun again without a submit was aborted
    gir_webgpu_release_recorded(frame);
    gir_webgpu_close_frame(frame);
    frame->index = ring->counter++;
    gir_webgpu_trim_frame(frame, false);
    arena_clear(frame->arena);
    memset(&frame->acquires, 0, sizeof(frame->acquires));
    memset(&frame->lists, 0, sizeof(frame->lists));
    memset(&frame->dropped_images, 0, sizeof(frame->dropped_images));
    memset(&frame->uses_map, 0, sizeof(frame->uses_map));
    memset(&frame->uses, 0, sizeof(frame->uses));
    memset(&frame->repacks, 0, sizeof(frame->repacks));
    memset(&frame->groups, 0, sizeof(frame->groups));
    frame->is_suboptimal = false;
    frame->present_result = GIR_SUCCESS;
    frame->result = GIR_SUCCESS;
    gir_mutex_lock(context->mutex);
    frame->serial = ++context->frames_begun;
    context->frames_open++;
    gir_mutex_unlock(context->mutex);
    gir_webgpu_reap(context, false);
    *out = frame;

    return GIR_SUCCESS;
}

static GirResult
gir_webgpu_begin_commands(GirDriverFrame *frame, GirDomainFlag domain, GirCommandList *list) {
    (void)domain;
    const WGPUCommandEncoderDescriptor info = {.label = gir_webgpu_string("gir")};
    const GirWebgpuList recorded = {
        .encoder = wgpuDeviceCreateCommandEncoder(frame->context->device, &info),
        .dirty = GIR_WEBGPU_DIRTY_ALL,
        .pipeline = GIR_INVALID_PIPELINE,
        .groups_pipeline = GIR_INVALID_PIPELINE,
    };
    if (!recorded.encoder) {
        return GIR_ERROR_DRIVER;
    }

    *list = frame->lists.len;
    gir_array_push(frame->arena, &frame->lists, recorded);

    return GIR_SUCCESS;
}

static GirResult
gir_webgpu_check_submits(
    GirDriverFrame *frame, const GirSubmit *submits, u32 submits_len, const GirSyncPoint *waits,
    u32 waits_len
) {
    for (u32 s = 0; s < submits_len; s++) {
        const GirSubmit *submit = &submits[s];
        for (u32 i = 0; i < submit->waits_len; i++) {
            if (submit->waits[i].submit >= s) {
                return GIR_ERROR_INVALID_PROGRAM;
            }
        }

        for (u32 i = 0; i < submit->acquire_waits_len; i++) {
            if (submit->acquire_waits[i].acquire >= frame->acquires.len) {
                return GIR_ERROR_INVALID_PROGRAM;
            }
        }

        for (u32 i = 0; i < submit->presents_len; i++) {
            if (!gir_webgpu_find_acquire(frame, &submit->presents[i])) {
                return GIR_ERROR_INVALID_PROGRAM;
            }
        }
    }

    for (u32 i = 0; i < waits_len; i++) {
        const GirResult result = gir_webgpu_check_point(frame->context, waits[i]);
        if (result != GIR_SUCCESS) {
            return result;
        }
    }

    return GIR_SUCCESS;
}

static WGPUCommandBuffer
gir_webgpu_finish(WGPUCommandEncoder encoder) {
    const WGPUCommandBufferDescriptor info = {.label = gir_webgpu_string("gir")};

    return wgpuCommandEncoderFinish(encoder, &info);
}

static GirResult
gir_webgpu_end_list(GirDriverFrame *frame, GirCommandList list) {
    GirWebgpuList *recorded = gir_webgpu_list(frame, list);
    if (recorded->buffer) {
        return GIR_SUCCESS;
    }

    const WGPUCommandEncoder encoder = gir_webgpu_encoder(frame, list);
    if (!encoder) {
        return frame->result;
    }

    recorded->buffer = gir_webgpu_finish(encoder);

    return recorded->buffer ? GIR_SUCCESS : GIR_ERROR_DRIVER;
}

// every submit's lists go out at once, as each only waits for the ones before it
static GirResult
gir_webgpu_submit_lists(GirDriverFrame *frame, const GirSubmit *submits, u32 submits_len) {
    GirWebgpuContext *context = frame->context;
    u32 len = 0;
    for (u32 s = 0; s < submits_len; s++) {
        len += submits[s].command_lists_len;
    }

    WGPUCommandBuffer *buffers = push_array(frame->arena, WGPUCommandBuffer, len + 1);
    u32 buffers_len = 0;
    for (u32 s = 0; s < submits_len; s++) {
        for (u32 i = 0; i < submits[s].command_lists_len; i++) {
            const GirCommandList list = submits[s].command_lists[i];
            const GirResult result = gir_webgpu_end_list(frame, list);
            if (result != GIR_SUCCESS) {
                return result;
            }

            buffers[buffers_len++] = gir_webgpu_list(frame, list)->buffer;
        }
    }

    // the readbacks start from what the device's buffers hold after the uploads
    GirCommandList readbacks;
    GirResult result = gir_webgpu_begin_commands(frame, GIR_DOMAIN_TRANSFER, &readbacks);
    if (result != GIR_SUCCESS) {
        return result;
    }

    gir_webgpu_flush_uploads(frame);
    result = gir_webgpu_record_readbacks(frame, gir_webgpu_list(frame, readbacks)->encoder);
    if (result == GIR_SUCCESS) {
        result = gir_webgpu_end_list(frame, readbacks);
    }

    if (result != GIR_SUCCESS) {
        return result;
    }

    buffers[buffers_len++] = gir_webgpu_list(frame, readbacks)->buffer;
    wgpuQueueSubmit(context->queue, buffers_len, buffers);
    gir_mutex_lock(context->mutex);
    frame->value = ++context->submitted;
    gir_mutex_unlock(context->mutex);
    context->callbacks++;
    const WGPUQueueWorkDoneCallbackInfo callback = {
        .mode = WGPUCallbackMode_AllowProcessEvents,
        .callback = gir_webgpu_on_work_done,
        .userdata1 = context,
        .userdata2 = (void *)(uintptr_t)frame->value,
    };
    wgpuQueueOnSubmittedWorkDone(context->queue, callback);
    gir_webgpu_map_readbacks(frame, frame->value);

    return GIR_SUCCESS;
}

static GirResult
gir_webgpu_submit_work(
    GirDriverFrame *frame, const GirSubmit *submits, u32 submits_len, const GirSyncPoint *waits,
    u32 waits_len, GirSyncPoint *sync_point
) {
    *sync_point = (GirSyncPoint){0};
    GirResult result = frame->result;
    if (result == GIR_SUCCESS) {
        result = gir_webgpu_check_submits(frame, submits, submits_len, waits, waits_len);
    }

    if (result == GIR_SUCCESS && submits_len != 0) {
        result = gir_webgpu_submit_lists(frame, submits, submits_len);
    }

    if (result != GIR_SUCCESS) {
        return result;
    }

    // the work went out, so a failed present still leaves a point to wait on
    if (submits_len != 0) {
        *sync_point = (GirSyncPoint){.value = frame->value};
    }

    for (u32 s = 0; s < submits_len; s++) {
        for (u32 i = 0; i < submits[s].presents_len; i++) {
            gir_webgpu_present(frame, &submits[s].presents[i]);
        }
    }

    if (frame->present_result != GIR_SUCCESS) {
        return frame->present_result;
    }

    return frame->is_suboptimal ? GIR_SUBOPTIMAL : GIR_SUCCESS;
}

static GirResult
gir_webgpu_submit_frame(
    GirDriverFrame *frame, const GirSubmit *submits, u32 submits_len, const GirSyncPoint *waits,
    u32 waits_len, GirSyncPoint *sync_point
) {
    const GirResult result =
        gir_webgpu_submit_work(frame, submits, submits_len, waits, waits_len, sync_point);
    gir_webgpu_release_recorded(frame);
    gir_webgpu_close_frame(frame);
    gir_webgpu_poll(frame->context);
    gir_webgpu_reap(frame->context, false);

    return result;
}

static void
gir_webgpu_abort_frame(GirDriverFrame *frame) {
    gir_webgpu_release_recorded(frame);
    gir_webgpu_close_frame(frame);
}

// WebGPU finds the barriers itself
static void
gir_webgpu_cmd_barriers(
    GirDriverFrame *frame, GirCommandList list, const GirDriverBarrier *barriers, u32 barriers_len
) {
    (void)frame;
    (void)list;
    (void)barriers;
    (void)barriers_len;
}

static u64
gir_webgpu_buffer_address(GirDriverFrame *frame, const GirBuffer *buffer) {
    (void)buffer;
    gir_webgpu_fail(frame, GIR_ERROR_UNSUPPORTED);

    return 0;
}

static void
gir_webgpu_cmd_begin_label(GirDriverFrame *frame, GirCommandList list, const char *name) {
    const WGPUCommandEncoder encoder = gir_webgpu_encoder(frame, list);
    if (encoder) {
        wgpuCommandEncoderPushDebugGroup(encoder, gir_webgpu_string(name));
    }
}

static void
gir_webgpu_cmd_end_label(GirDriverFrame *frame, GirCommandList list) {
    const WGPUCommandEncoder encoder = gir_webgpu_encoder(frame, list);
    if (encoder) {
        wgpuCommandEncoderPopDebugGroup(encoder);
    }
}

static void
gir_webgpu_unsupported_groups(GirDriverFrame *frame, GirCommandList list, u32 x, u32 y, u32 z) {
    (void)list;
    (void)x;
    (void)y;
    (void)z;
    gir_webgpu_fail(frame, GIR_ERROR_UNSUPPORTED);
}

static void
gir_webgpu_unsupported_mesh_indirect(
    GirDriverFrame *frame, GirCommandList list, const GirIndirectDraw *draw
) {
    (void)list;
    (void)draw;
    gir_webgpu_fail(frame, GIR_ERROR_UNSUPPORTED);
}

static GirResult
gir_webgpu_unsupported_build(
    GirDriverFrame *frame, GirCommandList list, const void *builds, u32 build_index,
    const GirAccelerationStructurePatch *patches, u32 patches_len
) {
    (void)frame;
    (void)list;
    (void)builds;
    (void)build_index;
    (void)patches;
    (void)patches_len;

    return GIR_ERROR_UNSUPPORTED;
}

static void
gir_webgpu_unsupported_properties(
    GirDriverFrame *frame, GirCommandList list, const GirExternalAccelerationStructure *structure,
    const GirQueryPool *pool, u32 query
) {
    (void)list;
    (void)structure;
    (void)pool;
    (void)query;
    gir_webgpu_fail(frame, GIR_ERROR_UNSUPPORTED);
}

static void
gir_webgpu_unsupported_copy(
    GirDriverFrame *frame, GirCommandList list, const GirExternalAccelerationStructure *src,
    const GirExternalAccelerationStructure *dst, GirAccelerationStructureCopyMode mode
) {
    (void)list;
    (void)src;
    (void)dst;
    (void)mode;
    gir_webgpu_fail(frame, GIR_ERROR_UNSUPPORTED);
}

void
gir_webgpu_driver_ops(GirDriver *driver) {
    driver->create_ring = gir_webgpu_create_ring;
    driver->destroy_ring = gir_webgpu_destroy_ring;
    driver->begin_frame = gir_webgpu_begin_frame;
    driver->submit_frame = gir_webgpu_submit_frame;
    driver->abort_frame = gir_webgpu_abort_frame;
    driver->wait = gir_webgpu_wait;
    driver->last_sync_point = gir_webgpu_last_sync_point;
    driver->acquire_next_image = gir_webgpu_acquire_next_image;
    driver->swapchain_image = gir_webgpu_swapchain_image;
    driver->begin_commands = gir_webgpu_begin_commands;
    driver->cmd_barriers = gir_webgpu_cmd_barriers;
    driver->buffer_address = gir_webgpu_buffer_address;
    driver->cmd_begin_label = gir_webgpu_cmd_begin_label;
    driver->cmd_end_label = gir_webgpu_cmd_end_label;
    driver->cmd_draw_mesh_tasks = gir_webgpu_unsupported_groups;
    driver->cmd_draw_mesh_tasks_indirect = gir_webgpu_unsupported_mesh_indirect;
    driver->cmd_trace_rays = gir_webgpu_unsupported_groups;
    driver->cmd_build_acceleration_structure = gir_webgpu_unsupported_build;
    driver->cmd_write_acceleration_structure_properties = gir_webgpu_unsupported_properties;
    driver->cmd_copy_acceleration_structure = gir_webgpu_unsupported_copy;
}
