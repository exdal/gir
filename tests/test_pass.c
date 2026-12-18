#include "compiler/gir_program.h"
#include "ir/gir_access.h"
#include "ir/gir_module.h"

#include "test.h"
#include <string.h>

#define FORMAT GIR_FORMAT_RGBA8_SRGB

typedef struct Declared Declared;
struct Declared {
    GirDescriptorBinding bindings[4];
    u32 bindings_len;
    GIR_BOOL has_bindless;
    u32 bindless;
};

static const GirDescriptorBinding *
declared_bindings(const void *user, GirPipelineId pipeline, u32 *len) {
    (void)pipeline;
    const Declared *declared = user;
    *len = declared->bindings_len;

    return declared->bindings;
}

static GIR_BOOL
declared_bindless_set(const void *user, GirPipelineId pipeline, u32 *set) {
    (void)pipeline;
    const Declared *declared = user;
    *set = declared->bindless;

    return declared->has_bindless;
}

static GirPipelineBindings
declared_pipelines(const Declared *declared) {
    return (GirPipelineBindings){
        .user = declared,
        .bindings = declared_bindings,
        .bindless_set = declared_bindless_set,
    };
}

static Declared
declared_one(u32 set, u32 binding, GirDescriptorType type, GirShaderStage stages, GirAccess access) {
    Declared declared = {.bindings_len = 1};
    declared.bindings[0] = (GirDescriptorBinding){
        .set = set,
        .binding = binding,
        .type = type,
        .count = 1,
        .stages = stages,
        .access = access,
    };

    return declared;
}

static Declared
declared_fragment(u32 set, u32 binding, GirDescriptorType type) {
    return declared_one(
        set,
        binding,
        type,
        GIR_SHADER_STAGE_FRAGMENT,
        gir_access_sampled_by(GIR_SHADER_STAGE_FRAGMENT)
    );
}

typedef struct ChangingBindings ChangingBindings;
struct ChangingBindings {
    GirDescriptorBinding bindings[2];
};

static const GirDescriptorBinding *
changing_bindings(const void *user, GirPipelineId pipeline, u32 *len) {
    const ChangingBindings *changing = user;
    *len = 1;

    return &changing->bindings[pipeline];
}

static GirImageInfo
untyped_info(void) {
    return (GirImageInfo){
        .extent = {64, 32, 1},
        .format = FORMAT,
        .image_type = GIR_IMAGE_TYPE_2D,
        .mip_levels = 1,
        .array_layers = 1,
        .samples = GIR_SAMPLES_1,
    };
}

static GirProgram *
compile_with(
    GirModule *module, const GirPipelineBindings *pipelines, usize roots_len,
    const GirValueId *roots
) {
    GirProgram *program = gir_module_compile(module, pipelines, roots_len, roots);
    CHECK(program != GIR_NULLPTR);

    return program;
}

static GirProgram *
compile(GirModule *module, GirValueId root) {
    return compile_with(module, GIR_NULLPTR, 1, &root);
}

static usize
count_kind(const GirModule *module, const GirProgram *program, GirIRKind kind) {
    usize count = 0;
    for (usize i = 0; i < program->instructions_len; i++) {
        count += gir_module_get(module, program->instructions[i])->kind == kind;
    }

    return count;
}

static GirValueId
nth_id(const GirModule *module, const GirProgram *program, GirIRKind kind, usize n) {
    for (usize i = 0; i < program->instructions_len; i++) {
        const GirValueId id = program->instructions[i];
        if (gir_module_get(module, id)->kind == kind && n-- == 0) {
            return id;
        }
    }

    CHECK(false);

    return GIR_INVALID_VALUE;
}

static const GirIR *
nth(const GirModule *module, const GirProgram *program, GirIRKind kind, usize n) {
    static const GirIR missing;
    const GirValueId id = nth_id(module, program, kind, n);

    return id == GIR_INVALID_VALUE ? &missing : gir_module_get(module, id);
}

static usize
position_of(const GirProgram *program, GirValueId id) {
    for (usize i = 0; i < program->instructions_len; i++) {
        if (program->instructions[i] == id) {
            return i;
        }
    }

    return ~(usize)0;
}

static u32
constant_u32(const GirModule *module, GirValueId id) {
    const GirIR *ir = gir_module_get(module, id);
    CHECK(ir->kind == GIR_IR_CONST && ir->constant.kind == GIR_CONST_U32);

    return ir->constant.u32;
}

static GirValueId
render_one(GirModule *module, GirValueId target, GirPipelineId pipeline) {
    const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COLOR_RW}};
    GirValueId end;
    gir_begin_rendering(module, attachments, 1);
    gir_bind_graphics_pipeline(module, pipeline);
    gir_draw(module, GIR_COUNT(3), GIR_COUNT(1));
    gir_end_rendering(module, &end);

    return end;
}

static void
test_rendering_pass_chain(void) {
    GirModule *module = gir_module_new();
    const GirImageInfo info = untyped_info();
    const GirValueId target = gir_transient_image(module, &info);
    const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COLOR_RW}};
    GirValueId end;
    gir_begin_rendering(module, attachments, 1);
    gir_with_name(module, "main");
    gir_bind_graphics_pipeline(module, 3);
    gir_draw(module, GIR_COUNT(3), GIR_COUNT(1));
    gir_end_rendering(module, &end);

    GirProgram *program = compile(module, end);
    const GirValueId begin = nth_id(module, program, GIR_IR_BEGIN_RENDERING, 0);
    const GirValueId bind = nth_id(module, program, GIR_IR_BIND_PIPELINE, 0);
    const GirValueId draw = nth_id(module, program, GIR_IR_DRAW, 0);
    const GirValueId close = nth_id(module, program, GIR_IR_END_RENDERING, 0);
    const GirValueId result = nth_id(module, program, GIR_IR_PASS_RESULT, 0);
    CHECK(gir_module_get(module, bind)->bind_pipeline.pass == begin);
    CHECK(gir_module_get(module, draw)->draw.pass == bind);
    CHECK(gir_module_get(module, close)->end_rendering.pass == draw);
    CHECK(gir_module_get(module, result)->pass_result.completion == close);
    CHECK(gir_module_get(module, result)->pass_result.resource == target);
    CHECK(result == end);
    CHECK(position_of(program, begin) < position_of(program, bind));
    CHECK(position_of(program, bind) < position_of(program, draw));
    CHECK(position_of(program, draw) < position_of(program, close));
    CHECK(position_of(program, close) < position_of(program, result));

    const GirBeginRendering *rendering = &gir_module_get(module, begin)->begin_rendering;
    CHECK(rendering->attachments_len == 1 && rendering->attachments[0].resource == target);
    CHECK(rendering->layer_count == 1 && rendering->view_mask == 0);
    CHECK(rendering->render_area == GIR_INVALID_VALUE && rendering->name != GIR_INVALID_VALUE);
    CHECK(
        gir_module_resolve_access(module, rendering->attachments[0].access) == GIR_ACCESS_COLOR_RW
    );

    const GirDraw *recorded = &gir_module_get(module, draw)->draw;
    CHECK(recorded->context.pipeline == 3);
    CHECK(recorded->context.state.rendering.color_formats.len == 1);
    CHECK(recorded->context.state.rendering.color_formats.data[0] == FORMAT);
    CHECK(recorded->context.state.rendering.samples == GIR_SAMPLES_1);
    CHECK(recorded->context.state.rendering.depth_format == GIR_FORMAT_UNDEFINED);
    CHECK(recorded->context.state.topology == GIR_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    CHECK(recorded->context.state.rasterization.line_width == 1.0f);
    CHECK(
        recorded->context.state.dynamic == (GIR_DYNAMIC_STATE_VIEWPORT | GIR_DYNAMIC_STATE_SCISSOR)
    );
    CHECK(recorded->context.state.blend.len == 1);
    CHECK(recorded->context.state.blend.data[0].is_blend_enabled == false);
    CHECK(recorded->context.state.blend.data[0].write_mask == GIR_COLOR_COMPONENT_ALL);
    CHECK(constant_u32(module, recorded->vertex_count) == 3);
    CHECK(constant_u32(module, recorded->instance_count) == 1);
    CHECK(constant_u32(module, recorded->first_vertex) == 0);
    CHECK(constant_u32(module, recorded->first_instance) == 0);

    gir_program_free(program);
    gir_module_free(module);
}

static void
test_compute_pass_chain(void) {
    GirModule *module = gir_module_new();
    const GirImageInfo info = untyped_info();
    const GirValueId target = gir_transient_image(module, &info);
    const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COMPUTE_WRITE}};
    GirValueId end;
    gir_begin_compute(module, attachments, 1);
    gir_bind_compute_pipeline(module, 1);
    gir_dispatch(module, GIR_COUNT(4), GIR_COUNT(2), GIR_COUNT(1));
    gir_end_compute(module, &end);

    GirProgram *program = compile(module, end);
    const GirIR *begin = nth(module, program, GIR_IR_BEGIN_COMPUTE, 0);
    const GirIR *dispatch = nth(module, program, GIR_IR_DISPATCH, 0);
    CHECK(begin->begin_compute.domain == GIR_DOMAIN_GRAPHICS);
    CHECK(begin->begin_compute.name == GIR_INVALID_VALUE);
    CHECK(dispatch->dispatch.pipeline == 1);
    CHECK(dispatch->dispatch.size.kind == GIR_DISPATCH_SIZE_GROUPS);
    CHECK(constant_u32(module, dispatch->dispatch.size.x) == 4);
    CHECK(constant_u32(module, dispatch->dispatch.size.y) == 2);
    CHECK(constant_u32(module, dispatch->dispatch.size.z) == 1);
    CHECK(dispatch->dispatch.size.resource == GIR_INVALID_VALUE);
    CHECK(dispatch->dispatch.size.scale[0] == 1.0f && dispatch->dispatch.size.scale[2] == 1.0f);
    CHECK(count_kind(module, program, GIR_IR_END_COMPUTE) == 1);
    CHECK(count_kind(module, program, GIR_IR_PASS_RESULT) == 1);

    gir_program_free(program);
    gir_module_free(module);
}

static void
test_pass_without_resources_is_kept(void) {
    GirModule *module = gir_module_new();
    const GirImageInfo info = untyped_info();
    const GirValueId target = gir_transient_image(module, &info);
    const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COMPUTE_WRITE}};
    gir_begin_compute(module, attachments, 1);
    GirValueId result;
    gir_end_compute(module, &result);

    GirProgram *program = compile(module, result);
    CHECK(count_kind(module, program, GIR_IR_END_COMPUTE) == 1);
    gir_program_free(program);
    gir_module_free(module);
}

