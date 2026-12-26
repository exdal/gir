#include "drivers/webgpu/gir_webgpu.h"
#include "ir/gir_ir.h"

#include <string.h>

// changed words closer than this are uploaded with what lies between
#define GIR_WEBGPU_UPLOAD_GAP 256
// a buffer the host changed little of is compared this much at a time first
#define GIR_WEBGPU_COMPARE_SIZE 4096
#define GIR_WEBGPU_MIN_BUFFER   256

static GirWebgpuResource *
gir_webgpu_new_resource(GirWebgpuContext *context) {
    gir_mutex_lock(context->mutex);
    GirWebgpuResource *resource = context->free_resources;
    if (resource) {
        context->free_resources = resource->next_free;
    } else {
        resource = push_array_no_zero(context->memory_arena, GirWebgpuResource, 1);
    }

    gir_mutex_unlock(context->mutex);
    *resource = (GirWebgpuResource){0};

    return resource;
}

static GirWebgpuResource *
gir_webgpu_resource_of(u64 driver_data) {
    return (GirWebgpuResource *)(uintptr_t)driver_data;
}

// zeroed like the device's buffer, so the two start out the same
static GIR_BOOL
gir_webgpu_reserve_host(GirWebgpuResource *resource, GirWebgpuHost host) {
    if (host == GIR_WEBGPU_HOST_NONE) {
        return true;
    }

    const u64 size = host == GIR_WEBGPU_HOST_VISIBLE ? resource->size * 2 : resource->size;
    const u64 reserved = GIR_ALIGN_UP(size, gir_get_system_info()->allocation_granularity);
    u8 *memory = gir_reserve_memory(reserved);
    if (!memory) {
        return false;
    }

    if (!gir_commit_memory(memory, reserved)) {
        gir_release_memory(memory, reserved);

        return false;
    }

    resource->host = memory;
    resource->host_reserved = reserved;
    resource->synced = host == GIR_WEBGPU_HOST_VISIBLE ? memory + resource->size : GIR_NULLPTR;

    return true;
}

GirResult
gir_webgpu_create_buffer_resource(
    GirWebgpuContext *context, u64 size, WGPUBufferUsage usage, GirWebgpuHost host,
    const char *name, GirWebgpuResource **out
) {
    if (size > context->limits.maxBufferSize) {
        return GIR_ERROR_OUT_OF_MEMORY;
    }

    const WGPUBufferDescriptor info = {
        .label = gir_webgpu_string(name),
        .usage = usage,
        .size = GIR_ALIGN_UP(GIR_MAX(size, 1), GIR_WEBGPU_BUFFER_PADDING),
    };
    const WGPUBuffer buffer = wgpuDeviceCreateBuffer(context->device, &info);
    if (!buffer) {
        return GIR_ERROR_OUT_OF_MEMORY;
    }

    GirWebgpuResource *resource = gir_webgpu_new_resource(context);
    resource->buffer = buffer;
    resource->size = info.size;
    if (!gir_webgpu_reserve_host(resource, host)) {
        gir_webgpu_destroy_resource(context, resource);

        return GIR_ERROR_OUT_OF_MEMORY;
    }

    *out = resource;

    return GIR_SUCCESS;
}

// clears and blits are draws here, so what gir calls a transfer may need more
static WGPUTextureUsage
gir_webgpu_texture_usage(const GirWebgpuContext *context, const GirImageInfo *info) {
    WGPUTextureUsage usage = gir_webgpu_image_usage(info->usage);
    const GIR_BOOL is_multisampled = info->samples > GIR_SAMPLES_1;
    const GIR_BOOL is_renderable =
        info->image_type != GIR_IMAGE_TYPE_1D && gir_webgpu_is_renderable(context, info->format);
    if ((info->usage & GIR_IMAGE_USAGE_TRANSFER_SRC) != 0) {
        usage |= WGPUTextureUsage_TextureBinding;
    }

    if (is_multisampled || ((info->usage & GIR_IMAGE_USAGE_TRANSFER_DST) != 0 && is_renderable)) {
        usage |= WGPUTextureUsage_RenderAttachment;
    }

    return usage;
}

