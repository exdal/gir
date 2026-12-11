#include "gir_module.h"

#include <stdio.h>

void
gir_module_expect_no_open_pass(GirModule *module, const char *when) {
    if (!module->pass.is_open) {
        return;
    }

    fprintf(
        stderr,
        "gir: a pass opened at %%%u is still open where %s, it is closed here\n",
        module->pass.begin,
        when
    );
    module->pass.is_open = false;
}

static GirAspect
gir_format_aspect(GirFormat format) {
    switch (format) {
    case GIR_FORMAT_D16_UNORM:
    case GIR_FORMAT_D24_PLUS:
    case GIR_FORMAT_D32_FLOAT: return GIR_ASPECT_DEPTH;
    case GIR_FORMAT_S8_UINT: return GIR_ASPECT_STENCIL;
    case GIR_FORMAT_D24_PLUS_S8_UINT:
    case GIR_FORMAT_D32_FLOAT_S8_UINT: return GIR_ASPECT_DEPTH | GIR_ASPECT_STENCIL;
    default: return GIR_ASPECT_COLOR;
    }
}

static void
gir_module_open_rendering(GirModule *module, GirValueId begin_id) {
    const GirBeginRendering *begin = &gir_module_get(module, begin_id)->begin_rendering;
    GirRenderingState rendering = {.samples = GIR_SAMPLES_1, .view_mask = begin->view_mask};
    GirValueArray color_attachments = {0};
    GirValueId depth_attachment = GIR_INVALID_VALUE;
    for (u32 i = 0; i < begin->attachments_len; ++i) {
        const GirAttachment *attachment = &begin->attachments[i];
        const GirAccess access = gir_module_resolve_access(module, attachment->access);
        if ((access & GIR_ACCESS_COLOR_RW) != 0) {
            gir_module_resource_elements(module, attachment->resource, &color_attachments);
        }

        if (depth_attachment == GIR_INVALID_VALUE && (access & GIR_ACCESS_DEPTH_STENCIL_RW) != 0) {
            GirValueArray elements = {0};
            gir_module_resource_elements(module, attachment->resource, &elements);
            if (elements.len != 0) {
                depth_attachment = elements.data[0];
            }
        }
    }

    GirExtent2D attachment_extent = {0};
    GIR_BOOL is_attachment_extent_known = false;
    GIR_BOOL has_color_samples = false;
    for (u32 i = 0; i < color_attachments.len; ++i) {
        const GirValueId attachment = color_attachments.data[i];
        GirFormat format;
        GirSamples samples;
        if (!gir_module_image_format(module, attachment, &format, &samples)) {
            continue;
        }

        if (i == 0) {
            rendering.samples = samples;
            has_color_samples = true;

            GirExtent3D extent;
            if (gir_module_image_extent(module, attachment, &extent)) {
                attachment_extent = (GirExtent2D){extent.width, extent.height};
                is_attachment_extent_known = true;
            }
        }

        gir_array_push(module->arena, &rendering.color_formats, format);
    }

    GirFormat depth_format;
    GirSamples depth_samples;
    if (depth_attachment != GIR_INVALID_VALUE &&
        gir_module_image_format(module, depth_attachment, &depth_format, &depth_samples)) {
        const GirAspect aspects = gir_format_aspect(depth_format);
        if ((aspects & GIR_ASPECT_DEPTH) != 0) {
            rendering.depth_format = depth_format;
        }

        if ((aspects & GIR_ASPECT_STENCIL) != 0) {
            rendering.stencil_format = depth_format;
        }

        // a depth-only region has nothing else to take these from
        if (!has_color_samples) {
            rendering.samples = depth_samples;

            GirExtent3D extent;
            if (gir_module_image_extent(module, depth_attachment, &extent)) {
                attachment_extent = (GirExtent2D){extent.width, extent.height};
                is_attachment_extent_known = true;
            }
        }
    }

    GirExtent2D extent = attachment_extent;
    GIR_BOOL is_extent_known = is_attachment_extent_known;
    if (begin->render_area != GIR_INVALID_VALUE) {
        is_extent_known = gir_module_extent_2d(module, begin->render_area, &extent);
    }

    GirOngoingPass *pass = &module->pass;
    gir_pass_state_init(module->arena, &pass->state, &rendering);
    pass->area = (GirRect2D){
        .width = is_extent_known ? extent.width : 0,
        .height = is_extent_known ? extent.height : 0
    };
    pass->is_late_area = !is_extent_known;
}

static void
gir_module_open_pass(
    GirModule *module, GirPassKind kind, GirValueId begin, u32 resources_len,
    const GirResourceAccess *attachments
) {
    gir_module_expect_no_open_pass(module, "another one opens");

    GirOngoingPass *pass = &module->pass;
    pass->is_open = true;
    pass->kind = kind;
    pass->begin = begin;
    pass->tip = begin;
    pass->resources.len = 0;
    pass->pipeline = GIR_INVALID_PIPELINE;
    pass->area = (GirRect2D){0};
    pass->is_late_area = false;
    for (u32 i = 0; i < resources_len; ++i) {
        gir_array_push(module->arena, &pass->resources, attachments[i].resource);
    }

    if (kind == GIR_PASS_KIND_RENDERING) {
        gir_module_open_rendering(module, begin);
    } else {
        gir_pass_state_init(
            module->arena,
            &pass->state,
            &(GirRenderingState){.samples = GIR_SAMPLES_1}
        );
    }
}

