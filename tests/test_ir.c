#include "ir/gir_module.h"

#include "test.h"
#include <string.h>

static GIR_BOOL
operands_equal(const GirIR *ir, usize expected_len, const GirValueId *expected) {
    u32 cursor = 0;
    GirValueId operand;
    usize len = 0;
    while (gir_ir_next_operand(ir, &cursor, &operand)) {
        if (len >= expected_len || operand != expected[len]) {
            return false;
        }

        ++len;
    }

    return len == expected_len;
}

static GIR_BOOL
effects_equal(const GirIR *ir, usize expected_len, const GirResourceEffect *expected) {
    u32 cursor = 0;
    GirResourceEffect effect;
    usize len = 0;
    while (gir_ir_next_resource_effect(ir, &cursor, &effect)) {
        if (len >= expected_len || effect.resource != expected[len].resource ||
            effect.access != expected[len].access ||
            effect.access_operand != expected[len].access_operand) {
            return false;
        }

        ++len;
    }

    return len == expected_len;
}

static GirImageInfo
untyped_info(void) {
    return (GirImageInfo){
        .extent = {64, 32, 1},
        .format = GIR_FORMAT_RGBA8_SRGB,
        .image_type = GIR_IMAGE_TYPE_2D,
        .mip_levels = 1,
        .array_layers = 1,
        .samples = GIR_SAMPLES_1,
    };
}

static void
test_subresource(void) {
    const GirSubresource whole = gir_subresource_whole();
    const GirSubresource mip = gir_subresource_mip(3);
    CHECK(gir_subresource_contains(whole, mip));
    CHECK(!gir_subresource_contains(mip, whole));
    CHECK(gir_subresource_overlaps(whole, mip));
    CHECK(!gir_subresource_overlaps(gir_subresource_mip(2), mip));
    CHECK(gir_subresource_equal(gir_subresource_intersect(whole, mip), mip));

    const GirSubresource layer = gir_subresource_layer(2);
    CHECK(layer.base_layer == 2 && layer.layer_count == 1 && layer.level_count == GIR_REMAINING);
    CHECK(gir_subresource_level_end(whole) == GIR_REMAINING);
    CHECK(gir_subresource_layer_end(whole) == GIR_REMAINING);
    CHECK(gir_subresource_level_end(mip) == 4);
    CHECK(gir_subresource_layer_end(layer) == 3);
    CHECK(gir_subresource_is_whole(whole));
    CHECK(!gir_subresource_is_whole(mip));
    CHECK(!gir_subresource_is_whole((GirSubresource){0, GIR_REMAINING, 0, 4}));

    const GirSubresource first =
        {.base_level = 1, .level_count = 2, .base_layer = 1, .layer_count = 1};
    const GirSubresource second =
        {.base_level = 2, .level_count = 2, .base_layer = 1, .layer_count = 1};
    const GirSubresource shared = gir_subresource_intersect(first, second);
    CHECK(shared.base_level == 2 && shared.level_count == 1);
    CHECK(shared.base_layer == 1 && shared.layer_count == 1);
    CHECK(gir_subresource_overlaps(first, second));
    CHECK(!gir_subresource_contains(first, second));
    CHECK(!gir_subresource_overlaps(first, gir_subresource_layer(0)));
    CHECK(gir_subresource_contains(whole, first));
}

