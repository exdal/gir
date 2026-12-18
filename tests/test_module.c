#include "compiler/gir_program.h"
#include "ir/gir_module.h"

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
    for (usize i = 0; i < program->instructions_len; i++) {
        if (program->instructions[i] == id) {
            return i;
        }
    }

    return ~(usize)0;
}

static usize
program_count(const GirProgram *program, GirIRKind kind) {
    usize count = 0;
    for (usize i = 0; i < program->instructions_len; i++) {
        count += gir_program_get(program, program->instructions[i])->kind == kind;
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

    GirProgram *program = gir_module_compile(module, GIR_NULLPTR, 1, &root);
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
    GirProgram *program = gir_module_compile(module, GIR_NULLPTR, 1, &root);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        CHECK(program_count(program, GIR_IR_BLIT) == 2);
        gir_program_free(program);
    }

    const GirValueId single = default_image(module);
    const GirValueId single_root = gir_generate_mips(module, single, 0, 1);
    CHECK(gir_module_get(module, single_root)->kind == GIR_IR_VIEW);
    CHECK(gir_module_resource_root(module, single) == single);
    program = gir_module_compile(module, GIR_NULLPTR, 1, &single_root);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        CHECK(program_count(program, GIR_IR_BLIT) == 0);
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
    CHECK(module->variables.data[0].value.swapchain.external.handle == 5);
    CHECK(module->variables.data[0].value.swapchain.external.driver_data == 6);
    CHECK(module->variables.data[0].value.swapchain.extent.width == 1280);
    CHECK(module->variables.data[0].value.swapchain.extent.height == 720);
    CHECK(strcmp(module->variables.data[0].name, "swapchain") == 0);
    CHECK(gir_module_is_image(module, image));
    CHECK(gir_ir_underlying_object(ir).kind == GIR_UNDERLYING_BASE);

    const GirValueId variable_id = gir_declare_swapchain_var(module, "second");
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
    for (u32 i = 0; i < 300; i++) {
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

    GirProgram *program = gir_module_compile(module, GIR_NULLPTR, 1, &exported);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        CHECK(program_count(program, GIR_IR_EXPORT) == 300);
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

    GirProgram *program = gir_module_compile(module, GIR_NULLPTR, 1, &root);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        CHECK(program_count(program, GIR_IR_FILL_BUFFER) == 1);
        CHECK(program_count(program, GIR_IR_CLEAR) == 1);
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

    GirProgram *program = gir_module_compile(module, GIR_NULLPTR, 1, &root);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        u32 entry;
        CHECK(gir_program_label_index(program, 0, &entry));
        const usize barriers = program_count(program, GIR_IR_BARRIER);
        CHECK(barriers == 4);
        CHECK(program->instructions_len == entry + 7 + barriers);
        const GirValueId ordered[] = {whole, fill, update, copy, root};
        usize at = entry;
        for (usize i = 0; i < sizeof ordered / sizeof ordered[0]; i++) {
            do {
                at++;
            } while (at < program->instructions_len &&
                     gir_program_get(program, program->instructions[at])->kind == GIR_IR_BARRIER);
            CHECK(at < program->instructions_len && program->instructions[at] == ordered[i]);
        }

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

    GirProgram *program = gir_module_compile(module, GIR_NULLPTR, 1, &copied);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        CHECK(program_count(program, GIR_IR_FILL_BUFFER) == 1);
        CHECK(program_count(program, GIR_IR_COPY_BUFFER) == 1);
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
    const GirValueId bytes = gir_declare_bytes_var(module, "bytes", 16);
    const GirValueId updated = gir_update_buffer_from(module, buffer, bytes, 8);
    const GirIR *ir = gir_module_get(module, updated);
    CHECK(updated != buffer);
    CHECK(ir->kind == GIR_IR_UPDATE_BUFFER);
    CHECK(ir->update_buffer.source == bytes);
    CHECK(ir->update_buffer.offset == 8);
    CHECK(ir->update_buffer.data_len == 0);
    CHECK(ir->update_buffer.data == GIR_NULLPTR);
    CHECK(gir_module_resource_root(module, updated) == buffer);

    const GirValueId unaligned = gir_declare_bytes_var(module, "unaligned", 6);
    const GirValueId empty = gir_declare_bytes_var(module, "empty", 0);
    const GirValueId oversized = gir_declare_bytes_var(module, "oversized", GIR_KB(64) + 4);
    const GirValueId wrong_kind = gir_declare_u32_var(module, "wrong", 4);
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
    const GirValueId expected[] = {ty, value, array, index, unused_type, root};
    GirProgram *program = gir_module_compile(module, GIR_NULLPTR, 2, roots);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        CHECK(program->instructions_len == sizeof expected / sizeof expected[0]);
        CHECK(memcmp(program->instructions, expected, sizeof expected) == 0);
        gir_program_free(program);
    }

    const GirValueId missing = GIR_INVALID_VALUE;
    CHECK(gir_module_compile(module, GIR_NULLPTR, 1, &missing) == GIR_NULLPTR);
    gir_module_free(module);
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

static GirValueId
host_buffer(GirModule *module, u64 handle) {
    const GirBuffer buffer = {.external = {.handle = handle}, .size = 1 << 16};

    return gir_import_buffer(module, &buffer, GIR_ACCESS_HOST_WRITE);
}

// An export hands its value away, so the other reads of the value, directly or through a view, come
// first, even when the export is the first root.
static void
test_export_follows_other_uses(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = default_image(module);
    const GirClearValue black = {0};
    const GirValueId cleared = gir_clear(module, image, &black);
    const GirValueId copied = gir_copy_image_to_buffer(module, cleared, host_buffer(module, 1));
    const GirSubresource whole = {.level_count = 1, .layer_count = 1};
    const GirValueId view =
        gir_view(module, cleared, &whole, GIR_FORMAT_UNDEFINED, GIR_IMAGE_VIEW_TYPE_AUTO);
    const GirValueId viewed = gir_copy_image_to_buffer(module, view, host_buffer(module, 2));
    const GirValueId exported =
        gir_export_to(module, cleared, GIR_ACCESS_COMPUTE_READ, GIR_DOMAIN_COMPUTE);

    const GirValueId roots[] = {exported, copied, viewed};
    GirProgram *program = gir_module_compile(module, GIR_NULLPTR, 3, roots);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        const usize at = position_of(program, exported);
        CHECK(at < program->instructions_len);
        CHECK(position_of(program, gir_module_resource_root(module, cleared)) < at);
        CHECK(position_of(program, cleared) < at);
        CHECK(position_of(program, copied) < at);
        CHECK(position_of(program, viewed) < at);
        gir_program_free(program);
    }

    gir_module_free(module);
}

