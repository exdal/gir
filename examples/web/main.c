#include "gir/gir.h"
#include "gir/gir_webgpu.h"

#include <emscripten/emscripten.h>
#include <emscripten/html5.h>

#include <stdio.h>
#include <stdlib.h>

#define CANVAS "#canvas"

typedef struct App App;
struct App {
    WGPUInstance instance;
    WGPUAdapter adapter;
    WGPUDevice device;
    WGPUSurface surface;
    WGPUTextureFormat surface_format;

    GirWebgpuContext *webgpu;
    GirDriver driver;
    GirContext *context;
    GirPipelineId pipeline;

    GirExternalSwapchain swapchain;
    GirExtent2D extent;
    GirFormat format;
    GIR_BOOL has_swapchain;
    GIR_BOOL needs_resize;
};

// null on failure, the caller frees it
static char *
load_text(const char *path, usize *size) {
    FILE *file = fopen(path, "rb");
    if (!file) {
        return GIR_NULLPTR;
    }

    fseek(file, 0, SEEK_END);
    const long length = ftell(file);
    fseek(file, 0, SEEK_SET);
    char *text = length > 0 ? malloc((usize)length) : GIR_NULLPTR;
    if (text && fread(text, 1, (usize)length, file) != (usize)length) {
        free(text);
        text = GIR_NULLPTR;
    }

    fclose(file);
    *size = text ? (usize)length : 0;

    return text;
}

static GIR_BOOL
create_pipeline(App *app) {
    usize size = 0;
    char *code = load_text("/triangle.wgsl", &size);
    if (!code) {
        return false;
    }

    // one file holds both entry points
    const GirShaderInfo shaders[] = {
        {
            .stage = GIR_SHADER_STAGE_VERTEX,
            .code = code,
            .code_size = size,
            .entry_point = "vs_main",
        },
        {
            .stage = GIR_SHADER_STAGE_FRAGMENT,
            .code = code,
            .code_size = size,
            .entry_point = "fs_main",
        },
    };
    const GirPipelineInfo info = {.name = "triangle", .shaders_len = 2, .shaders = shaders};
    const GirResult result = app->driver.create_pipeline(app->driver.user, &info, &app->pipeline);
    free(code);

    return result == GIR_SUCCESS;
}

// false while the canvas has no size, or while the device still draws to the old one
static GIR_BOOL
resize(App *app) {
    f64 width = 0.0;
    f64 height = 0.0;
    emscripten_get_element_css_size(CANVAS, &width, &height);
    const f64 scale = emscripten_get_device_pixel_ratio();
    const GirExtent2D extent = {(u32)(width * scale), (u32)(height * scale)};
    if (extent.width == 0 || extent.height == 0) {
        return false;
    }

    const GIR_BOOL is_same =
        extent.width == app->extent.width && extent.height == app->extent.height;
    if (app->has_swapchain && is_same && !app->needs_resize) {
        return true;
    }

    if (app->has_swapchain) {
        // a browser cannot block, so this only succeeds once the last frames are done
        if (gir_webgpu_wait_idle(app->webgpu) != GIR_SUCCESS) {
            return false;
        }

        gir_webgpu_release_swapchain(app->webgpu, &app->swapchain);
        app->has_swapchain = false;
    }

    emscripten_set_canvas_element_size(CANVAS, (int)extent.width, (int)extent.height);
    const WGPUSurfaceConfiguration configuration = {
        .device = app->device,
        .format = app->surface_format,
        .usage = WGPUTextureUsage_RenderAttachment,
        .width = extent.width,
        .height = extent.height,
        .alphaMode = WGPUCompositeAlphaMode_Opaque,
        .presentMode = WGPUPresentMode_Fifo,
    };
    wgpuSurfaceConfigure(app->surface, &configuration);
    const GirWebgpuSwapchainInfo info = {
        .surface = app->surface,
        .format = app->format,
        .extent = extent,
        .usage = GIR_IMAGE_USAGE_COLOR_ATTACHMENT,
    };
    if (gir_webgpu_import_swapchain(app->webgpu, &info, &app->swapchain) != GIR_SUCCESS) {
        return false;
    }

    app->extent = extent;
    app->has_swapchain = true;
    app->needs_resize = false;

    return true;
}

static void
draw(void *user) {
    App *app = user;
    if (!resize(app)) {
        return;
    }

    // a timeout means every frame in flight is still in use, and the next callback tries again
    GirModule *module;
    const GirResult begun = gir_begin(app->context, &module);
    if (begun == GIR_TIMEOUT) {
        return;
    }

    if (begun != GIR_SUCCESS) {
        fprintf(stderr, "gir_begin failed: GirResult %d\n", (int)begun);
        emscripten_cancel_main_loop();

        return;
    }

    const GirClearValue black = {.color_f32 = {0.0f, 0.0f, 0.0f, 1.0f}};
    const GirValueId target =
        gir_acquire_next_image(module, &app->swapchain, app->format, GIR_SAMPLES_1, &app->extent);
    gir_clear(module, target, &black);

    const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COLOR_WRITE}};
    gir_begin_rendering(module, attachments, 1);
    gir_bind_graphics_pipeline(module, app->pipeline);
    gir_draw(module, 3, 1);
    gir_end_rendering(module);
    gir_present(module, target);

    const GirResult result = gir_submit(app->context, GIR_NULLPTR);
    if (result == GIR_ERROR_OUT_OF_DATE || result == GIR_SUBOPTIMAL) {
        app->needs_resize = true;
    } else if (result != GIR_SUCCESS && result != GIR_TIMEOUT) {
        fprintf(stderr, "gir_submit failed: GirResult %d\n", (int)result);
        emscripten_cancel_main_loop();
    }
}

