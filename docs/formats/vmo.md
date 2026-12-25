# `.vmo` — skeletal animation

Skeletal animation and bind-pose data paired with skeletal [`.v3o`](v3o.md) models. All integers and IEEE 754 floats are little-endian. Strings are null-terminated ASCII/Latin-1.

**Parsed completely (all bytes consumed):** 416 of 416 files across all three corpora (3,533 clips, 1,166,030 bone-frame matrices).

| Corpus | Total | `VMOTC` | `VMOTA` | Clips | Matrices | Containerized |
|---|---:|---:|---:|---:|---:|---:|
| Base game (`Data/`) | 170 | 114 | 56 | 491 | 115,962 | 0 |
| BFERF v1.0.2 | 88 | 54 | 34 | 1,550 | 539,394 | 0 |
| Královské Hradiště | 158 | 128 | 30 | 1,492 | 510,674 | 0 |
| **Total** | **416** | **296** | **120** | **3,533** | **1,166,030** | **0** |

Any file may in principle be wrapped in the [compressed container](container.md) at the VFS layer, though 0 of 416 surveyed `.vmo` files are containerized.

Print or survey files with `python3 -I tools/vmo_survey.py <file.vmo>` or `--survey <dir>`.

## File layout

### Header (16 bytes)

| Offset | Size | Type | Meaning | Confidence |
|---|---:|---|---|---|
| `0x00` | 5 | `char[5]` | Magic: `"VMOTC"` (296 files) or `"VMOTA"` (120 files) | **confirmed** |
| `0x05` | 1 | `u8` | Format version; always `1` (416 / 416 files) | **confirmed** |
| `0x06` | 2 | `u16` | `nClips` — number of animation clips in this file | **confirmed** |
| `0x08` | 4 | `u32` | `totalFrames` — equals `sum(nFrames)` across all clips (416 / 416 files) | **confirmed** |
| `0x0c` | 4 | `u32` | `nBones` — number of bones per clip/frame (416 / 416 files) | **confirmed** |

Followed immediately by `nClips` sequential clip records, consuming the entire file with zero trailing bytes.

### Clip record (repeated `nClips` times)

| Offset (rel) | Size | Type | Meaning | Confidence |
|---|---|---|---:|---|
| `0` | `len + 1` | `cstr` | Clip name (2–19 chars + `\0`, e.g. `"BindPose"`, `"BoneReference"`, `"idle"`, `"rotate"`); unique within each file (416 / 416) | **confirmed** |
| … | 17 | `u8[17]` | Reserved / padding; `0x00` in all 3,533 clips | **unknown** (layout/value **confirmed**) |
| … | 2 | `u16` | `nFrames` — keyframe count for this clip (`>= 1` in all 3,533 clips) | **confirmed** |
| … | 2 | `u16` | `nBones` — always equals header `nBones` (3,533 / 3,533 clips) | **confirmed** |
| … | `nFrames * bboxSize` | `i16[6]` or `i32[6]` | Per-frame bounding box `(min_x, min_y, min_z, max_x, max_y, max_z)` in model units; `bboxSize = 12` (`6 × i16`) for `VMOTA`, `24` (`6 × i32`) for `VMOTC` | **confirmed** |
| … | `max(0, nFrames - 1) * 4` | `u32[]` | Time deltas in milliseconds between consecutive keyframes (`frame[i]` → `frame[i+1]`) | **confirmed** |
| … | 4 | `u32` | Unknown flag/count; always `1` (3,533 / 3,533 clips) | **unknown** (value **confirmed**) |
| … | `nFrames * 24` | `u8[]` | Per-frame zero block; all `0x00` in all 3,533 clips | **unknown** (size/value **confirmed**) |
| … | variable | `Bone[nBones]` | Bone tracks (see below) | **confirmed** |

### Bone track (repeated `nBones` times per clip)

