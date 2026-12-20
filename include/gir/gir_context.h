#ifndef GIR_CONTEXT_H
#define GIR_CONTEXT_H

#include "gir/gir_common.h"
#include "gir/gir_driver.h"
#include "gir/gir_module.h"

GIR_EXTERN_C_BEGIN

// plans are keyed by frame shape (no payload) and the reflection of the pipelines it runs
// a frame differing only in payload reuses its plan
typedef struct GirContext GirContext;

typedef struct GirContextStats GirContextStats;
struct GirContextStats {
    u64 frames;
    u64 hits;
    // includes compiles that failed
    u64 misses;
    // frames that failed to compile do not run and cache nothing
    u64 failures;
    u64 compile_ns;
    u64 last_compile_ns;
    // calls and passes dropped for errors while recording
    u64 record_errors;
    // transient images that took over the image of one whose last use had passed
    u64 transient_images_shared;
    u32 cached;
};

// driver must outlive the context, and have rings, or this returns null
// a context has a ring of its own where the driver has rings, so it waits on its own frames only
GirContext *gir_context_new(const GirDriver *driver);
// with a ring of its own, waits for the context's frames to complete
void gir_context_free(GirContext *context);

// the context owns the module and reuses it, so ids and pointers from earlier frames are void
// waits for the frame's ring slot, and a frame begun and not submitted is aborted by the next
// gir_begin or gir_context_free
GirResult gir_begin(GirContext *context, GirModule **module);
// a failed compile runs nothing and returns GIR_ERROR_INVALID_PROGRAM
// a failed execute keeps its plan
// sync_point may be null, see gir_execute, and gir_wait takes it with the context's driver
GirResult gir_submit(GirContext *context, GirSyncPoint *sync_point);
// frees memory only, a plan is never reused where invalid
void gir_context_flush(GirContext *context);
GirContextStats gir_context_stats(const GirContext *context);

GIR_EXTERN_C_END

#endif
