#include "drivers/vulkan/gir_vulkan.h"

#include <stdint.h>

static GIR_BOOL
gir_vulkan_location_flags(
    GirMemoryLocation location, VkMemoryPropertyFlags *required, VkMemoryPropertyFlags *preferred
) {
    const VkMemoryPropertyFlags host =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    switch (location) {
    case GIR_MEMORY_LOCATION_UNKNOWN:
    case GIR_MEMORY_LOCATION_GPU_ONLY: {
        *required = 0;
        *preferred = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    } break;
    case GIR_MEMORY_LOCATION_CPU_TO_GPU: {
        *required = host;
        *preferred = 0;
    } break;
    case GIR_MEMORY_LOCATION_GPU_TO_CPU: {
        *required = host;
        *preferred = VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    } break;
    default: return false;
    }

    return true;
}

static u32
gir_vulkan_memory_types(
    const GirVulkanContext *context, u32 type_bits, GirMemoryLocation location, u32 *types
) {
    VkMemoryPropertyFlags required;
    VkMemoryPropertyFlags preferred;
    if (!gir_vulkan_location_flags(location, &required, &preferred)) {
        return 0;
    }

    const VkPhysicalDeviceMemoryProperties *properties = &context->memory_properties;
    u32 len = 0;
    for (u32 pass = 0; pass < 2; pass++) {
        const GIR_BOOL is_preferred_pass = pass == 0;
        for (u32 type = 0; type < properties->memoryTypeCount; type++) {
            const VkMemoryPropertyFlags flags = properties->memoryTypes[type].propertyFlags;
            const GIR_BOOL is_allowed =
                (type_bits & (1u << type)) != 0 && (flags & required) == required;
            const GIR_BOOL is_preferred = (flags & preferred) == preferred;
            if (is_allowed && is_preferred == is_preferred_pass) {
                types[len++] = type;
            }
        }
    }

    return len;
}

GirResult
gir_vulkan_result(VkResult result) {
    switch (result) {
    case VK_SUCCESS: return GIR_SUCCESS;
    case VK_ERROR_OUT_OF_HOST_MEMORY:
    case VK_ERROR_OUT_OF_DEVICE_MEMORY: return GIR_ERROR_OUT_OF_MEMORY;
    case VK_ERROR_DEVICE_LOST: return GIR_ERROR_DEVICE_LOST;
    default:;
    }

    return GIR_ERROR_DRIVER;
}

static GirResult
gir_vulkan_new_block(
    GirVulkanContext *context, u32 type, u64 size, GIR_BOOL is_image, GIR_BOOL is_dedicated,
    GirVulkanBlock **out
) {
    const GIR_BOOL is_addressed =
        !is_image && (context->features & GIR_VULKAN_FEATURE_BUFFER_DEVICE_ADDRESS);
    const VkMemoryAllocateFlagsInfo flags_info = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO,
        .flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT,
    };
    const VkMemoryAllocateInfo info = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .pNext = is_addressed ? &flags_info : GIR_NULLPTR,
        .allocationSize = size,
        .memoryTypeIndex = type,
    };
    VkDeviceMemory memory;
    VkResult result = context->fn.vkAllocateMemory(context->device, &info, GIR_NULLPTR, &memory);
    if (result != VK_SUCCESS) {
        return gir_vulkan_result(result);
    }

    void *mapped = GIR_NULLPTR;
    const VkMemoryPropertyFlags flags = context->memory_properties.memoryTypes[type].propertyFlags;
    if (flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) {
        result = context->fn.vkMapMemory(context->device, memory, 0, VK_WHOLE_SIZE, 0, &mapped);
        if (result != VK_SUCCESS) {
            context->fn.vkFreeMemory(context->device, memory, GIR_NULLPTR);

            return gir_vulkan_result(result);
        }
    }

    GirVulkanBlock *block = push_array(context->memory_arena, GirVulkanBlock, 1);
    *block = (GirVulkanBlock){
        .memory = memory,
        .virtual_block =
            is_dedicated ? GIR_NULLPTR : gir_virtual_block_new(size, GIR_VIRTUAL_ALGORITHM_TLSF),
        .mapped = mapped,
        .size = size,
        .type = type,
        .is_image = is_image,
        .next = context->blocks,
    };
    if (context->blocks) {
        context->blocks->prev = block;
    }

    context->blocks = block;
    *out = block;

    return GIR_SUCCESS;
}

