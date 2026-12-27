#include "base/gir_arena.h"
#include "base/gir_os.h"
#include "drivers/webgpu/gir_wgsl.h"
#include "gir/gir.h"
#include "gir/gir_webgpu.h"

#include "test.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__linux__)
#include <dlfcn.h>
#endif

#define ARRAY_LEN(a) ((u32)(sizeof(a) / sizeof((a)[0])))

#define ELEMENTS 1000u
#define SIZE     64u
// what CTest takes for a skipped test, unless GIR_REQUIRE_WEBGPU_TESTS makes it a failed one
#define SKIPPED 77

static int webgpu_errors;
// what is under test, named in WebGPU's messages
static const char *current_test = "setup";

// the parser

static const char PARSED[] =
    "// @group(9) @binding(9) var<uniform> not_this: f32;\n"
    "/* nor /* a nested */ @group(8) @binding(8) var a: sampler; */\n"
    "enable f16;\n"
    "requires readonly_and_readwrite_storage_textures, immediate_address_space;\n"
    "alias Color = vec4<f32>;\n"
    "alias Image = texture_2d<f32>;\n"
    "struct Globals { @size(32) tint: Color, scale: array<vec4<f32>, 4>, }\n"
    "struct Out { @location(0) color: vec4<f32>, @builtin(position) at: vec4<f32>, }\n"
    "@group(0) @binding(0x1) var<uniform> globals: Globals;\n"
    "@binding(2u) @group(0) var<storage> read_only: array<u32>;\n"
    "@group(0) @binding(3) var<storage, read_write> written: array<u32>;\n"
    "@group(1) @binding(0) var filtered: Image;\n"
    "@group(1) @binding(1) var linear: sampler;\n"
    "@group(1) @binding(2) var shadow: sampler_comparison;\n"
    "@group(1) @binding(3) var loaded: texture_2d<f32>;\n"
    "@group(1) @binding(4) var target_image: texture_storage_2d_array<rgba8unorm, write>;\n"
    "@group(1) @binding(5) var depth: texture_depth_cube;\n"
    "@group(1) @binding(6) var many: texture_multisampled_2d<u32>;\n"
    "@id(7) override count: u32 = 1u << 2u;\n"
    "override unnamed: f32 = 1.0e-3;\n"
    "const LIMIT = 0x1.8p+3;\n"
    "var<immediate> push: Color;\n"
    "fn helper(a: f32) -> f32 { return a; }\n"
    "@vertex fn vertex(@builtin(vertex_index) i: u32) -> Out {\n"
    "    var out: Out;\n"
    "    if (i > 1u) { return out; }\n"
    "    out.color = push * textureLoad((loaded), vec2<i32>(0), 0);\n"
    "    return out;\n"
    "}\n"
    "@vertex fn direct() -> @builtin(position) vec4<f32> { return vec4<f32>(helper(1.0)); }\n"
    "@fragment fn fragment() -> @location(0) vec4<f32> {\n"
    "    return textureSample((filtered), (linear), vec2<f32>(0.5));\n"
    "}\n"
    "@compute @workgroup_size(8, 8) fn main() { written[0] = read_only[0]; }\n";

static u32
count_of(const char *text, const char *word) {
    u32 count = 0;
    for (const char *at = strstr(text, word); at; at = strstr(at + 1, word)) {
        count++;
    }

    return count;
}

static void
test_parse_bindings(const GirWgslModule *module) {
    CHECK(module->bindings.len == 10);
    CHECK(!gir_wgsl_find_binding(module, 9, 9) && !gir_wgsl_find_binding(module, 8, 8));
    const GirWgslBinding *found[10];
    const u32 at[10][2] =
        {{0, 1}, {0, 2}, {0, 3}, {1, 0}, {1, 1}, {1, 2}, {1, 3}, {1, 4}, {1, 5}, {1, 6}};
    for (u32 i = 0; i < 10; i++) {
        found[i] = gir_wgsl_find_binding(module, at[i][0], at[i][1]);
        CHECK(found[i] != GIR_NULLPTR);
        if (!found[i]) {
            return;
        }
    }

    CHECK(found[0]->entry.buffer.type == WGPUBufferBindingType_Uniform);
    CHECK(found[1]->entry.buffer.type == WGPUBufferBindingType_ReadOnlyStorage);
    CHECK(found[2]->entry.buffer.type == WGPUBufferBindingType_Storage);
    CHECK(found[3]->entry.texture.sampleType == WGPUTextureSampleType_Float);
    CHECK(found[3]->entry.texture.viewDimension == WGPUTextureViewDimension_2D);
    CHECK(found[4]->entry.sampler.type == WGPUSamplerBindingType_Filtering);
    CHECK(found[5]->entry.sampler.type == WGPUSamplerBindingType_Comparison);
    // only ever loaded from
    CHECK(found[6]->entry.texture.sampleType == WGPUTextureSampleType_UnfilterableFloat);
    CHECK(found[7]->entry.storageTexture.access == WGPUStorageTextureAccess_WriteOnly);
    CHECK(found[7]->entry.storageTexture.format == WGPUTextureFormat_RGBA8Unorm);
    CHECK(found[7]->entry.storageTexture.viewDimension == WGPUTextureViewDimension_2DArray);
    CHECK(found[8]->entry.texture.sampleType == WGPUTextureSampleType_Depth);
    CHECK(found[8]->entry.texture.viewDimension == WGPUTextureViewDimension_Cube);
    CHECK(found[9]->entry.texture.sampleType == WGPUTextureSampleType_Uint);
    CHECK(found[9]->entry.texture.multisampled);
}

static void
test_rewrite(Arena *arena, const GirWgslModule *module) {
    usize len = 0;
    const GirWgslFunction *entry = gir_wgsl_find_entry(module, GIR_SHADER_STAGE_VERTEX, "vertex");
    CHECK(entry != GIR_NULLPTR);
    const char *code = entry ? gir_wgsl_rewrite(arena, module, entry, 3, &len) : GIR_NULLPTR;
    CHECK(code != GIR_NULLPTR);
    if (code) {
        CHECK(strlen(code) == len);
        CHECK(count_of(code, "immediate") == 0);
        CHECK(count_of(code, "requires readonly_and_readwrite_storage_textures;") == 1);
        CHECK(count_of(code, "@group(3) @binding(0) var<storage, read> push: Color;") == 1);
        CHECK(count_of(code, "return gir_scale_y( out);") == 2);
        CHECK(count_of(code, "return a;") == 1);
        CHECK(count_of(code, "fn gir_scale_y(value: Out) -> Out {") == 1);
        CHECK(count_of(code, "scaled.at.y *= " GIR_WGSL_Y_SCALE) == 1);
    }

    entry = gir_wgsl_find_entry(module, GIR_SHADER_STAGE_VERTEX, "direct");
    code = entry ? gir_wgsl_rewrite(arena, module, entry, 3, &len) : GIR_NULLPTR;
    CHECK(code != GIR_NULLPTR);
    if (code) {
        CHECK(count_of(code, "fn gir_scale_y(value: vec4<f32>) -> vec4<f32> {") == 1);
        CHECK(count_of(code, "scaled.y *= " GIR_WGSL_Y_SCALE) == 1);
    }

    entry = gir_wgsl_find_entry(module, GIR_SHADER_STAGE_FRAGMENT, "fragment");
    code = entry ? gir_wgsl_rewrite(arena, module, entry, 3, &len) : GIR_NULLPTR;
    CHECK(code != GIR_NULLPTR && count_of(code, "gir_scale_y") == 0);
}

static void
test_parser(void) {
    Arena *arena = ARENA_ALLOC();
    GirWgslModule module;
    CHECK(gir_wgsl_parse(arena, PARSED, sizeof(PARSED) - 1, &module));
    test_parse_bindings(&module);
    CHECK(module.functions.len == 5);
    CHECK(module.override_ids.len == 1 && module.override_ids.data[0] == 7);
    CHECK(module.immediates.len == 1);
    CHECK(gir_wgsl_find_entry(&module, GIR_SHADER_STAGE_COMPUTE, "main") != GIR_NULLPTR);
    CHECK(gir_wgsl_find_entry(&module, GIR_SHADER_STAGE_VERTEX, "main") == GIR_NULLPTR);
    CHECK(gir_wgsl_find_entry(&module, GIR_SHADER_STAGE_VERTEX, "helper") == GIR_NULLPTR);
    test_rewrite(arena, &module);

    // a directive of its own goes as a whole
    const char alone[] = "requires immediate_address_space;\n@compute @workgroup_size(1) fn f() {}";
    CHECK(gir_wgsl_parse(arena, alone, sizeof(alone) - 1, &module));
    const GirWgslFunction *entry = gir_wgsl_find_entry(&module, GIR_SHADER_STAGE_COMPUTE, "f");
    usize len = 0;
    const char *code = entry ? gir_wgsl_rewrite(arena, &module, entry, 0, &len) : GIR_NULLPTR;
    CHECK(code != GIR_NULLPTR && count_of(code, "requires") == 0 && count_of(code, ";") == 0);

    const char expression[] = "const G = 1; @group(G) @binding(0) var<uniform> a: f32;";
    CHECK(!gir_wgsl_parse(arena, expression, sizeof(expression) - 1, &module));
    CHECK(module.error != GIR_NULLPTR);

    // what is cut short ends the parse and nothing else
    for (usize i = 0; i < sizeof(PARSED); i++) {
        const Temp temp = temp_begin(arena);
        gir_wgsl_parse(arena, PARSED, i, &module);
        temp_end(temp);
    }

    arena_release(arena);
}

// the device

typedef struct Env Env;
struct Env {
    WGPUInstance instance;
    WGPUAdapter adapter;
    WGPUDevice device;
};

static void
on_error(
    WGPUDevice const *device, WGPUErrorType type, WGPUStringView message, void *user, void *unused
) {
    (void)device;
    (void)user;
    (void)unused;
    fprintf(
        stderr,
        "WebGPU error %d [%s]: %.*s\n",
        (int)type,
        current_test,
        (int)message.length,
        message.data
    );
    webgpu_errors++;
    gir_test_failed = 1;
}

static void
on_adapter(
    WGPURequestAdapterStatus status, WGPUAdapter adapter, WGPUStringView message, void *user,
    void *is_done
) {
    (void)status;
    (void)message;
    *(WGPUAdapter *)user = adapter;
    *(GIR_BOOL *)is_done = true;
}

static void
on_device(
    WGPURequestDeviceStatus status, WGPUDevice device, WGPUStringView message, void *user,
    void *is_done
) {
    if (status != WGPURequestDeviceStatus_Success) {
        fprintf(stderr, "no device: %.*s\n", (int)message.length, message.data);
    }

    *(WGPUDevice *)user = device;
    *(GIR_BOOL *)is_done = true;
}

static GIR_BOOL
env_init(Env *env) {
    *env = (Env){.instance = wgpuCreateInstance(GIR_NULLPTR)};
    if (!env->instance) {
        return false;
    }

    GIR_BOOL is_done = false;
    const WGPURequestAdapterOptions options = {
        .powerPreference = WGPUPowerPreference_HighPerformance,
    };
    const WGPURequestAdapterCallbackInfo adapter = {
        .mode = WGPUCallbackMode_AllowProcessEvents,
        .callback = on_adapter,
        .userdata1 = &env->adapter,
        .userdata2 = &is_done,
    };
    wgpuInstanceRequestAdapter(env->instance, &options, adapter);
    while (!is_done) {
        wgpuInstanceProcessEvents(env->instance);
    }

    if (!env->adapter) {
        return false;
    }

    const WGPUFeatureName wanted[] = {
        WGPUFeatureName_DepthClipControl,
        WGPUFeatureName_Depth32FloatStencil8,
        WGPUFeatureName_TextureCompressionBC,
        WGPUFeatureName_TimestampQuery,
    };
    WGPUFeatureName features[ARRAY_LEN(wanted)];
    u32 features_len = 0;
    for (u32 i = 0; i < ARRAY_LEN(wanted); i++) {
        if (wgpuAdapterHasFeature(env->adapter, wanted[i])) {
            features[features_len++] = wanted[i];
        }
    }

    const WGPUDeviceDescriptor info = {
        .requiredFeatureCount = features_len,
        .requiredFeatures = features,
        .uncapturedErrorCallbackInfo = {.callback = on_error},
    };
    const WGPURequestDeviceCallbackInfo device = {
        .mode = WGPUCallbackMode_AllowProcessEvents,
        .callback = on_device,
        .userdata1 = &env->device,
        .userdata2 = &is_done,
    };
    is_done = false;
    wgpuAdapterRequestDevice(env->adapter, &info, device);
    while (!is_done) {
        wgpuInstanceProcessEvents(env->instance);
    }

    WGPUAdapterInfo about = {0};
    if (wgpuAdapterGetInfo(env->adapter, &about) == WGPUStatus_Success) {
        printf("note: running on %.*s\n", (int)about.device.length, about.device.data);
        wgpuAdapterInfoFreeMembers(about);
    }

    return env->device != GIR_NULLPTR;
}

static void
env_free(Env *env) {
    if (env->device) {
        wgpuDeviceRelease(env->device);
    }

    if (env->adapter) {
        wgpuAdapterRelease(env->adapter);
    }

    if (env->instance) {
        wgpuInstanceRelease(env->instance);
    }
}

// a driver of its own for every test
typedef struct Rig Rig;
struct Rig {
    const Env *env;
    GirWebgpuContext *webgpu;
    GirDriver driver;
    GirContext *context;
};

static GIR_BOOL
rig_init(Rig *rig, const Env *env, const char *name) {
    current_test = name;
    *rig = (Rig){.env = env};
    const GirWebgpuContextInfo info = {.instance = env->instance, .device = env->device};
    CHECK(gir_webgpu_context_new(&info, &rig->webgpu) == GIR_SUCCESS);
    if (!rig->webgpu) {
        return false;
    }

    rig->driver = gir_webgpu_driver(rig->webgpu);
    rig->context = gir_context_new(&rig->driver);
    CHECK(rig->context != GIR_NULLPTR);

    return true;
}

static void
rig_free(Rig *rig) {
    CHECK(gir_webgpu_wait_idle(rig->webgpu) == GIR_SUCCESS);
    gir_context_free(rig->context);
    gir_webgpu_context_free(rig->webgpu);
}

static GirModule *
rig_begin(Rig *rig) {
    GirModule *module = GIR_NULLPTR;
    CHECK(gir_begin(rig->context, &module) == GIR_SUCCESS);

    return module;
}

// submits the frame, and waits for it when that worked
static GirResult
rig_run(Rig *rig) {
    GirSyncPoint point;
    const GirResult result = gir_submit(rig->context, &point);
    if (result == GIR_SUCCESS) {
        CHECK(point.value != 0);
        CHECK(gir_wait(&rig->driver, point, GIR_WAIT_FOREVER) == GIR_SUCCESS);
        CHECK(gir_context_stats(rig->context).record_errors == 0);
    } else {
        CHECK(point.value == 0);
    }

    return result;
}

