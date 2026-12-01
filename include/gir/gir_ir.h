#ifndef GIR_IR_H
#define GIR_IR_H

#include "gir/gir_access.h"
#include "gir/gir_common.h"
#include "gir/gir_geom.h"

typedef u32 GirValueId;

typedef enum GirConstantKind GirConstantKind;
enum GirConstantKind {
    GIR_CONST_UNKNOWN,
    GIR_CONST_I32,
    GIR_CONST_U32,
    GIR_CONST_I64,
    GIR_CONST_U64,
    GIR_CONST_ACCESS,
    GIR_CONST_EXTENT_2D,
    GIR_CONST_EXTENT_3D,
};

typedef struct GirConstant GirConstant;
struct GirConstant {
    GirConstantKind kind;
    union {
        i32 i32;
        u32 u32;
        i64 i64;
        u64 u64;
        GirAccess access;
        GirExtent2D extent2d;
        GirExtent3D extent3d;
    };
};

typedef struct GirArray GirArray;
struct GirArray {
    GirValueId ty;
    u32 elements_len;
    GirValueId *elements;
};

typedef struct GirIndex GirIndex;
struct GirIndex {
    GirValueId array;
    GirValueId index;
};

typedef u32 GirLabelId;

typedef struct GirPhiIncoming GirPhiIncoming;
struct GirPhiIncoming {
    GirValueId value;
    GirLabelId label;
};

typedef struct GirPhi GirPhi;
struct GirPhi {
    u32 incoming_len;
    GirPhiIncoming *incoming;
};

typedef struct GirSelectionMerge GirSelectionMerge;
struct GirSelectionMerge {
    GirLabelId merge;
};

typedef struct GirBranch GirBranch;
struct GirBranch {
    GirLabelId target;
};

typedef enum GirIRKind GirIRKind;
enum GirIRKind {
    // Base nodes
    GIR_IR_NOOP,
    GIR_IR_CONST,
    GIR_IR_ARRAY,
    GIR_IR_INDEX,
    // Control flow
    GIR_IR_LABEL,
    GIR_IR_PHI,
    GIR_IR_SELECTION_MERGE,
    GIR_IR_BRANCH,
};

typedef struct GirIR GirIR;
struct GirIR {
    GirIRKind kind;
    union {
        GirConstant constant;
        GirArray array;
        GirIndex index;
        GirLabelId label;
        GirPhi phi;
        GirSelectionMerge selection_merge;
        GirBranch branch;
    };
};

#endif
