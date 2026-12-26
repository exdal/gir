#ifndef GIR_WEBGPU_PRIVATE_H
#define GIR_WEBGPU_PRIVATE_H

#include "base/gir_arena.h"
#include "base/gir_array.h"
#include "base/gir_map.h"
#include "base/gir_os.h"
#include "drivers/webgpu/gir_wgsl.h"
#include "gir/gir_webgpu.h"
#include "ir/gir_reflection.h"

#define GIR_WEBGPU_PAGE_SIZE    GIR_MB(1)
#define GIR_WEBGPU_IDLE_FRAMES  16
#define GIR_WEBGPU_VIEW_FORMATS 8
// what the driver keeps room for, a device may allow fewer
#define GIR_WEBGPU_GROUPS         8
#define GIR_WEBGPU_VERTEX_BUFFERS 16
#define GIR_WEBGPU_COLORS         8
// the most push constants a pipeline may have, and what a push constant binding spans
#define GIR_WEBGPU_PUSH_SIZE 256
// buffers are this much longer than asked for at most, so a uniform struct's padding fits
#define GIR_WEBGPU_BUFFER_PADDING 16
// the row pitch copies between buffers and textures need
#define GIR_WEBGPU_ROW_ALIGNMENT 256

#define GIR_WEBGPU_NO_GROUP (~(u32)0)

// how the shader or the pass sees a texture, beyond the range of the GirImageView
typedef struct GirWebgpuViewKey GirWebgpuViewKey;
struct GirWebgpuViewKey {
    WGPUTexture texture;
    WGPUTextureFormat format;
    WGPUTextureViewDimension dimension;
    WGPUTextureAspect aspect;
    // none for every usage of the texture
    WGPUTextureUsage usage;
    u32 base_level;
    u32 level_count;
    u32 base_layer;
    u32 layer_count;
};

// kept from its first use until its texture is destroyed
typedef struct GirWebgpuView GirWebgpuView;
struct GirWebgpuView {
    GirWebgpuViewKey key;
    WGPUTextureView view;
    GirWebgpuView *next;
};

typedef struct GirWebgpuResource GirWebgpuResource;
struct GirWebgpuResource {
    WGPUBuffer buffer;
    WGPUTexture texture;
    u64 size;
    // what the host sees of a buffer it may map, null for the others
    u8 *host;
    // what the device's buffer held when the two were last compared, null for a page, which is
    // written once a frame
    u8 *synced;
    u64 host_reserved;
    // readbacks submitted and not merged yet, whose words synced does not have
    u32 readbacks;
    // the texture's views, under the context's mutex
    GirWebgpuView *views;
    GirWebgpuResource *next_free;
};

// a resource freed while frames may still use it
typedef struct GirWebgpuGarbage GirWebgpuGarbage;
struct GirWebgpuGarbage {
    GirWebgpuResource *resource;
    // frames numbered up to this were begun before the free
    u64 begun;
    // of those, the ones open at the free and not yet submitted or aborted
    u32 open;
    // the submit whose completion the free waits for
    u64 value;
    GirWebgpuGarbage *next;
};

// copies what the device wrote to a host visible buffer back to the host
typedef struct GirWebgpuReadback GirWebgpuReadback;
struct GirWebgpuReadback {
    WGPUBuffer staging;
    u64 capacity;
    u64 last_use;
    GIR_BOOL is_used;
    GirWebgpuResource *resource;
    u64 offset;
    u64 size;
    // what the range held on the host's side when the work was submitted
    u8 *before;
    u64 value;
    // set by the map's callback
    GIR_BOOL is_done;
    GIR_BOOL is_mapped;
    // of the frame that owns it
    GirWebgpuReadback *next;
    // of the context's queue
    GirWebgpuReadback *next_pending;
};

// a host visible buffer that a frame takes read-only memory from
typedef struct GirWebgpuPage GirWebgpuPage;
struct GirWebgpuPage {
    GirWebgpuResource *resource;
    u64 used;
    u64 last_use;
    // binds GIR_WEBGPU_PUSH_SIZE bytes at a dynamic offset, made when first used
    WGPUBindGroup push_group;
};

