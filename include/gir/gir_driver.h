#ifndef GIR_DRIVER_H
#define GIR_DRIVER_H

#include "gir/gir_access.h"
#include "gir/gir_common.h"
#include "gir/gir_geom.h"
#include "gir/gir_pipeline.h"
#include "gir/gir_types.h"

GIR_EXTERN_C_BEGIN

typedef struct GirModule GirModule;
typedef struct GirProgram GirProgram;

enum GirResult {
    GIR_SUCCESS,
    GIR_ERROR_OUT_OF_MEMORY,
    GIR_ERROR_DEVICE_LOST,
    GIR_ERROR_INVALID_PROGRAM,
    GIR_ERROR_UNSUPPORTED,
    GIR_ERROR_DRIVER,
    GIR_ERROR_INVALID_PIPELINE,
    GIR_ERROR_OUT_OF_DATE,
    GIR_SUBOPTIMAL,
    // the sync point was not reached within the timeout
    GIR_TIMEOUT,
};
typedef enum GirResult GirResult;

#define GIR_WAIT_FOREVER UINT64_MAX

enum GirExecutionModel {
    GIR_EXECUTION_MODEL_NONE = 0,
    // how passes render, a driver has exactly one
    GIR_EXECUTION_MODEL_DYNAMIC_RENDERING = 1 << 0,
    GIR_EXECUTION_MODEL_RENDER_PASS = 1 << 1,
    // how pipelines read descriptors, a driver has one or both
    GIR_EXECUTION_MODEL_DESCRIPTOR_SETS = 1 << 2,
    GIR_EXECUTION_MODEL_BINDLESS = 1 << 3,
};
typedef enum GirExecutionModel GirExecutionModel;

typedef struct GirDriverFrame GirDriverFrame;
// frames in flight, a frame waits for the one that last used its slot
typedef struct GirDriverRing GirDriverRing;
typedef u64 GirCommandList;

typedef struct GirImageView GirImageView;
struct GirImageView {
    GirImage image;
    // absolute within the image, not relative to the image's own base level and layer
    GirSubresource range;
    GirFormat format;
    GirImageViewType view_type;
};

enum GirBarrierTarget {
    GIR_BARRIER_TARGET_MEMORY,
    GIR_BARRIER_TARGET_BUFFER,
    GIR_BARRIER_TARGET_IMAGE,
};
typedef enum GirBarrierTarget GirBarrierTarget;

typedef struct GirDriverBarrier GirDriverBarrier;
struct GirDriverBarrier {
    GirBarrierTarget target;
    GirBuffer buffer;
    GirImageView image;
    GirAccess src_access;
    GirAccess dst_access;
    GIR_BOOL is_discard;
    GirDomainFlag src_owner;
    GirDomainFlag dst_owner;
};

enum GirLoadOp {
    GIR_LOAD_OP_LOAD,
    GIR_LOAD_OP_CLEAR,
    GIR_LOAD_OP_DONT_CARE,
};
typedef enum GirLoadOp GirLoadOp;

typedef struct GirRenderingAttachment GirRenderingAttachment;
struct GirRenderingAttachment {
    GirImageView image;
    GirAccess access;
    GirLoadOp load_op;
    GirClearValue clear;
};

typedef struct GirRenderingInfo GirRenderingInfo;
struct GirRenderingInfo {
    GirRect2D area;
    u32 layer_count;
    u32 view_mask;
    u32 colors_len;
    const GirRenderingAttachment *colors;
    GIR_BOOL has_depth;
    GirRenderingAttachment depth;
};

typedef struct GirGraphicsPipelineState GirGraphicsPipelineState;
struct GirGraphicsPipelineState {
    GirPipelineId pipeline;
    u32 color_formats_len;
    const GirFormat *color_formats;
    GirFormat depth_format;
    GirFormat stencil_format;
    GirSamples samples;
    u32 view_mask;
    GirPrimitiveTopology topology;
    u32 patch_control_points;
    GirRasterizationState rasterization;
    u32 blend_len;
    const GirColorBlendState *blend;
    GirDepthState depth;
    GirStencilState stencil;
    u32 viewport_count;
    // empty for the parts that are dynamic
    u32 viewports_len;
    const GirResolvedViewport *viewports;
    u32 scissors_len;
    const GirRect2D *scissors;
    GirDynamicState dynamic;
    u32 specialization_len;
    const GirSpecEntry *specialization;
};

