#include "drivers/vulkan/gir_vulkan.h"

#include <stdint.h>
#include <string.h>

#define GIR_VULKAN_UPDATE_CHUNK 65536

static void gir_vulkan_drop_framebuffers_of(GirVulkanContext *context, VkImageView view);

static VkBuffer
gir_vulkan_vk_buffer(const GirBuffer *buffer) {
    return (VkBuffer)(uintptr_t)buffer->external.handle;
}

static VkImage
gir_vulkan_vk_image(const GirImageView *view) {
    return (VkImage)(uintptr_t)view->image.external.handle;
}

VkCommandBuffer
gir_vulkan_command_buffer(GirDriverFrame *frame, GirCommandList list) {
    return frame->lists.data[list].buffer;
}

static u32
gir_vulkan_remaining(u32 count, u32 total, u32 base) {
    if (count != GIR_REMAINING) {
        return count;
    }

    return total > base ? total - base : 0;
}

static u32
gir_vulkan_view_levels(const GirImageView *view) {
    return gir_vulkan_remaining(
        view->range.level_count,
        view->image.base_level + view->image.level_count,
        view->range.base_level
    );
}

static u32
gir_vulkan_view_layers(const GirImageView *view) {
    return gir_vulkan_remaining(
        view->range.layer_count,
        view->image.base_layer + view->image.layer_count,
        view->range.base_layer
    );
}

static VkImageSubresourceRange
gir_vulkan_view_range(const GirImageView *view) {
    return (VkImageSubresourceRange){
        .aspectMask = gir_vulkan_aspect(view->image.format),
        .baseMipLevel = view->range.base_level,
        .levelCount = view->range.level_count,
        .baseArrayLayer = view->range.base_layer,
        .layerCount = view->range.layer_count,
    };
}

static VkImageSubresourceLayers
gir_vulkan_view_layers_at(const GirImageView *view, u32 level, u32 layer, u32 layer_count) {
    return (VkImageSubresourceLayers){
        .aspectMask = gir_vulkan_aspect(view->image.format),
        .mipLevel = view->range.base_level + level,
        .baseArrayLayer = view->range.base_layer + layer,
        .layerCount =
            layer_count == GIR_REMAINING ? gir_vulkan_view_layers(view) - layer : layer_count,
    };
}

static VkExtent3D
gir_vulkan_mip_extent(const GirImage *image, u32 level) {
    return (VkExtent3D){
        GIR_MAX(image->extent.width >> level, 1),
        GIR_MAX(image->extent.height >> level, 1),
        GIR_MAX(image->extent.depth >> level, 1),
    };
}

static GIR_BOOL
gir_vulkan_is_same_view(const GirVulkanView *a, const GirVulkanView *b) {
    return a->image == b->image && a->format == b->format && a->type == b->type &&
           memcmp(&a->range, &b->range, sizeof(a->range)) == 0;
}

// the list that keeps the image's views, null for a wrapped image, under the context's mutex
static GirVulkanViewNode **
gir_vulkan_view_owner(GirVulkanContext *context, const GirImageView *image) {
    GirVulkanResource *resource = (GirVulkanResource *)(uintptr_t)image->image.external.driver_data;
    if (resource) {
        return &resource->views;
    }

    const VkImage handle = gir_vulkan_vk_image(image);
    for (GirVulkanSwapchain *swapchain = context->swapchains; swapchain;
         swapchain = swapchain->next) {
        for (u32 i = 0; i < swapchain->images_len; i++) {
            if (swapchain->images[i] == handle) {
                return &swapchain->views[i];
            }
        }
    }

    return GIR_NULLPTR;
}

// under the context's mutex
static GirResult
gir_vulkan_create_view(GirVulkanContext *context, GirVulkanView *view) {
    const VkImageViewCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = view->image,
        .viewType = view->type,
        .format = view->format,
        .subresourceRange = view->range,
    };
    const VkResult result =
        context->fn.vkCreateImageView(context->device, &info, GIR_NULLPTR, &view->view);
    if (result != VK_SUCCESS) {
        return gir_vulkan_result(result);
    }

    context->views_created++;

    return GIR_SUCCESS;
}

GirResult
gir_vulkan_image_view(
    GirDriverFrame *frame, const GirImageView *image, VkImageAspectFlags aspect, VkImageView *view
) {
    GirVulkanContext *context = frame->context;
    const GirFormat format =
        image->format != GIR_FORMAT_UNDEFINED ? image->format : image->image.format;
    const u32 layers = gir_vulkan_view_layers(image);
    GirVulkanView made = {
        .image = gir_vulkan_vk_image(image),
        .format = gir_vulkan_format(context, format),
        .type = gir_vulkan_view_type(image->view_type, image->image.image_type, layers),
        .range = {
            .aspectMask = aspect,
            .baseMipLevel = image->range.base_level,
            .levelCount = gir_vulkan_view_levels(image),
            .baseArrayLayer = image->range.base_layer,
            .layerCount = layers,
        },
    };
    // kept views are shared by every ring, so the lookup and the create happen under the lock
    gir_mutex_lock(context->mutex);
    GirVulkanViewNode **owner = gir_vulkan_view_owner(context, image);
    if (owner) {
        for (const GirVulkanViewNode *node = *owner; node; node = node->next) {
            if (gir_vulkan_is_same_view(&node->view, &made)) {
                *view = node->view.view;
                gir_mutex_unlock(context->mutex);

                return GIR_SUCCESS;
            }
        }

        const GirResult result = gir_vulkan_create_view(context, &made);
        if (result == GIR_SUCCESS) {
            GirVulkanViewNode *node = context->free_views;
            if (node) {
                context->free_views = node->next;
            } else {
                node = push_array_no_zero(context->memory_arena, GirVulkanViewNode, 1);
            }

            *node = (GirVulkanViewNode){.view = made, .next = *owner};
            *owner = node;
            *view = made.view;
        }

        gir_mutex_unlock(context->mutex);

        return result;
    }

    gir_mutex_unlock(context->mutex);
    for (u32 i = 0; i < frame->views.len; i++) {
        const GirVulkanView *cached = &frame->views.data[i];
        if (gir_vulkan_is_same_view(cached, &made)) {
            *view = cached->view;

            return GIR_SUCCESS;
        }
    }

    gir_mutex_lock(context->mutex);
    const GirResult result = gir_vulkan_create_view(context, &made);
    gir_mutex_unlock(context->mutex);
    if (result != GIR_SUCCESS) {
        return result;
    }

    gir_array_push(frame->arena, &frame->views, made);
    *view = made.view;

    return GIR_SUCCESS;
}

void
gir_vulkan_destroy_views(GirVulkanContext *context, GirVulkanViewNode **views) {
    gir_mutex_lock(context->mutex);
    GirVulkanViewNode *node = *views;
    *views = GIR_NULLPTR;
    while (node) {
        GirVulkanViewNode *next = node->next;
        gir_vulkan_drop_framebuffers_of(context, node->view.view);
        context->fn.vkDestroyImageView(context->device, node->view.view, GIR_NULLPTR);
        node->next = context->free_views;
        context->free_views = node;
        node = next;
    }

    gir_mutex_unlock(context->mutex);
}

u64
gir_vulkan_views_created(GirVulkanContext *context) {
    gir_mutex_lock(context->mutex);
    const u64 views_created = context->views_created;
    gir_mutex_unlock(context->mutex);

    return views_created;
}

void
gir_vulkan_fail(GirDriverFrame *frame, GirResult result) {
    if (frame->result == GIR_SUCCESS) {
        frame->result = result;
    }
}

static void
gir_vulkan_frame_init(GirDriverRing *ring, GirDriverFrame *frame) {
    *frame = (GirDriverFrame){
        .context = ring->context,
        .ring = ring,
        .arena = ARENA_ALLOC(),
        .cache_arena = ARENA_ALLOC(),
    };
}

static void
gir_vulkan_destroy_frame_resources(GirDriverFrame *frame, GIR_BOOL is_everything) {
    GirVulkanContext *context = frame->context;
    for (u32 i = 0; i < frame->framebuffers.len; i++) {
        context->fn.vkDestroyFramebuffer(
            context->device,
            frame->framebuffers.data[i].framebuffer,
            GIR_NULLPTR
        );
    }

    frame->framebuffers.data = GIR_NULLPTR;
    frame->framebuffers.len = 0;
    frame->framebuffers.cap = 0;
    for (u32 i = 0; i < frame->views.len; i++) {
        context->fn.vkDestroyImageView(context->device, frame->views.data[i].view, GIR_NULLPTR);
    }

    frame->views.data = GIR_NULLPTR;
    frame->views.len = 0;
    frame->views.cap = 0;
    for (u32 i = 0; i < frame->dropped_images.len; i++) {
        gir_vulkan_destroy_resource(context, frame->dropped_images.data[i]);
    }

    frame->dropped_images.data = GIR_NULLPTR;
    frame->dropped_images.len = 0;
    frame->dropped_images.cap = 0;

    u32 kept = 0;
    for (u32 i = 0; i < frame->segments.len; i++) {
        GirVulkanSegment *segment = &frame->segments.data[i];
        const GIR_BOOL is_idle = segment->last_use + GIR_VULKAN_IDLE_FRAMES < frame->index;
        if (is_everything || is_idle) {
            gir_virtual_block_free(segment->linear);
            gir_vulkan_destroy_resource(context, segment->resource);
            continue;
        }

        gir_virtual_block_clear(segment->linear);
        frame->segments.data[kept++] = *segment;
    }

    frame->segments.len = kept;
    kept = 0;
    for (u32 i = 0; i < frame->images.len; i++) {
        GirVulkanCachedImage *image = &frame->images.data[i];
        const GIR_BOOL is_idle = image->last_use + GIR_VULKAN_IDLE_FRAMES < frame->index;
        if (is_everything || is_idle) {
            gir_vulkan_destroy_resource(context, image->resource);
            continue;
        }

        image->is_used = false;
        frame->images.data[kept++] = *image;
    }

    frame->images.len = kept;
    gir_vulkan_destroy_query_pools(frame);
}

static void
gir_vulkan_destroy_semaphores(GirDriverFrame *frame) {
    GirVulkanContext *context = frame->context;
    for (u32 i = 0; i < frame->semaphores.len; i++) {
        context->fn.vkDestroySemaphore(context->device, frame->semaphores.data[i], GIR_NULLPTR);
    }

    frame->semaphores.len = 0;
    frame->semaphores_used = 0;
}

static void
gir_vulkan_frame_destroy(GirDriverFrame *frame) {
    GirVulkanContext *context = frame->context;
    gir_vulkan_destroy_frame_resources(frame, true);
    gir_vulkan_destroy_descriptors(frame);
    gir_vulkan_destroy_semaphores(frame);
    for (u32 i = 0; i < context->queues_len; i++) {
        if (frame->fences[i]) {
            context->fn.vkDestroyFence(context->device, frame->fences[i], GIR_NULLPTR);
        }
    }

    for (u32 i = 0; i < frame->pools_len; i++) {
        context->fn.vkDestroyCommandPool(context->device, frame->pools[i].pool, GIR_NULLPTR);
    }

    arena_release(frame->arena);
    arena_release(frame->cache_arena);
}

