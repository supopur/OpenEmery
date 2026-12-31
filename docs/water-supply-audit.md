# Firefighting water, Fuchsburg and volume

This is the pre-fix baseline. See [water fixes and verification](water-fixes.md) for current behaviour and open questions.

Static audit of OpenEmery at `cfa1c270` against the local base game and
`reference/mods/FUBMP` (Fuchsburg Modifikation, metadata 1.3, comment "Version 2.1").
Script paths below are relative to `Scripts/Game/Command/`. Quantities come from the
scripts and OpenEmery defaults. No original-game timings, sound levels or discharge rates
were measured. A script branch shows the request. Completion needs a play trace.

## Where the amounts disagree

**The same Fuchsburg hand line can deliver four times the suppression input on automatic
targeting as on a manual attack.** Its mod tank debit per update is the same. A separate
issue can let automatic roof monitors keep spraying without a corresponding debit.

* The manual route goes through `extinguish.script` and
  [the bridge](../src/script/src/api/fire.cpp). The generic action sets
  `rate = energy × legacy_flow_per_energy` and preserves the script-visible
  `EActionExtinguish` name even for vehicle monitors.
* [Idle targeting](../src/sim/src/equipment.cpp) selects a nearby visible burning point and
  constructs an action directly. It leaves `rate` at zero and `plain_order` false.
  [Delivery](../src/sim/src/simulation_rescue.cpp) fills in the default rate.
  [Action naming](../src/sim/src/mission.cpp) consequently reports
  `EActionCannonExtinguish` for the automatic vehicle and `EActionExtinguish` for the person.
* Fuchsburg's `Wasserlogik.script:343–369` checks the named monitor vehicle and the
  person for `EActionExtinguish` or `EActionCool`. The automatic vehicle action matches
  neither. The distinct ladder branch at lines 335–341 uses `IsCannonInUse` instead.
  `attachfirehose_TLF.script:23–72,115–166` creates the proxy, gates targeting, and
  forwards manual orders. The installed `TLF_WERFER`, `DLK_WERFER` and `FLF_MONITOR`
  prototypes all have `TaskType` 8, TLF, so are eligible for the vehicle scan subject to
  the usual flags, range and line of sight. Check for this mismatch when auto-targeting
  is enabled and no other outlets are open.
* [IsCurrentAction](../src/script/src/api/units.cpp) reads the front of the queue.
  [Walking with a live stream](../src/sim/src/sustained.cpp) moves the attack out of
  that queue into `Mover::sustained`. During a move the mod can therefore miss a debit.
  Conversely an attack at the front can be approaching a target or waiting for the
  hose to charge while the script counts it as active.

The table gives **OpenEmery's nominal legacy rates** before any pressure multiplier.
The server defaults to original fire mode. The energy conversion is 3.333 / 20
L/s per unit in [FireParams](../src/sim/include/oe/sim/fire.hpp). The last column is
independent script bookkeeping, in litres per qualifying check, with no intake.

| Action | Base energy | FUBMP energy or OE fallback | OE L/s for FUBMP | FUBMP debit |
|---|---:|---:|---:|---:|
| Manual hand line | 20 | 5 | 0.833 | 10 |
| Automatic hand line | — | 20 | 3.333 | 10 |
| Manual handheld extinguisher | 12.5 | 2 | 0.333 | no truck line required |
| Manual TLF proxy | 25 | 18 | 3.000 | 36, or 24 for DLKStop |
| Automatic TLF proxy | — | 25 | 4.166 | 0 through the proxy action check |
| Manual fireboat (FLB) | 30 | 30 | 5.000 | no FLB-specific rate in the pump table |
| Manual LPF | 25 | 100 | 16.665 | no LPF-specific rate in the pump table |
| DLK basket attack | 25 | 12 | 2.000 | 24 when the ladder conditions hold |
| DLK basket Cool request | 100 | 100 | 16.665 if attacking a valid fire | same ladder check |

Sources are the two `extinguish.script` files, FUBMP lines 151–210, and both
`cool.script` files. Generic `PushActionCool` chooses energy 25 for a vehicle, 12.5
for an extinguisher and 20 otherwise. In physical fire mode the dedicated cannon
function scales 33.33 L/s for energy 25, and an automatic vehicle defaults to
33.33 L/s. Generic vehicle orders still use the per-energy conversion.

