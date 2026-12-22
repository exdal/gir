#pragma once

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <initializer_list>
#include <memory>
#include <new>
#include <optional>
#include <ranges>

#include "gir/base.hpp"
#include "gir/driver.hpp"
#include "gir/generated.hpp"
#include "gir/pipeline.hpp"
#include "gir/types.hpp"

namespace gir {
class Module;
class Program;
class RenderPass;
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

  // opens a render pass over every resource it uses with its access, the guard ends it
  auto begin_rendering(std::span<const ResourceAccess> attachments) -> RenderPass;
  auto begin_rendering(std::initializer_list<ResourceAccess> attachments) -> RenderPass;
  // begin_rendering with an explicit area, layer count and multiview mask
  auto begin_rendering_area(
    std::span<const ResourceAccess> attachments, const Extent2D& render_area, u32 layer_count = 1, u32 view_mask = 0
  ) -> RenderPass;
  auto begin_rendering_area(
    std::initializer_list<ResourceAccess> attachments,
    const Extent2D& render_area,
    u32 layer_count = 1,
    u32 view_mask = 0
  ) -> RenderPass;
  // opens a compute pass over every resource it uses with its access, the guard ends it
  auto begin_compute(std::span<const ResourceAccess> attachments) -> ComputePass;
  auto begin_compute(std::initializer_list<ResourceAccess> attachments) -> ComputePass;

  // keeps data alive until the frame's submit returns, or a standalone module is destroyed
  auto retain(std::shared_ptr<const void> data) -> Module& {
    GIR_ASSERT(frame_ != nullptr);
    frame_->retained.push_back(std::move(data));

    return *this;
  }

private:
  friend class Context;
  friend class Program;
  template <typename>
  friend class PassCommands;
  friend class RenderPass;
  friend class ComputePass;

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
template <typename Derived>
class PassCommands {
public:
  PassCommands(const PassCommands&) = delete;
  auto operator=(const PassCommands&) -> PassCommands& = delete;
  auto operator=(PassCommands&&) -> PassCommands& = delete;

  // names the pass, for debug labels
  auto with_name(std::string_view name) -> Derived& {
    const detail::CString text(name);
    gir_with_name(raw(), text.c_str());

    return derived();
  }

  // gir copies the bytes
  auto push_constant_bytes(u32 offset, std::span<const u8> data) -> Derived& {
    gir_push_constant_bytes(raw(), offset, data.size(), data.data());

    return derived();
  }

  // the bytes of value, padding included, at offset 0
  template <typename T>
    requires std::is_trivially_copyable_v<T>
  auto push_constants(const T& value) -> Derived& {
    return push_constant_bytes(0, bytes_of(value));
  }

  template <typename T>
    requires std::is_trivially_copyable_v<T>
  auto push_constants_at(u32 offset, const T& value) -> Derived& {
    return push_constant_bytes(offset, bytes_of(value));
  }

  // the device address of buffer
  auto push_constant_address(u32 offset, ValueId buffer) -> Derived& {
    gir_push_constant_address(raw(), offset, std::to_underlying(buffer));

    return derived();
  }

  auto specialize(u32 id, SpecValue value) -> Derived& {
    const auto raw_value = std::bit_cast<GirSpecValue>(value);
    gir_specialize(raw(), id, &raw_value);

    return derived();
  }

  template <typename T>
  auto specialize_constant(u32 id, T value) -> Derived& {
    return specialize(id, SpecValue::from(value));
  }

  auto bind_image(u32 set, u32 binding, ValueId image) -> Derived& {
    gir_bind_image(raw(), set, binding, std::to_underlying(image));

    return derived();
  }

  auto bind_image(u32 set, u32 binding, ValueId image, Format view_format) -> Derived& {
    gir_bind_image_format(raw(), set, binding, std::to_underlying(image), static_cast<GirFormat>(view_format));

    return derived();
  }

