#include "ir/gir_access.h"
#include "ir/gir_reflection.h"

#include "test.h"

#define ARRAY_LEN(a) ((u32)(sizeof(a) / sizeof((a)[0])))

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

static GirShaderInfo
shader(GirShaderStage stage, const GirDescriptorBinding *bindings, u32 bindings_len) {
    return (GirShaderInfo){
        .stage = stage,
        .reflection = {.bindings_len = bindings_len, .bindings = bindings},
    };
}

static GirPipelineInfo
pipeline(const GirShaderInfo *shaders, u32 shaders_len) {
    return (GirPipelineInfo){.name = "test", .shaders_len = shaders_len, .shaders = shaders};
}

static void
test_shared_binding(Arena *arena) {
    const GirDescriptorBinding vertex[] = {
        binding(0, 0, GIR_DESCRIPTOR_TYPE_UNIFORM_BUFFER, GIR_DESCRIPTOR_USAGE_UNIFORM),
    };
    // the fragment stage's own stages are wrong on purpose, the shader's stage wins
    GirDescriptorBinding fragment[] = {
        binding(0, 1, GIR_DESCRIPTOR_TYPE_SAMPLED_IMAGE, GIR_DESCRIPTOR_USAGE_SAMPLED),
        binding(0, 0, GIR_DESCRIPTOR_TYPE_UNIFORM_BUFFER, GIR_DESCRIPTOR_USAGE_UNIFORM),
    };
    fragment[1].stages = GIR_SHADER_STAGE_COMPUTE;
    const GirShaderInfo shaders[] = {
        shader(GIR_SHADER_STAGE_VERTEX, vertex, ARRAY_LEN(vertex)),
        shader(GIR_SHADER_STAGE_FRAGMENT, fragment, ARRAY_LEN(fragment)),
    };
    const GirPipelineInfo info = pipeline(shaders, ARRAY_LEN(shaders));
    GirPipelineReflection out;
    CHECK(gir_merge_reflection(arena, &info, &out) == GIR_SUCCESS);
    CHECK(out.bindings_len == 2);
    if (out.bindings_len != 2) {
        return;
    }

    const GirShaderStage both = GIR_SHADER_STAGE_VERTEX | GIR_SHADER_STAGE_FRAGMENT;
    CHECK(out.bindings[0].set == 0 && out.bindings[0].binding == 0);
    CHECK(out.bindings[0].stages == both);
    CHECK(out.bindings[0].access == gir_descriptor_access(GIR_DESCRIPTOR_USAGE_UNIFORM, both));
    CHECK(out.bindings[1].binding == 1);
    CHECK(out.bindings[1].stages == GIR_SHADER_STAGE_FRAGMENT);
    CHECK(out.bindings[1].type == GIR_DESCRIPTOR_TYPE_SAMPLED_IMAGE);
}

static void
test_read_and_write_widen(Arena *arena) {
    const GirDescriptorBinding task[] = {
        binding(1, 2, GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER, GIR_DESCRIPTOR_USAGE_READ),
    };
    const GirDescriptorBinding mesh[] = {
        binding(1, 2, GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER, GIR_DESCRIPTOR_USAGE_READ_WRITE),
    };
    const GirShaderInfo shaders[] = {
        shader(GIR_SHADER_STAGE_TASK, task, ARRAY_LEN(task)),
        shader(GIR_SHADER_STAGE_MESH, mesh, ARRAY_LEN(mesh)),
    };
    const GirPipelineInfo info = pipeline(shaders, ARRAY_LEN(shaders));
    GirPipelineReflection out;
    CHECK(gir_merge_reflection(arena, &info, &out) == GIR_SUCCESS);
    CHECK(out.bindings_len == 1);
    if (out.bindings_len == 1) {
        const GirShaderStage both = GIR_SHADER_STAGE_TASK | GIR_SHADER_STAGE_MESH;
        CHECK(out.bindings[0].usage == GIR_DESCRIPTOR_USAGE_READ_WRITE);
        CHECK(out.bindings[0].stages == both);
        CHECK(
            out.bindings[0].access == gir_descriptor_access(GIR_DESCRIPTOR_USAGE_READ_WRITE, both)
        );
    }
}

