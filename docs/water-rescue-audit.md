# Divers, swimmers and underwater rescue

This records the pre-fix baseline. See [campaign water rescues](campaign-water.md)
for the current routing, dive, recovery, casualty and visibility behaviour and tests.

Source audit of OpenEmery at `cfa1c270`, the installed base game and `reference/mods/FUBMP`
(Fuchsburg Modifikation, version comment 2.1). Script paths below are relative to
`Scripts/Game/Command` unless specified. The measurements use the map files. Findings about
execution follow the code paths and need play checks. Script intent alone cannot establish
the original engine's behaviour.

**The first divergence to check is the trip from the bank.** Fuchsburg puts a second script
call between movement and diving. OpenEmery only switches a walker to the dive grid if it
can already see a native dive action. A second problem affects the casualty's height.
Both freeplay jump destinations are over a river whose bed lies well below the visible surface.

## Who can enter and search

In Fuchsburg, `FOXPersonal.script:565–568` uses squad index 4 when boarding a vehicle with
prefix `01_58_01` that already has more than one passenger. Despite the local constant's name
`FFT`, `Strings/Command_childs.xml` maps `Squad4` to **BFT**. `FOXBFEPers.script:50–58,287–331`
creates a new person, transfers ownership and placement, orders boarding and removes the old
person. An author comment cautions that changing a prototype in place did not enable water entry.
Whether that reflects a cached engine capability is unknown.

Of the ten binary person prototypes in FUBMP whose command lists include `Dive`, only
`__ Bieberfelde/BFT` also lists `FOX_Bin_Taucher`. The others are BAD, FFT, FFTS, FSR,
DLRG_F_B, DLRG_M_B, diver_tut, diver_upgraded and diver_upgraded2. FFTS lacks Lift and
UnloadPerson too. These are starting lists. Scripts may change them. To repeat the count, use
`tools/script_survey.py`'s `prototype_commands` on a `Corpus` rooted at FUBMP's
`Prototypes/Persons` and compare the command names without case.

- FUBMP's `Dive.script:13–35` requires the marker for availability, a valid person, no carried
  or linked person and an existing dive area. Target checking independently asks whether the
  command position is submergible. The diver branches of `lift.script` and
  `move.script` check for the `Dive` command. The latter blocks water for a diver carrying the
  `FOXTSDown` marker. Surface rescue and underwater search therefore have different gates.
- [Person type inference](../src/script/src/api/unit_kinds.cpp) can infer `PT_DIVER` from
  prototype commands after other checks. [Person::CanDive](../src/script/generated/legacy_api_stubs.cpp)
  always returns false. Neither the base nor FUBMP Dive script calls it. Changing that stub
  alone would leave the route unchanged.
- [Spawn](../src/sim/src/simulation_unit_changes.cpp) starts owned people on Squad terrain,
  other people on Civilian by default. In FUBMP's `Specs/terrain.xml`, Shallow Water, Deep Water
  and Diver all give Squad and Civilian speed 0 and Boat speed 1. Only Diver among these three
  gives Diver speed 1. A route from land to a search site can therefore need **three** kinds of
  traversal, including the intervening river.

### The two dive sequences

| Step | Base Dive.script | FUBMP Dive.script |
|---|---|---|
| First order | Move to the click, append a five-second dive | Move to the click, append ExecuteCommand for Dive with child −1 and target checking off |
| Search | Missions can respond to the dive callback | Child −1 appends a 15-second dive and immediately searches vehicles within 1,000 units of the caller |
| Result | The mission can use the area ID to reveal and lift a patient | For every submergible vehicle the script clears enclosure markers, matches people by vehicle name plus `_P`, then marks access on the vehicle |

[plan_walk](../src/sim/src/simulation_walk.cpp) skips turns, waits and animation switches when
looking at the next action. It stops at ExecuteCommand. The [queued script](../src/script/src/api/execute_command.cpp)
runs only later. Consequently, the FUBMP approach uses ordinary walking. A partial route can
finish outside the site. [start_water_air](../src/sim/src/water_air.cpp) then rejects a dive
from a dry cell, but the scripted vehicle search can already have run. Rescue of a nearby
occupant would be poor evidence of a successful dive. Check the caller's actual position, native
action start and completion separately.

