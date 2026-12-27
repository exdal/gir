//! Pipeline declarations and the graphics state passes set.

use core::ffi::c_void;
use core::fmt;
use std::ffi::CString;

use gir_sys as sys;

use crate::{
    Access, BlendFactor, BlendOp, ColorComponent, CompareOp, CullMode, DescriptorType, DescriptorUsage, Format,
    FrontFace, PolygonMode, Rect2DSpec, ShaderStage, SpecValueKind, StencilOp,
};

/// A pipeline the driver made.
#[repr(transparent)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, PartialOrd, Ord)]
pub struct PipelineId(pub(crate) sys::GirPipelineId);

impl PipelineId {
    pub const INVALID: Self = Self(sys::GIR_INVALID_PIPELINE);

    pub const fn from_raw(raw: sys::GirPipelineId) -> Self {
        Self(raw)
    }

    pub const fn as_raw(self) -> sys::GirPipelineId {
        self.0
    }
}

impl Default for PipelineId {
    fn default() -> Self {
        Self::INVALID
    }
}

/// One descriptor binding of a pipeline.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct DescriptorBinding {
    pub set: u32,
    pub binding: u32,
    pub descriptor_type: DescriptorType,
    pub count: u32,
    pub is_variable_count: bool,
    pub stages: ShaderStage,
    pub usage: DescriptorUsage,
    /// Derived from `usage` and `stages` by the driver, so whatever is given here is ignored.
    pub access: Access,
}

assert_layout!(
    DescriptorBinding,
    sys::GirDescriptorBinding,
    set = set,
    binding = binding,
    descriptor_type = type_,
    count = count,
    is_variable_count = is_variable_count,
    stages = stages,
    usage = usage,
    access = access,
);

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct VertexBinding {
    pub binding: u32,
    pub stride: u32,
    pub is_per_instance: bool,
}

assert_layout!(
    VertexBinding,
    sys::GirVertexBinding,
    binding = binding,
    stride = stride,
    is_per_instance = is_per_instance,
);

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct VertexAttribute {
    pub location: u32,
    pub binding: u32,
    pub format: Format,
    pub offset: u32,
}

assert_layout!(
    VertexAttribute,
    sys::GirVertexAttribute,
    location = location,
    binding = binding,
    format = format,
    offset = offset,
);

/// One input of a vertex shader.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct VertexInput {
    pub location: u32,
    pub format: Format,
}

assert_layout!(VertexInput, sys::GirVertexInput, location = location, format = format);

/// What one shader stage declares, as its compiler's reflection reports it. gir merges the stages.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct ShaderReflection<'a> {
    /// Each binding's `stages` is ignored, the shader's own stage is used. Stages sharing a binding
    /// must agree on all but `usage`, where `READ` and `READ_WRITE` make `READ_WRITE`.
    pub bindings: &'a [DescriptorBinding],
    /// The push constant block's byte range in this stage, size 0 without one. The pipeline's push
    /// constants run to the furthest end of any stage's.
    pub push_constant_offset: u32,
    pub push_constant_size: u32,
    /// Vertex shaders only.
    pub vertex_inputs: &'a [VertexInput],
    /// Compute, task and mesh shaders only.
    pub local_size: [u32; 3],
    /// A component with an id takes the specialization constant of that id instead.
    pub local_size_spec_ids: [Option<u32>; 3],
}

impl ShaderReflection<'_> {
    /// The C reflection, which points into `self`'s slices.
    fn as_raw(&self) -> sys::GirShaderReflection {
        let mut local_size_spec_mask = 0;
        let mut local_size_spec_ids = [0; 3];
        for (axis, id) in self.local_size_spec_ids.iter().enumerate() {
            if let Some(id) = id {
                local_size_spec_mask |= 1 << axis;
                local_size_spec_ids[axis] = *id;
            }
        }

        sys::GirShaderReflection {
            bindings_len: self.bindings.len() as u32,
            // DescriptorBinding mirrors GirDescriptorBinding
            bindings: self.bindings.as_ptr().cast(),
            push_constant_offset: self.push_constant_offset,
            push_constant_size: self.push_constant_size,
            vertex_inputs_len: self.vertex_inputs.len() as u32,
            // VertexInput mirrors GirVertexInput
            vertex_inputs: self.vertex_inputs.as_ptr().cast(),
            local_size: self.local_size,
            local_size_spec_mask,
            local_size_spec_ids,
        }
    }
}

