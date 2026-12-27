#ifndef GIR_VULKAN_PRIVATE_H
#define GIR_VULKAN_PRIVATE_H

#include "base/gir_arena.h"
#include "base/gir_array.h"
#include "base/gir_os.h"
#include "base/gir_virtual_block.h"
#include "gir/gir_vulkan.h"
#include "ir/gir_reflection.h"

#define GIR_VULKAN_QUEUES       3
#define GIR_VULKAN_BLOCK_SIZE   GIR_MB(64)
#define GIR_VULKAN_SEGMENT_SIZE GIR_MB(16)
#define GIR_VULKAN_IDLE_FRAMES  16
#define GIR_VULKAN_VIEW_FORMATS 8
#define GIR_VULKAN_LOCATIONS    3

typedef struct GirVulkanFunctions GirVulkanFunctions;
struct GirVulkanFunctions {
    PFN_vkGetDeviceProcAddr vkGetDeviceProcAddr;
    PFN_vkGetPhysicalDeviceProperties2 vkGetPhysicalDeviceProperties2;
    PFN_vkGetPhysicalDeviceMemoryProperties vkGetPhysicalDeviceMemoryProperties;
    PFN_vkGetPhysicalDeviceFormatProperties vkGetPhysicalDeviceFormatProperties;
    PFN_vkGetPhysicalDeviceQueueFamilyProperties vkGetPhysicalDeviceQueueFamilyProperties;

    PFN_vkDeviceWaitIdle vkDeviceWaitIdle;
    PFN_vkQueueSubmit vkQueueSubmit;
    PFN_vkCreateSemaphore vkCreateSemaphore;
    PFN_vkDestroySemaphore vkDestroySemaphore;
    PFN_vkCreateFence vkCreateFence;
    PFN_vkDestroyFence vkDestroyFence;
    PFN_vkWaitForFences vkWaitForFences;
    PFN_vkResetFences vkResetFences;
    PFN_vkGetFenceStatus vkGetFenceStatus;
    PFN_vkCreateCommandPool vkCreateCommandPool;
    PFN_vkDestroyCommandPool vkDestroyCommandPool;
    PFN_vkResetCommandPool vkResetCommandPool;
    PFN_vkAllocateCommandBuffers vkAllocateCommandBuffers;
    PFN_vkBeginCommandBuffer vkBeginCommandBuffer;
    PFN_vkEndCommandBuffer vkEndCommandBuffer;
    PFN_vkCreateBuffer vkCreateBuffer;
    PFN_vkDestroyBuffer vkDestroyBuffer;
    PFN_vkCreateImage vkCreateImage;
    PFN_vkDestroyImage vkDestroyImage;
    PFN_vkGetBufferMemoryRequirements vkGetBufferMemoryRequirements;
    PFN_vkGetImageMemoryRequirements vkGetImageMemoryRequirements;
    PFN_vkAllocateMemory vkAllocateMemory;
    PFN_vkFreeMemory vkFreeMemory;
    PFN_vkMapMemory vkMapMemory;
    PFN_vkBindBufferMemory vkBindBufferMemory;
    PFN_vkBindImageMemory vkBindImageMemory;