static void
test_side_effects(void) {
    CHECK(GIR_SIDE_EFFECT_EMPTY == 0);
    CHECK(GIR_SIDE_EFFECT_READ == 1 << 0);
    CHECK(GIR_SIDE_EFFECT_WRITE == 1 << 1);
    CHECK(GIR_SIDE_EFFECT_SYNC == 1 << 2);
    CHECK(GIR_SIDE_EFFECT_COMMAND == 1 << 3);
    CHECK(GIR_SIDE_EFFECT_STATE == 1 << 4);
    CHECK(GIR_SIDE_EFFECT_READS_STATE == 1 << 5);
    CHECK(GIR_SIDE_EFFECT_DEFINES == 1 << 6);
    CHECK(GIR_SIDE_EFFECT_HOST == 1 << 7);
    CHECK(GIR_SIDE_EFFECT_EXTERNAL == 1 << 8);
    CHECK(GIR_SIDE_EFFECT_CONTROL == 1 << 9);
    CHECK(GIR_SIDE_EFFECT_TERMINATOR == 1 << 10);
    CHECK(GIR_SIDE_EFFECT_MEMORY == (GIR_SIDE_EFFECT_READ | GIR_SIDE_EFFECT_WRITE));
    CHECK(
        GIR_SIDE_EFFECT_OBSERVABLE ==
        (GIR_SIDE_EFFECT_WRITE | GIR_SIDE_EFFECT_SYNC | GIR_SIDE_EFFECT_COMMAND |
         GIR_SIDE_EFFECT_STATE | GIR_SIDE_EFFECT_HOST | GIR_SIDE_EFFECT_EXTERNAL |
         GIR_SIDE_EFFECT_CONTROL | GIR_SIDE_EFFECT_TERMINATOR)
    );

    const struct {
        GirIRKind kind;
        GirSideEffect expected;
    } cases[] = {
        {GIR_IR_TYPE, GIR_SIDE_EFFECT_EMPTY},
        {GIR_IR_CONST, GIR_SIDE_EFFECT_EMPTY},
        {GIR_IR_VARIABLE, GIR_SIDE_EFFECT_EMPTY},
        {GIR_IR_ARRAY, GIR_SIDE_EFFECT_EMPTY},
        {GIR_IR_INDEX, GIR_SIDE_EFFECT_EMPTY},
        {GIR_IR_VIEW, GIR_SIDE_EFFECT_EMPTY},
        {GIR_IR_CONSTRUCT_BUFFER, GIR_SIDE_EFFECT_DEFINES},
        {GIR_IR_CONSTRUCT_IMAGE, GIR_SIDE_EFFECT_DEFINES},
        {GIR_IR_SWAPCHAIN_IMAGE, GIR_SIDE_EFFECT_DEFINES},
        {GIR_IR_ACQUIRE_NEXT_IMAGE, GIR_SIDE_EFFECT_DEFINES | GIR_SIDE_EFFECT_EXTERNAL},
        {GIR_IR_EXPORT,
         GIR_SIDE_EFFECT_READ | GIR_SIDE_EFFECT_WRITE | GIR_SIDE_EFFECT_SYNC |
             GIR_SIDE_EFFECT_EXTERNAL},
        {GIR_IR_CLEAR, GIR_SIDE_EFFECT_WRITE | GIR_SIDE_EFFECT_COMMAND},
        {GIR_IR_FILL_BUFFER, GIR_SIDE_EFFECT_WRITE | GIR_SIDE_EFFECT_COMMAND},
        {GIR_IR_UPDATE_BUFFER, GIR_SIDE_EFFECT_WRITE | GIR_SIDE_EFFECT_COMMAND},
        {GIR_IR_BLIT, GIR_SIDE_EFFECT_MEMORY | GIR_SIDE_EFFECT_COMMAND},
        {GIR_IR_COPY_BUFFER_TO_IMAGE, GIR_SIDE_EFFECT_MEMORY | GIR_SIDE_EFFECT_COMMAND},
        {GIR_IR_COPY_IMAGE_TO_BUFFER, GIR_SIDE_EFFECT_MEMORY | GIR_SIDE_EFFECT_COMMAND},
        {GIR_IR_COPY_BUFFER, GIR_SIDE_EFFECT_MEMORY | GIR_SIDE_EFFECT_COMMAND},
        {GIR_IR_COPY_IMAGE, GIR_SIDE_EFFECT_MEMORY | GIR_SIDE_EFFECT_COMMAND},
        {GIR_IR_RESOLVE_IMAGE, GIR_SIDE_EFFECT_MEMORY | GIR_SIDE_EFFECT_COMMAND},
        {GIR_IR_CONSTRUCT_QUERY_POOL, GIR_SIDE_EFFECT_DEFINES},
        {GIR_IR_BUILD_ACCELERATION_STRUCTURES, GIR_SIDE_EFFECT_MEMORY | GIR_SIDE_EFFECT_COMMAND},
        {GIR_IR_WRITE_ACCELERATION_STRUCTURE_PROPERTIES,
         GIR_SIDE_EFFECT_READ | GIR_SIDE_EFFECT_COMMAND | GIR_SIDE_EFFECT_EXTERNAL},
        {GIR_IR_COPY_ACCELERATION_STRUCTURE, GIR_SIDE_EFFECT_MEMORY | GIR_SIDE_EFFECT_COMMAND},
        {GIR_IR_BEGIN_RENDERING,
         GIR_SIDE_EFFECT_MEMORY | GIR_SIDE_EFFECT_COMMAND | GIR_SIDE_EFFECT_STATE},
        {GIR_IR_BIND_PIPELINE, GIR_SIDE_EFFECT_STATE},
        {GIR_IR_SET_STATE, GIR_SIDE_EFFECT_STATE},
        {GIR_IR_BIND_VERTEX_BUFFERS,
         GIR_SIDE_EFFECT_READ | GIR_SIDE_EFFECT_STATE | GIR_SIDE_EFFECT_COMMAND},
        {GIR_IR_BIND_INDEX_BUFFER,
         GIR_SIDE_EFFECT_READ | GIR_SIDE_EFFECT_STATE | GIR_SIDE_EFFECT_COMMAND},
        {GIR_IR_WRITE_DESCRIPTOR,
         GIR_SIDE_EFFECT_READ | GIR_SIDE_EFFECT_SYNC | GIR_SIDE_EFFECT_STATE},
        {GIR_IR_DRAW, GIR_SIDE_EFFECT_COMMAND | GIR_SIDE_EFFECT_READS_STATE},
        {GIR_IR_DRAW_INDEXED, GIR_SIDE_EFFECT_COMMAND | GIR_SIDE_EFFECT_READS_STATE},
        {GIR_IR_DRAW_INDIRECT,
         GIR_SIDE_EFFECT_COMMAND | GIR_SIDE_EFFECT_READS_STATE | GIR_SIDE_EFFECT_READ |
             GIR_SIDE_EFFECT_SYNC},
        {GIR_IR_DRAW_MESH_TASKS, GIR_SIDE_EFFECT_COMMAND | GIR_SIDE_EFFECT_READS_STATE},
        {GIR_IR_DRAW_MESH_TASKS_INDIRECT,
         GIR_SIDE_EFFECT_COMMAND | GIR_SIDE_EFFECT_READS_STATE | GIR_SIDE_EFFECT_READ |
             GIR_SIDE_EFFECT_SYNC},
        {GIR_IR_CALL_OPAQUE,
         GIR_SIDE_EFFECT_COMMAND | GIR_SIDE_EFFECT_READS_STATE | GIR_SIDE_EFFECT_HOST},
        {GIR_IR_END_RENDERING, GIR_SIDE_EFFECT_COMMAND},
        {GIR_IR_BEGIN_COMPUTE,
         GIR_SIDE_EFFECT_MEMORY | GIR_SIDE_EFFECT_SYNC | GIR_SIDE_EFFECT_COMMAND |
             GIR_SIDE_EFFECT_STATE},
        {GIR_IR_DISPATCH, GIR_SIDE_EFFECT_COMMAND | GIR_SIDE_EFFECT_READS_STATE},
        {GIR_IR_TRACE_RAYS, GIR_SIDE_EFFECT_COMMAND | GIR_SIDE_EFFECT_READS_STATE},
        {GIR_IR_END_COMPUTE, GIR_SIDE_EFFECT_COMMAND},
        {GIR_IR_PASS_RESULT, GIR_SIDE_EFFECT_EMPTY},
        {GIR_IR_LABEL, GIR_SIDE_EFFECT_CONTROL},
        {GIR_IR_SELECTION_MERGE, GIR_SIDE_EFFECT_CONTROL},
        {GIR_IR_PHI, GIR_SIDE_EFFECT_CONTROL},
        {GIR_IR_BRANCH, GIR_SIDE_EFFECT_CONTROL | GIR_SIDE_EFFECT_TERMINATOR},
        {GIR_IR_BRANCH_CONDITIONAL, GIR_SIDE_EFFECT_CONTROL | GIR_SIDE_EFFECT_TERMINATOR},
        {GIR_IR_RETURN, GIR_SIDE_EFFECT_CONTROL | GIR_SIDE_EFFECT_TERMINATOR},
        {GIR_IR_BARRIER, GIR_SIDE_EFFECT_SYNC | GIR_SIDE_EFFECT_COMMAND},
        {GIR_IR_QUEUE_SYNC, GIR_SIDE_EFFECT_SYNC | GIR_SIDE_EFFECT_COMMAND},
    };
    CHECK(sizeof cases / sizeof cases[0] == GIR_IR_QUEUE_SYNC + 1);
    for (usize i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        const GirIR ir = {.kind = cases[i].kind};
        const GIR_BOOL is_terminator = cases[i].expected & GIR_SIDE_EFFECT_TERMINATOR;
        CHECK(gir_ir_side_effects(&ir) == cases[i].expected);
        CHECK(gir_ir_is_terminator(&ir) == is_terminator);
        const GIR_BOOL is_open =
            cases[i].kind == GIR_IR_BEGIN_RENDERING || cases[i].kind == GIR_IR_BEGIN_COMPUTE;
        const GIR_BOOL is_close =
            cases[i].kind == GIR_IR_END_RENDERING || cases[i].kind == GIR_IR_END_COMPUTE;
        CHECK(gir_ir_opens_region(&ir) == is_open);
        CHECK(gir_ir_closes_region(&ir) == is_close);
    }
}

