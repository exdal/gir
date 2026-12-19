#!/usr/bin/env python3
"""Generates src/generated.rs, gir's enums and flag sets, from gir-sys's bindgen output.

Run from anywhere: python bindings/rust/gir/generate.py
It reads gir-sys/src/bindings.rs and formats its output with rustfmt when rustfmt is on PATH.
"""

import pathlib
import re
import shutil
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent
BINDINGS = HERE.parent / "gir-sys" / "src" / "bindings.rs"
OUTPUT = HERE / "src" / "generated.rs"

# (C type, Rust name, const prefix): plain enums, newtypes over the C integer
ENUMS = [
    ("GirFormat", "Format", "GIR_FORMAT_"),
    ("GirSamples", "Samples", "GIR_SAMPLES_"),
    ("GirImageType", "ImageType", "GIR_IMAGE_TYPE_"),
    ("GirImageViewType", "ImageViewType", "GIR_IMAGE_VIEW_TYPE_"),
    ("GirMemoryLocation", "MemoryLocation", "GIR_MEMORY_LOCATION_"),
    ("GirFilter", "Filter", "GIR_FILTER_"),
    ("GirRect2DKind", "Rect2DKind", "GIR_RECT2D_"),
    ("GirDescriptorType", "DescriptorType", "GIR_DESCRIPTOR_TYPE_"),
    ("GirDescriptorUsage", "DescriptorUsage", "GIR_DESCRIPTOR_USAGE_"),
    ("GirIndexType", "IndexType", "GIR_INDEX_TYPE_"),
    ("GirPrimitiveTopology", "PrimitiveTopology", "GIR_PRIMITIVE_TOPOLOGY_"),
    ("GirPolygonMode", "PolygonMode", "GIR_POLYGON_MODE_"),
    ("GirCullMode", "CullMode", "GIR_CULL_MODE_"),
    ("GirFrontFace", "FrontFace", "GIR_FRONT_FACE_"),
    ("GirCompareOp", "CompareOp", "GIR_COMPARE_OP_"),
    ("GirStencilOp", "StencilOp", "GIR_STENCIL_OP_"),
    ("GirBlendFactor", "BlendFactor", "GIR_BLEND_FACTOR_"),
    ("GirBlendOp", "BlendOp", "GIR_BLEND_OP_"),
    ("GirBlendPreset", "BlendPreset", "GIR_BLEND_PRESET_"),
    ("GirSpecValueKind", "SpecValueKind", "GIR_SPEC_VALUE_"),
]

# (C type, Rust name, const prefix, bits type): flag sets, bitflags types
FLAGS = [
    ("GirAccess", "Access", "GIR_ACCESS_", "u64"),
    ("GirDomainFlag", "Domain", "GIR_DOMAIN_", "u32"),
    ("GirShaderStage", "ShaderStage", "GIR_SHADER_STAGE_", "u32"),
    ("GirImageUsage", "ImageUsage", "GIR_IMAGE_USAGE_", "u32"),
    ("GirImageFlags", "ImageFlags", "GIR_IMAGE_", "u32"),
    ("GirBufferUsage", "BufferUsage", "GIR_BUFFER_USAGE_", "u32"),
    ("GirAspect", "Aspect", "GIR_ASPECT_", "u32"),
    ("GirColorComponent", "ColorComponent", "GIR_COLOR_COMPONENT_", "u32"),
    ("GirDynamicState", "DynamicState", "GIR_DYNAMIC_STATE_", "u32"),
    ("GirExecutionModel", "ExecutionModel", "GIR_EXECUTION_MODEL_", "u32"),
    ("GirVulkanFeature", "VulkanFeature", "GIR_VULKAN_FEATURE_", "u32"),
]

# sentinels that are not values
SKIP = {"GIR_FORMAT_COUNT"}

CONST = re.compile(r"pub const (GIR_[A-Z0-9_]+):\s*(\w+)\s*=\s*(-?\d+)\s*;")


