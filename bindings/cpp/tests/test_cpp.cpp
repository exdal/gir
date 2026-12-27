// the C++ API's unit checks, and headless GPU tests mirroring the Rust binding's, each on its own
// device and failing on any validation error
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <gir/vulkan.hpp>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

auto exercise_api(const gir::Driver& driver) -> void;

namespace {
int failures = 0;
int validation_errors = 0;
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

// the unit checks, which need no device

auto test_flags() -> void {
  using gir::Access;
  CHECK(Access::ColorRW == (Access::ColorRead | Access::ColorWrite));
  CHECK(gir::contains(Access::ComputeRW, Access::ComputeRead));
  CHECK(!gir::contains(Access::ComputeRead, Access::ComputeRW));
  CHECK(gir::intersects(Access::TransferRW, Access::CopyRead));
  CHECK(gir::is_empty(Access::ColorRead & Access::ColorWrite));
  CHECK(gir::difference(Access::ColorRW, Access::ColorWrite) == Access::ColorRead);
  CHECK((~Access::Empty & Access::HostRead) == Access::HostRead);
  gir::ImageUsage usage = gir::ImageUsage::ColorAttachment;
  usage |= gir::ImageUsage::TransferSrc;
  CHECK(std::to_underlying(usage) == (GIR_IMAGE_USAGE_COLOR_ATTACHMENT | GIR_IMAGE_USAGE_TRANSFER_SRC));
  CHECK(std::to_underlying(Access::Writes) == GIR_ACCESS_WRITES);
  CHECK(gir::to_string(gir::Format::RGBA8Unorm) == "RGBA8Unorm");
  CHECK(gir::to_string(gir::Format::D32FloatS8Uint) == "D32FloatS8Uint");
  CHECK(gir::to_string(gir::Samples::e4) == "e4");
  CHECK(gir::to_string(gir::Error::Timeout) == "timed out");
  CHECK(gir::detail::check(GIR_SUBOPTIMAL).has_value());
  CHECK(gir::detail::check(GIR_ERROR_OUT_OF_DATE).error() == gir::Error::OutOfDate);
}

auto test_values() -> void {
  const auto clear = std::bit_cast<GirClearValue>(gir::ClearValue::color(0.25f, 0.5f, 0.75f, 1.0f));
  CHECK(clear.color_f32[0] == 0.25f && clear.color_f32[3] == 1.0f);
  const auto depth = std::bit_cast<GirClearValue>(gir::ClearValue::depth_stencil(0.5f, 7));
  CHECK(depth.depth_stencil.depth == 0.5f && depth.depth_stencil.stencil == 7);
  const auto signed_color = std::bit_cast<GirClearValue>(gir::ClearValue::color_i32({-1, 2, -3, 4}));
  CHECK(signed_color.color_i32[0] == -1 && signed_color.color_i32[2] == -3);

  const gir::Rect2DSpec absolute = gir::Rect2DSpec::absolute(-4, 2, 30, 40);
  const auto raw_absolute = std::bit_cast<GirRect2DSpec>(absolute);
  CHECK(raw_absolute.kind == GIR_RECT2D_ABSOLUTE);
  CHECK(raw_absolute.data.absolute.rect.x == -4 && raw_absolute.data.absolute.rect.height == 40);
  CHECK(absolute.as_absolute() == (gir::Rect2D{-4, 2, 30, 40}));
  CHECK(!absolute.as_relative());
  const gir::Rect2DSpec relative = gir::Rect2DSpec::relative(0.5f, 0.0f, 0.5f, 1.0f);
  CHECK(std::bit_cast<GirRect2DSpec>(relative).data.relative.x == 0.5f);
  CHECK(relative.resolve({0, 0, 64, 32}) == (gir::Rect2D{32, 0, 32, 32}));
  CHECK(gir::Rect2DSpec::framebuffer().resolve({0, 0, 8, 8}) == (gir::Rect2D{0, 0, 8, 8}));

  const auto flag = std::bit_cast<GirSpecValue>(gir::SpecValue::from(true));
  CHECK(flag.kind == GIR_SPEC_VALUE_BOOL && flag.as_bool);
  const auto negative = std::bit_cast<GirSpecValue>(gir::SpecValue::from(-3));
  CHECK(negative.kind == GIR_SPEC_VALUE_I32 && negative.as_i32 == -3);
  const auto single = std::bit_cast<GirSpecValue>(gir::SpecValue::from(1.5f));
  CHECK(single.kind == GIR_SPEC_VALUE_F32 && single.as_f32 == 1.5f);
  const auto wide = std::bit_cast<GirSpecValue>(gir::SpecValue::from(2.25));
  CHECK(wide.kind == GIR_SPEC_VALUE_F64 && wide.as_f64 == 2.25);

  const auto whole = std::bit_cast<GirSubresource>(gir::Subresource::whole());
  CHECK(whole.level_count == GIR_REMAINING && whole.layer_count == GIR_REMAINING);
  const gir::Buffer buffer = {.external = {.handle = 1}, .offset = 16, .size = 64};
  CHECK(buffer.slice(16, 32) == (gir::Buffer{.external = {.handle = 1}, .offset = 32, .size = 32}));
  CHECK(buffer.slice(16)->size == 48);
  CHECK(!buffer.slice(65));
  CHECK(!buffer.slice(32, 33));
  CHECK(buffer.mapped_span().empty());
  std::array<u8, 4> bytes = {};
  CHECK(buffer.write(0, bytes) == std::unexpected(gir::Error::NotMapped));

  // a mapped range slices with its mapping, and host access stays within it
  std::array<u32, 4> words = {1, 2, 3, 4};
  const gir::Buffer mapped = {.external = {.handle = 1}, .size = sizeof(words), .mapped = words.data()};
  CHECK(mapped.mapped_span().size() == sizeof(words));
  const gir::Buffer tail = *mapped.slice(8);
  CHECK(tail.mapped == static_cast<void*>(&words[2]) && tail.offset == 8 && tail.size == 8);
  CHECK(tail.write(4, gir::bytes_of(u32{9})).has_value());
  CHECK(words[3] == 9);
  CHECK(tail.read(0, bytes).has_value() && bytes[0] == 3);
  CHECK(tail.read(6, bytes) == std::unexpected(gir::Error::OutOfBounds));
}

// an end gives back what its pass was opened with, and only an array's length is known to the compiler
auto test_ends_give_the_ids_back() -> void {
  gir::Module module;
  const gir::ValueId image = module.transient_image({
    .extent = {.width = 16, .height = 16, .depth = 1},
    .format = gir::Format::RGBA8Unorm,
    .usage = gir::ImageUsage::ColorAttachment | gir::ImageUsage::Sampled | gir::ImageUsage::Storage,
  });
  const gir::ValueId buffer = module.transient_buffer({.size = 64, .usage = gir::BufferUsage::Storage});

  const auto [sampled, written] = module
                                    .begin_compute(
                                      {{image, gir::Access::ComputeSampled}, {buffer, gir::Access::ComputeWrite}}
                                    )
                                    .dispatch(1)
                                    .end_compute();
  CHECK(sampled == image && written == buffer);

  auto pass = module.begin_rendering({{image, gir::Access::ColorRW}}).with_name("kept");
  const std::array<gir::ValueId, 1> drawn = pass.end_rendering();
  CHECK(drawn[0] == image);

  const auto [read, target] = module
                                .begin_rendering_area(
                                  {{buffer, gir::Access::VertexRead}, {image, gir::Access::ColorRW}},
                                  {.width = 8, .height = 8}
                                )
                                .end_rendering();
  CHECK(read == buffer && target == image);

  const std::vector<gir::ResourceAccess> list = {{buffer, gir::Access::ComputeRW}};
  auto over_list = module.begin_compute(list);
  static_assert(std::is_void_v<decltype(over_list.end_compute())>);
  over_list.end_compute();
}

auto test_standalone_without_driver() -> void {
  gir::Module module;
  CHECK(module.is_standalone());
  CHECK(module.submit() == std::unexpected(gir::Error::InvalidProgram));
  const gir::ValueId buffer = module.transient_buffer({.size = 64, .usage = gir::BufferUsage::Storage});
  CHECK(gir::is_valid(buffer));
  module.begin_compute({{buffer, gir::Access::ComputeRW}}).dispatch(1).end_compute();

  gir::Module moved = std::move(module);
  bool threw = false;
  try {
    (void)module.raw();
  } catch (const std::logic_error&) {
    threw = true;
  }

  CHECK(threw);
  CHECK(moved.raw() != nullptr);
}

// the GPU tests

constexpr u32 SIZE = 64;

struct Push {
  std::array<f32, 4> color = {};
  std::array<f32, 4> offset = {};
};

constexpr Push RED = {.color = {1.0f, 0.0f, 0.0f, 1.0f}};
constexpr std::array<f32, 4> BLUE = {0.0f, 0.0f, 1.0f, 1.0f};
using Rgba = std::array<u8, 4>;
constexpr Rgba RED_PIXEL = {255, 0, 0, 255};
constexpr Rgba BLUE_PIXEL = {0, 0, 255, 255};

VKAPI_ATTR auto VKAPI_CALL on_message(
  VkDebugUtilsMessageSeverityFlagBitsEXT severity,
  VkDebugUtilsMessageTypeFlagsEXT types,
  const VkDebugUtilsMessengerCallbackDataEXT* data,
  void* user
) -> VkBool32 {
  (void)types;
  (void)user;
  if ((severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) != 0) {
    std::fprintf(stderr, "validation error [%s]: %s\n", current_test, data->pMessage);
    validation_errors++;
  }

  return VK_FALSE;
}

auto has_layer(const char* name) -> bool {
  u32 len = 0;
  vkEnumerateInstanceLayerProperties(&len, nullptr);
  std::vector<VkLayerProperties> layers(len);
  vkEnumerateInstanceLayerProperties(&len, layers.data());
  for (const VkLayerProperties& layer : layers) {
    if (std::strcmp(layer.layerName, name) == 0) {
      return true;
    }
  }

  return false;
}

auto has_instance_extension(const char* name) -> bool {
  u32 len = 0;
  vkEnumerateInstanceExtensionProperties(nullptr, &len, nullptr);
  std::vector<VkExtensionProperties> extensions(len);
  vkEnumerateInstanceExtensionProperties(nullptr, &len, extensions.data());
  for (const VkExtensionProperties& extension : extensions) {
    if (std::strcmp(extension.extensionName, name) == 0) {
      return true;
    }
  }

  return false;
}

auto read_words(const char* name) -> std::vector<u32> {
  const std::string path = std::string(GIR_TEST_SHADER_DIR) + "/" + name;
  std::ifstream file(path, std::ios::binary | std::ios::ate);
  if (!file) {
    throw std::runtime_error("cannot open " + path);
  }

  const auto size = static_cast<usize>(file.tellg());
  std::vector<u32> words(size / sizeof(u32));
  file.seekg(0);
  file.read(reinterpret_cast<char*>(words.data()), static_cast<std::streamsize>(words.size() * sizeof(u32)));

  return words;
}

// a headless Vulkan 1.3 device, with validation when the layer is present
class Gpu {
public:
  static auto create() -> std::unique_ptr<Gpu> {
    auto gpu = std::unique_ptr<Gpu>(new Gpu());
    if (!gpu->init()) {
      return nullptr;
    }

    return gpu;
  }

