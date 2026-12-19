#include "ir/gir_module.h"

#include "base/gir_arena.h"
#include "base/gir_hash.h"
#include "ir/gir_ssa.h"

#include <string.h>

static GIR_BOOL
gir_type_equal(GirType a, GirType b) {
    return a.kind == b.kind && a.format == b.format && a.samples == b.samples;
}

static u64
gir_type_hash(GirType type) {
    u64 hash = gir_hash_u64(GIR_HASH_SEED, type.kind);
    hash = gir_hash_u64(hash, type.format);
    hash = gir_hash_u64(hash, type.samples);

    return hash;
}

static GIR_BOOL
gir_constant_equal(GirConstant a, GirConstant b) {
    return a.kind == b.kind && a.access == b.access;
}

static u64
gir_constant_hash(GirConstant c) {
    return gir_hash_u64(gir_hash_u64(GIR_HASH_SEED, c.kind), c.access);
}

static GIR_BOOL
gir_buffer_image_copy_is_empty(const GirBufferImageCopy *region) {
    return region->image_extent.width == 0 || region->image_extent.height == 0 ||
           region->image_extent.depth == 0;
}

static GIR_BOOL
gir_image_copy_is_empty(const GirImageCopy *region) {
    return region->extent.width == 0 || region->extent.height == 0 || region->extent.depth == 0;
}

static GirImageViewType
gir_default_view_type(const GirImageInfo *info) {
    if (info->view_type != GIR_IMAGE_VIEW_TYPE_AUTO) {
        return info->view_type;
    }

    switch (info->image_type) {
    case GIR_IMAGE_TYPE_1D:
        return info->array_layers > 1 ? GIR_IMAGE_VIEW_TYPE_1D_ARRAY : GIR_IMAGE_VIEW_TYPE_1D;
    case GIR_IMAGE_TYPE_3D: return GIR_IMAGE_VIEW_TYPE_3D;
    default:;
    }

    return info->array_layers > 1 ? GIR_IMAGE_VIEW_TYPE_2D_ARRAY : GIR_IMAGE_VIEW_TYPE_2D;
}

static GirImageInfo
gir_image_info_with_defaults(const GirImageInfo *info) {
    GirImageInfo result = *info;
    if (result.extent.depth == 0) {
        result.extent.depth = 1;
    }

    if (result.mip_levels == 0) {
        result.mip_levels = 1;
    }

    if (result.array_layers == 0) {
        result.array_layers = 1;
    }

    if (result.samples == 0) {
        result.samples = GIR_SAMPLES_1;
    }

    if (result.location == GIR_MEMORY_LOCATION_UNKNOWN) {
        result.location = GIR_MEMORY_LOCATION_GPU_ONLY;
    }

    return result;
}

GirImage
gir_image_with_defaults(const GirImage *image) {
    GirImage result = *image;
    if (result.extent.depth == 0) {
        result.extent.depth = 1;
    }

    if (result.samples == 0) {
        result.samples = GIR_SAMPLES_1;
    }

    return result;
}

static GirBufferInfo
gir_buffer_info_with_defaults(const GirBufferInfo *info) {
    GirBufferInfo result = *info;
    if (result.location == GIR_MEMORY_LOCATION_UNKNOWN) {
        result.location = GIR_MEMORY_LOCATION_GPU_ONLY;
    }

    if (result.alignment == 0) {
        result.alignment = 1;
    }

    return result;
}

GirModule *
gir_module_new(void) {
    return gir_module_new_in(ARENA_ALLOC());
}

GirModule *
gir_module_new_in(Arena *arena) {
    GIR_ASSERT(arena_pos(arena) == ARENA_HEADER_SIZE);

    GirModule *module = push_array(arena, GirModule, 1);
    module->arena = arena;

    return module;
}

