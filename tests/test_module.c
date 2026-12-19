#include "compiler/gir_program.h"
#include "compiler/gir_shape.h"
#include "ir/gir_module.h"
#include "ir/gir_ssa.h"

#include "test.h"
#include "test_view.h"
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

    return gir_ssa_transient_image(module, &info);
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

static GIR_BOOL
is_global_kind(GirIRKind kind) {
    return kind == GIR_IR_TYPE || kind == GIR_IR_CONST || kind == GIR_IR_CONSTRUCT_BUFFER;
}

static usize
program_count(const GirModule *module, const GirProgram *program, GirIRKind kind) {
    const GirProgramView view = view_of(module, program);
    usize count = 0;
    for (usize i = 0; i < program->instructions_len; i++) {
        count += gir_program_view_get(&view, program->instructions[i])->kind == kind;
    }

    return count;
}

static void
test_interning(void) {
    GirModule *module = gir_module_new();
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
    CHECK(module->instructions.len == 5);

    const GirValueId access = gir_module_lower_access(module, GIR_ACCESS_COPY_READ);
    CHECK(gir_module_lower_access(module, GIR_ACCESS_COPY_READ) == access);
    CHECK(gir_module_lower_access(module, GIR_ACCESS_COPY_WRITE) != access);
    CHECK(gir_module_resolve_access(module, access) == GIR_ACCESS_COPY_READ);
    CHECK(module->instructions.len == 7);
    gir_module_free(module);
}

static void
test_transient_buffer(void) {
    GirModule *module = gir_module_new();
    const GirBufferInfo info = {
        .size = GIR_GB(5),
        .usage = GIR_BUFFER_USAGE_STORAGE,
        .location = GIR_MEMORY_LOCATION_CPU_TO_GPU,
        .name = "upload",
    };
    const GirValueId buffer = gir_ssa_transient_buffer(module, &info);
    const GirValueId root =
        gir_ssa_export_to(module, buffer, GIR_ACCESS_COPY_READ, GIR_DOMAIN_TRANSFER);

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
    CHECK(construct->name != info.name);
    CHECK(strcmp(construct->name, info.name) == 0);
    CHECK(construct->size == info.size);

    const GirIR *initial_access = gir_module_get(module, construct->initial_access);
    CHECK(initial_access->kind == GIR_IR_CONST);
    CHECK(initial_access->constant.kind == GIR_CONST_ACCESS);
    CHECK(initial_access->constant.access == GIR_ACCESS_NONE);
    CHECK(gir_module_is_buffer(module, buffer));
    CHECK(!gir_module_is_image(module, buffer));

    const GirBufferInfo unnamed = {.size = 4};
    const GirIR *unnamed_ir = gir_module_get(module, gir_ssa_transient_buffer(module, &unnamed));
    CHECK(unnamed_ir->construct_buffer.name == GIR_NULLPTR);

    GirProgram *program = gir_module_compile_roots(module, GIR_NULLPTR, 1, &root);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        // the type, the constants and the construct lead, the export follows them
        CHECK(program->instructions_len == 5);
        CHECK(program->instructions[4] == root);
        CHECK(program_index(program, buffer) < program_index(program, root));
        CHECK(program_index(program, construct->initial_access) < program_index(program, buffer));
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
    const GirValueId buffer = gir_ssa_import_buffer(module, &imported, GIR_ACCESS_COMPUTE_READ);
    const GirIR *ir = gir_module_get(module, buffer);
    CHECK(ir->kind == GIR_IR_CONSTRUCT_BUFFER);
    CHECK(ir->construct_buffer.is_imported);
    CHECK(ir->construct_buffer.buffer.external.handle == 11);
    CHECK(ir->construct_buffer.buffer.external.driver_data == 12);
    CHECK(ir->construct_buffer.buffer.offset == 16);
    CHECK(ir->construct_buffer.buffer.size == 256);
    CHECK(ir->construct_buffer.location == GIR_MEMORY_LOCATION_UNKNOWN);
    CHECK(ir->construct_buffer.name == GIR_NULLPTR);
    CHECK(ir->construct_buffer.size == 256);
    CHECK(
        gir_module_resolve_access(module, ir->construct_buffer.initial_access) ==
        GIR_ACCESS_COMPUTE_READ
    );

    gir_ssa_set_name(module, buffer, "named");
    const GirIR *named = gir_module_get(module, buffer);
    CHECK(strcmp(named->construct_buffer.name, "named") == 0);
    gir_ssa_set_name(module, buffer, "");
    CHECK(gir_module_get(module, buffer)->construct_buffer.name == GIR_NULLPTR);

    const GirValueId access = gir_module_lower_access(module, GIR_ACCESS_NONE);
    const usize before = module->instructions.len;
    CHECK(gir_ssa_set_name(module, access, "ignored") == access);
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

    const GirValueId image = gir_ssa_transient_image(module, &info);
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
    CHECK(construct->base_level == 0);
    CHECK(construct->level_count == 3);
    CHECK(construct->base_layer == 0);
    CHECK(construct->layer_count == 2);
    CHECK(construct->extent.width == 64 && construct->extent.height == 32);
    CHECK(gir_module_resolve_access(module, construct->initial_access) == GIR_ACCESS_NONE);
    CHECK(construct->name != info.name);
    CHECK(strcmp(construct->name, "target") == 0);
    CHECK(gir_module_is_image(module, image));
    CHECK(!gir_module_is_buffer(module, image));
    CHECK(gir_module_resource_root(module, image) == image);

    GirImageInfo single = untyped_info();
    const GirIR *plain = gir_module_get(module, gir_ssa_transient_image(module, &single));
    CHECK(plain->construct_image.view_type == GIR_IMAGE_VIEW_TYPE_2D);
    CHECK(plain->construct_image.name == GIR_NULLPTR);
    CHECK(plain->construct_image.view_formats == GIR_NULLPTR);
    single.image_type = GIR_IMAGE_TYPE_3D;
    CHECK(
        gir_module_get(module, gir_ssa_transient_image(module, &single))
            ->construct_image.view_type == GIR_IMAGE_VIEW_TYPE_3D
    );
    single.image_type = GIR_IMAGE_TYPE_1D;
    single.array_layers = 2;
    CHECK(
        gir_module_get(module, gir_ssa_transient_image(module, &single))
            ->construct_image.view_type == GIR_IMAGE_VIEW_TYPE_1D_ARRAY
    );
    single.view_type = GIR_IMAGE_VIEW_TYPE_CUBE;
    CHECK(
        gir_module_get(module, gir_ssa_transient_image(module, &single))
            ->construct_image.view_type == GIR_IMAGE_VIEW_TYPE_CUBE
    );

    GirImageInfo sized_info = untyped_info();
    sized_info.extent = (GirExtent3D){8, 8, 1};
    const GirValueId sized = gir_ssa_transient_image(module, &sized_info);
    const GirExtent3D sized_extent = gir_module_get(module, sized)->construct_image.extent;
    CHECK(sized_extent.width == 8 && sized_extent.height == 8 && sized_extent.depth == 1);
    gir_module_free(module);
}

static void
test_import_image(void) {
    GirModule *module = gir_module_new();
    const GirImage source = imported_image();
    const GirValueId image = gir_ssa_import_image(module, &source, GIR_ACCESS_FRAGMENT_SAMPLED);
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
    CHECK(construct->base_level == 1);
    CHECK(construct->level_count == 3);
    CHECK(construct->base_layer == 2);
    CHECK(construct->layer_count == 4);
    CHECK(construct->name == GIR_NULLPTR);
    CHECK(
        gir_module_resolve_access(module, construct->initial_access) == GIR_ACCESS_FRAGMENT_SAMPLED
    );
    CHECK(construct->extent.height == 32);
    CHECK(gir_module_is_image(module, image));

    gir_ssa_set_name(module, image, "target");
    CHECK(strcmp(gir_module_get(module, image)->construct_image.name, "target") == 0);
    gir_module_free(module);
}

