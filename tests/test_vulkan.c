#ifdef _WIN32
#define VK_USE_PLATFORM_WIN32_KHR
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <vulkan/vulkan.h>

#include <windows.h>
#define GIR_TEST_HAS_WINDOW 1
#endif

#include "base/gir_os.h"
#include "compiler/gir_program.h"
#include "drivers/vulkan/gir_vulkan.h"
#include "gir/gir_allocator.h"
#include "gir/gir_context.h"
#include "gir/gir_driver.h"
#include "gir/gir_module.h"
#include "gir/gir_recorder.h"
#include "gir/gir_vulkan.h"
#include "ir/gir_ssa.h"

#include "test.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ARRAY_LEN(a) ((u32)(sizeof(a) / sizeof((a)[0])))

#define ELEMENTS 1000u

static int validation_errors;
// the environment under test, named in validation messages
static char current_env[192] = "setup";

static VKAPI_ATTR VkBool32 VKAPI_CALL
debug_callback(
    VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT types,
    const VkDebugUtilsMessengerCallbackDataEXT *data, void *user
) {
    (void)types;
    (void)user;
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
        fprintf(stderr, "validation error [%s]: %s\n", current_env, data->pMessage);
        validation_errors++;
        gir_test_failed = 1;
    }

    return VK_FALSE;
}

// the device an Env runs on and which newer Vulkan paths it uses
enum EnvKind {
    // Vulkan 1.3 with synchronization2 and dynamic rendering
    ENV_DYNAMIC_RENDERING,
    // Vulkan 1.3 with synchronization2 and no dynamic rendering, for the render pass model
    ENV_RENDER_PASS,
    // Vulkan 1.1 with only timeline semaphores: render pass 1 and synchronization 1
    ENV_LEGACY,
    // Vulkan 1.3 with dynamic rendering and no synchronization2
    ENV_DYNAMIC_RENDERING_SYNC1,
    // Vulkan 1.1 with no timeline semaphores: binary semaphores and fences only
    ENV_LEGACY_NO_TIMELINE,
    // Vulkan 1.3 with synchronization2 and dynamic rendering, and no timeline semaphores
    ENV_DYNAMIC_RENDERING_NO_TIMELINE,
};
typedef enum EnvKind EnvKind;

// the entry points of VK_KHR_acceleration_structure the tests call themselves
typedef struct AccelFns AccelFns;
struct AccelFns {
    PFN_vkCreateAccelerationStructureKHR create;
    PFN_vkDestroyAccelerationStructureKHR destroy;
    PFN_vkGetAccelerationStructureBuildSizesKHR build_sizes;
    PFN_vkGetAccelerationStructureDeviceAddressKHR address;
};

typedef struct Env Env;
struct Env {
    EnvKind kind;
    GIR_BOOL is_legacy;
    GIR_BOOL has_timeline;
    GIR_BOOL has_sync2;
    GIR_BOOL has_dynamic_rendering;
    const char *label;
    GirExecutionModel model;
    VkInstance instance;
    VkDebugUtilsMessengerEXT messenger;
    PFN_vkDestroyDebugUtilsMessengerEXT destroy_messenger;
    VkPhysicalDevice physical_device;
    VkDevice device;
    VkQueue queue;
    u32 family;
    // a window of its own that the swapchain tests present to, hidden
    GIR_BOOL can_present;
#ifdef GIR_TEST_HAS_WINDOW
    HWND window;
    VkSurfaceKHR surface;
#endif
    // a compute capable family other than the graphics one, ~0u without one
    VkQueue compute_queue;
    u32 compute_family;
    // a family only for transfers, ~0u without one
    VkQueue transfer_queue;
    u32 transfer_family;
    GirVulkanFeature features;
    // acceleration structures and ray queries, on the Vulkan 1.3 envs of a device that has them
    GIR_BOOL has_acceleration;
    u64 scratch_alignment;
    AccelFns accel;
    // VK_KHR_ray_tracing_pipeline too, on the same envs
    GIR_BOOL has_ray_tracing;
    u32 max_recursion_depth;
    // VK_EXT_mesh_shader with task shaders and count draws, on the same envs
    GIR_BOOL has_mesh;
};

static VkDebugUtilsMessengerCreateInfoEXT
messenger_info(void) {
    return (VkDebugUtilsMessengerCreateInfoEXT){
        .sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
        .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                           VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
        .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                       VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                       VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT,
        .pfnUserCallback = debug_callback,
    };
}

static GIR_BOOL
has_instance_layer(const char *name) {
    u32 len = 0;
    vkEnumerateInstanceLayerProperties(&len, GIR_NULLPTR);
    VkLayerProperties *layers = calloc(len ? len : 1, sizeof(*layers));
    vkEnumerateInstanceLayerProperties(&len, layers);
    GIR_BOOL found = false;
    for (u32 i = 0; i < len; i++) {
        found |= strcmp(layers[i].layerName, name) == 0;
    }

    free(layers);

    return found;
}

static GIR_BOOL
has_instance_extension(const char *name) {
    u32 len = 0;
    vkEnumerateInstanceExtensionProperties(GIR_NULLPTR, &len, GIR_NULLPTR);
    VkExtensionProperties *extensions = calloc(len ? len : 1, sizeof(*extensions));
    vkEnumerateInstanceExtensionProperties(GIR_NULLPTR, &len, extensions);
    GIR_BOOL found = false;
    for (u32 i = 0; i < len; i++) {
        found |= strcmp(extensions[i].extensionName, name) == 0;
    }

    free(extensions);

    return found;
}

static GIR_BOOL
has_device_extension(VkPhysicalDevice device, const char *name) {
    u32 len = 0;
    vkEnumerateDeviceExtensionProperties(device, GIR_NULLPTR, &len, GIR_NULLPTR);
    VkExtensionProperties *extensions = calloc(len ? len : 1, sizeof(*extensions));
    vkEnumerateDeviceExtensionProperties(device, GIR_NULLPTR, &len, extensions);
    GIR_BOOL found = false;
    for (u32 i = 0; i < len; i++) {
        found |= strcmp(extensions[i].extensionName, name) == 0;
    }

    free(extensions);

    return found;
}

// picks a device with the required features and a graphics queue, preferring a discrete one
static GIR_BOOL
pick_device(
    Env *env, GIR_BOOL *has_bda, GIR_BOOL *has_maintenance4, GIR_BOOL *has_acceleration,
    GIR_BOOL *has_ray_tracing, GIR_BOOL *has_mesh
) {
    u32 len = 0;
    vkEnumeratePhysicalDevices(env->instance, &len, GIR_NULLPTR);
    if (len == 0) {
        return false;
    }

    VkPhysicalDevice *devices = calloc(len, sizeof(*devices));
    vkEnumeratePhysicalDevices(env->instance, &len, devices);
    GIR_BOOL found = false;
    GIR_BOOL found_discrete = false;
    for (u32 i = 0; i < len; i++) {
        VkPhysicalDeviceProperties properties;
        vkGetPhysicalDeviceProperties(devices[i], &properties);
        GIR_BOOL is_capable = false;
        GIR_BOOL is_bda = false;
        GIR_BOOL is_maintenance4 = false;
        GIR_BOOL is_acceleration = false;
        GIR_BOOL is_ray_tracing = false;
        GIR_BOOL is_mesh = false;
        if (env->is_legacy) {
            // Vulkan 1.1 only has the feature structs of its own version and of extensions
            VkPhysicalDeviceTimelineSemaphoreFeatures timeline = {
                .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES,
            };
            VkPhysicalDeviceFeatures2 features = {
                .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
                .pNext = &timeline,
            };
            if (properties.apiVersion >= VK_API_VERSION_1_1 && !env->has_timeline) {
                is_capable = true;
            } else if (
                properties.apiVersion >= VK_API_VERSION_1_1 &&
                has_device_extension(devices[i], VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME)
            ) {
                vkGetPhysicalDeviceFeatures2(devices[i], &features);
                is_capable = timeline.timelineSemaphore;
            }
        } else if (properties.apiVersion >= VK_API_VERSION_1_3) {
            VkPhysicalDeviceMeshShaderFeaturesEXT mesh = {
                .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT,
            };
            VkPhysicalDeviceRayTracingPipelineFeaturesKHR ray_tracing = {
                .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR,
                .pNext = &mesh,
            };
            VkPhysicalDeviceRayQueryFeaturesKHR ray_query = {
                .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR,
                .pNext = &ray_tracing,
            };
            VkPhysicalDeviceAccelerationStructureFeaturesKHR acceleration = {
                .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR,
                .pNext = &ray_query,
            };
            VkPhysicalDeviceVulkan13Features features13 = {
                .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
                .pNext = &acceleration,
            };
            VkPhysicalDeviceVulkan12Features features12 = {
                .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
                .pNext = &features13,
            };
            VkPhysicalDeviceFeatures2 features = {
                .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
                .pNext = &features12,
            };
            vkGetPhysicalDeviceFeatures2(devices[i], &features);
            is_capable = (!env->has_timeline || features12.timelineSemaphore) &&
                         (!env->has_sync2 || features13.synchronization2) &&
                         (!env->has_dynamic_rendering || features13.dynamicRendering);
            is_bda = features12.bufferDeviceAddress;
            is_maintenance4 = features13.maintenance4;
            is_acceleration =
                features12.bufferDeviceAddress && acceleration.accelerationStructure &&
                ray_query.rayQuery &&
                has_device_extension(devices[i], VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) &&
                has_device_extension(devices[i], VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME) &&
                has_device_extension(devices[i], VK_KHR_RAY_QUERY_EXTENSION_NAME);
            is_ray_tracing =
                is_acceleration && ray_tracing.rayTracingPipeline &&
                has_device_extension(devices[i], VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME);
            is_mesh = features12.drawIndirectCount && mesh.meshShader && mesh.taskShader &&
                      has_device_extension(devices[i], VK_EXT_MESH_SHADER_EXTENSION_NAME);
        }

        if (!is_capable) {
            continue;
        }

        u32 families_len = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(devices[i], &families_len, GIR_NULLPTR);
        VkQueueFamilyProperties *families =
            calloc(families_len ? families_len : 1, sizeof(*families));
        vkGetPhysicalDeviceQueueFamilyProperties(devices[i], &families_len, families);
        u32 family = ~0u;
        for (u32 j = 0; j < families_len && family == ~0u; j++) {
            if (families[j].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
                family = j;
            }
        }

        // another family for compute work, preferring one that is only for compute
        u32 compute_family = ~0u;
        for (u32 j = 0; j < families_len; j++) {
            const GIR_BOOL is_compute = (families[j].queueFlags & VK_QUEUE_COMPUTE_BIT) != 0;
            const GIR_BOOL is_graphics = (families[j].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0;
            if (is_compute && j != family && (compute_family == ~0u || !is_graphics)) {
                compute_family = j;
            }
        }

        u32 transfer_family = ~0u;
        for (u32 j = 0; j < families_len && transfer_family == ~0u; j++) {
            const VkQueueFlags flags = families[j].queueFlags;
            const VkQueueFlags others = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
            if ((flags & VK_QUEUE_TRANSFER_BIT) != 0 && (flags & others) == 0) {
                transfer_family = j;
            }
        }

        free(families);
        const GIR_BOOL is_discrete = properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
        if (family == ~0u || (found && (found_discrete || !is_discrete))) {
            continue;
        }

        found = true;
        found_discrete = is_discrete;
        env->physical_device = devices[i];
        env->family = family;
        env->compute_family = compute_family;
        env->transfer_family = transfer_family;
        *has_bda = is_bda;
        *has_maintenance4 = is_maintenance4;
        *has_acceleration = is_acceleration;
        *has_ray_tracing = is_ray_tracing;
        *has_mesh = is_mesh;
    }

    free(devices);

    return found;
}

// without dynamic rendering only the render pass model runs, so validation catches its use
// 0: ready, 1: nothing to test with
static int
env_init(Env *env, EnvKind kind) {
    const GIR_BOOL is_legacy = kind == ENV_LEGACY || kind == ENV_LEGACY_NO_TIMELINE;
    const GIR_BOOL has_timeline =
        kind != ENV_LEGACY_NO_TIMELINE && kind != ENV_DYNAMIC_RENDERING_NO_TIMELINE;
    const GIR_BOOL has_dynamic_rendering = kind == ENV_DYNAMIC_RENDERING ||
                                           kind == ENV_DYNAMIC_RENDERING_SYNC1 ||
                                           kind == ENV_DYNAMIC_RENDERING_NO_TIMELINE;
    const GIR_BOOL has_sync2 = kind == ENV_DYNAMIC_RENDERING || kind == ENV_RENDER_PASS ||
                               kind == ENV_DYNAMIC_RENDERING_NO_TIMELINE;
    *env = (Env){
        .kind = kind,
        .is_legacy = is_legacy,
        .has_timeline = has_timeline,
        .has_sync2 = has_sync2,
        .has_dynamic_rendering = has_dynamic_rendering,
        .compute_family = ~0u,
        .transfer_family = ~0u,
    };
    switch (kind) {
    case ENV_DYNAMIC_RENDERING: env->label = "dynamic rendering"; break;
    case ENV_RENDER_PASS: env->label = "render pass"; break;
    case ENV_LEGACY: env->label = "legacy (Vulkan 1.1, render pass 1, sync 1)"; break;
    case ENV_DYNAMIC_RENDERING_SYNC1: env->label = "dynamic rendering, sync 1"; break;
    case ENV_LEGACY_NO_TIMELINE:
        env->label = "legacy without timelines (Vulkan 1.1, render pass 1, sync 1)";
        break;
    case ENV_DYNAMIC_RENDERING_NO_TIMELINE: env->label = "dynamic rendering, no timelines"; break;
    }

    env->model = has_dynamic_rendering
                     ? GIR_EXECUTION_MODEL_DYNAMIC_RENDERING | GIR_EXECUTION_MODEL_DESCRIPTOR_SETS
                     : GIR_EXECUTION_MODEL_RENDER_PASS | GIR_EXECUTION_MODEL_DESCRIPTOR_SETS;
    GIR_BOOL has_validation = has_instance_layer("VK_LAYER_KHRONOS_validation");
    const GIR_BOOL has_debug_utils = has_instance_extension(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    if (!has_validation) {
        printf("note: VK_LAYER_KHRONOS_validation is missing, running without validation\n");
    }

    if (!has_debug_utils) {
        printf("note: VK_EXT_debug_utils is missing, running without a messenger\n");
    }

    const char *layers[] = {"VK_LAYER_KHRONOS_validation"};
    const char *extensions[3];
    u32 extensions_len = 0;
    if (has_debug_utils) {
        extensions[extensions_len++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    }

#ifdef GIR_TEST_HAS_WINDOW
    const GIR_BOOL has_surface = has_instance_extension(VK_KHR_SURFACE_EXTENSION_NAME) &&
                                 has_instance_extension("VK_KHR_win32_surface");
    if (has_surface) {
        extensions[extensions_len++] = VK_KHR_SURFACE_EXTENSION_NAME;
        extensions[extensions_len++] = VK_KHR_WIN32_SURFACE_EXTENSION_NAME;
    }
#endif

    const VkDebugUtilsMessengerCreateInfoEXT messenger = messenger_info();
    const VkApplicationInfo app = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "test_vulkan",
        .apiVersion = is_legacy ? VK_API_VERSION_1_1 : VK_API_VERSION_1_3,
    };
    const VkInstanceCreateInfo instance_info = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pNext = has_debug_utils ? &messenger : GIR_NULLPTR,
        .pApplicationInfo = &app,
        .enabledLayerCount = has_validation ? 1 : 0,
        .ppEnabledLayerNames = layers,
        .enabledExtensionCount = extensions_len,
        .ppEnabledExtensionNames = extensions,
    };
    if (vkCreateInstance(&instance_info, GIR_NULLPTR, &env->instance) != VK_SUCCESS) {
        env->instance = VK_NULL_HANDLE;

        return 1;
    }

    if (has_debug_utils) {
        const PFN_vkCreateDebugUtilsMessengerEXT create_messenger =
            (PFN_vkCreateDebugUtilsMessengerEXT)
                vkGetInstanceProcAddr(env->instance, "vkCreateDebugUtilsMessengerEXT");
        env->destroy_messenger = (PFN_vkDestroyDebugUtilsMessengerEXT)
            vkGetInstanceProcAddr(env->instance, "vkDestroyDebugUtilsMessengerEXT");
        if (create_messenger && env->destroy_messenger) {
            create_messenger(env->instance, &messenger, GIR_NULLPTR, &env->messenger);
        }

        env->features |= GIR_VULKAN_FEATURE_DEBUG_UTILS;
    }

    GIR_BOOL has_bda = false;
    GIR_BOOL has_maintenance4 = false;
    GIR_BOOL has_acceleration = false;
    GIR_BOOL has_ray_tracing = false;
    GIR_BOOL has_mesh = false;
    if (!pick_device(
            env,
            &has_bda,
            &has_maintenance4,
            &has_acceleration,
            &has_ray_tracing,
            &has_mesh
        )) {
        return 1;
    }

#ifdef GIR_TEST_HAS_WINDOW
    // a window that is never shown, for the swapchain tests
    if (has_surface) {
        env->window = CreateWindowExA(
            0,
            "STATIC",
            "gir test",
            WS_POPUP,
            0,
            0,
            64,
            64,
            GIR_NULLPTR,
            GIR_NULLPTR,
            GetModuleHandleA(GIR_NULLPTR),
            GIR_NULLPTR
        );
        const VkWin32SurfaceCreateInfoKHR surface_info = {
            .sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR,
            .hinstance = GetModuleHandleA(GIR_NULLPTR),
            .hwnd = env->window,
        };
        VkBool32 is_supported = VK_FALSE;
        if (env->window &&
            vkCreateWin32SurfaceKHR(env->instance, &surface_info, GIR_NULLPTR, &env->surface) ==
                VK_SUCCESS &&
            vkGetPhysicalDeviceSurfaceSupportKHR(
                env->physical_device,
                env->family,
                env->surface,
                &is_supported
            ) == VK_SUCCESS) {
            env->can_present =
                is_supported &&
                has_device_extension(env->physical_device, VK_KHR_SWAPCHAIN_EXTENSION_NAME);
        }
    }
#endif

    const f32 priority = 1.0f;
    const u32 queue_families[3] = {env->family, env->compute_family, env->transfer_family};
    VkDeviceQueueCreateInfo queue_infos[3];
    u32 queue_infos_len = 0;
    for (u32 i = 0; i < 3; i++) {
        if (queue_families[i] != ~0u) {
            queue_infos[queue_infos_len++] = (VkDeviceQueueCreateInfo){
                .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
                .queueFamilyIndex = queue_families[i],
                .queueCount = 1,
                .pQueuePriorities = &priority,
            };
        }
    }

    VkPhysicalDeviceRayTracingPipelineFeaturesKHR ray_tracing_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR,
        .rayTracingPipeline = VK_TRUE,
    };
    VkPhysicalDeviceRayQueryFeaturesKHR ray_query_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR,
        .pNext = has_ray_tracing ? (void *)&ray_tracing_features : GIR_NULLPTR,
        .rayQuery = VK_TRUE,
    };
    VkPhysicalDeviceAccelerationStructureFeaturesKHR acceleration_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR,
        .pNext = &ray_query_features,
        .accelerationStructure = VK_TRUE,
    };
    VkPhysicalDeviceMeshShaderFeaturesEXT mesh_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT,
        .pNext = has_acceleration ? (void *)&acceleration_features : GIR_NULLPTR,
        .taskShader = VK_TRUE,
        .meshShader = VK_TRUE,
    };
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
        .pNext = has_mesh ? (void *)&mesh_features : mesh_features.pNext,
        .synchronization2 = has_sync2 ? VK_TRUE : VK_FALSE,
        .dynamicRendering = has_dynamic_rendering ? VK_TRUE : VK_FALSE,
        // LocalSizeId, which specialized local sizes compile to
        .maintenance4 = has_maintenance4 ? VK_TRUE : VK_FALSE,
    };
    VkPhysicalDeviceVulkan12Features features12 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
        .pNext = &features13,
        .drawIndirectCount = has_mesh ? VK_TRUE : VK_FALSE,
        .timelineSemaphore = has_timeline ? VK_TRUE : VK_FALSE,
        .bufferDeviceAddress = has_bda ? VK_TRUE : VK_FALSE,
    };
    VkPhysicalDeviceTimelineSemaphoreFeatures timeline = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES,
        .timelineSemaphore = VK_TRUE,
    };
    const char *device_extensions[7];
    u32 device_extensions_len = 0;
    if (is_legacy && has_timeline) {
        device_extensions[device_extensions_len++] = VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME;
    }

    if (env->can_present) {
        device_extensions[device_extensions_len++] = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    }

    if (has_acceleration) {
        device_extensions[device_extensions_len++] = VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME;
        device_extensions[device_extensions_len++] = VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME;
        device_extensions[device_extensions_len++] = VK_KHR_RAY_QUERY_EXTENSION_NAME;
    }

    if (has_ray_tracing) {
        device_extensions[device_extensions_len++] = VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME;
    }

    if (has_mesh) {
        device_extensions[device_extensions_len++] = VK_EXT_MESH_SHADER_EXTENSION_NAME;
    }

    const VkDeviceCreateInfo device_info = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .pNext = is_legacy ? (has_timeline ? (const void *)&timeline : GIR_NULLPTR)
                           : (const void *)&features12,
        .queueCreateInfoCount = queue_infos_len,
        .pQueueCreateInfos = queue_infos,
        .enabledExtensionCount = device_extensions_len,
        .ppEnabledExtensionNames = device_extensions,
    };
    if (vkCreateDevice(env->physical_device, &device_info, GIR_NULLPTR, &env->device) !=
        VK_SUCCESS) {
        env->device = VK_NULL_HANDLE;

        return 1;
    }

    vkGetDeviceQueue(env->device, env->family, 0, &env->queue);
    if (env->compute_family != ~0u) {
        vkGetDeviceQueue(env->device, env->compute_family, 0, &env->compute_queue);
    }

    if (env->transfer_family != ~0u) {
        vkGetDeviceQueue(env->device, env->transfer_family, 0, &env->transfer_queue);
    }

    // what the device was created with, and so what the driver may call
    if (has_timeline) {
        env->features |= GIR_VULKAN_FEATURE_TIMELINE_SEMAPHORE;
    }

    if (!is_legacy) {
        env->features |= GIR_VULKAN_FEATURE_RENDER_PASS_2;
    }

    if (has_sync2) {
        env->features |= GIR_VULKAN_FEATURE_SYNCHRONIZATION_2;
    }

    if (has_bda) {
        env->features |= GIR_VULKAN_FEATURE_BUFFER_DEVICE_ADDRESS;
    }

    if (has_mesh) {
        env->has_mesh = true;
        env->features |= GIR_VULKAN_FEATURE_MESH_SHADER;
    }

    if (has_acceleration) {
        env->has_acceleration = true;
        env->features |= GIR_VULKAN_FEATURE_ACCELERATION_STRUCTURE;
        VkPhysicalDeviceAccelerationStructurePropertiesKHR properties = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR,
        };
        VkPhysicalDeviceProperties2 properties2 = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
            .pNext = &properties,
        };
        vkGetPhysicalDeviceProperties2(env->physical_device, &properties2);
        env->scratch_alignment = properties.minAccelerationStructureScratchOffsetAlignment;
        if (has_ray_tracing) {
            env->has_ray_tracing = true;
            env->features |= GIR_VULKAN_FEATURE_RAY_TRACING_PIPELINE;
            VkPhysicalDeviceRayTracingPipelinePropertiesKHR ray_tracing = {
                .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR,
            };
            properties2.pNext = &ray_tracing;
            vkGetPhysicalDeviceProperties2(env->physical_device, &properties2);
            env->max_recursion_depth = ray_tracing.maxRayRecursionDepth;
        }

        env->accel = (AccelFns){
            .create = (PFN_vkCreateAccelerationStructureKHR)
                vkGetDeviceProcAddr(env->device, "vkCreateAccelerationStructureKHR"),
            .destroy = (PFN_vkDestroyAccelerationStructureKHR)
                vkGetDeviceProcAddr(env->device, "vkDestroyAccelerationStructureKHR"),
            .build_sizes = (PFN_vkGetAccelerationStructureBuildSizesKHR)
                vkGetDeviceProcAddr(env->device, "vkGetAccelerationStructureBuildSizesKHR"),
            .address = (PFN_vkGetAccelerationStructureDeviceAddressKHR)
                vkGetDeviceProcAddr(env->device, "vkGetAccelerationStructureDeviceAddressKHR"),
        };
    }

    return 0;
}

static void
env_free(Env *env) {
    if (env->device) {
        vkDeviceWaitIdle(env->device);
        vkDestroyDevice(env->device, GIR_NULLPTR);
    }

    if (env->messenger) {
        env->destroy_messenger(env->instance, env->messenger, GIR_NULLPTR);
    }

#ifdef GIR_TEST_HAS_WINDOW
    if (env->surface) {
        vkDestroySurfaceKHR(env->instance, env->surface, GIR_NULLPTR);
    }

    if (env->window) {
        DestroyWindow(env->window);
    }
#endif

    if (env->instance) {
        vkDestroyInstance(env->instance, GIR_NULLPTR);
    }
}

static GirVulkanContextInfo
context_info(const Env *env, GirExecutionModel model) {
    return (GirVulkanContextInfo){
        .instance = env->instance,
        .physical_device = env->physical_device,
        .device = env->device,
        .get_instance_proc_addr = vkGetInstanceProcAddr,
        .graphics = {env->queue, env->family},
        .compute = {env->compute_queue, env->compute_family},
        .transfer = {env->transfer_queue, env->transfer_family},
        .features = env->features,
        .execution_model = model,
    };
}

static GirVulkanContext *
new_context_frames(const Env *env, GirExecutionModel model, u32 frames_in_flight) {
    GirVulkanContextInfo info = context_info(env, model);
    info.frames_in_flight = frames_in_flight;
    GirVulkanContext *context = GIR_NULLPTR;
    const GirResult result = gir_vulkan_context_new(&info, &context);
    CHECK(result == GIR_SUCCESS);
    if (result != GIR_SUCCESS) {
        fprintf(stderr, "gir_vulkan_context_new failed: GirResult %d\n", (int)result);

        return GIR_NULLPTR;
    }

    return context;
}

static GirVulkanContext *
new_context(const Env *env, GirExecutionModel model) {
    return new_context_frames(env, model, 0);
}

// compiles and runs the module, then waits for the device
static GIR_BOOL
run_module(
    GirVulkanContext *context, const GirDriver *driver, const GirModule *module, GirValueId root,
    const char *what
) {
    GirProgram *program = gir_module_compile_roots(module, &driver->pipelines, 1, &root);
    CHECK(program != GIR_NULLPTR);
    if (!program) {
        fprintf(stderr, "%s: gir_module_compile_roots failed\n", what);

        return false;
    }

    const GirResult result = gir_execute(program, module, driver, GIR_NULLPTR);
    gir_program_free(program);
    CHECK(result == GIR_SUCCESS);
    if (result != GIR_SUCCESS) {
        fprintf(stderr, "%s: gir_execute failed: GirResult %d\n", what, (int)result);
        gir_vulkan_wait_idle(context);

        return false;
    }

    const GirResult idle = gir_vulkan_wait_idle(context);
    CHECK(idle == GIR_SUCCESS);

    return idle == GIR_SUCCESS;
}

// the driver struct only needs to outlive the call
static GirResult
create_persistent_buffer(GirVulkanContext *context, const GirBufferInfo *info, GirBuffer *buffer) {
    const GirDriver driver = gir_vulkan_driver(context);
    const GirAllocator persistent = gir_persistent_allocator(&driver);

    return gir_allocate_buffer(&persistent, info, buffer);
}

static void
destroy_persistent_buffer(GirVulkanContext *context, const GirBuffer *buffer) {
    const GirDriver driver = gir_vulkan_driver(context);
    const GirAllocator persistent = gir_persistent_allocator(&driver);
    gir_free_buffer(&persistent, buffer);
}

static GirResult
create_persistent_image(GirVulkanContext *context, const GirImageInfo *info, GirImage *image) {
    const GirDriver driver = gir_vulkan_driver(context);
    const GirAllocator persistent = gir_persistent_allocator(&driver);

    return gir_allocate_image(&persistent, info, image);
}

static void
destroy_persistent_image(GirVulkanContext *context, const GirImage *image) {
    const GirDriver driver = gir_vulkan_driver(context);
    const GirAllocator persistent = gir_persistent_allocator(&driver);
    gir_free_image(&persistent, image);
}

static GirModule *
begin_module(GirContext *context) {
    GirModule *module = GIR_NULLPTR;
    CHECK(gir_begin(context, &module) == GIR_SUCCESS);

    return module;
}

static GIR_BOOL
make_buffer(
    GirVulkanContext *context, u64 size, GirBufferUsage usage, GirMemoryLocation location,
    GirBuffer *buffer
) {
    const GirBufferInfo info = {.size = size, .usage = usage, .location = location};
    const GirResult result = create_persistent_buffer(context, &info, buffer);
    CHECK(result == GIR_SUCCESS);
    if (result != GIR_SUCCESS) {
        *buffer = (GirBuffer){0};

        return false;
    }

    CHECK(buffer->mapped != GIR_NULLPTR);

    return buffer->mapped != GIR_NULLPTR;
}

static GIR_BOOL
make_u32_buffer(
    GirVulkanContext *context, u32 len, GirBufferUsage usage, GirBuffer *buffer, u32 **data
) {
    if (!make_buffer(
            context,
            (u64)len * sizeof(u32),
            usage | GIR_BUFFER_USAGE_STORAGE,
            GIR_MEMORY_LOCATION_CPU_TO_GPU,
            buffer
        )) {
        return false;
    }

    *data = buffer->mapped;

    return true;
}

typedef struct Blob Blob;
struct Blob {
    void *code;
    usize size;
};

static Blob
load_shader(const char *name) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.spv", GIR_TEST_SHADER_DIR, name);
    Blob blob = {0};
    FILE *file = fopen(path, "rb");
    CHECK(file != GIR_NULLPTR);
    if (!file) {
        fprintf(stderr, "cannot open %s\n", path);

        return blob;
    }

    fseek(file, 0, SEEK_END);
    const long size = ftell(file);
    fseek(file, 0, SEEK_SET);
    blob.code = malloc(size > 0 ? (usize)size : 1);
    blob.size = fread(blob.code, 1, (usize)size, file);
    fclose(file);
    CHECK(blob.size == (usize)size);

    return blob;
}

typedef struct Compute Compute;
struct Compute {
    Blob blob;
    GirShaderInfo shader;
    GirPipelineInfo info;
};

static void
compute_load(
    Compute *compute, const char *shader, const GirDescriptorBinding *bindings, u32 bindings_len,
    u32 push_constant_size, const u32 local_size[3]
) {
    compute->blob = load_shader(shader);
    compute->shader = (GirShaderInfo){
        .stage = GIR_SHADER_STAGE_COMPUTE,
        .code = compute->blob.code,
        .code_size = compute->blob.size,
        .reflection = {
            .bindings_len = bindings_len,
            .bindings = bindings,
            .push_constant_size = push_constant_size,
            .local_size = {local_size[0], local_size[1], local_size[2]},
        },
    };
    compute->info = (GirPipelineInfo){
        .name = shader,
        .shaders_len = 1,
        .shaders = &compute->shader,
    };
}

static void
compute_free(Compute *compute) {
    free(compute->blob.code);
    *compute = (Compute){0};
}

static GirDescriptorBinding
binding(u32 set, u32 index, GirDescriptorType type, GirDescriptorUsage usage) {
    return (GirDescriptorBinding){
        .set = set,
        .binding = index,
        .type = type,
        .count = 1,
        .usage = usage,
    };
}

static GirDescriptorBinding
storage_binding(u32 set, u32 index, GirDescriptorUsage usage) {
    return binding(set, index, GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER, usage);
}

typedef struct AddPush AddPush;
struct AddPush {
    u32 add;
    u32 count;
};

static const u32 LOCAL_64[3] = {64, 1, 1};

static void
test_execution_model_bitmask(const Env *env) {
    const GirExecutionModel invalid[] = {
        GIR_EXECUTION_MODEL_DYNAMIC_RENDERING | GIR_EXECUTION_MODEL_RENDER_PASS |
            GIR_EXECUTION_MODEL_DESCRIPTOR_SETS,
        GIR_EXECUTION_MODEL_DESCRIPTOR_SETS,
        GIR_EXECUTION_MODEL_DYNAMIC_RENDERING,
    };
    for (u32 i = 0; i < ARRAY_LEN(invalid); i++) {
        const GirVulkanContextInfo info = context_info(env, invalid[i]);
        GirVulkanContext *context = GIR_NULLPTR;
        CHECK(gir_vulkan_context_new(&info, &context) == GIR_ERROR_UNSUPPORTED);
        CHECK(context == GIR_NULLPTR);
        if (context) {
            gir_vulkan_context_free(context);
        }
    }

    GirVulkanContext *context = new_context(env, GIR_EXECUTION_MODEL_NONE);
    if (context) {
        const GirDriver driver = gir_vulkan_driver(context);
        CHECK(
            driver.execution_model ==
            (GIR_EXECUTION_MODEL_DYNAMIC_RENDERING | GIR_EXECUTION_MODEL_DESCRIPTOR_SETS)
        );
        gir_vulkan_context_free(context);
    }
}

