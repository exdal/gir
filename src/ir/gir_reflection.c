#include "ir/gir_reflection.h"

#include "base/gir_array.h"
#include "ir/gir_access.h"
#include "ir/gir_ir.h"

#include <stdarg.h>
#include <stdio.h>

#define GIR_REFLECTION_SIZED_STAGES                                                                \
    (GIR_SHADER_STAGE_COMPUTE | GIR_SHADER_STAGE_TASK | GIR_SHADER_STAGE_MESH)

static GirResult
gir_reflection_fail(const GirPipelineInfo *info, const char *format, ...) {
    va_list args;
    va_start(args, format);
    fprintf(stderr, "gir: pipeline \"%s\": ", info->name ? info->name : "");
    vfprintf(stderr, format, args);
    fputc('\n', stderr);
    va_end(args);

    return GIR_ERROR_INVALID_PIPELINE;
}

static GirDescriptorBinding *
gir_reflection_find(const GirPipelineReflection *out, u32 set, u32 binding) {
    for (u32 i = 0; i < out->bindings_len; i++) {
        GirDescriptorBinding *found = &out->bindings[i];
        if (found->set == set && found->binding == binding) {
            return found;
        }
    }

    return GIR_NULLPTR;
}

// storage reads and writes widen to READ_WRITE, any other difference is a conflict
static GIR_BOOL
gir_reflection_merge_usage(GirDescriptorUsage *usage, GirDescriptorUsage other) {
    if (*usage == other) {
        return true;
    }

    const GIR_BOOL is_storage =
        (*usage == GIR_DESCRIPTOR_USAGE_READ || *usage == GIR_DESCRIPTOR_USAGE_READ_WRITE) &&
        (other == GIR_DESCRIPTOR_USAGE_READ || other == GIR_DESCRIPTOR_USAGE_READ_WRITE);
    *usage = GIR_DESCRIPTOR_USAGE_READ_WRITE;

    return is_storage;
}

static GIR_BOOL
gir_reflection_agrees(const GirDescriptorBinding *merged, const GirDescriptorBinding *binding) {
    return merged->type == binding->type && merged->count == binding->count &&
           (merged->is_variable_count != 0) == (binding->is_variable_count != 0);
}

static GIR_BOOL
gir_reflection_is_repeated(const GirShaderReflection *reflection, u32 index) {
    const GirDescriptorBinding *binding = &reflection->bindings[index];
    for (u32 i = 0; i < index; i++) {
        const GirDescriptorBinding *other = &reflection->bindings[i];
        if (other->set == binding->set && other->binding == binding->binding) {
            return true;
        }
    }

    return false;
}

static GirResult
gir_reflection_merge_bindings(
    Arena *arena, const GirPipelineInfo *info, GirPipelineReflection *out
) {
    u32 capacity = 0;
    for (u32 i = 0; i < info->shaders_len; i++) {
        const GirShaderReflection *reflection = &info->shaders[i].reflection;
        if (reflection->bindings_len != 0 && !reflection->bindings) {
            return gir_reflection_fail(info, "shader %u has no bindings array", i);
        }

        capacity += reflection->bindings_len;
    }

    out->bindings = push_array(arena, GirDescriptorBinding, GIR_MAX(capacity, 1));
    for (u32 i = 0; i < info->shaders_len; i++) {
        const GirShaderInfo *shader = &info->shaders[i];
        const GirShaderReflection *reflection = &shader->reflection;
        for (u32 j = 0; j < reflection->bindings_len; j++) {
            const GirDescriptorBinding *binding = &reflection->bindings[j];
            // the user's own set, which the reflection reports but gir never writes
            if (info->has_bindless_set && binding->set == info->bindless_set) {
                continue;
            }

            if (gir_reflection_is_repeated(reflection, j)) {
                return gir_reflection_fail(
                    info,
                    "shader %u declares set %u binding %u twice",
                    i,
                    binding->set,
                    binding->binding
                );
            }

            GirDescriptorBinding *merged = gir_reflection_find(out, binding->set, binding->binding);
            if (!merged) {
                merged = &out->bindings[out->bindings_len++];
                *merged = *binding;
                merged->stages = shader->stage;
                continue;
            }

            if (!gir_reflection_agrees(merged, binding) ||
                !gir_reflection_merge_usage(&merged->usage, binding->usage)) {
                return gir_reflection_fail(
                    info,
                    "shader %u declares set %u binding %u unlike an earlier shader",
                    i,
                    binding->set,
                    binding->binding
                );
            }

            merged->stages |= shader->stage;
        }
    }

    for (u32 i = 0; i < out->bindings_len; i++) {
        GirDescriptorBinding *binding = &out->bindings[i];
        binding->access = gir_descriptor_access(binding->usage, binding->stages);
    }

    return GIR_SUCCESS;
}

static GirResult
gir_reflection_merge_push_constants(const GirPipelineInfo *info, GirPipelineReflection *out) {
    u64 end = 0;
    for (u32 i = 0; i < info->shaders_len; i++) {
        const GirShaderReflection *reflection = &info->shaders[i].reflection;
        if (reflection->push_constant_size != 0) {
            end =
                GIR_MAX(end, (u64)reflection->push_constant_offset + reflection->push_constant_size);
        }
    }

    if (end > UINT32_MAX) {
        return gir_reflection_fail(info, "push constants end past 4 GiB");
    }

    out->push_constant_size = (u32)end;

    return GIR_SUCCESS;
}

