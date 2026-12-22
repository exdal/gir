#ifndef GIR_MODULE_H
#define GIR_MODULE_H

#include "gir/gir_access.h"
#include "gir/gir_common.h"
#include "gir/gir_pipeline.h"
#include "gir/gir_types.h"

GIR_EXTERN_C_BEGIN

#define GIR_DRAW_INDIRECT_STRIDE            16
#define GIR_DRAW_INDEXED_INDIRECT_STRIDE    20
#define GIR_DRAW_MESH_TASKS_INDIRECT_STRIDE 12

// recording order orders accesses: a read before a write sees the old contents
// an error inside a pass drops the pass, outside one only the call

typedef struct GirResourceAccess GirResourceAccess;
struct GirResourceAccess {
    GirValueId resource;
    GirAccess access;
};

GirModule *gir_module_new(void);
void gir_module_free(GirModule *module);

// graph-owned GPU scratch, which refuses host-visible locations as those come from an allocator
GirValueId gir_transient_buffer(GirModule *module, const GirBufferInfo *info);
GirValueId gir_transient_image(GirModule *module, const GirImageInfo *info);
// a repeated import returns the same handle, and one that disagrees is an error
GirValueId gir_import_buffer(GirModule *module, const GirBuffer *buffer, GirAccess access);
GirValueId gir_import_image(GirModule *module, const GirImage *image, GirAccess access);
void gir_set_name(GirModule *module, GirValueId resource, const char *name);

// a view handle names part of an image and may be used wherever the image may
// a view of a buffer is an error
GirValueId gir_view(
    GirModule *module, GirValueId image, const GirSubresource *range, GirFormat format,
    GirImageViewType view_type
);
GirValueId gir_mip(GirModule *module, GirValueId image, u32 level);
GirValueId gir_subrange(
    GirModule *module, GirValueId image, u32 base_mip, u32 mip_count, u32 base_layer,
    u32 layer_count
);
// what the image was made with, all zero and an error for what is no image, still there after export
// a view has its own format, levels and layers and the extent of its first level, and its view type
// is GIR_IMAGE_VIEW_TYPE_AUTO unless it was given one
// an import tells no flags and may leave its counts GIR_REMAINING, a swapchain image tells no usage
// name and view_formats are the module's and live as long as its ids
GirImageInfo gir_image_info(GirModule *module, GirValueId image);
// fills mips [base_level + 1, base_level + level_count) by blitting each from the one above
// fewer than 2 levels is a no-op, and levels past the image are an error
void gir_generate_mips(GirModule *module, GirValueId image, u32 base_level, u32 level_count);

GirValueId gir_acquire_next_image(
    GirModule *module, const GirExternalSwapchain *swapchain, GirFormat format, GirSamples samples,
    const GirExtent2D *extent
);
// nothing may use the resource after
void
gir_export_to(GirModule *module, GirValueId resource, GirAccess access, GirDomainFlag dst_domain);
void gir_present(GirModule *module, GirValueId image);
// keeps the work behind the final contents though nothing after the frame sees them
void gir_keep(GirModule *module, GirValueId resource);
// the frame's work starts after the point, as if it was submitted after it on one queue
// for work of another context or gir_execute, the imports' accesses still sync the memory
// a point the driver never gave fails the frame's submit with GIR_ERROR_DRIVER
void gir_after(GirModule *module, GirSyncPoint sync_point);

void gir_clear(GirModule *module, GirValueId image, const GirClearValue *color);
void gir_blit(GirModule *module, GirValueId src, GirValueId dst, GirFilter filter);
void gir_copy_buffer_to_image(GirModule *module, GirValueId buffer, GirValueId image);
void gir_copy_buffer_to_image_region(
    GirModule *module, GirValueId buffer, GirValueId image, const GirBufferImageCopy *region
);
void gir_copy_image_to_buffer(GirModule *module, GirValueId image, GirValueId buffer);
void gir_copy_image_to_buffer_region(
    GirModule *module, GirValueId image, GirValueId buffer, const GirBufferImageCopy *region
);
// a null region is {0, 0, GIR_WHOLE_SIZE}
void
gir_copy_buffer(GirModule *module, GirValueId src, GirValueId dst, const GirBufferCopy *region);
// GIR_WHOLE_SIZE as size fills from offset to the end of the buffer
void gir_fill_buffer(GirModule *module, GirValueId buffer, u32 data, u64 offset, u64 size);
void gir_update_buffer(
    GirModule *module, GirValueId buffer, usize data_len, const void *data, u64 offset
);
void gir_copy_image(GirModule *module, GirValueId src, GirValueId dst);
void
gir_copy_image_region(GirModule *module, GirValueId src, GirValueId dst, const GirImageCopy *region);
void gir_resolve(GirModule *module, GirValueId src, GirValueId dst);
void
gir_resolve_region(GirModule *module, GirValueId src, GirValueId dst, const GirImageCopy *region);