GirResult
gir_webgpu_create_image_resource(
    GirWebgpuContext *context, const GirImageInfo *info, GirWebgpuResource **out
) {
    const u32 samples = GIR_MAX((u32)info->samples, 1);
    if (!gir_webgpu_has_format(context, info->format) || (samples != 1 && samples != 4)) {
        return GIR_ERROR_UNSUPPORTED;
    }

    // a view may only differ from its texture in being sRGB
    const GirFormat pair = gir_webgpu_srgb_pair(info->format);
    GIR_BOOL has_pair = pair != info->format && (info->flags & GIR_IMAGE_MUTABLE_FORMAT) != 0;
    for (u32 i = 0; i < info->view_formats_len; i++) {
        const GirFormat format = info->view_formats[i];
        if (format != info->format && format != pair) {
            return GIR_ERROR_UNSUPPORTED;
        }

        has_pair |= format != info->format;
    }

    const GIR_BOOL is_3d = info->image_type == GIR_IMAGE_TYPE_3D;
    const WGPUTextureFormat view_format = gir_webgpu_format(pair);
    const WGPUTextureDescriptor descriptor = {
        .label = gir_webgpu_string(info->name),
        .usage = gir_webgpu_texture_usage(context, info),
        .dimension = gir_webgpu_image_dimension(info->image_type),
        .size =
            {
                .width = info->extent.width,
                .height = GIR_MAX(info->extent.height, 1),
                .depthOrArrayLayers = GIR_MAX(is_3d ? info->extent.depth : info->array_layers, 1),
            },
        .format = gir_webgpu_format(info->format),
        .mipLevelCount = GIR_MAX(info->mip_levels, 1),
        .sampleCount = samples,
        .viewFormatCount = has_pair ? 1 : 0,
        .viewFormats = &view_format,
    };
    const WGPUTexture texture = wgpuDeviceCreateTexture(context->device, &descriptor);
    if (!texture) {
        return GIR_ERROR_OUT_OF_MEMORY;
    }

    GirWebgpuResource *resource = gir_webgpu_new_resource(context);
    resource->texture = texture;
    *out = resource;

    return GIR_SUCCESS;
}

void
gir_webgpu_destroy_resource(GirWebgpuContext *context, GirWebgpuResource *resource) {
    if (resource->texture) {
        wgpuTextureDestroy(resource->texture);
        wgpuTextureRelease(resource->texture);
    }

    if (resource->buffer) {
        wgpuBufferDestroy(resource->buffer);
        wgpuBufferRelease(resource->buffer);
    }

    if (resource->host) {
        gir_release_memory(resource->host, resource->host_reserved);
    }

    gir_mutex_lock(context->mutex);
    while (resource->views) {
        GirWebgpuView *view = resource->views;
        resource->views = view->next;
        wgpuTextureViewRelease(view->view);
        view->next = context->free_views;
        context->free_views = view;
    }

    // another thread may take it as soon as the lock is gone
    resource->next_free = context->free_resources;
    context->free_resources = resource;
    gir_mutex_unlock(context->mutex);
}

static void
gir_webgpu_defer_destroy(GirWebgpuContext *context, GirWebgpuResource *resource) {
    gir_mutex_lock(context->mutex);
    GirWebgpuGarbage *garbage = context->free_garbage;
    if (garbage) {
        context->free_garbage = garbage->next;
    } else {
        garbage = push_array_no_zero(context->memory_arena, GirWebgpuGarbage, 1);
    }

    *garbage = (GirWebgpuGarbage){
        .resource = resource,
        .begun = context->frames_begun,
        .open = context->frames_open,
        .value = context->submitted,
        .next = context->garbage,
    };
    context->garbage = garbage;
    gir_mutex_unlock(context->mutex);
}

// a submitted or aborted frame, whose submit the frees made while it was open wait for
void
gir_webgpu_close_frame(GirDriverFrame *frame) {
    if (frame->serial == 0) {
        return;
    }

    GirWebgpuContext *context = frame->context;
    gir_mutex_lock(context->mutex);
    for (GirWebgpuGarbage *garbage = context->garbage; garbage; garbage = garbage->next) {
        if (frame->serial <= garbage->begun) {
            garbage->open--;
            garbage->value = GIR_MAX(garbage->value, context->submitted);
        }
    }

    context->frames_open--;
    gir_mutex_unlock(context->mutex);
    frame->serial = 0;
}

void
gir_webgpu_reap(GirWebgpuContext *context, GIR_BOOL is_idle) {
    // a resource stays until what was read back from it is merged
    const u64 finished = context->readbacks
                             ? GIR_MIN(context->finished, context->readbacks->value - 1)
                             : context->finished;
    GirWebgpuGarbage *done = GIR_NULLPTR;
    gir_mutex_lock(context->mutex);
    GirWebgpuGarbage **link = &context->garbage;
    while (*link) {
        GirWebgpuGarbage *garbage = *link;
        if (!is_idle && (garbage->open != 0 || garbage->value > finished)) {
            link = &garbage->next;
            continue;
        }

        *link = garbage->next;
        garbage->next = done;
        done = garbage;
    }

    gir_mutex_unlock(context->mutex);
    // destroyed outside the lock, which freeing the resource takes again
    while (done) {
        GirWebgpuGarbage *garbage = done;
        done = garbage->next;
        gir_webgpu_destroy_resource(context, garbage->resource);
        gir_mutex_lock(context->mutex);
        garbage->next = context->free_garbage;
        context->free_garbage = garbage;
        gir_mutex_unlock(context->mutex);
    }
}

static GIR_BOOL
gir_webgpu_is_host_visible(GirMemoryLocation location) {
    return location == GIR_MEMORY_LOCATION_CPU_TO_GPU || location == GIR_MEMORY_LOCATION_GPU_TO_CPU;
}

