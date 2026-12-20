#include "compiler/gir_program.h"
#include "ir/gir_access.h"
#include "ir/gir_module.h"

#include <stdio.h>
#include <string.h>

enum { GIR_SYNC_QUEUES = 3 };

static const GirDomainFlag gir_sync_queues[GIR_SYNC_QUEUES] = {
    GIR_DOMAIN_GRAPHICS,
    GIR_DOMAIN_COMPUTE,
    GIR_DOMAIN_TRANSFER,
};

typedef struct GirImageState GirImageState;
struct GirImageState {
    GirAccess access;
    GirValueId opened_by;
    // the queues whose accesses later work waits on
    GirDomainFlag owner;
    // reads on other queues that waited on the owner instead of taking over, by queue index
    // a write or layout change waits on them but the owner's own reads do not
    GirAccess shared[GIR_SYNC_QUEUES];
    GIR_BOOL is_undefined;
};

typedef struct GirImageSegment GirImageSegment;
struct GirImageSegment {
    GirSubresource range;
    GirImageState state;
};

typedef struct GirBufferState GirBufferState;
struct GirBufferState {
    GirAccess access;
    GirValueId opened_by;
    GirDomainFlag owner;
    GirAccess shared[GIR_SYNC_QUEUES];
};

typedef struct GirSyncUse GirSyncUse;
struct GirSyncUse {
    GirValueId resource;
    GirAccess access;
};

typedef GIR_ARRAY(GirImageSegment) GirImageSegmentArray;
typedef GIR_ARRAY(GirImageSegmentArray) GirImageTable;
typedef GIR_ARRAY(GirBufferState) GirBufferTable;
typedef GIR_ARRAY(GirSyncUse) GirSyncUseArray;

typedef struct GirSyncState GirSyncState;
struct GirSyncState {
    Arena *arena;
    const GirProgram *program;
    GirModule *module;
    const GirMap *batches;
    GirValueArray order;
    GirDomainFlag queue;
    GirMap image_index;
    GirValueArray image_roots;
    GirImageTable images;
    GirMap buffer_index;
    GirValueArray buffer_roots;
    GirBufferTable buffers;
    // a batch opens with releases on the queues it takes from, then the wait, then its barriers
    usize release_at;
    usize sync_at;
    usize insert_at;
    GirValueId pending_sync;
    // transient images that pass between queue families, created shared instead of transferred
    GirValueArray concurrent;
    // shared transients not used yet, to the image whose last access their first barrier waits on
    GirMap taking_over;
    GIR_BOOL is_failed;
    // an export sits at frame end, so widening an early barrier with it would make later work wait
    GIR_BOOL is_exporting;
};

// a state resting at MemoryRead made earlier writes visible to every kind of read
static GIR_BOOL
gir_sync_covers(GirAccess held, GirAccess wanted) {
    return (held & wanted) == wanted ||
           ((held & GIR_ACCESS_MEMORY_READ) != 0 && !gir_access_writes(wanted));
}

// whether the driver may need to move the image to another layout for `access`
static GIR_BOOL
gir_sync_is_layout_change(const GirImageState *state, GirAccess access) {
    return state->is_undefined || !gir_sync_covers(state->access, access);
}

static u32
gir_sync_queue_index(GirDomainFlag domain) {
    switch (domain) {
    case GIR_DOMAIN_GRAPHICS: return 0;
    case GIR_DOMAIN_COMPUTE: return 1;
    case GIR_DOMAIN_TRANSFER: return 2;
    default:;
    }

    GIR_ASSERT(false);

    return 0;
}

static GIR_BOOL
gir_sync_is_single(GirDomainFlag domains) {
    return domains != GIR_DOMAIN_NONE && (domains & (domains - 1)) == 0;
}

static GirDomainFlag
gir_sync_difference(GirDomainFlag domains, GirDomainFlag removed) {
    return (GirDomainFlag)(domains & ~removed);
}

static GirDomainFlag
gir_sync_sharers_of(const GirAccess *shared) {
    GirDomainFlag result = GIR_DOMAIN_NONE;
    for (u32 i = 0; i < GIR_SYNC_QUEUES; i++) {
        if (shared[i] != GIR_ACCESS_EMPTY) {
            result |= gir_sync_queues[i];
        }
    }

    return result;
}

static GirImageState
gir_sync_undefined(void) {
    return (GirImageState){
        .access = GIR_ACCESS_NONE,
        .opened_by = GIR_INVALID_VALUE,
        .is_undefined = true,
    };
}

static GirSubresource
gir_sync_make_range(u64 base_level, u64 level_end, u64 base_layer, u64 layer_end) {
    return (GirSubresource){
        .base_level = (u32)base_level,
        .level_count = level_end == GIR_REMAINING ? GIR_REMAINING : (u32)(level_end - base_level),
        .base_layer = (u32)base_layer,
        .layer_count = layer_end == GIR_REMAINING ? GIR_REMAINING : (u32)(layer_end - base_layer),
    };
}

static void
gir_sync_push_piece(
    Arena *arena, GirImageSegmentArray *out, GirSubresource range, GirImageState state
) {
    gir_array_push(arena, out, ((GirImageSegment){.range = range, .state = state}));
}

// cuts `segment` along `cut` so every piece lies either wholly inside it or wholly outside
static void
gir_sync_split(
    Arena *arena, GirImageSegmentArray *out, const GirImageSegment *segment, GirSubresource cut
) {
    const GirSubresource range = segment->range;
    const GirImageState state = segment->state;
    if (!gir_subresource_overlaps(range, cut) || gir_subresource_contains(cut, range)) {
        gir_sync_push_piece(arena, out, range, state);

        return;
    }

    const GirSubresource inner = gir_subresource_intersect(range, cut);
    const u64 level_end = gir_subresource_level_end(range);
    const u64 layer_end = gir_subresource_layer_end(range);
    const u64 inner_level_end = gir_subresource_level_end(inner);
    const u64 inner_layer_end = gir_subresource_layer_end(inner);
    if (inner.base_level > range.base_level) {
        const GirSubresource piece =
            gir_sync_make_range(range.base_level, inner.base_level, range.base_layer, layer_end);
        gir_sync_push_piece(arena, out, piece, state);
    }

    if (inner_level_end < level_end) {
        const GirSubresource piece =
            gir_sync_make_range(inner_level_end, level_end, range.base_layer, layer_end);
        gir_sync_push_piece(arena, out, piece, state);
    }

    if (inner.base_layer > range.base_layer) {
        const GirSubresource piece = gir_sync_make_range(
            inner.base_level,
            inner_level_end,
            range.base_layer,
            inner.base_layer
        );
        gir_sync_push_piece(arena, out, piece, state);
    }

    if (inner_layer_end < layer_end) {
        const GirSubresource piece =
            gir_sync_make_range(inner.base_level, inner_level_end, inner_layer_end, layer_end);
        gir_sync_push_piece(arena, out, piece, state);
    }

    gir_sync_push_piece(arena, out, inner, state);
}