static void
test_pipeline_registry(const Env *env) {
    GirVulkanContext *context = new_context(env, GIR_EXECUTION_MODEL_NONE);
    if (!context) {
        return;
    }

    const GirDriver driver = gir_vulkan_driver(context);
    const GirDescriptorBinding bindings[] = {
        storage_binding(0, 0, GIR_DESCRIPTOR_USAGE_READ_WRITE),
    };
    Compute compute;
    compute_load(&compute, "add.comp", bindings, 1, sizeof(AddPush), LOCAL_64);

    GirPipelineId id = GIR_INVALID_PIPELINE;
    CHECK(driver.create_pipeline(driver.user, &compute.info, &id) == GIR_SUCCESS);
    CHECK(id != GIR_INVALID_PIPELINE);
    u32 len = 0;
    const GirDescriptorBinding *reflected =
        driver.pipelines.bindings(driver.pipelines.user, id, &len);
    CHECK(reflected != GIR_NULLPTR && len == 1);
    if (reflected && len == 1) {
        CHECK(reflected[0].set == 0 && reflected[0].binding == 0);
        CHECK(reflected[0].type == GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        CHECK(reflected[0].access != GIR_ACCESS_EMPTY);
    }

    u32 set = 0;
    CHECK(!driver.pipelines.bindless_set(driver.pipelines.user, id, &set));

    // a workgroup size of 0
    GirShaderInfo shader = compute.shader;
    shader.reflection.local_size[1] = 0;
    GirPipelineInfo info = compute.info;
    info.shaders = &shader;
    GirPipelineId rejected = GIR_INVALID_PIPELINE;
    CHECK(driver.create_pipeline(driver.user, &info, &rejected) == GIR_ERROR_INVALID_PIPELINE);

    // a bindless set without the execution model
    info = compute.info;
    info.has_bindless_set = true;
    info.bindless_set = 1;
    info.bindless = (GirExternalDescriptorSet){.layout = 1, .handle = 1};
    CHECK(driver.create_pipeline(driver.user, &info, &rejected) == GIR_ERROR_UNSUPPORTED);

    // compute with a vertex stage
    const GirShaderInfo mixed[] = {
        compute.shader,
        {.stage = GIR_SHADER_STAGE_VERTEX,
         .code = compute.blob.code,
         .code_size = compute.blob.size},
    };
    info = compute.info;
    info.shaders_len = 2;
    info.shaders = mixed;
    CHECK(driver.create_pipeline(driver.user, &info, &rejected) == GIR_ERROR_INVALID_PIPELINE);

    // an array of descriptors outside a bindless set
    GirDescriptorBinding array = bindings[0];
    array.count = 4;
    shader = compute.shader;
    shader.reflection.bindings = &array;
    info = compute.info;
    info.shaders = &shader;
    CHECK(driver.create_pipeline(driver.user, &info, &rejected) == GIR_ERROR_UNSUPPORTED);

    // destroying frees the id for the next pipeline
    driver.destroy_pipeline(driver.user, id);
    CHECK(driver.pipelines.bindings(driver.pipelines.user, id, &len) == GIR_NULLPTR);
    CHECK(!driver.pipelines.bindless_set(driver.pipelines.user, id, &set));
    GirPipelineId again = GIR_INVALID_PIPELINE;
    CHECK(driver.create_pipeline(driver.user, &compute.info, &again) == GIR_SUCCESS);
    CHECK(again == id);
    driver.destroy_pipeline(driver.user, again);

    compute_free(&compute);
    gir_vulkan_context_free(context);
}

// checks values[i] == i + add below count, and tail afterwards
static void
check_added(const u32 *values, u32 len, u32 count, u32 add, u32 tail, const char *what) {
    u32 wrong = 0;
    for (u32 i = 0; i < len; i++) {
        const u32 expected = i < count ? i + add : tail;
        if (values[i] != expected && wrong++ < 4) {
            fprintf(stderr, "%s: values[%u] = %u, expected %u\n", what, i, values[i], expected);
        }
    }

    CHECK(wrong == 0);
}

enum DispatchKind {
    DISPATCH_INVOCATIONS,
    DISPATCH_GROUPS,
    DISPATCH_SPECIALIZED,
    DISPATCH_INDIRECT,
};
typedef enum DispatchKind DispatchKind;

// adds a push constant to the first ELEMENTS values of a longer buffer, dispatched four ways
static void
run_add(const Env *env, DispatchKind kind, const char *name) {
    char what[128];
    snprintf(what, sizeof(what), "%s: %s", env->label, name);
    GirVulkanContext *context = new_context(env, env->model);
    if (!context) {
        return;
    }

    const GirDriver driver = gir_vulkan_driver(context);
    const GirDescriptorBinding bindings[] = {
        storage_binding(0, 0, GIR_DESCRIPTOR_USAGE_READ_WRITE),
    };
    const GIR_BOOL is_specialized = kind == DISPATCH_SPECIALIZED;
    Compute compute;
    compute_load(
        &compute,
        is_specialized ? "add_spec.comp" : "add.comp",
        bindings,
        1,
        sizeof(AddPush),
        LOCAL_64
    );
    if (is_specialized) {
        compute.shader.reflection.local_size_spec_mask = 1;
        compute.shader.reflection.local_size_spec_ids[0] = 0;
    }

    GirPipelineId pipeline = GIR_INVALID_PIPELINE;
    CHECK(driver.create_pipeline(driver.user, &compute.info, &pipeline) == GIR_SUCCESS);

    const u32 len = ELEMENTS + 200;
    const u32 tail = 0xDEADBEEFu;
    GirBuffer buffer = {0};
    u32 *values = GIR_NULLPTR;
    GirBuffer indirect = {0};
    u32 *groups = GIR_NULLPTR;
    GIR_BOOL ok = pipeline != GIR_INVALID_PIPELINE &&
                  make_u32_buffer(context, len, GIR_BUFFER_USAGE_NONE, &buffer, &values);
    if (ok && kind == DISPATCH_INDIRECT) {
        ok = make_u32_buffer(context, 3, GIR_BUFFER_USAGE_INDIRECT, &indirect, &groups);
    }

    if (ok) {
        for (u32 i = 0; i < len; i++) {
            values[i] = i < ELEMENTS ? i : tail;
        }

        if (groups) {
            groups[0] = (ELEMENTS + 63) / 64;
            groups[1] = 1;
            groups[2] = 1;
        }

        const AddPush push = {.add = 7, .count = ELEMENTS};
        GirModule *module = gir_module_new();
        const GirValueId value = gir_ssa_import_buffer(module, &buffer, GIR_ACCESS_NONE);
        GirResourceAccess attachments[2] = {{value, GIR_ACCESS_COMPUTE_RW}};
        u32 attachments_len = 1;
        if (groups) {
            attachments[1] = (GirResourceAccess){
                gir_ssa_import_buffer(module, &indirect, GIR_ACCESS_NONE),
                GIR_ACCESS_INDIRECT_READ
            };
            attachments_len = 2;
        }

        gir_ssa_begin_compute(module, attachments, attachments_len);
        gir_bind_compute_pipeline(module, pipeline);
        gir_ssa_bind_buffer(module, 0, 0, value);
        gir_push_constant_bytes(module, 0, sizeof(push), &push);
        if (is_specialized) {
            const GirSpecValue size = {.kind = GIR_SPEC_VALUE_U32, .as_u32 = 128};
            gir_specialize(module, 0, &size);
        }

        switch (kind) {
        case DISPATCH_GROUPS: gir_dispatch(module, (ELEMENTS + 63) / 64, 1, 1); break;
        case DISPATCH_INDIRECT:
            gir_ssa_dispatch_indirect(module, attachments[1].resource, 0);
            break;
        default: gir_dispatch_invocations(module, ELEMENTS, 1, 1); break;
        }

        GirValueId ends[2];
        gir_ssa_end_compute(module, ends);
        if (run_module(context, &driver, module, ends[0], what)) {
            check_added(values, len, ELEMENTS, push.add, tail, what);
        }

        gir_module_free(module);
    }

    if (groups) {
        destroy_persistent_buffer(context, &indirect);
    }

    if (values) {
        destroy_persistent_buffer(context, &buffer);
    }

    if (pipeline != GIR_INVALID_PIPELINE) {
        driver.destroy_pipeline(driver.user, pipeline);
    }

    compute_free(&compute);
    gir_vulkan_context_free(context);
}

static void
test_compute_dispatch(const Env *env) {
    run_add(env, DISPATCH_INVOCATIONS, "invocations");
}

static void
test_explicit_groups(const Env *env) {
    run_add(env, DISPATCH_GROUPS, "explicit groups");
}

static void
test_specialized_local_size(const Env *env) {
    if (env->is_legacy) {
        printf("note: %s: skipping specialized local size, it needs maintenance4\n", env->label);

        return;
    }

    run_add(env, DISPATCH_SPECIALIZED, "specialized local size");
}

static void
test_indirect_dispatch(const Env *env) {
    run_add(env, DISPATCH_INDIRECT, "indirect dispatch");
}

#define IMAGE_SIZE 16u

static void
test_storage_image(const Env *env) {
    GirVulkanContext *context = new_context(env, env->model);
    if (!context) {
        return;
    }

    const GirDriver driver = gir_vulkan_driver(context);
    const GirDescriptorBinding bindings[] = {
        binding(0, 0, GIR_DESCRIPTOR_TYPE_STORAGE_IMAGE, GIR_DESCRIPTOR_USAGE_READ_WRITE),
    };
    const u32 local_size[3] = {8, 8, 1};
    Compute compute;
    compute_load(&compute, "image.comp", bindings, 1, 0, local_size);
    GirPipelineId pipeline = GIR_INVALID_PIPELINE;
    CHECK(driver.create_pipeline(driver.user, &compute.info, &pipeline) == GIR_SUCCESS);

    GirBuffer buffer;
    const u64 bytes = (u64)IMAGE_SIZE * IMAGE_SIZE * 4;
    if (pipeline != GIR_INVALID_PIPELINE && make_buffer(
                                                context,
                                                bytes,
                                                GIR_BUFFER_USAGE_TRANSFER_DST,
                                                GIR_MEMORY_LOCATION_GPU_TO_CPU,
                                                &buffer
                                            )) {
        u8 *pixels = buffer.mapped;
        memset(pixels, 0xCD, bytes);

        GirModule *module = gir_module_new();
        const GirImageInfo image_info = {
            .extent = {IMAGE_SIZE, IMAGE_SIZE, 1},
            .format = GIR_FORMAT_RGBA8_UNORM,
            .usage = GIR_IMAGE_USAGE_STORAGE | GIR_IMAGE_USAGE_TRANSFER_SRC,
            .image_type = GIR_IMAGE_TYPE_2D,
            .view_type = GIR_IMAGE_VIEW_TYPE_2D,
            .mip_levels = 1,
            .array_layers = 1,
            .samples = GIR_SAMPLES_1,
            .location = GIR_MEMORY_LOCATION_GPU_ONLY,
        };
        const GirValueId image = gir_ssa_transient_image(module, &image_info);
        const GirValueId output = gir_ssa_import_buffer(module, &buffer, GIR_ACCESS_NONE);
        const GirResourceAccess attachments[] = {{image, GIR_ACCESS_COMPUTE_RW}};
        gir_ssa_begin_compute(module, attachments, 1);
        gir_bind_compute_pipeline(module, pipeline);
        gir_ssa_bind_image(module, 0, 0, image);
        gir_dispatch_invocations(module, IMAGE_SIZE, IMAGE_SIZE, 1);
        GirValueId written;
        gir_ssa_end_compute(module, &written);
        const GirValueId copied = gir_ssa_copy_image_to_buffer(module, written, output);
        if (run_module(context, &driver, module, copied, "storage image")) {
            u32 wrong = 0;
            for (u32 y = 0; y < IMAGE_SIZE; y++) {
                for (u32 x = 0; x < IMAGE_SIZE; x++) {
                    const u8 *pixel = pixels + (y * IMAGE_SIZE + x) * 4;
                    wrong +=
                        pixel[0] != x || pixel[1] != y || pixel[2] != (x ^ y) || pixel[3] != 255;
                }
            }

            CHECK(wrong == 0);
            if (wrong) {
                fprintf(stderr, "storage image: %u wrong pixels\n", wrong);
            }
        }

        gir_module_free(module);
        destroy_persistent_buffer(context, &buffer);
    }

    if (pipeline != GIR_INVALID_PIPELINE) {
        driver.destroy_pipeline(driver.user, pipeline);
    }

    compute_free(&compute);
    gir_vulkan_context_free(context);
}

typedef struct UserSet UserSet;
struct UserSet {
    VkDescriptorSetLayout layout;
    VkDescriptorPool pool;
    VkDescriptorSet set;
};

// storage buffers at bindings 0..buffers_len, written by the user with raw Vulkan
static GIR_BOOL
user_set_new(const Env *env, const GirBuffer *buffers, u32 buffers_len, UserSet *out) {
    *out = (UserSet){0};
    VkDescriptorSetLayoutBinding layout_bindings[2];
    VkDescriptorBufferInfo infos[2];
    VkWriteDescriptorSet writes[2];
    for (u32 i = 0; i < buffers_len; i++) {
        layout_bindings[i] = (VkDescriptorSetLayoutBinding){
            .binding = i,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
        };
    }

    const VkDescriptorSetLayoutCreateInfo layout_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = buffers_len,
        .pBindings = layout_bindings,
    };
    const VkDescriptorPoolSize pool_size = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, buffers_len};
    const VkDescriptorPoolCreateInfo pool_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 1,
        .poolSizeCount = 1,
        .pPoolSizes = &pool_size,
    };
    if (vkCreateDescriptorSetLayout(env->device, &layout_info, GIR_NULLPTR, &out->layout) !=
            VK_SUCCESS ||
        vkCreateDescriptorPool(env->device, &pool_info, GIR_NULLPTR, &out->pool) != VK_SUCCESS) {
        CHECK(!"user descriptor set layout and pool");

        return false;
    }

    const VkDescriptorSetAllocateInfo alloc_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = out->pool,
        .descriptorSetCount = 1,
        .pSetLayouts = &out->layout,
    };
    if (vkAllocateDescriptorSets(env->device, &alloc_info, &out->set) != VK_SUCCESS) {
        CHECK(!"user descriptor set allocation");

        return false;
    }

    for (u32 i = 0; i < buffers_len; i++) {
        infos[i] = (VkDescriptorBufferInfo){
            gir_vulkan_buffer_handle(&buffers[i]),
            buffers[i].offset,
            buffers[i].size
        };
        writes[i] = (VkWriteDescriptorSet){
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = out->set,
            .dstBinding = i,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .pBufferInfo = &infos[i],
        };
    }

    vkUpdateDescriptorSets(env->device, buffers_len, writes, 0, GIR_NULLPTR);

    return true;
}

static void
user_set_free(const Env *env, UserSet *set) {
    if (set->pool) {
        vkDestroyDescriptorPool(env->device, set->pool, GIR_NULLPTR);
    }

    if (set->layout) {
        vkDestroyDescriptorSetLayout(env->device, set->layout, GIR_NULLPTR);
    }

    *set = (UserSet){0};
}

static GirExternalDescriptorSet
external_set(const UserSet *set) {
    return (GirExternalDescriptorSet){
        .layout = (u64)(uintptr_t)set->layout,
        .handle = (u64)(uintptr_t)set->set,
    };
}

#define BINDLESS_ELEMENTS 128u

static void
bindless_mixed(const Env *env, GirVulkanContext *context, const GirDriver *driver) {
    GirBuffer src = {0};
    GirBuffer dst = {0};
    u32 *src_data = GIR_NULLPTR;
    u32 *dst_data = GIR_NULLPTR;
    const GIR_BOOL has_src =
        make_u32_buffer(context, BINDLESS_ELEMENTS, GIR_BUFFER_USAGE_NONE, &src, &src_data);
    const GIR_BOOL has_dst =
        make_u32_buffer(context, BINDLESS_ELEMENTS, GIR_BUFFER_USAGE_NONE, &dst, &dst_data);
    UserSet user = {0};
    Compute compute = {0};
    GirPipelineId pipeline = GIR_INVALID_PIPELINE;
    if (has_src && has_dst && user_set_new(env, &src, 1, &user)) {
        const GirDescriptorBinding bindings[] = {
            storage_binding(0, 0, GIR_DESCRIPTOR_USAGE_READ_WRITE),
            storage_binding(1, 0, GIR_DESCRIPTOR_USAGE_READ),
        };
        compute_load(&compute, "bindless_mixed.comp", bindings, 2, sizeof(u32), LOCAL_64);
        compute.info.has_bindless_set = true;
        compute.info.bindless_set = 1;
        compute.info.bindless = external_set(&user);
        CHECK(driver->create_pipeline(driver->user, &compute.info, &pipeline) == GIR_SUCCESS);
    }

    if (pipeline != GIR_INVALID_PIPELINE) {
        u32 set = 0;
        CHECK(driver->pipelines.bindless_set(driver->pipelines.user, pipeline, &set));
        CHECK(set == 1);

        for (u32 i = 0; i < BINDLESS_ELEMENTS; i++) {
            src_data[i] = i + 3;
            dst_data[i] = 0;
        }

        GirModule *module = gir_module_new();
        const GirValueId value = gir_ssa_import_buffer(module, &dst, GIR_ACCESS_NONE);
        const GirResourceAccess attachments[] = {{value, GIR_ACCESS_COMPUTE_RW}};
        const u32 count = BINDLESS_ELEMENTS;
        gir_ssa_begin_compute(module, attachments, 1);
        gir_bind_compute_pipeline(module, pipeline);
        gir_ssa_bind_buffer(module, 0, 0, value);
        gir_push_constant_bytes(module, 0, sizeof(count), &count);
        gir_dispatch_invocations(module, BINDLESS_ELEMENTS, 1, 1);
        GirValueId end;
        gir_ssa_end_compute(module, &end);
        if (run_module(context, driver, module, end, "bindless mixed with descriptor sets")) {
            u32 wrong = 0;
            for (u32 i = 0; i < BINDLESS_ELEMENTS; i++) {
                wrong += dst_data[i] != (i + 3) * 2;
            }

            CHECK(wrong == 0);
            if (wrong) {
                fprintf(stderr, "bindless mixed: %u wrong values\n", wrong);
            }
        }

        gir_module_free(module);
        driver->destroy_pipeline(driver->user, pipeline);
    }

    compute_free(&compute);
    user_set_free(env, &user);
    if (has_dst) {
        destroy_persistent_buffer(context, &dst);
    }

    if (has_src) {
        destroy_persistent_buffer(context, &src);
    }
}

// every descriptor is in the user's set and dst is only an attachment, so the graph sees the write
static void
bindless_only(const Env *env, GirVulkanContext *context, const GirDriver *driver) {
    GirBuffer buffers[2] = {0};
    u32 *data[2] = {GIR_NULLPTR, GIR_NULLPTR};
    const GIR_BOOL has_src =
        make_u32_buffer(context, 64, GIR_BUFFER_USAGE_NONE, &buffers[0], &data[0]);
    const GIR_BOOL has_dst =
        make_u32_buffer(context, 64, GIR_BUFFER_USAGE_NONE, &buffers[1], &data[1]);
    UserSet user = {0};
    Compute compute = {0};
    GirPipelineId pipeline = GIR_INVALID_PIPELINE;
    if (has_src && has_dst && user_set_new(env, buffers, 2, &user)) {
        const GirDescriptorBinding bindings[] = {
            storage_binding(1, 0, GIR_DESCRIPTOR_USAGE_READ),
            storage_binding(1, 1, GIR_DESCRIPTOR_USAGE_READ_WRITE),
        };
        compute_load(&compute, "bindless_only.comp", bindings, 2, 0, LOCAL_64);
        compute.info.has_bindless_set = true;
        compute.info.bindless_set = 1;
        compute.info.bindless = external_set(&user);
        CHECK(driver->create_pipeline(driver->user, &compute.info, &pipeline) == GIR_SUCCESS);
    }

    if (pipeline != GIR_INVALID_PIPELINE) {
        for (u32 i = 0; i < 64; i++) {
            data[0][i] = 100 + i;
            data[1][i] = 0;
        }

        GirModule *module = gir_module_new();
        const GirValueId value = gir_ssa_import_buffer(module, &buffers[1], GIR_ACCESS_NONE);
        const GirResourceAccess attachments[] = {{value, GIR_ACCESS_COMPUTE_RW}};
        gir_ssa_begin_compute(module, attachments, 1);
        gir_bind_compute_pipeline(module, pipeline);
        gir_dispatch(module, 1, 1, 1);
        GirValueId end;
        gir_ssa_end_compute(module, &end);
        if (run_module(context, driver, module, end, "bindless only")) {
            u32 wrong = 0;
            for (u32 i = 0; i < 64; i++) {
                wrong += data[1][i] != 101 + i;
            }

            CHECK(wrong == 0);
            if (wrong) {
                fprintf(stderr, "bindless only: %u wrong values\n", wrong);
            }
        }

        gir_module_free(module);
        driver->destroy_pipeline(driver->user, pipeline);
    }

    compute_free(&compute);
    user_set_free(env, &user);
    if (has_dst) {
        destroy_persistent_buffer(context, &buffers[1]);
    }

    if (has_src) {
        destroy_persistent_buffer(context, &buffers[0]);
    }
}

static void
test_bindless(const Env *env) {
    GirVulkanContext *context = new_context(env, env->model | GIR_EXECUTION_MODEL_BINDLESS);
    if (!context) {
        return;
    }

    const GirDriver driver = gir_vulkan_driver(context);
    bindless_mixed(env, context, &driver);
    bindless_only(env, context, &driver);
    gir_vulkan_context_free(context);
}

// graphics

#define TARGET_SIZE 64u

typedef struct Rgba Rgba;
struct Rgba {
    u8 r;
    u8 g;
    u8 b;
    u8 a;
};

typedef struct PixelCheck PixelCheck;
struct PixelCheck {
    u32 x;
    u32 y;
    Rgba color;
};

static const Rgba CLEAR_COLOR = {0, 0, 255, 255};
static const Rgba RED = {255, 0, 0, 255};
static const Rgba GREEN = {0, 255, 0, 255};
static const f32 RED_F[4] = {1, 0, 0, 1};
static const f32 GREEN_F[4] = {0, 1, 0, 1};

static void
verify_pixels(const u8 *pixels, const PixelCheck *checks, u32 len, const char *what) {
    u32 wrong = 0;
    for (u32 i = 0; i < len; i++) {
        const u8 *pixel = pixels + (checks[i].y * TARGET_SIZE + checks[i].x) * 4;
        const Rgba color = checks[i].color;
        if (pixel[0] != color.r || pixel[1] != color.g || pixel[2] != color.b ||
            pixel[3] != color.a) {
            wrong++;
            fprintf(
                stderr,
                "%s: pixel (%u, %u) is %u,%u,%u,%u, expected %u,%u,%u,%u\n",
                what,
                checks[i].x,
                checks[i].y,
                pixel[0],
                pixel[1],
                pixel[2],
                pixel[3],
                color.r,
                color.g,
                color.b,
                color.a
            );
        }
    }

    CHECK(wrong == 0);
}

// the fragment color and the offset the vertex stage adds to its positions
typedef struct Push Push;
struct Push {
    f32 color[4];
    f32 offset[4];
};

static Push
make_push(const f32 color[4], f32 offset_x, f32 offset_y) {
    return (Push){
        .color = {color[0], color[1], color[2], color[3]},
        .offset = {offset_x, offset_y, 0, 0},
    };
}

// a graphics test shader and the interface its reflection reports
typedef struct GfxShader GfxShader;
struct GfxShader {
    const char *name;
    const GirDescriptorBinding *bindings;
    u32 bindings_len;
    u32 push_constant_size;
};

static const GfxShader TRI_VERT = {.name = "tri.vert", .push_constant_size = sizeof(Push)};
static const GfxShader COLOR_FRAG = {.name = "color.frag", .push_constant_size = sizeof(Push)};

typedef struct Gfx Gfx;
struct Gfx {
    GirVulkanContext *context;
    GirDriver driver;
    GirPipelineId pipeline;
    // a mesh pipeline has a task and a mesh stage instead of the vertex one
    Blob task;
    Blob vertex;
    Blob fragment;
    GirBuffer readback;
    u8 *pixels;
};

static void
gfx_free(Gfx *gfx) {
    if (gfx->pixels) {
        destroy_persistent_buffer(gfx->context, &gfx->readback);
    }

    if (gfx->context && gfx->pipeline != GIR_INVALID_PIPELINE) {
        gfx->driver.destroy_pipeline(gfx->driver.user, gfx->pipeline);
    }

    free(gfx->task.code);
    free(gfx->vertex.code);
    free(gfx->fragment.code);
    if (gfx->context) {
        gir_vulkan_context_free(gfx->context);
    }

    *gfx = (Gfx){0};
}

static GirShaderInfo
gfx_shader(GirShaderStage stage, const Blob *blob, const GfxShader *shader) {
    return (GirShaderInfo){
        .stage = stage,
        .code = blob->code,
        .code_size = blob->size,
        .reflection = {
            .bindings_len = shader->bindings_len,
            .bindings = shader->bindings,
            .push_constant_size = shader->push_constant_size,
        },
    };
}

// the pipeline and the buffer that pictures are read back from
static GIR_BOOL
gfx_create(Gfx *gfx, const GirPipelineInfo *info) {
    const GirResult result = gfx->driver.create_pipeline(gfx->driver.user, info, &gfx->pipeline);
    CHECK(result == GIR_SUCCESS);
    if (result != GIR_SUCCESS) {
        fprintf(stderr, "%s: create_pipeline failed: GirResult %d\n", info->name, (int)result);
        gfx->pipeline = GIR_INVALID_PIPELINE;

        return false;
    }

    if (!make_buffer(
            gfx->context,
            TARGET_SIZE * TARGET_SIZE * 4,
            GIR_BUFFER_USAGE_TRANSFER_DST,
            GIR_MEMORY_LOCATION_GPU_TO_CPU,
            &gfx->readback
        )) {
        return false;
    }

    gfx->pixels = gfx->readback.mapped;

    return true;
}

// a pipeline of the two shaders, one vec3 position per vertex laid out from the vertex inputs
static GIR_BOOL
gfx_new(
    Gfx *gfx, const Env *env, GirExecutionModel model, const GfxShader *vertex,
    const GfxShader *fragment
) {
    *gfx = (Gfx){.pipeline = GIR_INVALID_PIPELINE};
    gfx->context = new_context(env, model);
    if (!gfx->context) {
        return false;
    }

    gfx->driver = gir_vulkan_driver(gfx->context);
    gfx->vertex = load_shader(vertex->name);
    gfx->fragment = load_shader(fragment->name);
    const GirVertexInput inputs[] = {{.location = 0, .format = GIR_FORMAT_RGB32_FLOAT}};
    GirShaderInfo shaders[] = {
        gfx_shader(GIR_SHADER_STAGE_VERTEX, &gfx->vertex, vertex),
        gfx_shader(GIR_SHADER_STAGE_FRAGMENT, &gfx->fragment, fragment),
    };
    shaders[0].reflection.vertex_inputs_len = ARRAY_LEN(inputs);
    shaders[0].reflection.vertex_inputs = inputs;
    const GirPipelineInfo info = {
        .name = fragment->name,
        .shaders_len = ARRAY_LEN(shaders),
        .shaders = shaders,
    };

    return gfx_create(gfx, &info);
}

// copies the rendered image to the readback buffer and returns the value that keeps it
static GirValueId
gfx_copy(Gfx *gfx, GirModule *module, GirValueId image) {
    memset(gfx->pixels, 0xCD, TARGET_SIZE * TARGET_SIZE * 4);
    const GirValueId output = gir_ssa_import_buffer(module, &gfx->readback, GIR_ACCESS_NONE);

    return gir_ssa_copy_image_to_buffer(module, image, output);
}

static GIR_BOOL
gfx_run(Gfx *gfx, const GirModule *module, GirValueId root, const char *what) {
    return run_module(gfx->context, &gfx->driver, module, root, what);
}

// the view is the part after the garbage, so its offset is nonzero
static GIR_BOOL
upload(
    GirVulkanContext *context, GirBufferUsage usage, const void *data, usize size, usize lead,
    GirBuffer *whole, GirBuffer *view
) {
    if (!make_buffer(context, lead + size, usage, GIR_MEMORY_LOCATION_CPU_TO_GPU, whole)) {
        return false;
    }

    u8 *mapped = whole->mapped;
    memset(mapped, 0xFF, lead);
    memcpy(mapped + lead, data, size);
    *view = *whole;
    view->offset += lead;
    view->size = size;

    return true;
}

static void
free_upload(GirVulkanContext *context, const GirBuffer *buffer) {
    if (buffer->size) {
        destroy_persistent_buffer(context, buffer);
    }
}

static GirValueId
transient_target(GirModule *module, GirFormat format, GirImageUsage usage) {
    const GirImageInfo info = {
        .extent = {TARGET_SIZE, TARGET_SIZE, 1},
        .format = format,
        .usage = usage,
        .image_type = GIR_IMAGE_TYPE_2D,
        .view_type = GIR_IMAGE_VIEW_TYPE_2D,
        .mip_levels = 1,
        .array_layers = 1,
        .samples = GIR_SAMPLES_1,
        .location = GIR_MEMORY_LOCATION_GPU_ONLY,
    };

    return gir_ssa_transient_image(module, &info);
}

static GirValueId
color_target(GirModule *module) {
    return transient_target(
        module,
        GIR_FORMAT_RGBA8_UNORM,
        GIR_IMAGE_USAGE_COLOR_ATTACHMENT | GIR_IMAGE_USAGE_TRANSFER_SRC
    );
}

static GirValueId
cleared_color(GirModule *module, GirValueId image) {
    const GirClearValue clear = {.color_f32 = {0, 0, 1, 1}};

    return gir_ssa_clear(module, image, &clear);
}

static void
set_cull_back(GirModule *module, GirFrontFace front_face) {
    const GirRasterizationState rasterization = {
        .cull_mode = GIR_CULL_MODE_BACK,
        .front_face = front_face,
    };
    gir_set_rasterization(module, &rasterization);
}

static void
push(GirModule *module, const Push *constants) {
    gir_push_constant_bytes(module, 0, sizeof(*constants), constants);
}

// opens a pass that renders into one color attachment with culling on
static void
begin_color_pass(const Gfx *gfx, GirModule *module, GirValueId image, GirFrontFace front_face) {
    const GirResourceAccess attachments[] = {{image, GIR_ACCESS_COLOR_RW}};
    gir_ssa_begin_rendering(module, attachments, 1);
    gir_bind_graphics_pipeline(module, gfx->pipeline);
    set_cull_back(module, front_face);
}

// an asymmetric triangle with corners at pixels (8, 8), (56, 16) and (16, 56)
static const f32 TRIANGLE[9] = {-0.75f, -0.75f, 0, 0.75f, -0.5f, 0, -0.5f, 0.75f, 0};

static void
triangle_pixels(const u8 *pixels, Rgba color, const char *what) {
    const PixelCheck checks[] = {
        {26, 26, color},
        {40, 20, color},
        {20, 40, color},
        {10, 10, color},
        {50, 50, CLEAR_COLOR},
        {4, 4, CLEAR_COLOR},
        {60, 60, CLEAR_COLOR},
        {60, 8, CLEAR_COLOR},
        {4, 60, CLEAR_COLOR},
        {30, 60, CLEAR_COLOR},
        {56, 40, CLEAR_COLOR},
    };
    verify_pixels(pixels, checks, ARRAY_LEN(checks), what);
}

// clockwise in clip space numbers is the front face under Vulkan, so the other face culls it
static void
case_triangle(
    const Env *env, GirExecutionModel model, const char *label, GirFrontFace front_face,
    GIR_BOOL is_visible, usize lead
) {
    char what[128];
    snprintf(
        current_env,
        sizeof(current_env),
        "%s: triangle (%s, lead %u)",
        label,
        is_visible ? "drawn" : "culled",
        (u32)lead
    );
    Gfx gfx;
    GirBuffer whole = {0};
    GirBuffer view = {0};
    if (gfx_new(&gfx, env, model, &TRI_VERT, &COLOR_FRAG) && upload(
                                                                 gfx.context,
                                                                 GIR_BUFFER_USAGE_VERTEX,
                                                                 TRIANGLE,
                                                                 sizeof(TRIANGLE),
                                                                 lead,
                                                                 &whole,
                                                                 &view
                                                             )) {
        GirModule *module = gir_module_new();
        const GirValueId vertices = gir_ssa_import_buffer(module, &view, GIR_ACCESS_HOST_WRITE);
        begin_color_pass(&gfx, module, cleared_color(module, color_target(module)), front_face);
        gir_ssa_bind_vertex_buffer(module, 0, vertices, 0);
        const Push constants = make_push(RED_F, 0, 0);
        push(module, &constants);
        gir_draw(module, 3, 1);
        GirValueId rendered;
        gir_ssa_end_rendering(module, &rendered);
        if (gfx_run(&gfx, module, gfx_copy(&gfx, module, rendered), what)) {
            triangle_pixels(gfx.pixels, is_visible ? RED : CLEAR_COLOR, what);
        }

        gir_module_free(module);
        free_upload(gfx.context, &whole);
    }

    gfx_free(&gfx);
}

#define MAPPED_FRAMES 6u

// a frame's vertices, the triangle as drawn or wound the other way so culling drops it
static GIR_BOOL
mapped_is_visible(u32 frame) {
    return frame % 3 != 1;
}

// frames drawing vertices from mapped transient buffers, submitted back to back on the ring
// a slot recycled before its frame ran would show another frame's winding
static void
case_mapped_vertices(const Env *env, GirExecutionModel model, const char *label) {
    char what[160];
    snprintf(what, sizeof(what), "%s: mapped vertices", label);
    snprintf(current_env, sizeof(current_env), "%s", what);
    Gfx gfx;
    GirBuffer readbacks[MAPPED_FRAMES];
    memset(readbacks, 0, sizeof(readbacks));
    u32 readbacks_len = 0;
    GirContext *context = GIR_NULLPTR;
    if (gfx_new(&gfx, env, model, &TRI_VERT, &COLOR_FRAG)) {
        context = gir_context_new(&gfx.driver);
        CHECK(context != GIR_NULLPTR);
    }

    while (context && readbacks_len < MAPPED_FRAMES &&
           make_buffer(
               gfx.context,
               TARGET_SIZE * TARGET_SIZE * 4,
               GIR_BUFFER_USAGE_TRANSFER_DST,
               GIR_MEMORY_LOCATION_GPU_TO_CPU,
               &readbacks[readbacks_len]
           )) {
        memset(readbacks[readbacks_len].mapped, 0xCD, TARGET_SIZE * TARGET_SIZE * 4);
        readbacks_len++;
    }

    const GirImageInfo target_info = {
        .extent = {TARGET_SIZE, TARGET_SIZE, 1},
        .format = GIR_FORMAT_RGBA8_UNORM,
        .usage = GIR_IMAGE_USAGE_COLOR_ATTACHMENT | GIR_IMAGE_USAGE_TRANSFER_SRC,
        .image_type = GIR_IMAGE_TYPE_2D,
        .view_type = GIR_IMAGE_VIEW_TYPE_2D,
        .mip_levels = 1,
        .array_layers = 1,
        .samples = GIR_SAMPLES_1,
        .location = GIR_MEMORY_LOCATION_GPU_ONLY,
    };
    const GirClearValue clear = {.color_f32 = {0, 0, 1, 1}};
    const Push constants = make_push(RED_F, 0, 0);
    GIR_BOOL is_submitted = readbacks_len == MAPPED_FRAMES;
    for (u32 i = 0; is_submitted && i < MAPPED_FRAMES; i++) {
        GirModule *module = GIR_NULLPTR;
        const GirResult begun = gir_begin(context, &module);
        CHECK(begun == GIR_SUCCESS);
        if (begun != GIR_SUCCESS) {
            is_submitted = false;
            break;
        }

        const GirAllocator frame = gir_frame_allocator(context);
        // a pad of another size each frame moves the vertices within the frame's memory
        const GirBufferInfo pad_info = {
            .size = 300 * (i + 1),
            .usage = GIR_BUFFER_USAGE_STORAGE,
            .location = GIR_MEMORY_LOCATION_CPU_TO_GPU,
        };
        GirBuffer pad;
        CHECK(gir_allocate_buffer(&frame, &pad_info, &pad) == GIR_SUCCESS);
        const GirBufferInfo info = {
            .size = sizeof(TRIANGLE),
            .usage = GIR_BUFFER_USAGE_VERTEX,
            .location = GIR_MEMORY_LOCATION_CPU_TO_GPU,
        };
        GirBuffer vertex_buffer;
        const GirResult mapping = gir_allocate_buffer(&frame, &info, &vertex_buffer);
        CHECK(mapping == GIR_SUCCESS);
        if (mapping != GIR_SUCCESS) {
            is_submitted = false;
            break;
        }

        void *mapped = vertex_buffer.mapped;
        const GirValueId vertices =
            gir_import_buffer(module, &vertex_buffer, GIR_ACCESS_HOST_WRITE);

        f32 triangle[9];
        memcpy(triangle, TRIANGLE, sizeof(triangle));
        if (!mapped_is_visible(i)) {
            // swaps the last two corners
            memcpy(&triangle[3], &TRIANGLE[6], 3 * sizeof(f32));
            memcpy(&triangle[6], &TRIANGLE[3], 3 * sizeof(f32));
        }

        memcpy(mapped, triangle, sizeof(triangle));
        const GirValueId target = gir_transient_image(module, &target_info);
        gir_clear(module, target, &clear);
        const GirResourceAccess attachments[] = {
            {target, GIR_ACCESS_COLOR_RW},
            {vertices, GIR_ACCESS_ATTRIBUTE_READ},
        };
        gir_begin_rendering(module, attachments, 2);
        gir_bind_graphics_pipeline(module, gfx.pipeline);
        set_cull_back(module, GIR_FRONT_FACE_CLOCKWISE);
        gir_bind_vertex_buffer(module, 0, vertices, 0);
        push(module, &constants);
        gir_draw(module, 3, 1);
        gir_end_rendering(module);
        const GirValueId pixels = gir_import_buffer(module, &readbacks[i], GIR_ACCESS_NONE);
        gir_copy_image_to_buffer(module, target, pixels);
        gir_export_to(module, pixels, GIR_ACCESS_HOST_READ, GIR_DOMAIN_HOST);
        const GirResult result = gir_submit(context, GIR_NULLPTR);
        CHECK(result == GIR_SUCCESS);
        is_submitted = result == GIR_SUCCESS;
    }

    if (context) {
        CHECK(gir_vulkan_wait_idle(gfx.context) == GIR_SUCCESS);
    }

    if (is_submitted) {
        for (u32 i = 0; i < MAPPED_FRAMES; i++) {
            char frame_what[192];
            snprintf(frame_what, sizeof(frame_what), "%s, frame %u", what, i);
            const u8 *pixels = readbacks[i].mapped;
            triangle_pixels(pixels, mapped_is_visible(i) ? RED : CLEAR_COLOR, frame_what);
        }

        const GirContextStats stats = gir_context_stats(context);
        CHECK(stats.misses == 1 && stats.hits == MAPPED_FRAMES - 1);
        CHECK(stats.record_errors == 0);
    }

    gir_context_free(context);
    for (u32 i = 0; i < readbacks_len; i++) {
        destroy_persistent_buffer(gfx.context, &readbacks[i]);
    }

    gfx_free(&gfx);
}

