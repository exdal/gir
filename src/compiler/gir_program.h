#ifndef GIR_PROGRAM_H
#define GIR_PROGRAM_H

#include "base/gir_map.h"
#include "gir/gir_module.h"
#include "ir/gir_ir.h"
#include "ir/gir_module.h"

// a clear compile folded into the load op of a rendering pass's attachment
typedef struct GirFoldedClear GirFoldedClear;
struct GirFoldedClear {
    GirValueId begin;
    u32 attachment;
    GirValueId clear;
};

// a pass result compile moved off a folded clear, onto the image the clear wrote
typedef struct GirRewiredResult GirRewiredResult;
struct GirRewiredResult {
    GirValueId result;
    GirValueId resource;
};

typedef GIR_ARRAY(GirFoldedClear) GirFoldedClearArray;
typedef GIR_ARRAY(GirRewiredResult) GirRewiredResultArray;

// what compiling decided, without payload, so it runs on any module of the same shape
struct GirProgram {
    Arena *arena;
    GirPipelineBindings pipelines;
    // the ids in the order they run
    const GirValueId *instructions;
    usize instructions_len;
    // ids below module_len name the module's instructions, the rest the program's own
    u32 module_len;
    // the barriers and queue syncs compile added, own[i] has id module_len + i
    // they name module instructions only
    const GirIR *own;
    u32 own_len;
    // grouped by begin, each begin's in attachment order
    GirFoldedClearArray folded_clears;
    GirRewiredResultArray rewired_results;
    // transient images that pass between queue families, created shared instead of transferred
    GirValueArray concurrent_images;
    // a transient whose first use follows a same shaped one's last use, to the one it follows
    // it takes over that one's image, so a chain of them shares one
    GirMap shared_images;
    GirMap write_types;
    GirMap write_accesses;
};

// what an id resolves to on a module: its remade instruction or the program's own
typedef struct GirProgramView GirProgramView;
struct GirProgramView {
    const GirIR **instructions;
    u32 len;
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

// compiles explicit roots plus kept values, as gir_module_compile does with implicit roots
GirProgram *gir_module_compile_roots(
    const GirModule *module, const GirPipelineBindings *pipelines, usize roots_len,
    const GirValueId *roots
);

// module must have the program's shape, though only the instruction count is checked
GirProgramView gir_program_view(const GirProgram *program, const GirModule *module, Arena *arena);
const GirIR *gir_program_view_get(const GirProgramView *view, GirValueId id);
// folded attachments load what their clears wrote, with each clear's color appended
void gir_program_fold_into(
    Arena *arena, const GirModule *module, GirBeginRendering *begin, const GirFoldedClear *folded,
    u32 folded_len
);
// takes the instructions compiling appended past module_len as the program's own
void gir_program_take_own(GirProgram *program, const GirModule *module);

// the first image of the chain of shared transients id belongs to, or id
GirValueId gir_program_shared_root(const GirProgram *program, GirValueId id);

GIR_BOOL gir_program_write_access(const GirProgram *program, GirValueId id, GirAccess *access);
GIR_BOOL
gir_program_write_type(const GirProgram *program, GirValueId id, GirDescriptorType *type);

// the passes below run on a module of their own and record what they change into the program
// maps the id of the first instruction of each scheduled command to its GirBatch
GIR_BOOL
gir_program_schedule(GirProgram *program, GirModule *module, Arena *arena, GirMap *batches);
GIR_BOOL gir_program_sync(GirProgram *program, GirModule *module, const GirMap *batches);
void gir_program_fold_clears(GirProgram *program, GirModule *module);
void gir_program_schedule_barriers(GirProgram *program, const GirModule *module);
void gir_program_fold_barriers(GirProgram *program, GirModule *module);
void gir_program_normalize_barriers(GirProgram *program, GirModule *module);
GIR_BOOL gir_program_analyze(
    GirProgram *program, const GirModule *module, const GirPipelineBindings *pipelines
);

#endif
