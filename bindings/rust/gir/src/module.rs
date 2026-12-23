//! Modules record a frame, and a pass borrows its module until it ends.

use core::cell::Cell;
use core::ffi::c_void;
use core::fmt;
use core::marker::PhantomData;
use core::ptr::NonNull;
use std::rc::Rc;

use gir_sys as sys;

use crate::recorder::{Callback, PanicSlot, trampoline};
use crate::{
    Access, Allocator, Attachments, BlendPreset, BufferCopy, BufferImageCopy, BufferInfo, BufferView, ClearValue,
    ColorBlendState, Context, DepthState, Domain, Driver, DynamicState, Error, Extent2D, Filter, Format, ImageCopy,
    ImageInfo, ImageViewType, IndexType, PassIds, PipelineId, PrimitiveTopology, RasterizationState, Recorder,
    Rect2DSpec, Result, Sampler, Samples, SpecValue, StencilState, Submitted, Subresource, Swapchain, SyncPoint,
    ValueId, Viewport, with_cstr, with_opt_cstr,
};

/// Calls a module function on a module that is live for the borrow, and gir copies what it reads.
macro_rules! module_call {
    ($f:ident($($arg:expr),* $(,)?)) => {
        // SAFETY: the module is live for the borrow, and every argument is a live value or pointer
        unsafe { sys::$f($($arg),*) }
    };
}

/// A pointer to a binding type as the gir-sys type it mirrors, which `assert_layout!` checks.
fn mirror<T, C>(value: &T) -> *const C {
    (value as *const T).cast()
}

fn domain(domain: Domain) -> sys::GirDomainFlag {
    domain.bits() as sys::GirDomainFlag
}

/// Runs `f` with the C form of `attachments`, on the stack when there are few.
fn with_accesses<R>(attachments: &[(ValueId, Access)], f: impl FnOnce(*const sys::GirResourceAccess, u32) -> R) -> R {
    const INLINE: usize = 16;
    let convert = |&(id, access): &(ValueId, Access)| sys::GirResourceAccess {
        resource: id.0,
        access: access.bits(),
    };
    if attachments.len() <= INLINE {
        let mut inline = [sys::GirResourceAccess::default(); INLINE];
        for (slot, attachment) in inline.iter_mut().zip(attachments) {
            *slot = convert(attachment);
        }

        return f(inline.as_ptr(), attachments.len() as u32);
    }

    let heap: Vec<_> = attachments.iter().map(convert).collect();

    f(heap.as_ptr(), heap.len() as u32)
}

enum Owner<'c> {
    Context(&'c mut Context),
    Standalone,
}

/// A frame being recorded.
///
/// From [`Context::begin`] it borrows the context and ends with [`Module::submit`]. From
/// [`Module::new`] it stands alone, and runs through [`Module::compile`] and [`Program::execute`].
///
/// Recording errors (a stale id, a use after export, a call in the wrong place) print to stderr,
/// drop the call or the whole pass, and count in [`ContextStats::record_errors`](crate::ContextStats).
pub struct Module<'c> {
    raw: NonNull<sys::GirModule>,
    owner: Owner<'c>,
    // boxed record closures, at addresses gir holds until the frame runs
    callbacks: Vec<NonNull<Callback<'c>>>,
    // what the last opened pass declared, which its end gives back
    pass_ids: Vec<ValueId>,
    panic: Rc<PanicSlot>,
    _callbacks: PhantomData<Box<Callback<'c>>>,
}

impl<'c> Module<'c> {
    /// # Safety
    ///
    /// `raw` must be the module `context` reuses, fresh from `gir_begin`.
    pub(crate) unsafe fn for_context(raw: NonNull<sys::GirModule>, context: &'c mut Context) -> Self {
        Self {
            raw,
            owner: Owner::Context(context),
            callbacks: Vec::new(),
            pass_ids: Vec::new(),
            panic: Rc::default(),
            _callbacks: PhantomData,
        }
    }

    /// A module of its own, freed on drop, for [`Module::compile`] and [`Program::execute`].
    pub fn new() -> Self {
        // SAFETY: no preconditions
        let raw = unsafe { sys::gir_module_new() };

        Self {
            raw: NonNull::new(raw).expect("gir_module_new failed to allocate"),
            owner: Owner::Standalone,
            callbacks: Vec::new(),
            pass_ids: Vec::new(),
            panic: Rc::default(),
            _callbacks: PhantomData,
        }
    }

    pub fn as_raw(&self) -> *mut sys::GirModule {
        self.raw.as_ptr()
    }

