#include "gir_pipeline_state.h"

#include "gir_hash.h"

#include <string.h>

#define GIR_ADDRESS_SIZE 8

static GIR_BOOL
gir_f32_equal(f32 a, f32 b) {
    return memcmp(&a, &b, sizeof a) == 0;
}

static u64
gir_hash_f32(u64 hash, f32 value) {
    u32 bits;
    memcpy(&bits, &value, sizeof bits);

    return gir_hash_u64(hash, bits);
}

GirColorBlendState
gir_blend_preset(GirBlendPreset preset) {
    GirColorBlendState state = GIR_COLOR_BLEND_OFF;
    state.is_blend_enabled = preset != GIR_BLEND_PRESET_OFF;
    switch (preset) {
    case GIR_BLEND_PRESET_OFF: break;
    case GIR_BLEND_PRESET_ALPHA_BLEND: {
        state.src_color_factor = GIR_BLEND_FACTOR_SRC_ALPHA;
        state.dst_color_factor = GIR_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        state.src_alpha_factor = GIR_BLEND_FACTOR_ONE;
        state.dst_alpha_factor = GIR_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        break;
    }
    case GIR_BLEND_PRESET_PREMULTIPLIED_ALPHA_BLEND: {
        state.src_color_factor = GIR_BLEND_FACTOR_ONE;
        state.dst_color_factor = GIR_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        state.src_alpha_factor = GIR_BLEND_FACTOR_ONE;
        state.dst_alpha_factor = GIR_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        break;
    }
    case GIR_BLEND_PRESET_ADDITIVE: {
        state.dst_color_factor = GIR_BLEND_FACTOR_ONE;
        state.dst_alpha_factor = GIR_BLEND_FACTOR_ONE;
        break;
    }
    }

    return state;
}

GIR_BOOL
gir_rect2d_spec_equal(GirRect2DSpec a, GirRect2DSpec b) {
    const GirRect2DKey key_a = gir_rect2d_key(a);
    const GirRect2DKey key_b = gir_rect2d_key(b);

    return key_a.kind == key_b.kind && key_a.values[0] == key_b.values[0] &&
           key_a.values[1] == key_b.values[1] && key_a.values[2] == key_b.values[2] &&
           key_a.values[3] == key_b.values[3];
}

GirResolvedViewport
gir_viewport_resolve(const GirViewport *viewport, GirRect2D area) {
    const GirRect2D rect = gir_rect2d_resolve(viewport->rect, area);

    return (GirResolvedViewport){
        .x = (f32)rect.x,
        .y = (f32)rect.y,
        .width = (f32)rect.width,
        .height = (f32)rect.height,
        .min_depth = viewport->min_depth,
        .max_depth = viewport->max_depth,
    };
}

GIR_BOOL
gir_resolved_viewport_equal(const GirResolvedViewport *a, const GirResolvedViewport *b) {
    return gir_f32_equal(a->x, b->x) && gir_f32_equal(a->y, b->y) &&
           gir_f32_equal(a->width, b->width) && gir_f32_equal(a->height, b->height) &&
           gir_f32_equal(a->min_depth, b->min_depth) && gir_f32_equal(a->max_depth, b->max_depth);
}

static GIR_BOOL
gir_stencil_face_equal(const GirStencilFaceState *a, const GirStencilFaceState *b) {
    return a->fail_op == b->fail_op && a->pass_op == b->pass_op &&
           a->depth_fail_op == b->depth_fail_op && a->compare_op == b->compare_op &&
           a->compare_mask == b->compare_mask && a->write_mask == b->write_mask &&
           a->reference == b->reference;
}

GIR_BOOL
gir_stencil_state_equal(const GirStencilState *a, const GirStencilState *b) {
    return a->is_test_enabled == b->is_test_enabled &&
           gir_stencil_face_equal(&a->front, &b->front) &&
           gir_stencil_face_equal(&a->back, &b->back);
}

