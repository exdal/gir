#include "example.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef NDEBUG
#define EXAMPLE_VALIDATION 1
#else
#define EXAMPLE_VALIDATION 0
#endif

static VKAPI_ATTR VkBool32 VKAPI_CALL
debug_callback(
    VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT types,
    const VkDebugUtilsMessengerCallbackDataEXT *data, void *user
) {
    (void)types;
    (void)user;
    const char *label = severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT     ? "error"
                        : severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT ? "warning"
                                                                                     : "info";
    fprintf(stderr, "vulkan %s: %s\n", label, data->pMessage);

    return VK_FALSE;
}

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
    u32 count = 0;
    vkEnumerateInstanceLayerProperties(&count, GIR_NULLPTR);
    VkLayerProperties *layers = malloc((count ? count : 1) * sizeof(VkLayerProperties));
    vkEnumerateInstanceLayerProperties(&count, layers);
    GIR_BOOL found = false;
    for (u32 i = 0; i < count; i++) {
        found = found || strcmp(layers[i].layerName, name) == 0;
    }

    free(layers);

    return found;
}

static GIR_BOOL
has_instance_extension(const char *name) {
    u32 count = 0;
    vkEnumerateInstanceExtensionProperties(GIR_NULLPTR, &count, GIR_NULLPTR);
    VkExtensionProperties *extensions = malloc((count ? count : 1) * sizeof(VkExtensionProperties));
    vkEnumerateInstanceExtensionProperties(GIR_NULLPTR, &count, extensions);
    GIR_BOOL found = false;
    for (u32 i = 0; i < count; i++) {
        found = found || strcmp(extensions[i].extensionName, name) == 0;
    }

    free(extensions);

    return found;
}

static GIR_BOOL
has_device_extension(VkPhysicalDevice device, const char *name) {
    u32 count = 0;
    vkEnumerateDeviceExtensionProperties(device, GIR_NULLPTR, &count, GIR_NULLPTR);
    VkExtensionProperties *extensions = malloc((count ? count : 1) * sizeof(VkExtensionProperties));
    vkEnumerateDeviceExtensionProperties(device, GIR_NULLPTR, &count, extensions);
    GIR_BOOL found = false;
    for (u32 i = 0; i < count; i++) {
        found = found || strcmp(extensions[i].extensionName, name) == 0;
    }

    free(extensions);

    return found;
}

static void
framebuffer_size_callback(GLFWwindow *window, int width, int height) {
    (void)width;
    (void)height;
    Example *example = glfwGetWindowUserPointer(window);
    example->needs_resize = true;
}

static GIR_BOOL
create_instance(Example *example) {
    u32 glfw_count = 0;
    const char **glfw_extensions = glfwGetRequiredInstanceExtensions(&glfw_count);
    if (!glfw_extensions) {
        fprintf(stderr, "example: GLFW found no Vulkan surface extensions\n");

        return false;
    }

    const char *extensions[8];
    u32 extensions_len = 0;
    for (u32 i = 0; i < glfw_count && extensions_len < 6; i++) {
        extensions[extensions_len++] = glfw_extensions[i];
    }

    const char *layers[] = {"VK_LAYER_KHRONOS_validation"};
    const GIR_BOOL has_validation =
        EXAMPLE_VALIDATION && has_instance_layer("VK_LAYER_KHRONOS_validation");
    const GIR_BOOL has_debug_utils =
        EXAMPLE_VALIDATION && has_instance_extension(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    if (EXAMPLE_VALIDATION && !has_validation) {
        fprintf(stderr, "example: note: VK_LAYER_KHRONOS_validation is missing\n");
    }

    if (has_debug_utils) {
        extensions[extensions_len++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    }

    const VkDebugUtilsMessengerCreateInfoEXT messenger = messenger_info();
    const VkApplicationInfo app = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "gir example",
        .apiVersion = VK_API_VERSION_1_3,
    };
    const VkInstanceCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        // also covers instance creation and destruction
        .pNext = has_debug_utils ? &messenger : GIR_NULLPTR,
        .pApplicationInfo = &app,
        .enabledLayerCount = has_validation ? 1 : 0,
        .ppEnabledLayerNames = layers,
        .enabledExtensionCount = extensions_len,
        .ppEnabledExtensionNames = extensions,
    };
    if (vkCreateInstance(&info, GIR_NULLPTR, &example->instance) != VK_SUCCESS) {
        fprintf(stderr, "example: vkCreateInstance failed, is a Vulkan 1.3 driver installed?\n");
        example->instance = VK_NULL_HANDLE;

        return false;
    }

    if (has_debug_utils) {
        const PFN_vkCreateDebugUtilsMessengerEXT create_messenger =
            (PFN_vkCreateDebugUtilsMessengerEXT)
                vkGetInstanceProcAddr(example->instance, "vkCreateDebugUtilsMessengerEXT");
        if (create_messenger) {
            create_messenger(example->instance, &messenger, GIR_NULLPTR, &example->messenger);
        }
    }

    return true;
}

