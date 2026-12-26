#include "drivers/webgpu/gir_webgpu.h"
#include "ir/gir_ir.h"

#include <string.h>

// what a fill copies at a time
#define GIR_WEBGPU_FILL_CHUNK GIR_KB(64)

// buffers

// WebGPU copies whole words, so a size that is not one only works up to the end of dst, where the
// driver's buffers have room for the rest
static GIR_BOOL
gir_webgpu_copy_size(
    const GirBuffer *src, u64 src_offset, const GirBuffer *dst, u64 dst_offset, u64 *size
) {
    const u64 word = sizeof(u32);
    if (src_offset % word != 0 || dst_offset % word != 0) {
        return false;
    }

    if (*size % word == 0) {
        return true;
    }

    const GIR_BOOL is_tail = dst_offset + *size == dst->offset + dst->size;
    *size = GIR_ALIGN_UP(*size, word);

    return is_tail && src_offset + *size <= wgpuBufferGetSize(gir_webgpu_buffer_handle(src)) &&
           dst_offset + *size <= wgpuBufferGetSize(gir_webgpu_buffer_handle(dst));
}

// offsets are from the start of the gir buffers
static void
gir_webgpu_copy_bytes(
    GirDriverFrame *frame, GirCommandList list, const GirBuffer *src, u64 src_offset,
    const GirBuffer *dst, u64 dst_offset, u64 size
) {
    const WGPUCommandEncoder encoder = gir_webgpu_encoder(frame, list);
    if (!encoder || size == 0) {
        return;
    }

    gir_webgpu_read_buffer(frame, src);
    gir_webgpu_write_buffer(frame, dst, dst_offset, size);
    const u64 from = src->offset + src_offset;
    const u64 to = dst->offset + dst_offset;
    if (!gir_webgpu_copy_size(src, from, dst, to, &size)) {
        gir_webgpu_fail(frame, GIR_ERROR_UNSUPPORTED);

        return;
    }

    const WGPUBuffer read = gir_webgpu_buffer_handle(src);
    const WGPUBuffer written = gir_webgpu_buffer_handle(dst);
    if (read != written) {
        wgpuCommandEncoderCopyBufferToBuffer(encoder, read, from, written, to, size);

        return;
    }

    // a copy within one buffer goes through another
    GirBuffer between;
    const GirResult result = gir_webgpu_scratch(frame, size, &between);
    if (result != GIR_SUCCESS) {
        gir_webgpu_fail(frame, result);

        return;
    }

    const WGPUBuffer scratch = gir_webgpu_buffer_handle(&between);
    wgpuCommandEncoderCopyBufferToBuffer(encoder, read, from, scratch, between.offset, size);
    wgpuCommandEncoderCopyBufferToBuffer(encoder, scratch, between.offset, written, to, size);
}

static void
gir_webgpu_cmd_copy_buffer(
    GirDriverFrame *frame, GirCommandList list, const GirBuffer *src, const GirBuffer *dst,
    const GirBufferCopy *region
) {
    gir_webgpu_copy_bytes(
        frame,
        list,
        src,
        region->src_offset,
        dst,
        region->dst_offset,
        region->size
    );
}

static void
gir_webgpu_cmd_fill_buffer(
    GirDriverFrame *frame, GirCommandList list, const GirBuffer *buffer, u64 offset, u64 size,
    u32 data
) {
    const u64 word = sizeof(u32);
    if (size % word != 0 || (buffer->offset + offset) % word != 0) {
        gir_webgpu_fail(frame, GIR_ERROR_UNSUPPORTED);

        return;
    }

    const WGPUCommandEncoder encoder = gir_webgpu_encoder(frame, list);
    if (!encoder || size == 0) {
        return;
    }

    if (data == 0) {
        const WGPUBuffer written = gir_webgpu_buffer_handle(buffer);
        gir_webgpu_write_buffer(frame, buffer, offset, size);
        wgpuCommandEncoderClearBuffer(encoder, written, buffer->offset + offset, size);

        return;
    }

    GirBuffer pattern;
    const GirResult result =
        gir_webgpu_upload(frame, GIR_MIN(size, GIR_WEBGPU_FILL_CHUNK), word, &pattern);
    if (result != GIR_SUCCESS) {
        gir_webgpu_fail(frame, result);

        return;
    }

    for (u64 at = 0; at < pattern.size; at += word) {
        memcpy((u8 *)pattern.mapped + at, &data, word);
    }

    for (u64 done = 0; done < size; done += pattern.size) {
        const u64 chunk = GIR_MIN(size - done, pattern.size);
        gir_webgpu_copy_bytes(frame, list, &pattern, 0, buffer, offset + done, chunk);
    }
}

static void
gir_webgpu_cmd_update_buffer(
    GirDriverFrame *frame, GirCommandList list, const GirBuffer *buffer, u64 offset,
    const void *data, u32 size
) {
    if (size == 0) {
        return;
    }

    GirBuffer upload;
    const GirResult result = gir_webgpu_upload(frame, size, sizeof(u32), &upload);
    if (result != GIR_SUCCESS) {
        gir_webgpu_fail(frame, result);

        return;
    }

    memcpy(upload.mapped, data, size);
    gir_webgpu_copy_bytes(frame, list, &upload, 0, buffer, offset, size);
}

// copies between buffers and textures

// what a copy moves, in rows of whole blocks
typedef struct GirWebgpuTexelCopy GirWebgpuTexelCopy;
struct GirWebgpuTexelCopy {
    WGPUTexelCopyTextureInfo texture;
    WGPUExtent3D extent;
    u32 block_height;
    // what the buffer's offset must be a multiple of
    u32 alignment;
    // the buffer's side, from its start, with the layers or slices image_pitch apart
    u64 offset;
    u64 pitch;
    u64 image_pitch;
    u64 row_size;
    u32 rows;
    // WebGPU copies all of a depth or stencil texture's level or nothing
    GIR_BOOL is_whole;
};

static u32
gir_webgpu_blocks(u32 texels, u32 block) {
    return (texels + block - 1) / block;
}

static GirAspect
gir_webgpu_copy_aspect(GirFormat format, GirAspect aspect) {
    const GirAspect aspects = gir_format_aspect(format);
    if (aspect != GIR_ASPECT_NONE) {
        return (aspect & GIR_ASPECT_DEPTH) != 0 ? GIR_ASPECT_DEPTH : aspect;
    }

    return (aspects & GIR_ASPECT_DEPTH) != 0 ? GIR_ASPECT_DEPTH : aspects;
}

static WGPUTextureAspect
gir_webgpu_texture_aspect(GirFormat format, GirAspect aspect) {
    if (gir_format_aspect(format) != (GIR_ASPECT_DEPTH | GIR_ASPECT_STENCIL)) {
        return WGPUTextureAspect_All;
    }

    return aspect == GIR_ASPECT_STENCIL ? WGPUTextureAspect_StencilOnly
                                        : WGPUTextureAspect_DepthOnly;
}