static GIR_BOOL
gir_sync_is_same_state(const GirImageState *a, const GirImageState *b) {
    return a->access == b->access && a->is_undefined == b->is_undefined && a->owner == b->owner &&
           memcmp(a->shared, b->shared, sizeof(a->shared)) == 0;
}

// joins touching segments in the same state, so a later whole image access needs one barrier
static void
gir_sync_merge_segments(GirImageSegmentArray *segments) {
    GIR_BOOL is_merged = true;
    while (is_merged) {
        is_merged = false;
        for (u32 i = 0; i < segments->len && !is_merged; i++) {
            for (u32 j = i + 1; j < segments->len && !is_merged; j++) {
                GirImageSegment *first = &segments->data[i];
                const GirImageSegment *second = &segments->data[j];
                if (!gir_sync_is_same_state(&first->state, &second->state)) {
                    continue;
                }

                const GirSubresource a = first->range;
                const GirSubresource b = second->range;
                const GIR_BOOL is_same_layers =
                    a.base_layer == b.base_layer && a.layer_count == b.layer_count;
                const GIR_BOOL is_same_levels =
                    a.base_level == b.base_level && a.level_count == b.level_count;
                const u64 a_level_end = gir_subresource_level_end(a);
                const u64 b_level_end = gir_subresource_level_end(b);
                const u64 a_layer_end = gir_subresource_layer_end(a);
                const u64 b_layer_end = gir_subresource_layer_end(b);
                if (is_same_layers && a_level_end == b.base_level) {
                    first->range =
                        gir_sync_make_range(a.base_level, b_level_end, a.base_layer, a_layer_end);
                } else if (is_same_layers && b_level_end == a.base_level) {
                    first->range =
                        gir_sync_make_range(b.base_level, a_level_end, a.base_layer, a_layer_end);
                } else if (is_same_levels && a_layer_end == b.base_layer) {
                    first->range =
                        gir_sync_make_range(a.base_level, a_level_end, a.base_layer, b_layer_end);
                } else if (is_same_levels && b_layer_end == a.base_layer) {
                    first->range =
                        gir_sync_make_range(a.base_level, a_level_end, b.base_layer, a_layer_end);
                } else {
                    continue;
                }

                if (first->state.opened_by != second->state.opened_by) {
                    first->state.opened_by = GIR_INVALID_VALUE;
                }

                memmove(
                    &segments->data[j],
                    &segments->data[j + 1],
                    (usize)(segments->len - j - 1) * sizeof(*segments->data)
                );
                segments->len--;
                is_merged = true;
            }
        }
    }
}

static void
gir_sync_insert_order(GirSyncState *sync, usize at, const GirValueId *ids, u32 len) {
    if (len == 0) {
        return;
    }

    gir_array_reserve(sync->arena, &sync->order, sync->order.len + len);
    memmove(
        &sync->order.data[at + len],
        &sync->order.data[at],
        (sync->order.len - at) * sizeof(*sync->order.data)
    );
    memcpy(&sync->order.data[at], ids, len * sizeof(*ids));
    sync->order.len += len;
}

static void
gir_sync_open_at(GirSyncState *sync, usize at) {
    sync->release_at = at;
    sync->sync_at = at;
    sync->insert_at = at;
    sync->pending_sync = GIR_INVALID_VALUE;
}

static void
gir_sync_place(GirSyncState *sync, GirValueId id) {
    gir_sync_insert_order(sync, sync->insert_at, &id, 1);
    sync->insert_at++;
}

static void
gir_sync_place_release(GirSyncState *sync, GirValueId id) {
    gir_sync_insert_order(sync, sync->release_at, &id, 1);
    sync->release_at++;
    sync->sync_at++;
    sync->insert_at++;
}

static void
gir_sync_place_sync(GirSyncState *sync, GirValueId id) {
    gir_sync_insert_order(sync, sync->sync_at, &id, 1);
    sync->sync_at++;
    sync->insert_at++;
}

static GirValueId
gir_sync_make(GirSyncState *sync, GirIR ir) {
    return gir_module_emit(sync->module, ir);
}

static GirValueId
gir_sync_make_barrier(GirSyncState *sync, GirBarrier barrier) {
    return gir_sync_make(sync, (GirIR){.kind = GIR_IR_BARRIER, .barrier = barrier});
}

static GirValueId
gir_sync_emit_barrier(
    GirSyncState *sync, GirValueId resource, GirSubresource range, GirAccess src, GirAccess dst,
    GIR_BOOL is_discard
) {
    const GirValueId id = gir_sync_make_barrier(
        sync,
        (GirBarrier){
            .resource = resource,
            .range = range,
            .src_access = src,
            .dst_access = dst,
            .is_discard = is_discard,
            .domain = sync->queue,
        }
    );
    gir_sync_place(sync, id);

    return id;
}

// only a barrier recorded on this queue can make its writes visible to more
static GIR_BOOL
gir_sync_widen(GirSyncState *sync, GirValueId barrier, GirAccess access) {
    GirIR *ir = &sync->module->instructions.data[barrier];
    GIR_ASSERT(ir->kind == GIR_IR_BARRIER);

    if (ir->barrier.domain != sync->queue) {
        return false;
    }

    ir->barrier.dst_access |= access;

    return true;
}