  Gpu(const Gpu&) = delete;
  auto operator=(const Gpu&) -> Gpu& = delete;

  ~Gpu() {
    if (device_ != VK_NULL_HANDLE) {
      vkDeviceWaitIdle(device_);
      vkDestroyDevice(device_, nullptr);
    }

    if (messenger_ != VK_NULL_HANDLE) {
      const auto destroy = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
        vkGetInstanceProcAddr(instance_, "vkDestroyDebugUtilsMessengerEXT")
      );
      destroy(instance_, messenger_, nullptr);
    }

    if (instance_ != VK_NULL_HANDLE) {
      vkDestroyInstance(instance_, nullptr);
    }
  }

  // a gir context over the device: dynamic rendering, descriptor sets, everything the device has
  auto context(const gir::vulkan::Profiler& profiler = {}) const -> gir::vulkan::VulkanContext {
    gir::VulkanFeature features = gir::VulkanFeature::Synchronization2 | gir::VulkanFeature::RenderPass2 |
                                  gir::VulkanFeature::TimelineSemaphore | gir::VulkanFeature::BufferDeviceAddress;
    if (messenger_ != VK_NULL_HANDLE) {
      features |= gir::VulkanFeature::DebugUtils;
    }

    return expect(
      gir::vulkan::VulkanContext::create({
        .instance = instance_,
        .physical_device = physical_device_,
        .device = device_,
        .get_instance_proc_addr = vkGetInstanceProcAddr,
        .graphics = {.queue = queue_, .family = family_},
        .features = features,
        .frames_in_flight = 2,
        .profiler = profiler,
      }),
      "VulkanContext::create"
    );
  }

private:
  Gpu() = default;

  auto init() -> bool {
    constexpr const char* validation = "VK_LAYER_KHRONOS_validation";
    const bool has_validation = has_layer(validation);
    const bool has_debug_utils = has_instance_extension(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    if (!has_validation) {
      std::printf("note: %s is missing, running without validation\n", validation);
    }

    VkDebugUtilsMessengerCreateInfoEXT messenger_info = {};
    messenger_info.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
    messenger_info.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                                     VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    messenger_info.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                                 VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                                 VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
    messenger_info.pfnUserCallback = on_message;

    VkApplicationInfo app = {};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "gir-cpp-tests";
    app.apiVersion = VK_API_VERSION_1_3;
    const char* layers[] = {validation};
    const char* extensions[] = {VK_EXT_DEBUG_UTILS_EXTENSION_NAME};
    VkInstanceCreateInfo instance_info = {};
    instance_info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    instance_info.pApplicationInfo = &app;
    instance_info.enabledLayerCount = has_validation ? 1 : 0;
    instance_info.ppEnabledLayerNames = layers;
    instance_info.enabledExtensionCount = has_debug_utils ? 1 : 0;
    instance_info.ppEnabledExtensionNames = extensions;
    if (has_debug_utils) {
      instance_info.pNext = &messenger_info;
    }

    if (vkCreateInstance(&instance_info, nullptr, &instance_) != VK_SUCCESS) {
      instance_ = VK_NULL_HANDLE;
      std::printf("SKIP: no Vulkan 1.3 instance\n");

      return false;
    }

    if (has_debug_utils) {
      const auto create = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
        vkGetInstanceProcAddr(instance_, "vkCreateDebugUtilsMessengerEXT")
      );
      create(instance_, &messenger_info, nullptr, &messenger_);
    }

    if (!pick_device()) {
      std::printf("SKIP: no Vulkan 1.3 device with a graphics queue and the features gir needs\n");

      return false;
    }

    const f32 priority = 1.0f;
    VkDeviceQueueCreateInfo queue_info = {};
    queue_info.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queue_info.queueFamilyIndex = family_;
    queue_info.queueCount = 1;
    queue_info.pQueuePriorities = &priority;
    VkPhysicalDeviceVulkan13Features features13 = {};
    features13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
    features13.synchronization2 = VK_TRUE;
    features13.dynamicRendering = VK_TRUE;
    features13.maintenance4 = VK_TRUE;
    VkPhysicalDeviceVulkan12Features features12 = {};
    features12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    features12.pNext = &features13;
    features12.timelineSemaphore = VK_TRUE;
    features12.bufferDeviceAddress = VK_TRUE;
    VkDeviceCreateInfo device_info = {};
    device_info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    device_info.pNext = &features12;
    device_info.queueCreateInfoCount = 1;
    device_info.pQueueCreateInfos = &queue_info;
    if (vkCreateDevice(physical_device_, &device_info, nullptr, &device_) != VK_SUCCESS) {
      device_ = VK_NULL_HANDLE;
      std::printf("SKIP: the Vulkan device failed to create\n");

      return false;
    }

    vkGetDeviceQueue(device_, family_, 0, &queue_);

    return true;
  }

