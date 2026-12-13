#include "gir/gir_driver.h"
#include "gir_module.h"
#include "gir_program.h"
#include "gir_runtime_value.h"

#define GIR_EXEC_QUEUES 3

typedef GIR_ARRAY(GirCommandList) GirCommandListArray;
typedef GIR_ARRAY(GirSubmitWait) GirSubmitWaitArray;
typedef GIR_ARRAY(GirSubmit) GirSubmitArray;

typedef struct GirExecQueue GirExecQueue;
struct GirExecQueue {
    GIR_BOOL is_recording;
    GirCommandList list;
    GirCommandListArray lists;
    GirSubmitWaitArray waits;
};

typedef struct GirExec GirExec;
struct GirExec {
    Arena *arena;
    const GirProgram *program;
    const GirModule *ir;
    const GirDriver *driver;
    GirDriverFrame *frame;
    GirRuntimeValue *values;
    GIR_BOOL *is_variable;
    u32 active;
    GirExecQueue queues[GIR_EXEC_QUEUES];
    GirSubmitArray submits;
};

static const GirDomainFlag gir_exec_domains[GIR_EXEC_QUEUES] = {
    GIR_DOMAIN_GRAPHICS,
    GIR_DOMAIN_COMPUTE,
    GIR_DOMAIN_TRANSFER,
};

static u32
gir_exec_queue_index(GirDomainFlag domain) {
    switch (domain) {
    case GIR_DOMAIN_COMPUTE: return 1;
    case GIR_DOMAIN_TRANSFER: return 2;
    default: return 0;
    }
}

static GirValueId
gir_exec_resolve(const GirExec *exec, GirValueId id) {
    while (exec->values[id].kind == GIR_RUNTIME_VALUE_REFERENCE) {
        id = exec->values[id].reference;
    }

    return id;
}

static const GirRuntimeValue *
gir_exec_value(const GirExec *exec, GirValueId id) {
    return &exec->values[gir_exec_resolve(exec, id)];
}

static void
gir_exec_forward(GirExec *exec, GirValueId id, GirValueId target) {
    exec->values[id] = (GirRuntimeValue){
        .kind = GIR_RUNTIME_VALUE_REFERENCE,
        .reference = gir_exec_resolve(exec, target),
    };
}

static GIR_BOOL
gir_exec_u32(const GirExec *exec, GirValueId id, u32 *out) {
    const GirRuntimeValue *value = gir_exec_value(exec, id);
    if (value->kind != GIR_RUNTIME_VALUE_U32) {
        return false;
    }

    *out = value->u32;

    return true;
}

static GIR_BOOL
gir_exec_u64(const GirExec *exec, GirValueId id, u64 *out) {
    const GirRuntimeValue *value = gir_exec_value(exec, id);
    switch (value->kind) {
    case GIR_RUNTIME_VALUE_U32: *out = value->u32; return true;
    case GIR_RUNTIME_VALUE_U64: *out = value->u64; return true;
    default: return false;
    }
}

static const GirBuffer *
gir_exec_buffer(const GirExec *exec, GirValueId id) {
    const GirRuntimeValue *value = gir_exec_value(exec, id);

    return value->kind == GIR_RUNTIME_VALUE_BUFFER ? &value->buffer : GIR_NULLPTR;
}

static const GirImageView *
gir_exec_image(const GirExec *exec, GirValueId id) {
    const GirRuntimeValue *value = gir_exec_value(exec, id);

    return value->kind == GIR_RUNTIME_VALUE_IMAGE ? &value->image : GIR_NULLPTR;
}

static const char *
gir_exec_name(const GirExec *exec, GirValueId id) {
    if (id == GIR_INVALID_VALUE) {
        return GIR_NULLPTR;
    }

    const GirRuntimeValue *value = gir_exec_value(exec, id);

    return value->kind == GIR_RUNTIME_VALUE_STRING ? value->string : GIR_NULLPTR;
}

static GIR_BOOL
gir_exec_apply_range(GirSubresource parent, GirSubresource range, GirSubresource *out) {
    if (range.base_level >= parent.level_count || range.base_layer >= parent.layer_count) {
        return false;
    }

    const u32 levels_left = parent.level_count - range.base_level;
    const u32 layers_left = parent.layer_count - range.base_layer;
    *out = (GirSubresource){
        .base_level = parent.base_level + range.base_level,
        .level_count = GIR_MIN(range.level_count, levels_left),
        .base_layer = parent.base_layer + range.base_layer,
        .layer_count = GIR_MIN(range.layer_count, layers_left),
    };

    return out->level_count != 0 && out->layer_count != 0;
}

