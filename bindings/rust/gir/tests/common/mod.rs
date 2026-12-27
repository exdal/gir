//! A headless Vulkan 1.3 device for the GPU tests, with validation when the layer is present.

#![allow(dead_code)]

use std::ffi::{CStr, c_char, c_void};
use std::rc::Rc;
use std::sync::{Arc, Mutex};

use ash::vk;
use gir::vulkan::{Profiler, Queue, VulkanContext, VulkanContextInfo, VulkanFeature};
use gir::{
    Access, DescriptorBinding, DescriptorType, DescriptorUsage, ExecutionModel, Format, PipelineId, PipelineInfo,
    ShaderInfo, ShaderReflection, ShaderStage, VertexInput,
};

// the test shaders, compiled from gir's tests/shaders with the SDK's glslc:
//   glslc --target-env=vulkan1.1 -o tests/shaders/<name>.spv ../../../tests/shaders/<name>
pub const ADD_COMP: &[u8] = include_bytes!("../shaders/add.comp.spv");
pub const TRI_VERT: &[u8] = include_bytes!("../shaders/tri.vert.spv");
pub const COLOR_FRAG: &[u8] = include_bytes!("../shaders/color.frag.spv");

/// SPIR-V bytes as words.
pub fn words(bytes: &[u8]) -> Vec<u32> {
    assert_eq!(bytes.len() % 4, 0, "SPIR-V is whole words");

    bytes
        .as_chunks::<4>()
        .0
        .iter()
        .map(|word| u32::from_le_bytes(*word))
        .collect()
}

const VALIDATION: &CStr = c"VK_LAYER_KHRONOS_validation";

unsafe extern "system" fn on_message(
    severity: vk::DebugUtilsMessageSeverityFlagsEXT, _types: vk::DebugUtilsMessageTypeFlagsEXT,
    data: *const vk::DebugUtilsMessengerCallbackDataEXT<'_>, user: *mut c_void,
) -> vk::Bool32 {
    if severity.contains(vk::DebugUtilsMessageSeverityFlagsEXT::ERROR) {
        // SAFETY: the loader passes valid callback data, and user is the Gpu's error list
        let (message, errors) = unsafe { (CStr::from_ptr((*data).p_message), &*user.cast::<Mutex<Vec<String>>>()) };
        let message = message.to_string_lossy().into_owned();
        eprintln!("validation error: {message}");
        errors.lock().unwrap().push(message);
    }

    vk::FALSE
}

/// An instance and device with one graphics queue.
pub struct Gpu {
    pub entry: ash::Entry,
    pub instance: ash::Instance,
    pub physical_device: vk::PhysicalDevice,
    pub device: ash::Device,
    pub queue: vk::Queue,
    pub family: u32,
    pub has_validation: bool,
    debug_utils: Option<(ash::ext::debug_utils::Instance, vk::DebugUtilsMessengerEXT)>,
    // the messenger's user data, at a stable address
    errors: Arc<Mutex<Vec<String>>>,
}

impl Gpu {
    /// `None`, with a note, when there is no Vulkan 1.3 device to run on.
    pub fn new() -> Option<Self> {
        // SAFETY: loads the system's Vulkan loader
        let entry = match unsafe { ash::Entry::load() } {
            Ok(entry) => entry,
            Err(error) => {
                eprintln!("skipping: no Vulkan loader ({error})");

                return None;
            },
        };

        // SAFETY: plain queries and creation through a loaded entry, with infos that outlive the calls
        unsafe { Self::with_entry(entry) }
    }

