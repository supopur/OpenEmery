#!/usr/bin/env python3
"""Build a mod's GLSL overrides into shader packs (.oes) for the engine.

  compile_mod_shaders.py <mod>                      build every changed stage
  compile_mod_shaders.py <mod> --init tonemap.frag  copy engine sources to start from
  compile_mod_shaders.py <mod> --init               list what can be copied

Sources live in <mod>/OpenEmery/Shaders. Only put the files you change there: everything else is
read from the engine's sources at each build, so engine fixes reach your mod. Needs
glslangValidator and spirv-cross on PATH (the Vulkan SDK has both). docs/modding/graphics.md.
"""
import argparse
import hashlib
import importlib.util
import pathlib
import re
import shutil
import struct
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("compiler", HERE / "compile_shaders.py")
compiler = importlib.util.module_from_spec(spec)
spec.loader.exec_module(compiler)

BASE = "// oe-base "
MOD_FRAME_STAGE = "tonemap.frag"
MOD_FRAME = (("mod_time", "vec4", 0, None, None, None), ("mod_view", "vec4", 16, None, None, None))
RESOURCES = ("textures", "ubos", "ssbos")
UNSUPPORTED = ("images", "push_constants", "separate_images", "separate_samplers", "subpass_inputs",
               "acceleration_structures", "atomic_counters")


def engine_folder(given):
    """The engine's shader sources: a source checkout, or the Mod SDK shipped with the game."""
    for folder in [given] if given else [HERE.parent / "src" / "drivers" / "shaders", HERE / "shaders"]:
        if folder and (folder / "mod_interface.version").is_file():
            return folder
    raise SystemExit("cannot find the engine's shader sources; pass --engine <folder>")


def stages(engine):
    return sorted(p.name for p in engine.iterdir() if p.suffix in (".vert", ".frag"))


def body_of(text):
    """(recorded base hash or None, the text without the header line)."""
    if text.startswith(BASE):
        line, _, rest = text.partition("\n")
        return line[len(BASE):].split()[0], rest
    return None, text


def digest(text):
    return hashlib.sha256(text.replace("\r\n", "\n").encode("utf-8")).hexdigest()[:16]


def shape(reflection, kind):
    members = reflection.get("types", {}).get(kind, {}).get("members")
    if members is None:
        return kind
    return tuple((m.get("name"), shape(reflection, m["type"]), m.get("offset"),
                  tuple(m["array"]) if "array" in m else None, m.get("array_stride"), m.get("matrix_stride"))
                 for m in members)


def resources(reflection):
    out = {}
    for category in ("inputs", "outputs") + RESOURCES:
        for item in reflection.get(category, []):
            if category in ("inputs", "outputs"):
                key = (category, item.get("location"))
            else:
                key = (category, item.get("set"), item.get("binding"))
            out[key] = (shape(reflection, item["type"]), tuple(item.get("array", [])),
                        item.get("block_size"), bool(item.get("readonly")))
    return out


def check_interface(name, engine, mod):
    """A mod may leave engine resources unused; it may not change or add any. Returns whether the
    stage declares the mod's own ModFrame block."""
    for category in UNSUPPORTED:
        if mod.get(category):
            raise SystemExit(f"{name}: {category.replace('_', ' ')} are not available to shaders")
    own, used = resources(engine), resources(mod)
    mod_frame = False
    for key, value in used.items():
        label = " ".join(str(k) for k in key)
        if key in own:
            # The old Water block is the exact 48-byte prefix preceding the
            # optional ripple grid. Match the runtime's check_spirv.
            if name == "water.frag" and key == ("ubos", 3, 3) and value == (own[key][0][:3], (), 48, False):
                continue
            if own[key] != value:
                raise SystemExit(f"{name}: {label} differs from the engine's. Keep its member names, "
                                 f"types, order, bindings and layout.\n  engine: {own[key][0]}\n"
                                 f"  mod:    {value[0]}")
        elif name == MOD_FRAME_STAGE and key == ("ubos", 3, 1) and value[0] == MOD_FRAME:
            mod_frame = True
        else:
            raise SystemExit(f"{name}: {label} does not exist in the engine's shader (bindings and "
                             f"locations must be the engine's)")
    for key in own:
        if key[0] == "outputs" and key not in used:
            raise SystemExit(f"{name}: does not write output location {key[1]}")
    return mod_frame


def fnv1a(data):
    h = 0xcbf29ce484222325
    for b in data:
        h = ((h ^ b) * 0x100000001b3) & 0xffffffffffffffff
    return h


def pack(version, samplers, buffers, uniforms, spv, msl):
    return struct.pack("<4s7IQ", b"OES2", version, samplers, buffers, uniforms, len(spv), len(msl), 0,
                       fnv1a(spv + msl)) + spv + msl


