#include "ir/gir_module.h"

#include "base/gir_arena.h"
#include "base/gir_hash.h"

#include <stdio.h>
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
        for (u32 i = 0; i < 4; i++) {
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
        for (u32 i = 0; i < 4; i++) {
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

static GirImage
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
    Arena *arena = ARENA_ALLOC();
    GirModule *module = push_array(arena, GirModule, 1);
    module->arena = arena;
    module->label_count = 1;
    gir_array_push(arena, &module->blocks, (GirLabelId)0);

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
    gir_array_push(module->arena, &module->instruction_block, module->current_block);

    return id;
}

GirValueId
gir_module_emit_phi(GirModule *module, u32 incoming_len, const GirPhiIncoming *incoming) {
    GirPhiIncoming *copied =
        gir_array_clone(module->arena, incoming, incoming_len, sizeof *incoming);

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
    if (!resource || resource->kind != GIR_IR_CONSTRUCT_IMAGE ||
        resource->construct_image.extent == GIR_INVALID_VALUE) {
        return false;
    }

    const GirIR *constant = gir_module_get(module, resource->construct_image.extent);
    if (constant->kind != GIR_IR_CONST || constant->constant.kind != GIR_CONST_EXTENT_3D) {
        return false;
    }

    // a view onto a lower mip sees the extent of that mip
    const u32 level = gir_module_resource_range(module, id).base_level;
    const GirExtent3D full = constant->constant.extent3d;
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

    const GirConstructBuffer *construct = &resource->construct_buffer;
    if (construct->is_imported) {
        *size = construct->buffer.size;

        return true;
    }

    if (construct->size == GIR_INVALID_VALUE) {
        return false;
    }

    const GirIR *constant = gir_module_get(module, construct->size);
    if (constant->kind != GIR_IR_CONST || constant->constant.kind != GIR_CONST_U64) {
        return false;
    }

    *size = constant->constant.u64;

    return true;
}

GIR_BOOL
gir_module_extent_2d(const GirModule *module, GirValueId id, GirExtent2D *extent) {
    if (id == GIR_INVALID_VALUE) {
        return false;
    }

    const GirIR *constant = gir_module_get(module, id);
    if (constant->kind != GIR_IR_CONST || constant->constant.kind != GIR_CONST_EXTENT_2D) {
        return false;
    }

    *extent = constant->constant.extent2d;

    return true;
}

GirValueId
gir_module_lower_count(GirModule *module, GirCount count) {
    return count.value != GIR_INVALID_VALUE ? count.value
                                            : gir_module_lower_u32(module, count.literal);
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
    GirValueId *copied = gir_array_clone(module->arena, elements, elements_len, sizeof *elements);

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
gir_module_declare_var(
    GirModule *module, GirVariableKind kind, const char *name, const GirVariableValue *initial
) {
    const u32 slot = module->variables.len;
    const GirValueId lowered_name = gir_module_lower_name(module, name);
    const GirValueId id = gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_VARIABLE, //
            .variable = {.slot = slot, .kind = kind, .name = lowered_name}
        }
    );

    const GirStringId declared_name = gir_module_intern_string(module, name ? name : "");
    gir_array_push(
        module->arena,
        &module->variables,
        ((GirVariableDecl){
            .kind = kind,
            .name = gir_module_get_string(module, declared_name),
            .value = initial ? *initial : (GirVariableValue){0},
            .id = id,
            .resource = GIR_INVALID_VALUE,
        })
    );

    return id;
}

GirValueId
gir_declare_bool_var(GirModule *module, const char *name, GIR_BOOL initial) {
    const GirVariableValue value = {.flag = initial};
    return gir_module_declare_var(
        module,
        (GirVariableKind){.tag = GIR_VARIABLE_TAG_BOOL},
        name,
        &value
    );
}

GirValueId
gir_declare_i32_var(GirModule *module, const char *name, i32 initial) {
    const GirVariableValue value = {.i32 = initial};
    return gir_module_declare_var(
        module,
        (GirVariableKind){.tag = GIR_VARIABLE_TAG_I32},
        name,
        &value
    );
}

GirValueId
gir_declare_u32_var(GirModule *module, const char *name, u32 initial) {
    const GirVariableValue value = {.u32 = initial};
    return gir_module_declare_var(
        module,
        (GirVariableKind){.tag = GIR_VARIABLE_TAG_U32},
        name,
        &value
    );
}

GirValueId
gir_declare_extent_2d_var(GirModule *module, const char *name, const GirExtent2D *initial) {
    const GirVariableValue value = {.extent2d = *initial};
    return gir_module_declare_var(
        module,
        (GirVariableKind){.tag = GIR_VARIABLE_TAG_EXTENT_2D},
        name,
        &value
    );
}

