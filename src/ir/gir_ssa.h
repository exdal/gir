#ifndef GIR_SSA_H
#define GIR_SSA_H

#include "gir/gir_module.h"

// the SSA layer handles lower onto, where a write takes a version and returns the next
// imports are not deduplicated and currency is unchecked, so tests can record exact IR

GirValueId gir_ssa_transient_buffer(GirModule *module, const GirBufferInfo *info);
GirValueId gir_ssa_import_buffer(GirModule *module, const GirBuffer *buffer, GirAccess access);
GirValueId gir_ssa_transient_image(GirModule *module, const GirImageInfo *info);
GirValueId gir_ssa_import_image(GirModule *module, const GirImage *image, GirAccess access);
GirValueId gir_ssa_set_name(GirModule *module, GirValueId id, const char *name);

GirValueId gir_ssa_view(
    GirModule *module, GirValueId image, const GirSubresource *range, GirFormat format,
    GirImageViewType view_type
);
GirValueId gir_ssa_mip(GirModule *module, GirValueId image, u32 level);
GirValueId gir_ssa_subrange(
    GirModule *module, GirValueId image, u32 base_mip, u32 mip_count, u32 base_layer,
    u32 layer_count
);
GirValueId gir_ssa_whole(GirModule *module, GirValueId image);
// returns the whole image
GirValueId
gir_ssa_generate_mips(GirModule *module, GirValueId image, u32 base_level, u32 level_count);

GirValueId gir_ssa_acquire_next_image(
    GirModule *module, const GirExternalSwapchain *swapchain, GirFormat format, GirSamples samples,
    const GirExtent2D *extent
);
GirValueId gir_ssa_export_to(
    GirModule *module, GirValueId resource, GirAccess access, GirDomainFlag dst_domain
);
GirValueId gir_ssa_present(GirModule *module, GirValueId attachment);
GirValueId gir_ssa_keep(GirModule *module, GirValueId value);

GirValueId gir_ssa_clear(GirModule *module, GirValueId attachment, const GirClearValue *color);
GirValueId gir_ssa_blit(GirModule *module, GirValueId src, GirValueId dst, GirFilter filter);
GirValueId gir_ssa_copy_buffer_to_image(GirModule *module, GirValueId buffer, GirValueId image);
GirValueId gir_ssa_copy_buffer_to_image_region(
    GirModule *module, GirValueId buffer, GirValueId image, const GirBufferImageCopy *region
);
GirValueId gir_ssa_copy_image_to_buffer(GirModule *module, GirValueId image, GirValueId buffer);
GirValueId gir_ssa_copy_image_to_buffer_region(
    GirModule *module, GirValueId image, GirValueId buffer, const GirBufferImageCopy *region
);
// a null region is {0, 0, GIR_WHOLE_SIZE}
GirValueId
gir_ssa_copy_buffer(GirModule *module, GirValueId src, GirValueId dst, const GirBufferCopy *region);
// GIR_WHOLE_SIZE as size fills from offset to the end of the buffer
GirValueId
gir_ssa_fill_buffer(GirModule *module, GirValueId buffer, u32 data, u64 offset, u64 size);
GirValueId gir_ssa_update_buffer(
    GirModule *module, GirValueId buffer, usize data_len, const void *data, u64 offset
);
GirValueId gir_ssa_copy_image(GirModule *module, GirValueId src, GirValueId dst);
GirValueId gir_ssa_copy_image_region(
    GirModule *module, GirValueId src, GirValueId dst, const GirImageCopy *region
);
GirValueId gir_ssa_resolve(GirModule *module, GirValueId src, GirValueId dst);
GirValueId gir_ssa_resolve_region(
    GirModule *module, GirValueId src, GirValueId dst, const GirImageCopy *region
);

