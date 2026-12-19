#pragma once

#include <cstdio>
#include <memory>
#include <optional>

#include "gir/allocator.hpp"
#include "gir/base.hpp"
#include "gir/driver.hpp"
#include "gir/module.hpp"
#include "gir/types.hpp"

namespace gir {
// records frames into its module and keeps a plan per frame shape, compiled on first sight
// the driver must outlive it
class Context {
public:
  static auto create(const Driver& driver) -> Result<Context> {
    if (!driver) {
      return std::unexpected(Error::Driver);
    }

    detail::expect_idle(driver.raw());
    auto state = std::make_unique<detail::ContextState>();
    state->driver = driver;
    state->raw = gir_context_new(driver.raw());
    if (state->raw == nullptr) {
      return std::unexpected(Error::OutOfMemory);
    }

    return Context(std::move(state));
  }

  Context(Context&&) noexcept = default;

  auto operator=(Context&& other) noexcept -> Context& {
    if (this != &other) {
      release();
      state_ = std::move(other.state_);
    }

    return *this;
  }

  Context(const Context&) = delete;
  auto operator=(const Context&) -> Context& = delete;

  // no module of the context may outlive it
  ~Context() { release(); }

  auto raw() const -> GirContext* { return state_->raw; }

  auto driver() const -> Driver { return state_->driver; }

  // starts a frame, whose module records it, ids of earlier frames are void
  // it waits for the frame's ring slot, which frame_allocator allocations come from
  // only one module of a context records at a time, it is done once submitted or dropped, and
  // one dropped unsubmitted is aborted by the next begin, running nothing
  auto begin() -> Result<Module> {
    detail::expect_idle(state_->driver.raw());
    if (state_->is_recording) {
      throw std::logic_error("gir: the context's last module was neither submitted nor dropped");
    }

    state_->frame.clear();
    GirModule* module = nullptr;
    if (const Result<void> checked = detail::check(gir_begin(state_->raw, &module)); !checked) {
      return std::unexpected(checked.error());
    }

    state_->is_recording = true;

    return Module(module, state_.get());
  }

  // allocations from the frame begin started, valid until its submit, they live until the frame's
  // slot comes round again and need no free
  auto frame_allocator() const -> Allocator { return Allocator(gir_frame_allocator(state_->raw)); }

  // the point of the last frame whose work went out, kept when its submit failed after, such as
  // with Error::OutOfDate from a present
  auto last_sync_point() const -> std::optional<SyncPoint> { return state_->last_sync_point; }

  auto stats() const -> ContextStats { return std::bit_cast<ContextStats>(gir_context_stats(state_->raw)); }

  // drops every cached plan, pipelines destroyed since need it
  auto flush() -> void {
    detail::expect_idle(state_->driver.raw());
    gir_context_flush(state_->raw);
  }

private:
  explicit Context(std::unique_ptr<detail::ContextState> state) : state_(std::move(state)) {}

  auto release() -> void {
    if (state_ == nullptr) {
      return;
    }

    GIR_ASSERT(!state_->is_recording);
    // freeing it under its own running frame would pull the frame out from under gir
    if (detail::is_running(state_->driver.raw())) {
      std::fputs("gir: a context was destroyed while its driver runs a frame, leaking it\n", stderr);
      (void)state_.release();

      return;
    }

    gir_context_free(state_->raw);
    state_.reset();
  }

  std::unique_ptr<detail::ContextState> state_ = nullptr;
};
} // namespace gir