    PFN_vkCmdPipelineBarrier vkCmdPipelineBarrier;
    PFN_vkCmdCopyBuffer vkCmdCopyBuffer;
    PFN_vkCmdFillBuffer vkCmdFillBuffer;
    PFN_vkCmdUpdateBuffer vkCmdUpdateBuffer;
    PFN_vkCmdCopyImage vkCmdCopyImage;
    PFN_vkCmdBlitImage vkCmdBlitImage;
    PFN_vkCmdResolveImage vkCmdResolveImage;
    PFN_vkCmdCopyBufferToImage vkCmdCopyBufferToImage;
    PFN_vkCmdCopyImageToBuffer vkCmdCopyImageToBuffer;
    PFN_vkCmdClearColorImage vkCmdClearColorImage;
    PFN_vkCmdClearDepthStencilImage vkCmdClearDepthStencilImage;
    PFN_vkCreateQueryPool vkCreateQueryPool;
    PFN_vkDestroyQueryPool vkDestroyQueryPool;
    PFN_vkCmdResetQueryPool vkCmdResetQueryPool;
    PFN_vkCreateShaderModule vkCreateShaderModule;
    PFN_vkDestroyShaderModule vkDestroyShaderModule;
    PFN_vkCreateDescriptorSetLayout vkCreateDescriptorSetLayout;
    PFN_vkDestroyDescriptorSetLayout vkDestroyDescriptorSetLayout;
    PFN_vkCreatePipelineLayout vkCreatePipelineLayout;
    PFN_vkDestroyPipelineLayout vkDestroyPipelineLayout;
    PFN_vkCreateComputePipelines vkCreateComputePipelines;
    PFN_vkDestroyPipeline vkDestroyPipeline;
    PFN_vkCreateDescriptorPool vkCreateDescriptorPool;
    PFN_vkDestroyDescriptorPool vkDestroyDescriptorPool;
    PFN_vkResetDescriptorPool vkResetDescriptorPool;
    PFN_vkAllocateDescriptorSets vkAllocateDescriptorSets;
    PFN_vkUpdateDescriptorSets vkUpdateDescriptorSets;
    PFN_vkCreateImageView vkCreateImageView;
    PFN_vkDestroyImageView vkDestroyImageView;
    PFN_vkCmdBindPipeline vkCmdBindPipeline;
    PFN_vkCmdBindDescriptorSets vkCmdBindDescriptorSets;
    PFN_vkCmdPushConstants vkCmdPushConstants;
    PFN_vkCmdDispatch vkCmdDispatch;
    PFN_vkCmdDispatchIndirect vkCmdDispatchIndirect;
    PFN_vkCreateGraphicsPipelines vkCreateGraphicsPipelines;
    PFN_vkCreateRenderPass vkCreateRenderPass;
    PFN_vkDestroyRenderPass vkDestroyRenderPass;
    PFN_vkCreateFramebuffer vkCreateFramebuffer;
    PFN_vkDestroyFramebuffer vkDestroyFramebuffer;
    PFN_vkCmdBeginRenderPass vkCmdBeginRenderPass;
    PFN_vkCmdEndRenderPass vkCmdEndRenderPass;
    PFN_vkCmdSetViewport vkCmdSetViewport;
    PFN_vkCmdSetScissor vkCmdSetScissor;
    PFN_vkCmdSetDepthBias vkCmdSetDepthBias;
    PFN_vkCmdBindVertexBuffers vkCmdBindVertexBuffers;
    PFN_vkCmdBindIndexBuffer vkCmdBindIndexBuffer;
    PFN_vkCmdDraw vkCmdDraw;
    PFN_vkCmdDrawIndexed vkCmdDrawIndexed;
    PFN_vkCmdDrawIndirect vkCmdDrawIndirect;
    PFN_vkCmdDrawIndexedIndirect vkCmdDrawIndexedIndirect;

