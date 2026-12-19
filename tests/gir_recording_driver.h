#ifndef GIR_RECORDING_DRIVER_H
#define GIR_RECORDING_DRIVER_H

// a GirDriver without a device that logs every call, arguments by value, one line each
// floats print as %a, handles and masks as hex, so equal logs mean equal calls

#include "gir/gir_driver.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GIR_RECORDING_FIRST_FRAME        1
#define GIR_RECORDING_FIRST_BUFFER       0x100
#define GIR_RECORDING_FIRST_IMAGE        0x200
#define GIR_RECORDING_FIRST_VIEW         0x300
#define GIR_RECORDING_FIRST_QUERY_POOL   0x400
#define GIR_RECORDING_FIRST_COMMAND_LIST 0x500
#define GIR_RECORDING_FIRST_PIPELINE     0
#define GIR_RECORDING_FIRST_IMAGE_INDEX  2
#define GIR_RECORDING_BUFFER_STRIDE      0x1000

#define GIR_RECORDING_ULL(value) ((unsigned long long)(value))

#if defined(__GNUC__) || defined(__clang__)
#define GIR_RECORDING_PRINTF(format_index, first_index)                                            \
    __attribute__((format(printf, format_index, first_index)))
#else
#define GIR_RECORDING_PRINTF(format_index, first_index)
#endif

typedef struct GirRecordingDriver GirRecordingDriver;

struct GirDriverFrame {
    GirRecordingDriver *recording;
    u64 id;
    // begun and not yet submitted or aborted
    GIR_BOOL is_open;
    GirDriverFrame *next;
};

struct GirDriverRing {
    u64 id;
};

// host memory of a host-visible buffer, one per buffer handle
typedef struct GirRecordingMemory GirRecordingMemory;
struct GirRecordingMemory {
    u64 handle;
    u8 *bytes;
    GirRecordingMemory *next;
};

// a persistent free waiting for the frames open when it was made
typedef struct GirRecordingGarbage GirRecordingGarbage;
struct GirRecordingGarbage {
    GIR_BOOL is_image;
    u64 handle;
    // frames with ids up to this were begun before the free, open of them still open
    u64 begun;
    u32 open;
    GirRecordingGarbage *next;
};

struct GirRecordingDriver {
    GirDriver driver; // pass &recording.driver to gir_execute
    u64 next_ring;
    char *log;
    usize log_len;
    usize log_cap;
    GirDriverFrame *frames;
    GirRecordingMemory *memories;
    // persistent frees not released yet, and the frames begun and not yet submitted or aborted
    // not thread-safe, unlike a real driver's device hooks
    GirRecordingGarbage *garbage;
    u32 frames_open;
    u64 next_frame;
    u64 next_buffer;
    u64 next_image;
    u64 next_view;
    u64 next_query_pool;
    u64 next_command_list;
    u64 next_pipeline;
    // the one queue's value, counting submitted frames
    u64 submitted;
    u32 acquires_len;
};

GIR_RECORDING_PRINTF(2, 0)
static void
gir_recording_vappend(GirRecordingDriver *recording, const char *format, va_list args) {
    va_list measure;
    va_copy(measure, args);
    const int needed = vsnprintf(GIR_NULLPTR, 0, format, measure);
    va_end(measure);
    if (needed < 0) {
        abort();
    }

    const usize required = recording->log_len + (usize)needed + 1;
    if (required > recording->log_cap) {
        usize cap = recording->log_cap == 0 ? 4096 : recording->log_cap;
        while (cap < required) {
            cap *= 2;
        }

        char *log = (char *)realloc(recording->log, cap);
        if (log == GIR_NULLPTR) {
            abort();
        }

        recording->log = log;
        recording->log_cap = cap;
    }

    vsnprintf(recording->log + recording->log_len, (usize)needed + 1, format, args);
    recording->log_len += (usize)needed;
}

GIR_RECORDING_PRINTF(2, 3)
static void
gir_recording_append(GirRecordingDriver *recording, const char *format, ...) {
    va_list args;
    va_start(args, format);
    gir_recording_vappend(recording, format, args);
    va_end(args);
}

#define GIR_RECORDING_ARRAY(recording, items, len, printer)                                        \
    do {                                                                                           \
        if ((items) == GIR_NULLPTR && (len) != 0) {                                                \
            gir_recording_append(recording, "(null:%u)", (u32)(len));                              \
        } else {                                                                                   \
            gir_recording_append(recording, "[");                                                  \
            for (u32 array_i = 0; array_i < (len); array_i++) {                                    \
                gir_recording_append(recording, array_i == 0 ? "" : ",");                          \
                printer(recording, &(items)[array_i]);                                             \
            }                                                                                      \
                                                                                                   \
            gir_recording_append(recording, "]");                                                  \
        }                                                                                          \
    } while (false)

static void
gir_recording_print_u64(GirRecordingDriver *recording, const u64 *value) {
    gir_recording_append(recording, "%llu", GIR_RECORDING_ULL(*value));
}

static void
gir_recording_print_format(GirRecordingDriver *recording, const GirFormat *value) {
    gir_recording_append(recording, "%u", (u32)*value);
}

static void
gir_recording_f32(GirRecordingDriver *recording, f32 value) {
    if (value != value) {
        u32 bits;
        memcpy(&bits, &value, sizeof(bits));
        gir_recording_append(recording, "nan:0x%08x", bits);
    } else {
        gir_recording_append(recording, "%a", (double)value);
    }
}

static void
gir_recording_f64(GirRecordingDriver *recording, f64 value) {
    if (value != value) {
        u64 bits;
        memcpy(&bits, &value, sizeof(bits));
        gir_recording_append(recording, "nan:0x%016llx", GIR_RECORDING_ULL(bits));
    } else {
        gir_recording_append(recording, "%a", value);
    }
}

static void
gir_recording_string(GirRecordingDriver *recording, const char *string) {
    if (string == GIR_NULLPTR) {
        gir_recording_append(recording, "(null)");
    } else {
        gir_recording_append(recording, "\"");
        for (const char *c = string; *c != '\0'; c++) {
            const u8 byte = (u8)*c;
            if (byte == '\\' || byte == '"') {
                gir_recording_append(recording, "\\%c", *c);
            } else if (byte < 0x20 || byte >= 0x7f) {
                gir_recording_append(recording, "\\x%02x", (u32)byte);
            } else {
                gir_recording_append(recording, "%c", *c);
            }
        }

        gir_recording_append(recording, "\"");
    }
}

static void
gir_recording_bytes(GirRecordingDriver *recording, const void *data, u64 size) {
    if (data == GIR_NULLPTR && size != 0) {
        gir_recording_append(recording, "(null:%llu)", GIR_RECORDING_ULL(size));
    } else {
        const u8 *bytes = (const u8 *)data;
        gir_recording_append(recording, "0x");
        for (u64 i = 0; i < size; i++) {
            gir_recording_append(recording, "%02x", (u32)bytes[i]);
        }
    }
}

static void
gir_recording_pointer(GirRecordingDriver *recording, const void *pointer) {
    gir_recording_append(recording, "0x%llx", GIR_RECORDING_ULL((uintptr_t)pointer));
}

static void
gir_recording_extent3d(GirRecordingDriver *recording, const GirExtent3D *extent) {
    gir_recording_append(recording, "(%u,%u,%u)", extent->width, extent->height, extent->depth);
}

static void
gir_recording_offset3d(GirRecordingDriver *recording, const GirOffset3D *offset) {
    gir_recording_append(recording, "(%d,%d,%d)", offset->x, offset->y, offset->z);
}

static void
gir_recording_rect2d(GirRecordingDriver *recording, const GirRect2D *rect) {
    gir_recording_append(recording, "(%d,%d,%u,%u)", rect->x, rect->y, rect->width, rect->height);
}

static void
gir_recording_subresource(GirRecordingDriver *recording, const GirSubresource *range) {
    gir_recording_append(
        recording,
        "{base_level=%u,level_count=%u,base_layer=%u,layer_count=%u}",
        range->base_level,
        range->level_count,
        range->base_layer,
        range->layer_count
    );
}

static void
gir_recording_swapchain(GirRecordingDriver *recording, const GirExternalSwapchain *swapchain) {
    gir_recording_append(
        recording,
        "{handle=0x%llx,driver_data=0x%llx}",
        GIR_RECORDING_ULL(swapchain->handle),
        GIR_RECORDING_ULL(swapchain->driver_data)
    );
}

static void
gir_recording_buffer(GirRecordingDriver *recording, const GirBuffer *buffer) {
    gir_recording_append(
        recording,
        "{handle=0x%llx,driver_data=0x%llx,offset=%llu,size=%llu}",
        GIR_RECORDING_ULL(buffer->external.handle),
        GIR_RECORDING_ULL(buffer->external.driver_data),
        GIR_RECORDING_ULL(buffer->offset),
        GIR_RECORDING_ULL(buffer->size)
    );
}

static void
gir_recording_image(GirRecordingDriver *recording, const GirImage *image) {
    gir_recording_append(
        recording,
        "{handle=0x%llx,view=0x%llx,driver_data=0x%llx,extent=",
        GIR_RECORDING_ULL(image->external.handle),
        GIR_RECORDING_ULL(image->external.view),
        GIR_RECORDING_ULL(image->external.driver_data)
    );
    gir_recording_extent3d(recording, &image->extent);
    gir_recording_append(
        recording,
        ",format=%u,samples=%u,image_type=%u,view_type=%u,usage=0x%x,base_level=%u,level_count=%u,"
        "base_layer=%u,layer_count=%u}",
        (u32)image->format,
        (u32)image->samples,
        (u32)image->image_type,
        (u32)image->view_type,
        (u32)image->usage,
        image->base_level,
        image->level_count,
        image->base_layer,
        image->layer_count
    );
}

