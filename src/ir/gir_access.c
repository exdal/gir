#include "ir/gir_access.h"

#include <stdio.h>

GIR_BOOL
gir_access_reads(GirAccess access) {
    return (access & ~(GIR_ACCESS_WRITES | GIR_ACCESS_NONE)) != 0;
}

GIR_BOOL
gir_access_writes(GirAccess access) {
    return (access & GIR_ACCESS_WRITES) != 0;
}

typedef struct GirStageAccess GirStageAccess;
struct GirStageAccess {
    GirShaderStage stage;
    GirAccess access;
};

static GirAccess
gir_access_by_shader_stage(
    GirShaderStage stages, GirAccess vertex, GirAccess tessellation_control,
    GirAccess tessellation_evaluation, GirAccess task, GirAccess mesh, GirAccess fragment,
    GirAccess compute, GirAccess ray_tracing, GirAccess fallback
) {
    const GirStageAccess mapped[] = {
        {GIR_SHADER_STAGE_VERTEX, vertex},
        {GIR_SHADER_STAGE_TESSELLATION_CONTROL, tessellation_control},
        {GIR_SHADER_STAGE_TESSELLATION_EVALUATION, tessellation_evaluation},
        {GIR_SHADER_STAGE_TASK, task},
        {GIR_SHADER_STAGE_MESH, mesh},
        {GIR_SHADER_STAGE_FRAGMENT, fragment},
        {GIR_SHADER_STAGE_COMPUTE, compute},
        {GIR_SHADER_STAGE_RAY_GENERATION, ray_tracing},
        {GIR_SHADER_STAGE_ANY_HIT, ray_tracing},
        {GIR_SHADER_STAGE_CLOSEST_HIT, ray_tracing},
        {GIR_SHADER_STAGE_MISS, ray_tracing},
        {GIR_SHADER_STAGE_INTERSECTION, ray_tracing},
        {GIR_SHADER_STAGE_CALLABLE, ray_tracing},
    };

    GirAccess access = GIR_ACCESS_EMPTY;
    u32 covered = GIR_SHADER_STAGE_NONE;
    for (usize i = 0; i < sizeof(mapped) / sizeof(mapped[0]); i++) {
        if ((stages & mapped[i].stage) == mapped[i].stage) {
            access |= mapped[i].access;
            covered |= mapped[i].stage;
        }
    }

    const u32 uncovered = stages & ~covered;
    if (uncovered != 0) {
        fprintf(
            stderr,
            "gir: no access covers shader stages 0x%x, memory is waited on instead\n",
            uncovered
        );
        access |= fallback;
    }

    return access;
}

GirAccess
gir_access_sampled_by(GirShaderStage stages) {
    return gir_access_by_shader_stage(
        stages,
        GIR_ACCESS_VERTEX_SAMPLED,
        GIR_ACCESS_TESSELLATION_CONTROL_SAMPLED,
        GIR_ACCESS_TESSELLATION_EVALUATION_SAMPLED,
        GIR_ACCESS_TASK_SAMPLED,
        GIR_ACCESS_MESH_SAMPLED,
        GIR_ACCESS_FRAGMENT_SAMPLED,
        GIR_ACCESS_COMPUTE_SAMPLED,
        GIR_ACCESS_RAY_TRACING_SAMPLED,
        GIR_ACCESS_MEMORY_READ
    );
}

GirAccess
gir_access_shader_read_by(GirShaderStage stages) {
    return gir_access_by_shader_stage(
        stages,
        GIR_ACCESS_VERTEX_READ,
        GIR_ACCESS_TESSELLATION_CONTROL_READ,
        GIR_ACCESS_TESSELLATION_EVALUATION_READ,
        GIR_ACCESS_TASK_READ,
        GIR_ACCESS_MESH_READ,
        GIR_ACCESS_FRAGMENT_READ,
        GIR_ACCESS_COMPUTE_READ,
        GIR_ACCESS_RAY_TRACING_READ,
        GIR_ACCESS_MEMORY_READ
    );
}

GirAccess
gir_access_shader_write_by(GirShaderStage stages) {
    return gir_access_by_shader_stage(
        stages,
        GIR_ACCESS_VERTEX_WRITE,
        GIR_ACCESS_TESSELLATION_CONTROL_WRITE,
        GIR_ACCESS_TESSELLATION_EVALUATION_WRITE,
        GIR_ACCESS_TASK_WRITE,
        GIR_ACCESS_MESH_WRITE,
        GIR_ACCESS_FRAGMENT_WRITE,
        GIR_ACCESS_COMPUTE_WRITE,
        GIR_ACCESS_RAY_TRACING_WRITE,
        GIR_ACCESS_MEMORY_WRITE
    );
}

GirAccess
gir_access_uniform_by(GirShaderStage stages) {
    return gir_access_by_shader_stage(
        stages,
        GIR_ACCESS_VERTEX_UNIFORM_READ,
        GIR_ACCESS_TESSELLATION_CONTROL_UNIFORM_READ,
        GIR_ACCESS_TESSELLATION_EVALUATION_UNIFORM_READ,
        GIR_ACCESS_TASK_UNIFORM_READ,
        GIR_ACCESS_MESH_UNIFORM_READ,
        GIR_ACCESS_FRAGMENT_UNIFORM_READ,
        GIR_ACCESS_COMPUTE_UNIFORM_READ,
        GIR_ACCESS_RAY_TRACING_UNIFORM_READ,
        GIR_ACCESS_MEMORY_READ
    );
}

GirAccess
gir_access_acceleration_structure_read_by(GirShaderStage stages) {
    return gir_access_by_shader_stage(
        stages,
        GIR_ACCESS_VERTEX_ACCELERATION_STRUCTURE_READ,
        GIR_ACCESS_TESSELLATION_CONTROL_ACCELERATION_STRUCTURE_READ,
        GIR_ACCESS_TESSELLATION_EVALUATION_ACCELERATION_STRUCTURE_READ,
        GIR_ACCESS_TASK_ACCELERATION_STRUCTURE_READ,
        GIR_ACCESS_MESH_ACCELERATION_STRUCTURE_READ,
        GIR_ACCESS_FRAGMENT_ACCELERATION_STRUCTURE_READ,
        GIR_ACCESS_COMPUTE_ACCELERATION_STRUCTURE_READ,
        GIR_ACCESS_RAY_TRACING_READ,
        GIR_ACCESS_MEMORY_READ
    );
}

GirAccess
gir_descriptor_access(GirDescriptorUsage usage, GirShaderStage stages) {
    switch (usage) {
    case GIR_DESCRIPTOR_USAGE_NONE: return GIR_ACCESS_NONE;
    case GIR_DESCRIPTOR_USAGE_READ: return gir_access_shader_read_by(stages);
    case GIR_DESCRIPTOR_USAGE_READ_WRITE:
        return gir_access_shader_read_by(stages) | gir_access_shader_write_by(stages);
    case GIR_DESCRIPTOR_USAGE_SAMPLED: return gir_access_sampled_by(stages);
    case GIR_DESCRIPTOR_USAGE_UNIFORM: return gir_access_uniform_by(stages);
    case GIR_DESCRIPTOR_USAGE_ACCELERATION_STRUCTURE:
        return gir_access_acceleration_structure_read_by(stages);
    case GIR_DESCRIPTOR_USAGE_INPUT_ATTACHMENT: return GIR_ACCESS_INPUT_ATTACHMENT_READ;
    }

    return GIR_ACCESS_NONE;
}