// the n-th buffer of a kind a frame asks for is the n-th cached one of that kind
typedef struct GirWebgpuCachedBuffer GirWebgpuCachedBuffer;
struct GirWebgpuCachedBuffer {
    u64 capacity;
    GirBufferUsage usage;
    GIR_BOOL is_host_visible;
    GirWebgpuResource *resource;
    u64 last_use;
    GIR_BOOL is_used;
};

typedef struct GirWebgpuImageKey GirWebgpuImageKey;
struct GirWebgpuImageKey {
    GirExtent3D extent;
    GirFormat format;
    GirImageUsage usage;
    GirImageType image_type;
    GirImageFlags flags;
    u32 mip_levels;
    u32 array_layers;
    GirSamples samples;
    u32 view_formats_len;
    GirFormat view_formats[GIR_WEBGPU_VIEW_FORMATS];
};

typedef struct GirWebgpuCachedImage GirWebgpuCachedImage;
struct GirWebgpuCachedImage {
    GirWebgpuImageKey key;
    GirWebgpuResource *resource;
    u64 last_use;
    GIR_BOOL is_used;
};

// a host visible buffer the frame's commands use, uploaded before them if the host changed it
typedef struct GirWebgpuUse GirWebgpuUse;
struct GirWebgpuUse {
    GirWebgpuResource *resource;
    // the range the device writes, empty when it only reads
    u64 written_start;
    u64 written_end;
};

// rows of a host visible buffer that a copy to a texture needs further apart, which are taken from
// the host when the frame is submitted, as the host may write them until then
typedef struct GirWebgpuRepack GirWebgpuRepack;
struct GirWebgpuRepack {
    const u8 *src;
    u64 src_pitch;
    u64 src_image_pitch;
    u8 *dst;
    u64 dst_pitch;
    u64 row_size;
    u32 rows;
    u32 images;
};

typedef struct GirWebgpuSwapchain GirWebgpuSwapchain;
struct GirWebgpuSwapchain {
    Arena *arena;
    WGPUSurface surface;
    GirFormat format;
    GirExtent2D extent;
    GirImageUsage usage;
    // acquired by a frame that did not present it, which the next acquire takes again
    WGPUTexture kept;
};

typedef struct GirWebgpuAcquire GirWebgpuAcquire;
struct GirWebgpuAcquire {
    GirWebgpuSwapchain *swapchain;
    // released once the frame is submitted or aborted
    WGPUTexture texture;
    GIR_BOOL is_presented;
};

enum GirWebgpuDirty {
    GIR_WEBGPU_DIRTY_NONE = 0,
    GIR_WEBGPU_DIRTY_PIPELINE = 1 << 0,
    GIR_WEBGPU_DIRTY_GROUPS = 1 << 1,
    GIR_WEBGPU_DIRTY_PUSH = 1 << 2,
    GIR_WEBGPU_DIRTY_VIEWPORT = 1 << 3,
    GIR_WEBGPU_DIRTY_SCISSOR = 1 << 4,
    GIR_WEBGPU_DIRTY_STENCIL = 1 << 5,
    GIR_WEBGPU_DIRTY_VERTEX = 1 << 6,
    GIR_WEBGPU_DIRTY_INDEX = 1 << 7,
    GIR_WEBGPU_DIRTY_ALL = (1 << 8) - 1,
};
typedef enum GirWebgpuDirty GirWebgpuDirty;

typedef struct GirWebgpuGroup GirWebgpuGroup;
struct GirWebgpuGroup {
    // the frame releases it
    WGPUBindGroup group;
    u32 entries_len;
    WGPUBindGroupEntry *entries;
};

// a vertex or index buffer from the offset on
typedef struct GirWebgpuBoundBuffer GirWebgpuBoundBuffer;
struct GirWebgpuBoundBuffer {
    WGPUBuffer buffer;
    u64 offset;
};

// a pass of WebGPU starts with nothing bound, where the core binds only what changes in a list
// so the list keeps what is bound and each draw or dispatch sets what the open pass lacks
typedef struct GirWebgpuList GirWebgpuList;
struct GirWebgpuList {
    WGPUCommandEncoder encoder;
    // at most one is open, a compute pass until something other than a dispatch is recorded
    WGPURenderPassEncoder render;
    WGPUComputePassEncoder compute;
    // set once the list ended
    WGPUCommandBuffer buffer;
    // the size of the open render pass's attachments
    GirExtent2D target;

