#include "gir/gir_geom.h"

#include <string.h>

static u32
gir_f32_bits(float f) {
    u32 bits;
    memcpy(&bits, &f, sizeof(bits));
    return bits;
}

GirRect2DSpec
gir_rect2d_framebuffer(void) {
    return (GirRect2DSpec){
        .kind = GIR_RECT2D_FRAMEBUFFER,
    };
}

GirRect2DSpec
gir_rect2d_absolute(i32 x, i32 y, u32 width, u32 height) {
    return (GirRect2DSpec){
        .kind = GIR_RECT2D_ABSOLUTE,
        .data = {.absolute = {.rect = {.x = x, .y = y, .width = width, .height = height}}},
    };
}

GirRect2DSpec
gir_rect2d_relative(float x, float y, float width, float height) {
    return (GirRect2DSpec){
        .kind = GIR_RECT2D_RELATIVE,
        .data = {.relative = {.x = x, .y = y, .width = width, .height = height}},
    };
}

GirRect2D
gir_rect2d_resolve(GirRect2DSpec spec, GirRect2D area) {
    switch (spec.kind) {
    case GIR_RECT2D_FRAMEBUFFER: return area;
    case GIR_RECT2D_ABSOLUTE: return spec.data.absolute.rect;
    case GIR_RECT2D_RELATIVE: {
        GirRect2DRelative rel = spec.data.relative;
        return (GirRect2D){
            .x = area.x + (i32)((float)area.width * rel.x),
            .y = area.y + (i32)((float)area.height * rel.y),
            .width = (u32)((float)area.width * rel.width),
            .height = (u32)((float)area.height * rel.height),
        };
    }
    }

    return area;
}

GirRect2DKey
gir_rect2d_key(GirRect2DSpec spec) {
    switch (spec.kind) {
    case GIR_RECT2D_FRAMEBUFFER: {
        return (GirRect2DKey){
            .kind = 0,
            .values = {0, 0, 0, 0},
        };
    }
    case GIR_RECT2D_ABSOLUTE: {
        GirRect2D rect = spec.data.absolute.rect;
        return (GirRect2DKey){
            .kind = 1,
            .values = {(u32)rect.x, (u32)rect.y, rect.width, rect.height},
        };
    }
    case GIR_RECT2D_RELATIVE: {
        GirRect2DRelative rel = spec.data.relative;
        return (GirRect2DKey){
            .kind = 2,
            .values = {
                gir_f32_bits(rel.x),
                gir_f32_bits(rel.y),
                gir_f32_bits(rel.width),
                gir_f32_bits(rel.height)
            },
        };
    }
    }

    return (GirRect2DKey){0, {0, 0, 0, 0}};
}