static GirBuffer
gir_webgpu_buffer_of(GirWebgpuResource *resource, u64 offset, u64 size) {
    return (GirBuffer){
        .external =
            {
                .handle = (u64)(uintptr_t)resource->buffer,
                .driver_data = (u64)(uintptr_t)resource,
            },
        .offset = offset,
        .size = size,
        .mapped = resource->host ? resource->host + offset : GIR_NULLPTR,
    };
}

static GirResult
gir_webgpu_create_persistent_buffer(void *user, const GirBufferInfo *info, GirBuffer *buffer) {
    GirWebgpuResource *resource;
    const GirResult result = gir_webgpu_create_buffer_resource(
        user,
        info->size,
        gir_webgpu_buffer_usage(info->usage),
        gir_webgpu_is_host_visible(info->location) ? GIR_WEBGPU_HOST_VISIBLE : GIR_WEBGPU_HOST_NONE,
        info->name,
        &resource
    );
    if (result != GIR_SUCCESS) {
        return result;
    }

    *buffer = gir_webgpu_buffer_of(resource, 0, info->size);

    return GIR_SUCCESS;
}

// a wrapped buffer has no resource and belongs to whoever made it
static void
gir_webgpu_destroy_persistent_buffer(void *user, const GirBuffer *buffer) {
    GirWebgpuResource *resource = gir_webgpu_resource_of(buffer->external.driver_data);
    if (resource) {
        gir_webgpu_defer_destroy(user, resource);
    }
}

static GirResult
gir_webgpu_create_persistent_image(void *user, const GirImageInfo *info, GirImage *image) {
    GirWebgpuResource *resource;
    const GirResult result = gir_webgpu_create_image_resource(user, info, &resource);
    if (result != GIR_SUCCESS) {
        return result;
    }

    *image = gir_webgpu_image(resource->texture, info);
    image->external.driver_data = (u64)(uintptr_t)resource;

    return GIR_SUCCESS;
}

static void
gir_webgpu_destroy_persistent_image(void *user, const GirImage *image) {
    GirWebgpuResource *resource = gir_webgpu_resource_of(image->external.driver_data);
    if (resource) {
        gir_webgpu_defer_destroy(user, resource);
    }
}

GirResult
gir_webgpu_upload(GirDriverFrame *frame, u64 size, u64 alignment, GirBuffer *buffer) {
    GirWebgpuContext *context = frame->context;
    // any of the ways a page may be bound takes the offset
    alignment = GIR_MAX(alignment, context->limits.minUniformBufferOffsetAlignment);
    alignment = GIR_MAX(alignment, context->limits.minStorageBufferOffsetAlignment);
    // a binding of push constants spans more than was pushed
    const u64 span = GIR_MAX(size, GIR_WEBGPU_PUSH_SIZE);
    for (u32 pass = 0; pass < 2; pass++) {
        for (u32 i = 0; i < frame->pages.len; i++) {
            GirWebgpuPage *page = &frame->pages.data[i];
            const u64 offset = GIR_ALIGN_UP(page->used, alignment);
            if (offset + span > page->resource->size) {
                continue;
            }

            page->used = offset + span;
            page->last_use = frame->index;
            *buffer = gir_webgpu_buffer_of(page->resource, offset, size);

            return GIR_SUCCESS;
        }

        // pages are only read in passes, so any mix of these usages is allowed at once
        GirWebgpuPage page = {0};
        const GirResult result = gir_webgpu_create_buffer_resource(
            context,
            GIR_ALIGN_UP(span, GIR_WEBGPU_PAGE_SIZE),
            WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst | WGPUBufferUsage_Uniform |
                WGPUBufferUsage_Storage | WGPUBufferUsage_Index | WGPUBufferUsage_Vertex |
                WGPUBufferUsage_Indirect,
            GIR_WEBGPU_HOST_WRITE_ONCE,
            "gir uploads",
            &page.resource
        );
        if (result != GIR_SUCCESS) {
            return result;
        }

        gir_array_push(frame->cache_arena, &frame->pages, page);
    }

    return GIR_ERROR_OUT_OF_MEMORY;
}

WGPUBindGroup
gir_webgpu_push_group(GirDriverFrame *frame, const GirBuffer *upload) {
    for (u32 i = 0; i < frame->pages.len; i++) {
        GirWebgpuPage *page = &frame->pages.data[i];
        if (page->resource != gir_webgpu_resource_of(upload->external.driver_data)) {
            continue;
        }

        if (!page->push_group) {
            const WGPUBindGroupEntry entry = {
                .buffer = page->resource->buffer,
                .size = GIR_WEBGPU_PUSH_SIZE,
            };
            const WGPUBindGroupDescriptor info = {
                .label = gir_webgpu_string("gir push constants"),
                .layout = frame->context->push_layout,
                .entryCount = 1,
                .entries = &entry,
            };
            page->push_group = wgpuDeviceCreateBindGroup(frame->context->device, &info);
        }

        return page->push_group;
    }

    return GIR_NULLPTR;
}