// swapchain images are undefined until first used
// they arrive through the graphics queue, which holds the acquire wait
static GirImageSegmentArray *
gir_sync_table_segments(GirSyncState *sync, GirImageTable *table, u64 index) {
    while (table->len <= index) {
        GirImageState state = gir_sync_undefined();
        state.owner = GIR_DOMAIN_GRAPHICS;

        GirImageSegmentArray segments = {0};
        gir_sync_push_piece(sync->arena, &segments, gir_subresource_whole(), state);
        gir_array_push(sync->arena, table, segments);
    }

    return &table->data[index];
}

static GirImageSegmentArray *
gir_sync_segments_of(GirSyncState *sync, GirValueId root) {
    const u64 *found = gir_map_get(&sync->image_index, root);
    if (found) {
        return gir_sync_table_segments(sync, &sync->images, *found);
    }

    gir_map_set(sync->arena, &sync->image_index, root, sync->image_roots.len);
    gir_array_push(sync->arena, &sync->image_roots, root);

    return gir_sync_table_segments(sync, &sync->images, sync->image_roots.len - 1);
}

static u32
gir_sync_extent(u32 count) {
    return count != 0 ? count : GIR_REMAINING;
}

// images the graph does not create keep their sharing mode, so moves need an ownership transfer
// unless the import says they were made concurrent
static GIR_BOOL
gir_sync_is_exclusive(const GirSyncState *sync, GirValueId root) {
    const GirIR *ir = gir_module_get(sync->module, root);
    if (ir->kind != GIR_IR_CONSTRUCT_IMAGE) {
        return true;
    }

    return ir->construct_image.is_imported && !ir->construct_image.is_concurrent;
}

static void
gir_sync_construct_image(GirSyncState *sync, GirValueId root, GirAccess access) {
    const GirConstructImage *image = &gir_module_get(sync->module, root)->construct_image;
    const GirSubresource extent = {
        .base_level = 0,
        .level_count = gir_sync_extent(image->level_count),
        .base_layer = 0,
        .layer_count = gir_sync_extent(image->layer_count),
    };
    const GIR_BOOL is_exclusive = gir_sync_is_exclusive(sync, root);
    GirImageSegmentArray *segments = gir_sync_segments_of(sync, root);
    segments->len = 0;
    gir_sync_push_piece(
        sync->arena,
        segments,
        extent,
        (GirImageState){
            .access = access,
            .opened_by = GIR_INVALID_VALUE,
            .owner = is_exclusive ? GIR_DOMAIN_GRAPHICS : GIR_DOMAIN_NONE,
            .is_undefined = access == GIR_ACCESS_NONE,
        }
    );

    const u64 *previous = gir_map_get(&sync->program->shared_images, root);
    if (previous) {
        gir_map_set(sync->arena, &sync->taking_over, root, *previous);
    }
}

// a shared transient starts undefined on the image it takes over, after that image's last access
// which the construct cannot know, as constructs lead the program
static void
gir_sync_take_over(GirSyncState *sync, GirValueId root) {
    u64 *previous = gir_map_get(&sync->taking_over, root);
    if (!previous || *previous == GIR_INVALID_VALUE) {
        return;
    }

    const GirImageSegmentArray *held = gir_sync_segments_of(sync, (GirValueId)*previous);
    GirAccess last = GIR_ACCESS_EMPTY;
    for (u32 i = 0; i < held->len; i++) {
        last |= held->data[i].state.access;
    }

    if (last != GIR_ACCESS_NONE) {
        last &= ~GIR_ACCESS_NONE;
    }

    *previous = GIR_INVALID_VALUE;
    GirImageSegmentArray *segments = gir_sync_segments_of(sync, root);
    for (u32 i = 0; i < segments->len; i++) {
        segments->data[i].state.access = last;
    }
}

static GirBufferState *
gir_sync_table_buffer(GirSyncState *sync, GirBufferTable *table, u64 index) {
    while (table->len <= index) {
        gir_array_push(
            sync->arena,
            table,
            ((GirBufferState){.access = GIR_ACCESS_HOST_WRITE, .opened_by = GIR_INVALID_VALUE})
        );
    }

    return &table->data[index];
}

static GirBufferState *
gir_sync_buffer_of(GirSyncState *sync, GirValueId root) {
    const u64 *found = gir_map_get(&sync->buffer_index, root);
    if (found) {
        return gir_sync_table_buffer(sync, &sync->buffers, *found);
    }

    gir_map_set(sync->arena, &sync->buffer_index, root, sync->buffer_roots.len);
    gir_array_push(sync->arena, &sync->buffer_roots, root);

    return gir_sync_table_buffer(sync, &sync->buffers, sync->buffer_roots.len - 1);
}

static void
gir_sync_construct_buffer(GirSyncState *sync, GirValueId root, GirAccess access) {
    *gir_sync_buffer_of(sync, root) =
        (GirBufferState){.access = access, .opened_by = GIR_INVALID_VALUE};
}

typedef struct GirDomainText GirDomainText;
struct GirDomainText {
    char data[64];
};

static GirDomainText
gir_sync_domain_text(GirDomainFlag domains) {
    const struct {
        GirDomainFlag domain;
        const char *name;
    } names[] = {
        {GIR_DOMAIN_HOST, "host"},
        {GIR_DOMAIN_PRESENT, "present"},
        {GIR_DOMAIN_GRAPHICS, "graphics"},
        {GIR_DOMAIN_COMPUTE, "compute"},
        {GIR_DOMAIN_TRANSFER, "transfer"},
    };

    GirDomainText text = {0};
    usize len = 0;
    for (usize i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if ((domains & names[i].domain) != 0) {
            len += (usize)snprintf(
                text.data + len,
                sizeof(text.data) - len,
                "%s%s",
                len != 0 ? "|" : "",
                names[i].name
            );
        }
    }

    return text;
}

// every domain is its own queue family
static GIR_BOOL
gir_sync_crosses_family(const GirSyncState *sync, GirDomainFlag others) {
    return gir_sync_difference(others, sync->queue) != GIR_DOMAIN_NONE;
}

