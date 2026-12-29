"""Build OpenEmery for Apple Silicon and package it as a disk image.

    python3 -I packaging/macos/dmg.py                      build with the macos-release preset, then package
    python3 -I packaging/macos/dmg.py <build directory>    package a finished OE_MACOS_PREVIEW Release build

The disk image, its checksum and the symbols for crash reports (keep them) go into out/macos/. layout.py makes the look of its window.
"""
import hashlib
import plistlib
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
VOLUME = "OpenEmery"  # the background is found by this name, see layout.py
# What ends up in the package. Other changed files do not make it "-dirty".
SOURCES = ("CMakeLists.txt", "CMakePresets.json", "cmake", "src", "apps", "third_party", "online", "data",
           "packaging", "LICENSE", "tools/compile_mod_shaders.py", "tools/compile_shaders.py",
           "docs/modding/graphics.md")


def output(*args):
    return subprocess.check_output(args, cwd=ROOT, text=True).strip()


def run(*args, cwd=ROOT):
    subprocess.run(args, cwd=cwd, check=True)


def executable(source, dest, symbols=None):
    if output("lipo", "-archs", source) != "arm64":
        sys.exit(f"Expected arm64 binary at {source}")
    for line in output("otool", "-L", source).splitlines()[1:]:
        if not line.strip().startswith(("/System/Library/", "/usr/lib/")):
            sys.exit(f"Unbundled dependency in {source}: {line}")
    shutil.copyfile(source, dest)
    dest.chmod(0o755)
    if symbols:  # for crash reports
        run("dsymutil", source, "-o", symbols / (source.name + ".dSYM"))
    run("strip", "-x", dest)
    run("codesign", "--force", "--sign", "-", dest)


def bundle(stage, build, symbols, version, revision, editor=False):
    name = "OpenEmery Editor" if editor else "OpenEmery"
    binary = "oe-editor" if editor else "oe-game"
    icon = name.replace(" ", "") + ".icns"
    app = stage / (name + ".app")
    mac = app / "Contents/MacOS"
    resources = app / "Contents/Resources"
    mac.mkdir(parents=True)
    resources.mkdir()
    shutil.copyfile(HERE / icon, resources / icon)
    info = dict(CFBundleName=name, CFBundleDisplayName=name, CFBundleExecutable=binary,
                CFBundleIconFile=icon,
                CFBundleIdentifier="org.openemery." + ("editor" if editor else "game"),
                CFBundlePackageType="APPL", CFBundleVersion=version,
                CFBundleShortVersionString=version, LSMinimumSystemVersion="26.0",
                NSHighResolutionCapable=True, OpenEmeryRevision=revision)
    folder = build / "apps" / binary
    executable(folder / binary, mac / binary, symbols)
    executable(build / "apps/oe-bugsquasher/oe-bugsquasher", mac / "oe-bugsquasher", symbols)
    if not editor:
        info["NSBonjourServices"] = ["_openemery._tcp"]
        info["NSLocalNetworkUsageDescription"] = "Find and join OpenEmery games on your network."
        executable(folder / "oe-online", mac / "oe-online")
        # SDL_GetBasePath returns Resources in an app bundle.
        (resources / "oe-online").symlink_to("../MacOS/oe-online")
    # The engine's own data (D-123), found there at run time. The editor needs only its icons.
    part = "OpenEmery/UI/Editor" if editor else "."
    shutil.copytree(ROOT / "data/engine" / part, resources / "engine" / part, ignore=shutil.ignore_patterns(".*"))
    (app / "Contents/Info.plist").write_bytes(plistlib.dumps(info))
    run("codesign", "--force", "--sign", "-", app)
    run("codesign", "--verify", "--deep", "--strict", app)


def mod_sdk(stage):
    """What a mod author needs to build shaders, without a source checkout."""
    sdk = stage / "Mod SDK"
    sdk.mkdir()
    for name in ("compile_mod_shaders.py", "compile_shaders.py"):
        shutil.copyfile(ROOT / "tools" / name, sdk / name)
    shutil.copytree(ROOT / "src/drivers/shaders", sdk / "shaders", ignore=shutil.ignore_patterns(".*"))
    # Included by some shaders and shared with C++, where compile_shaders.py looks for it.
    header = "oe/render/ray_shared.h"
    (sdk / "shaders/oe/render").mkdir(parents=True)
    shutil.copyfile(ROOT / "src/render/include" / header, sdk / "shaders" / header)
    shutil.copyfile(ROOT / "docs/modding/graphics.md", sdk / "graphics.md")