    // core or extension entry points, null when unsupported
    // these need GIR_VULKAN_FEATURE_SYNCHRONIZATION_2
    PFN_vkQueueSubmit2 vkQueueSubmit2;
    PFN_vkCmdPipelineBarrier2 vkCmdPipelineBarrier2;
    // GIR_VULKAN_FEATURE_RENDER_PASS_2
    PFN_vkCreateRenderPass2 vkCreateRenderPass2;
    PFN_vkCmdBeginRenderPass2 vkCmdBeginRenderPass2;
    PFN_vkCmdEndRenderPass2 vkCmdEndRenderPass2;
    // GIR_VULKAN_FEATURE_TIMELINE_SEMAPHORE
    PFN_vkWaitSemaphores vkWaitSemaphores;
    PFN_vkGetSemaphoreCounterValue vkGetSemaphoreCounterValue;
    // GIR_EXECUTION_MODEL_DYNAMIC_RENDERING
    PFN_vkCmdBeginRendering vkCmdBeginRendering;
    PFN_vkCmdEndRendering vkCmdEndRendering;
    // GIR_VULKAN_FEATURE_BUFFER_DEVICE_ADDRESS
    PFN_vkGetBufferDeviceAddress vkGetBufferDeviceAddress;
    // GIR_VULKAN_FEATURE_ACCELERATION_STRUCTURE
    PFN_vkCmdBuildAccelerationStructuresKHR vkCmdBuildAccelerationStructuresKHR;
    PFN_vkCmdCopyAccelerationStructureKHR vkCmdCopyAccelerationStructureKHR;
    PFN_vkCmdWriteAccelerationStructuresPropertiesKHR vkCmdWriteAccelerationStructuresPropertiesKHR;
    // GIR_VULKAN_FEATURE_RAY_TRACING_PIPELINE
    PFN_vkCreateRayTracingPipelinesKHR vkCreateRayTracingPipelinesKHR;
    PFN_vkGetRayTracingShaderGroupHandlesKHR vkGetRayTracingShaderGroupHandlesKHR;
    PFN_vkCmdTraceRaysKHR vkCmdTraceRaysKHR;
    // GIR_VULKAN_FEATURE_MESH_SHADER
    PFN_vkCmdDrawMeshTasksEXT vkCmdDrawMeshTasksEXT;
    PFN_vkCmdDrawMeshTasksIndirectEXT vkCmdDrawMeshTasksIndirectEXT;
    // needs what vkCmdDrawIndirectCount does on top
    PFN_vkCmdDrawMeshTasksIndirectCountEXT vkCmdDrawMeshTasksIndirectCountEXT;
    // Vulkan 1.2 or VK_KHR_draw_indirect_count, which the device may lack
    PFN_vkCmdDrawIndirectCount vkCmdDrawIndirectCount;
    PFN_vkCmdDrawIndexedIndirectCount vkCmdDrawIndexedIndirectCount;
    // VK_KHR_swapchain, which the device may not have enabled
    PFN_vkGetSwapchainImagesKHR vkGetSwapchainImagesKHR;
    PFN_vkAcquireNextImageKHR vkAcquireNextImageKHR;
    PFN_vkQueuePresentKHR vkQueuePresentKHR;

    // null without GIR_VULKAN_FEATURE_DEBUG_UTILS
    PFN_vkCmdBeginDebugUtilsLabelEXT vkCmdBeginDebugUtilsLabelEXT;
    PFN_vkCmdEndDebugUtilsLabelEXT vkCmdEndDebugUtilsLabelEXT;
    PFN_vkSetDebugUtilsObjectNameEXT vkSetDebugUtilsObjectNameEXT;
};

// one VkDeviceMemory, buffers and images never share one so granularity does not apply
// a dedicated block holds one resource and has no virtual block
typedef struct GirVulkanBlock GirVulkanBlock;
struct GirVulkanBlock {
    VkDeviceMemory memory;
    GirVirtualBlock *virtual_block;
    u8 *mapped;
    u64 size;
    u32 type;
    GIR_BOOL is_image;
    GirVulkanBlock *prev;
    GirVulkanBlock *next;
};

typedef struct GirVulkanMemory GirVulkanMemory;
struct GirVulkanMemory {
    GirVulkanBlock *block;
    GirVirtualAllocation allocation;
    u64 offset;
};

typedef struct GirVulkanView GirVulkanView;
struct GirVulkanView {
    VkImage image;
    VkFormat format;
    VkImageViewType type;
    VkImageSubresourceRange range;
    VkImageView view;
};

// a view kept from its first use until its image is destroyed
typedef struct GirVulkanViewNode GirVulkanViewNode;
struct GirVulkanViewNode {
    GirVulkanView view;
    GirVulkanViewNode *next;
};

typedef struct GirVulkanResource GirVulkanResource;
struct GirVulkanResource {
    GirVulkanMemory memory;
    VkBuffer buffer;
    VkImage image;
    // at the start of the buffer, null unless host visible
    u8 *mapped;
    // the image's views, under the context's mutex
    GirVulkanViewNode *views;
    GirVulkanResource *next_free;
};

// a device resource freed while frames may still use it
typedef struct GirVulkanGarbage GirVulkanGarbage;
struct GirVulkanGarbage {
    GirVulkanResource *resource;
    // frames numbered up to this were begun before the free
    u64 begun;
    // of those, the ones open at the free and not yet submitted or aborted
    u32 open;
    // per queue, the value whose completion the free waits for
    u64 values[GIR_VULKAN_QUEUES];
    GirVulkanGarbage *next;
};