// sizes vary from frame to frame, so a buffer is made to fit a range of them
static u64
gir_webgpu_buffer_capacity(u64 size) {
    if (size > GIR_WEBGPU_PAGE_SIZE) {
        return GIR_ALIGN_UP(size, GIR_WEBGPU_PAGE_SIZE);
    }

    u64 capacity = GIR_WEBGPU_MIN_BUFFER;
    while (capacity < size) {
        capacity *= 2;
    }

    return capacity;
}

// WebGPU tracks how a pass uses a buffer as a whole, so buffers the device may write do not share
// one, where Vulkan's would
GirResult
gir_webgpu_frame_create_buffer(GirDriverFrame *frame, const GirBufferInfo *info, GirBuffer *buffer) {
    const GirBufferUsage read_only = GIR_BUFFER_USAGE_TRANSFER_SRC | GIR_BUFFER_USAGE_UNIFORM |
                                     GIR_BUFFER_USAGE_INDEX | GIR_BUFFER_USAGE_VERTEX |
                                     GIR_BUFFER_USAGE_INDIRECT;
    if (info->location == GIR_MEMORY_LOCATION_CPU_TO_GPU && info->usage != 0 &&
        (info->usage & ~read_only) == 0) {
        return gir_webgpu_upload(frame, info->size, info->alignment, buffer);
    }

    const u64 capacity =
        GIR_MIN(gir_webgpu_buffer_capacity(info->size), frame->context->limits.maxBufferSize);
    GirWebgpuCachedBuffer wanted = {
        .capacity = GIR_MAX(capacity, info->size),
        .usage = info->usage,
        .is_host_visible = gir_webgpu_is_host_visible(info->location),
        .last_use = frame->index,
        .is_used = true,
    };
    for (u32 i = 0; i < frame->buffers.len; i++) {
        GirWebgpuCachedBuffer *cached = &frame->buffers.data[i];
        if (!cached->is_used && cached->capacity == wanted.capacity &&
            cached->usage == wanted.usage && cached->is_host_visible == wanted.is_host_visible) {
            cached->is_used = true;
            cached->last_use = frame->index;
            *buffer = gir_webgpu_buffer_of(cached->resource, 0, info->size);

            return GIR_SUCCESS;
        }
    }

    const GirResult result = gir_webgpu_create_buffer_resource(
        frame->context,
        wanted.capacity,
        gir_webgpu_buffer_usage(info->usage),
        wanted.is_host_visible ? GIR_WEBGPU_HOST_VISIBLE : GIR_WEBGPU_HOST_NONE,
        "gir transient buffer",
        &wanted.resource
    );
    if (result != GIR_SUCCESS) {
        return result;
    }

    gir_array_push(frame->cache_arena, &frame->buffers, wanted);
    *buffer = gir_webgpu_buffer_of(wanted.resource, 0, info->size);

    return GIR_SUCCESS;
}

GirResult
gir_webgpu_scratch(GirDriverFrame *frame, u64 size, GirBuffer *buffer) {
    const GirBufferInfo info = {
        .size = size,
        .usage = GIR_BUFFER_USAGE_TRANSFER_SRC | GIR_BUFFER_USAGE_TRANSFER_DST,
        .location = GIR_MEMORY_LOCATION_GPU_ONLY,
    };

    return gir_webgpu_frame_create_buffer(frame, &info, buffer);
}

static GIR_BOOL
gir_webgpu_image_key(const GirImageInfo *info, GirWebgpuImageKey *key) {
    if (info->view_formats_len > GIR_WEBGPU_VIEW_FORMATS) {
        return false;
    }

    *key = (GirWebgpuImageKey){
        .extent = info->extent,
        .format = info->format,
        .usage = info->usage,
        .image_type = info->image_type,
        .flags = info->flags,
        .mip_levels = info->mip_levels,
        .array_layers = info->array_layers,
        .samples = info->samples,
        .view_formats_len = info->view_formats_len,
    };
    for (u32 i = 0; i < info->view_formats_len; i++) {
        key->view_formats[i] = info->view_formats[i];
    }

    return true;
}

static GIR_BOOL
gir_webgpu_image_key_equal(const GirWebgpuImageKey *a, const GirWebgpuImageKey *b) {
    if (a->extent.width != b->extent.width || a->extent.height != b->extent.height ||
        a->extent.depth != b->extent.depth || a->format != b->format || a->usage != b->usage ||
        a->image_type != b->image_type || a->flags != b->flags || a->mip_levels != b->mip_levels ||
        a->array_layers != b->array_layers || a->samples != b->samples ||
        a->view_formats_len != b->view_formats_len) {
        return false;
    }

    for (u32 i = 0; i < a->view_formats_len; i++) {
        if (a->view_formats[i] != b->view_formats[i]) {
            return false;
        }
    }

    return true;
}

