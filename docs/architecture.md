# Architecture

[`oe-game`](game.md) owns the window and player-facing menus (D-139). The shared
`oe_gameplay` library runs one session at a time for either `oe-game` or the standalone
`oe-viewer` CLI. The session is a [client of the server](multiplayer.md) even in
single-player. The server owns simulation and scripts. The client owns the scene, audio,
HUD and input. Only the drivers touch SDL3 and SDL_GPU.

## The core idea: model, codecs, drivers

The original game mixes data, file format and engine. We separate them:

```
           ┌─────────────────────────────────────────────┐
 files ──► │ codecs  (serializers: bytes  ⇄  model)       │
           └─────────────────────────────────────────────┘
                               │ model types (format-free, UTF-8)
           ┌─────────────────────────────────────────────┐
           │ assets  (resolve IDs, mod overlays, cache)   │
           └─────────────────────────────────────────────┘
                               │
           ┌─────────────────────────────────────────────┐
 commands ►│ sim     (game logic, the only state owner)   │◄─ scripts (legacy CINT, modern)
           └─────────────────────────────────────────────┘
                               │ read-only state views
           ┌─────────────────────────────────────────────┐
           │ render / audio / ui / editor                 │
           └─────────────────────────────────────────────┘
                               │
           ┌─────────────────────────────────────────────┐
           │ drivers (platform backends: GPU, window,     │
           │ input, audio out, filesystem, network)       │
           └─────────────────────────────────────────────┘
```

- **Model**: plain C++ types that describe *what* something is: `Prototype`,
  `Mesh`, `Skeleton`, `Animation`, `Map`, `VehicleSpec`, `FreeplayParams`,
  `StringTable`, `Settings`. No file format details, no encodings: every string is UTF-8.
  Each model type has a schema (reflection metadata), so that generic code
  (editor property panels, text serializers, network replication, diffing)
  works on any type without hand-written glue.
- **Codecs**: each codec converts one file format to and from one model type.
  A codec declares what it can do: `read`, `write`, and whether a
  read→write round trip is **byte-exact** (needed to edit a legacy mod without
  breaking it). Codecs are registered in a registry keyed by
  `(model type, format)`; the format is detected by magic bytes, then by extension.
  - `codec/legacy/*`: Emergency 4 formats (`.v3o`, `.vmo`, `.e4p`, `.e4m`,
    UTF-16 XML specs, `em4.cfg`, fonts, language files).
  - `codec/native/*`: OpenEmery's own formats (see "New formats" below).
  - Converting a mod is just *legacy codec read → native codec write*.
- **Drivers**: interfaces for everything platform-specific, each with one or
  more backends. Game code never includes SDL, Vulkan or OS headers.

This is the same split for configs, assets, scripts and network: one canonical
model, many representations at the edges.

## Layers (each is a CMake library; a layer may only depend on layers above it in this list)

| Layer | Responsibility |
|---|---|
| `core` | UTF-8 strings, math, logging, error type, job system, memory, IDs |
| `crash` | Catches crashes and makes their reports ([crash-reports.md](crash-reports.md)); any layer may tell it what it is doing |
| `vfs` | Virtual filesystem: mounts, mod overlays, path normalization |
| `model` | Format-free data types + schema/reflection |
| `codec` | Legacy and native serializers, codec registry |
| `assets` | Asset IDs → VFS → codec → model; caching, hot reload, dependency tracking. Built so far (`src/assets`): loading models, prototypes and textures on worker threads and uploading them; the upload makes it use `render` and `drivers` |
| `sim` | Game world (flat arrays, stable ids), commands, navigation, fixed-tick update; runs headless ([sim.md](sim.md)) |
| `script` | Script hosts: `legacy` (CINT + EM4 API) and later `modern` |
| `net` | Client/server transport including LAN sockets, discovery, replication, sessions |
| `render`, `audio`, `ui` | Presentation; read sim state, never write it. `audio` needs no device either: the mixer (voices, priorities, positional sound, streaming) renders into a buffer; `drivers` plays it. `render` itself needs no GPU (meshes for drawing, the instance set and frustum culling, animation, terrain, cameras, frame and light parameters); GPU code is in `drivers`. `ui` (D-078) lays out the original's dialogs into a `render::UiDrawList` and reports clicks as events; the app turns them into sim commands |
| `editor` | Editor tools; edits go through editor operations with undo/redo |
| `drivers` | Backends: SDL3 window/input, GPU (`oe::drivers::Renderer` on SDL_GPU: instanced draws from a culled `DrawList`, GPU skinning, linear HDR with tone mapping, D-014, and Dear ImGui backends for the developer debug HUD, D-086), audio out (`oe::drivers::AudioDevice`, calls `audio::Engine::render` on the device thread, D-020) |
| apps | `openemery` (game + editor), `oe-server` (headless), `oe-tool` (CLI), `oe-viewer` (models and maps), `oe-sound` (play, check and benchmark sounds), `oe-bugsquasher` (the window after a crash) |

## VFS rules that matter for compatibility

The original is a Windows game, and mods rely on Windows behavior:

