# Fire-related sounds

Which fire, explosion, collapse, water and extinguisher sounds the base game and
the target mods ship, and how they are referenced. Input for positional fire sound
(see [fire.md](../fire.md)). General sound formats and reference forms are in
[audio.md](audio.md).

Surveyed with `tools/fire_sound_survey.py` (reads WAV headers and samples, Ogg
headers, string literals in scripts (container-wrapped ones unwrapped), XML,
`.e4p` and `.e4m` strings, and, with `--exe`, the sound paths among the strings of
`Em4.exe`; no code of the executable was read):

```
python3 -I tools/fire_sound_survey.py --exe "<game>/Em4.exe" base="<game>/Data" \
    BFERF="reference/mods/BFERF v1.0.2" KH="reference/mods/Kralovske Hradiste mod"
```

Paths below are relative to `Data/` or the mod folder. "Loop" is judged from the
samples: **yes** when the first and last 50 ms are at full level and the jump from
the last to the first sample is no larger than the file's usual sample-to-sample
step; "fades" when one end is more than 12 dB below the file's average (a one-shot);
"click" when the ends are at full level but the seam jumps.

## Summary

- **Confirmed:** no prototype (`.e4p`), map (`.e4m`), `materials.xml` entry or other
  spec XML names a fire, flame, explosion or water sound. `materials.xml` has only
  burn physics (`combustion`, `maxtemp`, `burntime`, `explode`, `force`...), no sound
  field. The `Door` `OpenSound`/`CloseSound` strings are empty everywhere and the
  prototype `Sound` int is only on vehicles ([audio.md](audio.md)).
- **Confirmed:** the engine names the general fire, explosion, hose and extinguisher
  sounds itself. `Em4.exe` contains these paths as UTF-16 or ASCII strings:
  `mod:/Audio/Ambient/fire0%i.wav`, `mod:Audio/FX/destruction/explosion0%i.wav`,
  `.../explosion05.wav`, `.../explosion06.wav`, `.../molotov01.wav`,
  `.../doordown01.wav`, `mod:Audio/FX/equipment/hose01.wav`, `.../hosecoupling.wav`,
  `.../fireextinguisher01.wav`, `.../fireextinguisher02.wav`,
  `mod:Audio/FX/misc/Hose01.wav`, `mod:Audio/FX/vehicles/extinguish01.wav` – `03`,
  `.../watersplash01.wav`, `mod:Audio/FX/Vehicles/decontaminate.wav`,
  `mod:Audio/FX/misc/treefall01.wav`/`02`.
- **Confirmed:** the only general fire loops are `Audio/Ambient/Fire01.wav`,
  `Fire02.wav`, `Fire03.wav`, chosen by the `fire0%i.wav` pattern. No map Sound
  area uses them (no `.e4m` in any corpus names a fire sound) and no script does.
  **Likely:** the engine starts one of them for burning objects. **Unknown:**
  whether it is one per burning object, per fire child, or per cluster; how `%i` is
  chosen (random, or by fire size); the volume and range. Ask the maintainer how it
  sounds in the original.
- **Confirmed:** neither mod adds or replaces a fire loop or an explosion. Both
  replace the base hose, water-cannon and extinguisher sounds with **quieter copies of
  the same recordings** (sample correlation 1.000, 15 to 35 dB down). Both mods'
  authors found the original water sounds too loud.
- **Confirmed:** missions play their own set-piece sounds from scripts
  (`Audio::PlaySample` 2D, `PlaySample3D(file, pos, loop)`), e.g. mission 12's
  burning oil (`mission_flame.wav` looped at the flame effect, the oil fountain looped
  with `SetVolume` following the particle effect strength).

## Base game files

Lengths and formats **confirmed** (read from the files). Level = RMS / peak dBFS.

### Fire (crackle and roar)

