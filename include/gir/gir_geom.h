#ifndef GIR_GEOM_H
#define GIR_GEOM_H

#include "gir/gir_common.h"

GIR_EXTERN_C_BEGIN

typedef struct GirExtent2D GirExtent2D;
struct GirExtent2D {
    u32 width;
    u32 height;
};

typedef struct GirExtent3D GirExtent3D;
struct GirExtent3D {
    u32 width;
    u32 height;
    u32 depth;
};

typedef struct GirRect2D GirRect2D;
struct GirRect2D {
    i32 x;
    i32 y;
    u32 width;
    u32 height;
};

enum GirRect2DKind {
    GIR_RECT2D_FRAMEBUFFER,
    GIR_RECT2D_ABSOLUTE,
    GIR_RECT2D_RELATIVE,
};
typedef enum GirRect2DKind GirRect2DKind;

typedef struct GirRect2DAbsolute GirRect2DAbsolute;
struct GirRect2DAbsolute {
    GirRect2D rect;
};

typedef struct GirRect2DRelative GirRect2DRelative;
struct GirRect2DRelative {
    f32 x;
    f32 y;
    f32 width;
    f32 height;
};

typedef struct GirRect2DSpec GirRect2DSpec;
struct GirRect2DSpec {
    GirRect2DKind kind;
    union {
        GirRect2DAbsolute absolute;
        GirRect2DRelative relative;
    } data;
};

typedef struct GirRect2DKey GirRect2DKey;
struct GirRect2DKey {
    u8 kind;
    u32 values[4];
};

GirRect2DSpec gir_rect2d_framebuffer(void);
GirRect2DSpec gir_rect2d_absolute(i32 x, i32 y, u32 width, u32 height);
GirRect2DSpec gir_rect2d_relative(f32 x, f32 y, f32 width, f32 height);
GirRect2D gir_rect2d_resolve(GirRect2DSpec spec, GirRect2D area);
GirRect2DKey gir_rect2d_key(GirRect2DSpec spec);

GIR_EXTERN_C_END

#endif
