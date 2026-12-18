#include "gir/gir_driver.h"
#include "gir/gir_module.h"
#include "gir/gir_vulkan.h"

#include "test.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ARRAY_LEN(a) ((u32)(sizeof(a) / sizeof((a)[0])))

#define ELEMENTS 1000u

static int validation_errors;

static VKAPI_ATTR VkBool32 VKAPI_CALL
debug_callback(
    VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT types,
    const VkDebugUtilsMessengerCallbackDataEXT *data, void *user
) {
    (void)types;
    (void)user;
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
        fprintf(stderr, "validation error: %s\n", data->pMessage);
        ++validation_errors;
        gir_test_failed = 1;
    }

    return VK_FALSE;
}

typedef struct Env Env;
struct Env {
    VkInstance instance;
    VkDebugUtilsMessengerEXT messenger;
    PFN_vkDestroyDebugUtilsMessengerEXT destroy_messenger;
    VkPhysicalDevice physical_device;
    VkDevice device;
    VkQueue queue;
    u32 family;
    GirVulkanFeature features;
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
    for (u32 i = 0; i < len; ++i) {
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
    for (u32 i = 0; i < len; ++i) {
        found |= strcmp(extensions[i].extensionName, name) == 0;
    }

    free(extensions);

    return found;
}

// Picks a device with the required features and a graphics queue, preferring a discrete one.
static GIR_BOOL
pick_device(Env *env, GIR_BOOL *has_bda, GIR_BOOL *has_maintenance4) {
    u32 len = 0;
    vkEnumeratePhysicalDevices(env->instance, &len, GIR_NULLPTR);
    if (len == 0) {
        return false;
    }

    VkPhysicalDevice *devices = calloc(len, sizeof(*devices));
    vkEnumeratePhysicalDevices(env->instance, &len, devices);
    GIR_BOOL found = false;
    GIR_BOOL found_discrete = false;
    for (u32 i = 0; i < len; ++i) {
        VkPhysicalDeviceProperties properties;
        vkGetPhysicalDeviceProperties(devices[i], &properties);
        if (properties.apiVersion < VK_API_VERSION_1_3) {
            continue;
        }

        VkPhysicalDeviceVulkan13Features features13 = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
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
        if (!features12.timelineSemaphore || !features13.synchronization2 ||
            !features13.dynamicRendering) {
            continue;
        }

        u32 families_len = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(devices[i], &families_len, GIR_NULLPTR);
        VkQueueFamilyProperties *families =
            calloc(families_len ? families_len : 1, sizeof(*families));
        vkGetPhysicalDeviceQueueFamilyProperties(devices[i], &families_len, families);
        u32 family = ~0u;
        for (u32 j = 0; j < families_len && family == ~0u; ++j) {
            if (families[j].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
                family = j;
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
        *has_bda = features12.bufferDeviceAddress;
        *has_maintenance4 = features13.maintenance4;
    }

    free(devices);

    return found;
}

// 0: ready, 1: nothing to test with
static int
env_init(Env *env) {
    *env = (Env){0};
    GIR_BOOL has_validation = has_instance_layer("VK_LAYER_KHRONOS_validation");
    const GIR_BOOL has_debug_utils = has_instance_extension(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    if (!has_validation) {
        printf("note: VK_LAYER_KHRONOS_validation is missing, running without validation\n");
    }

    if (!has_debug_utils) {
        printf("note: VK_EXT_debug_utils is missing, running without a messenger\n");
    }

    const char *layers[] = {"VK_LAYER_KHRONOS_validation"};
    const char *extensions[] = {VK_EXT_DEBUG_UTILS_EXTENSION_NAME};
    const VkDebugUtilsMessengerCreateInfoEXT messenger = messenger_info();
    const VkApplicationInfo app = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "test_vulkan",
        .apiVersion = VK_API_VERSION_1_3,
    };
    const VkInstanceCreateInfo instance_info = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pNext = has_debug_utils ? &messenger : GIR_NULLPTR,
        .pApplicationInfo = &app,
        .enabledLayerCount = has_validation ? 1 : 0,
        .ppEnabledLayerNames = layers,
        .enabledExtensionCount = has_debug_utils ? 1 : 0,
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
    if (!pick_device(env, &has_bda, &has_maintenance4)) {
        return 1;
    }

    const f32 priority = 1.0f;
    const VkDeviceQueueCreateInfo queue_info = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = env->family,
        .queueCount = 1,
        .pQueuePriorities = &priority,
    };
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
        .synchronization2 = VK_TRUE,
        .dynamicRendering = VK_TRUE,
        // LocalSizeId, which specialized local sizes compile to
        .maintenance4 = has_maintenance4 ? VK_TRUE : VK_FALSE,
    };
    VkPhysicalDeviceVulkan12Features features12 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
        .pNext = &features13,
        .timelineSemaphore = VK_TRUE,
        .bufferDeviceAddress = has_bda ? VK_TRUE : VK_FALSE,
    };
    const VkDeviceCreateInfo device_info = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .pNext = &features12,
        .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queue_info,
    };
    if (vkCreateDevice(env->physical_device, &device_info, GIR_NULLPTR, &env->device) !=
        VK_SUCCESS) {
        env->device = VK_NULL_HANDLE;

        return 1;
    }

    vkGetDeviceQueue(env->device, env->family, 0, &env->queue);
    if (has_bda) {
        env->features |= GIR_VULKAN_FEATURE_BUFFER_DEVICE_ADDRESS;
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
        .features = env->features,
        .execution_model = model,
    };
}