// a read on another queue can leave an image with its owner, unless that needs an ownership transfer
static GIR_BOOL
gir_sync_is_shareable(const GirSyncState *sync, GirValueId root, GirDomainFlag owner) {
    return gir_sync_is_single(owner) &&
           (!gir_sync_is_exclusive(sync, root) || !gir_sync_crosses_family(sync, owner));
}

static void
gir_sync_mark_concurrent(GirSyncState *sync, GirValueId root) {
    for (u32 i = 0; i < sync->concurrent.len; i++) {
        if (sync->concurrent.data[i] == root) {
            return;
        }
    }

    gir_array_push(sync->arena, &sync->concurrent, root);
}

// the batch waits on the queues `others` last used a resource on before it touches it at `access`
static void
gir_sync_queue_sync(GirSyncState *sync, GirDomainFlag others, GirAccess access) {
    if (sync->pending_sync != GIR_INVALID_VALUE) {
        GirQueueSync *held = &sync->module->instructions.data[sync->pending_sync].queue_sync;
        held->src |= others;
        held->dst_access |= access;

        return;
    }

    const GirValueId id = gir_sync_make(
        sync,
        (GirIR){
            .kind = GIR_IR_QUEUE_SYNC,
            .queue_sync = {.src = others, .dst = sync->queue, .dst_access = access},
        }
    );
    gir_sync_place_sync(sync, id);
    sync->pending_sync = id;
}

// the queue wait orders and shows writes, so only layout changes or transfers are recorded
static GirImageState
gir_sync_cross(
    GirSyncState *sync, GirValueId root, GirSubresource range, GirImageState state,
    GirDomainFlag others, GirAccess access
) {
    const GIR_BOOL is_crossing = gir_sync_crosses_family(sync, others);
    const GIR_BOOL is_exclusive = gir_sync_is_exclusive(sync, root);
    const GIR_BOOL is_transfer = is_crossing && is_exclusive && !state.is_undefined;
    if (is_transfer && !gir_sync_is_single(others)) {
        fprintf(
            stderr,
            "gir: %%%u may be owned by any of %s where it is used on %s, the ownership transfer "
            "needs one source queue\n",
            root,
            gir_sync_domain_text(others).data,
            gir_sync_domain_text(sync->queue).data
        );
        sync->is_failed = true;
    }

    if (is_crossing && !is_exclusive) {
        gir_sync_mark_concurrent(sync, root);
    }

    gir_sync_queue_sync(sync, others, access);

    // a shared read can leave this queue's own accesses in the state, unordered by the queue wait
    const GirAccess held = state.shared[gir_sync_queue_index(sync->queue)];
    const GIR_BOOL is_owner = (state.owner & sync->queue) != 0;
    const GIR_BOOL is_own = is_owner || held != GIR_ACCESS_EMPTY;
    // the image still has the layout state.access left it in, which the driver reads off src_access
    const GirAccess src = state.access | held;
    GirValueId opened_by = GIR_INVALID_VALUE;
    if (is_transfer) {
        const GirValueId release = gir_sync_make_barrier(
            sync,
            (GirBarrier){
                .resource = root,
                .range = range,
                .src_access = state.access,
                .dst_access = access,
                .domain = others,
                .src_owner = others,
                .dst_owner = sync->queue,
            }
        );
        gir_sync_place_release(sync, release);
        opened_by = gir_sync_make_barrier(
            sync,
            (GirBarrier){
                .resource = root,
                .range = range,
                .src_access = src,
                .dst_access = access,
                .domain = sync->queue,
                .src_owner = others,
                .dst_owner = sync->queue,
            }
        );
        gir_sync_place(sync, opened_by);
    } else if (gir_sync_is_layout_change(&state, access) || is_own) {
        opened_by = gir_sync_emit_barrier(sync, root, range, src, access, state.is_undefined);
    }

    return (GirImageState){
        .access = access,
        .opened_by = opened_by,
        .owner = sync->queue,
    };
}

// a read on a non-owner queue waits on the owner, so the owner's later reads run alongside it
static GIR_BOOL
gir_sync_share(
    GirSyncState *sync, GirValueId root, GirSubresource range, GirImageState *state,
    GirAccess access
) {
    const u32 reader = gir_sync_queue_index(sync->queue);
    if (!gir_sync_is_layout_change(state, access)) {
        const GirAccess held = state->shared[reader];
        if (held == GIR_ACCESS_EMPTY) {
            gir_sync_queue_sync(sync, state->owner, access);
        } else if (!gir_sync_covers(held, access)) {
            gir_sync_emit_barrier(sync, root, range, held, access, false);
        }
    } else {
        // the owner moves the layout ahead of its signal, as only graphics has every reader's stages
        const GIR_BOOL is_movable = state->owner == GIR_DOMAIN_GRAPHICS && !state->is_undefined &&
                                    gir_sync_sharers_of(state->shared) == GIR_DOMAIN_NONE &&
                                    !sync->is_exporting;
        if (!is_movable) {
            return false;
        }

        // the layout has to suit the owner's reads too
        // what it wrote is visible after this barrier, so only the reads are kept
        const GirAccess merged = (state->access | access) & ~GIR_ACCESS_WRITES;
        const GirValueId opened_by = gir_sync_make_barrier(
            sync,
            (GirBarrier){
                .resource = root,
                .range = range,
                .src_access = state->access,
                .dst_access = merged,
                .domain = state->owner,
            }
        );
        gir_sync_place_release(sync, opened_by);
        gir_sync_queue_sync(sync, state->owner, access);
        state->access = merged;
        state->opened_by = opened_by;
    }

    if (gir_sync_crosses_family(sync, state->owner)) {
        gir_sync_mark_concurrent(sync, root);
    }

    state->shared[reader] |= access;

    return true;
}

