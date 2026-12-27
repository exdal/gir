#include "drivers/vulkan/gir_vulkan.h"

#define GIR_VK_INSTANCE(fn, get, instance, name) ((fn)->name = (PFN_##name)(get)((instance), #name))
#define GIR_VK_DEVICE(fn, device, name)                                                            \
    ((fn)->name = (PFN_##name)(fn)->vkGetDeviceProcAddr((device), #name))
// the core name first, then the extension's, which shares its signature
#define GIR_VK_DEVICE_OR(fn, device, name, alias)                                                  \
    (GIR_VK_DEVICE(fn, device, name),                                                              \
     (fn)->name =                                                                                  \
         (fn)->name ? (fn)->name : (PFN_##name)(fn)->vkGetDeviceProcAddr((device), #alias))

// commands of a newer Vulkan or an extension
// those of a given feature must be there but the count draws may be missing
static GIR_BOOL
gir_vulkan_load_features(GirVulkanContext *context) {
    GirVulkanFunctions *fn = &context->fn;
    const VkDevice device = context->device;
    const GirVulkanFeature features = context->features;
    if (features & GIR_VULKAN_FEATURE_SYNCHRONIZATION_2) {
        GIR_VK_DEVICE_OR(fn, device, vkQueueSubmit2, vkQueueSubmit2KHR);
        GIR_VK_DEVICE_OR(fn, device, vkCmdPipelineBarrier2, vkCmdPipelineBarrier2KHR);
        if (!fn->vkQueueSubmit2 || !fn->vkCmdPipelineBarrier2) {
            return false;
        }
    }

    if (features & GIR_VULKAN_FEATURE_RENDER_PASS_2) {
        GIR_VK_DEVICE_OR(fn, device, vkCreateRenderPass2, vkCreateRenderPass2KHR);
        GIR_VK_DEVICE_OR(fn, device, vkCmdBeginRenderPass2, vkCmdBeginRenderPass2KHR);
        GIR_VK_DEVICE_OR(fn, device, vkCmdEndRenderPass2, vkCmdEndRenderPass2KHR);
        if (!fn->vkCreateRenderPass2 || !fn->vkCmdBeginRenderPass2 || !fn->vkCmdEndRenderPass2) {
            return false;
        }
    }

    if (features & GIR_VULKAN_FEATURE_TIMELINE_SEMAPHORE) {
        GIR_VK_DEVICE_OR(fn, device, vkWaitSemaphores, vkWaitSemaphoresKHR);
        GIR_VK_DEVICE_OR(fn, device, vkGetSemaphoreCounterValue, vkGetSemaphoreCounterValueKHR);
        if (!fn->vkWaitSemaphores || !fn->vkGetSemaphoreCounterValue) {
            return false;
        }
    }

    if (context->execution_model & GIR_EXECUTION_MODEL_DYNAMIC_RENDERING) {
        GIR_VK_DEVICE_OR(fn, device, vkCmdBeginRendering, vkCmdBeginRenderingKHR);
        GIR_VK_DEVICE_OR(fn, device, vkCmdEndRendering, vkCmdEndRenderingKHR);
        if (!fn->vkCmdBeginRendering || !fn->vkCmdEndRendering) {
            return false;
        }
    }

    if (features & GIR_VULKAN_FEATURE_BUFFER_DEVICE_ADDRESS) {
        GIR_VK_DEVICE_OR(fn, device, vkGetBufferDeviceAddress, vkGetBufferDeviceAddressKHR);
        if (!fn->vkGetBufferDeviceAddress) {
            return false;
        }
    }

    if (features & GIR_VULKAN_FEATURE_ACCELERATION_STRUCTURE) {
        GIR_VK_DEVICE(fn, device, vkCmdBuildAccelerationStructuresKHR);
        GIR_VK_DEVICE(fn, device, vkCmdCopyAccelerationStructureKHR);
        GIR_VK_DEVICE(fn, device, vkCmdWriteAccelerationStructuresPropertiesKHR);
        if (!fn->vkCmdBuildAccelerationStructuresKHR || !fn->vkCmdCopyAccelerationStructureKHR ||
            !fn->vkCmdWriteAccelerationStructuresPropertiesKHR) {
            return false;
        }
    }

    if (features & GIR_VULKAN_FEATURE_RAY_TRACING_PIPELINE) {
        GIR_VK_DEVICE(fn, device, vkCreateRayTracingPipelinesKHR);
        GIR_VK_DEVICE(fn, device, vkGetRayTracingShaderGroupHandlesKHR);
        GIR_VK_DEVICE(fn, device, vkCmdTraceRaysKHR);
        if (!fn->vkCreateRayTracingPipelinesKHR || !fn->vkGetRayTracingShaderGroupHandlesKHR ||
            !fn->vkCmdTraceRaysKHR) {
            return false;
        }
    }

    if (features & GIR_VULKAN_FEATURE_MESH_SHADER) {
        GIR_VK_DEVICE(fn, device, vkCmdDrawMeshTasksEXT);
        GIR_VK_DEVICE(fn, device, vkCmdDrawMeshTasksIndirectEXT);
        GIR_VK_DEVICE(fn, device, vkCmdDrawMeshTasksIndirectCountEXT);
        if (!fn->vkCmdDrawMeshTasksEXT || !fn->vkCmdDrawMeshTasksIndirectEXT) {
            return false;
        }
    }

    GIR_VK_DEVICE_OR(fn, device, vkCmdDrawIndirectCount, vkCmdDrawIndirectCountKHR);
    GIR_VK_DEVICE_OR(fn, device, vkCmdDrawIndexedIndirectCount, vkCmdDrawIndexedIndirectCountKHR);

    return true;
}

static GIR_BOOL
gir_vulkan_load(GirVulkanContext *context, PFN_vkGetInstanceProcAddr get) {
    GirVulkanFunctions *fn = &context->fn;
    const VkInstance instance = context->instance;
    const VkDevice device = context->device;
    GIR_VK_INSTANCE(fn, get, instance, vkGetDeviceProcAddr);
    GIR_VK_INSTANCE(fn, get, instance, vkGetPhysicalDeviceProperties2);
    GIR_VK_INSTANCE(fn, get, instance, vkGetPhysicalDeviceMemoryProperties);
    GIR_VK_INSTANCE(fn, get, instance, vkGetPhysicalDeviceFormatProperties);
    GIR_VK_INSTANCE(fn, get, instance, vkGetPhysicalDeviceQueueFamilyProperties);
    if (!fn->vkGetDeviceProcAddr) {
        return false;
    }

    GIR_VK_DEVICE(fn, device, vkDeviceWaitIdle);
    GIR_VK_DEVICE(fn, device, vkCreateSemaphore);
    GIR_VK_DEVICE(fn, device, vkDestroySemaphore);
    GIR_VK_DEVICE(fn, device, vkCreateFence);
    GIR_VK_DEVICE(fn, device, vkDestroyFence);
    GIR_VK_DEVICE(fn, device, vkWaitForFences);
    GIR_VK_DEVICE(fn, device, vkResetFences);
    GIR_VK_DEVICE(fn, device, vkGetFenceStatus);
    GIR_VK_DEVICE(fn, device, vkGetSwapchainImagesKHR);
    GIR_VK_DEVICE(fn, device, vkAcquireNextImageKHR);
    GIR_VK_DEVICE(fn, device, vkQueuePresentKHR);
    GIR_VK_DEVICE(fn, device, vkQueueSubmit);
    GIR_VK_DEVICE(fn, device, vkCreateCommandPool);
    GIR_VK_DEVICE(fn, device, vkDestroyCommandPool);
    GIR_VK_DEVICE(fn, device, vkResetCommandPool);
    GIR_VK_DEVICE(fn, device, vkAllocateCommandBuffers);
    GIR_VK_DEVICE(fn, device, vkBeginCommandBuffer);
    GIR_VK_DEVICE(fn, device, vkEndCommandBuffer);
    GIR_VK_DEVICE(fn, device, vkCreateBuffer);
    GIR_VK_DEVICE(fn, device, vkDestroyBuffer);
    GIR_VK_DEVICE(fn, device, vkCreateImage);
    GIR_VK_DEVICE(fn, device, vkDestroyImage);
    GIR_VK_DEVICE(fn, device, vkGetBufferMemoryRequirements);
    GIR_VK_DEVICE(fn, device, vkGetImageMemoryRequirements);
    GIR_VK_DEVICE(fn, device, vkAllocateMemory);
    GIR_VK_DEVICE(fn, device, vkFreeMemory);
    GIR_VK_DEVICE(fn, device, vkMapMemory);
    GIR_VK_DEVICE(fn, device, vkBindBufferMemory);
    GIR_VK_DEVICE(fn, device, vkBindImageMemory);
    GIR_VK_DEVICE(fn, device, vkCmdPipelineBarrier);
    GIR_VK_DEVICE(fn, device, vkCmdCopyBuffer);
    GIR_VK_DEVICE(fn, device, vkCmdFillBuffer);
    GIR_VK_DEVICE(fn, device, vkCmdUpdateBuffer);
    GIR_VK_DEVICE(fn, device, vkCmdCopyImage);
    GIR_VK_DEVICE(fn, device, vkCmdBlitImage);
    GIR_VK_DEVICE(fn, device, vkCmdResolveImage);
    GIR_VK_DEVICE(fn, device, vkCmdCopyBufferToImage);
    GIR_VK_DEVICE(fn, device, vkCmdCopyImageToBuffer);
    GIR_VK_DEVICE(fn, device, vkCmdClearColorImage);
    GIR_VK_DEVICE(fn, device, vkCmdClearDepthStencilImage);
    GIR_VK_DEVICE(fn, device, vkCreateQueryPool);
    GIR_VK_DEVICE(fn, device, vkDestroyQueryPool);
    GIR_VK_DEVICE(fn, device, vkCmdResetQueryPool);
    GIR_VK_DEVICE(fn, device, vkCreateShaderModule);
    GIR_VK_DEVICE(fn, device, vkDestroyShaderModule);
    GIR_VK_DEVICE(fn, device, vkCreateDescriptorSetLayout);
    GIR_VK_DEVICE(fn, device, vkDestroyDescriptorSetLayout);
    GIR_VK_DEVICE(fn, device, vkCreatePipelineLayout);
    GIR_VK_DEVICE(fn, device, vkDestroyPipelineLayout);
    GIR_VK_DEVICE(fn, device, vkCreateComputePipelines);
    GIR_VK_DEVICE(fn, device, vkDestroyPipeline);
    GIR_VK_DEVICE(fn, device, vkCreateDescriptorPool);
    GIR_VK_DEVICE(fn, device, vkDestroyDescriptorPool);
    GIR_VK_DEVICE(fn, device, vkResetDescriptorPool);
    GIR_VK_DEVICE(fn, device, vkAllocateDescriptorSets);
    GIR_VK_DEVICE(fn, device, vkUpdateDescriptorSets);
    GIR_VK_DEVICE(fn, device, vkCreateImageView);
    GIR_VK_DEVICE(fn, device, vkDestroyImageView);
    GIR_VK_DEVICE(fn, device, vkCmdBindPipeline);
    GIR_VK_DEVICE(fn, device, vkCmdBindDescriptorSets);
    GIR_VK_DEVICE(fn, device, vkCmdPushConstants);
    GIR_VK_DEVICE(fn, device, vkCmdDispatch);
    GIR_VK_DEVICE(fn, device, vkCmdDispatchIndirect);
    GIR_VK_DEVICE(fn, device, vkCreateGraphicsPipelines);
    GIR_VK_DEVICE(fn, device, vkCreateRenderPass);
    GIR_VK_DEVICE(fn, device, vkDestroyRenderPass);
    GIR_VK_DEVICE(fn, device, vkCreateFramebuffer);
    GIR_VK_DEVICE(fn, device, vkDestroyFramebuffer);
    GIR_VK_DEVICE(fn, device, vkCmdBeginRenderPass);
    GIR_VK_DEVICE(fn, device, vkCmdEndRenderPass);
    GIR_VK_DEVICE(fn, device, vkCmdSetViewport);
    GIR_VK_DEVICE(fn, device, vkCmdSetScissor);
    GIR_VK_DEVICE(fn, device, vkCmdSetDepthBias);
    GIR_VK_DEVICE(fn, device, vkCmdBindVertexBuffers);
    GIR_VK_DEVICE(fn, device, vkCmdBindIndexBuffer);
    GIR_VK_DEVICE(fn, device, vkCmdDraw);
    GIR_VK_DEVICE(fn, device, vkCmdDrawIndexed);
    GIR_VK_DEVICE(fn, device, vkCmdDrawIndirect);
    GIR_VK_DEVICE(fn, device, vkCmdDrawIndexedIndirect);
    const GIR_BOOL is_complete =
        fn->vkDeviceWaitIdle && fn->vkCreateSemaphore && fn->vkDestroySemaphore &&
        fn->vkCreateFence && fn->vkDestroyFence && fn->vkWaitForFences && fn->vkResetFences &&
        fn->vkGetFenceStatus && fn->vkQueueSubmit && fn->vkCreateCommandPool &&
        fn->vkDestroyCommandPool && fn->vkResetCommandPool && fn->vkAllocateCommandBuffers &&
        fn->vkBeginCommandBuffer && fn->vkEndCommandBuffer && fn->vkCreateBuffer &&
        fn->vkDestroyBuffer && fn->vkCreateImage && fn->vkDestroyImage &&
        fn->vkGetBufferMemoryRequirements && fn->vkGetImageMemoryRequirements &&
        fn->vkAllocateMemory && fn->vkFreeMemory && fn->vkMapMemory && fn->vkBindBufferMemory &&
        fn->vkBindImageMemory && fn->vkCmdPipelineBarrier && fn->vkCmdCopyBuffer &&
        fn->vkCmdFillBuffer && fn->vkCmdUpdateBuffer && fn->vkCmdCopyImage && fn->vkCmdBlitImage &&
        fn->vkCmdResolveImage && fn->vkCmdCopyBufferToImage && fn->vkCmdCopyImageToBuffer &&
        fn->vkCmdClearColorImage && fn->vkCmdClearDepthStencilImage && fn->vkCreateQueryPool &&
        fn->vkDestroyQueryPool && fn->vkCmdResetQueryPool && fn->vkGetPhysicalDeviceProperties2 &&
        fn->vkGetPhysicalDeviceMemoryProperties && fn->vkGetPhysicalDeviceFormatProperties &&
        fn->vkGetPhysicalDeviceQueueFamilyProperties;
    if (!is_complete) {
        return false;
    }

    const GIR_BOOL has_pipelines =
        fn->vkCreateShaderModule && fn->vkDestroyShaderModule && fn->vkCreateDescriptorSetLayout &&
        fn->vkDestroyDescriptorSetLayout && fn->vkCreatePipelineLayout &&
        fn->vkDestroyPipelineLayout && fn->vkCreateComputePipelines && fn->vkDestroyPipeline &&
        fn->vkCreateDescriptorPool && fn->vkDestroyDescriptorPool && fn->vkResetDescriptorPool &&
        fn->vkAllocateDescriptorSets && fn->vkUpdateDescriptorSets && fn->vkCreateImageView &&
        fn->vkDestroyImageView && fn->vkCmdBindPipeline && fn->vkCmdBindDescriptorSets &&
        fn->vkCmdPushConstants && fn->vkCmdDispatch && fn->vkCmdDispatchIndirect &&
        fn->vkCreateGraphicsPipelines && fn->vkCreateRenderPass && fn->vkDestroyRenderPass &&
        fn->vkCreateFramebuffer && fn->vkDestroyFramebuffer && fn->vkCmdBeginRenderPass &&
        fn->vkCmdEndRenderPass && fn->vkCmdSetViewport && fn->vkCmdSetScissor &&
        fn->vkCmdSetDepthBias && fn->vkCmdBindVertexBuffers && fn->vkCmdBindIndexBuffer &&
        fn->vkCmdDraw && fn->vkCmdDrawIndexed && fn->vkCmdDrawIndirect &&
        fn->vkCmdDrawIndexedIndirect;
    if (!has_pipelines) {
        return false;
    }

    if (!gir_vulkan_load_features(context)) {
        return false;
    }

    if (context->features & GIR_VULKAN_FEATURE_DEBUG_UTILS) {
        GIR_VK_INSTANCE(fn, get, instance, vkCmdBeginDebugUtilsLabelEXT);
        GIR_VK_INSTANCE(fn, get, instance, vkCmdEndDebugUtilsLabelEXT);
        GIR_VK_INSTANCE(fn, get, instance, vkSetDebugUtilsObjectNameEXT);
    }

    return true;
}

static GIR_BOOL
gir_vulkan_is_depth_format(GirVulkanContext *context, VkFormat format) {
    VkFormatProperties properties;
    context->fn.vkGetPhysicalDeviceFormatProperties(context->physical_device, format, &properties);

    return (properties.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0;
}

static void
gir_vulkan_query_device(GirVulkanContext *context) {
    VkPhysicalDeviceAccelerationStructurePropertiesKHR acceleration = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR,
    };
    VkPhysicalDeviceRayTracingPipelinePropertiesKHR ray_tracing = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR,
    };
    const GIR_BOOL is_accelerated =
        (context->features & GIR_VULKAN_FEATURE_ACCELERATION_STRUCTURE) != 0;
    const GIR_BOOL is_ray_traced =
        (context->features & GIR_VULKAN_FEATURE_RAY_TRACING_PIPELINE) != 0;
    if (is_accelerated) {
        acceleration.pNext = is_ray_traced ? &ray_tracing : GIR_NULLPTR;
    }

    VkPhysicalDeviceProperties2 properties = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
        .pNext = is_accelerated ? &acceleration : GIR_NULLPTR,
    };
    context->fn.vkGetPhysicalDeviceProperties2(context->physical_device, &properties);
    context->limits = properties.properties.limits;
    context->scratch_alignment =
        is_accelerated ? GIR_MAX(acceleration.minAccelerationStructureScratchOffsetAlignment, 1)
                       : 1;
    if (is_ray_traced) {
        context->ray_tracing.handle_size = ray_tracing.shaderGroupHandleSize;
        context->ray_tracing.handle_alignment = GIR_MAX(ray_tracing.shaderGroupHandleAlignment, 1);
        context->ray_tracing.base_alignment = GIR_MAX(ray_tracing.shaderGroupBaseAlignment, 1);
        context->ray_tracing.max_recursion_depth = ray_tracing.maxRayRecursionDepth;
        context->ray_tracing.max_stride = ray_tracing.maxShaderGroupStride;
    }

    context->fn.vkGetPhysicalDeviceMemoryProperties(
        context->physical_device,
        &context->memory_properties
    );

    context->d24_plus = gir_vulkan_is_depth_format(context, VK_FORMAT_X8_D24_UNORM_PACK32)
                            ? VK_FORMAT_X8_D24_UNORM_PACK32
                            : VK_FORMAT_D32_SFLOAT;
    context->d24_plus_s8 = gir_vulkan_is_depth_format(context, VK_FORMAT_D24_UNORM_S8_UINT)
                               ? VK_FORMAT_D24_UNORM_S8_UINT
                               : VK_FORMAT_D32_SFLOAT_S8_UINT;
}

static u32
gir_vulkan_add_queue(GirVulkanContext *context, const GirVulkanQueue *queue) {
    for (u32 i = 0; i < context->queues_len; i++) {
        if (context->queues[i].queue == queue->queue) {
            return i;
        }
    }

    u32 families_len = 0;
    context->fn.vkGetPhysicalDeviceQueueFamilyProperties(
        context->physical_device,
        &families_len,
        GIR_NULLPTR
    );
    Temp scratch = temp_begin(context->arena);
    VkQueueFamilyProperties *families =
        push_array(scratch.arena, VkQueueFamilyProperties, GIR_MAX(families_len, 1));
    context->fn.vkGetPhysicalDeviceQueueFamilyProperties(
        context->physical_device,
        &families_len,
        families
    );
    // a family the device does not list is taken to run everything
    const VkQueueFlags flags =
        queue->family < families_len ? families[queue->family].queueFlags : VK_QUEUE_GRAPHICS_BIT;
    temp_end(scratch);
    context->queues[context->queues_len] = (GirVulkanQueueState){
        .queue = queue->queue,
        .family = queue->family,
        .stages = gir_vulkan_family_stages(flags),
    };

    return context->queues_len++;
}

static GirResult
gir_vulkan_create_timelines(GirVulkanContext *context) {
    const VkSemaphoreTypeCreateInfo type_info = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
        .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE,
    };
    const VkSemaphoreCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
        .pNext = &type_info,
    };
    for (u32 i = 0; i < context->queues_len; i++) {
        const VkResult result = context->fn.vkCreateSemaphore(
            context->device,
            &info,
            GIR_NULLPTR,
            &context->queues[i].timeline
        );
        if (result != VK_SUCCESS) {
            return GIR_ERROR_DRIVER;
        }
    }

    return GIR_SUCCESS;
}

