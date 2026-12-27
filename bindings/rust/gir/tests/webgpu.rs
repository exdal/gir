//! GPU tests of the WebGPU driver: each makes its own device, and fails on any error WebGPU reports.
//!
//! They link wgpu-native from the directory `GIR_WGPU_NATIVE_LIB_DIR` names, and skip without an adapter.

use core::ffi::c_void;
use std::ptr::null_mut;
use std::rc::Rc;
use std::sync::Mutex;

use gir::sys::*;
use gir::webgpu::{self, SwapchainInfo, WebgpuContext, WebgpuContextInfo};
use gir::{
    Access, Allocator, Buffer, BufferInfo, BufferUsage, ClearValue, Context, DescriptorBinding, DescriptorType,
    DescriptorUsage, Domain, Error, Extent2D, Extent3D, Format, ImageInfo, ImageUsage, MemoryLocation, PipelineInfo,
    ShaderInfo, ShaderReflection, ShaderStage, WAIT_FOREVER,
};

const SIZE: u32 = 64;
const PIXEL_BYTES: u64 = (SIZE * SIZE * 4) as u64;

fn text(view: WGPUStringView) -> String {
    if view.data.is_null() {
        return String::new();
    }

    // SAFETY: WebGPU passes a live string, which ends at its length or at a NUL
    let bytes = unsafe {
        if view.length == WGPU_STRLEN {
            std::ffi::CStr::from_ptr(view.data).to_bytes()
        } else {
            std::slice::from_raw_parts(view.data.cast(), view.length)
        }
    };

    String::from_utf8_lossy(bytes).into_owned()
}

unsafe extern "C" fn on_error(
    _device: *const WGPUDevice, _type: WGPUErrorType, message: WGPUStringView, user: *mut c_void, _: *mut c_void,
) {
    let message = text(message);
    eprintln!("WebGPU error: {message}");
    // SAFETY: user is the Gpu's error list, which outlives the device
    unsafe { &*user.cast::<Mutex<Vec<String>>>() }
        .lock()
        .unwrap()
        .push(message);
}

struct Request<T> {
    value: T,
    is_done: bool,
}

unsafe extern "C" fn on_adapter(
    _status: WGPURequestAdapterStatus, adapter: WGPUAdapter, _message: WGPUStringView, user: *mut c_void,
    _: *mut c_void,
) {
    // SAFETY: user is the request that waits for this
    unsafe {
        user.cast::<Request<WGPUAdapter>>().write(Request {
            value: adapter,
            is_done: true,
        })
    };
}

unsafe extern "C" fn on_device(
    _status: WGPURequestDeviceStatus, device: WGPUDevice, _message: WGPUStringView, user: *mut c_void, _: *mut c_void,
) {
    // SAFETY: user is the request that waits for this
    unsafe {
        user.cast::<Request<WGPUDevice>>().write(Request {
            value: device,
            is_done: true,
        })
    };
}

struct Gpu {
    instance: WGPUInstance,
    adapter: WGPUAdapter,
    device: WGPUDevice,
    // boxed, as the device's error callback points at it
    errors: Box<Mutex<Vec<String>>>,
}

impl Gpu {
    /// `None`, with a note, without an adapter to run on.
    fn new() -> Option<Self> {
        // SAFETY: the requests outlive their callbacks, which only run while the events are processed here
        unsafe {
            let instance = wgpuCreateInstance(std::ptr::null());
            assert!(!instance.is_null());
            let mut gpu = Self {
                instance,
                adapter: null_mut(),
                device: null_mut(),
                errors: Box::default(),
            };
            let mut adapter = Request {
                value: null_mut(),
                is_done: false,
            };
            let options = WGPURequestAdapterOptions {
                powerPreference: WGPUPowerPreference_HighPerformance,
                ..Default::default()
            };
            let callback = WGPURequestAdapterCallbackInfo {
                mode: WGPUCallbackMode_AllowProcessEvents,
                callback: Some(on_adapter),
                userdata1: (&raw mut adapter).cast(),
                ..Default::default()
            };
            wgpuInstanceRequestAdapter(instance, &options, callback);
            while !(&raw const adapter.is_done).read_volatile() {
                wgpuInstanceProcessEvents(instance);
            }

            gpu.adapter = adapter.value;
            if gpu.adapter.is_null() {
                eprintln!("skipping: no WebGPU adapter");

                return None;
            }

            let mut device = Request {
                value: null_mut(),
                is_done: false,
            };
            let info = WGPUDeviceDescriptor {
                uncapturedErrorCallbackInfo: WGPUUncapturedErrorCallbackInfo {
                    callback: Some(on_error),
                    userdata1: (&raw const *gpu.errors).cast_mut().cast(),
                    ..Default::default()
                },
                ..Default::default()
            };
            let callback = WGPURequestDeviceCallbackInfo {
                mode: WGPUCallbackMode_AllowProcessEvents,
                callback: Some(on_device),
                userdata1: (&raw mut device).cast(),
                ..Default::default()
            };
            wgpuAdapterRequestDevice(gpu.adapter, &info, callback);
            while !(&raw const device.is_done).read_volatile() {
                wgpuInstanceProcessEvents(instance);
            }

            gpu.device = device.value;
            assert!(!gpu.device.is_null(), "the adapter gave no device");

            Some(gpu)
        }
    }

