# Original file formats

One file per format. Confidence words: **confirmed** (checked against all base
game files), **likely** (fits the data, not proven), **unknown**.

File counts are from the reference install (`reference/game/911 - First Responders`, base game only).

| Ext | Count | What | Encoding | Doc | Status |
|---|---|---|---|---|---|
| `.v3o` | 3670 | 3D model (Vision text model inside a compressed container) | [container](container.md) + text | [v3o.md](v3o.md) | geometry, skinning and muscle animation confirmed; some `SRF` fields unknown; C++ read (9,702/9,704) |
| `.pscript` | 21 | Mission script as the engine preprocessed it (BFERF also ships `.script` files in this layout) | [container](container.md) + 3 length-prefixed strings | [pscript.md](pscript.md) | layout confirmed (21/21); first 4 bytes and hash unknown; C++ read |
| `.e4p` | 4295 | Prototype: object, vehicle, person definition | binary property tree, or UTF-16 XML | [e4p.md](e4p.md) | grammar confirmed; model and attached child prototypes placed in the viewer |
| `.oemap`, `.oeproto` | ours | Baked native maps and resolved prototypes | Indexed zlib blocks | [baked.md](baked.md) | C++ read and write |
| `.oeproto.toml` | ours | Native prototype: the property tree of an `.e4p`, its lamps and light setup, `extends` for variants; when it exists beside an `.e4p` the engine uses it | TOML | [native-prototype.md](native-prototype.md) | C++ read and write; legacy conversion round-trips base game and KH |
| `.oemat.toml`, `.materials.toml` | ours | Material made in the editor, and which materials a model's surfaces wear; also how glTF materials map onto it | TOML | [native-material.md](native-material.md) | C++ read and write |
| `.glb`, `.gltf` | ours | glTF 2.0 model (standard); drawn wherever a `.v3o` is; settings in `<model>.import.toml` (`scale`, `up`) | binary / JSON | [../editor-plan.md](../editor-plan.md) 3.5, D-118 | static meshes, materials, textures, attachment points; no skins or animations yet |
| `.e4m` | 26 | Map: 513×513 heightmap, `.eft` floor reference, prototype precache, placed actors in typed sections | binary, magic `EM3M` (inherited from Emergency 3) | [e4m.md](e4m.md) | parses 33/33; layout mapped, some record parts unknown; C++ read + byte-exact write (33/33); object rotation convention confirmed |
| `.eft` | 25 | Map floor texture: up to 16×16 tiles of 512×512 DXT1 | binary | [e4m.md](e4m.md) | confirmed (30/30); C++ read + byte-exact write (30/30); chunk order confirmed |
| `.vmo` | 170 | Skeletal animation: clips of per-bone 4×4 matrices; bones match `.v3o` `K` records | binary, magic `VMOTC`/`VMOTA` | [vmo.md](vmo.md) | layout confirmed; C++ read + byte-exact write (416/416) |
| `.smu` | 635 | Precomputed smut (soot) decal vertices for a prototype's `Smutpatch` child | binary, 40-byte records | [smu.md](smu.md) | layout confirmed; C++ read + byte-exact write (859/859) |
| `.script` | 125 | Script source, C++ dialect run by CINT | ASCII/ANSI text, CRLF | [engine.md](../legacy/engine.md#scripts) | all load in the legacy host (125/125, `oe-tool scripts`) |
| Specs `*.xml` | 483 | Game data: vehicles, freeplay, campaign, materials, UI | UTF-16LE XML with BOM; TinyXML quirks in mods | [specs-xml.md](specs-xml.md) | catalogued; C++ read (2,064/2,064 XML files) |
| `UI/**/*.xml` | 124 | Interface dialogs: elements, templates, button states; the in-game HUD's placement | UTF-16LE XML | [ui-xml.md](ui-xml.md) | read 124/124 (BFERF 125, KH 124); drawn as the in-game HUD |
| `Specs/metastrings.xml`, `Lang/*/*.xml`, `Strings/*.xml` | | Text tables by id and their load order | UTF-16LE or Windows-1252 XML | [strings-xml.md](strings-xml.md) | read (2,053 base texts) |
| `Units/**/unit.xml`, `Specs/portraits.xml` | 42 | Units the vehicle list offers: price, count, seats, pictures, portraits | UTF-16LE XML + DDS | [units.md](units.md) | read (42 base, 234 BFERF) |
| `em4.cfg` | 1 | Settings, `<var name value>` list | UTF-16LE XML | — | readable |
| `.dds` | 4669 | Textures (DXT1/3/5, 16/24/32-bit RGB), map minimaps | standard | [dds.md](dds.md) | formats surveyed; C++ read (4669/4669) |
| `.tga`, `.tif`, `.jpg`, `.png`, `.bmp` | | Textures (`.tif` names fall back to `.dds`; mods use PNG) | standard | [v3o.md](v3o.md#texture-paths) | read through stb_image |
| `.tex` | 4 | Vision raw texture, uncompressed pixels | binary, 19-byte header | [tex.md](tex.md) | layout likely; header partly unknown; C++ read (4/4) |
| `.vsf` | 2 | Vision shader library (`PLATFORM = opengl`); we will not run these shaders | text blocks | [vsf.md](vsf.md) | structure mapped; C++ read (2/2) |
| `.xff`, `.vfn`, `.def` | | Bitmap fonts (`.def` = glyph rects for a same-name texture) | binary | [fonts.md](fonts.md) | layout confirmed; C++ read (47/47) |
| `Emitters/*.xml` | 242 | Particle effects (fire, smoke, explosions, spray, weather): layers with texture, blending, emission and curves | UTF-16LE XML | [emitters.md](emitters.md) | surveyed (base + 2 mods); fields mostly likely; not read by the engine yet |
| `.wav`, `.ogg` | 714 + 31 | Sounds: effects, voices, ambience loops (WAV); soundtracks (Ogg Vorbis) | standard | [audio.md](audio.md) | surveyed with every reference to sounds; C++ read 2,689/2,689 (base + mods) |
| `.mpg` | 307 | Videos: the supervisor window's clips, mission intros, menu background | MPEG-1 system stream, MPEG-1 video, MPEG audio Layer II (mods also Layer III) | [mpeg.md](mpeg.md) | confirmed (ffprobe, all); C++ read (pl_mpeg + minimp3); supervisor clips played |
| `.lit`, `.v3d` | 1 each | Lightmap / Vision terrain template (`empty.*`, only templates exist) | binary / text | [e4m.md](e4m.md) | mapped from one file each |
| `Specs/xml.key` | 1 | 4 bytes, likely a checksum; mods installed by ModInstaller have `e4mod.key` | | [specs-xml.md](specs-xml.md) | algorithm unknown |
| `.e3p` | mods | Emergency 3-era prototype | UTF-16LE XML | [e4p.md](e4p.md) | readable |
| `e4mod.info` | 1 per mod | Mod manifest: `<mod name author comment major minor>`; major/minor = required game version (BFERF: 1.3), so a legacy mod has no version of its own | UTF-16LE XML | — | readable; C++ read (name, author, comment) for the editor |
| `e4mod.dds` | 1 per mod | Mod thumbnail | DDS | — | — |
| `.e4mod` | installer | Mod package archive (`E4MP` magic, directory tree, 65535-byte chunked zlib) | binary + zlib | [e4mod.md](e4mod.md) | layout confirmed (9,206/9,206 files); C++ read & extract (`oe-tool e4mod-extract`) |

**Bare file names.** Data files often name a texture or sound without a folder. Besides the folder of
the file that names it, these hold such files: `Textures/Coronas/`, `Textures/Lightmaps/`
(**confirmed**, [e4p.md](e4p.md)); `Textures/Detailpoly/`, `Textures/Timegradients/`,
`Textures/Smut/`, `Textures/Dirtspots/`, `Audio/`, `Audio/FX/`, `Audio/Ambient/` (**likely**: every
file found this way lies there; 2026-12-16). The engine's list for "where used" is in
`src/codec/src/legacy/asset_refs.cpp`.
| `.e4s` | mods | Save game (out of scope, see decisions D-008) | ? | — | ignored |

Any file can additionally be wrapped in the [compressed container](container.md).

Our own formats: [native-mod.md](native-mod.md) (`mod.toml`), [native-map.md](native-map.md)
(`Maps/<name>/`), [native-prototype.md](native-prototype.md) (`<name>.oeproto.toml`).

Baked mods, one file per mod: [oemod.md](oemod.md) (`<name>.oemod`).

OpenEmery's mod shader packs: [oes.md](oes.md) (`OpenEmery/Shaders/<stage>.oes`).

## Research tools

- `tools/scan_container.py <dir> [--dump OUT]` — survey and unpack the compressed container.
- `tools/e4p_tree.py <file>` / `--survey <dir>` — print or validate prototype trees.
- `tools/e4m_survey.py <file>` / `--survey <dir>...` — dump or validate maps (`.e4m`, `.eft`, `.lit`, `.v3d`).
- `tools/v3o_survey.py <file>` / `--survey <dir> [--strict]` — dump or validate models.
- `tools/vmo_survey.py <file>` / `--survey <dir>` — dump or validate animations.
- `tools/misc_formats.py {smu,tex,font,vsf} <file | --survey DIR>` — the smaller binary formats.
- `tools/specs_catalog.py <file.xml>` / `--survey <dir>` / `--catalog <Data> [--mod NAME=DIR]` — XML data files.
- `tools/audio_survey.py NAME=DIR ...` — sound formats and every reference to a sound file.
- `tools/emitter_survey.py NAME=DIR ...` — particle effect XML: layers, fields, textures.
- `tools/fire_sound_survey.py [--exe Em4.exe] NAME=DIR ...` — fire, explosion and water sounds and their references ([fire-sounds.md](fire-sounds.md)).
- `oe-sound check <dir>...` — decode every sound through the engine's VFS and codecs (C++).
- `oe-tool corpus <dir>...` — the engine's own VFS over a whole corpus (C++; see AGENTS.md).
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
