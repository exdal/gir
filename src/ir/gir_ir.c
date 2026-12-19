#include "ir/gir_ir.h"

#include "gir/gir_module.h"

#include <float.h>
#include <stdio.h>
#include <string.h>

GIR_BOOL
gir_descriptor_image_value(const GirDescriptor *descriptor, GirValueId *image) {
    switch (descriptor->kind) {
    default: return false;
    case GIR_DESCRIPTOR_KIND_IMAGE:
    case GIR_DESCRIPTOR_KIND_COMBINED_IMAGE_SAMPLER:;
    }

    *image = descriptor->image;

    return true;
}

GIR_BOOL
gir_descriptor_buffer_value(const GirDescriptor *descriptor, GirValueId *buffer) {
    switch (descriptor->kind) {
    default: return false;
    case GIR_DESCRIPTOR_KIND_TEXEL_BUFFER:
    case GIR_DESCRIPTOR_KIND_BUFFER:
    case GIR_DESCRIPTOR_KIND_ACCELERATION_STRUCTURE:;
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
gir_descriptor_is_sampler_null(const GirDescriptor *descriptor) {
    const GIR_BOOL has_sampler = descriptor->kind == GIR_DESCRIPTOR_KIND_SAMPLER ||
                                 descriptor->kind == GIR_DESCRIPTOR_KIND_COMBINED_IMAGE_SAMPLER;

    return has_sampler && descriptor->sampler.handle == 0;
}

GIR_BOOL
gir_descriptor_is_view_null(const GirDescriptor *descriptor) {
    return descriptor->kind == GIR_DESCRIPTOR_KIND_TEXEL_BUFFER && descriptor->view.handle == 0;
}

GIR_BOOL
gir_descriptor_is_acceleration_structure_null(const GirDescriptor *descriptor) {
    return descriptor->kind == GIR_DESCRIPTOR_KIND_ACCELERATION_STRUCTURE &&
           descriptor->acceleration_structure.handle == 0;
}

GIR_BOOL
gir_descriptor_is_range_invalid(const GirDescriptor *descriptor) {
    if (descriptor->kind != GIR_DESCRIPTOR_KIND_BUFFER) {
        return false;
    }

    return descriptor->range == 0 || (descriptor->range != GIR_WHOLE_SIZE &&
                                      descriptor->offset + descriptor->range < descriptor->offset);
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
        rounded++;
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

u32
gir_format_size(GirFormat format) {
    switch (format) {
    case GIR_FORMAT_R8_UNORM:
    case GIR_FORMAT_R8_SNORM:
    case GIR_FORMAT_R8_UINT:
    case GIR_FORMAT_R8_SINT:
    case GIR_FORMAT_S8_UINT: return 1;
    case GIR_FORMAT_RG8_UNORM:
    case GIR_FORMAT_RG8_SNORM:
    case GIR_FORMAT_RG8_UINT:
    case GIR_FORMAT_RG8_SINT:
    case GIR_FORMAT_R16_UNORM:
    case GIR_FORMAT_R16_SNORM:
    case GIR_FORMAT_R16_UINT:
    case GIR_FORMAT_R16_SINT:
    case GIR_FORMAT_R16_FLOAT:
    case GIR_FORMAT_D16_UNORM: return 2;
    case GIR_FORMAT_RGBA8_UNORM:
    case GIR_FORMAT_RGBA8_SRGB:
    case GIR_FORMAT_RGBA8_SNORM:
    case GIR_FORMAT_RGBA8_UINT:
    case GIR_FORMAT_RGBA8_SINT:
    case GIR_FORMAT_BGRA8_UNORM:
    case GIR_FORMAT_BGRA8_SRGB:
    case GIR_FORMAT_RGB10A2_UNORM:
    case GIR_FORMAT_RGB10A2_UINT:
    case GIR_FORMAT_RG11B10_UFLOAT:
    case GIR_FORMAT_RGB9E5_UFLOAT:
    case GIR_FORMAT_RG16_UNORM:
    case GIR_FORMAT_RG16_SNORM:
    case GIR_FORMAT_RG16_UINT:
    case GIR_FORMAT_RG16_SINT:
    case GIR_FORMAT_RG16_FLOAT:
    case GIR_FORMAT_R32_UINT:
    case GIR_FORMAT_R32_SINT:
    case GIR_FORMAT_R32_FLOAT:
    case GIR_FORMAT_D32_FLOAT: return 4;
    case GIR_FORMAT_RGBA16_UNORM:
    case GIR_FORMAT_RGBA16_SNORM:
    case GIR_FORMAT_RGBA16_UINT:
    case GIR_FORMAT_RGBA16_SINT:
    case GIR_FORMAT_RGBA16_FLOAT:
    case GIR_FORMAT_RG32_UINT:
    case GIR_FORMAT_RG32_SINT:
    case GIR_FORMAT_RG32_FLOAT: return 8;
    case GIR_FORMAT_RGB32_UINT:
    case GIR_FORMAT_RGB32_SINT:
    case GIR_FORMAT_RGB32_FLOAT: return 12;
    case GIR_FORMAT_RGBA32_UINT:
    case GIR_FORMAT_RGBA32_SINT:
    case GIR_FORMAT_RGBA32_FLOAT: return 16;
    default: return 0;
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
    default:;
    }

    return (GirUnderlyingObject){GIR_UNDERLYING_NONE, GIR_INVALID_VALUE};
}

GirSideEffect
gir_ir_side_effects(const GirIR *ir) {
    switch (ir->kind) {
    case GIR_IR_TYPE:
    case GIR_IR_CONST:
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

GirDomainFlag *
gir_ir_command_domain(GirIR *ir) {
    switch (ir->kind) {
    case GIR_IR_COPY_BUFFER_TO_IMAGE: return &ir->copy_buffer_to_image.domain;
    case GIR_IR_COPY_IMAGE_TO_BUFFER: return &ir->copy_image_to_buffer.domain;
    case GIR_IR_COPY_BUFFER: return &ir->copy_buffer.domain;
    case GIR_IR_FILL_BUFFER: return &ir->fill_buffer.domain;
    case GIR_IR_UPDATE_BUFFER: return &ir->update_buffer.domain;
    case GIR_IR_COPY_IMAGE: return &ir->copy_image.domain;
    default:;
    }

    return GIR_NULLPTR;
}

GirDomainFlag
gir_ir_domain(const GirIR *ir) {
    GirDomainFlag domain = GIR_DOMAIN_NONE;
    if (ir->kind == GIR_IR_BEGIN_COMPUTE) {
        domain = ir->begin_compute.domain;
    } else {
        const GirDomainFlag *command = gir_ir_command_domain((GirIR *)ir);
        if (command) {
            domain = *command;
        }
    }

    return domain != GIR_DOMAIN_NONE ? domain : GIR_DOMAIN_GRAPHICS;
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
    GirValueId slots[3];
    u32 slots_len = 0;
    switch (ir->kind) {
    case GIR_IR_ARRAY: {
        if (slot > ir->array.elements_len) {
            return false;
        }

        *operand = slot == 0 ? ir->array.ty : ir->array.elements[slot - 1];

        return true;
    }
    case GIR_IR_INDEX: {
        slots[0] = ir->index.array;
        slots_len = 1;
    } break;
    case GIR_IR_CONSTRUCT_BUFFER: {
        slots[0] = ir->construct_buffer.initial_access;
        slots_len = 1;
    } break;
    case GIR_IR_CONSTRUCT_IMAGE: {
        slots[0] = ir->construct_image.initial_access;
        slots_len = 1;
    } break;
    case GIR_IR_VIEW: {
        slots[0] = ir->view.image;
        slots_len = 1;
    } break;
    case GIR_IR_SWAPCHAIN_IMAGE: {
        slots[0] = ir->swapchain_image.acquire;
        slots_len = 1;
    } break;
    case GIR_IR_EXPORT: {
        slots[0] = ir->export.resource;
        slots[1] = ir->export.access;
        slots_len = 2;
    } break;
    case GIR_IR_CLEAR: {
        slots[0] = ir->clear.attachment;
        slots_len = 1;
    } break;
    case GIR_IR_BLIT: {
        slots[0] = ir->blit.src;
        slots[1] = ir->blit.dst;
        slots_len = 2;
    } break;
    case GIR_IR_COPY_BUFFER: {
        slots[0] = ir->copy_buffer.src;
        slots[1] = ir->copy_buffer.dst;
        slots_len = 2;
    } break;
    case GIR_IR_COPY_IMAGE: {
        slots[0] = ir->copy_image.src;
        slots[1] = ir->copy_image.dst;
        slots_len = 2;
    } break;
    case GIR_IR_RESOLVE_IMAGE: {
        slots[0] = ir->resolve_image.src;
        slots[1] = ir->resolve_image.dst;
        slots_len = 2;
    } break;
    case GIR_IR_COPY_BUFFER_TO_IMAGE: {
        slots[0] = ir->copy_buffer_to_image.buffer;
        slots[1] = ir->copy_buffer_to_image.image;
        slots_len = 2;
    } break;
    case GIR_IR_COPY_IMAGE_TO_BUFFER: {
        slots[0] = ir->copy_image_to_buffer.image;
        slots[1] = ir->copy_image_to_buffer.buffer;
        slots_len = 2;
    } break;
    case GIR_IR_FILL_BUFFER: {
        slots[0] = ir->fill_buffer.buffer;
        slots_len = 1;
    } break;
    case GIR_IR_UPDATE_BUFFER: {
        slots[0] = ir->update_buffer.buffer;
        slots_len = 1;
    } break;
    case GIR_IR_BUILD_ACCELERATION_STRUCTURES: {
        const GirBuildAccelerationStructures *build = &ir->build_acceleration_structures;

        return gir_ir_attachment_operand(build->resources, build->resources_len, slot, operand);
    }
    case GIR_IR_WRITE_ACCELERATION_STRUCTURE_PROPERTIES: {
        slots[0] = ir->write_acceleration_structure_properties.source;
        slots[1] = ir->write_acceleration_structure_properties.queries;
        slots_len = 2;
    } break;
    case GIR_IR_COPY_ACCELERATION_STRUCTURE: {
        slots[0] = ir->copy_acceleration_structure.src;
        slots[1] = ir->copy_acceleration_structure.dst;
        slots_len = 2;
    } break;
    case GIR_IR_BEGIN_RENDERING: {
        const GirBeginRendering *begin = &ir->begin_rendering;

        return gir_ir_attachment_operand(begin->attachments, begin->attachments_len, slot, operand);
    }
    case GIR_IR_BEGIN_COMPUTE: {
        const GirBeginCompute *begin = &ir->begin_compute;

        return gir_ir_attachment_operand(begin->attachments, begin->attachments_len, slot, operand);
    }
    case GIR_IR_BIND_PIPELINE: {
        slots[0] = ir->bind_pipeline.pass;
        slots_len = 1;
    } break;
    case GIR_IR_END_RENDERING: {
        slots[0] = ir->end_rendering.pass;
        slots_len = 1;
    } break;
    case GIR_IR_END_COMPUTE: {
        slots[0] = ir->end_compute.pass;
        slots_len = 1;
    } break;
    case GIR_IR_PASS_RESULT: {
        slots[0] = ir->pass_result.completion;
        slots[1] = ir->pass_result.resource;
        slots_len = 2;
    } break;
    case GIR_IR_SET_STATE: {
        const GirStateChange *change = &ir->set_state.change;
        const GIR_BOOL is_address = change->kind == GIR_STATE_PUSH_ADDRESS;

        slots[0] = is_address ? change->push_address.buffer : GIR_INVALID_VALUE;
        slots[1] = ir->set_state.pass;
        slots_len = 2;
    } break;
    case GIR_IR_BIND_VERTEX_BUFFERS: {
        slots[0] = ir->bind_vertex_buffers.buffers;
        slots[1] = ir->bind_vertex_buffers.pass;
        slots_len = 2;
    } break;
    case GIR_IR_BIND_INDEX_BUFFER: {
        slots[0] = ir->bind_index_buffer.buffer;
        slots[1] = ir->bind_index_buffer.pass;
        slots_len = 2;
    } break;
    case GIR_IR_WRITE_DESCRIPTOR: {
        GirValueId resource = GIR_INVALID_VALUE;
        gir_descriptor_resource(&ir->write_descriptor.descriptor, &resource);

        slots[0] = resource;
        slots[1] = ir->write_descriptor.access;
        slots[2] = ir->write_descriptor.pass;
        slots_len = 3;
    } break;
    case GIR_IR_DRAW: {
        slots[0] = ir->draw.pass;
        slots_len = 1;
    } break;
    case GIR_IR_DRAW_INDEXED: {
        slots[0] = ir->draw_indexed.pass;
        slots_len = 1;
    } break;
    case GIR_IR_DRAW_INDIRECT: {
        slots[0] = ir->draw_indirect.buffer;
        slots[1] = ir->draw_indirect.count.buffer;
        slots[2] = ir->draw_indirect.pass;
        slots_len = 3;
    } break;
    case GIR_IR_DRAW_MESH_TASKS_INDIRECT: {
        slots[0] = ir->draw_mesh_tasks_indirect.buffer;
        slots[1] = ir->draw_mesh_tasks_indirect.count.buffer;
        slots[2] = ir->draw_mesh_tasks_indirect.pass;
        slots_len = 3;
    } break;
    case GIR_IR_DRAW_MESH_TASKS: {
        slots[0] = ir->draw_mesh_tasks.pass;
        slots_len = 1;
    } break;
    case GIR_IR_DISPATCH: {
        slots[0] = ir->dispatch.size.resource;
        slots[1] = ir->dispatch.pass;
        slots_len = 2;
    } break;
    case GIR_IR_CALL_OPAQUE: {
        slots[0] = ir->call_opaque.pass;
        slots_len = 1;
    } break;
    case GIR_IR_TRACE_RAYS: {
        slots[0] = ir->trace_rays.pass;
        slots_len = 1;
    } break;
    case GIR_IR_BARRIER: {
        slots[0] = ir->barrier.resource;
        slots_len = 1;
    } break;
    case GIR_IR_TYPE:
    case GIR_IR_CONST:
    case GIR_IR_ACQUIRE_NEXT_IMAGE:
    case GIR_IR_CONSTRUCT_QUERY_POOL:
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
        (*cursor)++;
        if (*operand != GIR_INVALID_VALUE) {
            return true;
        }
    }

    return false;
}

void
gir_shape_write_u32(GirShapeWriter *writer, u32 value) {
    gir_array_reserve(writer->arena, &writer->bytes, writer->bytes.len + (u32)sizeof(value));
    memcpy(&writer->bytes.data[writer->bytes.len], &value, sizeof(value));
    writer->bytes.len += (u32)sizeof(value);
}

static void
gir_shape_write_u64(GirShapeWriter *writer, u64 value) {
    gir_array_reserve(writer->arena, &writer->bytes, writer->bytes.len + (u32)sizeof(value));
    memcpy(&writer->bytes.data[writer->bytes.len], &value, sizeof(value));
    writer->bytes.len += (u32)sizeof(value);
}

static void
gir_shape_write_bool(GirShapeWriter *writer, GIR_BOOL value) {
    gir_shape_write_u32(writer, value ? 1 : 0);
}

static void
gir_shape_write_range(GirShapeWriter *writer, GirSubresource range) {
    gir_shape_write_u32(writer, range.base_level);
    gir_shape_write_u32(writer, range.level_count);
    gir_shape_write_u32(writer, range.base_layer);
    gir_shape_write_u32(writer, range.layer_count);
}

static void
gir_shape_write_attachments(
    GirShapeWriter *writer, const GirAttachment *attachments, u32 attachments_len
) {
    gir_shape_write_u32(writer, attachments_len);
    for (u32 i = 0; i < attachments_len; i++) {
        gir_shape_write_u32(writer, attachments[i].resource);
        gir_shape_write_u32(writer, attachments[i].access);
        gir_shape_write_bool(writer, attachments[i].is_covered);
    }
}

// a copy region's offsets and extents are payload, its subresource decides the barriers
static void
gir_shape_write_buffer_image_copy(
    GirShapeWriter *writer, GIR_BOOL has_region, const GirBufferImageCopy *region
) {
    gir_shape_write_bool(writer, has_region);
    gir_shape_write_u32(writer, region->mip_level);
    gir_shape_write_u32(writer, region->base_layer);
    gir_shape_write_u32(writer, region->layer_count);
    gir_shape_write_u32(writer, region->aspect);
}

static void
gir_shape_write_image_copy(GirShapeWriter *writer, GIR_BOOL has_region, const GirImageCopy *region) {
    gir_shape_write_bool(writer, has_region);
    gir_shape_write_u32(writer, region->src_mip);
    gir_shape_write_u32(writer, region->dst_mip);
    gir_shape_write_u32(writer, region->src_layer);
    gir_shape_write_u32(writer, region->dst_layer);
    gir_shape_write_u32(writer, region->layer_count);
}

// the bytes are payload, the buffers whose addresses are patched over them are values
static void
gir_shape_write_push_constants(GirShapeWriter *writer, const GirPushConstants *push_constants) {
    gir_shape_write_u32(writer, push_constants->addresses.len);
    for (u32 i = 0; i < push_constants->addresses.len; i++) {
        gir_shape_write_u32(writer, push_constants->addresses.data[i].buffer);
    }
}

// compiling reads only the pipeline of a draw's context, the state is the executor's alone
static void
gir_shape_write_context(GirShapeWriter *writer, const GirDrawContext *context) {
    gir_shape_write_u32(writer, context->pipeline);
    gir_shape_write_push_constants(writer, &context->dynamic.push_constants);
}

static void
gir_shape_write_draw_count(GirShapeWriter *writer, const GirDrawCount *count) {
    gir_shape_write_u32(writer, count->buffer);
}

static void
gir_shape_write_descriptor(GirShapeWriter *writer, const GirDescriptor *descriptor) {
    gir_shape_write_u32(writer, descriptor->kind);
    gir_shape_write_u32(writer, descriptor->image);
    gir_shape_write_u32(writer, descriptor->buffer);
    gir_shape_write_bool(writer, gir_descriptor_is_sampler_null(descriptor));
    gir_shape_write_bool(writer, gir_descriptor_is_view_null(descriptor));
    gir_shape_write_bool(writer, gir_descriptor_is_acceleration_structure_null(descriptor));
    gir_shape_write_bool(writer, gir_descriptor_is_range_invalid(descriptor));
}

void
gir_ir_write_shape(GirShapeWriter *writer, const GirIR *ir) {
    gir_shape_write_u32(writer, ir->kind);
    switch (ir->kind) {
    case GIR_IR_TYPE: {
        gir_shape_write_u32(writer, ir->type.kind);
        gir_shape_write_u32(writer, ir->type.format);
        gir_shape_write_u32(writer, ir->type.samples);
    } break;
    case GIR_IR_CONST: {
        gir_shape_write_u32(writer, ir->constant.kind);
        gir_shape_write_u64(writer, ir->constant.access);
    } break;
    case GIR_IR_ARRAY: {
        gir_shape_write_u32(writer, ir->array.ty);
        gir_shape_write_u32(writer, ir->array.elements_len);
        for (u32 i = 0; i < ir->array.elements_len; i++) {
            gir_shape_write_u32(writer, ir->array.elements[i]);
        }
    } break;
    case GIR_IR_INDEX: {
        gir_shape_write_u32(writer, ir->index.array);
        gir_shape_write_u32(writer, ir->index.index);
    } break;
    case GIR_IR_CONSTRUCT_BUFFER: {
        const GirConstructBuffer *construct = &ir->construct_buffer;
        gir_shape_write_bool(writer, construct->is_imported);
        gir_shape_write_u32(writer, construct->usage);
        gir_shape_write_u32(writer, construct->location);
        gir_shape_write_u32(writer, construct->initial_access);
    } break;
    case GIR_IR_CONSTRUCT_IMAGE: {
        const GirConstructImage *construct = &ir->construct_image;
        gir_shape_write_bool(writer, construct->is_imported);
        gir_shape_write_u32(writer, construct->view_type);
        gir_shape_write_u32(writer, construct->image_type);
        gir_shape_write_u32(writer, construct->flags);
        gir_shape_write_u32(writer, construct->format);
        gir_shape_write_u32(writer, construct->samples);
        gir_shape_write_u32(writer, construct->base_level);
        gir_shape_write_u32(writer, construct->level_count);
        gir_shape_write_u32(writer, construct->base_layer);
        gir_shape_write_u32(writer, construct->layer_count);
        gir_shape_write_u32(writer, construct->usage);
        gir_shape_write_u32(writer, construct->view_formats_len);
        for (u32 i = 0; i < construct->view_formats_len; i++) {
            gir_shape_write_u32(writer, construct->view_formats[i]);
        }

        gir_shape_write_u32(writer, construct->initial_access);
        gir_shape_write_bool(writer, construct->is_concurrent);
    } break;
    case GIR_IR_VIEW: {
        gir_shape_write_u32(writer, ir->view.image);
        gir_shape_write_u32(writer, ir->view.root);
        gir_shape_write_range(writer, ir->view.range);
        gir_shape_write_u32(writer, ir->view.format);
        gir_shape_write_u32(writer, ir->view.view_type);
    } break;
    case GIR_IR_ACQUIRE_NEXT_IMAGE: break;
    case GIR_IR_SWAPCHAIN_IMAGE: {
        gir_shape_write_u32(writer, ir->swapchain_image.acquire);
        gir_shape_write_u32(writer, ir->swapchain_image.format);
        gir_shape_write_u32(writer, ir->swapchain_image.samples);
    } break;
    case GIR_IR_EXPORT: {
        gir_shape_write_u32(writer, ir->export.resource);
        gir_shape_write_u32(writer, ir->export.access);
        gir_shape_write_u32(writer, ir->export.dst_domain);
    } break;
    case GIR_IR_CLEAR: {
        gir_shape_write_u32(writer, ir->clear.attachment);
    } break;
    case GIR_IR_BLIT: {
        gir_shape_write_u32(writer, ir->blit.src);
        gir_shape_write_u32(writer, ir->blit.dst);
        gir_shape_write_u32(writer, ir->blit.filter);
    } break;
    case GIR_IR_COPY_BUFFER_TO_IMAGE: {
        const GirCopyBufferToImage *copy = &ir->copy_buffer_to_image;
        gir_shape_write_u32(writer, copy->buffer);
        gir_shape_write_u32(writer, copy->image);
        gir_shape_write_buffer_image_copy(writer, copy->has_region, &copy->region);
        gir_shape_write_u32(writer, gir_ir_domain(ir));
    } break;
    case GIR_IR_COPY_IMAGE_TO_BUFFER: {
        const GirCopyImageToBuffer *copy = &ir->copy_image_to_buffer;
        gir_shape_write_u32(writer, copy->image);
        gir_shape_write_u32(writer, copy->buffer);
        gir_shape_write_buffer_image_copy(writer, copy->has_region, &copy->region);
        gir_shape_write_u32(writer, gir_ir_domain(ir));
    } break;
    case GIR_IR_COPY_BUFFER: {
        gir_shape_write_u32(writer, ir->copy_buffer.src);
        gir_shape_write_u32(writer, ir->copy_buffer.dst);
        gir_shape_write_u32(writer, gir_ir_domain(ir));
    } break;
    case GIR_IR_FILL_BUFFER: {
        gir_shape_write_u32(writer, ir->fill_buffer.buffer);
        gir_shape_write_u32(writer, gir_ir_domain(ir));
    } break;
    case GIR_IR_UPDATE_BUFFER: {
        gir_shape_write_u32(writer, ir->update_buffer.buffer);
        gir_shape_write_u32(writer, gir_ir_domain(ir));
    } break;
    case GIR_IR_COPY_IMAGE: {
        gir_shape_write_u32(writer, ir->copy_image.src);
        gir_shape_write_u32(writer, ir->copy_image.dst);
        gir_shape_write_image_copy(writer, ir->copy_image.has_region, &ir->copy_image.region);
        gir_shape_write_u32(writer, gir_ir_domain(ir));
    } break;
    case GIR_IR_RESOLVE_IMAGE: {
        gir_shape_write_u32(writer, ir->resolve_image.src);
        gir_shape_write_u32(writer, ir->resolve_image.dst);
        gir_shape_write_image_copy(writer, ir->resolve_image.has_region, &ir->resolve_image.region);
    } break;
    case GIR_IR_CONSTRUCT_QUERY_POOL: {
        gir_shape_write_bool(writer, ir->construct_query_pool.is_imported);
        gir_shape_write_u32(writer, ir->construct_query_pool.pool.type);
        gir_shape_write_u32(writer, ir->construct_query_pool.pool.count);
    } break;
    case GIR_IR_BUILD_ACCELERATION_STRUCTURES: {
        const GirBuildAccelerationStructures *build = &ir->build_acceleration_structures;
        gir_shape_write_u32(writer, build->addresses_len);
        for (u32 i = 0; i < build->addresses_len; i++) {
            const GirAccelerationStructureAddress *address = &build->addresses[i];
            gir_shape_write_u32(writer, address->build_index);
            gir_shape_write_u32(writer, address->geometry_index);
            gir_shape_write_u32(writer, address->kind);
            gir_shape_write_u32(writer, address->buffer);
        }

        gir_shape_write_attachments(writer, build->resources, build->resources_len);
    } break;
    case GIR_IR_WRITE_ACCELERATION_STRUCTURE_PROPERTIES: {
        gir_shape_write_u32(writer, ir->write_acceleration_structure_properties.source);
        gir_shape_write_u32(writer, ir->write_acceleration_structure_properties.queries);
    } break;
    case GIR_IR_COPY_ACCELERATION_STRUCTURE: {
        gir_shape_write_u32(writer, ir->copy_acceleration_structure.src);
        gir_shape_write_u32(writer, ir->copy_acceleration_structure.dst);
        gir_shape_write_u32(writer, ir->copy_acceleration_structure.mode);
    } break;
    case GIR_IR_BEGIN_RENDERING: {
        const GirBeginRendering *begin = &ir->begin_rendering;
        gir_shape_write_attachments(writer, begin->attachments, begin->attachments_len);
        gir_shape_write_u32(writer, begin->clears_len);
        for (u32 i = 0; i < begin->clears_len; i++) {
            gir_shape_write_u32(writer, begin->clears[i].attachment);
        }

        gir_shape_write_bool(writer, begin->has_render_area);
        gir_shape_write_u32(writer, begin->layer_count);
        gir_shape_write_u32(writer, begin->view_mask);
    } break;
    case GIR_IR_BIND_PIPELINE: {
        gir_shape_write_u32(writer, ir->bind_pipeline.pass);
        gir_shape_write_u32(writer, ir->bind_pipeline.pipeline);
        gir_shape_write_u32(writer, ir->bind_pipeline.bind_point);
    } break;
    case GIR_IR_SET_STATE: {
        const GirStateChange *change = &ir->set_state.change;
        gir_shape_write_u32(writer, ir->set_state.pass);
        gir_shape_write_u32(writer, change->kind);
        if (change->kind == GIR_STATE_PUSH_ADDRESS) {
            gir_shape_write_u32(writer, change->push_address.buffer);
        }
    } break;
    case GIR_IR_BIND_VERTEX_BUFFERS: {
        gir_shape_write_u32(writer, ir->bind_vertex_buffers.pass);
        gir_shape_write_u32(writer, ir->bind_vertex_buffers.first_binding);
        gir_shape_write_u32(writer, ir->bind_vertex_buffers.buffers);
    } break;
    case GIR_IR_BIND_INDEX_BUFFER: {
        gir_shape_write_u32(writer, ir->bind_index_buffer.pass);
        gir_shape_write_u32(writer, ir->bind_index_buffer.buffer);
        gir_shape_write_u32(writer, ir->bind_index_buffer.index_type);
    } break;
    case GIR_IR_WRITE_DESCRIPTOR: {
        gir_shape_write_u32(writer, ir->write_descriptor.pass);
        gir_shape_write_u32(writer, ir->write_descriptor.set);
        gir_shape_write_u32(writer, ir->write_descriptor.binding);
        gir_shape_write_descriptor(writer, &ir->write_descriptor.descriptor);
        gir_shape_write_u32(writer, ir->write_descriptor.access);
    } break;
    case GIR_IR_DRAW: {
        gir_shape_write_u32(writer, ir->draw.pass);
        gir_shape_write_context(writer, &ir->draw.context);
    } break;
    case GIR_IR_DRAW_INDEXED: {
        gir_shape_write_u32(writer, ir->draw_indexed.pass);
        gir_shape_write_context(writer, &ir->draw_indexed.context);
    } break;
    case GIR_IR_DRAW_INDIRECT: {
        gir_shape_write_u32(writer, ir->draw_indirect.pass);
        gir_shape_write_bool(writer, ir->draw_indirect.is_indexed);
        gir_shape_write_u32(writer, ir->draw_indirect.buffer);
        gir_shape_write_draw_count(writer, &ir->draw_indirect.count);
        gir_shape_write_context(writer, &ir->draw_indirect.context);
    } break;
    case GIR_IR_DRAW_MESH_TASKS: {
        gir_shape_write_u32(writer, ir->draw_mesh_tasks.pass);
        gir_shape_write_context(writer, &ir->draw_mesh_tasks.context);
    } break;
    case GIR_IR_DRAW_MESH_TASKS_INDIRECT: {
        gir_shape_write_u32(writer, ir->draw_mesh_tasks_indirect.pass);
        gir_shape_write_u32(writer, ir->draw_mesh_tasks_indirect.buffer);
        gir_shape_write_draw_count(writer, &ir->draw_mesh_tasks_indirect.count);
        gir_shape_write_context(writer, &ir->draw_mesh_tasks_indirect.context);
    } break;
    case GIR_IR_CALL_OPAQUE: {
        gir_shape_write_u32(writer, ir->call_opaque.pass);
        gir_shape_write_context(writer, &ir->call_opaque.context);
    } break;
    case GIR_IR_END_RENDERING: {
        gir_shape_write_u32(writer, ir->end_rendering.pass);
    } break;
    case GIR_IR_BEGIN_COMPUTE: {
        const GirBeginCompute *begin = &ir->begin_compute;
        gir_shape_write_attachments(writer, begin->attachments, begin->attachments_len);
        gir_shape_write_u32(writer, begin->domain);
    } break;
    case GIR_IR_DISPATCH: {
        gir_shape_write_u32(writer, ir->dispatch.pass);
        gir_shape_write_u32(writer, ir->dispatch.size.kind);
        gir_shape_write_u32(writer, ir->dispatch.size.resource);
        gir_shape_write_u32(writer, ir->dispatch.pipeline);
        gir_shape_write_push_constants(writer, &ir->dispatch.push_constants);
    } break;
    case GIR_IR_TRACE_RAYS: {
        gir_shape_write_u32(writer, ir->trace_rays.pass);
        gir_shape_write_u32(writer, ir->trace_rays.pipeline);
        gir_shape_write_push_constants(writer, &ir->trace_rays.push_constants);
    } break;
    case GIR_IR_END_COMPUTE: {
        gir_shape_write_u32(writer, ir->end_compute.pass);
    } break;
    case GIR_IR_PASS_RESULT: {
        gir_shape_write_u32(writer, ir->pass_result.completion);
        gir_shape_write_u32(writer, ir->pass_result.resource);
    } break;
    case GIR_IR_RETURN: break;
    case GIR_IR_BARRIER: {
        const GirBarrier *barrier = &ir->barrier;
        gir_shape_write_u32(writer, barrier->resource);
        gir_shape_write_range(writer, barrier->range);
        gir_shape_write_u64(writer, barrier->src_access);
        gir_shape_write_u64(writer, barrier->dst_access);
        gir_shape_write_bool(writer, barrier->is_discard);
        gir_shape_write_u32(writer, barrier->domain);
        gir_shape_write_u32(writer, barrier->src_owner);
        gir_shape_write_u32(writer, barrier->dst_owner);
    } break;
    case GIR_IR_QUEUE_SYNC: {
        gir_shape_write_u32(writer, ir->queue_sync.src);
        gir_shape_write_u32(writer, ir->queue_sync.dst);
        gir_shape_write_u64(writer, ir->queue_sync.dst_access);
    } break;
    }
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
    } break;
    case GIR_IR_CLEAR: {
        slots[0] = gir_effect(ir->clear.attachment, GIR_ACCESS_CLEAR);
        slots_len = 1;
    } break;
    case GIR_IR_BLIT: {
        slots[0] = gir_effect(ir->blit.src, GIR_ACCESS_BLIT_READ);
        slots[1] = gir_effect(ir->blit.dst, GIR_ACCESS_BLIT_WRITE);
        slots_len = 2;
    } break;
    case GIR_IR_COPY_BUFFER_TO_IMAGE: {
        slots[0] = gir_effect(ir->copy_buffer_to_image.buffer, GIR_ACCESS_COPY_READ);
        slots[1] = gir_effect(ir->copy_buffer_to_image.image, GIR_ACCESS_COPY_WRITE);
        slots_len = 2;
    } break;
    case GIR_IR_COPY_IMAGE_TO_BUFFER: {
        slots[0] = gir_effect(ir->copy_image_to_buffer.image, GIR_ACCESS_COPY_READ);
        slots[1] = gir_effect(ir->copy_image_to_buffer.buffer, GIR_ACCESS_COPY_WRITE);
        slots_len = 2;
    } break;
    case GIR_IR_COPY_BUFFER: {
        slots[0] = gir_effect(ir->copy_buffer.src, GIR_ACCESS_COPY_READ);
        slots[1] = gir_effect(ir->copy_buffer.dst, GIR_ACCESS_COPY_WRITE);
        slots_len = 2;
    } break;
    case GIR_IR_COPY_IMAGE: {
        slots[0] = gir_effect(ir->copy_image.src, GIR_ACCESS_COPY_READ);
        slots[1] = gir_effect(ir->copy_image.dst, GIR_ACCESS_COPY_WRITE);
        slots_len = 2;
    } break;
    case GIR_IR_FILL_BUFFER: {
        slots[0] = gir_effect(ir->fill_buffer.buffer, GIR_ACCESS_CLEAR);
        slots_len = 1;
    } break;
    case GIR_IR_UPDATE_BUFFER: {
        slots[0] = gir_effect(ir->update_buffer.buffer, GIR_ACCESS_CLEAR);
        slots_len = 1;
    } break;
    case GIR_IR_RESOLVE_IMAGE: {
        slots[0] = gir_effect(ir->resolve_image.src, GIR_ACCESS_RESOLVE_READ);
        slots[1] = gir_effect(ir->resolve_image.dst, GIR_ACCESS_RESOLVE_WRITE);
        slots_len = 2;
    } break;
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
    } break;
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
    } break;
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
    } break;
    case GIR_IR_BIND_VERTEX_BUFFERS: {
        slots[0] = gir_effect(ir->bind_vertex_buffers.buffers, GIR_ACCESS_ATTRIBUTE_READ);
        slots_len = 1;
    } break;
    case GIR_IR_BIND_INDEX_BUFFER: {
        slots[0] = gir_effect(ir->bind_index_buffer.buffer, GIR_ACCESS_INDEX_READ);
        slots_len = 1;
    } break;
    case GIR_IR_DISPATCH: {
        if (ir->dispatch.size.kind == GIR_DISPATCH_SIZE_INDIRECT) {
            slots[0] = gir_effect(ir->dispatch.size.resource, GIR_ACCESS_INDIRECT_READ);
            slots_len = 1;
        }
    } break;
    case GIR_IR_DRAW_INDIRECT: {
        slots_len =
            gir_ir_indirect_effects(ir->draw_indirect.buffer, &ir->draw_indirect.count, slots);
    } break;
    case GIR_IR_DRAW_MESH_TASKS_INDIRECT: {
        slots_len = gir_ir_indirect_effects(
            ir->draw_mesh_tasks_indirect.buffer,
            &ir->draw_mesh_tasks_indirect.count,
            slots
        );
    } break;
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
        (*cursor)++;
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
    } break;
    case GIR_UNDERLYING_FORWARDS: {
        if (next) {
            resolution = *next;
        } else {
            resolution.root = object.next;
        }

        if (ir->kind == GIR_IR_VIEW) {
            resolution.range = ir->view.range;
        }
    } break;
    case GIR_UNDERLYING_ELEMENT: {
        resolution.base = next ? next->base : GIR_INVALID_VALUE;
        resolution.is_through_array = true;
    } break;
    case GIR_UNDERLYING_NONE: break;
    }

    return resolution;
}
