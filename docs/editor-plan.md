# Plan: the OpenEmery editor (`oe-editor`, milestone M8)

Status: **phase 0 done** (0a the shell, 0b the document core, 0c project and assets, 0d legacy map
view), **phase 1 built** (placing and editing objects on a map), **8a** (the light editor) and
**phase 2** (native maps and saving, D-106), **phase 3 in part** (indexed bake and runtime),
**phase 4 in part** (areas, map properties and live surfaces) and **phase 5 in part** (native prototypes, conversion of
a legacy prototype on opening, `extends`, source labels; D-116; static glTF import, D-118)
([editor.md](editor.md), with what was checked where); the rest is plan. Decided by the
maintainer on 2026-12-16 (section
"Decisions"); logged as D-097. Facts about the original editor are in
[legacy/editor-manual.md](legacy/editor-manual.md); numbers marked *target* are goals, not
measurements.

## 1. Goals and non-goals

### Goals

1. **Build the maintainer's own mods in it first** (Kralovske Hradiste "KH": maps, vehicles,
   lights, callouts). Polish for public modders comes later, but nothing is built that would
   block it (self-contained mod projects, packing, docs).
2. **Beat the original editor** where it hurts: no undo, one picture for the whole floor, text
   round trips for models, no search, no test play, no packaging (table below).
3. **Never lose work and never crash on bad data**: unlimited undo, autosave, crash recovery,
   atomic saves, a broken file is shown as broken and never overwritten.
4. **Git-friendly**: everything a human edits is small text files with stable ordering and ids.
5. **One engine**: the editor shows exactly what the game renders (same `render` code), and
   "Play" runs the real game on the same baked data.

### Non-goals

- Writing legacy formats (`.e4m`, `.e4p`, `.v3o`, `.eft`): they are imported, never written.
- A script IDE (no code editor, debugger or completion). Scripts stay text files edited elsewhere.
- Real-time multi-user editing. Teams share work through git on the text format.
- Editing original base-game data in place: `reference/` and the player's game folder are
  read-only; changes go into a mod project.
- Dependencies between mods: a mod project is self-contained (it may rely on the base game,
  which every player owns, see open question 4).

### What the original could do, and what we do better

| Area | Original editor (manual) | `oe-editor` |
|---|---|---|
| Undo | None mentioned | Unlimited undo and redo for every edit (also terrain strokes, imports) |
| Mods | "Create new mod" menu; change mods in a menu | Mod project manager: new, open, recent, folder layout, version info, health checks, pack and publish |
| Models | Unpack `.v3o` to ASCII, edit in a text editor, pack again | glTF 2.0 import (Blender and others) with materials and animations, live reimport; `.v3o` still read |
| Terrain texture | One imported 24-bit TGA, multiple of 512, at most 8192 px, converted to `.eft`; not paintable in the editor | Painted texture layers with splat maps, holes, per-chunk detail; legacy `.eft` converted on import |
| Terrain height | Raise, lower, set, soften brushes and masks | Same plus smooth, flatten to level, noise, slope limit, stamp, import and export heightmap, undo |
| Map size | 655 m at most (floor texture limit) | Larger than the original, streamed in chunks |
| Placing things | Click and drag, Alt for height, right button rotates; copy and paste only in scene mode | Gizmos, numeric transforms, surface snapping, align and distribute, rulers, groups, prefabs, scatter, copy and paste between maps |
| Finding things | Prototype list by class and group | Asset browser with search, thumbnails, filters, tags and "where used"; outliner with search and filters for placed things |
| Prototypes | Edit (affects all maps) or Clone; instance overrides | Inheritance: a base plus overrides, so variants and liveries follow the base; instance overrides kept |
| Lights | "Edit Lights" form, no preview of flashing | Place coronas, lit polygons, radiation and rotating beacons on the model; flash patterns on a timeline with live preview |
| Roads | Draw "Streets" (route finder) and "Paths" (civilians) separately as polygons; keep them connected by hand | Road tool: lanes, junctions, crossings, traffic lights, parking; builds the sim's road graph and walk grid; checks connectivity |
| Areas (triggers, virtual objects, liquids, ambience, detail polygons, waiting, stopping, spawn) | Polygon tools per mode on function keys | Same set, one shared polygon tool, validation (open polygons, off-map, disconnected) |
| Missions | Mission conditions table; logic only in scripts | Visual node graph (trigger, conditions, actions) on OEEvent, OETimer and OEData, run natively; scripts for the rest |
| Test play | Leave the editor, start the game, load the map | "Play" saves, bakes and launches the game on the edited map; play-in-editor later |
| Day, night, weather | Light texture and "Lights Off" toggle | Time-of-day slider, rain, fog, storm preview in the viewport |
| Radar picture | Eight manual steps in an image program (screenshot, perspective, DXT1) | One button renders the in-game map picture |
| Crash safety | Not mentioned | Autosave, recovery on restart, atomic writes |

## 2. Decisions (maintainer, 2026-12-16)

- **Shipping:** a separate executable `oe-editor` next to the game, sharing the engine
  libraries. Windows, Linux and macOS. Built for the maintainer's own (KH) workflow first;
  polish for public modders later.
- **GUI:** Dear ImGui (already in the engine, D-086) in a modern dockable layout like Unity or
  Unreal: outliner, inspector, asset browser, viewports, hotkeys, dark theme.
- **Editors, in order of importance:**
  1. **Map editor.** Placing props and prototypes first; then terrain sculpting and painting;
     the road and traffic network (roads, lanes, crossings, traffic lights, parking, pedestrian
     paths, which build the sim's road graph and walk grid); prefabs and bulk placement (groups,
     scatter, snapping, copy and paste between maps).
  2. **Prototype editor.** Vehicle setup (model, doors, seats and crew, equipment, connectors,
     speed and physics, commands, upgrades); lights and sirens edited visually (coronas, lit
     polygons, radiation and beacons placed on the model; flash patterns on a timeline with live
     preview, tied to lights step 8); persons and animations; fire and damage.
  3. **Mission and event editor.** A visual node graph (trigger, conditions, actions) on OEEvent,
     OETimer and OEData, saved as data and run natively. Scripts remain possible for anything
     the nodes cannot do.
  4. **No script IDE.**
- **Formats:** legacy `.e4m`, `.e4p`, `.v3o`, `.eft` are read only (imported, never written).
  The native ("enhanced") format is **text source plus a baked binary**: editors save
  diff-friendly text (folders of small files); a bake step makes the fast binary the game ships
  and loads. Every file has a schema version with automatic upgrade and no data loss.
  Prototypes support **inheritance** (a base plus overrides).
- **Models:** glTF 2.0 import with materials and animations. Legacy `.v3o` still read.
- **Terrain:** a heightmap with painted texture layers and holes for new maps. Legacy `.eft`
  floors are converted on import, or kept as static meshes where conversion fails.
- **Map size:** larger than the original, streamed in chunks; the editor edits chunk by chunk,
  the game streams them.
- **Undo:** single user, full unlimited undo and redo through editor commands, autosave and
  crash recovery. Teams share work through git on the text format.