def parse(text):
    consts = {}
    for name, ty, value in CONST.findall(text):
        consts.setdefault(ty, []).append((name, int(value)))

    return consts


def rust_name(c_name, prefix):
    name = c_name[len(prefix):]
    # an identifier may not start with a digit, ash's TYPE_ prefix fixes it the same way
    if name[0].isdigit():
        name = "TYPE_" + name

    return name


def flag_value(value):
    if value & (value - 1) == 0:
        return f"1 << {value.bit_length() - 1}"

    return hex(value)


def enum_block(c_type, name, prefix, consts):
    values = [(rust_name(c, prefix), c, v) for c, v in consts if c.startswith(prefix) and c not in SKIP]
    out = [
        f"/// `{c_type}`.",
        "#[repr(transparent)]",
        "#[derive(Clone, Copy, PartialEq, Eq, Hash, Default)]",
        f"pub struct {name}(pub(crate) sys::{c_type});",
        "",
        f"impl {name} {{",
    ]
    for rust, c, _ in values:
        out.append(f"    pub const {rust}: Self = Self(sys::{c});")
    out += [
        "",
        "    /// Wraps a raw C value, which need not be one of the named ones.",
        f"    pub const fn from_raw(raw: sys::{c_type}) -> Self {{",
        "        Self(raw)",
        "    }",
        "",
        f"    pub const fn as_raw(self) -> sys::{c_type} {{",
        "        self.0",
        "    }",
        "}",
        "",
        f"impl fmt::Debug for {name} {{",
        "    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {",
        "        let name = match *self {",
    ]
    seen = set()
    for rust, _, value in values:
        # an alias would be an unreachable arm
        if value in seen:
            continue
        seen.add(value)
        out.append(f'            Self::{rust} => "{rust}",')
    out += [
        f'            _ => return write!(f, "{name}({{}})", self.0),',
        "        };",
        "        f.write_str(name)",
        "    }",
        "}",
        "",
    ]

    return out


def flags_block(c_type, name, prefix, bits, consts):
    # zero is empty(), a zero flag would be contained in every value
    values = [(rust_name(c, prefix), c, v) for c, v in consts if c.startswith(prefix) and v != 0]
    out = [
        "bitflags::bitflags! {",
        f"    /// `{c_type}`.",
        "    #[repr(transparent)]",
        "    #[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]",
        f"    pub struct {name}: {bits} {{",
    ]
    for rust, _, value in values:
        out.append(f"        const {rust} = {flag_value(value)};")
    out += ["    }", "}", ""]
    asserts = []
    for rust, c, _ in values:
        cast = "" if bits == "u64" else f" as {bits}"
        asserts.append(f"    assert!({name}::{rust}.bits() == sys::{c}{cast});")

    return out, asserts


def main():
    consts = parse(BINDINGS.read_text())
    out = [
        "// generated by generate.py from gir-sys/src/bindings.rs, do not edit",
        "",
        "use core::fmt;",
        "",
        "use gir_sys as sys;",
        "",
    ]
    for c_type, name, prefix in ENUMS:
        if c_type not in consts:
            sys.exit(f"{c_type} has no consts in {BINDINGS}")
        out += enum_block(c_type, name, prefix, consts[c_type])

    asserts = []
    for c_type, name, prefix, bits in FLAGS:
        if c_type not in consts:
            sys.exit(f"{c_type} has no consts in {BINDINGS}")
        block, block_asserts = flags_block(c_type, name, prefix, bits, consts[c_type])
        out += block
        asserts += block_asserts

    out += ["// every flag is gir's bit", "const _: () = {", *asserts, "};", ""]
    OUTPUT.write_text("\n".join(out), newline="\n")

    rustfmt = shutil.which("rustfmt")
    if rustfmt:
        config = HERE.parent / "rustfmt.toml"
        subprocess.run([rustfmt, "--edition", "2024", "--config-path", str(config), str(OUTPUT)], check=True)


if __name__ == "__main__":
    main()
