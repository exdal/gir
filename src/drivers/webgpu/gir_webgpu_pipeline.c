#include "base/gir_hash.h"
#include "drivers/webgpu/gir_webgpu.h"
#include "ir/gir_ir.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define GIR_WEBGPU_PIPELINE_ARENA GIR_KB(64)
#define GIR_WEBGPU_STAGES                                                                          \
    (GIR_SHADER_STAGE_VERTEX | GIR_SHADER_STAGE_FRAGMENT | GIR_SHADER_STAGE_COMPUTE)
// the first word of SPIR-V, which WebGPU does not take
#define GIR_WEBGPU_SPIRV_MAGIC 0x07230203u
// the digits of a u32 and their end
#define GIR_WEBGPU_ID_SIZE 11

static GirResult
gir_webgpu_reject(const GirPipelineInfo *info, GirResult result, const char *format, ...) {
    va_list args;
    va_start(args, format);
    fprintf(stderr, "gir: pipeline \"%s\": ", info->name ? info->name : "");
    vfprintf(stderr, format, args);
    fputc('\n', stderr);
    va_end(args);

    return result;
}

GirWebgpuPipeline *
gir_webgpu_pipeline(const GirWebgpuContext *context, GirPipelineId id) {
    if (id >= context->pipelines.len || !context->pipelines.data[id].arena) {
        return GIR_NULLPTR;
    }

    return &context->pipelines.data[id];
}

static GirResult
gir_webgpu_check_shaders(const GirPipelineInfo *info, GirShaderStage *stages) {
    if (info->shaders_len == 0 || !info->shaders) {
        return GIR_ERROR_INVALID_PIPELINE;
    }

    GirShaderStage seen = GIR_SHADER_STAGE_NONE;
    for (u32 i = 0; i < info->shaders_len; i++) {
        const GirShaderInfo *shader = &info->shaders[i];
        const GIR_BOOL is_one_stage =
            shader->stage != GIR_SHADER_STAGE_NONE && (shader->stage & (shader->stage - 1)) == 0;
        if (!is_one_stage || !shader->code || shader->code_size == 0) {
            return GIR_ERROR_INVALID_PIPELINE;
        }

        if ((shader->stage & GIR_WEBGPU_STAGES) == 0) {
            return GIR_ERROR_UNSUPPORTED;
        }

        if ((seen & shader->stage) != 0) {
            return GIR_ERROR_INVALID_PIPELINE;
        }

        seen |= shader->stage;
    }

    *stages = seen;
    if (info->has_bindless_set) {
        return GIR_ERROR_UNSUPPORTED;
    }

    const GIR_BOOL is_compute = seen == GIR_SHADER_STAGE_COMPUTE;
    const GIR_BOOL is_graphics =
        (seen & GIR_SHADER_STAGE_VERTEX) != 0 && (seen & GIR_SHADER_STAGE_COMPUTE) == 0;

    return is_compute || is_graphics ? GIR_SUCCESS : GIR_ERROR_INVALID_PIPELINE;
}

static GirResult
gir_webgpu_parse_shaders(Arena *arena, const GirPipelineInfo *info, GirWgslModule *modules) {
    for (u32 i = 0; i < info->shaders_len; i++) {
        const GirShaderInfo *shader = &info->shaders[i];
        const char *code = shader->code;
        usize len = shader->code_size;
        u32 magic = 0;
        memcpy(&magic, code, GIR_MIN(len, sizeof(magic)));
        if (magic == GIR_WEBGPU_SPIRV_MAGIC) {
            return gir_webgpu_reject(
                info,
                GIR_ERROR_UNSUPPORTED,
                "shader %u is SPIR-V, where WebGPU takes WGSL",
                i
            );
        }

        // a string's own end is not part of the code
        while (len > 0 && code[len - 1] == '\0') {
            len--;
        }

        if (!gir_wgsl_parse(arena, code, len, &modules[i])) {
            return gir_webgpu_reject(
                info,
                GIR_ERROR_INVALID_PIPELINE,
                "shader %u: %s",
                i,
                modules[i].error
            );
        }
    }

    return GIR_SUCCESS;
}

// whether the shader's variable is what the reflection says it is
static GIR_BOOL
gir_webgpu_is_declared_as(const WGPUBindGroupLayoutEntry *entry, GirDescriptorType type) {
    switch (type) {
    case GIR_DESCRIPTOR_TYPE_SAMPLER: return entry->sampler.type != 0;
    case GIR_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
    case GIR_DESCRIPTOR_TYPE_SAMPLED_IMAGE: return entry->texture.sampleType != 0;
    case GIR_DESCRIPTOR_TYPE_STORAGE_IMAGE: return entry->storageTexture.access != 0;
    case GIR_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
        return entry->buffer.type == WGPUBufferBindingType_Uniform;
    case GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER:
        return entry->buffer.type == WGPUBufferBindingType_ReadOnlyStorage ||
               entry->buffer.type == WGPUBufferBindingType_Storage;
    default:;
    }

    return false;
}

static GIR_BOOL
gir_webgpu_is_supported_type(GirDescriptorType type) {
    switch (type) {
    case GIR_DESCRIPTOR_TYPE_SAMPLER:
    case GIR_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
    case GIR_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
    case GIR_DESCRIPTOR_TYPE_STORAGE_IMAGE:
    case GIR_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
    case GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER: return true;
    default:;
    }

    return false;
}

