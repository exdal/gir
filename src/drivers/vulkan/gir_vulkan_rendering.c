#include "drivers/vulkan/gir_vulkan.h"

#include <stdint.h>
#include <string.h>

typedef struct GirVulkanPassAttachment GirVulkanPassAttachment;
struct GirVulkanPassAttachment {
    VkFormat format;
    VkSampleCountFlagBits samples;
    VkAttachmentLoadOp load_op;
    VkAttachmentStoreOp store_op;
    VkImageLayout layout;
    VkImageAspectFlags aspect;
};

// a format without stencil has no stencil to load or store
static VkAttachmentLoadOp
gir_vulkan_stencil_load(const GirVulkanPassAttachment *attachment) {
    return (attachment->aspect & VK_IMAGE_ASPECT_STENCIL_BIT) != 0
               ? attachment->load_op
               : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
}

static VkAttachmentStoreOp
gir_vulkan_stencil_store(const GirVulkanPassAttachment *attachment) {
    return (attachment->aspect & VK_IMAGE_ASPECT_STENCIL_BIT) != 0
               ? attachment->store_op
               : VK_ATTACHMENT_STORE_OP_DONT_CARE;
}

static VkResult
gir_vulkan_create_render_pass2(
    GirVulkanContext *context, Arena *arena, const GirVulkanPassAttachment *attachments,
    u32 colors_len, GIR_BOOL has_depth, u32 view_mask, VkRenderPass *out
) {
    const u32 len = colors_len + (has_depth ? 1 : 0);
    VkAttachmentDescription2 *descriptions =
        push_array(arena, VkAttachmentDescription2, GIR_MAX(len, 1));
    VkAttachmentReference2 *references = push_array(arena, VkAttachmentReference2, GIR_MAX(len, 1));
    for (u32 i = 0; i < len; i++) {
        const GirVulkanPassAttachment *attachment = &attachments[i];
        descriptions[i] = (VkAttachmentDescription2){
            .sType = VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2,
            .format = attachment->format,
            .samples = attachment->samples,
            .loadOp = attachment->load_op,
            .storeOp = attachment->store_op,
            .stencilLoadOp = gir_vulkan_stencil_load(attachment),
            .stencilStoreOp = gir_vulkan_stencil_store(attachment),
            .initialLayout = attachment->layout,
            .finalLayout = attachment->layout,
        };
        references[i] = (VkAttachmentReference2){
            .sType = VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2,
            .attachment = i,
            .layout = attachment->layout,
            .aspectMask = attachment->aspect,
        };
    }

    const VkSubpassDescription2 subpass = {
        .sType = VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2,
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .viewMask = view_mask,
        .colorAttachmentCount = colors_len,
        .pColorAttachments = references,
        .pDepthStencilAttachment = has_depth ? &references[colors_len] : GIR_NULLPTR,
    };
    const VkRenderPassCreateInfo2 info = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2,
        .attachmentCount = len,
        .pAttachments = descriptions,
        .subpassCount = 1,
        .pSubpasses = &subpass,
    };

    return context->fn.vkCreateRenderPass2(context->device, &info, GIR_NULLPTR, out);
}

// the original command, which takes the view mask in a chained struct
static VkResult
gir_vulkan_create_render_pass1(
    GirVulkanContext *context, Arena *arena, const GirVulkanPassAttachment *attachments,
    u32 colors_len, GIR_BOOL has_depth, u32 view_mask, VkRenderPass *out
) {
    const u32 len = colors_len + (has_depth ? 1 : 0);
    VkAttachmentDescription *descriptions =
        push_array(arena, VkAttachmentDescription, GIR_MAX(len, 1));
    VkAttachmentReference *references = push_array(arena, VkAttachmentReference, GIR_MAX(len, 1));
    for (u32 i = 0; i < len; i++) {
        const GirVulkanPassAttachment *attachment = &attachments[i];
        descriptions[i] = (VkAttachmentDescription){
            .format = attachment->format,
            .samples = attachment->samples,
            .loadOp = attachment->load_op,
            .storeOp = attachment->store_op,
            .stencilLoadOp = gir_vulkan_stencil_load(attachment),
            .stencilStoreOp = gir_vulkan_stencil_store(attachment),
            .initialLayout = attachment->layout,
            .finalLayout = attachment->layout,
        };
        references[i] = (VkAttachmentReference){.attachment = i, .layout = attachment->layout};
    }

    const VkSubpassDescription subpass = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = colors_len,
        .pColorAttachments = references,
        .pDepthStencilAttachment = has_depth ? &references[colors_len] : GIR_NULLPTR,
    };
    const VkRenderPassMultiviewCreateInfo multiview = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_MULTIVIEW_CREATE_INFO,
        .subpassCount = 1,
        .pViewMasks = &view_mask,
    };
    const VkRenderPassCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .pNext = view_mask != 0 ? &multiview : GIR_NULLPTR,
        .attachmentCount = len,
        .pAttachments = descriptions,
        .subpassCount = 1,
        .pSubpasses = &subpass,
    };

    return context->fn.vkCreateRenderPass(context->device, &info, GIR_NULLPTR, out);
}