typedef struct GirVulkanQueueState GirVulkanQueueState;
struct GirVulkanQueueState {
    VkQueue queue;
    u32 family;
    // the stages its family runs, which a barrier recorded on it may name
    VkPipelineStageFlags2 stages;
    // with GIR_VULKAN_FEATURE_TIMELINE_SEMAPHORE
    VkSemaphore timeline;
    // the last value submitted, which without timelines counts the queue's fenced batches
    u64 value;
};

typedef struct GirVulkanCommandPool GirVulkanCommandPool;
struct GirVulkanCommandPool {
    VkCommandPool pool;
    u32 family;
    GIR_ARRAY(VkCommandBuffer) buffers;
    u32 used;
};

typedef struct GirVulkanList GirVulkanList;
struct GirVulkanList {
    VkCommandBuffer buffer;
    u32 queue;
    GirDomainFlag domain;
    GIR_BOOL is_ended;
    // a rendering scope is open, so draws and its end are recorded
    GIR_BOOL is_rendering;
    // a ray tracing pipeline is bound, with regions for ray generation, miss, hit and callable
    GIR_BOOL has_ray_tracing;
    VkStridedDeviceAddressRegionKHR regions[4];
};

typedef struct GirVulkanSegment GirVulkanSegment;
struct GirVulkanSegment {
    GirVulkanResource *resource;
    GirVirtualBlock *linear;
    GirMemoryLocation location;
    u64 last_use;
};

typedef struct GirVulkanImageKey GirVulkanImageKey;
struct GirVulkanImageKey {
    GirExtent3D extent;
    GirFormat format;
    GirImageUsage usage;
    GirImageType image_type;
    GirImageFlags flags;
    u32 mip_levels;
    u32 array_layers;
    GirSamples samples;
    GirMemoryLocation location;
    u32 view_formats_len;
    GirFormat view_formats[GIR_VULKAN_VIEW_FORMATS];
    GIR_BOOL is_concurrent;
};

// the n-th image of a shape a frame asks for is the n-th cached one of that shape
typedef struct GirVulkanCachedImage GirVulkanCachedImage;
struct GirVulkanCachedImage {
    GirVulkanImageKey key;
    GirVulkanResource *resource;
    u64 last_use;
    GIR_BOOL is_used;
};

typedef struct GirVulkanFramebuffer GirVulkanFramebuffer;
struct GirVulkanFramebuffer {
    VkRenderPass render_pass;
    u32 views_len;
    VkImageView *views;
    u32 width;
    u32 height;
    u32 layers;
    VkFramebuffer framebuffer;
};

typedef struct GirVulkanSwapchain GirVulkanSwapchain;
struct GirVulkanSwapchain {
    Arena *arena;
    VkSwapchainKHR swapchain;
    GirFormat format;
    GirExtent2D extent;
    u32 layer_count;
    GirImageUsage usage;
    u32 images_len;
    VkImage *images;
    // one per image, signaled by the batch that presents it and waited on by the present
    // the image is acquired again only after that wait, so the semaphore is free by then
    VkSemaphore *presents;
    // one list per image, under the context's mutex
    GirVulkanViewNode **views;
    // the context's imported swapchains, under its mutex
    GirVulkanSwapchain *next;
};

typedef struct GirVulkanAcquire GirVulkanAcquire;
struct GirVulkanAcquire {
    GirVulkanSwapchain *swapchain;
    u32 image_index;
    // a binary semaphore of the frame, which the acquire signals
    VkSemaphore semaphore;
    // whether a batch that waits on the semaphore went out
    GIR_BOOL is_waited;
    GIR_BOOL is_presented;
};

