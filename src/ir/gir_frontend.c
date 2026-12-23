// public layer that lowers handles to SSA values
// only writes move a root's tip

#include "base/gir_hash.h"
#include "ir/gir_access.h"
#include "ir/gir_module.h"
#include "ir/gir_ssa.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum GirImportKind {
    GIR_IMPORT_BUFFER = 1,
    GIR_IMPORT_IMAGE,
    GIR_IMPORT_QUERY_POOL,
};
typedef enum GirImportKind GirImportKind;

// a pass without its end is reached by nothing, so compiling leaves it out
static void
gir_frontend_drop_pass(GirModule *module) {
    module->is_pass_dropped = true;
    module->pass.is_open = false;
}

// an error inside a pass drops the pass, outside one only the call
void
gir_frontend_error(GirModule *module, const char *format, ...) {
    va_list args;
    va_start(args, format);
    fputs("gir: ", stderr);
    vfprintf(stderr, format, args);
    fputs(module->is_in_pass ? ", the pass is dropped\n" : ", the call is dropped\n", stderr);
    va_end(args);

    module->errors++;
    // a later gir_with_domain must not move a command recorded before the dropped call
    module->has_command = false;
    if (module->is_in_pass) {
        gir_frontend_drop_pass(module);
    }
}

static u32
gir_frontend_add(GirModule *module, GirValueId id, u32 root, u32 flags) {
    GirU32Array *handle_of = &module->handle_of;
    if (id >= handle_of->len) {
        gir_array_reserve(module->arena, handle_of, id + 1);
        memset(
            &handle_of->data[handle_of->len],
            0xFF,
            (usize)(id + 1 - handle_of->len) * sizeof(*handle_of->data)
        );
        handle_of->len = id + 1;
    }

    const u32 index = module->handles.len;
    handle_of->data[id] = index;
    const GirHandle handle = {
        .id = id,
        .root = root == GIR_INVALID_VALUE ? index : root,
        .tip = id,
        .tip_handle = id,
        .lowered_tip = GIR_INVALID_VALUE,
        .lowered = GIR_INVALID_VALUE,
        .flags = flags,
    };
    gir_array_push(module->arena, &module->handles, handle);

    return index;
}

static GirHandle *
gir_frontend_root_of(GirModule *module, const GirHandle *handle) {
    return &module->handles.data[handle->root];
}

static GirHandle *
gir_frontend_handle(GirModule *module, GirValueId id) {
    const u32 index = id < module->handle_of.len ? module->handle_of.data[id] : GIR_INVALID_VALUE;
    if (index == GIR_INVALID_VALUE) {
        gir_frontend_error(module, "%%%u is not a handle the module made", id);

        return GIR_NULLPTR;
    }

    return &module->handles.data[index];
}

// reports a resource used after export too
static GirHandle *
gir_frontend_find(GirModule *module, GirValueId id) {
    GirHandle *handle = gir_frontend_handle(module, id);
    if (handle && (gir_frontend_root_of(module, handle)->flags & GIR_HANDLE_EXPORTED) != 0) {
        gir_frontend_error(module, "%%%u is used after it is exported", id);

        return GIR_NULLPTR;
    }

    return handle;
}

// a dropped pass ignores the work recorded up to its end
static GirHandle *
gir_frontend_use(GirModule *module, GirValueId id) {
    return module->is_pass_dropped ? GIR_NULLPTR : gir_frontend_find(module, id);
}

// memoized per tip, so an attachment and its bound descriptor are one value
static GirValueId
gir_frontend_lower_handle(GirModule *module, GirHandle *handle) {
    const GirHandle *root = gir_frontend_root_of(module, handle);
    const GirValueId tip = root->tip;
    if (root->tip_handle == handle->id) {
        return tip;
    }

    if (handle->lowered_tip == tip) {
        return handle->lowered;
    }

    GirValueId lowered;
    if (handle == root) {
        lowered = gir_ssa_whole(module, tip);
    } else {
        const GirView view = gir_module_get(module, handle->id)->view;
        lowered = gir_ssa_view(module, tip, &view.range, view.format, view.view_type);
    }

    handle->lowered_tip = tip;
    handle->lowered = lowered;

    return lowered;
}

static GirValueId
gir_frontend_lower(GirModule *module, GirValueId id) {
    GirHandle *handle = gir_frontend_use(module, id);

    return handle ? gir_frontend_lower_handle(module, handle) : GIR_INVALID_VALUE;
}

static GIR_BOOL
gir_frontend_lower_pair(
    GirModule *module, GirValueId src, GirValueId dst, GirValueId *lowered_src,
    GirValueId *lowered_dst
) {
    *lowered_src = gir_frontend_lower(module, src);
    *lowered_dst = GIR_INVALID_VALUE;
    if (*lowered_src != GIR_INVALID_VALUE) {
        *lowered_dst = gir_frontend_lower(module, dst);
    }

    return *lowered_dst != GIR_INVALID_VALUE;
}

// an op that recorded nothing hands back what it was given, which writes nothing
static void
gir_frontend_write(GirModule *module, GirValueId id, GirValueId given, GirValueId value) {
    if (value == given || value == GIR_INVALID_VALUE) {
        return;
    }

    const GirHandle *handle = &module->handles.data[module->handle_of.data[id]];
    GirHandle *root = gir_frontend_root_of(module, handle);
    root->tip = value;
    root->tip_handle = id;
    root->flags |= GIR_HANDLE_WRITTEN;
}

