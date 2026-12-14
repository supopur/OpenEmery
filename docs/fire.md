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

Filled in from `docs/fire-research.md` once the maintainer approves values.
