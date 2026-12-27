use std::path::{Path, PathBuf};

const SOURCES: &[&str] = &[
    "src/base/gir_arena.c",
    "src/base/gir_array.c",
    "src/base/gir_assert.c",
    "src/base/gir_map.c",
    "src/base/gir_virtual_block.c",
    "src/ir/gir_access.c",
    "src/ir/gir_frontend.c",
    "src/ir/gir_geom.c",
    "src/ir/gir_ir.c",
    "src/ir/gir_module.c",
    "src/ir/gir_pass.c",
    "src/ir/gir_pipeline_state.c",
    "src/ir/gir_reflection.c",
    "src/compiler/gir_analysis.c",
    "src/compiler/gir_opt.c",
    "src/compiler/gir_program.c",
    "src/compiler/gir_schedule.c",
    "src/compiler/gir_shape.c",
    "src/compiler/gir_sync.c",
    "src/exec/gir_context.c",
    "src/exec/gir_execute.c",
    "src/drivers/vulkan/gir_vulkan_context.c",
    "src/drivers/vulkan/gir_vulkan_descriptor.c",
    "src/drivers/vulkan/gir_vulkan_driver.c",
    "src/drivers/vulkan/gir_vulkan_memory.c",
    "src/drivers/vulkan/gir_vulkan_pipeline.c",
    "src/drivers/vulkan/gir_vulkan_rendering.c",
    "src/drivers/vulkan/gir_vulkan_swapchain.c",
    "src/drivers/vulkan/gir_vulkan_acceleration.c",
    "src/drivers/vulkan/gir_vulkan_translate.c",
];

const WEBGPU_SOURCES: &[&str] = &[
    "src/drivers/webgpu/gir_webgpu_context.c",
    "src/drivers/webgpu/gir_webgpu_driver.c",
    "src/drivers/webgpu/gir_webgpu_memory.c",
    "src/drivers/webgpu/gir_webgpu_pipeline.c",
    "src/drivers/webgpu/gir_webgpu_rendering.c",
    "src/drivers/webgpu/gir_webgpu_swapchain.c",
    "src/drivers/webgpu/gir_webgpu_transfer.c",
    "src/drivers/webgpu/gir_webgpu_translate.c",
    "src/drivers/webgpu/gir_wgsl.c",
];

/// The directory of a wgpu-native library to link, where the program does not link one itself.
const WGPU_NATIVE_DIR: &str = "GIR_WGPU_NATIVE_LIB_DIR";

fn main() {
    // the crate sits in bindings/rust/gir-sys of the gir tree
    let root = PathBuf::from(std::env::var("CARGO_MANIFEST_DIR").unwrap()).join("../../..");
    let os_source = if std::env::var("CARGO_CFG_TARGET_OS").unwrap() == "windows" {
        "src/base/gir_os_windows.c"
    } else {
        "src/base/gir_os_linux.c"
    };

    // strict c11 hides the POSIX calls the OS layer makes, and MSVC knows no gnu11
    let standard = if std::env::var("CARGO_CFG_TARGET_ENV").unwrap() == "msvc" {
        "c11"
    } else {
        "gnu11"
    };

    let mut build = cc::Build::new();
    build
        .std(standard)
        .include(root.join("include"))
        .include(root.join("src"))
        .include(root.join("third_party/vulkan-headers/include"))
        .warnings(false);
    for source in SOURCES.iter().chain(std::iter::once(&os_source)) {
        build.file(root.join(source));
    }

    if cfg!(feature = "webgpu") {
        build.include(root.join("third_party/webgpu-headers/include"));
        for source in WEBGPU_SOURCES {
            build.file(root.join(source));
        }
    }

    if !build.get_compiler().is_like_msvc() {
        build.flag("-fvisibility=hidden");
    }

    // bindgen reads only the headers, so the bindings come out even when the sources do not build
    generate(&root);
    build.compile("gir");
    if cfg!(feature = "webgpu") {
        link_wgpu_native();
    }

    for dir in [
        "include",
        "src",
        "third_party/vulkan-headers/include",
        "third_party/webgpu-headers/include",
    ] {
        println!("cargo:rerun-if-changed={}", root.join(dir).display());
    }

    println!("cargo:include={}", root.join("include").display());
}

// after gir itself, which is what needs it
fn link_wgpu_native() {
    println!("cargo:rerun-if-env-changed={WGPU_NATIVE_DIR}");
    let Ok(dir) = std::env::var(WGPU_NATIVE_DIR) else {
        return;
    };

    // the import library of the DLL, next to the static one of the plain name
    let name = if std::env::var("CARGO_CFG_TARGET_OS").unwrap() == "windows" {
        "wgpu_native.dll"
    } else {
        "wgpu_native"
    };
    println!("cargo:rustc-link-search=native={dir}");
    println!("cargo:rustc-link-lib=dylib={name}");
}

#[cfg(not(feature = "generate"))]
fn generate(_root: &Path) {}

// the Vulkan types are ash's, so handles pass between ash and gir as they are
// access bits are GirAccess, a u64, whatever bit they set
#[cfg(feature = "generate")]
#[derive(Debug)]
struct AccessBits;

