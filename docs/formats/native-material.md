# Materials (`.oemat.toml`, `.materials.toml`)

Our own format for a material made in the editor: the pictures and values of a surface, named as in
Blender's Principled BSDF. Looks only; the simulation never reads one. In memory:
`model::SurfaceMaterial` (`oe/model/surface_material.hpp`); read and written by
`oe/codec/native/material.hpp`. The design behind it is [../materials-plan.md](../materials-plan.md),
which also describes things not built yet.

## File

`<name>.oemat.toml` (the suffix is matched without case; the material is called `<name>`). At most
256 KiB. TOML, comments are not kept when the editor writes it.

```toml
schema = 1
kind = "material"
type = "standard"

[maps]
base_color = "cobblestone_diff.png"
normal = "cobblestone_nor_gl.png"
occlusion = "cobblestone_arm.png:r"
roughness = "cobblestone_arm.png:g"
metallic = "cobblestone_arm.png:b"
height = "cobblestone_disp.png"

[surface]
metallic = 1
height_cm = 3

[mapping]
size_m = [2, 2]
break_up = "patterned"
```

Unknown keys and values of the wrong kind are warned about and ignored; numbers out of range are cut
with a warning. A file of another `kind` or a `schema` above 1 is an error.

### Top level

| Key | Default | Meaning |
|---|---|---|
| `schema` | | 1 |
| `kind` | | `"material"`, required |
| `extends` | none | Another material to start from (the suffix may be left out). Only what this file says changes |
| `type` | `standard` | `standard`, `car_paint`, `glass`, `foliage`, `layered` |
| `[maps]`, `[surface]`, `[mapping]`, `[[layers]]` | | Below |

At most 8 files in an `extends` chain; a circle or a missing parent is an error.

### `[maps]`

Each is a file name, optionally with `:r`, `:g`, `:b` or `:a` for the channel of a packed picture. Without
a channel: the whole picture for colours and normals, the brightness (red) channel for a single value.
`""` removes a map inherited through `extends`.

| Key | Meaning |
|---|---|
| `base_color` | Colour; multiplied by `color` |
| `normal` | Normal map, see `normal_format` |
| `roughness` | Remapped to `roughness_range` |
| `metallic` | Multiplied by `metallic` |
| `height` | Height, see `height_cm` and `height_level` |
| `occlusion` | Ambient occlusion, see `occlusion` |
| `alpha` | Cut-out or opacity |
| `emission` | Glowing colour; multiplied by `emission_color` and `emission_strength` |

### `[surface]`

| Key | Default | Range | Meaning |
|---|---|---|---|
| `color` | `[1, 1, 1, 1]` | 0..1 | sRGB colour and opacity; 3 or 4 numbers |
| `roughness` | 0.5 | 0..1 | Without a roughness map |
| `roughness_range` | `[0, 1]` | 0..1 | With a map; swapped if the first is larger |
| `gloss` | false | | The roughness map is a gloss map and is inverted |
| `metallic` | 0 | 0..1 | 1 when a file brings the first metallic map and says no value |
| `occlusion` | 1 | 0..1 | Strength of the occlusion map |
| `normal_strength` | 1 | 0..4 | |
| `normal_format` | `opengl` | `opengl`, `directx` | `directx`: green points down |
| `height_cm` | 5 | 0..50 | From the lowest to the highest point |
| `height_level` | 0.5 | 0..1 | The map's value that lies at the mesh's surface |
| `ior` | 1.5 | 1..3 | Index of refraction |
| `emission_color` | `[1, 1, 1]` | 0..1 | sRGB |
| `emission_strength` | 0 | 0..100 | 1 when a file brings the first emission map and says no value |
| `coat` | 0 | 0..1 | Clear coat |
| `coat_roughness` | 0.1 | 0..1 | |
| `flakes` | 0 | 0..1 | Metal flakes under the coat (car paint) |
| `translucency` | 0 | 0..1 | Light shining through (leaves) |
| `absorbs` | 0.5 | 0..1 | How much rain darkens it: 0 tiles and metal, 1 soil and brick |
| `alpha` | `opaque` | `opaque`, `cutout`, `blend` | |
| `alpha_cutoff` | 0.5 | 0.01..1 | For `cutout` |

### `[mapping]`

| Key | Default | Range | Meaning |
|---|---|---|---|
| `size_m` | `[2, 2]` | 0.02..1000 | One repeat in metres where it is laid by the world; one number fills both |
| `rotation` | 0 | degrees | Wrapped to -180..180 |
| `uv_scale` | `[1, 1]` | -1000..1000 | On a model's own UVs; one number fills both |
| `uv_offset` | `[0, 0]` | -1000..1000 | On a model's own UVs |
| `break_up` | `off` | `off`, `natural`, `patterned` | Hides repeats: `natural` mixes random pieces (grass, gravel), `patterned` keeps the picture whole and varies brightness (bricks) |
| `edge_blend` | 0 | 0..1 | How much a ground polygon's soft border follows the height map |
| `resolution` | 0 | 0..8192 | Longest side of what is made of the pictures; 0: what it can show |

