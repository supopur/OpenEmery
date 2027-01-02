# Fire

Fire is the first core system built behind the script API (D-025). This file documents the
physical fire model (D-033, D-060–D-065), the legacy script bridge, calibration results,
every named parameter, and open questions. Facts about the original game
data are marked **confirmed**, **likely** or **unknown** as in the format docs.

In `src/sim/src`, `fire_setup.cpp` builds materials and fire points,
`fire_spread.cpp` maintains the spatial grid and computes spread, and
`fire.cpp` advances combustion, suppression and damage. `fire_queries.cpp`
reads fire state and writes the fire data for snapshots.

## Fire Simulation setting

**Settings → Game → Fire Simulation** selects **Original** (default) or **Realistic**
for the next game. The host chooses for everyone. Joining a server leaves the local
preference intact. The viewer accepts `--realistic-fire`. Standalone simulation tools
and experiments still use the physical model by default.

Both modes start [fires placed on map objects](formats/e4m.md)
before mission scripts run. The codec resolves each marked fire child by prototype ID.
The simulation disables or ignites the selected child on that instance only.
Disabled children ignore ignition and spread until reactivated. Missing children
are skipped. Mission 2 therefore starts with three burning objects and one burning house
when the script first checks the tyre yard. In Freeplay, a saved ignition on a hidden
incident prop waits for its first reveal. Hiding and showing it again does not restart
an extinguished fire. Visible map fires and campaign starts are unchanged.

### Changing a material at runtime

`FireObject::SetMaterial` sends `cmd::SetFireMaterial` for a single
fire ID. A missing name falls back to `Standard`. If the mounted
catalogue lacks that entry too, OE uses its default material. Changing
the material and stopping or starting a fire are separate operations.

OE derives the new category from the material and location, retains
explicit fire class overrides, and updates the fuel load at the remaining
fraction. For a burning point it keeps the temperature within the new
material's range. These state conversion choices are approximations.

### Original

The server uses the mounted material values directly for map fires, fire children and
objects with material timings. Base game and mod overrides follow the same path.
The spatial index, tick scheduler, commands, damage stages and snapshots are shared
with Realistic. The following material behaviour is confirmed for individual fire points.

- Forced ignition starts small at zero temperature. Setting the temperature alone
  does not force ignition. A cold point loses `cooling` units per second toward zero.
  Explicit Stop sets the point to −3000. Negative temperatures recover by 10 per second.
- Positive incoming heat loses the material's `heatres` per second. Above
  `combustion`, excess heat becomes the initial burning temperature.
- While burning, the temperature grows by `maxtemp / chargetime` per second up to
  `maxtemp`. Fuel use per second is the current fraction of maximum temperature
  divided by `burntime`. For TreeLarge at 100, a 50 ms step gives 100.2917 and
  consumes about 0.000053 of the initial fuel.
- A TreeLarge point switches to its large effect at 315 of 350. OpenEmery applies
  that 90% threshold to all materials. `FireObject::Large` selects the large effect
  without changing the temperature.