  auto bind_texture(u32 set, u32 binding, ValueId image, Sampler sampler) -> Derived& {
    const auto raw_sampler = std::bit_cast<GirExternalSampler>(sampler);
    gir_bind_texture(raw(), set, binding, std::to_underlying(image), &raw_sampler);

    return derived();
  }

  auto bind_sampler(u32 set, u32 binding, Sampler sampler) -> Derived& {
    const auto raw_sampler = std::bit_cast<GirExternalSampler>(sampler);
    gir_bind_sampler(raw(), set, binding, &raw_sampler);

    return derived();
  }

  auto bind_buffer(u32 set, u32 binding, ValueId buffer) -> Derived& {
    gir_bind_buffer(raw(), set, binding, std::to_underlying(buffer));

    return derived();
  }

  auto bind_buffer_range(u32 set, u32 binding, ValueId buffer, u64 offset, u64 range) -> Derived& {
    gir_bind_buffer_range(raw(), set, binding, std::to_underlying(buffer), offset, range);

    return derived();
  }

  auto bind_texel_buffer(u32 set, u32 binding, ValueId buffer, BufferView view) -> Derived& {
    const auto raw_view = std::bit_cast<GirExternalBufferView>(view);
    gir_bind_texel_buffer(raw(), set, binding, std::to_underlying(buffer), &raw_view);

    return derived();
  }

  auto bind_acceleration_structure(
    u32 set, u32 binding, ValueId backing_buffer, AccelerationStructure acceleration_structure
  ) -> Derived& {
    const auto raw_structure = std::bit_cast<GirExternalAccelerationStructure>(acceleration_structure);
    gir_bind_acceleration_structure(raw(), set, binding, std::to_underlying(backing_buffer), &raw_structure);

    return derived();
  }

  // gir calls function with a Recorder while it records the frame's commands, with the pass's
  // pipeline and state bound
  // it runs inside submit or execute, so whatever it references must live until then
  template <typename F>
    requires std::invocable<std::decay_t<F>&, Recorder&>
  auto record(F&& function) -> Derived& {
    module_->push_callback(std::forward<F>(function));

    return derived();
  }

  // the module the pass records into
  auto module() const -> Module& { return *module_; }

protected:
  explicit PassCommands(Module& module) : module_(&module) {}
  PassCommands(PassCommands&& other) noexcept : module_(std::exchange(other.module_, nullptr)) {}
  ~PassCommands() = default;

  auto derived() -> Derived& { return static_cast<Derived&>(*this); }

  auto raw() const -> GirModule* { return module_->raw(); }

  // the module's own module, null once the module submitted or moved
  auto open_module() const -> GirModule* { return module_ == nullptr ? nullptr : module_->raw_; }

  Module* module_ = nullptr;
};

// an open render pass, which ends when the guard does, so a chain ending in ; is one pass
class RenderPass : public PassCommands<RenderPass> {
public:
  RenderPass(RenderPass&& other) noexcept = default;
  ~RenderPass() { end(); }

  // ends the pass before the guard does
  auto end() -> void {
    if (GirModule* module = open_module(); module != nullptr) {
      gir_end_rendering(module);
    }

    module_ = nullptr;
  }

  auto bind_graphics_pipeline(PipelineId pipeline) -> RenderPass& {
    gir_bind_graphics_pipeline(raw(), std::to_underlying(pipeline));

    return *this;
  }

  auto bind_vertex_buffer(u32 binding, ValueId buffer, u64 offset = 0) -> RenderPass& {
    gir_bind_vertex_buffer(raw(), binding, std::to_underlying(buffer), offset);

    return *this;
  }

  // one offset per buffer
  auto bind_vertex_buffers(u32 first_binding, std::span<const ValueId> buffers, std::span<const u64> offsets)
    -> RenderPass& {
    GIR_ASSERT(buffers.size() == offsets.size());
    const detail::SmallArray<GirValueId> ids(buffers);
    gir_bind_vertex_buffers(raw(), first_binding, ids.size(), ids.data(), offsets.data());

    return *this;
  }

