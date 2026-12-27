#pragma once

#include <cstddef>
#include <cstring>
#include <optional>
#include <span>

#include "gir/base.hpp"
#include "gir/generated.hpp"

namespace gir {
struct Extent2D {
  u32 width = 0;
  u32 height = 0;

  auto operator==(const Extent2D&) const -> bool = default;
};

// a zero size in a copy region covers the whole image
struct Extent3D {
  u32 width = 0;
  u32 height = 0;
  u32 depth = 0;

  auto operator==(const Extent3D&) const -> bool = default;
};

struct Offset3D {
  i32 x = 0;
  i32 y = 0;
  i32 z = 0;

  auto operator==(const Offset3D&) const -> bool = default;
};

struct Rect2D {
  i32 x = 0;
  i32 y = 0;
  u32 width = 0;
  u32 height = 0;

  auto operator==(const Rect2D&) const -> bool = default;
};

// a rectangle given absolutely, as fractions of the render area, or as the whole framebuffer
struct Rect2DSpec {
  Rect2DKind kind = Rect2DKind::Framebuffer;
  // x, y, width and height, as i32, i32, u32, u32 or as four f32 by kind
  std::array<u32, 4> data = {};

  static constexpr auto framebuffer() -> Rect2DSpec { return {}; }

  static constexpr auto absolute(i32 x, i32 y, u32 width, u32 height) -> Rect2DSpec {
    return {
      .kind = Rect2DKind::Absolute,
      .data = {std::bit_cast<u32>(x), std::bit_cast<u32>(y), width, height},
    };
  }

  static constexpr auto absolute(const Rect2D& rect) -> Rect2DSpec {
    return absolute(rect.x, rect.y, rect.width, rect.height);
  }

  static constexpr auto relative(f32 x, f32 y, f32 width, f32 height) -> Rect2DSpec {
    return {
      .kind = Rect2DKind::Relative,
      .data = {std::bit_cast<u32>(x), std::bit_cast<u32>(y), std::bit_cast<u32>(width), std::bit_cast<u32>(height)},
    };
  }

  constexpr auto as_absolute() const -> std::optional<Rect2D> {
    if (kind != Rect2DKind::Absolute) {
      return std::nullopt;
    }

    return Rect2D{std::bit_cast<i32>(data[0]), std::bit_cast<i32>(data[1]), data[2], data[3]};
  }

  // x, y, width and height as fractions of the render area
  constexpr auto as_relative() const -> std::optional<std::array<f32, 4>> {
    if (kind != Rect2DKind::Relative) {
      return std::nullopt;
    }

    return std::array<f32, 4>{
      std::bit_cast<f32>(data[0]),
      std::bit_cast<f32>(data[1]),
      std::bit_cast<f32>(data[2]),
      std::bit_cast<f32>(data[3]),
    };
  }

  // the pixels this covers within area
  auto resolve(const Rect2D& area) const -> Rect2D {
    const GirRect2D resolved = gir_rect2d_resolve(std::bit_cast<GirRect2DSpec>(*this), std::bit_cast<GirRect2D>(area));

    return std::bit_cast<Rect2D>(resolved);
  }

  auto operator==(const Rect2DSpec&) const -> bool = default;
};

// levels and layers of an image, counts of REMAINING run to its end
struct Subresource {
  u32 base_level = 0;
  u32 level_count = REMAINING;
  u32 base_layer = 0;
  u32 layer_count = REMAINING;

  static constexpr auto whole() -> Subresource { return {}; }

  // one level, every layer
  static constexpr auto mip(u32 level) -> Subresource { return {.base_level = level, .level_count = 1}; }

  auto operator==(const Subresource&) const -> bool = default;
};

struct ExternalBuffer {
  u64 handle = 0;
  u64 driver_data = 0;

  auto operator==(const ExternalBuffer&) const -> bool = default;
};

struct ExternalImage {
  u64 handle = 0;
  u64 view = 0;
  u64 driver_data = 0;

