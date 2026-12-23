#pragma once

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <memory>
#include <new>
#include <optional>
#include <ranges>
#include <span>

#include "gir/base.hpp"
#include "gir/driver.hpp"
#include "gir/generated.hpp"
#include "gir/pipeline.hpp"
#include "gir/types.hpp"

namespace gir {
class Module;
class Program;
class PassCommands;
template <usize N>
class RenderPass;
template <usize N>
class ComputePass;

namespace detail {
// what a context keeps at a stable address, so its modules survive the context moving
struct ContextState {
  GirContext* raw = nullptr;
  Driver driver = {};
  FrameState frame = {};
  // a module of the context is recording, begin refuses until it submits or drops
  bool is_recording = false;
  std::optional<SyncPoint> last_sync_point = std::nullopt;

  // keeps a point a submit gave, which is zero when no work went out
  auto note(const GirSyncPoint& sync_point) -> void {
    if (sync_point.value != 0) {
      last_sync_point = std::bit_cast<SyncPoint>(sync_point);
    }
  }
};

inline auto domain(DomainFlag value) -> GirDomainFlag { return static_cast<GirDomainFlag>(std::to_underlying(value)); }

// the ids a pass was opened with, which its end gives back
template <usize N>
struct PassIds {
  explicit PassIds(std::span<const ResourceAccess, N> attachments) {
    std::ranges::transform(attachments, ids.begin(), &ResourceAccess::resource);
  }

  auto get() const -> std::array<ValueId, N> { return ids; }

  std::array<ValueId, N> ids = {};
};

// how many a span has is only known at run time, so there is nothing to unpack
template <>
struct PassIds<std::dynamic_extent> {
  explicit PassIds(std::span<const ResourceAccess>) {}

  auto get() const -> void {}
};
} // namespace detail

// a frame being recorded
// from Context::begin it is a view of the context's module, which submit consumes
// default constructed it stands alone, and runs through compile and Program::execute
// recording errors (a stale id, a use after export, a call in the wrong place) print to stderr,
// drop the call or the whole pass, and count in ContextStats::record_errors
class Module {
public:
  // a module of its own, freed with it
  Module() : raw_(gir_module_new()), owned_(std::make_unique<detail::FrameState>()) {
    if (raw_ == nullptr) {
      throw std::bad_alloc();
    }

    frame_ = owned_.get();
  }

  Module(Module&& other) noexcept
      : raw_(std::exchange(other.raw_, nullptr)),
        context_(std::exchange(other.context_, nullptr)),
        owned_(std::move(other.owned_)),
        frame_(std::exchange(other.frame_, nullptr)) {}

  auto operator=(Module&& other) noexcept -> Module& {
    if (this != &other) {
      release();
      raw_ = std::exchange(other.raw_, nullptr);
      context_ = std::exchange(other.context_, nullptr);
      owned_ = std::move(other.owned_);
      frame_ = std::exchange(other.frame_, nullptr);
    }

    return *this;
  }

  Module(const Module&) = delete;
  auto operator=(const Module&) -> Module& = delete;

  ~Module() { release(); }

  // the C module, which a submitted or moved from module, or one gir is running, refuses
  auto raw() const -> GirModule* {
    if (raw_ == nullptr) {
      throw std::logic_error("gir: the module was submitted or moved from");
    }

    if (frame_->is_running) {
      throw std::logic_error("gir: the module is running, a record callback may not record into it");
    }

    return raw_;
  }

  explicit operator bool() const { return raw_ != nullptr; }

  auto is_standalone() const -> bool { return owned_ != nullptr; }

  // compiles, or reuses the plan for the frame's shape, and runs the frame
  // record callbacks run inside this call, and the first one's exception is rethrown after it
  // a frame that fails to compile runs nothing and fails with Error::InvalidProgram, as does a
  // standalone or already submitted module
  // a frame whose work went out keeps its point in Context::last_sync_point even when this
  // fails, such as with Error::OutOfDate from a present
  auto submit() -> Result<Submitted>;

  // fails on cycles or descriptors that do not fit the driver's pipelines
  auto compile(const Driver& driver) const -> Result<Program>;

  // graph-owned GPU scratch, a host-visible location is refused, host memory comes from an Allocator
  auto transient_buffer(const BufferInfo& info) -> ValueId {
    const detail::BufferInfoC raw_info(info);

    return static_cast<ValueId>(gir_transient_buffer(raw(), &raw_info.raw));
  }

  auto transient_image(const ImageInfo& info) -> ValueId {
    const detail::ImageInfoC raw_info(info);

    return static_cast<ValueId>(gir_transient_image(raw(), &raw_info.raw));
  }

  // access is how the buffer was last used, a repeated import returns the same handle
  auto import_buffer(const Buffer& buffer, Access access) -> ValueId {
    const auto raw_buffer = std::bit_cast<GirBuffer>(buffer);

    return static_cast<ValueId>(gir_import_buffer(raw(), &raw_buffer, std::to_underlying(access)));
  }

