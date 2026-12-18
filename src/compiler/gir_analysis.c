#include "compiler/gir_program.h"
#include "ir/gir_module.h"

#include <stdio.h>

static u64
gir_slot_key(u32 set, u32 binding) {
    return ((u64)set << 32) | binding;
}

static GIR_BOOL
gir_write_is_sound(
    const GirModule *module, GirValueId id, GIR_BOOL is_open, const GirWriteDescriptor *write
) {
    const GirDescriptor *descriptor = &write->descriptor;
    if (!is_open) {
        fprintf(
            stderr,
            "gir: descriptor %%%u at set %u binding %u is written outside of any pass\n",
            id,
            write->set,
            write->binding
        );
        return false;
    }

    GirValueId resource;
    if (gir_descriptor_image_value(descriptor, &resource) &&
        !gir_module_is_image(module, resource)) {
        fprintf(
            stderr,
            "gir: image descriptor at set %u binding %u names a value that is not an image\n",
            write->set,
            write->binding
        );
        return false;
    }

    if (gir_descriptor_buffer_value(descriptor, &resource)) {
        const GirIR *buffer = gir_module_resolve_resource(module, resource);
        if (!buffer || buffer->kind != GIR_IR_CONSTRUCT_BUFFER) {
            fprintf(
                stderr,
                "gir: buffer descriptor at set %u binding %u names a value that is not a buffer\n",
                write->set,
                write->binding
            );
            return false;
        }
    }

    const GIR_BOOL has_sampler = descriptor->kind == GIR_DESCRIPTOR_KIND_SAMPLER ||
                                 descriptor->kind == GIR_DESCRIPTOR_KIND_COMBINED_IMAGE_SAMPLER;
    if (has_sampler && descriptor->sampler.handle == 0) {
        fprintf(
            stderr,
            "gir: sampler descriptor at set %u binding %u is written with a null sampler\n",
            write->set,
            write->binding
        );
        return false;
    }

    if (descriptor->kind == GIR_DESCRIPTOR_KIND_TEXEL_BUFFER && descriptor->view.handle == 0) {
        fprintf(
            stderr,
            "gir: texel buffer descriptor at set %u binding %u is written with a null view\n",
            write->set,
            write->binding
        );
        return false;
    }

    if (descriptor->kind == GIR_DESCRIPTOR_KIND_ACCELERATION_STRUCTURE &&
        descriptor->acceleration_structure.handle == 0) {
        fprintf(
            stderr,
            "gir: acceleration structure descriptor at set %u binding %u is written with a null "
            "handle\n",
            write->set,
            write->binding
        );
        return false;
    }

    if (descriptor->kind == GIR_DESCRIPTOR_KIND_BUFFER &&
        (descriptor->range == 0 || (descriptor->range != GIR_WHOLE_SIZE &&
                                    descriptor->offset + descriptor->range < descriptor->offset))) {
        fprintf(
            stderr,
            "gir: buffer descriptor at set %u binding %u has an invalid range\n",
            write->set,
            write->binding
        );
        return false;
    }

    return true;
}