- **Testing:** first a "Play" button that saves, bakes and launches the game exe on the edited
  map or mod. Play-in-editor (a sim inside the editor) comes in a later phase.
- **Mods:** a mod project manager (create, open, folder layout, version info). Mods are fully
  self-contained. Asset browser with search, thumbnails, filters and "where used". Pack and
  publish: a release zip with baked binaries and only the files actually used.
- **Helpers:** day, night and weather preview in the viewport; rulers, surface snapping, align
  and distribute, numeric transforms, gizmos.
- **Timing:** start soon, in parallel with the script extensions (E3, E5, E6).

Choices made by this plan (not by the maintainer; each can be reversed, see risks): TOML for
the text format, cgltf for glTF, 2048-unit chunks, ImGui docking branch, own canonical TOML
writer.

## 3. Architecture

### 3.1 Process and libraries

```
oe-editor (apps/oe-editor)      UI shell: docking, panels, tools, hotkeys, preferences
   │
   ├─ oe::editor   (src/editor)        documents, editor commands, selection, tools' logic,
   │                                   asset database, project; NO SDL, NO GPU (unit-testable)
   ├─ oe::bake     (src/bake)          text → baked binary, glTF import, texture conversion;
   │                                   also behind `oe-tool bake` and the Play button
   ├─ oe::codec::native (src/codec/native)  native text (TOML) and baked binary ⇄ model types
   ├─ oe::codec::legacy                 import only: `.e4m/.e4p/.v3o/.eft` → model types
   ├─ oe::render, oe::drivers, oe::model, oe::vfs, oe::audio   reused as they are
   └─ oe::sim                           only for Play-in-editor (last phase), through its public API
```

Rules:

- Panels (ImGui) live in `apps/oe-editor` and only call `oe::editor`; **`oe::editor` never includes
  ImGui or SDL**, so the document logic is tested like every other module.
- Code outside `codec/legacy` still never knows legacy formats. A legacy import is
  `codec::legacy → model → native writer`; the editor sees only model types plus the
  *origin* record (`origin = "legacy:Maps/freeplay.e4m"`) the importer leaves in the project.
- `src/drivers` gains what an editor needs and a game does not (`RendererConfig::editor_ui`):
  ImGui with docking, **render targets shown as ImGui images** (viewports, thumbnails, previews),
  file dialogs through SDL3's own dialog API (no extra dependency), clipboard.
- `oe-editor` starts the game as a **child process** for Play (section 3.9); it links `sim` only
  for play-in-editor.
- Threads: UI and render on the main thread; asset database scan, thumbnails, import, bake,
  autosave and chunk loading on the job system; the main thread never waits for disk.

### 3.2 The editor document model

Typed documents, one open document per tab, all owned by a `Project`:

| Document | Source of truth in memory | Saved as |
|---|---|---|
| `MapDocument` | map settings, chunk table, instances per chunk, terrain layers, network, areas | map folder (3.3) |
| `PrototypeDocument` | one prototype: inheritance chain, resolved view, lights, sounds | `*.oeproto.toml` |
| `MissionDocument` | node graph, variables, objectives | `*.oemission.toml` |
| `PrefabDocument` | a set of children with local transforms | `*.oeprefab.toml` |

Common parts:

- **Stable ids.** Every placed or authored element has an `id` (64 bit, written as 13 characters
  base32), made at creation, never reused, kept on import where the legacy file has a name or
  index scripts depend on (`legacy_id` and `name` fields keep the original values so legacy
  scripts keep finding their objects). Ids make selection, undo, diffs, "where used" and
  prefab overrides stable.
- **Editor commands** (`oe::editor::Command`): `apply()`, `revert()`, a `label` for the Edit
  menu, and optionally `merge(next)` so a drag or a brush stroke is one undo step. They change
  the document only. They are **separate from sim commands** (`oe::sim::Command`, D-018), which
  change a running world; the editor never pushes sim commands into a document or the reverse.
  Play-in-editor builds a sim from a *snapshot* of the document and throws the sim away, so no
  game state ever leaks back (and the document needs no sim knowledge).
- **CommandStack**: unlimited undo and redo; transactions (`begin("Paste 40 objects")` ... `end`);
  a command stores a *delta* (old and new values; for terrain, only the touched tiles, deflated),
  never a document copy. Memory is capped (default 1 GB); older steps beyond the cap spill to
  `<project>/.oe-editor/undo/` so the limit stays "unlimited" from the user's point of view.
  Saving does not clear it. Undo never crosses documents: each document has its own stack, and a
  project-level command (rename an asset) is one transaction over several documents.
- **Selection**: a set of ids per document, with a primary element (gizmo pivot), shared by all
  viewports and panels; changing it is not an undo step, but is restored when undoing the
  command that changed it.
- **Dirty tracking** per file (per chunk, per areas file), so Save writes only what changed.
- **Validation** (`oe::editor::Validator`): runs after commands in the background, fills the
  Problems panel (prototype missing, polygon open, road disconnected, script function not found).
  Validation never blocks editing.
- **Autosave and recovery:** every 30 s (and before Play or bake) the dirty files are written to
  `<project>/.oe-editor/recovery/<doc>/` with the command journal since the last save. A
  lock file marks a running editor; on start a stale lock offers "Recover" (replay snapshot +
  journal) or "Discard". Real saves are atomic (temporary file, flush, rename); an old file
  is never truncated before the new one is complete.

Scale rule: a document of 20,000 instances is normal (KH freeplay: 17.8k). Every list (outliner,
asset browser, problems) is a virtualized ImGui list (clipper); picking uses a BVH or the render
`InstanceSet` bounds, never a loop over everything per frame.

### 3.3 The native text format

**Choice: TOML (UTF-8) for everything a human or git touches, with a canonical writer.**

Why TOML and not JSON or a custom format:

- It is already the project's decision for hand-edited data (D-006, architecture.md "New
  formats") and **lights step 8 already specifies TOML** for `<name>.oelights.toml`
  (presentation.md "Patterns, sync and rotating beacons"). One format means one parser, one
  schema-version mechanism and one set of modder docs. The sidecar becomes the `[lights]` part of a
  native prototype (same tables: `[[pattern]]`, `[[beacon]]`), so nothing is redone.
- Comments (modders annotate), no trailing-comma or quoting traps, readable arrays of tables:
  one placed object is one short block, so a git diff and a merge conflict stay local.
- JSON has no comments and its diffs of nested arrays are noisy; a custom format means writing
  and documenting a parser and gets no editor support.

Rules that keep it git-friendly (the **canonical writer** is ours, parsing is a library):

- Fixed key order per schema; arrays of tables sorted by `id`; floats written as the shortest
  text that round-trips (`std::to_chars`), identical on all three compilers; `\n` line ends,
  no trailing spaces; the same data always produces the same bytes (tested).
- One item per block, no huge inline arrays. Long numeric data (heights, weights) are **binary
  side files**, not TOML.