// the first graphics queue family that presents to the surface, or ~0u
static u32
find_family(VkPhysicalDevice device, VkSurfaceKHR surface) {
    u32 count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(device, &count, GIR_NULLPTR);
    VkQueueFamilyProperties *families = malloc((count ? count : 1) * sizeof(*families));
    vkGetPhysicalDeviceQueueFamilyProperties(device, &count, families);
    u32 found = ~0u;
    for (u32 i = 0; i < count && found == ~0u; i++) {
        VkBool32 can_present = VK_FALSE;
        vkGetPhysicalDeviceSurfaceSupportKHR(device, i, surface, &can_present);
        if ((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && can_present) {
            found = i;
        }
    }

    free(families);

    return found;
}

static GIR_BOOL
pick_device(Example *example) {
    u32 count = 0;
    vkEnumeratePhysicalDevices(example->instance, &count, GIR_NULLPTR);
    if (count == 0) {
        fprintf(stderr, "example: no Vulkan device found\n");

        return false;
    }

    VkPhysicalDevice *devices = malloc(count * sizeof(*devices));
    vkEnumeratePhysicalDevices(example->instance, &count, devices);
    GIR_BOOL found = false;
    GIR_BOOL found_discrete = false;
    for (u32 i = 0; i < count; i++) {
        VkPhysicalDeviceProperties properties;
        vkGetPhysicalDeviceProperties(devices[i], &properties);
        const GIR_BOOL is_discrete = properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
        const u32 family = find_family(devices[i], example->surface);
        if (properties.apiVersion < VK_API_VERSION_1_3 || family == ~0u ||
            !has_device_extension(devices[i], VK_KHR_SWAPCHAIN_EXTENSION_NAME) ||
            (found && (found_discrete || !is_discrete))) {
            continue;
        }

        found = true;
        found_discrete = is_discrete;
        example->physical_device = devices[i];
        example->family = family;
    }

    free(devices);
    if (!found) {
        fprintf(
            stderr,
            "example: no Vulkan 1.3 device with a graphics queue that presents and "
            "VK_KHR_swapchain\n"
        );
    }

    return found;
}

static GIR_BOOL
create_device(Example *example) {
    const f32 priority = 1.0f;
    const VkDeviceQueueCreateInfo queue_info = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = example->family,
        .queueCount = 1,
        .pQueuePriorities = &priority,
    };
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
        .synchronization2 = VK_TRUE,
        .dynamicRendering = VK_TRUE,
    };
    VkPhysicalDeviceVulkan12Features features12 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
        .pNext = &features13,
        .timelineSemaphore = VK_TRUE,
        .bufferDeviceAddress = VK_TRUE,
    };
    const char *extensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    const VkDeviceCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .pNext = &features12,
        .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queue_info,
        .enabledExtensionCount = 1,
        .ppEnabledExtensionNames = extensions,
    };
    if (vkCreateDevice(example->physical_device, &info, GIR_NULLPTR, &example->device) !=
        VK_SUCCESS) {
        fprintf(stderr, "example: vkCreateDevice failed, the device lacks a required feature\n");
        example->device = VK_NULL_HANDLE;

        return false;
    }

    vkGetDeviceQueue(example->device, example->family, 0, &example->queue);

    return true;
}

