#ifndef GIR_REFLECTION_H
#define GIR_REFLECTION_H

#include "base/gir_arena.h"
#include "gir/gir_driver.h"
#include "gir/gir_pipeline.h"

// a pipeline's interface, merged from its shaders' reflection
typedef struct GirPipelineReflection GirPipelineReflection;
struct GirPipelineReflection {
    // never null, with stages and access filled in and the bindless set left out
    u32 bindings_len;
    GirDescriptorBinding *bindings;
    u32 push_constant_size;
    // the info's own layout, or the vertex shader's inputs packed into binding 0
    u32 vertex_bindings_len;
    GirVertexBinding *vertex_bindings;
    u32 vertex_attributes_len;
    GirVertexAttribute *vertex_attributes;
    // the compute stage's, else the task stage's, else the mesh stage's
    u32 local_size[3];
    u32 local_size_spec_mask;
    u32 local_size_spec_ids[3];
};

// GIR_ERROR_INVALID_PIPELINE when the shaders disagree, and the arrays live in arena
GirResult
gir_merge_reflection(Arena *arena, const GirPipelineInfo *info, GirPipelineReflection *out);

#endif
