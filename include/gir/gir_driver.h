#ifndef GIR_DRIVER_H
#define GIR_DRIVER_H

#include "gir/gir_access.h"
#include "gir/gir_common.h"
#include "gir/gir_types.h"

typedef struct GirProgram GirProgram;

enum GirResult {
    GIR_SUCCESS,
    GIR_ERROR_OUT_OF_MEMORY,
    GIR_ERROR_DEVICE_LOST,
    GIR_ERROR_INVALID_PROGRAM,
    GIR_ERROR_UNBOUND_VARIABLE,
    GIR_ERROR_UNSUPPORTED,
    GIR_ERROR_DRIVER,
};
typedef enum GirResult GirResult;

// Driver-defined state of one execution: its allocations, command lists and submits.
typedef struct GirDriverFrame GirDriverFrame;
typedef u64 GirCommandList;

typedef struct GirImageView GirImageView;
struct GirImageView {
    GirImage image;
    // absolute within the image, not relative to the image's own base level and layer
    GirSubresource range;
    GirFormat format;
    GirImageViewType view_type;
};

enum GirBarrierTarget {
    GIR_BARRIER_TARGET_MEMORY,
    GIR_BARRIER_TARGET_BUFFER,
    GIR_BARRIER_TARGET_IMAGE,
};
typedef enum GirBarrierTarget GirBarrierTarget;

typedef struct GirDriverBarrier GirDriverBarrier;
struct GirDriverBarrier {
    GirBarrierTarget target;
    GirBuffer buffer;
    GirImageView image;
    GirAccess src_access;
    GirAccess dst_access;
    GIR_BOOL is_discard;
    GirDomainFlag src_owner;
    GirDomainFlag dst_owner;
};

typedef struct GirSubmitWait GirSubmitWait;
struct GirSubmitWait {
    // index of an earlier submit of the same frame
    u32 submit;
    GirAccess access;
};

typedef struct GirSubmit GirSubmit;
struct GirSubmit {
    GirDomainFlag domain;
    u32 command_lists_len;
    const GirCommandList *command_lists;
    u32 waits_len;
    const GirSubmitWait *waits;
};

typedef struct GirDriver GirDriver;
struct GirDriver {
    void *user;

    GirResult (*begin_frame)(void *user, GirDriverFrame **frame);
    // Submits run in order, a later one may wait on an earlier one of another domain. The frame
    // is done after this, whatever it returns.
    GirResult (*submit_frame)(GirDriverFrame *frame, const GirSubmit *submits, u32 submits_len);
    void (*abort_frame)(GirDriverFrame *frame);

    // Lives until the frame's work completes on the device.
    GirResult (*create_buffer)(GirDriverFrame *frame, const GirBufferInfo *info, GirBuffer *buffer);
    GirResult (*create_image)(GirDriverFrame *frame, const GirImageInfo *info, GirImage *image);

    GirResult (*begin_commands)(GirDriverFrame *frame, GirDomainFlag domain, GirCommandList *list);

    // Mip levels and layers in copy regions count from the view's range, not from the image.

    void (*cmd_barriers)(
        GirDriverFrame *frame, GirCommandList list, const GirDriverBarrier *barriers,
        u32 barriers_len
    );
    void (*cmd_clear_image)(
        GirDriverFrame *frame, GirCommandList list, const GirImageView *image,
        const GirClearValue *value
    );
    void (*cmd_blit_image)(
        GirDriverFrame *frame, GirCommandList list, const GirImageView *src,
        const GirImageView *dst, GirFilter filter
    );
    void (*cmd_copy_buffer)(
        GirDriverFrame *frame, GirCommandList list, const GirBuffer *src, const GirBuffer *dst,
        const GirBufferCopy *region
    );
    void (*cmd_fill_buffer)(
        GirDriverFrame *frame, GirCommandList list, const GirBuffer *buffer, u64 offset, u64 size,
        u32 data
    );
    void (*cmd_update_buffer)(
        GirDriverFrame *frame, GirCommandList list, const GirBuffer *buffer, u64 offset,
        const void *data, u32 size
    );
    void (*cmd_copy_buffer_to_image)(
        GirDriverFrame *frame, GirCommandList list, const GirBuffer *buffer,
        const GirImageView *image, const GirBufferImageCopy *region
    );
    void (*cmd_copy_image_to_buffer)(
        GirDriverFrame *frame, GirCommandList list, const GirImageView *image,
        const GirBuffer *buffer, const GirBufferImageCopy *region
    );
    void (*cmd_copy_image)(
        GirDriverFrame *frame, GirCommandList list, const GirImageView *src,
        const GirImageView *dst, const GirImageCopy *region
    );
    void (*cmd_resolve_image)(
        GirDriverFrame *frame, GirCommandList list, const GirImageView *src,
        const GirImageView *dst, const GirImageCopy *region
    );
};

GirResult gir_execute(const GirProgram *program, const GirDriver *driver);

#endif
