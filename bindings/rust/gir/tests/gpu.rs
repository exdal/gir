//! Headless GPU tests: each makes its own device, and fails on any validation error.

mod common;

use std::cell::RefCell;
use std::ffi::CStr;
use std::panic::{AssertUnwindSafe, catch_unwind};
use std::rc::Rc;

use ash::vk;

use common::{Gpu, add_pipeline, triangle_pipeline};
use gir::vulkan::{Profiler, VulkanContext};
use gir::{
    Access, Allocator, Buffer, BufferInfo, BufferUsage, ClearValue, Context, Domain, Driver, Extent3D, Format,
    ImageInfo, ImageUsage, MemoryLocation, Module, WAIT_FOREVER, WHOLE_SIZE,
};

const SIZE: u32 = 64;
const PIXEL_BYTES: u64 = (SIZE * SIZE * 4) as u64;

#[repr(C)]
#[derive(Clone, Copy)]
struct Push {
    color: [f32; 4],
    offset: [f32; 4],
}

fn host_buffer(driver: &Driver, size: u64, usage: BufferUsage, name: &str) -> Buffer {
    Allocator::persistent(driver)
        .allocate_buffer(&BufferInfo {
            size,
            usage,
            location: MemoryLocation::GPU_TO_CPU,
            name: Some(name),
            ..Default::default()
        })
        .expect("allocate_buffer failed")
}

/// Writes `data` at the start of a buffer the test owns.
fn write<T: Copy>(buffer: &Buffer, data: &[T]) {
    // SAFETY: the buffer is live, and only this thread touches it
    unsafe { buffer.write(0, data) }.unwrap();
}

fn read_bytes(buffer: &Buffer, len: u64) -> Vec<u8> {
    let mut bytes = vec![0; len as usize];
    // SAFETY: the buffer is live, and only this thread touches it
    unsafe { buffer.read(0, &mut bytes) }.unwrap();

    bytes
}

fn read_u32s(buffer: &Buffer, count: usize) -> Vec<u32> {
    read_bytes(buffer, count as u64 * 4)
        .as_chunks::<4>()
        .0
        .iter()
        .map(|word| u32::from_le_bytes(*word))
        .collect()
}

fn pixel(pixels: &[u8], x: u32, y: u32) -> [u8; 4] {
    let at = ((y * SIZE + x) * 4) as usize;

    pixels[at..at + 4].try_into().unwrap()
}

/// Records add.comp over `values`, adding `add` to its first `count` words.
fn record_add(module: &mut Module<'_>, buffer: &Buffer, pipeline: gir::PipelineId, add: u32, count: u32) {
    let values = module.import_buffer(buffer, Access::HOST_WRITE);
    module
        .begin_compute(&[(values, Access::COMPUTE_RW)])
        .with_name("add")
        .bind_compute_pipeline(pipeline)
        .bind_buffer(0, 0, values)
        .push_constants(0, &[add, count])
        .dispatch(count.div_ceil(64), 1, 1)
        .end_compute();
    module.export(values, Access::HOST_READ, Domain::HOST);
}

/// Records add.comp over `input`, adding `add`, then copies the words to `result` for the host.
fn record_add_copy(
    module: &mut Module<'_>, input: &Buffer, result: &Buffer, pipeline: gir::PipelineId, add: u32, count: u32,
) {
    let values = module.import_buffer(input, Access::HOST_WRITE);
    module
        .begin_compute(&[(values, Access::COMPUTE_RW)])
        .bind_compute_pipeline(pipeline)
        .bind_buffer(0, 0, values)
        .push_constants(0, &[add, count])
        .dispatch(count.div_ceil(64), 1, 1)
        .end_compute();
    let out = module.import_buffer(result, Access::NONE);
    module.copy_buffer(values, out);
    module.export(out, Access::HOST_READ, Domain::HOST);
}

#[test]
fn a_compute_pass_writes_an_imported_buffer() {
    let Some(gpu) = Gpu::new() else {
        return;
    };

    let vulkan = gpu.context();
    let driver = vulkan.driver();
    let persistent = Allocator::persistent(&driver);
    assert!(!persistent.is_frame());
    let add = add_pipeline(&driver);
    let count = 1000u32;
    let buffer = host_buffer(&driver, u64::from(count) * 4, BufferUsage::STORAGE, "values");
    let initial: Vec<u32> = (0..count).collect();
    write(&buffer, &initial);

    let mut context = Context::new(&driver).unwrap();
    let mut module = context.begin().unwrap();
    record_add(&mut module, &buffer, add, 7, count);
    let submitted = module.submit().unwrap();
    assert!(!submitted.suboptimal);
    driver.wait(submitted.sync_point, WAIT_FOREVER).unwrap();

    let values = read_u32s(&buffer, count as usize);
    assert!(values.iter().enumerate().all(|(i, value)| *value == i as u32 + 7));
    assert_eq!(context.stats().record_errors, 0);

    drop(context);
    persistent.free_buffer(buffer);
    // SAFETY: the frame is waited on, and nothing uses the pipeline after
    unsafe { driver.destroy_pipeline(add) };

    drop((driver, vulkan));
    gpu.assert_clean();
}

