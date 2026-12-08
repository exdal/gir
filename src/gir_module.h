#ifndef GIR_MODULE_H
#define GIR_MODULE_H

#include "gir/gir_ir.h"
#include "gir_program.h"
#include "gir_table.h"

#include <string.h>

typedef struct GirModule GirModule;
struct GirModule {
    Arena *arena;
    GIR_MAP(GirConstant, GirInstrId) constants;
    GIR_MAP(GirType, GirInstrId) types;
    GIR_VEC(GirIR) instructions;
    GIR_VEC(GirVariable) variables;
    GIR_SET(char *) strings;
};

typedef struct GirBufferInfo GirBufferInfo;
struct GirBufferInfo {
    u64 size;
    u32 usage;
    GirMemoryLocation location;
    const char *name;
};

GirModule *gir_module_new(void);
void gir_module_free(GirModule *module);
const GirIR *gir_module_get(const GirModule *module, GirInstrId id);
// Returns NULL for invalid or cyclic value dependencies, duplicate labels, or missing targets.
GirProgram *gir_module_compile(const GirModule *module, usize roots_len, const GirInstrId *roots);
GirInstrId gir_module_emit(GirModule *module, GirIR ir);
GirInstrId gir_module_emit_phi(GirModule *module, u32 incoming_len, const GirPhiIncoming *incoming);
GirStringId gir_module_intern_string(GirModule *module, const char *str);
const char *gir_module_get_string(const GirModule *module, GirStringId id);
GirInstrId gir_module_lower_type(GirModule *module, GirType type);
GirInstrId gir_module_lower_constant(GirModule *module, GirConstant constant);
GirInstrId gir_module_lower_i32(GirModule *module, i32 value);
GirInstrId gir_module_lower_u32(GirModule *module, u32 value);
GirInstrId gir_module_lower_u64(GirModule *module, u64 value);
GirInstrId gir_module_lower_access(GirModule *module, GirAccess access);
GirInstrId gir_module_lower_str(GirModule *module, const char *str);
GirInstrId gir_module_lower_noop(GirModule *module);
GirInstrId gir_module_lower_array(
    GirModule *module, GirInstrId ty, u32 elements_len, const GirInstrId *elements
);
GirInstrId gir_module_lower_index(GirModule *module, GirInstrId array, GirInstrId index);
GirInstrId gir_module_lower_variable(GirModule *module, u32 slot, GirType kind, const char *name);
GirInstrId gir_module_transient_buffer(GirModule *module, GirBufferInfo info);
// Returns dst when either operand is invalid or all copy regions are empty.
GirInstrId gir_module_copy_buffer(
    GirModule *module, GirInstrId src, GirInstrId dst, u32 regions_len, const GirBufferCopy *regions
);
// Use GIR_WHOLE_SIZE to fill from offset to the end of the buffer in 32-bit words.
// Returns buffer when it does not refer to a buffer resource.
GirInstrId
gir_module_fill_buffer(GirModule *module, GirInstrId buffer, u32 data, u64 offset, u64 size);
GirInstrId gir_module_lower_export(
    GirModule *module, GirInstrId resource, GirInstrId access, GirDomainFlag dst_domain
);
GirInstrId gir_module_lower_return(GirModule *module);
GirInstrId gir_module_lower_label(GirModule *module, GirInstrId label);
GirInstrId gir_module_lower_selection_merge(GirModule *module, GirInstrId merge);
GirInstrId gir_module_lower_branch(GirModule *module, GirInstrId target);
GirInstrId gir_module_lower_branch_conditional(
    GirModule *module, GirInstrId condition, GirInstrId merge, GirInstrId true_label,
    GirInstrId false_label
);

static inline u64
gir_constant_table_hash(const GirConstant constant) {
    return gir_hash_bytes(GIR_HASH_SEED, &constant, sizeof constant);
}

static inline u64
gir_type_table_hash(GirType type) {
    return (u64)type;
}

static inline u64
string_table_hash(const char *str) {
    return gir_hash_bytes(GIR_HASH_SEED, str, strlen(str) + 1);
}

#endif
