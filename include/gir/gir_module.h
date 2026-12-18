#ifndef GIR_MODULE_H
#define GIR_MODULE_H

#include "gir/gir_access.h"
#include "gir/gir_common.h"
#include "gir/gir_pipeline.h"
#include "gir/gir_types.h"

GIR_EXTERN_C_BEGIN

typedef struct GirModule GirModule;
typedef struct GirProgram GirProgram;

#define GIR_WHOLE_SIZE (~(u64)0)

#define GIR_DRAW_INDIRECT_STRIDE            16
#define GIR_DRAW_INDEXED_INDIRECT_STRIDE    20
#define GIR_DRAW_MESH_TASKS_INDIRECT_STRIDE 12

typedef struct GirResourceAccess GirResourceAccess;
struct GirResourceAccess {
    GirValueId resource;
    GirAccess access;
};

GirModule *gir_module_new(void);
void gir_module_free(GirModule *module);

GirValueId gir_transient_buffer(GirModule *module, const GirBufferInfo *info);
GirValueId gir_import_buffer(GirModule *module, const GirBuffer *buffer, GirAccess access);
GirValueId gir_transient_image(GirModule *module, const GirImageInfo *info);
GirValueId gir_import_image(GirModule *module, const GirImage *image, GirAccess access);
GirValueId gir_set_name(GirModule *module, GirValueId id, const char *name);

GirValueId gir_view(
    GirModule *module, GirValueId image, const GirSubresource *range, GirFormat format,
    GirImageViewType view_type
);
GirValueId gir_mip(GirModule *module, GirValueId image, u32 level);
GirValueId gir_subrange(
    GirModule *module, GirValueId image, u32 base_mip, u32 mip_count, u32 base_layer,
    u32 layer_count
);
GirValueId gir_whole(GirModule *module, GirValueId image);
// Fills mips [base_level + 1, base_level + level_count) by blitting each from the one above and
// returns the whole image.
GirValueId gir_generate_mips(GirModule *module, GirValueId image, u32 base_level, u32 level_count);

GirValueId gir_acquire_next_image(
    GirModule *module, const GirExternalSwapchain *swapchain, GirFormat format, GirSamples samples,
    const GirExtent2D *extent
);
GirValueId
gir_export_to(GirModule *module, GirValueId resource, GirAccess access, GirDomainFlag dst_domain);
GirValueId gir_present(GirModule *module, GirValueId attachment);
GirValueId gir_keep(GirModule *module, GirValueId value);

GirValueId gir_clear(GirModule *module, GirValueId attachment, const GirClearValue *color);
GirValueId gir_blit(GirModule *module, GirValueId src, GirValueId dst, GirFilter filter);
GirValueId gir_copy_buffer_to_image(GirModule *module, GirValueId buffer, GirValueId image);
GirValueId gir_copy_buffer_to_image_region(
    GirModule *module, GirValueId buffer, GirValueId image, const GirBufferImageCopy *region
);
GirValueId gir_copy_image_to_buffer(GirModule *module, GirValueId image, GirValueId buffer);
GirValueId gir_copy_image_to_buffer_region(
    GirModule *module, GirValueId image, GirValueId buffer, const GirBufferImageCopy *region
);
// A null region is {0, 0, GIR_WHOLE_SIZE}.
GirValueId
gir_copy_buffer(GirModule *module, GirValueId src, GirValueId dst, const GirBufferCopy *region);
// Pass GIR_WHOLE_SIZE as size to fill from offset to the end of the buffer.
GirValueId gir_fill_buffer(GirModule *module, GirValueId buffer, u32 data, u64 offset, u64 size);
GirValueId gir_update_buffer(
    GirModule *module, GirValueId buffer, usize data_len, const void *data, u64 offset
);
GirValueId gir_copy_image(GirModule *module, GirValueId src, GirValueId dst);
GirValueId
gir_copy_image_region(GirModule *module, GirValueId src, GirValueId dst, const GirImageCopy *region);
GirValueId gir_resolve(GirModule *module, GirValueId src, GirValueId dst);
GirValueId
gir_resolve_region(GirModule *module, GirValueId src, GirValueId dst, const GirImageCopy *region);