// a host-filled buffer is visible to the GPU only after a barrier, until something writes it
static void
gir_sync_buffer_barrier(GirSyncState *sync, GirValueId root, GirAccess access) {
    GirBufferState last = *gir_sync_buffer_of(sync, root);
    const u32 reader = gir_sync_queue_index(sync->queue);
    const GirDomainFlag others = gir_sync_difference(last.owner, sync->queue);
    const GirSubresource whole = gir_subresource_whole();

    // a read on another queue waits on the owner and leaves the buffer with it
    if (others != GIR_DOMAIN_NONE && !gir_access_writes(access) && gir_sync_is_single(last.owner)) {
        const GirAccess held = last.shared[reader];
        if (held == GIR_ACCESS_EMPTY) {
            gir_sync_queue_sync(sync, last.owner, access);
        } else if (!gir_sync_covers(held, access)) {
            gir_sync_emit_barrier(sync, root, whole, held, access, false);
        }

        last.shared[reader] |= access;
        *gir_sync_buffer_of(sync, root) = last;

        return;
    }

    // buffers are shared between families, so the queue wait alone hands one over
    // a write also waits on every queue still reading
    const GirDomainFlag readers =
        gir_sync_difference(gir_sync_sharers_of(last.shared), sync->queue);
    if (others != GIR_DOMAIN_NONE || (readers != GIR_DOMAIN_NONE && gir_access_writes(access))) {
        gir_sync_queue_sync(sync, others | readers, access);
        GirBufferState next = {
            .access = access,
            .opened_by = GIR_INVALID_VALUE,
            .owner = sync->queue,
        };
        const GirAccess shared = last.shared[reader];
        const GIR_BOOL is_owner = (last.owner & sync->queue) != 0;
        if (is_owner || shared != GIR_ACCESS_EMPTY) {
            const GirAccess held = (is_owner ? last.access : GIR_ACCESS_EMPTY) | shared | access;
            next.opened_by = gir_sync_emit_barrier(sync, root, whole, held, access, false);
        }

        *gir_sync_buffer_of(sync, root) = next;

        return;
    }

    GirBufferState next = {
        .access = access,
        .opened_by = GIR_INVALID_VALUE,
        .owner = sync->queue,
    };

    // reads after reads share the barrier that opened them, a write already waits on every one
    if (!gir_access_writes(last.access) && !gir_access_writes(access) &&
        last.access != GIR_ACCESS_NONE) {
        if (gir_sync_covers(last.access, access)) {
            if (last.owner == GIR_DOMAIN_NONE) {
                gir_sync_buffer_of(sync, root)->owner = sync->queue;
            }

            return;
        }

        next.access = last.access | access;
        next.opened_by = last.opened_by;
        memcpy(next.shared, last.shared, sizeof(next.shared));
        const GIR_BOOL is_widened = next.opened_by != GIR_INVALID_VALUE && !sync->is_exporting &&
                                    gir_sync_widen(sync, next.opened_by, access);
        if (!is_widened) {
            next.opened_by = gir_sync_emit_barrier(sync, root, whole, last.access, access, false);
        }
    } else {
        if (!gir_access_writes(access)) {
            memcpy(next.shared, last.shared, sizeof(next.shared));
        }

        if (last.access != GIR_ACCESS_NONE) {
            next.opened_by = gir_sync_emit_barrier(sync, root, whole, last.access, access, false);
        }
    }

    *gir_sync_buffer_of(sync, root) = next;
}

static void
gir_sync_transition(
    GirSyncState *sync, GirValueId resource, GirAccess access, GirSubresource relative
) {
    const GirModule *module = sync->module;
    const GirValueId root = gir_module_resource_root(module, resource);
    const GirSubresource viewed = gir_module_resource_range(module, resource);
    const GirSubresource range = gir_subresource_intersect(
        viewed,
        (GirSubresource){
            .base_level = viewed.base_level + relative.base_level,
            .level_count = relative.level_count,
            .base_layer = viewed.base_layer + relative.base_layer,
            .layer_count = relative.layer_count,
        }
    );
    gir_sync_take_over(sync, root);
    GirImageSegmentArray *segments = gir_sync_segments_of(sync, root);

    GirImageSegmentArray pieces = {0};
    for (u32 i = 0; i < segments->len; i++) {
        gir_sync_split(sync->arena, &pieces, &segments->data[i], range);
    }

    for (u32 i = 0; i < pieces.len; i++) {
        GirImageSegment *piece = &pieces.data[i];
        if (!gir_subresource_contains(range, piece->range)) {
            continue;
        }

        GirImageState *state = &piece->state;
        const GirDomainFlag others = gir_sync_difference(state->owner, sync->queue);
        if (others != GIR_DOMAIN_NONE && !gir_access_writes(access) &&
            gir_sync_is_shareable(sync, root, state->owner) &&
            gir_sync_share(sync, root, piece->range, state, access)) {
            continue;
        }

        // a write or a layout change also waits on every queue still reading
        const GirDomainFlag readers =
            gir_sync_difference(gir_sync_sharers_of(state->shared), sync->queue);
        const GIR_BOOL is_waiting =
            readers != GIR_DOMAIN_NONE &&
            (gir_access_writes(access) || gir_sync_is_layout_change(state, access));
        if (others != GIR_DOMAIN_NONE || is_waiting) {
            *state = gir_sync_cross(sync, root, piece->range, *state, others | readers, access);
            continue;
        }

        if (!state->is_undefined && !gir_access_writes(state->access) &&
            !gir_access_writes(access)) {
            if (gir_sync_covers(state->access, access)) {
                if (state->owner == GIR_DOMAIN_NONE) {
                    state->owner = sync->queue;
                }

                continue;
            }

            GirValueId opened_by = state->opened_by;
            const GIR_BOOL is_widened = opened_by != GIR_INVALID_VALUE && !sync->is_exporting &&
                                        gir_sync_widen(sync, opened_by, access);
            if (!is_widened) {
                opened_by =
                    gir_sync_emit_barrier(sync, root, piece->range, state->access, access, false);
            }

            state->access |= access;
            state->opened_by = opened_by;
            state->owner = sync->queue;
            continue;
        }

        const GirValueId opened_by = gir_sync_emit_barrier(
            sync,
            root,
            piece->range,
            state->access,
            access,
            state->is_undefined
        );
        state->access = access;
        state->opened_by = opened_by;
        state->owner = sync->queue;
        state->is_undefined = false;
        if (gir_access_writes(access)) {
            memset(state->shared, 0, sizeof(state->shared));
        }
    }

    gir_sync_merge_segments(&pieces);
    *segments = pieces;
}