Spread and firefighting are approximations. The server applies squared heat falloff
over the source's outer range, using the distance to the receiving point's inner radius.
For people outside direct flame contact, Original applies that same range factor
to radiant flux before accumulating thermal dose. Smoke still travels separately.
This avoids injuries from distant, small fire points in the DDR tutorial.
Script actions use their energy
values through the common flow interface (base hand line 20, extinguisher 12.5,
cannon 25). A directed stream on an object without declared fire classes focuses
on the nearest burning point, then the next as each goes out. In this approximation
the full 20-unit hand line also arrests temperature growth at the point it hits.
Weaker flow reduces growth proportionally. Without this, a material gaining 25
units per second could never cool under even a 25-unit cannon. Additional hoses
still cool faster, and unattended points keep heating and spreading.
Heat from neighbours only warms unlit points. Suppression must take a
burning point below zero to extinguish it. This resets its temperature to −30000,
so a neighbouring fire needs to heat it up again. Distribution
among multiple targets and simultaneous heating and suppression remain unverified.
The [911 checks](#fire-checks-in-911) confirm the strict cutoff. Aircraft share the existing area delivery model.

People, one-second placeholder body materials such as Car, and points missing usable
timings keep the physical behaviour. A vehicle body with a one-second burn time stays
on the physical model even with a longer charge time. Montana's three-second charge
otherwise consumes all the fuel in about 2.45 seconds. Both material-timed and physical
vehicle fires deduct energy in proportion to the fuel used across all points,
respecting script damage checks and periods of ignored energy.
Explicit OpenEmery fire classes retain agent
effectiveness and hazard rules. Smoke exposure, health and vehicle energy remain shared.
See [presentation](presentation.md#fire) for the corresponding effects.

For an unlit one-second vehicle body in Original mode, positive material heat
resistance reduces incoming flux above the ignition threshold. **Inferred:**
the fraction removed from that excess is `heatres / (heat + heatres)` times
`1 - 1 / max(1, mod_ratio_max)`, with heat the source temperature after distance
falloff. This bounds protection without granting immunity. It does not change
child fire points, explicit ignition, the burn duration or Realistic mode.

### Realistic

The SI calibration and physical growth, spread and suppression parameters below
describe Realistic. It keeps the procedural particle effects and opening placement.

## Changing a material from a script

`FireObject::SetMaterial(name)` targets one fire on its owner. The server resolves
the name in the active material table. A missing name, a missing fire or a mismatched
owner leaves the fire alone. Changing the material keeps the fire ID, relative fuel,
relative intensity and any explicit fire class. A burnt-out fire stays burnt out.
For people, accumulated heat exposure keeps its fraction of the burn threshold.
Changing a material is not a request to stop burning: use `StopBurning` for that.

## Scripted incident placement

`SetPosition` relocates the object's fire points immediately, including children of
previously static scenery. It clears incoming heat and smoke cached at the old location.
Hidden or unplaced props do not exchange radiant heat or smoke through the spread grid.
This protects incident props staged together before a script moves them onto the map.
The cause of every distant ignition in the older Hradecko multiplayer map remains unverified.

## Fire checks in 911

These [isolated 911 checks](legacy/behaviour.md#911-compatibility-measurements)
separate direct assignments from later damage, ignition and cleanup.

- **Vehicle energy.** Starting with maximum 100, assign −1, 0, 0.5, 1 or 125
  to both intact and destroyed vehicles. All ten stored the input unchanged.
  The maximum stayed 100. An intact vehicle stayed intact and a destroyed
  vehicle stayed destroyed. `GetNumActiveFireChilds` returned one for intact
  vehicles and zero for destroyed ones regardless of the child list.
- **Fire points.** With the same five values and both enabled states, each
  assignment preserved the input. `IsBurned` was true at −1 and 0 only.
  An ordinary object with two cold points, one always enabled and the other
  toggled, reported one or two active children according to enablement alone.
  Even an enabled point with zero energy counted.
- **Cooling.** Starting at temperature 10, adding −9 or −10 left the point
  burning without an extinguish request. Adding −11 requested permission
  to extinguish. Acceptance stopped burning and reset temperature to −30000.
  Refusal left the point burning at zero. These six cases stop at the
  cooling decision before further temperature changes.
- **Spread.** For a supplied eligible receiver, subtract its inner radius
  from centre distance. The fraction of full heat is the square of one
  minus that gap divided by the source outer range, clamping the fraction
  to 0–1 **before** squaring. For example, with outer range 100, receiver
  radius 10 and vertical separation 60, a full dose of 25 gave 6.25.
  The 400 cases covered two source radii, two receiver radii, five heights,
  all four indoor flag pairs and five ownership arrangements. Two unrelated
  outdoor owners exchanged heat only when neither point was marked indoor.
  Different enclosing owners blocked transfer. Candidate collection was
  supplied separately, so these checks do not determine visibility.
  OpenEmery blocks this heat between distinct ordinary owners if either
  point is indoors. Points of one owner can still exchange heat. Shared
  enclosing structures are not yet tracked for separate props.
- **Scheduling.** Six populations from 0 to 43 points and strides 1, 2, 3,
  5, 7 and 13 showed staggered updates. With stride 3 and the counter reset,
  the first three steps visit indices 1, 4, … then 2, 5, … then 0, 3, ….
  Removing a point moves the last point into the gap, which can change its
  next update time. The stride in a particular play session remains open.
  Original-mode spread starts at slice one and wraps to zero. OpenEmery
  still selects its own stride and buffers heat over a whole spread cycle.

## Goal

- **Compatible:** everything a script can observe behaves as in the original:
  `Burn`, `IsBurning`, `IsBurned`, `GetEnergy`/`SetEnergy`/`GetMaxEnergy`,
  `GetBurningStatus` (`OBS_NORMAL`, `OBS_HALFBURNED`, `OBS_FULLBURNED`), fire children
  (`GetFireChild`, `GetNumFireChilds`, `GetNumActiveFireChilds`, `HasFireChilds`),
  `StopBurning`, `IsBurningInside`/`IsBurningOutside`, `Explode`,
  `ExtinguishAllFires`, `GetNumBurningObjects`, `SetFireObjectBurning`,
  `PushActionExtinguish`, `PushActionCannonExtinguish`, `PushActionAirExtinguish`,
  `SetSmokeLevelDuration`, `ReceiveEnergy(EnergyType, ...)`, `PushIgnoreEnergy`/`PopIgnoreEnergy`,
  and `OpenHouse::GetInhouseFires`.
- **Physical but balanced:** fires run in real SI quantities — heat release rate `Q` (MW),
  fuel load (MJ), radiant heat flux (`kW/m²`), smoke optical extinction (`1/m`) and toxicity,
  SFPE thermal dose, ISO 13571 Fractional Effective Dose (FED), and per-class extinguishing
  power (`MW/(L/s)`) — compressed to game-friendly pacing via `fire_growth_time_scale` (`1.5×`)
  and `fire_burnout_time_scale` (`3×`).
- **Realistic but a game:** close enough to real fire that the game can serve as a rough
  training tool, balanced so that a fire neither takes over the whole map nor goes out from one
  extinguisher in seconds. How a fire develops may differ from the original; which states exist
  and what a script reads back at a transition do not.
- **Only approved values become defaults:** research proposes, the maintainers approve
  ([Research results](#research-results), [fire-research.md](fire-research.md)).
- **Balance control:** every constant, category property and agent multiplier lives in
  `oe::sim::FireParams`, loadable via `Specs` overrides / `OEFire::SetFireParam` / `--param`.

## Inputs from the original data

- `Specs/materials.xml` (`src/codec/src/legacy/fire.cpp`): per material `combustion`, `maxtemp`,
  `burntime`, `chargetime`, `cooling`, `heatres`, `force`, `forceradius`, `explode`
  (**confirmed**), plus optional OpenEmery `fireclass` attribute (`solid`/`A`, `liquid`/`B`,
  `gas`/`C`, `metal`/`D`, `electrical`/`E`, `cooking_oil`/`grease`/`F`).
- `.e4m` FireObject entities (`58` across base maps, [formats/e4m.md](formats/e4m.md)): map-placed
  burning/burnable objects with `position`, `inner_radius`, `outer_radius`, material name
  (**confirmed**), and optional OpenEmery `fireclass` property.
- Prototypes ([formats/e4p.md](formats/e4p.md)): `Material` on the prototype (vehicles, persons,
  small objects), `SmokeLevelDuration` on vehicles, `<FireChild>` children (`Pos`,
  `InnerRadius`, `OuterRadius`, `Material`, `Inhouse`, `Unlink`) (**confirmed**), and
  optional OpenEmery `FireClass` on prototype or `FireChild`.

When a script uses `ChangePrototype` to change a person's kit or swap a vehicle body,
an existing body fire point follows a different resolved material. The point keeps
its identity, relative fuel and intensity. A fire class set by a script stays.
A class that only came from the previous prototype follows the new prototype, or
the new material when the prototype names none. A person's heat dose
keeps the same fraction of the burn threshold, so changing gear cannot count old
damage a second time. Smoke exposure is unchanged. The change does
not reset health or energy, rebuild fire children or add/remove vehicle fire points.
Unknown prototypes, empty materials or unresolved names leave the point alone.
A model-only change does not change protection.
The person's separate `Resistance` entry for fire is not the material's `heatres`;
how the original combines them for ambient heat remains unverified.

The host's **Extinguish All Fires** and the script command `ExtinguishAllFires`
put fires out and clear their lingering plumes, pending heat and smoke spread.
Ordinary firefighting still leaves smoke to dissipate. Independent vehicle smoke
and authored particles such as chimneys are not fires.

## Session ownership and boundaries

| Session | Owns | Files |
|---|---|---|
| **Logic** | Physical combustion, spread, smoke, damage, agents, script bridge, `OEFire` API | `src/model` (`fire_data.*`), `src/codec/legacy` (`fire.*`), `src/sim` (`fire*`, `commands*`, `simulation*`), `src/script`, `api/openemery/fire.json` |
| **Graphics + sound** | Flames, smoke, embers, light from fire, heat haze, burn marks, explosions, fire/hose audio | `src/render`, `src/drivers`, shaders, `src/audio`, viewer visual/audio consumers |
| **Research** | Real-world fire behaviour; balance values proposed to and approved by the maintainers | `docs/fire-research.md` |

- **Logic → graphics and sound (`oe::sim::Snapshot`):**
  `fire_emitters` (`FireEmitter`: `fire`, `object`, `position`, `size`, `intensity`, `smoke`,
  `heat_release` MW, `fire_class`, `category`, `inside`, `effect_index`, `large`), `burn_amounts` (`BurnAmount`: `object`,
  `amount`, `status`), `ignition_progress` (`IgnitionProgress`: `fire`, `object`, `position`,
  `dose`), and events (`Ignited`, `Extinguished`, `BurntOut`, `BurnStatusChanged`, `Exploded`,
  `Collapsed`, `Flashover`, `FlaredUp`, `AirDrop`, `Destroyed`, `Endangered{cause}`, `Injured{cause}`).

The graphics + sound side is built: input types in `oe/model/fire.hpp` (D-070), drawing
in `render::FireEffects`, sound in `audio::FireSounds`; see
[presentation.md](presentation.md#fire). What the original data says about fire looks
and sounds: [formats/emitters.md](formats/emitters.md),
[formats/fire-sounds.md](formats/fire-sounds.md), [formats/smu.md](formats/smu.md).

## Research results

Summary of [fire-research.md](fire-research.md), which has the sources, the model in full,
the per-category and per-agent tables and the open questions. Project decisions
of 2026-12-14:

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

## Physical Fire Model

### Material mapping & mod scaling (`FireCategory`)

`oe::model::classify_material_category(material_name, inside)` maps all surveyed `Specs/materials.xml`
names (`151` base, `152` BFERF, `154` KH) onto 18 physical categories (`FireCategory`, backed by
6 `FireClass` classes: `Solid`, `Liquid`, `Gas`, `Metal`, `Electrical`, `CookingOil`).
Specific material hazards (`Person`, `Explosion`, `Fryer`, `Metal`, `Room`, `Electrical`, `Gas`,
`Petrol`, `Oil`) take precedence over `inside` so indoor kitchen or electrical panels keep their
true class; generic or `House*` materials with `Inhouse=1` map to `Room` (`Oilrig*` names classify as
`Building` before `"oil"`).

To preserve mod tuning without inheriting placeholder ratios (`Car` `burntime=1` in base game,
BFERF `Car` `chargetime=100` vs base `1`), `FireSystem` loads both active `Specs/materials.xml`
and base `base:Specs/materials.xml`. Each material gets relative multipliers (`burn_ratio`,
`growth_ratio`, `ignition_ratio`, `cooling_ratio`) equal to `mod_attr / base_attr` (or `base_median`
of that category for mod-invented material names), clamped to `[mod_ratio_min, mod_ratio_max]`
(`[0.25, 4.0]`). Materials with `combustion >= fireproof_combustion` (`1,000,000`) or `>= 999,999`
with `heatres >= 99,999` (`Train`) never ignite from heat. An explicit `Burn()`
(zero heat in `cmd::Ignite`) does not light them either, with two exceptions: a material
above the threshold that is authored as a fire (no heat resistance, not explosive, burn
time and temperature above 1). In the base game that is only `heapm01`, the wood pile
mission 1 ignites when the falling debris strikes a burning barrel (**likely** the reason
for its values). The second applies only to a fire child of a house or open house:
a mod can extend a burnable base building material's burn time while raising
combustion above the spread cutoff. Both materials must be non-explosive fires
with burn time and temperature above 1; the override must have positive growth
time and resistance below the fireproof threshold. Other scenery sharing that
positive-resistance material stays protected. Disabled and burnt-out fire points stay off.

### Fuel by size

A standing object's fuel is its category's load × the material's `burntime` ratio × a size factor:
(the model's bounding radius / the typical one)^1.5, within 0.5–4. Typical radii (the median of KH's
freeplay map): tree 300, bush 140, standard and plastic 100, room and building 600. Vehicles, spills and
people are not scaled. Trees (2.5 GJ) and bushes (0.6 GJ) hold more than real ones: with real loads at
`fire_burnout_time_scale` 3 a tree was out within a minute.

`oe-viewer` swaps in a prototype's `HalfBurnedModelName` and `FullBurnedModelName` models when the burn
status reaches HalfBurned and FullBurned (`MapStream::show_burnt`). It requests both when damage
first appears. Full damage uses the half model if only that one exists. On parts still using their
original mesh, the viewer multiplies the surface by `Textures/fullburned01.dds` at half or full
strength. The texture choice, mesh UVs and half strength are approximations. This layer follows
the object even after flames stop or a client joins late. Local soot and window flames are separate.
Child visibility and legacy light switches also respect the current damage mask. A script resetting
the status to normal restores the original geometry and removes the damage layer.

### Growth, radiation spread, smoke & burnout

- **t² growth (`Q` in MW):** Starts at `start_q_fraction * peak` (`1%`). Grows as
  `dQ/dt = 2 * sqrt(Q * peak) / T_game` where `T_game = time_to_peak * growth_ratio / fire_growth_time_scale`.
  Indoor fires emit `event::Flashover` once when reaching peak heat release.
- **Burnout & decay:** Fuel decreases by `Q * fire_burnout_time_scale * dt`. Below
  `decay_fuel_fraction` (`30%`) `Q` caps at `peak * (fuel / (0.3 * start_fuel))`; at
  `burnt_out_fuel_fraction` (`2%`) the individual fire finishes cleanly (`BurntOut`) and counts
  as empty. For object damage, average the fraction of fuel left at each point with equal weights.
  Below 50% remaining the object becomes `OBS_HALFBURNED`. At or below 0.5% it becomes
  `OBS_FULLBURNED`, emitting `Collapsed` on collapsible houses. Sudden exhaustion passes through half damage
  for one tick. Destruction forces full damage. Vehicles lose energy proportional to fuel burnt,
  smoke below `vehicle_smoke_below` (`50%`), and reach `Destroyed` without auto-exploding. Scripted and damage-induced smoke
  keep the vehicle's own fire point in the emitter list even at zero heat. The viewer shows
  smoke alone in that state, without cabin flames or burn marks. Clearing the smoke flag
  releases the point once its ordinary heat and combustion products have dissipated.
- **Radiation & spread:** Every `spread_interval` (`0.25 s`), spatial hash cells (`grid_cell = 2048`)
  accumulate flux `q = radiated_fraction * Q_kW / (4 * pi * r²)` with `r = max(inner_m, d_eff_m)`,
  direct flame contact `60 * (Q / peak)` when flames touch (`d <= inner_s` externally or
  `inner_s + inner_t` within the same object), `wall_factor = 0.35` across walls, and wind
  `max(wind_min_factor, 1 + wind_spread * wind_kmh * cos(theta))` (`SetWind` speed is in `m/s`,
  converted via `* 3.6`). Above `critical_flux`, `ignition_dose` accumulates `(q - q_crit) *
  fire_growth_time_scale * dt`; below `critical_flux`, it decays with half-life `60 / cooling_ratio` s.
- **Rain (D-120, [graphics-plan.md](graphics-plan.md)):** rain slows fires **outdoors only** (project decision,
  2026-12-17). Outdoors is every fire that is not `inside` and not a person's: vehicles, trees, other
  things in the open and a building's exterior child, its roof and walls (a burning building's roof
  counts as outdoor). A building's room fires (`inside`) and fires on persons are not slowed.
  Lightning does nothing in the sim. For a fire at `p` the wetness is
  `w = direct + (1 - direct) * ground(p)` with `direct = rain_direct_share * rain` (things in the
  open are wet by the rain at once) and `ground(p)` the weather's wetness grid under the point
  ([sim.md](sim.md) "Weather"; it builds over minutes and dries slowly, so a fire in a wet street
  after the rain is still slowed). Then, per spread pass, the flux an outdoor *target* receives is
  multiplied by `1 - rain_spread_slow * w` (less ignition dose, so less spread), and per tick an
  outdoor burning fire's t² growth by `1 - rain_growth_slow * w`. Defaults `0.7`, `0.6`, `0.8`: in a
  downpour on wet ground a fire grows at 40 % of its dry speed and the flux it gives a neighbour
  drops by 70 %. These are **balance values, not measurements**
  ([fire-research.md](fire-research.md) "Rain"); calibrate with `oe-sim fire-line --rain 1`.
  Nothing else in the sim changes with weather. A dry day costs nothing: the code is skipped
  while no rain falls and no cell is wet.
- **Persons (SFPE heat dose & ISO 13571 FED):** External flux `> 1.5 kW/m²` (or burning clothes
  at `60 kW/m²`) accumulates `(q - 1.5)^(4/3) * dt` against `max(290, heatres)` (`Endangered` at 30%,
  `Injured{Heat}` at 100%). Smoke rate `soot_g_s = soot_yield * Q_kW / 20`, diluted outdoors/indoors
  to `K * tox`, accumulates `0.22 * K * tox * dt / 60` (`Endangered{Smoke}` at 0.3 FED, `Injured{Smoke}`
  at 1.0 FED). Firefighters with `heatres >= mask_heatres` (`800`) take 0 smoke FED. `PushIgnoreEnergy`
  blocks damage.
- **Personal fire resistance (inferred, Original mode only):** Keep the calibrated burn dose
  `B = max(person_heat_burn_dose, heatres)` (D-033). Gear can raise both the material
  rating and the person's `INJUREREASON_FIRE` resistance `R`. When `R > B`, use the
  geometric mean of the two thresholds for ambient heat: multiply only the new ambient
  dose by `sqrt(B / R)` before the damage hook. This keeps the material as a floor and
  avoids making upgraded and ordinary gear identical when both share a higher `R`. Thus a
  script changing resistance affects the next exposure without rescaling past injury.
  The dose from burning clothes or a fireball alone stays intact, even during simultaneous
  exposure. Smoke, explicit `ReceiveEnergy` and per-hit damage keep their own rules.
  The original conversion is **unknown**. In particular, smaller script values such as
  [150 and 250](legacy/scripts-bferf.md) do not change the default 290 threshold here.

### Extinguishing agents, overhaul and hazards (D-065)

- **Opt-in alongside old mods (declared vs. inferred class):** Name inference (`FireCategory` ->
  `FireClass`) drives heat release, growth, smoke soot/toxicity and visuals, **never** agent
  failure or wrong-agent hazards. Agent rules consult only a fire's *declared* class (precedence:
  `FireChild` / map `FireObject` `FireClass` -> `Prototype` `FireClass` -> `Specs/materials.xml`
  `fireclass`, or `OEFire::SetFireClass` / `cmd::SetFireValue{FireValue::Class}` at run time).
  Any fire without a declared class counts as Class A (`Solid`) for suppression and hazards so
  unmodified legacy mods using water hoses, cannons and air drops work unchanged.
- **On/off toggle (`agents_enabled`, default `1`):**
  - `0` (**Off**): every agent acts as water does on Class A (`WaterJet` at jet flow power, all
    other agents at spray power, all cooling), with all wrong-agent hazards disabled.
  - `1` (**On**): agent effectiveness matrix (`WaterJet`, `WaterSpray`, `FoamA`, `FoamB`, `CO2`,
    `Powder`, `PowderD`, `WetChemical`; placeholder values pending research sign-off) applies
    where content opts in with a declared fire class (or uses a non-water agent such as CO2
    indoors). Suppression power `S` slows growth when `S <= 0.3 * Q` and knocks flames down when
    `S > 0.3 * Q`. Cooling agents remove `residual_heat`; non-cooling knocks down flames only,
    leaving hot embers (`is_smouldering`) that re-ignite after `reignite_delay = 30 s` if
    `residual_heat > 0.3`. `FoamB` builds a persistent Class B blanket.
- **Wrong agents fail or make it worse (`agents_enabled = 1` on declared class):** `WaterJet` and
  `WaterSpray` have **`0` suppression power** on declared `Electrical`, `CookingOil`, `Gas` and
  `Metal` fires (`WaterJet` is also `0` on `Liquid`; `WaterSpray` is `0` on `Petrol`). Hazards:
  water/foam on `CookingOil` triggers a boil-over fireball (`4 m`, `2 s`, `100 kW/m²`); water/foam
  on `Metal` surges `Q` and causes periodic small hydrogen blasts (`500` force every `5 s`);
  `WaterJet` on `Liquid` grows spill area/peak (`+20%/10 s`); water on live `Electrical` shocks
  operators within `10 m` (jet) / `5 m` (spray) and energized arcs re-ignite until `CutPower`;
  `CO2` indoors suffocates unmasked operators (`0.04 FED/kg`); extinguishing a live `Gas` flame
  without closing the valve detonates an unburnt gas cloud after `20 s` (`CloseGasValve` burns it
  out over `5 s`); flame impingement on an exploding `Gas` container progresses toward BLEVE
  (`160 s` game time) unless cooled at `>= 1.667 L/s`.

## Legacy & `OEFire` script bridge

`LegacyScriptHost::set_simulation(sim::Simulation*)` binds a `Simulation` to CINT (`oe_script`
privately links `oe::sim`). Engine handles live on C++ types invisible to scripts:
`Actor::{oe_id_, oe_kind_}` (`1 = ObjectId`, `2 = FireId`) and `*List::{oe_list_id_, oe_list_gen_}`
indexing a fixed 4,096-slot host ring buffer so copied lists share handles and stale handles read
empty. Every mutation dispatches an `oe::sim::Command`.

**Water bomber (LF).** The base LF prototype has an empty command list (**confirmed**).
Both HUD send buttons request a point. The server checks the target before charging
the deployment cost. The LF enters at flight height, flies to the point, releases one
area drop with the configured agent and volume, then returns through the air exit.
In fleet play the aircraft is available with a full load when it leaves the map.
No extra refill delay is assumed. The dispatch check in
`tests/script/test_emergency_dispatch.cpp` uses the airport map and a client order.
The separate accelerated campaign scenarios still skip journeys between drops.

| Script API (`src/script/src/api/`) | Engine backing (`FireSystem` / `Simulation`) |
|---|---|
| `Actor`, `ActorList`, `GameObjectList`, `FireObjectList`, `Game::GetActors`/`GetGameObjects` | World slots & `map_fires()`, CI name/prefix matching, 4,096-slot ring handles |
| `GameObject::Burn`/`StopBurning`/`IsBurning*`/`GetBurningStatus` | `cmd::Ignite`, `cmd::StopBurning`, `burn_status()` |
| `GameObject::GetFireChild`/`SetFireObjectBurning`/`IsFireObjectBurning`/`HasFireChilds`/`GetNumFireChilds`/`GetNumActiveFireChilds` | `fire_child()`, `num_fire_children()`, `num_active_fire_children()` |
| `GameObject::Explode()`, `Explode(float)` | `cmd::Explode` |
| `Vehicle::CheckExtinguishDistance` | Compares horizontal distance with `cannon_range`. Extinguishing approach points use 70% of the caller’s range as the stand-off gap. |
| `GameObject::PushActionExtinguish` | `cmd::ExtinguishAction` uses `Cannon` for vehicles and `Hand` for people (`energy * legacy_flow_per_energy` L/s). Scripts see `EActionExtinguish` for both, as the game's and AUBMP's scripts expect; only `PushActionCannonExtinguish` reports `EActionCannonExtinguish` |
| `GameObject::PushActionCannonExtinguish` | `cmd::ExtinguishAction{Cannon}`; accepts both SDK `0.25` and observed `25.0` scripts (`<= 1 ? v/0.25 : v/25` * `legacy_cannon_flow` `33.33 L/s`) |
| `GameObject::PushActionAirExtinguish` | `cmd::ExtinguishAction{Air}` (`air_drop_litres`) |
| `GameObject::PushActionCool` | `cmd::CoolAction` (`cannon_agent` and energy 25 for a vehicle, otherwise `hand_agent` and energy 12.5 with an extinguisher or 20 with a hose, × `legacy_flow_per_energy` L/s): `FireSystem::cool()` wets the target's places that do not burn (no ignition dose for `wetted_no_ignition_time`, gathered dose × e^(−litres / `cool_litres`)) and puts out the burning ones like `Extinguish`. Runs until another order. |
| Hoses and equipment (`GetEquipment`, `GetFirehoseID`, `IsHydrant`, …; [sim.md](sim.md#equipment-and-hoses)) | A person holding a hose that is not connected to a hydrant or a vehicle connector delivers no water: `ExtinguishAction` and `CoolAction` fail. Extinguishers, vehicles and `OEFire` calls are not limited. |
| `FireObject` (`Burn`, `Stop`, `Large`, `SetTemperature`, `GetMaxMaterialTemperature`, `IsBurning`, `IsBurned`, `SetActive`, `Restart`, `GetEnergy`/`SetEnergy`) | Per-fire `cmd::Ignite`, `cmd::StopBurning`, `cmd::SetFireValue{Temperature/Large/Active/Fuel}` |
| `Vehicle` (`Energy`, `MaxEnergy`, `Smoking`, `SmokeLevelDuration`, `GetFireObject`, `IsDestroyed`, `Damage`) | `cmd::SetFireValue` separates energy assignment, damage and destruction. Zero assignment leaves the vehicle intact and energy may exceed its maximum. The HUD clamps the displayed share. |
| `Person` (`ReceiveEnergy`, `PushIgnoreEnergy`/`PopIgnoreEnergy`, `GetLife`/`SetLife`, `IsInjured`) | `cmd::ReceivePersonEnergy`, `FireValue::IgnoreEnergy`, `FireValue::Life` |
| `OpenHouse::GetInhouseFires(FireObjectList&)` | Filters `inside` child `FireId`s into `FireObjectList` |
| `Game::ExtinguishAllFires()` | `cmd::ExtinguishAll` |
| `OEFire` (`api/openemery/fire.json`: `SetFireParam`, `GetFireParam`, `GetHeatRelease`, `GetIgnitionDose`, `PushActionExtinguishWith`, `CutPower`, `CloseGasValve`, `SetFireClass`, `GetFireClass`) | `cmd::SetFireParam`, `heat_release()`, `ignition_dose()`, `cmd::ExtinguishAction` with `OEFire::Agent`, `FireValue::Live = 0`, `FireValue::Class` |

`GetNumActiveFireChilds` counts enabled children even when cold or exhausted.
For vehicles it returns one while intact and zero when destroyed. Montana checks
this count for both Cool and Extinguish. Scripts can read back energy outside
the normal range. The displayed fraction remains bounded.

**Inferred from scripts.** Montana's Vehicle Fire incident calls `SetSmoking(true)`,
sets `SmokeLevelDuration` to 40 seconds and requests towing immediately. The mission adds
the fire objective in `OnStartBurning`. OpenEmery advances explicit vehicle smoke with a
positive duration to ordinary ignition after that many simulation seconds. Repeating
`SetSmoking(true)` leaves the countdown running. Zero duration leaves smoke under
script control. Smoke from damage alone starts no countdown.

`SetSmoking(false)` cancels the warning. As a gameplay choice, delivering
`cool_litres` of cooling agent (default 20 L) during the warning also cancels it.
The original cooling threshold is unknown.

## Balancing, calibration & benchmarks (`Release`, reference laptop)

- **Detached open house** (`oe-sim fire-line --prototype "mod:Prototypes/OpenHouses/one_family_house_i_01/one_family_house_i_01_floor.e4p"` on base game, `burn_ignites_all=0`):
  - Unfought: room 1 flashover `180 s`, spreads across exterior wall (`whole`) `225 s`, peaks `41.56 MW`,
    half-burned `686 s`, full collapse `1460 s`.
  - Two hoses (`3.33 L/s` each = `6.67 L/s` starting at `200 s`): flashover `180 s`, knocked down before
    exterior catches (`254 s`, `9.86 MW`), overhaul done `272 s`, stays out cleanly.
- **Detached houses 6 m apart** (`summerhouse01.e4p`, `--spacing 375`):
  - Calm: `#0` peaks `10.00 MW`, `#1` (6 m) never ignites.
  - `5 m/s` (`18 km/h`) downwind: `#1` catches at `485 s`, `#2` at `925 s`.
- **Car fire** (`civilcar01_silver.e4p`):
  - Unfought: peaks `5.00 MW` without auto-explosion, half-burned `303 s`, burns out `640 s`.
  - One hose (`3.33 L/s` @ `250 s`): knockdown `299 s` (`49 s`), overhaul `389 s`, stays out.
- **KH `freeplay` map benchmark** (`oe-sim fire-bench`, 7,697 fires total):
  - `120` houses lit (`352` burning, `1,044` active): `0.0880 ms` avg, `0.1374 ms` p99, `0.3678 ms` max, 0 ticks > 1 ms.
  - `400` houses (`325` houses lit, `925` burning, `2,663` active): `0.2737 ms` avg, `0.4143 ms` p99, `0.4747 ms` max, 0 ticks > 1 ms.
- **Viewer debug (`oe-viewer --sim`)**: the debug HUD's Fire panel (F12) ignites the burnable object/map fire under the cursor
  and toggles the 3D fire debug overlay (heat release pillars, ignition dose progress rings, burn status).

## Open questions

1. Should `wall_factor` stay `0.35` (calibrated so flashover breaks out of single rooms across exterior
   partition walls in ~45–120 s before room fuel exhaustion) or revert to `0.25` with lower `Building::ignition_energy`?
2. Final agent suppression effectiveness values (`agent.*`) await research sign-off to replace the
   current placeholders once mod content starts opting into declared fire classes.
3. Confirm whether legacy `PushActionCannonExtinguish` values (`0.25` in docs vs `25.0` in base/KH scripts)
   should stay dual-normalized (`<= 1 ? v/0.25 : v/25`) or fixed once mod scripts are audited.
4. Placeholder categories (`Explosion`, `Person`, and `Gas`/`Fryer` critical flux defaults) await
   review by the maintainers before tuning campaign mission balance.
5. **Agents off, water on non-ordinary fires:** the research section records the
   approval of water at half power outside class A (`agents_off_water_factor` = 0.5); the logic
   implements full water power with agents off (D-065). It is open which stands.
6. **What `heatres` means.** The official editor manual ([editor-manual.md](legacy/editor-manual.md))
   calls it a threshold: a neighbour radiating a temperature below it has no effect at all. It also
   says `cooling` is the energy an unignited object loses once its heat source stops (`0` keeps it),
   and that `explode` makes an object explode instead of burning when `combustion` is reached. The
   logic uses `heatres` as a person's burn dose; check the model against these meanings.

## Parameters (`oe-sim fire-params --markdown`)

| Parameter | Default | Unit | Meaning |
|---|---|---|---|
| `metres_per_unit` | 0.016 | m/unit | Metres per world unit (default 0.016 m/unit). |
| `fire_growth_time_scale` | 1.5 | factor | Speeds up ignition, t^2 growth, spread and BLEVE countdown. |
| `fire_burnout_time_scale` | 3 | factor | Speeds up fuel consumption (burnout). |
| `fire_extinguish_time_scale` | 1 | factor | Speeds up knockdown suppression and overhaul cooling. |
| `mod_ratio_min` | 0.25 | factor | Lower clamp on mod/base Specs/materials.xml attribute ratio. |
| `mod_ratio_max` | 4 | factor | Upper clamp on mod/base Specs/materials.xml attribute ratio. |
| `fireproof_combustion` | 1e+06 | heat | Materials at or above this combustion never ignite from heat. |
| `fireproof_heat_resistance` | 99999 | heat | Combined with >=999999 combustion (e.g. Train) also prevents ignition. |
| `radiated_fraction` | 0.3 | share | Fraction of Q radiated: q = radiated_fraction * Q_kW / (4*pi*r^2). |
| `flame_contact_flux` | 60 | kW/m^2 | Heat flux delivered when emitter flames touch a target. |
| `min_flux` | 0.5 | kW/m^2 | Radiation cutoff flux setting the neighbour search radius. |
| `target_extent` | 0.5 | share | Share of target inner radius subtracted from centre-to-centre distance. |
| `wall_factor` | 0.35 | share | Heat flux and smoke attenuation across an inside/outside wall. |
| `wind_spread` | 0.03 | 1/(km/h) | Wind spread factor: 1 + wind_spread * wind_kmh * cos(theta). |
| `wind_min_factor` | 0.2 | share | Upwind minimum radiation multiplier. |
| `spread_interval` | 0.25 | s | Seconds between full spread passes. |
| `rain_spread_slow` | 0.7 | share | Heat flux an outdoor target loses when fully wet by rain: flux * (1 - rain_spread_slow * wetness). |
| `rain_growth_slow` | 0.6 | share | t^2 growth an outdoor fire loses when fully wet by rain: growth * (1 - rain_growth_slow * wetness). |
| `rain_direct_share` | 0.8 | share | Share of the rain intensity that wets things in the open at once, before the ground is wet. |
| `grid_cell` | 2048 | world units | Spatial hash grid cell size for neighbour lookup. |
| `heat_of_combustion` | 20 | kJ/g | Effective Delta H for soot rate: soot (g/s) = soot_yield * Q_kW / Delta H. |
| `smoke_extinction_per_soot` | 8.7 | m^2/g | Smoke extinction coefficient K = 8.7 * soot_density. |
| `smoke_dilution_inside` | 25 | m^3/s | Baseline indoor smoke dilution volume flow. |
| `smoke_dilution_outside` | 40 | m^3/s | Baseline outdoor plume smoke dilution volume flow. |
| `smoke_plume_spread` | 4 | m/s | Outdoor plume dilution growth with squared distance. |
| `smoke_inside_spread` | 0.5 | m/s | Indoor dilution growth with squared distance. |
| `smoke_min_toxic_k` | 0.05 | 1/m | Smoke extinction cutoff setting the person smoke search radius. |
| `smoke_emitter_full_soot` | 40 | g/s | Soot generation rate mapped to FireEmitter::smoke = 1.0. |
| `smoke_decay_time` | 45 | s | Time constant for lingering smoke after a fire is put out. |
| `vehicle_smoke_below` | 0.5 | share | A vehicle starts smoking when fire, an explosion or a hit takes its energy/max_energy below this. A script's `SetEnergy` alone does not start it (BFERF's `BehandelnRTW` uses an ambulance's energy bar as treatment progress, from 1); what the original does is **unknown**. |
| `ignition_dose_half_life` | 60 | s | Half-life of absorbed ignition dose when flux is below critical flux. |
| `wetted_no_ignition_time` | 60 | s | Seconds a cooled/wetted fire cannot accumulate ignition dose. |
| `cool_litres` | 20 | L | Cooling water (PushActionCool) that removes 63 % of a place's gathered ignition dose. |
| `start_q_fraction` | 0.01 | share | Initial Q/peak fraction upon ignition. |
| `decay_fuel_fraction` | 0.3 | share | Remaining fuel share below which Q decays linearly with fuel. |
| `burnt_out_fuel_fraction` | 0.02 | share | Remaining fuel share below which an unextinguished fire burns out. |
| `burn_ignites_all` | 1 | 0/1 | 1: Burn() on object ignites every child fire; 0: first fire only (others catch by spread). |
| `default_heat_output` | 2000 | temp | Fallback script maxtemp when material is unknown. |
| `object_inner_radius` | 120 | world units | Fallback flame radius for a non-vehicle/person object's own fire. |
| `object_outer_radius` | 400 | world units | Fallback outer radius for an object's own fire. |
| `vehicle_inner_radius` | 100 | world units | Fallback flame radius for a vehicle's own fire. |
| `vehicle_outer_radius` | 700 | world units | Fallback outer radius for a vehicle's own fire. |
| `person_inner_radius` | 40 | world units | Fallback flame radius for a person's own fire. |
| `person_outer_radius` | 150 | world units | Fallback outer radius for a person's own fire. |
| `half_burned_at` | 0.5 | 0-1 | Mean burnt fraction above which the object becomes HalfBurned. |
| `full_burned_at` | 0.995 | 0-1 | Mean burnt fraction at which the object becomes FullBurned. |
| `agents_enabled` | 1 | 0/1 | 1: agent rules apply where content declares a fire class (default Class A); 0: every agent acts like water on Class A with no hazards. |
| `critical_fraction` | 0.3 | share | S <= critical_fraction*Q slows growth; S > critical_fraction*Q knocks fire down. |
| `knockdown_below_fraction` | 0.005 | share | Q/peak below this during active suppression completes knockdown. |
| `reignite_residual_heat` | 0.3 | 0-1 | Extinguished fire with residual_heat above this can re-ignite. |
| `reignite_delay` | 30 | s | Seconds without cooling before hot residual heat re-ignites. |
| `reignite_peak_fraction` | 0.2 | 0-1 | Q/peak on re-ignition from hot residual heat. |
| `residual_cooldown_time` | 300 | s | Natural half-life of residual heat without active cooling. |
| `foam_blanket_time` | 900 | s | Maximum duration of a Class B foam blanket suppressing ignition/re-ignition. |
| `foam_blanket_per_litre` | 4.5 | s/L | Class B foam blanket seconds gained per litre applied. |
| `hand_range` | 450 | world units | Hand extinguisher reach. A connected legacy hose reaches 8/3 times this distance. |
| `cannon_range` | 2500 | world units | Reach of a vehicle or turntable ladder cannon. |
| `air_radius` | 800 | world units | Area radius covered by an aircraft extinguishing drop. |
| `air_drop_litres` | 1500 | L | Default litres delivered by PushActionAirExtinguish. |
| `legacy_flow_per_energy` | 0.16665 | L/(s*unit) | Litres/s per unit of legacy PushActionExtinguish energy. |
| `legacy_cannon_flow` | 33.33 | L/s | Litres/s at legacy PushActionCannonExtinguish reference value (0.25 or 25). |
| `hand_agent` | 1 | enum | Agent for hand extinguishing and cooling. |
| `cannon_agent` | 0 | enum | Agent for monitors and cannon actions. |
| `air_agent` | 1 | enum | Default Agent enum index for legacy PushActionAirExtinguish. |
| `fryer_fireball_radius_m` | 4 | m | Fireball radius when water or foam hits cooking oil. |
| `fryer_fireball_duration` | 2 | s | Duration of a cooking-oil boil-over fireball. |
| `fryer_fireball_flux` | 100 | kW/m^2 | Radiant flux inside a cooking-oil boil-over fireball. |
| `metal_flare_fraction` | 0.5 | share | Instant Q surge when water/foam hits burning Class D metal. |
| `metal_blast_interval` | 5 | s | Accumulated water/foam seconds on metal per small hydrogen blast. |
| `metal_blast_force` | 500 | force | Explosion force of each metal+water hydrogen blast. |
| `metal_blast_radius_m` | 2 | m | Blast radius of a metal+water hydrogen blast. |
| `liquid_spread_rate` | 0.02 | 1/s | Heat-release growth rate per reference second when WaterJet hits petrol/oil. |
| `liquid_spread_ref_flow` | 3.333 | L/s | Reference WaterJet flow scaling liquid spill area growth. |
| `shock_distance_jet` | 10 | m | Unsafe WaterJet approach distance on live electrical fires. |
| `shock_distance_spray` | 5 | m | Unsafe WaterSpray approach distance on live electrical fires. |
| `shock_damage_per_litre` | 25 | life/L | Person life lost per litre of water applied inside electric shock distance. |
| `co2_indoor_fed_per_kg` | 0.04 | FED/kg | Asphyxiation FED added to an unmasked operator per kg CO2 used indoors. |
| `gas_cloud_delay` | 20 | s | Seconds before an unburnt gas leak cloud explodes if live flame is put out. |
| `gas_valve_close_time` | 5 | s | Burnout time once a gas fire's live valve is closed. |
| `bleve_time_100l` | 240 | s | Real-world flame impingement time to BLEVE before growth scaling. |
| `bleve_cool_flow` | 1.667 | L/s | Cooling flow threshold halting or reversing BLEVE progression. |
| `bleve_impingement_flux` | 20 | kW/m^2 | External flux counting as flame impingement for BLEVE. |
| `bleve_default_mass_kg` | 11 | kg | Default LPG cylinder mass for BLEVE fireball scaling. |
| `bleve_fireball_k_diam` | 5.8 | m/kg^(1/3) | BLEVE fireball diameter coefficient (5.8 * M^(1/3)). |
| `bleve_fireball_k_dur` | 0.45 | s/kg^(1/3) | BLEVE fireball duration coefficient (0.45 * M^(1/3)). |
| `bleve_fireball_flux` | 100 | kW/m^2 | Thermal flux inside a BLEVE fireball. |
| `person_max_life` | 100 | life | Default starting life for persons. |
| `person_heat_dose_threshold` | 1.5 | kW/m^2 | Flux threshold above which persons accumulate SFPE thermal dose. |
| `person_heat_burn_dose` | 290 | TDU | Fallback thermal dose threshold to incapacitate if material lacks heatres. |
| `person_heat_flee_fraction` | 0.3 | share | Fraction of heat/smoke threshold firing event::Endangered. |
| `person_heat_recovery_half_life` | 30 | s | Half-life of thermal dose recovery below pain threshold. |
| `person_burn_flux` | 60 | kW/m^2 | Heat flux from a person's own burning clothes. |
| `person_smoke_fed_per_min` | 0.22 | 1/min | ISO 13571 FED rate per minute per (K * toxicity). |
| `person_smoke_cough_fed` | 0.3 | FED | Smoke FED threshold for Endangered cough warning. |
| `person_smoke_collapse_fed` | 1 | FED | Smoke FED threshold for collapse (Injured). |
| `person_smoke_recovery_half_life` | 300 | s | Half-life of smoke FED recovery in clean air. |
| `mask_heatres` | 800 | heat | Persons whose material heatres >= this wear breathing apparatus (zero smoke FED). |
| `person_ignites` | 0 | 0/1 | 1: external heat or blasts can ignite a person's own fire; 0: thermal/smoke dose only. |
| `vehicle_max_energy` | 100 | energy | Default starting energy for vehicles. |
| `explosion_heat` | 2 | dose/force | Ignition dose delivered at blast centre per unit of explosion force. |
| `explosion_damage` | 0.05 | dmg/force | Vehicle energy and person life damage at blast centre per unit of force. |
| `explosion_min_radius` | 300 | world units | Minimum blast radius for explosions. |
| `explosion_default_force` | 1000 | force | Default force when Explode() is called with force <= 0. |

Category rows (`cat.<category>.*`) and agent matrix (`agent.<agent>.*`): run `oe-sim fire-params --markdown` for the full 317-row parameter table (18 categories × 9 attributes, 8 agents × 7 attributes).
