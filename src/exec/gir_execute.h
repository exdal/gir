#ifndef GIR_EXECUTE_H
#define GIR_EXECUTE_H

#include "base/gir_arena.h"
#include "gir/gir_driver.h"

// gir_execute with what the run allocates taken from scratch, which is popped back after
GirResult gir_execute_in(
    const GirProgram *program, const GirModule *module, const GirDriver *driver, Arena *scratch,
    GirSyncPoint *sync_point
);

#endif
