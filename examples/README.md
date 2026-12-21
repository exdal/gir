# Examples

Not built by default, they fetch GLFW.

```
cmake -B build -DGIR_BUILD_EXAMPLES=ON
cmake --build build --target triangle
build/examples/triangle/triangle --frames 120   # without --frames it runs until the window closes
```