  // a Vulkan 1.3 device with a graphics and compute queue and the features the tests use,
  // discrete first
  auto pick_device() -> bool {
    u32 len = 0;
    vkEnumeratePhysicalDevices(instance_, &len, nullptr);
    std::vector<VkPhysicalDevice> devices(len);
    vkEnumeratePhysicalDevices(instance_, &len, devices.data());
    bool is_best_discrete = false;
    for (VkPhysicalDevice device : devices) {
      VkPhysicalDeviceProperties properties = {};
      vkGetPhysicalDeviceProperties(device, &properties);
      if (properties.apiVersion < VK_API_VERSION_1_3) {
        continue;
      }

      VkPhysicalDeviceVulkan13Features features13 = {};
      features13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
      VkPhysicalDeviceVulkan12Features features12 = {};
      features12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
      features12.pNext = &features13;
      VkPhysicalDeviceFeatures2 features = {};
      features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
      features.pNext = &features12;
      vkGetPhysicalDeviceFeatures2(device, &features);
      const bool is_capable = features12.timelineSemaphore && features12.bufferDeviceAddress &&
                              features13.synchronization2 && features13.dynamicRendering && features13.maintenance4;
      if (!is_capable) {
        continue;
      }

      u32 families_len = 0;
      vkGetPhysicalDeviceQueueFamilyProperties(device, &families_len, nullptr);
      std::vector<VkQueueFamilyProperties> families(families_len);
      vkGetPhysicalDeviceQueueFamilyProperties(device, &families_len, families.data());
      std::optional<u32> family;
      for (u32 i = 0; i < families_len; i++) {
        const VkQueueFlags flags = families[i].queueFlags;
        if ((flags & VK_QUEUE_GRAPHICS_BIT) != 0 && (flags & VK_QUEUE_COMPUTE_BIT) != 0) {
          family = i;
          break;
        }
      }

      if (!family) {
        continue;
      }

      const bool is_discrete = properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
      if (physical_device_ == VK_NULL_HANDLE || (is_discrete && !is_best_discrete)) {
        physical_device_ = device;
        family_ = *family;
        is_best_discrete = is_discrete;
      }
    }

    return physical_device_ != VK_NULL_HANDLE;
  }

  VkInstance instance_ = VK_NULL_HANDLE;
  VkDebugUtilsMessengerEXT messenger_ = VK_NULL_HANDLE;
  VkPhysicalDevice physical_device_ = VK_NULL_HANDLE;
  VkDevice device_ = VK_NULL_HANDLE;
  VkQueue queue_ = VK_NULL_HANDLE;
  u32 family_ = 0;
};

// add.comp: a storage buffer of words, and {add, count} push constants
auto add_pipeline(const gir::Driver& driver) -> gir::PipelineId {
  const std::vector<u32> code = read_words("add.comp.spv");
  const std::array<gir::DescriptorBinding, 1> bindings = {{
    {
      .set = 0,
      .binding = 0,
      .descriptor_type = gir::DescriptorType::StorageBuffer,
      .usage = gir::DescriptorUsage::ReadWrite,
    },
  }};
  const std::array<gir::ShaderInfo, 1> shaders = {{
    {
      .stage = gir::ShaderStage::Compute,
      .code = code,
      .reflection = {.bindings = bindings, .push_constant_size = 8, .local_size = {64, 1, 1}},
    },
  }};

  return expect(driver.create_pipeline({.name = "add", .shaders = shaders}), "create_pipeline");
}

// tri.vert and color.frag: a vec3 position at location 0, and a 32-byte push block both stages share
auto triangle_pipeline(const gir::Driver& driver) -> gir::PipelineId {
  const std::vector<u32> vertex = read_words("tri.vert.spv");
  const std::vector<u32> fragment = read_words("color.frag.spv");
  const std::array<gir::VertexInput, 1> inputs = {{{.location = 0, .format = gir::Format::RGB32Float}}};
  // no vertex layout, so gir packs the inputs into binding 0
  const std::array<gir::ShaderInfo, 2> shaders = {{
    {
      .stage = gir::ShaderStage::Vertex,
      .code = vertex,
      .reflection = {.push_constant_size = sizeof(Push), .vertex_inputs = inputs},
    },
    {
      .stage = gir::ShaderStage::Fragment,
      .code = fragment,
      .reflection = {.push_constant_size = sizeof(Push)},
    },
  }};

  return expect(driver.create_pipeline({.name = "triangle", .shaders = shaders}), "create_pipeline");
}

// a persistent buffer the host reads back
auto host_buffer(const gir::Allocator& persistent, u64 size, gir::BufferUsage usage, std::string_view name)
  -> gir::Buffer {
  return expect(
    persistent.allocate_buffer({.size = size, .usage = usage, .location = gir::MemoryLocation::GpuToCpu, .name = name}),
    "allocate_buffer"
  );
}

auto read_u32s(const gir::Buffer& buffer, usize count) -> std::vector<u32> {
  std::vector<u32> words(count);
  expect(buffer.read(0, gir::writable_bytes_of(words)), "read");

  return words;
}

auto read_pixels(const gir::Buffer& buffer) -> std::vector<u8> {
  std::vector<u8> bytes(static_cast<usize>(SIZE) * SIZE * 4);
  expect(buffer.read(0, bytes), "read");

  return bytes;
}

auto pixel(const std::vector<u8>& pixels, u32 x, u32 y) -> Rgba {
  const usize at = (static_cast<usize>(y) * SIZE + x) * 4;

  return {pixels[at], pixels[at + 1], pixels[at + 2], pixels[at + 3]};
}

// records add.comp over buffer, adding add to its first count words
auto record_add(gir::Module& module, const gir::Buffer& buffer, gir::PipelineId pipeline, u32 add, u32 count) -> void {
  const gir::ValueId values = module.import_buffer(buffer, gir::Access::HostWrite);
  module.begin_compute({{values, gir::Access::ComputeRW}})
    .with_name("add")
    .bind_compute_pipeline(pipeline)
    .bind_buffer(0, 0, values)
    .push_constants(std::array<u32, 2>{add, count})
    .dispatch((count + 63) / 64)
    .end_compute();
  module.export_to(values, gir::Access::HostRead, gir::DomainFlag::Host);
}

using Vertex = std::array<f32, 3>;

// a triangle vertex buffer, two side by side when two is set
auto triangles(const gir::Allocator& persistent, bool two) -> gir::Buffer {
  const std::vector<Vertex> one = {{-0.5f, -0.5f, 0.0f}, {0.5f, -0.5f, 0.0f}, {0.0f, 0.5f, 0.0f}};
  const std::vector<Vertex> pair = {
    {-0.9f, -0.5f, 0.0f},
    {-0.1f, -0.5f, 0.0f},
    {-0.5f, 0.5f, 0.0f},
    {0.1f, -0.5f, 0.0f},
    {0.9f, -0.5f, 0.0f},
    {0.5f, 0.5f, 0.0f},
  };
  const std::vector<Vertex>& vertices = two ? pair : one;
  const gir::Buffer buffer = expect(
    persistent.allocate_buffer({
      .size = vertices.size() * sizeof(Vertex),
      .usage = gir::BufferUsage::Vertex,
      .location = gir::MemoryLocation::CpuToGpu,
      .name = "triangles",
    }),
    "allocate_buffer"
  );
  expect(buffer.write(0, gir::bytes_of(vertices)), "write");

  return buffer;
}

auto target_info() -> gir::ImageInfo {
  return {
    .extent = {.width = SIZE, .height = SIZE, .depth = 1},
    .format = gir::Format::RGBA8Unorm,
    .usage = gir::ImageUsage::ColorAttachment | gir::ImageUsage::TransferSrc,
    .location = gir::MemoryLocation::GpuOnly,
    .name = "target",
  };
}