static GirImageViewType
gir_exec_view_type(GirImageViewType root, GirSubresource range, GirImageViewType requested) {
    if (requested != GIR_IMAGE_VIEW_TYPE_AUTO) {
        return requested;
    }

    const GIR_BOOL is_array = range.layer_count > 1;
    switch (root) {
    case GIR_IMAGE_VIEW_TYPE_3D: return GIR_IMAGE_VIEW_TYPE_3D;
    case GIR_IMAGE_VIEW_TYPE_1D:
    case GIR_IMAGE_VIEW_TYPE_1D_ARRAY:
        return is_array ? GIR_IMAGE_VIEW_TYPE_1D_ARRAY : GIR_IMAGE_VIEW_TYPE_1D;
    case GIR_IMAGE_VIEW_TYPE_CUBE:
    case GIR_IMAGE_VIEW_TYPE_CUBE_ARRAY: {
        if (range.layer_count % 6 == 0) {
            return range.layer_count > 6 ? GIR_IMAGE_VIEW_TYPE_CUBE_ARRAY
                                         : GIR_IMAGE_VIEW_TYPE_CUBE;
        }

        return is_array ? GIR_IMAGE_VIEW_TYPE_2D_ARRAY : GIR_IMAGE_VIEW_TYPE_2D;
    }
    default: return is_array ? GIR_IMAGE_VIEW_TYPE_2D_ARRAY : GIR_IMAGE_VIEW_TYPE_2D;
    }
}

static GirExtent3D
gir_exec_view_extent(const GirImageView *view) {
    const u32 level = view->range.base_level;
    const GirExtent3D extent = view->image.extent;

    return (GirExtent3D){
        .width = GIR_MAX(extent.width >> level, 1u),
        .height = GIR_MAX(extent.height >> level, 1u),
        .depth = GIR_MAX(extent.depth >> level, 1u),
    };
}

static GirExecQueue *
gir_exec_queue(GirExec *exec) {
    return &exec->queues[exec->active];
}

static void
gir_exec_switch_to(GirExec *exec, GirDomainFlag domain) {
    exec->active = gir_exec_queue_index(domain);
}

static GIR_BOOL
gir_exec_has_pending(const GirExecQueue *queue) {
    return queue->is_recording || queue->lists.len != 0 || queue->waits.len != 0;
}

static void
gir_exec_flush(GirExec *exec, u32 index) {
    GirExecQueue *queue = &exec->queues[index];
    if (queue->is_recording) {
        gir_array_push(exec->arena, &queue->lists, queue->list);
        queue->is_recording = false;
    }

    if (queue->lists.len == 0 && queue->waits.len == 0) {
        return;
    }

    const GirSubmit submit = {
        .domain = gir_exec_domains[index],
        .command_lists_len = queue->lists.len,
        .command_lists = gir_array_clone(
            exec->arena,
            queue->lists.data,
            queue->lists.len,
            sizeof *queue->lists.data
        ),
        .waits_len = queue->waits.len,
        .waits = gir_array_clone(
            exec->arena,
            queue->waits.data,
            queue->waits.len,
            sizeof *queue->waits.data
        ),
    };
    gir_array_push(exec->arena, &exec->submits, submit);
    queue->lists.len = 0;
    queue->waits.len = 0;
}

static GirResult
gir_exec_list(GirExec *exec, GirCommandList *list) {
    GirExecQueue *queue = gir_exec_queue(exec);
    if (!queue->is_recording) {
        const GirResult result =
            exec->driver->begin_commands(exec->frame, gir_exec_domains[exec->active], &queue->list);
        if (result != GIR_SUCCESS) {
            return result;
        }

        queue->is_recording = true;
    }

    *list = queue->list;

    return GIR_SUCCESS;
}

static GIR_BOOL
gir_exec_last_submit(const GirExec *exec, GirDomainFlag domain, u32 *submit) {
    for (u32 i = exec->submits.len; i > 0; --i) {
        if (exec->submits.data[i - 1].domain == domain) {
            *submit = i - 1;

            return true;
        }
    }

    return false;
}