    fn context(&self) -> Rc<WebgpuContext> {
        // SAFETY: the instance and its device are live
        unsafe {
            WebgpuContext::new(&WebgpuContextInfo {
                instance: self.instance,
                device: self.device,
                frames_in_flight: 0,
            })
        }
        .expect("WebgpuContext::new failed")
    }

    fn check(&self) {
        let errors = self.errors.lock().unwrap();
        assert!(errors.is_empty(), "WebGPU errors: {errors:#?}");
    }
}

impl Drop for Gpu {
    fn drop(&mut self) {
        // SAFETY: each handle is this one's reference, released once
        unsafe {
            if !self.device.is_null() {
                wgpuDeviceRelease(self.device);
            }

            if !self.adapter.is_null() {
                wgpuAdapterRelease(self.adapter);
            }

            wgpuInstanceRelease(self.instance);
        }
    }
}

fn host_buffer(persistent: &Allocator, size: u64, usage: BufferUsage) -> Buffer {
    persistent
        .allocate_buffer(&BufferInfo {
            size,
            usage,
            location: MemoryLocation::GPU_TO_CPU,
            ..Default::default()
        })
        .expect("allocate_buffer failed")
}

fn read_words(buffer: &Buffer, count: u32) -> Vec<u32> {
    let mut bytes = vec![0u8; count as usize * 4];
    // SAFETY: the buffer is live, and the device is done with it
    unsafe { buffer.read(0, &mut bytes) }.unwrap();

    let (words, _) = bytes.as_chunks();

    words.iter().copied().map(u32::from_ne_bytes).collect()
}

// needs no device
#[test]
fn formats_map_both_ways() {
    assert_eq!(webgpu::format(Format::RGBA8_UNORM), WGPUTextureFormat_RGBA8Unorm);
    assert_eq!(webgpu::format(Format::BGRA8_SRGB), WGPUTextureFormat_BGRA8UnormSrgb);
    assert_eq!(webgpu::format(Format::RGB32_FLOAT), WGPUTextureFormat_Undefined);
    assert_eq!(
        webgpu::wgpu_format_to_gir(WGPUTextureFormat_Depth24Plus),
        Some(Format::D24_PLUS)
    );
    assert_eq!(webgpu::wgpu_format_to_gir(WGPUTextureFormat_Undefined), None);
    assert_eq!(webgpu::wgpu_format_to_gir(WGPUTextureFormat_Force32), None);
}

// its length is no multiple of 4, which text has no reason to be
const ADD_WGSL: &str = "requires immediate_address_space;
struct Push { add: u32, count: u32 }
@group(0) @binding(0) var<storage, read_write> values: array<u32>;
var<immediate> push: Push;
@compute @workgroup_size(64)
fn main(@builtin(global_invocation_id) id: vec3<u32>) {
    if (id.x < push.count) { values[id.x] += push.add; }
}
";
const _: () = assert!(!ADD_WGSL.len().is_multiple_of(4));