| Offset (rel) | Size | Type | Meaning | Confidence |
|---|---|---|---:|---|
| `0` | `len + 1` | `cstr` | Bone name (4–19 chars + `\0`), matching `.v3o` `K` record names in order | **confirmed** |
| … | `nFrames * 64` | `f32[16][nFrames]` | Row-major `4×4` affine transform matrix per keyframe, parent-relative (local space) | **confirmed** |

Every clip in a multi-clip `.vmo` lists the exact same bone names in the exact same order (416 / 416 files).

## Bone transforms and coordinates

- **Matrix layout:** Row-major `4×4` `f32` matrix using column-vector convention (`M * v`):
  - Indices `[0..2]`, `[4..6]`, `[8..10]`: upper-`3×3` rotation submatrix (orthonormal, unit row length across all 1,166,030 matrices).
  - Indices `[3, 7, 11]`: local translation `(tx, ty, tz)` in `.v3o` model units (same scale as `CBOX`, i.e., `D` vertex coords / 100).
  - Indices `[12..15]`: always `(0.0, 0.0, 0.0, 1.0)` (1,166,030 / 1,166,030 matrices). **Confirmed.**
- **Local vs world space:** Each matrix is **parent-relative** (local bone transform), not model-space. Composing `world[bone] = world[parent] * local[bone]` in `captain01.VMO` `BindPose` using the parent indices from `captain01.V3O` `K` records reproduces the exact human T-pose world joint positions (`foot_l` z ≈ 5.98, `anchor` z ≈ 55.35, `head` z ≈ 94.60, matching `CBOX` z = `[-0.22, 108.61]`). **Confirmed.**
- **Skeleton topology lives in `.v3o`:** `.vmo` stores bone names and local transforms, not parent indices. The parent link (`1`-based bone index, `0` = root) is field 2 of each `K` record in the paired `.v3o`. All 408 `.vmo` files that pair with a skeletal `.v3o` match its `K` record bone names 1:1 in exact order. **Confirmed.**

## Timing and keyframes

- **Variable keyframe intervals:** Keyframes are not stored at a fixed frame rate. Instead, `nFrames - 1` `u32` values store the millisecond step between consecutive keyframes (range `0`–`10,333` ms; common values `33`/`34`, `66`/`67`, `100`, `133`/`134`, `166`/`167`, `333`/`334` correspond to 30 fps NTSC ticks). **Confirmed.**
- **Bounding boxes:** `BindPose` / `BoneReference` frame 0 bbox equals the truncated/rounded `CBOX` of the paired `.v3o` (e.g., `captain01`: `CBOX` `(-8.041, -34.193, -0.218, 12.217, 34.117, 108.608)` vs `.vmo` `(-8, -34, 0, 12, 34, 108)`; `crane01`: `CBOX` `(-456.016, ...)` vs `.vmo` `(-456, ...)`). **Confirmed.**
- **Events:** No animation event track or string/marker table exists in any surveyed `.vmo` file (all bytes are accounted for, and the `17`-byte and `nFrames * 24`-byte reserved regions are uniformly `0x00`). **Confirmed.**

## Variants and quirks

- **`VMOTA` vs `VMOTC`:** Differ only in per-frame bounding box width (`6 × i16` = 12 bytes in `VMOTA`, `6 × i32` = 24 bytes in `VMOTC`). All 120 `VMOTA` files are 20-bone `Models/Persons/` files (118 single-clip `BindPose`, plus `alien.VMO` and `alien2.vmo` with 4 clips); `VMOTC` is used for vehicles, objects (`crane01`) and multi-clip libraries (`adult_anim.vmo`, animals, paramedics). **Confirmed.** The choice is not driven by the bounds' range: all 416 files' bounds fit in `i16` (largest magnitude `1418` in the base game, `203` in both mods), including all 296 `VMOTC` files, so the variant cannot be derived from the data and a writer must be told which one to use. **Confirmed.**
- **Zero-millisecond intervals:** Three distinct clips have `0` ms intervals (`adult_anim.vmo` `drunkenwaiting2` and `mg_shoot01`, plus `wolf01.VMO` `dead` with `(0, 33)`). Readers must avoid division by zero when interpolating across a `0` ms step. **Confirmed.**
- **Loop endpoints:** Many looping clips (e.g., `barge10` `rotate`, `alien` `alienidle`, and 79 of 109 `mode="1"` clips in `adult_anim.vmo`) store `frame[nFrames - 1] == frame[0]`, so the `nFrames - 1` intervals cover the full loop duration. **Confirmed.**
- **Clip 0 naming:** Single-pose reference clips are named `"BindPose"` (most persons/animals) or `"BoneReference"` (`crane01.VMO`, `superrobot01.VMO`, `sheep01.VMO`, `wolf01.VMO`). **Confirmed.**