static void
gir_webgpu_set_image(GirImage *image, const GirWebgpuResource *resource) {
    image->external.handle = (u64)(uintptr_t)resource->texture;
    image->external.driver_data = (u64)(uintptr_t)resource;
}

GirResult
gir_webgpu_frame_create_image(GirDriverFrame *frame, const GirImageInfo *info, GirImage *image) {
    GirWebgpuImageKey key;
    const GIR_BOOL is_cacheable = gir_webgpu_image_key(info, &key);
    for (u32 i = 0; is_cacheable && i < frame->images.len; i++) {
        GirWebgpuCachedImage *cached = &frame->images.data[i];
        if (!cached->is_used && gir_webgpu_image_key_equal(&cached->key, &key)) {
            cached->is_used = true;
            cached->last_use = frame->index;
            gir_webgpu_set_image(image, cached->resource);

            return GIR_SUCCESS;
        }
    }

    GirWebgpuResource *resource;
    const GirResult result = gir_webgpu_create_image_resource(frame->context, info, &resource);
    if (result != GIR_SUCCESS) {
        return result;
    }

    if (is_cacheable) {
        const GirWebgpuCachedImage cached = {
            .key = key,
            .resource = resource,
            .last_use = frame->index,
            .is_used = true,
        };
        gir_array_push(frame->cache_arena, &frame->images, cached);
    } else {
        gir_array_push(frame->arena, &frame->dropped_images, resource);
    }

    gir_webgpu_set_image(image, resource);

    return GIR_SUCCESS;
}

GirResult
gir_webgpu_create_query_pool(
    GirDriverFrame *frame, GirQueryType type, u32 count, GirQueryPool *pool
) {
    const WGPUDevice device = frame->context->device;
    if (count == 0) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    const GIR_BOOL is_timestamp = type == GIR_QUERY_TYPE_TIMESTAMP;
    if ((!is_timestamp && type != GIR_QUERY_TYPE_OCCLUSION) ||
        (is_timestamp && !wgpuDeviceHasFeature(device, WGPUFeatureName_TimestampQuery))) {
        return GIR_ERROR_UNSUPPORTED;
    }

    const WGPUQuerySetDescriptor info = {
        .type = is_timestamp ? WGPUQueryType_Timestamp : WGPUQueryType_Occlusion,
        .count = count,
    };
    const WGPUQuerySet set = wgpuDeviceCreateQuerySet(device, &info);
    if (!set) {
        return GIR_ERROR_DRIVER;
    }

    gir_array_push(frame->cache_arena, &frame->query_sets, set);
    *pool = (GirQueryPool){
        .external = {.handle = (u64)(uintptr_t)set},
        .type = type,
        .count = count,
    };

    return GIR_SUCCESS;
}

static void
gir_webgpu_release_page(GirWebgpuContext *context, GirWebgpuPage *page) {
    if (page->push_group) {
        wgpuBindGroupRelease(page->push_group);
    }

    gir_webgpu_destroy_resource(context, page->resource);
}

static void
gir_webgpu_trim_readbacks(GirDriverFrame *frame, GIR_BOOL is_everything) {
    GirWebgpuReadback **link = &frame->readbacks;
    while (*link) {
        GirWebgpuReadback *readback = *link;
        readback->is_used = false;
        if (!is_everything && frame->index - readback->last_use <= GIR_WEBGPU_IDLE_FRAMES) {
            link = &readback->next;
            continue;
        }

        wgpuBufferDestroy(readback->staging);
        wgpuBufferRelease(readback->staging);
        *link = readback->next;
    }
}

void
gir_webgpu_trim_frame(GirDriverFrame *frame, GIR_BOOL is_everything) {
    GirWebgpuContext *context = frame->context;
    u32 kept = 0;
    for (u32 i = 0; i < frame->pages.len; i++) {
        GirWebgpuPage *page = &frame->pages.data[i];
        page->used = 0;
        if (is_everything || frame->index - page->last_use > GIR_WEBGPU_IDLE_FRAMES) {
            gir_webgpu_release_page(context, page);
        } else {
            frame->pages.data[kept++] = *page;
        }
    }

    frame->pages.len = kept;
    kept = 0;
    for (u32 i = 0; i < frame->buffers.len; i++) {
        GirWebgpuCachedBuffer *cached = &frame->buffers.data[i];
        cached->is_used = false;
        if (is_everything || frame->index - cached->last_use > GIR_WEBGPU_IDLE_FRAMES) {
            gir_webgpu_destroy_resource(context, cached->resource);
        } else {
            frame->buffers.data[kept++] = *cached;
        }
    }

    frame->buffers.len = kept;
    kept = 0;
    for (u32 i = 0; i < frame->images.len; i++) {
        GirWebgpuCachedImage *cached = &frame->images.data[i];
        cached->is_used = false;
        if (is_everything || frame->index - cached->last_use > GIR_WEBGPU_IDLE_FRAMES) {
            gir_webgpu_destroy_resource(context, cached->resource);
        } else {
            frame->images.data[kept++] = *cached;
        }
    }

    frame->images.len = kept;
    for (u32 i = 0; i < frame->dropped_images.len; i++) {
        gir_webgpu_destroy_resource(context, frame->dropped_images.data[i]);
    }

    frame->dropped_images.len = 0;
    for (u32 i = 0; i < frame->query_sets.len; i++) {
        wgpuQuerySetRelease(frame->query_sets.data[i]);
    }

    frame->query_sets.len = 0;
    gir_webgpu_trim_readbacks(frame, is_everything);
}