u32
gir_vulkan_domain_index(GirDomainFlag domain) {
    switch (domain) {
    case GIR_DOMAIN_COMPUTE: return 1;
    case GIR_DOMAIN_TRANSFER: return 2;
    default:;
    }

    return 0;
}

GirVulkanQueueState *
gir_vulkan_domain_queue(GirVulkanContext *context, GirDomainFlag domain) {
    return &context->queues[context->domain_queues[gir_vulkan_domain_index(domain)]];
}

#define GIR_VULKAN_RENDERING_MODELS                                                                \
    (GIR_EXECUTION_MODEL_DYNAMIC_RENDERING | GIR_EXECUTION_MODEL_RENDER_PASS)
#define GIR_VULKAN_DESCRIPTOR_MODELS                                                               \
    (GIR_EXECUTION_MODEL_DESCRIPTOR_SETS | GIR_EXECUTION_MODEL_BINDLESS)

static GIR_BOOL
gir_vulkan_execution_model(GirExecutionModel requested, GirExecutionModel *model) {
    if (requested == GIR_EXECUTION_MODEL_NONE) {
        *model = GIR_EXECUTION_MODEL_DYNAMIC_RENDERING | GIR_EXECUTION_MODEL_DESCRIPTOR_SETS;

        return true;
    }

    const u32 rendering = requested & GIR_VULKAN_RENDERING_MODELS;
    const u32 descriptors = requested & GIR_VULKAN_DESCRIPTOR_MODELS;
    const u32 unknown = requested & ~(GIR_VULKAN_RENDERING_MODELS | GIR_VULKAN_DESCRIPTOR_MODELS);
    if (unknown != 0 || rendering == GIR_VULKAN_RENDERING_MODELS || rendering == 0 ||
        descriptors == 0) {
        return false;
    }

    *model = requested;

    return true;
}