    unsafe fn with_entry(entry: ash::Entry) -> Option<Self> {
        // SAFETY: entry is loaded
        let layers = unsafe { entry.enumerate_instance_layer_properties() }.unwrap_or_default();
        let has_validation = layers.iter().any(|layer| layer.layer_name_as_c_str() == Ok(VALIDATION));
        // SAFETY: entry is loaded
        let extensions = unsafe { entry.enumerate_instance_extension_properties(None) }.unwrap_or_default();
        let has_debug_utils = extensions
            .iter()
            .any(|extension| extension.extension_name_as_c_str() == Ok(ash::ext::debug_utils::NAME));
        if !has_validation {
            eprintln!("note: {VALIDATION:?} is missing, running without validation");
        }

        let errors = Arc::new(Mutex::new(Vec::new()));
        let mut messenger_info = vk::DebugUtilsMessengerCreateInfoEXT::default()
            .message_severity(
                vk::DebugUtilsMessageSeverityFlagsEXT::ERROR | vk::DebugUtilsMessageSeverityFlagsEXT::WARNING,
            )
            .message_type(
                vk::DebugUtilsMessageTypeFlagsEXT::GENERAL
                    | vk::DebugUtilsMessageTypeFlagsEXT::VALIDATION
                    | vk::DebugUtilsMessageTypeFlagsEXT::PERFORMANCE,
            )
            .pfn_user_callback(Some(on_message))
            .user_data(Arc::as_ptr(&errors).cast_mut().cast());
        let layer_names: Vec<*const c_char> = if has_validation {
            vec![VALIDATION.as_ptr()]
        } else {
            vec![]
        };
        let extension_names: Vec<*const c_char> = if has_debug_utils {
            vec![ash::ext::debug_utils::NAME.as_ptr()]
        } else {
            vec![]
        };
        let app = vk::ApplicationInfo::default()
            .application_name(c"gir-rust-tests")
            .api_version(vk::API_VERSION_1_3);
        let mut instance_info = vk::InstanceCreateInfo::default()
            .application_info(&app)
            .enabled_layer_names(&layer_names)
            .enabled_extension_names(&extension_names);
        if has_debug_utils {
            instance_info = instance_info.push_next(&mut messenger_info);
        }

        // SAFETY: the info and everything it points to outlive the call
        let instance = match unsafe { entry.create_instance(&instance_info, None) } {
            Ok(instance) => instance,
            Err(error) => {
                eprintln!("skipping: no Vulkan 1.3 instance ({error})");

                return None;
            },
        };

        let debug_utils = has_debug_utils.then(|| {
            let loader = ash::ext::debug_utils::Instance::new(&entry, &instance);
            // SAFETY: the messenger's user data is the Gpu's error list, which outlives it
            let messenger = unsafe { loader.create_debug_utils_messenger(&messenger_info, None) }.unwrap();

            (loader, messenger)
        });

        // SAFETY: the instance is live
        let Some((physical_device, family)) = (unsafe { pick_device(&instance) }) else {
            eprintln!("skipping: no Vulkan 1.3 device with a graphics queue and the features gir needs");
            // SAFETY: nothing else uses the instance
            unsafe {
                if let Some((loader, messenger)) = &debug_utils {
                    loader.destroy_debug_utils_messenger(*messenger, None);
                }

                instance.destroy_instance(None);
            }

            return None;
        };

        let priority = [1.0];
        let queue_info = [vk::DeviceQueueCreateInfo::default()
            .queue_family_index(family)
            .queue_priorities(&priority)];
        let mut features12 = vk::PhysicalDeviceVulkan12Features::default()
            .timeline_semaphore(true)
            .buffer_device_address(true);
        let mut features13 = vk::PhysicalDeviceVulkan13Features::default()
            .synchronization2(true)
            .dynamic_rendering(true)
            .maintenance4(true);
        let device_info = vk::DeviceCreateInfo::default()
            .queue_create_infos(&queue_info)
            .push_next(&mut features12)
            .push_next(&mut features13);
        // SAFETY: the info and everything it points to outlive the call
        let device = unsafe { instance.create_device(physical_device, &device_info, None) }.ok()?;
        // SAFETY: the device has one queue in the family
        let queue = unsafe { device.get_device_queue(family, 0) };

        Some(Self {
            entry,
            instance,
            physical_device,
            device,
            queue,
            family,
            has_validation,
            debug_utils,
            errors,
        })
    }

    /// A gir context over the device: dynamic rendering, descriptor sets, everything the device has.
    pub fn context(&self) -> Rc<VulkanContext> {
        self.context_with(VulkanFeature::TIMELINE_SEMAPHORE, None)
    }

    /// As [`Gpu::context`], with a profiler.
    pub fn profiled_context(&self, profiler: Box<dyn Profiler>) -> Rc<VulkanContext> {
        self.context_with(VulkanFeature::TIMELINE_SEMAPHORE, Some(profiler))
    }

    /// As [`Gpu::context`], but gir paces frames with fences, as without timeline semaphores.
    pub fn fence_context(&self) -> Rc<VulkanContext> {
        self.context_with(VulkanFeature::empty(), None)
    }

    fn context_with(&self, timeline: VulkanFeature, profiler: Option<Box<dyn Profiler>>) -> Rc<VulkanContext> {
        let mut features = VulkanFeature::SYNCHRONIZATION_2
            | VulkanFeature::RENDER_PASS_2
            | VulkanFeature::BUFFER_DEVICE_ADDRESS
            | timeline;
        if self.debug_utils.is_some() {
            features |= VulkanFeature::DEBUG_UTILS;
        }

        let info = VulkanContextInfo {
            instance: self.instance.handle(),
            physical_device: self.physical_device,
            device: self.device.handle(),
            get_instance_proc_addr: self.entry.static_fn().get_instance_proc_addr,
            graphics: Queue {
                queue: self.queue,
                family: self.family,
            },
            compute: None,
            transfer: None,
            features,
            execution_model: ExecutionModel::empty(),
            frames_in_flight: 2,
        };

        // SAFETY: the handles are live, the features are what the device has, and tests drop the
        // context before the Gpu
        let created = unsafe {
            match profiler {
                Some(profiler) => VulkanContext::with_profiler(&info, profiler),
                None => VulkanContext::new(&info),
            }
        };

        created.expect("gir_vulkan_context_new failed")
    }