// a command inside a pass would run inside it, which rendering forbids
static GIR_BOOL
gir_frontend_is_between_passes(GirModule *module, const char *what) {
    if (module->is_pass_dropped) {
        return false;
    }

    if (module->is_in_pass) {
        gir_frontend_error(
            module,
            "%s is recorded inside the pass opened at %%%u",
            what,
            module->pass.begin
        );

        return false;
    }

    return true;
}

static GirValueId
gir_frontend_add_root(GirModule *module, GirValueId id, u32 flags) {
    gir_frontend_add(module, id, GIR_INVALID_VALUE, flags);

    return id;
}

GirValueId
gir_transient_buffer(GirModule *module, const GirBufferInfo *info) {
    const GIR_BOOL is_gpu_only = !info || info->location == GIR_MEMORY_LOCATION_UNKNOWN ||
                                 info->location == GIR_MEMORY_LOCATION_GPU_ONLY;
    if (module && !is_gpu_only) {
        gir_frontend_error(module, "a transient buffer is GPU only, host memory is an allocator's");

        return GIR_INVALID_VALUE;
    }

    return gir_frontend_add_root(module, gir_ssa_transient_buffer(module, info), 0);
}

GirValueId
gir_transient_image(GirModule *module, const GirImageInfo *info) {
    return gir_frontend_add_root(module, gir_ssa_transient_image(module, info), 0);
}

GirValueId
gir_transient_query_pool(GirModule *module, GirQueryType type, u32 count) {
    return gir_frontend_add_root(module, gir_ssa_transient_query_pool(module, type, count), 0);
}

static u64
gir_import_key(GirImportKind kind, u32 fields_len, const u64 *fields) {
    u64 hash = gir_hash_u64(GIR_HASH_SEED, kind);
    for (u32 i = 0; i < fields_len; i++) {
        hash = gir_hash_u64(hash, fields[i]);
    }

    return hash;
}

static GIR_BOOL
gir_import_is_buffer(const GirIR *ir, const GirBuffer *buffer) {
    const GirConstructBuffer *construct = &ir->construct_buffer;

    return ir->kind == GIR_IR_CONSTRUCT_BUFFER && construct->is_imported &&
           construct->buffer.external.handle == buffer->external.handle &&
           construct->buffer.offset == buffer->offset && construct->buffer.size == buffer->size;
}

static GIR_BOOL
gir_import_is_image(const GirIR *ir, const GirImage *image) {
    const GirConstructImage *construct = &ir->construct_image;

    return ir->kind == GIR_IR_CONSTRUCT_IMAGE && construct->is_imported &&
           construct->external.handle == image->external.handle &&
           construct->external.view == image->external.view &&
           construct->base_level == image->base_level &&
           construct->level_count == image->level_count &&
           construct->base_layer == image->base_layer &&
           construct->layer_count == image->layer_count;
}

static GIR_BOOL
gir_import_is_query_pool(const GirIR *ir, const GirQueryPool *pool) {
    const GirConstructQueryPool *construct = &ir->construct_query_pool;

    return ir->kind == GIR_IR_CONSTRUCT_QUERY_POOL && construct->is_imported &&
           construct->pool.external.handle == pool->external.handle;
}

static GIR_BOOL
gir_import_agrees(const GirModule *module, const GirIR *ir, const void *resource, GirAccess access) {
    switch (ir->kind) {
    case GIR_IR_CONSTRUCT_BUFFER: {
        const GirBuffer *buffer = resource;

        return ir->construct_buffer.buffer.external.driver_data == buffer->external.driver_data &&
               gir_module_resolve_access(module, ir->construct_buffer.initial_access) == access;
    }
    case GIR_IR_CONSTRUCT_IMAGE: {
        const GirImage *image = resource;
        const GirConstructImage *construct = &ir->construct_image;

        return construct->external.driver_data == image->external.driver_data &&
               construct->extent.width == image->extent.width &&
               construct->extent.height == image->extent.height &&
               construct->extent.depth == image->extent.depth &&
               construct->format == image->format && construct->samples == image->samples &&
               construct->image_type == image->image_type &&
               construct->view_type == image->view_type && construct->usage == image->usage &&
               gir_module_resolve_access(module, construct->initial_access) == access;
    }
    case GIR_IR_CONSTRUCT_QUERY_POOL: {
        const GirQueryPool *pool = resource;
        const GirQueryPool *first = &ir->construct_query_pool.pool;

        return first->external.driver_data == pool->external.driver_data &&
               first->type == pool->type && first->count == pool->count;
    }
    default:;
    }

    return false;
}

static GIR_BOOL
gir_import_is(const GirIR *ir, GirImportKind kind, const void *resource) {
    switch (kind) {
    case GIR_IMPORT_BUFFER: return gir_import_is_buffer(ir, resource);
    case GIR_IMPORT_IMAGE: return gir_import_is_image(ir, resource);
    case GIR_IMPORT_QUERY_POOL: return gir_import_is_query_pool(ir, resource);
    }

    return false;
}