const GirAttachment *
gir_module_lower_attachments(
    GirModule *module, const GirResourceAccess *attachments, u32 attachments_len, u32 *lowered_len
) {
    *lowered_len = 0;
    if (attachments_len == 0) {
        return GIR_NULLPTR;
    }

    GirResourceAccess *merged = push_array(module->arena, GirResourceAccess, attachments_len);
    u32 merged_len = 0;
    for (u32 i = 0; i < attachments_len; ++i) {
        u32 found = 0;
        while (found < merged_len && merged[found].resource != attachments[i].resource) {
            ++found;
        }

        if (found < merged_len) {
            merged[found].access |= attachments[i].access;
        } else {
            merged[merged_len++] = attachments[i];
        }
    }

    GirAttachment *lowered = push_array(module->arena, GirAttachment, merged_len);
    for (u32 i = 0; i < merged_len; ++i) {
        lowered[i].resource = merged[i].resource;
        lowered[i].access = gir_module_lower_access(module, merged[i].access);
    }

    *lowered_len = merged_len;

    return lowered;
}

static void
gir_module_begin_rendering(
    GirModule *module, const GirResourceAccess *attachments, u32 attachments_len,
    GirValueId render_area, u32 layer_count, u32 view_mask
) {
    GIR_ASSERT(attachments_len != 0);

    u32 lowered_len;
    const GirAttachment *lowered =
        gir_module_lower_attachments(module, attachments, attachments_len, &lowered_len);
    const GirValueId id = gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_BEGIN_RENDERING,
            .begin_rendering = {
                .attachments_len = lowered_len,
                .attachments = lowered,
                .render_area = render_area,
                .name = GIR_INVALID_VALUE,
                .layer_count = layer_count,
                .view_mask = view_mask,
            },
        }
    );

    gir_module_open_pass(module, GIR_PASS_KIND_RENDERING, id, attachments_len, attachments);
}

void
gir_begin_rendering(GirModule *module, const GirResourceAccess *attachments, u32 attachments_len) {
    gir_module_begin_rendering(module, attachments, attachments_len, GIR_INVALID_VALUE, 1, 0);
}

void
gir_begin_rendering_area(
    GirModule *module, const GirResourceAccess *attachments, u32 attachments_len,
    const GirExtent2D *render_area, u32 layer_count, u32 view_mask
) {
    GIR_ASSERT(render_area->width != 0 && render_area->height != 0 && layer_count != 0);

    const GirValueId area = gir_module_lower_constant(
        module,
        (GirConstant){
            .kind = GIR_CONST_EXTENT_2D, //
            .extent2d = *render_area
        }
    );
    gir_module_begin_rendering(module, attachments, attachments_len, area, layer_count, view_mask);
}

void
gir_begin_compute(GirModule *module, const GirResourceAccess *attachments, u32 attachments_len) {
    GIR_ASSERT(attachments_len != 0);

    u32 lowered_len;
    const GirAttachment *lowered =
        gir_module_lower_attachments(module, attachments, attachments_len, &lowered_len);
    const GirValueId id = gir_module_emit(
        module,
        (GirIR){
            .kind = GIR_IR_BEGIN_COMPUTE,
            .begin_compute = {
                .attachments_len = lowered_len,
                .attachments = lowered,
                .name = GIR_INVALID_VALUE,
                .domain = GIR_DOMAIN_GRAPHICS,
            },
        }
    );

    gir_module_open_pass(module, GIR_PASS_KIND_COMPUTE, id, attachments_len, attachments);
}

static void
gir_ir_set_pass(GirIR *ir, GirValueId pass) {
    switch (ir->kind) {
    case GIR_IR_BIND_PIPELINE: ir->bind_pipeline.pass = pass; break;
    case GIR_IR_SET_STATE: ir->set_state.pass = pass; break;
    case GIR_IR_BIND_VERTEX_BUFFERS: ir->bind_vertex_buffers.pass = pass; break;
    case GIR_IR_BIND_INDEX_BUFFER: ir->bind_index_buffer.pass = pass; break;
    case GIR_IR_WRITE_DESCRIPTOR: ir->write_descriptor.pass = pass; break;
    case GIR_IR_DRAW: ir->draw.pass = pass; break;
    case GIR_IR_DRAW_INDEXED: ir->draw_indexed.pass = pass; break;
    case GIR_IR_DRAW_INDIRECT: ir->draw_indirect.pass = pass; break;
    case GIR_IR_DRAW_MESH_TASKS: ir->draw_mesh_tasks.pass = pass; break;
    case GIR_IR_DRAW_MESH_TASKS_INDIRECT: ir->draw_mesh_tasks_indirect.pass = pass; break;
    case GIR_IR_CALL_OPAQUE: ir->call_opaque.pass = pass; break;
    case GIR_IR_DISPATCH: ir->dispatch.pass = pass; break;
    case GIR_IR_TRACE_RAYS: ir->trace_rays.pass = pass; break;
    default: break;
    }
}