// the attachments are the colors, then the depth one if has_depth
// one subpass keeps every attachment in its layout and barriers outside the pass move them
static GirResult
gir_vulkan_render_pass(
    GirVulkanContext *context, Arena *arena, const GirVulkanPassAttachment *attachments,
    u32 colors_len, GIR_BOOL has_depth, u32 view_mask, VkRenderPass *out
) {
    const u32 len = colors_len + (has_depth ? 1 : 0);
    GirVulkanBytes bytes = {0};
    gir_vulkan_put_u32(arena, &bytes, colors_len);
    gir_vulkan_put_u32(arena, &bytes, has_depth);
    gir_vulkan_put_u32(arena, &bytes, view_mask);
    for (u32 i = 0; i < len; i++) {
        const GirVulkanPassAttachment *attachment = &attachments[i];
        const u32 values[] = {
            attachment->format,
            attachment->samples,
            attachment->load_op,
            attachment->store_op,
            attachment->layout,
            attachment->aspect,
        };
        gir_vulkan_put(arena, &bytes, values, sizeof(values));
    }

    const GirVulkanKey key = gir_vulkan_key(&bytes);
    for (u32 i = 0; i < context->render_passes.len; i++) {
        const GirVulkanRenderPass *cached = &context->render_passes.data[i];
        if (gir_vulkan_key_equal(&cached->key, &key)) {
            *out = cached->render_pass;

            return GIR_SUCCESS;
        }
    }

    VkResult result;
    if (context->features & GIR_VULKAN_FEATURE_RENDER_PASS_2) {
        result = gir_vulkan_create_render_pass2(
            context,
            arena,
            attachments,
            colors_len,
            has_depth,
            view_mask,
            out
        );
    } else {
        result = gir_vulkan_create_render_pass1(
            context,
            arena,
            attachments,
            colors_len,
            has_depth,
            view_mask,
            out
        );
    }

    if (result != VK_SUCCESS) {
        return gir_vulkan_result(result);
    }

    const GirVulkanRenderPass made = {
        .key = gir_vulkan_key_clone(context->arena, &key),
        .render_pass = *out,
    };
    gir_array_push(context->arena, &context->render_passes, made);

    return GIR_SUCCESS;
}

void
gir_vulkan_destroy_render_passes(GirVulkanContext *context) {
    for (u32 i = 0; i < context->render_passes.len; i++) {
        context->fn.vkDestroyRenderPass(
            context->device,
            context->render_passes.data[i].render_pass,
            GIR_NULLPTR
        );
    }

    context->render_passes.len = 0;
}