// layers a region leaves out are the ones its view has left
static u32
gir_webgpu_region_layers(const GirImageView *view, u32 base_layer, u32 layer_count) {
    if (layer_count != 0 && layer_count != GIR_REMAINING) {
        return layer_count;
    }

    const u32 layers = gir_webgpu_view_layers(view);

    return layers > base_layer ? layers - base_layer : 0;
}

static GIR_BOOL
gir_webgpu_texel_copy(
    const GirBuffer *buffer, const GirImageView *view, const GirBufferImageCopy *region,
    GirWebgpuTexelCopy *copy
) {
    const GirImage *image = &view->image;
    const GirAspect aspect = gir_webgpu_copy_aspect(image->format, region->aspect);
    const GirWebgpuBlock block = gir_webgpu_block(image->format, aspect);
    if (block.bytes == 0) {
        return false;
    }

    const u32 level = view->range.base_level + region->mip_level;
    GirExtent3D extent = region->image_extent;
    if (extent.width == 0 || extent.height == 0 || extent.depth == 0) {
        extent = gir_webgpu_mip_extent(image, level);
    }

    const GIR_BOOL is_3d = image->image_type == GIR_IMAGE_TYPE_3D;
    const u32 columns = gir_webgpu_blocks(extent.width, block.width);
    const u32 rows = gir_webgpu_blocks(extent.height, block.height);
    const u32 row_length = region->buffer_row_length ? region->buffer_row_length : extent.width;
    const u32 height = region->buffer_image_height ? region->buffer_image_height : extent.height;
    const u64 pitch = (u64)gir_webgpu_blocks(row_length, block.width) * block.bytes;
    *copy = (GirWebgpuTexelCopy){
        .texture =
            {
                .texture = gir_webgpu_image_handle(image),
                .mipLevel = level,
                .origin =
                    {
                        .x = (u32)region->image_offset.x,
                        .y = (u32)region->image_offset.y,
                        .z = is_3d ? (u32)region->image_offset.z
                                   : view->range.base_layer + region->base_layer,
                    },
                .aspect = gir_webgpu_texture_aspect(image->format, aspect),
            },
        .extent =
            {
                .width = columns * block.width,
                .height = rows * block.height,
                .depthOrArrayLayers =
                    is_3d ? extent.depth
                          : gir_webgpu_region_layers(view, region->base_layer, region->layer_count),
            },
        .block_height = block.height,
        .alignment = aspect == GIR_ASPECT_COLOR ? block.bytes : (u32)sizeof(u32),
        .offset = buffer->offset + region->buffer_offset,
        .pitch = pitch,
        .image_pitch = pitch * gir_webgpu_blocks(height, block.height),
        .row_size = (u64)columns * block.bytes,
        .rows = rows,
        .is_whole = aspect != GIR_ASPECT_COLOR,
    };

    return copy->texture.texture && columns != 0 && rows != 0 &&
           copy->extent.depthOrArrayLayers != 0 && copy->row_size <= pitch;
}

// from the first byte the copy touches in the buffer to the last
static u64
gir_webgpu_texel_copy_size(const GirWebgpuTexelCopy *copy) {
    return (copy->extent.depthOrArrayLayers - 1) * copy->image_pitch +
           (copy->rows - 1) * copy->pitch + copy->row_size;
}

static void
gir_webgpu_encode_texels(
    WGPUCommandEncoder encoder, GIR_BOOL is_upload, WGPUBuffer buffer,
    WGPUTexelCopyBufferLayout layout, const WGPUTexelCopyTextureInfo *texture,
    const WGPUExtent3D *extent
) {
    const WGPUTexelCopyBufferInfo info = {.layout = layout, .buffer = buffer};
    if (is_upload) {
        wgpuCommandEncoderCopyBufferToTexture(encoder, &info, texture, extent);
    } else {
        wgpuCommandEncoderCopyTextureToBuffer(encoder, texture, &info, extent);
    }
}

// one copy when the buffer's rows are laid out as WebGPU wants them
static GIR_BOOL
gir_webgpu_copy_direct(
    WGPUCommandEncoder encoder, GIR_BOOL is_upload, WGPUBuffer buffer,
    const GirWebgpuTexelCopy *copy
) {
    const GIR_BOOL is_one_row = copy->rows == 1 && copy->extent.depthOrArrayLayers == 1;
    const GIR_BOOL is_aligned =
        copy->pitch % GIR_WEBGPU_ROW_ALIGNMENT == 0 && copy->pitch < WGPU_COPY_STRIDE_UNDEFINED;
    if (copy->offset % copy->alignment != 0 || (!is_one_row && !is_aligned)) {
        return false;
    }

    const WGPUTexelCopyBufferLayout layout = {
        .offset = copy->offset,
        .bytesPerRow = is_one_row ? WGPU_COPY_STRIDE_UNDEFINED : (u32)copy->pitch,
        .rowsPerImage =
            is_one_row ? WGPU_COPY_STRIDE_UNDEFINED : (u32)(copy->image_pitch / copy->pitch),
    };
    gir_webgpu_encode_texels(encoder, is_upload, buffer, layout, &copy->texture, &copy->extent);

    return true;
}

static GIR_BOOL
gir_webgpu_copy_rows(
    WGPUCommandEncoder encoder, GIR_BOOL is_upload, WGPUBuffer buffer,
    const GirWebgpuTexelCopy *copy
) {
    if (copy->is_whole || copy->offset % copy->alignment != 0 ||
        copy->pitch % copy->alignment != 0) {
        return false;
    }

    const WGPUExtent3D extent = {copy->extent.width, copy->block_height, 1};
    for (u32 image = 0; image < copy->extent.depthOrArrayLayers; image++) {
        for (u32 row = 0; row < copy->rows; row++) {
            const WGPUTexelCopyBufferLayout layout = {
                .offset = copy->offset + image * copy->image_pitch + row * copy->pitch,
                .bytesPerRow = WGPU_COPY_STRIDE_UNDEFINED,
                .rowsPerImage = WGPU_COPY_STRIDE_UNDEFINED,
            };
            WGPUTexelCopyTextureInfo texture = copy->texture;
            texture.origin.y += row * copy->block_height;
            texture.origin.z += image;
            gir_webgpu_encode_texels(encoder, is_upload, buffer, layout, &texture, &extent);
        }
    }

    return true;
}

// the same copy with its rows as WebGPU wants them, from the offset on
static GirWebgpuTexelCopy
gir_webgpu_aligned_copy(const GirWebgpuTexelCopy *copy, u64 offset) {
    GirWebgpuTexelCopy aligned = *copy;
    aligned.offset = offset;
    aligned.pitch = GIR_ALIGN_UP(copy->row_size, (u64)GIR_WEBGPU_ROW_ALIGNMENT);
    aligned.image_pitch = aligned.pitch * copy->rows;

    return aligned;
}