static GirDomainFlag
compute_pass_on(GirDomainFlag domain) {
    GirModule *module = gir_module_new();
    const GirImageInfo info = untyped_info();
    const GirValueId target = gir_transient_image(module, &info);
    const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COMPUTE_WRITE}};
    GirValueId end;
    gir_begin_compute(module, attachments, 1);
    gir_with_domain(module, domain);
    gir_end_compute(module, &end);

    GirProgram *program = compile(module, end);
    const GirDomainFlag recorded =
        nth(module, program, GIR_IR_BEGIN_COMPUTE, 0)->begin_compute.domain;
    gir_program_free(program);
    gir_module_free(module);

    return recorded;
}

static void
test_pass_domain(void) {
    CHECK(compute_pass_on(GIR_DOMAIN_COMPUTE) == GIR_DOMAIN_COMPUTE);
    CHECK(compute_pass_on(GIR_DOMAIN_TRANSFER) == GIR_DOMAIN_TRANSFER);
    CHECK(compute_pass_on(GIR_DOMAIN_GRAPHICS) == GIR_DOMAIN_GRAPHICS);

    const GirDomainFlag invalid[] = {
        GIR_DOMAIN_NONE,
        GIR_DOMAIN_HOST,
        GIR_DOMAIN_PRESENT,
        GIR_DOMAIN_COMPUTE | GIR_DOMAIN_TRANSFER,
        GIR_DOMAIN_GRAPHICS | GIR_DOMAIN_COMPUTE,
    };
    for (usize i = 0; i < sizeof invalid / sizeof invalid[0]; i++) {
        CHECK(compute_pass_on(invalid[i]) == GIR_DOMAIN_GRAPHICS);
    }

    GirModule *module = gir_module_new();
    const usize before = module->instructions.len;
    gir_with_domain(module, GIR_DOMAIN_COMPUTE);
    gir_with_name(module, "nothing");
    CHECK(!module->pass.is_open && module->instructions.len == before);

    const GirImageInfo info = untyped_info();
    const GirValueId target = gir_transient_image(module, &info);
    const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COLOR_RW}};
    GirValueId end;
    gir_begin_rendering(module, attachments, 1);
    gir_with_domain(module, GIR_DOMAIN_COMPUTE);
    gir_bind_graphics_pipeline(module, 3);
    gir_draw(module, GIR_COUNT(3), GIR_COUNT(1));
    gir_end_rendering(module, &end);
    GirProgram *program = compile(module, end);
    CHECK(count_kind(module, program, GIR_IR_BEGIN_RENDERING) == 1);
    gir_program_free(program);
    gir_module_free(module);
}

static void
test_misuse_drops_operations(void) {
    GirModule *module = gir_module_new();
    gir_draw(module, GIR_COUNT(3), GIR_COUNT(1));
    gir_dispatch(module, GIR_COUNT(1), GIR_COUNT(1), GIR_COUNT(1));
    gir_bind_graphics_pipeline(module, 0);
    gir_set_primitive_topology(module, GIR_PRIMITIVE_TOPOLOGY_LINE_LIST);
    gir_push_constant_bytes(module, 0, 4, &(u32){1});
    gir_bind_index_buffer(module, 0, GIR_INDEX_TYPE_U32, 0);
    for (u32 i = 0; i < module->instructions.len; i++) {
        const GirIRKind kind = module->instructions.data[i].kind;
        CHECK(kind != GIR_IR_DRAW && kind != GIR_IR_DISPATCH && kind != GIR_IR_BIND_PIPELINE);
        CHECK(kind != GIR_IR_SET_STATE && kind != GIR_IR_BIND_INDEX_BUFFER);
    }

    const GirImageInfo info = untyped_info();
    const GirValueId target = gir_transient_image(module, &info);
    const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COLOR_RW}};
    GirValueId end;
    gir_begin_rendering(module, attachments, 1);
    gir_bind_graphics_pipeline(module, 0);
    gir_bind_compute_pipeline(module, 0);
    gir_dispatch(module, GIR_COUNT(1), GIR_COUNT(1), GIR_COUNT(1));
    gir_draw(module, GIR_COUNT(3), GIR_COUNT(1));
    gir_end_rendering(module, &end);

    GirProgram *program = compile(module, end);
    CHECK(count_kind(module, program, GIR_IR_DISPATCH) == 0);
    CHECK(count_kind(module, program, GIR_IR_BIND_PIPELINE) == 1);
    CHECK(count_kind(module, program, GIR_IR_DRAW) == 1);
    gir_program_free(program);
    gir_module_free(module);
}

static void
test_opening_over_a_pass_closes_it(void) {
    GirModule *module = gir_module_new();
    const GirImageInfo info = untyped_info();
    const GirValueId target = gir_transient_image(module, &info);
    const GirValueId buffer = gir_transient_buffer(module, &(GirBufferInfo){.size = 16});
    const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COLOR_RW}};
    gir_begin_rendering(module, attachments, 1);
    CHECK(module->pass.is_open);

    const GirValueId update = gir_update_buffer(module, buffer, 4, &(u32){1}, 0);
    CHECK(!module->pass.is_open);
    gir_draw(module, GIR_COUNT(3), GIR_COUNT(1));

    GirProgram *program = compile(module, update);
    CHECK(count_kind(module, program, GIR_IR_DRAW) == 0);
    CHECK(count_kind(module, program, GIR_IR_UPDATE_BUFFER) == 1);
    gir_program_free(program);

    gir_begin_compute(module, (GirResourceAccess[]){{buffer, GIR_ACCESS_COMPUTE_WRITE}}, 1);
    gir_begin_rendering(module, attachments, 1);
    CHECK(module->pass.is_open && module->pass.kind == GIR_PASS_KIND_RENDERING);
    GirValueId end;
    gir_end_rendering(module, &end);
    CHECK(!module->pass.is_open);
    gir_module_free(module);
}

static void
test_indexed_draw_range(void) {
    GirModule *module = gir_module_new();
    const GirImageInfo info = untyped_info();
    const GirValueId target = gir_transient_image(module, &info);
    const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COLOR_RW}};
    GirValueId end;
    gir_begin_rendering(module, attachments, 1);
    gir_bind_graphics_pipeline(module, 4);
    gir_set_primitive_topology(module, GIR_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP);
    gir_draw_indexed_range(module, GIR_COUNT(12), GIR_COUNT(2), GIR_COUNT(3), -7, GIR_COUNT(5));
    gir_end_rendering(module, &end);

    GirProgram *program = compile(module, end);
    CHECK(count_kind(module, program, GIR_IR_DRAW_INDEXED) == 1);
    const GirDrawIndexed *draw = &nth(module, program, GIR_IR_DRAW_INDEXED, 0)->draw_indexed;
    CHECK(draw->context.pipeline == 4);
    CHECK(draw->context.state.topology == GIR_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP);
    CHECK(constant_u32(module, draw->index_count) == 12);
    CHECK(constant_u32(module, draw->instance_count) == 2);
    CHECK(constant_u32(module, draw->first_index) == 3);
    CHECK(gir_module_get(module, draw->vertex_offset)->constant.i32 == -7);
    CHECK(constant_u32(module, draw->first_instance) == 5);
    gir_program_free(program);
    gir_module_free(module);
}

static void
test_state_is_kept_between_pipelines_and_reset_by_a_pass(void) {
    GirModule *module = gir_module_new();
    const GirImageInfo info = untyped_info();
    const GirValueId target = gir_transient_image(module, &info);
    const GirResourceAccess first_attachments[] = {{target, GIR_ACCESS_COLOR_RW}};
    GirValueId first;
    gir_begin_rendering(module, first_attachments, 1);
    gir_set_primitive_topology(module, GIR_PRIMITIVE_TOPOLOGY_LINE_LIST);
    gir_bind_graphics_pipeline(module, 0);
    gir_draw(module, GIR_COUNT(3), GIR_COUNT(1));
    gir_bind_graphics_pipeline(module, 1);
    gir_draw(module, GIR_COUNT(3), GIR_COUNT(1));
    gir_end_rendering(module, &first);

    const GirResourceAccess second_attachments[] = {{first, GIR_ACCESS_COLOR_RW}};
    GirValueId end;
    gir_begin_rendering(module, second_attachments, 1);
    gir_draw(module, GIR_COUNT(3), GIR_COUNT(1));
    gir_end_rendering(module, &end);

    GirProgram *program = compile(module, end);
    CHECK(count_kind(module, program, GIR_IR_DRAW) == 3);
    const GirDraw *draws[3] = {
        &nth(module, program, GIR_IR_DRAW, 0)->draw,
        &nth(module, program, GIR_IR_DRAW, 1)->draw,
        &nth(module, program, GIR_IR_DRAW, 2)->draw,
    };
    CHECK(draws[0]->context.state.topology == GIR_PRIMITIVE_TOPOLOGY_LINE_LIST);
    CHECK(draws[1]->context.state.topology == GIR_PRIMITIVE_TOPOLOGY_LINE_LIST);
    CHECK(draws[1]->context.pipeline == 1);
    CHECK(draws[2]->context.pipeline == GIR_INVALID_PIPELINE);
    CHECK(draws[2]->context.state.topology == GIR_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    gir_program_free(program);
    gir_module_free(module);
}

static void
test_viewport_values(void) {
    const GirDynamicState cases[] = {
        GIR_DYNAMIC_STATE_VIEWPORT | GIR_DYNAMIC_STATE_SCISSOR,
        GIR_DYNAMIC_STATE_NONE,
    };
    for (usize i = 0; i < 2; i++) {
        GirModule *module = gir_module_new();
        const GirImageInfo info = untyped_info();
        const GirValueId target = gir_transient_image(module, &info);
        const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COLOR_RW}};
        const GirExtent2D area = {40, 20};
        const GirRect2DSpec half = gir_rect2d_relative(0.0f, 0.0f, 0.5f, 0.5f);
        GirValueId end;
        gir_begin_rendering_area(module, attachments, 1, &area, 1, 0);
        gir_bind_graphics_pipeline(module, 0);
        gir_set_dynamic_state(module, cases[i]);
        gir_set_viewport_rect(module, 0, &half);
        gir_draw(module, GIR_COUNT(3), GIR_COUNT(1));
        const GirRect2DSpec framebuffer = gir_rect2d_framebuffer();
        gir_set_viewport_rect(module, 0, &framebuffer);
        gir_draw(module, GIR_COUNT(3), GIR_COUNT(1));
        gir_end_rendering(module, &end);

        GirProgram *program = compile(module, end);
        CHECK(count_kind(module, program, GIR_IR_DRAW) == 2);
        const GirDraw *first = &nth(module, program, GIR_IR_DRAW, 0)->draw;
        const GirDraw *second = &nth(module, program, GIR_IR_DRAW, 1)->draw;
        const GirIR *begin = nth(module, program, GIR_IR_BEGIN_RENDERING, 0);
        CHECK(begin->begin_rendering.render_area != GIR_INVALID_VALUE);
        if (cases[i] == GIR_DYNAMIC_STATE_NONE) {
            CHECK(!gir_pipeline_state_equal(&first->context.state, &second->context.state));
            CHECK(first->context.state.viewports.len == 1);
            CHECK(first->context.state.viewports.data[0].width == 20.0f);
            CHECK(first->context.state.viewports.data[0].height == 10.0f);
            CHECK(second->context.state.viewports.data[0].width == 40.0f);
            CHECK(second->context.state.viewports.data[0].height == 20.0f);
        } else {
            CHECK(gir_pipeline_state_equal(&first->context.state, &second->context.state));
            CHECK(
                gir_pipeline_state_hash(&first->context.state) ==
                gir_pipeline_state_hash(&second->context.state)
            );
            CHECK(first->context.dynamic.viewports.len == 1);
            CHECK(gir_rect2d_spec_equal(first->context.dynamic.viewports.data[0].rect, half));
            CHECK(first->context.dynamic.viewports.data[0].max_depth == 1.0f);
            CHECK(first->context.dynamic.scissors.len == 1);
        }

        gir_program_free(program);
        gir_module_free(module);
    }
}