static GirResult
gir_vulkan_wait_result(VkResult result) {
    switch (result) {
    case VK_SUCCESS: return GIR_SUCCESS;
    case VK_TIMEOUT: return GIR_TIMEOUT;
    case VK_ERROR_DEVICE_LOST: return GIR_ERROR_DEVICE_LOST;
    default:;
    }

    return GIR_ERROR_DRIVER;
}

// without timeline semaphores the frame's last batches signaled fences, reset for the next submit
static GirResult
gir_vulkan_wait_fences(GirDriverFrame *frame) {
    GirVulkanContext *context = frame->context;
    VkFence fences[GIR_VULKAN_QUEUES];
    u32 len = 0;
    for (u32 i = 0; i < context->queues_len; i++) {
        if (frame->is_fenced[i]) {
            fences[len++] = frame->fences[i];
        }
    }

    if (len != 0) {
        const VkDevice device = context->device;
        const VkResult result = context->fn.vkWaitForFences(device, len, fences, true, UINT64_MAX);
        if (result != VK_SUCCESS) {
            return gir_vulkan_wait_result(result);
        }

        if (context->fn.vkResetFences(device, len, fences) != VK_SUCCESS) {
            return GIR_ERROR_DRIVER;
        }
    }

    for (u32 i = 0; i < context->queues_len; i++) {
        frame->is_fenced[i] = false;
    }

    return GIR_SUCCESS;
}

static GirResult
gir_vulkan_wait_reached(GirDriverFrame *frame) {
    GirVulkanContext *context = frame->context;
    if ((context->features & GIR_VULKAN_FEATURE_TIMELINE_SEMAPHORE) == 0) {
        return gir_vulkan_wait_fences(frame);
    }

    VkSemaphore semaphores[GIR_VULKAN_QUEUES];
    uint64_t values[GIR_VULKAN_QUEUES];
    u32 len = 0;
    for (u32 i = 0; i < context->queues_len; i++) {
        if (frame->reached[i] != 0) {
            semaphores[len] = context->queues[i].timeline;
            values[len] = frame->reached[i];
            len++;
        }
    }

    if (len == 0) {
        return GIR_SUCCESS;
    }

    const VkSemaphoreWaitInfo info = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO,
        .semaphoreCount = len,
        .pSemaphores = semaphores,
        .pValues = values,
    };

    return gir_vulkan_wait_result(context->fn.vkWaitSemaphores(context->device, &info, UINT64_MAX));
}

void
gir_vulkan_defer_destroy(GirVulkanContext *context, GirVulkanResource *resource) {
    gir_mutex_lock(context->mutex);
    GirVulkanGarbage *garbage = context->free_garbage;
    if (garbage) {
        context->free_garbage = garbage->next;
    } else {
        garbage = push_array_no_zero(context->memory_arena, GirVulkanGarbage, 1);
    }

    *garbage = (GirVulkanGarbage){
        .resource = resource,
        .begun = context->frames_begun,
        .open = context->frames_open,
        .next = context->garbage,
    };
    memcpy(garbage->values, context->submitted, sizeof(garbage->values));
    context->garbage = garbage;
    context->garbage_len++;
    gir_mutex_unlock(context->mutex);
}

// a submitted or aborted frame, whose submits the frees made while it was open wait for
static void
gir_vulkan_close_frame(GirDriverFrame *frame) {
    if (frame->serial == 0) {
        return;
    }

    GirVulkanContext *context = frame->context;
    gir_mutex_lock(context->mutex);
    for (u32 i = 0; i < context->queues_len; i++) {
        context->submitted[i] = context->queues[i].value;
    }

    for (GirVulkanGarbage *garbage = context->garbage; garbage; garbage = garbage->next) {
        if (frame->serial > garbage->begun) {
            continue;
        }

        garbage->open--;
        for (u32 i = 0; i < context->queues_len; i++) {
            garbage->values[i] = GIR_MAX(garbage->values[i], context->submitted[i]);
        }
    }

    context->frames_open--;
    gir_mutex_unlock(context->mutex);
    frame->serial = 0;
}

// per queue, the last value known complete, found without blocking
static void
gir_vulkan_completed(const GirVulkanContext *context, u64 completed[GIR_VULKAN_QUEUES]) {
    const VkDevice device = context->device;
    if (context->features & GIR_VULKAN_FEATURE_TIMELINE_SEMAPHORE) {
        for (u32 i = 0; i < context->queues_len; i++) {
            uint64_t value = 0;
            const VkSemaphore timeline = context->queues[i].timeline;
            if (context->fn.vkGetSemaphoreCounterValue(device, timeline, &value) != VK_SUCCESS) {
                value = 0;
            }

            completed[i] = value;
        }

        return;
    }

    // without timelines a value is done unless a fence carrying it or one before it is unsignaled
    for (u32 i = 0; i < context->queues_len; i++) {
        completed[i] = context->queues[i].value;
    }

    for (const GirDriverRing *ring = context->rings; ring; ring = ring->next) {
        for (u32 f = 0; f < ring->frames_len; f++) {
            const GirDriverFrame *frame = &ring->frames[f];
            for (u32 i = 0; i < context->queues_len; i++) {
                const GIR_BOOL is_pending =
                    frame->is_fenced[i] && frame->reached[i] <= completed[i] &&
                    context->fn.vkGetFenceStatus(device, frame->fences[i]) != VK_SUCCESS;
                if (is_pending) {
                    completed[i] = frame->reached[i] - 1;
                }
            }
        }
    }
}

static void
gir_vulkan_drop_framebuffers(GirDriverFrame *frame, VkImageView view) {
    GirVulkanContext *context = frame->context;
    u32 kept = 0;
    for (u32 i = 0; i < frame->framebuffers.len; i++) {
        const GirVulkanFramebuffer *framebuffer = &frame->framebuffers.data[i];
        GIR_BOOL is_holding = false;
        for (u32 j = 0; j < framebuffer->views_len; j++) {
            is_holding |= framebuffer->views[j] == view;
        }

        if (is_holding) {
            context->fn.vkDestroyFramebuffer(context->device, framebuffer->framebuffer, GIR_NULLPTR);
        } else {
            frame->framebuffers.data[kept++] = *framebuffer;
        }
    }

    frame->framebuffers.len = kept;
}

// the frames holding them are done, as the view's image is only destroyed after its last use
static void
gir_vulkan_drop_framebuffers_of(GirVulkanContext *context, VkImageView view) {
    for (GirDriverRing *ring = context->rings; ring; ring = ring->next) {
        for (u32 f = 0; f < ring->frames_len; f++) {
            gir_vulkan_drop_framebuffers(&ring->frames[f], view);
        }
    }
}

void
gir_vulkan_reap(GirVulkanContext *context, GIR_BOOL is_idle) {
    u64 completed[GIR_VULKAN_QUEUES] = {0};
    if (!is_idle) {
        gir_vulkan_completed(context, completed);
    }

    GirVulkanGarbage *done = GIR_NULLPTR;
    gir_mutex_lock(context->mutex);
    GirVulkanGarbage **link = &context->garbage;
    while (*link) {
        GirVulkanGarbage *garbage = *link;
        GIR_BOOL is_done = garbage->open == 0;
        for (u32 i = 0; i < context->queues_len; i++) {
            is_done = is_done && garbage->values[i] <= completed[i];
        }

        if (!is_done && !is_idle) {
            link = &garbage->next;
            continue;
        }

        *link = garbage->next;
        garbage->next = done;
        done = garbage;
        context->garbage_len--;
    }

    gir_mutex_unlock(context->mutex);
    if (!done) {
        return;
    }

    // destroyed outside the lock, which freeing the memory takes again
    GirVulkanGarbage *last = done;
    for (GirVulkanGarbage *garbage = done; garbage; garbage = garbage->next) {
        // its views and the framebuffers holding them go with it
        gir_vulkan_destroy_resource(context, garbage->resource);
        last = garbage;
    }

    gir_mutex_lock(context->mutex);
    last->next = context->free_garbage;
    context->free_garbage = done;
    gir_mutex_unlock(context->mutex);
}

u32
gir_vulkan_garbage_len(GirVulkanContext *context) {
    gir_mutex_lock(context->mutex);
    const u32 len = context->garbage_len;
    gir_mutex_unlock(context->mutex);

    return len;
}

GirDriverRing *
gir_vulkan_ring_new(GirVulkanContext *context) {
    Arena *arena = ARENA_ALLOC();
    GirDriverRing *ring = push_array(arena, GirDriverRing, 1);
    ring->context = context;
    ring->arena = arena;
    ring->frames_len = context->frames_in_flight;
    ring->frames = push_array(arena, GirDriverFrame, ring->frames_len);
    for (u32 i = 0; i < ring->frames_len; i++) {
        gir_vulkan_frame_init(ring, &ring->frames[i]);
    }

    ring->next = context->rings;
    context->rings = ring;

    return ring;
}

void
gir_vulkan_ring_free(GirDriverRing *ring) {
    GirVulkanContext *context = ring->context;
    for (u32 i = 0; i < ring->frames_len; i++) {
        gir_vulkan_close_frame(&ring->frames[i]);
        // nothing is destroyed while the device may still use it
        if (gir_vulkan_wait_reached(&ring->frames[i]) != GIR_SUCCESS) {
            context->fn.vkDeviceWaitIdle(context->device);
        }
    }

    for (u32 i = 0; i < ring->frames_len; i++) {
        gir_vulkan_frame_destroy(&ring->frames[i]);
    }

    GirDriverRing **link = &context->rings;
    while (*link != ring) {
        link = &(*link)->next;
    }

    *link = ring->next;
    arena_release(ring->arena);
}

static GirResult
gir_vulkan_create_ring(void *user, GirDriverRing **ring) {
    *ring = gir_vulkan_ring_new(user);

    return GIR_SUCCESS;
}

static void
gir_vulkan_destroy_ring(void *user, GirDriverRing *ring) {
    const GirVulkanContext *context = user;
    // the driver's own lives as long as the context
    if (ring && ring != context->ring) {
        gir_vulkan_ring_free(ring);
    }
}

// with timelines the point's value is the queue's timeline value
// without them it counts the queue's fenced batches, and the slot whose fence carries it waits
// a value no fenced slot carries was waited on when its slot was reused, abandoned or freed
static GirResult
gir_vulkan_wait(void *user, GirSyncPoint sync_point, u64 timeout_ns) {
    GirVulkanContext *context = user;
    if (sync_point.value == 0) {
        return GIR_SUCCESS;
    }

    // a point this driver never gave
    const u32 queue = sync_point.queue;
    if (queue >= context->queues_len || sync_point.value > context->queues[queue].value) {
        return GIR_ERROR_DRIVER;
    }

    const VkDevice device = context->device;
    if ((context->features & GIR_VULKAN_FEATURE_TIMELINE_SEMAPHORE) == 0) {
        for (const GirDriverRing *ring = context->rings; ring; ring = ring->next) {
            for (u32 f = 0; f < ring->frames_len; f++) {
                const GirDriverFrame *frame = &ring->frames[f];
                if (frame->is_fenced[queue] && frame->reached[queue] == sync_point.value) {
                    const VkFence fence = frame->fences[queue];
                    // not reset here, begin_frame resets it when it reuses the slot
                    return gir_vulkan_wait_result(
                        context->fn.vkWaitForFences(device, 1, &fence, true, timeout_ns)
                    );
                }
            }
        }

        return GIR_SUCCESS;
    }

    const uint64_t value = sync_point.value;
    const VkSemaphoreWaitInfo info = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO,
        .semaphoreCount = 1,
        .pSemaphores = &context->queues[queue].timeline,
        .pValues = &value,
    };

    return gir_vulkan_wait_result(context->fn.vkWaitSemaphores(device, &info, timeout_ns));
}