// a quad of two triangles with u16 indices, an index buffer offset and a vertex offset
static void
case_indexed(const Env *env, GirExecutionModel model, const char *label) {
    char what[128];
    snprintf(what, sizeof(what), "%s: indexed quad", label);
    // two vertices that a wrong vertex offset would pick up, then the corners of the quad
    const f32 vertices_data[18] = {
        0,
        0,
        0,
        0.9f,
        0.9f,
        0,
        -0.625f,
        -0.625f,
        0,
        0.625f,
        -0.625f,
        0,
        0.625f,
        0.625f,
        0,
        -0.625f,
        0.625f,
        0,
    };
    // four indices that a wrong index offset would pick up, then the quad
    const u16 indices_data[10] = {3, 3, 3, 3, 0, 1, 2, 0, 2, 3};
    Gfx gfx;
    GirBuffer vertices_whole = {0};
    GirBuffer vertices_view = {0};
    GirBuffer indices_whole = {0};
    GirBuffer indices_view = {0};
    if (gfx_new(&gfx, env, model, &TRI_VERT, &COLOR_FRAG) &&
        upload(
            gfx.context,
            GIR_BUFFER_USAGE_VERTEX,
            vertices_data,
            sizeof(vertices_data),
            0,
            &vertices_whole,
            &vertices_view
        ) &&
        upload(
            gfx.context,
            GIR_BUFFER_USAGE_INDEX,
            indices_data,
            sizeof(indices_data),
            16,
            &indices_whole,
            &indices_view
        )) {
        GirModule *module = gir_module_new();
        const GirValueId vertices =
            gir_ssa_import_buffer(module, &vertices_view, GIR_ACCESS_HOST_WRITE);
        const GirValueId indices =
            gir_ssa_import_buffer(module, &indices_view, GIR_ACCESS_HOST_WRITE);
        begin_color_pass(
            &gfx,
            module,
            cleared_color(module, color_target(module)),
            GIR_FRONT_FACE_CLOCKWISE
        );
        gir_ssa_bind_vertex_buffer(module, 0, vertices, 0);
        gir_ssa_bind_index_buffer(module, indices, GIR_INDEX_TYPE_U16, 4 * sizeof(u16));
        const Push constants = make_push(RED_F, 0, 0);
        push(module, &constants);
        gir_draw_indexed_range(module, 6, 1, 0, 2, 0);
        GirValueId rendered;
        gir_ssa_end_rendering(module, &rendered);
        if (gfx_run(&gfx, module, gfx_copy(&gfx, module, rendered), what)) {
            // the quad covers pixels 12 to 52, and its diagonal runs from (12, 12) to (52, 52)
            const PixelCheck checks[] = {
                {30, 30, RED},
                {20, 44, RED},
                {44, 20, RED},
                {13, 13, RED},
                {50, 50, RED},
                {6, 6, CLEAR_COLOR},
                {58, 58, CLEAR_COLOR},
                {30, 6, CLEAR_COLOR},
                {58, 30, CLEAR_COLOR},
                {6, 58, CLEAR_COLOR},
                {58, 6, CLEAR_COLOR},
                {30, 58, CLEAR_COLOR},
            };
            verify_pixels(gfx.pixels, checks, ARRAY_LEN(checks), what);
        }

        gir_module_free(module);
    }

    if (gfx.context) {
        free_upload(gfx.context, &vertices_whole);
        free_upload(gfx.context, &indices_whole);
    }

    gfx_free(&gfx);
}

// the triangle from an indirect command behind an empty one
static void
case_indirect(const Env *env, GirExecutionModel model, const char *label) {
    char what[128];
    snprintf(what, sizeof(what), "%s: indirect draw", label);
    // VkDrawIndirectCommand: vertexCount, instanceCount, firstVertex, firstInstance
    const u32 commands[8] = {0, 0, 0, 0, 3, 1, 0, 0};
    Gfx gfx;
    GirBuffer vertices_whole = {0};
    GirBuffer vertices_view = {0};
    GirBuffer commands_whole = {0};
    GirBuffer commands_view = {0};
    if (gfx_new(&gfx, env, model, &TRI_VERT, &COLOR_FRAG) &&
        upload(
            gfx.context,
            GIR_BUFFER_USAGE_VERTEX,
            TRIANGLE,
            sizeof(TRIANGLE),
            0,
            &vertices_whole,
            &vertices_view
        ) &&
        upload(
            gfx.context,
            GIR_BUFFER_USAGE_INDIRECT,
            commands,
            sizeof(commands),
            0,
            &commands_whole,
            &commands_view
        )) {
        GirModule *module = gir_module_new();
        const GirValueId vertices =
            gir_ssa_import_buffer(module, &vertices_view, GIR_ACCESS_HOST_WRITE);
        const GirValueId draws =
            gir_ssa_import_buffer(module, &commands_view, GIR_ACCESS_HOST_WRITE);
        begin_color_pass(
            &gfx,
            module,
            cleared_color(module, color_target(module)),
            GIR_FRONT_FACE_CLOCKWISE
        );
        gir_ssa_bind_vertex_buffer(module, 0, vertices, 0);
        const Push constants = make_push(RED_F, 0, 0);
        push(module, &constants);
        gir_ssa_draw_indirect(module, draws, 1, 16, 16);
        GirValueId rendered;
        gir_ssa_end_rendering(module, &rendered);
        if (gfx_run(&gfx, module, gfx_copy(&gfx, module, rendered), what)) {
            triangle_pixels(gfx.pixels, RED, what);
        }

        gir_module_free(module);
    }

    if (gfx.context) {
        free_upload(gfx.context, &vertices_whole);
        free_upload(gfx.context, &commands_whole);
    }

    gfx_free(&gfx);
}

// far is the near triangle moved 8 pixels right and down
static void
case_depth(
    const Env *env, GirExecutionModel model, const char *label, GIR_BOOL is_near_first,
    GirFormat format, VkFormat vk_format, GIR_BOOL has_stencil
) {
    char what[128];
    snprintf(
        current_env,
        sizeof(current_env),
        "%s: depth test (%s first, %s)",
        label,
        is_near_first ? "near" : "far",
        has_stencil ? "depth and stencil" : "depth only"
    );
    const f32 vertices_data[18] = {
        -0.75f,
        -0.75f,
        0.2f,
        0.75f,
        -0.5f,
        0.2f,
        -0.5f,
        0.75f,
        0.2f,
        -0.5f,
        -0.5f,
        0.8f,
        1.0f,
        -0.25f,
        0.8f,
        -0.25f,
        1.0f,
        0.8f,
    };
    VkFormatProperties format_properties;
    vkGetPhysicalDeviceFormatProperties(env->physical_device, vk_format, &format_properties);
    if (!(format_properties.optimalTilingFeatures &
          VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)) {
        printf("note: no depth attachment support for the format, skipping %s\n", what);

        return;
    }

    Gfx gfx;
    GirBuffer whole = {0};
    GirBuffer view = {0};
    if (gfx_new(&gfx, env, model, &TRI_VERT, &COLOR_FRAG) && upload(
                                                                 gfx.context,
                                                                 GIR_BUFFER_USAGE_VERTEX,
                                                                 vertices_data,
                                                                 sizeof(vertices_data),
                                                                 0,
                                                                 &whole,
                                                                 &view
                                                             )) {
        GirModule *module = gir_module_new();
        const GirValueId vertices = gir_ssa_import_buffer(module, &view, GIR_ACCESS_HOST_WRITE);
        // a clear of an image with a stencil aspect never folds into a load op, so it is a transfer
        const GirValueId depth_image = transient_target(
            module,
            format,
            GIR_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT |
                (has_stencil ? GIR_IMAGE_USAGE_TRANSFER_DST : GIR_IMAGE_USAGE_NONE)
        );
        const GirClearValue far_depth = {.depth_stencil = {.depth = 1.0f, .stencil = 0}};
        const GirResourceAccess attachments[] = {
            {cleared_color(module, color_target(module)), GIR_ACCESS_COLOR_RW},
            {gir_ssa_clear(module, depth_image, &far_depth), GIR_ACCESS_DEPTH_STENCIL_RW},
        };
        gir_ssa_begin_rendering(module, attachments, 2);
        gir_bind_graphics_pipeline(module, gfx.pipeline);
        set_cull_back(module, GIR_FRONT_FACE_CLOCKWISE);
        const GirDepthState depth = {
            .is_test_enabled = true,
            .is_write_enabled = true,
            .compare_op = GIR_COMPARE_OP_LESS,
        };
        gir_set_depth(module, &depth);
        if (has_stencil) {
            // always passes and writes 1, so the pass covers the stencil aspect it clears
            const GirStencilFaceState face = {
                .pass_op = GIR_STENCIL_OP_REPLACE,
                .compare_op = GIR_COMPARE_OP_ALWAYS,
                .compare_mask = 0xFF,
                .write_mask = 0xFF,
                .reference = 1,
            };
            const GirStencilState stencil = {
                .is_test_enabled = true,
                .front = face,
                .back = face,
            };
            gir_set_stencil(module, &stencil);
        }

        gir_ssa_bind_vertex_buffer(module, 0, vertices, 0);
        for (u32 i = 0; i < 2; i++) {
            const GIR_BOOL is_near = (i == 0) == is_near_first;
            const Push constants = make_push(is_near ? RED_F : GREEN_F, 0, 0);
            push(module, &constants);
            gir_draw_range(module, 3, 1, is_near ? 0 : 3, 0);
        }

        GirValueId rendered[2];
        gir_ssa_end_rendering(module, rendered);
        if (gfx_run(&gfx, module, gfx_copy(&gfx, module, rendered[0]), what)) {
            const PixelCheck checks[] = {
                {26, 26, RED},
                {30, 30, RED},
                {10, 10, RED},
                {50, 36, GREEN},
                {36, 50, GREEN},
                {60, 4, CLEAR_COLOR},
                {4, 60, CLEAR_COLOR},
                {60, 60, CLEAR_COLOR},
            };
            verify_pixels(gfx.pixels, checks, ARRAY_LEN(checks), what);
        }

        gir_module_free(module);
        free_upload(gfx.context, &whole);
    }

    gfx_free(&gfx);
}

// pass 2 loads the image and draws over it with its own vertex offset
static void
case_load_across_passes(const Env *env, GirExecutionModel model, const char *label) {
    char what[128];
    snprintf(what, sizeof(what), "%s: load across passes", label);
    // pixels (36, 40), (52, 44), (40, 60), which the vertex push constant moves 8 pixels right
    const f32 b_data[9] = {0.125f, 0.25f, 0, 0.625f, 0.375f, 0, 0.25f, 0.875f, 0};
    Gfx gfx;
    GirBuffer a_whole = {0};
    GirBuffer a_view = {0};
    GirBuffer b_whole = {0};
    GirBuffer b_view = {0};
    if (gfx_new(&gfx, env, model, &TRI_VERT, &COLOR_FRAG) &&
        upload(
            gfx.context,
            GIR_BUFFER_USAGE_VERTEX,
            TRIANGLE,
            sizeof(TRIANGLE),
            0,
            &a_whole,
            &a_view
        ) &&
        upload(gfx.context, GIR_BUFFER_USAGE_VERTEX, b_data, sizeof(b_data), 0, &b_whole, &b_view)) {
        GirModule *module = gir_module_new();
        const GirValueId a = gir_ssa_import_buffer(module, &a_view, GIR_ACCESS_HOST_WRITE);
        const GirValueId b = gir_ssa_import_buffer(module, &b_view, GIR_ACCESS_HOST_WRITE);
        begin_color_pass(
            &gfx,
            module,
            cleared_color(module, color_target(module)),
            GIR_FRONT_FACE_CLOCKWISE
        );
        gir_ssa_bind_vertex_buffer(module, 0, a, 0);
        const Push first = make_push(RED_F, 0, 0);
        push(module, &first);
        gir_draw(module, 3, 1);
        GirValueId after_first;
        gir_ssa_end_rendering(module, &after_first);

        begin_color_pass(&gfx, module, after_first, GIR_FRONT_FACE_CLOCKWISE);
        gir_ssa_bind_vertex_buffer(module, 0, b, 0);
        const Push second = make_push(GREEN_F, 0.25f, 0);
        push(module, &second);
        gir_draw(module, 3, 1);
        GirValueId after_second;
        gir_ssa_end_rendering(module, &after_second);
        if (gfx_run(&gfx, module, gfx_copy(&gfx, module, after_second), what)) {
            const PixelCheck checks[] = {
                {26, 26, RED},
                {40, 20, RED},
                {20, 40, RED},
                {51, 48, GREEN},
                {55, 45, GREEN},
                {50, 50, GREEN},
                {60, 8, CLEAR_COLOR},
                {4, 60, CLEAR_COLOR},
                {4, 4, CLEAR_COLOR},
                {60, 30, CLEAR_COLOR},
                {30, 60, CLEAR_COLOR},
                {56, 62, CLEAR_COLOR},
            };
            verify_pixels(gfx.pixels, checks, ARRAY_LEN(checks), what);
        }

        gir_module_free(module);
    }

    if (gfx.context) {
        free_upload(gfx.context, &a_whole);
        free_upload(gfx.context, &b_whole);
    }

    gfx_free(&gfx);
}

// set 0 binding 0 of uniform.vert and uniform.frag
static const GirDescriptorBinding UNIFORM_BINDING = {
    .set = 0,
    .binding = 0,
    .type = GIR_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
    .count = 1,
    .usage = GIR_DESCRIPTOR_USAGE_UNIFORM,
};

// the fragment shader reads its color from a uniform buffer set with gir_ssa_bind_buffer
static void
case_uniform_descriptor(const Env *env, GirExecutionModel model, const char *label) {
    char what[128];
    snprintf(what, sizeof(what), "%s: uniform buffer in a graphics pass", label);
    const GfxShader fragment = {
        .name = "uniform.frag",
        .bindings = &UNIFORM_BINDING,
        .bindings_len = 1,
    };
    Gfx gfx;
    GirBuffer vertices_whole = {0};
    GirBuffer vertices_view = {0};
    GirBuffer uniform_whole = {0};
    GirBuffer uniform_view = {0};
    if (gfx_new(&gfx, env, model, &TRI_VERT, &fragment) &&
        upload(
            gfx.context,
            GIR_BUFFER_USAGE_VERTEX,
            TRIANGLE,
            sizeof(TRIANGLE),
            0,
            &vertices_whole,
            &vertices_view
        ) &&
        upload(
            gfx.context,
            GIR_BUFFER_USAGE_UNIFORM,
            GREEN_F,
            sizeof(GREEN_F),
            256,
            &uniform_whole,
            &uniform_view
        )) {
        GirModule *module = gir_module_new();
        const GirValueId vertices =
            gir_ssa_import_buffer(module, &vertices_view, GIR_ACCESS_HOST_WRITE);
        const GirValueId uniform =
            gir_ssa_import_buffer(module, &uniform_view, GIR_ACCESS_HOST_WRITE);
        begin_color_pass(
            &gfx,
            module,
            cleared_color(module, color_target(module)),
            GIR_FRONT_FACE_CLOCKWISE
        );
        gir_ssa_bind_vertex_buffer(module, 0, vertices, 0);
        gir_ssa_bind_buffer(module, 0, 0, uniform);
        const Push constants = make_push(RED_F, 0, 0);
        push(module, &constants);
        gir_draw(module, 3, 1);
        GirValueId rendered;
        gir_ssa_end_rendering(module, &rendered);
        if (gfx_run(&gfx, module, gfx_copy(&gfx, module, rendered), what)) {
            triangle_pixels(gfx.pixels, GREEN, what);
        }

        gir_module_free(module);
    }

    if (gfx.context) {
        free_upload(gfx.context, &vertices_whole);
        free_upload(gfx.context, &uniform_whole);
    }

    gfx_free(&gfx);
}

// both stages read one uniform buffer, the vertex stage its offset and the fragment its color
static void
case_shared_uniform(const Env *env, GirExecutionModel model, const char *label) {
    char what[128];
    snprintf(what, sizeof(what), "%s: uniform buffer shared by two stages", label);
    const GfxShader vertex = {
        .name = "uniform.vert",
        .bindings = &UNIFORM_BINDING,
        .bindings_len = 1,
    };
    const GfxShader fragment = {
        .name = "uniform.frag",
        .bindings = &UNIFORM_BINDING,
        .bindings_len = 1,
    };
    // the color and an offset that moves the triangle 8 pixels right
    const Push shared = make_push(GREEN_F, 0.25f, 0);
    Gfx gfx;
    GirBuffer vertices_whole = {0};
    GirBuffer vertices_view = {0};
    GirBuffer uniform_whole = {0};
    GirBuffer uniform_view = {0};
    if (gfx_new(&gfx, env, model, &vertex, &fragment) &&
        upload(
            gfx.context,
            GIR_BUFFER_USAGE_VERTEX,
            TRIANGLE,
            sizeof(TRIANGLE),
            0,
            &vertices_whole,
            &vertices_view
        ) &&
        upload(
            gfx.context,
            GIR_BUFFER_USAGE_UNIFORM,
            &shared,
            sizeof(shared),
            256,
            &uniform_whole,
            &uniform_view
        )) {
        u32 len = 0;
        const GirDescriptorBinding *merged =
            gfx.driver.pipelines.bindings(gfx.driver.pipelines.user, gfx.pipeline, &len);
        CHECK(merged != GIR_NULLPTR && len == 1);
        if (merged && len == 1) {
            CHECK(merged[0].stages == (GIR_SHADER_STAGE_VERTEX | GIR_SHADER_STAGE_FRAGMENT));
        }

        GirModule *module = gir_module_new();
        const GirValueId vertices =
            gir_ssa_import_buffer(module, &vertices_view, GIR_ACCESS_HOST_WRITE);
        const GirValueId uniform =
            gir_ssa_import_buffer(module, &uniform_view, GIR_ACCESS_HOST_WRITE);
        begin_color_pass(
            &gfx,
            module,
            cleared_color(module, color_target(module)),
            GIR_FRONT_FACE_CLOCKWISE
        );
        gir_ssa_bind_vertex_buffer(module, 0, vertices, 0);
        gir_ssa_bind_buffer(module, 0, 0, uniform);
        gir_draw(module, 3, 1);
        GirValueId rendered;
        gir_ssa_end_rendering(module, &rendered);
        if (gfx_run(&gfx, module, gfx_copy(&gfx, module, rendered), what)) {
            // the triangle's corners move to (16, 8), (64, 16) and (24, 56)
            const PixelCheck checks[] = {
                {34, 26, GREEN},
                {48, 20, GREEN},
                {28, 40, GREEN},
                {18, 10, GREEN},
                {10, 10, CLEAR_COLOR},
                {12, 40, CLEAR_COLOR},
                {4, 4, CLEAR_COLOR},
                {58, 50, CLEAR_COLOR},
                {4, 60, CLEAR_COLOR},
            };
            verify_pixels(gfx.pixels, checks, ARRAY_LEN(checks), what);
        }

        gir_module_free(module);
    }

    if (gfx.context) {
        free_upload(gfx.context, &vertices_whole);
        free_upload(gfx.context, &uniform_whole);
    }

    gfx_free(&gfx);
}

// a static viewport over the left half and a static scissor of scissor_height rows
static void
case_static_viewport(
    const Env *env, GirExecutionModel model, const char *label, u32 scissor_height
) {
    char what[128];
    snprintf(what, sizeof(what), "%s: static viewport, scissor height %u", label, scissor_height);
    const f32 vertices_data[9] = {-1, -1, 0, 3, -1, 0, -1, 3, 0};
    Gfx gfx;
    GirBuffer whole = {0};
    GirBuffer view = {0};
    if (gfx_new(&gfx, env, model, &TRI_VERT, &COLOR_FRAG) && upload(
                                                                 gfx.context,
                                                                 GIR_BUFFER_USAGE_VERTEX,
                                                                 vertices_data,
                                                                 sizeof(vertices_data),
                                                                 0,
                                                                 &whole,
                                                                 &view
                                                             )) {
        GirModule *module = gir_module_new();
        const GirValueId vertices = gir_ssa_import_buffer(module, &view, GIR_ACCESS_HOST_WRITE);
        begin_color_pass(
            &gfx,
            module,
            cleared_color(module, color_target(module)),
            GIR_FRONT_FACE_CLOCKWISE
        );
        gir_set_dynamic_state(module, GIR_DYNAMIC_STATE_NONE);
        const GirRect2DSpec left_half = gir_rect2d_absolute(0, 0, TARGET_SIZE / 2, TARGET_SIZE);
        const GirRect2DSpec scissor = gir_rect2d_absolute(0, 0, TARGET_SIZE, scissor_height);
        gir_set_viewport_rect(module, 0, &left_half);
        gir_set_scissor(module, 0, &scissor);
        gir_ssa_bind_vertex_buffer(module, 0, vertices, 0);
        const Push constants = make_push(RED_F, 0, 0);
        push(module, &constants);
        gir_draw(module, 3, 1);
        GirValueId rendered;
        gir_ssa_end_rendering(module, &rendered);
        if (gfx_run(&gfx, module, gfx_copy(&gfx, module, rendered), what)) {
            const u32 bottom = scissor_height - 1;
            const u32 below = scissor_height < TARGET_SIZE ? scissor_height : TARGET_SIZE - 1;
            const PixelCheck checks[] = {
                {0, 0, RED},
                {31, 0, RED},
                {15, bottom, RED},
                {31, bottom, RED},
                {32, 0, CLEAR_COLOR},
                {32, bottom, CLEAR_COLOR},
                {50, 10, CLEAR_COLOR},
                {63, 0, CLEAR_COLOR},
                {15, below, scissor_height < TARGET_SIZE ? CLEAR_COLOR : RED},
            };
            verify_pixels(gfx.pixels, checks, ARRAY_LEN(checks), what);
        }

        gir_module_free(module);
        free_upload(gfx.context, &whole);
    }

    gfx_free(&gfx);
}

// checks the middle of every cell of the 8 by 8 grid, a row of bits says which are filled
static void
cell_pixels(const u8 *pixels, const u8 filled[8], const char *what) {
    PixelCheck checks[64];
    for (u32 i = 0; i < 64; i++) {
        const GIR_BOOL is_filled = ((filled[i / 8] >> (i % 8)) & 1) != 0;
        checks[i] = (PixelCheck){i % 8 * 8 + 4, i / 8 * 8 + 4, is_filled ? RED : CLEAR_COLOR};
    }

    verify_pixels(pixels, checks, ARRAY_LEN(checks), what);
}

typedef enum MeshDraw { MESH_DRAW_DIRECT, MESH_DRAW_INDIRECT, MESH_DRAW_COUNT } MeshDraw;

// every task workgroup fills the cell of its id
static void
case_mesh_tasks(const Env *env, MeshDraw draw) {
    static const char *const names[] = {"direct", "indirect", "indirect count"};
    char what[128];
    snprintf(what, sizeof(what), "%s: mesh tasks, %s", env->label, names[draw]);
    snprintf(current_env, sizeof(current_env), "%s", what);
    Gfx gfx = {.pipeline = GIR_INVALID_PIPELINE};
    gfx.context = new_context(env, env->model);
    if (!gfx.context) {
        return;
    }

    static const GfxShader CELLS_TASK = {.name = "cells.task"};
    static const GfxShader CELLS_MESH = {.name = "cells.mesh", .push_constant_size = sizeof(Push)};
    gfx.driver = gir_vulkan_driver(gfx.context);
    gfx.task = load_shader(CELLS_TASK.name);
    gfx.vertex = load_shader(CELLS_MESH.name);
    gfx.fragment = load_shader(COLOR_FRAG.name);
    const GirShaderInfo shaders[] = {
        gfx_shader(GIR_SHADER_STAGE_TASK, &gfx.task, &CELLS_TASK),
        gfx_shader(GIR_SHADER_STAGE_MESH, &gfx.vertex, &CELLS_MESH),
        gfx_shader(GIR_SHADER_STAGE_FRAGMENT, &gfx.fragment, &COLOR_FRAG),
    };
    const GirPipelineInfo info = {
        .name = CELLS_MESH.name,
        .shaders_len = ARRAY_LEN(shaders),
        .shaders = shaders,
    };
    // the count draw may start two commands at the second one, but its count buffer says one
    const u32 commands[9] = {8, 8, 1, 3, 1, 1, 1, 4, 1};
    const u32 counts[2] = {2, 1};
    GirBuffer commands_whole = {0};
    GirBuffer commands_view = {0};
    GirBuffer counts_whole = {0};
    GirBuffer counts_view = {0};
    if (gfx_create(&gfx, &info) &&
        upload(
            gfx.context,
            GIR_BUFFER_USAGE_INDIRECT,
            commands,
            sizeof(commands),
            256,
            &commands_whole,
            &commands_view
        ) &&
        upload(
            gfx.context,
            GIR_BUFFER_USAGE_INDIRECT,
            counts,
            sizeof(counts),
            256,
            &counts_whole,
            &counts_view
        )) {
        const u32 stride = GIR_DRAW_MESH_TASKS_INDIRECT_STRIDE;
        GirModule *module = gir_module_new();
        const GirValueId draws =
            gir_ssa_import_buffer(module, &commands_view, GIR_ACCESS_HOST_WRITE);
        const GirValueId count = gir_ssa_import_buffer(module, &counts_view, GIR_ACCESS_HOST_WRITE);
        begin_color_pass(
            &gfx,
            module,
            cleared_color(module, color_target(module)),
            GIR_FRONT_FACE_CLOCKWISE
        );
        const Push constants = make_push(RED_F, 0, 0);
        push(module, &constants);
        u8 filled[8] = {0};
        switch (draw) {
        case MESH_DRAW_DIRECT:
            gir_draw_mesh_tasks(module, 4, 2, 1);
            filled[0] = 0xF;
            filled[1] = 0xF;
            break;
        case MESH_DRAW_INDIRECT:
            gir_ssa_draw_mesh_tasks_indirect(module, draws, 1, (u64)stride * 2, stride);
            filled[0] = 0x1;
            filled[1] = 0x1;
            filled[2] = 0x1;
            filled[3] = 0x1;
            break;
        case MESH_DRAW_COUNT:
            gir_ssa_draw_mesh_tasks_indirect_count(module, draws, stride, count, 4, 2, stride);
            filled[0] = 0x7;
            break;
        }

        GirValueId rendered;
        gir_ssa_end_rendering(module, &rendered);
        if (gfx_run(&gfx, module, gfx_copy(&gfx, module, rendered), what)) {
            cell_pixels(gfx.pixels, filled, what);
        }

        gir_module_free(module);
    }

    free_upload(gfx.context, &commands_whole);
    free_upload(gfx.context, &counts_whole);
    gfx_free(&gfx);
}

static void
test_mesh_tasks(const Env *env) {
    if (!env->has_mesh) {
        printf(
            "note: %s: needs a Vulkan 1.3 env on a device with VK_EXT_mesh_shader, "
            "skipping mesh tasks\n",
            env->label
        );

        return;
    }

    case_mesh_tasks(env, MESH_DRAW_DIRECT);
    case_mesh_tasks(env, MESH_DRAW_INDIRECT);
    case_mesh_tasks(env, MESH_DRAW_COUNT);
}

static void
test_graphics(const Env *env) {
    const GirExecutionModel model = env->model;
    const char *label = env->label;
    case_triangle(env, model, label, GIR_FRONT_FACE_CLOCKWISE, true, 0);
    case_triangle(env, model, label, GIR_FRONT_FACE_COUNTER_CLOCKWISE, false, 0);
    case_triangle(env, model, label, GIR_FRONT_FACE_CLOCKWISE, true, 256);
    case_mapped_vertices(env, model, label);
    case_indexed(env, model, label);
    case_indirect(env, model, label);
    case_depth(env, model, label, true, GIR_FORMAT_D32_FLOAT, VK_FORMAT_D32_SFLOAT, false);
    case_depth(env, model, label, false, GIR_FORMAT_D32_FLOAT, VK_FORMAT_D32_SFLOAT, false);
    // whichever combined depth and stencil format the device renders to
    GIR_BOOL has_stencil_format = false;
    for (u32 i = 0; i < 2 && !has_stencil_format; i++) {
        const VkFormat vk_format =
            i == 0 ? VK_FORMAT_D32_SFLOAT_S8_UINT : VK_FORMAT_D24_UNORM_S8_UINT;
        const GirFormat format =
            i == 0 ? GIR_FORMAT_D32_FLOAT_S8_UINT : GIR_FORMAT_D24_PLUS_S8_UINT;
        VkFormatProperties properties;
        vkGetPhysicalDeviceFormatProperties(env->physical_device, vk_format, &properties);
        if (properties.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) {
            has_stencil_format = true;
            case_depth(env, model, label, true, format, vk_format, true);
            case_depth(env, model, label, false, format, vk_format, true);
        }
    }

    if (!has_stencil_format) {
        printf("note: no depth and stencil attachment format, skipping those cases\n");
    }

    case_load_across_passes(env, model, label);
    case_uniform_descriptor(env, model, label);
    case_shared_uniform(env, model, label);
    case_static_viewport(env, model, label, TARGET_SIZE);
    case_static_viewport(env, model, label, TARGET_SIZE / 2);
}

// queues and frames

#define QUEUE_ELEMENTS 256u

// one compute pass that adds `add` to every element, on the given domain
static GirValueId
add_pass(
    GirModule *module, GirPipelineId pipeline, GirValueId buffer, GirDomainFlag domain, u32 add
) {
    const GirResourceAccess attachments[] = {{buffer, GIR_ACCESS_COMPUTE_RW}};
    const AddPush constants = {.add = add, .count = QUEUE_ELEMENTS};
    gir_ssa_begin_compute(module, attachments, 1);
    gir_with_domain(module, domain);
    gir_bind_compute_pipeline(module, pipeline);
    gir_ssa_bind_buffer(module, 0, 0, buffer);
    gir_push_constant_bytes(module, 0, sizeof(constants), &constants);
    gir_dispatch_invocations(module, QUEUE_ELEMENTS, 1, 1);
    GirValueId end;
    gir_ssa_end_compute(module, &end);

    return end;
}

static GIR_BOOL
create_add_pipeline(const GirDriver *driver, Compute *compute, GirPipelineId *pipeline) {
    static const GirDescriptorBinding bindings[] = {{
        .set = 0,
        .binding = 0,
        .type = GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        .count = 1,
        .stages = GIR_SHADER_STAGE_COMPUTE,
        .usage = GIR_DESCRIPTOR_USAGE_READ_WRITE,
    }};
    compute_load(compute, "add.comp", bindings, 1, sizeof(AddPush), LOCAL_64);
    const GirResult result = driver->create_pipeline(driver->user, &compute->info, pipeline);
    CHECK(result == GIR_SUCCESS);

    return result == GIR_SUCCESS;
}

// the core has to make the second submit wait for the first
static void
case_cross_queue(const Env *env, GirDomainFlag first, GirDomainFlag second) {
    snprintf(
        current_env,
        sizeof(current_env),
        "%s: cross queue, %s then %s",
        env->label,
        first == GIR_DOMAIN_COMPUTE ? "compute" : "graphics",
        second == GIR_DOMAIN_COMPUTE ? "compute" : "graphics"
    );
    const char *what = current_env;
    if (!env->compute_queue) {
        printf("note: %s: no second queue family, skipping\n", what);

        return;
    }

    GirVulkanContext *context = new_context(env, env->model);
    if (!context) {
        return;
    }

    const GirDriver driver = gir_vulkan_driver(context);
    Compute compute = {0};
    GirPipelineId pipeline = GIR_INVALID_PIPELINE;
    GirBuffer buffer = {0};
    u32 *values = GIR_NULLPTR;
    if (create_add_pipeline(&driver, &compute, &pipeline) &&
        make_u32_buffer(context, QUEUE_ELEMENTS, GIR_BUFFER_USAGE_NONE, &buffer, &values)) {
        for (u32 i = 0; i < QUEUE_ELEMENTS; i++) {
            values[i] = i;
        }

        GirModule *module = gir_module_new();
        const GirValueId value = gir_ssa_import_buffer(module, &buffer, GIR_ACCESS_NONE);
        const GirValueId added = add_pass(module, pipeline, value, first, 5);
        const GirValueId added_again = add_pass(module, pipeline, added, second, 7);
        if (run_module(context, &driver, module, added_again, what)) {
            check_added(values, QUEUE_ELEMENTS, QUEUE_ELEMENTS, 12, 0, what);
        }

        gir_module_free(module);
    }

    if (values) {
        destroy_persistent_buffer(context, &buffer);
    }

    if (pipeline != GIR_INVALID_PIPELINE) {
        driver.destroy_pipeline(driver.user, pipeline);
    }

    compute_free(&compute);
    gir_vulkan_context_free(context);
}