GirResult
gir_vulkan_pipeline_target(
    GirVulkanContext *context, Arena *arena, const GirGraphicsPipelineState *state,
    VkPipelineRenderingCreateInfo *rendering, VkRenderPass *render_pass
) {
    *rendering = (VkPipelineRenderingCreateInfo){0};
    *render_pass = VK_NULL_HANDLE;
    const u32 colors_len = state->color_formats_len;
    if ((context->execution_model & GIR_EXECUTION_MODEL_RENDER_PASS) == 0) {
        VkFormat *formats = push_array(arena, VkFormat, GIR_MAX(colors_len, 1));
        for (u32 i = 0; i < colors_len; i++) {
            formats[i] = gir_vulkan_format(context, state->color_formats[i]);
        }

        *rendering = (VkPipelineRenderingCreateInfo){
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
            .viewMask = state->view_mask,
            .colorAttachmentCount = colors_len,
            .pColorAttachmentFormats = formats,
            .depthAttachmentFormat = gir_vulkan_format(context, state->depth_format),
            .stencilAttachmentFormat = gir_vulkan_format(context, state->stencil_format),
        };

        return GIR_SUCCESS;
    }

    // compatibility asks only for the same formats and samples, so load ops and layouts are made up
    const GirFormat depth_format =
        state->depth_format != GIR_FORMAT_UNDEFINED ? state->depth_format : state->stencil_format;
    const GIR_BOOL has_depth = depth_format != GIR_FORMAT_UNDEFINED;
    const VkSampleCountFlagBits samples = gir_vulkan_samples(state->samples);
    GirVulkanPassAttachment *attachments =
        push_array(arena, GirVulkanPassAttachment, colors_len + 1);
    for (u32 i = 0; i < colors_len; i++) {
        attachments[i] = (GirVulkanPassAttachment){
            .format = gir_vulkan_format(context, state->color_formats[i]),
            .samples = samples,
            .load_op = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .store_op = VK_ATTACHMENT_STORE_OP_STORE,
            .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            .aspect = VK_IMAGE_ASPECT_COLOR_BIT,
        };
    }

    if (has_depth) {
        attachments[colors_len] = (GirVulkanPassAttachment){
            .format = gir_vulkan_format(context, depth_format),
            .samples = samples,
            .load_op = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .store_op = VK_ATTACHMENT_STORE_OP_STORE,
            .layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
            .aspect = gir_vulkan_aspect(depth_format),
        };
    }

    return gir_vulkan_render_pass(
        context,
        arena,
        attachments,
        colors_len,
        has_depth,
        state->view_mask,
        render_pass
    );
}

static VkClearValue
gir_vulkan_clear_value(const GirClearValue *value, VkImageAspectFlags aspect) {
    VkClearValue clear = {0};
    if ((aspect & VK_IMAGE_ASPECT_COLOR_BIT) != 0) {
        memcpy(clear.color.uint32, value->color_u32, sizeof(clear.color.uint32));
    } else {
        clear.depthStencil.depth = value->depth_stencil.depth;
        clear.depthStencil.stencil = value->depth_stencil.stencil;
    }

    return clear;
}

// the view, ops and layout of one attachment, whose view covers the one mip level it renders to
static GirResult
gir_vulkan_attachment(
    GirDriverFrame *frame, const GirRenderingAttachment *source,
    GirVulkanPassAttachment *attachment, VkImageView *view, VkClearValue *clear
) {
    const GirFormat format = source->image.format != GIR_FORMAT_UNDEFINED
                                 ? source->image.format
                                 : source->image.image.format;
    const VkImageAspectFlags aspect = gir_vulkan_aspect(format);
    GirImageView image = source->image;
    image.range.level_count = 1;
    const GirResult result = gir_vulkan_image_view(frame, &image, aspect, view);
    if (result != GIR_SUCCESS) {
        return result;
    }

    // an attachment only read keeps what a store would write over
    // dynamic rendering has a store op that does nothing but a render pass may not
    const GirAccess written = GIR_ACCESS_COLOR_WRITE | GIR_ACCESS_DEPTH_STENCIL_WRITE;
    const GIR_BOOL has_store_none =
        (frame->context->execution_model & GIR_EXECUTION_MODEL_DYNAMIC_RENDERING) != 0;
    const GIR_BOOL is_stored = (source->access & written) != 0 || !has_store_none;
    *attachment = (GirVulkanPassAttachment){
        .format = gir_vulkan_format(frame->context, format),
        .samples = gir_vulkan_samples(source->image.image.samples),
        .load_op = gir_vulkan_load_op(source->load_op),
        .store_op = is_stored ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_NONE,
        .layout = gir_vulkan_layout(source->access, aspect),
        .aspect = aspect,
    };
    *clear = gir_vulkan_clear_value(&source->clear, aspect);

    return GIR_SUCCESS;
}

static VkRect2D
gir_vulkan_rect(GirRect2D rect) {
    return (VkRect2D){{rect.x, rect.y}, {rect.width, rect.height}};
}

static const GirRenderingAttachment *
gir_vulkan_rendering_attachment(const GirRenderingInfo *info, u32 index) {
    return index < info->colors_len ? &info->colors[index] : &info->depth;
}

