# Behaviour assumptions in OpenEmery

This register tracks decisions that can change what a player sees or what a legacy script reads.
The middle column describes OpenEmery. The last column gives a way to check the original.
All distances are in world units unless labelled otherwise.

- **Checked** refers to a specific isolated comparison with the listed build.
- **Inferred** means a script, file, recording or recollection suggests the rule. Other interpretations remain possible.
- **Estimate** means we chose the number, threshold or formula. The broader behaviour may be confirmed.
- **Partial** means the engine substitutes a simpler result or ignores an input.
- **Open** means the original's answer is missing. **Choice** marks an intentional OpenEmery rule where matching internals is outside the goal.

The [source appendix](assumption-notes.md) indexes source comments and separately lists
[41 partial script calls](assumption-notes.md#partial-script-calls) from the runtime reporter.
Some notes overlap. This is a working-tree review, not a count of distinct bugs.
It covers explicit uncertainty and additional rules found by reading code and project research.
Untagged assumptions can remain. The initial review was based on source notes. Follow-up [911 measurements](legacy/behaviour.md#911-compatibility-measurements)
isolate individual operations. A full gameplay comparison is still pending.

## Remaining gameplay comparisons

1. **Mission progression.** Trace the callback sequence, cutscene timers and objective checks together.
   Compare the [isolated callback order](legacy/compatibility-checks.md#campaign-results-for-911) with a mission ending during Update.
2. **Patient state.** Sample both state APIs around 20% life and around zero, with and without a carrier.
   The [isolated state checks](legacy/behaviour.md#patient-state) cover grounded patients.
3. **Distance.** Use two fixed map markers. Compare travel time at a commanded speed with the first
   distance at which a shot is possible. Script movement and shooting use a factor of 50.
   The [911 checks](legacy/behaviour.md#movement-and-shooting-distances) isolate movement increments and gangster target selection. Verify actual travel and player-issued shots.
4. **Command dispatch.** Count checks and side effects per hover, click and queued action.
   Compare against the [individual dispatch traces](legacy/scripts.md#command-checks-in-911).
5. **Freeplay economy.** Compare two natural noons with a time jump, then repeat near the cap.
   The [911 samples](legacy/freeplay.md#noon-income-in-911) cover the local payout calculation.

Record the edition, mod, map, initial state, action and first divergent tick or frame.
Use independent scripts and observations as in [compatibility checks](legacy/compatibility-checks.md).
An OpenEmery regression test establishes what we implement. Confirmation of parity needs independent evidence.

## Campaign and callbacks

| Status | Current rule and evidence | Discriminating check |
|---|---|---|
| Partial | [Mission processing](../src/sim/src/mission.cpp) checks triggers before action callbacks and runs the countdown and named timers before Update and GetMissionState. | [911 campaign checks](legacy/compatibility-checks.md#campaign-results-for-911). End a mission during Update and compare remaining callbacks. |
| Inferred | [Intervals](legacy/compatibility-checks.md#named-timers) retain excess elapsed time. Due timers run in name order. A callback can cancel a later one or replace itself. | Create Z before A with equal deadlines. Cancel Z from A and restart A inside itself. |
| Partial | Game timers accumulate integer milliseconds. Physics timers sample whole seconds and catch up after pause. Cutscenes hold existing timers independently of manual pause. New timers run inside the scene. | [911 timers](legacy/compatibility-checks.md#named-timers). Check manual pause and name reuse across entry and exit. |
| Inferred | The default gates check all positive and any negative map conditions. [An absent objective](legacy/compatibility-checks.md#objectives) counts as accomplished during an active mission even though HasObjective is false. | Compare no objectives, a removed one and an incomplete one during and after a scene. Trigger a map failure independently. |
| Inferred | Live counter offsets such as injured and burning clear before the next Update. Cumulative totals and custom counters persist. A move can report both EActionMove and EActionFindPath. [Action parameter slots](../src/sim/src/mission.cpp) depend on action type. | Increment live and cumulative counters together. Log action codes, slots and target IDs on start, cancellation and completion. |
| Estimate | [PlayComment](../src/script/src/api/freeplay.cpp) sets a 70-tick flag. [Result comments](sim.md#missions-and-triggers) vary A/B at efficiency boundaries of 30, 50, 70 and 90 percent. | Poll short, long and queued clips. Repeat scores on either side of each boundary. |
| Partial | [Civilian trigger queries](../src/script/src/api/mission.cpp) filter injury and use vehicle type and transport count. [911](legacy/compatibility-checks.md#civilian-and-squad-queries) filters for injury when true and can count vehicles. | Compare hidden and carried civilians and an ambulance before and after loading. |
| Partial | [Mission interactions](campaign-actions.md) use named usable children. [Church debris](../src/server/src/session.cpp) gets an initial push to approximate missing deflections (the scene is data, `[[collapse]]` in `data/engine/OpenEmery/compat.toml`). | Compare overlapping children and record both pieces immediately after release. |

## Commands, queries and mod scripts

| Status | Current rule and evidence | Discriminating check |
|---|---|---|
| Inferred | [Command defaults](../src/script/include/oe/script/legacy_commands.hpp) start empty. Map placements use their saved commands, including empty lists. Spawns use prototype defaults. [911 checks](legacy/scripts.md#command-checks-in-911) cover priority ties and self activation. Group visibility, repeated checks, hover vetoes and deselection follow [script usage](legacy/scripts.md). | Give two commands equal priority. Log caller, target, child ID, modifiers and selection for hover, press, release and double-click. |
| Inferred | [Direct execution](../src/script/src/api/execute_command.cpp) skips possible and target checks. Queued positions use PushActionsWithPosition. [911 callback checks](legacy/scripts.md#command-checks-in-911) agree for the tested forms. A button can supply its caller's position and ask twice during one press. | Make the checks return false and count calls through each entry point. Include a KH button that changes state on its first check. |
| Open | [Selection](legacy/behaviour.md) has independent player ownership checks. Mixed groups with downed people and the role of the visibility threshold remain uncertain. [Hide](../src/script/src/api/selection.cpp) also affects picking and collision. | Repeat one click and a drag with an occluder, mixed casualties, two owners and a hidden target. |
| Inferred | Squad and police vehicle sets, bear and person types, and paramedic-with-patient detection use [prototype and role clues](../src/script/src/api/unit_kinds.cpp). The [911 question check](legacy/compatibility-checks.md#questioning-people) uses a separate flag tied to message availability. Map groups and personal overrides supply it. | Vary only the command list, role, carried patient or mission veto. |
| Inferred | [Range queries](../src/script/src/api/range_queries.cpp) use planar click distance, playable grid cells and footprint checks. Nearby collision candidates use bounding radii. Virtual areas use polygon centres. Water excludes shared car cells. Ground height can include a deck. | Stack targets vertically, click at a bridge edge, then try a narrow gap and a concave area. |
| Partial | [GetDestination](../src/script/src/api/object_queries.cpp) can fill the outputs and return false. Route end versus queued target is approximate. Hidden objects can be excluded from searches. | Queue two moves, block the first, hide the target and log the boolean separately from all coordinates. |
| Inferred | [Script strings](legacy/engine.md) assume legacy source encoding and C-style comparison and substring semantics. The preprocessor accepts KH's Object spelling. Missing text keys generally display literally, missing media titles stay blank. | Compare accented bytes, case, a missing substring, plain text and a missing clip title. |
| Open | [Mod workarounds](legacy/mod-hacks.md) use command names as flags, toggled children as locators and positions as shared data. Original replication of script globals and disabled child visibility are uncertain. [OpenEmery multiplayer](multiplayer.md) keeps authoritative scripts on the server. | Compare child coordinates before and after enabling and inspect the same state from two players. |

## Movement, vehicles and physics

| Status | Current rule and evidence | Discriminating check |
|---|---|---|
| Partial | [SetSpeed](sim.md#script-speeds) uses 50 world units per second per script unit. GetSpeed includes a person's gait and load even at rest. Vehicles report the configured maximum. [Shooting](../src/script/src/api/violence.cpp) uses 50. [Crowd ranges](../src/sim/src/crowds.cpp) and [physics](../src/sim/include/oe/sim/physics.hpp) use 100 units per metre. [glTF import](../src/codec/include/oe/codec/gltf/gltf.hpp) defaults to 50 units per metre. | [911](legacy/behaviour.md#movement-and-shooting-distances) uses 50 for two movement increments and 50 × range − 10 for gangster target selection. Check directional modifiers and vehicle speed while braking. Calibrate each API separately. |
| Open | **How long is a world unit?** No single answer in the engine. 50 to a metre: script speeds, shooting ranges, `Game::MetersToUnits` (911 movement steps, model sizes: a person is about 112 units tall). 62.5: the fire model's `metres_per_unit` 0.016, which water, hose and aerial distances share, and violence, damage and debris choices. 100: vehicle and object physics (so gravity is 1.6-2 times too strong), the free play NPC ranges in [crowds.cpp](../src/sim/src/crowds.cpp), and the values of the arrest and gangster rules. 65: lights and weather drawing. Each was chosen on its own; none was changed to agree. | Measure a known distance and a steady run in the original, then decide which systems to recalibrate, one at a time with a play test. |
| Measured | [Path queries](legacy/compatibility-checks.md#path-queries) distinguish projected positions, vertex indices and directional lane endpoints. | Check the frame when direction changes on a live ping-pong route. |
| Choice | [Navigation](sim.md) combines road, mesh and grid routes. Street width is inferred from lane centres. Intersection grouping, signal timing, fallback vehicle dynamics, local passing and parking rotation are tuned. | Compare lane centres, queues, arrival heading and recovery on the same blocked junction. |
| Partial | [Movement actions](../src/script/src/api/units.cpp) ignore the move boolean, turn float and final glide float. [911 position moves](legacy/scripts.md#command-checks-in-911) distinguish the boolean without a hose. Gliding goes straight through obstacles. | Vary one argument per run and compare collision, duration and completion. |
| Estimate | [Response rules](../src/sim/include/oe/sim/lights.hpp) drop the siren and cap speed at 60% within 2500 of route end. Automatic brake lights use 25% braking and hold 0.4 s. Blinkers look 1500 ahead for a 0.95-radian turn over 500 and hold 1.5 s. | Approach the same bend and stop at two speeds with and without scripted lights. |
| Choice | [Pickup](sim.md): a player's road unit on a clear road reaches its top speed in 0.55 s unless a script set its acceleration. | Time a unit from standing to a steady speed on an empty straight street. |
| Inferred | [Vehicle capacity](../src/script/src/api/vehicle_load.cpp) cannot shrink below occupancy unless forced. Stretcher teams prefer a rear special door, retain commands across model changes and can keep their patient aboard. | Shrink a full vehicle, board via different doors and compare commands after unloading. |
| Estimate | [Vehicle repair](sim.md#vehicle-repair) adds 2.5 energy per active tick. The original tick frequency is uncertain. [Carrying](../src/sim/src/orders.cpp) uses pickup reach 600, drop gap 80, pull reach 100 and trailing gap 60. [Crane and loading reach](../src/sim/include/oe/sim/world.hpp) is estimated at 1500. One load rides 60 above a flatbed or 220 above a crane. [Crane boom](sim.md#crane) speeds, angles, folding and sounds are chosen. [Crane positioning](campaign-actions.md) uses the vehicle footprint and an estimated boom extension. | Compare elapsed repair time at several starting energies. Attempt a second load. |
| Partial | [Rigid bodies](../src/sim/src/physics.cpp) approximate shape and mass. [Physics calls](../src/script/src/api/physics.cpp) expose body 0, ignore enable flags, infer floating from water below and use a 15 m burst at 15 m/s centrally for any explosion name. | Compare two presets, body indices, velocities after re-enable and airborne objects over water. |

## Casualties, rescue and policing

| Status | Current rule and evidence | Discriminating check |
|---|---|---|
| Inferred | [Casualties](sim.md#casualties) distinguish damage from direct assignment. Setting a standing person's health or life to zero alone does not down or kill them. Hidden accident victims wait without drain or bleeding. | Compare assignment and damage before and after a tick. Repeat hidden, indoors and aboard. |
| Partial | [911 patient checks](legacy/behaviour.md#patient-state) show a distinct coma state at nonpositive life on injury update. Both state queries agree. The ground countdown loses one point/s independent of injury drain. | Compare lifting at zero and the first update after unloading. |
| Choice | Treated patients stop losing health (maintainer). OpenEmery counts a treatment as having helped after its delay, or a script raising the life of a casualty inside a vehicle; keep-alive care does not count. | Interrupt a treatment before and after the delay and watch the life bar. Watch a BFERF patient during the ambulance's first wait. |
| Inferred | A vehicle a script made uncommandable (BFERF's treating ambulance) is not selectable by players and leaves their selections (maintainer for the ambulance; the general rule is assumed). | Click any other vehicle a mod has set uncommandable. |
| Estimate | [Contamination](sim.md#contamination): contact distance 125, one roll per tick, chemical never passes between people, 10 s of treatment restarted by each arrival, damage only while standing. `ContaminationRange` (10 m) of the free play parameters is read but unused. `Decontaminate` with 5, 6 or 7 (AUBMP, AUBWE) is refused. | Stand a clean person at 1, 2, 3 and 10 m from an atomic, a chemical and a biological case and time the infection. Time the DeconV bar with one person, then with a second boarding halfway. |
| Choice | Coughs come every 8 to 13 s per person, with the `cough` clip while idle. Icons sit above the head, the bar above the vehicle. | Watch one contaminated civilian for a minute; compare the bar's place, size and colour. |
| Estimate | Ground casualties have a reserve down to −30. Carried casualties die below zero. Treatment stops bleeding immediately and restarts its 3.5 s gain delay on interruption or healer change. Idle doctors look after 12 s within 150 by default. | Compare two drain rates, lifting at zero, healer swaps and idle doctors at distances 149 and 151. |
| Inferred | Casualty Heal follows the [911 dose checks](legacy/behaviour.md#patient-state). Standing treatment still tests for a health increase. Full life stabilises without standing. Doctor and paramedic eligibility depends on scripts. [Transport icons](legacy/behaviour.md) suggest thresholds but whether the original blocks loading remains open. | Try both vehicle types with a patient just below and above 90%. |
| Estimate | [Dog search](../src/sim/src/simulation_actions.cpp) seeks the nearest eligible grounded casualty within 4000. A whistle without a target calls a nearby free dog. Digging waits in place. | Put two dogs and two cases on opposite sides of a wall. Move one case outside range. |
| Estimate | [Police orders](../src/sim/src/orders.cpp) use follow reach 150 and replan distance 200, halt hold 0.5 s and evacuation radius 800 without a house. | Move the target mid-order. |
| Partial | Questioning draws a reply per question and uses the 50-update limit. Earlier clip completion and special gangster responses are missing. Only unowned witnesses receive a turn and wait. | Ask a witness twice and compare a gangster in LA mission 9. |
| Partial | Scouting uses the base adult sit-down duration and the same laptop delay for every model. It reveals interiors without a separate laptop object, stand-up sequence, scan effect or mine detection. | Compare the opening and closing times of a house before and after cancelling the command. |
| Inferred | [OpenDoor](legacy/open-houses.md) unlocks as it opens. The door distance approximation ignores off-centre hinges. [Police interactions](mission-police.md) use a 100-unit indoor tolerance. | Try a locked offset door and actors on opposite sides of a wall. |
| Estimate | [Gangster rules](../src/sim/include/oe/sim/gangsters.hpp) default to waiting without assigned behaviour. Scans every 0.25 s use sight 8000, melee 1500, guard radius 2000 and leash 400. Smart attackers back off below half health. Stones and molotovs use 10.5 and 20 s intervals. | Test an unassigned actor, both guards and a smart attacker with two targets. Cross each range and health boundary. |
| Inferred | [Combat](legacy/behaviour.md) subtracts resistance from each hit on a healthy person. Police vests inferred from shot resistance use the vest rules instead. [911 nonlethal person hits](legacy/behaviour.md#patient-state) subtract resistance per hit. Fight flags, projectile power, automatic vehicle fire and panic response are inferred. | Compare equal hits across resistance settings. Change only the fight flag, target or nearby civilian distance. |
| Choice | [Fleeing](../src/sim/src/behaviour.cpp) infers a danger from a nearby threat, then squad, then a point behind. Default flight seeks a safe grid position. Legacy mode can follow the assigned escape path. | Compare the first turn with an escape path pointing toward danger, then remove the path. |

## Water, air, equipment and fire

| Status | Current rule and evidence | Discriminating check |
|---|---|---|
| Estimate | [Launching](boat-launch.md) and [boat routing](boat-navigation.md) sample the liquid mesh at the hull centre. Routing can snap 600 from shore and needs 150 units of clearance under a bridge. | Launch on a slope, click progressively inland and pass under a narrow bridge with both vessel classes. |
| Estimate | [Buoyancy](sim.md#water-and-air) uses a single rigid body per object and fresh water density. Repeated floatage changes multiply. | Compare first liquid contact, floating state and sinking time for a light object and a train wagon. |
| Inferred | [Overlapping Diver sites](campaign-water.md) use map order. A [dive](campaign-water.md) checks submerged objects in the site at ascent. A grid-only map retains the occupied-wreck search within 250. Jump height and duration are estimates and the optional flag is ignored. | Reverse polygon order, swap near and far wrecks and repeat the same jump with both flags. |
| Estimate | [Aircraft](../src/sim/src/water_air.cpp) follow within 400. A lift needs a horizontal gap of at most 30 and takes about 3 s. Engineer drops take 2 s and use pedestrian terrain. [Landing](sim.md#water-and-air) tests four footprint angles with approximate collision checks. | Move away after first arrival, then return. Record repeat callbacks, facing and drop success on a blocked cell. |
| Partial | [Bridge and aircraft queries](../src/script/src/api/water_air.cpp) infer bridge identity and installation IDs. A bridge layer starts loaded. The helicopter sound query returns the rotor voice's handle (0 while silent), so scripts can set its volume. | Compare a named bridge with a laid one. Check rotor volume during the Mission 03 opening. |
| Estimate | [Ladders](../src/sim/include/oe/sim/ladder.hpp) take 4 s to install or retract, 6 s for basket travel and 2 s for bucket travel. Entry reach is 450 with a 30 s wait, installation reach 1500 and basket height 900. Ready means installed and idle. The base turns at 0.6 rad/s (`ladder.turn_speed`). A vehicle BasketDown with a Deinstall queued lets the person in the basket out at the front. | Queue entry during setup. Time out, retract twice and test a building just outside reach. |
| Inferred | [GetObjectsInRange](../src/script/src/api/objects.cpp) leaves out hidden vehicles and things (AUBMP shows crash cars one at a time) and returns hidden persons (BFERF finds the hidden person that holds a supply hose). | List a hidden person, vehicle and object in range. |
| Inferred | [Actor::GetID](../src/script/src/api/objects.cpp) of an object keeps its id after removal, so BFERF's traffic advisors end when their vehicle is despawned. | Note the id of an object, delete it and read the id again. |
| Estimate | [Hoses](../src/sim/include/oe/sim/simulation.hpp) stop a walk at 3000 straight-line units. A moving source can pull off a hose beyond 1.05 lengths if movement is enabled. [Play observation confirms](legacy/behaviour.md) normal drive blocking and retention after disconnection. Which equipment can board remains open. | Walk around an obstacle and straight out. Compare boarding with connected and loose hoses and a bag. |
| Estimate | [Fire spread](fire.md) uses squared heat falloff from source outer range to receiver inner radius, matching [911 candidate checks](fire.md#fire-checks-in-911). Script cooling values are 20 for a hose, 12.5 for an extinguisher and 25 for a cannon. A full hand line arrests local growth. Unclassified targets receive flow at the nearest burning point first. | Compare ignition time at fixed separations, then temperature change under one and two streams. |
| Checked | [Energy assignment](../src/sim/src/fire.cpp) preserves signed values and vehicle destruction state. Active counts include exhausted enabled children and use intact status for vehicles. | [911 checks](fire.md#fire-checks-in-911). Subsequent damage and callbacks need comparison. |
| Choice | [Fire parameters](../src/sim/include/oe/sim/fire.hpp) include provisional petrol, gas, fryer, explosion and person values. [Aircraft refill](fire.md) adds no extra delay on map exit. Pressure and nozzle models are gameplay approximations. | Compare time to re-dispatch and time to extinguish by material. Keep enhanced settings separate from legacy comparisons. |

## Freeplay, traffic and money

| Status | Current rule and evidence | Discriminating check |
|---|---|---|
| Inferred | [Clock and budget](sim.md#purchase) use 24 × TimeSpeedFactor until overridden. Natural noon crossings pay Earnings up to MaxBudget, even when zero. Existing excess stays. Pause and scripted jumps pay nothing. | [911](legacy/freeplay.md#noon-income-in-911) checks morning transitions and enforces even a zero cap. Compare jumps, pauses and session modes. |
| Inferred | [Purchases](sim.md#purchase) use BuyFactor and refund cost × SellFactor. Space and funds gate purchase. Task score changes sign with outcome. The initial endless display of 100 has no known data source. | Buy, deploy, recall and sell separately. Repeat with zero factors and record budget independently of points. |
| Inferred | [Event selection](../src/sim/src/freeplay.cpp) combines frequency weights, minimum gaps and idle forcing. Time blocks last until the next start and wrap at midnight. Selected event weights multiply by the block factor. Traffic intervals divide by it, with zero disabling spawns. | Use one eligible event and one spawn. Change the factor at midnight and compare idle and busy periods. |
| Inferred | [Spawn fields](formats/e4m.md) suggest vehicle/person type, enabled state, interval, speed and population limit. Some unflagged, unlinked secondary wrecks serve as scenery. Accident safety radii and casualty drain units are inferred. | Toggle one field per run, remove a spawned actor and repeat a crash with and without a linked casualty. |
| Estimate | Climate durations use seconds and weighted transitions. Cleanup checks unowned wrecks and bodies once per second after a random delay, with safety radii scaled by 62.5. Carried, occupied, loaded or towed objects stay. | Hold a unit at the radius through the deadline. Move it away and compare protected and unprotected objects. |
| Partial | [Incident models](sim.md) substitute fire and injury for earthquake damage, gas explosions for bombs, 30 s precipitation for hail, contamination types for disease and radiation, and timed outcomes for some window scenes. Snipers use longer range, getaway drivers can evade for 120 s and arsonists ignite nearby fuel periodically. | Isolate each event and record victims, targets, escalation, success, failure and closing clip. Compare the [event-by-event research](legacy/freeplay.md). |
| Inferred | Challenge abort compares rating against the rising hard limit plus the abort difference. The director stops while units and clock continue. The end text is ours. | Cross the threshold by one point, leave an open event and observe the next minute. |

## Presentation, audio and assets

| Status | Current rule and evidence | Discriminating check |
|---|---|---|
| Inferred | [HUD](legacy/ui.md) uses a stretched layout. Minimap extents follow the outer boundary box or full terrain. Equipment closure, mixed selection labels, dark seat icons, speed-sign variants, task reopening and missing translations remain partly inferred. | Capture two aspect ratios, map corners, a mixed selection, a full vehicle and two successive tasks. |
| Estimate | [Panel blink](../src/ui/src/panel.cpp) uses 0.5 s per colour. [Ticker](../src/ui/include/oe/ui/ticker.hpp) advances 75 layout units/s. [Supervisor](../src/ui/include/oe/ui/supervisor.hpp) queues clips and reopens when playback starts. Pause and collapsed display need comparison. | Count frames through pause, collapse and a second clip request. |
| Inferred | [Camera](../src/script/src/api/camera.cpp) assumes positive yaw counter-clockwise from +X, downward positive pitch, full range without limits and input lock during scripted moves. Cutscene return timing and several transition arguments are uncertain. | Rotate a quarter turn, interrupt a transition, request restoration and compare each player's input. |
| Estimate | [Lighting](presentation.md) keeps the sun fixed and infers night below half brightness in the sunlit gradient column. [Flash behaviour](legacy/vehicle-lights.md) interprets offset 1 as opposite phase, limit as a sine threshold, cap as a square pulse and tiny frequencies as steady. | Sample gradient crossings, lamp intensities and headlight state at a fixed camera and time step. |
| Inferred | [Scenery with headlight-type lamps](legacy/vehicle-lights.md) (runway markers, station floors, stages) lights up at night until a script switches it. | Place one such lamp on a map without scripts and compare noon with midnight. |
| Inferred | Work light actions map to helicopter searchlights in flight. Light IDs can affect attached parts. Invalid blinkers and TLT_NONE go dark. Damage masks, reflections, glass classification, burnt texture strength and liquid UV repeat are partly inferred. | Compare one attached lamp, damaged states, an invalid value and identical surfaces with changed alpha. |
| Estimate | [Animation mapping](legacy/animations.md) infers clip choice, kneeling, strike frames, right-hand attachment, restraint poses, one-shot interruption and injured-model swaps. [Script animation](../src/script/src/api/object_animation.cpp) ignores an uncertain interrupt flag. | Film the same action idle, moving and interrupted. Compare hand, contact frame, model and final pose. |
| Inferred | [Audio](../src/script/src/api/audio.cpp) uses volume 0–1, zero for failed playback, initial soundtrack intensity and silence on ambient stop. Detaching stops an attached sound. The fade estimate is 1.5 s. Rifle sample choice and audible range are uncertain. | Read handles with missing files, detach without stopping, vary distance and time the fade. |
| Partial | Hail uses snow particles. Some storm values only round-trip through scripts. Missing combat and fire recordings can use synthetic substitutes. Missing models can use boxes and box picking. | Compare script readback with visible weather and log unavailable assets separately. |
| Inferred | [Map and prototype interpretation](formats/README.md) includes terrain height, path and waiting-point types, child enablement, door locks, person roles, light polygons, decal order, texture channels and camera records. Editor defaults such as volume flags 0x30 reflect common samples. | Change one property in a disposable fixture, round-trip it and compare both the bytes and the in-game effect. |

## Maintaining the evidence

Keep individual field confidence in [format notes](formats/README.md), script-specific deductions in the
[base](legacy/scripts-base.md) and [BFERF](legacy/scripts-bferf.md) surveys, and the original observations
in [behaviour](legacy/behaviour.md). Older surveys also describe implementation status at the time of research.
Use current bindings and simulation code for present behaviour. For example, the
[freeplay bindings](../src/script/src/api/freeplay.cpp) establish the event ID and completion result,
while [the director](../src/sim/src/freeplay.cpp) determines how completion affects score.

When a rule changes, update the row, the source note and the relevant topic together. When a comparison settles
one part, record the observation, version and conditions there and keep only the unresolved part here.
The appendix is a snapshot. Refresh changed file links and the partial-call list when updating it.
