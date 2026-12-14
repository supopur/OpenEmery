# Roadmap

Each milestone ends with something you can run. Mark status inline.

| # | Milestone | Done when | Status |
|---|---|---|---|
| M0 | Research and docs | Formats of base game identified; docs in place | **in progress** |
| M1 | Build skeleton | CMake project builds `oe-tool` on macOS, Linux, Windows in CI | builds and tests on macOS arm64; `core` (Result, ByteReader, text decoding), `vfs` (case-insensitive overlay, container unwrap, OS-metadata skip), `oe-tool ls/cat/corpus`. Missing: CI, Linux/Windows check |
| M2 | Legacy codecs | `oe-tool corpus` parses 100% of base game + target mod files; byte-exact round trip where writing is supported | research done: every format has a doc and a Python validator (docs/formats). C++ readers (base + BFERF + KH): container; `.e4p` 10,500/10,500 (binary byte-exact); `.v3o` 9,702/9,704 (2 = misnamed DDS); `.vmo` 416/416 and `.smu` 859/859 (both byte-exact); fonts 47/47; `.e4m` 33/33 and `.eft` 30/30 (both byte-exact); XML 2,064/2,064; `.tex` 4/4; `.vsf` 2/2. **Done** except two mod files named `.v3o` that hold DDS data (broken in the mods themselves). Typed views of Specs XML come with the modules that use them |
| M3 | Viewer | Opens a `.v3o` with textures and a `.vmo` animation; then a whole `.e4m` map | **done**: `oe-viewer` (SDL3 / SDL_GPU, D-014) shows `.v3o` and `.e4p` (textured, lit, orbit camera, `.vmo` clips skinned on the GPU, muscle animations, attached wheels/doors) and whole maps (terrain with `.eft` floor, placed objects), streamed in by loader threads with placeholders for anything broken. Renderer: CPU frustum culling over flat instance arrays, one instanced draw per mesh and material in view, linear HDR with tone mapping, no per-frame allocations. Every map of base, BFERF and KH and every `.e4p` load without a crash. KH `freeplay` (17.8k instances, 2.4 s to load in Release), `--benchmark` at 2560×1440, 4× MSAA, Apple GPU (Metal): steady state about 330 fps average, 1% low about 53 fps, ~500 draws and ~1,500 visible instances per frame, CPU 0.2 ms culling + 0.8 ms recording; the slow frames are swapchain waits of one display refresh, with vsync one missed frame in ~600. Checked with screenshots on macOS (Metal) and Windows (Vulkan). Not drawn yet: water, detail polygons, decals, particles, lights from the map, shadows |
| M4 | Legacy script host | CINT embedded; base game `startup.script` and command scripts load; all of `api/legacy/em4-script-api.json` bound | **done**: `src/script` (`LegacyScriptHost`, D-015 to D-017) runs CINT 5.18 (vendored, patched, `third_party/cint`) with all 1,354 API functions of the SDK model plus extras bound (76 implemented, the rest stubs that count their calls). `oe-tool scripts`: base game 125/125 scripts load and all 895 entry points and methods run; BFERF 95/95 load, 1210/1218 calls; KH 149/150 load, 3223/3254 calls; every remaining failure is a bug in the mod's script or a stub returning 0 (docs/legacy/engine.md). Watchdog for endless loops; errors stay in the script. Checked on macOS (Clang, ASan/UBSan) and Windows (MSVC); not on Linux/GCC |
| M5 | Playable sim | Freeplay on a base map: units move, fires burn and get extinguished, casualties treated | not started |
| M6 | Mods | LA Mod, Bieberfelde and the maintainer's mods play | not started |
| M7 | Multiplayer | Listen + dedicated server, control policies, >4 players | not started |
| M8 | Editor | Map, prototype and vehicle editing with undo/redo, play-in-editor, legacy and native save | not started |
| M9 | Modern API | Extended API for both script hosts, modern script language, docs | not started |
| M10 | Wegberg | Wegberg plays | not started |

M8 can start in parallel after M3: the editor reuses the viewer.