static void
test_views(void) {
    GirModule *module = gir_module_new();
    GirImageInfo info = untyped_info();
    info.mip_levels = 4;
    info.array_layers = 3;
    const GirValueId image = gir_ssa_transient_image(module, &info);

    const GirSubresource range =
        {.base_level = 1, .level_count = 2, .base_layer = 1, .layer_count = 1};
    const GirValueId view =
        gir_ssa_view(module, image, &range, GIR_FORMAT_RGBA8_UNORM, GIR_IMAGE_VIEW_TYPE_2D);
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

    const GirValueId nested = gir_ssa_mip(module, view, 3);
    CHECK(gir_module_get(module, nested)->view.root == image);
    CHECK(gir_subresource_equal(gir_module_resource_range(module, nested), gir_subresource_mip(3)));

    const GirValueId sub = gir_ssa_subrange(module, image, 1, 2, 0, 3);
    const GirSubresource sub_range = {1, 2, 0, 3};
    CHECK(gir_subresource_equal(gir_module_get(module, sub)->view.range, sub_range));
    CHECK(gir_module_get(module, sub)->view.format == GIR_FORMAT_UNDEFINED);
    CHECK(gir_module_get(module, sub)->view.view_type == GIR_IMAGE_VIEW_TYPE_AUTO);

    const GirValueId whole = gir_ssa_whole(module, image);
    CHECK(gir_subresource_is_whole(gir_module_resource_range(module, whole)));

    const GirValueId buffer = gir_ssa_transient_buffer(module, &(GirBufferInfo){.size = 8});
    const usize before = module->instructions.len;
    CHECK(
        gir_ssa_view(module, buffer, &range, GIR_FORMAT_UNDEFINED, GIR_IMAGE_VIEW_TYPE_AUTO) ==
        buffer
    );
    CHECK(gir_ssa_mip(module, buffer, 0) == buffer);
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
    const GirValueId image = gir_ssa_transient_image(module, &info);
    const GirSubresource whole = gir_subresource_whole();
    const GirValueId floating =
        gir_ssa_view(module, image, &whole, GIR_FORMAT_R32_FLOAT, GIR_IMAGE_VIEW_TYPE_AUTO);
    const GirValueId integer =
        gir_ssa_view(module, image, &whole, GIR_FORMAT_R32_UINT, GIR_IMAGE_VIEW_TYPE_AUTO);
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
    const GirValueId texture = gir_ssa_transient_image(module, &info);
    const GirValueId staging = gir_ssa_import_buffer(
        module,
        &(GirBuffer){.external = {.handle = 1}, .size = 1024},
        GIR_ACCESS_HOST_WRITE
    );
    const GirValueId uploaded =
        gir_ssa_copy_buffer_to_image(module, staging, gir_ssa_mip(module, texture, 0));
    const GirValueId mipped = gir_ssa_generate_mips(module, uploaded, 0, 3);
    const GirValueId root =
        gir_ssa_export_to(module, mipped, GIR_ACCESS_FRAGMENT_SAMPLED, GIR_DOMAIN_GRAPHICS);

    CHECK(gir_module_resource_root(module, mipped) == texture);
    CHECK(gir_subresource_is_whole(gir_module_resource_range(module, mipped)));
    GirProgram *program = gir_module_compile_roots(module, GIR_NULLPTR, 1, &root);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        CHECK(program_count(module, program, GIR_IR_BLIT) == 2);
        gir_program_free(program);
    }

    const GirValueId single = default_image(module);
    const GirValueId single_root = gir_ssa_generate_mips(module, single, 0, 1);
    CHECK(gir_module_get(module, single_root)->kind == GIR_IR_VIEW);
    CHECK(gir_module_resource_root(module, single) == single);
    program = gir_module_compile_roots(module, GIR_NULLPTR, 1, &single_root);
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
        gir_ssa_acquire_next_image(module, &external, GIR_FORMAT_BGRA8_SRGB, GIR_SAMPLES_1, &extent);
    const GirIR *ir = gir_module_get(module, image);
    CHECK(ir->kind == GIR_IR_SWAPCHAIN_IMAGE);
    CHECK(ir->swapchain_image.format == GIR_FORMAT_BGRA8_SRGB);
    CHECK(ir->swapchain_image.samples == GIR_SAMPLES_1);
    CHECK(ir->swapchain_image.extent.width == 1280 && ir->swapchain_image.extent.height == 720);
    const GirIR *acquire = gir_module_get(module, ir->swapchain_image.acquire);
    CHECK(acquire->kind == GIR_IR_ACQUIRE_NEXT_IMAGE);
    CHECK(acquire->acquire_next_image.swapchain.handle == 5);
    CHECK(acquire->acquire_next_image.swapchain.driver_data == 6);
    CHECK(gir_module_is_image(module, image));
    CHECK(gir_ir_underlying_object(ir).kind == GIR_UNDERLYING_BASE);

    const GirExternalSwapchain other = {.handle = 7};
    const GirValueId second =
        gir_ssa_acquire_next_image(module, &other, GIR_FORMAT_RGBA8_UNORM, GIR_SAMPLES_4, &extent);
    const GirIR *second_ir = gir_module_get(module, second);
    CHECK(second != image && second_ir->swapchain_image.acquire != ir->swapchain_image.acquire);
    CHECK(second_ir->swapchain_image.samples == GIR_SAMPLES_4);
    CHECK(
        gir_module_get(module, second_ir->swapchain_image.acquire)
            ->acquire_next_image.swapchain.handle == 7
    );

    const GirValueId presented = gir_ssa_present(module, image);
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
    const GirValueId buffer = gir_ssa_import_buffer(module, &imported, GIR_ACCESS_COMPUTE_READ);
    GirValueId exported = buffer;
    for (u32 i = 0; i < 300; i++) {
        exported = gir_ssa_export_to(module, exported, GIR_ACCESS_COMPUTE_READ, GIR_DOMAIN_COMPUTE);
    }

    CHECK(gir_module_resource_root(module, exported) == buffer);
    CHECK(gir_module_is_buffer(module, exported));
    const GirIR *ir = gir_module_get(module, exported);
    CHECK(ir->kind == GIR_IR_EXPORT);
    CHECK(ir->export.dst_domain == GIR_DOMAIN_COMPUTE);
    CHECK(gir_module_resolve_resource(module, exported) == gir_module_get(module, buffer));
    CHECK(gir_module_resolve_resource(module, GIR_INVALID_VALUE) == GIR_NULLPTR);
    CHECK(gir_module_resource_root(module, GIR_INVALID_VALUE) == GIR_INVALID_VALUE);

    GirProgram *program = gir_module_compile_roots(module, GIR_NULLPTR, 1, &exported);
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
    const GirValueId image = gir_ssa_transient_image(module, &(GirImageInfo){0});
    const GirClearValue black = {.color_f32 = {0.0f, 0.0f, 0.0f, 1.0f}};
    const GirValueId cleared = gir_ssa_clear(module, image, &black);
    const GirIR *clear = gir_module_get(module, cleared);
    CHECK(clear->kind == GIR_IR_CLEAR);
    CHECK(clear->clear.attachment == image);
    CHECK(clear->clear.color.color_f32[0] == 0.0f);
    CHECK(clear->clear.color.color_f32[3] == 1.0f);
    CHECK(gir_module_resource_root(module, cleared) == image);

    const GirClearValue white = {.color_f32 = {1.0f, 1.0f, 1.0f, 1.0f}};
    const GirValueId from = gir_ssa_clear(module, cleared, &white);
    CHECK(gir_module_get(module, from)->clear.attachment == cleared);
    CHECK(gir_module_get(module, from)->clear.color.color_f32[0] == 1.0f);

    const GirValueId dst = default_image(module);
    const GirValueId blit = gir_ssa_blit(module, from, dst, GIR_FILTER_NEAREST);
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
    const GirValueId scratch = gir_ssa_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirValueId filled = gir_ssa_fill_buffer(module, scratch, 1, 0, GIR_WHOLE_SIZE);
    const GirValueId image = default_image(module);
    const GirClearValue black = {.color_f32 = {0.0f, 0.0f, 0.0f, 1.0f}};
    const GirValueId root = gir_ssa_clear(module, image, &black);
    CHECK(gir_ssa_keep(module, filled) == filled);
    CHECK(module->kept.len == 1);

    GirProgram *program = gir_module_compile_roots(module, GIR_NULLPTR, 1, &root);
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
    const GirValueId src = gir_ssa_transient_buffer(module, &(GirBufferInfo){.size = GIR_GB(5)});
    const GirValueId dst = gir_ssa_transient_buffer(module, &(GirBufferInfo){.size = GIR_GB(6)});
    const GirValueId whole = gir_ssa_fill_buffer(module, src, 0, 0, GIR_WHOLE_SIZE);
    const GirValueId fill = gir_ssa_fill_buffer(module, whole, 0xaabbccddu, GIR_GB(4), 16);
    const u8 expected_data[] = {1, 2, 3, 4};
    u8 data[sizeof(expected_data)];
    memcpy(data, expected_data, sizeof(data));
    const GirValueId update = gir_ssa_update_buffer(module, fill, sizeof(data), data, GIR_GB(4));
    memset(data, 0, sizeof(data));
    const GirBufferCopy region = {.src_offset = GIR_GB(4), .dst_offset = 32, .size = 16};
    const GirValueId copy = gir_ssa_copy_buffer(module, update, dst, &region);
    const GirValueId root = gir_ssa_copy_buffer(module, copy, src, GIR_NULLPTR);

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
    CHECK(update_ir->update_buffer.data_len == sizeof(expected_data));
    CHECK(memcmp(update_ir->update_buffer.data, expected_data, sizeof(expected_data)) == 0);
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

    GirProgram *program = gir_module_compile_roots(module, GIR_NULLPTR, 1, &root);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        // the types, constants and constructs lead the program
        usize globals = 0;
        while (globals < program->instructions_len &&
               is_global_kind(program_get(module, program, program->instructions[globals])->kind)) {
            globals++;
        }

        CHECK(globals != 0 && program_index(program, dst) < globals);
        const usize entry = globals - 1;
        const usize barriers = program_count(module, program, GIR_IR_BARRIER);
        CHECK(barriers == 4);
        CHECK(program->instructions_len == globals + 5 + barriers);
        const GirValueId ordered[] = {whole, fill, update, copy, root};
        usize at = entry;
        for (usize i = 0; i < sizeof(ordered) / sizeof(ordered[0]); i++) {
            do {
                at++;
            } while (at < program->instructions_len &&
                     program_get(module, program, program->instructions[at])->kind ==
                         GIR_IR_BARRIER);
            CHECK(at < program->instructions_len && program->instructions[at] == ordered[i]);
        }

        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_buffer_region_survive_compilation(void) {
    GirModule *module = gir_module_new();
    const GirValueId source = gir_ssa_import_buffer(
        module,
        &(GirBuffer){.external = {.handle = 1}, .size = 512},
        GIR_ACCESS_HOST_WRITE
    );
    const GirValueId destination = gir_ssa_transient_buffer(module, &(GirBufferInfo){.size = 512});
    const GirValueId filled = gir_ssa_fill_buffer(module, destination, 0xaabbccddu, 16, 64);
    const GirBufferCopy region = {.src_offset = 32, .dst_offset = 128, .size = 80};
    const GirValueId copied = gir_ssa_copy_buffer(module, source, filled, &region);

    GirProgram *program = gir_module_compile_roots(module, GIR_NULLPTR, 1, &copied);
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
    const GirValueId buffer = gir_ssa_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirValueId other = gir_ssa_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirValueId image = default_image(module);
    const u32 words[] = {1, 2, 3, 4};
    u8 big[GIR_KB(64) + 4] = {0};
    const usize before = module->instructions.len;

    CHECK(gir_ssa_fill_buffer(module, image, 0, 0, GIR_WHOLE_SIZE) == image);
    CHECK(gir_ssa_copy_buffer(module, image, buffer, GIR_NULLPTR) == buffer);
    CHECK(gir_ssa_copy_buffer(module, buffer, image, GIR_NULLPTR) == image);
    CHECK(gir_ssa_update_buffer(module, buffer, 0, words, 0) == buffer);
    CHECK(gir_ssa_update_buffer(module, buffer, sizeof(words), GIR_NULLPTR, 0) == buffer);
    CHECK(gir_ssa_update_buffer(module, buffer, sizeof(words), words, 2) == buffer);
    CHECK(gir_ssa_update_buffer(module, buffer, 6, words, 0) == buffer);
    CHECK(gir_ssa_update_buffer(module, buffer, GIR_KB(64) + 4, big, 0) == buffer);
    CHECK(gir_ssa_update_buffer(module, image, sizeof(words), words, 0) == image);
    CHECK(module->instructions.len == before);

    CHECK(gir_ssa_update_buffer(module, buffer, GIR_KB(64), big, 0) != buffer);
    CHECK(gir_ssa_copy_buffer(module, buffer, other, GIR_NULLPTR) != other);
    gir_module_free(module);
}