void
gir_module_reset(GirModule *module) {
    Arena *arena = module->arena;
    struct GirContext *context = module->context;
    // the module leads its arena, so everything past it is what was recorded
    arena_pop_to(arena, (u64)((const u8 *)(module + 1) - (const u8 *)arena));
    // every array and map, the pass state's included, pointed into what was just popped
    *module = (GirModule){.arena = arena, .context = context};
}

void
gir_module_free(GirModule *module) {
    arena_release(module->arena);
}

const GirIR *
gir_module_get(const GirModule *module, GirValueId id) {
    return &module->instructions.data[id];
}

GirValueId
gir_module_emit(GirModule *module, GirIR ir) {
    const GirValueId id = module->instructions.len;
    GIR_ASSERT(id != GIR_INVALID_VALUE);

    const GirUnderlyingObject object = gir_ir_underlying_object(&ir);
    const GirResourceResolution *next = GIR_NULLPTR;
    const GIR_BOOL is_chained =
        object.kind == GIR_UNDERLYING_FORWARDS || object.kind == GIR_UNDERLYING_ELEMENT;
    if (is_chained && object.next < module->resolutions.len) {
        next = &module->resolutions.data[object.next];
    }

    const GirResourceResolution resolution = gir_ir_resolution_for(id, &ir, next);
    gir_array_push(module->arena, &module->instructions, ir);
    gir_array_push(module->arena, &module->resolutions, resolution);
    module->has_command = gir_ir_command_domain(&ir) != GIR_NULLPTR;
    module->command = id;

    return id;
}

const char *
gir_module_copy_name(GirModule *module, const char *name) {
    if (!name || name[0] == '\0') {
        return GIR_NULLPTR;
    }

    const usize len = strlen(name) + 1;
    char *copied = push_array_no_zero(module->arena, char, len);
    memcpy(copied, name, len);

    return copied;
}

GirValueId
gir_module_lower_type(GirModule *module, GirType type) {
    u64 key = gir_type_hash(type);
    while (true) {
        const u64 *found = gir_map_get(&module->types, key);
        if (!found) {
            break;
        }

        const GirIR *existing = gir_module_get(module, (GirValueId)*found);
        if (gir_type_equal(existing->type, type)) {
            return (GirValueId)*found;
        }

        key++;
    }

    const GirValueId id = gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_TYPE, //
            .type = type
        }
    );

    gir_map_set(module->arena, &module->types, key, id);

    return id;
}

GirValueId
gir_module_lower_buffer_type(GirModule *module) {
    return gir_module_lower_type(
        module,
        (GirType){
            .kind = GIR_TYPE_KIND_BUFFER,
            .format = GIR_FORMAT_UNDEFINED,
            .samples = GIR_SAMPLES_1,
        }
    );
}

GirValueId
gir_module_lower_constant(GirModule *module, GirConstant constant) {
    u64 key = gir_constant_hash(constant);
    while (true) {
        const u64 *found = gir_map_get(&module->constants, key);
        if (!found) {
            break;
        }

        const GirIR *existing = gir_module_get(module, (GirValueId)*found);
        if (gir_constant_equal(existing->constant, constant)) {
            return (GirValueId)*found;
        }

        key++;
    }

    const GirValueId id = gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_CONST, //
            .constant = constant
        }
    );

    gir_map_set(module->arena, &module->constants, key, id);

    return id;
}

GirValueId
gir_module_lower_access(GirModule *module, GirAccess access) {
    return gir_module_lower_constant(
        module,
        (GirConstant){
            .kind = GIR_CONST_ACCESS, //
            .access = access
        }
    );
}

GirAccess
gir_module_resolve_access(const GirModule *module, GirValueId id) {
    const GirIR *ir = gir_module_get(module, id);
    GIR_ASSERT(ir->kind == GIR_IR_CONST && ir->constant.kind == GIR_CONST_ACCESS);

    return ir->constant.access;
}

GirValueId
gir_module_resource_root(const GirModule *module, GirValueId id) {
    if (id >= module->resolutions.len) {
        return id;
    }

    return module->resolutions.data[id].root;
}

