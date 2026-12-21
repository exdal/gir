#include "gir_vulkan.h"

#include <stdint.h>

GirVulkanSwapchain *
gir_vulkan_swapchain_of(const GirExternalSwapchain *swapchain) {
    return (GirVulkanSwapchain *)(uintptr_t)swapchain->driver_data;
}

GirExternalSwapchain
gir_vulkan_swapchain_external(const GirVulkanSwapchain *swapchain) {
    return (GirExternalSwapchain){
        .handle = (u64)(uintptr_t)swapchain->swapchain,
        .driver_data = (u64)(uintptr_t)swapchain,
    };
}

// no frame may still use it
static void
gir_vulkan_free_swapchain(GirVulkanContext *context, GirVulkanSwapchain *swapchain) {
    gir_mutex_lock(context->mutex);
    for (GirVulkanSwapchain **link = &context->swapchains; *link; link = &(*link)->next) {
        if (*link == swapchain) {
            *link = swapchain->next;
            break;
        }
    }

    gir_mutex_unlock(context->mutex);
    for (u32 i = 0; i < swapchain->images_len; i++) {
        gir_vulkan_destroy_views(context, &swapchain->views[i]);
    }

    for (u32 i = 0; i < swapchain->images_len; i++) {
        if (swapchain->presents[i]) {
            context->fn.vkDestroySemaphore(context->device, swapchain->presents[i], GIR_NULLPTR);
        }
    }

    arena_release(swapchain->arena);
}

GirResult
gir_vulkan_import_swapchain(
    GirVulkanContext *context, const GirVulkanSwapchainInfo *info, GirExternalSwapchain *out
) {
    const GirVulkanFunctions *fn = &context->fn;
    if (!fn->vkGetSwapchainImagesKHR || !fn->vkAcquireNextImageKHR || !fn->vkQueuePresentKHR) {
        return GIR_ERROR_UNSUPPORTED;
    }

    u32 images_len = 0;
    VkResult result =
        fn->vkGetSwapchainImagesKHR(context->device, info->swapchain, &images_len, GIR_NULLPTR);
    if (result != VK_SUCCESS) {
        return gir_vulkan_result(result);
    }

    Arena *arena = ARENA_ALLOC();
    GirVulkanSwapchain *swapchain = push_array(arena, GirVulkanSwapchain, 1);
    *swapchain = (GirVulkanSwapchain){
        .arena = arena,
        .swapchain = info->swapchain,
        .format = info->format,
        .extent = info->extent,
        .layer_count = GIR_MAX(info->layer_count, 1),
        .usage = info->usage,
        .images_len = images_len,
        .images = push_array(arena, VkImage, GIR_MAX(images_len, 1)),
        .presents = push_array(arena, VkSemaphore, GIR_MAX(images_len, 1)),
        .views = push_array(arena, GirVulkanViewNode *, GIR_MAX(images_len, 1)),
    };
    result = fn->vkGetSwapchainImagesKHR(
        context->device,
        info->swapchain,
        &swapchain->images_len,
        swapchain->images
    );
    const VkSemaphoreCreateInfo semaphore = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    for (u32 i = 0; result == VK_SUCCESS && i < swapchain->images_len; i++) {
        result =
            fn->vkCreateSemaphore(context->device, &semaphore, GIR_NULLPTR, &swapchain->presents[i]);
    }

    if (result != VK_SUCCESS) {
        gir_vulkan_free_swapchain(context, swapchain);

        return gir_vulkan_result(result);
    }

    // listed so its images keep their views
    gir_mutex_lock(context->mutex);
    swapchain->next = context->swapchains;
    context->swapchains = swapchain;
    gir_mutex_unlock(context->mutex);
    *out = gir_vulkan_swapchain_external(swapchain);

    return GIR_SUCCESS;
}

void
gir_vulkan_release_swapchain(GirVulkanContext *context, const GirExternalSwapchain *external) {
    GirVulkanSwapchain *swapchain = gir_vulkan_swapchain_of(external);
    if (!swapchain) {
        return;
    }

    gir_vulkan_wait_idle(context);
    gir_vulkan_free_swapchain(context, swapchain);
}

