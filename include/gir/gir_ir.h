#ifndef GIR_IR_H
#define GIR_IR_H

#include "gir/gir_access.h"
#include "gir/gir_common.h"
#include "gir/gir_geom.h"

typedef u32 GirValueId;
typedef u32 GirStringId;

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
    GIR_CONST_STRING,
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
        GirStringId string;
    };
};

typedef enum GirType GirType;
enum GirType {
    GIR_TYPE_BOOL,
    GIR_TYPE_I32,
    GIR_TYPE_U32,
    GIR_TYPE_I64,
    GIR_TYPE_U64,
    GIR_TYPE_EXTENT_2D,
    GIR_TYPE_EXTENT_3D,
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

typedef struct GirVariable GirVariable;
struct GirVariable {
    u32 slot;
    GirType kind;
    GirValueId name;
};

typedef struct GirPhiIncoming GirPhiIncoming;
struct GirPhiIncoming {
    GirValueId value;
    GirValueId label;
};

typedef struct GirPhi GirPhi;
struct GirPhi {
    u32 incoming_len;
    GirPhiIncoming *incoming;
};

typedef struct GirSelectionMerge GirSelectionMerge;
struct GirSelectionMerge {
    GirValueId merge;
};

typedef struct GirBranch GirBranch;
struct GirBranch {
    GirValueId target;
};

typedef struct GirBranchConditional GirBranchConditional;
struct GirBranchConditional {
    GirValueId condition;
    GirValueId merge;
    GirValueId true_label;
    GirValueId false_label;
};

typedef enum GirUnderlyingObjectKind GirUnderlyingObjectKind;
enum GirUnderlyingObjectKind {
    GIR_UNDERLYING_BASE,
    // The instruction passes the same resource on through this operand.
    GIR_UNDERLYING_FORWARDS,
    GIR_UNDERLYING_ELEMENT,
    GIR_UNDERLYING_NONE,
};

typedef struct GirUnderlyingObject GirUnderlying;
struct GirUnderlyingObject {
    GirUnderlyingObjectKind kind;
    union {
        GirValueId forwards;
        GirValueId element;
    };
};

GirUnderlying gir_underlying_base(void);
GirUnderlying gir_underlying_forwards(GirValueId value);
GirUnderlying gir_underlying_element(GirValueId value);
GirUnderlying gir_underlying_none(void);

typedef struct GirExport GirExport;
struct GirExport {
    GirValueId resource;
    GirValueId access;
    GirDomainFlag dst_domain;
};

typedef enum GirIRKind GirIRKind;
enum GirIRKind {
    // Base nodes
    GIR_IR_NOOP,
    GIR_IR_CONST,
    GIR_IR_TYPE,
    GIR_IR_ARRAY,
    GIR_IR_INDEX,
    GIR_IR_VARIABLE,
    GIR_IR_EXPORT,
    // Control flow
    GIR_IR_RETURN,
    GIR_IR_LABEL,
    GIR_IR_PHI,
    GIR_IR_SELECTION_MERGE,
    GIR_IR_BRANCH,
    GIR_IR_BRANCH_CONDITIONAL,
};

typedef struct GirIR GirIR;
struct GirIR {
    GirIRKind kind;
    union {
        GirConstant constant;
        GirType type;
        GirArray array;
        GirIndex index;
        GirVariable variable;
        GirExport export;
        GirValueId label;
        GirPhi phi;
        GirSelectionMerge selection_merge;
        GirBranch branch;
        GirBranchConditional branch_conditional;
    };
};

GirUnderlying gir_underlying(const GirIR *ir);

#endif