| Path | Format | Length | Level | Loop | Used by |
|---|---|---|---|---|---|
| `Audio/Ambient/Fire01.wav` | 22,050 Hz stereo 16-bit | 4.91 s | −10 / 0 | yes | `Em4.exe` `fire0%i.wav` |
| `Audio/Ambient/Fire02.wav` | 22,050 Hz stereo 16-bit | 4.14 s | −4 / 0 | yes | `Em4.exe` `fire0%i.wav` |
| `Audio/Ambient/Fire03.wav` | 22,050 Hz stereo 16-bit | 4.80 s | −5 / 0 | yes | `Em4.exe` `fire0%i.wav` |
| `Audio/FX/misc/mission_flame.wav` | 44,100 Hz mono 16-bit | 5.18 s | −9 / 0 | no: fades out (−71 dB at the end) | mission 12 script, `PlaySample3D(..., true)` |
| `Audio/Ambient/24_mission_flame.wav` | same bytes as above | 5.18 s | | no | nothing |

- The three fire loops are the only stereo fire sounds; positional playback will
  need them mixed to mono (DirectSound 3D buffers are mono). **Likely** the original
  did the same.
- **Likely** (from the samples, not from any name): `Fire01` is a small, bright
  crackle (quieter by 5 to 6 dB, 36 % of its energy below 300 Hz, 3,200 zero
  crossings per second); `Fire02` and `Fire03` are large roaring fires (77 % and 76 %
  of their energy below 300 Hz). All three are steady (level varies by under 1 dB
  between 100 ms windows). No name tells sizes apart.
- `mission_flame.wav` is a one-shot whoosh (level varies 14 dB between windows)
  that mission 12 nevertheless loops: the original plays it with an audible gap.

### Explosions

| Path | Format | Length | Loop | Used by |
|---|---|---|---|---|
| `Audio/FX/destruction/Explosion01.wav` | 44,100 Hz mono 16-bit | 1.64 s | no | `Em4.exe` pattern; mission 11; KH call manager |
| `Audio/FX/destruction/Explosion02.wav` | 44,100 Hz mono 16-bit | 2.70 s | no | `Em4.exe` pattern; mission 11; KH `FOXUTILS` (house set on fire) |
| `Audio/FX/destruction/explosion03.wav` | 44,100 Hz mono 16-bit | 2.79 s | no | `Em4.exe`; mission 11 |
| `Audio/FX/destruction/explosion04.wav` | 44,100 Hz mono 16-bit | 2.91 s | no | `Em4.exe` |
| `Audio/FX/destruction/Explosion05.wav` | 44,100 Hz mono 16-bit | 6.14 s | no | `Em4.exe` (also named on its own) |
| `Audio/FX/destruction/Explosion06.wav` | 44,100 Hz mono 16-bit | 7.66 s | no | `Em4.exe` (also named on its own) |
| `Audio/FX/destruction/misc_explosion_small.wav` | = `Explosion01` (same bytes) | 1.64 s | no | mission 18 |
| `Audio/FX/destruction/misc_explosion_mid_var.wav` | = `explosion04` | 2.91 s | no | mission 18 |
| `Audio/FX/destruction/misc_explosion_great.wav` | = `Explosion05` | 6.14 s | no | missions 11, 18 |
| `Audio/FX/destruction/molotov01.wav` | 44,100 Hz mono 16-bit | 2.00 s | no | `Em4.exe` |
| `Audio/FX/destruction/bomb01.wav` | 22,050 Hz mono 16-bit | 11.30 s | no | nothing found |

- **Confirmed:** the mission names give a size scale: small = `Explosion01`,
  medium = `explosion04`, great = `Explosion05`. **Unknown:** which numbers the
  engine's `explosion0%i.wav` picks from.
- Mission 2 refers to `mod:Audio/FX/Explosion02.wav` (gas bottles), a path that does
  not exist: silent in the original (**likely**).

### Collapse, debris, glass

