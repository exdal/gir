#include "gir_module.h"

#include "test.h"
#include <string.h>

static GirImageInfo
untyped_info(void) {
    return (GirImageInfo){
        .extent = {64, 32, 1},
        .format = GIR_FORMAT_RGBA8_SRGB,
        .image_type = GIR_IMAGE_TYPE_2D,
        .mip_levels = 1,
        .array_layers = 1,
        .samples = GIR_SAMPLES_1,
        .location = GIR_MEMORY_LOCATION_GPU_ONLY,
    };
}

static GirValueId
default_image(GirModule *module) {
    const GirImageInfo info = untyped_info();
    return gir_transient_image(module, &info);
}

static GirImage
imported_image(void) {
    return (GirImage){
        .external = {.handle = 7, .view = 8},
        .extent = {64, 32, 1},
        .format = GIR_FORMAT_RGBA8_SRGB,
        .samples = GIR_SAMPLES_1,
        .image_type = GIR_IMAGE_TYPE_2D,
        .view_type = GIR_IMAGE_VIEW_TYPE_2D,
        .usage = GIR_IMAGE_USAGE_SAMPLED,
        .base_level = 1,
        .level_count = 3,
        .base_layer = 2,
        .layer_count = 4,
    };
}

static usize
program_index(const GirProgram *program, GirValueId id) {
    for (usize i = 0; i < program->instructions_len; ++i) {
        if (program->instructions[i] == id) {
            return i;
        }
    }

    return ~(usize)0;
}

static usize
program_count(const GirModule *module, const GirProgram *program, GirIRKind kind) {
    usize count = 0;
    for (usize i = 0; i < program->instructions_len; ++i) {
        count += gir_module_get(module, program->instructions[i])->kind == kind;
    }

    return count;
}

static GIR_BOOL
is_u32_constant(const GirModule *module, GirValueId id, u32 value) {
    const GirIR *ir = gir_module_get(module, id);
    return ir->kind == GIR_IR_CONST && ir->constant.kind == GIR_CONST_U32 &&
           ir->constant.u32 == value;
}

static void
test_interning(void) {
    GirModule *module = gir_module_new();
    const GirValueId a = gir_module_lower_u32(module, 5);
    CHECK(gir_module_lower_u32(module, 5) == a);
    CHECK(gir_module_lower_i32(module, 5) != a);
    CHECK(gir_module_lower_u32(module, 6) != a);
    CHECK(gir_module_lower_u64(module, 5) != a);
    CHECK(module->instructions.len == 4);

    const GirType buffer = {GIR_TYPE_KIND_BUFFER, GIR_FORMAT_UNDEFINED, GIR_SAMPLES_1};
    const GirValueId ty = gir_module_lower_type(module, buffer);
    CHECK(gir_module_lower_type(module, buffer) == ty);
    CHECK(gir_module_lower_type(module, (GirType){GIR_TYPE_KIND_U64, 0, GIR_SAMPLES_1}) != ty);
    const GirType image = {GIR_TYPE_KIND_IMAGE, GIR_FORMAT_RGBA8_UNORM, GIR_SAMPLES_1};
    const GirValueId image_ty = gir_module_lower_type(module, image);
    CHECK(gir_module_lower_type(module, image) == image_ty);
    CHECK(
        gir_module_lower_type(module, (GirType){GIR_TYPE_KIND_IMAGE, 0, GIR_SAMPLES_1}) != image_ty
    );
    CHECK(
        gir_module_lower_type(
            module,
            (GirType){GIR_TYPE_KIND_IMAGE, GIR_FORMAT_RGBA8_UNORM, GIR_SAMPLES_4}
        ) != image_ty
    );

    const GirStringId name = gir_module_intern_string(module, "name");
    CHECK(gir_module_intern_string(module, "name") == name);
    CHECK(gir_module_intern_string(module, "other") != name);
    CHECK(strcmp(gir_module_get_string(module, name), "name") == 0);
    CHECK(gir_module_lower_str(module, "name") == gir_module_lower_str(module, "name"));
    CHECK(gir_module_lower_str(module, "name") != gir_module_lower_str(module, "other"));
    CHECK(gir_module_lower_name(module, GIR_NULLPTR) == GIR_INVALID_VALUE);
    CHECK(gir_module_lower_name(module, "") == GIR_INVALID_VALUE);
    CHECK(gir_module_lower_name(module, "name") == gir_module_lower_str(module, "name"));

    const GirExtent3D extent = {1, 2, 3};
    const GirValueId extent_id = gir_module_lower_extent_3d(module, extent);
    CHECK(gir_module_lower_extent_3d(module, extent) == extent_id);
    CHECK(gir_module_lower_extent_3d(module, (GirExtent3D){1, 2, 4}) != extent_id);

    const GirValueId access = gir_module_lower_access(module, GIR_ACCESS_COPY_READ);
    CHECK(gir_module_lower_access(module, GIR_ACCESS_COPY_READ) == access);
    CHECK(gir_module_lower_access(module, GIR_ACCESS_COPY_WRITE) != access);
    CHECK(gir_module_resolve_access(module, access) == GIR_ACCESS_COPY_READ);

    const GirClearValue black = {.color_f32 = {0.0f, 0.0f, 0.0f, 1.0f}};
    const GirClearValue white = {.color_f32 = {1.0f, 1.0f, 1.0f, 1.0f}};
    const GirClearValue integer = {.color_u32 = {0, 0, 0, 1}};
    const GirValueId clear = gir_module_lower_clear(module, &black);
    CHECK(gir_module_lower_clear(module, &black) == clear);
    CHECK(gir_module_lower_clear(module, &white) != clear);
    CHECK(gir_module_lower_clear(module, &integer) != clear);
    gir_module_free(module);
}

