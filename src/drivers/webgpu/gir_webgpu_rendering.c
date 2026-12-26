#include "drivers/webgpu/gir_webgpu.h"
#include "ir/gir_ir.h"

#include <string.h>

// what the bindings' sizes round up to, a uniform one so that a struct's padding is bound too
#define GIR_WEBGPU_STORAGE_SIZE 4
#define GIR_WEBGPU_UNIFORM_SIZE 16

// rendering

static GIR_BOOL
gir_webgpu_is_covered(const GirRenderingInfo *info, GirExtent3D extent) {
    return info->area.x <= 0 && info->area.y <= 0 &&
           (i64)info->area.x + info->area.width >= extent.width &&
           (i64)info->area.y + info->area.height >= extent.height;
}

// a pass of WebGPU clears whole attachments, so what covers less is cleared before it
static WGPULoadOp
gir_webgpu_load_op(
    GirDriverFrame *frame, GirCommandList list, const GirRenderingInfo *info,
    const GirRenderingAttachment *attachment
) {
    const GirSubresource *range = &attachment->image.range;
    const GirExtent3D extent = gir_webgpu_mip_extent(&attachment->image.image, range->base_level);
    if (attachment->load_op == GIR_LOAD_OP_LOAD) {
        return WGPULoadOp_Load;
    }

    if (gir_webgpu_is_covered(info, extent)) {
        return WGPULoadOp_Clear;
    }

    if (attachment->load_op == GIR_LOAD_OP_CLEAR) {
        gir_webgpu_clear_area(
            frame,
            list,
            &attachment->image,
            range->base_level,
            range->base_layer,
            info->area,
            &attachment->clear
        );
    }

    return WGPULoadOp_Load;
}

static WGPURenderPassDepthStencilAttachment
gir_webgpu_depth_attachment(
    GirDriverFrame *frame, GirCommandList list, const GirRenderingInfo *info
) {
    const GirRenderingAttachment *depth = &info->depth;
    const GirSubresource *range = &depth->image.range;
    const GirAspect aspect = gir_format_aspect(gir_webgpu_view_format(&depth->image));
    const GIR_BOOL is_read_only =
        depth->load_op == GIR_LOAD_OP_LOAD && (depth->access & GIR_ACCESS_DEPTH_STENCIL_WRITE) == 0;
    const WGPULoadOp load = gir_webgpu_load_op(frame, list, info, depth);
    const GIR_BOOL is_cleared = depth->load_op == GIR_LOAD_OP_CLEAR;
    u32 slice;
    WGPURenderPassDepthStencilAttachment attachment = {
        .view = gir_webgpu_target_view(
            frame,
            &depth->image,
            range->base_level,
            range->base_layer,
            &slice
        ),
        .depthClearValue = is_cleared ? depth->clear.depth_stencil.depth : 0.0f,
        .depthReadOnly = is_read_only,
        .stencilClearValue = is_cleared ? depth->clear.depth_stencil.stencil : 0,
        .stencilReadOnly = is_read_only,
    };
    if ((aspect & GIR_ASPECT_DEPTH) != 0 && !is_read_only) {
        attachment.depthLoadOp = load;
        attachment.depthStoreOp = WGPUStoreOp_Store;
    }

    if ((aspect & GIR_ASPECT_STENCIL) != 0 && !is_read_only) {
        attachment.stencilLoadOp = load;
        attachment.stencilStoreOp = WGPUStoreOp_Store;
    }

    return attachment;
}