/// A triangle vertex buffer, two triangles side by side when `two` is set.
fn triangles(driver: &Driver, two: bool) -> Buffer {
    let left = [[-0.9f32, -0.5, 0.0], [-0.1, -0.5, 0.0], [-0.5, 0.5, 0.0]];
    let right = [[0.1f32, -0.5, 0.0], [0.9, -0.5, 0.0], [0.5, 0.5, 0.0]];
    let centered = [[-0.5f32, -0.5, 0.0], [0.5, -0.5, 0.0], [0.0, 0.5, 0.0]];
    let vertices: Vec<[f32; 3]> = if two { [left, right].concat() } else { centered.to_vec() };

    Allocator::persistent(driver)
        .upload(BufferUsage::VERTEX, &vertices)
        .unwrap()
}

fn target_info() -> ImageInfo<'static> {
    ImageInfo {
        extent: Extent3D::new(SIZE, SIZE, 1),
        format: Format::RGBA8_UNORM,
        usage: ImageUsage::COLOR_ATTACHMENT | ImageUsage::TRANSFER_SRC,
        location: MemoryLocation::GPU_ONLY,
        name: Some("target"),
        ..Default::default()
    }
}

const RED: Push = Push {
    color: [1.0, 0.0, 0.0, 1.0],
    offset: [0.0; 4],
};
const BLUE: [f32; 4] = [0.0, 0.0, 1.0, 1.0];

#[test]
fn a_render_pass_draws_into_a_transient_image() {
    let Some(gpu) = Gpu::new() else {
        return;
    };

    let vulkan = gpu.context();
    let driver = vulkan.driver();
    let persistent = Allocator::persistent(&driver);
    let triangle = triangle_pipeline(&driver);
    let vertex_buffer = triangles(&driver, false);
    let readback = host_buffer(&driver, PIXEL_BYTES, BufferUsage::TRANSFER_DST, "readback");

    let mut context = Context::new(&driver).unwrap();
    let mut module = context.begin().unwrap();
    let target = module.transient_image(&target_info());
    let vertices = module.import_buffer(&vertex_buffer, Access::HOST_WRITE);
    let pixels = module.import_buffer(&readback, Access::NONE);
    module.clear(target, &ClearValue::color_f32(BLUE));
    module
        .begin_rendering(&[(target, Access::COLOR_RW), (vertices, Access::ATTRIBUTE_READ)])
        .with_name("triangle")
        .bind_graphics_pipeline(triangle)
        .bind_vertex_buffer(0, vertices, 0)
        .push_constants(0, &RED)
        .draw(3, 1)
        .end_rendering();
    module.copy_image_to_buffer(target, pixels);
    module.export(pixels, Access::HOST_READ, Domain::HOST);
    let submitted = module.submit().unwrap();
    driver.wait(submitted.sync_point, WAIT_FOREVER).unwrap();

    let bytes = read_bytes(&readback, PIXEL_BYTES);
    assert_eq!(pixel(&bytes, SIZE / 2, SIZE / 2), [255, 0, 0, 255]);
    assert_eq!(pixel(&bytes, 0, 0), [0, 0, 255, 255]);
    assert_eq!(context.stats().record_errors, 0);

    drop(context);
    persistent.free_buffer(vertex_buffer);
    persistent.free_buffer(readback);
    // SAFETY: the frame is waited on, and nothing uses the pipeline after
    unsafe { driver.destroy_pipeline(triangle) };

    drop((driver, vulkan));
    gpu.assert_clean();
}

