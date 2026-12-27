// the C++ API over the WebGPU driver: what gir/webgpu.hpp adds, and frames that use it
// every test has a device of its own, and fails on any error WebGPU reports
#include <array>
#include <cstdio>
#include <cstring>
#include <gir/webgpu.hpp>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

auto exercise_api(const gir::Driver& driver) -> void;

namespace {
// what CTest takes for a skipped test, unless GIR_REQUIRE_WEBGPU_TESTS makes it a failed one
constexpr int SKIPPED = 77;
constexpr u32 SIZE = 64;

int failures = 0;
int webgpu_errors = 0;
const char* current_test = "setup";

#define CHECK(condition)                                                                                               \
  do {                                                                                                                 \
    if (!(condition)) {                                                                                                \
      std::fprintf(stderr, "%s:%d: [%s] check failed: %s\n", __FILE__, __LINE__, current_test, #condition);            \
      failures++;                                                                                                      \
    }                                                                                                                  \
  } while (false)

// unwraps a result the test needs, a failure ends the test
template <typename T>
auto expect(gir::Result<T> result, const char* what) -> T {
  if (!result) {
    throw std::runtime_error(std::string(what) + " failed: " + std::string(gir::to_string(result.error())));
  }

  if constexpr (!std::is_void_v<T>) {
    return std::move(*result);
  }
}

auto to_text(WGPUStringView view) -> std::string {
  return view.length == WGPU_STRLEN ? std::string(view.data) : std::string(view.data, view.length);
}

auto on_error(const WGPUDevice*, WGPUErrorType type, WGPUStringView message, void*, void*) -> void {
  std::fprintf(stderr, "WebGPU error %d [%s]: %s\n", static_cast<int>(type), current_test, to_text(message).c_str());
  webgpu_errors++;
}

template <typename T>
struct Request {
  T value = nullptr;
  bool is_done = false;
};

class Gpu {
public:
  // null without a usable adapter
  static auto create() -> std::unique_ptr<Gpu> {
    auto gpu = std::make_unique<Gpu>();
    gpu->instance = wgpuCreateInstance(nullptr);
    if (gpu->instance == nullptr) {
      return nullptr;
    }

    Request<WGPUAdapter> adapter;
    WGPURequestAdapterCallbackInfo on_adapter = {};
    on_adapter.mode = WGPUCallbackMode_AllowProcessEvents;
    on_adapter.userdata1 = &adapter;
    on_adapter.callback = [](WGPURequestAdapterStatus, WGPUAdapter value, WGPUStringView, void* user, void*) {
      *static_cast<Request<WGPUAdapter>*>(user) = {value, true};
    };
    WGPURequestAdapterOptions options = {};
    options.powerPreference = WGPUPowerPreference_HighPerformance;
    wgpuInstanceRequestAdapter(gpu->instance, &options, on_adapter);
    gpu->finish(adapter);
    gpu->adapter = adapter.value;
    if (gpu->adapter == nullptr) {
      return nullptr;
    }

    Request<WGPUDevice> device;
    WGPURequestDeviceCallbackInfo on_device = {};
    on_device.mode = WGPUCallbackMode_AllowProcessEvents;
    on_device.userdata1 = &device;
    on_device.callback = [](WGPURequestDeviceStatus, WGPUDevice value, WGPUStringView, void* user, void*) {
      *static_cast<Request<WGPUDevice>*>(user) = {value, true};
    };
    WGPUDeviceDescriptor info = {};
    info.uncapturedErrorCallbackInfo.callback = on_error;
    wgpuAdapterRequestDevice(gpu->adapter, &info, on_device);
    gpu->finish(device);
    gpu->device = device.value;

    return gpu->device != nullptr ? std::move(gpu) : nullptr;
  }

  Gpu() = default;
  Gpu(const Gpu&) = delete;
  auto operator=(const Gpu&) -> Gpu& = delete;

  ~Gpu() {
    if (device != nullptr) {
      wgpuDeviceRelease(device);
    }

    if (adapter != nullptr) {
      wgpuAdapterRelease(adapter);
    }

    if (instance != nullptr) {
      wgpuInstanceRelease(instance);
    }
  }

  auto context() const -> gir::webgpu::WebgpuContext {
    return expect(gir::webgpu::WebgpuContext::create({.instance = instance, .device = device}), "WebgpuContext");
  }

  WGPUInstance instance = nullptr;
  WGPUAdapter adapter = nullptr;
  WGPUDevice device = nullptr;

private:
  template <typename T>
  auto finish(const Request<T>& request) const -> void {
    while (!request.is_done) {
      wgpuInstanceProcessEvents(instance);
    }
  }
};

auto host_buffer(const gir::Allocator& persistent, u64 size, gir::BufferUsage usage) -> gir::Buffer {
  return expect(
    persistent.allocate_buffer({.size = size, .usage = usage, .location = gir::MemoryLocation::GpuToCpu}),
    "allocate_buffer"
  );
}

auto read_words(const gir::Buffer& buffer) -> std::vector<u32> {
  std::vector<u32> words(static_cast<usize>(buffer.size / sizeof(u32)));
  std::memcpy(words.data(), buffer.mapped, words.size() * sizeof(u32));

  return words;
}

// submits the frame, and waits until the device is done with it
auto run(gir::Context& context, gir::Module& module) -> void {
  const gir::Submitted submitted = expect(module.submit(), "submit");
  expect(context.driver().wait(submitted.sync_point), "wait");
  CHECK(context.stats().record_errors == 0);
}

// needs no device
auto test_formats() -> void {
  CHECK(gir::webgpu::format(gir::Format::RGBA8Unorm) == WGPUTextureFormat_RGBA8Unorm);
  CHECK(gir::webgpu::format(gir::Format::BGRA8Srgb) == WGPUTextureFormat_BGRA8UnormSrgb);
  CHECK(gir::webgpu::format(gir::Format::RGB32Float) == WGPUTextureFormat_Undefined);
  CHECK(gir::webgpu::to_format(WGPUTextureFormat_Depth24Plus) == gir::Format::D24Plus);
  CHECK(gir::webgpu::to_format(WGPUTextureFormat_Undefined) == gir::Format::Undefined);
  CHECK(gir::webgpu::to_format(WGPUTextureFormat_Force32) == std::nullopt);
  // no two formats share a WebGPU one, so each comes back as itself
  for (u32 i = 0; i < GIR_FORMAT_COUNT; i++) {
    const auto format = static_cast<gir::Format>(i);
    const WGPUTextureFormat wgpu_format = gir::webgpu::format(format);
    CHECK(wgpu_format == WGPUTextureFormat_Undefined || gir::webgpu::to_format(wgpu_format) == format);
  }
}

// needs no device
auto test_shader_code() -> void {
  const std::vector<u32> words = {1, 2, 3};
  const std::string text = "wgsl!";
  const gir::ShaderCode from_words = words;
  const gir::ShaderCode from_text = text;
  const gir::ShaderCode from_literal = "wgsl";
  CHECK(from_words.data() == words.data() && from_words.size_bytes() == 12);
  CHECK(from_text.data() == text.data() && from_text.size_bytes() == 5);
  CHECK(from_literal.size_bytes() == 4);
  CHECK(gir::ShaderCode{}.data() == nullptr && gir::ShaderCode{}.size_bytes() == 0);
}

// its length is no multiple of 4, which text has no reason to be
constexpr std::string_view ADD_WGSL = R"(requires immediate_address_space;
struct Push { add: u32, count: u32 }
@group(0) @binding(0) var<storage, read_write> values: array<u32>;
var<immediate> push: Push;
@compute @workgroup_size(64)
fn main(@builtin(global_invocation_id) id: vec3<u32>) {
    if (id.x < push.count) { values[id.x] += push.add; }
}
)";
static_assert(ADD_WGSL.size() % 4 != 0);

auto add_pipeline(const gir::Driver& driver) -> gir::PipelineId {
  const std::array<gir::DescriptorBinding, 1> bindings = {{{
    .set = 0,
    .binding = 0,
    .descriptor_type = gir::DescriptorType::StorageBuffer,
    .usage = gir::DescriptorUsage::ReadWrite,
  }}};
  const std::array<gir::ShaderInfo, 1> shaders = {{{
    .stage = gir::ShaderStage::Compute,
    .code = ADD_WGSL,
    .reflection = {.bindings = bindings, .push_constant_size = 8, .local_size = {64, 1, 1}},
  }}};

  return expect(driver.create_pipeline({.name = "add", .shaders = shaders}), "create_pipeline");
}

auto test_compute_writes_an_imported_buffer(const Gpu& gpu) -> void {
  gir::webgpu::WebgpuContext webgpu = gpu.context();
  const gir::Driver driver = webgpu.driver();
  const gir::PipelineId pipeline = add_pipeline(driver);
  const gir::Allocator persistent = webgpu.allocator();
  const gir::Buffer buffer = host_buffer(persistent, 1000 * sizeof(u32), gir::BufferUsage::Storage);
  std::vector<u32> values(1000);
  for (u32 i = 0; i < values.size(); i++) {
    values[i] = i;
  }

  CHECK(buffer.write(0, gir::bytes_of(values)).has_value());
  {
    gir::Context context = expect(gir::Context::create(driver), "Context");
    for (u32 frame = 0; frame < 3; frame++) {
      gir::Module module = expect(context.begin(), "begin");
      const gir::ValueId id = module.import_buffer(buffer, gir::Access::HostWrite);
      module.begin_compute({{id, gir::Access::ComputeRW}})
        .bind_compute_pipeline(pipeline)
        .bind_buffer(0, 0, id)
        .push_constants(std::array<u32, 2>{7, 900})
        .dispatch(16)
        .end_compute();
      module.export_to(id, gir::Access::HostRead, gir::DomainFlag::Host);
      run(context, module);
    }

    CHECK(context.stats().misses == 1);
  }

  const std::vector<u32> read = read_words(buffer);
  u32 wrong = 0;
  for (u32 i = 0; i < read.size(); i++) {
    wrong += read[i] != (i < 900 ? i + 21 : i) ? 1 : 0;
  }

  CHECK(wrong == 0);
  persistent.free(buffer);
  expect(webgpu.wait_idle(), "wait_idle");
  driver.destroy_pipeline(pipeline);
}

constexpr std::string_view TEXTURED_WGSL = R"(
@group(0) @binding(0) var image: texture_2d<f32>;
@group(0) @binding(1) var linear: sampler;
@vertex fn vertex(@builtin(vertex_index) index: u32) -> @builtin(position) vec4<f32> {
    // the left half of the target
    var corners = array<vec2<f32>, 6>(
        vec2(-1.0, -1.0), vec2(0.0, -1.0), vec2(-1.0, 1.0),
        vec2(-1.0, 1.0), vec2(0.0, -1.0), vec2(0.0, 1.0));
    return vec4(corners[index], 0.0, 1.0);
}
@fragment fn fragment() -> @location(0) vec4<f32> {
    return textureSample(image, linear, vec2(0.5, 0.5));
}
)";