// A read inside a pass brings the whole pass ahead of the export, so the pass stays in one piece.
static void
test_export_follows_a_pass_that_reads(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = default_image(module);
    const GirClearValue black = {0};
    const GirValueId cleared = gir_clear(module, image, &black);
    const GirResourceAccess attachments[] = {{cleared, GIR_ACCESS_COMPUTE_READ}};
    GirValueId read;
    gir_begin_compute(module, attachments, 1);
    const GirValueId begin = (GirValueId)(module->instructions.len - 1);
    gir_bind_compute_pipeline(module, 0);
    gir_dispatch(module, GIR_COUNT(1), GIR_COUNT(1), GIR_COUNT(1));
    gir_end_compute(module, &read);
    const GirValueId exported =
        gir_export_to(module, cleared, GIR_ACCESS_TRANSFER_READ, GIR_DOMAIN_TRANSFER);

    const GirValueId roots[] = {exported, read};
    GirProgram *program = gir_module_compile(module, GIR_NULLPTR, 2, roots);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        const usize at = position_of(program, exported);
        CHECK(gir_program_get(program, begin)->kind == GIR_IR_BEGIN_COMPUTE);
        CHECK(position_of(program, begin) < at);
        CHECK(program_count(program, GIR_IR_END_COMPUTE) == 1);
        for (usize i = 0; i < program->instructions_len; i++) {
            if (gir_program_get(program, program->instructions[i])->kind == GIR_IR_END_COMPUTE) {
                CHECK(i < at);
            }
        }

        gir_program_free(program);
    }

    gir_module_free(module);
}

// A read of a value that depends on the value's export reads it after the export, which no order
// fixes, so the module does not compile.
static void
test_use_after_export_is_rejected(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = default_image(module);
    const GirClearValue black = {0};
    const GirValueId cleared = gir_clear(module, image, &black);
    const GirValueId exported =
        gir_export_to(module, cleared, GIR_ACCESS_COMPUTE_READ, GIR_DOMAIN_COMPUTE);
    const GirResourceAccess attachments[] = {
        {exported, GIR_ACCESS_COMPUTE_READ},
        {host_buffer(module, 1), GIR_ACCESS_COMPUTE_WRITE},
    };
    GirValueId results[2];
    gir_begin_compute(module, attachments, 2);
    gir_bind_compute_pipeline(module, 0);
    gir_dispatch(module, GIR_COUNT(1), GIR_COUNT(1), GIR_COUNT(1));
    gir_end_compute(module, results);
    const GirValueId late = gir_copy_image_to_buffer(module, cleared, results[1]);

    CHECK(gir_module_compile(module, GIR_NULLPTR, 1, &late) == GIR_NULLPTR);
    gir_module_free(module);
}