**The last argument of `PushActionCannonExtinguish` is discarded.** Both Cool scripts
pass true for the basket, both Extinguish scripts pass false. OE always queues
Extinguish. A non-burning target with ignition exposure alone can end the action at
`needs_extinguish` without receiving the preventive cooling in `FireSystem::cool`.
The original flag semantics and the meaning of 100 need observation before changing
the conversion. The mod also queues two generic Cool actions on its non-basket
vehicle path (`cool.script:122–155`).

[FireSystem](../src/sim/src/fire.cpp) divides delivered amounts back by
`legacy_flow_per_energy` for original material points without an explicit class.
A directed attack on several such burning points picks the nearest. The fourfold
input difference applies at the same point over equal time. Time to extinction
depends on the fire. Physical and explicitly classified fires can use the agent matrix,
including ineffective spray on declared petrol spills, jet spread on liquids,
cooking-oil and metal flare-ups, electrical shock and foam blankets. Cooling also
acts on pre-ignition exposure and vehicle smoke. `Person::ReceiveEnergy` merges
the three water variants, reduces heat dose by five times the amount and applies
spray to the person's own fire, subject to injury and ignore-energy checks.
Lowering one global conversion factor cannot reconcile these paths.

## What owns a Fuchsburg tank

* `FOXBFEINIT.script:738` queues `ZZ_Schnitt` child 2. In `Wasserlogik.script`,
  active starts true. Child 2 registers by vehicle name, 20 registers empty,
  3 and 101 add and remove connections, 100 removes a vehicle, 200 runs an update,
  201 and 203 display levels, 202 refills, 204 adds a foam can and 205 resets
  stored AB water and foam. Registration creates a helper with an initial 0.5 s
  wait. `ZZ_Update:1154–1169` repeats with a **1 s** wait and asks for a level
  update if the target has `ALARM_DUMMY` or lacks `MoveTo`. Time spent in the
  action queue matters. Multiplying the debit by the simulation tick rate would
  be wrong. The separate `WaterSupplyFreeplay.script` defines another manager.
  No calls to its `DummyUpdateWaterLevel` appeared outside that file in the
  installed mod scripts. No native `OEWater`, `OEHose` or `OEFire` calls appeared.
* The table at lines 19–89 has 20 entries. Examples include `01_46_01` at
  2,000 L, `05_42_01` at 600 L, `AB_WASSER` at 8,000 L, `Falt` at 10,000 L,
  `30_25_01` at 12,000 L and `TP` at 100 L. Initial levels can differ from
  capacity. One continuously sampled hand line takes 200 qualifying updates to
  empty a full 2,000 L engine. The displayed `ZZ_W100` band starts at 90%.
  A 100% icon can thus cover the first 20 debits. Use the numeric pump readout.
* `FOXEquip.script:1252` defines GetFirehose despite the empty file of that name.
  `attachfirehose.script:228–265,267–382` repurposes jump-pad equipment for the
  supply line, switches to a hose for attachment, and distinguishes hand lines,
  foam and the standpipe. For supply it parks the holder at the inlet, hides it,
  creates a replacement person and changes the script connection to the vehicle.
  OE's [update_hoses](../src/sim/src/equipment.cpp) retains a hidden holder who
  still has the hose. Moving the source out of range, losing the holder, entering
  a vehicle or losing equipment can remove the physical line. Check both the
  holder and the script graph after detaching (`removefirehose.script:92`).
* `Waterswitch.script:137–346` has distinct vehicle and person pump paths.
  The former uses `DummyPumpEnabled`, the latter `ZZ_pumpon`, operator user data
  and `useextinguis`. The connection check accepts either pump flag, while the
  regular vehicle debit and intake checks depend on `ZZ_pumpon` with specific
  exceptions. `Wasserlogik.script:310–334,532–575,933–976` checks animation,
  toggles commands and auto-targeting and can cancel the current action list.
