//! Allocators: persistent memory that lives until freed, and frame memory that lives until the frame's
//! work is done.

use core::fmt;
use core::marker::PhantomData;

use gir_sys as sys;

use crate::{Buffer, BufferInfo, BufferUsage, Driver, Error, Image, ImageInfo, MemoryLocation, Result, with_opt_cstr};

/// Hands out buffers and images. Copy it freely, and to other threads, as gir's allocation calls are
/// thread-safe.
///
/// Memory from [`Allocator::persistent`] lives until [`Allocator::free_buffer`] or
/// [`Allocator::free_image`], which defer the free until the work submitted and the frames begun so far
/// are done, so a buffer may be freed right after the submit that uses it. Memory from
/// [`Module::frame_allocator`](crate::Module::frame_allocator) lives until the frame's work is done, and
/// freeing it does nothing. Host-visible memory comes mapped, see [`Buffer::mapped_ptr`].
///
/// Buffers and images are imported into a frame as any other, so imports stay explicit.
#[derive(Clone, Copy)]
pub struct Allocator<'a> {
    raw: sys::GirAllocator,
    // the driver, or the frame, that the allocator allocates from
    _borrow: PhantomData<&'a ()>,
}

// SAFETY: gir's allocation and free calls are thread-safe, and the borrow keeps their target alive
unsafe impl Send for Allocator<'_> {}
// SAFETY: as for Send, and every call takes the allocator by shared reference
unsafe impl Sync for Allocator<'_> {}

impl<'a> Allocator<'a> {
    /// Persistent memory, freed by [`Allocator::free_buffer`] and [`Allocator::free_image`], or
    /// when the driver goes.
    pub fn persistent(driver: &'a Driver) -> Self {
        // SAFETY: the driver is live and in place for 'a
        let raw = unsafe { sys::gir_persistent_allocator(driver.as_raw()) };

        Self {
            raw,
            _borrow: PhantomData,
        }
    }

    /// # Safety
    ///
    /// What `raw` allocates from must stay valid for `'a`: its driver, and its context's frame if it
    /// has a context.
    pub(crate) unsafe fn from_raw(raw: sys::GirAllocator) -> Self {
        Self {
            raw,
            _borrow: PhantomData,
        }
    }

    pub fn as_raw(&self) -> &sys::GirAllocator {
        &self.raw
    }

    /// Whether this allocates from a context's frame rather than persistent memory.
    pub fn is_frame(&self) -> bool {
        !self.raw.context.is_null()
    }

    /// Host-visible memory comes mapped.
    pub fn allocate_buffer(&self, info: &BufferInfo<'_>) -> Result<Buffer> {
        let mut buffer = sys::GirBuffer::default();
        let result = with_opt_cstr(info.name, |name| {
            let info = info.to_raw(name);
            // SAFETY: the allocator's target is live for 'a, and the info and name live through the call
            unsafe { sys::gir_allocate_buffer(&self.raw, &info, &mut buffer) }
        });
        Error::check(result)?;

        Ok(Buffer(buffer))
    }

    pub fn allocate_image(&self, info: &ImageInfo<'_>) -> Result<Image> {
        let mut image = sys::GirImage::default();
        let result = with_opt_cstr(info.name, |name| {
            let info = info.to_raw(name);
            // SAFETY: the allocator's target is live for 'a, and the info, name and view formats live
            // through the call
            unsafe { sys::gir_allocate_image(&self.raw, &info, &mut image) }
        });
        Error::check(result)?;

        Ok(Image(image))
    }

    /// A `CPU_TO_GPU` buffer for `usage` holding the bytes of `data`, padding included. Empty `data`
    /// still makes a buffer, one byte long, so there is always something to bind.
    pub fn upload<T: Copy>(&self, usage: BufferUsage, data: &[T]) -> Result<Buffer> {
        let len = size_of_val(data);
        let buffer = self.allocate_buffer(&BufferInfo {
            size: (len as u64).max(1),
            usage,
            location: MemoryLocation::CPU_TO_GPU,
            ..Default::default()
        })?;
        let Some(mapped) = buffer.mapped_ptr() else {
            self.free_buffer(buffer);

            return Err(Error::NotMapped);
        };

        // SAFETY: the buffer is fresh, so nothing else reaches its len bytes, and they are not data's
        unsafe { core::ptr::copy_nonoverlapping(data.as_ptr().cast::<u8>(), mapped.as_ptr(), len) };

        Ok(buffer)
    }

    /// Persistent: freed once the work submitted so far and the frames begun so far are done. Frame: does
    /// nothing. The buffer and its copies are void after either.
    pub fn free_buffer(&self, buffer: Buffer) {
        // SAFETY: the allocator's target is live for 'a, and gir defers the free past the device's use
        unsafe { sys::gir_free_buffer(&self.raw, &buffer.0) };
    }

    /// As [`Allocator::free_buffer`].
    pub fn free_image(&self, image: Image) {
        // SAFETY: the allocator's target is live for 'a, and gir defers the free past the device's use
        unsafe { sys::gir_free_image(&self.raw, &image.0) };
    }
}

impl fmt::Debug for Allocator<'_> {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("Allocator")
            .field("driver", &self.raw.driver)
            .field("context", &self.raw.context)
            .finish()
    }
}
