#include "gir_ir.h"

GirSubresource
gir_subresource_whole(void) {
    return (GirSubresource){
        .base_level = 0,
        .level_count = GIR_REMAINING,
        .base_layer = 0,
        .layer_count = GIR_REMAINING,
    };
}

GirSubresource
gir_subresource_mip(u32 level) {
    return (GirSubresource){
        .base_level = level,
        .level_count = 1,
        .base_layer = 0,
        .layer_count = GIR_REMAINING,
    };
}

GirSubresource
gir_subresource_layer(u32 layer) {
    return (GirSubresource){
        .base_level = 0,
        .level_count = GIR_REMAINING,
        .base_layer = layer,
        .layer_count = 1,
    };
}

u64
gir_subresource_level_end(GirSubresource range) {
    return range.level_count == GIR_REMAINING ? GIR_REMAINING
                                              : (u64)range.base_level + range.level_count;
}

u64
gir_subresource_layer_end(GirSubresource range) {
    return range.layer_count == GIR_REMAINING ? GIR_REMAINING
                                              : (u64)range.base_layer + range.layer_count;
}

GIR_BOOL
gir_subresource_equal(GirSubresource a, GirSubresource b) {
    return a.base_level == b.base_level && a.level_count == b.level_count &&
           a.base_layer == b.base_layer && a.layer_count == b.layer_count;
}

GIR_BOOL
gir_subresource_is_whole(GirSubresource range) {
    return gir_subresource_equal(range, gir_subresource_whole());
}

GIR_BOOL
gir_subresource_overlaps(GirSubresource self, GirSubresource other) {
    const GIR_BOOL is_level_overlap = self.base_level < gir_subresource_level_end(other) &&
                                      other.base_level < gir_subresource_level_end(self);
    const GIR_BOOL is_layer_overlap = self.base_layer < gir_subresource_layer_end(other) &&
                                      other.base_layer < gir_subresource_layer_end(self);

    return is_level_overlap && is_layer_overlap;
}

GirSubresource
gir_subresource_intersect(GirSubresource self, GirSubresource other) {
    const u32 base_level = GIR_MAX(self.base_level, other.base_level);
    const u64 level_end =
        GIR_MIN(gir_subresource_level_end(self), gir_subresource_level_end(other));
    const u32 base_layer = GIR_MAX(self.base_layer, other.base_layer);
    const u64 layer_end =
        GIR_MIN(gir_subresource_layer_end(self), gir_subresource_layer_end(other));

    return (GirSubresource){
        .base_level = base_level,
        .level_count = level_end == GIR_REMAINING ? GIR_REMAINING : (u32)(level_end - base_level),
        .base_layer = base_layer,
        .layer_count = layer_end == GIR_REMAINING ? GIR_REMAINING : (u32)(layer_end - base_layer),
    };
}

GIR_BOOL
gir_subresource_contains(GirSubresource self, GirSubresource other) {
    return self.base_level <= other.base_level &&
           gir_subresource_level_end(self) >= gir_subresource_level_end(other) &&
           self.base_layer <= other.base_layer &&
           gir_subresource_layer_end(self) >= gir_subresource_layer_end(other);
}