| Path | Format | Length | Loop | Used by |
|---|---|---|---|---|
| `Audio/FX/destruction/mission_building_before_breakdown.wav` | 44,100 Hz mono | 4.48 s | no | mission 20 (creaking before a house collapses, 3D) |
| `Audio/FX/destruction/mission_building_breakdown.wav` | 44,100 Hz mono | 9.53 s | no | missions 8, 19, 20 |
| `Audio/FX/destruction/mission_building_breakdown2.wav` | 44,100 Hz mono | 6.91 s | no | missions 10, 17, 20 |
| `Audio/FX/destruction/mission_tunnel_breakdown.wav` | 44,100 Hz stereo | 7.87 s | no | missions 10, 19 |
| `Audio/FX/destruction/mission_tunnel_ceiling.wav` | 44,100 Hz mono | 4.69 s | no | missions 10, 19, 20 (crumbling before a collapse) |
| `Audio/FX/destruction/mission_bridge_warning_01` – `03.wav` | 44,100 Hz mono | 6.76 / 6.12 / 9.58 s | no | missions 13, 14 |
| `Audio/FX/destruction/mission_bridge_breakdown.wav` | 44,100 Hz mono | 13.57 s | no | mission 13 |
| `Audio/FX/destruction/mission_elevator_crash.wav`, `_falling.wav` | 44,100 Hz mono | 5.19 s | no | mission 9 |
| `Audio/FX/destruction/mission_ice_breakdown.wav`, `_crash.wav` | 44,100 Hz mono | 6.00 s each | no | mission 17 |
| `Audio/FX/destruction/demolition01.wav` | 22,050 Hz mono | 4.66 s | no | nothing found |
| `Audio/FX/destruction/break01.wav` | 22,050 Hz mono | 3.52 s | no | mission 14 |
| `Audio/FX/destruction/doordown01.wav` | 22,050 Hz mono | 1.87 s | no | `Em4.exe` (door broken in) |
| `Audio/FX/destruction/Glasbreak01.wav` | 22,050 Hz mono | 1.00 s | no | mission 9 |
| `Audio/FX/destruction/traincrash01` – `03.wav` | 22,050 Hz mono | 5.19 / 7.79 / 5.35 s | no | `03`: missions 8, 11 |
| `Audio/FX/destruction/Carcrash01` – `04.wav` | 22,050 Hz mono | 1.47–2.14 s | no | nothing found |
| `Audio/FX/destruction/klonk02.wav`, `misc/klonk01.wav` | 22,050 Hz mono | 1.94 / 2.32 s | no | KH; mission 8 |
| `Audio/FX/misc/treefall01.wav`, `02.wav` | 22,050 Hz mono | 7.18 s | no | `Em4.exe` (tree falls); BFERF |

- **Confirmed:** collapse sounds are only played by mission scripts; the general
  engine has no house-collapse sound path (burnt houses do not collapse in free
  play, **likely**). Mission 13 also names `bridgecrack1` – `3.wav`, which exist
  nowhere.

### Hose, water cannon, extinguisher

| Path | Format | Length | Level | Loop | Used by |
|---|---|---|---|---|---|
| `Audio/FX/equipment/Hose01.wav` | 44,100 Hz mono | 3.54 s | −12 / 0 | yes | `Em4.exe`; KH (broken hydrant, looped) |
| `Audio/FX/misc/Hose01.wav` | 22,050 Hz mono | 2.20 s | −23 / −9 | yes | `Em4.exe` |
| `Audio/FX/equipment/hosecoupling.wav` | 44,100 Hz mono | 5.00 s | −19 / 0 | no | `Em4.exe`; BFERF and KH `attachfirehose` |
| `Audio/FX/Vehicles/extinguish01.wav` | 22,050 Hz mono | 2.20 s | −21 / −8 | yes | `Em4.exe` |
| `Audio/FX/Vehicles/extinguish02.wav` | 44,100 Hz mono | 6.48 s | −15 / −3 | yes | `Em4.exe` |
| `Audio/FX/Vehicles/extinguish03.wav` | 44,100 Hz mono | 2.97 s | −8 / 0 | yes | `Em4.exe` |
| `Audio/FX/equipment/fireextinguisher01.wav` | 22,050 Hz mono | 1.25 s | −16 / −1 | no (starts 20 dB low: a start burst) | `Em4.exe` |
| `Audio/FX/equipment/fireextinguisher02.wav` | 22,050 Hz mono | 3.76 s | −13 / −2 | yes | `Em4.exe` |
| `Audio/FX/misc/Watersplash01` – `03.wav` | 22,050 Hz mono | 3.50 / 3.50 / 2.07 s | | no | missions 8, 14; `Vehicles/Watersplash01.wav` (same bytes) in `Em4.exe` |
| `Audio/FX/misc/splashponton.wav` | 22,050 Hz mono | 2.00 s | | no | `Em4.exe` |

