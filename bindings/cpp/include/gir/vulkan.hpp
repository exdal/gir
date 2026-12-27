#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <optional>
#include <unordered_map>

#include "gir/generated_vulkan.hpp"
#include "gir/gir.hpp"
#include "gir/gir_vulkan.h"

namespace gir::vulkan {
// a Vulkan handle as gir's u64 handle fields carry it
template <typename T>
auto to_handle(T handle) -> u64 {
  if constexpr (std::is_pointer_v<T>) {
    return static_cast<u64>(reinterpret_cast<std::uintptr_t>(handle));
  } else {
    return static_cast<u64>(handle);
  }
}

// a u64 handle field of gir as the Vulkan handle it carries
template <typename T>
auto from_handle(u64 handle) -> T {
  if constexpr (std::is_pointer_v<T>) {
    return reinterpret_cast<T>(static_cast<std::uintptr_t>(handle));
  } else {
    return static_cast<T>(handle);
  }
}

struct Queue {
  VkQueue queue = VK_NULL_HANDLE;
  u32 family = 0;

  auto operator==(const Queue&) const -> bool = default;
};

// hears of passes as a submit records them, which is where a profiler writes its timestamps
// called on the submitting thread, may not call into gir or throw, and any hook may be null
struct Profiler {
  void* user = nullptr;
  // around every pass that has a name, both outside of rendering
  // passes do not nest, and queue is the one commands is submitted to
  void (*begin_pass)(void* user, VkQueue queue, VkCommandBuffer commands, const char* name) = nullptr;
  void (*end_pass)(void* user, VkQueue queue, VkCommandBuffer commands) = nullptr;
  // after the last pass of a frame, is_submitted is false when none of them will run
  // a frame that fails inside a pass comes here without its end_pass
  void (*end_frame)(void* user, bool is_submitted) = nullptr;
};

// needs Vulkan 1.1, and dynamicRendering under the default execution model
// optional core features programs use are not checked, the device must enable them
struct VulkanContextInfo {
  VkInstance instance = VK_NULL_HANDLE;
  VkPhysicalDevice physical_device = VK_NULL_HANDLE;
  VkDevice device = VK_NULL_HANDLE;
  PFN_vkGetInstanceProcAddr get_instance_proc_addr = nullptr;
  Queue graphics = {};
  // a null queue runs its work on graphics
  Queue compute = {};
  Queue transfer = {};
  VulkanFeature features = VulkanFeature::None;
  // ExecutionModel::None means dynamic rendering with descriptor sets
  ExecutionModel execution_model = ExecutionModel::None;
  // 0 means 2
  u32 frames_in_flight = 0;
  // what user points at must outlive the context
  Profiler profiler = {};
};

struct SwapchainInfo {
  VkSwapchainKHR swapchain = VK_NULL_HANDLE;
  // what the swapchain was created with
  Format format = Format::Undefined;
  Extent2D extent = {};
  // 0 means 1
  u32 layer_count = 0;
  ImageUsage usage = ImageUsage::None;
};

GIR_CPP_SAME_LAYOUT(Queue, GirVulkanQueue);
GIR_CPP_SAME_OFFSET(Queue, queue, GirVulkanQueue, queue);
GIR_CPP_SAME_OFFSET(Queue, family, GirVulkanQueue, family);

GIR_CPP_SAME_LAYOUT(Profiler, GirVulkanProfiler);
GIR_CPP_SAME_OFFSET(Profiler, user, GirVulkanProfiler, user);
GIR_CPP_SAME_OFFSET(Profiler, begin_pass, GirVulkanProfiler, begin_pass);
GIR_CPP_SAME_OFFSET(Profiler, end_pass, GirVulkanProfiler, end_pass);
GIR_CPP_SAME_OFFSET(Profiler, end_frame, GirVulkanProfiler, end_frame);

GIR_CPP_SAME_LAYOUT(VulkanContextInfo, GirVulkanContextInfo);
GIR_CPP_SAME_OFFSET(VulkanContextInfo, instance, GirVulkanContextInfo, instance);
GIR_CPP_SAME_OFFSET(VulkanContextInfo, physical_device, GirVulkanContextInfo, physical_device);
GIR_CPP_SAME_OFFSET(VulkanContextInfo, device, GirVulkanContextInfo, device);
GIR_CPP_SAME_OFFSET(VulkanContextInfo, get_instance_proc_addr, GirVulkanContextInfo, get_instance_proc_addr);
GIR_CPP_SAME_OFFSET(VulkanContextInfo, graphics, GirVulkanContextInfo, graphics);
GIR_CPP_SAME_OFFSET(VulkanContextInfo, compute, GirVulkanContextInfo, compute);
GIR_CPP_SAME_OFFSET(VulkanContextInfo, transfer, GirVulkanContextInfo, transfer);
GIR_CPP_SAME_OFFSET(VulkanContextInfo, features, GirVulkanContextInfo, features);
GIR_CPP_SAME_OFFSET(VulkanContextInfo, execution_model, GirVulkanContextInfo, execution_model);
GIR_CPP_SAME_OFFSET(VulkanContextInfo, frames_in_flight, GirVulkanContextInfo, frames_in_flight);
GIR_CPP_SAME_OFFSET(VulkanContextInfo, profiler, GirVulkanContextInfo, profiler);

GIR_CPP_SAME_LAYOUT(SwapchainInfo, GirVulkanSwapchainInfo);
GIR_CPP_SAME_OFFSET(SwapchainInfo, swapchain, GirVulkanSwapchainInfo, swapchain);
GIR_CPP_SAME_OFFSET(SwapchainInfo, format, GirVulkanSwapchainInfo, format);
GIR_CPP_SAME_OFFSET(SwapchainInfo, extent, GirVulkanSwapchainInfo, extent);
GIR_CPP_SAME_OFFSET(SwapchainInfo, layer_count, GirVulkanSwapchainInfo, layer_count);
GIR_CPP_SAME_OFFSET(SwapchainInfo, usage, GirVulkanSwapchainInfo, usage);

// a VkBuffer range gir does not own, to import into a module
inline auto wrap_buffer(VkBuffer buffer, u64 offset, u64 size) -> Buffer {
  return std::bit_cast<Buffer>(gir_vulkan_buffer(buffer, offset, size));
}

// a VkImage gir does not own, described by info, to import into a module
inline auto wrap_image(VkImage image, const ImageInfo& info) -> Image {
  const gir::detail::ImageInfoC raw_info(info);

  return std::bit_cast<Image>(gir_vulkan_image(image, &raw_info.raw));
}

inline auto buffer_handle(const Buffer& buffer) -> VkBuffer {
  const auto raw = std::bit_cast<GirBuffer>(buffer);

  return gir_vulkan_buffer_handle(&raw);
}

inline auto image_handle(const Image& image) -> VkImage {
  const auto raw = std::bit_cast<GirImage>(image);

  return gir_vulkan_image_handle(&raw);
}

// a VkQueryPool gir does not own, to import into a module
inline auto query_pool(VkQueryPool pool, QueryType type, u32 count) -> QueryPool {
  return std::bit_cast<QueryPool>(gir_vulkan_query_pool(pool, static_cast<GirQueryType>(type), count));
}

inline auto sampler(VkSampler sampler) -> Sampler { return {to_handle(sampler)}; }

inline auto buffer_view(VkBufferView view) -> BufferView { return {to_handle(view)}; }

inline auto acceleration_structure(VkAccelerationStructureKHR structure) -> AccelerationStructure {
  return {to_handle(structure)};
}

inline auto bindless_set(u32 set, VkDescriptorSetLayout layout, VkDescriptorSet handle) -> BindlessSet {
  return {.set = set, .layout = to_handle(layout), .handle = to_handle(handle)};
}

inline auto to_vk(const Extent2D& extent) -> VkExtent2D { return {extent.width, extent.height}; }

inline auto to_vk(const Extent3D& extent) -> VkExtent3D { return {extent.width, extent.height, extent.depth}; }

inline auto to_vk(const Offset3D& offset) -> VkOffset3D { return {offset.x, offset.y, offset.z}; }

inline auto to_vk(const Rect2D& rect) -> VkRect2D {
  return {{rect.x, rect.y}, {rect.width, rect.height}};
}

inline auto from_vk(const VkExtent2D& extent) -> Extent2D { return {extent.width, extent.height}; }

inline auto from_vk(const VkExtent3D& extent) -> Extent3D { return {extent.width, extent.height, extent.depth}; }

inline auto from_vk(const VkOffset3D& offset) -> Offset3D { return {offset.x, offset.y, offset.z}; }

inline auto from_vk(const VkRect2D& rect) -> Rect2D {
  return {rect.offset.x, rect.offset.y, rect.extent.width, rect.extent.height};
}

// one acceleration structure build with the arrays it points into
// info's geometry pointers are set when the module takes it, its device addresses come from
// AccelerationStructureAddress patches or are given directly
struct AccelerationStructureBuild {
  VkAccelerationStructureBuildGeometryInfoKHR info = default_info();
  std::vector<VkAccelerationStructureGeometryKHR> geometries = {};
  // one per geometry
  std::vector<VkAccelerationStructureBuildRangeInfoKHR> ranges = {};