static GIR_BOOL
gir_webgpu_copy_from_host(
    GirDriverFrame *frame, WGPUCommandEncoder encoder, const GirBuffer *buffer,
    const GirWebgpuTexelCopy *copy
) {
    const u8 *host = gir_webgpu_host_bytes(frame, buffer);
    if (!host || copy->offset - buffer->offset + gir_webgpu_texel_copy_size(copy) > buffer->size) {
        return false;
    }

    const GirWebgpuTexelCopy aligned = gir_webgpu_aligned_copy(copy, 0);
    const u32 images = copy->extent.depthOrArrayLayers;
    GirBuffer upload;
    const GirResult result =
        gir_webgpu_upload(frame, aligned.image_pitch * images, copy->alignment, &upload);
    if (result != GIR_SUCCESS) {
        gir_webgpu_fail(frame, result);

        return true;
    }

    const GirWebgpuRepack repack = {
        .src = host + (copy->offset - buffer->offset),
        .src_pitch = copy->pitch,
        .src_image_pitch = copy->image_pitch,
        .dst = upload.mapped,
        .dst_pitch = aligned.pitch,
        .row_size = copy->row_size,
        .rows = copy->rows,
        .images = images,
    };
    gir_array_push(frame->arena, &frame->repacks, repack);
    const GirWebgpuTexelCopy from_upload = gir_webgpu_aligned_copy(copy, upload.offset);

    return gir_webgpu_copy_direct(encoder, true, gir_webgpu_buffer_handle(&upload), &from_upload);
}

// lays the rows out again in another buffer, which needs them to be whole words
static GIR_BOOL
gir_webgpu_copy_through(
    GirDriverFrame *frame, WGPUCommandEncoder encoder, GIR_BOOL is_upload, WGPUBuffer buffer,
    const GirWebgpuTexelCopy *copy
) {
    const u64 word = sizeof(u32);
    if (copy->offset % word != 0 || copy->pitch % word != 0 || copy->row_size % word != 0) {
        return false;
    }

    const u32 images = copy->extent.depthOrArrayLayers;
    GirBuffer between;
    const GirResult result =
        gir_webgpu_scratch(frame, gir_webgpu_aligned_copy(copy, 0).image_pitch * images, &between);
    if (result != GIR_SUCCESS) {
        gir_webgpu_fail(frame, result);

        return true;
    }

    const WGPUBuffer scratch = gir_webgpu_buffer_handle(&between);
    const GirWebgpuTexelCopy aligned = gir_webgpu_aligned_copy(copy, between.offset);
    if (!is_upload) {
        gir_webgpu_copy_direct(encoder, false, scratch, &aligned);
    }

    for (u32 image = 0; image < images; image++) {
        for (u32 row = 0; row < copy->rows; row++) {
            const u64 loose = copy->offset + image * copy->image_pitch + row * copy->pitch;
            const u64 laid = aligned.offset + image * aligned.image_pitch + row * aligned.pitch;
            wgpuCommandEncoderCopyBufferToBuffer(
                encoder,
                is_upload ? buffer : scratch,
                is_upload ? loose : laid,
                is_upload ? scratch : buffer,
                is_upload ? laid : loose,
                copy->row_size
            );
        }
    }

    if (is_upload) {
        gir_webgpu_copy_direct(encoder, true, scratch, &aligned);
    }

    return true;
}

// nothing but a draw writes 32 bit depth
static GIR_BOOL
gir_webgpu_is_uploadable(GirFormat format, GirAspect aspect) {
    const GIR_BOOL is_depth32 =
        format == GIR_FORMAT_D32_FLOAT || format == GIR_FORMAT_D32_FLOAT_S8_UINT;

    return !is_depth32 || gir_webgpu_copy_aspect(format, aspect) == GIR_ASPECT_STENCIL;
}

static void
gir_webgpu_cmd_copy_buffer_to_image(
    GirDriverFrame *frame, GirCommandList list, const GirBuffer *buffer, const GirImageView *image,
    const GirBufferImageCopy *region
) {
    const WGPUCommandEncoder encoder = gir_webgpu_encoder(frame, list);
    if (!encoder) {
        return;
    }

    GirWebgpuTexelCopy copy;
    if (!gir_webgpu_is_uploadable(image->image.format, region->aspect) ||
        !gir_webgpu_texel_copy(buffer, image, region, &copy)) {
        gir_webgpu_fail(frame, GIR_ERROR_UNSUPPORTED);

        return;
    }

    const WGPUBuffer read = gir_webgpu_buffer_handle(buffer);
    gir_webgpu_read_buffer(frame, buffer);
    if (!gir_webgpu_copy_direct(encoder, true, read, &copy) &&
        !gir_webgpu_copy_from_host(frame, encoder, buffer, &copy) &&
        !gir_webgpu_copy_through(frame, encoder, true, read, &copy) &&
        !gir_webgpu_copy_rows(encoder, true, read, &copy)) {
        gir_webgpu_fail(frame, GIR_ERROR_UNSUPPORTED);
    }
}

static void
gir_webgpu_cmd_copy_image_to_buffer(
    GirDriverFrame *frame, GirCommandList list, const GirImageView *image, const GirBuffer *buffer,
    const GirBufferImageCopy *region
) {
    const WGPUCommandEncoder encoder = gir_webgpu_encoder(frame, list);
    if (!encoder) {
        return;
    }

    GirWebgpuTexelCopy copy;
    if (!gir_webgpu_texel_copy(buffer, image, region, &copy)) {
        gir_webgpu_fail(frame, GIR_ERROR_UNSUPPORTED);

        return;
    }

    const WGPUBuffer written = gir_webgpu_buffer_handle(buffer);
    gir_webgpu_write_buffer(frame, buffer, region->buffer_offset, gir_webgpu_texel_copy_size(&copy));
    if (!gir_webgpu_copy_direct(encoder, false, written, &copy) &&
        !gir_webgpu_copy_through(frame, encoder, false, written, &copy) &&
        !gir_webgpu_copy_rows(encoder, false, written, &copy)) {
        gir_webgpu_fail(frame, GIR_ERROR_UNSUPPORTED);
    }
}

// copies between textures

typedef struct GirWebgpuImageCopy GirWebgpuImageCopy;
struct GirWebgpuImageCopy {
    WGPUTexelCopyTextureInfo src;
    WGPUTexelCopyTextureInfo dst;
    WGPUExtent3D extent;
};

static GirWebgpuImageCopy
gir_webgpu_image_copy(const GirImageView *src, const GirImageView *dst, const GirImageCopy *region) {
    const GIR_BOOL is_src_3d = src->image.image_type == GIR_IMAGE_TYPE_3D;
    const GIR_BOOL is_dst_3d = dst->image.image_type == GIR_IMAGE_TYPE_3D;
    GirExtent3D extent = region->extent;
    if (extent.width == 0 || extent.height == 0 || extent.depth == 0) {
        extent = gir_webgpu_mip_extent(&src->image, src->range.base_level + region->src_mip);
    }

    // layers of a 2D image may be copied to slices of a 3D one, and back
    const u32 layers = gir_webgpu_region_layers(src, region->src_layer, region->layer_count);
    const GirWebgpuBlock block = gir_webgpu_block(src->image.format, GIR_ASPECT_NONE);

    return (GirWebgpuImageCopy){
        .src =
            {
                .texture = gir_webgpu_image_handle(&src->image),
                .mipLevel = src->range.base_level + region->src_mip,
                .origin =
                    {
                        .x = (u32)region->src_offset.x,
                        .y = (u32)region->src_offset.y,
                        .z = is_src_3d ? (u32)region->src_offset.z
                                       : src->range.base_layer + region->src_layer,
                    },
                .aspect = WGPUTextureAspect_All,
            },
        .dst =
            {
                .texture = gir_webgpu_image_handle(&dst->image),
                .mipLevel = dst->range.base_level + region->dst_mip,
                .origin =
                    {
                        .x = (u32)region->dst_offset.x,
                        .y = (u32)region->dst_offset.y,
                        .z = is_dst_3d ? (u32)region->dst_offset.z
                                       : dst->range.base_layer + region->dst_layer,
                    },
                .aspect = WGPUTextureAspect_All,
            },
        .extent = {
            .width = gir_webgpu_blocks(extent.width, block.width) * block.width,
            .height = gir_webgpu_blocks(extent.height, block.height) * block.height,
            .depthOrArrayLayers = is_src_3d ? extent.depth : layers,
        },
    };
}

