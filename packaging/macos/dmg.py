"""Package an Apple Silicon preview from an OE_MACOS_PREVIEW Release build."""
import hashlib
import plistlib
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]


def output(*args):
    return subprocess.check_output(args, cwd=ROOT, text=True).strip()


def run(*args, cwd=ROOT):
    subprocess.run(args, cwd=cwd, check=True)


def executable(source, dest):
    if output("lipo", "-archs", source) != "arm64":
        sys.exit(f"Expected arm64 binary at {source}")
    for line in output("otool", "-L", source).splitlines()[1:]:
        if not line.strip().startswith(("/System/Library/", "/usr/lib/")):
            sys.exit(f"Unbundled dependency in {source}: {line}")
    shutil.copyfile(source, dest)
    dest.chmod(0o755)
    run("strip", "-x", dest)
    run("codesign", "--force", "--sign", "-", dest)


def bundle(stage, build, version, revision, editor=False):
    name = "OpenEmery Editor" if editor else "OpenEmery"
    binary = "oe-editor" if editor else "oe-game"
    app = stage / (name + ".app")
    mac = app / "Contents/MacOS"
    resources = app / "Contents/Resources"
    mac.mkdir(parents=True)
    resources.mkdir()
    info = dict(CFBundleName=name, CFBundleDisplayName=name, CFBundleExecutable=binary,
                CFBundleIdentifier="org.openemery." + ("editor" if editor else "game"),
                CFBundlePackageType="APPL", CFBundleVersion=version,
                CFBundleShortVersionString=version, LSMinimumSystemVersion="26.0",
                NSHighResolutionCapable=True, OpenEmeryRevision=revision)
    folder = build / "apps" / binary
    executable(folder / binary, mac / binary)
    if not editor:
        info["NSBonjourServices"] = ["_openemery._tcp"]
        info["NSLocalNetworkUsageDescription"] = "Find and join OpenEmery games on your network."
        executable(folder / "oe-online", mac / "oe-online")
        # SDL_GetBasePath returns Resources in an app bundle.
        (resources / "oe-online").symlink_to("../MacOS/oe-online")
        # The engine's own data (D-123), found there at run time.
        shutil.copytree(ROOT / "data/engine", resources / "engine",
                        ignore=shutil.ignore_patterns(".*"))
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
    # The header some shaders include, where compile_shaders.py looks for it.
    (sdk / "shaders/oe/render").mkdir(parents=True)
    shutil.copyfile(ROOT / "src/render/include/oe/render/ray_shared.h", sdk / "shaders/oe/render/ray_shared.h")
    header = "oe/render/ray_shared.h"  # included by the shaders, shared with C++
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
                          libressl="COPYING", mdns="LICENSE").items():
        source = cache.get("FETCHCONTENT_SOURCE_DIR_" + dep.upper()) or build / "_deps" / (dep + "-src")
        shutil.copyfile(Path(source) / file, licenses / (dep + ".txt"))
    run("cmake", "-DGO=" + cache["OE_GO"], f"-DOUTPUT={licenses / 'Online.txt'}",
        "-P", HERE.parent / "windows/OnlineNotices.cmake", cwd=ROOT / "online")


def main(build):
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
    dirty = "-dirty" if output("git", "status", "--porcelain") else ""
    revision = commit + dirty
    out = ROOT / "out" / ("DevPreview-" + commit[:7] + dirty)
    out.mkdir(parents=True, exist_ok=True)
    dmg = out / f"OpenEmery-{out.name}-macOS-arm64.dmg"
    with tempfile.TemporaryDirectory(dir=build) as temp:
        stage = Path(temp) / "volume"
        stage.mkdir()
        for editor in (False, True):
            bundle(stage, build, cache["CMAKE_PROJECT_VERSION"], revision, editor)
        notices(stage, build, cache)
        mod_sdk(stage)
        (stage / "Applications").symlink_to("/Applications")
        (stage / "ReadMe.txt").write_text((HERE / "ReadMe.txt").read_text() + f"\nSource revision {revision}\n")
        image = Path(temp) / dmg.name
        run("hdiutil", "create", "-volname", "OpenEmery Preview", "-fs", "HFS+", "-format", "UDZO",
            "-srcfolder", stage, image)
        run("hdiutil", "verify", image)
        image.replace(dmg)
    digest = hashlib.sha256(dmg.read_bytes()).hexdigest()
    dmg.with_suffix(".dmg.sha256").write_text(f"{digest}  {dmg.name}\n")
    print(dmg)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("Usage: python3 packaging/macos/dmg.py <build directory>")
    main(Path(sys.argv[1]).resolve())