// the load op overwrites the contents, but the last writer is still waited on
static void
gir_sync_discard(GirSyncState *sync, GirValueId resource) {
    const GirValueId root = gir_module_resource_root(sync->module, resource);
    const GirSubresource range = gir_module_resource_range(sync->module, resource);
    gir_sync_take_over(sync, root);
    GirImageSegmentArray *segments = gir_sync_segments_of(sync, root);

    GirImageSegmentArray pieces = {0};
    for (u32 i = 0; i < segments->len; i++) {
        gir_sync_split(sync->arena, &pieces, &segments->data[i], range);
    }

    for (u32 i = 0; i < pieces.len; i++) {
        if (gir_subresource_contains(range, pieces.data[i].range)) {
            pieces.data[i].state.is_undefined = true;
        }
    }

    gir_sync_merge_segments(&pieces);
    *segments = pieces;
}

static void
gir_sync_merge_use(
    GirSyncState *sync, GirSyncUseArray *uses, GirValueId resource, GirAccess access,
    GIR_BOOL is_image
) {
    const GirModule *module = sync->module;
    const GirValueId root = gir_module_resource_root(module, resource);
    const GirSubresource range = gir_module_resource_range(module, resource);
    for (u32 i = 0; i < uses->len; i++) {
        GirSyncUse *use = &uses->data[i];
        const GIR_BOOL is_same_root = gir_module_resource_root(module, use->resource) == root;
        const GirSubresource used = gir_module_resource_range(module, use->resource);
        if (is_same_root && (!is_image || gir_subresource_equal(used, range))) {
            use->access |= access;

            return;
        }
    }

    gir_array_push(
        sync->arena,
        uses,
        ((GirSyncUse){.resource = is_image ? resource : root, .access = access})
    );
}

static void
gir_sync_merge_elements(
    GirSyncState *sync, GirSyncUseArray *uses, GirValueId resource, GirAccess access
) {
    GirValueArray elements = {0};
    gir_module_resource_elements(sync->module, resource, &elements);
    for (u32 i = 0; i < elements.len; i++) {
        gir_sync_merge_use(sync, uses, elements.data[i], access, false);
    }
}

// what a pass touches besides its declared resources: descriptor writes and vertex input
static void
gir_sync_collect_region(
    GirSyncState *sync, usize begin, GirSyncUseArray *images, GirSyncUseArray *buffers
) {
    const GirProgram *program = sync->program;
    const GirModule *module = sync->module;
    for (usize i = begin + 1; i < program->instructions_len; i++) {
        const GirValueId id = program->instructions[i];
        const GirIR *ir = &module->instructions.data[id];
        if (gir_ir_closes_region(ir)) {
            break;
        }

        switch (ir->kind) {
        case GIR_IR_WRITE_DESCRIPTOR: {
            GirAccess access;
            if (!gir_program_write_access(program, id, &access) || access == GIR_ACCESS_NONE) {
                break;
            }

            GirValueId resource;
            if (gir_descriptor_image_value(&ir->write_descriptor.descriptor, &resource)) {
                gir_sync_merge_use(sync, images, resource, access, true);
            } else if (gir_descriptor_buffer_value(&ir->write_descriptor.descriptor, &resource)) {
                gir_sync_merge_use(sync, buffers, resource, access, false);
            }
        } break;
        case GIR_IR_BIND_VERTEX_BUFFERS: {
            gir_sync_merge_elements(
                sync,
                buffers,
                ir->bind_vertex_buffers.buffers,
                GIR_ACCESS_ATTRIBUTE_READ
            );
        } break;
        case GIR_IR_BIND_INDEX_BUFFER: {
            gir_sync_merge_use(
                sync,
                buffers,
                ir->bind_index_buffer.buffer,
                GIR_ACCESS_INDEX_READ,
                false
            );
        } break;
        case GIR_IR_DISPATCH: {
            if (ir->dispatch.size.kind == GIR_DISPATCH_SIZE_INDIRECT) {
                gir_sync_merge_use(
                    sync,
                    buffers,
                    ir->dispatch.size.resource,
                    GIR_ACCESS_INDIRECT_READ,
                    false
                );
            }
        } break;
        case GIR_IR_DRAW_INDIRECT:
        case GIR_IR_DRAW_MESH_TASKS_INDIRECT: {
            const GIR_BOOL is_draw = ir->kind == GIR_IR_DRAW_INDIRECT;
            const GirValueId buffer =
                is_draw ? ir->draw_indirect.buffer : ir->draw_mesh_tasks_indirect.buffer;
            const GirDrawCount *count =
                is_draw ? &ir->draw_indirect.count : &ir->draw_mesh_tasks_indirect.count;
            gir_sync_merge_use(sync, buffers, buffer, GIR_ACCESS_INDIRECT_READ, false);

            GirValueId count_buffer;
            if (gir_draw_count_buffer(count, &count_buffer)) {
                gir_sync_merge_use(sync, buffers, count_buffer, GIR_ACCESS_INDIRECT_READ, false);
            }
        } break;
        default:;
        }
    }
}

static void
gir_sync_open_region(GirSyncState *sync, usize index, const GirIR *ir) {
    const GirModule *module = sync->module;
    const GIR_BOOL is_rendering = ir->kind == GIR_IR_BEGIN_RENDERING;
    const GirAttachment *declared =
        is_rendering ? ir->begin_rendering.attachments : ir->begin_compute.attachments;
    const u32 declared_len =
        is_rendering ? ir->begin_rendering.attachments_len : ir->begin_compute.attachments_len;
    if (is_rendering) {
        for (u32 i = 0; i < ir->begin_rendering.clears_len; i++) {
            gir_sync_discard(sync, ir->begin_rendering.clears[i].attachment);
        }
    }

    // images over the same range, descriptor or declared, move to their combined state at once
    GirSyncUseArray image_uses = {0};
    GirSyncUseArray region_buffers = {0};
    GirSyncUseArray declared_buffers = {0};
    gir_sync_collect_region(sync, index, &image_uses, &region_buffers);
    for (u32 i = 0; i < declared_len; i++) {
        const GirAccess access = gir_module_resolve_access(module, declared[i].access);
        GirValueArray elements = {0};
        gir_module_resource_elements(sync->module, declared[i].resource, &elements);
        for (u32 j = 0; j < elements.len; j++) {
            const GirValueId element = elements.data[j];
            if (gir_module_is_buffer(module, element)) {
                const GirValueId root = gir_module_resource_root(module, element);
                gir_array_push(
                    sync->arena,
                    &declared_buffers,
                    ((GirSyncUse){.resource = root, .access = access})
                );
            } else {
                gir_sync_merge_use(sync, &image_uses, element, access, true);
            }
        }
    }

    for (u32 i = 0; i < image_uses.len; i++) {
        gir_sync_transition(
            sync,
            image_uses.data[i].resource,
            image_uses.data[i].access,
            gir_subresource_whole()
        );
    }

    for (u32 i = 0; i < declared_buffers.len; i++) {
        gir_sync_buffer_barrier(
            sync,
            declared_buffers.data[i].resource,
            declared_buffers.data[i].access
        );
    }

    for (u32 i = 0; i < region_buffers.len; i++) {
        gir_sync_buffer_barrier(
            sync,
            region_buffers.data[i].resource,
            region_buffers.data[i].access
        );
    }
}