static GirSyncPoint
gir_vulkan_last_sync_point(void *user, GirDomainFlag domain) {
    const GirVulkanContext *context = user;
    const u32 queue = context->domain_queues[gir_vulkan_domain_index(domain)];

    return (GirSyncPoint){.queue = queue, .value = context->queues[queue].value};
}

static GirResult
gir_vulkan_begin_frame(void *user, GirDriverRing *ring, GirDriverFrame **out) {
    GirVulkanContext *context = user;
    if (!ring) {
        ring = context->ring;
    }

    GirDriverFrame *frame = &ring->frames[ring->counter % ring->frames_len];
    const GirResult waited = gir_vulkan_wait_reached(frame);
    if (waited != GIR_SUCCESS) {
        return waited;
    }

    // a slot begun again without a submit was aborted
    gir_vulkan_close_frame(frame);
    frame->index = ring->counter++;
    gir_vulkan_destroy_frame_resources(frame, false);
    for (u32 i = 0; i < frame->pools_len; i++) {
        context->fn.vkResetCommandPool(context->device, frame->pools[i].pool, 0);
        frame->pools[i].used = 0;
    }

    gir_vulkan_reset_descriptors(frame);
    arena_clear(frame->arena);
    frame->lists.data = GIR_NULLPTR;
    frame->lists.len = 0;
    frame->lists.cap = 0;
    frame->semaphores_used = 0;
    frame->acquires.data = GIR_NULLPTR;
    frame->acquires.len = 0;
    frame->acquires.cap = 0;
    frame->is_suboptimal = false;
    frame->present_result = GIR_SUCCESS;
    frame->result = GIR_SUCCESS;
    frame->is_recording = true;
    gir_mutex_lock(context->mutex);
    frame->serial = ++context->frames_begun;
    context->frames_open++;
    gir_mutex_unlock(context->mutex);
    gir_vulkan_reap(context, false);
    *out = frame;

    return GIR_SUCCESS;
}

static u64
gir_vulkan_transient_alignment(const GirVulkanContext *context, u64 alignment) {
    const VkPhysicalDeviceLimits *limits = &context->limits;
    u64 result = GIR_MAX(alignment, 4);
    result = GIR_MAX(result, limits->minStorageBufferOffsetAlignment);
    result = GIR_MAX(result, limits->minUniformBufferOffsetAlignment);
    result = GIR_MAX(result, limits->minTexelBufferOffsetAlignment);
    result = GIR_MAX(result, context->scratch_alignment);

    return result;
}

static GirResult
gir_vulkan_new_segment(GirDriverFrame *frame, GirMemoryLocation location, u64 size) {
    GirVulkanContext *context = frame->context;
    const GirBufferUsage every_usage =
        GIR_BUFFER_USAGE_TRANSFER_SRC | GIR_BUFFER_USAGE_TRANSFER_DST | GIR_BUFFER_USAGE_UNIFORM |
        GIR_BUFFER_USAGE_STORAGE | GIR_BUFFER_USAGE_UNIFORM_TEXEL | GIR_BUFFER_USAGE_STORAGE_TEXEL |
        GIR_BUFFER_USAGE_INDEX | GIR_BUFFER_USAGE_VERTEX | GIR_BUFFER_USAGE_INDIRECT;
    GirVulkanResource *resource;
    const GirResult result = gir_vulkan_create_buffer_resource(
        context,
        size,
        gir_vulkan_buffer_usage(context, every_usage),
        location,
        "gir transient buffers",
        &resource
    );
    if (result != GIR_SUCCESS) {
        return result;
    }

    const GirVulkanSegment segment = {
        .resource = resource,
        .linear = gir_virtual_block_new(size, GIR_VIRTUAL_ALGORITHM_LINEAR),
        .location = location,
        .last_use = frame->index,
    };
    gir_array_push(frame->cache_arena, &frame->segments, segment);

    return GIR_SUCCESS;
}

static GirResult
gir_vulkan_create_transient_buffer(
    GirDriverFrame *frame, const GirBufferInfo *info, GirBuffer *buffer
) {
    const GirMemoryLocation location = info->location == GIR_MEMORY_LOCATION_UNKNOWN
                                           ? GIR_MEMORY_LOCATION_GPU_ONLY
                                           : info->location;
    const GirVirtualAllocationInfo request = {
        .size = GIR_MAX(info->size, 1),
        .alignment = gir_vulkan_transient_alignment(frame->context, info->alignment),
    };
    for (u32 pass = 0; pass < 2; pass++) {
        for (u32 i = 0; i < frame->segments.len; i++) {
            GirVulkanSegment *segment = &frame->segments.data[i];
            GirVirtualAllocation allocation;
            // set only when placed, which MSVC does not see through the &&
            u64 offset = 0;
            const GIR_BOOL is_placed =
                segment->location == location &&
                gir_virtual_allocate(segment->linear, &request, &allocation, &offset);
            if (!is_placed) {
                continue;
            }

            segment->last_use = frame->index;
            u8 *mapped = segment->resource->mapped;
            *buffer = (GirBuffer){
                .external =
                    {
                        .handle = (u64)(uintptr_t)segment->resource->buffer,
                        .driver_data = (u64)(uintptr_t)segment->resource,
                    },
                .offset = offset,
                .size = info->size,
                .mapped = mapped ? mapped + offset : GIR_NULLPTR,
            };

            return GIR_SUCCESS;
        }

        if (pass == 0) {
            const u64 size = GIR_MAX(
                GIR_VULKAN_SEGMENT_SIZE,
                GIR_ALIGN_UP(request.size, GIR_VULKAN_SEGMENT_SIZE)
            );
            const GirResult result = gir_vulkan_new_segment(frame, location, size);
            if (result != GIR_SUCCESS) {
                return result;
            }
        }
    }

    return GIR_ERROR_OUT_OF_MEMORY;
}

static GirResult
gir_vulkan_frame_create_buffer(GirDriverFrame *frame, const GirBufferInfo *info, GirBuffer *buffer) {
    return gir_vulkan_create_transient_buffer(frame, info, buffer);
}

static GIR_BOOL
gir_vulkan_image_key(const GirImageInfo *info, GirVulkanImageKey *key) {
    if (info->view_formats_len > GIR_VULKAN_VIEW_FORMATS) {
        return false;
    }

    *key = (GirVulkanImageKey){
        .extent = info->extent,
        .format = info->format,
        .usage = info->usage,
        .image_type = info->image_type,
        .flags = info->flags,
        .mip_levels = info->mip_levels,
        .array_layers = info->array_layers,
        .samples = info->samples,
        .location = info->location,
        .view_formats_len = info->view_formats_len,
        .is_concurrent = info->is_concurrent,
    };
    for (u32 i = 0; i < info->view_formats_len; i++) {
        key->view_formats[i] = info->view_formats[i];
    }

    return true;
}

static GIR_BOOL
gir_vulkan_image_key_equal(const GirVulkanImageKey *a, const GirVulkanImageKey *b) {
    if (a->extent.width != b->extent.width || a->extent.height != b->extent.height ||
        a->extent.depth != b->extent.depth || a->format != b->format || a->usage != b->usage ||
        a->image_type != b->image_type || a->flags != b->flags || a->mip_levels != b->mip_levels ||
        a->array_layers != b->array_layers || a->samples != b->samples ||
        a->location != b->location || a->view_formats_len != b->view_formats_len ||
        a->is_concurrent != b->is_concurrent) {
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
gir_vulkan_set_image(GirImage *image, const GirVulkanResource *resource) {
    image->external.handle = (u64)(uintptr_t)resource->image;
    image->external.driver_data = (u64)(uintptr_t)resource;
}

static GirResult
gir_vulkan_frame_create_image(GirDriverFrame *frame, const GirImageInfo *info, GirImage *image) {
    GirVulkanImageKey key;
    const GIR_BOOL is_cacheable = gir_vulkan_image_key(info, &key);
    if (is_cacheable) {
        for (u32 i = 0; i < frame->images.len; i++) {
            GirVulkanCachedImage *cached = &frame->images.data[i];
            if (!cached->is_used && gir_vulkan_image_key_equal(&cached->key, &key)) {
                cached->is_used = true;
                cached->last_use = frame->index;
                gir_vulkan_set_image(image, cached->resource);

                return GIR_SUCCESS;
            }
        }
    }

    GirVulkanResource *resource;
    const GirResult result = gir_vulkan_create_image_resource(frame->context, info, &resource);
    if (result != GIR_SUCCESS) {
        return result;
    }

    if (is_cacheable) {
        const GirVulkanCachedImage cached = {
            .key = key,
            .resource = resource,
            .last_use = frame->index,
            .is_used = true,
        };
        gir_array_push(frame->cache_arena, &frame->images, cached);
    } else {
        gir_array_push(frame->arena, &frame->dropped_images, resource);
    }

    gir_vulkan_set_image(image, resource);

    return GIR_SUCCESS;
}

static GirResult
gir_vulkan_command_pool(GirDriverFrame *frame, u32 family, GirVulkanCommandPool **out) {
    for (u32 i = 0; i < frame->pools_len; i++) {
        if (frame->pools[i].family == family) {
            *out = &frame->pools[i];

            return GIR_SUCCESS;
        }
    }

    GirVulkanContext *context = frame->context;
    const VkCommandPoolCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT,
        .queueFamilyIndex = family,
    };
    GirVulkanCommandPool *pool = &frame->pools[frame->pools_len];
    *pool = (GirVulkanCommandPool){.family = family};
    if (context->fn.vkCreateCommandPool(context->device, &info, GIR_NULLPTR, &pool->pool) !=
        VK_SUCCESS) {
        return GIR_ERROR_DRIVER;
    }

    frame->pools_len++;
    *out = pool;

    return GIR_SUCCESS;
}

static GirResult
gir_vulkan_begin_commands(GirDriverFrame *frame, GirDomainFlag domain, GirCommandList *list) {
    GirVulkanContext *context = frame->context;
    const u32 queue = context->domain_queues[gir_vulkan_domain_index(domain)];
    GirVulkanCommandPool *pool;
    GirResult result = gir_vulkan_command_pool(frame, context->queues[queue].family, &pool);
    if (result != GIR_SUCCESS) {
        return result;
    }

    if (pool->used == pool->buffers.len) {
        const VkCommandBufferAllocateInfo info = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
            .commandPool = pool->pool,
            .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
            .commandBufferCount = 1,
        };
        VkCommandBuffer buffer;
        if (context->fn.vkAllocateCommandBuffers(context->device, &info, &buffer) != VK_SUCCESS) {
            return GIR_ERROR_DRIVER;
        }

        gir_array_push(frame->cache_arena, &pool->buffers, buffer);
    }

    const VkCommandBuffer buffer = pool->buffers.data[pool->used++];
    const VkCommandBufferBeginInfo begin = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    if (context->fn.vkBeginCommandBuffer(buffer, &begin) != VK_SUCCESS) {
        return GIR_ERROR_DRIVER;
    }

    const GirVulkanList recorded = {.buffer = buffer, .queue = queue, .domain = domain};
    *list = frame->lists.len;
    gir_array_push(frame->arena, &frame->lists, recorded);

    return GIR_SUCCESS;
}