Even for a direct dive, the planner can snap an impassable start to a permitted cell within
1,200 units and prepend that point. The grid search covers the path **after** the snap. There
is no check here that the connector crosses a usable bank. For a live drowning target followed
by Lift, the special route uses Boat terrain and the casualty's Z. It checks the target state
and terrain without checking the rescuer's diving capability. A plain move into water or a move
back to land carrying a patient gets neither special route. The normal navmesh permits a partial
path. A proper check needs actual entry and exit, a blocked bank and an island.

### Wrecks, visibility and callbacks

FUBMP's `FOXCallManager.script:4336–4352,4396–4408,4465–4510` uses names, object flags,
`FOXTHPENC1` and `FOXTHPENC2` to represent occupants. Its Enclose helper does not establish
the simulation's single `enclosed_person` link. `Dive.script:40–81` finds hidden people with
`FOXTHPENC1`, clears the marker, sets inside-water state, assigns `FOXCMWATER`, requests a free
spot within 350 units and queues a reveal after 5, 10, … seconds per vehicle, then `diverup`
and a second later `drown2`. Two independent problems follow.

1. The script calls Hide then ClearFlag(OF_HIDDEN) before the wait. [Hide](../src/script/src/api/selection.cpp)
   sets world visibility to hidden. [ClearFlag](../src/script/src/api/equipment.cpp) immediately
   sends SetHidden(false), which [shows an unattached person](../src/sim/src/simulation_object_controls.cpp).
   The queued ShowHide(false) can therefore come too late to control visibility. Compare both
   IsHidden and IsFlagSet, selection, and what a second client sees during the waits. Verify
   the original's relationship between these two hiding mechanisms before changing shared flags.
2. [FindFreePosition](../src/script/src/api/range_queries.cpp) takes the mover's ordinary class
   and sets a successful result to ground height. Neither a role change nor SetInsideWater sets
   that class. A free spot on the bank can be selected. A failed search leaves the supplied
   position alone. The script uses the resulting position in either case.

The native [Dive action](../src/sim/src/water_air.cpp) checks for a person outside a vehicle on a
submergible cell. It forces inside-water state while counting down, then resets it to positional
detection. It does not move the diver down and up. On completion it marks one nearest visible,
unloaded wreck with an enclosed person inside water at XY distance **less than 250** as
recoverable. This approximation and Fuchsburg's own search can coexist. Increasing that radius
to 1,000 would still give different timing, filtering and occupant selection.

[Mission callbacks](../src/sim/src/mission.cpp) fill dive parameter 2 from the first containing
Diver virtual area in map order, using its runtime index plus one. This matters for Missions 8
and 20. [Initial grid painting](../src/sim/src/nav_grid.cpp) preserves Diver cells under both
shallow and deep overlays. [Runtime terrain changes](../src/sim/src/simulation_world_settings.cpp)
explicitly repaint authored sites after Deep Water. The cached ExistsDiveArea value comes from
initial grid speeds and is never refreshed by those edits. IsSubmergible queries the current
Diver and Car speeds and ignores Z. Built-in grid Water also enables Diver. Check the first
site added, last site removed, a bridge above one and both overlay orders.

## Drowning is several different states

| Input | OpenEmery effect | Why it matters |
|---|---|---|
| Placed person with mode 4 | [Legacy import](../src/codec/src/legacy/units.cpp) assigns the drowning role. Injury is read separately. | A drowning injury reason on its own does not identify a swimmer. |
| SetRole(ROLE_DROWNING) | [PersonSystem](../src/sim/src/persons.cpp) sets the role only. IsDrowning requires that role and a live person. | No independent oxygen timer or role-based life loss appears in the person update. |
| SetInsideWater(true/false) | Overrides positional detection until another write or reset | A later position change alone does not clear the override. [Game::IsWater](../src/script/src/api/game_queries.cpp) uses position and ignores its deep-water argument. |
| Civilian Jump ending inside water | [Jump](../src/sim/src/orders.cpp) assigns the role and requests injury with reason Drown | The normal injury system handles life drain, treatment, coma and death. |
| Script IsInjured | [GetState](../src/script/src/api/arrest.cpp) reports a live drowning person as injured even when the internal injury bit is clear | The base Lift script checks injury first. Changing this globally risks breaking that route. |
| Mission Drowning and ExistsDrowningPerson | Count people with the role, including hidden people and dead people retaining it | Death alone does not clear the role. The counter can stay positive after IsDrowning becomes false. |