* At most two inlets and four downstream connections are tracked per vehicle.
  A normal hydrant contributes 25 per check, reduced to 18 with multiple used
  connectors. `FOX_Hyd_OF` changes these to 30 and 25. An eligible vehicle feed
  adds 30. A distributor propagates pump and empty status and publishes its
  aggregate debit via user data. Foam is stored in tenths of a litre. A foam
  hand line costs an extra 1 L per check, a proxy with `DUSES` 4 L. These flags
  alone do not select an OE foam agent in the generic bridge.
* The script itself can show a level falling while intake exceeds output.
  At 2,000 L with intake 25 and debit 10, the special overflow branch at
  lines 446–474 discards that intake, keeps the full flag and leaves 1,990 L.
  The next equal check leaves 1,980 L. The third gives 1,995 L and clears the
  full flag. This is the mod's arithmetic. Do not silently substitute the
  native solver for it.
* `FOXEquipTS.script:54–141` requires open water strictly between 100 and 400
  horizontal world units away, no used connector and an eligible pump.
  Opening changes the suction child and assigns `FOXTSClose` before a 10 s wait.
  That command contributes 60 per eligible check. OE's
  [Game::IsWater](../src/script/src/api/game_queries.cpp) ignores the depth argument.
* Basement dewatering is separate. `FOXTHL.script:869–921` creates a TP and
  converts a `water_base` offset to integer storage using
  `(135 − offset) × 10000 / 140`. `Wasserlogik.script:244–309` checks the
  generator, searches within 400, checks a height difference below 135 and
  needs room for 20 in the TP. It lowers the object by a fraction of the
  remaining height and subtracts 20 from user data. With no outflow a 100 L
  TP starting empty has room for five intakes. This changes a placed object's
  height, independently of the river surface.

## Aircraft, monitors and native plumbing

The [server](../src/server/src/server.cpp) orders one bomber drop then return to
base. The script API can also request a drop. The aircraft flies the approach.
At completion OE emits an AirDrop event, divides 1,500 L by the number of active
burning points in an 800-unit 3D radius and wets the area for a cooling agent.
These are configurable OE defaults. There is no aircraft tank refill cycle in
this action. Fireboats use the vehicle path. For a distant shore target
[simulation_actions.cpp](../src/sim/src/simulation_actions.cpp) tries water at
80% of reach, then a passable point near the target.

FUBMP's `FOXPuma.script:202–421` runs a different operation. Filling requires
a water click and containment in `River`, `River_North` or `River_West`. A flight,
glide to a helper 50 units below the click and 1.5 s wait precede a prototype
swap and speed reduction. The drop is a flyover with three scheduled scans
around the helicopter. It searches objects and people within 800, marks fire
children inside 550 horizontally for delayed stopping, sets temperatures to 200
when the material maximum exceeds 200, and can injure exposed people inside
350 on a one-in-three roll. Another swap restores the empty bucket. It uses
fire-child user data and delayed commands. Changing `air_drop_litres` would
leave this path untouched. Verify helper lifetime during overlapping flights
because cleanup looks up helpers by a shared name.

[Water orders](../src/sim/src/water.cpp) and [the solver](../src/sim/src/water_worker.cpp)
implement two opt-in systems, mutually exclusive on one source.

| Path | How water is accounted for | Boundary to verify |
|---|---|---|
| Legacy equipment | A hose needs a connection, an extinguisher has a configurable time limit. Without a supply node, ordinary hose availability has no tank debit. | A script must enforce its own pump and empty state. A legacy line on a Configure-only source can bypass its typed ports. |
| OEWater Configure | Starts full, imports typed ports, reserves connectors, requires an attendant, open port and water. A worker shares rated L/min and remaining litres among lines and dry aerial monitors, allowing for friction, rise and valve loss. | Requests use rated hose length and zero incoming feed. Refill is instantaneous when stopped, unattended and disconnected. Input-only ports cannot be chosen as outlets. A short throw still consumes water. |
| OEWater Supply | Pump, distributor and external nodes. Feed rejects cycles. Streams share supply and foam. The graph settles unused offers back upstream. External sources can supply their rated flow indefinitely. | Hand lines use laid path length, feeds use straight distance. Continuous streams can spend water with no target. RunPump allows a null operator, while Pumping tests for an attendant. Check Charged and Flow separately. |

