#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstring>
#include <expected>
#include <ranges>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "gir/gir.h"

// bit operations for flag enums, which keep their type when combined, as vir's VIR_FLAGS
#define GIR_CPP_FLAGS(T)                                                                                               \
  constexpr auto operator|(T lhs, T rhs)->T {                                                                          \
    return static_cast<T>(std::to_underlying(lhs) | std::to_underlying(rhs));                                          \
  }                                                                                                                    \
  constexpr auto operator&(T lhs, T rhs)->T {                                                                          \
    return static_cast<T>(std::to_underlying(lhs) & std::to_underlying(rhs));                                          \
  }                                                                                                                    \
  constexpr auto operator^(T lhs, T rhs)->T {                                                                          \
    return static_cast<T>(std::to_underlying(lhs) ^ std::to_underlying(rhs));                                          \
  }                                                                                                                    \
  constexpr auto operator~(T value)->T { return static_cast<T>(~std::to_underlying(value)); }                          \
  constexpr auto operator|=(T& lhs, T rhs)->T& { return lhs = lhs | rhs; }                                             \
  constexpr auto operator&=(T& lhs, T rhs)->T& { return lhs = lhs & rhs; }                                             \
  constexpr auto operator^=(T& lhs, T rhs)->T& { return lhs = lhs ^ rhs; }                                             \
  constexpr auto contains(T value, T flags) -> bool { return (value & flags) == flags; }                               \
  constexpr auto intersects(T value, T flags) -> bool { return std::to_underlying(value & flags) != 0; }               \
  constexpr auto is_empty(T value) -> bool { return std::to_underlying(value) == 0; }                                  \
  constexpr auto difference(T value, T flags) -> T { return value & ~flags; }