static void
gir_recording_image_view(GirRecordingDriver *recording, const GirImageView *view) {
    gir_recording_append(recording, "{image=");
    gir_recording_image(recording, &view->image);
    gir_recording_append(recording, ",range=");
    gir_recording_subresource(recording, &view->range);
    gir_recording_append(
        recording,
        ",format=%u,view_type=%u}",
        (u32)view->format,
        (u32)view->view_type
    );
}

static void
gir_recording_clear_value(GirRecordingDriver *recording, const GirClearValue *value) {
    gir_recording_bytes(recording, value, sizeof(*value));
}

static void
gir_recording_query_pool(GirRecordingDriver *recording, const GirQueryPool *pool) {
    gir_recording_append(
        recording,
        "{handle=0x%llx,driver_data=0x%llx,type=%u,count=%u}",
        GIR_RECORDING_ULL(pool->external.handle),
        GIR_RECORDING_ULL(pool->external.driver_data),
        (u32)pool->type,
        pool->count
    );
}

static void
gir_recording_buffer_info(GirRecordingDriver *recording, const GirBufferInfo *info) {
    gir_recording_append(
        recording,
        "{size=%llu,usage=0x%x,location=%u,alignment=%llu,name=",
        GIR_RECORDING_ULL(info->size),
        (u32)info->usage,
        (u32)info->location,
        GIR_RECORDING_ULL(info->alignment)
    );
    gir_recording_string(recording, info->name);
    gir_recording_append(recording, "}");
}

static void
gir_recording_image_info(GirRecordingDriver *recording, const GirImageInfo *info) {
    gir_recording_append(recording, "{extent=");
    gir_recording_extent3d(recording, &info->extent);
    gir_recording_append(
        recording,
        ",format=%u,usage=0x%x,image_type=%u,view_type=%u,flags=0x%x,mip_levels=%u,"
        "array_layers=%u,samples=%u,location=%u,view_formats=",
        (u32)info->format,
        (u32)info->usage,
        (u32)info->image_type,
        (u32)info->view_type,
        (u32)info->flags,
        info->mip_levels,
        info->array_layers,
        (u32)info->samples,
        (u32)info->location
    );
    GIR_RECORDING_ARRAY(
        recording,
        info->view_formats,
        info->view_formats_len,
        gir_recording_print_format
    );
    gir_recording_append(recording, ",is_concurrent=%u,name=", (u32)(info->is_concurrent != 0));
    gir_recording_string(recording, info->name);
    gir_recording_append(recording, "}");
}

static void
gir_recording_barrier(GirRecordingDriver *recording, const GirDriverBarrier *barrier) {
    gir_recording_append(recording, "{target=%u,buffer=", (u32)barrier->target);
    gir_recording_buffer(recording, &barrier->buffer);
    gir_recording_append(recording, ",image=");
    gir_recording_image_view(recording, &barrier->image);
    gir_recording_append(
        recording,
        ",src_access=0x%llx,dst_access=0x%llx,is_discard=%u,src_owner=0x%x,dst_owner=0x%x}",
        GIR_RECORDING_ULL(barrier->src_access),
        GIR_RECORDING_ULL(barrier->dst_access),
        (u32)(barrier->is_discard != 0),
        (u32)barrier->src_owner,
        (u32)barrier->dst_owner
    );
}

static void
gir_recording_attachment(GirRecordingDriver *recording, const GirRenderingAttachment *attachment) {
    gir_recording_append(recording, "{image=");
    gir_recording_image_view(recording, &attachment->image);
    gir_recording_append(
        recording,
        ",access=0x%llx,load_op=%u,clear=",
        GIR_RECORDING_ULL(attachment->access),
        (u32)attachment->load_op
    );
    gir_recording_clear_value(recording, &attachment->clear);
    gir_recording_append(recording, "}");
}

static void
gir_recording_rendering_info(GirRecordingDriver *recording, const GirRenderingInfo *info) {
    gir_recording_append(recording, "{area=");
    gir_recording_rect2d(recording, &info->area);
    gir_recording_append(
        recording,
        ",layer_count=%u,view_mask=0x%x,colors=",
        info->layer_count,
        info->view_mask
    );
    GIR_RECORDING_ARRAY(recording, info->colors, info->colors_len, gir_recording_attachment);
    gir_recording_append(recording, ",has_depth=%u,depth=", (u32)(info->has_depth != 0));
    gir_recording_attachment(recording, &info->depth);
    gir_recording_append(recording, "}");
}

static void
gir_recording_spec_entry(GirRecordingDriver *recording, const GirSpecEntry *entry) {
    gir_recording_append(recording, "{id=%u,kind=%u,value=", entry->id, (u32)entry->value.kind);
    switch (entry->value.kind) {
    case GIR_SPEC_VALUE_BOOL:
        gir_recording_append(recording, "%u", (u32)(entry->value.as_bool != 0));
        break;
    case GIR_SPEC_VALUE_U32: gir_recording_append(recording, "%u", entry->value.as_u32); break;
    case GIR_SPEC_VALUE_I32: gir_recording_append(recording, "%d", entry->value.as_i32); break;
    case GIR_SPEC_VALUE_F32: gir_recording_f32(recording, entry->value.as_f32); break;
    case GIR_SPEC_VALUE_F64: gir_recording_f64(recording, entry->value.as_f64); break;
    default: gir_recording_bytes(recording, &entry->value, sizeof(entry->value)); break;
    }

    gir_recording_append(recording, "}");
}

static void
gir_recording_viewport(GirRecordingDriver *recording, const GirResolvedViewport *viewport) {
    gir_recording_append(recording, "{x=");
    gir_recording_f32(recording, viewport->x);
    gir_recording_append(recording, ",y=");
    gir_recording_f32(recording, viewport->y);
    gir_recording_append(recording, ",width=");
    gir_recording_f32(recording, viewport->width);
    gir_recording_append(recording, ",height=");
    gir_recording_f32(recording, viewport->height);
    gir_recording_append(recording, ",min_depth=");
    gir_recording_f32(recording, viewport->min_depth);
    gir_recording_append(recording, ",max_depth=");
    gir_recording_f32(recording, viewport->max_depth);
    gir_recording_append(recording, "}");
}

static void
gir_recording_stencil_face(GirRecordingDriver *recording, const GirStencilFaceState *face) {
    gir_recording_append(
        recording,
        "{fail_op=%u,pass_op=%u,depth_fail_op=%u,compare_op=%u,compare_mask=0x%x,write_mask=0x%x,"
        "reference=%u}",
        (u32)face->fail_op,
        (u32)face->pass_op,
        (u32)face->depth_fail_op,
        (u32)face->compare_op,
        face->compare_mask,
        face->write_mask,
        face->reference
    );
}

static void
gir_recording_rasterization(GirRecordingDriver *recording, const GirRasterizationState *state) {
    gir_recording_append(
        recording,
        "{polygon_mode=%u,cull_mode=0x%x,front_face=%u,line_width=",
        (u32)state->polygon_mode,
        (u32)state->cull_mode,
        (u32)state->front_face
    );
    gir_recording_f32(recording, state->line_width);
    gir_recording_append(
        recording,
        ",is_depth_clamp_enabled=%u,is_rasterizer_discard_enabled=%u,"
        "is_depth_bias_enabled=%u,depth_bias_constant=",
        (u32)(state->is_depth_clamp_enabled != 0),
        (u32)(state->is_rasterizer_discard_enabled != 0),
        (u32)(state->is_depth_bias_enabled != 0)
    );
    gir_recording_f32(recording, state->depth_bias_constant);
    gir_recording_append(recording, ",depth_bias_clamp=");
    gir_recording_f32(recording, state->depth_bias_clamp);
    gir_recording_append(recording, ",depth_bias_slope=");
    gir_recording_f32(recording, state->depth_bias_slope);
    gir_recording_append(recording, ",is_conservative=%u}", (u32)(state->is_conservative != 0));
}

static void
gir_recording_color_blend(GirRecordingDriver *recording, const GirColorBlendState *state) {
    gir_recording_append(
        recording,
        "{is_blend_enabled=%u,src_color_factor=%u,dst_color_factor=%u,color_op=%u,"
        "src_alpha_factor=%u,dst_alpha_factor=%u,alpha_op=%u,write_mask=0x%x}",
        (u32)(state->is_blend_enabled != 0),
        (u32)state->src_color_factor,
        (u32)state->dst_color_factor,
        (u32)state->color_op,
        (u32)state->src_alpha_factor,
        (u32)state->dst_alpha_factor,
        (u32)state->alpha_op,
        (u32)state->write_mask
    );
}

