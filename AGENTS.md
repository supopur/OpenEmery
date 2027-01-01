# OpenEmery — instructions for AI agents

OpenEmery is an open-source, cross-platform reimplementation of the engine of
**Emergency 4** (sold in the US as **911: First Responders**), in the spirit of
OpenTTD and OpenMW. Players supply their own copy of the original game; we ship
only our engine, tools and docs.

Contributors often work with AI agents. These docs are the shared memory of the project: **keep them correct and up to date
as part of every change.** If you learn something about a format or the original
engine, write it down in `docs/` in the same change.

## Goals, in priority order

1. Existing mods work unchanged (maps, prototypes, models and C++ `.script` files).
   Target mods are listed in [docs/compatibility.md](docs/compatibility.md).
2. Runs natively on Windows, Linux and macOS, 64-bit.
3. Fast and stable: multithreaded, modern GPU API, never crashes on bad mod data
   ([docs/performance.md](docs/performance.md)).
4. Multiplayer beyond the original 4 players, with flexible unit control rules.
5. A modding API that is a superset of the original one and easier to use.
6. An in-engine editor that is far better than the original `Em4.exe -editor`.

Among engine qualities, **performance and stability come first**, then **visuals
and sound** (re-imagined lighting, better shadows and audio,
[docs/presentation.md](docs/presentation.md)), which must not cost much
performance. The visual target is later, but build now so it needs no rewrite.

Explicit non-goals: loading original save games, and network play against the
original game.

## Hard rules

- **Never commit original game data or mod files.** All of it lives in the
  gitignored `reference/` folder:
  - `reference/game/911 - First Responders/` — the original game install
  - `reference/mods/<mod>/` — test mods (see docs/compatibility.md)
  - `reference/tools/` — third-party community tools (e.g. `blender/io_scene_e4p.zip`)

  Treat `reference/` as read-only: research tools read it and write their output
  elsewhere. Tests that need game data find it through the `OE_GAME_DIR`
  environment variable and skip when it is missing.
- **Clean-room reimplementation, not a decompilation.** Never decompile or paste
  decompiled or disassembled code from `Em4.exe` or the Vision engine. We assume
  and infer function behavior from observed gameplay, file formats, logs, and
  public community SDK declarations; describing behavior in our own words is fine
  and expected. Implement from those descriptions.
- **UTF-8 everywhere inside the engine.** UTF-16, code pages and other legacy
  encodings exist only inside legacy codecs. See [docs/architecture.md](docs/architecture.md).
- **Legacy formats are an edge concern.** Code outside `codec/legacy/` must
  never know that `.v3o`, `.e4p`, `.e4m` or UTF-16 XML exist. It works on the
  format-independent model types.
- **All game state changes go through commands** (see architecture). UI,
  scripts, network, replays and AI all speak the same protocol.
- **The game is a client of a server, also in single-player** (D-093). Client code never
  touches the `Simulation`; follow [docs/multiplayer.md](docs/multiplayer.md)
  "Writing multiplayer-ready code".

## Where things are

