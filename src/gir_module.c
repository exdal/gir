#include "gir_module.h"

#include "gir_arena.h"
#include "gir_hash.h"

#include <assert.h>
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
    if (a.kind != b.kind) {
        return false;
    }

    switch (a.kind) {
    case GIR_CONST_I32: return a.i32 == b.i32;
    case GIR_CONST_U32: return a.u32 == b.u32;
    case GIR_CONST_U64: return a.u64 == b.u64;
    case GIR_CONST_EXTENT_2D:
        return a.extent2d.width == b.extent2d.width && a.extent2d.height == b.extent2d.height;
    case GIR_CONST_EXTENT_3D:
        return a.extent3d.width == b.extent3d.width && a.extent3d.height == b.extent3d.height &&
               a.extent3d.depth == b.extent3d.depth;
    case GIR_CONST_STRING: return a.string == b.string;
    case GIR_CONST_ACCESS: return a.access == b.access;
    case GIR_CONST_CLEAR_VALUE: {
        for (u32 i = 0; i < 4; ++i) {
            if (a.clear_value.color_u32[i] != b.clear_value.color_u32[i]) {
                return false;
            }
        }

        return true;
    }
    }

    return false;
}

static u64
gir_constant_hash(GirConstant c) {
    u64 hash = gir_hash_u64(GIR_HASH_SEED, c.kind);
    switch (c.kind) {
    case GIR_CONST_I32: hash = gir_hash_u64(hash, (u32)c.i32); break;
    case GIR_CONST_U32: hash = gir_hash_u64(hash, c.u32); break;
    case GIR_CONST_U64: hash = gir_hash_u64(hash, c.u64); break;
    case GIR_CONST_EXTENT_2D:
        hash = gir_hash_u64(hash, c.extent2d.width);
        hash = gir_hash_u64(hash, c.extent2d.height);
        break;
    case GIR_CONST_EXTENT_3D:
        hash = gir_hash_u64(hash, c.extent3d.width);
        hash = gir_hash_u64(hash, c.extent3d.height);
        hash = gir_hash_u64(hash, c.extent3d.depth);
        break;
    case GIR_CONST_STRING: hash = gir_hash_u64(hash, c.string); break;
    case GIR_CONST_ACCESS: hash = gir_hash_u64(hash, c.access); break;
    case GIR_CONST_CLEAR_VALUE:
        for (u32 i = 0; i < 4; ++i) {
            hash = gir_hash_u64(hash, c.clear_value.color_u32[i]);
        }

        break;
    }

    return hash;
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

GirModule *
gir_module_new(void) {
    Arena *arena = ARENA_ALLOC();
    GirModule *module = push_array(arena, GirModule, 1);
    module->arena = arena;

    return module;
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
    assert(id != GIR_INVALID_VALUE);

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

    return id;
}

GirValueId
gir_module_emit_phi(GirModule *module, u32 incoming_len, const GirPhiIncoming *incoming) {
    GirPhiIncoming *copied = GIR_NULLPTR;
    if (incoming_len != 0) {
        copied = push_array(module->arena, GirPhiIncoming, incoming_len);
        memcpy(copied, incoming, sizeof(GirPhiIncoming) * incoming_len);
    }

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_PHI, //
            .phi = {.incoming_len = incoming_len, .incoming = copied}
        }
    );
}

GirStringId
gir_module_intern_string(GirModule *module, const char *str) {
    u64 key = gir_hash_str(str);
    for (;; key++) {
        const u64 *found = gir_map_get(&module->string_ids, key);
        if (!found) {
            break;
        }

        if (strcmp(module->strings.data[*found], str) == 0) {
            return (GirStringId)*found;
        }
    }

    const usize len = strlen(str) + 1;
    char *copied = push_array(module->arena, char, len);
    memcpy(copied, str, len);

    const GirStringId id = module->strings.len;
    gir_array_push(module->arena, &module->strings, copied);
    gir_map_set(module->arena, &module->string_ids, key, id);

    return id;
}

const char *
gir_module_get_string(const GirModule *module, GirStringId id) {
    return module->strings.data[id];
}