#[cfg(feature = "generate")]
impl bindgen::callbacks::ParseCallbacks for AccessBits {
    fn int_macro(&self, name: &str, _value: i64) -> Option<bindgen::callbacks::IntKind> {
        name.starts_with("GIR_ACCESS_")
            .then_some(bindgen::callbacks::IntKind::Custom {
                name: "GirAccess",
                is_signed: false,
            })
    }
}

#[cfg(feature = "generate")]
fn generate(root: &Path) {
    const VULKAN_TYPES: &[(&str, &str)] = &[
        ("VkInstance", "Instance"),
        ("VkPhysicalDevice", "PhysicalDevice"),
        ("VkDevice", "Device"),
        ("VkQueue", "Queue"),
        ("VkCommandBuffer", "CommandBuffer"),
        ("VkBuffer", "Buffer"),
        ("VkImage", "Image"),
        ("VkQueryPool", "QueryPool"),
        ("VkSwapchainKHR", "SwapchainKHR"),
        ("VkFormat", "Format"),
        (
            "VkAccelerationStructureBuildGeometryInfoKHR",
            "AccelerationStructureBuildGeometryInfoKHR<'static>",
        ),
        (
            "VkAccelerationStructureBuildRangeInfoKHR",
            "AccelerationStructureBuildRangeInfoKHR",
        ),
        ("PFN_vkGetInstanceProcAddr", "PFN_vkGetInstanceProcAddr"),
    ];
    let manifest = PathBuf::from(std::env::var("CARGO_MANIFEST_DIR").unwrap());
    let mut builder = bindgen::Builder::default()
        .header(manifest.join("wrapper.h").to_str().unwrap())
        .clang_arg(format!("-I{}", root.join("include").display()))
        .clang_arg(format!("-I{}", root.join("third_party/vulkan-headers/include").display()))
        .clang_arg("-std=c11")
        .allowlist_function("gir_.*")
        .allowlist_type("Gir.*")
        .allowlist_var("GIR_.*")
        .blocklist_type("Vk.*")
        .blocklist_type("PFN_vk.*")
        // what the compiler is differs between builds, so it stays out of the shared bindings
        .blocklist_item("GIR_COMPILER_.*|GIR_ABI_.*|GIR_NULLPTR")
        .parse_callbacks(Box::new(AccessBits))
        .default_enum_style(bindgen::EnumVariation::Consts)
        .prepend_enum_name(false)
        .clang_macro_fallback()
        .derive_default(true)
        .use_core()
        .raw_line("#![allow(non_camel_case_types, non_upper_case_globals, non_snake_case, clippy::all)]");
    for (c, ash) in VULKAN_TYPES {
        builder = builder.raw_line(format!("pub type {c} = ash::vk::{ash};"));
    }

    let bindings = builder.generate().expect("bindgen failed");
    bindings.write_to_file(manifest.join("src/bindings.rs")).unwrap();
    generate_webgpu(root, &manifest);
}

// gir's own types are in bindings.rs, and have every trait the structs that hold them derive
#[cfg(feature = "generate")]
#[derive(Debug)]
struct CoreTypes;

#[cfg(feature = "generate")]
impl bindgen::callbacks::ParseCallbacks for CoreTypes {
    fn blocklisted_type_implements_trait(
        &self, _name: &str, _trait: bindgen::callbacks::DeriveTrait,
    ) -> Option<bindgen::callbacks::ImplementsTrait> {
        Some(bindgen::callbacks::ImplementsTrait::Yes)
    }
}

// all of webgpu.h comes along, since no crate has its types the way ash has Vulkan's
#[cfg(feature = "generate")]
fn generate_webgpu(root: &Path, manifest: &Path) {
    let bindings = bindgen::Builder::default()
        .header(manifest.join("wrapper_webgpu.h").to_str().unwrap())
        .clang_arg(format!("-I{}", root.join("include").display()))
        .clang_arg(format!("-I{}", root.join("third_party/webgpu-headers/include").display()))
        .clang_arg("-std=c11")
        .allowlist_function("gir_webgpu_.*|wgpu.*")
        .allowlist_type("GirWebgpu.*|WGPU.*")
        .allowlist_var("WGPU.*")
        .blocklist_type("WGPUProc.+")
        // SIZE_MAX comes out as -1, lib.rs has them
        .blocklist_var("WGPU_STRLEN|WGPU_WHOLE_MAP_SIZE")
        .blocklist_file(r".*[/\\]gir_[^w][^/\\]*\.h")
        .parse_callbacks(Box::new(CoreTypes))
        .default_enum_style(bindgen::EnumVariation::Consts)
        .prepend_enum_name(false)
        .derive_default(true)
        .generate_comments(false)
        .use_core()
        .raw_line("#![allow(non_camel_case_types, non_upper_case_globals, non_snake_case, clippy::all)]")
        .raw_line("use crate::bindings::*;")
        .generate()
        .expect("bindgen failed");
    bindings.write_to_file(manifest.join("src/bindings_webgpu.rs")).unwrap();
}