// the queues in src are submitted where they stand, and dst's next submit waits on them
static void
gir_exec_queue_sync(GirExec *exec, GirDomainFlag src, GirDomainFlag dst, GirAccess access) {
    u32 waited[GIR_EXEC_QUEUES];
    GIR_BOOL is_waited[GIR_EXEC_QUEUES] = {0};
    GIR_BOOL is_any_waited = false;
    for (u32 i = 0; i < GIR_EXEC_QUEUES; ++i) {
        const GirDomainFlag domain = gir_exec_domains[i];
        if ((src & domain) == 0 || domain == dst) {
            continue;
        }

        if (gir_exec_has_pending(&exec->queues[i])) {
            gir_exec_flush(exec, i);
        }

        is_waited[i] = gir_exec_last_submit(exec, domain, &waited[i]);
        is_any_waited |= is_waited[i];
    }

    gir_exec_switch_to(exec, dst);
    if (!is_any_waited) {
        return;
    }

    // the wait covers a whole submit, work recorded before it must not wait as well
    GirExecQueue *queue = gir_exec_queue(exec);
    if (queue->is_recording || queue->lists.len != 0) {
        gir_exec_flush(exec, exec->active);
    }

    for (u32 i = 0; i < GIR_EXEC_QUEUES; ++i) {
        if (is_waited[i]) {
            const GirSubmitWait wait = {.submit = waited[i], .access = access};
            gir_array_push(exec->arena, &queue->waits, wait);
        }
    }
}

static GirResult
gir_exec_record_barriers(GirExec *exec, const GirValueId *ids, u32 len) {
    GirCommandList list;
    const GirResult result = gir_exec_list(exec, &list);
    if (result != GIR_SUCCESS) {
        return result;
    }

    GirDriverBarrier *barriers = push_array(exec->arena, GirDriverBarrier, len);
    for (u32 i = 0; i < len; ++i) {
        const GirBarrier *barrier = &gir_program_get(exec->program, ids[i])->barrier;
        GirDriverBarrier *out = &barriers[i];
        *out = (GirDriverBarrier){
            .target = GIR_BARRIER_TARGET_MEMORY,
            .src_access = barrier->src_access,
            .dst_access = barrier->dst_access,
            .is_discard = barrier->is_discard,
            .src_owner = barrier->src_owner,
            .dst_owner = barrier->dst_owner,
        };
        if (gir_barrier_is_memory(barrier)) {
            continue;
        }

        const GirRuntimeValue *resource = gir_exec_value(exec, barrier->resource);
        switch (resource->kind) {
        case GIR_RUNTIME_VALUE_BUFFER: {
            out->target = GIR_BARRIER_TARGET_BUFFER;
            out->buffer = resource->buffer;
        } break;
        case GIR_RUNTIME_VALUE_IMAGE: {
            out->target = GIR_BARRIER_TARGET_IMAGE;
            out->image = resource->image;
            if (!gir_exec_apply_range(resource->image.range, barrier->range, &out->image.range)) {
                return GIR_ERROR_INVALID_PROGRAM;
            }
        } break;
        default: return GIR_ERROR_INVALID_PROGRAM;
        }
    }

    exec->driver->cmd_barriers(exec->frame, list, barriers, len);

    return GIR_SUCCESS;
}

static GirResult
gir_exec_constant(GirExec *exec, GirValueId id, const GirConstant *constant) {
    GirRuntimeValue *value = &exec->values[id];
    switch (constant->kind) {
    case GIR_CONST_I32:
        *value = (GirRuntimeValue){.kind = GIR_RUNTIME_VALUE_I32, .i32 = constant->i32};
        break;
    case GIR_CONST_U32:
        *value = (GirRuntimeValue){.kind = GIR_RUNTIME_VALUE_U32, .u32 = constant->u32};
        break;
    case GIR_CONST_U64:
        *value = (GirRuntimeValue){.kind = GIR_RUNTIME_VALUE_U64, .u64 = constant->u64};
        break;
    case GIR_CONST_EXTENT_2D: {
        *value =
            (GirRuntimeValue){.kind = GIR_RUNTIME_VALUE_EXTENT_2D, .extent2d = constant->extent2d};
    } break;
    case GIR_CONST_EXTENT_3D: {
        *value =
            (GirRuntimeValue){.kind = GIR_RUNTIME_VALUE_EXTENT_3D, .extent3d = constant->extent3d};
    } break;
    case GIR_CONST_STRING: {
        *value = (GirRuntimeValue){
            .kind = GIR_RUNTIME_VALUE_STRING,
            .string = gir_module_get_string(exec->ir, constant->string),
        };
    } break;
    case GIR_CONST_ACCESS: {
        *value = (GirRuntimeValue){.kind = GIR_RUNTIME_VALUE_ACCESS, .access = constant->access};
    } break;
    case GIR_CONST_CLEAR_VALUE: {
        *value = (GirRuntimeValue){.kind = GIR_RUNTIME_VALUE_CLEAR, .clear = constant->clear_value};
    } break;
    }

    return GIR_SUCCESS;
}

