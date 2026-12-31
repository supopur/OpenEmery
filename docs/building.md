# Building and development setup

[← Back to the README](../README.md)

## What you need

| Tool | Why |
|---|---|
| Git | Cloning, and fetching some dependencies |
| CMake 3.25 or newer | Build system |
| Ninja | Used by all the presets |
| A C++20 compiler | Apple Clang, MSVC 2022 or GCC |
| The original game, installed | To run anything; not needed to build |
| Internet on the first configure | Missing libraries are downloaded at pinned versions |

Optional: [ccache](https://ccache.dev/) (used automatically, much faster rebuilds), Python 3
(research tools and code generators in `tools/`), `glslangValidator`, `spirv-cross` and
`spirv-opt` (the package `spirv-tools`; only if you change shaders).

On Linux the build warns when it finds a system SDL3: that one lacks our two speed-ups
(`cmake/PatchSdl.cmake`, D-157, D-158). `-DCMAKE_DISABLE_FIND_PACKAGE_SDL3=ON` fetches and patches it instead.

The libraries (utf8proc, zlib, pugixml, toml++, SDL3, Dear ImGui, Jolt Physics, Recast Navigation, stb, cgltf, pl_mpeg,
minimp3, doctest, Boost.Beast, mdns.h and OpenSSL 3 or 4 with a LibreSSL fallback) need no
manual install. CINT, the script interpreter, is in `third_party/`.
Compiled shaders are committed. The ray driver uses Objective-C++ and the system
Metal framework on macOS. Other builds use Vulkan-Headers (system or fetched
1.3.296) and load the Vulkan driver at runtime. `-DOE_RAY_TRACING=OFF`
builds without the native backends (tracing then runs on the CPU). Regenerate shaders including
`triangle.query` with `python3 -I tools/compile_shaders.py` using glslang with
Vulkan 1.2 ray queries and SPIRV-Cross with MSL 2.4 support.

To exercise live MSAA switching and clustered light overflow on a GPU, build
`oe_tests_drivers` and run `OE_TEST_GPU=1 ctest --preset check -L drivers`.
These opt-in tests draw offscreen and require an SDL GPU backend.

To verify a machine with native ray tracing, build `oe_tests_drivers` and run
`OE_TEST_RAY_DEVICE=1 ctest --preset check -R "native ray queries"`. This opt-in
test compares hits, alpha tests and sun shadows of an instanced scene with the
CPU tracer, also after an instance moves and a mesh changes. It fails if the
driver is unavailable.

## Set up your system

### macOS

```bash
xcode-select --install
```

```bash
brew install cmake ninja ccache
```

#### macOS developer preview

On Apple Silicon, install Go with toolchain auto-selection enabled. One command builds
the game and editor and packages them:

```bash
python3 -I packaging/macos/dmg.py
```

It uses the `macos-release` preset in `build/macos` and writes
`out/macos/OpenEmery-<version>-<commit>-macOS-arm64.dmg` with its SHA-256 file. The preset
targets macOS 26 because Apple libc++ requires it for floating-point `std::from_chars`.
To package a build you already have, add its folder: `dmg.py build/macos`.

The script checks arm64 and system-only
dynamic links, copies `data/engine` into the game's `Contents/Resources/engine` (the Windows installer
puts it beside `oe-game.exe`), marks a package of uncommitted sources `-dirty`,
signs both apps and the internet helper ad hoc, verifies the
signatures and checks the disk image. Keep the folder `...-symbols` it writes beside every
image given to players: crash reports are read with it ([crash-reports.md](crash-reports.md)). SDL resolves the helper through a link
in the game's `Contents/Resources` to `Contents/MacOS/oe-online`.

The disk image window comes from two files in `packaging/macos/`: `background.tiff` and
`DS_Store` (window size and icon positions). After changing `background.svg` or a position in
`layout.py`, remake them on a Mac with a desktop session (needs `brew install librsvg`; macOS may
ask to let the terminal control Finder), then package again:

```bash
python3 -I packaging/macos/layout.py
```