// each pair is one binding two stages declare in ways that cannot merge
static void
test_conflicts(Arena *arena) {
    const GirDescriptorBinding base =
        binding(0, 0, GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER, GIR_DESCRIPTOR_USAGE_READ);
    GirDescriptorBinding conflicts[4];
    for (u32 i = 0; i < ARRAY_LEN(conflicts); i++) {
        conflicts[i] = base;
    }

    conflicts[0].type = GIR_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    conflicts[1].count = 2;
    conflicts[2].is_variable_count = true;
    conflicts[3].usage = GIR_DESCRIPTOR_USAGE_UNIFORM;
    for (u32 i = 0; i < ARRAY_LEN(conflicts); i++) {
        const GirShaderInfo shaders[] = {
            shader(GIR_SHADER_STAGE_VERTEX, &base, 1),
            shader(GIR_SHADER_STAGE_FRAGMENT, &conflicts[i], 1),
        };
        const GirPipelineInfo info = pipeline(shaders, ARRAY_LEN(shaders));
        GirPipelineReflection out;
        CHECK(gir_merge_reflection(arena, &info, &out) == GIR_ERROR_INVALID_PIPELINE);
    }
}

static void
test_repeated_in_one_stage(Arena *arena) {
    const GirDescriptorBinding bindings[] = {
        binding(0, 3, GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER, GIR_DESCRIPTOR_USAGE_READ),
        binding(0, 3, GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER, GIR_DESCRIPTOR_USAGE_READ),
    };
    const GirShaderInfo shaders[] = {
        shader(GIR_SHADER_STAGE_COMPUTE, bindings, ARRAY_LEN(bindings)),
    };
    const GirPipelineInfo info = pipeline(shaders, ARRAY_LEN(shaders));
    GirPipelineReflection out;
    CHECK(gir_merge_reflection(arena, &info, &out) == GIR_ERROR_INVALID_PIPELINE);
}

static void
test_bindless_set_dropped(Arena *arena) {
    GirDescriptorBinding textures =
        binding(2, 0, GIR_DESCRIPTOR_TYPE_SAMPLED_IMAGE, GIR_DESCRIPTOR_USAGE_SAMPLED);
    textures.count = 1024;
    textures.is_variable_count = true;
    const GirDescriptorBinding bindings[] = {
        binding(0, 0, GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER, GIR_DESCRIPTOR_USAGE_READ_WRITE),
        textures,
        binding(2, 1, GIR_DESCRIPTOR_TYPE_SAMPLER, GIR_DESCRIPTOR_USAGE_SAMPLED),
    };
    const GirShaderInfo shaders[] = {
        shader(GIR_SHADER_STAGE_COMPUTE, bindings, ARRAY_LEN(bindings)),
    };
    GirPipelineInfo info = pipeline(shaders, ARRAY_LEN(shaders));
    info.has_bindless_set = true;
    info.bindless_set = 2;
    GirPipelineReflection out;
    CHECK(gir_merge_reflection(arena, &info, &out) == GIR_SUCCESS);
    CHECK(out.bindings_len == 1 && out.bindings[0].set == 0);

    // only bindless bindings still leave a known, empty list
    const GirShaderInfo only[] = {shader(GIR_SHADER_STAGE_COMPUTE, &textures, 1)};
    info.shaders = only;
    CHECK(gir_merge_reflection(arena, &info, &out) == GIR_SUCCESS);
    CHECK(out.bindings_len == 0 && out.bindings != GIR_NULLPTR);
}

static void
test_push_constants(Arena *arena) {
    GirShaderInfo shaders[] = {
        shader(GIR_SHADER_STAGE_VERTEX, GIR_NULLPTR, 0),
        shader(GIR_SHADER_STAGE_FRAGMENT, GIR_NULLPTR, 0),
        shader(GIR_SHADER_STAGE_GEOMETRY, GIR_NULLPTR, 0),
    };
    shaders[0].reflection.push_constant_size = 64;
    shaders[1].reflection.push_constant_offset = 16;
    shaders[1].reflection.push_constant_size = 80;
    // an offset without a block counts for nothing
    shaders[2].reflection.push_constant_offset = 256;
    const GirPipelineInfo info = pipeline(shaders, ARRAY_LEN(shaders));
    GirPipelineReflection out;
    CHECK(gir_merge_reflection(arena, &info, &out) == GIR_SUCCESS);
    CHECK(out.push_constant_size == 96);
}