static u32
gir_vulkan_owner_family(GirVulkanContext *context, GirDomainFlag owner) {
    return gir_vulkan_domain_queue(context, owner)->family;
}

typedef struct GirVulkanBarriers GirVulkanBarriers;
struct GirVulkanBarriers {
    VkCommandBuffer command_buffer;
    GirVulkanContext *context;
    Arena *arena;
    VkMemoryBarrier2 memory;
    VkBufferMemoryBarrier2 *buffers;
    u32 buffers_len;
    VkImageMemoryBarrier2 *images;
    u32 images_len;
};

// the original command takes one pair of stage masks, so it waits on the stages of every barrier
static void
gir_vulkan_pipeline_barrier1(const GirVulkanBarriers *barriers, GIR_BOOL is_memory) {
    VkPipelineStageFlags2 src_stages = 0;
    VkPipelineStageFlags2 dst_stages = 0;
    const VkMemoryBarrier memory = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = gir_vulkan_access1(barriers->memory.srcAccessMask),
        .dstAccessMask = gir_vulkan_access1(barriers->memory.dstAccessMask),
    };
    if (is_memory) {
        src_stages |= barriers->memory.srcStageMask;
        dst_stages |= barriers->memory.dstStageMask;
    }

    VkBufferMemoryBarrier *buffers =
        push_array(barriers->arena, VkBufferMemoryBarrier, GIR_MAX(barriers->buffers_len, 1));
    for (u32 i = 0; i < barriers->buffers_len; i++) {
        const VkBufferMemoryBarrier2 *buffer = &barriers->buffers[i];
        src_stages |= buffer->srcStageMask;
        dst_stages |= buffer->dstStageMask;
        buffers[i] = (VkBufferMemoryBarrier){
            .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
            .srcAccessMask = gir_vulkan_access1(buffer->srcAccessMask),
            .dstAccessMask = gir_vulkan_access1(buffer->dstAccessMask),
            .srcQueueFamilyIndex = buffer->srcQueueFamilyIndex,
            .dstQueueFamilyIndex = buffer->dstQueueFamilyIndex,
            .buffer = buffer->buffer,
            .offset = buffer->offset,
            .size = buffer->size,
        };
    }

    VkImageMemoryBarrier *images =
        push_array(barriers->arena, VkImageMemoryBarrier, GIR_MAX(barriers->images_len, 1));
    for (u32 i = 0; i < barriers->images_len; i++) {
        const VkImageMemoryBarrier2 *image = &barriers->images[i];
        src_stages |= image->srcStageMask;
        dst_stages |= image->dstStageMask;
        images[i] = (VkImageMemoryBarrier){
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = gir_vulkan_access1(image->srcAccessMask),
            .dstAccessMask = gir_vulkan_access1(image->dstAccessMask),
            .oldLayout = image->oldLayout,
            .newLayout = image->newLayout,
            .srcQueueFamilyIndex = image->srcQueueFamilyIndex,
            .dstQueueFamilyIndex = image->dstQueueFamilyIndex,
            .image = image->image,
            .subresourceRange = image->subresourceRange,
        };
    }

    barriers->context->fn.vkCmdPipelineBarrier(
        barriers->command_buffer,
        gir_vulkan_stages1(src_stages, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT),
        gir_vulkan_stages1(dst_stages, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT),
        0,
        is_memory ? 1 : 0,
        &memory,
        barriers->buffers_len,
        buffers,
        barriers->images_len,
        images
    );
}

static void
gir_vulkan_flush_barriers(GirVulkanBarriers *barriers) {
    const GIR_BOOL is_memory = barriers->memory.srcStageMask != VK_PIPELINE_STAGE_2_NONE ||
                               barriers->memory.dstStageMask != VK_PIPELINE_STAGE_2_NONE;
    if (!is_memory && barriers->buffers_len == 0 && barriers->images_len == 0) {
        return;
    }

    if (barriers->context->features & GIR_VULKAN_FEATURE_SYNCHRONIZATION_2) {
        const VkDependencyInfo info = {
            .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
            .memoryBarrierCount = is_memory ? 1 : 0,
            .pMemoryBarriers = &barriers->memory,
            .bufferMemoryBarrierCount = barriers->buffers_len,
            .pBufferMemoryBarriers = barriers->buffers,
            .imageMemoryBarrierCount = barriers->images_len,
            .pImageMemoryBarriers = barriers->images,
        };
        barriers->context->fn.vkCmdPipelineBarrier2(barriers->command_buffer, &info);
    } else {
        gir_vulkan_pipeline_barrier1(barriers, is_memory);
    }

    barriers->memory.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
    barriers->memory.srcAccessMask = VK_ACCESS_2_NONE;
    barriers->memory.dstStageMask = VK_PIPELINE_STAGE_2_NONE;
    barriers->memory.dstAccessMask = VK_ACCESS_2_NONE;
    barriers->buffers_len = 0;
    barriers->images_len = 0;
}

static GIR_BOOL
gir_vulkan_ranges_overlap(const VkImageSubresourceRange *a, const VkImageSubresourceRange *b) {
    const u64 a_levels = a->levelCount == VK_REMAINING_MIP_LEVELS ? UINT32_MAX : a->levelCount;
    const u64 b_levels = b->levelCount == VK_REMAINING_MIP_LEVELS ? UINT32_MAX : b->levelCount;
    const u64 a_layers = a->layerCount == VK_REMAINING_ARRAY_LAYERS ? UINT32_MAX : a->layerCount;
    const u64 b_layers = b->layerCount == VK_REMAINING_ARRAY_LAYERS ? UINT32_MAX : b->layerCount;

    return (a->aspectMask & b->aspectMask) != 0 &&
           (u64)a->baseMipLevel < (u64)b->baseMipLevel + b_levels &&
           (u64)b->baseMipLevel < (u64)a->baseMipLevel + a_levels &&
           (u64)a->baseArrayLayer < (u64)b->baseArrayLayer + b_layers &&
           (u64)b->baseArrayLayer < (u64)a->baseArrayLayer + a_layers;
}

// between queues of one family the release is dropped and the acquire is a plain barrier
static void
gir_vulkan_add_barrier(
    GirVulkanBarriers *barriers, const GirVulkanList *list, const GirDriverBarrier *barrier
) {
    GirVulkanContext *context = barriers->context;
    const GIR_BOOL is_owned =
        barrier->src_owner != GIR_DOMAIN_NONE && barrier->dst_owner != GIR_DOMAIN_NONE;
    u32 src_family = VK_QUEUE_FAMILY_IGNORED;
    u32 dst_family = VK_QUEUE_FAMILY_IGNORED;
    GIR_BOOL is_release = false;
    GIR_BOOL is_acquire = false;
    if (is_owned) {
        src_family = gir_vulkan_owner_family(context, barrier->src_owner);
        dst_family = gir_vulkan_owner_family(context, barrier->dst_owner);
        is_release = list->domain == barrier->src_owner;
        if (src_family == dst_family) {
            if (is_release) {
                return;
            }

            src_family = VK_QUEUE_FAMILY_IGNORED;
            dst_family = VK_QUEUE_FAMILY_IGNORED;
        } else {
            is_acquire = !is_release;
        }
    }

    const VkPipelineStageFlags2 runs = gir_vulkan_domain_queue(context, list->domain)->stages;
    VkPipelineStageFlags2 src_stages;
    VkAccessFlags2 src_access;
    gir_vulkan_scope(barrier->src_access, runs, &src_stages, &src_access);
    VkPipelineStageFlags2 dst_stages;
    VkAccessFlags2 dst_access;
    gir_vulkan_scope(barrier->dst_access, runs, &dst_stages, &dst_access);
    if (is_release) {
        dst_stages = VK_PIPELINE_STAGE_2_NONE;
        dst_access = VK_ACCESS_2_NONE;
    }

    if (is_acquire) {
        src_access = VK_ACCESS_2_NONE;
    }

    const GIR_BOOL is_transfer = src_family != dst_family;
    switch (barrier->target) {
    case GIR_BARRIER_TARGET_MEMORY: {
        barriers->memory.srcStageMask |= src_stages;
        barriers->memory.srcAccessMask |= src_access;
        barriers->memory.dstStageMask |= dst_stages;
        barriers->memory.dstAccessMask |= dst_access;
    } break;
    case GIR_BARRIER_TARGET_BUFFER: {
        if (!is_transfer) {
            barriers->memory.srcStageMask |= src_stages;
            barriers->memory.srcAccessMask |= src_access;
            barriers->memory.dstStageMask |= dst_stages;
            barriers->memory.dstAccessMask |= dst_access;
            break;
        }

        barriers->buffers[barriers->buffers_len++] = (VkBufferMemoryBarrier2){
            .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2,
            .srcStageMask = src_stages,
            .srcAccessMask = src_access,
            .dstStageMask = dst_stages,
            .dstAccessMask = dst_access,
            .srcQueueFamilyIndex = src_family,
            .dstQueueFamilyIndex = dst_family,
            .buffer = gir_vulkan_vk_buffer(&barrier->buffer),
            .offset = barrier->buffer.offset,
            .size = barrier->buffer.size ? barrier->buffer.size : VK_WHOLE_SIZE,
        };
    } break;
    case GIR_BARRIER_TARGET_IMAGE: {
        const VkImageSubresourceRange range = gir_vulkan_view_range(&barrier->image);
        const VkImageLayout old_layout =
            barrier->is_discard ? VK_IMAGE_LAYOUT_UNDEFINED
                                : gir_vulkan_layout(barrier->src_access, range.aspectMask);
        VkImageLayout new_layout = gir_vulkan_layout(barrier->dst_access, range.aspectMask);
        if (new_layout == VK_IMAGE_LAYOUT_UNDEFINED) {
            new_layout =
                old_layout == VK_IMAGE_LAYOUT_UNDEFINED ? VK_IMAGE_LAYOUT_GENERAL : old_layout;
        }

        // a transition after no access still has to follow a semaphore wait, such as an acquire's
        const VkPipelineStageFlags2 after_stages =
            src_stages != VK_PIPELINE_STAGE_2_NONE ? src_stages : dst_stages;
        const VkImageMemoryBarrier2 image = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            .srcStageMask = after_stages,
            .srcAccessMask = src_access,
            .dstStageMask = dst_stages,
            .dstAccessMask = dst_access,
            .oldLayout = old_layout,
            .newLayout = new_layout,
            .srcQueueFamilyIndex = src_family,
            .dstQueueFamilyIndex = dst_family,
            .image = gir_vulkan_vk_image(&barrier->image),
            .subresourceRange = range,
        };

        // overlapping transitions are ordered by separate calls
        for (u32 i = 0; i < barriers->images_len; i++) {
            const VkImageMemoryBarrier2 *held = &barriers->images[i];
            if (held->image == image.image &&
                gir_vulkan_ranges_overlap(&held->subresourceRange, &image.subresourceRange)) {
                gir_vulkan_flush_barriers(barriers);
                break;
            }
        }

        barriers->images[barriers->images_len++] = image;
    } break;
    }
}

