#pragma once

#include <concepts>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "gir/base.hpp"
#include "gir/generated.hpp"
#include "gir/types.hpp"

namespace gir {
// one descriptor binding of a shader
struct DescriptorBinding {
  u32 set = 0;
  u32 binding = 0;
  DescriptorType descriptor_type = DescriptorType::Sampler;
  u32 count = 1;
  bool is_variable_count = false;
  // ignored in a shader's reflection, where the shader's own stage is used
  ShaderStage stages = ShaderStage::None;
  DescriptorUsage usage = DescriptorUsage::None;
  // derived from usage and stages when the pipeline is declared
  Access access = Access::Empty;

  auto operator==(const DescriptorBinding&) const -> bool = default;
};

// one input of a vertex shader
struct VertexInput {
  u32 location = 0;
  Format format = Format::Undefined;

  auto operator==(const VertexInput&) const -> bool = default;
};

struct VertexBinding {
  u32 binding = 0;
  u32 stride = 0;
  bool is_per_instance = false;

  auto operator==(const VertexBinding&) const -> bool = default;
};

struct VertexAttribute {
  u32 location = 0;
  u32 binding = 0;
  Format format = Format::Undefined;
  u32 offset = 0;

  auto operator==(const VertexAttribute&) const -> bool = default;
};

// a ray tracing shader group, whose shader fields index PipelineInfo::shaders
struct ShaderGroup {
  ShaderGroupType type = ShaderGroupType::General;
  u32 general = SHADER_UNUSED;
  u32 closest_hit = SHADER_UNUSED;
  u32 any_hit = SHADER_UNUSED;
  u32 intersection = SHADER_UNUSED;

  auto operator==(const ShaderGroup&) const -> bool = default;
};

// a descriptor set the application creates and fills, the driver only binds it
struct BindlessSet {
  u32 set = 0;
  // a VkDescriptorSetLayout under Vulkan
  u64 layout = 0;
  // a VkDescriptorSet under Vulkan
  u64 handle = 0;

  auto operator==(const BindlessSet&) const -> bool = default;
};

// what one shader stage declares, as its compiler's reflection reports it, gir merges the stages
struct ShaderReflection {
  // a binding's stages are ignored, the shader's own stage is used
  // stages sharing one must agree on all but usage, where Read and ReadWrite make ReadWrite
  std::span<const DescriptorBinding> bindings = {};
  // the push constant block's byte range in this stage, size 0 without one
  u32 push_constant_offset = 0;
  u32 push_constant_size = 0;
  // vertex shaders only
  std::span<const VertexInput> vertex_inputs = {};
  // compute, task and mesh shaders only
  std::array<u32, 3> local_size = {};
  // a component with an id takes the specialization constant of that id instead
  std::array<std::optional<u32>, 3> local_size_spec_ids = {};
};

// a shader's code as its driver takes it, a view that must live until the pipeline is made
class ShaderCode {
public:
  constexpr ShaderCode() = default;

  // SPIR-V words, for the Vulkan driver
  template <typename Words>
    requires std::convertible_to<const Words&, std::span<const u32>>
  constexpr ShaderCode(const Words& words) {
    const std::span<const u32> code = words;
    data_ = code.data();
    size_ = code.size_bytes();
  }

  // WGSL text, for the WebGPU driver
  template <typename Text>
    requires std::convertible_to<const Text&, std::string_view>
  constexpr ShaderCode(const Text& text) {
    const std::string_view code = text;
    data_ = code.data();
    size_ = code.size();
  }

  constexpr auto data() const -> const void* { return data_; }