typedef struct GirDriverDescriptor GirDriverDescriptor;
struct GirDriverDescriptor {
    u32 set;
    u32 binding;
    GirDescriptorType type;
    GirAccess access;
    GirImageView image;
    GirBuffer buffer;
    u64 offset;
    u64 range;
    GirExternalSampler sampler;
    GirExternalBufferView buffer_view;
    GirExternalAccelerationStructure acceleration_structure;
};

typedef struct GirIndirectDraw GirIndirectDraw;
struct GirIndirectDraw {
    GirBuffer buffer;
    u64 offset;
    u32 stride;
    // without a count buffer the draw count is count
    GIR_BOOL has_count_buffer;
    u32 count;
    GirBuffer count_buffer;
    u64 count_offset;
    u32 max_count;
};

typedef struct GirSubmitWait GirSubmitWait;
struct GirSubmitWait {
    // index of an earlier submit of the same frame
    u32 submit;
    GirAccess access;
};

typedef struct GirAccelerationStructurePatch GirAccelerationStructurePatch;
struct GirAccelerationStructurePatch {
    u32 geometry_index;
    GirAccelerationStructureAddressKind kind;
    u64 address;
};

typedef struct GirAcquireWait GirAcquireWait;
struct GirAcquireWait {
    // which of the frame's acquire_next_image calls, counted from 0
    u32 acquire;
    GirAccess access;
};

typedef struct GirPresent GirPresent;
struct GirPresent {
    GirExternalSwapchain swapchain;
    u32 image_index;
};

// a submit waits for the submits and acquired images it names
typedef struct GirSubmit GirSubmit;
struct GirSubmit {
    GirDomainFlag domain;
    u32 command_lists_len;
    const GirCommandList *command_lists;
    u32 waits_len;
    const GirSubmitWait *waits;
    u32 acquire_waits_len;
    const GirAcquireWait *acquire_waits;
    u32 presents_len;
    const GirPresent *presents;
};

typedef struct GirDriver GirDriver;
struct GirDriver {
    void *user;
    GirExecutionModel execution_model;
    GirPipelineBindings pipelines;

    // no frame in flight may still use a pipeline when it is destroyed
    GirResult (*create_pipeline)(void *user, const GirPipelineInfo *info, GirPipelineId *pipeline);
    void (*destroy_pipeline)(void *user, GirPipelineId pipeline);

    // optional, both or neither, a ring of its own keeps a context from waiting on other contexts
    // the frames of one ring run in order, those of different rings only as their waits say
    GirResult (*create_ring)(void *user, GirDriverRing **ring);
    // waits for the ring's frames to complete
    void (*destroy_ring)(void *user, GirDriverRing *ring);

    // a null ring is the driver's own
    GirResult (*begin_frame)(void *user, GirDriverRing *ring, GirDriverFrame **frame);
    // the frame is done after this, whatever it returns
    // the work starts after waits, points this driver gave, and nothing goes out if one is not
    // sync_point is the last submit's, after the others by queue order or the core's join
    // it is set once the work went out, even if a present failed after, and zeroed otherwise
    GirResult (*submit_frame)(
        GirDriverFrame *frame, const GirSubmit *submits, u32 submits_len, const GirSyncPoint *waits,
        u32 waits_len, GirSyncPoint *sync_point
    );
    void (*abort_frame)(GirDriverFrame *frame);
    // GIR_TIMEOUT unless the point is reached within timeout_ns, 0 only polls
    GirResult (*wait)(void *user, GirSyncPoint sync_point, u64 timeout_ns);
    // the last point submitted on the queue that runs domain
    GirSyncPoint (*last_sync_point)(void *user, GirDomainFlag domain);