    fn raw(&self) -> *mut sys::GirModule {
        self.raw.as_ptr()
    }

    pub(crate) fn push_callback(&mut self, f: impl FnMut(&mut Recorder<'_>) + 'c) {
        let callback = Box::new(Callback {
            f: Box::new(f),
            panic: self.panic.clone(),
        });
        let callback = NonNull::from(Box::leak(callback));
        self.callbacks.push(callback);
        let user = callback.as_ptr().cast::<c_void>();
        module_call!(gir_record(self.raw(), Some(trampoline), user, 0));
    }

    /// Resumes a callback's panic, then turns the result into a [`Submitted`].
    fn finish(&self, result: sys::GirResult, sync_point: sys::GirSyncPoint) -> Result<Submitted> {
        let panic = self.panic.borrow_mut().take();
        if let Some(payload) = panic {
            std::panic::resume_unwind(payload);
        }

        Error::check(result)?;

        Ok(Submitted {
            sync_point: SyncPoint::from_raw(sync_point),
            suboptimal: result == sys::GIR_SUBOPTIMAL,
        })
    }

    /// Compiles, or reuses the plan for the frame's shape, and runs the frame.
    ///
    /// Record callbacks run inside this call, and a callback's panic resumes once gir returns. A frame
    /// that fails to compile runs nothing and returns [`Error::InvalidProgram`], as does a module
    /// from [`Module::new`]. A frame whose work went out keeps its point in
    /// [`Context::last_sync_point`], even when this fails, such as with [`Error::OutOfDate`] from a present.
    pub fn submit(mut self) -> Result<Submitted> {
        let Owner::Context(context) = &mut self.owner else {
            return Err(Error::InvalidProgram);
        };

        let mut sync_point = sys::GirSyncPoint::default();
        let result = {
            let _busy = context.driver().enter();
            // SAFETY: the context is live, and the callbacks stay boxed until self drops after this
            unsafe { sys::gir_submit(context.as_raw(), &mut sync_point) }
        };
        context.note_sync_point(SyncPoint::from_raw(sync_point));

        self.finish(result, sync_point)
    }

    /// Compiles the module against the driver's pipelines. Fails on cycles or descriptors that do
    /// not fit the pipelines.
    pub fn compile(&self, driver: &Driver) -> Result<Program> {
        driver.idle();
        // SAFETY: the module is live, and the program keeps the driver whose pipelines it reads
        let raw = unsafe { sys::gir_module_compile(self.raw(), driver.pipelines()) };
        let raw = NonNull::new(raw).ok_or(Error::InvalidProgram)?;

        Ok(Program {
            raw,
            driver: driver.clone(),
            last_sync_point: Cell::new(None),
        })
    }

    /// Graph-owned device scratch. Host-visible locations are refused, as they come from an [`Allocator`].
    pub fn transient_buffer(&mut self, info: &BufferInfo<'_>) -> ValueId {
        let module = self.raw();
        with_opt_cstr(info.name, |name| {
            let info = info.to_raw(name);

            ValueId(module_call!(gir_transient_buffer(module, &info)))
        })
    }

    /// The frame's allocator: memory that lives until the frame's work is done, and comes mapped where
    /// host visible. The allocator borrows the module, so it cannot outlive the frame.
    ///
    /// # Panics
    ///
    /// For a module from [`Module::new`], which has no frame.
    pub fn frame_allocator(&self) -> Allocator<'_> {
        let Owner::Context(context) = &self.owner else {
            panic!("gir: a module from Module::new has no frame to allocate from");
        };

        // SAFETY: the context is live, and its frame runs until the submit, which takes the module this borrows
        unsafe { Allocator::from_raw(sys::gir_frame_allocator(context.as_raw())) }
    }

    pub fn transient_image(&mut self, info: &ImageInfo<'_>) -> ValueId {
        let module = self.raw();
        with_opt_cstr(info.name, |name| {
            let info = info.to_raw(name);

            ValueId(module_call!(gir_transient_image(module, &info)))
        })
    }

    /// `access` is how the buffer was last used. A repeated import returns the same handle, and one
    /// that disagrees is an error.
    pub fn import_buffer(&mut self, buffer: &crate::Buffer, access: Access) -> ValueId {
        ValueId(module_call!(gir_import_buffer(self.raw(), &buffer.0, access.bits())))
    }

    /// `access` is how the image was last used.
    pub fn import_image(&mut self, image: &crate::Image, access: Access) -> ValueId {
        ValueId(module_call!(gir_import_image(self.raw(), &image.0, access.bits())))
    }