    GirWebgpuDirty dirty;
    GirPipelineId pipeline;
    // of a compute pipeline
    WGPUComputePipeline compute_variant;
    // of a graphics pipeline, whose arrays live as long as the frame's recording
    GirGraphicsPipelineState state;
    // the pipeline depends on both, the latter for strips alone
    GIR_BOOL is_y_up;
    WGPUIndexFormat strip_format;

    // made for groups_pipeline
    GirPipelineId groups_pipeline;
    GirWebgpuGroup groups[GIR_WEBGPU_GROUPS];
    u8 push[GIR_WEBGPU_PUSH_SIZE];
    // where push was last written to
    GIR_BOOL is_push_written;
    WGPUBindGroup push_group;
    u32 push_offset;

    GIR_BOOL has_viewport;
    GirResolvedViewport viewport;
    GIR_BOOL has_scissor;
    GirRect2D scissor;
    GirWebgpuBoundBuffer vertex_buffers[GIR_WEBGPU_VERTEX_BUFFERS];
    GirWebgpuBoundBuffer index_buffer;
    WGPUIndexFormat index_format;
};

struct GirDriverFrame {
    GirWebgpuContext *context;
    GirDriverRing *ring;
    // cleared when the frame is begun again
    Arena *arena;
    // holds what outlives one use of the frame
    Arena *cache_arena;
    u64 index;
    // its number among the frames of every ring, given when begun
    u64 serial;
    // the value of its submit, left as is until the frame is submitted again
    u64 value;
    GIR_ARRAY(GirWebgpuAcquire) acquires;
    // an acquire that found a surface suboptimal, and the first present that failed
    // neither fails the frame's submits
    GIR_BOOL is_suboptimal;
    GirResult present_result;
    GIR_ARRAY(GirWebgpuList) lists;
    GIR_ARRAY(GirWebgpuPage) pages;
    GIR_ARRAY(GirWebgpuCachedBuffer) buffers;
    GIR_ARRAY(GirWebgpuCachedImage) images;
    // images too unusual to cache, destroyed when the frame is reused
    GIR_ARRAY(GirWebgpuResource *) dropped_images;
    GirWebgpuReadback *readbacks;
    // the resources in uses to their indices
    GirMap uses_map;
    GIR_ARRAY(GirWebgpuUse) uses;
    GIR_ARRAY(GirWebgpuRepack) repacks;
    // released once the frame is submitted or aborted, the views being those of wrapped textures,
    // whose end gir does not see
    GIR_ARRAY(WGPUBindGroup) groups;
    GirWebgpuView *views;
    // destroyed when the frame is reused
    GIR_ARRAY(WGPUQuerySet) query_sets;
    // set by commands that cannot report an error themselves
    GirResult result;
};

struct GirDriverRing {
    GirWebgpuContext *context;
    // holds the ring and its frames
    Arena *arena;
    u32 frames_len;
    GirDriverFrame *frames;
    // frames begun so far, the next takes the slot it gives
    u64 counter;
    GirDriverRing *next;
};

typedef GIR_ARRAY(u8) GirWebgpuBytes;

// bytes that tell apart what a pipeline was made from
typedef struct GirWebgpuKey GirWebgpuKey;
struct GirWebgpuKey {
    u64 hash;
    u32 len;
    u8 *data;
};

typedef struct GirWebgpuVariant GirWebgpuVariant;
struct GirWebgpuVariant {
    GirWebgpuKey key;
    WGPURenderPipeline render;
    WGPUComputePipeline compute;
};

typedef struct GirWebgpuShader GirWebgpuShader;
struct GirWebgpuShader {
    WGPUShaderModule module;
    GirShaderStage stage;
    const char *entry_point;
    // the overrides a specialization may set, as setting one the module lacks is an error
    GIR_ARRAY(u32) override_ids;
};

// a reflected binding that a shader of the pipeline declares
typedef struct GirWebgpuBinding GirWebgpuBinding;
struct GirWebgpuBinding {
    u32 set;
    WGPUBindGroupLayoutEntry entry;
    // of a combined image sampler, where binding is entry's plus one
    GIR_BOOL has_sampler;
    WGPUBindGroupLayoutEntry sampler;
};