static void
test_underlying_object(void) {
    GirModule *module = gir_module_new();
    const GirImageInfo info = untyped_info();
    const GirValueId image = gir_transient_image(module, &info);
    const GirValueId buffer = gir_transient_buffer(module, &(GirBufferInfo){.size = 16});
    const GirValueId view = gir_mip(module, image, 1);
    const GirClearValue black = {.color_f32 = {0.0f, 0.0f, 0.0f, 1.0f}};
    const GirValueId clear = gir_clear(module, view, &black);
    const GirValueId other = gir_transient_image(module, &info);
    const GirValueId blit = gir_blit(module, clear, other, GIR_FILTER_LINEAR);
    const GirValueId copy_image = gir_copy_image(module, other, image);
    const GirValueId resolve = gir_resolve(module, image, other);
    const GirValueId upload = gir_copy_buffer_to_image(module, buffer, image);
    const GirValueId readback = gir_copy_image_to_buffer(module, image, buffer);
    const GirValueId fill = gir_fill_buffer(module, buffer, 0, 0, GIR_WHOLE_SIZE);
    const GirValueId exported =
        gir_export_to(module, fill, GIR_ACCESS_COPY_READ, GIR_DOMAIN_TRANSFER);
    const GirExternalSwapchain swapchain = {.handle = 1};
    const GirExtent2D extent = {1, 1};
    const GirValueId swapchain_image =
        gir_acquire_next_image(module, &swapchain, GIR_FORMAT_BGRA8_SRGB, GIR_SAMPLES_1, &extent);
    const GirValueId elements[] = {image, other};
    const GirValueId ty = gir_module_lower_u32(module, 0);
    const GirValueId array = gir_module_lower_array(module, ty, 2, elements);
    const GirValueId empty_array = gir_module_lower_array(module, ty, 0, GIR_NULLPTR);
    const GirValueId element = gir_module_lower_index(module, array, ty);
    const GirPhiIncoming incoming[] = {{buffer, 1}, {image, 2}};
    const GirValueId phi = gir_module_emit_phi(module, 2, incoming);
    const GirValueId empty_phi = gir_module_emit_phi(module, 0, GIR_NULLPTR);

    const struct {
        GirValueId id;
        GirUnderlyingObjectKind kind;
        GirValueId next;
    } cases[] = {
        {image, GIR_UNDERLYING_BASE, GIR_INVALID_VALUE},
        {buffer, GIR_UNDERLYING_BASE, GIR_INVALID_VALUE},
        {swapchain_image, GIR_UNDERLYING_BASE, GIR_INVALID_VALUE},
        {view, GIR_UNDERLYING_FORWARDS, image},
        {clear, GIR_UNDERLYING_FORWARDS, view},
        {blit, GIR_UNDERLYING_FORWARDS, other},
        {copy_image, GIR_UNDERLYING_FORWARDS, image},
        {resolve, GIR_UNDERLYING_FORWARDS, other},
        {upload, GIR_UNDERLYING_FORWARDS, image},
        {readback, GIR_UNDERLYING_FORWARDS, buffer},
        {fill, GIR_UNDERLYING_FORWARDS, buffer},
        {exported, GIR_UNDERLYING_FORWARDS, fill},
        {array, GIR_UNDERLYING_ELEMENT, image},
        {element, GIR_UNDERLYING_ELEMENT, array},
        {phi, GIR_UNDERLYING_FORWARDS, buffer},
        {empty_array, GIR_UNDERLYING_NONE, GIR_INVALID_VALUE},
        {empty_phi, GIR_UNDERLYING_NONE, GIR_INVALID_VALUE},
        {ty, GIR_UNDERLYING_NONE, GIR_INVALID_VALUE},
    };
    for (usize i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        const GirUnderlyingObject object =
            gir_ir_underlying_object(gir_module_get(module, cases[i].id));
        CHECK(object.kind == cases[i].kind);
        CHECK(object.next == cases[i].next);
    }

    const GirValueId update = gir_update_buffer(module, buffer, 4, &(u32){1}, 0);
    CHECK(gir_ir_underlying_object(gir_module_get(module, update)).next == buffer);
    gir_module_free(module);
}