static void
gir_webgpu_cmd_begin_rendering(
    GirDriverFrame *frame, GirCommandList list, const GirRenderingInfo *info
) {
    const WGPUCommandEncoder encoder = gir_webgpu_encoder(frame, list);
    if (!encoder) {
        return;
    }

    if (info->layer_count > 1 || info->view_mask != 0 || info->colors_len > GIR_WEBGPU_COLORS ||
        (info->colors_len == 0 && !info->has_depth)) {
        gir_webgpu_fail(frame, GIR_ERROR_UNSUPPORTED);

        return;
    }

    WGPURenderPassColorAttachment colors[GIR_WEBGPU_COLORS];
    for (u32 i = 0; i < info->colors_len; i++) {
        const GirRenderingAttachment *color = &info->colors[i];
        const GirSubresource *range = &color->image.range;
        const GirClearValue none = {0};
        const GIR_BOOL is_cleared = color->load_op == GIR_LOAD_OP_CLEAR;
        colors[i] = (WGPURenderPassColorAttachment){
            .loadOp = gir_webgpu_load_op(frame, list, info, color),
            .storeOp = WGPUStoreOp_Store,
            .clearValue = gir_webgpu_clear_color(
                gir_webgpu_view_format(&color->image),
                is_cleared ? &color->clear : &none
            ),
        };
        colors[i].view = gir_webgpu_target_view(
            frame,
            &color->image,
            range->base_level,
            range->base_layer,
            &colors[i].depthSlice
        );
        if (!colors[i].view) {
            return;
        }
    }

    WGPURenderPassDepthStencilAttachment depth = {0};
    if (info->has_depth) {
        depth = gir_webgpu_depth_attachment(frame, list, info);
        if (!depth.view) {
            return;
        }
    }

    const WGPURenderPassDescriptor pass = {
        .label = gir_webgpu_string("gir rendering"),
        .colorAttachmentCount = info->colors_len,
        .colorAttachments = colors,
        .depthStencilAttachment = info->has_depth ? &depth : GIR_NULLPTR,
    };
    const GirImageView *first = info->colors_len != 0 ? &info->colors[0].image : &info->depth.image;
    const GirExtent3D extent = gir_webgpu_mip_extent(&first->image, first->range.base_level);
    GirWebgpuList *recorded = gir_webgpu_list(frame, list);
    recorded->render = wgpuCommandEncoderBeginRenderPass(encoder, &pass);
    recorded->target = (GirExtent2D){extent.width, extent.height};
    recorded->dirty = GIR_WEBGPU_DIRTY_ALL;
    if (!recorded->render) {
        gir_webgpu_fail(frame, GIR_ERROR_DRIVER);
    }
}

static void
gir_webgpu_cmd_end_rendering(GirDriverFrame *frame, GirCommandList list) {
    GirWebgpuList *recorded = gir_webgpu_list(frame, list);
    if (!recorded->render) {
        gir_webgpu_fail(frame, GIR_ERROR_INVALID_PROGRAM);

        return;
    }

    wgpuRenderPassEncoderEnd(recorded->render);
    wgpuRenderPassEncoderRelease(recorded->render);
    recorded->render = GIR_NULLPTR;
}

// what the core binds, kept until a draw or dispatch needs it

static GirResult
gir_webgpu_cmd_bind_graphics_pipeline(
    GirDriverFrame *frame, GirCommandList list, const GirGraphicsPipelineState *state
) {
    const GirWebgpuPipeline *pipeline = gir_webgpu_pipeline(frame->context, state->pipeline);
    if (!pipeline || (pipeline->stages & GIR_SHADER_STAGE_VERTEX) == 0) {
        return GIR_ERROR_INVALID_PIPELINE;
    }

    const GirResult result = gir_webgpu_check_state(frame->context, pipeline, state);
    if (result != GIR_SUCCESS) {
        return result;
    }

    GirWebgpuList *recorded = gir_webgpu_list(frame, list);
    recorded->pipeline = state->pipeline;
    recorded->compute_variant = GIR_NULLPTR;
    recorded->state = *state;
    recorded->dirty = GIR_WEBGPU_DIRTY_ALL;

    return GIR_SUCCESS;
}

static GirResult
gir_webgpu_cmd_bind_pipeline(
    GirDriverFrame *frame, GirCommandList list, GirPipelineId id,
    const GirSpecEntry *specialization, u32 specialization_len
) {
    GirWebgpuPipeline *pipeline = gir_webgpu_pipeline(frame->context, id);
    if (!pipeline || pipeline->stages != GIR_SHADER_STAGE_COMPUTE) {
        return GIR_ERROR_INVALID_PIPELINE;
    }

    GirWebgpuList *recorded = gir_webgpu_list(frame, list);
    recorded->pipeline = id;
    recorded->dirty = GIR_WEBGPU_DIRTY_ALL;

    return gir_webgpu_compute_variant(
        frame,
        pipeline,
        specialization,
        specialization_len,
        &recorded->compute_variant
    );
}

static void
gir_webgpu_cmd_push_constants(
    GirDriverFrame *frame, GirCommandList list, GirPipelineId id, u32 offset, const void *data,
    u32 size
) {
    const GirWebgpuPipeline *pipeline = gir_webgpu_pipeline(frame->context, id);
    if (!pipeline || (u64)offset + size > pipeline->reflection.push_constant_size) {
        gir_webgpu_fail(frame, GIR_ERROR_INVALID_PIPELINE);

        return;
    }

    GirWebgpuList *recorded = gir_webgpu_list(frame, list);
    memcpy(recorded->push + offset, data, size);
    recorded->is_push_written = false;
    recorded->dirty |= GIR_WEBGPU_DIRTY_PUSH;
}