static GIR_BOOL
create_surface(App *app) {
    const WGPUEmscriptenSurfaceSourceCanvasHTMLSelector canvas = {
        .chain = {.sType = WGPUSType_EmscriptenSurfaceSourceCanvasHTMLSelector},
        .selector = {CANVAS, WGPU_STRLEN},
    };
    const WGPUSurfaceDescriptor info = {.nextInChain = (WGPUChainedStruct *)&canvas.chain};
    app->surface = wgpuInstanceCreateSurface(app->instance, &info);
    if (!app->surface) {
        return false;
    }

    WGPUSurfaceCapabilities capabilities = {0};
    wgpuSurfaceGetCapabilities(app->surface, app->adapter, &capabilities);
    if (capabilities.formatCount == 0) {
        return false;
    }

    // the browser's favorite comes first, and is one of these two
    app->surface_format = capabilities.formats[0];
    app->format = app->surface_format == WGPUTextureFormat_RGBA8Unorm ? GIR_FORMAT_RGBA8_UNORM
                                                                      : GIR_FORMAT_BGRA8_UNORM;
    wgpuSurfaceCapabilitiesFreeMembers(capabilities);

    return true;
}

static void
start(App *app) {
    const GirWebgpuContextInfo info = {.instance = app->instance, .device = app->device};
    if (!create_surface(app) || gir_webgpu_context_new(&info, &app->webgpu) != GIR_SUCCESS) {
        fprintf(stderr, "gir could not start on this WebGPU device\n");

        return;
    }

    app->driver = gir_webgpu_driver(app->webgpu);
    app->context = gir_context_new(&app->driver);
    if (!app->context || !create_pipeline(app)) {
        fprintf(stderr, "gir could not create the triangle's pipeline\n");

        return;
    }

    emscripten_set_main_loop_arg(draw, app, 0, false);
}

static void
on_error(
    WGPUDevice const *device, WGPUErrorType type, WGPUStringView message, void *user, void *unused
) {
    (void)device;
    (void)user;
    (void)unused;
    fprintf(stderr, "WebGPU error %d: %.*s\n", (int)type, (int)message.length, message.data);
}

// a device is lost when its driver crashes or resets, and nothing made with it works after
static void
on_lost(
    WGPUDevice const *device, WGPUDeviceLostReason reason, WGPUStringView message, void *user,
    void *unused
) {
    (void)device;
    (void)reason;
    (void)user;
    (void)unused;
    fprintf(stderr, "The GPU was lost, reload to go on: %.*s\n", (int)message.length, message.data);
    emscripten_cancel_main_loop();
}

static void
on_device(
    WGPURequestDeviceStatus status, WGPUDevice device, WGPUStringView message, void *user,
    void *unused
) {
    (void)unused;
    App *app = user;
    if (status != WGPURequestDeviceStatus_Success) {
        fprintf(stderr, "no WebGPU device: %.*s\n", (int)message.length, message.data);

        return;
    }

    app->device = device;
    start(app);
}

static void
on_adapter(
    WGPURequestAdapterStatus status, WGPUAdapter adapter, WGPUStringView message, void *user,
    void *unused
) {
    (void)message;
    (void)unused;
    App *app = user;
    if (status != WGPURequestAdapterStatus_Success) {
        fprintf(stderr, "This browser has no WebGPU, or no GPU it can use\n");

        return;
    }

    app->adapter = adapter;
    const WGPUDeviceDescriptor info = {
        .deviceLostCallbackInfo =
            {
                .mode = WGPUCallbackMode_AllowSpontaneous,
                .callback = on_lost,
            },
        .uncapturedErrorCallbackInfo = {.callback = on_error},
    };
    const WGPURequestDeviceCallbackInfo callback = {
        .mode = WGPUCallbackMode_AllowSpontaneous,
        .callback = on_device,
        .userdata1 = app,
    };
    wgpuAdapterRequestDevice(adapter, &info, callback);
}

// the browser hands out the adapter and the device after main returns, so the app is static
int
main(void) {
    static App app = {.pipeline = GIR_INVALID_PIPELINE};
    app.instance = wgpuCreateInstance(GIR_NULLPTR);
    const WGPURequestAdapterCallbackInfo callback = {
        .mode = WGPUCallbackMode_AllowSpontaneous,
        .callback = on_adapter,
        .userdata1 = &app,
    };
    wgpuInstanceRequestAdapter(app.instance, GIR_NULLPTR, callback);

    return 0;
}