// a copy between formats of the same block size, or within one level of a layer
static GIR_BOOL
gir_webgpu_copy_image_through(
    GirDriverFrame *frame, WGPUCommandEncoder encoder, GirFormat src_format, GirFormat dst_format,
    const GirWebgpuImageCopy *copy
) {
    const GirWebgpuBlock src = gir_webgpu_block(src_format, GIR_ASPECT_NONE);
    const GirWebgpuBlock dst = gir_webgpu_block(dst_format, GIR_ASPECT_NONE);
    if (gir_format_aspect(src_format) != GIR_ASPECT_COLOR ||
        gir_format_aspect(dst_format) != GIR_ASPECT_COLOR || src.bytes == 0 ||
        src.bytes != dst.bytes) {
        return false;
    }

    const u32 columns = copy->extent.width / src.width;
    const u32 rows = copy->extent.height / src.height;
    const u32 images = copy->extent.depthOrArrayLayers;
    const u64 pitch = GIR_ALIGN_UP((u64)columns * src.bytes, (u64)GIR_WEBGPU_ROW_ALIGNMENT);
    GirBuffer between;
    const GirResult result = gir_webgpu_scratch(frame, pitch * rows * images, &between);
    if (result != GIR_SUCCESS) {
        gir_webgpu_fail(frame, result);

        return true;
    }

    const WGPUTexelCopyBufferLayout layout = {
        .offset = between.offset,
        .bytesPerRow = (u32)pitch,
        .rowsPerImage = rows,
    };
    const WGPUExtent3D written = {columns * dst.width, rows * dst.height, images};
    const WGPUBuffer scratch = gir_webgpu_buffer_handle(&between);
    gir_webgpu_encode_texels(encoder, false, scratch, layout, &copy->src, &copy->extent);
    gir_webgpu_encode_texels(encoder, true, scratch, layout, &copy->dst, &written);

    return true;
}

static void
gir_webgpu_cmd_copy_image(
    GirDriverFrame *frame, GirCommandList list, const GirImageView *src, const GirImageView *dst,
    const GirImageCopy *region
) {
    const WGPUCommandEncoder encoder = gir_webgpu_encoder(frame, list);
    if (!encoder) {
        return;
    }

    const GirWebgpuImageCopy copy = gir_webgpu_image_copy(src, dst, region);
    const GirFormat src_format = src->image.format;
    const GirFormat dst_format = dst->image.format;
    if (!copy.src.texture || !copy.dst.texture || copy.extent.depthOrArrayLayers == 0) {
        gir_webgpu_fail(frame, GIR_ERROR_INVALID_PROGRAM);

        return;
    }

    const u32 depth = copy.extent.depthOrArrayLayers;
    const GIR_BOOL is_overlapping = src->image.image_type == GIR_IMAGE_TYPE_3D ||
                                    (copy.src.origin.z < copy.dst.origin.z + depth &&
                                     copy.dst.origin.z < copy.src.origin.z + depth);
    const GIR_BOOL is_same_level = copy.src.texture == copy.dst.texture &&
                                   copy.src.mipLevel == copy.dst.mipLevel && is_overlapping;
    const GIR_BOOL is_same_format =
        src_format == dst_format || gir_webgpu_srgb_pair(src_format) == dst_format;
    if (is_same_format && !is_same_level) {
        wgpuCommandEncoderCopyTextureToTexture(encoder, &copy.src, &copy.dst, &copy.extent);

        return;
    }

    if (!gir_webgpu_copy_image_through(frame, encoder, src_format, dst_format, &copy)) {
        gir_webgpu_fail(frame, GIR_ERROR_UNSUPPORTED);
    }
}

// passes of the driver's own

static GIR_BOOL
gir_webgpu_is_target(const GirImageView *view) {
    const WGPUTexture texture = gir_webgpu_image_handle(&view->image);

    return texture && (wgpuTextureGetUsage(texture) & WGPUTextureUsage_RenderAttachment) != 0;
}

WGPUTextureView
gir_webgpu_target_view(
    GirDriverFrame *frame, const GirImageView *image, u32 level, u32 layer, u32 *slice
) {
    const GIR_BOOL is_3d = image->image.image_type == GIR_IMAGE_TYPE_3D;
    const WGPUTextureFormat format = gir_webgpu_key_format(image);
    *slice = is_3d ? layer : WGPU_DEPTH_SLICE_UNDEFINED;
    if (!gir_webgpu_is_target(image)) {
        gir_webgpu_fail(frame, GIR_ERROR_UNSUPPORTED);

        return GIR_NULLPTR;
    }

    const GirWebgpuViewKey key = {
        .texture = gir_webgpu_image_handle(&image->image),
        .format = format,
        .dimension = is_3d ? WGPUTextureViewDimension_3D : WGPUTextureViewDimension_2D,
        .aspect = WGPUTextureAspect_All,
        .usage = format == WGPUTextureFormat_Undefined ? WGPUTextureUsage_None
                                                       : WGPUTextureUsage_RenderAttachment,
        .base_level = level,
        .level_count = 1,
        .base_layer = is_3d ? 0 : layer,
        .layer_count = 1,
    };

    return gir_webgpu_view(frame, &image->image, &key);
}

WGPUColor
gir_webgpu_clear_color(GirFormat format, const GirClearValue *value) {
    switch (gir_webgpu_number(format)) {
    case GIR_WEBGPU_NUMBER_UINT: {
        const u32 *color = value->color_u32;

        return (WGPUColor){color[0], color[1], color[2], color[3]};
    }
    case GIR_WEBGPU_NUMBER_SINT: {
        const i32 *color = value->color_i32;

        return (WGPUColor){color[0], color[1], color[2], color[3]};
    }
    case GIR_WEBGPU_NUMBER_FLOAT: break;
    }

    const f32 *color = value->color_f32;

    return (WGPUColor){color[0], color[1], color[2], color[3]};
}