GirValueId
gir_declare_extent_3d_var(GirModule *module, const char *name, const GirExtent3D *initial) {
    const GirVariableValue value = {.extent3d = *initial};
    return gir_module_declare_var(
        module,
        (GirVariableKind){.tag = GIR_VARIABLE_TAG_EXTENT_3D},
        name,
        &value
    );
}

GirValueId
gir_declare_clear_var(GirModule *module, const char *name, const GirClearValue *initial) {
    const GirVariableValue value = {.clear = *initial};
    return gir_module_declare_var(
        module,
        (GirVariableKind){.tag = GIR_VARIABLE_TAG_CLEAR_VALUE},
        name,
        &value
    );
}

GirValueId
gir_declare_bytes_var(GirModule *module, const char *name, u32 size) {
    return gir_module_declare_var(
        module,
        (GirVariableKind){.tag = GIR_VARIABLE_TAG_BYTES, .size = size},
        name,
        GIR_NULLPTR
    );
}

GirValueId
gir_declare_callback_var(GirModule *module, const char *name) {
    return gir_declare_callback_var_with(module, name, GIR_NULLPTR, GIR_NULLPTR);
}

GirValueId
gir_declare_callback_var_with(GirModule *module, const char *name, GirCallbackFn fn, void *user) {
    GirVariableValue value = {0};
    value.callback.fn = fn;
    value.callback.user = user;

    return gir_module_declare_var(
        module,
        (GirVariableKind){.tag = GIR_VARIABLE_TAG_CALLBACK},
        name,
        &value
    );
}

GirValueId
gir_declare_swapchain_var(GirModule *module, const char *name) {
    return gir_module_declare_var(
        module,
        (GirVariableKind){.tag = GIR_VARIABLE_TAG_SWAPCHAIN},
        name,
        GIR_NULLPTR
    );
}

GirValueId
gir_declare_acceleration_structure_builds_var(GirModule *module, const char *name) {
    return gir_module_declare_var(
        module,
        (GirVariableKind){.tag = GIR_VARIABLE_TAG_ACCELERATION_STRUCTURE_BUILDS},
        name,
        GIR_NULLPTR
    );
}

GirValueId
gir_declare_query_pool_var(GirModule *module, const char *name) {
    return gir_module_declare_var(
        module,
        (GirVariableKind){.tag = GIR_VARIABLE_TAG_QUERY_POOL},
        name,
        GIR_NULLPTR
    );
}

static void
gir_module_push_resource_var(
    GirModule *module, GirVariableTag tag, const char *name, GirValueId resource
) {
    const GirStringId declared_name = gir_module_intern_string(module, name ? name : "");
    gir_array_push(
        module->arena,
        &module->variables,
        ((GirVariableDecl){
            .kind = {.tag = tag},
            .name = gir_module_get_string(module, declared_name),
            .id = resource,
            .resource = resource,
        })
    );
}

GirValueId
gir_declare_buffer_var(GirModule *module, const char *name, GirAccess access) {
    gir_module_lower_buffer_type(module);
    const GirValueId initial_access = gir_module_lower_access(module, access);
    const GirValueId lowered_name = gir_module_lower_name(module, name);
    const GirValueId resource = gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_CONSTRUCT_BUFFER,
            .construct_buffer = {
                .size = GIR_INVALID_VALUE,
                .location = GIR_MEMORY_LOCATION_UNKNOWN,
                .initial_access = initial_access,
                .name = lowered_name,
            },
        }
    );

    gir_module_push_resource_var(module, GIR_VARIABLE_TAG_BUFFER, name, resource);

    return resource;
}

GirValueId
gir_declare_image_var(
    GirModule *module, const char *name, GirFormat format, GirAccess access, GirSamples samples
) {
    if (samples == 0) {
        samples = GIR_SAMPLES_1;
    }

    const GirValueId base_level = gir_module_lower_u32(module, 0);
    const GirValueId level_count = gir_module_lower_u32(module, GIR_REMAINING);
    const GirValueId base_layer = gir_module_lower_u32(module, 0);
    const GirValueId layer_count = gir_module_lower_u32(module, GIR_REMAINING);
    gir_module_lower_type(
        module,
        (GirType){.kind = GIR_TYPE_KIND_IMAGE, .format = format, .samples = samples}
    );
    const GirValueId lowered_name = gir_module_lower_name(module, name);
    const GirValueId initial_access = gir_module_lower_access(module, access);
    const GirValueId resource = gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_CONSTRUCT_IMAGE,
            .construct_image = {
                .view_type = GIR_IMAGE_VIEW_TYPE_2D,
                .image_type = GIR_IMAGE_TYPE_2D,
                .extent = GIR_INVALID_VALUE,
                .format = format,
                .samples = samples,
                .base_level = base_level,
                .level_count = level_count,
                .base_layer = base_layer,
                .layer_count = layer_count,
                .initial_access = initial_access,
                .name = lowered_name,
            },
        }
    );

    gir_module_push_resource_var(module, GIR_VARIABLE_TAG_IMAGE_ATTACHMENT, name, resource);

    return resource;
}