// interleaved in binding 0 in location order, each input right after the one before
static GirResult
gir_reflection_pack_inputs(
    Arena *arena, const GirPipelineInfo *info, const GirShaderReflection *vertex,
    GirPipelineReflection *out
) {
    const u32 len = vertex->vertex_inputs_len;
    GirVertexAttribute *attributes = push_array(arena, GirVertexAttribute, len);
    for (u32 i = 0; i < len; i++) {
        const GirVertexInput *input = &vertex->vertex_inputs[i];
        u32 at = i;
        while (at > 0 && attributes[at - 1].location > input->location) {
            attributes[at] = attributes[at - 1];
            at--;
        }

        attributes[at] = (GirVertexAttribute){.location = input->location, .format = input->format};
    }

    u32 stride = 0;
    for (u32 i = 0; i < len; i++) {
        GirVertexAttribute *attribute = &attributes[i];
        const u32 size = gir_format_size(attribute->format);
        if (size == 0) {
            return gir_reflection_fail(
                info,
                "vertex input at location %u has no fixed size",
                attribute->location
            );
        }

        if (i > 0 && attributes[i - 1].location == attribute->location) {
            return gir_reflection_fail(
                info,
                "two vertex inputs at location %u",
                attribute->location
            );
        }

        attribute->offset = stride;
        stride += size;
    }

    out->vertex_bindings = push_array(arena, GirVertexBinding, 1);
    out->vertex_bindings[0] = (GirVertexBinding){.binding = 0, .stride = stride};
    out->vertex_bindings_len = 1;
    out->vertex_attributes = attributes;
    out->vertex_attributes_len = len;

    return GIR_SUCCESS;
}

static GirResult
gir_reflection_merge_vertex_input(
    Arena *arena, const GirPipelineInfo *info, GirPipelineReflection *out
) {
    const GirShaderReflection *vertex = GIR_NULLPTR;
    for (u32 i = 0; i < info->shaders_len; i++) {
        const GirShaderInfo *shader = &info->shaders[i];
        const GirShaderReflection *reflection = &shader->reflection;
        if (reflection->vertex_inputs_len == 0) {
            continue;
        }

        if (!reflection->vertex_inputs || shader->stage != GIR_SHADER_STAGE_VERTEX) {
            return gir_reflection_fail(info, "shader %u has vertex inputs it cannot have", i);
        }

        vertex = reflection;
    }

    const GIR_BOOL is_explicit = info->vertex_bindings_len != 0 || info->vertex_attributes_len != 0;
    if (!is_explicit) {
        return vertex ? gir_reflection_pack_inputs(arena, info, vertex, out) : GIR_SUCCESS;
    }

    if ((info->vertex_bindings_len != 0 && !info->vertex_bindings) ||
        (info->vertex_attributes_len != 0 && !info->vertex_attributes)) {
        return gir_reflection_fail(info, "a vertex layout array is missing");
    }

    out->vertex_bindings_len = info->vertex_bindings_len;
    out->vertex_bindings = gir_array_clone(
        arena,
        info->vertex_bindings,
        info->vertex_bindings_len,
        sizeof(*info->vertex_bindings)
    );
    out->vertex_attributes_len = info->vertex_attributes_len;
    out->vertex_attributes = gir_array_clone(
        arena,
        info->vertex_attributes,
        info->vertex_attributes_len,
        sizeof(*info->vertex_attributes)
    );

    return GIR_SUCCESS;
}

// what a dispatch counts in: compute, else task, else mesh workgroups
static u32
gir_reflection_size_rank(GirShaderStage stage) {
    switch (stage) {
    case GIR_SHADER_STAGE_COMPUTE: return 0;
    case GIR_SHADER_STAGE_TASK: return 1;
    default: return 2;
    }
}

static GirResult
gir_reflection_merge_local_size(const GirPipelineInfo *info, GirPipelineReflection *out) {
    const GirShaderInfo *sized = GIR_NULLPTR;
    for (u32 i = 0; i < info->shaders_len; i++) {
        const GirShaderInfo *shader = &info->shaders[i];
        const GirShaderReflection *reflection = &shader->reflection;
        if ((shader->stage & GIR_REFLECTION_SIZED_STAGES) == 0) {
            const GIR_BOOL is_sized =
                reflection->local_size[0] != 0 || reflection->local_size[1] != 0 ||
                reflection->local_size[2] != 0 || reflection->local_size_spec_mask != 0;
            if (is_sized) {
                return gir_reflection_fail(info, "shader %u has a local size it cannot have", i);
            }

            continue;
        }

        if (!sized ||
            gir_reflection_size_rank(shader->stage) < gir_reflection_size_rank(sized->stage)) {
            sized = shader;
        }
    }

    if (!sized) {
        return GIR_SUCCESS;
    }

    const GirShaderReflection *reflection = &sized->reflection;
    for (u32 axis = 0; axis < 3; axis++) {
        out->local_size[axis] = reflection->local_size[axis];
        out->local_size_spec_ids[axis] = reflection->local_size_spec_ids[axis];
    }

    out->local_size_spec_mask = reflection->local_size_spec_mask;

    return GIR_SUCCESS;
}

GirResult
gir_merge_reflection(Arena *arena, const GirPipelineInfo *info, GirPipelineReflection *out) {
    *out = (GirPipelineReflection){0};
    if (info->shaders_len != 0 && !info->shaders) {
        return gir_reflection_fail(info, "the shaders array is missing");
    }

    GirResult result = gir_reflection_merge_bindings(arena, info, out);
    if (result == GIR_SUCCESS) {
        result = gir_reflection_merge_push_constants(info, out);
    }

    if (result == GIR_SUCCESS) {
        result = gir_reflection_merge_vertex_input(arena, info, out);
    }

    if (result == GIR_SUCCESS) {
        result = gir_reflection_merge_local_size(info, out);
    }

    return result;
}
