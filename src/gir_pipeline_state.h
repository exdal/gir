#ifndef GIR_PIPELINE_STATE_H
#define GIR_PIPELINE_STATE_H

#include "gir/gir_pipeline.h"
#include "gir_array.h"

typedef struct GirResolvedViewport GirResolvedViewport;
struct GirResolvedViewport {
    f32 x;
    f32 y;
    f32 width;
    f32 height;
    f32 min_depth;
    f32 max_depth;
};

typedef GIR_ARRAY(u8) GirByteArray;
typedef GIR_ARRAY(GirFormat) GirFormatArray;
typedef GIR_ARRAY(GirColorBlendState) GirBlendArray;
typedef GIR_ARRAY(GirViewport) GirViewportArray;
typedef GIR_ARRAY(GirResolvedViewport) GirResolvedViewportArray;
typedef GIR_ARRAY(GirRect2DSpec) GirRectSpecArray;
typedef GIR_ARRAY(GirRect2D) GirRectArray;

typedef struct GirRenderingState GirRenderingState;
struct GirRenderingState {
    GirFormatArray color_formats;
    GirFormat depth_format;
    GirFormat stencil_format;
    GirSamples samples;
    u32 view_mask;
};

typedef struct GirPushVariable GirPushVariable;
struct GirPushVariable {
    u32 offset;
    u32 size;
    GirValueId source;
};

typedef struct GirPushAddress GirPushAddress;
struct GirPushAddress {
    u32 offset;
    GirValueId buffer;
};

typedef GIR_ARRAY(GirPushVariable) GirPushVariableArray;
typedef GIR_ARRAY(GirPushAddress) GirPushAddressArray;

typedef struct GirPushConstants GirPushConstants;
struct GirPushConstants {
    u32 offset;
    GirByteArray data;
    GirPushVariableArray variables;
    // device addresses of these buffers are patched over data when the program runs, a transient
    // buffer has no address until then
    GirPushAddressArray addresses;
};

typedef struct GirSpecEntry GirSpecEntry;
struct GirSpecEntry {
    u32 id;
    GirSpecValue value;
};

typedef GIR_ARRAY(GirSpecEntry) GirSpecEntryArray;

// sorted by constant id, a pipeline reached with different constants is a different pipeline
typedef struct GirSpecialization GirSpecialization;
struct GirSpecialization {
    GirSpecEntryArray values;
};

typedef struct GirPipelineState GirPipelineState;
struct GirPipelineState {
    GirRenderingState rendering;
    GirPrimitiveTopology topology;
    u32 patch_control_points;
    GirRasterizationState rasterization;
    GirBlendArray blend;
    GirDepthState depth;
    GirStencilState stencil;
    u32 viewport_count;
    GirResolvedViewportArray viewports;
    GirRectArray scissors;
    GirDynamicState dynamic;
    GirSpecialization specialization;
};

typedef struct GirDynamicValues GirDynamicValues;
struct GirDynamicValues {
    GirViewportArray viewports;
    GirRectSpecArray scissors;
    GirPushConstants push_constants;
};

enum GirStateChangeKind {
    GIR_STATE_PRIMITIVE_TOPOLOGY,
    GIR_STATE_RASTERIZATION,
    GIR_STATE_DYNAMIC,
    GIR_STATE_SET_VIEWPORT,
    GIR_STATE_SET_SCISSOR,
    GIR_STATE_COLOR_BLEND,
    GIR_STATE_DEPTH,
    GIR_STATE_STENCIL,
    GIR_STATE_PATCH_CONTROL_POINTS,
    GIR_STATE_PUSH,
    GIR_STATE_PUSH_FROM,
    GIR_STATE_PUSH_ADDRESS,
    GIR_STATE_SPECIALIZATION_CONSTANT,
};
typedef enum GirStateChangeKind GirStateChangeKind;