static void
gir_vulkan_drop_block(GirVulkanContext *context, GirVulkanBlock *block) {
    if (block->prev) {
        block->prev->next = block->next;
    } else {
        context->blocks = block->next;
    }

    if (block->next) {
        block->next->prev = block->prev;
    }

    gir_virtual_block_free(block->virtual_block);
    context->fn.vkFreeMemory(context->device, block->memory, GIR_NULLPTR);
}

static GIR_BOOL
gir_vulkan_suballocate(
    GirVulkanBlock *block, const VkMemoryRequirements *requirements, GirVulkanMemory *memory
) {
    const GirVirtualAllocationInfo info = {
        .size = requirements->size,
        .alignment = requirements->alignment,
    };
    GirVirtualAllocation allocation;
    u64 offset;
    if (!gir_virtual_allocate(block->virtual_block, &info, &allocation, &offset)) {
        return false;
    }

    *memory = (GirVulkanMemory){.block = block, .allocation = allocation, .offset = offset};

    return true;
}

// with the context's mutex held
static GirResult
gir_vulkan_allocate_locked(
    GirVulkanContext *context, const VkMemoryRequirements *requirements, GirMemoryLocation location,
    GIR_BOOL is_image, GirVulkanMemory *memory
) {
    u32 types[VK_MAX_MEMORY_TYPES];
    const u32 types_len =
        gir_vulkan_memory_types(context, requirements->memoryTypeBits, location, types);
    if (types_len == 0) {
        return GIR_ERROR_UNSUPPORTED;
    }

    const GIR_BOOL is_dedicated = requirements->size > GIR_VULKAN_BLOCK_SIZE / 2;
    GirResult result = GIR_ERROR_OUT_OF_MEMORY;
    for (u32 i = 0; i < types_len; i++) {
        const u32 type = types[i];
        if (!is_dedicated) {
            for (GirVulkanBlock *block = context->blocks; block; block = block->next) {
                const GIR_BOOL is_candidate =
                    block->virtual_block && block->type == type && block->is_image == is_image;
                if (is_candidate && gir_vulkan_suballocate(block, requirements, memory)) {
                    return GIR_SUCCESS;
                }
            }
        }

        const u64 size = is_dedicated ? requirements->size : GIR_VULKAN_BLOCK_SIZE;
        GirVulkanBlock *block = GIR_NULLPTR;
        result = gir_vulkan_new_block(context, type, size, is_image, is_dedicated, &block);
        if (result == GIR_ERROR_OUT_OF_MEMORY) {
            continue;
        }

        if (result != GIR_SUCCESS) {
            return result;
        }

        if (is_dedicated) {
            *memory = (GirVulkanMemory){.block = block};

            return GIR_SUCCESS;
        }

        if (gir_vulkan_suballocate(block, requirements, memory)) {
            return GIR_SUCCESS;
        }
    }

    return result;
}

GirResult
gir_vulkan_allocate(
    GirVulkanContext *context, const VkMemoryRequirements *requirements, GirMemoryLocation location,
    GIR_BOOL is_image, GirVulkanMemory *memory
) {
    gir_mutex_lock(context->mutex);
    const GirResult result =
        gir_vulkan_allocate_locked(context, requirements, location, is_image, memory);
    gir_mutex_unlock(context->mutex);

    return result;
}

void
gir_vulkan_free(GirVulkanContext *context, const GirVulkanMemory *memory) {
    GirVulkanBlock *block = memory->block;
    if (!block) {
        return;
    }

    gir_mutex_lock(context->mutex);
    if (block->virtual_block) {
        gir_virtual_free(block->virtual_block, memory->allocation);
    } else {
        gir_vulkan_drop_block(context, block);
    }

    gir_mutex_unlock(context->mutex);
}