static void
test_push_constants(void) {
    GirModule *module = gir_module_new();
    const GirImageInfo info = untyped_info();
    const GirValueId target = gir_transient_image(module, &info);
    const GirValueId block = gir_declare_bytes_var(module, "uniform", 16);
    const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COLOR_RW}};
    GirValueId first;
    gir_begin_rendering(module, attachments, 1);
    gir_draw(module, GIR_COUNT(3), GIR_COUNT(1));
    gir_push_constant_bytes(module, 0, sizeof(u32), &(u32){17});
    gir_bind_graphics_pipeline(module, 2);
    gir_draw(module, GIR_COUNT(3), GIR_COUNT(1));
    gir_end_rendering(module, &first);

    const GirResourceAccess next_attachments[] = {{first, GIR_ACCESS_COLOR_RW}};
    GirValueId end;
    gir_begin_rendering(module, next_attachments, 1);
    gir_bind_graphics_pipeline(module, 0);
    gir_push_constants_from(module, block);
    gir_draw(module, GIR_COUNT(3), GIR_COUNT(1));
    gir_push_constant_bytes(module, 0, sizeof(u32), &(u32){11});
    gir_draw(module, GIR_COUNT(3), GIR_COUNT(1));
    gir_end_rendering(module, &end);

    GirProgram *program = compile(module, end);
    CHECK(count_kind(module, program, GIR_IR_DRAW) == 4);
    const GirDraw *draws[4];
    for (usize i = 0; i < 4; i++) {
        draws[i] = &nth(module, program, GIR_IR_DRAW, i)->draw;
    }

    CHECK(draws[0]->context.dynamic.push_constants.data.len == 0);
    CHECK(draws[0]->context.dynamic.push_constants.variables.len == 0);
    CHECK(draws[1]->context.dynamic.push_constants.data.len == sizeof(u32));
    u32 pushed = 0;
    memcpy(&pushed, draws[1]->context.dynamic.push_constants.data.data, sizeof pushed);
    CHECK(pushed == 17);

    CHECK(draws[2]->context.dynamic.push_constants.variables.len == 1);
    const GirPushVariable variable = draws[2]->context.dynamic.push_constants.variables.data[0];
    CHECK(variable.offset == 0 && variable.size == 16 && variable.source == block);
    CHECK(draws[3]->context.dynamic.push_constants.variables.len == 0);
    CHECK(draws[3]->context.dynamic.push_constants.data.len == sizeof(u32));

    gir_program_free(program);
    gir_module_free(module);
}

static void
test_push_constants_from_a_wrong_variable_is_dropped(void) {
    GirModule *module = gir_module_new();
    const GirValueId extent =
        gir_declare_extent_3d_var(module, "extent", &(GirExtent3D){64, 32, 1});
    const GirImageInfo info = untyped_info();
    const GirValueId target = gir_transient_image(module, &info);
    const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COLOR_RW}};
    gir_begin_rendering(module, attachments, 1);
    gir_push_constants_from(module, extent);
    gir_push_constants_from(module, 9999);
    gir_push_constant_address(module, 0, target);
    GirValueId end;
    gir_end_rendering(module, &end);

    GirProgram *program = compile(module, end);
    CHECK(count_kind(module, program, GIR_IR_SET_STATE) == 1);
    const GirIR *state = nth(module, program, GIR_IR_SET_STATE, 0);
    CHECK(state->set_state.change.kind == GIR_STATE_PUSH_ADDRESS);
    gir_program_free(program);
    gir_module_free(module);
}

static void
test_scaled_dispatch_sizes(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = gir_transient_image(
        module,
        &(GirImageInfo){
            .extent = {65, 33, 1},
            .format = FORMAT,
            .image_type = GIR_IMAGE_TYPE_2D,
            .mip_levels = 1,
            .array_layers = 1,
            .samples = GIR_SAMPLES_1
        }
    );
    const GirValueId buffer = gir_transient_buffer(module, &(GirBufferInfo){.size = 800});
    const GirResourceAccess image_attachments[] = {{image, GIR_ACCESS_COMPUTE_WRITE}};
    const GirResourceAccess buffer_attachments[] = {{buffer, GIR_ACCESS_COMPUTE_WRITE}};
    GirValueId roots[2];
    gir_begin_compute(module, image_attachments, 1);
    gir_bind_compute_pipeline(module, 0);
    gir_dispatch_invocations_per_pixel(module, image, (f32[3]){0.5f, 2.0f, 0.25f});
    gir_end_compute(module, &roots[0]);
    gir_begin_compute(module, buffer_attachments, 1);
    gir_bind_compute_pipeline(module, 0);
    gir_dispatch_invocations_per_element(module, buffer, 20, 3.0f);
    gir_end_compute(module, &roots[1]);

    GirProgram *program = compile_with(module, GIR_NULLPTR, 2, roots);
    CHECK(count_kind(module, program, GIR_IR_DISPATCH) == 2);
    const GirDispatchSize *pixels = &nth(module, program, GIR_IR_DISPATCH, 0)->dispatch.size;
    const GirDispatchSize *elements = &nth(module, program, GIR_IR_DISPATCH, 1)->dispatch.size;
    CHECK(pixels->kind == GIR_DISPATCH_SIZE_INVOCATIONS);
    CHECK(constant_u32(module, pixels->x) == 33);
    CHECK(constant_u32(module, pixels->y) == 66);
    CHECK(constant_u32(module, pixels->z) == 1);
    CHECK(elements->kind == GIR_DISPATCH_SIZE_INVOCATIONS);
    CHECK(constant_u32(module, elements->x) == 120);
    CHECK(constant_u32(module, elements->y) == 1);
    gir_program_free(program);
    gir_module_free(module);
}

static void
test_runtime_sized_image(void) {
    GirModule *module = gir_module_new();
    const GirValueId extent =
        gir_declare_extent_3d_var(module, "extent", &(GirExtent3D){64, 32, 1});
    const GirImageInfo info = untyped_info();
    const GirValueId target = gir_transient_image_sized(module, &info, extent);
    const GirResourceAccess compute_attachments[] = {{target, GIR_ACCESS_COMPUTE_WRITE}};
    GirValueId written;
    gir_begin_compute(module, compute_attachments, 1);
    gir_bind_compute_pipeline(module, 0);
    gir_dispatch_invocations_per_pixel(module, target, (f32[3]){1.0f, 1.0f, 1.0f});
    gir_end_compute(module, &written);

    const GirResourceAccess rendering_attachments[] = {{written, GIR_ACCESS_COLOR_RW}};
    GirValueId end;
    gir_begin_rendering(module, rendering_attachments, 1);
    gir_bind_graphics_pipeline(module, 1);
    gir_set_dynamic_state(module, GIR_DYNAMIC_STATE_NONE);
    gir_draw(module, GIR_COUNT(3), GIR_COUNT(1));
    gir_end_rendering(module, &end);

    GirProgram *program = compile(module, end);
    const GirDraw *draw = &nth(module, program, GIR_IR_DRAW, 0)->draw;
    const GirDispatch *dispatch = &nth(module, program, GIR_IR_DISPATCH, 0)->dispatch;
    CHECK(draw->context.state.rendering.color_formats.len == 1);
    CHECK(draw->context.state.rendering.color_formats.data[0] == FORMAT);
    CHECK(
        (draw->context.state.dynamic & (GIR_DYNAMIC_STATE_VIEWPORT | GIR_DYNAMIC_STATE_SCISSOR)) ==
        (GIR_DYNAMIC_STATE_VIEWPORT | GIR_DYNAMIC_STATE_SCISSOR)
    );
    CHECK(dispatch->size.kind == GIR_DISPATCH_SIZE_INVOCATIONS_PER_PIXEL);
    CHECK(dispatch->size.resource == target);
    gir_program_free(program);
    gir_module_free(module);
}

static void
test_indirect_draws(void) {
    for (u32 is_indexed = 0; is_indexed <= 1; is_indexed++) {
        GirModule *module = gir_module_new();
        const GirImageInfo info = untyped_info();
        const GirValueId target = gir_transient_image(module, &info);
        const GirValueId commands = gir_transient_buffer(module, &(GirBufferInfo){.size = 256});
        const GirValueId counts = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});
        const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COLOR_RW}};
        GirValueId end;
        gir_begin_rendering(module, attachments, 1);
        gir_bind_graphics_pipeline(module, 3);
        if (is_indexed) {
            gir_draw_indexed_indirect_count(module, commands, 32, counts, 4, GIR_COUNT(8), 20);
        } else {
            gir_draw_indirect_count(module, commands, 32, counts, 4, GIR_COUNT(8), 16);
        }

        gir_draw_indirect(module, commands, GIR_COUNT(1), 0, GIR_DRAW_INDIRECT_STRIDE);
        gir_end_rendering(module, &end);

        GirProgram *program = compile(module, end);
        CHECK(count_kind(module, program, GIR_IR_DRAW_INDIRECT) == 2);
        const GirIR *counted_ir = nth(module, program, GIR_IR_DRAW_INDIRECT, 0);
        const GirDrawIndirect *counted = &counted_ir->draw_indirect;
        CHECK(counted->context.pipeline == 3);
        CHECK(counted->is_indexed == (GIR_BOOL)is_indexed);
        CHECK(counted->buffer == commands && counted->offset == 32);
        CHECK(counted->stride == (is_indexed ? 20u : 16u));
        CHECK(counted->count.fixed == GIR_INVALID_VALUE);
        CHECK(counted->count.buffer == counts && counted->count.offset == 4);
        CHECK(constant_u32(module, counted->count.max) == 8);

        const GirIR *fixed_ir = nth(module, program, GIR_IR_DRAW_INDIRECT, 1);
        const GirDrawIndirect *fixed = &fixed_ir->draw_indirect;
        CHECK(constant_u32(module, fixed->count.fixed) == 1);
        CHECK(fixed->count.buffer == GIR_INVALID_VALUE && fixed->count.max == GIR_INVALID_VALUE);

        GirResourceEffect effect;
        u32 cursor = 0;
        CHECK(gir_ir_next_resource_effect(counted_ir, &cursor, &effect));
        CHECK(effect.resource == commands && effect.access == GIR_ACCESS_INDIRECT_READ);
        CHECK(gir_ir_next_resource_effect(counted_ir, &cursor, &effect));
        CHECK(effect.resource == counts && effect.access == GIR_ACCESS_INDIRECT_READ);
        CHECK(!gir_ir_next_resource_effect(counted_ir, &cursor, &effect));
        cursor = 0;
        CHECK(gir_ir_next_resource_effect(fixed_ir, &cursor, &effect));
        CHECK(!gir_ir_next_resource_effect(fixed_ir, &cursor, &effect));

        gir_program_free(program);
        gir_module_free(module);
    }
}

