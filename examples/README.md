# Examples

Not built by default, they fetch GLFW.

```
cmake -B build -DGIR_BUILD_EXAMPLES=ON
cmake --build build --target triangle
build/examples/triangle/triangle --frames 120   # without --frames it runs until the window closes
```

- `common/example.{h,c}` is the window, Vulkan device, gir context and swapchain, so an example is only its frame.
- `triangle/main.c` has a `TODO(you)` where the frame goes.
- A new example: add `examples/<name>/CMakeLists.txt` with `gir_add_example(<name> SOURCES main.c SHADERS a.vert a.frag b.slang)`, and `add_subdirectory(<name>)` in `examples/CMakeLists.txt`.
- Shaders (GLSL by extension, or `.slang`) compile to SPIR-V in the build tree, and the exe gets `GIR_EXAMPLE_SHADER_DIR` to load `<file>.spv` from, e.g. `triangle.vert.spv`. A `.slang` file is one `.spv` with every entry point, named as in the source.