// false for a disagreeing import, else found is GIR_INVALID_VALUE when absent
// key is left at the slot a new import goes in
static GIR_BOOL
gir_import_find(
    GirModule *module, GirImportKind kind, const void *resource, GirAccess access, u64 *key,
    GirValueId *found
) {
    *found = GIR_INVALID_VALUE;
    while (true) {
        const u64 *slot = gir_map_get(&module->imports, *key);
        if (!slot) {
            return true;
        }

        const GirValueId id = (GirValueId)*slot;
        const GirIR *ir = gir_module_get(module, id);
        if (!gir_import_is(ir, kind, resource)) {
            (*key)++;
            continue;
        }

        if (!gir_import_agrees(module, ir, resource, access)) {
            gir_frontend_error(module, "an import of what %%%u imports disagrees with it", id);

            return false;
        }

        *found = id;

        return true;
    }
}

GirValueId
gir_import_buffer(GirModule *module, const GirBuffer *buffer, GirAccess access) {
    const u64 fields[] = {buffer->external.handle, buffer->offset, buffer->size};
    u64 key = gir_import_key(GIR_IMPORT_BUFFER, 3, fields);
    GirValueId found;
    if (!gir_import_find(module, GIR_IMPORT_BUFFER, buffer, access, &key, &found) ||
        found != GIR_INVALID_VALUE) {
        return found;
    }

    const GirValueId id = gir_ssa_import_buffer(module, buffer, access);
    gir_map_set(module->arena, &module->imports, key, id);

    return gir_frontend_add_root(module, id, GIR_HANDLE_EXTERNAL);
}

GirValueId
gir_import_image(GirModule *module, const GirImage *image, GirAccess access) {
    // compared as the import stored it
    const GirImage defaults = gir_image_with_defaults(image);
    const u64 fields[] = {
        defaults.external.handle,
        defaults.external.view,
        defaults.base_level,
        defaults.level_count,
        defaults.base_layer,
        defaults.layer_count,
    };
    u64 key = gir_import_key(GIR_IMPORT_IMAGE, 6, fields);
    GirValueId found;
    if (!gir_import_find(module, GIR_IMPORT_IMAGE, &defaults, access, &key, &found) ||
        found != GIR_INVALID_VALUE) {
        return found;
    }

    const GirValueId id = gir_ssa_import_image(module, image, access);
    gir_map_set(module->arena, &module->imports, key, id);

    return gir_frontend_add_root(module, id, GIR_HANDLE_EXTERNAL);
}

GirValueId
gir_import_query_pool(GirModule *module, const GirQueryPool *pool) {
    const u64 fields[] = {pool->external.handle};
    u64 key = gir_import_key(GIR_IMPORT_QUERY_POOL, 1, fields);
    GirValueId found;
    if (!gir_import_find(module, GIR_IMPORT_QUERY_POOL, pool, GIR_ACCESS_EMPTY, &key, &found) ||
        found != GIR_INVALID_VALUE) {
        return found;
    }

    const GirValueId id = gir_ssa_import_query_pool(module, pool);
    gir_map_set(module->arena, &module->imports, key, id);

    return gir_frontend_add_root(module, id, GIR_HANDLE_EXTERNAL);
}

GirValueId
gir_acquire_next_image(
    GirModule *module, const GirExternalSwapchain *swapchain, GirFormat format, GirSamples samples,
    const GirExtent2D *extent
) {
    if (!gir_frontend_is_between_passes(module, "an image acquire")) {
        return GIR_INVALID_VALUE;
    }

    const GirValueId id = gir_ssa_acquire_next_image(module, swapchain, format, samples, extent);

    return gir_frontend_add_root(module, id, GIR_HANDLE_EXTERNAL);
}

void
gir_set_name(GirModule *module, GirValueId resource, const char *name) {
    if (gir_frontend_handle(module, resource)) {
        gir_ssa_set_name(module, resource, name);
    }
}

