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
| S3 | Missions and triggers | `Mission::` timers, counters, objectives, money, hints, comments, countdown; map triggers and virtual objects (`IsInTrigger`, `CollectObstacles*`, activate/deactivate), waiting points; mission callbacks fired by the sim (`OnTimer`, `OnTrigger`, `OnStartBurning`, `OnPersonInjured`, `OnSquadArrived`…, docs/legacy/scripts.md) | the 21 base missions start, advance and end | **partial** (2026-12-17: built and tested on macOS; `oe-tool scripts` starts the 20 base missions and the tutorial on their maps and runs each for 60 game seconds with no script errors (`Start`, `Update`, timers, triggers, action, command and event callbacks); stubs 192 -> 157 base, 198 -> 160 BFERF, 196 -> 158 Kralovske Hradiste. Not checked: that each mission can be played to its end. Waiting points, cut-scene drawing and the camera, sound and interface calls the missions use are open, sim.md "Missions and triggers") |
| S4 | Police and civilians | Arrest chain (link, arrest, release, put in car), behaviours, fleeing, escape and standard paths, gangsters (shoot, fist fight, throw), halt, redirect car, roadblocks, persons inside open houses, dogs | base Arrest/DrawWeapon/Shoot and BFERF police run | **done** (arrest chain, persons and dogs, behaviours and fleeing, police orders, violence; stubs 388 -> 317 base, 424 -> 347 BFERF, 434 -> 353 Kralovske Hradiste) |
| S5 | Technical and special vehicles | Crane, towing (pull, load up), bridge install, landing stages, boats and diving, ladder basket, bucket, rope, engineers; vehicle lights (blue, head, brake, special, blinker, traffic lights); animations (`SetAnimation`, `HasAnimation`…); particles; physics calls | THW/technical commands of base and BFERF run | **done** (stubs the base scripts call: 317 -> 217; with BFERF 347 -> 238; with Kralovske Hradiste 353 -> 240) |
| S6 | Presentation | `Camera::`, `Audio::` (on `src/audio`), `Weather::`, `ScriptInterface::` (tutorial, notices, blinking buttons), `SDialog`, cut-scenes and black bars, videos | mission cut-scenes and tutorial play | **partial** (script camera and script sound only, 2026-12-17, D-110, D-111: per-player cameras with `OECamera`, mission-end sound; `Camera::` moves by name or pose, follow, look at, turn, shake, locks and pitch limits, `OnCameraTransitionFinished`, `Mission::EndCutScene` restore; `Audio::PlaySoundtrack/SetMusicLevel/StopSoundtrack/GetMusicLevel`, ambient volumes; called stubs base 157→138, BFERF 160→139, KH 158→134; `Weather::`, `ScriptInterface::`, `SDialog`, drawing black bars, cut-scene interface hiding and videos remain) |
| S7 | Freeplay engine and editor | The base game's script-less freeplay events (`EFP*`, `Specs/fp_params_*.xml`), `Game::ShowEvent/SetEventFinished`; `EditorScript::` with M8 | base freeplay spawns events; BFERF freeplay plays | **partial** (built and tested on Windows 2026-12-16: parameter loader, director with deterministic RNG, active events and score replicated, `Game::ShowEvent/SetEventFinished`, `Get/SetGlobalEventFrequencyFactor`; the director only injures, ignites, contaminates or sets a civilian fleeing, at that stage. Later work added gangsters, crowds and prepared traffic accidents with extraction, transport and recovery; `<timezones>`, `<cleanup>` of wrecks and bodies, `<climate>` as replicated state and the challenge end built and tested on macOS 2026-12-17, D-109; no script API changed, so called stubs stay base 157, BFERF 160, KH 158; drawing the weather, the specialized events and `EditorScript::` remain) |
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
