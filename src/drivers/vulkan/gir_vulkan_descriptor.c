#include "drivers/vulkan/gir_vulkan.h"
#include "gir/gir_module.h"

#define GIR_VULKAN_POOL_SETS        256
#define GIR_VULKAN_POOL_DESCRIPTORS 1024

static const VkDescriptorType gir_vulkan_pool_types[] = {
    VK_DESCRIPTOR_TYPE_SAMPLER,
    VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
    VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
    VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
    VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER,
    VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER,
    VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
    VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
    VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT,
};

#define GIR_VULKAN_POOL_TYPES (sizeof(gir_vulkan_pool_types) / sizeof(*gir_vulkan_pool_types))

static GirResult
gir_vulkan_new_descriptor_pool(GirDriverFrame *frame) {
    GirVulkanContext *context = frame->context;
    VkDescriptorPoolSize sizes[GIR_VULKAN_POOL_TYPES + 1];
    u32 sizes_len = 0;
    for (u32 i = 0; i < GIR_VULKAN_POOL_TYPES; ++i) {
        sizes[sizes_len++] = (VkDescriptorPoolSize){
            gir_vulkan_pool_types[i],
            GIR_VULKAN_POOL_DESCRIPTORS,
        };
    }

    if (context->features & GIR_VULKAN_FEATURE_ACCELERATION_STRUCTURE) {
        sizes[sizes_len++] = (VkDescriptorPoolSize){
            VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,
            GIR_VULKAN_POOL_DESCRIPTORS,
        };
    }

    const VkDescriptorPoolCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = GIR_VULKAN_POOL_SETS,
        .poolSizeCount = sizes_len,
        .pPoolSizes = sizes,
    };
    VkDescriptorPool pool;
    const VkResult result =
        context->fn.vkCreateDescriptorPool(context->device, &info, GIR_NULLPTR, &pool);
    if (result != VK_SUCCESS) {
        return gir_vulkan_result(result);
    }

    gir_array_push(frame->cache_arena, &frame->descriptor_pools, pool);

    return GIR_SUCCESS;
}

// moves on to the next pool when one is full, and makes one when there is none left
static GirResult
gir_vulkan_allocate_set(GirDriverFrame *frame, VkDescriptorSetLayout layout, VkDescriptorSet *set) {
    GirVulkanContext *context = frame->context;
    while (true) {
        const GIR_BOOL is_new = frame->descriptor_pool == frame->descriptor_pools.len;
        if (is_new) {
            const GirResult result = gir_vulkan_new_descriptor_pool(frame);
            if (result != GIR_SUCCESS) {
                return result;
            }
        }

        const VkDescriptorSetAllocateInfo info = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool = frame->descriptor_pools.data[frame->descriptor_pool],
            .descriptorSetCount = 1,
            .pSetLayouts = &layout,
        };
        const VkResult result = context->fn.vkAllocateDescriptorSets(context->device, &info, set);
        const GIR_BOOL is_full =
            result == VK_ERROR_OUT_OF_POOL_MEMORY || result == VK_ERROR_FRAGMENTED_POOL;
        if (!is_full) {
            return gir_vulkan_result(result);
        }

        // a set that does not fit an empty pool never will
        if (is_new) {
            return GIR_ERROR_OUT_OF_MEMORY;
        }

        ++frame->descriptor_pool;
    }
}

void
gir_vulkan_reset_descriptors(GirDriverFrame *frame) {
    GirVulkanContext *context = frame->context;
    for (u32 i = 0; i < frame->descriptor_pools.len; ++i) {
        context->fn.vkResetDescriptorPool(context->device, frame->descriptor_pools.data[i], 0);
    }

    frame->descriptor_pool = 0;
}

void
gir_vulkan_destroy_descriptors(GirDriverFrame *frame) {
    GirVulkanContext *context = frame->context;
    for (u32 i = 0; i < frame->descriptor_pools.len; ++i) {
        context->fn
            .vkDestroyDescriptorPool(context->device, frame->descriptor_pools.data[i], GIR_NULLPTR);
    }

    frame->descriptor_pools.len = 0;
    frame->descriptor_pool = 0;
}

