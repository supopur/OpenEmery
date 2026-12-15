# Fire

Fire is the first core system built behind the script API (D-025). This file is the
plan and the contract between the three sessions that build it in parallel. Each
session fills in its part; facts about the original are marked **confirmed**, **likely** or
**unknown** as in the format docs.

## Goal

- **Compatible:** everything a script can observe behaves as in the original:
  `Burn`, `IsBurning`, `IsBurned`, `GetEnergy`/`SetEnergy`/`GetMaxEnergy`,
  `GetBurningStatus` (`OBS_NORMAL`, `OBS_HALFBURNED`, `OBS_FULLBURNED`), fire children
  (`GetFireChild`, `GetNumFireChilds`, `GetNumActiveFireChilds`, `HasFireChilds`),
  `StopBurning`, `IsBurningInside`/`IsBurningOutside`, `Explode`,
  `ExtinguishAllFires`, `GetNumBurningObjects`, `SetFireObjectBurning`,
  `PushActionExtinguish`, `PushActionCannonExtinguish`, `PushActionAirExtinguish`,
  `SetSmokeLevelDuration`, `ReceiveEnergy(EnergyType, ...)`, `PushIgnoreEnergy`/`PopIgnoreEnergy`.
  Usage counts per mod are in [legacy/script-api.md](legacy/script-api.md).
- **Realistic but balanced:** fire is modelled on real fire behaviour (materials,
  fuel, fire classes, smoke, extinguishing agents), close enough that the game can
  serve as a rough training tool, and balanced as a game: a fire must neither take
  over the whole map nor go out from one extinguisher in seconds. How a fire develops
  may differ from the original; which states exist and what a script reads back at a
  transition do not (an object a script sets burning burns; `GetBurningStatus` reaches
  `OBS_FULLBURNED` when it burns out).
- **The maintainer decides balance.** Real-world findings and proposed values go to
  the maintainer first; only approved values become the defaults.

## Inputs from the original data

- `Specs/materials.xml`: per material `combustion`, `maxtemp`, `burntime`, `chargetime`,
  `cooling`, `heatres`, `force`, `forceradius`, `explode`. Their exact meaning in the
  original is **unknown**; mods set them, so they must map onto our model.
- `.e4m` FireObject entities (58 in the base maps): a material name and particle effect
  references ([formats/e4m.md](formats/e4m.md)).
- Prototypes: fire children and `BurnStatus` per child ([formats/e4p.md](formats/e4p.md)).

## Who owns what (three parallel sessions)

| Session | Owns | Files |
|---|---|---|
| **Logic** | Fuel, burning, fire types, spread, damage to people, vehicles and buildings, smoke, extinguishing per agent; the legacy fire functions of the script API and new, more advanced fire functions | `src/sim` (fire files), `src/codec/legacy` (typed `materials.xml`), the fire part of `src/script` |
| **Graphics + sound** | Flames, smoke, embers, light from fire, heat haze, burn marks, explosions; fire sounds (crackle and roar by fire size, collapses, explosions, hoses and extinguishers) | `src/render`, `src/drivers`, shaders, `src/audio`, `apps/oe-viewer` (new files) |
| **Research** | How fire behaves in real life: materials, fire classes, smoke types, agents and rates; proposes balanced game values to the maintainer | `docs/fire-research.md` (docs only) |

### Boundaries