// the formats gir has an enumerator for, GIR_FORMAT_UNDEFINED otherwise
static GirFormat
gir_format_of(VkFormat format) {
    switch (format) {
    case VK_FORMAT_B8G8R8A8_UNORM: return GIR_FORMAT_BGRA8_UNORM;
    case VK_FORMAT_B8G8R8A8_SRGB: return GIR_FORMAT_BGRA8_SRGB;
    case VK_FORMAT_R8G8B8A8_UNORM: return GIR_FORMAT_RGBA8_UNORM;
    case VK_FORMAT_R8G8B8A8_SRGB: return GIR_FORMAT_RGBA8_SRGB;
    default: return GIR_FORMAT_UNDEFINED;
    }
}

static GIR_BOOL
create_swapchain(Example *example) {
    VkSurfaceCapabilitiesKHR caps;
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(example->physical_device, example->surface, &caps);
    u32 format_count = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(
        example->physical_device,
        example->surface,
        &format_count,
        GIR_NULLPTR
    );
    VkSurfaceFormatKHR *formats = malloc((format_count ? format_count : 1) * sizeof(*formats));
    vkGetPhysicalDeviceSurfaceFormatsKHR(
        example->physical_device,
        example->surface,
        &format_count,
        formats
    );
    if (format_count == 0) {
        fprintf(stderr, "example: the surface has no formats\n");
        free(formats);

        return false;
    }

    VkSurfaceFormatKHR chosen = formats[0];
    for (u32 i = 0; i < format_count; i++) {
        if (formats[i].format == VK_FORMAT_B8G8R8A8_UNORM &&
            formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            chosen = formats[i];
            break;
        }
    }

    free(formats);
    const GirFormat format = gir_format_of(chosen.format);
    if (format == GIR_FORMAT_UNDEFINED) {
        fprintf(stderr, "example: surface format %d has no gir format\n", (int)chosen.format);

        return false;
    }

    VkExtent2D extent = caps.currentExtent;
    if (extent.width == 0xFFFFFFFFu) {
        int width = 0;
        int height = 0;
        glfwGetFramebufferSize(example->window, &width, &height);
        extent.width = (u32)width;
        extent.height = (u32)height;
        extent.width =
            extent.width < caps.minImageExtent.width ? caps.minImageExtent.width : extent.width;
        extent.width =
            extent.width > caps.maxImageExtent.width ? caps.maxImageExtent.width : extent.width;
        extent.height =
            extent.height < caps.minImageExtent.height ? caps.minImageExtent.height : extent.height;
        extent.height =
            extent.height > caps.maxImageExtent.height ? caps.maxImageExtent.height : extent.height;
    }

    u32 image_count = caps.minImageCount > 3 ? caps.minImageCount : 3;
    if (caps.maxImageCount != 0 && image_count > caps.maxImageCount) {
        image_count = caps.maxImageCount;
    }

    const VkImageUsageFlags usage =
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    const VkSwapchainCreateInfoKHR info = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .surface = example->surface,
        .minImageCount = image_count,
        .imageFormat = chosen.format,
        .imageColorSpace = chosen.colorSpace,
        .imageExtent = extent,
        .imageArrayLayers = 1,
        .imageUsage = usage,
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .preTransform = caps.currentTransform,
        .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
        .presentMode = VK_PRESENT_MODE_FIFO_KHR,
        .clipped = VK_TRUE,
    };
    if (vkCreateSwapchainKHR(example->device, &info, GIR_NULLPTR, &example->vk_swapchain) !=
        VK_SUCCESS) {
        fprintf(stderr, "example: vkCreateSwapchainKHR failed\n");
        example->vk_swapchain = VK_NULL_HANDLE;

        return false;
    }

    example->extent = (GirExtent2D){extent.width, extent.height};
    example->format = format;
    const GirVulkanSwapchainInfo import_info = {
        .swapchain = example->vk_swapchain,
        .format = format,
        .extent = example->extent,
        .layer_count = 1,
        .usage = GIR_IMAGE_USAGE_COLOR_ATTACHMENT | GIR_IMAGE_USAGE_TRANSFER_DST,
    };
    if (gir_vulkan_import_swapchain(example->vulkan, &import_info, &example->swapchain) !=
        GIR_SUCCESS) {
        fprintf(stderr, "example: gir_vulkan_import_swapchain failed\n");
        vkDestroySwapchainKHR(example->device, example->vk_swapchain, GIR_NULLPTR);
        example->vk_swapchain = VK_NULL_HANDLE;

        return false;
    }

    example->has_swapchain = true;

    return true;
}