typedef struct GirVulkanWrites GirVulkanWrites;
struct GirVulkanWrites {
    // the infos of write i are at index i
    VkWriteDescriptorSet *writes;
    VkDescriptorImageInfo *images;
    VkDescriptorBufferInfo *buffers;
    VkBufferView *texel_views;
    VkAccelerationStructureKHR *structures;
    VkWriteDescriptorSetAccelerationStructureKHR *structure_writes;
    u32 len;
};

// a descriptor reads one aspect, the depth one of a depth and stencil format
static VkImageAspectFlags
gir_vulkan_descriptor_aspect(const GirImageView *image) {
    const GirFormat format =
        image->format != GIR_FORMAT_UNDEFINED ? image->format : image->image.format;
    const VkImageAspectFlags aspect = gir_vulkan_aspect(format);

    return (aspect & VK_IMAGE_ASPECT_DEPTH_BIT) != 0 ? VK_IMAGE_ASPECT_DEPTH_BIT : aspect;
}

static GirResult
gir_vulkan_write_buffer(
    const GirDriverDescriptor *descriptor, VkDescriptorBufferInfo *info, VkWriteDescriptorSet *write
) {
    const GirBuffer *buffer = &descriptor->buffer;
    if (descriptor->offset > buffer->size) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    const u64 remaining = buffer->size - descriptor->offset;
    const u64 range = descriptor->range == GIR_WHOLE_SIZE ? remaining : descriptor->range;
    if (range > remaining) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    *info = (VkDescriptorBufferInfo){
        .buffer = gir_vulkan_buffer_handle(buffer),
        .offset = buffer->offset + descriptor->offset,
        .range = range,
    };
    write->pBufferInfo = info;

    return GIR_SUCCESS;
}

static GirResult
gir_vulkan_write_descriptor(
    GirDriverFrame *frame, const GirDriverDescriptor *descriptor, GirDescriptorType type,
    VkDescriptorSet set, GirVulkanWrites *writes
) {
    const u32 i = writes->len;
    VkWriteDescriptorSet *write = &writes->writes[i];
    const VkSampler sampler = (VkSampler)(uintptr_t)descriptor->sampler.handle;
    *write = (VkWriteDescriptorSet){
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = set,
        .dstBinding = descriptor->binding,
        .descriptorCount = 1,
        .descriptorType = gir_vulkan_descriptor_type(type),
    };
    switch (type) {
    case GIR_DESCRIPTOR_TYPE_SAMPLER: {
        writes->images[i] = (VkDescriptorImageInfo){.sampler = sampler};
        write->pImageInfo = &writes->images[i];
    } break;
    case GIR_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
    case GIR_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
    case GIR_DESCRIPTOR_TYPE_STORAGE_IMAGE:
    case GIR_DESCRIPTOR_TYPE_INPUT_ATTACHMENT: {
        VkImageView view;
        const GirResult result = gir_vulkan_image_view(
            frame,
            &descriptor->image,
            gir_vulkan_descriptor_aspect(&descriptor->image),
            &view
        );
        if (result != GIR_SUCCESS) {
            return result;
        }

        const GIR_BOOL is_combined = type == GIR_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes->images[i] = (VkDescriptorImageInfo){
            .sampler = is_combined ? sampler : VK_NULL_HANDLE,
            .imageView = view,
            .imageLayout = gir_vulkan_layout(descriptor->access),
        };
        write->pImageInfo = &writes->images[i];
    } break;
    case GIR_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER:
    case GIR_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER: {
        writes->texel_views[i] = (VkBufferView)(uintptr_t)descriptor->buffer_view.handle;
        write->pTexelBufferView = &writes->texel_views[i];
    } break;
    case GIR_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
    case GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER: {
        const GirResult result = gir_vulkan_write_buffer(descriptor, &writes->buffers[i], write);
        if (result != GIR_SUCCESS) {
            return result;
        }
    } break;
    case GIR_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE: {
        writes->structures[i] =
            (VkAccelerationStructureKHR)(uintptr_t)descriptor->acceleration_structure.handle;
        writes->structure_writes[i] = (VkWriteDescriptorSetAccelerationStructureKHR){
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
            .accelerationStructureCount = 1,
            .pAccelerationStructures = &writes->structures[i],
        };
        write->pNext = &writes->structure_writes[i];
    } break;
    }

    ++writes->len;

    return GIR_SUCCESS;
}

