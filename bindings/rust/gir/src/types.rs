//! Plain data shared across the API: geometry, resources, copy regions, sync points and errors.

use core::fmt;
use core::ptr::NonNull;

use gir_sys as sys;

use crate::{
    Aspect, BufferUsage, Format, ImageFlags, ImageType, ImageUsage, ImageViewType, MemoryLocation, Rect2DKind, Samples,
};

/// A size of [`WHOLE_SIZE`] runs to the end of the buffer.
pub const WHOLE_SIZE: u64 = sys::GIR_WHOLE_SIZE;
/// A level or layer count of [`REMAINING`] runs to the end of the image.
pub const REMAINING: u32 = sys::GIR_REMAINING;
/// A timeout that never expires.
pub const WAIT_FOREVER: u64 = sys::GIR_WAIT_FOREVER;
pub const DRAW_INDIRECT_STRIDE: u32 = sys::GIR_DRAW_INDIRECT_STRIDE;
pub const DRAW_INDEXED_INDIRECT_STRIDE: u32 = sys::GIR_DRAW_INDEXED_INDIRECT_STRIDE;
pub const DRAW_MESH_TASKS_INDIRECT_STRIDE: u32 = sys::GIR_DRAW_MESH_TASKS_INDIRECT_STRIDE;

/// `GirResult`'s errors, plus the binding's own host access checks.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
#[non_exhaustive]
pub enum Error {
    OutOfMemory,
    DeviceLost,
    /// A frame failed to compile, or a module or program was used where it cannot be.
    InvalidProgram,
    Unsupported,
    /// The driver failed, or was handed a sync point it never gave.
    Driver,
    InvalidPipeline,
    /// The swapchain no longer matches its surface.
    OutOfDate,
    /// A sync point was not reached within the timeout.
    Timeout,
    /// A result code this binding does not know.
    Unknown(i32),
    /// A host access past the end of a buffer.
    OutOfBounds,
    /// A host access to a buffer that has no host mapping.
    NotMapped,
}

pub type Result<T> = core::result::Result<T, Error>;

impl Error {
    /// `GIR_SUCCESS` and `GIR_SUBOPTIMAL` are both success.
    pub(crate) fn check(result: sys::GirResult) -> Result<()> {
        match result {
            sys::GIR_SUCCESS | sys::GIR_SUBOPTIMAL => Ok(()),
            sys::GIR_ERROR_OUT_OF_MEMORY => Err(Self::OutOfMemory),
            sys::GIR_ERROR_DEVICE_LOST => Err(Self::DeviceLost),
            sys::GIR_ERROR_INVALID_PROGRAM => Err(Self::InvalidProgram),
            sys::GIR_ERROR_UNSUPPORTED => Err(Self::Unsupported),
            sys::GIR_ERROR_DRIVER => Err(Self::Driver),
            sys::GIR_ERROR_INVALID_PIPELINE => Err(Self::InvalidPipeline),
            sys::GIR_ERROR_OUT_OF_DATE => Err(Self::OutOfDate),
            sys::GIR_TIMEOUT => Err(Self::Timeout),
            other => Err(Self::Unknown(other)),
        }
    }
}

impl fmt::Display for Error {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::OutOfMemory => f.write_str("out of memory"),
            Self::DeviceLost => f.write_str("device lost"),
            Self::InvalidProgram => f.write_str("invalid program"),
            Self::Unsupported => f.write_str("unsupported"),
            Self::Driver => f.write_str("driver error"),
            Self::InvalidPipeline => f.write_str("invalid pipeline"),
            Self::OutOfDate => f.write_str("swapchain out of date"),
            Self::Timeout => f.write_str("timed out"),
            Self::Unknown(code) => write!(f, "unknown gir result {code}"),
            Self::OutOfBounds => f.write_str("host access out of bounds"),
            Self::NotMapped => f.write_str("buffer is not host mapped"),
        }
    }
}

impl std::error::Error for Error {}

/// A resource handle a module returned. A stale or foreign id is a recording error, not UB.
#[repr(transparent)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, PartialOrd, Ord)]
pub struct ValueId(pub(crate) sys::GirValueId);

impl ValueId {
    pub const INVALID: Self = Self(sys::GIR_INVALID_VALUE);