- A parser dependency is needed (lights step 8 already says "its own decision"):
  **toml++ (tomlplusplus, MIT, header-only, exceptions can be turned off)**, parse only; the
  writer is ours because its output formatting is not stable enough for diffs. Logged in D-097.

Every file starts with:

```toml
schema = 3                  # integer, per file kind
kind   = "map.chunk"        # what the file is; the loader refuses a wrong kind
```

**Versioning and upgrade.** `oe::codec::native` has, per kind, a chain `upgrade(vN → vN+1)` that
works on the parsed TOML tree (keys renamed, defaults filled, unknown keys **preserved** under
their path so nothing is lost). Opening an older file upgrades it in memory; the next save writes
the current version; before the first upgrade save a copy goes to `.oe-editor/pre-upgrade/`
(git is the real backup). A file with a *newer* schema than the editor knows opens read-only with
a clear message, never silently downgraded. The baked binary has its own version and is **never
migrated**, only rebuilt.

**Layout of a mod project (the mod folder is the project):**

```
Mods/<mod-id>/
  mod.toml                    # id, name, version (semver), author, game_min_version, schema
  Maps/<map>/                 # one folder per map
    map.toml                  # size in chunks, chunk size, cell size, height scale, time of day,
                              # weather, light texture, camera start, boundaries, entries and exits,
                              # scoring table, mission conditions, in-game map settings
    layers.toml               # terrain layer palette (material name → textures, tiling)
    chunks/x012_y007/         # one folder per chunk that has anything in it
      chunk.toml              # instances owned by the chunk, decals
      height.png              # 16-bit grayscale heights, n×n owned samples
      splat0.png  splat1.png  # RGBA weights, 4 layers each (8 layers per chunk)
      holes.png               # 1 channel: hole mask (terrain cut-outs, cave and tunnel entrances)
      color.png               # optional 512² colour tile (converted legacy floor)
    network/streets.toml  network/paths.toml  network/crossings.toml  network/signals.toml
    areas/triggers.toml  areas/virtual.toml  areas/liquids.toml  areas/ambient.toml
    areas/detail.toml    areas/waiting.toml  areas/stopping.toml  areas/bridges.toml
    spawns.toml  fire_objects.toml
  Prototypes/<class>/<group>/<name>.oeproto.toml    # Objects, Vehicles, Persons, Houses
  Prefabs/<name>.oeprefab.toml
  Missions/<name>.oemission.toml
  Models/<name>.glb  Models/<name>.import.toml      # source glTF + its import settings
  Textures/…  Sounds/…  Scripts/…  UI/…             # as before; PNG/Ogg/WAV/KTX2, legacy DDS read
  .oe-editor/  (git-ignored: recovery, undo spill, thumbnails, asset database cache)
  .oe-bake/    (git-ignored: baked output of the Play button)
```

Why per-chunk folders: a chunk is the unit of editing, loading, saving, baking and (later)
streaming; moving a prop edits one small file; two people editing different parts of a map
rarely conflict. A chunk owns an object by the position at last save (the object's bounds may
overlap neighbours; culling uses the bounds). Things that span the map by nature (roads,
triggers, spawn points) are map-level files, one block per item, and the bake assigns them to
chunks. Heights: **each chunk stores only the samples it owns** (n×n, default 32×32); the sample
at a shared edge belongs to the chunk at +x or +y, so no duplicate edge can disagree. The mesh
builder needs the neighbours loaded, which the streaming ring guarantees.

Heights are 16-bit PNG (lossless, any image tool can open it; tiny after deflate) scaled by the
map's `height_scale` and `height_offset`. (Needs 16-bit PNG support in `codec/image`: check in
phase 2.)

**Prototypes and inheritance:**

```toml
schema = 1
kind = "prototype.vehicle"
id = "kh_lf20_stage3"
extends = "mod:Vehicles/Fire/kh_lf20"       # or "base:Vehicles/Fire/lf16.e4p" (legacy, imported on the fly)

[override.model]                             # only what differs
texture = "Textures/kh_lf20_stage3.png"

[[override.light]]                           # list items are matched by `id`, not by position
id = "roof_bar"
color = "#2050ff"

remove = ["light.siren_old"]                 # explicit removal of inherited list items
```

- Merge rule: tables merge key by key; scalars replace; arrays whose items have an `id`
  merge by id (add, replace, `remove`); plain arrays replace as a whole. The resolved view is
  computed by the editor and by the bake, and the inspector shows each value's source
  (own, inherited from X) with a "reset to base" button.
- A variant or livery is a prototype with `extends` and a handful of overrides, so a change to the base
  reaches every variant. Cycles and missing bases are validation errors, never crashes.
- `extends` may name a legacy prototype (`base:` or an imported `.e4p`): the legacy file is
  decoded by the legacy codec into the model's prototype data and acts as the base. This is how
  the "lights step 8" sidecar idea lands: a native prototype that extends the untouched legacy
  `.e4p` and only adds `[lights]` patterns and beacons.
- Instances in maps may still override fields of their prototype (as the original allows).

### 3.4 The bake pipeline and the baked binary

`oe::bake` turns a mod project into runtime files. Input: the text source and glTF/PNG/Ogg
sources. Output (in `.oe-bake/` for Play, inside the release zip for publish):

