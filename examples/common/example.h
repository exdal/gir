#ifndef GIR_EXAMPLE_H
#define GIR_EXAMPLE_H

#define GLFW_INCLUDE_NONE
#include "gir/gir.h"
#include "gir/gir_vulkan.h"

#include <GLFW/glfw3.h>

// a window, a Vulkan device, a gir context and a swapchain, so an example is only the frame
typedef struct Example Example;
struct Example {
    GLFWwindow *window;
    VkInstance instance;
    VkDebugUtilsMessengerEXT messenger;
    VkSurfaceKHR surface;
    VkPhysicalDevice physical_device;
    VkDevice device;
    VkQueue queue;
    u32 family;

    GirVulkanContext *vulkan;
    GirDriver driver;
    GirContext *context;

    VkSwapchainKHR vk_swapchain;
    GirExternalSwapchain swapchain;
    GirExtent2D extent;
    GirFormat format;

    // set by the framebuffer callback and by out of date presents
    GIR_BOOL needs_resize;
    GIR_BOOL has_swapchain;
};

GIR_BOOL example_init(Example *example, const char *title, u32 width, u32 height);
void example_shutdown(Example *example);

GIR_BOOL example_should_close(const Example *example);
// polls events, recreates the swapchain if needed, and begins the context's frame
// false means skip this frame (minimized, or the frame failed to begin)
GIR_BOOL example_begin_frame(Example *example, GirModule **module);
// submits the frame, and flags the swapchain for recreation when it is out of date
GIR_BOOL example_end_frame(Example *example);

// reads a .spv file into a malloc'd, 4-byte aligned buffer the caller frees, null on failure
// path is usually GIR_EXAMPLE_SHADER_DIR "/name.spv", which the build defines for each example
u32 *example_load_spirv(const char *path, usize *size);

#endif