    pub fn set_name(&mut self, resource: ValueId, name: &str) -> &mut Self {
        let module = self.raw();
        with_cstr(name, |name| module_call!(gir_set_name(module, resource.0, name)));

        self
    }

    /// A handle to part of an image, usable wherever the image is. A view of a buffer is an error.
    pub fn view(&mut self, image: ValueId, range: &Subresource, format: Format, view_type: ImageViewType) -> ValueId {
        ValueId(module_call!(gir_view(
            self.raw(),
            image.0,
            mirror(range),
            format.0,
            view_type.0
        )))
    }

    pub fn mip(&mut self, image: ValueId, level: u32) -> ValueId {
        ValueId(module_call!(gir_mip(self.raw(), image.0, level)))
    }

    pub fn subrange(
        &mut self, image: ValueId, base_mip: u32, mip_count: u32, base_layer: u32, layer_count: u32,
    ) -> ValueId {
        ValueId(module_call!(gir_subrange(
            self.raw(),
            image.0,
            base_mip,
            mip_count,
            base_layer,
            layer_count
        )))
    }

    /// What the image was made with. Anything but an image is a recording error and gives zeros.
    ///
    /// A view tells its own format, levels and layers and the extent of its first level. An import
    /// tells no flags and may leave its counts [`REMAINING`](crate::REMAINING), a swapchain image
    /// tells no usage. The name and view formats are the module's, so they borrow it.
    pub fn image_info(&self, image: ValueId) -> ImageInfo<'_> {
        let info = module_call!(gir_image_info(self.raw(), image.0));