| Path | Content |
|---|---|
| [README.md](README.md), [CONTRIBUTING.md](CONTRIBUTING.md) | For people: what the project is, progress, quick start, how to contribute. The progress card `docs/assets/progress.svg` is hand-made: update it when a milestone's status changes |
| [docs/building.md](docs/building.md) | For people: dev environment, compiling, running, testing |
| [docs/architecture.md](docs/architecture.md) | Layers, model/codec/driver split, threading, multiplayer |
| [docs/performance.md](docs/performance.md) | Performance targets, measurement and stability rules |
| [docs/presentation.md](docs/presentation.md) | Graphics and sound: what is built now, the later visual target |
| [docs/game.md](docs/game.md) | `oe-game` for players: menus, mods, free play, campaign, multiplayer |
| [docs/script-roadmap.md](docs/script-roadmap.md), [docs/script-extensions-plan.md](docs/script-extensions-plan.md) | Legacy script API progress and stages; plan of the extensions for modders |
| [docs/campaign.md](docs/campaign.md) | Campaign checks and what they prove; details in [campaign actions](docs/campaign-actions.md), [water rescues](docs/campaign-water.md), [rescue checks](docs/mission-rescue-checks.md), [police missions](docs/mission-police.md), [mission parameters](docs/mission-parameters.md), [mission 02](docs/mission02.md), [mission 04](docs/mission04.md) |
| [docs/boat-launch.md](docs/boat-launch.md), [docs/boat-navigation.md](docs/boat-navigation.md) | Rescue boats and navigation on water |
| [docs/assumption-notes.md](docs/assumption-notes.md) | Implementation notes on uncertain behaviour |
| [docs/multiplayer-plan.md](docs/multiplayer-plan.md) | M7 multiplayer design and rollout |
| [docs/fire.md](docs/fire.md) | Fire: compatibility goal, inputs, and which session owns which part |
| [docs/fire-research.md](docs/fire-research.md) | Real-world fire research with sources, the fire model, balance values and calibration targets |
| [docs/fire-visual-plan.md](docs/fire-visual-plan.md) | How burning buildings and vehicles should look (reference photos) and what of it is built |
| [docs/graphics-plan.md](docs/graphics-plan.md) | Graphics plan (2026-12-17): MSAA + SMAA without TAA, weather (rain, storm, snow overlay, OEWeather), lit windows at night, SSR, probe bounce light, quality tiers and per-effect settings; stages for sessions |
| [docs/materials-plan.md](docs/materials-plan.md) | Materials plan (2026-12-31): PBR materials made in the editor; what is built and what differs is at its end (D-198) |
| [docs/studio-plan.md](docs/studio-plan.md) | Photo mode, replays, Studio (keyframed clips) and video export (D-200): decisions, how it is built, what is missing |
| [docs/crash-reports.md](docs/crash-reports.md) | Crash reports and the window after a crash (`oe-bugsquasher`, D-190): how it works, files, symbols, `OE_CRASH_TEST`, limits |
| [docs/shadows.md](docs/shadows.md) | Sun shadows: run-time static cache plus dynamic layer (D-016) |
| [docs/debug-hud.md](docs/debug-hud.md) | Debug HUD (Dear ImGui, F12 in oe-viewer): architecture, panel rules, which panels exist (D-086) |
| [docs/sim.md](docs/sim.md) | Simulation: world, commands, ticks, road graph and walk grid, costs, navmesh plan |
| [docs/multiplayer.md](docs/multiplayer.md) | Integrated server and client, protocol, what is replicated, players and control; **rules for code that changes or shows game state** (D-093) |
| [docs/editor.md](docs/editor.md) | `oe-editor` as built: build and run, options, maps, panels, camera, hotkeys, remembered files, code, what is checked how |
| [docs/editor-plan.md](docs/editor-plan.md) | The editor (`oe-editor`, M8): decisions, document model, native text format and bake, glTF, terrain and streaming, UI, phases, targets (D-097) |
| [docs/decisions.md](docs/decisions.md) | Decision log: what was decided, why, and what was rejected |
| [docs/roadmap.md](docs/roadmap.md) | Milestones and current status |
| [docs/compatibility.md](docs/compatibility.md) | Game versions, target mods, compatibility rules |
| [docs/kh-plan.md](docs/kh-plan.md) | KH (Kralovske Hradiste) as the bleeding-edge mod: subsystems, bugs, speed, step-by-step migration onto the `OE*` script APIs, shared code, process; BFERF stays unchanged |
| [docs/core-bundle-plan.md](docs/core-bundle-plan.md) | OpenEmery Core: plan for a separate, CC0 clean-room script bundle (own repo) that mods copy instead of the VCmd/FOX/BFE frameworks: modules, phases, clean-room process, licence |
| [docs/legacy/engine.md](docs/legacy/engine.md) | Facts about the original engine (Vision 4.7, CINT, filesystem, script dialect) |
| [docs/legacy/editor-manual.md](docs/legacy/editor-manual.md) | Facts from the official editor manual: material fields, person traits, paths, spawns, waiting/stopping points, map properties, mission conditions |
| [docs/legacy/vehicle-lights.md](docs/legacy/vehicle-lights.md) | Lights of vehicles, lamps, houses and objects: coronas, lit polygons, radiation, types, night, flash curve, reflective materials; reference vehicles and open questions. Design: presentation.md "Lights" (D-083) |
| [docs/legacy/light-survey.md](docs/legacy/light-survey.md) | Generated (`tools/light_survey.py`): light counts and field values, lights placed on maps and reflective textures of base, BFERF and KH |
| [docs/legacy/animations.md](docs/legacy/animations.md) | Person clips (adult_anim.vmo), which one fits what, equipment in the right hand; what the viewer plays |
| [docs/assumptions.md](docs/assumptions.md) | Behaviour assumptions, partial script calls, source notes and comparisons to run on the original |
| [docs/legacy/behaviour.md](docs/legacy/behaviour.md) | How the original plays (selection, orders, casualties, traffic, camera): facts from play observation; what is script-driven |
| [docs/legacy/ui.md](docs/legacy/ui.md) | The original's interface and free-play flow from recordings: screen layout (stretched 1024 × 768), every HUD panel, purchase panel and buy dialog, supervisor window, menus; screenshots in `reference/screenshots/` |
| [docs/legacy/scripts.md](docs/legacy/scripts.md) | What every base game and BFERF `.script` does ([base](docs/legacy/scripts-base.md), [BFERF](docs/legacy/scripts-bferf.md)), how the engine calls commands and missions (CheckPossible, CheckTarget, PushActions, default actions), what OpenEmery needs, engine functions to implement first |
| [docs/legacy/script-api.md](docs/legacy/script-api.md) | Generated: the full legacy script API (every class, namespace, function, enum) with per-mod usage counts |
| [docs/legacy/script-api-usage.md](docs/legacy/script-api-usage.md) | Generated: every name the scripts use, ranked (raw survey) |
| `api/legacy/em4-script-api.json` | Machine-readable model of the legacy script API (source of truth for future binding code generation) |
| `api/legacy/script-api-usage.json` | Machine-readable usage counts per corpus |
| `api/legacy/em4-enum-values.json` | Enumerator values read from Em4.exe where the SDK model is wrong (bit flags); applied by the generators |
| `api/openemery/*.json` | OpenEmery extensions to the script API, merged by `tools/gen_legacy_bindings.py`: `fire.json` (`namespace OEFire`), `police.json` (`namespace OEPolice`, docs/sim.md "Pursuits", "Violence" and "Arrests and fights") and `police_npc.json` (its crowds, rioters and active shooters, docs/sim.md "Gangsters and crowds"), `data.json` (`namespace OEData`, docs/sim.md "Script data"), `query.json` (`namespace OEQuery`, docs/sim.md "Spatial queries"), `tags.json` (`namespace OETags`, docs/sim.md "Tags"), `timers.json` (`namespace OETimer`, docs/sim.md "Timers"), `event.json` (`namespace OEEvent`, docs/sim.md "Events"), `lights.json` (`namespace OELights`, docs/modding/vehicle-lights.md), `camera.json` (`namespace OECamera`, docs/sim.md "Script camera and sound"), `ui.json` (`namespace OEUI`, docs/sim.md "Script interface"), `config.json` (`namespace OEConfig`, docs/sim.md "Mod settings"), `callout.json` (`namespace OECallout`, docs/sim.md "Callouts"), `weather.json` (`namespace OEWeather`, docs/sim.md "Weather"), `look.json` (`namespace OELook`, docs/sim.md "Script looks"), `core.json` (`namespace OE`, docs/modding/openemery-api.md "OE"), `rules.json` (`namespace OERules`, docs/modding/rules.md), `players.json` (`namespace OEPlayers`, docs/sim.md "Damage events and players"), `traffic.json` (`namespace OETraffic`, docs/sim.md "Closures and signals"), `map.json` (`namespace OEMap`, docs/sim.md "Things made at run time"), `effect.json` (`namespace OEEffect`, docs/sim.md "Script effects"), `hose.json` (`namespace OEHose`, docs/sim.md "Hose shape, pressure and collisions"), `action.json` (`namespace OEAction`, docs/sim.md "Actions of mods"), `input.json` (`namespace OEInput`, docs/sim.md "Script interface"), `economy.json` and `profile.json` (`namespace OEEconomy`, `OEProfile`, docs/sim.md "Economy and profile"), `hook.json` (`namespace OEHook`, docs/sim.md "Hooks"), `scene.json` (`namespace OEScene`, docs/modding/extraction.md), `unit.json` (`namespace OEUnit`, docs/modding/openemery-api.md), `vehicle.json` (`namespace OEVehicle`, docs/sim.md "Vehicle handling"), `physics.json` (`namespace OEPhysics`, docs/sim.md "Vehicle bodies"), `damage.json` and `trapped.json` (`namespace OEDamage`, `OETrapped`, docs/sim.md "Vehicle damage"). The engine decides nothing about crashes, injuries or rescue: mods do, from their scripts. A mod's startup scripts are `Scripts/OpenEmery/*.script`, run on every map (docs/modding/openemery-api.md "Startup scripts"). What modders read: [docs/modding/openemery-api.md](docs/modding/openemery-api.md) |