    pub const fn from_raw(raw: sys::GirValueId) -> Self {
        Self(raw)
    }

    pub const fn as_raw(self) -> sys::GirValueId {
        self.0
    }

    pub const fn is_valid(self) -> bool {
        self.0 != sys::GIR_INVALID_VALUE
    }
}

impl Default for ValueId {
    fn default() -> Self {
        Self::INVALID
    }
}

assert_layout!(ValueId, sys::GirValueId);

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct Extent2D {
    pub width: u32,
    pub height: u32,
}

impl Extent2D {
    pub const fn new(width: u32, height: u32) -> Self {
        Self { width, height }
    }
}

assert_layout!(Extent2D, sys::GirExtent2D, width = width, height = height);

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct Extent3D {
    pub width: u32,
    pub height: u32,
    pub depth: u32,
}

impl Extent3D {
    pub const fn new(width: u32, height: u32, depth: u32) -> Self {
        Self { width, height, depth }
    }
}

impl From<Extent2D> for Extent3D {
    fn from(extent: Extent2D) -> Self {
        Self::new(extent.width, extent.height, 1)
    }
}

assert_layout!(
    Extent3D,
    sys::GirExtent3D,
    width = width,
    height = height,
    depth = depth
);

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct Offset3D {
    pub x: i32,
    pub y: i32,
    pub z: i32,
}

impl Offset3D {
    pub const fn new(x: i32, y: i32, z: i32) -> Self {
        Self { x, y, z }
    }
}

assert_layout!(Offset3D, sys::GirOffset3D, x = x, y = y, z = z);

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct Rect2D {
    pub x: i32,
    pub y: i32,
    pub width: u32,
    pub height: u32,
}

impl Rect2D {
    pub const fn new(x: i32, y: i32, width: u32, height: u32) -> Self {
        Self { x, y, width, height }
    }
}

assert_layout!(Rect2D, sys::GirRect2D, x = x, y = y, width = width, height = height);

#[repr(C)]
#[derive(Clone, Copy)]
union Rect2DData {
    absolute: Rect2D,
    relative: [f32; 4],
}

/// A rectangle given absolutely, relative to the render area, or as the whole framebuffer.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Rect2DSpec {
    kind: Rect2DKind,
    data: Rect2DData,
}

impl Rect2DSpec {
    /// The whole render area.
    pub const fn framebuffer() -> Self {
        Self {
            kind: Rect2DKind::FRAMEBUFFER,
            data: Rect2DData {
                absolute: Rect2D::new(0, 0, 0, 0),
            },
        }
    }

    pub const fn absolute(x: i32, y: i32, width: u32, height: u32) -> Self {
        Self {
            kind: Rect2DKind::ABSOLUTE,
            data: Rect2DData {
                absolute: Rect2D::new(x, y, width, height),
            },
        }
    }

    /// Fractions of the render area.
    pub const fn relative(x: f32, y: f32, width: f32, height: f32) -> Self {
        Self {
            kind: Rect2DKind::RELATIVE,
            data: Rect2DData {
                relative: [x, y, width, height],
            },
        }
    }

    pub const fn kind(&self) -> Rect2DKind {
        self.kind
    }

    pub fn as_absolute(&self) -> Option<Rect2D> {
        // SAFETY: both arms are 16 bytes of plain integers or floats and every constructor fills all of them
        (self.kind == Rect2DKind::ABSOLUTE).then_some(unsafe { self.data.absolute })
    }

    /// `[x, y, width, height]` as fractions of the render area.
    pub fn as_relative(&self) -> Option<[f32; 4]> {
        // SAFETY: both arms are 16 bytes of plain integers or floats and every constructor fills all of them
        (self.kind == Rect2DKind::RELATIVE).then_some(unsafe { self.data.relative })
    }

    /// The pixels this covers within `area`.
    pub fn resolve(&self, area: Rect2D) -> Rect2D {
        // SAFETY: a pure function of two plain values, which match their C layouts
        let resolved = unsafe { sys::gir_rect2d_resolve(self.to_raw(), *area.as_raw()) };

        Rect2D::new(resolved.x, resolved.y, resolved.width, resolved.height)
    }

