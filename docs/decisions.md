# Decision log

Newest first. Each entry: decision, reason, rejected alternatives. Change a
decision by adding a new entry that supersedes the old one; don't edit history.

## D-024 — 2026-12-14 — NPC traffic from spawn points; stuck NPC vehicles are removed
Traffic is made by the map's spawn points (typed as `model::MapSpawnSettings`), which
the simulation runs itself (`SimSetup::traffic`): spawned objects follow their path
and are removed at its end. Parked vehicles never drive. NPC vehicles that stand 30 s
while following a path (spawned or placed, never owned by a player) are removed.
Vehicle sizes come from the prototypes' models, read by
`codec::legacy::vehicle_sizes` and handed in as a table.
- **Why.** The maintainer: vehicles come from spawners, parked vehicles never start
  driving, stuck NPC vehicles should be removed but never the player's. Spawning in
  the simulation keeps it deterministic and the same for every client; views follow
  the snapshot's list of traffic alive.
- **Rejected.** Sending parked vehicles to random destinations (the first traffic
  test: wrong, and it jammed). Spawning from the viewer (not replayable, not
  networked). Computing sizes in `sim` (it would need the legacy model format).

## D-023 — 2026-12-14 — Typed street widths, path modes and terrain types
`model::MapEntity` gains `widths` (streets: one value per point, as stored) and
`path_mode` (paths); the `.e4m` codec reads and writes them instead of keeping them as
hex in `extra` (round trips stay byte-exact). `model::TerrainTypes` holds
`Specs/terrain.xml` (speed factor per type and mover class, `MoverClass` numbered as
the legacy `TerrainClass`), read by `codec::legacy::read_terrain_types`.
- **Why.** The simulation needs them; code outside `codec/legacy/` must not parse
  legacy bytes. Whether the stored street width is half or full is decided in one
  function, `sim::street_half_width()`, so a correction is one line.
- **Rejected.** Reading them in `sim` from `extra` (legacy knowledge outside codecs).

## D-019 — 2026-12-14 — Navigation: a road graph for vehicles, a terrain grid for people (first step)
Vehicles route on a graph built from the map's streets (A*); people on a grid of
64-unit cells typed from the area grid, the map's areas and the streets (A* with
line-of-sight smoothing). Aircraft fly straight. Details in [sim.md](sim.md).
- **Why.** The original's vehicles follow streets and people walk over terrain and
  around obstacles (maintainer, [legacy/engine.md](legacy/engine.md)). The streets are
  in the map; a grid from data we can already read gives working movement now. Both
  searches reuse buffers: no allocation per search, about 0.02 ms per route on KH.
- **Rejected for now.** A navigation mesh right away (needs object footprints and
  a mesh builder; planned next, see sim.md); flow fields (good for many units to one
  goal, but each unit has its own goal here).
- **Consequences.** People walk through buildings until object footprints and the
  mesh come. The road graph ignores barricades and gates (open question).
- **Vehicle traffic (same day, after watching KH).** Vehicles collide (capsule
  bodies), queue single file, pass only parked vehicles, back up out of tight turns,
  and take junctions one at a time (an all-way stop). Last resort against gridlock:
  a vehicle jammed for 8 s passes through the one driving vehicle in its way.
  **Why:** the first version piled cars into heaps at junctions and spun them in
  circles round unreachable points. **Rejected for now:** traffic lights and right
  of way (how the original does it is an open question), and full local avoidance
  (planned with the navigation mesh).

## D-018 — 2026-12-14 — Commands: a variant of plain structs with a binary encoding; legacy action queues
`sim::Command` is a `std::variant` of small structs naming objects by `ObjectId`,
sent with the issuing player (`CommandMessage`). `encode`/`decode` write a compact
little-endian form (type byte, issuer, fields in order); decoding refuses unknown
types, out-of-range enums, non-finite numbers, oversized strings and lists, and
truncation. Movers keep legacy-style action queues filled in the legacy
`ActionInsertMode`s.
- **Why.** One protocol for UI, scripts, AI, network and replays (architecture). The
  variant gives exhaustive handling at compile time; the field lists are written
  once for both directions, so encoding and decoding cannot disagree. Legacy scripts
  map onto the queues directly (`PushActionMove` with an insert mode).