GirValueId gir_transient_query_pool(GirModule *module, GirQueryType type, u32 count);
// imports of one external pool return the same handle, as for gir_import_buffer
GirValueId gir_import_query_pool(GirModule *module, const GirQueryPool *pool);
// builds are read at execute, so they must stay valid until then
void gir_build_acceleration_structures(
    GirModule *module, const void *builds, u32 builds_len,
    const GirAccelerationStructureAddress *addresses, u32 addresses_len,
    const GirResourceAccess *resources, u32 resources_len
);
void gir_write_acceleration_structure_properties(
    GirModule *module, GirValueId source, const GirExternalAccelerationStructure *structure,
    GirValueId queries, u32 first_query
);
void gir_copy_acceleration_structure(
    GirModule *module, GirValueId src, GirValueId dst,
    const GirExternalAccelerationStructure *source,
    const GirExternalAccelerationStructure *destination, GirAccelerationStructureCopyMode mode
);

// at most one pass is open, the builders below record into it
void
gir_begin_rendering(GirModule *module, const GirResourceAccess *attachments, u32 attachments_len);
void gir_begin_rendering_area(
    GirModule *module, const GirResourceAccess *attachments, u32 attachments_len,
    const GirExtent2D *render_area, u32 layer_count, u32 view_mask
);
void
gir_begin_compute(GirModule *module, const GirResourceAccess *attachments, u32 attachments_len);
void gir_end_rendering(GirModule *module);
void gir_end_compute(GirModule *module);

void gir_with_name(GirModule *module, const char *name);
// the queue of the open compute pass, or between passes of the copy, fill or update just recorded
// a transfer queue may refuse depth or stencil copies and regions finer than its granularity
// an exclusive imported image a frame leaves on another queue goes back to graphics at its end,
// a graphics submit that a concurrent image does not need
void gir_with_domain(GirModule *module, GirDomainFlag domain);

void gir_push_constant_bytes(GirModule *module, u32 offset, usize data_len, const void *data);
void gir_push_constant_address(GirModule *module, u32 offset, GirValueId buffer);
void gir_specialize(GirModule *module, u32 id, const GirSpecValue *value);

void gir_bind_graphics_pipeline(GirModule *module, GirPipelineId pipeline);
void gir_bind_compute_pipeline(GirModule *module, GirPipelineId pipeline);
void gir_bind_ray_tracing_pipeline(GirModule *module, GirPipelineId pipeline);

void gir_bind_image(GirModule *module, u32 set, u32 binding, GirValueId image);
void gir_bind_image_format(
    GirModule *module, u32 set, u32 binding, GirValueId image, GirFormat view_format
);
void gir_bind_texture(
    GirModule *module, u32 set, u32 binding, GirValueId image, const GirExternalSampler *sampler
);
void gir_bind_sampler(GirModule *module, u32 set, u32 binding, const GirExternalSampler *sampler);
void gir_bind_buffer(GirModule *module, u32 set, u32 binding, GirValueId buffer);
void gir_bind_buffer_range(
    GirModule *module, u32 set, u32 binding, GirValueId buffer, u64 offset, u64 range
);
void gir_bind_texel_buffer(
    GirModule *module, u32 set, u32 binding, GirValueId buffer, const GirExternalBufferView *view
);
void gir_bind_acceleration_structure(
    GirModule *module, u32 set, u32 binding, GirValueId backing_buffer,
    const GirExternalAccelerationStructure *acceleration_structure
);