GirLabelId
gir_module_block_of(const GirModule *module, GirValueId id) {
    return id < module->instruction_block.len ? module->instruction_block.data[id]
                                              : GIR_INVALID_LABEL;
}

GirLabelId
gir_module_declare_label(GirModule *module) {
    return module->label_count++;
}

void
gir_module_place_label(GirModule *module, GirLabelId label) {
    for (u32 i = 0; i < module->blocks.len; i++) {
        if (module->blocks.data[i] == label) {
            fprintf(stderr, "gir: label %u is placed more than once\n", label);
            return;
        }
    }

    gir_array_push(module->arena, &module->blocks, label);
    module->current_block = label;
    module->is_block_terminated = false;
    gir_module_lower_label(module, label);
}

static GIR_BOOL
gir_module_can_terminate(GirModule *module) {
    if (module->is_block_terminated) {
        fprintf(stderr, "gir: block %u is terminated twice\n", module->current_block);
        return false;
    }

    module->is_block_terminated = true;

    return true;
}

GirSelectionLabels
gir_module_open_selection(GirModule *module, GirValueId condition) {
    gir_module_expect_no_open_pass(module, "a selection is recorded");
    const GirSelectionLabels labels = {
        .merge = gir_module_declare_label(module),
        .true_label = gir_module_declare_label(module),
        .false_label = gir_module_declare_label(module),
    };

    if (gir_module_can_terminate(module)) {
        gir_module_lower_selection_merge(module, labels.merge);
        gir_module_lower_branch_conditional(
            module,
            condition,
            labels.true_label,
            labels.false_label
        );
    }

    gir_module_place_label(module, labels.true_label);

    return labels;
}

void
gir_module_close_arm(GirModule *module, GirLabelId merge) {
    gir_module_expect_no_open_pass(module, "an arm ends");
    if (gir_module_can_terminate(module)) {
        gir_module_lower_branch(module, merge);
    }
}

GirValueId
gir_module_phi(
    GirModule *module, GirValueId taken, GirLabelId taken_block, GirValueId skipped,
    GirLabelId skipped_block
) {
    const GirPhiIncoming incoming[] = {{taken, taken_block}, {skipped, skipped_block}};

    return gir_module_emit_phi(module, 2, incoming);
}

void
gir_if(GirModule *module, GirValueId condition) {
    const GirSelection selection = {.labels = gir_module_open_selection(module, condition)};
    gir_array_push(module->arena, &module->selections, selection);
}

void
gir_else(GirModule *module, const GirValueId *taken, u32 len) {
    GIR_ASSERT(module->selections.len != 0);

    GirSelection *selection = &module->selections.data[module->selections.len - 1];
    GIR_ASSERT(!selection->is_else);

    selection->is_else = true;
    selection->taken_block = module->current_block;
    selection->taken_len = len;
    selection->taken = gir_array_clone(module->arena, taken, len, sizeof *taken);
    gir_module_close_arm(module, selection->labels.merge);
    gir_module_place_label(module, selection->labels.false_label);
}