typedef struct GirStateChange GirStateChange;
struct GirStateChange {
    GirStateChangeKind kind;
    union {
        GirPrimitiveTopology topology;
        GirRasterizationState rasterization;
        GirDynamicState dynamic;
        struct {
            u32 index;
            GirViewport viewport;
        } set_viewport;
        struct {
            u32 index;
            GirRect2DSpec rect;
        } set_scissor;
        struct {
            GIR_BOOL has_index;
            u32 index;
            GirColorBlendState blend;
        } color_blend;
        GirDepthState depth;
        GirStencilState stencil;
        u32 patch_control_points;
        struct {
            u32 offset;
            u32 data_len;
            const u8 *data;
        } push;
        struct {
            u32 offset;
            u32 size;
            GirValueId source;
        } push_from;
        struct {
            u32 offset;
            GirValueId buffer;
        } push_address;
        struct {
            u32 id;
            GirSpecValue value;
        } specialization_constant;
    };
};

// what draws and dispatches inherit from the state changes before them in a pass
typedef struct GirPassState GirPassState;
struct GirPassState {
    GirRenderingState rendering;
    GirPrimitiveTopology topology;
    u32 patch_control_points;
    GirRasterizationState rasterization;
    GirBlendArray blend;
    GirDepthState depth;
    GirStencilState stencil;
    GirViewportArray viewports;
    GirRectSpecArray scissors;
    GirDynamicState dynamic;
    GirPushConstants push_constants;
    GirSpecialization specialization;
};

GirColorBlendState gir_blend_preset(GirBlendPreset preset);

GIR_BOOL gir_rect2d_spec_equal(GirRect2DSpec a, GirRect2DSpec b);
GirResolvedViewport gir_viewport_resolve(const GirViewport *viewport, GirRect2D area);
GIR_BOOL gir_resolved_viewport_equal(const GirResolvedViewport *a, const GirResolvedViewport *b);
GIR_BOOL gir_stencil_state_equal(const GirStencilState *a, const GirStencilState *b);
GIR_BOOL
gir_rasterization_state_equal(const GirRasterizationState *a, const GirRasterizationState *b);

u32 gir_push_constants_end(const GirPushConstants *push_constants);
void
gir_push_constants_reserve(Arena *arena, GirPushConstants *push_constants, u32 at, u32 byte_size);
void gir_push_constants_address(
    Arena *arena, GirPushConstants *push_constants, u32 at, GirValueId buffer
);
void gir_push_constants_from_variable(
    Arena *arena, GirPushConstants *push_constants, u32 at, u32 byte_size, GirValueId variable
);
void gir_push_constants_write(
    Arena *arena, GirPushConstants *push_constants, u32 at, usize data_len, const u8 *data
);
GirPushConstants gir_push_constants_clone(Arena *arena, const GirPushConstants *push_constants);

GIR_BOOL gir_spec_value_equal(const GirSpecValue *a, const GirSpecValue *b);
GIR_BOOL
gir_specialization_get(const GirSpecialization *specialization, u32 id, GirSpecValue *value);
void
gir_specialization_set(Arena *arena, GirSpecialization *specialization, u32 id, GirSpecValue value);
GIR_BOOL gir_specialization_equal(const GirSpecialization *a, const GirSpecialization *b);
GirSpecialization gir_specialization_clone(Arena *arena, const GirSpecialization *specialization);

GIR_BOOL gir_rendering_state_equal(const GirRenderingState *a, const GirRenderingState *b);
GirRenderingState gir_rendering_state_clone(Arena *arena, const GirRenderingState *rendering);

u64 gir_pipeline_state_hash(const GirPipelineState *state);
GIR_BOOL gir_pipeline_state_equal(const GirPipelineState *a, const GirPipelineState *b);

// Takes over the color format array of rendering.
void gir_pass_state_init(Arena *arena, GirPassState *state, const GirRenderingState *rendering);
void gir_pass_state_apply(Arena *arena, GirPassState *state, const GirStateChange *change);
void gir_pass_state_resolve(
    Arena *arena, const GirPassState *state, GirRect2D area, GirPipelineState *pipeline_state,
    GirDynamicValues *values
);

#endif
