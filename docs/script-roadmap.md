# Roadmap: a complete legacy script API

Goal: every legacy script function the base game, BFERF and KH call acts on the real
simulation, so their scripts run unchanged (goal 1 in AGENTS.md). Progress is measured by
the stubs the scripts still call:

```
python3 -I tools/script_survey.py stubs "<game>/Data" [mod dir]
```

| Corpus | Called stubs (2026-12-15) |
|---|---|
| Base game | 483 |
| Base + BFERF | 541 |
| Base + KH | 553 |

**2026-12-21.** The base static survey reports 52 called stubs (previously 113).
The survey counts generated neutral stubs. The 1,406 names in
`legacy_api_implemented.txt` select handwritten bindings, including aliases and
partial behaviour. The dynamic `oe-tool scripts` survey counts only the functions
its calls exercise. Neither measure establishes gameplay compatibility.

**2026-12-23.** The base static survey reports 46 called stubs. The generator
reports 1,423 handwritten bindings and 234 neutral stubs across the entire API.
The [contamination rules](sim.md#contamination) cover resistance, exposure, spread,
moving sources and DekonP treatment. The emitter action still lacks particle
display. The blocked casualty check uses a bounds approximation.

**2026-12-24.** The static survey reports 40 called stubs in the base game, 41
with BFERF and 38 with the KH mod. The generator reports 1,452 implemented and
205 stub functions of 1,657 in 57 scopes. The same limits apply: a binding may be
partial.

### M5 verification (2026-12-21)

`oe-tool missions` ran each mounted campaign for 60 game seconds per entry.
Every entry remained running with 1,200 updates and no logged script errors.
The three uninstalled base add-on maps were skipped. These runs issue no orders
and establish neither mission completion nor correct video or HUD playback.
See [campaign checks](sim.md#campaign-checks) for the success gate.

| Corpus | Entries run | Scripts loaded | Neutral calls OK | Distinct stubs called |
|---|---|---:|---:|---:|
| Base | 20 missions and tutorial | 125/125 | 895/895 | 28 |
| BFERF v1.0.2 | BFE Tutorial and tutorial | 95/95 | 1,210/1,218 | 6 |
| KH | Freeplay placeholder and tutorial | 150/150 | 3,230/3,256 | 2 |
| FUBMP | Freeplay placeholder and tutorial | 143/143 | 2,879/2,905 | 2 |

`oe-tool scripts` reports failed calls even when the process exits successfully.
BFERF had seven remainders by zero and an undefined `Target` in
`ChangePA::CheckGroupVisibility`. KH and FUBMP each had 23 unresolved
`Adjust` calls, two remainders by zero and a null position query in
`AbortSetPylon`. Both copies of `FOXCMUtils.script` separate the helper's two parameters
with a semicolon. These are survey results with synthetic arguments.
Reproduce them in a live command before inferring gameplay impact.

**Freeplay integration checks.** BFERF's director, call starters, hose attack
and paramedic tests passed on Linux. In both BFERF and reference KH the arrest order ran
but left the suspect unarrested, so release and transport failed. Reference KH
(`c6a84e0`) also failed the equipment menu reset and getaway pursuit checks
(the target stayed at its starting point for 600 game seconds). This revision
lacks the [OECallout port](kh-plan.md) needed by three tests.
With a separate ported KH install the pre-reveal list test passed. The debug
panel test found 101 entries and failed the total object count check for call
2 (9,186 to 9,185). In call 721 the stolen car moved only 102 units before the
chase order was refused. These were the original failures before the fixes below.

The arrest tests now load station collision and place their synthetic actors
on walkable ground. The ported KH tests cover a one-for-one replacement for
call 2 with an isolated car and separately check that the full parking layout
only loses vehicles within 300 of the scene. The getaway can manoeuvre out
of parking spaces and avoid branching dead ends (see [pursuits](sim.md#pursuits)).

**Reproducing KH freeplay tests.** Set `OE_GAME_DIR` to the game installation
and `OE_KH_DIR` to the root of the KH port when running the script freeplay
harness. An explicit missing KH directory fails the test. Without the override
the harness still looks for `Kralovske Hradiste mod` next to BFERF. The port
tracks the owner of the equipment tab and calls `PushActionMoveFollow` for a
vehicle pursuit. The earlier reference scripts share the open tab across the
selection and order successive moves to fixed positions. The
`OECallout` scenarios also require the port. The override leaves codec tests
and the script survey's explicit directory arguments unchanged.

### Partial presentation bindings

`--log-stubs` reports individual limitations from `script_report.cpp`. The current
scope of the UI functions added for S6 is listed below. See also
[simulation presentation](sim.md#script-camera-and-sound).

| Calls | Current behaviour and limits |
|---|---|
| `ShowTutorialInstruction`, `CloseTutorialInstruction` | Keeps the latest text in the hint window. Ignores mode, x and y. A negative handle closes any instruction, otherwise only the latest handle closes it. No voice or positioned callout. |
| `ShowTutorialMessage`, `IsTutorialMessageOpen` | Timed player hint with a five-second fallback. A persistent instruction takes precedence. The query checks simulation time even if hidden. Optional sample audio is shared. |
| `ShowMap`, `HideMap`, `DisableMap` | Aliases for radar visibility and input. No separate map window. |
| `SetMission`, `ShowBriefing`, `HideBriefing` | Stores text and uses the same notice as `ShowNotice`. Hiding the briefing dismisses that notice. No independent briefing panel. |
| `ShowTips`, `OpenTips`, `HideTips` | Toggles the first pending objective hint. No tips browser. |
| `OpenObjectives`, `ShowObjectives`, `CloseObjectives`, `HideObjectives` | Opens the first messages tab or collapses the entire base window. Lock and keep-open flags affect that window. `EnableOpenCloseBaseWindow` clears both restrictions. |
| `OpenActionBar`, `UnlockActionButton`, `BlinkPopupMenuCommand` | Shows actions and opens the navigator. Unlock overrides HUD availability at indices 0–31 only. Server order checks still apply. Popup blinking targets the command grid. |
| `BlinkAmbulanceVehicle`, `BlinkObjectivesOpenCloseButton`, `IsTargetOkButtonBlinking` | Ambulance and fire share unit IDs. Objective blinking uses the navigator flag. The target query reads the requested blink flag, independent of visibility. Tutorial mode forces action blinking enabled. |
| `GetMousePos`, order queries and browser controls | Mouse values are drawable pixels, initially zero until the next report. Queries remember the last successful vehicle order and last targeted order per player. Crew count comes from the current vehicle page. Browser autohide handles outside clicks during tutorial mode. |
| `ShowMainMenu`, `UnlockExit`, tutorial overlays | Opens the viewer exit panel. Unlock allows it through the overlay. Both overlays capture input, only the visible one dims the screen. |
| `EditorScript::LoadDialog`, `SDialog` | Flat named controls, checkboxes and click events only. Edit fields show static captions. An unbound tool keeps control state without rendering. |
| `Weather` | Hail uses snow particles. Storm intensity, visibility and speed are stored for queries. Flash visibility and intensity drive the simulated storm. |
| Movies and cut scenes | Eight silent material clips per player. Full-screen playback uses the supervisor player and does not pause the server. Black bars have no fade. The start argument is ignored. |

Sirens (D-089: script sounds, ticker and hint texts, virtual-object collisions, rotation,
player, `HasObjectPath`) took them from 217 / 238 / 240 to **206 / 219 / 221**.

The free-play start of BFERF and KH (D-090: camera limits, unit groups, event and hint
texts, queued hiding, hiding lists) took them to **204 / 211 / 211**.

KH's call list (the camera scripts move and read, call titles) took them to **201 / 208 / 207**.

The water check (D-090: `GameObject::RemoveEquipment`, KH's "put equipment back") took them to
**200 / 207 / 206**.

The last police actions and pursuits (follow, scout, disappear, vehicle role, map paths of objects;
docs/sim.md "Pursuits") took them to **192 / 199 / 197**.

Of 1,361 bound functions 186 were real then; the ~620 stubs no script calls come last.

OpenEmery extensions for modders (data on objects, stores, tags, spatial queries, timers,
events): [script-extensions-plan.md](script-extensions-plan.md).

## Stages

Each stage ends with a number in the table above going down and something that runs.
Work is split into micro tasks (5–15 functions, one new `src/script/src/api/<topic>.cpp`
and one test file each) so several helper agents can work in parallel without conflicts.

| # | Stage | Contents | Done when | Status |
|---|---|---|---|---|
| S1 | Queries and plain state | Read or set what the world already has: unit kind tests (`Vehicle::IsPolice`…, `Person::IsDoctor`…), distances, names, speed, selection, hide/show, position, `Game::` queries (freeplay, multiplayer, time, ground height, selected objects, game strings), `GameObjectList::Contains*`, `Path`/`PathList`, `Math::`, `Input::`, `System::` strings, `ScriptSerializer` as a harmless no-op | ~150 called stubs gone | **done** (base 483 → 426 called stubs) |
| S2 | Command dispatch and object lifecycle | `PushActionExecuteCommand`, `Game::ExecuteCommand` (names without case), `Game::CreateObject/CreatePerson/CreateVehicle`, `RemoveGameObject`, `ChangePrototype/ChangeModel`, passengers and transports, `SetMaxPassengers`, idle/waiting/arrived states, `PushActionWait`-family helpers | BFERF's flag-command logic and stretcher/hospital run | **done** (stubs called: base 426 -> 388, BFERF 541 -> 424, Kralovske Hradiste 553 -> 434) |
| S3 | Missions and triggers | `Mission::` timers, counters, objectives, money, hints, comments, countdown; map triggers and virtual objects (`IsInTrigger`, `CollectObstacles*`, activate/deactivate), waiting points; mission callbacks fired by the sim (`OnTimer`, `OnTrigger`, `OnStartBurning`, `OnPersonInjured`, `OnSquadArrived`…, docs/legacy/scripts.md) | the 21 base missions start, advance and end | **partial**. The 20 base missions and tutorial run for 120 game seconds with no script errors. Boat waiting points and native map conditions are implemented. All 20 base missions also report success in accelerated [campaign scenarios](campaign.md); none has been verified by a full playthrough. |
| S4 | Police and civilians | Arrest chain (link, arrest, release, put in car), behaviours, fleeing, escape and standard paths, gangsters (shoot, fist fight, throw), halt, redirect car, roadblocks, persons inside open houses, dogs | base Arrest/DrawWeapon/Shoot and BFERF police run | **done** (arrest chain, persons and dogs, behaviours and fleeing, police orders, violence; stubs 388 -> 317 base, 424 -> 347 BFERF, 434 -> 353 Kralovske Hradiste) |
| S5 | Technical and special vehicles | Crane, towing (pull, load up), bridge install, landing stages, boats and diving, ladder basket, bucket, rope, engineers; vehicle lights (blue, head, brake, special, blinker, traffic lights); animations (`SetAnimation`, `HasAnimation`…); particles; physics calls | THW/technical commands of base and BFERF run | **done** (stubs the base scripts call: 317 -> 217; with BFERF 347 -> 238; with Kralovske Hradiste 353 -> 240) |
| S6 | Presentation | `Camera::`, `Audio::` (on `src/audio`), `Weather::`, `ScriptInterface::` (tutorial, notices, blinking buttons), `SDialog`, cut-scenes and black bars, videos | mission cut-scenes and tutorial play | **partial**. Camera and sound (D-110, D-111), cut-scene bars and input suppression, MPEG triggers, tutorial controls, notices, objectives, weather and editor dialog bindings. See sim.md for approximations. Checked the opening tutorial notice on Metal. Full playthrough and video checks remain. |
| S7 | Freeplay engine and editor | The base game's script-less freeplay events (`EFP*`, `Specs/fp_params_*.xml`), `Game::ShowEvent/SetEventFinished`; `EditorScript::` with M8 | base freeplay spawns events; BFERF freeplay plays | **partial**. Director, tasks, scoring, climate, accidents, breakdowns, crowds, earthquakes, lightning, pursuits, hostage scenes and other events. The traffic option preserves named objects. See sim.md “Freeplay” for outstanding scenarios. |
| S8 | Uncalled rest | Every remaining stub, real or a documented default | 0 stubs | planned |

**Order** (maintainer, 2026-12-15): freeplay first. After S2 come S4 and S5 (police,
civilians, technical vehicles) and the BFERF/KH part of S7, then S3 (campaign missions),
then S6 and S8.

Rules for every stage: what the original does is asked from the maintainer when unknown
(docs/legacy/behaviour.md), never guessed as fact; a choice is marked **likely** in the
docs. State changes go through sim commands (AGENTS.md).

## Maintainer answers (2026-12-15)

- Physics: Jolt Physics for rigid bodies (S5).
- A hidden object does not collide, burn or count by default; an optional OpenEmery
  argument may keep it simulated.

## Open questions for the maintainer

- Own save games through `ScriptSerializer` now, or a no-op until later?