See [installation instructions](game.md#macos-developer-preview).

### Windows

Install **Visual Studio 2022** (or its Build Tools) with the *Desktop development with C++*
workload, which includes CMake and Ninja, and [Git](https://git-scm.com/download/win).
Run all build commands in the **x64 Native Tools Command Prompt for VS 2022**.

If several files fail with MSVC `C1060` (out of heap space), retry the same
`cmake --build` command with `--parallel 3` to limit memory use. Ninja reuses
the object files that compiled successfully. The tagged builds do this by themselves.

#### Internet multiplayer

With Go on PATH at configure time, the `oe-game` target also builds the adjacent
`oe-online` helper. The Windows preview bundles it and its notices in that case.
Enable Go toolchain auto-selection for the version pinned in `online/go.mod`.
Use `-DOE_BUILD_ONLINE=OFF` for a game build without this step. Players need the
two executables together for [internet play](multiplayer.md#internet-play).
The separate `oe-online` target builds the viewer and command-line launcher.

#### Windows developer preview

For distribution, use a fresh build directory and [Inno Setup 7](https://jrsoftware.org/isinfo.php)
(tested with 7.1.1, x64). CMake finds it in its usual folders. Elsewhere, add
`-DOE_ISCC="C:\path\to\ISCC.exe"` to the configure command.
Keep the `check` preset's warning checks and override the build type for the
optimized, statically linked installer. Use a separate checkout from a debug build.

```bat
cmake --preset check -DCMAKE_BUILD_TYPE=Release -DOE_WINDOWS_PREVIEW=ON -DOE_BUILD_EDITOR=ON
cmake --build --preset check --target oe-windows-installer oe_tests_net oe_tests_server
set "OE_TEST_MDNS=1"
set "OE_GAME_DIR=C:\path\to\911 - First Responders"
ctest --preset check -L "^(net|server)$"
```

The installer lands in `build/check/OpenEmery-<version>-alpha.1-win64-setup.exe`. It is unsigned.
Distribute the matching source alongside it. See
[Playing OpenEmery](game.md#windows-developer-preview) for the player instructions.

#### Windows installer

| Part | What it does |
|---|---|
| `packaging/windows/OpenEmery.iss` | Inno Setup: copies the files, adds the shortcuts, undoes a failed installation, uninstalls |
| `apps/oe-setup` | the window people see. It finds the game, checks that OpenEmery is closed and starts the game at the end |
| `apps/soft_app` | what `oe-setup` and `oe-bugsquasher` share: a window with the look of the menus, drawn without a GPU |

The setup program unpacks `oe-setup.exe` and waits for it. After **Install** the window runs the same setup program again
with `/VERYSILENT` and reads its progress from a temporary file, named in `/PROGRESS`. Inno Setup cannot stop
halfway without its own window, so **Cancel** lets a first installation end and uninstalls it at once.
An update has no Cancel, because it replaces the old files. Windows Settings starts the uninstaller with `/WINDOW`,
which asks and confirms in our window.

The game's folder is the value `GameDirectory` of `HKEY_CURRENT_USER\Software\OpenEmery`. The installer replaces an
installation made with NSIS (up to 0.1.4) and takes over its game folder.

For unattended use:

```bat
OpenEmery-<version>-win64-setup.exe /VERYSILENT /SUPPRESSMSGBOXES /GAME="C:\path\to\game" /NOEDITOR
"%LOCALAPPDATA%\Programs\OpenEmery\unins000.exe" /VERYSILENT /SUPPRESSMSGBOXES
```

Without `/GAME` it looks for the game itself. `/NOEDITOR` skips or removes the editor. Exit code 1 means that there is no
game or OpenEmery is running; `/LOG="file"` says which.

`oe-setup --screenshot --file out.png --screen <name> [--large]` draws a screen on any system; without a name it lists
them. To test installing beside a real installation, compile the script with another name: add `/DId=OpenEmeryTest` to the
`ISCC` command. It then has its own folder, shortcuts and registry keys.

State on 2026-12-30, on Windows 11 with such a test name: silent installation, update, removing and adding the editor, taking
over from NSIS, refusing while OpenEmery runs, and uninstalling; the same in the window by keyboard, with Cancel. The window was
driven over SSH, so **its title bar, the folder dialog and starting the game have not been looked at on a desktop yet**, nor
has Windows 10.

### Linux

Linux is a target but gets the least testing. On Ubuntu or Debian, start with:

```bash
sudo apt install build-essential git cmake ninja-build ccache pkg-config libasound2-dev libpulse-dev libpipewire-0.3-dev libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxfixes-dev libxi-dev libxss-dev libxtst-dev libxkbcommon-dev libwayland-dev wayland-protocols libdecor-0-dev libdrm-dev libgbm-dev libgl1-mesa-dev libegl1-mesa-dev libdbus-1-dev libudev-dev
```

These are what SDL3 needs when it is built from source; see SDL's
[Linux notes](https://wiki.libsdl.org/SDL3/README-linux) for other distributions. The viewer
renders through Vulkan, so you also need a working Vulkan driver.

## Tagged builds

The [Tagged builds workflow](https://github.com/supopur/OpenEmery/actions/workflows/ci.yml)
runs on the creation of a matching Git tag. Branch pushes, pull requests, tag
deletions and unrelated tags do not start builds. macOS runners are deferred.

| Tag | Use |
|---|---|
| `DevPreview` | First developer preview |
| `DevPreview-2`, `DevPreview-3`, … | Subsequent previews, with a new number for each build |
| `v1.2.3`, `v1.2.3-alpha.1` | Versioned builds and prereleases |

Tag the commit to distribute and push that tag explicitly. For example, for
the second preview, run `git tag DevPreview-2 <commit>` followed by
`git push origin refs/tags/DevPreview-2`. Keep existing tags in place.
The tag selects the source. The Windows version comes from the packaging
files in that commit.

Open the run's **Artifacts** section for the unsigned x64 Windows
installer, the Linux x86-64 `.tar.gz` archive and the symbols of both for
[crash reports](crash-reports.md#symbols). Each job builds the game,
`oe-tool` and the test suite in Release mode with the `check` preset and
runs CTest without game data. Both packages include `oe-online` and its notices.
The workflow selects Go from `online/go.mod` and runs the multiplayer helper tests.
The Linux package keeps the normal Release
warning severity because GCC 13 reports a spurious overflow in the optimized
MPEG frame allocation. Windows also checks silent installation with and without
the editor, both Start menu shortcuts, the GUI subsystem of all four installed
executables and uninstall. The separate viewer's command-line helper keeps its console.
On Linux, extract the archive and run
`./OpenEmery/oe-game` on Ubuntu 24.04 or a compatible system with Vulkan.
The workflow has read-only repository access. Publishing a GitHub Release
and distributing the matching source are separate steps.

Version tags require every test to pass or skip. Developer previews also run
the whole suite. The [seven existing gameplay failures](../.github/preview-failures.txt)
observed on both Windows and Linux appear in the run summary as warnings for
preview tags only. Remove each entry when fixed. Any other failure fails the run.
It blocks the Linux upload, but the Windows installer is uploaded as soon as it is
built, before the tests and the installer check: look at the run before giving it to players.

## Compile

```bash
git clone https://github.com/supopur/OpenEmery.git
```

```bash
cd OpenEmery
```

```bash
cmake --preset release
```

```bash
cmake --build --preset release
```

The programs end up in `build/release/apps/<name>/`.

| Preset | Use it for |
|---|---|
| `release` | Playing and measuring speed |
| `check` | Everyday development: debug, warnings are errors, small build folder |
| `dev` | Stepping through code in a debugger (large build folder) |
| `asan` | Hunting memory bugs (Clang and GCC only) |

A full debug build takes several GB of disk. To build less, name one target
(`--target oe-game`), or configure with `-DOE_BUILD_VIEWER=OFF` to skip the game, viewer, editor
and SDL3, or `-DOE_BUILD_EDITOR=OFF` to skip only the editor.

## Run

| Program | What it is |
|---|---|
| `oe-online` | Optional [internet launcher](../online/README.md). With Go on PATH at configure time, run `cmake --build --preset check --target oe-online` to build it and its viewer together |
| `oe-game` | [Main menu, settings, mods, missions, free play and multiplayer lobbies](game.md) |
| `oe-viewer` | Shows models and maps, runs the game with `--sim` and supports [LAN play](multiplayer.md#lan-play) |
| `oe-editor` | The editor ([editor.md](editor.md)) |
| `oe-tool` | Inspect and check game files |
| `oe-sim` | Simulation benchmarks without a window |
| `oe-sound` | Play and check sounds |

Run `./build/release/apps/oe-game/oe-game` and choose the installed game directory.
It also accepts `OE_GAME_DIR` or a path followed by optional mod folders.
For isolated test preferences, set `OE_PREFS_DIR` to a writable directory. The engine
creates per-program subfolders there without redirecting the OS profile or GPU caches.

On macOS or Linux, this example uses the original game under `reference/game/`
from the repository root.

```bash
./build/release/apps/oe-game/oe-game "$PWD/reference/game/911 - First Responders"
```

For development, the standalone viewer takes the game folder, any mods and the asset to open.

```bash
./build/release/apps/oe-viewer/oe-viewer --sim --audio "/path/to/911 - First Responders" Maps/freeplay.e4m
```

With a mod, where `mod:` means "a file from the mounted folders":

```bash
./build/release/apps/oe-viewer/oe-viewer --sim --audio "/path/to/911 - First Responders" "/path/to/your/mod" mod:Maps/freeplay.e4m
```

The game defaults to **Original** under **Settings → Game → Fire Simulation**.
Choose **Realistic** for the physical model, or use `oe-viewer --sim --realistic-fire`.
The multiplayer host sets the mode for the session. Particle quality is local.
See [fire modes](fire.md#fire-simulation-setting).

`oe-viewer --help` lists every option.

**Controls.** Right drag or WASD pans, the wheel zooms and Q and E turn. Left drag orbits
outside simulation. With `--sim`, middle drag orbits and left drag selects a group.
Hold the pointer in the outer two pixels of the game view to scroll. Corners pan
diagonally and Shift multiplies the speed by four. Use `--edge-scroll off|slow|medium|fast`
to change the default of Medium.
On a touchpad two fingers zoom, and with **Option** (Alt) held they tilt (up: towards the sky) and turn the
camera; Alt + mouse wheel tilts too.
Ctrl or Cmd adds a dragged group or toggles one clicked unit. Shift + click selects visible
peers. A plain click selects one unit or clears on empty ground. Right click gives the
default order, the command bar holds the rest, and 1 to 9 recall unit groups.

### Gameplay shortcuts

The game and `oe-viewer --sim` read the highest-priority `Specs/keys.xml` at session
start. Mods should supply the complete list. A missing or invalid document uses
built-in defaults. OpenEmery adds **WASD** for panning on keys left free. An explicit
mod binding wins. Escape stays available for cancel and the menu. For the original
assignments see [default controls](legacy/behaviour.md#default-controls).

| Base game keys | OpenEmery action |
|---|---|
| WASD or arrows | Pan, or rotate and tilt while holding Ctrl |
| Page Up / Page Down, numpad + / − | Tilt down / up, zoom in / out |
| Home, Enter | Focus the default land entry point, restore the starting camera pitch |
| N / M | Select and focus the next controllable unit / idle unit |
| 1–9, Ctrl or Cmd + 1–9 | Recall or assign a group (the original's panel shows 1–6) |
| B, numpad 0 | Toggle blue lights, order the selection home |
| P, numpad 1–3 | Pause or resume at the previous speed, set 1× / 2× / 4× (host only) |
| F1–F4, Tab | Toggle fire, police, ambulance or technical services, toggle calls |
| Numpad 5 | Ignite under the pointer with the viewer's fire tool |

AUBMP binds F1–F5 to groups 1–5. Viewer shortcuts yield to assigned gameplay keys.
F6 toggles the fire overlay, F7 and F8 control headlights and blinkers, F11 changes
the lighting style and Ctrl+End toggles player markers. UI panels use physical mouse
buttons. Mouse bindings apply to the world after the UI takes its input.

Home, Enter, Ctrl rotation and the order for cycling units are OpenEmery approximations.
The loader recognizes save, load, in-game chat, voice, Kill and the 7–0 callbacks.
Those actions currently only report an unsupported shortcut in the log.

To replay a selection with `--input`, use `down x y`, `move x y`, then `up` on separate
timed lines. Both `down` and `left` accept `ctrl` or `shift` after the coordinates.
See `apps/oe-viewer/input_script.hpp` for the full input vocabulary.

## Running the tests

```bash
cmake --preset check
```

```bash
cmake --build --preset check
```

```bash
ctest --preset check
```

To test only the module you changed (faster):

```bash
cmake --build --preset check --target oe_tests_sim
```

```bash
ctest --preset check -L sim
```

Tests that need game data are skipped unless `OE_GAME_DIR` points at your install:

```bash
OE_GAME_DIR="/path/to/911 - First Responders" ctest --preset check
```

## The `reference/` folder

A place in your checkout for your own copy of the game and mods. Git ignores it, and the
tools only read from it.

```
reference/
  game/911 - First Responders/
  mods/<mod>/
  tools/
```

## Common problems

| Problem | Fix |
|---|---|
| `ninja` or the compiler is not found on Windows | Use the x64 Native Tools Command Prompt |
| SDL3 fails to configure on Linux | A development package is missing; the CMake output names it |
| A dependency download fails | Check the network, delete the build folder, configure again |
| Out of disk or memory while building | Use `check` or `release`, and limit jobs: `cmake --build --preset release -j 4` |
