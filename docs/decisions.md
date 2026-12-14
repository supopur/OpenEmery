# Decision log

Newest first. Each entry: decision, reason, rejected alternatives. Change a
decision by adding a new entry that supersedes the old one; don't edit history.

## D-013 — 2026-12-14 — Viewer stack: SDL_GPU renderer, shaders compiled offline, stb_image, CPU skinning
For M3 (`apps/oe-viewer`):
- **Two modules.** `render` holds everything that needs no GPU (meshes laid out for
  drawing, clip sampling, skinning, morph playback, terrain geometry, cameras, BC
  decoding) and is unit-tested without a display. `drivers` holds the SDL3 / SDL_GPU
  renderer behind `oe::drivers::Renderer` (handles, no SDL types in its header); it is
  the only code that includes SDL. Legacy lookup rules (texture fallbacks, prototype
  children) stay in the viewer app until an `assets` layer exists.
- **Shaders** are written once in Vulkan GLSL (`src/drivers/shaders`) and compiled
  offline by `tools/compile_shaders.py` (glslangValidator to SPIR-V, spirv-cross to
  MSL) into a committed header, so building needs no shader tools. Consequence: the
  GPU backends are Metal (macOS) and Vulkan (Windows, Linux); D3D12 would need DXIL.
  Rejected: SDL_shadercross (pulls DXC and SPIRV-Cross into the build), hand-writing
  MSL and SPIR-V separately (two copies drift).
- **Dependencies:** SDL3 3.4.16 (zlib license) and stb_image / stb_image_write
  (public domain or MIT; PNG, JPEG, TGA, BMP textures of mods and PNG screenshots).
  Both: system package first, else a pinned download checked by SHA-256. SDL3 is only
  needed with `OE_BUILD_VIEWER` (default on).
- **Skinning on the CPU**, straight from the per-bone local positions of D-011, and
  uploaded per frame. Enough for one animated model; GPU skinning comes when many
  animated people are on screen.
- Lighting in gamma space with the textures as stored (no sRGB), like the original;
  reversed-depth infinite projection with a 32-bit float depth buffer (maps are 32 km
  wide, cameras get close); 4× MSAA; no back-face culling (the data's winding is not
  consistent) and normals turned towards the camera.
- Frames are drawn into an offscreen target, then blitted to the window. A
  screenshot (`--screenshot`) downloads the same target, so rendering can be checked
  without a window, e.g. over SSH on the Windows machine.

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