## Cross-file references (`.e4p`, `.v3o`, `Specs/animationinfo.xml`)

No `.e4p`, `.v3o`, `.script`, or `Specs/*.xml` file references a `.vmo` path explicitly (0 occurrences across all three corpora). Instead, `.vmo` files are resolved implicitly:

1. **Per-model `.vmo`:** A prototype's `ModelName` (e.g. `mod:Models/Objects/Construction/crane01.V3O`) pairs with the `.vmo` of the same path and stem (`crane01.VMO`). Across all three corpora, 408 of 411 `.vmo`s with a matching-stem `.v3o` share the exact `K` bone list.
   - Five `.vmo`s lack a same-corpus/base same-stem `.v3o`: `Data/Models/Persons/adult_anim.vmo` (shared library), `Data/Models/Persons/Ambulance/doctorf.VMO`, BFERF `BePo.VMO`, KH `H_FWM_.VMO`, and KH `Models/Persons/__ Bieberfelde/rescuedog.VMO`.
   - Three watercraft `.vmo`s (`barge10.VMO`, `yacht10.VMO`, `yacht11.VMO`) have 1 bone (`bone01`, clip `rotate`), while their `.v3o`s have `[NUMBONES=0]` and their `.e4p`s do not use `rotate`.
2. **Shared adult person library (`Data/Models/Persons/adult_anim.vmo` + `Data/Specs/animationinfo.xml`):**
   - Standard 20-bone person prototypes (e.g., `captain01.e4p`, `civilboy01_blue.e4p`) have an empty `<animations/>` node in `.e4p` and `<defanim name="idle"/>` (or `idle_i`, `idlefemale`, etc.). Their per-model `.vmo` contains only `BindPose` (1,528 bytes, e.g. `captain01.VMO`)—or in some mod prototypes (e.g., BFERF `ADAC.V3O`), no per-model `.vmo` exists at all.
   - `adult_anim.vmo` (`VMOTC`, 187 clips, 3,067 frames, 20 bones `anchor`..`foot_r`) supplies the shared clip data.
   - `Data/Specs/animationinfo.xml` (UTF-16LE XML with BOM, `<animationinfo><adultset>`) supplies `mode` (`0` = one-shot, `1` = looping) and `speed` (`1.0` in all entries) for 186 of those clips. Quirk: `animationinfo.xml` lists 187 `<animation>` elements, but `"BindPose"` appears twice and `"zombiewalk"` (clip 1 in `adult_anim.vmo`) is omitted.
   - Note that per-model `BindPose` bone translations can differ slightly from `adult_anim.vmo` clip 0 (e.g., `captain01.VMO` has `head` tx = `4.95` vs `6.29` in `adult_anim.vmo`), whereas `civilboy01_blue.VMO` shares `adult_anim.vmo`'s exact `BindPose` bone translations. **Confirmed.**
