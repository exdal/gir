#ifndef GIR_IR_H
#define GIR_IR_H

#include "gir/gir_access.h"
#include "gir/gir_common.h"
#include "gir/gir_geom.h"

typedef u32 GirInstrId;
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
    GIR_TYPE_NONE,
    GIR_TYPE_BOOL,
    GIR_TYPE_I32,
    GIR_TYPE_U32,
    GIR_TYPE_I64,
    GIR_TYPE_U64,
    GIR_TYPE_SIZE,
    GIR_TYPE_EXTENT_2D,
    GIR_TYPE_EXTENT_3D,
    GIR_TYPE_STRING,
    GIR_TYPE_BUFFER,
};

typedef enum GirMemoryLocation GirMemoryLocation;
enum GirMemoryLocation {
    GIR_MEMORY_GPU_ONLY,
    GIR_MEMORY_CPU_TO_GPU,
    GIR_MEMORY_GPU_TO_CPU,
};

typedef struct GirConstructBuffer GirConstructBuffer;
struct GirConstructBuffer {
    GirInstrId size;
    GirInstrId initial_access;
    GirStringId name;
    u32 usage;
    GirMemoryLocation location;
};

typedef struct GirBufferCopy GirBufferCopy;
struct GirBufferCopy {
    u64 src_offset;
    u64 dst_offset;
    u64 size;
};

typedef struct GirCopyBuffer GirCopyBuffer;
struct GirCopyBuffer {
    GirInstrId src;
    GirInstrId dst;
    u32 regions_len;
    const GirBufferCopy *regions;
};

#define GIR_WHOLE_SIZE (~(u64)0)

typedef struct GirFillBuffer GirFillBuffer;
struct GirFillBuffer {
    GirInstrId buffer;
    u32 data;
    u64 offset;
    u64 size;
};

typedef struct GirArray GirArray;
struct GirArray {
    GirInstrId ty;
    u32 elements_len;
    GirInstrId *elements;
};

typedef struct GirIndex GirIndex;
struct GirIndex {
    GirInstrId array;
    GirInstrId index;
};

typedef struct GirVariable GirVariable;
struct GirVariable {
    u32 slot;
    GirType kind;
    GirStringId name;
};

typedef struct GirPhiIncoming GirPhiIncoming;
struct GirPhiIncoming {
    GirInstrId value;
    GirInstrId label;
};

typedef struct GirPhi GirPhi;
struct GirPhi {
    u32 incoming_len;
    GirPhiIncoming *incoming;
};

typedef struct GirSelectionMerge GirSelectionMerge;
struct GirSelectionMerge {
    GirInstrId merge;
};

typedef struct GirBranch GirBranch;
struct GirBranch {
    GirInstrId target;
};

typedef struct GirBranchConditional GirBranchConditional;
struct GirBranchConditional {
    GirInstrId condition;
    GirInstrId merge;
    GirInstrId true_label;
    GirInstrId false_label;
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
        GirInstrId forwards;
        GirInstrId element;
    };
};

GirUnderlying gir_underlying_base(void);
GirUnderlying gir_underlying_forwards(GirInstrId value);
GirUnderlying gir_underlying_element(GirInstrId value);
GirUnderlying gir_underlying_none(void);

typedef struct GirExport GirExport;
struct GirExport {
    GirInstrId resource;
    GirInstrId access;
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
    // Resources
    GIR_IR_CONSTRUCT_BUFFER,
    // Transfer
    GIR_IR_COPY_BUFFER,
    GIR_IR_FILL_BUFFER,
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
        GirInstrId label;
        GirPhi phi;
        GirSelectionMerge selection_merge;
        GirBranch branch;
        GirBranchConditional branch_conditional;
        GirConstructBuffer construct_buffer;
        GirCopyBuffer copy_buffer;
        GirFillBuffer fill_buffer;
    };
};

GirUnderlying gir_underlying(const GirIR *ir);

#endif