GirUnderlyingObject
gir_ir_underlying_object(const GirIR *ir) {
    switch (ir->kind) {
    case GIR_IR_CONSTRUCT_IMAGE:
    case GIR_IR_CONSTRUCT_BUFFER:
    case GIR_IR_SWAPCHAIN_IMAGE: {
        return (GirUnderlyingObject){GIR_UNDERLYING_BASE, GIR_INVALID_VALUE};
    }
    case GIR_IR_ARRAY: {
        if (ir->array.elements_len == 0) {
            break;
        }

        return (GirUnderlyingObject){GIR_UNDERLYING_ELEMENT, ir->array.elements[0]};
    }
    case GIR_IR_INDEX: {
        return (GirUnderlyingObject){GIR_UNDERLYING_ELEMENT, ir->index.array};
    }
    case GIR_IR_VIEW: {
        return (GirUnderlyingObject){GIR_UNDERLYING_FORWARDS, ir->view.image};
    }
    case GIR_IR_CLEAR: {
        return (GirUnderlyingObject){GIR_UNDERLYING_FORWARDS, ir->clear.attachment};
    }
    case GIR_IR_BLIT: {
        return (GirUnderlyingObject){GIR_UNDERLYING_FORWARDS, ir->blit.dst};
    }
    case GIR_IR_COPY_BUFFER: {
        return (GirUnderlyingObject){GIR_UNDERLYING_FORWARDS, ir->copy_buffer.dst};
    }
    case GIR_IR_COPY_IMAGE: {
        return (GirUnderlyingObject){GIR_UNDERLYING_FORWARDS, ir->copy_image.dst};
    }
    case GIR_IR_RESOLVE_IMAGE: {
        return (GirUnderlyingObject){GIR_UNDERLYING_FORWARDS, ir->resolve_image.dst};
    }
    case GIR_IR_COPY_BUFFER_TO_IMAGE: {
        return (GirUnderlyingObject){GIR_UNDERLYING_FORWARDS, ir->copy_buffer_to_image.image};
    }
    case GIR_IR_COPY_IMAGE_TO_BUFFER: {
        return (GirUnderlyingObject){GIR_UNDERLYING_FORWARDS, ir->copy_image_to_buffer.buffer};
    }
    case GIR_IR_FILL_BUFFER: {
        return (GirUnderlyingObject){GIR_UNDERLYING_FORWARDS, ir->fill_buffer.buffer};
    }
    case GIR_IR_UPDATE_BUFFER: {
        return (GirUnderlyingObject){GIR_UNDERLYING_FORWARDS, ir->update_buffer.buffer};
    }
    case GIR_IR_EXPORT: {
        return (GirUnderlyingObject){GIR_UNDERLYING_FORWARDS, ir->export.resource};
    }
    case GIR_IR_PHI: {
        if (ir->phi.incoming_len == 0) {
            break;
        }

        return (GirUnderlyingObject){GIR_UNDERLYING_FORWARDS, ir->phi.incoming[0].value};
    }
    default:;
    }

    return (GirUnderlyingObject){GIR_UNDERLYING_NONE, GIR_INVALID_VALUE};
}

GirSideEffect
gir_ir_side_effects(const GirIR *ir) {
    switch (ir->kind) {
    case GIR_IR_TYPE:
    case GIR_IR_CONST:
    case GIR_IR_VARIABLE:
    case GIR_IR_ARRAY:
    case GIR_IR_INDEX:
    case GIR_IR_VIEW: return GIR_SIDE_EFFECT_EMPTY;
    case GIR_IR_CONSTRUCT_BUFFER:
    case GIR_IR_CONSTRUCT_IMAGE:
    case GIR_IR_SWAPCHAIN_IMAGE: return GIR_SIDE_EFFECT_DEFINES;
    case GIR_IR_ACQUIRE_NEXT_IMAGE: return GIR_SIDE_EFFECT_DEFINES | GIR_SIDE_EFFECT_EXTERNAL;
    case GIR_IR_EXPORT:
        return GIR_SIDE_EFFECT_MEMORY | GIR_SIDE_EFFECT_SYNC | GIR_SIDE_EFFECT_EXTERNAL;
    case GIR_IR_CLEAR:
    case GIR_IR_FILL_BUFFER:
    case GIR_IR_UPDATE_BUFFER: return GIR_SIDE_EFFECT_WRITE | GIR_SIDE_EFFECT_COMMAND;
    case GIR_IR_BLIT:
    case GIR_IR_COPY_BUFFER_TO_IMAGE:
    case GIR_IR_COPY_IMAGE_TO_BUFFER:
    case GIR_IR_COPY_BUFFER:
    case GIR_IR_COPY_IMAGE:
    case GIR_IR_RESOLVE_IMAGE: return GIR_SIDE_EFFECT_MEMORY | GIR_SIDE_EFFECT_COMMAND;
    case GIR_IR_LABEL:
    case GIR_IR_SELECTION_MERGE:
    case GIR_IR_PHI: return GIR_SIDE_EFFECT_CONTROL;
    case GIR_IR_BRANCH:
    case GIR_IR_BRANCH_CONDITIONAL:
    case GIR_IR_RETURN: return GIR_SIDE_EFFECT_CONTROL | GIR_SIDE_EFFECT_TERMINATOR;
    }

    return GIR_SIDE_EFFECT_EMPTY;
}

