# Lights in the original game

How lights on vehicles, houses, street lamps and other map objects are stored and how the
original draws, switches and flashes them, plus its reflective materials (hi-vis clothing,
signs). Mods depend on these exact tricks, so OpenEmery's default look reproduces them
(D-083; design in [presentation.md](../presentation.md#lights)).

Sources, named in the tables below:

- **data:** `tools/light_survey.py` over the prototypes, maps, models and textures of the base
  game, BFERF v1.0.2 and KH; full numbers in [light-survey.md](light-survey.md).
- **shaders:** the effect definitions the game ships in `Data/shader.vsf` (game data, not
  code; [formats/vsf.md](../formats/vsf.md)).
- **play observation:** how the original behaves, answered from playing and editing it (2026-12-15).
- **add-on:** the community Blender exporter for `.e4p`
  (`reference/tools/blender/io_scene_e4p.zip`), which names fields and enum values.
- **tutorial / guides:** a community lighting tutorial (forum post), and modder guides on em-hub.de ("Alpha Reflections").
- **strings:** plain text strings in `Em4.exe` (editor labels, shader names); no code was
  disassembled.

**confirmed** = checked against many files, stated by the game's own data or seen in the game
(play observation); **likely** = several independent hints; **unknown** = not settled, see
[Open questions](#open-questions).

## Parts of a light

A prototype has a `<lights>` list; each `<light>` can have up to three visible parts and one
flash setting that drives all of them. Field list and types: [formats/e4p.md](../formats/e4p.md#lights).

| Part | Fields | What it is | Status |
|---|---|---|---|
| Corona | `corona`, `coronatex`, `coronasize`, `offset` | A glow sprite facing the camera at `offset` | confirmed |
| Lit polygons | `<polydata>` / `<litpolygon>` | Hand-drawn polygons around the lamp head that look lit while the light is on; some modders use them as the only glow (LED bars). 778 BFERF and 648 KH lights have polygons and no corona | confirmed |
| Radiation | `radiate`, `<points>` (4), `lightmap`, `color` | A flat textured quad at the height the data gives, which brightens what is seen under it | confirmed |

### How they are blended

| Effect | Blend (source colour s, what is on screen d) | Notes |
|---|---|---|
| `Corona` | `d + s·alpha(s)` (additive) | No depth test: the whole sprite is drawn over everything, and the engine decides per corona whether it is visible (the Vision engine has per-entity "corona blocking" traces, strings). Alpha test at 0.01. Fog applies. Texture × vertex colour (**confirmed**, shaders) |
| `LitPolygon` (`litpoly_noglow`) | `d·(1 + s)` | Depth tested, no depth write, pulled towards the camera (depth offset). No texture: flat `litpolycolor` (**confirmed**, shaders) |
| `LitPolygon_glow` | `d·(1 + s)` | As above, times `Textures/litpolygon_glow.tga` |
| `LitPolygon_darken` | `d·s` | Multiplies (the shader names a texture `litpolygon_glow3.tga` that the game does not ship) |
| Radiation | `d·(1 + s)` | **Likely**: the radiation textures are a white shape on black without alpha, which only works with a blend that leaves black unchanged; the engine's light source shaders use `d·(1 + s)` |

So radiation and lit polygons brighten what is under them by multiplying it (play observation:
like a brightening layer in an image editor), and coronas add light. All of it happens in the
original's 8-bit display space, not in linear light.

### Coronas

- Textures live in `Textures/Coronas/` of the game or mod: 32 × 32 or 64 × 64, 32-bit TGA
  (**confirmed**). The shape is mostly in the alpha channel, the colour in the RGB channels.
  BFERF and KH ship 66 and 68 files, among them 26 and 28 names the base game lacks, and
  replace 5 and 6 base textures of the same name; no light names a missing corona texture.
- The light's `color` does **not** tint the corona: a white corona with a red light colour
  stays white (**confirmed**, play observation). The colour comes from the texture.
- A corona is sized in the world: it shrinks with distance like the vehicle (**confirmed**,
  play observation). `coronasize` is 4–128, typically 5–70; whether it is the sprite's side or half
  of it is **unknown** (working assumption: the side).

### Lit polygons

- 1–20+ polygons per light, mostly quads (3 to 20+ points) in prototype space; `textured`
  is almost always 0 (**confirmed**, data).
- One BFERF vehicle can have 1,794 polygons, one KH vehicle 1,716; the median vehicle with
  polygons has 16 (mods) or 8 (base).

### Radiation quads

- Four corners, **always** flat (all four `z` equal, 4,152 of 4,152 radiating lights), often
  stretched or sheared, not rectangles (**confirmed**).
- The image lies mirrored on the corners in file order: top right, top left, bottom left,
  bottom right. So the bright tip of `headlight.tga` is at the lamp's end of the quad
  (**likely**: the maintainer reported headlight pools as reversed with the other mapping).
- Drawn at the height the data gives, not laid over the ground (**confirmed**, play observation).
  `z` is near the lamp's height in the base game (headlights 36, roof beacons 70–139) and
  often 0 in mods.
- Corner to texture: corner 0 → top left, 1 → top right, 2 → bottom right, 3 → bottom left
  of the image (**likely**: with this the `semicircle` brake light is brightest at the car
  and the `headlight` pattern's bright arc lies ahead of the car). Which diagonal splits the
  quad into triangles is **unknown** (visible on strongly stretched quads).
- Sizes: median longest side 270–450 units (4–7 m) for blue lights, headlights up to
  3,600 units.
- Lights without radiation still store four points, often the default square of ±100.

## Which switch turns a light on

`lighttype` (names from the add-on; **confirmed** by the data: brake lights are red, blinkers
yellow or orange, blue lights blue):

| `lighttype` | Name | On when | Notes |
|---|---|---|---|
| 0 | Standard | by `lightvis` | street lamps, windows, building lights |
| 1 | Brake | the vehicle brakes | civilian cars do this without a script (**confirmed**, play observation) |
| 2 | Blue | blue lights on | |
| 3 | Head | headlights enabled and within the headlight hours | 747 of 749 base head lights say `lightvis` 1; mods mostly 0 |
| 4 | Special | special lights on | |
| 5 / 6 / 7 | Traffic green / yellow / red | the traffic light shows that colour | |
| 8 / 9 | Blinker left / right | turning, or hazard lights; no script needed (**confirmed**, play observation) | blinkers show by day (**confirmed**) although 610 of 622 base blinkers say `lightvis` 1 |

No type belongs to the work light or the searchlight (`Vehicle::IsLightOn`,
`IsSearchlightOn`).

So `lightvis` cannot mean "drawn only at night" for switched lights: the base blinkers would
never show by day. The original applies a separate clock to vehicle type 3 lamps.
The default interval includes 20:00 through 08:00, even for an explicit on request.
OpenEmery also allows these lamps in bad weather. **Likely:** `lightvis` decides when
a *standard* light is on by itself.

The initial blue switch matters before the first frame. The original sets it when
assigning a response role. Some station scripts (AUBMP and ROBMP) immediately
call a toggle based on `IsBlueLightEnabled`, while others explicitly switch it off.
Starting the switch off inverts the toggle and leaves parked engines flashing.

**Scenery compatibility rule (inferred, not verified in the original):** some mods use
type 3, without radiation, for runway markers, interior floor polygons and stage washes.
Static objects without an explicit Head switch follow the night clock for that group.
The viewer supplies this default for untracked scenery. For tracked lamps the server
includes the group in the snapshot at night unless a script has chosen a state. An
explicit off is an object record with the bit clear, even if no other switch is active.
This does not affect vehicle headlights, traffic signals, per-ID disables or the normal
schedule of type 0 lamps. A fixed Head record with a brightening panel spanning over
3 m and no corona or radiation draws as overlays, not also as an inferred point
source. A single record can cover the ceiling and all the doors of a station.

In the enhanced renderer, small flat-colour fixture polygons emit directly; broad
panels brighten the surfaces underneath. Use `--light-parts polygons --bloom 0`
to inspect the faces without the coronas or bloom. This does not turn off computed
surface lighting. See [presentation](../presentation.md) for the rendering rules.

Other switches:

- `id`: unique within a prototype. `GameObject::SetLightEnabled(id, on)` switches single
  lights. A concert controller in a mod uses this alongside group switching.
- A placed object on a map stores a list of light ids ([formats/e4m.md](../formats/e4m.md)).
  Its meaning is **unknown**: most placed objects with lights store an empty list; mission 9
  (22:50) lists all its night lamps and windows, mission 11 (11:00) none of its lamps but many
  cars; the night missions 3 and 5 list few. It looks like saved on/off state, not a mask
  (mission 9's lamps and windows are probably lit, play observation, which fits).
- `burnstatus`: values 1, 3 and 7, likely a bit mask of damage states in which the light
  works (**unknown**).
- `billboard`: the add-on calls it "fake volume"; 70 lights in all three corpora (**unknown**).

## Houses, street lamps and map objects

The same `<light>` nodes, mostly `lighttype` 0 (data):

| `lightvis` | Add-on / editor text | Used for | Base lights (houses / objects / open houses) |
|---|---|---|---|
| 0 | always | warning lamps, signs, anything flashing | 23 / 263 / 27 |
| 1 | "at night" | street lamps, shop fronts, lit entrances | 122 / 77 / 78 |
| 2 | "random at night" | windows: mostly polygons, no corona, hardly any radiation | 278 / 1 / 6 |

- This is how the original already expresses "active at night". The add-on names the values
  and both texts are strings in `Em4.exe` (**likely**).
- A typical street lamp has radiation only: 41 of the 42 base prototypes whose lights are all
  steady, radiating night lights have no corona. `Objects/Lanterns/streetlight01` has two
  quads, about 800 and 200 units wide.
- Which hours count as night, and what share of the "random" windows is lit, is **unknown**.
  Each map names a time gradient texture (`Textures/Timegradients/`, 64 × 128) that the
  shaders index with the surface normal turned towards the sun and the time of day
  (**likely**). The base gradients cross half brightness at about 07:00 and 18:00, the
  "long day" ones at 04:40 and 20:30.
- `brightlight` and `darklight` are **not** day and night versions: `darklight` is set on 4
  base lights (tunnel and station floor objects) and `brightlight` on 22 mod lights. By name
  they select the darkening or glowing polygon effect (**likely**).
- Mission scripts switch whole groups of lights by creating lamp objects
  (`Game::CreateAreaLightsAroundTrigger`, `Prototypes/Objects/Dummy/arealight`) and hiding or
  showing them: a hidden object's lights are off (**confirmed**, mission 3).
- A busy city holds many static lights: the base `freeplay` map has 1,015 radiation quads,
  692 lit polygons and 26 coronas on night lamps, 872 polygons of windows, and about 120
  flashing lights outside vehicles.

## Flash

Each light has `flashfreq`, `flashoffs`, `ilimit` and `capintensity`. The editor calls them
flash frequency ("speed"), flash offset, intensity (limit) and cap intensity.

### Working model

```
if flashfreq < 0.001:   level = 1                      (steady)
else:
    s = sin(π · (flashfreq · t + flashoffs))           (t in seconds since the lights were switched on)
    if s <= ilimit:     level = 0
    else:               level = capintensity ? 1 : s
```

`level` scales all three parts. So one full cycle is **2 offset units** (lit part first,
then dark), and a light flashes `flashfreq / 2` times per second.

| Claim | Evidence | Status |
|---|---|---|
| Identical vehicles are not in step: switching the lights on starts the pattern from its beginning | play observation | confirmed |
| Lights do not flash while the game is paused | play observation | confirmed |
| Offsets 1.0 apart are in anti-phase (the cycle is 2 units, only the positive half lights) | Left/right mirrored blue lamp pairs whose two sides differ by one shift for all their lamps: KH 176 pairs shift 1.0 (112 none, 39 other); BFERF 51 shift 1.0 (189 none). The common "alternate" settings are `{0, 0.4}` against `{1.0, 1.4}` and `{0, 0.5}` against `{1.0, 1.5}`. Modders' offsets mostly stay in [0, 2). The tutorial says 1.0/1.5 time differently from 0.0/0.5 | likely |
| `ilimit` is a threshold on the sine: higher gives a shorter blink | Tutorial; range 0–0.99; the editor default 0.71 ≈ sin 45° gives a lit quarter of the cycle | likely |
| `capintensity` = full brightness while above the threshold (square blink); off = follow the curve (smooth, halogen-like, with `ilimit` 0) | About 99 % of flashing lights set it; the name; the tutorial's "halogen-like sine" | likely |
| Very small `flashfreq` (1e-7, 1e-8; 541 lights) and 0 mean steady, ignoring offset and limit | Steady brake and headlights carry `ilimit` 0.7 with offset 0, which the curve alone would leave dark | likely |
| Cycles per second is `flashfreq / 2` (not `flashfreq`) | Base blinkers at 2.5 would be 1.25 Hz (a real car's rate) instead of 2.5 Hz; BFERF and KH blue lights at 3–3.5 would fit better as `flashfreq` Hz | **unknown** |

Lit share of a cycle and flash length:

| `ilimit` | lit share | flash at `flashfreq` 2 | at 3.5 |
|---|---|---|---|
| 0 | 50 % | 500 ms | 286 ms |
| 0.71 | 25 % | 250 ms | 143 ms |
| 0.95 | 10.1 % | 101 ms | 58 ms |
| 0.98 | 6.4 % | 64 ms | 36 ms |
| 0.99 | 4.5 % | 45 ms | 26 ms |

### What the mods use

- Blue lights: `flashfreq` mostly 2–3.5 (base 1.8–3), `ilimit` 0.75–0.99, capped.
- Blinkers: `flashfreq` 2.5, `ilimit` 0.71, capped (all corpora).
- Special lights (BFERF): `flashfreq` 2.5, `ilimit` 0.7.

## Patterns modders build from these

- **Alternating pair or LED bar:** offset 0 on one side and 1 on the other; with a double
  flash, 0 / 0.4 against 1.0 / 1.4 (tutorial: 0 / 0.5 against 1.0 / 1.5).
- **Double or triple flash:** two or three lights on the same spot with offsets like
  0 / 0.3 / 0.8 (the commonest BFERF and KH lamp head).
- **Rotating beacon:** there is no rotation, so it is faked:
  - one blinking corona (the base game's way; `stw` stacks two per side at offsets 0.8 and
    0.3 or 1.3, with 1.8 and 2.0 as frequencies so that the sides drift);
  - four coronas in a small square at offsets 0, 0.25, 0.5, 0.75, sometimes with a fifth
    for the blink (BFERF: 0, 0.5, 1, 1.5, 1.5);
  - two coronas on either side of the beacon, 0.5 apart, plus a larger one in the middle
    halfway between them.
- **Ground light:** radiation was expensive in the original (modders say a radiating box
  per flash makes the game unplayable once a few vehicles are on the map, tutorial), so
  most use a few boxes per light bar. Still, BFERF has a median of 9 radiating blue lights
  per vehicle with blue light radiation.

## Reflective materials (`AlphaReflection`)

Hi-vis vests, uniforms and some signs shine through a prototype flag, not through lights.

| Claim | Evidence | Status |
|---|---|---|
| The editor's "AlphaReflections" checkbox stores the prototype attribute `AlphaReflection` | `UI/Dialogs/proto_obj.xml`; the attribute is in every prototype | confirmed |
| The diffuse texture's alpha is the reflection mask: black for plain cloth, white or grey for stripes, brighter is shinier; saved with an alpha channel (DXT3 or DXT5) | guides; data: of 91 textures used by flagged base prototypes, 86 are DXT3 with a varying alpha (median 19 % of texels at alpha ≥ 32); mods also use DXT5 and uncompressed DDS | confirmed by data |
| Such a surface adds a sphere-mapped environment texture (`Textures/alpha_spec.dds`) multiplied by that alpha; the alpha is not transparency | shaders (`ShinyAlphaLightBase`, `Light_ShinyAlpha`) | confirmed (shaders); that the flag selects them is likely |
| It does not react to lights | the shader has no input from them | likely |

Use (data): base 213 prototypes (objects 94, persons 59, open houses 30, houses 20,
vehicles 10), BFERF 73 (persons 50), KH 37 (persons 21); 91, 71 and 28 textures. **Vehicle
liveries mostly do not use it** (10, 1 and 3 vehicle prototypes): vehicles use `Reflection=1`,
which reflects the surroundings on the whole model (base 273, BFERF 23, KH 313). Their livery
textures hold no hidden mask either: where they have an alpha channel it is nearly all opaque
([light-survey.md](light-survey.md)).

The target look (a photo, not stored in the repository): a Czech police estate at
night, lit by the headlights of a car behind it. The blue and yellow livery glows brightly in
its own colours, the dark paint around it stays nearly black, and the number plate shows white.

## Reference vehicles

For screenshot tests of the legacy look (paths inside each corpus):

| Technique | Corpus | Prototype | What it shows |
|---|---|---|---|
| Simple alternating beacon with radiation | base | `Prototypes/Vehicles/Ambulance/nef.e4p` | 2 blue lights, offsets 0 and 1 at `flashfreq` 3, `ilimit` 0.95; polygon headlights |
| Full base set | base | `Prototypes/Vehicles/Police/stw.e4p` | Headlight radiation, brake and head polygons, blinkers, two double-corona beacons |
| Light bar with lit polygons | BFERF | `Prototypes/Vehicles/__ Feuerwehr/LF_08_1.e4p` | 189 polygons, 31 coronas, offsets 0 / 0.4 / 0.8 |
| Radiation-heavy LED vehicle | KH | `Prototypes/Vehicles/__RD_LANDKREIS/KTW_DRK_1.e4p` | 6 radiating blue lights, offsets up to 1.9 |
| Five-corona rotating beacon (and stress case) | BFERF | `Prototypes/Vehicles/__RD_FEUERWEHR/RTW_BFE_FW_182_2.e4p` | A beacon with offsets 0, 0.5, 1, 1.5, 1.5; 93 lights, 63 coronas, 235 polygons |

## Open questions

Answers need the original game or its editor. In order of how much they change the result:

1. **Flash rate and alternation.** Base ambulance car NEF with blue lights on: do the left
   and right lamp alternate? How often does the left one flash in 20 seconds: about 30, or
   about 60?
2. **Night.** At what time do street lamps come on and go off? Is it the same on maps with a
   long-day gradient?
3. **Cap intensity off.** Does the light fade in and out? **unknown**; a video
   of one such light in the original would settle it.
4. **Burn status.** What the values mean is **unknown** too.
5. **Corona colour of the NEF.** Its two blue lights name `corona0.tga`, a warm white glow,
   and only their radiation is blue. OpenEmery therefore draws white flashes with blue ground
   light. Is that how it looks in the original?
6. **Corona size.** With `coronasize` taken as the sprite's side, do the beacons and blinkers
   look as large as in the original? Blinkers of 12 and 20 units are small glints.
7. **The sun over a day.** Do shadows change direction as the clock runs, or only the light's
   colour? OpenEmery keeps the sun still.
8. **Flash lit time.** AUBMP blue lamps (`1_ELW_1`: `ilimit` 0.98 and 0.8, about 6 % lit by the
   model above) look much fainter in OpenEmery than in a screenshot of the original from the
   maintainer (2026-12-28). With every flash held on, ours is brighter than the screenshot
   (maintainer: too bright), so the original is likely lit longer than the model says, but not
   all the time. A video of the original would give the rate and lit time.