static GirResult
gir_exec_variable(GirExec *exec, GirValueId id, const GirVariable *variable) {
    const GirVariableDecl *decl = &exec->ir->variables.data[variable->slot];
    GirRuntimeValue *value = &exec->values[id];
    switch (variable->kind.tag) {
    case GIR_VARIABLE_TAG_BOOL:
        *value = (GirRuntimeValue){.kind = GIR_RUNTIME_VALUE_BOOL, .flag = decl->value.flag};
        break;
    case GIR_VARIABLE_TAG_I32:
        *value = (GirRuntimeValue){.kind = GIR_RUNTIME_VALUE_I32, .i32 = decl->value.i32};
        break;
    case GIR_VARIABLE_TAG_U32:
        *value = (GirRuntimeValue){.kind = GIR_RUNTIME_VALUE_U32, .u32 = decl->value.u32};
        break;
    case GIR_VARIABLE_TAG_EXTENT_2D: {
        *value =
            (GirRuntimeValue){.kind = GIR_RUNTIME_VALUE_EXTENT_2D, .extent2d = decl->value.extent2d};
    } break;
    case GIR_VARIABLE_TAG_EXTENT_3D: {
        *value =
            (GirRuntimeValue){.kind = GIR_RUNTIME_VALUE_EXTENT_3D, .extent3d = decl->value.extent3d};
    } break;
    case GIR_VARIABLE_TAG_CLEAR_VALUE: {
        *value = (GirRuntimeValue){.kind = GIR_RUNTIME_VALUE_CLEAR, .clear = decl->value.clear};
    } break;
    // TODO: bytes, callbacks, swapchains, acceleration structure builds and query pools
    default: return GIR_ERROR_UNSUPPORTED;
    }

    return GIR_SUCCESS;
}

static GirResult
gir_exec_construct_buffer(GirExec *exec, GirValueId id, const GirConstructBuffer *construct) {
    // TODO: bind resource variables per execution
    if (exec->is_variable[id]) {
        return GIR_ERROR_UNBOUND_VARIABLE;
    }

    GirRuntimeValue *value = &exec->values[id];
    if (construct->is_imported) {
        *value = (GirRuntimeValue){.kind = GIR_RUNTIME_VALUE_BUFFER, .buffer = construct->buffer};

        return GIR_SUCCESS;
    }

    u64 size = 0;
    if (construct->size != GIR_INVALID_VALUE && !gir_exec_u64(exec, construct->size, &size)) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    const GirBufferInfo info = {
        .size = size,
        .usage = construct->usage,
        .location = construct->location,
        .alignment = 1,
        .name = gir_exec_name(exec, construct->name),
    };
    GirBuffer buffer = {.size = size};
    const GirResult result = exec->driver->create_buffer(exec->frame, &info, &buffer);
    if (result != GIR_SUCCESS) {
        return result;
    }

    *value = (GirRuntimeValue){.kind = GIR_RUNTIME_VALUE_BUFFER, .buffer = buffer};

    return GIR_SUCCESS;
}