// adds what a stage declares to what the earlier ones do, false when they differ
static GIR_BOOL
gir_webgpu_merge_entry(
    WGPUBindGroupLayoutEntry *merged, const WGPUBindGroupLayoutEntry *entry, GirShaderStage stage
) {
    const WGPUShaderStage visibility = merged->visibility | gir_webgpu_shader_stages(stage);
    if (merged->visibility == 0) {
        *merged = *entry;
        merged->visibility = visibility;

        return true;
    }

    // a texture one stage filters is one the other may load from
    const GIR_BOOL is_filtered = merged->texture.sampleType == WGPUTextureSampleType_Float ||
                                 entry->texture.sampleType == WGPUTextureSampleType_Float;
    const GIR_BOOL is_loaded =
        merged->texture.sampleType == WGPUTextureSampleType_UnfilterableFloat ||
        entry->texture.sampleType == WGPUTextureSampleType_UnfilterableFloat;
    const GIR_BOOL is_same_sample =
        merged->texture.sampleType == entry->texture.sampleType || (is_filtered && is_loaded);
    const GIR_BOOL is_same =
        merged->buffer.type == entry->buffer.type && merged->sampler.type == entry->sampler.type &&
        merged->storageTexture.access == entry->storageTexture.access &&
        merged->storageTexture.format == entry->storageTexture.format &&
        merged->storageTexture.viewDimension == entry->storageTexture.viewDimension &&
        merged->texture.viewDimension == entry->texture.viewDimension &&
        merged->texture.multisampled == entry->texture.multisampled && is_same_sample;
    if (is_filtered) {
        merged->texture.sampleType = WGPUTextureSampleType_Float;
    }

    merged->visibility = visibility;

    return is_same;
}

// a binding no shader declares is left out, as a compiler may drop what a shader does not use
static GirResult
gir_webgpu_build_binding(
    const GirPipelineInfo *info, const GirWgslModule *modules,
    const GirDescriptorBinding *reflected, GirWebgpuPipeline *pipeline
) {
    const u32 set = reflected->set;
    const u32 number = reflected->binding;
    const GIR_BOOL is_combined = reflected->type == GIR_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    GirWebgpuBinding binding = {.set = set};
    for (u32 i = 0; i < info->shaders_len; i++) {
        const GirShaderStage stage = info->shaders[i].stage;
        const GirWgslBinding *declared = gir_wgsl_find_binding(&modules[i], set, number);
        if (!declared || (reflected->stages & stage) == 0) {
            continue;
        }

        if (!gir_webgpu_is_declared_as(&declared->entry, reflected->type)) {
            return gir_webgpu_reject(
                info,
                GIR_ERROR_INVALID_PIPELINE,
                "shader %u declares set %u binding %u unlike its reflection",
                i,
                set,
                number
            );
        }

        if (!gir_webgpu_merge_entry(&binding.entry, &declared->entry, stage)) {
            return gir_webgpu_reject(
                info,
                GIR_ERROR_INVALID_PIPELINE,
                "shader %u declares set %u binding %u unlike an earlier shader",
                i,
                set,
                number
            );
        }

        const GirWgslBinding *sampler =
            is_combined ? gir_wgsl_find_binding(&modules[i], set, number + 1) : GIR_NULLPTR;
        if (sampler) {
            binding.has_sampler = true;
            if (sampler->entry.sampler.type == 0 ||
                !gir_webgpu_merge_entry(&binding.sampler, &sampler->entry, stage)) {
                return gir_webgpu_reject(
                    info,
                    GIR_ERROR_INVALID_PIPELINE,
                    "shader %u has no matching sampler at set %u binding %u",
                    i,
                    set,
                    number + 1
                );
            }
        }
    }

    if (binding.entry.visibility != 0) {
        pipeline->bindings[pipeline->bindings_len++] = binding;
    }

    return GIR_SUCCESS;
}

static GirResult
gir_webgpu_build_bindings(
    const GirWebgpuContext *context, const GirPipelineInfo *info, const GirWgslModule *modules,
    GirWebgpuPipeline *pipeline
) {
    const GirPipelineReflection *reflection = &pipeline->reflection;
    const u32 max_groups = GIR_MIN(context->limits.maxBindGroups, GIR_WEBGPU_GROUPS);
    pipeline->bindings =
        push_array(pipeline->arena, GirWebgpuBinding, GIR_MAX(reflection->bindings_len, 1));
    for (u32 i = 0; i < reflection->bindings_len; i++) {
        const GirDescriptorBinding *binding = &reflection->bindings[i];
        if (binding->count > 1 || binding->is_variable_count ||
            !gir_webgpu_is_supported_type(binding->type)) {
            return gir_webgpu_reject(
                info,
                GIR_ERROR_UNSUPPORTED,
                "set %u binding %u is of a kind WebGPU does not bind",
                binding->set,
                binding->binding
            );
        }

        if (binding->set >= max_groups) {
            return gir_webgpu_reject(
                info,
                GIR_ERROR_INVALID_PIPELINE,
                "set %u is past the device's %u bind groups",
                binding->set,
                max_groups
            );
        }

        const GirResult result = gir_webgpu_build_binding(info, modules, binding, pipeline);
        if (result != GIR_SUCCESS) {
            return result;
        }
    }

    return GIR_SUCCESS;
}

// push constants take the first group that no shader names
static GirResult
gir_webgpu_find_push_group(
    const GirWebgpuContext *context, const GirPipelineInfo *info, const GirWgslModule *modules,
    GirWebgpuPipeline *pipeline
) {
    pipeline->push_group = GIR_WEBGPU_NO_GROUP;
    const u32 size = pipeline->reflection.push_constant_size;
    if (size == 0) {
        for (u32 i = 0; i < info->shaders_len; i++) {
            if (modules[i].immediates.len != 0) {
                return gir_webgpu_reject(
                    info,
                    GIR_ERROR_INVALID_PIPELINE,
                    "shader %u has push constants its reflection does not",
                    i
                );
            }
        }

        return GIR_SUCCESS;
    }

    if (size % 4 != 0 || size > GIR_WEBGPU_PUSH_SIZE) {
        return gir_webgpu_reject(
            info,
            GIR_ERROR_INVALID_PIPELINE,
            "%u bytes of push constants are not a multiple of 4 up to %u",
            size,
            GIR_WEBGPU_PUSH_SIZE
        );
    }

    GIR_BOOL is_used[GIR_WEBGPU_GROUPS] = {0};
    for (u32 i = 0; i < pipeline->reflection.bindings_len; i++) {
        is_used[pipeline->reflection.bindings[i].set] = true;
    }

    for (u32 i = 0; i < info->shaders_len; i++) {
        for (u32 j = 0; j < modules[i].bindings.len; j++) {
            const u32 group = modules[i].bindings.data[j].group;
            if (group < GIR_WEBGPU_GROUPS) {
                is_used[group] = true;
            }
        }
    }

    const u32 max_groups = GIR_MIN(context->limits.maxBindGroups, GIR_WEBGPU_GROUPS);
    for (u32 i = 0; i < max_groups; i++) {
        if (!is_used[i]) {
            pipeline->push_group = i;

            return GIR_SUCCESS;
        }
    }

    return gir_webgpu_reject(
        info,
        GIR_ERROR_UNSUPPORTED,
        "push constants need one of the device's %u bind groups, which are all used",
        max_groups
    );
}