static void
test_indirect_with_wrong_resource_is_dropped(void) {
    GirModule *module = gir_module_new();
    const GirImageInfo info = untyped_info();
    const GirValueId target = gir_transient_image(module, &info);
    const GirValueId buffer = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COLOR_RW}};
    GirValueId end;
    gir_begin_rendering(module, attachments, 1);
    gir_draw_indirect(module, target, GIR_COUNT(1), 0, 16);
    gir_draw_indexed_indirect(module, target, GIR_COUNT(1), 0, 20);
    gir_draw_indirect_count(module, buffer, 0, target, 0, GIR_COUNT(1), 16);
    gir_draw_mesh_tasks_indirect(module, target, GIR_COUNT(1), 0, 12);
    gir_draw_mesh_tasks_indirect_count(module, buffer, 0, target, 0, GIR_COUNT(1), 12);
    gir_end_rendering(module, &end);

    GirProgram *program = compile(module, end);
    CHECK(count_kind(module, program, GIR_IR_DRAW_INDIRECT) == 0);
    CHECK(count_kind(module, program, GIR_IR_DRAW_MESH_TASKS_INDIRECT) == 0);
    gir_program_free(program);
    gir_module_free(module);
}

static void
test_mesh_task_draws(void) {
    GirModule *module = gir_module_new();
    const GirImageInfo info = untyped_info();
    const GirValueId target = gir_transient_image(module, &info);
    const GirValueId buffer = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirValueId counts = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COLOR_RW}};
    GirValueId end;
    gir_begin_rendering(module, attachments, 1);
    gir_bind_graphics_pipeline(module, 5);
    gir_draw_mesh_tasks(module, GIR_COUNT(4), GIR_COUNT(2), GIR_COUNT(1));
    gir_draw_mesh_tasks_indirect(
        module,
        buffer,
        GIR_COUNT(2),
        8,
        GIR_DRAW_MESH_TASKS_INDIRECT_STRIDE
    );
    gir_draw_mesh_tasks_indirect_count(module, buffer, 0, counts, 16, GIR_COUNT(3), 12);
    gir_end_rendering(module, &end);

    GirProgram *program = compile(module, end);
    const GirDrawMeshTasks *direct =
        &nth(module, program, GIR_IR_DRAW_MESH_TASKS, 0)->draw_mesh_tasks;
    CHECK(direct->context.pipeline == 5);
    CHECK(constant_u32(module, direct->x) == 4);
    CHECK(constant_u32(module, direct->y) == 2);
    CHECK(constant_u32(module, direct->z) == 1);

    CHECK(count_kind(module, program, GIR_IR_DRAW_MESH_TASKS_INDIRECT) == 2);
    const GirDrawMeshTasksIndirect *fixed =
        &nth(module, program, GIR_IR_DRAW_MESH_TASKS_INDIRECT, 0)->draw_mesh_tasks_indirect;
    CHECK(fixed->buffer == buffer && fixed->offset == 8 && fixed->stride == 12);
    CHECK(constant_u32(module, fixed->count.fixed) == 2);
    const GirDrawMeshTasksIndirect *counted =
        &nth(module, program, GIR_IR_DRAW_MESH_TASKS_INDIRECT, 1)->draw_mesh_tasks_indirect;
    CHECK(counted->count.buffer == counts && counted->count.offset == 16);
    CHECK(constant_u32(module, counted->count.max) == 3);
    gir_program_free(program);
    gir_module_free(module);
}

static void
test_specialization(void) {
    GirModule *module = gir_module_new();
    const GirValueId target = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COMPUTE_WRITE}};
    const GirSpecValue eight = {.kind = GIR_SPEC_VALUE_U32, .u32 = 8};
    const GirSpecValue sixteen = {.kind = GIR_SPEC_VALUE_U32, .u32 = 16};
    GirValueId end;
    gir_begin_compute(module, attachments, 1);
    gir_specialize(module, 3, &eight);
    gir_bind_compute_pipeline(module, 0);
    gir_dispatch(module, GIR_COUNT(1), GIR_COUNT(1), GIR_COUNT(1));
    gir_specialize(module, 3, &sixteen);
    gir_dispatch(module, GIR_COUNT(1), GIR_COUNT(1), GIR_COUNT(1));
    gir_end_compute(module, &end);

    GirProgram *program = compile(module, end);
    CHECK(count_kind(module, program, GIR_IR_DISPATCH) == 2);
    const GirDispatch *first = &nth(module, program, GIR_IR_DISPATCH, 0)->dispatch;
    const GirDispatch *second = &nth(module, program, GIR_IR_DISPATCH, 1)->dispatch;
    GirSpecValue value;
    CHECK(gir_specialization_get(&first->specialization, 3, &value) && value.u32 == 8);
    CHECK(gir_specialization_get(&second->specialization, 3, &value) && value.u32 == 16);
    CHECK(!gir_specialization_get(&second->specialization, 4, &value));
    CHECK(!gir_specialization_equal(&first->specialization, &second->specialization));
    gir_program_free(program);
    gir_module_free(module);
}

static void
test_dispatch_indirect(void) {
    GirModule *module = gir_module_new();
    const GirValueId commands = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirValueId target = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COMPUTE_WRITE}};
    GirValueId end;
    gir_begin_compute(module, attachments, 1);
    gir_bind_compute_pipeline(module, 0);
    gir_dispatch_indirect(module, commands, 0);
    gir_dispatch_indirect(module, commands, 16);
    gir_end_compute(module, &end);

    GirProgram *program = compile(module, end);
    CHECK(count_kind(module, program, GIR_IR_DISPATCH) == 2);
    const GirIR *second = nth(module, program, GIR_IR_DISPATCH, 1);
    CHECK(second->dispatch.size.kind == GIR_DISPATCH_SIZE_INDIRECT);
    CHECK(second->dispatch.size.resource == commands && second->dispatch.size.offset == 16);
    CHECK(gir_ir_side_effects(second) & GIR_SIDE_EFFECT_SYNC);
    GirResourceEffect effect;
    u32 cursor = 0;
    CHECK(gir_ir_next_resource_effect(second, &cursor, &effect));
    CHECK(effect.resource == commands && effect.access == GIR_ACCESS_INDIRECT_READ);
    gir_program_free(program);
    gir_module_free(module);
}

static void
test_attachments_merge_and_arrays(void) {
    GirModule *module = gir_module_new();
    const GirImageInfo info = untyped_info();
    const GirValueId color = gir_transient_image(module, &info);
    const GirValueId sampled = gir_transient_image(module, &info);
    const GirResourceAccess merged[] = {
        {color, GIR_ACCESS_COLOR_RW},
        {color, GIR_ACCESS_FRAGMENT_READ},
        {sampled, GIR_ACCESS_FRAGMENT_SAMPLED},
    };
    GirValueId results[3];
    gir_begin_rendering(module, merged, 3);
    gir_bind_graphics_pipeline(module, 0);
    gir_draw(module, GIR_COUNT(3), GIR_COUNT(1));
    gir_end_rendering(module, results);

    GirProgram *program = compile_with(module, GIR_NULLPTR, 3, results);
    const GirIR *begin = nth(module, program, GIR_IR_BEGIN_RENDERING, 0);
    const GirDraw *draw = &nth(module, program, GIR_IR_DRAW, 0)->draw;
    CHECK(begin->begin_rendering.attachments_len == 2);
    CHECK(
        gir_module_resolve_access(module, begin->begin_rendering.attachments[0].access) ==
        (GIR_ACCESS_COLOR_RW | GIR_ACCESS_FRAGMENT_READ)
    );
    CHECK(draw->context.state.rendering.color_formats.len == 1);
    CHECK(count_kind(module, program, GIR_IR_PASS_RESULT) == 3);
    CHECK(gir_module_get(module, results[1])->pass_result.resource == color);
    gir_program_free(program);

    GirModule *arrays = gir_module_new();
    const GirValueId target = gir_transient_image(arrays, &info);
    const GirValueId first = gir_transient_image(arrays, &info);
    const GirValueId second = gir_transient_image(arrays, &info);
    const GirValueId type = gir_module_lower_type(
        arrays,
        (GirType){.kind = GIR_TYPE_KIND_IMAGE, .format = FORMAT, .samples = GIR_SAMPLES_1}
    );
    const GirValueId elements[] = {first, second};
    const GirValueId images = gir_module_lower_array(arrays, type, 2, elements);
    const GirResourceAccess attachments[] = {
        {target, GIR_ACCESS_COLOR_RW},
        {images, GIR_ACCESS_FRAGMENT_READ},
    };
    GirValueId end[2];
    gir_begin_rendering(arrays, attachments, 2);
    gir_bind_graphics_pipeline(arrays, 0);
    gir_draw(arrays, GIR_COUNT(3), GIR_COUNT(1));
    gir_end_rendering(arrays, end);

    program = compile_with(arrays, GIR_NULLPTR, 2, end);
    const GirIR *rendering = nth(arrays, program, GIR_IR_BEGIN_RENDERING, 0);
    CHECK(rendering->begin_rendering.attachments_len == 2);
    CHECK(rendering->begin_rendering.attachments[1].resource == images);
    CHECK(
        gir_module_resolve_access(arrays, rendering->begin_rendering.attachments[1].access) ==
        GIR_ACCESS_FRAGMENT_READ
    );
    gir_program_free(program);
    gir_module_free(arrays);

    GirModule *colors = gir_module_new();
    const GirValueId left = gir_transient_image(colors, &info);
    const GirValueId right = gir_transient_image(colors, &info);
    const GirValueId color_type = gir_module_lower_type(
        colors,
        (GirType){.kind = GIR_TYPE_KIND_IMAGE, .format = FORMAT, .samples = GIR_SAMPLES_1}
    );
    const GirValueId pair[] = {left, right};
    const GirValueId targets = gir_module_lower_array(colors, color_type, 2, pair);
    const GirResourceAccess color_attachments[] = {{targets, GIR_ACCESS_COLOR_RW}};
    GirValueId color_end;
    gir_begin_rendering(colors, color_attachments, 1);
    gir_draw(colors, GIR_COUNT(3), GIR_COUNT(1));
    gir_end_rendering(colors, &color_end);
    program = compile(colors, color_end);
    const GirDraw *both = &nth(colors, program, GIR_IR_DRAW, 0)->draw;
    CHECK(both->context.state.rendering.color_formats.len == 2);
    CHECK(both->context.state.blend.len == 2);
    gir_program_free(program);
    gir_module_free(colors);
    gir_module_free(module);
}

