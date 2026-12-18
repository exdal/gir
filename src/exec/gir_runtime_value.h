#ifndef GIR_RUNTIME_VALUE_H
#define GIR_RUNTIME_VALUE_H

#include "gir/gir_access.h"
#include "gir/gir_common.h"
#include "gir/gir_driver.h"
#include "gir/gir_geom.h"
#include "gir/gir_types.h"

enum GirRuntimeValueKind {
    GIR_RUNTIME_VALUE_NONE,
    GIR_RUNTIME_VALUE_BOOL,
    GIR_RUNTIME_VALUE_I32,
    GIR_RUNTIME_VALUE_U32,
    GIR_RUNTIME_VALUE_U64,
    GIR_RUNTIME_VALUE_EXTENT_2D,
    GIR_RUNTIME_VALUE_EXTENT_3D,
    GIR_RUNTIME_VALUE_CLEAR,
    GIR_RUNTIME_VALUE_ACCESS,
    GIR_RUNTIME_VALUE_STRING,
    GIR_RUNTIME_VALUE_BUFFER,
    GIR_RUNTIME_VALUE_IMAGE,
    GIR_RUNTIME_VALUE_ARRAY,
    GIR_RUNTIME_VALUE_REFERENCE,
    GIR_RUNTIME_VALUE_CALLBACK,
    GIR_RUNTIME_VALUE_BYTES,
    GIR_RUNTIME_VALUE_SWAPCHAIN,
    GIR_RUNTIME_VALUE_QUERY_POOL,
    GIR_RUNTIME_VALUE_ACCELERATION_STRUCTURE_BUILDS,
};
typedef enum GirRuntimeValueKind GirRuntimeValueKind;

typedef struct GirRuntimeValue GirRuntimeValue;
struct GirRuntimeValue {
    GirRuntimeValueKind kind;
    union {
        GIR_BOOL flag;
        i32 i32;
        u32 u32;
        u64 u64;
        GirExtent2D extent2d;
        GirExtent3D extent3d;
        GirClearValue clear;
        GirAccess access;
        const char *string;
        GirBuffer buffer;
        GirImageView image;
        struct {
            const GirValueId *elements;
            u32 len;
        } array;
        GirValueId reference;
        struct {
            GirCallbackFn fn;
            void *user;
        } callback;
        struct {
            const u8 *data;
            u32 size;
        } bytes;
        struct {
            GirExternalSwapchain external;
            GirExtent2D extent;
        } swapchain;
        GirQueryPool query_pool;
        struct {
            const void *data;
            u32 len;
        } builds;
    };
};

#endif