#[test]
fn a_pass_kept_from_a_chain_draws_until_it_ends() {
    let Some(gpu) = Gpu::new() else {
        return;
    };

    let vulkan = gpu.context();
    let driver = vulkan.driver();
    let persistent = Allocator::persistent(&driver);
    let triangle = triangle_pipeline(&driver);
    let vertex_buffer = triangles(&driver, true);
    let readback = host_buffer(&driver, PIXEL_BYTES, BufferUsage::TRANSFER_DST, "readback");

    let mut context = Context::new(&driver).unwrap();
    let mut module = context.begin().unwrap();
    let target = module.transient_image(&target_info());
    let vertices = module.import_buffer(&vertex_buffer, Access::HOST_WRITE);
    let pixels = module.import_buffer(&readback, Access::NONE);
    module.clear(target, &ClearValue::color_f32(BLUE));
    let pass = module
        .begin_rendering(&[(target, Access::COLOR_RW), (vertices, Access::ATTRIBUTE_READ)])
        .with_name("triangles")
        .bind_graphics_pipeline(triangle)
        .bind_vertex_buffer(0, vertices, 0)
        .push_constants(0, &RED);
    for first_vertex in [0, 3] {
        pass.draw_range(3, 1, first_vertex, 0);
    }

    pass.end_rendering();
    // the end gives the ids back, and they stand for what the pass left in them
    let [drawn] = module
        .begin_rendering(&[(target, Access::COLOR_RW)])
        .with_name("empty")
        .end_rendering();
    module.copy_image_to_buffer(drawn, pixels);
    module.export(pixels, Access::HOST_READ, Domain::HOST);
    let submitted = module.submit().unwrap();
    driver.wait(submitted.sync_point, WAIT_FOREVER).unwrap();

    let bytes = read_bytes(&readback, PIXEL_BYTES);
    assert_eq!(pixel(&bytes, SIZE / 4, SIZE / 2), [255, 0, 0, 255]);
    assert_eq!(pixel(&bytes, SIZE * 3 / 4, SIZE / 2), [255, 0, 0, 255]);
    assert_eq!(pixel(&bytes, SIZE / 2, SIZE / 2), [0, 0, 255, 255]);
    assert_eq!(context.stats().record_errors, 0);

    drop(context);
    persistent.free_buffer(vertex_buffer);
    persistent.free_buffer(readback);
    // SAFETY: the frame is waited on, and nothing uses the pipeline after
    unsafe { driver.destroy_pipeline(triangle) };
    drop((driver, vulkan));
    gpu.assert_clean();
}

#[test]
fn a_pass_never_ended_is_a_recording_error() {
    let Some(gpu) = Gpu::new() else {
        return;
    };

    let vulkan = gpu.context();
    let driver = vulkan.driver();
    let persistent = Allocator::persistent(&driver);
    let buffer = host_buffer(&driver, 256, BufferUsage::STORAGE, "values");

    let mut calls = 0;
    let mut context = Context::new(&driver).unwrap();
    let mut module = context.begin().unwrap();
    let values = module.import_buffer(&buffer, Access::NONE);
    module
        .begin_compute(&[(values, Access::COMPUTE_RW)])
        .record(|_| calls += 1);
    let submitted = module.submit().unwrap();
    driver.wait(submitted.sync_point, WAIT_FOREVER).unwrap();

    assert_eq!(calls, 0);
    assert_eq!(context.stats().record_errors, 1);

    drop(context);
    persistent.free_buffer(buffer);
    drop((driver, vulkan));
    gpu.assert_clean();
}

#[test]
fn a_record_closure_borrows_a_local_and_draws_through_the_recorder() {
    let Some(gpu) = Gpu::new() else {
        return;
    };

    let vulkan = gpu.context();
    let driver = vulkan.driver();
    let persistent = Allocator::persistent(&driver);
    let triangle = triangle_pipeline(&driver);
    let vertex_buffer = triangles(&driver, true);
    let readback = host_buffer(&driver, PIXEL_BYTES, BufferUsage::TRANSFER_DST, "readback");

    // (first vertex, vertex count) per draw, borrowed by the closure
    let draws: Vec<(u32, u32)> = vec![(0, 3), (3, 3)];
    let mut calls = 0;
    let mut context = Context::new(&driver).unwrap();
    let mut module = context.begin().unwrap();
    let target = module.transient_image(&target_info());
    let vertices = module.import_buffer(&vertex_buffer, Access::HOST_WRITE);
    let pixels = module.import_buffer(&readback, Access::NONE);
    module.clear(target, &ClearValue::color_f32(BLUE));
    module
        .begin_rendering(&[(target, Access::COLOR_RW), (vertices, Access::ATTRIBUTE_READ)])
        .bind_graphics_pipeline(triangle)
        .push_constants(0, &RED)
        .record(|recorder| {
            calls += 1;
            let area = recorder.render_area();
            assert_eq!((area.width, area.height), (SIZE, SIZE));
            let buffer = recorder.buffer(vertices).expect("the pass imports the vertex buffer");
            recorder.bind_vertex_buffer(0, &buffer, 0);
            for &(first, count) in &draws {
                recorder.draw(count, 1, first, 0);
            }
        })
        .end_rendering();
    module.copy_image_to_buffer(target, pixels);
    module.export(pixels, Access::HOST_READ, Domain::HOST);
    let submitted = module.submit().unwrap();
    driver.wait(submitted.sync_point, WAIT_FOREVER).unwrap();
    assert_eq!(calls, 1);

    let bytes = read_bytes(&readback, PIXEL_BYTES);
    // the triangles' centers, and the gap between them
    assert_eq!(pixel(&bytes, SIZE / 4, SIZE / 2), [255, 0, 0, 255]);
    assert_eq!(pixel(&bytes, SIZE * 3 / 4, SIZE / 2), [255, 0, 0, 255]);
    assert_eq!(pixel(&bytes, SIZE / 2, SIZE / 2), [0, 0, 255, 255]);

    drop(context);
    persistent.free_buffer(vertex_buffer);
    persistent.free_buffer(readback);
    // SAFETY: the frame is waited on, and nothing uses the pipeline after
    unsafe { driver.destroy_pipeline(triangle) };

    drop((driver, vulkan));
    gpu.assert_clean();
}