static void
gir_module_infer_draw(GirModule *module, GirDrawContext *context) {
    const GirOngoingPass *pass = &module->pass;
    context->pipeline = pass->pipeline;

    // an area only known when the program runs cannot be baked into a pipeline
    GirPassState inherited = pass->state;
    if (pass->is_late_area) {
        inherited.dynamic =
            inherited.dynamic | GIR_DYNAMIC_STATE_VIEWPORT | GIR_DYNAMIC_STATE_SCISSOR;
    }

    gir_pass_state_resolve(
        module->arena,
        &inherited,
        pass->area,
        &context->state,
        &context->dynamic
    );
}

static void
gir_module_infer(GirModule *module, GirIR *ir) {
    GirDrawContext *context = gir_ir_draw_context(ir);
    if (context) {
        gir_module_infer_draw(module, context);
        return;
    }

    GirOngoingPass *pass = &module->pass;
    switch (ir->kind) {
    case GIR_IR_BIND_PIPELINE: {
        pass->pipeline = ir->bind_pipeline.pipeline;
        break;
    }
    case GIR_IR_SET_STATE: {
        gir_pass_state_apply(module->arena, &pass->state, &ir->set_state.change);
        break;
    }
    case GIR_IR_DISPATCH: {
        ir->dispatch.pipeline = pass->pipeline;
        ir->dispatch.push_constants =
            gir_push_constants_clone(module->arena, &pass->state.push_constants);
        ir->dispatch.specialization =
            gir_specialization_clone(module->arena, &pass->state.specialization);
        break;
    }
    case GIR_IR_TRACE_RAYS: {
        ir->trace_rays.pipeline = pass->pipeline;
        ir->trace_rays.push_constants =
            gir_push_constants_clone(module->arena, &pass->state.push_constants);
        ir->trace_rays.specialization =
            gir_specialization_clone(module->arena, &pass->state.specialization);
        break;
    }
    default: break;
    }
}

static void
gir_module_chain(GirModule *module, GirIR ir) {
    if (!module->pass.is_open) {
        return;
    }

    gir_ir_set_pass(&ir, module->pass.tip);
    gir_module_infer(module, &ir);
    module->pass.tip = gir_module_emit(module, ir);
}

static void
gir_module_chain_in(GirModule *module, GirPassKind wanted, GirIR ir) {
    if (module->pass.kind != wanted) {
        return;
    }

    gir_module_chain(module, ir);
}

static void
gir_module_set_render_state(GirModule *module, GirStateChange change) {
    gir_module_chain_in(
        module,
        GIR_PASS_KIND_RENDERING,
        (GirIR){
            .kind = GIR_IR_SET_STATE, //
            .set_state = {.change = change}
        }
    );
}

static void
gir_module_set_pass_state(GirModule *module, GirStateChange change) {
    gir_module_chain(
        module,
        (GirIR){
            .kind = GIR_IR_SET_STATE, //
            .set_state = {.change = change}
        }
    );
}

void
gir_with_name(GirModule *module, const char *name) {
    if (!module->pass.is_open) {
        return;
    }

    gir_set_name(module, module->pass.begin, name);
}

void
gir_with_domain(GirModule *module, GirDomainFlag domain) {
    if (!module->pass.is_open || module->pass.kind == GIR_PASS_KIND_RENDERING) {
        return;
    }

    if (domain != GIR_DOMAIN_GRAPHICS && domain != GIR_DOMAIN_COMPUTE &&
        domain != GIR_DOMAIN_TRANSFER) {
        return;
    }

    module->instructions.data[module->pass.begin].begin_compute.domain = domain;
}

void
gir_push_constant_bytes(GirModule *module, u32 offset, usize data_len, const void *data) {
    GIR_ASSERT(data_len <= ~(u32)0);

    u8 *copied = gir_array_clone(module->arena, data, (u32)data_len, sizeof *copied);

    gir_module_set_pass_state(
        module,
        (GirStateChange){
            .kind = GIR_STATE_PUSH,
            .push = {.offset = offset, .data_len = (u32)data_len, .data = copied},
        }
    );
}

void
gir_push_constants_from(GirModule *module, GirValueId variable) {
    gir_push_constants_from_at(module, 0, variable);
}

void
gir_push_constants_from_at(GirModule *module, u32 offset, GirValueId variable) {
    if (variable >= module->instructions.len) {
        return;
    }

    const GirIR *declared = gir_module_get(module, variable);
    if (declared->kind != GIR_IR_VARIABLE ||
        declared->variable.kind.tag != GIR_VARIABLE_TAG_BYTES) {
        return;
    }

    gir_module_set_pass_state(
        module,
        (GirStateChange){
            .kind = GIR_STATE_PUSH_FROM,
            .push_from =
                {.offset = offset, .size = declared->variable.kind.size, .source = variable},
        }
    );
}