static void
gir_vulkan_cmd_barriers(
    GirDriverFrame *frame, GirCommandList list, const GirDriverBarrier *barriers, u32 barriers_len
) {
    Temp scratch = temp_begin(frame->arena);
    GirVulkanBarriers batch = {
        .command_buffer = gir_vulkan_command_buffer(frame, list),
        .context = frame->context,
        .arena = scratch.arena,
        .memory = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2},
        .buffers = push_array(scratch.arena, VkBufferMemoryBarrier2, barriers_len),
        .images = push_array(scratch.arena, VkImageMemoryBarrier2, barriers_len),
    };
    const GirVulkanList *recorded = &frame->lists.data[list];
    for (u32 i = 0; i < barriers_len; i++) {
        gir_vulkan_add_barrier(&batch, recorded, &barriers[i]);
    }

    gir_vulkan_flush_barriers(&batch);
    temp_end(scratch);
}

static void
gir_vulkan_cmd_clear_image(
    GirDriverFrame *frame, GirCommandList list, const GirImageView *image,
    const GirClearValue *value
) {
    GirVulkanContext *context = frame->context;
    const VkImageSubresourceRange range = gir_vulkan_view_range(image);
    const VkCommandBuffer command_buffer = gir_vulkan_command_buffer(frame, list);
    if (range.aspectMask & VK_IMAGE_ASPECT_COLOR_BIT) {
        VkClearColorValue color;
        memcpy(&color, value->color_u32, sizeof(color));
        context->fn.vkCmdClearColorImage(
            command_buffer,
            gir_vulkan_vk_image(image),
            VK_IMAGE_LAYOUT_GENERAL,
            &color,
            1,
            &range
        );

        return;
    }

    const VkClearDepthStencilValue depth = {
        .depth = value->depth_stencil.depth,
        .stencil = value->depth_stencil.stencil,
    };
    context->fn.vkCmdClearDepthStencilImage(
        command_buffer,
        gir_vulkan_vk_image(image),
        VK_IMAGE_LAYOUT_GENERAL,
        &depth,
        1,
        &range
    );
}

static VkOffset3D
gir_vulkan_extent_offset(VkExtent3D extent) {
    return (VkOffset3D){(i32)extent.width, (i32)extent.height, (i32)extent.depth};
}

static void
gir_vulkan_cmd_blit_image(
    GirDriverFrame *frame, GirCommandList list, const GirImageView *src, const GirImageView *dst,
    GirFilter filter
) {
    Temp scratch = temp_begin(frame->arena);
    const u32 levels = GIR_MIN(gir_vulkan_view_levels(src), gir_vulkan_view_levels(dst));
    const u32 layers = GIR_MIN(gir_vulkan_view_layers(src), gir_vulkan_view_layers(dst));
    VkImageBlit *regions = push_array(scratch.arena, VkImageBlit, levels);
    for (u32 level = 0; level < levels; level++) {
        const VkExtent3D src_extent =
            gir_vulkan_mip_extent(&src->image, src->range.base_level + level);
        const VkExtent3D dst_extent =
            gir_vulkan_mip_extent(&dst->image, dst->range.base_level + level);
        regions[level] = (VkImageBlit){
            .srcSubresource = gir_vulkan_view_layers_at(src, level, 0, layers),
            .srcOffsets = {{0, 0, 0}, gir_vulkan_extent_offset(src_extent)},
            .dstSubresource = gir_vulkan_view_layers_at(dst, level, 0, layers),
            .dstOffsets = {{0, 0, 0}, gir_vulkan_extent_offset(dst_extent)},
        };
    }

    if (levels != 0) {
        frame->context->fn.vkCmdBlitImage(
            gir_vulkan_command_buffer(frame, list),
            gir_vulkan_vk_image(src),
            VK_IMAGE_LAYOUT_GENERAL,
            gir_vulkan_vk_image(dst),
            VK_IMAGE_LAYOUT_GENERAL,
            levels,
            regions,
            filter == GIR_FILTER_LINEAR ? VK_FILTER_LINEAR : VK_FILTER_NEAREST
        );
    }

    temp_end(scratch);
}

static void
gir_vulkan_cmd_copy_buffer(
    GirDriverFrame *frame, GirCommandList list, const GirBuffer *src, const GirBuffer *dst,
    const GirBufferCopy *region
) {
    const VkBufferCopy copy = {
        .srcOffset = src->offset + region->src_offset,
        .dstOffset = dst->offset + region->dst_offset,
        .size = region->size,
    };
    frame->context->fn.vkCmdCopyBuffer(
        gir_vulkan_command_buffer(frame, list),
        gir_vulkan_vk_buffer(src),
        gir_vulkan_vk_buffer(dst),
        1,
        &copy
    );
}

static void
gir_vulkan_cmd_fill_buffer(
    GirDriverFrame *frame, GirCommandList list, const GirBuffer *buffer, u64 offset, u64 size,
    u32 data
) {
    frame->context->fn.vkCmdFillBuffer(
        gir_vulkan_command_buffer(frame, list),
        gir_vulkan_vk_buffer(buffer),
        buffer->offset + offset,
        size,
        data
    );
}

static void
gir_vulkan_cmd_update_buffer(
    GirDriverFrame *frame, GirCommandList list, const GirBuffer *buffer, u64 offset,
    const void *data, u32 size
) {
    const u8 *bytes = data;
    for (u32 done = 0; done < size;) {
        const u32 chunk = GIR_MIN(size - done, GIR_VULKAN_UPDATE_CHUNK);
        frame->context->fn.vkCmdUpdateBuffer(
            gir_vulkan_command_buffer(frame, list),
            gir_vulkan_vk_buffer(buffer),
            buffer->offset + offset + done,
            chunk,
            bytes + done
        );
        done += chunk;
    }
}

static VkBufferImageCopy
gir_vulkan_buffer_image_copy(
    const GirBuffer *buffer, const GirImageView *image, const GirBufferImageCopy *region
) {
    VkImageSubresourceLayers layers =
        gir_vulkan_view_layers_at(image, region->mip_level, region->base_layer, region->layer_count);
    if (region->layer_count == 0) {
        layers.layerCount = gir_vulkan_view_layers(image) - region->base_layer;
    }

    if (region->aspect != GIR_ASPECT_NONE) {
        layers.aspectMask = 0;
        layers.aspectMask |= (region->aspect & GIR_ASPECT_COLOR) ? VK_IMAGE_ASPECT_COLOR_BIT : 0;
        layers.aspectMask |= (region->aspect & GIR_ASPECT_DEPTH) ? VK_IMAGE_ASPECT_DEPTH_BIT : 0;
        layers.aspectMask |=
            (region->aspect & GIR_ASPECT_STENCIL) ? VK_IMAGE_ASPECT_STENCIL_BIT : 0;
    } else if (layers.aspectMask & VK_IMAGE_ASPECT_DEPTH_BIT) {
        layers.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    }

    VkExtent3D extent = {
        region->image_extent.width,
        region->image_extent.height,
        region->image_extent.depth,
    };
    if (extent.width == 0 || extent.height == 0 || extent.depth == 0) {
        extent = gir_vulkan_mip_extent(&image->image, layers.mipLevel);
    }

    return (VkBufferImageCopy){
        .bufferOffset = buffer->offset + region->buffer_offset,
        .bufferRowLength = region->buffer_row_length,
        .bufferImageHeight = region->buffer_image_height,
        .imageSubresource = layers,
        .imageOffset = {region->image_offset.x, region->image_offset.y, region->image_offset.z},
        .imageExtent = extent,
    };
}

static void
gir_vulkan_cmd_copy_buffer_to_image(
    GirDriverFrame *frame, GirCommandList list, const GirBuffer *buffer, const GirImageView *image,
    const GirBufferImageCopy *region
) {
    const VkBufferImageCopy copy = gir_vulkan_buffer_image_copy(buffer, image, region);
    frame->context->fn.vkCmdCopyBufferToImage(
        gir_vulkan_command_buffer(frame, list),
        gir_vulkan_vk_buffer(buffer),
        gir_vulkan_vk_image(image),
        VK_IMAGE_LAYOUT_GENERAL,
        1,
        &copy
    );
}

static void
gir_vulkan_cmd_copy_image_to_buffer(
    GirDriverFrame *frame, GirCommandList list, const GirImageView *image, const GirBuffer *buffer,
    const GirBufferImageCopy *region
) {
    const VkBufferImageCopy copy = gir_vulkan_buffer_image_copy(buffer, image, region);
    frame->context->fn.vkCmdCopyImageToBuffer(
        gir_vulkan_command_buffer(frame, list),
        gir_vulkan_vk_image(image),
        VK_IMAGE_LAYOUT_GENERAL,
        gir_vulkan_vk_buffer(buffer),
        1,
        &copy
    );
}

static VkExtent3D
gir_vulkan_copy_extent(const GirImageView *src, const GirImageCopy *region) {
    if (region->extent.width != 0 && region->extent.height != 0 && region->extent.depth != 0) {
        return (VkExtent3D){region->extent.width, region->extent.height, region->extent.depth};
    }

    return gir_vulkan_mip_extent(&src->image, src->range.base_level + region->src_mip);
}

static void
gir_vulkan_cmd_copy_image(
    GirDriverFrame *frame, GirCommandList list, const GirImageView *src, const GirImageView *dst,
    const GirImageCopy *region
) {
    const u32 layers = region->layer_count ? region->layer_count : gir_vulkan_view_layers(src);
    const VkImageCopy copy = {
        .srcSubresource =
            gir_vulkan_view_layers_at(src, region->src_mip, region->src_layer, layers),
        .srcOffset = {region->src_offset.x, region->src_offset.y, region->src_offset.z},
        .dstSubresource =
            gir_vulkan_view_layers_at(dst, region->dst_mip, region->dst_layer, layers),
        .dstOffset = {region->dst_offset.x, region->dst_offset.y, region->dst_offset.z},
        .extent = gir_vulkan_copy_extent(src, region),
    };
    frame->context->fn.vkCmdCopyImage(
        gir_vulkan_command_buffer(frame, list),
        gir_vulkan_vk_image(src),
        VK_IMAGE_LAYOUT_GENERAL,
        gir_vulkan_vk_image(dst),
        VK_IMAGE_LAYOUT_GENERAL,
        1,
        &copy
    );
}