static void
gir_sync_buffer(GirSyncState *sync, GirValueId buffer, GirAccess access) {
    gir_sync_buffer_barrier(sync, gir_module_resource_root(sync->module, buffer), access);
}

static GirSubresource
gir_sync_copy_range(GIR_BOOL has_region, u32 mip, u32 base_layer, u32 layer_count) {
    if (!has_region) {
        return gir_subresource_whole();
    }

    return (GirSubresource){
        .base_level = mip,
        .level_count = 1,
        .base_layer = base_layer,
        .layer_count = layer_count == 0 ? GIR_REMAINING : layer_count,
    };
}

// exclusive imported images rest with the graphics family between runs, as the next run imports them
static void
gir_sync_hand_back(GirSyncState *sync) {
    for (u32 i = 0; i < sync->image_roots.len; i++) {
        const GirValueId root = sync->image_roots.data[i];
        if (!gir_sync_is_exclusive(sync, root)) {
            continue;
        }

        GirImageSegmentArray *segments = gir_sync_table_segments(sync, &sync->images, i);
        for (u32 j = 0; j < segments->len; j++) {
            GirImageSegment *segment = &segments->data[j];
            const GirDomainFlag others =
                gir_sync_difference(segment->state.owner, GIR_DOMAIN_GRAPHICS);
            if (others == GIR_DOMAIN_NONE || segment->state.is_undefined ||
                !gir_sync_crosses_family(sync, others)) {
                continue;
            }

            segment->state = gir_sync_cross(
                sync,
                root,
                segment->range,
                segment->state,
                others,
                segment->state.access
            );
        }
    }
}