  // access is how the image was last used
  auto import_image(const Image& image, Access access) -> ValueId {
    const auto raw_image = std::bit_cast<GirImage>(image);

    return static_cast<ValueId>(gir_import_image(raw(), &raw_image, std::to_underlying(access)));
  }

  auto set_name(ValueId resource, std::string_view name) -> Module& {
    const detail::CString text(name);
    gir_set_name(raw(), std::to_underlying(resource), text.c_str());

    return *this;
  }

  // a handle to part of an image, usable wherever the image is, a view of a buffer is an error
  auto view(
    ValueId image,
    const Subresource& range,
    Format format = Format::Undefined,
    ImageViewType view_type = ImageViewType::Auto
  ) -> ValueId {
    const auto raw_range = std::bit_cast<GirSubresource>(range);

    return static_cast<ValueId>(gir_view(
      raw(),
      std::to_underlying(image),
      &raw_range,
      static_cast<GirFormat>(format),
      static_cast<GirImageViewType>(view_type)
    ));
  }

  auto mip(ValueId image, u32 level) -> ValueId {
    return static_cast<ValueId>(gir_mip(raw(), std::to_underlying(image), level));
  }

  auto subrange(ValueId image, u32 base_mip, u32 mip_count, u32 base_layer, u32 layer_count) -> ValueId {
    return static_cast<ValueId>(
      gir_subrange(raw(), std::to_underlying(image), base_mip, mip_count, base_layer, layer_count)
    );
  }

  // what the image was made with, all zero for what is no image, a view tells its own format, levels
  // and layers and the extent of its first level
  // its name and view_formats are the module's, so they go with the frame's ids
  auto image_info(ValueId image) const -> ImageInfo {
    return detail::image_info(gir_image_info(raw(), std::to_underlying(image)));
  }

  // fills mips [base_level + 1, base_level + level_count) by blitting each from the one above
  auto generate_mips(ValueId image, u32 base_level, u32 level_count) -> Module& {
    gir_generate_mips(raw(), std::to_underlying(image), base_level, level_count);

    return *this;
  }

  auto acquire_next_image(const Swapchain& swapchain, Format format, Samples samples, const Extent2D& extent)
    -> ValueId {
    const auto raw_swapchain = std::bit_cast<GirExternalSwapchain>(swapchain);
    const auto raw_extent = std::bit_cast<GirExtent2D>(extent);

    return static_cast<ValueId>(gir_acquire_next_image(
      raw(),
      &raw_swapchain,
      static_cast<GirFormat>(format),
      static_cast<GirSamples>(samples),
      &raw_extent
    ));
  }

  // hands the resource on with access on dst_domain, nothing may use it after
  auto export_to(ValueId resource, Access access, DomainFlag dst_domain = DomainFlag::Graphics) -> Module& {
    gir_export_to(raw(), std::to_underlying(resource), std::to_underlying(access), detail::domain(dst_domain));

    return *this;
  }

  auto present(ValueId image) -> Module& {
    gir_present(raw(), std::to_underlying(image));

    return *this;
  }

  // keeps the work behind the final contents though nothing after the frame sees them
  auto keep(ValueId resource) -> Module& {
    gir_keep(raw(), std::to_underlying(resource));

    return *this;
  }

  // the frame's work starts after the point, one the driver never gave fails the submit
  auto after(SyncPoint sync_point) -> Module& {
    gir_after(raw(), std::bit_cast<GirSyncPoint>(sync_point));

    return *this;
  }

  auto clear(ValueId image, const ClearValue& value) -> Module& {
    const auto raw_value = std::bit_cast<GirClearValue>(value);
    gir_clear(raw(), std::to_underlying(image), &raw_value);

    return *this;
  }

  auto blit(ValueId src, ValueId dst, Filter filter = Filter::Linear) -> Module& {
    gir_blit(raw(), std::to_underlying(src), std::to_underlying(dst), static_cast<GirFilter>(filter));

    return *this;
  }

  auto copy_buffer_to_image(ValueId buffer, ValueId image) -> Module& {
    gir_copy_buffer_to_image(raw(), std::to_underlying(buffer), std::to_underlying(image));

    return *this;
  }

  auto copy_buffer_to_image_region(ValueId buffer, ValueId image, const BufferImageCopy& region) -> Module& {
    const auto raw_region = std::bit_cast<GirBufferImageCopy>(region);
    gir_copy_buffer_to_image_region(raw(), std::to_underlying(buffer), std::to_underlying(image), &raw_region);

    return *this;
  }

  auto copy_image_to_buffer(ValueId image, ValueId buffer) -> Module& {
    gir_copy_image_to_buffer(raw(), std::to_underlying(image), std::to_underlying(buffer));

    return *this;
  }

  auto copy_image_to_buffer_region(ValueId image, ValueId buffer, const BufferImageCopy& region) -> Module& {
    const auto raw_region = std::bit_cast<GirBufferImageCopy>(region);
    gir_copy_image_to_buffer_region(raw(), std::to_underlying(image), std::to_underlying(buffer), &raw_region);

    return *this;
  }