static void
test_depth_attachment(void) {
    GirModule *module = gir_module_new();
    GirImageInfo depth_info = untyped_info();
    depth_info.format = GIR_FORMAT_D32_FLOAT;
    const GirImageInfo color_info = untyped_info();
    const GirValueId color = gir_transient_image(module, &color_info);
    const GirValueId depth = gir_transient_image(module, &depth_info);
    const GirResourceAccess attachments[] = {
        {color, GIR_ACCESS_COLOR_RW},
        {depth, GIR_ACCESS_DEPTH_STENCIL_RW},
    };
    GirValueId end[2];
    gir_begin_rendering(module, attachments, 2);
    gir_bind_graphics_pipeline(module, 0);
    gir_set_depth(
        module,
        &(
            GirDepthState
        ){.is_test_enabled = true, .is_write_enabled = true, .compare_op = GIR_COMPARE_OP_LESS}
    );
    gir_draw(module, GIR_COUNT(3), GIR_COUNT(1));
    gir_end_rendering(module, end);

    GirProgram *program = compile_with(module, GIR_NULLPTR, 2, end);
    const GirDraw *draw = &nth(module, program, GIR_IR_DRAW, 0)->draw;
    CHECK(draw->context.state.rendering.depth_format == GIR_FORMAT_D32_FLOAT);
    CHECK(draw->context.state.rendering.stencil_format == GIR_FORMAT_UNDEFINED);
    CHECK(draw->context.state.rendering.color_formats.len == 1);
    CHECK(draw->context.state.depth.is_test_enabled && draw->context.state.depth.is_write_enabled);
    CHECK(draw->context.state.depth.compare_op == GIR_COMPARE_OP_LESS);
    gir_program_free(program);
    gir_module_free(module);

    module = gir_module_new();
    const GirValueId only_color = gir_transient_image(module, &color_info);
    const GirResourceAccess color_only[] = {{only_color, GIR_ACCESS_COLOR_RW}};
    GirValueId only_end;
    gir_begin_rendering(module, color_only, 1);
    gir_bind_graphics_pipeline(module, 0);
    gir_set_depth(module, &(GirDepthState){.is_test_enabled = true, .is_write_enabled = true});
    gir_draw(module, GIR_COUNT(3), GIR_COUNT(1));
    gir_end_rendering(module, &only_end);
    program = compile(module, only_end);
    const GirDraw *without_depth = &nth(module, program, GIR_IR_DRAW, 0)->draw;
    CHECK(
        !without_depth->context.state.depth.is_test_enabled &&
        !without_depth->context.state.depth.is_write_enabled
    );
    gir_program_free(program);
    gir_module_free(module);
}

static void
test_state_setters(void) {
    GirModule *module = gir_module_new();
    const GirImageInfo info = untyped_info();
    const GirValueId first = gir_transient_image(module, &info);
    const GirValueId second = gir_transient_image(module, &info);
    const GirResourceAccess attachments[] = {
        {first, GIR_ACCESS_COLOR_RW},
        {second, GIR_ACCESS_COLOR_RW},
    };
    GirValueId end[2];
    gir_begin_rendering(module, attachments, 2);
    gir_bind_graphics_pipeline(module, 0);
    gir_set_color_blend_preset(module, 1, GIR_BLEND_PRESET_ALPHA_BLEND);
    gir_set_patch_control_points(module, 4);
    gir_set_rasterization(module, &(GirRasterizationState){.cull_mode = GIR_CULL_MODE_BACK});
    const GirRect2DSpec framebuffer = gir_rect2d_framebuffer();
    gir_set_scissor(module, 0, &framebuffer);
    gir_draw(module, GIR_COUNT(3), GIR_COUNT(1));
    gir_broadcast_color_blend_preset(module, GIR_BLEND_PRESET_ADDITIVE);
    gir_draw(module, GIR_COUNT(3), GIR_COUNT(1));
    gir_end_rendering(module, end);

    GirProgram *program = compile_with(module, GIR_NULLPTR, 2, end);
    const GirDraw *early = &nth(module, program, GIR_IR_DRAW, 0)->draw;
    const GirDraw *late = &nth(module, program, GIR_IR_DRAW, 1)->draw;
    const GirColorBlendState alpha = gir_blend_preset(GIR_BLEND_PRESET_ALPHA_BLEND);
    const GirColorBlendState additive = gir_blend_preset(GIR_BLEND_PRESET_ADDITIVE);
    CHECK(early->context.state.blend.len == 2);
    CHECK(!early->context.state.blend.data[0].is_blend_enabled);
    CHECK(early->context.state.blend.data[1].is_blend_enabled == alpha.is_blend_enabled);
    CHECK(early->context.state.blend.data[1].src_color_factor == alpha.src_color_factor);
    CHECK(early->context.state.blend.data[1].dst_color_factor == alpha.dst_color_factor);
    CHECK(late->context.state.blend.data[0].dst_color_factor == additive.dst_color_factor);
    CHECK(late->context.state.blend.data[1].dst_color_factor == additive.dst_color_factor);
    CHECK(early->context.state.patch_control_points == 4);
    CHECK(early->context.state.rasterization.cull_mode == GIR_CULL_MODE_BACK);
    CHECK(early->context.state.rasterization.line_width == 1.0f);
    gir_program_free(program);
    gir_module_free(module);
}

static void
test_vertex_and_index_buffers(void) {
    GirModule *module = gir_module_new();
    const GirImageInfo info = untyped_info();
    const GirValueId target = gir_transient_image(module, &info);
    const GirValueId vertices = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirValueId uvs = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirValueId indices = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COLOR_RW}};
    const GirValueId buffers[] = {vertices, uvs};
    const u64 offsets[] = {0, 16};
    GirValueId end;
    gir_begin_rendering(module, attachments, 1);
    gir_bind_graphics_pipeline(module, 0);
    gir_bind_vertex_buffers(module, 1, 2, buffers, offsets);
    gir_bind_vertex_buffer(module, 0, vertices, 8);
    gir_bind_index_buffer(module, indices, GIR_INDEX_TYPE_U16, 4);
    gir_draw_indexed(module, GIR_COUNT(6), GIR_COUNT(1));
    gir_end_rendering(module, &end);

    GirProgram *program = compile(module, end);
    CHECK(count_kind(module, program, GIR_IR_BIND_VERTEX_BUFFERS) == 2);
    const GirIR *vertex_ir = nth(module, program, GIR_IR_BIND_VERTEX_BUFFERS, 0);
    const GirBindVertexBuffers *bound = &vertex_ir->bind_vertex_buffers;
    CHECK(bound->first_binding == 1);
    CHECK(gir_module_get(module, bound->buffers)->array.elements_len == 2);
    CHECK(gir_module_get(module, bound->offsets)->array.elements_len == 2);
    CHECK(gir_module_get(module, bound->buffers)->array.elements[1] == uvs);

    const GirResourceEffect expected_vertex = {
        bound->buffers,
        GIR_ACCESS_ATTRIBUTE_READ,
        GIR_INVALID_VALUE
    };
    GirResourceEffect effect;
    u32 cursor = 0;
    CHECK(gir_ir_next_resource_effect(vertex_ir, &cursor, &effect));
    CHECK(effect.resource == expected_vertex.resource && effect.access == expected_vertex.access);
    CHECK(!gir_ir_next_resource_effect(vertex_ir, &cursor, &effect));

    const GirIR *index_ir = nth(module, program, GIR_IR_BIND_INDEX_BUFFER, 0);
    CHECK(index_ir->bind_index_buffer.buffer == indices);
    CHECK(index_ir->bind_index_buffer.index_type == GIR_INDEX_TYPE_U16);
    CHECK(index_ir->bind_index_buffer.offset == 4);
    cursor = 0;
    CHECK(gir_ir_next_resource_effect(index_ir, &cursor, &effect));
    CHECK(effect.resource == indices && effect.access == GIR_ACCESS_INDEX_READ);
    gir_program_free(program);
    gir_module_free(module);
}

static void
test_descriptor_writes_are_recorded(void) {
    GirModule *module = gir_module_new();
    const GirImageInfo info = untyped_info();
    const GirValueId target = gir_transient_image(module, &info);
    const GirValueId image = gir_transient_image(module, &info);
    const GirValueId buffer = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirExternalSampler sampler = {.handle = 7};
    const GirExternalBufferView view = {.handle = 9};
    const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COLOR_RW}};
    gir_begin_rendering(module, attachments, 1);
    gir_bind_graphics_pipeline(module, 0);
    gir_bind_image(module, 0, 0, image);
    gir_bind_texture(module, 0, 1, image, &sampler);
    gir_bind_sampler(module, 0, 2, &sampler);
    gir_bind_buffer(module, 1, 0, buffer);
    gir_bind_buffer_range(module, 1, 1, buffer, 16, 32);
    gir_bind_texel_buffer(module, 1, 2, buffer, &view);
    gir_bind_image_format(module, 2, 0, image, GIR_FORMAT_RGBA8_UNORM);
    gir_bind_image(module, 2, 1, buffer);
    gir_bind_buffer(module, 2, 2, image);
    GirValueId end;
    gir_end_rendering(module, &end);

    u32 writes[16];
    u32 writes_len = 0;
    for (u32 i = 0; i < module->instructions.len; i++) {
        if (module->instructions.data[i].kind == GIR_IR_WRITE_DESCRIPTOR) {
            writes[writes_len++] = i;
        }
    }

    CHECK(writes_len == 7);
    const GirIR *ir[7];
    for (u32 i = 0; i < 7; i++) {
        ir[i] = gir_module_get(module, writes[i]);
    }

    CHECK(ir[0]->write_descriptor.descriptor.kind == GIR_DESCRIPTOR_KIND_IMAGE);
    CHECK(ir[0]->write_descriptor.descriptor.image == image);
    CHECK(ir[0]->write_descriptor.descriptor.buffer == GIR_INVALID_VALUE);
    CHECK(ir[0]->write_descriptor.descriptor.range == GIR_WHOLE_SIZE);
    CHECK(gir_module_resolve_access(module, ir[0]->write_descriptor.access) == GIR_ACCESS_NONE);
    CHECK(ir[1]->write_descriptor.descriptor.kind == GIR_DESCRIPTOR_KIND_COMBINED_IMAGE_SAMPLER);
    CHECK(ir[1]->write_descriptor.descriptor.sampler.handle == 7);
    CHECK(ir[2]->write_descriptor.descriptor.kind == GIR_DESCRIPTOR_KIND_SAMPLER);
    CHECK(ir[2]->write_descriptor.descriptor.image == GIR_INVALID_VALUE);
    CHECK(ir[3]->write_descriptor.descriptor.kind == GIR_DESCRIPTOR_KIND_BUFFER);
    CHECK(ir[3]->write_descriptor.descriptor.offset == 0);
    CHECK(ir[3]->write_descriptor.descriptor.range == GIR_WHOLE_SIZE);
    CHECK(
        ir[4]->write_descriptor.descriptor.offset == 16 &&
        ir[4]->write_descriptor.descriptor.range == 32
    );
    CHECK(ir[5]->write_descriptor.descriptor.kind == GIR_DESCRIPTOR_KIND_TEXEL_BUFFER);
    CHECK(ir[5]->write_descriptor.descriptor.view.handle == 9);
    CHECK(ir[6]->write_descriptor.descriptor.kind == GIR_DESCRIPTOR_KIND_IMAGE);
    CHECK(gir_module_get(module, ir[6]->write_descriptor.descriptor.image)->kind == GIR_IR_VIEW);
    CHECK(ir[6]->write_descriptor.set == 2 && ir[6]->write_descriptor.binding == 0);

    GirResourceEffect effect;
    u32 cursor = 0;
    CHECK(gir_ir_next_resource_effect(ir[1], &cursor, &effect));
    CHECK(effect.resource == image && effect.access == GIR_ACCESS_EMPTY);
    CHECK(effect.access_operand == ir[1]->write_descriptor.access);
    CHECK(!gir_ir_next_resource_effect(ir[1], &cursor, &effect));
    cursor = 0;
    CHECK(!gir_ir_next_resource_effect(ir[2], &cursor, &effect));
    gir_module_free(module);
}

