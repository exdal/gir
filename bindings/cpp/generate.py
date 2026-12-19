#!/usr/bin/env python3
"""Generates gir's C++ enums and flag sets from its C headers.

Run from anywhere: python bindings/cpp/generate.py
It reads include/gir/*.h and writes include/gir/generated.hpp and include/gir/generated_vulkan.hpp
under bindings/cpp, then formats them with clang-format when it finds one.
"""

import os
import pathlib
import re
import shutil
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent.parent
HEADERS = ROOT / "include" / "gir"
OUTPUT = HERE / "include" / "gir"

# (C type, C++ name, enumerator prefix): plain enums
ENUMS = [
    ("GirFormat", "Format", "GIR_FORMAT_"),
    ("GirSamples", "Samples", "GIR_SAMPLES_"),
    ("GirImageType", "ImageType", "GIR_IMAGE_TYPE_"),
    ("GirImageViewType", "ImageViewType", "GIR_IMAGE_VIEW_TYPE_"),
    ("GirMemoryLocation", "MemoryLocation", "GIR_MEMORY_LOCATION_"),
    ("GirFilter", "Filter", "GIR_FILTER_"),
    ("GirQueryType", "QueryType", "GIR_QUERY_TYPE_"),
    (
        "GirAccelerationStructureAddressKind",
        "AccelerationStructureAddressKind",
        "GIR_ACCELERATION_STRUCTURE_ADDRESS_",
    ),
    (
        "GirAccelerationStructureCopyMode",
        "AccelerationStructureCopyMode",
        "GIR_ACCELERATION_STRUCTURE_COPY_MODE_",
    ),
    ("GirRect2DKind", "Rect2DKind", "GIR_RECT2D_"),
    ("GirDescriptorType", "DescriptorType", "GIR_DESCRIPTOR_TYPE_"),
    ("GirDescriptorUsage", "DescriptorUsage", "GIR_DESCRIPTOR_USAGE_"),
    ("GirShaderGroupType", "ShaderGroupType", "GIR_SHADER_GROUP_TYPE_"),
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

# (C type, C++ name, enumerator prefix, underlying type): flag sets
FLAGS = [
    ("GirAccess", "Access", "GIR_ACCESS_", "u64"),
    ("GirDomainFlag", "DomainFlag", "GIR_DOMAIN_", "u32"),
    ("GirShaderStage", "ShaderStage", "GIR_SHADER_STAGE_", "u32"),
    ("GirImageUsage", "ImageUsage", "GIR_IMAGE_USAGE_", "u32"),
    ("GirImageFlags", "ImageFlags", "GIR_IMAGE_", "u32"),
    ("GirBufferUsage", "BufferUsage", "GIR_BUFFER_USAGE_", "u32"),
    ("GirAspect", "Aspect", "GIR_ASPECT_", "u32"),
    ("GirColorComponent", "ColorComponent", "GIR_COLOR_COMPONENT_", "u32"),
    ("GirDynamicState", "DynamicState", "GIR_DYNAMIC_STATE_", "u32"),
    ("GirExecutionModel", "ExecutionModel", "GIR_EXECUTION_MODEL_", "u32"),
]

# the Vulkan driver's, which need the Vulkan headers to check
VULKAN_FLAGS = [
    ("GirVulkanFeature", "VulkanFeature", "GIR_VULKAN_FEATURE_", "u32"),
]

# sentinels that are not values
SKIP = {"GIR_FORMAT_COUNT"}
# names the prefix rule gets wrong
RENAMES = {"GIR_IMAGE_FLAGS_NONE": "None"}
# words vir keeps upper case
KEEP_UPPER = {"RW"}
# channel words of format names, which vir keeps upper case
FORMAT_UPPER = {"R", "RG", "RGB", "RGBA", "BGRA", "EAC", "ASTC"}

ENUM = re.compile(r"enum\s+(Gir\w+)\s*\{(.*?)\};", re.S)
DEFINE = re.compile(r"^#define[ \t]+(GIR_ACCESS_\w+)[ \t]+(.+)$", re.M)
CAST = re.compile(r"\(\s*(?:GirAccess|u32|u64)\s*\)")
NAME = re.compile(r"GIR_[A-Z0-9_]+")
SHIFT = re.compile(r"^1\s*<<\s*(\d+)$")
UNION = re.compile(r"^GIR_[A-Z0-9_]+(\s*\|\s*GIR_[A-Z0-9_]+)*$")


def strip_comments(text):
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)

    return re.sub(r"//[^\n]*", "", text)


def bare(expr):
    """The expression without casts and outer parentheses."""
    expr = CAST.sub("", expr).strip()
    while expr.startswith("(") and expr.endswith(")") and balanced(expr[1:-1]):
        expr = expr[1:-1].strip()

    return expr


def balanced(expr):
    depth = 0
    for c in expr:
        if c == "(":
            depth += 1
        elif c == ")":
            depth -= 1
            if depth < 0:
                return False

    return depth == 0


def evaluate(expr, values):
    expr = bare(expr)

    def lookup(match):
        name = match.group(0)
        if name not in values:
            raise KeyError(f"{name} is used before it is known")

        return str(values[name])

    return int(eval(NAME.sub(lookup, expr), {"__builtins__": {}}))