static void
destroy_swapchain(Example *example) {
    if (!example->has_swapchain) {
        return;
    }

    // waits for idle, then the swapchain is ours to destroy
    gir_vulkan_release_swapchain(example->vulkan, &example->swapchain);
    vkDestroySwapchainKHR(example->device, example->vk_swapchain, GIR_NULLPTR);
    example->vk_swapchain = VK_NULL_HANDLE;
    example->has_swapchain = false;
}

// false while the window is minimized
static GIR_BOOL
recreate_swapchain(Example *example) {
    int width = 0;
    int height = 0;
    glfwGetFramebufferSize(example->window, &width, &height);
    while (width == 0 || height == 0) {
        if (glfwWindowShouldClose(example->window)) {
            return false;
        }

        glfwWaitEvents();
        glfwGetFramebufferSize(example->window, &width, &height);
    }

    destroy_swapchain(example);
    example->needs_resize = false;

    return create_swapchain(example);
}

GIR_BOOL
example_init(Example *example, const char *title, u32 width, u32 height) {
    *example = (Example){0};
    if (!glfwInit()) {
        fprintf(stderr, "example: glfwInit failed\n");

        return false;
    }

    if (!glfwVulkanSupported()) {
        fprintf(stderr, "example: GLFW found no Vulkan loader\n");
        example_shutdown(example);

        return false;
    }

    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    example->window = glfwCreateWindow((int)width, (int)height, title, GIR_NULLPTR, GIR_NULLPTR);
    if (!example->window) {
        fprintf(stderr, "example: glfwCreateWindow failed\n");
        example_shutdown(example);

        return false;
    }

    glfwSetWindowUserPointer(example->window, example);
    glfwSetFramebufferSizeCallback(example->window, framebuffer_size_callback);

    if (!create_instance(example)) {
        example_shutdown(example);

        return false;
    }

    if (glfwCreateWindowSurface(example->instance, example->window, GIR_NULLPTR, &example->surface) !=
        VK_SUCCESS) {
        fprintf(stderr, "example: glfwCreateWindowSurface failed\n");
        example->surface = VK_NULL_HANDLE;
        example_shutdown(example);

        return false;
    }

    if (!pick_device(example) || !create_device(example)) {
        example_shutdown(example);

        return false;
    }

    GirVulkanFeature features =
        GIR_VULKAN_FEATURE_SYNCHRONIZATION_2 | GIR_VULKAN_FEATURE_TIMELINE_SEMAPHORE |
        GIR_VULKAN_FEATURE_RENDER_PASS_2 | GIR_VULKAN_FEATURE_BUFFER_DEVICE_ADDRESS;
    if (example->messenger) {
        features |= GIR_VULKAN_FEATURE_DEBUG_UTILS;
    }

    const GirVulkanContextInfo info = {
        .instance = example->instance,
        .physical_device = example->physical_device,
        .device = example->device,
        .get_instance_proc_addr = vkGetInstanceProcAddr,
        .graphics = {example->queue, example->family},
        .features = features,
        .execution_model = GIR_EXECUTION_MODEL_NONE,
    };
    if (gir_vulkan_context_new(&info, &example->vulkan) != GIR_SUCCESS) {
        fprintf(stderr, "example: gir_vulkan_context_new failed\n");
        example->vulkan = GIR_NULLPTR;
        example_shutdown(example);

        return false;
    }

    example->driver = gir_vulkan_driver(example->vulkan);
    example->context = gir_context_new(&example->driver);
    if (!example->context) {
        fprintf(stderr, "example: gir_context_new failed\n");
        example_shutdown(example);

        return false;
    }

    if (!create_swapchain(example)) {
        example_shutdown(example);

        return false;
    }

    return true;
}