  auto operator==(const ExternalImage&) const -> bool = default;
};

// a swapchain the driver imported
struct Swapchain {
  u64 handle = 0;
  u64 driver_data = 0;

  auto operator==(const Swapchain&) const -> bool = default;
};

// a sampler the application owns, a VkSampler under Vulkan and a WGPUSampler under WebGPU
struct Sampler {
  u64 handle = 0;

  auto operator==(const Sampler&) const -> bool = default;
};

// a texel buffer view the application owns, a VkBufferView under Vulkan
struct BufferView {
  u64 handle = 0;

  auto operator==(const BufferView&) const -> bool = default;
};

// an acceleration structure the application owns, a VkAccelerationStructureKHR under Vulkan
struct AccelerationStructure {
  u64 handle = 0;

  auto operator==(const AccelerationStructure&) const -> bool = default;
};

struct ExternalQueryPool {
  u64 handle = 0;
  u64 driver_data = 0;

  auto operator==(const ExternalQueryPool&) const -> bool = default;
};

struct QueryPool {
  ExternalQueryPool external = {};
  QueryType type = QueryType::Timestamp;
  u32 count = 0;

  auto operator==(const QueryPool&) const -> bool = default;
};

// a device address a build reads, patched in from a buffer of the module when it records
struct AccelerationStructureAddress {
  u32 build_index = 0;
  u32 geometry_index = 0;
  AccelerationStructureAddressKind kind = AccelerationStructureAddressKind::Vertices;
  ValueId buffer = ValueId::Invalid;
  u64 offset = 0;

  auto operator==(const AccelerationStructureAddress&) const -> bool = default;
};

// a resource a pass or build uses, with how
struct ResourceAccess {
  ValueId resource = ValueId::Invalid;
  Access access = Access::Empty;

  auto operator==(const ResourceAccess&) const -> bool = default;
};

// a buffer range as the driver hands it out, it does not own the memory
struct Buffer {
  ExternalBuffer external = {};
  u64 offset = 0;
  u64 size = 0;
  // the host's address of offset, null when not host visible or wrapped from outside
  void* mapped = nullptr;

  auto is_null() const -> bool { return external.handle == 0; }

  // the range's host memory, empty when it is not mapped
  auto mapped_span() const -> std::span<std::byte> {
    if (mapped == nullptr) {
      return {};
    }

    return {static_cast<std::byte*>(mapped), static_cast<usize>(size)};
  }

  // a part of this range, whose mapping moves with it, a size of WHOLE_SIZE runs to its end
  auto slice(u64 relative_offset, u64 slice_size = WHOLE_SIZE) const -> std::optional<Buffer> {
    if (relative_offset > size) {
      return std::nullopt;
    }

    const u64 rest = size - relative_offset;
    const u64 length = slice_size == WHOLE_SIZE ? rest : slice_size;
    if (length > rest) {
      return std::nullopt;
    }

    void* sliced = mapped == nullptr ? nullptr : static_cast<std::byte*>(mapped) + relative_offset;

    return Buffer{.external = external, .offset = offset + relative_offset, .size = length, .mapped = sliced};
  }

  // copies data into the mapped range at byte at
  auto write(u64 at, std::span<const u8> data) const -> Result<void> {
    const Result<std::byte*> target = host_range(at, data.size());
    if (!target) {
      return std::unexpected(target.error());
    }

    if (!data.empty()) {
      std::memcpy(*target, data.data(), data.size());
    }

    return {};
  }

  // copies the mapped range from byte at into data
  auto read(u64 at, std::span<u8> data) const -> Result<void> {
    const Result<std::byte*> source = host_range(at, data.size());
    if (!source) {
      return std::unexpected(source.error());
    }

    if (!data.empty()) {
      std::memcpy(data.data(), *source, data.size());
    }

    return {};
  }