static GIR_BOOL
is_named(const GirModule *module, GirValueId id, const char *name) {
    const GirIR *ir = gir_module_get(module, id);
    const GirValueId lowered = ir->kind == GIR_IR_VARIABLE           ? ir->variable.name
                               : ir->kind == GIR_IR_CONSTRUCT_BUFFER ? ir->construct_buffer.name
                                                                     : ir->construct_image.name;
    if (lowered == GIR_INVALID_VALUE) {
        return name == GIR_NULLPTR;
    }

    const GirIR *constant = gir_module_get(module, lowered);

    return name && constant->constant.kind == GIR_CONST_STRING &&
           strcmp(gir_module_get_string(module, constant->constant.string), name) == 0;
}

static void
test_variable_declarations(void) {
    GirModule *module = gir_module_new();
    const GirExtent2D extent_2d = {640, 480};
    const GirExtent3D extent_3d = {1, 2, 3};
    const GirClearValue clear = {.color_f32 = {0.0f, 0.5f, 1.0f, 1.0f}};
    const GirValueId ids[] = {
        gir_declare_bool_var(module, "bool", true),
        gir_declare_i32_var(module, "i32", -4),
        gir_declare_u32_var(module, "u32", 7),
        gir_declare_extent_2d_var(module, "extent_2d", &extent_2d),
        gir_declare_extent_3d_var(module, "extent_3d", &extent_3d),
        gir_declare_clear_var(module, "clear", &clear),
        gir_declare_bytes_var(module, "bytes", 16),
        gir_declare_callback_var(module, "callback"),
        gir_declare_callback_var_with(module, "callback_with", GIR_NULLPTR, GIR_NULLPTR),
        gir_declare_acceleration_structure_builds_var(module, "builds"),
        gir_declare_query_pool_var(module, "query_pool"),
        gir_declare_swapchain_var(module, "swapchain"),
    };
    const char *names[] = {
        "bool",
        "i32",
        "u32",
        "extent_2d",
        "extent_3d",
        "clear",
        "bytes",
        "callback",
        "callback_with",
        "builds",
        "query_pool",
        "swapchain",
    };
    const GirVariableTag tags[] = {
        GIR_VARIABLE_TAG_BOOL,
        GIR_VARIABLE_TAG_I32,
        GIR_VARIABLE_TAG_U32,
        GIR_VARIABLE_TAG_EXTENT_2D,
        GIR_VARIABLE_TAG_EXTENT_3D,
        GIR_VARIABLE_TAG_CLEAR_VALUE,
        GIR_VARIABLE_TAG_BYTES,
        GIR_VARIABLE_TAG_CALLBACK,
        GIR_VARIABLE_TAG_CALLBACK,
        GIR_VARIABLE_TAG_ACCELERATION_STRUCTURE_BUILDS,
        GIR_VARIABLE_TAG_QUERY_POOL,
        GIR_VARIABLE_TAG_SWAPCHAIN,
    };
    const usize len = sizeof ids / sizeof ids[0];
    CHECK(module->variables.len == len);
    for (usize i = 0; i < len; i++) {
        const GirIR *ir = gir_module_get(module, ids[i]);
        CHECK(ir->kind == GIR_IR_VARIABLE);
        CHECK(ir->variable.slot == i);
        CHECK(ir->variable.kind.tag == tags[i]);
        CHECK(ir->variable.kind.size == (tags[i] == GIR_VARIABLE_TAG_BYTES ? 16u : 0u));
        CHECK(is_named(module, ids[i], names[i]));
        CHECK(gir_ir_side_effects(ir) == GIR_SIDE_EFFECT_EMPTY);

        const GirVariableDecl *declared = &module->variables.data[i];
        CHECK(declared->id == ids[i] && declared->resource == GIR_INVALID_VALUE);
        CHECK(declared->kind.tag == tags[i]);
        CHECK(strcmp(declared->name, names[i]) == 0);
    }

    const GirVariableDecl *declared = module->variables.data;
    CHECK(declared[0].value.flag);
    CHECK(declared[1].value.i32 == -4);
    CHECK(declared[2].value.u32 == 7);
    CHECK(declared[3].value.extent2d.width == 640 && declared[3].value.extent2d.height == 480);
    CHECK(declared[4].value.extent3d.width == 1 && declared[4].value.extent3d.depth == 3);
    CHECK(declared[5].value.clear.color_f32[1] == 0.5f);
    CHECK(declared[7].value.callback.fn == GIR_NULLPTR);
    CHECK(declared[11].value.swapchain.external.handle == 0);

    const GirValueId unnamed = gir_declare_u32_var(module, GIR_NULLPTR, 0);
    const GirValueId empty = gir_declare_u32_var(module, "", 0);
    CHECK(gir_module_get(module, unnamed)->variable.name == GIR_INVALID_VALUE);
    CHECK(gir_module_get(module, empty)->variable.name == GIR_INVALID_VALUE);
    CHECK(strcmp(module->variables.data[len].name, "") == 0);

    const GirValueId zero = gir_declare_bool_var(module, "zero", false);
    CHECK(!module->variables.data[module->variables.len - 1].value.flag);
    CHECK(zero != ids[0]);
    gir_module_free(module);
}