GirSubresource
gir_module_resource_range(const GirModule *module, GirValueId id) {
    if (id >= module->resolutions.len) {
        return gir_subresource_whole();
    }

    return module->resolutions.data[id].range;
}

const GirIR *
gir_module_resolve_resource(const GirModule *module, GirValueId id) {
    if (id >= module->resolutions.len) {
        return GIR_NULLPTR;
    }

    const GirValueId base = module->resolutions.data[id].base;
    if (base == GIR_INVALID_VALUE || base >= module->instructions.len) {
        return GIR_NULLPTR;
    }

    return gir_module_get(module, base);
}

GIR_BOOL
gir_module_is_buffer(const GirModule *module, GirValueId id) {
    const GirValueId root = gir_module_resource_root(module, id);

    return root < module->instructions.len &&
           gir_module_get(module, root)->kind == GIR_IR_CONSTRUCT_BUFFER;
}

GIR_BOOL
gir_module_is_image(const GirModule *module, GirValueId id) {
    const GirIR *resource = gir_module_resolve_resource(module, id);

    return resource &&
           (resource->kind == GIR_IR_CONSTRUCT_IMAGE || resource->kind == GIR_IR_SWAPCHAIN_IMAGE);
}

void
gir_module_resource_elements(GirModule *module, GirValueId id, GirValueArray *elements) {
    const GirValueId root = gir_module_resource_root(module, id);
    const GirIR *array =
        root < module->instructions.len ? gir_module_get(module, root) : GIR_NULLPTR;
    if (!array || array->kind != GIR_IR_ARRAY) {
        gir_array_push(module->arena, elements, id);

        return;
    }

    for (u32 i = 0; i < array->array.elements_len; i++) {
        gir_module_resource_elements(module, array->array.elements[i], elements);
    }
}

GIR_BOOL
gir_module_image_format(
    const GirModule *module, GirValueId id, GirFormat *format, GirSamples *samples
) {
    const GirIR *resource = gir_module_resolve_resource(module, id);
    if (!resource) {
        return false;
    }

    if (resource->kind == GIR_IR_CONSTRUCT_IMAGE) {
        const GirIR *ir = gir_module_get(module, id);
        const GIR_BOOL is_reformatted =
            ir->kind == GIR_IR_VIEW && ir->view.format != GIR_FORMAT_UNDEFINED;
        *format = is_reformatted ? ir->view.format : resource->construct_image.format;
        *samples = resource->construct_image.samples;

        return true;
    }

    if (resource->kind == GIR_IR_SWAPCHAIN_IMAGE) {
        *format = resource->swapchain_image.format;
        *samples = resource->swapchain_image.samples;

        return true;
    }

    return false;
}

GIR_BOOL
gir_module_image_extent(const GirModule *module, GirValueId id, GirExtent3D *extent) {
    const GirIR *resource = gir_module_resolve_resource(module, id);
    if (!resource) {
        return false;
    }

    GirExtent3D full;
    switch (resource->kind) {
    case GIR_IR_CONSTRUCT_IMAGE: full = resource->construct_image.extent; break;
    case GIR_IR_SWAPCHAIN_IMAGE: {
        const GirExtent2D area = resource->swapchain_image.extent;
        full = (GirExtent3D){.width = area.width, .height = area.height, .depth = 1};
    } break;
    default: return false;
    }

    // a view onto a lower mip sees the extent of that mip
    const u32 level = gir_module_resource_range(module, id).base_level;
    extent->width = level < 32 ? GIR_MAX(full.width >> level, 1) : 1;
    extent->height = level < 32 ? GIR_MAX(full.height >> level, 1) : 1;
    extent->depth = level < 32 ? GIR_MAX(full.depth >> level, 1) : 1;

    return true;
}

