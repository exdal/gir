#pragma once

#include <algorithm>
#include <cstring>
#include <ranges>
#include <span>

#include "gir/base.hpp"
#include "gir/driver.hpp"
#include "gir/types.hpp"

namespace gir {
// where buffers and images the application owns come from
// persistent allocations live until freed, frame allocations until the frame's ring slot comes round
// allocation is thread-safe, so asset jobs can allocate, and host-visible memory comes mapped
class Allocator {
public:
  Allocator() = default;
  explicit Allocator(const GirAllocator& raw) : raw_(raw) {}

  // allocations that live until freed
  static auto persistent(const Driver& driver) -> Allocator {
    return Allocator(gir_persistent_allocator(driver.raw()));
  }

  auto raw() const -> const GirAllocator& { return raw_; }

  auto driver() const -> Driver { return Driver(raw_.driver); }

  // a frame allocator, valid from Context::begin to submit
  auto is_frame() const -> bool { return raw_.context != nullptr; }

  auto allocate_buffer(const BufferInfo& info) const -> Result<Buffer> {
    detail::expect_idle(raw_.driver);
    const detail::BufferInfoC raw_info(info);
    GirBuffer buffer = {};
    if (const Result<void> checked = detail::check(gir_allocate_buffer(&raw_, &raw_info.raw, &buffer)); !checked) {
      return std::unexpected(checked.error());
    }

    return std::bit_cast<Buffer>(buffer);
  }

  auto allocate_image(const ImageInfo& info) const -> Result<Image> {
    detail::expect_idle(raw_.driver);
    const detail::ImageInfoC raw_info(info);
    GirImage image = {};
    if (const Result<void> checked = detail::check(gir_allocate_image(&raw_, &raw_info.raw, &image)); !checked) {
      return std::unexpected(checked.error());
    }

    return std::bit_cast<Image>(image);
  }

  // a persistent allocation is freed once the work submitted and the frames begun so far are done or
  // aborted, so it may go right after the submit that last uses it
  // a frame allocation needs no free, its memory comes back with the slot
  auto free(const Buffer& buffer) const -> void {
    detail::expect_idle(raw_.driver);
    const auto raw_buffer = std::bit_cast<GirBuffer>(buffer);
    gir_free_buffer(&raw_, &raw_buffer);
  }

  auto free(const Image& image) const -> void {
    detail::expect_idle(raw_.driver);
    const auto raw_image = std::bit_cast<GirImage>(image);
    gir_free_image(&raw_, &raw_image);
  }

  // a CpuToGpu buffer for usage holding the bytes of data, padding included, for the caller to
  // import with Access::HostWrite
  // empty data still makes a buffer, one byte long, so there is always something to bind
  template <typename T>
    requires std::is_trivially_copyable_v<T>
  auto upload(BufferUsage usage, std::span<const T> data, std::string_view name = {}) const -> Result<Buffer> {
    const Result<Buffer> buffer = allocate_buffer({
      .size = std::max<u64>(data.size_bytes(), 1),
      .usage = usage,
      .location = MemoryLocation::CpuToGpu,
      .name = name,
    });
    if (!buffer) {
      return buffer;
    }

    if (buffer->mapped == nullptr) {
      free(*buffer);

      return std::unexpected(Error::NotMapped);
    }

    if (!data.empty()) {
      std::memcpy(buffer->mapped, data.data(), data.size_bytes());
    }

    return buffer;
  }

  // upload over any contiguous range, a vector or an array
  template <std::ranges::contiguous_range R>
    requires std::is_trivially_copyable_v<std::ranges::range_value_t<R>>
  auto upload(BufferUsage usage, const R& data, std::string_view name = {}) const -> Result<Buffer> {
    using T = std::ranges::range_value_t<R>;

    return upload(usage, std::span<const T>(std::ranges::data(data), std::ranges::size(data)), name);
  }

  auto operator==(const Allocator& other) const -> bool {
    return raw_.driver == other.raw_.driver && raw_.context == other.raw_.context;
  }

private:
  GirAllocator raw_ = {};
};

static_assert(std::is_trivially_copyable_v<Allocator>);
} // namespace gir
