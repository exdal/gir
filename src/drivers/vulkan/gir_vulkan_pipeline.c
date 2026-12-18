#include "drivers/vulkan/gir_vulkan.h"
#include "ir/gir_access.h"

#include <string.h>

#define GIR_VULKAN_PIPELINE_ARENA GIR_KB(64)

#define GIR_VULKAN_RAY_TRACING_STAGES                                                              \
    (GIR_SHADER_STAGE_RAY_GENERATION | GIR_SHADER_STAGE_ANY_HIT | GIR_SHADER_STAGE_CLOSEST_HIT |   \
     GIR_SHADER_STAGE_MISS | GIR_SHADER_STAGE_INTERSECTION | GIR_SHADER_STAGE_CALLABLE)
#define GIR_VULKAN_PRIMITIVE_STAGES                                                                \
    (GIR_SHADER_STAGE_VERTEX | GIR_SHADER_STAGE_TESSELLATION_CONTROL |                             \
     GIR_SHADER_STAGE_TESSELLATION_EVALUATION | GIR_SHADER_STAGE_GEOMETRY)
#define GIR_VULKAN_TESSELLATION_STAGES                                                             \
    (GIR_SHADER_STAGE_TESSELLATION_CONTROL | GIR_SHADER_STAGE_TESSELLATION_EVALUATION)

GirVulkanPipeline *
gir_vulkan_pipeline(const GirVulkanContext *context, GirPipelineId id) {
    if (id >= context->pipelines.len || !context->pipelines.data[id].arena) {
        return GIR_NULLPTR;
    }

    return &context->pipelines.data[id];
}

static GIR_BOOL
gir_vulkan_is_one_stage(GirShaderStage stage) {
    return stage != GIR_SHADER_STAGE_NONE && (stage & (stage - 1)) == 0;
}

// the stages a pipeline is made of, and the bind point they make
static GirResult
gir_vulkan_check_shaders(
    const GirVulkanContext *context, const GirPipelineInfo *info, GirShaderStage *stages,
    VkPipelineBindPoint *bind_point
) {
    if (info->shaders_len == 0 || !info->shaders) {
        return GIR_ERROR_INVALID_PIPELINE;
    }

    GirShaderStage seen = GIR_SHADER_STAGE_NONE;
    for (u32 i = 0; i < info->shaders_len; ++i) {
        const GirShaderInfo *shader = &info->shaders[i];
        if (!gir_vulkan_is_one_stage(shader->stage) || (seen & shader->stage) != 0 ||
            !shader->code || shader->code_size == 0 || shader->code_size % 4 != 0) {
            return GIR_ERROR_INVALID_PIPELINE;
        }

        seen |= shader->stage;
    }

    *stages = seen;
    if ((seen & GIR_VULKAN_RAY_TRACING_STAGES) != 0) {
        return GIR_ERROR_UNSUPPORTED;
    }

    if ((seen & GIR_SHADER_STAGE_COMPUTE) != 0) {
        *bind_point = VK_PIPELINE_BIND_POINT_COMPUTE;

        return seen == GIR_SHADER_STAGE_COMPUTE ? GIR_SUCCESS : GIR_ERROR_INVALID_PIPELINE;
    }

    *bind_point = VK_PIPELINE_BIND_POINT_GRAPHICS;
    const GirShaderStage tessellation = seen & GIR_VULKAN_TESSELLATION_STAGES;
    const GIR_BOOL is_vertex = (seen & GIR_SHADER_STAGE_VERTEX) != 0;
    const GIR_BOOL is_mesh = (seen & GIR_SHADER_STAGE_MESH) != 0;
    if (is_vertex == is_mesh || (is_mesh && (seen & GIR_VULKAN_PRIMITIVE_STAGES) != 0) ||
        (!is_mesh && (seen & GIR_SHADER_STAGE_TASK) != 0) ||
        (tessellation != 0 && tessellation != GIR_VULKAN_TESSELLATION_STAGES)) {
        return GIR_ERROR_INVALID_PIPELINE;
    }

    if (is_mesh && (context->features & GIR_VULKAN_FEATURE_MESH_SHADER) == 0) {
        return GIR_ERROR_UNSUPPORTED;
    }

    return GIR_SUCCESS;
}