static void
test_operands(void) {
    GirModule *module = gir_module_new();
    const GirImageInfo info = untyped_info();
    const GirImageInfo named_info = {
        .extent = {1, 1, 1},
        .format = GIR_FORMAT_R8_UNORM,
        .mip_levels = 1,
        .array_layers = 1,
        .samples = GIR_SAMPLES_1,
        .name = "named",
    };
    const GirBufferInfo named_buffer_info = {.size = 16, .name = "named"};
    const GirBuffer imported_buffer = {.external = {.handle = 1}, .size = 16};
    const GirImage imported_image = {
        .extent = {1, 1, 1},
        .format = GIR_FORMAT_R8_UNORM,
        .samples = GIR_SAMPLES_1,
        .level_count = 1,
        .layer_count = 1,
    };

    const GirValueId named_buffer = gir_transient_buffer(module, &named_buffer_info);
    const GirIR *named_buffer_ir = gir_module_get(module, named_buffer);
    const GirConstructBuffer *cb = &named_buffer_ir->construct_buffer;
    CHECK(
        operands_equal(named_buffer_ir, 3, (GirValueId[]){cb->size, cb->initial_access, cb->name})
    );

    const GirValueId unnamed_buffer = gir_transient_buffer(module, &(GirBufferInfo){.size = 16});
    const GirIR *unnamed_ir = gir_module_get(module, unnamed_buffer);
    CHECK(operands_equal(
        unnamed_ir,
        2,
        (
            GirValueId[]
        ){unnamed_ir->construct_buffer.size, unnamed_ir->construct_buffer.initial_access}
    ));

    const GirValueId imported = gir_import_buffer(module, &imported_buffer, GIR_ACCESS_COPY_READ);
    const GirIR *imported_ir = gir_module_get(module, imported);
    CHECK(operands_equal(
        imported_ir,
        2,
        (
            GirValueId[]
        ){imported_ir->construct_buffer.size, imported_ir->construct_buffer.initial_access}
    ));

    const GirValueId named_image = gir_transient_image(module, &named_info);
    const GirConstructImage *ci = &gir_module_get(module, named_image)->construct_image;
    CHECK(operands_equal(
        gir_module_get(module, named_image),
        7,
        (GirValueId[]){
            ci->extent,
            ci->base_level,
            ci->level_count,
            ci->base_layer,
            ci->layer_count,
            ci->initial_access,
            ci->name
        }
    ));

    const GirValueId image = gir_transient_image(module, &info);
    const GirConstructImage *plain = &gir_module_get(module, image)->construct_image;
    CHECK(operands_equal(
        gir_module_get(module, image),
        6,
        (GirValueId[]){
            plain->extent,
            plain->base_level,
            plain->level_count,
            plain->base_layer,
            plain->layer_count,
            plain->initial_access
        }
    ));

    const GirValueId imported_img = gir_import_image(module, &imported_image, GIR_ACCESS_NONE);
    CHECK(gir_module_get(module, imported_img)->construct_image.is_imported);
    CHECK(operands_equal(
        gir_module_get(module, imported_img),
        6,
        (GirValueId[]){
            gir_module_get(module, imported_img)->construct_image.extent,
            gir_module_get(module, imported_img)->construct_image.base_level,
            gir_module_get(module, imported_img)->construct_image.level_count,
            gir_module_get(module, imported_img)->construct_image.base_layer,
            gir_module_get(module, imported_img)->construct_image.layer_count,
            gir_module_get(module, imported_img)->construct_image.initial_access,
        }
    ));

    const GirValueId view = gir_whole(module, image);
    CHECK(operands_equal(gir_module_get(module, view), 1, &image));

    const GirClearValue black = {.color_f32 = {0.0f, 0.0f, 0.0f, 1.0f}};
    const GirValueId clear = gir_clear(module, image, &black);
    const GirValueId color = gir_module_get(module, clear)->clear.color;
    CHECK(operands_equal(gir_module_get(module, clear), 2, (GirValueId[]){image, color}));

    const GirValueId blit = gir_blit(module, view, clear, GIR_FILTER_LINEAR);
    CHECK(operands_equal(gir_module_get(module, blit), 2, (GirValueId[]){view, clear}));
    const GirValueId copy_image = gir_copy_image(module, view, clear);
    CHECK(operands_equal(gir_module_get(module, copy_image), 2, (GirValueId[]){view, clear}));
    const GirValueId resolve = gir_resolve(module, view, clear);
    CHECK(operands_equal(gir_module_get(module, resolve), 2, (GirValueId[]){view, clear}));
    const GirValueId copy_buffer = gir_copy_buffer(module, imported, named_buffer, GIR_NULLPTR);
    CHECK(operands_equal(
        gir_module_get(module, copy_buffer),
        2,
        (GirValueId[]){imported, named_buffer}
    ));
    const GirValueId upload = gir_copy_buffer_to_image(module, imported, image);
    CHECK(operands_equal(gir_module_get(module, upload), 2, (GirValueId[]){imported, image}));
    const GirValueId readback = gir_copy_image_to_buffer(module, image, imported);
    CHECK(operands_equal(gir_module_get(module, readback), 2, (GirValueId[]){image, imported}));
    const GirValueId fill = gir_fill_buffer(module, imported, 0, 0, GIR_WHOLE_SIZE);
    CHECK(operands_equal(gir_module_get(module, fill), 1, &imported));

    const GirValueId update = gir_update_buffer(module, imported, 4, &(u32){1}, 0);
    CHECK(operands_equal(gir_module_get(module, update), 1, &imported));
    const GirValueId bytes = gir_declare_bytes_var(module, "bytes", 8);
    const GirValueId update_from = gir_update_buffer_from(module, imported, bytes, 0);
    CHECK(operands_equal(gir_module_get(module, update_from), 2, (GirValueId[]){imported, bytes}));

    const GirValueId access =
        gir_module_get(
            module,
            gir_export_to(module, image, GIR_ACCESS_COPY_READ, GIR_DOMAIN_TRANSFER)
        )
            ->export.access;
    const GirValueId exported =
        gir_export_to(module, image, GIR_ACCESS_COPY_READ, GIR_DOMAIN_TRANSFER);
    CHECK(operands_equal(gir_module_get(module, exported), 2, (GirValueId[]){image, access}));

    const GirExternalSwapchain swapchain = {.handle = 1};
    const GirExtent2D extent = {1, 1};
    const GirValueId acquired =
        gir_acquire_next_image(module, &swapchain, GIR_FORMAT_BGRA8_SRGB, GIR_SAMPLES_1, &extent);
    const GirSwapchainImage *si = &gir_module_get(module, acquired)->swapchain_image;
    CHECK(operands_equal(
        gir_module_get(module, acquired),
        2,
        (GirValueId[]){si->swapchain, si->acquire}
    ));
    CHECK(operands_equal(gir_module_get(module, si->acquire), 1, &si->swapchain));
    const GirIR *variable = gir_module_get(module, si->swapchain);
    CHECK(operands_equal(variable, 1, &variable->variable.name));
    const GirValueId unnamed_var = gir_declare_bool_var(module, GIR_NULLPTR, false);
    CHECK(operands_equal(gir_module_get(module, unnamed_var), 0, GIR_NULLPTR));

    const GirValueId elements[] = {image, clear};
    const GirValueId ty = gir_module_lower_u32(module, 0);
    const GirValueId array = gir_module_lower_array(module, ty, 2, elements);
    CHECK(operands_equal(gir_module_get(module, array), 3, (GirValueId[]){ty, image, clear}));
    const GirValueId empty_array = gir_module_lower_array(module, ty, 0, GIR_NULLPTR);
    CHECK(operands_equal(gir_module_get(module, empty_array), 1, &ty));
    const GirValueId index = gir_module_lower_index(module, array, ty);
    CHECK(operands_equal(gir_module_get(module, index), 2, (GirValueId[]){array, ty}));

    const GirPhiIncoming incoming[] = {{clear, 1}, {image, 2}};
    const GirValueId phi = gir_module_emit_phi(module, 2, incoming);
    CHECK(operands_equal(gir_module_get(module, phi), 2, (GirValueId[]){clear, image}));
    const GirValueId empty_phi = gir_module_emit_phi(module, 0, GIR_NULLPTR);
    CHECK(operands_equal(gir_module_get(module, empty_phi), 0, GIR_NULLPTR));

    const GirValueId branch = gir_module_lower_branch_conditional(module, bytes, 1, 2);
    CHECK(operands_equal(gir_module_get(module, branch), 1, &bytes));

    const GirValueId none[] = {
        gir_module_lower_label(module, 1),
        gir_module_lower_selection_merge(module, 1),
        gir_module_lower_branch(module, 1),
        gir_module_lower_return(module),
        ty,
        gir_module_lower_type(
            module,
            (GirType){GIR_TYPE_KIND_U64, GIR_FORMAT_UNDEFINED, GIR_SAMPLES_1}
        ),
    };
    for (usize i = 0; i < sizeof none / sizeof none[0]; ++i) {
        CHECK(operands_equal(gir_module_get(module, none[i]), 0, GIR_NULLPTR));
    }

    gir_module_free(module);
}

static void
test_operand_cursor(void) {
    GirModule *module = gir_module_new();
    const GirValueId ty = gir_module_lower_u32(module, 0);
    const GirValueId elements[] = {ty, GIR_INVALID_VALUE, ty};
    const GirValueId array = gir_module_lower_array(module, ty, 3, elements);
    const GirIR *ir = gir_module_get(module, array);

    u32 cursor = 0;
    GirValueId operand = GIR_INVALID_VALUE;
    CHECK(gir_ir_next_operand(ir, &cursor, &operand) && operand == ty && cursor == 1);
    CHECK(gir_ir_next_operand(ir, &cursor, &operand) && operand == ty && cursor == 2);
    CHECK(gir_ir_next_operand(ir, &cursor, &operand) && operand == ty && cursor == 4);
    CHECK(!gir_ir_next_operand(ir, &cursor, &operand));
    CHECK(cursor == 4);
    gir_module_free(module);
}

