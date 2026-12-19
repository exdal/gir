#pragma once

#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <utility>

#include "gir/base.hpp"
#include "gir/generated.hpp"
#include "gir/pipeline.hpp"
#include "gir/types.hpp"

namespace gir {
// a driver a context runs frames through, a view of a GirDriver that must stay at its address
// gir is not thread-safe per driver
class Driver {
public:
  Driver() = default;
  explicit Driver(const GirDriver* raw) : raw_(raw) {}

  auto raw() const -> const GirDriver* { return raw_; }

  explicit operator bool() const { return raw_ != nullptr; }

  // how passes render and pipelines read descriptors
  auto execution_model() const -> ExecutionModel { return static_cast<ExecutionModel>(raw_->execution_model); }

  auto create_pipeline(const PipelineInfo& info) const -> Result<PipelineId> {
    detail::expect_idle(raw_);
    if (raw_->create_pipeline == nullptr) {
      return std::unexpected(Error::Unsupported);
    }

    const detail::PipelineInfoC raw_info(info);
    GirPipelineId pipeline = GIR_INVALID_PIPELINE;
    const GirResult result = raw_->create_pipeline(raw_->user, raw_info.raw(), &pipeline);
    if (const Result<void> checked = detail::check(result); !checked) {
      return std::unexpected(checked.error());
    }

    return static_cast<PipelineId>(pipeline);
  }

  // no frame in flight may still use the pipeline, and no module recorded after may bind it
  auto destroy_pipeline(PipelineId pipeline) const -> void {
    detail::expect_idle(raw_);
    if (raw_->destroy_pipeline != nullptr) {
      raw_->destroy_pipeline(raw_->user, std::to_underlying(pipeline));
    }
  }

  // fails with Error::Timeout unless the point is reached within timeout_ns, 0 only polls
  auto wait(SyncPoint sync_point, u64 timeout_ns = WAIT_FOREVER) const -> Result<void> {
    detail::expect_idle(raw_);

    return detail::check(gir_wait(raw_, std::bit_cast<GirSyncPoint>(sync_point), timeout_ns));
  }

  // the last point submitted on the queue that runs domain
  auto last_sync_point(DomainFlag domain) const -> SyncPoint {
    detail::expect_idle(raw_);
    const GirSyncPoint point = gir_last_sync_point(raw_, static_cast<GirDomainFlag>(std::to_underlying(domain)));

    return std::bit_cast<SyncPoint>(point);
  }

  auto operator==(const Driver&) const -> bool = default;

private:
  const GirDriver* raw_ = nullptr;
};

// records commands directly while gir records a frame, once a call fails the rest do nothing
// it lives for one callback, and a callback reaches gir only through it
class Recorder {
public:
  explicit Recorder(GirRecorder* raw) : raw_(raw) {}

  Recorder(const Recorder&) = delete;
  auto operator=(const Recorder&) -> Recorder& = delete;

  auto raw() const -> GirRecorder* { return raw_; }

  // the driver's frame, for driver-specific code
  auto frame() const -> GirDriverFrame* { return gir_recorder_frame(raw_); }

  // the driver's command list, for driver-specific code
  auto command_list() const -> GirCommandList { return gir_recorder_command_list(raw_); }

  // the pass's render area, empty outside rendering
  auto render_area() const -> Rect2D { return std::bit_cast<Rect2D>(gir_recorder_render_area(raw_)); }

  // the buffer a handle of the module resolved to, if it names one
  auto buffer(ValueId id) const -> std::optional<Buffer> {
    GirBuffer buffer = {};
    if (!gir_recorder_buffer(raw_, std::to_underlying(id), &buffer)) {
      return std::nullopt;
    }

    return std::bit_cast<Buffer>(buffer);
  }

  // the image view a handle of the module resolved to, and the access the pass holds it with
  auto image(ValueId id) const -> std::optional<std::pair<ImageView, Access>> {
    GirImageView image = {};
    GirAccess access = 0;
    if (!gir_recorder_image(raw_, std::to_underlying(id), &image, &access)) {
      return std::nullopt;
    }

    return std::pair{std::bit_cast<ImageView>(image), static_cast<Access>(access)};
  }

  auto set_viewport(u32 index, const Viewport& viewport) -> Recorder& {
    const auto raw = std::bit_cast<GirViewport>(viewport);
    gir_recorder_set_viewport(raw_, index, &raw);

    return *this;
  }

  auto set_scissor(u32 index, const Rect2DSpec& rect) -> Recorder& {
    const auto raw = std::bit_cast<GirRect2DSpec>(rect);
    gir_recorder_set_scissor(raw_, index, &raw);

    return *this;
  }