// each frame depends on the previous one through the driver's handoffs and fences
static void
case_back_to_back(const Env *env, u32 frames_in_flight) {
    snprintf(
        current_env,
        sizeof(current_env),
        "%s: back to back, %u frames in flight",
        env->label,
        frames_in_flight
    );
    const char *what = current_env;
    GirVulkanContext *context = new_context_frames(env, env->model, frames_in_flight);
    if (!context) {
        return;
    }

    const GirDriver driver = gir_vulkan_driver(context);
    Compute compute = {0};
    GirPipelineId pipeline = GIR_INVALID_PIPELINE;
    GirBuffer buffer = {0};
    u32 *values = GIR_NULLPTR;
    if (create_add_pipeline(&driver, &compute, &pipeline) &&
        make_u32_buffer(context, QUEUE_ELEMENTS, GIR_BUFFER_USAGE_NONE, &buffer, &values)) {
        for (u32 i = 0; i < QUEUE_ELEMENTS; i++) {
            values[i] = i;
        }

        // without a second queue both programs run on graphics
        const GirDomainFlag domains[2] = {
            env->compute_queue ? GIR_DOMAIN_COMPUTE : GIR_DOMAIN_GRAPHICS,
            GIR_DOMAIN_GRAPHICS,
        };
        GirModule *modules[2];
        GirProgram *programs[2];
        for (u32 i = 0; i < 2; i++) {
            modules[i] = gir_module_new();
            const GirValueId value = gir_ssa_import_buffer(modules[i], &buffer, GIR_ACCESS_NONE);
            GirValueId root = add_pass(modules[i], pipeline, value, domains[i], 1);
            programs[i] = gir_module_compile_roots(modules[i], &driver.pipelines, 1, &root);
            CHECK(programs[i] != GIR_NULLPTR);
        }

        const u32 executions = 3 * frames_in_flight;
        u32 executed = 0;
        while (programs[0] && programs[1] && executed < executions) {
            const GirResult result =
                gir_execute(programs[executed % 2], modules[executed % 2], &driver, GIR_NULLPTR);
            CHECK(result == GIR_SUCCESS);
            if (result != GIR_SUCCESS) {
                fprintf(
                    stderr,
                    "%s: gir_execute %u failed: GirResult %d\n",
                    what,
                    executed,
                    (int)result
                );
                break;
            }

            executed++;
        }

        CHECK(gir_vulkan_wait_idle(context) == GIR_SUCCESS);
        if (executed == executions) {
            check_added(values, QUEUE_ELEMENTS, QUEUE_ELEMENTS, executions, 0, what);
        }

        for (u32 i = 0; i < 2; i++) {
            gir_program_free(programs[i]);
            gir_module_free(modules[i]);
        }
    }

    if (values) {
        destroy_persistent_buffer(context, &buffer);
    }

    if (pipeline != GIR_INVALID_PIPELINE) {
        driver.destroy_pipeline(driver.user, pipeline);
    }

    compute_free(&compute);
    gir_vulkan_context_free(context);
}

// transient image sharing

#define SHARED_SIZE 32u

enum SharedFrame {
    // b is first written after a's last read, so it takes over a's image
    SHARED_FRAME_SEQUENTIAL,
    // the same plan, but b has half the extent and gets an image of its own
    SHARED_FRAME_SMALLER,
    // b is written before a is read
    SHARED_FRAME_OVERLAPPING,
};
typedef enum SharedFrame SharedFrame;

typedef struct SharedRun SharedRun;
struct SharedRun {
    GirVulkanContext *context;
    GirDriver driver;
    // image.comp, which writes a pattern of each pixel's coordinates
    Compute compute;
    GirPipelineId pipeline;
    GirContext *gir;
    GirBuffer first;
    GirBuffer second;
};

static GirImageInfo
shared_image_info(u32 size) {
    return (GirImageInfo){
        .extent = {size, size, 1},
        .format = GIR_FORMAT_RGBA8_UNORM,
        .usage =
            GIR_IMAGE_USAGE_STORAGE | GIR_IMAGE_USAGE_TRANSFER_SRC | GIR_IMAGE_USAGE_TRANSFER_DST,
        .image_type = GIR_IMAGE_TYPE_2D,
        .view_type = GIR_IMAGE_VIEW_TYPE_2D,
        .mip_levels = 1,
        .array_layers = 1,
        .samples = GIR_SAMPLES_1,
        .location = GIR_MEMORY_LOCATION_GPU_ONLY,
    };
}

static void
check_shared_pixels(const u8 *first, const u8 *second, u32 size, const char *what) {
    u32 wrong = 0;
    for (u32 i = 0; i < SHARED_SIZE * SHARED_SIZE; i++) {
        const u8 *pixel = first + i * 4;
        wrong += pixel[0] != 255 || pixel[1] != 0 || pixel[2] != 0 || pixel[3] != 255;
    }

    for (u32 y = 0; y < size; y++) {
        for (u32 x = 0; x < size; x++) {
            const u8 *pixel = second + (y * size + x) * 4;
            wrong += pixel[0] != x || pixel[1] != y || pixel[2] != (x ^ y) || pixel[3] != 255;
        }
    }

    CHECK(wrong == 0);
    if (wrong) {
        fprintf(stderr, "%s: %u wrong pixels\n", what, wrong);
    }
}

// a is cleared red and copied to the first buffer, b written by a compute pass and copied to the
// second, the pass reading the first buffer where b is to follow a
static GIR_BOOL
shared_frame(SharedRun *run, SharedFrame kind, const char *what) {
    memset(run->first.mapped, 0xCD, run->first.size);
    memset(run->second.mapped, 0xCD, run->second.size);
    GirModule *module = GIR_NULLPTR;
    const GirResult begun = gir_begin(run->gir, &module);
    CHECK(begun == GIR_SUCCESS);
    if (begun != GIR_SUCCESS) {
        return false;
    }

    const GirClearValue red = {.color_f32 = {1, 0, 0, 1}};
    const GirImageInfo a_info = shared_image_info(SHARED_SIZE);
    const u32 b_size = kind == SHARED_FRAME_SMALLER ? SHARED_SIZE / 2 : SHARED_SIZE;
    const GirImageInfo b_info = shared_image_info(b_size);
    const GirValueId first = gir_import_buffer(module, &run->first, GIR_ACCESS_NONE);
    const GirValueId second = gir_import_buffer(module, &run->second, GIR_ACCESS_NONE);
    const GirValueId a = gir_transient_image(module, &a_info);
    const GirValueId b = gir_transient_image(module, &b_info);
    gir_clear(module, a, &red);
    if (kind != SHARED_FRAME_OVERLAPPING) {
        gir_copy_image_to_buffer(module, a, first);
    }

    const GirResourceAccess attachments[] = {
        {b, GIR_ACCESS_COMPUTE_RW},
        {first, GIR_ACCESS_COMPUTE_READ},
    };
    gir_begin_compute(module, attachments, kind == SHARED_FRAME_OVERLAPPING ? 1 : 2);
    gir_bind_compute_pipeline(module, run->pipeline);
    gir_bind_image(module, 0, 0, b);
    gir_dispatch_invocations(module, b_size, b_size, 1);
    gir_end_compute(module);
    if (kind == SHARED_FRAME_OVERLAPPING) {
        gir_copy_image_to_buffer(module, a, first);
    }

    gir_copy_image_to_buffer(module, b, second);
    gir_export_to(module, first, GIR_ACCESS_HOST_READ, GIR_DOMAIN_HOST);
    gir_export_to(module, second, GIR_ACCESS_HOST_READ, GIR_DOMAIN_HOST);
    const GirContextStats before = gir_context_stats(run->gir);
    const GirResult result = gir_submit(run->gir, GIR_NULLPTR);
    CHECK(result == GIR_SUCCESS);
    CHECK(gir_vulkan_wait_idle(run->context) == GIR_SUCCESS);
    if (result != GIR_SUCCESS) {
        fprintf(stderr, "%s: gir_submit failed: GirResult %d\n", what, (int)result);

        return false;
    }

    const u64 expected = kind == SHARED_FRAME_SEQUENTIAL ? 1 : 0;
    const u64 shared =
        gir_context_stats(run->gir).transient_images_shared - before.transient_images_shared;
    CHECK(shared == expected);
    if (shared != expected) {
        fprintf(stderr, "%s: %u transient images shared\n", what, (u32)shared);
    }

    check_shared_pixels(run->first.mapped, run->second.mapped, b_size, what);

    return true;
}

static void
case_shared_transients(const Env *env) {
    snprintf(current_env, sizeof(current_env), "%s: shared transient images", env->label);
    const char *what = current_env;
    SharedRun run = {.context = new_context(env, env->model), .pipeline = GIR_INVALID_PIPELINE};
    if (!run.context) {
        return;
    }

    run.driver = gir_vulkan_driver(run.context);
    const GirDescriptorBinding bindings[] = {
        binding(0, 0, GIR_DESCRIPTOR_TYPE_STORAGE_IMAGE, GIR_DESCRIPTOR_USAGE_READ_WRITE),
    };
    const u32 local_size[3] = {8, 8, 1};
    compute_load(&run.compute, "image.comp", bindings, 1, 0, local_size);
    CHECK(
        run.driver.create_pipeline(run.driver.user, &run.compute.info, &run.pipeline) == GIR_SUCCESS
    );

    const u64 bytes = (u64)SHARED_SIZE * SHARED_SIZE * 4;
    const GirBufferUsage usage = GIR_BUFFER_USAGE_TRANSFER_DST;
    const GIR_BOOL has_first =
        run.pipeline != GIR_INVALID_PIPELINE &&
        make_buffer(run.context, bytes, usage, GIR_MEMORY_LOCATION_GPU_TO_CPU, &run.first);
    const GIR_BOOL has_second =
        has_first &&
        make_buffer(run.context, bytes, usage, GIR_MEMORY_LOCATION_GPU_TO_CPU, &run.second);
    if (has_second) {
        run.gir = gir_context_new(&run.driver);
        CHECK(run.gir != GIR_NULLPTR);
    }

    GIR_BOOL is_running = run.gir != GIR_NULLPTR;
    char frame_what[256];
    snprintf(frame_what, sizeof(frame_what), "%s, one after another", what);
    is_running = is_running && shared_frame(&run, SHARED_FRAME_SEQUENTIAL, frame_what);
    snprintf(frame_what, sizeof(frame_what), "%s, extents differ", what);
    is_running = is_running && shared_frame(&run, SHARED_FRAME_SMALLER, frame_what);
    snprintf(frame_what, sizeof(frame_what), "%s, overlapping", what);
    is_running = is_running && shared_frame(&run, SHARED_FRAME_OVERLAPPING, frame_what);
    if (is_running) {
        // the differing extent ran the first frame's plan
        const GirContextStats stats = gir_context_stats(run.gir);
        CHECK(stats.misses == 2 && stats.hits == 1);
        CHECK(stats.record_errors == 0);
    }

    gir_context_free(run.gir);
    if (has_second) {
        destroy_persistent_buffer(run.context, &run.second);
    }

    if (has_first) {
        destroy_persistent_buffer(run.context, &run.first);
    }

    if (run.pipeline != GIR_INVALID_PIPELINE) {
        run.driver.destroy_pipeline(run.driver.user, run.pipeline);
    }

    compute_free(&run.compute);
    gir_vulkan_context_free(run.context);
}

// sync points

#define SYNC_POINT_FRAMES_IN_FLIGHT 2u
#define SYNC_POINT_FRAMES           (3 * SYNC_POINT_FRAMES_IN_FLIGHT + 1)
// enough chained dispatches that a read without a wait is caught
#define SYNC_POINT_HEAVY_PASSES 1500u
// a spin pass's repeats, about 90 ms on a desktop gpu, so work not ordered after it overlaps it
#define SYNC_POINT_SPIN 1000000u

typedef struct SyncPointRun SyncPointRun;
struct SyncPointRun {
    GirVulkanContext *context;
    GirDriver driver;
    Compute compute;
    GirPipelineId pipeline;
    // copies one buffer into another, adding the push constant's add
    Compute snapshot_compute;
    GirPipelineId snapshot;
    // adds the push constant's add as many times as it says, slowly
    Compute spin_compute;
    GirPipelineId spin;
};

typedef struct SpinPush SpinPush;
struct SpinPush {
    u32 add;
    u32 count;
    u32 repeats;
};

static GIR_BOOL
create_spin_pipeline(SyncPointRun *run) {
    static const GirDescriptorBinding bindings[] = {{
        .set = 0,
        .binding = 0,
        .type = GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        .count = 1,
        .stages = GIR_SHADER_STAGE_COMPUTE,
        .usage = GIR_DESCRIPTOR_USAGE_READ_WRITE,
    }};
    compute_load(&run->spin_compute, "spin.comp", bindings, 1, sizeof(SpinPush), LOCAL_64);
    const GirResult result =
        run->driver.create_pipeline(run->driver.user, &run->spin_compute.info, &run->spin);
    CHECK(result == GIR_SUCCESS);

    return result == GIR_SUCCESS;
}

// one pass adding `repeats` to every element, which keeps its queue busy for a while
static GirValueId
spin_pass(
    GirModule *module, const SyncPointRun *run, GirValueId buffer, GirDomainFlag domain, u32 repeats
) {
    const GirResourceAccess attachments[] = {{buffer, GIR_ACCESS_COMPUTE_RW}};
    const SpinPush constants = {.add = 1, .count = QUEUE_ELEMENTS, .repeats = repeats};
    gir_ssa_begin_compute(module, attachments, 1);
    gir_with_domain(module, domain);
    gir_bind_compute_pipeline(module, run->spin);
    gir_ssa_bind_buffer(module, 0, 0, buffer);
    gir_push_constant_bytes(module, 0, sizeof(constants), &constants);
    gir_dispatch_invocations(module, QUEUE_ELEMENTS, 1, 1);
    GirValueId end;
    gir_ssa_end_compute(module, &end);

    return end;
}

static GIR_BOOL
create_snapshot_pipeline(SyncPointRun *run) {
    static const GirDescriptorBinding bindings[] = {
        {
            .set = 0,
            .binding = 0,
            .type = GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .count = 1,
            .stages = GIR_SHADER_STAGE_COMPUTE,
            .usage = GIR_DESCRIPTOR_USAGE_READ,
        },
        {
            .set = 0,
            .binding = 1,
            .type = GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .count = 1,
            .stages = GIR_SHADER_STAGE_COMPUTE,
            .usage = GIR_DESCRIPTOR_USAGE_READ_WRITE,
        },
    };
    compute_load(&run->snapshot_compute, "snapshot.comp", bindings, 2, sizeof(AddPush), LOCAL_64);
    const GirResult result =
        run->driver.create_pipeline(run->driver.user, &run->snapshot_compute.info, &run->snapshot);
    CHECK(result == GIR_SUCCESS);

    return result == GIR_SUCCESS;
}

typedef struct SyncPointBuffer SyncPointBuffer;
struct SyncPointBuffer {
    GirBuffer buffer;
    u32 *values;
};

static GIR_BOOL
sync_point_buffer_new(SyncPointRun *run, SyncPointBuffer *target) {
    *target = (SyncPointBuffer){0};
    if (!make_u32_buffer(
            run->context,
            QUEUE_ELEMENTS,
            GIR_BUFFER_USAGE_TRANSFER_SRC | GIR_BUFFER_USAGE_TRANSFER_DST,
            &target->buffer,
            &target->values
        )) {
        return false;
    }

    for (u32 i = 0; i < QUEUE_ELEMENTS; i++) {
        target->values[i] = i;
    }

    return true;
}

static void
sync_point_buffer_free(SyncPointRun *run, SyncPointBuffer *target) {
    if (target->values) {
        destroy_persistent_buffer(run->context, &target->buffer);
    }
}

// a module of chained passes adding `add` each and its program, null if it did not compile
static GirProgram *
sync_point_program(
    SyncPointRun *run, const SyncPointBuffer *target, GirDomainFlag domain, u32 passes, u32 add,
    GirModule **module
) {
    *module = gir_module_new();
    GirValueId value = gir_ssa_import_buffer(*module, &target->buffer, GIR_ACCESS_NONE);
    for (u32 i = 0; i < passes; i++) {
        value = add_pass(*module, run->pipeline, value, domain, add);
    }

    GirProgram *program = gir_module_compile_roots(*module, &run->driver.pipelines, 1, &value);
    CHECK(program != GIR_NULLPTR);

    return program;
}

// executes a frame of chained passes adding `add` each, without waiting for it
static GirResult
sync_point_frame(
    SyncPointRun *run, const SyncPointBuffer *target, GirDomainFlag domain, u32 passes, u32 add,
    GirSyncPoint *sync_point
) {
    GirModule *module;
    GirProgram *program = sync_point_program(run, target, domain, passes, add, &module);
    GirResult result = GIR_ERROR_INVALID_PROGRAM;
    if (program) {
        result = gir_execute(program, module, &run->driver, sync_point);
        gir_program_free(program);
    }

    gir_module_free(module);
    CHECK(result == GIR_SUCCESS);

    return result;
}

static void
case_a_sync_point_waits_for_its_frame(SyncPointRun *run, const char *what) {
    SyncPointBuffer target;
    if (sync_point_buffer_new(run, &target)) {
        GirSyncPoint sync_point = {0};
        if (sync_point_frame(
                run,
                &target,
                GIR_DOMAIN_GRAPHICS,
                SYNC_POINT_HEAVY_PASSES,
                1,
                &sync_point
            ) == GIR_SUCCESS) {
            CHECK(sync_point.value != 0);
            // right after the submit the work may still run, a poll must not fail either way
            const GirResult polled = gir_wait(&run->driver, sync_point, 0);
            CHECK(polled == GIR_TIMEOUT || polled == GIR_SUCCESS);
            CHECK(gir_wait(&run->driver, sync_point, GIR_WAIT_FOREVER) == GIR_SUCCESS);
            // no device or queue wait: the sync point alone makes the write visible
            check_added(
                target.values,
                QUEUE_ELEMENTS,
                QUEUE_ELEMENTS,
                SYNC_POINT_HEAVY_PASSES,
                0,
                what
            );
            CHECK(gir_wait(&run->driver, sync_point, 0) == GIR_SUCCESS);
        }
    }

    CHECK(gir_vulkan_wait_idle(run->context) == GIR_SUCCESS);
    sync_point_buffer_free(run, &target);
}

// frames on one queue are ordered, so the last point covers the earlier ones
static void
case_sync_points_on_one_queue_increase(SyncPointRun *run, const char *what) {
    SyncPointBuffer targets[SYNC_POINT_FRAMES] = {0};
    GirSyncPoint sync_points[SYNC_POINT_FRAMES] = {0};
    u32 frames = 0;
    while (frames < SYNC_POINT_FRAMES && sync_point_buffer_new(run, &targets[frames])) {
        // each frame adds a distinct amount
        const GirResult result = sync_point_frame(
            run,
            &targets[frames],
            GIR_DOMAIN_GRAPHICS,
            200,
            frames + 1,
            &sync_points[frames]
        );
        if (result != GIR_SUCCESS) {
            break;
        }

        frames++;
    }

    CHECK(frames == SYNC_POINT_FRAMES);
    if (frames == SYNC_POINT_FRAMES) {
        CHECK(sync_points[0].value != 0);
        for (u32 i = 1; i < frames; i++) {
            CHECK(sync_points[i].queue == sync_points[0].queue);
            CHECK(sync_points[i].value > sync_points[i - 1].value);
        }

        const GirSyncPoint last = gir_last_sync_point(&run->driver, GIR_DOMAIN_GRAPHICS);
        CHECK(last.queue == sync_points[frames - 1].queue);
        CHECK(last.value == sync_points[frames - 1].value);
        CHECK(gir_wait(&run->driver, sync_points[frames - 1], GIR_WAIT_FOREVER) == GIR_SUCCESS);
        for (u32 i = 0; i < frames; i++) {
            CHECK(gir_wait(&run->driver, sync_points[i], 0) == GIR_SUCCESS);
            check_added(targets[i].values, QUEUE_ELEMENTS, QUEUE_ELEMENTS, 200 * (i + 1), 0, what);
        }
    }

    CHECK(gir_vulkan_wait_idle(run->context) == GIR_SUCCESS);
    for (u32 i = 0; i < SYNC_POINT_FRAMES; i++) {
        sync_point_buffer_free(run, &targets[i]);
    }
}

// one frame with a heavy pass on one domain and a light one on the other, its point covers both
// heavy graphics catches a point taken from the first submit, which is compute's
static void
case_a_sync_point_covers_the_queues_of_its_frame(
    const Env *env, SyncPointRun *run, GirDomainFlag heavy_domain, GirDomainFlag light_domain,
    const char *what
) {
    if (!env->compute_queue) {
        printf("note: %s: no second queue family, skipping\n", what);

        return;
    }

    SyncPointBuffer heavy = {0};
    SyncPointBuffer light = {0};
    const GIR_BOOL is_ready =
        sync_point_buffer_new(run, &heavy) && sync_point_buffer_new(run, &light);
    if (is_ready) {
        GirModule *module = gir_module_new();
        GirValueId heavy_value = gir_ssa_import_buffer(module, &heavy.buffer, GIR_ACCESS_NONE);
        for (u32 i = 0; i < SYNC_POINT_HEAVY_PASSES; i++) {
            heavy_value = add_pass(module, run->pipeline, heavy_value, heavy_domain, 1);
        }

        const GirValueId light_value =
            gir_ssa_import_buffer(module, &light.buffer, GIR_ACCESS_NONE);
        const GirValueId roots[2] = {
            heavy_value,
            add_pass(module, run->pipeline, light_value, light_domain, 3),
        };
        GirProgram *program = gir_module_compile_roots(module, &run->driver.pipelines, 2, roots);
        CHECK(program != GIR_NULLPTR);
        GirSyncPoint sync_point = {0};
        if (program) {
            const GirResult result = gir_execute(program, module, &run->driver, &sync_point);
            CHECK(result == GIR_SUCCESS);
            gir_program_free(program);
            if (result == GIR_SUCCESS) {
                CHECK(sync_point.value != 0);
                CHECK(gir_wait(&run->driver, sync_point, GIR_WAIT_FOREVER) == GIR_SUCCESS);
                check_added(
                    heavy.values,
                    QUEUE_ELEMENTS,
                    QUEUE_ELEMENTS,
                    SYNC_POINT_HEAVY_PASSES,
                    0,
                    what
                );
                check_added(light.values, QUEUE_ELEMENTS, QUEUE_ELEMENTS, 3, 0, what);

                // the compute queue has a point of its own, apart from graphics
                const GirSyncPoint compute = gir_last_sync_point(&run->driver, GIR_DOMAIN_COMPUTE);
                const GirSyncPoint graphics =
                    gir_last_sync_point(&run->driver, GIR_DOMAIN_GRAPHICS);
                CHECK(compute.queue != graphics.queue);
                CHECK(compute.value != 0);
                CHECK(gir_wait(&run->driver, compute, GIR_WAIT_FOREVER) == GIR_SUCCESS);
            }
        }

        gir_module_free(module);
    }

    CHECK(gir_vulkan_wait_idle(run->context) == GIR_SUCCESS);
    sync_point_buffer_free(run, &heavy);
    sync_point_buffer_free(run, &light);
}

// a spinning frame on one queue then one on another that snapshots the buffer
// the second goes out while the first runs, so a snapshot taken without waiting is partial
static void
case_frames_on_two_queues_keep_their_order(
    const Env *env, SyncPointRun *run, GirDomainFlag first, GirDomainFlag second, const char *what
) {
    if (!env->compute_queue) {
        printf("note: %s: no second queue family, skipping\n", what);

        return;
    }

    SyncPointBuffer target = {0};
    SyncPointBuffer snapshot = {0};
    GirModule *modules[2] = {0};
    GirProgram *programs[2] = {0};
    if (sync_point_buffer_new(run, &target) && sync_point_buffer_new(run, &snapshot)) {
        modules[0] = gir_module_new();
        GirValueId spun = gir_ssa_import_buffer(modules[0], &target.buffer, GIR_ACCESS_NONE);
        spun = spin_pass(modules[0], run, spun, first, SYNC_POINT_SPIN);
        programs[0] = gir_module_compile_roots(modules[0], &run->driver.pipelines, 1, &spun);
        CHECK(programs[0] != GIR_NULLPTR);
        modules[1] = gir_module_new();
        const GirValueId src = gir_ssa_import_buffer(modules[1], &target.buffer, GIR_ACCESS_NONE);
        const GirValueId dst = gir_ssa_import_buffer(modules[1], &snapshot.buffer, GIR_ACCESS_NONE);
        const GirResourceAccess attachments[] = {
            {src, GIR_ACCESS_COMPUTE_READ},
            {dst, GIR_ACCESS_COMPUTE_WRITE},
        };
        const AddPush constants = {.add = 0, .count = QUEUE_ELEMENTS};
        gir_ssa_begin_compute(modules[1], attachments, 2);
        gir_with_domain(modules[1], second);
        gir_bind_compute_pipeline(modules[1], run->snapshot);
        gir_ssa_bind_buffer(modules[1], 0, 0, src);
        gir_ssa_bind_buffer(modules[1], 0, 1, dst);
        gir_push_constant_bytes(modules[1], 0, sizeof(constants), &constants);
        gir_dispatch_invocations(modules[1], QUEUE_ELEMENTS, 1, 1);
        GirValueId ends[2];
        gir_ssa_end_compute(modules[1], ends);
        programs[1] = gir_module_compile_roots(modules[1], &run->driver.pipelines, 1, &ends[1]);
        CHECK(programs[1] != GIR_NULLPTR);

        // both are compiled first, so the second goes out right after the first
        GIR_BOOL is_submitted = programs[0] && programs[1];
        for (u32 i = 0; is_submitted && i < 2; i++) {
            is_submitted =
                gir_execute(programs[i], modules[i], &run->driver, GIR_NULLPTR) == GIR_SUCCESS;
            CHECK(is_submitted);
        }

        CHECK(gir_vulkan_wait_idle(run->context) == GIR_SUCCESS);
        if (is_submitted) {
            check_added(snapshot.values, QUEUE_ELEMENTS, QUEUE_ELEMENTS, SYNC_POINT_SPIN, 0, what);
        }
    }

    for (u32 i = 0; i < 2; i++) {
        if (programs[i]) {
            gir_program_free(programs[i]);
        }

        if (modules[i]) {
            gir_module_free(modules[i]);
        }
    }

    sync_point_buffer_free(run, &target);
    sync_point_buffer_free(run, &snapshot);
}

// records a frame of one spin pass into context and submits it, after the point unless it is zero
static GirResult
sync_point_spin_frame(
    SyncPointRun *run, GirContext *context, const SyncPointBuffer *target, GirDomainFlag domain,
    u32 repeats, GirSyncPoint after, GirSyncPoint *sync_point
) {
    GirModule *module = begin_module(context);
    gir_after(module, after);
    const GirValueId buffer = gir_import_buffer(module, &target->buffer, GIR_ACCESS_NONE);
    const GirResourceAccess attachments[] = {{buffer, GIR_ACCESS_COMPUTE_RW}};
    const SpinPush constants = {.add = 1, .count = QUEUE_ELEMENTS, .repeats = repeats};
    gir_begin_compute(module, attachments, 1);
    gir_with_domain(module, domain);
    gir_bind_compute_pipeline(module, run->spin);
    gir_bind_buffer(module, 0, 0, buffer);
    gir_push_constant_bytes(module, 0, sizeof(constants), &constants);
    gir_dispatch_invocations(module, QUEUE_ELEMENTS, 1, 1);
    gir_end_compute(module);
    // nothing in the frame reads the buffer after, so it is kept to keep the pass
    gir_keep(module, buffer);

    return gir_submit(context, sync_point);
}

// records a frame into context that snapshots src into dst, after the point unless it is zero
static GirResult
sync_point_snapshot_frame(
    SyncPointRun *run, GirContext *context, const SyncPointBuffer *src, const SyncPointBuffer *dst,
    GirDomainFlag domain, GirSyncPoint after
) {
    GirModule *module = begin_module(context);
    gir_after(module, after);
    const GirValueId from = gir_import_buffer(module, &src->buffer, GIR_ACCESS_NONE);
    const GirValueId to = gir_import_buffer(module, &dst->buffer, GIR_ACCESS_NONE);
    const GirResourceAccess attachments[] = {
        {from, GIR_ACCESS_COMPUTE_READ},
        {to, GIR_ACCESS_COMPUTE_WRITE},
    };
    const AddPush constants = {.add = 0, .count = QUEUE_ELEMENTS};
    gir_begin_compute(module, attachments, 2);
    gir_with_domain(module, domain);
    gir_bind_compute_pipeline(module, run->snapshot);
    gir_bind_buffer(module, 0, 0, from);
    gir_bind_buffer(module, 0, 1, to);
    gir_push_constant_bytes(module, 0, sizeof(constants), &constants);
    gir_dispatch_invocations(module, QUEUE_ELEMENTS, 1, 1);
    gir_end_compute(module);
    gir_keep(module, to);
    GirSyncPoint ignored;
    const GirResult result = gir_submit(context, &ignored);
    CHECK(result == GIR_SUCCESS);

    return result;
}

// a frame after another context's point starts once the point is reached
// the same frame without the point overlaps the spin, which shows the spin is long enough
static void
case_a_frame_after_a_point_waits_for_it(const Env *env, SyncPointRun *run, const char *what) {
    if (!env->compute_queue) {
        printf("note: %s: no second queue family, skipping\n", what);

        return;
    }

    GirContext *spinner = gir_context_new(&run->driver);
    GirContext *reader = gir_context_new(&run->driver);
    SyncPointBuffer targets[2] = {0};
    SyncPointBuffer snapshots[2] = {0};
    GIR_BOOL is_ready = spinner && reader;
    for (u32 i = 0; is_ready && i < 2; i++) {
        is_ready =
            sync_point_buffer_new(run, &targets[i]) && sync_point_buffer_new(run, &snapshots[i]);
    }

    CHECK(is_ready);
    // the first frame goes without the point, the second after it
    GIR_BOOL is_submitted = is_ready;
    for (u32 i = 0; is_submitted && i < 2; i++) {
        GirSyncPoint spun = {0};
        is_submitted = sync_point_spin_frame(
                           run,
                           spinner,
                           &targets[i],
                           GIR_DOMAIN_COMPUTE,
                           SYNC_POINT_SPIN,
                           (GirSyncPoint){0},
                           &spun
                       ) == GIR_SUCCESS &&
                       sync_point_snapshot_frame(
                           run,
                           reader,
                           &targets[i],
                           &snapshots[i],
                           GIR_DOMAIN_GRAPHICS,
                           i == 1 ? spun : (GirSyncPoint){0}
                       ) == GIR_SUCCESS;
        CHECK(gir_vulkan_wait_idle(run->context) == GIR_SUCCESS);
    }

    CHECK(is_submitted);
    if (is_submitted) {
        check_added(snapshots[1].values, QUEUE_ELEMENTS, QUEUE_ELEMENTS, SYNC_POINT_SPIN, 0, what);
        // without timelines every frame waits for all earlier ones, so nothing overlaps
        if (env->has_timeline) {
            GIR_BOOL is_partial = false;
            for (u32 i = 0; i < QUEUE_ELEMENTS; i++) {
                is_partial = is_partial || snapshots[0].values[i] != i + SYNC_POINT_SPIN;
            }

            if (!is_partial) {
                fprintf(stderr, "%s: a frame not after the spin saw all of it\n", what);
            }

            CHECK(is_partial);
        }
    }

    gir_context_free(spinner);
    gir_context_free(reader);
    for (u32 i = 0; i < 2; i++) {
        sync_point_buffer_free(run, &targets[i]);
        sync_point_buffer_free(run, &snapshots[i]);
    }
}

// a context busy on another queue holds up neither another context's frames nor their slots
// the other submits one frame more than it has in flight, so a shared ring would wait on the busy one
static void
case_a_busy_context_leaves_another_free(const Env *env, SyncPointRun *run, const char *what) {
    if (!env->compute_queue) {
        printf("note: %s: no second queue family, skipping\n", what);

        return;
    }

    // without timelines every frame hands off to every queue, so contexts still run in lockstep
    if (!env->has_timeline) {
        printf("note: %s: contexts run in lockstep without timelines, skipping\n", what);

        return;
    }

    GirContext *busy = gir_context_new(&run->driver);
    GirContext *other = gir_context_new(&run->driver);
    SyncPointBuffer heavy[SYNC_POINT_FRAMES_IN_FLIGHT] = {0};
    SyncPointBuffer light = {0};
    GIR_BOOL is_ready = busy && other && sync_point_buffer_new(run, &light);
    for (u32 i = 0; is_ready && i < SYNC_POINT_FRAMES_IN_FLIGHT; i++) {
        is_ready = sync_point_buffer_new(run, &heavy[i]);
    }

    CHECK(is_ready);
    GirSyncPoint busy_point = {0};
    GirSyncPoint other_point = {0};
    GIR_BOOL is_submitted = is_ready;
    for (u32 i = 0; is_submitted && i < SYNC_POINT_FRAMES_IN_FLIGHT; i++) {
        is_submitted = sync_point_spin_frame(
                           run,
                           busy,
                           &heavy[i],
                           GIR_DOMAIN_COMPUTE,
                           SYNC_POINT_SPIN,
                           (GirSyncPoint){0},
                           &busy_point
                       ) == GIR_SUCCESS;
    }

    for (u32 i = 0; is_submitted && i <= SYNC_POINT_FRAMES_IN_FLIGHT; i++) {
        is_submitted = sync_point_spin_frame(
                           run,
                           other,
                           &light,
                           GIR_DOMAIN_GRAPHICS,
                           1,
                           (GirSyncPoint){0},
                           &other_point
                       ) == GIR_SUCCESS;
    }

    CHECK(is_submitted);
    if (is_submitted) {
        CHECK(gir_wait(&run->driver, other_point, GIR_WAIT_FOREVER) == GIR_SUCCESS);
        const GirResult polled = gir_wait(&run->driver, busy_point, 0);
        if (polled != GIR_TIMEOUT) {
            fprintf(stderr, "%s: the other context's frames waited for the busy one\n", what);
        }

        CHECK(polled == GIR_TIMEOUT);
    }

    CHECK(gir_vulkan_wait_idle(run->context) == GIR_SUCCESS);
    if (is_submitted) {
        for (u32 i = 0; i < SYNC_POINT_FRAMES_IN_FLIGHT; i++) {
            check_added(heavy[i].values, QUEUE_ELEMENTS, QUEUE_ELEMENTS, SYNC_POINT_SPIN, 0, what);
        }

        check_added(
            light.values,
            QUEUE_ELEMENTS,
            QUEUE_ELEMENTS,
            SYNC_POINT_FRAMES_IN_FLIGHT + 1,
            0,
            what
        );
    }

    gir_context_free(busy);
    gir_context_free(other);
    for (u32 i = 0; i < SYNC_POINT_FRAMES_IN_FLIGHT; i++) {
        sync_point_buffer_free(run, &heavy[i]);
    }

    sync_point_buffer_free(run, &light);
}