- **Likely:** `fireextinguisher01` is the start and `fireextinguisher02` the loop
  while a firefighter uses the extinguisher; `equipment/Hose01` and `misc/Hose01` are
  hand-held hose loops; `extinguish01` – `03` are the vehicle water cannons
  (the `Vehicles` folder; the commands `UseCannon`, `CannonExtinguish`, fire boat
  `ShipDropWater`). By spectrum `extinguish01` is a bright hiss (4 % below 300 Hz),
  `02` and `03` are heavier (60 % and 42 %). **Unknown:** which unit uses which, and
  whether the turntable ladder's water uses one of them.
- No powder, CO₂ or foam sounds exist: one extinguisher sound pair for all.

### Steam, gas, other

| Path | Format | Length | Loop | Used by |
|---|---|---|---|---|
| `Audio/FX/misc/mission_oil_fountain_loop.wav` (also `Ambient/23_...`, same bytes) | 44,100 Hz mono | 6.38 s | yes | mission 12, looped, volume follows the oil effect |
| `Audio/FX/misc/mission_tanker.wav` | 44,100 Hz mono | 8.40 s | yes | mission 18 (fuel pumping, looped at two pipes) |
| `Audio/FX/Vehicles/decontaminate.wav` | 44,100 Hz mono | 1.99 s | yes (seam 5× a normal step: a slight click) | `Em4.exe` |
| `Audio/FX/misc/electricity01.wav` | 22,050 Hz mono | 2.05 s | yes | `Em4.exe`; mission 8; BFERF; KH (electric shock while extinguishing) |

- No steam, hiss, sprinkler, gas-leak or fire-alarm sound exists in the base game.
- People cough with the `contamination` scream (`voices/<sex>/<n>/contamination01.wav`,
  `audioscreams.xml`); missions 2 and 19 play it for smoke and gas. No scream exists
  for burning.

## Mods

