"""Shader author workflow. Requires glslangValidator and spirv-cross on PATH (exit 77 without)."""
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
ENGINE = ROOT / "src" / "drivers" / "shaders"
COMPILER = ROOT / "tools" / "compile_mod_shaders.py"


def run(mod, *args):
    return subprocess.run([sys.executable, "-I", COMPILER, mod, *args], capture_output=True, text=True)


def ok(mod, *args):
    done = run(mod, *args)
    assert done.returncode == 0, done.stdout + done.stderr
    return done


def refused(mod, word):
    done = run(mod)
    assert done.returncode and word in done.stderr, (word, done.stdout, done.stderr)
    assert "Traceback" not in done.stderr, done.stderr


def header(path):
    data = path.read_bytes()
    magic, version, samplers, buffers, uniforms, spv, msl, _, checksum = struct.unpack_from("<4s7IQ", data)
    assert magic == b"OES2"
    assert version == int((ENGINE / "mod_interface.version").read_text())
    assert len(data) == 40 + spv + msl
    assert data[40:44] == b"\x03\x02\x23\x07" and b"main0" in data[40 + spv:]
    h = 0xcbf29ce484222325
    for b in data[40:]:
        h = ((h ^ b) * 0x100000001b3) & 0xffffffffffffffff
    assert h == checksum
    return samplers, buffers, uniforms


def test(mod):
    folder = mod / "OpenEmery" / "Shaders"
    source = folder / "tonemap.frag"
    output = folder / "tonemap.frag.oes"
    assert "tonemap.frag" in ok(mod, "--init").stdout
    assert not folder.exists()
    ok(mod, "--init", "tonemap.frag")
    original = source.read_text()
    assert original.startswith("// oe-base ")

    # An untouched copy is not a mod: nothing is built, so engine fixes are never reverted.
    assert "unchanged copy" in ok(mod).stdout
    assert not output.exists()

    marker = "out_color = vec4(encoded, 1.0);"
    assert marker in original
    edited = original.replace(marker, "out_color = vec4(encoded.bgr, 1.0);")
    source.write_text(edited)
    ok(mod, "--init", "tonemap.frag")
    assert source.read_text() == edited
    ok(mod)
    assert list(folder.glob("*.oes")) == [output]
    assert header(output) == (7, 0, 1)
    built = output.read_bytes()

    # Another binding, swapped members: refused, and the last good pack stays.
    source.write_text(edited.replace("binding = 4", "binding = 9"))
    refused(mod, "does not exist")
    a, b = "vec4 tonemap_params;", "vec4 bloom_params;"
    swapped = edited.replace(a, "@@").replace(b, a + " //", 1).replace("@@", b)
    source.write_text(swapped)
    refused(mod, "differs")
    source.write_text(edited.replace("void main()", "void main( {"))
    refused(mod, "glslangValidator failed")
    assert output.read_bytes() == built

    # Leaving resources unused is fine.
    start = edited.index("void main()")
    source.write_text(edited[:start] +
                      "void main() { out_color = vec4(texture(hdr_frame, in_uv).rgb, 1.0); }\n")
    ok(mod)
    assert header(output) == (7, 0, 1)

    # The block a mod's tone mapping may add.
    source.write_text(edited[:start] + "layout(set = 3, binding = 1) uniform ModFrame "
                      "{ vec4 mod_time; vec4 mod_view; };\n" + edited[start:].replace(
                          "encoded.bgr,", "encoded.bgr * fract(mod_time.x),"))
    ok(mod)
    assert header(output) == (7, 0, 2)

    # Back to the copy: the pack goes away.
    source.write_text(original)
    ok(mod)
    assert not output.exists()

    # An include reaches every stage that reads it; new stages beyond the old nine can be replaced.
    source.unlink()
    text = (ENGINE / "bloom_up.frag").read_text()
    (folder / "bloom_up.frag").write_text(text + "\n// changed\n")
    assert "Nothing to ship" in ok(mod).stdout
    (folder / "bloom_up.frag").unlink()

    # The original water uniform remains usable, with the original layout only.
    old = """#version 450
layout(set = 3, binding = 3) uniform Water {
    vec4 water_params;
    vec4 water_terrain;
    vec4 water_terrain2;
};
layout(location = 0) out vec4 out_color;
layout(location = 1) out float out_distance;
layout(location = 2) out vec4 out_reflect;
void main() {
    out_color = vec4(water_params.y);
    out_distance = water_terrain.x;
    out_reflect = water_terrain2;
}
"""
    (folder / "water.frag").write_text(old)
    ok(mod)
    assert header(folder / "water.frag.oes") == (10, 5, 4)
    (folder / "water.frag").write_text(old.replace("water_terrain2", "other"))
    refused(mod, "differs")

    # The example builds.
    example = mod / "example"
    shutil.copytree(ROOT / "examples" / "photographic", example)
    ok(example)
    assert (example / "OpenEmery" / "Shaders" / "tonemap.frag.oes").is_file()


if __name__ == "__main__":
    if not shutil.which("glslangValidator") or not shutil.which("spirv-cross"):
        print("skipped: glslangValidator or spirv-cross not on PATH")
        sys.exit(77)
    with tempfile.TemporaryDirectory() as root:
        test(Path(root))
        print("ok")