  // the default region copies all of src to the start of dst
  auto copy_buffer(ValueId src, ValueId dst, const BufferCopy& region = {}) -> Module& {
    const auto raw_region = std::bit_cast<GirBufferCopy>(region);
    gir_copy_buffer(raw(), std::to_underlying(src), std::to_underlying(dst), &raw_region);

    return *this;
  }

  // a size of WHOLE_SIZE fills from offset to the end
  auto fill_buffer(ValueId buffer, u32 data, u64 offset = 0, u64 size = WHOLE_SIZE) -> Module& {
    gir_fill_buffer(raw(), std::to_underlying(buffer), data, offset, size);

    return *this;
  }

  // gir copies the bytes
  auto update_buffer(ValueId buffer, std::span<const u8> data, u64 offset = 0) -> Module& {
    gir_update_buffer(raw(), std::to_underlying(buffer), data.size(), data.data(), offset);

    return *this;
  }

  auto copy_image(ValueId src, ValueId dst) -> Module& {
    gir_copy_image(raw(), std::to_underlying(src), std::to_underlying(dst));

    return *this;
  }

  auto copy_image_region(ValueId src, ValueId dst, const ImageCopy& region) -> Module& {
    const auto raw_region = std::bit_cast<GirImageCopy>(region);
    gir_copy_image_region(raw(), std::to_underlying(src), std::to_underlying(dst), &raw_region);

    return *this;
  }

  auto resolve(ValueId src, ValueId dst) -> Module& {
    gir_resolve(raw(), std::to_underlying(src), std::to_underlying(dst));

    return *this;
  }

  auto resolve_region(ValueId src, ValueId dst, const ImageCopy& region) -> Module& {
    const auto raw_region = std::bit_cast<GirImageCopy>(region);
    gir_resolve_region(raw(), std::to_underlying(src), std::to_underlying(dst), &raw_region);

    return *this;
  }

  // moves the copy, fill or update just recorded to domain's queue
  auto with_domain(DomainFlag domain) -> Module& {
    gir_with_domain(raw(), detail::domain(domain));

    return *this;
  }

  auto transient_query_pool(QueryType type, u32 count) -> ValueId {
    return static_cast<ValueId>(gir_transient_query_pool(raw(), static_cast<GirQueryType>(type), count));
  }

  // imports of one external pool return the same handle
  auto import_query_pool(const QueryPool& pool) -> ValueId {
    const auto raw_pool = std::bit_cast<GirQueryPool>(pool);

    return static_cast<ValueId>(gir_import_query_pool(raw(), &raw_pool));
  }

  // builds are the driver's own structs, read when the frame runs, so they must stay valid
  // until then, see retain and gir::vulkan::build_acceleration_structures
  auto build_acceleration_structures(
    const void* builds,
    u32 builds_len,
    std::span<const AccelerationStructureAddress> addresses,
    std::span<const ResourceAccess> resources
  ) -> Module& {
    const detail::SmallArray<GirAccelerationStructureAddress> raw_addresses(addresses);
    const detail::SmallArray<GirResourceAccess> raw_resources(resources);
    gir_build_acceleration_structures(
      raw(),
      builds,
      builds_len,
      raw_addresses.data(),
      raw_addresses.size(),
      raw_resources.data(),
      raw_resources.size()
    );

    return *this;
  }

  auto write_acceleration_structure_properties(
    ValueId source, AccelerationStructure structure, ValueId queries, u32 first_query = 0
  ) -> Module& {
    const auto raw_structure = std::bit_cast<GirExternalAccelerationStructure>(structure);
    gir_write_acceleration_structure_properties(
      raw(),
      std::to_underlying(source),
      &raw_structure,
      std::to_underlying(queries),
      first_query
    );

    return *this;
  }

  auto copy_acceleration_structure(
    ValueId src,
    ValueId dst,
    AccelerationStructure source,
    AccelerationStructure destination,
    AccelerationStructureCopyMode mode = AccelerationStructureCopyMode::Compact
  ) -> Module& {
    const auto raw_source = std::bit_cast<GirExternalAccelerationStructure>(source);
    const auto raw_destination = std::bit_cast<GirExternalAccelerationStructure>(destination);
    gir_copy_acceleration_structure(
      raw(),
      std::to_underlying(src),
      std::to_underlying(dst),
      &raw_source,
      &raw_destination,
      static_cast<GirAccelerationStructureCopyMode>(mode)
    );

    return *this;
  }