void
gir_push_constant_address(GirModule *module, u32 offset, GirValueId buffer) {
    gir_module_set_pass_state(
        module,
        (GirStateChange){
            .kind = GIR_STATE_PUSH_ADDRESS,
            .push_address = {.offset = offset, .buffer = buffer},
        }
    );
}

void
gir_specialize(GirModule *module, u32 id, const GirSpecValue *value) {
    gir_module_set_pass_state(
        module,
        (GirStateChange){
            .kind = GIR_STATE_SPECIALIZATION_CONSTANT,
            .specialization_constant = {.id = id, .value = *value},
        }
    );
}

void
gir_bind_graphics_pipeline(GirModule *module, GirPipelineId pipeline) {
    gir_module_chain_in(
        module,
        GIR_PASS_KIND_RENDERING,
        (GirIR){
            .kind = GIR_IR_BIND_PIPELINE,
            .bind_pipeline = {.pipeline = pipeline, .bind_point = GIR_BIND_POINT_GRAPHICS},
        }
    );
}

void
gir_bind_compute_pipeline(GirModule *module, GirPipelineId pipeline) {
    gir_module_chain_in(
        module,
        GIR_PASS_KIND_COMPUTE,
        (GirIR){
            .kind = GIR_IR_BIND_PIPELINE,
            .bind_pipeline = {.pipeline = pipeline, .bind_point = GIR_BIND_POINT_COMPUTE},
        }
    );
}

void
gir_bind_ray_tracing_pipeline(GirModule *module, GirPipelineId pipeline) {
    gir_module_chain_in(
        module,
        GIR_PASS_KIND_COMPUTE,
        (GirIR){
            .kind = GIR_IR_BIND_PIPELINE,
            .bind_pipeline = {.pipeline = pipeline, .bind_point = GIR_BIND_POINT_RAY_TRACING},
        }
    );
}

static GirDescriptor
gir_descriptor_of(GirDescriptorKind kind) {
    return (GirDescriptor){
        .kind = kind,
        .image = GIR_INVALID_VALUE,
        .buffer = GIR_INVALID_VALUE,
        .range = GIR_WHOLE_SIZE,
    };
}

static void
gir_module_write_descriptor(
    GirModule *module, u32 set, u32 binding, const GirDescriptor *descriptor
) {
    GirValueId resource;
    if (gir_descriptor_image_value(descriptor, &resource) &&
        !gir_module_is_image(module, resource)) {
        return;
    }

    if (gir_descriptor_buffer_value(descriptor, &resource) &&
        !gir_module_is_buffer(module, resource)) {
        return;
    }

    const GirValueId access = gir_module_lower_access(module, GIR_ACCESS_NONE);
    gir_module_chain(
        module,
        (GirIR){
            .kind = GIR_IR_WRITE_DESCRIPTOR,
            .write_descriptor = {
                .set = set,
                .binding = binding,
                .descriptor = *descriptor,
                .access = access,
            },
        }
    );
}

void
gir_bind_image(GirModule *module, u32 set, u32 binding, GirValueId image) {
    GirDescriptor descriptor = gir_descriptor_of(GIR_DESCRIPTOR_KIND_IMAGE);
    descriptor.image = image;
    gir_module_write_descriptor(module, set, binding, &descriptor);
}

void
gir_bind_image_format(
    GirModule *module, u32 set, u32 binding, GirValueId image, GirFormat view_format
) {
    const GirSubresource range = gir_module_resource_range(module, image);
    const GirValueId viewed =
        gir_view(module, image, &range, view_format, GIR_IMAGE_VIEW_TYPE_AUTO);
    gir_bind_image(module, set, binding, viewed);
}

void
gir_bind_texture(
    GirModule *module, u32 set, u32 binding, GirValueId image, const GirExternalSampler *sampler
) {
    GirDescriptor descriptor = gir_descriptor_of(GIR_DESCRIPTOR_KIND_COMBINED_IMAGE_SAMPLER);
    descriptor.image = image;
    descriptor.sampler = *sampler;
    gir_module_write_descriptor(module, set, binding, &descriptor);
}

void
gir_bind_sampler(GirModule *module, u32 set, u32 binding, const GirExternalSampler *sampler) {
    GirDescriptor descriptor = gir_descriptor_of(GIR_DESCRIPTOR_KIND_SAMPLER);
    descriptor.sampler = *sampler;
    gir_module_write_descriptor(module, set, binding, &descriptor);
}

void
gir_bind_buffer(GirModule *module, u32 set, u32 binding, GirValueId buffer) {
    gir_bind_buffer_range(module, set, binding, buffer, 0, GIR_WHOLE_SIZE);
}

