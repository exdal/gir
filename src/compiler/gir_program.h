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

// What compiling decided about a module. It holds no payload and nothing of the module, so it runs
// on any module of the same shape: ids name the module's instructions, and what compile changed in
// them is kept as tables of ids that a GirProgramView applies to the module the program runs on.
struct GirProgram {
    Arena *arena;
    GirPipelineBindings pipelines;
    // the ids in the order they run
    const GirValueId *instructions;
    usize instructions_len;
    // ids below module_len name the module's instructions, the rest the program's own
    u32 module_len;
    // the barriers and queue syncs compile added, own[i] has id module_len + i. they name module
    // instructions only
    const GirIR *own;
    u32 own_len;
    // grouped by begin, each begin's in attachment order
    GirFoldedClearArray folded_clears;
    GirRewiredResultArray rewired_results;
    // transient images that pass between queue families, created shared instead of transferred
    GirValueArray concurrent_images;
    GirMap write_types;
    GirMap write_accesses;
};

// What each id of a program resolves to when it runs on a module: the module's instructions, with
// what compile changed in them made again from that module's payload, then the program's own.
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

// module has to have the shape of the module the program was compiled from, which is the caller's
// to check. An empty view for a module of another instruction count. What the view makes again
// lives in arena.
GirProgramView gir_program_view(const GirProgram *program, const GirModule *module, Arena *arena);
const GirIR *gir_program_view_get(const GirProgramView *view, GirValueId id);
// Makes the attachments named by folded load the images their clears wrote, and appends a clear of
// each with its clear's color. The clears are read from module, the new arrays live in arena.
void gir_program_fold_into(
    Arena *arena, const GirModule *module, GirBeginRendering *begin, const GirFoldedClear *folded,
    u32 folded_len
);
// Takes the instructions compiling appended to module past module_len as the program's own, once
// no pass changes them any more.
void gir_program_take_own(GirProgram *program, const GirModule *module);

GIR_BOOL gir_program_write_access(const GirProgram *program, GirValueId id, GirAccess *access);
GIR_BOOL
gir_program_write_type(const GirProgram *program, GirValueId id, GirDescriptorType *type);

// The passes below run on a module of their own, which they change, and record what they change in
// a module instruction into the program as they change it.
// Maps the id of the first instruction of each scheduled command to its GirBatch.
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