static void
test_vertex_inputs_packed(Arena *arena) {
    const GirVertexInput inputs[] = {
        {.location = 2, .format = GIR_FORMAT_RG32_FLOAT},
        {.location = 0, .format = GIR_FORMAT_RGB32_FLOAT},
        {.location = 1, .format = GIR_FORMAT_RGBA8_UNORM},
        {.location = 4, .format = GIR_FORMAT_R16_UINT},
    };
    GirShaderInfo shaders[] = {
        shader(GIR_SHADER_STAGE_VERTEX, GIR_NULLPTR, 0),
        shader(GIR_SHADER_STAGE_FRAGMENT, GIR_NULLPTR, 0),
    };
    shaders[0].reflection.vertex_inputs_len = ARRAY_LEN(inputs);
    shaders[0].reflection.vertex_inputs = inputs;
    const GirPipelineInfo info = pipeline(shaders, ARRAY_LEN(shaders));
    GirPipelineReflection out;
    CHECK(gir_merge_reflection(arena, &info, &out) == GIR_SUCCESS);
    CHECK(out.vertex_bindings_len == 1 && out.vertex_attributes_len == 4);
    if (out.vertex_bindings_len != 1 || out.vertex_attributes_len != 4) {
        return;
    }

    CHECK(out.vertex_bindings[0].binding == 0);
    CHECK(out.vertex_bindings[0].stride == 26);
    CHECK(!out.vertex_bindings[0].is_per_instance);
    const u32 locations[] = {0, 1, 2, 4};
    const u32 offsets[] = {0, 12, 16, 24};
    const GirFormat formats[] = {
        GIR_FORMAT_RGB32_FLOAT,
        GIR_FORMAT_RGBA8_UNORM,
        GIR_FORMAT_RG32_FLOAT,
        GIR_FORMAT_R16_UINT,
    };
    for (u32 i = 0; i < 4; i++) {
        const GirVertexAttribute *attribute = &out.vertex_attributes[i];
        CHECK(attribute->location == locations[i]);
        CHECK(attribute->binding == 0);
        CHECK(attribute->offset == offsets[i]);
        CHECK(attribute->format == formats[i]);
    }
}

static void
test_vertex_input_errors(Arena *arena) {
    // two inputs at one location, a compressed format, and inputs on a fragment shader
    const GirVertexInput repeated[] = {
        {.location = 1, .format = GIR_FORMAT_R32_FLOAT},
        {.location = 1, .format = GIR_FORMAT_R32_FLOAT},
    };
    const GirVertexInput compressed[] = {{.location = 0, .format = GIR_FORMAT_BC1_RGBA_UNORM}};
    GirShaderInfo vertex = shader(GIR_SHADER_STAGE_VERTEX, GIR_NULLPTR, 0);
    GirPipelineInfo info = pipeline(&vertex, 1);
    GirPipelineReflection out;
    vertex.reflection.vertex_inputs_len = ARRAY_LEN(repeated);
    vertex.reflection.vertex_inputs = repeated;
    CHECK(gir_merge_reflection(arena, &info, &out) == GIR_ERROR_INVALID_PIPELINE);

    vertex.reflection.vertex_inputs_len = ARRAY_LEN(compressed);
    vertex.reflection.vertex_inputs = compressed;
    CHECK(gir_merge_reflection(arena, &info, &out) == GIR_ERROR_INVALID_PIPELINE);

    vertex.stage = GIR_SHADER_STAGE_FRAGMENT;
    vertex.reflection.vertex_inputs = repeated;
    CHECK(gir_merge_reflection(arena, &info, &out) == GIR_ERROR_INVALID_PIPELINE);
}