// draws a texture of the application's into another of its own, through its sampler
auto test_draws_with_wrapped_handles(const Gpu& gpu) -> void {
  const auto make_texture = [&gpu](WGPUTextureUsage usage) {
    WGPUTextureDescriptor info = {};
    info.usage = usage;
    info.dimension = WGPUTextureDimension_2D;
    info.size = {SIZE, SIZE, 1};
    info.format = WGPUTextureFormat_RGBA8Unorm;
    info.mipLevelCount = 1;
    info.sampleCount = 1;

    return wgpuDeviceCreateTexture(gpu.device, &info);
  };
  const auto image_info = [](gir::ImageUsage usage) {
    return gir::ImageInfo{
      .extent = {.width = SIZE, .height = SIZE, .depth = 1},
      .format = gir::Format::RGBA8Unorm,
      .usage = usage,
    };
  };
  const WGPUTexture source = make_texture(WGPUTextureUsage_TextureBinding | WGPUTextureUsage_RenderAttachment);
  const WGPUTexture target = make_texture(WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc);
  WGPUSamplerDescriptor sampler_info = {};
  sampler_info.maxAnisotropy = 1;
  const WGPUSampler sampler = wgpuDeviceCreateSampler(gpu.device, &sampler_info);
  WGPUBufferDescriptor buffer_info = {};
  buffer_info.usage = WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst;
  buffer_info.size = 256 + SIZE * SIZE * sizeof(u32);
  const WGPUBuffer between = wgpuDeviceCreateBuffer(gpu.device, &buffer_info);

  const gir::Image from = gir::webgpu::wrap_image(
    source,
    image_info(gir::ImageUsage::Sampled | gir::ImageUsage::ColorAttachment)
  );
  const gir::Image to = gir::webgpu::wrap_image(
    target,
    image_info(gir::ImageUsage::ColorAttachment | gir::ImageUsage::TransferSrc)
  );
  const gir::Buffer middle = gir::webgpu::wrap_buffer(between, 256, SIZE * SIZE * sizeof(u32));
  CHECK(gir::webgpu::image_handle(from) == source && gir::webgpu::image_handle(to) == target);
  CHECK(to.extent.width == SIZE && to.format == gir::Format::RGBA8Unorm);
  CHECK(gir::webgpu::buffer_handle(middle) == between && middle.offset == 256);
  const gir::Sampler external = gir::webgpu::sampler(sampler);
  CHECK(gir::webgpu::from_handle<WGPUSampler>(external.handle) == sampler);

  {
    gir::webgpu::WebgpuContext webgpu = gpu.context();
    // the driver stays where it is when its context moves
    const gir::Driver driver = webgpu.driver();
    const gir::webgpu::WebgpuContext moved = std::move(webgpu);
    CHECK(moved.driver() == driver);

    const std::array<gir::DescriptorBinding, 2> bindings = {{
      {
        .binding = 0,
        .descriptor_type = gir::DescriptorType::SampledImage,
        .usage = gir::DescriptorUsage::Sampled,
      },
      {.binding = 1, .descriptor_type = gir::DescriptorType::Sampler, .usage = gir::DescriptorUsage::Sampled},
    }};
    const std::array<gir::ShaderInfo, 2> shaders = {{
      {.stage = gir::ShaderStage::Vertex, .code = TEXTURED_WGSL, .entry_point = "vertex"},
      {
        .stage = gir::ShaderStage::Fragment,
        .code = TEXTURED_WGSL,
        .entry_point = "fragment",
        .reflection = {.bindings = bindings},
      },
    }};
    const gir::PipelineId pipeline = expect(
      driver.create_pipeline({.name = "textured", .shaders = shaders}),
      "create_pipeline"
    );
    const gir::Allocator persistent = moved.allocator();
    const gir::Buffer pixels = host_buffer(persistent, SIZE * SIZE * sizeof(u32), gir::BufferUsage::TransferDst);
    {
      gir::Context context = expect(gir::Context::create(driver), "Context");
      gir::Module module = expect(context.begin(), "begin");
      const gir::ValueId sampled = module.import_image(from, gir::Access::None);
      const gir::ValueId drawn = module.import_image(to, gir::Access::None);
      const gir::ValueId copied = module.import_buffer(middle, gir::Access::None);
      const gir::ValueId read = module.import_buffer(pixels, gir::Access::None);
      module.clear(sampled, gir::ClearValue::color(1.0f, 0.0f, 0.0f, 1.0f));
      module.clear(drawn, gir::ClearValue::color(0.0f, 0.0f, 1.0f, 1.0f));
      module.begin_rendering({{drawn, gir::Access::ColorRW}, {sampled, gir::Access::FragmentSampled}})
        .bind_graphics_pipeline(pipeline)
        .bind_image(0, 0, sampled)
        .bind_sampler(0, 1, external)
        .draw(6, 1)
        .end_rendering();
      module.copy_image_to_buffer(drawn, copied).copy_buffer(copied, read);
      run(context, module);
    }

    const std::vector<u32> read = read_words(pixels);
    CHECK(read[SIZE * 32 + 8] == 0xFF0000FFu);
    CHECK(read[SIZE * 32 + 56] == 0xFFFF0000u);
    persistent.free(pixels);
    expect(moved.wait_idle(), "wait_idle");
    driver.destroy_pipeline(pipeline);
  }

  wgpuBufferRelease(between);
  wgpuSamplerRelease(sampler);
  wgpuTextureRelease(target);
  wgpuTextureRelease(source);
}

