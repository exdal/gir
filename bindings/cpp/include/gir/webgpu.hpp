#pragma once

#include <cstdint>
#include <cstdio>
#include <memory>
#include <optional>

#include "gir/gir.hpp"
#include "gir/gir_webgpu.h"

namespace gir::webgpu {
// a WebGPU handle as gir's u64 handle fields carry it
template <typename T>
auto to_handle(T* handle) -> u64 {
  return static_cast<u64>(reinterpret_cast<std::uintptr_t>(handle));
}

// a u64 handle field of gir as the WebGPU handle it carries
template <typename T>
  requires std::is_pointer_v<T>
auto from_handle(u64 handle) -> T {
  return reinterpret_cast<T>(static_cast<std::uintptr_t>(handle));
}

struct WebgpuContextInfo {
  // its events are processed whenever the driver waits, begins or submits
  WGPUInstance instance = nullptr;
  // must be made with every feature programs use, the driver finds out which it has
  WGPUDevice device = nullptr;
  // 0 means 2
  u32 frames_in_flight = 0;
};

struct SwapchainInfo {
  // configured for the context's device
  WGPUSurface surface = nullptr;
  // what the surface was configured with
  Format format = Format::Undefined;
  Extent2D extent = {};
  ImageUsage usage = ImageUsage::None;
};

GIR_CPP_SAME_LAYOUT(WebgpuContextInfo, GirWebgpuContextInfo);
GIR_CPP_SAME_OFFSET(WebgpuContextInfo, instance, GirWebgpuContextInfo, instance);
GIR_CPP_SAME_OFFSET(WebgpuContextInfo, device, GirWebgpuContextInfo, device);
GIR_CPP_SAME_OFFSET(WebgpuContextInfo, frames_in_flight, GirWebgpuContextInfo, frames_in_flight);

GIR_CPP_SAME_LAYOUT(SwapchainInfo, GirWebgpuSwapchainInfo);
GIR_CPP_SAME_OFFSET(SwapchainInfo, surface, GirWebgpuSwapchainInfo, surface);
GIR_CPP_SAME_OFFSET(SwapchainInfo, format, GirWebgpuSwapchainInfo, format);
GIR_CPP_SAME_OFFSET(SwapchainInfo, extent, GirWebgpuSwapchainInfo, extent);
GIR_CPP_SAME_OFFSET(SwapchainInfo, usage, GirWebgpuSwapchainInfo, usage);

// a WGPUBuffer range gir does not own, to import into a module
inline auto wrap_buffer(WGPUBuffer buffer, u64 offset, u64 size) -> Buffer {
  return std::bit_cast<Buffer>(gir_webgpu_buffer(buffer, offset, size));
}

// a WGPUTexture gir does not own, described by info, to import into a module
inline auto wrap_image(WGPUTexture texture, const ImageInfo& info) -> Image {
  const gir::detail::ImageInfoC raw_info(info);

  return std::bit_cast<Image>(gir_webgpu_image(texture, &raw_info.raw));
}

inline auto buffer_handle(const Buffer& buffer) -> WGPUBuffer {
  const auto raw = std::bit_cast<GirBuffer>(buffer);

  return gir_webgpu_buffer_handle(&raw);
}

inline auto image_handle(const Image& image) -> WGPUTexture {
  const auto raw = std::bit_cast<GirImage>(image);

  return gir_webgpu_image_handle(&raw);
}

inline auto sampler(WGPUSampler sampler) -> Sampler { return {to_handle(sampler)}; }

// WGPUTextureFormat_Undefined for formats WebGPU lacks, the device may still lack the others
inline auto format(Format value) -> WGPUTextureFormat { return gir_webgpu_format(static_cast<GirFormat>(value)); }

// the format gir knows as wgpu_format
inline auto to_format(WGPUTextureFormat wgpu_format) -> std::optional<Format> {
  if (wgpu_format == WGPUTextureFormat_Undefined) {
    return Format::Undefined;
  }

  for (u32 i = 0; i < GIR_FORMAT_COUNT; i++) {
    const auto value = static_cast<Format>(i);
    if (format(value) == wgpu_format) {
      return value;
    }
  }

  return std::nullopt;
}

// a WebGPU device gir drives, which the application created and holds a reference to of its own
// it hands out the driver contexts run frames through
class WebgpuContext {
public:
  static auto create(const WebgpuContextInfo& info) -> Result<WebgpuContext> {
    const auto raw_info = std::bit_cast<GirWebgpuContextInfo>(info);
    auto state = std::make_unique<State>();
    const GirResult result = gir_webgpu_context_new(&raw_info, &state->raw);
    if (const Result<void> checked = gir::detail::check(result); !checked) {
      return std::unexpected(checked.error());
    }

    state->driver = gir_webgpu_driver(state->raw);

    return WebgpuContext(std::move(state));
  }

  WebgpuContext(WebgpuContext&&) noexcept = default;

  auto operator=(WebgpuContext&& other) noexcept -> WebgpuContext& {
    if (this != &other) {
      release();
      state_ = std::move(other.state_);
    }

    return *this;
  }

  WebgpuContext(const WebgpuContext&) = delete;
  auto operator=(const WebgpuContext&) -> WebgpuContext& = delete;

  // waits for the device's work first, no context of its driver may outlive it
  // a browser cannot wait, so there gir's context is leaked unless its work is done, see wait_idle
  ~WebgpuContext() { release(); }

  auto raw() const -> GirWebgpuContext* { return state_->raw; }

  // the driver to make contexts with, at an address that stays put while this lives
  auto driver() const -> Driver { return Driver(&state_->driver); }

  // the driver's persistent allocator, for buffers and images that live until freed
  auto allocator() const -> Allocator { return Allocator::persistent(driver()); }

  // a browser cannot block, so there this only polls and fails with Error::Timeout when not done
  auto wait_idle() const -> Result<void> {
    gir::detail::expect_idle(&state_->driver);

    return gir::detail::check(gir_webgpu_wait_idle(state_->raw));
  }

  auto import_swapchain(const SwapchainInfo& info) const -> Result<Swapchain> {
    gir::detail::expect_idle(&state_->driver);
    const auto raw_info = std::bit_cast<GirWebgpuSwapchainInfo>(info);
    GirExternalSwapchain swapchain = {};
    const GirResult result = gir_webgpu_import_swapchain(state_->raw, &raw_info, &swapchain);
    if (const Result<void> checked = gir::detail::check(result); !checked) {
      return std::unexpected(checked.error());
    }

    return std::bit_cast<Swapchain>(swapchain);
  }

  // waits for the device's work first, and comes before the application configures the surface
  // again, unconfigures it or releases it
  auto release_swapchain(const Swapchain& swapchain) const -> void {
    gir::detail::expect_idle(&state_->driver);
    const auto raw = std::bit_cast<GirExternalSwapchain>(swapchain);
    gir_webgpu_release_swapchain(state_->raw, &raw);
  }

private:
  struct State {
    GirWebgpuContext* raw = nullptr;
    GirDriver driver = {};
  };

  explicit WebgpuContext(std::unique_ptr<State> state) : state_(std::move(state)) {}

  auto release() -> void {
    if (state_ == nullptr) {
      return;
    }

    if (gir::detail::is_running(&state_->driver)) {
      std::fputs("gir: a WebGPU context was destroyed while it runs a frame, leaking it\n", stderr);
      (void)state_.release();

      return;
    }

    gir_webgpu_context_free(state_->raw);
    state_.reset();
  }

  std::unique_ptr<State> state_ = nullptr;
};
} // namespace gir::webgpu