def initialize(engine, folder, names):
    available = stages(engine) + sorted(p.name for p in engine.glob("*.glsl"))
    if not names:
        print("Copy only what you will change:", *available, sep="\n  ")
        return
    unknown = [n for n in names if n not in available]
    if unknown:
        raise SystemExit(f"not an engine source: {', '.join(unknown)} (run --init without names for a list)")
    folder.mkdir(parents=True, exist_ok=True)
    for name in names:
        target = folder / name
        if target.exists():
            print("kept", target)
            continue
        text = (engine / name).read_text(encoding="utf-8")
        target.write_text(f"{BASE}{digest(text)} (engine version of this file; keep this line)\n{text}",
                          encoding="utf-8")
        print("created", target)


def included_by(engine, folder, include):
    """The engine programs that read `include`, directly or through another include."""
    files = {p.name: p for p in engine.iterdir() if p.is_file()}
    files.update({p.name: p for p in folder.glob("*.glsl")})
    wanted, grew = {include}, True
    while grew:
        grew = False
        for name, path in files.items():
            if name not in wanted and wanted & set(
                    re.findall(r'#include\s+"([^"]+)"', path.read_text(encoding="utf-8"))):
                wanted.add(name)
                grew = True
    return wanted


def build(engine, folder):
    sources = sorted(p for p in folder.glob("*") if p.suffix in (".glsl", ".vert", ".frag", ".comp", ".query"))
    if not sources:
        raise SystemExit(f"No shader sources in {folder}")
    names = stages(engine)
    version = int((engine / "mod_interface.version").read_text().strip())
    with tempfile.TemporaryDirectory() as tmp:
        work = pathlib.Path(tmp) / "sources"
        baseline = pathlib.Path(tmp) / "engine"
        shutil.copytree(engine, work)
        shutil.copytree(engine, baseline)
        for src in sources:
            if src.suffix in (".comp", ".query"):
                raise SystemExit(f"{src.name}: compute and ray query programs cannot be replaced")
            if src.suffix != ".glsl" and src.name not in names:
                raise SystemExit(f"{src.name}: the engine has no such stage")
            recorded, text = body_of(src.read_text(encoding="utf-8"))
            own = engine / src.name
            if own.is_file():
                current = digest(own.read_text(encoding="utf-8"))
                if recorded == digest(text):
                    print(f"{src.name}: unchanged copy, using the engine's current file")
                    continue
                if recorded and recorded != current:
                    print(f"warning: {src.name}: the engine's file changed since you copied it; "
                          f"compare them and carry its changes over", file=sys.stderr)
                elif not recorded and digest(text) == current:
                    continue
            if src.suffix == ".glsl":
                affected = included_by(engine, folder, src.name)
                fixed = sorted(n for n in affected if n.endswith((".comp", ".query")))
                if fixed:
                    print(f"warning: {src.name} is also used by {', '.join(fixed)}, which keep the "
                          f"engine's version", file=sys.stderr)
            (work / src.name).write_text(text, encoding="utf-8")
        outputs = {}
        for name in names:
            vanilla, _, original = compiler.spirv(baseline / name, tmp)
            unchanged = vanilla.read_bytes()  # the next compile writes the same file name
            src = work / name
            spv, msl, refl = compiler.spirv(src, tmp)
            data = spv.read_bytes()
            if data == unchanged:
                continue
            mod_frame = check_interface(name, original, refl)
            samplers = len(original.get("textures", []))
            buffers = len(original.get("ssbos", []))
            uniforms = len(original.get("ubos", [])) + mod_frame
            metal = compiler.renumber_msl(src, msl, refl.get("ubos", []), refl.get("ssbos", []), samplers,
                                          uniforms=uniforms).encode("utf-8")
            outputs[name] = pack(version, samplers, buffers, uniforms, data, metal)
        # A failed compile leaves all previously built stages intact.
        folder.mkdir(parents=True, exist_ok=True)
        for name in names:
            path = folder / (name + ".oes")
            if name in outputs:
                path.write_bytes(outputs[name])
                print("wrote", path)
            elif path.exists() and path.read_bytes()[:3] == b"OES":
                path.unlink()
                print("removed", path, "(the stage is the engine's again)")
        if outputs:
            print(f"{len(outputs)} shader pack(s). Ship the .oes files; players allow and trust your mod.")
        else:
            print("Nothing to ship: no stage differs from the engine's.")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("mod", type=pathlib.Path)
    parser.add_argument("--init", nargs="*", metavar="NAME", help="copy engine sources to start from")
    parser.add_argument("--engine", type=pathlib.Path, help="the engine's shader source folder")
    args = parser.parse_args()
    engine = engine_folder(args.engine)
    folder = args.mod / "OpenEmery" / "Shaders"
    if args.init is not None:
        initialize(engine, folder, args.init)
    else:
        build(engine, folder)


if __name__ == "__main__":
    main()
