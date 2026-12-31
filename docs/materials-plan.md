# Materials plan: PBR materials made in the editor

Status: **proposal, 2026-12-31. Nothing here is built**; what exists today is in
[modding/materials.md](modding/materials.md). Open choices are in section 13. When a stage is accepted,
its decision goes into [decisions.md](decisions.md).

**Goal.** A modder drops a texture download into the editor, gets a finished material, and puts it on a
detail polygon, a road or a model. Every map except the colour is optional; what has no map has a slider.
No file a modder brings can hurt a player's computer.

## 1. Where we stand

Checked in the code on 2026-12-31.

| Have | Missing |
|---|---|
| Two packed data textures per picture (`.surface.png`: normal, height, roughness; `.response.png`: metallic, occlusion, emission, F0) on meshes, terrain, detail polygons, roads, water | A material as a thing of its own: a file, a name, sliders, reuse, an editor |
| GGX highlight of the **sun**, Fresnel, sky, ray traced or screen-space reflections | Highlights of **lamps, headlights and blue lights** on materials: these lights are diffuse only |
| Parallax, puddles that fill the low parts of the height map | Self-shadowing, height in centimetres, a reference height that fits real files |
| World-projected ground materials (`.material`: `period`, `degrees`, `relief`), draped on the terrain | Any way to make one without a text editor |
| Colour textures: streamed by size on screen, BC1/BC3 in a `.oemod`, 2 GB budget | Material maps: **uncompressed, never streamed, never given back**, fixed 512 MB, then left out |
| glTF import: colour texture, alpha, double sided | glTF normal, roughness, metallic, emission, tangents |
| `mod-bake` converts colour textures of models | It copies material maps as they are |

Four things found on the way that shape the plan:

1. **One mapped material slows down the whole picture.** `surfaces_for` picks one shader set per *frame*:
   if any mesh has a map, everything is drawn with the full set, which also loses the foliage pre-pass and
   the dry build. In the photographic style, High, on a GTX 1070, leaving that set was a large part of
   going from 24.2 to 10.4 ms ([performance.md](performance.md) "Scene style and colour presets"). Without
   a fix, PBR materials would undo it. **This comes first.**
2. **All 16 texture slots of the mesh shader are in use.** One texture per map is not possible; maps must be packed.
3. **Both example downloads carry DWAA-compressed EXR** (the normals; the brick's roughness too). stb_image reads
   no EXR and TinyEXR leaves DWAA out on purpose. A naive importer would fail on the first file a modder tries.
4. **Real height maps are not centred.** We treat 0.5 as the surface. The brick wall's mean is 0.81 and its median
   0.86, so all of it would float in front of its wall; the cobbles are at 0.46.

## 2. Shading: one BSDF, Blender's

**Yes, a BSDF, and the same one as Blender's default:** a real-time subset of Principled BSDF (GGX
microfacet highlight, Smith visibility, Schlick Fresnel, Lambert diffuse, metallic workflow). glTF uses the
same model, so Blender to game needs no translation. Names, ranges and defaults are Blender's.

| Property | Map | Default | Notes |
|---|---|---|---|
| Base Color | yes | white | the only thing a new material asks for; a plain colour is allowed too |
| Metallic | yes | 0 | |
| Roughness | yes | 0.5 | with a map: a **range** (low, high) it is stretched to |
| Normal | yes | – | Strength 0 to 2; OpenGL or DirectX |
| Height | yes | – | Depth in **centimetres**; Level: which grey is the surface |
| Occlusion | yes | 1 | Strength |
| Alpha | colour's alpha or a map | 1 | Opaque, Cutout (threshold), Blend |
| Emission | yes | black | Colour, Strength |
| IOR | – | 1.5 | gives F0 0.04; hidden under Advanced |
| Coat, Coat Roughness | mask | 0 | car paint, varnish, wet look |

With a map, a slider multiplies it, as glTF does. (In Blender a connected socket disables the slider; multiplying
keeps a way to tweak a downloaded material.)

