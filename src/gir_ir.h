#ifndef GIR_IR_H
#define GIR_IR_H

#include "gir/gir_access.h"
#include "gir/gir_common.h"
#include "gir/gir_geom.h"
#include "gir/gir_module.h"
#include "gir/gir_pipeline.h"
#include "gir/gir_types.h"
#include "gir_pipeline_state.h"

typedef u32 GirStringId;
typedef u32 GirLabelId;

#define GIR_INVALID_LABEL (~(GirLabelId)0)
#define GIR_ENTRY_LABEL   ((GirLabelId)0)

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

enum GirConstantKind {
    GIR_CONST_I32,
    GIR_CONST_U32,
    GIR_CONST_U64,
    GIR_CONST_EXTENT_2D,
    GIR_CONST_EXTENT_3D,
    GIR_CONST_STRING,
    GIR_CONST_ACCESS,
    GIR_CONST_CLEAR_VALUE,
};
typedef enum GirConstantKind GirConstantKind;

typedef struct GirConstant GirConstant;
struct GirConstant {
    GirConstantKind kind;
    union {
        i32 i32;
        u32 u32;
        u64 u64;
        GirExtent2D extent2d;
        GirExtent3D extent3d;
        GirStringId string;
        GirAccess access;
        GirClearValue clear_value;
    };
};

enum GirVariableTag {
    GIR_VARIABLE_TAG_BOOL,
    GIR_VARIABLE_TAG_I32,
    GIR_VARIABLE_TAG_U32,
    GIR_VARIABLE_TAG_EXTENT_2D,
    GIR_VARIABLE_TAG_EXTENT_3D,
    GIR_VARIABLE_TAG_CLEAR_VALUE,
    GIR_VARIABLE_TAG_BYTES,
    GIR_VARIABLE_TAG_SWAPCHAIN,
    GIR_VARIABLE_TAG_BUFFER,
    GIR_VARIABLE_TAG_IMAGE_ATTACHMENT,
    GIR_VARIABLE_TAG_CALLBACK,
    GIR_VARIABLE_TAG_ACCELERATION_STRUCTURE_BUILDS,
    GIR_VARIABLE_TAG_QUERY_POOL,
};
typedef enum GirVariableTag GirVariableTag;

typedef struct GirVariableKind GirVariableKind;
struct GirVariableKind {
    GirVariableTag tag;
    u32 size;
};

typedef struct GirVariable GirVariable;
struct GirVariable {
    u32 slot;
    GirVariableKind kind;
    GirValueId name;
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
    GirValueId index;
};

typedef struct GirConstructBuffer GirConstructBuffer;
struct GirConstructBuffer {
    GIR_BOOL is_imported;
    GirBuffer buffer;
    GirValueId size;
    GirBufferUsage usage;
    GirMemoryLocation location;
    GirValueId initial_access;
    GirValueId name;
};

typedef struct GirConstructImage GirConstructImage;
struct GirConstructImage {
    GIR_BOOL is_imported;
    GirExternalImage external;
    GirImageViewType view_type;
    GirImageType image_type;
    GirImageFlags flags;
    GirValueId extent;
    GirFormat format;
    GirSamples samples;
    GirValueId base_level;
    GirValueId level_count;
    GirValueId base_layer;
    GirValueId layer_count;
    GirImageUsage usage;
    u32 view_formats_len;
    const GirFormat *view_formats;
    GirValueId initial_access;
    GirValueId name;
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
    GirValueId swapchain;
};

typedef struct GirSwapchainImage GirSwapchainImage;
struct GirSwapchainImage {
    GirValueId swapchain;
    GirValueId acquire;
    GirFormat format;
    GirSamples samples;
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
    GirValueId color;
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
};

typedef struct GirCopyImageToBuffer GirCopyImageToBuffer;
struct GirCopyImageToBuffer {
    GirValueId image;
    GirValueId buffer;
    GIR_BOOL has_region;
    GirBufferImageCopy region;
};

typedef struct GirCopyBuffer GirCopyBuffer;
struct GirCopyBuffer {
    GirValueId src;
    GirValueId dst;
    GirBufferCopy region;
};

typedef struct GirFillBuffer GirFillBuffer;
struct GirFillBuffer {
    GirValueId buffer;
    u64 offset;
    u64 size;
    u32 data;
};

typedef struct GirUpdateBuffer GirUpdateBuffer;
struct GirUpdateBuffer {
    GirValueId buffer;
    GirValueId source;
    u32 data_len;
    const u8 *data;
    u64 offset;
};

typedef struct GirCopyImage GirCopyImage;
struct GirCopyImage {
    GirValueId src;
    GirValueId dst;
    GIR_BOOL has_region;
    GirImageCopy region;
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
    GIR_DISPATCH_SIZE_INVOCATIONS,
    GIR_DISPATCH_SIZE_INVOCATIONS_PER_PIXEL,
    GIR_DISPATCH_SIZE_INVOCATIONS_PER_ELEMENT,
    GIR_DISPATCH_SIZE_INDIRECT,
};
typedef enum GirDispatchSizeKind GirDispatchSizeKind;