static GirValueId
descriptor_scene_end(GirModule *module, GirValueId image_or_buffer, GIR_BOOL is_buffer_binding) {
    const GirImageInfo info = untyped_info();
    const GirValueId target = gir_transient_image(module, &info);
    const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COLOR_RW}};
    GirValueId end;
    gir_begin_rendering(module, attachments, 1);
    gir_bind_graphics_pipeline(module, 0);
    if (is_buffer_binding) {
        gir_bind_buffer(module, 0, 0, image_or_buffer);
    } else {
        gir_bind_image(module, 0, 0, image_or_buffer);
    }

    gir_draw(module, GIR_COUNT(3), GIR_COUNT(1));
    gir_end_rendering(module, &end);

    return end;
}

static void
test_descriptor_kinds_must_match_the_reflected_type(void) {
    const struct {
        GirDescriptorType type;
        GIR_BOOL is_compatible;
    } cases[] = {
        {GIR_DESCRIPTOR_TYPE_SAMPLED_IMAGE, true},
        {GIR_DESCRIPTOR_TYPE_STORAGE_IMAGE, true},
        {GIR_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, true},
        {GIR_DESCRIPTOR_TYPE_UNIFORM_BUFFER, false},
        {GIR_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, false},
    };
    for (usize i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        GirModule *module = gir_module_new();
        const GirImageInfo info = untyped_info();
        const GirValueId image = gir_transient_image(module, &info);
        const GirValueId end = descriptor_scene_end(module, image, false);
        const GirAccess access = cases[i].type == GIR_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                     ? GIR_ACCESS_FRAGMENT_RW
                                 : cases[i].type == GIR_DESCRIPTOR_TYPE_INPUT_ATTACHMENT
                                     ? GIR_ACCESS_INPUT_ATTACHMENT_READ
                                     : GIR_ACCESS_FRAGMENT_SAMPLED;
        const Declared declared =
            declared_one(0, 0, cases[i].type, GIR_SHADER_STAGE_FRAGMENT, access);
        const GirPipelineBindings pipelines = declared_pipelines(&declared);
        GirProgram *program = gir_module_compile(module, &pipelines, 1, &end);
        CHECK((program != GIR_NULLPTR) == cases[i].is_compatible);
        if (program) {
            const GirValueId write = nth_id(module, program, GIR_IR_WRITE_DESCRIPTOR, 0);
            GirAccess resolved;
            GirDescriptorType type;
            CHECK(gir_program_write_access(program, write, &resolved) && resolved == access);
            CHECK(gir_program_write_type(program, write, &type) && type == cases[i].type);
            gir_program_free(program);
        }

        gir_module_free(module);
    }
}

static void
test_descriptors_must_name_the_correct_resource_kind(void) {
    for (u32 is_image_binding = 0; is_image_binding <= 1; is_image_binding++) {
        GirModule *module = gir_module_new();
        const GirImageInfo info = untyped_info();
        const GirValueId wrong = is_image_binding
                                     ? gir_transient_buffer(module, &(GirBufferInfo){.size = 64})
                                     : gir_transient_image(module, &info);
        const GirValueId end = descriptor_scene_end(module, wrong, !is_image_binding);
        const Declared declared = declared_one(
            0,
            0,
            is_image_binding ? GIR_DESCRIPTOR_TYPE_SAMPLED_IMAGE
                             : GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            GIR_SHADER_STAGE_FRAGMENT,
            GIR_ACCESS_FRAGMENT_READ
        );
        const GirPipelineBindings pipelines = declared_pipelines(&declared);
        CHECK(gir_module_compile(module, &pipelines, 1, &end) == GIR_NULLPTR);
        gir_module_free(module);
    }
}

static void
test_descriptor_naming_the_wrong_resource_fails_analysis(void) {
    GirModule *module = gir_module_new();
    const GirImageInfo info = untyped_info();
    const GirValueId target = gir_transient_image(module, &info);
    const GirValueId buffer = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COLOR_RW}};
    gir_begin_rendering(module, attachments, 1);
    gir_bind_graphics_pipeline(module, 0);
    const GirValueId none = gir_module_lower_access(module, GIR_ACCESS_NONE);
    GirDescriptor descriptor = {
        .kind = GIR_DESCRIPTOR_KIND_IMAGE,
        .image = buffer,
        .buffer = GIR_INVALID_VALUE,
        .range = GIR_WHOLE_SIZE,
    };
    module->pass.tip = gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_WRITE_DESCRIPTOR,
            .write_descriptor = {
                .pass = module->pass.tip,
                .set = 0,
                .binding = 0,
                .descriptor = descriptor,
                .access = none,
            },
        }
    );
    GirValueId end;
    gir_draw(module, GIR_COUNT(3), GIR_COUNT(1));
    gir_end_rendering(module, &end);

    const Declared declared = declared_one(
        0,
        0,
        GIR_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
        GIR_SHADER_STAGE_FRAGMENT,
        GIR_ACCESS_FRAGMENT_SAMPLED
    );
    const GirPipelineBindings pipelines = declared_pipelines(&declared);
    CHECK(gir_module_compile(module, &pipelines, 1, &end) == GIR_NULLPTR);
    gir_module_free(module);
}

static void
test_null_samplers_and_invalid_ranges_are_rejected(void) {
    for (u32 scenario = 0; scenario < 4; scenario++) {
        GirModule *module = gir_module_new();
        const GirImageInfo info = untyped_info();
        const GirValueId target = gir_transient_image(module, &info);
        const GirValueId buffer = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});
        const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COLOR_RW}};
        gir_begin_rendering(module, attachments, 1);
        gir_bind_graphics_pipeline(module, 0);
        if (scenario == 0) {
            gir_bind_sampler(module, 0, 0, &(GirExternalSampler){0});
        } else if (scenario == 3) {
            gir_bind_texel_buffer(module, 0, 0, buffer, &(GirExternalBufferView){0});
        } else {
            gir_bind_buffer_range(
                module,
                0,
                0,
                buffer,
                scenario == 1 ? 0 : ~(u64)0 - 4,
                scenario == 1 ? 0 : 16
            );
        }

        GirValueId end;
        gir_draw(module, GIR_COUNT(3), GIR_COUNT(1));
        gir_end_rendering(module, &end);
        const GirDescriptorType type = scenario == 0   ? GIR_DESCRIPTOR_TYPE_SAMPLER
                                       : scenario == 3 ? GIR_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER
                                                       : GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        const Declared declared =
            declared_one(0, 0, type, GIR_SHADER_STAGE_FRAGMENT, GIR_ACCESS_FRAGMENT_READ);
        const GirPipelineBindings pipelines = declared_pipelines(&declared);
        CHECK(gir_module_compile(module, &pipelines, 1, &end) == GIR_NULLPTR);
        gir_module_free(module);
    }

    GirModule *module = gir_module_new();
    const GirImageInfo info = untyped_info();
    const GirValueId target = gir_transient_image(module, &info);
    const GirValueId buffer = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COLOR_RW}};
    GirValueId end;
    gir_begin_rendering(module, attachments, 1);
    gir_bind_graphics_pipeline(module, 0);
    gir_bind_buffer_range(module, 0, 0, buffer, ~(u64)0 - 4, GIR_WHOLE_SIZE);
    gir_draw(module, GIR_COUNT(3), GIR_COUNT(1));
    gir_end_rendering(module, &end);
    const Declared declared = declared_one(
        0,
        0,
        GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        GIR_SHADER_STAGE_FRAGMENT,
        GIR_ACCESS_FRAGMENT_READ
    );
    const GirPipelineBindings pipelines = declared_pipelines(&declared);
    GirProgram *program = gir_module_compile(module, &pipelines, 1, &end);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_unchecked_bindings_do_not_permit_descriptors(void) {
    GirModule *module = gir_module_new();
    const GirImageInfo info = untyped_info();
    const GirValueId image = gir_transient_image(module, &info);
    const GirValueId end = descriptor_scene_end(module, image, false);
    CHECK(gir_module_compile(module, GIR_NULLPTR, 1, &end) == GIR_NULLPTR);

    const GirPipelineBindings partial = {.user = GIR_NULLPTR};
    CHECK(gir_module_compile(module, &partial, 1, &end) == GIR_NULLPTR);
    gir_module_free(module);
}

static void
test_descriptor_writes_do_not_carry_into_the_next_region(void) {
    GirModule *module = gir_module_new();
    const GirImageInfo info = untyped_info();
    const GirValueId image = gir_transient_image(module, &info);
    const GirValueId first = descriptor_scene_end(module, image, false);
    const GirResourceAccess attachments[] = {{first, GIR_ACCESS_COLOR_RW}};
    GirValueId end;
    gir_begin_rendering(module, attachments, 1);
    gir_bind_graphics_pipeline(module, 0);
    gir_draw(module, GIR_COUNT(3), GIR_COUNT(1));
    gir_end_rendering(module, &end);

    const Declared declared = declared_fragment(0, 0, GIR_DESCRIPTOR_TYPE_SAMPLED_IMAGE);
    const GirPipelineBindings pipelines = declared_pipelines(&declared);
    CHECK(gir_module_compile(module, &pipelines, 1, &end) == GIR_NULLPTR);
    gir_module_free(module);
}