- **Rejected.** Virtual command classes (allocation per command, no exhaustiveness
  check); a schema compiler such as protobuf or flatbuffers (a dependency and a
  build step for a few dozen small structs; can come later if the protocol must be
  read by other programs).

## D-017 — 2026-12-14 — Simulation core: flat arrays, stable ids, 20 Hz fixed tick on its own thread
`src/sim` keeps objects in flat arrays (structure of arrays) found through a hash map
from a stable 32-bit `ObjectId` (map ids kept; new objects get the next id). Moving
objects have a `Mover`, sorted by id. `Simulation::tick()` runs at a fixed 20 Hz;
`SimRunner` runs it on a thread of its own and publishes immutable snapshots from a
reused pool; the renderer interpolates between the last two.
- **Why.** Determinism and replays need a fixed step; 20 Hz is the low end of the
  20–30 Hz target and leaves 50 ms per tick (the movement of KH's 1,672 movers costs
  0.2 ms). Snapshots let the renderer read without locks while the next tick runs.
  Sorted ids make snapshots comparable in one pass. Flat arrays keep the hot loops
  cache-friendly without a library.
- **Rejected for now.** An ECS library (EnTT, named as an option in
  architecture.md): the first systems are few and the layout is easy to move to one
  later; adding a dependency is its own decision. Locking the world for the
  renderer (stalls both sides).
- **Consequences.** `sim` depends only on `core` and `model`. Systems such as fire,
  physics and scripts plug into `tick()` later; parallel systems come with the job
  system.

## D-016 — 2026-12-14 — Sun shadows: a run-time cache of static shadows plus a per-frame dynamic layer
Design and answers to the maintainer's questions in [shadows.md](shadows.md).
- **Decision.** Static shadows are rendered at run time into a cache and kept until
  something changes; nothing is baked into files. The cache is a clipmap of square,
  world-aligned windows around the camera's focus (High: six 2048² levels, level 0 is
  31 m with 1.5 cm texels, the last covers the map; Low: five 1024² levels), addressed
  toroidally, so camera movement renders only newly exposed tiles. Static changes
  invalidate the tiles under the caster's shadow; a sun change (quantized to 0.5° or 1°)
  is baked into a second copy over several frames within a tile budget, then
  cross-faded. Moving casters (vehicles, people, anything skinned) are drawn every frame
  into a separate dynamic layer with the same windows, culled per level to where their
  shadows can be seen; the shader takes the darker of the two layers.
- **Why.** Most of a map is static and the sun moves slowly, so a cache turns the
  heaviest pass into a one-off cost, frees the per-frame budget for higher resolution
  and softer filtering, and gives stable (world-locked) texels. Measured on KH freeplay:
  see docs/performance.md.
- **Rejected.** Per-frame cascaded shadow maps (re-draw every caster each frame:
  about 4M triangles per frame on KH); virtual shadow maps (need GPU-driven paging and
  indirect drawing we do not have yet; the tile cache is a step toward them); baked
  lightmaps (no time of day, a bake step per map); copying the cache into one map per
  frame (a full copy per level costs more than a second texture read); a separate
  terrain horizon map (terrain is in the cache, whose coarsest level covers the map).
- **Consequences.** About 240 MB of video memory at High, 50 MB at Low. `InstanceSet`
  knows each instance's mobility and whether it casts shadows, and records static
  changes. Future mesh LODs must pick their LOD per cache level, not per camera distance.
  Local-light shadows are a separate, later system.