### `[[layers]]`

For `type = "layered"`: up to 4 materials laid on top of the file's own maps, in order.

| Key | Default | Range | Meaning |
|---|---|---|---|
| `material` | required | | Another material's file |
| `mask` | none | | Where it lies (a map, channel allowed); without it everywhere, by `amount` and height |
| `amount` | 1 | 0..1 | |
| `height_blend` | 0.5 | 0..1 | 0: a soft mix; 1: only where the layer below is low |

## Paths

A path with a `:` device (`mod:Textures/a.png`) is used as written. Any other path is relative to the
material's folder (`\` and `/`, `.` and `..` are understood, never above the root). If nothing is there
and the same path exists from the root of the game's files (`Materials/...`, `Textures/...`), that one is
taken. A channel suffix is split off first. When writing, the editor writes paths under the material's
folder relative to it and others as they are; values that are the default, or equal to the parent's with
`extends`, are left out (`type` and `size_m` are always written without a parent).

## Slots: `<model file>.materials.toml`

Which material the surfaces of a model wear instead of their own, for example
`Models/a.v3o.materials.toml` (also for `.glb` and `.gltf`). The model file is not touched.

```toml
schema = 1
kind = "material_slots"

[slots]
Body = "Materials/Vehicles/red_paint.oemat.toml"
"1" = "Materials/Common/rubber.oemat.toml"
```

A slot is the name of a mesh material (without case) or its number from 0; the name wins. Each value is a
path from the root of the game's files and must end in `.oemat.toml`.

## glTF

`read_gltf` gives one `SurfaceMaterial` per mesh material (`Import::surfaces`). A map's path is the image's
`uri`, relative to the model's folder, or `#<image index>` for an embedded image. glTF factors are linear;
colours are converted to sRGB. Values are cut to the ranges above; a value that is not finite takes the
default.

| glTF | Material |
|---|---|
| `baseColorTexture`, `baseColorFactor` | `base_color`, `color` (alpha stays linear) |
| `metallicRoughnessTexture` | `roughness` = channel g, `metallic` = channel b |
| `roughnessFactor` (default 1) | without a map `roughness`; with one `roughness_range = [0, factor]` |
| `metallicFactor` (default 1) | `metallic` |
| `normalTexture` and `scale` | `normal` (OpenGL), `normal_strength` |
| `occlusionTexture` and `strength` | `occlusion` = channel r, strength |
| `emissiveFactor`, `emissiveTexture`, `KHR_materials_emissive_strength` | strength = largest component times the extension's, colour = factor divided by that component; a factor of 0 is off and the texture is left out |
| `KHR_materials_ior` | `ior` |
| `KHR_materials_clearcoat` | `coat`, `coat_roughness` (factors only) |
| `KHR_materials_transmission` above 0 | `glass`, opacity 1 - factor, `blend` |
| `KHR_materials_pbrSpecularGlossiness` | Approximated, with a warning: diffuse colour and map, metallic 0, roughness 1 - glossiness (the map's alpha as a gloss map) |
| `alphaMode` `MASK`, `BLEND` | `cutout` with `alphaCutoff`, `blend` |
| `KHR_texture_transform` | `uv_scale`, `uv_offset`, `rotation` (degrees, same sign as glTF) of the base colour, or of the first map there is |

Warned about and not imported: a second UV set, maps with another transform than the first, textures that
only have a KTX2 or WebP picture, clearcoat and transmission textures, `unlit`, `specular`, `sheen`,
`volume`, `iridescence`, `anisotropy`, `dispersion` and any other material extension. `doubleSided` stays on
the mesh material. There is no height map in glTF.

**What is drawn as PBR** (`codec::gltf::has_pbr`): any map besides the base colour; or both `metallic` and
`roughness` below 1 (glTF's defaults are 1, so a file said both; Blender's untouched defaults, 0 and 0.5, do not count, so older models keep their look); or a
type other than standard, a coat, emission or an `ior` other than 1.5. Everything else keeps the plain path,
including models converted by us, which say `metallicFactor = 0` alone.

On the plain path, an unskinned mesh with `alphaMode = BLEND` and **AlphaReflection** off
uses the base texture's alpha in the glass pass. This works with Blender's default
metallic and roughness values. Transparent pixels reveal the surface underneath.
If several message panels occupy the same space, all their visible pixels blend
together. Export only the desired message for a static sign.