void gir_bind_vertex_buffer(GirModule *module, u32 binding, GirValueId buffer, u64 offset);
void gir_bind_vertex_buffers(
    GirModule *module, u32 first_binding, u32 buffers_len, const GirValueId *buffers,
    const u64 *offsets
);
void
gir_bind_index_buffer(GirModule *module, GirValueId buffer, GirIndexType index_type, u64 offset);

void gir_set_primitive_topology(GirModule *module, GirPrimitiveTopology topology);
void gir_set_patch_control_points(GirModule *module, u32 count);
void gir_set_depth(GirModule *module, const GirDepthState *depth);
void gir_set_stencil(GirModule *module, const GirStencilState *stencil);
// a zero line width is 1
void gir_set_rasterization(GirModule *module, const GirRasterizationState *rasterization);
void gir_set_dynamic_state(GirModule *module, GirDynamicState dynamic);
void gir_set_viewport(GirModule *module, u32 index, const GirViewport *viewport);
// the viewport covers depth 0 to 1
void gir_set_viewport_rect(GirModule *module, u32 index, const GirRect2DSpec *rect);
void gir_set_scissor(GirModule *module, u32 index, const GirRect2DSpec *rect);
void gir_set_color_blend(GirModule *module, u32 index, const GirColorBlendState *blend);
void gir_set_color_blend_preset(GirModule *module, u32 index, GirBlendPreset preset);
void gir_broadcast_color_blend(GirModule *module, const GirColorBlendState *blend);
void gir_broadcast_color_blend_preset(GirModule *module, GirBlendPreset preset);

void gir_draw(GirModule *module, u32 vertex_count, u32 instance_count);
void gir_draw_range(
    GirModule *module, u32 vertex_count, u32 instance_count, u32 first_vertex, u32 first_instance
);
void gir_draw_indexed(GirModule *module, u32 index_count, u32 instance_count);
void gir_draw_indexed_range(
    GirModule *module, u32 index_count, u32 instance_count, u32 first_index, i32 vertex_offset,
    u32 first_instance
);
void
gir_draw_indirect(GirModule *module, GirValueId buffer, u32 draw_count, u64 offset, u32 stride);
void gir_draw_indexed_indirect(
    GirModule *module, GirValueId buffer, u32 draw_count, u64 offset, u32 stride
);
void gir_draw_indirect_count(
    GirModule *module, GirValueId buffer, u64 offset, GirValueId count_buffer, u64 count_offset,
    u32 max_draw_count, u32 stride
);
void gir_draw_indexed_indirect_count(
    GirModule *module, GirValueId buffer, u64 offset, GirValueId count_buffer, u64 count_offset,
    u32 max_draw_count, u32 stride
);
void gir_draw_mesh_tasks(GirModule *module, u32 x, u32 y, u32 z);
void gir_draw_mesh_tasks_indirect(
    GirModule *module, GirValueId buffer, u32 draw_count, u64 offset, u32 stride
);
void gir_draw_mesh_tasks_indirect_count(
    GirModule *module, GirValueId buffer, u64 offset, GirValueId count_buffer, u64 count_offset,
    u32 max_draw_count, u32 stride
);
// copies user_size bytes at user, or passes user as is when user_size is 0
void gir_record(GirModule *module, GirCallbackFn fn, const void *user, usize user_size);

void gir_dispatch(GirModule *module, u32 groups_x, u32 groups_y, u32 groups_z);
void gir_dispatch_invocations(GirModule *module, u32 x, u32 y, u32 z);
void gir_dispatch_invocations_per_pixel(GirModule *module, GirValueId image, const f32 scale[3]);
void gir_dispatch_invocations_per_element(
    GirModule *module, GirValueId buffer, u64 element_size, f32 scale
);
void gir_dispatch_indirect(GirModule *module, GirValueId buffer, u64 offset);
void gir_trace_rays(GirModule *module, u32 width, u32 height, u32 depth);

// GIR_NULLPTR on cycles or descriptors not fitting the pipelines
// a program keeps nothing of the module but keeps pipelines, which must outlive it
GirProgram *gir_module_compile(const GirModule *module, const GirPipelineBindings *pipelines);
void gir_program_free(GirProgram *program);

GIR_EXTERN_C_END

#endif
