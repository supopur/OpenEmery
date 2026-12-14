# Fire

Fire is the first core system built behind the script API (D-025). This file is the
plan and the contract between the sessions that build it in parallel. Each session
fills in its part; facts about the original are marked **confirmed**, **likely** or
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
- **More advanced:** burning, heating and spread are more physical than the original
  (heat transfer by distance and wind, fuel, temperature, smoke), and fire looks far
  better. An advanced rule may change *how* a fire develops, never which states exist
  or what a script reads back at a transition (e.g. an object a script sets burning
  burns; `GetBurningStatus` reaches `OBS_FULLBURNED` when it burns out).
- **Two rule sets:** `legacy` reproduces the original's timing as measured, `advanced`
  is the default. The choice is a game setting the server owns.

## Inputs from the original data

- `Specs/materials.xml`: per material `combustion`, `maxtemp`, `burntime`, `chargetime`,
  `cooling`, `heatres`, `force`, `forceradius`, `explode`. Meaning of each:
  **unknown** until measured (see "Measurements").
- `.e4m` FireObject entities (58 in the base maps): a material name and particle effect
  references ([formats/e4m.md](formats/e4m.md)).
- Prototypes: fire children and `BurnStatus` per child ([formats/e4p.md](formats/e4p.md)).

## Who owns what

| Part | Owner | Files |
|---|---|---|
| Fire state and rules (heat, ignition, burning, spread, extinguishing, damage to people and vehicles, explosions, smoke) | fire simulation session | `src/sim` (new fire files; world integration), typed view of `materials.xml` in `src/codec/legacy` |
| How the original behaves, measured in the original game | research session | `docs/legacy/fire-behaviour.md`, a measurement mod under `tools/` |
| Fire, smoke, embers, heat haze, light from fire, burn marks | fire graphics session | `src/render`, `src/drivers`, shaders, `apps/oe-viewer` (new files) |
| Script bridge, then the fire functions of the legacy API | script session | `src/script`, the script/sim bridge |
| Extended script API (more control over fire and the core systems) | API design session | `docs/api/`, `api/openemery/` |

### Boundaries

- **Simulation → graphics.** Graphics defines its own GPU-free input in `src/render`
  (e.g. a list of fire emitters: position, size, intensity 0–1, smoke 0–1, material
  kind; plus per-instance burn amount 0–1 and explosion events). It is developed with
  a test mode in the viewer that sets fires by hand. After both merge, the viewer fills
  that input from the simulation snapshot. The simulation adds fire data to `Snapshot`.
- **Simulation → scripts.** The fire simulation exposes a query and command API in
  `oe/sim/fire.hpp` (state per object and per fire child; commands to ignite,
  extinguish with an agent and amount, set energy, stop burning). Script functions only
  call that API; state changes go through commands. The script session wires the fire
  functions after the fire simulation is merged, using the table above.
- **Measurements → simulation.** The `legacy` rule set takes its constants from the
  research session's measurements; until then the simulation keeps them as named,
  documented parameters.

## Measurements

Filled in by the research session: ignition, burn and burn-out times per material,
spread distances and times, extinguishing rates per unit and agent, energy values a
script reads back over time.
