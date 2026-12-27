//! gir's WebGPU driver, over the handles of the standard `webgpu.h`.
//!
//! The types and functions of `webgpu.h` are in [`sys`], and the program links an implementation of them,
//! such as wgpu-native. Handles another binding of the same implementation made are cast to these. Devices and textures
//! of the `wgpu` crate are not such handles, and cannot be used here.

use core::cell::Cell;
use core::fmt;
use core::ptr::NonNull;
use std::rc::Rc;

use gir_sys as sys;
use gir_sys::{WGPUBuffer, WGPUDevice, WGPUInstance, WGPUSampler, WGPUSurface, WGPUTexture, WGPUTextureFormat};

use crate::driver::DriverOwner;
use crate::{Buffer, Driver, Error, Extent2D, Format, Image, ImageInfo, ImageUsage, Result, Sampler, Swapchain};

/// The device gir runs on, which the application creates.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub struct WebgpuContextInfo {
    /// Its events are processed whenever the driver waits, begins or submits.
    pub instance: WGPUInstance,
    /// Must be made with every feature programs use, the driver finds out which it has.
    pub device: WGPUDevice,
    /// 0 means 2.
    pub frames_in_flight: u32,
}

/// A surface the application configured and keeps, whose textures gir acquires and presents.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub struct SwapchainInfo {
    /// Configured for the context's device.
    pub surface: WGPUSurface,
    /// What the surface was configured with.
    pub format: Format,
    pub extent: Extent2D,
    pub usage: ImageUsage,
}

/// gir's WebGPU driver over a device the application made. Not thread-safe, as gir is not.
pub struct WebgpuContext {
    raw: NonNull<sys::GirWebgpuContext>,
    // boxed so drivers can point at it while the context lives
    driver: NonNull<sys::GirDriver>,
    busy: Cell<bool>,
}

impl DriverOwner for WebgpuContext {
    fn busy(&self) -> &Cell<bool> {
        &self.busy
    }
}

impl WebgpuContext {
    /// The context holds references of its own to the instance and the device.
    ///
    /// # Safety
    ///
    /// The handles must be valid, and the device one of the instance's.
    pub unsafe fn new(info: &WebgpuContextInfo) -> Result<Rc<Self>> {
        let raw_info = sys::GirWebgpuContextInfo {
            instance: info.instance,
            device: info.device,
            frames_in_flight: info.frames_in_flight,
        };
        let mut raw = core::ptr::null_mut();
        // SAFETY: the caller vouches for the handles, and gir copies the info
        Error::check(unsafe { sys::gir_webgpu_context_new(&raw_info, &mut raw) })?;
        let raw = NonNull::new(raw).ok_or(Error::Driver)?;
        // SAFETY: the context is live, and the driver it returns points into it
        let driver = Box::new(unsafe { sys::gir_webgpu_driver(raw.as_ptr()) });

        Ok(Rc::new(Self {
            raw,
            driver: NonNull::from(Box::leak(driver)),
            busy: Cell::new(false),
        }))
    }

    pub fn as_raw(&self) -> *mut sys::GirWebgpuContext {
        self.raw.as_ptr()
    }

    fn idle(&self) {
        assert!(
            !self.busy.get(),
            "gir: the driver is running a frame, a record callback may only call into gir through its Recorder"
        );
    }

    /// A driver handle that keeps this context alive.
    pub fn driver(self: &Rc<Self>) -> Driver {
        let owner: Rc<dyn DriverOwner> = self.clone();
        // SAFETY: the driver box lives at its address until the context drops, which owner prevents
        unsafe { Driver::new(owner, self.driver) }
    }

    /// Imports a configured surface, for [`Module::acquire_next_image`](crate::Module::acquire_next_image).
    pub fn import_swapchain(&self, info: &SwapchainInfo) -> Result<Swapchain> {
        self.idle();
        let raw_info = sys::GirWebgpuSwapchainInfo {
            surface: info.surface,
            format: info.format.0,
            extent: sys::GirExtent2D {
                width: info.extent.width,
                height: info.extent.height,
            },
            usage: info.usage.bits() as sys::GirImageUsage,
        };
        let mut swapchain = sys::GirExternalSwapchain::default();
        // SAFETY: the context is live, and the info lives through the call
        let result = unsafe { sys::gir_webgpu_import_swapchain(self.raw.as_ptr(), &raw_info, &mut swapchain) };
        Error::check(result)?;

        Ok(Swapchain(swapchain))
    }