**Left out, with reasons:** subsurface, anisotropy, hair, true refraction (they need passes of their own and
cannot be seen from a game camera); a **node graph** (every graph would be its own shader: compile time,
stutter, untestable speed). Mod shaders ([modding/graphics.md](modding/graphics.md)) stay for what this cannot do.

**Every light counts.** The highlight moves from a sun-only block into the lighting code, for clustered lights,
lamps and hero lights too. Blue lights glinting on cobbles at night is the picture this game is about. It is also the
most expensive part, so Low has the sun only, Medium adds the nearest lights and High adds all of them.

## 3. Material types

Few types, each one a different *shader need*. Everything else is a preset.

| Type | For | On top of Standard |
|---|---|---|
| **Standard** | walls, roads, metal, wood, plastic, fabric, emissive signs | – |
| **Car Paint** | vehicles | coat, flakes; the livery stays the base colour, so liveries still swap |
| **Glass** | windows, windscreens, lamp covers | tint, thin (no refraction). Replaces today's guess "very dark and upright is glass" |
| **Foliage** | leaves, grass, flags | light shining through, both sides, cutout |
| **Layered** | dirt on asphalt, moss on brick, terrain | 2 to 4 Standard materials mixed by a painted mask or by height |

Water keeps its own shader and gets the same panel later. A decal is a *use* of a material, not a type.
**Presets** (starting values, no textures): Asphalt, Concrete, Brick, Wood, Painted Metal, Bare Metal, Chrome,
Rubber, Plastic, Fabric, Glass, Car Paint, Leaves.

**Weather works by itself:** roughness, height and occlusion already drive wetness and puddles. A material adds one
property, **Absorbs** (0: tiles, metal; 1: soil, brick): how much it darkens when wet. Materials are looks only.
They never change grip, fire or anything else in the simulation, so players with different quality settings
still play the same game.

## 4. Files

One text file per material beside its sources. The game never reads the sources of a baked mod.

```text
Materials/Ground/cobblestone.oemat.toml     what the editor writes
Materials/Ground/cobblestone/               the sources, as downloaded (EXR, PNG, JPEG, TIFF later)
```

```toml
schema = 1
kind = "material"
type = "standard"

[maps]                      # all optional; paths relative to this file
base_color = "cobblestone/cobblestone_floor_01_diff_2k.jpg"
normal     = "cobblestone/cobblestone_floor_01_nor_gl_2k.exr"
roughness  = "cobblestone/cobblestone_floor_01_rough_2k.jpg"
height     = "cobblestone/cobblestone_floor_01_disp_2k.png"
# packed files name a channel: roughness = "arm.png:g"

[surface]
roughness_range = [0.0, 1.0]
normal_strength = 1.0
normal_format = "opengl"
height_cm = 3.0
height_level = 0.46

[mapping]
size_m = [2.0, 2.0]         # how large one repeat is in the world
rotation = 0.0
break_up = "patterned"      # off | natural | patterned
```

- `extends = "Materials/Ground/cobblestone"` makes a **variant** that stores only its changes and shares the
  textures: ten brick colours cost the memory of one. As for prototypes (D-116).
- Lookup is by path through the VFS, so a mod on top can replace a material.
- **Old forms go on working:** `.surface.png`, `.response.png` and `.material` load into the same runtime material.
  BFERF and other mods without materials take exactly today's path. **Import** in the editor turns an old set
  into an `.oemat.toml`.
- Who uses a material: a detail polygon and a paint stroke (`material = "..."` in the native map), a road surface
  (`Materials/Roads/<surface>`), a terrain layer (editor-plan `layers.toml`), a model's material slot (section 7).

## 5. On the graphics card