static void
gir_vulkan_cmd_resolve_image(
    GirDriverFrame *frame, GirCommandList list, const GirImageView *src, const GirImageView *dst,
    const GirImageCopy *region
) {
    const u32 layers = region->layer_count ? region->layer_count : gir_vulkan_view_layers(src);
    const VkImageResolve resolve = {
        .srcSubresource =
            gir_vulkan_view_layers_at(src, region->src_mip, region->src_layer, layers),
        .srcOffset = {region->src_offset.x, region->src_offset.y, region->src_offset.z},
        .dstSubresource =
            gir_vulkan_view_layers_at(dst, region->dst_mip, region->dst_layer, layers),
        .dstOffset = {region->dst_offset.x, region->dst_offset.y, region->dst_offset.z},
        .extent = gir_vulkan_copy_extent(src, region),
    };
    frame->context->fn.vkCmdResolveImage(
        gir_vulkan_command_buffer(frame, list),
        gir_vulkan_vk_image(src),
        VK_IMAGE_LAYOUT_GENERAL,
        gir_vulkan_vk_image(dst),
        VK_IMAGE_LAYOUT_GENERAL,
        1,
        &resolve
    );
}

static void
gir_vulkan_cmd_dispatch(GirDriverFrame *frame, GirCommandList list, u32 x, u32 y, u32 z) {
    frame->context->fn.vkCmdDispatch(gir_vulkan_command_buffer(frame, list), x, y, z);
}

static void
gir_vulkan_cmd_dispatch_indirect(
    GirDriverFrame *frame, GirCommandList list, const GirBuffer *buffer, u64 offset
) {
    frame->context->fn.vkCmdDispatchIndirect(
        gir_vulkan_command_buffer(frame, list),
        gir_vulkan_vk_buffer(buffer),
        buffer->offset + offset
    );
}

static u64
gir_vulkan_buffer_address(GirDriverFrame *frame, const GirBuffer *buffer) {
    GirVulkanContext *context = frame->context;
    if (!context->fn.vkGetBufferDeviceAddress) {
        gir_vulkan_fail(frame, GIR_ERROR_UNSUPPORTED);

        return 0;
    }

    const VkBufferDeviceAddressInfo info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,
        .buffer = gir_vulkan_vk_buffer(buffer),
    };

    return context->fn.vkGetBufferDeviceAddress(context->device, &info) + buffer->offset;
}

static VkQueue
gir_vulkan_list_queue(const GirDriverFrame *frame, GirCommandList list) {
    return frame->context->queues[frame->lists.data[list].queue].queue;
}

static void
gir_vulkan_cmd_begin_label(GirDriverFrame *frame, GirCommandList list, const char *name) {
    GirVulkanContext *context = frame->context;
    const VkCommandBuffer commands = gir_vulkan_command_buffer(frame, list);
    if (context->fn.vkCmdBeginDebugUtilsLabelEXT) {
        const VkDebugUtilsLabelEXT label = {
            .sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT,
            .pLabelName = name,
        };
        context->fn.vkCmdBeginDebugUtilsLabelEXT(commands, &label);
    }

    const GirVulkanProfiler *profiler = &context->profiler;
    if (profiler->begin_pass) {
        const VkQueue queue = gir_vulkan_list_queue(frame, list);
        profiler->begin_pass(profiler->user, queue, commands, name);
    }
}

static void
gir_vulkan_cmd_end_label(GirDriverFrame *frame, GirCommandList list) {
    GirVulkanContext *context = frame->context;
    const VkCommandBuffer commands = gir_vulkan_command_buffer(frame, list);
    const GirVulkanProfiler *profiler = &context->profiler;
    if (profiler->end_pass) {
        const VkQueue queue = gir_vulkan_list_queue(frame, list);
        profiler->end_pass(profiler->user, queue, commands);
    }

    if (context->fn.vkCmdEndDebugUtilsLabelEXT) {
        context->fn.vkCmdEndDebugUtilsLabelEXT(commands);
    }
}

static void
gir_vulkan_profiler_end_frame(const GirVulkanContext *context, GIR_BOOL is_submitted) {
    const GirVulkanProfiler *profiler = &context->profiler;
    if (profiler->end_frame) {
        profiler->end_frame(profiler->user, is_submitted);
    }
}

static GirResult
gir_vulkan_end_list(GirDriverFrame *frame, GirCommandList list) {
    GirVulkanList *recorded = &frame->lists.data[list];
    if (recorded->is_ended) {
        return GIR_SUCCESS;
    }

    recorded->is_ended = true;
    if (frame->context->fn.vkEndCommandBuffer(recorded->buffer) != VK_SUCCESS) {
        return GIR_ERROR_DRIVER;
    }

    return GIR_SUCCESS;
}

static VkSemaphoreSubmitInfo
gir_vulkan_semaphore_info(VkSemaphore semaphore, u64 value, GirAccess access) {
    return (VkSemaphoreSubmitInfo){
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = semaphore,
        .value = value,
        .stageMask = gir_vulkan_stages(access),
    };
}

typedef struct GirVulkanBatch GirVulkanBatch;
struct GirVulkanBatch {
    u32 waits_len;
    const VkSemaphoreSubmitInfo *waits;
    u32 lists_len;
    const VkCommandBufferSubmitInfo *lists;
    u32 signals_len;
    const VkSemaphoreSubmitInfo *signals;
};

// uses vkQueueSubmit2 when available, else vkQueueSubmit with chained timeline values
static VkResult
gir_vulkan_queue_submit(
    GirVulkanContext *context, Arena *arena, VkQueue queue, const GirVulkanBatch *batch,
    VkFence fence
) {
    if (context->features & GIR_VULKAN_FEATURE_SYNCHRONIZATION_2) {
        const VkSubmitInfo2 info = {
            .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
            .waitSemaphoreInfoCount = batch->waits_len,
            .pWaitSemaphoreInfos = batch->waits,
            .commandBufferInfoCount = batch->lists_len,
            .pCommandBufferInfos = batch->lists,
            .signalSemaphoreInfoCount = batch->signals_len,
            .pSignalSemaphoreInfos = batch->signals,
        };

        return context->fn.vkQueueSubmit2(queue, 1, &info, fence);
    }

    const u32 waits_len = batch->waits_len;
    VkSemaphore *waits = push_array(arena, VkSemaphore, GIR_MAX(waits_len, 1));
    u64 *wait_values = push_array(arena, u64, GIR_MAX(waits_len, 1));
    VkPipelineStageFlags *stages = push_array(arena, VkPipelineStageFlags, GIR_MAX(waits_len, 1));
    for (u32 i = 0; i < waits_len; i++) {
        waits[i] = batch->waits[i].semaphore;
        wait_values[i] = batch->waits[i].value;
        stages[i] =
            gir_vulkan_stages1(batch->waits[i].stageMask, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    }

    VkCommandBuffer *buffers = push_array(arena, VkCommandBuffer, GIR_MAX(batch->lists_len, 1));
    for (u32 i = 0; i < batch->lists_len; i++) {
        buffers[i] = batch->lists[i].commandBuffer;
    }

    const u32 signals_len = batch->signals_len;
    VkSemaphore *signals = push_array(arena, VkSemaphore, GIR_MAX(signals_len, 1));
    u64 *signal_values = push_array(arena, u64, GIR_MAX(signals_len, 1));
    for (u32 i = 0; i < signals_len; i++) {
        signals[i] = batch->signals[i].semaphore;
        signal_values[i] = batch->signals[i].value;
    }

    const VkTimelineSemaphoreSubmitInfo timeline = {
        .sType = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO,
        .waitSemaphoreValueCount = waits_len,
        .pWaitSemaphoreValues = wait_values,
        .signalSemaphoreValueCount = signals_len,
        .pSignalSemaphoreValues = signal_values,
    };
    const GIR_BOOL has_timelines = (context->features & GIR_VULKAN_FEATURE_TIMELINE_SEMAPHORE) != 0;
    const VkSubmitInfo info = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .pNext = has_timelines ? &timeline : GIR_NULLPTR,
        .waitSemaphoreCount = waits_len,
        .pWaitSemaphores = waits,
        .pWaitDstStageMask = stages,
        .commandBufferCount = batch->lists_len,
        .pCommandBuffers = buffers,
        .signalSemaphoreCount = signals_len,
        .pSignalSemaphores = signals,
    };

    return context->fn.vkQueueSubmit(queue, 1, &info, fence);
}

static GirResult
gir_vulkan_batch_lists(
    GirDriverFrame *frame, Arena *arena, const GirSubmit *submit, VkCommandBufferSubmitInfo **out
) {
    VkCommandBufferSubmitInfo *lists =
        push_array(arena, VkCommandBufferSubmitInfo, GIR_MAX(submit->command_lists_len, 1));
    for (u32 i = 0; i < submit->command_lists_len; i++) {
        const GirCommandList list = submit->command_lists[i];
        const GirResult ended = gir_vulkan_end_list(frame, list);
        if (ended != GIR_SUCCESS) {
            return ended;
        }

        lists[i] = (VkCommandBufferSubmitInfo){
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
            .commandBuffer = frame->lists.data[list].buffer,
        };
    }

    *out = lists;

    return GIR_SUCCESS;
}

static GirResult
gir_vulkan_check_submits(GirDriverFrame *frame, const GirSubmit *submits, u32 submits_len) {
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
            if (!gir_vulkan_find_acquire(frame, &submit->presents[i])) {
                return GIR_ERROR_INVALID_PROGRAM;
            }
        }
    }

    return GIR_SUCCESS;
}

// puts the waits on the images the submit acquired, which are always binary semaphores
static u32
gir_vulkan_put_acquire_waits(
    const GirDriverFrame *frame, const GirSubmit *submit, VkSemaphoreSubmitInfo *waits
) {
    for (u32 i = 0; i < submit->acquire_waits_len; i++) {
        const GirAcquireWait *wait = &submit->acquire_waits[i];
        const VkSemaphore semaphore = frame->acquires.data[wait->acquire].semaphore;
        waits[i] = gir_vulkan_semaphore_info(semaphore, 0, wait->access);
    }

    return submit->acquire_waits_len;
}

static u32
gir_vulkan_put_present_signals(const GirSubmit *submit, VkSemaphoreSubmitInfo *signals) {
    for (u32 i = 0; i < submit->presents_len; i++) {
        const GirPresent *present = &submit->presents[i];
        const GirVulkanSwapchain *swapchain = gir_vulkan_swapchain_of(&present->swapchain);
        signals[i] = gir_vulkan_semaphore_info(
            swapchain->presents[present->image_index],
            0,
            GIR_ACCESS_MEMORY_RW
        );
    }

    return submit->presents_len;
}

// once the submit's batch went out, its acquires are waited on and its images can be presented
static GirResult
gir_vulkan_submitted(GirDriverFrame *frame, VkQueue queue, const GirSubmit *submit) {
    for (u32 i = 0; i < submit->acquire_waits_len; i++) {
        frame->acquires.data[submit->acquire_waits[i].acquire].is_waited = true;
    }

    for (u32 i = 0; i < submit->presents_len; i++) {
        const GirResult result = gir_vulkan_present(frame, queue, &submit->presents[i]);
        if (result != GIR_SUCCESS) {
            return result;
        }
    }

    return GIR_SUCCESS;
}