static void
test_explicit_vertex_layout(Arena *arena) {
    const GirVertexInput inputs[] = {
        {.location = 0, .format = GIR_FORMAT_RGB32_FLOAT},
        {.location = 1, .format = GIR_FORMAT_RG32_FLOAT},
    };
    const GirVertexBinding bindings[] = {
        {.binding = 0, .stride = 12},
        {.binding = 3, .stride = 32, .is_per_instance = true},
    };
    const GirVertexAttribute attributes[] = {
        {.location = 0, .binding = 0, .format = GIR_FORMAT_RGB32_FLOAT, .offset = 0},
        {.location = 1, .binding = 3, .format = GIR_FORMAT_RG32_FLOAT, .offset = 8},
    };
    GirShaderInfo vertex = shader(GIR_SHADER_STAGE_VERTEX, GIR_NULLPTR, 0);
    vertex.reflection.vertex_inputs_len = ARRAY_LEN(inputs);
    vertex.reflection.vertex_inputs = inputs;
    GirPipelineInfo info = pipeline(&vertex, 1);
    info.vertex_bindings_len = ARRAY_LEN(bindings);
    info.vertex_bindings = bindings;
    info.vertex_attributes_len = ARRAY_LEN(attributes);
    info.vertex_attributes = attributes;
    GirPipelineReflection out;
    CHECK(gir_merge_reflection(arena, &info, &out) == GIR_SUCCESS);
    CHECK(out.vertex_bindings_len == 2 && out.vertex_attributes_len == 2);
    if (out.vertex_bindings_len != 2 || out.vertex_attributes_len != 2) {
        return;
    }

    CHECK(out.vertex_bindings[1].binding == 3 && out.vertex_bindings[1].stride == 32);
    CHECK(out.vertex_bindings[1].is_per_instance);
    CHECK(out.vertex_attributes[1].binding == 3 && out.vertex_attributes[1].offset == 8);
}

static void
test_local_size(Arena *arena) {
    GirShaderInfo compute = shader(GIR_SHADER_STAGE_COMPUTE, GIR_NULLPTR, 0);
    compute.reflection.local_size[0] = 64;
    compute.reflection.local_size[1] = 2;
    compute.reflection.local_size[2] = 1;
    compute.reflection.local_size_spec_mask = 1u << 1;
    compute.reflection.local_size_spec_ids[1] = 7;
    GirPipelineInfo info = pipeline(&compute, 1);
    GirPipelineReflection out;
    CHECK(gir_merge_reflection(arena, &info, &out) == GIR_SUCCESS);
    CHECK(out.local_size[0] == 64 && out.local_size[1] == 2 && out.local_size[2] == 1);
    CHECK(out.local_size_spec_mask == 1u << 1);
    CHECK(out.local_size_spec_ids[1] == 7);

    // a mesh pipeline counts in task workgroups when it has a task stage
    GirShaderInfo shaders[] = {
        shader(GIR_SHADER_STAGE_MESH, GIR_NULLPTR, 0),
        shader(GIR_SHADER_STAGE_TASK, GIR_NULLPTR, 0),
        shader(GIR_SHADER_STAGE_FRAGMENT, GIR_NULLPTR, 0),
    };
    shaders[0].reflection.local_size[0] = 128;
    shaders[1].reflection.local_size[0] = 32;
    for (u32 i = 0; i < 2; i++) {
        shaders[i].reflection.local_size[1] = 1;
        shaders[i].reflection.local_size[2] = 1;
    }

    info = pipeline(shaders, ARRAY_LEN(shaders));
    CHECK(gir_merge_reflection(arena, &info, &out) == GIR_SUCCESS);
    CHECK(out.local_size[0] == 32);

    // and only those stages have one
    shaders[2].reflection.local_size[0] = 1;
    CHECK(gir_merge_reflection(arena, &info, &out) == GIR_ERROR_INVALID_PIPELINE);
}

int
main(void) {
    Arena *arena = ARENA_ALLOC();
    test_shared_binding(arena);
    test_read_and_write_widen(arena);
    test_conflicts(arena);
    test_repeated_in_one_stage(arena);
    test_bindless_set_dropped(arena);
    test_push_constants(arena);
    test_vertex_inputs_packed(arena);
    test_vertex_input_errors(arena);
    test_explicit_vertex_layout(arena);
    test_local_size(arena);
    arena_release(arena);

    return gir_test_failed;
}
