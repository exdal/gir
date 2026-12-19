#include "gir/gir_context.h"

#include "base/gir_arena.h"
#include "base/gir_config.h"
#include "base/gir_hash.h"
#include "base/gir_map.h"
#include "base/gir_os.h"
#include "compiler/gir_program.h"
#include "compiler/gir_shape.h"
#include "exec/gir_execute.h"
#include "ir/gir_ir.h"
#include "ir/gir_module.h"

#include <string.h>

typedef struct GirPlan GirPlan;
struct GirPlan {
    GirProgram *program;
    // the shape followed by the reflection, in the program's arena so freeing the program frees it
    const u8 *key;
    usize key_len;
    usize shape_len;
    u64 hash;
    // the frame that ran it last
    u64 used;
};

struct GirContext {
    const GirDriver *driver;
    // null when the driver has no rings, and its frames go through the driver's
    GirDriverRing *ring;
    GirModule *module;
    // holds the context, then what a submit needs while it runs: the key and executor allocations
    Arena *scratch;
    GirPlan plans[GIR_PLAN_CACHE_SIZE];
    u32 plans_len;
    GIR_BOOL is_recording;
    GirContextStats stats;
};

static Arena *
gir_context_arena(void) {
    return arena_alloc(&(ArenaInfo){
        .reserve_size = GIR_FRAME_ARENA_RESERVE,
        .commit_size = GIR_FRAME_ARENA_COMMIT,
        .alloc_file = __FILE__,
        .alloc_file_line = __LINE__,
    });
}

GirContext *
gir_context_new(const GirDriver *driver) {
    if (!driver) {
        return GIR_NULLPTR;
    }

    Arena *scratch = gir_context_arena();
    GirContext *context = push_array(scratch, GirContext, 1);
    context->driver = driver;
    if (driver->create_ring && driver->create_ring(driver->user, &context->ring) != GIR_SUCCESS) {
        arena_release(scratch);

        return GIR_NULLPTR;
    }

    context->module = gir_module_new_in(gir_context_arena());
    context->scratch = scratch;

    return context;
}

void
gir_context_free(GirContext *context) {
    if (!context) {
        return;
    }

    gir_context_flush(context);
    if (context->ring) {
        context->driver->destroy_ring(context->driver->user, context->ring);
    }

    gir_module_free(context->module);
    // the context lives in its scratch arena
    arena_release(context->scratch);
}

GirModule *
gir_begin(GirContext *context) {
    if (!context) {
        return GIR_NULLPTR;
    }

    gir_module_reset(context->module);
    context->is_recording = true;

    return context->module;
}

static void
gir_key_write_u64(GirShapeWriter *writer, u64 value) {
    gir_shape_write_u32(writer, (u32)value);
    gir_shape_write_u32(writer, (u32)(value >> 32));
}

// field by field, as the structs' padding holds whatever the driver left there
static void
gir_key_write_pipeline(
    GirShapeWriter *writer, const GirPipelineBindings *pipelines, GirPipelineId pipeline
) {
    u32 bindings_len = 0;
    const GirDescriptorBinding *bindings =
        gir_pipeline_bindings_get(pipelines, pipeline, &bindings_len);
    if (!bindings) {
        bindings_len = 0;
    }

    // an unknown pipeline and one without bindings compile differently
    gir_shape_write_u32(writer, pipeline);
    gir_shape_write_u32(writer, bindings ? 1 : 0);
    gir_shape_write_u32(writer, bindings_len);
    for (u32 i = 0; i < bindings_len; i++) {
        const GirDescriptorBinding *binding = &bindings[i];
        gir_shape_write_u32(writer, binding->set);
        gir_shape_write_u32(writer, binding->binding);
        gir_shape_write_u32(writer, (u32)binding->type);
        gir_shape_write_u32(writer, binding->count);
        gir_shape_write_u32(writer, binding->is_variable_count ? 1 : 0);
        gir_shape_write_u32(writer, (u32)binding->stages);
        gir_shape_write_u32(writer, (u32)binding->usage);
        gir_key_write_u64(writer, binding->access);
    }

    u32 bindless = 0;
    const GIR_BOOL has_bindless =
        gir_pipeline_bindings_bindless_set(pipelines, pipeline, &bindless);
    gir_shape_write_u32(writer, has_bindless ? 1 : 0);
    gir_shape_write_u32(writer, has_bindless ? bindless : 0);
}

static GirPipelineId
gir_context_pipeline_of(const GirIR *ir) {
    if (ir->kind == GIR_IR_BIND_PIPELINE) {
        return ir->bind_pipeline.pipeline;
    }

    const GirPipelineId *pipeline = gir_ir_pipeline_of(ir);

    return pipeline ? *pipeline : GIR_INVALID_PIPELINE;
}