## D-014 — 2026-12-14 — Renderer: SDL_GPU, offline shaders, instanced and culled drawing, GPU skinning, linear HDR
For M3 (`apps/oe-viewer`) and the game after it. Built to the priorities of D-013
(performance and stability first, then visuals that cost little); measured with
`oe-viewer --benchmark` on KH `freeplay` (see docs/roadmap.md).
- **Modules.** `render` holds everything that needs no GPU and is unit-tested without
  a display: meshes laid out for drawing, the instance set and culling, clip sampling,
  morph playback, terrain geometry, cameras, frame and light parameters, BC decoding.
  `drivers` holds the SDL3 / SDL_GPU renderer behind `oe::drivers::Renderer` (handles,
  no SDL types in its header); it is the only code that includes SDL. Legacy lookup
  rules (texture fallbacks, prototype children) stay in the viewer app until an
  `assets` layer exists.
- **Data-oriented scene, culled on the CPU.** `render::InstanceSet` keeps every
  placed mesh in flat arrays sorted by mesh (transform, world bounding sphere, bone
  palette). Each frame one pass tests the spheres against the view frustum and writes
  the visible instances, grouped by mesh, into a `DrawList` (64 bytes per instance).
  The same arrays can be uploaded for GPU culling later. Terrain is split into its
  256 chunks, each a mesh that is culled on its own.