auto test_compute_writes_an_imported_buffer(const Gpu& gpu) -> void {
  gir::vulkan::VulkanContext vulkan = gpu.context();
  const gir::Driver driver = vulkan.driver();
  const gir::Allocator persistent = vulkan.allocator();
  const gir::PipelineId add = add_pipeline(driver);
  const u32 count = 1000;
  const gir::Buffer buffer = host_buffer(persistent, u64{count} * 4, gir::BufferUsage::Storage, "values");
  std::vector<u32> initial(count);
  for (u32 i = 0; i < count; i++) {
    initial[i] = i;
  }

  expect(buffer.write(0, gir::bytes_of(initial)), "write");

  {
    gir::Context context = expect(gir::Context::create(driver), "Context::create");
    gir::Module module = expect(context.begin(), "begin");
    record_add(module, buffer, add, 7, count);
    const gir::Submitted submitted = expect(module.submit(), "submit");
    CHECK(!submitted.suboptimal);
    CHECK(context.last_sync_point() == submitted.sync_point);
    expect(driver.wait(submitted.sync_point), "wait");

    const std::vector<u32> values = read_u32s(buffer, count);
    bool is_added = true;
    for (u32 i = 0; i < count; i++) {
      is_added = is_added && values[i] == i + 7;
    }

    CHECK(is_added);
    CHECK(context.stats().record_errors == 0);
  }

  driver.destroy_pipeline(add);
  persistent.free(buffer);
}

auto test_render_pass_draws_into_a_transient_image(const Gpu& gpu) -> void {
  gir::vulkan::VulkanContext vulkan = gpu.context();
  const gir::Driver driver = vulkan.driver();
  const gir::Allocator persistent = vulkan.allocator();
  const gir::PipelineId triangle = triangle_pipeline(driver);
  const gir::Buffer vertex_buffer = triangles(persistent, false);
  const gir::Buffer readback = host_buffer(persistent, u64{SIZE} * SIZE * 4, gir::BufferUsage::TransferDst, "readback");

  {
    gir::Context context = expect(gir::Context::create(driver), "Context::create");
    gir::Module module = expect(context.begin(), "begin");
    const gir::ValueId target = module.transient_image(target_info());
    const gir::ValueId vertices = module.import_buffer(vertex_buffer, gir::Access::HostWrite);
    const gir::ValueId pixels = module.import_buffer(readback, gir::Access::None);
    module.clear(target, gir::ClearValue::color(BLUE));
    module.begin_rendering({{target, gir::Access::ColorRW}, {vertices, gir::Access::AttributeRead}})
      .with_name("triangle")
      .bind_graphics_pipeline(triangle)
      .bind_vertex_buffer(0, vertices)
      .push_constants(RED)
      .draw(3, 1)
      .end_rendering();
    module.copy_image_to_buffer(target, pixels);
    module.export_to(pixels, gir::Access::HostRead, gir::DomainFlag::Host);
    const gir::Submitted submitted = expect(module.submit(), "submit");
    expect(driver.wait(submitted.sync_point), "wait");

    const std::vector<u8> bytes = read_pixels(readback);
    CHECK(pixel(bytes, SIZE / 2, SIZE / 2) == RED_PIXEL);
    CHECK(pixel(bytes, 0, 0) == BLUE_PIXEL);
    CHECK(context.stats().record_errors == 0);
  }

  driver.destroy_pipeline(triangle);
  persistent.free(vertex_buffer);
  persistent.free(readback);
}

auto test_a_pass_kept_from_a_chain_draws_until_it_ends(const Gpu& gpu) -> void {
  gir::vulkan::VulkanContext vulkan = gpu.context();
  const gir::Driver driver = vulkan.driver();
  const gir::Allocator persistent = vulkan.allocator();
  const gir::PipelineId triangle = triangle_pipeline(driver);
  const gir::Buffer vertex_buffer = triangles(persistent, true);
  const gir::Buffer readback = host_buffer(persistent, u64{SIZE} * SIZE * 4, gir::BufferUsage::TransferDst, "readback");

  {
    gir::Context context = expect(gir::Context::create(driver), "Context::create");
    gir::Module module = expect(context.begin(), "begin");
    const gir::ValueId target = module.transient_image(target_info());
    const gir::ValueId vertices = module.import_buffer(vertex_buffer, gir::Access::HostWrite);
    const gir::ValueId pixels = module.import_buffer(readback, gir::Access::None);
    module.clear(target, gir::ClearValue::color(BLUE));
    auto pass = module.begin_rendering({{target, gir::Access::ColorRW}, {vertices, gir::Access::AttributeRead}})
                  .with_name("triangles")
                  .bind_graphics_pipeline(triangle)
                  .bind_vertex_buffer(0, vertices)
                  .push_constants(RED);
    static_assert(std::is_same_v<decltype(pass), gir::RenderPass<2>>);
    static_assert(std::is_same_v<decltype(pass.draw(3, 1)), gir::RenderPass<2>&>);
    for (const u32 first_vertex : {0u, 3u}) {
      pass.draw_range(3, 1, first_vertex, 0);
    }

    pass.end_rendering();
    // the end gives the ids back, and they stand for what the pass left in them
    const auto [drawn] = module.begin_rendering({{target, gir::Access::ColorRW}}).with_name("empty").end_rendering();
    module.copy_image_to_buffer(drawn, pixels);
    module.export_to(pixels, gir::Access::HostRead, gir::DomainFlag::Host);
    const gir::Submitted submitted = expect(module.submit(), "submit");
    expect(driver.wait(submitted.sync_point), "wait");

    const std::vector<u8> bytes = read_pixels(readback);
    CHECK(pixel(bytes, SIZE / 4, SIZE / 2) == RED_PIXEL);
    CHECK(pixel(bytes, SIZE * 3 / 4, SIZE / 2) == RED_PIXEL);
    CHECK(pixel(bytes, SIZE / 2, SIZE / 2) == BLUE_PIXEL);
    CHECK(context.stats().record_errors == 0);
  }

  driver.destroy_pipeline(triangle);
  persistent.free(vertex_buffer);
  persistent.free(readback);
}

auto test_a_pass_never_ended_is_a_recording_error(const Gpu& gpu) -> void {
  gir::vulkan::VulkanContext vulkan = gpu.context();
  const gir::Driver driver = vulkan.driver();

  {
    gir::Context context = expect(gir::Context::create(driver), "Context::create");
    gir::Module module = expect(context.begin(), "begin");
    const gir::ValueId scratch = module.transient_buffer({.size = 64, .usage = gir::BufferUsage::TransferDst});
    int calls = 0;
    module.fill_buffer(scratch, 0).keep(scratch);
    {
      // leaving the scope ends nothing
      auto pass = module.begin_compute({{scratch, gir::Access::ComputeRW}});
      pass.record([&calls](gir::Recorder&) { calls++; });
    }

    const gir::Submitted submitted = expect(module.submit(), "submit");
    expect(driver.wait(submitted.sync_point), "wait");
    CHECK(calls == 0);
    CHECK(context.stats().record_errors == 1);
  }
}