typedef struct GirWebgpuPipeline GirWebgpuPipeline;
struct GirWebgpuPipeline {
    // holds what the pipeline points at, null while the slot is free
    Arena *arena;
    GirPipelineId next_free;
    GirShaderStage stages;
    u32 shaders_len;
    GirWebgpuShader *shaders;
    // its bindings are never null, so a pipeline with none still reads as known
    GirPipelineReflection reflection;
    u32 bindings_len;
    GirWebgpuBinding *bindings;
    // one per group up to the highest one used, push_group among them
    u32 groups_len;
    WGPUBindGroupLayout group_layouts[GIR_WEBGPU_GROUPS];
    // GIR_WEBGPU_NO_GROUP without push constants
    u32 push_group;
    WGPUPipelineLayout layout;
    GIR_ARRAY(GirWebgpuVariant) variants;
};

// the draws WebGPU has no commands for
enum GirWebgpuUtilityKind {
    GIR_WEBGPU_UTILITY_CLEAR_F32,
    GIR_WEBGPU_UTILITY_CLEAR_U32,
    GIR_WEBGPU_UTILITY_CLEAR_I32,
    GIR_WEBGPU_UTILITY_CLEAR_DEPTH_STENCIL,
    GIR_WEBGPU_UTILITY_BLIT_F32,
    GIR_WEBGPU_UTILITY_BLIT_U32,
    GIR_WEBGPU_UTILITY_BLIT_I32,
    GIR_WEBGPU_UTILITY_BLIT_DEPTH,
    GIR_WEBGPU_UTILITY_BLIT_LINEAR,
};
typedef enum GirWebgpuUtilityKind GirWebgpuUtilityKind;

typedef struct GirWebgpuUtility GirWebgpuUtility;
struct GirWebgpuUtility {
    GirWebgpuUtilityKind kind;
    WGPUTextureFormat format;
    u32 samples;
    WGPURenderPipeline pipeline;
    WGPUBindGroupLayout layout;
};

struct GirWebgpuContext {
    // holds the context and its pipelines
    Arena *arena;
    // guards the memory arena, the free lists, the garbage and the views
    GirMutex *mutex;
    Arena *memory_arena;
    WGPUInstance instance;
    WGPUDevice device;
    WGPUQueue queue;
    WGPULimits limits;
    u32 frames_in_flight;
    // the driver's own, and every ring
    GirDriverRing *ring;
    GirDriverRing *rings;

    // the last submit, and the last one the device finished
    u64 submitted;
    u64 finished;
    // callbacks WebGPU has not called yet, which hold the context
    u32 callbacks;
    GIR_BOOL is_lost;
    // in the order of their submits
    GirWebgpuReadback *readbacks;
    GirWebgpuReadback *last_readback;

    GirWebgpuResource *free_resources;
    GirWebgpuView *free_views;
    GirWebgpuGarbage *garbage;
    GirWebgpuGarbage *free_garbage;
    u64 frames_begun;
    u32 frames_open;

    GIR_ARRAY(GirWebgpuPipeline) pipelines;
    GirPipelineId free_pipeline;
    GIR_ARRAY(GirWebgpuUtility) utilities;
    // a storage buffer of GIR_WEBGPU_PUSH_SIZE bytes at a dynamic offset
    WGPUBindGroupLayout push_layout;
    // fills the groups a pipeline leaves out below one it uses
    WGPUBindGroupLayout empty_layout;
    WGPUBindGroup empty_group;
    WGPUSampler linear_sampler;
};

// gir_webgpu_context.c

// calls the callbacks that are due, and hands the host what they brought back
void gir_webgpu_poll(GirWebgpuContext *context);
// GIR_TIMEOUT unless the submit of that value is done, with what it wrote back on the host
GirResult gir_webgpu_wait_value(GirWebgpuContext *context, u64 value, u64 timeout_ns);
void gir_webgpu_on_work_done(
    WGPUQueueWorkDoneStatus status, WGPUStringView message, void *context, void *value
);

// gir_webgpu_driver.c

void gir_webgpu_driver_ops(GirDriver *driver);
GirDriverRing *gir_webgpu_ring_new(GirWebgpuContext *context);
void gir_webgpu_ring_free(GirDriverRing *ring);
// keeps the first error, which the frame's submit returns
void gir_webgpu_fail(GirDriverFrame *frame, GirResult result);
GirWebgpuList *gir_webgpu_list(GirDriverFrame *frame, GirCommandList list);
// the list's encoder with no pass open, null inside rendering, which fails the frame
WGPUCommandEncoder gir_webgpu_encoder(GirDriverFrame *frame, GirCommandList list);
void gir_webgpu_end_compute(GirWebgpuList *list);