static void
test_variables_with_matching_initial_values_keep_separate_slots(void) {
    GirModule *module = gir_module_new();
    const GirValueId first = gir_declare_u32_var(module, "first", 1);
    const GirValueId second = gir_declare_u32_var(module, "second", 1);
    const GirValueId unread = gir_declare_bytes_var(module, "unread", 8);
    const GirValueId target = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COMPUTE_WRITE}};
    GirValueId end;
    gir_begin_compute(module, attachments, 1);
    gir_bind_compute_pipeline(module, 0);
    gir_dispatch(module, GIR_COUNT_VALUE(first), GIR_COUNT_VALUE(second), GIR_COUNT(1));
    gir_end_compute(module, &end);

    CHECK(first != second);
    CHECK(gir_module_get(module, first)->variable.slot == 0);
    CHECK(gir_module_get(module, second)->variable.slot == 1);
    module->variables.data[0].value.u32 = 4;
    CHECK(module->variables.data[1].value.u32 == 1);

    GirProgram *program = gir_module_compile(module, GIR_NULLPTR, 1, &end);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        CHECK(program_count(program, GIR_IR_VARIABLE) == 2);
        CHECK(program_index(program, first) != ~(usize)0);
        CHECK(program_index(program, second) != ~(usize)0);
        CHECK(program_index(program, unread) == ~(usize)0);

        usize dispatches = 0;
        for (usize i = 0; i < program->instructions_len; i++) {
            const GirIR *ir = gir_program_get(program, program->instructions[i]);
            if (ir->kind == GIR_IR_DISPATCH) {
                CHECK(ir->dispatch.size.x == first && ir->dispatch.size.y == second);
                dispatches++;
            }
        }

        CHECK(dispatches == 1);
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_buffer_variable(void) {
    GirModule *module = gir_module_new();
    const GirValueId buffer = gir_declare_buffer_var(module, "buffer", GIR_ACCESS_HOST_WRITE);
    const GirIR *ir = gir_module_get(module, buffer);
    CHECK(ir->kind == GIR_IR_CONSTRUCT_BUFFER);
    CHECK(!ir->construct_buffer.is_imported);
    CHECK(ir->construct_buffer.size == GIR_INVALID_VALUE);
    CHECK(ir->construct_buffer.usage == GIR_BUFFER_USAGE_NONE);
    CHECK(ir->construct_buffer.location == GIR_MEMORY_LOCATION_UNKNOWN);
    CHECK(
        gir_module_resolve_access(module, ir->construct_buffer.initial_access) ==
        GIR_ACCESS_HOST_WRITE
    );
    CHECK(is_named(module, buffer, "buffer"));
    CHECK(gir_module_is_buffer(module, buffer));

    u64 size;
    CHECK(!gir_module_buffer_size(module, buffer, &size));

    CHECK(module->variables.len == 1);
    const GirVariableDecl *declared = &module->variables.data[0];
    CHECK(declared->kind.tag == GIR_VARIABLE_TAG_BUFFER);
    CHECK(declared->id == buffer && declared->resource == buffer);
    CHECK(strcmp(declared->name, "buffer") == 0);
    for (u32 i = 0; i < module->instructions.len; i++) {
        CHECK(module->instructions.data[i].kind != GIR_IR_VARIABLE);
    }

    const GirResourceAccess first_attachments[] = {{buffer, GIR_ACCESS_COMPUTE_WRITE}};
    GirValueId written;
    gir_begin_compute(module, first_attachments, 1);
    gir_bind_compute_pipeline(module, 0);
    gir_dispatch(module, GIR_COUNT(1), GIR_COUNT(1), GIR_COUNT(1));
    gir_end_compute(module, &written);
    const GirResourceAccess second_attachments[] = {{written, GIR_ACCESS_COMPUTE_READ}};
    GirValueId end;
    gir_begin_compute(module, second_attachments, 1);
    gir_bind_compute_pipeline(module, 0);
    gir_dispatch(module, GIR_COUNT(1), GIR_COUNT(1), GIR_COUNT(1));
    gir_end_compute(module, &end);

    CHECK(gir_module_resource_root(module, end) == buffer);
    GirProgram *program = gir_module_compile(module, GIR_NULLPTR, 1, &end);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        CHECK(program_count(program, GIR_IR_CONSTRUCT_BUFFER) == 1);
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_image_variable(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = gir_declare_image_var(
        module,
        "history",
        GIR_FORMAT_RGBA8_SRGB,
        GIR_ACCESS_FRAGMENT_SAMPLED,
        0
    );
    const GirConstructImage *construct = &gir_module_get(module, image)->construct_image;
    CHECK(!construct->is_imported);
    CHECK(construct->extent == GIR_INVALID_VALUE);
    CHECK(construct->format == GIR_FORMAT_RGBA8_SRGB);
    CHECK(construct->samples == GIR_SAMPLES_1);
    CHECK(construct->view_type == GIR_IMAGE_VIEW_TYPE_2D);
    CHECK(construct->image_type == GIR_IMAGE_TYPE_2D);
    CHECK(construct->usage == GIR_IMAGE_USAGE_NONE);
    CHECK(gir_module_get(module, construct->base_level)->constant.u32 == 0);
    CHECK(gir_module_get(module, construct->level_count)->constant.u32 == GIR_REMAINING);
    CHECK(gir_module_get(module, construct->base_layer)->constant.u32 == 0);
    CHECK(gir_module_get(module, construct->layer_count)->constant.u32 == GIR_REMAINING);
    CHECK(
        gir_module_resolve_access(module, construct->initial_access) == GIR_ACCESS_FRAGMENT_SAMPLED
    );
    CHECK(is_named(module, image, "history"));
    CHECK(gir_module_is_image(module, image));

    GirFormat format;
    GirSamples samples;
    GirExtent3D extent;
    CHECK(gir_module_image_format(module, image, &format, &samples));
    CHECK(format == GIR_FORMAT_RGBA8_SRGB && samples == GIR_SAMPLES_1);
    CHECK(!gir_module_image_extent(module, image, &extent));

    const GirValueId multisampled = gir_declare_image_var(
        module,
        "msaa",
        GIR_FORMAT_BGRA8_UNORM,
        GIR_ACCESS_COLOR_RW,
        GIR_SAMPLES_4
    );
    CHECK(gir_module_get(module, multisampled)->construct_image.samples == GIR_SAMPLES_4);

    CHECK(module->variables.len == 2);
    CHECK(module->variables.data[0].kind.tag == GIR_VARIABLE_TAG_IMAGE_ATTACHMENT);
    CHECK(module->variables.data[0].id == image && module->variables.data[0].resource == image);
    CHECK(module->variables.data[1].resource == multisampled);
    for (u32 i = 0; i < module->instructions.len; i++) {
        CHECK(module->instructions.data[i].kind != GIR_IR_VARIABLE);
    }

    GirProgram *program = gir_module_compile(module, GIR_NULLPTR, 1, &image);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        CHECK(program_count(program, GIR_IR_CONSTRUCT_IMAGE) == 1);
        gir_program_free(program);
    }

    const GirValueId cleared = gir_clear_from(
        module,
        image,
        gir_declare_clear_var(module, "color", &(GirClearValue){.color_f32 = {1, 0, 0, 1}})
    );
    CHECK(
        gir_module_get(module, gir_module_get(module, cleared)->clear.color)->kind ==
        GIR_IR_VARIABLE
    );
    gir_module_free(module);
}