  static auto default_info() -> VkAccelerationStructureBuildGeometryInfoKHR {
    VkAccelerationStructureBuildGeometryInfoKHR info = {};
    info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;

    return info;
  }
};

// the C builds and the arrays they point into, at stable addresses
struct AccelerationStructureBuilds {
  std::vector<std::vector<VkAccelerationStructureGeometryKHR>> geometries = {};
  std::vector<std::vector<VkAccelerationStructureBuildRangeInfoKHR>> ranges = {};
  std::vector<GirVulkanAccelerationStructureBuild> builds = {};
};

// records the builds, whose copies the module keeps until the frame has run
// addresses patch device addresses in from buffers of the module, resources are what the builds
// read and write, the destinations' backing buffers included
inline auto build_acceleration_structures(
  Module& module,
  std::span<const AccelerationStructureBuild> builds,
  std::span<const AccelerationStructureAddress> addresses,
  std::span<const ResourceAccess> resources
) -> Module& {
  auto storage = std::make_shared<AccelerationStructureBuilds>();
  storage->geometries.reserve(builds.size());
  storage->ranges.reserve(builds.size());
  storage->builds.reserve(builds.size());
  for (const AccelerationStructureBuild& build : builds) {
    GIR_ASSERT(build.ranges.size() == build.geometries.size());
    const auto& geometries = storage->geometries.emplace_back(build.geometries);
    const auto& ranges = storage->ranges.emplace_back(build.ranges);
    GirVulkanAccelerationStructureBuild raw = {.info = build.info, .ranges = ranges.data()};
    raw.info.geometryCount = static_cast<u32>(geometries.size());
    raw.info.pGeometries = geometries.data();
    raw.info.ppGeometries = nullptr;
    storage->builds.push_back(raw);
  }

  const GirVulkanAccelerationStructureBuild* raw_builds = storage->builds.data();
  const auto count = static_cast<u32>(storage->builds.size());
  module.retain(storage);

  return module.build_acceleration_structures(raw_builds, count, addresses, resources);
}

// a Vulkan device gir drives, which the application created and destroys after this
// it hands out the driver contexts run frames through
class VulkanContext {
public:
  static auto create(const VulkanContextInfo& info) -> Result<VulkanContext> {
    const auto raw_info = std::bit_cast<GirVulkanContextInfo>(info);
    auto state = std::make_unique<State>();
    const GirResult result = gir_vulkan_context_new(&raw_info, &state->raw);
    if (const Result<void> checked = gir::detail::check(result); !checked) {
      return std::unexpected(checked.error());
    }

    state->driver = gir_vulkan_driver(state->raw);

    return VulkanContext(std::move(state));
  }