static GirResult
gir_vulkan_check_bindings(const GirVulkanContext *context, const GirPipelineInfo *info) {
    const u32 max_sets = context->limits.maxBoundDescriptorSets;
    if (info->bindings_len != 0 && !info->bindings) {
        return GIR_ERROR_INVALID_PIPELINE;
    }

    if (info->has_bindless_set) {
        if ((context->execution_model & GIR_EXECUTION_MODEL_BINDLESS) == 0) {
            return GIR_ERROR_UNSUPPORTED;
        }

        if (info->bindless_set >= max_sets || !info->bindless.layout || !info->bindless.handle) {
            return GIR_ERROR_INVALID_PIPELINE;
        }
    }

    for (u32 i = 0; i < info->bindings_len; ++i) {
        const GirDescriptorBinding *binding = &info->bindings[i];
        if (binding->set >= max_sets ||
            gir_vulkan_descriptor_type(binding->type) == VK_DESCRIPTOR_TYPE_MAX_ENUM) {
            return GIR_ERROR_INVALID_PIPELINE;
        }

        for (u32 j = 0; j < i; ++j) {
            const GirDescriptorBinding *other = &info->bindings[j];
            if (other->set == binding->set && other->binding == binding->binding) {
                return GIR_ERROR_INVALID_PIPELINE;
            }
        }

        if (binding->type == GIR_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE &&
            (context->features & GIR_VULKAN_FEATURE_ACCELERATION_STRUCTURE) == 0) {
            return GIR_ERROR_UNSUPPORTED;
        }

        if (info->has_bindless_set && binding->set == info->bindless_set) {
            continue;
        }

        // the graph writes one descriptor per binding, so arrays only fit the user's bindless set
        if ((context->execution_model & GIR_EXECUTION_MODEL_DESCRIPTOR_SETS) == 0 ||
            binding->count > 1 || binding->is_variable_count) {
            return GIR_ERROR_UNSUPPORTED;
        }
    }

    if (info->push_constant_size % 4 != 0 ||
        info->push_constant_size > context->limits.maxPushConstantsSize) {
        return GIR_ERROR_INVALID_PIPELINE;
    }

    return GIR_SUCCESS;
}

static GIR_BOOL
gir_vulkan_check_vertex_input(
    const GirVulkanContext *context, const GirPipelineInfo *info, GirShaderStage stages
) {
    if ((info->vertex_bindings_len != 0 && !info->vertex_bindings) ||
        (info->vertex_attributes_len != 0 && !info->vertex_attributes)) {
        return false;
    }

    if ((stages & GIR_SHADER_STAGE_VERTEX) == 0) {
        return info->vertex_bindings_len == 0 && info->vertex_attributes_len == 0;
    }

    for (u32 i = 0; i < info->vertex_attributes_len; ++i) {
        const GirVertexAttribute *attribute = &info->vertex_attributes[i];
        if (gir_vulkan_format(context, attribute->format) == VK_FORMAT_UNDEFINED) {
            return false;
        }

        GIR_BOOL is_bound = false;
        for (u32 j = 0; j < info->vertex_bindings_len; ++j) {
            is_bound |= info->vertex_bindings[j].binding == attribute->binding;
        }

        if (!is_bound) {
            return false;
        }
    }

    return true;
}

static GirResult
gir_vulkan_check_pipeline(
    const GirVulkanContext *context, const GirPipelineInfo *info, GirShaderStage *stages,
    VkPipelineBindPoint *bind_point
) {
    GirResult result = gir_vulkan_check_shaders(context, info, stages, bind_point);
    if (result != GIR_SUCCESS) {
        return result;
    }

    result = gir_vulkan_check_bindings(context, info);
    if (result != GIR_SUCCESS) {
        return result;
    }

    if (!gir_vulkan_check_vertex_input(context, info, *stages)) {
        return GIR_ERROR_INVALID_PIPELINE;
    }

    if (*bind_point != VK_PIPELINE_BIND_POINT_COMPUTE) {
        return GIR_SUCCESS;
    }

    const GIR_BOOL is_sized =
        info->local_size[0] != 0 && info->local_size[1] != 0 && info->local_size[2] != 0;

    return is_sized && (info->local_size_spec_mask & ~7u) == 0 ? GIR_SUCCESS
                                                               : GIR_ERROR_INVALID_PIPELINE;
}

