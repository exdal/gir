#ifndef GIR_RUNTIME_VALUE_H
#define GIR_RUNTIME_VALUE_H

#include "gir/gir_common.h"
#include "gir/gir_geom.h"
#include "gir/gir_ir.h"

typedef struct GirRuntimeValue GirRuntimeValue;
struct GirRuntimeValue {
    GirType kind;
    GirInstrId reference;
    union {
        GIR_BOOL bool;
        i32 i32;
        u32 u32;
        i64 i64;
        u64 u64;
        usize size;
        GirExtent2D extent2d;
        GirExtent3D extent3d;
        GirStringId string;
    };
};

#endif