        // SAFETY: both point into the module, which keeps them until it changes, and the borrow holds it still
        unsafe { ImageInfo::from_raw(&info) }
    }

    /// Fills mips `base_level + 1..base_level + level_count` by blitting each from the one above.
    pub fn generate_mips(&mut self, image: ValueId, base_level: u32, level_count: u32) -> &mut Self {
        module_call!(gir_generate_mips(self.raw(), image.0, base_level, level_count));

        self
    }

    pub fn acquire_next_image(
        &mut self, swapchain: &Swapchain, format: Format, samples: Samples, extent: &Extent2D,
    ) -> ValueId {
        ValueId(module_call!(gir_acquire_next_image(
            self.raw(),
            &swapchain.0,
            format.0,
            samples.0,
            mirror(extent)
        )))
    }

    /// Hands the resource on with `access` on `dst_domain`. Nothing may use it after.
    pub fn export(&mut self, resource: ValueId, access: Access, dst_domain: Domain) -> &mut Self {
        module_call!(gir_export_to(self.raw(), resource.0, access.bits(), domain(dst_domain)));

        self
    }

    pub fn present(&mut self, image: ValueId) -> &mut Self {
        module_call!(gir_present(self.raw(), image.0));

        self
    }

    /// Keeps the work behind the final contents though nothing after the frame sees them.
    pub fn keep(&mut self, resource: ValueId) -> &mut Self {
        module_call!(gir_keep(self.raw(), resource.0));

        self
    }

    /// The frame's work starts after the point. A point the driver never gave fails the submit with
    /// [`Error::Driver`].
    pub fn after(&mut self, sync_point: SyncPoint) -> &mut Self {
        module_call!(gir_after(self.raw(), sync_point.to_raw()));

        self
    }

    pub fn clear(&mut self, image: ValueId, value: &ClearValue) -> &mut Self {
        module_call!(gir_clear(self.raw(), image.0, mirror(value)));

        self
    }

    pub fn blit(&mut self, src: ValueId, dst: ValueId, filter: Filter) -> &mut Self {
        module_call!(gir_blit(self.raw(), src.0, dst.0, filter.0));

        self
    }

    pub fn copy_buffer_to_image(&mut self, buffer: ValueId, image: ValueId) -> &mut Self {
        module_call!(gir_copy_buffer_to_image(self.raw(), buffer.0, image.0));

        self
    }

    pub fn copy_buffer_to_image_region(
        &mut self, buffer: ValueId, image: ValueId, region: &BufferImageCopy,
    ) -> &mut Self {
        module_call!(gir_copy_buffer_to_image_region(
            self.raw(),
            buffer.0,
            image.0,
            mirror(region)
        ));

        self
    }

    pub fn copy_image_to_buffer(&mut self, image: ValueId, buffer: ValueId) -> &mut Self {
        module_call!(gir_copy_image_to_buffer(self.raw(), image.0, buffer.0));

        self
    }

    pub fn copy_image_to_buffer_region(
        &mut self, image: ValueId, buffer: ValueId, region: &BufferImageCopy,
    ) -> &mut Self {
        module_call!(gir_copy_image_to_buffer_region(
            self.raw(),
            image.0,
            buffer.0,
            mirror(region)
        ));

        self
    }

    /// Copies all of `src` to the start of `dst`.
    pub fn copy_buffer(&mut self, src: ValueId, dst: ValueId) -> &mut Self {
        module_call!(gir_copy_buffer(self.raw(), src.0, dst.0, core::ptr::null()));

        self
    }

    pub fn copy_buffer_region(&mut self, src: ValueId, dst: ValueId, region: &BufferCopy) -> &mut Self {
        module_call!(gir_copy_buffer(self.raw(), src.0, dst.0, mirror(region)));

        self
    }

    /// A `size` of [`WHOLE_SIZE`](crate::WHOLE_SIZE) fills from `offset` to the end.
    pub fn fill_buffer(&mut self, buffer: ValueId, data: u32, offset: u64, size: u64) -> &mut Self {
        module_call!(gir_fill_buffer(self.raw(), buffer.0, data, offset, size));

        self
    }

    /// Writes the bytes of `data`, padding included, at `offset`. gir copies them.
    pub fn update_buffer<T: Copy>(&mut self, buffer: ValueId, offset: u64, data: &[T]) -> &mut Self {
        module_call!(gir_update_buffer(
            self.raw(),
            buffer.0,
            size_of_val(data),
            data.as_ptr().cast(),
            offset
        ));

        self
    }

    pub fn copy_image(&mut self, src: ValueId, dst: ValueId) -> &mut Self {
        module_call!(gir_copy_image(self.raw(), src.0, dst.0));

        self
    }

    pub fn copy_image_region(&mut self, src: ValueId, dst: ValueId, region: &ImageCopy) -> &mut Self {
        module_call!(gir_copy_image_region(self.raw(), src.0, dst.0, mirror(region)));

        self
    }

    pub fn resolve(&mut self, src: ValueId, dst: ValueId) -> &mut Self {
        module_call!(gir_resolve(self.raw(), src.0, dst.0));

        self
    }

    pub fn resolve_region(&mut self, src: ValueId, dst: ValueId, region: &ImageCopy) -> &mut Self {
        module_call!(gir_resolve_region(self.raw(), src.0, dst.0, mirror(region)));

        self
    }

    /// Moves the copy, fill or update just recorded to `domain`'s queue.
    pub fn with_domain(&mut self, domain: Domain) -> &mut Self {
        module_call!(gir_with_domain(self.raw(), self::domain(domain)));

        self
    }

    /// Opens a render pass over `attachments`, every resource the pass uses with its access. It
    /// is open until [`RenderPass::end_rendering`], and until then nothing else records on the module.
    pub fn begin_rendering<A: Attachments + ?Sized>(&mut self, attachments: &A) -> &mut RenderPass<'c, A::Ids> {
        let module = self.raw();
        with_accesses(attachments.as_attachments(), |data, len| {
            module_call!(gir_begin_rendering(module, data, len))
        });

        RenderPass::open(self, attachments.as_attachments())
    }

    /// [`Module::begin_rendering`] with an explicit area, layer count and multiview mask.
    pub fn begin_rendering_area<A: Attachments + ?Sized>(
        &mut self, attachments: &A, render_area: &Extent2D, layer_count: u32, view_mask: u32,
    ) -> &mut RenderPass<'c, A::Ids> {
        let module = self.raw();
        let area = mirror(render_area);
        with_accesses(attachments.as_attachments(), |data, len| {
            module_call!(gir_begin_rendering_area(
                module,
                data,
                len,
                area,
                layer_count,
                view_mask
            ))
        });

        RenderPass::open(self, attachments.as_attachments())
    }

    /// Opens a compute pass over `attachments`, which is open until [`ComputePass::end_compute`].
    pub fn begin_compute<A: Attachments + ?Sized>(&mut self, attachments: &A) -> &mut ComputePass<'c, A::Ids> {
        let module = self.raw();
        with_accesses(attachments.as_attachments(), |data, len| {
            module_call!(gir_begin_compute(module, data, len))
        });

        ComputePass::open(self, attachments.as_attachments())
    }
}

impl Default for Module<'_> {
    fn default() -> Self {
        Self::new()
    }
}