  auto push_constant_bytes(u32 offset, std::span<const u8> data) -> Recorder& {
    gir_recorder_push_constant_bytes(raw_, offset, data.data(), static_cast<u32>(data.size()));

    return *this;
  }

  // the bytes of value, padding included, at offset 0
  template <typename T>
    requires std::is_trivially_copyable_v<T>
  auto push_constants(const T& value) -> Recorder& {
    return push_constant_bytes(0, bytes_of(value));
  }

  template <typename T>
    requires std::is_trivially_copyable_v<T>
  auto push_constants_at(u32 offset, const T& value) -> Recorder& {
    return push_constant_bytes(offset, bytes_of(value));
  }

  auto bind_image(u32 set, u32 binding, const ImageView& image) -> Recorder& {
    const auto raw = std::bit_cast<GirImageView>(image);
    gir_recorder_bind_image(raw_, set, binding, &raw);

    return *this;
  }

  auto bind_texture(u32 set, u32 binding, const ImageView& image, Sampler sampler) -> Recorder& {
    const auto raw = std::bit_cast<GirImageView>(image);
    const auto raw_sampler = std::bit_cast<GirExternalSampler>(sampler);
    gir_recorder_bind_texture(raw_, set, binding, &raw, &raw_sampler);

    return *this;
  }

  auto bind_sampler(u32 set, u32 binding, Sampler sampler) -> Recorder& {
    const auto raw = std::bit_cast<GirExternalSampler>(sampler);
    gir_recorder_bind_sampler(raw_, set, binding, &raw);

    return *this;
  }

  auto bind_buffer(u32 set, u32 binding, const Buffer& buffer, u64 offset = 0, u64 range = WHOLE_SIZE) -> Recorder& {
    const auto raw = std::bit_cast<GirBuffer>(buffer);
    gir_recorder_bind_buffer(raw_, set, binding, &raw, offset, range);

    return *this;
  }

  auto bind_vertex_buffer(u32 binding, const Buffer& buffer, u64 offset = 0) -> Recorder& {
    const auto raw = std::bit_cast<GirBuffer>(buffer);
    gir_recorder_bind_vertex_buffer(raw_, binding, &raw, offset);

    return *this;
  }

  auto bind_index_buffer(const Buffer& buffer, IndexType index_type, u64 offset = 0) -> Recorder& {
    const auto raw = std::bit_cast<GirBuffer>(buffer);
    gir_recorder_bind_index_buffer(raw_, &raw, static_cast<GirIndexType>(index_type), offset);

    return *this;
  }

  // transfers run only outside rendering
  auto copy_buffer(const Buffer& src, const Buffer& dst, const BufferCopy& region = {}) -> Recorder& {
    const auto raw_src = std::bit_cast<GirBuffer>(src);
    const auto raw_dst = std::bit_cast<GirBuffer>(dst);
    const auto raw_region = std::bit_cast<GirBufferCopy>(region);
    gir_recorder_copy_buffer(raw_, &raw_src, &raw_dst, &raw_region);

    return *this;
  }

  auto fill_buffer(const Buffer& buffer, u32 data, u64 offset = 0, u64 size = WHOLE_SIZE) -> Recorder& {
    const auto raw = std::bit_cast<GirBuffer>(buffer);
    gir_recorder_fill_buffer(raw_, &raw, data, offset, size);

    return *this;
  }

  auto update_buffer(const Buffer& buffer, std::span<const u8> data, u64 offset = 0) -> Recorder& {
    const auto raw = std::bit_cast<GirBuffer>(buffer);
    gir_recorder_update_buffer(raw_, &raw, offset, data.data(), static_cast<u32>(data.size()));

    return *this;
  }

  auto copy_image(const ImageView& src, const ImageView& dst, const ImageCopy& region = {}) -> Recorder& {
    const auto raw_src = std::bit_cast<GirImageView>(src);
    const auto raw_dst = std::bit_cast<GirImageView>(dst);
    const auto raw_region = std::bit_cast<GirImageCopy>(region);
    gir_recorder_copy_image(raw_, &raw_src, &raw_dst, &raw_region);

    return *this;
  }

  auto resolve_image(const ImageView& src, const ImageView& dst, const ImageCopy& region = {}) -> Recorder& {
    const auto raw_src = std::bit_cast<GirImageView>(src);
    const auto raw_dst = std::bit_cast<GirImageView>(dst);
    const auto raw_region = std::bit_cast<GirImageCopy>(region);
    gir_recorder_resolve_image(raw_, &raw_src, &raw_dst, &raw_region);

    return *this;
  }

  auto copy_buffer_to_image(const Buffer& buffer, const ImageView& image, const BufferImageCopy& region = {})
    -> Recorder& {
    const auto raw_buffer = std::bit_cast<GirBuffer>(buffer);
    const auto raw_image = std::bit_cast<GirImageView>(image);
    const auto raw_region = std::bit_cast<GirBufferImageCopy>(region);
    gir_recorder_copy_buffer_to_image(raw_, &raw_buffer, &raw_image, &raw_region);

    return *this;
  }