/// A shader's code as its driver takes it.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum ShaderCode<'a> {
    /// What the Vulkan driver takes.
    SpirV(&'a [u32]),
    /// What the WebGPU driver takes.
    Wgsl(&'a str),
}

impl ShaderCode<'_> {
    /// The code's address and its size in bytes.
    fn as_raw(self) -> (*const c_void, usize) {
        match self {
            Self::SpirV(words) => (words.as_ptr().cast(), size_of_val(words)),
            Self::Wgsl(text) => (text.as_ptr().cast(), text.len()),
        }
    }
}

impl<'a> From<&'a [u32]> for ShaderCode<'a> {
    fn from(words: &'a [u32]) -> Self {
        Self::SpirV(words)
    }
}

impl<'a, const N: usize> From<&'a [u32; N]> for ShaderCode<'a> {
    fn from(words: &'a [u32; N]) -> Self {
        Self::SpirV(words)
    }
}

impl<'a> From<&'a Vec<u32>> for ShaderCode<'a> {
    fn from(words: &'a Vec<u32>) -> Self {
        Self::SpirV(words)
    }
}

impl<'a> From<&'a str> for ShaderCode<'a> {
    fn from(text: &'a str) -> Self {
        Self::Wgsl(text)
    }
}

impl<'a> From<&'a String> for ShaderCode<'a> {
    fn from(text: &'a String) -> Self {
        Self::Wgsl(text)
    }
}

/// One stage of a pipeline. The driver copies the code.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub struct ShaderInfo<'a> {
    pub stage: ShaderStage,
    pub code: ShaderCode<'a>,
    /// `None` is `"main"`.
    pub entry_point: Option<&'a str>,
    /// The stage's interface, as gir never takes it from the code.
    pub reflection: ShaderReflection<'a>,
}

impl<'a> ShaderInfo<'a> {
    /// A shader with an empty reflection, of SPIR-V words or WGSL text.
    pub fn new(stage: ShaderStage, code: impl Into<ShaderCode<'a>>) -> Self {
        Self {
            stage,
            code: code.into(),
            entry_point: None,
            reflection: ShaderReflection::default(),
        }
    }

    pub fn with_entry_point(mut self, entry_point: &'a str) -> Self {
        self.entry_point = Some(entry_point);

        self
    }

    pub fn with_reflection(mut self, reflection: ShaderReflection<'a>) -> Self {
        self.reflection = reflection;

        self
    }
}

/// A descriptor set the application creates and fills, which the driver only binds.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct BindlessSet {
    pub set: u32,
    /// A `VkDescriptorSetLayout` under Vulkan.
    pub layout: u64,
    /// A `VkDescriptorSet` under Vulkan.
    pub handle: u64,
}

/// What to make a pipeline from. The stages decide its kind, and graphics state comes from the pass.
///
/// The interface is merged from the shaders' [`ShaderReflection`]s. Outside bindless each binding holds one
/// descriptor.
#[derive(Debug, Clone, Default)]
pub struct PipelineInfo<'a> {
    pub name: Option<&'a str>,
    pub shaders: &'a [ShaderInfo<'a>],
    /// Empty with `vertex_attributes` takes the vertex shader's inputs, packed in location order into per-vertex
    /// binding 0.
    pub vertex_bindings: &'a [VertexBinding],
    pub vertex_attributes: &'a [VertexAttribute],
    /// Needs [`ExecutionModel::BINDLESS`](crate::ExecutionModel::BINDLESS). A module may not write its bindings, and
    /// the shaders' reflected bindings in it are dropped.
    pub bindless: Option<BindlessSet>,
}

