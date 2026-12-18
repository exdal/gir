#include "ir/gir_access.h"

#include "test.h"

static void
test_bit_layout(void) {
    CHECK(GIR_ACCESS_EMPTY == 0);
    CHECK(GIR_ACCESS_TASK_WRITE == (GirAccess)1 << 19);
    CHECK(GIR_ACCESS_TASK_SAMPLED == (GirAccess)1 << 38);
    CHECK(GIR_ACCESS_TASK_READ == (GirAccess)1 << 39);
    CHECK(GIR_ACCESS_TASK_UNIFORM_READ == (GirAccess)1 << 40);
    CHECK(GIR_ACCESS_MESH_SAMPLED == (GirAccess)1 << 50);
    CHECK(GIR_ACCESS_MESH_READ == (GirAccess)1 << 51);
    CHECK(GIR_ACCESS_MESH_WRITE == (GirAccess)1 << 52);
    CHECK(GIR_ACCESS_MESH_UNIFORM_READ == (GirAccess)1 << 53);
    CHECK(GIR_ACCESS_MESH_ACCELERATION_STRUCTURE_READ == (GirAccess)1 << 58);
    CHECK(GIR_ACCESS_TASK_ACCELERATION_STRUCTURE_READ == (GirAccess)1 << 61);
    CHECK(GIR_ACCESS_TASK_RW == (GIR_ACCESS_TASK_READ | GIR_ACCESS_TASK_WRITE));
    CHECK(GIR_ACCESS_MESH_RW == (GIR_ACCESS_MESH_READ | GIR_ACCESS_MESH_WRITE));
}

static void
test_reads_and_writes(void) {
    const GirAccess write_bits[] = {
        GIR_ACCESS_COLOR_WRITE,
        GIR_ACCESS_DEPTH_STENCIL_WRITE,
        GIR_ACCESS_VERTEX_WRITE,
        GIR_ACCESS_TESSELLATION_CONTROL_WRITE,
        GIR_ACCESS_TESSELLATION_EVALUATION_WRITE,
        GIR_ACCESS_MESH_WRITE,
        GIR_ACCESS_TASK_WRITE,
        GIR_ACCESS_FRAGMENT_WRITE,
        GIR_ACCESS_COMPUTE_WRITE,
        GIR_ACCESS_RAY_TRACING_WRITE,
        GIR_ACCESS_COPY_WRITE,
        GIR_ACCESS_BLIT_WRITE,
        GIR_ACCESS_CLEAR,
        GIR_ACCESS_RESOLVE_WRITE,
        GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_WRITE,
        GIR_ACCESS_HOST_WRITE,
        GIR_ACCESS_MEMORY_WRITE,
    };
    GirAccess all_writes = GIR_ACCESS_EMPTY;
    for (usize i = 0; i < sizeof(write_bits) / sizeof(write_bits[0]); i++) {
        CHECK(gir_access_writes(write_bits[i]));
        CHECK(!gir_access_reads(write_bits[i]));
        all_writes |= write_bits[i];
    }

    CHECK(all_writes == GIR_ACCESS_WRITES);
    CHECK(gir_access_writes(GIR_ACCESS_TASK_WRITE));
    CHECK(gir_access_reads(GIR_ACCESS_TASK_RW) && gir_access_writes(GIR_ACCESS_TASK_RW));

    for (GirAccess access = GIR_ACCESS_EMPTY; access <= GIR_ACCESS_NONE; access++) {
        CHECK(!gir_access_reads(access));
        CHECK(!gir_access_writes(access));
    }

    CHECK(gir_access_reads(GIR_ACCESS_PRESENT));
    CHECK(gir_access_reads(GIR_ACCESS_COPY_READ | GIR_ACCESS_NONE));
}

