#!/usr/bin/env python3
"""Compiles the GLSL shaders of src/drivers/shaders into C++ declarations and definitions.

SDL_GPU takes SPIR-V on Vulkan and MSL source on Metal. The shaders are written
once in Vulkan GLSL; glslangValidator compiles them to SPIR-V and spirv-cross
translates the SPIR-V to MSL. The result is committed
(src/drivers/src/shaders.generated.hpp and .cpp), so building the engine needs neither tool.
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
import hashlib
import json
import pathlib
import re
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
SHADERS = ROOT / "src" / "drivers" / "shaders"
# Headers of plain #defines that C++ and GLSL share ("oe/render/ray_shared.h"). A packaged Mod SDK
# carries them in its shaders folder instead.
INCLUDES = [ROOT / "src" / "render" / "include", pathlib.Path(__file__).resolve().parent / "shaders"]
INCLUDE_FLAGS = [f"-I{folder}" for folder in INCLUDES]
OUT = ROOT / "src" / "drivers" / "src" / "shaders.generated.hpp"
SOURCE = OUT.with_suffix(".cpp")

# The most SDL_GPU's Vulkan backend binds of a uniform block (its MAX_UBO_SECTION_SIZE).
MAX_UNIFORM_BLOCK = 4096

# MSVC limits a single string literal to about 16 KB; longer MSL is split. (The MSL is compiled
# only on Apple; see code_arrays.)
MSL_PIECE = 8000


# These also get a k<Name>Plain<Stage> variant compiled with OE_PLAIN (shaders/lighting.glsl), with the same
# resources, so that the renderer binds both alike.
PLAIN = ("detail.frag", "ground.frag", "ground_blend.frag", "mesh.frag", "mesh_alpha.frag", "mesh_overlay.frag", "water.frag")
# (k<Name>Photo<Stage>: the same with the photographic style, OE_PHOTO.)
# And a k<Name>Dry<Stage> and k<Name>PhotoDry<Stage> variant of those, compiled with OE_DRY too.
DRY = ("ground.frag", "ground_blend.frag", "mesh.frag")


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


def run(src, command):
    """Runs a compiler tool; its own message, not a Python traceback, says what is wrong."""
    try:
        done = subprocess.run(command, capture_output=True, text=True)
    except FileNotFoundError:
        raise SystemExit(f"{command[0]} is not on PATH (install glslang, spirv-tools and spirv-cross, or the Vulkan SDK)")
    if done.returncode:
        raise SystemExit(f"{src.name}: {command[0]} failed\n{done.stdout}{done.stderr}".rstrip())
    return done.stdout


def renumber_msl(src, msl, ubos, ssbos, samplers, uniforms=None):
    """Assigns [[buffer(n)]]: uniform buffer b -> b, storage buffer s -> len(ubos) + s, where s counts
    the storage buffers from 0 (their GLSL bindings follow the samplers)."""
    # A shader may leave a declared block unused, and spirv-cross then drops it from the MSL: nothing
    # to renumber, the others keep the index their binding gives. `uniforms`: the engine's count,
    # for a mod's shader that reflects fewer.
    for blocks, base in ((ubos, 0), (ssbos, (len(ubos) if uniforms is None else uniforms) - samplers)):
        for b in blocks:
            pattern = re.compile(r"(\b" + re.escape(b["name"]) + r"&\s+\w+\s+\[\[buffer\()(\d+)(\)\]\])")
            msl, n = pattern.subn(lambda m: m.group(1) + str(base + b["binding"]) + m.group(3), msl)
            unused = n == 0 and not re.search(r"\b" + re.escape(b["name"]) + r"&", msl)
            if n != 1 and not unused:
                raise SystemExit(f"{src.name}: found {n} MSL bindings of {b['name']}, expected 1")
    return msl


def msl_literal(msl):
    pieces, current = [], ""
    for line in msl.splitlines(keepends=True):
        if current and len(current) + len(line) > MSL_PIECE:
            pieces.append(current)
            current = ""
        current += line.rstrip(" \t\n") + ("\n" if line.endswith("\n") else "")
    pieces.append(current)
    return "\n".join(f'    R"msl({p})msl"' for p in pieces)


def spirv(src, tmp, defines=()):
    spv = pathlib.Path(tmp) / (src.name + ".spv")
    run(src, ["glslangValidator", "-V", "--quiet", *defines, *INCLUDE_FLAGS, "-o", str(spv), str(src)])
    # MSL 2.1: invariant positions (depth pre-pass). Bindings as MSL indices: SDL_GPU binds sampler slot n to [[texture(n)]] and [[sampler(n)]].
    msl = run(src, ["spirv-cross", str(spv), "--msl", "--msl-version", "20100", "--msl-decoration-binding"])
    refl = json.loads(run(src, ["spirv-cross", str(spv), "--reflect"]))
    for block in refl.get("ubos", []):
        if block["block_size"] > MAX_UNIFORM_BLOCK:
            raise SystemExit(f"{src.name}: uniform block {block['name']} is {block['block_size']} bytes; "
                             f"SDL_GPU on Vulkan reads only the first {MAX_UNIFORM_BLOCK}")
    # After the reflection: the optimiser drops unused resources. Drivers do much of this again, not all.
    run(src, ["spirv-opt", "-O", str(spv), "-o", str(spv)])
    return spv, msl, refl


def query(src, tmp):
    """A native ray query shader: every binding is the same number on Metal and Vulkan
    (OE_RAY_BINDING_*, oe/render/ray_shared.h), checked here."""
    spv = pathlib.Path(tmp) / (src.name + ".spv")
    run(src, ["glslangValidator", "-S", "comp", "--target-env", "vulkan1.2", "--quiet", *INCLUDE_FLAGS,
              "-o", str(spv), str(src)])
    msl = run(src, ["spirv-cross", str(spv), "--msl", "--msl-version", "24000", "--msl-decoration-binding"])
    refl = json.loads(run(src, ["spirv-cross", str(spv), "--reflect"]))
    header = (INCLUDES[0] / "oe" / "render" / "ray_shared.h").read_text(encoding="utf-8")
    defines = dict(re.findall(r"#define\s+OE_(RAY_\w+)\s+(\d+)", header))
    resources = refl.get("ssbos", []) + refl.get("acceleration_structures", [])
    bindings = sorted(r["binding"] for r in resources)
    if (any(r["set"] != 0 for r in resources) or bindings != list(range(int(defines["RAY_BINDINGS"])))
            or refl.get("ubos")):
        raise SystemExit(f"{src.name}: bindings {bindings} do not match oe/render/ray_shared.h")
    if refl["entryPoints"][0]["workgroup_size"] != [int(defines["RAY_GROUP"]), 1, 1]:
        raise SystemExit(f"{src.name}: the workgroup size is not OE_RAY_GROUP")
    name = ident(src)
    # Native backends read these arrays directly. Vulkan also uses sizeof on the declaration.
    declaration = (f"extern const std::uint8_t k{name}Spirv[{spv.stat().st_size}];\n"
                   f"extern const char k{name}Msl[];\n")
    return declaration, code_arrays(src, spv, msl)


def code_arrays(src, spv, msl, name=None):
    if ')msl"' in msl:
        raise SystemExit("MSL output contains the raw string delimiter")
    data = spv.read_bytes()
    name = name or ident(src)
    lines = []
    for i in range(0, len(data), 16):
        lines.append("    " + ", ".join(f"0x{b:02x}" for b in data[i:i + 16]) + ",")
    return (f"\n// {src.name}\nconstexpr std::uint8_t k{name}Spirv[] = {{\n" + "\n".join(lines) +
            # The MSL is read only by the Metal backend: other platforms get an empty string, so a
            # long shader never meets MSVC's 64 KB limit on a concatenated literal, and clang is
            # told the long literal is meant (-Woverlength-strings).
            f"\n}};\n#if defined(__APPLE__)\nconstexpr char k{name}Msl[] =\n{msl_literal(msl)};\n"
            f"#else\nconstexpr char k{name}Msl[] = \"\";\n#endif\n")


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
    return f"extern const ComputeCode k{name};\n", (code_arrays(src, spv, msl) +
            f"constinit const ComputeCode k{name}{{k{name}Spirv, sizeof(k{name}Spirv), "
            f"k{name}Msl, {len(read)}, {len(write)}, {len(ubos)}, {x}, {y}, {z}}};\n")


def graphics(src, tmp, variant="", defines=()):
    spv, msl, refl = spirv(src, tmp, defines)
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
    if variant:
        name = name[:-len("Frag")] + variant + "Frag"
    return f"extern const ShaderCode k{name};\n", (code_arrays(src, spv, msl, name) +
            f"constinit const ShaderCode k{name}{{k{name}Spirv, sizeof(k{name}Spirv), "
            f"k{name}Msl, {len(samplers)}, 0, {len(ssbos)}, {len(ubos)}}};\n")


def sources_digest():
    """Of everything the generated header is made from, so that a stale one is noticed without the
    compilers (tests/tools/test_shaders_generated.py)."""
    h = hashlib.sha256()
    for path in sorted(p for p in SHADERS.iterdir() if p.is_file()) + [INCLUDES[0] / "oe/render/ray_shared.h"]:
        h.update(path.name.encode() + b"\0" + path.read_bytes().replace(b"\r\n", b"\n") + b"\0")
    return h.hexdigest()


def main() -> int:
    banner = [
        "// Generated by tools/compile_shaders.py from src/drivers/shaders. Do not edit.\n",
        f"// sources {sources_digest()}\n",
    ]
    header = banner + [
        "#pragma once\n\n#include <cstddef>\n#include <cstdint>\n\n",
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
    source = banner + [
        '#include "shaders.generated.hpp"\n\n',
        "#if defined(__clang__)\n#pragma clang diagnostic push\n"
        "#pragma clang diagnostic ignored \"-Woverlength-strings\"\n#endif\n\n",
        "namespace oe::drivers::shaders {\n",
    ]

    def emit(shader):
        declaration, definition = shader
        header.append(declaration)
        source.append(definition)

    with tempfile.TemporaryDirectory() as tmp:
        for src in sorted(SHADERS.glob("*.vert")) + sorted(SHADERS.glob("*.frag")):
            emit(graphics(src, tmp))
            if src.name in PLAIN:
                emit(graphics(src, tmp, "Plain", ["-DOE_PLAIN=1"]))
                emit(graphics(src, tmp, "Photo", ["-DOE_PLAIN=1", "-DOE_PHOTO=1"]))
            if src.name in DRY:
                emit(graphics(src, tmp, "Dry", ["-DOE_PLAIN=1", "-DOE_DRY=1"]))
                emit(graphics(src, tmp, "PhotoDry", ["-DOE_PLAIN=1", "-DOE_PHOTO=1", "-DOE_DRY=1"]))
        # Native Metal and Vulkan ray queries use an acceleration structure at binding zero.
        for src in sorted(SHADERS.glob("*.query")):
            emit(query(src, tmp))
        for src in sorted(SHADERS.glob("*.comp")):
            emit(compute(src, tmp))
    header.append("\n} // namespace oe::drivers::shaders\n")
    source.append("\n} // namespace oe::drivers::shaders\n\n#if defined(__clang__)\n#pragma clang diagnostic pop\n#endif\n")
    for path, parts in ((OUT, header), (SOURCE, source)):
        path.write_text("".join(parts), encoding="utf-8")
        print(f"wrote {path.relative_to(ROOT)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