GirValueId
gir_module_lower_type(GirModule *module, GirType type) {
    u64 key = gir_type_hash(type);
    for (;; key++) {
        const u64 *found = gir_map_get(&module->types, key);
        if (!found) {
            break;
        }

        const GirIR *existing = gir_module_get(module, (GirValueId)*found);
        if (gir_type_equal(existing->type, type)) {
            return (GirValueId)*found;
        }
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
gir_module_lower_constant(GirModule *module, GirConstant constant) {
    u64 key = gir_constant_hash(constant);
    for (;; key++) {
        const u64 *found = gir_map_get(&module->constants, key);
        if (!found) {
            break;
        }

        const GirIR *existing = gir_module_get(module, (GirValueId)*found);
        if (gir_constant_equal(existing->constant, constant)) {
            return (GirValueId)*found;
        }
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
gir_module_lower_i32(GirModule *module, i32 value) {
    return gir_module_lower_constant(
        module,
        (GirConstant){
            .kind = GIR_CONST_I32, //
            .i32 = value
        }
    );
}

GirValueId
gir_module_lower_u32(GirModule *module, u32 value) {
    return gir_module_lower_constant(
        module,
        (GirConstant){
            .kind = GIR_CONST_U32, //
            .u32 = value
        }
    );
}

GirValueId
gir_module_lower_u64(GirModule *module, u64 value) {
    return gir_module_lower_constant(
        module,
        (GirConstant){
            .kind = GIR_CONST_U64, //
            .u64 = value
        }
    );
}

GirValueId
gir_module_lower_extent_3d(GirModule *module, GirExtent3D value) {
    return gir_module_lower_constant(
        module,
        (GirConstant){
            .kind = GIR_CONST_EXTENT_3D, //
            .extent3d = value
        }
    );
}

GirValueId
gir_module_lower_str(GirModule *module, const char *str) {
    const GirStringId id = gir_module_intern_string(module, str);
    return gir_module_lower_constant(
        module,
        (GirConstant){
            .kind = GIR_CONST_STRING, //
            .string = id
        }
    );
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

GirValueId
gir_module_lower_clear(GirModule *module, const GirClearValue *value) {
    return gir_module_lower_constant(
        module,
        (GirConstant){
            .kind = GIR_CONST_CLEAR_VALUE, //
            .clear_value = *value
        }
    );
}

GirValueId
gir_module_lower_name(GirModule *module, const char *name) {
    if (!name || name[0] == '\0') {
        return GIR_INVALID_VALUE;
    }

    return gir_module_lower_str(module, name);
}

GirAccess
gir_module_resolve_access(const GirModule *module, GirValueId id) {
    const GirIR *ir = gir_module_get(module, id);
    assert(ir->kind == GIR_IR_CONST && ir->constant.kind == GIR_CONST_ACCESS);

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

GirValueId
gir_module_lower_array(
    GirModule *module, GirValueId ty, u32 elements_len, const GirValueId *elements
) {
    GirValueId *copied = GIR_NULLPTR;
    if (elements_len != 0) {
        copied = push_array(module->arena, GirValueId, elements_len);
        memcpy(copied, elements, sizeof(GirValueId) * elements_len);
    }

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_ARRAY, //
            .array = {.ty = ty, .elements_len = elements_len, .elements = copied}
        }
    );
}

GirValueId
gir_module_lower_index(GirModule *module, GirValueId array, GirValueId index) {
    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_INDEX, //
            .index = {.array = array, .index = index}
        }
    );
}

GirValueId
gir_module_declare_var(GirModule *module, GirVariableKind kind, const char *name) {
    const u32 slot = module->variables.len;
    const GirValueId lowered_name = gir_module_lower_name(module, name);
    const GirValueId id = gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_VARIABLE, //
            .variable = {.slot = slot, .kind = kind, .name = lowered_name}
        }
    );

    gir_array_push(module->arena, &module->variables, ((GirVariableSlot){.kind = kind, .id = id}));

    return id;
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
gir_module_lower_label(GirModule *module, GirLabelId label) {
    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_LABEL, //
            .label = {.label = label}
        }
    );
}

GirValueId
gir_module_lower_selection_merge(GirModule *module, GirLabelId merge) {
    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_SELECTION_MERGE, //
            .selection_merge = {.merge = merge}
        }
    );
}

