# Material maps

The viewer and game read two optional RGBA data textures per material.
Use linear, straight-alpha PNGs up to 8192 pixels on either side. The
original texture supplies base color and opacity. Data maps are separate
assets, with no change to the original files. No shader permission is
needed for texture maps.

| Suffix | R | G | B | A |
|---|---|---|---|---|
| `.surface.png` | tangent normal X | tangent normal Y | height | roughness |
| `.response.png` | metallic | ambient occlusion | emission | dielectric F0 |

Normals point along increasing U and V. Encode zero as 128 and +1 as
255. The shader reconstructs positive Z. Height 0.5 is the reference
surface. Black recedes and white rises. Roughness 0 is smooth. Occlusion 1
leaves the light intact. Emission multiplies the base color. F0 is the
fraction reflected at normal incidence. Export without premultiplication,
including when a channel is zero.

## Where to put the files

Append the suffix to the **complete virtual path**, including its extension.
The same relative path works in an overlay mod. For example, a material for
`Textures/Detailpoly/paving.dds` has these files.

```text
Textures/Detailpoly/paving.dds.surface.png
Textures/Detailpoly/paving.dds.response.png
```

- Models use the resolved albedo path. To override one material independently,
  use `Models/engine.glb.materials/0.surface.png` and
  `Models/engine.glb.materials/0.response.png`. Indices start at zero.
  Each supplied map takes priority over that texture's shared map.
- Road and sidewalk detail polygons, decals and water use their resolved
  texture paths. Detail polygons modulate an already lit surface, so their
  highlights and emission are multiplicative. Water uses the moving UVs,
  mapped waves, roughness, F0, occlusion and emission.
- For a map opened as `Maps/freeplay.e4m`, use
  `Maps/freeplay.e4m.surface.png` and `Maps/freeplay.e4m.response.png`.
  Cover the whole terrain north up. All 256 chunks sample this image.
  For more resolution, put individual pairs under
  `Maps/freeplay.e4m.materials/0.surface.png` etc. Chunk 0 is northwest,
  15 northeast, 255 southeast. Supplying either chunk map replaces the
  whole-map pair for that chunk. Use matching edges.
- A pair comes from one mod: the highest mounted one that has either file. A file it lacks
  is absent, not taken from a mod below. A bad file is reported and left out. Without maps the
  material is shaded as before.
- A file is at most 8192 pixels on a side and 256 MB, checked before decoding. Maps over 4096
  are halved. All maps of a game together use at most 512 MB on the graphics card, mipmaps
  included; maps past that are left out with a warning.

## Packing individual channels

`oe-tool material-pack` takes the output base followed by seven positional
inputs in this order.

```sh
oe-tool material-pack --out "$MOD/Textures/Detailpoly/paving.dds" \
  normal.png height.png roughness.png metallic.png ao.png emission.png f0.png
```

The normal input supplies RG. Other inputs supply red, or a number from 0
to 1. All images must have equal dimensions. A number in place of the
normal image computes normals from the supplied height using periodic
central differences with that strength (a 16-bit PNG height keeps its precision for this).
Use zero for a flat normal. A file whose name is a number is read as a file. An
all-numeric invocation makes a 1 × 1 pair. The tool writes or replaces
both PNGs, both or neither. This example bakes a nonmetal surface from a height map.

```sh
oe-tool material-pack --out "$MOD/Textures/Detailpoly/paving.dds" \
  2 height.png 0.72 0 1 0 0.04
```

The values in this example are author choices. The loader never selects
materials by mod name, file-name keywords or pavement color.

## Writing your own shading

Copy [material_maps.glsl](../../src/drivers/shaders/material_maps.glsl)
to `OpenEmery/Shaders/` and edit the sampling, UV displacement or channel
interpretation. [Compile your shaders](graphics.md) to update all affected
stages. You can also replace the complete stage. `map_flags.xy` indicates
which maps exist. `map_uv.xy` and `map_uv.zw` give scale and offset.

Mesh stages use sampler slots 14 and 4 for surface and response. With
no corresponding map, those slots hold the legacy burn and reflection
pictures. Mapped meshes use the authored response in place of legacy shine,
and a surface map replaces the legacy burn image with uniform charring.
Detail uses slots 1 and 2, water 7 and 8. The maps are mipmapped and
sampled as linear data. Parallax changes texture coordinates. Collision,
silhouettes, shadow geometry and ray intersections still use the mesh.

## Replacing the painted ground with a material

A detail polygon normally multiplies the floor by a grayscale image (its
*Blend* setting in the [editor](../editor.md) can change that). To
replace its color and light it as a surface, append `.material` to the
detail texture name in `Textures/Detailpoly/`. For a polygon referencing
`paving.dds`, create `Textures/Detailpoly/paving.dds.material` even if
the old image came from the fallback `Textures/` folder.

```toml
albedo = "OpenEmery/Materials/brick.jpg"
period = 140
degrees = 0
opacity = 1
conform = true
```

The UTF-8 TOML file names the albedo in the mounted assets. Put
`brick.jpg.surface.png` and `brick.jpg.response.png` next to it.
Multiple bindings can reference the same set. The loader reuses those
textures, and the renderer groups geometry by texture and spatial cell.
Only `albedo` is required. The optional fields control placement.

| Field | Meaning |
|---|---|
| `period` | Width of one square repeat in world units, 1 to 1,000,000. Omit to keep the polygon's UVs and repeat. |
| `degrees` | Rotation of the world projection, counterclockwise from +X. Defaults to zero. |
| `opacity` | Multiplier on the polygon's original edge alpha, from zero to one. Defaults to one. |
| `conform` | Fit to the terrain grid. Defaults to false to preserve authored heights on raised surfaces. |
| `relief` | Depth of the surface map's height for parallax, in its texels, 0 to 16. Defaults to 2. |

For sloping banks, enable `conform` to split the polygon along terrain
triangle edges and interpolate UVs and vertex coverage at the cuts.
Each corner keeps the height it was authored above the ground, the pieces
take the terrain's slope as their normal, and past the edge of the
heightfield the ground continues flat. Source triangles spanning more than
4096 grid cells in their bounding box keep their original geometry, and a
load note counts them.

World projection uses a shared origin, with V increasing toward negative
Y at zero rotation. Replacement polygons use the lit overlay shader after
legacy detail and before decals. They preserve the original boundaries.
Parts of the floor outside those polygons still show the map's original
art. A bad binding or missing albedo logs a warning, then falls back to a
lower layer or the legacy detail. Unknown keys and files over 16 KiB are
rejected. No material names or map identities are built into the renderer.