    // persistent and thread-safe, and destroy defers the free until the work submitted and the
    // frames begun so far are done or aborted
    GirResult (*create_persistent_buffer)(void *user, const GirBufferInfo *info, GirBuffer *buffer);
    void (*destroy_persistent_buffer)(void *user, const GirBuffer *buffer);
    GirResult (*create_persistent_image)(void *user, const GirImageInfo *info, GirImage *image);
    void (*destroy_persistent_image)(void *user, const GirImage *image);

    // lives until the frame's work completes on the device, and fills mapped as persistent ones do
    GirResult (*create_buffer)(GirDriverFrame *frame, const GirBufferInfo *info, GirBuffer *buffer);
    GirResult (*create_image)(GirDriverFrame *frame, const GirImageInfo *info, GirImage *image);
    GirResult (*acquire_next_image)(
        GirDriverFrame *frame, const GirExternalSwapchain *swapchain, u32 *image_index
    );
    GirResult (*swapchain_image)(
        GirDriverFrame *frame, const GirExternalSwapchain *swapchain, u32 image_index,
        GirImage *image
    );
    GirResult (*create_query_pool)(
        GirDriverFrame *frame, GirQueryType type, u32 count, GirQueryPool *pool
    );

    GirResult (*begin_commands)(GirDriverFrame *frame, GirDomainFlag domain, GirCommandList *list);

    // mip levels and layers in copy regions count from the view's range, not the image

    void (*cmd_barriers)(
        GirDriverFrame *frame, GirCommandList list, const GirDriverBarrier *barriers,
        u32 barriers_len
    );
    void (*cmd_clear_image)(
        GirDriverFrame *frame, GirCommandList list, const GirImageView *image,
        const GirClearValue *value
    );
    void (*cmd_blit_image)(
        GirDriverFrame *frame, GirCommandList list, const GirImageView *src,
        const GirImageView *dst, GirFilter filter
    );
    void (*cmd_copy_buffer)(
        GirDriverFrame *frame, GirCommandList list, const GirBuffer *src, const GirBuffer *dst,
        const GirBufferCopy *region
    );
    void (*cmd_fill_buffer)(
        GirDriverFrame *frame, GirCommandList list, const GirBuffer *buffer, u64 offset, u64 size,
        u32 data
    );
    void (*cmd_update_buffer)(
        GirDriverFrame *frame, GirCommandList list, const GirBuffer *buffer, u64 offset,
        const void *data, u32 size
    );
    void (*cmd_copy_buffer_to_image)(
        GirDriverFrame *frame, GirCommandList list, const GirBuffer *buffer,
        const GirImageView *image, const GirBufferImageCopy *region
    );
    void (*cmd_copy_image_to_buffer)(
        GirDriverFrame *frame, GirCommandList list, const GirImageView *image,
        const GirBuffer *buffer, const GirBufferImageCopy *region
    );
    void (*cmd_copy_image)(
        GirDriverFrame *frame, GirCommandList list, const GirImageView *src,
        const GirImageView *dst, const GirImageCopy *region
    );
    void (*cmd_resolve_image)(
        GirDriverFrame *frame, GirCommandList list, const GirImageView *src,
        const GirImageView *dst, const GirImageCopy *region
    );

    void (*local_size)(
        GirDriverFrame *frame, GirPipelineId pipeline, const GirSpecEntry *specialization,
        u32 specialization_len, u32 size[3]
    );
    u64 (*buffer_address)(GirDriverFrame *frame, const GirBuffer *buffer);

    void (*cmd_begin_label)(GirDriverFrame *frame, GirCommandList list, const char *name);
    void (*cmd_end_label)(GirDriverFrame *frame, GirCommandList list);

    void (*cmd_begin_rendering)(
        GirDriverFrame *frame, GirCommandList list, const GirRenderingInfo *info
    );
    void (*cmd_end_rendering)(GirDriverFrame *frame, GirCommandList list);

