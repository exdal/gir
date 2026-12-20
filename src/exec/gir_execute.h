#ifndef GIR_EXECUTE_H
#define GIR_EXECUTE_H

#include "base/gir_arena.h"
#include "gir/gir_driver.h"

// gir_execute through ring, null for the driver's, and what the run allocates taken from scratch
// which is popped back after
// frame is one begun on ring already, or null to begin one, and it is submitted or aborted
// shared_images, if not null, counts the transients that took over another's image
GirResult gir_execute_in(
    const GirProgram *program, const GirModule *module, const GirDriver *driver,
    GirDriverRing *ring, GirDriverFrame *frame, Arena *scratch, GirSyncPoint *sync_point,
    u32 *shared_images
);

#endif