static GirResult
gir_exec_construct_image(GirExec *exec, GirValueId id, const GirConstructImage *construct) {
    if (exec->is_variable[id]) {
        return GIR_ERROR_UNBOUND_VARIABLE;
    }

    GirExtent3D extent = {0};
    if (construct->extent != GIR_INVALID_VALUE) {
        const GirRuntimeValue *found = gir_exec_value(exec, construct->extent);
        if (found->kind != GIR_RUNTIME_VALUE_EXTENT_3D) {
            return GIR_ERROR_INVALID_PROGRAM;
        }

        extent = found->extent3d;
    }

    GirSubresource range;
    const GIR_BOOL is_range_known =
        gir_exec_u32(exec, construct->base_level, &range.base_level) &&
        gir_exec_u32(exec, construct->level_count, &range.level_count) &&
        gir_exec_u32(exec, construct->base_layer, &range.base_layer) &&
        gir_exec_u32(exec, construct->layer_count, &range.layer_count);
    if (!is_range_known) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    GirImage image = {
        .external = construct->external,
        .extent = extent,
        .format = construct->format,
        .samples = construct->samples,
        .image_type = construct->image_type,
        .view_type = construct->view_type,
        .usage = construct->usage,
        .base_level = range.base_level,
        .level_count = range.level_count,
        .base_layer = range.base_layer,
        .layer_count = range.layer_count,
    };
    if (!construct->is_imported) {
        const GirImageInfo info = {
            .extent = extent,
            .format = construct->format,
            .usage = construct->usage,
            .image_type = construct->image_type,
            .view_type = construct->view_type,
            .flags = construct->flags,
            .mip_levels = range.level_count,
            .array_layers = range.layer_count,
            .samples = construct->samples,
            .location = GIR_MEMORY_LOCATION_GPU_ONLY,
            .view_formats_len = construct->view_formats_len,
            .view_formats = construct->view_formats,
            .is_concurrent = construct->is_concurrent,
            .name = gir_exec_name(exec, construct->name),
        };
        const GirResult result = exec->driver->create_image(exec->frame, &info, &image);
        if (result != GIR_SUCCESS) {
            return result;
        }
    }

    exec->values[id] = (GirRuntimeValue){
        .kind = GIR_RUNTIME_VALUE_IMAGE,
        .image = {
            .image = image,
            .range = range,
            .format = construct->format,
            .view_type = construct->view_type,
        },
    };

    return GIR_SUCCESS;
}

static GirResult
gir_exec_view(GirExec *exec, GirValueId id, const GirView *view) {
    const GirImageView *root = gir_exec_image(exec, view->root);
    if (!root) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    GirImageView result = *root;
    if (!gir_exec_apply_range(root->range, view->range, &result.range)) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    if (view->format != GIR_FORMAT_UNDEFINED) {
        result.format = view->format;
    }

    result.view_type = gir_exec_view_type(root->view_type, result.range, view->view_type);
    exec->values[id] = (GirRuntimeValue){.kind = GIR_RUNTIME_VALUE_IMAGE, .image = result};

    return GIR_SUCCESS;
}

static GirBufferImageCopy
gir_exec_whole_buffer_image_copy(const GirImageView *image) {
    return (GirBufferImageCopy){
        .image_extent = gir_exec_view_extent(image),
        .layer_count = image->range.layer_count,
        .aspect = gir_format_aspect(image->format),
    };
}

static GirImageCopy
gir_exec_whole_image_copy(const GirImageView *src, const GirImageView *dst) {
    const GirExtent3D src_extent = gir_exec_view_extent(src);
    const GirExtent3D dst_extent = gir_exec_view_extent(dst);

    return (GirImageCopy){
        .layer_count = GIR_MIN(src->range.layer_count, dst->range.layer_count),
        .extent = {
            .width = GIR_MIN(src_extent.width, dst_extent.width),
            .height = GIR_MIN(src_extent.height, dst_extent.height),
            .depth = GIR_MIN(src_extent.depth, dst_extent.depth),
        },
    };
}

typedef struct GirExecImagePair GirExecImagePair;
struct GirExecImagePair {
    const GirImageView *src;
    const GirImageView *dst;
    GirImageCopy region;
};

static GIR_BOOL
gir_exec_image_pair(
    const GirExec *exec, GirValueId src, GirValueId dst, GIR_BOOL has_region,
    const GirImageCopy *region, GirExecImagePair *pair
) {
    pair->src = gir_exec_image(exec, src);
    pair->dst = gir_exec_image(exec, dst);
    if (!pair->src || !pair->dst) {
        return false;
    }

    pair->region = has_region ? *region : gir_exec_whole_image_copy(pair->src, pair->dst);

    return true;
}