auto test_record_lambda_draws_through_the_recorder(const Gpu& gpu) -> void {
  gir::vulkan::VulkanContext vulkan = gpu.context();
  const gir::Driver driver = vulkan.driver();
  const gir::Allocator persistent = vulkan.allocator();
  const gir::PipelineId triangle = triangle_pipeline(driver);
  const gir::Buffer vertex_buffer = triangles(persistent, true);
  const gir::Buffer readback = host_buffer(persistent, u64{SIZE} * SIZE * 4, gir::BufferUsage::TransferDst, "readback");

  // first vertex and vertex count per draw, which the lambda reads by reference
  const std::vector<std::array<u32, 2>> draws = {{0, 3}, {3, 3}};
  int calls = 0;
  {
    gir::Context context = expect(gir::Context::create(driver), "Context::create");
    gir::Module module = expect(context.begin(), "begin");
    const gir::ValueId target = module.transient_image(target_info());
    const gir::ValueId vertices = module.import_buffer(vertex_buffer, gir::Access::HostWrite);
    const gir::ValueId pixels = module.import_buffer(readback, gir::Access::None);
    module.clear(target, gir::ClearValue::color(BLUE));
    module.begin_rendering({{target, gir::Access::ColorRW}, {vertices, gir::Access::AttributeRead}})
      .bind_graphics_pipeline(triangle)
      .push_constants(RED)
      .record([&](gir::Recorder& recorder) {
        calls++;
        const gir::Rect2D area = recorder.render_area();
        CHECK(area.width == SIZE && area.height == SIZE);
        const std::optional<gir::Buffer> buffer = recorder.buffer(vertices);
        CHECK(buffer.has_value());
        if (!buffer) {
          return;
        }

        recorder.bind_vertex_buffer(0, *buffer);
        for (const auto& [first, vertex_count] : draws) {
          recorder.draw(vertex_count, 1, first, 0);
        }
      })
      .end_rendering();
    module.copy_image_to_buffer(target, pixels);
    module.export_to(pixels, gir::Access::HostRead, gir::DomainFlag::Host);
    const gir::Submitted submitted = expect(module.submit(), "submit");
    expect(driver.wait(submitted.sync_point), "wait");
    CHECK(calls == 1);

    // the triangles' centers, and the gap between them
    const std::vector<u8> bytes = read_pixels(readback);
    CHECK(pixel(bytes, SIZE / 4, SIZE / 2) == RED_PIXEL);
    CHECK(pixel(bytes, SIZE * 3 / 4, SIZE / 2) == RED_PIXEL);
    CHECK(pixel(bytes, SIZE / 2, SIZE / 2) == BLUE_PIXEL);
  }

  driver.destroy_pipeline(triangle);
  persistent.free(vertex_buffer);
  persistent.free(readback);
}

auto test_exception_in_record_surfaces_from_submit(const Gpu& gpu) -> void {
  gir::vulkan::VulkanContext vulkan = gpu.context();
  const gir::Driver driver = vulkan.driver();
  const gir::Allocator persistent = vulkan.allocator();
  const gir::PipelineId add = add_pipeline(driver);
  const u32 count = 256;
  const gir::Buffer buffer = host_buffer(persistent, u64{count} * 4, gir::BufferUsage::Storage, "values");
  expect(buffer.write(0, gir::bytes_of(std::vector<u32>(count, 0))), "write");

  {
    gir::Context context = expect(gir::Context::create(driver), "Context::create");
    int later = 0;
    std::string caught;
    try {
      gir::Module module = expect(context.begin(), "begin");
      const gir::ValueId values = module.import_buffer(buffer, gir::Access::HostWrite);
      module.begin_compute({{values, gir::Access::ComputeRW}})
        .bind_compute_pipeline(add)
        .bind_buffer(0, 0, values)
        .push_constants(std::array<u32, 2>{1, count})
        .record([](gir::Recorder&) { throw std::runtime_error("boom from a callback"); })
        .record([&later](gir::Recorder&) { later++; })
        .end_compute();
      module.export_to(values, gir::Access::HostRead, gir::DomainFlag::Host);
      (void)module.submit();
    } catch (const std::runtime_error& error) {
      caught = error.what();
    }

    CHECK(caught == "boom from a callback");
    // callbacks after the throwing one are skipped, and the sync point is lost
    CHECK(later == 0);
    expect(vulkan.wait_idle(), "wait_idle");

    // the context records and runs the next frame
    gir::Module module = expect(context.begin(), "begin");
    record_add(module, buffer, add, 5, count);
    const gir::Submitted submitted = expect(module.submit(), "submit");
    expect(driver.wait(submitted.sync_point), "wait");
    CHECK(read_u32s(buffer, count) == std::vector<u32>(count, 5));
  }

  driver.destroy_pipeline(add);
  persistent.free(buffer);
}

auto test_frames_of_one_shape_reuse_their_plan(const Gpu& gpu) -> void {
  gir::vulkan::VulkanContext vulkan = gpu.context();
  const gir::Driver driver = vulkan.driver();
  const gir::Allocator persistent = vulkan.allocator();
  const gir::PipelineId add = add_pipeline(driver);
  std::vector<gir::Buffer> buffers;
  for (u64 i = 1; i <= 5; i++) {
    buffers.push_back(host_buffer(persistent, 64 * 4 * i, gir::BufferUsage::Storage, "values"));
  }

  {
    gir::Context context = expect(gir::Context::create(driver), "Context::create");
    for (u32 i = 0; i < 5; i++) {
      const u32 frame = i + 1;
      const u32 count = 64 * frame;
      expect(buffers[i].write(0, gir::bytes_of(std::vector<u32>(count, 0))), "write");
      std::optional<u64> seen;
      u32 heap_calls = 0;
      // a lambda that owns a vector is not trivially copyable, so it lives on the heap
      const std::vector<u32> owned(frame, frame);
      gir::Module module = expect(context.begin(), "begin");
      const gir::ValueId values = module.import_buffer(buffers[i], gir::Access::HostWrite);
      module.begin_compute({{values, gir::Access::ComputeRW}})
        .bind_compute_pipeline(add)
        .bind_buffer(0, 0, values)
        .push_constants(std::array<u32, 2>{frame * 10, count})
        .dispatch(frame)
        // fresh lambdas each frame, capturing this frame's values
        .record([&seen, values](gir::Recorder& recorder) {
          const std::optional<gir::Buffer> buffer = recorder.buffer(values);
          seen = buffer ? std::optional<u64>(buffer->size) : std::nullopt;
        })
        .record([owned, &heap_calls](gir::Recorder&) { heap_calls += static_cast<u32>(owned.size()); })
        .end_compute();
      module.export_to(values, gir::Access::HostRead, gir::DomainFlag::Host);
      const gir::Submitted submitted = expect(module.submit(), "submit");
      expect(driver.wait(submitted.sync_point), "wait");

      CHECK(seen == u64{count} * 4);
      CHECK(heap_calls == frame);
      CHECK(read_u32s(buffers[i], count) == std::vector<u32>(count, frame * 10));
    }

    const gir::ContextStats stats = context.stats();
    CHECK(stats.frames == 5);
    CHECK(stats.misses == 1);
    CHECK(stats.hits == 4);
    CHECK(stats.record_errors == 0);
  }

  driver.destroy_pipeline(add);
  for (const gir::Buffer& buffer : buffers) {
    persistent.free(buffer);
  }
}

// a small triangle centered at x in clip space
auto small_triangle(f32 x) -> std::array<Vertex, 3> {
  return {{{x - 0.25f, -0.5f, 0.0f}, {x + 0.25f, -0.5f, 0.0f}, {x, 0.5f, 0.0f}}};
}

constexpr std::array<f32, 3> TRIANGLE_XS = {-0.6f, 0.0f, 0.6f};

// a pixel inside small_triangle(TRIANGLE_XS[place])
auto triangle_pixel(usize place) -> std::array<u32, 2> {
  const f32 x = (TRIANGLE_XS[place] + 1.0f) * 0.5f * static_cast<f32>(SIZE);

  return {static_cast<u32>(std::lround(x)), 26};
}