  VulkanContext(VulkanContext&&) noexcept = default;

  auto operator=(VulkanContext&& other) noexcept -> VulkanContext& {
    if (this != &other) {
      release();
      state_ = std::move(other.state_);
    }

    return *this;
  }

  VulkanContext(const VulkanContext&) = delete;
  auto operator=(const VulkanContext&) -> VulkanContext& = delete;

  // waits for the device's work first, no context of its driver may outlive it
  ~VulkanContext() { release(); }

  auto raw() const -> GirVulkanContext* { return state_->raw; }

  // the driver to make contexts with, at an address that stays put while this lives
  auto driver() const -> Driver { return Driver(&state_->driver); }

  // the driver's persistent allocator, for buffers and images that live until freed
  auto allocator() const -> Allocator { return Allocator::persistent(driver()); }

  auto wait_idle() const -> Result<void> {
    gir::detail::expect_idle(&state_->driver);

    return gir::detail::check(gir_vulkan_wait_idle(state_->raw));
  }

  // needs VK_KHR_swapchain, and presents from the submitting queue, which must support the surface
  auto import_swapchain(const SwapchainInfo& info) const -> Result<Swapchain> {
    gir::detail::expect_idle(&state_->driver);
    const auto raw_info = std::bit_cast<GirVulkanSwapchainInfo>(info);
    GirExternalSwapchain swapchain = {};
    const GirResult result = gir_vulkan_import_swapchain(state_->raw, &raw_info, &swapchain);
    if (const Result<void> checked = gir::detail::check(result); !checked) {
      return std::unexpected(checked.error());
    }

    return std::bit_cast<Swapchain>(swapchain);
  }

