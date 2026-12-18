#ifndef GIR_RECORDER_H
#define GIR_RECORDER_H

#include "gir/gir_access.h"
#include "gir/gir_common.h"
#include "gir/gir_driver.h"
#include "gir/gir_geom.h"
#include "gir/gir_pipeline.h"
#include "gir/gir_types.h"

GIR_EXTERN_C_BEGIN

// A callback records into the command list of the pass it sits in, starting from the descriptors
// that pass wrote. Once a call fails the rest do nothing, and the failure ends the execution.

GirDriverFrame *gir_recorder_frame(const GirRecorder *recorder);
GirCommandList gir_recorder_command_list(const GirRecorder *recorder);
GirRect2D gir_recorder_render_area(const GirRecorder *recorder);
GIR_BOOL gir_recorder_buffer(const GirRecorder *recorder, GirValueId id, GirBuffer *buffer);
// access is how the pass declared it touches the view, access may be GIR_NULLPTR.
GIR_BOOL gir_recorder_image(
    const GirRecorder *recorder, GirValueId id, GirImageView *image, GirAccess *access
);

void gir_recorder_set_viewport(GirRecorder *recorder, u32 index, const GirViewport *viewport);
void gir_recorder_set_scissor(GirRecorder *recorder, u32 index, const GirRect2DSpec *rect);
void
gir_recorder_push_constant_bytes(GirRecorder *recorder, u32 offset, const void *data, u32 size);

void
gir_recorder_bind_image(GirRecorder *recorder, u32 set, u32 binding, const GirImageView *image);
void gir_recorder_bind_texture(
    GirRecorder *recorder, u32 set, u32 binding, const GirImageView *image,
    const GirExternalSampler *sampler
);
void gir_recorder_bind_sampler(
    GirRecorder *recorder, u32 set, u32 binding, const GirExternalSampler *sampler
);
void gir_recorder_bind_buffer(
    GirRecorder *recorder, u32 set, u32 binding, const GirBuffer *buffer, u64 offset, u64 range
);
void gir_recorder_bind_vertex_buffer(
    GirRecorder *recorder, u32 binding, const GirBuffer *buffer, u64 offset
);
void gir_recorder_bind_index_buffer(
    GirRecorder *recorder, const GirBuffer *buffer, GirIndexType index_type, u64 offset
);

// Transfers run only outside rendering, with the resources they touch declared on the pass. A
// GIR_NULLPTR region covers the whole of both images.
void gir_recorder_copy_buffer(
    GirRecorder *recorder, const GirBuffer *src, const GirBuffer *dst, const GirBufferCopy *region
);
void gir_recorder_fill_buffer(
    GirRecorder *recorder, const GirBuffer *buffer, u32 data, u64 offset, u64 size
);
void gir_recorder_update_buffer(
    GirRecorder *recorder, const GirBuffer *buffer, u64 offset, const void *data, u32 size
);
void gir_recorder_copy_image(
    GirRecorder *recorder, const GirImageView *src, const GirImageView *dst,
    const GirImageCopy *region
);
void gir_recorder_resolve_image(
    GirRecorder *recorder, const GirImageView *src, const GirImageView *dst,
    const GirImageCopy *region
);
void gir_recorder_copy_buffer_to_image(
    GirRecorder *recorder, const GirBuffer *buffer, const GirImageView *image,
    const GirBufferImageCopy *region
);
void gir_recorder_copy_image_to_buffer(
    GirRecorder *recorder, const GirImageView *image, const GirBuffer *buffer,
    const GirBufferImageCopy *region
);

void gir_recorder_draw(
    GirRecorder *recorder, u32 vertex_count, u32 instance_count, u32 first_vertex,
    u32 first_instance
);
void gir_recorder_draw_indexed(
    GirRecorder *recorder, u32 index_count, u32 instance_count, u32 first_index, i32 vertex_offset,
    u32 first_instance
);
void gir_recorder_draw_indirect(
    GirRecorder *recorder, GIR_BOOL is_indexed, const GirBuffer *buffer, u64 offset, u32 draw_count,
    u32 stride
);
void gir_recorder_dispatch(GirRecorder *recorder, u32 groups_x, u32 groups_y, u32 groups_z);

GIR_EXTERN_C_END

#endif