static void
gir_recording_graphics_state(GirRecordingDriver *recording, const GirGraphicsPipelineState *state) {
    gir_recording_append(recording, "{pipeline=%u,color_formats=", state->pipeline);
    GIR_RECORDING_ARRAY(
        recording,
        state->color_formats,
        state->color_formats_len,
        gir_recording_print_format
    );
    gir_recording_append(
        recording,
        ",depth_format=%u,stencil_format=%u,samples=%u,view_mask=0x%x,topology=%u,"
        "patch_control_points=%u,rasterization=",
        (u32)state->depth_format,
        (u32)state->stencil_format,
        (u32)state->samples,
        state->view_mask,
        (u32)state->topology,
        state->patch_control_points
    );
    gir_recording_rasterization(recording, &state->rasterization);
    gir_recording_append(recording, ",blend=");
    GIR_RECORDING_ARRAY(recording, state->blend, state->blend_len, gir_recording_color_blend);
    gir_recording_append(
        recording,
        ",depth={is_test_enabled=%u,is_write_enabled=%u,compare_op=%u}",
        (u32)(state->depth.is_test_enabled != 0),
        (u32)(state->depth.is_write_enabled != 0),
        (u32)state->depth.compare_op
    );
    gir_recording_append(
        recording,
        ",stencil={is_test_enabled=%u,front=",
        (u32)(state->stencil.is_test_enabled != 0)
    );
    gir_recording_stencil_face(recording, &state->stencil.front);
    gir_recording_append(recording, ",back=");
    gir_recording_stencil_face(recording, &state->stencil.back);
    gir_recording_append(recording, "},viewport_count=%u,viewports=", state->viewport_count);
    GIR_RECORDING_ARRAY(recording, state->viewports, state->viewports_len, gir_recording_viewport);
    gir_recording_append(recording, ",scissors=");
    GIR_RECORDING_ARRAY(recording, state->scissors, state->scissors_len, gir_recording_rect2d);
    gir_recording_append(recording, ",dynamic=0x%x,specialization=", (u32)state->dynamic);
    GIR_RECORDING_ARRAY(
        recording,
        state->specialization,
        state->specialization_len,
        gir_recording_spec_entry
    );
    gir_recording_append(recording, "}");
}

static void
gir_recording_descriptor(GirRecordingDriver *recording, const GirDriverDescriptor *descriptor) {
    gir_recording_append(
        recording,
        "{set=%u,binding=%u,type=%u,access=0x%llx,image=",
        descriptor->set,
        descriptor->binding,
        (u32)descriptor->type,
        GIR_RECORDING_ULL(descriptor->access)
    );
    gir_recording_image_view(recording, &descriptor->image);
    gir_recording_append(recording, ",buffer=");
    gir_recording_buffer(recording, &descriptor->buffer);
    gir_recording_append(
        recording,
        ",offset=%llu,range=%llu,sampler=0x%llx,buffer_view=0x%llx,acceleration_structure=0x%llx}",
        GIR_RECORDING_ULL(descriptor->offset),
        GIR_RECORDING_ULL(descriptor->range),
        GIR_RECORDING_ULL(descriptor->sampler.handle),
        GIR_RECORDING_ULL(descriptor->buffer_view.handle),
        GIR_RECORDING_ULL(descriptor->acceleration_structure.handle)
    );
}

static void
gir_recording_indirect_draw(GirRecordingDriver *recording, const GirIndirectDraw *draw) {
    gir_recording_append(recording, "{buffer=");
    gir_recording_buffer(recording, &draw->buffer);
    gir_recording_append(
        recording,
        ",offset=%llu,stride=%u,has_count_buffer=%u,count=%u,count_buffer=",
        GIR_RECORDING_ULL(draw->offset),
        draw->stride,
        (u32)(draw->has_count_buffer != 0),
        draw->count
    );
    gir_recording_buffer(recording, &draw->count_buffer);
    gir_recording_append(
        recording,
        ",count_offset=%llu,max_count=%u}",
        GIR_RECORDING_ULL(draw->count_offset),
        draw->max_count
    );
}

static void
gir_recording_buffer_copy(GirRecordingDriver *recording, const GirBufferCopy *region) {
    gir_recording_append(
        recording,
        "{src_offset=%llu,dst_offset=%llu,size=%llu}",
        GIR_RECORDING_ULL(region->src_offset),
        GIR_RECORDING_ULL(region->dst_offset),
        GIR_RECORDING_ULL(region->size)
    );
}

static void
gir_recording_buffer_image_copy(GirRecordingDriver *recording, const GirBufferImageCopy *region) {
    gir_recording_append(
        recording,
        "{buffer_offset=%llu,buffer_row_length=%u,buffer_image_height=%u,image_offset=",
        GIR_RECORDING_ULL(region->buffer_offset),
        region->buffer_row_length,
        region->buffer_image_height
    );
    gir_recording_offset3d(recording, &region->image_offset);
    gir_recording_append(recording, ",image_extent=");
    gir_recording_extent3d(recording, &region->image_extent);
    gir_recording_append(
        recording,
        ",mip_level=%u,base_layer=%u,layer_count=%u,aspect=0x%x}",
        region->mip_level,
        region->base_layer,
        region->layer_count,
        (u32)region->aspect
    );
}

static void
gir_recording_image_copy(GirRecordingDriver *recording, const GirImageCopy *region) {
    gir_recording_append(
        recording,
        "{src_mip=%u,dst_mip=%u,src_layer=%u,dst_layer=%u,layer_count=%u,src_offset=",
        region->src_mip,
        region->dst_mip,
        region->src_layer,
        region->dst_layer,
        region->layer_count
    );
    gir_recording_offset3d(recording, &region->src_offset);
    gir_recording_append(recording, ",dst_offset=");
    gir_recording_offset3d(recording, &region->dst_offset);
    gir_recording_append(recording, ",extent=");
    gir_recording_extent3d(recording, &region->extent);
    gir_recording_append(recording, "}");
}

static void
gir_recording_submit_wait(GirRecordingDriver *recording, const GirSubmitWait *wait) {
    gir_recording_append(
        recording,
        "{submit=%u,access=0x%llx}",
        wait->submit,
        GIR_RECORDING_ULL(wait->access)
    );
}

static void
gir_recording_acquire_wait(GirRecordingDriver *recording, const GirAcquireWait *wait) {
    gir_recording_append(
        recording,
        "{acquire=%u,access=0x%llx}",
        wait->acquire,
        GIR_RECORDING_ULL(wait->access)
    );
}

static void
gir_recording_present(GirRecordingDriver *recording, const GirPresent *present) {
    gir_recording_append(recording, "{swapchain=");
    gir_recording_swapchain(recording, &present->swapchain);
    gir_recording_append(recording, ",image_index=%u}", present->image_index);
}

static void
gir_recording_submit(GirRecordingDriver *recording, const GirSubmit *submit) {
    gir_recording_append(recording, "{domain=0x%x,command_lists=", (u32)submit->domain);
    GIR_RECORDING_ARRAY(
        recording,
        submit->command_lists,
        submit->command_lists_len,
        gir_recording_print_u64
    );
    gir_recording_append(recording, ",waits=");
    GIR_RECORDING_ARRAY(recording, submit->waits, submit->waits_len, gir_recording_submit_wait);
    gir_recording_append(recording, ",acquire_waits=");
    GIR_RECORDING_ARRAY(
        recording,
        submit->acquire_waits,
        submit->acquire_waits_len,
        gir_recording_acquire_wait
    );
    gir_recording_append(recording, ",presents=");
    GIR_RECORDING_ARRAY(recording, submit->presents, submit->presents_len, gir_recording_present);
    gir_recording_append(recording, "}");
}

static void
gir_recording_patch(GirRecordingDriver *recording, const GirAccelerationStructurePatch *patch) {
    gir_recording_append(
        recording,
        "{geometry_index=%u,kind=%u,address=0x%llx}",
        patch->geometry_index,
        (u32)patch->kind,
        GIR_RECORDING_ULL(patch->address)
    );
}

static void
gir_recording_descriptor_binding(
    GirRecordingDriver *recording, const GirDescriptorBinding *binding
) {
    gir_recording_append(
        recording,
        "{set=%u,binding=%u,type=%u,count=%u,is_variable_count=%u,stages=0x%x,usage=%u,"
        "access=0x%llx}",
        binding->set,
        binding->binding,
        (u32)binding->type,
        binding->count,
        (u32)(binding->is_variable_count != 0),
        (u32)binding->stages,
        (u32)binding->usage,
        GIR_RECORDING_ULL(binding->access)
    );
}

static void
gir_recording_vertex_binding(GirRecordingDriver *recording, const GirVertexBinding *binding) {
    gir_recording_append(
        recording,
        "{binding=%u,stride=%u,is_per_instance=%u}",
        binding->binding,
        binding->stride,
        (u32)(binding->is_per_instance != 0)
    );
}

static void
gir_recording_vertex_attribute(GirRecordingDriver *recording, const GirVertexAttribute *attribute) {
    gir_recording_append(
        recording,
        "{location=%u,binding=%u,format=%u,offset=%u}",
        attribute->location,
        attribute->binding,
        (u32)attribute->format,
        attribute->offset
    );
}

static void
gir_recording_vertex_input(GirRecordingDriver *recording, const GirVertexInput *input) {
    gir_recording_append(recording, "{location=%u,format=%u}", input->location, (u32)input->format);
}

