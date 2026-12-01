#include "gir/gir_access.h"

#include <stdio.h>

GIR_BOOL
gir_access_reads(GirAccess access) {
    return (access & ~(GIR_ACCESS_WRITES | GIR_ACCESS_NONE)) != 0;
}

GIR_BOOL
gir_access_writes(GirAccess access) {
    return (access & GIR_ACCESS_WRITES) != 0;
}

#define GIR_SHADER_STAGE_RAY_TRACING_ALL                                                           \
    (GIR_SHADER_STAGE_RAYGEN | GIR_SHADER_STAGE_ANY_HIT | GIR_SHADER_STAGE_CLOSEST_HIT |           \
     GIR_SHADER_STAGE_MISS | GIR_SHADER_STAGE_INTERSECTION | GIR_SHADER_STAGE_CALLABLE)

#define GIR_SHADER_STAGE_BY_STAGE_COVERED                                                          \
    (GIR_SHADER_STAGE_VERTEX | GIR_SHADER_STAGE_TESSELLATION_CONTROL |                             \
     GIR_SHADER_STAGE_TESSELLATION_EVALUATION | GIR_SHADER_STAGE_GEOMETRY |                        \
     GIR_SHADER_STAGE_FRAGMENT | GIR_SHADER_STAGE_COMPUTE | GIR_SHADER_STAGE_RAY_TRACING_ALL)

static enum GirAccess
gir_access_by_shader_stage(
    GirShaderStage stages, u64 vertex, u64 tessellation_control, u64 tessellation_evaluation,
    u64 geometry, u64 fragment, u64 compute, u64 ray_tracing, u64 fallback
) {
    enum GirAccess access = 0;
    if (stages & GIR_SHADER_STAGE_VERTEX)
        access |= vertex;
    if (stages & GIR_SHADER_STAGE_TESSELLATION_CONTROL)
        access |= tessellation_control;
    if (stages & GIR_SHADER_STAGE_TESSELLATION_EVALUATION)
        access |= tessellation_evaluation;
    if (stages & GIR_SHADER_STAGE_GEOMETRY)
        access |= geometry;
    if (stages & GIR_SHADER_STAGE_FRAGMENT)
        access |= fragment;
    if (stages & GIR_SHADER_STAGE_COMPUTE)
        access |= compute;
    if (stages & GIR_SHADER_STAGE_RAY_TRACING_ALL)
        access |= ray_tracing;
    if (stages & ~GIR_SHADER_STAGE_BY_STAGE_COVERED)
        access |= fallback;

    return access;
}

enum GirAccess
gir_access_sampled_by(GirShaderStage stages) {
    enum GirAccess access = 0;
    if (stages & GIR_SHADER_STAGE_VERTEX)
        access |= GIR_ACCESS_VERTEX_SAMPLED;
    if (stages & GIR_SHADER_STAGE_TESSELLATION_CONTROL)
        access |= GIR_ACCESS_TESSELLATION_CONTROL_SAMPLED;
    if (stages & GIR_SHADER_STAGE_TESSELLATION_EVALUATION)
        access |= GIR_ACCESS_TESSELLATION_EVALUATION_SAMPLED;
    if (stages & GIR_SHADER_STAGE_GEOMETRY)
        access |= GIR_ACCESS_GEOMETRY_SAMPLED;
    if (stages & GIR_SHADER_STAGE_FRAGMENT)
        access |= GIR_ACCESS_FRAGMENT_SAMPLED;
    if (stages & GIR_SHADER_STAGE_COMPUTE)
        access |= GIR_ACCESS_COMPUTE_SAMPLED;
    if (stages & GIR_SHADER_STAGE_RAY_TRACING_ALL)
        access |= GIR_ACCESS_RAY_TRACING_SAMPLED;

    u64 uncovered = stages & ~GIR_SHADER_STAGE_BY_STAGE_COVERED;
    if (uncovered != 0) {
        fprintf(
            stderr,
            "gir: no sampled access covers these stages, memory is waited on instead (stages: "
            "0x%llx)\n",
            (unsigned long long)uncovered
        );
        access |= GIR_ACCESS_MEMORY_READ;
    }

    return access;
}

enum GirAccess
gir_access_shader_read_by(GirShaderStage stages) {
    return gir_access_by_shader_stage(
        stages,
        GIR_ACCESS_VERTEX_READ,
        GIR_ACCESS_TESSELLATION_CONTROL_READ,
        GIR_ACCESS_TESSELLATION_EVALUATION_READ,
        GIR_ACCESS_GEOMETRY_READ,
        GIR_ACCESS_FRAGMENT_READ,
        GIR_ACCESS_COMPUTE_READ,
        GIR_ACCESS_RAY_TRACING_READ,
        GIR_ACCESS_MEMORY_READ
    );
}

enum GirAccess
gir_access_shader_write_by(GirShaderStage stages) {
    return gir_access_by_shader_stage(
        stages,
        GIR_ACCESS_VERTEX_WRITE,
        GIR_ACCESS_TESSELLATION_CONTROL_WRITE,
        GIR_ACCESS_TESSELLATION_EVALUATION_WRITE,
        GIR_ACCESS_GEOMETRY_WRITE,
        GIR_ACCESS_FRAGMENT_WRITE,
        GIR_ACCESS_COMPUTE_WRITE,
        GIR_ACCESS_RAY_TRACING_WRITE,
        GIR_ACCESS_MEMORY_WRITE
    );
}

enum GirAccess
gir_access_uniform_by(GirShaderStage stages) {
    return gir_access_by_shader_stage(
        stages,
        GIR_ACCESS_VERTEX_UNIFORM_READ,
        GIR_ACCESS_TESSELLATION_CONTROL_UNIFORM_READ,
        GIR_ACCESS_TESSELLATION_EVALUATION_UNIFORM_READ,
        GIR_ACCESS_GEOMETRY_UNIFORM_READ,
        GIR_ACCESS_FRAGMENT_UNIFORM_READ,
        GIR_ACCESS_COMPUTE_UNIFORM_READ,
        GIR_ACCESS_RAY_TRACING_UNIFORM_READ,
        GIR_ACCESS_MEMORY_READ
    );
}

enum GirAccess
gir_access_acceleration_structure_read_by(GirShaderStage stages) {
    return gir_access_by_shader_stage(
        stages,
        GIR_ACCESS_VERTEX_ACCELERATION_STRUCTURE_READ,
        GIR_ACCESS_TESSELLATION_CONTROL_ACCELERATION_STRUCTURE_READ,
        GIR_ACCESS_TESSELLATION_EVALUATION_ACCELERATION_STRUCTURE_READ,
        GIR_ACCESS_GEOMETRY_ACCELERATION_STRUCTURE_READ,
        GIR_ACCESS_FRAGMENT_ACCELERATION_STRUCTURE_READ,
        GIR_ACCESS_COMPUTE_ACCELERATION_STRUCTURE_READ,
        GIR_ACCESS_RAY_TRACING_READ,
        GIR_ACCESS_MEMORY_READ
    );
}
