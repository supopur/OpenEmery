# `.smu` — precomputed soot ("Smutpatch") decal mesh

A headerless binary array of 40-byte vertex records storing precomputed burn/soot
projection grids ("Smutpatches") paired with `.e4p` prototypes. None of the
surveyed `.smu` files use the `0x1337C0D3` compressed container.

## Purpose

When a building or object burns, Emergency 4 renders projected soot decals over
its geometry using the `Smut` effect in [`shader.vsf`](vsf.md). Rather than
raycasting the prototype mesh at runtime, the editor (`FireChildEditor.xml`)
precomputes a `width × height` vertex grid per `<Smutpatch>` node by casting rays
from `(centerX, centerY, centerZ)` toward `(targetX, targetY, targetZ)` within
`rayradius`, storing the resulting surface positions, normals, and UVs in a
companion `.smu` file.

## File counts

| Corpus | Total `.smu` | Empty (0 B) | Non-empty | Matched to `.e4p` | Missing `.e4p` |
|---|---|---|---|---|---|
| Base game (`Data/`) | 635 | 454 | 181 | 632 / 632 | 3 (all 0 B) |
| BFERF v1.0.2 | 120 | 1 | 119 | 120 / 120 | 0 |
| Královské Hradiště | 104 | 2 | 102 | 103 / 103 | 1 (`DepotA.smu`, 2280 B) |

All 859 `.smu` files across all three corpora have sizes divisible by 40
(`28,731` records in base game, `16,102` in BFERF, `11,350` in Královské Hradiště;
`56,183` records total).

## Binary layout

No file header. The file is a contiguous sequence of `N` 40-byte vertex records
(little-endian IEEE 754 `float32`), where `N = sum(width * height)` across every
`<Smutpatch>` node in the sibling `.e4p`:

| Offset | Size | Type | Meaning | Confidence |
|---|---|---|---|---|
| `0` | 12 | `f32[3]` | `x, y, z` vertex position in prototype local space | **confirmed** |
| `12` | 4 | `f32` (`0x00000000`) | Always `0.0` (`0x00000000` in all 56,183 records); 16-byte vector padding | **confirmed** (value) / **likely** (padding) |
| `16` | 12 | `f32[3]` | `nx, ny, nz` surface normal: unit length (`\|n\| ≈ 1.0`) or `(0, 0, 0)` on missed ray | **confirmed** |
| `28` | 4 | `f32` (`0x00000000`) | Always `0.0` (`0x00000000` in all 56,183 records); 16-byte vector padding | **confirmed** (value) / **likely** (padding) |
| `32` | 8 | `f32[2]` | `u, v` texture coordinates in `[0.0, 1.0]` (uninitialized on failed samples) | **confirmed** |

## Linkage with `.e4p` and other files

- **No explicit `.smu` path in `.e4p`.** Across all corpora, no file references
  the `.smu` extension literally. The engine derives `<prototype_stem>.smu` from
  the `.e4p` path (**confirmed** across 855/855 matched `.e4p`–`.smu` pairs with
  zero size mismatches).
- **`.e4p` tree location.** `<Smutpatch>` nodes always appear under
  `/Prototype/Children/FireChild` (**confirmed** across all 182 base-game `.e4p`
  files that contain them, `475` patches total).
- **`<Smutpatch>` attributes** (10 attributes present on all `1109` nodes across
  base `475`, BFERF `300`, KH `334`):
  `width`, `height` (`int`), `centerX`, `centerY`, `centerZ`, `rayradius`,
  `targetX`, `targetY`, `targetZ` (`float`), and `smuttex` (`string`).
- **Texture references (`smuttex`).** `smuttex` names a bare filename (e.g.
  `dummysmut.tga`, `concrete_dark03.tga`, `roof_wooden03.tga`), resolved under
  `Data/Textures/Smut/<smuttex>` (**confirmed** in base game; no `mod:` prefix).

## Variants and quirks

- **Zero-byte files.** Prototypes whose `<FireChild>` has no `<Smutpatch>` or
  only `0 × 0` patches still frequently have an empty `0`-byte `.smu` file
  (454 of 635 in base game).