static void
gir_webgpu_cmd_set_viewports(
    GirDriverFrame *frame, GirCommandList list, u32 first, const GirResolvedViewport *viewports,
    u32 viewports_len
) {
    if (first != 0 || viewports_len != 1) {
        gir_webgpu_fail(frame, GIR_ERROR_UNSUPPORTED);

        return;
    }

    GirWebgpuList *recorded = gir_webgpu_list(frame, list);
    recorded->has_viewport = true;
    recorded->viewport = viewports[0];
    recorded->dirty |= GIR_WEBGPU_DIRTY_VIEWPORT;
}

static void
gir_webgpu_cmd_set_scissors(
    GirDriverFrame *frame, GirCommandList list, u32 first, const GirRect2D *scissors,
    u32 scissors_len
) {
    if (first != 0 || scissors_len != 1) {
        gir_webgpu_fail(frame, GIR_ERROR_UNSUPPORTED);

        return;
    }

    GirWebgpuList *recorded = gir_webgpu_list(frame, list);
    recorded->has_scissor = true;
    recorded->scissor = scissors[0];
    recorded->dirty |= GIR_WEBGPU_DIRTY_SCISSOR;
}

static void
gir_webgpu_cmd_bind_vertex_buffers(
    GirDriverFrame *frame, GirCommandList list, u32 first_binding, const GirBuffer *buffers,
    const u64 *offsets, u32 buffers_len
) {
    if ((u64)first_binding + buffers_len > GIR_WEBGPU_VERTEX_BUFFERS) {
        gir_webgpu_fail(frame, GIR_ERROR_UNSUPPORTED);

        return;
    }

    GirWebgpuList *recorded = gir_webgpu_list(frame, list);
    for (u32 i = 0; i < buffers_len; i++) {
        gir_webgpu_read_buffer(frame, &buffers[i]);
        recorded->vertex_buffers[first_binding + i] = (GirWebgpuBoundBuffer){
            .buffer = gir_webgpu_buffer_handle(&buffers[i]),
            .offset = buffers[i].offset + (offsets ? offsets[i] : 0),
        };
    }

    recorded->dirty |= GIR_WEBGPU_DIRTY_VERTEX;
}

static void
gir_webgpu_cmd_bind_index_buffer(
    GirDriverFrame *frame, GirCommandList list, const GirBuffer *buffer, u64 offset,
    GirIndexType index_type
) {
    if (index_type == GIR_INDEX_TYPE_U8) {
        gir_webgpu_fail(frame, GIR_ERROR_UNSUPPORTED);

        return;
    }

    GirWebgpuList *recorded = gir_webgpu_list(frame, list);
    gir_webgpu_read_buffer(frame, buffer);
    recorded->index_buffer = (GirWebgpuBoundBuffer){
        .buffer = gir_webgpu_buffer_handle(buffer),
        .offset = buffer->offset + offset,
    };
    recorded->index_format =
        index_type == GIR_INDEX_TYPE_U16 ? WGPUIndexFormat_Uint16 : WGPUIndexFormat_Uint32;
    recorded->dirty |= GIR_WEBGPU_DIRTY_INDEX;
}

// descriptors

static const GirDriverDescriptor *
gir_webgpu_find_descriptor(
    const GirDriverDescriptor *descriptors, u32 descriptors_len, u32 set, u32 binding
) {
    for (u32 i = 0; i < descriptors_len; i++) {
        if (descriptors[i].set == set && descriptors[i].binding == binding) {
            return &descriptors[i];
        }
    }

    return GIR_NULLPTR;
}

static GirResult
gir_webgpu_buffer_entry(
    GirDriverFrame *frame, const WGPUBindGroupLayoutEntry *layout,
    const GirDriverDescriptor *descriptor, WGPUBindGroupEntry *entry
) {
    const GirBuffer *buffer = &descriptor->buffer;
    const WGPUBuffer handle = gir_webgpu_buffer_handle(buffer);
    if (!handle || descriptor->offset > buffer->size) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    const u64 remaining = buffer->size - descriptor->offset;
    const u64 range = descriptor->range == GIR_WHOLE_SIZE ? remaining : descriptor->range;
    if (range == 0 || range > remaining) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    const GIR_BOOL is_uniform = layout->buffer.type == WGPUBufferBindingType_Uniform;
    if (layout->buffer.type == WGPUBufferBindingType_Storage) {
        gir_webgpu_write_buffer(frame, buffer, descriptor->offset, range);
    } else {
        gir_webgpu_read_buffer(frame, buffer);
    }

    const u64 offset = buffer->offset + descriptor->offset;
    const u64 end = wgpuBufferGetSize(handle);
    const u64 size = is_uniform ? GIR_ALIGN_UP(range, (u64)GIR_WEBGPU_UNIFORM_SIZE)
                                : GIR_ALIGN_UP(range, (u64)GIR_WEBGPU_STORAGE_SIZE);
    *entry = (WGPUBindGroupEntry){
        .binding = layout->binding,
        .buffer = handle,
        .offset = offset,
        .size = end > offset ? GIR_MIN(size, end - offset) : size,
    };

    return GIR_SUCCESS;
}