| Output | Content |
|---|---|
| `Maps/<map>.oemap` | Chunked container (the project's existing container ideas, deflate through miniz): header (version, map size, units), string table, **chunk table with offsets** so the game reads only the chunks it needs, then per chunk: heights, splat weights, hole mask, instance records as flat arrays (prototype index, transform, flags, id), area and network records, pre-built walk-grid and navigation cells, bounds and a low-res overview. Optional later: the per-chunk static light texture of D-085 |
| `Prototypes/<name>.oeproto` | Inheritance already resolved, ids turned into indexes, lights and patterns as bit-mask tables (presentation.md), references to baked meshes |
| `Models/<name>.oemesh` | Vertex and index data in GPU layout, skeleton, animation clips, materials (from glTF) |
| `Textures/<name>.ktx2` | Mipmapped GPU-compressed textures (BC on desktop; Metal too). Until a compressor is chosen (own decision, later), PNG is carried and compressed at load |
| `Missions/<name>.oemission` | The node graph compiled to a flat program (3.8) |

Properties of the bake:

- **Incremental**: every output has a content hash of its inputs (plus the baker version);
  unchanged outputs are skipped. One edited chunk rebakes one chunk and the chunk table.
  Hashes live in `.oe-bake/manifest.toml`.
- **Deterministic**: same inputs, same bytes, so packs are reproducible and bakes can be tested.
- **Deletes nothing** it did not write; never writes outside `.oe-bake/` (or the release folder).
- **Errors** are collected per file and shown in the editor's Problems panel; a broken input gives
  a placeholder output plus a logged error, not an aborted bake (same rule as the asset layer).
- Runs on worker threads, from the editor (Play, Bake menu, pack) and from the shell:
  `oe-tool bake <mod dir> [--map <map>] [--out <dir>]`.

**How the game loads native maps next to legacy ones.** A new `MapSource` step in the loader
looks for, in this order, in the active mod (then the base game):

1. `Maps/<name>.oemap` (baked; the normal release case),
2. `Maps/<name>/map.toml` (source folder; baked into the engine's content-keyed runtime cache the
   first time, so dropping a source folder into `Mods/` works),
3. `Maps/<name>.e4m` (legacy).

All three give the same format-independent `model::Map` (extended with chunked terrain, stable ids
and the network), so `sim`, `render` and `script` do not know the source. `model::Map` growth
is checked against `src/model/include/oe/model/map.hpp` in phase 0d; the rule is "the model
describes the map, formats only fill it". Legacy scripts keep working because imported objects keep
their legacy names and ids, and the coordinate system of legacy maps is kept (larger maps extend
the same coordinates outwards).

### 3.5 glTF import

- **Library: cgltf** (MIT, single C header, parse only). Why: tiny and has no exceptions or
  STL-heavy API (fits our `Result<T>` and "never crash on bad data" rules); it exposes
  buffers, accessors, skins, animations and the common `KHR_*` material extensions; we already
  use stb-style single-header code (stb_truetype). Rejected: **tinygltf** (pulls a JSON library and
  uses exceptions in places), **fastgltf** (excellent speed, but C++ template-heavy and more to
  vendor; speed of parsing is not our bottleneck, we bake once), Assimp (huge, formats we do not need).
  Decoding is wrapped in `oe::bake::GltfImporter` and **fuzzed** (cgltf is a C parser on mod
  data); embedded images use our `codec/image` (PNG, JPEG), not a second decoder.
- Imports: meshes (positions, normals, tangents if present, UV sets, vertex colours), materials
  (base colour, metallic-roughness, normal, emissive, alpha mode, double sided, `KHR_materials_emissive_strength`; mapped to the engine's current material model, not
  more), skins and skeletons, animation clips (translation, rotation, scale channels,
  sampled to our clip format), named nodes (empties become **attachment points**: wheel centres,
  door hinges, light positions, connectors, so a vehicle model can carry them).
- Import settings live in a `<model>.import.toml` next to the `.glb` (scale, up axis, which
  nodes are collision, LOD names such as `_lod1`, animation clip rename and range). **The source
  `.glb` stays in the project** and is reimported when it changes (file watcher), keeping the
  mapping of assigned lights and doors by node name.
- Units: glTF metres to engine units by one scale (50 units per metre, derived from the manual's
  12.5 px per metre and the 2048-unit chunk of 512 px **likely**; confirm in phase 5).
- Legacy `.v3o` models are decoded by the legacy codec into the same `model::Mesh` and shown
  through the same path; there is no `.v3o` writer, so editing one means "convert to glTF"
  (export to `.glb` from the model: a small writer in `bake`, so old models become editable in Blender).

### 3.6 Terrain system changes (render and sim)

Today: a legacy `model::Heightfield` (513×513 u16 samples, 64-unit cells, 16×16 chunks of 32×32
cells) plus one floor texture per chunk (`build_terrain` in `render/terrain.hpp`). Changes:

- **`model::Terrain`** replaces the monolithic heightfield: a grid of chunks, each
  `{heights u16[n*n], hole mask, splat weights (up to 8 layers), optional colour tile}`; map level
  `{cell_size, chunk_cells, height_scale, height_offset, layer palette}`. The legacy import fills it
  1:1 (chunk 32×32 cells, one 512² colour tile per chunk from the converted `.eft`), so **legacy maps
  look identical** and the old path is a special case, not a second system.
- **Rendering**: per chunk a mesh built from heights on a loader thread (as now), **3 LODs**
  (32², 16², 8² cells) with skirt or stitching rows so no cracks; hole cells are skipped in the
  index buffer. Material: splat blend of up to 8 layers from texture arrays (albedo and
  normal, tiled, plus the optional colour tile modulated as a macro colour); a per-chunk
  layer limit of 4 on the cheap path and 8 on High. Shadows, lights and decals keep working
  through the existing terrain height queries (`terrain_height` becomes a chunk lookup).
- **Budget** (*target*): terrain at most **0.4 ms GPU** at 1440p with a typical view; at most 150k visible terrain triangles;
  terrain CPU (cull plus draw recording) at most **0.1 ms**; a visible chunk's LOD picked by
  projected size; no per-frame allocations; chunk mesh build at most 2 ms on a worker and
  upload at most 1 ms of the main thread per frame (the streaming budget).
- **Sim**: the walk grid (64-unit cells; slope and height) and the road graph are built **per
  chunk** from the heights, areas and network, so a chunk change rebuilds only its cells and its
  borders. The sim keeps its *logical* world for the whole map (positions of people and
  vehicles, fire state), which is cheap, and keeps collision geometry (Jolt terrain shape) only
  near activity (streamed with the chunks). Holes are not walkable and not drivable.
- **Editor**: a terrain brush changes the document's heights and marks the touched chunks dirty;
  the renderer re-uploads those chunks only (height texture or vertex buffer slice).
- **Legacy floors that do not convert** (broken `.eft`, a `Maps/empty.v3d` template terrain):
  the floor mesh is imported as a static mesh object, the heightfield is sampled from it by
  ray casts so the sim still has ground height, and the import report says so.

### 3.7 Streaming of map chunks

- **Residency states** per chunk: `Unloaded → Loading → Ready → Resident → Evicting`. A ring of
  chunks around the camera (game: around the camera and any selected unit; editor: around the
  camera and the chunks being edited) is kept loaded; **load radius** and **unload radius**
  differ (hysteresis) so a camera on a border does not thrash. Defaults: 8 chunks (330 m) for
  full detail, 24 chunks of coarse LOD, tuned by measurement.
- **Loading** reads the chunk's byte range from `.oemap`, decodes on a worker (inflate,
  mesh build, texture decode), then hands GPU upload to the main thread under a per-frame budget
  (about 1 ms). Prototypes and meshes are shared and ref-counted across chunks; a prototype used
  by nothing resident is evicted by LRU.
- **Placeholders**: a chunk not yet ready is drawn from the map's low-res **overview** (one
  small mesh and colour for the whole map, baked), so there is never a hole in the world.
- **The sim does not stream its logic**: persons, vehicles and fires exist for the whole map
  in light form; only render and physics data stream. (A "dormant" sim far from any player is a
  later optimisation, open question 7.)
- **Editor**: the same system plus "force load" for dirty chunks and an **overview** mode that
  shows every chunk at the coarsest level, with a chunk grid overlay and each chunk's state
  (empty, dirty, broken). Editing a chunk loads its neighbours.
- **Network**: clients stream the same baked chunks locally; the server replicates objects, not
  terrain ([multiplayer.md](multiplayer.md)).
- Memory *target*: resident chunk data for a 4 km square map at most about 1.5 GB at High.

### 3.8 Missions: node graph on OEEvent, OETimer and OEData

(Built on E5 and E6 of [script-extensions-plan.md](script-extensions-plan.md), plus E1 OEData and
E4 OEQuery.)

- **Document**: `*.oemission.toml`, nodes and links as small blocks with ids, a position for the
  canvas, and a comment per node. One graph can hold several **flows**.