static GirResult
gir_webgpu_build_group_layout(
    const GirWebgpuContext *context, const GirPipelineInfo *info, Arena *scratch, u32 group,
    GirWebgpuPipeline *pipeline
) {
    if (group == pipeline->push_group) {
        wgpuBindGroupLayoutAddRef(context->push_layout);
        pipeline->group_layouts[group] = context->push_layout;

        return GIR_SUCCESS;
    }

    WGPUBindGroupLayoutEntry *entries =
        push_array(scratch, WGPUBindGroupLayoutEntry, pipeline->bindings_len * 2 + 1);
    u32 entries_len = 0;
    for (u32 i = 0; i < pipeline->bindings_len; i++) {
        const GirWebgpuBinding *binding = &pipeline->bindings[i];
        if (binding->set != group) {
            continue;
        }

        entries[entries_len++] = binding->entry;
        if (binding->has_sampler) {
            entries[entries_len++] = binding->sampler;
        }
    }

    if (entries_len == 0) {
        wgpuBindGroupLayoutAddRef(context->empty_layout);
        pipeline->group_layouts[group] = context->empty_layout;

        return GIR_SUCCESS;
    }

    const WGPUBindGroupLayoutDescriptor descriptor = {
        .label = gir_webgpu_string(info->name),
        .entryCount = entries_len,
        .entries = entries,
    };
    pipeline->group_layouts[group] = wgpuDeviceCreateBindGroupLayout(context->device, &descriptor);

    return pipeline->group_layouts[group] ? GIR_SUCCESS : GIR_ERROR_DRIVER;
}

static GirResult
gir_webgpu_build_layout(
    const GirWebgpuContext *context, const GirPipelineInfo *info, const GirWgslModule *modules,
    Arena *scratch, GirWebgpuPipeline *pipeline
) {
    GirResult result = gir_webgpu_build_bindings(context, info, modules, pipeline);
    if (result == GIR_SUCCESS) {
        result = gir_webgpu_find_push_group(context, info, modules, pipeline);
    }

    if (result != GIR_SUCCESS) {
        return result;
    }

    u32 groups_len = pipeline->push_group == GIR_WEBGPU_NO_GROUP ? 0 : pipeline->push_group + 1;
    for (u32 i = 0; i < pipeline->bindings_len; i++) {
        groups_len = GIR_MAX(groups_len, pipeline->bindings[i].set + 1);
    }

    for (u32 i = 0; i < groups_len; i++) {
        result = gir_webgpu_build_group_layout(context, info, scratch, i, pipeline);
        if (result != GIR_SUCCESS) {
            return result;
        }

        pipeline->groups_len = i + 1;
    }

    const WGPUPipelineLayoutDescriptor descriptor = {
        .label = gir_webgpu_string(info->name),
        .bindGroupLayoutCount = groups_len,
        .bindGroupLayouts = pipeline->group_layouts,
    };
    pipeline->layout = wgpuDeviceCreatePipelineLayout(context->device, &descriptor);

    return pipeline->layout ? GIR_SUCCESS : GIR_ERROR_DRIVER;
}

static const char *
gir_webgpu_copy_string(Arena *arena, const char *str) {
    const usize size = strlen(str) + 1;
    char *copy = push_array_no_zero(arena, char, size);
    memcpy(copy, str, size);

    return copy;
}

static GirResult
gir_webgpu_build_shader(
    const GirWebgpuContext *context, const GirPipelineInfo *info, u32 index,
    const GirWgslModule *module, Arena *scratch, GirWebgpuPipeline *pipeline
) {
    const GirShaderInfo *shader = &info->shaders[index];
    const char *name = shader->entry_point ? shader->entry_point : "main";
    const GirWgslFunction *entry = gir_wgsl_find_entry(module, shader->stage, name);
    if (!entry) {
        return gir_webgpu_reject(
            info,
            GIR_ERROR_INVALID_PIPELINE,
            "shader %u has no entry point \"%s\" of its stage",
            index,
            name
        );
    }

    usize code_len;
    const char *code = gir_wgsl_rewrite(scratch, module, entry, pipeline->push_group, &code_len);
    if (!code) {
        return gir_webgpu_reject(
            info,
            GIR_ERROR_INVALID_PIPELINE,
            "shader %u returns no @builtin(position)",
            index
        );
    }

    const WGPUShaderSourceWGSL source = {
        .chain = {.sType = WGPUSType_ShaderSourceWGSL},
        .code = {.data = code, .length = code_len},
    };
    const WGPUShaderModuleDescriptor descriptor = {
        .nextInChain = (WGPUChainedStruct *)&source.chain,
        .label = gir_webgpu_string(info->name),
    };
    GirWebgpuShader *out = &pipeline->shaders[index];
    out->stage = shader->stage;
    out->entry_point = gir_webgpu_copy_string(pipeline->arena, name);
    gir_array_copy(pipeline->arena, &out->override_ids, &module->override_ids);
    out->module = wgpuDeviceCreateShaderModule(context->device, &descriptor);

    return out->module ? GIR_SUCCESS : GIR_ERROR_DRIVER;
}

