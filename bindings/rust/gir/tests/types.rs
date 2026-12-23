//! The binding's plain types, which need no GPU.

use gir::{
    Access, BufferInfo, BufferUsage, ClearValue, Extent2D, Extent3D, Format, ImageFlags, ImageInfo, ImageUsage, Module,
    Rect2D, Rect2DSpec, SpecValue,
};

#[test]
fn enums_print_their_names() {
    assert_eq!(format!("{:?}", Format::RGBA8_UNORM), "RGBA8_UNORM");
    assert_eq!(format!("{:?}", Format::from_raw(9999)), "Format(9999)");
    assert_eq!(format!("{:?}", gir::Samples::TYPE_4), "TYPE_4");
    assert_eq!(Access::COLOR_RW, Access::COLOR_READ | Access::COLOR_WRITE);
    assert_eq!(Access::COLOR_RW.bits(), gir::sys::GIR_ACCESS_COLOR_RW);
}

#[test]
fn unions_fill_every_byte() {
    let depth = ClearValue::depth_stencil(1.0, 7);
    assert_eq!(depth.bits(), [1.0f32.to_bits(), 7, 0, 0]);
    assert_eq!(ClearValue::color_u32([1, 2, 3, 4]).bits(), [1, 2, 3, 4]);

    assert_eq!(SpecValue::from(true).bits(), 1);
    assert_eq!(SpecValue::from(-1i32).bits(), 0xffff_ffff);
    assert_eq!(SpecValue::from(2.5f32).bits(), u64::from(2.5f32.to_bits()));
    assert_eq!(format!("{:?}", SpecValue::u32(3)), "SpecValue::u32(3)");
}

#[test]
fn rect_specs_resolve_through_gir() {
    let area = Rect2D::new(0, 0, 200, 100);
    assert_eq!(Rect2DSpec::framebuffer().resolve(area), area);
    assert_eq!(
        Rect2DSpec::absolute(10, 20, 30, 40).resolve(area),
        Rect2D::new(10, 20, 30, 40)
    );
    assert_eq!(
        Rect2DSpec::relative(0.5, 0.0, 0.5, 1.0).resolve(area),
        Rect2D::new(100, 0, 100, 100)
    );
    assert_eq!(
        Rect2DSpec::absolute(1, 2, 3, 4).as_absolute(),
        Some(Rect2D::new(1, 2, 3, 4))
    );
    assert_eq!(Rect2DSpec::framebuffer().as_relative(), None);
}

#[test]
fn buffers_slice_within_their_range() {
    let buffer = gir::vulkan::wrap_buffer(ash::vk::Buffer::null(), 16, 256);
    let slice = buffer.slice(64, gir::WHOLE_SIZE);
    assert_eq!((slice.offset(), slice.size()), (80, 192));
    let inner = slice.slice(8, 16);
    assert_eq!((inner.offset(), inner.size()), (88, 16));
    // a wrapped buffer has no mapping, and its slices neither
    assert_eq!(inner.mapped_ptr(), None);
    assert!(std::panic::catch_unwind(|| buffer.slice(200, 100)).is_err());
}

#[test]
fn ends_give_the_ids_back() {
    let mut module = Module::new();
    let image = module.transient_image(&ImageInfo {
        extent: Extent3D::new(16, 16, 1),
        format: Format::RGBA8_UNORM,
        usage: ImageUsage::COLOR_ATTACHMENT | ImageUsage::SAMPLED,
        ..Default::default()
    });
    let buffer = module.transient_buffer(&BufferInfo {
        size: 64,
        usage: BufferUsage::STORAGE,
        ..Default::default()
    });

    let [sampled, written] = module
        .begin_compute(&[(image, Access::COMPUTE_SAMPLED), (buffer, Access::COMPUTE_WRITE)])
        .dispatch(1, 1, 1)
        .end_compute();
    assert_eq!([sampled, written], [image, buffer]);

    // a later pass gives its own ids, not the ones before it
    let pass = module.begin_rendering(&[(image, Access::COLOR_RW)]).with_name("kept");
    assert_eq!(pass.end_rendering(), [image]);

    let [read, target] = module
        .begin_rendering_area(
            &[(buffer, Access::VERTEX_READ), (image, Access::COLOR_RW)],
            &Extent2D::new(8, 8),
            1,
            0,
        )
        .end_rendering();
    assert_eq!([read, target], [buffer, image]);

    // only an array's length is known to the compiler
    let list = vec![(buffer, Access::COMPUTE_RW)];
    let () = module.begin_compute(&list).end_compute();
    let () = module.begin_compute(list.as_slice()).end_compute();
}

#[test]
fn an_image_tells_what_it_was_made_with() {
    let view_formats = [Format::RGBA8_UNORM, Format::RGBA8_SRGB];
    let mut module = Module::new();
    let image = module.transient_image(&ImageInfo {
        extent: Extent3D::new(64, 32, 1),
        format: Format::RGBA8_UNORM,
        usage: ImageUsage::SAMPLED | ImageUsage::STORAGE,
        flags: ImageFlags::MUTABLE_FORMAT,
        mip_levels: 4,
        view_formats: &view_formats,
        name: Some("target"),
        ..Default::default()
    });
    let info = module.image_info(image);
    assert_eq!(info.extent, Extent3D::new(64, 32, 1));
    assert_eq!(info.format, Format::RGBA8_UNORM);
    assert_eq!(info.usage, ImageUsage::SAMPLED | ImageUsage::STORAGE);
    assert_eq!(info.flags, ImageFlags::MUTABLE_FORMAT);
    assert_eq!((info.mip_levels, info.array_layers), (4, 1));
    assert_eq!(info.view_formats, view_formats);
    assert_eq!(info.name, Some("target"));

    let mip = module.mip(image, 2);
    let info = module.image_info(mip);
    assert_eq!(info.extent, Extent3D::new(16, 8, 1));
    assert_eq!(info.mip_levels, 1);

    // an image made without them has neither
    let plain = module.transient_image(&ImageInfo {
        extent: Extent3D::new(4, 4, 1),
        format: Format::RGBA8_UNORM,
        ..Default::default()
    });
    let info = module.image_info(plain);
    assert!(info.view_formats.is_empty());
    assert_eq!(info.name, None);
}