static GirVulkanContext *
new_context(const Env *env, GirExecutionModel model) {
    const GirVulkanContextInfo info = context_info(env, model);
    GirVulkanContext *context = GIR_NULLPTR;
    const GirResult result = gir_vulkan_context_new(&info, &context);
    CHECK(result == GIR_SUCCESS);
    if (result != GIR_SUCCESS) {
        fprintf(stderr, "gir_vulkan_context_new failed: GirResult %d\n", (int)result);

        return GIR_NULLPTR;
    }

    return context;
}

// Compiles and runs the module, and waits for the device. Reports a failure by its GirResult.
static GIR_BOOL
run_module(
    GirVulkanContext *context, const GirDriver *driver, const GirModule *module, GirValueId root,
    const char *what
) {
    GirProgram *program = gir_module_compile(module, &driver->pipelines, 1, &root);
    CHECK(program != GIR_NULLPTR);
    if (!program) {
        fprintf(stderr, "%s: gir_module_compile failed\n", what);

        return false;
    }

    const GirResult result = gir_execute(program, driver);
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

static GIR_BOOL
make_buffer(
    GirVulkanContext *context, u64 size, GirBufferUsage usage, GirMemoryLocation location,
    GirBuffer *buffer
) {
    const GirBufferInfo info = {.size = size, .usage = usage, .location = location};
    const GirResult result = gir_vulkan_create_buffer(context, &info, buffer);
    CHECK(result == GIR_SUCCESS);
    if (result != GIR_SUCCESS) {
        *buffer = (GirBuffer){0};

        return false;
    }

    CHECK(gir_vulkan_buffer_mapped(buffer) != GIR_NULLPTR);

    return gir_vulkan_buffer_mapped(buffer) != GIR_NULLPTR;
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

    *data = gir_vulkan_buffer_mapped(buffer);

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
    };
    compute->info = (GirPipelineInfo){
        .name = shader,
        .shaders_len = 1,
        .shaders = &compute->shader,
        .bindings_len = bindings_len,
        .bindings = bindings,
        .push_constant_size = push_constant_size,
        .local_size = {local_size[0], local_size[1], local_size[2]},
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
        .stages = GIR_SHADER_STAGE_COMPUTE,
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

// ---------------------------------------------------------------------------------------------

static void
test_execution_model_bitmask(const Env *env) {
    const GirExecutionModel invalid[] = {
        GIR_EXECUTION_MODEL_DYNAMIC_RENDERING | GIR_EXECUTION_MODEL_RENDER_PASS |
            GIR_EXECUTION_MODEL_DESCRIPTOR_SETS,
        GIR_EXECUTION_MODEL_DESCRIPTOR_SETS,
        GIR_EXECUTION_MODEL_DYNAMIC_RENDERING,
    };
    for (u32 i = 0; i < ARRAY_LEN(invalid); ++i) {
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
    compute_load(&compute, "add", bindings, 1, sizeof(AddPush), LOCAL_64);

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
    GirPipelineInfo info = compute.info;
    info.local_size[1] = 0;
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
    info = compute.info;
    info.bindings = &array;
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

// Verifies values[i] == i + add below count, and tail afterwards.
static void
check_added(const u32 *values, u32 len, u32 count, u32 add, u32 tail, const char *what) {
    u32 wrong = 0;
    for (u32 i = 0; i < len; ++i) {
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

// Adds a push constant to the first ELEMENTS values of a longer buffer, dispatched in four ways.
static void
run_add(const Env *env, GirExecutionModel model, DispatchKind kind, const char *what) {
    GirVulkanContext *context = new_context(env, model);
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
        is_specialized ? "add_spec" : "add",
        bindings,
        1,
        sizeof(AddPush),
        LOCAL_64
    );
    if (is_specialized) {
        compute.info.local_size_spec_mask = 1;
        compute.info.local_size_spec_ids[0] = 0;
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
        for (u32 i = 0; i < len; ++i) {
            values[i] = i < ELEMENTS ? i : tail;
        }

        if (groups) {
            groups[0] = (ELEMENTS + 63) / 64;
            groups[1] = 1;
            groups[2] = 1;
        }

        const AddPush push = {.add = 7, .count = ELEMENTS};
        GirModule *module = gir_module_new();
        const GirValueId value = gir_import_buffer(module, &buffer, GIR_ACCESS_NONE);
        GirResourceAccess attachments[2] = {{value, GIR_ACCESS_COMPUTE_RW}};
        u32 attachments_len = 1;
        if (groups) {
            attachments[1] = (GirResourceAccess){
                gir_import_buffer(module, &indirect, GIR_ACCESS_NONE),
                GIR_ACCESS_INDIRECT_READ
            };
            attachments_len = 2;
        }

        gir_begin_compute(module, attachments, attachments_len);
        gir_bind_compute_pipeline(module, pipeline);
        gir_bind_buffer(module, 0, 0, value);
        gir_push_constant_bytes(module, 0, sizeof(push), &push);
        if (is_specialized) {
            const GirSpecValue size = {.kind = GIR_SPEC_VALUE_U32, .u32 = 128};
            gir_specialize(module, 0, &size);
        }

        switch (kind) {
        case DISPATCH_GROUPS:
            gir_dispatch(module, GIR_COUNT((ELEMENTS + 63) / 64), GIR_COUNT(1), GIR_COUNT(1));
            break;
        case DISPATCH_INDIRECT: gir_dispatch_indirect(module, attachments[1].resource, 0); break;
        default:
            gir_dispatch_invocations(module, GIR_COUNT(ELEMENTS), GIR_COUNT(1), GIR_COUNT(1));
            break;
        }

        GirValueId ends[2];
        gir_end_compute(module, ends);
        if (run_module(context, &driver, module, ends[0], what)) {
            check_added(values, len, ELEMENTS, push.add, tail, what);
        }

        gir_module_free(module);
    }

    if (groups) {
        gir_vulkan_destroy_buffer(context, &indirect);
    }

    if (values) {
        gir_vulkan_destroy_buffer(context, &buffer);
    }

    if (pipeline != GIR_INVALID_PIPELINE) {
        driver.destroy_pipeline(driver.user, pipeline);
    }

    compute_free(&compute);
    gir_vulkan_context_free(context);
}

static void
test_compute_dispatch(const Env *env) {
    run_add(env, GIR_EXECUTION_MODEL_NONE, DISPATCH_INVOCATIONS, "invocations, default model");
    run_add(
        env,
        GIR_EXECUTION_MODEL_RENDER_PASS | GIR_EXECUTION_MODEL_DESCRIPTOR_SETS,
        DISPATCH_INVOCATIONS,
        "invocations, render pass model"
    );
}

static void
test_explicit_groups(const Env *env) {
    run_add(env, GIR_EXECUTION_MODEL_NONE, DISPATCH_GROUPS, "explicit groups");
}

static void
test_specialized_local_size(const Env *env) {
    run_add(env, GIR_EXECUTION_MODEL_NONE, DISPATCH_SPECIALIZED, "specialized local size");
}

static void
test_indirect_dispatch(const Env *env) {
    run_add(env, GIR_EXECUTION_MODEL_NONE, DISPATCH_INDIRECT, "indirect dispatch");
}

#define IMAGE_SIZE 16u

static void
test_storage_image(const Env *env) {
    GirVulkanContext *context = new_context(env, GIR_EXECUTION_MODEL_NONE);
    if (!context) {
        return;
    }

    const GirDriver driver = gir_vulkan_driver(context);
    const GirDescriptorBinding bindings[] = {
        binding(0, 0, GIR_DESCRIPTOR_TYPE_STORAGE_IMAGE, GIR_DESCRIPTOR_USAGE_READ_WRITE),
    };
    const u32 local_size[3] = {8, 8, 1};
    Compute compute;
    compute_load(&compute, "image", bindings, 1, 0, local_size);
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
        u8 *pixels = gir_vulkan_buffer_mapped(&buffer);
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
        const GirValueId image = gir_transient_image(module, &image_info);
        const GirValueId output = gir_import_buffer(module, &buffer, GIR_ACCESS_NONE);
        const GirResourceAccess attachments[] = {{image, GIR_ACCESS_COMPUTE_RW}};
        gir_begin_compute(module, attachments, 1);
        gir_bind_compute_pipeline(module, pipeline);
        gir_bind_image(module, 0, 0, image);
        gir_dispatch_invocations(module, GIR_COUNT(IMAGE_SIZE), GIR_COUNT(IMAGE_SIZE), GIR_COUNT(1));
        GirValueId written;
        gir_end_compute(module, &written);
        const GirValueId copied = gir_copy_image_to_buffer(module, written, output);
        if (run_module(context, &driver, module, copied, "storage image")) {
            u32 wrong = 0;
            for (u32 y = 0; y < IMAGE_SIZE; ++y) {
                for (u32 x = 0; x < IMAGE_SIZE; ++x) {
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
        gir_vulkan_destroy_buffer(context, &buffer);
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

// A set of storage buffers at bindings 0..buffers_len, written by the user with raw Vulkan.
static GIR_BOOL
user_set_new(const Env *env, const GirBuffer *buffers, u32 buffers_len, UserSet *out) {
    *out = (UserSet){0};
    VkDescriptorSetLayoutBinding layout_bindings[2];
    VkDescriptorBufferInfo infos[2];
    VkWriteDescriptorSet writes[2];
    for (u32 i = 0; i < buffers_len; ++i) {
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

    for (u32 i = 0; i < buffers_len; ++i) {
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
        compute_load(&compute, "bindless_mixed", bindings, 2, sizeof(u32), LOCAL_64);
        compute.info.has_bindless_set = true;
        compute.info.bindless_set = 1;
        compute.info.bindless = external_set(&user);
        CHECK(driver->create_pipeline(driver->user, &compute.info, &pipeline) == GIR_SUCCESS);
    }

    if (pipeline != GIR_INVALID_PIPELINE) {
        u32 set = 0;
        CHECK(driver->pipelines.bindless_set(driver->pipelines.user, pipeline, &set));
        CHECK(set == 1);

        for (u32 i = 0; i < BINDLESS_ELEMENTS; ++i) {
            src_data[i] = i + 3;
            dst_data[i] = 0;
        }

        GirModule *module = gir_module_new();
        const GirValueId value = gir_import_buffer(module, &dst, GIR_ACCESS_NONE);
        const GirResourceAccess attachments[] = {{value, GIR_ACCESS_COMPUTE_RW}};
        const u32 count = BINDLESS_ELEMENTS;
        gir_begin_compute(module, attachments, 1);
        gir_bind_compute_pipeline(module, pipeline);
        gir_bind_buffer(module, 0, 0, value);
        gir_push_constant_bytes(module, 0, sizeof(count), &count);
        gir_dispatch_invocations(module, GIR_COUNT(BINDLESS_ELEMENTS), GIR_COUNT(1), GIR_COUNT(1));
        GirValueId end;
        gir_end_compute(module, &end);
        if (run_module(context, driver, module, end, "bindless mixed with descriptor sets")) {
            u32 wrong = 0;
            for (u32 i = 0; i < BINDLESS_ELEMENTS; ++i) {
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
        gir_vulkan_destroy_buffer(context, &dst);
    }

    if (has_src) {
        gir_vulkan_destroy_buffer(context, &src);
    }
}

// Every descriptor is in the user's set and the pass binds nothing. dst is only an attachment, so
// the graph knows the pass writes it.
static void
bindless_only(const Env *env, GirVulkanContext *context, const GirDriver *driver) {
    GirBuffer buffers[2] = {{0}, {0}};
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
        compute_load(&compute, "bindless_only", bindings, 2, 0, LOCAL_64);
        compute.info.has_bindless_set = true;
        compute.info.bindless_set = 1;
        compute.info.bindless = external_set(&user);
        CHECK(driver->create_pipeline(driver->user, &compute.info, &pipeline) == GIR_SUCCESS);
    }

    if (pipeline != GIR_INVALID_PIPELINE) {
        for (u32 i = 0; i < 64; ++i) {
            data[0][i] = 100 + i;
            data[1][i] = 0;
        }

        GirModule *module = gir_module_new();
        const GirValueId value = gir_import_buffer(module, &buffers[1], GIR_ACCESS_NONE);
        const GirResourceAccess attachments[] = {{value, GIR_ACCESS_COMPUTE_RW}};
        gir_begin_compute(module, attachments, 1);
        gir_bind_compute_pipeline(module, pipeline);
        gir_dispatch(module, GIR_COUNT(1), GIR_COUNT(1), GIR_COUNT(1));
        GirValueId end;
        gir_end_compute(module, &end);
        if (run_module(context, driver, module, end, "bindless only")) {
            u32 wrong = 0;
            for (u32 i = 0; i < 64; ++i) {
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
        gir_vulkan_destroy_buffer(context, &buffers[1]);
    }

    if (has_src) {
        gir_vulkan_destroy_buffer(context, &buffers[0]);
    }
}

static void
test_bindless(const Env *env) {
    GirVulkanContext *context = new_context(
        env,
        GIR_EXECUTION_MODEL_DYNAMIC_RENDERING | GIR_EXECUTION_MODEL_DESCRIPTOR_SETS |
            GIR_EXECUTION_MODEL_BINDLESS
    );
    if (!context) {
        return;
    }

    const GirDriver driver = gir_vulkan_driver(context);
    bindless_mixed(env, context, &driver);
    bindless_only(env, context, &driver);
    gir_vulkan_context_free(context);
}

int
main(void) {
    Env env;
    if (env_init(&env) != 0) {
        printf("SKIP: no usable Vulkan instance or device\n");
        env_free(&env);

        return 0;
    }

    test_execution_model_bitmask(&env);
    test_pipeline_registry(&env);
    test_compute_dispatch(&env);
    test_explicit_groups(&env);
    test_specialized_local_size(&env);
    test_indirect_dispatch(&env);
    test_storage_image(&env);
    test_bindless(&env);
    env_free(&env);
    if (validation_errors) {
        fprintf(stderr, "%d validation errors\n", validation_errors);
    }

    return gir_test_failed ? 1 : 0;
}