static void
gir_recording_reflection(GirRecordingDriver *recording, const GirShaderReflection *reflection) {
    gir_recording_append(recording, "{bindings=");
    GIR_RECORDING_ARRAY(
        recording,
        reflection->bindings,
        reflection->bindings_len,
        gir_recording_descriptor_binding
    );
    gir_recording_append(
        recording,
        ",push_constant_offset=%u,push_constant_size=%u,vertex_inputs=",
        reflection->push_constant_offset,
        reflection->push_constant_size
    );
    GIR_RECORDING_ARRAY(
        recording,
        reflection->vertex_inputs,
        reflection->vertex_inputs_len,
        gir_recording_vertex_input
    );
    gir_recording_append(
        recording,
        ",local_size=(%u,%u,%u),local_size_spec_mask=0x%x,local_size_spec_ids=(%u,%u,%u)}",
        reflection->local_size[0],
        reflection->local_size[1],
        reflection->local_size[2],
        reflection->local_size_spec_mask,
        reflection->local_size_spec_ids[0],
        reflection->local_size_spec_ids[1],
        reflection->local_size_spec_ids[2]
    );
}

static void
gir_recording_shader(GirRecordingDriver *recording, const GirShaderInfo *shader) {
    gir_recording_append(
        recording,
        "{stage=0x%x,code_size=%llu,code=",
        (u32)shader->stage,
        GIR_RECORDING_ULL(shader->code_size)
    );
    gir_recording_bytes(recording, shader->code, shader->code_size);
    gir_recording_append(recording, ",entry_point=");
    gir_recording_string(recording, shader->entry_point);
    gir_recording_append(recording, ",reflection=");
    gir_recording_reflection(recording, &shader->reflection);
    gir_recording_append(recording, "}");
}

static void
gir_recording_shader_group(GirRecordingDriver *recording, const GirShaderGroup *group) {
    gir_recording_append(
        recording,
        "{type=%u,general=%u,closest_hit=%u,any_hit=%u,intersection=%u}",
        (u32)group->type,
        group->general,
        group->closest_hit,
        group->any_hit,
        group->intersection
    );
}

static void
gir_recording_pipeline_info(GirRecordingDriver *recording, const GirPipelineInfo *info) {
    gir_recording_append(recording, "{name=");
    gir_recording_string(recording, info->name);
    gir_recording_append(recording, ",shaders=");
    GIR_RECORDING_ARRAY(recording, info->shaders, info->shaders_len, gir_recording_shader);
    gir_recording_append(recording, ",vertex_bindings=");
    GIR_RECORDING_ARRAY(
        recording,
        info->vertex_bindings,
        info->vertex_bindings_len,
        gir_recording_vertex_binding
    );
    gir_recording_append(recording, ",vertex_attributes=");
    GIR_RECORDING_ARRAY(
        recording,
        info->vertex_attributes,
        info->vertex_attributes_len,
        gir_recording_vertex_attribute
    );
    gir_recording_append(
        recording,
        ",has_bindless_set=%u,bindless_set=%u,bindless={layout=0x%llx,handle=0x%llx},groups=",
        (u32)(info->has_bindless_set != 0),
        info->bindless_set,
        GIR_RECORDING_ULL(info->bindless.layout),
        GIR_RECORDING_ULL(info->bindless.handle)
    );
    GIR_RECORDING_ARRAY(recording, info->groups, info->groups_len, gir_recording_shader_group);
    gir_recording_append(recording, ",max_recursion_depth=%u}", info->max_recursion_depth);
}

static GirResult
gir_recording_create_pipeline(void *user, const GirPipelineInfo *info, GirPipelineId *pipeline) {
    GirRecordingDriver *recording = (GirRecordingDriver *)user;
    *pipeline = (GirPipelineId)recording->next_pipeline++;
    gir_recording_append(recording, "create_pipeline info=");
    gir_recording_pipeline_info(recording, info);
    gir_recording_append(recording, " out_pipeline=%u\n", *pipeline);

    return GIR_SUCCESS;
}

static void
gir_recording_destroy_pipeline(void *user, GirPipelineId pipeline) {
    GirRecordingDriver *recording = (GirRecordingDriver *)user;
    gir_recording_append(recording, "destroy_pipeline pipeline=%u\n", pipeline);
}

static GirResult
gir_recording_create_ring(void *user, GirDriverRing **ring) {
    GirRecordingDriver *recording = (GirRecordingDriver *)user;
    GirDriverRing *created = (GirDriverRing *)calloc(1, sizeof(GirDriverRing));
    if (created == GIR_NULLPTR) {
        abort();
    }

    created->id = ++recording->next_ring;
    *ring = created;
    gir_recording_append(recording, "create_ring out_ring=%llu\n", GIR_RECORDING_ULL(created->id));

    return GIR_SUCCESS;
}

static void
gir_recording_destroy_ring(void *user, GirDriverRing *ring) {
    gir_recording_append(
        (GirRecordingDriver *)user,
        "destroy_ring ring=%llu\n",
        GIR_RECORDING_ULL(ring->id)
    );
    free(ring);
}

// the host memory of a handle, made zeroed on first use with at least size bytes
static u8 *
gir_recording_host_memory(GirRecordingDriver *recording, u64 handle, u64 size) {
    for (GirRecordingMemory *memory = recording->memories; memory != GIR_NULLPTR;
         memory = memory->next) {
        if (memory->handle == handle) {
            return memory->bytes;
        }
    }

    GirRecordingMemory *memory = (GirRecordingMemory *)calloc(1, sizeof(GirRecordingMemory));
    u8 *bytes = (u8 *)calloc(1, (usize)(size + 1));
    if (memory == GIR_NULLPTR || bytes == GIR_NULLPTR) {
        abort();
    }

    memory->handle = handle;
    memory->bytes = bytes;
    memory->next = recording->memories;
    recording->memories = memory;

    return bytes;
}

static void
gir_recording_free_host_memory(GirRecordingDriver *recording, u64 handle) {
    GirRecordingMemory **link = &recording->memories;
    while (*link != GIR_NULLPTR) {
        GirRecordingMemory *memory = *link;
        if (memory->handle == handle) {
            *link = memory->next;
            free(memory->bytes);
            free(memory);

            return;
        }

        link = &memory->next;
    }
}

static GIR_BOOL
gir_recording_is_host_visible(GirMemoryLocation location) {
    return location == GIR_MEMORY_LOCATION_CPU_TO_GPU || location == GIR_MEMORY_LOCATION_GPU_TO_CPU;
}

// releases the persistent frees no open frame may use, as nothing runs on a device here
static void
gir_recording_release(GirRecordingDriver *recording) {
    GirRecordingGarbage **link = &recording->garbage;
    while (*link != GIR_NULLPTR) {
        GirRecordingGarbage *garbage = *link;
        if (garbage->open != 0) {
            link = &garbage->next;
            continue;
        }

        *link = garbage->next;
        gir_recording_append(
            recording,
            "release_%s handle=0x%llx\n",
            garbage->is_image ? "image" : "buffer",
            GIR_RECORDING_ULL(garbage->handle)
        );
        gir_recording_free_host_memory(recording, garbage->handle);
        free(garbage);
    }
}

// the frees made while the frame was open stop waiting for it
static void
gir_recording_close_frame(GirDriverFrame *frame) {
    GirRecordingDriver *recording = frame->recording;
    if (!frame->is_open) {
        return;
    }

    frame->is_open = false;
    recording->frames_open--;
    for (GirRecordingGarbage *garbage = recording->garbage; garbage != GIR_NULLPTR;
         garbage = garbage->next) {
        if (frame->id <= garbage->begun) {
            garbage->open--;
        }
    }
}

static void
gir_recording_defer(GirRecordingDriver *recording, GIR_BOOL is_image, u64 handle) {
    GirRecordingGarbage *garbage = (GirRecordingGarbage *)calloc(1, sizeof(GirRecordingGarbage));
    if (garbage == GIR_NULLPTR) {
        abort();
    }

    garbage->is_image = is_image;
    garbage->handle = handle;
    garbage->begun = recording->next_frame - 1;
    garbage->open = recording->frames_open;
    garbage->next = recording->garbage;
    recording->garbage = garbage;
}

static GirResult
gir_recording_create_persistent_buffer(void *user, const GirBufferInfo *info, GirBuffer *buffer) {
    GirRecordingDriver *recording = (GirRecordingDriver *)user;
    *buffer = (GirBuffer){.external = {.handle = recording->next_buffer++}, .size = info->size};
    if (gir_recording_is_host_visible(info->location)) {
        buffer->mapped = gir_recording_host_memory(recording, buffer->external.handle, info->size);
    }

    gir_recording_append(recording, "create_persistent_buffer info=");
    gir_recording_buffer_info(recording, info);
    gir_recording_append(
        recording,
        " out_handle=0x%llx\n",
        GIR_RECORDING_ULL(buffer->external.handle)
    );

    return GIR_SUCCESS;
}

static void
gir_recording_destroy_persistent_buffer(void *user, const GirBuffer *buffer) {
    GirRecordingDriver *recording = (GirRecordingDriver *)user;
    gir_recording_append(recording, "destroy_persistent_buffer buffer=");
    gir_recording_buffer(recording, buffer);
    gir_recording_append(recording, "\n");
    gir_recording_defer(recording, false, buffer->external.handle);
}