// a shader reads one aspect, stencil as integers and depth as anything else
static WGPUTextureAspect
gir_webgpu_sampled_aspect(const GirImageView *image, WGPUTextureSampleType type) {
    const GirAspect both = GIR_ASPECT_DEPTH | GIR_ASPECT_STENCIL;
    if (gir_format_aspect(gir_webgpu_view_format(image)) != both) {
        return WGPUTextureAspect_All;
    }

    return type == WGPUTextureSampleType_Uint ? WGPUTextureAspect_StencilOnly
                                              : WGPUTextureAspect_DepthOnly;
}

// the shader's variable decides how the image is seen, as only a view like it may be bound
static GirResult
gir_webgpu_image_entry(
    GirDriverFrame *frame, const WGPUBindGroupLayoutEntry *layout, const GirImageView *image,
    WGPUBindGroupEntry *entry
) {
    const WGPUTexture texture = gir_webgpu_image_handle(&image->image);
    if (!texture) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    const GIR_BOOL is_storage = layout->storageTexture.access != 0;
    const WGPUTextureViewDimension dimension =
        is_storage ? layout->storageTexture.viewDimension : layout->texture.viewDimension;
    const WGPUTextureFormat format = gir_webgpu_key_format(image);
    const WGPUTextureUsage usage =
        is_storage ? WGPUTextureUsage_StorageBinding : WGPUTextureUsage_TextureBinding;
    const GIR_BOOL is_layered = dimension == WGPUTextureViewDimension_2DArray ||
                                dimension == WGPUTextureViewDimension_CubeArray;
    const u32 faces = dimension == WGPUTextureViewDimension_Cube ? 6 : 1;
    const GirWebgpuViewKey key = {
        .texture = texture,
        .format = format,
        .dimension = dimension,
        .aspect = is_storage ? WGPUTextureAspect_All
                             : gir_webgpu_sampled_aspect(image, layout->texture.sampleType),
        // a view of another format may not allow all the texture's usages
        .usage = format == WGPUTextureFormat_Undefined ? WGPUTextureUsage_None : usage,
        .base_level = image->range.base_level,
        .level_count = is_storage ? 1 : GIR_MAX(gir_webgpu_view_levels(image), 1),
        .base_layer = dimension == WGPUTextureViewDimension_3D ? 0 : image->range.base_layer,
        .layer_count = is_layered ? GIR_MAX(gir_webgpu_view_layers(image), 1) : faces,
    };
    *entry = (WGPUBindGroupEntry){
        .binding = layout->binding,
        .textureView = gir_webgpu_view(frame, &image->image, &key),
    };

    return entry->textureView ? GIR_SUCCESS : GIR_ERROR_DRIVER;
}

static GirResult
gir_webgpu_sampler_entry(
    const WGPUBindGroupLayoutEntry *layout, const GirDriverDescriptor *descriptor,
    WGPUBindGroupEntry *entry
) {
    *entry = (WGPUBindGroupEntry){
        .binding = layout->binding,
        .sampler = (WGPUSampler)(uintptr_t)descriptor->sampler.handle,
    };

    return entry->sampler ? GIR_SUCCESS : GIR_ERROR_INVALID_PROGRAM;
}

static GirResult
gir_webgpu_group_entries(
    GirDriverFrame *frame, const GirWebgpuPipeline *pipeline, u32 set,
    const GirDriverDescriptor *descriptors, u32 descriptors_len, WGPUBindGroupEntry *entries,
    u32 *entries_len
) {
    *entries_len = 0;
    for (u32 i = 0; i < pipeline->bindings_len; i++) {
        const GirWebgpuBinding *binding = &pipeline->bindings[i];
        if (binding->set != set) {
            continue;
        }

        const GirDriverDescriptor *descriptor =
            gir_webgpu_find_descriptor(descriptors, descriptors_len, set, binding->entry.binding);
        if (!descriptor) {
            return GIR_ERROR_INVALID_PROGRAM;
        }

        const WGPUBindGroupLayoutEntry *layout = &binding->entry;
        WGPUBindGroupEntry *entry = &entries[(*entries_len)++];
        GirResult result;
        if (layout->buffer.type != 0) {
            result = gir_webgpu_buffer_entry(frame, layout, descriptor, entry);
        } else if (layout->sampler.type != 0) {
            result = gir_webgpu_sampler_entry(layout, descriptor, entry);
        } else {
            result = gir_webgpu_image_entry(frame, layout, &descriptor->image, entry);
        }

        if (result == GIR_SUCCESS && binding->has_sampler) {
            entry = &entries[(*entries_len)++];
            result = gir_webgpu_sampler_entry(&binding->sampler, descriptor, entry);
        }

        if (result != GIR_SUCCESS) {
            return result;
        }
    }

    return GIR_SUCCESS;
}

