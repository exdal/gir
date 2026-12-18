#ifndef GIR_CONTEXT_H
#define GIR_CONTEXT_H

#include "gir/gir_common.h"
#include "gir/gir_driver.h"
#include "gir/gir_module.h"

GIR_EXTERN_C_BEGIN

// Runs frames on one driver: each frame is recorded into a module the context reuses, and the plans
// compiled for frames are kept, so a frame whose structure matches an earlier one runs that plan
// without compiling. A plan is looked up by the frame's shape, which leaves out payload such as
// handles, extents, clear colors, counts and bytes, together with what the driver's pipelines
// reflect for the pipelines the frame runs. A frame that differs from an earlier one only in
// payload therefore reuses its plan, and a pipeline recreated under the same id with other bindings
// compiles a new one.
typedef struct GirContext GirContext;

typedef struct GirContextStats GirContextStats;
struct GirContextStats {
    // gir_submit calls that ended a frame
    u64 frames;
    // frames that ran a cached plan
    u64 hits;
    // frames that compiled, the failed compiles among them
    u64 misses;
    // compiles that failed, whose frames did not run and left nothing cached
    u64 failures;
    // the time spent compiling, in total and by the latest compile
    u64 compile_ns;
    u64 last_compile_ns;
    // plans held now
    u32 cached;
};

// driver must outlive the context. GIR_NULLPTR for a null driver.
GirContext *gir_context_new(const GirDriver *driver);
// Frees the module and every cached plan.
void gir_context_free(GirContext *context);

// Starts a frame and returns the module to record it into. The context owns the module: the
// previous frame's module is cleared and its memory reused, so ids and pointers from earlier frames
// are void. Beginning again before gir_submit drops the frame recorded so far.
GirModule *gir_begin(GirContext *context);
// Ends the frame: finds the plan for the module's shape and the pipelines it runs, compiles one on
// a miss, and runs it on the driver as gir_execute does. The module stays readable until the next
// gir_begin. Returns GIR_ERROR_INVALID_PROGRAM, and runs nothing, without a frame begun since the
// last gir_submit, for a frame with a pass still open, and when compiling fails, which caches
// nothing. A plan whose execute fails stays cached, as the driver failed rather than the plan.
GirResult gir_submit(GirContext *context, usize roots_len, const GirValueId *roots);
// Drops every cached plan. Correctness never needs it, a plan is only reused where it is valid; it
// frees memory, e.g. after pipelines go away.
void gir_context_flush(GirContext *context);
GirContextStats gir_context_stats(const GirContext *context);

GIR_EXTERN_C_END

#endif