FUBMP's `FOXCallManager.script:1485–1507,2739–2786` selects among ten `FCM_water_*` locations.
Call 506 creates a person, 720 kills the person and adds `Mord`, 112 creates a swimming animal,
and 402 creates a yacht with two to six casualties. `FOXCMUtils.script:284–301` sinks the yacht
with repeated position changes and five-second waits. This is separate from SetFloatage.

`CreateOpfer` (lines 3718–3767) tests water 100 Z units below the position before and after a
550-unit placement search. A dry result changes the role to civilian. The injured branch calls
Injure and configures life and drain. The swimming branch can leave a person with a drowning role,
health, a swim animation and `FOXCMWATER` but no internal injury. `DevelopeCalls` (4031–4054)
removes that marker from injured people. For eligible uninjured non-animals still in water, it
decrements health by 60 when above 80 and otherwise calls Injure. With OpenEmery's role-only
IsInjured result the marker is removed **before this decrement**. The ordinary injury drain
also requires an actual injury. This explains a possible persistent swimmer. Confirm which
branch runs in the original, including health, life, role, marker and injury on each call.
Check call 720 separately because the dead person can lose the marker and fail both live
drowning and marked-target tests.

### Rescue and handoff

- **Diver.** FUBMP `lift.script:47–75,95–133` excludes still-enclosed targets and animals.
  The diver branch accepts drowning or marked people and rechecks drowning or water when
  pushing actions. [Native Lift](../src/sim/src/simulation_rescue.cpp) requires an actual injury
  or live drowning, so a healthy marker alone cannot satisfy it. It retries an out-of-range lift
  up to three times, waits 0.8 seconds and links the casualty. `unloadperson.script:19–72`
  blocks unloading while the carrier is in water. `heal.script:27` rejects active drowning.
- **Boat.** FUBMP `pickup.script:34–44,78–99,137–143` requires crew and transport capacity,
  accepts flotsam, drowning or marked people and checks water again before following, turning
  and picking up. This includes a possible path for call 112. [Native pickup](../src/sim/src/orders.cpp)
  checks XY reach of 600, occupancy, visibility and capacity. It places the person in the
  transport list, hidden and aboard. EmptyBoat requires a Squad cell within 800 and empties
  passengers as well as transports. Check whether crew must reboard for the next order.
- **Air.** Base `LiftWithRope.script` and `EvacuatePerson.script` have water, drowning and
  building restrictions. A roof over a flood must remain distinguishable from a swimmer.
  The [native hoist](../src/sim/src/water_air.cpp) checks reach, height and helicopter type,
  uses the technical helicopter's engineer and stretcher or a rescue helicopter transport slot,
  and handles a live drowning patient if a script permits it.
- **State after pickup.** Boat pickup calls rescue_from_water for any person. Lift and hoist
  do so only for live drowning. The helper clears flotsam, forces inside-water false and for a
  live drowning person switches to civilian and requests injury. Verify an already injured
  patient, a dead body, uninjured flotsam, a second immersion and concurrent rescue orders.
  [Snapshot generation](../src/sim/src/simulation_snapshot.cpp) uses actual injury for health
  and pose flags. There is no dedicated replicated swim, dive or drowning pose here. Check
  scripted clip playback separately from automatic animation selection.

## Measured positions in Fuchsburg

Both `Maps/freeplay.e4m` and `Maps/multiplayer.e4m` have seven Diver areas, seven Shallow Water
areas, four Deep Water areas and paths `drowning01` and `drowning02`. The table uses **freeplay**
only. Z values are in map units. Fluss, liquid actor 4076669, covers the ten call centres and
the two projected jumps. Its vertex heights are between −1010.328 and −1010.326.

