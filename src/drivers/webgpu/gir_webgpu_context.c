#include "drivers/webgpu/gir_webgpu.h"

#include <string.h>

// waits sleep between polls, longer as they go on
#define GIR_WEBGPU_MIN_SLEEP 20000
#define GIR_WEBGPU_MAX_SLEEP 1000000

// what the device changed goes to the host, unless the host changed the same word since
static void
gir_webgpu_merge_readback(GirWebgpuReadback *readback) {
    GirWebgpuResource *resource = readback->resource;
    const u8 *after = wgpuBufferGetConstMappedRange(readback->staging, 0, (size_t)readback->size);
    if (!after) {
        return;
    }

    u8 *host = resource->host + readback->offset;
    u8 *synced = resource->synced + readback->offset;
    for (u64 at = 0; at < readback->size; at += sizeof(u32)) {
        const usize word = sizeof(u32);
        const GIR_BOOL is_written = memcmp(after + at, readback->before + at, word) != 0;
        if (is_written && memcmp(host + at, synced + at, word) == 0) {
            memcpy(host + at, after + at, word);
            memcpy(synced + at, after + at, word);
        }
    }
}

// merged in the order of the submits, so a later one's words win
static void
gir_webgpu_merge_readbacks(GirWebgpuContext *context) {
    while (context->readbacks && context->readbacks->is_done) {
        GirWebgpuReadback *readback = context->readbacks;
        if (readback->is_mapped) {
            gir_webgpu_merge_readback(readback);
            wgpuBufferUnmap(readback->staging);
        }

        readback->resource->readbacks--;
        context->readbacks = readback->next_pending;
        if (!context->readbacks) {
            context->last_readback = GIR_NULLPTR;
        }
    }
}

void
gir_webgpu_poll(GirWebgpuContext *context) {
    wgpuInstanceProcessEvents(context->instance);
    gir_webgpu_merge_readbacks(context);
}

void
gir_webgpu_on_work_done(
    WGPUQueueWorkDoneStatus status, WGPUStringView message, void *user, void *value
) {
    (void)message;
    GirWebgpuContext *context = user;
    context->callbacks--;
    context->finished = GIR_MAX(context->finished, (u64)(uintptr_t)value);
    if (status != WGPUQueueWorkDoneStatus_Success) {
        context->is_lost = true;
    }
}

static GIR_BOOL
gir_webgpu_is_reached(const GirWebgpuContext *context, u64 value) {
    return context->finished >= value && (!context->readbacks || context->readbacks->value > value);
}

GirResult
gir_webgpu_wait_value(GirWebgpuContext *context, u64 value, u64 timeout_ns) {
    if (gir_webgpu_is_reached(context, value)) {
        return context->is_lost ? GIR_ERROR_DEVICE_LOST : GIR_SUCCESS;
    }

    const u64 start = gir_time_ns();
    u64 sleep = GIR_WEBGPU_MIN_SLEEP;
    while (true) {
        gir_webgpu_poll(context);
        if (context->is_lost) {
            return GIR_ERROR_DEVICE_LOST;
        }

        if (gir_webgpu_is_reached(context, value)) {
            return GIR_SUCCESS;
        }

        // the browser calls back only once the page's code returns to it
#if defined(__EMSCRIPTEN__)
        timeout_ns = 0;
#endif
        const u64 elapsed = gir_time_ns() - start;
        if (elapsed >= timeout_ns) {
            return GIR_TIMEOUT;
        }

        gir_sleep_ns(GIR_MIN(sleep, timeout_ns - elapsed));
        sleep = GIR_MIN(sleep * 2, GIR_WEBGPU_MAX_SLEEP);
    }
}

static WGPUBindGroupLayout
gir_webgpu_new_push_layout(const GirWebgpuContext *context) {
    const WGPUBindGroupLayoutEntry entry = {
        .visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment | WGPUShaderStage_Compute,
        .buffer = {.type = WGPUBufferBindingType_ReadOnlyStorage, .hasDynamicOffset = true},
    };
    const WGPUBindGroupLayoutDescriptor info = {
        .label = gir_webgpu_string("gir push constants"),
        .entryCount = 1,
        .entries = &entry,
    };

    return wgpuDeviceCreateBindGroupLayout(context->device, &info);
}