static void
gir_vulkan_begin_dynamic(GirDriverFrame *frame, GirCommandList list, const GirRenderingInfo *info) {
    GirVulkanContext *context = frame->context;
    const u32 len = info->colors_len + (info->has_depth ? 1 : 0);
    VkRenderingAttachmentInfo *attachments =
        push_array(frame->arena, VkRenderingAttachmentInfo, GIR_MAX(len, 1));
    VkImageAspectFlags depth_aspect = 0;
    for (u32 i = 0; i < len; i++) {
        GirVulkanPassAttachment attachment;
        VkImageView view;
        VkClearValue clear;
        const GirResult result = gir_vulkan_attachment(
            frame,
            gir_vulkan_rendering_attachment(info, i),
            &attachment,
            &view,
            &clear
        );
        if (result != GIR_SUCCESS) {
            gir_vulkan_fail(frame, result);

            return;
        }

        attachments[i] = (VkRenderingAttachmentInfo){
            .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
            .imageView = view,
            .imageLayout = attachment.layout,
            .loadOp = attachment.load_op,
            .storeOp = attachment.store_op,
            .clearValue = clear,
        };
        if (i == info->colors_len) {
            depth_aspect = attachment.aspect;
        }
    }

    const VkRenderingAttachmentInfo *depth = &attachments[info->colors_len];
    const VkRenderingInfo rendering = {
        .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
        .renderArea = gir_vulkan_rect(info->area),
        .layerCount = GIR_MAX(info->layer_count, 1),
        .viewMask = info->view_mask,
        .colorAttachmentCount = info->colors_len,
        .pColorAttachments = attachments,
        .pDepthAttachment = (depth_aspect & VK_IMAGE_ASPECT_DEPTH_BIT) != 0 ? depth : GIR_NULLPTR,
        .pStencilAttachment =
            (depth_aspect & VK_IMAGE_ASPECT_STENCIL_BIT) != 0 ? depth : GIR_NULLPTR,
    };
    GirVulkanList *recorded = &frame->lists.data[list];
    context->fn.vkCmdBeginRendering(recorded->buffer, &rendering);
    recorded->is_rendering = true;
}

static void
gir_vulkan_end_dynamic(GirDriverFrame *frame, GirCommandList list) {
    GirVulkanList *recorded = &frame->lists.data[list];
    if (!recorded->is_rendering) {
        return;
    }

    frame->context->fn.vkCmdEndRendering(recorded->buffer);
    recorded->is_rendering = false;
}

// a framebuffer lives until the frame is reused, or until one of its views is destroyed
static GirResult
gir_vulkan_framebuffer(
    GirDriverFrame *frame, const GirVulkanFramebuffer *wanted, VkFramebuffer *out
) {
    GirVulkanContext *context = frame->context;
    for (u32 i = 0; i < frame->framebuffers.len; i++) {
        const GirVulkanFramebuffer *cached = &frame->framebuffers.data[i];
        const GIR_BOOL is_same =
            cached->render_pass == wanted->render_pass && cached->views_len == wanted->views_len &&
            cached->width == wanted->width && cached->height == wanted->height &&
            cached->layers == wanted->layers &&
            memcmp(cached->views, wanted->views, wanted->views_len * sizeof(*wanted->views)) == 0;
        if (is_same) {
            *out = cached->framebuffer;

            return GIR_SUCCESS;
        }
    }

    const VkFramebufferCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .renderPass = wanted->render_pass,
        .attachmentCount = wanted->views_len,
        .pAttachments = wanted->views,
        .width = wanted->width,
        .height = wanted->height,
        .layers = wanted->layers,
    };
    const VkResult result =
        context->fn.vkCreateFramebuffer(context->device, &info, GIR_NULLPTR, out);
    if (result != VK_SUCCESS) {
        return gir_vulkan_result(result);
    }

    GirVulkanFramebuffer made = *wanted;
    made.framebuffer = *out;
    gir_array_push(frame->arena, &frame->framebuffers, made);

    return GIR_SUCCESS;
}