void
example_shutdown(Example *example) {
    if (example->context) {
        gir_context_free(example->context);
        example->context = GIR_NULLPTR;
    }

    destroy_swapchain(example);
    if (example->vulkan) {
        gir_vulkan_context_free(example->vulkan);
        example->vulkan = GIR_NULLPTR;
    }

    if (example->device) {
        vkDestroyDevice(example->device, GIR_NULLPTR);
        example->device = VK_NULL_HANDLE;
    }

    if (example->surface) {
        vkDestroySurfaceKHR(example->instance, example->surface, GIR_NULLPTR);
        example->surface = VK_NULL_HANDLE;
    }

    if (example->messenger) {
        const PFN_vkDestroyDebugUtilsMessengerEXT destroy_messenger =
            (PFN_vkDestroyDebugUtilsMessengerEXT)
                vkGetInstanceProcAddr(example->instance, "vkDestroyDebugUtilsMessengerEXT");
        if (destroy_messenger) {
            destroy_messenger(example->instance, example->messenger, GIR_NULLPTR);
        }

        example->messenger = VK_NULL_HANDLE;
    }

    if (example->instance) {
        vkDestroyInstance(example->instance, GIR_NULLPTR);
        example->instance = VK_NULL_HANDLE;
    }

    if (example->window) {
        glfwDestroyWindow(example->window);
        example->window = GIR_NULLPTR;
    }

    glfwTerminate();
}

GIR_BOOL
example_should_close(const Example *example) {
    return glfwWindowShouldClose(example->window) != 0;
}

GIR_BOOL
example_begin_frame(Example *example, GirModule **module) {
    glfwPollEvents();
    if (example->needs_resize || !example->has_swapchain) {
        if (!recreate_swapchain(example)) {
            return false;
        }
    }

    const GirResult result = gir_begin(example->context, module);
    if (result != GIR_SUCCESS) {
        fprintf(stderr, "example: gir_begin failed (%d)\n", (int)result);

        return false;
    }

    return true;
}

GIR_BOOL
example_end_frame(Example *example) {
    const GirResult result = gir_submit(example->context, GIR_NULLPTR);
    if (result == GIR_ERROR_OUT_OF_DATE || result == GIR_SUBOPTIMAL) {
        example->needs_resize = true;

        return true;
    }

    if (result != GIR_SUCCESS) {
        fprintf(stderr, "example: gir_submit failed (%d)\n", (int)result);

        return false;
    }

    return true;
}

u32 *
example_load_spirv(const char *path, usize *size) {
    FILE *file = fopen(path, "rb");
    if (!file) {
        fprintf(stderr, "example: cannot open %s\n", path);

        return GIR_NULLPTR;
    }

    fseek(file, 0, SEEK_END);
    const long length = ftell(file);
    fseek(file, 0, SEEK_SET);
    if (length <= 0 || length % 4 != 0) {
        fprintf(stderr, "example: %s is not SPIR-V\n", path);
        fclose(file);

        return GIR_NULLPTR;
    }

    // malloc is aligned for u32
    u32 *code = malloc((usize)length);
    const usize read = fread(code, 1, (usize)length, file);
    fclose(file);
    if (read != (usize)length) {
        fprintf(stderr, "example: cannot read %s\n", path);
        free(code);

        return GIR_NULLPTR;
    }

    *size = (usize)length;

    return code;
}
