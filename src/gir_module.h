#ifndef GIR_MODULE_H
#define GIR_MODULE_H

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

#endif