    // the core calls these only when what is bound changes
    GirResult (*cmd_bind_graphics_pipeline)(
        GirDriverFrame *frame, GirCommandList list, const GirGraphicsPipelineState *state
    );
    GirResult (*cmd_bind_pipeline)(
        GirDriverFrame *frame, GirCommandList list, GirPipelineId pipeline,
        const GirSpecEntry *specialization, u32 specialization_len
    );
    GirResult (*cmd_set_descriptors)(
        GirDriverFrame *frame, GirCommandList list, GirPipelineId pipeline,
        const GirDriverDescriptor *descriptors, u32 descriptors_len
    );
    void (*cmd_push_constants)(
        GirDriverFrame *frame, GirCommandList list, GirPipelineId pipeline, u32 offset,
        const void *data, u32 size
    );
    void (*cmd_set_viewports)(
        GirDriverFrame *frame, GirCommandList list, u32 first, const GirResolvedViewport *viewports,
        u32 viewports_len
    );
    void (*cmd_set_scissors)(
        GirDriverFrame *frame, GirCommandList list, u32 first, const GirRect2D *scissors,
        u32 scissors_len
    );
    void (*cmd_bind_vertex_buffers)(
        GirDriverFrame *frame, GirCommandList list, u32 first_binding, const GirBuffer *buffers,
        const u64 *offsets, u32 buffers_len
    );
    void (*cmd_bind_index_buffer)(
        GirDriverFrame *frame, GirCommandList list, const GirBuffer *buffer, u64 offset,
        GirIndexType index_type
    );

    void (*cmd_draw)(
        GirDriverFrame *frame, GirCommandList list, u32 vertex_count, u32 instance_count,
        u32 first_vertex, u32 first_instance
    );
    void (*cmd_draw_indexed)(
        GirDriverFrame *frame, GirCommandList list, u32 index_count, u32 instance_count,
        u32 first_index, i32 vertex_offset, u32 first_instance
    );
    void (*cmd_draw_indirect)(
        GirDriverFrame *frame, GirCommandList list, GIR_BOOL is_indexed, const GirIndirectDraw *draw
    );
    void (*cmd_draw_mesh_tasks)(GirDriverFrame *frame, GirCommandList list, u32 x, u32 y, u32 z);
    void (*cmd_draw_mesh_tasks_indirect)(
        GirDriverFrame *frame, GirCommandList list, const GirIndirectDraw *draw
    );
    void (*cmd_dispatch)(GirDriverFrame *frame, GirCommandList list, u32 x, u32 y, u32 z);
    void (*cmd_dispatch_indirect)(
        GirDriverFrame *frame, GirCommandList list, const GirBuffer *buffer, u64 offset
    );
    void (*cmd_trace_rays)(
        GirDriverFrame *frame, GirCommandList list, u32 width, u32 height, u32 depth
    );

    // patches are device addresses to write into build build_index before it is recorded
    GirResult (*cmd_build_acceleration_structure)(
        GirDriverFrame *frame, GirCommandList list, const void *builds, u32 build_index,
        const GirAccelerationStructurePatch *patches, u32 patches_len
    );
    // resets the query before writing it
    void (*cmd_write_acceleration_structure_properties)(
        GirDriverFrame *frame, GirCommandList list,
        const GirExternalAccelerationStructure *structure, const GirQueryPool *pool, u32 query
    );
    void (*cmd_copy_acceleration_structure)(
        GirDriverFrame *frame, GirCommandList list, const GirExternalAccelerationStructure *src,
        const GirExternalAccelerationStructure *dst, GirAccelerationStructureCopyMode mode
    );
};

// module must have the program's shape, though only the instruction count is checked
// the frame goes through the driver's ring
// sync_point may be null, it is set as submit_frame sets it and zeroed when no frame went out
GirResult gir_execute(
    const GirProgram *program, const GirModule *module, const GirDriver *driver,
    GirSyncPoint *sync_point
);
// not concurrently with a submit to the same driver
GirResult gir_wait(const GirDriver *driver, GirSyncPoint sync_point, u64 timeout_ns);
// one per queue covers all work submitted so far, domains sharing a queue give the same point
GirSyncPoint gir_last_sync_point(const GirDriver *driver, GirDomainFlag domain);

GIR_EXTERN_C_END

#endif