static void
test_descriptor_write_matches_and_combines_accesses(void) {
    GirModule *module = gir_module_new();
    const GirImageInfo info = untyped_info();
    const GirValueId image = gir_transient_image(module, &info);
    const GirValueId end = descriptor_scene_end(module, image, false);

    Declared declared = declared_fragment(0, 0, GIR_DESCRIPTOR_TYPE_SAMPLED_IMAGE);
    const GirPipelineBindings pipelines = declared_pipelines(&declared);
    GirProgram *program = gir_module_compile(module, &pipelines, 1, &end);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        const GirValueId write = nth_id(module, program, GIR_IR_WRITE_DESCRIPTOR, 0);
        GirAccess access;
        CHECK(gir_program_write_access(program, write, &access));
        CHECK(access == gir_access_sampled_by(GIR_SHADER_STAGE_FRAGMENT));
        CHECK(!gir_program_write_access(program, end, &access));
        gir_program_free(program);
    }

    gir_module_free(module);

    module = gir_module_new();
    const GirValueId untouched = gir_transient_image(module, &info);
    const GirValueId untouched_end = descriptor_scene_end(module, untouched, false);
    declared.bindings[0].access = GIR_ACCESS_NONE;
    program = gir_module_compile(module, &pipelines, 1, &untouched_end);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        GirAccess access;
        CHECK(
            gir_program_write_access(
                program,
                nth_id(module, program, GIR_IR_WRITE_DESCRIPTOR, 0),
                &access
            ) &&
            access == GIR_ACCESS_NONE
        );
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_bindless_sets(void) {
    for (u32 is_write = 0; is_write <= 1; is_write++) {
        GirModule *module = gir_module_new();
        const GirImageInfo info = untyped_info();
        const GirValueId target = gir_transient_image(module, &info);
        const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COLOR_RW}};
        gir_begin_rendering(module, attachments, 1);
        gir_bind_graphics_pipeline(module, 0);
        if (is_write) {
            gir_bind_image(module, 1, 0, target);
        }

        GirValueId end;
        gir_draw(module, GIR_COUNT(3), GIR_COUNT(1));
        gir_end_rendering(module, &end);
        Declared declared = declared_fragment(1, 0, GIR_DESCRIPTOR_TYPE_SAMPLED_IMAGE);
        declared.has_bindless = true;
        declared.bindless = 1;
        const GirPipelineBindings pipelines = declared_pipelines(&declared);
        GirProgram *program = gir_module_compile(module, &pipelines, 1, &end);
        CHECK((program != GIR_NULLPTR) == !is_write);
        if (program) {
            gir_program_free(program);
        }

        gir_module_free(module);
    }
}

static void
test_unwritten_bindings_are_rejected(void) {
    GirModule *module = gir_module_new();
    const GirImageInfo info = untyped_info();
    const GirValueId target = gir_transient_image(module, &info);
    const GirValueId end = render_one(module, target, 0);
    Declared declared = declared_fragment(0, 0, GIR_DESCRIPTOR_TYPE_SAMPLED_IMAGE);
    const GirPipelineBindings pipelines = declared_pipelines(&declared);
    CHECK(gir_module_compile(module, &pipelines, 1, &end) == GIR_NULLPTR);

    declared.bindings_len = 0;
    GirProgram *program = gir_module_compile(module, &pipelines, 1, &end);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_changing_descriptor_types_requires_a_rebind(void) {
    for (u32 is_rebound = 0; is_rebound <= 1; is_rebound++) {
        GirModule *module = gir_module_new();
        const GirImageInfo info = untyped_info();
        const GirValueId output = gir_transient_image(module, &info);
        const GirValueId buffer = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});
        const GirResourceAccess attachments[] = {{output, GIR_ACCESS_COMPUTE_WRITE}};
        gir_begin_compute(module, attachments, 1);
        gir_bind_compute_pipeline(module, 0);
        gir_bind_buffer(module, 0, 0, buffer);
        gir_dispatch(module, GIR_COUNT(1), GIR_COUNT(1), GIR_COUNT(1));
        gir_bind_compute_pipeline(module, 1);
        if (is_rebound) {
            gir_bind_buffer(module, 0, 0, buffer);
        }

        GirValueId end;
        gir_dispatch(module, GIR_COUNT(1), GIR_COUNT(1), GIR_COUNT(1));
        gir_end_compute(module, &end);

        ChangingBindings changing = {
            .bindings = {
                {.type = GIR_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                 .count = 1,
                 .stages = GIR_SHADER_STAGE_COMPUTE,
                 .access = GIR_ACCESS_COMPUTE_UNIFORM_READ},
                {.type = GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                 .count = 1,
                 .stages = GIR_SHADER_STAGE_COMPUTE,
                 .access = GIR_ACCESS_COMPUTE_READ},
            },
        };
        const GirPipelineBindings pipelines = {.user = &changing, .bindings = changing_bindings};
        GirProgram *program = gir_module_compile(module, &pipelines, 1, &end);
        CHECK((program != GIR_NULLPTR) == (GIR_BOOL)is_rebound);
        if (program) {
            gir_program_free(program);
        }

        gir_module_free(module);
    }
}

static void
test_descriptors_outside_a_pass_fail(void) {
    GirModule *module = gir_module_new();
    const GirImageInfo info = untyped_info();
    const GirValueId target = gir_transient_image(module, &info);
    const GirValueId end = render_one(module, target, 0);
    const GirValueId none = gir_module_lower_access(module, GIR_ACCESS_NONE);
    const GirValueId stray = gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_WRITE_DESCRIPTOR,
            .write_descriptor = {
                .pass = end,
                .descriptor =
                    {
                        .kind = GIR_DESCRIPTOR_KIND_IMAGE,
                        .image = target,
                        .buffer = GIR_INVALID_VALUE,
                        .range = GIR_WHOLE_SIZE,
                    },
                .access = none,
            },
        }
    );
    gir_keep(module, stray);
    const GirValueId roots[] = {end, stray};
    CHECK(gir_module_compile(module, GIR_NULLPTR, 2, roots) == GIR_NULLPTR);
    gir_module_free(module);
}

static void
test_compile_requires_every_pass_closed(void) {
    GirModule *module = gir_module_new();
    const GirImageInfo info = untyped_info();
    const GirValueId target = gir_transient_image(module, &info);
    const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COMPUTE_WRITE}};
    gir_begin_compute(module, attachments, 1);
    GirValueId end;
    gir_end_compute(module, &end);
    CHECK(!module->pass.is_open);
    GirProgram *program = compile(module, end);
    gir_program_free(program);
    gir_module_free(module);
}

static void
count_calls(void *user, GirRecorder *recorder) {
    (void)recorder;
    (*(u32 *)user)++;
}

static void
test_callback_is_declared_with_its_body(void) {
    GirModule *module = gir_module_new();
    u32 calls = 0;
    const GirValueId body = gir_declare_callback_var_with(module, "body", count_calls, &calls);
    const GirValueId unset = gir_declare_callback_var(module, "unset");
    const GirValueId target = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COMPUTE_WRITE}};
    GirValueId end;
    gir_begin_compute(module, attachments, 1);
    gir_bind_compute_pipeline(module, 3);
    gir_record_from(module, body);
    gir_dispatch(module, GIR_COUNT(1), GIR_COUNT(1), GIR_COUNT(1));
    gir_end_compute(module, &end);

    GirProgram *program = compile(module, end);
    CHECK(count_kind(module, program, GIR_IR_CALL_OPAQUE) == 1);
    CHECK(count_kind(module, program, GIR_IR_VARIABLE) == 1);
    const GirValueId call = nth_id(module, program, GIR_IR_CALL_OPAQUE, 0);
    const GirCallOpaque *opaque = &gir_module_get(module, call)->call_opaque;
    CHECK(opaque->body == body);
    CHECK(opaque->context.pipeline == 3);
    CHECK(position_of(program, body) < position_of(program, call));
    CHECK(position_of(program, unset) == ~(usize)0);
    CHECK(
        gir_module_get(module, nth_id(module, program, GIR_IR_DISPATCH, 0))->dispatch.pass == call
    );

    const GirVariableDecl *declared =
        &module->variables.data[gir_module_get(module, body)->variable.slot];
    CHECK(declared->kind.tag == GIR_VARIABLE_TAG_CALLBACK);
    CHECK(declared->value.callback.fn == count_calls && declared->value.callback.user == &calls);
    declared->value.callback.fn(declared->value.callback.user, GIR_NULLPTR);
    CHECK(calls == 1);
    CHECK(
        module->variables.data[gir_module_get(module, unset)->variable.slot].value.callback.fn ==
        GIR_NULLPTR
    );

    gir_program_free(program);
    gir_module_free(module);
}

static void
test_callback_in_a_rendering_pass_sees_the_draw_state(void) {
    GirModule *module = gir_module_new();
    const GirValueId body = gir_declare_callback_var(module, "body");
    const GirImageInfo info = untyped_info();
    const GirValueId target = gir_transient_image(module, &info);
    const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COLOR_RW}};
    GirValueId end;
    gir_begin_rendering(module, attachments, 1);
    gir_bind_graphics_pipeline(module, 2);
    gir_set_primitive_topology(module, GIR_PRIMITIVE_TOPOLOGY_LINE_LIST);
    gir_record_from(module, body);
    gir_end_rendering(module, &end);

    GirProgram *program = compile(module, end);
    const GirCallOpaque *opaque = &nth(module, program, GIR_IR_CALL_OPAQUE, 0)->call_opaque;
    CHECK(opaque->context.pipeline == 2);
    CHECK(opaque->context.state.topology == GIR_PRIMITIVE_TOPOLOGY_LINE_LIST);
    CHECK(opaque->context.state.rendering.color_formats.len == 1);
    CHECK(opaque->context.state.rendering.color_formats.data[0] == FORMAT);
    CHECK(opaque->context.state.dynamic == (GIR_DYNAMIC_STATE_VIEWPORT | GIR_DYNAMIC_STATE_SCISSOR));
    CHECK(gir_ir_side_effects(gir_module_get(module, end)) == GIR_SIDE_EFFECT_EMPTY);
    gir_program_free(program);
    gir_module_free(module);
}

static void
test_callback_outside_a_pass_is_dropped(void) {
    GirModule *module = gir_module_new();
    const GirValueId body = gir_declare_callback_var(module, "body");
    const usize before = module->instructions.len;
    gir_record_from(module, body);
    CHECK(module->instructions.len == before);
    gir_module_free(module);
}

static void
test_callbacks_do_not_need_a_descriptor_layout(void) {
    GirModule *module = gir_module_new();
    const GirValueId body = gir_declare_callback_var(module, "body");
    const GirImageInfo info = untyped_info();
    const GirValueId target = gir_transient_image(module, &info);
    const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COLOR_RW}};
    GirValueId end;
    gir_begin_rendering(module, attachments, 1);
    gir_bind_graphics_pipeline(module, 0);
    gir_record_from(module, body);
    gir_end_rendering(module, &end);

    const Declared declared = {0};
    const GirPipelineBindings pipelines = declared_pipelines(&declared);
    GirProgram *program = compile_with(module, &pipelines, 1, &end);
    CHECK(count_kind(module, program, GIR_IR_CALL_OPAQUE) == 1);
    gir_program_free(program);
    gir_module_free(module);
}