static GirResult
gir_vulkan_open_render_pass(
    GirDriverFrame *frame, GirCommandList list, const GirRenderingInfo *info
) {
    GirVulkanContext *context = frame->context;
    Arena *arena = frame->arena;
    const u32 len = info->colors_len + (info->has_depth ? 1 : 0);
    GirVulkanPassAttachment *attachments =
        push_array(arena, GirVulkanPassAttachment, GIR_MAX(len, 1));
    VkClearValue *clears = push_array(arena, VkClearValue, GIR_MAX(len, 1));
    // the framebuffer is as large as its smallest attachment
    GirVulkanFramebuffer framebuffer = {
        .views_len = len,
        .views = push_array(arena, VkImageView, GIR_MAX(len, 1)),
        .width = UINT32_MAX,
        .height = UINT32_MAX,
        .layers = info->view_mask != 0 ? 1 : GIR_MAX(info->layer_count, 1),
    };
    for (u32 i = 0; i < len; i++) {
        const GirRenderingAttachment *source = gir_vulkan_rendering_attachment(info, i);
        const GirResult result =
            gir_vulkan_attachment(frame, source, &attachments[i], &framebuffer.views[i], &clears[i]);
        if (result != GIR_SUCCESS) {
            return result;
        }

        const GirImage *image = &source->image.image;
        const u32 level = source->image.range.base_level;
        framebuffer.width = GIR_MIN(framebuffer.width, GIR_MAX(image->extent.width >> level, 1));
        framebuffer.height = GIR_MIN(framebuffer.height, GIR_MAX(image->extent.height >> level, 1));
    }

    // a pass without attachments renders to the area alone
    if (len == 0) {
        framebuffer.width = (u32)info->area.x + info->area.width;
        framebuffer.height = (u32)info->area.y + info->area.height;
    }

    GirResult result = gir_vulkan_render_pass(
        context,
        arena,
        attachments,
        info->colors_len,
        info->has_depth,
        info->view_mask,
        &framebuffer.render_pass
    );
    if (result != GIR_SUCCESS) {
        return result;
    }

    VkFramebuffer made;
    result = gir_vulkan_framebuffer(frame, &framebuffer, &made);
    if (result != GIR_SUCCESS) {
        return result;
    }

    const VkRenderPassBeginInfo begin = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = framebuffer.render_pass,
        .framebuffer = made,
        .renderArea = gir_vulkan_rect(info->area),
        .clearValueCount = len,
        .pClearValues = clears,
    };
    GirVulkanList *recorded = &frame->lists.data[list];
    if (context->features & GIR_VULKAN_FEATURE_RENDER_PASS_2) {
        const VkSubpassBeginInfo subpass = {
            .sType = VK_STRUCTURE_TYPE_SUBPASS_BEGIN_INFO,
            .contents = VK_SUBPASS_CONTENTS_INLINE,
        };
        context->fn.vkCmdBeginRenderPass2(recorded->buffer, &begin, &subpass);
    } else {
        context->fn.vkCmdBeginRenderPass(recorded->buffer, &begin, VK_SUBPASS_CONTENTS_INLINE);
    }

    recorded->is_rendering = true;

    return GIR_SUCCESS;
}

static void
gir_vulkan_begin_render_pass(
    GirDriverFrame *frame, GirCommandList list, const GirRenderingInfo *info
) {
    const GirResult result = gir_vulkan_open_render_pass(frame, list, info);
    if (result != GIR_SUCCESS) {
        gir_vulkan_fail(frame, result);
    }
}

static void
gir_vulkan_end_render_pass(GirDriverFrame *frame, GirCommandList list) {
    GirVulkanList *recorded = &frame->lists.data[list];
    if (!recorded->is_rendering) {
        return;
    }

    const GirVulkanContext *context = frame->context;
    if (context->features & GIR_VULKAN_FEATURE_RENDER_PASS_2) {
        const VkSubpassEndInfo end = {.sType = VK_STRUCTURE_TYPE_SUBPASS_END_INFO};
        context->fn.vkCmdEndRenderPass2(recorded->buffer, &end);
    } else {
        context->fn.vkCmdEndRenderPass(recorded->buffer);
    }

    recorded->is_rendering = false;
}

// the command buffer of a list inside a rendering scope, null after a failed begin
static VkCommandBuffer
gir_vulkan_rendering_buffer(GirDriverFrame *frame, GirCommandList list) {
    const GirVulkanList *recorded = &frame->lists.data[list];
    if (!recorded->is_rendering) {
        gir_vulkan_fail(frame, GIR_ERROR_INVALID_PROGRAM);

        return VK_NULL_HANDLE;
    }

    return recorded->buffer;
}