GIR_BOOL
gir_module_buffer_size(const GirModule *module, GirValueId id, u64 *size) {
    const GirIR *resource = gir_module_resolve_resource(module, id);
    if (!resource || resource->kind != GIR_IR_CONSTRUCT_BUFFER) {
        return false;
    }

    *size = resource->construct_buffer.size;

    return true;
}

const GirDescriptorBinding *
gir_pipeline_bindings_get(const GirPipelineBindings *pipelines, GirPipelineId pipeline, u32 *len) {
    if (!pipelines || !pipelines->bindings) {
        return GIR_NULLPTR;
    }

    *len = 0;

    return pipelines->bindings(pipelines->user, pipeline, len);
}

GIR_BOOL
gir_pipeline_bindings_bindless_set(
    const GirPipelineBindings *pipelines, GirPipelineId pipeline, u32 *set
) {
    if (!pipelines || !pipelines->bindless_set) {
        return false;
    }

    return pipelines->bindless_set(pipelines->user, pipeline, set);
}

GirValueId
gir_module_lower_array(
    GirModule *module, GirValueId ty, u32 elements_len, const GirValueId *elements
) {
    GirValueId *copied = gir_array_clone(module->arena, elements, elements_len, sizeof(*elements));

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_ARRAY, //
            .array = {.ty = ty, .elements_len = elements_len, .elements = copied}
        }
    );
}

GirValueId
gir_module_lower_index(GirModule *module, GirValueId array, u32 index) {
    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_INDEX, //
            .index = {.array = array, .index = index}
        }
    );
}

GirValueId
gir_module_lower_return(GirModule *module) {
    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_RETURN //
        }
    );
}

GirValueId
gir_ssa_transient_image(GirModule *module, const GirImageInfo *info) {
    const GirImageInfo defaults = gir_image_info_with_defaults(info);
    info = &defaults;

    const GirValueId initial_access = gir_module_lower_access(module, GIR_ACCESS_NONE);
    gir_module_lower_type(
        module,
        (GirType){.kind = GIR_TYPE_KIND_IMAGE, .format = info->format, .samples = info->samples}
    );

    GirFormat *view_formats = gir_array_clone(
        module->arena,
        info->view_formats,
        info->view_formats_len,
        sizeof(*info->view_formats)
    );

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_CONSTRUCT_IMAGE,
            .construct_image = {
                .is_imported = false,
                .view_type = gir_default_view_type(info),
                .image_type = info->image_type,
                .flags = info->flags,
                .extent = info->extent,
                .format = info->format,
                .samples = info->samples,
                .base_level = 0,
                .level_count = info->mip_levels,
                .base_layer = 0,
                .layer_count = info->array_layers,
                .usage = info->usage,
                .view_formats_len = info->view_formats_len,
                .view_formats = view_formats,
                .initial_access = initial_access,
                .name = gir_module_copy_name(module, info->name),
            },
        }
    );
}

GirValueId
gir_ssa_import_image(GirModule *module, const GirImage *image, GirAccess access) {
    const GirImage defaults = gir_image_with_defaults(image);
    image = &defaults;

    const GirValueId initial_access = gir_module_lower_access(module, access);
    gir_module_lower_type(
        module,
        (GirType){.kind = GIR_TYPE_KIND_IMAGE, .format = image->format, .samples = image->samples}
    );

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_CONSTRUCT_IMAGE,
            .construct_image = {
                .is_imported = true,
                .external = image->external,
                .view_type = image->view_type,
                .image_type = image->image_type,
                .extent = image->extent,
                .format = image->format,
                .samples = image->samples,
                .base_level = image->base_level,
                .level_count = image->level_count,
                .base_layer = image->base_layer,
                .layer_count = image->layer_count,
                .usage = image->usage,
                .is_concurrent = image->is_concurrent,
                .initial_access = initial_access,
            },
        }
    );
}

