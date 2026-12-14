# Roadmap

Each milestone ends with something you can run. Mark status inline.

| # | Milestone | Done when | Status |
|---|---|---|---|
| M0 | Research and docs | Formats of base game identified; docs in place | **in progress** |
| M1 | Build skeleton | CMake project builds `oe-tool` on macOS, Linux, Windows in CI | builds and tests on macOS arm64; `core` (Result, ByteReader, text decoding), `vfs` (case-insensitive overlay, container unwrap, OS-metadata skip), `oe-tool ls/cat/corpus`. Missing: CI, Linux/Windows check |
| M2 | Legacy codecs | `oe-tool corpus` parses 100% of base game + target mod files; byte-exact round trip where writing is supported | research done: every format has a doc and a Python validator (docs/formats). C++ readers (base + BFERF + KH): container; `.e4p` 10,500/10,500 (binary byte-exact); `.v3o` 9,702/9,704 (2 = misnamed DDS); `.vmo` 416/416 and `.smu` 859/859 (both byte-exact); fonts 47/47; `.e4m` 33/33 and `.eft` 30/30 (both byte-exact); XML 2,064/2,064; `.tex` 4/4; `.vsf` 2/2. **Done** except two mod files named `.v3o` that hold DDS data (broken in the mods themselves). Typed views of Specs XML come with the modules that use them |
| M3 | Viewer | Opens a `.v3o` with textures and a `.vmo` animation; then a whole `.e4m` map | not started |
| M4 | Legacy script host | CINT embedded; base game `startup.script` and command scripts load; all of `api/legacy/em4-script-api.json` bound | API model + coverage report done; CINT spike passed on arm64 (D-009, spikes/cint); host not started |
| M5 | Playable sim | Freeplay on a base map: units move, fires burn and get extinguished, casualties treated | not started |
| M6 | Mods | LA Mod, Bieberfelde and the maintainer's mods play | not started |
| M7 | Multiplayer | Listen + dedicated server, control policies, >4 players | not started |
| M8 | Editor | Map, prototype and vehicle editing with undo/redo, play-in-editor, legacy and native save | not started |
| M9 | Modern API | Extended API for both script hosts, modern script language, docs | not started |
| M10 | Wegberg | Wegberg plays | not started |

M8 can start in parallel after M3: the editor reuses the viewer.