// a pass over one level and layer of the image, cleared first when there is a value
// null fails the frame, else gir_webgpu_end_pass ends it
static WGPURenderPassEncoder
gir_webgpu_begin_pass(
    GirDriverFrame *frame, GirCommandList list, const GirImageView *image, u32 level, u32 layer,
    const GirClearValue *value
) {
    const WGPUCommandEncoder encoder = gir_webgpu_encoder(frame, list);
    if (!encoder) {
        return GIR_NULLPTR;
    }

    u32 slice;
    const WGPUTextureView view = gir_webgpu_target_view(frame, image, level, layer, &slice);
    if (!view) {
        return GIR_NULLPTR;
    }

    const GirClearValue none = {0};
    const GirFormat format = gir_webgpu_view_format(image);
    const GirAspect aspect = gir_format_aspect(format);
    const WGPULoadOp load = value ? WGPULoadOp_Clear : WGPULoadOp_Load;
    value = value ? value : &none;
    WGPURenderPassColorAttachment color = {0};
    WGPURenderPassDepthStencilAttachment depth_stencil = {0};
    if (aspect == GIR_ASPECT_COLOR) {
        color = (WGPURenderPassColorAttachment){
            .view = view,
            .depthSlice = slice,
            .loadOp = load,
            .storeOp = WGPUStoreOp_Store,
            .clearValue = gir_webgpu_clear_color(format, value),
        };
    } else {
        const GIR_BOOL has_depth = (aspect & GIR_ASPECT_DEPTH) != 0;
        const GIR_BOOL has_stencil = (aspect & GIR_ASPECT_STENCIL) != 0;
        depth_stencil = (WGPURenderPassDepthStencilAttachment){
            .view = view,
            .depthLoadOp = has_depth ? load : WGPULoadOp_Undefined,
            .depthStoreOp = has_depth ? WGPUStoreOp_Store : WGPUStoreOp_Undefined,
            .depthClearValue = has_depth ? value->depth_stencil.depth : 0.0f,
            .stencilLoadOp = has_stencil ? load : WGPULoadOp_Undefined,
            .stencilStoreOp = has_stencil ? WGPUStoreOp_Store : WGPUStoreOp_Undefined,
            .stencilClearValue = value->depth_stencil.stencil,
        };
    }

    const WGPURenderPassDescriptor info = {
        .label = gir_webgpu_string("gir transfer"),
        .colorAttachmentCount = aspect == GIR_ASPECT_COLOR ? 1 : 0,
        .colorAttachments = &color,
        .depthStencilAttachment = aspect == GIR_ASPECT_COLOR ? GIR_NULLPTR : &depth_stencil,
    };
    const WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(encoder, &info);
    if (!pass) {
        gir_webgpu_fail(frame, GIR_ERROR_DRIVER);
    }

    return pass;
}

static void
gir_webgpu_end_pass(WGPURenderPassEncoder pass) {
    wgpuRenderPassEncoderEnd(pass);
    wgpuRenderPassEncoderRelease(pass);
}

// a triangle over the whole target, at the depth given
#define GIR_WEBGPU_VERTEX(depth)                                                                   \
    "@vertex fn vertex(@builtin(vertex_index) index: u32) -> @builtin(position) vec4<f32> {\n"     \
    "    let corner = vec2<f32>(f32((index << 1u) & 2u), f32(index & 2u));\n"                      \
    "    return vec4<f32>(corner * 2.0 - 1.0, " depth ", 1.0);\n"                                  \
    "}\n"
#define GIR_WEBGPU_CLEAR(type)                                                                     \
    "@group(0) @binding(0) var<uniform> value: vec4<" type                                         \
    ">;\n" GIR_WEBGPU_VERTEX("0.0") "@fragment fn fragment() -> @location(0) vec4<" type "> {\n"   \
                                    "    return value;\n"                                          \
                                    "}\n"
// scale.xy takes a pixel of the target to a texel of the source, and scale.zw to its coordinate
#define GIR_WEBGPU_BLIT(texture, result, value)                                                    \
    "@group(0) @binding(0) var<uniform> scale: vec4<f32>;\n"                                       \
    "@group(0) @binding(1) var source: " texture ";\n" GIR_WEBGPU_VERTEX(                          \
        "0.0"                                                                                      \
    ) "@fragment fn fragment(@builtin(position) at: vec4<f32>) -> " result " {\n"                  \
      "    return " value ";\n"                                                                    \
      "}\n"
#define GIR_WEBGPU_LOAD "textureLoad(source, vec2<i32>(at.xy * scale.xy), 0)"

static const char *
gir_webgpu_utility_code(GirWebgpuUtilityKind kind) {
    switch (kind) {
    case GIR_WEBGPU_UTILITY_CLEAR_F32: return GIR_WEBGPU_CLEAR("f32");
    case GIR_WEBGPU_UTILITY_CLEAR_U32: return GIR_WEBGPU_CLEAR("u32");
    case GIR_WEBGPU_UTILITY_CLEAR_I32: return GIR_WEBGPU_CLEAR("i32");
    case GIR_WEBGPU_UTILITY_CLEAR_DEPTH_STENCIL:
        return "@group(0) @binding(0) var<uniform> value: vec4<f32>;\n" GIR_WEBGPU_VERTEX("value.x");
    case GIR_WEBGPU_UTILITY_BLIT_F32:
        return GIR_WEBGPU_BLIT("texture_2d<f32>", "@location(0) vec4<f32>", GIR_WEBGPU_LOAD);
    case GIR_WEBGPU_UTILITY_BLIT_U32:
        return GIR_WEBGPU_BLIT("texture_2d<u32>", "@location(0) vec4<u32>", GIR_WEBGPU_LOAD);
    case GIR_WEBGPU_UTILITY_BLIT_I32:
        return GIR_WEBGPU_BLIT("texture_2d<i32>", "@location(0) vec4<i32>", GIR_WEBGPU_LOAD);
    case GIR_WEBGPU_UTILITY_BLIT_DEPTH:
        return GIR_WEBGPU_BLIT("texture_depth_2d", "@builtin(frag_depth) f32", GIR_WEBGPU_LOAD);
    case GIR_WEBGPU_UTILITY_BLIT_LINEAR:
        return "@group(0) @binding(2) var filtered: sampler;\n" GIR_WEBGPU_BLIT(
            "texture_2d<f32>",
            "@location(0) vec4<f32>",
            "textureSampleLevel(source, filtered, at.xy * scale.zw, 0.0)"
        );
    }

    return "";
}

static WGPUBindGroupLayout
gir_webgpu_utility_layout(const GirWebgpuContext *context, GirWebgpuUtilityKind kind) {
    WGPUTextureSampleType sampled = WGPUTextureSampleType_BindingNotUsed;
    switch (kind) {
    case GIR_WEBGPU_UTILITY_BLIT_F32: sampled = WGPUTextureSampleType_UnfilterableFloat; break;
    case GIR_WEBGPU_UTILITY_BLIT_U32: sampled = WGPUTextureSampleType_Uint; break;
    case GIR_WEBGPU_UTILITY_BLIT_I32: sampled = WGPUTextureSampleType_Sint; break;
    case GIR_WEBGPU_UTILITY_BLIT_DEPTH: sampled = WGPUTextureSampleType_Depth; break;
    case GIR_WEBGPU_UTILITY_BLIT_LINEAR: sampled = WGPUTextureSampleType_Float; break;
    default:;
    }

    const WGPUBindGroupLayoutEntry entries[] = {
        {
            .binding = 0,
            .visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment,
            .buffer = {.type = WGPUBufferBindingType_Uniform},
        },
        {
            .binding = 1,
            .visibility = WGPUShaderStage_Fragment,
            .texture = {.sampleType = sampled, .viewDimension = WGPUTextureViewDimension_2D},
        },
        {
            .binding = 2,
            .visibility = WGPUShaderStage_Fragment,
            .sampler = {.type = WGPUSamplerBindingType_Filtering},
        },
    };
    u32 entries_len = sampled == WGPUTextureSampleType_BindingNotUsed ? 1 : 2;
    entries_len += kind == GIR_WEBGPU_UTILITY_BLIT_LINEAR ? 1 : 0;
    const WGPUBindGroupLayoutDescriptor info = {
        .label = gir_webgpu_string("gir transfer"),
        .entryCount = entries_len,
        .entries = entries,
    };

    return wgpuDeviceCreateBindGroupLayout(context->device, &info);
}