GirValueId
gir_module_lower_branch(GirModule *module, GirLabelId target) {
    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_BRANCH, //
            .branch = {.target = target}
        }
    );
}

GirValueId
gir_module_lower_branch_conditional(
    GirModule *module, GirValueId condition, GirLabelId true_label, GirLabelId false_label
) {
    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_BRANCH_CONDITIONAL, //
            .branch_conditional = {
                .condition = condition,
                .true_label = true_label,
                .false_label = false_label,
            }
        }
    );
}

GirValueId
gir_transient_image_sized(GirModule *module, const GirImageInfo *info, GirValueId extent) {
    const GirValueId base_level = gir_module_lower_u32(module, 0);
    const GirValueId level_count = gir_module_lower_u32(module, info->mip_levels);
    const GirValueId base_layer = gir_module_lower_u32(module, 0);
    const GirValueId layer_count = gir_module_lower_u32(module, info->array_layers);
    const GirValueId name = gir_module_lower_name(module, info->name);
    const GirValueId initial_access = gir_module_lower_access(module, GIR_ACCESS_NONE);
    gir_module_lower_type(
        module,
        (GirType){.kind = GIR_TYPE_KIND_IMAGE, .format = info->format, .samples = info->samples}
    );

    GirFormat *view_formats = GIR_NULLPTR;
    if (info->view_formats_len != 0) {
        view_formats = push_array(module->arena, GirFormat, info->view_formats_len);
        memcpy(view_formats, info->view_formats, sizeof(GirFormat) * info->view_formats_len);
    }

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_CONSTRUCT_IMAGE,
            .construct_image = {
                .is_imported = false,
                .view_type = gir_default_view_type(info),
                .image_type = info->image_type,
                .flags = info->flags,
                .extent = extent,
                .format = info->format,
                .samples = info->samples,
                .base_level = base_level,
                .level_count = level_count,
                .base_layer = base_layer,
                .layer_count = layer_count,
                .usage = info->usage,
                .view_formats_len = info->view_formats_len,
                .view_formats = view_formats,
                .initial_access = initial_access,
                .name = name,
            },
        }
    );
}

GirValueId
gir_transient_image(GirModule *module, const GirImageInfo *info) {
    const GirValueId extent = gir_module_lower_extent_3d(module, info->extent);
    return gir_transient_image_sized(module, info, extent);
}

GirValueId
gir_import_image(GirModule *module, const GirImage *image, GirAccess access) {
    const GirValueId extent = gir_module_lower_extent_3d(module, image->extent);
    const GirValueId base_level = gir_module_lower_u32(module, image->base_level);
    const GirValueId level_count = gir_module_lower_u32(module, image->level_count);
    const GirValueId base_layer = gir_module_lower_u32(module, image->base_layer);
    const GirValueId layer_count = gir_module_lower_u32(module, image->layer_count);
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
                .extent = extent,
                .format = image->format,
                .samples = image->samples,
                .base_level = base_level,
                .level_count = level_count,
                .base_layer = base_layer,
                .layer_count = layer_count,
                .usage = image->usage,
                .initial_access = initial_access,
                .name = GIR_INVALID_VALUE,
            },
        }
    );
}

GirValueId
gir_transient_buffer(GirModule *module, const GirBufferInfo *info) {
    const GirValueId size = gir_module_lower_u64(module, info->size);
    const GirValueId initial_access = gir_module_lower_access(module, GIR_ACCESS_NONE);
    const GirValueId name = gir_module_lower_name(module, info->name);
    gir_module_lower_type(
        module,
        (
            GirType
        ){.kind = GIR_TYPE_KIND_BUFFER, .format = GIR_FORMAT_UNDEFINED, .samples = GIR_SAMPLES_1}
    );

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_CONSTRUCT_BUFFER,
            .construct_buffer = {
                .is_imported = false,
                .size = size,
                .usage = info->usage,
                .location = info->location,
                .initial_access = initial_access,
                .name = name,
            },
        }
    );
}