static const char *
gir_vulkan_copy_string(Arena *arena, const char *str) {
    const usize len = strlen(str);
    char *copy = push_array_no_zero(arena, char, len + 1);
    memcpy(copy, str, len + 1);

    return copy;
}

// destroys what was made of a pipeline, which may be only part of it
static void
gir_vulkan_release_pipeline(GirVulkanContext *context, GirVulkanPipeline *pipeline) {
    const VkDevice device = context->device;
    const GirVulkanFunctions *fn = &context->fn;
    for (u32 i = 0; i < pipeline->variants.len; ++i) {
        fn->vkDestroyPipeline(device, pipeline->variants.data[i].pipeline, GIR_NULLPTR);
    }

    for (u32 i = 0; i < pipeline->shaders_len; ++i) {
        if (pipeline->shaders[i].module) {
            fn->vkDestroyShaderModule(device, pipeline->shaders[i].module, GIR_NULLPTR);
        }
    }

    for (u32 i = 0; i < pipeline->set_layouts_len; ++i) {
        const GIR_BOOL is_bindless = pipeline->has_bindless_set && i == pipeline->bindless_set;
        if (!is_bindless && pipeline->set_layouts[i]) {
            fn->vkDestroyDescriptorSetLayout(device, pipeline->set_layouts[i], GIR_NULLPTR);
        }
    }

    if (pipeline->layout) {
        fn->vkDestroyPipelineLayout(device, pipeline->layout, GIR_NULLPTR);
    }

    arena_release(pipeline->arena);
    *pipeline = (GirVulkanPipeline){.next_free = GIR_INVALID_PIPELINE};
}

static GirResult
gir_vulkan_build_shaders(
    GirVulkanContext *context, const GirPipelineInfo *info, GirVulkanPipeline *pipeline
) {
    pipeline->shaders_len = info->shaders_len;
    pipeline->shaders = push_array(pipeline->arena, GirVulkanShader, info->shaders_len);
    for (u32 i = 0; i < info->shaders_len; ++i) {
        const GirShaderInfo *shader = &info->shaders[i];
        GirVulkanShader *out = &pipeline->shaders[i];
        out->stage = (VkShaderStageFlagBits)gir_vulkan_shader_stages(shader->stage);
        out->entry_point = gir_vulkan_copy_string(
            pipeline->arena,
            shader->entry_point ? shader->entry_point : "main"
        );
        const VkShaderModuleCreateInfo create = {
            .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
            .codeSize = shader->code_size,
            .pCode = shader->code,
        };
        const VkResult result =
            context->fn.vkCreateShaderModule(context->device, &create, GIR_NULLPTR, &out->module);
        if (result != VK_SUCCESS) {
            return gir_vulkan_result(result);
        }

        gir_vulkan_name(
            context,
            VK_OBJECT_TYPE_SHADER_MODULE,
            (u64)(uintptr_t)out->module,
            info->name
        );
    }

    return GIR_SUCCESS;
}

static GirResult
gir_vulkan_build_set_layout(
    GirVulkanContext *context, GirVulkanPipeline *pipeline, u32 set,
    VkDescriptorSetLayoutBinding *scratch
) {
    u32 len = 0;
    for (u32 i = 0; i < pipeline->bindings_len; ++i) {
        const GirDescriptorBinding *binding = &pipeline->bindings[i];
        if (binding->set != set) {
            continue;
        }

        scratch[len++] = (VkDescriptorSetLayoutBinding){
            .binding = binding->binding,
            .descriptorType = gir_vulkan_descriptor_type(binding->type),
            .descriptorCount = 1,
            .stageFlags = gir_vulkan_shader_stages(binding->stages),
        };
    }

    const VkDescriptorSetLayoutCreateInfo create = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = len,
        .pBindings = scratch,
    };

    return gir_vulkan_result(context->fn.vkCreateDescriptorSetLayout(
        context->device,
        &create,
        GIR_NULLPTR,
        &pipeline->set_layouts[set]
    ));
}