  auto operator==(const Buffer&) const -> bool = default;

private:
  auto host_range(u64 at, usize length) const -> Result<std::byte*> {
    if (at > size || length > size - at) {
      return std::unexpected(Error::OutOfBounds);
    }

    if (mapped == nullptr) {
      return std::unexpected(Error::NotMapped);
    }

    return static_cast<std::byte*>(mapped) + at;
  }
};

// an image, or a range of one, as the driver hands it out
struct Image {
  ExternalImage external = {};
  Extent3D extent = {};
  Format format = Format::Undefined;
  Samples samples = Samples::e1;
  ImageType image_type = ImageType::e2D;
  ImageViewType view_type = ImageViewType::Auto;
  ImageUsage usage = ImageUsage::None;
  u32 base_level = 0;
  u32 level_count = 1;
  u32 base_layer = 0;
  u32 layer_count = 1;
  // made with concurrent sharing, so it moves between queue families without ownership transfers
  bool is_concurrent = false;

  auto is_null() const -> bool { return external.handle == 0; }

  auto operator==(const Image&) const -> bool = default;
};

// an image with the range and format a recorder resolved for a handle
struct ImageView {
  Image image = {};
  // absolute within the image, not relative to its own base level and layer
  Subresource range = {};
  Format format = Format::Undefined;
  ImageViewType view_type = ImageViewType::Auto;

  auto operator==(const ImageView&) const -> bool = default;
};

// a clear color or depth and stencil, each factory sets all 16 bytes
struct ClearValue {
  std::array<u32, 4> bits = {};

  static constexpr auto color(f32 r, f32 g, f32 b, f32 a) -> ClearValue {
    return {{std::bit_cast<u32>(r), std::bit_cast<u32>(g), std::bit_cast<u32>(b), std::bit_cast<u32>(a)}};
  }

  static constexpr auto color(const std::array<f32, 4>& rgba) -> ClearValue {
    return color(rgba[0], rgba[1], rgba[2], rgba[3]);
  }

  static constexpr auto color_u32(const std::array<u32, 4>& rgba) -> ClearValue { return {rgba}; }

  static constexpr auto color_i32(const std::array<i32, 4>& rgba) -> ClearValue {
    return {
      {std::bit_cast<u32>(rgba[0]),
       std::bit_cast<u32>(rgba[1]),
       std::bit_cast<u32>(rgba[2]),
       std::bit_cast<u32>(rgba[3])}
    };
  }

  static constexpr auto depth_stencil(f32 depth, u32 stencil = 0) -> ClearValue {
    return {{std::bit_cast<u32>(depth), stencil, 0, 0}};
  }

  auto operator==(const ClearValue&) const -> bool = default;
};

// the default copies all of the source to the start of the destination
struct BufferCopy {
  u64 src_offset = 0;
  u64 dst_offset = 0;
  u64 size = WHOLE_SIZE;

  auto operator==(const BufferCopy&) const -> bool = default;
};

struct BufferImageCopy {
  u64 buffer_offset = 0;
  u32 buffer_row_length = 0;
  u32 buffer_image_height = 0;
  Offset3D image_offset = {};
  Extent3D image_extent = {};
  u32 mip_level = 0;
  u32 base_layer = 0;
  u32 layer_count = 1;
  Aspect aspect = Aspect::None;

  auto operator==(const BufferImageCopy&) const -> bool = default;
};

struct ImageCopy {
  u32 src_mip = 0;
  u32 dst_mip = 0;
  u32 src_layer = 0;
  u32 dst_layer = 0;
  u32 layer_count = 1;
  Offset3D src_offset = {};
  Offset3D dst_offset = {};
  Extent3D extent = {};

  auto operator==(const ImageCopy&) const -> bool = default;
};

// a position on one of the driver's queues, reached once the queue's work up to it is done
// points on one queue are ordered by value, points on different queues are not
struct SyncPoint {
  // the driver's queue index, several domains may share a queue
  u32 queue = 0;
  // 0 names nothing and is always reached
  u64 value = 0;

