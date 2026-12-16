# oe-editor: how it is built, run and used

The editor of OpenEmery (milestone M8). What it is to become: [editor-plan.md](editor-plan.md)
(decision D-097). This file says what exists.

Status: **phases 0a (shell) and 0b (document core)**: a window with dockable panels, a 3D viewport
showing one model, a camera, hotkeys, a remembered layout, a crash report, and documents with undo,
save and crash recovery. The only document so far is a test one (a list of named points,
`--test-document`); maps come in phase 0d. Built and run on macOS (Metal, 2026-12-16). **Not built yet on Windows or Linux**; the shaders and
the renderer are the viewer's, and what is new and platform-specific is the display scaling and the
crash report.

## Build and run

It is built with the viewer (`OE_BUILD_VIEWER`, needs SDL3); `-DOE_BUILD_EDITOR=OFF` skips it.

```bash
tools/heavy.sh cmake --build --preset dev --target oe-editor
```

```bash
./build/dev/apps/oe-editor/oe-editor "reference/game/911 - First Responders" "reference/mods/<mod>" "mod:Models/Vehicles/<...>.v3o"
```

The arguments are `[<game dir> [mod dir...] [<path in vfs>]]`: the game's install or `Data` folder,
mod folders mounted over it, and a `.v3o` model or `.e4p` prototype for the viewport. Without
arguments the editor opens empty.

| Option | Effect |
|---|---|
| `--size <w>x<h>` | window size (default: as last closed, at first 1600x900) |
| `--config-dir <dir>` | keep layout, preferences and crash log there instead of the user's folder |
| `--frames <n>` | quit after n frames |
| `--hidden` | no window; draws offscreen and remembers nothing unless `--config-dir` is given |
| `--screenshot <png>` | `--hidden`, then save the whole window after the frames (default 5) once the viewport's shadows are complete |
| `--test-document <file>` | open or start a test document (markers), to try editing, undo, save and recovery |
| `--test-edits` | with `--test-document`: make a few edits at the start (adds, a drag, a rename, a delete, one undo) |

Check without watching it: `oe-editor --screenshot out.png <game dir> <mod dir> <model>`. A hidden
run still needs a GPU and a desktop session (the window exists, it is only not shown).

## Window

- **Menu bar:** File (Save, Quit), Edit (Undo and Redo with the step's name, Delete), View (a tick
  per panel, Frame all, Reset layout), Help (About). The open document's name, with `*` when it has
  unsaved changes, is in the menu bar and the window title.
- **Panels** dock into each other and into the window's edges; drag a tab to move one.
  - **Viewport:** the scene, drawn by the game's renderer into a texture.
  - **Log:** what the editor loaded and what went wrong (also on stderr).
  - **Outliner:** the document's elements. **Inspector:** the selected element's fields. A dragged
    value is one undo step. Both show test markers only so far.
  - **History:** every step, oldest first; "(saved)" marks what is on disk, undone steps are grey,
    a click goes there. The footer shows the steps' memory use and how many are on disk.
  - **Asset browser:** placeholder until phase 0c.

Quitting (menu, Ctrl+Q or the window's close button) with unsaved changes asks to save them, drop
them or cancel. A layout saved by phase 0a does not know the History panel: it floats until Reset
layout.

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
| F | frame the selection (elements have no place in the viewport yet: the model) |
| Shift+F | frame all |
| Ctrl+Shift+R | reset layout: default docking, every panel shown |
| Ctrl+Q | quit |

## Documents, undo and recovery

Every change to a document is an editor command (`oe::editor::Command`, not a simulation command)
run by the document's `CommandStack`:

- Undo and redo are unlimited. A new step after an undo drops the redo steps.
- Steps of one continuous edit (a drag) merge until the widget is released. A transaction makes
  many commands one step.
- Memory for steps is capped (default 1 GB); the steps farthest from the current one go to
  `.oe-editor/undo/<file name>.steps` and are read back when needed.
- Undo restores the selection the step had. Dirty means "not what was saved": undoing back to the
  saved step is clean again.

Beside the document, in `.oe-editor/recovery/<file name>/` (the folder is for git to ignore):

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
| `preferences.ini` | window size and which panels are shown (`key = value` lines) |
| `crash.log` | after a crash: what happened, the last log lines and, on macOS and Linux, the call stack |

A damaged preferences file gives defaults; delete `layout.ini` (or Reset layout) for the default
docking.

## Code

| Path | Content |
|---|---|
| `apps/oe-editor/main.cpp` | arguments, mounting, renderer, main loop |
| `apps/oe-editor/editor_app.{hpp,cpp}` | menu, dock space, panels, viewport, camera input |
| `apps/oe-editor/keymap.hpp` | the hotkey table |
| `apps/oe-editor/crash_log.{hpp,cpp}` | the crash report |
| `src/editor/` (`oe::editor`) | logic without SDL, GPU or ImGui, unit-tested (`tests/editor/`): see below |
| `apps/oe-viewer/` (CMake target `oe_view`) | asset loading and `Scene`, shared with the viewer until phase 0c gives assets a module of their own |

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

A new document type derives `Document`; each command derives `CommandOf<ItsDocument>`, stores only
old and new values, writes itself and is registered in `commands()`.

Rules (from the plan): panels only call `oe::editor`; `oe::editor` never includes ImGui or SDL;
only `src/drivers` includes SDL, so the editor reads input through Dear ImGui and draws the scene
with `Renderer::draw_to_view`, which returns the picture as an `ImTextureID`.