  // opens a render pass over every resource it uses with its access, end_rendering closes it
  // written out in braces, the end gives their ids back, and over a span it gives nothing
  template <usize N>
  auto begin_rendering(const ResourceAccess (&attachments)[N]) -> RenderPass<N>;
  auto begin_rendering(std::span<const ResourceAccess> attachments) -> RenderPass<std::dynamic_extent>;
  // begin_rendering with an explicit area, layer count and multiview mask
  template <usize N>
  auto begin_rendering_area(
    const ResourceAccess (&attachments)[N], const Extent2D& render_area, u32 layer_count = 1, u32 view_mask = 0
  ) -> RenderPass<N>;
  auto begin_rendering_area(
    std::span<const ResourceAccess> attachments, const Extent2D& render_area, u32 layer_count = 1, u32 view_mask = 0
  ) -> RenderPass<std::dynamic_extent>;
  // opens a compute pass over every resource it uses with its access, end_compute closes it
  // it gives the ids back the way end_rendering does
  template <usize N>
  auto begin_compute(const ResourceAccess (&attachments)[N]) -> ComputePass<N>;
  auto begin_compute(std::span<const ResourceAccess> attachments) -> ComputePass<std::dynamic_extent>;

  // keeps data alive until the frame's submit returns, or a standalone module is destroyed
  auto retain(std::shared_ptr<const void> data) -> Module& {
    GIR_ASSERT(frame_ != nullptr);
    frame_->retained.push_back(std::move(data));

    return *this;
  }

private:
  friend class Context;
  friend class Program;
  friend class PassCommands;

  Module(GirModule* raw, detail::ContextState* context) : raw_(raw), context_(context), frame_(&context->frame) {}

  auto release() -> void {
    if (owned_ != nullptr) {
      gir_module_free(raw_);
      owned_.reset();
    }

    // a view dropped unsubmitted, the context's next begin resets what it recorded
    if (context_ != nullptr) {
      context_->is_recording = false;
      context_->frame.clear();
    }

    raw_ = nullptr;
    context_ = nullptr;
    frame_ = nullptr;
  }

  // gir copies a trivially copyable callable into the module, others live on the heap
  template <typename F>
  auto push_callback(F&& function) -> void {
    using Function = std::decay_t<F>;
    using Inline = detail::InlineCallback<Function>;
    if constexpr (std::is_trivially_copyable_v<Function> && alignof(Inline) <= alignof(long long)) {
      const Inline callback{frame_, std::forward<F>(function)};
      gir_record(raw(), &detail::inline_trampoline<Function>, &callback, sizeof(callback));
    } else {
      auto callback = std::make_unique<detail::CallbackOf<Function>>(frame_, std::forward<F>(function));
      detail::Callback* user = callback.get();
      frame_->callbacks.push_back(std::move(callback));
      gir_record(raw(), &detail::trampoline, user, 0);
    }
  }

  GirModule* raw_ = nullptr;
  detail::ContextState* context_ = nullptr;
  std::unique_ptr<detail::FrameState> owned_ = nullptr;
  detail::FrameState* frame_ = nullptr;
};

// the builders render and compute passes share
// each hands the pass on the way it came, so a chain off begin_rendering moves into a variable, and one
// off a variable leaves it there
// a pass that is never ended is a recording error, which drops it, and so is using one after its end
class PassCommands {
public:
  PassCommands(const PassCommands&) = delete;
  auto operator=(const PassCommands&) -> PassCommands& = delete;
  auto operator=(PassCommands&&) -> PassCommands& = delete;

  // names the pass, for debug labels
  template <typename Self>
  auto with_name(this Self&& self, std::string_view name) -> Self&& {
    const detail::CString text(name);
    gir_with_name(self.raw(), text.c_str());

    return std::forward<Self>(self);
  }

  // gir copies the bytes
  template <typename Self>
  auto push_constant_bytes(this Self&& self, u32 offset, std::span<const u8> data) -> Self&& {
    gir_push_constant_bytes(self.raw(), offset, data.size(), data.data());

    return std::forward<Self>(self);
  }

  // the bytes of value, padding included, at offset 0
  template <typename T, typename Self>
    requires std::is_trivially_copyable_v<T>
  auto push_constants(this Self&& self, const T& value) -> Self&& {
    return std::forward<Self>(self).push_constant_bytes(0, bytes_of(value));
  }

  template <typename T, typename Self>
    requires std::is_trivially_copyable_v<T>
  auto push_constants_at(this Self&& self, u32 offset, const T& value) -> Self&& {
    return std::forward<Self>(self).push_constant_bytes(offset, bytes_of(value));
  }