static void
test_every_shader_stage_keeps_its_access_distinct(void) {
    const struct {
        GirShaderStage stage;
        GirAccess sampled;
        GirAccess read;
        GirAccess write;
        GirAccess uniform;
        GirAccess acceleration;
    } cases[] = {
        {GIR_SHADER_STAGE_VERTEX,
         GIR_ACCESS_VERTEX_SAMPLED,
         GIR_ACCESS_VERTEX_READ,
         GIR_ACCESS_VERTEX_WRITE,
         GIR_ACCESS_VERTEX_UNIFORM_READ,
         GIR_ACCESS_VERTEX_ACCELERATION_STRUCTURE_READ},
        {GIR_SHADER_STAGE_TESSELLATION_CONTROL,
         GIR_ACCESS_TESSELLATION_CONTROL_SAMPLED,
         GIR_ACCESS_TESSELLATION_CONTROL_READ,
         GIR_ACCESS_TESSELLATION_CONTROL_WRITE,
         GIR_ACCESS_TESSELLATION_CONTROL_UNIFORM_READ,
         GIR_ACCESS_TESSELLATION_CONTROL_ACCELERATION_STRUCTURE_READ},
        {GIR_SHADER_STAGE_TESSELLATION_EVALUATION,
         GIR_ACCESS_TESSELLATION_EVALUATION_SAMPLED,
         GIR_ACCESS_TESSELLATION_EVALUATION_READ,
         GIR_ACCESS_TESSELLATION_EVALUATION_WRITE,
         GIR_ACCESS_TESSELLATION_EVALUATION_UNIFORM_READ,
         GIR_ACCESS_TESSELLATION_EVALUATION_ACCELERATION_STRUCTURE_READ},
        {GIR_SHADER_STAGE_FRAGMENT,
         GIR_ACCESS_FRAGMENT_SAMPLED,
         GIR_ACCESS_FRAGMENT_READ,
         GIR_ACCESS_FRAGMENT_WRITE,
         GIR_ACCESS_FRAGMENT_UNIFORM_READ,
         GIR_ACCESS_FRAGMENT_ACCELERATION_STRUCTURE_READ},
        {GIR_SHADER_STAGE_COMPUTE,
         GIR_ACCESS_COMPUTE_SAMPLED,
         GIR_ACCESS_COMPUTE_READ,
         GIR_ACCESS_COMPUTE_WRITE,
         GIR_ACCESS_COMPUTE_UNIFORM_READ,
         GIR_ACCESS_COMPUTE_ACCELERATION_STRUCTURE_READ},
        {GIR_SHADER_STAGE_TASK,
         GIR_ACCESS_TASK_SAMPLED,
         GIR_ACCESS_TASK_READ,
         GIR_ACCESS_TASK_WRITE,
         GIR_ACCESS_TASK_UNIFORM_READ,
         GIR_ACCESS_TASK_ACCELERATION_STRUCTURE_READ},
        {GIR_SHADER_STAGE_MESH,
         GIR_ACCESS_MESH_SAMPLED,
         GIR_ACCESS_MESH_READ,
         GIR_ACCESS_MESH_WRITE,
         GIR_ACCESS_MESH_UNIFORM_READ,
         GIR_ACCESS_MESH_ACCELERATION_STRUCTURE_READ},
    };
    for (usize i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        CHECK(gir_access_sampled_by(cases[i].stage) == cases[i].sampled);
        CHECK(gir_access_shader_read_by(cases[i].stage) == cases[i].read);
        CHECK(gir_access_shader_write_by(cases[i].stage) == cases[i].write);
        CHECK(gir_access_uniform_by(cases[i].stage) == cases[i].uniform);
        CHECK(gir_access_acceleration_structure_read_by(cases[i].stage) == cases[i].acceleration);
        CHECK(gir_access_reads(cases[i].read));
        CHECK(!gir_access_writes(cases[i].read));
        CHECK(gir_access_writes(cases[i].write));
        CHECK(!gir_access_reads(cases[i].write));
    }
}

static void
test_stage_combinations(void) {
    const GirShaderStage graphics =
        GIR_SHADER_STAGE_VERTEX | GIR_SHADER_STAGE_TESSELLATION_CONTROL |
        GIR_SHADER_STAGE_TESSELLATION_EVALUATION | GIR_SHADER_STAGE_FRAGMENT;
    CHECK(
        gir_access_sampled_by(graphics) ==
        (GIR_ACCESS_VERTEX_SAMPLED | GIR_ACCESS_TESSELLATION_CONTROL_SAMPLED |
         GIR_ACCESS_TESSELLATION_EVALUATION_SAMPLED | GIR_ACCESS_FRAGMENT_SAMPLED)
    );
    CHECK(
        gir_access_shader_read_by(GIR_SHADER_STAGE_TASK | GIR_SHADER_STAGE_MESH) ==
        (GIR_ACCESS_TASK_READ | GIR_ACCESS_MESH_READ)
    );
    CHECK(gir_access_shader_read_by(GIR_SHADER_STAGE_MESH) == GIR_ACCESS_MESH_READ);
    CHECK(gir_access_shader_read_by(GIR_SHADER_STAGE_NONE) == GIR_ACCESS_EMPTY);
}

