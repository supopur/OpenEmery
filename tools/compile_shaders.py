#!/usr/bin/env python3
"""Compiles the GLSL shaders of src/drivers/shaders into a C++ header.

SDL_GPU takes SPIR-V on Vulkan and MSL source on Metal. The shaders are written
once in Vulkan GLSL; glslangValidator compiles them to SPIR-V and spirv-cross
translates the SPIR-V to MSL. The result is committed
(src/drivers/src/shaders.generated.hpp), so building the engine needs neither tool.
Rerun this script after changing a shader:

    python3 -I tools/compile_shaders.py

Needs glslangValidator and spirv-cross on PATH (e.g. `brew install glslang spirv-cross`,
or the Vulkan SDK).

Every *.vert, *.frag and *.comp file is one shader; *.glsl files are included by them
(GL_GOOGLE_include_directive). Resources must follow SDL_GPU's layout:
  vertex:   samplers, storage textures, storage buffers in set 0; uniform buffers in set 1
  fragment: samplers, storage textures, storage buffers in set 2; uniform buffers in set 3
  compute:  read-only storage buffers in set 0; read-write storage buffers in set 1; uniform
            buffers in set 2
with sampler and uniform bindings numbered from 0, and storage buffer bindings following the
samplers of the same set (SDL_GPU's order within a set). The script checks this, writes the
resource counts SDL_GPU needs next to the code, and renumbers the MSL buffers the
way SDL_GPU binds them on Metal (uniform buffers first, then storage buffers),
which spirv-cross does not do by itself.

A uniform block is at most 4096 bytes: SDL_GPU's Vulkan backend binds no more of it, so
everything further in reads as zero on Windows and Linux while Metal shows it
(docs/presentation.md "Uniform blocks"). The script rejects larger ones.
"""
import json
import pathlib
import re
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
SHADERS = ROOT / "src" / "drivers" / "shaders"
OUT = ROOT / "src" / "drivers" / "src" / "shaders.generated.hpp"

# The most SDL_GPU's Vulkan backend binds of a uniform block (its MAX_UBO_SECTION_SIZE).
MAX_UNIFORM_BLOCK = 4096

# MSVC limits a single string literal to about 16 KB; longer MSL is split. (The MSL is compiled
# only on Apple; see code_arrays.)
MSL_PIECE = 8000


def ident(path: pathlib.Path) -> str:
    stem, stage = path.stem, path.suffix[1:]
    return "".join(p.capitalize() for p in stem.split("_")) + stage.capitalize()


def check_bindings(src, kind, items, want_set, first=0):
    for it in items:
        if it["set"] != want_set:
            raise SystemExit(f"{src.name}: {kind} {it['name']} is in set {it['set']}, "
                             f"SDL_GPU wants {want_set}")
    bindings = sorted(it["binding"] for it in items)
    if bindings != list(range(first, first + len(items))):
        raise SystemExit(f"{src.name}: {kind} bindings {bindings} are not {first}..{first + len(items) - 1}")


def renumber_msl(src, msl, ubos, ssbos, samplers):
    """Assigns [[buffer(n)]]: uniform buffer b -> b, storage buffer s -> len(ubos) + s, where s counts
    the storage buffers from 0 (their GLSL bindings follow the samplers)."""
    for blocks, base in ((ubos, 0), (ssbos, len(ubos) - samplers)):
        for b in blocks:
            pattern = re.compile(r"(\b" + re.escape(b["name"]) + r"&\s+\w+\s+\[\[buffer\()(\d+)(\)\]\])")
            msl, n = pattern.subn(lambda m: m.group(1) + str(base + b["binding"]) + m.group(3), msl)
            if n != 1:
                raise SystemExit(f"{src.name}: found {n} MSL bindings of {b['name']}, expected 1")
    return msl


def msl_literal(msl):
    pieces, current = [], ""
    for line in msl.splitlines(keepends=True):
        if current and len(current) + len(line) > MSL_PIECE:
            pieces.append(current)
            current = ""
        current += line
    pieces.append(current)
    return "\n".join(f'    R"msl({p})msl"' for p in pieces)


def spirv(src, tmp):
    spv = pathlib.Path(tmp) / (src.name + ".spv")
    subprocess.run(["glslangValidator", "-V", "--quiet", "-o", str(spv), str(src)], check=True)
    # MSL 2.1: invariant positions (depth pre-pass). Bindings as MSL indices: SDL_GPU binds sampler slot n to [[texture(n)]] and [[sampler(n)]].
    msl = subprocess.run(["spirv-cross", str(spv), "--msl", "--msl-version", "20100",
                          "--msl-decoration-binding"],
                         check=True, capture_output=True, text=True).stdout
    refl = json.loads(subprocess.run(["spirv-cross", str(spv), "--reflect"], check=True,
                                     capture_output=True, text=True).stdout)
    for block in refl.get("ubos", []):
        if block["block_size"] > MAX_UNIFORM_BLOCK:
            raise SystemExit(f"{src.name}: uniform block {block['name']} is {block['block_size']} bytes; "
                             f"SDL_GPU on Vulkan reads only the first {MAX_UNIFORM_BLOCK}")
    return spv, msl, refl