static GirResult
gir_recording_create_persistent_image(void *user, const GirImageInfo *info, GirImage *image) {
    GirRecordingDriver *recording = (GirRecordingDriver *)user;
    *image = (GirImage){
        .external = {.handle = recording->next_image++, .view = recording->next_view++},
        .extent = info->extent,
        .format = info->format,
        .samples = info->samples,
        .image_type = info->image_type,
        .view_type = info->view_type,
        .usage = info->usage,
        .level_count = info->mip_levels > 1 ? info->mip_levels : 1,
        .layer_count = info->array_layers > 1 ? info->array_layers : 1,
        .is_concurrent = info->is_concurrent,
    };
    gir_recording_append(recording, "create_persistent_image info=");
    gir_recording_image_info(recording, info);
    gir_recording_append(
        recording,
        " out_handle=0x%llx out_view=0x%llx\n",
        GIR_RECORDING_ULL(image->external.handle),
        GIR_RECORDING_ULL(image->external.view)
    );

    return GIR_SUCCESS;
}

static void
gir_recording_destroy_persistent_image(void *user, const GirImage *image) {
    GirRecordingDriver *recording = (GirRecordingDriver *)user;
    gir_recording_append(recording, "destroy_persistent_image image=");
    gir_recording_image(recording, image);
    gir_recording_append(recording, "\n");
    gir_recording_defer(recording, true, image->external.handle);
}

static GirResult
gir_recording_begin_frame(void *user, GirDriverRing *ring, GirDriverFrame **frame) {
    GirRecordingDriver *recording = (GirRecordingDriver *)user;
    GirDriverFrame *created = (GirDriverFrame *)calloc(1, sizeof(GirDriverFrame));
    if (created == GIR_NULLPTR) {
        abort();
    }

    created->recording = recording;
    created->id = recording->next_frame++;
    created->is_open = true;
    created->next = recording->frames;
    recording->frames = created;
    recording->frames_open++;
    *frame = created;
    if (ring == GIR_NULLPTR) {
        gir_recording_append(
            recording,
            "begin_frame out_frame=%llu\n",
            GIR_RECORDING_ULL(created->id)
        );
    } else {
        gir_recording_append(
            recording,
            "begin_frame ring=%llu out_frame=%llu\n",
            GIR_RECORDING_ULL(ring->id),
            GIR_RECORDING_ULL(created->id)
        );
    }

    gir_recording_release(recording);

    return GIR_SUCCESS;
}

static void
gir_recording_sync_point(GirRecordingDriver *recording, const GirSyncPoint *point) {
    gir_recording_append(recording, "{%u,%llu}", point->queue, GIR_RECORDING_ULL(point->value));
}

// every domain runs on queue 0, whose value counts the submitted frames
static GirResult
gir_recording_submit_frame(
    GirDriverFrame *frame, const GirSubmit *submits, u32 submits_len, const GirSyncPoint *waits,
    u32 waits_len, GirSyncPoint *sync_point
) {
    GirRecordingDriver *recording = frame->recording;
    *sync_point = (GirSyncPoint){.queue = 0, .value = ++recording->submitted};
    gir_recording_append(
        recording,
        "submit_frame frame=%llu submits=",
        GIR_RECORDING_ULL(frame->id)
    );
    GIR_RECORDING_ARRAY(recording, submits, submits_len, gir_recording_submit);
    if (waits_len != 0) {
        gir_recording_append(recording, " waits=");
        GIR_RECORDING_ARRAY(recording, waits, waits_len, gir_recording_sync_point);
    }

    gir_recording_append(recording, "\n");
    gir_recording_close_frame(frame);
    gir_recording_release(recording);

    return GIR_SUCCESS;
}

static void
gir_recording_abort_frame(GirDriverFrame *frame) {
    gir_recording_append(frame->recording, "abort_frame frame=%llu\n", GIR_RECORDING_ULL(frame->id));
    gir_recording_close_frame(frame);
}

static GirResult
gir_recording_wait(void *user, GirSyncPoint sync_point, u64 timeout_ns) {
    gir_recording_append(
        (GirRecordingDriver *)user,
        "wait queue=%u value=%llu timeout_ns=%llu\n",
        sync_point.queue,
        GIR_RECORDING_ULL(sync_point.value),
        GIR_RECORDING_ULL(timeout_ns)
    );

    return GIR_SUCCESS;
}

static GirSyncPoint
gir_recording_last_sync_point(void *user, GirDomainFlag domain) {
    (void)domain;
    const GirRecordingDriver *recording = (const GirRecordingDriver *)user;

    return (GirSyncPoint){.queue = 0, .value = recording->submitted};
}

static GirResult
gir_recording_create_buffer(GirDriverFrame *frame, const GirBufferInfo *info, GirBuffer *buffer) {
    GirRecordingDriver *recording = frame->recording;
    buffer->external.handle = recording->next_buffer++;
    buffer->mapped = GIR_NULLPTR;
    if (gir_recording_is_host_visible(info->location)) {
        const u64 size = buffer->offset + info->size;
        buffer->mapped = gir_recording_host_memory(recording, buffer->external.handle, size);
    }

    gir_recording_append(recording, "create_buffer frame=%llu info=", GIR_RECORDING_ULL(frame->id));
    gir_recording_buffer_info(recording, info);
    gir_recording_append(
        recording,
        " out_handle=0x%llx\n",
        GIR_RECORDING_ULL(buffer->external.handle)
    );

    return GIR_SUCCESS;
}

static GirResult
gir_recording_create_image(GirDriverFrame *frame, const GirImageInfo *info, GirImage *image) {
    GirRecordingDriver *recording = frame->recording;
    image->external.handle = recording->next_image++;
    image->external.view = recording->next_view++;
    gir_recording_append(recording, "create_image frame=%llu info=", GIR_RECORDING_ULL(frame->id));
    gir_recording_image_info(recording, info);
    gir_recording_append(
        recording,
        " out_handle=0x%llx out_view=0x%llx\n",
        GIR_RECORDING_ULL(image->external.handle),
        GIR_RECORDING_ULL(image->external.view)
    );

    return GIR_SUCCESS;
}

static GirResult
gir_recording_acquire_next_image(
    GirDriverFrame *frame, const GirExternalSwapchain *swapchain, u32 *image_index
) {
    GirRecordingDriver *recording = frame->recording;
    *image_index = GIR_RECORDING_FIRST_IMAGE_INDEX + recording->acquires_len++;
    gir_recording_append(
        recording,
        "acquire_next_image frame=%llu swapchain=",
        GIR_RECORDING_ULL(frame->id)
    );
    gir_recording_swapchain(recording, swapchain);
    gir_recording_append(recording, " out_image_index=%u\n", *image_index);

    return GIR_SUCCESS;
}

static GirResult
gir_recording_swapchain_image(
    GirDriverFrame *frame, const GirExternalSwapchain *swapchain, u32 image_index, GirImage *image
) {
    GirRecordingDriver *recording = frame->recording;
    const u64 handle = swapchain->handle * 100 + image_index;
    *image = (GirImage){
        .external = {.handle = handle, .view = handle + GIR_RECORDING_FIRST_VIEW},
        .extent = {64, 32, 1},
        .format = GIR_FORMAT_BGRA8_UNORM,
        .samples = GIR_SAMPLES_1,
        .image_type = GIR_IMAGE_TYPE_2D,
        .view_type = GIR_IMAGE_VIEW_TYPE_2D,
        .usage = GIR_IMAGE_USAGE_COLOR_ATTACHMENT | GIR_IMAGE_USAGE_TRANSFER_DST,
        .level_count = 1,
        .layer_count = 1,
    };
    gir_recording_append(
        recording,
        "swapchain_image frame=%llu swapchain=",
        GIR_RECORDING_ULL(frame->id)
    );
    gir_recording_swapchain(recording, swapchain);
    gir_recording_append(recording, " image_index=%u out_image=", image_index);
    gir_recording_image(recording, image);
    gir_recording_append(recording, "\n");

    return GIR_SUCCESS;
}

static GirResult
gir_recording_create_query_pool(
    GirDriverFrame *frame, GirQueryType type, u32 count, GirQueryPool *pool
) {
    GirRecordingDriver *recording = frame->recording;
    pool->external.handle = recording->next_query_pool++;
    pool->type = type;
    pool->count = count;
    gir_recording_append(
        recording,
        "create_query_pool frame=%llu type=%u count=%u out_pool=",
        GIR_RECORDING_ULL(frame->id),
        (u32)type,
        count
    );
    gir_recording_query_pool(recording, pool);
    gir_recording_append(recording, "\n");

    return GIR_SUCCESS;
}

static GirResult
gir_recording_begin_commands(GirDriverFrame *frame, GirDomainFlag domain, GirCommandList *list) {
    GirRecordingDriver *recording = frame->recording;
    *list = recording->next_command_list++;
    gir_recording_append(
        recording,
        "begin_commands frame=%llu domain=0x%x out_list=%llu\n",
        GIR_RECORDING_ULL(frame->id),
        (u32)domain,
        GIR_RECORDING_ULL(*list)
    );

    return GIR_SUCCESS;
}

static void
gir_recording_cmd_barriers(
    GirDriverFrame *frame, GirCommandList list, const GirDriverBarrier *barriers, u32 barriers_len
) {
    GirRecordingDriver *recording = frame->recording;
    gir_recording_append(
        recording,
        "cmd_barriers frame=%llu list=%llu barriers=",
        GIR_RECORDING_ULL(frame->id),
        GIR_RECORDING_ULL(list)
    );
    GIR_RECORDING_ARRAY(recording, barriers, barriers_len, gir_recording_barrier);
    gir_recording_append(recording, "\n");
}