static void
test_resource_effects(void) {
    GirModule *module = gir_module_new();
    const GirImageInfo info = untyped_info();
    const GirValueId image = gir_transient_image(module, &info);
    const GirValueId other = gir_transient_image(module, &info);
    const GirValueId buffer = gir_transient_buffer(module, &(GirBufferInfo){.size = 16});
    const GirValueId staging = gir_transient_buffer(module, &(GirBufferInfo){.size = 16});
    const GirValueId none = GIR_INVALID_VALUE;

    const GirValueId exported =
        gir_export_to(module, buffer, GIR_ACCESS_COPY_READ, GIR_DOMAIN_TRANSFER);
    const GirValueId access = gir_module_get(module, exported)->export.access;
    CHECK(effects_equal(
        gir_module_get(module, exported),
        1,
        (GirResourceEffect[]){{buffer, GIR_ACCESS_EMPTY, access}}
    ));

    const GirClearValue black = {.color_f32 = {0.0f, 0.0f, 0.0f, 1.0f}};
    CHECK(effects_equal(
        gir_module_get(module, gir_clear(module, image, &black)),
        1,
        (GirResourceEffect[]){{image, GIR_ACCESS_CLEAR, none}}
    ));
    CHECK(effects_equal(
        gir_module_get(module, gir_blit(module, image, other, GIR_FILTER_LINEAR)),
        2,
        (
            GirResourceEffect[]
        ){{image, GIR_ACCESS_BLIT_READ, none}, {other, GIR_ACCESS_BLIT_WRITE, none}}
    ));
    CHECK(effects_equal(
        gir_module_get(module, gir_copy_buffer_to_image(module, buffer, image)),
        2,
        (
            GirResourceEffect[]
        ){{buffer, GIR_ACCESS_COPY_READ, none}, {image, GIR_ACCESS_COPY_WRITE, none}}
    ));
    CHECK(effects_equal(
        gir_module_get(module, gir_copy_image_to_buffer(module, image, buffer)),
        2,
        (
            GirResourceEffect[]
        ){{image, GIR_ACCESS_COPY_READ, none}, {buffer, GIR_ACCESS_COPY_WRITE, none}}
    ));
    CHECK(effects_equal(
        gir_module_get(module, gir_copy_buffer(module, buffer, staging, GIR_NULLPTR)),
        2,
        (
            GirResourceEffect[]
        ){{buffer, GIR_ACCESS_COPY_READ, none}, {staging, GIR_ACCESS_COPY_WRITE, none}}
    ));
    CHECK(effects_equal(
        gir_module_get(module, gir_copy_image(module, image, other)),
        2,
        (
            GirResourceEffect[]
        ){{image, GIR_ACCESS_COPY_READ, none}, {other, GIR_ACCESS_COPY_WRITE, none}}
    ));
    CHECK(effects_equal(
        gir_module_get(module, gir_fill_buffer(module, buffer, 0, 0, 4)),
        1,
        (GirResourceEffect[]){{buffer, GIR_ACCESS_CLEAR, none}}
    ));
    CHECK(effects_equal(
        gir_module_get(module, gir_update_buffer(module, buffer, 4, &(u32){1}, 0)),
        1,
        (GirResourceEffect[]){{buffer, GIR_ACCESS_CLEAR, none}}
    ));
    CHECK(effects_equal(
        gir_module_get(module, gir_resolve(module, image, other)),
        2,
        (
            GirResourceEffect[]
        ){{image, GIR_ACCESS_RESOLVE_READ, none}, {other, GIR_ACCESS_RESOLVE_WRITE, none}}
    ));

    CHECK(effects_equal(gir_module_get(module, buffer), 0, GIR_NULLPTR));
    CHECK(effects_equal(gir_module_get(module, access), 0, GIR_NULLPTR));
    CHECK(effects_equal(gir_module_get(module, gir_whole(module, image)), 0, GIR_NULLPTR));

    const GirIR invalid_clear = {
        .kind = GIR_IR_CLEAR,
        .clear = {GIR_INVALID_VALUE, GIR_INVALID_VALUE}
    };
    CHECK(effects_equal(&invalid_clear, 0, GIR_NULLPTR));
    const GirIR invalid_blit = {
        .kind = GIR_IR_BLIT,
        .blit = {GIR_INVALID_VALUE, other, GIR_FILTER_LINEAR}
    };
    CHECK(
        effects_equal(&invalid_blit, 1, (GirResourceEffect[]){{other, GIR_ACCESS_BLIT_WRITE, none}})
    );
    gir_module_free(module);
}

static void
test_resolution(void) {
    GirModule *module = gir_module_new();
    const GirImageInfo info = untyped_info();
    const GirValueId image = gir_transient_image(module, &info);
    const GirSubresource range =
        {.base_level = 1, .level_count = 2, .base_layer = 0, .layer_count = 1};
    const GirValueId view =
        gir_view(module, image, &range, GIR_FORMAT_UNDEFINED, GIR_IMAGE_VIEW_TYPE_AUTO);
    const GirValueId elements[] = {view, image};
    const GirValueId ty = gir_module_lower_u32(module, 0);
    const GirValueId array = gir_module_lower_array(module, ty, 2, elements);
    const GirValueId element = gir_module_lower_index(module, array, ty);
    const GirValueId empty_array = gir_module_lower_array(module, ty, 0, GIR_NULLPTR);

    const GirResourceResolution base = module->resolutions.data[image];
    CHECK(base.root == image && base.base == image && !base.is_through_array);
    CHECK(gir_subresource_is_whole(base.range));

    const GirResourceResolution through_view = module->resolutions.data[view];
    CHECK(through_view.root == image && through_view.base == image);
    CHECK(gir_subresource_equal(through_view.range, range));

    const GirResourceResolution through_array = module->resolutions.data[array];
    CHECK(through_array.root == array);
    CHECK(through_array.base == image);
    CHECK(through_array.is_through_array);
    CHECK(module->resolutions.data[element].root == element);
    CHECK(module->resolutions.data[element].base == image);
    CHECK(module->resolutions.data[element].is_through_array);

    const GirResourceResolution empty = module->resolutions.data[empty_array];
    CHECK(empty.root == empty_array && empty.base == GIR_INVALID_VALUE && !empty.is_through_array);
    CHECK(module->resolutions.data[ty].root == ty);
    CHECK(module->resolutions.data[ty].base == GIR_INVALID_VALUE);

    const GirIR forward = {.kind = GIR_IR_VIEW, .view = {.image = 99, .range = range}};
    const GirResourceResolution unresolved = gir_ir_resolution_for(5, &forward, GIR_NULLPTR);
    CHECK(unresolved.root == 99 && unresolved.base == GIR_INVALID_VALUE);
    CHECK(gir_subresource_equal(unresolved.range, range));
    gir_module_free(module);
}