GirValueId
gir_view(
    GirModule *module, GirValueId image, const GirSubresource *range, GirFormat format,
    GirImageViewType view_type
) {
    const GirHandle *handle = gir_frontend_find(module, image);
    if (!handle) {
        return GIR_INVALID_VALUE;
    }

    const u32 root = handle->root;
    const GirValueId tip = module->handles.data[root].tip;
    if (!gir_module_is_image(module, tip)) {
        gir_frontend_error(module, "%%%u is no image, so it has no views", image);

        return GIR_INVALID_VALUE;
    }

    const GirValueId id = gir_ssa_view(module, tip, range, format, view_type);

    // adding can move the handles, so they are only read after it
    const u32 index = gir_frontend_add(module, id, root, 0);
    GirHandle *view = &module->handles.data[index];
    // the view is what the handle lowers to while the tip stays
    view->lowered_tip = tip;
    view->lowered = id;

    return id;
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

// how many of a view's levels or layers the image has, which an import may leave open
static u32
gir_count_from(u32 total, u32 base, u32 count) {
    if (total == GIR_REMAINING) {
        return count;
    }

    return GIR_MIN(count, total > base ? total - base : 0);
}

GirImageInfo
gir_image_info(GirModule *module, GirValueId image) {
    GirImageInfo info = {0};
    if (!gir_frontend_handle(module, image)) {
        return info;
    }

    // false for a buffer or a query pool
    if (!gir_module_image_extent(module, image, &info.extent) ||
        !gir_module_image_format(module, image, &info.format, &info.samples)) {
        gir_frontend_error(module, "%%%u is no image, so it has no image info", image);

        return (GirImageInfo){0};
    }

    const GirSubresource range = gir_module_resource_range(module, image);
    const GirIR *resource = gir_module_resolve_resource(module, image);
    if (resource->kind == GIR_IR_CONSTRUCT_IMAGE) {
        const GirConstructImage *construct = &resource->construct_image;
        info.usage = construct->usage;
        info.image_type = construct->image_type;
        info.view_type = construct->view_type;
        info.flags = construct->flags;
        info.mip_levels =
            gir_count_from(construct->level_count, range.base_level, range.level_count);
        info.array_layers =
            gir_count_from(construct->layer_count, range.base_layer, range.layer_count);
        info.location =
            construct->is_imported ? GIR_MEMORY_LOCATION_UNKNOWN : GIR_MEMORY_LOCATION_GPU_ONLY;
        info.view_formats_len = construct->view_formats_len;
        info.view_formats = construct->view_formats;
        info.is_concurrent = construct->is_concurrent;
        info.name = construct->name;
    } else {
        info.view_type = GIR_IMAGE_VIEW_TYPE_2D;
        info.mip_levels = 1;
        info.array_layers = 1;
    }

    const GirIR *ir = gir_module_get(module, image);
    if (ir->kind == GIR_IR_VIEW) {
        info.view_type = ir->view.view_type;
    }

    return info;
}

void
gir_generate_mips(GirModule *module, GirValueId image, u32 base_level, u32 level_count) {
    if (!gir_frontend_is_between_passes(module, "a mip generation")) {
        return;
    }

    GirHandle *handle = gir_frontend_use(module, image);
    // one level has nothing to blit from
    if (!handle || level_count < 2) {
        return;
    }

    const GirValueId root = gir_frontend_root_of(module, handle)->id;
    const GirIR *resource = gir_module_resolve_resource(module, root);
    if (!resource || resource->kind != GIR_IR_CONSTRUCT_IMAGE) {
        gir_frontend_error(module, "%%%u is no image with mips", image);

        return;
    }

    // an import may leave its level count open
    const u32 levels = resource->construct_image.level_count;
    if (levels != GIR_REMAINING && (base_level >= levels || level_count > levels - base_level)) {
        gir_frontend_error(
            module,
            "mips %u to %u of %%%u are past its %u levels",
            base_level,
            base_level + level_count - 1,
            image,
            levels
        );

        return;
    }

    // what it returns views the whole image, which is what the root lowers to
    const GirValueId lowered = gir_frontend_lower_handle(module, handle);
    const GirValueId generated = gir_ssa_generate_mips(module, lowered, base_level, level_count);
    gir_frontend_write(module, root, lowered, generated);
}

void
gir_export_to(GirModule *module, GirValueId resource, GirAccess access, GirDomainFlag dst_domain) {
    if (!gir_frontend_is_between_passes(module, "an export")) {
        return;
    }

    GirHandle *handle = gir_frontend_use(module, resource);
    if (!handle) {
        return;
    }

    const GirValueId lowered = gir_frontend_lower_handle(module, handle);
    const GirValueId exported = gir_ssa_export_to(module, lowered, access, dst_domain);
    gir_array_push(module->arena, &module->exports, exported);
    gir_frontend_root_of(module, handle)->flags |= GIR_HANDLE_EXPORTED;
}

void
gir_present(GirModule *module, GirValueId image) {
    gir_export_to(module, image, GIR_ACCESS_PRESENT, GIR_DOMAIN_PRESENT);
}

void
gir_keep(GirModule *module, GirValueId resource) {
    const GirHandle *handle = gir_frontend_handle(module, resource);
    if (handle) {
        module->handles.data[handle->root].flags |= GIR_HANDLE_KEPT;
    }
}

void
gir_after(GirModule *module, GirSyncPoint sync_point) {
    if (sync_point.value == 0) {
        return;
    }

    for (u32 i = 0; i < module->waits.len; i++) {
        GirSyncPoint *wait = &module->waits.data[i];
        if (wait->queue == sync_point.queue) {
            wait->value = GIR_MAX(wait->value, sync_point.value);

            return;
        }
    }

    gir_array_push(module->arena, &module->waits, sync_point);
}

void
gir_clear(GirModule *module, GirValueId image, const GirClearValue *color) {
    if (!gir_frontend_is_between_passes(module, "a clear")) {
        return;
    }

    const GirValueId lowered = gir_frontend_lower(module, image);
    if (lowered != GIR_INVALID_VALUE) {
        gir_frontend_write(module, image, lowered, gir_ssa_clear(module, lowered, color));
    }
}

void
gir_blit(GirModule *module, GirValueId src, GirValueId dst, GirFilter filter) {
    if (!gir_frontend_is_between_passes(module, "a blit")) {
        return;
    }

    GirValueId from;
    GirValueId to;
    if (gir_frontend_lower_pair(module, src, dst, &from, &to)) {
        gir_frontend_write(module, dst, to, gir_ssa_blit(module, from, to, filter));
    }
}

void
gir_copy_buffer_to_image(GirModule *module, GirValueId buffer, GirValueId image) {
    if (!gir_frontend_is_between_passes(module, "a copy")) {
        return;
    }

    GirValueId from;
    GirValueId to;
    if (gir_frontend_lower_pair(module, buffer, image, &from, &to)) {
        gir_frontend_write(module, image, to, gir_ssa_copy_buffer_to_image(module, from, to));
    }
}

void
gir_copy_buffer_to_image_region(
    GirModule *module, GirValueId buffer, GirValueId image, const GirBufferImageCopy *region
) {
    if (!gir_frontend_is_between_passes(module, "a copy")) {
        return;
    }

    GirValueId from;
    GirValueId to;
    if (gir_frontend_lower_pair(module, buffer, image, &from, &to)) {
        const GirValueId copied = gir_ssa_copy_buffer_to_image_region(module, from, to, region);
        gir_frontend_write(module, image, to, copied);
    }
}

void
gir_copy_image_to_buffer(GirModule *module, GirValueId image, GirValueId buffer) {
    if (!gir_frontend_is_between_passes(module, "a copy")) {
        return;
    }

    GirValueId from;
    GirValueId to;
    if (gir_frontend_lower_pair(module, image, buffer, &from, &to)) {
        gir_frontend_write(module, buffer, to, gir_ssa_copy_image_to_buffer(module, from, to));
    }
}

void
gir_copy_image_to_buffer_region(
    GirModule *module, GirValueId image, GirValueId buffer, const GirBufferImageCopy *region
) {
    if (!gir_frontend_is_between_passes(module, "a copy")) {
        return;
    }

    GirValueId from;
    GirValueId to;
    if (gir_frontend_lower_pair(module, image, buffer, &from, &to)) {
        const GirValueId copied = gir_ssa_copy_image_to_buffer_region(module, from, to, region);
        gir_frontend_write(module, buffer, to, copied);
    }
}

void
gir_copy_buffer(GirModule *module, GirValueId src, GirValueId dst, const GirBufferCopy *region) {
    if (!gir_frontend_is_between_passes(module, "a copy")) {
        return;
    }

    GirValueId from;
    GirValueId to;
    if (gir_frontend_lower_pair(module, src, dst, &from, &to)) {
        gir_frontend_write(module, dst, to, gir_ssa_copy_buffer(module, from, to, region));
    }
}

void
gir_fill_buffer(GirModule *module, GirValueId buffer, u32 data, u64 offset, u64 size) {
    if (!gir_frontend_is_between_passes(module, "a fill")) {
        return;
    }

    const GirValueId lowered = gir_frontend_lower(module, buffer);
    if (lowered != GIR_INVALID_VALUE) {
        const GirValueId filled = gir_ssa_fill_buffer(module, lowered, data, offset, size);
        gir_frontend_write(module, buffer, lowered, filled);
    }
}

void
gir_update_buffer(
    GirModule *module, GirValueId buffer, usize data_len, const void *data, u64 offset
) {
    if (!gir_frontend_is_between_passes(module, "a buffer update")) {
        return;
    }

    const GirValueId lowered = gir_frontend_lower(module, buffer);
    if (lowered != GIR_INVALID_VALUE) {
        const GirValueId updated = gir_ssa_update_buffer(module, lowered, data_len, data, offset);
        gir_frontend_write(module, buffer, lowered, updated);
    }
}

void
gir_copy_image(GirModule *module, GirValueId src, GirValueId dst) {
    if (!gir_frontend_is_between_passes(module, "a copy")) {
        return;
    }

    GirValueId from;
    GirValueId to;
    if (gir_frontend_lower_pair(module, src, dst, &from, &to)) {
        gir_frontend_write(module, dst, to, gir_ssa_copy_image(module, from, to));
    }
}

void
gir_copy_image_region(
    GirModule *module, GirValueId src, GirValueId dst, const GirImageCopy *region
) {
    if (!gir_frontend_is_between_passes(module, "a copy")) {
        return;
    }

    GirValueId from;
    GirValueId to;
    if (gir_frontend_lower_pair(module, src, dst, &from, &to)) {
        gir_frontend_write(module, dst, to, gir_ssa_copy_image_region(module, from, to, region));
    }
}

void
gir_resolve(GirModule *module, GirValueId src, GirValueId dst) {
    if (!gir_frontend_is_between_passes(module, "a resolve")) {
        return;
    }

    GirValueId from;
    GirValueId to;
    if (gir_frontend_lower_pair(module, src, dst, &from, &to)) {
        gir_frontend_write(module, dst, to, gir_ssa_resolve(module, from, to));
    }
}

void
gir_resolve_region(GirModule *module, GirValueId src, GirValueId dst, const GirImageCopy *region) {
    if (!gir_frontend_is_between_passes(module, "a resolve")) {
        return;
    }

    GirValueId from;
    GirValueId to;
    if (gir_frontend_lower_pair(module, src, dst, &from, &to)) {
        gir_frontend_write(module, dst, to, gir_ssa_resolve_region(module, from, to, region));
    }
}

void
gir_build_acceleration_structures(
    GirModule *module, const void *builds, u32 builds_len,
    const GirAccelerationStructureAddress *addresses, u32 addresses_len,
    const GirResourceAccess *resources, u32 resources_len
) {
    if (!gir_frontend_is_between_passes(module, "an acceleration structure build")) {
        return;
    }

    // the build copies both, so they need not outlive it
    GirAccelerationStructureAddress *lowered_addresses =
        gir_array_clone(module->arena, addresses, addresses_len, sizeof(*addresses));
    for (u32 i = 0; i < addresses_len; i++) {
        lowered_addresses[i].buffer = gir_frontend_lower(module, addresses[i].buffer);
        if (lowered_addresses[i].buffer == GIR_INVALID_VALUE) {
            return;
        }
    }

    GirResourceAccess *lowered =
        push_array_no_zero(module->arena, GirResourceAccess, GIR_MAX(resources_len, 1));
    for (u32 i = 0; i < resources_len; i++) {
        lowered[i] = (GirResourceAccess){
            .resource = gir_frontend_lower(module, resources[i].resource),
            .access = resources[i].access,
        };
        if (lowered[i].resource == GIR_INVALID_VALUE) {
            return;
        }
    }

    GirValueId *results = push_array_no_zero(module->arena, GirValueId, GIR_MAX(resources_len, 1));
    gir_ssa_build_acceleration_structures(
        module,
        builds,
        builds_len,
        lowered_addresses,
        addresses_len,
        lowered,
        resources_len,
        results
    );
    for (u32 i = 0; i < resources_len; i++) {
        if (gir_access_writes(resources[i].access)) {
            gir_frontend_write(module, resources[i].resource, lowered[i].resource, results[i]);
        }
    }
}

void
gir_write_acceleration_structure_properties(
    GirModule *module, GirValueId source, const GirExternalAccelerationStructure *structure,
    GirValueId queries, u32 first_query
) {
    if (!gir_frontend_is_between_passes(module, "an acceleration structure query")) {
        return;
    }

    const GirValueId lowered = gir_frontend_lower(module, source);
    const GirHandle *pool =
        lowered != GIR_INVALID_VALUE ? gir_frontend_use(module, queries) : GIR_NULLPTR;
    if (!pool) {
        return;
    }

    // a pool has no versions, the IR names it by what made it
    const u32 pool_root = pool->root;
    const GirValueId written = gir_ssa_write_acceleration_structure_properties(
        module,
        lowered,
        structure,
        module->handles.data[pool_root].id,
        first_query
    );
    if (written != lowered) {
        const GirPoolWrite write = {.write = written, .pool = pool_root};
        gir_array_push(module->arena, &module->pool_writes, write);
    }

    gir_frontend_write(module, source, lowered, written);
}

void
gir_copy_acceleration_structure(
    GirModule *module, GirValueId src, GirValueId dst,
    const GirExternalAccelerationStructure *source,
    const GirExternalAccelerationStructure *destination, GirAccelerationStructureCopyMode mode
) {
    if (!gir_frontend_is_between_passes(module, "an acceleration structure copy")) {
        return;
    }

    GirValueId from;
    GirValueId to;
    if (gir_frontend_lower_pair(module, src, dst, &from, &to)) {
        const GirValueId copied =
            gir_ssa_copy_acceleration_structure(module, from, to, source, destination, mode);
        gir_frontend_write(module, dst, to, copied);
    }
}

static GIR_BOOL
gir_frontend_open_pass(
    GirModule *module, GirPassKind kind, const GirResourceAccess *attachments, u32 attachments_len
) {
    // a begin inside a pass drops the open one, whose scope the next end closes
    if (module->is_in_pass) {
        if (!module->is_pass_dropped) {
            gir_frontend_error(
                module,
                "a pass begins inside the pass opened at %%%u",
                module->pass.begin
            );
        }

        return false;
    }

    module->is_in_pass = true;
    module->is_pass_dropped = false;
    module->pass_kind = kind;
    module->pass_handles.len = 0;
    module->pass_lowered.len = 0;
    for (u32 i = 0; i < attachments_len; i++) {
        const GirResourceAccess lowered = {
            .resource = gir_frontend_lower(module, attachments[i].resource),
            .access = attachments[i].access,
        };
        if (lowered.resource == GIR_INVALID_VALUE) {
            return false;
        }

        gir_array_push(module->arena, &module->pass_handles, attachments[i]);
        gir_array_push(module->arena, &module->pass_lowered, lowered);
    }

    return true;
}

void
gir_begin_rendering(GirModule *module, const GirResourceAccess *attachments, u32 attachments_len) {
    if (gir_frontend_open_pass(module, GIR_PASS_KIND_RENDERING, attachments, attachments_len)) {
        gir_ssa_begin_rendering(module, module->pass_lowered.data, attachments_len);
    }
}

void
gir_begin_rendering_area(
    GirModule *module, const GirResourceAccess *attachments, u32 attachments_len,
    const GirExtent2D *render_area, u32 layer_count, u32 view_mask
) {
    if (gir_frontend_open_pass(module, GIR_PASS_KIND_RENDERING, attachments, attachments_len)) {
        gir_ssa_begin_rendering_area(
            module,
            module->pass_lowered.data,
            attachments_len,
            render_area,
            layer_count,
            view_mask
        );
    }
}

void
gir_begin_compute(GirModule *module, const GirResourceAccess *attachments, u32 attachments_len) {
    if (gir_frontend_open_pass(module, GIR_PASS_KIND_COMPUTE, attachments, attachments_len)) {
        gir_ssa_begin_compute(module, module->pass_lowered.data, attachments_len);
    }
}

// declaration order, so of two writing one root the later is the tip
static void
gir_frontend_end_pass(GirModule *module, GIR_BOOL is_rendering) {
    if (!module->is_in_pass) {
        gir_frontend_error(module, "an end is recorded with no pass open");

        return;
    }

    const GirPassKind kind = is_rendering ? GIR_PASS_KIND_RENDERING : GIR_PASS_KIND_COMPUTE;
    if (!module->is_pass_dropped && module->pass_kind != kind) {
        gir_frontend_error(
            module,
            "the pass opened at %%%u ends as the other kind",
            module->pass.begin
        );
    }

    module->is_in_pass = false;
    if (module->is_pass_dropped) {
        module->is_pass_dropped = false;

        return;
    }

    const u32 len = module->pass_handles.len;
    GirValueArray *results = &module->pass_results;
    gir_array_reserve(module->arena, results, GIR_MAX(len, 1));
    if (is_rendering) {
        gir_ssa_end_rendering(module, results->data);
    } else {
        gir_ssa_end_compute(module, results->data);
    }

    for (u32 i = 0; i < len; i++) {
        const GirResourceAccess *declared = &module->pass_handles.data[i];
        if (gir_access_writes(declared->access)) {
            const GirValueId given = module->pass_lowered.data[i].resource;
            gir_frontend_write(module, declared->resource, given, results->data[i]);
        }
    }

    module->pass_handles.len = 0;
    module->pass_lowered.len = 0;
}

void
gir_end_rendering(GirModule *module) {
    gir_frontend_end_pass(module, true);
}

void
gir_end_compute(GirModule *module) {
    gir_frontend_end_pass(module, false);
}

void
gir_push_constant_address(GirModule *module, u32 offset, GirValueId buffer) {
    const GirValueId lowered = gir_frontend_lower(module, buffer);
    if (lowered != GIR_INVALID_VALUE) {
        gir_ssa_push_constant_address(module, offset, lowered);
    }
}

void
gir_bind_image(GirModule *module, u32 set, u32 binding, GirValueId image) {
    const GirValueId lowered = gir_frontend_lower(module, image);
    if (lowered != GIR_INVALID_VALUE) {
        gir_ssa_bind_image(module, set, binding, lowered);
    }
}

void
gir_bind_image_format(
    GirModule *module, u32 set, u32 binding, GirValueId image, GirFormat view_format
) {
    const GirValueId lowered = gir_frontend_lower(module, image);
    if (lowered != GIR_INVALID_VALUE) {
        gir_ssa_bind_image_format(module, set, binding, lowered, view_format);
    }
}

void
gir_bind_texture(
    GirModule *module, u32 set, u32 binding, GirValueId image, const GirExternalSampler *sampler
) {
    const GirValueId lowered = gir_frontend_lower(module, image);
    if (lowered != GIR_INVALID_VALUE) {
        gir_ssa_bind_texture(module, set, binding, lowered, sampler);
    }
}

void
gir_bind_buffer(GirModule *module, u32 set, u32 binding, GirValueId buffer) {
    gir_bind_buffer_range(module, set, binding, buffer, 0, GIR_WHOLE_SIZE);
}

void
gir_bind_buffer_range(
    GirModule *module, u32 set, u32 binding, GirValueId buffer, u64 offset, u64 range
) {
    const GirValueId lowered = gir_frontend_lower(module, buffer);
    if (lowered != GIR_INVALID_VALUE) {
        gir_ssa_bind_buffer_range(module, set, binding, lowered, offset, range);
    }
}

void
gir_bind_texel_buffer(
    GirModule *module, u32 set, u32 binding, GirValueId buffer, const GirExternalBufferView *view
) {
    const GirValueId lowered = gir_frontend_lower(module, buffer);
    if (lowered != GIR_INVALID_VALUE) {
        gir_ssa_bind_texel_buffer(module, set, binding, lowered, view);
    }
}

void
gir_bind_acceleration_structure(
    GirModule *module, u32 set, u32 binding, GirValueId backing_buffer,
    const GirExternalAccelerationStructure *acceleration_structure
) {
    const GirValueId lowered = gir_frontend_lower(module, backing_buffer);
    if (lowered != GIR_INVALID_VALUE) {
        gir_ssa_bind_acceleration_structure(module, set, binding, lowered, acceleration_structure);
    }
}

void
gir_bind_vertex_buffer(GirModule *module, u32 binding, GirValueId buffer, u64 offset) {
    gir_bind_vertex_buffers(module, binding, 1, &buffer, &offset);
}

void
gir_bind_vertex_buffers(
    GirModule *module, u32 first_binding, u32 buffers_len, const GirValueId *buffers,
    const u64 *offsets
) {
    GirValueId *lowered = push_array_no_zero(module->arena, GirValueId, GIR_MAX(buffers_len, 1));
    for (u32 i = 0; i < buffers_len; i++) {
        lowered[i] = gir_frontend_lower(module, buffers[i]);
        if (lowered[i] == GIR_INVALID_VALUE) {
            return;
        }
    }

    gir_ssa_bind_vertex_buffers(module, first_binding, buffers_len, lowered, offsets);
}

void
gir_bind_index_buffer(GirModule *module, GirValueId buffer, GirIndexType index_type, u64 offset) {
    const GirValueId lowered = gir_frontend_lower(module, buffer);
    if (lowered != GIR_INVALID_VALUE) {
        gir_ssa_bind_index_buffer(module, lowered, index_type, offset);
    }
}

void
gir_draw_indirect(GirModule *module, GirValueId buffer, u32 draw_count, u64 offset, u32 stride) {
    const GirValueId lowered = gir_frontend_lower(module, buffer);
    if (lowered != GIR_INVALID_VALUE) {
        gir_ssa_draw_indirect(module, lowered, draw_count, offset, stride);
    }
}

void
gir_draw_indexed_indirect(
    GirModule *module, GirValueId buffer, u32 draw_count, u64 offset, u32 stride
) {
    const GirValueId lowered = gir_frontend_lower(module, buffer);
    if (lowered != GIR_INVALID_VALUE) {
        gir_ssa_draw_indexed_indirect(module, lowered, draw_count, offset, stride);
    }
}

void
gir_draw_indirect_count(
    GirModule *module, GirValueId buffer, u64 offset, GirValueId count_buffer, u64 count_offset,
    u32 max_draw_count, u32 stride
) {
    GirValueId lowered;
    GirValueId count;
    if (gir_frontend_lower_pair(module, buffer, count_buffer, &lowered, &count)) {
        gir_ssa_draw_indirect_count(
            module,
            lowered,
            offset,
            count,
            count_offset,
            max_draw_count,
            stride
        );
    }
}

void
gir_draw_indexed_indirect_count(
    GirModule *module, GirValueId buffer, u64 offset, GirValueId count_buffer, u64 count_offset,
    u32 max_draw_count, u32 stride
) {
    GirValueId lowered;
    GirValueId count;
    if (gir_frontend_lower_pair(module, buffer, count_buffer, &lowered, &count)) {
        gir_ssa_draw_indexed_indirect_count(
            module,
            lowered,
            offset,
            count,
            count_offset,
            max_draw_count,
            stride
        );
    }
}

void
gir_draw_mesh_tasks_indirect(
    GirModule *module, GirValueId buffer, u32 draw_count, u64 offset, u32 stride
) {
    const GirValueId lowered = gir_frontend_lower(module, buffer);
    if (lowered != GIR_INVALID_VALUE) {
        gir_ssa_draw_mesh_tasks_indirect(module, lowered, draw_count, offset, stride);
    }
}

void
gir_draw_mesh_tasks_indirect_count(
    GirModule *module, GirValueId buffer, u64 offset, GirValueId count_buffer, u64 count_offset,
    u32 max_draw_count, u32 stride
) {
    GirValueId lowered;
    GirValueId count;
    if (gir_frontend_lower_pair(module, buffer, count_buffer, &lowered, &count)) {
        gir_ssa_draw_mesh_tasks_indirect_count(
            module,
            lowered,
            offset,
            count,
            count_offset,
            max_draw_count,
            stride
        );
    }
}

// these read only an extent or size, so they make no view of the tip
void
gir_dispatch_invocations_per_pixel(GirModule *module, GirValueId image, const f32 scale[3]) {
    if (gir_frontend_use(module, image)) {
        gir_ssa_dispatch_invocations_per_pixel(module, image, scale);
    }
}

void
gir_dispatch_invocations_per_element(
    GirModule *module, GirValueId buffer, u64 element_size, f32 scale
) {
    if (gir_frontend_use(module, buffer)) {
        gir_ssa_dispatch_invocations_per_element(module, buffer, element_size, scale);
    }
}

void
gir_dispatch_indirect(GirModule *module, GirValueId buffer, u64 offset) {
    const GirValueId lowered = gir_frontend_lower(module, buffer);
    if (lowered != GIR_INVALID_VALUE) {
        gir_ssa_dispatch_indirect(module, lowered, offset);
    }
}

static int
gir_compare_ids(const void *a, const void *b) {
    const GirValueId x = *(const GirValueId *)a;
    const GirValueId y = *(const GirValueId *)b;

    return (x > y) - (x < y);
}

GirValueArray
gir_module_roots(const GirModule *module, Arena *arena) {
    GirValueArray roots = {0};
    const u32 most = module->exports.len + module->handles.len + module->pool_writes.len;
    gir_array_reserve(arena, &roots, GIR_MAX(most, 1));
    for (u32 i = 0; i < module->exports.len; i++) {
        roots.data[roots.len++] = module->exports.data[i];
    }

    for (u32 i = 0; i < module->handles.len; i++) {
        const GirHandle *handle = &module->handles.data[i];
        const u32 flags = handle->flags;
        const GIR_BOOL is_seen = (flags & GIR_HANDLE_EXTERNAL) != 0 &&
                                 (flags & GIR_HANDLE_WRITTEN) != 0 &&
                                 (flags & GIR_HANDLE_EXPORTED) == 0;
        if (handle->root == i && (is_seen || (flags & GIR_HANDLE_KEPT) != 0)) {
            roots.data[roots.len++] = handle->tip;
        }
    }

    for (u32 i = 0; i < module->pool_writes.len; i++) {
        const GirPoolWrite *write = &module->pool_writes.data[i];
        if ((module->handles.data[write->pool].flags & (GIR_HANDLE_EXTERNAL | GIR_HANDLE_KEPT)) !=
            0) {
            roots.data[roots.len++] = write->write;
        }
    }

    qsort(roots.data, roots.len, sizeof(*roots.data), gir_compare_ids);
    // a property write can be the tip of the buffer it read as well
    u32 len = 0;
    for (u32 i = 0; i < roots.len; i++) {
        if (len == 0 || roots.data[len - 1] != roots.data[i]) {
            roots.data[len++] = roots.data[i];
        }
    }

    roots.len = len;

    return roots;
}

GIR_BOOL
gir_module_has_unended_pass(const GirModule *module) {
    // a dropped one was reported where it dropped
    if (!module->is_in_pass || module->is_pass_dropped) {
        return false;
    }

    fprintf(
        stderr,
        "gir: the pass opened at %%%u never ends, the pass is dropped\n",
        module->pass.begin
    );

    return true;
}