  // waits for the device's work first, the application destroys the swapchain itself
  auto release_swapchain(const Swapchain& swapchain) const -> void {
    gir::detail::expect_idle(&state_->driver);
    const auto raw = std::bit_cast<GirExternalSwapchain>(swapchain);
    gir_vulkan_release_swapchain(state_->raw, &raw);
  }

  // the VkFormat gir uses for format on this device
  auto format(Format value) const -> VkFormat { return gir_vulkan_format(state_->raw, static_cast<GirFormat>(value)); }

  // the format gir knows as vk_format, a depth format D24Plus resolves to maps to itself
  auto to_format(VkFormat vk_format) const -> std::optional<Format> {
    const auto found = state_->formats.find(vk_format);
    if (found == state_->formats.end()) {
      return std::nullopt;
    }

    return found->second;
  }

private:
  struct State {
    GirVulkanContext* raw = nullptr;
    GirDriver driver = {};
    std::unordered_map<VkFormat, Format> formats = {};
  };

  explicit VulkanContext(std::unique_ptr<State> state) : state_(std::move(state)) {
    // the D24Plus formats go last, so the formats they resolve to keep their own names
    const auto add = [this](Format value) {
      const VkFormat vk_format = format(value);
      if (vk_format != VK_FORMAT_UNDEFINED) {
        state_->formats.try_emplace(vk_format, value);
      }
    };
    for (u32 i = 0; i < GIR_FORMAT_COUNT; i++) {
      const auto value = static_cast<Format>(i);
      if (value != Format::D24Plus && value != Format::D24PlusS8Uint) {
        add(value);
      }
    }

    add(Format::D24Plus);
    add(Format::D24PlusS8Uint);
    state_->formats.try_emplace(VK_FORMAT_UNDEFINED, Format::Undefined);
  }

  auto release() -> void {
    if (state_ == nullptr) {
      return;
    }

    if (gir::detail::is_running(&state_->driver)) {
      std::fputs("gir: a Vulkan context was destroyed while it runs a frame, leaking it\n", stderr);
      (void)state_.release();

      return;
    }

    gir_vulkan_context_free(state_->raw);
    state_.reset();
  }

  std::unique_ptr<State> state_ = nullptr;
};
} // namespace gir::vulkan