GirResult
gir_vulkan_context_new(const GirVulkanContextInfo *info, GirVulkanContext **out) {
    *out = GIR_NULLPTR;
    if (!info->device || !info->get_instance_proc_addr || !info->graphics.queue) {
        return GIR_ERROR_DRIVER;
    }

    if ((info->features & GIR_VULKAN_FEATURE_ACCELERATION_STRUCTURE) &&
        !(info->features & GIR_VULKAN_FEATURE_BUFFER_DEVICE_ADDRESS)) {
        return GIR_ERROR_UNSUPPORTED;
    }

    if ((info->features & GIR_VULKAN_FEATURE_RAY_TRACING_PIPELINE) &&
        !(info->features & GIR_VULKAN_FEATURE_ACCELERATION_STRUCTURE)) {
        return GIR_ERROR_UNSUPPORTED;
    }

    GirExecutionModel execution_model;
    if (!gir_vulkan_execution_model(info->execution_model, &execution_model)) {
        return GIR_ERROR_UNSUPPORTED;
    }

    GirMutex *mutex = gir_mutex_new();
    if (!mutex) {
        return GIR_ERROR_OUT_OF_MEMORY;
    }

    Arena *arena = ARENA_ALLOC();
    GirVulkanContext *context = push_array(arena, GirVulkanContext, 1);
    context->arena = arena;
    context->mutex = mutex;
    context->memory_arena = ARENA_ALLOC();
    context->instance = info->instance;
    context->physical_device = info->physical_device;
    context->device = info->device;
    context->features = info->features;
    context->execution_model = execution_model;
    context->profiler = info->profiler;
    context->free_pipeline = GIR_INVALID_PIPELINE;
    if (!gir_vulkan_load(context, info->get_instance_proc_addr)) {
        arena_release(context->memory_arena);
        gir_mutex_free(mutex);
        arena_release(arena);

        return GIR_ERROR_DRIVER;
    }

    gir_vulkan_query_device(context);
    context->domain_queues[0] = gir_vulkan_add_queue(context, &info->graphics);
    context->domain_queues[1] =
        info->compute.queue ? gir_vulkan_add_queue(context, &info->compute) : 0;
    context->domain_queues[2] =
        info->transfer.queue ? gir_vulkan_add_queue(context, &info->transfer) : 0;

    context->frames_in_flight = info->frames_in_flight ? info->frames_in_flight : 2;
    context->ring = gir_vulkan_ring_new(context);

    const GirResult result = (context->features & GIR_VULKAN_FEATURE_TIMELINE_SEMAPHORE)
                                 ? gir_vulkan_create_timelines(context)
                                 : GIR_SUCCESS;
    if (result != GIR_SUCCESS) {
        gir_vulkan_context_free(context);

        return result;
    }

    *out = context;

    return GIR_SUCCESS;
}