To regenerate the API files after adding mods or SDK sources:
```
python3 -I tools/sdk_extract.py api/legacy/em4-script-api.json <sdk_html_dir> <em4-vscode/sdk dir>
python3 -I tools/exe_enum_values.py "<game dir>"   # enumerator values from Em4.exe -> api/legacy/em4-enum-values.json
python3 -I tools/script_api_survey.py --out docs/legacy/script-api-usage.md --json api/legacy/script-api-usage.json NAME=DIR ...
python3 -I tools/gen_api_doc.py api/legacy/em4-script-api.json api/legacy/script-api-usage.json docs/legacy/script-api.md
```
The light survey is regenerated with
`python3 -I tools/light_survey.py --out docs/legacy/light-survey.md "Base game=<game>/Data" BFERF=<mod dir> KH=<mod dir>`.
The SDK sources are fetched fresh (they are not stored in the repo); see docs/legacy/engine.md for URLs.
After changing the API model, the extras (`api/legacy/em4-script-api-extra.json`) or
`src/script/legacy_api_implemented.txt`, regenerate the bindings and commit the output:
`python3 -I tools/gen_legacy_bindings.py`. Check scripts with
`oe-tool scripts <game dir> [mod dir...]` (`OE_SCRIPTS_VERBOSE=1` lists every call,
`OE_SCRIPTS_FILTER=<text>` keeps only matching script paths). Survey which API functions each
script calls (stubs marked), which prototypes list each command and which maps assign commands:
`python3 -I tools/script_survey.py calls|commands|callbacks|stubs <game Data dir> [mod dir]`,
`python3 -I tools/script_survey.py mapcmds <map.e4m>...`.
Rename script commands across a mod (the only research tool that writes into a mod; run it only on
a mod whose edits are allowed, such as KH, never on the base game or BFERF):
`python3 -I tools/rename_commands.py <mod dir> --map old=new[,old=new] [--dry-run] [--scripts] [--strings]`.
It always renames the `<commands>` lists of prototypes (binary and XML) and the commands assigned
in maps; `--scripts` adds the command-name literals of script calls, `--strings` the `_ac_<n>` /
`_rc_<n>` lists and `command.xml` button labels. It lists what it left alone, backs up every
changed file outside the mod and writes nothing if any file cannot be parsed. Script objects are
not renamed. `--drop name[,name]` removes a command whose script no longer exists from the maps'
command lists (prototypes holding it make the run refuse; scripts and strings only list its uses).
Self-test: `python3 -I tests/tools/test_rename_commands.py`.
| [docs/formats/](docs/formats/README.md) | One file per original file format, and our own mod shader pack ([oes.md](docs/formats/oes.md)) |
| [docs/modding/graphics.md](docs/modding/graphics.md), [docs/modding/materials.md](docs/modding/materials.md) | What modders can change about the picture: their own shaders (D-155) and material maps |
| [docs/modding/rules.md](docs/modding/rules.md) | Every simulation rule a mod can change (`OpenEmery/rules.toml`, `OERules`), with default, unit and range; table in `src/sim/src/rules.cpp` |
| [docs/modding/extraction.md](docs/modding/extraction.md) | Joint scenes on vehicles (`OpenEmery/scenes.toml`, `OEScene`): every key, limits |
| [docs/modding/look.md](docs/modding/look.md) | Light, colour and sky per mod and map (`look.toml`): format, every setting, sky pictures, live editing |
| [docs/modding/mod-analysis.md](docs/modding/mod-analysis.md) | A task to hand to a mod developer's own AI agent: analyse a legacy mod and list, without verdicts, what the native `OE*` API could improve, plus a second file with suggestions for OpenEmery's maintainer. Standalone, for people without this repository: sections 9 and 10 are dated copies of `api/openemery/` and the modding docs, so update them when the API changes |
| [docs/modding/packaging.md](docs/modding/packaging.md) | Baking a mod into a `.oemod`, exporting it without unused files, the report and the keep list |
| `examples/` | Small example mods (CC0 or our own content only) |
| [docs/modding/roads.md](docs/modding/roads.md) | Roads drawn in the editor: names of their textures (plain colours until a mod supplies them), of lamps and parking areas |
| [docs/modding/interface.md](docs/modding/interface.md) | What a mod can change about the new in-game interface: parts, colours, picture files, liveries |
| [docs/modding/html-ui.md](docs/modding/html-ui.md) | HTML, CSS and JavaScript interfaces of mods (`OEUI::Document`), example `examples/dispatch` |
| [docs/modding/ground-texture.md](docs/modding/ground-texture.md) | A sharper map floor: `oe-tool floor-import`, the native floor folder beside a legacy `.eft` (D-127) |
| `tools/` | Research scripts (Python) used to study formats |
| `src/<module>/` | Engine libraries: `include/oe/<module>/*.hpp` public API, `src/*.cpp` implementation |
| `src/model/` | Format-free data types (`PropertyTree`, `fire_data.hpp`, `unit.hpp`: doors, seats, vehicle type; `person.hpp`: person prototype and map traits) |
| `src/codec/legacy/` | Emergency 4 formats ⇄ model. The only code that knows legacy formats |
| `src/codec/image/` | Common image formats (DDS, PNG, JPEG, TGA, BMP) ⇄ model |
| `src/codec/gltf/` | glTF 2.0 / GLB models ⇄ `model::Mesh` (cgltf wrapped, D-118) |
| `src/codec/video/` | MPEG-1 videos (`.mpg`): pictures through pl_mpeg, sound through minimp3, `MpegPlayer` decodes ahead on a worker (D-137, [docs/formats/mpeg.md](docs/formats/mpeg.md)) |
| `src/codec/native/` | Our own text formats: TOML read and the canonical writer (D-097), light sidecars, mods' `oeconfig.toml`, native maps ([docs/formats/native-map.md](docs/formats/native-map.md)) |
| `src/assets/` | `AssetLoader` and `GpuAssets`: models, prototypes and textures from the VFS to the GPU; used by the viewer and the editor |
| `src/crash/` | `oe::crash`: the session record, catching crashes per platform, the report and hiding personal data. `crash::context` and `crash::note` say what the program is doing |
| `src/audio/` | Sound without a device: the mixer (voices, priorities, positional sound, Doppler, streaming), `SoundLibrary`, map ambience areas (D-020), fire sounds (D-075), combat sounds (shots, impacts, fists) |
| `src/codec/audio/` | WAV and Ogg Vorbis ⇄ `model::SoundClip` / `SoundStream` (not legacy formats) |
| `src/render/` | Rendering without a GPU: meshes for drawing, instance set and culling, animation and skinning, terrain, cameras, lights, fire particles (D-071), combat effects (blood, bullet holes, muzzle flashes; docs/presentation.md "Combat") |
| `src/materials/` | Editor materials without a GPU (`oe::materials`, D-198): pictures to the three compressed textures the renderer draws, zip and folder import, the ball of the asset browser |
| `src/ui/` | Interface without a GPU (D-078): `Panel` lays out, draws and picks a legacy dialog; `Hud` is the in-game HUD (navigator, info bar, minimap, messages, vehicle list) fed by `HudData`, answering with `HudEvents`; `HudPage`, `HudMinimap`, `HudMessagesPage` and `HudBuyPage` feed the new interface, an HTML page (D-194, D-195, `--new-hud`; icons: `tools/hud_icons.py`); `oe::ui::modern::Kit` draws `oe-game`'s menus and loading screen (D-186, `--legacy-ui` brings the original's back; icons: `tools/ui_icons.py`); `SupervisorWindow` the supervisor window and its clip queue |
| `src/webui/` | HTML pages of mods without a GPU (`oe::webui`, D-188): `PageHost` lays pages out (RmlUi), runs their JavaScript (QuickJS, `PageScript`) and draws into a `UiDrawList`. The only code that includes RmlUi or QuickJS; `rmlui/` is our CSS grid, compiled into RmlUi (D-193; `cmake/PatchRmlUi.cmake`); the viewer's side is `apps/oe-viewer/page_view.cpp` |
| `src/editor/` | The editor's logic without SDL, GPU or ImGui (`oe::editor`); the interface is `apps/oe-editor` (docs/editor.md) |
| `src/studio/` | Films of recordings without a GPU (`oe::studio`, D-200): project, keyframes and curves, evaluation, cinematic camera, undo, `.oefilm` files; its interface is `apps/oe-viewer/studio_*.cpp` |
| `src/roads/` | Roads drawn in the editor, without an interface (`oe::roads`, D-173): geometry, presets, edits, surfaces, traffic preview, and `expand`, which makes the game's streets, paths and rules from them |
| `src/sim/` | Simulation without GPU: world, commands, navigation, spatial index and queries, fixed tick (docs/sim.md) |
| `src/net/` | Messages, replication, transport and `GameClient` (docs/multiplayer.md) |
| `src/server/` | `GameServer`: loads the game, owns the simulation and scripts, ticks on its own thread. Single-player runs it inside the game (D-093) |
| `src/drivers/` | Platform backends; the only code that includes SDL. Shaders in `src/drivers/shaders` (all lighting in `lighting.glsl`), compiled by `tools/compile_shaders.py`. **A uniform block is at most 4096 bytes** (docs/presentation.md "Uniform blocks") |
| `src/script/` | Legacy script host (`LegacyScriptHost::set_simulation(sim::Simulation*)`): CINT, script preprocessing, the legacy API + `OEFire`, command scripts by name without case and their settings (`find_command`, `legacy_commands.hpp`). `generated/` is written by `tools/gen_legacy_bindings.py` (do not edit); real API implementations in `src/api/`, listed in `legacy_api_implemented.txt`. `vm_*`: our own engine that runs most script functions (D-197, docs/performance.md "Script engine"); `script_syntax.*` reads scripts for it and for `native_*`, which makes machine code of them (D-196, off by default, needs Clang). After changing any of these compare the fingerprints of `oe-tool script-bench` with and without `--engine` (or `--native`) |
| `third_party/cint/` | CINT 5.18, vendored and patched; its README lists every change. Only `src/script` includes it. **Changing CINT is welcome**: when it is the problem (speed, a bug, a dialect gap), fix it there instead of working around it, and add the change to its README |
| `data/engine/` | The engine's own CC0 data (thunder recordings, ...), looked up after the game's and mods' files so a mod can replace them (D-123, [data/engine/README.md](data/engine/README.md)) |
| `apps/` | Executables (`oe-tool`, `oe-viewer`, `oe-editor`, `oe-sound`, `oe-sim`, `oe-bugsquasher`, `oe-setup`, `oe-studio` now; `openemery`, `oe-server` later). `apps/soft_app` is the library of the two small windows without a GPU: `oe-bugsquasher` and the Windows installer `oe-setup` (docs/building.md "Windows installer", D-192) |
| `tests/` | Unit tests (doctest), one folder per module |
| `spikes/` | Throwaway experiments that settled a decision; not part of the build |