GIR_BOOL
gir_rasterization_state_equal(const GirRasterizationState *a, const GirRasterizationState *b) {
    return a->polygon_mode == b->polygon_mode && a->cull_mode == b->cull_mode &&
           a->front_face == b->front_face && gir_f32_equal(a->line_width, b->line_width) &&
           a->is_depth_clamp_enabled == b->is_depth_clamp_enabled &&
           a->is_rasterizer_discard_enabled == b->is_rasterizer_discard_enabled &&
           a->is_depth_bias_enabled == b->is_depth_bias_enabled &&
           gir_f32_equal(a->depth_bias_constant, b->depth_bias_constant) &&
           gir_f32_equal(a->depth_bias_clamp, b->depth_bias_clamp) &&
           gir_f32_equal(a->depth_bias_slope, b->depth_bias_slope) &&
           a->is_conservative == b->is_conservative;
}

static GIR_BOOL
gir_color_blend_equal(const GirColorBlendState *a, const GirColorBlendState *b) {
    return a->is_blend_enabled == b->is_blend_enabled &&
           a->src_color_factor == b->src_color_factor &&
           a->dst_color_factor == b->dst_color_factor && a->color_op == b->color_op &&
           a->src_alpha_factor == b->src_alpha_factor &&
           a->dst_alpha_factor == b->dst_alpha_factor && a->alpha_op == b->alpha_op &&
           a->write_mask == b->write_mask;
}

u32
gir_push_constants_end(const GirPushConstants *push_constants) {
    return push_constants->offset + push_constants->data.len;
}

static void
gir_push_constants_resize(Arena *arena, GirPushConstants *push_constants, u32 start, u32 end) {
    GirByteArray widened = {0};
    if (end != start) {
        widened.data = push_array(arena, u8, end - start);
        widened.len = end - start;
        widened.cap = widened.len;
    }

    if (push_constants->data.len != 0) {
        memcpy(
            widened.data + (push_constants->offset - start),
            push_constants->data.data,
            push_constants->data.len
        );
    }

    push_constants->offset = start;
    push_constants->data = widened;
}

void
gir_push_constants_reserve(Arena *arena, GirPushConstants *push_constants, u32 at, u32 byte_size) {
    GIR_ASSERT(at <= ~(u32)0 - byte_size);
    if (push_constants->data.len == 0) {
        gir_push_constants_resize(arena, push_constants, at, at + byte_size);
        return;
    }

    const u32 end = gir_push_constants_end(push_constants);
    const u32 start = GIR_MIN(push_constants->offset, at);
    const u32 widened_end = GIR_MAX(end, at + byte_size);
    if (start != push_constants->offset || widened_end != end) {
        gir_push_constants_resize(arena, push_constants, start, widened_end);
    }
}

void
gir_push_constants_address(
    Arena *arena, GirPushConstants *push_constants, u32 at, GirValueId buffer
) {
    gir_push_constants_reserve(arena, push_constants, at, GIR_ADDRESS_SIZE);

    GirPushAddressArray *addresses = &push_constants->addresses;
    u32 kept = 0;
    for (u32 i = 0; i < addresses->len; ++i) {
        if (addresses->data[i].offset != at) {
            addresses->data[kept++] = addresses->data[i];
        }
    }

    addresses->len = kept;
    gir_array_push(arena, addresses, ((GirPushAddress){.offset = at, .buffer = buffer}));
}

void
gir_push_constants_from_variable(
    Arena *arena, GirPushConstants *push_constants, u32 at, u32 byte_size, GirValueId variable
) {
    // one block can have an address prefix and several independently updated byte ranges
    gir_push_constants_reserve(arena, push_constants, at, byte_size);

    GirPushVariableArray *variables = &push_constants->variables;
    u32 kept = 0;
    for (u32 i = 0; i < variables->len; ++i) {
        const GirPushVariable *entry = &variables->data[i];
        const GIR_BOOL is_covered =
            at <= entry->offset && at + byte_size >= entry->offset + entry->size;
        if (!is_covered) {
            variables->data[kept++] = *entry;
        }
    }

    variables->len = kept;
    gir_array_push(
        arena,
        variables,
        ((GirPushVariable){.offset = at, .size = byte_size, .source = variable})
    );
}

void
gir_push_constants_write(
    Arena *arena, GirPushConstants *push_constants, u32 at, usize data_len, const u8 *data
) {
    if (data_len == 0) {
        return;
    }

    GIR_ASSERT(data_len <= ~(u32)0);
    if (push_constants->variables.len != 0) {
        push_constants->variables.len = 0;
        push_constants->data.len = 0;
        for (u32 i = 0; i < push_constants->addresses.len; ++i) {
            gir_push_constants_reserve(
                arena,
                push_constants,
                push_constants->addresses.data[i].offset,
                GIR_ADDRESS_SIZE
            );
        }
    }

    gir_push_constants_reserve(arena, push_constants, at, (u32)data_len);
    memcpy(push_constants->data.data + (at - push_constants->offset), data, data_len);
}