// writes the reflection of every pipeline the module binds or runs, once each in first-use order
// read afresh, as the driver may have recreated a pipeline since the last frame
static void
gir_context_write_reflection(
    GirShapeWriter *writer, const GirModule *module, const GirPipelineBindings *pipelines
) {
    GirMap seen = {0};
    for (u32 i = 0; i < module->instructions.len; i++) {
        const GirPipelineId pipeline = gir_context_pipeline_of(&module->instructions.data[i]);
        if (pipeline == GIR_INVALID_PIPELINE || gir_map_get(&seen, pipeline)) {
            continue;
        }

        gir_map_set(writer->arena, &seen, pipeline, 1);
        gir_key_write_pipeline(writer, pipelines, pipeline);
    }
}

static GirPlan *
gir_context_find(
    GirContext *context, const GirShape *shape, const GirByteArray *reflection, u64 hash
) {
    const usize key_len = shape->len + reflection->len;
    for (u32 i = 0; i < context->plans_len; i++) {
        GirPlan *plan = &context->plans[i];
        if (plan->hash != hash || plan->key_len != key_len || plan->shape_len != shape->len) {
            continue;
        }

        if (memcmp(plan->key, shape->bytes, shape->len) == 0 &&
            (reflection->len == 0 ||
             memcmp(plan->key + shape->len, reflection->data, reflection->len) == 0)) {
            return plan;
        }
    }

    return GIR_NULLPTR;
}

// keeps program under the key, replacing the least recently used plan when the cache is full
static GirPlan *
gir_context_keep(
    GirContext *context, GirProgram *program, const GirShape *shape, const GirByteArray *reflection,
    u64 hash
) {
    GirPlan *plan = &context->plans[0];
    if (context->plans_len < GIR_PLAN_CACHE_SIZE) {
        plan = &context->plans[context->plans_len++];
    } else {
        for (u32 i = 1; i < context->plans_len; i++) {
            if (context->plans[i].used < plan->used) {
                plan = &context->plans[i];
            }
        }

        gir_program_free(plan->program);
    }

    const usize key_len = shape->len + reflection->len;
    u8 *key = push_array_no_zero(program->arena, u8, key_len);
    memcpy(key, shape->bytes, shape->len);
    if (reflection->len != 0) {
        memcpy(key + shape->len, reflection->data, reflection->len);
    }

    *plan = (GirPlan){
        .program = program,
        .key = key,
        .key_len = key_len,
        .shape_len = shape->len,
        .hash = hash,
    };

    return plan;
}

GirResult
gir_submit(GirContext *context, GirSyncPoint *sync_point) {
    if (sync_point) {
        *sync_point = (GirSyncPoint){0};
    }

    if (!context || !context->is_recording) {
        return GIR_ERROR_INVALID_PROGRAM;
    }

    context->is_recording = false;
    context->stats.frames++;
    GirModule *module = context->module;
    context->stats.record_errors += module->errors + gir_module_has_unended_pass(module);

    const GirDriver *driver = context->driver;
    Arena *scratch = context->scratch;
    const Temp temp = temp_begin(scratch);
    const GirValueArray roots = gir_module_roots(module, scratch);
    const GirShape shape = gir_module_shape(module, roots.len, roots.data, scratch);
    GirShapeWriter reflection = {.arena = scratch};
    gir_context_write_reflection(&reflection, module, &driver->pipelines);
    // fnv-1a continues from the shape's hash, giving the whole key's without rereading it
    const u64 hash = gir_hash_bytes(shape.hash, reflection.bytes.data, reflection.bytes.len);

    GirPlan *plan = gir_context_find(context, &shape, &reflection.bytes, hash);
    if (plan) {
        context->stats.hits++;
    } else {
        context->stats.misses++;
        const u64 start = gir_time_ns();
        GirProgram *program =
            gir_module_compile_roots(module, &driver->pipelines, roots.len, roots.data);
        context->stats.last_compile_ns = gir_time_ns() - start;
        context->stats.compile_ns += context->stats.last_compile_ns;
        if (!program) {
            context->stats.failures++;
            temp_end(temp);

            return GIR_ERROR_INVALID_PROGRAM;
        }

        plan = gir_context_keep(context, program, &shape, &reflection.bytes, hash);
    }

    plan->used = context->stats.frames;
    // callbacks use the program's copy of the reflection, as the driver's may predate the plan
    plan->program->pipelines = driver->pipelines;
    const GirResult result =
        gir_execute_in(plan->program, module, driver, context->ring, scratch, sync_point);
    temp_end(temp);

    return result;
}

void
gir_context_flush(GirContext *context) {
    if (!context) {
        return;
    }

    for (u32 i = 0; i < context->plans_len; i++) {
        gir_program_free(context->plans[i].program);
    }

    context->plans_len = 0;
}

GirContextStats
gir_context_stats(const GirContext *context) {
    if (!context) {
        return (GirContextStats){0};
    }

    GirContextStats stats = context->stats;
    stats.cached = context->plans_len;

    return stats;
}