// a C++ type that mirrors a C type byte for byte, so std::bit_cast converts between them
#define GIR_CPP_SAME_LAYOUT(T, C)                                                                                      \
  static_assert(sizeof(T) == sizeof(C), #T " has the size of " #C);                                                    \
  static_assert(alignof(T) == alignof(C), #T " has the alignment of " #C);                                             \
  static_assert(std::is_trivially_copyable_v<T> && std::is_standard_layout_v<T>)

#define GIR_CPP_SAME_OFFSET(T, field, C, c_field)                                                                      \
  static_assert(offsetof(T, field) == offsetof(C, c_field), #T "::" #field " sits at " #c_field)

namespace gir {
// gir's C headers alias the fixed width types globally, these name the same types
using ::f32;
using ::f64;
using ::i16;
using ::i32;
using ::i64;
using ::i8;
using ::u16;
using ::u32;
using ::u64;
using ::u8;
using ::usize;

// a resource handle a module returned, a stale or foreign one is a recording error, not UB
enum class ValueId : u32 { Invalid = GIR_INVALID_VALUE };
// a pipeline a driver made
enum class PipelineId : u32 { Invalid = GIR_INVALID_PIPELINE };

constexpr auto is_valid(ValueId id) -> bool { return id != ValueId::Invalid; }
constexpr auto is_valid(PipelineId id) -> bool { return id != PipelineId::Invalid; }

// a size that runs to the end of the buffer
inline constexpr u64 WHOLE_SIZE = GIR_WHOLE_SIZE;
// a level or layer count that runs to the end of the image
inline constexpr u32 REMAINING = GIR_REMAINING;
// a timeout that never expires
inline constexpr u64 WAIT_FOREVER = GIR_WAIT_FOREVER;
// a shader group slot with no shader
inline constexpr u32 SHADER_UNUSED = GIR_SHADER_UNUSED;
inline constexpr u32 DRAW_INDIRECT_STRIDE = GIR_DRAW_INDIRECT_STRIDE;
inline constexpr u32 DRAW_INDEXED_INDIRECT_STRIDE = GIR_DRAW_INDEXED_INDIRECT_STRIDE;
inline constexpr u32 DRAW_MESH_TASKS_INDIRECT_STRIDE = GIR_DRAW_MESH_TASKS_INDIRECT_STRIDE;

// GirResult's errors, plus the binding's own host access checks
enum class Error : i32 {
  OutOfMemory = GIR_ERROR_OUT_OF_MEMORY,
  DeviceLost = GIR_ERROR_DEVICE_LOST,
  // a frame failed to compile, or a module was run where it cannot be
  InvalidProgram = GIR_ERROR_INVALID_PROGRAM,
  Unsupported = GIR_ERROR_UNSUPPORTED,
  // the driver failed, or was handed a sync point it never gave
  Driver = GIR_ERROR_DRIVER,
  InvalidPipeline = GIR_ERROR_INVALID_PIPELINE,
  // the swapchain no longer matches its surface
  OutOfDate = GIR_ERROR_OUT_OF_DATE,
  // a sync point was not reached within the timeout
  Timeout = GIR_TIMEOUT,
  // a host access past the end of a buffer
  OutOfBounds = 0x10000,
  // a host access to a buffer that has no host mapping
  NotMapped,
};

constexpr auto to_string(Error error) -> std::string_view {
  switch (error) {
    case Error::OutOfMemory    : return "out of memory";
    case Error::DeviceLost     : return "device lost";
    case Error::InvalidProgram : return "invalid program";
    case Error::Unsupported    : return "unsupported";
    case Error::Driver         : return "driver error";
    case Error::InvalidPipeline: return "invalid pipeline";
    case Error::OutOfDate      : return "swapchain out of date";
    case Error::Timeout        : return "timed out";
    case Error::OutOfBounds    : return "host access out of bounds";
    case Error::NotMapped      : return "buffer is not host mapped";
  }

  return "unknown gir result";
}

template <typename T>
using Result = std::expected<T, Error>;

// the bytes of a plain value, for push constants and buffer writes
template <typename T>
  requires(std::is_trivially_copyable_v<T> && !std::ranges::contiguous_range<T>)
auto bytes_of(const T& value) -> std::span<const u8> {
  return {reinterpret_cast<const u8*>(&value), sizeof(value)};
}

// the bytes of a contiguous range of plain values
template <std::ranges::contiguous_range R>
  requires std::is_trivially_copyable_v<std::ranges::range_value_t<R>>
auto bytes_of(const R& range) -> std::span<const u8> {
  return {
    reinterpret_cast<const u8*>(std::ranges::data(range)),
    std::ranges::size(range) * sizeof(std::ranges::range_value_t<R>)
  };
}

// the bytes of a contiguous range of plain values, to read into
template <std::ranges::contiguous_range R>
  requires std::is_trivially_copyable_v<std::ranges::range_value_t<R>>
auto writable_bytes_of(R& range) -> std::span<u8> {
  return {
    reinterpret_cast<u8*>(std::ranges::data(range)),
    std::ranges::size(range) * sizeof(std::ranges::range_value_t<R>)
  };
}

namespace detail {
static_assert(sizeof(GIR_BOOL) == sizeof(bool));

constexpr auto check(GirResult result) -> Result<void> {
  if (result == GIR_SUCCESS || result == GIR_SUBOPTIMAL) {
    return {};
  }

  return std::unexpected(static_cast<Error>(result));
}

// a NUL-terminated copy of a view, on the stack when it is short
class CString {
public:
  explicit CString(std::string_view text) {
    if (text.size() < sizeof(inline_)) {
      if (!text.empty()) {
        std::memcpy(inline_, text.data(), text.size());
      }

      inline_[text.size()] = '\0';

      return;
    }

    heap_.assign(text);
    pointer_ = heap_.c_str();
  }

  CString(const CString&) = delete;
  auto operator=(const CString&) -> CString& = delete;

  auto c_str() const -> const char* { return pointer_; }

  // null for an empty view, which the C API reads as no name
  auto c_str_or_null() const -> const char* { return pointer_[0] == '\0' ? nullptr : pointer_; }

private:
  char inline_[128] = {};
  std::string heap_ = {};
  const char* pointer_ = inline_;
};

// a span of C++ mirrors as their C types, on the stack when there are few
template <typename T, usize N = 16>
class SmallArray {
public:
  template <typename U>
  explicit SmallArray(std::span<const U> values) : size_(values.size()) {
    static_assert(sizeof(T) == sizeof(U));
    if (size_ > N) {
      heap_.resize(size_);
      data_ = heap_.data();
    }

    for (usize i = 0; i < size_; i++) {
      data_[i] = std::bit_cast<T>(values[i]);
    }
  }

  SmallArray(const SmallArray&) = delete;
  auto operator=(const SmallArray&) -> SmallArray& = delete;

  auto data() const -> const T* { return size_ == 0 ? nullptr : data_; }

  auto size() const -> u32 { return static_cast<u32>(size_); }

private:
  std::array<T, N> inline_ = {};
  std::vector<T> heap_ = {};
  usize size_ = 0;
  T* data_ = inline_.data();
};

// every element of a span as its C mirror, for calls that are not per frame
template <typename T, typename U>
auto to_c_vector(std::span<const U> values) -> std::vector<T> {
  static_assert(sizeof(T) == sizeof(U));
  std::vector<T> result;
  result.reserve(values.size());
  for (const U& value : values) {
    result.push_back(std::bit_cast<T>(value));
  }

  return result;
}

// the drivers this thread runs a frame on, innermost first
struct Running {
  const GirDriver* driver = nullptr;
  const Running* outer = nullptr;
};

inline thread_local const Running* running = nullptr;

inline auto is_running(const GirDriver* driver) -> bool {
  for (const Running* entry = running; entry != nullptr; entry = entry->outer) {
    if (entry->driver == driver) {
      return true;
    }
  }

  return false;
}

// a record callback may reach gir only through its Recorder while its driver runs the frame
inline auto expect_idle(const GirDriver* driver) -> void {
  if (running != nullptr && is_running(driver)) {
    throw std::logic_error(
      "gir: the driver is running a frame, a record callback may only call into gir "
      "through its Recorder"
    );
  }
}

// marks the driver as running a frame until the scope ends
class RunningScope {
public:
  explicit RunningScope(const GirDriver* driver) : entry_{driver, running} { running = &entry_; }
  ~RunningScope() { running = entry_.outer; }

  RunningScope(const RunningScope&) = delete;
  auto operator=(const RunningScope&) -> RunningScope& = delete;

private:
  Running entry_;
};
} // namespace detail
} // namespace gir
