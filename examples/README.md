# Examples

Not built by default, they fetch GLFW.

```
cmake -B build -DGIR_BUILD_EXAMPLES=ON
cmake --build build --target triangle
build/examples/triangle/triangle --frames 120   # without --frames it runs until the window closes
```

## In a browser

`web` draws the same triangle with WebGPU. It needs Emscripten and `slangc`, and builds without the other examples.

```
emcmake cmake -B build-web -DCMAKE_BUILD_TYPE=Release -DGIR_BUILD_EXAMPLES=ON
cmake --build build-web --target web
python3 -m http.server -d build-web/examples/web   # then open http://localhost:8000
```

Chromium on Linux may need `--enable-unsafe-webgpu --enable-features=Vulkan --use-angle=vulkan`.