static GirResult
gir_exec_transfer(GirExec *exec, GirValueId id, const GirIR *ir) {
    GirCommandList list;
    const GirResult result = gir_exec_list(exec, &list);
    if (result != GIR_SUCCESS) {
        return result;
    }

    const GirDriver *driver = exec->driver;
    switch (ir->kind) {
    case GIR_IR_CLEAR: {
        const GirImageView *image = gir_exec_image(exec, ir->clear.attachment);
        const GirRuntimeValue *color = gir_exec_value(exec, ir->clear.color);
        if (!image || color->kind != GIR_RUNTIME_VALUE_CLEAR) {
            return GIR_ERROR_INVALID_PROGRAM;
        }

        driver->cmd_clear_image(exec->frame, list, image, &color->clear);
        gir_exec_forward(exec, id, ir->clear.attachment);
    } break;
    case GIR_IR_BLIT: {
        const GirImageView *src = gir_exec_image(exec, ir->blit.src);
        const GirImageView *dst = gir_exec_image(exec, ir->blit.dst);
        if (!src || !dst) {
            return GIR_ERROR_INVALID_PROGRAM;
        }

        driver->cmd_blit_image(exec->frame, list, src, dst, ir->blit.filter);
        gir_exec_forward(exec, id, ir->blit.dst);
    } break;
    case GIR_IR_COPY_BUFFER_TO_IMAGE: {
        const GirCopyBufferToImage *copy = &ir->copy_buffer_to_image;
        const GirBuffer *buffer = gir_exec_buffer(exec, copy->buffer);
        const GirImageView *image = gir_exec_image(exec, copy->image);
        if (!buffer || !image) {
            return GIR_ERROR_INVALID_PROGRAM;
        }

        const GirBufferImageCopy region =
            copy->has_region ? copy->region : gir_exec_whole_buffer_image_copy(image);
        driver->cmd_copy_buffer_to_image(exec->frame, list, buffer, image, &region);
        gir_exec_forward(exec, id, copy->image);
    } break;
    case GIR_IR_COPY_IMAGE_TO_BUFFER: {
        const GirCopyImageToBuffer *copy = &ir->copy_image_to_buffer;
        const GirImageView *image = gir_exec_image(exec, copy->image);
        const GirBuffer *buffer = gir_exec_buffer(exec, copy->buffer);
        if (!buffer || !image) {
            return GIR_ERROR_INVALID_PROGRAM;
        }

        const GirBufferImageCopy region =
            copy->has_region ? copy->region : gir_exec_whole_buffer_image_copy(image);
        driver->cmd_copy_image_to_buffer(exec->frame, list, image, buffer, &region);
        gir_exec_forward(exec, id, copy->buffer);
    } break;
    case GIR_IR_COPY_BUFFER: {
        const GirBuffer *src = gir_exec_buffer(exec, ir->copy_buffer.src);
        const GirBuffer *dst = gir_exec_buffer(exec, ir->copy_buffer.dst);
        GirBufferCopy region = ir->copy_buffer.region;
        if (!src || !dst || region.src_offset > src->size || region.dst_offset > dst->size) {
            return GIR_ERROR_INVALID_PROGRAM;
        }

        if (region.size == GIR_WHOLE_SIZE) {
            region.size = GIR_MIN(src->size - region.src_offset, dst->size - region.dst_offset);
        }

        if (region.size != 0) {
            driver->cmd_copy_buffer(exec->frame, list, src, dst, &region);
        }

        gir_exec_forward(exec, id, ir->copy_buffer.dst);
    } break;
    case GIR_IR_FILL_BUFFER: {
        const GirFillBuffer *fill = &ir->fill_buffer;
        const GirBuffer *buffer = gir_exec_buffer(exec, fill->buffer);
        if (!buffer || fill->offset > buffer->size) {
            return GIR_ERROR_INVALID_PROGRAM;
        }

        const u64 size =
            fill->size == GIR_WHOLE_SIZE ? (buffer->size - fill->offset) & ~(u64)3 : fill->size;
        if (size != 0) {
            driver->cmd_fill_buffer(exec->frame, list, buffer, fill->offset, size, fill->data);
        }

        gir_exec_forward(exec, id, fill->buffer);
    } break;
    case GIR_IR_UPDATE_BUFFER: {
        const GirUpdateBuffer *update = &ir->update_buffer;
        // TODO: read the bytes of a bound bytes variable
        if (update->source != GIR_INVALID_VALUE) {
            return GIR_ERROR_UNBOUND_VARIABLE;
        }

        const GirBuffer *buffer = gir_exec_buffer(exec, update->buffer);
        if (!buffer || update->offset > buffer->size ||
            update->data_len > buffer->size - update->offset) {
            return GIR_ERROR_INVALID_PROGRAM;
        }

        driver->cmd_update_buffer(
            exec->frame,
            list,
            buffer,
            update->offset,
            update->data,
            update->data_len
        );
        gir_exec_forward(exec, id, update->buffer);
    } break;
    case GIR_IR_COPY_IMAGE: {
        const GirCopyImage *copy = &ir->copy_image;
        GirExecImagePair pair;
        if (!gir_exec_image_pair(exec, copy->src, copy->dst, copy->has_region, &copy->region, &pair)) {
            return GIR_ERROR_INVALID_PROGRAM;
        }

        driver->cmd_copy_image(exec->frame, list, pair.src, pair.dst, &pair.region);
        gir_exec_forward(exec, id, copy->dst);
    } break;
    case GIR_IR_RESOLVE_IMAGE: {
        const GirResolveImage *resolve = &ir->resolve_image;
        GirExecImagePair pair;
        if (!gir_exec_image_pair(
                exec,
                resolve->src,
                resolve->dst,
                resolve->has_region,
                &resolve->region,
                &pair
            )) {
            return GIR_ERROR_INVALID_PROGRAM;
        }

        driver->cmd_resolve_image(exec->frame, list, pair.src, pair.dst, &pair.region);
        gir_exec_forward(exec, id, resolve->dst);
    } break;
    default: GIR_ASSERT(false); break;
    }

    return GIR_SUCCESS;
}

