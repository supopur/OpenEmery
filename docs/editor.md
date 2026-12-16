# oe-editor: how it is built, run and used

The editor of OpenEmery (milestone M8). What it is to become: [editor-plan.md](editor-plan.md)
(decision D-097). This file says what exists.

Status: **phase 0 is done** (0a shell, 0b document core, 0c mod project and asset browser, 0d legacy
map view): a window with dockable panels, a camera, hotkeys, a remembered layout, a crash report,
documents with undo, save and crash recovery, mod projects, a browser of every asset of the game and
the open mod, and **a view of legacy maps** with an Outliner, picking and an Inspector. A map is only
looked at; editing and placing come with phases 1 and 2. The only document that can be changed so far
is a test one (a list of named points, `--test-document`). Run on macOS (Metal) and Windows (Vulkan, MSVC),
2026-12-16. [What was checked where](#what-is-checked-and-what-is-not) lists the gaps.

## Build and run

It is built with the viewer (`OE_BUILD_VIEWER`, needs SDL3); `-DOE_BUILD_EDITOR=OFF` skips it.

```bash
tools/heavy.sh cmake --build --preset dev --target oe-editor
```

```bash
./build/dev/apps/oe-editor/oe-editor --map Maps/freeplay.e4m "reference/game/911 - First Responders" "reference/mods/<mod>"
```

The arguments are `[<game dir> [mod dir...] [<path in vfs>]]`: the game's install or `Data` folder,
mod folders mounted over it (the last one is opened as the mod), and a `.v3o` model or `.e4p`
prototype for the viewport. The game folder is remembered; without arguments the asset browser shows
that game, or nothing on the first start.

| Option | Effect |
|---|---|
| `--size <w>x<h>` | window size (default: as last closed, at first 1600x900) |
| `--config-dir <dir>` | keep layout, preferences and crash log there instead of the user's folder |
| `--frames <n>` | quit after n frames |
| `--hidden` | no window; draws offscreen and remembers nothing unless `--config-dir` is given |
| `--screenshot <png>` | `--hidden`, then save the whole window after the frames (default 5) once the viewport's shadows are complete |
| `--project <dir>` | open this mod project or legacy mod folder |
| `--map <path>` | open this map (`Maps/freeplay.e4m`; `base:` in front means the game's own, not the mod's) |
| `--select <words>` | with `--map`: select the first thing the Outliner's search finds, and frame it |
| `--check-maps` | hidden: open every map of the mod and the game in turn, point at everything on it and report what cannot be picked (with `--map`, only that one); exit status 1 on a failure |
| `--benchmark <seconds>` | with `--map`: turn the camera around the loaded map without vsync, print frame times and quit |
| `--ui-script <file>` | click and type as the file says (`apps/oe-editor/ui_script.hpp`), then quit |
| `--search <text>`, `--kinds <list>`, `--select-asset <path>` | start the asset browser with this search, these kinds (`prototype,model,texture,sound,map`) and this asset selected |
| `--test-document <file>` | open or start a test document (markers), to try editing, undo, save and recovery |
| `--test-edits` | with `--test-document`: make a few edits at the start (adds, a drag, a rename, a delete, one undo) |

Check without watching it: `oe-editor --screenshot out.png <game dir> <mod dir> <model>`. A hidden
run still needs a GPU and a desktop session (the window exists, it is only not shown).

## Window

- **Menu bar:** File (New mod, Open mod, Recent mods, Close mod, Open map, Close map, Save, Quit),
  Edit (Undo and Redo with the step's name, Delete), View (a tick per panel, Layers, Frame selection,
  Frame all, Reset layout), Help (About). The open mod's name and the open document's
  name (with `*` when it has unsaved changes) are in the menu bar and the window title.
- **Panels** dock into each other and into the window's edges; drag a tab to move one.
  - **Viewport:** the scene, drawn by the game's renderer into a texture.
  - **Log:** what the editor loaded and what went wrong (also on stderr).
  - **Outliner** and **Inspector:** what is on the open map (below). Without a map they show the
    test document's markers, where a dragged value is one undo step.
  - **History:** every step, oldest first; "(saved)" marks what is on disk, undone steps are grey,
    a click goes there. The footer shows the steps' memory use and how many are on disk.
  - **Asset browser:** below. It is in front of the Log in the default layout.

Quitting (menu, Ctrl+Q or the window's close button) with unsaved changes asks to save them, drop
them or cancel. A layout saved by phase 0a does not know the History panel: it floats until Reset
layout.

## Maps

**File > Open map** lists every map of the mod (first) and the game; a double-click on a map in the
asset browser or its **Open map** button does the same. A legacy map is read into memory
(`editor::MapDocument`): it has no file of its own, nothing can be changed and nothing is written, so
a read-only legacy mod opens like any other. It is loaded from the open mod's files: opening another
mod loads the same map path again from those (or says it is not there). A map of the game is read as
`base:Maps/...`, so that a mod's file of the same name does not take its place; what the map refers
to is still looked up in the mod first, as the game does.

- **Outliner:** everything on the map in groups: Objects, Houses, Open houses, Vehicles, Persons,
  Streets, Paths, Triggers, Virtual objects, Spawn points, Waiting points, Stopping points, Fire
  objects, Sounds, Liquids, Volumes, Detail polygons, Decals, Entry points, Regions. A thing without
  a name goes by its prototype and map id. **Search** takes words that must all be in the name,
  prototype or `#id`. A click selects (Ctrl-click adds or removes), a double-click frames.
- **Picking:** a click in the viewport selects what is under the pointer, and the Outliner opens its
  group and scrolls to it (a search that would hide it is cleared). Another click at the same place
  selects the next thing under it, so everything can be reached. Lines and points are found first
  (within a few pixels), then meshes and boxes from the front, then areas. An object whose prototype
  has no model is picked at its mark.
- **Inspector**, read only: kind, name, map id, position, heading, size, prototype, category, path,
  animation, commands, a person's health and life, a street's width, a spawn point's choices, groups
  and so on, and a **Frame** button.
- **Layers** (the tick in each Outliner group, or View > Layers) show or hide a kind, and only shown
  things are picked. Placed objects, decals and detail polygons are on at first; lines and marks of
  the rest are off (they are drawn over the picture, without depth). Decals and detail polygons are
  switched together. Water is always drawn: the Liquids tick is for its outlines.

Limits: no box selection, the Outliner groups by kind (not by map group or chunk), and the selection
is shown as a box or outline drawn over everything.

## Viewport camera

| Input | Action |
|---|---|
| Left drag (also with Alt) | orbit around the target |
| Middle drag | pan |
| Wheel | zoom |
| Right drag | look around; meanwhile W A S D fly, Q and E down and up, Shift faster |

The orbit, pan, zoom and framing are `render::OrbitCamera`'s, shared with `oe-viewer`'s model view.

## Hotkeys

The plan's "Modern" preset, one table in `apps/oe-editor/keymap.hpp`. On macOS, Ctrl is Cmd.

| Keys | Action |
|---|---|
| Ctrl+S | save |
| Ctrl+Z | undo |
| Ctrl+Y, Ctrl+Shift+Z | redo |
| Delete | delete the selection |
| F | frame the selection (nothing selected: everything) |
| Shift+F | frame all |
| Ctrl+Shift+R | reset layout: default docking, every panel shown |
| Ctrl+Q | quit |

## Mod projects

A mod is a folder; the editor's `Project` is that folder with its open documents
(`oe::editor::Project`).

- **New mod** asks for an empty or new folder, id, name, version, author and description, and makes
  the folders and `mod.toml` ([formats/native-mod.md](formats/native-mod.md)).
- **Open mod** takes a native mod (it has `mod.toml`) or a **legacy mod folder** such as KH or BFERF
  (it has `e4mod.info` or the usual folders). A legacy mod is **read only**: browsing only, and
  nothing is ever written into it. A mod written by a newer editor is read only too.
- **Recent mods** keeps the last 8.
- Opening another mod asks about unsaved changes first, then replaces the whole workspace (file
  system, index, thumbnails).

The mod is mounted over the base game, as the game mounts it; mods under it (extra arguments) sit
between. A file of the mod hides the base game's file of the same path.

## Asset browser

It lists the prototypes, models, textures, sounds and maps of the game and the mods.

- **Search:** every word must be in the path, any case. Kind ticks and "Mod and base / Mod only /
  Base only" narrow it. KH over the base game is 28,887 assets; a search takes a few milliseconds.
- **Thumbnails** for prototypes, models and textures, made only for what is on screen: textures are
  decoded on a worker thread; models load on worker threads and are drawn by the game's renderer, a
  few per frame. Sounds and maps have none yet.
- **Details** of the selected asset: path, origin, size, **Used by** (prototypes, maps and models that
  refer to it), **Uses**, and references that were not found. A click in a list selects that asset.

The index (`AssetIndex`, `AssetScan`) lists the folders first, so names appear in under a second,
then reads the prototypes, models and maps for their references on several threads. It is cached by
file size and time, so only changed files are read again. KH over the base game (2026-12-16, M-series
Mac, Debug): listed in 0.3 s, references read in about 13 s with a cold index and 1.7 s from the
cache; the cache is 4.2 MB. `oe-tool assets [--missing] <game dir> <mod dir>` reports the same.
Files changed while the mod is open are seen when it is opened again.

Where the caches are:

| What | Native mod | Legacy mod (read only) | Base game alone |
|---|---|---|---|
| `assets.bin`, `thumbnails/*.png` (128 px) | `<mod>/.oe-editor/cache/` | `<user folder>/cache/<hash of the path>/cache/` | `<user folder>/cache/base/` |

A thumbnail's file name is a hash of the asset and of what it uses (two steps: a prototype's model
and the model's textures), so a changed texture gives a new picture. Old files are not removed; the
folder can be deleted at any time.

## Documents, undo and recovery

Every change to a document is an editor command (`oe::editor::Command`, not a simulation command)
run by the document's `CommandStack`:

- Undo and redo are unlimited. A new step after an undo drops the redo steps.
- Steps of one continuous edit (a drag) merge until the widget is released. A transaction makes
  many commands one step.
- Memory for steps is capped (default 1 GB); the steps farthest from the current one go to
  `.oe-editor/undo/<name>.steps` and are read back when needed.
- Undo restores the selection the step had. Dirty means "not what was saved": undoing back to the
  saved step is clean again.

In `.oe-editor/recovery/<name>/`, a folder git ignores. For a document of a project it is the
project's `.oe-editor`, and `<name>` is the document's path in the mod; a lone document
(`--test-document`) has it beside its file:

| File | Content |
|---|---|
| `journal.bin` | the document as last saved, then every change since (including undo and redo); flushed at each change, synced to disk every 30 s |
| `autosave.bin` | the whole document, every 30 s while it changes; used if the journal cannot be replayed |
| `lock` | held while an editor has the document open; a second editor refuses it |
| `journal.broken`, `journal.discarded`, `file-before-recovery` | copies kept when a journal was unreadable or given up, or the file had changed since the journal was written |

After a crash (or a kill) the next start asks to **Recover** (replay the journal, which also brings
back undo and redo) or **Discard**. Saving is atomic (temporary file, sync, rename) and starts a new
journal. A clean document leaves no journal. A `--hidden` run keeps the journal of unsaved changes.

## What is remembered

In the user's preference folder (`SDL_GetPrefPath("OpenEmery", "oe-editor")`: on macOS
`~/Library/Application Support/OpenEmery/oe-editor/`, on Windows `%APPDATA%\OpenEmery\oe-editor\`,
on Linux `~/.local/share/OpenEmery/oe-editor/`):

| File | Content |
|---|---|
| `layout.ini` | Dear ImGui's window positions and docking; written every few seconds and at exit |
| `preferences.ini` | window size, which panels are shown, the game folder and recent mods (`key = value` lines) |
| `cache/` | asset index and thumbnails of the base game and of legacy mods |
| `crash.log` | after a crash: what happened, the last log lines and, on macOS and Linux, the call stack |

A damaged preferences file gives defaults; delete `layout.ini` (or Reset layout) for the default
docking.

## Code

| Path | Content |
|---|---|
| `apps/oe-editor/main.cpp` | arguments, mounting, renderer, main loop |
| `apps/oe-editor/editor_app.{hpp,cpp}` | menu, mod dialogs, dock space, panels, viewport, camera input |
| `apps/oe-editor/map_view.{hpp,cpp}` | what the viewport shows (a model or a map): loading, pick shapes, layers, the lines and marks over the picture |
| `apps/oe-editor/ui_script.{hpp,cpp}` | `--ui-script`; `tools/editor_ui_test.py` uses it |
| `apps/oe-editor/workspace.{hpp,cpp}` | what is open: file system, project, index, thumbnails |
| `apps/oe-editor/asset_browser.{hpp,cpp}` | the asset browser panel |
| `apps/oe-editor/thumbnails.{hpp,cpp}` | loading, drawing and keeping thumbnails |
| `apps/oe-editor/keymap.hpp` | the hotkey table |
| `apps/oe-editor/crash_log.{hpp,cpp}` | the crash report |
| `src/editor/` (`oe::editor`) | logic without SDL, GPU or ImGui, unit-tested (`tests/editor/`): see below |
| `src/assets/` (`oe::assets`) | loading models, prototypes and textures and uploading them; shared with the viewer |
| `apps/oe-viewer/` (CMake target `oe_view`) | the `Scene`, shared with the viewer |
| `src/codec/src/legacy/asset_refs.cpp` | what a legacy file refers to, and `e4mod.info` |
| `src/codec/src/native/toml.cpp` | TOML read (toml++) and the canonical writer |

In `src/editor` (headers in `include/oe/editor/`):

| Header | Content |
|---|---|
| `document.hpp` | `Document`, `Command`, `CommandRegistry` (reads commands back from a journal or the spill file) |
| `command_stack.hpp` | `CommandStack`: undo, redo, merging, transactions, memory cap, dirty parts |
| `selection.hpp` | `ElementId` (64 bit, 13 base32 characters) and `Selection` |
| `open_document.hpp` | `OpenDocument`: one document with its file, history, save and recovery |
| `journal.hpp`, `file_io.hpp`, `serialize.hpp` | the journal, atomic writes and the lock, byte writing |
| `test_document.hpp` | the test document and its commands: the example for a new document type |
| `preferences.hpp` | the preferences file |
| `project.hpp` | `Project`: a mod folder, `mod.toml`, its documents |
| `map_document.hpp` | `MapDocument`: a map's elements, groups, search and properties |
| `pick.hpp` | `PickShapes`: what is under the pointer |
| `asset_index.hpp` | `AssetIndex` (search, where used, cache) and `AssetScan` (on a thread) |
| `thumbnail_cache.hpp` | thumbnail files and their names |

A new document type derives `Document`; each command derives `CommandOf<ItsDocument>`, stores only
old and new values, writes itself and is registered in `commands()`.

## What is checked and what is not

| What | How |
|---|---|
| Logic (`src/editor`) | unit tests (`ctest --preset dev -R editor`) on macOS and Windows; under AddressSanitizer and UndefinedBehaviorSanitizer on macOS, with seeded damaged TOML, asset caches, mod descriptions and maps |
| Every map opens and everything on it can be picked | `oe-editor --check-maps <game> [mod]`: base (26), BFERF (4) and KH (3) maps, 2026-12-16, Windows (Release) and macOS (Debug): all opened, nothing unpickable |
| Mod dialogs, recent mods, recovery, "Save changes?", opening and picking on a map | `tools/heavy.sh python3 -I tools/editor_ui_test.py build/dev/apps/oe-editor/oe-editor "<game dir>"`, on Windows and macOS |
| Frame time (target: at most 10 ms) | KH `freeplay` turning, Release, `--benchmark 20`. Windows, GTX 1070, 1920x1080 window: mean 2.2 ms, 99th percentile 2.6 ms. macOS, M4, 2560x1440 pixels: mean 8.3 ms, 99th percentile 9.5 ms (looks held at 120 Hz by the system) |

Not checked: the **system's folder dialog** ("Browse...": the script gives it its answer), Linux, and
the Windows editor with a person at it.

`toml++` 3.4 runs into its own asserts and "unreachable" branches on some bad input (an abort in a
debug build, undefined behaviour in a release one). `codec/native/toml.cpp` turns its asserts off
(its parser then reports the error) and refuses non-ASCII outside strings and comments, which valid
TOML never has, before the parser sees it.

Rules (from the plan): panels only call `oe::editor`; `oe::editor` never includes ImGui or SDL;
only `src/drivers` includes SDL, so the editor reads input through Dear ImGui and draws the scene
with `Renderer::draw_to_view`, which returns the picture as an `ImTextureID`.