void
gir_bind_buffer_range(
    GirModule *module, u32 set, u32 binding, GirValueId buffer, u64 offset, u64 range
) {
    GirDescriptor descriptor = gir_descriptor_of(GIR_DESCRIPTOR_KIND_BUFFER);
    descriptor.buffer = buffer;
    descriptor.offset = offset;
    descriptor.range = range;
    gir_module_write_descriptor(module, set, binding, &descriptor);
}

void
gir_bind_texel_buffer(
    GirModule *module, u32 set, u32 binding, GirValueId buffer, const GirExternalBufferView *view
) {
    GirDescriptor descriptor = gir_descriptor_of(GIR_DESCRIPTOR_KIND_TEXEL_BUFFER);
    descriptor.buffer = buffer;
    descriptor.view = *view;
    gir_module_write_descriptor(module, set, binding, &descriptor);
}

void
gir_bind_acceleration_structure(
    GirModule *module, u32 set, u32 binding, GirValueId backing_buffer,
    const GirExternalAccelerationStructure *acceleration_structure
) {
    GirDescriptor descriptor = gir_descriptor_of(GIR_DESCRIPTOR_KIND_ACCELERATION_STRUCTURE);
    descriptor.buffer = backing_buffer;
    descriptor.acceleration_structure = *acceleration_structure;
    gir_module_write_descriptor(module, set, binding, &descriptor);
}

void
gir_bind_vertex_buffer(GirModule *module, u32 binding, GirValueId buffer, u64 offset) {
    gir_bind_vertex_buffers(module, binding, 1, &buffer, &offset);
}

void
gir_bind_vertex_buffers(
    GirModule *module, u32 first_binding, u32 buffers_len, const GirValueId *buffers,
    const u64 *offsets
) {
    const GirValueId buffer_type = gir_module_lower_buffer_type(module);
    const GirValueId buffer_array =
        gir_module_lower_array(module, buffer_type, buffers_len, buffers);
    const GirValueId offset_type = gir_module_lower_type(
        module,
        (
            GirType
        ){.kind = GIR_TYPE_KIND_U64, .format = GIR_FORMAT_UNDEFINED, .samples = GIR_SAMPLES_1}
    );

    GirValueId *offset_elements = GIR_NULLPTR;
    if (buffers_len != 0) {
        offset_elements = push_array(module->arena, GirValueId, buffers_len);
    }

    for (u32 i = 0; i < buffers_len; ++i) {
        offset_elements[i] = gir_module_lower_u64(module, offsets[i]);
    }

    const GirValueId offset_array =
        gir_module_lower_array(module, offset_type, buffers_len, offset_elements);
    gir_module_chain_in(
        module,
        GIR_PASS_KIND_RENDERING,
        (GirIR){
            .kind = GIR_IR_BIND_VERTEX_BUFFERS,
            .bind_vertex_buffers = {
                .first_binding = first_binding,
                .buffers = buffer_array,
                .offsets = offset_array,
            },
        }
    );
}

void
gir_bind_index_buffer(GirModule *module, GirValueId buffer, GirIndexType index_type, u64 offset) {
    gir_module_chain_in(
        module,
        GIR_PASS_KIND_RENDERING,
        (GirIR){
            .kind = GIR_IR_BIND_INDEX_BUFFER,
            .bind_index_buffer = {.buffer = buffer, .offset = offset, .index_type = index_type},
        }
    );
}

void
gir_set_primitive_topology(GirModule *module, GirPrimitiveTopology topology) {
    gir_module_set_render_state(
        module,
        (GirStateChange){.kind = GIR_STATE_PRIMITIVE_TOPOLOGY, .topology = topology}
    );
}

void
gir_set_patch_control_points(GirModule *module, u32 count) {
    gir_module_set_render_state(
        module,
        (GirStateChange){.kind = GIR_STATE_PATCH_CONTROL_POINTS, .patch_control_points = count}
    );
}

void
gir_set_depth(GirModule *module, const GirDepthState *depth) {
    gir_module_set_render_state(module, (GirStateChange){.kind = GIR_STATE_DEPTH, .depth = *depth});
}

void
gir_set_stencil(GirModule *module, const GirStencilState *stencil) {
    gir_module_set_render_state(
        module,
        (GirStateChange){.kind = GIR_STATE_STENCIL, .stencil = *stencil}
    );
}

void
gir_set_rasterization(GirModule *module, const GirRasterizationState *rasterization) {
    GirRasterizationState state = *rasterization;
    if (state.line_width == 0.0f) {
        state.line_width = 1.0f;
    }

    gir_module_set_render_state(
        module,
        (GirStateChange){.kind = GIR_STATE_RASTERIZATION, .rasterization = state}
    );
}

void
gir_set_dynamic_state(GirModule *module, GirDynamicState dynamic) {
    gir_module_set_render_state(
        module,
        (GirStateChange){.kind = GIR_STATE_DYNAMIC, .dynamic = dynamic}
    );
}

void
gir_set_viewport(GirModule *module, u32 index, const GirViewport *viewport) {
    gir_module_set_render_state(
        module,
        (GirStateChange){
            .kind = GIR_STATE_SET_VIEWPORT,
            .set_viewport = {.index = index, .viewport = *viewport},
        }
    );
}

