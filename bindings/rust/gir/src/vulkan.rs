//! gir's Vulkan driver, and conversions between ash and gir types.

use core::cell::Cell;
use core::ffi::{CStr, c_char, c_void};
use core::fmt;
use core::ptr::NonNull;
use std::collections::HashMap;
use std::rc::Rc;

use ash::vk;
use gir_sys as sys;

use crate::driver::DriverOwner;
pub use crate::generated::VulkanFeature;
use crate::{
    Buffer, BufferView, Driver, Error, ExecutionModel, Extent2D, Extent3D, Format, Image, ImageInfo, ImageUsage,
    Offset3D, Rect2D, Result, Sampler, Swapchain,
};

/// A device queue and its family.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub struct Queue {
    pub queue: vk::Queue,
    pub family: u32,
}

impl Queue {
    fn to_raw(queue: Option<Self>) -> sys::GirVulkanQueue {
        let queue = queue.unwrap_or(Self {
            queue: vk::Queue::null(),
            family: 0,
        });

        sys::GirVulkanQueue {
            queue: queue.queue,
            family: queue.family,
        }
    }
}

/// The device gir runs on, which the application creates and keeps alive.
///
/// Needs Vulkan 1.1, and dynamicRendering under [`ExecutionModel::DYNAMIC_RENDERING`]. Optional core
/// features programs use are not checked, so the device must enable them.
#[derive(Clone, Copy)]
pub struct VulkanContextInfo {
    pub instance: vk::Instance,
    pub physical_device: vk::PhysicalDevice,
    pub device: vk::Device,
    /// `ash::Entry::static_fn().get_instance_proc_addr`.
    pub get_instance_proc_addr: vk::PFN_vkGetInstanceProcAddr,
    pub graphics: Queue,
    /// `None` runs compute work on graphics.
    pub compute: Option<Queue>,
    /// `None` runs transfer work on graphics.
    pub transfer: Option<Queue>,
    /// What the device was created with, and so what gir may call.
    pub features: VulkanFeature,
    /// Empty means dynamic rendering with descriptor sets.
    pub execution_model: ExecutionModel,
    /// 0 means 2.
    pub frames_in_flight: u32,
}

impl fmt::Debug for VulkanContextInfo {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("VulkanContextInfo")
            .field("instance", &self.instance)
            .field("physical_device", &self.physical_device)
            .field("device", &self.device)
            .field("graphics", &self.graphics)
            .field("compute", &self.compute)
            .field("transfer", &self.transfer)
            .field("features", &self.features)
            .field("execution_model", &self.execution_model)
            .field("frames_in_flight", &self.frames_in_flight)
            .finish()
    }
}

/// A swapchain the application made and keeps, whose images gir acquires and presents.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub struct SwapchainInfo {
    pub swapchain: vk::SwapchainKHR,
    /// What the swapchain was created with.
    pub format: Format,
    pub extent: Extent2D,
    /// 0 means 1.
    pub layer_count: u32,
    pub usage: ImageUsage,
}

/// Hears of passes as a submit records them, which is where a profiler writes its timestamps.
///
/// Called on the submitting thread, and may not call into gir. A panic aborts the process.
pub trait Profiler {
    /// Before every pass that has a name, outside of rendering. Passes do not nest, and `queue` is the
    /// one `commands` is submitted to.
    fn begin_pass(&self, queue: vk::Queue, commands: vk::CommandBuffer, name: &CStr);

    /// After the pass, outside of rendering too.
    fn end_pass(&self, queue: vk::Queue, commands: vk::CommandBuffer);

    /// After the last pass of a frame, `is_submitted` is false when none of them will run. A frame that
    /// fails inside a pass comes here without its `end_pass`.
    fn end_frame(&self, is_submitted: bool);
}

/// Frees what [`VulkanContext::create`] leaked, which nothing may use after.
fn free_profiler(profiler: Option<NonNull<Box<dyn Profiler>>>) {
    if let Some(profiler) = profiler {
        // SAFETY: it came from a leaked box, and is freed once
        drop(unsafe { Box::from_raw(profiler.as_ptr()) });
    }
}

/// # Safety
///
/// `user` is the profiler of a live context.
unsafe fn profiler_of<'a>(user: *mut c_void) -> &'a dyn Profiler {
    // SAFETY: the context made it from a box that it frees after gir's context
    unsafe { (*user.cast::<Box<dyn Profiler>>()).as_ref() }
}

unsafe extern "C" fn on_begin_pass(
    user: *mut c_void, queue: vk::Queue, commands: vk::CommandBuffer, name: *const c_char,
) {
    // SAFETY: gir calls it with the context's user and a name that lives through the call
    unsafe { profiler_of(user).begin_pass(queue, commands, CStr::from_ptr(name)) };
}

unsafe extern "C" fn on_end_pass(user: *mut c_void, queue: vk::Queue, commands: vk::CommandBuffer) {
    // SAFETY: gir calls it with the context's user
    unsafe { profiler_of(user).end_pass(queue, commands) };
}