static GIR_BOOL
gir_webgpu_is_same_group(
    const GirWebgpuGroup *group, const WGPUBindGroupEntry *entries, u32 entries_len
) {
    if (!group->group || group->entries_len != entries_len) {
        return false;
    }

    for (u32 i = 0; i < entries_len; i++) {
        const WGPUBindGroupEntry *a = &group->entries[i];
        const WGPUBindGroupEntry *b = &entries[i];
        if (a->binding != b->binding || a->buffer != b->buffer || a->offset != b->offset ||
            a->size != b->size || a->sampler != b->sampler || a->textureView != b->textureView) {
            return false;
        }
    }

    return true;
}

// a recorder's callback sets the same ones before each of its draws, which keep their groups
static GirResult
gir_webgpu_cmd_set_descriptors(
    GirDriverFrame *frame, GirCommandList list, GirPipelineId id,
    const GirDriverDescriptor *descriptors, u32 descriptors_len
) {
    const GirWebgpuPipeline *pipeline = gir_webgpu_pipeline(frame->context, id);
    if (!pipeline) {
        return GIR_ERROR_INVALID_PIPELINE;
    }

    GirWebgpuList *recorded = gir_webgpu_list(frame, list);
    if (recorded->groups_pipeline != id) {
        memset(recorded->groups, 0, sizeof(recorded->groups));
        recorded->groups_pipeline = id;
    }

    for (u32 set = 0; set < pipeline->groups_len; set++) {
        if (set == pipeline->push_group) {
            continue;
        }

        WGPUBindGroupEntry *entries =
            push_array(frame->arena, WGPUBindGroupEntry, pipeline->bindings_len * 2 + 1);
        u32 entries_len;
        const GirResult result = gir_webgpu_group_entries(
            frame,
            pipeline,
            set,
            descriptors,
            descriptors_len,
            entries,
            &entries_len
        );
        if (result != GIR_SUCCESS) {
            return result;
        }

        GirWebgpuGroup *group = &recorded->groups[set];
        if (entries_len == 0 || gir_webgpu_is_same_group(group, entries, entries_len)) {
            continue;
        }

        const WGPUBindGroupDescriptor info = {
            .layout = pipeline->group_layouts[set],
            .entryCount = entries_len,
            .entries = entries,
        };
        const WGPUBindGroup made = wgpuDeviceCreateBindGroup(frame->context->device, &info);
        if (!made) {
            return GIR_ERROR_DRIVER;
        }

        gir_array_push(frame->arena, &frame->groups, made);
        *group = (GirWebgpuGroup){.group = made, .entries_len = entries_len, .entries = entries};
        recorded->dirty |= GIR_WEBGPU_DIRTY_GROUPS;
    }

    return GIR_SUCCESS;
}

// draws and dispatches

static void
gir_webgpu_set_group(
    const GirWebgpuList *list, u32 index, WGPUBindGroup group, u32 offsets_len, const u32 *offsets
) {
    if (list->render) {
        wgpuRenderPassEncoderSetBindGroup(list->render, index, group, offsets_len, offsets);
    } else {
        wgpuComputePassEncoderSetBindGroup(list->compute, index, group, offsets_len, offsets);
    }
}

static GIR_BOOL
gir_webgpu_flush_groups(
    GirDriverFrame *frame, GirWebgpuList *list, const GirWebgpuPipeline *pipeline
) {
    if (pipeline->bindings_len != 0 && list->groups_pipeline != list->pipeline) {
        gir_webgpu_fail(frame, GIR_ERROR_INVALID_PROGRAM);

        return false;
    }

    for (u32 i = 0; i < pipeline->groups_len; i++) {
        if (i == pipeline->push_group) {
            continue;
        }

        const GIR_BOOL is_set = list->groups_pipeline == list->pipeline && list->groups[i].group;
        const WGPUBindGroup group = is_set ? list->groups[i].group : frame->context->empty_group;
        gir_webgpu_set_group(list, i, group, 0, GIR_NULLPTR);
    }

    return true;
}