// a point the driver never gave fails the frame before anything goes out, and the next frame runs
static void
case_a_frame_after_a_point_never_given_fails(SyncPointRun *run, const char *what) {
    GirContext *context = gir_context_new(&run->driver);
    SyncPointBuffer target = {0};
    const GIR_BOOL is_ready = context && sync_point_buffer_new(run, &target);
    CHECK(is_ready);
    if (is_ready) {
        const GirSyncPoint last = gir_last_sync_point(&run->driver, GIR_DOMAIN_GRAPHICS);
        const GirSyncPoint never_given[] = {
            {.queue = last.queue, .value = last.value + 1},
            {.queue = 99, .value = 1},
        };
        for (u32 i = 0; i < 2; i++) {
            GirSyncPoint sync_point = {.queue = 0, .value = 99};
            const GirResult result = sync_point_spin_frame(
                run,
                context,
                &target,
                GIR_DOMAIN_GRAPHICS,
                1,
                never_given[i],
                &sync_point
            );
            if (result != GIR_ERROR_DRIVER) {
                fprintf(stderr, "%s: a frame after a point never given gave %d\n", what, result);
            }

            CHECK(result == GIR_ERROR_DRIVER);
            CHECK(sync_point.value == 0);
        }

        GirSyncPoint sync_point = {0};
        const GirResult result =
            sync_point_spin_frame(run, context, &target, GIR_DOMAIN_GRAPHICS, 1, last, &sync_point);
        CHECK(result == GIR_SUCCESS);
        if (result == GIR_SUCCESS) {
            CHECK(gir_wait(&run->driver, sync_point, GIR_WAIT_FOREVER) == GIR_SUCCESS);
            check_added(target.values, QUEUE_ELEMENTS, QUEUE_ELEMENTS, 1, 0, what);
        }
    }

    CHECK(gir_vulkan_wait_idle(run->context) == GIR_SUCCESS);
    gir_context_free(context);
    sync_point_buffer_free(run, &target);
}

// freeing a context waits for its frames, so their writes are done with no other wait
static void
case_freeing_a_context_waits_for_its_frames(SyncPointRun *run, const char *what) {
    GirContext *context = gir_context_new(&run->driver);
    SyncPointBuffer target = {0};
    const GIR_BOOL is_ready = context && sync_point_buffer_new(run, &target);
    CHECK(is_ready);
    if (is_ready) {
        GirSyncPoint ignored;
        const GirResult result = sync_point_spin_frame(
            run,
            context,
            &target,
            GIR_DOMAIN_GRAPHICS,
            SYNC_POINT_SPIN,
            (GirSyncPoint){0},
            &ignored
        );
        CHECK(result == GIR_SUCCESS);
        gir_context_free(context);
        context = GIR_NULLPTR;
        if (result == GIR_SUCCESS) {
            check_added(target.values, QUEUE_ELEMENTS, QUEUE_ELEMENTS, SYNC_POINT_SPIN, 0, what);
        }
    }

    CHECK(gir_vulkan_wait_idle(run->context) == GIR_SUCCESS);
    gir_context_free(context);
    sync_point_buffer_free(run, &target);
}

// a frame on one queue gives a point on that queue, with no join on another
static void
case_a_frame_on_one_queue_gives_its_point(const Env *env, SyncPointRun *run, const char *what) {
    if (!env->compute_queue) {
        printf("note: %s: no second queue family, skipping\n", what);

        return;
    }

    SyncPointBuffer target = {0};
    if (sync_point_buffer_new(run, &target)) {
        GirSyncPoint sync_point = {0};
        if (sync_point_frame(run, &target, GIR_DOMAIN_COMPUTE, 1, 1, &sync_point) == GIR_SUCCESS) {
            const GirSyncPoint compute = gir_last_sync_point(&run->driver, GIR_DOMAIN_COMPUTE);
            if (sync_point.queue != compute.queue) {
                fprintf(stderr, "%s: a compute frame gave a point on another queue\n", what);
            }

            CHECK(sync_point.queue == compute.queue);
            CHECK(sync_point.value == compute.value);
        }
    }

    CHECK(gir_vulkan_wait_idle(run->context) == GIR_SUCCESS);
    sync_point_buffer_free(run, &target);
}

// a frame with nothing to submit has nothing to wait for
static void
case_an_empty_frame_gives_a_zero_sync_point(SyncPointRun *run, const char *what) {
    SyncPointBuffer idle = {0};
    if (sync_point_buffer_new(run, &idle)) {
        // the point held a value before
        GirSyncPoint sync_point = {.queue = 0, .value = 99};
        if (sync_point_frame(run, &idle, GIR_DOMAIN_GRAPHICS, 0, 0, &sync_point) == GIR_SUCCESS) {
            if (sync_point.value != 0) {
                fprintf(stderr, "%s: a frame without passes submitted work\n", what);
            }

            CHECK(sync_point.value == 0);
            CHECK(gir_wait(&run->driver, sync_point, 0) == GIR_SUCCESS);
        }
    }

    CHECK(gir_vulkan_wait_idle(run->context) == GIR_SUCCESS);
    sync_point_buffer_free(run, &idle);
}

// transfer queue

// what an upload adds to the source values, so a copy shows apart from the targets' own
#define TRANSFER_ADD 1000u
// a persistent buffer pair that copies bounce between, keeping the transfer queue busy
#define TRANSFER_LOAD_SIZE (64ull << 20)
#define TRANSFER_BOUNCES   32u
// what the load is filled with and so what an upload leaves in its target
#define TRANSFER_VALUE 0xA11CEu

typedef struct TransferLoad TransferLoad;
struct TransferLoad {
    GirBuffer buffers[2];
    GIR_BOOL is_made[2];
};

static GIR_BOOL
transfer_load_new(SyncPointRun *run, TransferLoad *load) {
    *load = (TransferLoad){0};
    const GirBufferInfo info = {
        .size = TRANSFER_LOAD_SIZE,
        .usage = GIR_BUFFER_USAGE_TRANSFER_SRC | GIR_BUFFER_USAGE_TRANSFER_DST,
        .location = GIR_MEMORY_LOCATION_GPU_ONLY,
    };
    for (u32 i = 0; i < 2; i++) {
        load->is_made[i] =
            create_persistent_buffer(run->context, &info, &load->buffers[i]) == GIR_SUCCESS;
        CHECK(load->is_made[i]);
    }

    return load->is_made[0] && load->is_made[1];
}

static void
transfer_load_free(SyncPointRun *run, TransferLoad *load) {
    for (u32 i = 0; i < 2; i++) {
        if (load->is_made[i]) {
            destroy_persistent_buffer(run->context, &load->buffers[i]);
        }
    }
}

// records a frame into context on transfer that fills the load, bounces it between its pair, then
// copies its start into target, which so holds TRANSFER_VALUE only once all of it ran
static GirResult
transfer_upload_frame(
    GirContext *context, const TransferLoad *load, const SyncPointBuffer *target,
    GirSyncPoint *sync_point
) {
    GirModule *module = begin_module(context);
    GirValueId pair[2];
    for (u32 i = 0; i < 2; i++) {
        pair[i] = gir_import_buffer(module, &load->buffers[i], GIR_ACCESS_NONE);
    }

    const GirValueId to = gir_import_buffer(module, &target->buffer, GIR_ACCESS_NONE);
    gir_fill_buffer(module, pair[0], TRANSFER_VALUE, 0, TRANSFER_LOAD_SIZE);
    gir_with_domain(module, GIR_DOMAIN_TRANSFER);
    const GirBufferCopy whole = {.size = TRANSFER_LOAD_SIZE};
    for (u32 i = 0; i < TRANSFER_BOUNCES; i++) {
        gir_copy_buffer(module, pair[i % 2], pair[(i + 1) % 2], &whole);
        gir_with_domain(module, GIR_DOMAIN_TRANSFER);
    }

    const GirBufferCopy start = {.size = QUEUE_ELEMENTS * sizeof(u32)};
    gir_copy_buffer(module, pair[TRANSFER_BOUNCES % 2], to, &start);
    gir_with_domain(module, GIR_DOMAIN_TRANSFER);
    gir_keep(module, to);

    return gir_submit(context, sync_point);
}

// an upload context on the transfer queue gives a point there and submits nothing to graphics
static void
case_an_upload_on_transfer_leaves_graphics_free(
    const Env *env, SyncPointRun *run, const char *what
) {
    if (!env->transfer_queue) {
        printf("note: %s: no transfer-only queue family, skipping\n", what);

        return;
    }

    GirContext *upload = gir_context_new(&run->driver);
    SyncPointBuffer src = {0};
    SyncPointBuffer dst = {0};
    const GIR_BOOL is_ready =
        upload && sync_point_buffer_new(run, &src) && sync_point_buffer_new(run, &dst);
    CHECK(is_ready);
    if (is_ready) {
        for (u32 i = 0; i < QUEUE_ELEMENTS; i++) {
            src.values[i] = i + TRANSFER_ADD;
        }

        const GirSyncPoint graphics = gir_last_sync_point(&run->driver, GIR_DOMAIN_GRAPHICS);
        const GirSyncPoint transfer = gir_last_sync_point(&run->driver, GIR_DOMAIN_TRANSFER);
        GirModule *module = begin_module(upload);
        const GirValueId from = gir_import_buffer(module, &src.buffer, GIR_ACCESS_NONE);
        const GirValueId to = gir_import_buffer(module, &dst.buffer, GIR_ACCESS_NONE);
        gir_copy_buffer(module, from, to, GIR_NULLPTR);
        gir_with_domain(module, GIR_DOMAIN_TRANSFER);
        gir_keep(module, to);
        GirSyncPoint uploaded = {0};
        CHECK(gir_submit(upload, &uploaded) == GIR_SUCCESS);
        CHECK(uploaded.queue == transfer.queue && uploaded.queue != graphics.queue);
        CHECK(uploaded.value > transfer.value);
        // the fence path hands every frame over through graphics
        if (env->has_timeline) {
            CHECK(gir_last_sync_point(&run->driver, GIR_DOMAIN_GRAPHICS).value == graphics.value);
        }

        CHECK(gir_wait(&run->driver, uploaded, GIR_WAIT_FOREVER) == GIR_SUCCESS);
        check_added(dst.values, QUEUE_ELEMENTS, QUEUE_ELEMENTS, TRANSFER_ADD, 0, what);
    }

    gir_context_free(upload);
    CHECK(gir_vulkan_wait_idle(run->context) == GIR_SUCCESS);
    sync_point_buffer_free(run, &src);
    sync_point_buffer_free(run, &dst);
}

// an upload context copies into an image on transfer, a render context reads it after the point
// an exclusive image goes back to graphics at the upload's end, a concurrent one stays put
// the second round finds the image sampled on graphics, a stage the transfer queue does not have
static void
case_an_image_upload_on_transfer_reads_back(
    const Env *env, SyncPointRun *run, GIR_BOOL is_concurrent, const char *what
) {
    if (!env->transfer_queue) {
        return;
    }

    const GirImageInfo info = {
        .extent = {QUEUE_ELEMENTS / 16, 16, 1},
        .format = GIR_FORMAT_R32_UINT,
        .usage =
            GIR_IMAGE_USAGE_TRANSFER_SRC | GIR_IMAGE_USAGE_TRANSFER_DST | GIR_IMAGE_USAGE_SAMPLED,
        .image_type = GIR_IMAGE_TYPE_2D,
        .view_type = GIR_IMAGE_VIEW_TYPE_2D,
        .mip_levels = 1,
        .array_layers = 1,
        .samples = GIR_SAMPLES_1,
        .location = GIR_MEMORY_LOCATION_GPU_ONLY,
        .is_concurrent = is_concurrent,
    };
    GirImage image = {0};
    const GIR_BOOL has_image = create_persistent_image(run->context, &info, &image) == GIR_SUCCESS;
    GirContext *upload = gir_context_new(&run->driver);
    GirContext *render = gir_context_new(&run->driver);
    SyncPointBuffer src = {0};
    SyncPointBuffer readback = {0};
    const GIR_BOOL is_ready = has_image && upload && render && sync_point_buffer_new(run, &src) &&
                              sync_point_buffer_new(run, &readback);
    CHECK(is_ready);
    for (u32 round = 0; is_ready && round < 2; round++) {
        for (u32 i = 0; i < QUEUE_ELEMENTS; i++) {
            src.values[i] = i + TRANSFER_ADD + round;
            readback.values[i] = 0;
        }

        GirModule *module;
        GirAccess found = GIR_ACCESS_NONE;
        if (round == 1) {
            // an empty pass on graphics leaves the image sampled
            module = begin_module(render);
            const GirValueId sampled = gir_import_image(module, &image, GIR_ACCESS_COPY_READ);
            const GirResourceAccess attachments[] = {{sampled, GIR_ACCESS_COMPUTE_SAMPLED}};
            gir_begin_compute(module, attachments, 1);
            gir_end_compute(module);
            gir_keep(module, sampled);
            GirSyncPoint seen = {0};
            CHECK(gir_submit(render, &seen) == GIR_SUCCESS);
            CHECK(gir_wait(&run->driver, seen, GIR_WAIT_FOREVER) == GIR_SUCCESS);
            found = GIR_ACCESS_COMPUTE_SAMPLED;
        }

        const GirSyncPoint graphics = gir_last_sync_point(&run->driver, GIR_DOMAIN_GRAPHICS);
        module = begin_module(upload);
        const GirValueId from = gir_import_buffer(module, &src.buffer, GIR_ACCESS_NONE);
        const GirValueId to = gir_import_image(module, &image, found);
        gir_copy_buffer_to_image(module, from, to);
        gir_with_domain(module, GIR_DOMAIN_TRANSFER);
        gir_keep(module, to);
        GirSyncPoint uploaded = {0};
        CHECK(gir_submit(upload, &uploaded) == GIR_SUCCESS);
        // only the hand-back of an exclusive image reaches graphics
        const GirSyncPoint after = gir_last_sync_point(&run->driver, GIR_DOMAIN_GRAPHICS);
        if (env->has_timeline) {
            CHECK((after.value != graphics.value) == !is_concurrent);
        }

        module = begin_module(render);
        gir_after(module, uploaded);
        const GirValueId shown = gir_import_image(module, &image, GIR_ACCESS_COPY_WRITE);
        const GirValueId out = gir_import_buffer(module, &readback.buffer, GIR_ACCESS_NONE);
        gir_copy_image_to_buffer(module, shown, out);
        gir_keep(module, out);
        GirSyncPoint read = {0};
        CHECK(gir_submit(render, &read) == GIR_SUCCESS);
        CHECK(gir_wait(&run->driver, read, GIR_WAIT_FOREVER) == GIR_SUCCESS);
        check_added(readback.values, QUEUE_ELEMENTS, QUEUE_ELEMENTS, TRANSFER_ADD + round, 0, what);
    }

    gir_context_free(upload);
    gir_context_free(render);
    CHECK(gir_vulkan_wait_idle(run->context) == GIR_SUCCESS);
    sync_point_buffer_free(run, &src);
    sync_point_buffer_free(run, &readback);
    if (has_image) {
        destroy_persistent_image(run->context, &image);
    }
}

// a render frame after an upload's point sees all of it, as does a frame of the upload's own
// context with no point; a render frame with neither overlaps the upload, so the load is long
static void
case_a_frame_after_an_upload_waits_for_it(const Env *env, SyncPointRun *run, const char *what) {
    if (!env->transfer_queue) {
        return;
    }

    TransferLoad load;
    const GIR_BOOL has_load = transfer_load_new(run, &load);
    GirContext *upload = gir_context_new(&run->driver);
    GirContext *render = gir_context_new(&run->driver);
    SyncPointBuffer targets[3] = {0};
    SyncPointBuffer snapshots[3] = {0};
    GIR_BOOL is_ready = has_load && upload && render;
    for (u32 i = 0; is_ready && i < 3; i++) {
        is_ready =
            sync_point_buffer_new(run, &targets[i]) && sync_point_buffer_new(run, &snapshots[i]);
    }

    CHECK(is_ready);
    // every plan is compiled first, so the frames below spend their time on the GPU
    GIR_BOOL is_submitted = is_ready;
    for (u32 i = 0; is_submitted && i < 3; i++) {
        GirSyncPoint uploaded = {0};
        is_submitted = transfer_upload_frame(upload, &load, &targets[i], &uploaded) == GIR_SUCCESS;
        is_submitted = is_submitted && sync_point_snapshot_frame(
                                           run,
                                           i == 2 ? upload : render,
                                           &targets[i],
                                           &snapshots[i],
                                           GIR_DOMAIN_GRAPHICS,
                                           (GirSyncPoint){0}
                                       ) == GIR_SUCCESS;
        CHECK(gir_vulkan_wait_idle(run->context) == GIR_SUCCESS);
    }

    for (u32 i = 0; is_submitted && i < 3; i++) {
        for (u32 j = 0; j < QUEUE_ELEMENTS; j++) {
            targets[i].values[j] = j;
            snapshots[i].values[j] = j;
        }
    }

    // the reader is another context without the point, then after it, then the upload's own
    for (u32 i = 0; is_submitted && i < 3; i++) {
        GirSyncPoint uploaded = {0};
        is_submitted =
            transfer_upload_frame(upload, &load, &targets[i], &uploaded) == GIR_SUCCESS &&
            sync_point_snapshot_frame(
                run,
                i == 2 ? upload : render,
                &targets[i],
                &snapshots[i],
                GIR_DOMAIN_GRAPHICS,
                i == 1 ? uploaded : (GirSyncPoint){0}
            ) == GIR_SUCCESS;
        CHECK(gir_vulkan_wait_idle(run->context) == GIR_SUCCESS);
    }

    CHECK(is_submitted);
    if (is_submitted) {
        check_added(snapshots[1].values, QUEUE_ELEMENTS, 0, 0, TRANSFER_VALUE, what);
        check_added(snapshots[2].values, QUEUE_ELEMENTS, 0, 0, TRANSFER_VALUE, what);
        // without timelines every frame waits for all earlier ones, so nothing overlaps
        if (env->has_timeline) {
            GIR_BOOL is_partial = false;
            for (u32 i = 0; i < QUEUE_ELEMENTS; i++) {
                is_partial = is_partial || snapshots[0].values[i] != TRANSFER_VALUE;
            }

            if (!is_partial) {
                fprintf(stderr, "%s: a frame not after the upload saw all of it\n", what);
            }

            CHECK(is_partial);
        }
    }

    gir_context_free(upload);
    gir_context_free(render);
    for (u32 i = 0; i < 3; i++) {
        sync_point_buffer_free(run, &targets[i]);
        sync_point_buffer_free(run, &snapshots[i]);
    }

    if (has_load) {
        transfer_load_free(run, &load);
    }
}

// one frame copies on transfer what a graphics pass and a graphics clear just wrote
// the barriers on the transfer queue name stages only graphics has, which the driver must clamp
static void
case_a_copy_on_transfer_reads_what_graphics_wrote(
    const Env *env, SyncPointRun *run, GIR_BOOL is_concurrent, const char *what
) {
    if (!env->transfer_queue) {
        return;
    }

    const GirImageInfo info = {
        .extent = {QUEUE_ELEMENTS / 16, 16, 1},
        .format = GIR_FORMAT_R32_UINT,
        .usage = GIR_IMAGE_USAGE_TRANSFER_SRC | GIR_IMAGE_USAGE_TRANSFER_DST,
        .image_type = GIR_IMAGE_TYPE_2D,
        .view_type = GIR_IMAGE_VIEW_TYPE_2D,
        .mip_levels = 1,
        .array_layers = 1,
        .samples = GIR_SAMPLES_1,
        .location = GIR_MEMORY_LOCATION_GPU_ONLY,
        .is_concurrent = is_concurrent,
    };
    GirImage image = {0};
    const GIR_BOOL has_image = create_persistent_image(run->context, &info, &image) == GIR_SUCCESS;
    GirContext *context = gir_context_new(&run->driver);
    SyncPointBuffer src = {0};
    SyncPointBuffer mid = {0};
    SyncPointBuffer out = {0};
    SyncPointBuffer texels = {0};
    const GIR_BOOL is_ready = has_image && context && sync_point_buffer_new(run, &src) &&
                              sync_point_buffer_new(run, &mid) &&
                              sync_point_buffer_new(run, &out) &&
                              sync_point_buffer_new(run, &texels);
    CHECK(is_ready);
    if (is_ready) {
        for (u32 i = 0; i < QUEUE_ELEMENTS; i++) {
            src.values[i] = i + TRANSFER_ADD;
            out.values[i] = 0;
            texels.values[i] = 0;
        }

        GirModule *module = begin_module(context);
        const GirValueId from = gir_import_buffer(module, &src.buffer, GIR_ACCESS_NONE);
        const GirValueId between = gir_import_buffer(module, &mid.buffer, GIR_ACCESS_NONE);
        const GirValueId to = gir_import_buffer(module, &out.buffer, GIR_ACCESS_NONE);
        const GirResourceAccess attachments[] = {
            {from, GIR_ACCESS_COMPUTE_READ},
            {between, GIR_ACCESS_COMPUTE_WRITE},
        };
        const AddPush constants = {.add = 0, .count = QUEUE_ELEMENTS};
        gir_begin_compute(module, attachments, 2);
        gir_bind_compute_pipeline(module, run->snapshot);
        gir_bind_buffer(module, 0, 0, from);
        gir_bind_buffer(module, 0, 1, between);
        gir_push_constant_bytes(module, 0, sizeof(constants), &constants);
        gir_dispatch_invocations(module, QUEUE_ELEMENTS, 1, 1);
        gir_end_compute(module);
        gir_copy_buffer(module, between, to, GIR_NULLPTR);
        gir_with_domain(module, GIR_DOMAIN_TRANSFER);
        gir_keep(module, to);

        const GirValueId cleared = gir_import_image(module, &image, GIR_ACCESS_NONE);
        const GirValueId read = gir_import_buffer(module, &texels.buffer, GIR_ACCESS_NONE);
        const GirClearValue color = {.color_u32 = {TRANSFER_VALUE, 0, 0, 0}};
        gir_clear(module, cleared, &color);
        gir_copy_image_to_buffer(module, cleared, read);
        gir_with_domain(module, GIR_DOMAIN_TRANSFER);
        gir_keep(module, read);
        GirSyncPoint done = {0};
        CHECK(gir_submit(context, &done) == GIR_SUCCESS);
        CHECK(gir_wait(&run->driver, done, GIR_WAIT_FOREVER) == GIR_SUCCESS);
        check_added(out.values, QUEUE_ELEMENTS, QUEUE_ELEMENTS, TRANSFER_ADD, 0, what);
        check_added(texels.values, QUEUE_ELEMENTS, 0, 0, TRANSFER_VALUE, what);
    }

    gir_context_free(context);
    CHECK(gir_vulkan_wait_idle(run->context) == GIR_SUCCESS);
    sync_point_buffer_free(run, &src);
    sync_point_buffer_free(run, &mid);
    sync_point_buffer_free(run, &out);
    sync_point_buffer_free(run, &texels);
    if (has_image) {
        destroy_persistent_image(run->context, &image);
    }
}

// an upload after a render context's point copies all the render wrote, one without overlaps it
static void
case_an_upload_after_a_render_point_waits_for_it(
    const Env *env, SyncPointRun *run, const char *what
) {
    if (!env->transfer_queue) {
        return;
    }

    GirContext *render = gir_context_new(&run->driver);
    GirContext *upload = gir_context_new(&run->driver);
    SyncPointBuffer targets[2] = {0};
    SyncPointBuffer copies[2] = {0};
    GIR_BOOL is_ready = render && upload;
    for (u32 i = 0; is_ready && i < 2; i++) {
        is_ready =
            sync_point_buffer_new(run, &targets[i]) && sync_point_buffer_new(run, &copies[i]);
    }

    CHECK(is_ready);
    // the first upload goes without the point, the second after it
    GIR_BOOL is_submitted = is_ready;
    for (u32 i = 0; is_submitted && i < 2; i++) {
        GirSyncPoint spun = {0};
        is_submitted = sync_point_spin_frame(
                           run,
                           render,
                           &targets[i],
                           GIR_DOMAIN_GRAPHICS,
                           SYNC_POINT_SPIN,
                           (GirSyncPoint){0},
                           &spun
                       ) == GIR_SUCCESS;
        if (is_submitted) {
            GirModule *module = begin_module(upload);
            gir_after(module, i == 1 ? spun : (GirSyncPoint){0});
            const GirValueId from = gir_import_buffer(module, &targets[i].buffer, GIR_ACCESS_NONE);
            const GirValueId to = gir_import_buffer(module, &copies[i].buffer, GIR_ACCESS_NONE);
            gir_copy_buffer(module, from, to, GIR_NULLPTR);
            gir_with_domain(module, GIR_DOMAIN_TRANSFER);
            gir_keep(module, to);
            GirSyncPoint uploaded = {0};
            is_submitted = gir_submit(upload, &uploaded) == GIR_SUCCESS;
        }

        CHECK(gir_vulkan_wait_idle(run->context) == GIR_SUCCESS);
    }

    CHECK(is_submitted);
    if (is_submitted) {
        check_added(copies[1].values, QUEUE_ELEMENTS, QUEUE_ELEMENTS, SYNC_POINT_SPIN, 0, what);
        if (env->has_timeline) {
            GIR_BOOL is_partial = false;
            for (u32 i = 0; i < QUEUE_ELEMENTS; i++) {
                is_partial = is_partial || copies[0].values[i] != i + SYNC_POINT_SPIN;
            }

            if (!is_partial) {
                fprintf(stderr, "%s: an upload not after the render saw all of it\n", what);
            }

            CHECK(is_partial);
        }
    }

    gir_context_free(render);
    gir_context_free(upload);
    for (u32 i = 0; i < 2; i++) {
        sync_point_buffer_free(run, &targets[i]);
        sync_point_buffer_free(run, &copies[i]);
    }
}

#define MAPPED_SPIN 20000u

// frames whose compute input is a mapped transient buffer, submitted back to back
// each spins on its output before reading the input, so a slot recycled too early shows
static void
case_a_mapped_input_feeds_a_compute_pass(SyncPointRun *run, const char *what) {
    GirContext *context = gir_context_new(&run->driver);
    CHECK(context != GIR_NULLPTR);
    SyncPointBuffer results[MAPPED_FRAMES];
    memset(results, 0, sizeof(results));
    u32 ready = 0;
    while (context && ready < MAPPED_FRAMES && sync_point_buffer_new(run, &results[ready])) {
        ready++;
    }

    const GirBufferInfo info = {
        .size = QUEUE_ELEMENTS * sizeof(u32),
        .usage = GIR_BUFFER_USAGE_STORAGE,
        .location = GIR_MEMORY_LOCATION_CPU_TO_GPU,
        .name = "mapped input",
    };
    GIR_BOOL is_submitted = ready == MAPPED_FRAMES;
    GirModule *module = GIR_NULLPTR;
    if (is_submitted) {
        // a frame begun and not submitted is aborted by the next begin
        CHECK(gir_begin(context, &module) == GIR_SUCCESS);
    }

    for (u32 i = 0; is_submitted && i < MAPPED_FRAMES; i++) {
        const GirResult begun = gir_begin(context, &module);
        CHECK(begun == GIR_SUCCESS);
        if (begun != GIR_SUCCESS) {
            is_submitted = false;
            break;
        }

        const GirAllocator frame = gir_frame_allocator(context);
        GirBuffer input_buffer;
        const GirResult mapping = gir_allocate_buffer(&frame, &info, &input_buffer);
        CHECK(mapping == GIR_SUCCESS);
        if (mapping != GIR_SUCCESS) {
            is_submitted = false;
            break;
        }

        const GirValueId input = gir_import_buffer(module, &input_buffer, GIR_ACCESS_HOST_WRITE);
        u32 *values = input_buffer.mapped;
        for (u32 j = 0; j < QUEUE_ELEMENTS; j++) {
            values[j] = j + i * 1000;
        }

        const GirValueId output = gir_import_buffer(module, &results[i].buffer, GIR_ACCESS_NONE);
        const GirResourceAccess spun[] = {{output, GIR_ACCESS_COMPUTE_RW}};
        const SpinPush spin = {.add = 1, .count = QUEUE_ELEMENTS, .repeats = MAPPED_SPIN};
        gir_begin_compute(module, spun, 1);
        gir_bind_compute_pipeline(module, run->spin);
        gir_bind_buffer(module, 0, 0, output);
        gir_push_constant_bytes(module, 0, sizeof(spin), &spin);
        gir_dispatch_invocations(module, QUEUE_ELEMENTS, 1, 1);
        gir_end_compute(module);
        // the output is read too, which keeps the spin before the snapshot
        const GirResourceAccess attachments[] = {
            {input, GIR_ACCESS_COMPUTE_READ},
            {output, GIR_ACCESS_COMPUTE_RW},
        };
        const AddPush constants = {.add = i + 1, .count = QUEUE_ELEMENTS};
        gir_begin_compute(module, attachments, 2);
        gir_bind_compute_pipeline(module, run->snapshot);
        gir_bind_buffer(module, 0, 0, input);
        gir_bind_buffer(module, 0, 1, output);
        gir_push_constant_bytes(module, 0, sizeof(constants), &constants);
        gir_dispatch_invocations(module, QUEUE_ELEMENTS, 1, 1);
        gir_end_compute(module);
        gir_export_to(module, output, GIR_ACCESS_HOST_READ, GIR_DOMAIN_HOST);
        const GirResult result = gir_submit(context, GIR_NULLPTR);
        CHECK(result == GIR_SUCCESS);
        is_submitted = result == GIR_SUCCESS;
    }

    CHECK(gir_vulkan_wait_idle(run->context) == GIR_SUCCESS);
    if (is_submitted) {
        for (u32 i = 0; i < MAPPED_FRAMES; i++) {
            char frame_what[256];
            snprintf(frame_what, sizeof(frame_what), "%s: mapped input, frame %u", what, i);
            check_added(
                results[i].values,
                QUEUE_ELEMENTS,
                QUEUE_ELEMENTS,
                i * 1001 + 1,
                0,
                frame_what
            );
        }

        const GirContextStats stats = gir_context_stats(context);
        CHECK(stats.misses == 1 && stats.hits == MAPPED_FRAMES - 1);
        CHECK(stats.record_errors == 0);
        // a frame begun and not submitted is aborted when the context is freed
        CHECK(gir_begin(context, &module) == GIR_SUCCESS);
    }

    gir_context_free(context);
    for (u32 i = 0; i < ready; i++) {
        sync_point_buffer_free(run, &results[i]);
    }
}

static void
case_a_sync_point_beyond_the_last_submit_is_invalid(SyncPointRun *run) {
    const GirSyncPoint last = gir_last_sync_point(&run->driver, GIR_DOMAIN_GRAPHICS);
    CHECK(gir_wait(&run->driver, (GirSyncPoint){last.queue, last.value + 1}, 0) == GIR_ERROR_DRIVER);
    CHECK(gir_wait(&run->driver, (GirSyncPoint){.queue = 99, .value = 1}, 0) == GIR_ERROR_DRIVER);
    CHECK(gir_wait(&run->driver, (GirSyncPoint){0}, 0) == GIR_SUCCESS);
}

// a snapshot frame of src into dst adding add, with the frees run between record and submit
typedef struct FreeFrame FreeFrame;
struct FreeFrame {
    SyncPointBuffer src;
    SyncPointBuffer dst;
    GIR_BOOL is_ready;
};

#define FREE_ADD 7u

// the device is idle, so earlier frees are reaped and none are pending
static GIR_BOOL
free_frame_new(SyncPointRun *run, FreeFrame *frame) {
    *frame = (FreeFrame){0};
    CHECK(gir_vulkan_wait_idle(run->context) == GIR_SUCCESS);
    CHECK(gir_vulkan_garbage_len(run->context) == 0);
    frame->is_ready =
        sync_point_buffer_new(run, &frame->src) && sync_point_buffer_new(run, &frame->dst);
    if (frame->is_ready) {
        memset(frame->dst.values, 0, QUEUE_ELEMENTS * sizeof(u32));
    }

    return frame->is_ready;
}

// the source is freed before the submit, or right after it with no wait
static void
case_freeing_a_persistent_buffer_waits_for_its_frame(
    SyncPointRun *run, GIR_BOOL is_freed_early, const char *what
) {
    char label[256];
    snprintf(
        label,
        sizeof(label),
        "%s: free %s",
        what,
        is_freed_early ? "before submit" : "after submit"
    );
    FreeFrame frame;
    GirContext *context = gir_context_new(&run->driver);
    CHECK(context != GIR_NULLPTR);
    if (free_frame_new(run, &frame) && context) {
        GirModule *module = begin_module(context);
        const GirValueId from = gir_import_buffer(module, &frame.src.buffer, GIR_ACCESS_NONE);
        const GirValueId to = gir_import_buffer(module, &frame.dst.buffer, GIR_ACCESS_NONE);
        const GirResourceAccess attachments[] = {
            {from, GIR_ACCESS_COMPUTE_READ},
            {to, GIR_ACCESS_COMPUTE_WRITE},
        };
        const AddPush constants = {.add = FREE_ADD, .count = QUEUE_ELEMENTS};
        gir_begin_compute(module, attachments, 2);
        gir_bind_compute_pipeline(module, run->snapshot);
        gir_bind_buffer(module, 0, 0, from);
        gir_bind_buffer(module, 0, 1, to);
        gir_push_constant_bytes(module, 0, sizeof(constants), &constants);
        gir_dispatch_invocations(module, QUEUE_ELEMENTS, 1, 1);
        gir_end_compute(module);
        gir_keep(module, to);
        if (is_freed_early) {
            destroy_persistent_buffer(run->context, &frame.src.buffer);
            CHECK(gir_vulkan_garbage_len(run->context) == 1);
        }

        GirSyncPoint point = {0};
        const GirResult submitted = gir_submit(context, &point);
        CHECK(submitted == GIR_SUCCESS);
        if (!is_freed_early) {
            destroy_persistent_buffer(run->context, &frame.src.buffer);
            CHECK(gir_vulkan_garbage_len(run->context) == 1);
        }

        if (submitted == GIR_SUCCESS) {
            CHECK(gir_wait(&run->driver, point, GIR_WAIT_FOREVER) == GIR_SUCCESS);
            // without timelines the frame's handoffs on the other queues may end after its point
            const GirDomainFlag domains[] = {
                GIR_DOMAIN_GRAPHICS,
                GIR_DOMAIN_COMPUTE,
                GIR_DOMAIN_TRANSFER,
            };
            for (u32 i = 0; i < 3; i++) {
                const GirSyncPoint last = gir_last_sync_point(&run->driver, domains[i]);
                CHECK(gir_wait(&run->driver, last, GIR_WAIT_FOREVER) == GIR_SUCCESS);
            }

            // the next frame's begin reaps it, and it is aborted by the context's free
            begin_module(context);
            CHECK(gir_vulkan_garbage_len(run->context) == 0);
            check_added(frame.dst.values, QUEUE_ELEMENTS, QUEUE_ELEMENTS, FREE_ADD, 0, label);
        }
    }

    if (context) {
        gir_context_free(context);
    }

    CHECK(gir_vulkan_wait_idle(run->context) == GIR_SUCCESS);
    if (frame.is_ready) {
        sync_point_buffer_free(run, &frame.dst);
    } else if (frame.src.values) {
        destroy_persistent_buffer(run->context, &frame.src.buffer);
    }
}