static void
test_pass_instructions(void) {
    const GirIR draw_placeholder = {.kind = GIR_IR_DRAW};
    const GirAttachment attachments[] = {{10, 11}, {12, 13}};
    const GirAttachmentClear clears[] = {{0, 14}};
    const GirIR begin_rendering = {
        .kind = GIR_IR_BEGIN_RENDERING,
        .begin_rendering = {
            .attachments_len = 2,
            .attachments = attachments,
            .clears_len = 1,
            .clears = clears,
            .render_area = 15,
            .name = 16,
        },
    };
    CHECK(operands_equal(&begin_rendering, 7, (GirValueId[]){10, 11, 12, 13, 14, 15, 16}));
    CHECK(effects_equal(
        &begin_rendering,
        2,
        (GirResourceEffect[]){{10, GIR_ACCESS_EMPTY, 11}, {12, GIR_ACCESS_EMPTY, 13}}
    ));

    const GirIR unnamed_rendering = {
        .kind = GIR_IR_BEGIN_RENDERING,
        .begin_rendering = {
            .attachments_len = 1,
            .attachments = attachments,
            .render_area = GIR_INVALID_VALUE,
            .name = GIR_INVALID_VALUE,
        },
    };
    CHECK(operands_equal(&unnamed_rendering, 2, (GirValueId[]){10, 11}));

    const GirIR begin_compute = {
        .kind = GIR_IR_BEGIN_COMPUTE,
        .begin_compute = {.attachments_len = 2, .attachments = attachments, .name = 17},
    };
    CHECK(operands_equal(&begin_compute, 5, (GirValueId[]){10, 11, 12, 13, 17}));
    CHECK(effects_equal(
        &begin_compute,
        2,
        (GirResourceEffect[]){{10, GIR_ACCESS_EMPTY, 11}, {12, GIR_ACCESS_EMPTY, 13}}
    ));

    const GirIR bind = {.kind = GIR_IR_BIND_PIPELINE, .bind_pipeline = {.pass = 1}};
    CHECK(operands_equal(&bind, 1, (GirValueId[]){1}));
    CHECK(effects_equal(&bind, 0, GIR_NULLPTR));
    const GirIR end_rendering = {.kind = GIR_IR_END_RENDERING, .end_rendering = {.pass = 2}};
    CHECK(operands_equal(&end_rendering, 1, (GirValueId[]){2}));
    const GirIR end_compute = {.kind = GIR_IR_END_COMPUTE, .end_compute = {.pass = 3}};
    CHECK(operands_equal(&end_compute, 1, (GirValueId[]){3}));
    const GirIR result = {
        .kind = GIR_IR_PASS_RESULT,
        .pass_result = {.completion = 4, .resource = 5}
    };
    CHECK(operands_equal(&result, 2, (GirValueId[]){4, 5}));
    CHECK(effects_equal(&result, 0, GIR_NULLPTR));
    CHECK(gir_ir_underlying_object(&result).kind == GIR_UNDERLYING_FORWARDS);
    CHECK(gir_ir_underlying_object(&result).next == 5);
    CHECK(gir_ir_underlying_object(&draw_placeholder).kind == GIR_UNDERLYING_NONE);

    GirIR state = {.kind = GIR_IR_SET_STATE, .set_state = {.pass = 6}};
    state.set_state.change.kind = GIR_STATE_PRIMITIVE_TOPOLOGY;
    CHECK(operands_equal(&state, 1, (GirValueId[]){6}));
    state.set_state.change.kind = GIR_STATE_PUSH_FROM;
    state.set_state.change.push_from.source = 7;
    CHECK(operands_equal(&state, 2, (GirValueId[]){7, 6}));
    state.set_state.change.kind = GIR_STATE_PUSH_ADDRESS;
    state.set_state.change.push_address.buffer = 8;
    CHECK(operands_equal(&state, 2, (GirValueId[]){8, 6}));

    const GirIR vertices = {
        .kind = GIR_IR_BIND_VERTEX_BUFFERS,
        .bind_vertex_buffers = {.pass = 9, .buffers = 10, .offsets = 11},
    };
    CHECK(operands_equal(&vertices, 3, (GirValueId[]){10, 11, 9}));
    CHECK(effects_equal(
        &vertices,
        1,
        (GirResourceEffect[]){{10, GIR_ACCESS_ATTRIBUTE_READ, GIR_INVALID_VALUE}}
    ));
    const GirIR indices = {
        .kind = GIR_IR_BIND_INDEX_BUFFER,
        .bind_index_buffer = {.pass = 9, .buffer = 12},
    };
    CHECK(operands_equal(&indices, 2, (GirValueId[]){12, 9}));
    CHECK(effects_equal(
        &indices,
        1,
        (GirResourceEffect[]){{12, GIR_ACCESS_INDEX_READ, GIR_INVALID_VALUE}}
    ));

    GirIR write = {
        .kind = GIR_IR_WRITE_DESCRIPTOR,
        .write_descriptor = {
            .pass = 20,
            .descriptor =
                {
                    .kind = GIR_DESCRIPTOR_KIND_COMBINED_IMAGE_SAMPLER,
                    .image = 21,
                    .buffer = GIR_INVALID_VALUE,
                },
            .access = 22,
        },
    };
    CHECK(operands_equal(&write, 3, (GirValueId[]){21, 22, 20}));
    CHECK(effects_equal(&write, 1, (GirResourceEffect[]){{21, GIR_ACCESS_EMPTY, 22}}));
    write.write_descriptor.descriptor = (GirDescriptor){
        .kind = GIR_DESCRIPTOR_KIND_SAMPLER,
        .image = GIR_INVALID_VALUE,
        .buffer = GIR_INVALID_VALUE
    };
    CHECK(operands_equal(&write, 2, (GirValueId[]){22, 20}));
    CHECK(effects_equal(&write, 0, GIR_NULLPTR));
    write.write_descriptor.descriptor = (GirDescriptor){
        .kind = GIR_DESCRIPTOR_KIND_BUFFER,
        .image = GIR_INVALID_VALUE,
        .buffer = 23
    };
    CHECK(operands_equal(&write, 3, (GirValueId[]){23, 22, 20}));
    CHECK(effects_equal(&write, 1, (GirResourceEffect[]){{23, GIR_ACCESS_EMPTY, 22}}));

    const GirIR draw = {
        .kind = GIR_IR_DRAW,
        .draw = {
            .pass = 30,
            .vertex_count = 31,
            .instance_count = 32,
            .first_vertex = 33,
            .first_instance = 34
        },
    };
    CHECK(operands_equal(&draw, 5, (GirValueId[]){31, 32, 33, 34, 30}));
    CHECK(effects_equal(&draw, 0, GIR_NULLPTR));
    const GirIR indexed = {
        .kind = GIR_IR_DRAW_INDEXED,
        .draw_indexed = {
            .pass = 30,
            .index_count = 31,
            .instance_count = 32,
            .first_index = 33,
            .vertex_offset = 34,
            .first_instance = 35,
        },
    };
    CHECK(operands_equal(&indexed, 6, (GirValueId[]){31, 32, 33, 34, 35, 30}));
    const GirIR mesh = {
        .kind = GIR_IR_DRAW_MESH_TASKS,
        .draw_mesh_tasks = {.pass = 30, .x = 31, .y = 32, .z = 33},
    };
    CHECK(operands_equal(&mesh, 4, (GirValueId[]){31, 32, 33, 30}));

    GirIR indirect = {
        .kind = GIR_IR_DRAW_INDIRECT,
        .draw_indirect = {
            .pass = 30,
            .buffer = 40,
            .count = {.fixed = 41, .buffer = GIR_INVALID_VALUE, .max = GIR_INVALID_VALUE},
        },
    };
    CHECK(operands_equal(&indirect, 3, (GirValueId[]){40, 41, 30}));
    CHECK(effects_equal(
        &indirect,
        1,
        (GirResourceEffect[]){{40, GIR_ACCESS_INDIRECT_READ, GIR_INVALID_VALUE}}
    ));
    indirect.draw_indirect.count =
        (GirDrawCount){.fixed = GIR_INVALID_VALUE, .buffer = 42, .max = 43};
    CHECK(operands_equal(&indirect, 4, (GirValueId[]){40, 42, 43, 30}));
    CHECK(effects_equal(
        &indirect,
        2,
        (GirResourceEffect[]){
            {40, GIR_ACCESS_INDIRECT_READ, GIR_INVALID_VALUE},
            {42, GIR_ACCESS_INDIRECT_READ, GIR_INVALID_VALUE},
        }
    ));
    GirIR mesh_indirect = {
        .kind = GIR_IR_DRAW_MESH_TASKS_INDIRECT,
        .draw_mesh_tasks_indirect = {
            .pass = 30,
            .buffer = 40,
            .count = {.fixed = GIR_INVALID_VALUE, .buffer = 42, .max = 43},
        },
    };
    CHECK(operands_equal(&mesh_indirect, 4, (GirValueId[]){40, 42, 43, 30}));
    CHECK(effects_equal(
        &mesh_indirect,
        2,
        (GirResourceEffect[]){
            {40, GIR_ACCESS_INDIRECT_READ, GIR_INVALID_VALUE},
            {42, GIR_ACCESS_INDIRECT_READ, GIR_INVALID_VALUE},
        }
    ));

    GirIR dispatch = {
        .kind = GIR_IR_DISPATCH,
        .dispatch = {
            .pass = 50,
            .size = {
                .kind = GIR_DISPATCH_SIZE_GROUPS,
                .x = 51,
                .y = 52,
                .z = 53,
                .resource = GIR_INVALID_VALUE
            },
        },
    };
    CHECK(operands_equal(&dispatch, 4, (GirValueId[]){51, 52, 53, 50}));
    CHECK(effects_equal(&dispatch, 0, GIR_NULLPTR));
    CHECK(!(gir_ir_side_effects(&dispatch) & (GIR_SIDE_EFFECT_READ | GIR_SIDE_EFFECT_SYNC)));
    dispatch.dispatch.size = (GirDispatchSize){
        .kind = GIR_DISPATCH_SIZE_INDIRECT,
        .x = GIR_INVALID_VALUE,
        .y = GIR_INVALID_VALUE,
        .z = GIR_INVALID_VALUE,
        .resource = 54,
    };
    CHECK(operands_equal(&dispatch, 2, (GirValueId[]){54, 50}));
    CHECK(effects_equal(
        &dispatch,
        1,
        (GirResourceEffect[]){{54, GIR_ACCESS_INDIRECT_READ, GIR_INVALID_VALUE}}
    ));
    CHECK(gir_ir_side_effects(&dispatch) & GIR_SIDE_EFFECT_READ);
    CHECK(gir_ir_side_effects(&dispatch) & GIR_SIDE_EFFECT_SYNC);
    dispatch.dispatch.size.kind = GIR_DISPATCH_SIZE_INVOCATIONS_PER_PIXEL;
    CHECK(effects_equal(&dispatch, 0, GIR_NULLPTR));
}

