#ifndef GIR_IR_H
#define GIR_IR_H

#include "gir/gir_access.h"
#include "gir/gir_common.h"
#include "gir/gir_geom.h"
#include "gir/gir_pipeline.h"
#include "gir/gir_types.h"
#include "ir/gir_pipeline_state.h"

GirSubresource gir_subresource_whole(void);
GirSubresource gir_subresource_mip(u32 level);
GirSubresource gir_subresource_layer(u32 layer);
u64 gir_subresource_level_end(GirSubresource range);
u64 gir_subresource_layer_end(GirSubresource range);
GIR_BOOL gir_subresource_equal(GirSubresource a, GirSubresource b);
GIR_BOOL gir_subresource_is_whole(GirSubresource range);
GIR_BOOL gir_subresource_overlaps(GirSubresource self, GirSubresource other);
GirSubresource gir_subresource_intersect(GirSubresource self, GirSubresource other);
GIR_BOOL gir_subresource_contains(GirSubresource self, GirSubresource other);

enum GirTypeKind {
    GIR_TYPE_KIND_U64,
    GIR_TYPE_KIND_IMAGE,
    GIR_TYPE_KIND_BUFFER,
};
typedef enum GirTypeKind GirTypeKind;

typedef struct GirType GirType;
struct GirType {
    GirTypeKind kind;
    GirFormat format;
    GirSamples samples;
};

// payload sits inline in the instruction using it, so only structural values are constants
enum GirConstantKind {
    GIR_CONST_ACCESS,
};
typedef enum GirConstantKind GirConstantKind;

typedef struct GirConstant GirConstant;
struct GirConstant {
    GirConstantKind kind;
    GirAccess access;
};

typedef struct GirArray GirArray;
struct GirArray {
    GirValueId ty;
    u32 elements_len;
    const GirValueId *elements;
};

typedef struct GirIndex GirIndex;
struct GirIndex {
    GirValueId array;
    u32 index;
};

// a null name is no name
typedef struct GirConstructBuffer GirConstructBuffer;
struct GirConstructBuffer {
    GIR_BOOL is_imported;
    GirBuffer buffer;
    u64 size;
    GirBufferUsage usage;
    GirMemoryLocation location;
    GirValueId initial_access;
    const char *name;
};

typedef struct GirConstructImage GirConstructImage;
struct GirConstructImage {
    GIR_BOOL is_imported;
    GirExternalImage external;
    GirImageViewType view_type;
    GirImageType image_type;
    GirImageFlags flags;
    GirExtent3D extent;
    GirFormat format;
    GirSamples samples;
    u32 base_level;
    u32 level_count;
    u32 base_layer;
    u32 layer_count;
    GirImageUsage usage;
    u32 view_formats_len;
    const GirFormat *view_formats;
    GirValueId initial_access;
    const char *name;
    GIR_BOOL is_concurrent;
};

typedef struct GirView GirView;
struct GirView {
    GirValueId image;
    GirValueId root;
    GirSubresource range;
    GirFormat format;
    GirImageViewType view_type;
};

typedef struct GirAcquireNextImage GirAcquireNextImage;
struct GirAcquireNextImage {
    GirExternalSwapchain swapchain;
};

typedef struct GirSwapchainImage GirSwapchainImage;
struct GirSwapchainImage {
    GirValueId acquire;
    GirFormat format;
    GirSamples samples;
    GirExtent2D extent;
};

typedef struct GirExport GirExport;
struct GirExport {
    GirValueId resource;
    GirValueId access;
    GirDomainFlag dst_domain;
};

typedef struct GirClear GirClear;
struct GirClear {
    GirValueId attachment;
    GirClearValue color;
};

typedef struct GirBlit GirBlit;
struct GirBlit {
    GirValueId src;
    GirValueId dst;
    GirFilter filter;
};