static GirResult
gir_vulkan_build_layout(
    GirVulkanContext *context, const GirPipelineInfo *info, GirVulkanPipeline *pipeline
) {
    Arena *arena = pipeline->arena;
    u32 sets_len = pipeline->has_bindless_set ? pipeline->bindless_set + 1 : 0;
    pipeline->bindings_len = info->bindings_len;
    pipeline->bindings = push_array(arena, GirDescriptorBinding, GIR_MAX(info->bindings_len, 1));
    for (u32 i = 0; i < info->bindings_len; ++i) {
        GirDescriptorBinding *binding = &pipeline->bindings[i];
        *binding = info->bindings[i];
        if (binding->stages == GIR_SHADER_STAGE_NONE) {
            binding->stages = pipeline->stages;
        }

        binding->access = gir_descriptor_access(binding->usage, binding->stages);
        sets_len = GIR_MAX(sets_len, binding->set + 1);
    }

    // every set below the highest needs a layout, so the ones nothing uses are empty
    pipeline->set_layouts_len = sets_len;
    pipeline->set_layouts = push_array(arena, VkDescriptorSetLayout, GIR_MAX(sets_len, 1));
    Temp scratch = temp_begin(arena);
    VkDescriptorSetLayoutBinding *set_bindings =
        push_array(arena, VkDescriptorSetLayoutBinding, GIR_MAX(info->bindings_len, 1));
    for (u32 set = 0; set < sets_len; ++set) {
        if (pipeline->has_bindless_set && set == pipeline->bindless_set) {
            pipeline->set_layouts[set] = (VkDescriptorSetLayout)(uintptr_t)info->bindless.layout;
            continue;
        }

        const GirResult result = gir_vulkan_build_set_layout(context, pipeline, set, set_bindings);
        if (result != GIR_SUCCESS) {
            temp_end(scratch);

            return result;
        }
    }

    temp_end(scratch);
    pipeline->push_constant_size = info->push_constant_size;
    pipeline->push_constant_stages = gir_vulkan_shader_stages(pipeline->stages);
    const VkPushConstantRange range = {
        .stageFlags = pipeline->push_constant_stages,
        .size = info->push_constant_size,
    };
    const VkPipelineLayoutCreateInfo create = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = sets_len,
        .pSetLayouts = pipeline->set_layouts,
        .pushConstantRangeCount = info->push_constant_size != 0 ? 1 : 0,
        .pPushConstantRanges = &range,
    };
    const VkResult result =
        context->fn.vkCreatePipelineLayout(context->device, &create, GIR_NULLPTR, &pipeline->layout);
    if (result != VK_SUCCESS) {
        return gir_vulkan_result(result);
    }

    gir_vulkan_name(
        context,
        VK_OBJECT_TYPE_PIPELINE_LAYOUT,
        (u64)(uintptr_t)pipeline->layout,
        info->name
    );

    return GIR_SUCCESS;
}

static void
gir_vulkan_copy_inputs(const GirPipelineInfo *info, GirVulkanPipeline *pipeline) {
    pipeline->vertex_bindings_len = info->vertex_bindings_len;
    pipeline->vertex_bindings = gir_array_clone(
        pipeline->arena,
        info->vertex_bindings,
        info->vertex_bindings_len,
        sizeof *info->vertex_bindings
    );
    pipeline->vertex_attributes_len = info->vertex_attributes_len;
    pipeline->vertex_attributes = gir_array_clone(
        pipeline->arena,
        info->vertex_attributes,
        info->vertex_attributes_len,
        sizeof *info->vertex_attributes
    );
    memcpy(pipeline->local_size, info->local_size, sizeof pipeline->local_size);
    pipeline->local_size_spec_mask = info->local_size_spec_mask;
    memcpy(
        pipeline->local_size_spec_ids,
        info->local_size_spec_ids,
        sizeof pipeline->local_size_spec_ids
    );
}