typedef struct GirDispatchSize GirDispatchSize;
struct GirDispatchSize {
    GirDispatchSizeKind kind;
    GirValueId x;
    GirValueId y;
    GirValueId z;
    GirValueId resource;
    f32 scale[3];
    u64 element_size;
    u64 offset;
};

typedef struct GirDrawCount GirDrawCount;
struct GirDrawCount {
    GirValueId fixed;
    GirValueId buffer;
    u64 offset;
    GirValueId max;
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
};

typedef struct GirAttachmentClear GirAttachmentClear;
struct GirAttachmentClear {
    GirValueId attachment;
    GirValueId color;
};

typedef struct GirConstructQueryPool GirConstructQueryPool;
struct GirConstructQueryPool {
    GirQueryType type;
    u32 count;
};

typedef struct GirBuildAccelerationStructures GirBuildAccelerationStructures;
struct GirBuildAccelerationStructures {
    GirValueId builds;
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
    GirValueId render_area;
    GirValueId name;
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
struct GirBindVertexBuffers {
    GirValueId pass;
    u32 first_binding;
    GirValueId buffers;
    GirValueId offsets;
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
    GirValueId vertex_count;
    GirValueId instance_count;
    GirValueId first_vertex;
    GirValueId first_instance;
    GirDrawContext context;
};

typedef struct GirDrawIndexed GirDrawIndexed;
struct GirDrawIndexed {
    GirValueId pass;
    GirValueId index_count;
    GirValueId instance_count;
    GirValueId first_index;
    GirValueId vertex_offset;
    GirValueId first_instance;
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
    GirValueId x;
    GirValueId y;
    GirValueId z;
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
    GirValueId body;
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
    GirValueId name;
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
    GirValueId width;
    GirValueId height;
    GirValueId depth;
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

typedef struct GirLabel GirLabel;
struct GirLabel {
    GirLabelId label;
};

typedef struct GirSelectionMerge GirSelectionMerge;
struct GirSelectionMerge {
    GirLabelId merge;
};

typedef struct GirBranch GirBranch;
struct GirBranch {
    GirLabelId target;
};

typedef struct GirBranchConditional GirBranchConditional;
struct GirBranchConditional {
    GirValueId condition;
    GirLabelId true_label;
    GirLabelId false_label;
};

typedef struct GirPhiIncoming GirPhiIncoming;
struct GirPhiIncoming {
    GirValueId value;
    GirLabelId label;
};

typedef struct GirPhi GirPhi;
struct GirPhi {
    u32 incoming_len;
    const GirPhiIncoming *incoming;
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
    GIR_IR_VARIABLE,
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
    GIR_IR_LABEL,
    GIR_IR_SELECTION_MERGE,
    GIR_IR_BRANCH,
    GIR_IR_BRANCH_CONDITIONAL,
    GIR_IR_RETURN,
    GIR_IR_PHI,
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
        GirVariable variable;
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
        GirLabel label;
        GirSelectionMerge selection_merge;
        GirBranch branch;
        GirBranchConditional branch_conditional;
        GirPhi phi;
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
// A barrier with no resource orders every buffer access.
GIR_BOOL gir_barrier_is_memory(const GirBarrier *barrier);

GIR_BOOL gir_descriptor_image_value(const GirDescriptor *descriptor, GirValueId *image);
GIR_BOOL gir_descriptor_buffer_value(const GirDescriptor *descriptor, GirValueId *buffer);
GIR_BOOL gir_descriptor_resource(const GirDescriptor *descriptor, GirValueId *resource);
GIR_BOOL gir_descriptor_supports_type(const GirDescriptor *descriptor, GirDescriptorType type);

GIR_BOOL gir_draw_count_buffer(const GirDrawCount *count, GirValueId *buffer);
u32 gir_scaled(u64 count, f32 scale);

GirUnderlyingObject gir_ir_underlying_object(const GirIR *ir);
GirSideEffect gir_ir_side_effects(const GirIR *ir);
GIR_BOOL gir_ir_is_terminator(const GirIR *ir);
GIR_BOOL gir_ir_opens_region(const GirIR *ir);
GIR_BOOL gir_ir_closes_region(const GirIR *ir);
// The pipeline a draw or dispatch runs, GIR_NULLPTR for everything else.
const GirPipelineId *gir_ir_pipeline_of(const GirIR *ir);
GirDrawContext *gir_ir_draw_context(GirIR *ir);

GIR_BOOL gir_ir_next_operand(const GirIR *ir, u32 *cursor, GirValueId *operand);
GIR_BOOL gir_ir_next_resource_effect(const GirIR *ir, u32 *cursor, GirResourceEffect *effect);

GirResourceResolution
gir_ir_resolution_for(GirValueId id, const GirIR *ir, const GirResourceResolution *next);

#endif