struct GirDriverFrame {
    GirVulkanContext *context;
    GirDriverRing *ring;
    // cleared when the frame is begun again
    Arena *arena;
    // holds what outlives one use of the frame
    Arena *cache_arena;
    u64 index;
    // its number among the frames of every ring, given when begun
    u64 serial;
    // per queue, the value its last submit there reached, or without timelines its fence carries
    // left as is when the frame is reused
    u64 reached[GIR_VULKAN_QUEUES];
    // without them, the fence per queue its last batch there signals
    VkFence fences[GIR_VULKAN_QUEUES];
    GIR_BOOL is_fenced[GIR_VULKAN_QUEUES];
    // binary semaphores for acquires and, without timelines, between batches
    // reused once the frame's work is done
    GIR_ARRAY(VkSemaphore) semaphores;
    u32 semaphores_used;
    // in the order of the frame's acquire_next_image calls
    GIR_ARRAY(GirVulkanAcquire) acquires;
    // an acquire or present that found a swapchain suboptimal, and the first present that failed
    // neither fails the frame's submits
    GIR_BOOL is_suboptimal;
    GirResult present_result;
    GirVulkanCommandPool pools[GIR_VULKAN_QUEUES];
    u32 pools_len;
    GIR_ARRAY(GirVulkanList) lists;
    GIR_ARRAY(GirVulkanSegment) segments;
    GIR_ARRAY(GirVulkanCachedImage) images;
    // images too unusual to cache, destroyed when the frame is reused
    GIR_ARRAY(GirVulkanResource *) dropped_images;
    // views of wrapped images, whose end gir does not see, destroyed when the frame is reused
    GIR_ARRAY(GirVulkanView) views;
    GIR_ARRAY(GirVulkanFramebuffer) framebuffers;
    // reset when the frame is reused
    // sets come from the one at descriptor_pool and those before it are full
    GIR_ARRAY(VkDescriptorPool) descriptor_pools;
    u32 descriptor_pool;
    // destroyed when the frame is reused
    GIR_ARRAY(VkQueryPool) query_pools;
    // set by commands that cannot report an error themselves
    GirResult result;
    GIR_BOOL is_recording;
};

struct GirDriverRing {
    GirVulkanContext *context;
    // holds the ring and its frames
    Arena *arena;
    u32 frames_len;
    GirDriverFrame *frames;
    // frames begun so far, the next takes the slot it gives
    u64 counter;
    // per queue, the value the ring's last submit there reached, which its next frame starts after
    u64 reached[GIR_VULKAN_QUEUES];
    GirDriverRing *next;
};

typedef struct GirVulkanShader GirVulkanShader;
struct GirVulkanShader {
    VkShaderModule module;
    VkShaderStageFlagBits stage;
    const char *entry_point;
};

typedef GIR_ARRAY(u8) GirVulkanBytes;

// bytes that tell apart what a VkPipeline or VkRenderPass was made from
typedef struct GirVulkanKey GirVulkanKey;
struct GirVulkanKey {
    u64 hash;
    u32 len;
    u8 *data;
};

typedef struct GirVulkanVariant GirVulkanVariant;
struct GirVulkanVariant {
    GirVulkanKey key;
    VkPipeline pipeline;
    // ray tracing only: the shader binding table and its regions, in GirVulkanList.regions order
    GirVulkanResource *table;
    VkStridedDeviceAddressRegionKHR regions[4];
};

typedef struct GirVulkanRenderPass GirVulkanRenderPass;
struct GirVulkanRenderPass {
    GirVulkanKey key;
    VkRenderPass render_pass;
};

typedef struct GirVulkanPipeline GirVulkanPipeline;
struct GirVulkanPipeline {
    // holds what the pipeline points at, null while the slot is free
    Arena *arena;
    GirPipelineId next_free;
    VkPipelineBindPoint bind_point;
    GirShaderStage stages;
    u32 shaders_len;
    GirVulkanShader *shaders;
    // its bindings are never null, so a pipeline with none still reads as known
    GirPipelineReflection reflection;
    GIR_BOOL has_bindless_set;
    u32 bindless_set;
    VkDescriptorSet bindless;
    // one per set up to the highest one used, the bindless set's belongs to the user
    u32 set_layouts_len;
    VkDescriptorSetLayout *set_layouts;
    VkPipelineLayout layout;
    VkShaderStageFlags push_constant_stages;
    // ray tracing only
    u32 groups_len;
    GirShaderGroup *groups;
    u32 max_recursion_depth;
    GIR_ARRAY(GirVulkanVariant) variants;
};