| Slot | Content | Format | 2048 with mips |
|---|---|---|---|
| 0 | colour, alpha | BC7 sRGB (BC1 when opaque and the tier is Low) | 5.6 MB |
| 14 | normal X, Y | BC5 | 5.6 MB |
| 4 | layer 0: occlusion, roughness, metallic, height; layer 1, only if used: emission mask, coat, alpha, spare | BC7 array | 5.6 MB a layer |

- A full 2K material is about **17 MB instead of 67** uncompressed. The array gives room for further maps
  without a 17th slot. A missing map costs nothing: a shared 4 × 4 texture stands in.
- Mips are made per kind: colour in linear light; normals renormalised, with the lost variation **added to
  roughness**, so distant surfaces do not sparkle; cutout alpha keeps its coverage, so trees do not thin out.
- The old pair is repacked into this layout when it loads. Mod shaders that replace `material_maps.glsl` see a new
  interface number and are reported, as today.
- **Tangents.** The shader derives them from the UVs today. That is right for flat ground and keeps vertices at
  36 bytes, but a normal map baked in Blender shows facets on curved low-poly models. Meshes that have a normal map get
  a second, 4-byte tangent stream (from the glTF file, else MikkTSpace, which Blender uses). Others pay nothing.

## 6. The 16K texture

Assume it happens every day. Four walls, each enough by itself:

1. **Import.** Only the header is read first. The editor works out how many pixels the thing *can show*: metres per
   repeat × 512 pixels per metre, which is one texel per pixel at 1440p from 3 m away. The result is rounded up to a
   power of two, from 512 to 4096.

   | Source | On | Stored | Memory, 3 textures |
   |---|---|---|---|
   | 16K | traffic cone, 0.5 m | 512 | 1 MB (raw: 4.3 GB) |
   | 16K | cobbles, 2 m a repeat | 1024 | 4 MB |
   | 16K | fire engine, 8 m, one UV sheet | 4096 | 67 MB, streamed |

   The source stays untouched on the modder's disk. **Resolution** in the panel shows `16384 → 512`; it can be raised to
   4096, or 8192 behind a warning. Used on several things, the largest need wins.
2. **Conversion** runs one large picture at a time, in the background, under a memory limit (1 GB; larger pictures
   are read in strips where the format allows it, else refused with the reason). Up to 16384 a side is accepted.
3. **Baked mods hold only the result.** A player never decodes a 16K file.
4. **Run time.** Material maps join texture streaming: 64 px first, then only the levels the screen needs, in the
   existing budget (2 GB, `OE_TEXTURE_BUDGET_MB`), and given back when it is full. Largest level by tier: Low
   1024, Medium 2048, High and Ultra 4096. Over the budget things get blurrier; nothing fails or stops loading. This replaces the
   fixed 512 MB, after which maps are silently missing today.

**An unbaked mod** (while developing, or shared as a folder) converts on first use into the user's cache by content hash.
Until a texture is ready its small version is drawn. The next start reads the cache.

## 7. Models, glTF and UVs

**Import.** A `.glb` brings its materials along: base colour, metallic-roughness, normal, occlusion, emission, alpha
mode, double sided, and the extensions `KHR_texture_transform`, `emissive_strength`, `clearcoat`, `ior`, `specular`,
`transmission` (becomes Glass) and `unlit`. Anything else is named in the import report, never dropped silently.

**Replacing.** Slots go by the material's *name* in Blender, so a re-export does not shuffle them:

```toml
# engine.import.toml
[materials]
Body = "Materials/Vehicles/red_paint"      # "Body" in Blender uses this
Tyres = "Materials/Common/rubber"
```

Unlisted slots keep what the file says, and live reimport keeps updating them. **Extract** turns a slot into an
`.oemat.toml` of its own. Legacy `.v3o` models get the same list as `<model>.materials.toml` (slots by number),
so an old mod's vehicles can be upgraded without touching their files.

**UVs.**
- The model's first UV set is used. A second one is reported; occlusion that needs it is baked onto the first later.
- **UV view:** a read-only panel with the unwrapped triangles over the texture; overlapping, stretched and missing UVs are
  coloured. Unwrapping stays in Blender.
