#ifndef GIR_VULKAN_H
#define GIR_VULKAN_H

#include "gir/gir_driver.h"

#include <vulkan/vulkan_core.h>

GIR_EXTERN_C_BEGIN

typedef struct GirVulkanContext GirVulkanContext;

// What the device was created with. It needs Vulkan 1.1, and dynamicRendering (Vulkan 1.3 or
// VK_KHR_dynamic_rendering) under GIR_EXECUTION_MODEL_DYNAMIC_RENDERING.
// The driver does not check the optional core features a program or its shaders use, such as
// wideLines, multiDrawIndirect, drawIndirectCount, indexTypeUint8, multiview, tessellationShader,
// or maintenance4 for LocalSizeId: the device needs them enabled.
enum GirVulkanFeature {
    GIR_VULKAN_FEATURE_NONE = 0,
    GIR_VULKAN_FEATURE_BUFFER_DEVICE_ADDRESS = 1 << 0,
    // VK_EXT_debug_utils on the instance
    GIR_VULKAN_FEATURE_DEBUG_UTILS = 1 << 1,
    GIR_VULKAN_FEATURE_MESH_SHADER = 1 << 2,
    // VK_KHR_acceleration_structure, which needs GIR_VULKAN_FEATURE_BUFFER_DEVICE_ADDRESS too
    GIR_VULKAN_FEATURE_ACCELERATION_STRUCTURE = 1 << 3,
    // VK_KHR_ray_tracing_pipeline, which needs GIR_VULKAN_FEATURE_ACCELERATION_STRUCTURE too
    GIR_VULKAN_FEATURE_RAY_TRACING_PIPELINE = 1 << 4,
    // synchronization2, from Vulkan 1.3 or VK_KHR_synchronization2. Without it barriers and submits
    // use the original commands.
    GIR_VULKAN_FEATURE_SYNCHRONIZATION_2 = 1 << 5,
    // Vulkan 1.2 or VK_KHR_create_renderpass2. Without it render passes use the original commands.
    GIR_VULKAN_FEATURE_RENDER_PASS_2 = 1 << 6,
    // timelineSemaphore, from Vulkan 1.2 or VK_KHR_timeline_semaphore. Without it frames are paced
    // by fences and the waits between submits use binary semaphores.
    GIR_VULKAN_FEATURE_TIMELINE_SEMAPHORE = 1 << 7,
};
typedef enum GirVulkanFeature GirVulkanFeature;

typedef struct GirVulkanQueue GirVulkanQueue;
struct GirVulkanQueue {
    VkQueue queue;
    u32 family;
};

typedef struct GirVulkanContextInfo GirVulkanContextInfo;
struct GirVulkanContextInfo {
    VkInstance instance;
    VkPhysicalDevice physical_device;
    VkDevice device;
    PFN_vkGetInstanceProcAddr get_instance_proc_addr;
    GirVulkanQueue graphics;
    // A null queue runs its work on graphics.
    GirVulkanQueue compute;
    GirVulkanQueue transfer;
    GirVulkanFeature features;
    // Exactly one rendering model and at least one descriptor model. GIR_EXECUTION_MODEL_NONE means
    // dynamic rendering with descriptor sets.
    GirExecutionModel execution_model;
    // 0 means 2
    u32 frames_in_flight;
};

// A context and its driver are used from one thread at a time.
GirResult gir_vulkan_context_new(const GirVulkanContextInfo *info, GirVulkanContext **context);
// Waits for the context's work to finish first.
void gir_vulkan_context_free(GirVulkanContext *context);
GirResult gir_vulkan_wait_idle(GirVulkanContext *context);
GirDriver gir_vulkan_driver(GirVulkanContext *context);

// Host visible memory is always coherent. A resource is destroyed right away, so no frame in flight
// may still use it.
GirResult
gir_vulkan_create_buffer(GirVulkanContext *context, const GirBufferInfo *info, GirBuffer *buffer);
void gir_vulkan_destroy_buffer(GirVulkanContext *context, const GirBuffer *buffer);
GirResult
gir_vulkan_create_image(GirVulkanContext *context, const GirImageInfo *info, GirImage *image);
void gir_vulkan_destroy_image(GirVulkanContext *context, const GirImage *image);
// GIR_NULLPTR unless gir allocated the buffer in host visible memory.
void *gir_vulkan_buffer_mapped(const GirBuffer *buffer);

// Resources owned elsewhere.
GirBuffer gir_vulkan_buffer(VkBuffer buffer, u64 offset, u64 size);
GirImage gir_vulkan_image(VkImage image, const GirImageInfo *info);

// One build description, for gir_program_set_acceleration_structure_builds. The driver copies it
// and writes the device addresses the module patches before recording it: the vertex, index and
// transform data or AABBs of geometry geometry_index, the instances of an instance geometry, or
// the scratch data. Everything else is used as given. The geometries come from pGeometries or
// ppGeometries.
typedef struct GirVulkanAccelerationStructureBuild GirVulkanAccelerationStructureBuild;
struct GirVulkanAccelerationStructureBuild {
    VkAccelerationStructureBuildGeometryInfoKHR info;
    // one per geometry
    const VkAccelerationStructureBuildRangeInfoKHR *ranges;
};

// A query pool owned elsewhere, for gir_program_set_query_pool.
GirQueryPool gir_vulkan_query_pool(VkQueryPool pool, GirQueryType type, u32 count);

typedef struct GirVulkanSwapchainInfo GirVulkanSwapchainInfo;
struct GirVulkanSwapchainInfo {
    VkSwapchainKHR swapchain;
    // what the swapchain was created with
    GirFormat format;
    GirExtent2D extent;
    // 0 means 1
    u32 layer_count;
    GirImageUsage usage;
};

// A swapchain the application created, on a device with VK_KHR_swapchain enabled. Its images are
// presented from the queue of the submit that presents them, which must support presenting to its
// surface. To recreate it, release it and import the new one.
GirResult gir_vulkan_import_swapchain(
    GirVulkanContext *context, const GirVulkanSwapchainInfo *info, GirExternalSwapchain *swapchain
);
// Waits for the context's work to finish first. The application destroys the swapchain itself.
void gir_vulkan_release_swapchain(GirVulkanContext *context, const GirExternalSwapchain *swapchain);

VkBuffer gir_vulkan_buffer_handle(const GirBuffer *buffer);
VkImage gir_vulkan_image_handle(const GirImage *image);
VkFormat gir_vulkan_format(const GirVulkanContext *context, GirFormat format);

GIR_EXTERN_C_END

#endif