void
gir_set_viewport_rect(GirModule *module, u32 index, const GirRect2DSpec *rect) {
    const GirViewport viewport = {.rect = *rect, .min_depth = 0.0f, .max_depth = 1.0f};
    gir_set_viewport(module, index, &viewport);
}

void
gir_set_scissor(GirModule *module, u32 index, const GirRect2DSpec *rect) {
    gir_module_set_render_state(
        module,
        (GirStateChange){
            .kind = GIR_STATE_SET_SCISSOR,
            .set_scissor = {.index = index, .rect = *rect},
        }
    );
}

void
gir_set_color_blend(GirModule *module, u32 index, const GirColorBlendState *blend) {
    gir_module_set_render_state(
        module,
        (GirStateChange){
            .kind = GIR_STATE_COLOR_BLEND,
            .color_blend = {.has_index = true, .index = index, .blend = *blend},
        }
    );
}

void
gir_set_color_blend_preset(GirModule *module, u32 index, GirBlendPreset preset) {
    const GirColorBlendState blend = gir_blend_preset(preset);
    gir_set_color_blend(module, index, &blend);
}

void
gir_broadcast_color_blend(GirModule *module, const GirColorBlendState *blend) {
    gir_module_set_render_state(
        module,
        (GirStateChange){
            .kind = GIR_STATE_COLOR_BLEND,
            .color_blend = {.has_index = false, .blend = *blend},
        }
    );
}

void
gir_broadcast_color_blend_preset(GirModule *module, GirBlendPreset preset) {
    const GirColorBlendState blend = gir_blend_preset(preset);
    gir_broadcast_color_blend(module, &blend);
}

void
gir_draw(GirModule *module, GirCount vertex_count, GirCount instance_count) {
    gir_draw_range(module, vertex_count, instance_count, GIR_COUNT(0), GIR_COUNT(0));
}

void
gir_draw_range(
    GirModule *module, GirCount vertex_count, GirCount instance_count, GirCount first_vertex,
    GirCount first_instance
) {
    const GirValueId vertices = gir_module_lower_count(module, vertex_count);
    const GirValueId instances = gir_module_lower_count(module, instance_count);
    const GirValueId first_vertices = gir_module_lower_count(module, first_vertex);
    const GirValueId first_instances = gir_module_lower_count(module, first_instance);
    gir_module_chain_in(
        module,
        GIR_PASS_KIND_RENDERING,
        (GirIR){
            .kind = GIR_IR_DRAW,
            .draw = {
                .vertex_count = vertices,
                .instance_count = instances,
                .first_vertex = first_vertices,
                .first_instance = first_instances,
            },
        }
    );
}

void
gir_draw_indexed(GirModule *module, GirCount index_count, GirCount instance_count) {
    gir_draw_indexed_range(module, index_count, instance_count, GIR_COUNT(0), 0, GIR_COUNT(0));
}

void
gir_draw_indexed_range(
    GirModule *module, GirCount index_count, GirCount instance_count, GirCount first_index,
    i32 vertex_offset, GirCount first_instance
) {
    const GirValueId indices = gir_module_lower_count(module, index_count);
    const GirValueId instances = gir_module_lower_count(module, instance_count);
    const GirValueId first_indices = gir_module_lower_count(module, first_index);
    const GirValueId offset = gir_module_lower_i32(module, vertex_offset);
    const GirValueId first_instances = gir_module_lower_count(module, first_instance);
    gir_module_chain_in(
        module,
        GIR_PASS_KIND_RENDERING,
        (GirIR){
            .kind = GIR_IR_DRAW_INDEXED,
            .draw_indexed = {
                .index_count = indices,
                .instance_count = instances,
                .first_index = first_indices,
                .vertex_offset = offset,
                .first_instance = first_instances,
            },
        }
    );
}

static GirDrawCount
gir_draw_count_fixed(GirValueId fixed) {
    return (GirDrawCount){.fixed = fixed, .buffer = GIR_INVALID_VALUE, .max = GIR_INVALID_VALUE};
}

static GirDrawCount
gir_draw_count_from_buffer(GirValueId buffer, u64 offset, GirValueId max) {
    return (
        GirDrawCount
    ){.fixed = GIR_INVALID_VALUE, .buffer = buffer, .offset = offset, .max = max};
}

static void
gir_module_draw_indirect(
    GirModule *module, GIR_BOOL is_indexed, GirValueId buffer, u64 offset, u32 stride,
    GirDrawCount count
) {
    gir_module_chain_in(
        module,
        GIR_PASS_KIND_RENDERING,
        (GirIR){
            .kind = GIR_IR_DRAW_INDIRECT,
            .draw_indirect = {
                .is_indexed = is_indexed,
                .buffer = buffer,
                .offset = offset,
                .stride = stride,
                .count = count,
            },
        }
    );
}