static const GirDescriptorBinding *
gir_vulkan_find_binding(const GirVulkanPipeline *pipeline, u32 set, u32 binding) {
    for (u32 i = 0; i < pipeline->bindings_len; ++i) {
        const GirDescriptorBinding *found = &pipeline->bindings[i];
        if (found->set == set && found->binding == binding) {
            return found;
        }
    }

    return GIR_NULLPTR;
}

static GIR_BOOL
gir_vulkan_set_is_read(const GirVulkanPipeline *pipeline, u32 set) {
    for (u32 i = 0; i < pipeline->bindings_len; ++i) {
        if (pipeline->bindings[i].set == set) {
            return true;
        }
    }

    return false;
}

// Writes what the pipeline reads into fresh sets. The pass may have written descriptors for its
// other pipelines too, those are left out.
GirResult
gir_vulkan_cmd_set_descriptors(
    GirDriverFrame *frame, GirCommandList list, GirPipelineId id,
    const GirDriverDescriptor *descriptors, u32 descriptors_len
) {
    GirVulkanContext *context = frame->context;
    const GirVulkanPipeline *pipeline = gir_vulkan_pipeline(context, id);
    if (!pipeline) {
        return GIR_ERROR_INVALID_PIPELINE;
    }

    Arena *arena = frame->arena;
    const u32 len = GIR_MAX(descriptors_len, 1);
    GirVulkanWrites writes = {
        .writes = push_array(arena, VkWriteDescriptorSet, len),
        .images = push_array(arena, VkDescriptorImageInfo, len),
        .buffers = push_array(arena, VkDescriptorBufferInfo, len),
        .texel_views = push_array(arena, VkBufferView, len),
        .structures = push_array(arena, VkAccelerationStructureKHR, len),
        .structure_writes = push_array(arena, VkWriteDescriptorSetAccelerationStructureKHR, len),
    };
    VkDescriptorSet *sets =
        push_array(arena, VkDescriptorSet, GIR_MAX(pipeline->set_layouts_len, 1));
    for (u32 set = 0; set < pipeline->set_layouts_len; ++set) {
        const GIR_BOOL is_bindless = pipeline->has_bindless_set && set == pipeline->bindless_set;
        if (is_bindless || !gir_vulkan_set_is_read(pipeline, set)) {
            continue;
        }

        GirResult result = gir_vulkan_allocate_set(frame, pipeline->set_layouts[set], &sets[set]);
        if (result != GIR_SUCCESS) {
            return result;
        }

        for (u32 i = 0; i < descriptors_len; ++i) {
            const GirDriverDescriptor *descriptor = &descriptors[i];
            const GirDescriptorBinding *binding =
                descriptor->set == set ? gir_vulkan_find_binding(pipeline, set, descriptor->binding)
                                       : GIR_NULLPTR;
            if (!binding) {
                continue;
            }

            result =
                gir_vulkan_write_descriptor(frame, descriptor, binding->type, sets[set], &writes);
            if (result != GIR_SUCCESS) {
                return result;
            }
        }
    }

    if (writes.len != 0) {
        context->fn
            .vkUpdateDescriptorSets(context->device, writes.len, writes.writes, 0, GIR_NULLPTR);
    }

    const VkCommandBuffer buffer = gir_vulkan_command_buffer(frame, list);
    for (u32 set = 0; set < pipeline->set_layouts_len; ++set) {
        if (!sets[set]) {
            continue;
        }

        context->fn.vkCmdBindDescriptorSets(
            buffer,
            pipeline->bind_point,
            pipeline->layout,
            set,
            1,
            &sets[set],
            0,
            GIR_NULLPTR
        );
    }

    return GIR_SUCCESS;
}