  auto operator==(const SyncPoint&) const -> bool = default;
};

// what to make a buffer as, gir copies the name
struct BufferInfo {
  u64 size = 0;
  BufferUsage usage = BufferUsage::None;
  MemoryLocation location = MemoryLocation::Unknown;
  u64 alignment = 0;
  std::string_view name = {};
};

// what to make an image as, gir copies the name and view formats
struct ImageInfo {
  Extent3D extent = {.depth = 1};
  Format format = Format::Undefined;
  ImageUsage usage = ImageUsage::None;
  ImageType image_type = ImageType::e2D;
  ImageViewType view_type = ImageViewType::Auto;
  ImageFlags flags = ImageFlags::None;
  u32 mip_levels = 1;
  u32 array_layers = 1;
  Samples samples = Samples::e1;
  MemoryLocation location = MemoryLocation::Unknown;
  // formats views may take besides format, with ImageFlags::MutableFormat
  std::span<const Format> view_formats = {};
  bool is_concurrent = false;
  std::string_view name = {};
};

// what a context did so far
struct ContextStats {
  u64 frames = 0;
  u64 hits = 0;
  // includes compiles that failed
  u64 misses = 0;
  // frames that failed to compile, which ran nothing and cached nothing
  u64 failures = 0;
  u64 compile_ns = 0;
  u64 last_compile_ns = 0;
  // calls and passes dropped for errors while recording
  u64 record_errors = 0;
  // transient images that took over the image of one whose last use had passed
  u64 transient_images_shared = 0;
  // plans in the cache
  u32 cached = 0;

  auto operator==(const ContextStats&) const -> bool = default;
};

// a frame that went out
struct Submitted {
  // reached once the frame's work is done, wait on it with the driver that ran it
  SyncPoint sync_point = {};
  // the swapchain still presents but no longer matches its surface exactly
  bool suboptimal = false;