// WebGPU numbers vertex buffers without gaps, so the bindings that attributes use are kept in the
// order of their slots
static GirResult
gir_webgpu_check_vertex_input(
    const GirWebgpuContext *context, const GirPipelineInfo *info, GirPipelineReflection *reflection
) {
    u32 kept = 0;
    for (u32 i = 0; i < reflection->vertex_bindings_len; i++) {
        const GirVertexBinding binding = reflection->vertex_bindings[i];
        GIR_BOOL is_used = false;
        for (u32 j = 0; j < reflection->vertex_attributes_len; j++) {
            is_used |= reflection->vertex_attributes[j].binding == binding.binding;
        }

        if (!is_used) {
            continue;
        }

        if (binding.binding >= GIR_WEBGPU_VERTEX_BUFFERS || binding.stride % 4 != 0) {
            return gir_webgpu_reject(
                info,
                GIR_ERROR_UNSUPPORTED,
                "vertex binding %u with a stride of %u is not below %u with a multiple of 4",
                binding.binding,
                binding.stride,
                GIR_WEBGPU_VERTEX_BUFFERS
            );
        }

        reflection->vertex_bindings[kept++] = binding;
    }

    reflection->vertex_bindings_len = kept;
    if (kept > context->limits.maxVertexBuffers) {
        return GIR_ERROR_UNSUPPORTED;
    }

    for (u32 i = 0; i < reflection->vertex_attributes_len; i++) {
        const GirVertexAttribute *attribute = &reflection->vertex_attributes[i];
        GIR_BOOL is_bound = false;
        for (u32 j = 0; j < kept; j++) {
            is_bound |= reflection->vertex_bindings[j].binding == attribute->binding;
        }

        if (!is_bound) {
            return GIR_ERROR_INVALID_PIPELINE;
        }

        const u32 size = gir_format_size(attribute->format);
        if (gir_webgpu_vertex_format(attribute->format) == 0 ||
            attribute->offset % GIR_MIN(GIR_MAX(size, 1), 4) != 0) {
            return gir_webgpu_reject(
                info,
                GIR_ERROR_UNSUPPORTED,
                "WebGPU has no vertex attribute like the one at location %u",
                attribute->location
            );
        }
    }

    return GIR_SUCCESS;
}

static void
gir_webgpu_release_pipeline(GirWebgpuPipeline *pipeline) {
    for (u32 i = 0; i < pipeline->variants.len; i++) {
        const GirWebgpuVariant *variant = &pipeline->variants.data[i];
        if (variant->render) {
            wgpuRenderPipelineRelease(variant->render);
        }

        if (variant->compute) {
            wgpuComputePipelineRelease(variant->compute);
        }
    }

    for (u32 i = 0; pipeline->shaders && i < pipeline->shaders_len; i++) {
        if (pipeline->shaders[i].module) {
            wgpuShaderModuleRelease(pipeline->shaders[i].module);
        }
    }

    for (u32 i = 0; i < pipeline->groups_len; i++) {
        wgpuBindGroupLayoutRelease(pipeline->group_layouts[i]);
    }

    if (pipeline->layout) {
        wgpuPipelineLayoutRelease(pipeline->layout);
    }

    arena_release(pipeline->arena);
    *pipeline = (GirWebgpuPipeline){0};
}

static GirResult
gir_webgpu_build_pipeline(
    const GirWebgpuContext *context, const GirPipelineInfo *info, Arena *scratch,
    GirWebgpuPipeline *pipeline
) {
    GirWgslModule *modules = push_array(scratch, GirWgslModule, info->shaders_len);
    GirResult result = gir_webgpu_parse_shaders(scratch, info, modules);
    if (result == GIR_SUCCESS) {
        result = gir_merge_reflection(pipeline->arena, info, &pipeline->reflection);
    }

    if (result == GIR_SUCCESS) {
        result = gir_webgpu_check_vertex_input(context, info, &pipeline->reflection);
    }

    if (result == GIR_SUCCESS) {
        result = gir_webgpu_build_layout(context, info, modules, scratch, pipeline);
    }

    pipeline->shaders_len = info->shaders_len;
    pipeline->shaders = push_array(pipeline->arena, GirWebgpuShader, info->shaders_len);
    for (u32 i = 0; result == GIR_SUCCESS && i < info->shaders_len; i++) {
        result = gir_webgpu_build_shader(context, info, i, &modules[i], scratch, pipeline);
    }

    return result;
}

static GirPipelineId
gir_webgpu_store_pipeline(GirWebgpuContext *context, const GirWebgpuPipeline *pipeline) {
    const GirPipelineId id = context->free_pipeline;
    if (id == GIR_INVALID_PIPELINE) {
        gir_array_push(context->arena, &context->pipelines, *pipeline);

        return context->pipelines.len - 1;
    }

    context->free_pipeline = context->pipelines.data[id].next_free;
    context->pipelines.data[id] = *pipeline;

    return id;
}

static GirResult
gir_webgpu_create_pipeline(void *user, const GirPipelineInfo *info, GirPipelineId *id) {
    GirWebgpuContext *context = user;
    *id = GIR_INVALID_PIPELINE;
    GirShaderStage stages;
    GirResult result = gir_webgpu_check_shaders(info, &stages);
    if (result != GIR_SUCCESS) {
        return result;
    }

    // the merged reflection lives in the pipeline's arena, released with it on failure
    GirWebgpuPipeline pipeline = {
        .arena = arena_alloc(&(ArenaInfo){
            .reserve_size = GIR_WEBGPU_PIPELINE_ARENA,
            .commit_size = GIR_WEBGPU_PIPELINE_ARENA,
            .alloc_file = __FILE__,
            .alloc_file_line = __LINE__,
        }),
        .next_free = GIR_INVALID_PIPELINE,
        .stages = stages,
    };
    Arena *scratch = ARENA_ALLOC();
    result = gir_webgpu_build_pipeline(context, info, scratch, &pipeline);
    arena_release(scratch);
    if (result != GIR_SUCCESS) {
        gir_webgpu_release_pipeline(&pipeline);

        return result;
    }

    *id = gir_webgpu_store_pipeline(context, &pipeline);

    return GIR_SUCCESS;
}

static void
gir_webgpu_destroy_pipeline(void *user, GirPipelineId id) {
    GirWebgpuContext *context = user;
    GirWebgpuPipeline *pipeline = gir_webgpu_pipeline(context, id);
    if (!pipeline) {
        return;
    }

    gir_webgpu_release_pipeline(pipeline);
    pipeline->next_free = context->free_pipeline;
    context->free_pipeline = id;
}