impl Drop for Module<'_> {
    fn drop(&mut self) {
        if let Owner::Standalone = self.owner {
            // SAFETY: the module is ours and nothing runs it after this
            unsafe { sys::gir_module_free(self.raw()) };
        }

        // a context's module keeps the pointers, but its next gir_begin resets it before any run
        for callback in self.callbacks.drain(..) {
            // SAFETY: leaked from a Box in push_callback, and no gir call that runs it is in progress
            drop(unsafe { Box::from_raw(callback.as_ptr()) });
        }
    }
}

impl fmt::Debug for Module<'_> {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("Module")
            .field("raw", &self.raw)
            .field("standalone", &matches!(self.owner, Owner::Standalone))
            .field("callbacks", &self.callbacks.len())
            .finish()
    }
}

/// A compiled module. It keeps the driver whose pipelines it reads.
pub struct Program {
    raw: NonNull<sys::GirProgram>,
    driver: Driver,
    last_sync_point: Cell<Option<SyncPoint>>,
}

impl Program {
    pub fn as_raw(&self) -> *mut sys::GirProgram {
        self.raw.as_ptr()
    }

    /// The driver the program was compiled against.
    pub fn driver(&self) -> &Driver {
        &self.driver
    }

    /// The point of the last execute whose work went out, kept when the execute failed after, such
    /// as with [`Error::OutOfDate`] from a present.
    pub fn last_sync_point(&self) -> Option<SyncPoint> {
        self.last_sync_point.get()
    }

    /// Runs the program with `module`'s values through the driver's own ring. Record callbacks run
    /// inside this call, and a callback's panic resumes once gir returns.
    ///
    /// # Safety
    ///
    /// `module` must have the shape the program was compiled from, as gir only checks its instruction
    /// count. `driver` must be the one the program was compiled against.
    pub unsafe fn execute(&self, module: &Module<'_>, driver: &Driver) -> Result<Submitted> {
        let mut sync_point = sys::GirSyncPoint::default();
        let result = {
            let _busy = driver.enter();
            // SAFETY: the caller promises the shape and driver match, and the module's callbacks are live
            unsafe { sys::gir_execute(self.raw.as_ptr(), module.raw(), driver.as_raw(), &mut sync_point) }
        };
        if sync_point.value != 0 {
            self.last_sync_point.set(Some(SyncPoint::from_raw(sync_point)));
        }

        module.finish(result, sync_point)
    }
}

impl Drop for Program {
    fn drop(&mut self) {
        // SAFETY: the program is ours
        unsafe { sys::gir_program_free(self.raw.as_ptr()) };
    }
}

impl fmt::Debug for Program {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("Program").field("raw", &self.raw).finish()
    }
}

/// An open render pass, which is the module seen as one. It has to be ended with
/// [`RenderPass::end_rendering`], and one that is not is a recording error and is dropped.
#[repr(transparent)]
pub struct RenderPass<'c, I> {
    module: Module<'c>,
    _ids: PhantomData<I>,
}

/// An open compute pass, which has to be ended with [`ComputePass::end_compute`].
#[repr(transparent)]
pub struct ComputePass<'c, I> {
    module: Module<'c>,
    _ids: PhantomData<I>,
}