static void
test_update_buffer(void) {
    GirModule *module = gir_module_new();
    const GirValueId buffer = gir_ssa_transient_buffer(module, &(GirBufferInfo){.size = 64});
    u32 words[] = {1, 2, 3, 4};
    const GirValueId updated = gir_ssa_update_buffer(module, buffer, sizeof(words), words, 8);
    const GirIR *ir = gir_module_get(module, updated);
    CHECK(updated != buffer);
    CHECK(ir->kind == GIR_IR_UPDATE_BUFFER);
    CHECK(ir->update_buffer.buffer == buffer);
    CHECK(ir->update_buffer.offset == 8);
    CHECK(ir->update_buffer.data_len == sizeof(words));
    CHECK(gir_module_resource_root(module, updated) == buffer);

    // the module owns a copy, so the caller's bytes can change after the call
    CHECK((const void *)ir->update_buffer.data != (const void *)words);
    memset(words, 0, sizeof(words));
    const u32 expected[] = {1, 2, 3, 4};
    CHECK(memcmp(ir->update_buffer.data, expected, sizeof(expected)) == 0);
    gir_module_free(module);
}

static void
test_image_transfers(void) {
    GirModule *module = gir_module_new();
    GirImageInfo info = untyped_info();
    info.mip_levels = 3;
    info.array_layers = 2;
    const GirValueId image = gir_ssa_transient_image(module, &info);
    const GirSubresource range =
        {.base_level = 1, .level_count = 1, .base_layer = 1, .layer_count = 1};
    const GirValueId view =
        gir_ssa_view(module, image, &range, GIR_FORMAT_UNDEFINED, GIR_IMAGE_VIEW_TYPE_AUTO);
    const GirValueId buffer = gir_ssa_import_buffer(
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

    const GirValueId upload = gir_ssa_copy_buffer_to_image_region(module, buffer, view, &region);
    const GirIR *upload_ir = gir_module_get(module, upload);
    CHECK(upload_ir->kind == GIR_IR_COPY_BUFFER_TO_IMAGE);
    CHECK(upload_ir->copy_buffer_to_image.buffer == buffer);
    CHECK(upload_ir->copy_buffer_to_image.image == view);
    CHECK(upload_ir->copy_buffer_to_image.has_region);
    CHECK(memcmp(&upload_ir->copy_buffer_to_image.region, &region, sizeof(region)) == 0);
    CHECK(gir_module_resource_root(module, upload) == image);
    CHECK(gir_subresource_equal(gir_module_resource_range(module, upload), range));

    const GirValueId readback = gir_ssa_copy_image_to_buffer_region(module, view, buffer, &region);
    const GirIR *readback_ir = gir_module_get(module, readback);
    CHECK(readback_ir->kind == GIR_IR_COPY_IMAGE_TO_BUFFER);
    CHECK(readback_ir->copy_image_to_buffer.image == view);
    CHECK(readback_ir->copy_image_to_buffer.buffer == buffer);
    CHECK(readback_ir->copy_image_to_buffer.has_region);
    CHECK(memcmp(&readback_ir->copy_image_to_buffer.region, &region, sizeof(region)) == 0);
    CHECK(gir_module_resource_root(module, readback) == buffer);

    const GirValueId whole_upload = gir_ssa_copy_buffer_to_image(module, buffer, image);
    CHECK(!gir_module_get(module, whole_upload)->copy_buffer_to_image.has_region);
    const GirValueId whole_readback = gir_ssa_copy_image_to_buffer(module, image, buffer);
    CHECK(!gir_module_get(module, whole_readback)->copy_image_to_buffer.has_region);
    gir_module_free(module);
}

static void
test_empty_transfer_regions_are_dropped(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = default_image(module);
    const GirValueId buffer = gir_ssa_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirValueId other = default_image(module);
    const usize before = module->instructions.len;
    const GirBufferImageCopy empty = {0};
    const GirImageCopy empty_copy = {0};
    CHECK(gir_ssa_copy_buffer_to_image_region(module, buffer, image, &empty) == image);
    CHECK(gir_ssa_copy_image_to_buffer_region(module, image, buffer, &empty) == buffer);
    CHECK(gir_ssa_copy_image_region(module, image, other, &empty_copy) == other);
    CHECK(gir_ssa_resolve_region(module, image, other, &empty_copy) == other);
    CHECK(module->instructions.len == before);

    const GirBufferImageCopy flat = {.image_extent = {8, 8, 0}};
    CHECK(gir_ssa_copy_buffer_to_image_region(module, buffer, image, &flat) == image);
    CHECK(module->instructions.len == before);
    gir_module_free(module);
}

static void
test_image_copies(void) {
    GirModule *module = gir_module_new();
    const GirValueId src = default_image(module);
    const GirValueId dst = default_image(module);
    const GirValueId buffer = gir_ssa_transient_buffer(module, &(GirBufferInfo){.size = 64});

    const GirValueId copy = gir_ssa_copy_image(module, src, dst);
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
    const GirValueId copy_region = gir_ssa_copy_image_region(module, src, dst, &region);
    const GirIR *region_ir = gir_module_get(module, copy_region);
    CHECK(region_ir->kind == GIR_IR_COPY_IMAGE);
    CHECK(region_ir->copy_image.has_region);
    CHECK(memcmp(&region_ir->copy_image.region, &region, sizeof(region)) == 0);

    const GirValueId resolve = gir_ssa_resolve(module, src, dst);
    const GirIR *resolve_ir = gir_module_get(module, resolve);
    CHECK(resolve_ir->kind == GIR_IR_RESOLVE_IMAGE);
    CHECK(!resolve_ir->resolve_image.has_region);
    CHECK(gir_module_resource_root(module, resolve) == dst);

    const GirValueId resolve_region = gir_ssa_resolve_region(module, src, dst, &region);
    const GirIR *resolve_region_ir = gir_module_get(module, resolve_region);
    CHECK(resolve_region_ir->kind == GIR_IR_RESOLVE_IMAGE);
    CHECK(resolve_region_ir->resolve_image.has_region);
    CHECK(memcmp(&resolve_region_ir->resolve_image.region, &region, sizeof(region)) == 0);

    const usize before = module->instructions.len;
    CHECK(gir_ssa_copy_image_region(module, buffer, dst, &region) == dst);
    CHECK(gir_ssa_copy_image_region(module, src, buffer, &region) == buffer);
    CHECK(gir_ssa_resolve(module, buffer, dst) == dst);
    CHECK(gir_ssa_resolve(module, src, buffer) == buffer);
    CHECK(gir_ssa_resolve_region(module, buffer, dst, &region) == dst);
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
    const GirValueId value = gir_module_lower_access(module, GIR_ACCESS_COPY_READ);
    const GirValueId elements[] = {value, value};
    const GirValueId array = gir_module_lower_array(module, ty, 2, elements);
    const GirValueId root = gir_module_lower_index(module, array, 0);
    const GirValueId unused_type = gir_module_lower_type(
        module,
        (GirType){GIR_TYPE_KIND_BUFFER, GIR_FORMAT_UNDEFINED, GIR_SAMPLES_1}
    );

    const GirValueId roots[] = {root, root};
    const GirValueId expected[] = {ty, value, array, unused_type, root};
    GirProgram *program = gir_module_compile_roots(module, GIR_NULLPTR, 2, roots);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        CHECK(program->instructions_len == sizeof(expected) / sizeof(expected[0]));
        CHECK(memcmp(program->instructions, expected, sizeof(expected)) == 0);
        gir_program_free(program);
    }

    const GirValueId missing = GIR_INVALID_VALUE;
    CHECK(gir_module_compile_roots(module, GIR_NULLPTR, 1, &missing) == GIR_NULLPTR);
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

    return gir_ssa_import_buffer(module, &buffer, GIR_ACCESS_HOST_WRITE);
}