void
gir_end_if(GirModule *module, const GirValueId *skipped, u32 len, GirValueId *merged) {
    GIR_ASSERT(module->selections.len != 0);

    const GirSelection selection = module->selections.data[module->selections.len - 1];
    GIR_ASSERT(selection.is_else);
    GIR_ASSERT(len == selection.taken_len);

    const GirLabelId skipped_block = module->current_block;
    module->selections.len--;
    gir_module_close_arm(module, selection.labels.merge);
    gir_module_place_label(module, selection.labels.merge);
    for (u32 i = 0; i < len; i++) {
        merged[i] = gir_module_phi(
            module,
            selection.taken[i],
            selection.taken_block,
            skipped[i],
            skipped_block
        );
    }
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
    const GirImageInfo defaults = gir_image_info_with_defaults(info);
    info = &defaults;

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

    GirFormat *view_formats = gir_array_clone(
        module->arena,
        info->view_formats,
        info->view_formats_len,
        sizeof *info->view_formats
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
    const GirImageInfo defaults = gir_image_info_with_defaults(info);
    info = &defaults;

    const GirValueId extent = gir_module_lower_extent_3d(module, info->extent);
    return gir_transient_image_sized(module, info, extent);
}

GirValueId
gir_import_image(GirModule *module, const GirImage *image, GirAccess access) {
    const GirImage defaults = gir_image_with_defaults(image);
    image = &defaults;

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
    const GirBufferInfo defaults = gir_buffer_info_with_defaults(info);
    info = &defaults;

    const GirValueId size = gir_module_lower_u64(module, info->size);
    const GirValueId initial_access = gir_module_lower_access(module, GIR_ACCESS_NONE);
    const GirValueId name = gir_module_lower_name(module, info->name);
    gir_module_lower_buffer_type(module);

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
    gir_module_lower_buffer_type(module);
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
    if (kind != GIR_IR_CONSTRUCT_BUFFER && kind != GIR_IR_CONSTRUCT_IMAGE &&
        kind != GIR_IR_BEGIN_RENDERING && kind != GIR_IR_BEGIN_COMPUTE) {
        return id;
    }

    const GirValueId lowered = gir_module_lower_name(module, name);

    // lowering may have grown the instruction list, so the instruction is looked up again
    GirIR *ir = &module->instructions.data[id];
    switch (kind) {
    case GIR_IR_CONSTRUCT_BUFFER: ir->construct_buffer.name = lowered; break;
    case GIR_IR_CONSTRUCT_IMAGE: ir->construct_image.name = lowered; break;
    case GIR_IR_BEGIN_RENDERING: ir->begin_rendering.name = lowered; break;
    default: ir->begin_compute.name = lowered; break;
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
    const GirValueId variable = gir_declare_swapchain_var(module, "swapchain");
    GirVariableDecl *declared = &module->variables.data[module->variables.len - 1];
    declared->value.swapchain.external = *swapchain;
    declared->value.swapchain.extent = *extent;
    declared->is_bound = true;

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
    gir_module_expect_no_open_pass(module, "a buffer update is recorded");
    if (!data || data_len == 0) {
        return buffer;
    }

    if (!gir_module_is_buffer(module, buffer) || offset % 4 != 0 || data_len % 4 != 0 ||
        data_len > GIR_KB(64)) {
        return buffer;
    }

    u8 *copied = gir_array_clone(module->arena, data, (u32)data_len, sizeof *copied);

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
    gir_module_expect_no_open_pass(module, "a buffer update is recorded");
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
gir_resolve(GirModule *module, GirValueId src, GirValueId dst) {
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
gir_resolve_region(GirModule *module, GirValueId src, GirValueId dst, const GirImageCopy *region) {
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
gir_transient_query_pool(GirModule *module, GirQueryType type, u32 count) {
    GIR_ASSERT(count != 0);

    return gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_CONSTRUCT_QUERY_POOL,
            .construct_query_pool = {.type = type, .count = count},
        }
    );
}

static GIR_BOOL
gir_module_is_variable(const GirModule *module, GirValueId id, GirVariableTag tag) {
    if (id >= module->instructions.len) {
        return false;
    }

    const GirIR *ir = gir_module_get(module, id);

    return ir->kind == GIR_IR_VARIABLE && ir->variable.kind.tag == tag;
}

void
gir_build_acceleration_structures(
    GirModule *module, GirValueId builds, const GirAccelerationStructureAddress *addresses,
    u32 addresses_len, const GirResourceAccess *resources, u32 resources_len, GirValueId *results
) {
    gir_module_expect_no_open_pass(module, "an acceleration structure build is recorded");

    GIR_BOOL is_valid =
        resources_len != 0 &&
        gir_module_is_variable(module, builds, GIR_VARIABLE_TAG_ACCELERATION_STRUCTURE_BUILDS);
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
                .addresses_len = addresses_len,
                .addresses =
                    gir_array_clone(module->arena, addresses, addresses_len, sizeof *addresses),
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
gir_write_acceleration_structure_properties(
    GirModule *module, GirValueId source, const GirExternalAccelerationStructure *structure,
    GirValueId queries, u32 first_query
) {
    gir_module_expect_no_open_pass(module, "an acceleration structure query is recorded");

    const GIR_BOOL is_pool =
        queries < module->instructions.len &&
        (gir_module_get(module, queries)->kind == GIR_IR_CONSTRUCT_QUERY_POOL ||
         gir_module_is_variable(module, queries, GIR_VARIABLE_TAG_QUERY_POOL));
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
gir_copy_acceleration_structure(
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