GirPushConstants
gir_push_constants_clone(Arena *arena, const GirPushConstants *push_constants) {
    GirPushConstants clone = {.offset = push_constants->offset};
    gir_array_copy(arena, &clone.data, &push_constants->data);
    gir_array_copy(arena, &clone.variables, &push_constants->variables);
    gir_array_copy(arena, &clone.addresses, &push_constants->addresses);

    return clone;
}

static u64
gir_spec_value_bits(const GirSpecValue *value) {
    switch (value->kind) {
    case GIR_SPEC_VALUE_BOOL: return value->b ? 1 : 0;
    case GIR_SPEC_VALUE_U32: return value->u32;
    case GIR_SPEC_VALUE_I32: return (u32)value->i32;
    case GIR_SPEC_VALUE_F32: {
        u32 bits;
        memcpy(&bits, &value->f32, sizeof bits);

        return bits;
    }
    case GIR_SPEC_VALUE_F64: {
        u64 bits;
        memcpy(&bits, &value->f64, sizeof bits);

        return bits;
    }
    }

    return 0;
}

GIR_BOOL
gir_spec_value_equal(const GirSpecValue *a, const GirSpecValue *b) {
    return a->kind == b->kind && gir_spec_value_bits(a) == gir_spec_value_bits(b);
}

GIR_BOOL
gir_specialization_get(const GirSpecialization *specialization, u32 id, GirSpecValue *value) {
    for (u32 i = 0; i < specialization->values.len; ++i) {
        if (specialization->values.data[i].id == id) {
            *value = specialization->values.data[i].value;
            return true;
        }
    }

    return false;
}

void
gir_specialization_set(Arena *arena, GirSpecialization *specialization, u32 id, GirSpecValue value) {
    GirSpecEntryArray *values = &specialization->values;
    u32 at = 0;
    while (at < values->len && values->data[at].id < id) {
        ++at;
    }

    if (at < values->len && values->data[at].id == id) {
        values->data[at].value = value;
        return;
    }

    gir_array_reserve(arena, values, values->len + 1);
    memmove(&values->data[at + 1], &values->data[at], (values->len - at) * sizeof *values->data);
    values->data[at] = (GirSpecEntry){.id = id, .value = value};
    ++values->len;
}

GIR_BOOL
gir_specialization_equal(const GirSpecialization *a, const GirSpecialization *b) {
    if (a->values.len != b->values.len) {
        return false;
    }

    for (u32 i = 0; i < a->values.len; ++i) {
        if (a->values.data[i].id != b->values.data[i].id ||
            !gir_spec_value_equal(&a->values.data[i].value, &b->values.data[i].value)) {
            return false;
        }
    }

    return true;
}

GirSpecialization
gir_specialization_clone(Arena *arena, const GirSpecialization *specialization) {
    GirSpecialization clone = {0};
    gir_array_copy(arena, &clone.values, &specialization->values);

    return clone;
}

static u64
gir_specialization_hash(u64 hash, const GirSpecialization *specialization) {
    for (u32 i = 0; i < specialization->values.len; ++i) {
        const GirSpecEntry *entry = &specialization->values.data[i];
        hash = gir_hash_u64(hash, entry->id);
        hash = gir_hash_u64(hash, entry->value.kind);
        hash = gir_hash_u64(hash, gir_spec_value_bits(&entry->value));
    }

    return hash;
}

GIR_BOOL
gir_rendering_state_equal(const GirRenderingState *a, const GirRenderingState *b) {
    if (a->color_formats.len != b->color_formats.len) {
        return false;
    }

    for (u32 i = 0; i < a->color_formats.len; ++i) {
        if (a->color_formats.data[i] != b->color_formats.data[i]) {
            return false;
        }
    }

    return a->depth_format == b->depth_format && a->stencil_format == b->stencil_format &&
           a->samples == b->samples && a->view_mask == b->view_mask;
}

GirRenderingState
gir_rendering_state_clone(Arena *arena, const GirRenderingState *rendering) {
    GirRenderingState clone = *rendering;
    gir_array_copy(arena, &clone.color_formats, &rendering->color_formats);

    return clone;
}

