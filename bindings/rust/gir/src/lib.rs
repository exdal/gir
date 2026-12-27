//! Safe bindings to gir, a render graph library over Vulkan and WebGPU.
//!
//! The API mirrors gir's C API and its immediate model: each frame calls [`Context::begin`], records
//! calls with real values on the [`Module`] it returns, and ends with [`Module::submit`]. gir caches a
//! plan per frame shape, so a frame that only differs in its values reuses the plan.
//!
//! ```no_run
//! # fn frame(context: &mut gir::Context, target: gir::Image, pipeline: gir::PipelineId) -> gir::Result<()> {
//! use gir::{Access, ClearValue, Domain};
//!
//! let mut module = context.begin()?;
//! let image = module.import_image(&target, Access::NONE);
//! module.clear(image, &ClearValue::color_f32([0.0, 0.0, 0.0, 1.0]));
//! module
//!     .begin_rendering(&[(image, Access::COLOR_RW)])
//!     .with_name("triangle")
//!     .bind_graphics_pipeline(pipeline)
//!     .draw(3, 1)
//!     .end_rendering();
//! module.export(image, Access::FRAGMENT_SAMPLED, Domain::GRAPHICS);
//! let submitted = module.submit()?;
//! context.driver().wait(submitted.sync_point, gir::WAIT_FOREVER)?;
//! # Ok(())
//! # }
//! ```
//!
//! Buffers and images come from an [`Allocator`]: [`Allocator::persistent`] for memory that lives until freed,
//! [`Module::frame_allocator`] for memory that lives until the frame's work is done.
//!
//! Everything Vulkan lives in [`vulkan`], and everything WebGPU in `webgpu`, which the `webgpu` feature adds. Each
//! [`ShaderInfo`] of a [`PipelineInfo`] carries the stage's interface as its compiler reports it in a
//! [`ShaderReflection`], and gir merges the stages. gir never takes it from the shader's code.

use core::ffi::c_char;
use std::ffi::CString;

/// Checks a `#[repr(C)]` mirror against its gir-sys struct: size, alignment and field offsets.
macro_rules! assert_layout {
    ($ours:ty, $theirs:ty $(, $field:ident = $their_field:ident)* $(,)?) => {
        const _: () = {
            assert!(core::mem::size_of::<$ours>() == core::mem::size_of::<$theirs>());
            assert!(core::mem::align_of::<$ours>() == core::mem::align_of::<$theirs>());
            $(assert!(core::mem::offset_of!($ours, $field) == core::mem::offset_of!($theirs, $their_field));)*
        };
    };
}

mod allocator;
mod attachments;
mod context;
mod driver;
mod generated;
mod module;
mod pipeline;
mod recorder;
mod types;
pub mod vulkan;
#[cfg(feature = "webgpu")]
pub mod webgpu;

pub use gir_sys as sys;

pub use allocator::Allocator;
pub use attachments::{Attachments, PassIds};
pub use context::{Context, ContextStats, Submitted};
pub use driver::Driver;
pub use generated::{
    Access, Aspect, BlendFactor, BlendOp, BlendPreset, BufferUsage, ColorComponent, CompareOp, CullMode,
    DescriptorType, DescriptorUsage, Domain, DynamicState, ExecutionModel, Filter, Format, FrontFace, ImageFlags,
    ImageType, ImageUsage, ImageViewType, IndexType, MemoryLocation, PolygonMode, PrimitiveTopology, Rect2DKind,
    Samples, ShaderStage, SpecValueKind, StencilOp,
};
pub use module::{ComputePass, Module, Program, RenderPass};
pub use pipeline::{
    BindlessSet, ColorBlendState, DepthState, DescriptorBinding, PipelineId, PipelineInfo, RasterizationState,
    ShaderCode, ShaderInfo, ShaderReflection, SpecValue, StencilFaceState, StencilState, VertexAttribute,
    VertexBinding, VertexInput, Viewport,
};
pub use recorder::Recorder;
pub use types::{
    Buffer, BufferCopy, BufferImageCopy, BufferInfo, BufferView, ClearValue, DRAW_INDEXED_INDIRECT_STRIDE,
    DRAW_INDIRECT_STRIDE, DRAW_MESH_TASKS_INDIRECT_STRIDE, Error, Extent2D, Extent3D, Image, ImageCopy, ImageInfo,
    ImageView, Offset3D, REMAINING, Rect2D, Rect2DSpec, Result, Sampler, Subresource, Swapchain, SyncPoint, ValueId,
    WAIT_FOREVER, WHOLE_SIZE,
};

/// Names longer than this go through a heap `CString`.
const INLINE_NAME: usize = 128;

/// Runs `f` with a NUL-terminated copy of `s`, which ends at its first NUL.
pub(crate) fn with_cstr<R>(s: &str, f: impl FnOnce(*const c_char) -> R) -> R {
    let bytes = s.as_bytes();
    let bytes = &bytes[..bytes.iter().position(|&b| b == 0).unwrap_or(bytes.len())];
    if bytes.len() < INLINE_NAME {
        let mut inline = [0u8; INLINE_NAME];
        inline[..bytes.len()].copy_from_slice(bytes);

        return f(inline.as_ptr().cast());
    }

    let owned = cstring(s);

    f(owned.as_ptr())
}

/// [`with_cstr`] where `None` is a null pointer.
pub(crate) fn with_opt_cstr<R>(s: Option<&str>, f: impl FnOnce(*const c_char) -> R) -> R {
    match s {
        Some(s) => with_cstr(s, f),
        None => f(core::ptr::null()),
    }
}

/// An owned C string of `s` up to its first NUL.
pub(crate) fn cstring(s: &str) -> CString {
    let bytes = s.as_bytes();
    let end = bytes.iter().position(|&b| b == 0).unwrap_or(bytes.len());

    CString::new(&bytes[..end]).expect("the bytes end before their first NUL")
}