#[test]
fn a_compute_pass_writes_an_imported_buffer() {
    let Some(gpu) = Gpu::new() else { return };
    let webgpu = gpu.context();
    let driver = webgpu.driver();
    let bindings = [DescriptorBinding {
        set: 0,
        binding: 0,
        descriptor_type: DescriptorType::STORAGE_BUFFER,
        count: 1,
        usage: DescriptorUsage::READ_WRITE,
        ..Default::default()
    }];
    let shaders = [
        ShaderInfo::new(ShaderStage::COMPUTE, ADD_WGSL).with_reflection(ShaderReflection {
            bindings: &bindings,
            push_constant_size: 8,
            local_size: [64, 1, 1],
            ..Default::default()
        }),
    ];
    let pipeline = driver
        .create_pipeline(&PipelineInfo {
            name: Some("add"),
            shaders: &shaders,
            ..Default::default()
        })
        .expect("create_pipeline failed");
    let persistent = Allocator::persistent(&driver);
    let buffer = host_buffer(&persistent, 4000, BufferUsage::STORAGE);
    let values: Vec<u32> = (0..1000).collect();
    // SAFETY: the buffer is live, and no frame uses it yet
    unsafe { buffer.write(0, &values) }.unwrap();

    let mut context = Context::new(&driver).expect("Context::new failed");
    for _ in 0..3 {
        let mut module = context.begin().expect("begin failed");
        let id = module.import_buffer(&buffer, Access::HOST_WRITE);
        module
            .begin_compute(&[(id, Access::COMPUTE_RW)])
            .bind_compute_pipeline(pipeline)
            .bind_buffer(0, 0, id)
            .push_constants(0, &[7u32, 900])
            .dispatch(16, 1, 1)
            .end_compute();
        module.export(id, Access::HOST_READ, Domain::HOST);
        let submitted = module.submit().expect("submit failed");
        driver.wait(submitted.sync_point, WAIT_FOREVER).expect("wait failed");
    }

    assert_eq!(context.stats().misses, 1);
    assert_eq!(context.stats().record_errors, 0);
    for (i, value) in read_words(&buffer, 1000).into_iter().enumerate() {
        let i = i as u32;
        assert_eq!(value, if i < 900 { i + 21 } else { i });
    }

    drop(context);
    // SAFETY: the work that used them is done, and nothing uses them after
    unsafe {
        persistent.free_buffer(buffer);
        driver.destroy_pipeline(pipeline);
    }

    gpu.check();
}

const TEXTURED_WGSL: &str = "
@group(0) @binding(0) var image: texture_2d<f32>;
@group(0) @binding(1) var linear: sampler;
@vertex fn vertex(@builtin(vertex_index) index: u32) -> @builtin(position) vec4<f32> {
    // the left half of the target
    var corners = array<vec2<f32>, 6>(
        vec2(-1.0, -1.0), vec2(0.0, -1.0), vec2(-1.0, 1.0),
        vec2(-1.0, 1.0), vec2(0.0, -1.0), vec2(0.0, 1.0));
    return vec4(corners[index], 0.0, 1.0);
}
@fragment fn fragment() -> @location(0) vec4<f32> {
    return textureSample(image, linear, vec2(0.5, 0.5));
}
";

