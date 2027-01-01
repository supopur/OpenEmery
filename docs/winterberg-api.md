# Winterberg 8.6 callouts and the OE legacy API

Read this alongside the [player actions and completion conditions](winterberg.md).
The investigation compares the installed Kahdeksas scripts, strings, maps
and prototypes with OE. The call numbers refer to `DOC_MISSION`. The
[headless checks](#winterberg-play-checks) exercise selected commands
and event lifecycles. Other player steps and original-engine behaviour
remain inferred.

| Symptom | First thing to check |
|---|---|
| Ordinary emergencies arrive but special calls are rare | [Return orders and the clock](#when-winterberg-draws-a-call), then the last open special event. |
| A tool is offered but the firefighter walks away or stays empty-handed | [Compartment lookup](#compartments-and-stock-bytes), then [the pickup action](#from-stock-to-the-crews-hands). |
| No cutting target at a scripted crash | [Which object won the name lookup](#trapped-patients). |
| Raid fails despite collecting the evidence | [The picked-up prop and its carrier](#raid-evidence). |
| Avalanche with no patients, or no boats in distress | [Path queries](#skiers-and-traffic) and [map contents](#which-map-is-running). |
| An alarm never fires or clears too easily | [Panel list lifetime and exact area name](#alarm-panels). |
| All the visible work is done but the event remains | Check hidden objects, carried people and the specific [finish predicate](winterberg.md#special-calls). |

## When Winterberg draws a call

There are two schedulers. In `Specs/fp_params_endless.xml` the director
has an initial wait of 15 seconds, minimum gap 30, idle threshold 5,
initial/idle boost 100000 and frequency factor 1.5. In
[`freeplay.cpp`](../src/sim/src/freeplay.cpp) the director still needs an
eligible event and a usable target. In `options.script`, `eplus` with
left Shift raises this factor by 0.2 and `eminus` with left Ctrl lowers
it by 0.2 down to zero.

For example, the Endless frequency for car theft is 50 per ten minutes
versus 2.5 for a road accident. These are inputs to separate rolls.
OE multiplies each by its time or weather factor, the global factor
and the tick duration divided by 600. During the initial or idle boost,
many rolls can pass together. OE tries candidates without replacement,
prefers a different type from the last task and can skip an unusable
scene. Active scenes, the opening limit and city chaos also gate new
calls. The numbers alone cannot predict the mix a player will see.

Winterberg's additional incidents use the following sequence.

1. The four `Scripts/Game/Mission` free-play and challenge scripts start
   `wem_init`. Single-player Endless queues it on the first object. In
   `wib_init.script`, `Game::IsCampaign()` (stubbed false) and
   `IsMission()` (active mission state) should both be false here.
   Check the `start` marker. The ordinary route schedules panel setup,
   `CoreInit` 0, `Fuhrpark_init` and `CoreInit` 1. The incomplete-map
   and campaign branches use different stages.
2. In `Scripts/Game/Command/kahdeksas_sydän.script` (core, lines 3330
   and 3395), the ordinary route binds `metronom` to `tenne`. On
   `freeplay` this is a horse. A valid host gets `CheckWTDInit` 0.
   The other stage mappings are 10 → 1 and 100 → 666. In
   `witchdoc_action.script` line 585 this sets the global polling host
   `Ehranger`, clears the initial campaign guard unless the argument is
   666, resets the special event ID to −1 and loads the weights.
3. **The only normal caller of `WitchDocAction` in the command scripts is
   `gohome_winterberg`** (core line 2864). It inserts the command on that
   host before checking whether the truck may leave. Even a rejected
   departure can schedule a check. Waiting on the map alone cannot
   advance this counter. Count actual executions, since orders can be
   replaced. The command can also run `MegaBass`, schedule ordinary
   train traffic on invocation 3 and every 100 thereafter, and queue
   `Fine` before testing the campaign guard.
4. `Game::GetTime(h,m,s)` reads time of day. The zero-argument form
   returns elapsed simulation seconds. The first call at **10:00 or later**
   sets a sticky warm-up flag. Only the next invocation can
   start counting down. From 07:00 at the default 0.2 × 24 game seconds
   per simulation second this takes 2,250 seconds (37½ minutes at 1×)
   unless the clock changes. See [setup](../src/sim/src/simulation_setup.cpp)
   and [queries](../src/script/src/api/game_queries.cpp). The mod's
   `uplus` can advance the hour. The Ctrl speed controls now read
   the simulation's speed through `Game::GetGameSpeed()` before doubling
   or halving it.
5. The special ID must be negative. Each eligible invocation decrements
   the initial 115 and compares a roll of 2–101 **strictly greater**
   than the remainder. The earliest possible draw is the **15th eligible
   invocation** after warm-up. Subsequent branches reset the threshold
   differently. A negative threshold saves a blocked draw for retry,
   with a countdown of 20. Child 100 bypasses the warm-up, open-event
   and threshold checks. Normal returns supply 0.
6. A draw creates a local `FogOfDoc` marker. A successful builder usually
   calls `Game::ShowEvent` and schedules `CheckWitchDoc` on the global
   host. Unfinished checks queue another poll after seven seconds.
   There is no general deadline. An unresolved ID can suppress every
   subsequent special draw. Alarm panels have their own closing path.

### Weights and gates

- `Specs/wb_parm.xml` defines 100–114 with a sum of 94. The loop
  includes **index 15** as well. `Game::GetGameString` reports false for
  missing `DOC_MISSION115` and copies the key. With a tracked two-byte
  writable literal this gives `DO`. The script ignores the boolean,
  subtracts 48 from the first byte even for a letter and tests only the
  second for a digit. In the installed mod the `Mission` log confirms
  cumulative 94 at index 14 and 114 at index 15. The explicit idle
  allowance adds 20, giving 134. See [literal capacity](../src/script/src/legacy_host.cpp).
  Changing the API's general missing-key behaviour would affect other
  mods that rely on the returned boolean or key.

- `waehle_einsatz` draws from 1 through that total. The comparisons are
  strict less-than and stop at index 14. The first nominal weight 10
  therefore gets nine draws. **94 and up select nothing**, resetting
  the threshold to 1. These are draw ranges, not observed frequencies.
- `Mission::GetMoneyLeft()` reads budget. Event score is separate.
  Endless starts at zero with earnings of one at noon. Check rewards
  and `AddMoney` too. At budget ≤1, rolls 38–42 fall through the three
  expensive branches to **108** and its injury gate.
- [Mission counters](../src/sim/src/mission.cpp) are global. `Injured Persons`
  includes injured bodies, carried patients, occupants of visible
  buildings and people in visible vehicles. It excludes animals and
  staged hidden casualties.
  `Burning Objects` counts props only. Burning buildings and vehicles
  need separate counts. This distinction affects 100, 102, 105–109 and
  the end of 107.
- For 109 a stray empty statement after the condition queues the robbery
  even if the limits fail. The outer cleanup then removes the marker.
  For 113 the builder itself has a constant false guard and the caller
  removes the marker. These are in the script.

### Event and object lifetime

[`Game::ShowEvent`](../src/script/src/api/freeplay.cpp) gives a positive
ID on success, **0** on failure. Zero would also block the normal negative-ID
gate. `SetEventFinished` returns false for nonpositive or unknown IDs.
The script resets its variable even if that call fails. Script events
have no director target, so the director's target-based completion and
open-call limit skip them. Both kinds can still affect the same city
through casualties, damage and fires.

Named [object lists](../src/script/src/api/objects.cpp) and
[person and vehicle lists](../src/script/src/api/units.cpp) can include
hidden objects. Exact names and prefixes use different queries. Hiding,
boarding, picking up or towing something can leave its ID valid and
its name searchable. Deleting it invalidates the handle. This fits the
explicit hidden check for 106 but is important for 100, 101, 102, 103,
104, 105, 108, 109, 111 and 114. Log the remaining IDs and their names
after unloading and hospital handover.

## Which map is running

[`session.cpp`](../src/server/src/session.cpp) uses the logical filename.
`freeplay*` starts the free-play script. In multiplayer, `multiplayer.e4m`
maps to `mp_freeplay`. Opening `dfreeplay.e4m`, `winterberg_sommer.e4m`
or `winterberg_winter.e4m` directly under those names misses that startup
branch. Endless Deluxe selection looks for `_d.`. Challenge chooses
the plain or MP challenge file, never `fp_params_challenge_d.xml` in this
branch. The mod supplies no MP challenge file. VFS fallback can supply
other files. The counts below describe the installed maps as stored.

| Marker or path | freeplay / sommer | multiplayer / winter | dfreeplay |
|---|---|---|---|
| `start` | present | present | absent |
| Points on `traffic_car01`, `02`, `03` | 28, 72, 32 | 28, 72, 32 | 45, 25, 14 |
| Rail paths, both stop markers present | gleis1, gleis2 | gleis1, gleis2 | gleis3, gleis4 |
| `wintersport` | spawn and 82-point path | same | absent |
| `wib_baum*` / `wt_bomb` | 3 / 5 | 3 / 5 | 46 / 4 |
| `aqua` areas / drowning paths | 5 / 0 | 6 / 2 in MP, 7 / 2 in winter | 0 / 0 |
| `Air_Berlin` | 26 | 26 | 0 |
| Alarm vehicles | 49 | 50 | 21 |
| `flussfisch` points | absent | absent | 32 |

The 26 aircraft scene actors are one open house, 15 objects, six people
and four vehicles. Both vessel types use `flussfisch`. Call 114 needs
more than four points and a usable position with nonzero x and y. It
can draw on the default map but cannot place its ship there.

For ordinary calls, all five maps lack the named `shop` and `bank` open
houses and `carescapepath*` routes sought by OE. A scripted robbery can
still use another house. `hostages` has one site on freeplay and 11 on
multiplayer and winter. A hostage site alone cannot route a demanded
getaway car. Default freeplay has eight `stolencar` vehicles, seven
`carthief*` paths, eight foot escape paths, five window markers, one
track approach and six `ebox*` objects. These counts establish only
placement. Check eligible residents, compatible thief prototypes and
routes in [theft](../src/sim/src/freeplay_theft.cpp),
[hostages](../src/sim/src/freeplay_hostages.cpp) and
[rescues](../src/sim/src/freeplay_rescues.cpp).

## Calls where the API changes the outcome

### Trapped patients

**100, some extra wrecks.** `random_vu_do` creates the vehicle with
a numbered `WitchDc` name. `disaster::Person_insFz` (line 2258) creates
a person with **the same name**, calls `SetEnclosedPerson(name)` and
only injures the person on success. The
[vehicle binding](../src/script/src/api/vehicle_load.cpp) now searches
all matching names for an available person. Previously the first match
was the car, so the script could leave a healthy person in the scene
and the car was never a cutting target. Check `HasEnclosedPerson()`
and look for `VU Objects left` once the count drops to one. Some rolls
deliberately create no trapped person. A [director wreck](winterberg.md#road-accident-layouts)
has its own occupant lookup.

### Raid evidence

**111.** The raid creates one recoverable `beweis` prop. Use an
empty-handed officer with `DrawWeapon` and `PickUp` before the last
suspect disappears. On pickup, [orders.cpp](../src/sim/src/orders.cpp)
hides the prop and adds its ID to the mover's `carried_objects`.
[`GetCarriedObjects`](../src/script/src/api/police.cpp) can see it.
[`GameObject::IsCarried`](../src/script/src/api/persons.cpp) now consults
the carrier's load as well as a carried person's state. The prop remains
in the exact-name list. Dropping it before the check loses the raid.
An empty evidence list passes.

### Skiers and traffic

**107.** [`Game::CollectObstaclesOnPath`](../src/script/src/api/paths_math.cpp)
now returns visible objects whose horizontal bounding circles touch the
path centre line. Each appears once in map order, even at a bend.
This is an approximation. It also affects station traffic and `MegaBass`.
Previously the avalanche was announced with no skiers injured by the
script. Case 26 still waits on unrelated patients in play.

On default free play, six injured people start inside the hidden
`Air_Berlin` building. OE used to include them in the city injury
total, blocking the draw as well as completion. The [presence
check](../src/sim/include/oe/sim/person_presence.hpp) now excludes
these hidden occupants from injury counts, health updates and the
free-play rating while their building is hidden. Occupants hidden by
the roof of a visible building still count. This distinction also
affects other calls with a citywide injury limit.

The `wintersport` spawn and its path share a name. The script disables
index 1, uses its position for the event and restarts index 0. A
[`SpawnPoint`](../src/script/src/api/objects.cpp) constructed from a
path can now resolve a unique matching emitter. `SetFoundByDog` uses
the script's hidden flag. A searching dog prefers these casualties
and clears the flag when it reaches them.

**104 and 114.** In [persons.cpp](../src/script/src/api/persons.cpp),
`IsDrowning()` and `Game::ExistsDrowningPerson()` both accept the role
or a current animation containing `drown`. This lets the boat's
`CheckPossible` see a person staged with `drown1` in 104. The general
mission counter still counts the role only. For 114, placing scattered
patients near water alone proves neither predicate.

### Alarm panels

**110 and spontaneous alarms.** `BMAChange` in `options.script` looks
for the prototype name `Brandmelder`. The inspected `bma.e4p` has name
`bma` and task type 100. A zero replacement count can coexist with
working vehicle panels. `wt_bma_init` builds a range-filtered
`VehicleList` for that type and copies it into global `bmalist`.

- [The bridge](../src/script/src/api/bridge.cpp) uses a 4,096-slot ring.
  At each wrap it now skips snapshots held by scalar list globals of
  loaded scripts. This preserves `bmalist` and `khparken`. A fresh
  query for role 100 can be empty because `wt_bma_scharf` changes the
  role to `VT_NOSQUAD`. Refreshing the query would lose those panels.
  The script still assumes a nonempty initial list at line 892.
- The panel named `814 Supermarkt Lager ` has an extra trailing space.
  On dfreeplay, ` 403 Umspannung 01` has an extra leading space. Legacy
  fire and obstacle queries try the exact virtual area first, then
  strip outer whitespace on a miss. Hidden actors are still excluded
  from the obstacle scan. An empty result can allow immediate acknowledgment.
- OE approximates `OpenHouse::SetDoorCollision` on a closed door with
  the entry lock. Opening or forcing the door clears it. There is no
  independent swinging door collision shape.

### Other consequential returns

| Call or command | What OE supplies and why it matters |
|---|---|
| `GetOrientedBBoxPoint` | Eight estimated corners in world space. Vehicle footprint or a square from the map radius, height from map radii where available. Check beds, roof drops, equipment and gate approaches. |
| `IsVictim`, `PushActionCheckVictim` | Shot casualties qualify. `FLAG_SOSI` and the `leiche` prefix provide script overrides. The examination waits the requested time before `WDMsg`, with no forensic simulation. |
| `GetContainerObjectID`, `ShootOutOfGetawayCar` | Vehicle, house or carrier ID, otherwise zero for the ASF crew filter. An armed car uses the requested primary target and range for automatic fire while moving. |
| `GetUserData`, `GetBurningStatus` | Signed data preserves negative police codes. Normal, half and full burn values 1, 2 and 4 fit the bomb's greater-than-one check. |
| `GetNumActions`, `IsCurrentAction` | Queue length and front action. OE maps repair to `EActionRepair` and use to `EActionUse`. In `gefahrgut.script`, `ggv_check` waits on action counts and sometimes repair. A false repair test alone cannot establish successful repair or disarming. Check the final hazard code. |

## From stock to the crew's hands

Winterberg has its own inventory. A green check in one part of this
sequence cannot tell the player whether the next action succeeded.

1. `fz_erstellen` reads `MPFZG1001` through `1109` in `Specs/wibmap.xml`.
   Use the **value modulo 1000**, then add 1000 for the suffix of
   `FZKEN`, `FZPRO`, `FZLAD` and `FZROL` in `Specs/wib_fz.xml`.
   The row number is a separate index. Runtime `fzid` takes name byte
   11 minus 32 and adds 256 if negative. This is why a crew member
   sharing the vehicle name can query its stock.
2. Core `fz_beladen` (line 8443) loads 25 positions. Ordinary stock
   uses the character code minus 48. `has_equip` checks a valid index
   and positive stock. `take_equip` decrements before the physical
   pickup can succeed. There is no automatic refund on a failed move
   or action. `put_equip` returns items. A station reload processes
   every slot. The return order refreshes selected `FZLADFIX` slots
   even before departure checks. The Winterberg locker starts with
   25, 12 and 8 in slots 0, 3 and 21 and 1000 elsewhere. A depleted
   locker can cause a `rufe_ssw` supply request.
3. Core line 547 sets mutable flags, including extinguisher on all
   vehicles and axe, shears, hose and saw on firefighting vehicles.
   [Order restrictions](../src/script/src/legacy_command_dispatch.cpp)
   and `IsFlagSet` read the live flags. Script checks can then reject a
   request on stock, caller state or target type.
4. `rollo_go` queues movement. [`PushActionGetEquipment`](../src/script/src/api/equipment.cpp)
   returns **void**. Inspect `GetEquipment()` after the queue runs.
   [The simulation](../src/sim/src/equipment.cpp) needs a valid source,
   a single equipment bit and horizontal reach within 250 units plus
   half the larger vehicle dimension. A configured vehicle stock cap
   is another check. Success replaces the held item and disconnects
   any previous hose. `IsEquipped()` means any nonzero item.
5. For pumps, distinguish holding a hose from connecting it.
   `GetFirehoseID()` returns zero for no connection. On foot,
   `GetEnteredCarID()` returns −1. `IsConnectorFree()` checks a real
   connector. `FwGeraete` can build a helper if none is free.
   Check `ma_pumpe` and `wama` as well. `Schnellangriff` tests
   `IsChildEnabled("pumpe")` on the **caller**. A person sharing the
   truck's stock key need not have that child.

### Stock positions and deployed equipment

| Zero-based position | Use inferred from command sites |
|---|---|
| 0, 1, 2 | Breathing apparatus, chemical protection, diver. These switch personnel or clothing. |
| 3, 5, 6 | Hose, shears, chainsaw. Check the corresponding native item after pickup. |
| 4 | Tank for a firefighting vehicle with `pumpe`. Subtract 64, wrap a negative result by 256, multiply by 100. |
| 7, 8 | B nozzle and special nozzle. Check hose and user data (111 or 118). |
| 10–15 | Distributor, monitor, portable pump, cones, lighting, quick attack. |
| 16, 17 | `GetGZ` and `GetMM`. Tent withdrawal also uses 17. |
| 19, 20 | Sealing and jump pad. Check both sites for the jump pad, since another check uses 19. |
| 22, 24 | Fan and lifting bags. |

For deployed equipment follow `FwGeraet_raus` → `geraet_entnehmen` →
`Geraet_setzen` → `Geraet_weg` / `geraet_einladen` in `FwGeraete.script`
and core. Withdrawal usually takes child number plus 10, with 8 → 17,
16 → 24 and 13 or 23 bypassing withdrawal. Failure clears user data
and replaces the recipient's queue. Success uses 100 or 200 plus the
working child code. The latter depends on `CheckTarget` setting
`nur_entnahme`. [Queued command execution](../src/script/src/api/execute_command.cpp)
can intentionally skip that method when its last argument is false.
A hose, technical case, TV camera or laptop can stand in for a tool
before placement. Check the user data and spawned object too.

One likely script-side failure is sealing in `Geraet_setzen` case 9.
The script constructs `fz` from the target but calls `ggv_check` on a
different, default-constructed vehicle `v` and passes that to `ggv_dicht`.
The repair itself targets the real object. Check both IDs if repair
plays but the leak persists.

### Compartments and stock bytes

**Check this first when several different tools fail on one truck.**
The only `FZROL` entry in the installed vehicle table is `FZROL1042`
for **8485**. Its prototype has G1, G2, G3, G4 and G9. Slot 3 maps
to G4, slot 6 to G2. **8486** uses the same prototype without that
row. This pair helps separate routing from vehicle geometry.

On lookup failure `Game::GetGameString` copies the key and returns false.
Core `fzlocal::xmlval` then substitutes `ende`. `fz_beladen` still reads
25 positions. `rollo_go` (line 7422) expects a leading **F** to select
generic equipment or rear doors, `schnella` or no move depending on
the slot. Otherwise it constructs **G** plus the slot character and
queues `grollo`. The missing-row substitution does not start with F
and is too short. Values beyond its end are unreliable. Even a literal
G0 is absent on 8485. In a queued command, if a named child is absent
and the caller has a pending pickup from this vehicle,
[`GetChildPosition`](../src/script/src/api/object_animation.cpp) falls
back to the normal equipment door for that caller. Existing children
retain their positions. Unrelated failed lookups still return zero.
See the `Fz Ladeverteilung` and `GO ROLLO` log entries.

Sixteen fleet entries have 24-character loads for 25 slots. Examine
slot 24 separately. Four others have non-ASCII tank characters
(1491 and 2491 use `¤`, 2261 and 2262 use `®`). Both take two UTF-8
bytes. If copied directly through the 25-byte interface the tank
value changes, later slots shift and the last byte is lost. Verify the
actual returned bytes before inferring a broken inventory. All four
lack their local parking name on default freeplay.

### Fleet comparison

The survey covered **all 109 fleet entries**. For slots 3, 5 and 6 there
are **nine positive stock values across eight entries** without the
matching prototype bit, even including equipment flags from referenced
children regardless of initial visibility. This is a conservative
comparison. Only the trucks listed in the play checks were exercised.

| Fleet value | Radio ID | Prototype stem | Stock missing from flags | Default map |
|---|---|---|---|---|
| 156019 | 8422 | LF_8_Zuechen | 1 shears, 1 saw | Neighbour |
| 151020 | gtlfbb | gtlf_berleburg | 1 saw | Neighbour |
| 170047 | 8484 | tsfw8484 | 1 shears | Neighbour |
| 172081 | 5641 | Brilon/5641 | 30 hoses (`N` minus 48) | Neighbour |
| 1118 | 1511 | unimog | 2 hoses | Parking name absent |
| 1123 | 1331 | dlk_reserve | 1 hose | Parking name absent |
| 2134 | 2441 | TLF_Wtbg_alt | 1 shears | Parking name absent |
| 1117 | 1241 | gtlf_berleburg | 1 saw | Parking name absent |

Since `c081fd7e`, server-side scripted pickups can use the mod's
inventory even when a prototype bit is missing. Ordinary orders retain
the prototype and active child check. Movement, stock, caller and
target checks still matter. The nine differences alone cannot explain
a failed scripted pickup on current builds.

Use **8431** and **8442** as controls. Both have four hoses, one set of
shears and two saws with all three bits. Other flag differences deserve
separate checks. Fourteen firefighting entries lack the prototype axe
bit (including 8421, 8485 and 8486). `GetAxe` has no corresponding
Winterberg stock check. Across the whole fleet 44 entries lack the
extinguisher bit. The police MTW BWT5 lacks both roadblock and flash
grenade bits. These counts include vehicles a player may never target.

## Winterberg play checks

A headless run loaded the installed Kahdeksas 8.6 `freeplay.e4m`,
collision data and command scripts. It ran startup with the ordinary
director off and invoked selected special calls directly. The mod and
its data were unchanged. The run checked simulation state after queued
actions and the final task state after each retry.

| Check | Observed outcome |
|---|---|
| Equipment | Before the compartment fix, all three orders on 8431 sent the firefighter towards the origin empty-handed. After it, all nine orders put the right tool in hand. Shears and saw on 8422, shears, hose and saw on 8431, hose and saw on both 8485 and 8486. |
| Crash (100) | The first roll had no trapped patient. The second had three injured occupants in same-name wrecks. A firefighter equipped from 8431 ran `UseShears` and freed the first patient, who remained injured. Both events completed after scene clearance. |
| Avalanche (107) | A person placed on the ski path was injured, the event appeared at the slope and the spawn stopped. After the patient was removed the count fell to zero, the event closed and the spawn resumed. All six hidden aircraft casualties stayed on the map. |
| Alarm (110) | A separate global vehicle list retained its size through 12,500 unrelated list allocations. `wt_bma` marked a panel and `wt_bma_quittung` closed the alarm. |
| Raid (111) | A police officer ran `PickUp` on the evidence. The prop reported the officer as carrier. The raid succeeded after removal of the suspects. |
| Bomb (112) | The event opened and completed after removal of the bomb. |

All six events completed with no reported script errors. The run placed
trucks and crew for the checks, moved the firefighter to the wreck door and
used simulation commands to remove patients, suspects, wrecks and the
bomb. It did not test natural dispatch timing, a full journey to the
scene, hospital handover, arrest, towing or disarming. The [generic
regressions](../tests/script/test_legacy_commands.cpp) also cover dog
search, dropping evidence, drowning by animation, list reuse and
hidden buildings independently of mod data.

## Reproducing the investigation

- Use the installed `mods/Kahdeksas` folder read-only. Compare
  `Specs/fp_params*.xml`, `wb_parm.xml`, `wib_AAO.xml`, `wibmap.xml`
  and `wib_fz.xml` with the command sites. Follow `ShowEvent` and
  `SetEventFinished` in both directions. Check how queued commands
  are inserted and which object owns them.
- [The map survey](../tools/e4m_survey.py) reads actor names, types,
  paths and placed objects. Preserve whitespace when matching panels.
  For the fleet, resolve each `FZPRO` under `Prototypes/Vehicles` with
  mod precedence and case-insensitive paths. Use
  [the prototype reader](../tools/light_survey.py) on it and its child
  references. Compare positive slot counts with flag bits 19, 17 and
  18 respectively for hose, shears and saw.
- For a play check, use `oe-viewer --sim --log-orders --log-stubs --log-all-calls`
  with the game directory, mod directory and `mod:Maps/freeplay.e4m`.
  Record the build and map. Look for `WTD Init`, the last weight,
  `WTD Init Ende`, then `WitchDoc Events ausloesen` on returns. Match
  each `ShowEvent` to the owning command and the later finish call.
  A call in the log only proves invocation. Inspect state after actions
  run. Use the same caller and destination when comparing trucks.
