# Vehicle lights in the original game

How lights on vehicles (and lamps, houses, traffic lights) are stored in prototypes and how
the original draws and flashes them. Mods depend on these exact tricks, so OpenEmery's
default look reproduces them (D-083; design in [presentation.md](../presentation.md#vehicle-lights)).

Sources, named in the tables below:

- **data:** `tools/light_survey.py` over every prototype of the base game, BFERF v1.0.2 and
  KH; full numbers in [light-survey.md](light-survey.md).
- **shaders:** the effect definitions the game ships in `Data/shader.vsf` (game data, not
  code; [formats/vsf.md](../formats/vsf.md)).
- **add-on:** the community Blender exporter for `.e4p`
  (`reference/tools/blender/io_scene_e4p.zip`), which names fields and enum values.
- **tutorial:** a community modding tutorial (forum post), passed on by the maintainer on
  2026-12-15.
- **strings:** plain text strings in `Em4.exe` (editor labels, shader names); no code was
  disassembled.

**confirmed** = checked against many files or stated by the game's own data; **likely** =
several independent hints; **unknown** = not settled, see [Open questions](#open-questions-for-the-maintainer).

## Parts of a light

A prototype has a `<lights>` list; each `<light>` can have up to three visible parts and one
flash setting that drives all of them. Field list and types: [formats/e4p.md](../formats/e4p.md#lights).

| Part | Fields | What it is | Status |
|---|---|---|---|
| Corona | `corona`, `coronatex`, `coronasize`, `offset` | A glow sprite facing the camera at `offset` | confirmed |
| Lit polygons | `<polydata>` / `<litpolygon>` | Hand-drawn polygons around the lamp head that look lit while the light is on; some modders use them as the only glow (LED bars). 778 BFERF and 648 KH lights have polygons and no corona | confirmed |
| Radiation | `radiate`, `<points>` (4), `lightmap`, `color` | A flat textured quad that brightens the surroundings | confirmed fields; the drawing is **likely** |

### How they are blended

From the shaders (**confirmed** for coronas and polygons):

| Effect | Blend (source colour s, what is on screen d) | Notes |
|---|---|---|
| `Corona` | `d + s·alpha(s)` (additive) | No depth test: the whole sprite is drawn over everything, and the engine decides per corona whether it is visible (the Vision engine has per-entity "corona blocking" traces, strings). Alpha test at 0.01. Fog applies. Texture × vertex colour |
| `LitPolygon` (`litpoly_noglow`) | `d·(1 + s)` | Depth tested, no depth write, pulled towards the camera (depth offset). No texture: flat `litpolycolor` |
| `LitPolygon_glow` | `d·(1 + s)` | As above, times `Textures/litpolygon_glow.tga` |
| `LitPolygon_darken` | `d·s` | Multiplies (the shader names a texture `litpolygon_glow3.tga` that the game does not ship). Which field selects glow or darken (`brightlight`, `darklight`) is **likely** by name |
| Radiation | `d·(1 + s)` | **Likely**: the radiation textures are a white shape on black without alpha, which only works with a blend that leaves black unchanged; the engine's light source shaders use `d·(1 + s)` |

So radiation and lit polygons multiply what is underneath (a dark surface stays dark),
coronas add light. All of it happens in the original's 8-bit display space, not in linear
light.

### Coronas

- Textures live in `Textures/Coronas/` of the game or mod: 32 × 32 or 64 × 64, 32-bit TGA
  (**confirmed**). The shape is mostly in the alpha channel, the colour in the RGB channels.
  BFERF and KH ship 66 and 68 files, among them 26 and 28 names the base game lacks, and
  replace 5 and 6 base textures of the same name; no light names a missing corona texture.
- `coronasize` 4–128, typically 5–70. Its unit is **unknown** (working assumption: the side
  of the sprite in world units, so it shrinks with distance like the vehicle does).
- Whether `color` tints the corona is **unknown**: most lights have the grey default
  `#646464` and a coloured texture.

### Lit polygons

- 1–20+ polygons per light, mostly quads (3 to 20+ points) in prototype space; `textured`
  is almost always 0 (**confirmed**, data).
- One BFERF vehicle can have 1,794 polygons, one KH vehicle 1,716; the median vehicle with
  polygons has 16 (mods) or 8 (base).

### Radiation quads

- Four corners, **always** flat (all four `z` equal, 4,152 of 4,152 radiating lights), often
  stretched or sheared, not rectangles (**confirmed**).
- `z` is near the lamp's height in the base game (headlights 36, roof beacons 70–139) and
  often 0 in mods (**confirmed**). Whether the original draws the quad flat at that height
  or lays it over the surfaces below is **unknown**.
- Corner to texture: corner 0 → top left, 1 → top right, 2 → bottom right, 3 → bottom left
  of the image (**likely**: with this the `semicircle` brake light is brightest at the car
  and the `headlight` pattern's bright arc lies ahead of the car). Which diagonal splits the
  quad into triangles is **unknown** (visible on strongly stretched quads).
- Sizes: median longest side 270–450 units (4–7 m) for blue lights, headlights up to
  3,600 units.
- Lights without radiation still store four points, often the default square of ±100.

## Light type: which switch turns a light on

`lighttype` (names from the add-on; **confirmed** by the data: brake lights are red, blinkers
yellow or orange, blue lights blue):

| `lighttype` | Name | On when (OpenEmery) |
|---|---|---|
| 0 | Standard | Always (**likely**) |
| 1 | Brake | brake lights on |
| 2 | Blue | blue lights on |
| 3 | Head | headlights on (also by itself at night: **unknown**) |
| 4 | Special | special lights on |
| 5 / 6 / 7 | Traffic green / yellow / red | traffic light is green / yellow / red |
| 8 / 9 | Blinker left / right | blinker is left or both / right or both |

No type belongs to the work light or the searchlight (`Vehicle::IsLightOn`,
`IsSearchlightOn`).

Other switches:

- `id`: unique within a prototype. `GameObject::SetLightEnabled(id, on)` switches single
  lights (no base or target mod script calls it), and each placed object on a map stores
  the ids of its enabled lights ([formats/e4m.md](../formats/e4m.md), **confirmed**).
- `lightvis`: 0 always, 1 only at night, 2 randomly at night (add-on; **likely**: type 2 is
  used by house windows). Base headlights and blinkers are mostly 1.
- `burnstatus`: values 1, 3 and 7, likely a bit mask of damage states in which the light
  works (**unknown**).
- `billboard`: the add-on calls it "fake volume"; 70 lights in all three corpora (**unknown**).

## Flash

Each light has `flashfreq`, `flashoffs`, `ilimit` and `capintensity`. The editor calls them
flash frequency ("speed"), flash offset, intensity (limit) and cap intensity.

### Working model

```
if flashfreq < 0.001:   level = 1                      (steady)
else:
    s = sin(π · (flashfreq · t + flashoffs))           (t in seconds)
    if s <= ilimit:     level = 0
    else:               level = capintensity ? 1 : s
```

`level` scales all three parts. So one full cycle is **2 offset units** (lit part first,
then dark), and a light flashes `flashfreq / 2` times per second.

| Claim | Evidence | Status |
|---|---|---|
| Offsets 1.0 apart are in anti-phase (the cycle is 2 units, only the positive half lights) | Left/right mirrored blue lamp pairs whose two sides differ by one shift for all their lamps: KH 176 pairs shift 1.0 (112 none, 39 other); BFERF 51 shift 1.0 (189 none). The common "alternate" settings are `{0, 0.4}` against `{1.0, 1.4}` and `{0, 0.5}` against `{1.0, 1.5}`. Modders' offsets mostly stay in [0, 2). The tutorial says 1.0/1.5 time differently from 0.0/0.5 | likely |
| `ilimit` is a threshold on the sine: higher gives a shorter blink | Tutorial; range 0–0.99; the editor default 0.71 ≈ sin 45° gives a lit quarter of the cycle | likely |
| `capintensity` = full brightness while above the threshold (square blink); off = follow the curve (smooth, halogen-like, with `ilimit` 0) | About 99 % of flashing lights set it; the name; the tutorial's "halogen-like sine" | likely |
| Very small `flashfreq` (1e-7, 1e-8; 541 lights) and 0 mean steady, ignoring offset and limit | Steady brake and headlights carry `ilimit` 0.7 with offset 0, which the curve alone would leave dark | likely |
| Cycles per second is `flashfreq / 2` (not `flashfreq`) | Base blinkers at 2.5 would be 1.25 Hz (a real car's rate) instead of 2.5 Hz; BFERF and KH blue lights at 3–3.5 would fit better as `flashfreq` Hz | **unknown** |
| The clock is the game's time, shared by all vehicles | simplest reading | **unknown** |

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

## Reference vehicles

For screenshot tests of the legacy look (paths inside each corpus):

| Technique | Corpus | Prototype | What it shows |
|---|---|---|---|
| Simple alternating beacon with radiation | base | `Prototypes/Vehicles/Ambulance/nef.e4p` | 2 blue lights, offsets 0 and 1 at `flashfreq` 3, `ilimit` 0.95; polygon headlights |
| Full base set | base | `Prototypes/Vehicles/Police/stw.e4p` | Headlight radiation, brake and head polygons, blinkers, two double-corona beacons |
| Light bar with lit polygons | BFERF | `Prototypes/Vehicles/__ Feuerwehr/LF_08_1.e4p` | 189 polygons, 31 coronas, offsets 0 / 0.4 / 0.8 |
| Radiation-heavy LED vehicle | KH | `Prototypes/Vehicles/__RD_LANDKREIS/KTW_DRK_1.e4p` | 6 radiating blue lights, offsets up to 1.9 |
| Five-corona rotating beacon (and stress case) | BFERF | `Prototypes/Vehicles/__RD_FEUERWEHR/RTW_BFE_FW_182_2.e4p` | A beacon with offsets 0, 0.5, 1, 1.5, 1.5; 93 lights, 63 coronas, 235 polygons |

## Open questions for the maintainer

Answers need the original game or its editor. In order of how much they change the result:

1. **Flash rate and alternation.** Base ambulance car NEF with blue lights on: do the left
   and right lamp alternate? How often does the left one flash in 20 seconds: about 30, or
   about 60?
2. **Ground light.** NEF or police STW at night, camera tilted low: does the blue (or
   headlight) patch lie on the ground, also climbing over walls and people standing in it,
   or float as a flat sheet at lamp height? Does black asphalt get tinted, or stay dark?
3. **Corona size.** When you zoom far out, does a corona shrink with the vehicle or stay
   the same size on screen? Do you see a rear light's glow from the front, through the body?
4. **Corona colour.** In the editor, give a light with a white corona texture a pure red
   colour: does the glow turn red?
5. **At night.** Do headlights come on by themselves? Are blinkers visible by day?
6. **Automatic lights.** Do civilian cars show brake lights when stopping and blinkers when
   turning, without a script?
7. **Cap intensity.** In the editor, a flashing light with cap intensity off: does it fade
   in and out smoothly, and how bright is it at intensity 0.9?
8. **Sync and pause.** Do two identical vehicles flash in step? Do lights keep flashing
   while the game is paused?
9. **Editor labels.** What options does the light dialog offer for visibility and burn
   status?