static GirPipelineId
gir_vulkan_store_pipeline(GirVulkanContext *context, const GirVulkanPipeline *pipeline) {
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
gir_vulkan_create_pipeline(void *user, const GirPipelineInfo *info, GirPipelineId *id) {
    GirVulkanContext *context = user;
    *id = GIR_INVALID_PIPELINE;
    GirShaderStage stages;
    VkPipelineBindPoint bind_point;
    GirResult result = gir_vulkan_check_pipeline(context, info, &stages, &bind_point);
    if (result != GIR_SUCCESS) {
        return result;
    }

    GirVulkanPipeline pipeline = {
        .arena = arena_alloc(&(ArenaInfo){
            .reserve_size = GIR_VULKAN_PIPELINE_ARENA,
            .commit_size = GIR_VULKAN_PIPELINE_ARENA,
            .alloc_file = __FILE__,
            .alloc_file_line = __LINE__,
        }),
        .next_free = GIR_INVALID_PIPELINE,
        .bind_point = bind_point,
        .stages = stages,
        .has_bindless_set = info->has_bindless_set,
        .bindless_set = info->bindless_set,
        .bindless = (VkDescriptorSet)(uintptr_t)info->bindless.handle,
    };
    result = gir_vulkan_build_shaders(context, info, &pipeline);
    if (result == GIR_SUCCESS) {
        result = gir_vulkan_build_layout(context, info, &pipeline);
    }

    if (result != GIR_SUCCESS) {
        gir_vulkan_release_pipeline(context, &pipeline);

        return result;
    }

    gir_vulkan_copy_inputs(info, &pipeline);
    *id = gir_vulkan_store_pipeline(context, &pipeline);

    return GIR_SUCCESS;
}

static void
gir_vulkan_destroy_pipeline(void *user, GirPipelineId id) {
    GirVulkanContext *context = user;
    GirVulkanPipeline *pipeline = gir_vulkan_pipeline(context, id);
    if (!pipeline) {
        return;
    }

    gir_vulkan_release_pipeline(context, pipeline);
    pipeline->next_free = context->free_pipeline;
    context->free_pipeline = id;
}

void
gir_vulkan_destroy_pipelines(GirVulkanContext *context) {
    for (u32 i = 0; i < context->pipelines.len; ++i) {
        if (context->pipelines.data[i].arena) {
            gir_vulkan_release_pipeline(context, &context->pipelines.data[i]);
        }
    }
}

static u32
gir_vulkan_spec_size(GirSpecValueKind kind) {
    return kind == GIR_SPEC_VALUE_F64 ? 8 : 4;
}

static GIR_BOOL
gir_vulkan_spec_value_equal(const GirSpecValue *a, const GirSpecValue *b) {
    if (a->kind != b->kind) {
        return false;
    }

    switch (a->kind) {
    case GIR_SPEC_VALUE_BOOL: return a->b == b->b;
    case GIR_SPEC_VALUE_U32: return a->u32 == b->u32;
    case GIR_SPEC_VALUE_I32: return a->i32 == b->i32;
    case GIR_SPEC_VALUE_F32: return memcmp(&a->f32, &b->f32, sizeof a->f32) == 0;
    case GIR_SPEC_VALUE_F64: return memcmp(&a->f64, &b->f64, sizeof a->f64) == 0;
    }

    return false;
}

static GIR_BOOL
gir_vulkan_spec_equal(
    const GirVulkanVariant *variant, const GirSpecEntry *specialization, u32 specialization_len
) {
    if (variant->specialization_len != specialization_len) {
        return false;
    }

    for (u32 i = 0; i < specialization_len; ++i) {
        const GirSpecEntry *a = &variant->specialization[i];
        const GirSpecEntry *b = &specialization[i];
        if (a->id != b->id || !gir_vulkan_spec_value_equal(&a->value, &b->value)) {
            return false;
        }
    }

    return true;
}

// packs the entries the way VkSpecializationInfo reads them, booleans as VkBool32
static VkSpecializationInfo
gir_vulkan_spec_info(Arena *arena, const GirSpecEntry *specialization, u32 specialization_len) {
    VkSpecializationMapEntry *entries =
        push_array(arena, VkSpecializationMapEntry, GIR_MAX(specialization_len, 1));
    u8 *data = push_array(arena, u8, GIR_MAX(specialization_len, 1) * 8);
    u32 size = 0;
    for (u32 i = 0; i < specialization_len; ++i) {
        const GirSpecValue *value = &specialization[i].value;
        const u32 value_size = gir_vulkan_spec_size(value->kind);
        entries[i] = (VkSpecializationMapEntry){
            .constantID = specialization[i].id,
            .offset = size,
            .size = value_size,
        };
        switch (value->kind) {
        case GIR_SPEC_VALUE_BOOL: {
            const VkBool32 flag = value->b ? VK_TRUE : VK_FALSE;
            memcpy(data + size, &flag, sizeof flag);
        } break;
        case GIR_SPEC_VALUE_U32: memcpy(data + size, &value->u32, sizeof value->u32); break;
        case GIR_SPEC_VALUE_I32: memcpy(data + size, &value->i32, sizeof value->i32); break;
        case GIR_SPEC_VALUE_F32: memcpy(data + size, &value->f32, sizeof value->f32); break;
        case GIR_SPEC_VALUE_F64: memcpy(data + size, &value->f64, sizeof value->f64); break;
        }

        size += value_size;
    }

    return (VkSpecializationInfo){
        .mapEntryCount = specialization_len,
        .pMapEntries = entries,
        .dataSize = size,
        .pData = data,
    };
}

static GirResult
gir_vulkan_compute_variant(
    GirVulkanContext *context, GirVulkanPipeline *pipeline, const GirSpecEntry *specialization,
    u32 specialization_len, VkPipeline *out
) {
    for (u32 i = 0; i < pipeline->variants.len; ++i) {
        const GirVulkanVariant *variant = &pipeline->variants.data[i];
        if (gir_vulkan_spec_equal(variant, specialization, specialization_len)) {
            *out = variant->pipeline;

            return GIR_SUCCESS;
        }
    }

    Temp scratch = temp_begin(pipeline->arena);
    const VkSpecializationInfo spec =
        gir_vulkan_spec_info(pipeline->arena, specialization, specialization_len);
    const GirVulkanShader *shader = &pipeline->shaders[0];
    const VkComputePipelineCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage =
            {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                .stage = shader->stage,
                .module = shader->module,
                .pName = shader->entry_point,
                .pSpecializationInfo = specialization_len != 0 ? &spec : GIR_NULLPTR,
            },
        .layout = pipeline->layout,
    };
    VkPipeline made;
    const VkResult result = context->fn.vkCreateComputePipelines(
        context->device,
        VK_NULL_HANDLE,
        1,
        &info,
        GIR_NULLPTR,
        &made
    );
    temp_end(scratch);
    if (result != VK_SUCCESS) {
        return gir_vulkan_result(result);
    }

    const GirVulkanVariant variant = {
        .specialization_len = specialization_len,
        .specialization = gir_array_clone(
            pipeline->arena,
            specialization,
            specialization_len,
            sizeof *specialization
        ),
        .pipeline = made,
    };
    gir_array_push(pipeline->arena, &pipeline->variants, variant);
    *out = made;

    return GIR_SUCCESS;
}