- **Box** mapping for models without useful UVs (walls, rocks): the material is projected from three sides in metres.
  It costs up to three times the reads, so the importer offers to write it into real UVs once (**Bake UVs**).
- Size, offset and rotation per material, and per slot when one model needs another scale.

## 8. Tiling and seams

"Repeat 7.5" means nothing to anyone. **Everything is in metres**: a brick wall is 2 m wide on every wall.

| Problem | Answer |
|---|---|
| Neighbouring polygons do not line up | world mapping with a shared origin, the default for ground (exists as `period`) |
| Scale differs between things | size in metres; the preview has a person for scale |
| Along a curved road | **Along path** mapping: the texture follows the road |
| Steep banks stretch | box mapping there, blended in by slope |
| The picture's own edges do not match | import compares both edge pairs with the picture's inside and marks it; **Make Seamless** blends the edges, following the height map |
| Visible repeats, natural ground | **Natural**: random pieces of the texture blended (hex tiling), for grass, gravel, soil, asphalt |
| Visible repeats, bricks and cobbles | **Patterned**: large soft variation of colour and roughness, plus optional second and third pictures swapped per repeat |
| Hard polygon edges | **Edge**: width, noise, and blending by height, so gravel fills the joints between stones first |
| Coloured lines round UV islands in the distance | islands are padded before mips are made |

**Natural must not be used on bricks:** it cuts through the pattern, and both example materials are patterns. Import
suggests a mode from how regular the picture is, and the modder can change it.

Both examples tile properly. The step across their edges (cobbles 9 to 11 of 255, bricks 5) is about that between
neighbouring pixels inside. The dark hole in the brick wall will still be spotted at every repeat: that is what Patterned's extra
pictures are for.

## 9. Height

SDL_GPU has no tessellation, and millions of triangles for paving would break the first priority. So:

- **Medium:** parallax offset, as today. **High, Ultra:** parallax occlusion (8 to 24 steps) with a
  short shadow from the sun, close to the camera only, fading into the normal map.
- **Always:** height drives puddles, snow in the joints, blended edges and layers. From this camera that is
  worth more than the depth itself.
- The level is set from the picture's median at import (finding 4), the depth in centimetres by the modder.
- Limits, stated in the docs: outlines stay flat, and wheels and feet stand on the mesh. For real depth (kerbs, rubble)
  the mesh has to have it.
- No height map but a normal map: no parallax. No normal map but a height map: the normal is computed from it.

## 10. The editor

Blender's logic, labels of one to three words, usable on a 13" laptop and a trackpad.

### Drop, look, paint

1. **Drop** the zip (or a folder, or loose pictures) anywhere in the editor.
2. One card appears: the preview, the recognised maps, name, folder, **Size**. Enter accepts it.
3. The material is in the asset browser and in the hand: click a polygon, paint, or drop it on a model's part.

What import recognises, any case, any separator:

| Map | Names |
|---|---|
| Base Color | `diff`, `diffuse`, `albedo`, `basecolor`, `col`, `color` |
| Normal | `nor_gl`, `normalgl`, `normal`, `nrm`; `nor_dx`, `normaldx` is flipped |
| Roughness | `rough`, `roughness`; `gloss`, `smoothness` is inverted |
| Height | `disp`, `displacement`, `height`, `bump` |
| Occlusion, Metallic | `ao`, `occlusion`; `metal`, `metallic`, `metalness` |
| Packed | `arm`, `orm`, `rma`: split by channel |
| Alpha, Emission | `opacity`, `alpha`, `mask`; `emit`, `emission`, `emissive` |

Unclear pictures are shown with a guess to correct, and `1k`/`2k`/`4k` twins become one material. The `.blend` in such zips is not
read: its format changes between versions (the two examples are 2.93 and 4.03), and all that matters is in the pictures.
Blender users come through glTF.

### Material workspace