typedef struct GirCopyBufferToImage GirCopyBufferToImage;
struct GirCopyBufferToImage {
    GirValueId buffer;
    GirValueId image;
    GIR_BOOL has_region;
    GirBufferImageCopy region;
    // none runs on graphics
    GirDomainFlag domain;
};

typedef struct GirCopyImageToBuffer GirCopyImageToBuffer;
struct GirCopyImageToBuffer {
    GirValueId image;
    GirValueId buffer;
    GIR_BOOL has_region;
    GirBufferImageCopy region;
    GirDomainFlag domain;
};

typedef struct GirCopyBuffer GirCopyBuffer;
struct GirCopyBuffer {
    GirValueId src;
    GirValueId dst;
    GirBufferCopy region;
    GirDomainFlag domain;
};

typedef struct GirFillBuffer GirFillBuffer;
struct GirFillBuffer {
    GirValueId buffer;
    u64 offset;
    u64 size;
    u32 data;
    GirDomainFlag domain;
};

typedef struct GirUpdateBuffer GirUpdateBuffer;
struct GirUpdateBuffer {
    GirValueId buffer;
    u32 data_len;
    const u8 *data;
    u64 offset;
    GirDomainFlag domain;
};

typedef struct GirCopyImage GirCopyImage;
struct GirCopyImage {
    GirValueId src;
    GirValueId dst;
    GIR_BOOL has_region;
    GirImageCopy region;
    GirDomainFlag domain;
};

typedef struct GirResolveImage GirResolveImage;
struct GirResolveImage {
    GirValueId src;
    GirValueId dst;
    GIR_BOOL has_region;
    GirImageCopy region;
};

enum GirDescriptorKind {
    GIR_DESCRIPTOR_KIND_SAMPLER,
    GIR_DESCRIPTOR_KIND_IMAGE,
    GIR_DESCRIPTOR_KIND_COMBINED_IMAGE_SAMPLER,
    GIR_DESCRIPTOR_KIND_TEXEL_BUFFER,
    GIR_DESCRIPTOR_KIND_BUFFER,
    GIR_DESCRIPTOR_KIND_ACCELERATION_STRUCTURE,
};
typedef enum GirDescriptorKind GirDescriptorKind;

typedef struct GirDescriptor GirDescriptor;
struct GirDescriptor {
    GirDescriptorKind kind;
    GirValueId image;
    GirValueId buffer;
    GirExternalSampler sampler;
    GirExternalBufferView view;
    GirExternalAccelerationStructure acceleration_structure;
    u64 offset;
    u64 range;
};

enum GirDispatchSizeKind {
    GIR_DISPATCH_SIZE_GROUPS,
    // divided by the pipeline's local size when the program runs
    GIR_DISPATCH_SIZE_INVOCATIONS,
    GIR_DISPATCH_SIZE_INDIRECT,
};
typedef enum GirDispatchSizeKind GirDispatchSizeKind;

typedef struct GirDispatchSize GirDispatchSize;
struct GirDispatchSize {
    GirDispatchSizeKind kind;
    u32 x;
    u32 y;
    u32 z;
    GirValueId resource;
    u64 offset;
};

// fixed draws when there is no count buffer, max caps what the count buffer holds
typedef struct GirDrawCount GirDrawCount;
struct GirDrawCount {
    u32 fixed;
    GirValueId buffer;
    u64 offset;
    u32 max;
};

enum GirBindPoint {
    GIR_BIND_POINT_GRAPHICS,
    GIR_BIND_POINT_COMPUTE,
    GIR_BIND_POINT_RAY_TRACING,
};
typedef enum GirBindPoint GirBindPoint;

typedef struct GirAttachment GirAttachment;
struct GirAttachment {
    GirValueId resource;
    GirValueId access;
    // the render area spans the whole image, so a clear can become the load op
    // set at record time so compile reads no extents
    GIR_BOOL is_covered;
};

typedef struct GirAttachmentClear GirAttachmentClear;
struct GirAttachmentClear {
    GirValueId attachment;
    GirClearValue color;
};