void
gir_webgpu_destroy_pipelines(GirWebgpuContext *context) {
    for (u32 i = 0; i < context->pipelines.len; i++) {
        if (context->pipelines.data[i].arena) {
            gir_webgpu_release_pipeline(&context->pipelines.data[i]);
        }
    }
}

static void
gir_webgpu_put(Arena *arena, GirWebgpuBytes *bytes, const void *data, u32 size) {
    gir_array_reserve(arena, bytes, bytes->len + size);
    memcpy(bytes->data + bytes->len, data, size);
    bytes->len += size;
}

static GirWebgpuKey
gir_webgpu_key(const GirWebgpuBytes *bytes) {
    return (GirWebgpuKey){
        .hash = gir_hash_bytes(GIR_HASH_SEED, bytes->data, bytes->len),
        .len = bytes->len,
        .data = bytes->data,
    };
}

static f64
gir_webgpu_spec_value(const GirSpecValue *value) {
    switch (value->kind) {
    case GIR_SPEC_VALUE_BOOL: return value->as_bool ? 1.0 : 0.0;
    case GIR_SPEC_VALUE_U32: return value->as_u32;
    case GIR_SPEC_VALUE_I32: return value->as_i32;
    case GIR_SPEC_VALUE_F32: return value->as_f32;
    case GIR_SPEC_VALUE_F64: return value->as_f64;
    }

    return 0.0;
}

static void
gir_webgpu_put_specialization(
    Arena *arena, GirWebgpuBytes *bytes, const GirSpecEntry *specialization, u32 specialization_len
) {
    for (u32 i = 0; i < specialization_len; i++) {
        const f64 value = gir_webgpu_spec_value(&specialization[i].value);
        gir_webgpu_put(arena, bytes, &specialization[i].id, sizeof(specialization[i].id));
        gir_webgpu_put(arena, bytes, &value, sizeof(value));
    }
}

static void
gir_webgpu_put_graphics_state(
    Arena *arena, GirWebgpuBytes *bytes, const GirGraphicsPipelineState *state
) {
    const GirRasterizationState *raster = &state->rasterization;
    const u32 fixed[] = {
        state->depth_format,
        state->stencil_format,
        state->samples,
        state->topology,
        raster->cull_mode,
        raster->front_face,
        raster->is_depth_clamp_enabled,
        raster->is_depth_bias_enabled,
        state->depth.is_test_enabled,
        state->depth.is_write_enabled,
        state->depth.compare_op,
        state->stencil.is_test_enabled,
        state->color_formats_len,
    };
    const f32 bias[] = {
        raster->depth_bias_constant,
        raster->depth_bias_clamp,
        raster->depth_bias_slope,
    };
    gir_webgpu_put(arena, bytes, fixed, sizeof(fixed));
    gir_webgpu_put(arena, bytes, bias, sizeof(bias));
    // the references are set in the pass
    const GirStencilFaceState *faces[] = {&state->stencil.front, &state->stencil.back};
    for (u32 i = 0; i < 2; i++) {
        const u32 values[] = {
            faces[i]->fail_op,
            faces[i]->pass_op,
            faces[i]->depth_fail_op,
            faces[i]->compare_op,
            faces[i]->compare_mask,
            faces[i]->write_mask,
        };
        gir_webgpu_put(arena, bytes, values, sizeof(values));
    }

    for (u32 i = 0; i < state->color_formats_len; i++) {
        const GirColorBlendState *blend = &state->blend[i];
        const u32 values[] = {
            state->color_formats[i],
            blend->is_blend_enabled,
            blend->src_color_factor,
            blend->dst_color_factor,
            blend->color_op,
            blend->src_alpha_factor,
            blend->dst_alpha_factor,
            blend->alpha_op,
            blend->write_mask,
        };
        gir_webgpu_put(arena, bytes, values, sizeof(values));
    }

    gir_webgpu_put_specialization(arena, bytes, state->specialization, state->specialization_len);
}

static const GirWebgpuVariant *
gir_webgpu_find_variant(const GirWebgpuPipeline *pipeline, const GirWebgpuKey *key) {
    for (u32 i = 0; i < pipeline->variants.len; i++) {
        const GirWebgpuVariant *variant = &pipeline->variants.data[i];
        if (variant->key.hash == key->hash && variant->key.len == key->len &&
            (key->len == 0 || memcmp(variant->key.data, key->data, key->len) == 0)) {
            return variant;
        }
    }

    return GIR_NULLPTR;
}

static void
gir_webgpu_add_variant(
    GirWebgpuPipeline *pipeline, const GirWebgpuKey *key, WGPURenderPipeline render,
    WGPUComputePipeline compute
) {
    GirWebgpuVariant variant = {.key = *key, .render = render, .compute = compute};
    variant.key.data = gir_array_clone(pipeline->arena, key->data, key->len, 1);
    gir_array_push(pipeline->arena, &pipeline->variants, variant);
}

static const GirWebgpuShader *
gir_webgpu_shader_of(const GirWebgpuPipeline *pipeline, GirShaderStage stage) {
    for (u32 i = 0; i < pipeline->shaders_len; i++) {
        if (pipeline->shaders[i].stage == stage) {
            return &pipeline->shaders[i];
        }
    }

    return GIR_NULLPTR;
}

// room is left for one more
static WGPUConstantEntry *
gir_webgpu_constants(
    Arena *arena, const GirWebgpuShader *shader, const GirSpecEntry *specialization,
    u32 specialization_len, u32 *len
) {
    WGPUConstantEntry *constants = push_array(arena, WGPUConstantEntry, specialization_len + 1);
    *len = 0;
    for (u32 i = 0; i < specialization_len; i++) {
        const GirSpecEntry *entry = &specialization[i];
        GIR_BOOL is_declared = false;
        for (u32 j = 0; j < shader->override_ids.len; j++) {
            is_declared |= shader->override_ids.data[j] == entry->id;
        }

        if (!is_declared) {
            continue;
        }

        char *key = push_array(arena, char, GIR_WEBGPU_ID_SIZE);
        snprintf(key, GIR_WEBGPU_ID_SIZE, "%u", entry->id);
        constants[(*len)++] = (WGPUConstantEntry){
            .key = gir_webgpu_string(key),
            .value = gir_webgpu_spec_value(&entry->value),
        };
    }

    return constants;
}

