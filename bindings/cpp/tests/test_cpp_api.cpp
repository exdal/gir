// compiles a call to every method of the core API, which needs no Vulkan headers
#include <array>
#include <cstddef>
#include <gir/gir.hpp>
#include <memory>
#include <vector>

namespace {
struct Push {
  std::array<f32, 4> color = {};
  std::array<f32, 4> offset = {};
};

auto exercise_recorder(gir::Recorder& recorder, gir::ValueId buffer_id, gir::ValueId image_id) -> void {
  const gir::Rect2D area = recorder.render_area();
  (void)area;
  (void)recorder.frame();
  (void)recorder.command_list();
  const std::optional<gir::Buffer> buffer = recorder.buffer(buffer_id);
  const auto image = recorder.image(image_id);
  if (!buffer || !image) {
    return;
  }

  const gir::ImageView& view = image->first;
  const std::array<u8, 4> bytes = {1, 2, 3, 4};
  recorder.set_viewport(0, gir::Viewport::framebuffer())
    .set_scissor(0, gir::Rect2DSpec::relative(0.0f, 0.0f, 0.5f, 0.5f))
    .push_constant_bytes(0, bytes)
    .push_constants(Push{})
    .push_constants_at(16, std::array<f32, 4>{})
    .bind_image(0, 0, view)
    .bind_texture(0, 1, view, gir::Sampler{1})
    .bind_sampler(0, 2, gir::Sampler{1})
    .bind_buffer(0, 3, *buffer)
    .bind_vertex_buffer(0, *buffer)
    .bind_index_buffer(*buffer, gir::IndexType::U32)
    .copy_buffer(*buffer, *buffer, {.size = 4})
    .fill_buffer(*buffer, 0)
    .update_buffer(*buffer, bytes)
    .copy_image(view, view)
    .resolve_image(view, view)
    .copy_buffer_to_image(*buffer, view)
    .copy_image_to_buffer(view, *buffer)
    .draw(3, 1)
    .draw_indexed(3, 1)
    .draw_indirect(false, *buffer, 0, 1, gir::DRAW_INDIRECT_STRIDE)
    .dispatch(1);
}
} // namespace

