#include "gir_module.h"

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
        {GIR_IR_LABEL, GIR_SIDE_EFFECT_CONTROL},
        {GIR_IR_SELECTION_MERGE, GIR_SIDE_EFFECT_CONTROL},
        {GIR_IR_PHI, GIR_SIDE_EFFECT_CONTROL},
        {GIR_IR_BRANCH, GIR_SIDE_EFFECT_CONTROL | GIR_SIDE_EFFECT_TERMINATOR},
        {GIR_IR_BRANCH_CONDITIONAL, GIR_SIDE_EFFECT_CONTROL | GIR_SIDE_EFFECT_TERMINATOR},
        {GIR_IR_RETURN, GIR_SIDE_EFFECT_CONTROL | GIR_SIDE_EFFECT_TERMINATOR},
    };
    CHECK(sizeof cases / sizeof cases[0] == GIR_IR_PHI + 1);
    for (usize i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        const GirIR ir = {.kind = cases[i].kind};
        const GIR_BOOL is_terminator = cases[i].expected & GIR_SIDE_EFFECT_TERMINATOR;
        CHECK(gir_ir_side_effects(&ir) == cases[i].expected);
        CHECK(gir_ir_is_terminator(&ir) == is_terminator);
        CHECK(!gir_ir_opens_region(&ir));
        CHECK(!gir_ir_closes_region(&ir));
        CHECK(!gir_ir_is_barrier(&ir));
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
    const GirValueId bytes =
        gir_module_declare_var(module, (GirVariableKind){GIR_VARIABLE_TAG_BYTES, 8}, "bytes");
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
    const GirValueId unnamed_var =
        gir_module_declare_var(module, (GirVariableKind){GIR_VARIABLE_TAG_BOOL, 0}, GIR_NULLPTR);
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

int
main(void) {
    test_subresource();
    test_side_effects();
    test_underlying_object();
    test_operands();
    test_operand_cursor();
    test_resource_effects();
    test_resolution();

    return gir_test_failed;
}