The graphics + sound side is built: input types in `oe/model/fire.hpp` (D-070), drawing
in `render::FireEffects`, sound in `audio::FireSounds`; see
[presentation.md](presentation.md#fire). What the original data says about fire looks
and sounds: [formats/emitters.md](formats/emitters.md),
[formats/fire-sounds.md](formats/fire-sounds.md), [formats/smu.md](formats/smu.md).

- **Logic → graphics and sound.** Graphics and sound define their own GPU- and
  device-free input (fire emitters: position, size, intensity 0–1, smoke 0–1, fire
  type; per-instance burn amount 0–1; explosion and collapse events), developed with a
  viewer test mode that sets fires by hand. Logic adds fire data to the simulation
  `Snapshot`. After both merge, the viewer translates one into the other.
- **Logic → scripts.** Script functions only call the fire API in `oe/sim/fire.hpp`;
  every state change is a command. Logic keeps a table here mapping each legacy
  function to that API.
- **Research → logic.** Logic keeps every rate, threshold and constant a named,
  documented parameter with a placeholder value. Research's values replace them once
  the maintainer approves them.

## Research results

Summary of [fire-research.md](fire-research.md), which has the sources, the model in full,
the per-category and per-agent tables and the open questions. Decisions by the maintainer
on 2026-12-14:

- Realistic but a bit forgiving; wildfires that get out of hand take 30–60 minutes.
- **Cars never explode on their own** (`explode` is ignored for vehicle materials; a
  script's `Explode()` still works).
- Extinguishing agents per fire class, with realistic consequences for the wrong agent
  (fireball, flare-up, electric shock) and a warning before such an order. Old mods without
  agent units: water works on everything, at half power outside class A, with no hazards,
  so scripted penalties (KH) are not doubled.
- Foam concentrate and water are native vehicle properties; European D, C and B hoses.
- Smoke is dangerous (masks needed, no air limit); weather is random per incident.
- Mods' `burntime`/`chargetime`/`combustion` count relative to the base game's value of
  the same material, clamped to 0.25×–4×.

Global parameters:

| Parameter | Value | Unit | Status |
|---|---|---|---|
| `fire_growth_time_scale` | 1.5 | × real speed (ignition, growth, spread) | approved |
| `fire_burnout_time_scale` | 3.0 | × real speed (fuel consumption) | approved |
| `fire_extinguish_time_scale` | 1.0 | × real speed (agent needed) | approved |
| `mod_timing_ratio_clamp` | 0.25–4 | × | approved |
| `radiated_fraction` | 0.3 | of heat release, point source `q = 0.3 Q / 4πr²` | proposed |
| `flame_contact_heat_flux` | 60 | kW/m² | proposed |
| `ignition_dose_half_life` | 60 | s, below the critical flux | proposed |
| `wetted_no_ignition_time` | 60 | s after water or foam reached a place | proposed |
| `critical_fraction` | 0.3 | below `0.3 × heat_release` of suppression power a fire only slows | proposed |
| `water_power_jet` / `_spray` | 0.9 / 1.6 | MW per L/s (2.6 × efficiency 0.35 / 0.6) | proposed |
| `agents_off_water_factor` | 0.5 | × class A power on other classes | approved |
| `reignite_residual_heat` | 0.3 | re-ignites at 20 % peak after 30 s without cooling | proposed |
| `person_heat_dose_threshold` | 1.5 | kW/m² | approved |
| `person_heat_burn_dose` | material `heatres`, default 290 | (kW/m²)^(4/3)·s | approved |
| `person_heat_flee_fraction` | 0.3 | of the burn dose | approved |
| `person_smoke_fed_per_min` | 0.22 × K × `smoke_toxicity` | FED/min, K in 1/m | approved |
| `person_smoke_cough_fed` / `_collapse_fed` | 0.3 / 1.0 | FED | approved |
| `smoke_extinction_per_soot` | 8.7 | m²/g (visibility = 3/K) | proposed |
| `bleve_time_100l` | 240 | s of flame impingement, real (÷ growth scale) | proposed |
| `bleve_fireball_diameter` / `_duration` | 5.8 / 0.45 × M^(1/3) | m / s, M in kg | proposed |

Calibration targets (game time; the logic tunes the per-category values in
fire-research.md until they come out):

| Scenario | Without intervention | With intervention | Status |
|---|---|---|---|
| Room fire, detached house | flashover ≈ 3 min, whole house ≈ 10 min, roof collapse 5–10 min later, burned out ≈ 20 min; neighbours ≥ 6 m away do not catch | one C line before flashover ≈ 1 min; after it 2–3 lines, 10–15 min | approved |
| Car | cabin ≈ 4 min, burned out ≈ 12 min, neighbour car 6–13 min, no explosion | extinguisher only in the first ≈ 2 min; one C line ≈ 5 min with cooling | approved |
| Forest edge | front 1.5–7 m/min by weather; 200 m wood 30–120 min | ≈ 20 m of front per line; 4–8 lines or 30–60 min | approved in outline |
| Fuel spill, 20 m² petrol | full size in seconds, out in 20 s–1 min unless fed | foam C line ≈ 1 min; water jet spreads it | proposed |
| Terraced row | next house after 7–13 min | spray on neighbours stops spread | proposed |
| Gas cylinder in a fire | BLEVE after ≈ 3 min | ≈ 100 L/min of spray stops it | proposed |