impl PipelineInfo<'_> {
    /// Runs `f` with the C info, whose strings and arrays live until it returns.
    pub(crate) fn with_raw<R>(&self, f: impl FnOnce(&sys::GirPipelineInfo) -> R) -> R {
        let name = self.name.map(crate::cstring);
        let entry_points: Vec<Option<CString>> = self
            .shaders
            .iter()
            .map(|shader| shader.entry_point.map(crate::cstring))
            .collect();
        let shaders: Vec<sys::GirShaderInfo> = self
            .shaders
            .iter()
            .zip(&entry_points)
            .map(|(shader, entry_point)| {
                let (code, code_size) = shader.code.as_raw();

                sys::GirShaderInfo {
                    stage: shader.stage.bits() as sys::GirShaderStage,
                    code,
                    code_size,
                    entry_point: entry_point.as_ref().map_or(core::ptr::null(), |s| s.as_ptr()),
                    reflection: shader.reflection.as_raw(),
                }
            })
            .collect();
        let bindless = self.bindless.unwrap_or_default();
        let info = sys::GirPipelineInfo {
            name: name.as_ref().map_or(core::ptr::null(), |s| s.as_ptr()),
            shaders_len: shaders.len() as u32,
            shaders: shaders.as_ptr(),
            vertex_bindings_len: self.vertex_bindings.len() as u32,
            vertex_bindings: self.vertex_bindings.as_ptr().cast(),
            vertex_attributes_len: self.vertex_attributes.len() as u32,
            vertex_attributes: self.vertex_attributes.as_ptr().cast(),
            has_bindless_set: self.bindless.is_some(),
            bindless_set: bindless.set,
            bindless: sys::GirExternalDescriptorSet {
                layout: bindless.layout,
                handle: bindless.handle,
            },
            groups_len: 0,
            groups: core::ptr::null(),
            max_recursion_depth: 0,
        };

        f(&info)
    }
}

/// A viewport, in Vulkan's orientation with y down.
#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct Viewport {
    pub rect: Rect2DSpec,
    pub min_depth: f32,
    pub max_depth: f32,
}

impl Viewport {
    /// The whole framebuffer over depth 0 to 1, `GIR_VIEWPORT_FRAMEBUFFER`.
    pub const FRAMEBUFFER: Self = Self::new(Rect2DSpec::framebuffer());

    /// `rect` over depth 0 to 1.
    pub const fn new(rect: Rect2DSpec) -> Self {
        Self {
            rect,
            min_depth: 0.0,
            max_depth: 1.0,
        }
    }
}

impl Default for Viewport {
    fn default() -> Self {
        Self::FRAMEBUFFER
    }
}

assert_layout!(
    Viewport,
    sys::GirViewport,
    rect = rect,
    min_depth = min_depth,
    max_depth = max_depth,
);

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct DepthState {
    pub is_test_enabled: bool,
    pub is_write_enabled: bool,
    pub compare_op: CompareOp,
}

assert_layout!(
    DepthState,
    sys::GirDepthState,
    is_test_enabled = is_test_enabled,
    is_write_enabled = is_write_enabled,
    compare_op = compare_op,
);

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct StencilFaceState {
    pub fail_op: StencilOp,
    pub pass_op: StencilOp,
    pub depth_fail_op: StencilOp,
    pub compare_op: CompareOp,
    pub compare_mask: u32,
    pub write_mask: u32,
    pub reference: u32,
}

assert_layout!(
    StencilFaceState,
    sys::GirStencilFaceState,
    fail_op = fail_op,
    pass_op = pass_op,
    depth_fail_op = depth_fail_op,
    compare_op = compare_op,
    compare_mask = compare_mask,
    write_mask = write_mask,
    reference = reference,
);

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct StencilState {
    pub is_test_enabled: bool,
    pub front: StencilFaceState,
    pub back: StencilFaceState,
}

assert_layout!(
    StencilState,
    sys::GirStencilState,
    is_test_enabled = is_test_enabled,
    front = front,
    back = back,
);

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct RasterizationState {
    pub polygon_mode: PolygonMode,
    pub cull_mode: CullMode,
    pub front_face: FrontFace,
    /// Zero is 1.
    pub line_width: f32,
    pub is_depth_clamp_enabled: bool,
    pub is_rasterizer_discard_enabled: bool,
    pub is_depth_bias_enabled: bool,
    pub depth_bias_constant: f32,
    pub depth_bias_clamp: f32,
    pub depth_bias_slope: f32,
    pub is_conservative: bool,
}

assert_layout!(
    RasterizationState,
    sys::GirRasterizationState,
    polygon_mode = polygon_mode,
    cull_mode = cull_mode,
    front_face = front_face,
    line_width = line_width,
    is_depth_clamp_enabled = is_depth_clamp_enabled,
    is_rasterizer_discard_enabled = is_rasterizer_discard_enabled,
    is_depth_bias_enabled = is_depth_bias_enabled,
    depth_bias_constant = depth_bias_constant,
    depth_bias_clamp = depth_bias_clamp,
    depth_bias_slope = depth_bias_slope,
    is_conservative = is_conservative,
);

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub struct ColorBlendState {
    pub is_blend_enabled: bool,
    pub src_color_factor: BlendFactor,
    pub dst_color_factor: BlendFactor,
    pub color_op: BlendOp,
    pub src_alpha_factor: BlendFactor,
    pub dst_alpha_factor: BlendFactor,
    pub alpha_op: BlendOp,
    pub write_mask: ColorComponent,
}

