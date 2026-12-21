#include "example.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// the shaders are only read while the pipeline is created
static GIR_BOOL
create_pipeline(const Example *example, GirPipelineId *pipeline) {
    usize vert_size = 0;
    usize frag_size = 0;
    u32 *vert = example_load_spirv(GIR_EXAMPLE_SHADER_DIR "/triangle.vert.spv", &vert_size);
    u32 *frag = example_load_spirv(GIR_EXAMPLE_SHADER_DIR "/triangle.frag.spv", &frag_size);
    GirResult result = GIR_ERROR_INVALID_PIPELINE;
    if (vert && frag) {
        const GirShaderInfo shaders[] = {
            {.stage = GIR_SHADER_STAGE_VERTEX, .code = vert, .code_size = vert_size},
            {.stage = GIR_SHADER_STAGE_FRAGMENT, .code = frag, .code_size = frag_size},
        };
        const GirPipelineInfo info = {
            .name = "triangle",
            .shaders_len = sizeof(shaders) / sizeof(shaders[0]),
            .shaders = shaders,
        };
        result = example->driver.create_pipeline(example->driver.user, &info, pipeline);
        if (result != GIR_SUCCESS) {
            fprintf(stderr, "triangle: create_pipeline failed: GirResult %d\n", (int)result);
        }
    }

    free(vert);
    free(frag);

    return result == GIR_SUCCESS;
}

// usage: triangle [--frames N], N frames and exit, for smoke tests
int
main(int argc, char **argv) {
    u32 max_frames = 0;
    for (int i = 1; i + 1 < argc; i++) {
        if (strcmp(argv[i], "--frames") == 0) {
            max_frames = (u32)atoi(argv[i + 1]);
        }
    }

    Example example;
    if (!example_init(&example, "gir triangle", 1280, 720)) {
        return 1;
    }

    GirPipelineId pipeline = GIR_INVALID_PIPELINE;
    if (!create_pipeline(&example, &pipeline)) {
        example_shutdown(&example);

        return 1;
    }

    const GirClearValue black = {.color_f32 = {0.0f, 0.0f, 0.0f, 1.0f}};
    u32 frames = 0;
    while (!example_should_close(&example) && (max_frames == 0 || frames < max_frames)) {
        GirModule *module;
        if (!example_begin_frame(&example, &module)) {
            continue;
        }

        const GirValueId target = gir_acquire_next_image(
            module,
            &example.swapchain,
            example.format,
            GIR_SAMPLES_1,
            &example.extent
        );
        // folds into the pass as its load op
        gir_clear(module, target, &black);

        const GirResourceAccess attachments[] = {{target, GIR_ACCESS_COLOR_WRITE}};
        gir_begin_rendering(module, attachments, 1);
        gir_bind_graphics_pipeline(module, pipeline);
        gir_draw(module, 3, 1);
        gir_end_rendering(module);

        gir_present(module, target);
        if (!example_end_frame(&example)) {
            break;
        }

        frames++;
    }

    // no frame may still use the pipeline
    gir_vulkan_wait_idle(example.vulkan);
    example.driver.destroy_pipeline(example.driver.user, pipeline);
    example_shutdown(&example);

    return 0;
}
