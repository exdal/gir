#ifndef GIR_PROGRAM_H
#define GIR_PROGRAM_H

#include "gir/gir_module.h"
#include "gir_ir.h"
#include "gir_map.h"

struct GirProgram {
    Arena *arena;
    const GirValueId *instructions;
    usize instructions_len;
    GirMap labels;
    GirMap write_types;
    GirMap write_accesses;
};

GIR_BOOL gir_program_write_access(const GirProgram *program, GirValueId id, GirAccess *access);
GIR_BOOL
gir_program_write_type(const GirProgram *program, GirValueId id, GirDescriptorType *type);
GIR_BOOL gir_program_sync(GirProgram *program, GirModule *module);
GIR_BOOL gir_program_analyze(
    GirProgram *program, const GirModule *module, const GirPipelineBindings *pipelines
);

// Pass GIR_NULLPTR for index to test whether the label exists.
GIR_BOOL gir_program_label_index(const GirProgram *program, GirLabelId label, u32 *index);

#endif