// null for a buffer the host does not see, or one that is uploaded whole
static GirWebgpuUse *
gir_webgpu_use(GirDriverFrame *frame, const GirBuffer *buffer) {
    GirWebgpuResource *resource = gir_webgpu_resource_of(buffer->external.driver_data);
    if (!resource || !resource->synced) {
        return GIR_NULLPTR;
    }

    const u64 key = (u64)(uintptr_t)resource;
    const u64 *index = gir_map_get(&frame->uses_map, key);
    if (index) {
        return &frame->uses.data[*index];
    }

    const GirWebgpuUse use = {.resource = resource};
    gir_map_set(frame->arena, &frame->uses_map, key, frame->uses.len);
    gir_array_push(frame->arena, &frame->uses, use);

    return &frame->uses.data[frame->uses.len - 1];
}

void
gir_webgpu_read_buffer(GirDriverFrame *frame, const GirBuffer *buffer) {
    gir_webgpu_use(frame, buffer);
}

void
gir_webgpu_write_buffer(GirDriverFrame *frame, const GirBuffer *buffer, u64 offset, u64 size) {
    const GirWebgpuResource *resource = gir_webgpu_resource_of(buffer->external.driver_data);
    // a page is shared with what else the frame uploads, and its usage said it is only read
    if (resource && resource->host && !resource->synced) {
        gir_webgpu_fail(frame, GIR_ERROR_INVALID_PROGRAM);

        return;
    }

    GirWebgpuUse *use = gir_webgpu_use(frame, buffer);
    if (!use || size == 0) {
        return;
    }

    const u64 word = sizeof(u32);
    const u64 start = (buffer->offset + offset) / word * word;
    const u64 end = GIR_ALIGN_UP(buffer->offset + offset + size, word);
    const GIR_BOOL is_first = use->written_end == 0;
    use->written_start = is_first ? start : GIR_MIN(use->written_start, start);
    use->written_end = GIR_MIN(GIR_MAX(use->written_end, end), use->resource->size);
}

const u8 *
gir_webgpu_host_bytes(GirDriverFrame *frame, const GirBuffer *buffer) {
    const GirWebgpuResource *resource = gir_webgpu_resource_of(buffer->external.driver_data);
    if (!resource || !resource->host || resource->readbacks != 0) {
        return GIR_NULLPTR;
    }

    const GirWebgpuUse *use = gir_webgpu_use(frame, buffer);
    if (use && use->written_end != 0) {
        return GIR_NULLPTR;
    }

    return resource->host + buffer->offset;
}

static void
gir_webgpu_upload_range(GirWebgpuContext *context, GirWebgpuResource *resource, u64 at, u64 end) {
    wgpuQueueWriteBuffer(
        context->queue,
        resource->buffer,
        at,
        resource->host + at,
        (size_t)(end - at)
    );
    memcpy(resource->synced + at, resource->host + at, end - at);
}

static void
gir_webgpu_upload_changes(GirWebgpuContext *context, GirWebgpuResource *resource) {
    // a word that is the same may be one the device wrote and the host has yet to see, so while a
    // readback is pending only the changed ones are uploaded
    const u64 word = sizeof(u32);
    const u64 gap = resource->readbacks != 0 ? 0 : GIR_WEBGPU_UPLOAD_GAP;
    const u8 *host = resource->host;
    const u8 *synced = resource->synced;
    GIR_BOOL is_open = false;
    u64 start = 0;
    u64 end = 0;
    for (u64 at = 0; at < resource->size;) {
        const u64 block = GIR_MIN(GIR_WEBGPU_COMPARE_SIZE, resource->size - at);
        const GIR_BOOL is_aligned = at % GIR_WEBGPU_COMPARE_SIZE == 0;
        if (is_aligned && memcmp(host + at, synced + at, block) == 0) {
            at += block;
            continue;
        }

        if (memcmp(host + at, synced + at, word) != 0) {
            if (is_open && at - end > gap) {
                gir_webgpu_upload_range(context, resource, start, end);
                is_open = false;
            }

            start = is_open ? start : at;
            end = at + word;
            is_open = true;
        }

        at += word;
    }

    if (is_open) {
        gir_webgpu_upload_range(context, resource, start, end);
    }
}