  auto operator==(const Submitted&) const -> bool = default;
};

GIR_CPP_SAME_LAYOUT(ValueId, GirValueId);
GIR_CPP_SAME_LAYOUT(PipelineId, GirPipelineId);
GIR_CPP_SAME_LAYOUT(Format, GirFormat);

GIR_CPP_SAME_LAYOUT(Extent2D, GirExtent2D);
GIR_CPP_SAME_OFFSET(Extent2D, width, GirExtent2D, width);
GIR_CPP_SAME_OFFSET(Extent2D, height, GirExtent2D, height);

GIR_CPP_SAME_LAYOUT(Extent3D, GirExtent3D);
GIR_CPP_SAME_OFFSET(Extent3D, width, GirExtent3D, width);
GIR_CPP_SAME_OFFSET(Extent3D, height, GirExtent3D, height);
GIR_CPP_SAME_OFFSET(Extent3D, depth, GirExtent3D, depth);

GIR_CPP_SAME_LAYOUT(Offset3D, GirOffset3D);
GIR_CPP_SAME_OFFSET(Offset3D, x, GirOffset3D, x);
GIR_CPP_SAME_OFFSET(Offset3D, y, GirOffset3D, y);
GIR_CPP_SAME_OFFSET(Offset3D, z, GirOffset3D, z);

GIR_CPP_SAME_LAYOUT(Rect2D, GirRect2D);
GIR_CPP_SAME_OFFSET(Rect2D, x, GirRect2D, x);
GIR_CPP_SAME_OFFSET(Rect2D, y, GirRect2D, y);
GIR_CPP_SAME_OFFSET(Rect2D, width, GirRect2D, width);
GIR_CPP_SAME_OFFSET(Rect2D, height, GirRect2D, height);

GIR_CPP_SAME_LAYOUT(Rect2DSpec, GirRect2DSpec);
GIR_CPP_SAME_OFFSET(Rect2DSpec, kind, GirRect2DSpec, kind);
GIR_CPP_SAME_OFFSET(Rect2DSpec, data, GirRect2DSpec, data);
static_assert(sizeof(GirRect2DSpec::data) == sizeof(Rect2DSpec::data));

GIR_CPP_SAME_LAYOUT(Subresource, GirSubresource);
GIR_CPP_SAME_OFFSET(Subresource, base_level, GirSubresource, base_level);
GIR_CPP_SAME_OFFSET(Subresource, level_count, GirSubresource, level_count);
GIR_CPP_SAME_OFFSET(Subresource, base_layer, GirSubresource, base_layer);
GIR_CPP_SAME_OFFSET(Subresource, layer_count, GirSubresource, layer_count);

GIR_CPP_SAME_LAYOUT(ExternalBuffer, GirExternalBuffer);
GIR_CPP_SAME_OFFSET(ExternalBuffer, handle, GirExternalBuffer, handle);
GIR_CPP_SAME_OFFSET(ExternalBuffer, driver_data, GirExternalBuffer, driver_data);

GIR_CPP_SAME_LAYOUT(ExternalImage, GirExternalImage);
GIR_CPP_SAME_OFFSET(ExternalImage, handle, GirExternalImage, handle);
GIR_CPP_SAME_OFFSET(ExternalImage, view, GirExternalImage, view);
GIR_CPP_SAME_OFFSET(ExternalImage, driver_data, GirExternalImage, driver_data);

GIR_CPP_SAME_LAYOUT(Swapchain, GirExternalSwapchain);
GIR_CPP_SAME_OFFSET(Swapchain, handle, GirExternalSwapchain, handle);
GIR_CPP_SAME_OFFSET(Swapchain, driver_data, GirExternalSwapchain, driver_data);

GIR_CPP_SAME_LAYOUT(Sampler, GirExternalSampler);
GIR_CPP_SAME_LAYOUT(BufferView, GirExternalBufferView);
GIR_CPP_SAME_LAYOUT(AccelerationStructure, GirExternalAccelerationStructure);

GIR_CPP_SAME_LAYOUT(ExternalQueryPool, GirExternalQueryPool);
GIR_CPP_SAME_OFFSET(ExternalQueryPool, handle, GirExternalQueryPool, handle);
GIR_CPP_SAME_OFFSET(ExternalQueryPool, driver_data, GirExternalQueryPool, driver_data);

GIR_CPP_SAME_LAYOUT(QueryPool, GirQueryPool);
GIR_CPP_SAME_OFFSET(QueryPool, external, GirQueryPool, external);
GIR_CPP_SAME_OFFSET(QueryPool, type, GirQueryPool, type);
GIR_CPP_SAME_OFFSET(QueryPool, count, GirQueryPool, count);

GIR_CPP_SAME_LAYOUT(AccelerationStructureAddress, GirAccelerationStructureAddress);
GIR_CPP_SAME_OFFSET(AccelerationStructureAddress, build_index, GirAccelerationStructureAddress, build_index);
GIR_CPP_SAME_OFFSET(AccelerationStructureAddress, geometry_index, GirAccelerationStructureAddress, geometry_index);
GIR_CPP_SAME_OFFSET(AccelerationStructureAddress, kind, GirAccelerationStructureAddress, kind);
GIR_CPP_SAME_OFFSET(AccelerationStructureAddress, buffer, GirAccelerationStructureAddress, buffer);
GIR_CPP_SAME_OFFSET(AccelerationStructureAddress, offset, GirAccelerationStructureAddress, offset);

GIR_CPP_SAME_LAYOUT(ResourceAccess, GirResourceAccess);
GIR_CPP_SAME_OFFSET(ResourceAccess, resource, GirResourceAccess, resource);
GIR_CPP_SAME_OFFSET(ResourceAccess, access, GirResourceAccess, access);

GIR_CPP_SAME_LAYOUT(Buffer, GirBuffer);
GIR_CPP_SAME_OFFSET(Buffer, external, GirBuffer, external);
GIR_CPP_SAME_OFFSET(Buffer, offset, GirBuffer, offset);
GIR_CPP_SAME_OFFSET(Buffer, size, GirBuffer, size);
GIR_CPP_SAME_OFFSET(Buffer, mapped, GirBuffer, mapped);

GIR_CPP_SAME_LAYOUT(Image, GirImage);
GIR_CPP_SAME_OFFSET(Image, external, GirImage, external);
GIR_CPP_SAME_OFFSET(Image, extent, GirImage, extent);
GIR_CPP_SAME_OFFSET(Image, format, GirImage, format);
GIR_CPP_SAME_OFFSET(Image, samples, GirImage, samples);
GIR_CPP_SAME_OFFSET(Image, image_type, GirImage, image_type);
GIR_CPP_SAME_OFFSET(Image, view_type, GirImage, view_type);
GIR_CPP_SAME_OFFSET(Image, usage, GirImage, usage);
GIR_CPP_SAME_OFFSET(Image, base_level, GirImage, base_level);
GIR_CPP_SAME_OFFSET(Image, level_count, GirImage, level_count);
GIR_CPP_SAME_OFFSET(Image, base_layer, GirImage, base_layer);
GIR_CPP_SAME_OFFSET(Image, layer_count, GirImage, layer_count);
GIR_CPP_SAME_OFFSET(Image, is_concurrent, GirImage, is_concurrent);

GIR_CPP_SAME_LAYOUT(ImageView, GirImageView);
GIR_CPP_SAME_OFFSET(ImageView, image, GirImageView, image);
GIR_CPP_SAME_OFFSET(ImageView, range, GirImageView, range);
GIR_CPP_SAME_OFFSET(ImageView, format, GirImageView, format);
GIR_CPP_SAME_OFFSET(ImageView, view_type, GirImageView, view_type);

GIR_CPP_SAME_LAYOUT(ClearValue, GirClearValue);
static_assert(sizeof(GirClearValue::depth_stencil) == 2 * sizeof(u32));

GIR_CPP_SAME_LAYOUT(BufferCopy, GirBufferCopy);
GIR_CPP_SAME_OFFSET(BufferCopy, src_offset, GirBufferCopy, src_offset);
GIR_CPP_SAME_OFFSET(BufferCopy, dst_offset, GirBufferCopy, dst_offset);
GIR_CPP_SAME_OFFSET(BufferCopy, size, GirBufferCopy, size);

GIR_CPP_SAME_LAYOUT(BufferImageCopy, GirBufferImageCopy);
GIR_CPP_SAME_OFFSET(BufferImageCopy, buffer_offset, GirBufferImageCopy, buffer_offset);
GIR_CPP_SAME_OFFSET(BufferImageCopy, buffer_row_length, GirBufferImageCopy, buffer_row_length);
GIR_CPP_SAME_OFFSET(BufferImageCopy, buffer_image_height, GirBufferImageCopy, buffer_image_height);
GIR_CPP_SAME_OFFSET(BufferImageCopy, image_offset, GirBufferImageCopy, image_offset);
GIR_CPP_SAME_OFFSET(BufferImageCopy, image_extent, GirBufferImageCopy, image_extent);
GIR_CPP_SAME_OFFSET(BufferImageCopy, mip_level, GirBufferImageCopy, mip_level);
GIR_CPP_SAME_OFFSET(BufferImageCopy, base_layer, GirBufferImageCopy, base_layer);
GIR_CPP_SAME_OFFSET(BufferImageCopy, layer_count, GirBufferImageCopy, layer_count);
GIR_CPP_SAME_OFFSET(BufferImageCopy, aspect, GirBufferImageCopy, aspect);

GIR_CPP_SAME_LAYOUT(ImageCopy, GirImageCopy);
GIR_CPP_SAME_OFFSET(ImageCopy, src_mip, GirImageCopy, src_mip);
GIR_CPP_SAME_OFFSET(ImageCopy, dst_mip, GirImageCopy, dst_mip);
GIR_CPP_SAME_OFFSET(ImageCopy, src_layer, GirImageCopy, src_layer);
GIR_CPP_SAME_OFFSET(ImageCopy, dst_layer, GirImageCopy, dst_layer);
GIR_CPP_SAME_OFFSET(ImageCopy, layer_count, GirImageCopy, layer_count);
GIR_CPP_SAME_OFFSET(ImageCopy, src_offset, GirImageCopy, src_offset);
GIR_CPP_SAME_OFFSET(ImageCopy, dst_offset, GirImageCopy, dst_offset);
GIR_CPP_SAME_OFFSET(ImageCopy, extent, GirImageCopy, extent);

GIR_CPP_SAME_LAYOUT(SyncPoint, GirSyncPoint);
GIR_CPP_SAME_OFFSET(SyncPoint, queue, GirSyncPoint, queue);
GIR_CPP_SAME_OFFSET(SyncPoint, value, GirSyncPoint, value);

GIR_CPP_SAME_LAYOUT(ContextStats, GirContextStats);
GIR_CPP_SAME_OFFSET(ContextStats, frames, GirContextStats, frames);
GIR_CPP_SAME_OFFSET(ContextStats, hits, GirContextStats, hits);
GIR_CPP_SAME_OFFSET(ContextStats, misses, GirContextStats, misses);
GIR_CPP_SAME_OFFSET(ContextStats, failures, GirContextStats, failures);
GIR_CPP_SAME_OFFSET(ContextStats, compile_ns, GirContextStats, compile_ns);
GIR_CPP_SAME_OFFSET(ContextStats, last_compile_ns, GirContextStats, last_compile_ns);
GIR_CPP_SAME_OFFSET(ContextStats, record_errors, GirContextStats, record_errors);
GIR_CPP_SAME_OFFSET(ContextStats, transient_images_shared, GirContextStats, transient_images_shared);
GIR_CPP_SAME_OFFSET(ContextStats, cached, GirContextStats, cached);

namespace detail {
// the C info of a BufferInfo, whose name lives as long as this
struct BufferInfoC {
  CString name;
  GirBufferInfo raw;