GIR_BOOL
gir_ir_is_terminator(const GirIR *ir) {
    return (gir_ir_side_effects(ir) & GIR_SIDE_EFFECT_TERMINATOR) != 0;
}

GIR_BOOL
gir_ir_opens_region(const GirIR *ir) {
    switch (ir->kind) {
    default: return false;
    }
}

GIR_BOOL
gir_ir_closes_region(const GirIR *ir) {
    switch (ir->kind) {
    default: return false;
    }
}

GIR_BOOL
gir_ir_is_barrier(const GirIR *ir) {
    switch (ir->kind) {
    default: return false;
    }
}

static GIR_BOOL
gir_ir_operand_slot(const GirIR *ir, u32 slot, GirValueId *operand) {
    GirValueId slots[7];
    u32 slots_len = 0;
    switch (ir->kind) {
    case GIR_IR_VARIABLE: {
        slots[0] = ir->variable.name;
        slots_len = 1;
        break;
    }
    case GIR_IR_ARRAY: {
        if (slot > ir->array.elements_len) {
            return false;
        }

        *operand = slot == 0 ? ir->array.ty : ir->array.elements[slot - 1];

        return true;
    }
    case GIR_IR_INDEX: {
        slots[0] = ir->index.array;
        slots[1] = ir->index.index;
        slots_len = 2;
        break;
    }
    case GIR_IR_CONSTRUCT_BUFFER: {
        slots[0] = ir->construct_buffer.size;
        slots[1] = ir->construct_buffer.initial_access;
        slots[2] = ir->construct_buffer.name;
        slots_len = 3;
        break;
    }
    case GIR_IR_CONSTRUCT_IMAGE: {
        slots[0] = ir->construct_image.extent;
        slots[1] = ir->construct_image.base_level;
        slots[2] = ir->construct_image.level_count;
        slots[3] = ir->construct_image.base_layer;
        slots[4] = ir->construct_image.layer_count;
        slots[5] = ir->construct_image.initial_access;
        slots[6] = ir->construct_image.name;
        slots_len = 7;
        break;
    }
    case GIR_IR_VIEW: {
        slots[0] = ir->view.image;
        slots_len = 1;
        break;
    }
    case GIR_IR_ACQUIRE_NEXT_IMAGE: {
        slots[0] = ir->acquire_next_image.swapchain;
        slots_len = 1;
        break;
    }
    case GIR_IR_SWAPCHAIN_IMAGE: {
        slots[0] = ir->swapchain_image.swapchain;
        slots[1] = ir->swapchain_image.acquire;
        slots_len = 2;
        break;
    }
    case GIR_IR_EXPORT: {
        slots[0] = ir->export.resource;
        slots[1] = ir->export.access;
        slots_len = 2;
        break;
    }
    case GIR_IR_CLEAR: {
        slots[0] = ir->clear.attachment;
        slots[1] = ir->clear.color;
        slots_len = 2;
        break;
    }
    case GIR_IR_BLIT: {
        slots[0] = ir->blit.src;
        slots[1] = ir->blit.dst;
        slots_len = 2;
        break;
    }
    case GIR_IR_COPY_BUFFER: {
        slots[0] = ir->copy_buffer.src;
        slots[1] = ir->copy_buffer.dst;
        slots_len = 2;
        break;
    }
    case GIR_IR_COPY_IMAGE: {
        slots[0] = ir->copy_image.src;
        slots[1] = ir->copy_image.dst;
        slots_len = 2;
        break;
    }
    case GIR_IR_RESOLVE_IMAGE: {
        slots[0] = ir->resolve_image.src;
        slots[1] = ir->resolve_image.dst;
        slots_len = 2;
        break;
    }
    case GIR_IR_COPY_BUFFER_TO_IMAGE: {
        slots[0] = ir->copy_buffer_to_image.buffer;
        slots[1] = ir->copy_buffer_to_image.image;
        slots_len = 2;
        break;
    }
    case GIR_IR_COPY_IMAGE_TO_BUFFER: {
        slots[0] = ir->copy_image_to_buffer.image;
        slots[1] = ir->copy_image_to_buffer.buffer;
        slots_len = 2;
        break;
    }
    case GIR_IR_FILL_BUFFER: {
        slots[0] = ir->fill_buffer.buffer;
        slots_len = 1;
        break;
    }
    case GIR_IR_UPDATE_BUFFER: {
        slots[0] = ir->update_buffer.buffer;
        slots[1] = ir->update_buffer.source;
        slots_len = 2;
        break;
    }
    case GIR_IR_BRANCH_CONDITIONAL: {
        slots[0] = ir->branch_conditional.condition;
        slots_len = 1;
        break;
    }
    case GIR_IR_PHI: {
        if (slot >= ir->phi.incoming_len) {
            return false;
        }

        *operand = ir->phi.incoming[slot].value;

        return true;
    }
    case GIR_IR_TYPE:
    case GIR_IR_CONST:
    case GIR_IR_LABEL:
    case GIR_IR_SELECTION_MERGE:
    case GIR_IR_BRANCH:
    case GIR_IR_RETURN: break;
    }

    if (slot >= slots_len) {
        return false;
    }

    *operand = slots[slot];

    return true;
}