GirValueId gir_transient_query_pool(GirModule *module, GirQueryType type, u32 count);
GirValueId gir_import_query_pool(GirModule *module, const GirQueryPool *pool);
// builds points at builds_len build descriptions of the driver's own. They are read when the
// program executes, so they must stay valid until it has. results has room for one value per
// resource, in order.
void gir_build_acceleration_structures(
    GirModule *module, const void *builds, u32 builds_len,
    const GirAccelerationStructureAddress *addresses, u32 addresses_len,
    const GirResourceAccess *resources, u32 resources_len, GirValueId *results
);
GirValueId gir_write_acceleration_structure_properties(
    GirModule *module, GirValueId source, const GirExternalAccelerationStructure *structure,
    GirValueId queries, u32 first_query
);
GirValueId gir_copy_acceleration_structure(
    GirModule *module, GirValueId src, GirValueId dst,
    const GirExternalAccelerationStructure *source,
    const GirExternalAccelerationStructure *destination, GirAccelerationStructureCopyMode mode
);

// Passes take every resource they touch with how, and give back a fresh value of each. A module
// has at most one pass open, the builders below record into it.
void
gir_begin_rendering(GirModule *module, const GirResourceAccess *attachments, u32 attachments_len);
void gir_begin_rendering_area(
    GirModule *module, const GirResourceAccess *attachments, u32 attachments_len,
    const GirExtent2D *render_area, u32 layer_count, u32 view_mask
);
void
gir_begin_compute(GirModule *module, const GirResourceAccess *attachments, u32 attachments_len);
// results has room for one value per declared attachment, in declaration order.
void gir_end_rendering(GirModule *module, GirValueId *results);
void gir_end_compute(GirModule *module, GirValueId *results);

void gir_with_name(GirModule *module, const char *name);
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
// A zero line width is 1.
void gir_set_rasterization(GirModule *module, const GirRasterizationState *rasterization);
void gir_set_dynamic_state(GirModule *module, GirDynamicState dynamic);
void gir_set_viewport(GirModule *module, u32 index, const GirViewport *viewport);
// The viewport covers depth 0 to 1.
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
// Records a callback into the open pass. user_size bytes at user are copied into the module and fn
// is given the copy, so they need not outlive the call. A zero user_size hands user to fn as it is.
void gir_record(GirModule *module, GirCallbackFn fn, const void *user, usize user_size);

void gir_dispatch(GirModule *module, u32 groups_x, u32 groups_y, u32 groups_z);
void gir_dispatch_invocations(GirModule *module, u32 x, u32 y, u32 z);
void gir_dispatch_invocations_per_pixel(GirModule *module, GirValueId image, const f32 scale[3]);
void gir_dispatch_invocations_per_element(
    GirModule *module, GirValueId buffer, u64 element_size, f32 scale
);
void gir_dispatch_indirect(GirModule *module, GirValueId buffer, u64 offset);
void gir_trace_rays(GirModule *module, u32 width, u32 height, u32 depth);

// Returns GIR_NULLPTR for invalid or cyclic value dependencies, or descriptors that do not fit the
// pipelines they are consumed by. A GIR_NULLPTR pipelines checks nothing against a reflection, so
// it only suits modules that write no descriptors.
// Compiling leaves the module unchanged, and the program keeps nothing of it: it holds no payload
// and no pointer into the module, which may be freed right after. The program runs on any module
// whose shape equals this one's (see gir_execute), with that module's payload. What it decided also
// rests on what pipelines reflected, so a program is only reused against the same reflection. The
// program keeps pipelines for callbacks to resolve their descriptors, so its user must outlive it.
GirProgram *gir_module_compile(
    const GirModule *module, const GirPipelineBindings *pipelines, usize roots_len,
    const GirValueId *roots
);
void gir_program_free(GirProgram *program);

GIR_EXTERN_C_END

#endif