static GIR_BOOL
gir_webgpu_flush_push(
    GirDriverFrame *frame, GirWebgpuList *list, const GirWebgpuPipeline *pipeline
) {
    if (pipeline->push_group == GIR_WEBGPU_NO_GROUP) {
        return true;
    }

    if (!list->is_push_written) {
        GirBuffer upload;
        const GirResult result = gir_webgpu_upload(frame, GIR_WEBGPU_PUSH_SIZE, 1, &upload);
        if (result != GIR_SUCCESS) {
            gir_webgpu_fail(frame, result);

            return false;
        }

        memcpy(upload.mapped, list->push, GIR_WEBGPU_PUSH_SIZE);
        list->push_group = gir_webgpu_push_group(frame, &upload);
        list->push_offset = (u32)upload.offset;
        list->is_push_written = true;
    }

    if (!list->push_group) {
        gir_webgpu_fail(frame, GIR_ERROR_DRIVER);

        return false;
    }

    gir_webgpu_set_group(list, pipeline->push_group, list->push_group, 1, &list->push_offset);

    return true;
}

static void
gir_webgpu_flush_scissor(const GirWebgpuList *list) {
    const GirRect2D *scissor = &list->scissor;
    GIR_BOOL has_scissor = list->has_scissor;
    if (list->state.scissors_len != 0) {
        scissor = &list->state.scissors[0];
        has_scissor = true;
    }

    // WebGPU takes no scissor that reaches past the target
    const i64 width = list->target.width;
    const i64 height = list->target.height;
    i64 left = 0;
    i64 top = 0;
    i64 right = width;
    i64 bottom = height;
    if (has_scissor) {
        left = GIR_MIN(GIR_MAX((i64)scissor->x, 0), width);
        top = GIR_MIN(GIR_MAX((i64)scissor->y, 0), height);
        right = GIR_MIN(GIR_MAX((i64)scissor->x + scissor->width, left), width);
        bottom = GIR_MIN(GIR_MAX((i64)scissor->y + scissor->height, top), height);
    }

    wgpuRenderPassEncoderSetScissorRect(
        list->render,
        (u32)left,
        (u32)top,
        (u32)(right - left),
        (u32)(bottom - top)
    );
}

// a height below 0 turns the picture over, which the vertex shader does by leaving y as it is
static GIR_BOOL
gir_webgpu_flush_viewport(GirDriverFrame *frame, GirWebgpuList *list) {
    GirResolvedViewport viewport = {
        .width = (f32)list->target.width,
        .height = (f32)list->target.height,
        .max_depth = 1.0f,
    };
    if (list->state.viewports_len != 0) {
        viewport = list->state.viewports[0];
    } else if (list->has_viewport) {
        viewport = list->viewport;
    }

    if (viewport.min_depth > viewport.max_depth) {
        gir_webgpu_fail(frame, GIR_ERROR_UNSUPPORTED);

        return false;
    }

    const GIR_BOOL is_y_up = viewport.height < 0.0f;
    if (is_y_up) {
        viewport.y += viewport.height;
        viewport.height = -viewport.height;
    }

    if (is_y_up != list->is_y_up) {
        list->is_y_up = is_y_up;
        list->dirty |= GIR_WEBGPU_DIRTY_PIPELINE;
    }

    wgpuRenderPassEncoderSetViewport(
        list->render,
        viewport.x,
        viewport.y,
        viewport.width,
        viewport.height,
        viewport.min_depth,
        viewport.max_depth
    );

    return true;
}

static GIR_BOOL
gir_webgpu_flush_vertex_buffers(
    GirDriverFrame *frame, const GirWebgpuList *list, const GirWebgpuPipeline *pipeline
) {
    for (u32 i = 0; i < pipeline->reflection.vertex_bindings_len; i++) {
        const u32 binding = pipeline->reflection.vertex_bindings[i].binding;
        const GirWebgpuBoundBuffer *bound = &list->vertex_buffers[binding];
        if (!bound->buffer) {
            gir_webgpu_fail(frame, GIR_ERROR_INVALID_PROGRAM);

            return false;
        }

        wgpuRenderPassEncoderSetVertexBuffer(
            list->render,
            i,
            bound->buffer,
            bound->offset,
            WGPU_WHOLE_SIZE
        );
    }

    return true;
}

static GIR_BOOL
gir_webgpu_flush_pipeline(GirDriverFrame *frame, GirWebgpuList *list, GirWebgpuPipeline *pipeline) {
    WGPURenderPipeline made;
    const GirResult result = gir_webgpu_graphics_variant(
        frame,
        pipeline,
        &list->state,
        list->strip_format,
        list->is_y_up,
        &made
    );
    if (result != GIR_SUCCESS) {
        gir_webgpu_fail(frame, result);

        return false;
    }

    wgpuRenderPassEncoderSetPipeline(list->render, made);

    return true;
}