static void
gir_sync_instruction(GirSyncState *sync, GirValueId id, const GirIR *ir, usize index) {
    const GirModule *module = sync->module;
    const GirSubresource whole = gir_subresource_whole();
    switch (ir->kind) {
    case GIR_IR_CONSTRUCT_IMAGE: {
        const GirAccess access =
            gir_module_resolve_access(module, ir->construct_image.initial_access);
        gir_sync_construct_image(sync, id, access);
    } break;
    case GIR_IR_CONSTRUCT_BUFFER: {
        const GirAccess access =
            gir_module_resolve_access(module, ir->construct_buffer.initial_access);
        gir_sync_construct_buffer(sync, id, access);
    } break;
    case GIR_IR_CLEAR: {
        gir_sync_transition(sync, ir->clear.attachment, GIR_ACCESS_CLEAR, whole);
    } break;
    case GIR_IR_BLIT: {
        gir_sync_transition(sync, ir->blit.src, GIR_ACCESS_BLIT_READ, whole);
        gir_sync_transition(sync, ir->blit.dst, GIR_ACCESS_BLIT_WRITE, whole);
    } break;
    case GIR_IR_COPY_BUFFER_TO_IMAGE: {
        const GirCopyBufferToImage *copy = &ir->copy_buffer_to_image;
        const GirSubresource range = gir_sync_copy_range(
            copy->has_region,
            copy->region.mip_level,
            copy->region.base_layer,
            copy->region.layer_count
        );
        gir_sync_buffer(sync, copy->buffer, GIR_ACCESS_COPY_READ);
        gir_sync_transition(sync, copy->image, GIR_ACCESS_COPY_WRITE, range);
    } break;
    case GIR_IR_COPY_IMAGE_TO_BUFFER: {
        const GirCopyImageToBuffer *copy = &ir->copy_image_to_buffer;
        const GirSubresource range = gir_sync_copy_range(
            copy->has_region,
            copy->region.mip_level,
            copy->region.base_layer,
            copy->region.layer_count
        );
        gir_sync_transition(sync, copy->image, GIR_ACCESS_COPY_READ, range);
        gir_sync_buffer(sync, copy->buffer, GIR_ACCESS_COPY_WRITE);
    } break;
    case GIR_IR_COPY_BUFFER: {
        gir_sync_buffer(sync, ir->copy_buffer.src, GIR_ACCESS_COPY_READ);
        gir_sync_buffer(sync, ir->copy_buffer.dst, GIR_ACCESS_COPY_WRITE);
    } break;
    case GIR_IR_FILL_BUFFER: {
        gir_sync_buffer(sync, ir->fill_buffer.buffer, GIR_ACCESS_CLEAR);
    } break;
    case GIR_IR_UPDATE_BUFFER: {
        gir_sync_buffer(sync, ir->update_buffer.buffer, GIR_ACCESS_CLEAR);
    } break;
    case GIR_IR_COPY_IMAGE:
    case GIR_IR_RESOLVE_IMAGE: {
        const GIR_BOOL is_copy = ir->kind == GIR_IR_COPY_IMAGE;
        const GirValueId src = is_copy ? ir->copy_image.src : ir->resolve_image.src;
        const GirValueId dst = is_copy ? ir->copy_image.dst : ir->resolve_image.dst;
        const GIR_BOOL has_region =
            is_copy ? ir->copy_image.has_region : ir->resolve_image.has_region;
        const GirImageCopy *region = is_copy ? &ir->copy_image.region : &ir->resolve_image.region;
        const u32 layers = region->layer_count == 0 ? GIR_REMAINING : region->layer_count;
        GirSubresource src_range = whole;
        GirSubresource dst_range = whole;
        if (has_region) {
            src_range = (GirSubresource){region->src_mip, 1, region->src_layer, layers};
            dst_range = (GirSubresource){region->dst_mip, 1, region->dst_layer, layers};
        }

        const GirAccess read = is_copy ? GIR_ACCESS_COPY_READ : GIR_ACCESS_RESOLVE_READ;
        const GirAccess write = is_copy ? GIR_ACCESS_COPY_WRITE : GIR_ACCESS_RESOLVE_WRITE;
        gir_sync_transition(sync, src, read, src_range);
        gir_sync_transition(sync, dst, write, dst_range);
    } break;
    case GIR_IR_BUILD_ACCELERATION_STRUCTURES: {
        const GirBuildAccelerationStructures *build = &ir->build_acceleration_structures;
        for (u32 i = 0; i < build->resources_len; i++) {
            const GirAccess access = gir_module_resolve_access(module, build->resources[i].access);
            gir_sync_buffer(sync, build->resources[i].resource, access);
        }
    } break;
    case GIR_IR_WRITE_ACCELERATION_STRUCTURE_PROPERTIES: {
        gir_sync_buffer(
            sync,
            ir->write_acceleration_structure_properties.source,
            GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_READ
        );
    } break;
    case GIR_IR_COPY_ACCELERATION_STRUCTURE: {
        gir_sync_buffer(
            sync,
            ir->copy_acceleration_structure.src,
            GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_READ
        );
        gir_sync_buffer(
            sync,
            ir->copy_acceleration_structure.dst,
            GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_WRITE
        );
    } break;
    case GIR_IR_BEGIN_RENDERING:
    case GIR_IR_BEGIN_COMPUTE: {
        gir_sync_open_region(sync, index, ir);
    } break;
    case GIR_IR_DISPATCH: {
        if (ir->dispatch.size.kind == GIR_DISPATCH_SIZE_INDIRECT) {
            gir_sync_buffer(sync, ir->dispatch.size.resource, GIR_ACCESS_INDIRECT_READ);
        }
    } break;
    case GIR_IR_DRAW_INDIRECT:
    case GIR_IR_DRAW_MESH_TASKS_INDIRECT: {
        const GIR_BOOL is_draw = ir->kind == GIR_IR_DRAW_INDIRECT;
        const GirValueId buffer =
            is_draw ? ir->draw_indirect.buffer : ir->draw_mesh_tasks_indirect.buffer;
        const GirDrawCount *count =
            is_draw ? &ir->draw_indirect.count : &ir->draw_mesh_tasks_indirect.count;
        gir_sync_buffer(sync, buffer, GIR_ACCESS_INDIRECT_READ);

        GirValueId count_buffer;
        if (gir_draw_count_buffer(count, &count_buffer)) {
            gir_sync_buffer(sync, count_buffer, GIR_ACCESS_INDIRECT_READ);
        }
    } break;
    case GIR_IR_EXPORT: {
        const GirAccess access = gir_module_resolve_access(module, ir->export.access);
        GirValueArray elements = {0};
        gir_module_resource_elements(sync->module, ir->export.resource, &elements);
        sync->is_exporting = true;
        for (u32 i = 0; i < elements.len; i++) {
            if (gir_module_is_buffer(module, elements.data[i])) {
                gir_sync_buffer(sync, elements.data[i], access);
            } else {
                gir_sync_transition(sync, elements.data[i], access, whole);
            }
        }

        sync->is_exporting = false;
    } break;
    case GIR_IR_RETURN: {
        gir_sync_hand_back(sync);
    } break;
    default:;
    }
}

GIR_BOOL
gir_program_sync(GirProgram *program, GirModule *module, const GirMap *batches) {
    GirSyncState sync = {
        .arena = ARENA_ALLOC(),
        .program = program,
        .module = module,
        .batches = batches,
        .queue = GIR_DOMAIN_GRAPHICS,
        .pending_sync = GIR_INVALID_VALUE,
    };
    gir_array_reserve(sync.arena, &sync.order, (u32)program->instructions_len * 2);

    GIR_BOOL has_batch = false;
    GIR_BOOL is_returned = false;
    u64 current_batch = 0;
    for (usize i = 0; i < program->instructions_len; i++) {
        const GirValueId id = program->instructions[i];
        const GirIR ir = module->instructions.data[id];
        if (ir.kind == GIR_IR_RETURN) {
            has_batch = false;
            is_returned = true;
            sync.queue = GIR_DOMAIN_GRAPHICS;
        } else {
            const u64 *found = gir_map_get(batches, id);
            if (found && (!has_batch || *found != current_batch)) {
                gir_sync_open_at(&sync, sync.order.len);
                has_batch = true;
                current_batch = *found;
                sync.queue = gir_batch_unpack(*found).domain;
            }
        }

        if (!has_batch) {
            gir_sync_open_at(&sync, sync.order.len);
        }

        gir_sync_instruction(&sync, id, &ir, i);
        gir_array_push(sync.arena, &sync.order, id);
    }

    // a frame without a return still ends as one would, on graphics
    if (!is_returned) {
        sync.queue = GIR_DOMAIN_GRAPHICS;
        gir_sync_open_at(&sync, sync.order.len);
        gir_sync_hand_back(&sync);
    }

    if (sync.is_failed) {
        arena_release(sync.arena);

        return false;
    }

    for (u32 i = 0; i < sync.concurrent.len; i++) {
        GirIR *image = &module->instructions.data[sync.concurrent.data[i]];
        GIR_ASSERT(image->kind == GIR_IR_CONSTRUCT_IMAGE);

        image->construct_image.is_concurrent = true;
        gir_array_push(program->arena, &program->concurrent_images, sync.concurrent.data[i]);
    }

    if (sync.order.len != 0) {
        program->instructions =
            gir_array_clone(program->arena, sync.order.data, sync.order.len, sizeof(GirValueId));
        program->instructions_len = sync.order.len;
    }

    arena_release(sync.arena);

    return true;
}
