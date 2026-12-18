#ifndef GIR_PROGRAM_H
#define GIR_PROGRAM_H

#include "base/gir_map.h"
#include "gir/gir_module.h"
#include "ir/gir_ir.h"

struct GirProgram {
    Arena *arena;
    GirModule *ir;
    GirPipelineBindings pipelines;
    const GirValueId *instructions;
    usize instructions_len;
    GirMap labels;
    GirMap write_types;
    GirMap write_accesses;
};

typedef struct GirBatch GirBatch;
struct GirBatch {
    u32 index;
    GirDomainFlag domain;
};

static inline u64
gir_batch_pack(GirBatch batch) {
    return ((u64)batch.index << 32) | (u32)batch.domain;
}

static inline GirBatch
gir_batch_unpack(u64 packed) {
    return (GirBatch){.index = (u32)(packed >> 32), .domain = (GirDomainFlag)(u32)packed};
}

const GirIR *gir_program_get(const GirProgram *program, GirValueId id);
GIR_BOOL gir_program_write_access(const GirProgram *program, GirValueId id, GirAccess *access);
GIR_BOOL
gir_program_write_type(const GirProgram *program, GirValueId id, GirDescriptorType *type);
// Maps the id of the first instruction of each scheduled command to its GirBatch.
GIR_BOOL
gir_program_schedule(GirProgram *program, GirModule *module, Arena *arena, GirMap *batches);
GIR_BOOL gir_program_sync(GirProgram *program, GirModule *module, const GirMap *batches);
void gir_program_fold_clears(GirProgram *program, GirModule *module);
void gir_program_simplify_cfg(GirProgram *program, GirModule *module);
void gir_program_schedule_barriers(GirProgram *program, const GirModule *module);
void gir_program_fold_barriers(GirProgram *program, GirModule *module);
void gir_program_normalize_barriers(GirProgram *program, GirModule *module);
GIR_BOOL gir_program_analyze(
    GirProgram *program, const GirModule *module, const GirPipelineBindings *pipelines
);

// Pass GIR_NULLPTR for index to test whether the label exists.
GIR_BOOL gir_program_label_index(const GirProgram *program, GirLabelId label, u32 *index);

#endif