GirValueId
gir_ssa_transient_buffer(GirModule *module, const GirBufferInfo *info) {
    const GirBufferInfo defaults = gir_buffer_info_with_defaults(info);
    info = &defaults;

    const GirValueId initial_access = gir_module_lower_access(module, GIR_ACCESS_NONE);
    gir_module_lower_buffer_type(module);

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_CONSTRUCT_BUFFER,
            .construct_buffer = {
                .is_imported = false,
                .size = info->size,
                .usage = info->usage,
                .location = info->location,
                .initial_access = initial_access,
                .name = gir_module_copy_name(module, info->name),
            },
        }
    );
}

GirValueId
gir_ssa_import_buffer(GirModule *module, const GirBuffer *buffer, GirAccess access) {
    gir_module_lower_buffer_type(module);
    const GirValueId initial_access = gir_module_lower_access(module, access);

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_CONSTRUCT_BUFFER,
            .construct_buffer = {
                .is_imported = true,
                .buffer = *buffer,
                .size = buffer->size,
                .location = GIR_MEMORY_LOCATION_UNKNOWN,
                .initial_access = initial_access,
            },
        }
    );
}

GirValueId
gir_ssa_set_name(GirModule *module, GirValueId id, const char *name) {
    const GirIRKind kind = gir_module_get(module, id)->kind;
    if (kind != GIR_IR_CONSTRUCT_BUFFER && kind != GIR_IR_CONSTRUCT_IMAGE &&
        kind != GIR_IR_BEGIN_RENDERING && kind != GIR_IR_BEGIN_COMPUTE) {
        return id;
    }

    const char *copied = gir_module_copy_name(module, name);
    GirIR *ir = &module->instructions.data[id];
    switch (kind) {
    case GIR_IR_CONSTRUCT_BUFFER: ir->construct_buffer.name = copied; break;
    case GIR_IR_CONSTRUCT_IMAGE: ir->construct_image.name = copied; break;
    case GIR_IR_BEGIN_RENDERING: ir->begin_rendering.name = copied; break;
    default: ir->begin_compute.name = copied; break;
    }

    return id;
}

GirValueId
gir_ssa_view(
    GirModule *module, GirValueId image, const GirSubresource *range, GirFormat format,
    GirImageViewType view_type
) {
    if (!gir_module_is_image(module, image)) {
        return image;
    }

    const GirValueId root = gir_module_resource_root(module, image);

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_VIEW,
            .view = {
                .image = image,
                .root = root,
                .range = *range,
                .format = format,
                .view_type = view_type,
            },
        }
    );
}

GirValueId
gir_ssa_mip(GirModule *module, GirValueId image, u32 level) {
    const GirSubresource range = gir_subresource_mip(level);

    return gir_ssa_view(module, image, &range, GIR_FORMAT_UNDEFINED, GIR_IMAGE_VIEW_TYPE_AUTO);
}

GirValueId
gir_ssa_subrange(
    GirModule *module, GirValueId image, u32 base_mip, u32 mip_count, u32 base_layer,
    u32 layer_count
) {
    const GirSubresource range = {
        .base_level = base_mip,
        .level_count = mip_count,
        .base_layer = base_layer,
        .layer_count = layer_count,
    };

    return gir_ssa_view(module, image, &range, GIR_FORMAT_UNDEFINED, GIR_IMAGE_VIEW_TYPE_AUTO);
}

GirValueId
gir_ssa_whole(GirModule *module, GirValueId image) {
    const GirSubresource range = gir_subresource_whole();

    return gir_ssa_view(module, image, &range, GIR_FORMAT_UNDEFINED, GIR_IMAGE_VIEW_TYPE_AUTO);
}

GirValueId
gir_ssa_generate_mips(GirModule *module, GirValueId image, u32 base_level, u32 level_count) {
    GirValueId current = image;
    for (u32 level = base_level + 1; level < base_level + level_count; level++) {
        const GirValueId src = gir_ssa_mip(module, current, level - 1);
        const GirValueId dst = gir_ssa_mip(module, current, level);
        current = gir_ssa_blit(module, src, dst, GIR_FILTER_LINEAR);
    }

    return gir_ssa_whole(module, current);
}