- **Orphaned `.e4p` / `.smu` files.** Base game `Prototypes/OpenHouses/postbuilding01/postbuilding01_floor.e4p`
  defines 4 non-zero `<Smutpatch>` nodes (43 vertices) with no `.smu` file on
  disk. Conversely, Královské Hradiště has `Prototypes/Houses/_Fuchsburg/DepotA.smu`
  (57 records) without a matching `DepotA.e4p` in that folder (its `DepotA_*`
  open-house prototypes live under `Prototypes/OpenHouses/DepotA/`).
- **Missed raycasts (`n = 0`).** `735` records in base, `521` in BFERF, and
  `1123` in KH have `nx = ny = nz = 0.0`. Every non-zero normal across all 56,183
  records is unit-length within `±0.05`. Some missed records (e.g.
  `deserthouse01_2.smu`) also have `pos = (0, 0, 0)` and uninitialized `uv`
  floats.

Inspect or survey files with `python3 -I tools/misc_formats.py smu <file.smu | --survey DIR>`.

## Grid layout

- **All patches are square** (`width == height`): **confirmed** for every
  `<Smutpatch>` of every prototype that has a non-empty `.smu` (base 471,
  BFERF 291, KH 326 patches). So the data cannot tell whether `width` or `height`
  is the row length.
- **Concatenation.** Each file is the patches' grids one after another: the summed
  `width × height` equals the record count in every matched non-empty file
  (**confirmed**, 181 + 119 + 101 files). The grids follow `.e4p` node order
  (**likely**: the per-grid UV corner pattern below holds when grids are split in
  that order).
- **Order inside a grid: row-major, `u` along a row, `v` from row to row**
  (**likely**). For vertices with a non-zero normal, the first vertex of each row
  has `u = 0.0` in 97% of cases (6441 of 6666), the last `u = 1.0` (99%), the first
  row `v = 0.0` (99%) and the last row `v = 1.0` (99%) across all three corpora; the
  exceptions are consistent with the UV refinement that moves samples inward.
- **UV range.** Every vertex with a non-zero normal has `u, v` in `[0, 1]` except one:
  KH `Prototypes/Houses/_Fuchsburg/TestHaus_2.smu` record 0 has `u ≈ -32.36` and
  `v` = the denormal bit pattern `0x00000002`.

## Open questions

- Triangulation of a grid (e.g. which diagonal, and whether triangles that touch a
  missed `n = (0, 0, 0)` vertex are skipped).
- Whether `width` or `height` is the row length (all known patches are square).
- Exact raycast/UV refinement algorithm producing quantized UV steps such as
  `0.75` and `0.875` in `3 × 3` grids.

## Implementation

- Model: `oe::model::DecalMesh` / `DecalVertex` in
  [`src/model/include/oe/model/decal.hpp`](../../src/model/include/oe/model/decal.hpp):
  a flat vertex list (position, normal, uv); values kept as stored (units are the
  prototype mesh's, not converted). Grid sizes are not stored there; they come from
  the prototype's `<Smutpatch>` nodes.
- Codec: `read_smu` / `write_smu` in
  [`src/codec/include/oe/codec/legacy/smu.hpp`](../../src/codec/include/oe/codec/legacy/smu.hpp)
  and `src/codec/src/legacy/smu.cpp`. An empty file reads as an empty mesh. The
  reader rejects a size that is not a multiple of 40 and any padding word other than
  `0x00000000` (so `-0.0` is rejected too); the writer emits zero padding and copies
  float bits unchanged, so garbage `uv` of missed samples round-trips exactly.
- Tests: `tests/codec/test_smu.cpp` (synthetic) and
  `tests/codec/test_smu_game_data.cpp` (all base-game files, needs `OE_GAME_DIR`).
- Corpus check: `oe-tool corpus` reports `smut patches (.smu)`.

| Corpus | Read | Empty | Non-empty | Byte-exact round trip |
|---|---|---|---|---|
| Base game (`Data/`) | 635 / 635 | 454 | 181 | 635 / 635 |
| BFERF v1.0.2 | 120 / 120 | 1 | 119 | 120 / 120 |
| Královské Hradiště | 104 / 104 | 2 | 102 | 104 / 104 |
