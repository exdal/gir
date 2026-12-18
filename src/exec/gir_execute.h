#ifndef GIR_EXECUTE_H
#define GIR_EXECUTE_H

#include "base/gir_arena.h"
#include "gir/gir_driver.h"

// gir_execute with what the run allocates taken from scratch, which is popped back to where it was
// before this returns. Once a reused scratch has grown to a frame's size, runs make no allocation
// calls of the OS.
GirResult gir_execute_in(
    const GirProgram *program, const GirModule *module, const GirDriver *driver, Arena *scratch
);

#endif