// even when the export is the first root
static void
test_export_follows_other_uses(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = default_image(module);
    const GirClearValue black = {0};
    const GirValueId cleared = gir_ssa_clear(module, image, &black);
    const GirValueId copied = gir_ssa_copy_image_to_buffer(module, cleared, host_buffer(module, 1));
    const GirSubresource whole = {.level_count = 1, .layer_count = 1};
    const GirValueId view =
        gir_ssa_view(module, cleared, &whole, GIR_FORMAT_UNDEFINED, GIR_IMAGE_VIEW_TYPE_AUTO);
    const GirValueId viewed = gir_ssa_copy_image_to_buffer(module, view, host_buffer(module, 2));
    const GirValueId exported =
        gir_ssa_export_to(module, cleared, GIR_ACCESS_COMPUTE_READ, GIR_DOMAIN_COMPUTE);

    const GirValueId roots[] = {exported, copied, viewed};
    GirProgram *program = gir_module_compile_roots(module, GIR_NULLPTR, 3, roots);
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

// a read inside a pass brings the whole pass ahead of the export
static void
test_export_follows_a_pass_that_reads(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = default_image(module);
    const GirClearValue black = {0};
    const GirValueId cleared = gir_ssa_clear(module, image, &black);
    const GirResourceAccess attachments[] = {{cleared, GIR_ACCESS_COMPUTE_READ}};
    GirValueId read;
    gir_ssa_begin_compute(module, attachments, 1);
    const GirValueId begin = (GirValueId)(module->instructions.len - 1);
    gir_bind_compute_pipeline(module, 0);
    gir_dispatch(module, 1, 1, 1);
    gir_ssa_end_compute(module, &read);
    const GirValueId exported =
        gir_ssa_export_to(module, cleared, GIR_ACCESS_TRANSFER_READ, GIR_DOMAIN_TRANSFER);

    const GirValueId roots[] = {exported, read};
    GirProgram *program = gir_module_compile_roots(module, GIR_NULLPTR, 2, roots);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        const usize at = position_of(program, exported);
        CHECK(program_get(module, program, begin)->kind == GIR_IR_BEGIN_COMPUTE);
        CHECK(position_of(program, begin) < at);
        CHECK(program_count(module, program, GIR_IR_END_COMPUTE) == 1);
        for (usize i = 0; i < program->instructions_len; i++) {
            if (program_get(module, program, program->instructions[i])->kind ==
                GIR_IR_END_COMPUTE) {
                CHECK(i < at);
            }
        }

        gir_program_free(program);
    }

    gir_module_free(module);
}

