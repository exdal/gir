#ifndef GIR_WEBGPU_H
#define GIR_WEBGPU_H

#include "gir/gir_driver.h"

#include <webgpu/webgpu.h>

GIR_EXTERN_C_BEGIN

// runs on any implementation of the standard webgpu.h, which the application links
//
// shaders are WGSL text and never SPIR-V, which browsers do not take
// one Slang source gives both, with slangc -target wgsl here and -target spirv for Vulkan
// they are written as for Vulkan: clip space y points down, and push constants are the module's
// var<immediate>, which the driver backs with a storage buffer in an unused group
// a combined image sampler at binding b is a texture at b and a sampler at b + 1, as Slang emits
//
// what WebGPU has no equivalent of fails with GIR_ERROR_UNSUPPORTED: bindless sets, ray tracing,
// geometry, tessellation and mesh shaders, buffer addresses, texel buffers, input attachments,
// multiview, layered rendering, triangle fans, 8 bit indices and draws with a count buffer
//
// WebGPU reports what it finds invalid, a shader that does not compile included, to the device's
// uncaptured error callback and not to the call that caused it
typedef struct GirWebgpuContext GirWebgpuContext;

typedef struct GirWebgpuContextInfo GirWebgpuContextInfo;
struct GirWebgpuContextInfo {
    // its events are processed whenever the driver waits, begins or submits
    WGPUInstance instance;
    // must be made with every feature programs use, the driver finds out which it has
    WGPUDevice device;
    // 0 means 2
    u32 frames_in_flight;
};

// the context holds references to the instance and the device
GirResult gir_webgpu_context_new(const GirWebgpuContextInfo *info, GirWebgpuContext **context);
// waits for the context's work to finish first, and leaks the context where it cannot
void gir_webgpu_context_free(GirWebgpuContext *context);
// a browser cannot block, so there every wait only polls and returns GIR_TIMEOUT when not done
// gir_begin does so too while its slot is still in use
GirResult gir_webgpu_wait_idle(GirWebgpuContext *context);
GirDriver gir_webgpu_driver(GirWebgpuContext *context);

// WebGPU cannot keep a buffer mapped while the device uses it, so what gir maps is a copy
// a submit uploads what the host changed, and what the device wrote is there once the submit's
// sync point is reached
GirBuffer gir_webgpu_buffer(WGPUBuffer buffer, u64 offset, u64 size);
GirImage gir_webgpu_image(WGPUTexture texture, const GirImageInfo *info);

typedef struct GirWebgpuSwapchainInfo GirWebgpuSwapchainInfo;
struct GirWebgpuSwapchainInfo {
    // configured for the context's device
    WGPUSurface surface;
    // what the surface was configured with
    GirFormat format;
    GirExtent2D extent;
    GirImageUsage usage;
};

GirResult gir_webgpu_import_swapchain(
    GirWebgpuContext *context, const GirWebgpuSwapchainInfo *info, GirExternalSwapchain *swapchain
);
// waits for the context's work to finish first, and comes before the application configures the
// surface again, unconfigures it or releases it
void gir_webgpu_release_swapchain(GirWebgpuContext *context, const GirExternalSwapchain *swapchain);

WGPUBuffer gir_webgpu_buffer_handle(const GirBuffer *buffer);
WGPUTexture gir_webgpu_image_handle(const GirImage *image);
// WGPUTextureFormat_Undefined for formats WebGPU lacks
WGPUTextureFormat gir_webgpu_format(GirFormat format);

GIR_EXTERN_C_END

#endif
