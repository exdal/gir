#include "compiler/gir_program.h"
#include "exec/gir_recorder.h"
#include "exec/gir_runtime_value.h"
#include "gir/gir_driver.h"
#include "gir/gir_recorder.h"
#include "ir/gir_module.h"

#include <string.h>

#define GIR_EXEC_QUEUES 3

typedef GIR_ARRAY(GirCommandList) GirCommandListArray;
typedef GIR_ARRAY(GirSubmitWait) GirSubmitWaitArray;
typedef GIR_ARRAY(GirAcquireWait) GirAcquireWaitArray;
typedef GIR_ARRAY(GirPresent) GirPresentArray;
typedef GIR_ARRAY(GirSubmit) GirSubmitArray;
typedef GIR_ARRAY(GirRenderingAttachment) GirRenderingAttachmentArray;

typedef struct GirExecCallbackImage GirExecCallbackImage;
struct GirExecCallbackImage {
    GirImageView image;
    GirAccess access;
};

typedef GIR_ARRAY(GirExecCallbackImage) GirExecCallbackImageArray;

typedef struct GirExecAcquire GirExecAcquire;
struct GirExecAcquire {
    GirValueId id;
    GirExternalSwapchain swapchain;
    u32 image_index;
    u64 image;
    GIR_BOOL is_waited;
    GIR_BOOL is_presented;
};

typedef GIR_ARRAY(GirExecAcquire) GirExecAcquireArray;

typedef struct GirExecBound GirExecBound;
struct GirExecBound {
    GirPipelineId pipeline;
    const GirPipelineState *graphics;
    const GirSpecialization *specialization;
    GirPipelineId descriptors;
    GirResolvedViewportArray viewports;
    GirRectArray scissors;
    GirPipelineId push_pipeline;
    u32 push_offset;
    GirByteArray push;
};

typedef struct GirExecQueue GirExecQueue;
struct GirExecQueue {
    GIR_BOOL is_recording;
    GirCommandList list;
    GirCommandListArray lists;
    GirSubmitWaitArray waits;
    GirAcquireWaitArray acquire_waits;
    GirPresentArray presents;
    GirExecBound bound;
};