/// Draws a texture of the application's into another of its own, through its sampler.
#[test]
fn a_render_pass_draws_with_wrapped_handles() {
    let Some(gpu) = Gpu::new() else { return };
    let texture = |usage: WGPUTextureUsage| {
        let info = WGPUTextureDescriptor {
            usage,
            dimension: WGPUTextureDimension_2D,
            size: WGPUExtent3D {
                width: SIZE,
                height: SIZE,
                depthOrArrayLayers: 1,
            },
            format: WGPUTextureFormat_RGBA8Unorm,
            mipLevelCount: 1,
            sampleCount: 1,
            ..Default::default()
        };
        // SAFETY: the device is live, and the info outlives the call
        unsafe { wgpuDeviceCreateTexture(gpu.device, &info) }
    };
    let source = texture(WGPUTextureUsage_TextureBinding | WGPUTextureUsage_RenderAttachment);
    let target = texture(WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc);
    let sampler_info = WGPUSamplerDescriptor {
        maxAnisotropy: 1,
        ..Default::default()
    };
    let between_info = WGPUBufferDescriptor {
        usage: WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst,
        size: 256 + PIXEL_BYTES,
        ..Default::default()
    };
    // SAFETY: the device is live, and the infos outlive the calls
    let (sampler, between) = unsafe {
        (
            wgpuDeviceCreateSampler(gpu.device, &sampler_info),
            wgpuDeviceCreateBuffer(gpu.device, &between_info),
        )
    };
    let image_info = |usage| ImageInfo {
        extent: Extent3D::new(SIZE, SIZE, 1),
        format: Format::RGBA8_UNORM,
        usage,
        ..Default::default()
    };
    let from = webgpu::wrap_image(source, &image_info(ImageUsage::SAMPLED | ImageUsage::COLOR_ATTACHMENT));
    let to = webgpu::wrap_image(
        target,
        &image_info(ImageUsage::COLOR_ATTACHMENT | ImageUsage::TRANSFER_SRC),
    );
    let middle = webgpu::wrap_buffer(between, 256, PIXEL_BYTES);
    assert_eq!(webgpu::image_handle(&from), source);
    assert_eq!(webgpu::image_handle(&to), target);
    assert_eq!(webgpu::buffer_handle(&middle), between);

    {
        let webgpu = gpu.context();
        let driver = webgpu.driver();
        let bindings = [
            DescriptorBinding {
                binding: 0,
                descriptor_type: DescriptorType::SAMPLED_IMAGE,
                count: 1,
                usage: DescriptorUsage::SAMPLED,
                ..Default::default()
            },
            DescriptorBinding {
                binding: 1,
                descriptor_type: DescriptorType::SAMPLER,
                count: 1,
                usage: DescriptorUsage::SAMPLED,
                ..Default::default()
            },
        ];
        let shaders = [
            ShaderInfo::new(ShaderStage::VERTEX, TEXTURED_WGSL).with_entry_point("vertex"),
            ShaderInfo::new(ShaderStage::FRAGMENT, TEXTURED_WGSL)
                .with_entry_point("fragment")
                .with_reflection(ShaderReflection {
                    bindings: &bindings,
                    ..Default::default()
                }),
        ];
        let pipeline = driver
            .create_pipeline(&PipelineInfo {
                name: Some("textured"),
                shaders: &shaders,
                ..Default::default()
            })
            .expect("create_pipeline failed");
        let persistent = Allocator::persistent(&driver);
        let pixels = host_buffer(&persistent, PIXEL_BYTES, BufferUsage::TRANSFER_DST);

        let mut context = Context::new(&driver).expect("Context::new failed");
        let mut module = context.begin().expect("begin failed");
        let sampled = module.import_image(&from, Access::NONE);
        let drawn = module.import_image(&to, Access::NONE);
        let copied = module.import_buffer(&middle, Access::NONE);
        let read = module.import_buffer(&pixels, Access::NONE);
        module.clear(sampled, &ClearValue::color_f32([1.0, 0.0, 0.0, 1.0]));
        module.clear(drawn, &ClearValue::color_f32([0.0, 0.0, 1.0, 1.0]));
        module
            .begin_rendering(&[(drawn, Access::COLOR_RW), (sampled, Access::FRAGMENT_SAMPLED)])
            .bind_graphics_pipeline(pipeline)
            .bind_image(0, 0, sampled)
            .bind_sampler(0, 1, webgpu::sampler(sampler))
            .draw(6, 1)
            .end_rendering();
        module.copy_image_to_buffer(drawn, copied);
        module.copy_buffer(copied, read);
        let submitted = module.submit().expect("submit failed");
        driver.wait(submitted.sync_point, WAIT_FOREVER).expect("wait failed");
        assert_eq!(context.stats().record_errors, 0);

        let read = read_words(&pixels, SIZE * SIZE);
        assert_eq!(read[(SIZE * 32 + 8) as usize], 0xFF00_00FF);
        assert_eq!(read[(SIZE * 32 + 56) as usize], 0xFFFF_0000);
        drop(context);
        // SAFETY: the work that used them is done, and nothing uses them after
        unsafe {
            persistent.free_buffer(pixels);
            driver.destroy_pipeline(pipeline);
        }
    }

    // SAFETY: gir's context is gone, and each handle is released once
    unsafe {
        wgpuBufferRelease(between);
        wgpuSamplerRelease(sampler);
        wgpuTextureRelease(target);
        wgpuTextureRelease(source);
    }

    gpu.check();
}

#[test]
fn what_webgpu_lacks_is_an_error() {
    let Some(gpu) = Gpu::new() else { return };
    let webgpu = gpu.context();
    let spirv = [0x0723_0203, 0x0001_0000, 0, 1, 0];
    let shaders = [ShaderInfo::new(ShaderStage::COMPUTE, &spirv)];
    let result = webgpu.driver().create_pipeline(&PipelineInfo {
        name: Some("rejected on purpose"),
        shaders: &shaders,
        ..Default::default()
    });
    assert_eq!(result, Err(Error::Unsupported));
    gpu.check();
}

/// Presenting itself is test_webgpu's to check, as it needs a window.
#[test]
fn swapchains_are_imported_and_released() {
    let Some(gpu) = Gpu::new() else { return };
    let webgpu = gpu.context();
    // only kept until a frame acquires from it, which none does
    let mut place = 0u32;
    let info = SwapchainInfo {
        surface: (&raw mut place).cast(),
        format: Format::BGRA8_UNORM,
        extent: Extent2D::new(SIZE, SIZE),
        usage: ImageUsage::COLOR_ATTACHMENT,
    };
    let swapchain = webgpu.import_swapchain(&info).expect("import_swapchain failed");
    webgpu.release_swapchain(swapchain);

    let no_surface = SwapchainInfo {
        surface: null_mut(),
        ..info
    };
    assert_eq!(webgpu.import_swapchain(&no_surface).err(), Some(Error::Driver));
    webgpu.wait_idle().expect("wait_idle failed");
    gpu.check();
}