  constexpr auto size_bytes() const -> usize { return size_; }

private:
  const void* data_ = nullptr;
  usize size_ = 0;
};

// one stage of a pipeline, the driver copies the code
struct ShaderInfo {
  ShaderStage stage = ShaderStage::None;
  // SPIR-V words under Vulkan, WGSL text under WebGPU
  ShaderCode code = {};
  // empty is "main"
  std::string_view entry_point = {};
  // the stage's interface, gir never takes it from the code
  ShaderReflection reflection = {};
};

// what to make a pipeline from, the stages decide its kind and graphics state comes from the pass
// the shaders' reflections are merged, and outside bindless each binding holds one descriptor
struct PipelineInfo {
  std::string_view name = {};
  std::span<const ShaderInfo> shaders = {};
  // empty takes the vertex shader's inputs, packed in location order into per-vertex binding 0
  std::span<const VertexBinding> vertex_bindings = {};
  std::span<const VertexAttribute> vertex_attributes = {};
  // needs ExecutionModel::Bindless, a module may not write its bindings
  // the shaders' reflected bindings in its set are dropped
  std::optional<BindlessSet> bindless = std::nullopt;
  // ray tracing only, each kind of group is indexed in its own order
  std::span<const ShaderGroup> groups = {};
  // how deeply traces may nest, 0 means 1
  u32 max_recursion_depth = 0;
};

// a viewport in Vulkan's orientation, y down
struct Viewport {
  Rect2DSpec rect = {};
  f32 min_depth = 0.0f;
  f32 max_depth = 1.0f;

  // the whole framebuffer over depth 0 to 1
  static constexpr auto framebuffer() -> Viewport { return {}; }

  auto operator==(const Viewport&) const -> bool = default;
};

struct DepthState {
  bool is_test_enabled = false;
  bool is_write_enabled = false;
  CompareOp compare_op = CompareOp::Always;

  static constexpr auto testing(CompareOp op) -> DepthState {
    return {.is_test_enabled = true, .is_write_enabled = true, .compare_op = op};
  }

  static constexpr auto read_only(CompareOp op) -> DepthState {
    return {.is_test_enabled = true, .is_write_enabled = false, .compare_op = op};
  }

  auto operator==(const DepthState&) const -> bool = default;
};

struct StencilFaceState {
  StencilOp fail_op = StencilOp::Keep;
  StencilOp pass_op = StencilOp::Keep;
  StencilOp depth_fail_op = StencilOp::Keep;
  CompareOp compare_op = CompareOp::Always;
  u32 compare_mask = 0;
  u32 write_mask = 0;
  u32 reference = 0;

  auto operator==(const StencilFaceState&) const -> bool = default;
};

struct StencilState {
  bool is_test_enabled = false;
  StencilFaceState front = {};
  StencilFaceState back = {};

  auto operator==(const StencilState&) const -> bool = default;
};

struct RasterizationState {
  PolygonMode polygon_mode = PolygonMode::Fill;
  CullMode cull_mode = CullMode::None;
  FrontFace front_face = FrontFace::CounterClockwise;
  // zero means 1
  f32 line_width = 1.0f;
  bool is_depth_clamp_enabled = false;
  bool is_rasterizer_discard_enabled = false;
  bool is_depth_bias_enabled = false;
  f32 depth_bias_constant = 0.0f;
  f32 depth_bias_clamp = 0.0f;
  f32 depth_bias_slope = 0.0f;
  bool is_conservative = false;

  auto operator==(const RasterizationState&) const -> bool = default;
};

// the default is blending off with every component written
struct ColorBlendState {
  bool is_blend_enabled = false;
  BlendFactor src_color_factor = BlendFactor::One;
  BlendFactor dst_color_factor = BlendFactor::Zero;
  BlendOp color_op = BlendOp::Add;
  BlendFactor src_alpha_factor = BlendFactor::One;
  BlendFactor dst_alpha_factor = BlendFactor::Zero;
  BlendOp alpha_op = BlendOp::Add;
  ColorComponent write_mask = ColorComponent::All;

  static constexpr auto off() -> ColorBlendState { return {}; }

  auto operator==(const ColorBlendState&) const -> bool = default;
};

// a specialization constant value, each factory zeroes the bytes it does not set
struct SpecValue {
  SpecValueKind kind = SpecValueKind::Bool;
  // C's padding before the 8-aligned union, kept zeroed
  u32 padding = 0;
  // C's union of bool, u32, i32, f32 and f64, each in the low bytes of this word
  u64 bits = 0;

  static constexpr auto from(bool value) -> SpecValue { return {.kind = SpecValueKind::Bool, .bits = value ? 1u : 0u}; }

  static constexpr auto from(u32 value) -> SpecValue { return {.kind = SpecValueKind::U32, .bits = value}; }