typedef struct GirExec GirExec;
struct GirExec {
    Arena *arena;
    const GirProgram *program;
    const GirModule *ir;
    const GirDriver *driver;
    GirDriverFrame *frame;
    GirRuntimeValue *values;
    // for each resource construct a variable fills in, that variable
    const GirVariableDecl **resource_variables;
    u32 active;
    GirExecQueue queues[GIR_EXEC_QUEUES];
    GirSubmitArray submits;
    GIR_BOOL is_in_pass;
    GIR_BOOL is_rendering;
    GIR_BOOL is_labeled;
    GirRect2D render_area;
    // sorted by set and binding
    GirDriverDescriptorArray descriptors;
    // the images the open pass declared, for callbacks to look up
    GirExecCallbackImageArray callback_images;
    // in the order they were acquired, which is how a submit names them
    GirExecAcquireArray acquires;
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

static GIR_BOOL
gir_exec_bytes(const GirExec *exec, GirValueId id, const u8 **data, u32 *size) {
    const GirRuntimeValue *value = gir_exec_value(exec, id);
    if (value->kind != GIR_RUNTIME_VALUE_BYTES) {
        return false;
    }

    *data = value->bytes.data;
    *size = value->bytes.size;

    return true;
}

static GIR_BOOL
gir_exec_i32(const GirExec *exec, GirValueId id, i32 *out) {
    const GirRuntimeValue *value = gir_exec_value(exec, id);
    if (value->kind != GIR_RUNTIME_VALUE_I32) {
        return false;
    }

    *out = value->i32;

    return true;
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
    return queue->is_recording || queue->lists.len != 0 || queue->waits.len != 0 ||
           queue->acquire_waits.len != 0 || queue->presents.len != 0;
}

static void
gir_exec_flush(GirExec *exec, u32 index) {
    GirExecQueue *queue = &exec->queues[index];
    if (queue->is_recording) {
        gir_array_push(exec->arena, &queue->lists, queue->list);
        queue->is_recording = false;
    }

    if (!gir_exec_has_pending(queue)) {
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
        .acquire_waits_len = queue->acquire_waits.len,
        .acquire_waits = gir_array_clone(
            exec->arena,
            queue->acquire_waits.data,
            queue->acquire_waits.len,
            sizeof *queue->acquire_waits.data
        ),
        .presents_len = queue->presents.len,
        .presents = gir_array_clone(
            exec->arena,
            queue->presents.data,
            queue->presents.len,
            sizeof *queue->presents.data
        ),
    };
    gir_array_push(exec->arena, &exec->submits, submit);
    queue->lists.len = 0;
    queue->waits.len = 0;
    queue->acquire_waits.len = 0;
    queue->presents.len = 0;
}

static void
gir_exec_forget_bound(GirExecQueue *queue) {
    queue->bound = (GirExecBound){
        .pipeline = GIR_INVALID_PIPELINE,
        .descriptors = GIR_INVALID_PIPELINE,
        .push_pipeline = GIR_INVALID_PIPELINE,
    };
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
        gir_exec_forget_bound(queue);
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

// an acquired image is waited for by the first queue to touch it
static void
gir_exec_wait_acquire(GirExec *exec, u64 image, GirAccess access) {
    for (u32 i = 0; i < exec->acquires.len; ++i) {
        GirExecAcquire *acquire = &exec->acquires.data[i];
        if (acquire->image != image || acquire->is_waited) {
            continue;
        }

        const GirAcquireWait wait = {.acquire = i, .access = access};
        gir_array_push(exec->arena, &gir_exec_queue(exec)->acquire_waits, wait);
        acquire->is_waited = true;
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

            gir_exec_wait_acquire(exec, resource->image.image.external.handle, barrier->dst_access);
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
    case GIR_VARIABLE_TAG_CALLBACK: {
        *value = (GirRuntimeValue){
            .kind = GIR_RUNTIME_VALUE_CALLBACK,
            .callback = {.fn = decl->value.callback.fn, .user = decl->value.callback.user},
        };
    } break;
    case GIR_VARIABLE_TAG_BYTES: {
        if (!decl->is_bound) {
            return GIR_ERROR_UNBOUND_VARIABLE;
        }

        *value = (GirRuntimeValue){
            .kind = GIR_RUNTIME_VALUE_BYTES,
            .bytes = {.data = decl->value.bytes, .size = decl->kind.size},
        };
    } break;
    case GIR_VARIABLE_TAG_SWAPCHAIN: {
        if (!decl->is_bound) {
            return GIR_ERROR_UNBOUND_VARIABLE;
        }

        *value = (GirRuntimeValue){
            .kind = GIR_RUNTIME_VALUE_SWAPCHAIN,
            .swapchain = {
                .external = decl->value.swapchain.external,
                .extent = decl->value.swapchain.extent
            },
        };
    } break;
    case GIR_VARIABLE_TAG_QUERY_POOL: {
        if (!decl->is_bound) {
            return GIR_ERROR_UNBOUND_VARIABLE;
        }

        *value = (GirRuntimeValue){
            .kind = GIR_RUNTIME_VALUE_QUERY_POOL,
            .query_pool = decl->value.query_pool,
        };
    } break;
    case GIR_VARIABLE_TAG_ACCELERATION_STRUCTURE_BUILDS: {
        if (!decl->is_bound) {
            return GIR_ERROR_UNBOUND_VARIABLE;
        }

        *value = (GirRuntimeValue){
            .kind = GIR_RUNTIME_VALUE_ACCELERATION_STRUCTURE_BUILDS,
            .builds = {.data = decl->value.builds.data, .len = decl->value.builds.len},
        };
    } break;
    default: return GIR_ERROR_UNSUPPORTED;
    }

    return GIR_SUCCESS;
}

static GirResult
gir_exec_construct_buffer(GirExec *exec, GirValueId id, const GirConstructBuffer *construct) {
    GirRuntimeValue *value = &exec->values[id];
    const GirVariableDecl *variable = exec->resource_variables[id];
    if (variable) {
        if (!variable->is_bound) {
            return GIR_ERROR_UNBOUND_VARIABLE;
        }

        *value =
            (GirRuntimeValue){.kind = GIR_RUNTIME_VALUE_BUFFER, .buffer = variable->value.buffer};

        return GIR_SUCCESS;
    }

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
gir_exec_bound_image(
    GirExec *exec, GirValueId id, const GirConstructImage *construct,
    const GirVariableDecl *variable
) {
    if (!variable->is_bound) {
        return GIR_ERROR_UNBOUND_VARIABLE;
    }

    const GirImage *image = &variable->value.image;
    const GirSubresource whole = {
        .base_level = image->base_level,
        .level_count = image->level_count,
        .base_layer = image->base_layer,
        .layer_count = image->layer_count,
    };
    GirSubresource relative;
    GirSubresource range;
    const GIR_BOOL is_range_known =
        gir_exec_u32(exec, construct->base_level, &relative.base_level) &&
        gir_exec_u32(exec, construct->level_count, &relative.level_count) &&
        gir_exec_u32(exec, construct->base_layer, &relative.base_layer) &&
        gir_exec_u32(exec, construct->layer_count, &relative.layer_count);
    if (!is_range_known || !gir_exec_apply_range(whole, relative, &range)) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    exec->values[id] = (GirRuntimeValue){
        .kind = GIR_RUNTIME_VALUE_IMAGE,
        .image = {
            .image = *image,
            .range = range,
            .format = image->format,
            .view_type = image->view_type,
        },
    };

    return GIR_SUCCESS;
}

static GirResult
gir_exec_construct_image(GirExec *exec, GirValueId id, const GirConstructImage *construct) {
    const GirVariableDecl *variable = exec->resource_variables[id];
    if (variable) {
        return gir_exec_bound_image(exec, id, construct, variable);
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
gir_exec_copy_buffer(
    GirExec *exec, GirCommandList list, const GirBuffer *src, const GirBuffer *dst,
    GirBufferCopy region
) {
    if (region.src_offset > src->size || region.dst_offset > dst->size) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    if (region.size == GIR_WHOLE_SIZE) {
        region.size = GIR_MIN(src->size - region.src_offset, dst->size - region.dst_offset);
    }

    if (region.size != 0) {
        exec->driver->cmd_copy_buffer(exec->frame, list, src, dst, &region);
    }

    return GIR_SUCCESS;
}

static GirResult
gir_exec_fill_buffer(
    GirExec *exec, GirCommandList list, const GirBuffer *buffer, u64 offset, u64 size, u32 data
) {
    if (offset > buffer->size) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    if (size == GIR_WHOLE_SIZE) {
        size = (buffer->size - offset) & ~(u64)3;
    }

    if (size != 0) {
        exec->driver->cmd_fill_buffer(exec->frame, list, buffer, offset, size, data);
    }

    return GIR_SUCCESS;
}

static GirResult
gir_exec_update_buffer(
    GirExec *exec, GirCommandList list, const GirBuffer *buffer, u64 offset, const void *data,
    u32 size
) {
    if (offset > buffer->size || size > buffer->size - offset) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    exec->driver->cmd_update_buffer(exec->frame, list, buffer, offset, data, size);

    return GIR_SUCCESS;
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
        if (!src || !dst) {
            return GIR_ERROR_INVALID_PROGRAM;
        }

        const GirResult copied = gir_exec_copy_buffer(exec, list, src, dst, ir->copy_buffer.region);
        if (copied != GIR_SUCCESS) {
            return copied;
        }

        gir_exec_forward(exec, id, ir->copy_buffer.dst);
    } break;
    case GIR_IR_FILL_BUFFER: {
        const GirFillBuffer *fill = &ir->fill_buffer;
        const GirBuffer *buffer = gir_exec_buffer(exec, fill->buffer);
        if (!buffer) {
            return GIR_ERROR_INVALID_PROGRAM;
        }

        const GirResult filled =
            gir_exec_fill_buffer(exec, list, buffer, fill->offset, fill->size, fill->data);
        if (filled != GIR_SUCCESS) {
            return filled;
        }

        gir_exec_forward(exec, id, fill->buffer);
    } break;
    case GIR_IR_UPDATE_BUFFER: {
        const GirUpdateBuffer *update = &ir->update_buffer;
        const GirBuffer *buffer = gir_exec_buffer(exec, update->buffer);
        if (!buffer) {
            return GIR_ERROR_INVALID_PROGRAM;
        }

        const u8 *data = update->data;
        u32 data_len = update->data_len;
        if (update->source != GIR_INVALID_VALUE &&
            !gir_exec_bytes(exec, update->source, &data, &data_len)) {
            return GIR_ERROR_INVALID_PROGRAM;
        }

        const GirResult updated =
            gir_exec_update_buffer(exec, list, buffer, update->offset, data, data_len);
        if (updated != GIR_SUCCESS) {
            return updated;
        }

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

static void
gir_exec_elements(GirExec *exec, GirValueId id, GirValueArray *elements) {
    const GirValueId resolved = gir_exec_resolve(exec, id);
    const GirRuntimeValue *value = &exec->values[resolved];
    if (value->kind != GIR_RUNTIME_VALUE_ARRAY) {
        gir_array_push(exec->arena, elements, resolved);

        return;
    }

    for (u32 i = 0; i < value->array.len; ++i) {
        gir_exec_elements(exec, value->array.elements[i], elements);
    }
}

static GirExecBound *
gir_exec_bound(GirExec *exec) {
    return &gir_exec_queue(exec)->bound;
}

static void
gir_exec_open_descriptors(GirExec *exec) {
    exec->descriptors.len = 0;
    gir_exec_bound(exec)->descriptors = GIR_INVALID_PIPELINE;
}

static void
gir_exec_begin_label(GirExec *exec, GirCommandList list, GirValueId name) {
    const char *label = gir_exec_name(exec, name);
    if (!label || !exec->driver->cmd_begin_label) {
        return;
    }

    exec->driver->cmd_begin_label(exec->frame, list, label);
    exec->is_labeled = true;
}

static void
gir_exec_end_pass(GirExec *exec, GirCommandList list) {
    if (exec->is_labeled && exec->driver->cmd_end_label) {
        exec->driver->cmd_end_label(exec->frame, list);
    }

    exec->is_labeled = false;
    exec->is_in_pass = false;
    exec->callback_images.len = 0;
    gir_exec_open_descriptors(exec);
}

static GIR_BOOL
gir_exec_access(const GirExec *exec, GirValueId id, GirAccess *access) {
    const GirRuntimeValue *value = gir_exec_value(exec, id);
    if (value->kind != GIR_RUNTIME_VALUE_ACCESS) {
        return false;
    }

    *access = value->access;

    return true;
}

static GirResult
gir_exec_callback_images(GirExec *exec, const GirAttachment *attachments, u32 attachments_len) {
    exec->callback_images.len = 0;
    GirValueArray elements = {0};
    for (u32 i = 0; i < attachments_len; ++i) {
        GirAccess access;
        if (!gir_exec_access(exec, attachments[i].access, &access)) {
            return GIR_ERROR_INVALID_PROGRAM;
        }

        elements.len = 0;
        gir_exec_elements(exec, attachments[i].resource, &elements);
        for (u32 j = 0; j < elements.len; ++j) {
            const GirImageView *image = gir_exec_image(exec, elements.data[j]);
            if (image) {
                const GirExecCallbackImage entry = {.image = *image, .access = access};
                gir_array_push(exec->arena, &exec->callback_images, entry);
            }
        }
    }

    return GIR_SUCCESS;
}

static GIR_BOOL
gir_exec_attachment(
    const GirExec *exec, const GirBeginRendering *begin, const GirAttachment *attachment,
    GirRenderingAttachment *out
) {
    if (!gir_exec_access(exec, attachment->access, &out->access)) {
        return false;
    }

    const GirAccess loaded = GIR_ACCESS_COLOR_READ | GIR_ACCESS_DEPTH_STENCIL_READ;
    out->load_op = (out->access & loaded) != 0 ? GIR_LOAD_OP_LOAD : GIR_LOAD_OP_DONT_CARE;
    for (u32 i = 0; i < begin->clears_len; ++i) {
        if (begin->clears[i].attachment != attachment->resource) {
            continue;
        }

        const GirRuntimeValue *color = gir_exec_value(exec, begin->clears[i].color);
        if (color->kind != GIR_RUNTIME_VALUE_CLEAR) {
            return false;
        }

        out->load_op = GIR_LOAD_OP_CLEAR;
        out->clear = color->clear;
    }

    return true;
}

static GirRect2D
gir_exec_area_of(const GirImageView *image) {
    const GirExtent3D extent = gir_exec_view_extent(image);

    return (GirRect2D){.width = extent.width, .height = extent.height};
}

static GirResult
gir_exec_begin_rendering(GirExec *exec, GirValueId id, const GirBeginRendering *begin) {
    GirCommandList list;
    GirResult result = gir_exec_list(exec, &list);
    if (result != GIR_SUCCESS) {
        return result;
    }

    gir_exec_begin_label(exec, list, begin->name);
    gir_exec_open_descriptors(exec);
    result = gir_exec_callback_images(exec, begin->attachments, begin->attachments_len);
    if (result != GIR_SUCCESS) {
        return result;
    }

    GirRenderingInfo info = {.layer_count = begin->layer_count, .view_mask = begin->view_mask};
    GirRenderingAttachmentArray colors = {0};
    GirValueArray elements = {0};
    for (u32 i = 0; i < begin->attachments_len; ++i) {
        const GirAttachment *attachment = &begin->attachments[i];
        GirRenderingAttachment template = {0};
        if (!gir_exec_attachment(exec, begin, attachment, &template)) {
            return GIR_ERROR_INVALID_PROGRAM;
        }

        elements.len = 0;
        gir_exec_elements(exec, attachment->resource, &elements);
        if ((template.access & GIR_ACCESS_COLOR_RW) != 0) {
            for (u32 j = 0; j < elements.len; ++j) {
                const GirImageView *image = gir_exec_image(exec, elements.data[j]);
                if (!image) {
                    return GIR_ERROR_INVALID_PROGRAM;
                }

                template.image = *image;
                gir_array_push(exec->arena, &colors, template);
            }
        }

        if (!info.has_depth && (template.access & GIR_ACCESS_DEPTH_STENCIL_RW) != 0 &&
            elements.len != 0) {
            const GirImageView *image = gir_exec_image(exec, elements.data[0]);
            if (!image) {
                return GIR_ERROR_INVALID_PROGRAM;
            }

            template.image = *image;
            info.depth = template;
            info.has_depth = true;
        }
    }

    if (begin->render_area != GIR_INVALID_VALUE) {
        const GirRuntimeValue *area = gir_exec_value(exec, begin->render_area);
        if (area->kind != GIR_RUNTIME_VALUE_EXTENT_2D) {
            return GIR_ERROR_INVALID_PROGRAM;
        }

        info.area = (GirRect2D){.width = area->extent2d.width, .height = area->extent2d.height};
    } else if (colors.len != 0) {
        info.area = gir_exec_area_of(&colors.data[0].image);
    } else if (info.has_depth) {
        info.area = gir_exec_area_of(&info.depth.image);
    } else {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    info.colors_len = colors.len;
    info.colors = colors.data;
    exec->render_area = info.area;
    exec->driver->cmd_begin_rendering(exec->frame, list, &info);
    exec->is_rendering = true;
    if (begin->attachments_len != 0) {
        gir_exec_forward(exec, id, begin->attachments[0].resource);
    }

    return GIR_SUCCESS;
}

static GirResult
gir_exec_begin_compute(GirExec *exec, GirValueId id, const GirBeginCompute *begin) {
    GirCommandList list;
    GirResult result = gir_exec_list(exec, &list);
    if (result != GIR_SUCCESS) {
        return result;
    }

    gir_exec_begin_label(exec, list, begin->name);
    gir_exec_open_descriptors(exec);
    result = gir_exec_callback_images(exec, begin->attachments, begin->attachments_len);
    if (result != GIR_SUCCESS) {
        return result;
    }
    if (begin->attachments_len != 0) {
        gir_exec_forward(exec, id, begin->attachments[0].resource);
    }

    return GIR_SUCCESS;
}

static void
gir_exec_put_descriptor(
    Arena *arena, GirDriverDescriptorArray *descriptors, const GirDriverDescriptor *descriptor
) {
    u32 at = 0;
    while (at < descriptors->len && (descriptors->data[at].set < descriptor->set ||
                                     (descriptors->data[at].set == descriptor->set &&
                                      descriptors->data[at].binding < descriptor->binding))) {
        ++at;
    }

    const GIR_BOOL is_replaced = at < descriptors->len &&
                                 descriptors->data[at].set == descriptor->set &&
                                 descriptors->data[at].binding == descriptor->binding;
    if (!is_replaced) {
        gir_array_reserve(arena, descriptors, descriptors->len + 1);
        memmove(
            &descriptors->data[at + 1],
            &descriptors->data[at],
            (descriptors->len - at) * sizeof *descriptors->data
        );
        ++descriptors->len;
    }

    descriptors->data[at] = *descriptor;
}

static GirResult
gir_exec_write_descriptor(GirExec *exec, GirValueId id, const GirWriteDescriptor *write) {
    const GirDescriptor *descriptor = &write->descriptor;
    GirDriverDescriptor written = {
        .set = write->set,
        .binding = write->binding,
        .offset = descriptor->offset,
        .range = descriptor->range,
        .sampler = descriptor->sampler,
        .buffer_view = descriptor->view,
        .acceleration_structure = descriptor->acceleration_structure,
    };
    if (!gir_program_write_type(exec->program, id, &written.type) ||
        !gir_program_write_access(exec->program, id, &written.access)) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    GirValueId resource;
    if (gir_descriptor_image_value(descriptor, &resource)) {
        const GirImageView *image = gir_exec_image(exec, resource);
        if (!image) {
            return GIR_ERROR_INVALID_PROGRAM;
        }

        written.image = *image;
    }

    if (gir_descriptor_buffer_value(descriptor, &resource) && resource != GIR_INVALID_VALUE) {
        const GirBuffer *buffer = gir_exec_buffer(exec, resource);
        if (!buffer) {
            return GIR_ERROR_INVALID_PROGRAM;
        }

        written.buffer = *buffer;
    }

    gir_exec_put_descriptor(exec->arena, &exec->descriptors, &written);
    gir_exec_bound(exec)->descriptors = GIR_INVALID_PIPELINE;
    gir_exec_forward(exec, id, write->pass);

    return GIR_SUCCESS;
}

static GirResult
gir_exec_bind_descriptors(GirExec *exec, GirCommandList list, GirPipelineId pipeline) {
    GirExecBound *bound = gir_exec_bound(exec);
    if (exec->descriptors.len == 0 || bound->descriptors == pipeline) {
        return GIR_SUCCESS;
    }

    const GirResult result = exec->driver->cmd_set_descriptors(
        exec->frame,
        list,
        pipeline,
        exec->descriptors.data,
        exec->descriptors.len
    );
    if (result != GIR_SUCCESS) {
        return result;
    }

    bound->descriptors = pipeline;

    return GIR_SUCCESS;
}

static GirResult
gir_exec_push_constants(
    GirExec *exec, GirCommandList list, GirPipelineId pipeline, const GirPushConstants *push
) {
    const u32 size = push->data.len;
    if (size == 0) {
        return GIR_SUCCESS;
    }

    u8 *bytes = push_array_no_zero(exec->arena, u8, size);
    memcpy(bytes, push->data.data, size);
    for (u32 i = 0; i < push->variables.len; ++i) {
        const GirPushVariable *variable = &push->variables.data[i];
        const u8 *data;
        u32 data_len;
        if (!gir_exec_bytes(exec, variable->source, &data, &data_len) ||
            variable->size > data_len || variable->offset < push->offset ||
            variable->offset - push->offset + variable->size > size) {
            return GIR_ERROR_INVALID_PROGRAM;
        }

        memcpy(bytes + (variable->offset - push->offset), data, variable->size);
    }

    for (u32 i = 0; i < push->addresses.len; ++i) {
        const GirPushAddress *address = &push->addresses.data[i];
        const GirBuffer *buffer = gir_exec_buffer(exec, address->buffer);
        if (!buffer || address->offset < push->offset ||
            address->offset - push->offset + GIR_ADDRESS_SIZE > size) {
            return GIR_ERROR_INVALID_PROGRAM;
        }

        const u64 device_address = exec->driver->buffer_address(exec->frame, buffer);
        memcpy(bytes + (address->offset - push->offset), &device_address, GIR_ADDRESS_SIZE);
    }

    GirExecBound *bound = gir_exec_bound(exec);
    const GIR_BOOL is_pushed = bound->push_pipeline == pipeline &&
                               bound->push_offset == push->offset && bound->push.len == size &&
                               memcmp(bound->push.data, bytes, size) == 0;
    if (is_pushed) {
        return GIR_SUCCESS;
    }

    exec->driver->cmd_push_constants(exec->frame, list, pipeline, push->offset, bytes, size);
    bound->push_pipeline = pipeline;
    bound->push_offset = push->offset;
    bound->push = (GirByteArray){.data = bytes, .len = size, .cap = size};

    return GIR_SUCCESS;
}

static void
gir_exec_dynamic_state(GirExec *exec, GirCommandList list, const GirDynamicValues *dynamic) {
    GirExecBound *bound = gir_exec_bound(exec);
    const u32 viewports_len = dynamic->viewports.len;
    if (viewports_len != 0) {
        GirResolvedViewport *viewports =
            push_array_no_zero(exec->arena, GirResolvedViewport, viewports_len);
        GIR_BOOL is_same = bound->viewports.len == viewports_len;
        for (u32 i = 0; i < viewports_len; ++i) {
            viewports[i] = gir_viewport_resolve(&dynamic->viewports.data[i], exec->render_area);
            is_same =
                is_same && gir_resolved_viewport_equal(&viewports[i], &bound->viewports.data[i]);
        }

        if (!is_same) {
            exec->driver->cmd_set_viewports(exec->frame, list, 0, viewports, viewports_len);
            bound->viewports = (GirResolvedViewportArray){viewports, viewports_len, viewports_len};
        }
    }

    const u32 scissors_len = dynamic->scissors.len;
    if (scissors_len != 0) {
        GirRect2D *scissors = push_array_no_zero(exec->arena, GirRect2D, scissors_len);
        GIR_BOOL is_same = bound->scissors.len == scissors_len;
        for (u32 i = 0; i < scissors_len; ++i) {
            scissors[i] = gir_rect2d_resolve(dynamic->scissors.data[i], exec->render_area);
            is_same =
                is_same && memcmp(&scissors[i], &bound->scissors.data[i], sizeof *scissors) == 0;
        }

        if (!is_same) {
            exec->driver->cmd_set_scissors(exec->frame, list, 0, scissors, scissors_len);
            bound->scissors = (GirRectArray){scissors, scissors_len, scissors_len};
        }
    }
}

static GirGraphicsPipelineState
gir_exec_graphics_state(GirPipelineId pipeline, const GirPipelineState *state) {
    return (GirGraphicsPipelineState){
        .pipeline = pipeline,
        .color_formats_len = state->rendering.color_formats.len,
        .color_formats = state->rendering.color_formats.data,
        .depth_format = state->rendering.depth_format,
        .stencil_format = state->rendering.stencil_format,
        .samples = state->rendering.samples,
        .view_mask = state->rendering.view_mask,
        .topology = state->topology,
        .patch_control_points = state->patch_control_points,
        .rasterization = state->rasterization,
        .blend_len = state->blend.len,
        .blend = state->blend.data,
        .depth = state->depth,
        .stencil = state->stencil,
        .viewport_count = state->viewport_count,
        .viewports_len = state->viewports.len,
        .viewports = state->viewports.data,
        .scissors_len = state->scissors.len,
        .scissors = state->scissors.data,
        .dynamic = state->dynamic,
        .specialization_len = state->specialization.values.len,
        .specialization = state->specialization.values.data,
    };
}

static GirResult
gir_exec_prepare_draw(
    GirExec *exec, const GirDrawContext *context, GIR_BOOL is_binding_descriptors,
    GirCommandList *list
) {
    GirResult result = gir_exec_list(exec, list);
    if (result != GIR_SUCCESS) {
        return result;
    }

    GirExecBound *bound = gir_exec_bound(exec);
    const GIR_BOOL is_bound = bound->pipeline == context->pipeline && bound->graphics &&
                              gir_pipeline_state_equal(bound->graphics, &context->state);
    if (!is_bound) {
        const GirGraphicsPipelineState state =
            gir_exec_graphics_state(context->pipeline, &context->state);
        result = exec->driver->cmd_bind_graphics_pipeline(exec->frame, *list, &state);
        if (result != GIR_SUCCESS) {
            return result;
        }

        bound->pipeline = context->pipeline;
        bound->graphics = &context->state;
        bound->specialization = GIR_NULLPTR;
    }

    if (is_binding_descriptors) {
        result = gir_exec_bind_descriptors(exec, *list, context->pipeline);
        if (result != GIR_SUCCESS) {
            return result;
        }
    }

    gir_exec_dynamic_state(exec, *list, &context->dynamic);

    return gir_exec_push_constants(exec, *list, context->pipeline, &context->dynamic.push_constants);
}

static GirResult
gir_exec_prepare_dispatch(
    GirExec *exec, GirPipelineId pipeline, const GirSpecialization *specialization,
    const GirPushConstants *push, GIR_BOOL is_binding_descriptors, GirCommandList *list
) {
    GirResult result = gir_exec_list(exec, list);
    if (result != GIR_SUCCESS) {
        return result;
    }

    GirExecBound *bound = gir_exec_bound(exec);
    const GIR_BOOL is_bound = bound->pipeline == pipeline && bound->specialization &&
                              gir_specialization_equal(bound->specialization, specialization);
    if (!is_bound) {
        result = exec->driver->cmd_bind_pipeline(
            exec->frame,
            *list,
            pipeline,
            specialization->values.data,
            specialization->values.len
        );
        if (result != GIR_SUCCESS) {
            return result;
        }

        bound->pipeline = pipeline;
        bound->graphics = GIR_NULLPTR;
        bound->specialization = specialization;
    }

    if (is_binding_descriptors) {
        result = gir_exec_bind_descriptors(exec, *list, pipeline);
        if (result != GIR_SUCCESS) {
            return result;
        }
    }

    return gir_exec_push_constants(exec, *list, pipeline, push);
}

static GIR_BOOL
gir_exec_indirect(
    const GirExec *exec, GirValueId buffer, u64 offset, u32 stride, const GirDrawCount *count,
    GirIndirectDraw *draw
) {
    const GirBuffer *commands = gir_exec_buffer(exec, buffer);
    if (!commands || offset > commands->size) {
        return false;
    }

    *draw = (GirIndirectDraw){.buffer = *commands, .offset = offset, .stride = stride};
    GirValueId count_buffer;
    if (!gir_draw_count_buffer(count, &count_buffer)) {
        return gir_exec_u32(exec, count->fixed, &draw->count);
    }

    const GirBuffer *counts = gir_exec_buffer(exec, count_buffer);
    if (!counts || count->offset > counts->size) {
        return false;
    }

    draw->has_count_buffer = true;
    draw->count_buffer = *counts;
    draw->count_offset = count->offset;

    return gir_exec_u32(exec, count->max, &draw->max_count);
}

static GIR_BOOL
gir_exec_u32x3(const GirExec *exec, GirValueId x, GirValueId y, GirValueId z, u32 out[3]) {
    return gir_exec_u32(exec, x, &out[0]) && gir_exec_u32(exec, y, &out[1]) &&
           gir_exec_u32(exec, z, &out[2]);
}

static GirResult
gir_exec_draw(GirExec *exec, GirValueId id, const GirIR *ir) {
    const GirDriver *driver = exec->driver;
    GirCommandList list;
    switch (ir->kind) {
    case GIR_IR_DRAW: {
        const GirDraw *draw = &ir->draw;
        const GirResult result = gir_exec_prepare_draw(exec, &draw->context, true, &list);
        if (result != GIR_SUCCESS) {
            return result;
        }

        u32 counts[4];
        if (!gir_exec_u32x3(
                exec,
                draw->vertex_count,
                draw->instance_count,
                draw->first_vertex,
                counts
            ) ||
            !gir_exec_u32(exec, draw->first_instance, &counts[3])) {
            return GIR_ERROR_INVALID_PROGRAM;
        }

        driver->cmd_draw(exec->frame, list, counts[0], counts[1], counts[2], counts[3]);
        gir_exec_forward(exec, id, draw->pass);
    } break;
    case GIR_IR_DRAW_INDEXED: {
        const GirDrawIndexed *draw = &ir->draw_indexed;
        const GirResult result = gir_exec_prepare_draw(exec, &draw->context, true, &list);
        if (result != GIR_SUCCESS) {
            return result;
        }

        u32 counts[4];
        i32 vertex_offset;
        if (!gir_exec_u32x3(
                exec,
                draw->index_count,
                draw->instance_count,
                draw->first_index,
                counts
            ) ||
            !gir_exec_u32(exec, draw->first_instance, &counts[3]) ||
            !gir_exec_i32(exec, draw->vertex_offset, &vertex_offset)) {
            return GIR_ERROR_INVALID_PROGRAM;
        }

        driver->cmd_draw_indexed(
            exec->frame,
            list,
            counts[0],
            counts[1],
            counts[2],
            vertex_offset,
            counts[3]
        );
        gir_exec_forward(exec, id, draw->pass);
    } break;
    case GIR_IR_DRAW_INDIRECT: {
        const GirDrawIndirect *draw = &ir->draw_indirect;
        const GirResult result = gir_exec_prepare_draw(exec, &draw->context, true, &list);
        if (result != GIR_SUCCESS) {
            return result;
        }

        GirIndirectDraw indirect;
        if (!gir_exec_indirect(
                exec,
                draw->buffer,
                draw->offset,
                draw->stride,
                &draw->count,
                &indirect
            )) {
            return GIR_ERROR_INVALID_PROGRAM;
        }

        driver->cmd_draw_indirect(exec->frame, list, draw->is_indexed, &indirect);
        gir_exec_forward(exec, id, draw->pass);
    } break;
    case GIR_IR_DRAW_MESH_TASKS: {
        const GirDrawMeshTasks *draw = &ir->draw_mesh_tasks;
        const GirResult result = gir_exec_prepare_draw(exec, &draw->context, true, &list);
        if (result != GIR_SUCCESS) {
            return result;
        }

        u32 groups[3];
        if (!gir_exec_u32x3(exec, draw->x, draw->y, draw->z, groups)) {
            return GIR_ERROR_INVALID_PROGRAM;
        }

        driver->cmd_draw_mesh_tasks(exec->frame, list, groups[0], groups[1], groups[2]);
        gir_exec_forward(exec, id, draw->pass);
    } break;
    case GIR_IR_DRAW_MESH_TASKS_INDIRECT: {
        const GirDrawMeshTasksIndirect *draw = &ir->draw_mesh_tasks_indirect;
        const GirResult result = gir_exec_prepare_draw(exec, &draw->context, true, &list);
        if (result != GIR_SUCCESS) {
            return result;
        }

        GirIndirectDraw indirect;
        if (!gir_exec_indirect(
                exec,
                draw->buffer,
                draw->offset,
                draw->stride,
                &draw->count,
                &indirect
            )) {
            return GIR_ERROR_INVALID_PROGRAM;
        }

        driver->cmd_draw_mesh_tasks_indirect(exec->frame, list, &indirect);
        gir_exec_forward(exec, id, draw->pass);
    } break;
    default: GIR_ASSERT(false); break;
    }

    return GIR_SUCCESS;
}

static GirResult
gir_exec_dispatch(GirExec *exec, GirValueId id, const GirDispatch *dispatch) {
    GirCommandList list;
    const GirResult result = gir_exec_prepare_dispatch(
        exec,
        dispatch->pipeline,
        &dispatch->specialization,
        &dispatch->push_constants,
        true,
        &list
    );
    if (result != GIR_SUCCESS) {
        return result;
    }

    gir_exec_forward(exec, id, dispatch->pass);

    const GirDispatchSize *size = &dispatch->size;
    u32 counts[3];
    GIR_BOOL is_groups = false;
    switch (size->kind) {
    case GIR_DISPATCH_SIZE_GROUPS: {
        if (!gir_exec_u32x3(exec, size->x, size->y, size->z, counts)) {
            return GIR_ERROR_INVALID_PROGRAM;
        }

        is_groups = true;
    } break;
    case GIR_DISPATCH_SIZE_INVOCATIONS: {
        if (!gir_exec_u32x3(exec, size->x, size->y, size->z, counts)) {
            return GIR_ERROR_INVALID_PROGRAM;
        }
    } break;
    case GIR_DISPATCH_SIZE_INVOCATIONS_PER_PIXEL: {
        const GirImageView *image = gir_exec_image(exec, size->resource);
        if (!image) {
            return GIR_ERROR_INVALID_PROGRAM;
        }

        const GirExtent3D extent = gir_exec_view_extent(image);
        counts[0] = gir_scaled(extent.width, size->scale[0]);
        counts[1] = gir_scaled(extent.height, size->scale[1]);
        counts[2] = gir_scaled(extent.depth, size->scale[2]);
    } break;
    case GIR_DISPATCH_SIZE_INVOCATIONS_PER_ELEMENT: {
        const GirBuffer *buffer = gir_exec_buffer(exec, size->resource);
        if (!buffer) {
            return GIR_ERROR_INVALID_PROGRAM;
        }

        counts[0] = gir_scaled(buffer->size / GIR_MAX(size->element_size, 1), size->scale[0]);
        counts[1] = 1;
        counts[2] = 1;
    } break;
    case GIR_DISPATCH_SIZE_INDIRECT: {
        const GirBuffer *buffer = gir_exec_buffer(exec, size->resource);
        if (!buffer || size->offset > buffer->size) {
            return GIR_ERROR_INVALID_PROGRAM;
        }

        exec->driver->cmd_dispatch_indirect(exec->frame, list, buffer, size->offset);

        return GIR_SUCCESS;
    }
    }

    if (!is_groups) {
        const GirSpecialization *specialization = &dispatch->specialization;
        u32 local[3] = {1, 1, 1};
        exec->driver->local_size(
            exec->frame,
            dispatch->pipeline,
            specialization->values.data,
            specialization->values.len,
            local
        );
        for (u32 axis = 0; axis < 3; ++axis) {
            const u32 width = GIR_MAX(local[axis], 1);
            counts[axis] = (u32)(((u64)counts[axis] + width - 1) / width);
        }
    }

    if (counts[0] != 0 && counts[1] != 0 && counts[2] != 0) {
        exec->driver->cmd_dispatch(exec->frame, list, counts[0], counts[1], counts[2]);
    }

    return GIR_SUCCESS;
}

static GirResult
gir_exec_trace_rays(GirExec *exec, GirValueId id, const GirTraceRays *trace) {
    GirCommandList list;
    const GirResult result = gir_exec_prepare_dispatch(
        exec,
        trace->pipeline,
        &trace->specialization,
        &trace->push_constants,
        true,
        &list
    );
    if (result != GIR_SUCCESS) {
        return result;
    }

    u32 size[3];
    if (!gir_exec_u32x3(exec, trace->width, trace->height, trace->depth, size)) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    exec->driver->cmd_trace_rays(exec->frame, list, size[0], size[1], size[2]);
    gir_exec_forward(exec, id, trace->pass);

    return GIR_SUCCESS;
}

static GirResult
gir_exec_bind_vertex_buffers(GirExec *exec, GirValueId id, const GirBindVertexBuffers *bind) {
    const GirRuntimeValue *buffers = gir_exec_value(exec, bind->buffers);
    const GirRuntimeValue *offsets = gir_exec_value(exec, bind->offsets);
    if (buffers->kind != GIR_RUNTIME_VALUE_ARRAY || offsets->kind != GIR_RUNTIME_VALUE_ARRAY ||
        buffers->array.len != offsets->array.len) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    const u32 len = buffers->array.len;
    GirBuffer *bound = push_array_no_zero(exec->arena, GirBuffer, len);
    u64 *bound_offsets = push_array_no_zero(exec->arena, u64, len);
    for (u32 i = 0; i < len; ++i) {
        const GirBuffer *buffer = gir_exec_buffer(exec, buffers->array.elements[i]);
        if (!buffer || !gir_exec_u64(exec, offsets->array.elements[i], &bound_offsets[i]) ||
            bound_offsets[i] > buffer->size) {
            return GIR_ERROR_INVALID_PROGRAM;
        }

        bound[i] = *buffer;
    }

    GirCommandList list;
    const GirResult result = gir_exec_list(exec, &list);
    if (result != GIR_SUCCESS) {
        return result;
    }

    exec->driver
        ->cmd_bind_vertex_buffers(exec->frame, list, bind->first_binding, bound, bound_offsets, len);
    gir_exec_forward(exec, id, bind->pass);

    return GIR_SUCCESS;
}

static GirResult
gir_exec_bind_index_buffer(GirExec *exec, GirValueId id, const GirBindIndexBuffer *bind) {
    const GirBuffer *buffer = gir_exec_buffer(exec, bind->buffer);
    if (!buffer || bind->offset > buffer->size) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    GirCommandList list;
    const GirResult result = gir_exec_list(exec, &list);
    if (result != GIR_SUCCESS) {
        return result;
    }

    exec->driver->cmd_bind_index_buffer(exec->frame, list, buffer, bind->offset, bind->index_type);
    gir_exec_forward(exec, id, bind->pass);

    return GIR_SUCCESS;
}

static GirResult
gir_exec_end_rendering(GirExec *exec, GirValueId id, const GirEndRendering *end) {
    GirCommandList list;
    const GirResult result = gir_exec_list(exec, &list);
    if (result != GIR_SUCCESS) {
        return result;
    }

    exec->driver->cmd_end_rendering(exec->frame, list);
    exec->is_rendering = false;
    gir_exec_end_pass(exec, list);
    gir_exec_forward(exec, id, end->pass);

    return GIR_SUCCESS;
}

static GirResult
gir_exec_end_compute(GirExec *exec, GirValueId id, const GirEndCompute *end) {
    GirCommandList list;
    const GirResult result = gir_exec_list(exec, &list);
    if (result != GIR_SUCCESS) {
        return result;
    }

    gir_exec_end_pass(exec, list);
    gir_exec_forward(exec, id, end->pass);

    return GIR_SUCCESS;
}

static GirResult
gir_exec_call_opaque(GirExec *exec, GirValueId id, const GirCallOpaque *call) {
    const GirRuntimeValue *body = gir_exec_value(exec, call->body);
    if (body->kind != GIR_RUNTIME_VALUE_CALLBACK) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    // the callback binds its own descriptors, it can add to them or skip the work altogether
    const GirDrawContext *context = &call->context;
    GirCommandList list;
    GirResult result;
    if (context->pipeline == GIR_INVALID_PIPELINE) {
        result = gir_exec_list(exec, &list);
    } else if (exec->is_rendering) {
        result = gir_exec_prepare_draw(exec, context, false, &list);
    } else {
        result = gir_exec_prepare_dispatch(
            exec,
            context->pipeline,
            &context->state.specialization,
            &context->dynamic.push_constants,
            false,
            &list
        );
    }

    if (result != GIR_SUCCESS) {
        return result;
    }

    GirRecorder recorder = {
        .exec = exec,
        .list = list,
        .pipeline = context->pipeline,
    };
    gir_array_copy(exec->arena, &recorder.descriptors, &exec->descriptors);
    if (body->callback.fn) {
        body->callback.fn(body->callback.user, &recorder);
    }

    // whatever the callback recorded replaced what was bound
    gir_exec_forget_bound(gir_exec_queue(exec));
    gir_exec_forward(exec, id, call->pass);

    return recorder.result;
}

static GIR_BOOL
gir_recorder_is_ok(const GirRecorder *recorder) {
    return recorder->result == GIR_SUCCESS;
}

static void
gir_recorder_fail(GirRecorder *recorder, GirResult result) {
    if (recorder->result == GIR_SUCCESS) {
        recorder->result = result;
    }
}

GirDriverFrame *
gir_recorder_frame(const GirRecorder *recorder) {
    return recorder->exec->frame;
}

GirCommandList
gir_recorder_command_list(const GirRecorder *recorder) {
    return recorder->list;
}

GirRect2D
gir_recorder_render_area(const GirRecorder *recorder) {
    return recorder->exec->render_area;
}

GIR_BOOL
gir_recorder_buffer(const GirRecorder *recorder, GirValueId id, GirBuffer *buffer) {
    if (id >= recorder->exec->ir->instructions.len) {
        return false;
    }

    const GirBuffer *found = gir_exec_buffer(recorder->exec, id);
    if (!found) {
        return false;
    }

    *buffer = *found;

    return true;
}

static GIR_BOOL
gir_exec_ranges_overlap(GirSubresource a, GirSubresource b) {
    return (u64)a.base_level + a.level_count > b.base_level &&
           (u64)b.base_level + b.level_count > a.base_level &&
           (u64)a.base_layer + a.layer_count > b.base_layer &&
           (u64)b.base_layer + b.layer_count > a.base_layer;
}

GIR_BOOL
gir_recorder_image(
    const GirRecorder *recorder, GirValueId id, GirImageView *image, GirAccess *access
) {
    const GirExec *exec = recorder->exec;
    if (id >= exec->ir->instructions.len) {
        return false;
    }

    const GirImageView *found = gir_exec_image(exec, id);
    if (!found) {
        return false;
    }

    *image = *found;
    if (access) {
        *access = GIR_ACCESS_EMPTY;
        for (u32 i = 0; i < exec->callback_images.len; ++i) {
            const GirExecCallbackImage *declared = &exec->callback_images.data[i];
            if (declared->image.image.external.handle == found->image.external.handle &&
                gir_exec_ranges_overlap(declared->image.range, found->range)) {
                *access |= declared->access;
            }
        }
    }

    return true;
}

void
gir_recorder_set_viewport(GirRecorder *recorder, u32 index, const GirViewport *viewport) {
    if (!gir_recorder_is_ok(recorder)) {
        return;
    }

    GirExec *exec = recorder->exec;
    const GirResolvedViewport resolved = gir_viewport_resolve(viewport, exec->render_area);
    exec->driver->cmd_set_viewports(exec->frame, recorder->list, index, &resolved, 1);
}

void
gir_recorder_set_scissor(GirRecorder *recorder, u32 index, const GirRect2DSpec *rect) {
    if (!gir_recorder_is_ok(recorder)) {
        return;
    }

    GirExec *exec = recorder->exec;
    const GirRect2D resolved = gir_rect2d_resolve(*rect, exec->render_area);
    exec->driver->cmd_set_scissors(exec->frame, recorder->list, index, &resolved, 1);
}

void
gir_recorder_push_constant_bytes(GirRecorder *recorder, u32 offset, const void *data, u32 size) {
    if (!gir_recorder_is_ok(recorder)) {
        return;
    }

    if (recorder->pipeline == GIR_INVALID_PIPELINE) {
        gir_recorder_fail(recorder, GIR_ERROR_INVALID_PROGRAM);
        return;
    }

    GirExec *exec = recorder->exec;
    exec->driver
        ->cmd_push_constants(exec->frame, recorder->list, recorder->pipeline, offset, data, size);
}

static GIR_BOOL
gir_recorder_fits(GirDescriptorType type, GirDescriptorKind kind) {
    switch (type) {
    case GIR_DESCRIPTOR_TYPE_SAMPLER: return kind == GIR_DESCRIPTOR_KIND_SAMPLER;
    case GIR_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
        return kind == GIR_DESCRIPTOR_KIND_COMBINED_IMAGE_SAMPLER;
    case GIR_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
    case GIR_DESCRIPTOR_TYPE_STORAGE_IMAGE:
    case GIR_DESCRIPTOR_TYPE_INPUT_ATTACHMENT: return kind == GIR_DESCRIPTOR_KIND_IMAGE;
    case GIR_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
    case GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER: return kind == GIR_DESCRIPTOR_KIND_BUFFER;
    default: return false;
    }
}

// the pipeline's reflection says what the binding is and how it is touched
static void
gir_recorder_write(GirRecorder *recorder, GirDescriptorKind kind, GirDriverDescriptor *descriptor) {
    if (!gir_recorder_is_ok(recorder)) {
        return;
    }

    const GirExec *exec = recorder->exec;
    u32 bindings_len = 0;
    const GirDescriptorBinding *bindings =
        gir_pipeline_bindings_get(&exec->program->pipelines, recorder->pipeline, &bindings_len);
    for (u32 i = 0; bindings && i < bindings_len; ++i) {
        const GirDescriptorBinding *binding = &bindings[i];
        if (binding->set != descriptor->set || binding->binding != descriptor->binding) {
            continue;
        }

        if (!gir_recorder_fits(binding->type, kind)) {
            break;
        }

        descriptor->type = binding->type;
        descriptor->access = binding->access;
        gir_exec_put_descriptor(exec->arena, &recorder->descriptors, descriptor);

        return;
    }

    gir_recorder_fail(recorder, GIR_ERROR_INVALID_PROGRAM);
}

void
gir_recorder_bind_image(GirRecorder *recorder, u32 set, u32 binding, const GirImageView *image) {
    GirDriverDescriptor descriptor = {.set = set, .binding = binding, .image = *image};
    gir_recorder_write(recorder, GIR_DESCRIPTOR_KIND_IMAGE, &descriptor);
}

void
gir_recorder_bind_texture(
    GirRecorder *recorder, u32 set, u32 binding, const GirImageView *image,
    const GirExternalSampler *sampler
) {
    GirDriverDescriptor descriptor = {
        .set = set,
        .binding = binding,
        .image = *image,
        .sampler = *sampler,
    };
    gir_recorder_write(recorder, GIR_DESCRIPTOR_KIND_COMBINED_IMAGE_SAMPLER, &descriptor);
}

void
gir_recorder_bind_sampler(
    GirRecorder *recorder, u32 set, u32 binding, const GirExternalSampler *sampler
) {
    GirDriverDescriptor descriptor = {.set = set, .binding = binding, .sampler = *sampler};
    gir_recorder_write(recorder, GIR_DESCRIPTOR_KIND_SAMPLER, &descriptor);
}

void
gir_recorder_bind_buffer(
    GirRecorder *recorder, u32 set, u32 binding, const GirBuffer *buffer, u64 offset, u64 range
) {
    if (offset > buffer->size) {
        gir_recorder_fail(recorder, GIR_ERROR_INVALID_PROGRAM);
        return;
    }

    GirDriverDescriptor descriptor = {
        .set = set,
        .binding = binding,
        .buffer = *buffer,
        .offset = offset,
        .range = range,
    };
    gir_recorder_write(recorder, GIR_DESCRIPTOR_KIND_BUFFER, &descriptor);
}

void
gir_recorder_bind_vertex_buffer(
    GirRecorder *recorder, u32 binding, const GirBuffer *buffer, u64 offset
) {
    if (!gir_recorder_is_ok(recorder)) {
        return;
    }

    if (offset > buffer->size) {
        gir_recorder_fail(recorder, GIR_ERROR_INVALID_PROGRAM);
        return;
    }

    GirExec *exec = recorder->exec;
    exec->driver->cmd_bind_vertex_buffers(exec->frame, recorder->list, binding, buffer, &offset, 1);
}

void
gir_recorder_bind_index_buffer(
    GirRecorder *recorder, const GirBuffer *buffer, GirIndexType index_type, u64 offset
) {
    if (!gir_recorder_is_ok(recorder)) {
        return;
    }

    if (offset > buffer->size) {
        gir_recorder_fail(recorder, GIR_ERROR_INVALID_PROGRAM);
        return;
    }

    GirExec *exec = recorder->exec;
    exec->driver->cmd_bind_index_buffer(exec->frame, recorder->list, buffer, offset, index_type);
}

// consecutive transfers in one callback are not ordered against each other by the pass, so each
// waits for the ones before it
static GIR_BOOL
gir_recorder_transfer(GirRecorder *recorder) {
    if (!gir_recorder_is_ok(recorder)) {
        return false;
    }

    GirExec *exec = recorder->exec;
    if (exec->is_rendering) {
        gir_recorder_fail(recorder, GIR_ERROR_INVALID_PROGRAM);
        return false;
    }

    if (recorder->has_transferred) {
        const GirDriverBarrier barrier = {
            .target = GIR_BARRIER_TARGET_MEMORY,
            .src_access = GIR_ACCESS_TRANSFER_RW,
            .dst_access = GIR_ACCESS_TRANSFER_RW,
        };
        exec->driver->cmd_barriers(exec->frame, recorder->list, &barrier, 1);
    }

    recorder->has_transferred = true;

    return true;
}

void
gir_recorder_copy_buffer(
    GirRecorder *recorder, const GirBuffer *src, const GirBuffer *dst, const GirBufferCopy *region
) {
    if (gir_recorder_transfer(recorder)) {
        const GirBufferCopy whole = {.size = GIR_WHOLE_SIZE};
        gir_recorder_fail(
            recorder,
            gir_exec_copy_buffer(recorder->exec, recorder->list, src, dst, region ? *region : whole)
        );
    }
}

void
gir_recorder_fill_buffer(
    GirRecorder *recorder, const GirBuffer *buffer, u32 data, u64 offset, u64 size
) {
    if (gir_recorder_transfer(recorder)) {
        gir_recorder_fail(
            recorder,
            gir_exec_fill_buffer(recorder->exec, recorder->list, buffer, offset, size, data)
        );
    }
}

void
gir_recorder_update_buffer(
    GirRecorder *recorder, const GirBuffer *buffer, u64 offset, const void *data, u32 size
) {
    if (gir_recorder_transfer(recorder)) {
        gir_recorder_fail(
            recorder,
            gir_exec_update_buffer(recorder->exec, recorder->list, buffer, offset, data, size)
        );
    }
}

void
gir_recorder_copy_image(
    GirRecorder *recorder, const GirImageView *src, const GirImageView *dst,
    const GirImageCopy *region
) {
    if (gir_recorder_transfer(recorder)) {
        const GirImageCopy copied = region ? *region : gir_exec_whole_image_copy(src, dst);
        GirExec *exec = recorder->exec;
        exec->driver->cmd_copy_image(exec->frame, recorder->list, src, dst, &copied);
    }
}

void
gir_recorder_resolve_image(
    GirRecorder *recorder, const GirImageView *src, const GirImageView *dst,
    const GirImageCopy *region
) {
    if (gir_recorder_transfer(recorder)) {
        const GirImageCopy resolved = region ? *region : gir_exec_whole_image_copy(src, dst);
        GirExec *exec = recorder->exec;
        exec->driver->cmd_resolve_image(exec->frame, recorder->list, src, dst, &resolved);
    }
}

void
gir_recorder_copy_buffer_to_image(
    GirRecorder *recorder, const GirBuffer *buffer, const GirImageView *image,
    const GirBufferImageCopy *region
) {
    if (gir_recorder_transfer(recorder)) {
        const GirBufferImageCopy copied =
            region ? *region : gir_exec_whole_buffer_image_copy(image);
        GirExec *exec = recorder->exec;
        exec->driver->cmd_copy_buffer_to_image(exec->frame, recorder->list, buffer, image, &copied);
    }
}

void
gir_recorder_copy_image_to_buffer(
    GirRecorder *recorder, const GirImageView *image, const GirBuffer *buffer,
    const GirBufferImageCopy *region
) {
    if (gir_recorder_transfer(recorder)) {
        const GirBufferImageCopy copied =
            region ? *region : gir_exec_whole_buffer_image_copy(image);
        GirExec *exec = recorder->exec;
        exec->driver->cmd_copy_image_to_buffer(exec->frame, recorder->list, image, buffer, &copied);
    }
}

static GIR_BOOL
gir_recorder_bind_descriptors(GirRecorder *recorder) {
    if (!gir_recorder_is_ok(recorder)) {
        return false;
    }

    if (recorder->pipeline == GIR_INVALID_PIPELINE || recorder->descriptors.len == 0) {
        return true;
    }

    GirExec *exec = recorder->exec;
    gir_recorder_fail(
        recorder,
        exec->driver->cmd_set_descriptors(
            exec->frame,
            recorder->list,
            recorder->pipeline,
            recorder->descriptors.data,
            recorder->descriptors.len
        )
    );

    return gir_recorder_is_ok(recorder);
}

void
gir_recorder_draw(
    GirRecorder *recorder, u32 vertex_count, u32 instance_count, u32 first_vertex,
    u32 first_instance
) {
    if (gir_recorder_bind_descriptors(recorder)) {
        GirExec *exec = recorder->exec;
        exec->driver->cmd_draw(
            exec->frame,
            recorder->list,
            vertex_count,
            instance_count,
            first_vertex,
            first_instance
        );
    }
}

void
gir_recorder_draw_indexed(
    GirRecorder *recorder, u32 index_count, u32 instance_count, u32 first_index, i32 vertex_offset,
    u32 first_instance
) {
    if (gir_recorder_bind_descriptors(recorder)) {
        GirExec *exec = recorder->exec;
        exec->driver->cmd_draw_indexed(
            exec->frame,
            recorder->list,
            index_count,
            instance_count,
            first_index,
            vertex_offset,
            first_instance
        );
    }
}

void
gir_recorder_draw_indirect(
    GirRecorder *recorder, GIR_BOOL is_indexed, const GirBuffer *buffer, u64 offset, u32 draw_count,
    u32 stride
) {
    if (offset > buffer->size) {
        gir_recorder_fail(recorder, GIR_ERROR_INVALID_PROGRAM);
        return;
    }

    if (gir_recorder_bind_descriptors(recorder)) {
        const GirIndirectDraw draw = {
            .buffer = *buffer,
            .offset = offset,
            .stride = stride,
            .count = draw_count,
        };
        GirExec *exec = recorder->exec;
        exec->driver->cmd_draw_indirect(exec->frame, recorder->list, is_indexed, &draw);
    }
}

void
gir_recorder_dispatch(GirRecorder *recorder, u32 groups_x, u32 groups_y, u32 groups_z) {
    if (gir_recorder_bind_descriptors(recorder)) {
        GirExec *exec = recorder->exec;
        exec->driver->cmd_dispatch(exec->frame, recorder->list, groups_x, groups_y, groups_z);
    }
}

static const GirExternalSwapchain *
gir_exec_swapchain(const GirExec *exec, GirValueId id) {
    const GirRuntimeValue *value = gir_exec_value(exec, id);

    return value->kind == GIR_RUNTIME_VALUE_SWAPCHAIN ? &value->swapchain.external : GIR_NULLPTR;
}

static GirResult
gir_exec_acquire_next_image(GirExec *exec, GirValueId id, const GirAcquireNextImage *acquire) {
    const GirExternalSwapchain *swapchain = gir_exec_swapchain(exec, acquire->swapchain);
    if (!swapchain) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    u32 image_index;
    const GirResult result = exec->driver->acquire_next_image(exec->frame, swapchain, &image_index);
    if (result != GIR_SUCCESS) {
        return result;
    }

    const GirExecAcquire acquired = {
        .id = id,
        .swapchain = *swapchain,
        .image_index = image_index,
    };
    gir_array_push(exec->arena, &exec->acquires, acquired);
    exec->values[id] = (GirRuntimeValue){.kind = GIR_RUNTIME_VALUE_U32, .u32 = image_index};

    return GIR_SUCCESS;
}

static GirResult
gir_exec_swapchain_image(GirExec *exec, GirValueId id, const GirSwapchainImage *swapchain_image) {
    const GirValueId acquire_id = gir_exec_resolve(exec, swapchain_image->acquire);
    GirExecAcquire *acquire = GIR_NULLPTR;
    for (u32 i = exec->acquires.len; i > 0; --i) {
        if (exec->acquires.data[i - 1].id == acquire_id) {
            acquire = &exec->acquires.data[i - 1];
            break;
        }
    }

    if (!acquire) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    GirImage image;
    const GirResult result =
        exec->driver
            ->swapchain_image(exec->frame, &acquire->swapchain, acquire->image_index, &image);
    if (result != GIR_SUCCESS) {
        return result;
    }

    acquire->image = image.external.handle;
    exec->values[id] = (GirRuntimeValue){
        .kind = GIR_RUNTIME_VALUE_IMAGE,
        .image = {
            .image = image,
            .range =
                {
                    .base_level = image.base_level,
                    .level_count = image.level_count,
                    .base_layer = image.base_layer,
                    .layer_count = image.layer_count,
                },
            .format = swapchain_image->format,
            .view_type = image.view_type,
        },
    };

    return GIR_SUCCESS;
}

// a present waits for everything recorded so far on its queue, so that queue is submitted with it
static GirResult
gir_exec_present(GirExec *exec, const GirExport *export) {
    const GirImageView *image = gir_exec_image(exec, export->resource);
    GirAccess access;
    if (!image || !gir_exec_access(exec, export->access, &access)) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    for (u32 i = 0; i < exec->acquires.len; ++i) {
        GirExecAcquire *acquire = &exec->acquires.data[i];
        if (acquire->image != image->image.external.handle || acquire->is_presented) {
            continue;
        }

        gir_exec_wait_acquire(exec, acquire->image, access);
        const GirPresent present = {
            .swapchain = acquire->swapchain,
            .image_index = acquire->image_index,
        };
        gir_array_push(exec->arena, &gir_exec_queue(exec)->presents, present);
        acquire->is_presented = true;
        gir_exec_flush(exec, exec->active);

        return GIR_SUCCESS;
    }

    return GIR_ERROR_INVALID_PROGRAM;
}

static GirResult
gir_exec_construct_query_pool(GirExec *exec, GirValueId id, const GirConstructQueryPool *construct) {
    GirQueryPool pool = {.type = construct->type, .count = construct->count};
    const GirResult result =
        exec->driver->create_query_pool(exec->frame, construct->type, construct->count, &pool);
    if (result != GIR_SUCCESS) {
        return result;
    }

    exec->values[id] = (GirRuntimeValue){.kind = GIR_RUNTIME_VALUE_QUERY_POOL, .query_pool = pool};

    return GIR_SUCCESS;
}

static GirResult
gir_exec_build_acceleration_structures(GirExec *exec, const GirBuildAccelerationStructures *build) {
    const GirRuntimeValue *builds = gir_exec_value(exec, build->builds);
    if (builds->kind != GIR_RUNTIME_VALUE_ACCELERATION_STRUCTURE_BUILDS) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    if (builds->builds.len == 0) {
        return GIR_SUCCESS;
    }

    GirAccelerationStructurePatch *patches = push_array_no_zero(
        exec->arena,
        GirAccelerationStructurePatch,
        GIR_MAX(build->addresses_len, 1)
    );
    u32 *build_of = push_array_no_zero(exec->arena, u32, GIR_MAX(build->addresses_len, 1));
    for (u32 i = 0; i < build->addresses_len; ++i) {
        const GirAccelerationStructureAddress *address = &build->addresses[i];
        const GirBuffer *buffer = gir_exec_buffer(exec, address->buffer);
        if (address->build_index >= builds->builds.len || !buffer ||
            address->offset >= buffer->size) {
            return GIR_ERROR_INVALID_PROGRAM;
        }

        const u64 base = exec->driver->buffer_address(exec->frame, buffer);
        if (base == 0 || address->offset > ~(u64)0 - base) {
            return GIR_ERROR_INVALID_PROGRAM;
        }

        build_of[i] = address->build_index;
        patches[i] = (GirAccelerationStructurePatch){
            .geometry_index = address->geometry_index,
            .kind = address->kind,
            .address = base + address->offset,
        };
    }

    GirCommandList list;
    GirResult result = gir_exec_list(exec, &list);
    if (result != GIR_SUCCESS) {
        return result;
    }

    // one build at a time keeps the order of builds that depend on each other
    GirAccelerationStructurePatch *own = push_array_no_zero(
        exec->arena,
        GirAccelerationStructurePatch,
        GIR_MAX(build->addresses_len, 1)
    );
    for (u32 index = 0; index < builds->builds.len; ++index) {
        u32 own_len = 0;
        for (u32 i = 0; i < build->addresses_len; ++i) {
            if (build_of[i] == index) {
                own[own_len++] = patches[i];
            }
        }

        result = exec->driver->cmd_build_acceleration_structure(
            exec->frame,
            list,
            builds->builds.data,
            index,
            own,
            own_len
        );
        if (result != GIR_SUCCESS) {
            return result;
        }

        if (index + 1 < builds->builds.len) {
            const GirDriverBarrier barrier = {
                .target = GIR_BARRIER_TARGET_MEMORY,
                .src_access = GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_RW,
                .dst_access = GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_RW,
            };
            exec->driver->cmd_barriers(exec->frame, list, &barrier, 1);
        }
    }

    return GIR_SUCCESS;
}

static GirResult
gir_exec_write_acceleration_structure_properties(
    GirExec *exec, GirValueId id, const GirWriteAccelerationStructureProperties *write
) {
    const GirRuntimeValue *queries = gir_exec_value(exec, write->queries);
    if (queries->kind != GIR_RUNTIME_VALUE_QUERY_POOL) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    const GirQueryPool *pool = &queries->query_pool;
    const GIR_BOOL is_property_pool =
        pool->type == GIR_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE ||
        pool->type == GIR_QUERY_TYPE_ACCELERATION_STRUCTURE_SERIALIZATION_SIZE;
    if (!is_property_pool || write->first_query >= pool->count) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    GirCommandList list;
    const GirResult result = gir_exec_list(exec, &list);
    if (result != GIR_SUCCESS) {
        return result;
    }

    exec->driver->cmd_write_acceleration_structure_properties(
        exec->frame,
        list,
        &write->structure,
        pool,
        write->first_query
    );
    gir_exec_forward(exec, id, write->source);

    return GIR_SUCCESS;
}

static GirResult
gir_exec_copy_acceleration_structure(
    GirExec *exec, GirValueId id, const GirCopyAccelerationStructure *copy
) {
    GirCommandList list;
    const GirResult result = gir_exec_list(exec, &list);
    if (result != GIR_SUCCESS) {
        return result;
    }

    exec->driver->cmd_copy_acceleration_structure(
        exec->frame,
        list,
        &copy->source,
        &copy->destination,
        copy->mode
    );
    gir_exec_forward(exec, id, copy->dst);

    return GIR_SUCCESS;
}

// commands outside a pass run on graphics, a pass on its own domain
static void
gir_exec_route(GirExec *exec, const GirIR *ir) {
    switch (ir->kind) {
    case GIR_IR_BEGIN_COMPUTE: {
        gir_exec_switch_to(exec, ir->begin_compute.domain);
        exec->is_in_pass = true;

        return;
    }
    case GIR_IR_BEGIN_RENDERING: {
        gir_exec_switch_to(exec, GIR_DOMAIN_GRAPHICS);
        exec->is_in_pass = true;

        return;
    }
    case GIR_IR_QUEUE_SYNC: return;
    default:;
    }

    const GirSideEffect routed = GIR_SIDE_EFFECT_COMMAND | GIR_SIDE_EFFECT_EXTERNAL;
    if (!exec->is_in_pass && (gir_ir_side_effects(ir) & routed) != 0) {
        gir_exec_switch_to(exec, GIR_DOMAIN_GRAPHICS);
    }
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
    case GIR_IR_RESOLVE_IMAGE: return gir_exec_transfer(exec, id, ir);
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
        if ((ir->export.dst_domain & GIR_DOMAIN_PRESENT) != 0) {
            const GirResult result = gir_exec_present(exec, &ir->export);
            if (result != GIR_SUCCESS) {
                return result;
            }
        }

        gir_exec_forward(exec, id, ir->export.resource);

        return GIR_SUCCESS;
    }
    case GIR_IR_ACQUIRE_NEXT_IMAGE:
        return gir_exec_acquire_next_image(exec, id, &ir->acquire_next_image);
    case GIR_IR_SWAPCHAIN_IMAGE: return gir_exec_swapchain_image(exec, id, &ir->swapchain_image);
    case GIR_IR_QUEUE_SYNC: {
        const GirQueueSync *sync = &ir->queue_sync;
        gir_exec_queue_sync(exec, sync->src, sync->dst, sync->dst_access);

        return GIR_SUCCESS;
    }
    case GIR_IR_BEGIN_RENDERING: return gir_exec_begin_rendering(exec, id, &ir->begin_rendering);
    case GIR_IR_END_RENDERING: return gir_exec_end_rendering(exec, id, &ir->end_rendering);
    case GIR_IR_BEGIN_COMPUTE: return gir_exec_begin_compute(exec, id, &ir->begin_compute);
    case GIR_IR_END_COMPUTE: return gir_exec_end_compute(exec, id, &ir->end_compute);
    case GIR_IR_BIND_PIPELINE: {
        gir_exec_forward(exec, id, ir->bind_pipeline.pass);

        return GIR_SUCCESS;
    }
    case GIR_IR_SET_STATE: {
        gir_exec_forward(exec, id, ir->set_state.pass);

        return GIR_SUCCESS;
    }
    case GIR_IR_PASS_RESULT: {
        gir_exec_forward(exec, id, ir->pass_result.resource);

        return GIR_SUCCESS;
    }
    case GIR_IR_WRITE_DESCRIPTOR: return gir_exec_write_descriptor(exec, id, &ir->write_descriptor);
    case GIR_IR_BIND_VERTEX_BUFFERS:
        return gir_exec_bind_vertex_buffers(exec, id, &ir->bind_vertex_buffers);
    case GIR_IR_BIND_INDEX_BUFFER:
        return gir_exec_bind_index_buffer(exec, id, &ir->bind_index_buffer);
    case GIR_IR_DRAW:
    case GIR_IR_DRAW_INDEXED:
    case GIR_IR_DRAW_INDIRECT:
    case GIR_IR_DRAW_MESH_TASKS:
    case GIR_IR_DRAW_MESH_TASKS_INDIRECT: return gir_exec_draw(exec, id, ir);
    case GIR_IR_DISPATCH: return gir_exec_dispatch(exec, id, &ir->dispatch);
    case GIR_IR_TRACE_RAYS: return gir_exec_trace_rays(exec, id, &ir->trace_rays);
    case GIR_IR_CALL_OPAQUE: return gir_exec_call_opaque(exec, id, &ir->call_opaque);
    case GIR_IR_CONSTRUCT_QUERY_POOL:
        return gir_exec_construct_query_pool(exec, id, &ir->construct_query_pool);
    case GIR_IR_BUILD_ACCELERATION_STRUCTURES:
        return gir_exec_build_acceleration_structures(exec, &ir->build_acceleration_structures);
    case GIR_IR_WRITE_ACCELERATION_STRUCTURE_PROPERTIES:
        return gir_exec_write_acceleration_structure_properties(
            exec,
            id,
            &ir->write_acceleration_structure_properties
        );
    case GIR_IR_COPY_ACCELERATION_STRUCTURE:
        return gir_exec_copy_acceleration_structure(exec, id, &ir->copy_acceleration_structure);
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
            gir_exec_route(exec, ir);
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
    // an acquire is waited for even when nothing touched its image
    for (u32 i = 0; i < exec->acquires.len; ++i) {
        GirExecAcquire *acquire = &exec->acquires.data[i];
        if (!acquire->is_waited) {
            const GirAcquireWait wait = {.acquire = i, .access = GIR_ACCESS_MEMORY_RW};
            gir_array_push(exec->arena, &exec->queues[0].acquire_waits, wait);
            acquire->is_waited = true;
        }
    }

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
    exec.resource_variables =
        push_array(exec.arena, const GirVariableDecl *, program->ir->instructions.len);
    for (u32 i = 0; i < program->ir->variables.len; ++i) {
        const GirVariableDecl *decl = &program->ir->variables.data[i];
        if (decl->resource != GIR_INVALID_VALUE) {
            exec.resource_variables[decl->resource] = decl;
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