// null when nothing may be drawn, which fails the frame
static WGPURenderPassEncoder
gir_webgpu_prepare_draw(GirDriverFrame *frame, GirCommandList id, GIR_BOOL is_indexed) {
    GirWebgpuList *list = gir_webgpu_list(frame, id);
    GirWebgpuPipeline *pipeline = gir_webgpu_pipeline(frame->context, list->pipeline);
    if (!list->render || !pipeline || list->compute_variant ||
        (is_indexed && !list->index_buffer.buffer)) {
        gir_webgpu_fail(frame, GIR_ERROR_INVALID_PROGRAM);

        return GIR_NULLPTR;
    }

    const GIR_BOOL is_strip = list->state.topology == GIR_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP ||
                              list->state.topology == GIR_PRIMITIVE_TOPOLOGY_LINE_STRIP;
    const WGPUIndexFormat strip_format =
        is_indexed && is_strip ? list->index_format : WGPUIndexFormat_Undefined;
    if (list->strip_format != strip_format) {
        list->strip_format = strip_format;
        list->dirty |= GIR_WEBGPU_DIRTY_PIPELINE;
    }

    if ((list->dirty & GIR_WEBGPU_DIRTY_VIEWPORT) != 0 && !gir_webgpu_flush_viewport(frame, list)) {
        return GIR_NULLPTR;
    }

    if ((list->dirty & GIR_WEBGPU_DIRTY_PIPELINE) != 0 &&
        !gir_webgpu_flush_pipeline(frame, list, pipeline)) {
        return GIR_NULLPTR;
    }

    if ((list->dirty & GIR_WEBGPU_DIRTY_GROUPS) != 0 &&
        !gir_webgpu_flush_groups(frame, list, pipeline)) {
        return GIR_NULLPTR;
    }

    if ((list->dirty & GIR_WEBGPU_DIRTY_PUSH) != 0 &&
        !gir_webgpu_flush_push(frame, list, pipeline)) {
        return GIR_NULLPTR;
    }

    if ((list->dirty & GIR_WEBGPU_DIRTY_VERTEX) != 0 &&
        !gir_webgpu_flush_vertex_buffers(frame, list, pipeline)) {
        return GIR_NULLPTR;
    }

    if ((list->dirty & GIR_WEBGPU_DIRTY_SCISSOR) != 0) {
        gir_webgpu_flush_scissor(list);
    }

    if ((list->dirty & GIR_WEBGPU_DIRTY_STENCIL) != 0 && list->state.stencil.is_test_enabled) {
        const GIR_BOOL has_front = list->state.rasterization.cull_mode != GIR_CULL_MODE_FRONT;
        const GirStencilState *stencil = &list->state.stencil;
        wgpuRenderPassEncoderSetStencilReference(
            list->render,
            has_front ? stencil->front.reference : stencil->back.reference
        );
    }

    if ((list->dirty & GIR_WEBGPU_DIRTY_INDEX) != 0 && is_indexed) {
        wgpuRenderPassEncoderSetIndexBuffer(
            list->render,
            list->index_buffer.buffer,
            list->index_format,
            list->index_buffer.offset,
            WGPU_WHOLE_SIZE
        );
    }

    // an index buffer waits for the draw that reads it
    list->dirty &= is_indexed ? 0 : GIR_WEBGPU_DIRTY_INDEX;

    return list->render;
}

static void
gir_webgpu_cmd_draw(
    GirDriverFrame *frame, GirCommandList list, u32 vertex_count, u32 instance_count,
    u32 first_vertex, u32 first_instance
) {
    const WGPURenderPassEncoder pass = gir_webgpu_prepare_draw(frame, list, false);
    if (pass) {
        wgpuRenderPassEncoderDraw(pass, vertex_count, instance_count, first_vertex, first_instance);
    }
}

static void
gir_webgpu_cmd_draw_indexed(
    GirDriverFrame *frame, GirCommandList list, u32 index_count, u32 instance_count,
    u32 first_index, i32 vertex_offset, u32 first_instance
) {
    const WGPURenderPassEncoder pass = gir_webgpu_prepare_draw(frame, list, true);
    if (pass) {
        wgpuRenderPassEncoderDrawIndexed(
            pass,
            index_count,
            instance_count,
            first_index,
            vertex_offset,
            first_instance
        );
    }
}