GirResult
gir_webgpu_compute_variant(
    GirDriverFrame *frame, GirWebgpuPipeline *pipeline, const GirSpecEntry *specialization,
    u32 specialization_len, WGPUComputePipeline *out
) {
    Temp scratch = temp_begin(frame->arena);
    GirWebgpuBytes bytes = {0};
    gir_webgpu_put_specialization(scratch.arena, &bytes, specialization, specialization_len);
    const GirWebgpuKey key = gir_webgpu_key(&bytes);
    const GirWebgpuVariant *found = gir_webgpu_find_variant(pipeline, &key);
    if (found) {
        *out = found->compute;
        temp_end(scratch);

        return GIR_SUCCESS;
    }

    const GirWebgpuShader *shader = &pipeline->shaders[0];
    u32 constants_len;
    const WGPUConstantEntry *constants = gir_webgpu_constants(
        scratch.arena,
        shader,
        specialization,
        specialization_len,
        &constants_len
    );
    const WGPUComputePipelineDescriptor info = {
        .layout = pipeline->layout,
        .compute = {
            .module = shader->module,
            .entryPoint = gir_webgpu_string(shader->entry_point),
            .constantCount = constants_len,
            .constants = constants,
        },
    };
    *out = wgpuDeviceCreateComputePipeline(frame->context->device, &info);
    if (*out) {
        gir_webgpu_add_variant(pipeline, &key, GIR_NULLPTR, *out);
    }

    temp_end(scratch);

    return *out ? GIR_SUCCESS : GIR_ERROR_DRIVER;
}

static GIR_BOOL
gir_webgpu_is_strip(GirPrimitiveTopology topology) {
    return topology == GIR_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP ||
           topology == GIR_PRIMITIVE_TOPOLOGY_LINE_STRIP;
}

static GIR_BOOL
gir_webgpu_is_triangles(GirPrimitiveTopology topology) {
    return topology == GIR_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST ||
           topology == GIR_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
}

static WGPUPrimitiveTopology
gir_webgpu_topology(GirPrimitiveTopology topology) {
    switch (topology) {
    case GIR_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST: return WGPUPrimitiveTopology_TriangleList;
    case GIR_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP: return WGPUPrimitiveTopology_TriangleStrip;
    case GIR_PRIMITIVE_TOPOLOGY_LINE_LIST: return WGPUPrimitiveTopology_LineList;
    case GIR_PRIMITIVE_TOPOLOGY_LINE_STRIP: return WGPUPrimitiveTopology_LineStrip;
    case GIR_PRIMITIVE_TOPOLOGY_POINT_LIST: return WGPUPrimitiveTopology_PointList;
    default:;
    }

    return WGPUPrimitiveTopology_Undefined;
}

// WebGPU has one reference and one pair of masks for both faces, so they may only differ when one
// of the faces is culled
static GIR_BOOL
gir_webgpu_has_one_stencil(const GirGraphicsPipelineState *state) {
    const GirStencilFaceState *front = &state->stencil.front;
    const GirStencilFaceState *back = &state->stencil.back;

    return !state->stencil.is_test_enabled ||
           state->rasterization.cull_mode != GIR_CULL_MODE_NONE ||
           (front->compare_mask == back->compare_mask && front->write_mask == back->write_mask &&
            front->reference == back->reference);
}

GirResult
gir_webgpu_check_state(
    const GirWebgpuContext *context, const GirWebgpuPipeline *pipeline,
    const GirGraphicsPipelineState *state
) {
    if (state->blend_len != state->color_formats_len || state->viewport_count == 0) {
        return GIR_ERROR_INVALID_PIPELINE;
    }

    const GirRasterizationState *raster = &state->rasterization;
    const u32 samples = GIR_MAX((u32)state->samples, 1);
    const GIR_BOOL has_fragment = (pipeline->stages & GIR_SHADER_STAGE_FRAGMENT) != 0;
    const GIR_BOOL is_supported =
        gir_webgpu_topology(state->topology) != WGPUPrimitiveTopology_Undefined &&
        raster->polygon_mode == GIR_POLYGON_MODE_FILL &&
        raster->cull_mode != GIR_CULL_MODE_FRONT_AND_BACK &&
        (raster->line_width == 0.0f || raster->line_width == 1.0f) &&
        !raster->is_rasterizer_discard_enabled && !raster->is_conservative &&
        state->viewport_count == 1 && state->view_mask == 0 && (samples == 1 || samples == 4) &&
        state->color_formats_len <= GIR_WEBGPU_COLORS &&
        (has_fragment || state->color_formats_len == 0) && gir_webgpu_has_one_stencil(state);
    if (!is_supported) {
        return GIR_ERROR_UNSUPPORTED;
    }

    if (raster->is_depth_clamp_enabled &&
        !wgpuDeviceHasFeature(context->device, WGPUFeatureName_DepthClipControl)) {
        return GIR_ERROR_UNSUPPORTED;
    }

    return GIR_SUCCESS;
}

static WGPUVertexBufferLayout *
gir_webgpu_vertex_buffers(Arena *arena, const GirPipelineReflection *reflection) {
    WGPUVertexBufferLayout *buffers =
        push_array(arena, WGPUVertexBufferLayout, reflection->vertex_bindings_len + 1);
    WGPUVertexAttribute *attributes =
        push_array(arena, WGPUVertexAttribute, reflection->vertex_attributes_len + 1);
    u32 used = 0;
    for (u32 i = 0; i < reflection->vertex_bindings_len; i++) {
        const GirVertexBinding *binding = &reflection->vertex_bindings[i];
        const u32 first = used;
        for (u32 j = 0; j < reflection->vertex_attributes_len; j++) {
            const GirVertexAttribute *attribute = &reflection->vertex_attributes[j];
            if (attribute->binding == binding->binding) {
                attributes[used++] = (WGPUVertexAttribute){
                    .format = gir_webgpu_vertex_format(attribute->format),
                    .offset = attribute->offset,
                    .shaderLocation = attribute->location,
                };
            }
        }

        buffers[i] = (WGPUVertexBufferLayout){
            .stepMode =
                binding->is_per_instance ? WGPUVertexStepMode_Instance : WGPUVertexStepMode_Vertex,
            .arrayStride = binding->stride,
            .attributeCount = used - first,
            .attributes = attributes + first,
        };
    }

    return buffers;
}