u64
gir_pipeline_state_hash(const GirPipelineState *state) {
    u64 hash = GIR_HASH_SEED;
    for (u32 i = 0; i < state->rendering.color_formats.len; ++i) {
        hash = gir_hash_u64(hash, state->rendering.color_formats.data[i]);
    }

    hash = gir_hash_u64(hash, state->rendering.depth_format);
    hash = gir_hash_u64(hash, state->rendering.stencil_format);
    hash = gir_hash_u64(hash, state->rendering.samples);
    hash = gir_hash_u64(hash, state->rendering.view_mask);
    hash = gir_hash_u64(hash, state->topology);
    hash = gir_hash_u64(hash, state->patch_control_points);

    const GirRasterizationState *rasterization = &state->rasterization;
    hash = gir_hash_u64(hash, rasterization->polygon_mode);
    hash = gir_hash_u64(hash, rasterization->cull_mode);
    hash = gir_hash_u64(hash, rasterization->front_face);
    hash = gir_hash_f32(hash, rasterization->line_width);
    hash = gir_hash_u64(hash, rasterization->is_depth_clamp_enabled);
    hash = gir_hash_u64(hash, rasterization->is_rasterizer_discard_enabled);
    hash = gir_hash_u64(hash, rasterization->is_depth_bias_enabled);
    hash = gir_hash_f32(hash, rasterization->depth_bias_constant);
    hash = gir_hash_f32(hash, rasterization->depth_bias_slope);
    hash = gir_hash_u64(hash, rasterization->is_conservative);

    for (u32 i = 0; i < state->blend.len; ++i) {
        const GirColorBlendState *blend = &state->blend.data[i];
        hash = gir_hash_u64(hash, blend->is_blend_enabled);
        hash = gir_hash_u64(hash, blend->src_color_factor);
        hash = gir_hash_u64(hash, blend->dst_color_factor);
        hash = gir_hash_u64(hash, blend->color_op);
        hash = gir_hash_u64(hash, blend->src_alpha_factor);
        hash = gir_hash_u64(hash, blend->dst_alpha_factor);
        hash = gir_hash_u64(hash, blend->alpha_op);
        hash = gir_hash_u64(hash, blend->write_mask);
    }

    hash = gir_hash_u64(hash, state->depth.is_test_enabled);
    hash = gir_hash_u64(hash, state->depth.is_write_enabled);
    hash = gir_hash_u64(hash, state->depth.compare_op);

    hash = gir_hash_u64(hash, state->stencil.is_test_enabled);
    const GirStencilFaceState *faces[] = {&state->stencil.front, &state->stencil.back};
    for (u32 i = 0; i < 2; ++i) {
        hash = gir_hash_u64(hash, faces[i]->fail_op);
        hash = gir_hash_u64(hash, faces[i]->pass_op);
        hash = gir_hash_u64(hash, faces[i]->depth_fail_op);
        hash = gir_hash_u64(hash, faces[i]->compare_op);
        hash = gir_hash_u64(hash, faces[i]->compare_mask);
        hash = gir_hash_u64(hash, faces[i]->write_mask);
        hash = gir_hash_u64(hash, faces[i]->reference);
    }

    hash = gir_hash_u64(hash, state->viewport_count);
    hash = gir_hash_u64(hash, state->dynamic);
    for (u32 i = 0; i < state->viewports.len; ++i) {
        const GirResolvedViewport *viewport = &state->viewports.data[i];
        hash = gir_hash_f32(hash, viewport->x);
        hash = gir_hash_f32(hash, viewport->y);
        hash = gir_hash_f32(hash, viewport->width);
        hash = gir_hash_f32(hash, viewport->height);
    }

    for (u32 i = 0; i < state->scissors.len; ++i) {
        const GirRect2D *scissor = &state->scissors.data[i];
        hash = gir_hash_u64(hash, (u32)scissor->x);
        hash = gir_hash_u64(hash, (u32)scissor->y);
        hash = gir_hash_u64(hash, scissor->width);
        hash = gir_hash_u64(hash, scissor->height);
    }

    return gir_specialization_hash(hash, &state->specialization);
}

static GIR_BOOL
gir_rect_equal(const GirRect2D *a, const GirRect2D *b) {
    return a->x == b->x && a->y == b->y && a->width == b->width && a->height == b->height;
}