#[test]
fn a_panicking_record_closure_surfaces_from_submit() {
    let Some(gpu) = Gpu::new() else {
        return;
    };

    let vulkan = gpu.context();
    let driver = vulkan.driver();
    let persistent = Allocator::persistent(&driver);
    let add = add_pipeline(&driver);
    let count = 256u32;
    let buffer = host_buffer(&driver, u64::from(count) * 4, BufferUsage::STORAGE, "values");
    write(&buffer, &vec![0u32; count as usize]);

    let mut context = Context::new(&driver).unwrap();
    let mut later = 0;
    let result = catch_unwind(AssertUnwindSafe(|| {
        let mut module = context.begin().unwrap();
        let values = module.import_buffer(&buffer, Access::HOST_WRITE);
        module
            .begin_compute(&[(values, Access::COMPUTE_RW)])
            .bind_compute_pipeline(add)
            .bind_buffer(0, 0, values)
            .push_constants(0, &[1u32, count])
            .record(|_| panic!("boom from a callback"))
            .record(|_| later += 1)
            .end_compute();
        module.export(values, Access::HOST_READ, Domain::HOST);
        module.submit()
    }));
    let payload = result.expect_err("the callback's panic resumes from submit");
    assert_eq!(payload.downcast_ref::<&str>(), Some(&"boom from a callback"));
    // callbacks after the panicking one are skipped, and the sync point is lost
    assert_eq!(later, 0);
    vulkan.wait_idle().unwrap();

    // the context records and runs the next frame
    let mut module = context.begin().unwrap();
    record_add(&mut module, &buffer, add, 5, count);
    let submitted = module.submit().unwrap();
    driver.wait(submitted.sync_point, WAIT_FOREVER).unwrap();
    assert!(read_u32s(&buffer, count as usize).iter().all(|value| *value == 5));

    drop(context);
    persistent.free_buffer(buffer);
    // SAFETY: the frames are waited on, and nothing uses the pipeline after
    unsafe { driver.destroy_pipeline(add) };

    drop((driver, vulkan));
    gpu.assert_clean();
}

#[test]
fn frames_of_one_shape_reuse_their_plan() {
    let Some(gpu) = Gpu::new() else {
        return;
    };

    let vulkan = gpu.context();
    let driver = vulkan.driver();
    let persistent = Allocator::persistent(&driver);
    let add = add_pipeline(&driver);
    let buffers: Vec<Buffer> = (1..=5)
        .map(|i| host_buffer(&driver, 64 * 4 * i, BufferUsage::STORAGE, "values"))
        .collect();

    let mut context = Context::new(&driver).unwrap();
    for (i, buffer) in buffers.iter().enumerate() {
        let frame = i as u32 + 1;
        let count = 64 * frame;
        write(buffer, &vec![0u32; count as usize]);
        let mut seen = None;
        let mut module = context.begin().unwrap();
        let values = module.import_buffer(buffer, Access::HOST_WRITE);
        module
            .begin_compute(&[(values, Access::COMPUTE_RW)])
            .bind_compute_pipeline(add)
            .bind_buffer(0, 0, values)
            .push_constants(0, &[frame * 10, count])
            .dispatch(frame, 1, 1)
            // a fresh closure each frame, capturing this frame's values
            .record(|recorder| seen = recorder.buffer(values).map(|buffer| buffer.size()))
            .end_compute();
        module.export(values, Access::HOST_READ, Domain::HOST);
        let submitted = module.submit().unwrap();
        driver.wait(submitted.sync_point, WAIT_FOREVER).unwrap();

        assert_eq!(seen, Some(u64::from(count) * 4));
        let words = read_u32s(buffer, count as usize);
        assert!(words.iter().all(|value| *value == frame * 10), "frame {frame}");
    }

    let stats = context.stats();
    assert_eq!(stats.frames, 5);
    assert_eq!(stats.misses, 1, "{stats:?}");
    assert_eq!(stats.hits, 4, "{stats:?}");
    assert_eq!(stats.record_errors, 0);

    drop(context);
    for buffer in buffers {
        persistent.free_buffer(buffer);
    }

    // SAFETY: the frames are waited on, and nothing uses the pipeline after
    unsafe { driver.destroy_pipeline(add) };

    drop((driver, vulkan));
    gpu.assert_clean();
}

/// A small triangle centered at `x` in clip space, a third of the way across in one of three places.
fn small_triangle(x: f32) -> [[f32; 3]; 3] {
    [[x - 0.25, -0.5, 0.0], [x + 0.25, -0.5, 0.0], [x, 0.5, 0.0]]
}

const TRIANGLE_XS: [f32; 3] = [-0.6, 0.0, 0.6];

/// A pixel inside the triangle `small_triangle(TRIANGLE_XS[place])` draws.
fn triangle_pixel(place: usize) -> (u32, u32) {
    let x = (TRIANGLE_XS[place] + 1.0) * 0.5 * SIZE as f32;

    (x.round() as u32, 26)
}