static void
gir_webgpu_repack(const GirWebgpuRepack *repack) {
    u8 *dst = repack->dst;
    for (u32 image = 0; image < repack->images; image++) {
        const u8 *src = repack->src + image * repack->src_image_pitch;
        for (u32 row = 0; row < repack->rows; row++) {
            memcpy(dst, src, repack->row_size);
            src += repack->src_pitch;
            dst += repack->dst_pitch;
        }
    }
}

void
gir_webgpu_flush_uploads(GirDriverFrame *frame) {
    GirWebgpuContext *context = frame->context;
    for (u32 i = 0; i < frame->repacks.len; i++) {
        gir_webgpu_repack(&frame->repacks.data[i]);
    }

    for (u32 i = 0; i < frame->pages.len; i++) {
        const GirWebgpuPage *page = &frame->pages.data[i];
        if (page->used != 0) {
            wgpuQueueWriteBuffer(
                context->queue,
                page->resource->buffer,
                0,
                page->resource->host,
                (size_t)GIR_ALIGN_UP(page->used, sizeof(u32))
            );
        }
    }

    for (u32 i = 0; i < frame->uses.len; i++) {
        gir_webgpu_upload_changes(context, frame->uses.data[i].resource);
    }
}

static GirWebgpuReadback *
gir_webgpu_take_readback(GirDriverFrame *frame, u64 size) {
    const u64 capacity = gir_webgpu_buffer_capacity(size);
    for (GirWebgpuReadback *readback = frame->readbacks; readback; readback = readback->next) {
        if (!readback->is_used && readback->capacity == capacity) {
            return readback;
        }
    }

    const WGPUBufferDescriptor info = {
        .label = gir_webgpu_string("gir readback"),
        .usage = WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst,
        .size = capacity,
    };
    const WGPUBuffer staging = wgpuDeviceCreateBuffer(frame->context->device, &info);
    if (!staging) {
        return GIR_NULLPTR;
    }

    GirWebgpuReadback *readback = push_array(frame->cache_arena, GirWebgpuReadback, 1);
    readback->staging = staging;
    readback->capacity = capacity;
    readback->next = frame->readbacks;
    frame->readbacks = readback;

    return readback;
}

GirResult
gir_webgpu_record_readbacks(GirDriverFrame *frame, WGPUCommandEncoder encoder) {
    for (u32 i = 0; i < frame->uses.len; i++) {
        const GirWebgpuUse *use = &frame->uses.data[i];
        const u64 size = use->written_end - use->written_start;
        if (size == 0) {
            continue;
        }

        GirWebgpuReadback *readback = gir_webgpu_take_readback(frame, size);
        if (!readback) {
            return GIR_ERROR_OUT_OF_MEMORY;
        }

        readback->is_used = true;
        readback->last_use = frame->index;
        readback->resource = use->resource;
        readback->offset = use->written_start;
        readback->size = size;
        readback->before = push_array_no_zero(frame->arena, u8, size);
        memcpy(readback->before, use->resource->synced + use->written_start, size);
        wgpuCommandEncoderCopyBufferToBuffer(
            encoder,
            use->resource->buffer,
            use->written_start,
            readback->staging,
            0,
            size
        );
    }

    return GIR_SUCCESS;
}

// merged at the next poll, as a callback may come from inside another call to WebGPU
static void
gir_webgpu_on_mapped(WGPUMapAsyncStatus status, WGPUStringView message, void *user, void *context) {
    (void)message;
    GirWebgpuReadback *readback = user;
    readback->is_mapped = status == WGPUMapAsyncStatus_Success;
    readback->is_done = true;
    ((GirWebgpuContext *)context)->callbacks--;
}

void
gir_webgpu_map_readbacks(GirDriverFrame *frame, u64 value) {
    GirWebgpuContext *context = frame->context;
    for (GirWebgpuReadback *readback = frame->readbacks; readback; readback = readback->next) {
        if (!readback->is_used) {
            continue;
        }

        readback->value = value;
        readback->is_done = false;
        readback->is_mapped = false;
        readback->next_pending = GIR_NULLPTR;
        readback->resource->readbacks++;
        if (context->last_readback) {
            context->last_readback->next_pending = readback;
        } else {
            context->readbacks = readback;
        }

        context->last_readback = readback;
        context->callbacks++;
        const WGPUBufferMapCallbackInfo callback = {
            .mode = WGPUCallbackMode_AllowProcessEvents,
            .callback = gir_webgpu_on_mapped,
            .userdata1 = readback,
            .userdata2 = context,
        };
        wgpuBufferMapAsync(readback->staging, WGPUMapMode_Read, 0, (size_t)readback->size, callback);
    }
}

static u32
gir_webgpu_remaining(u32 count, u32 total, u32 base) {
    if (count != GIR_REMAINING) {
        return count;
    }

    return total > base ? total - base : 0;
}

u32
gir_webgpu_view_levels(const GirImageView *view) {
    return gir_webgpu_remaining(
        view->range.level_count,
        view->image.base_level + view->image.level_count,
        view->range.base_level
    );
}