static WGPURenderPipeline
gir_webgpu_utility_pipeline(
    const GirWebgpuContext *context, const GirWebgpuUtility *utility, GirFormat format,
    WGPUShaderModule module, WGPUPipelineLayout layout
) {
    const GirAspect aspect = gir_format_aspect(format);
    const GIR_BOOL is_color = aspect == GIR_ASPECT_COLOR;
    const GIR_BOOL is_clear = utility->kind == GIR_WEBGPU_UTILITY_CLEAR_DEPTH_STENCIL;
    const GIR_BOOL has_stencil = is_clear && (aspect & GIR_ASPECT_STENCIL) != 0;
    const WGPUColorTargetState target = {
        .format = utility->format,
        .writeMask = WGPUColorWriteMask_All,
    };
    const WGPUFragmentState fragment = {
        .module = module,
        .entryPoint = gir_webgpu_string("fragment"),
        .targetCount = is_color ? 1 : 0,
        .targets = &target,
    };
    const WGPUStencilFaceState face = {
        .compare = WGPUCompareFunction_Always,
        .failOp = WGPUStencilOperation_Keep,
        .depthFailOp = WGPUStencilOperation_Keep,
        .passOp = has_stencil ? WGPUStencilOperation_Replace : WGPUStencilOperation_Keep,
    };
    const GIR_BOOL has_depth = (aspect & GIR_ASPECT_DEPTH) != 0;
    const WGPUDepthStencilState depth_stencil = {
        .format = utility->format,
        .depthWriteEnabled = has_depth ? WGPUOptionalBool_True : WGPUOptionalBool_False,
        .depthCompare = WGPUCompareFunction_Always,
        .stencilFront = face,
        .stencilBack = face,
        .stencilReadMask = ~(u32)0,
        .stencilWriteMask = ~(u32)0,
    };
    const WGPURenderPipelineDescriptor info = {
        .label = gir_webgpu_string("gir transfer"),
        .layout = layout,
        .vertex = {.module = module, .entryPoint = gir_webgpu_string("vertex")},
        .primitive =
            {
                .topology = WGPUPrimitiveTopology_TriangleList,
                .frontFace = WGPUFrontFace_CCW,
                .cullMode = WGPUCullMode_None,
            },
        .depthStencil = is_color ? GIR_NULLPTR : &depth_stencil,
        .multisample = {.count = utility->samples, .mask = ~(u32)0},
        .fragment = is_clear ? GIR_NULLPTR : &fragment,
    };

    return wgpuDeviceCreateRenderPipeline(context->device, &info);
}

static const GirWebgpuUtility *
gir_webgpu_utility(
    GirDriverFrame *frame, GirWebgpuUtilityKind kind, GirFormat format, GirSamples samples
) {
    GirWebgpuContext *context = frame->context;
    GirWebgpuUtility made = {
        .kind = kind,
        .format = gir_webgpu_format(format),
        .samples = GIR_MAX((u32)samples, 1),
    };
    for (u32 i = 0; i < context->utilities.len; i++) {
        const GirWebgpuUtility *utility = &context->utilities.data[i];
        if (utility->kind == made.kind && utility->format == made.format &&
            utility->samples == made.samples) {
            return utility;
        }
    }

    const WGPUShaderSourceWGSL source = {
        .chain = {.sType = WGPUSType_ShaderSourceWGSL},
        .code = gir_webgpu_string(gir_webgpu_utility_code(kind)),
    };
    const WGPUShaderModuleDescriptor shader = {
        .nextInChain = (WGPUChainedStruct *)&source.chain,
        .label = gir_webgpu_string("gir transfer"),
    };
    made.layout = gir_webgpu_utility_layout(context, kind);
    const WGPUPipelineLayoutDescriptor layout_info = {
        .label = gir_webgpu_string("gir transfer"),
        .bindGroupLayoutCount = 1,
        .bindGroupLayouts = &made.layout,
    };
    const WGPUShaderModule module = wgpuDeviceCreateShaderModule(context->device, &shader);
    const WGPUPipelineLayout layout = wgpuDeviceCreatePipelineLayout(context->device, &layout_info);
    if (made.layout && module && layout) {
        made.pipeline = gir_webgpu_utility_pipeline(context, &made, format, module, layout);
    }

    if (layout) {
        wgpuPipelineLayoutRelease(layout);
    }

    if (module) {
        wgpuShaderModuleRelease(module);
    }

    if (!made.pipeline) {
        if (made.layout) {
            wgpuBindGroupLayoutRelease(made.layout);
        }

        gir_webgpu_fail(frame, GIR_ERROR_DRIVER);

        return GIR_NULLPTR;
    }

    gir_array_push(context->arena, &context->utilities, made);

    return &context->utilities.data[context->utilities.len - 1];
}

void
gir_webgpu_destroy_utilities(GirWebgpuContext *context) {
    for (u32 i = 0; i < context->utilities.len; i++) {
        wgpuRenderPipelineRelease(context->utilities.data[i].pipeline);
        wgpuBindGroupLayoutRelease(context->utilities.data[i].layout);
    }

    context->utilities.len = 0;
}

// draws over the scissor, value being what the utility's uniform holds and source null for a clear
static void
gir_webgpu_draw_utility(
    GirDriverFrame *frame, const GirWebgpuUtility *utility, WGPURenderPassEncoder pass,
    const void *value, WGPUTextureView source
) {
    const u32 size = sizeof(f32) * 4;
    GirBuffer upload;
    const GirResult result = gir_webgpu_upload(frame, size, 1, &upload);
    if (result != GIR_SUCCESS) {
        gir_webgpu_fail(frame, result);

        return;
    }

    memcpy(upload.mapped, value, size);
    const WGPUBindGroupEntry entries[] = {
        {
            .binding = 0,
            .buffer = gir_webgpu_buffer_handle(&upload),
            .offset = upload.offset,
            .size = size,
        },
        {.binding = 1, .textureView = source},
        {.binding = 2, .sampler = frame->context->linear_sampler},
    };
    u32 entries_len = source ? 2 : 1;
    entries_len += utility->kind == GIR_WEBGPU_UTILITY_BLIT_LINEAR ? 1 : 0;
    const WGPUBindGroupDescriptor info = {
        .label = gir_webgpu_string("gir transfer"),
        .layout = utility->layout,
        .entryCount = entries_len,
        .entries = entries,
    };
    const WGPUBindGroup group = wgpuDeviceCreateBindGroup(frame->context->device, &info);
    if (!group) {
        gir_webgpu_fail(frame, GIR_ERROR_DRIVER);

        return;
    }

    gir_array_push(frame->arena, &frame->groups, group);
    wgpuRenderPassEncoderSetPipeline(pass, utility->pipeline);
    wgpuRenderPassEncoderSetBindGroup(pass, 0, group, 0, GIR_NULLPTR);
    wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
}