GIR_BOOL
gir_pipeline_state_equal(const GirPipelineState *a, const GirPipelineState *b) {
    if (a->viewports.len != b->viewports.len || a->scissors.len != b->scissors.len ||
        a->blend.len != b->blend.len) {
        return false;
    }

    for (u32 i = 0; i < a->scissors.len; ++i) {
        if (!gir_rect_equal(&a->scissors.data[i], &b->scissors.data[i])) {
            return false;
        }
    }

    for (u32 i = 0; i < a->viewports.len; ++i) {
        if (!gir_resolved_viewport_equal(&a->viewports.data[i], &b->viewports.data[i])) {
            return false;
        }
    }

    for (u32 i = 0; i < a->blend.len; ++i) {
        if (!gir_color_blend_equal(&a->blend.data[i], &b->blend.data[i])) {
            return false;
        }
    }

    return gir_rendering_state_equal(&a->rendering, &b->rendering) && a->topology == b->topology &&
           a->patch_control_points == b->patch_control_points &&
           gir_rasterization_state_equal(&a->rasterization, &b->rasterization) &&
           a->depth.is_test_enabled == b->depth.is_test_enabled &&
           a->depth.is_write_enabled == b->depth.is_write_enabled &&
           a->depth.compare_op == b->depth.compare_op &&
           gir_stencil_state_equal(&a->stencil, &b->stencil) &&
           a->viewport_count == b->viewport_count && a->dynamic == b->dynamic &&
           gir_specialization_equal(&a->specialization, &b->specialization);
}

void
gir_pass_state_init(Arena *arena, GirPassState *state, const GirRenderingState *rendering) {
    *state = (GirPassState){
        .rendering = *rendering,
        .rasterization = {.line_width = 1.0f},
        .dynamic = GIR_DYNAMIC_STATE_VIEWPORT | GIR_DYNAMIC_STATE_SCISSOR,
    };
    state->rendering.samples = rendering->samples == 0 ? GIR_SAMPLES_1 : rendering->samples;

    gir_array_push(arena, &state->viewports, GIR_VIEWPORT_FRAMEBUFFER);
    gir_array_push(arena, &state->scissors, gir_rect2d_framebuffer());

    gir_array_reserve(arena, &state->blend, rendering->color_formats.len);
    for (u32 i = 0; i < rendering->color_formats.len; ++i) {
        state->blend.data[state->blend.len++] = GIR_COLOR_BLEND_OFF;
    }
}

static GirViewport *
gir_viewport_slot(Arena *arena, GirViewportArray *slots, u32 index) {
    gir_array_reserve(arena, slots, index + 1);
    while (slots->len <= index) {
        slots->data[slots->len++] = GIR_VIEWPORT_FRAMEBUFFER;
    }

    return &slots->data[index];
}

static GirRect2DSpec *
gir_scissor_slot(Arena *arena, GirRectSpecArray *slots, u32 index) {
    gir_array_reserve(arena, slots, index + 1);
    while (slots->len <= index) {
        slots->data[slots->len++] = gir_rect2d_framebuffer();
    }

    return &slots->data[index];
}

static GirColorBlendState *
gir_blend_slot(Arena *arena, GirBlendArray *slots, u32 index) {
    gir_array_reserve(arena, slots, index + 1);
    while (slots->len <= index) {
        slots->data[slots->len++] = GIR_COLOR_BLEND_OFF;
    }

    return &slots->data[index];
}