GirValueId
gir_ssa_acquire_next_image(
    GirModule *module, const GirExternalSwapchain *swapchain, GirFormat format, GirSamples samples,
    const GirExtent2D *extent
) {
    gir_module_lower_type(
        module,
        (GirType){.kind = GIR_TYPE_KIND_IMAGE, .format = format, .samples = samples}
    );
    const GirValueId acquire = gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_ACQUIRE_NEXT_IMAGE, //
            .acquire_next_image = {.swapchain = *swapchain}
        }
    );

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_SWAPCHAIN_IMAGE,
            .swapchain_image = {
                .acquire = acquire,
                .format = format,
                .samples = samples,
                .extent = *extent,
            },
        }
    );
}

GirValueId
gir_ssa_export_to(
    GirModule *module, GirValueId resource, GirAccess access, GirDomainFlag dst_domain
) {
    const GirValueId lowered = gir_module_lower_access(module, access);

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_EXPORT,
            .export = {.resource = resource, .access = lowered, .dst_domain = dst_domain},
        }
    );
}

GirValueId
gir_ssa_present(GirModule *module, GirValueId attachment) {
    return gir_ssa_export_to(module, attachment, GIR_ACCESS_PRESENT, GIR_DOMAIN_PRESENT);
}

GirValueId
gir_ssa_keep(GirModule *module, GirValueId value) {
    gir_array_push(module->arena, &module->kept, value);

    return value;
}

GirValueId
gir_ssa_clear(GirModule *module, GirValueId attachment, const GirClearValue *color) {
    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_CLEAR, //
            .clear = {.attachment = attachment, .color = *color}
        }
    );
}

GirValueId
gir_ssa_blit(GirModule *module, GirValueId src, GirValueId dst, GirFilter filter) {
    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_BLIT, //
            .blit = {.src = src, .dst = dst, .filter = filter}
        }
    );
}

GirValueId
gir_ssa_copy_buffer_to_image(GirModule *module, GirValueId buffer, GirValueId image) {
    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_COPY_BUFFER_TO_IMAGE, //
            .copy_buffer_to_image = {.buffer = buffer, .image = image}
        }
    );
}

GirValueId
gir_ssa_copy_buffer_to_image_region(
    GirModule *module, GirValueId buffer, GirValueId image, const GirBufferImageCopy *region
) {
    // an instruction skipped here must not leave an earlier one for gir_with_domain
    module->has_command = false;
    if (gir_buffer_image_copy_is_empty(region)) {
        return image;
    }

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_COPY_BUFFER_TO_IMAGE,
            .copy_buffer_to_image = {
                .buffer = buffer,
                .image = image,
                .has_region = true,
                .region = *region,
            },
        }
    );
}

GirValueId
gir_ssa_copy_image_to_buffer(GirModule *module, GirValueId image, GirValueId buffer) {
    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_COPY_IMAGE_TO_BUFFER, //
            .copy_image_to_buffer = {.image = image, .buffer = buffer}
        }
    );
}

GirValueId
gir_ssa_copy_image_to_buffer_region(
    GirModule *module, GirValueId image, GirValueId buffer, const GirBufferImageCopy *region
) {
    module->has_command = false;
    if (gir_buffer_image_copy_is_empty(region)) {
        return buffer;
    }

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_COPY_IMAGE_TO_BUFFER,
            .copy_image_to_buffer = {
                .image = image,
                .buffer = buffer,
                .has_region = true,
                .region = *region,
            },
        }
    );
}

GirValueId
gir_ssa_copy_buffer(GirModule *module, GirValueId src, GirValueId dst, const GirBufferCopy *region) {
    module->has_command = false;
    if (!gir_module_is_buffer(module, src) || !gir_module_is_buffer(module, dst)) {
        return dst;
    }

    const GirBufferCopy whole = {.size = GIR_WHOLE_SIZE};

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_COPY_BUFFER,
            .copy_buffer = {.src = src, .dst = dst, .region = region ? *region : whole},
        }
    );
}

