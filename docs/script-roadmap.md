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

Of 1,361 bound functions 186 were real then; the ~620 stubs no script calls come last.

## Stages

Each stage ends with a number in the table above going down and something that runs.
Work is split into micro tasks (5–15 functions, one new `src/script/src/api/<topic>.cpp`
and one test file each) so several helper agents can work in parallel without conflicts.

| # | Stage | Contents | Done when | Status |
|---|---|---|---|---|
| S1 | Queries and plain state | Read or set what the world already has: unit kind tests (`Vehicle::IsPolice`…, `Person::IsDoctor`…), distances, names, speed, selection, hide/show, position, `Game::` queries (freeplay, multiplayer, time, ground height, selected objects, game strings), `GameObjectList::Contains*`, `Path`/`PathList`, `Math::`, `Input::`, `System::` strings, `ScriptSerializer` as a harmless no-op | ~150 called stubs gone | **done** (base 483 → 426 called stubs) |
| S2 | Command dispatch and object lifecycle | `PushActionExecuteCommand`, `Game::ExecuteCommand` (names without case), `Game::CreateObject/CreatePerson/CreateVehicle`, `RemoveGameObject`, `ChangePrototype/ChangeModel`, passengers and transports, `SetMaxPassengers`, idle/waiting/arrived states, `PushActionWait`-family helpers | BFERF's flag-command logic and stretcher/hospital run | **done** (stubs called: base 426 -> 388, BFERF 541 -> 424, Kralovske Hradiste 553 -> 434) |
| S3 | Missions and triggers | `Mission::` timers, counters, objectives, money, hints, comments, countdown; map triggers and virtual objects (`IsInTrigger`, `CollectObstacles*`, activate/deactivate), waiting points; mission callbacks fired by the sim (`OnTimer`, `OnTrigger`, `OnStartBurning`, `OnPersonInjured`, `OnSquadArrived`…, docs/legacy/scripts.md) | the 21 base missions start, advance and end | planned |
| S4 | Police and civilians | Arrest chain (link, arrest, release, put in car), behaviours, fleeing, escape and standard paths, gangsters (shoot, fist fight, throw), halt, redirect car, roadblocks, persons inside open houses, dogs | base Arrest/DrawWeapon/Shoot and BFERF police run | in progress (arrest chain real) |
| S5 | Technical and special vehicles | Crane, towing (pull, load up), bridge install, landing stages, boats and diving, ladder basket, bucket, rope, engineers; vehicle lights (blue, head, brake, special, blinker, traffic lights); animations (`SetAnimation`, `HasAnimation`…); particles; physics calls | THW/technical commands of base and BFERF run | planned |
| S6 | Presentation | `Camera::`, `Audio::` (on `src/audio`), `Weather::`, `ScriptInterface::` (tutorial, notices, blinking buttons), `SDialog`, cut-scenes and black bars, videos | mission cut-scenes and tutorial play | planned |
| S7 | Freeplay engine and editor | The base game's script-less freeplay events (`EFP*`, `Specs/fp_params_*.xml`), `Game::ShowEvent/SetEventFinished`; `EditorScript::` with M8 | base freeplay spawns events; BFERF freeplay plays | planned |
| S8 | Uncalled rest | Every remaining stub, real or a documented default | 0 stubs | planned |

**Order** (maintainer, 2026-12-15): freeplay first. After S2 come S4 and S5 (police,
civilians, technical vehicles) and the BFERF/KH part of S7, then S3 (campaign missions),
then S6 and S8.

Rules for every stage: what the original does is asked from the maintainer when unknown
(docs/legacy/behaviour.md), never guessed as fact; a choice is marked **likely** in the
docs. State changes go through sim commands (AGENTS.md).

## Open questions for the maintainer (asked 2026-12-15, no answer yet)

- Physics (`ApplyForce`, `FreezePhysics`, `OnCollision`): a real rigid-body library, simple
  fakes, or later?
- Does a hidden object (`Hide`) still collide, burn or count for mission counters?
- Own save games through `ScriptSerializer` now, or a no-op until later?
