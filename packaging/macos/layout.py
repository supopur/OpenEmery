"""Remake the look of the disk image window: background.tiff and DS_Store, both kept in git.

    python3 -I packaging/macos/layout.py      (needs rsvg-convert: brew install librsvg)

Run it after changing background.svg or a position below. dmg.py only copies the two files, so
packaging needs no Finder and also works where nobody is logged in. Finder draws the icon names in
black over a background picture, also in dark mode: keep the area behind the icons light.
"""
import plistlib
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
VOLUME = "OpenEmery"  # the background is found by this name: dmg.py uses the same one
WIDTH, HEIGHT, TITLE_BAR = 760, 520, 32
ICONS = {"OpenEmery.app": (130, 216), "OpenEmery Editor.app": (290, 216), "Applications": (630, 216),
         "ReadMe.txt": (480, 411), "Extras": (630, 411)}


def run(*args):
    return subprocess.run(args, check=True, capture_output=True).stdout


def background(folder):
    pictures = []
    for scale, name in (1, "background.png"), (2, "background@2x.png"):
        pictures.append(folder / name)
        run("rsvg-convert", "-z", str(scale), "-o", pictures[-1], HERE / "background.svg")
        dpi = str(72 * scale)
        run("sips", "-s", "dpiWidth", dpi, "-s", "dpiHeight", dpi, pictures[-1])
    run("tiffutil", "-cathidpicheck", *pictures, "-out", HERE / "background.tiff")


def finder_script():
    places = "\n".join(f'set position of item "{name}" of w to {{{x}, {y}}}' for name, (x, y) in ICONS.items())
    return f'''tell application "Finder" to tell disk "{VOLUME}"
open
set w to container window
set current view of w to icon view
set toolbar visible of w to false
set statusbar visible of w to false
set pathbar visible of w to false
set bounds of w to {{200, 140, {200 + WIDTH}, {140 + HEIGHT + TITLE_BAR}}}
set o to icon view options of w
set arrangement of o to not arranged
set icon size of o to 112
set text size of o to 13
set background picture of o to file ".background:background.tiff"
{places}
update without registering applications
delay 1
close
end tell'''


def main():
    if Path("/Volumes", VOLUME).exists():
        sys.exit(f"Eject the disk {VOLUME} first")
    with tempfile.TemporaryDirectory() as temp:
        temp = Path(temp)
        background(temp)
        stage = temp / "volume"
        (stage / ".background").mkdir(parents=True)
        shutil.copyfile(HERE / "background.tiff", stage / ".background/background.tiff")
        for name in ICONS:
            if name == "Applications":
                (stage / name).symlink_to("/Applications")
            elif name.endswith(".txt"):
                (stage / name).touch()
            else:
                (stage / name).mkdir()
        image = temp / "layout.dmg"
        run("hdiutil", "create", "-volname", VOLUME, "-fs", "HFS+", "-format", "UDRW", "-size", "20m",
            "-srcfolder", stage, image)
        attached = plistlib.loads(run("hdiutil", "attach", "-plist", "-noautoopen", image))
        disk = next(e for e in attached["system-entities"] if "mount-point" in e)
        try:
            run("osascript", "-e", finder_script())
            store = Path(disk["mount-point"], ".DS_Store")
            for _ in range(20):  # Finder writes it a moment after the window closes
                run("sync")
                if store.exists() and b"background.tiff" in store.read_bytes():
                    break
                time.sleep(0.5)
            else:
                sys.exit("Finder did not save the window")
            shutil.copyfile(store, HERE / "DS_Store")
        finally:
            run("hdiutil", "detach", disk["dev-entry"])


if __name__ == "__main__":
    main()