| Mod | Path | Format | Length | Loop | Kind | Used by |
|---|---|---|---|---|---|---|
| both | `Audio/FX/equipment/Hose01.wav` | 44,100 Hz mono | 3.54 s | yes | replaces base: same recording, BFERF −30 dB, KH −15 dB | engine; KH hydrant |
| both | `Audio/FX/misc/Hose01.wav` | 44,100 Hz mono | 3.54 s | yes | replaces base with the base `equipment/Hose01` recording, −32 dB | engine |
| both | `Audio/FX/Vehicles/extinguish01.wav`, `03.wav` | as base | 2.20 / 2.97 s | yes | replaces base: same recordings, BFERF −17/−15 dB, KH −20 dB | engine |
| BFERF | `Audio/FX/Vehicles/extinguish02.wav` | 44,100 Hz mono | 2.20 s | yes | replaces base with the base `extinguish01` recording at 44,100 Hz, −11 dB | engine |
| KH | `Audio/FX/Vehicles/extinguish02.wav` | as base | 6.48 s | yes | same recording, −20 dB | engine |
| both | `Audio/FX/equipment/fireextinguisher01.wav`, `02.wav` | as base | 1.25 / 3.76 s | `02` yes | same recordings, BFERF −35 dB, KH −20 dB | engine |
| both | `Audio/FX/equipment/hosecoupling.wav` | 44,100 Hz mono | 0.69 s | no | a different, short coupling click | `attachfirehose` scripts |
| both | `Audio/FX/car sounds/pumpe_start.wav` | 44,100 Hz mono | 4.36 s | no | new | `Waterswitch` (pump switched on, 3D) |
| both | `Audio/FX/car sounds/pumpe.wav` | 12,000 Hz mono | 0.64 s | yes | new | vehicle pump running, `PlaySample3D(..., true)` |
| both | `Audio/FX/car sounds/pressure.wav` | 8,000 Hz mono 8-bit | 1.99 s | no | new | vehicle action |
| KH | `Audio/FX/Pumpen/<vehicle>/pump_1` – `4.wav` (18 folders) | 48,000 Hz mono | 4.12 / 13.70 / 9.86 / 7.21 s | yes (`1`, `4` with a seam click) | new; all 18 folders hold the same 4 files, as does `equipment/pump_1` – `4` | `Wasserlogik`: pump load 1–4 from the water flow, looped at the vehicle |
| KH | `Audio/FX/equipment/Glasmaster_1` – `4.wav` | 48,000 Hz mono | 5.65–5.77 s | no | new (glass saw) | `FOXTHL` |
| both | `Audio/FX/Ambiente/BMA_01` – `05.wav` | 44,100 / 22,050 Hz mono | 0.99–8.04 s | looped by the script although `01`, `04` click and `02`, `05` fade | new: fire-alarm-system bells (*Brandmeldeanlage*) | random `BMA_0%u.wav`, `PlaySample3D(..., true)` at the alarm panel |
| KH | `Audio/FX/Ambiente/Heimrauchmelder1.wav`, `2.wav` | 22,050 / 44,100 Hz mono | 10.26 / 3.66 s | looped by the script | new: home smoke detector beeps | `FOXCallManager`, looped and `AttachSound` to the detector |
| both | `Audio/FX/Wegberg/Feuer.wav` (BFERF 44,100 Hz, 115 s; KH 11,025 Hz, 98.5 s); KH also `Fuchsburg/Tonfolgen/Feuer.wav` | mono | ~100 s | no | new: the town fire siren that calls volunteers to the station | station alarm scripts, 3D at the `sirene_1`/`_2` objects |
| KH | `Audio/FX/car sounds/Alarmstufe.wav` | 44,100 Hz mono | 2.55 s | no | new | alarm-level command |

- **Confirmed:** neither mod ships `Audio/Ambient/Fire0*.wav`, an explosion or a
  collapse sound. KH scripts play the base `Explosion01`/`Explosion02` in 3D.
- **Confirmed:** both mods' scripts name `mod:Audio/FX/misc/pump_on.wav`, which
  neither ships.
- KH also ships spoken German hints about fires (`voices/hints/HINT_M*_..._BURNING.wav`
  etc.): voice, not effects.

## Volume and range evidence

- `em4.cfg`: `soundMaxDistance` 6000 world units (about 120 m), `a_3dvolume` 1.0
  ([audio.md](audio.md)). No per-sound range exists in any data file
  (**confirmed**).
- Scripts change volume only with `Audio::SetVolume(id, 0..1)`; mission 12 ties the
  oil fountain's volume to the particle effect strength (1.0 down to 0 in 0.1 steps)
  (**confirmed**). This is the only data evidence of a sound following a fire's size.
- The original fire loops peak at 0 dBFS with an RMS of −4 to −10 dBFS: loud
  material, meant to be attenuated by distance (**likely**).

## Open questions (ask the maintainer)

- In the original, does every burning object crackle, or only some (the nearest,
  the largest)? Does a large burning house sound different from a burning bin?
- Which of `Fire01` – `03` plays when? Does the sound grow as a fire grows?
- Does an explosion in free play (car, gas bottle) pick a random `explosion0N.wav`?
- Which water sound does each unit make (firefighter hose, extinguisher, tanker
  cannon, turntable ladder, fire boat)?