// an imported pool carries its external handle, a transient one only its type and count
typedef struct GirConstructQueryPool GirConstructQueryPool;
struct GirConstructQueryPool {
    GIR_BOOL is_imported;
    GirQueryPool pool;
};

typedef struct GirBuildAccelerationStructures GirBuildAccelerationStructures;
struct GirBuildAccelerationStructures {
    const void *builds;
    u32 builds_len;
    u32 addresses_len;
    const GirAccelerationStructureAddress *addresses;
    u32 resources_len;
    const GirAttachment *resources;
};

typedef struct GirWriteAccelerationStructureProperties GirWriteAccelerationStructureProperties;
struct GirWriteAccelerationStructureProperties {
    GirValueId source;
    GirExternalAccelerationStructure structure;
    GirValueId queries;
    u32 first_query;
};

typedef struct GirCopyAccelerationStructure GirCopyAccelerationStructure;
struct GirCopyAccelerationStructure {
    GirValueId src;
    GirValueId dst;
    GirExternalAccelerationStructure source;
    GirExternalAccelerationStructure destination;
    GirAccelerationStructureCopyMode mode;
};

typedef struct GirBeginRendering GirBeginRendering;
struct GirBeginRendering {
    u32 attachments_len;
    const GirAttachment *attachments;
    u32 clears_len;
    const GirAttachmentClear *clears;
    GIR_BOOL has_render_area;
    GirExtent2D render_area;
    const char *name;
    u32 layer_count;
    u32 view_mask;
};

typedef struct GirBindPipeline GirBindPipeline;
struct GirBindPipeline {
    GirValueId pass;
    GirPipelineId pipeline;
    GirBindPoint bind_point;
};

typedef struct GirSetState GirSetState;
struct GirSetState {
    GirValueId pass;
    GirStateChange change;
};

typedef struct GirBindVertexBuffers GirBindVertexBuffers;
// one offset per element of the buffers array
struct GirBindVertexBuffers {
    GirValueId pass;
    u32 first_binding;
    GirValueId buffers;
    const u64 *offsets;
};

typedef struct GirBindIndexBuffer GirBindIndexBuffer;
struct GirBindIndexBuffer {
    GirValueId pass;
    GirValueId buffer;
    u64 offset;
    GirIndexType index_type;
};

typedef struct GirWriteDescriptor GirWriteDescriptor;
struct GirWriteDescriptor {
    GirValueId pass;
    u32 set;
    u32 binding;
    GirDescriptor descriptor;
    GirValueId access;
};

typedef struct GirDrawContext GirDrawContext;
struct GirDrawContext {
    GirPipelineId pipeline;
    GirPipelineState state;
    GirDynamicValues dynamic;
};

typedef struct GirDraw GirDraw;
struct GirDraw {
    GirValueId pass;
    u32 vertex_count;
    u32 instance_count;
    u32 first_vertex;
    u32 first_instance;
    GirDrawContext context;
};

typedef struct GirDrawIndexed GirDrawIndexed;
struct GirDrawIndexed {
    GirValueId pass;
    u32 index_count;
    u32 instance_count;
    u32 first_index;
    i32 vertex_offset;
    u32 first_instance;
    GirDrawContext context;
};

typedef struct GirDrawIndirect GirDrawIndirect;
struct GirDrawIndirect {
    GirValueId pass;
    GIR_BOOL is_indexed;
    GirValueId buffer;
    u64 offset;
    u32 stride;
    GirDrawCount count;
    GirDrawContext context;
};

typedef struct GirDrawMeshTasks GirDrawMeshTasks;
struct GirDrawMeshTasks {
    GirValueId pass;
    u32 x;
    u32 y;
    u32 z;
    GirDrawContext context;
};

typedef struct GirDrawMeshTasksIndirect GirDrawMeshTasksIndirect;
struct GirDrawMeshTasksIndirect {
    GirValueId pass;
    GirValueId buffer;
    u64 offset;
    u32 stride;
    GirDrawCount count;
    GirDrawContext context;
};

