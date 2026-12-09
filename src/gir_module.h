#ifndef GIR_MODULE_PRIVATE_H
#define GIR_MODULE_PRIVATE_H

#include "gir/gir_module.h"
#include "gir_array.h"
#include "gir_ir.h"
#include "gir_map.h"
#include "gir_program.h"

typedef struct GirVariableSlot GirVariableSlot;
struct GirVariableSlot {
    GirVariableKind kind;
    GirValueId id;
    GirExternalSwapchain swapchain;
    GirExtent2D extent;
};

typedef GIR_ARRAY(GirIR) GirIRArray;
typedef GIR_ARRAY(GirResourceResolution) GirResolutionArray;
typedef GIR_ARRAY(GirVariableSlot) GirVariableArray;
typedef GIR_ARRAY(GirValueId) GirValueArray;
typedef GIR_ARRAY(const char *) GirStringArray;

struct GirModule {
    Arena *arena;
    GirIRArray instructions;
    GirResolutionArray resolutions;
    GirVariableArray variables;
    GirValueArray kept;
    GirStringArray strings;
    GirMap string_ids;
    GirMap constants;
    GirMap types;
};

const GirIR *gir_module_get(const GirModule *module, GirValueId id);
GirValueId gir_module_emit(GirModule *module, GirIR ir);
GirValueId gir_module_emit_phi(GirModule *module, u32 incoming_len, const GirPhiIncoming *incoming);
GirStringId gir_module_intern_string(GirModule *module, const char *str);
const char *gir_module_get_string(const GirModule *module, GirStringId id);

GirValueId gir_module_lower_type(GirModule *module, GirType type);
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

GirValueId gir_module_lower_array(
    GirModule *module, GirValueId ty, u32 elements_len, const GirValueId *elements
);
GirValueId gir_module_lower_index(GirModule *module, GirValueId array, GirValueId index);
GirValueId gir_module_declare_var(GirModule *module, GirVariableKind kind, const char *name);
GirValueId gir_module_lower_return(GirModule *module);
GirValueId gir_module_lower_label(GirModule *module, GirLabelId label);
GirValueId gir_module_lower_selection_merge(GirModule *module, GirLabelId merge);
GirValueId gir_module_lower_branch(GirModule *module, GirLabelId target);
GirValueId gir_module_lower_branch_conditional(
    GirModule *module, GirValueId condition, GirLabelId true_label, GirLabelId false_label
);

#endif
