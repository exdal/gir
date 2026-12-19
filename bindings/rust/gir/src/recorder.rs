//! Record callbacks: closures gir calls with a recorder while it records a frame's command lists.

use core::any::Any;
use core::cell::RefCell;
use core::ffi::c_void;
use core::marker::PhantomData;
use core::ptr::NonNull;
use std::panic::{AssertUnwindSafe, catch_unwind};
use std::rc::Rc;

use gir_sys as sys;

use crate::{
    Access, Buffer, BufferCopy, BufferImageCopy, ImageCopy, ImageView, IndexType, Rect2D, Rect2DSpec, Sampler, ValueId,
    Viewport,
};

/// Calls a recorder function on a recorder that is live for the borrow, and gir copies what it reads.
macro_rules! recorder_call {
    ($f:ident($($arg:expr),* $(,)?)) => {
        // SAFETY: the recorder lives for the callback, and every argument is a live value or pointer
        unsafe { sys::$f($($arg),*) }
    };
}

/// The first panic of a frame's callbacks, resumed once gir returns.
pub(crate) type PanicSlot = RefCell<Option<Box<dyn Any + Send>>>;

/// A boxed record closure, at a stable address the module hands gir as `user`.
pub(crate) struct Callback<'c> {
    pub(crate) f: Box<dyn FnMut(&mut Recorder<'_>) + 'c>,
    pub(crate) panic: Rc<PanicSlot>,
}

/// gir's side of a callback: runs the closure, and catches its panic so it never unwinds into C.
pub(crate) unsafe extern "C" fn trampoline(user: *mut c_void, recorder: *mut sys::GirRecorder) {
    // SAFETY: user is the Callback the module boxed, alive until the gir call that runs it returns
    let callback = unsafe { &mut *user.cast::<Callback<'_>>() };
    let Some(raw) = NonNull::new(recorder) else {
        return;
    };

    // the frame is lost after a panic, so later callbacks do not run
    if callback.panic.borrow().is_some() {
        return;
    }

    let mut recorder = Recorder {
        raw,
        _marker: PhantomData,
    };
    if let Err(payload) = catch_unwind(AssertUnwindSafe(|| (callback.f)(&mut recorder))) {
        *callback.panic.borrow_mut() = Some(payload);
    }
}

/// Records commands directly while gir records the frame. Once a call fails the rest do nothing.
///
/// Calls into gir from a callback other than through its recorder panic, since gir is running a frame.
pub struct Recorder<'r> {
    raw: NonNull<sys::GirRecorder>,
    _marker: PhantomData<&'r mut sys::GirRecorder>,
}