typedef struct GirCallOpaque GirCallOpaque;
struct GirCallOpaque {
    GirValueId pass;
    GirCallbackFn fn;
    void *user;
    GirDrawContext context;
};

typedef struct GirEndRendering GirEndRendering;
struct GirEndRendering {
    GirValueId pass;
};

typedef struct GirBeginCompute GirBeginCompute;
struct GirBeginCompute {
    u32 attachments_len;
    const GirAttachment *attachments;
    const char *name;
    GirDomainFlag domain;
};

typedef struct GirDispatch GirDispatch;
struct GirDispatch {
    GirValueId pass;
    GirDispatchSize size;
    GirPipelineId pipeline;
    GirPushConstants push_constants;
    GirSpecialization specialization;
};

typedef struct GirTraceRays GirTraceRays;
struct GirTraceRays {
    GirValueId pass;
    u32 width;
    u32 height;
    u32 depth;
    GirPipelineId pipeline;
    GirPushConstants push_constants;
    GirSpecialization specialization;
};

typedef struct GirEndCompute GirEndCompute;
struct GirEndCompute {
    GirValueId pass;
};

typedef struct GirPassResult GirPassResult;
struct GirPassResult {
    GirValueId completion;
    GirValueId resource;
};

typedef struct GirBarrier GirBarrier;
struct GirBarrier {
    GirValueId resource;
    GirSubresource range;
    GirAccess src_access;
    GirAccess dst_access;
    GIR_BOOL is_discard;
    GirDomainFlag domain;
    GirDomainFlag src_owner;
    GirDomainFlag dst_owner;
};

typedef struct GirQueueSync GirQueueSync;
struct GirQueueSync {
    GirDomainFlag src;
    GirDomainFlag dst;
    GirAccess dst_access;
};

enum GirIRKind {
    GIR_IR_TYPE,
    GIR_IR_CONST,
    GIR_IR_ARRAY,
    GIR_IR_INDEX,
    GIR_IR_CONSTRUCT_BUFFER,
    GIR_IR_CONSTRUCT_IMAGE,
    GIR_IR_VIEW,
    GIR_IR_ACQUIRE_NEXT_IMAGE,
    GIR_IR_SWAPCHAIN_IMAGE,
    GIR_IR_EXPORT,
    GIR_IR_CLEAR,
    GIR_IR_BLIT,
    GIR_IR_COPY_BUFFER_TO_IMAGE,
    GIR_IR_COPY_IMAGE_TO_BUFFER,
    GIR_IR_COPY_BUFFER,
    GIR_IR_FILL_BUFFER,
    GIR_IR_UPDATE_BUFFER,
    GIR_IR_COPY_IMAGE,
    GIR_IR_RESOLVE_IMAGE,
    GIR_IR_CONSTRUCT_QUERY_POOL,
    GIR_IR_BUILD_ACCELERATION_STRUCTURES,
    GIR_IR_WRITE_ACCELERATION_STRUCTURE_PROPERTIES,
    GIR_IR_COPY_ACCELERATION_STRUCTURE,
    GIR_IR_BEGIN_RENDERING,
    GIR_IR_BIND_PIPELINE,
    GIR_IR_SET_STATE,
    GIR_IR_BIND_VERTEX_BUFFERS,
    GIR_IR_BIND_INDEX_BUFFER,
    GIR_IR_WRITE_DESCRIPTOR,
    GIR_IR_DRAW,
    GIR_IR_DRAW_INDEXED,
    GIR_IR_DRAW_INDIRECT,
    GIR_IR_DRAW_MESH_TASKS,
    GIR_IR_DRAW_MESH_TASKS_INDIRECT,
    GIR_IR_CALL_OPAQUE,
    GIR_IR_END_RENDERING,
    GIR_IR_BEGIN_COMPUTE,
    GIR_IR_DISPATCH,
    GIR_IR_TRACE_RAYS,
    GIR_IR_END_COMPUTE,
    GIR_IR_PASS_RESULT,
    GIR_IR_RETURN,
    GIR_IR_BARRIER,
    GIR_IR_QUEUE_SYNC,
};
typedef enum GirIRKind GirIRKind;