impl ColorBlendState {
    /// Blending off with every component written, `GIR_COLOR_BLEND_OFF`.
    pub const OFF: Self = Self {
        is_blend_enabled: false,
        src_color_factor: BlendFactor::ONE,
        dst_color_factor: BlendFactor::ZERO,
        color_op: BlendOp::ADD,
        src_alpha_factor: BlendFactor::ONE,
        dst_alpha_factor: BlendFactor::ZERO,
        alpha_op: BlendOp::ADD,
        write_mask: ColorComponent::all(),
    };
}

impl Default for ColorBlendState {
    /// [`ColorBlendState::OFF`], since a zeroed state writes no component.
    fn default() -> Self {
        Self::OFF
    }
}

assert_layout!(
    ColorBlendState,
    sys::GirColorBlendState,
    is_blend_enabled = is_blend_enabled,
    src_color_factor = src_color_factor,
    dst_color_factor = dst_color_factor,
    color_op = color_op,
    src_alpha_factor = src_alpha_factor,
    dst_alpha_factor = dst_alpha_factor,
    alpha_op = alpha_op,
    write_mask = write_mask,
);

/// A specialization constant value. Every constructor zeroes the bytes it does not set.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct SpecValue {
    kind: SpecValueKind,
    // C's padding before the 8-aligned union, kept zeroed
    pad: u32,
    // C's union of bool, u32, i32, f32 and f64, each read from the low bytes of this word
    data: u64,
}

impl SpecValue {
    const fn with(kind: SpecValueKind, bits: u64) -> Self {
        Self {
            kind,
            pad: 0,
            data: bits,
        }
    }

    pub const fn bool(value: bool) -> Self {
        Self::with(SpecValueKind::BOOL, value as u64)
    }

    pub const fn u32(value: u32) -> Self {
        Self::with(SpecValueKind::U32, value as u64)
    }

    pub const fn i32(value: i32) -> Self {
        Self::with(SpecValueKind::I32, value as u32 as u64)
    }

    pub const fn f32(value: f32) -> Self {
        Self::with(SpecValueKind::F32, value.to_bits() as u64)
    }

    pub const fn f64(value: f64) -> Self {
        Self::with(SpecValueKind::F64, value.to_bits())
    }

    pub const fn kind(&self) -> SpecValueKind {
        self.kind
    }

    /// The 8 value bytes as one word, low bytes first.
    pub const fn bits(&self) -> u64 {
        self.data
    }

    pub(crate) fn as_raw(&self) -> &sys::GirSpecValue {
        // SAFETY: SpecValue mirrors GirSpecValue, checked below
        unsafe { &*(self as *const Self).cast() }
    }
}

impl From<bool> for SpecValue {
    fn from(value: bool) -> Self {
        Self::bool(value)
    }
}

impl From<u32> for SpecValue {
    fn from(value: u32) -> Self {
        Self::u32(value)
    }
}

impl From<i32> for SpecValue {
    fn from(value: i32) -> Self {
        Self::i32(value)
    }
}

impl From<f32> for SpecValue {
    fn from(value: f32) -> Self {
        Self::f32(value)
    }
}

impl From<f64> for SpecValue {
    fn from(value: f64) -> Self {
        Self::f64(value)
    }
}

impl fmt::Debug for SpecValue {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        let bits = self.bits();
        match self.kind {
            SpecValueKind::BOOL => write!(f, "SpecValue::bool({})", bits as u8 != 0),
            SpecValueKind::U32 => write!(f, "SpecValue::u32({})", bits as u32),
            SpecValueKind::I32 => write!(f, "SpecValue::i32({})", bits as u32 as i32),
            SpecValueKind::F32 => write!(f, "SpecValue::f32({})", f32::from_bits(bits as u32)),
            SpecValueKind::F64 => write!(f, "SpecValue::f64({})", f64::from_bits(bits)),
            kind => write!(f, "SpecValue({kind:?}, {bits:#x})"),
        }
    }
}

// the value bytes sit at the start of the union, as on every little-endian target gir builds for
const _: () = assert!(cfg!(target_endian = "little"));

assert_layout!(SpecValue, sys::GirSpecValue, kind = kind, data = __bindgen_anon_1);
