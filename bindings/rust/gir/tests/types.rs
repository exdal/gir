//! The binding's plain types, which need no GPU.

use gir::{Access, ClearValue, Format, Rect2D, Rect2DSpec, SpecValue};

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