// gir_webgpu_memory.c

void gir_webgpu_memory_ops(GirDriver *driver);
enum GirWebgpuHost {
    GIR_WEBGPU_HOST_NONE,
    // host alone, for a page
    GIR_WEBGPU_HOST_WRITE_ONCE,
    // host and synced
    GIR_WEBGPU_HOST_VISIBLE,
};
typedef enum GirWebgpuHost GirWebgpuHost;

GirResult gir_webgpu_create_buffer_resource(
    GirWebgpuContext *context, u64 size, WGPUBufferUsage usage, GirWebgpuHost host,
    const char *name, GirWebgpuResource **out
);
GirResult gir_webgpu_create_image_resource(
    GirWebgpuContext *context, const GirImageInfo *info, GirWebgpuResource **out
);
void gir_webgpu_destroy_resource(GirWebgpuContext *context, GirWebgpuResource *resource);
// destroys what no frame uses anymore
void gir_webgpu_reap(GirWebgpuContext *context, GIR_BOOL is_idle);
void gir_webgpu_close_frame(GirDriverFrame *frame);
// drops what the frame has not used for a while, or everything
void gir_webgpu_trim_frame(GirDriverFrame *frame, GIR_BOOL is_everything);

GirResult
gir_webgpu_frame_create_buffer(GirDriverFrame *frame, const GirBufferInfo *info, GirBuffer *buffer);
GirResult
gir_webgpu_frame_create_image(GirDriverFrame *frame, const GirImageInfo *info, GirImage *image);
// read-only memory for the frame's commands, written through mapped before the submit
GirResult gir_webgpu_upload(GirDriverFrame *frame, u64 size, u64 alignment, GirBuffer *buffer);
// binds push constants in the page the upload came from
WGPUBindGroup gir_webgpu_push_group(GirDriverFrame *frame, const GirBuffer *upload);
// memory only the device uses
GirResult gir_webgpu_scratch(GirDriverFrame *frame, u64 size, GirBuffer *buffer);

// every buffer a command takes is named here, so what the host wrote is uploaded before the frame
// and what the device writes is read back after it
void gir_webgpu_read_buffer(GirDriverFrame *frame, const GirBuffer *buffer);
void gir_webgpu_write_buffer(GirDriverFrame *frame, const GirBuffer *buffer, u64 offset, u64 size);
// what the host last wrote to the buffer, null when the device may have written it since
const u8 *gir_webgpu_host_bytes(GirDriverFrame *frame, const GirBuffer *buffer);
void gir_webgpu_flush_uploads(GirDriverFrame *frame);
// the copies go to the encoder, and the maps follow once it is submitted
GirResult gir_webgpu_record_readbacks(GirDriverFrame *frame, WGPUCommandEncoder encoder);
void gir_webgpu_map_readbacks(GirDriverFrame *frame, u64 value);

u32 gir_webgpu_view_levels(const GirImageView *view);
u32 gir_webgpu_view_layers(const GirImageView *view);
GirFormat gir_webgpu_view_format(const GirImageView *view);
GirExtent3D gir_webgpu_mip_extent(const GirImage *image, u32 level);
// what a view's format is given as, undefined for the image's own, which an aspect may narrow
WGPUTextureFormat gir_webgpu_key_format(const GirImageView *view);
// null after an error
WGPUTextureView
gir_webgpu_view(GirDriverFrame *frame, const GirImage *image, const GirWebgpuViewKey *key);

GirResult gir_webgpu_create_query_pool(
    GirDriverFrame *frame, GirQueryType type, u32 count, GirQueryPool *pool
);

// gir_webgpu_pipeline.c