3. **Self-contained skeletal prototypes:** Animals, `alien`/`alien2`, `paramedic*` (42 bones: two 20-bone person rigs + 2 stretcher dummies), and animated vehicles/objects (`crane01`, `fgrb`, `flb`, `lighthouse01_light`) declare `<animation name="..." mode="..." speed="..."/>` nodes directly inside `.e4p` and store all clips in their own `.vmo`. (Minor data bugs exist in base/mods, e.g. `paramedic_upgradedinjured.e4p` references `paramedicrun2` which is absent from `paramedic_injured_upgraded.VMO`, and `deer01.e4p` references `BoneReference` while `deer01.VMO` calls it `BindPose`.)
4. **Non-`.vmo` animations:** Prototypes using vertex (`[MUSCLE]`) animations (trees `wind`, doors `open`/`close`, `flood`, etc.) have `.v3o` vertex animation data and no `.vmo` file.

## Implementation

- Model: `oe::model::SkeletalAnimationSet` → `AnimationClip` (name, `key_times_ms`, `key_bounds`, `tracks`) → `BoneTrack` (bone name, one `Mat4` local transform per key), in [`src/model/include/oe/model/animation.hpp`](../../src/model/include/oe/model/animation.hpp). Key intervals become absolute key times (first key at `0`); stored integer bounds become float `Aabb`s (exact, since a `VMOTC` value above `2^24` in magnitude is rejected); matrices map index `r*4+c` to `m[r][c]`. Lengths stay in model units: their scale in metres is not known yet.
- Codec: `read_vmo` / `write_vmo` in [`src/codec/include/oe/codec/legacy/vmo.hpp`](../../src/codec/include/oe/codec/legacy/vmo.hpp) and [`src/codec/src/legacy/vmo.cpp`](../../src/codec/src/legacy/vmo.cpp). The variant (`VmoVariant::Int16Bounds` = `VMOTA`, `Int32Bounds` = `VMOTC`) is reported by the reader and passed to the writer. Names are decoded as Windows-1252 to UTF-8 and encoded back.
- Fields of unknown meaning are not in the model: the reader fails unless the 17 reserved bytes and the per-key block are zero and the flag is `1`. It also fails on a version other than `1`, a clip bone count different from the header, trailing bytes, and a file with no clips but a non-zero bone count. A mismatched header key total is accepted when all clips and EOF are valid (some mods ship `.vmo` files with a stale header key total).
- The writer reproduces every corpus file byte for byte from the model plus the variant.
- Tests: [`tests/codec/test_vmo.cpp`](../../tests/codec/test_vmo.cpp) (synthetic files), [`tests/codec/test_vmo_game_data.cpp`](../../tests/codec/test_vmo_game_data.cpp) (base game, needs `OE_GAME_DIR`). `oe-tool corpus` reports the read and round-trip counts.

| Corpus | Read | `VMOTA` | `VMOTC` | Byte-exact round trip |
|---|---:|---:|---:|---:|
| Base game (`Data/`) | 170 / 170 | 56 | 114 | 170 / 170 |
| BFERF v1.0.2 | 88 / 88 | 34 | 54 | 88 / 88 |
| Královské Hradiště | 158 / 158 | 30 | 128 | 158 / 158 |

Child scaling comes from the [person prototype](e4p.md#person-data) and applies independently of the clip.

## Open questions

- Meaning of the 17 zero bytes after each clip name, and the `u32` (`1`) + `nFrames * 24` zero bytes after the keyframe intervals (possibly unused exporter tracks such as root motion, per-frame events, or velocity bounds).
- Exact fallback/retargering rules in `Em4.exe` when combining a per-model `BindPose` `.vmo` (or a skeletal `.v3o` with no `.vmo`, like BFERF `ADAC.V3O`) with `adult_anim.vmo` (e.g., whether translations are taken from the model's `BindPose` and only rotations from `adult_anim.vmo`).
- What decides `VMOTA` vs `VMOTC` in the original exporter (not the bounds' range, see above).
- Exact lookup rule for `adult_anim.vmo` (hardcoded path for 20-bone skeletons or driven by `Role`/`Gender` in `.e4p`).