static void
gir_recording_cmd_clear_image(
    GirDriverFrame *frame, GirCommandList list, const GirImageView *image,
    const GirClearValue *value
) {
    GirRecordingDriver *recording = frame->recording;
    gir_recording_append(
        recording,
        "cmd_clear_image frame=%llu list=%llu image=",
        GIR_RECORDING_ULL(frame->id),
        GIR_RECORDING_ULL(list)
    );
    gir_recording_image_view(recording, image);
    gir_recording_append(recording, " value=");
    gir_recording_clear_value(recording, value);
    gir_recording_append(recording, "\n");
}

static void
gir_recording_cmd_blit_image(
    GirDriverFrame *frame, GirCommandList list, const GirImageView *src, const GirImageView *dst,
    GirFilter filter
) {
    GirRecordingDriver *recording = frame->recording;
    gir_recording_append(
        recording,
        "cmd_blit_image frame=%llu list=%llu src=",
        GIR_RECORDING_ULL(frame->id),
        GIR_RECORDING_ULL(list)
    );
    gir_recording_image_view(recording, src);
    gir_recording_append(recording, " dst=");
    gir_recording_image_view(recording, dst);
    gir_recording_append(recording, " filter=%u\n", (u32)filter);
}

static void
gir_recording_cmd_copy_buffer(
    GirDriverFrame *frame, GirCommandList list, const GirBuffer *src, const GirBuffer *dst,
    const GirBufferCopy *region
) {
    GirRecordingDriver *recording = frame->recording;
    gir_recording_append(
        recording,
        "cmd_copy_buffer frame=%llu list=%llu src=",
        GIR_RECORDING_ULL(frame->id),
        GIR_RECORDING_ULL(list)
    );
    gir_recording_buffer(recording, src);
    gir_recording_append(recording, " dst=");
    gir_recording_buffer(recording, dst);
    gir_recording_append(recording, " region=");
    gir_recording_buffer_copy(recording, region);
    gir_recording_append(recording, "\n");
}

static void
gir_recording_cmd_fill_buffer(
    GirDriverFrame *frame, GirCommandList list, const GirBuffer *buffer, u64 offset, u64 size,
    u32 data
) {
    GirRecordingDriver *recording = frame->recording;
    gir_recording_append(
        recording,
        "cmd_fill_buffer frame=%llu list=%llu buffer=",
        GIR_RECORDING_ULL(frame->id),
        GIR_RECORDING_ULL(list)
    );
    gir_recording_buffer(recording, buffer);
    gir_recording_append(
        recording,
        " offset=%llu size=%llu data=0x%08x\n",
        GIR_RECORDING_ULL(offset),
        GIR_RECORDING_ULL(size),
        data
    );
}

static void
gir_recording_cmd_update_buffer(
    GirDriverFrame *frame, GirCommandList list, const GirBuffer *buffer, u64 offset,
    const void *data, u32 size
) {
    GirRecordingDriver *recording = frame->recording;
    gir_recording_append(
        recording,
        "cmd_update_buffer frame=%llu list=%llu buffer=",
        GIR_RECORDING_ULL(frame->id),
        GIR_RECORDING_ULL(list)
    );
    gir_recording_buffer(recording, buffer);
    gir_recording_append(recording, " offset=%llu size=%u data=", GIR_RECORDING_ULL(offset), size);
    gir_recording_bytes(recording, data, size);
    gir_recording_append(recording, "\n");
}

static void
gir_recording_cmd_copy_buffer_to_image(
    GirDriverFrame *frame, GirCommandList list, const GirBuffer *buffer, const GirImageView *image,
    const GirBufferImageCopy *region
) {
    GirRecordingDriver *recording = frame->recording;
    gir_recording_append(
        recording,
        "cmd_copy_buffer_to_image frame=%llu list=%llu buffer=",
        GIR_RECORDING_ULL(frame->id),
        GIR_RECORDING_ULL(list)
    );
    gir_recording_buffer(recording, buffer);
    gir_recording_append(recording, " image=");
    gir_recording_image_view(recording, image);
    gir_recording_append(recording, " region=");
    gir_recording_buffer_image_copy(recording, region);
    gir_recording_append(recording, "\n");
}

static void
gir_recording_cmd_copy_image_to_buffer(
    GirDriverFrame *frame, GirCommandList list, const GirImageView *image, const GirBuffer *buffer,
    const GirBufferImageCopy *region
) {
    GirRecordingDriver *recording = frame->recording;
    gir_recording_append(
        recording,
        "cmd_copy_image_to_buffer frame=%llu list=%llu image=",
        GIR_RECORDING_ULL(frame->id),
        GIR_RECORDING_ULL(list)
    );
    gir_recording_image_view(recording, image);
    gir_recording_append(recording, " buffer=");
    gir_recording_buffer(recording, buffer);
    gir_recording_append(recording, " region=");
    gir_recording_buffer_image_copy(recording, region);
    gir_recording_append(recording, "\n");
}

static void
gir_recording_cmd_copy_image(
    GirDriverFrame *frame, GirCommandList list, const GirImageView *src, const GirImageView *dst,
    const GirImageCopy *region
) {
    GirRecordingDriver *recording = frame->recording;
    gir_recording_append(
        recording,
        "cmd_copy_image frame=%llu list=%llu src=",
        GIR_RECORDING_ULL(frame->id),
        GIR_RECORDING_ULL(list)
    );
    gir_recording_image_view(recording, src);
    gir_recording_append(recording, " dst=");
    gir_recording_image_view(recording, dst);
    gir_recording_append(recording, " region=");
    gir_recording_image_copy(recording, region);
    gir_recording_append(recording, "\n");
}

static void
gir_recording_cmd_resolve_image(
    GirDriverFrame *frame, GirCommandList list, const GirImageView *src, const GirImageView *dst,
    const GirImageCopy *region
) {
    GirRecordingDriver *recording = frame->recording;
    gir_recording_append(
        recording,
        "cmd_resolve_image frame=%llu list=%llu src=",
        GIR_RECORDING_ULL(frame->id),
        GIR_RECORDING_ULL(list)
    );
    gir_recording_image_view(recording, src);
    gir_recording_append(recording, " dst=");
    gir_recording_image_view(recording, dst);
    gir_recording_append(recording, " region=");
    gir_recording_image_copy(recording, region);
    gir_recording_append(recording, "\n");
}

static void
gir_recording_local_size(
    GirDriverFrame *frame, GirPipelineId pipeline, const GirSpecEntry *specialization,
    u32 specialization_len, u32 size[3]
) {
    GirRecordingDriver *recording = frame->recording;
    size[0] = 8;
    size[1] = 8;
    size[2] = 1;
    gir_recording_append(
        recording,
        "local_size frame=%llu pipeline=%u specialization=",
        GIR_RECORDING_ULL(frame->id),
        pipeline
    );
    GIR_RECORDING_ARRAY(recording, specialization, specialization_len, gir_recording_spec_entry);
    gir_recording_append(recording, " out_size=(%u,%u,%u)\n", size[0], size[1], size[2]);
}

static u64
gir_recording_buffer_address(GirDriverFrame *frame, const GirBuffer *buffer) {
    GirRecordingDriver *recording = frame->recording;
    const u64 address = buffer->external.handle * GIR_RECORDING_BUFFER_STRIDE;
    gir_recording_append(
        recording,
        "buffer_address frame=%llu buffer=",
        GIR_RECORDING_ULL(frame->id)
    );
    gir_recording_buffer(recording, buffer);
    gir_recording_append(recording, " out_address=0x%llx\n", GIR_RECORDING_ULL(address));

    return address;
}

// the host memory of a host-visible buffer's handle, null if it has none
static inline u8 *
gir_recording_driver_mapped(const GirRecordingDriver *recording, u64 handle) {
    for (GirRecordingMemory *memory = recording->memories; memory != GIR_NULLPTR;
         memory = memory->next) {
        if (memory->handle == handle) {
            return memory->bytes;
        }
    }

    return GIR_NULLPTR;
}

static void
gir_recording_cmd_begin_label(GirDriverFrame *frame, GirCommandList list, const char *name) {
    GirRecordingDriver *recording = frame->recording;
    gir_recording_append(
        recording,
        "cmd_begin_label frame=%llu list=%llu name=",
        GIR_RECORDING_ULL(frame->id),
        GIR_RECORDING_ULL(list)
    );
    gir_recording_string(recording, name);
    gir_recording_append(recording, "\n");
}

static void
gir_recording_cmd_end_label(GirDriverFrame *frame, GirCommandList list) {
    gir_recording_append(
        frame->recording,
        "cmd_end_label frame=%llu list=%llu\n",
        GIR_RECORDING_ULL(frame->id),
        GIR_RECORDING_ULL(list)
    );
}

static void
gir_recording_cmd_begin_rendering(
    GirDriverFrame *frame, GirCommandList list, const GirRenderingInfo *info
) {
    GirRecordingDriver *recording = frame->recording;
    gir_recording_append(
        recording,
        "cmd_begin_rendering frame=%llu list=%llu info=",
        GIR_RECORDING_ULL(frame->id),
        GIR_RECORDING_ULL(list)
    );
    gir_recording_rendering_info(recording, info);
    gir_recording_append(recording, "\n");
}

static void
gir_recording_cmd_end_rendering(GirDriverFrame *frame, GirCommandList list) {
    gir_recording_append(
        frame->recording,
        "cmd_end_rendering frame=%llu list=%llu\n",
        GIR_RECORDING_ULL(frame->id),
        GIR_RECORDING_ULL(list)
    );
}