GirImageView
gir_vulkan_presentable(const GirVulkanSwapchain *swapchain, u32 image_index) {
    const GirImageViewType view_type =
        swapchain->layer_count > 1 ? GIR_IMAGE_VIEW_TYPE_2D_ARRAY : GIR_IMAGE_VIEW_TYPE_2D;
    const GirImageInfo info = {
        .extent = {swapchain->extent.width, swapchain->extent.height, 1},
        .format = swapchain->format,
        .usage = swapchain->usage,
        .image_type = GIR_IMAGE_TYPE_2D,
        .view_type = view_type,
        .mip_levels = 1,
        .array_layers = swapchain->layer_count,
        .samples = GIR_SAMPLES_1,
    };

    return (GirImageView){
        .image = gir_vulkan_image(swapchain->images[image_index], &info),
        .range = {.level_count = 1, .layer_count = swapchain->layer_count},
        .format = swapchain->format,
        .view_type = view_type,
    };
}

GirVulkanAcquire *
gir_vulkan_find_acquire(GirDriverFrame *frame, const GirPresent *present) {
    const GirVulkanSwapchain *swapchain = gir_vulkan_swapchain_of(&present->swapchain);
    for (u32 i = 0; i < frame->acquires.len; i++) {
        GirVulkanAcquire *acquire = &frame->acquires.data[i];
        if (acquire->swapchain == swapchain && acquire->image_index == present->image_index &&
            !acquire->is_presented) {
            return acquire;
        }
    }

    return GIR_NULLPTR;
}

// a suboptimal acquire still holds an image, so it succeeds and the frame reports it later
GirResult
gir_vulkan_acquire_next_image(
    GirDriverFrame *frame, const GirExternalSwapchain *external, u32 *image_index
) {
    GirVulkanContext *context = frame->context;
    GirVulkanSwapchain *swapchain = gir_vulkan_swapchain_of(external);
    if (!swapchain) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    VkSemaphore semaphore;
    const GirResult made = gir_vulkan_frame_semaphore(frame, &semaphore);
    if (made != GIR_SUCCESS) {
        return made;
    }

    u32 index;
    const VkResult result = context->fn.vkAcquireNextImageKHR(
        context->device,
        swapchain->swapchain,
        UINT64_MAX,
        semaphore,
        VK_NULL_HANDLE,
        &index
    );
    switch (result) {
    case VK_SUCCESS: break;
    case VK_SUBOPTIMAL_KHR: frame->is_suboptimal = true; break;
    case VK_ERROR_OUT_OF_DATE_KHR: return GIR_ERROR_OUT_OF_DATE;
    default: return gir_vulkan_result(result);
    }

    const GirVulkanAcquire acquire = {
        .swapchain = swapchain,
        .image_index = index,
        .semaphore = semaphore,
    };
    gir_array_push(frame->arena, &frame->acquires, acquire);
    *image_index = index;

    return GIR_SUCCESS;
}

GirResult
gir_vulkan_swapchain_image(
    GirDriverFrame *frame, const GirExternalSwapchain *external, u32 image_index, GirImage *image
) {
    (void)frame;
    const GirVulkanSwapchain *swapchain = gir_vulkan_swapchain_of(external);
    if (!swapchain || image_index >= swapchain->images_len) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    *image = gir_vulkan_presentable(swapchain, image_index).image;

    return GIR_SUCCESS;
}

// the semaphore is waited on even when out of date, so only a lost device fails the submits
GirResult
gir_vulkan_present(GirDriverFrame *frame, VkQueue queue, const GirPresent *present) {
    GirVulkanContext *context = frame->context;
    GirVulkanSwapchain *swapchain = gir_vulkan_swapchain_of(&present->swapchain);
    GirVulkanAcquire *acquire = gir_vulkan_find_acquire(frame, present);
    if (!acquire) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    acquire->is_presented = true;
    const VkPresentInfoKHR info = {
        .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
        .waitSemaphoreCount = 1,
        .pWaitSemaphores = &swapchain->presents[present->image_index],
        .swapchainCount = 1,
        .pSwapchains = &swapchain->swapchain,
        .pImageIndices = &present->image_index,
    };
    const VkResult result = context->fn.vkQueuePresentKHR(queue, &info);
    GirResult failed = GIR_SUCCESS;
    switch (result) {
    case VK_SUCCESS: break;
    case VK_SUBOPTIMAL_KHR: frame->is_suboptimal = true; break;
    case VK_ERROR_OUT_OF_DATE_KHR: failed = GIR_ERROR_OUT_OF_DATE; break;
    case VK_ERROR_DEVICE_LOST: return GIR_ERROR_DEVICE_LOST;
    default: failed = gir_vulkan_result(result);
    }

    if (frame->present_result == GIR_SUCCESS) {
        frame->present_result = failed;
    }

    return GIR_SUCCESS;
}