GIR_BOOL
gir_ir_next_operand(const GirIR *ir, u32 *cursor, GirValueId *operand) {
    while (gir_ir_operand_slot(ir, *cursor, operand)) {
        ++*cursor;
        if (*operand != GIR_INVALID_VALUE) {
            return true;
        }
    }

    return false;
}

static GIR_BOOL
gir_ir_effect_slot(const GirIR *ir, u32 slot, GirResourceEffect *effect) {
    GirResourceEffect slots[2];
    u32 slots_len = 0;
    switch (ir->kind) {
    case GIR_IR_EXPORT: {
        slots[0] = (GirResourceEffect){ir->export.resource, GIR_ACCESS_EMPTY, ir->export.access};
        slots_len = 1;
        break;
    }
    case GIR_IR_CLEAR: {
        slots[0] = (GirResourceEffect){ir->clear.attachment, GIR_ACCESS_CLEAR, GIR_INVALID_VALUE};
        slots_len = 1;
        break;
    }
    case GIR_IR_BLIT: {
        slots[0] = (GirResourceEffect){ir->blit.src, GIR_ACCESS_BLIT_READ, GIR_INVALID_VALUE};
        slots[1] = (GirResourceEffect){ir->blit.dst, GIR_ACCESS_BLIT_WRITE, GIR_INVALID_VALUE};
        slots_len = 2;
        break;
    }
    case GIR_IR_COPY_BUFFER_TO_IMAGE: {
        slots[0] = (GirResourceEffect){
            ir->copy_buffer_to_image.buffer,
            GIR_ACCESS_COPY_READ,
            GIR_INVALID_VALUE
        };
        slots[1] = (GirResourceEffect){
            ir->copy_buffer_to_image.image,
            GIR_ACCESS_COPY_WRITE,
            GIR_INVALID_VALUE
        };
        slots_len = 2;
        break;
    }
    case GIR_IR_COPY_IMAGE_TO_BUFFER: {
        slots[0] = (GirResourceEffect){
            ir->copy_image_to_buffer.image,
            GIR_ACCESS_COPY_READ,
            GIR_INVALID_VALUE
        };
        slots[1] = (GirResourceEffect){
            ir->copy_image_to_buffer.buffer,
            GIR_ACCESS_COPY_WRITE,
            GIR_INVALID_VALUE
        };
        slots_len = 2;
        break;
    }
    case GIR_IR_COPY_BUFFER: {
        slots[0] =
            (GirResourceEffect){ir->copy_buffer.src, GIR_ACCESS_COPY_READ, GIR_INVALID_VALUE};
        slots[1] =
            (GirResourceEffect){ir->copy_buffer.dst, GIR_ACCESS_COPY_WRITE, GIR_INVALID_VALUE};
        slots_len = 2;
        break;
    }
    case GIR_IR_COPY_IMAGE: {
        slots[0] = (GirResourceEffect){ir->copy_image.src, GIR_ACCESS_COPY_READ, GIR_INVALID_VALUE};
        slots[1] =
            (GirResourceEffect){ir->copy_image.dst, GIR_ACCESS_COPY_WRITE, GIR_INVALID_VALUE};
        slots_len = 2;
        break;
    }
    case GIR_IR_FILL_BUFFER: {
        slots[0] = (GirResourceEffect){ir->fill_buffer.buffer, GIR_ACCESS_CLEAR, GIR_INVALID_VALUE};
        slots_len = 1;
        break;
    }
    case GIR_IR_UPDATE_BUFFER: {
        slots[0] =
            (GirResourceEffect){ir->update_buffer.buffer, GIR_ACCESS_CLEAR, GIR_INVALID_VALUE};
        slots_len = 1;
        break;
    }
    case GIR_IR_RESOLVE_IMAGE: {
        slots[0] =
            (GirResourceEffect){ir->resolve_image.src, GIR_ACCESS_RESOLVE_READ, GIR_INVALID_VALUE};
        slots[1] =
            (GirResourceEffect){ir->resolve_image.dst, GIR_ACCESS_RESOLVE_WRITE, GIR_INVALID_VALUE};
        slots_len = 2;
        break;
    }
    default:;
    }

    if (slot >= slots_len) {
        return false;
    }

    *effect = slots[slot];

    return true;
}