```text
┌ Materials ───────┬───────────── Preview ─────────────┬ cobblestone ───────────┐
│ [search        ] │                                   │ Type      Standard   ▾ │
│ ▣ asphalt        │                                   │ ▾ Surface              │
│ ▣ asphalt_wet    │        (the real renderer:        │ ◉ Base Color ▣ diff    │
│ ▣ brick_broken   │         the map's own light)      │ ○ Metallic   ▬▬▬▬ 0.00 │
│ ▣ cobblestone  ◂ │                                   │ ◉ Roughness  ▬◆══◆ 0–1 │
│ ▣ gravel         │                                   │ ◉ Normal     ▬▬▬◆ 1.00 │
│                  │                                   │ ◉ Height     ▬◆▬▬ 3 cm │
│                  │                                   │ ○ Occlusion  ▬▬▬▬ 1.00 │
│                  │                                   │ ▸ Emission   ▸ Coat    │
│                  │                                   │ ▾ Mapping              │
│                  │ ◯ Ball ▢ Cube ▱ Ground ▲ Model    │ Size   2.00 × 2.00 m 🔗│
│                  │ ☀ ──◆────  💧 ◆────────  Maps ▾   │ Break Up   Patterned ▾ │
│ + New   ⤓ Import │                                   │ 2048 → 1024 px · 4 MB  │
└──────────────────┴───────────────────────────────────┴────────────────────────┘
```

- **The dot is Blender's socket:** hollow is a value, filled is a map. Click it for a searchable picture picker, or drop a picture on
  the row. X over the row takes the map away.
- **Preview** is the game's renderer on a ball, cube, ground plane (with a person for scale) or *the selected model*. Two sliders
  that matter here: time of day and wetness. **Maps** shows one channel alone.
- **In place:** the same panel opens as the *Material* tab of a selected polygon or model part, on the map, with every change
  live. The workspace is for concentrating, not a place one has to go to.
- **The last line is the health line:** resolution, memory, and a warning triangle when something is off (seam, wrong normal direction, far too large). A
  click on it offers the fix.
- **On a polygon:** Material, Mapping (World, Polygon, Along Path), Rotation, Edge. The old Blend, Detail and Modulate modes are shown
  for plain textures only.
- **Applying:** drop on a surface, eyedropper (pick up a material), Ctrl+L (give the active one to all selected), Replace (everywhere on the map).
- **Used by** lists everything that has it, before it is changed or deleted. **Variant** makes a child; changed values are blue.
- Undo, recovery and live reload of a source edited in another program work as for every document.
- **Statistics:** all materials by memory, largest first.

## 11. Baking

- Per material: a binary `.oemat` (values, channel use, average colour for ray tracing) and up to three textures.
- **KTX2** as decided in D-006 (DDS cannot say BC5/BC7 without its extended header). The blocks are not compressed again: the
  game uses them from the mapped file.
- The converter is **the same code** as in the editor, and its cache is reused, so what the modder saw is what is packed, and a second
  bake takes only what changed.
- Not packed: sources (EXR, 16K files, zips, `.blend`), materials nobody uses. Equal textures of two materials are stored
  once, by content.
- `src/bake/src/usage.cpp` learns the new references (map → material → textures, import settings, roads, layers,
  `extends`), and names a script builds are kept through `oe-keep.txt`, as now.
- The report gets a **Materials** part: size, ten largest, what was reduced from what, missing files.
- `mod-export` keeps the text file and the sources.
- Materials are looks, so they are left out of the multiplayer content check.

New dependencies, one decision each: **OpenEXRCore** (BSD-3, DWAA; to be proven on the two examples first), **a BC5/BC7
encoder** (bc7enc_rdo; its licence file has to be read first), **MikkTSpace**. All three are used by the editor and `oe-tool`. The game
needs them only to convert unbaked mods; whether to ship them there is settled in stage 1.

## 12. Speed

