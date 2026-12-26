#ifndef GIR_WGSL_H
#define GIR_WGSL_H

#include "base/gir_arena.h"
#include "base/gir_array.h"
#include "gir/gir_pipeline.h"

#include <webgpu/webgpu.h>

// the override the driver adds to scale a vertex shader's clip space y by, see gir_wgsl_rewrite
#define GIR_WGSL_Y_SCALE "gir_y_scale"

typedef struct GirWgslToken GirWgslToken;
struct GirWgslToken {
    enum {
        GIR_WGSL_TOKEN_END,
        GIR_WGSL_TOKEN_NAME,
        GIR_WGSL_TOKEN_NUMBER,
        // one character, so -> is two of them
        GIR_WGSL_TOKEN_SYMBOL,
    } kind;
    u32 start;
    u32 len;
};

// a resource variable, whose entry has no visibility
typedef struct GirWgslBinding GirWgslBinding;
struct GirWgslBinding {
    WGPUBindGroupLayoutEntry entry;
    u32 group;
};

typedef struct GirWgslFunction GirWgslFunction;
struct GirWgslFunction {
    GirShaderStage stage;
    // whether the result is the clip space position itself
    GIR_BOOL is_position;
    // tokens: the name, the first and one past the last of the result type, and the body's braces
    u32 name;
    u32 result;
    u32 result_end;
    u32 body;
    u32 body_end;
};

// a type's name and, for a struct, the member that is the clip space position
typedef struct GirWgslType GirWgslType;
struct GirWgslType {
    u32 name;
    // the first token of what an alias stands for, 0 for a struct
    u32 target;
    // 0 without one
    u32 position;
};

// what the driver needs to know of a module's declarations, which is not enough to validate it
typedef struct GirWgslModule GirWgslModule;
struct GirWgslModule {
    const char *code;
    u32 code_len;
    GIR_ARRAY(GirWgslToken) tokens;
    GIR_ARRAY(GirWgslBinding) bindings;
    GIR_ARRAY(GirWgslFunction) functions;
    GIR_ARRAY(GirWgslType) types;
    // those given with @id
    GIR_ARRAY(u32) override_ids;
    // the var token of each var<immediate>
    GIR_ARRAY(u32) immediates;
    // the immediate_address_space of a requires directive, 0 without one
    u32 immediate_feature;
    // why the parse failed
    const char *error;
};

// code must outlive the module, whose arrays live in arena
GIR_BOOL gir_wgsl_parse(Arena *arena, const char *code, usize code_len, GirWgslModule *module);

const GirWgslBinding *gir_wgsl_find_binding(const GirWgslModule *module, u32 group, u32 binding);
const GirWgslFunction *
gir_wgsl_find_entry(const GirWgslModule *module, GirShaderStage stage, const char *name);

// the code with push constants read from binding 0 of push_group, and with the clip space y that a
// vertex entry returns multiplied by the override GIR_WGSL_Y_SCALE, which is -1 by default
// null when the entry returns no position
const char *gir_wgsl_rewrite(
    Arena *arena, const GirWgslModule *module, const GirWgslFunction *entry, u32 push_group,
    usize *len
);

#endif