    pub(crate) fn to_raw(self) -> sys::GirRect2DSpec {
        // SAFETY: Rect2DSpec mirrors GirRect2DSpec, checked below
        unsafe { core::mem::transmute(self) }
    }
}

impl Rect2D {
    pub(crate) fn as_raw(&self) -> &sys::GirRect2D {
        // SAFETY: Rect2D mirrors GirRect2D, checked above
        unsafe { &*(self as *const Self).cast() }
    }
}

impl Default for Rect2DSpec {
    fn default() -> Self {
        Self::framebuffer()
    }
}

impl fmt::Debug for Rect2DSpec {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        if let Some(rect) = self.as_absolute() {
            return f.debug_tuple("Absolute").field(&rect).finish();
        }

        if let Some(rect) = self.as_relative() {
            return f.debug_tuple("Relative").field(&rect).finish();
        }

        if self.kind == Rect2DKind::FRAMEBUFFER {
            return f.write_str("Framebuffer");
        }

        write!(f, "Rect2DSpec({:?})", self.kind)
    }
}

assert_layout!(Rect2DSpec, sys::GirRect2DSpec, kind = kind, data = data);
assert_layout!(Rect2DData, sys::GirRect2DSpec__bindgen_ty_1);

/// Levels and layers of an image. Counts of [`REMAINING`] run to the end.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub struct Subresource {
    pub base_level: u32,
    pub level_count: u32,
    pub base_layer: u32,
    pub layer_count: u32,
}

impl Subresource {
    /// Every level and layer, `GIR_SUBRESOURCE_WHOLE`.
    pub const WHOLE: Self = Self::new(0, REMAINING, 0, REMAINING);

    pub const fn new(base_level: u32, level_count: u32, base_layer: u32, layer_count: u32) -> Self {
        Self {
            base_level,
            level_count,
            base_layer,
            layer_count,
        }
    }

    /// One level, every layer.
    pub const fn mip(level: u32) -> Self {
        Self::new(level, 1, 0, REMAINING)
    }
}

impl Default for Subresource {
    fn default() -> Self {
        Self::WHOLE
    }
}

assert_layout!(
    Subresource,
    sys::GirSubresource,
    base_level = base_level,
    level_count = level_count,
    base_layer = base_layer,
    layer_count = layer_count,
);

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct BufferCopy {
    pub src_offset: u64,
    pub dst_offset: u64,
    pub size: u64,
}

impl BufferCopy {
    pub const fn new(src_offset: u64, dst_offset: u64, size: u64) -> Self {
        Self {
            src_offset,
            dst_offset,
            size,
        }
    }
}

assert_layout!(
    BufferCopy,
    sys::GirBufferCopy,
    src_offset = src_offset,
    dst_offset = dst_offset,
    size = size,
);

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct BufferImageCopy {
    pub buffer_offset: u64,
    pub buffer_row_length: u32,
    pub buffer_image_height: u32,
    pub image_offset: Offset3D,
    pub image_extent: Extent3D,
    pub mip_level: u32,
    pub base_layer: u32,
    pub layer_count: u32,
    pub aspect: Aspect,
}

assert_layout!(
    BufferImageCopy,
    sys::GirBufferImageCopy,
    buffer_offset = buffer_offset,
    buffer_row_length = buffer_row_length,
    buffer_image_height = buffer_image_height,
    image_offset = image_offset,
    image_extent = image_extent,
    mip_level = mip_level,
    base_layer = base_layer,
    layer_count = layer_count,
    aspect = aspect,
);

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct ImageCopy {
    pub src_mip: u32,
    pub dst_mip: u32,
    pub src_layer: u32,
    pub dst_layer: u32,
    pub layer_count: u32,
    pub src_offset: Offset3D,
    pub dst_offset: Offset3D,
    pub extent: Extent3D,
}

assert_layout!(
    ImageCopy,
    sys::GirImageCopy,
    src_mip = src_mip,
    dst_mip = dst_mip,
    src_layer = src_layer,
    dst_layer = dst_layer,
    layer_count = layer_count,
    src_offset = src_offset,
    dst_offset = dst_offset,
    extent = extent,
);

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Default)]
struct DepthStencilValue {
    depth: f32,
    stencil: u32,
}