[Segment pressure](../src/sim/src/hose.cpp) is off by default. When enabled, filling,
static head, kinks, valves, friction and elevation affect availability and output.
Legacy nozzle readiness checks fill and static pressure, then scales flow by the
square root of running pressure divided by source pressure, clamped to 0.1–1.
Loose hoses can model geometry and pressure without making a supply link.

## What a player sees and hears

* [The fire frame](../src/sim/src/fire_frame.cpp) maps L/s to
  `clamp(0.25 + flow / 16, 0.3, 1)`. FUBMP's manual hose becomes 0.302 and
  automatic hose 0.458. All rates at or above 12 L/s look equally strong by
  this measure. In the [authored effect](../src/render/src/fire.cpp) the
  [shader](../src/drivers/shaders/particles.vert) uses this factor for alpha.
  Width interpolates from 5 toward a particle size clamped to 15–160 world
  units. The procedural fallback also uses nozzle spread. Legacy stream start
  and end width setters and getters, `PushActionUseCannon` and the two firehose
  waypoint queries are [generated stubs](../src/script/generated/legacy_api_stubs.cpp).
  No calls to these appeared in the installed FUBMP scripts.
* [Fire audio](../src/audio/src/fire.cpp) selects up to eight nearest streams.
  The nozzle loop gets `0.3 + 0.7 × normalized flow`, multiplied by 1.3 for
  monitors. On a burning hit the default water hiss adds a separate voice at
  0.8 times the unboosted factor. A saturated monitor thus requests gains of
  1.3 and 0.8 before attenuation and mixing. FUBMP additionally plays pump
  loops by load (`Wasserlogik.script:422–443`). Compare the same camera and
  number of streams with and without a burning hit. Gains alone cannot prove
  perceived loudness or clipping.
* [Idle cannons](../src/sim/src/equipment.cpp) with `water_on` and no jet of
  their own add a forward jet at half cannon reach at 33.33 L/s by default.
  This path neither debits a tank nor directly suppresses a fire. It **does**
  feed sound and [ground wetting](../src/sim/src/simulation_weather.cpp).
  Cooling jets contribute flow × tick duration at their endpoint. The weather
  grid shares this across the rectangular cell range around a 200-unit splash
  with 300 L per fully wet cell by default. Wetness can affect outdoor fire
  exposure. This is a separate quantity from map water height.

## Checks still needed

Existing checks cover base attachment and removal, a BFERF quick attack,
Rosenburg pump deployment, pressure and surge, the native supply graph, aerial
monitor pressure, a supplied basket and one bomber sortie. See
`tests/script/test_equipment_scripts_game_data.cpp`, `test_freeplay_start_game_data.cpp`,
`test_emergency_dispatch.cpp` and `tests/sim/test_{hose,equipment,ladder,water_supply}.cpp`.
The FUBMP-specific cases found cover an explosion veto and antenna dispatch.
The cannon call in `tests/script/test_fire_bridge.cpp` passes false and is immediately
replaced by a new foam action. It cannot verify basket cooling.

1. On the same FUBMP engine and fire point compare a manual line, idle acquisition,
   a walking attack and a stationary proxy. Record action name, jet source,
   rate, pump flags, numeric tank level and time at each update. Include pump
   interruption, a second hydrant outlet, distributor removal and zero water.
   Use actual script actions without preassigning pump flags.
2. Repeat base and FUBMP basket Cool on an exposed unlit target and then attack
   a burning target. Check ignition dose, visible stream, duration and debit.
3. Compare a TP with and without generator and discharge, a TS inside and outside
   suction range, and two Puma flights crossing a river boundary. Check the
   actual object height, helper cleanup and fire child markers.
4. For native sources, compare integrated flow to storage loss plus intake, with
   simultaneous hand and monitor demand, a miss, operator departure, a legacy
   connector on the same vehicle and an idle cannon. Inspect replicated jets
   and tank levels as well as local totals.

For script inspection use `python3 -I tools/script_survey.py calls "$OE_GAME_DIR/Data" reference/mods/FUBMP`.
The prototype values above can be read with `tools/e4m_survey.py`'s
`unwrap_container` and `tools/e4p_tree.py`'s `parse`, inspecting the Prototype
node. For an OE play trace use the viewer's `--log-orders --log-calls --log-stubs`
and check the mod pump readout. The order log alone does not measure discharged litres.
