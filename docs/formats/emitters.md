# `Emitters/*.xml` — particle effects

A particle effect ("emitter") is one XML file `Emitters/<name>.xml`: an `<effect>` with
one or more `<layer>`s, each layer an independent particle system with its own texture,
blend mode, emission, motion and colour/size curves. Fire, smoke, sparks, explosions,
water spray, dust, weather and UI markers all use this format. The original editor for it
is `UI/Dialogs/particle.xml` (`Em4.exe -editor`); its control captions name most fields
and are cited below as "editor".

Survey: `python3 -I tools/emitter_survey.py base=<game>/Data BFERF=<mod> KH=<mod>`
(see the end of this file). Numbers are from the base game, BFERF v1.0.2 and KH.

## Runtime support

`read_particle_effect` reads enabled layers from top-level effects. The viewer
resolves textures through the mounted files and keeps the file's layer order.
Curves with 2–16 values use linear interpolation and the authored scale. Other
counts fall back to start and end values. The reader caps each effect at 64 active
layers and each layer at 4096 particles. Nested emitters, restart variation, full
3D orientation and scene collision remain incomplete. See [GPU rendering](../presentation.md#fire).

Each layer is culled separately. Its bounds include spread, speed, lifetime variation,
the recycling interval and acceleration in world space, so smoke can drift into view
from a chimney outside it. Hose jets use their nozzle and target instead.

## Files and counts

| | Base | BFERF | KH |
|---|---:|---:|---:|
| `Emitters/*.xml` (top level) | 242 | 355 | 353 |
| same name as a base file / of those changed | — | 242 / 55 | 242 / 53 |
| new names (+ Windows copies `x (2)`, `x - kopie`) | — | 52 (+61) | 50 (+61) |
| fire-related by name (fire, smoke, explosion, sparks, haze) | 113 | 216 | 217 |
| XML in subfolders (`Emitters/new/`) | 0 | 191 | 190 |
| `.dds` in `Emitters/` incl. subfolders | 187 | 201 | 198 |
| layers per effect | 1–10 | 1–12 | 1–12 |

- **Encoding (confirmed):** UTF-16LE with BOM, CRLF, `<?xml version="1.0" ?>`, root
  `<effect version="0.1">` in every top-level file of all three corpora. Mod subfolders
  contain one UTF-8 file and one root without `version` each; parse both encodings.
- **Lookup (likely):** an effect is found by its file stem, case-insensitively, in
  `Emitters/` of the mod, then of the base game (mods override base files by name; BFERF
  replaces 42 of the 45 base `burning*` files). Nothing references `Emitters/new/`; those files and
  the `(2)` copies are probably editor leftovers, never loaded.
- **Who names emitters (confirmed):** particle prototypes (`ModelName`), `FireChild`
  `SmallFire`/`LargeFire` `Effect`, `.e4m` FireObjects, and the `emitter` element of other
  layers (below). Scripts spawn effects only through particle prototypes
  (`mod:Prototypes/Objects/Particles/<x>.e4p`). Some names are used by the engine itself
  (e.g. `useextinguish`, `watersplash*`; **likely**).

## Layer structure

Every layer lists its elements in this order, optional ones in brackets (**confirmed**,
3,158/3,158 layers of the three corpora):

```
birthrate priority radius speed direction gravity [rotation] distort distortion size lifetime
startcolor endcolor maxparticles blending Shape Collision TexName Type Enabled [shader]
[restart] delay invisible [fullinit] center [emitter]
[colorRed colorGreen colorBlue colorAlpha alignment newsize newspeed flipTex detail haze]
```

The bracketed tail from `colorRed` to `haze` is present or absent as a block. Layers
without it are an older generation of the format: 30 of 843 base layers (15 files:
`exhaust01/02`, `funnelsmoke01/03`, `smokegrenade`, `sparks03`, `lightning*`, splinters,
`bloodsplash01`,
`stormdirt*`, `waves04`, `wavestail01`), but 249 of 1,160 BFERF layers (94 files,
including its own `burning*c` fires). A renderer must support both.

All values are decimal text (`"%f"` floats, ints for enums). Absent optional elements mean
"off" (**likely**).

## Fields

Units: lengths in world units (about 50 per metre, see [audio.md](audio.md#world-scale));
times in seconds; +Z is up (all **likely**, from values: flames rise with positive
gravity, debris falls with `gravity z = -3000`, lifetimes of 0.5–4 s for flames and smoke).

| Element / attributes | Meaning | Confidence |
|---|---|---|
| `birthrate value` | Particles emitted per second (explosions 500–1000 to burst all at once) | likely |
| `maxparticles count` | Cap on live particles of the layer (and total for `Type 0`) | likely |
| `lifetime time variation` | Particle life in s, ± variation | likely |
| `delay time` | Seconds after the effect starts before the layer emits (`a` variants, explosions) | likely |
| `Type Type` | `0` = one-shot burst (emits `maxparticles` once, then stops), `1` = continuous. Explosion emitters 216/240 layers `0`; fireworks all `0`; `restart` is almost only on `0` layers (204/226) | likely |
| `restart delay delayvar` | Editor "Delayed Restart": re-trigger a one-shot layer after `delay` ± `delayvar` s | likely |
| `fullinit` (no attributes) | Editor "Full Init": start the layer pre-warmed, as if it had been running (all base `b` fires) | likely |
| `Enabled Enabled` | `0` = layer switched off (45 layers) | confirmed (value) |
| `priority value` | `-(layer index)` in all 843 base layers (3,112/3,158 with mods); editor has Up/Down buttons. Draw/sort order of layers | likely |
| `center x y z` | Editor "Position Offset": layer origin relative to the effect origin | likely |
| `radius x y z` | Editor "Radius X/Y/Z": half-extents of the emission volume | likely |
| `Shape Shape` | `0`, `1`, `2` (408/227/208 in base): shape of the emission volume; values do not correlate with the radii | unknown |
| `direction x y z` | Emission direction (mostly `0,0,1`) | likely |
| `direction vx vy vz` | Editor "Dir Variance": random spread per axis (0–1) | likely |
| `direction worldspace` | Editor "Direction in WorldSpace": `0` = rotates with the object, `1` = world axes (sparks, snow, lightning). `2`/`4` only in two mod files (`rauch1_inn_weiss`, `rauch2_inn_weiss_schw`) | likely (0/1); unknown (2/4) |
| `speed start end variation` | Initial and final particle speed, ± variation | likely |
| `gravity x y z` | Constant acceleration; positive z = buoyancy (flames 20–250), negative = falling | likely |
| `rotation startspeed startvar endspeed endvar randomStart` | Editor "Rotate": sprite spin speed at start/end with variance; `randomStart` = random initial angle. Absent = no spin | likely |
| `distort value` + `distortion sx sy sz ex ey ez` | Editor "Distort" with StartX..EndZ: per-axis stretch of the sprite at start/end (only on sparks, lightning and one mod jet, 17 layers) | likely |
| `size start startvariation end endvariation` | Particle size at birth and death with variances; size is the sprite's edge length or radius (unknown which) | likely |
| `newsize numValues scale v0…` | Size curve over life: `size = scale × v(t)`; overrides `size` when present (smoke with `size end 0` still grows by its curve) | likely |
| `newspeed numValues scale v0…` | Speed curve over life, same encoding | likely |
| `startcolor`/`endcolor r g b a` | 0–255 colours. Without curves: the colour over life. With curves they are stale editor values (below) | likely |
| `colorRed/Green/Blue/Alpha numValues scale v0…` | Colour curves over life, `value = scale × v(t)` (scale 255; 12 mod layers use 74) | likely |
| `blending mode` | `0` = additive, `1` = alpha blend (below); `2` in one BFERF layer | likely; unknown (2) |
| `TexName TexName` | Texture path, `mod:Emitters/x.dds` or `base:...` | confirmed |
| `alignment type` | `0` = camera-facing billboard (2,009 layers). `3` (617): floor flames of `burningfloor*`, water chutes, fog, contamination clouds, debris; possibly ground-parallel quads. `2`: 3 mod layers | likely (0); unknown (2, 3) |
| `Collision Collision` | `0` none; `2` on debris, splinters, explosion parts (falls and hits the ground, `r_particlebounce = 0.3` in `em4.cfg`); `1`, `3` rare | likely (0/2); unknown (1/3) |
| `flipTex u v` | Editor "Flip U/V" (random or fixed mirroring per layer, unknown which) | unknown |
| `detail value` | `1`, `2`, `4`: minimum "Particle Details" option (low/medium/high, `e4_particledetail`) at which the layer is drawn. 107 of 113 haze layers are `4`; extra smoke layers of fires are `2` | likely |
| `haze enabled` | Heat-haze layer (below) | likely |
| `invisible computealways stayalive` | Editor "Compute always" and "Continue after invisible: N seconds" (off-screen simulation) | likely |
| `emitter name` | Editor "Emit emitter": every particle carries a child effect (`*_2emit`, `exploparts_2emit*`, `smoking_emitter01/02`, `molotov_2emitfire_*`): trails behind flying debris, fireworks, molotovs | likely |
| `shader name` | Editor "Use Shader Effect": an `EFFECT` of `shader.vsf`; `Particle_NoZ` on `minescan`/`minefound` markers | likely |

### Curves

- Points `v0..v(n-1)` are spaced evenly over the particle's life (**likely**), linearly
  interpolated (**unknown**). `numValues` 2–7 for RGB, 2–10 for alpha, size and speed.
- Values are on a grid of 1/105 or 1/255 (**confirmed**: all 6,558 RGB points, 98.3% of
  alpha points): the editor's curve widget is evidently 105 pixels high. Size and speed curves
  likewise; `newspeed` points can be negative (down to −0.14).
- Curve colour `scale` is 255 everywhere except 12 mod layers (74).
- The R, G and B curves of a layer always have the same `numValues` (**confirmed**).
- Alpha usually starts and ends at 0 (1,975 of 2,630 curves): particles fade in and out.
- `startcolor`/`endcolor` equal the first and last curve points in only 20 of 813 base
  layers; the most common pairs (`220,220,199,250 → 150,69,0,0`, `255,99,71,0 → 245,245,220,255`)
  are copied unchanged through hundreds of unrelated layers. So with curves present,
  the curves are used (**likely**).

## Blending and the shaders

- **`blending mode 0` = additive, `1` = alpha blend (likely).** All corpora: flame textures
  530 layers with 0 and 89 with 1; smoke textures: 43 with 0, 683 with 1; layers whose curve colour is
  dark (< 100) are 143 × mode 1 and 22 × mode 0 (dark additive particles would be invisible).
  A typical fire mixes both: additive `flame_002/003/014/016/017` for the bright core plus
  alpha-blended `flame_009/013` for opaque tongues and alpha-blended smoke.
- `shader.vsf` (see [vsf.md](vsf.md)): `EFFECT Particle` → `SHADER Particle`: blend
  `src_alpha, one` (additive), alpha test at 0.01, no depth writes, texture modulated by the
  vertex colour. `Particle_NoZ` is the same without depth test. The engine presumably
  switches the blend function per layer (**likely**; the library holds only the additive one).
- Particle colour = texture × curve colour (**likely**, `envmode = modulate`). So smoke
  darkness comes from both: `smoke_005` (texture mean 28) is black, `smoke_002` × curve 217
  is mid-grey, `smoke_004` × curve 78–117 (tyres) is near-black.

### Heat haze

- 37 base layers have `haze enabled="1"` (113 with the mods), all but `flashgrenade`
  (`flameexplo02.dds`) with texture `haze_001.dds` (RGB black, alpha = soft blob), almost
  all blend 1 and `detail 4`, big particles (200–1000), usually layer 0 of house, floor,
  oil, tree and aircraft fires and of `explosionbig01`/`explosioncar01/02`; also
  `haze_flickering01..03`.
- `shader.vsf` has `EFFECT HeatHaze` (GLSL / Radeon 8500 fallbacks) and `HeatHazeSmoke`:
  a screen-space distortion. The scene texture is sampled at the projected position
  displaced by a scrolling Perlin-noise offset map (`Textures\perlinnoise.tex`), the
  displacement scaled by the particle's alpha; the result's alpha is particle alpha ×
  vertex alpha. The `_Smoke` variant mixes 80% distorted scene with 20% particle colour.
  So a haze layer draws no colour of its own (**likely**).

## Textures

Fire textures in the base game are single sprites, not atlases or flipbooks (**confirmed**
for the 16 main flame, smoke, explosion and haze textures, looked at; **likely** for all: on
every fire texture the border alpha is about 0 and the alpha along the centre lines high).
All base fire textures are DXT3 with full mip chains, 64×64 or 128×128
(`Emitters/default.dds` 16×16).

| Textures (base) | Size | Look (alpha-weighted mean RGB) |
|---|---|---|
| `flame_002`, `flame_013`, `flame_014`, `flame_015` | 64² | orange to pale yellow tongues |
| `flame_003..009`, `flame_011`, `flame_016`, `flame_017`, `fire12_128_heller3labhigh`, `fire04` (64²) | 128² | yellow-orange (`flame_003` 241,200,117; `flame_009` 245,236,173) |
| `smoke_001..009`, `smoke_013`, `smoke00..03`, `smoke05`, `smoke07`, `smoke14_2` | 128² | grey puffs, means 28 (`smoke05`) to 220 (`smoke03`, `smoke07`, `smoke_009`) |
| `sparks_001/002` (64², tiny dots), `sparks_003` (128²), `sparks_004`, `sparks03` | 64–128² | orange dots |
| `explosion_001/004` (64²), `explosion_002/005` (128²) | | fireball, orange |
| `haze_001` | 128² | black, soft alpha (distortion mask) |
| `debris*`, `glass_00*`, `flash_00*` (lightning bolts) | 32–128² | |

- **Missing (confirmed):** `base:/textures/particles/default.dds` (used by 10 base
  emitters incl. `explosionbig01`, `explosioncar01/02`) is absent in the games checked.
  Only when that path is missing, OpenEmery uses the base game's `Emitters/default.dds`
  instead. BFERF and KH also miss `mod:Emitters/flame00.DDS`; unrelated missing files
  are not substituted.
- **Case:** 8 of 146 base references differ in case from the file (e.g. `flame_009.DDS`).
- **Mods (confirmed):** BFERF/KH replace many base textures with uncompressed 32-bit RGBA
  **without mipmaps**, recoloured deeper red (`flame_003` mean 195,47,0 instead of
  241,200,117; smoke textures darker), and add photographic flames and smoke in
  `Emitters/CG Effects/` (`Flames00xx_*.dds` 512×1024, 1024², `Smoke_Black1/2`,
  `Smoke03xx_S` 512²) plus non-power-of-two images (788×1600, 802×1600, 1116×1352 RGB24).
  How the original draws a 1:2 texture on a particle is **unknown**.

## `a`/`b`/`c` variants

Fire emitters come in families `<name>NNa`, `<name>NNb` (sometimes `c`):

- **`a` = ignition (confirmed, base):** layers start staggered (`delay` 2–14 s), no
  `fullinit`, often an extra `Type 0` smoke layer with delay 0 that puffs once while the
  flames appear; usually more `maxparticles` in total.
- **`b` = fully developed (confirmed, base):** every layer `delay 0` and `fullinit`,
  often one layer fewer (the start-up smoke puff), similar or bigger sizes.
- Prototypes put the `a` effect in `SmallFire` and the `b` effect in `LargeFire`
  (1,500+ uses each, below). Exceptions: `aircraftfire01a/b/c` are all full fires of three
  sizes; base `burningobject02c` is a bigger `a`. BFERF/KH `*c` files are old-format
  (no curves) alternatives.

## Fire types in the data

| Family | Flames | Smoke | Notes |
|---|---|---|---|
| `burninghouse01-03`, `burninghousefront01-03` | `flame_013/014/016/017` | `smoke_002` (mid grey) | haze layer; strong rise (gravity z 50–250); `front` = from a window/facade |
| `burningobject01-06` | `flame_003/004` additive + `flame_009` alpha | `smoke_003` (light grey) | small (sizes 40–220) |
| `burningfloor01-03` | `flame_002` (alignment 3) + `flame_003` | `smoke_001` | burning floor or liquid pool; `m04` oil FireObjects |
| `burningtree01-03`, `burningforest01` | `flame_005/006/007` | `smoke_004` | `sparks_001` embers |
| `burningtires01`, `burningtireswindow01` | `flame_006/011` | `smoke_004`, curve colour 78–117 | black smoke |
| `burningoil03`, `burningoil03_big` | `flame_015/008`, `fire04`, `fire12…` | `smoke_005`, `smoke14_2` | black smoke, low flames (gravity ≈ 0) |
| `carburns01` | `flame_009/013/014` | `smoke_003`, curve colour 112 | dark smoke |
| `aircraftfire01a/b/c` | `flame_013/014/016/017` | `smoke_002` | big (sizes up to 450), haze |
| `industryflame01` | `flame_002/008` tinted purple/blue | `smoke_005` | gas flare |
| `molotov01/02`, `molotov_2emit*`, `speedfire01`, `fire01_emit2single`, `tuthousefire01` | | | thrown and fast fires |
| `smokingobj*`, `smokingopenhouse*`, `housesmoke*`, `inhousesmoke*`, `funnelsmoke*`, `smokeaccidentcar` | — | `smoke_003/004/006/007/008` | smoke only (smouldering, chimneys) |
| `flyingsparks01`, `firesparks01`, `sparks*` | | | sparks and embers, additive |

BFERF/KH add `burningoil01/02` (+`_mid`, `small`), `burningstraw01`, `balken_gluehen`
(glowing beams), black/grey smoke `raucheffekt_*`, `rauch*_inn_weiss` (indoor smoke) and
replace every base `burning*` with denser, darker versions. No emitter is named after gas
fires other than `gas01` (a green gas cloud, not fire) and `industryflame01`.

## Explosions

- Emitters: `explosionbig01`, `explosioncar01/02` (e.g. `explosionbig01`, 10 layers: haze
  shock, flash `flame_011`, fireball `explosion_001/005`, falling `default.dds` parts with collision,
  debris `debris_001` with `gravity -3000`, long-lived `smoke_013` cloud), `explosionparts01`
  + `exploparts_2emit01..03` (flying parts trailing smoke and fire), `grenade_explo01`,
  `wheelburst01`, `windowexplo01` (glass + flash), `explo*tail*_2emit`. Mods add
  `explosioncar03`, `explosioncarv*`, `explohouse01/02`, `truck_explosion0`, etc.
- The blasts (`explosionbig01`, `explosioncar01/02`, `windowexplo01`, `wheelburst01`) are
  one-shot (`Type 0`) in every layer, with delays of 0–2.1 s (**confirmed**); the trails of
  flying parts (`exploparts_2emit*`) are continuous for the part's life. 56 of 64 base
  explosion layers are `Type 0`.
- Triggers: materials with `explode="1"` in `Specs/materials.xml` (24 in each corpus: cars,
  gas bottles, oil tanks, pipelines; `force`/`forceradius` = blast); `explosionbig01` in
  `LargeFire` lists of FireChilds and FireObjects (e.g. `m18` `CarBigM07`); scripts
  (`Explode`) and particle prototypes such as `explosioncar02.e4p`.

## Extinguishing agents

Base emitters: `useextinguish` (extinguisher spray, `watercloud_005/009`), `watercloud01`
(`extinguisher_spray2` + `watercloud_002`), `waterjet01` + `waterjet01_2emit`
(`water_003`), `pumpwater01`, `watersplash01..05`, `watersplash01a`, `watersplash_2emit`,
`watersplashes01`. Mods add `waterjet`, `waterjet02/03`, `waterjet_lpf`, `vollstrahl1/2`
("solid jet"), `cleanhydrant`. There is no foam, powder, CO₂ or steam emitter in any corpus
(**confirmed** by name and texture). The hose stream itself is probably the `Water stream`
effect of `shader.vsf`, not particles (**likely**).

## How fire uses emitters

### Particle prototypes

`Prototypes/Objects/Particles/*.e4p` (base 216, BFERF 18, KH 4): `isparticle = 1`,
`ModelName` = emitter name without folder or extension (**confirmed**, all; 209/216 file
stems equal the name, others differ, e.g. `Dustcloud02.e4p` → `dustcloud2`). Base
`wheelsmoke.e4p` names `wheelsmoke01`, which exists only in the mods. Such prototypes are
attached to other prototypes as `Children/Child` (chimney smoke `funnelsmoke04`,
`smokingopenhouse01`, `explosionbig01`, ...).

`Child BurnStatus` of attached particle children: `7` (238), `1` (97), `2` (6). Lights carry
`burnstatus` `7`, `3`, `1`. A bit mask normal = 1, half burned = 2, full burned = 4, saying in
which states the child is shown, fits: chimney smoke `funnelsmoke04` is `1` (stops once the
house burns), `windowexplo01` of `tirewarehouse01` is `2` (**likely**).

**Confirmed in FUBMP free play.** Eleven chimneys attached to houses have their own
optional `feu` particle child (`Instantiate 0`). Enabling the chimney leaves that child off.
The seven separate `Schornstein` objects also start with it off. `FOXCallManager` switches
`feu` on for call 410, before the house itself needs to burn. The same script copies
`FCM_*_E` objects for incidents and starts the copies as effects.

**Likely.** A house's `FireSignal` smoke is a fire indicator. FUBMP lists one on a holiday
house even when it starts cold. OpenEmery requires both an enabled child and active fire on
that object, independent of how much of the house has burnt. Ordinary chimney smoke still
follows the map's child list and burn mask. The `quiet_particles` and `fire_signal_children`
lists in compat.toml let mods change these defaults ([particle objects](../sim.md#particle-objects)).

### `FireChild` in prototypes

`/Prototype/Children/FireChild` (base 1,146 in 625 prototypes; BFERF 685; KH 772); every
one has exactly these attributes (**confirmed**):

| Attribute | Meaning | Confidence |
|---|---|---|
| `Name` | `FireObject` (1,101), `burning`, `Exploding`, ... (free text) | confirmed (values) |
| `PosX/Y/Z` | Centre of the fire zone, prototype space | likely |
| `InnerRadius`, `OuterRadius` | Editor "Inner-/Outer-Radius"; outer ≥ inner | likely |
| `Material` | Name in `Specs/materials.xml` (all resolve, case-insensitively; 30 empty) | confirmed |
| `ID` | Unique id | likely |
| `Inhouse` | Editor "Inhouse Fire" (0/1): fire inside a building | likely |
| `Unlink` | Editor "Unlink Effect" (0/1) | unknown |

Child nodes: `Smutpatch` (see [smu.md](smu.md)), `SmallFire` and `LargeFire`, each with
`Effect` (emitter name), `PosX/Y/Z` and `RotX/Y/Z` (degrees). Most FireChilds have one
`SmallFire` and one `LargeFire` (728), or 2 + 2 (216). Rotation is almost always `RotX`
only (2,027 non-zero vs 68 `RotY`, 171 `RotZ`), with values like ±90, ±180, so `RotX` is
most likely the heading around the vertical axis (**likely**). Effect positions fit the
prototype's model bounds (`CBOX` ± 50) as prototype-space points in 2,667 of 3,002 checked
base effects and as offsets from the FireChild centre in 1,690 (**likely** prototype
space). Base effects that are not base emitters: 10 names (`explosionwindow01`, `flame0`,
`carsmoke01`, `explosioncar03`, `brrzt`, ...), most of which exist only in the mods'
`Emitters` folders.

A forced burn starts the small effects. A TreeLarge point selects large effects at
315 of 350 (**confirmed** for this material). OpenEmery selects one list at a time
and uses the other if the selected list is empty. The exact overlap during transitions
is **unknown**. Map positions are treated as offsets from the fire centre and prototype
positions as local to the model. The first rotation component supplies heading.

### `.e4m` FireObjects

Section 4 of the map ([e4m.md](e4m.md)); base 58 (m04 7, m07 2, m09 3, m11 2, m18 4,
m20 40), none in the mod maps. Record after the actor header:

| Bytes | Content | Confidence |
|---|---|---|
| 24 | bbox `6 × f32` = centre ± `InnerRadius` | confirmed (58/58) |
| 4 | `u32 0x104` (version) | confirmed |
| 12 | centre `3 × f32` (world) | confirmed |
| 4 + 4 | `f32 InnerRadius`, `f32 OuterRadius` (as `FireChild`; editor `fireobject.xml`) | confirmed (inner), likely (outer) |
| lstr8 | material name (all resolve in `materials.xml`) | confirmed |
| 4 | zero in all 58 | confirmed (value) |
| `u32 c1` + `c1 × (lstr8 + 24)` | `SmallFire` list: effect, position `3 × f32` relative to the centre, rotation `3 × f32` degrees | likely |
| `u32 c2` + `c2 × (lstr8 + 24)` | `LargeFire` list, same layout | likely |

The lists hold `burningfloor03a`/`burningobject03a` (small) and `burningfloor03b`,
`burningobject03b`, `explosionbig01` (large), matching the FireChild pairing. One rotation is
non-zero (`m18` `explosionbig01`, −37.9°, first component). 39 of the 58 (all named
`kazonka*`/`kaz*`) have no effects: fire zones without particles of their own.

### Other fire data in prototypes

- `HalfBurnedModelName`/`FullBurnedModelName` (base 28/125 set): model swap at
  `OBS_HALFBURNED`/`OBS_FULLBURNED` (**confirmed**). See [attachment masks](e4p.md) and
  [damage thresholds](../legacy/behaviour.md#object-damage-from-fire).
- `SmokeLevelDuration` on 273 base prototypes (1.5 s on 247, 0.1, 1.0): scripts set it too
  (`SetSmokeLevelDuration`); meaning **unknown**.
- `Specs/materials.xml` (151 base): `combustion maxtemp burntime chargetime cooling heatres
  force forceradius explode`. The fire-logic session owns it ([fire.md](../fire.md)).

## Burn marks

- `.smu` smut patches ([smu.md](smu.md)) are the soot marks: they live under `FireChild`,
  their textures `Textures/Smut/*.tga` (256² or 512² 32-bit TGA) are dark (mean luminance
  20–70) with soft alpha masks named after surfaces (`concrete_dark01`, `roof_wooden02`,
  `wall_dark01`, `dummysmut`, `radial_spot`), and `EFFECT Smut` of `shader.vsf` draws them
  alpha-blended, alpha-tested at 0.04, depth offset −6, lit by the time-of-day gradient
  (`Textures\timegradient.tga`) (**likely**).
- Burned models: `shader.vsf` `LightBurn_*` effects add a multiplicative pass
  (`dst_color, zero`) with `Textures\fullburned01.dds` (512² DXT1, grey 132) and
  `Textures\burned_spot01.dds` (256² DXT3, dark spots with alpha) (**likely**: darkening
  burned objects).

## Open questions

- `Shape` values, `alignment` 2/3, `Collision` 1/3, `flipTex`, `blending` 2, `worldspace`
  2/4: need a look at the original (open question).
- Whether `size` is a radius or a full edge length; whether curve points are interpolated
  linearly; how `birthrate`, `maxparticles` and `Type` interact exactly.
- Which coordinate frame `SmallFire`/`LargeFire` positions use (most fit prototype space,
  some fit the FireChild centre), and what `Unlink` does.
- Whether the small and large effects overlap while a fire grows or cools.

## Tool

`tools/emitter_survey.py [NAME=]DIR ...` (first directory = base `Data`, the others mods)
prints: counts, every element and attribute with ranges and enum values (`--only fields,enums`),
curves, start/end colours, texture references and their resolution plus format, size, alpha
and mean colour of every fire texture (`--only textures`, ~30 s; `--png OUTDIR` writes them
as PNG), one line per layer of every fire-related emitter, blend mode versus texture and
colour, haze layers, a/b/c families, particle prototypes, `FireChild`s, `.e4m` FireObjects and
explosive materials. `--dump NAME` prints one emitter. It reads only.