  explicit BufferInfoC(const BufferInfo& info)
      : name(info.name),
        raw{
          .size = info.size,
          .usage = static_cast<GirBufferUsage>(std::to_underlying(info.usage)),
          .location = static_cast<GirMemoryLocation>(info.location),
          .alignment = info.alignment,
          .name = name.c_str_or_null(),
        } {}
};

// the C info of an ImageInfo, whose name and view formats live as long as this
struct ImageInfoC {
  CString name;
  SmallArray<GirFormat, 8> view_formats;
  GirImageInfo raw;

  explicit ImageInfoC(const ImageInfo& info)
      : name(info.name),
        view_formats(info.view_formats),
        raw{
          .extent = std::bit_cast<GirExtent3D>(info.extent),
          .format = static_cast<GirFormat>(info.format),
          .usage = static_cast<GirImageUsage>(std::to_underlying(info.usage)),
          .image_type = static_cast<GirImageType>(info.image_type),
          .view_type = static_cast<GirImageViewType>(info.view_type),
          .flags = static_cast<GirImageFlags>(std::to_underlying(info.flags)),
          .mip_levels = info.mip_levels,
          .array_layers = info.array_layers,
          .samples = static_cast<GirSamples>(info.samples),
          .location = static_cast<GirMemoryLocation>(info.location),
          .view_formats_len = view_formats.size(),
          .view_formats = view_formats.data(),
          .is_concurrent = info.is_concurrent,
          .name = name.c_str_or_null(),
        } {}
};

// the other way, its name and view formats stay where info has them
inline auto image_info(const GirImageInfo& info) -> ImageInfo {
  static_assert(sizeof(Format) == sizeof(GirFormat));

  return {
    .extent = std::bit_cast<Extent3D>(info.extent),
    .format = static_cast<Format>(info.format),
    .usage = static_cast<ImageUsage>(info.usage),
    .image_type = static_cast<ImageType>(info.image_type),
    .view_type = static_cast<ImageViewType>(info.view_type),
    .flags = static_cast<ImageFlags>(info.flags),
    .mip_levels = info.mip_levels,
    .array_layers = info.array_layers,
    .samples = static_cast<Samples>(info.samples),
    .location = static_cast<MemoryLocation>(info.location),
    .view_formats = {reinterpret_cast<const Format*>(info.view_formats), info.view_formats_len},
    .is_concurrent = info.is_concurrent != 0,
    .name = info.name != nullptr ? std::string_view(info.name) : std::string_view(),
  };
}
} // namespace detail
} // namespace gir
