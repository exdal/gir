# Rust bindings

- `gir-sys`: the C library built with `cc`, plus committed bindgen output (`src/bindings.rs`, and `src/bindings_webgpu.rs` for the `webgpu` feature). To regenerate it, run `LIBCLANG_PATH=... cargo build -p gir-sys --features generate`. bindgen runs before the C compile and reads only the headers.
- `gir`: a thin, safe binding of the C API. It uses the same immediate model: record a frame with `begin`, then `submit` it, and the plan cache makes repeated shapes cheap. It has no variables and no record-once programs.

## Shape of the `gir` crate

- **Names follow C without the prefix.**
  - `gir_copy_buffer(module, ...)` becomes `module.copy_buffer(...)`.
  - `GirBufferInfo` becomes `BufferInfo`.
- **Enums are ash-style newtypes with associated consts**, e.g. `#[repr(transparent)] struct Format(GirFormat)` and `Format::RGBA8_UNORM`, so any value coming back from C is valid. Flag sets are `bitflags` types (`Access`, `Domain`, `ImageUsage`, ...) whose bits are gir's, checked by const asserts.
- **The core is API-neutral.** Everything Vulkan, including ash interop, lives in `gir::vulkan`, and everything WebGPU in `gir::webgpu`.
- **Generated code:** `gir/generate.py` writes the enum and flag types into `gir/src/generated.rs` from `gir-sys/src/bindings.rs`. Rerun it after regenerating `gir-sys`.
- **Ownership:**
  - `vulkan::VulkanContext` (`Rc`, `!Send`, because recording is not thread-safe) owns the `GirVulkanContext` and hands out a `Driver`. The `Driver` keeps the `VulkanContext` alive. It keeps the Vulkan interop only: `wrap_buffer`/`wrap_image`, the raw handles, and swapchains.
  - `VulkanContext::with_profiler(&info, Box<dyn Profiler>)` also owns a `Profiler`, which hears of every named pass as a submit records it, to write timestamps around it.
  - `Context::new(&Driver)` owns a `GirContext`.
  - `Program` and a standalone `Module::new()` free themselves on drop.
- **WebGPU:** the `webgpu` feature, off by default, adds `gir::webgpu`, shaped like `gir::vulkan` with a `WebgpuContext`.
  - It works on the handles of the standard `webgpu.h`, whose types and functions are in `gir::sys`. The `wgpu` crate's devices and textures are not such handles, and cannot be used with it.
  - The program links the implementation, such as [wgpu-native](https://github.com/gfx-rs/wgpu-native). Set `GIR_WGPU_NATIVE_LIB_DIR` to the directory of its library when building to have `gir-sys` link it.
  - Shaders are WGSL text: `ShaderInfo::new` takes a `&str` for WebGPU, as it takes SPIR-V words for Vulkan.
- **Allocation:** an `Allocator` is a `Copy` handle that is `Send + Sync`, since gir's allocation calls are thread-safe.
  - `Allocator::persistent(&driver)` gives memory that lives until `free_buffer`/`free_image`. A free is deferred until the work submitted and the frames begun so far are done, so it is safe right after a submit.
  - `module.frame_allocator()` gives memory that lives until the frame's work is done, and freeing it does nothing. It borrows the module, so it cannot outlive the frame. A standalone `Module::new()` has no frame and panics.
  - `allocate_buffer` and `allocate_image` return plain `Buffer`/`Image` values, and `upload(usage, &[T])` allocates `CPU_TO_GPU` memory and copies into it. A frame imports them like any other resource, so imports stay explicit.
  - Host-visible buffers come mapped. `Buffer::mapped_ptr()` is the raw address, and `slice` advances it. `Buffer::write`/`read` are bounds-checked copies, but `unsafe` because a `Buffer` is a `Copy` value with no lifetime, so a copy can outlive its memory or race another thread.
  - `Module::transient_buffer` is graph-owned device scratch and refuses host-visible locations.
- **Recording:**
  - `Context::begin(&mut self) -> Result<Module<'_>>` waits for the frame's ring slot.
  - `Module::submit(self) -> Result<Submitted>`, where `Submitted` holds the `SyncPoint` and whether the frame was suboptimal.
  - A `Module` dropped without `submit` records nothing, and the next `begin`, or the context's drop, aborts its frame.
- **Passes borrow the module:**
  - `module.begin_rendering(&[(id, Access::COLOR_RW)])` returns a `&mut RenderPass` that carries the pass-only methods (binds, state, push constants, draws, `record`). It points into the module, so a whole chain can be kept: `let pass = module.begin_rendering(..).with_name(..).bind_graphics_pipeline(..);`.
  - `end_rendering()` closes the chain: `.draw(3, 1).end_rendering();`. A pass that is never ended is a recording error, and so is using one after its end.
  - An end gives back the ids the pass was opened with, in the same order: `let [lit, albedo] = module.begin_rendering(&[..])...end_rendering();`. They are the same ids, which from there on mean the resources as the pass leaves them, so using them or the old names is the same. A pass opened over a slice or a `Vec` gives `()`, since its length is only known at run time.
  - `begin_compute` returns a `&mut ComputePass` the same way, and `end_compute` ends it.
  - Calls that are only valid between passes live on `Module`.
- **`record(closure)`:**
  - The closure is `FnMut(&mut Recorder) + 'c`, so it may borrow anything that outlives the module.
  - The module keeps it boxed until `submit` returns, because gir runs callbacks inside `gir_submit`.
  - A panic is caught in the C trampoline and resumed after `gir_submit` returns.
- **Errors:**
  - `gir::Error` mirrors `GirResult`'s errors.
  - `GIR_SUBOPTIMAL` is success, with a flag on `Submitted`.
  - A submit that fails after its work went out, such as `OutOfDate` from a present, still leaves the frame's point in `Context::last_sync_point` (and `Program::last_sync_point` for `execute`).
  - Recording errors still go to stderr from C. `Context::stats()` exposes `record_errors`.
- **Tests:** `cargo test -p gir` runs the GPU tests headless on a Vulkan 1.3 device (discrete first), with validation when the layer is installed, and skips them when there is no Vulkan. The SPIR-V in `gir/tests/shaders` is compiled from gir's `tests/shaders`, with the commands in `gir/tests/common/mod.rs`. `GIR_WGPU_NATIVE_LIB_DIR=<dir> cargo test -p gir --features webgpu` also runs the WebGPU ones, which need wgpu-native on the loader's path too and are skipped without an adapter.
- **Pipelines:** each `ShaderInfo` carries a `ShaderReflection` (bindings, push constant range, vertex inputs, local size) that the caller fills from its shader compiler's reflection, and gir merges the stages. A `PipelineInfo` without a vertex layout packs the vertex inputs into binding 0. gir never takes the interface from the shader's code.

## Not covered yet

- Ray tracing pipelines and `trace_rays`.
- Acceleration structure binds, builds, copies and property writes.
- Query pools.
- A log hook in C, so that recording errors reach the `log` crate instead of stderr.
