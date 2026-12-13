#include "gir_ir.h"

#include <float.h>
#include <stdio.h>

GIR_BOOL
gir_descriptor_image_value(const GirDescriptor *descriptor, GirValueId *image) {
    if (descriptor->kind != GIR_DESCRIPTOR_KIND_IMAGE &&
        descriptor->kind != GIR_DESCRIPTOR_KIND_COMBINED_IMAGE_SAMPLER) {
        return false;
    }

    *image = descriptor->image;

    return true;
}

GIR_BOOL
gir_descriptor_buffer_value(const GirDescriptor *descriptor, GirValueId *buffer) {
    if (descriptor->kind != GIR_DESCRIPTOR_KIND_TEXEL_BUFFER &&
        descriptor->kind != GIR_DESCRIPTOR_KIND_BUFFER &&
        descriptor->kind != GIR_DESCRIPTOR_KIND_ACCELERATION_STRUCTURE) {
        return false;
    }

    *buffer = descriptor->buffer;

    return true;
}

GIR_BOOL
gir_descriptor_resource(const GirDescriptor *descriptor, GirValueId *resource) {
    return gir_descriptor_image_value(descriptor, resource) ||
           gir_descriptor_buffer_value(descriptor, resource);
}

GIR_BOOL
gir_descriptor_supports_type(const GirDescriptor *descriptor, GirDescriptorType type) {
    switch (descriptor->kind) {
    case GIR_DESCRIPTOR_KIND_SAMPLER: return type == GIR_DESCRIPTOR_TYPE_SAMPLER;
    case GIR_DESCRIPTOR_KIND_IMAGE:
        return type == GIR_DESCRIPTOR_TYPE_SAMPLED_IMAGE ||
               type == GIR_DESCRIPTOR_TYPE_STORAGE_IMAGE ||
               type == GIR_DESCRIPTOR_TYPE_INPUT_ATTACHMENT;
    case GIR_DESCRIPTOR_KIND_COMBINED_IMAGE_SAMPLER:
        return type == GIR_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    case GIR_DESCRIPTOR_KIND_TEXEL_BUFFER:
        return type == GIR_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER ||
               type == GIR_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER;
    case GIR_DESCRIPTOR_KIND_BUFFER:
        return type == GIR_DESCRIPTOR_TYPE_UNIFORM_BUFFER ||
               type == GIR_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    case GIR_DESCRIPTOR_KIND_ACCELERATION_STRUCTURE:
        return type == GIR_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE;
    }

    return false;
}

GIR_BOOL
gir_draw_count_buffer(const GirDrawCount *count, GirValueId *buffer) {
    if (count->buffer == GIR_INVALID_VALUE) {
        return false;
    }

    *buffer = count->buffer;

    return true;
}

u32
gir_scaled(u64 count, f32 scale) {
    const f64 result = (f64)count * (f64)scale;
    if (result != result || result > DBL_MAX || result < -DBL_MAX) {
        fprintf(
            stderr,
            "gir: invocation count %llu scaled by %f is not a number, it is taken to be none\n",
            (unsigned long long)count,
            (f64)scale
        );
        return 0;
    }

    if (result <= 0.0) {
        return 0;
    }

    if (result >= 4294967295.0) {
        return ~(u32)0;
    }

    u32 rounded = (u32)result;
    if ((f64)rounded < result) {
        ++rounded;
    }

    return rounded;
}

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

GirAspect
gir_format_aspect(GirFormat format) {
    switch (format) {
    case GIR_FORMAT_D16_UNORM:
    case GIR_FORMAT_D24_PLUS:
    case GIR_FORMAT_D32_FLOAT: return GIR_ASPECT_DEPTH;
    case GIR_FORMAT_S8_UINT: return GIR_ASPECT_STENCIL;
    case GIR_FORMAT_D24_PLUS_S8_UINT:
    case GIR_FORMAT_D32_FLOAT_S8_UINT: return GIR_ASPECT_DEPTH | GIR_ASPECT_STENCIL;
    default: return GIR_ASPECT_COLOR;
    }
}