GirValueId
gir_import_buffer(GirModule *module, const GirBuffer *buffer, GirAccess access) {
    gir_module_lower_type(
        module,
        (
            GirType
        ){.kind = GIR_TYPE_KIND_BUFFER, .format = GIR_FORMAT_UNDEFINED, .samples = GIR_SAMPLES_1}
    );
    const GirValueId size = gir_module_lower_u64(module, buffer->size);
    const GirValueId initial_access = gir_module_lower_access(module, access);

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_CONSTRUCT_BUFFER,
            .construct_buffer = {
                .is_imported = true,
                .buffer = *buffer,
                .size = size,
                .location = GIR_MEMORY_LOCATION_UNKNOWN,
                .initial_access = initial_access,
                .name = GIR_INVALID_VALUE,
            },
        }
    );
}

GirValueId
gir_set_name(GirModule *module, GirValueId id, const char *name) {
    const GirIRKind kind = gir_module_get(module, id)->kind;
    if (kind != GIR_IR_CONSTRUCT_BUFFER && kind != GIR_IR_CONSTRUCT_IMAGE) {
        return id;
    }

    const GirValueId lowered = gir_module_lower_name(module, name);

    // lowering may have grown the instruction list, so the instruction is looked up again
    GirIR *ir = &module->instructions.data[id];
    if (kind == GIR_IR_CONSTRUCT_BUFFER) {
        ir->construct_buffer.name = lowered;
    } else {
        ir->construct_image.name = lowered;
    }

    return id;
}

GirValueId
gir_view(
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
gir_mip(GirModule *module, GirValueId image, u32 level) {
    const GirSubresource range = gir_subresource_mip(level);
    return gir_view(module, image, &range, GIR_FORMAT_UNDEFINED, GIR_IMAGE_VIEW_TYPE_AUTO);
}

GirValueId
gir_subrange(
    GirModule *module, GirValueId image, u32 base_mip, u32 mip_count, u32 base_layer,
    u32 layer_count
) {
    const GirSubresource range = {
        .base_level = base_mip,
        .level_count = mip_count,
        .base_layer = base_layer,
        .layer_count = layer_count,
    };

    return gir_view(module, image, &range, GIR_FORMAT_UNDEFINED, GIR_IMAGE_VIEW_TYPE_AUTO);
}

GirValueId
gir_whole(GirModule *module, GirValueId image) {
    const GirSubresource range = gir_subresource_whole();
    return gir_view(module, image, &range, GIR_FORMAT_UNDEFINED, GIR_IMAGE_VIEW_TYPE_AUTO);
}

GirValueId
gir_generate_mips(GirModule *module, GirValueId image, u32 base_level, u32 level_count) {
    GirValueId current = image;
    for (u32 level = base_level + 1; level < base_level + level_count; level++) {
        const GirValueId src = gir_mip(module, current, level - 1);
        const GirValueId dst = gir_mip(module, current, level);
        current = gir_blit(module, src, dst, GIR_FILTER_LINEAR);
    }

    return gir_whole(module, current);
}

GirValueId
gir_acquire_next_image(
    GirModule *module, const GirExternalSwapchain *swapchain, GirFormat format, GirSamples samples,
    const GirExtent2D *extent
) {
    const GirValueId variable = gir_module_declare_var(
        module,
        (GirVariableKind){.tag = GIR_VARIABLE_TAG_SWAPCHAIN},
        "swapchain"
    );
    GirVariableSlot *slot = &module->variables.data[module->variables.len - 1];
    slot->swapchain = *swapchain;
    slot->extent = *extent;

    return gir_acquire_next_image_from(module, variable, format, samples);
}

GirValueId
gir_acquire_next_image_from(
    GirModule *module, GirValueId swapchain, GirFormat format, GirSamples samples
) {
    gir_module_lower_type(
        module,
        (GirType){.kind = GIR_TYPE_KIND_IMAGE, .format = format, .samples = samples}
    );
    const GirValueId acquire = gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_ACQUIRE_NEXT_IMAGE, //
            .acquire_next_image = {.swapchain = swapchain}
        }
    );

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_SWAPCHAIN_IMAGE,
            .swapchain_image = {
                .swapchain = swapchain,
                .acquire = acquire,
                .format = format,
                .samples = samples,
            },
        }
    );
}

