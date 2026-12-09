#ifndef GIR_MODULE_H
#define GIR_MODULE_H

#include "gir/gir_access.h"
#include "gir/gir_common.h"
#include "gir/gir_types.h"

typedef struct GirModule GirModule;
typedef struct GirProgram GirProgram;

typedef u32 GirValueId;

#define GIR_INVALID_VALUE (~(GirValueId)0)

#define GIR_WHOLE_SIZE (~(u64)0)

GirModule *gir_module_new(void);
void gir_module_free(GirModule *module);

GirValueId gir_transient_buffer(GirModule *module, const GirBufferInfo *info);
GirValueId gir_import_buffer(GirModule *module, const GirBuffer *buffer, GirAccess access);
GirValueId gir_transient_image(GirModule *module, const GirImageInfo *info);
GirValueId
gir_transient_image_sized(GirModule *module, const GirImageInfo *info, GirValueId extent);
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
GirValueId gir_acquire_next_image_from(
    GirModule *module, GirValueId swapchain, GirFormat format, GirSamples samples
);
GirValueId
gir_export_to(GirModule *module, GirValueId resource, GirAccess access, GirDomainFlag dst_domain);
GirValueId gir_present(GirModule *module, GirValueId attachment);
GirValueId gir_keep(GirModule *module, GirValueId value);

GirValueId gir_clear(GirModule *module, GirValueId attachment, const GirClearValue *color);
GirValueId gir_clear_from(GirModule *module, GirValueId attachment, GirValueId color);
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
GirValueId
gir_update_buffer_from(GirModule *module, GirValueId buffer, GirValueId source, u64 offset);
GirValueId gir_copy_image(GirModule *module, GirValueId src, GirValueId dst);
GirValueId
gir_copy_image_region(GirModule *module, GirValueId src, GirValueId dst, const GirImageCopy *region);
GirValueId gir_resolve(GirModule *module, GirValueId src, GirValueId dst);
GirValueId
gir_resolve_region(GirModule *module, GirValueId src, GirValueId dst, const GirImageCopy *region);

// Returns NULL for invalid or cyclic value dependencies, duplicate labels, or missing targets.
GirProgram *gir_module_compile(const GirModule *module, usize roots_len, const GirValueId *roots);
void gir_program_free(GirProgram *program);

#endif