  auto bind_index_buffer(ValueId buffer, IndexType index_type, u64 offset = 0) -> RenderPass& {
    gir_bind_index_buffer(raw(), std::to_underlying(buffer), static_cast<GirIndexType>(index_type), offset);

    return *this;
  }

  auto set_primitive_topology(PrimitiveTopology topology) -> RenderPass& {
    gir_set_primitive_topology(raw(), static_cast<GirPrimitiveTopology>(topology));

    return *this;
  }

  auto set_patch_control_points(u32 count) -> RenderPass& {
    gir_set_patch_control_points(raw(), count);

    return *this;
  }

  auto set_depth(const DepthState& depth) -> RenderPass& {
    const auto raw_depth = std::bit_cast<GirDepthState>(depth);
    gir_set_depth(raw(), &raw_depth);

    return *this;
  }

  auto set_stencil(const StencilState& stencil) -> RenderPass& {
    const auto raw_stencil = std::bit_cast<GirStencilState>(stencil);
    gir_set_stencil(raw(), &raw_stencil);

    return *this;
  }

  auto set_rasterization(const RasterizationState& rasterization) -> RenderPass& {
    const auto raw_rasterization = std::bit_cast<GirRasterizationState>(rasterization);
    gir_set_rasterization(raw(), &raw_rasterization);

    return *this;
  }

  auto set_dynamic_state(DynamicState dynamic) -> RenderPass& {
    gir_set_dynamic_state(raw(), static_cast<GirDynamicState>(std::to_underlying(dynamic)));

    return *this;
  }

  auto set_viewport(u32 index, const Viewport& viewport) -> RenderPass& {
    const auto raw_viewport = std::bit_cast<GirViewport>(viewport);
    gir_set_viewport(raw(), index, &raw_viewport);

    return *this;
  }

  // a viewport over rect and depth 0 to 1
  auto set_viewport(u32 index, const Rect2DSpec& rect) -> RenderPass& {
    const auto raw_rect = std::bit_cast<GirRect2DSpec>(rect);
    gir_set_viewport_rect(raw(), index, &raw_rect);

    return *this;
  }

  auto set_scissor(u32 index, const Rect2DSpec& rect) -> RenderPass& {
    const auto raw_rect = std::bit_cast<GirRect2DSpec>(rect);
    gir_set_scissor(raw(), index, &raw_rect);

    return *this;
  }

  auto set_color_blend(u32 index, const ColorBlendState& blend) -> RenderPass& {
    const auto raw_blend = std::bit_cast<GirColorBlendState>(blend);
    gir_set_color_blend(raw(), index, &raw_blend);

    return *this;
  }

  auto set_color_blend(u32 index, BlendPreset preset) -> RenderPass& {
    gir_set_color_blend_preset(raw(), index, static_cast<GirBlendPreset>(preset));

    return *this;
  }

  // the blend of every color attachment
  auto broadcast_color_blend(const ColorBlendState& blend) -> RenderPass& {
    const auto raw_blend = std::bit_cast<GirColorBlendState>(blend);
    gir_broadcast_color_blend(raw(), &raw_blend);

    return *this;
  }

  auto broadcast_color_blend(BlendPreset preset) -> RenderPass& {
    gir_broadcast_color_blend_preset(raw(), static_cast<GirBlendPreset>(preset));

    return *this;
  }

  auto draw(u32 vertex_count, u32 instance_count) -> RenderPass& {
    gir_draw(raw(), vertex_count, instance_count);

    return *this;
  }

  auto draw_range(u32 vertex_count, u32 instance_count, u32 first_vertex, u32 first_instance) -> RenderPass& {
    gir_draw_range(raw(), vertex_count, instance_count, first_vertex, first_instance);

    return *this;
  }