static WGPUBlendComponent
gir_webgpu_blend_component(GirBlendFactor src, GirBlendFactor dst, GirBlendOp op) {
    // the factors do nothing to a minimum or maximum, and must say so
    const GIR_BOOL is_unscaled = op == GIR_BLEND_OP_MIN || op == GIR_BLEND_OP_MAX;

    return (WGPUBlendComponent){
        .operation = gir_webgpu_blend_op(op),
        .srcFactor = is_unscaled ? WGPUBlendFactor_One : gir_webgpu_blend_factor(src),
        .dstFactor = is_unscaled ? WGPUBlendFactor_One : gir_webgpu_blend_factor(dst),
    };
}

static WGPUColorTargetState *
gir_webgpu_color_targets(Arena *arena, const GirGraphicsPipelineState *state) {
    WGPUColorTargetState *targets =
        push_array(arena, WGPUColorTargetState, state->color_formats_len + 1);
    WGPUBlendState *blends = push_array(arena, WGPUBlendState, state->color_formats_len + 1);
    for (u32 i = 0; i < state->color_formats_len; i++) {
        const GirColorBlendState *blend = &state->blend[i];
        blends[i] = (WGPUBlendState){
            .color = gir_webgpu_blend_component(
                blend->src_color_factor,
                blend->dst_color_factor,
                blend->color_op
            ),
            .alpha = gir_webgpu_blend_component(
                blend->src_alpha_factor,
                blend->dst_alpha_factor,
                blend->alpha_op
            ),
        };
        targets[i] = (WGPUColorTargetState){
            .format = gir_webgpu_format(state->color_formats[i]),
            .blend = blend->is_blend_enabled ? &blends[i] : GIR_NULLPTR,
            .writeMask = gir_webgpu_color_components(blend->write_mask),
        };
    }

    return targets;
}

static WGPUStencilFaceState
gir_webgpu_stencil_face(const GirGraphicsPipelineState *state, const GirStencilFaceState *face) {
    if (!state->stencil.is_test_enabled || state->stencil_format == GIR_FORMAT_UNDEFINED) {
        return (WGPUStencilFaceState){
            .compare = WGPUCompareFunction_Always,
            .failOp = WGPUStencilOperation_Keep,
            .depthFailOp = WGPUStencilOperation_Keep,
            .passOp = WGPUStencilOperation_Keep,
        };
    }

    return (WGPUStencilFaceState){
        .compare = gir_webgpu_compare_op(face->compare_op),
        .failOp = gir_webgpu_stencil_op(face->fail_op),
        .depthFailOp = gir_webgpu_stencil_op(face->depth_fail_op),
        .passOp = gir_webgpu_stencil_op(face->pass_op),
    };
}

static WGPUDepthStencilState
gir_webgpu_depth_stencil(const GirGraphicsPipelineState *state) {
    const GirRasterizationState *raster = &state->rasterization;
    const GIR_BOOL has_depth = state->depth_format != GIR_FORMAT_UNDEFINED;
    const GIR_BOOL is_tested = has_depth && state->depth.is_test_enabled;
    const GIR_BOOL is_written = is_tested && state->depth.is_write_enabled;
    const GIR_BOOL is_biased =
        has_depth && raster->is_depth_bias_enabled && gir_webgpu_is_triangles(state->topology);
    const GIR_BOOL has_front = raster->cull_mode != GIR_CULL_MODE_FRONT;
    const GirStencilFaceState *seen = has_front ? &state->stencil.front : &state->stencil.back;

    return (WGPUDepthStencilState){
        .format = gir_webgpu_format(has_depth ? state->depth_format : state->stencil_format),
        .depthWriteEnabled = is_written ? WGPUOptionalBool_True : WGPUOptionalBool_False,
        .depthCompare =
            is_tested ? gir_webgpu_compare_op(state->depth.compare_op) : WGPUCompareFunction_Always,
        .stencilFront = gir_webgpu_stencil_face(state, &state->stencil.front),
        .stencilBack = gir_webgpu_stencil_face(state, &state->stencil.back),
        .stencilReadMask = seen->compare_mask,
        .stencilWriteMask = seen->write_mask,
        .depthBias = is_biased ? (i32)raster->depth_bias_constant : 0,
        .depthBiasSlopeScale = is_biased ? raster->depth_bias_slope : 0.0f,
        .depthBiasClamp = is_biased ? raster->depth_bias_clamp : 0.0f,
    };
}

static WGPUPrimitiveState
gir_webgpu_primitive(const GirGraphicsPipelineState *state, WGPUIndexFormat strip_format) {
    const GirRasterizationState *raster = &state->rasterization;
    WGPUCullMode cull = WGPUCullMode_None;
    if (raster->cull_mode != GIR_CULL_MODE_NONE) {
        cull = raster->cull_mode == GIR_CULL_MODE_FRONT ? WGPUCullMode_Front : WGPUCullMode_Back;
    }

    return (WGPUPrimitiveState){
        .topology = gir_webgpu_topology(state->topology),
        .stripIndexFormat =
            gir_webgpu_is_strip(state->topology) ? strip_format : WGPUIndexFormat_Undefined,
        .frontFace =
            raster->front_face == GIR_FRONT_FACE_CLOCKWISE ? WGPUFrontFace_CW : WGPUFrontFace_CCW,
        .cullMode = cull,
        .unclippedDepth = raster->is_depth_clamp_enabled,
    };
}