GirValueId gir_ssa_transient_query_pool(GirModule *module, GirQueryType type, u32 count);
GirValueId gir_ssa_import_query_pool(GirModule *module, const GirQueryPool *pool);
// builds must stay valid until execute, and results holds one value per resource
void gir_ssa_build_acceleration_structures(
    GirModule *module, const void *builds, u32 builds_len,
    const GirAccelerationStructureAddress *addresses, u32 addresses_len,
    const GirResourceAccess *resources, u32 resources_len, GirValueId *results
);
GirValueId gir_ssa_write_acceleration_structure_properties(
    GirModule *module, GirValueId source, const GirExternalAccelerationStructure *structure,
    GirValueId queries, u32 first_query
);
GirValueId gir_ssa_copy_acceleration_structure(
    GirModule *module, GirValueId src, GirValueId dst,
    const GirExternalAccelerationStructure *source,
    const GirExternalAccelerationStructure *destination, GirAccelerationStructureCopyMode mode
);

// a pass takes every resource it touches and gives back a fresh value of each
void gir_ssa_begin_rendering(
    GirModule *module, const GirResourceAccess *attachments, u32 attachments_len
);
void gir_ssa_begin_rendering_area(
    GirModule *module, const GirResourceAccess *attachments, u32 attachments_len,
    const GirExtent2D *render_area, u32 layer_count, u32 view_mask
);
void
gir_ssa_begin_compute(GirModule *module, const GirResourceAccess *attachments, u32 attachments_len);
// results has room for one value per declared attachment, in declaration order
void gir_ssa_end_rendering(GirModule *module, GirValueId *results);
void gir_ssa_end_compute(GirModule *module, GirValueId *results);

void gir_ssa_push_constant_address(GirModule *module, u32 offset, GirValueId buffer);

void gir_ssa_bind_image(GirModule *module, u32 set, u32 binding, GirValueId image);
void gir_ssa_bind_image_format(
    GirModule *module, u32 set, u32 binding, GirValueId image, GirFormat view_format
);
void gir_ssa_bind_texture(
    GirModule *module, u32 set, u32 binding, GirValueId image, const GirExternalSampler *sampler
);
void gir_ssa_bind_buffer(GirModule *module, u32 set, u32 binding, GirValueId buffer);
void gir_ssa_bind_buffer_range(
    GirModule *module, u32 set, u32 binding, GirValueId buffer, u64 offset, u64 range
);
void gir_ssa_bind_texel_buffer(
    GirModule *module, u32 set, u32 binding, GirValueId buffer, const GirExternalBufferView *view
);
void gir_ssa_bind_acceleration_structure(
    GirModule *module, u32 set, u32 binding, GirValueId backing_buffer,
    const GirExternalAccelerationStructure *acceleration_structure
);

void gir_ssa_bind_vertex_buffer(GirModule *module, u32 binding, GirValueId buffer, u64 offset);
void gir_ssa_bind_vertex_buffers(
    GirModule *module, u32 first_binding, u32 buffers_len, const GirValueId *buffers,
    const u64 *offsets
);
void
gir_ssa_bind_index_buffer(GirModule *module, GirValueId buffer, GirIndexType index_type, u64 offset);

void
gir_ssa_draw_indirect(GirModule *module, GirValueId buffer, u32 draw_count, u64 offset, u32 stride);
void gir_ssa_draw_indexed_indirect(
    GirModule *module, GirValueId buffer, u32 draw_count, u64 offset, u32 stride
);
void gir_ssa_draw_indirect_count(
    GirModule *module, GirValueId buffer, u64 offset, GirValueId count_buffer, u64 count_offset,
    u32 max_draw_count, u32 stride
);
void gir_ssa_draw_indexed_indirect_count(
    GirModule *module, GirValueId buffer, u64 offset, GirValueId count_buffer, u64 count_offset,
    u32 max_draw_count, u32 stride
);
void gir_ssa_draw_mesh_tasks_indirect(
    GirModule *module, GirValueId buffer, u32 draw_count, u64 offset, u32 stride
);
void gir_ssa_draw_mesh_tasks_indirect_count(
    GirModule *module, GirValueId buffer, u64 offset, GirValueId count_buffer, u64 count_offset,
    u32 max_draw_count, u32 stride
);

void
gir_ssa_dispatch_invocations_per_pixel(GirModule *module, GirValueId image, const f32 scale[3]);
void gir_ssa_dispatch_invocations_per_element(
    GirModule *module, GirValueId buffer, u64 element_size, f32 scale
);
void gir_ssa_dispatch_indirect(GirModule *module, GirValueId buffer, u64 offset);

#endif