/// Records a draw of `small_triangle(TRIANGLE_XS[place])` into `target`, then its copy to `readback`.
fn record_triangle(
    module: &mut Module<'_>, target: gir::ValueId, vertex_buffer: &Buffer, readback: &Buffer, pipeline: gir::PipelineId,
) {
    let vertices = module.import_buffer(vertex_buffer, Access::HOST_WRITE);
    let pixels = module.import_buffer(readback, Access::NONE);
    module.clear(target, &ClearValue::color_f32(BLUE));
    module
        .begin_rendering(&[(target, Access::COLOR_RW), (vertices, Access::ATTRIBUTE_READ)])
        .bind_graphics_pipeline(pipeline)
        .bind_vertex_buffer(0, vertices, 0)
        .push_constants(0, &RED)
        .draw(3, 1)
        .end_rendering();
    module.copy_image_to_buffer(target, pixels);
    module.export(pixels, Access::HOST_READ, Domain::HOST);
}

/// Checks what frame `frame` of an add and triangle run left: its words, from `base`, and its pixels.
fn check_frame(frame: usize, base: u32, result: &Buffer, readback: &Buffer, count: u32) {
    let values = read_u32s(result, count as usize);
    assert!(
        values
            .iter()
            .enumerate()
            .all(|(i, value)| *value == base + i as u32 + frame as u32 + 1),
        "frame {frame}"
    );

    let bytes = read_bytes(readback, PIXEL_BYTES);
    for place in 0..3 {
        let (x, y) = triangle_pixel(place);
        let expected = if place == frame % 3 {
            [255, 0, 0, 255]
        } else {
            [0, 0, 255, 255]
        };
        assert_eq!(pixel(&bytes, x, y), expected, "frame {frame}, place {place}");
    }
}

#[test]
fn frame_allocations_feed_a_compute_pass_and_a_draw_across_frames() {
    const FRAMES: usize = 6;
    let Some(gpu) = Gpu::new() else {
        return;
    };

    let vulkan = gpu.context();
    let driver = vulkan.driver();
    let persistent = Allocator::persistent(&driver);
    let add = add_pipeline(&driver);
    let triangle = triangle_pipeline(&driver);
    let count = 256u32;
    let results: Vec<Buffer> = (0..FRAMES)
        .map(|_| host_buffer(&driver, u64::from(count) * 4, BufferUsage::TRANSFER_DST, "results"))
        .collect();
    let readbacks: Vec<Buffer> = (0..FRAMES)
        .map(|_| host_buffer(&driver, PIXEL_BYTES, BufferUsage::TRANSFER_DST, "readback"))
        .collect();

    // frames go out back to back, so the ring's two slots are reused while earlier frames run
    let mut context = Context::new(&driver).unwrap();
    assert_eq!(context.last_sync_point(), None);
    let mut last = None;
    for (frame, (result, readback)) in results.iter().zip(&readbacks).enumerate() {
        let base = frame as u32 * 1000;
        let input: Vec<u32> = (0..count).map(|i| base + i).collect();
        let mut module = context.begin().unwrap();
        let memory = module.frame_allocator();
        assert!(memory.is_frame());
        let values = memory
            .upload(BufferUsage::STORAGE | BufferUsage::TRANSFER_SRC, &input)
            .unwrap();
        // the triangle moves every frame, three places apart, so a slot reused too early shows
        let vertex_buffer = memory
            .upload(BufferUsage::VERTEX, &small_triangle(TRIANGLE_XS[frame % 3]))
            .unwrap();

        record_add_copy(&mut module, &values, result, add, frame as u32 + 1, count);
        let target = module.transient_image(&target_info());
        record_triangle(&mut module, target, &vertex_buffer, readback, triangle);
        let submitted = module.submit().unwrap();
        assert_eq!(context.last_sync_point(), Some(submitted.sync_point));
        last = Some(submitted.sync_point);
    }

    driver.wait(last.unwrap(), WAIT_FOREVER).unwrap();
    for (frame, (result, readback)) in results.iter().zip(&readbacks).enumerate() {
        check_frame(frame, frame as u32 * 1000, result, readback, count);
    }

    let stats = context.stats();
    assert_eq!(stats.frames, FRAMES as u64);
    assert_eq!(stats.misses, 1, "{stats:?}");
    assert_eq!(stats.hits, FRAMES as u64 - 1, "{stats:?}");
    assert_eq!(stats.record_errors, 0);

    drop(context);
    for buffer in results.into_iter().chain(readbacks) {
        persistent.free_buffer(buffer);
    }

    // SAFETY: the frames are waited on, and nothing uses the pipelines after
    unsafe {
        driver.destroy_pipeline(add);
        driver.destroy_pipeline(triangle);
    }

    drop((driver, vulkan));
    gpu.assert_clean();
}