GIR_BOOL
gir_ir_next_resource_effect(const GirIR *ir, u32 *cursor, GirResourceEffect *effect) {
    while (gir_ir_effect_slot(ir, *cursor, effect)) {
        ++*cursor;
        if (effect->resource != GIR_INVALID_VALUE) {
            return true;
        }
    }

    return false;
}

GirResourceResolution
gir_ir_resolution_for(GirValueId id, const GirIR *ir, const GirResourceResolution *next) {
    const GirUnderlyingObject object = gir_ir_underlying_object(ir);
    GirResourceResolution resolution = {
        .root = id,
        .base = GIR_INVALID_VALUE,
        .is_through_array = false,
        .range = gir_subresource_whole(),
    };
    switch (object.kind) {
    case GIR_UNDERLYING_BASE: {
        resolution.base = id;
        break;
    }
    case GIR_UNDERLYING_FORWARDS: {
        if (next) {
            resolution = *next;
        } else {
            resolution.root = object.next;
        }

        if (ir->kind == GIR_IR_VIEW) {
            resolution.range = ir->view.range;
        }

        break;
    }
    case GIR_UNDERLYING_ELEMENT: {
        resolution.base = next ? next->base : GIR_INVALID_VALUE;
        resolution.is_through_array = true;
        break;
    }
    case GIR_UNDERLYING_NONE: break;
    }

    return resolution;
}