void
gir_vulkan_free_blocks(GirVulkanContext *context) {
    while (context->blocks) {
        gir_vulkan_drop_block(context, context->blocks);
    }
}

GirVulkanResource *
gir_vulkan_new_resource(GirVulkanContext *context) {
    gir_mutex_lock(context->mutex);
    GirVulkanResource *resource = context->free_resources;
    if (resource) {
        context->free_resources = resource->next_free;
    } else {
        resource = push_array_no_zero(context->memory_arena, GirVulkanResource, 1);
    }

    gir_mutex_unlock(context->mutex);
    *resource = (GirVulkanResource){0};

    return resource;
}

void
gir_vulkan_release_resource(GirVulkanContext *context, GirVulkanResource *resource) {
    gir_mutex_lock(context->mutex);
    resource->next_free = context->free_resources;
    context->free_resources = resource;
    gir_mutex_unlock(context->mutex);
}

void
gir_vulkan_name(GirVulkanContext *context, VkObjectType type, u64 handle, const char *name) {
    if (!name || !context->fn.vkSetDebugUtilsObjectNameEXT) {
        return;
    }

    const VkDebugUtilsObjectNameInfoEXT info = {
        .sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT,
        .objectType = type,
        .objectHandle = handle,
        .pObjectName = name,
    };
    context->fn.vkSetDebugUtilsObjectNameEXT(context->device, &info);
}

// the distinct families of the context's queues, which concurrent resources are shared between
static u32
gir_vulkan_families(const GirVulkanContext *context, u32 families[GIR_VULKAN_QUEUES]) {
    u32 families_len = 0;
    for (u32 i = 0; i < context->queues_len; i++) {
        GIR_BOOL is_listed = false;
        for (u32 j = 0; j < families_len; j++) {
            is_listed |= families[j] == context->queues[i].family;
        }

        if (!is_listed) {
            families[families_len++] = context->queues[i].family;
        }
    }

    return families_len;
}

GirResult
gir_vulkan_create_buffer_resource(
    GirVulkanContext *context, u64 size, VkBufferUsageFlags usage, GirMemoryLocation location,
    const char *name, GirVulkanResource **out
) {
    // the graph moves buffers between queues without ownership transfers, as vir does
    u32 families[GIR_VULKAN_QUEUES];
    const u32 families_len = gir_vulkan_families(context, families);
    const GIR_BOOL is_concurrent = families_len > 1;
    const VkBufferCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = size,
        .usage = usage,
        .sharingMode = is_concurrent ? VK_SHARING_MODE_CONCURRENT : VK_SHARING_MODE_EXCLUSIVE,
        .queueFamilyIndexCount = is_concurrent ? families_len : 0,
        .pQueueFamilyIndices = is_concurrent ? families : GIR_NULLPTR,
    };
    VkBuffer buffer;
    const VkResult created =
        context->fn.vkCreateBuffer(context->device, &info, GIR_NULLPTR, &buffer);
    if (created != VK_SUCCESS) {
        return gir_vulkan_result(created);
    }

    VkMemoryRequirements requirements;
    context->fn.vkGetBufferMemoryRequirements(context->device, buffer, &requirements);
    GirVulkanMemory memory;
    GirResult result = gir_vulkan_allocate(context, &requirements, location, false, &memory);
    if (result != GIR_SUCCESS) {
        context->fn.vkDestroyBuffer(context->device, buffer, GIR_NULLPTR);

        return result;
    }

    const VkResult bound =
        context->fn.vkBindBufferMemory(context->device, buffer, memory.block->memory, memory.offset);
    if (bound != VK_SUCCESS) {
        gir_vulkan_free(context, &memory);
        context->fn.vkDestroyBuffer(context->device, buffer, GIR_NULLPTR);

        return gir_vulkan_result(bound);
    }

    gir_vulkan_name(context, VK_OBJECT_TYPE_BUFFER, (u64)(uintptr_t)buffer, name);
    GirVulkanResource *resource = gir_vulkan_new_resource(context);
    resource->memory = memory;
    resource->buffer = buffer;
    resource->mapped = memory.block->mapped ? memory.block->mapped + memory.offset : GIR_NULLPTR;
    *out = resource;

    return GIR_SUCCESS;
}