static void
gir_vulkan_cmd_set_viewports(
    GirDriverFrame *frame, GirCommandList list, u32 first, const GirResolvedViewport *viewports,
    u32 viewports_len
) {
    VkViewport *converted = push_array(frame->arena, VkViewport, GIR_MAX(viewports_len, 1));
    for (u32 i = 0; i < viewports_len; i++) {
        const GirResolvedViewport *viewport = &viewports[i];
        converted[i] = (VkViewport){
            viewport->x,
            viewport->y,
            viewport->width,
            viewport->height,
            viewport->min_depth,
            viewport->max_depth,
        };
    }

    frame->context->fn
        .vkCmdSetViewport(gir_vulkan_command_buffer(frame, list), first, viewports_len, converted);
}

static void
gir_vulkan_cmd_set_scissors(
    GirDriverFrame *frame, GirCommandList list, u32 first, const GirRect2D *scissors,
    u32 scissors_len
) {
    VkRect2D *converted = push_array(frame->arena, VkRect2D, GIR_MAX(scissors_len, 1));
    for (u32 i = 0; i < scissors_len; i++) {
        converted[i] = gir_vulkan_rect(scissors[i]);
    }

    frame->context->fn
        .vkCmdSetScissor(gir_vulkan_command_buffer(frame, list), first, scissors_len, converted);
}

static void
gir_vulkan_cmd_bind_vertex_buffers(
    GirDriverFrame *frame, GirCommandList list, u32 first_binding, const GirBuffer *buffers,
    const u64 *offsets, u32 buffers_len
) {
    VkBuffer *handles = push_array(frame->arena, VkBuffer, GIR_MAX(buffers_len, 1));
    VkDeviceSize *starts = push_array(frame->arena, VkDeviceSize, GIR_MAX(buffers_len, 1));
    for (u32 i = 0; i < buffers_len; i++) {
        handles[i] = gir_vulkan_buffer_handle(&buffers[i]);
        starts[i] = buffers[i].offset + offsets[i];
    }

    frame->context->fn.vkCmdBindVertexBuffers(
        gir_vulkan_command_buffer(frame, list),
        first_binding,
        buffers_len,
        handles,
        starts
    );
}

static void
gir_vulkan_cmd_bind_index_buffer(
    GirDriverFrame *frame, GirCommandList list, const GirBuffer *buffer, u64 offset,
    GirIndexType index_type
) {
    frame->context->fn.vkCmdBindIndexBuffer(
        gir_vulkan_command_buffer(frame, list),
        gir_vulkan_buffer_handle(buffer),
        buffer->offset + offset,
        gir_vulkan_index_type(index_type)
    );
}

static void
gir_vulkan_cmd_draw(
    GirDriverFrame *frame, GirCommandList list, u32 vertex_count, u32 instance_count,
    u32 first_vertex, u32 first_instance
) {
    const VkCommandBuffer buffer = gir_vulkan_rendering_buffer(frame, list);
    if (buffer) {
        frame->context->fn
            .vkCmdDraw(buffer, vertex_count, instance_count, first_vertex, first_instance);
    }
}

static void
gir_vulkan_cmd_draw_indexed(
    GirDriverFrame *frame, GirCommandList list, u32 index_count, u32 instance_count,
    u32 first_index, i32 vertex_offset, u32 first_instance
) {
    const VkCommandBuffer buffer = gir_vulkan_rendering_buffer(frame, list);
    if (buffer) {
        frame->context->fn.vkCmdDrawIndexed(
            buffer,
            index_count,
            instance_count,
            first_index,
            vertex_offset,
            first_instance
        );
    }
}