GIR_BOOL
gir_barrier_is_memory(const GirBarrier *barrier) {
    return barrier->resource == GIR_INVALID_VALUE;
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
    case GIR_IR_COPY_ACCELERATION_STRUCTURE: {
        return (GirUnderlyingObject){GIR_UNDERLYING_FORWARDS, ir->copy_acceleration_structure.dst};
    }
    case GIR_IR_WRITE_ACCELERATION_STRUCTURE_PROPERTIES: {
        return (
            GirUnderlyingObject
        ){GIR_UNDERLYING_FORWARDS, ir->write_acceleration_structure_properties.source};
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
    case GIR_IR_PASS_RESULT: {
        return (GirUnderlyingObject){GIR_UNDERLYING_FORWARDS, ir->pass_result.resource};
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
    case GIR_IR_VIEW:
    case GIR_IR_PASS_RESULT: return GIR_SIDE_EFFECT_EMPTY;
    case GIR_IR_CONSTRUCT_BUFFER:
    case GIR_IR_CONSTRUCT_IMAGE:
    case GIR_IR_SWAPCHAIN_IMAGE:
    case GIR_IR_CONSTRUCT_QUERY_POOL: return GIR_SIDE_EFFECT_DEFINES;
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
    case GIR_IR_RESOLVE_IMAGE:
    case GIR_IR_BUILD_ACCELERATION_STRUCTURES:
    case GIR_IR_COPY_ACCELERATION_STRUCTURE:
        return GIR_SIDE_EFFECT_MEMORY | GIR_SIDE_EFFECT_COMMAND;
    case GIR_IR_WRITE_ACCELERATION_STRUCTURE_PROPERTIES:
        return GIR_SIDE_EFFECT_READ | GIR_SIDE_EFFECT_COMMAND | GIR_SIDE_EFFECT_EXTERNAL;
    case GIR_IR_BEGIN_RENDERING:
        return GIR_SIDE_EFFECT_MEMORY | GIR_SIDE_EFFECT_COMMAND | GIR_SIDE_EFFECT_STATE;
    case GIR_IR_BEGIN_COMPUTE:
        return GIR_SIDE_EFFECT_MEMORY | GIR_SIDE_EFFECT_SYNC | GIR_SIDE_EFFECT_COMMAND |
               GIR_SIDE_EFFECT_STATE;
    case GIR_IR_END_RENDERING:
    case GIR_IR_END_COMPUTE: return GIR_SIDE_EFFECT_COMMAND;
    case GIR_IR_BIND_PIPELINE:
    case GIR_IR_SET_STATE: return GIR_SIDE_EFFECT_STATE;
    case GIR_IR_BIND_VERTEX_BUFFERS:
    case GIR_IR_BIND_INDEX_BUFFER:
        return GIR_SIDE_EFFECT_READ | GIR_SIDE_EFFECT_STATE | GIR_SIDE_EFFECT_COMMAND;
    case GIR_IR_WRITE_DESCRIPTOR:
        return GIR_SIDE_EFFECT_READ | GIR_SIDE_EFFECT_SYNC | GIR_SIDE_EFFECT_STATE;
    case GIR_IR_DRAW:
    case GIR_IR_DRAW_INDEXED:
    case GIR_IR_DRAW_MESH_TASKS:
    case GIR_IR_TRACE_RAYS: return GIR_SIDE_EFFECT_COMMAND | GIR_SIDE_EFFECT_READS_STATE;
    case GIR_IR_CALL_OPAQUE:
        return GIR_SIDE_EFFECT_COMMAND | GIR_SIDE_EFFECT_READS_STATE | GIR_SIDE_EFFECT_HOST;
    case GIR_IR_DRAW_INDIRECT:
    case GIR_IR_DRAW_MESH_TASKS_INDIRECT:
        return GIR_SIDE_EFFECT_COMMAND | GIR_SIDE_EFFECT_READS_STATE | GIR_SIDE_EFFECT_READ |
               GIR_SIDE_EFFECT_SYNC;
    case GIR_IR_DISPATCH: {
        const GirSideEffect base = GIR_SIDE_EFFECT_COMMAND | GIR_SIDE_EFFECT_READS_STATE;
        const GIR_BOOL is_indirect = ir->dispatch.size.kind == GIR_DISPATCH_SIZE_INDIRECT;

        return is_indirect ? base | GIR_SIDE_EFFECT_READ | GIR_SIDE_EFFECT_SYNC : base;
    }
    case GIR_IR_LABEL:
    case GIR_IR_SELECTION_MERGE:
    case GIR_IR_PHI: return GIR_SIDE_EFFECT_CONTROL;
    case GIR_IR_BRANCH:
    case GIR_IR_BRANCH_CONDITIONAL:
    case GIR_IR_RETURN: return GIR_SIDE_EFFECT_CONTROL | GIR_SIDE_EFFECT_TERMINATOR;
    case GIR_IR_BARRIER:
    case GIR_IR_QUEUE_SYNC: return GIR_SIDE_EFFECT_SYNC | GIR_SIDE_EFFECT_COMMAND;
    }

    return GIR_SIDE_EFFECT_EMPTY;
}

GIR_BOOL
gir_ir_is_terminator(const GirIR *ir) {
    return (gir_ir_side_effects(ir) & GIR_SIDE_EFFECT_TERMINATOR) != 0;
}

GIR_BOOL
gir_ir_opens_region(const GirIR *ir) {
    return ir->kind == GIR_IR_BEGIN_RENDERING || ir->kind == GIR_IR_BEGIN_COMPUTE;
}

GIR_BOOL
gir_ir_closes_region(const GirIR *ir) {
    return ir->kind == GIR_IR_END_RENDERING || ir->kind == GIR_IR_END_COMPUTE;
}

GirDrawContext *
gir_ir_draw_context(GirIR *ir) {
    switch (ir->kind) {
    case GIR_IR_DRAW: return &ir->draw.context;
    case GIR_IR_DRAW_INDEXED: return &ir->draw_indexed.context;
    case GIR_IR_DRAW_INDIRECT: return &ir->draw_indirect.context;
    case GIR_IR_DRAW_MESH_TASKS: return &ir->draw_mesh_tasks.context;
    case GIR_IR_DRAW_MESH_TASKS_INDIRECT: return &ir->draw_mesh_tasks_indirect.context;
    case GIR_IR_CALL_OPAQUE: return &ir->call_opaque.context;
    default: return GIR_NULLPTR;
    }
}

const GirPipelineId *
gir_ir_pipeline_of(const GirIR *ir) {
    switch (ir->kind) {
    case GIR_IR_DRAW: return &ir->draw.context.pipeline;
    case GIR_IR_DRAW_INDEXED: return &ir->draw_indexed.context.pipeline;
    case GIR_IR_DRAW_INDIRECT: return &ir->draw_indirect.context.pipeline;
    case GIR_IR_DRAW_MESH_TASKS: return &ir->draw_mesh_tasks.context.pipeline;
    case GIR_IR_DRAW_MESH_TASKS_INDIRECT: return &ir->draw_mesh_tasks_indirect.context.pipeline;
    case GIR_IR_DISPATCH: return &ir->dispatch.pipeline;
    case GIR_IR_TRACE_RAYS: return &ir->trace_rays.pipeline;
    case GIR_IR_CALL_OPAQUE: return &ir->call_opaque.context.pipeline;
    default: return GIR_NULLPTR;
    }
}

static GIR_BOOL
gir_ir_attachment_operand(
    const GirAttachment *attachments, u32 attachments_len, u32 slot, GirValueId *operand
) {
    if (slot >= attachments_len * 2) {
        return false;
    }

    const GirAttachment *attachment = &attachments[slot / 2];
    *operand = slot % 2 == 0 ? attachment->resource : attachment->access;

    return true;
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
    case GIR_IR_BUILD_ACCELERATION_STRUCTURES: {
        const GirBuildAccelerationStructures *build = &ir->build_acceleration_structures;
        if (slot == 0) {
            *operand = build->builds;

            return true;
        }

        return gir_ir_attachment_operand(build->resources, build->resources_len, slot - 1, operand);
    }
    case GIR_IR_WRITE_ACCELERATION_STRUCTURE_PROPERTIES: {
        slots[0] = ir->write_acceleration_structure_properties.source;
        slots[1] = ir->write_acceleration_structure_properties.queries;
        slots_len = 2;
        break;
    }
    case GIR_IR_COPY_ACCELERATION_STRUCTURE: {
        slots[0] = ir->copy_acceleration_structure.src;
        slots[1] = ir->copy_acceleration_structure.dst;
        slots_len = 2;
        break;
    }
    case GIR_IR_BEGIN_RENDERING: {
        const GirBeginRendering *begin = &ir->begin_rendering;
        if (gir_ir_attachment_operand(begin->attachments, begin->attachments_len, slot, operand)) {
            return true;
        }

        slot -= begin->attachments_len * 2;
        if (slot < begin->clears_len) {
            *operand = begin->clears[slot].color;

            return true;
        }

        slot -= begin->clears_len;
        slots[0] = begin->render_area;
        slots[1] = begin->name;
        slots_len = 2;
        break;
    }
    case GIR_IR_BEGIN_COMPUTE: {
        const GirBeginCompute *begin = &ir->begin_compute;
        if (gir_ir_attachment_operand(begin->attachments, begin->attachments_len, slot, operand)) {
            return true;
        }

        slot -= begin->attachments_len * 2;
        slots[0] = begin->name;
        slots_len = 1;
        break;
    }
    case GIR_IR_BIND_PIPELINE: {
        slots[0] = ir->bind_pipeline.pass;
        slots_len = 1;
        break;
    }
    case GIR_IR_END_RENDERING: {
        slots[0] = ir->end_rendering.pass;
        slots_len = 1;
        break;
    }
    case GIR_IR_END_COMPUTE: {
        slots[0] = ir->end_compute.pass;
        slots_len = 1;
        break;
    }
    case GIR_IR_PASS_RESULT: {
        slots[0] = ir->pass_result.completion;
        slots[1] = ir->pass_result.resource;
        slots_len = 2;
        break;
    }
    case GIR_IR_SET_STATE: {
        const GirStateChange *change = &ir->set_state.change;
        GirValueId source = GIR_INVALID_VALUE;
        if (change->kind == GIR_STATE_PUSH_FROM) {
            source = change->push_from.source;
        } else if (change->kind == GIR_STATE_PUSH_ADDRESS) {
            source = change->push_address.buffer;
        }

        slots[0] = source;
        slots[1] = ir->set_state.pass;
        slots_len = 2;
        break;
    }
    case GIR_IR_BIND_VERTEX_BUFFERS: {
        slots[0] = ir->bind_vertex_buffers.buffers;
        slots[1] = ir->bind_vertex_buffers.offsets;
        slots[2] = ir->bind_vertex_buffers.pass;
        slots_len = 3;
        break;
    }
    case GIR_IR_BIND_INDEX_BUFFER: {
        slots[0] = ir->bind_index_buffer.buffer;
        slots[1] = ir->bind_index_buffer.pass;
        slots_len = 2;
        break;
    }
    case GIR_IR_WRITE_DESCRIPTOR: {
        GirValueId resource = GIR_INVALID_VALUE;
        gir_descriptor_resource(&ir->write_descriptor.descriptor, &resource);

        slots[0] = resource;
        slots[1] = ir->write_descriptor.access;
        slots[2] = ir->write_descriptor.pass;
        slots_len = 3;
        break;
    }
    case GIR_IR_DRAW: {
        slots[0] = ir->draw.vertex_count;
        slots[1] = ir->draw.instance_count;
        slots[2] = ir->draw.first_vertex;
        slots[3] = ir->draw.first_instance;
        slots[4] = ir->draw.pass;
        slots_len = 5;
        break;
    }
    case GIR_IR_DRAW_INDEXED: {
        slots[0] = ir->draw_indexed.index_count;
        slots[1] = ir->draw_indexed.instance_count;
        slots[2] = ir->draw_indexed.first_index;
        slots[3] = ir->draw_indexed.vertex_offset;
        slots[4] = ir->draw_indexed.first_instance;
        slots[5] = ir->draw_indexed.pass;
        slots_len = 6;
        break;
    }
    case GIR_IR_DRAW_INDIRECT: {
        slots[0] = ir->draw_indirect.buffer;
        slots[1] = ir->draw_indirect.count.fixed;
        slots[2] = ir->draw_indirect.count.buffer;
        slots[3] = ir->draw_indirect.count.max;
        slots[4] = ir->draw_indirect.pass;
        slots_len = 5;
        break;
    }
    case GIR_IR_DRAW_MESH_TASKS_INDIRECT: {
        slots[0] = ir->draw_mesh_tasks_indirect.buffer;
        slots[1] = ir->draw_mesh_tasks_indirect.count.fixed;
        slots[2] = ir->draw_mesh_tasks_indirect.count.buffer;
        slots[3] = ir->draw_mesh_tasks_indirect.count.max;
        slots[4] = ir->draw_mesh_tasks_indirect.pass;
        slots_len = 5;
        break;
    }
    case GIR_IR_DRAW_MESH_TASKS: {
        slots[0] = ir->draw_mesh_tasks.x;
        slots[1] = ir->draw_mesh_tasks.y;
        slots[2] = ir->draw_mesh_tasks.z;
        slots[3] = ir->draw_mesh_tasks.pass;
        slots_len = 4;
        break;
    }
    case GIR_IR_DISPATCH: {
        slots[0] = ir->dispatch.size.x;
        slots[1] = ir->dispatch.size.y;
        slots[2] = ir->dispatch.size.z;
        slots[3] = ir->dispatch.size.resource;
        slots[4] = ir->dispatch.pass;
        slots_len = 5;
        break;
    }
    case GIR_IR_CALL_OPAQUE: {
        slots[0] = ir->call_opaque.body;
        slots[1] = ir->call_opaque.pass;
        slots_len = 2;
        break;
    }
    case GIR_IR_TRACE_RAYS: {
        slots[0] = ir->trace_rays.width;
        slots[1] = ir->trace_rays.height;
        slots[2] = ir->trace_rays.depth;
        slots[3] = ir->trace_rays.pass;
        slots_len = 4;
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
    case GIR_IR_BARRIER: {
        slots[0] = ir->barrier.resource;
        slots_len = 1;
        break;
    }
    case GIR_IR_TYPE:
    case GIR_IR_CONST:
    case GIR_IR_CONSTRUCT_QUERY_POOL:
    case GIR_IR_LABEL:
    case GIR_IR_SELECTION_MERGE:
    case GIR_IR_BRANCH:
    case GIR_IR_QUEUE_SYNC:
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
gir_ir_attachment_effect(
    const GirAttachment *attachments, u32 attachments_len, u32 slot, GirResourceEffect *effect
) {
    if (slot >= attachments_len) {
        return false;
    }

    *effect = (GirResourceEffect){
        attachments[slot].resource,
        GIR_ACCESS_EMPTY,
        attachments[slot].access,
    };

    return true;
}

static GirResourceEffect
gir_effect(GirValueId resource, GirAccess access) {
    return (GirResourceEffect){resource, access, GIR_INVALID_VALUE};
}

static u32
gir_ir_indirect_effects(GirValueId buffer, const GirDrawCount *count, GirResourceEffect *effects) {
    effects[0] = gir_effect(buffer, GIR_ACCESS_INDIRECT_READ);

    GirValueId count_buffer;
    if (!gir_draw_count_buffer(count, &count_buffer)) {
        return 1;
    }

    effects[1] = gir_effect(count_buffer, GIR_ACCESS_INDIRECT_READ);

    return 2;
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
        slots[0] = gir_effect(ir->clear.attachment, GIR_ACCESS_CLEAR);
        slots_len = 1;
        break;
    }
    case GIR_IR_BLIT: {
        slots[0] = gir_effect(ir->blit.src, GIR_ACCESS_BLIT_READ);
        slots[1] = gir_effect(ir->blit.dst, GIR_ACCESS_BLIT_WRITE);
        slots_len = 2;
        break;
    }
    case GIR_IR_COPY_BUFFER_TO_IMAGE: {
        slots[0] = gir_effect(ir->copy_buffer_to_image.buffer, GIR_ACCESS_COPY_READ);
        slots[1] = gir_effect(ir->copy_buffer_to_image.image, GIR_ACCESS_COPY_WRITE);
        slots_len = 2;
        break;
    }
    case GIR_IR_COPY_IMAGE_TO_BUFFER: {
        slots[0] = gir_effect(ir->copy_image_to_buffer.image, GIR_ACCESS_COPY_READ);
        slots[1] = gir_effect(ir->copy_image_to_buffer.buffer, GIR_ACCESS_COPY_WRITE);
        slots_len = 2;
        break;
    }
    case GIR_IR_COPY_BUFFER: {
        slots[0] = gir_effect(ir->copy_buffer.src, GIR_ACCESS_COPY_READ);
        slots[1] = gir_effect(ir->copy_buffer.dst, GIR_ACCESS_COPY_WRITE);
        slots_len = 2;
        break;
    }
    case GIR_IR_COPY_IMAGE: {
        slots[0] = gir_effect(ir->copy_image.src, GIR_ACCESS_COPY_READ);
        slots[1] = gir_effect(ir->copy_image.dst, GIR_ACCESS_COPY_WRITE);
        slots_len = 2;
        break;
    }
    case GIR_IR_FILL_BUFFER: {
        slots[0] = gir_effect(ir->fill_buffer.buffer, GIR_ACCESS_CLEAR);
        slots_len = 1;
        break;
    }
    case GIR_IR_UPDATE_BUFFER: {
        slots[0] = gir_effect(ir->update_buffer.buffer, GIR_ACCESS_CLEAR);
        slots_len = 1;
        break;
    }
    case GIR_IR_RESOLVE_IMAGE: {
        slots[0] = gir_effect(ir->resolve_image.src, GIR_ACCESS_RESOLVE_READ);
        slots[1] = gir_effect(ir->resolve_image.dst, GIR_ACCESS_RESOLVE_WRITE);
        slots_len = 2;
        break;
    }
    case GIR_IR_BUILD_ACCELERATION_STRUCTURES: {
        const GirBuildAccelerationStructures *build = &ir->build_acceleration_structures;
        return gir_ir_attachment_effect(build->resources, build->resources_len, slot, effect);
    }
    case GIR_IR_WRITE_ACCELERATION_STRUCTURE_PROPERTIES: {
        slots[0] = gir_effect(
            ir->write_acceleration_structure_properties.source,
            GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_READ
        );
        slots_len = 1;
        break;
    }
    case GIR_IR_COPY_ACCELERATION_STRUCTURE: {
        slots[0] = gir_effect(
            ir->copy_acceleration_structure.src,
            GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_READ
        );
        slots[1] = gir_effect(
            ir->copy_acceleration_structure.dst,
            GIR_ACCESS_ACCELERATION_STRUCTURE_BUILD_WRITE
        );
        slots_len = 2;
        break;
    }
    case GIR_IR_BEGIN_RENDERING: {
        const GirBeginRendering *begin = &ir->begin_rendering;
        return gir_ir_attachment_effect(begin->attachments, begin->attachments_len, slot, effect);
    }
    case GIR_IR_BEGIN_COMPUTE: {
        const GirBeginCompute *begin = &ir->begin_compute;
        return gir_ir_attachment_effect(begin->attachments, begin->attachments_len, slot, effect);
    }
    case GIR_IR_WRITE_DESCRIPTOR: {
        GirValueId resource = GIR_INVALID_VALUE;
        gir_descriptor_resource(&ir->write_descriptor.descriptor, &resource);

        slots[0] = (GirResourceEffect){resource, GIR_ACCESS_EMPTY, ir->write_descriptor.access};
        slots_len = 1;
        break;
    }
    case GIR_IR_BIND_VERTEX_BUFFERS: {
        slots[0] = gir_effect(ir->bind_vertex_buffers.buffers, GIR_ACCESS_ATTRIBUTE_READ);
        slots_len = 1;
        break;
    }
    case GIR_IR_BIND_INDEX_BUFFER: {
        slots[0] = gir_effect(ir->bind_index_buffer.buffer, GIR_ACCESS_INDEX_READ);
        slots_len = 1;
        break;
    }
    case GIR_IR_DISPATCH: {
        if (ir->dispatch.size.kind == GIR_DISPATCH_SIZE_INDIRECT) {
            slots[0] = gir_effect(ir->dispatch.size.resource, GIR_ACCESS_INDIRECT_READ);
            slots_len = 1;
        }

        break;
    }
    case GIR_IR_DRAW_INDIRECT: {
        slots_len =
            gir_ir_indirect_effects(ir->draw_indirect.buffer, &ir->draw_indirect.count, slots);
        break;
    }
    case GIR_IR_DRAW_MESH_TASKS_INDIRECT: {
        slots_len = gir_ir_indirect_effects(
            ir->draw_mesh_tasks_indirect.buffer,
            &ir->draw_mesh_tasks_indirect.count,
            slots
        );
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