def code_arrays(src, spv, msl):
    if ')msl"' in msl:
        raise SystemExit("MSL output contains the raw string delimiter")
    data = spv.read_bytes()
    name = ident(src)
    lines = []
    for i in range(0, len(data), 16):
        lines.append("    " + ", ".join(f"0x{b:02x}" for b in data[i:i + 16]) + ",")
    return (f"\n// {src.name}\ninline constexpr std::uint8_t k{name}Spirv[] = {{\n" + "\n".join(lines) +
            # The MSL is read only by the Metal backend: other platforms get an empty string, so a
            # long shader never meets MSVC's 64 KB limit on a concatenated literal, and clang is
            # told the long literal is meant (-Woverlength-strings).
            f"\n}};\n#if defined(__APPLE__)\ninline constexpr char k{name}Msl[] =\n{msl_literal(msl)};\n"
            f"#else\ninline constexpr char k{name}Msl[] = \"\";\n#endif\n")


def compute(src, tmp):
    spv, msl, refl = spirv(src, tmp)
    if refl.get("textures") or refl.get("images"):
        raise SystemExit(f"{src.name}: textures in compute shaders are not supported by this script yet")
    ssbos = refl.get("ssbos", [])
    ubos = refl.get("ubos", [])
    read = [b for b in ssbos if b["set"] == 0]
    write = [b for b in ssbos if b["set"] == 1]
    if len(read) + len(write) != len(ssbos):
        raise SystemExit(f"{src.name}: storage buffers go in set 0 (read) or set 1 (read-write)")
    check_bindings(src, "read-only storage buffer", read, 0)
    check_bindings(src, "read-write storage buffer", write, 1)
    check_bindings(src, "uniform buffer", ubos, 2)
    # MSL buffer indices: uniforms, then read-only, then read-write storage buffers.
    for blocks, base in ((ubos, 0), (read, len(ubos)), (write, len(ubos) + len(read))):
        for b in blocks:
            pattern = re.compile(r"(\b" + re.escape(b["name"]) + r"&\s+\w+\s+\[\[buffer\()(\d+)(\)\]\])")
            msl, n = pattern.subn(lambda m: m.group(1) + str(base + b["binding"]) + m.group(3), msl)
            if n != 1:
                raise SystemExit(f"{src.name}: found {n} MSL bindings of {b['name']}, expected 1")
    x, y, z = refl["entryPoints"][0]["workgroup_size"]
    name = ident(src)
    return (code_arrays(src, spv, msl) +
            f"inline constexpr ComputeCode k{name}{{k{name}Spirv, sizeof(k{name}Spirv), "
            f"k{name}Msl, {len(read)}, {len(write)}, {len(ubos)}, {x}, {y}, {z}}};\n")


def main() -> int:
    parts = [
        "// Generated by tools/compile_shaders.py from src/drivers/shaders. Do not edit.\n",
        "#pragma once\n\n#include <cstddef>\n#include <cstdint>\n\n",
        "#if defined(__clang__)\n#pragma clang diagnostic push\n"
        "#pragma clang diagnostic ignored \"-Woverlength-strings\"\n#endif\n\n",
        "namespace oe::drivers::shaders {\n\n",
        "struct ShaderCode {\n",
        "    const std::uint8_t* spirv;\n    std::size_t spirv_size;\n    const char* msl; // entry point main0\n",
        "    std::uint32_t samplers;\n    std::uint32_t storage_textures;\n",
        "    std::uint32_t storage_buffers;\n    std::uint32_t uniform_buffers;\n};\n",
        "struct ComputeCode {\n",
        "    const std::uint8_t* spirv;\n    std::size_t spirv_size;\n    const char* msl; // entry point main0\n",
        "    std::uint32_t read_buffers;\n    std::uint32_t write_buffers;\n    std::uint32_t uniform_buffers;\n",
        "    std::uint32_t threads_x, threads_y, threads_z; // of a group\n};\n",
    ]
    with tempfile.TemporaryDirectory() as tmp:
        for src in sorted(SHADERS.glob("*.vert")) + sorted(SHADERS.glob("*.frag")):
            spv, msl, refl = spirv(src, tmp)
            vertex = src.suffix == ".vert"
            resource_set, uniform_set = (0, 1) if vertex else (2, 3)
            samplers = refl.get("textures", [])
            images = refl.get("images", [])
            ssbos = refl.get("ssbos", [])
            ubos = refl.get("ubos", [])
            check_bindings(src, "sampler", samplers, resource_set)
            check_bindings(src, "storage buffer", ssbos, resource_set, len(samplers))
            check_bindings(src, "uniform buffer", ubos, uniform_set)
            if images:
                raise SystemExit(f"{src.name}: storage textures are not supported by this script yet")
            msl = renumber_msl(src, msl, ubos, ssbos, len(samplers))
            name = ident(src)
            parts.append(code_arrays(src, spv, msl))
            parts.append(f"inline constexpr ShaderCode k{name}{{k{name}Spirv, sizeof(k{name}Spirv), "
                         f"k{name}Msl, {len(samplers)}, 0, {len(ssbos)}, {len(ubos)}}};\n")
        for src in sorted(SHADERS.glob("*.comp")):
            parts.append(compute(src, tmp))
    parts.append("\n} // namespace oe::drivers::shaders\n\n#if defined(__clang__)\n#pragma clang diagnostic pop\n#endif\n")
    OUT.write_text("".join(parts))
    print(f"wrote {OUT.relative_to(ROOT)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