static GirResult
gir_recording_cmd_bind_graphics_pipeline(
    GirDriverFrame *frame, GirCommandList list, const GirGraphicsPipelineState *state
) {
    GirRecordingDriver *recording = frame->recording;
    gir_recording_append(
        recording,
        "cmd_bind_graphics_pipeline frame=%llu list=%llu state=",
        GIR_RECORDING_ULL(frame->id),
        GIR_RECORDING_ULL(list)
    );
    gir_recording_graphics_state(recording, state);
    gir_recording_append(recording, "\n");

    return GIR_SUCCESS;
}

static GirResult
gir_recording_cmd_bind_pipeline(
    GirDriverFrame *frame, GirCommandList list, GirPipelineId pipeline,
    const GirSpecEntry *specialization, u32 specialization_len
) {
    GirRecordingDriver *recording = frame->recording;
    gir_recording_append(
        recording,
        "cmd_bind_pipeline frame=%llu list=%llu pipeline=%u specialization=",
        GIR_RECORDING_ULL(frame->id),
        GIR_RECORDING_ULL(list),
        pipeline
    );
    GIR_RECORDING_ARRAY(recording, specialization, specialization_len, gir_recording_spec_entry);
    gir_recording_append(recording, "\n");

    return GIR_SUCCESS;
}

static GirResult
gir_recording_cmd_set_descriptors(
    GirDriverFrame *frame, GirCommandList list, GirPipelineId pipeline,
    const GirDriverDescriptor *descriptors, u32 descriptors_len
) {
    GirRecordingDriver *recording = frame->recording;
    gir_recording_append(
        recording,
        "cmd_set_descriptors frame=%llu list=%llu pipeline=%u descriptors=",
        GIR_RECORDING_ULL(frame->id),
        GIR_RECORDING_ULL(list),
        pipeline
    );
    GIR_RECORDING_ARRAY(recording, descriptors, descriptors_len, gir_recording_descriptor);
    gir_recording_append(recording, "\n");

    return GIR_SUCCESS;
}

static void
gir_recording_cmd_push_constants(
    GirDriverFrame *frame, GirCommandList list, GirPipelineId pipeline, u32 offset,
    const void *data, u32 size
) {
    GirRecordingDriver *recording = frame->recording;
    gir_recording_append(
        recording,
        "cmd_push_constants frame=%llu list=%llu pipeline=%u offset=%u size=%u data=",
        GIR_RECORDING_ULL(frame->id),
        GIR_RECORDING_ULL(list),
        pipeline,
        offset,
        size
    );
    gir_recording_bytes(recording, data, size);
    gir_recording_append(recording, "\n");
}

static void
gir_recording_cmd_set_viewports(
    GirDriverFrame *frame, GirCommandList list, u32 first, const GirResolvedViewport *viewports,
    u32 viewports_len
) {
    GirRecordingDriver *recording = frame->recording;
    gir_recording_append(
        recording,
        "cmd_set_viewports frame=%llu list=%llu first=%u viewports=",
        GIR_RECORDING_ULL(frame->id),
        GIR_RECORDING_ULL(list),
        first
    );
    GIR_RECORDING_ARRAY(recording, viewports, viewports_len, gir_recording_viewport);
    gir_recording_append(recording, "\n");
}

static void
gir_recording_cmd_set_scissors(
    GirDriverFrame *frame, GirCommandList list, u32 first, const GirRect2D *scissors,
    u32 scissors_len
) {
    GirRecordingDriver *recording = frame->recording;
    gir_recording_append(
        recording,
        "cmd_set_scissors frame=%llu list=%llu first=%u scissors=",
        GIR_RECORDING_ULL(frame->id),
        GIR_RECORDING_ULL(list),
        first
    );
    GIR_RECORDING_ARRAY(recording, scissors, scissors_len, gir_recording_rect2d);
    gir_recording_append(recording, "\n");
}

static void
gir_recording_cmd_bind_vertex_buffers(
    GirDriverFrame *frame, GirCommandList list, u32 first_binding, const GirBuffer *buffers,
    const u64 *offsets, u32 buffers_len
) {
    GirRecordingDriver *recording = frame->recording;
    gir_recording_append(
        recording,
        "cmd_bind_vertex_buffers frame=%llu list=%llu first_binding=%u buffers=",
        GIR_RECORDING_ULL(frame->id),
        GIR_RECORDING_ULL(list),
        first_binding
    );
    GIR_RECORDING_ARRAY(recording, buffers, buffers_len, gir_recording_buffer);
    gir_recording_append(recording, " offsets=");
    GIR_RECORDING_ARRAY(recording, offsets, buffers_len, gir_recording_print_u64);
    gir_recording_append(recording, "\n");
}

static void
gir_recording_cmd_bind_index_buffer(
    GirDriverFrame *frame, GirCommandList list, const GirBuffer *buffer, u64 offset,
    GirIndexType index_type
) {
    GirRecordingDriver *recording = frame->recording;
    gir_recording_append(
        recording,
        "cmd_bind_index_buffer frame=%llu list=%llu buffer=",
        GIR_RECORDING_ULL(frame->id),
        GIR_RECORDING_ULL(list)
    );
    gir_recording_buffer(recording, buffer);
    gir_recording_append(
        recording,
        " offset=%llu index_type=%u\n",
        GIR_RECORDING_ULL(offset),
        (u32)index_type
    );
}

static void
gir_recording_cmd_draw(
    GirDriverFrame *frame, GirCommandList list, u32 vertex_count, u32 instance_count,
    u32 first_vertex, u32 first_instance
) {
    gir_recording_append(
        frame->recording,
        "cmd_draw frame=%llu list=%llu vertex_count=%u instance_count=%u first_vertex=%u "
        "first_instance=%u\n",
        GIR_RECORDING_ULL(frame->id),
        GIR_RECORDING_ULL(list),
        vertex_count,
        instance_count,
        first_vertex,
        first_instance
    );
}

static void
gir_recording_cmd_draw_indexed(
    GirDriverFrame *frame, GirCommandList list, u32 index_count, u32 instance_count,
    u32 first_index, i32 vertex_offset, u32 first_instance
) {
    gir_recording_append(
        frame->recording,
        "cmd_draw_indexed frame=%llu list=%llu index_count=%u instance_count=%u first_index=%u "
        "vertex_offset=%d first_instance=%u\n",
        GIR_RECORDING_ULL(frame->id),
        GIR_RECORDING_ULL(list),
        index_count,
        instance_count,
        first_index,
        vertex_offset,
        first_instance
    );
}

static void
gir_recording_cmd_draw_indirect(
    GirDriverFrame *frame, GirCommandList list, GIR_BOOL is_indexed, const GirIndirectDraw *draw
) {
    GirRecordingDriver *recording = frame->recording;
    gir_recording_append(
        recording,
        "cmd_draw_indirect frame=%llu list=%llu is_indexed=%u draw=",
        GIR_RECORDING_ULL(frame->id),
        GIR_RECORDING_ULL(list),
        (u32)(is_indexed != 0)
    );
    gir_recording_indirect_draw(recording, draw);
    gir_recording_append(recording, "\n");
}

static void
gir_recording_cmd_draw_mesh_tasks(GirDriverFrame *frame, GirCommandList list, u32 x, u32 y, u32 z) {
    gir_recording_append(
        frame->recording,
        "cmd_draw_mesh_tasks frame=%llu list=%llu x=%u y=%u z=%u\n",
        GIR_RECORDING_ULL(frame->id),
        GIR_RECORDING_ULL(list),
        x,
        y,
        z
    );
}

static void
gir_recording_cmd_draw_mesh_tasks_indirect(
    GirDriverFrame *frame, GirCommandList list, const GirIndirectDraw *draw
) {
    GirRecordingDriver *recording = frame->recording;
    gir_recording_append(
        recording,
        "cmd_draw_mesh_tasks_indirect frame=%llu list=%llu draw=",
        GIR_RECORDING_ULL(frame->id),
        GIR_RECORDING_ULL(list)
    );
    gir_recording_indirect_draw(recording, draw);
    gir_recording_append(recording, "\n");
}

static void
gir_recording_cmd_dispatch(GirDriverFrame *frame, GirCommandList list, u32 x, u32 y, u32 z) {
    gir_recording_append(
        frame->recording,
        "cmd_dispatch frame=%llu list=%llu x=%u y=%u z=%u\n",
        GIR_RECORDING_ULL(frame->id),
        GIR_RECORDING_ULL(list),
        x,
        y,
        z
    );
}

static void
gir_recording_cmd_dispatch_indirect(
    GirDriverFrame *frame, GirCommandList list, const GirBuffer *buffer, u64 offset
) {
    GirRecordingDriver *recording = frame->recording;
    gir_recording_append(
        recording,
        "cmd_dispatch_indirect frame=%llu list=%llu buffer=",
        GIR_RECORDING_ULL(frame->id),
        GIR_RECORDING_ULL(list)
    );
    gir_recording_buffer(recording, buffer);
    gir_recording_append(recording, " offset=%llu\n", GIR_RECORDING_ULL(offset));
}

static void
gir_recording_cmd_trace_rays(
    GirDriverFrame *frame, GirCommandList list, u32 width, u32 height, u32 depth
) {
    gir_recording_append(
        frame->recording,
        "cmd_trace_rays frame=%llu list=%llu width=%u height=%u depth=%u\n",
        GIR_RECORDING_ULL(frame->id),
        GIR_RECORDING_ULL(list),
        width,
        height,
        depth
    );
}