// called only when the test is asked to, it checks that the whole API compiles and links
auto exercise_api(const gir::Driver& driver) -> void {
  gir::Result<gir::Context> created = gir::Context::create(driver);
  if (!created) {
    return;
  }

  gir::Context context = std::move(*created);
  const gir::ContextStats stats = context.stats();
  (void)stats;
  (void)context.last_sync_point();
  (void)driver.execution_model();
  (void)driver.last_sync_point(gir::DomainFlag::Graphics);

  const std::array<gir::DescriptorBinding, 1> bindings = {{
    {.descriptor_type = gir::DescriptorType::StorageBuffer, .usage = gir::DescriptorUsage::ReadWrite},
  }};
  const std::array<u32, 1> code = {0x07230203};
  const std::array<gir::ShaderInfo, 1> shaders = {{
    {
      .stage = gir::ShaderStage::Compute,
      .code = code,
      .reflection = {
        .bindings = bindings,
        .push_constant_size = 8,
        .local_size = {64, 1, 1},
        .local_size_spec_ids = {std::nullopt, 1u, std::nullopt},
      },
    },
  }};
  const gir::Result<gir::PipelineId> pipeline = driver.create_pipeline({.name = "api", .shaders = shaders});
  const gir::PipelineId id = pipeline.value_or(gir::PipelineId::Invalid);

  gir::Result<gir::Module> begun = context.begin();
  if (!begun) {
    return;
  }

  gir::Module module = std::move(*begun);
  const gir::ValueId buffer = module.transient_buffer({.size = 256, .usage = gir::BufferUsage::Storage});
  const std::array<gir::Format, 2> view_formats = {gir::Format::RGBA8Unorm, gir::Format::RGBA8Srgb};
  const gir::ValueId image = module.transient_image({
    .extent = {.width = 64, .height = 64, .depth = 1},
    .format = gir::Format::RGBA8Unorm,
    .usage = gir::ImageUsage::ColorAttachment | gir::ImageUsage::Storage,
    .flags = gir::ImageFlags::MutableFormat,
    .view_formats = view_formats,
    .name = "image",
  });
  const gir::Allocator frame_memory = context.frame_allocator();
  const std::vector<u32> words = {1, 2, 3};
  const gir::Result<gir::Buffer> uploaded = frame_memory.upload(gir::BufferUsage::Storage, words);
  (void)frame_memory.upload(gir::BufferUsage::Storage, std::span<const u32>(words), "words");
  (void)frame_memory.upload<u32>(gir::BufferUsage::Storage, {});
  if (uploaded) {
    uploaded->mapped_span()[0] = std::byte{1};
    (void)uploaded->write(0, gir::bytes_of(words));
    std::array<u32, 3> read_back = {};
    (void)uploaded->read(0, gir::writable_bytes_of(read_back));
    (void)module.import_buffer(*uploaded, gir::Access::HostWrite);
  }

  const gir::Allocator persistent = gir::Allocator::persistent(driver);
  const gir::Result<gir::Buffer> owned = persistent.allocate_buffer(
    {.size = 64, .location = gir::MemoryLocation::GpuToCpu}
  );
  const gir::Result<gir::Image> owned_image = persistent.allocate_image({
    .extent = {.width = 4, .height = 4, .depth = 1},
    .format = gir::Format::RGBA8Unorm,
    .usage = gir::ImageUsage::Sampled,
  });
  (void)persistent.driver();
  (void)(persistent == frame_memory);

  const gir::ValueId imported = module.import_buffer(gir::Buffer{}, gir::Access::None);
  const gir::ValueId imported_image = module.import_image(gir::Image{}, gir::Access::None);
  const gir::ValueId level = module.mip(image, 0);
  const gir::ValueId range = module.subrange(image, 0, 1, 0, 1);
  const gir::ValueId view = module.view(image, gir::Subresource::mip(0), gir::Format::RGBA8Srgb);
  gir::ImageInfo like = module.image_info(level);
  like.usage = gir::ImageUsage::Storage;
  (void)module.transient_image(like);
  const gir::ValueId swapchain_image = module.acquire_next_image(
    gir::Swapchain{},
    gir::Format::BGRA8Unorm,
    gir::Samples::e1,
    {.width = 64, .height = 64}
  );
  const gir::ValueId queries = module.transient_query_pool(gir::QueryType::Timestamp, 2);
  const gir::ValueId imported_queries = module.import_query_pool(gir::QueryPool{});
  const std::array<u8, 4> bytes = {1, 2, 3, 4};

  module.set_name(buffer, "buffer")
    .generate_mips(image, 0, 1)
    .clear(image, gir::ClearValue::color(0.0f, 0.0f, 0.0f, 1.0f))
    .blit(level, range)
    .copy_buffer_to_image(buffer, image)
    .copy_buffer_to_image_region(buffer, image, {.image_extent = {.width = 1, .height = 1, .depth = 1}})
    .copy_image_to_buffer(image, buffer)
    .copy_image_to_buffer_region(image, buffer, {})
    .copy_buffer(buffer, imported)
    .fill_buffer(buffer, 0)
    .update_buffer(buffer, bytes)
    .with_domain(gir::DomainFlag::Transfer)
    .copy_image(image, imported_image)
    .copy_image_region(image, imported_image, {})
    .resolve(image, imported_image)
    .resolve_region(image, imported_image, {})
    .build_acceleration_structures(nullptr, 0, {}, {})
    .write_acceleration_structure_properties(buffer, gir::AccelerationStructure{}, queries)
    .copy_acceleration_structure(buffer, imported, {}, {})
    .keep(imported_queries)
    .after(gir::SyncPoint{})
    .retain(std::make_shared<int>(1));

  int calls = 0;
  const std::vector<u32> captured = {1, 2, 3};
  module.begin_compute({{buffer, gir::Access::ComputeRW}, {image, gir::Access::ComputeSampled}})
    .with_name("compute")
    .bind_compute_pipeline(id)
    .with_domain(gir::DomainFlag::Compute)
    .push_constant_bytes(0, bytes)
    .push_constants(std::array<u32, 2>{1, 2})
    .push_constants_at(8, 3u)
    .push_constant_address(8, buffer)
    .specialize(0, gir::SpecValue::from(true))
    .specialize_constant(1, 64u)
    .specialize_constant(2, 1.5f)
    .bind_image(0, 0, view)
    .bind_image(0, 0, view, gir::Format::RGBA8Unorm)
    .bind_texture(0, 1, image, gir::Sampler{})
    .bind_sampler(0, 2, gir::Sampler{})
    .bind_buffer(0, 3, buffer)
    .bind_buffer_range(0, 3, buffer, 0, 64)
    .bind_texel_buffer(0, 4, buffer, gir::BufferView{})
    .bind_acceleration_structure(0, 5, buffer, gir::AccelerationStructure{})
    .dispatch(1)
    .dispatch_invocations(64)
    .dispatch_invocations_per_pixel(image)
    .dispatch_invocations_per_element(buffer, 4)
    .dispatch_indirect(buffer)
    .record([&calls, buffer, image](gir::Recorder& recorder) {
      calls++;
      exercise_recorder(recorder, buffer, image);
    })
    .record([captured](gir::Recorder& recorder) { recorder.dispatch(static_cast<u32>(captured.size())); })
    .end_compute();
  module.begin_compute({{buffer, gir::Access::RayTracingRW}})
    .bind_ray_tracing_pipeline(id)
    .trace_rays(64, 64)
    .end_compute();

  {
    gir::RenderPass pass = module.begin_rendering_area(
      {{image, gir::Access::ColorRW}, {buffer, gir::Access::IndexRead | gir::Access::IndirectRead}},
      {.width = 64, .height = 64}
    );
    const std::array<gir::ValueId, 2> vertex_buffers = {buffer, buffer};
    const std::array<u64, 2> offsets = {0, 16};
    pass.bind_graphics_pipeline(id)
      .bind_vertex_buffer(0, buffer)
      .bind_vertex_buffers(0, vertex_buffers, offsets)
      .bind_index_buffer(buffer, gir::IndexType::U16)
      .set_primitive_topology(gir::PrimitiveTopology::TriangleList)
      .set_patch_control_points(3)
      .set_depth(gir::DepthState::testing(gir::CompareOp::GreaterOrEqual))
      .set_stencil({})
      .set_rasterization({.cull_mode = gir::CullMode::Back})
      .set_dynamic_state(gir::DynamicState::None)
      .set_viewport(0, gir::Viewport::framebuffer())
      .set_viewport(1, gir::Rect2DSpec::absolute(0, 0, 32, 32))
      .set_scissor(0, gir::Rect2DSpec::framebuffer())
      .set_color_blend(0, gir::ColorBlendState::off())
      .set_color_blend(0, gir::BlendPreset::AlphaBlend)
      .broadcast_color_blend(gir::ColorBlendState{})
      .broadcast_color_blend(gir::BlendPreset::Off)
      .draw(3, 1)
      .draw_range(3, 1, 0, 0)
      .draw_indexed(3, 1)
      .draw_indexed_range(3, 1, 0, 0, 0)
      .draw_indirect(buffer, 1)
      .draw_indexed_indirect(buffer, 1)
      .draw_indirect_count(buffer, 0, buffer, 64, 1)
      .draw_indexed_indirect_count(buffer, 0, buffer, 64, 1)
      .draw_mesh_tasks(1, 1, 1)
      .draw_mesh_tasks_indirect(buffer, 1)
      .draw_mesh_tasks_indirect_count(buffer, 0, buffer, 64, 1);
    pass.end_rendering();
  }

  module.begin_rendering({{swapchain_image, gir::Access::ColorWrite}}).draw(3, 1).end_rendering();
  module.present(swapchain_image).export_to(buffer, gir::Access::HostRead, gir::DomainFlag::Host);
  const gir::Result<gir::Submitted> submitted = module.submit();
  if (submitted) {
    (void)driver.wait(submitted->sync_point);
  }

  context.flush();
  gir::Module standalone;
  standalone.begin_compute({}).dispatch(1).end_compute();
  gir::Result<gir::Program> program = standalone.compile(driver);
  if (program) {
    (void)program->execute(standalone);
    (void)program->last_sync_point();
    (void)program->driver();
  }

  if (owned) {
    persistent.free(*owned);
  }

  if (owned_image) {
    persistent.free(*owned_image);
  }

  driver.destroy_pipeline(id);
}