GirResult
gir_vulkan_wait_idle(GirVulkanContext *context) {
    const VkResult result = context->fn.vkDeviceWaitIdle(context->device);
    if (result == VK_SUCCESS) {
        gir_vulkan_reap(context, false);

        return GIR_SUCCESS;
    }

    return result == VK_ERROR_DEVICE_LOST ? GIR_ERROR_DEVICE_LOST : GIR_ERROR_DRIVER;
}

void
gir_vulkan_context_free(GirVulkanContext *context) {
    if (!context) {
        return;
    }

    gir_vulkan_wait_idle(context);
    while (context->rings) {
        gir_vulkan_ring_free(context->rings);
    }

    // the device is idle and no frame is left, so every free is done
    gir_vulkan_reap(context, true);

    gir_vulkan_destroy_pipelines(context);
    gir_vulkan_destroy_render_passes(context);

    for (u32 i = 0; i < context->queues_len; i++) {
        if (context->queues[i].timeline) {
            context->fn
                .vkDestroySemaphore(context->device, context->queues[i].timeline, GIR_NULLPTR);
        }
    }

    gir_vulkan_free_blocks(context);
    arena_release(context->memory_arena);
    gir_mutex_free(context->mutex);
    arena_release(context->arena);
}

GirDriver
gir_vulkan_driver(GirVulkanContext *context) {
    GirDriver driver = {.user = context, .execution_model = context->execution_model};
    gir_vulkan_driver_ops(&driver);
    gir_vulkan_memory_ops(&driver);
    gir_vulkan_pipeline_ops(context, &driver);
    gir_vulkan_rendering_ops(context, &driver);

    return driver;
}