struct GirVulkanContext {
    Arena *arena;
    VkInstance instance;
    VkPhysicalDevice physical_device;
    VkDevice device;
    GirVulkanFunctions fn;
    GirVulkanFeature features;
    GirExecutionModel execution_model;
    GirVulkanProfiler profiler;
    VkPhysicalDeviceLimits limits;
    VkPhysicalDeviceMemoryProperties memory_properties;
    u64 scratch_alignment;
    // from VkPhysicalDeviceRayTracingPipelinePropertiesKHR, zero without the feature
    struct {
        u32 handle_size;
        u32 handle_alignment;
        u32 base_alignment;
        u32 max_recursion_depth;
        u32 max_stride;
    } ray_tracing;
    VkFormat d24_plus;
    VkFormat d24_plus_s8;
    GirVulkanQueueState queues[GIR_VULKAN_QUEUES];
    u32 queues_len;
    // graphics, compute and transfer to an index into queues
    u32 domain_queues[GIR_VULKAN_QUEUES];
    // guards the memory allocator, the garbage and the frame counts below
    // as device hooks run on any thread while the render thread records and submits
    GirMutex *mutex;
    // holds blocks, resources and garbage, apart from arena which the render thread uses
    Arena *memory_arena;
    GirVulkanBlock *blocks;
    GirVulkanResource *free_resources;
    GirVulkanGarbage *garbage;
    GirVulkanGarbage *free_garbage;
    u32 garbage_len;
    GirVulkanViewNode *free_views;
    GirVulkanSwapchain *swapchains;
    // vkCreateImageView calls, for tests
    u64 views_created;
    // frames begun over every ring, and those begun and not yet submitted or aborted
    u64 frames_begun;
    u32 frames_open;
    // per queue, the last value a submitted frame reached
    u64 submitted[GIR_VULKAN_QUEUES];
    u32 frames_in_flight;
    // the driver's own ring, also in rings
    GirDriverRing *ring;
    // every ring, as a list through next
    GirDriverRing *rings;
    // indexed by GirPipelineId, a pointer into it lasts until the next pipeline is created
    GIR_ARRAY(GirVulkanPipeline) pipelines;
    GirPipelineId free_pipeline;
    // of the render pass model, kept for the context's life
    GIR_ARRAY(GirVulkanRenderPass) render_passes;
};

u32 gir_vulkan_domain_index(GirDomainFlag domain);
GirVulkanQueueState *gir_vulkan_domain_queue(GirVulkanContext *context, GirDomainFlag domain);

GirResult gir_vulkan_allocate(
    GirVulkanContext *context, const VkMemoryRequirements *requirements, GirMemoryLocation location,
    GIR_BOOL is_image, GirVulkanMemory *memory
);
void gir_vulkan_free(GirVulkanContext *context, const GirVulkanMemory *memory);
void gir_vulkan_free_blocks(GirVulkanContext *context);
// the persistent buffer and image hooks
void gir_vulkan_memory_ops(GirDriver *driver);
// queues resource to be destroyed once nothing begun or submitted so far uses it
void gir_vulkan_defer_destroy(GirVulkanContext *context, GirVulkanResource *resource);