static void
gir_webgpu_cmd_draw_indirect(
    GirDriverFrame *frame, GirCommandList list, GIR_BOOL is_indexed, const GirIndirectDraw *draw
) {
    if (draw->has_count_buffer) {
        gir_webgpu_fail(frame, GIR_ERROR_UNSUPPORTED);

        return;
    }

    gir_webgpu_read_buffer(frame, &draw->buffer);
    const WGPURenderPassEncoder pass = gir_webgpu_prepare_draw(frame, list, is_indexed);
    const WGPUBuffer buffer = gir_webgpu_buffer_handle(&draw->buffer);
    for (u32 i = 0; pass && i < draw->count; i++) {
        const u64 offset = draw->buffer.offset + draw->offset + (u64)i * draw->stride;
        if (is_indexed) {
            wgpuRenderPassEncoderDrawIndexedIndirect(pass, buffer, offset);
        } else {
            wgpuRenderPassEncoderDrawIndirect(pass, buffer, offset);
        }
    }
}

// null when nothing may be dispatched, which fails the frame
static WGPUComputePassEncoder
gir_webgpu_prepare_dispatch(GirDriverFrame *frame, GirCommandList id) {
    GirWebgpuList *list = gir_webgpu_list(frame, id);
    const GirWebgpuPipeline *pipeline = gir_webgpu_pipeline(frame->context, list->pipeline);
    if (list->render || !pipeline || !list->compute_variant) {
        gir_webgpu_fail(frame, GIR_ERROR_INVALID_PROGRAM);

        return GIR_NULLPTR;
    }

    if (!list->compute) {
        const WGPUComputePassDescriptor info = {.label = gir_webgpu_string("gir compute")};
        list->compute = wgpuCommandEncoderBeginComputePass(list->encoder, &info);
        list->dirty = GIR_WEBGPU_DIRTY_ALL;
        if (!list->compute) {
            gir_webgpu_fail(frame, GIR_ERROR_DRIVER);

            return GIR_NULLPTR;
        }
    }

    if ((list->dirty & GIR_WEBGPU_DIRTY_PIPELINE) != 0) {
        wgpuComputePassEncoderSetPipeline(list->compute, list->compute_variant);
    }

    if ((list->dirty & GIR_WEBGPU_DIRTY_GROUPS) != 0 &&
        !gir_webgpu_flush_groups(frame, list, pipeline)) {
        return GIR_NULLPTR;
    }

    if ((list->dirty & GIR_WEBGPU_DIRTY_PUSH) != 0 &&
        !gir_webgpu_flush_push(frame, list, pipeline)) {
        return GIR_NULLPTR;
    }

    list->dirty = GIR_WEBGPU_DIRTY_NONE;

    return list->compute;
}

static void
gir_webgpu_cmd_dispatch(GirDriverFrame *frame, GirCommandList list, u32 x, u32 y, u32 z) {
    const WGPUComputePassEncoder pass = gir_webgpu_prepare_dispatch(frame, list);
    if (pass) {
        wgpuComputePassEncoderDispatchWorkgroups(pass, x, y, z);
    }
}

static void
gir_webgpu_cmd_dispatch_indirect(
    GirDriverFrame *frame, GirCommandList list, const GirBuffer *buffer, u64 offset
) {
    gir_webgpu_read_buffer(frame, buffer);
    const WGPUComputePassEncoder pass = gir_webgpu_prepare_dispatch(frame, list);
    if (pass) {
        wgpuComputePassEncoderDispatchWorkgroupsIndirect(
            pass,
            gir_webgpu_buffer_handle(buffer),
            buffer->offset + offset
        );
    }
}

void
gir_webgpu_rendering_ops(GirDriver *driver) {
    driver->cmd_begin_rendering = gir_webgpu_cmd_begin_rendering;
    driver->cmd_end_rendering = gir_webgpu_cmd_end_rendering;
    driver->cmd_bind_graphics_pipeline = gir_webgpu_cmd_bind_graphics_pipeline;
    driver->cmd_bind_pipeline = gir_webgpu_cmd_bind_pipeline;
    driver->cmd_set_descriptors = gir_webgpu_cmd_set_descriptors;
    driver->cmd_push_constants = gir_webgpu_cmd_push_constants;
    driver->cmd_set_viewports = gir_webgpu_cmd_set_viewports;
    driver->cmd_set_scissors = gir_webgpu_cmd_set_scissors;
    driver->cmd_bind_vertex_buffers = gir_webgpu_cmd_bind_vertex_buffers;
    driver->cmd_bind_index_buffer = gir_webgpu_cmd_bind_index_buffer;
    driver->cmd_draw = gir_webgpu_cmd_draw;
    driver->cmd_draw_indexed = gir_webgpu_cmd_draw_indexed;
    driver->cmd_draw_indirect = gir_webgpu_cmd_draw_indirect;
    driver->cmd_dispatch = gir_webgpu_cmd_dispatch;
    driver->cmd_dispatch_indirect = gir_webgpu_cmd_dispatch_indirect;
}