// frame allocator data feeds a compute pass and a draw each frame, frames go out back to back, so the ring's two
// slots are reused while earlier frames run
auto test_frame_data_feeds_a_compute_pass_and_a_draw_across_frames(const Gpu& gpu) -> void {
  constexpr u32 frames = 6;
  gir::vulkan::VulkanContext vulkan = gpu.context();
  const gir::Driver driver = vulkan.driver();
  const gir::Allocator persistent = vulkan.allocator();
  const gir::PipelineId add = add_pipeline(driver);
  const gir::PipelineId triangle = triangle_pipeline(driver);
  const u32 count = 256;
  std::vector<gir::Buffer> results;
  std::vector<gir::Buffer> readbacks;
  for (u32 frame = 0; frame < frames; frame++) {
    results.push_back(host_buffer(persistent, u64{count} * 4, gir::BufferUsage::TransferDst, "results"));
    readbacks.push_back(host_buffer(persistent, u64{SIZE} * SIZE * 4, gir::BufferUsage::TransferDst, "readback"));
  }

  {
    gir::Context context = expect(gir::Context::create(driver), "Context::create");
    CHECK(!context.last_sync_point());
    std::optional<gir::SyncPoint> last;
    for (u32 frame = 0; frame < frames; frame++) {
      const u32 base = frame * 1000;
      std::vector<u32> input(count);
      for (u32 i = 0; i < count; i++) {
        input[i] = base + i;
      }

      gir::Module module = expect(context.begin(), "begin");
      // frame memory, written now and imported as the host left it
      const gir::Allocator frame_memory = context.frame_allocator();
      const gir::Buffer input_buffer = expect(
        frame_memory.upload(gir::BufferUsage::Storage | gir::BufferUsage::TransferSrc, input),
        "upload"
      );
      const gir::ValueId values = module.import_buffer(input_buffer, gir::Access::HostWrite);
      module.begin_compute({{values, gir::Access::ComputeRW}})
        .bind_compute_pipeline(add)
        .bind_buffer(0, 0, values)
        .push_constants(std::array<u32, 2>{frame + 1, count})
        .dispatch((count + 63) / 64)
        .end_compute();
      const gir::ValueId out = module.import_buffer(results[frame], gir::Access::None);
      module.copy_buffer(values, out);
      module.export_to(out, gir::Access::HostRead, gir::DomainFlag::Host);

      // the triangle moves every frame, three places apart, so a slot reused too early shows
      const gir::Buffer vertex_buffer = expect(
        frame_memory.upload(gir::BufferUsage::Vertex, small_triangle(TRIANGLE_XS[frame % 3])),
        "upload"
      );
      const gir::ValueId vertices = module.import_buffer(vertex_buffer, gir::Access::HostWrite);
      const gir::ValueId target = module.transient_image(target_info());
      const gir::ValueId pixels = module.import_buffer(readbacks[frame], gir::Access::None);
      module.clear(target, gir::ClearValue::color(BLUE));
      module.begin_rendering({{target, gir::Access::ColorRW}, {vertices, gir::Access::AttributeRead}})
        .bind_graphics_pipeline(triangle)
        .bind_vertex_buffer(0, vertices)
        .push_constants(RED)
        .draw(3, 1)
        .end_rendering();
      module.copy_image_to_buffer(target, pixels);
      module.export_to(pixels, gir::Access::HostRead, gir::DomainFlag::Host);
      const gir::Submitted submitted = expect(module.submit(), "submit");
      CHECK(context.last_sync_point() == submitted.sync_point);
      last = submitted.sync_point;
    }

    expect(driver.wait(*last), "wait");
    for (u32 frame = 0; frame < frames; frame++) {
      const u32 base = frame * 1000;
      const std::vector<u32> values = read_u32s(results[frame], count);
      bool is_added = true;
      for (u32 i = 0; i < count; i++) {
        is_added = is_added && values[i] == base + i + frame + 1;
      }

      CHECK(is_added);
      const std::vector<u8> bytes = read_pixels(readbacks[frame]);
      for (usize place = 0; place < 3; place++) {
        const auto [x, y] = triangle_pixel(place);
        CHECK(pixel(bytes, x, y) == (place == frame % 3 ? RED_PIXEL : BLUE_PIXEL));
      }
    }

    const gir::ContextStats stats = context.stats();
    CHECK(stats.frames == frames);
    CHECK(stats.misses == 1);
    CHECK(stats.hits == frames - 1);
    CHECK(stats.record_errors == 0);
  }

  driver.destroy_pipeline(add);
  driver.destroy_pipeline(triangle);
  for (const gir::Buffer& buffer : results) {
    persistent.free(buffer);
  }

  for (const gir::Buffer& buffer : readbacks) {
    persistent.free(buffer);
  }
}

auto test_frame_allocations_and_host_visible_transients(const Gpu& gpu) -> void {
  gir::vulkan::VulkanContext vulkan = gpu.context();
  const gir::Driver driver = vulkan.driver();
  gir::Context context = expect(gir::Context::create(driver), "Context::create");
  {
    gir::Module module = expect(context.begin(), "begin");
    const gir::Allocator frame_memory = context.frame_allocator();
    CHECK(frame_memory.is_frame());
    const gir::Buffer buffer = expect(
      frame_memory.allocate_buffer(
        {.size = 64, .usage = gir::BufferUsage::Storage, .location = gir::MemoryLocation::CpuToGpu}
      ),
      "allocate_buffer"
    );
    CHECK(buffer.mapped_span().size() == 64);
    std::memset(buffer.mapped, 7, 64);
    // a module dropped without a submit is aborted by the next begin, and the next frame runs
  }

  gir::Module module = expect(context.begin(), "begin");
  // host memory comes from an allocator, so a host-visible transient is a recording error
  const gir::ValueId refused = module.transient_buffer({.size = 64, .location = gir::MemoryLocation::CpuToGpu});
  CHECK(!gir::is_valid(refused));
  const gir::Allocator frame_memory = context.frame_allocator();
  const gir::Buffer ones = expect(
    frame_memory.upload(gir::BufferUsage::Storage | gir::BufferUsage::TransferDst, std::vector<u32>(16, 1)),
    "upload"
  );
  const gir::ValueId values = module.import_buffer(ones, gir::Access::HostWrite);
  module.fill_buffer(values, 3);
  module.keep(values);
  // nothing to upload still gives a buffer to bind
  const gir::Buffer empty = expect(frame_memory.upload<u32>(gir::BufferUsage::Storage, {}), "upload");
  CHECK(empty.size == 1 && empty.mapped != nullptr);
  const gir::Submitted submitted = expect(module.submit(), "submit");
  CHECK(context.last_sync_point() == submitted.sync_point);
  expect(driver.wait(submitted.sync_point), "wait");
  CHECK(context.stats().record_errors == 1);
}

// a persistent buffer freed right after the submit that uses it lives until that work is done
auto test_persistent_buffer_freed_right_after_submit(const Gpu& gpu) -> void {
  constexpr u32 frames = 3;
  gir::vulkan::VulkanContext vulkan = gpu.context();
  const gir::Driver driver = vulkan.driver();
  const gir::Allocator persistent = vulkan.allocator();
  const gir::PipelineId add = add_pipeline(driver);
  const u32 count = 512;
  std::vector<gir::Buffer> readbacks;
  for (u32 frame = 0; frame < frames; frame++) {
    readbacks.push_back(host_buffer(persistent, u64{count} * 4, gir::BufferUsage::TransferDst, "readback"));
  }

  {
    gir::Context context = expect(gir::Context::create(driver), "Context::create");
    for (u32 frame = 0; frame < frames; frame++) {
      std::vector<u32> input(count);
      for (u32 i = 0; i < count; i++) {
        input[i] = frame * 100 + i;
      }

      const gir::Buffer scratch = expect(
        persistent.upload(gir::BufferUsage::Storage | gir::BufferUsage::TransferSrc, input, "scratch"),
        "upload"
      );
      gir::Module module = expect(context.begin(), "begin");
      const gir::ValueId values = module.import_buffer(scratch, gir::Access::HostWrite);
      module.begin_compute({{values, gir::Access::ComputeRW}})
        .bind_compute_pipeline(add)
        .bind_buffer(0, 0, values)
        .push_constants(std::array<u32, 2>{1, count})
        .dispatch((count + 63) / 64)
        .end_compute();
      const gir::ValueId out = module.import_buffer(readbacks[frame], gir::Access::None);
      module.copy_buffer(values, out);
      module.export_to(out, gir::Access::HostRead, gir::DomainFlag::Host);
      expect(module.submit(), "submit");
      // no wait, the free is deferred until the frame's work is done
      persistent.free(scratch);
    }

    expect(driver.wait(*context.last_sync_point()), "wait");
    for (u32 frame = 0; frame < frames; frame++) {
      const std::vector<u32> values = read_u32s(readbacks[frame], count);
      bool is_added = true;
      for (u32 i = 0; i < count; i++) {
        is_added = is_added && values[i] == frame * 100 + i + 1;
      }

      CHECK(is_added);
    }
  }

  driver.destroy_pipeline(add);
  for (const gir::Buffer& buffer : readbacks) {
    persistent.free(buffer);
  }
}