VkBufferUsageFlags gir_vulkan_buffer_usage(const GirVulkanContext *context, GirBufferUsage usage);
VkImageUsageFlags gir_vulkan_image_usage(GirImageUsage usage);
VkImageAspectFlags gir_vulkan_aspect(GirFormat format);
VkImageLayout gir_vulkan_layout(GirAccess access, VkImageAspectFlags aspect);
// synchronization2 flags as the original ones, which name some of them together
// empty flags become none
VkPipelineStageFlags gir_vulkan_stages1(VkPipelineStageFlags2 stages, VkPipelineStageFlags none);
VkAccessFlags gir_vulkan_access1(VkAccessFlags2 access);
VkPipelineStageFlags2 gir_vulkan_stages(GirAccess access);
VkAccessFlags2 gir_vulkan_access(GirAccess access);
// the stages a queue family with these flags runs
VkPipelineStageFlags2 gir_vulkan_family_stages(VkQueueFlags flags);
// the stages and flags of access on a queue running `runs`, a stage it lacks ran on another queue
// behind a semaphore wait, and ALL_COMMANDS stands for it so the barrier chains with that wait
void gir_vulkan_scope(
    GirAccess access, VkPipelineStageFlags2 runs, VkPipelineStageFlags2 *stages,
    VkAccessFlags2 *flags
);
VkShaderStageFlags gir_vulkan_shader_stages(GirShaderStage stages);
VkDescriptorType gir_vulkan_descriptor_type(GirDescriptorType type);
VkImageViewType
gir_vulkan_view_type(GirImageViewType type, GirImageType image_type, u32 layer_count);
VkPrimitiveTopology gir_vulkan_topology(GirPrimitiveTopology topology);
VkPolygonMode gir_vulkan_polygon_mode(GirPolygonMode mode);
VkCullModeFlags gir_vulkan_cull_mode(GirCullMode mode);
VkFrontFace gir_vulkan_front_face(GirFrontFace face);
VkCompareOp gir_vulkan_compare_op(GirCompareOp op);
VkStencilOp gir_vulkan_stencil_op(GirStencilOp op);
VkBlendFactor gir_vulkan_blend_factor(GirBlendFactor factor);
VkBlendOp gir_vulkan_blend_op(GirBlendOp op);
VkColorComponentFlags gir_vulkan_color_components(GirColorComponent components);
VkIndexType gir_vulkan_index_type(GirIndexType type);
VkAttachmentLoadOp gir_vulkan_load_op(GirLoadOp op);
VkSampleCountFlagBits gir_vulkan_samples(GirSamples samples);

GirResult gir_vulkan_result(VkResult result);
void gir_vulkan_name(GirVulkanContext *context, VkObjectType type, u64 handle, const char *name);

void gir_vulkan_put(Arena *arena, GirVulkanBytes *bytes, const void *data, u32 size);
void gir_vulkan_put_u32(Arena *arena, GirVulkanBytes *bytes, u32 value);
// a key over bytes, which it points into
GirVulkanKey gir_vulkan_key(const GirVulkanBytes *bytes);
GIR_BOOL gir_vulkan_key_equal(const GirVulkanKey *a, const GirVulkanKey *b);
GirVulkanKey gir_vulkan_key_clone(Arena *arena, const GirVulkanKey *key);

GirVulkanPipeline *gir_vulkan_pipeline(const GirVulkanContext *context, GirPipelineId id);
void gir_vulkan_pipeline_ops(GirVulkanContext *context, GirDriver *driver);
void gir_vulkan_destroy_pipelines(GirVulkanContext *context);
GirResult gir_vulkan_cmd_bind_pipeline(
    GirDriverFrame *frame, GirCommandList list, GirPipelineId pipeline,
    const GirSpecEntry *specialization, u32 specialization_len
);
void gir_vulkan_cmd_trace_rays(
    GirDriverFrame *frame, GirCommandList list, u32 width, u32 height, u32 depth
);
void gir_vulkan_cmd_push_constants(
    GirDriverFrame *frame, GirCommandList list, GirPipelineId pipeline, u32 offset,
    const void *data, u32 size
);
GirResult gir_vulkan_cmd_bind_graphics_pipeline(
    GirDriverFrame *frame, GirCommandList list, const GirGraphicsPipelineState *state
);
void gir_vulkan_local_size(
    GirDriverFrame *frame, GirPipelineId pipeline, const GirSpecEntry *specialization,
    u32 specialization_len, u32 size[3]
);

GirResult gir_vulkan_cmd_set_descriptors(
    GirDriverFrame *frame, GirCommandList list, GirPipelineId pipeline,
    const GirDriverDescriptor *descriptors, u32 descriptors_len
);
void gir_vulkan_reset_descriptors(GirDriverFrame *frame);
void gir_vulkan_destroy_descriptors(GirDriverFrame *frame);

// what a graphics pipeline renders to: chained formats or a compatible render pass
GirResult gir_vulkan_pipeline_target(
    GirVulkanContext *context, Arena *arena, const GirGraphicsPipelineState *state,
    VkPipelineRenderingCreateInfo *rendering, VkRenderPass *render_pass
);
void gir_vulkan_rendering_ops(const GirVulkanContext *context, GirDriver *driver);
void gir_vulkan_destroy_render_passes(GirVulkanContext *context);