/// A clear color or depth and stencil. Every constructor zeroes the bytes it does not set.
#[repr(C)]
#[derive(Clone, Copy)]
pub union ClearValue {
    color_f32: [f32; 4],
    color_u32: [u32; 4],
    color_i32: [i32; 4],
    depth_stencil: DepthStencilValue,
}

impl ClearValue {
    pub const fn color_f32(color: [f32; 4]) -> Self {
        Self { color_f32: color }
    }

    pub const fn color_u32(color: [u32; 4]) -> Self {
        Self { color_u32: color }
    }

    pub const fn color_i32(color: [i32; 4]) -> Self {
        Self { color_i32: color }
    }

    pub const fn depth_stencil(depth: f32, stencil: u32) -> Self {
        let mut value = Self { color_u32: [0; 4] };
        value.depth_stencil = DepthStencilValue { depth, stencil };

        value
    }

    /// The 16 bytes as words, whichever constructor made them.
    pub const fn bits(&self) -> [u32; 4] {
        // SAFETY: every constructor initializes all 16 bytes, and any bits are a valid u32
        unsafe { self.color_u32 }
    }
}

impl Default for ClearValue {
    fn default() -> Self {
        Self::color_u32([0; 4])
    }
}

impl fmt::Debug for ClearValue {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_tuple("ClearValue").field(&self.bits()).finish()
    }
}

assert_layout!(ClearValue, sys::GirClearValue);
assert_layout!(
    DepthStencilValue,
    sys::GirClearValue__bindgen_ty_1,
    depth = depth,
    stencil = stencil
);

/// A position on one of the driver's queues, reached once the queue's work up to it is done.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct SyncPoint {
    /// The driver's queue index, which several domains may share a queue.
    pub queue: u32,
    /// 0 names nothing and is always reached.
    pub value: u64,
}

impl SyncPoint {
    pub(crate) fn from_raw(raw: sys::GirSyncPoint) -> Self {
        Self {
            queue: raw.queue,
            value: raw.value,
        }
    }

    pub(crate) fn to_raw(self) -> sys::GirSyncPoint {
        sys::GirSyncPoint {
            queue: self.queue,
            value: self.value,
        }
    }
}

assert_layout!(SyncPoint, sys::GirSyncPoint, queue = queue, value = value);

/// A buffer range as the driver hands it out. Copy it freely, as it does not own the memory.
///
/// A host-visible range from an [`Allocator`](crate::Allocator) carries its mapping, which
/// [`Buffer::write`] and [`Buffer::read`] copy through. A copy of the buffer can outlive its memory
/// and reach other threads, so they are unsafe.
#[repr(transparent)]
#[derive(Clone, Copy, Default)]
pub struct Buffer(pub(crate) sys::GirBuffer);

// SAFETY: the mapping is reached only through unsafe calls, whose callers vouch for its access
unsafe impl Send for Buffer {}
// SAFETY: as for Send
unsafe impl Sync for Buffer {}

impl Buffer {
    /// # Safety
    ///
    /// `raw` must be a buffer the driver gave, or one made the driver's way, such as
    /// [`vulkan::wrap_buffer`](crate::vulkan::wrap_buffer).
    pub const unsafe fn from_raw(raw: sys::GirBuffer) -> Self {
        Self(raw)
    }

    pub const fn as_raw(&self) -> &sys::GirBuffer {
        &self.0
    }

    /// The driver's handle, a `VkBuffer` under Vulkan.
    pub const fn handle(&self) -> u64 {
        self.0.external.handle
    }

    /// Where the range starts within the driver's buffer.
    pub const fn offset(&self) -> u64 {
        self.0.offset
    }

    pub const fn size(&self) -> u64 {
        self.0.size
    }

    /// Where the range starts in host memory, `offset` already applied, or `None` when it is not host
    /// visible or was wrapped from outside.
    pub fn mapped_ptr(&self) -> Option<NonNull<u8>> {
        NonNull::new(self.0.mapped.cast::<u8>())
    }

    /// The host bytes `offset..offset + len` within the range.
    fn host_range(&self, offset: u64, len: usize) -> Result<NonNull<u8>> {
        let mapped = self.mapped_ptr().ok_or(Error::NotMapped)?;
        let end = offset.checked_add(len as u64).ok_or(Error::OutOfBounds)?;
        if end > self.size() {
            return Err(Error::OutOfBounds);
        }

        // SAFETY: offset is within the range, which the mapping covers
        Ok(unsafe { mapped.add(offset as usize) })
    }

