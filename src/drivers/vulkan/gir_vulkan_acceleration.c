#include "gir_vulkan.h"

#include <stdint.h>

GirQueryPool
gir_vulkan_query_pool(VkQueryPool pool, GirQueryType type, u32 count) {
    return (GirQueryPool){
        .external = {.handle = (u64)(uintptr_t)pool},
        .type = type,
        .count = count,
    };
}

static GIR_BOOL
gir_vulkan_has_acceleration(const GirDriverFrame *frame) {
    return (frame->context->features & GIR_VULKAN_FEATURE_ACCELERATION_STRUCTURE) != 0;
}

GirResult
gir_vulkan_create_query_pool(
    GirDriverFrame *frame, GirQueryType type, u32 count, GirQueryPool *pool
) {
    GirVulkanContext *context = frame->context;
    if (count == 0) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    VkQueryType query_type;
    switch (type) {
    case GIR_QUERY_TYPE_TIMESTAMP: query_type = VK_QUERY_TYPE_TIMESTAMP; break;
    case GIR_QUERY_TYPE_OCCLUSION: query_type = VK_QUERY_TYPE_OCCLUSION; break;
    case GIR_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE:
        query_type = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR;
        break;
    case GIR_QUERY_TYPE_ACCELERATION_STRUCTURE_SERIALIZATION_SIZE:
        query_type = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_SERIALIZATION_SIZE_KHR;
        break;
    default: return GIR_ERROR_UNSUPPORTED;
    }

    if (query_type != VK_QUERY_TYPE_TIMESTAMP && query_type != VK_QUERY_TYPE_OCCLUSION &&
        !gir_vulkan_has_acceleration(frame)) {
        return GIR_ERROR_UNSUPPORTED;
    }

    const VkQueryPoolCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
        .queryType = query_type,
        .queryCount = count,
    };
    VkQueryPool handle = VK_NULL_HANDLE;
    VkResult result = context->fn.vkCreateQueryPool(context->device, &info, GIR_NULLPTR, &handle);
    if (result != VK_SUCCESS) {
        return gir_vulkan_result(result);
    }

    gir_array_push(frame->cache_arena, &frame->query_pools, handle);
    *pool = gir_vulkan_query_pool(handle, type, count);

    return GIR_SUCCESS;
}

void
gir_vulkan_destroy_query_pools(GirDriverFrame *frame) {
    GirVulkanContext *context = frame->context;
    for (u32 i = 0; i < frame->query_pools.len; i++) {
        context->fn.vkDestroyQueryPool(context->device, frame->query_pools.data[i], GIR_NULLPTR);
    }

    frame->query_pools.len = 0;
}

static GIR_BOOL
gir_vulkan_patch_geometry(
    VkAccelerationStructureGeometryKHR *geometry, const GirAccelerationStructurePatch *patch
) {
    switch (patch->kind) {
    case GIR_ACCELERATION_STRUCTURE_ADDRESS_VERTICES:
    case GIR_ACCELERATION_STRUCTURE_ADDRESS_INDICES:
    case GIR_ACCELERATION_STRUCTURE_ADDRESS_TRANSFORM:
        if (geometry->geometryType != VK_GEOMETRY_TYPE_TRIANGLES_KHR) {
            return false;
        }

        if (patch->kind == GIR_ACCELERATION_STRUCTURE_ADDRESS_VERTICES) {
            geometry->geometry.triangles.vertexData.deviceAddress = patch->address;
        } else if (patch->kind == GIR_ACCELERATION_STRUCTURE_ADDRESS_INDICES) {
            geometry->geometry.triangles.indexData.deviceAddress = patch->address;
        } else {
            geometry->geometry.triangles.transformData.deviceAddress = patch->address;
        }

        return true;
    case GIR_ACCELERATION_STRUCTURE_ADDRESS_AABBS:
        if (geometry->geometryType != VK_GEOMETRY_TYPE_AABBS_KHR) {
            return false;
        }

        geometry->geometry.aabbs.data.deviceAddress = patch->address;

        return true;
    case GIR_ACCELERATION_STRUCTURE_ADDRESS_INSTANCES:
        if (geometry->geometryType != VK_GEOMETRY_TYPE_INSTANCES_KHR) {
            return false;
        }

        geometry->geometry.instances.data.deviceAddress = patch->address;

        return true;
    default: return false;
    }
}

