#include "drivers/webgpu/gir_webgpu.h"

static GirWebgpuSwapchain *
gir_webgpu_swapchain_of(const GirExternalSwapchain *swapchain) {
    return (GirWebgpuSwapchain *)(uintptr_t)swapchain->driver_data;
}

GirResult
gir_webgpu_import_swapchain(
    GirWebgpuContext *context, const GirWebgpuSwapchainInfo *info, GirExternalSwapchain *out
) {
    (void)context;
    if (!info->surface || gir_webgpu_format(info->format) == WGPUTextureFormat_Undefined) {
        return GIR_ERROR_DRIVER;
    }

    Arena *arena = ARENA_ALLOC();
    GirWebgpuSwapchain *swapchain = push_array(arena, GirWebgpuSwapchain, 1);
    *swapchain = (GirWebgpuSwapchain){
        .arena = arena,
        .surface = info->surface,
        .format = info->format,
        .extent = info->extent,
        .usage = info->usage,
    };
    *out = (GirExternalSwapchain){
        .handle = (u64)(uintptr_t)info->surface,
        .driver_data = (u64)(uintptr_t)swapchain,
    };

    return GIR_SUCCESS;
}

void
gir_webgpu_release_swapchain(GirWebgpuContext *context, const GirExternalSwapchain *external) {
    GirWebgpuSwapchain *swapchain = gir_webgpu_swapchain_of(external);
    if (!swapchain) {
        return;
    }

    gir_webgpu_wait_idle(context);
    if (swapchain->kept) {
        wgpuTextureRelease(swapchain->kept);
    }

    arena_release(swapchain->arena);
}

// a surface has one texture at a time, so a frame holds at most one that is not presented
static GirWebgpuAcquire *
gir_webgpu_held_acquire(GirDriverFrame *frame, const GirExternalSwapchain *external) {
    const GirWebgpuSwapchain *swapchain = gir_webgpu_swapchain_of(external);
    for (u32 i = 0; i < frame->acquires.len; i++) {
        GirWebgpuAcquire *acquire = &frame->acquires.data[i];
        if (acquire->swapchain == swapchain && !acquire->is_presented) {
            return acquire;
        }
    }

    return GIR_NULLPTR;
}

GirWebgpuAcquire *
gir_webgpu_find_acquire(GirDriverFrame *frame, const GirPresent *present) {
    return present->image_index == 0 ? gir_webgpu_held_acquire(frame, &present->swapchain)
                                     : GIR_NULLPTR;
}

// a suboptimal texture is still one to draw to, so it succeeds and the frame reports it later
GirResult
gir_webgpu_acquire_next_image(
    GirDriverFrame *frame, const GirExternalSwapchain *external, u32 *image_index
) {
    GirWebgpuSwapchain *swapchain = gir_webgpu_swapchain_of(external);
    if (!swapchain) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    if (gir_webgpu_held_acquire(frame, external)) {
        return GIR_ERROR_UNSUPPORTED;
    }

    WGPUSurfaceTexture current = {
        .texture = swapchain->kept,
        .status = WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal,
    };
    swapchain->kept = GIR_NULLPTR;
    if (!current.texture) {
        wgpuSurfaceGetCurrentTexture(swapchain->surface, &current);
    }

    GirResult result = GIR_SUCCESS;
    switch (current.status) {
    case WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal: break;
    case WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal: frame->is_suboptimal = true; break;
    case WGPUSurfaceGetCurrentTextureStatus_Outdated:
    case WGPUSurfaceGetCurrentTextureStatus_Lost: result = GIR_ERROR_OUT_OF_DATE; break;
    case WGPUSurfaceGetCurrentTextureStatus_Error: result = GIR_ERROR_DRIVER; break;
    // the other statuses, some of them an implementation's own, pass with time
    default: result = GIR_TIMEOUT;
    }

    if (result == GIR_SUCCESS && !current.texture) {
        result = GIR_ERROR_DRIVER;
    }

    if (result != GIR_SUCCESS) {
        if (current.texture) {
            wgpuTextureRelease(current.texture);
        }

        return result;
    }

    const GirWebgpuAcquire acquire = {.swapchain = swapchain, .texture = current.texture};
    gir_array_push(frame->arena, &frame->acquires, acquire);
    *image_index = 0;

    return GIR_SUCCESS;
}

GirResult
gir_webgpu_swapchain_image(
    GirDriverFrame *frame, const GirExternalSwapchain *external, u32 image_index, GirImage *image
) {
    const GirWebgpuAcquire *acquire = gir_webgpu_held_acquire(frame, external);
    if (!acquire || image_index != 0) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    const GirWebgpuSwapchain *swapchain = acquire->swapchain;
    const GirImageInfo info = {
        .extent = {swapchain->extent.width, swapchain->extent.height, 1},
        .format = swapchain->format,
        .usage = swapchain->usage,
        .image_type = GIR_IMAGE_TYPE_2D,
        .view_type = GIR_IMAGE_VIEW_TYPE_2D,
        .mip_levels = 1,
        .array_layers = 1,
        .samples = GIR_SAMPLES_1,
    };
    *image = gir_webgpu_image(acquire->texture, &info);

    return GIR_SUCCESS;
}

void
gir_webgpu_present(GirDriverFrame *frame, const GirPresent *present) {
    GirWebgpuAcquire *acquire = gir_webgpu_find_acquire(frame, present);
    if (!acquire) {
        return;
    }

    acquire->is_presented = true;
    // a browser presents by itself once the page's code returns to it
#if !defined(__EMSCRIPTEN__)
    const WGPUStatus status = wgpuSurfacePresent(acquire->swapchain->surface);
    if (status != WGPUStatus_Success && frame->present_result == GIR_SUCCESS) {
        frame->present_result = GIR_ERROR_DRIVER;
    }
#endif
}

// wgpu never gets back a texture that is released without a present, and has none left after a few
// a browser takes back its own once the page's code returns to it
static GIR_BOOL
gir_webgpu_is_kept(const GirWebgpuAcquire *acquire) {
#if defined(__EMSCRIPTEN__)
    (void)acquire;

    return false;
#else
    return !acquire->is_presented && !acquire->swapchain->kept;
#endif
}

void
gir_webgpu_release_acquires(GirDriverFrame *frame) {
    for (u32 i = 0; i < frame->acquires.len; i++) {
        const GirWebgpuAcquire *acquire = &frame->acquires.data[i];
        if (gir_webgpu_is_kept(acquire)) {
            acquire->swapchain->kept = acquire->texture;
        } else {
            wgpuTextureRelease(acquire->texture);
        }
    }

    frame->acquires.len = 0;
}
