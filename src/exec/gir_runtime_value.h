#ifndef GIR_RUNTIME_VALUE_H
#define GIR_RUNTIME_VALUE_H

#include "gir/gir_access.h"
#include "gir/gir_common.h"
#include "gir/gir_driver.h"
#include "gir/gir_geom.h"
#include "gir/gir_types.h"

enum GirRuntimeValueKind {
    GIR_RUNTIME_VALUE_NONE,
    GIR_RUNTIME_VALUE_ACCESS,
    GIR_RUNTIME_VALUE_BUFFER,
    GIR_RUNTIME_VALUE_IMAGE,
    GIR_RUNTIME_VALUE_ARRAY,
    GIR_RUNTIME_VALUE_REFERENCE,
    GIR_RUNTIME_VALUE_QUERY_POOL,
};
typedef enum GirRuntimeValueKind GirRuntimeValueKind;

typedef struct GirRuntimeValue GirRuntimeValue;
struct GirRuntimeValue {
    GirRuntimeValueKind kind;
    union {
        GirAccess access;
        GirBuffer buffer;
        GirImageView image;
        struct {
            const GirValueId *elements;
            u32 len;
        } array;
        GirValueId reference;
        GirQueryPool query_pool;
    };
};

#endif