#define ALLOC_THREADS    4u
#define ALLOC_ITERATIONS 200u
#define ALLOC_FRAMES     50u

typedef struct AllocThread AllocThread;
struct AllocThread {
    const GirDriver *driver;
    u32 id;
    // failures counted here, the main thread checks them
    u32 failures;
    GirThread *thread;
};

static void
alloc_thread_run(void *user) {
    AllocThread *self = user;
    const GirAllocator persistent = gir_persistent_allocator(self->driver);
    for (u32 i = 0; i < ALLOC_ITERATIONS; i++) {
        const GirBufferInfo info = {
            .size = 256 + ((u64)i * 37 + self->id * 101) % 4096,
            .usage = GIR_BUFFER_USAGE_STORAGE | GIR_BUFFER_USAGE_TRANSFER_SRC,
            .location = GIR_MEMORY_LOCATION_CPU_TO_GPU,
        };
        GirBuffer buffer;
        if (gir_allocate_buffer(&persistent, &info, &buffer) != GIR_SUCCESS || !buffer.mapped) {
            self->failures++;

            continue;
        }

        const u8 pattern = (u8)(i ^ (self->id * 17));
        u8 *bytes = buffer.mapped;
        memset(bytes, pattern, (usize)info.size);
        for (u32 j = 0; j < info.size; j++) {
            if (bytes[j] != pattern) {
                self->failures++;

                break;
            }
        }

        gir_free_buffer(&persistent, &buffer);
        if (i % 10 == 0) {
            const GirImageInfo image_info = {
                .extent = {8, 8, 1},
                .format = GIR_FORMAT_RGBA8_UNORM,
                .usage = GIR_IMAGE_USAGE_SAMPLED | GIR_IMAGE_USAGE_TRANSFER_DST,
                .image_type = GIR_IMAGE_TYPE_2D,
                .view_type = GIR_IMAGE_VIEW_TYPE_2D,
                .mip_levels = 1,
                .array_layers = 1,
                .samples = GIR_SAMPLES_1,
                .location = GIR_MEMORY_LOCATION_GPU_ONLY,
            };
            GirImage image;
            if (gir_allocate_image(&persistent, &image_info, &image) != GIR_SUCCESS) {
                self->failures++;

                continue;
            }

            gir_free_image(&persistent, &image);
        }
    }
}

// threads allocate and free persistent resources while the main thread runs frames
static void
case_persistent_allocations_from_threads_while_frames_run(SyncPointRun *run, const char *what) {
    FreeFrame frame;
    GirContext *context = gir_context_new(&run->driver);
    CHECK(context != GIR_NULLPTR);
    if (free_frame_new(run, &frame) && context) {
        AllocThread threads[ALLOC_THREADS];
        for (u32 i = 0; i < ALLOC_THREADS; i++) {
            threads[i] = (AllocThread){.driver = &run->driver, .id = i};
            threads[i].thread = gir_thread_start(alloc_thread_run, &threads[i]);
            CHECK(threads[i].thread != GIR_NULLPTR);
        }

        for (u32 i = 0; i < ALLOC_FRAMES; i++) {
            CHECK(
                sync_point_snapshot_frame(
                    run,
                    context,
                    &frame.src,
                    &frame.dst,
                    GIR_DOMAIN_COMPUTE,
                    (GirSyncPoint){0}
                ) == GIR_SUCCESS
            );
        }

        for (u32 i = 0; i < ALLOC_THREADS; i++) {
            if (threads[i].thread) {
                gir_thread_join(threads[i].thread);
            }

            CHECK(threads[i].failures == 0);
        }

        CHECK(gir_vulkan_wait_idle(run->context) == GIR_SUCCESS);
        CHECK(gir_vulkan_garbage_len(run->context) == 0);
        check_added(frame.dst.values, QUEUE_ELEMENTS, QUEUE_ELEMENTS, 0, 0, what);
    }

    if (context) {
        gir_context_free(context);
    }

    CHECK(gir_vulkan_wait_idle(run->context) == GIR_SUCCESS);
    if (frame.is_ready) {
        sync_point_buffer_free(run, &frame.src);
        sync_point_buffer_free(run, &frame.dst);
    }
}

static void
test_sync_points(const Env *env) {
    char what[192];
    snprintf(what, sizeof(what), "%s: sync points", env->label);
    snprintf(current_env, sizeof(current_env), "%s", what);
    SyncPointRun run = {
        .pipeline = GIR_INVALID_PIPELINE,
        .snapshot = GIR_INVALID_PIPELINE,
        .spin = GIR_INVALID_PIPELINE,
    };
    run.context = new_context_frames(env, env->model, SYNC_POINT_FRAMES_IN_FLIGHT);
    if (!run.context) {
        return;
    }

    run.driver = gir_vulkan_driver(run.context);
    if (create_add_pipeline(&run.driver, &run.compute, &run.pipeline) &&
        create_snapshot_pipeline(&run) && create_spin_pipeline(&run)) {
        case_a_sync_point_waits_for_its_frame(&run, what);
        case_sync_points_on_one_queue_increase(&run, what);
        case_a_sync_point_covers_the_queues_of_its_frame(
            env,
            &run,
            GIR_DOMAIN_COMPUTE,
            GIR_DOMAIN_GRAPHICS,
            what
        );
        case_a_sync_point_covers_the_queues_of_its_frame(
            env,
            &run,
            GIR_DOMAIN_GRAPHICS,
            GIR_DOMAIN_COMPUTE,
            what
        );
        case_frames_on_two_queues_keep_their_order(
            env,
            &run,
            GIR_DOMAIN_GRAPHICS,
            GIR_DOMAIN_COMPUTE,
            what
        );
        case_frames_on_two_queues_keep_their_order(
            env,
            &run,
            GIR_DOMAIN_COMPUTE,
            GIR_DOMAIN_GRAPHICS,
            what
        );
        case_a_frame_on_one_queue_gives_its_point(env, &run, what);
        case_a_busy_context_leaves_another_free(env, &run, what);
        case_a_frame_after_a_point_waits_for_it(env, &run, what);
        case_a_frame_after_a_point_never_given_fails(&run, what);
        case_freeing_a_context_waits_for_its_frames(&run, what);
        case_a_mapped_input_feeds_a_compute_pass(&run, what);
        case_an_upload_on_transfer_leaves_graphics_free(env, &run, what);
        case_an_image_upload_on_transfer_reads_back(env, &run, true, what);
        case_an_image_upload_on_transfer_reads_back(env, &run, false, what);
        case_a_frame_after_an_upload_waits_for_it(env, &run, what);
        case_a_copy_on_transfer_reads_what_graphics_wrote(env, &run, true, what);
        case_a_copy_on_transfer_reads_what_graphics_wrote(env, &run, false, what);
        case_an_upload_after_a_render_point_waits_for_it(env, &run, what);
        case_an_empty_frame_gives_a_zero_sync_point(&run, what);
        case_a_sync_point_beyond_the_last_submit_is_invalid(&run);
        case_freeing_a_persistent_buffer_waits_for_its_frame(&run, false, what);
        case_freeing_a_persistent_buffer_waits_for_its_frame(&run, true, what);
        case_persistent_allocations_from_threads_while_frames_run(&run, what);
    }

    if (run.pipeline != GIR_INVALID_PIPELINE) {
        run.driver.destroy_pipeline(run.driver.user, run.pipeline);
    }

    if (run.snapshot != GIR_INVALID_PIPELINE) {
        run.driver.destroy_pipeline(run.driver.user, run.snapshot);
    }

    if (run.spin != GIR_INVALID_PIPELINE) {
        run.driver.destroy_pipeline(run.driver.user, run.spin);
    }

    compute_free(&run.compute);
    compute_free(&run.snapshot_compute);
    compute_free(&run.spin_compute);
    gir_vulkan_context_free(run.context);
}

// swapchain

#ifdef GIR_TEST_HAS_WINDOW

#define SWAP_FRAMES   128u
#define SWAP_MAX_SIZE 128u

typedef struct Swap Swap;
struct Swap {
    VkSwapchainKHR swapchain;
    GirExternalSwapchain external;
    GirExtent2D extent;
    u32 images;
};

// a FIFO swapchain of the window's current size, BGRA8 with the usages the tests need
static GIR_BOOL
swap_create(const Env *env, Swap *swap) {
    *swap = (Swap){0};
    VkSurfaceCapabilitiesKHR caps;
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(env->physical_device, env->surface, &caps) !=
        VK_SUCCESS) {
        return false;
    }

    const VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                    VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                    VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    u32 formats_len = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(
        env->physical_device,
        env->surface,
        &formats_len,
        GIR_NULLPTR
    );
    VkSurfaceFormatKHR *formats = calloc(formats_len ? formats_len : 1, sizeof(*formats));
    vkGetPhysicalDeviceSurfaceFormatsKHR(env->physical_device, env->surface, &formats_len, formats);
    GIR_BOOL has_format = false;
    VkColorSpaceKHR color_space = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    for (u32 i = 0; i < formats_len; i++) {
        if (formats[i].format == VK_FORMAT_B8G8R8A8_UNORM) {
            has_format = true;
            color_space = formats[i].colorSpace;
        }
    }

    free(formats);
    if (!has_format || (caps.supportedUsageFlags & usage) != usage) {
        printf("note: %s: the surface lacks BGRA8 or the usages, skipping\n", env->label);

        return false;
    }

    const GIR_BOOL is_sized = caps.currentExtent.width != 0xFFFFFFFFu;
    swap->extent.width = is_sized ? caps.currentExtent.width : 64;
    swap->extent.height = is_sized ? caps.currentExtent.height : 64;
    if (swap->extent.width == 0 || swap->extent.height == 0 || swap->extent.width > SWAP_MAX_SIZE ||
        swap->extent.height > SWAP_MAX_SIZE) {
        return false;
    }

    u32 min_images = caps.minImageCount > 3 ? caps.minImageCount : 3;
    if (caps.maxImageCount != 0 && min_images > caps.maxImageCount) {
        min_images = caps.maxImageCount;
    }

    const VkCompositeAlphaFlagBitsKHR alpha =
        (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR)
            ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR
            : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    const VkSwapchainCreateInfoKHR info = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .surface = env->surface,
        .minImageCount = min_images,
        .imageFormat = VK_FORMAT_B8G8R8A8_UNORM,
        .imageColorSpace = color_space,
        .imageExtent = {swap->extent.width, swap->extent.height},
        .imageArrayLayers = 1,
        .imageUsage = usage,
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .preTransform = caps.currentTransform,
        .compositeAlpha = alpha,
        .presentMode = VK_PRESENT_MODE_FIFO_KHR,
        .clipped = VK_TRUE,
    };
    if (vkCreateSwapchainKHR(env->device, &info, GIR_NULLPTR, &swap->swapchain) != VK_SUCCESS) {
        CHECK(!"vkCreateSwapchainKHR");
        swap->swapchain = VK_NULL_HANDLE;

        return false;
    }

    vkGetSwapchainImagesKHR(env->device, swap->swapchain, &swap->images, GIR_NULLPTR);

    return true;
}

static GIR_BOOL
swap_import(GirVulkanContext *context, Swap *swap) {
    const GirVulkanSwapchainInfo info = {
        .swapchain = swap->swapchain,
        .format = GIR_FORMAT_BGRA8_UNORM,
        .extent = swap->extent,
        .layer_count = 1,
        .usage = GIR_IMAGE_USAGE_COLOR_ATTACHMENT | GIR_IMAGE_USAGE_TRANSFER_DST |
                 GIR_IMAGE_USAGE_TRANSFER_SRC,
    };
    const GirResult result = gir_vulkan_import_swapchain(context, &info, &swap->external);
    CHECK(result == GIR_SUCCESS);

    return result == GIR_SUCCESS;
}

// releases the imported swapchain and destroys the application's one
static void
swap_destroy(const Env *env, GirVulkanContext *context, Swap *swap) {
    if (swap->external.driver_data) {
        gir_vulkan_release_swapchain(context, &swap->external);
    }

    if (swap->swapchain) {
        vkDestroySwapchainKHR(env->device, swap->swapchain, GIR_NULLPTR);
    }

    *swap = (Swap){0};
}

// one frame's host copy of the presented image and the color it was cleared to
typedef struct SwapFrame SwapFrame;
struct SwapFrame {
    GirBuffer buffer;
    u8 *pixels;
    f32 color[4];
    u8 bytes[3];
    GirExtent2D extent;
};

typedef struct SwapRun SwapRun;
struct SwapRun {
    GirVulkanContext *context;
    GirDriver driver;
    SwapFrame frames[SWAP_FRAMES];
    u32 frames_len;
    // when set, each frame also uploads the buffer into the image on the transfer queue
    const GirBuffer *upload_src;
    const GirImage *upload_image;
    // what each frame finds the image in
    GirAccess upload_access;
};

// the present is the first root, so the compiler has to order the copy ahead of it
static GirResult
swap_present_frame(SwapRun *run, const Swap *swap) {
    if (run->frames_len == SWAP_FRAMES) {
        return GIR_ERROR_DRIVER;
    }

    SwapFrame *frame = &run->frames[run->frames_len];
    const u32 n = run->frames_len + 1;
    frame->bytes[0] = (u8)((n * 37) % 256);
    frame->bytes[1] = (u8)((n * 91 + 13) % 256);
    frame->bytes[2] = (u8)((n * 53 + 7) % 256);
    for (u32 i = 0; i < 3; i++) {
        frame->color[i] = (f32)frame->bytes[i] / 255.0f;
    }

    frame->color[3] = 1.0f;
    frame->extent = swap->extent;
    if (!frame->pixels) {
        if (!make_buffer(
                run->context,
                SWAP_MAX_SIZE * SWAP_MAX_SIZE * 4,
                GIR_BUFFER_USAGE_TRANSFER_DST,
                GIR_MEMORY_LOCATION_GPU_TO_CPU,
                &frame->buffer
            )) {
            return GIR_ERROR_DRIVER;
        }

        frame->pixels = frame->buffer.mapped;
    }

    memset(frame->pixels, 0xCD, (usize)swap->extent.width * swap->extent.height * 4);
    const GirClearValue color = {
        .color_f32 = {frame->color[0], frame->color[1], frame->color[2], frame->color[3]},
    };
    GirModule *module = gir_module_new();
    const GirValueId buffer = gir_ssa_import_buffer(module, &frame->buffer, GIR_ACCESS_NONE);
    const GirValueId image = gir_ssa_acquire_next_image(
        module,
        &swap->external,
        GIR_FORMAT_BGRA8_UNORM,
        GIR_SAMPLES_1,
        &swap->extent
    );
    const GirValueId cleared = gir_ssa_clear(module, image, &color);
    const GirValueId copied = gir_ssa_copy_image_to_buffer(module, cleared, buffer);
    const GirValueId presented =
        gir_ssa_export_to(module, cleared, GIR_ACCESS_PRESENT, GIR_DOMAIN_PRESENT);
    const GirValueId roots[] = {presented, copied};
    GirProgram *program = gir_module_compile_roots(module, GIR_NULLPTR, 2, roots);
    CHECK(program != GIR_NULLPTR);
    if (!program) {
        gir_module_free(module);

        return GIR_ERROR_INVALID_PROGRAM;
    }

    const GirResult result = gir_execute(program, module, &run->driver, GIR_NULLPTR);
    gir_program_free(program);
    gir_module_free(module);
    if (result == GIR_SUCCESS || result == GIR_SUBOPTIMAL) {
        run->frames_len++;
    }

    return result;
}

// swap_present_frame through context, which compiles only without a plan for the frame
static GirResult
swap_submit_frame(SwapRun *run, const Swap *swap, GirContext *context) {
    if (run->frames_len == SWAP_FRAMES) {
        return GIR_ERROR_DRIVER;
    }

    SwapFrame *frame = &run->frames[run->frames_len];
    const u32 n = run->frames_len + 1;
    frame->bytes[0] = (u8)((n * 37) % 256);
    frame->bytes[1] = (u8)((n * 91 + 13) % 256);
    frame->bytes[2] = (u8)((n * 53 + 7) % 256);
    for (u32 i = 0; i < 3; i++) {
        frame->color[i] = (f32)frame->bytes[i] / 255.0f;
    }

    frame->color[3] = 1.0f;
    frame->extent = swap->extent;
    if (!frame->pixels) {
        if (!make_buffer(
                run->context,
                SWAP_MAX_SIZE * SWAP_MAX_SIZE * 4,
                GIR_BUFFER_USAGE_TRANSFER_DST,
                GIR_MEMORY_LOCATION_GPU_TO_CPU,
                &frame->buffer
            )) {
            return GIR_ERROR_DRIVER;
        }

        frame->pixels = frame->buffer.mapped;
    }

    memset(frame->pixels, 0xCD, (usize)swap->extent.width * swap->extent.height * 4);
    const GirClearValue color = {
        .color_f32 = {frame->color[0], frame->color[1], frame->color[2], frame->color[3]},
    };
    // the copy into the imported buffer is kept as the present is, with nothing naming it
    GirModule *module = begin_module(context);
    const GirValueId buffer = gir_import_buffer(module, &frame->buffer, GIR_ACCESS_NONE);
    const GirValueId image = gir_acquire_next_image(
        module,
        &swap->external,
        GIR_FORMAT_BGRA8_UNORM,
        GIR_SAMPLES_1,
        &swap->extent
    );
    gir_clear(module, image, &color);
    gir_copy_image_to_buffer(module, image, buffer);
    gir_present(module, image);
    if (run->upload_image) {
        const GirValueId from = gir_import_buffer(module, run->upload_src, GIR_ACCESS_NONE);
        const GirValueId to = gir_import_image(module, run->upload_image, run->upload_access);
        gir_copy_buffer_to_image(module, from, to);
        gir_with_domain(module, GIR_DOMAIN_TRANSFER);
        gir_keep(module, to);
    }

    GirSyncPoint sync_point = {0};
    const GirResult result = gir_submit(context, &sync_point);
    if (result == GIR_SUCCESS) {
        CHECK(sync_point.value != 0);
    }

    if (result == GIR_SUCCESS || result == GIR_SUBOPTIMAL) {
        run->frames_len++;
    }

    return result;
}

// the bind fails only when the pass is recorded, after the acquire
static GirResult
swap_fail_frame(SwapRun *run, const Swap *swap) {
    GirModule *module = gir_module_new();
    const GirValueId image = gir_ssa_acquire_next_image(
        module,
        &swap->external,
        GIR_FORMAT_BGRA8_UNORM,
        GIR_SAMPLES_1,
        &swap->extent
    );
    const GirResourceAccess attachments[] = {{image, GIR_ACCESS_COMPUTE_WRITE}};
    gir_ssa_begin_compute(module, attachments, 1);
    gir_bind_compute_pipeline(module, 0xFFFFu);
    gir_dispatch(module, 1, 1, 1);
    GirValueId written;
    gir_ssa_end_compute(module, &written);
    const GirValueId presented =
        gir_ssa_export_to(module, written, GIR_ACCESS_PRESENT, GIR_DOMAIN_PRESENT);
    GirProgram *program = gir_module_compile_roots(module, GIR_NULLPTR, 1, &presented);
    CHECK(program != GIR_NULLPTR);
    if (!program) {
        gir_module_free(module);

        return GIR_ERROR_INVALID_PROGRAM;
    }

    const GirResult result = gir_execute(program, module, &run->driver, GIR_NULLPTR);
    gir_program_free(program);
    gir_module_free(module);

    return result;
}

// waits for the device, checks the copied pixels of every recorded frame, then forgets them
static void
swap_verify(SwapRun *run, const char *what) {
    CHECK(gir_vulkan_wait_idle(run->context) == GIR_SUCCESS);
    u32 wrong = 0;
    for (u32 f = 0; f < run->frames_len; f++) {
        const SwapFrame *frame = &run->frames[f];
        const u32 width = frame->extent.width;
        const u32 height = frame->extent.height;
        const u32 points[5][2] = {
            {0, 0},
            {width - 1, 0},
            {0, height - 1},
            {width - 1, height - 1},
            {width / 2, height / 2}
        };
        for (u32 i = 0; i < 5; i++) {
            const u8 *pixel = frame->pixels + ((usize)points[i][1] * width + points[i][0]) * 4;
            // BGRA
            if (pixel[0] != frame->bytes[2] || pixel[1] != frame->bytes[1] ||
                pixel[2] != frame->bytes[0] || pixel[3] != 255) {
                if (wrong++ < 4) {
                    fprintf(
                        stderr,
                        "%s: frame %u pixel (%u, %u) is %u,%u,%u,%u, expected b%u g%u r%u\n",
                        what,
                        f,
                        points[i][0],
                        points[i][1],
                        pixel[0],
                        pixel[1],
                        pixel[2],
                        pixel[3],
                        frame->bytes[2],
                        frame->bytes[1],
                        frame->bytes[0]
                    );
                }
            }
        }
    }

    CHECK(wrong == 0);
    run->frames_len = 0;
}

static void
swap_run_free(SwapRun *run) {
    for (u32 i = 0; i < SWAP_FRAMES; i++) {
        if (run->frames[i].pixels) {
            destroy_persistent_buffer(run->context, &run->frames[i].buffer);
        }
    }
}

static const char *
result_name(GirResult result) {
    switch (result) {
    case GIR_SUCCESS: return "GIR_SUCCESS";
    case GIR_SUBOPTIMAL: return "GIR_SUBOPTIMAL";
    case GIR_ERROR_OUT_OF_DATE: return "GIR_ERROR_OUT_OF_DATE";
    case GIR_ERROR_INVALID_PIPELINE: return "GIR_ERROR_INVALID_PIPELINE";
    case GIR_ERROR_UNSUPPORTED: return "GIR_ERROR_UNSUPPORTED";
    default: return "another GirResult (see gir_driver.h)";
    }
}

static void
test_swapchain(const Env *env) {
    char what[160];
    snprintf(what, sizeof(what), "%s: swapchain", env->label);
    snprintf(current_env, sizeof(current_env), "%s", what);
    if (!env->can_present) {
        printf("note: %s: the graphics family cannot present to the window, skipping\n", what);

        return;
    }

    Swap swap;
    if (!swap_create(env, &swap)) {
        return;
    }

    GirVulkanContext *context = new_context(env, env->model);
    SwapRun *run = calloc(1, sizeof(*run));
    run->context = context;
    if (context) {
        run->driver = gir_vulkan_driver(context);
    }

    if (context && swap_import(context, &swap)) {
        const u32 frames_in_flight = 2;
        const u32 executions =
            3 * (swap.images > frames_in_flight ? swap.images : frames_in_flight);
        printf("note: %s: %u images, %u frames\n", what, swap.images, executions);

        // back to back, no idle in between
        for (u32 i = 0; i < executions; i++) {
            const GirResult result = swap_present_frame(run, &swap);
            CHECK(result == GIR_SUCCESS || result == GIR_SUBOPTIMAL);
            if (result != GIR_SUCCESS && result != GIR_SUBOPTIMAL) {
                fprintf(
                    stderr,
                    "%s: present %u: %s (%d)\n",
                    what,
                    i,
                    result_name(result),
                    (int)result
                );
                break;
            }
        }

        swap_verify(run, what);

        // more failures than the swapchain has spare images, with presented frames between them
        const u32 failures = swap.images + 2;
        for (u32 i = 0; i < failures; i++) {
            const GirResult result = swap_fail_frame(run, &swap);
            CHECK(result != GIR_SUCCESS && result != GIR_SUBOPTIMAL);
            if (i == 0) {
                printf("note: %s: a failed frame returns %s\n", what, result_name(result));
            }

            if (i % 2 == 0) {
                const GirResult presented = swap_present_frame(run, &swap);
                CHECK(presented == GIR_SUCCESS || presented == GIR_SUBOPTIMAL);
            }
        }

        for (u32 i = 0; i < executions; i++) {
            const GirResult result = swap_present_frame(run, &swap);
            CHECK(result == GIR_SUCCESS || result == GIR_SUBOPTIMAL);
            if (result != GIR_SUCCESS && result != GIR_SUBOPTIMAL) {
                fprintf(stderr, "%s: present after failures %u: %s\n", what, i, result_name(result));
                break;
            }
        }

        swap_verify(run, what);

        // resize, and present until the swapchain reports that it no longer matches
        SetWindowPos(
            env->window,
            GIR_NULLPTR,
            0,
            0,
            96,
            80,
            SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE
        );
        GirResult seen = GIR_SUCCESS;
        u32 after = 0;
        for (; after < 30; after++) {
            seen = swap_present_frame(run, &swap);
            if (seen != GIR_SUCCESS) {
                break;
            }
        }

        printf(
            "note: %s: after a resize to 96x80 the %u. present returned %s\n",
            what,
            after + 1,
            result_name(seen)
        );
        CHECK(seen == GIR_SUCCESS || seen == GIR_SUBOPTIMAL || seen == GIR_ERROR_OUT_OF_DATE);
        swap_verify(run, what);

        // release, destroy, create, import
        swap_destroy(env, context, &swap);
        if (swap_create(env, &swap) && swap_import(context, &swap)) {
            printf(
                "note: %s: recreated at %ux%u, %u images\n",
                what,
                swap.extent.width,
                swap.extent.height,
                swap.images
            );
            for (u32 i = 0; i < executions; i++) {
                const GirResult result = swap_present_frame(run, &swap);
                CHECK(result == GIR_SUCCESS || result == GIR_SUBOPTIMAL);
                if (result != GIR_SUCCESS && result != GIR_SUBOPTIMAL) {
                    fprintf(
                        stderr,
                        "%s: present after recreate %u: %s\n",
                        what,
                        i,
                        result_name(result)
                    );
                    break;
                }
            }

            swap_verify(run, what);
        }
    }

    if (context) {
        gir_vulkan_wait_idle(context);
        swap_run_free(run);
        swap_destroy(env, context, &swap);
        gir_vulkan_context_free(context);
    }

    free(run);
    // the next env starts from the window's original size
    SetWindowPos(env->window, GIR_NULLPTR, 0, 0, 64, 64, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

#define CONTEXT_FRAMES 8u

// renders into each acquired image on a context of its own, so the swapchain images need views
// returns the views made
static u64
swap_render_frames(GirVulkanContext *vulkan, const GirDriver *driver, const Swap *swap) {
    const u64 before = gir_vulkan_views_created(vulkan);
    GirContext *context = gir_context_new(driver);
    CHECK(context != GIR_NULLPTR);
    const GirClearValue clear = {.color_f32 = {1, 0, 0, 1}};
    for (u32 i = 0; context && i < 2 * swap->images; i++) {
        GirModule *module = begin_module(context);
        const GirValueId image = gir_acquire_next_image(
            module,
            &swap->external,
            GIR_FORMAT_BGRA8_UNORM,
            GIR_SAMPLES_1,
            &swap->extent
        );
        gir_clear(module, image, &clear);
        const GirResourceAccess attachments[] = {{image, GIR_ACCESS_COLOR_WRITE}};
        gir_begin_rendering(module, attachments, 1);
        gir_end_rendering(module);
        gir_present(module, image);
        const GirResult result = gir_submit(context, GIR_NULLPTR);
        CHECK(result == GIR_SUCCESS || result == GIR_SUBOPTIMAL);
    }

    gir_context_free(context);

    return gir_vulkan_views_created(vulkan) - before;
}

// each frame has to run the plan the first frame compiled
static GIR_BOOL
swap_submit_frames(SwapRun *run, const Swap *swap, GirContext *context, const char *what) {
    const GirContextStats before = gir_context_stats(context);
    for (u32 i = 0; i < CONTEXT_FRAMES; i++) {
        const GirResult result = swap_submit_frame(run, swap, context);
        CHECK(result == GIR_SUCCESS || result == GIR_SUBOPTIMAL);
        if (result != GIR_SUCCESS && result != GIR_SUBOPTIMAL) {
            fprintf(stderr, "%s: frame %u: %s\n", what, i, result_name(result));

            return false;
        }

        const GirContextStats stats = gir_context_stats(context);
        CHECK(stats.misses == before.misses + (before.frames == 0 ? 1 : 0));
        CHECK(stats.hits == before.hits + i + (before.frames == 0 ? 0 : 1));
        CHECK(stats.failures == 0 && stats.cached == 1);
    }

    return true;
}

// the swapchain and its extent are payload, so only the very first frame compiles
static void
test_swapchain_context(const Env *env) {
    char what[160];
    snprintf(what, sizeof(what), "%s: swapchain through a context", env->label);
    snprintf(current_env, sizeof(current_env), "%s", what);
    if (!env->can_present) {
        printf("note: %s: the graphics family cannot present to the window, skipping\n", what);

        return;
    }

    Swap swap;
    if (!swap_create(env, &swap)) {
        return;
    }

    GirVulkanContext *vulkan = new_context(env, env->model);
    SwapRun *run = calloc(1, sizeof(*run));
    run->context = vulkan;
    GirContext *context = GIR_NULLPTR;
    if (vulkan) {
        run->driver = gir_vulkan_driver(vulkan);
        context = gir_context_new(&run->driver);
        CHECK(context != GIR_NULLPTR);
    }

    if (context && swap_import(vulkan, &swap) && swap_submit_frames(run, &swap, context, what)) {
        swap_verify(run, what);
        // each swapchain image keeps one view over the frames
        const u64 first_views = swap_render_frames(vulkan, &run->driver, &swap);
        CHECK(first_views >= 1 && first_views <= swap.images);
        const GirExtent2D before = swap.extent;
        SetWindowPos(
            env->window,
            GIR_NULLPTR,
            0,
            0,
            96,
            80,
            SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE
        );
        swap_destroy(env, vulkan, &swap);
        if (swap_create(env, &swap) && swap_import(vulkan, &swap)) {
            printf(
                "note: %s: resized from %ux%u to %ux%u\n",
                what,
                before.width,
                before.height,
                swap.extent.width,
                swap.extent.height
            );
            CHECK(swap.extent.width != before.width || swap.extent.height != before.height);
            if (swap_submit_frames(run, &swap, context, what)) {
                swap_verify(run, what);
                // the released swapchain's views went with it, the new images make their own
                const u64 second_views = swap_render_frames(vulkan, &run->driver, &swap);
                CHECK(second_views >= 1 && second_views <= swap.images);
            }

            const GirContextStats stats = gir_context_stats(context);
            CHECK(stats.frames == 2 * CONTEXT_FRAMES && stats.misses == 1);
        }
    }

    if (vulkan) {
        gir_vulkan_wait_idle(vulkan);
        swap_run_free(run);
        swap_destroy(env, vulkan, &swap);
        gir_context_free(context);
        gir_vulkan_context_free(vulkan);
    }

    free(run);
    SetWindowPos(env->window, GIR_NULLPTR, 0, 0, 64, 64, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

// frames that present and leave an exclusive image on transfer, whose hand-back comes after
static void
test_swapchain_with_an_upload(const Env *env) {
    char what[160];
    snprintf(what, sizeof(what), "%s: swapchain with an upload", env->label);
    snprintf(current_env, sizeof(current_env), "%s", what);
    if (!env->can_present || !env->transfer_queue) {
        printf("note: %s: no presenting graphics family or no transfer queue, skipping\n", what);

        return;
    }

    Swap swap;
    if (!swap_create(env, &swap)) {
        return;
    }

    GirVulkanContext *vulkan = new_context(env, env->model);
    SwapRun *run = calloc(1, sizeof(*run));
    run->context = vulkan;
    GirContext *context = GIR_NULLPTR;
    GirImage image = {0};
    GIR_BOOL has_image = false;
    GirBuffer src = {0};
    GirBuffer readback = {0};
    u32 *src_values = GIR_NULLPTR;
    u32 *read_values = GIR_NULLPTR;
    if (vulkan) {
        run->driver = gir_vulkan_driver(vulkan);
        context = gir_context_new(&run->driver);
        CHECK(context != GIR_NULLPTR);
        const GirImageInfo info = {
            .extent = {QUEUE_ELEMENTS / 16, 16, 1},
            .format = GIR_FORMAT_R32_UINT,
            .usage = GIR_IMAGE_USAGE_TRANSFER_SRC | GIR_IMAGE_USAGE_TRANSFER_DST,
            .image_type = GIR_IMAGE_TYPE_2D,
            .view_type = GIR_IMAGE_VIEW_TYPE_2D,
            .mip_levels = 1,
            .array_layers = 1,
            .samples = GIR_SAMPLES_1,
            .location = GIR_MEMORY_LOCATION_GPU_ONLY,
        };
        has_image = create_persistent_image(vulkan, &info, &image) == GIR_SUCCESS;
        CHECK(has_image);
        const GirBufferUsage usage = GIR_BUFFER_USAGE_TRANSFER_SRC | GIR_BUFFER_USAGE_TRANSFER_DST;
        if (make_u32_buffer(vulkan, QUEUE_ELEMENTS, usage, &src, &src_values) &&
            make_u32_buffer(vulkan, QUEUE_ELEMENTS, usage, &readback, &read_values)) {
            for (u32 i = 0; i < QUEUE_ELEMENTS; i++) {
                src_values[i] = i + TRANSFER_ADD;
                read_values[i] = 0;
            }
        }
    }

    // another context leaves the image as the frames find it, so they all compile to one plan
    GIR_BOOL is_primed = false;
    if (context && has_image && read_values) {
        GirContext *primer = gir_context_new(&run->driver);
        GirModule *module = begin_module(primer);
        const GirValueId from = gir_import_buffer(module, &readback, GIR_ACCESS_NONE);
        const GirValueId to = gir_import_image(module, &image, GIR_ACCESS_NONE);
        gir_copy_buffer_to_image(module, from, to);
        gir_keep(module, to);
        GirSyncPoint primed = {0};
        is_primed = gir_submit(primer, &primed) == GIR_SUCCESS &&
                    gir_wait(&run->driver, primed, GIR_WAIT_FOREVER) == GIR_SUCCESS;
        CHECK(is_primed);
        gir_context_free(primer);
    }

    run->upload_src = &src;
    run->upload_image = &image;
    run->upload_access = GIR_ACCESS_COPY_WRITE;
    if (is_primed && swap_import(vulkan, &swap) && swap_submit_frames(run, &swap, context, what)) {
        swap_verify(run, what);
        GirModule *module = begin_module(context);
        const GirValueId shown = gir_import_image(module, &image, GIR_ACCESS_COPY_WRITE);
        const GirValueId out = gir_import_buffer(module, &readback, GIR_ACCESS_NONE);
        gir_copy_image_to_buffer(module, shown, out);
        gir_keep(module, out);
        GirSyncPoint read = {0};
        CHECK(gir_submit(context, &read) == GIR_SUCCESS);
        CHECK(gir_wait(&run->driver, read, GIR_WAIT_FOREVER) == GIR_SUCCESS);
        check_added(read_values, QUEUE_ELEMENTS, QUEUE_ELEMENTS, TRANSFER_ADD, 0, what);
    }

    if (vulkan) {
        gir_vulkan_wait_idle(vulkan);
        swap_run_free(run);
        swap_destroy(env, vulkan, &swap);
        gir_context_free(context);
        if (has_image) {
            destroy_persistent_image(vulkan, &image);
        }

        if (src_values) {
            destroy_persistent_buffer(vulkan, &src);
        }

        if (read_values) {
            destroy_persistent_buffer(vulkan, &readback);
        }

        gir_vulkan_context_free(vulkan);
    }

    free(run);
}

#else

static void
test_swapchain(const Env *env) {
    printf("note: %s: no window system support, skipping swapchain\n", env->label);
}

static void
test_swapchain_context(const Env *env) {
    printf("note: %s: no window system support, skipping swapchain through a context\n", env->label);
}

static void
test_swapchain_with_an_upload(const Env *env) {
    printf("note: %s: no window system support, skipping swapchain with an upload\n", env->label);
}

#endif

// acceleration structures

#define RAY_GRID 16u

// a rectangle of two triangles, in the xy plane at z = 0, inside the unit square the rays cover
#define RECT_MIN_X 0.1f
#define RECT_MAX_X 0.9f
#define RECT_MIN_Y 0.2f
#define RECT_MAX_Y 0.7f

static const f32 RECT_VERTICES[12] = {
    RECT_MIN_X,
    RECT_MIN_Y,
    0,
    RECT_MAX_X,
    RECT_MIN_Y,
    0,
    RECT_MAX_X,
    RECT_MAX_Y,
    0,
    RECT_MIN_X,
    RECT_MAX_Y,
    0,
};
static const u32 RECT_INDICES[6] = {0, 1, 2, 0, 2, 3};

typedef struct Structure Structure;
struct Structure {
    GirBuffer buffer;
    VkAccelerationStructureKHR handle;
    VkDeviceAddress address;
};

typedef struct Scratch Scratch;
struct Scratch {
    GirBuffer buffer;
    // where in the buffer the scratch data starts, aligned the way the device wants
    u64 offset;
};

typedef struct Trace Trace;
struct Trace {
    const Env *env;
    GirVulkanContext *context;
    GirDriver driver;
    Compute compute;
    GirPipelineId pipeline;
    GirBuffer vertices;
    GirBuffer indices;
    GirBuffer instances;
    GirBuffer hits;
    u32 *hit_values;
};

typedef struct BlasDesc BlasDesc;
struct BlasDesc {
    VkAccelerationStructureGeometryKHR geometry;
    VkAccelerationStructureBuildRangeInfoKHR range;
    GirVulkanAccelerationStructureBuild build;
};

typedef struct TlasDesc TlasDesc;
struct TlasDesc {
    VkAccelerationStructureGeometryKHR geometry;
    VkAccelerationStructureBuildRangeInfoKHR range;
    GirVulkanAccelerationStructureBuild build;
};

static u64
align_up(u64 value, u64 alignment) {
    return (value + alignment - 1) / alignment * alignment;
}

static VkBuffer
vk_buffer(const GirBuffer *buffer) {
    return (VkBuffer)(uintptr_t)buffer->external.handle;
}

static VkDeviceAddress
buffer_address(const Env *env, const GirBuffer *buffer) {
    const VkBufferDeviceAddressInfo info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,
        .buffer = vk_buffer(buffer),
    };

    return vkGetBufferDeviceAddress(env->device, &info) + buffer->offset;
}

// memory only the device uses, for structures and scratch
static GIR_BOOL
persistent_buffer(GirVulkanContext *context, u64 size, GirBuffer *buffer) {
    const GirBufferInfo info = {
        .size = size,
        .usage = GIR_BUFFER_USAGE_STORAGE,
        .location = GIR_MEMORY_LOCATION_GPU_ONLY,
    };
    const GirResult result = create_persistent_buffer(context, &info, buffer);
    CHECK(result == GIR_SUCCESS);
    if (result != GIR_SUCCESS) {
        *buffer = (GirBuffer){0};

        return false;
    }

    return true;
}

static void
destroy_if_made(GirVulkanContext *context, const GirBuffer *buffer) {
    if (buffer->external.handle) {
        destroy_persistent_buffer(context, buffer);
    }
}

static GIR_BOOL
structure_new(
    const Trace *trace, VkAccelerationStructureTypeKHR type, VkDeviceSize size, Structure *out
) {
    *out = (Structure){0};
    if (!persistent_buffer(trace->context, align_up(size, 256), &out->buffer)) {
        return false;
    }

    const VkAccelerationStructureCreateInfoKHR info = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR,
        .buffer = vk_buffer(&out->buffer),
        .offset = out->buffer.offset,
        .size = size,
        .type = type,
    };
    const Env *env = trace->env;
    const VkResult result = env->accel.create(env->device, &info, GIR_NULLPTR, &out->handle);
    CHECK(result == VK_SUCCESS);
    if (result != VK_SUCCESS) {
        destroy_persistent_buffer(trace->context, &out->buffer);
        *out = (Structure){0};

        return false;
    }

    const VkAccelerationStructureDeviceAddressInfoKHR address = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR,
        .accelerationStructure = out->handle,
    };
    out->address = env->accel.address(env->device, &address);

    return true;
}

static void
structure_free(const Trace *trace, Structure *structure) {
    if (structure->handle) {
        trace->env->accel.destroy(trace->env->device, structure->handle, GIR_NULLPTR);
    }

    destroy_if_made(trace->context, &structure->buffer);
    *structure = (Structure){0};
}

static GirExternalAccelerationStructure
external_structure(const Structure *structure) {
    return (GirExternalAccelerationStructure){.handle = (u64)(uintptr_t)structure->handle};
}

static GIR_BOOL
scratch_new(const Trace *trace, VkDeviceSize size, Scratch *scratch) {
    const u64 alignment = GIR_MAX(trace->env->scratch_alignment, 1);
    *scratch = (Scratch){0};
    if (!persistent_buffer(trace->context, size + alignment, &scratch->buffer)) {
        return false;
    }

    const u64 address = buffer_address(trace->env, &scratch->buffer);
    scratch->offset = align_up(address, alignment) - address;

    return true;
}

static void
blas_desc_init(BlasDesc *desc, VkBuildAccelerationStructureFlagsKHR flags) {
    *desc = (BlasDesc){
        .geometry =
            {
                .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
                .geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR,
                .flags = VK_GEOMETRY_OPAQUE_BIT_KHR,
                .geometry.triangles =
                    {
                        .sType =
                            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR,
                        .vertexFormat = VK_FORMAT_R32G32B32_SFLOAT,
                        .vertexStride = 3 * sizeof(f32),
                        .maxVertex = 3,
                        .indexType = VK_INDEX_TYPE_UINT32,
                    },
            },
        .range = {.primitiveCount = 2},
    };
    desc->build.info = (VkAccelerationStructureBuildGeometryInfoKHR){
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
        .type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
        .flags = flags,
        .mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR,
        .geometryCount = 1,
        .pGeometries = &desc->geometry,
    };
    desc->build.ranges = &desc->range;
}

static void
tlas_desc_init(TlasDesc *desc) {
    *desc = (TlasDesc){
        .geometry =
            {
                .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
                .geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR,
                .geometry.instances =
                    {
                        .sType =
                            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR,
                    },
            },
        .range = {.primitiveCount = 1},
    };
    desc->build.info = (VkAccelerationStructureBuildGeometryInfoKHR){
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
        .type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR,
        .flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR,
        .mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR,
        .geometryCount = 1,
        .pGeometries = &desc->geometry,
    };
    desc->build.ranges = &desc->range;
}

static VkAccelerationStructureBuildSizesInfoKHR
build_sizes(
    const Trace *trace, const VkAccelerationStructureBuildGeometryInfoKHR *info, u32 primitives
) {
    VkAccelerationStructureBuildSizesInfoKHR sizes = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR,
    };
    trace->env->accel.build_sizes(
        trace->env->device,
        VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
        info,
        &primitives,
        &sizes
    );

    return sizes;
}