GirValueId
gir_ssa_fill_buffer(GirModule *module, GirValueId buffer, u32 data, u64 offset, u64 size) {
    module->has_command = false;
    if (!gir_module_is_buffer(module, buffer)) {
        return buffer;
    }

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_FILL_BUFFER,
            .fill_buffer = {.buffer = buffer, .offset = offset, .size = size, .data = data},
        }
    );
}

GirValueId
gir_ssa_update_buffer(
    GirModule *module, GirValueId buffer, usize data_len, const void *data, u64 offset
) {
    module->has_command = false;
    gir_module_expect_no_open_pass(module, "a buffer update is recorded");
    if (!data || data_len == 0) {
        return buffer;
    }

    if (!gir_module_is_buffer(module, buffer) || offset % 4 != 0 || data_len % 4 != 0 ||
        data_len > GIR_KB(64)) {
        return buffer;
    }

    u8 *copied = gir_array_clone(module->arena, data, (u32)data_len, sizeof(*copied));

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_UPDATE_BUFFER,
            .update_buffer = {
                .buffer = buffer,
                .data_len = (u32)data_len,
                .data = copied,
                .offset = offset,
            },
        }
    );
}

GirValueId
gir_ssa_copy_image(GirModule *module, GirValueId src, GirValueId dst) {
    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_COPY_IMAGE, //
            .copy_image = {.src = src, .dst = dst}
        }
    );
}

GirValueId
gir_ssa_copy_image_region(
    GirModule *module, GirValueId src, GirValueId dst, const GirImageCopy *region
) {
    module->has_command = false;
    gir_module_expect_no_open_pass(module, "an image copy is recorded");
    if (gir_image_copy_is_empty(region)) {
        return dst;
    }

    if (!gir_module_is_image(module, src) || !gir_module_is_image(module, dst)) {
        return dst;
    }

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_COPY_IMAGE,
            .copy_image = {.src = src, .dst = dst, .has_region = true, .region = *region},
        }
    );
}

GirValueId
gir_ssa_resolve(GirModule *module, GirValueId src, GirValueId dst) {
    gir_module_expect_no_open_pass(module, "an image resolve is recorded");
    if (!gir_module_is_image(module, src) || !gir_module_is_image(module, dst)) {
        return dst;
    }

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_RESOLVE_IMAGE, //
            .resolve_image = {.src = src, .dst = dst}
        }
    );
}

GirValueId
gir_ssa_resolve_region(
    GirModule *module, GirValueId src, GirValueId dst, const GirImageCopy *region
) {
    gir_module_expect_no_open_pass(module, "an image resolve is recorded");
    if (gir_image_copy_is_empty(region)) {
        return dst;
    }

    if (!gir_module_is_image(module, src) || !gir_module_is_image(module, dst)) {
        return dst;
    }

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_RESOLVE_IMAGE,
            .resolve_image = {.src = src, .dst = dst, .has_region = true, .region = *region},
        }
    );
}

GirValueId
gir_ssa_transient_query_pool(GirModule *module, GirQueryType type, u32 count) {
    GIR_ASSERT(count != 0);

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_CONSTRUCT_QUERY_POOL,
            .construct_query_pool = {.pool = {.type = type, .count = count}},
        }
    );
}

GirValueId
gir_ssa_import_query_pool(GirModule *module, const GirQueryPool *pool) {
    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_CONSTRUCT_QUERY_POOL,
            .construct_query_pool = {.is_imported = true, .pool = *pool},
        }
    );
}