    /// Copies the bytes of `data`, padding included, to `offset` within the range.
    ///
    /// # Safety
    ///
    /// The memory must be live: not freed, and its allocator's frame, context and driver not gone. No
    /// other thread may access the same bytes during the call.
    pub unsafe fn write<T: Copy>(&self, offset: u64, data: &[T]) -> Result<()> {
        let len = size_of_val(data);
        let target = self.host_range(offset, len)?;
        // SAFETY: the caller vouches for the mapping, the range is within it, and data is not in it
        unsafe { core::ptr::copy_nonoverlapping(data.as_ptr().cast::<u8>(), target.as_ptr(), len) };

        Ok(())
    }

    /// Copies bytes from `offset` within the range into `out`.
    ///
    /// # Safety
    ///
    /// As [`Buffer::write`].
    pub unsafe fn read(&self, offset: u64, out: &mut [u8]) -> Result<()> {
        let source = self.host_range(offset, out.len())?;
        // SAFETY: the caller vouches for the mapping, the range is within it, and out is not in it
        unsafe { core::ptr::copy_nonoverlapping(source.as_ptr(), out.as_mut_ptr(), out.len()) };

        Ok(())
    }

    /// A part of this range, where a `size` of [`WHOLE_SIZE`] runs to its end.
    ///
    /// # Panics
    ///
    /// When the part does not fit in this range.
    pub fn slice(&self, offset: u64, size: u64) -> Self {
        assert!(
            offset <= self.size(),
            "slice offset {offset} is past the buffer's {} bytes",
            self.size()
        );
        let size = if size == WHOLE_SIZE { self.size() - offset } else { size };
        assert!(
            size <= self.size() - offset,
            "slice of {size} bytes at {offset} overruns the buffer's {}",
            self.size()
        );
        let mut raw = self.0;
        raw.offset += offset;
        raw.size = size;
        if !raw.mapped.is_null() {
            raw.mapped = raw.mapped.cast::<u8>().wrapping_add(offset as usize).cast();
        }

        Self(raw)
    }
}

impl PartialEq for Buffer {
    fn eq(&self, other: &Self) -> bool {
        self.0.external.handle == other.0.external.handle
            && self.0.external.driver_data == other.0.external.driver_data
            && self.0.offset == other.0.offset
            && self.0.size == other.0.size
    }
}

impl Eq for Buffer {}

impl core::hash::Hash for Buffer {
    fn hash<H: core::hash::Hasher>(&self, state: &mut H) {
        (
            self.0.external.handle,
            self.0.external.driver_data,
            self.0.offset,
            self.0.size,
        )
            .hash(state);
    }
}

impl fmt::Debug for Buffer {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("Buffer")
            .field("handle", &format_args!("{:#x}", self.handle()))
            .field("offset", &self.offset())
            .field("size", &self.size())
            .field("mapped", &self.0.mapped)
            .finish()
    }
}

/// An image, or a range of one, as the driver hands it out. Copy it freely.
#[repr(transparent)]
#[derive(Clone, Copy, Default)]
pub struct Image(pub(crate) sys::GirImage);

impl Image {
    /// # Safety
    ///
    /// `raw` must be an image the driver gave, or one made the driver's way, such as
    /// [`vulkan::wrap_image`](crate::vulkan::wrap_image).
    pub const unsafe fn from_raw(raw: sys::GirImage) -> Self {
        Self(raw)
    }

    pub const fn as_raw(&self) -> &sys::GirImage {
        &self.0
    }

    /// The driver's handle, a `VkImage` under Vulkan.
    pub const fn handle(&self) -> u64 {
        self.0.external.handle
    }

    /// The driver's default view, a `VkImageView` under Vulkan, or 0.
    pub const fn view(&self) -> u64 {
        self.0.external.view
    }

    pub const fn extent(&self) -> Extent3D {
        Extent3D::new(self.0.extent.width, self.0.extent.height, self.0.extent.depth)
    }

    pub const fn format(&self) -> Format {
        Format(self.0.format)
    }