static void
gir_module_draw_mesh_tasks_indirect(
    GirModule *module, GirValueId buffer, u64 offset, u32 stride, GirDrawCount count
) {
    gir_module_chain_in(
        module,
        GIR_PASS_KIND_RENDERING,
        (GirIR){
            .kind = GIR_IR_DRAW_MESH_TASKS_INDIRECT,
            .draw_mesh_tasks_indirect = {
                .buffer = buffer,
                .offset = offset,
                .stride = stride,
                .count = count,
            },
        }
    );
}

void
gir_draw_indirect(
    GirModule *module, GirValueId buffer, GirCount draw_count, u64 offset, u32 stride
) {
    if (!gir_module_is_buffer(module, buffer)) {
        return;
    }

    const GirDrawCount count = gir_draw_count_fixed(gir_module_lower_count(module, draw_count));
    gir_module_draw_indirect(module, false, buffer, offset, stride, count);
}

void
gir_draw_indexed_indirect(
    GirModule *module, GirValueId buffer, GirCount draw_count, u64 offset, u32 stride
) {
    if (!gir_module_is_buffer(module, buffer)) {
        return;
    }

    const GirDrawCount count = gir_draw_count_fixed(gir_module_lower_count(module, draw_count));
    gir_module_draw_indirect(module, true, buffer, offset, stride, count);
}

void
gir_draw_indirect_count(
    GirModule *module, GirValueId buffer, u64 offset, GirValueId count_buffer, u64 count_offset,
    GirCount max_draw_count, u32 stride
) {
    if (!gir_module_is_buffer(module, buffer) || !gir_module_is_buffer(module, count_buffer)) {
        return;
    }

    const GirDrawCount count = gir_draw_count_from_buffer(
        count_buffer,
        count_offset,
        gir_module_lower_count(module, max_draw_count)
    );
    gir_module_draw_indirect(module, false, buffer, offset, stride, count);
}

void
gir_draw_indexed_indirect_count(
    GirModule *module, GirValueId buffer, u64 offset, GirValueId count_buffer, u64 count_offset,
    GirCount max_draw_count, u32 stride
) {
    if (!gir_module_is_buffer(module, buffer) || !gir_module_is_buffer(module, count_buffer)) {
        return;
    }

    const GirDrawCount count = gir_draw_count_from_buffer(
        count_buffer,
        count_offset,
        gir_module_lower_count(module, max_draw_count)
    );
    gir_module_draw_indirect(module, true, buffer, offset, stride, count);
}

void
gir_draw_mesh_tasks(GirModule *module, GirCount x, GirCount y, GirCount z) {
    const GirValueId groups_x = gir_module_lower_count(module, x);
    const GirValueId groups_y = gir_module_lower_count(module, y);
    const GirValueId groups_z = gir_module_lower_count(module, z);
    gir_module_chain_in(
        module,
        GIR_PASS_KIND_RENDERING,
        (GirIR){
            .kind = GIR_IR_DRAW_MESH_TASKS,
            .draw_mesh_tasks = {.x = groups_x, .y = groups_y, .z = groups_z},
        }
    );
}

void
gir_draw_mesh_tasks_indirect(
    GirModule *module, GirValueId buffer, GirCount draw_count, u64 offset, u32 stride
) {
    if (!gir_module_is_buffer(module, buffer)) {
        return;
    }

    const GirDrawCount count = gir_draw_count_fixed(gir_module_lower_count(module, draw_count));
    gir_module_draw_mesh_tasks_indirect(module, buffer, offset, stride, count);
}

void
gir_draw_mesh_tasks_indirect_count(
    GirModule *module, GirValueId buffer, u64 offset, GirValueId count_buffer, u64 count_offset,
    GirCount max_draw_count, u32 stride
) {
    if (!gir_module_is_buffer(module, buffer) || !gir_module_is_buffer(module, count_buffer)) {
        return;
    }

    const GirDrawCount count = gir_draw_count_from_buffer(
        count_buffer,
        count_offset,
        gir_module_lower_count(module, max_draw_count)
    );
    gir_module_draw_mesh_tasks_indirect(module, buffer, offset, stride, count);
}

void
gir_record_from(GirModule *module, GirValueId body) {
    gir_module_chain(
        module,
        (GirIR){
            .kind = GIR_IR_CALL_OPAQUE, //
            .call_opaque = {.body = body}
        }
    );
}

static GirDispatchSize
gir_dispatch_size_of(GirDispatchSizeKind kind) {
    return (GirDispatchSize){
        .kind = kind,
        .x = GIR_INVALID_VALUE,
        .y = GIR_INVALID_VALUE,
        .z = GIR_INVALID_VALUE,
        .resource = GIR_INVALID_VALUE,
        .scale = {1.0f, 1.0f, 1.0f},
    };
}

static void
gir_module_dispatch(GirModule *module, GirDispatchSize size) {
    gir_module_chain_in(
        module,
        GIR_PASS_KIND_COMPUTE,
        (GirIR){
            .kind = GIR_IR_DISPATCH, //
            .dispatch = {.size = size}
        }
    );
}