// the core binds descriptors only for a pass that writes some, so the user's set goes with the
// pipeline
static void
gir_vulkan_bind_bindless(
    GirVulkanContext *context, VkCommandBuffer buffer, const GirVulkanPipeline *pipeline
) {
    if (!pipeline->has_bindless_set) {
        return;
    }

    context->fn.vkCmdBindDescriptorSets(
        buffer,
        pipeline->bind_point,
        pipeline->layout,
        pipeline->bindless_set,
        1,
        &pipeline->bindless,
        0,
        GIR_NULLPTR
    );
}

GirResult
gir_vulkan_cmd_bind_pipeline(
    GirDriverFrame *frame, GirCommandList list, GirPipelineId id,
    const GirSpecEntry *specialization, u32 specialization_len
) {
    GirVulkanContext *context = frame->context;
    GirVulkanPipeline *pipeline = gir_vulkan_pipeline(context, id);
    if (!pipeline || pipeline->bind_point != VK_PIPELINE_BIND_POINT_COMPUTE ||
        (specialization_len != 0 && !specialization)) {
        return GIR_ERROR_INVALID_PIPELINE;
    }

    VkPipeline made;
    const GirResult result =
        gir_vulkan_compute_variant(context, pipeline, specialization, specialization_len, &made);
    if (result != GIR_SUCCESS) {
        return result;
    }

    const VkCommandBuffer buffer = gir_vulkan_command_buffer(frame, list);
    context->fn.vkCmdBindPipeline(buffer, pipeline->bind_point, made);
    gir_vulkan_bind_bindless(context, buffer, pipeline);

    return GIR_SUCCESS;
}