  auto draw_indexed(u32 index_count, u32 instance_count) -> RenderPass& {
    gir_draw_indexed(raw(), index_count, instance_count);

    return *this;
  }

  auto draw_indexed_range(u32 index_count, u32 instance_count, u32 first_index, i32 vertex_offset, u32 first_instance)
    -> RenderPass& {
    gir_draw_indexed_range(raw(), index_count, instance_count, first_index, vertex_offset, first_instance);

    return *this;
  }

  auto draw_indirect(ValueId buffer, u32 draw_count, u64 offset = 0, u32 stride = DRAW_INDIRECT_STRIDE) -> RenderPass& {
    gir_draw_indirect(raw(), std::to_underlying(buffer), draw_count, offset, stride);

    return *this;
  }

  auto draw_indexed_indirect(ValueId buffer, u32 draw_count, u64 offset = 0, u32 stride = DRAW_INDEXED_INDIRECT_STRIDE)
    -> RenderPass& {
    gir_draw_indexed_indirect(raw(), std::to_underlying(buffer), draw_count, offset, stride);

    return *this;
  }

  auto draw_indirect_count(
    ValueId buffer,
    u64 offset,
    ValueId count_buffer,
    u64 count_offset,
    u32 max_draw_count,
    u32 stride = DRAW_INDIRECT_STRIDE
  ) -> RenderPass& {
    gir_draw_indirect_count(
      raw(),
      std::to_underlying(buffer),
      offset,
      std::to_underlying(count_buffer),
      count_offset,
      max_draw_count,
      stride
    );

    return *this;
  }

  auto draw_indexed_indirect_count(
    ValueId buffer,
    u64 offset,
    ValueId count_buffer,
    u64 count_offset,
    u32 max_draw_count,
    u32 stride = DRAW_INDEXED_INDIRECT_STRIDE
  ) -> RenderPass& {
    gir_draw_indexed_indirect_count(
      raw(),
      std::to_underlying(buffer),
      offset,
      std::to_underlying(count_buffer),
      count_offset,
      max_draw_count,
      stride
    );

    return *this;
  }

  auto draw_mesh_tasks(u32 x, u32 y, u32 z) -> RenderPass& {
    gir_draw_mesh_tasks(raw(), x, y, z);

    return *this;
  }

  auto draw_mesh_tasks_indirect(
    ValueId buffer, u32 draw_count, u64 offset = 0, u32 stride = DRAW_MESH_TASKS_INDIRECT_STRIDE
  ) -> RenderPass& {
    gir_draw_mesh_tasks_indirect(raw(), std::to_underlying(buffer), draw_count, offset, stride);

    return *this;
  }

  auto draw_mesh_tasks_indirect_count(
    ValueId buffer,
    u64 offset,
    ValueId count_buffer,
    u64 count_offset,
    u32 max_draw_count,
    u32 stride = DRAW_MESH_TASKS_INDIRECT_STRIDE
  ) -> RenderPass& {
    gir_draw_mesh_tasks_indirect_count(
      raw(),
      std::to_underlying(buffer),
      offset,
      std::to_underlying(count_buffer),
      count_offset,
      max_draw_count,
      stride
    );

    return *this;
  }

private:
  friend class Module;

  explicit RenderPass(Module& module) : PassCommands(module) {}
};

// an open compute pass, which ends when the guard does
class ComputePass : public PassCommands<ComputePass> {
public:
  ComputePass(ComputePass&& other) noexcept = default;
  ~ComputePass() { end(); }

  // ends the pass before the guard does
  auto end() -> void {
    if (GirModule* module = open_module(); module != nullptr) {
      gir_end_compute(module);
    }

    module_ = nullptr;
  }

  auto bind_compute_pipeline(PipelineId pipeline) -> ComputePass& {
    gir_bind_compute_pipeline(raw(), std::to_underlying(pipeline));

    return *this;
  }

