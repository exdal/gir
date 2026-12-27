# gir

Graphics IR, a common intermediate representation for graphics APIs.

- Record the whole frame every frame through stable resource handles. Dependencies follow the order you record in.
- gir compiles the frame: it drops unused work, folds clears into load ops, reorders independent passes and batches their barriers and layout transitions.
- A compiled plan is cached by the frame's shape, so a frame like the last one skips compiling.
- An error drops the call or the pass it is in, and the rest of the frame still runs.
- A submit gives a sync point on one queue to wait on or poll. It covers the whole frame, across queues.
- Each context has its own frames in flight, and with timeline semaphores a busy context does not hold up another. `gir_after` orders a frame after another context's sync point.
- Passes, copies, fills and updates can run on compute and transfer queues, with the sync between queues added for you. An upload context on the transfer queue puts nothing on graphics when its images are concurrent.
- Graphics, compute and ray tracing on Vulkan, with dynamic rendering or render passes, and synchronization2 or the original barriers.
- Graphics and compute on WebGPU, through the standard `webgpu.h` of whichever implementation you link.
- A C11 API that C++ can use as is.

## A triangle

```c
GirDriver driver = gir_vulkan_driver(vulkan);
GirPipelineId triangle;
driver.create_pipeline(driver.user, &triangle_info, &triangle);
GirContext *context = gir_context_new(&driver);

// every frame
GirModule *frame;
gir_begin(context, &frame);
const GirValueId target =
    gir_acquire_next_image(frame, &swapchain, GIR_FORMAT_BGRA8_SRGB, GIR_SAMPLES_1, &extent);
// becomes the pass's load op
gir_clear(frame, target, &(GirClearValue){.color_f32 = {0.0f, 0.0f, 0.0f, 1.0f}});

const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COLOR_WRITE}};
gir_begin_rendering(frame, attachments, 1);
gir_bind_graphics_pipeline(frame, triangle);
gir_draw(frame, 3, 1);
gir_end_rendering(frame);

gir_present(frame, target);
gir_submit(context, NULL);
```

## Build

```sh
cmake -S . -B build -G Ninja
cmake --build build
cd build && ctest
```

The Vulkan driver is the `gir_vulkan` target and the WebGPU driver `gir_webgpu`. Point `GIR_WEBGPU_INCLUDE_DIR` at your WebGPU implementation's headers if they differ from the standard one in `third_party`. `test_webgpu` and `test_cpp_webgpu` run on [wgpu-native](https://github.com/gfx-rs/wgpu-native) and are skipped without it, `-DGIR_WGPU_NATIVE_LIBRARY=<path>` names the library.

The C++23 API in [bindings/cpp](bindings/cpp) is `gir_cpp` with the Vulkan driver, for `gir/vulkan.hpp`, and `gir_cpp_webgpu` with the WebGPU one, for `gir/webgpu.hpp`. The Rust crates are in [bindings/rust](bindings/rust), where WebGPU is behind the `webgpu` feature.

The WebGPU driver takes shaders as WGSL only. Write them in Slang to have one source for both drivers, `slangc -target wgsl` for WebGPU and `-target spirv` for Vulkan. It runs in browsers when built with Emscripten, see [examples/web](examples/web).

## License

Apache 2.0, see [LICENSE](LICENSE).