  // the device address of buffer
  template <typename Self>
  auto push_constant_address(this Self&& self, u32 offset, ValueId buffer) -> Self&& {
    gir_push_constant_address(self.raw(), offset, std::to_underlying(buffer));

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto specialize(this Self&& self, u32 id, SpecValue value) -> Self&& {
    const auto raw_value = std::bit_cast<GirSpecValue>(value);
    gir_specialize(self.raw(), id, &raw_value);

    return std::forward<Self>(self);
  }

  template <typename T, typename Self>
  auto specialize_constant(this Self&& self, u32 id, T value) -> Self&& {
    return std::forward<Self>(self).specialize(id, SpecValue::from(value));
  }

  template <typename Self>
  auto bind_image(this Self&& self, u32 set, u32 binding, ValueId image) -> Self&& {
    gir_bind_image(self.raw(), set, binding, std::to_underlying(image));

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto bind_image(this Self&& self, u32 set, u32 binding, ValueId image, Format view_format) -> Self&& {
    gir_bind_image_format(self.raw(), set, binding, std::to_underlying(image), static_cast<GirFormat>(view_format));

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto bind_texture(this Self&& self, u32 set, u32 binding, ValueId image, Sampler sampler) -> Self&& {
    const auto raw_sampler = std::bit_cast<GirExternalSampler>(sampler);
    gir_bind_texture(self.raw(), set, binding, std::to_underlying(image), &raw_sampler);

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto bind_sampler(this Self&& self, u32 set, u32 binding, Sampler sampler) -> Self&& {
    const auto raw_sampler = std::bit_cast<GirExternalSampler>(sampler);
    gir_bind_sampler(self.raw(), set, binding, &raw_sampler);

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto bind_buffer(this Self&& self, u32 set, u32 binding, ValueId buffer) -> Self&& {
    gir_bind_buffer(self.raw(), set, binding, std::to_underlying(buffer));

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto bind_buffer_range(this Self&& self, u32 set, u32 binding, ValueId buffer, u64 offset, u64 range) -> Self&& {
    gir_bind_buffer_range(self.raw(), set, binding, std::to_underlying(buffer), offset, range);

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto bind_texel_buffer(this Self&& self, u32 set, u32 binding, ValueId buffer, BufferView view) -> Self&& {
    const auto raw_view = std::bit_cast<GirExternalBufferView>(view);
    gir_bind_texel_buffer(self.raw(), set, binding, std::to_underlying(buffer), &raw_view);

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto bind_acceleration_structure(
    this Self&& self, u32 set, u32 binding, ValueId backing_buffer, AccelerationStructure acceleration_structure
  ) -> Self&& {
    const auto raw_structure = std::bit_cast<GirExternalAccelerationStructure>(acceleration_structure);
    gir_bind_acceleration_structure(self.raw(), set, binding, std::to_underlying(backing_buffer), &raw_structure);

    return std::forward<Self>(self);
  }

  // gir calls function with a Recorder while it records the frame's commands, with the pass's
  // pipeline and state bound
  // it runs inside submit or execute, so whatever it references must live until then
  template <typename F, typename Self>
    requires std::invocable<std::decay_t<F>&, Recorder&>
  auto record(this Self&& self, F&& function) -> Self&& {
    self.module_->push_callback(std::forward<F>(function));

    return std::forward<Self>(self);
  }

  // the module the pass records into
  auto module() const -> Module& { return *module_; }

protected:
  explicit PassCommands(Module& module) : module_(&module) {}
  PassCommands(PassCommands&&) noexcept = default;
  ~PassCommands() = default;

  auto raw() const -> GirModule* { return module_->raw(); }

  Module* module_ = nullptr;
};

// an open render pass, which end_rendering closes
template <usize N>
class RenderPass : public PassCommands {
public:
  // ends the pass and gives back the ids it was opened with, in the same order
  //   const auto [lit, albedo] = module.begin_rendering({...}).draw(3, 1).end_rendering();
  // an id never changes, from here on it means the resource as this pass leaves it
  auto end_rendering() -> decltype(auto) {
    gir_end_rendering(raw());

    return ids_.get();
  }

  template <typename Self>
  auto bind_graphics_pipeline(this Self&& self, PipelineId pipeline) -> Self&& {
    gir_bind_graphics_pipeline(self.raw(), std::to_underlying(pipeline));

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto bind_vertex_buffer(this Self&& self, u32 binding, ValueId buffer, u64 offset = 0) -> Self&& {
    gir_bind_vertex_buffer(self.raw(), binding, std::to_underlying(buffer), offset);

    return std::forward<Self>(self);
  }

  // one offset per buffer
  template <typename Self>
  auto bind_vertex_buffers(
    this Self&& self, u32 first_binding, std::span<const ValueId> buffers, std::span<const u64> offsets
  ) -> Self&& {
    GIR_ASSERT(buffers.size() == offsets.size());
    const detail::SmallArray<GirValueId> ids(buffers);
    gir_bind_vertex_buffers(self.raw(), first_binding, ids.size(), ids.data(), offsets.data());

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto bind_index_buffer(this Self&& self, ValueId buffer, IndexType index_type, u64 offset = 0) -> Self&& {
    gir_bind_index_buffer(self.raw(), std::to_underlying(buffer), static_cast<GirIndexType>(index_type), offset);

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto set_primitive_topology(this Self&& self, PrimitiveTopology topology) -> Self&& {
    gir_set_primitive_topology(self.raw(), static_cast<GirPrimitiveTopology>(topology));

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto set_patch_control_points(this Self&& self, u32 count) -> Self&& {
    gir_set_patch_control_points(self.raw(), count);

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto set_depth(this Self&& self, const DepthState& depth) -> Self&& {
    const auto raw_depth = std::bit_cast<GirDepthState>(depth);
    gir_set_depth(self.raw(), &raw_depth);

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto set_stencil(this Self&& self, const StencilState& stencil) -> Self&& {
    const auto raw_stencil = std::bit_cast<GirStencilState>(stencil);
    gir_set_stencil(self.raw(), &raw_stencil);

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto set_rasterization(this Self&& self, const RasterizationState& rasterization) -> Self&& {
    const auto raw_rasterization = std::bit_cast<GirRasterizationState>(rasterization);
    gir_set_rasterization(self.raw(), &raw_rasterization);

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto set_dynamic_state(this Self&& self, DynamicState dynamic) -> Self&& {
    gir_set_dynamic_state(self.raw(), static_cast<GirDynamicState>(std::to_underlying(dynamic)));

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto set_viewport(this Self&& self, u32 index, const Viewport& viewport) -> Self&& {
    const auto raw_viewport = std::bit_cast<GirViewport>(viewport);
    gir_set_viewport(self.raw(), index, &raw_viewport);

    return std::forward<Self>(self);
  }

  // a viewport over rect and depth 0 to 1
  template <typename Self>
  auto set_viewport(this Self&& self, u32 index, const Rect2DSpec& rect) -> Self&& {
    const auto raw_rect = std::bit_cast<GirRect2DSpec>(rect);
    gir_set_viewport_rect(self.raw(), index, &raw_rect);

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto set_scissor(this Self&& self, u32 index, const Rect2DSpec& rect) -> Self&& {
    const auto raw_rect = std::bit_cast<GirRect2DSpec>(rect);
    gir_set_scissor(self.raw(), index, &raw_rect);

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto set_color_blend(this Self&& self, u32 index, const ColorBlendState& blend) -> Self&& {
    const auto raw_blend = std::bit_cast<GirColorBlendState>(blend);
    gir_set_color_blend(self.raw(), index, &raw_blend);

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto set_color_blend(this Self&& self, u32 index, BlendPreset preset) -> Self&& {
    gir_set_color_blend_preset(self.raw(), index, static_cast<GirBlendPreset>(preset));

    return std::forward<Self>(self);
  }

  // the blend of every color attachment
  template <typename Self>
  auto broadcast_color_blend(this Self&& self, const ColorBlendState& blend) -> Self&& {
    const auto raw_blend = std::bit_cast<GirColorBlendState>(blend);
    gir_broadcast_color_blend(self.raw(), &raw_blend);

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto broadcast_color_blend(this Self&& self, BlendPreset preset) -> Self&& {
    gir_broadcast_color_blend_preset(self.raw(), static_cast<GirBlendPreset>(preset));

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto draw(this Self&& self, u32 vertex_count, u32 instance_count) -> Self&& {
    gir_draw(self.raw(), vertex_count, instance_count);

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto draw_range(this Self&& self, u32 vertex_count, u32 instance_count, u32 first_vertex, u32 first_instance)
    -> Self&& {
    gir_draw_range(self.raw(), vertex_count, instance_count, first_vertex, first_instance);

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto draw_indexed(this Self&& self, u32 index_count, u32 instance_count) -> Self&& {
    gir_draw_indexed(self.raw(), index_count, instance_count);

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto draw_indexed_range(
    this Self&& self, u32 index_count, u32 instance_count, u32 first_index, i32 vertex_offset, u32 first_instance
  ) -> Self&& {
    gir_draw_indexed_range(self.raw(), index_count, instance_count, first_index, vertex_offset, first_instance);

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto draw_indirect(
    this Self&& self, ValueId buffer, u32 draw_count, u64 offset = 0, u32 stride = DRAW_INDIRECT_STRIDE
  ) -> Self&& {
    gir_draw_indirect(self.raw(), std::to_underlying(buffer), draw_count, offset, stride);

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto draw_indexed_indirect(
    this Self&& self, ValueId buffer, u32 draw_count, u64 offset = 0, u32 stride = DRAW_INDEXED_INDIRECT_STRIDE
  ) -> Self&& {
    gir_draw_indexed_indirect(self.raw(), std::to_underlying(buffer), draw_count, offset, stride);

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto draw_indirect_count(
    this Self&& self,
    ValueId buffer,
    u64 offset,
    ValueId count_buffer,
    u64 count_offset,
    u32 max_draw_count,
    u32 stride = DRAW_INDIRECT_STRIDE
  ) -> Self&& {
    gir_draw_indirect_count(
      self.raw(),
      std::to_underlying(buffer),
      offset,
      std::to_underlying(count_buffer),
      count_offset,
      max_draw_count,
      stride
    );

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto draw_indexed_indirect_count(
    this Self&& self,
    ValueId buffer,
    u64 offset,
    ValueId count_buffer,
    u64 count_offset,
    u32 max_draw_count,
    u32 stride = DRAW_INDEXED_INDIRECT_STRIDE
  ) -> Self&& {
    gir_draw_indexed_indirect_count(
      self.raw(),
      std::to_underlying(buffer),
      offset,
      std::to_underlying(count_buffer),
      count_offset,
      max_draw_count,
      stride
    );

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto draw_mesh_tasks(this Self&& self, u32 x, u32 y, u32 z) -> Self&& {
    gir_draw_mesh_tasks(self.raw(), x, y, z);

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto draw_mesh_tasks_indirect(
    this Self&& self, ValueId buffer, u32 draw_count, u64 offset = 0, u32 stride = DRAW_MESH_TASKS_INDIRECT_STRIDE
  ) -> Self&& {
    gir_draw_mesh_tasks_indirect(self.raw(), std::to_underlying(buffer), draw_count, offset, stride);

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto draw_mesh_tasks_indirect_count(
    this Self&& self,
    ValueId buffer,
    u64 offset,
    ValueId count_buffer,
    u64 count_offset,
    u32 max_draw_count,
    u32 stride = DRAW_MESH_TASKS_INDIRECT_STRIDE
  ) -> Self&& {
    gir_draw_mesh_tasks_indirect_count(
      self.raw(),
      std::to_underlying(buffer),
      offset,
      std::to_underlying(count_buffer),
      count_offset,
      max_draw_count,
      stride
    );

    return std::forward<Self>(self);
  }

private:
  friend class Module;

  RenderPass(Module& module, std::span<const ResourceAccess, N> attachments)
      : PassCommands(module),
        ids_(attachments) {}

  detail::PassIds<N> ids_;
};

// an open compute pass, which end_compute closes
template <usize N>
class ComputePass : public PassCommands {
public:
  // ends the pass and gives back the ids it was opened with, in the same order
  //   const auto [depth, hiz] = module.begin_compute({...}).dispatch(1).end_compute();
  // an id never changes, from here on it means the resource as this pass leaves it
  auto end_compute() -> decltype(auto) {
    gir_end_compute(raw());

    return ids_.get();
  }

  template <typename Self>
  auto bind_compute_pipeline(this Self&& self, PipelineId pipeline) -> Self&& {
    gir_bind_compute_pipeline(self.raw(), std::to_underlying(pipeline));

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto bind_ray_tracing_pipeline(this Self&& self, PipelineId pipeline) -> Self&& {
    gir_bind_ray_tracing_pipeline(self.raw(), std::to_underlying(pipeline));

    return std::forward<Self>(self);
  }

  // runs the pass on domain's queue
  template <typename Self>
  auto with_domain(this Self&& self, DomainFlag domain) -> Self&& {
    gir_with_domain(self.raw(), detail::domain(domain));

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto dispatch(this Self&& self, u32 groups_x, u32 groups_y = 1, u32 groups_z = 1) -> Self&& {
    gir_dispatch(self.raw(), groups_x, groups_y, groups_z);

    return std::forward<Self>(self);
  }

  // enough groups of the pipeline's local size to cover the invocations
  template <typename Self>
  auto dispatch_invocations(this Self&& self, u32 x, u32 y = 1, u32 z = 1) -> Self&& {
    gir_dispatch_invocations(self.raw(), x, y, z);

    return std::forward<Self>(self);
  }

  // one invocation per pixel of image, scaled per axis
  template <typename Self>
  auto dispatch_invocations_per_pixel(this Self&& self, ValueId image, std::array<f32, 3> scale = {1.0f, 1.0f, 1.0f})
    -> Self&& {
    gir_dispatch_invocations_per_pixel(self.raw(), std::to_underlying(image), scale.data());

    return std::forward<Self>(self);
  }

  // one invocation per element_size bytes of buffer, scaled
  template <typename Self>
  auto dispatch_invocations_per_element(this Self&& self, ValueId buffer, u64 element_size, f32 scale = 1.0f)
    -> Self&& {
    gir_dispatch_invocations_per_element(self.raw(), std::to_underlying(buffer), element_size, scale);

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto dispatch_indirect(this Self&& self, ValueId buffer, u64 offset = 0) -> Self&& {
    gir_dispatch_indirect(self.raw(), std::to_underlying(buffer), offset);

    return std::forward<Self>(self);
  }

  template <typename Self>
  auto trace_rays(this Self&& self, u32 width, u32 height, u32 depth = 1) -> Self&& {
    gir_trace_rays(self.raw(), width, height, depth);

    return std::forward<Self>(self);
  }

private:
  friend class Module;

  ComputePass(Module& module, std::span<const ResourceAccess, N> attachments)
      : PassCommands(module),
        ids_(attachments) {}

  detail::PassIds<N> ids_;
};

// a compiled module, which keeps the driver's pipelines it was compiled against
class Program {
public:
  Program() = default;

  Program(Program&& other) noexcept
      : raw_(std::exchange(other.raw_, nullptr)),
        driver_(other.driver_),
        last_sync_point_(other.last_sync_point_) {}

  auto operator=(Program&& other) noexcept -> Program& {
    if (this != &other) {
      release();
      raw_ = std::exchange(other.raw_, nullptr);
      driver_ = other.driver_;
      last_sync_point_ = other.last_sync_point_;
    }

    return *this;
  }

  Program(const Program&) = delete;
  auto operator=(const Program&) -> Program& = delete;

  ~Program() { release(); }

  auto raw() const -> GirProgram* { return raw_; }

  explicit operator bool() const { return raw_ != nullptr; }

  // the driver the program was compiled against and runs on
  auto driver() const -> Driver { return driver_; }

  // the point of the last execute whose work went out, kept when the execute failed after
  auto last_sync_point() const -> std::optional<SyncPoint> { return last_sync_point_; }

  // runs the program with module's values through the driver's own ring
  // module must have the shape the program was compiled from, gir checks only its instruction
  // count, and its record callbacks run inside this call
  auto execute(const Module& module) const -> Result<Submitted> {
    GIR_ASSERT(raw_ != nullptr);
    detail::expect_idle(driver_.raw());
    GirModule* raw_module = module.raw();
    GirSyncPoint sync_point = {};
    GirResult result = GIR_SUCCESS;
    {
      const detail::RunningScope running(driver_.raw());
      module.frame_->is_running = true;
      result = gir_execute(raw_, raw_module, driver_.raw(), &sync_point);
      module.frame_->is_running = false;
    }

    if (sync_point.value != 0) {
      last_sync_point_ = std::bit_cast<SyncPoint>(sync_point);
    }

    module.frame_->rethrow();

    return detail::submitted(result, sync_point);
  }

private:
  friend class Module;

  Program(GirProgram* raw, Driver driver) : raw_(raw), driver_(driver) {}

  auto release() -> void {
    if (raw_ != nullptr) {
      gir_program_free(raw_);
      raw_ = nullptr;
    }
  }

  GirProgram* raw_ = nullptr;
  Driver driver_ = {};
  mutable std::optional<SyncPoint> last_sync_point_ = std::nullopt;
};

inline auto Module::submit() -> Result<Submitted> {
  if (context_ == nullptr) {
    return std::unexpected(Error::InvalidProgram);
  }

  detail::expect_idle(context_->driver.raw());
  detail::ContextState* context = std::exchange(context_, nullptr);
  raw_ = nullptr;
  frame_ = nullptr;
  context->is_recording = false;
  GirSyncPoint sync_point = {};
  GirResult result = GIR_SUCCESS;
  {
    const detail::RunningScope running(context->driver.raw());
    result = gir_submit(context->raw, &sync_point);
  }

  context->note(sync_point);
  // gir runs callbacks only inside submit, so they can go now
  std::exception_ptr error = std::exchange(context->frame.error, nullptr);
  context->frame.clear();
  if (error) {
    std::rethrow_exception(error);
  }

  return detail::submitted(result, sync_point);
}

inline auto Module::compile(const Driver& driver) const -> Result<Program> {
  detail::expect_idle(driver.raw());
  GirProgram* program = gir_module_compile(raw(), &driver.raw()->pipelines);
  if (program == nullptr) {
    return std::unexpected(Error::InvalidProgram);
  }

  return Program(program, driver);
}

template <usize N>
auto Module::begin_rendering(const ResourceAccess (&attachments)[N]) -> RenderPass<N> {
  begin_rendering(std::span<const ResourceAccess>(attachments));

  return RenderPass<N>(*this, attachments);
}

inline auto Module::begin_rendering(std::span<const ResourceAccess> attachments) -> RenderPass<std::dynamic_extent> {
  const detail::SmallArray<GirResourceAccess> raw_attachments(attachments);
  gir_begin_rendering(raw(), raw_attachments.data(), raw_attachments.size());

  return RenderPass<std::dynamic_extent>(*this, attachments);
}

template <usize N>
auto Module::begin_rendering_area(
  const ResourceAccess (&attachments)[N], const Extent2D& render_area, u32 layer_count, u32 view_mask
) -> RenderPass<N> {
  begin_rendering_area(std::span<const ResourceAccess>(attachments), render_area, layer_count, view_mask);

  return RenderPass<N>(*this, attachments);
}

inline auto Module::begin_rendering_area(
  std::span<const ResourceAccess> attachments, const Extent2D& render_area, u32 layer_count, u32 view_mask
) -> RenderPass<std::dynamic_extent> {
  const detail::SmallArray<GirResourceAccess> raw_attachments(attachments);
  const auto raw_area = std::bit_cast<GirExtent2D>(render_area);
  gir_begin_rendering_area(raw(), raw_attachments.data(), raw_attachments.size(), &raw_area, layer_count, view_mask);

  return RenderPass<std::dynamic_extent>(*this, attachments);
}

template <usize N>
auto Module::begin_compute(const ResourceAccess (&attachments)[N]) -> ComputePass<N> {
  begin_compute(std::span<const ResourceAccess>(attachments));

  return ComputePass<N>(*this, attachments);
}

inline auto Module::begin_compute(std::span<const ResourceAccess> attachments) -> ComputePass<std::dynamic_extent> {
  const detail::SmallArray<GirResourceAccess> raw_attachments(attachments);
  gir_begin_compute(raw(), raw_attachments.data(), raw_attachments.size());

  return ComputePass<std::dynamic_extent>(*this, attachments);
}
} // namespace gir