- **Node kinds**:
  - *Events (flow start)*: map start, timer (`OETimer::After/Every`, random interval), engine
    event (`FireStarted`, `FireExtinguished`, `Arrived`, `EnteredArea`, `Died`, ...) with a
    filter (object, tag, area), custom event (`OEEvent::Raise`), player joined.
  - *Conditions*: compare an OEData value, mission counter (the original's list of counters,
    see editor-manual.md), tag present, query result (`OEQuery`: any vehicle of a tag in an
    area), random chance, all / any / not.
  - *Actions*: ignite or extinguish, spawn a prototype or prefab at a point, set or add OEData,
    start or cancel a timer, raise an event, show a message or objective, win or lose,
    play a sound, move the camera, switch lights or spawn points, enable a flow, call a named
    **script function** (the escape hatch).
  - *Flow*: sequence, branch, delay, parallel, wait for event, loop with limit, end.
- **Run natively**: the bake compiles a graph to a flat table of nodes (indices, no names). At map
  start a `MissionRunner` in the sim registers only the subscriptions and timers its start nodes
  need through the same OEEvent and OETimer mechanisms scripts use, so graphs and scripts see
  the same events in the same order, are replicated the same way (server only), and cost
  nothing while idle. Runaway loops hit the depth and per-tick limits of E6.
- **Debugging**: in Play, the editor can show which flows are running and highlight the active
  nodes (needs a small debug channel from the game; phase 13 optional step).
- **Mixed use**: a map can have graphs and scripts; both can raise and react to the same custom events.

### 3.9 Play button

1. Save dirty documents, run the validator (errors stop it, warnings do not).
2. Incremental bake into `<project>/.oe-bake/` (3.4).
3. Start the **game executable** as a child process with `--mod-dir <project> --bake-dir ...
   --map <map> [--camera x,y,z]` (until `openemery` exists this is `oe-viewer --sim`; the launcher
   is one setting). Its log goes into the editor's Console panel; Stop kills the child; a restart
   after changes is one click ("Play again").
4. The game runs the same loader as a release (baked first), so a mistake in baking shows up in the editor
   workflow, not at the player.

## 4. UI design

**Rule for every panel and dialog (maintainer, 2026-12-16): it must fit a 13-inch laptop.**

- Labels, buttons and headers are **one to three words**. No sentences or explanations on screen.
- Every explanation is a **hover tooltip**, or a small "(?)" mark with one.
- **Compact:** a narrow panel never cuts text off or scrolls sideways; rows wrap, long names end in
  "..." with the full name in the tooltip. Long lists have collapsing sections and a search box,
  and controls used often are above them.
- Whatever can be removed has a visible **remove button** as well as the key and the right-click menu.
- It works with a **touchpad** and without a forward-Delete key.
- **Check:** a screenshot at 1470×956 (MacBook Air 13").

**Rule: Blender-like UX (maintainer, 2026-12-16), for every phase.** The maintainer knows Blender;
where the editor and Blender differ, Blender wins. What is built is in [editor.md](editor.md).

- A **navigation gizmo** at the viewport's top right: click an axis for its view (again: the other
  side), drag to orbit; small buttons for zoom, pan, perspective/orthographic and frame selected.
- **Orthographic** views: an axis view switches to it, orbiting switches back, a toggle does both.
  Picking, gizmos, snapping, a grid per view and previews work in it.
- **View keys:** numpad 1, 3, 7 (Ctrl: opposite), 5, `.`; an "emulate numpad" preference, on by
  default on macOS; the same entries in the View menu.
- **Transforms:** G, R, S with X/Y/Z (Shift: exclude), typed numbers, Enter or click, Esc or right
  click; Shift+D, A, Alt+A, H, Alt+H, X, N. In every editor that has something to move, one undo
  step each.
- **Touchpad:** two fingers orbit, Shift pans, pinch or Ctrl zooms. Nothing needs a middle button or
  a right drag. A tap never moves anything; handles are large enough to tap.

### 4.1 Layout (dockable, saved per user, dark theme)