## Conventions

### Build and test

```bash
cmake --preset check && cmake --build --preset check && ctest --preset check   # everything
OE_GAME_DIR="$PWD/reference/game/911 - First Responders" ctest --preset check   # include game-data tests
./build/check/apps/oe-tool/oe-tool corpus "reference/game/911 - First Responders/Data" reference/mods/*
```

**Use the `check` preset.** It is `dev` (Debug, warnings are errors) with minimal debug info
(`OE_DEBUG_INFO=lines`), in `build/check`: a much smaller folder
([docs/performance.md](docs/performance.md) "Build and test time"). Use `dev` (`build/dev`) only
to step through code in a debugger. The other commands in this file say `build/dev`; with
`check` the same programs are in `build/check`.

**Build and test economy: builds and tests are expensive, run as few as the change needs.**
A full debug build with all tests takes many GB and minutes.
- **Docs-only or script-data-only change:** no build, no tests.
- **Small code change:** build only the test program of the module you touched and run only
  its tests. No full suite for a few lines:
  ```bash
  cmake --preset check                                    # once per build folder
  cmake --build --preset check --target oe_tests_sim      # src/sim and the sim tests
  ctest --preset check -L sim                             # only the sim tests
  ```
  Each folder `tests/<module>/` is a program `oe_tests_<module>` and a CTest label `<module>`:
  `core`, `crash`, `vfs`, `model`, `codec`, `image`, `materials`, `render`, `audio`, `script`, `sim`, `ui`, `webui`, `net`,
  `server`, `editor`, `roads`, and `drivers` (built with the viewer). The label `tools` runs the Python