static void
test_extended_instruction_queries(void) {
    const GirIR build = {
        .kind = GIR_IR_BUILD_ACCELERATION_STRUCTURES,
        .build_acceleration_structures = {
            .builds = 60,
            .resources_len = 2,
            .resources = (GirAttachment[]){{61, 62}, {63, 64}},
        },
    };
    CHECK(operands_equal(&build, 5, (GirValueId[]){60, 61, 62, 63, 64}));
    CHECK(effects_equal(
        &build,
        2,
        (GirResourceEffect[]){{61, GIR_ACCESS_EMPTY, 62}, {63, GIR_ACCESS_EMPTY, 64}}
    ));
    CHECK(gir_ir_underlying_object(&build).kind == GIR_UNDERLYING_NONE);

    const GirIR empty_build = {
        .kind = GIR_IR_BUILD_ACCELERATION_STRUCTURES,
        .build_acceleration_structures = {.builds = 60},
    };
    CHECK(operands_equal(&empty_build, 1, (GirValueId[]){60}));
    CHECK(effects_equal(&empty_build, 0, GIR_NULLPTR));

    const GirIR properties = {
        .kind = GIR_IR_WRITE_ACCELERATION_STRUCTURE_PROPERTIES,
        .write_acceleration_structure_properties = {.source = 65, .queries = 66},
    };
    CHECK(operands_equal(&properties, 2, (GirValueId[]){65, 66}));
    CHECK(effects_equal(
        &properties,
        1,
        (GirResourceEffect[]){{65, GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_READ, GIR_INVALID_VALUE}}
    ));
    CHECK(gir_ir_underlying_object(&properties).kind == GIR_UNDERLYING_FORWARDS);
    CHECK(gir_ir_underlying_object(&properties).next == 65);

    const GirIR copy = {
        .kind = GIR_IR_COPY_ACCELERATION_STRUCTURE,
        .copy_acceleration_structure = {.src = 67, .dst = 68},
    };
    CHECK(operands_equal(&copy, 2, (GirValueId[]){67, 68}));
    CHECK(effects_equal(
        &copy,
        2,
        (GirResourceEffect[]){
            {67, GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_READ, GIR_INVALID_VALUE},
            {68, GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_WRITE, GIR_INVALID_VALUE},
        }
    ));
    CHECK(gir_ir_underlying_object(&copy).kind == GIR_UNDERLYING_FORWARDS);
    CHECK(gir_ir_underlying_object(&copy).next == 68);

    const GirIR pool = {.kind = GIR_IR_CONSTRUCT_QUERY_POOL};
    CHECK(operands_equal(&pool, 0, GIR_NULLPTR));
    CHECK(effects_equal(&pool, 0, GIR_NULLPTR));
    CHECK(gir_ir_underlying_object(&pool).kind == GIR_UNDERLYING_NONE);

    GirIR call = {
        .kind = GIR_IR_CALL_OPAQUE,
        .call_opaque = {.pass = 70, .body = 71, .context = {.pipeline = 4}}
    };
    CHECK(operands_equal(&call, 2, (GirValueId[]){71, 70}));
    CHECK(effects_equal(&call, 0, GIR_NULLPTR));
    CHECK(gir_ir_pipeline_of(&call) == &call.call_opaque.context.pipeline);
    CHECK(*gir_ir_pipeline_of(&call) == 4);

    GirIR trace = {
        .kind = GIR_IR_TRACE_RAYS,
        .trace_rays = {.pass = 72, .width = 73, .height = 74, .depth = 75, .pipeline = 5},
    };
    CHECK(operands_equal(&trace, 4, (GirValueId[]){73, 74, 75, 72}));
    CHECK(effects_equal(&trace, 0, GIR_NULLPTR));
    CHECK(gir_ir_pipeline_of(&trace) == &trace.trace_rays.pipeline);
    CHECK(*gir_ir_pipeline_of(&trace) == 5);

    const GirIR variable = {
        .kind = GIR_IR_VARIABLE,
        .variable = {.kind = {.tag = GIR_VARIABLE_TAG_CALLBACK}, .name = 76},
    };
    CHECK(operands_equal(&variable, 1, (GirValueId[]){76}));
    CHECK(gir_ir_side_effects(&variable) == GIR_SIDE_EFFECT_EMPTY);
    CHECK(gir_ir_underlying_object(&variable).kind == GIR_UNDERLYING_NONE);
}