def notices(stage, build, cache):
    licenses = stage / "Licenses"
    licenses.mkdir()
    for path, name in [(ROOT / "LICENSE", "OpenEmery"), (ROOT / "third_party/cint/COPYING", "CINT"),
                       (ROOT / "third_party/smaa/LICENSE.txt", "SMAA"), (HERE / "boost.txt", "Boost"),
                       (HERE.parent / "windows/pl_mpeg.txt", "pl_mpeg")]:
        shutil.copyfile(path, licenses / (name + ".txt"))
    for dep, file in dict(utf8proc="LICENSE.md", pugixml="LICENSE.md", tomlplusplus="LICENSE",
                          stb="LICENSE", sdl3="LICENSE.txt", imgui="LICENSE.txt", joltphysics="LICENSE",
                          recastnavigation="License.txt", cgltf="LICENSE", minimp3="LICENSE",
                          libressl="COPYING", mdns="LICENSE", freetype="docs/FTL.TXT",
                          rmlui="LICENSE.txt", quickjs="LICENSE", lunasvg="LICENSE").items():
        source = cache.get("FETCHCONTENT_SOURCE_DIR_" + dep.upper()) or build / "_deps" / (dep + "-src")
        shutil.copyfile(Path(source) / file, licenses / (dep + ".txt"))
        if dep == "lunasvg":
            shutil.copyfile(Path(source) / "plutovg/LICENSE", licenses / "plutovg.txt")
    run("cmake", "-DGO=" + cache["OE_GO"], f"-DOUTPUT={licenses / 'Online.txt'}",
        "-P", HERE.parent / "windows/OnlineNotices.cmake", cwd=ROOT / "online")


def main(build=None):
    if not build:
        build = ROOT / "build/macos"
        run("tools/heavy.sh", "cmake", "--preset", "macos-release")
        run("tools/heavy.sh", "cmake", "--build", "--preset", "macos-release")
    cache = {}
    for line in (build / "CMakeCache.txt").read_text().splitlines():
        if line and not line.startswith(("#", "//")) and "=" in line:
            key, value = line.split("=", 1)
            cache[key.split(":")[0]] = value
    for key, expected in dict(OE_MACOS_PREVIEW="ON", OE_BUILD_ONLINE="ON",
                              CMAKE_OSX_DEPLOYMENT_TARGET="26.0", CMAKE_BUILD_TYPE="Release").items():
        if cache.get(key) != expected:
            sys.exit(f"Expected {key}={expected} in {build}")
    commit = output("git", "rev-parse", "HEAD")
    # A package of uncommitted changes must not pass for the commit.
    dirty = "-dirty" if output("git", "status", "--porcelain", "--", *SOURCES) else ""
    revision = commit + dirty
    version = cache["CMAKE_PROJECT_VERSION"]
    out = ROOT / "out/macos"
    out.mkdir(parents=True, exist_ok=True)
    dmg = out / f"OpenEmery-{version}-{commit[:7]}{dirty}-macOS-arm64.dmg"
    symbols = out / (dmg.stem + "-symbols")
    shutil.rmtree(symbols, ignore_errors=True)
    symbols.mkdir()
    with tempfile.TemporaryDirectory(dir=build) as temp:
        stage = Path(temp) / "volume"
        stage.mkdir()
        for editor in (False, True):
            bundle(stage, build, symbols, version, revision, editor)
        extras = stage / "Extras"
        extras.mkdir()
        notices(extras, build, cache)
        mod_sdk(extras)
        (stage / ".background").mkdir()
        shutil.copyfile(HERE / "background.tiff", stage / ".background/background.tiff")
        shutil.copyfile(HERE / "DS_Store", stage / ".DS_Store")
        (stage / "Applications").symlink_to("/Applications")
        (stage / "ReadMe.txt").write_text((HERE / "ReadMe.txt").read_text() + f"\nVersion {version}\nSource revision {revision}\n")
        image = Path(temp) / dmg.name
        run("hdiutil", "create", "-volname", VOLUME, "-fs", "HFS+", "-format", "UDZO",
            "-srcfolder", stage, image)
        run("hdiutil", "verify", image)
        image.replace(dmg)
    digest = hashlib.sha256(dmg.read_bytes()).hexdigest()
    dmg.with_suffix(".dmg.sha256").write_text(f"{digest}  {dmg.name}\n")
    print(dmg)


if __name__ == "__main__":
    if len(sys.argv) > 2 or sys.argv[1:2] in (["-h"], ["--help"]):
        sys.exit(__doc__)
    main(Path(sys.argv[1]).resolve() if len(sys.argv) == 2 else None)