tool tests (`tests/tools/`, needs Python 3; the shader one also glslang and spirv-cross). Several at once:
  `--target oe_tests_sim oe_tests_script` and
  `-L "sim|script"`. One test: `ctest --preset check -R "<test name>"`.
  - **What to run:** the module of the changed `src/<module>/`. `src/codec` is tested by
    `codec` and `image`, `src/codec/audio` by `audio` too. If you changed a public header or
    behaviour others rely on, add the modules that use it (`sim` is used by `script`, `net`
    and `server`; `render` by `ui` and `editor`).
  - **Game data makes some modules slow** (`sim` takes 37 s with `OE_GAME_DIR`, 2 s without):
    set it when the change needs those tests.
  - **Build before you run:** `ctest` runs what was last built. A module that was never built
    fails as `oe_tests_<module>_NOT_BUILT`.
  - **No tests for it** (`apps/`, `src/drivers` except the online helper, `src/assets`): build the program alone,
    for example `--target oe-viewer`. To only see that a library compiles: `--target oe_sim`.
- **Full suite:** once at the end of a phase or before a merge into `main`, never after each fix.
- **One preset:** use `check`, not `dev` plus `check`.
- **Clean up:** delete your build folder when the task is done; never keep two build presets
  around at once.

**Only the coordinating agent builds and tests.** When one AI session hands work to others,
the sub-agents and child sessions **never** configure, build, run tests, benchmark or profile.
They write code, tests and docs, check their work by reading it, and report: the changed files,
what they are unsure would compile, and which tests and checks the coordinator should run. The
coordinator builds and tests once, when all the pieces of a step are finished, fixes or hands
back what fails, and only then merges. Code generators that need no build
(`tools/gen_legacy_bindings.py`) may still be run by anyone. A session working alone follows
"Build and test economy" above.