static VkImageType
gir_vulkan_image_type(GirImageType type) {
    switch (type) {
    case GIR_IMAGE_TYPE_1D: return VK_IMAGE_TYPE_1D;
    case GIR_IMAGE_TYPE_2D: return VK_IMAGE_TYPE_2D;
    case GIR_IMAGE_TYPE_3D: return VK_IMAGE_TYPE_3D;
    }

    return VK_IMAGE_TYPE_2D;
}

GirResult
gir_vulkan_create_image_resource(
    GirVulkanContext *context, const GirImageInfo *info, GirVulkanResource **out
) {
    VkImageCreateFlags flags = 0;
    flags |= (info->flags & GIR_IMAGE_CUBE_COMPATIBLE) ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0;
    flags |= (info->flags & GIR_IMAGE_MUTABLE_FORMAT) ? VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT : 0;
    flags |=
        (info->flags & GIR_IMAGE_2D_ARRAY_COMPATIBLE) ? VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT : 0;

    // the memory arena takes the formats, as device hooks run on any thread
    gir_mutex_lock(context->mutex);
    Temp scratch = temp_begin(context->memory_arena);
    VkFormat *view_formats = push_array(scratch.arena, VkFormat, info->view_formats_len + 1);
    for (u32 i = 0; i < info->view_formats_len; i++) {
        view_formats[i] = gir_vulkan_format(context, info->view_formats[i]);
    }

    const VkImageFormatListCreateInfo format_list = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO,
        .viewFormatCount = info->view_formats_len,
        .pViewFormats = view_formats,
    };
    if (info->view_formats_len != 0) {
        flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
    }

    u32 families[GIR_VULKAN_QUEUES];
    const u32 families_len = gir_vulkan_families(context, families);
    const GIR_BOOL is_concurrent = info->is_concurrent && families_len > 1;
    const VkImageCreateInfo create_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .pNext = info->view_formats_len != 0 ? &format_list : GIR_NULLPTR,
        .flags = flags,
        .imageType = gir_vulkan_image_type(info->image_type),
        .format = gir_vulkan_format(context, info->format),
        .extent = {info->extent.width, info->extent.height, info->extent.depth},
        .mipLevels = GIR_MAX(info->mip_levels, 1),
        .arrayLayers = GIR_MAX(info->array_layers, 1),
        .samples = (VkSampleCountFlagBits)GIR_MAX((u32)info->samples, 1),
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = gir_vulkan_image_usage(info->usage),
        .sharingMode = is_concurrent ? VK_SHARING_MODE_CONCURRENT : VK_SHARING_MODE_EXCLUSIVE,
        .queueFamilyIndexCount = is_concurrent ? families_len : 0,
        .pQueueFamilyIndices = is_concurrent ? families : GIR_NULLPTR,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VkImage image;
    const VkResult created =
        context->fn.vkCreateImage(context->device, &create_info, GIR_NULLPTR, &image);
    temp_end(scratch);
    gir_mutex_unlock(context->mutex);
    if (created != VK_SUCCESS) {
        return gir_vulkan_result(created);
    }

    VkMemoryRequirements requirements;
    context->fn.vkGetImageMemoryRequirements(context->device, image, &requirements);
    GirVulkanMemory memory;
    GirResult result = gir_vulkan_allocate(context, &requirements, info->location, true, &memory);
    if (result != GIR_SUCCESS) {
        context->fn.vkDestroyImage(context->device, image, GIR_NULLPTR);

        return result;
    }

    const VkResult bound =
        context->fn.vkBindImageMemory(context->device, image, memory.block->memory, memory.offset);
    if (bound != VK_SUCCESS) {
        gir_vulkan_free(context, &memory);
        context->fn.vkDestroyImage(context->device, image, GIR_NULLPTR);

        return gir_vulkan_result(bound);
    }

    gir_vulkan_name(context, VK_OBJECT_TYPE_IMAGE, (u64)(uintptr_t)image, info->name);
    GirVulkanResource *resource = gir_vulkan_new_resource(context);
    resource->memory = memory;
    resource->image = image;
    *out = resource;

    return GIR_SUCCESS;
}