typedef struct GirIR GirIR;
struct GirIR {
    GirIRKind kind;
    union {
        GirType type;
        GirConstant constant;
        GirArray array;
        GirIndex index;
        GirConstructBuffer construct_buffer;
        GirConstructImage construct_image;
        GirView view;
        GirAcquireNextImage acquire_next_image;
        GirSwapchainImage swapchain_image;
        GirExport export;
        GirClear clear;
        GirBlit blit;
        GirCopyBufferToImage copy_buffer_to_image;
        GirCopyImageToBuffer copy_image_to_buffer;
        GirCopyBuffer copy_buffer;
        GirFillBuffer fill_buffer;
        GirUpdateBuffer update_buffer;
        GirCopyImage copy_image;
        GirResolveImage resolve_image;
        GirConstructQueryPool construct_query_pool;
        GirBuildAccelerationStructures build_acceleration_structures;
        GirWriteAccelerationStructureProperties write_acceleration_structure_properties;
        GirCopyAccelerationStructure copy_acceleration_structure;
        GirBeginRendering begin_rendering;
        GirBindPipeline bind_pipeline;
        GirSetState set_state;
        GirBindVertexBuffers bind_vertex_buffers;
        GirBindIndexBuffer bind_index_buffer;
        GirWriteDescriptor write_descriptor;
        GirDraw draw;
        GirDrawIndexed draw_indexed;
        GirDrawIndirect draw_indirect;
        GirDrawMeshTasks draw_mesh_tasks;
        GirDrawMeshTasksIndirect draw_mesh_tasks_indirect;
        GirCallOpaque call_opaque;
        GirEndRendering end_rendering;
        GirBeginCompute begin_compute;
        GirDispatch dispatch;
        GirTraceRays trace_rays;
        GirEndCompute end_compute;
        GirPassResult pass_result;
        GirBarrier barrier;
        GirQueueSync queue_sync;
    };
};

enum GirSideEffect {
    GIR_SIDE_EFFECT_EMPTY = 0,
    GIR_SIDE_EFFECT_READ = 1 << 0,
    GIR_SIDE_EFFECT_WRITE = 1 << 1,
    // exists to move a resource into another synchronization state
    GIR_SIDE_EFFECT_SYNC = 1 << 2,
    // records a command, so where it sits among other commands is observable
    GIR_SIDE_EFFECT_COMMAND = 1 << 3,
    GIR_SIDE_EFFECT_STATE = 1 << 4,
    GIR_SIDE_EFFECT_READS_STATE = 1 << 5,
    // produces an identity of its own, two of them are never the same value
    GIR_SIDE_EFFECT_DEFINES = 1 << 6,
    GIR_SIDE_EFFECT_HOST = 1 << 7,
    GIR_SIDE_EFFECT_EXTERNAL = 1 << 8,
    GIR_SIDE_EFFECT_CONTROL = 1 << 9,
    GIR_SIDE_EFFECT_TERMINATOR = 1 << 10,
    GIR_SIDE_EFFECT_MEMORY = GIR_SIDE_EFFECT_READ | GIR_SIDE_EFFECT_WRITE,
    // what keeps an instruction alive when nothing uses its value
    GIR_SIDE_EFFECT_OBSERVABLE = GIR_SIDE_EFFECT_WRITE | GIR_SIDE_EFFECT_SYNC |
        GIR_SIDE_EFFECT_COMMAND | GIR_SIDE_EFFECT_STATE | GIR_SIDE_EFFECT_HOST |
        GIR_SIDE_EFFECT_EXTERNAL | GIR_SIDE_EFFECT_CONTROL | GIR_SIDE_EFFECT_TERMINATOR,
};
typedef enum GirSideEffect GirSideEffect;