impl Recorder<'_> {
    fn raw(&self) -> *mut sys::GirRecorder {
        self.raw.as_ptr()
    }

    /// The driver's frame, for driver-specific code.
    pub fn frame(&self) -> *mut sys::GirDriverFrame {
        recorder_call!(gir_recorder_frame(self.raw()))
    }

    /// The driver's command list, for driver-specific code.
    pub fn command_list(&self) -> sys::GirCommandList {
        recorder_call!(gir_recorder_command_list(self.raw()))
    }

    /// The pass's render area, empty outside rendering.
    pub fn render_area(&self) -> Rect2D {
        let area = recorder_call!(gir_recorder_render_area(self.raw()));

        Rect2D::new(area.x, area.y, area.width, area.height)
    }

    /// The buffer a handle of the module resolved to, if it names one.
    pub fn buffer(&self, id: ValueId) -> Option<Buffer> {
        let mut buffer = sys::GirBuffer::default();

        recorder_call!(gir_recorder_buffer(self.raw(), id.0, &mut buffer)).then_some(Buffer(buffer))
    }

    /// The image view a handle of the module resolved to, and the access the pass holds it with.
    pub fn image(&self, id: ValueId) -> Option<(ImageView, Access)> {
        let mut image = sys::GirImageView::default();
        let mut access = 0;
        let found = recorder_call!(gir_recorder_image(self.raw(), id.0, &mut image, &mut access));

        found.then(|| (ImageView(image), Access::from_bits_retain(access)))
    }

    pub fn set_viewport(&mut self, index: u32, viewport: &Viewport) -> &mut Self {
        let viewport: *const Viewport = viewport;
        recorder_call!(gir_recorder_set_viewport(self.raw(), index, viewport.cast()));

        self
    }

    pub fn set_scissor(&mut self, index: u32, rect: &Rect2DSpec) -> &mut Self {
        let rect: *const Rect2DSpec = rect;
        recorder_call!(gir_recorder_set_scissor(self.raw(), index, rect.cast()));

        self
    }

    pub fn push_constant_bytes(&mut self, offset: u32, data: &[u8]) -> &mut Self {
        let size = u32::try_from(data.len()).expect("push constants fit in u32");
        recorder_call!(gir_recorder_push_constant_bytes(
            self.raw(),
            offset,
            data.as_ptr().cast(),
            size
        ));

        self
    }

    /// Pushes the bytes of `value`, padding included.
    pub fn push_constants<T: Copy>(&mut self, offset: u32, value: &T) -> &mut Self {
        let value: *const T = value;
        recorder_call!(gir_recorder_push_constant_bytes(
            self.raw(),
            offset,
            value.cast(),
            size_of::<T>() as u32
        ));

        self
    }

    pub fn bind_image(&mut self, set: u32, binding: u32, image: &ImageView) -> &mut Self {
        recorder_call!(gir_recorder_bind_image(self.raw(), set, binding, &image.0));

        self
    }

    pub fn bind_texture(&mut self, set: u32, binding: u32, image: &ImageView, sampler: Sampler) -> &mut Self {
        let sampler = sys::GirExternalSampler { handle: sampler.0 };
        recorder_call!(gir_recorder_bind_texture(self.raw(), set, binding, &image.0, &sampler));

        self
    }

    pub fn bind_sampler(&mut self, set: u32, binding: u32, sampler: Sampler) -> &mut Self {
        let sampler = sys::GirExternalSampler { handle: sampler.0 };
        recorder_call!(gir_recorder_bind_sampler(self.raw(), set, binding, &sampler));

        self
    }

    pub fn bind_buffer(&mut self, set: u32, binding: u32, buffer: &Buffer, offset: u64, range: u64) -> &mut Self {
        recorder_call!(gir_recorder_bind_buffer(
            self.raw(),
            set,
            binding,
            &buffer.0,
            offset,
            range
        ));

        self
    }

    pub fn bind_vertex_buffer(&mut self, binding: u32, buffer: &Buffer, offset: u64) -> &mut Self {
        recorder_call!(gir_recorder_bind_vertex_buffer(self.raw(), binding, &buffer.0, offset));

        self
    }

    pub fn bind_index_buffer(&mut self, buffer: &Buffer, index_type: IndexType, offset: u64) -> &mut Self {
        recorder_call!(gir_recorder_bind_index_buffer(
            self.raw(),
            &buffer.0,
            index_type.0,
            offset
        ));

        self
    }

    /// Transfers run only outside rendering.
    pub fn copy_buffer(&mut self, src: &Buffer, dst: &Buffer, region: &BufferCopy) -> &mut Self {
        let region: *const BufferCopy = region;
        recorder_call!(gir_recorder_copy_buffer(self.raw(), &src.0, &dst.0, region.cast()));

        self
    }

    pub fn fill_buffer(&mut self, buffer: &Buffer, data: u32, offset: u64, size: u64) -> &mut Self {
        recorder_call!(gir_recorder_fill_buffer(self.raw(), &buffer.0, data, offset, size));

        self
    }

    /// Writes the bytes of `data`, padding included.
    pub fn update_buffer<T: Copy>(&mut self, buffer: &Buffer, offset: u64, data: &[T]) -> &mut Self {
        let size = u32::try_from(size_of_val(data)).expect("an update fits in u32");
        recorder_call!(gir_recorder_update_buffer(
            self.raw(),
            &buffer.0,
            offset,
            data.as_ptr().cast(),
            size
        ));

        self
    }

    pub fn copy_image(&mut self, src: &ImageView, dst: &ImageView, region: &ImageCopy) -> &mut Self {
        let region: *const ImageCopy = region;
        recorder_call!(gir_recorder_copy_image(self.raw(), &src.0, &dst.0, region.cast()));

        self
    }

    pub fn resolve_image(&mut self, src: &ImageView, dst: &ImageView, region: &ImageCopy) -> &mut Self {
        let region: *const ImageCopy = region;
        recorder_call!(gir_recorder_resolve_image(self.raw(), &src.0, &dst.0, region.cast()));

        self
    }

    pub fn copy_buffer_to_image(&mut self, buffer: &Buffer, image: &ImageView, region: &BufferImageCopy) -> &mut Self {
        let region: *const BufferImageCopy = region;
        recorder_call!(gir_recorder_copy_buffer_to_image(
            self.raw(),
            &buffer.0,
            &image.0,
            region.cast()
        ));

        self
    }

    pub fn copy_image_to_buffer(&mut self, image: &ImageView, buffer: &Buffer, region: &BufferImageCopy) -> &mut Self {
        let region: *const BufferImageCopy = region;
        recorder_call!(gir_recorder_copy_image_to_buffer(
            self.raw(),
            &image.0,
            &buffer.0,
            region.cast()
        ));

        self
    }

    pub fn draw(
        &mut self, vertex_count: u32, instance_count: u32, first_vertex: u32, first_instance: u32,
    ) -> &mut Self {
        recorder_call!(gir_recorder_draw(
            self.raw(),
            vertex_count,
            instance_count,
            first_vertex,
            first_instance
        ));

        self
    }

    pub fn draw_indexed(
        &mut self, index_count: u32, instance_count: u32, first_index: u32, vertex_offset: i32, first_instance: u32,
    ) -> &mut Self {
        recorder_call!(gir_recorder_draw_indexed(
            self.raw(),
            index_count,
            instance_count,
            first_index,
            vertex_offset,
            first_instance
        ));

        self
    }

    pub fn draw_indirect(
        &mut self, is_indexed: bool, buffer: &Buffer, offset: u64, draw_count: u32, stride: u32,
    ) -> &mut Self {
        recorder_call!(gir_recorder_draw_indirect(
            self.raw(),
            is_indexed,
            &buffer.0,
            offset,
            draw_count,
            stride
        ));

        self
    }

    pub fn dispatch(&mut self, groups_x: u32, groups_y: u32, groups_z: u32) -> &mut Self {
        recorder_call!(gir_recorder_dispatch(self.raw(), groups_x, groups_y, groups_z));

        self
    }
}

impl core::fmt::Debug for Recorder<'_> {
    fn fmt(&self, f: &mut core::fmt::Formatter<'_>) -> core::fmt::Result {
        f.debug_struct("Recorder").field("raw", &self.raw).finish()
    }
}