static GirBuffer
rig_buffer(Rig *rig, u64 size, GirBufferUsage usage, GirMemoryLocation location) {
    const GirAllocator persistent = gir_persistent_allocator(&rig->driver);
    const GirBufferInfo info = {.size = size, .usage = usage, .location = location};
    GirBuffer buffer = {0};
    CHECK(gir_allocate_buffer(&persistent, &info, &buffer) == GIR_SUCCESS);
    CHECK((buffer.mapped != GIR_NULLPTR) == (location != GIR_MEMORY_LOCATION_GPU_ONLY));

    return buffer;
}

static void
rig_free_buffer(Rig *rig, const GirBuffer *buffer) {
    const GirAllocator persistent = gir_persistent_allocator(&rig->driver);
    gir_free_buffer(&persistent, buffer);
}

static GirImageInfo
image_info(u32 width, u32 height, GirFormat format, GirImageUsage usage) {
    return (GirImageInfo){
        .extent = {width, height, 1},
        .format = format,
        .usage = usage,
        .image_type = GIR_IMAGE_TYPE_2D,
        .view_type = GIR_IMAGE_VIEW_TYPE_2D,
        .mip_levels = 1,
        .array_layers = 1,
        .samples = GIR_SAMPLES_1,
        .location = GIR_MEMORY_LOCATION_GPU_ONLY,
    };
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

static GirPipelineId
make_compute(
    Rig *rig, const char *code, const GirDescriptorBinding *bindings, u32 bindings_len,
    u32 push_constant_size, u32 local_size
) {
    const GirShaderInfo shader = {
        .stage = GIR_SHADER_STAGE_COMPUTE,
        .code = code,
        .code_size = strlen(code),
        .reflection = {
            .bindings_len = bindings_len,
            .bindings = bindings,
            .push_constant_size = push_constant_size,
            .local_size = {local_size, 1, 1},
        },
    };
    const GirPipelineInfo info = {.name = current_test, .shaders_len = 1, .shaders = &shader};
    GirPipelineId id = GIR_INVALID_PIPELINE;
    CHECK(rig->driver.create_pipeline(rig->driver.user, &info, &id) == GIR_SUCCESS);

    return id;
}

static void
free_pipeline(Rig *rig, GirPipelineId id) {
    rig->driver.destroy_pipeline(rig->driver.user, id);
}

// compute

typedef struct AddPush AddPush;
struct AddPush {
    u32 add;
    u32 count;
};

#define ADD_SHADER(size)                                                                           \
    "requires immediate_address_space;\n"                                                          \
    "struct Push { add: u32, count: u32 }\n"                                                       \
    "@group(0) @binding(0) var<storage, read_write> values: array<u32>;\n"                         \
    "var<immediate> push: Push;\n"                                                                 \
    "@id(0) override size_x: u32 = 64;\n"                                                          \
    "@compute @workgroup_size(" size ")\n"                                                         \
    "fn main(@builtin(global_invocation_id) id: vec3<u32>) {\n"                                    \
    "    if (id.x < push.count) { values[id.x] += push.add; }\n"                                   \
    "}\n"

static GirPipelineId
make_add(Rig *rig) {
    const GirDescriptorBinding bindings[] = {
        binding(0, 0, GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER, GIR_DESCRIPTOR_USAGE_READ_WRITE),
    };

    return make_compute(rig, ADD_SHADER("64"), bindings, 1, sizeof(AddPush), 64);
}

static void
check_added(const u32 *values, u32 len, u32 count, u32 add, u32 tail) {
    u32 wrong = 0;
    for (u32 i = 0; i < len; i++) {
        const u32 expected = i < count ? i + add : tail;
        if (values[i] != expected && wrong++ < 4) {
            fprintf(
                stderr,
                "%s: values[%u] = %u, expected %u\n",
                current_test,
                i,
                values[i],
                expected
            );
        }
    }

    CHECK(wrong == 0);
}

static void
record_add(GirModule *module, GirPipelineId pipeline, GirValueId values, u32 add, u32 count) {
    const AddPush push = {.add = add, .count = count};
    const GirResourceAccess access = {values, GIR_ACCESS_COMPUTE_RW};
    gir_begin_compute(module, &access, 1);
    gir_bind_compute_pipeline(module, pipeline);
    gir_bind_buffer(module, 0, 0, values);
    gir_push_constant_bytes(module, 0, sizeof(push), &push);
    gir_dispatch_invocations(module, count, 1, 1);
    gir_end_compute(module);
}

static void
test_registry(const Env *env) {
    Rig rig;
    if (!rig_init(&rig, env, "registry")) {
        return;
    }

    const GirDriver *driver = &rig.driver;
    CHECK(
        driver->execution_model ==
        (GIR_EXECUTION_MODEL_DYNAMIC_RENDERING | GIR_EXECUTION_MODEL_DESCRIPTOR_SETS)
    );
    const GirPipelineId id = make_add(&rig);
    u32 len = 0;
    const GirDescriptorBinding *reflected =
        driver->pipelines.bindings(driver->pipelines.user, id, &len);
    CHECK(reflected != GIR_NULLPTR && len == 1);
    CHECK(reflected && reflected[0].access == GIR_ACCESS_COMPUTE_RW);
    u32 set = 0;
    CHECK(!driver->pipelines.bindless_set(driver->pipelines.user, id, &set));

    GirDescriptorBinding bindings[] = {
        binding(0, 0, GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER, GIR_DESCRIPTOR_USAGE_READ_WRITE),
    };
    const char code[] = ADD_SHADER("64");
    const GirShaderInfo good = {
        .stage = GIR_SHADER_STAGE_COMPUTE,
        .code = code,
        // the string's end is not part of the code
        .code_size = sizeof(code),
        .reflection = {
            .bindings_len = 1,
            .bindings = bindings,
            .push_constant_size = sizeof(AddPush),
            .local_size = {64, 1, 1},
        },
    };
    GirShaderInfo shader = good;
    GirPipelineInfo info = {.name = "rejected on purpose", .shaders_len = 1, .shaders = &shader};
    GirPipelineId made = GIR_INVALID_PIPELINE;
    CHECK(driver->create_pipeline(driver->user, &info, &made) == GIR_SUCCESS);
    free_pipeline(&rig, made);

    info.has_bindless_set = true;
    CHECK(driver->create_pipeline(driver->user, &info, &made) == GIR_ERROR_UNSUPPORTED);
    CHECK(made == GIR_INVALID_PIPELINE);
    info.has_bindless_set = false;

    const u32 spirv[] = {0x07230203, 0x00010000, 0, 1, 0};
    shader.code = spirv;
    shader.code_size = sizeof(spirv);
    CHECK(driver->create_pipeline(driver->user, &info, &made) == GIR_ERROR_UNSUPPORTED);

    shader = good;
    shader.entry_point = "missing";
    CHECK(driver->create_pipeline(driver->user, &info, &made) == GIR_ERROR_INVALID_PIPELINE);

    shader = good;
    shader.stage = GIR_SHADER_STAGE_GEOMETRY;
    CHECK(driver->create_pipeline(driver->user, &info, &made) == GIR_ERROR_UNSUPPORTED);

    shader = good;
    shader.stage = GIR_SHADER_STAGE_FRAGMENT;
    CHECK(driver->create_pipeline(driver->user, &info, &made) == GIR_ERROR_INVALID_PIPELINE);

    // push constants that the reflection leaves out
    shader = good;
    shader.reflection.push_constant_size = 0;
    CHECK(driver->create_pipeline(driver->user, &info, &made) == GIR_ERROR_INVALID_PIPELINE);

    shader = good;
    bindings[0].type = GIR_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    CHECK(driver->create_pipeline(driver->user, &info, &made) == GIR_ERROR_INVALID_PIPELINE);
    bindings[0].type = GIR_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER;
    CHECK(driver->create_pipeline(driver->user, &info, &made) == GIR_ERROR_UNSUPPORTED);
    bindings[0].type = GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    bindings[0].count = 4;
    CHECK(driver->create_pipeline(driver->user, &info, &made) == GIR_ERROR_UNSUPPORTED);

    // destroying frees the id for the next pipeline
    free_pipeline(&rig, id);
    CHECK(driver->pipelines.bindings(driver->pipelines.user, id, &len) == GIR_NULLPTR);
    const GirPipelineId again = make_add(&rig);
    CHECK(again == id);
    free_pipeline(&rig, again);
    rig_free(&rig);
}

enum DispatchKind {
    DISPATCH_INVOCATIONS,
    DISPATCH_GROUPS,
    DISPATCH_SPECIALIZED,
    DISPATCH_INDIRECT,
};
typedef enum DispatchKind DispatchKind;

// adds a push constant to the first ELEMENTS values of a longer buffer
static void
test_dispatch(const Env *env, DispatchKind kind, const char *name) {
    Rig rig;
    if (!rig_init(&rig, env, name)) {
        return;
    }

    const GirDescriptorBinding bindings[] = {
        binding(0, 0, GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER, GIR_DESCRIPTOR_USAGE_READ_WRITE),
    };
    const char code[] = ADD_SHADER("size_x");
    const GirShaderInfo shader = {
        .stage = GIR_SHADER_STAGE_COMPUTE,
        .code = code,
        .code_size = sizeof(code),
        .reflection = {
            .bindings_len = 1,
            .bindings = bindings,
            .push_constant_size = sizeof(AddPush),
            .local_size = {64, 1, 1},
            .local_size_spec_mask = 1,
        },
    };
    const GirPipelineInfo info = {.name = name, .shaders_len = 1, .shaders = &shader};
    GirPipelineId pipeline = GIR_INVALID_PIPELINE;
    CHECK(rig.driver.create_pipeline(rig.driver.user, &info, &pipeline) == GIR_SUCCESS);

    const u32 len = ELEMENTS + 200;
    const u32 tail = 0xDEADBEEFu;
    const GirMemoryLocation location = GIR_MEMORY_LOCATION_CPU_TO_GPU;
    const GirBuffer buffer =
        rig_buffer(&rig, len * sizeof(u32), GIR_BUFFER_USAGE_STORAGE, location);
    const GirBuffer indirect = rig_buffer(&rig, 16, GIR_BUFFER_USAGE_INDIRECT, location);
    u32 *values = buffer.mapped;
    for (u32 i = 0; i < len; i++) {
        values[i] = i < ELEMENTS ? i : tail;
    }

    const u32 groups[] = {0xFFFFFFFFu, (ELEMENTS + 63) / 64, 1, 1};
    memcpy(indirect.mapped, groups, sizeof(groups));

    const AddPush push = {.add = 7, .count = ELEMENTS};
    GirModule *module = rig_begin(&rig);
    const GirValueId value = gir_import_buffer(module, &buffer, GIR_ACCESS_NONE);
    const GirValueId counts = gir_import_buffer(module, &indirect, GIR_ACCESS_NONE);
    const GirResourceAccess accesses[] = {
        {value, GIR_ACCESS_COMPUTE_RW},
        {counts, GIR_ACCESS_INDIRECT_READ},
    };
    gir_begin_compute(module, accesses, kind == DISPATCH_INDIRECT ? 2 : 1);
    gir_bind_compute_pipeline(module, pipeline);
    gir_bind_buffer(module, 0, 0, value);
    gir_push_constant_bytes(module, 0, sizeof(push), &push);
    if (kind == DISPATCH_SPECIALIZED) {
        gir_specialize(module, 0, &(GirSpecValue){.kind = GIR_SPEC_VALUE_U32, .as_u32 = 128});
    }

    switch (kind) {
    case DISPATCH_GROUPS: gir_dispatch(module, (ELEMENTS + 63) / 64, 1, 1); break;
    case DISPATCH_INDIRECT: gir_dispatch_indirect(module, counts, sizeof(u32)); break;
    default: gir_dispatch_invocations(module, ELEMENTS, 1, 1); break;
    }

    gir_end_compute(module);
    CHECK(rig_run(&rig) == GIR_SUCCESS);
    check_added(values, len, ELEMENTS, push.add, tail);
    rig_free_buffer(&rig, &indirect);
    rig_free_buffer(&rig, &buffer);
    free_pipeline(&rig, pipeline);
    rig_free(&rig);
}

// frames in flight share one buffer that both sides write, and take memory of their own
static void
test_frames(const Env *env) {
    Rig rig;
    if (!rig_init(&rig, env, "frames")) {
        return;
    }

    const GirPipelineId pipeline = make_add(&rig);
    const GirBuffer shared = rig_buffer(
        &rig,
        256 * sizeof(u32),
        GIR_BUFFER_USAGE_STORAGE,
        GIR_MEMORY_LOCATION_CPU_TO_GPU
    );
    const GirBuffer results = rig_buffer(
        &rig,
        8 * 256 * sizeof(u32),
        GIR_BUFFER_USAGE_TRANSFER_DST,
        GIR_MEMORY_LOCATION_GPU_TO_CPU
    );
    u32 *values = shared.mapped;
    for (u32 i = 0; i < 256; i++) {
        values[i] = i;
    }

    GirSyncPoint points[40];
    for (u32 frame = 0; frame < ARRAY_LEN(points); frame++) {
        // the half that no dispatch writes is the host's to change between frames
        for (u32 i = 128; i < 256; i++) {
            values[i] = frame * 1000 + i;
        }

        GirModule *module = rig_begin(&rig);
        const GirAllocator frames = gir_frame_allocator(rig.context);
        const GirBufferInfo info = {
            .size = 4 * sizeof(u32),
            .usage = GIR_BUFFER_USAGE_TRANSFER_SRC,
            .location = GIR_MEMORY_LOCATION_CPU_TO_GPU,
        };
        GirBuffer upload = {0};
        CHECK(gir_allocate_buffer(&frames, &info, &upload) == GIR_SUCCESS);
        const u32 marks[] = {frame, frame + 1, frame + 2, frame + 3};
        memcpy(upload.mapped, marks, sizeof(marks));

        const GirValueId value = gir_import_buffer(module, &shared, GIR_ACCESS_NONE);
        const GirValueId result = gir_import_buffer(module, &results, GIR_ACCESS_NONE);
        const GirValueId marked = gir_import_buffer(module, &upload, GIR_ACCESS_HOST_WRITE);
        record_add(module, pipeline, value, 1, 128);
        const u64 slot = (frame % 8) * 256 * sizeof(u32);
        const GirBufferCopy whole = {.dst_offset = slot, .size = 256 * sizeof(u32)};
        const GirBufferCopy marked_copy = {.dst_offset = slot, .size = sizeof(marks)};
        gir_copy_buffer(module, value, result, &whole);
        gir_copy_buffer(module, marked, result, &marked_copy);
        CHECK(gir_submit(rig.context, &points[frame]) == GIR_SUCCESS);
        CHECK(frame == 0 || points[frame].value > points[frame - 1].value);
    }

    const GirSyncPoint last = gir_last_sync_point(&rig.driver, GIR_DOMAIN_GRAPHICS);
    CHECK(last.value == points[ARRAY_LEN(points) - 1].value);
    CHECK(gir_wait(&rig.driver, last, GIR_WAIT_FOREVER) == GIR_SUCCESS);
    CHECK(gir_wait(&rig.driver, points[0], 0) == GIR_SUCCESS);
    CHECK(gir_wait(&rig.driver, (GirSyncPoint){0}, 0) == GIR_SUCCESS);
    CHECK(gir_wait(&rig.driver, (GirSyncPoint){0, last.value + 1}, 0) == GIR_ERROR_DRIVER);

    const u32 *read = results.mapped;
    u32 wrong = 0;
    for (u32 frame = ARRAY_LEN(points) - 8; frame < ARRAY_LEN(points); frame++) {
        const u32 *copied = read + (frame % 8) * 256;
        for (u32 i = 0; i < 256; i++) {
            u32 expected = i < 128 ? i + frame + 1 : frame * 1000 + i;
            expected = i < 4 ? frame + i : expected;
            wrong += copied[i] != expected;
        }
    }

    CHECK(wrong == 0);
    for (u32 i = 0; i < 128; i++) {
        wrong += values[i] != i + ARRAY_LEN(points);
    }

    CHECK(wrong == 0);
    rig_free_buffer(&rig, &results);
    rig_free_buffer(&rig, &shared);
    free_pipeline(&rig, pipeline);
    rig_free(&rig);
}

// a buffer freed while its frames are in flight lives until they are done
static void
test_free_in_flight(const Env *env) {
    Rig rig;
    if (!rig_init(&rig, env, "free in flight")) {
        return;
    }

    const GirPipelineId pipeline = make_add(&rig);
    for (u32 i = 0; i < 20; i++) {
        const GirBuffer buffer = rig_buffer(
            &rig,
            ELEMENTS * sizeof(u32),
            GIR_BUFFER_USAGE_STORAGE,
            i % 2 ? GIR_MEMORY_LOCATION_CPU_TO_GPU : GIR_MEMORY_LOCATION_GPU_ONLY
        );
        GirModule *module = rig_begin(&rig);
        const GirValueId value = gir_import_buffer(module, &buffer, GIR_ACCESS_NONE);
        record_add(module, pipeline, value, 1, ELEMENTS);
        // begun and never submitted, the next begin aborts it
        if (i % 5 == 4) {
            rig_free_buffer(&rig, &buffer);
            continue;
        }

        CHECK(gir_submit(rig.context, GIR_NULLPTR) == GIR_SUCCESS);
        rig_free_buffer(&rig, &buffer);
    }

    free_pipeline(&rig, pipeline);
    rig_free(&rig);
}

typedef struct AllocJob AllocJob;
struct AllocJob {
    Rig *rig;
    GirThread *thread;
    u32 index;
    u32 failures;
};

static void
run_alloc_job(void *user) {
    AllocJob *job = user;
    const GirAllocator persistent = gir_persistent_allocator(&job->rig->driver);
    for (u32 i = 0; i < 100; i++) {
        const GirBufferInfo buffer_info = {
            .size = 64 * (1 + (i + job->index) % 9),
            .usage = GIR_BUFFER_USAGE_STORAGE,
            .location = i % 2 ? GIR_MEMORY_LOCATION_CPU_TO_GPU : GIR_MEMORY_LOCATION_GPU_ONLY,
        };
        const GirImageInfo info =
            image_info(16, 16, GIR_FORMAT_RGBA8_UNORM, GIR_IMAGE_USAGE_SAMPLED);
        GirBuffer buffer;
        GirImage image;
        if (gir_allocate_buffer(&persistent, &buffer_info, &buffer) != GIR_SUCCESS) {
            job->failures++;
            continue;
        }

        if (gir_allocate_image(&persistent, &info, &image) == GIR_SUCCESS) {
            gir_free_image(&persistent, &image);
        } else {
            job->failures++;
        }

        gir_free_buffer(&persistent, &buffer);
    }
}

// other threads allocate and free while frames run, which destroy what was freed
static void
test_threads(const Env *env) {
    Rig rig;
    if (!rig_init(&rig, env, "threads")) {
        return;
    }

    const GirPipelineId pipeline = make_add(&rig);
    const GirBuffer buffer = rig_buffer(
        &rig,
        ELEMENTS * sizeof(u32),
        GIR_BUFFER_USAGE_STORAGE,
        GIR_MEMORY_LOCATION_CPU_TO_GPU
    );
    AllocJob jobs[4];
    for (u32 i = 0; i < ARRAY_LEN(jobs); i++) {
        jobs[i] = (AllocJob){.rig = &rig, .index = i};
        jobs[i].thread = gir_thread_start(run_alloc_job, &jobs[i]);
        CHECK(jobs[i].thread != GIR_NULLPTR);
    }

    const u32 frames = 100;
    for (u32 i = 0; i < frames; i++) {
        GirModule *module = rig_begin(&rig);
        const GirValueId value = gir_import_buffer(module, &buffer, GIR_ACCESS_NONE);
        record_add(module, pipeline, value, 1, ELEMENTS);
        CHECK(gir_submit(rig.context, GIR_NULLPTR) == GIR_SUCCESS);
    }

    for (u32 i = 0; i < ARRAY_LEN(jobs); i++) {
        if (jobs[i].thread) {
            gir_thread_join(jobs[i].thread);
        }

        CHECK(jobs[i].failures == 0);
    }

    CHECK(gir_webgpu_wait_idle(rig.webgpu) == GIR_SUCCESS);
    CHECK(((const u32 *)buffer.mapped)[5] == frames);
    rig_free_buffer(&rig, &buffer);
    free_pipeline(&rig, pipeline);
    rig_free(&rig);
}

static void
test_buffer_transfers(const Env *env) {
    Rig rig;
    if (!rig_init(&rig, env, "buffer transfers")) {
        return;
    }

    const u32 len = 64 * 1024;
    const GirBuffer result = rig_buffer(
        &rig,
        len * sizeof(u32),
        GIR_BUFFER_USAGE_TRANSFER_DST | GIR_BUFFER_USAGE_TRANSFER_SRC,
        GIR_MEMORY_LOCATION_GPU_TO_CPU
    );
    GirModule *module = rig_begin(&rig);
    const GirBufferInfo info = {
        .size = len * sizeof(u32),
        .usage = GIR_BUFFER_USAGE_TRANSFER_DST | GIR_BUFFER_USAGE_TRANSFER_SRC,
        .location = GIR_MEMORY_LOCATION_GPU_ONLY,
    };
    const GirValueId scratch = gir_transient_buffer(module, &info);
    const GirValueId value = gir_import_buffer(module, &result, GIR_ACCESS_NONE);
    const u32 update[] = {1, 2, 3};
    gir_fill_buffer(module, scratch, 0xABCDEF01u, 0, GIR_WHOLE_SIZE);
    gir_fill_buffer(module, scratch, 0, 16, 32);
    gir_update_buffer(module, scratch, sizeof(update), update, 64);
    gir_copy_buffer(module, scratch, value, GIR_NULLPTR);
    // overlapping nothing, within one buffer
    gir_copy_buffer(module, value, value, &(GirBufferCopy){64, 1024, sizeof(update)});
    CHECK(rig_run(&rig) == GIR_SUCCESS);

    const u32 *values = result.mapped;
    u32 wrong = 0;
    for (u32 i = 0; i < len; i++) {
        u32 expected = i >= 4 && i < 12 ? 0 : 0xABCDEF01u;
        expected = i >= 16 && i < 19 ? i - 15 : expected;
        expected = i >= 256 && i < 259 ? i - 255 : expected;
        wrong += values[i] != expected;
    }

    CHECK(wrong == 0);

    // a size that is not whole words works to the end of the buffer, and nowhere else
    const GirBuffer text =
        rig_buffer(&rig, 7, GIR_BUFFER_USAGE_TRANSFER_SRC, GIR_MEMORY_LOCATION_CPU_TO_GPU);
    const GirBuffer bytes =
        rig_buffer(&rig, 7, GIR_BUFFER_USAGE_TRANSFER_DST, GIR_MEMORY_LOCATION_GPU_TO_CPU);
    memcpy(text.mapped, "gir abc", 7);
    for (u32 i = 0; i < 2; i++) {
        module = rig_begin(&rig);
        const GirValueId from = gir_import_buffer(module, &text, GIR_ACCESS_NONE);
        const GirValueId to = gir_import_buffer(module, &bytes, GIR_ACCESS_NONE);
        gir_copy_buffer(module, from, to, &(GirBufferCopy){.size = i == 0 ? 7 : 2});
        CHECK(rig_run(&rig) == (i == 0 ? GIR_SUCCESS : GIR_ERROR_UNSUPPORTED));
        CHECK(memcmp(bytes.mapped, "gir abc", 7) == 0);
    }

    rig_free_buffer(&rig, &text);
    rig_free_buffer(&rig, &bytes);
    rig_free_buffer(&rig, &result);
    rig_free(&rig);
}

// images

static u32
texel(u32 x, u32 y) {
    return 0xFF000000u | (x * 3) | (y * 5) << 8 | ((x ^ y) & 0xFF) << 16;
}

static void
check_texels(const u32 *texels, u32 width, u32 height, u32 pitch) {
    u32 wrong = 0;
    for (u32 y = 0; y < height; y++) {
        for (u32 x = 0; x < width; x++) {
            if (texels[y * pitch + x] != texel(x, y) && wrong++ < 4) {
                fprintf(
                    stderr,
                    "%s: texel %u %u is %08x, expected %08x\n",
                    current_test,
                    x,
                    y,
                    texels[y * pitch + x],
                    texel(x, y)
                );
            }
        }
    }

    CHECK(wrong == 0);
}

// rows that are no multiple of 256 bytes, from the host and from what the device wrote
static void
test_image_copies(const Env *env, GIR_BOOL is_device_written, const char *name) {
    Rig rig;
    if (!rig_init(&rig, env, name)) {
        return;
    }

    const u32 width = 37;
    const u32 height = 11;
    const u32 pitch = 41;
    const GirBufferUsage usage = GIR_BUFFER_USAGE_TRANSFER_SRC | GIR_BUFFER_USAGE_TRANSFER_DST;
    const u64 size = pitch * height * sizeof(u32);
    const GirBuffer src = rig_buffer(&rig, size, usage, GIR_MEMORY_LOCATION_CPU_TO_GPU);
    const GirBuffer dst = rig_buffer(&rig, size, usage, GIR_MEMORY_LOCATION_GPU_TO_CPU);
    memset(dst.mapped, 0x11, size);
    GirModule *module = rig_begin(&rig);
    const GirImageInfo info = image_info(
        width,
        height,
        GIR_FORMAT_RGBA8_UNORM,
        GIR_IMAGE_USAGE_TRANSFER_SRC | GIR_IMAGE_USAGE_TRANSFER_DST
    );
    const GirBufferInfo between = {
        .size = size,
        .usage = usage,
        .location = GIR_MEMORY_LOCATION_GPU_ONLY,
    };
    const GirValueId first = gir_transient_image(module, &info);
    const GirValueId second = gir_transient_image(module, &info);
    GirValueId from = gir_import_buffer(module, &src, GIR_ACCESS_NONE);
    if (is_device_written) {
        const GirValueId moved = gir_transient_buffer(module, &between);
        gir_copy_buffer(module, from, moved, GIR_NULLPTR);
        from = moved;
    }

    const GirValueId to = gir_import_buffer(module, &dst, GIR_ACCESS_NONE);
    const GirBufferImageCopy region = {
        .buffer_row_length = pitch,
        .image_extent = {width, height, 1},
        .layer_count = 1,
    };
    gir_copy_buffer_to_image_region(module, from, first, &region);
    gir_copy_image(module, first, second);
    gir_copy_image_to_buffer_region(module, second, to, &region);
    // written after recording, which a submit still sees
    u32 *texels = src.mapped;
    for (u32 y = 0; y < height; y++) {
        for (u32 x = 0; x < width; x++) {
            texels[y * pitch + x] = texel(x, y);
        }
    }

    CHECK(rig_run(&rig) == GIR_SUCCESS);
    check_texels(dst.mapped, width, height, pitch);
    // what lies between the rows is not the copy's to write
    const u32 *read = dst.mapped;
    CHECK(read[width] == 0x11111111u && read[pitch + width] == 0x11111111u);
    rig_free_buffer(&rig, &dst);
    rig_free_buffer(&rig, &src);
    rig_free(&rig);
}

// one byte a texel, so neither the rows nor their offsets are whole words
static void
test_byte_rows(const Env *env) {
    Rig rig;
    if (!rig_init(&rig, env, "byte rows")) {
        return;
    }

    const u32 width = 13;
    const u32 height = 9;
    const u32 layers = 3;
    const u64 size = width * height * layers;
    const GirBufferUsage usage = GIR_BUFFER_USAGE_TRANSFER_SRC | GIR_BUFFER_USAGE_TRANSFER_DST;
    const GirBuffer src = rig_buffer(&rig, size, usage, GIR_MEMORY_LOCATION_CPU_TO_GPU);
    const GirBuffer dst = rig_buffer(&rig, size, usage, GIR_MEMORY_LOCATION_GPU_TO_CPU);
    for (u32 i = 0; i < size; i++) {
        ((u8 *)src.mapped)[i] = (u8)(i * 7 + 1);
    }

    GirModule *module = rig_begin(&rig);
    GirImageInfo info = image_info(
        width,
        height,
        GIR_FORMAT_R8_UNORM,
        GIR_IMAGE_USAGE_TRANSFER_SRC | GIR_IMAGE_USAGE_TRANSFER_DST
    );
    info.array_layers = layers;
    info.view_type = GIR_IMAGE_VIEW_TYPE_2D_ARRAY;
    const GirValueId image = gir_transient_image(module, &info);
    gir_copy_buffer_to_image(module, gir_import_buffer(module, &src, GIR_ACCESS_NONE), image);
    gir_copy_image_to_buffer(module, image, gir_import_buffer(module, &dst, GIR_ACCESS_NONE));
    CHECK(rig_run(&rig) == GIR_SUCCESS);
    CHECK(memcmp(src.mapped, dst.mapped, size) == 0);
    rig_free_buffer(&rig, &dst);
    rig_free_buffer(&rig, &src);
    rig_free(&rig);
}

static const char IMAGE_SHADER[] =
    "@group(0) @binding(0) var source: texture_2d<f32>;\n"
    "@group(0) @binding(1) var filtered: sampler;\n"
    "@group(0) @binding(2) var target_image: texture_storage_2d<rgba8unorm, write>;\n"
    "@group(1) @binding(0) var<uniform> offset: vec3<f32>;\n"
    "@compute @workgroup_size(8, 8) fn main(@builtin(global_invocation_id) id: vec3<u32>) {\n"
    "    let size = vec2<f32>(textureDimensions(source));\n"
    "    let at = (vec2<f32>(id.xy) + 0.5) / size;\n"
    "    let color = textureSampleLevel(source, filtered, at, 0.0);\n"
    "    textureStore(target_image, id.xy, vec4<f32>(color.xyz + offset, 1.0));\n"
    "}\n";

static WGPUSampler
make_sampler(const Env *env, WGPUFilterMode filter) {
    const WGPUSamplerDescriptor info = {
        .addressModeU = WGPUAddressMode_ClampToEdge,
        .addressModeV = WGPUAddressMode_ClampToEdge,
        .addressModeW = WGPUAddressMode_ClampToEdge,
        .magFilter = filter,
        .minFilter = filter,
        .lodMaxClamp = 32.0f,
        .maxAnisotropy = 1,
    };

    return wgpuDeviceCreateSampler(env->device, &info);
}

// a cleared image is sampled into a storage image, with a uniform whose size is no multiple of 16
static void
test_images(const Env *env) {
    Rig rig;
    if (!rig_init(&rig, env, "images")) {
        return;
    }

    const GirDescriptorBinding bindings[] = {
        binding(0, 0, GIR_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, GIR_DESCRIPTOR_USAGE_SAMPLED),
        binding(0, 2, GIR_DESCRIPTOR_TYPE_STORAGE_IMAGE, GIR_DESCRIPTOR_USAGE_READ_WRITE),
        binding(1, 0, GIR_DESCRIPTOR_TYPE_UNIFORM_BUFFER, GIR_DESCRIPTOR_USAGE_UNIFORM),
    };
    const GirPipelineId pipeline = make_compute(&rig, IMAGE_SHADER, bindings, 3, 0, 8);
    const WGPUSampler sampler = make_sampler(env, WGPUFilterMode_Linear);
    const GirExternalSampler external = {.handle = (u64)(uintptr_t)sampler};
    const GirBuffer offset =
        rig_buffer(&rig, 12, GIR_BUFFER_USAGE_UNIFORM, GIR_MEMORY_LOCATION_CPU_TO_GPU);
    const GirBuffer dst = rig_buffer(
        &rig,
        SIZE * SIZE * sizeof(u32),
        GIR_BUFFER_USAGE_TRANSFER_DST,
        GIR_MEMORY_LOCATION_GPU_TO_CPU
    );
    const f32 offsets[] = {0.0f, 0.2f, 0.0f};
    memcpy(offset.mapped, offsets, sizeof(offsets));

    GirModule *module = rig_begin(&rig);
    const GirImageInfo source_info = image_info(
        16,
        16,
        GIR_FORMAT_RGBA16_FLOAT,
        GIR_IMAGE_USAGE_SAMPLED | GIR_IMAGE_USAGE_TRANSFER_DST
    );
    const GirImageInfo target_info = image_info(
        SIZE,
        SIZE,
        GIR_FORMAT_RGBA8_UNORM,
        GIR_IMAGE_USAGE_STORAGE | GIR_IMAGE_USAGE_TRANSFER_SRC
    );
    const GirValueId source = gir_transient_image(module, &source_info);
    const GirValueId target = gir_transient_image(module, &target_info);
    const GirValueId uniform = gir_import_buffer(module, &offset, GIR_ACCESS_NONE);
    gir_clear(module, source, &(GirClearValue){.color_f32 = {1.0f, 0.4f, 0.0f, 1.0f}});
    const GirResourceAccess accesses[] = {
        {source, GIR_ACCESS_COMPUTE_SAMPLED},
        {target, GIR_ACCESS_COMPUTE_WRITE},
        {uniform, GIR_ACCESS_COMPUTE_UNIFORM_READ},
    };
    gir_begin_compute(module, accesses, 3);
    gir_bind_compute_pipeline(module, pipeline);
    gir_bind_texture(module, 0, 0, source, &external);
    gir_bind_image(module, 0, 2, target);
    gir_bind_buffer(module, 1, 0, uniform);
    gir_dispatch(module, SIZE / 8, SIZE / 8, 1);
    gir_end_compute(module);
    gir_copy_image_to_buffer(module, target, gir_import_buffer(module, &dst, GIR_ACCESS_NONE));
    CHECK(rig_run(&rig) == GIR_SUCCESS);

    const u32 *texels = dst.mapped;
    u32 wrong = 0;
    for (u32 i = 0; i < SIZE * SIZE; i++) {
        wrong += texels[i] != 0xFF0099FFu;
    }

    CHECK(wrong == 0);
    rig_free_buffer(&rig, &dst);
    rig_free_buffer(&rig, &offset);
    wgpuSamplerRelease(sampler);
    free_pipeline(&rig, pipeline);
    rig_free(&rig);
}

// graphics

typedef struct RectPush RectPush;
struct RectPush {
    // left, top, right and bottom in clip space, whose y points down
    f32 rect[4];
    f32 color[4];
    f32 depth;
    f32 padding[3];
};

// the triangles are clockwise as they land on the screen
#define RECT_VERTEX                                                                                \
    "struct Push { rect: vec4<f32>, color: vec4<f32>, depth: f32 }\n"                              \
    "struct Out { @builtin(position) position: vec4<f32>, @location(0) color: vec4<f32> }\n"       \
    "var<immediate> push: Push;\n"                                                                 \
    "@vertex fn vertex(@builtin(vertex_index) index: u32) -> Out {\n"                              \
    "    let r = push.rect;\n"                                                                     \
    "    var corners = array<vec2<f32>, 6>(r.xy, r.zy, r.xw, r.xw, r.zy, r.zw);\n"                 \
    "    return Out(vec4<f32>(corners[index], push.depth, 1.0), push.color);\n"                    \
    "}\n"

static const char RECT_SHADER[] =
    RECT_VERTEX "@fragment fn fragment(in: Out) -> @location(0) vec4<f32> { return in.color; }\n";

static GirPipelineId
make_graphics(
    Rig *rig, const char *code, GIR_BOOL has_fragment, const GirDescriptorBinding *bindings,
    u32 bindings_len, u32 push_constant_size, const GirVertexInput *inputs, u32 inputs_len
) {
    const GirShaderReflection shared = {
        .bindings_len = bindings_len,
        .bindings = bindings,
        .push_constant_size = push_constant_size,
    };
    GirShaderInfo shaders[] = {
        {
            .stage = GIR_SHADER_STAGE_VERTEX,
            .code = code,
            .code_size = strlen(code),
            .entry_point = "vertex",
            .reflection = shared,
        },
        {
            .stage = GIR_SHADER_STAGE_FRAGMENT,
            .code = code,
            .code_size = strlen(code),
            .entry_point = "fragment",
            .reflection = shared,
        },
    };
    shaders[0].reflection.vertex_inputs_len = inputs_len;
    shaders[0].reflection.vertex_inputs = inputs;
    const GirPipelineInfo info = {
        .name = current_test,
        .shaders_len = has_fragment ? 2 : 1,
        .shaders = shaders,
    };
    GirPipelineId id = GIR_INVALID_PIPELINE;
    CHECK(rig->driver.create_pipeline(rig->driver.user, &info, &id) == GIR_SUCCESS);

    return id;
}

static GirPipelineId
make_rect(Rig *rig) {
    return make_graphics(rig, RECT_SHADER, true, GIR_NULLPTR, 0, sizeof(RectPush), GIR_NULLPTR, 0);
}

// a target that is read back to host memory
typedef struct Target Target;
struct Target {
    GirBuffer buffer;
    GirValueId image;
};

static Target
make_target(Rig *rig) {
    return (Target){
        .buffer = rig_buffer(
            rig,
            SIZE * SIZE * sizeof(u32),
            GIR_BUFFER_USAGE_TRANSFER_DST,
            GIR_MEMORY_LOCATION_GPU_TO_CPU
        ),
    };
}

static void
target_begin(Target *target, GirModule *module) {
    const GirImageInfo info = image_info(
        SIZE,
        SIZE,
        GIR_FORMAT_RGBA8_UNORM,
        GIR_IMAGE_USAGE_COLOR_ATTACHMENT | GIR_IMAGE_USAGE_TRANSFER_SRC |
            GIR_IMAGE_USAGE_TRANSFER_DST | GIR_IMAGE_USAGE_SAMPLED
    );
    target->image = gir_transient_image(module, &info);
    gir_clear(module, target->image, &(GirClearValue){.color_f32 = {0.0f, 0.0f, 0.0f, 1.0f}});
}

static void
target_read(Target *target, GirModule *module) {
    const GirValueId buffer = gir_import_buffer(module, &target->buffer, GIR_ACCESS_NONE);
    gir_copy_image_to_buffer(module, target->image, buffer);
}

static u32
target_at(const Target *target, u32 x, u32 y) {
    return ((const u32 *)target->buffer.mapped)[y * SIZE + x];
}

#define BLACK 0xFF000000u
#define RED   0xFF0000FFu
#define GREEN 0xFF00FF00u
#define BLUE  0xFFFF0000u

static void
check_at(const Target *target, u32 x, u32 y, u32 expected, int line) {
    const u32 found = target_at(target, x, y);
    if (found != expected) {
        fprintf(
            stderr,
            "%s:%d: %s: pixel %u %u is %08x, expected %08x\n",
            __FILE__,
            line,
            current_test,
            x,
            y,
            found,
            expected
        );
        gir_test_failed = 1;
    }
}

#define CHECK_AT(target, x, y, expected) check_at((target), (x), (y), (expected), __LINE__)

static RectPush
rect(f32 left, f32 top, f32 right, f32 bottom, u32 color, f32 depth) {
    return (RectPush){
        .rect = {left, top, right, bottom},
        .color =
            {
                (f32)(color & 0xFF) / 255.0f,
                (f32)((color >> 8) & 0xFF) / 255.0f,
                (f32)((color >> 16) & 0xFF) / 255.0f,
                (f32)(color >> 24) / 255.0f,
            },
        .depth = depth,
    };
}

static void
draw_rect(GirModule *module, RectPush push) {
    gir_push_constant_bytes(module, 0, sizeof(push), &push);
    gir_draw(module, 6, 1);
}

static void
begin_color(GirModule *module, GirValueId image) {
    const GirResourceAccess access = {image, GIR_ACCESS_COLOR_RW};
    gir_begin_rendering(module, &access, 1);
}

// clip space y points down, and windings are as seen on the screen
static void
test_orientation(const Env *env) {
    Rig rig;
    if (!rig_init(&rig, env, "orientation")) {
        return;
    }

    const GirPipelineId pipeline = make_rect(&rig);
    Target target = make_target(&rig);
    GirModule *module = rig_begin(&rig);
    target_begin(&target, module);
    begin_color(module, target.image);
    gir_bind_graphics_pipeline(module, pipeline);
    draw_rect(module, rect(-1.0f, -1.0f, 0.0f, 0.0f, RED, 0.0f));
    gir_set_rasterization(
        module,
        &(GirRasterizationState){
            .cull_mode = GIR_CULL_MODE_BACK,
            .front_face = GIR_FRONT_FACE_CLOCKWISE,
        }
    );
    draw_rect(module, rect(0.0f, -1.0f, 1.0f, 0.0f, GREEN, 0.0f));
    gir_set_rasterization(
        module,
        &(GirRasterizationState){
            .cull_mode = GIR_CULL_MODE_BACK,
            .front_face = GIR_FRONT_FACE_COUNTER_CLOCKWISE,
        }
    );
    draw_rect(module, rect(-1.0f, 0.0f, 0.0f, 1.0f, BLUE, 0.0f));
    gir_end_rendering(module);
    target_read(&target, module);
    CHECK(rig_run(&rig) == GIR_SUCCESS);
    CHECK_AT(&target, 0, 0, RED);
    CHECK_AT(&target, SIZE / 2 - 1, SIZE / 2 - 1, RED);
    CHECK_AT(&target, SIZE / 2, 0, GREEN);
    CHECK_AT(&target, 0, SIZE - 1, BLACK);
    CHECK_AT(&target, SIZE - 1, SIZE - 1, BLACK);
    rig_free_buffer(&rig, &target.buffer);
    free_pipeline(&rig, pipeline);
    rig_free(&rig);
}

static void
record_viewports(void *user, GirRecorder *recorder) {
    (void)user;
    const GirRect2D area = gir_recorder_render_area(recorder);
    CHECK(area.width == SIZE && area.height == SIZE);
    const GirRect2DSpec all = gir_rect2d_framebuffer();
    gir_recorder_set_scissor(recorder, 0, &all);
    // half the target, on the right
    const GirViewport right = {
        .rect = gir_rect2d_absolute(SIZE / 2, 0, SIZE / 2, SIZE),
        .max_depth = 1.0f,
    };
    gir_recorder_set_viewport(recorder, 0, &right);
    const RectPush top = rect(-1.0f, -1.0f, 1.0f, 0.0f, GREEN, 0.0f);
    gir_recorder_push_constant_bytes(recorder, 0, &top, sizeof(top));
    gir_recorder_draw(recorder, 6, 1, 0, 0);
    // past the edges, where the scissor is cut down to the target
    const GirRect2DSpec corner = gir_rect2d_absolute(-10, SIZE - 8, 18, 100);
    gir_recorder_set_scissor(recorder, 0, &corner);
    const GirViewport whole = GIR_VIEWPORT_FRAMEBUFFER;
    gir_recorder_set_viewport(recorder, 0, &whole);
    const RectPush full = rect(-1.0f, -1.0f, 1.0f, 1.0f, BLUE, 0.0f);
    gir_recorder_push_constant_bytes(recorder, 0, &full, sizeof(full));
    gir_recorder_draw(recorder, 6, 1, 0, 0);
}

static void
test_viewports(const Env *env) {
    Rig rig;
    if (!rig_init(&rig, env, "viewports")) {
        return;
    }

    const GirPipelineId pipeline = make_rect(&rig);
    Target target = make_target(&rig);
    // the same shape twice, so the second frame runs a cached plan
    for (u32 frame = 0; frame < 2; frame++) {
        GirModule *module = rig_begin(&rig);
        target_begin(&target, module);
        begin_color(module, target.image);
        gir_bind_graphics_pipeline(module, pipeline);
        gir_set_dynamic_state(module, GIR_DYNAMIC_STATE_VIEWPORT | GIR_DYNAMIC_STATE_SCISSOR);
        gir_set_viewport(module, 0, &GIR_VIEWPORT_FRAMEBUFFER);
        gir_set_scissor(module, 0, &(GirRect2DSpec){0});
        gir_record(module, record_viewports, GIR_NULLPTR, 0);
        gir_end_rendering(module);
        target_read(&target, module);
        CHECK(rig_run(&rig) == GIR_SUCCESS);
        CHECK_AT(&target, SIZE / 2, 0, GREEN);
        CHECK_AT(&target, SIZE - 1, SIZE / 2 - 1, GREEN);
        CHECK_AT(&target, SIZE - 1, SIZE / 2, BLACK);
        CHECK_AT(&target, SIZE / 2 - 1, 0, BLACK);
        CHECK_AT(&target, 0, SIZE - 1, BLUE);
        CHECK_AT(&target, 7, SIZE - 8, BLUE);
        CHECK_AT(&target, 8, SIZE - 8, BLACK);
        CHECK_AT(&target, 7, SIZE - 9, BLACK);
    }

    CHECK(gir_context_stats(rig.context).hits == 1);
    rig_free_buffer(&rig, &target.buffer);
    free_pipeline(&rig, pipeline);
    rig_free(&rig);
}

static const char MESH_SHADER[] =
    "struct In { @location(0) at: vec2<f32>, @location(1) color: vec4<f32> }\n"
    "struct Out { @builtin(position) position: vec4<f32>, @location(0) color: vec4<f32> }\n"
    "@vertex fn vertex(in: In, @builtin(instance_index) instance: u32) -> Out {\n"
    "    let shift = vec2<f32>(f32(instance), 0.0);\n"
    "    return Out(vec4<f32>(in.at + shift, 0.0, 1.0), in.color);\n"
    "}\n"
    "@fragment fn fragment(in: Out) -> @location(0) vec4<f32> { return in.color; }\n";

typedef struct Vertex Vertex;
struct Vertex {
    f32 at[2];
    u32 color;
};

static void
test_meshes(const Env *env) {
    Rig rig;
    if (!rig_init(&rig, env, "meshes")) {
        return;
    }

    const GirVertexInput inputs[] = {
        {.location = 0, .format = GIR_FORMAT_RG32_FLOAT},
        {.location = 1, .format = GIR_FORMAT_RGBA8_UNORM},
    };
    const GirPipelineId pipeline =
        make_graphics(&rig, MESH_SHADER, true, GIR_NULLPTR, 0, 0, inputs, 2);
    // the top left quadrant as a strip, with an unused vertex before it
    const Vertex vertices[] = {
        {{9.0f, 9.0f}, BLACK},
        {{-1.0f, -1.0f}, RED},
        {{0.0f, -1.0f}, RED},
        {{-1.0f, 0.0f}, RED},
        {{0.0f, 0.0f}, RED},
    };
    const u16 indices[] = {7, 7, 0, 1, 2, 3};
    const u32 draws[] = {4, 1, 2, 1, 0};
    const GirMemoryLocation location = GIR_MEMORY_LOCATION_CPU_TO_GPU;
    const GirBuffer vertex = rig_buffer(&rig, sizeof(vertices), GIR_BUFFER_USAGE_VERTEX, location);
    const GirBuffer index = rig_buffer(&rig, sizeof(indices), GIR_BUFFER_USAGE_INDEX, location);
    const GirBuffer indirect = rig_buffer(&rig, sizeof(draws), GIR_BUFFER_USAGE_INDIRECT, location);
    memcpy(vertex.mapped, vertices, sizeof(vertices));
    memcpy(index.mapped, indices, sizeof(indices));
    memcpy(indirect.mapped, draws, sizeof(draws));

    Target target = make_target(&rig);
    for (u32 kind = 0; kind < 3; kind++) {
        GirModule *module = rig_begin(&rig);
        target_begin(&target, module);
        const GirValueId vertex_value = gir_import_buffer(module, &vertex, GIR_ACCESS_NONE);
        const GirValueId index_value = gir_import_buffer(module, &index, GIR_ACCESS_NONE);
        const GirValueId draw_value = gir_import_buffer(module, &indirect, GIR_ACCESS_NONE);
        const GirResourceAccess accesses[] = {
            {target.image, GIR_ACCESS_COLOR_RW},
            {vertex_value, GIR_ACCESS_ATTRIBUTE_READ},
            {index_value, GIR_ACCESS_INDEX_READ},
            {draw_value, GIR_ACCESS_INDIRECT_READ},
        };
        gir_begin_rendering(module, accesses, 4);
        gir_bind_graphics_pipeline(module, pipeline);
        gir_set_primitive_topology(module, GIR_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP);
        gir_bind_vertex_buffer(module, 0, vertex_value, 0);
        gir_bind_index_buffer(module, index_value, GIR_INDEX_TYPE_U16, 0);
        switch (kind) {
        case 0: gir_draw_range(module, 4, 2, 1, 0); break;
        case 1: gir_draw_indexed_range(module, 4, 2, 2, 1, 0); break;
        default: gir_draw_indexed_indirect(module, draw_value, 1, 0, 20); break;
        }

        gir_end_rendering(module);
        target_read(&target, module);
        CHECK(rig_run(&rig) == GIR_SUCCESS);
        CHECK_AT(&target, 0, 0, RED);
        CHECK_AT(&target, SIZE / 2 - 1, SIZE / 2 - 1, RED);
        // the second instance, which the indirect draw does not have
        CHECK_AT(&target, SIZE - 1, 0, kind < 2 ? RED : BLACK);
        CHECK_AT(&target, 0, SIZE / 2, BLACK);
    }

    rig_free_buffer(&rig, &target.buffer);
    rig_free_buffer(&rig, &indirect);
    rig_free_buffer(&rig, &index);
    rig_free_buffer(&rig, &vertex);
    free_pipeline(&rig, pipeline);
    rig_free(&rig);
}

// depth and stencil keep what later draws cover, and blending adds what it lets through
static void
test_fixed_function(const Env *env) {
    Rig rig;
    if (!rig_init(&rig, env, "depth, stencil and blending")) {
        return;
    }

    const GirPipelineId pipeline = make_rect(&rig);
    const GirPipelineId depth_only =
        make_graphics(&rig, RECT_VERTEX, false, GIR_NULLPTR, 0, sizeof(RectPush), GIR_NULLPTR, 0);
    Target target = make_target(&rig);
    GirModule *module = rig_begin(&rig);
    target_begin(&target, module);
    const GirImageInfo info = image_info(
        SIZE,
        SIZE,
        GIR_FORMAT_D24_PLUS_S8_UINT,
        GIR_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT | GIR_IMAGE_USAGE_TRANSFER_DST
    );
    const GirValueId depth = gir_transient_image(module, &info);
    gir_clear(module, depth, &(GirClearValue){.depth_stencil = {1.0f, 3}});
    const GirResourceAccess first = {depth, GIR_ACCESS_DEPTH_STENCIL_RW};
    const GirDepthState less = {
        .is_test_enabled = true,
        .is_write_enabled = true,
        .compare_op = GIR_COMPARE_OP_LESS,
    };
    const GirStencilFaceState mark = {
        .pass_op = GIR_STENCIL_OP_REPLACE,
        .compare_mask = 0xFF,
        .write_mask = 0xFF,
        .reference = 9,
    };
    gir_begin_rendering(module, &first, 1);
    gir_bind_graphics_pipeline(module, depth_only);
    gir_set_depth(module, &less);
    gir_set_stencil(module, &(GirStencilState){true, mark, mark});
    draw_rect(module, rect(-1.0f, -1.0f, 0.0f, 1.0f, 0, 0.5f));
    gir_end_rendering(module);

    const GirResourceAccess second[] = {
        {target.image, GIR_ACCESS_COLOR_RW},
        {depth, GIR_ACCESS_DEPTH_STENCIL_READ},
    };
    GirStencilFaceState only = mark;
    only.pass_op = GIR_STENCIL_OP_KEEP;
    only.compare_op = GIR_COMPARE_OP_EQUAL;
    gir_begin_rendering(module, second, 2);
    gir_bind_graphics_pipeline(module, pipeline);
    GirDepthState read = less;
    read.is_write_enabled = false;
    gir_set_depth(module, &read);
    // behind what the first pass wrote on the left
    draw_rect(module, rect(-1.0f, -1.0f, 1.0f, 0.0f, RED, 0.75f));
    // where the first pass marked the stencil
    gir_set_depth(module, &(GirDepthState){0});
    gir_set_stencil(module, &(GirStencilState){true, only, only});
    draw_rect(module, rect(-1.0f, 0.0f, 1.0f, 1.0f, GREEN, 0.0f));
    gir_set_stencil(module, &(GirStencilState){0});
    gir_set_color_blend_preset(module, 0, GIR_BLEND_PRESET_ADDITIVE);
    draw_rect(module, rect(0.5f, -1.0f, 1.0f, 0.0f, GREEN, 0.0f));
    gir_end_rendering(module);
    target_read(&target, module);
    CHECK(rig_run(&rig) == GIR_SUCCESS);
    CHECK_AT(&target, 0, 0, BLACK);
    CHECK_AT(&target, SIZE / 2, 0, RED);
    CHECK_AT(&target, SIZE - 1, 0, RED | GREEN);
    CHECK_AT(&target, 0, SIZE - 1, GREEN);
    CHECK_AT(&target, SIZE / 2, SIZE - 1, BLACK);
    rig_free_buffer(&rig, &target.buffer);
    free_pipeline(&rig, depth_only);
    free_pipeline(&rig, pipeline);
    rig_free(&rig);
}

static void
test_multisampling(const Env *env) {
    Rig rig;
    if (!rig_init(&rig, env, "multisampling")) {
        return;
    }

    const GirPipelineId pipeline = make_rect(&rig);
    Target target = make_target(&rig);
    GirModule *module = rig_begin(&rig);
    target_begin(&target, module);
    GirImageInfo info = image_info(
        SIZE,
        SIZE,
        GIR_FORMAT_RGBA8_UNORM,
        GIR_IMAGE_USAGE_COLOR_ATTACHMENT | GIR_IMAGE_USAGE_TRANSFER_SRC |
            GIR_IMAGE_USAGE_TRANSFER_DST
    );
    info.samples = GIR_SAMPLES_4;
    const GirValueId samples = gir_transient_image(module, &info);
    gir_clear(module, samples, &(GirClearValue){.color_f32 = {0.0f, 0.0f, 1.0f, 1.0f}});
    begin_color(module, samples);
    gir_bind_graphics_pipeline(module, pipeline);
    // the edge halves the pixels of column 16
    const f32 edge = -1.0f + 2.0f * 16.5f / (f32)SIZE;
    draw_rect(module, rect(-1.0f, -1.0f, edge, 1.0f, RED, 0.0f));
    gir_end_rendering(module);
    gir_resolve(module, samples, target.image);
    target_read(&target, module);
    CHECK(rig_run(&rig) == GIR_SUCCESS);
    CHECK_AT(&target, 0, 0, RED);
    CHECK_AT(&target, SIZE - 1, 0, BLUE);
    const u32 half = target_at(&target, 16, 5);
    CHECK((half & 0xFF) > 0x20 && (half & 0xFF) < 0xE0);
    rig_free_buffer(&rig, &target.buffer);
    free_pipeline(&rig, pipeline);
    rig_free(&rig);
}

// a clear of less than the target is drawn, as WebGPU's own takes it all
// straight to the driver, as the graph clears whole images
static void
test_partial_clear(const Env *env, GirFormat format, GirClearValue first, GirClearValue second) {
    Rig rig;
    if (!rig_init(&rig, env, "partial clear")) {
        return;
    }

    const GIR_BOOL is_color = format != GIR_FORMAT_D24_PLUS_S8_UINT;
    const GirBuffer result = rig_buffer(
        &rig,
        SIZE * SIZE * sizeof(u32),
        GIR_BUFFER_USAGE_TRANSFER_DST,
        GIR_MEMORY_LOCATION_GPU_TO_CPU
    );
    GirDriverFrame *frame = GIR_NULLPTR;
    CHECK(rig.driver.begin_frame(rig.driver.user, GIR_NULLPTR, &frame) == GIR_SUCCESS);
    const GirImageInfo info = image_info(
        SIZE,
        SIZE,
        format,
        GIR_IMAGE_USAGE_TRANSFER_SRC | GIR_IMAGE_USAGE_TRANSFER_DST |
            (is_color ? GIR_IMAGE_USAGE_COLOR_ATTACHMENT : GIR_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT)
    );
    GirImage image = gir_webgpu_image(GIR_NULLPTR, &info);
    CHECK(rig.driver.create_image(frame, &info, &image) == GIR_SUCCESS);
    GirCommandList list;
    CHECK(rig.driver.begin_commands(frame, GIR_DOMAIN_GRAPHICS, &list) == GIR_SUCCESS);
    const GirImageView view = {.image = image, .range = {0, 1, 0, 1}, .format = info.format};
    rig.driver.cmd_begin_label(frame, list, "partial clear");
    rig.driver.cmd_clear_image(frame, list, &view, &first);
    const GirRenderingAttachment attachment = {
        .image = view,
        .access = is_color ? GIR_ACCESS_COLOR_WRITE : GIR_ACCESS_DEPTH_STENCIL_RW,
        .load_op = GIR_LOAD_OP_CLEAR,
        .clear = second,
    };
    GirRenderingInfo rendering = {
        .area = {.x = 8, .y = 4, .width = 16, .height = 8},
        .layer_count = 1,
    };
    if (is_color) {
        rendering.colors_len = 1;
        rendering.colors = &attachment;
    } else {
        rendering.has_depth = true;
        rendering.depth = attachment;
    }

    rig.driver.cmd_begin_rendering(frame, list, &rendering);
    rig.driver.cmd_end_rendering(frame, list);
    rig.driver.cmd_end_label(frame, list);
    const GirBufferImageCopy region = {
        .layer_count = 1,
        .aspect = is_color ? GIR_ASPECT_COLOR : GIR_ASPECT_STENCIL,
    };
    rig.driver.cmd_copy_image_to_buffer(frame, list, &view, &result, &region);
    const GirSubmit submit = {
        .domain = GIR_DOMAIN_GRAPHICS,
        .command_lists_len = 1,
        .command_lists = &list,
    };
    GirSyncPoint point;
    CHECK(rig.driver.submit_frame(frame, &submit, 1, GIR_NULLPTR, 0, &point) == GIR_SUCCESS);
    CHECK(gir_wait(&rig.driver, point, GIR_WAIT_FOREVER) == GIR_SUCCESS);
    const u32 outside = is_color ? first.color_u32[0] : first.depth_stencil.stencil;
    const u32 inside = is_color ? second.color_u32[0] : second.depth_stencil.stencil;
    u32 wrong = 0;
    for (u32 y = 0; y < SIZE; y++) {
        for (u32 x = 0; x < SIZE; x++) {
            const u32 at = y * SIZE + x;
            const u32 found =
                is_color ? ((const u32 *)result.mapped)[at] : ((const u8 *)result.mapped)[at];
            const GIR_BOOL is_inside = x >= 8 && x < 24 && y >= 4 && y < 12;
            wrong += found != (is_inside ? inside : outside);
        }
    }

    CHECK(wrong == 0);
    rig_free_buffer(&rig, &result);
    rig_free(&rig);
}

// every level is drawn from the one above it, and an sRGB view of a linear image converts
static void
test_blits(const Env *env) {
    Rig rig;
    if (!rig_init(&rig, env, "blits")) {
        return;
    }

    const GirPipelineId pipeline = make_rect(&rig);
    Target target = make_target(&rig);
    GirModule *module = rig_begin(&rig);
    target_begin(&target, module);
    GirImageInfo info = image_info(
        128,
        128,
        GIR_FORMAT_RGBA8_UNORM,
        GIR_IMAGE_USAGE_COLOR_ATTACHMENT | GIR_IMAGE_USAGE_TRANSFER_SRC |
            GIR_IMAGE_USAGE_TRANSFER_DST | GIR_IMAGE_USAGE_SAMPLED
    );
    info.mip_levels = 3;
    const GirValueId chain = gir_transient_image(module, &info);
    gir_clear(module, chain, &(GirClearValue){.color_f32 = {0.0f, 0.0f, 0.0f, 1.0f}});
    begin_color(module, gir_mip(module, chain, 0));
    gir_bind_graphics_pipeline(module, pipeline);
    draw_rect(module, rect(-1.0f, -1.0f, 0.0f, 0.0f, RED, 0.0f));
    draw_rect(module, rect(0.0f, 0.0f, 1.0f, 1.0f, BLUE, 0.0f));
    gir_end_rendering(module);
    gir_generate_mips(module, chain, 0, 3);
    // 32 up to 64 texels, each four times
    gir_blit(module, gir_mip(module, chain, 2), target.image, GIR_FILTER_NEAREST);
    target_read(&target, module);
    CHECK(rig_run(&rig) == GIR_SUCCESS);
    CHECK_AT(&target, 0, 0, RED);
    CHECK_AT(&target, SIZE / 2 - 4, SIZE / 2 - 4, RED);
    CHECK_AT(&target, SIZE - 1, 0, BLACK);
    CHECK_AT(&target, 0, SIZE - 1, BLACK);
    CHECK_AT(&target, SIZE - 1, SIZE - 1, BLUE);

    module = rig_begin(&rig);
    target_begin(&target, module);
    const GirImageInfo encoded = image_info(
        16,
        16,
        GIR_FORMAT_RGBA8_SRGB,
        GIR_IMAGE_USAGE_TRANSFER_SRC | GIR_IMAGE_USAGE_TRANSFER_DST
    );
    const GirValueId srgb = gir_transient_image(module, &encoded);
    gir_clear(module, srgb, &(GirClearValue){.color_f32 = {0.5f, 0.0f, 1.0f, 1.0f}});
    gir_blit(module, srgb, target.image, GIR_FILTER_LINEAR);
    target_read(&target, module);
    CHECK(rig_run(&rig) == GIR_SUCCESS);
    const u32 linear = target_at(&target, 20, 20);
    CHECK((linear & 0xFF) >= 0x7E && (linear & 0xFF) <= 0x81 && (linear & ~0xFFu) == 0xFFFF0000u);
    rig_free_buffer(&rig, &target.buffer);
    free_pipeline(&rig, pipeline);
    rig_free(&rig);
}

// a depth image is sampled, blitted and read back
static void
test_depth_images(const Env *env) {
    Rig rig;
    if (!rig_init(&rig, env, "depth images")) {
        return;
    }

    const GirBuffer dst = rig_buffer(
        &rig,
        20 * 20 * sizeof(f32),
        GIR_BUFFER_USAGE_TRANSFER_DST,
        GIR_MEMORY_LOCATION_GPU_TO_CPU
    );
    GirModule *module = rig_begin(&rig);
    const GirImageUsage usage = GIR_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT |
                                GIR_IMAGE_USAGE_TRANSFER_SRC | GIR_IMAGE_USAGE_TRANSFER_DST;
    const GirImageInfo large = image_info(40, 40, GIR_FORMAT_D32_FLOAT, usage);
    const GirImageInfo small = image_info(20, 20, GIR_FORMAT_D32_FLOAT, usage);
    const GirValueId src = gir_transient_image(module, &large);
    const GirValueId scaled = gir_transient_image(module, &small);
    gir_clear(module, src, &(GirClearValue){.depth_stencil = {0.625f, 0}});
    gir_blit(module, src, scaled, GIR_FILTER_NEAREST);
    // 80 bytes a row, where WebGPU copies whole levels of depth in rows of 256
    gir_copy_image_to_buffer(module, scaled, gir_import_buffer(module, &dst, GIR_ACCESS_NONE));
    CHECK(rig_run(&rig) == GIR_SUCCESS);
    const f32 *depths = dst.mapped;
    u32 wrong = 0;
    for (u32 i = 0; i < 400; i++) {
        wrong += depths[i] != 0.625f;
    }

    CHECK(wrong == 0);
    rig_free_buffer(&rig, &dst);
    rig_free(&rig);
}

// a 3D image's slices are cleared one by one, and one is drawn to
static void
test_3d_images(const Env *env) {
    Rig rig;
    if (!rig_init(&rig, env, "3D images")) {
        return;
    }

    const u32 depth = 4;
    const GirBuffer dst = rig_buffer(
        &rig,
        16 * 16 * depth * sizeof(u32),
        GIR_BUFFER_USAGE_TRANSFER_DST,
        GIR_MEMORY_LOCATION_GPU_TO_CPU
    );
    GirModule *module = rig_begin(&rig);
    GirImageInfo info = image_info(
        16,
        16,
        GIR_FORMAT_R32_UINT,
        GIR_IMAGE_USAGE_TRANSFER_SRC | GIR_IMAGE_USAGE_TRANSFER_DST
    );
    info.extent.depth = depth;
    info.image_type = GIR_IMAGE_TYPE_3D;
    info.view_type = GIR_IMAGE_VIEW_TYPE_3D;
    const GirValueId image = gir_transient_image(module, &info);
    gir_clear(module, image, &(GirClearValue){.color_u32 = {123456789, 0, 0, 0}});
    gir_copy_image_to_buffer(module, image, gir_import_buffer(module, &dst, GIR_ACCESS_NONE));
    CHECK(rig_run(&rig) == GIR_SUCCESS);
    const u32 *texels = dst.mapped;
    u32 wrong = 0;
    for (u32 i = 0; i < 16 * 16 * depth; i++) {
        wrong += texels[i] != 123456789;
    }

    CHECK(wrong == 0);
    rig_free_buffer(&rig, &dst);
    rig_free(&rig);
}

static const char TEXTURED_SHADER[] =
    "struct Quad { rect: vec4<f32>, tint: vec4<f32> }\n"
    "struct Out { @builtin(position) position: vec4<f32>, @location(0) uv: vec2<f32> }\n"
    "struct Targets { @location(0) color: vec4<f32>, @location(1) id: vec4<u32> }\n"
    "@group(0) @binding(0) var<uniform> quad: Quad;\n"
    "@group(2) @binding(1) var image: texture_2d<f32>;\n"
    "@group(2) @binding(4) var nearest: sampler;\n"
    "@vertex fn vertex(@builtin(vertex_index) index: u32) -> Out {\n"
    "    let r = quad.rect;\n"
    "    var corners = array<vec2<f32>, 6>(r.xy, r.zy, r.xw, r.xw, r.zy, r.zw);\n"
    "    var uvs = array<vec2<f32>, 6>(vec2<f32>(0.0, 0.0), vec2<f32>(1.0, 0.0),\n"
    "        vec2<f32>(0.0, 1.0), vec2<f32>(0.0, 1.0), vec2<f32>(1.0, 0.0), vec2<f32>(1.0, 1.0));\n"
    "    // read here too, so both stages see the group\n"
    "    let size = textureDimensions(image);\n"
    "    var out: Out;\n"
    "    out.position = vec4<f32>(corners[index], 0.0, f32(size.x) / f32(size.x));\n"
    "    out.uv = uvs[index];\n"
    "    return out;\n"
    "}\n"
    "@fragment fn fragment(in: Out) -> Targets {\n"
    "    let color = textureSample(image, nearest, in.uv) * quad.tint;\n"
    "    return Targets(color, vec4<u32>(u32(in.position.x), u32(in.position.y), 7u, 1u));\n"
    "}\n";

// two targets, a persistent texture and a uniform buffer whose offset changes between the draws
static void
test_textured(const Env *env) {
    Rig rig;
    if (!rig_init(&rig, env, "textured")) {
        return;
    }

    const GirDescriptorBinding bindings[] = {
        binding(0, 0, GIR_DESCRIPTOR_TYPE_UNIFORM_BUFFER, GIR_DESCRIPTOR_USAGE_UNIFORM),
        binding(2, 1, GIR_DESCRIPTOR_TYPE_SAMPLED_IMAGE, GIR_DESCRIPTOR_USAGE_SAMPLED),
        binding(2, 4, GIR_DESCRIPTOR_TYPE_SAMPLER, GIR_DESCRIPTOR_USAGE_SAMPLED),
    };
    const GirPipelineId pipeline =
        make_graphics(&rig, TEXTURED_SHADER, true, bindings, 3, 0, GIR_NULLPTR, 0);
    const WGPUSampler sampler = make_sampler(env, WGPUFilterMode_Nearest);
    const GirExternalSampler external = {.handle = (u64)(uintptr_t)sampler};

    const GirAllocator persistent = gir_persistent_allocator(&rig.driver);
    GirImageInfo info = image_info(
        2,
        2,
        GIR_FORMAT_RGBA8_UNORM,
        GIR_IMAGE_USAGE_SAMPLED | GIR_IMAGE_USAGE_TRANSFER_DST
    );
    GirImage texture = {0};
    CHECK(gir_allocate_image(&persistent, &info, &texture) == GIR_SUCCESS);
    const u32 texels[] = {RED, GREEN, BLUE, 0xFFFFFFFFu};
    const f32 quads[2][8] = {
        {-1.0f, -1.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f},
        {0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f},
    };
    const GirBuffer uniforms =
        rig_buffer(&rig, 512, GIR_BUFFER_USAGE_UNIFORM, GIR_MEMORY_LOCATION_CPU_TO_GPU);
    memcpy(uniforms.mapped, quads[0], sizeof(quads[0]));
    memcpy((u8 *)uniforms.mapped + 256, quads[1], sizeof(quads[1]));
    const GirBuffer upload = rig_buffer(
        &rig,
        sizeof(texels),
        GIR_BUFFER_USAGE_TRANSFER_SRC,
        GIR_MEMORY_LOCATION_CPU_TO_GPU
    );
    memcpy(upload.mapped, texels, sizeof(texels));
    const GirBuffer ids = rig_buffer(
        &rig,
        SIZE * SIZE * 8,
        GIR_BUFFER_USAGE_TRANSFER_DST,
        GIR_MEMORY_LOCATION_GPU_TO_CPU
    );

    Target target = make_target(&rig);
    // the second frame finds the texture as the first left it
    for (u32 frame = 0; frame < 2; frame++) {
        GirModule *module = rig_begin(&rig);
        target_begin(&target, module);
        info = image_info(
            SIZE,
            SIZE,
            GIR_FORMAT_RGBA16_UINT,
            GIR_IMAGE_USAGE_COLOR_ATTACHMENT | GIR_IMAGE_USAGE_TRANSFER_SRC |
                GIR_IMAGE_USAGE_TRANSFER_DST
        );
        const GirValueId id = gir_transient_image(module, &info);
        gir_clear(module, id, &(GirClearValue){.color_u32 = {9, 9, 9, 9}});
        const GirAccess before = frame == 0 ? GIR_ACCESS_NONE : GIR_ACCESS_FRAGMENT_SAMPLED;
        const GirValueId image = gir_import_image(module, &texture, before);
        const GirValueId uniform = gir_import_buffer(module, &uniforms, GIR_ACCESS_NONE);
        if (frame == 0) {
            const GirValueId from = gir_import_buffer(module, &upload, GIR_ACCESS_NONE);
            gir_copy_buffer_to_image(module, from, image);
        }

        const GirResourceAccess accesses[] = {
            {target.image, GIR_ACCESS_COLOR_RW},
            {id, GIR_ACCESS_COLOR_RW},
            {image, GIR_ACCESS_FRAGMENT_SAMPLED},
            {uniform, GIR_ACCESS_VERTEX_UNIFORM_READ | GIR_ACCESS_FRAGMENT_UNIFORM_READ},
        };
        gir_begin_rendering(module, accesses, 4);
        gir_bind_graphics_pipeline(module, pipeline);
        gir_bind_image(module, 2, 1, image);
        gir_bind_sampler(module, 2, 4, &external);
        gir_bind_buffer_range(module, 0, 0, uniform, 0, 32);
        gir_draw(module, 6, 1);
        gir_bind_buffer_range(module, 0, 0, uniform, 256, 32);
        gir_draw(module, 6, 1);
        gir_end_rendering(module);
        target_read(&target, module);
        gir_copy_image_to_buffer(module, id, gir_import_buffer(module, &ids, GIR_ACCESS_NONE));
        gir_export_to(module, image, GIR_ACCESS_FRAGMENT_SAMPLED, GIR_DOMAIN_GRAPHICS);
        CHECK(rig_run(&rig) == GIR_SUCCESS);
        CHECK_AT(&target, 0, 0, RED);
        CHECK_AT(&target, SIZE / 2 - 1, 0, GREEN);
        CHECK_AT(&target, 0, SIZE / 2 - 1, BLUE);
        CHECK_AT(&target, SIZE - 1, 0, BLACK);
        CHECK_AT(&target, SIZE / 2, SIZE / 2, RED);
        CHECK_AT(&target, SIZE - 1, SIZE / 2, BLACK);
        CHECK_AT(&target, SIZE - 1, SIZE - 1, RED);
        const u16 *id_at = (const u16 *)ids.mapped + (5 * SIZE + 3) * 4;
        // pixels are counted from the top
        CHECK(id_at[0] == 3 && id_at[1] == 5 && id_at[2] == 7 && id_at[3] == 1);
        id_at = (const u16 *)ids.mapped + (SIZE - 1) * 4;
        CHECK(id_at[0] == 9 && id_at[3] == 9);
    }

    gir_free_image(&persistent, &texture);
    rig_free_buffer(&rig, &target.buffer);
    rig_free_buffer(&rig, &ids);
    rig_free_buffer(&rig, &upload);
    rig_free_buffer(&rig, &uniforms);
    wgpuSamplerRelease(sampler);
    free_pipeline(&rig, pipeline);
    rig_free(&rig);
}

typedef struct Flip Flip;
struct Flip {
    const GirDriver *driver;
    f32 y;
    f32 height;
};

static void
record_flip(void *user, GirRecorder *recorder) {
    const Flip *flip = user;
    const GirResolvedViewport viewport = {
        .y = flip->y,
        .width = SIZE,
        .height = flip->height,
        .max_depth = 1.0f,
    };
    flip->driver->cmd_set_viewports(
        gir_recorder_frame(recorder),
        gir_recorder_command_list(recorder),
        0,
        &viewport,
        1
    );
    const RectPush top = rect(-1.0f, -1.0f, 1.0f, -0.5f, RED, 0.0f);
    gir_recorder_push_constant_bytes(recorder, 0, &top, sizeof(top));
    gir_recorder_draw(recorder, 6, 1, 0, 0);
}

// a viewport with a negative height turns y around as on Vulkan, and the winding with it
// the module's own viewports have none, so a callback asks the driver for it
static void
test_y_up(const Env *env) {
    Rig rig;
    if (!rig_init(&rig, env, "y up")) {
        return;
    }

    const GirPipelineId pipeline = make_rect(&rig);
    Target target = make_target(&rig);
    for (u32 i = 0; i < 2; i++) {
        const GIR_BOOL is_flipped = i == 1;
        GirModule *module = rig_begin(&rig);
        target_begin(&target, module);
        begin_color(module, target.image);
        gir_bind_graphics_pipeline(module, pipeline);
        gir_set_dynamic_state(module, GIR_DYNAMIC_STATE_VIEWPORT);
        gir_set_viewport(module, 0, &GIR_VIEWPORT_FRAMEBUFFER);
        // turned over, what faced the front faces the back
        gir_set_rasterization(
            module,
            &(GirRasterizationState){
                .cull_mode = GIR_CULL_MODE_BACK,
                .front_face =
                    is_flipped ? GIR_FRONT_FACE_COUNTER_CLOCKWISE : GIR_FRONT_FACE_CLOCKWISE,
            }
        );
        const Flip flip = {
            .driver = &rig.driver,
            .y = is_flipped ? SIZE : 0.0f,
            .height = is_flipped ? -(f32)SIZE : (f32)SIZE,
        };
        gir_record(module, record_flip, &flip, sizeof(flip));
        gir_end_rendering(module);
        target_read(&target, module);
        CHECK(rig_run(&rig) == GIR_SUCCESS);
        CHECK_AT(&target, 5, 0, is_flipped ? BLACK : RED);
        CHECK_AT(&target, 5, SIZE - 1, is_flipped ? RED : BLACK);
        CHECK_AT(&target, 5, SIZE / 2, BLACK);
    }

    rig_free_buffer(&rig, &target.buffer);
    free_pipeline(&rig, pipeline);
    rig_free(&rig);
}

static void
test_topologies(const Env *env) {
    Rig rig;
    if (!rig_init(&rig, env, "topologies")) {
        return;
    }

    const GirPipelineId pipeline = make_rect(&rig);
    Target target = make_target(&rig);
    const GirPrimitiveTopology topologies[] = {
        GIR_PRIMITIVE_TOPOLOGY_POINT_LIST,
        GIR_PRIMITIVE_TOPOLOGY_LINE_LIST,
        GIR_PRIMITIVE_TOPOLOGY_LINE_STRIP,
    };
    for (u32 i = 0; i < ARRAY_LEN(topologies); i++) {
        GirModule *module = rig_begin(&rig);
        target_begin(&target, module);
        begin_color(module, target.image);
        gir_bind_graphics_pipeline(module, pipeline);
        gir_set_primitive_topology(module, topologies[i]);
        // corners in the middle of pixels 8 and 40
        const f32 low = -1.0f + 2.0f * 8.5f / (f32)SIZE;
        const f32 high = -1.0f + 2.0f * 40.5f / (f32)SIZE;
        const RectPush push = rect(low, low, high, high, RED, 0.0f);
        gir_push_constant_bytes(module, 0, sizeof(push), &push);
        gir_draw(module, 2, 1);
        gir_end_rendering(module);
        target_read(&target, module);
        CHECK(rig_run(&rig) == GIR_SUCCESS);
        CHECK_AT(&target, 8, 8, RED);
        CHECK_AT(&target, 24, 8, i == 0 ? BLACK : RED);
        CHECK_AT(&target, 24, 24, BLACK);
    }

    rig_free_buffer(&rig, &target.buffer);
    free_pipeline(&rig, pipeline);
    rig_free(&rig);
}

// between formats of one size, within one level, and from the stencil of a combined format
static void
test_odd_copies(const Env *env) {
    Rig rig;
    if (!rig_init(&rig, env, "odd copies")) {
        return;
    }

    const GirImageUsage usage = GIR_IMAGE_USAGE_TRANSFER_SRC | GIR_IMAGE_USAGE_TRANSFER_DST;
    const GirBuffer raw = rig_buffer(
        &rig,
        16 * 16 * sizeof(u32),
        GIR_BUFFER_USAGE_TRANSFER_DST,
        GIR_MEMORY_LOCATION_GPU_TO_CPU
    );
    const GirBuffer marks =
        rig_buffer(&rig, 20 * 20, GIR_BUFFER_USAGE_TRANSFER_DST, GIR_MEMORY_LOCATION_GPU_TO_CPU);
    GirModule *module = rig_begin(&rig);
    const GirImageInfo color_info = image_info(16, 16, GIR_FORMAT_RGBA8_UNORM, usage);
    const GirImageInfo uint_info = image_info(16, 16, GIR_FORMAT_R32_UINT, usage);
    const GirImageInfo small_info = image_info(8, 8, GIR_FORMAT_R32_UINT, usage);
    const GirImageInfo stencil_info = image_info(20, 20, GIR_FORMAT_D24_PLUS_S8_UINT, usage);
    const GirValueId color = gir_transient_image(module, &color_info);
    const GirValueId other = gir_transient_image(module, &uint_info);
    const GirValueId small = gir_transient_image(module, &small_info);
    const GirValueId large = gir_transient_image(module, &uint_info);
    const GirValueId stencil = gir_transient_image(module, &stencil_info);
    gir_clear(module, color, &(GirClearValue){.color_f32 = {0.0f, 0.0f, 1.0f, 1.0f}});
    gir_clear(module, small, &(GirClearValue){.color_u32 = {77}});
    gir_clear(module, stencil, &(GirClearValue){.depth_stencil = {0.5f, 42}});
    gir_copy_image(module, color, other);
    gir_blit(module, small, large, GIR_FILTER_NEAREST);
    const GirImageCopy corner = {.dst_offset = {4, 4, 0}, .extent = {4, 4, 1}, .layer_count = 1};
    gir_copy_image_region(module, large, other, &corner);
    // the corner just written, moved within its own level
    const GirImageCopy moved = {
        .src_offset = {4, 4, 0},
        .dst_offset = {12, 0, 0},
        .extent = {4, 4, 1},
        .layer_count = 1,
    };
    gir_copy_image_region(module, other, other, &moved);
    // neither scales nor converts, so it is a copy
    const GirValueId last = gir_transient_image(module, &uint_info);
    gir_blit(module, other, last, GIR_FILTER_NEAREST);
    gir_copy_image_to_buffer(module, last, gir_import_buffer(module, &raw, GIR_ACCESS_NONE));
    const GirBufferImageCopy aspect = {
        .image_extent = {20, 20, 1},
        .layer_count = 1,
        .aspect = GIR_ASPECT_STENCIL,
    };
    const GirValueId mark = gir_import_buffer(module, &marks, GIR_ACCESS_NONE);
    gir_copy_image_to_buffer_region(module, stencil, mark, &aspect);
    CHECK(rig_run(&rig) == GIR_SUCCESS);

    const u32 *texels = raw.mapped;
    u32 wrong = 0;
    for (u32 y = 0; y < 16; y++) {
        for (u32 x = 0; x < 16; x++) {
            const GIR_BOOL is_copied = x >= 4 && x < 8 && y >= 4 && y < 8;
            const GIR_BOOL is_moved = x >= 12 && y < 4;
            wrong += texels[y * 16 + x] != (is_copied || is_moved ? 77 : BLUE);
        }
    }

    CHECK(wrong == 0);
    const u8 *stencils = marks.mapped;
    for (u32 i = 0; i < 400; i++) {
        wrong += stencils[i] != 42;
    }

    CHECK(wrong == 0);
    rig_free_buffer(&rig, &marks);
    rig_free_buffer(&rig, &raw);
    rig_free(&rig);
}

// what WebGPU lacks fails the frame it is in, and the next one runs
static void
test_unsupported(const Env *env) {
    Rig rig;
    if (!rig_init(&rig, env, "unsupported")) {
        return;
    }

    const GirPipelineId pipeline = make_rect(&rig);
    Target target = make_target(&rig);
    const GirRasterizationState states[] = {
        {.polygon_mode = GIR_POLYGON_MODE_LINE},
        {.cull_mode = GIR_CULL_MODE_FRONT_AND_BACK},
        {.line_width = 2.0f},
        {.is_rasterizer_discard_enabled = true},
    };
    for (u32 i = 0; i < ARRAY_LEN(states) + 2; i++) {
        GirModule *module = rig_begin(&rig);
        target_begin(&target, module);
        begin_color(module, target.image);
        gir_bind_graphics_pipeline(module, pipeline);
        if (i < ARRAY_LEN(states)) {
            gir_set_rasterization(module, &states[i]);
        } else if (i == ARRAY_LEN(states)) {
            gir_set_primitive_topology(module, GIR_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN);
        }

        draw_rect(module, rect(-1.0f, -1.0f, 1.0f, 1.0f, RED, 0.0f));
        gir_end_rendering(module);
        target_read(&target, module);
        const GIR_BOOL is_supported = i > ARRAY_LEN(states);
        CHECK(rig_run(&rig) == (is_supported ? GIR_SUCCESS : GIR_ERROR_UNSUPPORTED));
    }

    CHECK_AT(&target, 0, 0, RED);
    const GirAllocator persistent = gir_persistent_allocator(&rig.driver);
    GirImageInfo info = image_info(16, 16, GIR_FORMAT_RGB32_FLOAT, GIR_IMAGE_USAGE_SAMPLED);
    GirImage image;
    CHECK(gir_allocate_image(&persistent, &info, &image) == GIR_ERROR_UNSUPPORTED);
    info.format = GIR_FORMAT_RGBA8_UNORM;
    info.samples = GIR_SAMPLES_8;
    CHECK(gir_allocate_image(&persistent, &info, &image) == GIR_ERROR_UNSUPPORTED);
    rig_free_buffer(&rig, &target.buffer);
    free_pipeline(&rig, pipeline);
    rig_free(&rig);
}

// buffers and textures of the application's own
static void
test_wrapped(const Env *env) {
    Rig rig;
    if (!rig_init(&rig, env, "wrapped")) {
        return;
    }

    const WGPUTextureDescriptor texture_info = {
        .usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc,
        .dimension = WGPUTextureDimension_2D,
        .size = {SIZE, SIZE, 1},
        .format = WGPUTextureFormat_RGBA8Unorm,
        .mipLevelCount = 1,
        .sampleCount = 1,
    };
    const WGPUBufferDescriptor buffer_info = {
        .usage = WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst,
        .size = SIZE * SIZE * sizeof(u32) + 256,
    };
    const WGPUTexture texture = wgpuDeviceCreateTexture(env->device, &texture_info);
    const WGPUBuffer between = wgpuDeviceCreateBuffer(env->device, &buffer_info);
    const GirImageInfo info = image_info(
        SIZE,
        SIZE,
        GIR_FORMAT_RGBA8_UNORM,
        GIR_IMAGE_USAGE_COLOR_ATTACHMENT | GIR_IMAGE_USAGE_TRANSFER_SRC
    );
    const GirImage image = gir_webgpu_image(texture, &info);
    const GirBuffer buffer = gir_webgpu_buffer(between, 256, SIZE * SIZE * sizeof(u32));
    CHECK(gir_webgpu_image_handle(&image) == texture);
    CHECK(gir_webgpu_buffer_handle(&buffer) == between);

    const GirPipelineId pipeline = make_rect(&rig);
    Target target = make_target(&rig);
    for (u32 frame = 0; frame < 3; frame++) {
        GirModule *module = rig_begin(&rig);
        const GirValueId drawn = gir_import_image(module, &image, GIR_ACCESS_NONE);
        const GirValueId copied = gir_import_buffer(module, &buffer, GIR_ACCESS_NONE);
        const GirValueId read = gir_import_buffer(module, &target.buffer, GIR_ACCESS_NONE);
        begin_color(module, drawn);
        gir_bind_graphics_pipeline(module, pipeline);
        draw_rect(module, rect(-1.0f, -1.0f, 1.0f, 1.0f, frame == 1 ? RED : GREEN, 0.0f));
        gir_end_rendering(module);
        gir_copy_image_to_buffer(module, drawn, copied);
        gir_copy_buffer(module, copied, read, GIR_NULLPTR);
        CHECK(rig_run(&rig) == GIR_SUCCESS);
        CHECK_AT(&target, 3, 60, frame == 1 ? RED : GREEN);
    }

    rig_free_buffer(&rig, &target.buffer);
    free_pipeline(&rig, pipeline);
    rig_free(&rig);
    wgpuBufferRelease(between);
    wgpuTextureRelease(texture);
}

// presenting

#if defined(__linux__)

// libX11 is loaded as the test runs, so building it takes no X11
typedef struct Xlib Xlib;
struct Xlib {
    void *(*open_display)(const char *name);
    int (*close_display)(void *display);
    unsigned long (*root)(void *display);
    unsigned long (*create)(
        void *display, unsigned long parent, int x, int y, unsigned width, unsigned height,
        unsigned border_width, unsigned long border, unsigned long background
    );
    int (*resize)(void *display, unsigned long window, unsigned width, unsigned height);
    int (*destroy)(void *display, unsigned long window);
    int (*sync)(void *display, int is_discarding);
};

static GIR_BOOL
xlib_load(Xlib *x) {
    void *library = dlopen("libX11.so.6", RTLD_NOW | RTLD_LOCAL);
    if (!library) {
        return false;
    }

    const struct {
        const char *name;
        void *function;
    } functions[] = {
        {"XOpenDisplay", &x->open_display},
        {"XCloseDisplay", &x->close_display},
        {"XDefaultRootWindow", &x->root},
        {"XCreateSimpleWindow", &x->create},
        {"XResizeWindow", &x->resize},
        {"XDestroyWindow", &x->destroy},
        {"XSync", &x->sync},
    };
    for (u32 i = 0; i < ARRAY_LEN(functions); i++) {
        void *symbol = dlsym(library, functions[i].name);
        if (!symbol) {
            return false;
        }

        memcpy(functions[i].function, &symbol, sizeof(symbol));
    }

    return true;
}

// a window that is never shown, and the surface and swapchain on it
typedef struct Screen Screen;
struct Screen {
    Xlib x;
    void *display;
    unsigned long window;
    WGPUSurface surface;
    WGPUTextureFormat surface_format;
    GirFormat format;
    GirExtent2D extent;
    GirExternalSwapchain swapchain;
    // what the last frame drew, as rows without padding
    GirBuffer pixels;
};

static GIR_BOOL
screen_pick_format(Screen *screen, const Env *env) {
    WGPUSurfaceCapabilities capabilities = {0};
    if (wgpuSurfaceGetCapabilities(screen->surface, env->adapter, &capabilities) !=
        WGPUStatus_Success) {
        return false;
    }

    // the colors drawn are the same in all of them, but for the order of the channels
    const GirFormat formats[] = {
        GIR_FORMAT_BGRA8_UNORM,
        GIR_FORMAT_RGBA8_UNORM,
        GIR_FORMAT_BGRA8_SRGB,
        GIR_FORMAT_RGBA8_SRGB,
    };
    GIR_BOOL is_found = false;
    for (u32 i = 0; i < ARRAY_LEN(formats) && !is_found; i++) {
        for (usize j = 0; j < capabilities.formatCount && !is_found; j++) {
            is_found = capabilities.formats[j] == gir_webgpu_format(formats[i]);
            screen->format = formats[i];
            screen->surface_format = capabilities.formats[j];
        }
    }

    is_found = is_found && (capabilities.usages & WGPUTextureUsage_CopySrc) != 0;
    wgpuSurfaceCapabilitiesFreeMembers(capabilities);

    return is_found;
}

// false without a window system, or when the adapter does not present to it
static GIR_BOOL
screen_open(Screen *screen, const Env *env) {
    *screen = (Screen){0};
    if (!xlib_load(&screen->x)) {
        return false;
    }

    screen->display = screen->x.open_display(GIR_NULLPTR);
    if (!screen->display) {
        return false;
    }

    screen->window =
        screen->x
            .create(screen->display, screen->x.root(screen->display), 0, 0, SIZE, SIZE, 0, 0, 0);
    screen->x.sync(screen->display, 0);
    const WGPUSurfaceSourceXlibWindow source = {
        .chain = {.sType = WGPUSType_SurfaceSourceXlibWindow},
        .display = screen->display,
        .window = screen->window,
    };
    const WGPUSurfaceDescriptor info = {.nextInChain = (WGPUChainedStruct *)&source.chain};
    screen->surface = wgpuInstanceCreateSurface(env->instance, &info);

    return screen->surface && screen_pick_format(screen, env);
}

static void
screen_close(Screen *screen) {
    if (screen->surface) {
        wgpuSurfaceRelease(screen->surface);
    }

    if (screen->display) {
        screen->x.destroy(screen->display, screen->window);
        screen->x.close_display(screen->display);
    }
}

static void
screen_resize_window(const Screen *screen, u32 width, u32 height) {
    screen->x.resize(screen->display, screen->window, width, height);
    screen->x.sync(screen->display, 0);
}

static void
screen_configure(Screen *screen, Rig *rig, u32 width, u32 height) {
    screen->extent = (GirExtent2D){width, height};
    const WGPUSurfaceConfiguration configuration = {
        .device = rig->env->device,
        .format = screen->surface_format,
        .usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc,
        .width = width,
        .height = height,
        .alphaMode = WGPUCompositeAlphaMode_Auto,
        .presentMode = WGPUPresentMode_Fifo,
    };
    wgpuSurfaceConfigure(screen->surface, &configuration);
    const GirWebgpuSwapchainInfo info = {
        .surface = screen->surface,
        .format = screen->format,
        .extent = screen->extent,
        .usage = GIR_IMAGE_USAGE_COLOR_ATTACHMENT | GIR_IMAGE_USAGE_TRANSFER_SRC,
    };
    CHECK(gir_webgpu_import_swapchain(rig->webgpu, &info, &screen->swapchain) == GIR_SUCCESS);
    screen->pixels = rig_buffer(
        rig,
        (u64)width * height * sizeof(u32),
        GIR_BUFFER_USAGE_TRANSFER_DST,
        GIR_MEMORY_LOCATION_GPU_TO_CPU
    );
}

static void
screen_release(Screen *screen, Rig *rig) {
    gir_webgpu_release_swapchain(rig->webgpu, &screen->swapchain);
    rig_free_buffer(rig, &screen->pixels);
}

enum FrameEnd {
    FRAME_END_PRESENT,
    // goes out, but shows nothing
    FRAME_END_KEEP,
    // draws what WebGPU lacks, so it never goes out
    FRAME_END_FAIL,
};
typedef enum FrameEnd FrameEnd;

// the left half is in color and the right half black
static GirResult
screen_frame(
    const Screen *screen, Rig *rig, GirPipelineId pipeline, u32 color, FrameEnd end,
    GirSyncPoint *point
) {
    GirModule *module = rig_begin(rig);
    const GirValueId image = gir_acquire_next_image(
        module,
        &screen->swapchain,
        screen->format,
        GIR_SAMPLES_1,
        &screen->extent
    );
    gir_clear(module, image, &(GirClearValue){.color_f32 = {0.0f, 0.0f, 0.0f, 1.0f}});
    begin_color(module, image);
    gir_bind_graphics_pipeline(module, pipeline);
    if (end == FRAME_END_FAIL) {
        gir_set_primitive_topology(module, GIR_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN);
    }

    draw_rect(module, rect(-1.0f, -1.0f, 0.0f, 1.0f, color, 0.0f));
    gir_end_rendering(module);
    gir_copy_image_to_buffer(
        module,
        image,
        gir_import_buffer(module, &screen->pixels, GIR_ACCESS_NONE)
    );
    if (end != FRAME_END_KEEP) {
        gir_present(module, image);
    }

    return gir_submit(rig->context, point);
}

static u32
screen_color(const Screen *screen, u32 color) {
    const GIR_BOOL is_bgra =
        screen->format == GIR_FORMAT_BGRA8_UNORM || screen->format == GIR_FORMAT_BGRA8_SRGB;

    return is_bgra ? (color & 0xFF00FF00u) | (color & 0xFF) << 16 | ((color >> 16) & 0xFF) : color;
}

// a surface may turn suboptimal at any time, and its frames still count
static void
screen_run(const Screen *screen, Rig *rig, GirPipelineId pipeline, u32 color, FrameEnd end) {
    GirSyncPoint point;
    const GirResult result = screen_frame(screen, rig, pipeline, color, end, &point);
    CHECK(result == GIR_SUCCESS || result == GIR_SUBOPTIMAL);
    CHECK(point.value != 0);
    CHECK(gir_wait(&rig->driver, point, GIR_WAIT_FOREVER) == GIR_SUCCESS);

    const u32 *pixels = screen->pixels.mapped;
    const u32 width = screen->extent.width;
    u32 wrong = 0;
    for (u32 i = 0; i < width * screen->extent.height; i++) {
        wrong += pixels[i] != screen_color(screen, i % width < width / 2 ? color : BLACK);
    }

    CHECK(wrong == 0);
}

// more than a surface has textures, so one that is lost for good stops the test
#define SCREEN_FRAMES 8u

// a frame that shows nothing leaves its texture to the next one
static void
test_unpresented(const Screen *screen, Rig *rig, GirPipelineId pipeline) {
    for (u32 i = 0; i < SCREEN_FRAMES; i++) {
        screen_run(screen, rig, pipeline, GREEN, FRAME_END_KEEP);
    }

    screen_run(screen, rig, pipeline, RED, FRAME_END_PRESENT);
    for (u32 i = 0; i < SCREEN_FRAMES; i++) {
        GirSyncPoint point;
        const GirResult result = screen_frame(screen, rig, pipeline, GREEN, FRAME_END_FAIL, &point);
        CHECK(result == GIR_ERROR_UNSUPPORTED && point.value == 0);
    }

    screen_run(screen, rig, pipeline, BLUE, FRAME_END_PRESENT);
    const GirDriver *driver = &rig->driver;
    for (u32 i = 0; i < SCREEN_FRAMES; i++) {
        GirDriverFrame *frame;
        CHECK(driver->begin_frame(driver->user, GIR_NULLPTR, &frame) == GIR_SUCCESS);
        u32 index = ~0u;
        GirImage image;
        CHECK(
            driver->swapchain_image(frame, &screen->swapchain, 0, &image) ==
            GIR_ERROR_INVALID_PROGRAM
        );
        CHECK(driver->acquire_next_image(frame, &screen->swapchain, &index) == GIR_SUCCESS);
        CHECK(index == 0);
        CHECK(driver->swapchain_image(frame, &screen->swapchain, 0, &image) == GIR_SUCCESS);
        CHECK(image.extent.width == screen->extent.width);
        CHECK(image.extent.height == screen->extent.height);
        // a surface has one texture at a time
        CHECK(
            driver->acquire_next_image(frame, &screen->swapchain, &index) == GIR_ERROR_UNSUPPORTED
        );
        driver->abort_frame(frame);
    }
}

static void
test_presenting(const Env *env) {
    Screen screen;
    if (!screen_open(&screen, env)) {
        printf("SKIP: no window that the adapter presents to\n");
        screen_close(&screen);

        return;
    }

    Rig rig;
    if (!rig_init(&rig, env, "presenting")) {
        screen_close(&screen);

        return;
    }

    GirExternalSwapchain rejected;
    const GirWebgpuSwapchainInfo no_surface = {.format = screen.format, .extent = {SIZE, SIZE}};
    const GirWebgpuSwapchainInfo no_format = {
        .surface = screen.surface,
        .format = GIR_FORMAT_RGB32_FLOAT,
        .extent = {SIZE, SIZE},
    };
    CHECK(gir_webgpu_import_swapchain(rig.webgpu, &no_surface, &rejected) == GIR_ERROR_DRIVER);
    CHECK(gir_webgpu_import_swapchain(rig.webgpu, &no_format, &rejected) == GIR_ERROR_DRIVER);

    const GirPipelineId pipeline = make_rect(&rig);
    const u32 colors[] = {RED, GREEN, BLUE};
    screen_configure(&screen, &rig, SIZE, SIZE);
    for (u32 i = 0; i < SCREEN_FRAMES; i++) {
        screen_run(&screen, &rig, pipeline, colors[i % 3], FRAME_END_PRESENT);
    }

    // the swapchain's image changes from frame to frame, and the plan does not
    CHECK(gir_context_stats(rig.context).misses == 1);
    test_unpresented(&screen, &rig, pipeline);

    // the last frame kept its texture, which has to be gone before the surface is configured again
    screen_resize_window(&screen, 96, 80);
    screen_release(&screen, &rig);
    screen_configure(&screen, &rig, 96, 80);
    for (u32 i = 0; i < SCREEN_FRAMES; i++) {
        screen_run(&screen, &rig, pipeline, colors[i % 3], FRAME_END_PRESENT);
    }

    // a window of another size than its surface shows up in what a frame returns
    screen_resize_window(&screen, 48, 32);
    GirResult result = GIR_SUCCESS;
    for (u32 i = 0; i < SCREEN_FRAMES && result == GIR_SUCCESS; i++) {
        GirSyncPoint point;
        result = screen_frame(&screen, &rig, pipeline, GREEN, FRAME_END_PRESENT, &point);
        CHECK((point.value != 0) == (result == GIR_SUCCESS || result == GIR_SUBOPTIMAL));
    }

    CHECK(result == GIR_ERROR_OUT_OF_DATE || result == GIR_SUBOPTIMAL);
    screen_release(&screen, &rig);
    screen_configure(&screen, &rig, 48, 32);
    screen_run(&screen, &rig, pipeline, BLUE, FRAME_END_PRESENT);

    screen_release(&screen, &rig);
    wgpuSurfaceUnconfigure(screen.surface);
    free_pipeline(&rig, pipeline);
    rig_free(&rig);
    screen_close(&screen);
}

#else

static void
test_presenting(const Env *env) {
    (void)env;
    printf("SKIP: no window system support in this test\n");
}

#endif

int
main(void) {
    test_parser();
    Env env;
    const GIR_BOOL has_device = env_init(&env);
    if (!has_device) {
        printf("SKIP: no usable WebGPU adapter or device\n");
    } else {
        test_registry(&env);
        test_dispatch(&env, DISPATCH_INVOCATIONS, "invocations");
        test_dispatch(&env, DISPATCH_GROUPS, "groups");
        test_dispatch(&env, DISPATCH_SPECIALIZED, "specialized");
        test_dispatch(&env, DISPATCH_INDIRECT, "indirect");
        test_frames(&env);
        test_free_in_flight(&env);
        test_threads(&env);
        test_buffer_transfers(&env);
        test_image_copies(&env, false, "image copies from the host");
        test_image_copies(&env, true, "image copies on the device");
        test_byte_rows(&env);
        test_images(&env);
        test_orientation(&env);
        test_viewports(&env);
        test_meshes(&env);
        test_fixed_function(&env);
        test_multisampling(&env);
        const GirClearValue floats[] = {{.color_f32 = {0.25f}}, {.color_f32 = {-3.5f}}};
        const GirClearValue uints[] = {{.color_u32 = {70000}}, {.color_u32 = {4000000000u}}};
        const GirClearValue ints[] = {{.color_i32 = {-70000}}, {.color_i32 = {2000000001}}};
        const GirClearValue depths[] = {{.depth_stencil = {0.5f, 42}}, {.depth_stencil = {1.0f, 7}}};
        test_partial_clear(&env, GIR_FORMAT_R32_FLOAT, floats[0], floats[1]);
        test_partial_clear(&env, GIR_FORMAT_R32_UINT, uints[0], uints[1]);
        test_partial_clear(&env, GIR_FORMAT_R32_SINT, ints[0], ints[1]);
        test_partial_clear(&env, GIR_FORMAT_D24_PLUS_S8_UINT, depths[0], depths[1]);
        test_blits(&env);
        test_depth_images(&env);
        test_3d_images(&env);
        test_textured(&env);
        test_y_up(&env);
        test_topologies(&env);
        test_odd_copies(&env);
        test_unsupported(&env);
        test_wrapped(&env);
        test_presenting(&env);
    }

    env_free(&env);
    if (webgpu_errors) {
        fprintf(stderr, "%d WebGPU errors\n", webgpu_errors);
    }

    if (gir_test_failed) {
        return 1;
    }

    return has_device ? 0 : SKIPPED;
}