void gir_webgpu_pipeline_ops(GirWebgpuContext *context, GirDriver *driver);
GirWebgpuPipeline *gir_webgpu_pipeline(const GirWebgpuContext *context, GirPipelineId id);
void gir_webgpu_destroy_pipelines(GirWebgpuContext *context);
GirResult gir_webgpu_check_state(
    const GirWebgpuContext *context, const GirWebgpuPipeline *pipeline,
    const GirGraphicsPipelineState *state
);
GirResult gir_webgpu_graphics_variant(
    GirDriverFrame *frame, GirWebgpuPipeline *pipeline, const GirGraphicsPipelineState *state,
    WGPUIndexFormat strip_format, GIR_BOOL is_y_up, WGPURenderPipeline *out
);
GirResult gir_webgpu_compute_variant(
    GirDriverFrame *frame, GirWebgpuPipeline *pipeline, const GirSpecEntry *specialization,
    u32 specialization_len, WGPUComputePipeline *out
);

// gir_webgpu_rendering.c

void gir_webgpu_rendering_ops(GirDriver *driver);

// gir_webgpu_transfer.c

void gir_webgpu_transfer_ops(GirDriver *driver);
void gir_webgpu_destroy_utilities(GirWebgpuContext *context);
// clears part of what the view shows, level and layer being the image's own
void gir_webgpu_clear_area(
    GirDriverFrame *frame, GirCommandList list, const GirImageView *image, u32 level, u32 layer,
    GirRect2D area, const GirClearValue *value
);
// the view of one level and layer to render to, slice being set for a 3D image alone
WGPUTextureView gir_webgpu_target_view(
    GirDriverFrame *frame, const GirImageView *image, u32 level, u32 layer, u32 *slice
);
WGPUColor gir_webgpu_clear_color(GirFormat format, const GirClearValue *value);

// gir_webgpu_swapchain.c

GirResult gir_webgpu_acquire_next_image(
    GirDriverFrame *frame, const GirExternalSwapchain *swapchain, u32 *image_index
);
GirResult gir_webgpu_swapchain_image(
    GirDriverFrame *frame, const GirExternalSwapchain *swapchain, u32 image_index, GirImage *image
);
// null when the frame holds no such image, or presented it
GirWebgpuAcquire *gir_webgpu_find_acquire(GirDriverFrame *frame, const GirPresent *present);
void gir_webgpu_present(GirDriverFrame *frame, const GirPresent *present);
void gir_webgpu_release_acquires(GirDriverFrame *frame);

// gir_webgpu_translate.c

// the kind of number a format's texels read as
enum GirWebgpuNumber {
    GIR_WEBGPU_NUMBER_FLOAT,
    GIR_WEBGPU_NUMBER_UINT,
    GIR_WEBGPU_NUMBER_SINT,
};
typedef enum GirWebgpuNumber GirWebgpuNumber;

// what a copy moves at a time, bytes being 0 for a format or aspect no copy takes
typedef struct GirWebgpuBlock GirWebgpuBlock;
struct GirWebgpuBlock {
    u32 width;
    u32 height;
    u32 bytes;
};

WGPUStringView gir_webgpu_string(const char *str);
GirWebgpuNumber gir_webgpu_number(GirFormat format);
GirWebgpuBlock gir_webgpu_block(GirFormat format, GirAspect aspect);
GIR_BOOL gir_webgpu_is_compressed(GirFormat format);
// the same texels read as sRGB or as linear, the format itself when it has no such pair
GirFormat gir_webgpu_srgb_pair(GirFormat format);
// whether the device was made with the feature the format is behind
GIR_BOOL gir_webgpu_has_format(const GirWebgpuContext *context, GirFormat format);
GIR_BOOL gir_webgpu_is_renderable(const GirWebgpuContext *context, GirFormat format);
WGPUBufferUsage gir_webgpu_buffer_usage(GirBufferUsage usage);
WGPUTextureUsage gir_webgpu_image_usage(GirImageUsage usage);
WGPUTextureDimension gir_webgpu_image_dimension(GirImageType type);
// 0 for formats vertices cannot have
WGPUVertexFormat gir_webgpu_vertex_format(GirFormat format);
WGPUShaderStage gir_webgpu_shader_stages(GirShaderStage stages);
WGPUCompareFunction gir_webgpu_compare_op(GirCompareOp op);
WGPUStencilOperation gir_webgpu_stencil_op(GirStencilOp op);
WGPUBlendFactor gir_webgpu_blend_factor(GirBlendFactor factor);
WGPUBlendOperation gir_webgpu_blend_op(GirBlendOp op);
WGPUColorWriteMask gir_webgpu_color_components(GirColorComponent components);

#endif