#[test]
fn frame_memory_is_mapped_and_bounds_checked() {
    // a module of its own has no frame
    let standalone = Module::new();
    assert!(catch_unwind(AssertUnwindSafe(|| standalone.frame_allocator().is_frame())).is_err());

    let Some(gpu) = Gpu::new() else {
        return;
    };

    let vulkan = gpu.context();
    let driver = vulkan.driver();
    let mut context = Context::new(&driver).unwrap();
    let staging_info = BufferInfo {
        size: 64,
        usage: BufferUsage::STORAGE | BufferUsage::TRANSFER_SRC,
        location: MemoryLocation::CPU_TO_GPU,
        name: Some("staging"),
        ..Default::default()
    };

    // a module dropped without a submit gives its frame back, and the next frame runs
    let module = context.begin().unwrap();
    let dropped = module.frame_allocator().allocate_buffer(&staging_info).unwrap();
    assert!(dropped.mapped_ptr().is_some());
    drop(module);

    let mut module = context.begin().unwrap();
    let memory = module.frame_allocator();
    let staging = memory.allocate_buffer(&staging_info).unwrap();
    assert_eq!(staging.size(), 64);
    let mapped = staging.mapped_ptr().expect("CPU_TO_GPU memory comes mapped");
    // a slice's mapping starts at its offset
    let tail = staging.slice(16, WHOLE_SIZE);
    assert_eq!(
        tail.mapped_ptr().map(|tail| tail.as_ptr()),
        Some(mapped.as_ptr().wrapping_add(16))
    );
    // SAFETY: the frame's memory is live until the submit, and only this thread touches it
    unsafe {
        assert_eq!(staging.write(60, &[1u32, 2]), Err(gir::Error::OutOfBounds));
        assert_eq!(tail.write(0, &[5u32; 13]), Err(gir::Error::OutOfBounds));
        tail.write(0, &[5u32; 12]).unwrap();
        staging.write(0, &[9u32; 4]).unwrap();
    }

    let device_only = memory
        .allocate_buffer(&BufferInfo {
            location: MemoryLocation::GPU_ONLY,
            ..staging_info
        })
        .unwrap();
    assert_eq!(device_only.mapped_ptr(), None);
    // SAFETY: an unmapped buffer is refused before any access
    assert_eq!(unsafe { device_only.write(0, &[1u8]) }, Err(gir::Error::NotMapped));
    // nothing to upload still gives a buffer to bind
    let empty = memory.upload::<u32>(BufferUsage::STORAGE, &[]).unwrap();
    assert!(empty.size() >= 1 && empty.mapped_ptr().is_some());
    // freeing frame memory does nothing
    memory.free_buffer(empty);

    // host-visible scratch is refused, it comes from an allocator
    assert!(!module.transient_buffer(&staging_info).is_valid());

    // what the host wrote reaches the device
    let readback = host_buffer(&driver, 64, BufferUsage::TRANSFER_DST, "readback");
    let source = module.import_buffer(&staging, Access::HOST_WRITE);
    let target = module.import_buffer(&readback, Access::NONE);
    module.copy_buffer(source, target);
    module.export(target, Access::HOST_READ, Domain::HOST);
    let submitted = module.submit().unwrap();
    driver.wait(submitted.sync_point, WAIT_FOREVER).unwrap();
    assert_eq!(read_u32s(&readback, 16), [[9u32; 4].as_slice(), &[5; 12]].concat());
    assert_eq!(context.stats().record_errors, 1);

    drop(context);
    Allocator::persistent(&driver).free_buffer(readback);
    drop((driver, vulkan));
    gpu.assert_clean();
}

/// Frames back to back, each freeing the persistent memory it used right after its submit, with no wait.
fn free_right_after_submit(vulkan: Rc<VulkanContext>) {
    const FRAMES: usize = 8;
    let driver = vulkan.driver();
    let persistent = Allocator::persistent(&driver);
    let add = add_pipeline(&driver);
    let triangle = triangle_pipeline(&driver);
    let count = 4096u32;
    let results: Vec<Buffer> = (0..FRAMES)
        .map(|_| host_buffer(&driver, u64::from(count) * 4, BufferUsage::TRANSFER_DST, "results"))
        .collect();
    let readbacks: Vec<Buffer> = (0..FRAMES)
        .map(|_| host_buffer(&driver, PIXEL_BYTES, BufferUsage::TRANSFER_DST, "readback"))
        .collect();

    let mut context = Context::new(&driver).unwrap();
    for (frame, (result, readback)) in results.iter().zip(&readbacks).enumerate() {
        let base = frame as u32 * 10_000;
        let input: Vec<u32> = (0..count).map(|i| base + i).collect();
        let values = persistent
            .upload(BufferUsage::STORAGE | BufferUsage::TRANSFER_SRC, &input)
            .unwrap();
        let vertex_buffer = persistent
            .upload(BufferUsage::VERTEX, &small_triangle(TRIANGLE_XS[frame % 3]))
            .unwrap();
        let image = persistent.allocate_image(&target_info()).unwrap();

        let mut module = context.begin().unwrap();
        record_add_copy(&mut module, &values, result, add, frame as u32 + 1, count);
        let target = module.import_image(&image, Access::NONE);
        record_triangle(&mut module, target, &vertex_buffer, readback, triangle);
        module.submit().unwrap();
        // gir holds the memory until the frame's work is done
        persistent.free_buffer(values);
        persistent.free_buffer(vertex_buffer);
        persistent.free_image(image);
    }

    driver.wait(context.last_sync_point().unwrap(), WAIT_FOREVER).unwrap();
    for (frame, (result, readback)) in results.iter().zip(&readbacks).enumerate() {
        check_frame(frame, frame as u32 * 10_000, result, readback, count);
    }

    let stats = context.stats();
    assert_eq!(stats.misses, 1, "{stats:?}");
    assert_eq!(stats.hits, FRAMES as u64 - 1, "{stats:?}");
    assert_eq!(stats.record_errors, 0);

    drop(context);
    for buffer in results.into_iter().chain(readbacks) {
        persistent.free_buffer(buffer);
    }

    // SAFETY: the frames are waited on, and nothing uses the pipelines after
    unsafe {
        driver.destroy_pipeline(add);
        driver.destroy_pipeline(triangle);
    }
}