| Sample | XY | Authored area mean Z | Terrain Z |
|---|---|---:|---:|
| FCM_water_1 | −2907.4, 10699.3 | −1009.33 | −1219.31 |
| FCM_water_6 | −11238.8, −9980.0 | −1009.33 | −1515.92 |
| FCM_water_10 | 367.0, 13833.6 | −1009.33 | −1184.83 |
| Test_Dive | −1916.4, 11952.9 | −1412.70 | −1189.99 |
| Dive01 | −3566.2, 8081.6 | −1477.47 | −1207.61 |
| Dive02 | −12848.3, −10480.8 | −1492.95 | −1413.66 |
| Dive03 | −2216.4, 4474.7 | −1480.79 | −1147.94 |
| Dive04 | −767.2, −1468.9 | −1424.33 | −1061.61 |
| Schwimmbad1 | 16300.9, −10137.5 | −973.96 | −766.69 |
| Schwimmbad1_ | 16165.0, −10315.6 | −973.96 | −766.69 |
| drowning01 projected landing | −1592.91, −4248.97 | — | −1535.10 |
| drowning02 projected landing | −1132.49, −2866.18 | — | −1201.33 |

All ten call centres fall inside Deep Water, eight in River and two in River_North. All ten
have mean Z about **one unit above** Fluss. The five river search centres are hundreds of units
below it. Neither swimming pool centroid is covered by a liquid polygon. Treating every Diver
polygon as a surface or requiring a liquid for every scripted search would lose information.

[Freeplay rescue](../src/sim/src/freeplay_rescues.cpp) picks a civilian, finds a nearby drowning
path, extends its final travel direction 200 units, rejects non-water and deck cells and then
sets landing Z to ground height. **If accepted**, these two landings put the person about
525 and 191 units below Fluss respectively. The difference depends on location. Lowering the
entire river would also move it away from all ten call markers. The event is announced only
after a successful jump and stays open through pickup. A death uses delayed cleanup.
This native event and Fuchsburg's script-driven calls are independent paths.

To reproduce the geometry, read liquid and path records with [e4m_survey.py](../tools/e4m_survey.py).
In its virtual-object loop retain header ID and name, the first length-prefixed 8-bit string
after the version and four bytes, and the points just read by `poly()`. Use the XY area centroid
and arithmetic mean Z as in [virtual_object_position](../src/sim/src/virtual_areas.cpp). Compare
centres by point-in-polygon. Both paths use forward travel. For the last two points A and B use
`B + 200 × (B − A) / length(B − A)` in 3D before sampling XY. For this 513 × 513 map, bilinearly
interpolate file samples at column `256 + x/64`, row `256 − y/64` and convert with
`(sample − 32512) / 16` per [legacy import](../src/codec/src/legacy/e4m.cpp) and
[ground sampling](../src/sim/src/simulation_setup.cpp). These measurements exclude navigation
rasterization, supports, deck rejection and any render-time offsets.

## What existing checks establish

- [Water actions](../tests/sim/test_water_air.cpp) cover direct Move then Dive, a swimmer
  approach starting in water, transport capacity, drift and a nearby wreck. The
  script bridge (`tests/script/test_water_air_bridge.cpp`, removed) checks callbacks and stored
  floatage. [SetFloatage](../src/script/src/api/water_air.cpp) stores a number with no
  corresponding vertical-motion consumer found. Base Missions 8 and 13 issue it. Assigned
  currents in [movement orders](../src/sim/src/simulation_movement_orders.cpp) move unowned
  live drowning people or Boat/Ship movers along paths independently.
- [Freeplay tests](../tests/sim/test_freeplay.cpp) check cancellation, life loss, death and
  hospital credit using a synthetic river and direct Lift. [Map tests](../tests/sim/test_sim_game_data.cpp)
  check approaches on five base paths. Neither exercise demonstrates both FUBMP jump heights.
- Missions 8 and 12 (`tests/script/test_mission_rescues_game_data.cpp`, removed),
  13 and 14 (`tests/script/test_mission_disasters_game_data.cpp`, removed) and
  20 (`tests/script/test_mission20_game_data.cpp`, removed) use real client orders but stage divers
  and relocate carriers. See [campaign water](campaign-water.md) and
  [wreck recovery checks](mission-rescue-checks.md). These test objectives and local
  interactions without establishing a complete return swim.

The missing integration check starts with actual FUBMP boarding and client commands. Send BFT
and a surface-only rescuer from land to the same river site, then try a pool and a blocked
bank. Track each path segment, terrain and water Z, native action result, and visibility of
two separately named occupants at 0, 5, 10 and 15 seconds. Finish with a moving victim, a
return swim, an unload on dry land and medical handoff. Repeat with a crewed boat and a
second client observing. Keep mod-specific gates in scripts. Compare against recorded gameplay
before choosing water-entry rules, death and counter semantics or altering shared visibility.