    /// Waits for the context's work, then forgets the surface. Comes before the application configures it again,
    /// unconfigures it or releases it.
    pub fn release_swapchain(&self, swapchain: Swapchain) {
        self.idle();
        // SAFETY: the context is live, and gir waits for its work before releasing
        unsafe { sys::gir_webgpu_release_swapchain(self.raw.as_ptr(), &swapchain.0) };
    }

    /// A browser cannot block, so there this only polls, and fails with [`Error::Timeout`] when not done.
    pub fn wait_idle(&self) -> Result<()> {
        self.idle();
        // SAFETY: the context is live and not running a frame
        Error::check(unsafe { sys::gir_webgpu_wait_idle(self.raw.as_ptr()) })
    }
}

impl Drop for WebgpuContext {
    fn drop(&mut self) {
        // SAFETY: no driver handle is left, since each keeps this context alive, and gir waits for the work
        unsafe { sys::gir_webgpu_context_free(self.raw.as_ptr()) };
        // SAFETY: leaked from a Box in new, and nothing points at it any more
        drop(unsafe { Box::from_raw(self.driver.as_ptr()) });
    }
}

impl fmt::Debug for WebgpuContext {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("WebgpuContext").field("raw", &self.raw).finish()
    }
}

/// The WebGPU format of `format`, `WGPUTextureFormat_Undefined` for those WebGPU lacks. The device may still lack the
/// others.
pub fn format(format: Format) -> WGPUTextureFormat {
    // SAFETY: any format value is accepted
    unsafe { sys::gir_webgpu_format(format.0) }
}

/// The gir format that maps to `wgpu_format`.
pub fn wgpu_format_to_gir(wgpu_format: WGPUTextureFormat) -> Option<Format> {
    if wgpu_format == sys::WGPUTextureFormat_Undefined {
        return None;
    }

    (0..sys::GIR_FORMAT_COUNT)
        .map(Format)
        .find(|&value| format(value) == wgpu_format)
}

/// The `WGPUBuffer` of a buffer.
pub fn buffer_handle(buffer: &Buffer) -> WGPUBuffer {
    // SAFETY: reads the handle out of the value
    unsafe { sys::gir_webgpu_buffer_handle(&buffer.0) }
}

/// The `WGPUTexture` of an image.
pub fn image_handle(image: &Image) -> WGPUTexture {
    // SAFETY: reads the handle out of the value
    unsafe { sys::gir_webgpu_image_handle(&image.0) }
}

/// A buffer range over a `WGPUBuffer` the application owns, unmapped, which must stay valid while frames use it.
#[expect(clippy::not_unsafe_ptr_arg_deref, reason = "the handle is stored, not dereferenced")]
pub fn wrap_buffer(buffer: WGPUBuffer, offset: u64, size: u64) -> Buffer {
    // SAFETY: builds a value, nothing is dereferenced
    Buffer(unsafe { sys::gir_webgpu_buffer(buffer, offset, size) })
}

/// An image over a `WGPUTexture` the application owns, described by `info`, which must stay valid while frames use it.
#[expect(clippy::not_unsafe_ptr_arg_deref, reason = "the handle is stored, not dereferenced")]
pub fn wrap_image(texture: WGPUTexture, info: &ImageInfo<'_>) -> Image {
    let raw_info = info.to_raw(core::ptr::null());
    // SAFETY: builds a value from the info, which lives through the call
    Image(unsafe { sys::gir_webgpu_image(texture, &raw_info) })
}

/// A `WGPUSampler` the application owns, which must stay valid while frames use it.
pub fn sampler(sampler: WGPUSampler) -> Sampler {
    Sampler(sampler as usize as u64)
}