unsafe extern "C" fn on_end_frame(user: *mut c_void, is_submitted: bool) {
    // SAFETY: gir calls it with the context's user
    unsafe { profiler_of(user).end_frame(is_submitted) };
}

/// gir's Vulkan driver over a device the application owns. Not thread-safe, as gir is not.
pub struct VulkanContext {
    raw: NonNull<sys::GirVulkanContext>,
    // boxed so drivers can point at it while the context lives
    driver: NonNull<sys::GirDriver>,
    // boxed twice, so gir holds a thin pointer to it
    profiler: Option<NonNull<Box<dyn Profiler>>>,
    busy: Cell<bool>,
    formats: HashMap<vk::Format, Format>,
}

impl DriverOwner for VulkanContext {
    fn busy(&self) -> &Cell<bool> {
        &self.busy
    }
}

impl VulkanContext {
    /// # Safety
    ///
    /// The handles must be valid, the features and queues must be what the device was created with,
    /// and the device must outlive the context and every resource made through it.
    pub unsafe fn new(info: &VulkanContextInfo) -> Result<Rc<Self>> {
        // SAFETY: the caller's promise is the same
        unsafe { Self::create(info, None) }
    }

    /// As [`VulkanContext::new`], with a profiler that lives as long as the context.
    ///
    /// # Safety
    ///
    /// As for [`VulkanContext::new`], and what the profiler records must be valid in the command buffers
    /// it is given.
    pub unsafe fn with_profiler(info: &VulkanContextInfo, profiler: Box<dyn Profiler>) -> Result<Rc<Self>> {
        // SAFETY: the caller's promise is the same
        unsafe { Self::create(info, Some(profiler)) }
    }

    unsafe fn create(info: &VulkanContextInfo, profiler: Option<Box<dyn Profiler>>) -> Result<Rc<Self>> {
        let profiler = profiler.map(|profiler| NonNull::from(Box::leak(Box::new(profiler))));
        let hooks = profiler.map_or_else(sys::GirVulkanProfiler::default, |user| sys::GirVulkanProfiler {
            user: user.as_ptr().cast(),
            begin_pass: Some(on_begin_pass),
            end_pass: Some(on_end_pass),
            end_frame: Some(on_end_frame),
        });
        let raw_info = sys::GirVulkanContextInfo {
            instance: info.instance,
            physical_device: info.physical_device,
            device: info.device,
            get_instance_proc_addr: info.get_instance_proc_addr,
            graphics: Queue::to_raw(Some(info.graphics)),
            compute: Queue::to_raw(info.compute),
            transfer: Queue::to_raw(info.transfer),
            features: info.features.bits() as sys::GirVulkanFeature,
            execution_model: info.execution_model.bits() as sys::GirExecutionModel,
            frames_in_flight: info.frames_in_flight,
            profiler: hooks,
        };
        let mut raw = core::ptr::null_mut();
        // SAFETY: the caller vouches for the handles, and gir copies the info
        let created = Error::check(unsafe { sys::gir_vulkan_context_new(&raw_info, &mut raw) })
            .and_then(|_| NonNull::new(raw).ok_or(Error::Driver));
        let raw = match created {
            Ok(raw) => raw,
            Err(error) => {
                free_profiler(profiler);

                return Err(error);
            },
        };
        // SAFETY: the context is live, and the driver it returns points into it
        let driver = Box::new(unsafe { sys::gir_vulkan_driver(raw.as_ptr()) });

        let mut context = Self {
            raw,
            driver: NonNull::from(Box::leak(driver)),
            profiler,
            busy: Cell::new(false),
            formats: HashMap::new(),
        };
        context.formats = context.reverse_formats();

        Ok(Rc::new(context))
    }

    /// Every gir format the device maps, by its Vulkan format. An exact format wins over a
    /// `D24_PLUS` one that resolved to the same Vulkan format.
    fn reverse_formats(&self) -> HashMap<vk::Format, Format> {
        let mut formats = HashMap::new();
        let mut plus = Vec::new();
        for raw in 0..sys::GIR_FORMAT_COUNT {
            let format = Format(raw);
            let vk_format = self.format(format);
            if vk_format == vk::Format::UNDEFINED {
                continue;
            }

            if format == Format::D24_PLUS || format == Format::D24_PLUS_S8_UINT {
                plus.push((vk_format, format));

                continue;
            }

            formats.entry(vk_format).or_insert(format);
        }

        for (vk_format, format) in plus {
            formats.entry(vk_format).or_insert(format);
        }

        formats
    }