static GirWebgpuUtilityKind
gir_webgpu_clear_kind(GirFormat format) {
    if (gir_format_aspect(format) != GIR_ASPECT_COLOR) {
        return GIR_WEBGPU_UTILITY_CLEAR_DEPTH_STENCIL;
    }

    switch (gir_webgpu_number(format)) {
    case GIR_WEBGPU_NUMBER_UINT: return GIR_WEBGPU_UTILITY_CLEAR_U32;
    case GIR_WEBGPU_NUMBER_SINT: return GIR_WEBGPU_UTILITY_CLEAR_I32;
    case GIR_WEBGPU_NUMBER_FLOAT: break;
    }

    return GIR_WEBGPU_UTILITY_CLEAR_F32;
}

void
gir_webgpu_clear_area(
    GirDriverFrame *frame, GirCommandList list, const GirImageView *image, u32 level, u32 layer,
    GirRect2D area, const GirClearValue *value
) {
    const GirExtent3D extent = gir_webgpu_mip_extent(&image->image, level);
    const i64 left = GIR_MAX((i64)area.x, 0);
    const i64 top = GIR_MAX((i64)area.y, 0);
    const i64 right = GIR_MIN((i64)area.x + area.width, (i64)extent.width);
    const i64 bottom = GIR_MIN((i64)area.y + area.height, (i64)extent.height);
    if (left >= right || top >= bottom) {
        return;
    }

    const GirFormat format = gir_webgpu_view_format(image);
    const GirWebgpuUtilityKind kind = gir_webgpu_clear_kind(format);
    const GirWebgpuUtility *utility = gir_webgpu_utility(frame, kind, format, image->image.samples);
    if (!utility) {
        return;
    }

    const WGPURenderPassEncoder pass =
        gir_webgpu_begin_pass(frame, list, image, level, layer, GIR_NULLPTR);
    if (!pass) {
        return;
    }

    wgpuRenderPassEncoderSetScissorRect(
        pass,
        (u32)left,
        (u32)top,
        (u32)(right - left),
        (u32)(bottom - top)
    );
    if (kind == GIR_WEBGPU_UTILITY_CLEAR_DEPTH_STENCIL) {
        wgpuRenderPassEncoderSetStencilReference(pass, value->depth_stencil.stencil);
    }

    gir_webgpu_draw_utility(frame, utility, pass, value, GIR_NULLPTR);
    gir_webgpu_end_pass(pass);
}

// the layers of a level, or a 3D one's slices
static u32
gir_webgpu_level_layers(const GirImageView *image, u32 level) {
    return image->image.image_type == GIR_IMAGE_TYPE_3D
               ? gir_webgpu_mip_extent(&image->image, level).depth
               : gir_webgpu_view_layers(image);
}

static void
gir_webgpu_cmd_clear_image(
    GirDriverFrame *frame, GirCommandList list, const GirImageView *image,
    const GirClearValue *value
) {
    const GIR_BOOL is_3d = image->image.image_type == GIR_IMAGE_TYPE_3D;
    const u32 levels = gir_webgpu_view_levels(image);
    for (u32 i = 0; i < levels; i++) {
        const u32 level = image->range.base_level + i;
        const u32 layers = gir_webgpu_level_layers(image, level);
        for (u32 layer = 0; layer < layers; layer++) {
            const WGPURenderPassEncoder pass = gir_webgpu_begin_pass(
                frame,
                list,
                image,
                level,
                is_3d ? layer : image->range.base_layer + layer,
                value
            );
            if (!pass) {
                return;
            }

            gir_webgpu_end_pass(pass);
        }
    }
}

// false when no draw can do the blit
static GIR_BOOL
gir_webgpu_blit_kind(
    const GirWebgpuContext *context, const GirImageView *src, const GirImageView *dst,
    GirFilter filter, GirWebgpuUtilityKind *kind
) {
    const GirFormat src_format = gir_webgpu_view_format(src);
    const GirFormat dst_format = gir_webgpu_view_format(dst);
    const GIR_BOOL is_flat =
        src->image.image_type == GIR_IMAGE_TYPE_2D && dst->image.image_type == GIR_IMAGE_TYPE_2D &&
        src->image.samples <= GIR_SAMPLES_1 && dst->image.samples <= GIR_SAMPLES_1;
    const GirAspect aspect = gir_format_aspect(src_format);
    if (!is_flat || aspect != gir_format_aspect(dst_format) ||
        gir_webgpu_number(src_format) != gir_webgpu_number(dst_format)) {
        return false;
    }

    if (aspect == GIR_ASPECT_DEPTH) {
        *kind = GIR_WEBGPU_UTILITY_BLIT_DEPTH;

        return true;
    }

    if (aspect != GIR_ASPECT_COLOR) {
        return false;
    }

    switch (gir_webgpu_number(src_format)) {
    case GIR_WEBGPU_NUMBER_UINT: *kind = GIR_WEBGPU_UTILITY_BLIT_U32; return true;
    case GIR_WEBGPU_NUMBER_SINT: *kind = GIR_WEBGPU_UTILITY_BLIT_I32; return true;
    case GIR_WEBGPU_NUMBER_FLOAT: break;
    }

    const GIR_BOOL is_f32 = src_format == GIR_FORMAT_R32_FLOAT ||
                            src_format == GIR_FORMAT_RG32_FLOAT ||
                            src_format == GIR_FORMAT_RGBA32_FLOAT;
    *kind =
        filter == GIR_FILTER_LINEAR ? GIR_WEBGPU_UTILITY_BLIT_LINEAR : GIR_WEBGPU_UTILITY_BLIT_F32;

    return filter != GIR_FILTER_LINEAR || !is_f32 ||
           wgpuDeviceHasFeature(context->device, WGPUFeatureName_Float32Filterable);
}