static GirResult
gir_recording_cmd_build_acceleration_structure(
    GirDriverFrame *frame, GirCommandList list, const void *builds, u32 build_index,
    const GirAccelerationStructurePatch *patches, u32 patches_len
) {
    GirRecordingDriver *recording = frame->recording;
    gir_recording_append(
        recording,
        "cmd_build_acceleration_structure frame=%llu list=%llu builds=",
        GIR_RECORDING_ULL(frame->id),
        GIR_RECORDING_ULL(list)
    );
    gir_recording_pointer(recording, builds);
    gir_recording_append(recording, " build_index=%u patches=", build_index);
    GIR_RECORDING_ARRAY(recording, patches, patches_len, gir_recording_patch);
    gir_recording_append(recording, "\n");

    return GIR_SUCCESS;
}

static void
gir_recording_cmd_write_acceleration_structure_properties(
    GirDriverFrame *frame, GirCommandList list, const GirExternalAccelerationStructure *structure,
    const GirQueryPool *pool, u32 query
) {
    GirRecordingDriver *recording = frame->recording;
    gir_recording_append(
        recording,
        "cmd_write_acceleration_structure_properties frame=%llu list=%llu structure=0x%llx pool=",
        GIR_RECORDING_ULL(frame->id),
        GIR_RECORDING_ULL(list),
        GIR_RECORDING_ULL(structure->handle)
    );
    gir_recording_query_pool(recording, pool);
    gir_recording_append(recording, " query=%u\n", query);
}

static void
gir_recording_cmd_copy_acceleration_structure(
    GirDriverFrame *frame, GirCommandList list, const GirExternalAccelerationStructure *src,
    const GirExternalAccelerationStructure *dst, GirAccelerationStructureCopyMode mode
) {
    gir_recording_append(
        frame->recording,
        "cmd_copy_acceleration_structure frame=%llu list=%llu src=0x%llx dst=0x%llx mode=%u\n",
        GIR_RECORDING_ULL(frame->id),
        GIR_RECORDING_ULL(list),
        GIR_RECORDING_ULL(src->handle),
        GIR_RECORDING_ULL(dst->handle),
        (u32)mode
    );
}

static void
gir_recording_driver_init(GirRecordingDriver *recording) {
    memset(recording, 0, sizeof(*recording));
    recording->next_frame = GIR_RECORDING_FIRST_FRAME;
    recording->next_buffer = GIR_RECORDING_FIRST_BUFFER;
    recording->next_image = GIR_RECORDING_FIRST_IMAGE;
    recording->next_view = GIR_RECORDING_FIRST_VIEW;
    recording->next_query_pool = GIR_RECORDING_FIRST_QUERY_POOL;
    recording->next_command_list = GIR_RECORDING_FIRST_COMMAND_LIST;
    recording->next_pipeline = GIR_RECORDING_FIRST_PIPELINE;
    recording->driver = (GirDriver){
        .user = recording,
        .execution_model =
            GIR_EXECUTION_MODEL_DYNAMIC_RENDERING | GIR_EXECUTION_MODEL_DESCRIPTOR_SETS,
        .create_pipeline = gir_recording_create_pipeline,
        .destroy_pipeline = gir_recording_destroy_pipeline,
        .begin_frame = gir_recording_begin_frame,
        .submit_frame = gir_recording_submit_frame,
        .abort_frame = gir_recording_abort_frame,
        .wait = gir_recording_wait,
        .last_sync_point = gir_recording_last_sync_point,
        .create_persistent_buffer = gir_recording_create_persistent_buffer,
        .destroy_persistent_buffer = gir_recording_destroy_persistent_buffer,
        .create_persistent_image = gir_recording_create_persistent_image,
        .destroy_persistent_image = gir_recording_destroy_persistent_image,
        .create_buffer = gir_recording_create_buffer,
        .create_image = gir_recording_create_image,
        .acquire_next_image = gir_recording_acquire_next_image,
        .swapchain_image = gir_recording_swapchain_image,
        .create_query_pool = gir_recording_create_query_pool,
        .begin_commands = gir_recording_begin_commands,
        .cmd_barriers = gir_recording_cmd_barriers,
        .cmd_clear_image = gir_recording_cmd_clear_image,
        .cmd_blit_image = gir_recording_cmd_blit_image,
        .cmd_copy_buffer = gir_recording_cmd_copy_buffer,
        .cmd_fill_buffer = gir_recording_cmd_fill_buffer,
        .cmd_update_buffer = gir_recording_cmd_update_buffer,
        .cmd_copy_buffer_to_image = gir_recording_cmd_copy_buffer_to_image,
        .cmd_copy_image_to_buffer = gir_recording_cmd_copy_image_to_buffer,
        .cmd_copy_image = gir_recording_cmd_copy_image,
        .cmd_resolve_image = gir_recording_cmd_resolve_image,
        .local_size = gir_recording_local_size,
        .buffer_address = gir_recording_buffer_address,
        .cmd_begin_label = gir_recording_cmd_begin_label,
        .cmd_end_label = gir_recording_cmd_end_label,
        .cmd_begin_rendering = gir_recording_cmd_begin_rendering,
        .cmd_end_rendering = gir_recording_cmd_end_rendering,
        .cmd_bind_graphics_pipeline = gir_recording_cmd_bind_graphics_pipeline,
        .cmd_bind_pipeline = gir_recording_cmd_bind_pipeline,
        .cmd_set_descriptors = gir_recording_cmd_set_descriptors,
        .cmd_push_constants = gir_recording_cmd_push_constants,
        .cmd_set_viewports = gir_recording_cmd_set_viewports,
        .cmd_set_scissors = gir_recording_cmd_set_scissors,
        .cmd_bind_vertex_buffers = gir_recording_cmd_bind_vertex_buffers,
        .cmd_bind_index_buffer = gir_recording_cmd_bind_index_buffer,
        .cmd_draw = gir_recording_cmd_draw,
        .cmd_draw_indexed = gir_recording_cmd_draw_indexed,
        .cmd_draw_indirect = gir_recording_cmd_draw_indirect,
        .cmd_draw_mesh_tasks = gir_recording_cmd_draw_mesh_tasks,
        .cmd_draw_mesh_tasks_indirect = gir_recording_cmd_draw_mesh_tasks_indirect,
        .cmd_dispatch = gir_recording_cmd_dispatch,
        .cmd_dispatch_indirect = gir_recording_cmd_dispatch_indirect,
        .cmd_trace_rays = gir_recording_cmd_trace_rays,
        .cmd_build_acceleration_structure = gir_recording_cmd_build_acceleration_structure,
        .cmd_write_acceleration_structure_properties =
            gir_recording_cmd_write_acceleration_structure_properties,
        .cmd_copy_acceleration_structure = gir_recording_cmd_copy_acceleration_structure,
    };
}

// call after gir_recording_driver_init, before the driver is used
static inline void
gir_recording_driver_enable_rings(GirRecordingDriver *recording) {
    recording->driver.create_ring = gir_recording_create_ring;
    recording->driver.destroy_ring = gir_recording_destroy_ring;
}

static void
gir_recording_driver_free(GirRecordingDriver *recording) {
    GirDriverFrame *frame = recording->frames;
    while (frame != GIR_NULLPTR) {
        GirDriverFrame *next = frame->next;
        free(frame);
        frame = next;
    }

    GirRecordingMemory *memory = recording->memories;
    while (memory != GIR_NULLPTR) {
        GirRecordingMemory *next = memory->next;
        free(memory->bytes);
        free(memory);
        memory = next;
    }

    GirRecordingGarbage *garbage = recording->garbage;
    while (garbage != GIR_NULLPTR) {
        GirRecordingGarbage *next = garbage->next;
        free(garbage);
        garbage = next;
    }

    free(recording->log);
    memset(recording, 0, sizeof(*recording));
}

// every driver call made so far, one line per call, NUL-terminated
static const char *
gir_recording_driver_log(const GirRecordingDriver *recording) {
    return recording->log != GIR_NULLPTR ? recording->log : "";
}

// prints the first differing line of each log to stderr, false when they differ
static GIR_BOOL
gir_recording_logs_equal(const char *a, const char *b) {
    a = a != GIR_NULLPTR ? a : "";
    b = b != GIR_NULLPTR ? b : "";
    u32 line = 1;
    while (true) {
        const char *a_end = strchr(a, '\n');
        const char *b_end = strchr(b, '\n');
        const usize a_len = a_end != GIR_NULLPTR ? (usize)(a_end - a) : strlen(a);
        const usize b_len = b_end != GIR_NULLPTR ? (usize)(b_end - b) : strlen(b);
        const GIR_BOOL a_done = *a == '\0';
        const GIR_BOOL b_done = *b == '\0';
        if (a_done && b_done) {
            return true;
        }

        if (a_done != b_done || a_len != b_len || memcmp(a, b, a_len) != 0) {
            const char *end = "<end of log>";
            fprintf(
                stderr,
                "recording logs differ at line %u:\n  a: %.*s\n  b: %.*s\n",
                line,
                a_done ? (int)strlen(end) : (int)a_len,
                a_done ? end : a,
                b_done ? (int)strlen(end) : (int)b_len,
                b_done ? end : b
            );

            return false;
        }

        a += a_len + (a_end != GIR_NULLPTR ? 1 : 0);
        b += b_len + (b_end != GIR_NULLPTR ? 1 : 0);
        line++;
    }
}

#endif