#[test]
fn persistent_memory_freed_right_after_submit_lives_until_the_frame_is_done() {
    let Some(gpu) = Gpu::new() else {
        return;
    };

    // the timeline path, then the fence path
    free_right_after_submit(gpu.context());
    free_right_after_submit(gpu.fence_context());
    gpu.assert_clean();
}

#[test]
fn persistent_allocations_from_threads_while_frames_render() {
    const THREADS: u32 = 4;
    const ROUNDS: u32 = 64;
    const FRAMES: usize = 24;
    let Some(gpu) = Gpu::new() else {
        return;
    };

    let vulkan = gpu.context();
    let driver = vulkan.driver();
    let persistent = Allocator::persistent(&driver);
    let add = add_pipeline(&driver);
    let count = 1024u32;
    let results: Vec<Buffer> = (0..FRAMES)
        .map(|_| host_buffer(&driver, u64::from(count) * 4, BufferUsage::TRANSFER_DST, "results"))
        .collect();

    let mut context = Context::new(&driver).unwrap();
    let kept: Vec<(Buffer, Vec<u32>)> = std::thread::scope(|scope| {
        let workers: Vec<_> = (0..THREADS)
            .map(|thread| {
                scope.spawn(move || {
                    let mut kept = Vec::new();
                    for round in 0..ROUNDS {
                        let words: Vec<u32> = (0..64 + round)
                            .map(|word| (thread << 24) | (round << 12) | word)
                            .collect();
                        let buffer = persistent.upload(BufferUsage::STORAGE, &words).unwrap();
                        let image = persistent.allocate_image(&target_info()).unwrap();
                        persistent.free_image(image);
                        if round % 2 == 0 {
                            persistent.free_buffer(buffer);
                        } else {
                            kept.push((buffer, words));
                        }
                    }

                    kept
                })
            })
            .collect();

        // this thread renders meanwhile, freeing each frame's input right after its submit
        for (frame, result) in results.iter().enumerate() {
            let input: Vec<u32> = (0..count).map(|i| frame as u32 * 10_000 + i).collect();
            let values = persistent
                .upload(BufferUsage::STORAGE | BufferUsage::TRANSFER_SRC, &input)
                .unwrap();
            let mut module = context.begin().unwrap();
            record_add_copy(&mut module, &values, result, add, frame as u32 + 1, count);
            module.submit().unwrap();
            persistent.free_buffer(values);
        }

        workers.into_iter().flat_map(|worker| worker.join().unwrap()).collect()
    });

    driver.wait(context.last_sync_point().unwrap(), WAIT_FOREVER).unwrap();
    for (frame, result) in results.iter().enumerate() {
        let base = frame as u32 * 10_000;
        let values = read_u32s(result, count as usize);
        assert!(
            values
                .iter()
                .enumerate()
                .all(|(i, value)| *value == base + i as u32 + frame as u32 + 1),
            "frame {frame}"
        );
    }

    // live allocations from different threads never share memory
    assert_eq!(kept.len(), (THREADS * ROUNDS / 2) as usize);
    for (buffer, words) in &kept {
        assert_eq!(&read_u32s(buffer, words.len()), words);
    }

    let stats = context.stats();
    assert_eq!(stats.hits, FRAMES as u64 - 1, "{stats:?}");
    assert_eq!(stats.record_errors, 0);

    drop(context);
    for buffer in kept.into_iter().map(|(buffer, _)| buffer).chain(results) {
        persistent.free_buffer(buffer);
    }

    // SAFETY: the frames are waited on, and nothing uses the pipeline after
    unsafe { driver.destroy_pipeline(add) };

    drop((driver, vulkan));
    gpu.assert_clean();
}