VkCommandBuffer gir_vulkan_command_buffer(GirDriverFrame *frame, GirCommandList list);
void gir_vulkan_fail(GirDriverFrame *frame, GirResult result);
GirResult gir_vulkan_frame_semaphore(GirDriverFrame *frame, VkSemaphore *semaphore);

GirVulkanSwapchain *gir_vulkan_swapchain_of(const GirExternalSwapchain *swapchain);
GirExternalSwapchain gir_vulkan_swapchain_external(const GirVulkanSwapchain *swapchain);
GirImageView gir_vulkan_presentable(const GirVulkanSwapchain *swapchain, u32 image_index);
// the frame's acquire of the image a present names, null if it has none not yet presented
GirVulkanAcquire *gir_vulkan_find_acquire(GirDriverFrame *frame, const GirPresent *present);
GirResult gir_vulkan_acquire_next_image(
    GirDriverFrame *frame, const GirExternalSwapchain *swapchain, u32 *image_index
);
GirResult gir_vulkan_swapchain_image(
    GirDriverFrame *frame, const GirExternalSwapchain *swapchain, u32 image_index, GirImage *image
);
GirResult gir_vulkan_present(GirDriverFrame *frame, VkQueue queue, const GirPresent *present);
// a view of image, of aspect within the image's own aspects
// kept with the image where gir owns it or its swapchain, else made for this frame only
GirResult gir_vulkan_image_view(
    GirDriverFrame *frame, const GirImageView *image, VkImageAspectFlags aspect, VkImageView *view
);
// destroys the views and the framebuffers of every frame that hold them
// no frame may still use them
void gir_vulkan_destroy_views(GirVulkanContext *context, GirVulkanViewNode **views);
// the views made so far, for tests
u64 gir_vulkan_views_created(GirVulkanContext *context);

GirVulkanResource *gir_vulkan_new_resource(GirVulkanContext *context);
void gir_vulkan_release_resource(GirVulkanContext *context, GirVulkanResource *resource);
GirResult gir_vulkan_create_buffer_resource(
    GirVulkanContext *context, u64 size, VkBufferUsageFlags usage, GirMemoryLocation location,
    const char *name, GirVulkanResource **resource
);
GirResult gir_vulkan_create_image_resource(
    GirVulkanContext *context, const GirImageInfo *info, GirVulkanResource **resource
);
void gir_vulkan_destroy_resource(GirVulkanContext *context, GirVulkanResource *resource);

// destroys the persistent frees that nothing open or in flight uses, without blocking
// every one when is_idle, as the device is idle and no frame records
void gir_vulkan_reap(GirVulkanContext *context, GIR_BOOL is_idle);
// the persistent frees not destroyed yet, for tests
u32 gir_vulkan_garbage_len(GirVulkanContext *context);

// a ring of frames_in_flight frames, in the context's list until freed
GirDriverRing *gir_vulkan_ring_new(GirVulkanContext *context);
// waits for the ring's frames to complete
void gir_vulkan_ring_free(GirDriverRing *ring);
void gir_vulkan_driver_ops(GirDriver *driver);

GirResult gir_vulkan_create_query_pool(
    GirDriverFrame *frame, GirQueryType type, u32 count, GirQueryPool *pool
);
void gir_vulkan_destroy_query_pools(GirDriverFrame *frame);
GirResult gir_vulkan_cmd_build_acceleration_structure(
    GirDriverFrame *frame, GirCommandList list, const void *builds, u32 build_index,
    const GirAccelerationStructurePatch *patches, u32 patches_len
);
void gir_vulkan_cmd_write_acceleration_structure_properties(
    GirDriverFrame *frame, GirCommandList list, const GirExternalAccelerationStructure *structure,
    const GirQueryPool *pool, u32 query
);
void gir_vulkan_cmd_copy_acceleration_structure(
    GirDriverFrame *frame, GirCommandList list, const GirExternalAccelerationStructure *src,
    const GirExternalAccelerationStructure *dst, GirAccelerationStructureCopyMode mode
);

#endif