  static constexpr auto from(i32 value) -> SpecValue {
    return {.kind = SpecValueKind::I32, .bits = std::bit_cast<u32>(value)};
  }

  static constexpr auto from(f32 value) -> SpecValue {
    return {.kind = SpecValueKind::F32, .bits = std::bit_cast<u32>(value)};
  }

  static constexpr auto from(f64 value) -> SpecValue {
    return {.kind = SpecValueKind::F64, .bits = std::bit_cast<u64>(value)};
  }

  auto operator==(const SpecValue&) const -> bool = default;
};

// the union's members sit at its start, as on every little-endian target gir builds for
static_assert(std::endian::native == std::endian::little);

GIR_CPP_SAME_LAYOUT(DescriptorBinding, GirDescriptorBinding);
GIR_CPP_SAME_OFFSET(DescriptorBinding, set, GirDescriptorBinding, set);
GIR_CPP_SAME_OFFSET(DescriptorBinding, binding, GirDescriptorBinding, binding);
GIR_CPP_SAME_OFFSET(DescriptorBinding, descriptor_type, GirDescriptorBinding, type);
GIR_CPP_SAME_OFFSET(DescriptorBinding, count, GirDescriptorBinding, count);
GIR_CPP_SAME_OFFSET(DescriptorBinding, is_variable_count, GirDescriptorBinding, is_variable_count);
GIR_CPP_SAME_OFFSET(DescriptorBinding, stages, GirDescriptorBinding, stages);
GIR_CPP_SAME_OFFSET(DescriptorBinding, usage, GirDescriptorBinding, usage);
GIR_CPP_SAME_OFFSET(DescriptorBinding, access, GirDescriptorBinding, access);

GIR_CPP_SAME_LAYOUT(VertexInput, GirVertexInput);
GIR_CPP_SAME_OFFSET(VertexInput, location, GirVertexInput, location);
GIR_CPP_SAME_OFFSET(VertexInput, format, GirVertexInput, format);

GIR_CPP_SAME_LAYOUT(VertexBinding, GirVertexBinding);
GIR_CPP_SAME_OFFSET(VertexBinding, binding, GirVertexBinding, binding);
GIR_CPP_SAME_OFFSET(VertexBinding, stride, GirVertexBinding, stride);
GIR_CPP_SAME_OFFSET(VertexBinding, is_per_instance, GirVertexBinding, is_per_instance);

GIR_CPP_SAME_LAYOUT(VertexAttribute, GirVertexAttribute);
GIR_CPP_SAME_OFFSET(VertexAttribute, location, GirVertexAttribute, location);
GIR_CPP_SAME_OFFSET(VertexAttribute, binding, GirVertexAttribute, binding);
GIR_CPP_SAME_OFFSET(VertexAttribute, format, GirVertexAttribute, format);
GIR_CPP_SAME_OFFSET(VertexAttribute, offset, GirVertexAttribute, offset);

GIR_CPP_SAME_LAYOUT(ShaderGroup, GirShaderGroup);
GIR_CPP_SAME_OFFSET(ShaderGroup, type, GirShaderGroup, type);
GIR_CPP_SAME_OFFSET(ShaderGroup, general, GirShaderGroup, general);
GIR_CPP_SAME_OFFSET(ShaderGroup, closest_hit, GirShaderGroup, closest_hit);
GIR_CPP_SAME_OFFSET(ShaderGroup, any_hit, GirShaderGroup, any_hit);
GIR_CPP_SAME_OFFSET(ShaderGroup, intersection, GirShaderGroup, intersection);

GIR_CPP_SAME_LAYOUT(Viewport, GirViewport);
GIR_CPP_SAME_OFFSET(Viewport, rect, GirViewport, rect);
GIR_CPP_SAME_OFFSET(Viewport, min_depth, GirViewport, min_depth);
GIR_CPP_SAME_OFFSET(Viewport, max_depth, GirViewport, max_depth);

GIR_CPP_SAME_LAYOUT(DepthState, GirDepthState);
GIR_CPP_SAME_OFFSET(DepthState, is_test_enabled, GirDepthState, is_test_enabled);
GIR_CPP_SAME_OFFSET(DepthState, is_write_enabled, GirDepthState, is_write_enabled);
GIR_CPP_SAME_OFFSET(DepthState, compare_op, GirDepthState, compare_op);

GIR_CPP_SAME_LAYOUT(StencilFaceState, GirStencilFaceState);
GIR_CPP_SAME_OFFSET(StencilFaceState, fail_op, GirStencilFaceState, fail_op);
GIR_CPP_SAME_OFFSET(StencilFaceState, pass_op, GirStencilFaceState, pass_op);
GIR_CPP_SAME_OFFSET(StencilFaceState, depth_fail_op, GirStencilFaceState, depth_fail_op);
GIR_CPP_SAME_OFFSET(StencilFaceState, compare_op, GirStencilFaceState, compare_op);
GIR_CPP_SAME_OFFSET(StencilFaceState, compare_mask, GirStencilFaceState, compare_mask);
GIR_CPP_SAME_OFFSET(StencilFaceState, write_mask, GirStencilFaceState, write_mask);
GIR_CPP_SAME_OFFSET(StencilFaceState, reference, GirStencilFaceState, reference);

GIR_CPP_SAME_LAYOUT(StencilState, GirStencilState);
GIR_CPP_SAME_OFFSET(StencilState, is_test_enabled, GirStencilState, is_test_enabled);
GIR_CPP_SAME_OFFSET(StencilState, front, GirStencilState, front);
GIR_CPP_SAME_OFFSET(StencilState, back, GirStencilState, back);

GIR_CPP_SAME_LAYOUT(RasterizationState, GirRasterizationState);
GIR_CPP_SAME_OFFSET(RasterizationState, polygon_mode, GirRasterizationState, polygon_mode);
GIR_CPP_SAME_OFFSET(RasterizationState, cull_mode, GirRasterizationState, cull_mode);
GIR_CPP_SAME_OFFSET(RasterizationState, front_face, GirRasterizationState, front_face);
GIR_CPP_SAME_OFFSET(RasterizationState, line_width, GirRasterizationState, line_width);
GIR_CPP_SAME_OFFSET(RasterizationState, is_depth_clamp_enabled, GirRasterizationState, is_depth_clamp_enabled);
GIR_CPP_SAME_OFFSET(
  RasterizationState, is_rasterizer_discard_enabled, GirRasterizationState, is_rasterizer_discard_enabled
);
GIR_CPP_SAME_OFFSET(RasterizationState, is_depth_bias_enabled, GirRasterizationState, is_depth_bias_enabled);
GIR_CPP_SAME_OFFSET(RasterizationState, depth_bias_constant, GirRasterizationState, depth_bias_constant);
GIR_CPP_SAME_OFFSET(RasterizationState, depth_bias_clamp, GirRasterizationState, depth_bias_clamp);
GIR_CPP_SAME_OFFSET(RasterizationState, depth_bias_slope, GirRasterizationState, depth_bias_slope);
GIR_CPP_SAME_OFFSET(RasterizationState, is_conservative, GirRasterizationState, is_conservative);

GIR_CPP_SAME_LAYOUT(ColorBlendState, GirColorBlendState);
GIR_CPP_SAME_OFFSET(ColorBlendState, is_blend_enabled, GirColorBlendState, is_blend_enabled);
GIR_CPP_SAME_OFFSET(ColorBlendState, src_color_factor, GirColorBlendState, src_color_factor);
GIR_CPP_SAME_OFFSET(ColorBlendState, dst_color_factor, GirColorBlendState, dst_color_factor);
GIR_CPP_SAME_OFFSET(ColorBlendState, color_op, GirColorBlendState, color_op);
GIR_CPP_SAME_OFFSET(ColorBlendState, src_alpha_factor, GirColorBlendState, src_alpha_factor);
GIR_CPP_SAME_OFFSET(ColorBlendState, dst_alpha_factor, GirColorBlendState, dst_alpha_factor);
GIR_CPP_SAME_OFFSET(ColorBlendState, alpha_op, GirColorBlendState, alpha_op);
GIR_CPP_SAME_OFFSET(ColorBlendState, write_mask, GirColorBlendState, write_mask);

GIR_CPP_SAME_LAYOUT(SpecValue, GirSpecValue);
GIR_CPP_SAME_OFFSET(SpecValue, kind, GirSpecValue, kind);
GIR_CPP_SAME_OFFSET(SpecValue, bits, GirSpecValue, as_f64);

namespace detail {
inline auto to_c(const ShaderReflection& reflection) -> GirShaderReflection {
  GirShaderReflection raw = {};
  raw.push_constant_offset = reflection.push_constant_offset;
  raw.push_constant_size = reflection.push_constant_size;
  for (u32 axis = 0; axis < 3; axis++) {
    raw.local_size[axis] = reflection.local_size[axis];
    if (reflection.local_size_spec_ids[axis]) {
      raw.local_size_spec_mask |= 1u << axis;
      raw.local_size_spec_ids[axis] = *reflection.local_size_spec_ids[axis];
    }
  }

  return raw;
}

// the C info of a PipelineInfo, whose strings and arrays live as long as this
class PipelineInfoC {
public:
  explicit PipelineInfoC(const PipelineInfo& info)
      : name_(info.name),
        vertex_bindings_(to_c_vector<GirVertexBinding>(info.vertex_bindings)),
        vertex_attributes_(to_c_vector<GirVertexAttribute>(info.vertex_attributes)),
        groups_(to_c_vector<GirShaderGroup>(info.groups)) {
    entry_points_.reserve(info.shaders.size());
    bindings_.reserve(info.shaders.size());
    vertex_inputs_.reserve(info.shaders.size());
    shaders_.reserve(info.shaders.size());
    for (const ShaderInfo& shader : info.shaders) {
      entry_points_.emplace_back(shader.entry_point);
      bindings_.push_back(to_c_vector<GirDescriptorBinding>(shader.reflection.bindings));
      vertex_inputs_.push_back(to_c_vector<GirVertexInput>(shader.reflection.vertex_inputs));
      GirShaderReflection reflection = to_c(shader.reflection);
      reflection.bindings_len = static_cast<u32>(bindings_.back().size());
      reflection.bindings = bindings_.back().data();
      reflection.vertex_inputs_len = static_cast<u32>(vertex_inputs_.back().size());
      reflection.vertex_inputs = vertex_inputs_.back().data();
      shaders_.push_back({
        .stage = static_cast<GirShaderStage>(std::to_underlying(shader.stage)),
        .code = shader.code.data(),
        .code_size = shader.code.size_bytes(),
        .entry_point = shader.entry_point.empty() ? nullptr : entry_points_.back().c_str(),
        .reflection = reflection,
      });
    }

    const BindlessSet bindless = info.bindless.value_or(BindlessSet{});
    raw_ = {
      .name = name_.c_str_or_null(),
      .shaders_len = static_cast<u32>(shaders_.size()),
      .shaders = shaders_.data(),
      .vertex_bindings_len = static_cast<u32>(vertex_bindings_.size()),
      .vertex_bindings = vertex_bindings_.data(),
      .vertex_attributes_len = static_cast<u32>(vertex_attributes_.size()),
      .vertex_attributes = vertex_attributes_.data(),
      .has_bindless_set = info.bindless.has_value(),
      .bindless_set = bindless.set,
      .bindless = {.layout = bindless.layout, .handle = bindless.handle},
      .groups_len = static_cast<u32>(groups_.size()),
      .groups = groups_.data(),
      .max_recursion_depth = info.max_recursion_depth,
    };
  }

  PipelineInfoC(const PipelineInfoC&) = delete;
  auto operator=(const PipelineInfoC&) -> PipelineInfoC& = delete;

  auto raw() const -> const GirPipelineInfo* { return &raw_; }

private:
  CString name_;
  std::vector<GirVertexBinding> vertex_bindings_;
  std::vector<GirVertexAttribute> vertex_attributes_;
  std::vector<GirShaderGroup> groups_;
  // strings stay put when the vector grows within its reserve
  std::vector<std::string> entry_points_ = {};
  std::vector<std::vector<GirDescriptorBinding>> bindings_ = {};
  std::vector<std::vector<GirVertexInput>> vertex_inputs_ = {};
  std::vector<GirShaderInfo> shaders_ = {};
  GirPipelineInfo raw_ = {};
};
} // namespace detail
} // namespace gir