/// The builders both passes have.
macro_rules! pass_methods {
    ($c:lifetime) => {
        fn open<'m>(module: &'m mut Module<$c>, attachments: &[(ValueId, Access)]) -> &'m mut Self {
            module.pass_ids.clear();
            module.pass_ids.extend(attachments.iter().map(|&(id, _)| id));

            // SAFETY: the pass is a transparent Module, borrowed for as long
            unsafe { &mut *core::ptr::from_mut(module).cast() }
        }

        fn raw(&self) -> *mut sys::GirModule {
            self.module.raw()
        }

        /// Names the pass, for debug labels.
        pub fn with_name(&mut self, name: &str) -> &mut Self {
            let module = self.raw();
            with_cstr(name, |name| module_call!(gir_with_name(module, name)));

            self
        }

        pub fn push_constant_bytes(&mut self, offset: u32, data: &[u8]) -> &mut Self {
            module_call!(gir_push_constant_bytes(
                self.raw(),
                offset,
                data.len(),
                data.as_ptr().cast()
            ));

            self
        }

        /// Pushes the bytes of `value`, padding included. gir copies them.
        pub fn push_constants<T: Copy>(&mut self, offset: u32, value: &T) -> &mut Self {
            let value: *const T = value;
            module_call!(gir_push_constant_bytes(
                self.raw(),
                offset,
                size_of::<T>(),
                value.cast()
            ));

            self
        }

        /// Pushes the device address of `buffer`.
        pub fn push_constant_address(&mut self, offset: u32, buffer: ValueId) -> &mut Self {
            module_call!(gir_push_constant_address(self.raw(), offset, buffer.0));

            self
        }

        pub fn specialize(&mut self, id: u32, value: impl Into<SpecValue>) -> &mut Self {
            let value = value.into();
            module_call!(gir_specialize(self.raw(), id, value.as_raw()));

            self
        }

        pub fn bind_image(&mut self, set: u32, binding: u32, image: ValueId) -> &mut Self {
            module_call!(gir_bind_image(self.raw(), set, binding, image.0));

            self
        }

        pub fn bind_image_format(&mut self, set: u32, binding: u32, image: ValueId, view_format: Format) -> &mut Self {
            module_call!(gir_bind_image_format(
                self.raw(),
                set,
                binding,
                image.0,
                view_format.0
            ));

            self
        }

        pub fn bind_texture(&mut self, set: u32, binding: u32, image: ValueId, sampler: Sampler) -> &mut Self {
            module_call!(gir_bind_texture(
                self.raw(),
                set,
                binding,
                image.0,
                mirror(&sampler)
            ));

            self
        }

        pub fn bind_sampler(&mut self, set: u32, binding: u32, sampler: Sampler) -> &mut Self {
            module_call!(gir_bind_sampler(self.raw(), set, binding, mirror(&sampler)));

            self
        }

        pub fn bind_buffer(&mut self, set: u32, binding: u32, buffer: ValueId) -> &mut Self {
            module_call!(gir_bind_buffer(self.raw(), set, binding, buffer.0));

            self
        }

        pub fn bind_buffer_range(
            &mut self, set: u32, binding: u32, buffer: ValueId, offset: u64, range: u64,
        ) -> &mut Self {
            module_call!(gir_bind_buffer_range(
                self.raw(),
                set,
                binding,
                buffer.0,
                offset,
                range
            ));

            self
        }

        pub fn bind_texel_buffer(&mut self, set: u32, binding: u32, buffer: ValueId, view: BufferView) -> &mut Self {
            module_call!(gir_bind_texel_buffer(
                self.raw(),
                set,
                binding,
                buffer.0,
                mirror(&view)
            ));

            self
        }

        /// Records `f`, which gir calls with a [`Recorder`] while it records the frame's commands,
        /// with the pass's pipeline and state bound. `f` may borrow anything that outlives the module.
        pub fn record(&mut self, f: impl FnMut(&mut Recorder<'_>) + $c) -> &mut Self {
            self.module.push_callback(f);

            self
        }
    };
}

