#ifndef GIR_IR_H
#define GIR_IR_H

#include "gir/gir_access.h"
#include "gir/gir_common.h"

enum {
    GIR_CONST_I32,
    GIR_CONST_U32,
    GIR_CONST_I64,
    GIR_CONST_U64,
    GIR_CONST_ACCESS,
};

typedef union GirConstant GirConstant;
union GirConstant {
    i32 i32;
    u32 u32;
    i64 i64;
    u64 u64;
    GirAccess access;
};

#endif