// each queue's first submit waits on where the ring's other queues stood and on the frame's waits
// on its own queue submission order keeps them
static GirResult
gir_vulkan_submit_timelines(
    GirDriverFrame *frame, const GirSubmit *submits, u32 submits_len,
    const GirSyncPoint *frame_waits, u32 frame_waits_len
) {
    GirVulkanContext *context = frame->context;
    GirDriverRing *ring = frame->ring;
    u64 start[GIR_VULKAN_QUEUES] = {0};
    GIR_BOOL is_first[GIR_VULKAN_QUEUES] = {0};
    for (u32 i = 0; i < context->queues_len; i++) {
        start[i] = ring->reached[i];
        is_first[i] = true;
    }

    for (u32 i = 0; i < frame_waits_len; i++) {
        const GirSyncPoint *wait = &frame_waits[i];
        if (wait->value != 0) {
            start[wait->queue] = GIR_MAX(start[wait->queue], wait->value);
        }
    }

    u64 *values = push_array(frame->arena, u64, GIR_MAX(submits_len, 1));
    for (u32 s = 0; s < submits_len; s++) {
        const GirSubmit *submit = &submits[s];
        const u32 queue = context->domain_queues[gir_vulkan_domain_index(submit->domain)];
        GirVulkanQueueState *state = &context->queues[queue];
        Temp scratch = temp_begin(frame->arena);
        VkSemaphoreSubmitInfo *waits = push_array(
            scratch.arena,
            VkSemaphoreSubmitInfo,
            submit->waits_len + submit->acquire_waits_len + GIR_VULKAN_QUEUES
        );
        u32 waits_len = 0;
        for (u32 i = 0; i < submit->waits_len; i++) {
            const GirSubmitWait *wait = &submit->waits[i];
            const GirDomainFlag domain = submits[wait->submit].domain;
            waits[waits_len++] = gir_vulkan_semaphore_info(
                gir_vulkan_domain_queue(context, domain)->timeline,
                values[wait->submit],
                wait->access
            );
        }

        waits_len += gir_vulkan_put_acquire_waits(frame, submit, &waits[waits_len]);

        if (is_first[queue]) {
            is_first[queue] = false;
            for (u32 other = 0; other < context->queues_len; other++) {
                if (other != queue && start[other] != 0) {
                    waits[waits_len++] = gir_vulkan_semaphore_info(
                        context->queues[other].timeline,
                        start[other],
                        GIR_ACCESS_MEMORY_RW
                    );
                }
            }
        }

        VkCommandBufferSubmitInfo *lists;
        const GirResult ended = gir_vulkan_batch_lists(frame, scratch.arena, submit, &lists);
        if (ended != GIR_SUCCESS) {
            temp_end(scratch);

            return ended;
        }

        VkSemaphoreSubmitInfo *signals =
            push_array(scratch.arena, VkSemaphoreSubmitInfo, submit->presents_len + 1);
        signals[0] =
            gir_vulkan_semaphore_info(state->timeline, state->value + 1, GIR_ACCESS_MEMORY_RW);
        const GirVulkanBatch batch = {
            .waits_len = waits_len,
            .waits = waits,
            .lists_len = submit->command_lists_len,
            .lists = lists,
            .signals_len = 1 + gir_vulkan_put_present_signals(submit, &signals[1]),
            .signals = signals,
        };
        const VkResult result =
            gir_vulkan_queue_submit(context, scratch.arena, state->queue, &batch, VK_NULL_HANDLE);
        temp_end(scratch);
        if (result != VK_SUCCESS) {
            return gir_vulkan_wait_result(result);
        }

        state->value++;
        values[s] = state->value;
        frame->reached[queue] = state->value;
        ring->reached[queue] = state->value;
        const GirResult presented = gir_vulkan_submitted(frame, state->queue, submit);
        if (presented != GIR_SUCCESS) {
            return presented;
        }
    }

    return GIR_SUCCESS;
}

GirResult
gir_vulkan_frame_semaphore(GirDriverFrame *frame, VkSemaphore *semaphore) {
    if (frame->semaphores_used < frame->semaphores.len) {
        *semaphore = frame->semaphores.data[frame->semaphores_used++];

        return GIR_SUCCESS;
    }

    GirVulkanContext *context = frame->context;
    const VkSemaphoreCreateInfo info = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    const VkResult result =
        context->fn.vkCreateSemaphore(context->device, &info, GIR_NULLPTR, semaphore);
    if (result != VK_SUCCESS) {
        return gir_vulkan_result(result);
    }

    gir_array_push(frame->cache_arena, &frame->semaphores, *semaphore);
    frame->semaphores_used++;

    return GIR_SUCCESS;
}

static GirResult
gir_vulkan_frame_fence(GirDriverFrame *frame, u32 queue, VkFence *fence) {
    GirVulkanContext *context = frame->context;
    if (!frame->fences[queue]) {
        const VkFenceCreateInfo info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        const VkResult result =
            context->fn.vkCreateFence(context->device, &info, GIR_NULLPTR, &frame->fences[queue]);
        if (result != VK_SUCCESS) {
            frame->fences[queue] = VK_NULL_HANDLE;

            return gir_vulkan_result(result);
        }
    }

    *fence = frame->fences[queue];

    return GIR_SUCCESS;
}

// a failed submit may leave unwaited semaphores signaled, so idle the device and remake them
static void
gir_vulkan_abandon_submits(GirDriverFrame *frame) {
    GirVulkanContext *context = frame->context;
    context->fn.vkDeviceWaitIdle(context->device);
    gir_vulkan_destroy_semaphores(frame);
    for (u32 i = 0; i < context->queues_len; i++) {
        if (frame->fences[i]) {
            context->fn.vkResetFences(context->device, 1, &frame->fences[i]);
        }

        frame->is_fenced[i] = false;
    }
}

static VkSemaphoreSubmitInfo
gir_vulkan_binary_info(VkSemaphore semaphore, GirAccess access) {
    return gir_vulkan_semaphore_info(semaphore, 0, access);
}

// without timelines a later queue's work waits on a handoff signaled per other queue
// the last batch on each queue also signals the frame's fence
static GirResult
gir_vulkan_fence_queues(GirDriverFrame *frame, Arena *arena, const GIR_BOOL *is_used) {
    GirVulkanContext *context = frame->context;
    const u32 queues_len = context->queues_len;
    VkSemaphore handoffs[GIR_VULKAN_QUEUES][GIR_VULKAN_QUEUES] = {0};
    for (u32 from = 0; from < queues_len; from++) {
        if (!is_used[from]) {
            continue;
        }

        VkSemaphoreSubmitInfo signals[GIR_VULKAN_QUEUES];
        u32 signals_len = 0;
        for (u32 to = 0; to < queues_len; to++) {
            if (to == from) {
                continue;
            }

            const GirResult result = gir_vulkan_frame_semaphore(frame, &handoffs[from][to]);
            if (result != GIR_SUCCESS) {
                return result;
            }

            signals[signals_len++] =
                gir_vulkan_binary_info(handoffs[from][to], GIR_ACCESS_MEMORY_RW);
        }

        if (signals_len == 0) {
            continue;
        }

        const GirVulkanBatch batch = {.signals_len = signals_len, .signals = signals};
        const VkResult result = gir_vulkan_queue_submit(
            context,
            arena,
            context->queues[from].queue,
            &batch,
            VK_NULL_HANDLE
        );
        if (result != VK_SUCCESS) {
            return gir_vulkan_wait_result(result);
        }
    }

    for (u32 to = 0; to < queues_len; to++) {
        VkSemaphoreSubmitInfo waits[GIR_VULKAN_QUEUES];
        u32 waits_len = 0;
        for (u32 from = 0; from < queues_len; from++) {
            if (handoffs[from][to]) {
                waits[waits_len++] =
                    gir_vulkan_binary_info(handoffs[from][to], GIR_ACCESS_MEMORY_RW);
            }
        }

        if (!is_used[to] && waits_len == 0) {
            continue;
        }

        VkFence fence = VK_NULL_HANDLE;
        GirResult result = gir_vulkan_frame_fence(frame, to, &fence);
        if (result != GIR_SUCCESS) {
            return result;
        }

        const GirVulkanBatch batch = {.waits_len = waits_len, .waits = waits};
        const VkResult submitted =
            gir_vulkan_queue_submit(context, arena, context->queues[to].queue, &batch, fence);
        if (submitted != VK_SUCCESS) {
            return gir_vulkan_wait_result(submitted);
        }

        frame->is_fenced[to] = true;
        // the fence carries the queue's next value, so sync points work without timelines
        GirVulkanQueueState *state = &context->queues[to];
        state->value++;
        frame->reached[to] = state->value;
    }

    return GIR_SUCCESS;
}

// a binary semaphore is waited on once, so each wait gets its own from the submit it waits on
// is_used marks the queues the submits went to
static GirResult
gir_vulkan_submit_batches(
    GirDriverFrame *frame, Arena *arena, const GirSubmit *submits, u32 submits_len,
    GIR_BOOL *is_used
) {
    GirVulkanContext *context = frame->context;
    // the waits of submit s are at wait_starts[s] in the frame-wide order, so are their semaphores
    u32 *wait_starts = push_array(arena, u32, submits_len + 1);
    u32 *signal_starts = push_array(arena, u32, submits_len + 1);
    for (u32 s = 0; s < submits_len; s++) {
        wait_starts[s + 1] = wait_starts[s] + submits[s].waits_len;
        for (u32 i = 0; i < submits[s].waits_len; i++) {
            signal_starts[submits[s].waits[i].submit + 1]++;
        }
    }

    for (u32 s = 0; s < submits_len; s++) {
        signal_starts[s + 1] += signal_starts[s];
    }

    const u32 waits_len = wait_starts[submits_len];
    VkSemaphore *semaphores = push_array(arena, VkSemaphore, GIR_MAX(waits_len, 1));
    VkSemaphoreSubmitInfo *signals =
        push_array(arena, VkSemaphoreSubmitInfo, GIR_MAX(waits_len, 1));
    u32 *signals_len = push_array(arena, u32, GIR_MAX(submits_len, 1));
    for (u32 s = 0; s < submits_len; s++) {
        for (u32 i = 0; i < submits[s].waits_len; i++) {
            VkSemaphore *semaphore = &semaphores[wait_starts[s] + i];
            const GirResult result = gir_vulkan_frame_semaphore(frame, semaphore);
            if (result != GIR_SUCCESS) {
                return result;
            }

            const u32 signaler = submits[s].waits[i].submit;
            signals[signal_starts[signaler] + signals_len[signaler]++] =
                gir_vulkan_binary_info(*semaphore, GIR_ACCESS_MEMORY_RW);
        }
    }

    for (u32 s = 0; s < submits_len; s++) {
        const GirSubmit *submit = &submits[s];
        const u32 queue = context->domain_queues[gir_vulkan_domain_index(submit->domain)];
        VkSemaphoreSubmitInfo *waits = push_array(
            arena,
            VkSemaphoreSubmitInfo,
            GIR_MAX(submit->waits_len + submit->acquire_waits_len, 1)
        );
        for (u32 i = 0; i < submit->waits_len; i++) {
            waits[i] =
                gir_vulkan_binary_info(semaphores[wait_starts[s] + i], submit->waits[i].access);
        }

        const u32 submit_waits_len =
            submit->waits_len +
            gir_vulkan_put_acquire_waits(frame, submit, &waits[submit->waits_len]);
        VkSemaphoreSubmitInfo *submit_signals = push_array(
            arena,
            VkSemaphoreSubmitInfo,
            GIR_MAX(signals_len[s] + submit->presents_len, 1)
        );
        for (u32 i = 0; i < signals_len[s]; i++) {
            submit_signals[i] = signals[signal_starts[s] + i];
        }

        const u32 submit_signals_len =
            signals_len[s] +
            gir_vulkan_put_present_signals(submit, &submit_signals[signals_len[s]]);
        VkCommandBufferSubmitInfo *lists;
        const GirResult ended = gir_vulkan_batch_lists(frame, arena, submit, &lists);
        if (ended != GIR_SUCCESS) {
            return ended;
        }

        const GirVulkanBatch batch = {
            .waits_len = submit_waits_len,
            .waits = waits,
            .lists_len = submit->command_lists_len,
            .lists = lists,
            .signals_len = submit_signals_len,
            .signals = submit_signals,
        };
        const VkQueue vk_queue = context->queues[queue].queue;
        const VkResult result =
            gir_vulkan_queue_submit(context, arena, vk_queue, &batch, VK_NULL_HANDLE);
        if (result != VK_SUCCESS) {
            return gir_vulkan_wait_result(result);
        }

        is_used[queue] = true;
        const GirResult presented = gir_vulkan_submitted(frame, vk_queue, submit);
        if (presented != GIR_SUCCESS) {
            return presented;
        }
    }

    return GIR_SUCCESS;
}