    pub const fn samples(&self) -> Samples {
        Samples(self.0.samples)
    }

    pub const fn image_type(&self) -> ImageType {
        ImageType(self.0.image_type)
    }

    pub const fn view_type(&self) -> ImageViewType {
        ImageViewType(self.0.view_type)
    }

    pub const fn usage(&self) -> ImageUsage {
        ImageUsage::from_bits_retain(self.0.usage as u32)
    }

    pub const fn base_level(&self) -> u32 {
        self.0.base_level
    }

    pub const fn level_count(&self) -> u32 {
        self.0.level_count
    }

    pub const fn base_layer(&self) -> u32 {
        self.0.base_layer
    }

    pub const fn layer_count(&self) -> u32 {
        self.0.layer_count
    }

    /// Made with concurrent sharing, so it moves between queue families without ownership transfers.
    pub const fn is_concurrent(&self) -> bool {
        self.0.is_concurrent
    }
}

impl PartialEq for Image {
    fn eq(&self, other: &Self) -> bool {
        let (a, b) = (&self.0, &other.0);
        a.external.handle == b.external.handle
            && a.external.view == b.external.view
            && a.external.driver_data == b.external.driver_data
            && a.base_level == b.base_level
            && a.level_count == b.level_count
            && a.base_layer == b.base_layer
            && a.layer_count == b.layer_count
            && a.format == b.format
            && a.view_type == b.view_type
    }
}

impl Eq for Image {}

impl core::hash::Hash for Image {
    fn hash<H: core::hash::Hasher>(&self, state: &mut H) {
        let raw = &self.0;
        (
            raw.external.handle,
            raw.external.view,
            raw.base_level,
            raw.base_layer,
            raw.format,
        )
            .hash(state);
    }
}

impl fmt::Debug for Image {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("Image")
            .field("handle", &format_args!("{:#x}", self.handle()))
            .field("extent", &self.extent())
            .field("format", &self.format())
            .field("levels", &(self.base_level()..self.base_level() + self.level_count()))
            .field("layers", &(self.base_layer()..self.base_layer() + self.layer_count()))
            .finish()
    }
}

/// An image with the range and format a recorder resolved for a handle.
#[repr(transparent)]
#[derive(Clone, Copy, Default)]
pub struct ImageView(pub(crate) sys::GirImageView);

impl ImageView {
    pub const fn as_raw(&self) -> &sys::GirImageView {
        &self.0
    }

    pub const fn image(&self) -> Image {
        Image(self.0.image)
    }

    /// Absolute within the image, not relative to its own base level and layer.
    pub const fn range(&self) -> Subresource {
        let range = &self.0.range;

        Subresource::new(range.base_level, range.level_count, range.base_layer, range.layer_count)
    }

    pub const fn format(&self) -> Format {
        Format(self.0.format)
    }

    pub const fn view_type(&self) -> ImageViewType {
        ImageViewType(self.0.view_type)
    }
}

impl fmt::Debug for ImageView {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("ImageView")
            .field("image", &self.image())
            .field("range", &self.range())
            .field("format", &self.format())
            .field("view_type", &self.view_type())
            .finish()
    }
}

/// A swapchain the driver imported.
#[repr(transparent)]
#[derive(Clone, Copy, Default)]
pub struct Swapchain(pub(crate) sys::GirExternalSwapchain);

impl Swapchain {
    pub const fn as_raw(&self) -> &sys::GirExternalSwapchain {
        &self.0
    }

    /// The driver's handle, a `VkSwapchainKHR` under Vulkan.
    pub const fn handle(&self) -> u64 {
        self.0.handle
    }
}

impl fmt::Debug for Swapchain {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "Swapchain({:#x})", self.handle())
    }
}

/// A sampler handle the application owns, a `VkSampler` under Vulkan and a `WGPUSampler` under WebGPU.
#[repr(transparent)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct Sampler(pub u64);

assert_layout!(Sampler, sys::GirExternalSampler);

/// A texel buffer view the application owns, a `VkBufferView` under Vulkan.
#[repr(transparent)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct BufferView(pub u64);

assert_layout!(BufferView, sys::GirExternalBufferView);