enum GirUnderlyingObjectKind {
    GIR_UNDERLYING_BASE,
    GIR_UNDERLYING_FORWARDS,
    GIR_UNDERLYING_ELEMENT,
    GIR_UNDERLYING_NONE,
};
typedef enum GirUnderlyingObjectKind GirUnderlyingObjectKind;

typedef struct GirUnderlyingObject GirUnderlyingObject;
struct GirUnderlyingObject {
    GirUnderlyingObjectKind kind;
    GirValueId next;
};

typedef struct GirResourceEffect GirResourceEffect;
struct GirResourceEffect {
    GirValueId resource;
    // either fixed by the instruction or the access constant at access_operand
    GirAccess access;
    GirValueId access_operand;
};

typedef struct GirResourceResolution GirResourceResolution;
struct GirResourceResolution {
    GirValueId root;
    GirValueId base;
    GIR_BOOL is_through_array;
    GirSubresource range;
};

GirAspect gir_format_aspect(GirFormat format);
// bytes per texel, 0 for a block-compressed format or one whose size the device picks
u32 gir_format_size(GirFormat format);
// a barrier with no resource orders every buffer access
GIR_BOOL gir_barrier_is_memory(const GirBarrier *barrier);

GIR_BOOL gir_descriptor_image_value(const GirDescriptor *descriptor, GirValueId *image);
GIR_BOOL gir_descriptor_buffer_value(const GirDescriptor *descriptor, GirValueId *buffer);
GIR_BOOL gir_descriptor_resource(const GirDescriptor *descriptor, GirValueId *resource);
GIR_BOOL gir_descriptor_supports_type(const GirDescriptor *descriptor, GirDescriptorType type);
// compile reads a descriptor's handles, offset and range only through these
GIR_BOOL gir_descriptor_is_sampler_null(const GirDescriptor *descriptor);
GIR_BOOL gir_descriptor_is_view_null(const GirDescriptor *descriptor);
GIR_BOOL gir_descriptor_is_acceleration_structure_null(const GirDescriptor *descriptor);
GIR_BOOL gir_descriptor_is_range_invalid(const GirDescriptor *descriptor);

GIR_BOOL gir_draw_count_buffer(const GirDrawCount *count, GirValueId *buffer);
u32 gir_scaled(u64 count, f32 scale);

GirUnderlyingObject gir_ir_underlying_object(const GirIR *ir);
GirSideEffect gir_ir_side_effects(const GirIR *ir);
GIR_BOOL gir_ir_is_terminator(const GirIR *ir);
GIR_BOOL gir_ir_opens_region(const GirIR *ir);
GIR_BOOL gir_ir_closes_region(const GirIR *ir);
// the queue an instruction runs on: a compute pass's, a copy's, fill's or update's, else graphics
GirDomainFlag gir_ir_domain(const GirIR *ir);
// the domain of a copy, fill or update, which a transfer queue can run, GIR_NULLPTR for the rest
GirDomainFlag *gir_ir_command_domain(GirIR *ir);
// the pipeline a draw or dispatch runs, GIR_NULLPTR for everything else
const GirPipelineId *gir_ir_pipeline_of(const GirIR *ir);
GirDrawContext *gir_ir_draw_context(GirIR *ir);

GIR_BOOL gir_ir_next_operand(const GirIR *ir, u32 *cursor, GirValueId *operand);
GIR_BOOL gir_ir_next_resource_effect(const GirIR *ir, u32 *cursor, GirResourceEffect *effect);

typedef struct GirShapeWriter GirShapeWriter;
struct GirShapeWriter {
    Arena *arena;
    GirByteArray bytes;
};

void gir_shape_write_u32(GirShapeWriter *writer, u32 value);
// writes what compile depends on, leaving out payload compile never reads
void gir_ir_write_shape(GirShapeWriter *writer, const GirIR *ir);

GirResourceResolution
gir_ir_resolution_for(GirValueId id, const GirIR *ir, const GirResourceResolution *next);

#endif