// no order fixes it, so the module does not compile
static void
test_use_after_export_is_rejected(void) {
    GirModule *module = gir_module_new();
    const GirValueId image = default_image(module);
    const GirClearValue black = {0};
    const GirValueId cleared = gir_ssa_clear(module, image, &black);
    const GirValueId exported =
        gir_ssa_export_to(module, cleared, GIR_ACCESS_COMPUTE_READ, GIR_DOMAIN_COMPUTE);
    const GirResourceAccess attachments[] = {
        {exported, GIR_ACCESS_COMPUTE_READ},
        {host_buffer(module, 1), GIR_ACCESS_COMPUTE_WRITE},
    };
    GirValueId results[2];
    gir_ssa_begin_compute(module, attachments, 2);
    gir_bind_compute_pipeline(module, 0);
    gir_dispatch(module, 1, 1, 1);
    gir_ssa_end_compute(module, results);
    const GirValueId late = gir_ssa_copy_image_to_buffer(module, cleared, results[1]);

    CHECK(gir_module_compile_roots(module, GIR_NULLPTR, 1, &late) == GIR_NULLPTR);
    gir_module_free(module);
}

static void
test_buffer_through_passes(void) {
    GirModule *module = gir_module_new();
    const GirValueId buffer = gir_ssa_import_buffer(
        module,
        &(GirBuffer){.external = {.handle = 1}, .size = 256},
        GIR_ACCESS_HOST_WRITE
    );
    CHECK(gir_module_is_buffer(module, buffer));

    u64 size;
    CHECK(gir_module_buffer_size(module, buffer, &size) && size == 256);

    const GirResourceAccess first_attachments[] = {{buffer, GIR_ACCESS_COMPUTE_WRITE}};
    GirValueId written;
    gir_ssa_begin_compute(module, first_attachments, 1);
    gir_bind_compute_pipeline(module, 0);
    gir_dispatch(module, 1, 1, 1);
    gir_ssa_end_compute(module, &written);
    const GirResourceAccess second_attachments[] = {{written, GIR_ACCESS_COMPUTE_READ}};
    GirValueId end;
    gir_ssa_begin_compute(module, second_attachments, 1);
    gir_bind_compute_pipeline(module, 0);
    gir_dispatch(module, 1, 1, 1);
    gir_ssa_end_compute(module, &end);

    CHECK(gir_module_resource_root(module, end) == buffer);
    CHECK(gir_module_buffer_size(module, end, &size) && size == 256);
    GirProgram *program = gir_module_compile_roots(module, GIR_NULLPTR, 1, &end);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        CHECK(program_count(module, program, GIR_IR_CONSTRUCT_BUFFER) == 1);
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_image_queries(void) {
    GirModule *module = gir_module_new();
    GirImageInfo info = untyped_info();
    info.mip_levels = 3;
    const GirValueId image = gir_ssa_transient_image(module, &info);

    GirFormat format;
    GirSamples samples;
    GirExtent3D extent;
    CHECK(gir_module_image_format(module, image, &format, &samples));
    CHECK(format == GIR_FORMAT_RGBA8_SRGB && samples == GIR_SAMPLES_1);
    CHECK(gir_module_image_extent(module, image, &extent));
    CHECK(extent.width == 64 && extent.height == 32 && extent.depth == 1);

    // a view onto a lower mip sees the extent of that mip, and a reformatting view its format
    const GirValueId mip = gir_ssa_mip(module, image, 2);
    CHECK(gir_module_image_extent(module, mip, &extent));
    CHECK(extent.width == 16 && extent.height == 8 && extent.depth == 1);
    const GirSubresource whole = gir_subresource_whole();
    const GirValueId reformatted =
        gir_ssa_view(module, image, &whole, GIR_FORMAT_RGBA8_UNORM, GIR_IMAGE_VIEW_TYPE_AUTO);
    CHECK(gir_module_image_format(module, reformatted, &format, &samples));
    CHECK(format == GIR_FORMAT_RGBA8_UNORM);

    GirImageInfo multisampled = untyped_info();
    multisampled.format = GIR_FORMAT_BGRA8_UNORM;
    multisampled.samples = GIR_SAMPLES_4;
    const GirValueId msaa = gir_ssa_transient_image(module, &multisampled);
    CHECK(gir_module_get(module, msaa)->construct_image.samples == GIR_SAMPLES_4);
    CHECK(gir_module_image_format(module, msaa, &format, &samples));
    CHECK(format == GIR_FORMAT_BGRA8_UNORM && samples == GIR_SAMPLES_4);

    const GirExternalSwapchain external = {.handle = 1};
    const GirExtent2D area = {1280, 720};
    const GirValueId swapchain =
        gir_ssa_acquire_next_image(module, &external, GIR_FORMAT_BGRA8_SRGB, GIR_SAMPLES_1, &area);
    CHECK(gir_module_image_format(module, swapchain, &format, &samples));
    CHECK(format == GIR_FORMAT_BGRA8_SRGB && samples == GIR_SAMPLES_1);
    CHECK(gir_module_image_extent(module, swapchain, &extent));
    CHECK(extent.width == 1280 && extent.height == 720 && extent.depth == 1);

    const GirValueId buffer = gir_ssa_transient_buffer(module, &(GirBufferInfo){.size = 8});
    CHECK(!gir_module_image_format(module, buffer, &format, &samples));
    CHECK(!gir_module_image_extent(module, buffer, &extent));

    GirProgram *program = gir_module_compile_roots(module, GIR_NULLPTR, 1, &image);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        CHECK(program_count(module, program, GIR_IR_CONSTRUCT_IMAGE) == 1);
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_query_pools(void) {
    GirModule *module = gir_module_new();
    CHECK(GIR_QUERY_TYPE_TIMESTAMP == 0);
    CHECK(GIR_QUERY_TYPE_ACCELERATION_STRUCTURE_SIZE == 5);

    const GirValueId pool = gir_ssa_transient_query_pool(module, GIR_QUERY_TYPE_OCCLUSION, 8);
    const GirIR *ir = gir_module_get(module, pool);
    CHECK(ir->kind == GIR_IR_CONSTRUCT_QUERY_POOL);
    CHECK(!ir->construct_query_pool.is_imported);
    CHECK(ir->construct_query_pool.pool.type == GIR_QUERY_TYPE_OCCLUSION);
    CHECK(ir->construct_query_pool.pool.count == 8);
    CHECK(gir_ir_side_effects(ir) == GIR_SIDE_EFFECT_DEFINES);
    CHECK(gir_ssa_transient_query_pool(module, GIR_QUERY_TYPE_OCCLUSION, 8) != pool);

    const GirQueryPool external = {
        .external = {.handle = 3, .driver_data = 4},
        .type = GIR_QUERY_TYPE_TIMESTAMP,
        .count = 16,
    };
    const GirValueId imported = gir_ssa_import_query_pool(module, &external);
    const GirIR *imported_ir = gir_module_get(module, imported);
    CHECK(imported_ir->kind == GIR_IR_CONSTRUCT_QUERY_POOL);
    CHECK(imported_ir->construct_query_pool.is_imported);
    CHECK(imported_ir->construct_query_pool.pool.external.handle == 3);
    CHECK(imported_ir->construct_query_pool.pool.external.driver_data == 4);
    CHECK(imported_ir->construct_query_pool.pool.type == GIR_QUERY_TYPE_TIMESTAMP);
    CHECK(imported_ir->construct_query_pool.pool.count == 16);
    CHECK(gir_ir_side_effects(imported_ir) == GIR_SIDE_EFFECT_DEFINES);

    const GirValueId end = gir_ssa_transient_query_pool(module, GIR_QUERY_TYPE_TIMESTAMP, 1);
    GirProgram *program = gir_module_compile_roots(module, GIR_NULLPTR, 1, &end);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        CHECK(program_count(module, program, GIR_IR_CONSTRUCT_QUERY_POOL) == 1);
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

    const GirValueId geometry = gir_ssa_import_buffer(
        module,
        &(GirBuffer){.external = {.handle = 2}, .size = 4096},
        GIR_ACCESS_HOST_WRITE
    );
    const GirValueId backing = gir_ssa_transient_buffer(module, &(GirBufferInfo){.size = 4096});
    const u32 builds[2] = {1, 2};
    const GirAccelerationStructureAddress addresses[] = {{.buffer = geometry}};
    const GirResourceAccess resources[] = {
        {backing, GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_WRITE},
    };
    GirValueId built;
    gir_ssa_build_acceleration_structures(module, builds, 2, addresses, 1, resources, 1, &built);
    CHECK(built != backing);
    CHECK(gir_module_resource_root(module, built) == backing);

    const GirIR *result = gir_module_get(module, built);
    CHECK(result->kind == GIR_IR_PASS_RESULT && result->pass_result.resource == backing);
    const GirIR *build = gir_module_get(module, result->pass_result.completion);
    CHECK(build->kind == GIR_IR_BUILD_ACCELERATION_STRUCTURES);
    const GirBuildAccelerationStructures *node = &build->build_acceleration_structures;
    CHECK(node->builds == builds && node->builds_len == 2);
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

    const GirValueId end = gir_ssa_export_to(
        module,
        built,
        GIR_ACCESS_COMPUTE_ACCELERATION_STRUCTURE_READ,
        GIR_DOMAIN_GRAPHICS
    );
    GirProgram *program = gir_module_compile_roots(module, GIR_NULLPTR, 1, &end);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        CHECK(program_count(module, program, GIR_IR_BUILD_ACCELERATION_STRUCTURES) == 1);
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
    const GirValueId backing = gir_ssa_transient_buffer(module, &(GirBufferInfo){.size = 4096});
    const GirValueId scratch = gir_ssa_transient_buffer(module, &(GirBufferInfo){.size = 4096});
    const u32 builds[1] = {1};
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
    gir_ssa_build_acceleration_structures(module, builds, 1, addresses, 3, resources, 2, built);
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
    const GirValueId backing = gir_ssa_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirImageInfo info = untyped_info();
    const GirValueId image = gir_ssa_transient_image(module, &info);
    const u32 builds[1] = {1};
    const GirValueId pool = gir_ssa_transient_query_pool(module, GIR_QUERY_TYPE_TIMESTAMP, 1);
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

    gir_ssa_build_acceleration_structures(
        module,
        builds,
        1,
        GIR_NULLPTR,
        0,
        image_resources,
        1,
        &built
    );
    CHECK(built == image);
    const GirAccelerationStructureAddress image_address = {.buffer = image};
    gir_ssa_build_acceleration_structures(module, builds, 1, &image_address, 1, resources, 1, &built);
    CHECK(built == backing);
    gir_ssa_build_acceleration_structures(module, builds, 1, GIR_NULLPTR, 0, GIR_NULLPTR, 0, &built);

    CHECK(
        gir_ssa_write_acceleration_structure_properties(module, backing, &null_structure, pool, 0) ==
        backing
    );
    CHECK(
        gir_ssa_write_acceleration_structure_properties(module, image, &structure, pool, 0) == image
    );
    CHECK(
        gir_ssa_write_acceleration_structure_properties(module, backing, &structure, backing, 0) ==
        backing
    );
    CHECK(
        gir_ssa_write_acceleration_structure_properties(
            module,
            backing,
            &structure,
            GIR_INVALID_VALUE,
            0
        ) == backing
    );
    CHECK(
        gir_ssa_copy_acceleration_structure(
            module,
            backing,
            image,
            &structure,
            &structure,
            GIR_ACCELERATION_STRUCTURE_COPY_MODE_CLONE
        ) == image
    );
    CHECK(
        gir_ssa_copy_acceleration_structure(
            module,
            image,
            backing,
            &structure,
            &structure,
            GIR_ACCELERATION_STRUCTURE_COPY_MODE_CLONE
        ) == backing
    );
    CHECK(
        gir_ssa_copy_acceleration_structure(
            module,
            backing,
            backing,
            &null_structure,
            &structure,
            GIR_ACCELERATION_STRUCTURE_COPY_MODE_CLONE
        ) == backing
    );
    CHECK(
        gir_ssa_copy_acceleration_structure(
            module,
            backing,
            backing,
            &structure,
            &null_structure,
            GIR_ACCELERATION_STRUCTURE_COPY_MODE_CLONE
        ) == backing
    );
    CHECK(
        gir_ssa_copy_acceleration_structure(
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
    const GirValueId source = gir_ssa_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirValueId destination = gir_ssa_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirValueId pool = gir_ssa_transient_query_pool(
        module,
        GIR_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE,
        4
    );
    const GirQueryPool external_pool = {
        .external = {.handle = 9},
        .type = GIR_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE,
        .count = 4,
    };
    const GirValueId imported_pool = gir_ssa_import_query_pool(module, &external_pool);
    const GirExternalAccelerationStructure structure = {.handle = 11};
    const GirExternalAccelerationStructure other = {.handle = 12};

    const GirValueId from_pool =
        gir_ssa_write_acceleration_structure_properties(module, source, &structure, pool, 2);
    const GirIR *properties = gir_module_get(module, from_pool);
    CHECK(properties->kind == GIR_IR_WRITE_ACCELERATION_STRUCTURE_PROPERTIES);
    const GirWriteAccelerationStructureProperties *write =
        &properties->write_acceleration_structure_properties;
    CHECK(write->source == source && write->queries == pool);
    CHECK(write->structure.handle == 11 && write->first_query == 2);
    CHECK(gir_module_resource_root(module, from_pool) == source);

    const GirValueId from_imported = gir_ssa_write_acceleration_structure_properties(
        module,
        from_pool,
        &structure,
        imported_pool,
        0
    );
    CHECK(from_imported != from_pool);
    CHECK(
        gir_module_get(module, from_imported)->write_acceleration_structure_properties.queries ==
        imported_pool
    );
    CHECK(gir_module_resource_root(module, from_imported) == source);

    const GirValueId copied = gir_ssa_copy_acceleration_structure(
        module,
        from_imported,
        destination,
        &structure,
        &other,
        GIR_ACCELERATION_STRUCTURE_COPY_MODE_COMPACT
    );
    const GirCopyAccelerationStructure *copy =
        &gir_module_get(module, copied)->copy_acceleration_structure;
    CHECK(copy->src == from_imported && copy->dst == destination);
    CHECK(copy->source.handle == 11 && copy->destination.handle == 12);
    CHECK(copy->mode == GIR_ACCELERATION_STRUCTURE_COPY_MODE_COMPACT);
    CHECK(gir_module_resource_root(module, copied) == destination);

    GirProgram *program = gir_module_compile_roots(module, GIR_NULLPTR, 1, &copied);
    CHECK(program != GIR_NULLPTR);
    if (program) {
        CHECK(program_count(module, program, GIR_IR_WRITE_ACCELERATION_STRUCTURE_PROPERTIES) == 2);
        CHECK(program_count(module, program, GIR_IR_COPY_ACCELERATION_STRUCTURE) == 1);
        CHECK(program_index(program, pool) < program_index(program, from_pool));
        CHECK(program_index(program, from_imported) < program_index(program, copied));
        CHECK(program_index(program, imported_pool) < program_index(program, from_imported));
        gir_program_free(program);
    }

    gir_module_free(module);
}

static void
test_zeroed_infos_get_defaults(void) {
    GirModule *module = gir_module_new();
    const GirImageInfo image_info = {.extent = {.width = 4, .height = 4}};
    const GirValueId image = gir_ssa_transient_image(module, &image_info);
    const GirConstructImage *construct = &gir_module_get(module, image)->construct_image;
    const GirExtent3D extent = construct->extent;
    CHECK(extent.width == 4 && extent.height == 4 && extent.depth == 1);
    CHECK(construct->image_type == GIR_IMAGE_TYPE_2D);
    CHECK(construct->view_type == GIR_IMAGE_VIEW_TYPE_2D);
    CHECK(construct->samples == GIR_SAMPLES_1);
    CHECK(construct->level_count == 1);
    CHECK(construct->layer_count == 1);

    const GirBufferInfo buffer_info = {.size = 64};
    const GirValueId buffer = gir_ssa_transient_buffer(module, &buffer_info);
    CHECK(gir_module_get(module, buffer)->construct_buffer.location == GIR_MEMORY_LOCATION_GPU_ONLY);

    const GirValueId whole = gir_ssa_view(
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

// the values a frame carries that are not part of its structure
typedef struct FramePayload FramePayload;
struct FramePayload {
    GirExtent3D extent;
    u64 buffer_size;
    GirClearValue clear;
    u8 upload[4];
    u32 vertex_count;
    u32 instance_count;
    GirExtent2D render_area;
    u32 push;
    u32 groups[3];
    u32 user;
    const char *name;
};

static void
ignore_recorder(void *user, GirRecorder *recorder) {
    (void)user;
    (void)recorder;
}

static GirValueId
record_frame(GirModule *module, const FramePayload *payload) {
    GirImageInfo info = untyped_info();
    info.extent = payload->extent;
    const GirValueId image = gir_ssa_transient_image(module, &info);
    const GirValueId buffer =
        gir_ssa_transient_buffer(module, &(GirBufferInfo){.size = payload->buffer_size});
    gir_ssa_set_name(module, image, payload->name);
    const GirValueId cleared = gir_ssa_clear(module, image, &payload->clear);
    const GirValueId uploaded =
        gir_ssa_update_buffer(module, buffer, sizeof(payload->upload), payload->upload, 0);

    const GirResourceAccess attachments[] = {{cleared, GIR_ACCESS_COLOR_RW}};
    GirValueId rendered;
    gir_ssa_begin_rendering_area(module, attachments, 1, &payload->render_area, 1, 0);
    gir_with_name(module, payload->name);
    gir_bind_graphics_pipeline(module, 3);
    gir_push_constant_bytes(module, 0, sizeof(payload->push), &payload->push);
    gir_draw(module, payload->vertex_count, payload->instance_count);
    gir_record(module, ignore_recorder, &payload->user, sizeof(payload->user));
    gir_ssa_end_rendering(module, &rendered);

    const GirResourceAccess resources[] = {
        {rendered, GIR_ACCESS_COMPUTE_SAMPLED},
        {uploaded, GIR_ACCESS_COMPUTE_RW},
    };
    GirValueId computed[2];
    gir_ssa_begin_compute(module, resources, 2);
    gir_bind_compute_pipeline(module, 1);
    gir_dispatch(module, payload->groups[0], payload->groups[1], payload->groups[2]);
    gir_ssa_end_compute(module, computed);

    return computed[1];
}

static void
test_payload_does_not_change_numbering(void) {
    const FramePayload first = {
        .extent = {64, 32, 1},
        .buffer_size = 256,
        .clear = {.color_f32 = {0.0f, 0.0f, 0.0f, 1.0f}},
        .upload = {1, 2, 3, 4},
        .vertex_count = 3,
        .instance_count = 1,
        .render_area = {64, 32},
        .push = 7,
        .groups = {4, 2, 1},
        .user = 11,
        .name = "first",
    };
    const FramePayload second = {
        .extent = {1920, 1080, 1},
        .buffer_size = 4096,
        .clear = {.color_f32 = {1.0f, 0.5f, 0.25f, 0.0f}},
        .upload = {9, 8, 7, 6},
        .vertex_count = 36,
        .instance_count = 128,
        .render_area = {960, 540},
        .push = 99,
        .groups = {240, 135, 1},
        .user = 12,
        .name = "second",
    };

    GirModule *a = gir_module_new();
    GirModule *b = gir_module_new();
    const GirValueId a_root = record_frame(a, &first);
    const GirValueId b_root = record_frame(b, &second);

    CHECK(a_root == b_root);
    CHECK(a->instructions.len == b->instructions.len);
    if (a->instructions.len == b->instructions.len) {
        for (u32 i = 0; i < a->instructions.len; i++) {
            CHECK(a->instructions.data[i].kind == b->instructions.data[i].kind);
        }
    }

    // the payload itself still differs, inline in the instructions
    GIR_BOOL found_draw = false;
    for (u32 i = 0; i < a->instructions.len; i++) {
        if (a->instructions.data[i].kind != GIR_IR_DRAW) {
            continue;
        }

        found_draw = true;
        CHECK(a->instructions.data[i].draw.vertex_count == 3);
        CHECK(b->instructions.data[i].draw.vertex_count == 36);
    }

    CHECK(found_draw);

    gir_module_free(b);
    gir_module_free(a);
}

// what a frame carries besides its structure, in every kind of instruction that holds some
typedef struct ShapePayload ShapePayload;
struct ShapePayload {
    GirExtent3D extent;
    u64 handle;
    u64 size;
    u64 offset;
    GirClearValue clear;
    u32 data[4];
    u32 count;
    f32 scale[3];
    u32 user;
    const char *name;
};

static GirValueId
record_shaped_frame(GirModule *module, const ShapePayload *payload) {
    GirImageInfo info = untyped_info();
    info.extent = payload->extent;
    info.name = payload->name;
    const GirValueId target = gir_ssa_transient_image(module, &info);
    GirImage external_image = imported_image();
    external_image.external =
        (GirExternalImage){.handle = payload->handle, .view = payload->handle};
    external_image.extent = payload->extent;
    const GirValueId texture = gir_ssa_import_image(module, &external_image, GIR_ACCESS_NONE);
    const GirBuffer external_buffer = {
        .external = {.handle = payload->handle},
        .offset = payload->offset,
        .size = payload->size,
    };
    const GirValueId vertices =
        gir_ssa_import_buffer(module, &external_buffer, GIR_ACCESS_HOST_WRITE);
    const GirValueId staging = gir_ssa_transient_buffer(
        module,
        &(GirBufferInfo){.size = payload->size, .name = payload->name}
    );
    const GirValueId uploaded = gir_ssa_update_buffer(
        module,
        staging,
        sizeof(payload->data),
        payload->data,
        payload->offset
    );
    const GirValueId filled =
        gir_ssa_fill_buffer(module, uploaded, payload->data[0], payload->offset, payload->size);
    const GirBufferCopy copy = {.src_offset = payload->offset, .size = payload->size};
    const GirValueId copied = gir_ssa_copy_buffer(module, filled, vertices, &copy);
    const GirBufferImageCopy region = {
        .buffer_offset = payload->offset,
        .image_offset = {(i32)payload->count, 0, 0},
        .image_extent = {payload->count, payload->count, 1},
        .mip_level = 1,
        .layer_count = 1,
    };
    const GirValueId uploaded_texture =
        gir_ssa_copy_buffer_to_image_region(module, filled, texture, &region);
    const GirValueId cleared = gir_ssa_clear(module, target, &payload->clear);

    // sized by the cleared target, so the clear folds whatever its extent
    const GirResourceAccess attachments[] = {
        {cleared, GIR_ACCESS_COLOR_RW},
        {uploaded_texture, GIR_ACCESS_FRAGMENT_SAMPLED},
    };
    const GirExternalSampler sampler = {.handle = payload->handle};
    GirValueId rendered[2];
    gir_ssa_begin_rendering(module, attachments, 2);
    gir_with_name(module, payload->name);
    gir_bind_graphics_pipeline(module, 3);
    gir_push_constant_bytes(module, 0, sizeof(payload->data), payload->data);
    gir_ssa_bind_texture(module, 0, 0, uploaded_texture, &sampler);
    gir_ssa_bind_buffer_range(module, 0, 1, filled, payload->offset, payload->size);
    gir_ssa_bind_vertex_buffer(module, 0, copied, payload->offset);
    gir_draw_range(module, payload->count, payload->count, payload->count, payload->count);
    gir_ssa_draw_indirect(module, filled, payload->count, payload->offset, (u32)payload->size);
    gir_record(module, ignore_recorder, &payload->user, sizeof(payload->user));
    gir_ssa_end_rendering(module, rendered);

    const GirResourceAccess resources[] = {{rendered[0], GIR_ACCESS_COMPUTE_RW}};
    GirValueId computed;
    gir_ssa_begin_compute(module, resources, 1);
    gir_with_name(module, payload->name);
    gir_bind_compute_pipeline(module, 1);
    gir_push_constant_bytes(module, 0, sizeof(payload->data), payload->data);
    gir_ssa_dispatch_invocations_per_pixel(module, rendered[0], payload->scale);
    gir_dispatch(module, payload->count, payload->count, 1);
    gir_ssa_end_compute(module, &computed);

    return computed;
}

static void
test_payload_keeps_the_shape(void) {
    const ShapePayload first = {
        .extent = {64, 32, 1},
        .handle = 100,
        .size = 256,
        .offset = 0,
        .clear = {.color_f32 = {0.0f, 0.0f, 0.0f, 1.0f}},
        .data = {1, 2, 3, 4},
        .count = 3,
        .scale = {1.0f, 1.0f, 1.0f},
        .user = 11,
        .name = "first",
    };
    const ShapePayload second = {
        .extent = {1920, 1080, 1},
        .handle = 200,
        .size = 4096,
        .offset = 64,
        .clear = {.color_f32 = {1.0f, 0.5f, 0.25f, 0.0f}},
        .data = {9, 8, 7, 6},
        .count = 36,
        .scale = {0.5f, 0.25f, 1.0f},
        .user = 12,
        .name = GIR_NULLPTR,
    };

    Arena *arena = ARENA_ALLOC();
    GirModule *a = gir_module_new();
    GirModule *b = gir_module_new();
    const GirValueId a_root = record_shaped_frame(a, &first);
    const GirValueId b_root = record_shaped_frame(b, &second);
    CHECK(a_root == b_root);

    const GirShape a_shape = gir_module_shape(a, 1, &a_root, arena);
    const GirShape b_shape = gir_module_shape(b, 1, &b_root, arena);
    CHECK(a_shape.len != 0);
    CHECK(gir_shape_equal(&a_shape, &b_shape));
    CHECK(a_shape.hash == b_shape.hash);

    // a module recorded again from the same payload has the same shape too
    GirModule *again = gir_module_new();
    const GirValueId again_root = record_shaped_frame(again, &first);
    const GirShape again_shape = gir_module_shape(again, 1, &again_root, arena);
    CHECK(gir_shape_equal(&a_shape, &again_shape));

    gir_module_free(again);
    gir_module_free(b);
    gir_module_free(a);
    arena_release(arena);
}

static GirShape
compute_shape(GIR_BOOL is_async, const char *name, Arena *arena) {
    GirModule *module = gir_module_new();
    const GirValueId buffer = gir_ssa_transient_buffer(module, &(GirBufferInfo){.size = 64});
    const GirResourceAccess resources[] = {{buffer, GIR_ACCESS_COMPUTE_WRITE}};
    GirValueId written;
    gir_ssa_begin_compute(module, resources, 1);
    gir_bind_compute_pipeline(module, 1);
    gir_dispatch(module, 1, 1, 1);

    // both change the begin, which is emitted by now
    if (is_async) {
        gir_with_domain(module, GIR_DOMAIN_COMPUTE);
    }

    gir_with_name(module, name);
    gir_ssa_end_compute(module, &written);

    const GirShape shape = gir_module_shape(module, 1, &written, arena);
    gir_module_free(module);

    return shape;
}

static void
test_shape_is_taken_from_the_final_module(void) {
    Arena *arena = ARENA_ALLOC();
    const GirShape graphics = compute_shape(false, GIR_NULLPTR, arena);
    const GirShape async = compute_shape(true, GIR_NULLPTR, arena);
    const GirShape named = compute_shape(false, "named", arena);
    CHECK(!gir_shape_equal(&graphics, &async));
    CHECK(gir_shape_equal(&graphics, &named));
    arena_release(arena);
}

static GirShape
cleared_shape(u32 area_width, Arena *arena) {
    GirModule *module = gir_module_new();
    const GirValueId image = default_image(module);
    const GirClearValue black = {0};
    const GirValueId cleared = gir_ssa_clear(module, image, &black);
    const GirResourceAccess attachments[] = {{cleared, GIR_ACCESS_COLOR_RW}};
    const GirExtent2D area = {area_width, 32};
    GirValueId rendered;
    gir_ssa_begin_rendering_area(module, attachments, 1, &area, 1, 0);
    gir_bind_graphics_pipeline(module, 0);
    gir_draw(module, 3, 1);
    gir_ssa_end_rendering(module, &rendered);

    const GirShape shape = gir_module_shape(module, 1, &rendered, arena);
    gir_module_free(module);

    return shape;
}

// the shape records the covering area in place of either extent
static void
test_shape_records_whether_the_area_covers_a_clear(void) {
    Arena *arena = ARENA_ALLOC();
    const GirShape whole = cleared_shape(64, arena);
    const GirShape half = cleared_shape(32, arena);
    const GirShape quarter = cleared_shape(16, arena);
    CHECK(!gir_shape_equal(&whole, &half));
    CHECK(gir_shape_equal(&half, &quarter));
    arena_release(arena);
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
    test_update_buffer();
    test_image_transfers();
    test_empty_transfer_regions_are_dropped();
    test_image_copies();
    test_compile_order();
    test_export_follows_other_uses();
    test_export_follows_a_pass_that_reads();
    test_use_after_export_is_rejected();
    test_buffer_through_passes();
    test_image_queries();
    test_query_pools();
    test_acceleration_structure_builds();
    test_acceleration_structure_scratch_access_merges();
    test_acceleration_structure_misuse_is_dropped();
    test_acceleration_structure_queries_and_copies();
    test_payload_does_not_change_numbering();
    test_payload_keeps_the_shape();
    test_shape_is_taken_from_the_final_module();
    test_shape_records_whether_the_area_covers_a_clear();

    return gir_test_failed;
}