| Panel | Shows |
|---|---|
| **Viewport** (1 to 4, perspective or top; each its own camera and shading) | The scene rendered by the engine; gizmos; selection outline; grid; chunk grid; light, fire, route, area and path overlays (layer toggles = the original's Hide/Show); snap and view options in its toolbar; time-of-day, rain and fog preview |
| **Outliner** | All placed things of the map as a tree: by chunk, by class, by group (prefab) or by layer; search; filter by prototype, tag, class; click selects, double click frames; visibility and lock toggles |
| **Inspector** | The selection: transform with numeric fields, prototype (with "go to"), instance overrides with source labels, tags and OEData, lights, paths, traits; multi-selection shows shared fields |
| **Asset browser** | Mod and base game assets by folder; thumbnails; search; filters by type and tag; "where used"; drag into the viewport to place; right click: import, clone, create variant, rename (updates references), show in file manager |
| **Prototype editor** (tab) | A model viewport, hierarchy of parts, the class inspector (vehicle: doors, seats, crew, equipment, connectors, physics, commands, upgrades; person: traits, clips; house: doors, interior, fire objects) |
| **Lights editor** (tab) | Model viewport with coronas and polygons as handles, light list, pattern timeline (one row per track, steps as cells, play head), beacon table, live preview of day, night and fog |
| **Mission graph** (tab) | Node canvas, node palette, variables and objectives, a properties strip |
| **Terrain tools** | Brush (raise, lower, smooth, flatten, level, noise, stamp, paint layer, holes), size, strength, falloff, mask, layer palette |
| **Network tools** | Road, lane, junction, crossing, signal, parking, path, spawn and stop tools and their properties; connectivity check |
| **Problems** | Validator results with click-to-select; bake errors |
| **Console / Log** | Editor log, game log while playing, a command line for editor commands |
| **History** | The undo stack with labels; click to go back to any point |
| **Project** | Mod info, maps, packs, version; settings |
| **Debug HUD** | The existing HUD panels (D-086) are available in the editor too, for performance statistics |

### 4.2 Hotkeys (default "Modern" preset; a "Classic" preset keeps the original's function keys)

| Keys | Action |
|---|---|
| G / R / S | Grab, rotate, scale (the rule above) |
| Q / W / E | Select / move / rotate tool; T rect or terrain context tool |
| Ctrl+Z, Ctrl+Y or Ctrl+Shift+Z | Undo, redo |
| Ctrl+C, Ctrl+V, Ctrl+D, Shift+D | Copy, paste, duplicate, duplicate and grab (copy and paste work between maps and open editors) |
| X, Delete, Backspace | Delete |
| Ctrl+S, Ctrl+Shift+S | Save, save all |
| Period, F or numpad `.`; Home | Frame selection; frame all |
| Shift+` or Shift+F | Fly camera (WASD, Q/E). Mouse as Blender: middle orbits, Shift pans, Ctrl or the wheel zooms (D-107) |
| Comma; Shift+Tab | Local or world space; grid snap (Ctrl while moving turns it round) |
| Shift+S or End | Drop selection to the surface (surface snapping) |
| H / Alt+H | Hide / unhide selection; L locks |
| Ctrl+G / Ctrl+Shift+G | Group (prefab), ungroup |
| Space | Open the quick-search palette (assets, objects, commands) |
| F5 | Play (save, bake, launch the game); Shift+F5 stop |
| F12 | Debug HUD |
| Classic preset: F1..F9, Shift+F-keys | The original's modes (scene, terrain, triggers, ...) |

### 4.3 Workflows

**Create a mod.**
1. File > New Mod: name, id (checked: letters, digits, `_`), author, version 0.1.0.
2. The editor makes `mod.toml`, the folders and a first empty map (flat terrain, one chunk) and a `.gitignore`.
3. The mod opens in the Project panel; the base game is mounted read-only below it.

**Import a legacy map.**
1. File > Import > Legacy map; pick `.e4m` (the game folder or `reference/mods/<mod>/Maps`).
2. The importer shows a report: counts, what converted (terrain, floor tiles, objects, areas,
   paths) and what did not (with a reason); the map opens as a new native map in the project. Original names and ids stay as `legacy_id`.
3. Any prototype or asset the map needs that lives in a legacy mod can be imported too ("Import
   referenced prototypes"): they stay references (`legacy:`) unless the user converts them.

**Place props.**
1. Open the asset browser, search "bench", filter Objects.
2. Drag it into the viewport: a ghost follows the surface; click places, Shift keeps placing,
   Esc stops; `R` rotates the ghost in steps; the inspector shows the new instance.
3. Select several, use the gizmo, numeric fields, align and distribute, surface snap (End).
   Ctrl+Z undoes any of it.

**Draw a road.**
1. Network tools > Road. Click points along the terrain; the road follows the surface, with a
   preview of lanes (right-hand traffic), lane count and width in the tool options.
2. Ending on another road creates a junction; the tool adds crossings and traffic lights as
   options; parking bays and pedestrian paths are drawn the same way.
3. Check connectivity: the Problems panel lists islands; the walk grid and road graph preview
   draws the sim's actual result.

**Make a vehicle variant with a new light pattern.**
1. Asset browser: right click the fire engine > Create variant: a new prototype with `extends`.
2. Open it; in the inspector change the livery texture (an override, shown in blue).
3. Lights editor: select the roof bar, add a pattern "stage 3", draw tracks on the timeline
   (click steps), set step length and "flash in phase"; Preview plays it on the model, day or night.
4. Save; the base prototype is unchanged; changing the base later still reaches the variant.

**Build a callout node graph.**
1. New mission graph "callouts". Add a *Timer* event node (random 10 to 20 minutes).
2. Condition: no incident active (OEData `incident.active == 0`).
3. Actions: pick a point tagged `house_fire_site` (query), ignite, raise event `Callout.Start`,
   set `incident.active = 1`.
4. A second flow: on `FireExtinguished` for that object: set `incident.active = 0`, add score.
5. Link nodes, run the validator (unconnected pins, unknown tags), Play to try.

**Play test.** F5: the status line shows Saving, Baking, Launching; the game opens on the map; the
log streams into the Console; close the game or press Shift+F5; edit; F5 again.

**Publish.**
1. Project > Pack: validator must be clean (errors stop).
2. The packer bakes everything, then collects **only files reachable from the mod's maps,
   prototypes and scripts** (a use graph from the asset database), excludes anything that came from
   the original game or other mods, and writes `dist/<mod-id>-<version>.zip`.
3. A report lists what is in the zip, what was left out and why, and the size; the mod's version is
   incremented on request.

## 5. Phases

Priority update (maintainer, 2026-12-19). Stabilize native saving and area editing, then
finish native loading, validation and baking. **Vehicle authoring is in progress**. Play stays
deferred. Unit, model, map and object creation take priority over launching the game.
The numbers below are persistent references, not a strict implementation order.

### Native authoring defaults

Preserve old assets and behaviour on import. Design native tools around the creator's
task. Keep legacy packing, numeric codes and arbitrary size limits inside compatibility
paths wherever possible. Use named controls and reusable references in the editor.

For example, the native minimap should have an adjustable resolution and fill its
image with the selected map extent at its original aspect ratio. Use the same extent
for markers and click navigation. Keep padded 256 × 256 pictures readable for old maps.
New renders fill the terrain extent at a selectable resolution (256 to 2048 pixels).

### Vehicle authoring acceptance criteria (phase 6)

- Import the entire vehicle from either a legacy or a native prototype. Save to native
  only. Compare the resolved tree before and after reopening, including unknown properties,
  ordering, ids, child transforms, commands, wheels, doors, superstructures, lights,
  sirens, animations, physics, crew and equipment. Keep native variants editable as
  overrides. Diagnose missing dependencies by path without silently dropping records.
- A child is a reusable prototype. Place it in local space, preview it on the vehicle,
  edit its source once and see the change on every referencing vehicle. Allow more
  than one instance of a child, including nested assemblies. Preserve legacy activation
  rules. Diagnose cycles and missing children without losing the parent.
- An active child contributes its own lights, flash patterns, sirens, doors and other
  equipment to the parent vehicle. Scope local ids by attachment so two identical bars
  cannot overwrite one another. Keep control on the vehicle through server commands.
  Detaching or disabling a child must stop its effects and remove its controls.
- Acceptance scene: attach the same lightbar twice on one vehicle and once on another,
  plus a compartment with a working door. Exercise lights, sirens and door operation,
  undo, redo, save, reopen and bake. Verify separate vehicle state and shared edits.
  Repeat the import and export checks over vehicles from the base game, BFERF and KH.

The current asset loader collects child meshes and lamps up to depth four. It takes the
native sequencer setup and collision shapes from the root. The [prototype inspectors](editor.md#prototype-editing)
cover vehicles, persons, houses, objects and particles, including clip, physics and fire settings.
Full child behaviour, placed crew and equipment slots, animated glTF and live physics testing remain open.

| # | Phase | Done when | Needs |
|---|---|---|---|
| 0a ✅ | **Shell** (done, run on macOS, Windows and Linux; [editor.md](editor.md)): `apps/oe-editor`, ImGui docking branch, dark theme, saved layout, render targets as viewports (drivers), fly and orbit camera, hotkey system, preferences, crash log | `oe-editor` opens on all three systems with docking panels and a viewport showing a legacy `.v3o` with a camera; layout survives a restart | D-086 |
| 0b ✅ | **Document core** (done, run on macOS and Windows; [editor.md](editor.md)) (`oe::editor`): Document, Command, CommandStack with transactions, merge and spill, Selection, dirty tracking, autosave and recovery skeleton | Unit tests: random command sequences undo to the exact start state; 100k steps under the memory cap; recovery replays a journal; ASan clean | 0a not needed (no UI) |
| 0c ✅ | **Project and assets** (done, run on macOS and Windows; [editor.md](editor.md)): mod project create and open, `mod.toml`, folder layout, asset database with cache, asset browser (search, thumbnails, filters, "where used"), VFS overlay of mod over base | A new mod is created, the browser lists base and mod assets with thumbnails, search of 10k assets under 50 ms. "Rename updates references" moved to phase 2: it needs native files, legacy ones are read only | 0a |
| 0d ✅ | **Legacy map view** (done, run on macOS and Windows; [editor.md](editor.md)): import a legacy `.e4m` into an in-memory `MapDocument`; outliner; picking and selection; frame; layer toggles | KH `freeplay` opens, is orbited at the *target* frame time, every object can be picked and listed; no crash on any map of base, BFERF, KH | 0a, 0b, 0c |
| 1 | **Map placement:** place from the asset browser, gizmos, numeric transforms, surface snapping, grid, rulers, align and distribute, copy, paste, duplicate, delete, groups, lock and hide, inspector with overrides; day, night and weather preview | A scene is built, edited and fully undone and redone in KH `freeplay` with 17.8k instances without frame drops over the *target*; keyboard-only workflow possible | 0d |
| 2 ✅ | **Native text format and save** (done, run on macOS; [formats/native-map.md](formats/native-map.md), D-106): `codec/native` (toml++, canonical writer, schema versions with upgrade tests), map folder layout, chunks, heights and floor tiles (legacy import converted 1:1), stable ids, atomic save, autosave in use | Import KH `freeplay`, save, reload: identical model (hash test); saving twice is byte-identical; a moved object changes one chunk file; an upgrade test from schema 1 to the current; renaming an asset in the browser updates the references in native files; New mod makes a first empty map | 1; decision on toml++ |
| 3 ◐ | **Bake and load** ([version 1](formats/baked.md), 2026-12-19). File menu, worker, Problems panel, CLI, block reuse, manifest, native and baked maps and resolved prototypes. KH screenshot and roads match. Still planned: automatic source cache, flat runtime arrays, precomputed navigation, streaming and performance targets | The game plays the baked KH `freeplay` as the legacy one (screenshot and sim bench equal); load time at or under the legacy 2.4 s; one-chunk change rebakes in under 1 s | 2 |
| 4 ◐ | **Map areas and properties (parity)** (built 2026-12-17, in four steps; unit tests passed on Linux, [editor.md](editor.md) "Map areas, points and properties", D-119): all kinds drawn Blender-style (click adds a point, Enter or the first point closes, G moves, X and Backspace delete, batch select), entries, exits and cameras, the properties panel, boundaries, scoring table and mission conditions as plain forms, the map picture (render, touch up, import). **Added 2026-12-19:** minimap DDS bake and live surface redraw. **Left:** verify the original scoring and weather fields; the node-graph mission editor reads the conditions later. Original text: triggers, virtual objects, liquids, ambient polygons, detail polygons, decals, waiting, stopping, bridge points, spawn points, burning objects, entries and exits, boundaries, scoring table, mission conditions, camera locations, map properties, in-game map picture generator | Every item the manual lists can be created, edited, saved and baked; a legacy map round-trips through import and the game with no change in behaviour (sim tests) | 3 |
| 5 ◐ | **Native prototypes, inheritance and glTF import** (D-116). **Built:** a "Create variant" button in the property list; `.oeproto.toml` ([formats/native-prototype.md](formats/native-prototype.md)): the whole `.e4p` tree, lamps and light setup; opening a legacy prototype converts it, so every lamp is editable and deletable; saving writes the native file beside the `.e4p` (also into a legacy mod); the native file wins in the game, viewer and server (the part of phase 3 that prototypes need: read from source or a resolved bake); `extends` with overrides, source labels (`own`, `base`) and Reset in the inspector; round-trip tests on every prototype of base game and KH; **glTF** (D-118): cgltf wrapped in `codec/gltf`, static meshes with materials, textures, node transforms and attachment points, `.import.toml`, loaded by the asset loader wherever a `.v3o` is, `oe-tool glb-export` and `glb-check`, byte-flip and truncation tests. **Left:** skins and animations of glTF, `.oemesh` bake, live reimport and the import UI, export of skinned models, a libFuzzer/ASan run | A Blender model imports with materials and an animation and is placed in a map and played; a variant changes with its base; fuzzing of glTF input finds no crash | 3 (the prototype part needed only the loader) |
| 6 | **Prototype editor, vehicles** (maintainer's answers, 2026-12-17: doors, seats, exits and equipment slots are **placed in the 3D view**, click to add and G to move, with their numbers in the inspector; **commands** are picked from a searchable list of every command script, with icons, drag to reorder, and a missing script flagged; **test-driving** in the editor waits for play-in-editor, phase 16): vehicle class inspector (model, doors, seats and crew, equipment, connectors, speed and physics, commands, upgrades), model attachment points, physics shape editor | A KH vehicle is rebuilt as a native variant and drives, loads crew and uses its commands in the game like the legacy one | 5 |
| 7 | **Prototype editor, persons, animations, fire and damage:** traits, clip assignment and preview, fire objects and materials, damage models | A person with a glTF model and clips and a house with fire objects behave in a map and a fire test (`oe-sim fire-line`) like the legacy ones | 5 |
| 8a | **Light editor for current vehicles** (moved up, maintainer 2026-12-16: built right after phase 1, before phase 2): groups with priorities, step sequencer (steps per minute, step count, on/off per step, head and tail wig-wag rows), rotating beacons (speed, sweep, freeze angle, cone, colour, range, shape preset), placing and moving coronas, lit polygons, radiation and beacons on the model, always-running pattern preview, day, night and fog preview, one-click legacy conversion; reads and writes the vehicle's `.oelights.toml` (docs/presentation.md "Step 8 spec") with undo | A KH vehicle gets stage 1-3 and a traffic advisor with a beacon built visually, saved, and plays in the viewer identically to the preview; a vehicle without a sidecar is unchanged | 1; lights step 8 built |
| 8b | **Emissive surfaces:** pick meshes or materials of a glTF model or a separate light-head glTF as surfaces that follow a light (docs/presentation.md "Emissive surfaces from glTF models") | A KH light bar modelled in Blender glows with its pattern, hidden when off, its polygon hidden and corona kept | 5, 8a |
| 9 | **Terrain:** `model::Terrain`, splat layers, holes, LODs, brushes (raise, lower, smooth, flatten, level, noise, paint, holes), masks, heightmap import, layer palette, legacy floor conversion with fallback to static mesh | A new map is sculpted and painted; terrain stays within the budgets (section 3.6) on KH-sized maps; sim walk grid follows holes and slopes | 3 |
| 10 | **Chunk streaming and large maps:** residency ring, overview, budgets, editor overview mode, bake chunk table use | A map four times the original area flies at the *target* frame time, memory within budget, no hitches above 8 ms from loading | 9 |
| 11 | **Roads and traffic network:** road, lane, junction, crossing, signal, parking, path tools; builds road graph and walk grid; legacy paths and streets import and keep their names | A road network drawn from nothing carries NPC traffic and pedestrians in the sim; KH's imported network passes the same `oe-sim roads` checks | 4, 9 |
| 12 | **Prefabs and bulk placement:** prefab documents, nested, variant overrides, scatter brush with seed, copy and paste between maps, snapping to prefab sockets | A street block is made once as a prefab and placed 20 times; scatter fills a park; paste from another open map keeps references | 1, 5 |
| 13 | **Mission node graph:** document, canvas (imgui node canvas spike decides library or own), node kinds, compile to flat program, `MissionRunner`, validation | A callout flow runs in the game with the same behaviour as the equivalent script; zero cost while idle; undo works on graph edits | E5, E6, E1, E4 built; 3 |
| 14 | **Play button:** save, validate, bake, launch the game on the map or mod, log into the Console, restart | One key press from edit to playing, under the *target* time; errors shown, not hidden | 3 |
| 15 | **Pack and publish:** use graph, release zip with baked output and only used files, exclusion of original data, report, version bump | The KH mod packs to a zip that a clean game folder plays; the zip contains nothing unused or from the base game | 3, 14 |
| 16 | **Play-in-editor:** a sim built from a snapshot of the document inside the editor, live viewport, stop returns the document unchanged | Pressing play in the viewport runs the map; stop restores the editing state exactly; no document change leaks from the sim | 14, sim public API |

Notes: phases 0b and 2 are the riskiest to get wrong because everything else sits on them; the
docs of the formats (`docs/formats/native-*.md`) are written in the same change as their code,
as the project rules say. A "Modder guide for oe-editor" is written when 15 is done.

## 6. Performance and stability targets (*targets*, to be measured and moved to performance.md)

Machines: maintainer's MacBook (Apple M4, 16 GB, Metal) and Windows (Ryzen 7 5700X, GTX 1070).

| What | Target |
|---|---|
| Editor frame, KH `freeplay` (17.8k instances) at 1440p, High shadows off, idle UI | at least 100 fps (10 ms); editor's own CPU cost over the viewer at most 1 ms (UI, picking, gizmos) |
| Frame with all panels open and a 20k-row outliner | still under 16.6 ms; lists are virtualized |
| Pick under the cursor | at most 0.5 ms |
| One edit command (move, paste of 100) | at most 2 ms of main thread; terrain dab at most 4 ms |
| Open KH `freeplay` from native text, first time | at most 4 s (it builds a cache); from a bake or the cache: at most 2 s (legacy: 2.4 s) |
| Open the project (asset database from cache) | at most 1 s for 20k assets; first scan runs in the background |
| Save after one change | at most 100 ms (only dirty chunk files); "Save all" of KH `freeplay` at most 1.5 s |
| Autosave | no frame over 8 ms (worker thread; snapshot copy cheap) |
| Bake: one chunk change | at most 1 s; whole KH map at most 20 s (without the light bake); no change: at most 0.2 s |
| Memory, KH `freeplay` in the editor | not above the viewer's today (6.1 GB Debug is an open game issue, performance.md); aim at most 4 GB Release |
| Undo | 1 GB in memory, spill to disk beyond; undo of any step at most 50 ms |
| Terrain and streaming | budgets of 3.6 and 3.7 |

Stability rules:

- **Bad mod data never crashes the editor**: native and legacy codecs return `Result`, use
  `ByteReader`, are tested on truncated and corrupted input and fuzzed (TOML load, glTF, PNG
  16-bit, baked chunks). A broken file loads as a **broken placeholder** with a Problems entry,
  **and is never overwritten by a save** (the editor keeps its text and writes a `.broken` copy
  if the user insists).
- Atomic writes, a lock file against two editors on one project, a clean message for a newer schema.
- Each phase's tests run under the `asan` preset; a "stress" test applies thousands of random
  commands with undo and redo and compares hashes.
- Cross-platform text: UTF-8, `\n`, shortest round-trip floats, case-sensitive ids checked against
  case-insensitive file systems (the game's VFS is case-insensitive).
- Editor crash: a handler writes a report and the recovery data is already on disk.

## 7. Risks and open questions

### Risks

| Risk | What helps |
|---|---|
| ImGui docking is on a separate branch (`docking`), not the pinned v1.92.9 on master | A dependency decision: pin a docking tag; the debug HUD must still build with it; the viewer keeps working (phase 0a first task) |
| Render-to-texture viewports through the SDL_GPU backend, plus gizmo and picking, may need driver work | A one-day spike inside phase 0a before anything else; fallback: draw the scene straight into the swapchain with a viewport rect behind a transparent central dock node |
| The native prototype schema must cover **every field** of `.e4p` and scripts read them | Derive the schema from `model::prototype_data`; a conversion test legacy → native → bake → same sim behaviour on all 10,500 prototypes |
| Two terrain representations (legacy, new) double the bugs | One `model::Terrain`; legacy is a loader, not a renderer path (3.6) |
| Hard-coded coordinates or sizes in mod scripts (32,768 units) | Keep the legacy coordinate system, test KH scripts on a bigger map |
| Bake determinism and cross-platform float text | `std::to_chars`, no locale; byte-identical tests on all three compilers |
| Mission graph vs script semantics drift | The graph compiles to the same OEEvent/OETimer calls scripts use; tests run a graph and a script and compare event logs |
| Texture compression for KTX2 needs an encoder (a new dependency) | Ship PNG-in-bake first; own decision later |
| Node canvas library (imnodes or imgui-node-editor) may not fit the pinned ImGui | A short spike in phase 13; fallback is an own canvas (about 600 lines on `ImDrawList`) |
| Scope: this is the biggest milestone | Phases are independent after 3; KH needs 0–3, 5–8, 13 first; terrain and streaming (9, 10) can wait until a map needs them |
| Original game data must never enter a pack | Import records `origin`; the packer excludes anything with origin `base` and warns on files with unknown origin |
| Gizmo library (ImGuizmo, MIT) fit with docking | Evaluate in phase 1; an own gizmo is about 400 lines |

### Maintainer answers (2026-12-16)

These settle the former open questions and override the plan where they differ.

1. **Map size:** the assumed design limit of 128×128 chunks (about 5 km square) with 4 km as the
   first real test is right.
2. **KH moves fully to the native format.** Its legacy `.e4m` maps are retired once imported, so the
   legacy import (phases 2 and 4) must be exact: every object, area, path and property survives.
3. **Packed mods contain baked binaries only,** with an option to include the text sources.
4. **Mods may reference the base game** (`extends = "base:..."`, `base:` textures); a pack never
   contains base-game data.
5. **Play launches `oe-viewer --sim`** until the `openemery` executable exists.
6. **Publish is a zip on disk** for now: no upload site or workshop.
7. **Far-away simulation goes to a lower level of detail, never stops.** Logic keeps running
   everywhere: units keep moving along their routes, callouts progress, fires grow and spread,
   casualties' health drains. What drops for far chunks is detail: no animation, no per-step
   collision or walk-grid steering (units advance along the route at their speed), coarser fire
   cells and a slower update rate (for example every few ticks with the elapsed time), no
   particles or sound. A far unit must arrive at the same time and a far fire must reach the same
   size as at full detail, within a stated tolerance, so the player never sees a difference when the
   camera arrives. This is a sim design task of its own (sim LOD), needed with phase 10.