**Parallel agents on a machine with little memory:** wrap every build, test run and benchmark
in `tools/heavy.sh` (for example `tools/heavy.sh cmake --build --preset check`). It is a
machine-wide lock, so only one heavy job runs at a time, with at most `OE_HEAVY_JOBS`
(default 4) parallel jobs. Builds go through ccache when it is installed (`OE_USE_CCACHE`); give
it `ccache --set-config base_dir=<repository folder>` so every worktree reuses the others'
object files.

#### Windows

MSVC writes debug information into the object files (`/Z7`, `cmake/DebugInfo.cmake`), so
parallel compiles do not queue on one PDB. A `ccache` on the `PATH` is used automatically
(`OE_USE_CCACHE`); a folder configured before it was installed needs `cmake --preset check`
again. **With `check`, every build folder shares the cache**; `dev` only hits when the same
folder is rebuilt, because its debug info holds paths. For the game-data tests set
`OE_GAME_DIR` to your installed game before `ctest`.

Every test case is its own CTest test and `ctest --preset <name>` runs them in parallel on
all cores (`cmake/DiscoverDoctest.cmake`; one program alone:
`build/check/tests/oe_tests_<module> --test-case=<name>`). Game-data tests show as *Skipped*
without `OE_GAME_DIR`. Test names must be unique across all modules and contain no `*` or `?`.
A new test file goes into its module's list in `tests/CMakeLists.txt`. Times:
docs/performance.md.

Presets: `check` (Debug, warnings are errors, minimal debug info), `dev` (the same with full
debug info), `release`, and `asan` (Debug with
AddressSanitizer and UndefinedBehaviorSanitizer; Clang/GCC only). Run the tests under
`asan` after risky changes to parsers or memory handling:
`cmake --preset asan && cmake --build --preset asan && ctest --preset asan`.