GirResult
gir_vulkan_cmd_build_acceleration_structure(
    GirDriverFrame *frame, GirCommandList list, const void *builds, u32 build_index,
    const GirAccelerationStructurePatch *patches, u32 patches_len
) {
    GirVulkanContext *context = frame->context;
    if (!gir_vulkan_has_acceleration(frame)) {
        return GIR_ERROR_UNSUPPORTED;
    }

    const GirVulkanAccelerationStructureBuild *build =
        &((const GirVulkanAccelerationStructureBuild *)builds)[build_index];
    VkAccelerationStructureBuildGeometryInfoKHR info = build->info;
    const u32 geometries_len = info.geometryCount;
    if (geometries_len != 0 && (!build->ranges || (!info.pGeometries && !info.ppGeometries))) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    VkAccelerationStructureGeometryKHR *geometries =
        push_array(frame->arena, VkAccelerationStructureGeometryKHR, GIR_MAX(geometries_len, 1));
    for (u32 i = 0; i < geometries_len; i++) {
        geometries[i] = info.pGeometries ? info.pGeometries[i] : *info.ppGeometries[i];
    }

    info.pGeometries = geometries;
    info.ppGeometries = GIR_NULLPTR;

    for (u32 i = 0; i < patches_len; i++) {
        const GirAccelerationStructurePatch *patch = &patches[i];
        if (patch->kind == GIR_ACCELERATION_STRUCTURE_ADDRESS_SCRATCH) {
            if (patch->address % context->scratch_alignment != 0) {
                return GIR_ERROR_INVALID_PROGRAM;
            }

            info.scratchData.deviceAddress = patch->address;
            continue;
        }

        if (patch->geometry_index >= geometries_len ||
            !gir_vulkan_patch_geometry(&geometries[patch->geometry_index], patch)) {
            return GIR_ERROR_INVALID_PROGRAM;
        }
    }

    const VkAccelerationStructureBuildRangeInfoKHR *ranges = build->ranges;
    context->fn.vkCmdBuildAccelerationStructuresKHR(
        gir_vulkan_command_buffer(frame, list),
        1,
        &info,
        &ranges
    );

    return GIR_SUCCESS;
}

void
gir_vulkan_cmd_write_acceleration_structure_properties(
    GirDriverFrame *frame, GirCommandList list, const GirExternalAccelerationStructure *structure,
    const GirQueryPool *pool, u32 query
) {
    GirVulkanContext *context = frame->context;
    if (!gir_vulkan_has_acceleration(frame)) {
        gir_vulkan_fail(frame, GIR_ERROR_UNSUPPORTED);

        return;
    }

    VkQueryType type;
    if (pool->type == GIR_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE) {
        type = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR;
    } else if (pool->type == GIR_QUERY_TYPE_ACCELERATION_STRUCTURE_SERIALIZATION_SIZE) {
        type = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_SERIALIZATION_SIZE_KHR;
    } else {
        gir_vulkan_fail(frame, GIR_ERROR_INVALID_PROGRAM);

        return;
    }

    if (query >= pool->count) {
        gir_vulkan_fail(frame, GIR_ERROR_INVALID_PROGRAM);

        return;
    }

    const VkCommandBuffer command_buffer = gir_vulkan_command_buffer(frame, list);
    const VkQueryPool query_pool = (VkQueryPool)(uintptr_t)pool->external.handle;
    const VkAccelerationStructureKHR handle =
        (VkAccelerationStructureKHR)(uintptr_t)structure->handle;
    context->fn.vkCmdResetQueryPool(command_buffer, query_pool, query, 1);
    context->fn.vkCmdWriteAccelerationStructuresPropertiesKHR(
        command_buffer,
        1,
        &handle,
        type,
        query_pool,
        query
    );
}

void
gir_vulkan_cmd_copy_acceleration_structure(
    GirDriverFrame *frame, GirCommandList list, const GirExternalAccelerationStructure *src,
    const GirExternalAccelerationStructure *dst, GirAccelerationStructureCopyMode mode
) {
    GirVulkanContext *context = frame->context;
    if (!gir_vulkan_has_acceleration(frame)) {
        gir_vulkan_fail(frame, GIR_ERROR_UNSUPPORTED);

        return;
    }

    const VkCopyAccelerationStructureInfoKHR info = {
        .sType = VK_STRUCTURE_TYPE_COPY_ACCELERATION_STRUCTURE_INFO_KHR,
        .src = (VkAccelerationStructureKHR)(uintptr_t)src->handle,
        .dst = (VkAccelerationStructureKHR)(uintptr_t)dst->handle,
        .mode = mode == GIR_ACCELERATION_STRUCTURE_COPY_MODE_COMPACT
                    ? VK_COPY_ACCELERATION_STRUCTURE_MODE_COMPACT_KHR
                    : VK_COPY_ACCELERATION_STRUCTURE_MODE_CLONE_KHR,
    };
    context->fn.vkCmdCopyAccelerationStructureKHR(gir_vulkan_command_buffer(frame, list), &info);
}