GirValueId
gir_export_to(GirModule *module, GirValueId resource, GirAccess access, GirDomainFlag dst_domain) {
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
gir_present(GirModule *module, GirValueId attachment) {
    return gir_export_to(module, attachment, GIR_ACCESS_PRESENT, GIR_DOMAIN_PRESENT);
}

GirValueId
gir_keep(GirModule *module, GirValueId value) {
    gir_array_push(module->arena, &module->kept, value);

    return value;
}

GirValueId
gir_clear(GirModule *module, GirValueId attachment, const GirClearValue *color) {
    const GirValueId lowered = gir_module_lower_clear(module, color);
    return gir_clear_from(module, attachment, lowered);
}

GirValueId
gir_clear_from(GirModule *module, GirValueId attachment, GirValueId color) {
    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_CLEAR, //
            .clear = {.attachment = attachment, .color = color}
        }
    );
}

GirValueId
gir_blit(GirModule *module, GirValueId src, GirValueId dst, GirFilter filter) {
    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_BLIT, //
            .blit = {.src = src, .dst = dst, .filter = filter}
        }
    );
}

GirValueId
gir_copy_buffer_to_image(GirModule *module, GirValueId buffer, GirValueId image) {
    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_COPY_BUFFER_TO_IMAGE, //
            .copy_buffer_to_image = {.buffer = buffer, .image = image}
        }
    );
}

GirValueId
gir_copy_buffer_to_image_region(
    GirModule *module, GirValueId buffer, GirValueId image, const GirBufferImageCopy *region
) {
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
gir_copy_image_to_buffer(GirModule *module, GirValueId image, GirValueId buffer) {
    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_COPY_IMAGE_TO_BUFFER, //
            .copy_image_to_buffer = {.image = image, .buffer = buffer}
        }
    );
}

GirValueId
gir_copy_image_to_buffer_region(
    GirModule *module, GirValueId image, GirValueId buffer, const GirBufferImageCopy *region
) {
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
gir_copy_buffer(GirModule *module, GirValueId src, GirValueId dst, const GirBufferCopy *region) {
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
gir_fill_buffer(GirModule *module, GirValueId buffer, u32 data, u64 offset, u64 size) {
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
gir_update_buffer(
    GirModule *module, GirValueId buffer, usize data_len, const void *data, u64 offset
) {
    if (!data || data_len == 0) {
        return buffer;
    }

    if (!gir_module_is_buffer(module, buffer) || offset % 4 != 0 || data_len % 4 != 0 ||
        data_len > GIR_KB(64)) {
        return buffer;
    }

    u8 *copied = push_array_no_zero(module->arena, u8, data_len);
    memcpy(copied, data, data_len);

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_UPDATE_BUFFER,
            .update_buffer = {
                .buffer = buffer,
                .source = GIR_INVALID_VALUE,
                .data_len = (u32)data_len,
                .data = copied,
                .offset = offset,
            },
        }
    );
}

GirValueId
gir_update_buffer_from(GirModule *module, GirValueId buffer, GirValueId source, u64 offset) {
    const GirIR *variable =
        source < module->instructions.len ? gir_module_get(module, source) : GIR_NULLPTR;
    if (!gir_module_is_buffer(module, buffer) || offset % 4 != 0 || !variable ||
        variable->kind != GIR_IR_VARIABLE ||
        variable->variable.kind.tag != GIR_VARIABLE_TAG_BYTES ||
        variable->variable.kind.size == 0 || variable->variable.kind.size % 4 != 0 ||
        variable->variable.kind.size > GIR_KB(64)) {
        return buffer;
    }

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_UPDATE_BUFFER,
            .update_buffer = {.buffer = buffer, .source = source, .offset = offset},
        }
    );
}

GirValueId
gir_copy_image(GirModule *module, GirValueId src, GirValueId dst) {
    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_COPY_IMAGE, //
            .copy_image = {.src = src, .dst = dst}
        }
    );
}

GirValueId
gir_copy_image_region(
    GirModule *module, GirValueId src, GirValueId dst, const GirImageCopy *region
) {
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
gir_resolve(GirModule *module, GirValueId src, GirValueId dst) {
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
gir_resolve_region(GirModule *module, GirValueId src, GirValueId dst, const GirImageCopy *region) {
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