`-DOE_BUILD_VIEWER=OFF` skips `oe-viewer`, `oe-editor` and SDL3 (`-DOE_BUILD_EDITOR=OFF` only
the editor). The editor (docs/editor.md) is checked without watching it with
`oe-editor --screenshot out.png <game dir> [mod dir...] [<model or prototype>]`; `--check-maps`
opens every map and reports what cannot be picked, and `tools/editor_ui_test.py` clicks through its
dialogs (docs/editor.md "What is checked"). To look at rendering without a
window, let the viewer write a screenshot and open the PNG:
```bash
./build/dev/apps/oe-viewer/oe-viewer --screenshot out.png "reference/game/911 - First Responders" "mod:Maps/m05.e4m"
```
`--style classic|photographic` and `--colour photoreal|cinematic|film|warm|cold|vivid` pick the look (docs/modding/look.md "Presets"); `--sky off|low|medium|high` the sky (docs/presentation.md "Sky").
`--graphics low|medium|high|ultra|saved` picks the graphics tier and the single-field flags change one
field of it (docs/presentation.md "Graphics settings"); `--render-scale 0.5..1` draws the scene smaller and enlarges it. Measure with `--benchmark <seconds>` (`--pipelined`: the processor prepares the next frame while the GPU draws, as in a window; Release build, a map, vsync off: frame times,
1% low, CPU time, draw calls, triangles, heap allocations per frame), and check that
nothing crashes with `--check-prototypes` (loads every `.e4p` of the game and mods).
`--script-event <name>[,<int>[,<text>]]` (with `--sim`, repeatable) raises an OEEvent one second after
the start, to drive a mod's startup scripts without clicking.
`--log-orders` (with `--sim`) prints every order with its outcome, the selection's commands and
buttons and each connected hose's water marks, for explaining a missing order from a play log.
`--log-stubs` (with `--sim`) writes `stub-log.txt` in the current folder: each stub or half-done
script function on first call, script errors, commands the game refused, and counts at exit
(half-done ones are the list in `src/script/src/script_report.cpp`; add to it). Read it after the
play session.
`--log-calls` (with `--sim`) writes `call-log.txt` live: script API calls that break the pattern
(a new place in a script, its first few different arguments, or a rare one coming back after
10 s), with the running script functions, file and line. `--log-all-calls` writes every call.
`OE_VIEWER_VERBOSE=1` (with `--sim`) also prints a `net:` line a second: the server's tick loop (tick, send, receive
ms, interval, ticks per wake-up) and the client's playout clock (delay, states run out of); the debug HUD's Sim / Net panel
shows the same (docs/multiplayer.md "Smooth movement").
`oe-viewer --sim` runs the map's simulation (click to select and move units; Shift + click
selects the clicked type on screen, Ctrl/Cmd + click adds or removes one unit;
roads, igniting, the fire overlay, sun, shadows and water are in the debug HUD, F12, never on keys of their own
(`--lights blue,head,...` shows them in
any view; `--lights search` lights the squad helicopter's searchlight, `--light-shadows off` drops
the real shadows of searchlights and near lamps, `--wet 1`, `--fog 1` and `--bloom 0` switch rain,
fog light and bloom, `--distance-fog off` drops the map's distance fog, `--model-budget <MB>` limits the memory for a map's models (docs/presentation.md "Model streaming"), `--snow-cover 1` whitens up-facing ground, roads and roofs (docs/presentation.md "Weather on surfaces");
`--rain 0.8`, `--snow 0.6`, `--wind 8,30`, `--splashes off` and `--rain-look simple|detailed` (detailed: High and Ultra, D-159) make rain and snow fall, docs/presentation.md "Weather"; the lights start in the enhanced look,
`--lights legacy` shows the original's;
`--lineup --lights blue "<game>" "<mod>" "<prototype folder>,..."` shows every vehicle
of the folders with blue lights side by side, and `<prototype>.e4p@x:y:yaw` places one thing;
`--time-of-day 23:00` shows night; `--lights stage3,ta_right` switches groups of light sidecars
(docs/modding/vehicle-lights.md; `oe-tool lights-convert` writes a first one), `--beacons off`,
`--emergency-shadows off|sidecar|all`; `--light-stress 150` with `--benchmark` and `--light-compare`
measures the lights, docs/presentation.md "Lights"); orders run the game's command scripts, docs/sim.md "Viewer"; a `freeplay*.e4m` map also runs the
mod's `fp_freeplay.script`, so KH spawns its stations' vehicles, docs/sim.md "Free play start"); `--traffic` sends everyone somewhere, `--squad` adds a test squad (fire engine, ambulance, helicopter, crew).
`--board <person>=<vehicle>` (repeatable, e.g. `squad_pm1=squad_rtw`) seats someone at the start,
to see crew pictures. It draws the original's HUD (`--no-hud` to hide it; `--select <name>` and
`--hud-open fire|police|ambulance|technical|messages|callouts` for screenshots; `callouts` is the
messages panel on its first tab, the calls). `flat` in place of the
map is an empty flat ground (with `--squad`); `--smaa off|low|high` is SMAA 1x on the finished picture
(default high, docs/presentation.md "Anti-aliasing"); `--hose flat|tube|auto`, `--hose-stress <n>` and
`--hose-demo` (a squad firefighter walks a hose out) are for hoses, docs/presentation.md "Hoses". Without a window,
`oe-sim bench <game> [mods...] Maps/freeplay.e4m` measures the cost per tick,
`oe-sim fire-line [--prototype <e4p>] [--hose agent:L/s:start_s]` runs fire scenarios,
`oe-sim fire-bench` measures fire tick cost, `oe-sim net-bench` what replication costs,
`oe-sim query-bench` what spatial queries cost,
`oe-sim hose-bench` what kilometres of hose cost,
`oe-sim drive-check ... --getaway <e4p> --police <e4p>` measures how vehicles drive in chases
(docs/sim.md "Debugging traffic"),
`oe-sim trip-check <game> [mods...] <map>` measures ordinary drive orders between random places, and
`oe-sim roads ...` checks the road network.

