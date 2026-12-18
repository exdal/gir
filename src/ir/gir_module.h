#ifndef GIR_MODULE_PRIVATE_H
#define GIR_MODULE_PRIVATE_H

#include "base/gir_array.h"
#include "base/gir_map.h"
#include "gir/gir_module.h"
#include "ir/gir_ir.h"
#include "ir/gir_pipeline_state.h"

typedef GIR_ARRAY(GirIR) GirIRArray;
typedef GIR_ARRAY(GirResourceResolution) GirResolutionArray;
typedef GIR_ARRAY(GirValueId) GirValueArray;

enum GirPassKind {
    GIR_PASS_KIND_RENDERING,
    GIR_PASS_KIND_COMPUTE,
};
typedef enum GirPassKind GirPassKind;

typedef struct GirOngoingPass GirOngoingPass;
struct GirOngoingPass {
    GIR_BOOL is_open;
    GirPassKind kind;
    GirValueId begin;
    GirValueId tip;
    GirValueArray resources;
    // what draws and dispatches record from the changes made to the pass so far
    GirPassState state;
    GirPipelineId pipeline;
    GirRect2D area;
};

struct GirModule {
    Arena *arena;
    GirIRArray instructions;
    GirResolutionArray resolutions;
    GirValueArray kept;
    GirMap constants;
    GirMap types;
    GirOngoingPass pass;
};

// Makes a module at the start of arena, a fresh one, which the module then owns: gir_module_free
// releases it.
GirModule *gir_module_new_in(Arena *arena);
// Clears module back to empty and keeps its arena, whose memory the next recording reuses. Ids and
// pointers into the module from before are void.
void gir_module_reset(GirModule *module);

const GirIR *gir_module_get(const GirModule *module, GirValueId id);
GirValueId gir_module_emit(GirModule *module, GirIR ir);
// An arena copy of name, GIR_NULLPTR for a null or empty one.
const char *gir_module_copy_name(GirModule *module, const char *name);

GirValueId gir_module_lower_type(GirModule *module, GirType type);
GirValueId gir_module_lower_buffer_type(GirModule *module);
GirValueId gir_module_lower_constant(GirModule *module, GirConstant constant);
GirValueId gir_module_lower_access(GirModule *module, GirAccess access);

GirAccess gir_module_resolve_access(const GirModule *module, GirValueId id);
GirValueId gir_module_resource_root(const GirModule *module, GirValueId id);
GirSubresource gir_module_resource_range(const GirModule *module, GirValueId id);
const GirIR *gir_module_resolve_resource(const GirModule *module, GirValueId id);
GIR_BOOL gir_module_is_buffer(const GirModule *module, GirValueId id);
GIR_BOOL gir_module_is_image(const GirModule *module, GirValueId id);
void gir_module_resource_elements(GirModule *module, GirValueId id, GirValueArray *elements);
GIR_BOOL gir_module_image_format(
    const GirModule *module, GirValueId id, GirFormat *format, GirSamples *samples
);
GIR_BOOL gir_module_image_extent(const GirModule *module, GirValueId id, GirExtent3D *extent);
GIR_BOOL gir_module_buffer_size(const GirModule *module, GirValueId id, u64 *size);

const GirDescriptorBinding *
gir_pipeline_bindings_get(const GirPipelineBindings *pipelines, GirPipelineId pipeline, u32 *len);
GIR_BOOL gir_pipeline_bindings_bindless_set(
    const GirPipelineBindings *pipelines, GirPipelineId pipeline, u32 *set
);

// Closes a pass that is still open, as recording something that cannot sit inside one does.
void gir_module_expect_no_open_pass(GirModule *module, const char *when);

GirAttachment *gir_module_lower_attachments(
    GirModule *module, const GirResourceAccess *attachments, u32 attachments_len, u32 *lowered_len
);

GirValueId gir_module_lower_array(
    GirModule *module, GirValueId ty, u32 elements_len, const GirValueId *elements
);
GirValueId gir_module_lower_index(GirModule *module, GirValueId array, u32 index);
GirValueId gir_module_lower_return(GirModule *module);

#endif