static void
test_trace_rays(void) {
    GirModule *module = gir_module_new();
    const GirValueId width = gir_declare_u32_var(module, "width", 640);
    const GirValueId target = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COMPUTE_WRITE}};
    const GirSpecValue eight = {.kind = GIR_SPEC_VALUE_U32, .u32 = 8};
    GirValueId end;
    gir_begin_compute(module, attachments, 1);
    gir_trace_rays(module, GIR_COUNT(1), GIR_COUNT(1), GIR_COUNT(1));
    gir_specialize(module, 1, &eight);
    gir_push_constant_bytes(module, 0, sizeof(u32), &(u32){5});
    gir_bind_ray_tracing_pipeline(module, 6);
    gir_trace_rays(module, GIR_COUNT_VALUE(width), GIR_COUNT(480), GIR_COUNT(1));
    gir_end_compute(module, &end);

    GirProgram *program = compile(module, end);
    CHECK(count_kind(module, program, GIR_IR_TRACE_RAYS) == 2);
    CHECK(count_kind(module, program, GIR_IR_BIND_PIPELINE) == 1);
    CHECK(count_kind(module, program, GIR_IR_DISPATCH) == 0);
    const GirIR *bind = nth(module, program, GIR_IR_BIND_PIPELINE, 0);
    CHECK(bind->bind_pipeline.bind_point == GIR_BIND_POINT_RAY_TRACING);
    CHECK(bind->bind_pipeline.pipeline == 6);

    const GirTraceRays *early = &nth(module, program, GIR_IR_TRACE_RAYS, 0)->trace_rays;
    const GirTraceRays *late = &nth(module, program, GIR_IR_TRACE_RAYS, 1)->trace_rays;
    CHECK(early->pipeline == GIR_INVALID_PIPELINE);
    CHECK(early->push_constants.data.len == 0);
    CHECK(constant_u32(module, early->width) == 1);
    CHECK(late->pipeline == 6);
    CHECK(late->width == width);
    CHECK(constant_u32(module, late->height) == 480);
    CHECK(constant_u32(module, late->depth) == 1);
    CHECK(late->push_constants.data.len == sizeof(u32));
    GirSpecValue value;
    CHECK(gir_specialization_get(&late->specialization, 1, &value) && value.u32 == 8);
    CHECK(!gir_specialization_get(&early->specialization, 1, &value));
    CHECK(
        position_of(program, width) <
        position_of(program, nth_id(module, program, GIR_IR_TRACE_RAYS, 1))
    );
    gir_program_free(program);
    gir_module_free(module);
}

static void
test_trace_rays_belongs_to_compute_passes(void) {
    GirModule *module = gir_module_new();
    gir_trace_rays(module, GIR_COUNT(1), GIR_COUNT(1), GIR_COUNT(1));
    gir_bind_ray_tracing_pipeline(module, 0);
    for (u32 i = 0; i < module->instructions.len; i++) {
        const GirIRKind kind = module->instructions.data[i].kind;
        CHECK(kind != GIR_IR_TRACE_RAYS && kind != GIR_IR_BIND_PIPELINE);
    }

    const GirImageInfo info = untyped_info();
    const GirValueId target = gir_transient_image(module, &info);
    const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COLOR_RW}};
    GirValueId end;
    gir_begin_rendering(module, attachments, 1);
    gir_bind_ray_tracing_pipeline(module, 0);
    gir_trace_rays(module, GIR_COUNT(1), GIR_COUNT(1), GIR_COUNT(1));
    gir_draw(module, GIR_COUNT(3), GIR_COUNT(1));
    gir_end_rendering(module, &end);

    GirProgram *program = compile(module, end);
    CHECK(count_kind(module, program, GIR_IR_TRACE_RAYS) == 0);
    CHECK(count_kind(module, program, GIR_IR_BIND_PIPELINE) == 0);
    CHECK(count_kind(module, program, GIR_IR_DRAW) == 1);
    gir_program_free(program);

    const GirValueId buffer = gir_transient_buffer(module, &(GirBufferInfo){.size = 8});
    const GirResourceAccess compute_attachments[] = {{buffer, GIR_ACCESS_COMPUTE_WRITE}};
    gir_begin_compute(module, compute_attachments, 1);
    gir_bind_graphics_pipeline(module, 0);
    gir_draw(module, GIR_COUNT(3), GIR_COUNT(1));
    gir_trace_rays(module, GIR_COUNT(1), GIR_COUNT(1), GIR_COUNT(1));
    gir_end_compute(module, &end);
    program = compile(module, end);
    CHECK(count_kind(module, program, GIR_IR_TRACE_RAYS) == 1);
    CHECK(count_kind(module, program, GIR_IR_DRAW) == 0);
    CHECK(count_kind(module, program, GIR_IR_BIND_PIPELINE) == 0);
    gir_program_free(program);
    gir_module_free(module);
}

static GirValueId
acceleration_structure_scene(
    GirModule *module, GirValueId backing, const GirExternalAccelerationStructure *structure
) {
    const GirResourceAccess attachments[] = {{backing, GIR_ACCESS_COMPUTE_WRITE}};
    GirValueId end;
    gir_begin_compute(module, attachments, 1);
    gir_bind_ray_tracing_pipeline(module, 0);
    gir_bind_acceleration_structure(module, 0, 0, backing, structure);
    gir_trace_rays(module, GIR_COUNT(1), GIR_COUNT(1), GIR_COUNT(1));
    gir_end_compute(module, &end);

    return end;
}

static void
test_acceleration_structure_descriptors(void) {
    const struct {
        GirDescriptorType type;
        GIR_BOOL is_compatible;
    } cases[] = {
        {GIR_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE, true},
        {GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER, false},
        {GIR_DESCRIPTOR_TYPE_SAMPLED_IMAGE, false},
    };
    for (usize i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        GirModule *module = gir_module_new();
        const GirValueId backing = gir_transient_buffer(module, &(GirBufferInfo){.size = 256});
        const GirExternalAccelerationStructure structure = {.handle = 3};
        const GirValueId end = acceleration_structure_scene(module, backing, &structure);
        const Declared declared = declared_one(
            0,
            0,
            cases[i].type,
            GIR_SHADER_STAGE_RAY_GENERATION,
            GIR_ACCESS_COMPUTE_ACCELERATION_STRUCTURE_READ
        );
        const GirPipelineBindings pipelines = declared_pipelines(&declared);
        GirProgram *program = gir_module_compile(module, &pipelines, 1, &end);
        CHECK((program != GIR_NULLPTR) == cases[i].is_compatible);
        if (program) {
            const GirValueId write = nth_id(module, program, GIR_IR_WRITE_DESCRIPTOR, 0);
            const GirDescriptor *descriptor =
                &gir_module_get(module, write)->write_descriptor.descriptor;
            CHECK(descriptor->kind == GIR_DESCRIPTOR_KIND_ACCELERATION_STRUCTURE);
            CHECK(descriptor->buffer == backing && descriptor->acceleration_structure.handle == 3);
            GirDescriptorType type;
            CHECK(gir_program_write_type(program, write, &type));
            CHECK(type == GIR_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE);
            gir_program_free(program);
        }

        gir_module_free(module);
    }
}

static void
test_acceleration_structure_descriptors_are_validated(void) {
    GirModule *module = gir_module_new();
    const GirValueId backing = gir_transient_buffer(module, &(GirBufferInfo){.size = 256});
    const GirExternalAccelerationStructure null_structure = {0};
    const GirValueId end = acceleration_structure_scene(module, backing, &null_structure);
    const Declared declared = declared_one(
        0,
        0,
        GIR_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE,
        GIR_SHADER_STAGE_RAY_GENERATION,
        GIR_ACCESS_COMPUTE_ACCELERATION_STRUCTURE_READ
    );
    const GirPipelineBindings pipelines = declared_pipelines(&declared);
    CHECK(gir_module_compile(module, &pipelines, 1, &end) == GIR_NULLPTR);
    gir_module_free(module);

    module = gir_module_new();
    const GirImageInfo info = untyped_info();
    const GirValueId image = gir_transient_image(module, &info);
    const GirValueId other = gir_transient_buffer(module, &(GirBufferInfo){.size = 256});
    const GirExternalAccelerationStructure structure = {.handle = 3};
    const GirResourceAccess attachments[] = {{other, GIR_ACCESS_COMPUTE_WRITE}};
    gir_begin_compute(module, attachments, 1);
    const usize before = module->instructions.len;
    gir_bind_acceleration_structure(module, 0, 0, image, &structure);
    CHECK(module->instructions.len == before);
    gir_module_free(module);
}

int
main(void) {
    test_rendering_pass_chain();
    test_compute_pass_chain();
    test_pass_without_resources_is_kept();
    test_pass_domain();
    test_misuse_drops_operations();
    test_opening_over_a_pass_closes_it();
    test_indexed_draw_range();
    test_state_is_kept_between_pipelines_and_reset_by_a_pass();
    test_viewport_values();
    test_push_constants();
    test_push_constants_from_a_wrong_variable_is_dropped();
    test_scaled_dispatch_sizes();
    test_runtime_sized_image();
    test_indirect_draws();
    test_indirect_with_wrong_resource_is_dropped();
    test_mesh_task_draws();
    test_specialization();
    test_dispatch_indirect();
    test_attachments_merge_and_arrays();
    test_depth_attachment();
    test_state_setters();
    test_vertex_and_index_buffers();
    test_descriptor_writes_are_recorded();
    test_descriptor_kinds_must_match_the_reflected_type();
    test_descriptors_must_name_the_correct_resource_kind();
    test_descriptor_naming_the_wrong_resource_fails_analysis();
    test_null_samplers_and_invalid_ranges_are_rejected();
    test_unchecked_bindings_do_not_permit_descriptors();
    test_descriptor_writes_do_not_carry_into_the_next_region();
    test_descriptor_write_matches_and_combines_accesses();
    test_bindless_sets();
    test_unwritten_bindings_are_rejected();
    test_changing_descriptor_types_requires_a_rebind();
    test_descriptors_outside_a_pass_fail();
    test_compile_requires_every_pass_closed();
    test_callback_is_declared_with_its_body();
    test_callback_in_a_rendering_pass_sees_the_draw_state();
    test_callback_outside_a_pass_is_dropped();
    test_callbacks_do_not_need_a_descriptor_layout();
    test_trace_rays();
    test_trace_rays_belongs_to_compute_passes();
    test_acceleration_structure_descriptors();
    test_acceleration_structure_descriptors_are_validated();

    return gir_test_failed;
}
