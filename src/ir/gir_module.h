#ifndef GIR_MODULE_PRIVATE_H
#define GIR_MODULE_PRIVATE_H

#include "base/gir_array.h"
#include "base/gir_map.h"
#include "gir/gir_module.h"
#include "ir/gir_ir.h"
#include "ir/gir_pipeline_state.h"

typedef struct GirVariableValue GirVariableValue;
struct GirVariableValue {
    union {
        GIR_BOOL flag;
        i32 i32;
        u32 u32;
        GirExtent2D extent2d;
        GirExtent3D extent3d;
        GirClearValue clear;
        struct {
            GirExternalSwapchain external;
            GirExtent2D extent;
        } swapchain;
        struct {
            GirCallbackFn fn;
            void *user;
        } callback;
        u8 *bytes;
        GirBuffer buffer;
        GirImage image;
        GirQueryPool query_pool;
        struct {
            const void *data;
            u32 len;
        } builds;
    };
};

typedef struct GirVariableDecl GirVariableDecl;
struct GirVariableDecl {
    GirVariableKind kind;
    const char *name;
    GirVariableValue value;
    GirValueId id;
    // the construct a buffer or image variable fills in
    GirValueId resource;
    // only scalars and callbacks have a value before the program is given one
    GIR_BOOL is_bound;
};

typedef struct GirSelectionLabels GirSelectionLabels;
struct GirSelectionLabels {
    GirLabelId merge;
    GirLabelId true_label;
    GirLabelId false_label;
};

typedef struct GirSelection GirSelection;
struct GirSelection {
    GirSelectionLabels labels;
    GIR_BOOL is_else;
    GirLabelId taken_block;
    u32 taken_len;
    const GirValueId *taken;
};

typedef GIR_ARRAY(GirIR) GirIRArray;
typedef GIR_ARRAY(GirResourceResolution) GirResolutionArray;
typedef GIR_ARRAY(GirVariableDecl) GirVariableArray;
typedef GIR_ARRAY(GirSelection) GirSelectionArray;
typedef GIR_ARRAY(GirLabelId) GirLabelArray;
typedef GIR_ARRAY(GirValueId) GirValueArray;
typedef GIR_ARRAY(const char *) GirStringArray;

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
    GIR_BOOL is_late_area;
};

struct GirModule {
    Arena *arena;
    GirIRArray instructions;
    GirResolutionArray resolutions;
    GirVariableArray variables;
    GirSelectionArray selections;
    GirValueArray kept;
    GirStringArray strings;
    GirMap string_ids;
    GirMap constants;
    GirMap types;
    GirOngoingPass pass;
    GirLabelId label_count;
    GirLabelId current_block;
    GirLabelArray blocks;
    GirLabelArray instruction_block;
    GIR_BOOL is_block_terminated;
};

const GirIR *gir_module_get(const GirModule *module, GirValueId id);
GirValueId gir_module_emit(GirModule *module, GirIR ir);
GirValueId gir_module_emit_phi(GirModule *module, u32 incoming_len, const GirPhiIncoming *incoming);
GirStringId gir_module_intern_string(GirModule *module, const char *str);
const char *gir_module_get_string(const GirModule *module, GirStringId id);

GirValueId gir_module_lower_type(GirModule *module, GirType type);
GirValueId gir_module_lower_buffer_type(GirModule *module);
GirValueId gir_module_lower_constant(GirModule *module, GirConstant constant);
GirValueId gir_module_lower_i32(GirModule *module, i32 value);
GirValueId gir_module_lower_u32(GirModule *module, u32 value);
GirValueId gir_module_lower_u64(GirModule *module, u64 value);
GirValueId gir_module_lower_extent_3d(GirModule *module, GirExtent3D value);
GirValueId gir_module_lower_str(GirModule *module, const char *str);
GirValueId gir_module_lower_access(GirModule *module, GirAccess access);
GirValueId gir_module_lower_clear(GirModule *module, const GirClearValue *value);
GirValueId gir_module_lower_name(GirModule *module, const char *name);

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
GIR_BOOL gir_module_extent_2d(const GirModule *module, GirValueId id, GirExtent2D *extent);
GirValueId gir_module_lower_count(GirModule *module, GirCount count);

const GirDescriptorBinding *
gir_pipeline_bindings_get(const GirPipelineBindings *pipelines, GirPipelineId pipeline, u32 *len);
GIR_BOOL gir_pipeline_bindings_bindless_set(
    const GirPipelineBindings *pipelines, GirPipelineId pipeline, u32 *set
);

// Closes a pass that is still open, as recording something that cannot sit inside one does.
void gir_module_expect_no_open_pass(GirModule *module, const char *when);

const GirAttachment *gir_module_lower_attachments(
    GirModule *module, const GirResourceAccess *attachments, u32 attachments_len, u32 *lowered_len
);

GirValueId gir_module_lower_array(
    GirModule *module, GirValueId ty, u32 elements_len, const GirValueId *elements
);
GirValueId gir_module_lower_index(GirModule *module, GirValueId array, GirValueId index);
GirValueId gir_module_declare_var(
    GirModule *module, GirVariableKind kind, const char *name, const GirVariableValue *initial
);
GirLabelId gir_module_block_of(const GirModule *module, GirValueId id);
GirLabelId gir_module_declare_label(GirModule *module);
void gir_module_place_label(GirModule *module, GirLabelId label);
GirSelectionLabels gir_module_open_selection(GirModule *module, GirValueId condition);
void gir_module_close_arm(GirModule *module, GirLabelId merge);
GirValueId gir_module_phi(
    GirModule *module, GirValueId taken, GirLabelId taken_block, GirValueId skipped,
    GirLabelId skipped_block
);
GirValueId gir_module_lower_return(GirModule *module);
GirValueId gir_module_lower_label(GirModule *module, GirLabelId label);
GirValueId gir_module_lower_selection_merge(GirModule *module, GirLabelId merge);
GirValueId gir_module_lower_branch(GirModule *module, GirLabelId target);
GirValueId gir_module_lower_branch_conditional(
    GirModule *module, GirValueId condition, GirLabelId true_label, GirLabelId false_label
);

#endif
