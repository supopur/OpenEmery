# oe-editor: how it is built, run and used

The editor of OpenEmery (milestone M8). What it is to become: [editor-plan.md](editor-plan.md)
(decision D-097). This file says what exists.

Status: **phase 0a, the shell**: a window with dockable panels, a 3D viewport showing one model,
a camera, hotkeys, a remembered layout and a crash report. Nothing can be edited or saved yet.
Built and run on macOS (Metal, 2026-12-16). **Not built yet on Windows or Linux**; the shaders and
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

Check without watching it: `oe-editor --screenshot out.png <game dir> <mod dir> <model>`. A hidden
run still needs a GPU and a desktop session (the window exists, it is only not shown).

## Window

- **Menu bar:** File (Quit), View (a tick per panel, Frame all, Reset layout), Help (About).
- **Panels** dock into each other and into the window's edges; drag a tab to move one.
  - **Viewport:** the scene, drawn by the game's renderer into a texture.
  - **Log:** what the editor loaded and what went wrong (also on stderr).
  - **Outliner, Inspector, Asset browser:** placeholders until phases 0b to 0d.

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
| F | frame the selection (nothing can be selected yet: the model) |
| Shift+F | frame all |
| Ctrl+Shift+R | reset layout: default docking, every panel shown |
| Ctrl+Q | quit |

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
| `src/editor/` (`oe::editor`) | logic without SDL, GPU or ImGui, unit-tested: preferences now; documents, commands and undo from phase 0b |
| `apps/oe-viewer/` (CMake target `oe_view`) | asset loading and `Scene`, shared with the viewer until phase 0c gives assets a module of their own |

Rules (from the plan): panels only call `oe::editor`; `oe::editor` never includes ImGui or SDL;
only `src/drivers` includes SDL, so the editor reads input through Dear ImGui and draws the scene
with `Renderer::draw_to_view`, which returns the picture as an `ImTextureID`.
