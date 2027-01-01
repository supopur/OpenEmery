# Materials

A **material** is one file that says how a surface looks: its pictures (colour, normal map,
roughness and so on), a few sliders and how large it is in the world. Put it on detail polygons and
on the surfaces of models. It changes only the picture, never how the game plays. Every map except
the colour is optional. Where there is none, a slider stands in.

A plain picture still works on a detail polygon as before, and so do the older
[material maps](#material-maps-the-older-way) and `.material` files.

## Making one from a download

Sites such as Poly Haven and ambientCG give a zip of pictures. In the editor, show only **Materials**
in the asset browser and press **Import**, then choose the zip (or **Import folder...**, or a single
picture). The dialog shows a ball with the material, the maps it recognised and the size of one
repeat; change what is wrong and press **Import**. **New material** starts an empty one.

Without the editor:

```sh
oe-tool material-import cobblestone_floor_01_2k.blend.zip <mod dir> [name]
```

It copies the pictures it uses into `<mod>/Materials/<name>/` and writes
`<name>.oemat.toml` there. It says what it decided, and it does not overwrite files without `--force`.

The maps are told by the words in their file names: `diff`, `albedo`, `color` (the colour),
`nor_gl`, `normal` (preferred over `nor_dx`), `rough`, `gloss`, `disp` or `height`, `ao`, `metal`,
`opacity`, `emission`, and packed pictures named `arm`, `orm` or `rma`. Specular maps are not used.
A single picture without such a word is the colour.

## Putting it on something

Drag a material from the asset browser onto a detail polygon or onto a surface of an object in the
map, or choose it in the detail polygon's material field. A model's choice is kept beside the model in
`<model file>.materials.toml`; the model file is not changed.

## The sliders

Names and ranges are those of Blender's Principled BSDF. **With a map, a slider changes what the map
says**; without one it is the value.

| In the editor | What it does |
|---|---|
| Base Color | Colour, multiplied with the colour picture |
| Metallic | 0 for brick, wood or plastic, 1 for bare metal |
| Roughness | 0 a mirror, 1 matte. With a map, two ends the map is stretched between |
| Occlusion | How strongly the occlusion map darkens |
| Normal: Strength, Flip Green | Depth of the bumps. Flip Green for DirectX normal maps that look dented |
| Height: Depth, Level | Depth in centimetres from the lowest to the highest point, and which grey of the map is the surface itself. Import sets Level to the middle of your map |
| Alpha, Blending, Cutoff | Holes (Cutout) or see-through (Blend) |
| Emission | Glow: colour and power |
| Coat, Flakes | Clear varnish and metal flakes, as on car paint |
| Wetness | How much rain darkens the surface |

## Size in the world

**Size** (`size_m`) says how many metres one repeat covers, for surfaces laid by the world such as
detail polygons. A repeat of cobblestones is usually about 2 m, a brick wall 1 to 3 m. On a model the
model's own UVs are used; `uv_scale` and `uv_offset` in the file move them. On a detail polygon,
its repeat setting multiplies the material's size.

## Very large pictures

Pictures up to 16384 pixels on a side are accepted, and your files are never changed. What the game
draws is made only as large as the surface can show: 512 pixels for each metre of a repeat, rounded
up to a power of two, from 512 to 4096 and never larger than your picture. `resolution` under
`[mapping]` in the material file overrides this, up to 8192. Memory counts: keep it on automatic unless you see a difference.
EXR, PNG, JPEG, TGA, BMP and DDS pictures work.

## Layers

A material of type **Layered** puts up to four other materials on top of its own, for example moss on
stone. Each layer has an **Amount**, an optional **Mask** picture that says where it lies, and
**Height Blend** that lets it settle into the low parts first.

## Hiding the tiling

Under **Mapping**, **Break-up** hides that a picture repeats: *natural* mixes random pieces (grass,
gravel), *patterned* keeps the picture whole and varies brightness (bricks). **Rotation** turns it,
and **Edge blend** lets the soft border of a ground polygon follow the height map. **Seamless** joins
a picture that does not tile by itself.

## Checking and publishing

```sh
oe-tool material-check <mod dir>...                      # problems and texture sizes of every material
oe-tool material-ball <mod dir> <material> out.png 256   # the ball, as a picture
```

[Packing the mod](packaging.md#materials) makes the textures once and leaves your source pictures
out. The file format, for editing by hand, is [native-material.md](../formats/native-material.md).

# Reflective paint on models

Put a grayscale image next to the model's color texture. Replace the extension with
`_refmask` and the mask's own image extension. For example, either `patrol.dds` or
`patrol.png` can use `patrol_refmask.png`. No prototype flag is required.

Paint reflective stripes white and everything else black. Gray gives partial return
and lets you smooth the edges.
The renderer reads the red channel as linear data and ignores the mask's alpha.
Use the same UV layout as the color texture. The sizes can differ, so a 1024 × 1024
mask can cover a 4096 × 4096 vehicle texture.

The stripes return incident lamp light toward the source. Look along a headlight
beam at night to see the strongest effect. Looking across it from above gives a much
weaker return. The mask adds no daylight highlight, sky reflection or glow in darkness.
The color texture's alpha remains available for cutouts and glass, even on a
prototype with `AlphaReflection`. On legacy meshes, the loader checks for cutouts and
uses the alpha at triangle centers to identify translucent panes, even small ones.
Keep opaque regions at alpha 255 and holes at 0. Alpha 16–239 at a triangle's
center selects blending for the entire triangle. Other textures on
the same vehicle keep their usual behavior.

Names are matched without regard to case. The highest mounted layer with a mask wins.
Keep one mask per texture stem. Within a layer the loader tries PNG, DDS, TGA, JPG,
JPEG, BMP, GIF, PSD, HDR, PIC, PGM, PPM and PNM in that order. Missing or unreadable
masks leave the original alpha rules in place. Editor materials and the surface or
response maps below take precedence over the mask's shine.

# Material maps (the older way)

This still works.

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

Mesh stages use sampler slots 14 and 4 for surface and response. On a
mesh without those maps, slot 4 holds the reflection picture and slot 14
can hold a grayscale reflection mask. `material_params.z` selects no shine (0),
color alpha (1) or the separate mask (2). The burn image uses slot 13.
Detail uses slots 4 and 5, water 7 and 8. The maps are mipmapped and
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