#[test]
fn a_use_after_export_is_a_recording_error() {
    let Some(gpu) = Gpu::new() else {
        return;
    };

    let vulkan = gpu.context();
    let driver = vulkan.driver();
    let persistent = Allocator::persistent(&driver);
    let buffer = host_buffer(&driver, 256, BufferUsage::TRANSFER_DST, "values");

    let mut context = Context::new(&driver).unwrap();
    let mut module = context.begin().unwrap();
    let values = module.import_buffer(&buffer, Access::NONE);
    module.fill_buffer(values, 1, 0, WHOLE_SIZE);
    module.export(values, Access::HOST_READ, Domain::HOST);
    // dropped, with an error on stderr
    module.fill_buffer(values, 2, 0, WHOLE_SIZE);
    let submitted = module.submit().unwrap();
    driver.wait(submitted.sync_point, WAIT_FOREVER).unwrap();

    assert_eq!(context.stats().record_errors, 1);
    assert!(read_u32s(&buffer, 64).iter().all(|value| *value == 1));

    drop(context);
    persistent.free_buffer(buffer);
    drop((driver, vulkan));
    gpu.assert_clean();
}

#[test]
fn a_standalone_module_compiles_and_executes() {
    let Some(gpu) = Gpu::new() else {
        return;
    };

    let vulkan = gpu.context();
    let driver = vulkan.driver();
    let persistent = Allocator::persistent(&driver);
    let add = add_pipeline(&driver);
    let count = 128u32;
    let buffer = host_buffer(&driver, u64::from(count) * 4, BufferUsage::STORAGE, "values");
    write(&buffer, &vec![1u32; count as usize]);

    let mut module = Module::new();
    record_add(&mut module, &buffer, add, 2, count);
    let program = module.compile(&driver).unwrap();
    for _ in 0..3 {
        // SAFETY: the module is the one the program was compiled from, on the same driver
        let submitted = unsafe { program.execute(&module, &driver) }.unwrap();
        assert_eq!(program.last_sync_point(), Some(submitted.sync_point));
        driver.wait(submitted.sync_point, WAIT_FOREVER).unwrap();
    }

    assert!(read_u32s(&buffer, count as usize).iter().all(|value| *value == 7));
    assert_eq!(module.submit(), Err(gir::Error::InvalidProgram));

    drop(program);
    persistent.free_buffer(buffer);
    // SAFETY: the frames are waited on, and nothing uses the pipeline after
    unsafe { driver.destroy_pipeline(add) };

    drop((driver, vulkan));
    gpu.assert_clean();
}

struct PassLog(Rc<RefCell<String>>);

impl Profiler for PassLog {
    fn begin_pass(&self, queue: vk::Queue, commands: vk::CommandBuffer, name: &CStr) {
        assert!(queue != vk::Queue::null() && commands != vk::CommandBuffer::null());
        *self.0.borrow_mut() += &format!("{}(", name.to_str().unwrap());
    }

    fn end_pass(&self, _queue: vk::Queue, _commands: vk::CommandBuffer) {
        *self.0.borrow_mut() += ")";
    }

    fn end_frame(&self, is_submitted: bool) {
        *self.0.borrow_mut() += if is_submitted { " ran;" } else { " dropped;" };
    }
}

#[test]
fn a_profiler_hears_of_passes_and_dropped_frames() {
    let Some(gpu) = Gpu::new() else {
        return;
    };

    let log = Rc::new(RefCell::new(String::new()));
    let vulkan = gpu.profiled_context(Box::new(PassLog(log.clone())));
    let driver = vulkan.driver();
    let persistent = Allocator::persistent(&driver);
    let buffer = host_buffer(&driver, 256, BufferUsage::STORAGE, "values");

    let mut context = Context::new(&driver).unwrap();
    let mut module = context.begin().unwrap();
    let values = module.import_buffer(&buffer, Access::NONE);
    module
        .begin_compute(&[(values, Access::COMPUTE_RW)])
        .with_name("named")
        .end_compute();
    module.export(values, Access::HOST_READ, Domain::HOST);
    module.submit().unwrap();
    assert_eq!(log.take(), "named() ran;");

    // constants without a pipeline to take them fail the frame inside its pass
    let mut module = context.begin().unwrap();
    let values = module.import_buffer(&buffer, Access::NONE);
    module
        .begin_compute(&[(values, Access::COMPUTE_RW)])
        .with_name("failing")
        .record(|recorder| {
            recorder.push_constants(0, &0_u32);
        })
        .end_compute();
    module.export(values, Access::HOST_READ, Domain::HOST);
    assert!(module.submit().is_err());
    assert_eq!(log.take(), "failing( dropped;");

    vulkan.wait_idle().unwrap();
    drop(context);
    persistent.free_buffer(buffer);
    drop((driver, vulkan));
    // the context was the last to hold the profiler
    assert_eq!(Rc::strong_count(&log), 1);
    gpu.assert_clean();
}
