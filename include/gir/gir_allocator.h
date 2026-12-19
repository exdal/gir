#ifndef GIR_ALLOCATOR_H
#define GIR_ALLOCATOR_H

#include "gir/gir_common.h"
#include "gir/gir_context.h"
#include "gir/gir_driver.h"
#include "gir/gir_types.h"

GIR_EXTERN_C_BEGIN

// persistent allocations live until freed, frame allocations until the frame's slot comes round
typedef struct GirAllocator GirAllocator;
struct GirAllocator {
    const GirDriver *driver;
    // null for the persistent allocator
    GirContext *context;
};

GirAllocator gir_persistent_allocator(const GirDriver *driver);
// the context's current frame, from gir_begin to gir_submit
GirAllocator gir_frame_allocator(GirContext *context);

// thread-safe so asset jobs can allocate, and host-visible memory comes mapped
GirResult
gir_allocate_buffer(const GirAllocator *allocator, const GirBufferInfo *info, GirBuffer *buffer);
GirResult
gir_allocate_image(const GirAllocator *allocator, const GirImageInfo *info, GirImage *image);
// persistent: freed once the work submitted so far and every frame begun so far are done or
// aborted, checked without blocking at begin and submit, and waited for when the driver is freed
// frame: does nothing, the memory comes back with the slot
void gir_free_buffer(const GirAllocator *allocator, const GirBuffer *buffer);
void gir_free_image(const GirAllocator *allocator, const GirImage *image);

GIR_EXTERN_C_END

#endif