static void
write_instance(const Trace *trace, VkDeviceAddress blas_address) {
    const VkAccelerationStructureInstanceKHR instance = {
        .transform = {.matrix = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}},
        .mask = 0xFF,
        .flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR,
        .accelerationStructureReference = blas_address,
    };
    memcpy(trace->instances.mapped, &instance, sizeof(instance));
}

static void
trace_free(Trace *trace) {
    destroy_if_made(trace->context, &trace->vertices);
    destroy_if_made(trace->context, &trace->indices);
    destroy_if_made(trace->context, &trace->instances);
    destroy_if_made(trace->context, &trace->hits);
    if (trace->pipeline != GIR_INVALID_PIPELINE) {
        trace->driver.destroy_pipeline(trace->driver.user, trace->pipeline);
    }

    compute_free(&trace->compute);
    if (trace->context) {
        gir_vulkan_context_free(trace->context);
    }

    *trace = (Trace){0};
}

static GIR_BOOL
trace_new(const Env *env, Trace *trace) {
    *trace = (Trace){.env = env, .pipeline = GIR_INVALID_PIPELINE};
    trace->context = new_context(env, env->model);
    if (!trace->context) {
        return false;
    }

    trace->driver = gir_vulkan_driver(trace->context);
    const GirDescriptorBinding bindings[] = {
        binding(
            0,
            0,
            GIR_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE,
            GIR_DESCRIPTOR_USAGE_ACCELERATION_STRUCTURE
        ),
        storage_binding(0, 1, GIR_DESCRIPTOR_USAGE_READ_WRITE),
    };
    compute_load(&trace->compute, "ray_query.comp", bindings, 2, sizeof(u32), LOCAL_64);
    const GirResult result =
        trace->driver.create_pipeline(trace->driver.user, &trace->compute.info, &trace->pipeline);
    CHECK(result == GIR_SUCCESS);
    GIR_BOOL ok = result == GIR_SUCCESS;
    ok = ok && make_buffer(
                   trace->context,
                   sizeof(RECT_VERTICES),
                   GIR_BUFFER_USAGE_STORAGE,
                   GIR_MEMORY_LOCATION_CPU_TO_GPU,
                   &trace->vertices
               );
    ok = ok && make_buffer(
                   trace->context,
                   sizeof(RECT_INDICES),
                   GIR_BUFFER_USAGE_STORAGE,
                   GIR_MEMORY_LOCATION_CPU_TO_GPU,
                   &trace->indices
               );
    ok = ok && make_buffer(
                   trace->context,
                   sizeof(VkAccelerationStructureInstanceKHR),
                   GIR_BUFFER_USAGE_STORAGE,
                   GIR_MEMORY_LOCATION_CPU_TO_GPU,
                   &trace->instances
               );
    ok = ok && make_u32_buffer(
                   trace->context,
                   RAY_GRID * RAY_GRID,
                   GIR_BUFFER_USAGE_NONE,
                   &trace->hits,
                   &trace->hit_values
               );
    if (!ok) {
        trace_free(trace);

        return false;
    }

    memcpy(trace->vertices.mapped, RECT_VERTICES, sizeof(RECT_VERTICES));
    memcpy(trace->indices.mapped, RECT_INDICES, sizeof(RECT_INDICES));

    return true;
}

// the structures the TLAS refers to are used through it, so the pass names them too
static GirValueId
trace_pass(
    const Trace *trace, GirModule *module, GirValueId tlas,
    const GirExternalAccelerationStructure *tlas_structure, GirValueId blas, GirValueId hits
) {
    const GirResourceAccess attachments[] = {
        {tlas, GIR_ACCESS_COMPUTE_ACCELERATION_STRUCTURE_READ},
        {blas, GIR_ACCESS_COMPUTE_ACCELERATION_STRUCTURE_READ},
        {hits, GIR_ACCESS_COMPUTE_RW},
    };
    const u32 size = RAY_GRID;
    gir_ssa_begin_compute(module, attachments, 3);
    gir_bind_compute_pipeline(module, trace->pipeline);
    gir_ssa_bind_acceleration_structure(module, 0, 0, tlas, tlas_structure);
    gir_ssa_bind_buffer(module, 0, 1, hits);
    gir_push_constant_bytes(module, 0, sizeof(size), &size);
    gir_dispatch_invocations(module, RAY_GRID * RAY_GRID, 1, 1);
    GirValueId ends[3];
    gir_ssa_end_compute(module, ends);

    return ends[2];
}

typedef struct Run Run;
struct Run {
    GirModule *module;
    GirValueId root;
    // when roots_len is not 0 they are the roots, and root is not used
    const GirValueId *roots;
    u32 roots_len;
};

// compiles, executes and waits for the device, returning the result of gir_execute
static GirResult
trace_run(const Trace *trace, const Run *run, const char *what) {
    GirProgram *program = gir_module_compile_roots(
        run->module,
        &trace->driver.pipelines,
        run->roots_len != 0 ? run->roots_len : 1,
        run->roots_len != 0 ? run->roots : &run->root
    );
    CHECK(program != GIR_NULLPTR);
    if (!program) {
        fprintf(stderr, "%s: gir_module_compile_roots failed\n", what);

        return GIR_ERROR_INVALID_PROGRAM;
    }

    const GirResult result = gir_execute(program, run->module, &trace->driver, GIR_NULLPTR);
    gir_program_free(program);
    CHECK(gir_vulkan_wait_idle(trace->context) == GIR_SUCCESS);

    return result;
}

static void
clear_hits(const Trace *trace) {
    for (u32 i = 0; i < RAY_GRID * RAY_GRID; i++) {
        trace->hit_values[i] = 0xFFFFFFFFu;
    }
}

// a ray hits when its cell center is inside the rectangle, and no center lies on an edge
static void
check_hits(const Trace *trace, const char *what) {
    u32 wrong = 0;
    u32 hits = 0;
    for (u32 y = 0; y < RAY_GRID; y++) {
        for (u32 x = 0; x < RAY_GRID; x++) {
            const f32 center_x = ((f32)x + 0.5f) / (f32)RAY_GRID;
            const f32 center_y = ((f32)y + 0.5f) / (f32)RAY_GRID;
            const GIR_BOOL is_inside = center_x >= RECT_MIN_X && center_x <= RECT_MAX_X &&
                                       center_y >= RECT_MIN_Y && center_y <= RECT_MAX_Y;
            const u32 got = trace->hit_values[y * RAY_GRID + x];
            wrong += got != (is_inside ? 1u : 0u);
            hits += got == 1u;
        }
    }

    CHECK(wrong == 0);
    CHECK(hits != 0 && hits != RAY_GRID * RAY_GRID);
    if (wrong != 0) {
        fprintf(stderr, "%s: %u of %u cells are wrong\n", what, wrong, RAY_GRID * RAY_GRID);
    }
}

enum PatchMode {
    PATCH_GOOD,
    // a geometry the build does not have
    PATCH_BAD_GEOMETRY,
    // AABBs for a triangles geometry
    PATCH_BAD_KIND,
};
typedef enum PatchMode PatchMode;

// builds a BLAS and a TLAS over it in one call and traces the grid in the same execute
static GirResult
trace_basic(Trace *trace, PatchMode mode, const char *what) {
    BlasDesc blas_desc;
    TlasDesc tlas_desc;
    blas_desc_init(&blas_desc, VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR);
    tlas_desc_init(&tlas_desc);
    const VkAccelerationStructureBuildSizesInfoKHR blas_sizes =
        build_sizes(trace, &blas_desc.build.info, blas_desc.range.primitiveCount);
    const VkAccelerationStructureBuildSizesInfoKHR tlas_sizes =
        build_sizes(trace, &tlas_desc.build.info, tlas_desc.range.primitiveCount);
    Structure blas = {0};
    Structure tlas = {0};
    Scratch blas_scratch = {0};
    Scratch tlas_scratch = {0};
    GirResult result = GIR_ERROR_DRIVER;
    const GIR_BOOL ok = structure_new(
                            trace,
                            VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
                            blas_sizes.accelerationStructureSize,
                            &blas
                        ) &&
                        structure_new(
                            trace,
                            VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR,
                            tlas_sizes.accelerationStructureSize,
                            &tlas
                        ) &&
                        scratch_new(trace, blas_sizes.buildScratchSize, &blas_scratch) &&
                        scratch_new(trace, tlas_sizes.buildScratchSize, &tlas_scratch);
    if (ok) {
        blas_desc.build.info.dstAccelerationStructure = blas.handle;
        tlas_desc.build.info.dstAccelerationStructure = tlas.handle;
        write_instance(trace, blas.address);
        clear_hits(trace);
        const GirVulkanAccelerationStructureBuild builds[] = {blas_desc.build, tlas_desc.build};
        const GirExternalAccelerationStructure tlas_structure = external_structure(&tlas);
        GirModule *module = gir_module_new();
        const GirValueId vertices =
            gir_ssa_import_buffer(module, &trace->vertices, GIR_ACCESS_NONE);
        const GirValueId indices = gir_ssa_import_buffer(module, &trace->indices, GIR_ACCESS_NONE);
        const GirValueId instances =
            gir_ssa_import_buffer(module, &trace->instances, GIR_ACCESS_NONE);
        const GirValueId blas_scratch_value =
            gir_ssa_import_buffer(module, &blas_scratch.buffer, GIR_ACCESS_NONE);
        const GirValueId tlas_scratch_value =
            gir_ssa_import_buffer(module, &tlas_scratch.buffer, GIR_ACCESS_NONE);
        const GirResourceAccess structures[] = {
            {gir_ssa_import_buffer(module, &blas.buffer, GIR_ACCESS_NONE),
             GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_WRITE},
            {gir_ssa_import_buffer(module, &tlas.buffer, GIR_ACCESS_NONE),
             GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_WRITE},
        };
        GirAccelerationStructureAddress addresses[] = {
            {0, 0, GIR_ACCELERATION_STRUCTURE_ADDRESS_VERTICES, vertices, 0},
            {0, 0, GIR_ACCELERATION_STRUCTURE_ADDRESS_INDICES, indices, 0},
            {0,
             0,
             GIR_ACCELERATION_STRUCTURE_ADDRESS_SCRATCH,
             blas_scratch_value,
             blas_scratch.offset},
            {1, 0, GIR_ACCELERATION_STRUCTURE_ADDRESS_INSTANCES, instances, 0},
            {1,
             0,
             GIR_ACCELERATION_STRUCTURE_ADDRESS_SCRATCH,
             tlas_scratch_value,
             tlas_scratch.offset},
        };
        if (mode == PATCH_BAD_GEOMETRY) {
            addresses[0].geometry_index = 7;
        } else if (mode == PATCH_BAD_KIND) {
            addresses[0].kind = GIR_ACCELERATION_STRUCTURE_ADDRESS_AABBS;
        }

        GirValueId built[2];
        gir_ssa_build_acceleration_structures(
            module,
            builds,
            ARRAY_LEN(builds),
            addresses,
            ARRAY_LEN(addresses),
            structures,
            2,
            built
        );
        const GirValueId hits = gir_ssa_import_buffer(module, &trace->hits, GIR_ACCESS_NONE);
        const Run run = {
            .module = module,
            .root = trace_pass(trace, module, built[1], &tlas_structure, built[0], hits),
        };
        result = trace_run(trace, &run, what);
        gir_module_free(module);
        if (mode == PATCH_GOOD) {
            CHECK(result == GIR_SUCCESS);
            if (result == GIR_SUCCESS) {
                check_hits(trace, what);
            } else {
                fprintf(stderr, "%s: gir_execute failed: GirResult %d\n", what, (int)result);
            }
        } else {
            CHECK(result == GIR_ERROR_INVALID_PROGRAM);
            if (result != GIR_ERROR_INVALID_PROGRAM) {
                fprintf(stderr, "%s: gir_execute returned GirResult %d\n", what, (int)result);
            }
        }
    }

    structure_free(trace, &tlas);
    structure_free(trace, &blas);
    destroy_if_made(trace->context, &tlas_scratch.buffer);
    destroy_if_made(trace->context, &blas_scratch.buffer);

    return result;
}

// builds a TLAS over `blas` after `copy` may have put a structure there, and traces it
static void
trace_over_copy(
    Trace *trace, const Structure *source, const Structure *destination,
    GirAccelerationStructureCopyMode mode, const char *what
) {
    TlasDesc tlas_desc;
    tlas_desc_init(&tlas_desc);
    const VkAccelerationStructureBuildSizesInfoKHR tlas_sizes =
        build_sizes(trace, &tlas_desc.build.info, tlas_desc.range.primitiveCount);
    Structure tlas = {0};
    Scratch tlas_scratch = {0};
    const GIR_BOOL ok = structure_new(
                            trace,
                            VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR,
                            tlas_sizes.accelerationStructureSize,
                            &tlas
                        ) &&
                        scratch_new(trace, tlas_sizes.buildScratchSize, &tlas_scratch);
    if (ok) {
        tlas_desc.build.info.dstAccelerationStructure = tlas.handle;
        write_instance(trace, destination->address);
        clear_hits(trace);
        const GirExternalAccelerationStructure source_structure = external_structure(source);
        const GirExternalAccelerationStructure destination_structure =
            external_structure(destination);
        const GirExternalAccelerationStructure tlas_structure = external_structure(&tlas);
        GirModule *module = gir_module_new();
        const GirValueId copied = gir_ssa_copy_acceleration_structure(
            module,
            gir_ssa_import_buffer(module, &source->buffer, GIR_ACCESS_NONE),
            gir_ssa_import_buffer(module, &destination->buffer, GIR_ACCESS_NONE),
            &source_structure,
            &destination_structure,
            mode
        );
        const GirValueId instances =
            gir_ssa_import_buffer(module, &trace->instances, GIR_ACCESS_NONE);
        const GirValueId scratch_value =
            gir_ssa_import_buffer(module, &tlas_scratch.buffer, GIR_ACCESS_NONE);
        const GirResourceAccess structures[] = {
            {copied, GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_READ},
            {gir_ssa_import_buffer(module, &tlas.buffer, GIR_ACCESS_NONE),
             GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_WRITE},
        };
        const GirAccelerationStructureAddress addresses[] = {
            {0, 0, GIR_ACCELERATION_STRUCTURE_ADDRESS_INSTANCES, instances, 0},
            {0, 0, GIR_ACCELERATION_STRUCTURE_ADDRESS_SCRATCH, scratch_value, tlas_scratch.offset},
        };
        GirValueId built[2];
        gir_ssa_build_acceleration_structures(
            module,
            &tlas_desc.build,
            1,
            addresses,
            ARRAY_LEN(addresses),
            structures,
            2,
            built
        );
        const GirValueId hits = gir_ssa_import_buffer(module, &trace->hits, GIR_ACCESS_NONE);
        const Run run = {
            .module = module,
            .root = trace_pass(trace, module, built[1], &tlas_structure, built[0], hits),
        };
        const GirResult result = trace_run(trace, &run, what);
        gir_module_free(module);
        CHECK(result == GIR_SUCCESS);
        if (result == GIR_SUCCESS) {
            check_hits(trace, what);
        } else {
            fprintf(stderr, "%s: gir_execute failed: GirResult %d\n", what, (int)result);
        }
    }

    structure_free(trace, &tlas);
    destroy_if_made(trace->context, &tlas_scratch.buffer);
}

// a query pool of the application's takes the compacted size, then the BLAS is compacted and cloned
static void
case_compaction(Trace *trace, const char *label) {
    char what[192];
    snprintf(what, sizeof(what), "%s: compaction", label);
    const Env *env = trace->env;
    BlasDesc blas_desc;
    blas_desc_init(
        &blas_desc,
        VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR |
            VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR
    );
    const VkAccelerationStructureBuildSizesInfoKHR blas_sizes =
        build_sizes(trace, &blas_desc.build.info, blas_desc.range.primitiveCount);
    const VkQueryPoolCreateInfo pool_info = {
        .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
        .queryType = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR,
        .queryCount = 1,
    };
    VkQueryPool pool = VK_NULL_HANDLE;
    CHECK(vkCreateQueryPool(env->device, &pool_info, GIR_NULLPTR, &pool) == VK_SUCCESS);
    Structure blas = {0};
    Scratch scratch = {0};
    const GIR_BOOL ok = pool != VK_NULL_HANDLE &&
                        structure_new(
                            trace,
                            VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
                            blas_sizes.accelerationStructureSize,
                            &blas
                        ) &&
                        scratch_new(trace, blas_sizes.buildScratchSize, &scratch);
    VkDeviceSize compacted_size = 0;
    if (ok) {
        blas_desc.build.info.dstAccelerationStructure = blas.handle;
        const GirQueryPool queries =
            gir_vulkan_query_pool(pool, GIR_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE, 1);
        const GirExternalAccelerationStructure blas_structure = external_structure(&blas);
        GirModule *module = gir_module_new();
        const GirValueId queries_var = gir_ssa_import_query_pool(module, &queries);
        const GirValueId vertices =
            gir_ssa_import_buffer(module, &trace->vertices, GIR_ACCESS_NONE);
        const GirValueId indices = gir_ssa_import_buffer(module, &trace->indices, GIR_ACCESS_NONE);
        const GirValueId scratch_value =
            gir_ssa_import_buffer(module, &scratch.buffer, GIR_ACCESS_NONE);
        const GirResourceAccess structures[] = {
            {gir_ssa_import_buffer(module, &blas.buffer, GIR_ACCESS_NONE),
             GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_WRITE},
        };
        const GirAccelerationStructureAddress addresses[] = {
            {0, 0, GIR_ACCELERATION_STRUCTURE_ADDRESS_VERTICES, vertices, 0},
            {0, 0, GIR_ACCELERATION_STRUCTURE_ADDRESS_INDICES, indices, 0},
            {0, 0, GIR_ACCELERATION_STRUCTURE_ADDRESS_SCRATCH, scratch_value, scratch.offset},
        };
        GirValueId built;
        gir_ssa_build_acceleration_structures(
            module,
            &blas_desc.build,
            1,
            addresses,
            ARRAY_LEN(addresses),
            structures,
            1,
            &built
        );
        const Run run = {
            .module = module,
            .root = gir_ssa_write_acceleration_structure_properties(
                module,
                built,
                &blas_structure,
                queries_var,
                0
            ),
        };
        const GirResult result = trace_run(trace, &run, what);
        gir_module_free(module);
        CHECK(result == GIR_SUCCESS);
        if (result == GIR_SUCCESS) {
            const VkResult got = vkGetQueryPoolResults(
                env->device,
                pool,
                0,
                1,
                sizeof(compacted_size),
                &compacted_size,
                sizeof(compacted_size),
                VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT
            );
            CHECK(got == VK_SUCCESS);
            CHECK(compacted_size > 0);
            CHECK(compacted_size <= blas_sizes.accelerationStructureSize);
        } else {
            fprintf(stderr, "%s: gir_execute failed: GirResult %d\n", what, (int)result);
        }
    }

    if (ok && compacted_size > 0) {
        Structure compacted = {0};
        if (structure_new(
                trace,
                VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
                compacted_size,
                &compacted
            )) {
            snprintf(what, sizeof(what), "%s: compact copy", label);
            trace_over_copy(
                trace,
                &blas,
                &compacted,
                GIR_ACCELERATION_STRUCTURE_COPY_MODE_COMPACT,
                what
            );
        }

        structure_free(trace, &compacted);
        Structure clone = {0};
        if (structure_new(
                trace,
                VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
                blas_sizes.accelerationStructureSize,
                &clone
            )) {
            snprintf(what, sizeof(what), "%s: clone copy", label);
            trace_over_copy(trace, &blas, &clone, GIR_ACCELERATION_STRUCTURE_COPY_MODE_CLONE, what);
        }

        structure_free(trace, &clone);
    }

    structure_free(trace, &blas);
    destroy_if_made(trace->context, &scratch.buffer);
    if (pool != VK_NULL_HANDLE) {
        vkDestroyQueryPool(env->device, pool, GIR_NULLPTR);
    }
}

// a BLAS build followed by a property write into a query pool the driver makes itself
static void
case_transient_query_pool(Trace *trace, const char *label) {
    char what[192];
    snprintf(what, sizeof(what), "%s: transient query pool", label);
    BlasDesc blas_desc;
    blas_desc_init(
        &blas_desc,
        VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR |
            VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR
    );
    const VkAccelerationStructureBuildSizesInfoKHR blas_sizes =
        build_sizes(trace, &blas_desc.build.info, blas_desc.range.primitiveCount);
    Structure blas = {0};
    Scratch scratch = {0};
    const GIR_BOOL ok = structure_new(
                            trace,
                            VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
                            blas_sizes.accelerationStructureSize,
                            &blas
                        ) &&
                        scratch_new(trace, blas_sizes.buildScratchSize, &scratch);
    if (ok) {
        blas_desc.build.info.dstAccelerationStructure = blas.handle;
        const GirExternalAccelerationStructure blas_structure = external_structure(&blas);
        GirModule *module = gir_module_new();
        const GirValueId vertices =
            gir_ssa_import_buffer(module, &trace->vertices, GIR_ACCESS_NONE);
        const GirValueId indices = gir_ssa_import_buffer(module, &trace->indices, GIR_ACCESS_NONE);
        const GirValueId scratch_value =
            gir_ssa_import_buffer(module, &scratch.buffer, GIR_ACCESS_NONE);
        const GirResourceAccess structures[] = {
            {gir_ssa_import_buffer(module, &blas.buffer, GIR_ACCESS_NONE),
             GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_WRITE},
        };
        const GirAccelerationStructureAddress addresses[] = {
            {0, 0, GIR_ACCELERATION_STRUCTURE_ADDRESS_VERTICES, vertices, 0},
            {0, 0, GIR_ACCELERATION_STRUCTURE_ADDRESS_INDICES, indices, 0},
            {0, 0, GIR_ACCELERATION_STRUCTURE_ADDRESS_SCRATCH, scratch_value, scratch.offset},
        };
        GirValueId built;
        gir_ssa_build_acceleration_structures(
            module,
            &blas_desc.build,
            1,
            addresses,
            ARRAY_LEN(addresses),
            structures,
            1,
            &built
        );
        const GirValueId queries = gir_ssa_transient_query_pool(
            module,
            GIR_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE,
            1
        );
        const Run run = {
            .module = module,
            .root = gir_ssa_write_acceleration_structure_properties(
                module,
                built,
                &blas_structure,
                queries,
                0
            ),
        };
        const GirResult result = trace_run(trace, &run, what);
        gir_module_free(module);
        CHECK(result == GIR_SUCCESS);
        if (result != GIR_SUCCESS) {
            fprintf(stderr, "%s: gir_execute failed: GirResult %d\n", what, (int)result);
        }
    }

    structure_free(trace, &blas);
    destroy_if_made(trace->context, &scratch.buffer);
}

static void
test_acceleration(const Env *env) {
    char label[192];
    snprintf(label, sizeof(label), "%s: acceleration structures", env->label);
    snprintf(current_env, sizeof(current_env), "%s", label);
    if (!env->has_acceleration) {
        printf(
            "note: %s: needs a Vulkan 1.3 env on a device with acceleration structures, ray "
            "queries and buffer device addresses, skipping\n",
            label
        );

        return;
    }

    Trace trace;
    if (!trace_new(env, &trace)) {
        return;
    }

    trace_basic(&trace, PATCH_GOOD, label);
    // a failed execute leaves the context usable, so every good run after it traces again
    char bad[192];
    snprintf(bad, sizeof(bad), "%s: geometry index out of range", label);
    trace_basic(&trace, PATCH_BAD_GEOMETRY, bad);
    snprintf(bad, sizeof(bad), "%s: wrong kind for the geometry", label);
    trace_basic(&trace, PATCH_BAD_KIND, bad);
    snprintf(bad, sizeof(bad), "%s: after the bad patches", label);
    trace_basic(&trace, PATCH_GOOD, bad);
    case_compaction(&trace, label);
    case_transient_query_pool(&trace, label);
    trace_free(&trace);
}

// ray tracing pipelines

// an AABB above the rectangle, with the same x extent
#define BOX_MIN_Y 0.75f
#define BOX_MAX_Y 0.95f

#define RT_MAX_SHADERS 8u

typedef struct RtShader RtShader;
struct RtShader {
    const char *name;
    GirShaderStage stage;
};

typedef struct RtPipeline RtPipeline;
struct RtPipeline {
    Blob blobs[RT_MAX_SHADERS];
    GirShaderInfo shaders[RT_MAX_SHADERS];
    GirDescriptorBinding bindings[2];
    GirPipelineInfo info;
    GirPipelineId id;
};

static GirShaderGroup
general_group(u32 shader) {
    return (GirShaderGroup){
        .type = GIR_SHADER_GROUP_TYPE_GENERAL,
        .general = shader,
        .closest_hit = GIR_SHADER_UNUSED,
        .any_hit = GIR_SHADER_UNUSED,
        .intersection = GIR_SHADER_UNUSED,
    };
}

static GirShaderGroup
triangles_group(u32 closest_hit) {
    return (GirShaderGroup){
        .type = GIR_SHADER_GROUP_TYPE_TRIANGLES_HIT,
        .general = GIR_SHADER_UNUSED,
        .closest_hit = closest_hit,
        .any_hit = GIR_SHADER_UNUSED,
        .intersection = GIR_SHADER_UNUSED,
    };
}

static GirShaderGroup
procedural_group(u32 intersection, u32 closest_hit) {
    return (GirShaderGroup){
        .type = GIR_SHADER_GROUP_TYPE_PROCEDURAL_HIT,
        .general = GIR_SHADER_UNUSED,
        .closest_hit = closest_hit,
        .any_hit = GIR_SHADER_UNUSED,
        .intersection = intersection,
    };
}

static void
rt_pipeline_free(const Trace *trace, RtPipeline *pipeline) {
    if (pipeline->id != GIR_INVALID_PIPELINE) {
        trace->driver.destroy_pipeline(trace->driver.user, pipeline->id);
    }

    for (u32 i = 0; i < RT_MAX_SHADERS; i++) {
        free(pipeline->blobs[i].code);
    }

    *pipeline = (RtPipeline){.id = GIR_INVALID_PIPELINE};
}

