#ifndef GIR_MODULE_H
#define GIR_MODULE_H

#include "gir/gir_ir.h"
#include "gir_table.h"

typedef struct GirModule GirModule;
struct GirModule {
    Arena *arena;
    GIR_MAP(GirConstant, GirValueId) constants;
    GIR_MAP(GirType, GirValueId) types;
    GIR_VEC(GirIR) instructions;
};

GirModule *gir_module_new(void);
void gir_module_free(GirModule *module);
const GirIR *gir_module_get(const GirModule *module, GirValueId id);
GirValueId gir_module_emit(GirModule *module, GirIR ir);
GirValueId gir_module_emit_phi(GirModule *module, u32 incoming_len, const GirPhiIncoming *incoming);
GirValueId gir_module_lower_type(GirModule *module, GirType type);
GirValueId gir_module_lower_constant(GirModule *module, GirConstant constant);
GirValueId gir_module_lower_i32(GirModule *module, i32 value);
GirValueId gir_module_lower_u32(GirModule *module, u32 value);
GirValueId gir_module_lower_u64(GirModule *module, u64 value);
GirValueId gir_module_lower_access(GirModule *module, GirAccess access);
GirValueId gir_module_lower_noop(GirModule *module);
GirValueId gir_module_lower_array(
    GirModule *module, GirValueId ty, u32 elements_len, const GirValueId *elements
);
GirValueId gir_module_lower_index(GirModule *module, GirValueId array, GirValueId index);
GirValueId gir_module_lower_variable(GirModule *module, u32 slot, GirType kind, GirValueId name);
GirValueId gir_module_lower_export(
    GirModule *module, GirValueId resource, GirValueId access, GirDomainFlag dst_domain
);
GirValueId gir_module_lower_return(GirModule *module);
GirValueId gir_module_lower_label(GirModule *module, GirValueId label);
GirValueId gir_module_lower_selection_merge(GirModule *module, GirValueId merge);
GirValueId gir_module_lower_branch(GirModule *module, GirValueId target);
GirValueId gir_module_lower_branch_conditional(
    GirModule *module, GirValueId condition, GirValueId merge, GirValueId true_label,
    GirValueId false_label
);

static inline u64
gir_constant_table_hash(const GirConstant constant) {
    return gir_hash_bytes(GIR_HASH_SEED, &constant, sizeof constant);
}

static inline u64
gir_type_table_hash(GirType type) {
    return (u64)type;
}

#endif