void
gir_dispatch(GirModule *module, GirCount groups_x, GirCount groups_y, GirCount groups_z) {
    GirDispatchSize size = gir_dispatch_size_of(GIR_DISPATCH_SIZE_GROUPS);
    size.x = gir_module_lower_count(module, groups_x);
    size.y = gir_module_lower_count(module, groups_y);
    size.z = gir_module_lower_count(module, groups_z);
    gir_module_dispatch(module, size);
}

void
gir_dispatch_invocations(GirModule *module, GirCount x, GirCount y, GirCount z) {
    GirDispatchSize size = gir_dispatch_size_of(GIR_DISPATCH_SIZE_INVOCATIONS);
    size.x = gir_module_lower_count(module, x);
    size.y = gir_module_lower_count(module, y);
    size.z = gir_module_lower_count(module, z);
    gir_module_dispatch(module, size);
}

void
gir_dispatch_invocations_per_pixel(GirModule *module, GirValueId image, const f32 scale[3]) {
    GirExtent3D extent;
    if (gir_module_image_extent(module, image, &extent)) {
        gir_dispatch_invocations(
            module,
            GIR_COUNT(gir_scaled(extent.width, scale[0])),
            GIR_COUNT(gir_scaled(extent.height, scale[1])),
            GIR_COUNT(gir_scaled(extent.depth, scale[2]))
        );
        return;
    }

    // an image sized at run time is counted when the program runs
    if (!gir_module_is_image(module, image)) {
        return;
    }

    GirDispatchSize size = gir_dispatch_size_of(GIR_DISPATCH_SIZE_INVOCATIONS_PER_PIXEL);
    size.resource = image;
    size.scale[0] = scale[0];
    size.scale[1] = scale[1];
    size.scale[2] = scale[2];
    gir_module_dispatch(module, size);
}

void
gir_dispatch_invocations_per_element(
    GirModule *module, GirValueId buffer, u64 element_size, f32 scale
) {
    if (element_size == 0) {
        return;
    }

    u64 buffer_size;
    if (gir_module_buffer_size(module, buffer, &buffer_size)) {
        gir_dispatch_invocations(
            module,
            GIR_COUNT(gir_scaled(buffer_size / element_size, scale)),
            GIR_COUNT(1),
            GIR_COUNT(1)
        );
        return;
    }

    if (!gir_module_is_buffer(module, buffer)) {
        return;
    }

    GirDispatchSize size = gir_dispatch_size_of(GIR_DISPATCH_SIZE_INVOCATIONS_PER_ELEMENT);
    size.resource = buffer;
    size.scale[0] = scale;
    size.element_size = element_size;
    gir_module_dispatch(module, size);
}

void
gir_dispatch_indirect(GirModule *module, GirValueId buffer, u64 offset) {
    GirDispatchSize size = gir_dispatch_size_of(GIR_DISPATCH_SIZE_INDIRECT);
    size.resource = buffer;
    size.offset = offset;
    gir_module_dispatch(module, size);
}

void
gir_trace_rays(GirModule *module, GirCount width, GirCount height, GirCount depth) {
    const GirValueId lowered_width = gir_module_lower_count(module, width);
    const GirValueId lowered_height = gir_module_lower_count(module, height);
    const GirValueId lowered_depth = gir_module_lower_count(module, depth);
    gir_module_chain_in(
        module,
        GIR_PASS_KIND_COMPUTE,
        (GirIR){
            .kind = GIR_IR_TRACE_RAYS,
            .trace_rays = {
                .width = lowered_width,
                .height = lowered_height,
                .depth = lowered_depth,
            },
        }
    );
}

static void
gir_module_end_pass(GirModule *module, GirPassKind kind, GirValueId *results) {
    GIR_ASSERT(module->pass.is_open);
    GIR_ASSERT(module->pass.kind == kind);

    module->pass.is_open = false;
    const GirValueId tip = module->pass.tip;
    const GirValueId completion =
        kind == GIR_PASS_KIND_RENDERING
            ? gir_module_emit(
                  module,
                  (GirIR){.kind = GIR_IR_END_RENDERING, .end_rendering = {.pass = tip}}
              )
            : gir_module_emit(
                  module,
                  (GirIR){.kind = GIR_IR_END_COMPUTE, .end_compute = {.pass = tip}}
              );

    const GirValueArray *resources = &module->pass.resources;
    if (resources->len == 0) {
        gir_keep(module, completion);
        return;
    }

    GIR_ASSERT(results);
    for (u32 i = 0; i < resources->len; ++i) {
        results[i] = gir_module_emit(
            module,
            (GirIR){
                .kind = GIR_IR_PASS_RESULT,
                .pass_result = {.completion = completion, .resource = resources->data[i]},
            }
        );
    }
}

void
gir_end_rendering(GirModule *module, GirValueId *results) {
    gir_module_end_pass(module, GIR_PASS_KIND_RENDERING, results);
}

void
gir_end_compute(GirModule *module, GirValueId *results) {
    gir_module_end_pass(module, GIR_PASS_KIND_COMPUTE, results);
}