static void
test_acceleration_structure_resolution(void) {
    GirModule *module = gir_module_new();
    const GirValueId backing = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirValueId other = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirValueId pool = gir_transient_query_pool(module, GIR_QUERY_TYPE_TIMESTAMP, 2);
    const GirExternalAccelerationStructure structure = {.handle = 1};

    const GirValueId written =
        gir_write_acceleration_structure_properties(module, backing, &structure, pool, 0);
    CHECK(written != backing);
    CHECK(gir_module_resource_root(module, written) == backing);
    CHECK(gir_module_is_buffer(module, written));

    const GirValueId copied = gir_copy_acceleration_structure(
        module,
        written,
        other,
        &structure,
        &structure,
        GIR_ACCELERATION_STRUCTURE_COPY_MODE_CLONE
    );
    CHECK(copied != other);
    CHECK(gir_module_resource_root(module, copied) == other);
    CHECK(gir_module_resolve_resource(module, copied) == gir_module_get(module, other));
    gir_module_free(module);
}

static void
test_pipeline_of(void) {
    GirIR draw = {.kind = GIR_IR_DRAW, .draw = {.context = {.pipeline = 5}}};
    CHECK(
        gir_ir_pipeline_of(&draw) == &draw.draw.context.pipeline && *gir_ir_pipeline_of(&draw) == 5
    );
    GirIR indexed = {.kind = GIR_IR_DRAW_INDEXED, .draw_indexed = {.context = {.pipeline = 6}}};
    CHECK(*gir_ir_pipeline_of(&indexed) == 6);
    GirIR indirect = {.kind = GIR_IR_DRAW_INDIRECT, .draw_indirect = {.context = {.pipeline = 7}}};
    CHECK(*gir_ir_pipeline_of(&indirect) == 7);
    GirIR mesh = {.kind = GIR_IR_DRAW_MESH_TASKS, .draw_mesh_tasks = {.context = {.pipeline = 8}}};
    CHECK(*gir_ir_pipeline_of(&mesh) == 8);
    GirIR mesh_indirect = {
        .kind = GIR_IR_DRAW_MESH_TASKS_INDIRECT,
        .draw_mesh_tasks_indirect = {.context = {.pipeline = 9}},
    };
    CHECK(*gir_ir_pipeline_of(&mesh_indirect) == 9);
    GirIR dispatch = {.kind = GIR_IR_DISPATCH, .dispatch = {.pipeline = 10}};
    CHECK(*gir_ir_pipeline_of(&dispatch) == 10);

    const GirIR bind = {.kind = GIR_IR_BIND_PIPELINE, .bind_pipeline = {.pipeline = 11}};
    CHECK(gir_ir_pipeline_of(&bind) == GIR_NULLPTR);
    const GirIR begin = {.kind = GIR_IR_BEGIN_RENDERING};
    CHECK(gir_ir_pipeline_of(&begin) == GIR_NULLPTR);
}

static void
test_descriptor_helpers(void) {
    GirDescriptor image = {
        .kind = GIR_DESCRIPTOR_KIND_IMAGE,
        .image = 1,
        .buffer = GIR_INVALID_VALUE
    };
    GirValueId id;
    CHECK(gir_descriptor_image_value(&image, &id) && id == 1);
    CHECK(!gir_descriptor_buffer_value(&image, &id));
    CHECK(gir_descriptor_resource(&image, &id) && id == 1);
    CHECK(gir_descriptor_supports_type(&image, GIR_DESCRIPTOR_TYPE_SAMPLED_IMAGE));
    CHECK(gir_descriptor_supports_type(&image, GIR_DESCRIPTOR_TYPE_STORAGE_IMAGE));
    CHECK(gir_descriptor_supports_type(&image, GIR_DESCRIPTOR_TYPE_INPUT_ATTACHMENT));
    CHECK(!gir_descriptor_supports_type(&image, GIR_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER));
    CHECK(!gir_descriptor_supports_type(&image, GIR_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE));

    GirDescriptor combined = {
        .kind = GIR_DESCRIPTOR_KIND_COMBINED_IMAGE_SAMPLER,
        .image = 2,
        .buffer = GIR_INVALID_VALUE,
    };
    CHECK(gir_descriptor_image_value(&combined, &id) && id == 2);
    CHECK(gir_descriptor_supports_type(&combined, GIR_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER));
    CHECK(!gir_descriptor_supports_type(&combined, GIR_DESCRIPTOR_TYPE_SAMPLED_IMAGE));

    GirDescriptor sampler = {
        .kind = GIR_DESCRIPTOR_KIND_SAMPLER,
        .image = GIR_INVALID_VALUE,
        .buffer = GIR_INVALID_VALUE,
    };
    CHECK(!gir_descriptor_image_value(&sampler, &id));
    CHECK(!gir_descriptor_resource(&sampler, &id));
    CHECK(gir_descriptor_supports_type(&sampler, GIR_DESCRIPTOR_TYPE_SAMPLER));
    CHECK(!gir_descriptor_supports_type(&sampler, GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER));

    GirDescriptor texel = {
        .kind = GIR_DESCRIPTOR_KIND_TEXEL_BUFFER,
        .image = GIR_INVALID_VALUE,
        .buffer = 3
    };
    CHECK(gir_descriptor_buffer_value(&texel, &id) && id == 3);
    CHECK(gir_descriptor_supports_type(&texel, GIR_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER));
    CHECK(gir_descriptor_supports_type(&texel, GIR_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER));
    CHECK(!gir_descriptor_supports_type(&texel, GIR_DESCRIPTOR_TYPE_UNIFORM_BUFFER));

    GirDescriptor buffer = {
        .kind = GIR_DESCRIPTOR_KIND_BUFFER,
        .image = GIR_INVALID_VALUE,
        .buffer = 4
    };
    CHECK(gir_descriptor_resource(&buffer, &id) && id == 4);
    CHECK(gir_descriptor_supports_type(&buffer, GIR_DESCRIPTOR_TYPE_UNIFORM_BUFFER));
    CHECK(gir_descriptor_supports_type(&buffer, GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER));
    CHECK(!gir_descriptor_supports_type(&buffer, GIR_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER));
}

static void
test_scaled(void) {
    CHECK(gir_scaled(64, 1.0f) == 64);
    CHECK(gir_scaled(65, 0.5f) == 33);
    CHECK(gir_scaled(33, 2.0f) == 66);
    CHECK(gir_scaled(1, 0.25f) == 1);
    CHECK(gir_scaled(100, 0.0f) == 0);
    CHECK(gir_scaled(100, -1.0f) == 0);
    CHECK(gir_scaled(0xffffffffu, 2.0f) == 0xffffffffu);
}

int
main(void) {
    test_subresource();
    test_side_effects();
    test_underlying_object();
    test_operands();
    test_operand_cursor();
    test_resource_effects();
    test_resolution();
    test_pass_instructions();
    test_pipeline_of();
    test_extended_instruction_queries();
    test_acceleration_structure_resolution();
    test_descriptor_helpers();
    test_scaled();

    return gir_test_failed;
}