auto test_what_webgpu_lacks_is_an_error(const Gpu& gpu) -> void {
  CHECK(!gir::webgpu::WebgpuContext::create({.instance = gpu.instance}).has_value());
  const gir::webgpu::WebgpuContext webgpu = gpu.context();
  const std::vector<u32> spirv = {0x07230203, 0x00010000, 0, 1, 0};
  const std::array<gir::ShaderInfo, 1> shaders = {{{.stage = gir::ShaderStage::Compute, .code = spirv}}};
  CHECK(
    webgpu.driver().create_pipeline({.name = "rejected on purpose", .shaders = shaders}) ==
    std::unexpected(gir::Error::Unsupported)
  );
}

// presenting itself is test_webgpu's to check, as it needs a window
auto test_swapchains_are_imported_and_released(const Gpu& gpu) -> void {
  const gir::webgpu::WebgpuContext webgpu = gpu.context();
  CHECK(
    webgpu.import_swapchain({.format = gir::Format::BGRA8Unorm, .extent = {SIZE, SIZE}}) ==
    std::unexpected(gir::Error::Driver)
  );

  // only kept until a frame acquires from it, which none does
  int place = 0;
  const auto surface = reinterpret_cast<WGPUSurface>(&place);
  const gir::Swapchain swapchain = expect(
    webgpu.import_swapchain({
      .surface = surface,
      .format = gir::Format::BGRA8Unorm,
      .extent = {SIZE, SIZE},
      .usage = gir::ImageUsage::ColorAttachment,
    }),
    "import_swapchain"
  );
  CHECK(gir::webgpu::from_handle<WGPUSurface>(swapchain.handle) == surface);
  webgpu.release_swapchain(swapchain);
}