static GirResult
gir_vulkan_submit_binary(
    GirDriverFrame *frame, Arena *arena, const GirSubmit *submits, u32 submits_len
) {
    GIR_BOOL is_used[GIR_VULKAN_QUEUES] = {0};
    const GirResult result = gir_vulkan_submit_batches(frame, arena, submits, submits_len, is_used);
    if (result != GIR_SUCCESS) {
        return result;
    }

    return gir_vulkan_fence_queues(frame, arena, is_used);
}

// an image acquired and never presented stays acquired, so a failed frame presents it anyway
// nothing reports a failure here since the frame failed already
static void
gir_vulkan_present_unpresented(GirDriverFrame *frame) {
    GirVulkanContext *context = frame->context;
    u32 len = 0;
    for (u32 i = 0; i < frame->acquires.len; i++) {
        len += frame->acquires.data[i].is_presented ? 0 : 1;
    }

    GirCommandList list;
    if (len == 0 || gir_vulkan_begin_commands(frame, GIR_DOMAIN_GRAPHICS, &list) != GIR_SUCCESS) {
        return;
    }

    Arena *arena = frame->arena;
    GirDriverBarrier *barriers = push_array(arena, GirDriverBarrier, len);
    GirAcquireWait *waits = push_array(arena, GirAcquireWait, len);
    GirPresent *presents = push_array(arena, GirPresent, len);
    u32 waits_len = 0;
    u32 presents_len = 0;
    for (u32 i = 0; i < frame->acquires.len; i++) {
        const GirVulkanAcquire *acquire = &frame->acquires.data[i];
        if (acquire->is_presented) {
            continue;
        }

        if (!acquire->is_waited) {
            waits[waits_len++] = (GirAcquireWait){.acquire = i, .access = GIR_ACCESS_PRESENT};
        }

        barriers[presents_len] = (GirDriverBarrier){
            .target = GIR_BARRIER_TARGET_IMAGE,
            .image = gir_vulkan_presentable(acquire->swapchain, acquire->image_index),
            .src_access = GIR_ACCESS_NONE,
            .dst_access = GIR_ACCESS_PRESENT,
            .is_discard = true,
        };
        presents[presents_len++] = (GirPresent){
            .swapchain = gir_vulkan_swapchain_external(acquire->swapchain),
            .image_index = acquire->image_index,
        };
    }

    gir_vulkan_cmd_barriers(frame, list, barriers, presents_len);
    const GirSubmit submit = {
        .domain = GIR_DOMAIN_GRAPHICS,
        .command_lists_len = 1,
        .command_lists = &list,
        .acquire_waits_len = waits_len,
        .acquire_waits = waits,
        .presents_len = presents_len,
        .presents = presents,
    };
    if (context->features & GIR_VULKAN_FEATURE_TIMELINE_SEMAPHORE) {
        gir_vulkan_submit_timelines(frame, &submit, 1, GIR_NULLPTR, 0);

        return;
    }

    // a submit that failed part way may have fenced some queues, so the device goes idle after this
    GIR_BOOL is_fenced = false;
    for (u32 i = 0; i < context->queues_len; i++) {
        is_fenced |= frame->is_fenced[i];
    }

    if (is_fenced) {
        GIR_BOOL is_used[GIR_VULKAN_QUEUES] = {0};
        gir_vulkan_submit_batches(frame, arena, &submit, 1, is_used);
    } else {
        gir_vulkan_submit_binary(frame, arena, &submit, 1);
    }
}

// a point this driver never gave
static GirResult
gir_vulkan_check_waits(const GirVulkanContext *context, const GirSyncPoint *waits, u32 waits_len) {
    for (u32 i = 0; i < waits_len; i++) {
        const GirSyncPoint *wait = &waits[i];
        if (wait->value != 0 && (wait->queue >= context->queues_len ||
                                 wait->value > context->queues[wait->queue].value)) {
            return GIR_ERROR_DRIVER;
        }
    }

    return GIR_SUCCESS;
}

// without timelines every frame hands off to every queue, so the waits are met already
static GirResult
gir_vulkan_submit_work(
    GirDriverFrame *frame, const GirSubmit *submits, u32 submits_len, const GirSyncPoint *waits,
    u32 waits_len, GirSyncPoint *sync_point
) {
    GirVulkanContext *context = frame->context;
    frame->is_recording = false;
    *sync_point = (GirSyncPoint){0};
    GirResult result = frame->result;
    if (result == GIR_SUCCESS) {
        result = gir_vulkan_check_submits(frame, submits, submits_len);
    }

    if (result == GIR_SUCCESS) {
        result = gir_vulkan_check_waits(context, waits, waits_len);
    }

    if (result != GIR_SUCCESS) {
        gir_vulkan_present_unpresented(frame);

        return result;
    }

    const GIR_BOOL has_timelines = (context->features & GIR_VULKAN_FEATURE_TIMELINE_SEMAPHORE) != 0;
    if (has_timelines) {
        result = gir_vulkan_submit_timelines(frame, submits, submits_len, waits, waits_len);
    } else {
        result = gir_vulkan_submit_binary(frame, frame->arena, submits, submits_len);
    }

    if (result != GIR_SUCCESS) {
        gir_vulkan_present_unpresented(frame);
        if (!has_timelines) {
            gir_vulkan_abandon_submits(frame);
        }

        return result;
    }

    // the work went out, so a failed present still leaves a point to wait on
    if (submits_len != 0) {
        const GirDomainFlag last = submits[submits_len - 1].domain;
        const u32 queue = context->domain_queues[gir_vulkan_domain_index(last)];
        *sync_point = (GirSyncPoint){.queue = queue, .value = frame->reached[queue]};
    }

    if (frame->present_result != GIR_SUCCESS) {
        return frame->present_result;
    }

    return frame->is_suboptimal ? GIR_SUBOPTIMAL : GIR_SUCCESS;
}

static GirResult
gir_vulkan_submit_frame(
    GirDriverFrame *frame, const GirSubmit *submits, u32 submits_len, const GirSyncPoint *waits,
    u32 waits_len, GirSyncPoint *sync_point
) {
    const GirResult result =
        gir_vulkan_submit_work(frame, submits, submits_len, waits, waits_len, sync_point);
    // set when the work went out, even if something after it failed, such as a present
    gir_vulkan_profiler_end_frame(frame->context, sync_point->value != 0);
    gir_vulkan_close_frame(frame);
    gir_vulkan_reap(frame->context, false);

    return result;
}

static void
gir_vulkan_abort_frame(GirDriverFrame *frame) {
    frame->is_recording = false;
    gir_vulkan_profiler_end_frame(frame->context, false);
    gir_vulkan_present_unpresented(frame);
    gir_vulkan_close_frame(frame);
}

void
gir_vulkan_driver_ops(GirDriver *driver) {
    driver->create_ring = gir_vulkan_create_ring;
    driver->destroy_ring = gir_vulkan_destroy_ring;
    driver->begin_frame = gir_vulkan_begin_frame;
    driver->submit_frame = gir_vulkan_submit_frame;
    driver->abort_frame = gir_vulkan_abort_frame;
    driver->wait = gir_vulkan_wait;
    driver->last_sync_point = gir_vulkan_last_sync_point;
    driver->create_buffer = gir_vulkan_frame_create_buffer;
    driver->create_image = gir_vulkan_frame_create_image;
    driver->acquire_next_image = gir_vulkan_acquire_next_image;
    driver->swapchain_image = gir_vulkan_swapchain_image;
    driver->create_query_pool = gir_vulkan_create_query_pool;
    driver->begin_commands = gir_vulkan_begin_commands;
    driver->cmd_barriers = gir_vulkan_cmd_barriers;
    driver->cmd_clear_image = gir_vulkan_cmd_clear_image;
    driver->cmd_blit_image = gir_vulkan_cmd_blit_image;
    driver->cmd_copy_buffer = gir_vulkan_cmd_copy_buffer;
    driver->cmd_fill_buffer = gir_vulkan_cmd_fill_buffer;
    driver->cmd_update_buffer = gir_vulkan_cmd_update_buffer;
    driver->cmd_copy_buffer_to_image = gir_vulkan_cmd_copy_buffer_to_image;
    driver->cmd_copy_image_to_buffer = gir_vulkan_cmd_copy_image_to_buffer;
    driver->cmd_copy_image = gir_vulkan_cmd_copy_image;
    driver->cmd_resolve_image = gir_vulkan_cmd_resolve_image;
    driver->local_size = gir_vulkan_local_size;
    driver->buffer_address = gir_vulkan_buffer_address;
    driver->cmd_begin_label = gir_vulkan_cmd_begin_label;
    driver->cmd_end_label = gir_vulkan_cmd_end_label;
    driver->cmd_bind_graphics_pipeline = gir_vulkan_cmd_bind_graphics_pipeline;
    driver->cmd_bind_pipeline = gir_vulkan_cmd_bind_pipeline;
    driver->cmd_set_descriptors = gir_vulkan_cmd_set_descriptors;
    driver->cmd_push_constants = gir_vulkan_cmd_push_constants;
    driver->cmd_dispatch = gir_vulkan_cmd_dispatch;
    driver->cmd_dispatch_indirect = gir_vulkan_cmd_dispatch_indirect;
    driver->cmd_trace_rays = gir_vulkan_cmd_trace_rays;
    driver->cmd_build_acceleration_structure = gir_vulkan_cmd_build_acceleration_structure;
    driver->cmd_write_acceleration_structure_properties =
        gir_vulkan_cmd_write_acceleration_structure_properties;
    driver->cmd_copy_acceleration_structure = gir_vulkan_cmd_copy_acceleration_structure;
}
