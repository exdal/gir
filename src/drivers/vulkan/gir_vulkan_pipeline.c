#include "base/gir_hash.h"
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
    for (u32 i = 0; i < info->shaders_len; i++) {
        const GirShaderInfo *shader = &info->shaders[i];
        // a ray tracing pipeline may have several shaders of a stage
        const GIR_BOOL is_repeated =
            (seen & shader->stage) != 0 && (shader->stage & GIR_VULKAN_RAY_TRACING_STAGES) == 0;
        if (!gir_vulkan_is_one_stage(shader->stage) || is_repeated || !shader->code ||
            shader->code_size == 0 || shader->code_size % 4 != 0) {
            return GIR_ERROR_INVALID_PIPELINE;
        }

        seen |= shader->stage;
    }

    *stages = seen;
    if ((seen & GIR_VULKAN_RAY_TRACING_STAGES) != 0) {
        *bind_point = VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR;
        if ((seen & ~GIR_VULKAN_RAY_TRACING_STAGES) != 0) {
            return GIR_ERROR_INVALID_PIPELINE;
        }

        return (context->features & GIR_VULKAN_FEATURE_RAY_TRACING_PIPELINE) != 0
                   ? GIR_SUCCESS
                   : GIR_ERROR_UNSUPPORTED;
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

    for (u32 i = 0; i < info->bindings_len; i++) {
        const GirDescriptorBinding *binding = &info->bindings[i];
        if (binding->set >= max_sets ||
            gir_vulkan_descriptor_type(binding->type) == VK_DESCRIPTOR_TYPE_MAX_ENUM) {
            return GIR_ERROR_INVALID_PIPELINE;
        }

        for (u32 j = 0; j < i; j++) {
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

    for (u32 i = 0; i < info->vertex_attributes_len; i++) {
        const GirVertexAttribute *attribute = &info->vertex_attributes[i];
        if (gir_vulkan_format(context, attribute->format) == VK_FORMAT_UNDEFINED) {
            return false;
        }

        GIR_BOOL is_bound = false;
        for (u32 j = 0; j < info->vertex_bindings_len; j++) {
            is_bound |= info->vertex_bindings[j].binding == attribute->binding;
        }

        if (!is_bound) {
            return false;
        }
    }

    return true;
}

// the stage a group's shader field must be, or GIR_SHADER_UNUSED when the field may be left out
static GIR_BOOL
gir_vulkan_check_group_shader(
    const GirPipelineInfo *info, u32 index, GirShaderStage allowed, GIR_BOOL is_optional
) {
    if (index == GIR_SHADER_UNUSED) {
        return is_optional;
    }

    return index < info->shaders_len && (info->shaders[index].stage & allowed) != 0;
}

static GirResult
gir_vulkan_check_groups(const GirVulkanContext *context, const GirPipelineInfo *info) {
    if (info->groups_len == 0 || !info->groups) {
        return GIR_ERROR_INVALID_PIPELINE;
    }

    u32 generators = 0;
    for (u32 i = 0; i < info->groups_len; i++) {
        const GirShaderGroup *group = &info->groups[i];
        GIR_BOOL is_valid;
        switch (group->type) {
        case GIR_SHADER_GROUP_TYPE_GENERAL: {
            const GirShaderStage allowed =
                GIR_SHADER_STAGE_RAY_GENERATION | GIR_SHADER_STAGE_MISS | GIR_SHADER_STAGE_CALLABLE;
            is_valid = gir_vulkan_check_group_shader(info, group->general, allowed, false);
            if (is_valid &&
                (info->shaders[group->general].stage & GIR_SHADER_STAGE_RAY_GENERATION)) {
                generators++;
            }
        } break;
        case GIR_SHADER_GROUP_TYPE_TRIANGLES_HIT:
        case GIR_SHADER_GROUP_TYPE_PROCEDURAL_HIT: {
            is_valid =
                gir_vulkan_check_group_shader(
                    info,
                    group->closest_hit,
                    GIR_SHADER_STAGE_CLOSEST_HIT,
                    true
                ) &&
                gir_vulkan_check_group_shader(info, group->any_hit, GIR_SHADER_STAGE_ANY_HIT, true);
            if (group->type == GIR_SHADER_GROUP_TYPE_PROCEDURAL_HIT) {
                is_valid = is_valid && gir_vulkan_check_group_shader(
                                           info,
                                           group->intersection,
                                           GIR_SHADER_STAGE_INTERSECTION,
                                           false
                                       );
            }
        } break;
        default: is_valid = false; break;
        }

        if (!is_valid) {
            return GIR_ERROR_INVALID_PIPELINE;
        }
    }

    if (generators != 1) {
        return GIR_ERROR_INVALID_PIPELINE;
    }

    return GIR_MAX(info->max_recursion_depth, 1) <= context->ray_tracing.max_recursion_depth
               ? GIR_SUCCESS
               : GIR_ERROR_UNSUPPORTED;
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

    if (*bind_point == VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR) {
        return gir_vulkan_check_groups(context, info);
    }

    if (info->groups_len != 0) {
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
    for (u32 i = 0; i < pipeline->variants.len; i++) {
        fn->vkDestroyPipeline(device, pipeline->variants.data[i].pipeline, GIR_NULLPTR);
        if (pipeline->variants.data[i].table) {
            gir_vulkan_destroy_resource(context, pipeline->variants.data[i].table);
        }
    }

    for (u32 i = 0; i < pipeline->shaders_len; i++) {
        if (pipeline->shaders[i].module) {
            fn->vkDestroyShaderModule(device, pipeline->shaders[i].module, GIR_NULLPTR);
        }
    }

    for (u32 i = 0; i < pipeline->set_layouts_len; i++) {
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
    for (u32 i = 0; i < info->shaders_len; i++) {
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
    for (u32 i = 0; i < pipeline->bindings_len; i++) {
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
    for (u32 i = 0; i < info->bindings_len; i++) {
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
    for (u32 set = 0; set < sets_len; set++) {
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
        sizeof(*info->vertex_bindings)
    );
    pipeline->vertex_attributes_len = info->vertex_attributes_len;
    pipeline->vertex_attributes = gir_array_clone(
        pipeline->arena,
        info->vertex_attributes,
        info->vertex_attributes_len,
        sizeof(*info->vertex_attributes)
    );
    memcpy(pipeline->local_size, info->local_size, sizeof(pipeline->local_size));
    pipeline->local_size_spec_mask = info->local_size_spec_mask;
    pipeline->groups_len = info->groups_len;
    pipeline->groups =
        gir_array_clone(pipeline->arena, info->groups, info->groups_len, sizeof(*info->groups));
    pipeline->max_recursion_depth = GIR_MAX(info->max_recursion_depth, 1);
    memcpy(
        pipeline->local_size_spec_ids,
        info->local_size_spec_ids,
        sizeof(pipeline->local_size_spec_ids)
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
    for (u32 i = 0; i < context->pipelines.len; i++) {
        if (context->pipelines.data[i].arena) {
            gir_vulkan_release_pipeline(context, &context->pipelines.data[i]);
        }
    }
}

static u32
gir_vulkan_spec_size(GirSpecValueKind kind) {
    return kind == GIR_SPEC_VALUE_F64 ? 8 : 4;
}

void
gir_vulkan_put(Arena *arena, GirVulkanBytes *bytes, const void *data, u32 size) {
    gir_array_reserve(arena, bytes, bytes->len + size);
    memcpy(bytes->data + bytes->len, data, size);
    bytes->len += size;
}

void
gir_vulkan_put_u32(Arena *arena, GirVulkanBytes *bytes, u32 value) {
    gir_vulkan_put(arena, bytes, &value, sizeof(value));
}

GirVulkanKey
gir_vulkan_key(const GirVulkanBytes *bytes) {
    return (GirVulkanKey){
        .hash = gir_hash_bytes(GIR_HASH_SEED, bytes->data, bytes->len),
        .len = bytes->len,
        .data = bytes->data,
    };
}

GIR_BOOL
gir_vulkan_key_equal(const GirVulkanKey *a, const GirVulkanKey *b) {
    return a->hash == b->hash && a->len == b->len &&
           (a->len == 0 || memcmp(a->data, b->data, a->len) == 0);
}

GirVulkanKey
gir_vulkan_key_clone(Arena *arena, const GirVulkanKey *key) {
    GirVulkanKey clone = *key;
    clone.data = gir_array_clone(arena, key->data, key->len, 1);

    return clone;
}

static void
gir_vulkan_put_specialization(
    Arena *arena, GirVulkanBytes *bytes, const GirSpecEntry *specialization, u32 specialization_len
) {
    gir_vulkan_put_u32(arena, bytes, specialization_len);
    for (u32 i = 0; i < specialization_len; i++) {
        const GirSpecValue *value = &specialization[i].value;
        gir_vulkan_put_u32(arena, bytes, specialization[i].id);
        gir_vulkan_put_u32(arena, bytes, value->kind);
        switch (value->kind) {
        case GIR_SPEC_VALUE_BOOL: gir_vulkan_put_u32(arena, bytes, value->b ? 1 : 0); break;
        case GIR_SPEC_VALUE_U32: gir_vulkan_put_u32(arena, bytes, value->u32); break;
        case GIR_SPEC_VALUE_I32:
            gir_vulkan_put(arena, bytes, &value->i32, sizeof(value->i32));
            break;
        case GIR_SPEC_VALUE_F32:
            gir_vulkan_put(arena, bytes, &value->f32, sizeof(value->f32));
            break;
        case GIR_SPEC_VALUE_F64:
            gir_vulkan_put(arena, bytes, &value->f64, sizeof(value->f64));
            break;
        }
    }
}

static void
gir_vulkan_put_stencil_face(Arena *arena, GirVulkanBytes *bytes, const GirStencilFaceState *face) {
    const u32 values[] = {
        face->fail_op,
        face->pass_op,
        face->depth_fail_op,
        face->compare_op,
        face->compare_mask,
        face->write_mask,
        face->reference,
    };
    gir_vulkan_put(arena, bytes, values, sizeof(values));
}

// What a graphics VkPipeline is made from. Depth bias set when the pipeline is bound is left out,
// so its values share one VkPipeline.
static void
gir_vulkan_put_graphics_state(
    Arena *arena, GirVulkanBytes *bytes, const GirGraphicsPipelineState *state
) {
    const GirRasterizationState *raster = &state->rasterization;
    const u32 fixed[] = {
        state->depth_format,
        state->stencil_format,
        state->samples,
        state->view_mask,
        state->topology,
        state->patch_control_points,
        raster->polygon_mode,
        raster->cull_mode,
        raster->front_face,
        raster->is_depth_clamp_enabled,
        raster->is_rasterizer_discard_enabled,
        raster->is_depth_bias_enabled,
        raster->is_conservative,
        state->depth.is_test_enabled,
        state->depth.is_write_enabled,
        state->depth.compare_op,
        state->stencil.is_test_enabled,
        state->viewport_count,
        state->dynamic,
    };
    gir_vulkan_put(arena, bytes, fixed, sizeof(fixed));
    gir_vulkan_put(arena, bytes, &raster->line_width, sizeof(raster->line_width));
    if ((state->dynamic & GIR_DYNAMIC_STATE_DEPTH_BIAS) == 0) {
        const f32 bias[] = {
            raster->depth_bias_constant,
            raster->depth_bias_clamp,
            raster->depth_bias_slope,
        };
        gir_vulkan_put(arena, bytes, bias, sizeof(bias));
    }

    gir_vulkan_put_stencil_face(arena, bytes, &state->stencil.front);
    gir_vulkan_put_stencil_face(arena, bytes, &state->stencil.back);
    gir_vulkan_put_u32(arena, bytes, state->color_formats_len);
    for (u32 i = 0; i < state->color_formats_len; i++) {
        gir_vulkan_put_u32(arena, bytes, state->color_formats[i]);
    }

    gir_vulkan_put_u32(arena, bytes, state->blend_len);
    for (u32 i = 0; i < state->blend_len; i++) {
        const GirColorBlendState *blend = &state->blend[i];
        const u32 values[] = {
            blend->is_blend_enabled,
            blend->src_color_factor,
            blend->dst_color_factor,
            blend->color_op,
            blend->src_alpha_factor,
            blend->dst_alpha_factor,
            blend->alpha_op,
            blend->write_mask,
        };
        gir_vulkan_put(arena, bytes, values, sizeof(values));
    }

    gir_vulkan_put_u32(arena, bytes, state->viewports_len);
    for (u32 i = 0; i < state->viewports_len; i++) {
        const GirResolvedViewport *viewport = &state->viewports[i];
        const f32 values[] = {
            viewport->x,
            viewport->y,
            viewport->width,
            viewport->height,
            viewport->min_depth,
            viewport->max_depth,
        };
        gir_vulkan_put(arena, bytes, values, sizeof(values));
    }

    gir_vulkan_put_u32(arena, bytes, state->scissors_len);
    for (u32 i = 0; i < state->scissors_len; i++) {
        const GirRect2D *scissor = &state->scissors[i];
        const u32 values[] = {
            (u32)scissor->x,
            (u32)scissor->y,
            scissor->width,
            scissor->height,
        };
        gir_vulkan_put(arena, bytes, values, sizeof(values));
    }

    gir_vulkan_put_specialization(arena, bytes, state->specialization, state->specialization_len);
}

static const GirVulkanVariant *
gir_vulkan_lookup_variant(const GirVulkanPipeline *pipeline, const GirVulkanKey *key) {
    for (u32 i = 0; i < pipeline->variants.len; i++) {
        const GirVulkanVariant *variant = &pipeline->variants.data[i];
        if (gir_vulkan_key_equal(&variant->key, key)) {
            return variant;
        }
    }

    return GIR_NULLPTR;
}

static GIR_BOOL
gir_vulkan_find_variant(
    const GirVulkanPipeline *pipeline, const GirVulkanKey *key, VkPipeline *out
) {
    const GirVulkanVariant *variant = gir_vulkan_lookup_variant(pipeline, key);
    if (!variant) {
        return false;
    }

    *out = variant->pipeline;

    return true;
}

static void
gir_vulkan_add_variant(GirVulkanPipeline *pipeline, const GirVulkanKey *key, VkPipeline made) {
    const GirVulkanVariant variant = {
        .key = gir_vulkan_key_clone(pipeline->arena, key),
        .pipeline = made,
    };
    gir_array_push(pipeline->arena, &pipeline->variants, variant);
}

// packs the entries the way VkSpecializationInfo reads them, booleans as VkBool32
static VkSpecializationInfo
gir_vulkan_spec_info(Arena *arena, const GirSpecEntry *specialization, u32 specialization_len) {
    VkSpecializationMapEntry *entries =
        push_array(arena, VkSpecializationMapEntry, GIR_MAX(specialization_len, 1));
    u8 *data = push_array(arena, u8, GIR_MAX(specialization_len, 1) * 8);
    u32 size = 0;
    for (u32 i = 0; i < specialization_len; i++) {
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
            memcpy(data + size, &flag, sizeof(flag));
        } break;
        case GIR_SPEC_VALUE_U32: memcpy(data + size, &value->u32, sizeof(value->u32)); break;
        case GIR_SPEC_VALUE_I32: memcpy(data + size, &value->i32, sizeof(value->i32)); break;
        case GIR_SPEC_VALUE_F32: memcpy(data + size, &value->f32, sizeof(value->f32)); break;
        case GIR_SPEC_VALUE_F64: memcpy(data + size, &value->f64, sizeof(value->f64)); break;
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

static VkPipelineShaderStageCreateInfo *
gir_vulkan_stage_infos(
    Arena *arena, const GirVulkanPipeline *pipeline, const VkSpecializationInfo *specialization
) {
    VkPipelineShaderStageCreateInfo *stages =
        push_array(arena, VkPipelineShaderStageCreateInfo, pipeline->shaders_len);
    for (u32 i = 0; i < pipeline->shaders_len; i++) {
        const GirVulkanShader *shader = &pipeline->shaders[i];
        stages[i] = (VkPipelineShaderStageCreateInfo){
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = shader->stage,
            .module = shader->module,
            .pName = shader->entry_point,
            .pSpecializationInfo = specialization,
        };
    }

    return stages;
}

// Scratch stays in the frame's arena, which is cleared when the frame is begun again.
static GirResult
gir_vulkan_compute_variant(
    GirDriverFrame *frame, GirVulkanPipeline *pipeline, const GirSpecEntry *specialization,
    u32 specialization_len, VkPipeline *out
) {
    GirVulkanContext *context = frame->context;
    Arena *arena = frame->arena;
    GirVulkanBytes bytes = {0};
    gir_vulkan_put_specialization(arena, &bytes, specialization, specialization_len);
    const GirVulkanKey key = gir_vulkan_key(&bytes);
    if (gir_vulkan_find_variant(pipeline, &key, out)) {
        return GIR_SUCCESS;
    }

    const VkSpecializationInfo spec =
        gir_vulkan_spec_info(arena, specialization, specialization_len);
    const VkComputePipelineCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage =
            *gir_vulkan_stage_infos(arena, pipeline, specialization_len != 0 ? &spec : GIR_NULLPTR),
        .layout = pipeline->layout,
    };
    const VkResult result =
        context->fn
            .vkCreateComputePipelines(context->device, VK_NULL_HANDLE, 1, &info, GIR_NULLPTR, out);
    if (result != VK_SUCCESS) {
        return gir_vulkan_result(result);
    }

    gir_vulkan_add_variant(pipeline, &key, *out);

    return GIR_SUCCESS;
}

// the regions of the table, in the order of GirVulkanList.regions
enum {
    GIR_VULKAN_REGION_RAY_GENERATION,
    GIR_VULKAN_REGION_MISS,
    GIR_VULKAN_REGION_HIT,
    GIR_VULKAN_REGION_CALLABLE,
    GIR_VULKAN_REGIONS,
};

static u32
gir_vulkan_group_region(const GirVulkanPipeline *pipeline, const GirShaderGroup *group) {
    if (group->type != GIR_SHADER_GROUP_TYPE_GENERAL) {
        return GIR_VULKAN_REGION_HIT;
    }

    switch (pipeline->shaders[group->general].stage) {
    case VK_SHADER_STAGE_RAYGEN_BIT_KHR: return GIR_VULKAN_REGION_RAY_GENERATION;
    case VK_SHADER_STAGE_MISS_BIT_KHR: return GIR_VULKAN_REGION_MISS;
    default: return GIR_VULKAN_REGION_CALLABLE;
    }
}

static VkRayTracingShaderGroupCreateInfoKHR *
gir_vulkan_group_infos(Arena *arena, const GirVulkanPipeline *pipeline) {
    VkRayTracingShaderGroupCreateInfoKHR *infos =
        push_array(arena, VkRayTracingShaderGroupCreateInfoKHR, pipeline->groups_len);
    for (u32 i = 0; i < pipeline->groups_len; i++) {
        const GirShaderGroup *group = &pipeline->groups[i];
        infos[i] = (VkRayTracingShaderGroupCreateInfoKHR){
            .sType = VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR,
            .generalShader = VK_SHADER_UNUSED_KHR,
            .closestHitShader = VK_SHADER_UNUSED_KHR,
            .anyHitShader = VK_SHADER_UNUSED_KHR,
            .intersectionShader = VK_SHADER_UNUSED_KHR,
        };
        if (group->type == GIR_SHADER_GROUP_TYPE_GENERAL) {
            infos[i].type = VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR;
            infos[i].generalShader = group->general;

            continue;
        }

        const GIR_BOOL is_procedural = group->type == GIR_SHADER_GROUP_TYPE_PROCEDURAL_HIT;
        infos[i].type = is_procedural ? VK_RAY_TRACING_SHADER_GROUP_TYPE_PROCEDURAL_HIT_GROUP_KHR
                                      : VK_RAY_TRACING_SHADER_GROUP_TYPE_TRIANGLES_HIT_GROUP_KHR;
        infos[i].closestHitShader = group->closest_hit;
        infos[i].anyHitShader = group->any_hit;
        if (is_procedural) {
            infos[i].intersectionShader = group->intersection;
        }
    }

    return infos;
}

// Makes the shader binding table of a ray tracing pipeline. A region without groups stays zero.
static GirResult
gir_vulkan_build_table(
    GirDriverFrame *frame, const GirVulkanPipeline *pipeline, VkPipeline made,
    GirVulkanVariant *variant
) {
    GirVulkanContext *context = frame->context;
    const u64 handle_size = context->ray_tracing.handle_size;
    const u64 handle_stride = GIR_ALIGN_UP(handle_size, (u64)context->ray_tracing.handle_alignment);
    const u64 base_alignment = context->ray_tracing.base_alignment;
    u8 *handles = push_array(frame->arena, u8, (u64)pipeline->groups_len * handle_size);
    VkResult vk_result = context->fn.vkGetRayTracingShaderGroupHandlesKHR(
        context->device,
        made,
        0,
        pipeline->groups_len,
        (usize)pipeline->groups_len * handle_size,
        handles
    );
    if (vk_result != VK_SUCCESS) {
        return gir_vulkan_result(vk_result);
    }

    u32 counts[GIR_VULKAN_REGIONS] = {0};
    for (u32 i = 0; i < pipeline->groups_len; i++) {
        counts[gir_vulkan_group_region(pipeline, &pipeline->groups[i])]++;
    }

    u64 offsets[GIR_VULKAN_REGIONS];
    u64 total = 0;
    for (u32 region = 0; region < GIR_VULKAN_REGIONS; region++) {
        total = GIR_ALIGN_UP(total, base_alignment);
        offsets[region] = total;
        total += counts[region] * handle_stride;
    }

    GirVulkanResource *table;
    const GirResult result = gir_vulkan_create_buffer_resource(
        context,
        total + base_alignment,
        VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
        GIR_MEMORY_LOCATION_CPU_TO_GPU,
        "shader binding table",
        &table
    );
    if (result != GIR_SUCCESS) {
        return result;
    }

    // CPU_TO_GPU memory is host coherent, so the writes need no flush
    const VkBufferDeviceAddressInfo address_info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,
        .buffer = table->buffer,
    };
    const u64 address = context->fn.vkGetBufferDeviceAddress(context->device, &address_info);
    const u64 shift = GIR_ALIGN_UP(address, base_alignment) - address;
    memset(table->mapped, 0, total + base_alignment);
    u32 filled[GIR_VULKAN_REGIONS] = {0};
    for (u32 i = 0; i < pipeline->groups_len; i++) {
        const u32 region = gir_vulkan_group_region(pipeline, &pipeline->groups[i]);
        memcpy(
            table->mapped + shift + offsets[region] + filled[region]++ * handle_stride,
            handles + i * handle_size,
            handle_size
        );
    }

    variant->table = table;
    for (u32 region = 0; region < GIR_VULKAN_REGIONS; region++) {
        if (counts[region] == 0) {
            continue;
        }

        variant->regions[region] = (VkStridedDeviceAddressRegionKHR){
            .deviceAddress = address + shift + offsets[region],
            .stride = handle_stride,
            .size = counts[region] * handle_stride,
        };
    }

    return GIR_SUCCESS;
}

// Scratch stays in the frame's arena, which is cleared when the frame is begun again.
static GirResult
gir_vulkan_ray_tracing_variant(
    GirDriverFrame *frame, GirVulkanPipeline *pipeline, const GirSpecEntry *specialization,
    u32 specialization_len, GirVulkanVariant *out
) {
    GirVulkanContext *context = frame->context;
    Arena *arena = frame->arena;
    GirVulkanBytes bytes = {0};
    gir_vulkan_put_specialization(arena, &bytes, specialization, specialization_len);
    const GirVulkanKey key = gir_vulkan_key(&bytes);
    const GirVulkanVariant *found = gir_vulkan_lookup_variant(pipeline, &key);
    if (found) {
        *out = *found;

        return GIR_SUCCESS;
    }

    const u64 handle_stride = GIR_ALIGN_UP(
        (u64)context->ray_tracing.handle_size,
        (u64)context->ray_tracing.handle_alignment
    );
    if (handle_stride > context->ray_tracing.max_stride) {
        return GIR_ERROR_UNSUPPORTED;
    }

    const VkSpecializationInfo spec =
        gir_vulkan_spec_info(arena, specialization, specialization_len);
    const VkRayTracingPipelineCreateInfoKHR info = {
        .sType = VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR,
        .stageCount = pipeline->shaders_len,
        .pStages =
            gir_vulkan_stage_infos(arena, pipeline, specialization_len != 0 ? &spec : GIR_NULLPTR),
        .groupCount = pipeline->groups_len,
        .pGroups = gir_vulkan_group_infos(arena, pipeline),
        .maxPipelineRayRecursionDepth = pipeline->max_recursion_depth,
        .layout = pipeline->layout,
    };
    VkPipeline made;
    const VkResult vk_result = context->fn.vkCreateRayTracingPipelinesKHR(
        context->device,
        VK_NULL_HANDLE,
        VK_NULL_HANDLE,
        1,
        &info,
        GIR_NULLPTR,
        &made
    );
    if (vk_result != VK_SUCCESS) {
        return gir_vulkan_result(vk_result);
    }

    GirVulkanVariant variant = {.pipeline = made};
    const GirResult result = gir_vulkan_build_table(frame, pipeline, made, &variant);
    if (result != GIR_SUCCESS) {
        context->fn.vkDestroyPipeline(context->device, made, GIR_NULLPTR);

        return result;
    }

    variant.key = gir_vulkan_key_clone(pipeline->arena, &key);
    gir_array_push(pipeline->arena, &pipeline->variants, variant);
    *out = variant;

    return GIR_SUCCESS;
}

static VkPipelineVertexInputStateCreateInfo
gir_vulkan_vertex_input(Arena *arena, GirVulkanContext *context, const GirVulkanPipeline *pipeline) {
    VkVertexInputBindingDescription *bindings = push_array(
        arena,
        VkVertexInputBindingDescription,
        GIR_MAX(pipeline->vertex_bindings_len, 1)
    );
    for (u32 i = 0; i < pipeline->vertex_bindings_len; i++) {
        const GirVertexBinding *binding = &pipeline->vertex_bindings[i];
        bindings[i] = (VkVertexInputBindingDescription){
            .binding = binding->binding,
            .stride = binding->stride,
            .inputRate = binding->is_per_instance ? VK_VERTEX_INPUT_RATE_INSTANCE
                                                  : VK_VERTEX_INPUT_RATE_VERTEX,
        };
    }

    VkVertexInputAttributeDescription *attributes = push_array(
        arena,
        VkVertexInputAttributeDescription,
        GIR_MAX(pipeline->vertex_attributes_len, 1)
    );
    for (u32 i = 0; i < pipeline->vertex_attributes_len; i++) {
        const GirVertexAttribute *attribute = &pipeline->vertex_attributes[i];
        attributes[i] = (VkVertexInputAttributeDescription){
            .location = attribute->location,
            .binding = attribute->binding,
            .format = gir_vulkan_format(context, attribute->format),
            .offset = attribute->offset,
        };
    }

    return (VkPipelineVertexInputStateCreateInfo){
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = pipeline->vertex_bindings_len,
        .pVertexBindingDescriptions = bindings,
        .vertexAttributeDescriptionCount = pipeline->vertex_attributes_len,
        .pVertexAttributeDescriptions = attributes,
    };
}

// Static viewports and scissors, a dynamic part is left null.
static VkPipelineViewportStateCreateInfo
gir_vulkan_viewport_state(Arena *arena, const GirGraphicsPipelineState *state) {
    VkViewport *viewports = GIR_NULLPTR;
    if ((state->dynamic & GIR_DYNAMIC_STATE_VIEWPORT) == 0) {
        viewports = push_array(arena, VkViewport, GIR_MAX(state->viewports_len, 1));
        for (u32 i = 0; i < state->viewports_len; i++) {
            const GirResolvedViewport *viewport = &state->viewports[i];
            viewports[i] = (VkViewport){
                viewport->x,
                viewport->y,
                viewport->width,
                viewport->height,
                viewport->min_depth,
                viewport->max_depth,
            };
        }
    }

    VkRect2D *scissors = GIR_NULLPTR;
    if ((state->dynamic & GIR_DYNAMIC_STATE_SCISSOR) == 0) {
        scissors = push_array(arena, VkRect2D, GIR_MAX(state->scissors_len, 1));
        for (u32 i = 0; i < state->scissors_len; i++) {
            const GirRect2D *scissor = &state->scissors[i];
            scissors[i] = (VkRect2D){
                {scissor->x, scissor->y},
                {scissor->width, scissor->height},
            };
        }
    }

    return (VkPipelineViewportStateCreateInfo){
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = state->viewport_count,
        .pViewports = viewports,
        .scissorCount = state->viewport_count,
        .pScissors = scissors,
    };
}

static VkStencilOpState
gir_vulkan_stencil_face(const GirStencilFaceState *face) {
    return (VkStencilOpState){
        .failOp = gir_vulkan_stencil_op(face->fail_op),
        .passOp = gir_vulkan_stencil_op(face->pass_op),
        .depthFailOp = gir_vulkan_stencil_op(face->depth_fail_op),
        .compareOp = gir_vulkan_compare_op(face->compare_op),
        .compareMask = face->compare_mask,
        .writeMask = face->write_mask,
        .reference = face->reference,
    };
}

static VkPipelineColorBlendAttachmentState *
gir_vulkan_blend_attachments(Arena *arena, const GirGraphicsPipelineState *state) {
    VkPipelineColorBlendAttachmentState *attachments =
        push_array(arena, VkPipelineColorBlendAttachmentState, GIR_MAX(state->blend_len, 1));
    for (u32 i = 0; i < state->blend_len; i++) {
        const GirColorBlendState *blend = &state->blend[i];
        attachments[i] = (VkPipelineColorBlendAttachmentState){
            .blendEnable = blend->is_blend_enabled ? VK_TRUE : VK_FALSE,
            .srcColorBlendFactor = gir_vulkan_blend_factor(blend->src_color_factor),
            .dstColorBlendFactor = gir_vulkan_blend_factor(blend->dst_color_factor),
            .colorBlendOp = gir_vulkan_blend_op(blend->color_op),
            .srcAlphaBlendFactor = gir_vulkan_blend_factor(blend->src_alpha_factor),
            .dstAlphaBlendFactor = gir_vulkan_blend_factor(blend->dst_alpha_factor),
            .alphaBlendOp = gir_vulkan_blend_op(blend->alpha_op),
            .colorWriteMask = gir_vulkan_color_components(blend->write_mask),
        };
    }

    return attachments;
}

static GirResult
gir_vulkan_graphics_variant(
    GirDriverFrame *frame, GirVulkanPipeline *pipeline, const GirGraphicsPipelineState *state,
    VkPipeline *out
) {
    GirVulkanContext *context = frame->context;
    Arena *arena = frame->arena;
    GirVulkanBytes bytes = {0};
    gir_vulkan_put_graphics_state(arena, &bytes, state);
    const GirVulkanKey key = gir_vulkan_key(&bytes);
    if (gir_vulkan_find_variant(pipeline, &key, out)) {
        return GIR_SUCCESS;
    }

    VkPipelineRenderingCreateInfo rendering;
    VkRenderPass render_pass;
    GirResult result = gir_vulkan_pipeline_target(context, arena, state, &rendering, &render_pass);
    if (result != GIR_SUCCESS) {
        return result;
    }

    const VkSpecializationInfo spec =
        gir_vulkan_spec_info(arena, state->specialization, state->specialization_len);
    const GIR_BOOL is_mesh = (pipeline->stages & GIR_SHADER_STAGE_MESH) != 0;
    const GIR_BOOL is_tessellated = (pipeline->stages & GIR_SHADER_STAGE_TESSELLATION_CONTROL) != 0;
    const VkPipelineVertexInputStateCreateInfo vertex_input =
        gir_vulkan_vertex_input(arena, context, pipeline);
    const VkPipelineInputAssemblyStateCreateInfo input_assembly = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = gir_vulkan_topology(state->topology),
    };
    const VkPipelineTessellationStateCreateInfo tessellation = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_TESSELLATION_STATE_CREATE_INFO,
        .patchControlPoints = state->patch_control_points,
    };
    const VkPipelineViewportStateCreateInfo viewport = gir_vulkan_viewport_state(arena, state);
    const GirRasterizationState *raster = &state->rasterization;
    const VkPipelineRasterizationStateCreateInfo rasterization = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .depthClampEnable = raster->is_depth_clamp_enabled ? VK_TRUE : VK_FALSE,
        .rasterizerDiscardEnable = raster->is_rasterizer_discard_enabled ? VK_TRUE : VK_FALSE,
        .polygonMode = gir_vulkan_polygon_mode(raster->polygon_mode),
        .cullMode = gir_vulkan_cull_mode(raster->cull_mode),
        .frontFace = gir_vulkan_front_face(raster->front_face),
        .depthBiasEnable = raster->is_depth_bias_enabled ? VK_TRUE : VK_FALSE,
        .depthBiasConstantFactor = raster->depth_bias_constant,
        .depthBiasClamp = raster->depth_bias_clamp,
        .depthBiasSlopeFactor = raster->depth_bias_slope,
        .lineWidth = raster->line_width,
    };
    const VkPipelineMultisampleStateCreateInfo multisample = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = gir_vulkan_samples(state->samples),
    };
    const VkPipelineDepthStencilStateCreateInfo depth_stencil = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = state->depth.is_test_enabled ? VK_TRUE : VK_FALSE,
        .depthWriteEnable = state->depth.is_write_enabled ? VK_TRUE : VK_FALSE,
        .depthCompareOp = gir_vulkan_compare_op(state->depth.compare_op),
        .stencilTestEnable = state->stencil.is_test_enabled ? VK_TRUE : VK_FALSE,
        .front = gir_vulkan_stencil_face(&state->stencil.front),
        .back = gir_vulkan_stencil_face(&state->stencil.back),
    };
    const VkPipelineColorBlendStateCreateInfo blend = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = state->blend_len,
        .pAttachments = gir_vulkan_blend_attachments(arena, state),
    };
    VkDynamicState dynamic_states[3];
    u32 dynamic_states_len = 0;
    if (state->dynamic & GIR_DYNAMIC_STATE_VIEWPORT) {
        dynamic_states[dynamic_states_len++] = VK_DYNAMIC_STATE_VIEWPORT;
    }

    if (state->dynamic & GIR_DYNAMIC_STATE_SCISSOR) {
        dynamic_states[dynamic_states_len++] = VK_DYNAMIC_STATE_SCISSOR;
    }

    if (state->dynamic & GIR_DYNAMIC_STATE_DEPTH_BIAS) {
        dynamic_states[dynamic_states_len++] = VK_DYNAMIC_STATE_DEPTH_BIAS;
    }

    const VkPipelineDynamicStateCreateInfo dynamic = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = dynamic_states_len,
        .pDynamicStates = dynamic_states,
    };
    const VkGraphicsPipelineCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .pNext = render_pass == VK_NULL_HANDLE ? &rendering : GIR_NULLPTR,
        .stageCount = pipeline->shaders_len,
        .pStages = gir_vulkan_stage_infos(
            arena,
            pipeline,
            state->specialization_len != 0 ? &spec : GIR_NULLPTR
        ),
        .pVertexInputState = is_mesh ? GIR_NULLPTR : &vertex_input,
        .pInputAssemblyState = is_mesh ? GIR_NULLPTR : &input_assembly,
        .pTessellationState = is_tessellated ? &tessellation : GIR_NULLPTR,
        .pViewportState = &viewport,
        .pRasterizationState = &rasterization,
        .pMultisampleState = &multisample,
        .pDepthStencilState = &depth_stencil,
        .pColorBlendState = &blend,
        .pDynamicState = &dynamic,
        .layout = pipeline->layout,
        .renderPass = render_pass,
    };
    const VkResult made =
        context->fn
            .vkCreateGraphicsPipelines(context->device, VK_NULL_HANDLE, 1, &info, GIR_NULLPTR, out);
    if (made != VK_SUCCESS) {
        return gir_vulkan_result(made);
    }

    gir_vulkan_add_variant(pipeline, &key, *out);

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
    const GIR_BOOL is_ray_tracing =
        pipeline && pipeline->bind_point == VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR;
    if (!pipeline || (pipeline->bind_point != VK_PIPELINE_BIND_POINT_COMPUTE && !is_ray_tracing) ||
        (specialization_len != 0 && !specialization)) {
        return GIR_ERROR_INVALID_PIPELINE;
    }

    VkPipeline made;
    GirVulkanVariant variant = {0};
    GirResult result;
    if (is_ray_tracing) {
        result = gir_vulkan_ray_tracing_variant(
            frame,
            pipeline,
            specialization,
            specialization_len,
            &variant
        );
        made = variant.pipeline;
    } else {
        result =
            gir_vulkan_compute_variant(frame, pipeline, specialization, specialization_len, &made);
    }

    if (result != GIR_SUCCESS) {
        return result;
    }

    const VkCommandBuffer buffer = gir_vulkan_command_buffer(frame, list);
    context->fn.vkCmdBindPipeline(buffer, pipeline->bind_point, made);
    gir_vulkan_bind_bindless(context, buffer, pipeline);
    if (is_ray_tracing) {
        GirVulkanList *recorded = &frame->lists.data[list];
        recorded->has_ray_tracing = true;
        memcpy(recorded->regions, variant.regions, sizeof(recorded->regions));
    }

    return GIR_SUCCESS;
}