struct NamedTest {
  const char* name;
  auto (*run)(const Gpu&) -> void;
};

// false when there is no device to run on
auto run_gpu_test(const NamedTest& test) -> bool {
  current_test = test.name;
  const std::unique_ptr<Gpu> gpu = Gpu::create();
  if (gpu == nullptr) {
    return false;
  }

  const int failures_before = failures;
  const int errors_before = webgpu_errors;
  try {
    test.run(*gpu);
  } catch (const std::exception& error) {
    std::fprintf(stderr, "[%s] threw: %s\n", test.name, error.what());
    failures++;
  }

  CHECK(webgpu_errors == errors_before);
  std::printf("%s %s\n", failures == failures_before ? "ok" : "FAILED", test.name);

  return true;
}
} // namespace

auto main(int argc, char** argv) -> int {
  (void)argv;
  test_formats();
  test_shader_code();

  const NamedTest tests[] = {
    {"compute_writes_an_imported_buffer", test_compute_writes_an_imported_buffer},
    {"draws_with_wrapped_handles", test_draws_with_wrapped_handles},
    {"what_webgpu_lacks_is_an_error", test_what_webgpu_lacks_is_an_error},
    {"swapchains_are_imported_and_released", test_swapchains_are_imported_and_released},
  };
  bool has_device = true;
  for (const NamedTest& test : tests) {
    has_device = run_gpu_test(test);
    if (!has_device) {
      std::printf("SKIP: no usable WebGPU adapter or device\n");
      break;
    }
  }

  // never true, it keeps the API test compiled and linked
  if (argc > 99) {
    exercise_api(gir::Driver{});
  }

  if (failures != 0) {
    std::fprintf(stderr, "%d checks failed\n", failures);

    return 1;
  }

  return has_device ? 0 : SKIPPED;
}