static void
test_transient_buffer(void) {
    GirModule *module = gir_module_new();
    gir_module_lower_label(module, 0);
    const GirBufferInfo info = {
        .size = GIR_GB(5),
        .usage = GIR_BUFFER_USAGE_STORAGE,
        .location = GIR_MEMORY_LOCATION_CPU_TO_GPU,
        .name = "upload",
    };
    const GirValueId buffer = gir_transient_buffer(module, &info);
    const GirValueId root =
        gir_export_to(module, buffer, GIR_ACCESS_COPY_READ, GIR_DOMAIN_TRANSFER);
    gir_module_lower_return(module);

    const GirIR *ir = gir_module_get(module, buffer);
    CHECK(ir->kind == GIR_IR_CONSTRUCT_BUFFER);
    if (ir->kind != GIR_IR_CONSTRUCT_BUFFER) {
        gir_module_free(module);
        return;
    }

    const GirConstructBuffer *construct = &ir->construct_buffer;
    CHECK(gir_ir_underlying_object(ir).kind == GIR_UNDERLYING_BASE);
    CHECK(!construct->is_imported);
    CHECK(construct->usage == info.usage);
    CHECK(construct->location == info.location);
    const GirIR *name = gir_module_get(module, construct->name);
    CHECK(name->kind == GIR_IR_CONST && name->constant.kind == GIR_CONST_STRING);
    CHECK(strcmp(gir_module_get_string(module, name->constant.string), info.name) == 0);

    const GirIR *size = gir_module_get(module, construct->size);
    const GirIR *initial_access = gir_module_get(module, construct->initial_access);
    CHECK(size->kind == GIR_IR_CONST);
    CHECK(size->constant.kind == GIR_CONST_U64);
    CHECK(size->constant.u64 == info.size);
    CHECK(initial_access->kind == GIR_IR_CONST);
    CHECK(initial_access->constant.kind == GIR_CONST_ACCESS);
    CHECK(initial_access->constant.access == GIR_ACCESS_NONE);
    CHECK(gir_module_is_buffer(module, buffer));
    CHECK(!gir_module_is_image(module, buffer));

    const GirBufferInfo unnamed = {.size = 4};
    const GirIR *unnamed_ir = gir_module_get(module, gir_transient_buffer(module, &unnamed));
    CHECK(unnamed_ir->construct_buffer.name == GIR_INVALID_VALUE);

    GirProgram *program = gir_module_compile(module, 1, &root);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        u32 entry_index;
        CHECK(gir_program_label_index(program, 0, &entry_index));
        CHECK(entry_index == 6);
        CHECK(program->instructions[entry_index + 1] == root);
        CHECK(program_index(program, buffer) < entry_index);
        CHECK(program_index(program, construct->size) < program_index(program, buffer));
        CHECK(program_index(program, construct->name) < program_index(program, buffer));
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_import_buffer(void) {
    GirModule *module = gir_module_new();
    const GirBuffer imported = {
        .external = {.handle = 11, .driver_data = 12},
        .offset = 16,
        .size = 256
    };
    const GirValueId buffer = gir_import_buffer(module, &imported, GIR_ACCESS_COMPUTE_READ);
    const GirIR *ir = gir_module_get(module, buffer);
    CHECK(ir->kind == GIR_IR_CONSTRUCT_BUFFER);
    CHECK(ir->construct_buffer.is_imported);
    CHECK(ir->construct_buffer.buffer.external.handle == 11);
    CHECK(ir->construct_buffer.buffer.external.driver_data == 12);
    CHECK(ir->construct_buffer.buffer.offset == 16);
    CHECK(ir->construct_buffer.buffer.size == 256);
    CHECK(ir->construct_buffer.location == GIR_MEMORY_LOCATION_UNKNOWN);
    CHECK(ir->construct_buffer.name == GIR_INVALID_VALUE);
    CHECK(gir_module_get(module, ir->construct_buffer.size)->constant.u64 == 256);
    CHECK(
        gir_module_resolve_access(module, ir->construct_buffer.initial_access) ==
        GIR_ACCESS_COMPUTE_READ
    );

    gir_set_name(module, buffer, "named");
    const GirIR *named = gir_module_get(module, buffer);
    CHECK(
        strcmp(
            gir_module_get_string(
                module,
                gir_module_get(module, named->construct_buffer.name)->constant.string
            ),
            "named"
        ) == 0
    );
    gir_set_name(module, buffer, "");
    CHECK(gir_module_get(module, buffer)->construct_buffer.name == GIR_INVALID_VALUE);

    const GirValueId access = gir_module_lower_access(module, GIR_ACCESS_NONE);
    const usize before = module->instructions.len;
    CHECK(gir_set_name(module, access, "ignored") == access);
    CHECK(module->instructions.len == before);
    gir_module_free(module);
}

static void
test_transient_image(void) {
    GirModule *module = gir_module_new();
    GirImageInfo info = untyped_info();
    info.mip_levels = 3;
    info.array_layers = 2;
    info.usage = GIR_IMAGE_USAGE_SAMPLED;
    info.flags = GIR_IMAGE_MUTABLE_FORMAT;
    info.name = "target";
    const GirFormat view_formats[] = {GIR_FORMAT_RGBA8_UNORM};
    info.view_formats_len = 1;
    info.view_formats = view_formats;

    const GirValueId image = gir_transient_image(module, &info);
    const GirIR *ir = gir_module_get(module, image);
    CHECK(ir->kind == GIR_IR_CONSTRUCT_IMAGE);
    if (ir->kind != GIR_IR_CONSTRUCT_IMAGE) {
        gir_module_free(module);
        return;
    }

    const GirConstructImage *construct = &ir->construct_image;
    CHECK(!construct->is_imported);
    CHECK(construct->format == info.format);
    CHECK(construct->samples == GIR_SAMPLES_1);
    CHECK(construct->usage == GIR_IMAGE_USAGE_SAMPLED);
    CHECK(construct->flags == GIR_IMAGE_MUTABLE_FORMAT);
    CHECK(construct->image_type == GIR_IMAGE_TYPE_2D);
    CHECK(construct->view_type == GIR_IMAGE_VIEW_TYPE_2D_ARRAY);
    CHECK(construct->view_formats_len == 1);
    CHECK(construct->view_formats != view_formats);
    CHECK(construct->view_formats[0] == GIR_FORMAT_RGBA8_UNORM);
    CHECK(is_u32_constant(module, construct->base_level, 0));
    CHECK(is_u32_constant(module, construct->level_count, 3));
    CHECK(is_u32_constant(module, construct->base_layer, 0));
    CHECK(is_u32_constant(module, construct->layer_count, 2));
    const GirIR *extent = gir_module_get(module, construct->extent);
    CHECK(extent->constant.kind == GIR_CONST_EXTENT_3D);
    CHECK(extent->constant.extent3d.width == 64 && extent->constant.extent3d.height == 32);
    CHECK(gir_module_resolve_access(module, construct->initial_access) == GIR_ACCESS_NONE);
    CHECK(gir_module_get(module, construct->name)->constant.kind == GIR_CONST_STRING);
    CHECK(gir_module_is_image(module, image));
    CHECK(!gir_module_is_buffer(module, image));
    CHECK(gir_module_resource_root(module, image) == image);

    GirImageInfo single = untyped_info();
    const GirIR *plain = gir_module_get(module, gir_transient_image(module, &single));
    CHECK(plain->construct_image.view_type == GIR_IMAGE_VIEW_TYPE_2D);
    CHECK(plain->construct_image.name == GIR_INVALID_VALUE);
    CHECK(plain->construct_image.view_formats == GIR_NULLPTR);
    single.image_type = GIR_IMAGE_TYPE_3D;
    CHECK(
        gir_module_get(module, gir_transient_image(module, &single))->construct_image.view_type ==
        GIR_IMAGE_VIEW_TYPE_3D
    );
    single.image_type = GIR_IMAGE_TYPE_1D;
    single.array_layers = 2;
    CHECK(
        gir_module_get(module, gir_transient_image(module, &single))->construct_image.view_type ==
        GIR_IMAGE_VIEW_TYPE_1D_ARRAY
    );
    single.view_type = GIR_IMAGE_VIEW_TYPE_CUBE;
    CHECK(
        gir_module_get(module, gir_transient_image(module, &single))->construct_image.view_type ==
        GIR_IMAGE_VIEW_TYPE_CUBE
    );

    const GirValueId sized_extent = gir_module_lower_extent_3d(module, (GirExtent3D){8, 8, 1});
    const GirImageInfo plain_info = untyped_info();
    const GirValueId sized = gir_transient_image_sized(module, &plain_info, sized_extent);
    CHECK(gir_module_get(module, sized)->construct_image.extent == sized_extent);
    gir_module_free(module);
}

static void
test_import_image(void) {
    GirModule *module = gir_module_new();
    const GirImage source = imported_image();
    const GirValueId image = gir_import_image(module, &source, GIR_ACCESS_FRAGMENT_SAMPLED);
    const GirIR *ir = gir_module_get(module, image);
    CHECK(ir->kind == GIR_IR_CONSTRUCT_IMAGE);
    if (ir->kind != GIR_IR_CONSTRUCT_IMAGE) {
        gir_module_free(module);
        return;
    }

    const GirConstructImage *construct = &ir->construct_image;
    CHECK(construct->is_imported);
    CHECK(construct->external.handle == 7 && construct->external.view == 8);
    CHECK(construct->view_type == GIR_IMAGE_VIEW_TYPE_2D);
    CHECK(construct->image_type == GIR_IMAGE_TYPE_2D);
    CHECK(construct->usage == GIR_IMAGE_USAGE_SAMPLED);
    CHECK(construct->format == GIR_FORMAT_RGBA8_SRGB);
    CHECK(is_u32_constant(module, construct->base_level, 1));
    CHECK(is_u32_constant(module, construct->level_count, 3));
    CHECK(is_u32_constant(module, construct->base_layer, 2));
    CHECK(is_u32_constant(module, construct->layer_count, 4));
    CHECK(construct->name == GIR_INVALID_VALUE);
    CHECK(
        gir_module_resolve_access(module, construct->initial_access) == GIR_ACCESS_FRAGMENT_SAMPLED
    );
    CHECK(gir_module_get(module, construct->extent)->constant.extent3d.height == 32);
    CHECK(gir_module_is_image(module, image));

    gir_set_name(module, image, "target");
    CHECK(gir_module_get(module, image)->construct_image.name != GIR_INVALID_VALUE);
    gir_module_free(module);
}

static void
test_views(void) {
    GirModule *module = gir_module_new();
    GirImageInfo info = untyped_info();
    info.mip_levels = 4;
    info.array_layers = 3;
    const GirValueId image = gir_transient_image(module, &info);

    const GirSubresource range =
        {.base_level = 1, .level_count = 2, .base_layer = 1, .layer_count = 1};
    const GirValueId view =
        gir_view(module, image, &range, GIR_FORMAT_RGBA8_UNORM, GIR_IMAGE_VIEW_TYPE_2D);
    const GirIR *ir = gir_module_get(module, view);
    CHECK(ir->kind == GIR_IR_VIEW);
    CHECK(ir->view.image == image);
    CHECK(ir->view.root == image);
    CHECK(gir_subresource_equal(ir->view.range, range));
    CHECK(ir->view.format == GIR_FORMAT_RGBA8_UNORM);
    CHECK(ir->view.view_type == GIR_IMAGE_VIEW_TYPE_2D);
    CHECK(gir_ir_underlying_object(ir).kind == GIR_UNDERLYING_FORWARDS);
    CHECK(gir_module_resource_root(module, view) == image);
    CHECK(gir_subresource_equal(gir_module_resource_range(module, view), range));
    CHECK(gir_module_is_image(module, view));

    const GirValueId nested = gir_mip(module, view, 3);
    CHECK(gir_module_get(module, nested)->view.root == image);
    CHECK(gir_subresource_equal(gir_module_resource_range(module, nested), gir_subresource_mip(3)));

    const GirValueId sub = gir_subrange(module, image, 1, 2, 0, 3);
    const GirSubresource sub_range = {1, 2, 0, 3};
    CHECK(gir_subresource_equal(gir_module_get(module, sub)->view.range, sub_range));
    CHECK(gir_module_get(module, sub)->view.format == GIR_FORMAT_UNDEFINED);
    CHECK(gir_module_get(module, sub)->view.view_type == GIR_IMAGE_VIEW_TYPE_AUTO);

    const GirValueId whole = gir_whole(module, image);
    CHECK(gir_subresource_is_whole(gir_module_resource_range(module, whole)));

    const GirValueId buffer = gir_transient_buffer(module, &(GirBufferInfo){.size = 8});
    const usize before = module->instructions.len;
    CHECK(
        gir_view(module, buffer, &range, GIR_FORMAT_UNDEFINED, GIR_IMAGE_VIEW_TYPE_AUTO) == buffer
    );
    CHECK(gir_mip(module, buffer, 0) == buffer);
    CHECK(module->instructions.len == before);
    gir_module_free(module);
}

static void
test_view_formats(void) {
    GirModule *module = gir_module_new();
    GirImageInfo info = untyped_info();
    info.format = GIR_FORMAT_R32_FLOAT;
    info.flags = GIR_IMAGE_MUTABLE_FORMAT;
    const GirFormat view_formats[] = {GIR_FORMAT_R32_UINT};
    info.view_formats_len = 1;
    info.view_formats = view_formats;
    const GirValueId image = gir_transient_image(module, &info);
    const GirSubresource whole = gir_subresource_whole();
    const GirValueId floating =
        gir_view(module, image, &whole, GIR_FORMAT_R32_FLOAT, GIR_IMAGE_VIEW_TYPE_AUTO);
    const GirValueId integer =
        gir_view(module, image, &whole, GIR_FORMAT_R32_UINT, GIR_IMAGE_VIEW_TYPE_AUTO);
    CHECK(floating != integer);
    CHECK(gir_module_get(module, floating)->view.format == GIR_FORMAT_R32_FLOAT);
    CHECK(gir_module_get(module, integer)->view.format == GIR_FORMAT_R32_UINT);
    CHECK(gir_module_resource_root(module, floating) == image);
    CHECK(gir_module_resource_root(module, integer) == image);
    gir_module_free(module);
}

static void
test_generate_mips(void) {
    GirModule *module = gir_module_new();
    GirImageInfo info = untyped_info();
    info.mip_levels = 3;
    const GirValueId texture = gir_transient_image(module, &info);
    const GirValueId staging = gir_import_buffer(
        module,
        &(GirBuffer){.external = {.handle = 1}, .size = 1024},
        GIR_ACCESS_HOST_WRITE
    );
    const GirValueId uploaded =
        gir_copy_buffer_to_image(module, staging, gir_mip(module, texture, 0));
    const GirValueId mipped = gir_generate_mips(module, uploaded, 0, 3);
    const GirValueId root =
        gir_export_to(module, mipped, GIR_ACCESS_FRAGMENT_SAMPLED, GIR_DOMAIN_GRAPHICS);

    CHECK(gir_module_resource_root(module, mipped) == texture);
    CHECK(gir_subresource_is_whole(gir_module_resource_range(module, mipped)));
    GirProgram *program = gir_module_compile(module, 1, &root);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        CHECK(program_count(module, program, GIR_IR_BLIT) == 2);
        gir_program_free(program);
    }

    const GirValueId single = default_image(module);
    const GirValueId single_root = gir_generate_mips(module, single, 0, 1);
    CHECK(gir_module_get(module, single_root)->kind == GIR_IR_VIEW);
    CHECK(gir_module_resource_root(module, single) == single);
    program = gir_module_compile(module, 1, &single_root);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        CHECK(program_count(module, program, GIR_IR_BLIT) == 0);
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_swapchain(void) {
    GirModule *module = gir_module_new();
    const GirExternalSwapchain external = {.handle = 5, .driver_data = 6};
    const GirExtent2D extent = {1280, 720};
    const GirValueId image =
        gir_acquire_next_image(module, &external, GIR_FORMAT_BGRA8_SRGB, GIR_SAMPLES_1, &extent);
    const GirIR *ir = gir_module_get(module, image);
    CHECK(ir->kind == GIR_IR_SWAPCHAIN_IMAGE);
    CHECK(ir->swapchain_image.format == GIR_FORMAT_BGRA8_SRGB);
    CHECK(ir->swapchain_image.samples == GIR_SAMPLES_1);
    CHECK(gir_module_get(module, ir->swapchain_image.acquire)->kind == GIR_IR_ACQUIRE_NEXT_IMAGE);
    CHECK(
        gir_module_get(module, ir->swapchain_image.acquire)->acquire_next_image.swapchain ==
        ir->swapchain_image.swapchain
    );

    const GirIR *variable = gir_module_get(module, ir->swapchain_image.swapchain);
    CHECK(variable->kind == GIR_IR_VARIABLE);
    CHECK(variable->variable.kind.tag == GIR_VARIABLE_TAG_SWAPCHAIN);
    CHECK(variable->variable.slot == 0);
    CHECK(module->variables.len == 1);
    CHECK(module->variables.data[0].id == ir->swapchain_image.swapchain);
    CHECK(module->variables.data[0].swapchain.handle == 5);
    CHECK(module->variables.data[0].swapchain.driver_data == 6);
    CHECK(module->variables.data[0].extent.width == 1280);
    CHECK(gir_module_is_image(module, image));
    CHECK(gir_ir_underlying_object(ir).kind == GIR_UNDERLYING_BASE);

    const GirValueId variable_id = gir_module_declare_var(
        module,
        (GirVariableKind){.tag = GIR_VARIABLE_TAG_SWAPCHAIN},
        "second"
    );
    CHECK(gir_module_get(module, variable_id)->variable.slot == 1);
    const GirValueId second =
        gir_acquire_next_image_from(module, variable_id, GIR_FORMAT_RGBA8_UNORM, GIR_SAMPLES_4);
    CHECK(gir_module_get(module, second)->swapchain_image.swapchain == variable_id);
    CHECK(gir_module_get(module, second)->swapchain_image.samples == GIR_SAMPLES_4);

    const GirValueId presented = gir_present(module, image);
    const GirIR *present = gir_module_get(module, presented);
    CHECK(present->kind == GIR_IR_EXPORT);
    CHECK(present->export.resource == image);
    CHECK(present->export.dst_domain == GIR_DOMAIN_PRESENT);
    CHECK(gir_module_resolve_access(module, present->export.access) == GIR_ACCESS_PRESENT);
    gir_module_free(module);
}

static void
test_export_and_resource_lookups(void) {
    GirModule *module = gir_module_new();
    const GirBuffer imported = {.external = {.handle = 1}};
    const GirValueId buffer = gir_import_buffer(module, &imported, GIR_ACCESS_COMPUTE_READ);
    GirValueId exported = buffer;
    for (u32 i = 0; i < 300; ++i) {
        exported = gir_export_to(module, exported, GIR_ACCESS_COMPUTE_READ, GIR_DOMAIN_COMPUTE);
    }

    CHECK(gir_module_resource_root(module, exported) == buffer);
    CHECK(gir_module_is_buffer(module, exported));
    const GirIR *ir = gir_module_get(module, exported);
    CHECK(ir->kind == GIR_IR_EXPORT);
    CHECK(ir->export.dst_domain == GIR_DOMAIN_COMPUTE);
    CHECK(gir_module_resolve_resource(module, exported) == gir_module_get(module, buffer));
    CHECK(gir_module_resolve_resource(module, GIR_INVALID_VALUE) == GIR_NULLPTR);
    CHECK(gir_module_resource_root(module, GIR_INVALID_VALUE) == GIR_INVALID_VALUE);

    GirProgram *program = gir_module_compile(module, 1, &exported);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        CHECK(program_count(module, program, GIR_IR_EXPORT) == 300);
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_clear_and_blit(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = gir_transient_image(module, &(GirImageInfo){0});
    const GirClearValue black = {.color_f32 = {0.0f, 0.0f, 0.0f, 1.0f}};
    const GirValueId cleared = gir_clear(module, image, &black);
    const GirIR *clear = gir_module_get(module, cleared);
    CHECK(clear->kind == GIR_IR_CLEAR);
    CHECK(clear->clear.attachment == image);
    const GirIR *color = gir_module_get(module, clear->clear.color);
    CHECK(color->constant.kind == GIR_CONST_CLEAR_VALUE);
    CHECK(color->constant.clear_value.color_f32[3] == 1.0f);
    CHECK(gir_module_resource_root(module, cleared) == image);

    const GirValueId clear_value = gir_module_lower_clear(module, &black);
    CHECK(clear_value == clear->clear.color);
    const GirValueId from = gir_clear_from(module, cleared, clear_value);
    CHECK(gir_module_get(module, from)->clear.attachment == cleared);

    const GirValueId dst = default_image(module);
    const GirValueId blit = gir_blit(module, from, dst, GIR_FILTER_NEAREST);
    const GirIR *ir = gir_module_get(module, blit);
    CHECK(ir->kind == GIR_IR_BLIT);
    CHECK(ir->blit.src == from && ir->blit.dst == dst);
    CHECK(ir->blit.filter == GIR_FILTER_NEAREST);
    CHECK(gir_module_resource_root(module, blit) == dst);
    gir_module_free(module);
}

static void
test_keep(void) {
    GirModule *module = gir_module_new();
    const GirValueId scratch = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirValueId filled = gir_fill_buffer(module, scratch, 1, 0, GIR_WHOLE_SIZE);
    const GirValueId image = default_image(module);
    const GirClearValue black = {.color_f32 = {0.0f, 0.0f, 0.0f, 1.0f}};
    const GirValueId root = gir_clear(module, image, &black);
    CHECK(gir_keep(module, filled) == filled);
    CHECK(module->kept.len == 1);

    GirProgram *program = gir_module_compile(module, 1, &root);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        CHECK(program_count(module, program, GIR_IR_FILL_BUFFER) == 1);
        CHECK(program_count(module, program, GIR_IR_CLEAR) == 1);
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_buffer_transfers(void) {
    GirModule *module = gir_module_new();
    gir_module_lower_label(module, 0);
    const GirValueId src = gir_transient_buffer(module, &(GirBufferInfo){.size = GIR_GB(5)});
    const GirValueId dst = gir_transient_buffer(module, &(GirBufferInfo){.size = GIR_GB(6)});
    const GirValueId whole = gir_fill_buffer(module, src, 0, 0, GIR_WHOLE_SIZE);
    const GirValueId fill = gir_fill_buffer(module, whole, 0xaabbccddu, GIR_GB(4), 16);
    const u8 expected_data[] = {1, 2, 3, 4};
    u8 data[sizeof expected_data];
    memcpy(data, expected_data, sizeof data);
    const GirValueId update = gir_update_buffer(module, fill, sizeof data, data, GIR_GB(4));
    memset(data, 0, sizeof data);
    const GirBufferCopy region = {.src_offset = GIR_GB(4), .dst_offset = 32, .size = 16};
    const GirValueId copy = gir_copy_buffer(module, update, dst, &region);
    const GirValueId root = gir_copy_buffer(module, copy, src, GIR_NULLPTR);
    gir_module_lower_return(module);

    const GirIR *whole_ir = gir_module_get(module, whole);
    const GirIR *fill_ir = gir_module_get(module, fill);
    const GirUnderlyingObject filled_resource = gir_ir_underlying_object(fill_ir);
    CHECK(whole_ir->kind == GIR_IR_FILL_BUFFER);
    CHECK(whole_ir->fill_buffer.buffer == src);
    CHECK(whole_ir->fill_buffer.size == GIR_WHOLE_SIZE);
    CHECK(fill_ir->kind == GIR_IR_FILL_BUFFER);
    CHECK(fill_ir->fill_buffer.offset == GIR_GB(4));
    CHECK(fill_ir->fill_buffer.size == 16);
    CHECK(fill_ir->fill_buffer.data == 0xaabbccddu);
    CHECK(filled_resource.kind == GIR_UNDERLYING_FORWARDS);
    CHECK(filled_resource.next == whole);

    const GirIR *update_ir = gir_module_get(module, update);
    const GirUnderlyingObject updated_resource = gir_ir_underlying_object(update_ir);
    CHECK(update_ir->kind == GIR_IR_UPDATE_BUFFER);
    CHECK(update_ir->update_buffer.offset == GIR_GB(4));
    CHECK(update_ir->update_buffer.source == GIR_INVALID_VALUE);
    CHECK(update_ir->update_buffer.data_len == sizeof expected_data);
    CHECK(memcmp(update_ir->update_buffer.data, expected_data, sizeof expected_data) == 0);
    CHECK(updated_resource.kind == GIR_UNDERLYING_FORWARDS);
    CHECK(updated_resource.next == fill);

    const GirIR *ir = gir_module_get(module, copy);
    const GirUnderlyingObject resource = gir_ir_underlying_object(ir);
    CHECK(ir->kind == GIR_IR_COPY_BUFFER);
    CHECK(ir->copy_buffer.src == update);
    CHECK(ir->copy_buffer.dst == dst);
    CHECK(ir->copy_buffer.region.size == 16);
    CHECK(ir->copy_buffer.region.src_offset == GIR_GB(4));
    CHECK(ir->copy_buffer.region.dst_offset == 32);
    CHECK(resource.kind == GIR_UNDERLYING_FORWARDS);
    CHECK(resource.next == dst);

    const GirIR *whole_copy = gir_module_get(module, root);
    CHECK(whole_copy->copy_buffer.region.src_offset == 0);
    CHECK(whole_copy->copy_buffer.region.dst_offset == 0);
    CHECK(whole_copy->copy_buffer.region.size == GIR_WHOLE_SIZE);
    CHECK(gir_module_resource_root(module, root) == src);

    GirProgram *program = gir_module_compile(module, 1, &root);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        u32 entry;
        CHECK(gir_program_label_index(program, 0, &entry));
        CHECK(program->instructions_len == entry + 7);
        CHECK(program->instructions[entry + 1] == whole);
        CHECK(program->instructions[entry + 2] == fill);
        CHECK(program->instructions[entry + 3] == update);
        CHECK(program->instructions[entry + 4] == copy);
        CHECK(program->instructions[entry + 5] == root);
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_buffer_region_survive_compilation(void) {
    GirModule *module = gir_module_new();
    const GirValueId source = gir_import_buffer(
        module,
        &(GirBuffer){.external = {.handle = 1}, .size = 512},
        GIR_ACCESS_HOST_WRITE
    );
    const GirValueId destination = gir_transient_buffer(module, &(GirBufferInfo){.size = 512});
    const GirValueId filled = gir_fill_buffer(module, destination, 0xaabbccddu, 16, 64);
    const GirBufferCopy region = {.src_offset = 32, .dst_offset = 128, .size = 80};
    const GirValueId copied = gir_copy_buffer(module, source, filled, &region);

    GirProgram *program = gir_module_compile(module, 1, &copied);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        CHECK(program_count(module, program, GIR_IR_FILL_BUFFER) == 1);
        CHECK(program_count(module, program, GIR_IR_COPY_BUFFER) == 1);
        CHECK(program_index(program, filled) < program_index(program, copied));
        const GirIR *fill = gir_module_get(module, filled);
        CHECK(fill->fill_buffer.data == 0xaabbccddu);
        CHECK(fill->fill_buffer.offset == 16);
        CHECK(fill->fill_buffer.size == 64);
        const GirBufferCopy *kept = &gir_module_get(module, copied)->copy_buffer.region;
        CHECK(kept->src_offset == 32 && kept->dst_offset == 128 && kept->size == 80);
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_buffer_misuse(void) {
    GirModule *module = gir_module_new();
    const GirValueId buffer = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirValueId other = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirValueId image = default_image(module);
    const u32 words[] = {1, 2, 3, 4};
    u8 big[GIR_KB(64) + 4] = {0};
    const usize before = module->instructions.len;

    CHECK(gir_fill_buffer(module, image, 0, 0, GIR_WHOLE_SIZE) == image);
    CHECK(gir_copy_buffer(module, image, buffer, GIR_NULLPTR) == buffer);
    CHECK(gir_copy_buffer(module, buffer, image, GIR_NULLPTR) == image);
    CHECK(gir_update_buffer(module, buffer, 0, words, 0) == buffer);
    CHECK(gir_update_buffer(module, buffer, sizeof words, GIR_NULLPTR, 0) == buffer);
    CHECK(gir_update_buffer(module, buffer, sizeof words, words, 2) == buffer);
    CHECK(gir_update_buffer(module, buffer, 6, words, 0) == buffer);
    CHECK(gir_update_buffer(module, buffer, GIR_KB(64) + 4, big, 0) == buffer);
    CHECK(gir_update_buffer(module, image, sizeof words, words, 0) == image);
    CHECK(module->instructions.len == before);

    CHECK(gir_update_buffer(module, buffer, GIR_KB(64), big, 0) != buffer);
    CHECK(gir_copy_buffer(module, buffer, other, GIR_NULLPTR) != other);
    gir_module_free(module);
}

static void
test_update_buffer_from(void) {
    GirModule *module = gir_module_new();
    const GirValueId buffer = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirValueId bytes =
        gir_module_declare_var(module, (GirVariableKind){GIR_VARIABLE_TAG_BYTES, 16}, "bytes");
    const GirValueId updated = gir_update_buffer_from(module, buffer, bytes, 8);
    const GirIR *ir = gir_module_get(module, updated);
    CHECK(updated != buffer);
    CHECK(ir->kind == GIR_IR_UPDATE_BUFFER);
    CHECK(ir->update_buffer.source == bytes);
    CHECK(ir->update_buffer.offset == 8);
    CHECK(ir->update_buffer.data_len == 0);
    CHECK(ir->update_buffer.data == GIR_NULLPTR);
    CHECK(gir_module_resource_root(module, updated) == buffer);

    const GirValueId unaligned =
        gir_module_declare_var(module, (GirVariableKind){GIR_VARIABLE_TAG_BYTES, 6}, "unaligned");
    const GirValueId empty =
        gir_module_declare_var(module, (GirVariableKind){GIR_VARIABLE_TAG_BYTES, 0}, "empty");
    const GirValueId oversized = gir_module_declare_var(
        module,
        (GirVariableKind){GIR_VARIABLE_TAG_BYTES, GIR_KB(64) + 4},
        "oversized"
    );
    const GirValueId wrong_kind =
        gir_module_declare_var(module, (GirVariableKind){GIR_VARIABLE_TAG_U32, 4}, "wrong");
    const GirValueId constant = gir_module_lower_u32(module, 4);
    CHECK(gir_update_buffer_from(module, buffer, unaligned, 0) == buffer);
    CHECK(gir_update_buffer_from(module, buffer, empty, 0) == buffer);
    CHECK(gir_update_buffer_from(module, buffer, oversized, 0) == buffer);
    CHECK(gir_update_buffer_from(module, buffer, wrong_kind, 0) == buffer);
    CHECK(gir_update_buffer_from(module, buffer, constant, 0) == buffer);
    CHECK(gir_update_buffer_from(module, buffer, bytes, 2) == buffer);
    CHECK(gir_update_buffer_from(module, buffer, GIR_INVALID_VALUE, 0) == buffer);
    CHECK(gir_update_buffer_from(module, bytes, bytes, 0) == bytes);
    gir_module_free(module);
}

static void
test_image_transfers(void) {
    GirModule *module = gir_module_new();
    GirImageInfo info = untyped_info();
    info.mip_levels = 3;
    info.array_layers = 2;
    const GirValueId image = gir_transient_image(module, &info);
    const GirSubresource range =
        {.base_level = 1, .level_count = 1, .base_layer = 1, .layer_count = 1};
    const GirValueId view =
        gir_view(module, image, &range, GIR_FORMAT_UNDEFINED, GIR_IMAGE_VIEW_TYPE_AUTO);
    const GirValueId buffer = gir_import_buffer(
        module,
        &(GirBuffer){.external = {.handle = 1}, .size = 4096},
        GIR_ACCESS_HOST_WRITE
    );
    const GirBufferImageCopy region = {
        .buffer_offset = 128,
        .buffer_row_length = 32,
        .buffer_image_height = 16,
        .image_offset = {2, 3, 0},
        .image_extent = {8, 4, 1},
        .layer_count = 1,
    };

    const GirValueId upload = gir_copy_buffer_to_image_region(module, buffer, view, &region);
    const GirIR *upload_ir = gir_module_get(module, upload);
    CHECK(upload_ir->kind == GIR_IR_COPY_BUFFER_TO_IMAGE);
    CHECK(upload_ir->copy_buffer_to_image.buffer == buffer);
    CHECK(upload_ir->copy_buffer_to_image.image == view);
    CHECK(upload_ir->copy_buffer_to_image.has_region);
    CHECK(memcmp(&upload_ir->copy_buffer_to_image.region, &region, sizeof region) == 0);
    CHECK(gir_module_resource_root(module, upload) == image);
    CHECK(gir_subresource_equal(gir_module_resource_range(module, upload), range));

    const GirValueId readback = gir_copy_image_to_buffer_region(module, view, buffer, &region);
    const GirIR *readback_ir = gir_module_get(module, readback);
    CHECK(readback_ir->kind == GIR_IR_COPY_IMAGE_TO_BUFFER);
    CHECK(readback_ir->copy_image_to_buffer.image == view);
    CHECK(readback_ir->copy_image_to_buffer.buffer == buffer);
    CHECK(readback_ir->copy_image_to_buffer.has_region);
    CHECK(memcmp(&readback_ir->copy_image_to_buffer.region, &region, sizeof region) == 0);
    CHECK(gir_module_resource_root(module, readback) == buffer);

    const GirValueId whole_upload = gir_copy_buffer_to_image(module, buffer, image);
    CHECK(!gir_module_get(module, whole_upload)->copy_buffer_to_image.has_region);
    const GirValueId whole_readback = gir_copy_image_to_buffer(module, image, buffer);
    CHECK(!gir_module_get(module, whole_readback)->copy_image_to_buffer.has_region);
    gir_module_free(module);
}

static void
test_empty_transfer_regions_are_dropped(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = default_image(module);
    const GirValueId buffer = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirValueId other = default_image(module);
    const usize before = module->instructions.len;
    const GirBufferImageCopy empty = {0};
    const GirImageCopy empty_copy = {0};
    CHECK(gir_copy_buffer_to_image_region(module, buffer, image, &empty) == image);
    CHECK(gir_copy_image_to_buffer_region(module, image, buffer, &empty) == buffer);
    CHECK(gir_copy_image_region(module, image, other, &empty_copy) == other);
    CHECK(gir_resolve_region(module, image, other, &empty_copy) == other);
    CHECK(module->instructions.len == before);

    const GirBufferImageCopy flat = {.image_extent = {8, 8, 0}};
    CHECK(gir_copy_buffer_to_image_region(module, buffer, image, &flat) == image);
    CHECK(module->instructions.len == before);
    gir_module_free(module);
}

static void
test_image_copies(void) {
    GirModule *module = gir_module_new();
    const GirValueId src = default_image(module);
    const GirValueId dst = default_image(module);
    const GirValueId buffer = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});

    const GirValueId copy = gir_copy_image(module, src, dst);
    const GirIR *copy_ir = gir_module_get(module, copy);
    CHECK(copy_ir->kind == GIR_IR_COPY_IMAGE);
    CHECK(copy_ir->copy_image.src == src && copy_ir->copy_image.dst == dst);
    CHECK(!copy_ir->copy_image.has_region);
    CHECK(gir_module_resource_root(module, copy) == dst);

    const GirImageCopy region = {
        .src_mip = 2,
        .dst_mip = 1,
        .src_layer = 3,
        .dst_layer = 3,
        .layer_count = 2,
        .src_offset = {1, 2, 0},
        .dst_offset = {3, 4, 0},
        .extent = {16, 16, 1},
    };
    const GirValueId copy_region = gir_copy_image_region(module, src, dst, &region);
    const GirIR *region_ir = gir_module_get(module, copy_region);
    CHECK(region_ir->kind == GIR_IR_COPY_IMAGE);
    CHECK(region_ir->copy_image.has_region);
    CHECK(memcmp(&region_ir->copy_image.region, &region, sizeof region) == 0);

    const GirValueId resolve = gir_resolve(module, src, dst);
    const GirIR *resolve_ir = gir_module_get(module, resolve);
    CHECK(resolve_ir->kind == GIR_IR_RESOLVE_IMAGE);
    CHECK(!resolve_ir->resolve_image.has_region);
    CHECK(gir_module_resource_root(module, resolve) == dst);

    const GirValueId resolve_region = gir_resolve_region(module, src, dst, &region);
    const GirIR *resolve_region_ir = gir_module_get(module, resolve_region);
    CHECK(resolve_region_ir->kind == GIR_IR_RESOLVE_IMAGE);
    CHECK(resolve_region_ir->resolve_image.has_region);
    CHECK(memcmp(&resolve_region_ir->resolve_image.region, &region, sizeof region) == 0);

    const usize before = module->instructions.len;
    CHECK(gir_copy_image_region(module, buffer, dst, &region) == dst);
    CHECK(gir_copy_image_region(module, src, buffer, &region) == buffer);
    CHECK(gir_resolve(module, buffer, dst) == dst);
    CHECK(gir_resolve(module, src, buffer) == buffer);
    CHECK(gir_resolve_region(module, buffer, dst, &region) == dst);
    CHECK(module->instructions.len == before);
    gir_module_free(module);
}

static void
test_compile_order(void) {
    GirModule *module = gir_module_new();
    const GirValueId ty = gir_module_lower_type(
        module,
        (GirType){GIR_TYPE_KIND_U64, GIR_FORMAT_UNDEFINED, GIR_SAMPLES_1}
    );
    const GirValueId value = gir_module_lower_u32(module, 42);
    const GirValueId elements[] = {value, value};
    const GirValueId array = gir_module_lower_array(module, ty, 2, elements);
    const GirValueId index = gir_module_lower_u32(module, 0);
    const GirValueId root = gir_module_lower_index(module, array, index);
    const GirValueId unused_type = gir_module_lower_type(
        module,
        (GirType){GIR_TYPE_KIND_BUFFER, GIR_FORMAT_UNDEFINED, GIR_SAMPLES_1}
    );

    const GirValueId roots[] = {root, root};
    const GirValueId expected[] = {ty, value, array, index, root, unused_type};
    GirProgram *program = gir_module_compile(module, 2, roots);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        CHECK(program->instructions_len == sizeof expected / sizeof expected[0]);
        CHECK(memcmp(program->instructions, expected, sizeof expected) == 0);
        gir_program_free(program);
    }

    const GirValueId missing = GIR_INVALID_VALUE;
    CHECK(gir_module_compile(module, 1, &missing) == GIR_NULLPTR);
    gir_module_free(module);
}

static void
test_control_flow_labels(void) {
    enum { ENTRY = 10, THEN = 20, ELSE = 30, MERGE = 40 };
    GirModule *module = gir_module_new();
    const GirValueId entry = gir_module_lower_label(module, ENTRY);
    const GirValueId bool_ty = gir_module_lower_type(
        module,
        (GirType){GIR_TYPE_KIND_U64, GIR_FORMAT_UNDEFINED, GIR_SAMPLES_1}
    );
    const GirValueId condition =
        gir_module_declare_var(module, (GirVariableKind){.tag = GIR_VARIABLE_TAG_BOOL}, "condition");
    const GirValueId selection = gir_module_lower_selection_merge(module, MERGE);
    const GirValueId branch = gir_module_lower_branch_conditional(module, condition, THEN, ELSE);

    const GirValueId then_label = gir_module_lower_label(module, THEN);
    const GirValueId ty = gir_module_lower_type(
        module,
        (GirType){GIR_TYPE_KIND_BUFFER, GIR_FORMAT_UNDEFINED, GIR_SAMPLES_1}
    );
    const GirValueId zero = gir_module_lower_u32(module, 0);
    const GirValueId one = gir_module_lower_u32(module, 1);
    const GirValueId elements[] = {zero, one};
    const GirValueId array = gir_module_lower_array(module, ty, 2, elements);
    const GirValueId then_value = gir_module_lower_index(module, array, zero);
    const GirValueId then_exit = gir_module_lower_branch(module, MERGE);

    const GirValueId else_label = gir_module_lower_label(module, ELSE);
    const GirValueId else_value = gir_module_lower_index(module, array, one);
    const GirValueId else_exit = gir_module_lower_branch(module, MERGE);

    const GirValueId merge = gir_module_lower_label(module, MERGE);
    const GirPhiIncoming incoming[] = {{else_value, ELSE}, {then_value, THEN}};
    const GirValueId phi = gir_module_emit_phi(module, 2, incoming);
    const GirValueId ret = gir_module_lower_return(module);

    GirProgram *program = gir_module_compile(module, 1, &phi);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        const GirValueId expected[] = {
            ty,        zero,       one,
            array,     bool_ty,    gir_module_get(module, condition)->variable.name,
            condition, entry,      selection,
            branch,    then_label, then_value,
            then_exit, else_label, else_value,
            else_exit, merge,      phi,
            ret,
        };
        u32 merge_index;
        CHECK(program->instructions_len == sizeof expected / sizeof expected[0]);
        CHECK(memcmp(program->instructions, expected, sizeof expected) == 0);
        CHECK(gir_program_label_index(program, MERGE, &merge_index));
        CHECK(program->instructions[merge_index] == merge);
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_compile_rejects_missing_labels(void) {
    GirModule *module = gir_module_new();
    gir_module_lower_label(module, 0);
    const GirValueId condition =
        gir_module_declare_var(module, (GirVariableKind){.tag = GIR_VARIABLE_TAG_BOOL}, "condition");
    const GirValueId branch = gir_module_lower_branch_conditional(module, condition, 1, 2);
    gir_module_lower_return(module);
    CHECK(gir_module_compile(module, 1, &branch) == GIR_NULLPTR);
    gir_module_lower_label(module, 1);
    gir_module_lower_label(module, 2);
    gir_module_lower_return(module);
    GirProgram *program = gir_module_compile(module, 1, &branch);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        gir_program_free(program);
    }

    gir_module_lower_label(module, 2);
    CHECK(gir_module_compile(module, 1, &branch) == GIR_NULLPTR);
    gir_module_free(module);
}

int
main(void) {
    test_interning();
    test_transient_buffer();
    test_import_buffer();
    test_transient_image();
    test_import_image();
    test_views();
    test_view_formats();
    test_generate_mips();
    test_swapchain();
    test_export_and_resource_lookups();
    test_clear_and_blit();
    test_keep();
    test_buffer_transfers();
    test_buffer_region_survive_compilation();
    test_buffer_misuse();
    test_update_buffer_from();
    test_image_transfers();
    test_empty_transfer_regions_are_dropped();
    test_image_copies();
    test_compile_order();
    test_control_flow_labels();
    test_compile_rejects_missing_labels();

    return gir_test_failed;
}