/// What to make a buffer as. gir copies the name.
#[derive(Debug, Clone, Copy, Default)]
pub struct BufferInfo<'a> {
    pub size: u64,
    pub usage: BufferUsage,
    pub location: MemoryLocation,
    pub alignment: u64,
    pub name: Option<&'a str>,
}

impl BufferInfo<'_> {
    /// The C info, naming `name`, which must outlive its use.
    pub(crate) fn to_raw(self, name: *const core::ffi::c_char) -> sys::GirBufferInfo {
        sys::GirBufferInfo {
            size: self.size,
            usage: self.usage.bits() as sys::GirBufferUsage,
            location: self.location.0,
            alignment: self.alignment,
            name,
        }
    }
}

/// What to make an image as. gir copies the name and view formats.
#[derive(Debug, Clone, Copy)]
pub struct ImageInfo<'a> {
    pub extent: Extent3D,
    pub format: Format,
    pub usage: ImageUsage,
    pub image_type: ImageType,
    pub view_type: ImageViewType,
    pub flags: ImageFlags,
    pub mip_levels: u32,
    pub array_layers: u32,
    pub samples: Samples,
    pub location: MemoryLocation,
    /// Formats views may take besides `format`, with [`ImageFlags::MUTABLE_FORMAT`].
    pub view_formats: &'a [Format],
    pub is_concurrent: bool,
    pub name: Option<&'a str>,
}

impl Default for ImageInfo<'_> {
    /// One 2D level and layer at one sample.
    fn default() -> Self {
        Self {
            extent: Extent3D::new(0, 0, 1),
            format: Format::UNDEFINED,
            usage: ImageUsage::empty(),
            image_type: ImageType::TYPE_2D,
            view_type: ImageViewType::AUTO,
            flags: ImageFlags::empty(),
            mip_levels: 1,
            array_layers: 1,
            samples: Samples::TYPE_1,
            location: MemoryLocation::UNKNOWN,
            view_formats: &[],
            is_concurrent: false,
            name: None,
        }
    }
}

impl<'a> ImageInfo<'a> {
    /// # Safety
    ///
    /// The name and view formats of `info` must live and stay unchanged for `'a`.
    pub(crate) unsafe fn from_raw(info: &sys::GirImageInfo) -> Self {
        let view_formats = if info.view_formats.is_null() {
            &[]
        } else {
            // SAFETY: the caller keeps the formats, and Format is a transparent GirFormat
            unsafe { core::slice::from_raw_parts(info.view_formats.cast(), info.view_formats_len as usize) }
        };
        let name = if info.name.is_null() {
            None
        } else {
            // SAFETY: the caller keeps the name, which gir terminates
            unsafe { core::ffi::CStr::from_ptr(info.name) }.to_str().ok()
        };

        Self {
            extent: Extent3D::new(info.extent.width, info.extent.height, info.extent.depth),
            format: Format(info.format),
            usage: ImageUsage::from_bits_retain(info.usage as u32),
            image_type: ImageType(info.image_type),
            view_type: ImageViewType(info.view_type),
            flags: ImageFlags::from_bits_retain(info.flags as u32),
            mip_levels: info.mip_levels,
            array_layers: info.array_layers,
            samples: Samples(info.samples),
            location: MemoryLocation(info.location),
            view_formats,
            is_concurrent: info.is_concurrent,
            name,
        }
    }

    /// The C info, naming `name`, which must outlive its use, and which borrows `view_formats`.
    pub(crate) fn to_raw(self, name: *const core::ffi::c_char) -> sys::GirImageInfo {
        sys::GirImageInfo {
            extent: sys::GirExtent3D {
                width: self.extent.width,
                height: self.extent.height,
                depth: self.extent.depth,
            },
            format: self.format.0,
            usage: self.usage.bits() as sys::GirImageUsage,
            image_type: self.image_type.0,
            view_type: self.view_type.0,
            flags: self.flags.bits() as sys::GirImageFlags,
            mip_levels: self.mip_levels,
            array_layers: self.array_layers,
            samples: self.samples.0,
            location: self.location.0,
            view_formats_len: self.view_formats.len() as u32,
            // Format is a transparent GirFormat
            view_formats: self.view_formats.as_ptr().cast(),
            is_concurrent: self.is_concurrent,
            name,
        }
    }
}

assert_layout!(Format, sys::GirFormat);