  auto copy_image_to_buffer(const ImageView& image, const Buffer& buffer, const BufferImageCopy& region = {})
    -> Recorder& {
    const auto raw_image = std::bit_cast<GirImageView>(image);
    const auto raw_buffer = std::bit_cast<GirBuffer>(buffer);
    const auto raw_region = std::bit_cast<GirBufferImageCopy>(region);
    gir_recorder_copy_image_to_buffer(raw_, &raw_image, &raw_buffer, &raw_region);

    return *this;
  }

  auto draw(u32 vertex_count, u32 instance_count, u32 first_vertex = 0, u32 first_instance = 0) -> Recorder& {
    gir_recorder_draw(raw_, vertex_count, instance_count, first_vertex, first_instance);

    return *this;
  }

  auto draw_indexed(
    u32 index_count, u32 instance_count, u32 first_index = 0, i32 vertex_offset = 0, u32 first_instance = 0
  ) -> Recorder& {
    gir_recorder_draw_indexed(raw_, index_count, instance_count, first_index, vertex_offset, first_instance);

    return *this;
  }

  auto draw_indirect(bool is_indexed, const Buffer& buffer, u64 offset, u32 draw_count, u32 stride) -> Recorder& {
    const auto raw = std::bit_cast<GirBuffer>(buffer);
    gir_recorder_draw_indirect(raw_, is_indexed, &raw, offset, draw_count, stride);

    return *this;
  }

  auto dispatch(u32 groups_x, u32 groups_y = 1, u32 groups_z = 1) -> Recorder& {
    gir_recorder_dispatch(raw_, groups_x, groups_y, groups_z);

    return *this;
  }

private:
  GirRecorder* raw_ = nullptr;
};

namespace detail {
struct FrameState;

// a record callable at a stable address, which gir holds as user until the frame runs
struct Callback {
  FrameState* frame = nullptr;

  explicit Callback(FrameState* owner) : frame(owner) {}
  Callback(const Callback&) = delete;
  auto operator=(const Callback&) -> Callback& = delete;
  virtual ~Callback() = default;

  virtual auto call(Recorder& recorder) -> void = 0;

  auto operator()(Recorder& recorder) -> void { call(recorder); }
};

template <typename F>
struct CallbackOf final : Callback {
  F function;

  template <typename G>
  CallbackOf(FrameState* owner, G&& given) : Callback(owner),
                                             function(std::forward<G>(given)) {}

  auto call(Recorder& recorder) -> void override { std::invoke(function, recorder); }
};

// a trivially copyable callable gir copies into the module with its frame
template <typename F>
struct InlineCallback {
  FrameState* frame;
  F function;
};

// what a module keeps for a frame: its callbacks, data it must outlive, and the first exception
struct FrameState {
  std::vector<std::unique_ptr<Callback>> callbacks = {};
  std::vector<std::shared_ptr<const void>> retained = {};
  std::exception_ptr error = nullptr;
  // gir is running the frame, so its module may not be recorded into
  bool is_running = false;

  auto clear() -> void {
    callbacks.clear();
    retained.clear();
    error = nullptr;
  }

  // rethrows the frame's first callback exception, once
  auto rethrow() -> void {
    if (error) {
      std::rethrow_exception(std::exchange(error, nullptr));
    }
  }
};

// runs a callable, and catches its exception so it never unwinds into C
template <typename F>
auto run_callback(FrameState* frame, GirRecorder* raw, F& function) noexcept -> void {
  // the frame is lost after an exception, so later callbacks do not run
  if (frame->error) {
    return;
  }

  try {
    Recorder recorder(raw);
    std::invoke(function, recorder);
  } catch (...) {
    frame->error = std::current_exception();
  }
}

inline auto trampoline(void* user, GirRecorder* raw) noexcept -> void {
  auto* callback = static_cast<Callback*>(user);
  run_callback(callback->frame, raw, *callback);
}

template <typename F>
auto inline_trampoline(void* user, GirRecorder* raw) noexcept -> void {
  auto* callback = static_cast<InlineCallback<F>*>(user);
  run_callback(callback->frame, raw, callback->function);
}

inline auto submitted(GirResult result, const GirSyncPoint& sync_point) -> Result<Submitted> {
  if (const Result<void> checked = check(result); !checked) {
    return std::unexpected(checked.error());
  }

  return Submitted{
    .sync_point = std::bit_cast<SyncPoint>(sync_point),
    .suboptimal = result == GIR_SUBOPTIMAL,
  };
}
} // namespace detail
} // namespace gir