static GirResult
gir_exec_instruction(GirExec *exec, GirValueId id, const GirIR *ir) {
    switch (ir->kind) {
    case GIR_IR_CLEAR:
    case GIR_IR_BLIT:
    case GIR_IR_COPY_BUFFER_TO_IMAGE:
    case GIR_IR_COPY_IMAGE_TO_BUFFER:
    case GIR_IR_COPY_BUFFER:
    case GIR_IR_FILL_BUFFER:
    case GIR_IR_UPDATE_BUFFER:
    case GIR_IR_COPY_IMAGE:
    case GIR_IR_RESOLVE_IMAGE: {
        gir_exec_switch_to(exec, GIR_DOMAIN_GRAPHICS);

        return gir_exec_transfer(exec, id, ir);
    }
    case GIR_IR_TYPE:
    case GIR_IR_SELECTION_MERGE: return GIR_SUCCESS;
    case GIR_IR_CONST: return gir_exec_constant(exec, id, &ir->constant);
    case GIR_IR_VARIABLE: return gir_exec_variable(exec, id, &ir->variable);
    case GIR_IR_ARRAY: {
        exec->values[id] = (GirRuntimeValue){
            .kind = GIR_RUNTIME_VALUE_ARRAY,
            .array = {.elements = ir->array.elements, .len = ir->array.elements_len},
        };

        return GIR_SUCCESS;
    }
    case GIR_IR_INDEX: {
        const GirRuntimeValue *array = gir_exec_value(exec, ir->index.array);
        u32 index;
        if (array->kind != GIR_RUNTIME_VALUE_ARRAY ||
            !gir_exec_u32(exec, ir->index.index, &index) || index >= array->array.len) {
            return GIR_ERROR_INVALID_PROGRAM;
        }

        gir_exec_forward(exec, id, array->array.elements[index]);

        return GIR_SUCCESS;
    }
    case GIR_IR_CONSTRUCT_BUFFER: return gir_exec_construct_buffer(exec, id, &ir->construct_buffer);
    case GIR_IR_CONSTRUCT_IMAGE: return gir_exec_construct_image(exec, id, &ir->construct_image);
    case GIR_IR_VIEW: return gir_exec_view(exec, id, &ir->view);
    case GIR_IR_EXPORT: {
        // TODO: present
        if ((ir->export.dst_domain & GIR_DOMAIN_PRESENT) != 0) {
            return GIR_ERROR_UNSUPPORTED;
        }

        gir_exec_forward(exec, id, ir->export.resource);

        return GIR_SUCCESS;
    }
    case GIR_IR_QUEUE_SYNC: {
        const GirQueueSync *sync = &ir->queue_sync;
        gir_exec_queue_sync(exec, sync->src, sync->dst, sync->dst_access);

        return GIR_SUCCESS;
    }
    // TODO: passes, swapchains, queries and acceleration structures
    default: return GIR_ERROR_UNSUPPORTED;
    }
}

static GIR_BOOL
gir_exec_jump(const GirProgram *program, GirLabelId target, usize *pc) {
    u32 index;
    if (!gir_program_label_index(program, target, &index)) {
        return false;
    }

    *pc = index;

    return true;
}