void
gir_pass_state_apply(Arena *arena, GirPassState *state, const GirStateChange *change) {
    switch (change->kind) {
    case GIR_STATE_PRIMITIVE_TOPOLOGY: {
        state->topology = change->topology;
        break;
    }
    case GIR_STATE_RASTERIZATION: {
        state->rasterization = change->rasterization;
        break;
    }
    case GIR_STATE_DYNAMIC: {
        state->dynamic = change->dynamic;
        break;
    }
    case GIR_STATE_SET_VIEWPORT: {
        *gir_viewport_slot(arena, &state->viewports, change->set_viewport.index) =
            change->set_viewport.viewport;
        break;
    }
    case GIR_STATE_SET_SCISSOR: {
        *gir_scissor_slot(arena, &state->scissors, change->set_scissor.index) =
            change->set_scissor.rect;
        break;
    }
    case GIR_STATE_COLOR_BLEND: {
        if (change->color_blend.has_index) {
            *gir_blend_slot(arena, &state->blend, change->color_blend.index) =
                change->color_blend.blend;
        } else if (state->blend.len == 0) {
            gir_array_push(arena, &state->blend, change->color_blend.blend);
        } else {
            for (u32 i = 0; i < state->blend.len; ++i) {
                state->blend.data[i] = change->color_blend.blend;
            }
        }

        break;
    }
    case GIR_STATE_DEPTH: {
        state->depth = change->depth;
        break;
    }
    case GIR_STATE_STENCIL: {
        state->stencil = change->stencil;
        break;
    }
    case GIR_STATE_PATCH_CONTROL_POINTS: {
        state->patch_control_points = change->patch_control_points;
        break;
    }
    case GIR_STATE_PUSH: {
        gir_push_constants_write(
            arena,
            &state->push_constants,
            change->push.offset,
            change->push.data_len,
            change->push.data
        );
        break;
    }
    case GIR_STATE_PUSH_FROM: {
        gir_push_constants_from_variable(
            arena,
            &state->push_constants,
            change->push_from.offset,
            change->push_from.size,
            change->push_from.source
        );
        break;
    }
    case GIR_STATE_PUSH_ADDRESS: {
        gir_push_constants_address(
            arena,
            &state->push_constants,
            change->push_address.offset,
            change->push_address.buffer
        );
        break;
    }
    case GIR_STATE_SPECIALIZATION_CONSTANT: {
        gir_specialization_set(
            arena,
            &state->specialization,
            change->specialization_constant.id,
            change->specialization_constant.value
        );
        break;
    }
    }
}

void
gir_pass_state_resolve(
    Arena *arena, const GirPassState *state, GirRect2D area, GirPipelineState *pipeline_state,
    GirDynamicValues *values
) {
    const u32 count = GIR_MAX(GIR_MAX(state->viewports.len, state->scissors.len), 1);

    // a region without a depth attachment cannot test against one, so the state is dropped rather
    // than handed to a pipeline that would fail validation
    const GIR_BOOL is_depth_attached = state->rendering.depth_format != GIR_FORMAT_UNDEFINED;
    const GIR_BOOL is_stencil_attached = state->rendering.stencil_format != GIR_FORMAT_UNDEFINED;
    *pipeline_state = (GirPipelineState){
        .rendering = gir_rendering_state_clone(arena, &state->rendering),
        .topology = state->topology,
        .patch_control_points = state->patch_control_points,
        .rasterization = state->rasterization,
        .depth = is_depth_attached ? state->depth : (GirDepthState){0},
        .stencil = is_stencil_attached ? state->stencil : (GirStencilState){0},
        .viewport_count = count,
        .dynamic = state->dynamic,
        .specialization = gir_specialization_clone(arena, &state->specialization),
    };
    for (u32 i = 0; i < state->rendering.color_formats.len; ++i) {
        const GirColorBlendState blend =
            i < state->blend.len ? state->blend.data[i] : GIR_COLOR_BLEND_OFF;
        gir_array_push(arena, &pipeline_state->blend, blend);
    }

    *values = (GirDynamicValues){
        .push_constants = gir_push_constants_clone(arena, &state->push_constants)
    };
    const GIR_BOOL is_viewport_dynamic = (state->dynamic & GIR_DYNAMIC_STATE_VIEWPORT) != 0;
    const GIR_BOOL is_scissor_dynamic = (state->dynamic & GIR_DYNAMIC_STATE_SCISSOR) != 0;
    for (u32 i = 0; i < count; ++i) {
        const GirViewport viewport =
            i < state->viewports.len ? state->viewports.data[i] : GIR_VIEWPORT_FRAMEBUFFER;
        const GirRect2DSpec scissor =
            i < state->scissors.len ? state->scissors.data[i] : gir_rect2d_framebuffer();
        if (is_viewport_dynamic) {
            gir_array_push(arena, &values->viewports, viewport);
        } else {
            gir_array_push(arena, &pipeline_state->viewports, gir_viewport_resolve(&viewport, area));
        }

        if (is_scissor_dynamic) {
            gir_array_push(arena, &values->scissors, scissor);
        } else {
            gir_array_push(arena, &pipeline_state->scissors, gir_rect2d_resolve(scissor, area));
        }
    }
}