void
gir_vulkan_cmd_trace_rays(
    GirDriverFrame *frame, GirCommandList list, u32 width, u32 height, u32 depth
) {
    GirVulkanContext *context = frame->context;
    if ((context->features & GIR_VULKAN_FEATURE_RAY_TRACING_PIPELINE) == 0) {
        gir_vulkan_fail(frame, GIR_ERROR_UNSUPPORTED);

        return;
    }

    const GirVulkanList *recorded = &frame->lists.data[list];
    if (!recorded->has_ray_tracing) {
        gir_vulkan_fail(frame, GIR_ERROR_INVALID_PIPELINE);

        return;
    }

    context->fn.vkCmdTraceRaysKHR(
        recorded->buffer,
        &recorded->regions[GIR_VULKAN_REGION_RAY_GENERATION],
        &recorded->regions[GIR_VULKAN_REGION_MISS],
        &recorded->regions[GIR_VULKAN_REGION_HIT],
        &recorded->regions[GIR_VULKAN_REGION_CALLABLE],
        width,
        height,
        depth
    );
}

GirResult
gir_vulkan_cmd_bind_graphics_pipeline(
    GirDriverFrame *frame, GirCommandList list, const GirGraphicsPipelineState *state
) {
    GirVulkanContext *context = frame->context;
    GirVulkanPipeline *pipeline = gir_vulkan_pipeline(context, state->pipeline);
    const GIR_BOOL is_valid = pipeline && pipeline->bind_point == VK_PIPELINE_BIND_POINT_GRAPHICS &&
                              state->blend_len == state->color_formats_len &&
                              state->viewport_count != 0;
    if (!is_valid) {
        return GIR_ERROR_INVALID_PIPELINE;
    }

    // needs VK_EXT_conservative_rasterization, which the context does not know of
    if (state->rasterization.is_conservative) {
        return GIR_ERROR_UNSUPPORTED;
    }

    VkPipeline made;
    const GirResult result = gir_vulkan_graphics_variant(frame, pipeline, state, &made);
    if (result != GIR_SUCCESS) {
        return result;
    }

    const VkCommandBuffer buffer = gir_vulkan_command_buffer(frame, list);
    context->fn.vkCmdBindPipeline(buffer, pipeline->bind_point, made);
    if (state->dynamic & GIR_DYNAMIC_STATE_DEPTH_BIAS) {
        const GirRasterizationState *raster = &state->rasterization;
        context->fn.vkCmdSetDepthBias(
            buffer,
            raster->depth_bias_constant,
            raster->depth_bias_clamp,
            raster->depth_bias_slope
        );
    }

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

    for (u32 axis = 0; axis < 3; axis++) {
        size[axis] = pipeline->local_size[axis];
        if ((pipeline->local_size_spec_mask & (1u << axis)) == 0) {
            continue;
        }

        for (u32 i = 0; i < specialization_len; i++) {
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