static GirResult
gir_exec_run(GirExec *exec) {
    const GirProgram *program = exec->program;
    GirLabelId block = GIR_ENTRY_LABEL;
    GirLabelId arrived_from = GIR_ENTRY_LABEL;
    for (usize pc = 0; pc < program->instructions_len;) {
        const GirValueId id = program->instructions[pc];
        const GirIR *ir = gir_program_get(program, id);
        switch (ir->kind) {
        case GIR_IR_BARRIER: {
            const GirDomainFlag domain = ir->barrier.domain;
            const usize start = pc;
            while (pc < program->instructions_len) {
                const GirIR *next = gir_program_get(program, program->instructions[pc]);
                if (next->kind != GIR_IR_BARRIER || next->barrier.domain != domain) {
                    break;
                }

                ++pc;
            }

            gir_exec_switch_to(exec, domain);
            const GirResult result =
                gir_exec_record_barriers(exec, &program->instructions[start], (u32)(pc - start));
            if (result != GIR_SUCCESS) {
                return result;
            }
        }
            continue;
        case GIR_IR_LABEL: block = ir->label.label; break;
        case GIR_IR_BRANCH: {
            if (!gir_exec_jump(program, ir->branch.target, &pc)) {
                return GIR_ERROR_INVALID_PROGRAM;
            }

            arrived_from = block;
        }
            continue;
        case GIR_IR_BRANCH_CONDITIONAL: {
            const GirBranchConditional *branch = &ir->branch_conditional;
            const GirRuntimeValue *condition = gir_exec_value(exec, branch->condition);
            if (condition->kind != GIR_RUNTIME_VALUE_BOOL) {
                return GIR_ERROR_INVALID_PROGRAM;
            }

            const GirLabelId target = condition->flag ? branch->true_label : branch->false_label;
            if (!gir_exec_jump(program, target, &pc)) {
                return GIR_ERROR_INVALID_PROGRAM;
            }

            arrived_from = block;
        }
            continue;
        case GIR_IR_RETURN: return GIR_SUCCESS;
        case GIR_IR_PHI: {
            u32 chosen = 0;
            while (chosen < ir->phi.incoming_len &&
                   ir->phi.incoming[chosen].label != arrived_from) {
                ++chosen;
            }

            if (chosen == ir->phi.incoming_len) {
                return GIR_ERROR_INVALID_PROGRAM;
            }

            gir_exec_forward(exec, id, ir->phi.incoming[chosen].value);
        } break;
        default: {
            const GirResult result = gir_exec_instruction(exec, id, ir);
            if (result != GIR_SUCCESS) {
                return result;
            }
        } break;
        }

        ++pc;
    }

    return GIR_SUCCESS;
}

// async queues first, so graphics is the last to be submitted and the one the join lands on
static void
gir_exec_finish(GirExec *exec) {
    const u32 order[GIR_EXEC_QUEUES] = {1, 2, 0};
    for (u32 i = 0; i < GIR_EXEC_QUEUES; ++i) {
        gir_exec_flush(exec, order[i]);
    }

    GirSubmitWait waits[2];
    u32 waits_len = 0;
    for (u32 i = 1; i < GIR_EXEC_QUEUES; ++i) {
        u32 submit;
        if (gir_exec_last_submit(exec, gir_exec_domains[i], &submit)) {
            waits[waits_len++] = (GirSubmitWait){.submit = submit, .access = GIR_ACCESS_MEMORY_RW};
        }
    }

    if (waits_len == 0) {
        return;
    }

    const GirSubmit join = {
        .domain = GIR_DOMAIN_GRAPHICS,
        .waits_len = waits_len,
        .waits = gir_array_clone(exec->arena, waits, waits_len, sizeof *waits),
    };
    gir_array_push(exec->arena, &exec->submits, join);
}

GirResult
gir_execute(const GirProgram *program, const GirDriver *driver) {
    if (!program || !driver) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    GirExec exec = {
        .arena = ARENA_ALLOC(),
        .program = program,
        .ir = program->ir,
        .driver = driver,
    };
    exec.values = push_array(exec.arena, GirRuntimeValue, program->ir->instructions.len);
    exec.is_variable = push_array(exec.arena, GIR_BOOL, program->ir->instructions.len);
    for (u32 i = 0; i < program->ir->variables.len; ++i) {
        const GirValueId resource = program->ir->variables.data[i].resource;
        if (resource != GIR_INVALID_VALUE) {
            exec.is_variable[resource] = true;
        }
    }

    GirResult result = driver->begin_frame(driver->user, &exec.frame);
    if (result != GIR_SUCCESS) {
        arena_release(exec.arena);

        return result;
    }

    result = gir_exec_run(&exec);
    if (result != GIR_SUCCESS) {
        driver->abort_frame(exec.frame);
        arena_release(exec.arena);

        return result;
    }

    gir_exec_finish(&exec);
    result = driver->submit_frame(exec.frame, exec.submits.data, exec.submits.len);
    arena_release(exec.arena);

    return result;
}