static GIR_BOOL
gir_consume_descriptors(
    GirProgram *program, const GirModule *module, GirValueId id, const GirMap *written,
    GirPipelineId pipeline, GIR_BOOL is_opaque, const GirPipelineBindings *pipelines
) {
    if (pipeline == GIR_INVALID_PIPELINE) {
        if (written->len == 0) {
            return true;
        }

        fprintf(stderr, "gir: descriptors are consumed by %%%u before a pipeline is bound\n", id);

        return false;
    }

    u32 bindings_len = 0;
    const GirDescriptorBinding *bindings =
        gir_pipeline_bindings_get(pipelines, pipeline, &bindings_len);
    if (!bindings) {
        if (written->len == 0) {
            return true;
        }

        fprintf(
            stderr,
            "gir: pipeline %u has no reflection for the descriptors written before it\n",
            pipeline
        );

        return false;
    }

    u32 bindless = 0;
    const GIR_BOOL has_bindless =
        gir_pipeline_bindings_bindless_set(pipelines, pipeline, &bindless);
    GIR_BOOL is_sound = true;
    for (u32 i = 0; i < bindings_len; i++) {
        const GirDescriptorBinding *binding = &bindings[i];
        const u64 *found = gir_map_get(written, gir_slot_key(binding->set, binding->binding));
        if (!found) {
            if (!is_opaque && !(has_bindless && binding->set == bindless)) {
                fprintf(
                    stderr,
                    "gir: %%%u runs pipeline %u which declares set %u binding %u, but nothing has "
                    "been written there\n",
                    id,
                    pipeline,
                    binding->set,
                    binding->binding
                );
                is_sound = false;
            }

            continue;
        }

        const GirValueId write_id = (GirValueId)*found;
        const GirWriteDescriptor *write = &module->instructions.data[write_id].write_descriptor;
        if (!gir_descriptor_supports_type(&write->descriptor, binding->type)) {
            fprintf(
                stderr,
                "gir: descriptor at set %u binding %u cannot be written as type %u the "
                "pipeline declares\n",
                binding->set,
                binding->binding,
                (u32)binding->type
            );
            is_sound = false;
            continue;
        }

        const u64 *type = gir_map_get(&program->write_types, write_id);
        if (type && *type != (u64)binding->type) {
            fprintf(
                stderr,
                "gir: descriptor at set %u binding %u is consumed as two different types, "
                "rebind it between pipelines\n",
                binding->set,
                binding->binding
            );
            is_sound = false;
            continue;
        }

        gir_map_set(program->arena, &program->write_types, write_id, binding->type);

        const GirAccess previous = *gir_map_get(&program->write_accesses, write_id);
        const GirAccess combined =
            (previous & ~GIR_ACCESS_NONE) | (binding->access & ~GIR_ACCESS_NONE);
        gir_map_set(
            program->arena,
            &program->write_accesses,
            write_id,
            combined == GIR_ACCESS_EMPTY ? GIR_ACCESS_NONE : combined
        );
    }

    if (is_opaque || !has_bindless) {
        return is_sound;
    }

    for (u32 i = 0; i < written->cap; i++) {
        const GirMapSlot *slot = &written->slots[i];
        if (slot->is_used && (u32)(slot->key >> 32) == bindless) {
            fprintf(
                stderr,
                "gir: a descriptor is written into the bindless set %u of pipeline %u\n",
                bindless,
                pipeline
            );
            is_sound = false;
        }
    }

    return is_sound;
}

GIR_BOOL
gir_program_analyze(
    GirProgram *program, const GirModule *module, const GirPipelineBindings *pipelines
) {
    Arena *scratch = ARENA_ALLOC();
    GirMap written = {0};
    GIR_BOOL is_open = false;
    GIR_BOOL is_failed = false;

    for (usize index = 0; index < program->instructions_len; index++) {
        const GirValueId id = program->instructions[index];
        const GirIR *ir = &module->instructions.data[id];
        if (gir_ir_opens_region(ir)) {
            gir_map_clear(&written);
            is_open = true;
            continue;
        }

        if (gir_ir_closes_region(ir)) {
            gir_map_clear(&written);
            is_open = false;
            continue;
        }

        if (ir->kind == GIR_IR_WRITE_DESCRIPTOR) {
            const GirWriteDescriptor *write = &ir->write_descriptor;
            if (!gir_write_is_sound(module, id, is_open, write)) {
                is_failed = true;
            }

            if (is_open) {
                gir_map_set(scratch, &written, gir_slot_key(write->set, write->binding), id);
                gir_map_set(program->arena, &program->write_accesses, id, GIR_ACCESS_NONE);
            }

            continue;
        }

        const GirPipelineId *pipeline = gir_ir_pipeline_of(ir);
        if (!pipeline) {
            continue;
        }

        const GIR_BOOL is_opaque = ir->kind == GIR_IR_CALL_OPAQUE;
        const GIR_BOOL is_consumed = gir_consume_descriptors(
            program,
            module,
            id,
            &written,
            *pipeline,
            is_opaque,
            pipelines
        );
        if (!is_consumed) {
            is_failed = true;
        }
    }

    arena_release(scratch);

    return !is_failed;
}