// the bindings every ray tracing shader of the tests uses: the structure and one buffer
static GirResult
rt_pipeline_create(
    const Trace *trace, RtPipeline *pipeline, const RtShader *shaders, u32 shaders_len,
    const GirShaderGroup *groups, u32 groups_len, u32 max_recursion_depth
) {
    *pipeline = (RtPipeline){.id = GIR_INVALID_PIPELINE};
    pipeline->bindings[0] = binding(
        0,
        0,
        GIR_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE,
        GIR_DESCRIPTOR_USAGE_ACCELERATION_STRUCTURE
    );
    pipeline->bindings[1] = storage_binding(0, 1, GIR_DESCRIPTOR_USAGE_READ_WRITE);
    for (u32 i = 0; i < shaders_len; i++) {
        pipeline->blobs[i] = load_shader(shaders[i].name);
        pipeline->shaders[i] = (GirShaderInfo){
            .stage = shaders[i].stage,
            .code = pipeline->blobs[i].code,
            .code_size = pipeline->blobs[i].size,
        };
        if (shaders[i].stage == GIR_SHADER_STAGE_RAY_GENERATION) {
            pipeline->shaders[i].reflection.bindings_len = ARRAY_LEN(pipeline->bindings);
            pipeline->shaders[i].reflection.bindings = pipeline->bindings;
        }
    }

    pipeline->info = (GirPipelineInfo){
        .name = "ray tracing test",
        .shaders_len = shaders_len,
        .shaders = pipeline->shaders,
        .groups_len = groups_len,
        .groups = groups,
        .max_recursion_depth = max_recursion_depth,
    };

    return trace->driver.create_pipeline(trace->driver.user, &pipeline->info, &pipeline->id);
}

static GIR_BOOL
rt_pipeline_make(
    const Trace *trace, RtPipeline *pipeline, const RtShader *shaders, u32 shaders_len,
    const GirShaderGroup *groups, u32 groups_len
) {
    const GirResult result =
        rt_pipeline_create(trace, pipeline, shaders, shaders_len, groups, groups_len, 1);
    CHECK(result == GIR_SUCCESS);
    if (result != GIR_SUCCESS) {
        fprintf(stderr, "create_pipeline failed: GirResult %d\n", (int)result);
        rt_pipeline_free(trace, pipeline);

        return false;
    }

    return true;
}

// what a cell holds: the rectangle, the box, or the rest, which may differ by column parity
typedef struct RtExpect RtExpect;
struct RtExpect {
    u32 rectangle;
    GIR_BOOL has_box;
    u32 box;
    u32 outside_even;
    u32 outside_odd;
};

static void
rt_check_values(const u32 *values, const RtExpect *expect, const char *what) {
    u32 wrong = 0;
    u32 first = 0;
    for (u32 y = 0; y < RAY_GRID; y++) {
        for (u32 x = 0; x < RAY_GRID; x++) {
            const f32 center_x = ((f32)x + 0.5f) / (f32)RAY_GRID;
            const f32 center_y = ((f32)y + 0.5f) / (f32)RAY_GRID;
            const GIR_BOOL is_x_inside = center_x >= RECT_MIN_X && center_x <= RECT_MAX_X;
            u32 want = (x & 1) ? expect->outside_odd : expect->outside_even;
            if (is_x_inside && center_y >= RECT_MIN_Y && center_y <= RECT_MAX_Y) {
                want = expect->rectangle;
            } else if (
                expect->has_box && is_x_inside && center_y >= BOX_MIN_Y && center_y <= BOX_MAX_Y
            ) {
                want = expect->box;
            }

            const u32 got = values[y * RAY_GRID + x];
            if (got != want) {
                if (wrong == 0) {
                    first = y * RAY_GRID + x;
                }

                wrong++;
            }
        }
    }

    CHECK(wrong == 0);
    if (wrong != 0) {
        fprintf(
            stderr,
            "%s: %u of %u cells are wrong, the first is cell %u with %u\n",
            what,
            wrong,
            RAY_GRID * RAY_GRID,
            first,
            values[first]
        );
    }
}

// the rectangle's triangles and, when asked, the box, with their instances' group offsets
typedef struct RtScene RtScene;
struct RtScene {
    Structure triangles;
    Structure box;
    Structure tlas;
    Scratch triangles_scratch;
    Scratch box_scratch;
    Scratch tlas_scratch;
    GirBuffer aabbs;
    GirBuffer instances;
};

static void
rt_scene_free(const Trace *trace, RtScene *scene) {
    structure_free(trace, &scene->tlas);
    structure_free(trace, &scene->box);
    structure_free(trace, &scene->triangles);
    destroy_if_made(trace->context, &scene->tlas_scratch.buffer);
    destroy_if_made(trace->context, &scene->box_scratch.buffer);
    destroy_if_made(trace->context, &scene->triangles_scratch.buffer);
    destroy_if_made(trace->context, &scene->aabbs);
    destroy_if_made(trace->context, &scene->instances);
    *scene = (RtScene){0};
}

typedef struct RtPass RtPass;
struct RtPass {
    GirPipelineId pipeline;
    const GirBuffer *out;
    u32 add;
    u32 miss_by_column;
};

// a compute pass that traces the grid, naming the structures the TLAS refers to too
static GirValueId
rt_pass(
    GirModule *module, const RtPass *pass, GirValueId tlas,
    const GirExternalAccelerationStructure *tlas_structure, const GirValueId *blases, u32 blases_len
) {
    GirResourceAccess attachments[4];
    u32 attachments_len = 0;
    attachments[attachments_len++] = (GirResourceAccess){tlas, GIR_ACCESS_RAY_TRACING_READ};
    for (u32 i = 0; i < blases_len; i++) {
        attachments[attachments_len++] =
            (GirResourceAccess){blases[i], GIR_ACCESS_RAY_TRACING_READ};
    }

    const GirValueId out = gir_ssa_import_buffer(module, pass->out, GIR_ACCESS_NONE);
    attachments[attachments_len++] = (GirResourceAccess){out, GIR_ACCESS_RAY_TRACING_RW};
    const GirSpecValue add = {.kind = GIR_SPEC_VALUE_U32, .as_u32 = pass->add};
    const GirSpecValue miss = {.kind = GIR_SPEC_VALUE_U32, .as_u32 = pass->miss_by_column};
    gir_ssa_begin_compute(module, attachments, attachments_len);
    gir_bind_ray_tracing_pipeline(module, pass->pipeline);
    gir_specialize(module, 0, &add);
    gir_specialize(module, 1, &miss);
    gir_ssa_bind_acceleration_structure(module, 0, 0, tlas, tlas_structure);
    gir_ssa_bind_buffer(module, 0, 1, out);
    gir_trace_rays(module, RAY_GRID, RAY_GRID, 1);
    GirValueId ends[4];
    gir_ssa_end_compute(module, ends);

    return ends[attachments_len - 1];
}

// the rectangle instance picks the hit group at triangles_offset, the box the one at box_offset
static GirResult
rt_run(
    Trace *trace, GIR_BOOL has_box, u32 triangles_offset, u32 box_offset, const RtPass *passes,
    u32 passes_len, const char *what
) {
    RtScene scene = {0};
    BlasDesc triangles_desc;
    blas_desc_init(&triangles_desc, VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR);
    BlasDesc box_desc;
    blas_desc_init(&box_desc, VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR);
    box_desc.geometry.geometryType = VK_GEOMETRY_TYPE_AABBS_KHR;
    box_desc.geometry.geometry.aabbs = (VkAccelerationStructureGeometryAabbsDataKHR){
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_AABBS_DATA_KHR,
        .stride = sizeof(VkAabbPositionsKHR),
    };
    box_desc.range.primitiveCount = 1;
    const u32 instances_len = has_box ? 2 : 1;
    TlasDesc tlas_desc;
    tlas_desc_init(&tlas_desc);
    tlas_desc.range.primitiveCount = instances_len;
    const VkAccelerationStructureBuildSizesInfoKHR triangles_sizes =
        build_sizes(trace, &triangles_desc.build.info, triangles_desc.range.primitiveCount);
    const VkAccelerationStructureBuildSizesInfoKHR box_sizes =
        build_sizes(trace, &box_desc.build.info, box_desc.range.primitiveCount);
    const VkAccelerationStructureBuildSizesInfoKHR tlas_sizes =
        build_sizes(trace, &tlas_desc.build.info, tlas_desc.range.primitiveCount);
    GirResult result = GIR_ERROR_DRIVER;
    GIR_BOOL ok = structure_new(
                      trace,
                      VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
                      triangles_sizes.accelerationStructureSize,
                      &scene.triangles
                  ) &&
                  structure_new(
                      trace,
                      VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR,
                      tlas_sizes.accelerationStructureSize,
                      &scene.tlas
                  ) &&
                  scratch_new(trace, triangles_sizes.buildScratchSize, &scene.triangles_scratch) &&
                  scratch_new(trace, tlas_sizes.buildScratchSize, &scene.tlas_scratch) &&
                  make_buffer(
                      trace->context,
                      instances_len * sizeof(VkAccelerationStructureInstanceKHR),
                      GIR_BUFFER_USAGE_STORAGE,
                      GIR_MEMORY_LOCATION_CPU_TO_GPU,
                      &scene.instances
                  );
    if (ok && has_box) {
        ok = structure_new(
                 trace,
                 VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
                 box_sizes.accelerationStructureSize,
                 &scene.box
             ) &&
             scratch_new(trace, box_sizes.buildScratchSize, &scene.box_scratch) &&
             make_buffer(
                 trace->context,
                 sizeof(VkAabbPositionsKHR),
                 GIR_BUFFER_USAGE_STORAGE,
                 GIR_MEMORY_LOCATION_CPU_TO_GPU,
                 &scene.aabbs
             );
    }

    if (ok) {
        VkAccelerationStructureInstanceKHR instances[2] = {0};
        const VkTransformMatrixKHR identity = {.matrix = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}};
        instances[0] = (VkAccelerationStructureInstanceKHR){
            .transform = identity,
            .mask = 0xFF,
            .instanceShaderBindingTableRecordOffset = triangles_offset,
            .flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR,
            .accelerationStructureReference = scene.triangles.address,
        };
        instances[1] = instances[0];
        instances[1].instanceShaderBindingTableRecordOffset = box_offset;
        instances[1].accelerationStructureReference = scene.box.address;
        memcpy(scene.instances.mapped, instances, instances_len * sizeof(instances[0]));
        if (has_box) {
            const VkAabbPositionsKHR aabb =
                {RECT_MIN_X, BOX_MIN_Y, -0.5f, RECT_MAX_X, BOX_MAX_Y, 0.5f};
            memcpy(scene.aabbs.mapped, &aabb, sizeof(aabb));
        }

        triangles_desc.build.info.dstAccelerationStructure = scene.triangles.handle;
        box_desc.build.info.dstAccelerationStructure = scene.box.handle;
        tlas_desc.build.info.dstAccelerationStructure = scene.tlas.handle;
        GirVulkanAccelerationStructureBuild builds[3];
        u32 builds_len = 0;
        builds[builds_len++] = triangles_desc.build;
        if (has_box) {
            builds[builds_len++] = box_desc.build;
        }

        builds[builds_len++] = tlas_desc.build;
        const u32 tlas_build = builds_len - 1;
        GirModule *module = gir_module_new();
        const GirValueId vertices =
            gir_ssa_import_buffer(module, &trace->vertices, GIR_ACCESS_NONE);
        const GirValueId indices = gir_ssa_import_buffer(module, &trace->indices, GIR_ACCESS_NONE);
        const GirValueId instances_value =
            gir_ssa_import_buffer(module, &scene.instances, GIR_ACCESS_NONE);
        GirAccelerationStructureAddress addresses[7];
        u32 addresses_len = 0;
        GirResourceAccess structures[3];
        u32 structures_len = 0;
        addresses[addresses_len++] = (GirAccelerationStructureAddress){
            0,
            0,
            GIR_ACCELERATION_STRUCTURE_ADDRESS_VERTICES,
            vertices,
            0
        };
        addresses[addresses_len++] = (GirAccelerationStructureAddress){
            0,
            0,
            GIR_ACCELERATION_STRUCTURE_ADDRESS_INDICES,
            indices,
            0
        };
        addresses[addresses_len++] = (GirAccelerationStructureAddress){
            0,
            0,
            GIR_ACCELERATION_STRUCTURE_ADDRESS_SCRATCH,
            gir_ssa_import_buffer(module, &scene.triangles_scratch.buffer, GIR_ACCESS_NONE),
            scene.triangles_scratch.offset
        };
        structures[structures_len++] = (GirResourceAccess){
            gir_ssa_import_buffer(module, &scene.triangles.buffer, GIR_ACCESS_NONE),
            GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_WRITE
        };
        if (has_box) {
            addresses[addresses_len++] = (GirAccelerationStructureAddress){
                1,
                0,
                GIR_ACCELERATION_STRUCTURE_ADDRESS_AABBS,
                gir_ssa_import_buffer(module, &scene.aabbs, GIR_ACCESS_NONE),
                0
            };
            addresses[addresses_len++] = (GirAccelerationStructureAddress){
                1,
                0,
                GIR_ACCELERATION_STRUCTURE_ADDRESS_SCRATCH,
                gir_ssa_import_buffer(module, &scene.box_scratch.buffer, GIR_ACCESS_NONE),
                scene.box_scratch.offset
            };
            structures[structures_len++] = (GirResourceAccess){
                gir_ssa_import_buffer(module, &scene.box.buffer, GIR_ACCESS_NONE),
                GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_WRITE
            };
        }

        addresses[addresses_len++] = (GirAccelerationStructureAddress){
            tlas_build,
            0,
            GIR_ACCELERATION_STRUCTURE_ADDRESS_INSTANCES,
            instances_value,
            0
        };
        addresses[addresses_len++] = (GirAccelerationStructureAddress){
            tlas_build,
            0,
            GIR_ACCELERATION_STRUCTURE_ADDRESS_SCRATCH,
            gir_ssa_import_buffer(module, &scene.tlas_scratch.buffer, GIR_ACCESS_NONE),
            scene.tlas_scratch.offset
        };
        structures[structures_len++] = (GirResourceAccess){
            gir_ssa_import_buffer(module, &scene.tlas.buffer, GIR_ACCESS_NONE),
            GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_WRITE
        };
        GirValueId built[3];
        gir_ssa_build_acceleration_structures(
            module,
            builds,
            builds_len,
            addresses,
            addresses_len,
            structures,
            structures_len,
            built
        );
        const GirExternalAccelerationStructure tlas_structure = external_structure(&scene.tlas);
        GirValueId roots[2];
        for (u32 i = 0; i < passes_len; i++) {
            roots[i] = rt_pass(
                module,
                &passes[i],
                built[structures_len - 1],
                &tlas_structure,
                built,
                structures_len - 1
            );
        }

        const Run run = {
            .module = module,
            .roots = roots,
            .roots_len = passes_len,
        };
        result = trace_run(trace, &run, what);
        gir_module_free(module);
    }

    rt_scene_free(trace, &scene);

    return result;
}

static void
rt_expect_success(GirResult result, const char *what) {
    CHECK(result == GIR_SUCCESS);
    if (result != GIR_SUCCESS) {
        fprintf(stderr, "%s: gir_execute failed: GirResult %d\n", what, (int)result);
    }
}

// raygen, miss, closest hit: a hit writes 1 and a miss 0
static void
case_rt_trace(Trace *trace, const char *label) {
    char what[192];
    snprintf(what, sizeof(what), "%s: ray tracing", label);
    const RtShader shaders[] = {
        {"rt.rgen", GIR_SHADER_STAGE_RAY_GENERATION},
        {"rt_miss_0.rmiss", GIR_SHADER_STAGE_MISS},
        {"rt_hit_1.rchit", GIR_SHADER_STAGE_CLOSEST_HIT},
    };
    const GirShaderGroup groups[] = {general_group(0), general_group(1), triangles_group(2)};
    RtPipeline pipeline;
    if (!rt_pipeline_make(trace, &pipeline, shaders, ARRAY_LEN(shaders), groups, ARRAY_LEN(groups))) {
        return;
    }

    clear_hits(trace);
    const RtPass pass = {.pipeline = pipeline.id, .out = &trace->hits};
    rt_expect_success(rt_run(trace, false, 0, 0, &pass, 1, what), what);
    const RtExpect expect = {.rectangle = 1};
    rt_check_values(trace->hit_values, &expect, what);
    rt_pipeline_free(trace, &pipeline);
}

// the groups are listed out of the order of the table's regions: raygen, miss, hit, callable
static void
case_rt_region_order(Trace *trace, const char *label) {
    char what[192];
    snprintf(what, sizeof(what), "%s: ray tracing region order", label);
    const RtShader shaders[] = {
        {"rt_miss_a.rmiss", GIR_SHADER_STAGE_MISS},
        {"rt_hit_a.rchit", GIR_SHADER_STAGE_CLOSEST_HIT},
        {"rt.rgen", GIR_SHADER_STAGE_RAY_GENERATION},
        {"rt_miss_b.rmiss", GIR_SHADER_STAGE_MISS},
        {"rt_hit_b.rchit", GIR_SHADER_STAGE_CLOSEST_HIT},
        {"rt.rcall", GIR_SHADER_STAGE_CALLABLE},
    };
    const GirShaderGroup groups[] = {
        general_group(0),
        triangles_group(1),
        general_group(2),
        general_group(3),
        triangles_group(4),
        general_group(5),
    };
    RtPipeline pipeline;
    if (!rt_pipeline_make(trace, &pipeline, shaders, ARRAY_LEN(shaders), groups, ARRAY_LEN(groups))) {
        return;
    }

    // miss A writes 10 and miss B 11, hit A 20, and hit B 21 which the callable shader adds 100 to
    const RtPass pass = {.pipeline = pipeline.id, .out = &trace->hits, .miss_by_column = 1};
    clear_hits(trace);
    snprintf(what, sizeof(what), "%s: ray tracing region order, hit group 1", label);
    rt_expect_success(rt_run(trace, false, 1, 0, &pass, 1, what), what);
    const RtExpect second = {.rectangle = 121, .outside_even = 10, .outside_odd = 11};
    rt_check_values(trace->hit_values, &second, what);
    clear_hits(trace);
    snprintf(what, sizeof(what), "%s: ray tracing region order, hit group 0", label);
    rt_expect_success(rt_run(trace, false, 0, 0, &pass, 1, what), what);
    const RtExpect first = {.rectangle = 20, .outside_even = 10, .outside_odd = 11};
    rt_check_values(trace->hit_values, &first, what);
    rt_pipeline_free(trace, &pipeline);
}

// triangles and a box in one TLAS, whose instances pick a triangle hit group and a procedural one
static void
case_rt_procedural(Trace *trace, const char *label) {
    char what[192];
    snprintf(what, sizeof(what), "%s: ray tracing procedural", label);
    const RtShader shaders[] = {
        {"rt.rgen", GIR_SHADER_STAGE_RAY_GENERATION},
        {"rt_miss_0.rmiss", GIR_SHADER_STAGE_MISS},
        {"rt_hit_1.rchit", GIR_SHADER_STAGE_CLOSEST_HIT},
        {"rt_box.rint", GIR_SHADER_STAGE_INTERSECTION},
        {"rt_hit_proc.rchit", GIR_SHADER_STAGE_CLOSEST_HIT},
    };
    const GirShaderGroup groups[] = {
        general_group(0),
        general_group(1),
        triangles_group(2),
        procedural_group(3, 4),
    };
    RtPipeline pipeline;
    if (!rt_pipeline_make(trace, &pipeline, shaders, ARRAY_LEN(shaders), groups, ARRAY_LEN(groups))) {
        return;
    }

    clear_hits(trace);
    const RtPass pass = {.pipeline = pipeline.id, .out = &trace->hits};
    rt_expect_success(rt_run(trace, true, 0, 1, &pass, 1, what), what);
    const RtExpect expect = {.rectangle = 1, .has_box = true, .box = 40};
    rt_check_values(trace->hit_values, &expect, what);
    rt_pipeline_free(trace, &pipeline);
}

// different specialization constants need two variants, each with its own binding table
static void
case_rt_specialization(Trace *trace, const char *label) {
    char what[192];
    snprintf(what, sizeof(what), "%s: ray tracing specialization", label);
    const RtShader shaders[] = {
        {"rt.rgen", GIR_SHADER_STAGE_RAY_GENERATION},
        {"rt_miss_0.rmiss", GIR_SHADER_STAGE_MISS},
        {"rt_hit_1.rchit", GIR_SHADER_STAGE_CLOSEST_HIT},
    };
    const GirShaderGroup groups[] = {general_group(0), general_group(1), triangles_group(2)};
    RtPipeline pipeline;
    GirBuffer second = {0};
    u32 *second_values = GIR_NULLPTR;
    if (rt_pipeline_make(trace, &pipeline, shaders, ARRAY_LEN(shaders), groups, ARRAY_LEN(groups)) &&
        make_u32_buffer(
            trace->context,
            RAY_GRID * RAY_GRID,
            GIR_BUFFER_USAGE_NONE,
            &second,
            &second_values
        )) {
        clear_hits(trace);
        for (u32 i = 0; i < RAY_GRID * RAY_GRID; i++) {
            second_values[i] = 0xFFFFFFFFu;
        }

        const RtPass passes[] = {
            {.pipeline = pipeline.id, .out = &trace->hits, .add = 100},
            {.pipeline = pipeline.id, .out = &second, .add = 200},
        };
        rt_expect_success(rt_run(trace, false, 0, 0, passes, 2, what), what);
        const RtExpect first_expect = {.rectangle = 101, .outside_even = 100, .outside_odd = 100};
        const RtExpect second_expect = {.rectangle = 201, .outside_even = 200, .outside_odd = 200};
        rt_check_values(trace->hit_values, &first_expect, what);
        rt_check_values(second_values, &second_expect, what);
    }

    destroy_if_made(trace->context, &second);
    if (pipeline.id != GIR_INVALID_PIPELINE) {
        rt_pipeline_free(trace, &pipeline);
    }
}

static void
rt_expect_pipeline_error(
    const Trace *trace, const RtShader *shaders, u32 shaders_len, const GirShaderGroup *groups,
    u32 groups_len, u32 max_recursion_depth, GirResult expected, const char *what
) {
    RtPipeline pipeline;
    const GirResult result = rt_pipeline_create(
        trace,
        &pipeline,
        shaders,
        shaders_len,
        groups,
        groups_len,
        max_recursion_depth
    );
    CHECK(result == expected);
    if (result != expected) {
        fprintf(stderr, "%s: create_pipeline returned GirResult %d\n", what, (int)result);
    }

    rt_pipeline_free(trace, &pipeline);
}

static void
case_rt_pipeline_errors(Trace *trace, const char *label) {
    char what[192];
    const RtShader shaders[] = {
        {"rt.rgen", GIR_SHADER_STAGE_RAY_GENERATION},
        {"rt_miss_0.rmiss", GIR_SHADER_STAGE_MISS},
        {"rt_hit_1.rchit", GIR_SHADER_STAGE_CLOSEST_HIT},
    };
    snprintf(what, sizeof(what), "%s: two ray generation groups", label);
    const GirShaderGroup two_generators[] = {
        general_group(0),
        general_group(0),
        general_group(1),
        triangles_group(2),
    };
    rt_expect_pipeline_error(
        trace,
        shaders,
        3,
        two_generators,
        4,
        1,
        GIR_ERROR_INVALID_PIPELINE,
        what
    );
    snprintf(what, sizeof(what), "%s: no ray generation group", label);
    const GirShaderGroup no_generator[] = {general_group(1), triangles_group(2)};
    rt_expect_pipeline_error(trace, shaders, 3, no_generator, 2, 1, GIR_ERROR_INVALID_PIPELINE, what);
    snprintf(what, sizeof(what), "%s: a shader of the wrong stage", label);
    const GirShaderGroup wrong_stage[] = {general_group(0), triangles_group(1)};
    rt_expect_pipeline_error(trace, shaders, 3, wrong_stage, 2, 1, GIR_ERROR_INVALID_PIPELINE, what);
    snprintf(what, sizeof(what), "%s: a shader index out of range", label);
    const GirShaderGroup out_of_range[] = {general_group(0), triangles_group(3)};
    rt_expect_pipeline_error(trace, shaders, 3, out_of_range, 2, 1, GIR_ERROR_INVALID_PIPELINE, what);
    snprintf(what, sizeof(what), "%s: a recursion depth above the device's", label);
    const GirShaderGroup valid[] = {general_group(0), general_group(1), triangles_group(2)};
    rt_expect_pipeline_error(
        trace,
        shaders,
        3,
        valid,
        3,
        trace->env->max_recursion_depth + 1,
        GIR_ERROR_UNSUPPORTED,
        what
    );
    snprintf(what, sizeof(what), "%s: a compute shader with ray tracing ones", label);
    const RtShader mixed[] = {
        {"rt.rgen", GIR_SHADER_STAGE_RAY_GENERATION},
        {"add.comp", GIR_SHADER_STAGE_COMPUTE},
    };
    const GirShaderGroup mixed_groups[] = {general_group(0)};
    rt_expect_pipeline_error(trace, mixed, 2, mixed_groups, 1, 1, GIR_ERROR_INVALID_PIPELINE, what);
}

static void
test_ray_tracing(const Env *env) {
    char label[192];
    snprintf(label, sizeof(label), "%s: ray tracing pipelines", env->label);
    snprintf(current_env, sizeof(current_env), "%s", label);
    if (!env->has_ray_tracing) {
        printf(
            "note: %s: needs a Vulkan 1.3 env on a device with VK_KHR_ray_tracing_pipeline, "
            "skipping\n",
            label
        );

        return;
    }

    Trace trace;
    if (!trace_new(env, &trace)) {
        return;
    }

    case_rt_trace(&trace, label);
    case_rt_region_order(&trace, label);
    case_rt_procedural(&trace, label);
    case_rt_specialization(&trace, label);
    case_rt_pipeline_errors(&trace, label);
    trace_free(&trace);
}

// renders a clear into the image, which the frame before left as before
static void
kept_view_frame(GirContext *context, const GirImage *image, GirAccess before) {
    const GirClearValue clear = {.color_f32 = {0, 0, 1, 1}};
    GirModule *module = begin_module(context);
    const GirValueId target = gir_import_image(module, image, before);
    gir_clear(module, target, &clear);
    const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COLOR_WRITE}};
    gir_begin_rendering(module, attachments, 1);
    gir_end_rendering(module);
    gir_keep(module, target);
    CHECK(gir_submit(context, GIR_NULLPTR) == GIR_SUCCESS);
}

static void
check_views_created(GirVulkanContext *vulkan, u64 expected, const char *what) {
    const u64 views = gir_vulkan_views_created(vulkan);
    CHECK(views == expected);
    if (views != expected) {
        fprintf(
            stderr,
            "%s: %llu views made, expected %llu\n",
            what,
            (unsigned long long)views,
            (unsigned long long)expected
        );
    }
}

// an image gir owns keeps its views across frames, and they go when it is freed
static void
test_kept_views(const Env *env) {
    char what[160];
    snprintf(what, sizeof(what), "%s: kept views", env->label);
    snprintf(current_env, sizeof(current_env), "%s", what);
    GirVulkanContext *vulkan = new_context(env, env->model);
    if (!vulkan) {
        return;
    }

    const GirDriver driver = gir_vulkan_driver(vulkan);
    GirContext *context = gir_context_new(&driver);
    CHECK(context != GIR_NULLPTR);
    const GirImageInfo info = {
        .extent = {16, 16, 1},
        .format = GIR_FORMAT_RGBA8_UNORM,
        .usage = GIR_IMAGE_USAGE_COLOR_ATTACHMENT,
        .location = GIR_MEMORY_LOCATION_GPU_ONLY,
    };
    GirImage image = {0};
    GirImage next = {0};
    const GIR_BOOL has_images = create_persistent_image(vulkan, &info, &image) == GIR_SUCCESS &&
                                create_persistent_image(vulkan, &info, &next) == GIR_SUCCESS;
    CHECK(has_images);
    if (context && has_images) {
        // more frames than there are slots, so each slot is reused
        for (u32 i = 0; i < 6; i++) {
            kept_view_frame(context, &image, i == 0 ? GIR_ACCESS_NONE : GIR_ACCESS_COLOR_WRITE);
        }

        check_views_created(vulkan, 1, what);

        // freed while frames still render, so its views and the framebuffers holding them go at
        // a later frame's reap
        destroy_persistent_image(vulkan, &image);
        for (u32 i = 0; i < 8 && gir_vulkan_garbage_len(vulkan) != 0; i++) {
            kept_view_frame(context, &next, i == 0 ? GIR_ACCESS_NONE : GIR_ACCESS_COLOR_WRITE);
        }

        CHECK(gir_vulkan_garbage_len(vulkan) == 0);
        check_views_created(vulkan, 2, what);
    }

    gir_context_free(context);
    if (next.external.handle) {
        destroy_persistent_image(vulkan, &next);
    }

    gir_vulkan_context_free(vulkan);
}

typedef struct PassLog PassLog;
struct PassLog {
    char text[256];
    VkQueue queue;
    VkCommandBuffer commands;
};

static void
log_text(PassLog *log, const char *text) {
    const size_t len = strlen(log->text);
    snprintf(log->text + len, sizeof(log->text) - len, "%s", text);
}

static void
log_begin_pass(void *user, VkQueue queue, VkCommandBuffer commands, const char *name) {
    PassLog *log = user;
    log->queue = queue;
    log->commands = commands;
    log_text(log, name);
    log_text(log, "(");
}

static void
log_end_pass(void *user, VkQueue queue, VkCommandBuffer commands) {
    PassLog *log = user;
    CHECK(queue == log->queue && commands == log->commands && commands != VK_NULL_HANDLE);
    log_text(log, ")");
}

static void
log_end_frame(void *user, GIR_BOOL is_submitted) {
    log_text(user, is_submitted ? " ran;" : " dropped;");
}

// constants without a pipeline to take them fail the frame
static void
fail_frame(void *user, GirRecorder *recorder) {
    (void)user;
    const u32 constant = 0;
    gir_recorder_push_constant_bytes(recorder, 0, &constant, sizeof(constant));
}

static void
record_named_passes(GirModule *module, const GirBuffer *written, GIR_BOOL is_failing) {
    const GirValueId buffer = gir_import_buffer(module, written, GIR_ACCESS_NONE);
    const GirResourceAccess access = {buffer, GIR_ACCESS_COMPUTE_RW};
    const char *names[] = {"first", GIR_NULLPTR, "last"};
    for (u32 i = 0; i < ARRAY_LEN(names); i++) {
        gir_begin_compute(module, &access, 1);
        if (names[i]) {
            gir_with_name(module, names[i]);
        }

        if (is_failing && i + 1 == ARRAY_LEN(names)) {
            gir_record(module, fail_frame, GIR_NULLPTR, 0);
        }

        gir_end_compute(module);
    }

    gir_export_to(module, buffer, GIR_ACCESS_HOST_READ, GIR_DOMAIN_HOST);
}

static void
test_profiler(const Env *env) {
    PassLog log = {0};
    GirVulkanContextInfo info = context_info(env, env->model);
    info.profiler = (GirVulkanProfiler){
        .user = &log,
        .begin_pass = log_begin_pass,
        .end_pass = log_end_pass,
        .end_frame = log_end_frame,
    };
    GirVulkanContext *vulkan = GIR_NULLPTR;
    CHECK(gir_vulkan_context_new(&info, &vulkan) == GIR_SUCCESS);
    if (!vulkan) {
        return;
    }

    GirBuffer buffer = {0};
    u32 *values = GIR_NULLPTR;
    if (!make_u32_buffer(vulkan, 16, GIR_BUFFER_USAGE_NONE, &buffer, &values)) {
        gir_vulkan_context_free(vulkan);

        return;
    }

    const GirDriver driver = gir_vulkan_driver(vulkan);
    GirContext *context = gir_context_new(&driver);
    record_named_passes(begin_module(context), &buffer, false);
    CHECK(gir_submit(context, GIR_NULLPTR) == GIR_SUCCESS);
    CHECK(strcmp(log.text, "first()last() ran;") == 0);
    CHECK(log.queue == env->queue);

    // one that fails inside a pass never ends it
    log.text[0] = 0;
    record_named_passes(begin_module(context), &buffer, true);
    CHECK(gir_submit(context, GIR_NULLPTR) != GIR_SUCCESS);
    CHECK(strcmp(log.text, "first()last( dropped;") == 0);

    // and one that was never submitted has no passes to tell of
    log.text[0] = 0;
    record_named_passes(begin_module(context), &buffer, false);
    begin_module(context);
    CHECK(strcmp(log.text, " dropped;") == 0);

    gir_context_free(context);
    destroy_persistent_buffer(vulkan, &buffer);
    gir_vulkan_context_free(vulkan);
}

static void
test_env(const Env *env) {
    snprintf(current_env, sizeof(current_env), "%s", env->label);
    printf("env: %s\n", env->label);
    test_compute_dispatch(env);
    test_explicit_groups(env);
    test_specialized_local_size(env);
    test_indirect_dispatch(env);
    test_storage_image(env);
    test_bindless(env);
    test_graphics(env);
    test_mesh_tasks(env);
    case_cross_queue(env, GIR_DOMAIN_COMPUTE, GIR_DOMAIN_GRAPHICS);
    case_cross_queue(env, GIR_DOMAIN_GRAPHICS, GIR_DOMAIN_COMPUTE);
    case_back_to_back(env, 2);
    case_back_to_back(env, 3);
    case_shared_transients(env);
    test_sync_points(env);
    test_swapchain(env);
    test_swapchain_context(env);
    test_swapchain_with_an_upload(env);
    test_kept_views(env);
    test_acceleration(env);
    test_ray_tracing(env);
    test_profiler(env);
}

int
main(void) {
    const EnvKind kinds[] = {
        ENV_DYNAMIC_RENDERING,
        ENV_RENDER_PASS,
        ENV_LEGACY,
        ENV_DYNAMIC_RENDERING_SYNC1,
        ENV_LEGACY_NO_TIMELINE,
        ENV_DYNAMIC_RENDERING_NO_TIMELINE,
    };
    Env envs[ARRAY_LEN(kinds)] = {{0}};
    GIR_BOOL is_ready[ARRAY_LEN(kinds)] = {false};
    for (u32 i = 0; i < ARRAY_LEN(kinds); i++) {
        is_ready[i] = env_init(&envs[i], kinds[i]) == 0;
        if (!is_ready[i]) {
            printf("note: env %u cannot run on this machine\n", i);
        }
    }

    // the first environment is the baseline, without it there is nothing to compare against
    if (!is_ready[0]) {
        printf("SKIP: no usable Vulkan instance or device\n");
    } else {
        test_execution_model_bitmask(&envs[0]);
        test_pipeline_registry(&envs[0]);
        for (u32 i = 0; i < ARRAY_LEN(kinds); i++) {
            if (is_ready[i]) {
                test_env(&envs[i]);
            }
        }
    }

    for (u32 i = 0; i < ARRAY_LEN(kinds); i++) {
        env_free(&envs[i]);
    }

    if (validation_errors) {
        fprintf(stderr, "%d validation errors\n", validation_errors);
    }

    return gir_test_failed ? 1 : 0;
}