u32
gir_webgpu_view_layers(const GirImageView *view) {
    return gir_webgpu_remaining(
        view->range.layer_count,
        view->image.base_layer + view->image.layer_count,
        view->range.base_layer
    );
}

GirFormat
gir_webgpu_view_format(const GirImageView *view) {
    return view->format != GIR_FORMAT_UNDEFINED ? view->format : view->image.format;
}

GirExtent3D
gir_webgpu_mip_extent(const GirImage *image, u32 level) {
    return (GirExtent3D){
        .width = GIR_MAX(image->extent.width >> level, 1),
        .height = GIR_MAX(image->extent.height >> level, 1),
        .depth = GIR_MAX(image->extent.depth >> level, 1),
    };
}

WGPUTextureFormat
gir_webgpu_key_format(const GirImageView *view) {
    const GirFormat format = gir_webgpu_view_format(view);

    return format == view->image.format ? WGPUTextureFormat_Undefined : gir_webgpu_format(format);
}

static GIR_BOOL
gir_webgpu_is_same_view(const GirWebgpuViewKey *a, const GirWebgpuViewKey *b) {
    return a->texture == b->texture && a->format == b->format && a->dimension == b->dimension &&
           a->aspect == b->aspect && a->usage == b->usage && a->base_level == b->base_level &&
           a->level_count == b->level_count && a->base_layer == b->base_layer &&
           a->layer_count == b->layer_count;
}

// kept views are shared by every ring, so the lookup and the create happen under the lock
// a wrapped texture's views last as long as the frame
WGPUTextureView
gir_webgpu_view(GirDriverFrame *frame, const GirImage *image, const GirWebgpuViewKey *key) {
    GirWebgpuContext *context = frame->context;
    GirWebgpuResource *resource = gir_webgpu_resource_of(image->external.driver_data);
    gir_mutex_lock(context->mutex);
    GirWebgpuView **views = resource ? &resource->views : &frame->views;
    for (const GirWebgpuView *view = *views; view; view = view->next) {
        if (gir_webgpu_is_same_view(&view->key, key)) {
            const WGPUTextureView found = view->view;
            gir_mutex_unlock(context->mutex);

            return found;
        }
    }

    const WGPUTextureViewDescriptor info = {
        .format = key->format,
        .dimension = key->dimension,
        .baseMipLevel = key->base_level,
        .mipLevelCount = key->level_count,
        .baseArrayLayer = key->base_layer,
        .arrayLayerCount = key->layer_count,
        .aspect = key->aspect,
        .usage = key->usage,
    };
    const WGPUTextureView made = wgpuTextureCreateView(key->texture, &info);
    if (made) {
        GirWebgpuView *view = context->free_views;
        if (view) {
            context->free_views = view->next;
        } else {
            view = push_array_no_zero(context->memory_arena, GirWebgpuView, 1);
        }

        *view = (GirWebgpuView){.key = *key, .view = made, .next = *views};
        *views = view;
    }

    gir_mutex_unlock(context->mutex);
    if (!made) {
        gir_webgpu_fail(frame, GIR_ERROR_DRIVER);
    }

    return made;
}

void
gir_webgpu_memory_ops(GirDriver *driver) {
    driver->create_persistent_buffer = gir_webgpu_create_persistent_buffer;
    driver->destroy_persistent_buffer = gir_webgpu_destroy_persistent_buffer;
    driver->create_persistent_image = gir_webgpu_create_persistent_image;
    driver->destroy_persistent_image = gir_webgpu_destroy_persistent_image;
    driver->create_buffer = gir_webgpu_frame_create_buffer;
    driver->create_image = gir_webgpu_frame_create_image;
    driver->create_query_pool = gir_webgpu_create_query_pool;
}

GirBuffer
gir_webgpu_buffer(WGPUBuffer buffer, u64 offset, u64 size) {
    return (GirBuffer){
        .external = {.handle = (u64)(uintptr_t)buffer},
        .offset = offset,
        .size = size,
    };
}

GirImage
gir_webgpu_image(WGPUTexture texture, const GirImageInfo *info) {
    return (GirImage){
        .external = {.handle = (u64)(uintptr_t)texture},
        .extent = info->extent,
        .format = info->format,
        .samples = info->samples,
        .image_type = info->image_type,
        .view_type = info->view_type,
        .usage = info->usage,
        .level_count = GIR_MAX(info->mip_levels, 1),
        .layer_count = GIR_MAX(info->array_layers, 1),
        .is_concurrent = info->is_concurrent,
    };
}

WGPUBuffer
gir_webgpu_buffer_handle(const GirBuffer *buffer) {
    return (WGPUBuffer)(uintptr_t)buffer->external.handle;
}

WGPUTexture
gir_webgpu_image_handle(const GirImage *image) {
    return (WGPUTexture)(uintptr_t)image->external.handle;
}