// persistent allocation is thread-safe, so jobs allocate and free while the main thread renders
auto test_persistent_allocations_from_threads_while_frames_render(const Gpu& gpu) -> void {
  constexpr u32 threads_len = 4;
  constexpr u32 frames = 8;
  constexpr u32 rounds = 64;
  gir::vulkan::VulkanContext vulkan = gpu.context();
  const gir::Driver driver = vulkan.driver();
  const gir::Allocator persistent = vulkan.allocator();
  const gir::PipelineId add = add_pipeline(driver);
  const u32 count = 256;
  std::vector<gir::Buffer> results;
  for (u32 frame = 0; frame < frames; frame++) {
    results.push_back(host_buffer(persistent, u64{count} * 4, gir::BufferUsage::TransferDst, "results"));
  }

  std::atomic<u32> allocations = 0;
  std::atomic<u32> thread_errors = 0;
  std::vector<std::thread> threads;
  for (u32 index = 0; index < threads_len; index++) {
    threads.emplace_back([&, index] {
      // a fixed count, as frees are only reaped when frames begin and submit
      for (u32 round = 0; round < rounds; round++) {
        const u64 size = 256 * (index + 1) + round * 4;
        const gir::Result<gir::Buffer> buffer = persistent.allocate_buffer({
          .size = size,
          .usage = gir::BufferUsage::Storage,
          .location = gir::MemoryLocation::CpuToGpu,
          .name = "job",
        });
        const gir::Result<gir::Image> image = persistent.allocate_image({
          .extent = {.width = 16, .height = 16, .depth = 1},
          .format = gir::Format::RGBA8Unorm,
          .usage = gir::ImageUsage::Sampled | gir::ImageUsage::TransferDst,
          .location = gir::MemoryLocation::GpuOnly,
          .name = "job",
        });
        if (!buffer || buffer->mapped == nullptr || !image) {
          if (buffer) {
            persistent.free(*buffer);
          }

          if (image) {
            persistent.free(*image);
          }

          thread_errors++;
          break;
        }

        // the memory is the thread's own while it holds it
        const std::span<std::byte> bytes = buffer->mapped_span();
        std::memset(bytes.data(), static_cast<int>(index + 1), bytes.size());
        if (bytes.back() != static_cast<std::byte>(index + 1)) {
          thread_errors++;
        }

        persistent.free(*buffer);
        persistent.free(*image);
        allocations++;
      }
    });
  }

  {
    gir::Context context = expect(gir::Context::create(driver), "Context::create");
    for (u32 frame = 0; frame < frames; frame++) {
      gir::Module module = expect(context.begin(), "begin");
      const gir::Buffer input = expect(
        context.frame_allocator()
          .upload(gir::BufferUsage::Storage | gir::BufferUsage::TransferSrc, std::vector<u32>(count, frame)),
        "upload"
      );
      const gir::ValueId values = module.import_buffer(input, gir::Access::HostWrite);
      module.begin_compute({{values, gir::Access::ComputeRW}})
        .bind_compute_pipeline(add)
        .bind_buffer(0, 0, values)
        .push_constants(std::array<u32, 2>{1, count})
        .dispatch((count + 63) / 64)
        .end_compute();
      const gir::ValueId out = module.import_buffer(results[frame], gir::Access::None);
      module.copy_buffer(values, out);
      module.export_to(out, gir::Access::HostRead, gir::DomainFlag::Host);
      expect(module.submit(), "submit");
    }

    for (std::thread& thread : threads) {
      thread.join();
    }

    expect(driver.wait(*context.last_sync_point()), "wait");
    for (u32 frame = 0; frame < frames; frame++) {
      CHECK(read_u32s(results[frame], count) == std::vector<u32>(count, frame + 1));
    }

    const gir::ContextStats stats = context.stats();
    CHECK(stats.misses == 1 && stats.hits == frames - 1);
  }

  CHECK(thread_errors.load() == 0);
  CHECK(allocations.load() == threads_len * rounds);
  driver.destroy_pipeline(add);
  for (const gir::Buffer& buffer : results) {
    persistent.free(buffer);
  }
}
auto test_use_after_export_is_a_recording_error(const Gpu& gpu) -> void {
  gir::vulkan::VulkanContext vulkan = gpu.context();
  const gir::Driver driver = vulkan.driver();
  const gir::Allocator persistent = vulkan.allocator();
  const gir::Buffer buffer = host_buffer(persistent, 256, gir::BufferUsage::TransferDst, "values");

  {
    gir::Context context = expect(gir::Context::create(driver), "Context::create");
    gir::Module module = expect(context.begin(), "begin");
    const gir::ValueId values = module.import_buffer(buffer, gir::Access::None);
    module.fill_buffer(values, 1);
    module.export_to(values, gir::Access::HostRead, gir::DomainFlag::Host);
    // dropped, with an error on stderr
    module.fill_buffer(values, 2);
    const gir::Submitted submitted = expect(module.submit(), "submit");
    expect(driver.wait(submitted.sync_point), "wait");

    CHECK(context.stats().record_errors == 1);
    CHECK(read_u32s(buffer, 64) == std::vector<u32>(64, 1));
  }

  persistent.free(buffer);
}

auto test_standalone_module_compiles_and_executes(const Gpu& gpu) -> void {
  gir::vulkan::VulkanContext vulkan = gpu.context();
  const gir::Driver driver = vulkan.driver();
  const gir::Allocator persistent = vulkan.allocator();
  const gir::PipelineId add = add_pipeline(driver);
  const u32 count = 128;
  const gir::Buffer buffer = host_buffer(persistent, u64{count} * 4, gir::BufferUsage::Storage, "values");
  expect(buffer.write(0, gir::bytes_of(std::vector<u32>(count, 1))), "write");

  {
    gir::Module module;
    record_add(module, buffer, add, 2, count);
    int calls = 0;
    const gir::ValueId scratch = module.transient_buffer({.size = 64, .usage = gir::BufferUsage::TransferDst});
    // a pass whose writes are kept, so its callback runs though nothing reads them
    module.fill_buffer(scratch, 0);
    module.begin_compute({{scratch, gir::Access::ComputeRW}})
      .record([&calls](gir::Recorder&) { calls++; })
      .end_compute();
    module.keep(scratch);
    const gir::Program program = expect(module.compile(driver), "compile");
    for (int i = 0; i < 3; i++) {
      const gir::Submitted submitted = expect(program.execute(module), "execute");
      CHECK(program.last_sync_point() == submitted.sync_point);
      expect(driver.wait(submitted.sync_point), "wait");
    }

    // a standalone module keeps its callbacks for every execute
    CHECK(calls == 3);
    CHECK(read_u32s(buffer, count) == std::vector<u32>(count, 7));
    CHECK(module.submit() == std::unexpected(gir::Error::InvalidProgram));
  }

  driver.destroy_pipeline(add);
  persistent.free(buffer);
}