- Paths are **case-insensitive** and use `\` or `/`. The VFS normalizes both and
  resolves case-insensitively with a cached index, on every OS.
- The original mounts named devices (`local`, `base`, `lang`) and uses a `mod:`
  path prefix (seen in `.e4p` and `em4.cfg`). The VFS reproduces these prefixes:
  `mod:` resolves through the active mod overlay, then the base game.
- Legacy file names may be in a Windows code page, not UTF-8. The legacy mount
  translates names to UTF-8 when building its index.
- Any file may be wrapped in the compressed container (see
  [formats/container.md](formats/container.md)); the VFS unwraps it on open, so
  codecs always receive plain bytes.

## Text and encodings

- Engine-internal strings: UTF-8 (`std::string`, `std::string_view`).
- `argv` and `getenv` are UTF-8 on Windows too: `cmake/Utf8.manifest` sets the process's code page (Windows 10
  1903 or newer). A new program needs a line in the root `CMakeLists.txt` for it, or a path such as
  `C:\Users\Dvořák` arrives broken.
- Use `text::uri_path` for UTF-8 paths in URIs (including glTF textures) and
  `text::file_uri` for absolute file paths passed to a platform URL handler.
- Legacy XML is UTF-16LE with BOM; legacy scripts and text are probably
  Windows-1252 (German) — the legacy codecs detect and convert.
- Text rendering: FreeType + HarfBuzz with signed-distance-field glyph atlases
  and fallback fonts, so Czech, German, Japanese and other scripts all render.
  The original bitmap fonts (`.xff`, `.vfn`, `.def`) are only used by legacy UI
  that asks for them by name.

## Commands: the one protocol for changing game state

Every change to the game world is a **command**: a small, serializable message
such as `MoveTo{object, target}`, `EnterVehicle{person, vehicle}`, `Spawn{...}`
(`oe::sim::Command`, a variant of plain structs with a binary encoding, D-018).

- UI input, AI, legacy scripts, modern scripts and remote players all produce commands.
- `sim` validates each command against the **control policy** (who may control
  what: `Shared`, or `Owner` as in the original), applies it on the next tick and
  emits events (a refused command becomes a `CommandRejected` event).
- Because everything is a command: multiplayer, replays, logging, automated
  tests and server-side validation come mostly for free.
- The editor works on the map *document*, not on a running game, and has its
  own operations with undo/redo. "Play in editor" starts a sim from the current document.

## Simulation and threading

- Fixed-timestep simulation (20 Hz now, D-017) decoupled from rendering: the game server
  (`oe::server`) ticks on its own thread and sends each client what changed; the client
  plays the states out on the server's tick timeline, a few ticks behind (D-125).
- World in flat arrays keyed by stable ids (D-017); an ECS library may replace it
  when there are enough systems. Systems will declare what they read and write;
  the job system runs non-conflicting systems in parallel.
- Pathfinding, fire spread, physics (Jolt) and asset loading run on worker threads.
- Legacy scripts run on the sim thread in the order the original game used,
  because mods depend on that ordering. Order details go to `docs/legacy/`.

Targets, measurement and stability rules: [performance.md](performance.md).
Rendering and audio design: [presentation.md](presentation.md).

## Multiplayer

- **Server-authoritative client/server.** Clients send commands, the server
  simulates and replicates state (snapshots + deltas, later interest management).
  Lockstep was rejected: interpreted legacy scripts and floating point
  across compilers make bit-exact determinism unrealistic.
- **Built (D-093, [multiplayer.md](multiplayer.md)):** `oe::net` (protocol, replication,
  transport, client) and `oe::server`. Single-player is that server inside the game process
  with one client over an in-process connection; `oe-viewer` is only a client. **Every new
  feature must work this way:** change the game through commands or messages, and replicate
  what the client shows ([rules](multiplayer.md#writing-multiplayer-ready-code)).
- [LAN play](multiplayer.md#lan-play) supports a player-hosted server, automatic discovery
  and manual IP (D-138). [Internet play](../online/README.md) runs that same protocol
  over WebRTC or a paired TLS relay (D-141). The [M7 plan](multiplayer-plan.md) also
  covers migration and larger games. A dedicated `oe-server`
  is optional if it can reuse this path in under 1,000 lines of dedicated-only code.
- Player count is a setting, not a constant. The original allows 4 (its config
  has exactly four chat colors); our target is 16+.
- **Control policy** is pluggable per session:
  - `legacy` — the original rule: a unit is controlled only by the player who owns it.
  - `shared` — anyone can control any unit.
  - `roles` — permissions per role or agency (e.g. dispatcher, fire, EMS, police).
- No compatibility with the original network protocol.

## Scripting

- **Legacy host** (`src/script`, D-015, D-021 and D-022): embeds **CINT**, the same C/C++
  interpreter the original game uses (MIT license). We expose the EM4 script API
  classes to CINT, and implement them as thin adapters over our engine API. Mods keep
  the exact interpreter dialect they were written for. One host per process; it runs
  on the thread that calls it. Script errors and endless loops end the call, not the
  engine. Until M5 the API is stubs that record their calls.
- **Script engine** (D-197): the host compiles the same scripts to compact instructions when they
  load, function by function, and CINT runs the rest. Both share the scripts' variables, which live
  in CINT's memory. How it works and how to debug it: [performance.md](performance.md#script-engine).
  For developers the scripts can also become machine code (D-196).
- **Modern host** (later): a sandboxed, fast scripting language over the same
  engine API, plus new APIs that the legacy host can also reach as extensions.
- Both hosts call one internal **engine API**; the legacy API is an adapter over it.

## New formats (native codecs)

| Data | Format | Why |
|---|---|---|
| Hand-edited configs, mod manifest, definitions (prototypes, specs) | TOML (UTF-8) | Readable, comments, diffs well in git |
| Meshes, skeletons, animations | glTF 2.0 (`.glb`/`.gltf`) | Blender and every other DCC tool exports it |
| Textures | KTX2 (runtime), PNG (source); DDS still read | GPU-ready compression, mipmaps |
| Audio | Ogg Vorbis / Opus, WAV | Free, widely supported |
| Maps | Chunked binary container + TOML sidecar for metadata | Maps are too big for text |
| Runtime cache | Engine-private binary, rebuilt from sources | Fast loading; never edited by hand |

Legacy formats stay readable forever; writing them is needed only for byte-exact
editing of legacy mods.