- **Batched, instanced drawing.** Each (mesh, material) pair in view is one
  instanced draw, so the draw count follows the distinct meshes in view, not the
  objects (KH freeplay: about 500 draws for about 1,500 visible instances). Draws are
  bucketed static/skinned × opaque/alpha-tested; static meshes are packed into large
  shared vertex and index buffers, so buffers are rarely rebound and later
  GPU-driven (indirect) drawing can reach all geometry. Per-frame data (instances,
  bones) goes through transfer buffers that are reused every frame: no allocations in
  steady state (checked by the benchmark's allocation counter).
- **GPU skinning** in the vertex shader, straight from D-011: every vertex keeps up to
  four influences, each with its position and normal in the bone's space, and the
  shader sums weight × bone × position. Bones come from one storage buffer of
  model-space palettes; each instance names its palette, so all people of a model
  share the bind pose, and per-person animation is a palette each. Vertices with
  more than four influences keep the four strongest (renormalized). The CPU skinning
  function stays as the reference for tests and bounds.
- **Linear HDR.** Scenes render into an RGBA16F target (4× MSAA where supported);
  color textures are sampled as sRGB, so lighting happens in linear space; a final
  pass applies exposure and the Khronos PBR Neutral tone curve (keeps the original
  art's colors up to about 0.8, rolls off highlights without hue shifts) and encodes
  sRGB. All lighting is in one shader file (`lighting.glsl`): a light list (up to 8
  directional, point or spot lights per frame), hemisphere ambient, fog, and one
  `evaluate_lighting` function, with marked hooks for shadow maps
  (`light_visibility`) and ambient occlusion (`ambient_light`). Clustered lights,
  shadows, SSAO and bloom plug in there without changing materials. Materials are a
  small format-free description (`render::Material`: texture, alpha test, unlit,
  color) that legacy data maps to; the original `.vsf` shaders are not emulated.
- **Shaders** are written once in Vulkan GLSL (`src/drivers/shaders`) and compiled
  offline by `tools/compile_shaders.py` (glslangValidator to SPIR-V, spirv-cross to
  MSL) into a committed header, so building needs no shader tools. The script checks
  SDL_GPU's resource layout, renumbers the MSL buffers the way SDL_GPU binds them, and
  writes each shader's resource counts. Consequence: the GPU backends are Metal
  (macOS) and Vulkan (Windows, Linux); D3D12 would need DXIL. Rejected:
  SDL_shadercross (pulls DXC and SPIRV-Cross into the build), hand-writing MSL and
  SPIR-V separately (two copies drift).
- **Loading off the render thread.** Worker threads read and parse models,
  textures, animations and prototypes into shared CPU caches (each file once); the
  render thread uploads what is ready within a time budget, so a map's window opens at
  once and objects stream in, nearest first. Anything missing or broken is logged
  once and drawn as a placeholder (a checker texture, a box at the object's stored
  bounds); exceptions from bad data are caught per asset.
- **Dependencies:** SDL3 3.4.16 (zlib license) and stb_image / stb_image_write
  (public domain or MIT; PNG, JPEG, TGA, BMP textures of mods and PNG screenshots).
  Both: system package first, else a pinned download checked by SHA-256. SDL3 is only
  needed with `OE_BUILD_VIEWER` (default on).
- Reversed-depth infinite projection with a 32-bit float depth buffer (maps are 32 km
  wide, cameras get close); no back-face culling (the data's winding is not
  consistent) and normals turned towards the camera. Screenshots (`--screenshot`)
  render the same frame offscreen and download it, so rendering can be checked
  without a window, e.g. over SSH on the Windows machine.
- **Not available:** GPU timestamps (SDL_GPU has no timer queries). The benchmark
  reports CPU time and the time spent waiting for the swapchain, which is where a
  GPU-bound frame shows.
- Rejected for now: GPU culling and indirect drawing (CPU culling of 18k instances
  takes about 0.2 ms; the data layout is ready for it), bindless textures (SDL_GPU has
  none), per-object draw calls (what the first version of the viewer did: one draw
  per mesh per material for every placed mesh regardless of visibility).

## D-013 — 2026-12-14 — Performance and stability first, then visuals
The maintainer's priorities among engine qualities: performance and stability
first; great visuals second (re-imagined lighting, better shadows, better sound),
without a large performance cost. The visual target is later, but the renderer is
built from the start for it: linear HDR with tone mapping, lighting through one
light list, legacy materials mapped to a material description (no `.vsf`
emulation), batched and instanced drawing, GPU skinning, measurement in every
renderer app. Details: docs/performance.md, docs/presentation.md.
Rejected: a simple renderer first and a rewrite for the visual target (the
renderer's data layout is hard to change later); emulating the original `.vsf`
multi-pass shaders (slow, and it locks us into the old look).

## D-012 — 2026-12-14 — Binary legacy layouts are written once, for reading and writing
The `.e4m` codec describes the layout once, as templates over an archive type: an
`In` archive reads each value into the model, an `Out` archive writes it from the
model. Reader and writer cannot drift apart, and the byte-exact writer comes almost
for free, which proves the reader keeps every byte. Unknown values live in
`extra` property nodes (raw blocks as hex strings) so an editor can save maps it
does not fully understand. Rejected: a separate hand-written writer (twice the code
and a second place for layout mistakes), and keeping only the understood fields
(an editor would silently drop data from mod maps).

## D-011 — 2026-12-14 — Mesh model keeps per-bone local vertex positions
`.v3o` stores a skinned vertex once per influencing bone, in that bone's local space,
and no bind pose (the rest pose comes from the `.vmo` `BindPose` clip). The
`oe::model::Mesh` keeps exactly that (`SkinInfluence::local_position`) instead of
converting to the usual "model-space vertex + inverse bind matrices": the
conversion needs the animation, which the mesh codec does not have, and would lose
precision. A renderer can skin from local positions directly (sum of weight × bone
pose × local position), or the asset layer can bake bind-space data once mesh and
animation are both loaded.

Also decided: model readers for legacy formats are **lenient** where mods ship broken
files (skip and warn; `.v3o`, XML), and **strict** where every known file is clean
and a writer reproduces it byte for byte (`.e4p` binary, `.vmo`, `.smu`). Strict
readers fail on unknown values so that a mismatch is found instead of silently lost.

## D-010 — 2026-12-14 — Prototypes read into a generic PropertyTree; pugixml for legacy XML
- `oe::model::PropertyTree` (`PropertyDocument`/`PropertyNode`) is the lossless model
  for prototype-like data: named nodes, ordered typed properties (int32, float,
  string), children. Both `.e4p` encodings and the legacy XML files read into it.
  A typed `Prototype` view with a schema comes later and reads from the tree, so
  unknown or mod-specific keys are never lost.
- Values from XML stay strings; typed accessors convert on demand (C locale).
- The legacy XML reader uses **pugixml** (MIT): it is fast and, like TinyXML in the
  original engine, accepts several root elements, duplicate attributes, a bare `&`
  and `--` in comments. Rejected: a strict parser (mod data would fail), our own parser
  (no benefit).

## D-009 — 2026-12-14 — CINT confirmed on arm64; bindings generated from the API model
The spike in [spikes/cint/](../spikes/cint/README.md) ran EM4-style scripts in
CINT embedded in a C++20 host on Apple Silicon, including compiled base classes,
the helper-call quirk, and host→script calls (~1.2 µs). CINT is MIT-licensed
(compatible with GPL-3.0). Consequences:
- The legacy host's CINT dictionaries are generated by our own tool from
  `api/legacy/em4-script-api.json`, not by `makecint`, so we control every stub.
- Variadic API functions get stubs that format CINT's typed argument list
  themselves; CINT's stack-copy varargs is never used (it fails on arm64).
- The host preprocesses scripts: `object Name` → `struct Name`.
- CINT is built as an isolated third-party library (gnu++98/gnu89) behind a
  small facade; engine code never includes CINT headers.
Resolves the open points of D-004 (license, 64-bit behaviour).

## D-008 — 2026-12-14 — No original save games, no network compatibility
The user decided: only maps and mods must load. Old saves and play against the
original game are out of scope. Frees the sim and net design entirely.

## D-007 — 2026-12-14 — Server-authoritative multiplayer with pluggable control policy
See [architecture.md](architecture.md#multiplayer). Rejected: deterministic
lockstep (interpreted scripts and float behavior across compilers make
bit-exactness unrealistic). The original "only the owner controls a unit" rule
is kept as the `legacy` policy, optional.

## D-006 — 2026-12-14 — Native formats: TOML, glTF, KTX2, Ogg
See [architecture.md](architecture.md#new-formats-native-codecs). XML is kept only
for reading and writing legacy files. Rejected: YAML (ambiguous typing,
whitespace-sensitive), JSON for hand-edited files (no comments), XML (verbose,
the original's UTF-16 XML is what we are leaving).

## D-005 — 2026-12-14 — UTF-8 everywhere internally
Legacy encodings (UTF-16LE XML, Windows code pages) are converted inside legacy
codecs only. Text rendering uses FreeType + HarfBuzz so all scripts render.

## D-004 — 2026-12-14 — Legacy scripts run on embedded CINT
The original `Em4.exe` embeds CINT (CERN ROOT's C/C++ interpreter) to run
`.script` files. Embedding CINT gives the same dialect and quirks. Rejected:
Cling/Clang JIT (stricter than CINT: rejects sloppy code mods rely on; large),
writing our own C++ interpreter (huge, never quite compatible).
**Open:** confirm CINT's license allows embedding in our license; confirm
which CINT version the game uses and that a 64-bit build behaves the same.

## D-003 — 2026-12-14 — License: GPL-3.0-or-later
Like OpenTTD, OpenMW and OpenRCT2: keeps forks open, standard for game
reimplementations. Mods are data and scripts interpreted by the engine and are
not affected by the engine's license. Rejected: MIT (allows closed commercial forks).
`LICENSE` holds the official GPLv3 text (added 2026-12-14).

## D-002 — 2026-12-14 — C++20, CMake, SDL3; GPU through SDL_GPU first
C++ because the mod API and CINT are C/C++. SDL3 for window, input and audio
devices. SDL_GPU uses Vulkan on Windows/Linux and Metal on macOS, so we get
Vulkan without maintaining MoltenVK. The `drivers` layer hides it, so a raw
Vulkan backend can replace it later if profiling shows a need.
Other libraries: Jolt (physics), miniaudio, pl_mpeg (original `.mpg` videos),
pugixml (legacy XML), Dear ImGui (editor, debug UI), zlib/miniz.
Rejected: Rust (FFI friction with a C++ script API), raw Vulkan from day one
(large up-front cost before anything is visible).

## D-001 — 2026-12-14 — Model / codec / driver architecture
Format-independent model types; codecs convert files; drivers wrap platforms.
Requested by the user because file formats, encodings and protocols will keep
coming up and must not leak into game logic. See [architecture.md](architecture.md).