    pub fn as_raw(&self) -> *mut sys::GirVulkanContext {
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

    /// Needs `VK_KHR_swapchain`, and presents from the submitting queue, which must support the surface.
    pub fn import_swapchain(&self, info: &SwapchainInfo) -> Result<Swapchain> {
        self.idle();
        let raw_info = sys::GirVulkanSwapchainInfo {
            swapchain: info.swapchain,
            format: info.format.0,
            extent: sys::GirExtent2D {
                width: info.extent.width,
                height: info.extent.height,
            },
            layer_count: info.layer_count,
            usage: info.usage.bits() as sys::GirImageUsage,
        };
        let mut swapchain = sys::GirExternalSwapchain::default();
        // SAFETY: the context is live, and the info lives through the call
        let result = unsafe { sys::gir_vulkan_import_swapchain(self.raw.as_ptr(), &raw_info, &mut swapchain) };
        Error::check(result)?;

        Ok(Swapchain(swapchain))
    }

    /// Waits for the context's work, then forgets the swapchain, which the application destroys.
    pub fn release_swapchain(&self, swapchain: Swapchain) {
        self.idle();
        // SAFETY: the context is live, and gir waits for its work before releasing
        unsafe { sys::gir_vulkan_release_swapchain(self.raw.as_ptr(), &swapchain.0) };
    }

    pub fn wait_idle(&self) -> Result<()> {
        self.idle();
        // SAFETY: the context is live and not running a frame
        Error::check(unsafe { sys::gir_vulkan_wait_idle(self.raw.as_ptr()) })
    }

    /// The Vulkan format gir uses for `format` on this device.
    pub fn format(&self, format: Format) -> vk::Format {
        // SAFETY: the context is live, and any format value is accepted
        unsafe { sys::gir_vulkan_format(self.raw.as_ptr(), format.0) }
    }

    /// The gir format that maps to `format` on this device.
    pub fn vk_format_to_gir(&self, format: vk::Format) -> Option<Format> {
        self.formats.get(&format).copied()
    }
}

impl Drop for VulkanContext {
    fn drop(&mut self) {
        // SAFETY: no driver handle is left, since each keeps this context alive, and gir waits for the work
        unsafe { sys::gir_vulkan_context_free(self.raw.as_ptr()) };
        // SAFETY: leaked from a Box in new, and nothing points at it any more
        drop(unsafe { Box::from_raw(self.driver.as_ptr()) });
        free_profiler(self.profiler.take());
    }
}

impl fmt::Debug for VulkanContext {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("VulkanContext").field("raw", &self.raw).finish()
    }
}

/// The `VkBuffer` of a buffer.
pub fn buffer_handle(buffer: &Buffer) -> vk::Buffer {
    // SAFETY: reads the handle out of the value
    unsafe { sys::gir_vulkan_buffer_handle(&buffer.0) }
}

/// The `VkImage` of an image.
pub fn image_handle(image: &Image) -> vk::Image {
    // SAFETY: reads the handle out of the value
    unsafe { sys::gir_vulkan_image_handle(&image.0) }
}

/// A buffer range over a `VkBuffer` the application owns, unmapped, which must stay valid while frames use it.
pub fn wrap_buffer(buffer: vk::Buffer, offset: u64, size: u64) -> Buffer {
    // SAFETY: builds a value, nothing is dereferenced
    Buffer(unsafe { sys::gir_vulkan_buffer(buffer, offset, size) })
}

/// An image over a `VkImage` the application owns, described by `info`, which must stay valid while
/// frames use it.
pub fn wrap_image(image: vk::Image, info: &ImageInfo<'_>) -> Image {
    let raw_info = info.to_raw(core::ptr::null());
    // SAFETY: builds a value from the info, which lives through the call
    Image(unsafe { sys::gir_vulkan_image(image, &raw_info) })
}

impl From<vk::Sampler> for Sampler {
    fn from(sampler: vk::Sampler) -> Self {
        Self(vk::Handle::as_raw(sampler))
    }
}

impl From<vk::BufferView> for BufferView {
    fn from(view: vk::BufferView) -> Self {
        Self(vk::Handle::as_raw(view))
    }
}

impl From<vk::Extent2D> for Extent2D {
    fn from(extent: vk::Extent2D) -> Self {
        Self::new(extent.width, extent.height)
    }
}

impl From<Extent2D> for vk::Extent2D {
    fn from(extent: Extent2D) -> Self {
        Self {
            width: extent.width,
            height: extent.height,
        }
    }
}

impl From<vk::Extent3D> for Extent3D {
    fn from(extent: vk::Extent3D) -> Self {
        Self::new(extent.width, extent.height, extent.depth)
    }
}

impl From<Extent3D> for vk::Extent3D {
    fn from(extent: Extent3D) -> Self {
        Self {
            width: extent.width,
            height: extent.height,
            depth: extent.depth,
        }
    }
}

impl From<vk::Offset3D> for Offset3D {
    fn from(offset: vk::Offset3D) -> Self {
        Self::new(offset.x, offset.y, offset.z)
    }
}

impl From<Offset3D> for vk::Offset3D {
    fn from(offset: Offset3D) -> Self {
        Self {
            x: offset.x,
            y: offset.y,
            z: offset.z,
        }
    }
}

impl From<vk::Rect2D> for Rect2D {
    fn from(rect: vk::Rect2D) -> Self {
        Self::new(rect.offset.x, rect.offset.y, rect.extent.width, rect.extent.height)
    }
}

impl From<Rect2D> for vk::Rect2D {
    fn from(rect: Rect2D) -> Self {
        Self {
            offset: vk::Offset2D { x: rect.x, y: rect.y },
            extent: vk::Extent2D {
                width: rect.width,
                height: rect.height,
            },
        }
    }
}
