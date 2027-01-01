# Wegberg 8 and the legacy API

See the [callout and player guide](wegberg.md) for dispatch IDs, scene
variants and return conditions. This audit compares the installed scripts
with the OE implementation by reading source and data only. No play session,
build or tests were run. The findings describe this working tree, including
local changes already present during the investigation. They establish what
OE does in the branches below. They don't establish the original engine's
behaviour or how often players reach each branch.

| Symptom | First place to look | Evidence |
|---|---|---|
| A tool disappears from stock but the firefighter can't use it | [Source flags and pickup](#equipment-discrepancies) | Twelve inventory conflicts across seven vehicles. Ground pickups also pass the person as the source. |
| Spreader or shears won't work on a prepared wreck | [Hydraulic rescue tools](#hydraulic-rescue-tools) | The hydraulic unit has connectors but lacks the flag needed to supply the hose. |
| A tool is missing from the menu or the firefighter walks to an odd door | [Equipment tables](#stock-and-compartments) | Lookup fallback, special controls and a mistyped compartment key. |
| The ladder moves in bursts or won't slow down | [Mouse buttons](#ladder-controls) | Both button queries always return false. |
| A building stays locked or the roof stays hidden | [Leaving a house](#leaving-a-house) | OE clears the house ID before the script reads it. |
| Cooled rubbish or straw can still burn | [Fire state](#fire-and-water) | The material change is a no-op. Actual reignition remains unconfirmed. |
| Wrong incident, empty scene or stuck return | [Mission state](#from-dispatch-to-mission_spawn) and [script conditions](#script-and-data-oddities) | Check the selected variant, secondary targets and the mod's own counters. |

## Equipment discrepancies

Wegberg tracks **stock**, **commands on the person** and **the engine item**
separately. A successful script command can spend the first, set the second
and fail to obtain the third.

1. `WgbSim.OnClickedElement` and `requestEquipment` (5564, 6493) queue
   `geraete_entnahme` on a helper object. The command consults
   `Game::GetSelectedGameObjects` when it runs. A selection change can
   matter. The group leader route adds 100 to the request and picks crew.
2. `Equipment_Wegberg.geraete_entnahme` (435–479) finds the nearest
   qualifying source by name, `vier`, movement, `bindemittel` child and
   stock. It decrements stock before the pickup (around 621).
   `geraeteEntnahme` (5806–5997) routes the person to the compartment.
3. For items 1–4, `equipment_nehmen` (6834–6855, child IDs 42–45) queues
   `PushActionGetEquipment` with the vehicle and immediately assigns
   `HasSaege`, `HasSchlauch`, `HasLoescher` or `HasAxt`. This [API call](../src/script/src/api/equipment.cpp)
   returns `void`. No pickup result is available at that point.
4. [Simulation::equipment_step](../src/sim/src/equipment.cpp) (916–940)
   checks a single item, a valid source, reach from the source centre
   (including vehicle size), availability of flagged items and any enabled
   OE stock limit. Failure aborts the action before writing the item.
   `GetEquipment()` then returns the previous item, normally `EQUIP_NONE`,
   and `IsEquipped()` is false for empty hands. The assignment sites don't
   roll back the command or refund the stock on failure.
5. `UseChainsaw.CheckTarget` requires both `EQUIP_CHAINSAW` and
   `Schnittschutz`. The person path in `extinguish.CheckTarget` requires
   the actual extinguisher or a hose with a nonzero `GetFirehoseID()`.
   `UseAxe` also checks for the real axe. None accepts the matching
   `Has…` command alone.

### Vehicles with stock but missing carry flags

The [legacy unit reader](../src/codec/src/legacy/units.cpp) maps bits 16,
18, 19 and 23 to extinguisher, chainsaw, hose and axe. OE's
`carried_equipment` (218–229) combines the prototype and active named
children. The comparison below gives even disabled child prototypes the
benefit of the doubt. It follows child `Filename` references and uses the
actual placements on all six incident maps. A path from a vehicle table
can differ from the placement, for example on 11/33/1.

| Radio name | Placed prototype stem | Parent flags, bits 16–23 | Stocked items without a matching flag even in children |
|---|---|---:|---|
| 11/52/1 | `WGB11RW` | `04` | Extinguisher, axe |
| 11/42/6 | `WGBHLF10` | `98` | Extinguisher, chainsaw |
| 11/12/1 | `WGB11MTF` | `00` | Extinguisher |
| 11/19/3 | `wgb51mtf` | `00` | Extinguisher |
| 11/24/3 | `WGB32TLF4000` | `89` | Chainsaw |
| 11/62/4 | `wgb41sw2000` | `00` | Extinguisher, chainsaw, hose, axe |
| 11/19/5 | `WGB22MTF` | `00` | Extinguisher |

These are **12 distinct vehicle/item pairs**, repeated across maps. Of
26 name slots, 25 were placed. The absent 11/11/1 has no stock in this
comparison. For comparison, 11/44/1 and 11/42/1 have `8d` in that byte,
covering all four items. This checks initial sources only. A prototype
change, a different eligible truck, an inactive compartment or a failed
walk can change the result in play.

**Picking equipment back up** has a separate problem.
`Equipment_Wegberg.geraet_auf` (1463–1557) passes the firefighter as
both recipient and source for dropped extinguishers, hoses, axes, spreaders
(`EQUIP_SHEARS`) and chainsaws. It queues deletion of the dropped object
independently. The inspected FWM_A, FWM_CD, FWM_BD and AGT prototypes
lack the corresponding carry flags. A self-pickup passes the distance
check but fails availability on those sources. This can explain a missing
ground object and empty hands even when the original truck was suitable.

The compatibility question is whether an explicit legacy scripted pickup
can grant a flagged item independently of the source inventory, including
self-pickup. Keep that question separate from the rules for offering a
normal equipment command. A global removal of source checks would also
affect other mods. Many custom tools use `PlaceObjectInRightHand` and
commands alone. An empty native slot is expected for those props.

### Hydraulic rescue tools

The [wreck extraction](wegberg.md#wreck-extraction) path in mode 7
reuses the native fire hose as a **hydraulic line**. This creates a
further conflict outside the 12 stock entries above.

1. `PlaceSchere` and `PlaceSpreizer` (2255–2305) give a hand prop,
   a command flag and `AttacheAggregat`. The latter (2672–2794) checks
   for an unconnected operator and, for initial setup, a running generator.
2. The first operator draws an `EQUIP_FIREHOSE` from the truck, then
   connects to the newly created `TH_Aggregat_…` vehicle. For example,
   **11/52/1** is explicitly supported here but the placed `WGB11RW`
   and its children lack the hose bit. A different first truck such as
   11/44/1 has that bit.
3. When connecting to an **existing** unit, step 2 of `AttacheAggregat`
   takes the hose from the unit itself. The `aggregat_dummy` prototype
   has `connector0` and `connector1`. Its flags and those of their
   `gtf_tube_super` prototype are zero. OE therefore rejects this pickup
   even with a free connector. [The coupling action](../src/sim/src/equipment.cpp)
   (1006–1022) needs the native hose to establish a connection.
4. `useshears.UseShears.CheckTarget` (21–38) rejects **both** tools if
   `GetFirehoseID()` returns zero. This happens before it checks wreck
   state 3, the door or roof and the matching tool command. A free port
   and a firefighter visibly carrying a spreader are insufficient.

## Stock and compartments

Check the [role and submenu](wegberg.md#where-to-look-in-the-menu)
first. [GameDialog::Show](../src/script/src/api/game_dialog.cpp) sets
the hidden bit for false and clears it for true. Wegberg makes these
visibility decisions separately from the stock query.

`Equipment_Wegberg.InitEquipment` (918–950) builds the two table keys
from the radio name and German equipment name, saves a baseline and keeps
a mutable count. [The server](../src/server/src/session.cpp) tries an exact
string ID then an unambiguous ASCII case-insensitive lookup.
[Game::GetGameString](../src/script/src/api/game_queries.cpp) returns
false on a miss and copies the key to the buffer. This script ignores the
boolean. `Math::atoi` on a missing `CountEquip_…` or `PlaceEquip_…` key
gives zero. The [malformed closing tag](formats/strings-xml.md#script-lookups)
in `equipxml.xml` already has a reader workaround in this tree.

- A zero **count** normally excludes the vehicle. A zero **place** sends
  the person to `tuer_2`. It occurs for all 13 stocked gas detectors and
  14 of the 15 medical backpack entries. In `equip_11_62_4.xml` the
  Halligan count uses 11/62/4 but the place key uses **11/162/4**.
  The fallback therefore looks like an ordinary door assignment.
- Places 1–10 use `g1` through `g10`, 11 uses `gr`, 12 uses the lift,
  13 uses `Heck_zu`, 14 the equipment door target, 15 `heck` and 16
  `tuer_1`. See `geraeteEntnahme` from 5830. A missing child position
  returns the zero vector. It can send the walk far from the vehicle.
- Clothing (19/20) overrides capacity and derives the place from item 0.
  The apparent fallback to 14 at 465 is a comparison, so it leaves zero
  unchanged unless a later vehicle override applies. Portable ladder 38
  uses absence of `HasSteckleiter` on the vehicle for availability.
  `totalEquipment` is 39, so the loop reads 0–38. Animal box 39 is outside
  the loop. The cat capture code doesn't demand it.
- `requestTechnicalRescue` uses a different dispatch range (5000, or
  6000 for the leader). `geraet_ausr` has its own vehicle list, tool
  children and mat search, with an initial distance limit of 2000.
  The search at 1997 requires both `IsFreeplay()` and `IsMultiplayer()`
  to be false. Stock in a table alone won't make those controls work.

## Ladder controls

[OE's generated stubs](../src/script/generated/legacy_api_stubs.cpp)
(118–119) return **false** for `Input::LeftButtonPressed()` and
`RightButtonPressed()`. Both the VM and CINT call these implementations.
This affects several independent stages.

- `dlk_special.DLK_Stuetzen` (2336) repeats manual outrigger adjustment
  while left is held and motion is possible. Automatic operation with
  `DummyIsLocked` bypasses this condition.
- `WgbSim.updateLadderMotion` (9570, 9830–9835) uses right for fine
  adjustment (base speed 0.3 instead of 0.5 or 0.9). Holding left keeps
  the motion timer going. OE always takes the released path, incrementing
  a counter up to 10 unless stowing. A click can start movement even
  though holding the button cannot sustain it.
- This matters for window alignment in 8–10, conversions from 26–28,
  chimney work, branches, cats, platform and construction rescues, roof
  work and loose tiles. Other paths such as the portable ladder have
  different controls. Shift and Ctrl queries have implementations. Whether
  a remote player's modifier state reaches the right callback is unverified.
- The DLK installation button has a separate condition in the driver
  selection code (785). The script checks whether ten times burning houses
  plus burning objects exceeds 20, a `Patient_Rauchgas` exists, or an
  incident is active below difficulty 3. OE's [mission counters](../src/sim/src/mission.cpp)
  count burning houses and ordinary objects separately. Burning vehicles
  don't contribute to either term.

## Leaving a house

In `WgbSim.OnPostAction` for `EActionLeaveHouse` (1787–1796), the script
asks the person for `GetEnteredHouseID()`, resolves the actor, removes
`DummyIsLocked` and queues `hideCeiling` with child ID 1 after half a
second. It expects to find **the house just left**.

[Simulation::cross_house](../src/sim/src/simulation_walk.cpp) (530–535)
clears the person's house before calling
[finish_action](../src/sim/src/simulation_actions.cpp) (196–206).
Successful action callbacks are deferred.
[Person::GetEnteredHouseID](../src/script/src/api/units.cpp) (639)
now returns **−1**. The old ID is still the target of the action and
[fill_params](../src/sim/src/mission.cpp) puts that target in slots 0
and 3, but this branch never reads them. The lock and ceiling work can
therefore miss the building while the person regains auto-targeting.
This is a callback timing issue. The same −1 is useful elsewhere, e.g.
when deciding whether a firefighter can attack furniture from outside.

## Fire and water

- [GetFirehoseID](../src/script/src/api/equipment.cpp) returns zero when
  disconnected, otherwise the hose ID. `GetHydrant` on a person returns
  the source object, including a vehicle, or an invalid handle.
  `IsConnectorFree` asks the simulation for an available outlet. These
  are consistent with Wegberg's connection checks. They don't imply that
  the mod's tank, pump or nozzle checks passed.
- `WgbSim.OnPreAction` (1490–1630) can skip an accepted cool or extinguish
  order. Look for `HasStrahlrohr` or `HasSchaumrohr`, height, inside versus
  outside, protected contents and the tank indexed by the hose source.
  Below 15 litres can cause a skip. The monitor path also checks
  `DUMMYpuempchen`. An extinguisher bypasses the ordinary nozzle checks.
- `WGB_Lib.PCmdSchaumLogik` (3521–3570) and `Use.useDunghacke`
  (1849–1865, 2231–2241) request `NoBurn` on fire children of bins,
  sacks or straw. [FireObject::SetMaterial](../src/script/generated/legacy_api_stubs.cpp)
  (29) does nothing. A separate `StopBurning` can still put the current
  fire out. The intended change in how the material burns is lost.
- [GetNumBurningObjects](../src/script/src/api/objects.cpp) counts burning
  parents in the supplied list. Wegberg separately maintains `burningID`
  and `countBurning` via fire callbacks. `CheckBurningObjects` revisits
  known IDs. It cannot discover a fire absent from that list.
  `werteEinsatz` (5205, 5356) adjusts a local number against the world
  count but still uses `countBurning` for the explicit refusal. Compare
  both numbers and check the separate smoke objects before attributing a
  refused return to an invisible fire.

## From dispatch to Mission_Spawn

On arrival `WgbSim` (4759–4782) creates `mDummy` with the incident ID
as user data. It writes the following values to **named fire children**
of `rmDummy`. All ten names occur in the local `missionDummy` prototype.

| Keys | Purpose |
|---|---|
| `fwFZ`, `rtwInd`, `nefInd`, `reserveIndex` | Vehicle count and fleet offsets |
| `modusEinsatz`, `schwierigkeit`, `weather`, `firstLG` | Mode, difficulty, weather and first response group |
| `fehlalarm`, `randomMode` | Cancellation or false alarm, variant including negative values for 18 and 19 |

[GetFireChild](../src/script/src/api/fire.cpp) resolves a named
[fire child](../src/sim/src/fire_queries.cpp) ignoring ASCII case.
[Actor user data](../src/script/src/api/objects.cpp) uses the parent and
child index to keep these integers separate. This fits the script if the
children are instantiated. An invalid child ignores writes and reads back
zero, which is also a valid general fire mode. If an incident changes
unexpectedly, compare the dispatch log with the `einsatzID`, `einsatzModus`
and `Zusatz` read by `Mission_Spawn` child 0 (1465–1488).

Child IDs in subsequent commands identify **steps**. At 2221–2227, mode 2
queues step 4, mode 5 queues 8 for a real alarm, and 7, 21 and 22 all
queue 7. Step 118 removes unused scene objects and disables triggers.
Reading those numbers as fresh dispatch modes gives the wrong callout.

### Other API results that affect the scene

| Script question | OE result | Consequence |
|---|---|---|
| Can the dispatcher draw the last index? | [Math::rand](../src/script/src/api/math.cpp) returns 0–32767. The mod scales by `RANDMAX + 1`. | The inclusive helper at `WGB_Mission` 671 can reach both bounds for the ranges here. |
| Which objects match a group? | [GetGameObjects(name)](../src/script/src/api/objects.cpp) uses the complete name and sorts by ID. `GetGameObjectsWithPrefix` ignores ASCII case and follows world slots. Both include hidden objects. | A suffix needs the prefix form. The first result need not be visible or be the correct type. |
| Is the scene still searchable after trigger deactivation? | [IsInTrigger](../src/sim/src/mission.cpp) checks a point against any matching polygon regardless of activation. `CollectObstaclesOnTrigger` uses the first matching polygon, overlap, visible objects and the requested kinds, sorted by ID. `IsCollidingWithTrigger` needs an active trigger and visible actor. | Point, obstacle and live collision queries can disagree, especially after step 118. |
| Does the vehicle or wreck have the required part? | [IsChildEnabled](../src/script/src/api/object_animation.cpp) uses script overrides, then prototype instantiation or a non-mesh vehicle child. Unknown children return false. `GetChildPosition` resolves a world position with overrides, or zero on a miss. | `Dach` and `dach` resolve alike. Testing only `x == 0` can also reject a genuine position. |
| Will the crew and vehicle filters pass? | [IsCommandable](../src/script/src/api/selection.cpp) honours explicit state and defaults to true for squad units. Selection belongs to the script player. [HasCommand](../src/script/src/api/commands.cpp) checks membership even when disabled. | A disabled command can still be a qualification, a radio status or a script flag. |
| Is the unit moving or inside? | [IsCurrentAction](../src/script/src/api/units.cpp) checks the front action, accepts `EActionFindPath` for a move and can also report a sustained attack. Car and house IDs are −1 outside. | The stopped-vehicle filter can exclude a unit with a move at the front of its queue even if it looks stationary. See the [house exit exception](#leaving-a-house). |
| Does the target reach the mission callback? | [Action parameters](../src/sim/src/mission.cpp) carry the object target in slots 0 and 3 for ordinary enter, turn and object attack actions. [The script bridge](../src/script/src/api/mission.cpp) copies these into the callback. | For point targets check the supplied position and the script's fallback before assuming an object exists. |
| Do strings match? | [StrFind](../src/script/src/api/strings.cpp) performs a case-sensitive substring search and returns null on a miss. `StrCompare` folds ASCII case when both strings start with `mod:`. | An equality check on two prototype paths can pass while a substring test on one fails. |

## Script and data oddities

These cases have explanations in the mod itself or need more evidence
before changing an engine query.

- **CO.** At `WGB_Mission` 1552 the comparison `100 > 40` is *inside*
  the random call. Mode 33 therefore draws 0 or 1. Mode 34 sets the leak
  unconditionally. At 5203 the attempted mode change for a leak in 13 or
  15 compares the mode to 33 and discards the result. Inspect the leak
  flag independently of the reported mode.
- **Household alarm 297.** `AHAlleeHRM` exists as a trigger but has no
  same-named placed object. The initial search (1987) and CO setup (2551)
  ask for an object by name. The detector routine (3649) can instead
  find an open house by proximity and trigger. This is a risk for the CO
  variant. The ordinary alarm may still work.
- **CO voice selection.** At `WgbSim` 1871 the arrival code looks up the
  exact name `DummyCO_`. Scene creation at `WGB_Mission` 2649 appends the
  house ID. OE won't find that suffixed object here. This particular check
  only affects whether to exclude voice 6.
- **Medical calls.** The carry-assist roll at 1362 has only two outcomes,
  two and three helpers. The four-helper branch is unreachable from that
  roll. The table comment also swaps 21 and 22 relative to the scenes.
- **Saw and axe.** `UseChainsaw` and `WGB_Lib` both register `saege` and
  `sound_aus`. One stores a sound ID on the caller's `saegeSound` child,
  the other on the target. Their axe timing and barn handling differ.
  [Command lookup](../src/script/src/legacy_host.cpp) prefers the first
  exact registration, then the first case-insensitive one. Which pair
  runs depends on load order.
- **Background civilians.** `Mission_Spawn` (1574) calls
  [HasObjectPath](../src/script/src/api/placement.cpp) with an empty
  string. OE looks for an empty path name. Only a null pointer matches
  any path. The intended filter is uncertain.

## Scope and evidence

The inputs were the installed [generated mission source](formats/pscript.md)
`WgbSim.script` and 34 command scripts, the German incident, equipment
and vehicle tables, the station and six incident maps, and referenced
prototypes. Script line numbers count physical lines in the unwrapped
source including `#line` directives. Other versions may differ.

- The [script survey](../tools/script_survey.py) identified about 359
  API spellings. Four stood out as stubs in the generated bindings.
  Besides the two mouse queries and material change, `System::Sleep` is
  a no-op in a startup object-count branch. This survey matches names,
  can conflate classes and overloads and does not prove implementation
  correctness. The detailed comparisons above cover scene decisions,
  equipment, callbacks and completion.
- The [map reader](../tools/e4m_survey.py) supplied object, liquid and
  trigger names. Each of the 472 candidates had a matching primary marker
  or trigger by scene type. The lookup included oil naming variants,
  numbered accident groups, alarm panels and chimneys. Flood calls had
  the drain and water layers 0–5. A name match doesn't establish that
  secondary targets, pathfinding, callback order or placement succeed.
- Equipment comparisons joined `Lang/de/equipxml.xml` and the 27
  `Fahrzeuge/equip_*.xml` tables to vehicle names and the
  [prototype trees](../tools/e4p_tree.py). The missing-flag count covers
  the four normal native pickup items. It excludes custom props, changing
  stock and the separate rescue-tool menu.