    pub fn validation_errors(&self) -> Vec<String> {
        self.errors.lock().unwrap().clone()
    }

    /// Fails the test when validation reported an error.
    pub fn assert_clean(&self) {
        let errors = self.validation_errors();
        assert!(
            errors.is_empty(),
            "{} validation errors:\n{}",
            errors.len(),
            errors.join("\n")
        );
    }
}

impl Drop for Gpu {
    fn drop(&mut self) {
        // SAFETY: every gir context over the device is gone, so nothing else uses these handles
        unsafe {
            let _ = self.device.device_wait_idle();
            self.device.destroy_device(None);
            if let Some((loader, messenger)) = &self.debug_utils {
                loader.destroy_debug_utils_messenger(*messenger, None);
            }

            self.instance.destroy_instance(None);
        }
    }
}

/// A Vulkan 1.3 device with a graphics queue and the features gir's tests use, discrete first.
unsafe fn pick_device(instance: &ash::Instance) -> Option<(vk::PhysicalDevice, u32)> {
    // SAFETY: the instance is live
    let devices = unsafe { instance.enumerate_physical_devices() }.ok()?;
    let mut best: Option<(vk::PhysicalDevice, u32, bool)> = None;
    for device in devices {
        // SAFETY: the device came from the instance
        let properties = unsafe { instance.get_physical_device_properties(device) };
        if properties.api_version < vk::API_VERSION_1_3 {
            continue;
        }

        let mut features12 = vk::PhysicalDeviceVulkan12Features::default();
        let mut features13 = vk::PhysicalDeviceVulkan13Features::default();
        let mut features = vk::PhysicalDeviceFeatures2::default()
            .push_next(&mut features12)
            .push_next(&mut features13);
        // SAFETY: the device came from the instance, and the chain outlives the call
        unsafe { instance.get_physical_device_features2(device, &mut features) };
        let is_capable = features12.timeline_semaphore == vk::TRUE
            && features12.buffer_device_address == vk::TRUE
            && features13.synchronization2 == vk::TRUE
            && features13.dynamic_rendering == vk::TRUE
            && features13.maintenance4 == vk::TRUE;
        if !is_capable {
            continue;
        }

        // SAFETY: the device came from the instance
        let families = unsafe { instance.get_physical_device_queue_family_properties(device) };
        let Some(family) = families.iter().position(|family| {
            family
                .queue_flags
                .contains(vk::QueueFlags::GRAPHICS | vk::QueueFlags::COMPUTE)
        }) else {
            continue;
        };

        let is_discrete = properties.device_type == vk::PhysicalDeviceType::DISCRETE_GPU;
        if best.is_none_or(|(_, _, best_discrete)| is_discrete && !best_discrete) {
            best = Some((device, family as u32, is_discrete));
        }
    }

    best.map(|(device, family, _)| (device, family))
}

/// add.comp: a storage buffer of words, and `{ add, count }` push constants.
pub fn add_pipeline(driver: &gir::Driver) -> PipelineId {
    let code = words(ADD_COMP);
    let bindings = [DescriptorBinding {
        set: 0,
        binding: 0,
        descriptor_type: DescriptorType::STORAGE_BUFFER,
        count: 1,
        is_variable_count: false,
        stages: ShaderStage::COMPUTE,
        usage: DescriptorUsage::READ_WRITE,
        access: Access::empty(),
    }];
    let shaders = [
        ShaderInfo::new(ShaderStage::COMPUTE, &code).with_reflection(ShaderReflection {
            bindings: &bindings,
            push_constant_size: 8,
            local_size: [64, 1, 1],
            ..Default::default()
        }),
    ];
    let info = PipelineInfo {
        name: Some("add"),
        shaders: &shaders,
        ..Default::default()
    };

    driver.create_pipeline(&info).expect("create_pipeline failed")
}

/// tri.vert and color.frag: a vec3 position at location 0, and a 32-byte push block shared by both stages.
pub fn triangle_pipeline(driver: &gir::Driver) -> PipelineId {
    let vertex = words(TRI_VERT);
    let fragment = words(COLOR_FRAG);
    let inputs = [VertexInput {
        location: 0,
        format: Format::RGB32_FLOAT,
    }];
    // no vertex layout, so gir packs the inputs into binding 0
    let shaders = [
        ShaderInfo::new(ShaderStage::VERTEX, &vertex).with_reflection(ShaderReflection {
            push_constant_size: 32,
            vertex_inputs: &inputs,
            ..Default::default()
        }),
        ShaderInfo::new(ShaderStage::FRAGMENT, &fragment).with_reflection(ShaderReflection {
            push_constant_size: 32,
            ..Default::default()
        }),
    ];
    let info = PipelineInfo {
        name: Some("triangle"),
        shaders: &shaders,
        ..Default::default()
    };

    driver.create_pipeline(&info).expect("create_pipeline failed")
}
