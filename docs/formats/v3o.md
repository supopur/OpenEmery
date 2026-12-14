# `.v3o` — model

A **text file** written by the Vision 3ds Max exporter ("vMax", version 4.7.2),
ASCII. Base-game files are wrapped in the [compressed container](container.md);
mods often ship them uncompressed (BFERF: 2752 of 2830 plain).

Variants a reader must accept (seen in BFERF):
- CRLF (normal) or LF-only line endings.
- First line `[v3o-Tool]` instead of `[VNUM=1.43]`: files written by a community
  tool. Layout of those not yet compared in detail.

## Layout

```
[VNUM=1.43]                 format version; 1.43 in all sampled files
// <OPTIONS> ...            exporter settings as "// Key: value" comment lines
[SKELETAL]                  optional flag: model has bones (K records)
[MUSCLE]                    optional flag: model has vertex ("muscle") animation
[MUSCLE_USE_NORMALS]        optional, with [MUSCLE]
[NUMSURFACES=n]
[NUMVERTICES=n]
[NUMBLENDVERTS=n]
[NUMBONES=n]
[NUMMUSCLEANIMS=n]
[NUMMUSCLEFRAMES=n]
SRF, ...   × NUMSURFACES    materials
K, ...     × NUMBONES       bones with vertex weights
D, ...     × NUMVERTICES    vertices
P, ...     × NUMPOLYGONS    polygons
A, M, ...                   seen in other files; meaning unknown (likely muscle animation data)
BOX, ...                    integer bounding box
N, ...                      bounds; last field likely bounding sphere radius
CBOX, ...                   float bounding box
```

Records are comma-separated, one per line, first field is the tag.
Based on 400 sampled files; tag counts there: D 536774, P 328844, A 157109,
SRF 696, M 611, plus one each of the header/bounds lines per file.

## Coordinates

- Z is up (flat ground normals are `0, 0, 256`).
- `D` positions are fixed-point: value / 100 = model units. Evidence:
  `D` x = −1146626 ↔ `CBOX` x = −11466.265. **Likely.**
- Model units are probably centimeters (a map tile model spans ~245 × 205
  units ×100). **Unknown**, to check against in-game sizes.

## Records

### `SRF` — surface/material, 19 fields
`SRF, <name>, 0, 0, 0, <texture file>, 517, 0, 0, 0, <empty>, 0, …`
- field 1: material name (may contain spaces, e.g. `19 - Default`)
- field 5: diffuse texture file name; any extension (`.dds`, `.tif`, `.jpg`,
  `.tex`) — the engine resolves it to an existing texture. **Likely.**
- field 6: `517` common; flags. Others unknown.

### `D` — vertex, 13 fields
`D, x, y, z, nx, ny, nz, u, v, 0, 0, 0, 0`
- x, y, z: position × 100 (**likely**)
- nx, ny, nz: normal × 256 (**likely**; unit length ≈ 256)
- u, v: texture coordinate × 1024 (**likely**)
- last four: unknown (second UV set? color?), zero in samples

### `P` — polygon, 21 fields
`P, 3, v0, v1, v2, 0, 0, 0, 0, s, 0, …`
- field 1: vertex count (3 in samples)
- v0..v2: vertex indices, **1-based** (max index = NUMVERTICES) — **likely**
- field 9: surface index, 1-based — **likely**

### `K` — bone
`K, <name>, <index>, <parent?>, <?>, bbox×6, matrix 4×4 (1.0 = 16384), …, <count>, (vertex, weight×1024) × count`
Weights are fixed-point with 1024 = 1.0. **Likely.**

### `BOX`, `CBOX`, `N`
- `BOX`: min xyz, max xyz, integers (rounded `CBOX`)
- `CBOX`: min xyz, max xyz, floats
- `N, 0, 0, 0, r`: probably bounding sphere center and radius

## Open questions

- Meaning of `A` and `M` records and the muscle animation layout.
- Polygons with more than 3 vertices: do they exist?
- Remaining `SRF` and `P` fields (flags, shaders, lightmaps, double-sided).
- Compare with the community Blender importer when available.