// a callback reaches gir only through its recorder, other calls throw out of submit
auto test_reentry_is_refused(const Gpu& gpu) -> void {
  gir::vulkan::VulkanContext vulkan = gpu.context();
  const gir::Driver driver = vulkan.driver();
  const gir::Allocator persistent = vulkan.allocator();
  gir::Context context = expect(gir::Context::create(driver), "Context::create");

  {
    gir::Module first = expect(context.begin(), "begin");
    bool threw = false;
    try {
      (void)context.begin();
    } catch (const std::logic_error&) {
      threw = true;
    }

    CHECK(threw);
  }

  const auto submit_throws = [&context](auto callback) {
    gir::Module module = expect(context.begin(), "begin");
    const gir::ValueId values = module.transient_buffer({.size = 64, .usage = gir::BufferUsage::TransferDst});
    module.fill_buffer(values, 0);
    module.begin_compute({{values, gir::Access::ComputeRW}}).record(callback).end_compute();
    module.keep(values);
    try {
      (void)module.submit();
    } catch (const std::logic_error&) {
      return true;
    }

    return false;
  };
  CHECK(submit_throws([&driver](gir::Recorder&) { (void)driver.wait(gir::SyncPoint{}); }));
  CHECK(submit_throws([&context](gir::Recorder&) { (void)context.begin(); }));
  CHECK(submit_throws([&vulkan](gir::Recorder&) { (void)vulkan.wait_idle(); }));
  CHECK(submit_throws([persistent](gir::Recorder&) { (void)persistent.allocate_buffer({.size = 64}); }));
  CHECK(submit_throws([&context](gir::Recorder&) { (void)context.frame_allocator().allocate_buffer({.size = 64}); }));

  gir::Module standalone;
  const gir::ValueId scratch = standalone.transient_buffer({.size = 64, .usage = gir::BufferUsage::TransferDst});
  standalone.fill_buffer(scratch, 0);
  standalone.begin_compute({{scratch, gir::Access::ComputeRW}})
    .record([&standalone](gir::Recorder&) { (void)standalone.raw(); })
    .end_compute();
  standalone.keep(scratch);
  const gir::Program program = expect(standalone.compile(driver), "compile");
  bool threw = false;
  try {
    (void)program.execute(standalone);
  } catch (const std::logic_error&) {
    threw = true;
  }

  CHECK(threw);
  expect(vulkan.wait_idle(), "wait_idle");

  // the context still runs frames
  gir::Module module = expect(context.begin(), "begin");
  const gir::ValueId values = module.transient_buffer({.size = 64, .usage = gir::BufferUsage::TransferDst});
  module.fill_buffer(values, 0);
  module.keep(values);
  const gir::Submitted submitted = expect(module.submit(), "submit");
  expect(driver.wait(submitted.sync_point), "wait");
}

auto test_formats_and_host_access(const Gpu& gpu) -> void {
  const gir::vulkan::VulkanContext vulkan = gpu.context();
  CHECK(vulkan.format(gir::Format::RGBA8Unorm) == VK_FORMAT_R8G8B8A8_UNORM);
  CHECK(vulkan.to_format(VK_FORMAT_R8G8B8A8_UNORM) == gir::Format::RGBA8Unorm);
  CHECK(vulkan.to_format(VK_FORMAT_D32_SFLOAT) == gir::Format::D32Float);
  CHECK(vulkan.to_format(VK_FORMAT_UNDEFINED) == gir::Format::Undefined);
  const gir::Allocator persistent = vulkan.allocator();
  CHECK(!persistent.is_frame());
  const gir::Buffer buffer = host_buffer(persistent, 16, gir::BufferUsage::TransferDst, "bounds");
  CHECK(buffer.mapped != nullptr);
  std::array<u8, 8> bytes = {};
  CHECK(buffer.read(12, bytes) == std::unexpected(gir::Error::OutOfBounds));
  CHECK(buffer.write(8, bytes).has_value());
  const VkBuffer handle = gir::vulkan::buffer_handle(buffer);
  CHECK(handle != VK_NULL_HANDLE);
  // a buffer wrapped from outside has no mapping
  const gir::Buffer wrapped = gir::vulkan::wrap_buffer(handle, 0, 16);
  CHECK(wrapped.mapped == nullptr && wrapped.write(0, bytes) == std::unexpected(gir::Error::NotMapped));
  persistent.free(buffer);
}

auto test_profiler_hears_of_passes_and_dropped_frames(const Gpu& gpu) -> void {
  std::string log = {};
  const gir::vulkan::VulkanContext vulkan = gpu.context({
    .user = &log,
    .begin_pass =
      [](void* user, VkQueue queue, VkCommandBuffer commands, const char* name) {
        CHECK(queue != VK_NULL_HANDLE && commands != VK_NULL_HANDLE);
        *static_cast<std::string*>(user) += std::string(name) + "(";
      },
    .end_pass = [](void* user, VkQueue, VkCommandBuffer) { *static_cast<std::string*>(user) += ")"; },
    .end_frame =
      [](void* user, bool is_submitted) { *static_cast<std::string*>(user) += is_submitted ? " ran;" : " dropped;"; },
  });
  const gir::Driver driver = vulkan.driver();
  const gir::Allocator persistent = vulkan.allocator();
  const gir::PipelineId add = add_pipeline(driver);
  const gir::Buffer buffer = host_buffer(persistent, 256, gir::BufferUsage::Storage, "values");

  {
    gir::Context context = expect(gir::Context::create(driver), "Context::create");
    gir::Module module = expect(context.begin(), "begin");
    record_add(module, buffer, add, 1, 64);
    expect(module.submit(), "submit");
    CHECK(log == "add() ran;");

    // constants without a pipeline to take them fail the frame inside its pass
    log.clear();
    gir::Module failing = expect(context.begin(), "begin");
    const gir::ValueId values = failing.import_buffer(buffer, gir::Access::HostWrite);
    failing.begin_compute({{values, gir::Access::ComputeRW}})
      .with_name("failing")
      .record([](gir::Recorder& recorder) { recorder.push_constants(u32{0}); })
      .end_compute();
    failing.export_to(values, gir::Access::HostRead, gir::DomainFlag::Host);
    CHECK(!failing.submit().has_value());
    CHECK(log == "failing( dropped;");
    expect(vulkan.wait_idle(), "wait_idle");
  }

  driver.destroy_pipeline(add);
  persistent.free(buffer);
}

struct NamedTest {
  const char* name;
  void (*run)(const Gpu& gpu);
};

// runs a test on its own device, it fails on a throw or a validation error
auto run_gpu_test(const NamedTest& test) -> bool {
  current_test = test.name;
  const std::unique_ptr<Gpu> gpu = Gpu::create();
  if (gpu == nullptr) {
    return false;
  }

  const int failures_before = failures;
  const int errors_before = validation_errors;
  try {
    test.run(*gpu);
  } catch (const std::exception& error) {
    std::fprintf(stderr, "[%s] threw: %s\n", test.name, error.what());
    failures++;
  }

  CHECK(validation_errors == errors_before);
  std::printf("%s %s\n", failures == failures_before ? "ok" : "FAILED", test.name);

  return true;
}
} // namespace

auto main(int argc, char** argv) -> int {
  (void)argv;
  test_flags();
  test_values();
  test_ends_give_the_ids_back();
  test_standalone_without_driver();

  const NamedTest tests[] = {
    {"compute_writes_an_imported_buffer", test_compute_writes_an_imported_buffer},
    {"render_pass_draws_into_a_transient_image", test_render_pass_draws_into_a_transient_image},
    {"a_pass_kept_from_a_chain_draws_until_it_ends", test_a_pass_kept_from_a_chain_draws_until_it_ends},
    {"a_pass_never_ended_is_a_recording_error", test_a_pass_never_ended_is_a_recording_error},
    {"record_lambda_draws_through_the_recorder", test_record_lambda_draws_through_the_recorder},
    {"exception_in_record_surfaces_from_submit", test_exception_in_record_surfaces_from_submit},
    {"frames_of_one_shape_reuse_their_plan", test_frames_of_one_shape_reuse_their_plan},
    {"frame_data_feeds_a_compute_pass_and_a_draw_across_frames",
     test_frame_data_feeds_a_compute_pass_and_a_draw_across_frames},
    {"frame_allocations_and_host_visible_transients", test_frame_allocations_and_host_visible_transients},
    {"persistent_buffer_freed_right_after_submit", test_persistent_buffer_freed_right_after_submit},
    {"persistent_allocations_from_threads_while_frames_render",
     test_persistent_allocations_from_threads_while_frames_render},
    {"use_after_export_is_a_recording_error", test_use_after_export_is_a_recording_error},
    {"standalone_module_compiles_and_executes", test_standalone_module_compiles_and_executes},
    {"reentry_is_refused", test_reentry_is_refused},
    {"formats_and_host_access", test_formats_and_host_access},
    {"profiler_hears_of_passes_and_dropped_frames", test_profiler_hears_of_passes_and_dropped_frames},
  };
  for (const NamedTest& test : tests) {
    if (!run_gpu_test(test)) {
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

  std::printf("all C++ tests passed\n");

  return 0;
}