static void
gir_webgpu_blit_layer(
    GirDriverFrame *frame, GirCommandList list, const GirImageView *src, u32 src_level,
    u32 src_layer, const GirImageView *dst, u32 dst_level, u32 dst_layer, GirWebgpuUtilityKind kind
) {
    const GirWebgpuUtility *utility =
        gir_webgpu_utility(frame, kind, gir_webgpu_view_format(dst), GIR_SAMPLES_1);
    const WGPUTexture texture = gir_webgpu_image_handle(&src->image);
    const WGPUTextureFormat format = gir_webgpu_key_format(src);
    if (!utility || !texture ||
        (wgpuTextureGetUsage(texture) & WGPUTextureUsage_TextureBinding) == 0) {
        gir_webgpu_fail(frame, GIR_ERROR_UNSUPPORTED);

        return;
    }

    const GirWebgpuViewKey key = {
        .texture = texture,
        .format = format,
        .dimension = WGPUTextureViewDimension_2D,
        .aspect = WGPUTextureAspect_All,
        .usage = format == WGPUTextureFormat_Undefined ? WGPUTextureUsage_None
                                                       : WGPUTextureUsage_TextureBinding,
        .base_level = src_level,
        .level_count = 1,
        .base_layer = src_layer,
        .layer_count = 1,
    };
    const WGPUTextureView source = gir_webgpu_view(frame, &src->image, &key);
    if (!source) {
        return;
    }

    const WGPURenderPassEncoder pass =
        gir_webgpu_begin_pass(frame, list, dst, dst_level, dst_layer, GIR_NULLPTR);
    if (!pass) {
        return;
    }

    const GirExtent3D from = gir_webgpu_mip_extent(&src->image, src_level);
    const GirExtent3D to = gir_webgpu_mip_extent(&dst->image, dst_level);
    const f32 scale[] = {
        (f32)from.width / (f32)to.width,
        (f32)from.height / (f32)to.height,
        1.0f / (f32)to.width,
        1.0f / (f32)to.height,
    };
    gir_webgpu_draw_utility(frame, utility, pass, scale, source);
    gir_webgpu_end_pass(pass);
}

static GIR_BOOL
gir_webgpu_is_same_extent(GirExtent3D a, GirExtent3D b) {
    return a.width == b.width && a.height == b.height && a.depth == b.depth;
}

// a blit that neither scales nor converts is a copy, any other is drawn
static void
gir_webgpu_cmd_blit_image(
    GirDriverFrame *frame, GirCommandList list, const GirImageView *src, const GirImageView *dst,
    GirFilter filter
) {
    const u32 levels = GIR_MIN(gir_webgpu_view_levels(src), gir_webgpu_view_levels(dst));
    const u32 layers = GIR_MIN(gir_webgpu_view_layers(src), gir_webgpu_view_layers(dst));
    const GirFormat format = gir_webgpu_view_format(src);
    const GIR_BOOL is_same_format = format == gir_webgpu_view_format(dst) &&
                                    format == src->image.format && format == dst->image.format;
    for (u32 i = 0; i < levels; i++) {
        const u32 src_level = src->range.base_level + i;
        const u32 dst_level = dst->range.base_level + i;
        const GirExtent3D from = gir_webgpu_mip_extent(&src->image, src_level);
        const GirExtent3D to = gir_webgpu_mip_extent(&dst->image, dst_level);
        if (is_same_format && gir_webgpu_is_same_extent(from, to)) {
            const GirImageCopy region = {.src_mip = i, .dst_mip = i, .layer_count = layers};
            gir_webgpu_cmd_copy_image(frame, list, src, dst, &region);
            continue;
        }

        GirWebgpuUtilityKind kind;
        if (!gir_webgpu_blit_kind(frame->context, src, dst, filter, &kind)) {
            gir_webgpu_fail(frame, GIR_ERROR_UNSUPPORTED);

            return;
        }

        for (u32 layer = 0; layer < layers; layer++) {
            gir_webgpu_blit_layer(
                frame,
                list,
                src,
                src_level,
                src->range.base_layer + layer,
                dst,
                dst_level,
                dst->range.base_layer + layer,
                kind
            );
        }
    }
}

// WebGPU resolves whole levels of floating point colors, at the end of a pass
static GIR_BOOL
gir_webgpu_is_resolvable(
    const GirImageView *src, const GirImageView *dst, const GirImageCopy *region
) {
    const GirExtent3D from =
        gir_webgpu_mip_extent(&src->image, src->range.base_level + region->src_mip);
    const GirExtent3D to =
        gir_webgpu_mip_extent(&dst->image, dst->range.base_level + region->dst_mip);
    const GirExtent3D extent = region->extent;
    const GIR_BOOL is_whole = extent.width == 0 || extent.height == 0 || extent.depth == 0 ||
                              gir_webgpu_is_same_extent(extent, from);
    const GirFormat format = gir_webgpu_view_format(src);

    return is_whole && gir_webgpu_is_same_extent(from, to) && region->src_offset.x == 0 &&
           region->src_offset.y == 0 && region->dst_offset.x == 0 && region->dst_offset.y == 0 &&
           gir_format_aspect(format) == GIR_ASPECT_COLOR &&
           gir_webgpu_number(format) == GIR_WEBGPU_NUMBER_FLOAT;
}

static void
gir_webgpu_cmd_resolve_image(
    GirDriverFrame *frame, GirCommandList list, const GirImageView *src, const GirImageView *dst,
    const GirImageCopy *region
) {
    const WGPUCommandEncoder encoder = gir_webgpu_encoder(frame, list);
    if (!encoder) {
        return;
    }

    if (!gir_webgpu_is_resolvable(src, dst, region)) {
        gir_webgpu_fail(frame, GIR_ERROR_UNSUPPORTED);

        return;
    }

    const u32 layers = gir_webgpu_region_layers(src, region->src_layer, region->layer_count);
    for (u32 i = 0; i < layers; i++) {
        u32 slice;
        const WGPUTextureView target = gir_webgpu_target_view(
            frame,
            dst,
            dst->range.base_level + region->dst_mip,
            dst->range.base_layer + region->dst_layer + i,
            &slice
        );
        WGPURenderPassColorAttachment color = {
            .resolveTarget = target,
            .loadOp = WGPULoadOp_Load,
            .storeOp = WGPUStoreOp_Store,
        };
        color.view = gir_webgpu_target_view(
            frame,
            src,
            src->range.base_level + region->src_mip,
            src->range.base_layer + region->src_layer + i,
            &color.depthSlice
        );
        if (!target || !color.view) {
            return;
        }

        const WGPURenderPassDescriptor info = {
            .label = gir_webgpu_string("gir resolve"),
            .colorAttachmentCount = 1,
            .colorAttachments = &color,
        };
        const WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(encoder, &info);
        if (!pass) {
            gir_webgpu_fail(frame, GIR_ERROR_DRIVER);

            return;
        }

        gir_webgpu_end_pass(pass);
    }
}

void
gir_webgpu_transfer_ops(GirDriver *driver) {
    driver->cmd_clear_image = gir_webgpu_cmd_clear_image;
    driver->cmd_blit_image = gir_webgpu_cmd_blit_image;
    driver->cmd_copy_buffer = gir_webgpu_cmd_copy_buffer;
    driver->cmd_fill_buffer = gir_webgpu_cmd_fill_buffer;
    driver->cmd_update_buffer = gir_webgpu_cmd_update_buffer;
    driver->cmd_copy_buffer_to_image = gir_webgpu_cmd_copy_buffer_to_image;
    driver->cmd_copy_image_to_buffer = gir_webgpu_cmd_copy_image_to_buffer;
    driver->cmd_copy_image = gir_webgpu_cmd_copy_image;
    driver->cmd_resolve_image = gir_webgpu_cmd_resolve_image;
}