| Risk | Answer |
|---|---|
| One material slows the frame (finding 1) | the shader set is chosen **per draw**: unmapped meshes keep the slim set, foliage its pre-pass |
| Variants multiply | at most 4 mesh variants (none, mapped, mapped with coat or layers, full), built when first needed; the rest are values |
| Texture reads | mapped: 3 reads. Beyond a few pixels per texel, parallax, layers and Natural switch off |
| Overlapping ground polygons are each lit in full | the inside of an opaque material is drawn as solid ground, only its edge is blended |
| Many materials, many draws | batches by material and cell, as today; variants share textures |
| Highlights of many lights | by tier (section 2), in the existing light grid |

**Targets, to be measured** (reference laptop, KH freeplay, High): a map without materials costs exactly what it does today (0 ± noise); a
city with 200 materials at most 1.5 ms more GPU time; no hitch over 2 ms when a material appears; an artificial mod with 50 materials
of 16K runs inside the budget. Each stage adds its rows to [performance.md](performance.md).

## 13. Open choices

| Question | Recommended | Else |
|---|---|---|
| Folder for materials | `Materials/` in the mod | beside the textures |
| Slider with a map | multiplies (glTF) | off (Blender) |
| Ship a CC0 starter library (Poly Haven is CC0) | about 20 materials as a **separate download** | in the game, about 100 MB more |
| Classic style | materials look the same in both styles | materials only in Photographic |

## Built so far, and what differs from this plan

Built as D-198 describes ([presentation.md](presentation.md) "Material maps", [format](formats/native-material.md)). Differences:

- Packed textures instead of texture arrays; DDS instead of KTX2; screen-space tangents instead of MikkTSpace.
- Layered materials are mixed when converted. Terrain painted with several materials (stage 8) is **not built**: paint them as polygons.
- *Make Seamless* is a switch of the material (`seamless`), applied at conversion; the pictures stay as they are.
- `.v3o` and glTF models share one file for assigned materials, `<model>.materials.toml`.
- The old `.surface.png` pairs are not compressed. There is no tier-dependent size limit: streaming and its budget do that work.
- Speed was measured on one Mac only ([performance.md](performance.md) "Editor materials"); the targets of section 12 are otherwise untested.
- The map shows changed sliders after saving; until then only the ball does. Materials cannot be renamed in the editor.

## 14. Stages

Each stage can be used by itself. Sizes: S up to 500 lines, M up to 1500, L more.

| # | Stage | Done when |
|---|---|---|
| 1 (M) | **Foundation:** shader set per draw; material maps streamed and block-compressed; the old pair repacked; 16K limits | the existing `.surface.png` examples look the same, with a quarter of the memory; a map with one material costs unmapped meshes nothing |
| 2 (M) | **Material file:** `model::Material`, `.oemat.toml` read and written, `extends`; importer for zip, folder and pictures with EXR; `oe-tool material-import` | both example zips become correct materials from the command line |
| 3 (L) | **Editor:** drop card, workspace, picker, *Material* tab, on polygons, paint and roads, mapping in metres | a modder paves a square with the cobbles in under a minute without reading anything |
| 4 (M) | **glTF:** all maps, tangents, named slots, `.v3o` slots, UV view, export | a Blender model looks like in Blender's material preview; reimport keeps the assignments |
| 5 (M) | **Bake:** KTX2, usage, report, export | a mod with 16K sources packs to a sane size and looks the same |
| 6 (M) | **Premium ground:** Natural and Patterned, Make Seamless, height-blended edges, parallax occlusion | an 80 m field of one material shows no grid from the usual camera |
| 7 (M) | **Lights and types:** highlights of all lights, Car Paint, Glass, Foliage | blue lights glint on wet cobbles at night; glass is no longer guessed |
| 8 (L) | **Layered** materials and terrain layers | terrain painted with four materials, roads with dirt at the edges |

Stage 1 is first although nobody sees it: every later stage would otherwise make every map slower.
