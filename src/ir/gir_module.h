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
typedef GIR_ARRAY(u32) GirU32Array;
typedef GIR_ARRAY(GirResourceAccess) GirResourceAccessArray;
typedef GIR_ARRAY(GirSyncPoint) GirSyncPointArray;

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

enum GirHandleFlag {
    // a root whose final contents are seen after the frame: imported, or a swapchain image
    GIR_HANDLE_EXTERNAL = 1 << 0,
    GIR_HANDLE_WRITTEN = 1 << 1,
    GIR_HANDLE_EXPORTED = 1 << 2,
    GIR_HANDLE_KEPT = 1 << 3,
};
typedef enum GirHandleFlag GirHandleFlag;

// a root's tip is its latest write
// a handle lowers to the tip if written through it, else to a view made once per tip
typedef struct GirHandle GirHandle;
struct GirHandle {
    // a root's construct or swapchain image, a view's VIEW
    GirValueId id;
    // the index of the root in the module's handles, a root's own
    u32 root;
    GirValueId tip;
    GirValueId tip_handle;
    GirValueId lowered_tip;
    GirValueId lowered;
    u32 flags;
};

// a write of acceleration structure properties into a query pool, which the IR does not version
typedef struct GirPoolWrite GirPoolWrite;
struct GirPoolWrite {
    GirValueId write;
    u32 pool;
};

typedef GIR_ARRAY(GirHandle) GirHandleArray;
typedef GIR_ARRAY(GirPoolWrite) GirPoolWriteArray;

struct GirModule {
    Arena *arena;
    GirIRArray instructions;
    GirResolutionArray resolutions;
    GirValueArray kept;
    GirMap constants;
    GirMap types;
    GirOngoingPass pass;
    // public layer state, see gir_frontend.c
    // handle_of maps an instruction id to a handle index or GIR_INVALID_VALUE
    GirHandleArray handles;
    GirU32Array handle_of;
    // an import's identifying fields to the handle the first such import made
    GirMap imports;
    GirValueArray exports;
    GirPoolWriteArray pool_writes;
    // what the open pass declared, as handles in declaration order, and room to lower it in
    GirResourceAccessArray pass_handles;
    GirResourceAccessArray pass_lowered;
    GirValueArray pass_results;
    // a begin to its end, dropped whole by an error inside it
    GIR_BOOL is_in_pass;
    GIR_BOOL is_pass_dropped;
    GirPassKind pass_kind;
    // each dropped a call or a pass
    u32 errors;
    // what gir_after gave, the highest per queue, which is payload and not part of the shape
    GirSyncPointArray waits;
    // the last instruction emitted, when it is a command gir_with_domain can move
    GIR_BOOL has_command;
    GirValueId command;
    // the context that owns the module and keeps it across resets, null for a module of its own
    struct GirContext *context;
};

// reports a pass never ended and not yet dropped, which compiling leaves out
GIR_BOOL gir_module_has_unended_pass(const GirModule *module);

// the module owns the arena, which gir_module_free releases
GirModule *gir_module_new_in(Arena *arena);
// keeps the arena, so ids and pointers from before are void
void gir_module_reset(GirModule *module);

// image with the defaults an import fills in for a zero depth and sample count
GirImage gir_image_with_defaults(const GirImage *image);

// ascending id order: exports, final values of written externals, kept roots, and query pool writes
GirValueArray gir_module_roots(const GirModule *module, Arena *arena);

const GirIR *gir_module_get(const GirModule *module, GirValueId id);
GirValueId gir_module_emit(GirModule *module, GirIR ir);
// an arena copy of name, GIR_NULLPTR for a null or empty one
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

// prints the error and drops the call, or the pass it is in
void gir_frontend_error(GirModule *module, const char *format, ...);

// closes a pass that is still open, as recording something that cannot sit inside one does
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