static void
test_variables_feed_values(void) {
    GirModule *module = gir_module_new();
    const GirValueId extent = gir_declare_extent_3d_var(module, "extent", &(GirExtent3D){8, 8, 1});
    const GirValueId color = gir_declare_clear_var(module, "color", &(GirClearValue){0});
    GirImageInfo info = untyped_info();
    info.name = "sized";
    const GirValueId image = gir_transient_image_sized(module, &info, extent);
    CHECK(gir_module_get(module, image)->construct_image.extent == extent);
    GirExtent3D size;
    CHECK(!gir_module_image_extent(module, image, &size));

    const GirValueId cleared = gir_clear_from(module, image, color);
    CHECK(gir_module_get(module, cleared)->clear.color == color);
    CHECK(gir_module_resource_root(module, cleared) == image);

    const GirValueId buffer = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirValueId bytes = gir_declare_bytes_var(module, "bytes", 16);
    const GirValueId updated = gir_update_buffer_from(module, buffer, bytes, 0);
    CHECK(gir_module_get(module, updated)->update_buffer.source == bytes);

    GirProgram *program = gir_module_compile(module, GIR_NULLPTR, 1, &cleared);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        CHECK(program_count(program, GIR_IR_VARIABLE) == 2);
        CHECK(program_index(program, extent) < program_index(program, image));
        CHECK(program_index(program, color) < program_index(program, cleared));
        CHECK(program_index(program, bytes) == ~(usize)0);
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_query_pools(void) {
    GirModule *module = gir_module_new();
    CHECK(GIR_QUERY_TYPE_TIMESTAMP == 0);
    CHECK(GIR_QUERY_TYPE_ACCELERATION_STRUCTURE_SIZE == 5);

    const GirValueId pool = gir_transient_query_pool(module, GIR_QUERY_TYPE_OCCLUSION, 8);
    const GirIR *ir = gir_module_get(module, pool);
    CHECK(ir->kind == GIR_IR_CONSTRUCT_QUERY_POOL);
    CHECK(ir->construct_query_pool.type == GIR_QUERY_TYPE_OCCLUSION);
    CHECK(ir->construct_query_pool.count == 8);
    CHECK(gir_ir_side_effects(ir) == GIR_SIDE_EFFECT_DEFINES);
    CHECK(gir_transient_query_pool(module, GIR_QUERY_TYPE_OCCLUSION, 8) != pool);

    const GirValueId end = gir_transient_query_pool(module, GIR_QUERY_TYPE_TIMESTAMP, 1);
    GirProgram *program = gir_module_compile(module, GIR_NULLPTR, 1, &end);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        CHECK(program_count(program, GIR_IR_CONSTRUCT_QUERY_POOL) == 1);
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_acceleration_structure_builds(void) {
    GirModule *module = gir_module_new();
    CHECK(GIR_ACCELERATION_STRUCTURE_COPY_MODE_COMPACT == 0);
    CHECK(
        ((GirAccelerationStructureAddress){0}).kind == GIR_ACCELERATION_STRUCTURE_ADDRESS_VERTICES
    );

    const GirValueId geometry = gir_declare_buffer_var(module, "geometry", GIR_ACCESS_HOST_WRITE);
    const GirValueId backing = gir_transient_buffer(module, &(GirBufferInfo){.size = 4096});
    const GirValueId builds = gir_declare_acceleration_structure_builds_var(module, "builds");
    const GirAccelerationStructureAddress addresses[] = {{.buffer = geometry}};
    const GirResourceAccess resources[] = {
        {backing, GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_WRITE},
    };
    GirValueId built;
    gir_build_acceleration_structures(module, builds, addresses, 1, resources, 1, &built);
    CHECK(built != backing);
    CHECK(gir_module_resource_root(module, built) == backing);

    const GirIR *result = gir_module_get(module, built);
    CHECK(result->kind == GIR_IR_PASS_RESULT && result->pass_result.resource == backing);
    const GirIR *build = gir_module_get(module, result->pass_result.completion);
    CHECK(build->kind == GIR_IR_BUILD_ACCELERATION_STRUCTURES);
    const GirBuildAccelerationStructures *node = &build->build_acceleration_structures;
    CHECK(node->builds == builds);
    CHECK(node->addresses_len == 1 && node->addresses[0].buffer == geometry);
    CHECK(node->resources_len == 2);
    CHECK(node->resources[0].resource == backing);
    CHECK(
        gir_module_resolve_access(module, node->resources[0].access) ==
        GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_WRITE
    );
    CHECK(node->resources[1].resource == geometry);
    CHECK(
        gir_module_resolve_access(module, node->resources[1].access) ==
        GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_READ
    );

    const GirValueId end = gir_export_to(
        module,
        built,
        GIR_ACCESS_COMPUTE_ACCELERATION_STRUCTURE_READ,
        GIR_DOMAIN_GRAPHICS
    );
    GirProgram *program = gir_module_compile(module, GIR_NULLPTR, 1, &end);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        CHECK(program_count(program, GIR_IR_BUILD_ACCELERATION_STRUCTURES) == 1);
        CHECK(
            program_index(program, builds) < program_index(program, result->pass_result.completion)
        );
        CHECK(
            program_index(program, geometry) <
            program_index(program, result->pass_result.completion)
        );
        CHECK(
            program_index(program, result->pass_result.completion) < program_index(program, built)
        );
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_acceleration_structure_scratch_access_merges(void) {
    GirModule *module = gir_module_new();
    const GirValueId backing = gir_transient_buffer(module, &(GirBufferInfo){.size = 4096});
    const GirValueId scratch = gir_transient_buffer(module, &(GirBufferInfo){.size = 4096});
    const GirValueId builds = gir_declare_acceleration_structure_builds_var(module, "builds");
    const GirAccelerationStructureAddress addresses[] = {
        {.kind = GIR_ACCELERATION_STRUCTURE_ADDRESS_SCRATCH, .buffer = scratch},
        {.kind = GIR_ACCELERATION_STRUCTURE_ADDRESS_SCRATCH, .buffer = backing},
        {.kind = GIR_ACCELERATION_STRUCTURE_ADDRESS_INSTANCES, .buffer = scratch},
    };
    const GirResourceAccess resources[] = {
        {backing, GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_WRITE},
        {scratch, GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_WRITE},
    };
    GirValueId built[2];
    gir_build_acceleration_structures(module, builds, addresses, 3, resources, 2, built);
    CHECK(gir_module_resource_root(module, built[0]) == backing);
    CHECK(gir_module_resource_root(module, built[1]) == scratch);

    const GirIR *result = gir_module_get(module, built[1]);
    const GirBuildAccelerationStructures *node =
        &gir_module_get(module, result->pass_result.completion)->build_acceleration_structures;
    CHECK(node->addresses_len == 3);
    CHECK(node->resources_len == 2);
    CHECK(node->resources[0].resource == backing && node->resources[1].resource == scratch);
    CHECK(
        gir_module_resolve_access(module, node->resources[0].access) ==
        GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_RW
    );
    CHECK(
        gir_module_resolve_access(module, node->resources[1].access) ==
        GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_RW
    );
    gir_module_free(module);
}

static void
test_acceleration_structure_misuse_is_dropped(void) {
    GirModule *module = gir_module_new();
    const GirValueId backing = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirImageInfo info = untyped_info();
    const GirValueId image = gir_transient_image(module, &info);
    const GirValueId builds = gir_declare_acceleration_structure_builds_var(module, "builds");
    const GirValueId pool_variable = gir_declare_query_pool_var(module, "pool");
    const GirValueId number = gir_declare_u32_var(module, "number", 0);
    const GirValueId constant = gir_module_lower_u32(module, 1);
    const GirExternalAccelerationStructure structure = {.handle = 1};
    const GirExternalAccelerationStructure null_structure = {0};
    const GirResourceAccess resources[] = {
        {backing, GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_WRITE},
    };
    const GirResourceAccess image_resources[] = {
        {image, GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_WRITE},
    };
    const usize before = module->instructions.len;
    GirValueId built;

    gir_build_acceleration_structures(module, number, GIR_NULLPTR, 0, resources, 1, &built);
    CHECK(built == backing);
    gir_build_acceleration_structures(module, constant, GIR_NULLPTR, 0, resources, 1, &built);
    CHECK(built == backing);
    gir_build_acceleration_structures(
        module,
        GIR_INVALID_VALUE,
        GIR_NULLPTR,
        0,
        resources,
        1,
        &built
    );
    CHECK(built == backing);
    gir_build_acceleration_structures(module, builds, GIR_NULLPTR, 0, image_resources, 1, &built);
    CHECK(built == image);
    const GirAccelerationStructureAddress image_address = {.buffer = image};
    gir_build_acceleration_structures(module, builds, &image_address, 1, resources, 1, &built);
    CHECK(built == backing);
    gir_build_acceleration_structures(module, builds, GIR_NULLPTR, 0, GIR_NULLPTR, 0, &built);

    CHECK(
        gir_write_acceleration_structure_properties(
            module,
            backing,
            &null_structure,
            pool_variable,
            0
        ) == backing
    );
    CHECK(
        gir_write_acceleration_structure_properties(module, image, &structure, pool_variable, 0) ==
        image
    );
    CHECK(
        gir_write_acceleration_structure_properties(module, backing, &structure, number, 0) ==
        backing
    );
    CHECK(
        gir_write_acceleration_structure_properties(
            module,
            backing,
            &structure,
            GIR_INVALID_VALUE,
            0
        ) == backing
    );
    CHECK(
        gir_copy_acceleration_structure(
            module,
            backing,
            image,
            &structure,
            &structure,
            GIR_ACCELERATION_STRUCTURE_COPY_MODE_CLONE
        ) == image
    );
    CHECK(
        gir_copy_acceleration_structure(
            module,
            image,
            backing,
            &structure,
            &structure,
            GIR_ACCELERATION_STRUCTURE_COPY_MODE_CLONE
        ) == backing
    );
    CHECK(
        gir_copy_acceleration_structure(
            module,
            backing,
            backing,
            &null_structure,
            &structure,
            GIR_ACCELERATION_STRUCTURE_COPY_MODE_CLONE
        ) == backing
    );
    CHECK(
        gir_copy_acceleration_structure(
            module,
            backing,
            backing,
            &structure,
            &null_structure,
            GIR_ACCELERATION_STRUCTURE_COPY_MODE_CLONE
        ) == backing
    );
    CHECK(
        gir_copy_acceleration_structure(
            module,
            backing,
            backing,
            &structure,
            &structure,
            (GirAccelerationStructureCopyMode)7
        ) == backing
    );
    CHECK(module->instructions.len == before);
    gir_module_free(module);
}

static void
test_acceleration_structure_queries_and_copies(void) {
    GirModule *module = gir_module_new();
    const GirValueId source = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirValueId destination = gir_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirValueId pool =
        gir_transient_query_pool(module, GIR_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE, 4);
    const GirValueId pool_variable = gir_declare_query_pool_var(module, "pool");
    const GirExternalAccelerationStructure structure = {.handle = 11};
    const GirExternalAccelerationStructure other = {.handle = 12};

    const GirValueId from_pool =
        gir_write_acceleration_structure_properties(module, source, &structure, pool, 2);
    const GirIR *properties = gir_module_get(module, from_pool);
    CHECK(properties->kind == GIR_IR_WRITE_ACCELERATION_STRUCTURE_PROPERTIES);
    const GirWriteAccelerationStructureProperties *write =
        &properties->write_acceleration_structure_properties;
    CHECK(write->source == source && write->queries == pool);
    CHECK(write->structure.handle == 11 && write->first_query == 2);
    CHECK(gir_module_resource_root(module, from_pool) == source);

    const GirValueId from_variable =
        gir_write_acceleration_structure_properties(module, from_pool, &structure, pool_variable, 0);
    CHECK(from_variable != from_pool);
    CHECK(
        gir_module_get(module, from_variable)->write_acceleration_structure_properties.queries ==
        pool_variable
    );
    CHECK(gir_module_resource_root(module, from_variable) == source);

    const GirValueId copied = gir_copy_acceleration_structure(
        module,
        from_variable,
        destination,
        &structure,
        &other,
        GIR_ACCELERATION_STRUCTURE_COPY_MODE_COMPACT
    );
    const GirCopyAccelerationStructure *copy =
        &gir_module_get(module, copied)->copy_acceleration_structure;
    CHECK(copy->src == from_variable && copy->dst == destination);
    CHECK(copy->source.handle == 11 && copy->destination.handle == 12);
    CHECK(copy->mode == GIR_ACCELERATION_STRUCTURE_COPY_MODE_COMPACT);
    CHECK(gir_module_resource_root(module, copied) == destination);

    GirProgram *program = gir_module_compile(module, GIR_NULLPTR, 1, &copied);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        CHECK(program_count(program, GIR_IR_WRITE_ACCELERATION_STRUCTURE_PROPERTIES) == 2);
        CHECK(program_count(program, GIR_IR_COPY_ACCELERATION_STRUCTURE) == 1);
        CHECK(program_index(program, pool) < program_index(program, from_pool));
        CHECK(program_index(program, from_variable) < program_index(program, copied));
        gir_program_free(program);
    }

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
    const GirValueId condition = gir_declare_bool_var(module, "condition", true);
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

    GirProgram *program = gir_module_compile(module, GIR_NULLPTR, 1, &phi);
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
    const GirValueId condition = gir_declare_bool_var(module, "condition", true);
    const GirValueId branch = gir_module_lower_branch_conditional(module, condition, 1, 2);
    gir_module_lower_return(module);
    CHECK(gir_module_compile(module, GIR_NULLPTR, 1, &branch) == GIR_NULLPTR);
    gir_module_lower_label(module, 1);
    gir_module_lower_label(module, 2);
    gir_module_lower_return(module);
    GirProgram *program = gir_module_compile(module, GIR_NULLPTR, 1, &branch);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        gir_program_free(program);
    }

    gir_module_lower_label(module, 2);
    CHECK(gir_module_compile(module, GIR_NULLPTR, 1, &branch) == GIR_NULLPTR);
    gir_module_free(module);
}

static void
test_zeroed_infos_get_defaults(void) {
    GirModule *module = gir_module_new();
    const GirImageInfo image_info = {.extent = {.width = 4, .height = 4}};
    const GirValueId image = gir_transient_image(module, &image_info);
    const GirConstructImage *construct = &gir_module_get(module, image)->construct_image;
    const GirExtent3D extent = gir_module_get(module, construct->extent)->constant.extent3d;
    CHECK(extent.width == 4 && extent.height == 4 && extent.depth == 1);
    CHECK(construct->image_type == GIR_IMAGE_TYPE_2D);
    CHECK(construct->view_type == GIR_IMAGE_VIEW_TYPE_2D);
    CHECK(construct->samples == GIR_SAMPLES_1);
    CHECK(gir_module_get(module, construct->level_count)->constant.u32 == 1);
    CHECK(gir_module_get(module, construct->layer_count)->constant.u32 == 1);

    const GirBufferInfo buffer_info = {.size = 64};
    const GirValueId buffer = gir_transient_buffer(module, &buffer_info);
    CHECK(gir_module_get(module, buffer)->construct_buffer.location == GIR_MEMORY_LOCATION_GPU_ONLY);

    const GirValueId whole = gir_view(
        module,
        image,
        &GIR_SUBRESOURCE_WHOLE,
        GIR_FORMAT_UNDEFINED,
        GIR_IMAGE_VIEW_TYPE_AUTO
    );
    const GirSubresource range = gir_module_get(module, whole)->view.range;
    CHECK(range.level_count == GIR_REMAINING && range.layer_count == GIR_REMAINING);
    gir_module_free(module);
}

int
main(void) {
    test_interning();
    test_transient_buffer();
    test_import_buffer();
    test_transient_image();
    test_import_image();
    test_zeroed_infos_get_defaults();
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
    test_export_follows_other_uses();
    test_export_follows_a_pass_that_reads();
    test_use_after_export_is_rejected();
    test_variable_declarations();
    test_variables_with_matching_initial_values_keep_separate_slots();
    test_buffer_variable();
    test_image_variable();
    test_variables_feed_values();
    test_query_pools();
    test_acceleration_structure_builds();
    test_acceleration_structure_scratch_access_merges();
    test_acceleration_structure_misuse_is_dropped();
    test_acceleration_structure_queries_and_copies();
    test_control_flow_labels();
    test_compile_rejects_missing_labels();

    return gir_test_failed;
}