void
gir_ssa_build_acceleration_structures(
    GirModule *module, const void *builds, u32 builds_len,
    const GirAccelerationStructureAddress *addresses, u32 addresses_len,
    const GirResourceAccess *resources, u32 resources_len, GirValueId *results
) {
    gir_module_expect_no_open_pass(module, "an acceleration structure build is recorded");

    GIR_BOOL is_valid = resources_len != 0;
    GirResourceAccess *uses = GIR_NULLPTR;
    if (is_valid) {
        uses = push_array(module->arena, GirResourceAccess, resources_len + addresses_len);
        memcpy(uses, resources, sizeof(GirResourceAccess) * resources_len);
        for (u32 i = 0; i < addresses_len; i++) {
            const GIR_BOOL is_scratch =
                addresses[i].kind == GIR_ACCELERATION_STRUCTURE_ADDRESS_SCRATCH;
            uses[resources_len + i] = (GirResourceAccess){
                .resource = addresses[i].buffer,
                .access = is_scratch ? GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_RW
                                     : GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_READ,
            };
        }

        for (u32 i = 0; i < resources_len + addresses_len; i++) {
            is_valid &= gir_module_is_buffer(module, uses[i].resource);
        }
    }

    if (!is_valid) {
        for (u32 i = 0; i < resources_len; i++) {
            results[i] = resources[i].resource;
        }

        return;
    }

    u32 lowered_len;
    const GirAttachment *lowered =
        gir_module_lower_attachments(module, uses, resources_len + addresses_len, &lowered_len);
    const GirValueId completion = gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_BUILD_ACCELERATION_STRUCTURES,
            .build_acceleration_structures = {
                .builds = builds,
                .builds_len = builds_len,
                .addresses_len = addresses_len,
                .addresses =
                    gir_array_clone(module->arena, addresses, addresses_len, sizeof(*addresses)),
                .resources_len = lowered_len,
                .resources = lowered,
            },
        }
    );

    for (u32 i = 0; i < resources_len; i++) {
        results[i] = gir_module_emit(
            module,
            (GirIR){
                .kind = GIR_IR_PASS_RESULT,
                .pass_result = {.completion = completion, .resource = resources[i].resource},
            }
        );
    }
}

GirValueId
gir_ssa_write_acceleration_structure_properties(
    GirModule *module, GirValueId source, const GirExternalAccelerationStructure *structure,
    GirValueId queries, u32 first_query
) {
    gir_module_expect_no_open_pass(module, "an acceleration structure query is recorded");

    const GIR_BOOL is_pool = queries < module->instructions.len &&
                             gir_module_get(module, queries)->kind == GIR_IR_CONSTRUCT_QUERY_POOL;
    if (!gir_module_is_buffer(module, source) || structure->handle == 0 || !is_pool) {
        return source;
    }

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_WRITE_ACCELERATION_STRUCTURE_PROPERTIES,
            .write_acceleration_structure_properties = {
                .source = source,
                .structure = *structure,
                .queries = queries,
                .first_query = first_query,
            },
        }
    );
}

GirValueId
gir_ssa_copy_acceleration_structure(
    GirModule *module, GirValueId src, GirValueId dst,
    const GirExternalAccelerationStructure *source,
    const GirExternalAccelerationStructure *destination, GirAccelerationStructureCopyMode mode
) {
    gir_module_expect_no_open_pass(module, "an acceleration structure copy is recorded");

    const GIR_BOOL is_mode_known = mode == GIR_ACCELERATION_STRUCTURE_COPY_MODE_CLONE ||
                                   mode == GIR_ACCELERATION_STRUCTURE_COPY_MODE_COMPACT;
    if (!gir_module_is_buffer(module, src) || !gir_module_is_buffer(module, dst) ||
        source->handle == 0 || destination->handle == 0 || !is_mode_known) {
        return dst;
    }

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_COPY_ACCELERATION_STRUCTURE,
            .copy_acceleration_structure = {
                .src = src,
                .dst = dst,
                .source = *source,
                .destination = *destination,
                .mode = mode,
            },
        }
    );
}