void
gir_vulkan_cmd_push_constants(
    GirDriverFrame *frame, GirCommandList list, GirPipelineId id, u32 offset, const void *data,
    u32 size
) {
    GirVulkanContext *context = frame->context;
    const GirVulkanPipeline *pipeline = gir_vulkan_pipeline(context, id);
    if (!pipeline || (u64)offset + size > pipeline->push_constant_size) {
        gir_vulkan_fail(frame, GIR_ERROR_INVALID_PIPELINE);

        return;
    }

    context->fn.vkCmdPushConstants(
        gir_vulkan_command_buffer(frame, list),
        pipeline->layout,
        pipeline->push_constant_stages,
        offset,
        size,
        data
    );
}

void
gir_vulkan_local_size(
    GirDriverFrame *frame, GirPipelineId id, const GirSpecEntry *specialization,
    u32 specialization_len, u32 size[3]
) {
    const GirVulkanPipeline *pipeline = gir_vulkan_pipeline(frame->context, id);
    if (!pipeline) {
        gir_vulkan_fail(frame, GIR_ERROR_INVALID_PIPELINE);

        return;
    }

    for (u32 axis = 0; axis < 3; ++axis) {
        size[axis] = pipeline->local_size[axis];
        if ((pipeline->local_size_spec_mask & (1u << axis)) == 0) {
            continue;
        }

        for (u32 i = 0; i < specialization_len; ++i) {
            const GirSpecEntry *entry = &specialization[i];
            if (entry->id != pipeline->local_size_spec_ids[axis]) {
                continue;
            }

            if (entry->value.kind == GIR_SPEC_VALUE_U32) {
                size[axis] = entry->value.u32;
            }

            if (entry->value.kind == GIR_SPEC_VALUE_I32 && entry->value.i32 > 0) {
                size[axis] = (u32)entry->value.i32;
            }
        }
    }
}

static const GirDescriptorBinding *
gir_vulkan_reflect_bindings(const void *user, GirPipelineId id, u32 *len) {
    const GirVulkanPipeline *pipeline = gir_vulkan_pipeline(user, id);
    if (!pipeline) {
        return GIR_NULLPTR;
    }

    *len = pipeline->bindings_len;

    return pipeline->bindings;
}

static GIR_BOOL
gir_vulkan_reflect_bindless_set(const void *user, GirPipelineId id, u32 *set) {
    const GirVulkanPipeline *pipeline = gir_vulkan_pipeline(user, id);
    if (!pipeline || !pipeline->has_bindless_set) {
        return false;
    }

    *set = pipeline->bindless_set;

    return true;
}

void
gir_vulkan_pipeline_ops(GirVulkanContext *context, GirDriver *driver) {
    driver->pipelines = (GirPipelineBindings){
        .user = context,
        .bindings = gir_vulkan_reflect_bindings,
        .bindless_set = gir_vulkan_reflect_bindless_set,
    };
    driver->create_pipeline = gir_vulkan_create_pipeline;
    driver->destroy_pipeline = gir_vulkan_destroy_pipeline;
}
