# `.v3o` — 3D model

An ASCII text 3D model format originally written by the Vision 3ds Max exporter
("vMax", versions `3.5.5.0`–`4.7.3.0`). Stores materials/surfaces, vertices,
triangles, skeletal rigs with multi-bone blend vertices, bounding volumes, and
per-vertex ("muscle") keyframe animations.

Base-game files are all wrapped in the [compressed container](container.md);
mods ship most `.v3o` files uncompressed.

## File counts per corpus

Surveyed with `python3 -I tools/v3o_survey.py --survey <dir>`:

| Corpus | Total `.v3o` | Containerized | Plain | Parsed OK (clean / warnings) | Failed |
|---|---:|---:|---:|---:|---:|
| Base game (`911 - First Responders/Data`) | 3,670 | 3,670 | 0 | 3,667 (3,666 / 1) | 3 |
| BFERF v1.0.2 | 2,830 | 78 | 2,752 | 2,821 (2,317 / 504) | 9 |
| Královské Hradiště mod (KH) | 3,204 | 33 | 3,171 | 3,188 (2,672 / 516) | 16 |

Base-game failures: the 3 short-payload container files (see [Short payloads](#short-payloads)).
Base-game warning: `Models/Objects/Construction/constrsign.V3O` has `ben[VNUM=1.43]` on line 1.
Mod failures and warnings are catalogued in [Variants and quirks](#variants-and-quirks).

## Layout

Line-oriented, comma-separated ASCII (Latin-1 in 84 BFERF and 71 KH files due
to non-ASCII material/texture names). Blank lines and `//` comments may appear
in the header. Section order is fixed across all 3,670 base-game files:

```
[VNUM=1.43]                 format version (1.43 or 1.41)
// <OPTIONS> ... // </OPTIONS>  exporter settings block
// SnapCalcName: ...        optional (present in all 165 base skeletal files)
// SnapCalcFrame: 0
[SKELETAL]                  optional flag: skeletal mesh (has K records)
[BLENDED]                   optional flag: multi-bone skinning (has BP records)
[MUSCLE]                    optional flag: vertex animation (has M/A records)
[MUSCLE_USE_NORMALS]        optional flag, always paired with [MUSCLE]
[NUMSURFACES=n]             count headers (present in VNUM=1.43; omitted in VNUM=1.41)
[NUMVERTICES=n]
[NUMBLENDVERTS=n]
[NUMPOLYGONS=n]
[NUMBONES=n]
[NUMMUSCLEANIMS=n]
[NUMMUSCLEFRAMES=n]
SRF, ...   × surfaces       materials
D, ...     × vertices       base vertices
BP, ...    × blendverts     additional bone-space vertex entries (if [BLENDED])
P, ...     × polygons       triangles (always after D/BP, before K/BOX)
K, ...     × bones          skeleton hierarchy & weights (if [SKELETAL])
BOX, ...                    integer bounding box (1 per file)
N, ...                      bounding sphere (1 per file)
CBOX, ...                   float bounding box (1 per file)
M, ... / A, ...             muscle keyframes and vertex deltas (if [MUSCLE])
```

- **Section order (confirmed):** All 3,670 base-game files follow `SRF → D → [BP] → P → [K] → BOX → N → CBOX → [M/A]` (`3,284` static, `221` muscle, `156` skeletal+blended, `9` skeletal-only). Note that `K` always follows `P` and precedes `BOX`.
- **Mutual exclusion (confirmed):** `[SKELETAL]` and `[MUSCLE]` never appear together in any file across all three corpora.
- **Header counts are advisory in mods (confirmed):** Third-party exporters (`Blender2v3o`, `ModelConverter`) and hand-edited mod files frequently leave `[NUMMUSCLEANIMS=0]`, `[NUMMUSCLEFRAMES=0]`, or stale `[NUMPOLYGONS]` / `[NUMSURFACES]` counts, or misspell keys (`[NUMBONS`, `[NUBONES`, `[NUMBLENDVETS`, `[NUMPOYGONS`). The original engine evidently ignores `[NUM*=...]` mismatches and parses records until the next section/EOF.

## Coordinate system and scaling

- **Axes (confirmed):** Z-up (flat horizontal surfaces have normals `0, 0, 256`).
- **Positions (confirmed):** Signed integer fixed-point with scale `100` (`model_units = value / 100`). Verified against `CBOX` across all `3,505` non-skeletal base-game files: `max(|D/100 - CBOX|) <= 0.010` (integer truncation/rounding of 1/100th of a unit).
- **Normals (confirmed):** Signed integer fixed-point with scale `256` (`unit_normal = value / 256`). Across `1,507,646` base-game `D` vertices, `1,507,360` (`99.98%`) have integer magnitude `round(sqrt(nx^2+ny^2+nz^2))` in `254..256`. (Quirk: `ModelConverter` in mods exports unscaled/corrupted normal values such as `256000000`.)
- **UVs (likely):** Signed integer fixed-point with scale `1024` (`uv = value / 1024`). Values in `[0, 1024]` cover the standard `[0, 1]` UV square; tiled meshes exceed this range (`159,660` of `1,507,646` base-game `D` vertices lie outside `[0, 1024]`).
- **Bone weights (confirmed):** Integer fixed-point with scale `1024` (`weight = value / 1024`). Across all `89,903` weighted vertices in base-game skeletal models, per-vertex weight sums are `1024` (`83,354`), `1023` (`6,398`), or `1022` (`151`).

## Exporter options (`// <OPTIONS>`)

All `3,670` base-game files contain a `// <OPTIONS> ... // </OPTIONS>` block of `// Key: value` lines emitted by `vMax`. Observed keys:

- **Exporter & version:** `Exporter` (always `vMax` in base game), `Version` (`3, 5, 5, 0` through `4, 7, 3, 0`; most commonly `4, 7, 2, 0` in 2,052 files and `4, 0, 0, 0` in 869 files).
- **Mesh/texture/strip settings:** `AdvancedMenu`, `DisplayWindow`, `DisplayModelViewer`, `SaveInFile`, `TextureBehaviour` (`0`/`1`), `TextureSubdir` (`""` or `Textures`), `TextureUseProjDir` (`0`/`1`), `DisplayMemory`, `ResizeMesh`, `MeshFactor` (`1.000000`), `CenterMethod` (`0`/`1`), `ExportHidden`, `ExportPatches`, `ExportSmoothing`, `LodBias`, `OptimizeMesh`, `EpsVert`, `EpsUV`, `MeshCheckMethod` (`1113`/`1117`), `ExportBones`, `ExportBlended`, `BlendThreshold`, `MaxNumBones` (`2`/`4`), `RemoveBones`, `BoneCheckMethod` (`1110`), `ExportDoubleSided`, `ExportShaders` (2,635 files), `ExportOpacity`, `ExportSpecularity`, `ExportEnvironment`, `ExportBump`, `ExportReflectivity`, `ResizeTextures` (`1017`), `ExportLights`/`DoLighting`/`LightScale` (2,516 files), `ExportStrips`, `StripPerformance`, `StripObject`, `StripRestriction`, `MaxStripSize`, `SetMaxStripLength`, `MaxStripLength`, `SetMinStripLength`, `MinStripLength`, `SetMinSegLength`, `MinSegLength`, `ProjectPath` (`- No project -` or original VPJ path), `Granularity`.
- **Animation metadata:** `NumAnimations` (`0`–`5`), followed by `NumAnimations` groups of `Animation`, `AnimFile` (`[This%20file]` or `*.max`), `HasRelativePath` (92 files), `AnimType` (`2` = muscle in all 361 animation blocks on `[MUSCLE]` models; `3` = skeletal in all 144 blocks on `[SKELETAL]` models), `AnimLooped`, `AnimUseRange`, `AnimRangeStart`, `AnimRangeEnd`, `UseMaxFrames`, `EstimateFrames`, `EstimateLevel`, `AnimFrames`, `AnimMotionDelta`, `AnimCompRot`, `AnimCompOfs`, `AnimMovX/Y/Z`, `AnimRotX/Y/Z`, `AnimModifier`.
- **Skeletal snap metadata (outside `</OPTIONS>`):** `SnapCalcName`, `SnapCalcFrame` (165 files).

All `//` lines are informational comments; `[v3o-Tool]`, `Blender2v3o`, and `ModelConverter` omit `// <OPTIONS>` entirely and models load without them.

## Records

### `SRF` — surface / material

19 comma-separated fields (`4,871 / 4,871` base-game records).

| Field | Type | Meaning | Base-game values | Confidence |
|---|---|---|---|---|
| 0 | tag | `"SRF"` | `"SRF"` (4,871) | confirmed |
| 1 | string | Material name (may contain spaces) | e.g. `"19 - Default"`, `"asfx"` | confirmed |
| 2 | int | Reserved / unused | `0` (4,871) | unknown |
| 3 | int | Unknown flag | `0` (4,862), `2` (9, only `civilcar04_*` `"Material #3F"`) | unknown |
| 4 | int | Reserved / unused | `0` (4,871) | unknown |
| 5 | string | Diffuse texture reference (see [Texture paths](#texture-paths)) | filename or path | confirmed |
| 6 | int | Material flags bitmask | `517` (`0x205`, 4,864) or `5` (`0x005`, 7) | likely |
| 7 | int | Alpha / transparency mode (`2` on alpha-tested/blended surfaces like nets, fences, windows, cracks, wire; `0` on opaque) | `0` (3,340), `2` (1,531) | likely |
| 8 | int | Reserved / unused | `0` (4,871) | unknown |
| 9 | int | Reserved / unused | `0` (4,871) | unknown |
| 10 | string/int | Secondary texture or unused (`""` or `"0"`) | `""` (4,847), `"0"` (24); mods commonly `"0"` | unknown |
| 11 | int | Unknown per-material scalar (possibly draw/sort bias or specular/alpha parameter) | `0` (4,825), `1` (18), `4` (15), `-1` (7), `9` (3), `29` (1), `39` (1), `79` (1) | unknown |
| 12 | int | Material flag (appears on two-sided / thin / window / net surfaces) | `0` (4,202), `1` (669) | likely |
| 13 | int | Reserved / unused | `0` (4,871) | unknown |
| 14–16 | 3 × int | RGB color channels (`0`–`255`; always identical greyscale triplets in base game, e.g. `255,255,255` on all 7 `f6=5` surfaces, `51..186` on 38 others) | `0,0,0` (4,826) or greyscale (45) | likely |
| 17–18 | 2 × int | Reserved / unused | `0` (4,871) | unknown |

### `D` — vertex

13 comma-separated fields (`1,507,646 / 1,507,646` base-game records).

| Field | Type | Meaning | Base-game values | Confidence |
|---|---|---|---|---|
| 0 | tag | `"D"` | `"D"` | confirmed |
| 1–3 | 3 × int | Position `x, y, z` × `100` (in model space for static/muscle; in **primary bone local space** for `[SKELETAL]`) | signed 32-bit int | confirmed |
| 4–6 | 3 × int | Normal `nx, ny, nz` × `256` | signed int (`~256` length) | confirmed |
| 7–8 | 2 × int | Texture coordinates `u, v` × `1024` | signed int | likely |
| 9–11 | 3 × int | Reserved (always `0` in base game and KH; non-zero in 2 Vision-3 BFERF files) | `0` (1,507,646) | unknown |
| 12 | int | **1-based master/welded vertex index** sharing the same 3D position (split for distinct UVs/normals), or `0` if primary | `0` (1,035,705), `1..v` (471,941; exact pos match except 21 ±1 rounding diffs in base) | confirmed |

### `BP` — blend vertex

9 comma-separated fields (`20,601 / 20,601` base-game records, present when `[BLENDED]` is set).

For a vertex weighted to $k$ bones ($k \in \{1..4\}$ in the base game), its **first** bone (earliest in `K` record order) uses the position and normal in `D` (`20,276 / 20,276` multi-bone vertices verified), and the remaining $k - 1$ bones each have one `BP` record storing the vertex's position and normal in that bone's local coordinate space:

| Base-game count of bones on vertex | Vertices | `BP` records per vertex |
|---:|---:|---:|
| 1 | 65,860 (plus `5,107` in remaining 8 >4 KB header files) | 0 |
| 2 | 18,670 | 1 |
| 3 | 233 | 2 |
| 4 | 33 | 3 |

| Field | Type | Meaning | Base-game values | Confidence |
|---|---|---|---|---|
| 0 | tag | `"BP"` | `"BP"` | confirmed |
| 1–3 | 3 × int | Position `x, y, z` × `100` in target bone's local space (verified inside target bone bbox for `19,235 / 19,235` tested) | signed int | confirmed |
| 4–6 | 3 × int | Normal `nx, ny, nz` × `256` (matches `D` normal `19,235 / 19,235` tested) | signed int | confirmed |
| 7 | int | **1-based vertex index** into `D` | `1..NUMVERTICES` | confirmed |
| 8 | int | **1-based bone index** into `K` | `1..NUMBONES` | confirmed |

### `P` — polygon

21 comma-separated fields (`943,242 / 943,242` in base; `3,806,516` of `3,808,369` in BFERF; `5,188,851 / 5,188,851` in KH).

- **Polygons with > 3 vertices:** **0 exist** across all `9,940,462` polygons surveyed in all three corpora (`P[1]` is always `3`).
- **Index base:** Both vertex indices and surface index are **1-based** (`1..NUMVERTICES` and `1..NUMSURFACES`, confirmed across all 3 corpora).

| Field | Type | Meaning | Base-game values | Confidence |
|---|---|---|---|---|
| 0 | tag | `"P"` | `"P"` | confirmed |
| 1 | int | Vertex count per polygon | always `3` (9,940,462 / 9,940,462) | confirmed |
| 2–4 | 3 × int | **1-based vertex indices** `v0, v1, v2` into `D` | `1..NUMVERTICES` | confirmed |
| 5–8 | 4 × int | Reserved / unused (likely placeholders for >3 vertices / quad+ indices) | always `0` | likely |
| 9 | int | **1-based surface index** into `SRF` | `1..NUMSURFACES` | confirmed |
| 10–20 | 11 × int | Reserved / unused | always `0` (all 9,940,462 polygons) | unknown |

### `K` — bone

`36 + 2 × count` comma-separated fields (`3,207 / 3,207` base-game records, present when `[SKELETAL]` is set).
Bones form a **1-based left-child / right-sibling tree** (`0` = none/root, verified on all `157` skeletal trees checked).

| Field | Type | Meaning | Base-game values | Confidence |
|---|---|---|---|---|
| 0 | tag | `"K"` | `"K"` | confirmed |
| 1 | string | Bone name | e.g. `"Bone00"`, `"head"`, `"Dummy01"` | confirmed |
| 2 | int | **1-based parent bone index** (`0` = root) | `0..NUMBONES` | confirmed |
| 3 | int | **1-based next-sibling bone index** (`0` = last sibling) | `0..NUMBONES` | confirmed |
| 4 | int | **1-based first-child bone index** (`0` = leaf) | `0..NUMBONES` | confirmed |
| 5–10 | 6 × int | Bone-local bounding box `min_x, min_y, min_z, max_x, max_y, max_z` × `100` (contains all `D` and `BP` vertices bound to this bone) | signed ints | confirmed |
| 11–26 | 16 × int | 4×4 transform matrix, fixed-point with `16384 = 1.0` | always identity `16384,0,0,0, 0,16384,0,0, 0,0,16384,0, 0,0,0,16384` (3,207) | confirmed (value) |
| 27 | int | Unknown flag (`1` on 4 bones named `Dummy01`..`Dummy03`; `0` on 2,991 others) | `0` or `1` | unknown |
| 28–34 | 7 × int | Reserved / unused | `0` | unknown |
| 35 | int | Number of vertex weights `count` | `0..n` | confirmed |
| 36.. | `2 × count` ints | Pairs `vertex_idx, weight` (`1-based` index into `D`, weight `0..1024`) | `1..NUMVERTICES`, `1..1024` | confirmed |

### `BOX`, `N`, `CBOX` — bounding volumes

One each per file (`3,670 / 3,670` in base game).

- **`BOX, min_x, min_y, min_z, max_x, max_y, max_z`** (7 fields, ints): integer bounding box in model units — `floor(float_min)` and `ceil(float_max)` of the unrounded float bounds (`3,356` exact match with `floor/ceil(CBOX)`, `157` differ by ±1 where float bounds rounded to `.000` in `CBOX`). **Confirmed.**
- **`N, cx, cy, cz, r`** (5 fields, ints): bounding sphere center (`0, 0, 0` in all `3,513` static base files) and integer radius `r >= max_distance_from_origin` (`3,513 / 3,513`). **Confirmed.**
- **`CBOX, min_x, min_y, min_z, max_x, max_y, max_z`** (7 fields, floats): float bounding box in model units (`%.3f`), matching `D / 100` within `0.010` across all `3,505` static non-skeletal base files. (For `[SKELETAL]` models, `BOX`/`N`/`CBOX` are in model space while `D` is in bone-local space.) **Confirmed.**

### `M` and `A` — muscle (vertex) animation

Used when `[MUSCLE]` is set (`221` base files; always paired with `[MUSCLE_USE_NORMALS]` in all `221` base, `50` BFERF, and `27` KH `[MUSCLE]` files).

- **`M, <frame_name>, <duration_ms>`** (3 fields, `3,543 / 3,543` in base): declares one keyframe.
  - `<frame_name>` concatenates the animation name and frame number, e.g. `Blink0`, `Blink1`, `open0`, `wind0`. Stripping trailing digits yields `[NUMMUSCLEANIMS]` unique animation names (`217 / 218` non-`VNUM=1.41` base files; the 1 mismatch is truncated `jumppad01.V3O`). **Confirmed.**
  - Total `M` lines equals `[NUMMUSCLEFRAMES]` (`216 / 221` base files; the 5 exceptions are the 3 truncated files and 2 `VNUM=1.41` files without `[NUM*]` headers). **Confirmed.**
  - `<duration_ms>` is the keyframe duration / step time in milliseconds (e.g. `33 + 466 + 34 + 466 + 1 = 1000` ms in `tutplane4.V3O`, `142 + 143*5 + 142 + 1 = 1000` ms in `flag01b.V3O`). **Likely.**
- **`A, <vertex_idx>, <dx>, <dy>, <dz>, <nx>, <ny>, <nz>`** (8 fields, `756,956 / 756,959` complete in base; the 3 incomplete lines are EOF truncations): per-vertex pose for the immediately preceding `M` keyframe.
  - `vertex_idx` is **1-based** into `D` (`1..NUMVERTICES`). **Confirmed.**
  - `dx, dy, dz`: **position delta × 100 relative to the base `D` vertex** (`pos = D.pos + delta`, NOT relative to the previous frame). Keyframes matching the rest pose omit `A` records (`433` frames in base have `0` `A` lines); static regions of a mesh are also omitted (`1,827` frames have `0 < count < NUMVERTICES`). **Confirmed.**
  - `nx, ny, nz`: **absolute normal × 256** for that vertex in that keyframe (not a delta; magnitude ≈ `256`). **Confirmed.**

## Variants and quirks

1. **`[VNUM=1.41]` (62 base, 38 BFERF, 40 KH):**
   Identical record format to `1.43`, except all `[NUMSURFACES=...]` through `[NUMMUSCLEFRAMES=...]` count lines are omitted. Flag lines (`[SKELETAL]`, `[BLENDED]`, `[MUSCLE]`, `[MUSCLE_USE_NORMALS]`) are still present.
2. **`[v3o-Tool]` (40 BFERF, 27 KH):**
   Community-generated animated `.v3o`s. Exact differences from `[VNUM=1.43]`:
   - First line is `[v3o-Tool]` instead of `[VNUM=1.43]`.
   - Usually (37/40 BFERF, 27/27 KH) followed by `[Achtung: Kann nicht in Zmodeler2 geladen werden ohne Animationsverlust]` and `[Attention: Can not be loaded to Zmodeler2 without losing the animation]`.
   - Omits `// <OPTIONS>`, `[MUSCLE]`, `[MUSCLE_USE_NORMALS]`, and all `[NUM*=...]` headers.
   - `SRF` defaults to `f7=2, f10=0, f12=1`.
   - `M` and `A` lines often omit spaces after commas (`M,open0,300`, `A,1984,0,-3197,0, ...`).
   - 5 BFERF and 6 KH `[v3o-Tool]` files have mixed `CRLF`/`CR` line endings; 1 (`Tor_Bayer.v3o`) has two `CBOX` lines.
3. **`[Exporter=Blender2v3o]` (13 BFERF, 1,148 KH) and `[Exporter=ModelConverter]` (4 BFERF, 23 KH):**
   - Omit `// <OPTIONS>` and `[MUSCLE]` / `[MUSCLE_USE_NORMALS]` flags.
   - `Blender2v3o` writes `[NUMMUSCLEANIMS=0]` even when `M`/`A` records exist (`277+` files in KH), and occasionally writes `0` in other `[NUM*]` headers or an empty mesh (`empty.v3o` with only `BOX`, `N`, `CBOX`). Most `Blender2v3o` files use **LF-only** line endings (`13/13` BFERF, `1,045/1,148` KH).
   - `ModelConverter` sometimes writes huge scaled normals (`256000000`) and stale `[NUMSURFACES]`/`[NUMPOLYGONS]` counts.
4. **LF-only and mixed line endings (mods only):**
   Base game is 100% CRLF (`3,670 / 3,670`). BFERF has `64` LF-only (`50` `[VNUM=1.43]`, `13` `Blender2v3o`, `1` `VNUM=1.43]`) and `6` mixed `CRLF`/`CR`; KH has `1,064` LF-only (`1,045` `Blender2v3o`, `19` `[VNUM=1.43]`) and `6` mixed `CRLF`/`CR`.
5. **Vision 3 / `[LEVEL_OF_DETAIL]` files (2 in BFERF: `container001.V3O`, `digger02.V3O`):**
   Header `// Version: 3` and `[LEVEL_OF_DETAIL]`, `SRF` has 18 fields, `D[10..11]` are non-zero, `P` has 20 fields, bounds end with `N`, `BOX`, `5 5, 0`, `CBOX ...` (missing comma after `CBOX`).
6. **Unreadable numbers in `D` (KH, Blender exporter):** some vertices carry 35-digit UVs
   (`t61cso.v3o` lines 7685–7687, `t61csn.v3o`). The line still takes a vertex index: a reader
   that skips it moves every later vertex up, and faces join the wrong points (long stray
   faces over the roof). We read such a number as 0.
7. **Modder typos and broken files:**
   - Trailing empty comma on `D` (104 BFERF files, 138,207 lines) or `K` with `count=0` (24 KH files).
   - Leading blank lines (`78` BFERF files), missing header (`2` BFERF, `2` KH), copyright brackets (`[(C) - Wuppertal Modifikation ...]`, `[Animation by Philip Thaben - 2010]`), un-commented German copyright lines (`3` BFERF, `6` KH `Lanterns/*.v3o`), stray `s` line (`station18m_walls11.V3O`), malformed `M` (`NAW_BFE-RD/Door02.v3o`) or `A` (`D_HDEC_rotor01.v3o`), 18-field `SRF` (`7` KH `Persons/__ Fuchsburg/...`), and `emcase2.v3o` (a binary `DDS` file misnamed `.v3o` in both BFERF and KH).

## Texture paths (`SRF` field 5)

- **Base game:** `4,870` bare filenames (resolved relative to the `.v3o` directory) and `1` backslash relative path (`Textures\boutique01_wardrobe.dds`). Extensions: `.dds` (4,825), `.tif` (39), `.tex` (5), `.jpg` (1), `.tga` (1). Note: `.tif` references (e.g. `ap_camera01.tif`, `carwreck12.tif`) do not exist as `.tif` on disk — only `.dds` exists — confirming the engine falls back to `.dds` by stem when the named extension is missing.
- **Shared folder (confirmed):** base-game models also take textures from `Data/basedata/`
  (316 `.dds`): 98 texture references of base `m05`'s models (e.g. `streetpost01.dds` of
  `Models/Objects/Road Signs/busstop01.V3O`) exist only there. With the model's folder
  first and then `basedata/`, every texture of `m05` resolves.
- **Mods:** Bare filenames (`4,229` BFERF, `5,402` KH), `../` relative paths (`643` BFERF, `440` KH, e.g. `../../Wachen/rohr_tex.png`), `mod:`-prefixed paths (`13` BFERF, `13` KH, e.g. `mod:\Models\Vehicles\Feuerwehr\fw_haspel.png`), `Subdir\file` / `Subdir/file`, empty strings (`45` BFERF, `29` KH), and even author machine paths (`S:\...`, `C:\...`, `15` KH). Extensions are predominantly `.png` (`3,662` BFERF, `4,551` KH) and `.dds` (`1,131` BFERF, `1,181` KH), plus `.jpg`, `.bmp`, `.tga`, `.jpeg`.

How the loader and baker resolve a reference (`src/render/src/model_prepare.cpp`): a `mod:` path as a
virtual path; otherwise relative to the model's folder; then the bare file name in the
model's folder and in `basedata/`; each first with the given extension, then with
`.dds`, `.png`, `.tga`, `.jpg`, `.bmp`. This finds all textures of base `m05` and all but
18 of KH `freeplay` (left: `NoMaterialFound`-style placeholders and `../` paths to
folders the mod does not ship). For a bare filename only, a last fallback tries
the same name and extensions one directory above the model, where related models
sometimes share a texture. It never searches sibling folders.

## Surface opacity

`SRF` field 7 = 2 is drawn alpha-tested (alpha below one half discarded); fences,
trees and nets look right with that (**likely**). The muscle animations play as
rest position + key offset, interpolated linearly between keys over each key's
duration (**likely**: flags such as KH `advertflag06.V3O` wave smoothly).

**Confirmed exception in KH.** The Blender2v3o model used by `HGrKW_01_2` has field 7
set to zero even on its two translucent light covers. All 108 triangle centres on
`century_cover` sample alpha 128. The base and lamps sample 255 on the same atlas.
The prototype has `AlphaReflection` off.

**Confirmed in KH Next Gen.** The Land Cruiser used by `MEK_01_1` has field 7
set to 2 throughout. Both roof beacons share the `L41_cover` surface. Of 840
triangle centres, 822 sample alpha 16–239. All 592 foot and 120 lamp samples
are opaque. A half-alpha cutoff alone makes the covers look solid.

**Confirmed in AUBMP.** The vehicle `1_HLF_1` attaches eleven copies of `bottle.e4p`.
The bottle's vMax model uses mode 0 and its 32 × 32 PNG is transparent black throughout.
`jackhammer.V3O` uses mode 0 with a fully transparent DXT1 texture. The 16 × 16
DXT3 texture of `invisible.V3O` has colours under zero alpha. At larger sizes,
the base game's `tutcenter10_front.dds` has detailed facade artwork under zero
alpha too. The vehicle's own Blender2v3o model `HLF20.v3o` uses one mode 0
surface for the DBS 975 lightbar. Of 204 triangle centres on that surface, 78
sample alpha 16–239 and 122 sample 255.

**Confirmed in FUBMP.** The two DBS 4000 bars on station 1's `MTW_01_1` share a
mode 0 surface with alpha reflection off. Of its 2,536 triangle centres, 1,918
sample alpha 110 or 149, 602 sample 255 and 16 sample transparent black.
The last group sits along both ends of both bars. Treating every triangle
outside the blended set as solid left black patches there.

**OpenEmery heuristics.** With alpha reflection off and no replacement material,
the loader handles these cases as follows.

- For unskinned Blender2v3o mode 0 surfaces without a translucent cover, a decal
  can have holes even when both triangle centres sample solid pixels. Use the
  alpha test if the top RGBA8 or BC1/2/3 level has both clear (alpha below 16)
  and solid (above 239) pixels. Ignore padding and lower mip levels for this test.
- Mode 0 with a completely blank top texture level uses the alpha test, so invisible
  attachments write neither colour nor depth. Up to 64 × 64, zero alpha throughout
  is enough. Larger textures must also be black throughout to preserve artwork.
  This check supports RGBA8 and BC1/2/3.
- For unskinned Blender2v3o surfaces in mode 0 or 2, sample the top RGBA8, BC2 or BC3
  level at each triangle's UV centre. Blend triangles sampling alpha 16–239 when
  they form a majority, or when at least eight triangles and at least 1/16 of the
  surface's triangles qualify. The thresholds limit false matches at cutout edges.
  Once a mixed surface qualifies, alpha-test the remaining triangles if the
  texture has holes, even in mode 0. This keeps the opaque housing in the depth
  and shadow passes while cutting out the transparent patches. A cover occupying
  very few triangles or sharing a triangle with the housing can still look opaque.

With an OpenEmery [reflection mask](../modding/materials.md#reflective-paint-on-models),
the base texture's alpha always describes opacity, regardless of `AlphaReflection`.
Unskinned surfaces use the triangle-centre test above regardless of exporter and
without the minimum count or fraction. A windscreen can occupy only a few triangles
on a vehicle with thousands of triangles using the same atlas. Modes 0 and 2 also
use the alpha test for holes in the remaining opaque parts.

## Short payloads (3 base-game files)

All 3 files listed in [container.md](container.md) decompress cleanly up to the truncation point and contain complete headers, `SRF`, `D`, `P`, `BOX`, `N`, `CBOX`, and most of the `M`/`A` muscle animation block, cutting off mid-`A` record near the end:

| File | Decompressed / Declared | Header counts | Parsed before EOF | Missing at end |
|---|---:|---|---|---|
| `Models/Objects/ObjectChildren/fgr_t_rotor.V3O` | 4,193,537 / 4,301,410 | 4 anims, 197 frames, 724 verts | 192 `M` frames (`0..191`), truncates mid-line at `A, 58` | Rest of frame 191 `A`s + frames `192..196` (107,873 bytes) |
| `Models/Objects/ObjectChildren/phc_rotor.V3O` | 979,748 / 1,017,794 | 4 anims, 93 frames, 374 verts | 88 `M` frames (`0..87`), truncates mid-line at `A, 297` | Rest of frame 87 `A`s + frames `88..92` (38,046 bytes) |
| `Models/Objects/Equipment/jumppad01.V3O` | 394,618 / 481,453 | 3 anims, 22 frames, 488 verts | 18 `M` frames (`0..17`), truncates mid-line at `A, 384` | Rest of frame 17 `A`s + frames `18..21` (86,835 bytes) |

(Note: BFERF ships an uncompressed `Models/objects/Equipment/jumppad01.V3O` whose final 86,835 bytes after `A, 384` are zero-padded with `0x00` bytes.)

## Implementation

`src/codec/src/legacy/v3o.cpp` reads `.v3o` into `oe::model::Mesh` (no writer: models
are converted to the native format, not written back).

- **Simulation reads.** `read_v3o_summary` scans for the first valid `CBOX` and,
  for aircraft, the `M` records for rotor timings. It shares the full reader's
  record parsing and skips vertex and triangle data. Missing bounds, baked
  models and records requiring encoding detection use the full reader. A
  script spawn reuses the body model read for both size and rotor timing.
- **Lenient by design.** Lines that cannot be used are skipped and reported as
  warnings (grouped by kind, with a count); the reader fails only when the file has
  no model records (e.g. the DDS texture misnamed `emcase2.v3o`). `[NUM*]` counts
  and flag lines are ignored; records are read to the end of the file.
- **Skinning.** `Mesh::skin[v]` lists `(bone, weight, local position, local normal)`
  per vertex, exactly what the file stores: the first bone in `K` order takes the `D`
  position, every further bone the `BP` record for `(vertex, bone)`.
- **Muscle animation** becomes `Mesh::morph_animations`: keys grouped by the name
  prefix of `M` lines, each key holding sparse `(vertex, position offset, normal)`.
- **Unknown `SRF` fields** are kept in `MeshMaterial::extra` as `srf<N>` (N = field
  number in the table above), so nothing is lost until their meaning is known.
- Normals are normalized on read (this also repairs `ModelConverter`'s huge normals).

`oe-tool corpus`:

| Corpus | Read | Clean | With warnings | Rigid / morph / skinned |
|---|---|---|---|---|
| Base | 3670/3670 | 3666 | 4 | 3284 / 221 / 165 |
| BFERF | 2829/2830 | 2801 | 28 | 2374 / 339 / 116 |
| KH | 3203/3204 | 3176 | 27 | 2603 / 412 / 188 |

The game-data test (`tests/codec/test_v3o_game_data.cpp`) checks the base-game totals
against the survey above: 1,507,646 vertices, 943,242 triangles, 3,207 bones,
3,543 morph keys, 756,956 morph vertices, 89,903 skinned vertices with weights
summing to 1, and every rigid vertex inside `CBOX`.

**New finding (confirmed):** 20 BFERF and 17 KH skinned models give a vertex a
second bone through `K` weights but have no `BP` record for that `(vertex, bone)`.
The reader then uses the `D` position for that bone too and warns. How the original
engine places such a vertex is **unknown**.

**Influence count (confirmed):** no skinned vertex in base, BFERF or KH has more than
four bone influences (`oe-viewer --check-prototypes`, which loads every prototype's
models), matching the exporter's `MaxNumBones` of 2 or 4. The renderer skins on the
GPU with four influences per vertex (decision D-014); a vertex with more would keep
its four strongest.

## Open questions

- Exact bit definitions of `SRF[6]` (`517` vs `5`), `SRF[3]` (`0` vs `2`), `SRF[11]` (`-1, 0, 1, 4, 9, 29, 39, 79`), `SRF[12]` (`0` vs `1`), and `SRF[14..16]` (whether diffuse, ambient, or emissive color) against actual rendered output in `Em4.exe`.
- Exact meaning of `K[27]` (`1` on `Dummy01`–`Dummy03`) and whether `K[11..26]` is ever non-identity when exported differently, or how `.vmo` bind poses interact with `K`.
- How `Em4.exe` handles the 3 truncated muscle-animation files at runtime (ignores truncated line / stops reading `M`/`A` at EOF, or fails to load).