static GIR_BOOL
gir_webgpu_create_shared(GirWebgpuContext *context) {
    const WGPUBindGroupLayoutDescriptor empty = {.label = gir_webgpu_string("gir empty")};
    context->push_layout = gir_webgpu_new_push_layout(context);
    context->empty_layout = wgpuDeviceCreateBindGroupLayout(context->device, &empty);
    if (!context->push_layout || !context->empty_layout) {
        return false;
    }

    const WGPUBindGroupDescriptor group = {
        .label = gir_webgpu_string("gir empty"),
        .layout = context->empty_layout,
    };
    const WGPUSamplerDescriptor sampler = {
        .label = gir_webgpu_string("gir blit"),
        .addressModeU = WGPUAddressMode_ClampToEdge,
        .addressModeV = WGPUAddressMode_ClampToEdge,
        .addressModeW = WGPUAddressMode_ClampToEdge,
        .magFilter = WGPUFilterMode_Linear,
        .minFilter = WGPUFilterMode_Linear,
        .mipmapFilter = WGPUMipmapFilterMode_Nearest,
        .lodMaxClamp = 32.0f,
        .maxAnisotropy = 1,
    };
    context->empty_group = wgpuDeviceCreateBindGroup(context->device, &group);
    context->linear_sampler = wgpuDeviceCreateSampler(context->device, &sampler);

    return context->empty_group && context->linear_sampler;
}

static void
gir_webgpu_release_shared(GirWebgpuContext *context) {
    if (context->linear_sampler) {
        wgpuSamplerRelease(context->linear_sampler);
    }

    if (context->empty_group) {
        wgpuBindGroupRelease(context->empty_group);
    }

    if (context->empty_layout) {
        wgpuBindGroupLayoutRelease(context->empty_layout);
    }

    if (context->push_layout) {
        wgpuBindGroupLayoutRelease(context->push_layout);
    }

    if (context->queue) {
        wgpuQueueRelease(context->queue);
    }

    wgpuDeviceRelease(context->device);
    wgpuInstanceRelease(context->instance);
}

GirResult
gir_webgpu_context_new(const GirWebgpuContextInfo *info, GirWebgpuContext **out) {
    *out = GIR_NULLPTR;
    if (!info->instance || !info->device) {
        return GIR_ERROR_DRIVER;
    }

    GirMutex *mutex = gir_mutex_new();
    if (!mutex) {
        return GIR_ERROR_OUT_OF_MEMORY;
    }

    Arena *arena = ARENA_ALLOC();
    GirWebgpuContext *context = push_array(arena, GirWebgpuContext, 1);
    context->arena = arena;
    context->mutex = mutex;
    context->memory_arena = ARENA_ALLOC();
    context->instance = info->instance;
    context->device = info->device;
    context->frames_in_flight = info->frames_in_flight ? info->frames_in_flight : 2;
    context->free_pipeline = GIR_INVALID_PIPELINE;
    wgpuInstanceAddRef(context->instance);
    wgpuDeviceAddRef(context->device);
    context->queue = wgpuDeviceGetQueue(context->device);
    context->ring = gir_webgpu_ring_new(context);
    const GIR_BOOL is_made =
        context->queue &&
        wgpuDeviceGetLimits(context->device, &context->limits) == WGPUStatus_Success &&
        gir_webgpu_create_shared(context);
    if (!is_made) {
        gir_webgpu_context_free(context);

        return GIR_ERROR_DRIVER;
    }

    *out = context;

    return GIR_SUCCESS;
}

GirResult
gir_webgpu_wait_idle(GirWebgpuContext *context) {
    const GirResult result = gir_webgpu_wait_value(context, context->submitted, GIR_WAIT_FOREVER);
    if (result == GIR_SUCCESS) {
        gir_webgpu_reap(context, false);
    }

    return result;
}

void
gir_webgpu_context_free(GirWebgpuContext *context) {
    if (!context) {
        return;
    }

    gir_webgpu_wait_idle(context);
    // a callback still to come writes to the context, so one that cannot be waited for keeps it
    if (context->callbacks != 0) {
        return;
    }

    while (context->rings) {
        gir_webgpu_ring_free(context->rings);
    }

    gir_webgpu_reap(context, true);
    gir_webgpu_destroy_pipelines(context);
    gir_webgpu_destroy_utilities(context);
    gir_webgpu_release_shared(context);
    arena_release(context->memory_arena);
    gir_mutex_free(context->mutex);
    arena_release(context->arena);
}

GirDriver
gir_webgpu_driver(GirWebgpuContext *context) {
    GirDriver driver = {
        .user = context,
        .execution_model =
            GIR_EXECUTION_MODEL_DYNAMIC_RENDERING | GIR_EXECUTION_MODEL_DESCRIPTOR_SETS,
    };
    gir_webgpu_driver_ops(&driver);
    gir_webgpu_memory_ops(&driver);
    gir_webgpu_pipeline_ops(context, &driver);
    gir_webgpu_rendering_ops(&driver);
    gir_webgpu_transfer_ops(&driver);

    return driver;
}