def parse(paths):
    """C type -> [(C name, value, bare C expression or None)], and every constant's value."""
    values = {}
    enums = {}
    for path in paths:
        text = strip_comments(path.read_text())
        for c_type, body in ENUM.findall(text):
            entries = []
            next_value = 0
            for item in body.split(","):
                item = " ".join(item.split())
                if not item:
                    continue

                name, _, expr = item.partition("=")
                name = name.strip()
                expr = expr.strip() or None
                value = evaluate(expr, values) if expr else next_value
                values[name] = value
                next_value = value + 1
                entries.append((name, value, bare(expr) if expr else None))

            enums[c_type] = entries

        # GirAccess is a u64 with defines, a C enum cannot hold its bits
        joined = text.replace("\\\n", " ")
        access = []
        for name, expr in DEFINE.findall(joined):
            value = evaluate(expr, values)
            values[name] = value
            access.append((name, value, bare(expr)))

        if access:
            enums["GirAccess"] = access

    return enums, values


def cpp_name(c_name, prefix, is_format):
    if c_name in RENAMES:
        return RENAMES[c_name]

    words = []
    for word in c_name[len(prefix) :].split("_"):
        if any(c.isdigit() for c in word):
            # ASTC block sizes read 4x4
            words.append(re.sub(r"(\d)X(\d)", r"\1x\2", word))
        elif word in KEEP_UPPER or (is_format and word in FORMAT_UPPER):
            words.append(word)
        else:
            words.append(word.capitalize())

    name = "".join(words)
    # vir's way for names that start with a digit
    if name[0].isdigit():
        name = "e" + name

    return name


def flag_expr(expr, value, names, underlying):
    if expr is not None:
        shift = SHIFT.match(expr)
        if shift:
            one = "u64{1}" if underlying == "u64" else "1u"

            return f"{one} << {shift.group(1)}"

        if UNION.match(expr):
            parts = [names[part.strip()] for part in expr.split("|")]

            return " | ".join(parts)

    return "0" if value == 0 else hex(value)


def enum_block(c_type, name, prefix, entries):
    is_format = c_type == "GirFormat"
    values = [(cpp_name(c, prefix, is_format), c, v) for c, v, _ in entries if c not in SKIP]
    out = [f"// {c_type}", f"enum class {name} : u32 {{"]
    for cpp, _, value in values:
        out.append(f"  {cpp} = {value},")
    out += ["};", ""]
    for cpp, c, _ in values:
        out.append(
            f"static_assert(std::to_underlying({name}::{cpp}) == static_cast<u32>({c}));"
        )
    out += [
        "",
        f"constexpr auto to_string({name} value) -> std::string_view {{",
        "  switch (value) {",
    ]
    seen = set()
    for cpp, _, value in values:
        # an alias would be a repeated case
        if value in seen:
            continue

        seen.add(value)
        out.append(f'    case {name}::{cpp}: return "{cpp}";')
    out += ["  }", "", '  return "?";', "}", ""]

    return out


def flags_block(c_type, name, prefix, underlying, entries):
    names = {c: cpp_name(c, prefix, False) for c, _, _ in entries}
    out = [f"// {c_type}", f"enum class {name} : {underlying} {{"]
    for c, value, expr in entries:
        out.append(f"  {names[c]} = {flag_expr(expr, value, names, underlying)},")
    out += ["};", f"GIR_CPP_FLAGS({name})", ""]
    for c, _, _ in entries:
        out.append(
            f"static_assert(std::to_underlying({name}::{names[c]}) == "
            f"static_cast<{underlying}>({c}));"
        )
    out.append("")

    return out


def header(includes, body):
    lines = [
        "// generated by bindings/cpp/generate.py from gir's C headers, do not edit",
        "#pragma once",
        "",
    ]
    # system headers first, as bindings/cpp/.clang-format groups them
    lines += ["#include <string_view>", "#include <utility>", ""]
    lines += [f'#include "{include}"' for include in includes]
    lines += ["", "namespace gir {"]
    lines += body
    lines += ["} // namespace gir", ""]

    return "\n".join(lines)


def find_clang_format():
    found = shutil.which("clang-format")
    if found:
        return found

    fallback = pathlib.Path("C:/bin/LLVM/bin/clang-format.exe")

    return str(fallback) if fallback.exists() else None


def write(path, text):
    # CRLF like the rest of the repo
    with open(path, "w", newline="") as file:
        file.write(text.replace("\r\n", "\n").replace("\n", "\r\n"))


def main():
    enums, _ = parse(sorted(HEADERS.glob("*.h")))
    missing = [c for c, _, _, *_ in ENUMS + FLAGS + VULKAN_FLAGS if c not in enums]
    if missing:
        sys.exit(f"not found in the C headers: {', '.join(missing)}")

    core = []
    for c_type, name, prefix in ENUMS:
        core += enum_block(c_type, name, prefix, enums[c_type])
    for c_type, name, prefix, underlying in FLAGS:
        core += flags_block(c_type, name, prefix, underlying, enums[c_type])

    vulkan = []
    for c_type, name, prefix, underlying in VULKAN_FLAGS:
        vulkan += flags_block(c_type, name, prefix, underlying, enums[c_type])

    outputs = [
        (OUTPUT / "generated.hpp", header(["gir/base.hpp"], core)),
        (OUTPUT / "generated_vulkan.hpp", header(["gir/base.hpp", "gir/gir_vulkan.h"], vulkan)),
    ]
    clang_format = find_clang_format()
    for path, text in outputs:
        write(path, text)
        if clang_format:
            subprocess.run([clang_format, "-i", str(path)], check=True)
            # clang-format keeps the line endings it reads, this only guards against a config
            write(path, path.read_text())

        print(f"wrote {os.path.relpath(path, ROOT)}")

    if not clang_format:
        print("note: clang-format not found, the output is unformatted")


if __name__ == "__main__":
    main()