static void
gir_vulkan_cmd_draw_indirect(
    GirDriverFrame *frame, GirCommandList list, GIR_BOOL is_indexed, const GirIndirectDraw *draw
) {
    const VkCommandBuffer buffer = gir_vulkan_rendering_buffer(frame, list);
    if (!buffer) {
        return;
    }

    const GirVulkanFunctions *fn = &frame->context->fn;
    const VkBuffer commands = gir_vulkan_buffer_handle(&draw->buffer);
    const u64 offset = draw->buffer.offset + draw->offset;
    if (draw->has_count_buffer) {
        // a device of Vulkan 1.1 may lack the count draws
        if (!fn->vkCmdDrawIndirectCount || !fn->vkCmdDrawIndexedIndirectCount) {
            gir_vulkan_fail(frame, GIR_ERROR_UNSUPPORTED);

            return;
        }

        const VkBuffer count = gir_vulkan_buffer_handle(&draw->count_buffer);
        const u64 count_offset = draw->count_buffer.offset + draw->count_offset;
        if (is_indexed) {
            fn->vkCmdDrawIndexedIndirectCount(
                buffer,
                commands,
                offset,
                count,
                count_offset,
                draw->max_count,
                draw->stride
            );
        } else {
            fn->vkCmdDrawIndirectCount(
                buffer,
                commands,
                offset,
                count,
                count_offset,
                draw->max_count,
                draw->stride
            );
        }

        return;
    }

    if (is_indexed) {
        fn->vkCmdDrawIndexedIndirect(buffer, commands, offset, draw->count, draw->stride);
    } else {
        fn->vkCmdDrawIndirect(buffer, commands, offset, draw->count, draw->stride);
    }
}

// the functions are null without GIR_VULKAN_FEATURE_MESH_SHADER
static void
gir_vulkan_cmd_draw_mesh_tasks(GirDriverFrame *frame, GirCommandList list, u32 x, u32 y, u32 z) {
    const VkCommandBuffer buffer = gir_vulkan_rendering_buffer(frame, list);
    if (!buffer) {
        return;
    }

    const GirVulkanFunctions *fn = &frame->context->fn;
    if (!fn->vkCmdDrawMeshTasksEXT) {
        gir_vulkan_fail(frame, GIR_ERROR_UNSUPPORTED);

        return;
    }

    fn->vkCmdDrawMeshTasksEXT(buffer, x, y, z);
}

static void
gir_vulkan_cmd_draw_mesh_tasks_indirect(
    GirDriverFrame *frame, GirCommandList list, const GirIndirectDraw *draw
) {
    const VkCommandBuffer buffer = gir_vulkan_rendering_buffer(frame, list);
    if (!buffer) {
        return;
    }

    const GirVulkanFunctions *fn = &frame->context->fn;
    const GIR_BOOL is_supported = draw->has_count_buffer
                                      ? fn->vkCmdDrawMeshTasksIndirectCountEXT != GIR_NULLPTR
                                      : fn->vkCmdDrawMeshTasksIndirectEXT != GIR_NULLPTR;
    if (!is_supported) {
        gir_vulkan_fail(frame, GIR_ERROR_UNSUPPORTED);

        return;
    }

    const VkBuffer commands = gir_vulkan_buffer_handle(&draw->buffer);
    const u64 offset = draw->buffer.offset + draw->offset;
    if (draw->has_count_buffer) {
        fn->vkCmdDrawMeshTasksIndirectCountEXT(
            buffer,
            commands,
            offset,
            gir_vulkan_buffer_handle(&draw->count_buffer),
            draw->count_buffer.offset + draw->count_offset,
            draw->max_count,
            draw->stride
        );
    } else {
        fn->vkCmdDrawMeshTasksIndirectEXT(buffer, commands, offset, draw->count, draw->stride);
    }
}

void
gir_vulkan_rendering_ops(const GirVulkanContext *context, GirDriver *driver) {
    const GIR_BOOL is_render_pass =
        (context->execution_model & GIR_EXECUTION_MODEL_RENDER_PASS) != 0;
    driver->cmd_begin_rendering =
        is_render_pass ? gir_vulkan_begin_render_pass : gir_vulkan_begin_dynamic;
    driver->cmd_end_rendering =
        is_render_pass ? gir_vulkan_end_render_pass : gir_vulkan_end_dynamic;
    driver->cmd_set_viewports = gir_vulkan_cmd_set_viewports;
    driver->cmd_set_scissors = gir_vulkan_cmd_set_scissors;
    driver->cmd_bind_vertex_buffers = gir_vulkan_cmd_bind_vertex_buffers;
    driver->cmd_bind_index_buffer = gir_vulkan_cmd_bind_index_buffer;
    driver->cmd_draw = gir_vulkan_cmd_draw;
    driver->cmd_draw_indexed = gir_vulkan_cmd_draw_indexed;
    driver->cmd_draw_indirect = gir_vulkan_cmd_draw_indirect;
    driver->cmd_draw_mesh_tasks = gir_vulkan_cmd_draw_mesh_tasks;
    driver->cmd_draw_mesh_tasks_indirect = gir_vulkan_cmd_draw_mesh_tasks_indirect;
}
