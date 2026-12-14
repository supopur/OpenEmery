# Original file formats

One file per format. Confidence words: **confirmed** (checked against all base
game files), **likely** (fits the data, not proven), **unknown**.

File counts are from the reference install (`reference/game/911 - First Responders`, base game only).

| Ext | Count | What | Encoding | Doc | Status |
|---|---|---|---|---|---|
| `.v3o` | 3670 | 3D model (Vision text model inside a compressed container) | [container](container.md) + text | [v3o.md](v3o.md) | structure mapped, fields partly |
| `.pscript` | 21 | "Protected" mission script = plain `.script` in the compressed container | [container](container.md) | [container.md](container.md) | confirmed |
| `.e4p` | 4295 | Prototype: object, vehicle, person definition | binary property tree, or UTF-16 XML | [e4p.md](e4p.md) | grammar confirmed |
| `.e4m` | 26 | Map | binary, magic `EM3M` (inherited from Emergency 3) | — | not started |
| `.eft` | 25 | Per-map companion of `.e4m` (unknown content) | ? | — | not started |
| `.vmo` | 170 | Animation (skeletal) | binary, magic `VMOTC`, contains `BindPose` | — | not started |
| `.smu` | 635 | Per-prototype data next to `.e4p` (floats; maybe paths or polygons) | binary | — | not started |
| `.script` | 125 | Script source, C++ dialect run by CINT | ASCII/ANSI text, CRLF | — | — |
| Specs `*.xml` | 483 | Game data: vehicles, freeplay, campaign, materials, UI | UTF-16LE XML with BOM | — | readable |
| `em4.cfg` | 1 | Settings, `<var name value>` list | UTF-16LE XML | — | readable |
| `.dds`, `.tga`, `.tif`, `.jpg`, `.bmp` | | Textures | standard | — | — |
| `.tex` | 4 | Texture, `*_nos3tc` = uncompressed variant (Vision format) | binary | — | not started |
| `.vsf` | 2 | Vision shader library (`PLATFORM = opengl`) | text | — | not started |
| `.xff`, `.vfn`, `.def` | | Fonts (bitmap) | binary | — | not started |
| `.wav`, `.ogg` | | Audio | standard | — | — |
| `.mpg` | 307 | Videos (MPEG-1 likely) | standard | — | — |
| `.lit`, `.v3d` | 1 each | Map lighting / map data (`empty.*` templates) | ? | — | not started |
| `Specs/xml.key` | 1 | 4 bytes, purpose unknown (mods have `e4mod.key` too) | | — | — |
| `.e3p` | mods | Emergency 3-era prototype | UTF-16LE XML | [e4p.md](e4p.md) | readable |
| `e4mod.info` | 1 per mod | Mod manifest: `<mod name author comment major minor>`; major/minor = required game version (BFERF: 1.3) | UTF-16LE XML | — | readable |
| `e4mod.dds` | 1 per mod | Mod thumbnail | DDS | — | — |
| `.e4s` | mods | Save game (out of scope, see decisions D-008) | ? | — | ignored |

Any file can additionally be wrapped in the [compressed container](container.md).

## Research tools

- `tools/scan_container.py <dir> [--dump OUT]` — survey and unpack the compressed container.
- `tools/e4p_tree.py <file>` / `--survey <dir>` — print or validate prototype trees.
- `tools/script_api_survey.py --out docs/legacy/script-api-usage.md NAME=DIR ...` —
  rank script API usage; rerun when mods are added.

## Community tools (in `reference/tools/`)

| Tool | Authors | License | What it covers |
|---|---|---|---|
| `blender/io_scene_e4p.zip` — Blender 3.x add-on "Emergency4 (.e4p)" exporter | noBlubb, Eagle's Eye (e4p structure), Antiphon, MedicalByte (v3o script for Blender 2.7), based on Blender's OBJ exporter (Campbell Barton, Bastien Montagne) | GPL-2.0-or-later (compatible with ours) | Writes binary `.e4p` with vehicle lights, and an XML form of it. No `.v3o` importer. |

| em4-vscode (VS Code extension "EM4 Script", not stored locally: https://github.com/gustavo-bozzano/em4-vscode) | Gustavo Bozzano | GPL-3.0 (same as ours) | Syntax + language server for `.script`/`.lib`; bundles the SDK declarations; its tests include LA Mod command scripts. Used for the API model, see docs/legacy/engine.md. |

The Blender add-on's binary writer matches our `.e4p` grammar exactly, including one group per
child node. Details in [e4p.md](e4p.md). The readme notes a typical export
scale of 4000–6000 for models. Still wanted: the v3o import/export scripts.