impl<'c, I: PassIds> RenderPass<'c, I> {
    pass_methods!('c);

    /// Ends the pass and gives back the ids it was opened with, in the same order:
    /// `let [lit, albedo] = module.begin_rendering(&[..])...end_rendering();`.
    /// See [`Attachments`] for which passes give ids.
    ///
    /// An id never changes. From here on it means the resource as this pass leaves it.
    pub fn end_rendering(&mut self) -> I {
        module_call!(gir_end_rendering(self.raw()));

        I::from_ids(&self.module.pass_ids)
    }

    pub fn bind_graphics_pipeline(&mut self, pipeline: PipelineId) -> &mut Self {
        module_call!(gir_bind_graphics_pipeline(self.raw(), pipeline.0));

        self
    }

    pub fn bind_vertex_buffer(&mut self, binding: u32, buffer: ValueId, offset: u64) -> &mut Self {
        module_call!(gir_bind_vertex_buffer(self.raw(), binding, buffer.0, offset));

        self
    }

    /// # Panics
    ///
    /// When `buffers` and `offsets` differ in length.
    pub fn bind_vertex_buffers(&mut self, first_binding: u32, buffers: &[ValueId], offsets: &[u64]) -> &mut Self {
        assert_eq!(buffers.len(), offsets.len(), "one offset per vertex buffer");
        // ValueId is a transparent GirValueId
        let ids = buffers.as_ptr().cast();
        module_call!(gir_bind_vertex_buffers(
            self.raw(),
            first_binding,
            buffers.len() as u32,
            ids,
            offsets.as_ptr()
        ));

        self
    }

    pub fn bind_index_buffer(&mut self, buffer: ValueId, index_type: IndexType, offset: u64) -> &mut Self {
        module_call!(gir_bind_index_buffer(self.raw(), buffer.0, index_type.0, offset));

        self
    }

    pub fn set_primitive_topology(&mut self, topology: PrimitiveTopology) -> &mut Self {
        module_call!(gir_set_primitive_topology(self.raw(), topology.0));

        self
    }

    pub fn set_patch_control_points(&mut self, count: u32) -> &mut Self {
        module_call!(gir_set_patch_control_points(self.raw(), count));

        self
    }

    pub fn set_depth(&mut self, depth: &DepthState) -> &mut Self {
        module_call!(gir_set_depth(self.raw(), mirror(depth)));

        self
    }

    pub fn set_stencil(&mut self, stencil: &StencilState) -> &mut Self {
        module_call!(gir_set_stencil(self.raw(), mirror(stencil)));

        self
    }

    pub fn set_rasterization(&mut self, rasterization: &RasterizationState) -> &mut Self {
        module_call!(gir_set_rasterization(self.raw(), mirror(rasterization)));

        self
    }

    pub fn set_dynamic_state(&mut self, dynamic: DynamicState) -> &mut Self {
        module_call!(gir_set_dynamic_state(
            self.raw(),
            dynamic.bits() as sys::GirDynamicState
        ));

        self
    }

    pub fn set_viewport(&mut self, index: u32, viewport: &Viewport) -> &mut Self {
        module_call!(gir_set_viewport(self.raw(), index, mirror(viewport)));

        self
    }

    /// A viewport over `rect` and depth 0 to 1.
    pub fn set_viewport_rect(&mut self, index: u32, rect: &Rect2DSpec) -> &mut Self {
        module_call!(gir_set_viewport_rect(self.raw(), index, mirror(rect)));

        self
    }

    pub fn set_scissor(&mut self, index: u32, rect: &Rect2DSpec) -> &mut Self {
        module_call!(gir_set_scissor(self.raw(), index, mirror(rect)));

        self
    }

    pub fn set_color_blend(&mut self, index: u32, blend: &ColorBlendState) -> &mut Self {
        module_call!(gir_set_color_blend(self.raw(), index, mirror(blend)));

        self
    }

    pub fn set_color_blend_preset(&mut self, index: u32, preset: BlendPreset) -> &mut Self {
        module_call!(gir_set_color_blend_preset(self.raw(), index, preset.0));

        self
    }

    /// Sets the blend of every color attachment.
    pub fn broadcast_color_blend(&mut self, blend: &ColorBlendState) -> &mut Self {
        module_call!(gir_broadcast_color_blend(self.raw(), mirror(blend)));

        self
    }

    pub fn broadcast_color_blend_preset(&mut self, preset: BlendPreset) -> &mut Self {
        module_call!(gir_broadcast_color_blend_preset(self.raw(), preset.0));

        self
    }

    pub fn draw(&mut self, vertex_count: u32, instance_count: u32) -> &mut Self {
        module_call!(gir_draw(self.raw(), vertex_count, instance_count));

        self
    }

    pub fn draw_range(
        &mut self, vertex_count: u32, instance_count: u32, first_vertex: u32, first_instance: u32,
    ) -> &mut Self {
        module_call!(gir_draw_range(
            self.raw(),
            vertex_count,
            instance_count,
            first_vertex,
            first_instance
        ));

        self
    }

    pub fn draw_indexed(&mut self, index_count: u32, instance_count: u32) -> &mut Self {
        module_call!(gir_draw_indexed(self.raw(), index_count, instance_count));

        self
    }

    pub fn draw_indexed_range(
        &mut self, index_count: u32, instance_count: u32, first_index: u32, vertex_offset: i32, first_instance: u32,
    ) -> &mut Self {
        module_call!(gir_draw_indexed_range(
            self.raw(),
            index_count,
            instance_count,
            first_index,
            vertex_offset,
            first_instance
        ));

        self
    }

    /// Commands are [`DRAW_INDIRECT_STRIDE`](crate::DRAW_INDIRECT_STRIDE) bytes when packed.
    pub fn draw_indirect(&mut self, buffer: ValueId, draw_count: u32, offset: u64, stride: u32) -> &mut Self {
        module_call!(gir_draw_indirect(self.raw(), buffer.0, draw_count, offset, stride));

        self
    }

    /// Commands are [`DRAW_INDEXED_INDIRECT_STRIDE`](crate::DRAW_INDEXED_INDIRECT_STRIDE) bytes when packed.
    pub fn draw_indexed_indirect(&mut self, buffer: ValueId, draw_count: u32, offset: u64, stride: u32) -> &mut Self {
        module_call!(gir_draw_indexed_indirect(
            self.raw(),
            buffer.0,
            draw_count,
            offset,
            stride
        ));

        self
    }

    pub fn draw_indirect_count(
        &mut self, buffer: ValueId, offset: u64, count_buffer: ValueId, count_offset: u64, max_draw_count: u32,
        stride: u32,
    ) -> &mut Self {
        module_call!(gir_draw_indirect_count(
            self.raw(),
            buffer.0,
            offset,
            count_buffer.0,
            count_offset,
            max_draw_count,
            stride
        ));

        self
    }

    pub fn draw_indexed_indirect_count(
        &mut self, buffer: ValueId, offset: u64, count_buffer: ValueId, count_offset: u64, max_draw_count: u32,
        stride: u32,
    ) -> &mut Self {
        module_call!(gir_draw_indexed_indirect_count(
            self.raw(),
            buffer.0,
            offset,
            count_buffer.0,
            count_offset,
            max_draw_count,
            stride
        ));

        self
    }

    pub fn draw_mesh_tasks(&mut self, x: u32, y: u32, z: u32) -> &mut Self {
        module_call!(gir_draw_mesh_tasks(self.raw(), x, y, z));

        self
    }

    /// Commands are [`DRAW_MESH_TASKS_INDIRECT_STRIDE`](crate::DRAW_MESH_TASKS_INDIRECT_STRIDE) bytes when packed.
    pub fn draw_mesh_tasks_indirect(
        &mut self, buffer: ValueId, draw_count: u32, offset: u64, stride: u32,
    ) -> &mut Self {
        module_call!(gir_draw_mesh_tasks_indirect(
            self.raw(),
            buffer.0,
            draw_count,
            offset,
            stride
        ));

        self
    }

    pub fn draw_mesh_tasks_indirect_count(
        &mut self, buffer: ValueId, offset: u64, count_buffer: ValueId, count_offset: u64, max_draw_count: u32,
        stride: u32,
    ) -> &mut Self {
        module_call!(gir_draw_mesh_tasks_indirect_count(
            self.raw(),
            buffer.0,
            offset,
            count_buffer.0,
            count_offset,
            max_draw_count,
            stride
        ));

        self
    }
}

impl<'c, I: PassIds> ComputePass<'c, I> {
    pass_methods!('c);

    /// Ends the pass and gives back the ids it was opened with, in the same order:
    /// `let [depth, hiz] = module.begin_compute(&[..])...end_compute();`.
    /// See [`Attachments`] for which passes give ids.
    ///
    /// An id never changes. From here on it means the resource as this pass leaves it.
    pub fn end_compute(&mut self) -> I {
        module_call!(gir_end_compute(self.raw()));

        I::from_ids(&self.module.pass_ids)
    }

    pub fn bind_compute_pipeline(&mut self, pipeline: PipelineId) -> &mut Self {
        module_call!(gir_bind_compute_pipeline(self.raw(), pipeline.0));

        self
    }

    /// Runs the pass on `domain`'s queue.
    pub fn with_domain(&mut self, domain: Domain) -> &mut Self {
        module_call!(gir_with_domain(self.raw(), self::domain(domain)));

        self
    }

    pub fn dispatch(&mut self, groups_x: u32, groups_y: u32, groups_z: u32) -> &mut Self {
        module_call!(gir_dispatch(self.raw(), groups_x, groups_y, groups_z));

        self
    }

    /// Dispatches enough groups of the pipeline's local size to cover the invocations.
    pub fn dispatch_invocations(&mut self, x: u32, y: u32, z: u32) -> &mut Self {
        module_call!(gir_dispatch_invocations(self.raw(), x, y, z));

        self
    }

    /// One invocation per pixel of `image`, scaled per axis.
    pub fn dispatch_invocations_per_pixel(&mut self, image: ValueId, scale: [f32; 3]) -> &mut Self {
        module_call!(gir_dispatch_invocations_per_pixel(self.raw(), image.0, scale.as_ptr()));

        self
    }

    /// One invocation per `element_size` bytes of `buffer`, scaled.
    pub fn dispatch_invocations_per_element(&mut self, buffer: ValueId, element_size: u64, scale: f32) -> &mut Self {
        module_call!(gir_dispatch_invocations_per_element(
            self.raw(),
            buffer.0,
            element_size,
            scale
        ));

        self
    }

    pub fn dispatch_indirect(&mut self, buffer: ValueId, offset: u64) -> &mut Self {
        module_call!(gir_dispatch_indirect(self.raw(), buffer.0, offset));

        self
    }
}

impl<I> fmt::Debug for RenderPass<'_, I> {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("RenderPass").field("module", &self.module).finish()
    }
}

impl<I> fmt::Debug for ComputePass<'_, I> {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("ComputePass").field("module", &self.module).finish()
    }
}