static WGPURenderPipeline
gir_webgpu_create_graphics(
    Arena *arena, const GirWebgpuContext *context, const GirWebgpuPipeline *pipeline,
    const GirGraphicsPipelineState *state, WGPUIndexFormat strip_format, GIR_BOOL is_y_up
) {
    const GirWebgpuShader *vertex = gir_webgpu_shader_of(pipeline, GIR_SHADER_STAGE_VERTEX);
    const GirWebgpuShader *fragment = gir_webgpu_shader_of(pipeline, GIR_SHADER_STAGE_FRAGMENT);
    u32 constants_len;
    WGPUConstantEntry *constants = gir_webgpu_constants(
        arena,
        vertex,
        state->specialization,
        state->specialization_len,
        &constants_len
    );
    constants[constants_len++] = (WGPUConstantEntry){
        .key = gir_webgpu_string(GIR_WGSL_Y_SCALE),
        .value = is_y_up ? 1.0 : -1.0,
    };
    WGPUFragmentState shaded = {0};
    if (fragment) {
        u32 fragment_constants_len;
        shaded.module = fragment->module;
        shaded.entryPoint = gir_webgpu_string(fragment->entry_point);
        shaded.constants = gir_webgpu_constants(
            arena,
            fragment,
            state->specialization,
            state->specialization_len,
            &fragment_constants_len
        );
        shaded.constantCount = fragment_constants_len;
        shaded.targetCount = state->color_formats_len;
        shaded.targets = gir_webgpu_color_targets(arena, state);
    }

    const WGPUDepthStencilState depth_stencil = gir_webgpu_depth_stencil(state);
    const GIR_BOOL has_depth_stencil = depth_stencil.format != WGPUTextureFormat_Undefined;
    const WGPURenderPipelineDescriptor info = {
        .layout = pipeline->layout,
        .vertex =
            {
                .module = vertex->module,
                .entryPoint = gir_webgpu_string(vertex->entry_point),
                .constantCount = constants_len,
                .constants = constants,
                .bufferCount = pipeline->reflection.vertex_bindings_len,
                .buffers = gir_webgpu_vertex_buffers(arena, &pipeline->reflection),
            },
        .primitive = gir_webgpu_primitive(state, strip_format),
        .depthStencil = has_depth_stencil ? &depth_stencil : GIR_NULLPTR,
        .multisample = {.count = GIR_MAX((u32)state->samples, 1), .mask = ~(u32)0},
        .fragment = fragment ? &shaded : GIR_NULLPTR,
    };

    return wgpuDeviceCreateRenderPipeline(context->device, &info);
}

GirResult
gir_webgpu_graphics_variant(
    GirDriverFrame *frame, GirWebgpuPipeline *pipeline, const GirGraphicsPipelineState *state,
    WGPUIndexFormat strip_format, GIR_BOOL is_y_up, WGPURenderPipeline *out
) {
    Temp scratch = temp_begin(frame->arena);
    GirWebgpuBytes bytes = {0};
    const u32 drawn[] = {
        gir_webgpu_is_strip(state->topology) ? strip_format : WGPUIndexFormat_Undefined,
        is_y_up,
    };
    gir_webgpu_put(scratch.arena, &bytes, drawn, sizeof(drawn));
    gir_webgpu_put_graphics_state(scratch.arena, &bytes, state);
    const GirWebgpuKey key = gir_webgpu_key(&bytes);
    const GirWebgpuVariant *found = gir_webgpu_find_variant(pipeline, &key);
    *out = found ? found->render
                 : gir_webgpu_create_graphics(
                       scratch.arena,
                       frame->context,
                       pipeline,
                       state,
                       strip_format,
                       is_y_up
                   );
    if (!found && *out) {
        gir_webgpu_add_variant(pipeline, &key, *out, GIR_NULLPTR);
    }

    temp_end(scratch);

    return *out ? GIR_SUCCESS : GIR_ERROR_DRIVER;
}

static void
gir_webgpu_local_size(
    GirDriverFrame *frame, GirPipelineId id, const GirSpecEntry *specialization,
    u32 specialization_len, u32 size[3]
) {
    const GirWebgpuPipeline *pipeline = gir_webgpu_pipeline(frame->context, id);
    if (!pipeline) {
        gir_webgpu_fail(frame, GIR_ERROR_INVALID_PIPELINE);

        return;
    }

    const GirPipelineReflection *reflection = &pipeline->reflection;
    for (u32 axis = 0; axis < 3; axis++) {
        size[axis] = reflection->local_size[axis];
        if ((reflection->local_size_spec_mask & (1u << axis)) == 0) {
            continue;
        }

        for (u32 i = 0; i < specialization_len; i++) {
            const GirSpecEntry *entry = &specialization[i];
            if (entry->id != reflection->local_size_spec_ids[axis]) {
                continue;
            }

            if (entry->value.kind == GIR_SPEC_VALUE_U32) {
                size[axis] = entry->value.as_u32;
            }

            if (entry->value.kind == GIR_SPEC_VALUE_I32 && entry->value.as_i32 > 0) {
                size[axis] = (u32)entry->value.as_i32;
            }
        }
    }
}

static const GirDescriptorBinding *
gir_webgpu_reflect_bindings(const void *user, GirPipelineId id, u32 *len) {
    const GirWebgpuPipeline *pipeline = gir_webgpu_pipeline(user, id);
    if (!pipeline) {
        return GIR_NULLPTR;
    }

    *len = pipeline->reflection.bindings_len;

    return pipeline->reflection.bindings;
}

static GIR_BOOL
gir_webgpu_reflect_bindless_set(const void *user, GirPipelineId id, u32 *set) {
    (void)user;
    (void)id;
    (void)set;

    return false;
}

void
gir_webgpu_pipeline_ops(GirWebgpuContext *context, GirDriver *driver) {
    driver->pipelines = (GirPipelineBindings){
        .user = context,
        .bindings = gir_webgpu_reflect_bindings,
        .bindless_set = gir_webgpu_reflect_bindless_set,
    };
    driver->create_pipeline = gir_webgpu_create_pipeline;
    driver->destroy_pipeline = gir_webgpu_destroy_pipeline;
    driver->local_size = gir_webgpu_local_size;
}