Sound: `oe-viewer --audio` plays a map's ambient areas around the camera.
`oe-sound play [--base <game>] <file or vfs path> [--flyby <speed>] [--out x.wav]`
plays one file (positioned, passing by for Doppler, or rendered to WAV without a
device), `oe-sound check <dir>...` decodes every sound of a corpus, and
`oe-sound bench` measures the mixer (Release; numbers go into docs/performance.md).

Fire: `oe-viewer --fire-demo 60 <map>` lights 60 fires (`--fire off|low|high`,
see docs/presentation.md "Fire"); add `--audio` to hear them.

The supported compilers are Clang (macOS), MSVC (Windows) and GCC (Linux). Check a change on
those you have and say in the pull request which you did not. GitHub Actions
(`.github/workflows/ci.yml`) builds Windows and Linux only when
a [preview or version tag](docs/building.md#tagged-builds) is created. macOS CI is deferred. Dependencies come
from the system when present, otherwise CMake fetches a pinned version
(`cmake/Dependencies.cmake`). Adding a dependency is a decision: log it in docs/decisions.md.

### Editor UX

- When a selector would be easier to use, always use one instead of a text box. Choose files
  from the mounted assets and offer search for long lists. Keep text entry for free-form values
  such as names, and as a filter inside pickers.
- Icons are SVG files in `data/engine/OpenEmery/UI/Editor`; follow the style rules in its
  [README](data/engine/OpenEmery/UI/Editor/README.md) and never draw one in code.
- Tools and actions are pictogram buttons. A button's hint is its name, two words at most; explanations
  belong in docs/editor.md.
- Show boolean properties as checkboxes, enums such as TerrainClass as dropdowns, and flag
  masks as grouped named checkboxes. Apply this in the property tree too. Choose the control
  by field meaning, since a count or ID can also be 0 or 1. Preserve unknown flag bits.

### Code style

- C++20. `.clang-format` defines formatting: 4 spaces, 110 columns.
- Namespaces `oe::<module>`; types `PascalCase`, functions and variables
  `snake_case`, members `name_`, constants `kName`.
- Errors cross module boundaries as `oe::Result<T>` (`oe/core/result.hpp`), not
  exceptions. Binary parsing goes through `oe::ByteReader`, which is bounds-checked.
- Strings are UTF-8 `std::string`. Convert at the edge with `oe/core/text.hpp`.
  Convert `std::filesystem::path` with `u8string()`, never `string()`.
- `sim::Command` is not a `std::variant` (D-115): write `command.get_if<cmd::X>()`, `holds<T>()`,
  `get<T>()` and `command.visit(f)`, not `std::get_if<cmd::X>(&command)`; use a
  `CommandSet<...>` when a file handles only a few commands. Do not make another `std::variant`
  of more than about 30 alternatives in a widely included header: libc++ instantiates tens of
  thousands of functions per file for it (the cause of 28 GB build folders,
  [docs/performance.md](docs/performance.md) "Build and test time").
- Every module gets unit tests. Tests that need game data read `OE_GAME_DIR`
  and skip without it.
- Do not commit a test written only to check a new feature or a single fix once (mission or mod
  walkthroughs, benchmarks, one test file per new script call): run it, then remove it. Such
  tests were removed on 2027-01-01; docs that still name one mean the file in git history.
- Doc format: Markdown, one topic per file, facts first. In format docs, mark
  each field as **confirmed** (checked against many files), **likely** or
  **unknown**. Never present a guess as a fact.
- Research scripts in `tools/` take the game path as an argument and must
  never write into the game folder.
