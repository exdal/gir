#ifndef GIR_VULKAN_H
#define GIR_VULKAN_H

#include "gir/gir_driver.h"

#include <vulkan/vulkan_core.h>

GIR_EXTERN_C_BEGIN

typedef struct GirVulkanContext GirVulkanContext;

// needs Vulkan 1.1, dynamicRendering under GIR_EXECUTION_MODEL_DYNAMIC_RENDERING
// optional core features programs use are not checked, the device must enable them
enum GirVulkanFeature {
    GIR_VULKAN_FEATURE_NONE = 0,
    GIR_VULKAN_FEATURE_BUFFER_DEVICE_ADDRESS = 1 << 0,
    GIR_VULKAN_FEATURE_DEBUG_UTILS = 1 << 1,
    GIR_VULKAN_FEATURE_MESH_SHADER = 1 << 2,
    // VK_KHR_acceleration_structure, which needs GIR_VULKAN_FEATURE_BUFFER_DEVICE_ADDRESS too
    GIR_VULKAN_FEATURE_ACCELERATION_STRUCTURE = 1 << 3,
    // VK_KHR_ray_tracing_pipeline, which needs GIR_VULKAN_FEATURE_ACCELERATION_STRUCTURE too
    GIR_VULKAN_FEATURE_RAY_TRACING_PIPELINE = 1 << 4,
    // without it barriers and submits use the original commands
    GIR_VULKAN_FEATURE_SYNCHRONIZATION_2 = 1 << 5,
    // without it render passes use the original commands
    GIR_VULKAN_FEATURE_RENDER_PASS_2 = 1 << 6,
    // without it frames are paced by fences and submits wait on binary semaphores
    GIR_VULKAN_FEATURE_TIMELINE_SEMAPHORE = 1 << 7,
};
typedef enum GirVulkanFeature GirVulkanFeature;

typedef struct GirVulkanQueue GirVulkanQueue;
struct GirVulkanQueue {
    VkQueue queue;
    u32 family;
};

// hears of passes as a submit records them, which is where a profiler writes its timestamps
// called on the submitting thread, may not call into gir, and any hook may be null
typedef struct GirVulkanProfiler GirVulkanProfiler;
struct GirVulkanProfiler {
    void *user;
    // around every pass that has a name, both outside of rendering
    // passes do not nest, and queue is the one commands is submitted to
    void (*begin_pass)(void *user, VkQueue queue, VkCommandBuffer commands, const char *name);
    void (*end_pass)(void *user, VkQueue queue, VkCommandBuffer commands);
    // after the last pass of a frame, is_submitted is false when none of them will run
    // a frame that fails inside a pass comes here without its end_pass
    void (*end_frame)(void *user, GIR_BOOL is_submitted);
};

typedef struct GirVulkanContextInfo GirVulkanContextInfo;
struct GirVulkanContextInfo {
    VkInstance instance;
    VkPhysicalDevice physical_device;
    VkDevice device;
    PFN_vkGetInstanceProcAddr get_instance_proc_addr;
    GirVulkanQueue graphics;
    // a null queue runs its work on graphics
    GirVulkanQueue compute;
    GirVulkanQueue transfer;
    GirVulkanFeature features;
    // GIR_EXECUTION_MODEL_NONE means dynamic rendering with descriptor sets
    GirExecutionModel execution_model;
    // 0 means 2
    u32 frames_in_flight;
    // what user points at must outlive the context
    GirVulkanProfiler profiler;
};

GirResult gir_vulkan_context_new(const GirVulkanContextInfo *info, GirVulkanContext **context);
// waits for the context's work to finish first
void gir_vulkan_context_free(GirVulkanContext *context);
GirResult gir_vulkan_wait_idle(GirVulkanContext *context);
GirDriver gir_vulkan_driver(GirVulkanContext *context);

GirBuffer gir_vulkan_buffer(VkBuffer buffer, u64 offset, u64 size);
GirImage gir_vulkan_image(VkImage image, const GirImageInfo *info);

// the driver copies it and writes the device addresses the module patches before recording
typedef struct GirVulkanAccelerationStructureBuild GirVulkanAccelerationStructureBuild;
struct GirVulkanAccelerationStructureBuild {
    VkAccelerationStructureBuildGeometryInfoKHR info;
    // one per geometry
    const VkAccelerationStructureBuildRangeInfoKHR *ranges;
};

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

// needs VK_KHR_swapchain and presents from the submitting queue, which must support the surface
GirResult gir_vulkan_import_swapchain(
    GirVulkanContext *context, const GirVulkanSwapchainInfo *info, GirExternalSwapchain *swapchain
);
// waits for the context's work to finish first
// the application destroys the swapchain itself
void gir_vulkan_release_swapchain(GirVulkanContext *context, const GirExternalSwapchain *swapchain);

VkBuffer gir_vulkan_buffer_handle(const GirBuffer *buffer);
VkImage gir_vulkan_image_handle(const GirImage *image);
VkFormat gir_vulkan_format(const GirVulkanContext *context, GirFormat format);

GIR_EXTERN_C_END

#endif