  auto bind_ray_tracing_pipeline(PipelineId pipeline) -> ComputePass& {
    gir_bind_ray_tracing_pipeline(raw(), std::to_underlying(pipeline));

    return *this;
  }

  // runs the pass on domain's queue
  auto with_domain(DomainFlag domain) -> ComputePass& {
    gir_with_domain(raw(), detail::domain(domain));

    return *this;
  }

  auto dispatch(u32 groups_x, u32 groups_y = 1, u32 groups_z = 1) -> ComputePass& {
    gir_dispatch(raw(), groups_x, groups_y, groups_z);

    return *this;
  }

  // enough groups of the pipeline's local size to cover the invocations
  auto dispatch_invocations(u32 x, u32 y = 1, u32 z = 1) -> ComputePass& {
    gir_dispatch_invocations(raw(), x, y, z);

    return *this;
  }

  // one invocation per pixel of image, scaled per axis
  auto dispatch_invocations_per_pixel(ValueId image, std::array<f32, 3> scale = {1.0f, 1.0f, 1.0f}) -> ComputePass& {
    gir_dispatch_invocations_per_pixel(raw(), std::to_underlying(image), scale.data());

    return *this;
  }

  // one invocation per element_size bytes of buffer, scaled
  auto dispatch_invocations_per_element(ValueId buffer, u64 element_size, f32 scale = 1.0f) -> ComputePass& {
    gir_dispatch_invocations_per_element(raw(), std::to_underlying(buffer), element_size, scale);

    return *this;
  }

  auto dispatch_indirect(ValueId buffer, u64 offset = 0) -> ComputePass& {
    gir_dispatch_indirect(raw(), std::to_underlying(buffer), offset);

    return *this;
  }

  auto trace_rays(u32 width, u32 height, u32 depth = 1) -> ComputePass& {
    gir_trace_rays(raw(), width, height, depth);

    return *this;
  }

private:
  friend class Module;

  explicit ComputePass(Module& module) : PassCommands(module) {}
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

inline auto Module::begin_rendering(std::span<const ResourceAccess> attachments) -> RenderPass {
  const detail::SmallArray<GirResourceAccess> raw_attachments(attachments);
  gir_begin_rendering(raw(), raw_attachments.data(), raw_attachments.size());

  return RenderPass(*this);
}

inline auto Module::begin_rendering(std::initializer_list<ResourceAccess> attachments) -> RenderPass {
  return begin_rendering(std::span<const ResourceAccess>(attachments.begin(), attachments.size()));
}

inline auto Module::begin_rendering_area(
  std::span<const ResourceAccess> attachments, const Extent2D& render_area, u32 layer_count, u32 view_mask
) -> RenderPass {
  const detail::SmallArray<GirResourceAccess> raw_attachments(attachments);
  const auto raw_area = std::bit_cast<GirExtent2D>(render_area);
  gir_begin_rendering_area(raw(), raw_attachments.data(), raw_attachments.size(), &raw_area, layer_count, view_mask);

  return RenderPass(*this);
}

inline auto Module::begin_rendering_area(
  std::initializer_list<ResourceAccess> attachments, const Extent2D& render_area, u32 layer_count, u32 view_mask
) -> RenderPass {
  return begin_rendering_area(
    std::span<const ResourceAccess>(attachments.begin(), attachments.size()),
    render_area,
    layer_count,
    view_mask
  );
}

inline auto Module::begin_compute(std::span<const ResourceAccess> attachments) -> ComputePass {
  const detail::SmallArray<GirResourceAccess> raw_attachments(attachments);
  gir_begin_compute(raw(), raw_attachments.data(), raw_attachments.size());

  return ComputePass(*this);
}

inline auto Module::begin_compute(std::initializer_list<ResourceAccess> attachments) -> ComputePass {
  return begin_compute(std::span<const ResourceAccess>(attachments.begin(), attachments.size()));
}
} // namespace gir