static void
test_ray_tracing_stages(void) {
    const GirShaderStage stages[] = {
        GIR_SHADER_STAGE_RAY_GENERATION,
        GIR_SHADER_STAGE_ANY_HIT,
        GIR_SHADER_STAGE_CLOSEST_HIT,
        GIR_SHADER_STAGE_MISS,
        GIR_SHADER_STAGE_INTERSECTION,
        GIR_SHADER_STAGE_CALLABLE,
    };
    for (usize i = 0; i < sizeof(stages) / sizeof(stages[0]); i++) {
        CHECK(gir_access_sampled_by(stages[i]) == GIR_ACCESS_RAY_TRACING_SAMPLED);
        CHECK(gir_access_shader_read_by(stages[i]) == GIR_ACCESS_RAY_TRACING_READ);
        CHECK(gir_access_shader_write_by(stages[i]) == GIR_ACCESS_RAY_TRACING_WRITE);
        CHECK(gir_access_uniform_by(stages[i]) == GIR_ACCESS_RAY_TRACING_UNIFORM_READ);
        CHECK(gir_access_acceleration_structure_read_by(stages[i]) == GIR_ACCESS_RAY_TRACING_READ);
    }
}

static void
test_uncovered_stage_waits_on_memory(void) {
    CHECK(gir_access_sampled_by(GIR_SHADER_STAGE_GEOMETRY) == GIR_ACCESS_MEMORY_READ);
    CHECK(gir_access_shader_read_by(GIR_SHADER_STAGE_GEOMETRY) == GIR_ACCESS_MEMORY_READ);
    CHECK(gir_access_shader_write_by(GIR_SHADER_STAGE_GEOMETRY) == GIR_ACCESS_MEMORY_WRITE);
    CHECK(gir_access_uniform_by(GIR_SHADER_STAGE_GEOMETRY) == GIR_ACCESS_MEMORY_READ);
    CHECK(
        gir_access_shader_read_by(GIR_SHADER_STAGE_FRAGMENT | GIR_SHADER_STAGE_GEOMETRY) ==
        (GIR_ACCESS_FRAGMENT_READ | GIR_ACCESS_MEMORY_READ)
    );
}

static void
test_descriptor_access(void) {
    const GirShaderStage stages = GIR_SHADER_STAGE_FRAGMENT | GIR_SHADER_STAGE_COMPUTE;
    CHECK(gir_descriptor_access(GIR_DESCRIPTOR_USAGE_NONE, stages) == GIR_ACCESS_NONE);
    CHECK(
        gir_descriptor_access(GIR_DESCRIPTOR_USAGE_READ, stages) ==
        gir_access_shader_read_by(stages)
    );
    CHECK(
        gir_descriptor_access(GIR_DESCRIPTOR_USAGE_READ_WRITE, stages) ==
        (gir_access_shader_read_by(stages) | gir_access_shader_write_by(stages))
    );
    CHECK(
        gir_descriptor_access(GIR_DESCRIPTOR_USAGE_SAMPLED, stages) == gir_access_sampled_by(stages)
    );
    CHECK(
        gir_descriptor_access(GIR_DESCRIPTOR_USAGE_UNIFORM, stages) == gir_access_uniform_by(stages)
    );
    CHECK(
        gir_descriptor_access(GIR_DESCRIPTOR_USAGE_ACCELERATION_STRUCTURE, stages) ==
        gir_access_acceleration_structure_read_by(stages)
    );
    CHECK(
        gir_descriptor_access(GIR_DESCRIPTOR_USAGE_INPUT_ATTACHMENT, stages) ==
        GIR_ACCESS_INPUT_ATTACHMENT_READ
    );
}

int
main(void) {
    test_bit_layout();
    test_reads_and_writes();
    test_every_shader_stage_keeps_its_access_distinct();
    test_stage_combinations();
    test_ray_tracing_stages();
    test_uncovered_stage_waits_on_memory();
    test_descriptor_access();

    return gir_test_failed;
}