void
gir_vulkan_destroy_resource(GirVulkanContext *context, GirVulkanResource *resource) {
    if (resource->buffer) {
        context->fn.vkDestroyBuffer(context->device, resource->buffer, GIR_NULLPTR);
    }

    if (resource->image) {
        gir_vulkan_destroy_views(context, &resource->views);
        context->fn.vkDestroyImage(context->device, resource->image, GIR_NULLPTR);
    }

    gir_vulkan_free(context, &resource->memory);
    gir_vulkan_release_resource(context, resource);
}

static GirResult
gir_vulkan_create_persistent_buffer(void *user, const GirBufferInfo *info, GirBuffer *buffer) {
    GirVulkanContext *context = user;
    GirVulkanResource *resource = GIR_NULLPTR;
    const GirResult result = gir_vulkan_create_buffer_resource(
        context,
        GIR_MAX(info->size, 1),
        gir_vulkan_buffer_usage(context, info->usage),
        info->location,
        info->name,
        &resource
    );
    if (result != GIR_SUCCESS) {
        return result;
    }

    *buffer = (GirBuffer){
        .external =
            {
                .handle = (u64)(uintptr_t)resource->buffer,
                .driver_data = (u64)(uintptr_t)resource,
            },
        .size = info->size,
        .mapped = resource->mapped,
    };

    return GIR_SUCCESS;
}

// a wrapped buffer has no resource and belongs to whoever made it
static void
gir_vulkan_destroy_persistent_buffer(void *user, const GirBuffer *buffer) {
    GirVulkanResource *resource = (GirVulkanResource *)(uintptr_t)buffer->external.driver_data;
    if (resource) {
        gir_vulkan_defer_destroy(user, resource);
    }
}

static GirImage
gir_vulkan_image_of(VkImage handle, const GirImageInfo *info) {
    return (GirImage){
        .external = {.handle = (u64)(uintptr_t)handle},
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

static GirResult
gir_vulkan_create_persistent_image(void *user, const GirImageInfo *info, GirImage *image) {
    GirVulkanResource *resource;
    const GirResult result = gir_vulkan_create_image_resource(user, info, &resource);
    if (result != GIR_SUCCESS) {
        return result;
    }

    *image = gir_vulkan_image_of(resource->image, info);
    image->external.driver_data = (u64)(uintptr_t)resource;

    return GIR_SUCCESS;
}

static void
gir_vulkan_destroy_persistent_image(void *user, const GirImage *image) {
    GirVulkanResource *resource = (GirVulkanResource *)(uintptr_t)image->external.driver_data;
    if (resource) {
        gir_vulkan_defer_destroy(user, resource);
    }
}

void
gir_vulkan_memory_ops(GirDriver *driver) {
    driver->create_persistent_buffer = gir_vulkan_create_persistent_buffer;
    driver->destroy_persistent_buffer = gir_vulkan_destroy_persistent_buffer;
    driver->create_persistent_image = gir_vulkan_create_persistent_image;
    driver->destroy_persistent_image = gir_vulkan_destroy_persistent_image;
}

GirBuffer
gir_vulkan_buffer(VkBuffer buffer, u64 offset, u64 size) {
    return (GirBuffer){
        .external = {.handle = (u64)(uintptr_t)buffer},
        .offset = offset,
        .size = size,
    };
}

GirImage
gir_vulkan_image(VkImage image, const GirImageInfo *info) {
    return gir_vulkan_image_of(image, info);
}

VkBuffer
gir_vulkan_buffer_handle(const GirBuffer *buffer) {
    return (VkBuffer)(uintptr_t)buffer->external.handle;
}

VkImage
gir_vulkan_image_handle(const GirImage *image) {
    return (VkImage)(uintptr_t)image->external.handle;
}
