# Plan: Kralovske Hradiste (KH) as OpenEmery's bleeding-edge mod

Status: **plan**; only part of step 0 is done ("Progress" in section 4). Written 2026-12-16 from
research alone; later changes to KH are listed under "Progress".

Project decision (2026-12-16): **KH is OpenEmery's bleeding-edge mod.** It is the
project's own mod and is actively developed again. Its bugs may and should be fixed, its logic
changed, and new callouts and commands added, using the OpenEmery APIs (`OEData`, `OETags`,
`OEQuery`, `OETimer`, `OEEvent`: [script-extensions-plan.md](script-extensions-plan.md); `OEFire`,
`OEPolice`: `api/openemery/`; script sounds; lights, [presentation.md](presentation.md) "Lights").
**BFERF stays the legacy mod** and must run unchanged (goal 1 of AGENTS.md). KH builds on BFERF's
scripts, so every KH change must be made in KH's own files and never in BFERF's.

The reusable, clean-room script bundle that KH is meant to adopt module by module: [core-bundle-plan.md](core-bundle-plan.md).

Sources: [legacy/mod-hacks.md](legacy/mod-hacks.md) (the survey, KH column), KH's `Scripts/` read
directly, [legacy/scripts.md](legacy/scripts.md) "KH against BFERF",
[legacy/scripts-bferf.md](legacy/scripts-bferf.md), [script-roadmap.md](script-roadmap.md),
[multiplayer.md](multiplayer.md), [performance.md](performance.md).

Labels: **measured** = counted or read in the scripts by regex scan or by reading the code
(2026-12-16); **survey** = number from mod-hacks.md; **likely** = inferred from the code, not
tested; **unknown** = needs a check in the original game or a run.

## Corrections to the survey (found while writing this plan)

- **KH has 150 script files, not 149**: `Game/Command/Sirens.SCRIPT` (330 lines) has an upper-case
  extension, so a case-sensitive `*.script` glob misses it, and so would a case-sensitive file
  system lookup (Linux). **Open:** does `oe-tool scripts` and the host find it on Linux? Test on
  the GCC machine before assuming.
- **Seven pairs are duplicated between `Game/` and `Game/Command/`, not four** (**measured**,
  `diff`): `FOXGF` (identical), `FOXBFE` (22 differing lines), `FOXTHL` (6), `FOXBFEUtilsA` (5),
  `FOXBFEUtilsB` (4), `FOXUTILS` (2), `FOXBFEUtilsD` (2). The `Game/Command/` copy is the newer
  one in every pair (for example `Fahrzeuge = 94` against 86, vehicle `PP_40_02` added, a
  different day/night shift length). The engine loads command scripts from `Game/Command/`
  ([legacy/scripts.md](legacy/scripts.md) "Kinds of script"); `oe-tool` loads both and reports 99
  command names declared twice (legacy/engine.md). **Likely**: the `Game/` copies are stale and
  dead in the original.
- Keep-in-sync comments are in the code: `Fahrzeuge` ("Keep in Sync with FOXPersonal.script"),
  `CallLimit` ("sync with Utils"), `maxdif = 135.0f` ("Sync with FoxCallManager und FoxTHL").
  Each is a bug waiting to happen.

## 1. Where KH stands

150 script files, about 58,900 lines (**measured**). 22 of BFERF's 95 files are absent, 5 are
emptied (`GetAxe`, `GetEmcase`, `GetExtinguisher`, `GetFirehose`, `GetShears`; KH has its own
equipment system), 10 are rewritten and 17 changed a lot (scripts.md "KH against BFERF"). KH's
own files are the `FOX*` family (written for KH and for the FMS tool of BFEMP) plus the
heavily edited BFERF files. Four `Game/Command` files carry a licence header of their author (Hoppah):
"Usage of this script in other mods is NOT allowed without permission" (**measured**:
`VCmdHospital`, `LADirectionalLights`, `PCmdStretcher`, `Waterswitch`; `WaterSupplyFreeplay` names the
same author without that line); see the open questions.

Counts below: lines (comment-free where measured), then calls in the subsystem's files:
`PAW` = `PushActionWait`, `PAEC` = `PushActionExecuteCommand`, `GGO` = `Game::GetGameObjects()`
with no argument, `Has/Asg` = `HasCommand` / `AssignCommand`, `UD` = `SetUserData`,
`GS` = `Game::GetGameString`. These are this plan's own regex counts over comment-stripped source
(**measured**, per file group; the whole-mod numbers in the survey are the totals).

| Subsystem | Scripts | Lines | Counts | Hacks it uses (mod-hacks.md) |
|---|---|---:|---|---|
| Freeplay start | `Mission/fp_freeplay`, `mp_freeplay`, `mp_challenge`, `1`; `FOXSpawn`, `FOXBFEINIT`, `VCmdStart` | 3,300 | PAW 26, PAEC 63, Asg 53, Has 36, GGO 7, GS 12, `SetEnv` 8 | H8.2 (`SetEnv e4_doocclusion/e4_mptimeout`), H2.1 (invisible `SpawnObject` carries the start command), H2.3 |
| Stations, vehicle and crew init | `VCmdChange`, `VCmdUpgrade`, `VCmdMount`, `FOXBFEPers`, `FOXPersonal`, `FOXFW`, `dummy` | 2,800 | PAEC 97, PAW 49, Has 110, Asg 37, GS 24, `ChangePrototype` 5, `FindFreePosition` 3 | H1.1 (the dummy flag registry is `dummy.script`), H1.5, H2.3 (`Xmlutil` reads command lists from game strings), H8.1 |
| Dispatch and FMS (status codes, alarm menus, alarm chain) | `FOXBFE` (2,491), `FOXBFEUtilsA-D`, `FOXGF`, `FOXTHL`, `FOXCMUtils`, `FOXGSteuerung`, `FOXExtern`, `FOXEinsatzAbbruch`, `FOXAlarmMenuFIREA/FIREB/POL/RDA/RDB` | 11,500 | PAEC 375, PAW 174, Has 402, Asg 172, GS 304, GGO 35, `Input::` 58, `PlaySample3D` 37 | H6.1 (the 3-state `position+12345` buttons: 275 command objects), H3.1, H4.1, H4.2, H1.1, H2.3, H6.2, H8.1 (`AlarmHelper` copied into 9 files) |
| Alarms and callouts (incident generator, caller, indicators) | `FOXCallManager` (4,991), `FOXBFEEinsatz`, `FOXDemo` | 6,400 | UD 64, Asg 127, Has 93, `GetObjectsInRange` 30, `Create*` 71, GGO 13, `FindFreePosition` 20 | H2.1 (global `int OpenCalls[21][10]`, `Calls[5][100]`, `AlarmChain[8]`), H7.2 (`CallInd.e4p` as marker and smoke), H1.1, H1.2, H5.1, H4.2 |
| Sirens, lights, signals | `Sirens.SCRIPT`, `VCmdLights`, `VCmdLichtmast`, `LADirectionalLights`, `LZA`, `wachampel`, `FOXAutobahn` | 1,300 | PAW 14, GGO 16 (small files) | H7.1 (helper object + 2 s poll `DummyUpdatePos`), H1.2 (siren sample id in UserData), H7.2, H8.2 (`GetPrototypeFileName()[44]`) |
| Hospital and beds | `VCmdHospital` (1,426), `FOXKHDisplay`, `PCmdStretcher`, `GetPatient`, `Sichtung`, `heal`, `Evacuate` | 2,400 | PAEC 84, Has 71, Asg 42, `Create*` 60, UD 16 | H2.1 (6 bed counts packed into one hidden vehicle's X/Y, set twice for MP), H6.1 (6-icon numeric display), H4.2 (polling inside `CheckPossible`) |
| Police | `FOXPOL`, `FOXEquipPol`, `FOXPuma`, `arrest`, `arrest2`, `Verkehrskontrolle`, `VCmdStreife`, `SendDog`, `CallDog`, `hund`, shooting/arrest commands, `PCmdUmleitung` | 3,600 | PAW 65, PAEC 79, UD 29, Has 43, `ClearActions` 9 | H1.1, H1.2; chase uses `PushActionMoveFollow` (a project change, sim.md); `OEPolice` pursuits not yet used |
| Technical, water, equipment, boats, ladders | `Wasserlogik`, `Waterswitch`, `WaterSupplyFreeplay`, `Equipment`, `FOXEquip*`, `RemoveEquipment`, `attachfirehose*`, `FOXDLK`, `FOXUTILS`, `FOXBoat`, `FOXTacMac`, `Ship*`, `Dive`, `PCmdPylon`, `PCmdOpenGate` | 11,900 | PAEC 338, PAW 151, Has 464, Asg 213, UD 60, `ChangePrototype` 45, `GetObjectsInRange` 30, GGO 22 | H1.1 (`ZZ_pumpon`, `ZZ_empty`, `FOXEquipBlock` 77x), H1.4 (`water1/water2` child slots), H1.5 (role swaps), H3.1 (water tick every 0.5 s per vehicle), H5.1 |
| HUD buttons | spread over all of the above; `FOXAlarmMenu*`, `FOXKHDisplay`, `FOXCM*` | - | `SetIcon/SetCursor/SetPriority` 836 (survey), `SetGroupID` 698, `Deselect/Select` 28 | H6.1, H6.2 |
| Rest (move, enter, lift, pick up, ...) | 52 files, mostly BFERF-derived | 6,400 | - | `move.script` stops the siren and starts it on long routes (600 units, survey) |

### What each subsystem does, and the bugs I could see

**Freeplay start (measured, read).** `OnLoad` runs `SpawnAll` on the map object `SpawnObject`
(sim.md "Free play start"). Every spawned vehicle runs `VCmdInit`, which re-creates it under its
call sign and assigns commands from game strings (`<name>_ac_<i>`). `mp_freeplay` and
`fp_freeplay` both start with a full-world `GetGameObjects()` and `GetActors()` scan. The 0.9 s Release measurement
(performance.md) covers OnLoad. Queued vehicle spawns run on later ticks. `SetEnv("e4_doocclusion", 0)` and `"e4_mptimeout"` are engine switches OpenEmery may
ignore (**unknown**: are they honoured? mod-hacks H8.2).

**Dispatch and FMS (measured).** The master loop is `TenSecondGameLoop` in `FOXBFE.script`
(misnamed: it runs **every second**). It re-queues itself with `PushActionWait(1.0f)` +
`PushActionExecuteCommand` on its `Caller`, and does all of this:
- advances the clock by 30 game seconds per real second (`Game::GetTime`, `SetTime`: a hard-coded
  factor 30, so the speed buttons and a paused game fight with it);
- every tenth pass, for each of six stations and **each of 93 vehicle IDs** (1 through 93,
  `Fahrzeuge = 94` is the exclusive upper bound): resolves the name with `Xmlutil::GetVehByInt`, builds a
  `VehicleList` by name, formats name prefixes with `snprintf`, strips and re-assigns the
  `AcceptsPersonal1..3` flag commands, sorts by alarm count, then spawns or collects crew persons
  from `PersonList` lookups (`FOXA_VOL_xx`). The 558 calls to `VehicleList(name)`
  use the world's exact-name index in OpenEmery (`src/script/src/api/units.cpp`). The string table
  used by `GetGameString` has a hash index. The original engine's lookup cost is unknown;
- every 10 s, from `runningIndex > 15`, runs `FOXCMLOOP` (the incident generator step);
- every 60 s, `GetActors()` and `GetGameObjects()` over everything, plus a "dangerously many
  objects" dump above 15,000 that logs every object (a diagnostic left in);
- every second `System::Log("GameLoop : %i seconds")` (a log line per second).

**Measured on the original KH folder, 2026-12-30.** macOS arm64, `check`, seed 1,
KH alone over the base game, 995 headless free-play ticks, traffic option off.
A temporary probe timed CINT `call.Execute` and the named vehicle list constructor
before and after the index, in-memory source cursor and faster spawn reads.
The three loop samples are passes 10, 20 and 30. Each vehicle spawn is a single
`SpawnAll::PushActions` call on the indicated tick.

| Work | Before | After |
|---|---:|---:|
| 558 named vehicle lists per pass, median | 37.37 ms | 0.36 ms |
| Whole master loop pass, median | 87.61 ms | 48.99 ms |
| DRF helicopter, tick 289 | 2,315.89 ms | 70.08 ms |
| BMI helicopter, tick 291 | 259.89 ms | 17.05 ms |
| SAR helicopter, tick 293 | 957.14 ms | 53.35 ms |

Before the change the DRF spawn spent 1,172 ms merging children and reading rotor
timings, then 1,143 ms getting bounds. Both paths decoded the body mesh. They now
share one summary. Both runs reported 9,798 actors and 9,252 objects at pass 5.
Neither hit the watchdog. The optimized loop's **whole ticks** still took 51–54 ms
and the five `ReloadBoard` calls took 92–94 ms each. Tick 1 still took about 0.9 s.
These measurements do not establish the cost on Windows or in Fuchsburg.

A separate compatibility check ran the same neutral-argument script survey before
and after, without the intervening campaign runs that change the random sequence.
The reports matched for all 515 scripts (base, BFERF, KH and KH Next Gen), including
42 failed calls out of 8,747. The installed Next Gen copy also failed the truck-fire
check on both versions, missing `ProtoLKW_1` in call 106 (see [the required
mod setup](sim.md#kh-next-gen-truck-fire)).

Every fix and every new vehicle needs the number `Fahrzeuge` and the xml name table updated in two
files (see the sync comments above).

**Alarm chain, callouts (measured, read).** `FOXCallManager` keeps all incident state in
**CINT global arrays**: `OpenCalls[21][10]` (call type, x, y, z, discovered, start id, event id,
shut-up flag, hide-dot flag), `Calls[5][100]` (templates: type, assign, probability, value,
force-single), `AlarmChain[8]`, `VUNum[12]`, `TargetObjects[21]`, and toggles (`GenerationActive`,
`UseUnklareLage`, `callTop`, `DoFire/DoEms/DoPolice`). `callTop = 6` in multiplayer. `FOXCMOBJHelper`
keeps one invisible `empty.e4p` per open call as its map marker (21 of them), re-created when
invalid. Bugs and risks:
- **Global state is not per player and not replicated** (**likely**: CINT globals live on the
  server only; the client's HUD reads command bars from the server, multiplayer.md, so this works
  on the integrated server but is not a model for roles). `FOXCMUnk` and `FOXCMStart` toggle a
  global for every player.
- A call is a row index into a 21-row table (`CallLimit`, "sync with Utils"). A 22nd call is
  dropped or overwrites (**likely**; not read to the end).
- `FOXCMOBJHelper::PushActions` re-queues itself on `ExecuteObject` while the call is closed
  (`OpenCalls[num][0] == 0`): a self-polling loop that dies if `ExecuteObject` is cleared
  (**measured**, read).
- Debug commands (`FOXCMGenCallDebug`, `FOXCMDebugCall`, `feuerAnzuenden`, `FOXCMInsertCall`) ship
  in the release script; `FOXCM_Schicht` changes shift ("Matti : Schichtwechsel").
  **After the OECallout port (commit `9987b8d` and the branch `fix/oecallout-tests` of the KH repo):**
  `FOXCM_Schicht`, the overview desk (group 6, `FOXCM<k>` buttons) and the `FOXCM WAIT OBJECT` marker are
  gone; the call manager starts at game start (`FOXCMInit`) and the callout list on Tab replaces the desk.
  `FOXCMInsertCall` (debug HUD, FOXPOL 713, Leichencheck 712, FOXBFEEinsatz 99) starts the type of
  `childID % 1000` again; the stolen car (721) stands hidden at the scene and drives off in `OnArrived`.
  The maps `freeplay.e4m` and `multiplayer.e4m` still assigned `FOXCM_Schicht` to the object
  `FOXA_Start` (its only command); `oe-tool`-free fix: `tools/rename_commands.py <KH> --drop FOXCM_Schicht`.
  Tests: `tests/script/test_freeplay_start_game_data.cpp` (list entry before reveal),
  `test_police_game_data.cpp` (debug panel ids, stolen car).
- Texts of the commands are German ("Einsatzstart"/"Einsatzstop", "unklare Lage") while the mod is
  Czech: hard-coded hint strings (**measured**), not game strings.

**Sirens (measured, read `Sirens.SCRIPT`).** `VcmdSiren` plays `Audio/FX/Sirens/<prototype>.wav`
looping, creates a hidden `empty.e4p` named `<vehicle>_<NAME_DUMMYOBJECT>` that re-executes
`DummyUpdatePos` every **2 s** (`PushActionWait` 2.0), which calls `Audio::UpdatePos` and stops
when the vehicle is hidden, dead, or not moving. Bugs:
- The helper is found by `GameObjectList(name)` / `Game::GetGameObjects(name)` and then
  `list.GetObject(mSirTest)`: **`mSirTest` is never set when no helper has the sound id** (an
  uninitialised read, `Sirens.SCRIPT` in the switch-off branch and in `DummyDisableSiren`).
- The sound id is stored in the vehicle's **UserData**, and `move.script` calls
  `Audio::StopSample(v.GetUserData())` for every vehicle order. Any other subsystem that uses the
  vehicle's UserData (survey: 584 `SetUserData` calls in KH) makes that stop the wrong sample or a
  stale id (**likely**; the siren id is the only intended use on vehicles).
- `var` is computed from `HasNamePrefix` (44/49/42) and never used any more (a leftover from the
  `GetPrototypeFileName()[var]` indexing that was commented out): dead code.
- Case: `DUMMYHasSiren` (in `dummy.script`) and `DummyHasSiren` are both used (scripts.md says
  names are matched without case; the original may not).

**Hospital and beds (measured, read).** `VCmdHospital.script` (the BFERF author's, heavily
changed): 3 hospitals x 2 bed types, `kh_max[3][2]` and `kh_akt[3][2]` as CINT globals, and **one
hidden `FOXKH` sync vehicle per player slot**, `HospitalObject[4]`, whose X/Y encode the six
counts (`10*a + 100*b + 1000*c`), positioned twice for multiplayer. `FOXKHDisplay` decodes
them into six digit icons on dummy buttons, inside **`CheckPossible`**, which the engine polls on
every UI refresh while the desk is selected. Bugs:
- **At most 4 players** (`HospitalObject[4]`, `if (i < 0 || i > 3) i = 0`): hard limit.
- `VcmdFOXbet::CheckPossible/CheckTarget` use the globals `pc`, `pMP` and `rt` as a "second call
  within the same click" counter; two players clicking in the same tick interleave
  (mod-hacks H4.2). `pMP` is set once from the first caller and never again.
- Counts are packed into coordinates: a count above 9 (`kh_max` is 12 and 15) overflows its
  digit (**likely**: 12 beds in a 10-slot field, the `+0.5f` and `c()` rounding hide it until
  `kh_akt >= 10`).
- `Hide()` plus `z = -400` for the sync vehicle: it still takes part in `GetGameObjects(TYPE_VEHICLE)`
  scans, which the selection code runs when `HospitalObject[i]` is invalid.
- Other fixed counts: `hospitalParkingSpaces = 10`, `DummyGroup = 33` (group ids collide with
  every other `SetGroupID` user).

**Water (measured, read the start of `Wasserlogik`).** One update command per pump vehicle
re-queues itself every 0.5 s (`ZZ_Update`, `PushActionWait 0.5`), and decides the state by
`HasCommand("ZZ_pumpon")` / `"ZZ_empty"` / `"ZZ_totalfull"` flags and by the
`IsCurrentAnimation("useextinguis")` of crew persons that have the vehicle's id in **their**
UserData (`p.GetUserData() == v.GetID()`). That makes UserData on persons = "which engine am I
working on". Anything else that writes a person's UserData breaks the pump state (**likely**).
Water volumes: 135.0 as `maxdif` "sync with" two other files.

**Police (measured).** Standard BFERF logic with KH rewrites (`arrest`, `Verkehrskontrolle`). The
chase uses `PushActionMoveFollow` already. `OEPolice` (pursuits) is available in OpenEmery and
KH does not use it; the KH chase command (`FOXChase`) is hand-made (sim.md).

**HUD buttons (measured).** Alarm menu buttons: each of 275 vehicle slots defines three command
objects and swaps which one is assigned, with `SetGroupID(position + 12345)` (survey). They are
built so that a vehicle appears as one button with three states (free / alarmed / off duty). No
badge or tooltip API exists, so the state is in the icon only. `Deselect()` + `Select()` is used
to redraw the bar (28 calls, survey).

### Command registry noise (survey, KH column)

`AssignCommand` 860 / 77 files, `HasCommand` 1,835 / 105, `RemoveCommand` 590 / 70; 446 unique
command names assigned, 356 `CommandScript`s with an empty `PushActions` (flags: `ALARM_DUMMY`
147 uses, `FOXEquipBlock` 77, `FOXCMBLOCK` 75); `SetUserData`/`GetUserData` 584 / 68 files;
`HasName`/`HasNamePrefix`/`GetName` 2,359 / 79; `snprintf`/`StrCompare` 1,129 / 82;
`PushActionWait` 804 / 93; `PushActionExecuteCommand` 1,595 / 117 files, **221 self-re-executing
command names**; `Game::GetGameString` 402 / 41; `SetChildEnabled`/`IsChildEnabled`/
`GetChildPosition` 664 / 57; `GetGameObjects*` family 229 / 54, the no-argument scan 10 / 9;
`GetObjectsInRange*` 102 / 33.
`PushActionWait` values (**measured**, all files): 0.5 s 89x, 1.0 s 88x, 0.1 s 44x, 2.0 s 41x,
3.0 s 33x, 0.2 s 28x, **0.0 s 14x** (zero-wait loops run every tick; most in `FOXBFE` (10),
`FOXBFEUtilsC` (6), `LZA` (5)). 34 `PushActionWait(ACTION_NEWLIST, 0.0..0.1)` calls are
"engine race" workarounds (H8.2).

## 2. Stability: bug classes and fix approach

Rule for all of them: change KH only (copy the BFERF script into KH's own file first when KH still
shares it), keep behaviour identical until a step says otherwise, and test with
`oe-tool scripts` plus the KH game-data tests (section 7).

| # | Bug class | Where (measured unless noted) | Fix approach |
|---|---|---|---|
| S1 | **Polling loops that die silently.** A self-re-executing command lives in its host object's action queue. `ClearActions`, `ACTION_NEWLIST` on that object, hiding or deleting it stops the loop, and nothing restarts it. | `TenSecondGameLoop` (the master loop of the whole mod, on one object), `ZZ_Update` water (per pump), `FOXCMOBJHelper` (per call), `DummyUpdatePos` (per siren), the 221 names in the survey | Move to `OETimer::Every` with an owner (E5): the timer lives in the sim, survives `ClearActions`, and is cancelled when the owner is deleted. Interim, no API needed: one **watchdog** (`FOXWatchdog`) that checks the master loop's heartbeat counter every 5 s from a second object and restarts it. The heartbeat can live in `OEData::SetGlobalInt` once E2 exists. |
| S2 | **Races between self-re-executing commands.** Two commands both `ACTION_APPEND` to the same object: the order depends on queue state. `ACTION_INSERT` calls are written in reverse (BFERF `//umgekehrt`). Timing guards by `PushActionWait(0.1)`. | `FOXBFE`, `FOXBFEUtilsC`, `LZA`, `VCmdHospital` (`v.PushActionWait(NEWLIST, 0.1f)`), 34 `NEWLIST, 0.0-0.1` | Replace each wait-then-act pair by an `OETimer::After(delay, "Callback", owner)` (E5), so the order is by due time then id, reproducible (E5 rule). Until then: do not add new self-re-executing commands; document the existing ones in a table (name, interval, host object, who restarts it) in the KH changelog. |
| S3 | **Global script variables as the shared model.** `OpenEmery` runs CINT globals on the server only; they are shared by all players, not saved, not visible to debug tools, reset when a script is reloaded (`unload`/`load`). | `OpenCalls`, `Calls`, `AlarmChain`, `kh_akt`, `kh_max`, `GenerationActive`, `callTop`, `runningIndex`, `HospitalObject[4]`, `pc`, `pMP`, `rt` | Move every one that is **game state** to `OEData` global or player scope (E2); keep arrays as keys `kh.call.<n>.type` etc., or one string per call. Keep CINT globals only for constants and caches that can be rebuilt. This is also the multiplayer fix (S8). |
| S4 | **Name-based lookups that break.** Names are formatted with `snprintf` into fixed `char[16..255]` buffers; objects are found by `HasName("11_83_03")` chains of 5-8 names per line (`FOXBFE` line 853), and by a name derived from another object's name. Two objects with one name, a renamed object or a truncated buffer give a wrong or empty match. | `FOXBFE` (vehicle name chains, `Fahrzeuge` count), `Sirens.SCRIPT` (`<name>_<suffix>` helper), `FOXCMOBJHelper` (`FOXCM%i` into `char[16]`), `EnterHouse` (`%i_ziehfix`), `FOXAlarmMenu*` (`FOXA_10_10_01_alarm`) | Tags (E3): `OETags::Add(v, "kh.vehicle.engine")`, categories as tags and role data as `OEData` keys. Stations and vehicles carry their own metadata (station number, call sign, alarm class) as `OEData` or in prototype sidecar data (E3 "tags from data") so no prefix parsing remains. Until E3: one lookup helper in the shared library (section 5) that does the `snprintf`, checks the length and logs once on failure. |
| S5 | **Prototype swap state loss.** `ChangePrototype` resets the command list, so scripts save and re-assign flags by hand (`FOXFussStreifeEnd`, `AdjustPerson`, 70 calls). | `FOXBFEPers.script:144`, `Equipment.script:661`, `FOXBFEINIT` (role by game string) | OpenEmery rule (script-extensions-plan "Object lifetime"): data and tags survive a prototype swap. With E1/E3, flags become data and no re-assign loop is needed. Until then: one `SwapPrototype(obj, proto)` helper in the shared library that saves and restores the known flag list, replacing the hand-written copies. |
| S6 | **Magic numbers and "keep in sync".** `Fahrzeuge = 94`, `CallLimit = 21`, `AlarmDelay = 8`, `maxdif = 135.0f`, `hospitalParkingSpaces = 10`, 30x clock factor, 600/1,800/2,500/3,000 call ranges (`ShowUprange`, `ShowUpDelay`, `FireCheckRange`), `TAGB/NACHTB` shift hours, `15000` objects, group ids `33`, `12345`, `1000` | `FOXBFE`, `FOXPersonal`, `FOXCallManager`, `VCmdHospital`, `Wasserlogik` | One constants file in the shared library per topic, derived from data where possible (`Fahrzeuge` = number of vehicle tags, not typed). Calibrated values go in `Strings/` or an `OEConfig` table (mod-hacks section 2.3 proposal); each value gets a one-line meaning. The 30x clock: read the game speed from the engine, or tie it to `OETimer` (game time), so pause and 2x/4x work (**unknown**: what the original does with `SetTime` while paused). |
| S7 | **Uninitialised or dangling reads.** `mSirTest` in `Sirens.SCRIPT`; `GameObject *obj = list.GetObject(mSirTest)` with an empty list; `GetObject(k)` of an invalid id; `Math::rand() % count` with count 0 (scripts.md: BFERF 7, KH 2 divisions by zero at load). | `Sirens.SCRIPT`, `fp_freeplay`/`FOXBFE` random pickers | Fix each as a one-line guard; add the zero count check into the shared library's `RandomOf(list)`. The division-by-zero cases show in `oe-tool scripts` (scripts.md) so they can be tracked down to zero. |
| S8 | **Multiplayer safety.** Fixed 4 hospital slots, a shared click counter, a shared `callTop`, `Input::*Pressed()` in `PushActions` (client-local keys, 140 calls in KH: 58 in dispatch), `Game::IsMultiplayer()` branches, global arrays. | `VCmdHospital`, `FOXBFE` (`Input::LShiftPressed()` in `CheckPossible`), `FOXCallManager` | Per-player state in `OEData` player scope (E2). Key chords: wait for `OEInput::GetCommandModifiers()` (survey H6.2), or split into two commands (explicit "silent" and "normal" buttons) as the interim, which is also discoverable. `CheckPossible` must stay pure (no counting, no mutation): move the bed display refresh to a timer or event (S9). Treat `IsMultiplayer()` as true in tests (multiplayer.md still says it returns false). |
| S9 | **State changes inside `CheckPossible`/`CheckTarget`.** `FOXKHDisplay` updates icons there; `VcmdFOXbet` counts clicks there. Both run on hover and per UI refresh and per client question (0.3 s bar, 0.15 s pointer; multiplayer.md). | `FOXKHDisplay` (lines ~194-248), `VcmdFOXbet` | `CheckPossible` only reads. Updates move to the writer: whoever changes a bed count sets the data and raises an event; the display command reads. With `OEEvent` (E6) the display subscribes to `kh.beds_changed`. |
| S10 | **Case-sensitive file names and duplicates.** `Sirens.SCRIPT`; `Game/` copies; `DUMMYHasSiren` / `DummyHasSiren`. | see "Corrections" | Rename the file to `.script` (in KH only; BFERF unchanged, its own file is `Sirens.script`), delete the stale `Game/` copies after the maintainers confirm, merge the case-variant command names into one. |
| S11 | **Debug and diagnostics shipped in the release path.** `FOXCMGenCallDebug*`, `feuerAnzuenden`, per-second `System::Log`, the 15,000-object dump. | `FOXBFE`, `FOXCallManager` | Put them behind one `bool KH_DEBUG`, off by default, later `#ifdef OPENEMERY_DEBUG`. The per-second log line alone is 86,400 lines per real day of play. |
| S12 | **Hard-coded texts in one language.** Hints like "Einsatzstart", "Matti : Schichtwechsel", "unklare Lage : An/Aus" in German in a Czech mod. | `FOXCallManager` | `Game::GetGameString` keys, as the rest of KH does (`Strings/`). Low risk, good first step. |

## 3. Speed: hot paths and replacements

Free play ticks with traffic alone and the initial KH OnLoad timing do not capture later
script spikes. CINT runs on the simulation thread. See the measurements above and
[performance.md](performance.md) for the slow-call log. The goal is a predictable cost
as maps and unit counts grow (goal 3). The gains below are estimates.

| Hot path | Today (measured in the code) | Replacement | Expected gain |
|---|---|---|---|
| Master loop `TenSecondGameLoop`, every 1 s | `GetTime`/`SetTime`, log line, one flag toggle; every 10 s 6 × 93 vehicle name lookups, crew list builds and `RemoveCommand`/`AssignCommand` of 3 flags per vehicle | Station and vehicle data in `OEData`/tags; the 10 s pass touches only stations whose crew count changed (event `CrewChanged`, E6) or runs on a per-station `OETimer::Every` with a staggered start | Per pass from `stations x 93` string lookups to `stations` list reads; fewer commands re-assigned (each `Assign/Remove` evaluates the command bar). **Likely** 5-20x fewer script calls in this loop |
| 60 s `GetGameObjects()` + `GetActors()` + log | Allocates the whole world over CINT (map: about 7,300 objects, 1,023 persons, 649 vehicles in KH, performance.md) | Delete the diagnostic, or use an `OEQuery::Count`-style engine counter | One full copy per minute removed; **measured on map**: 7,290 objects |
| `GetObjectsInRange*` in callouts, 102 calls, 30 in `FOXCallManager` | List allocation plus a `Distance()` and `HasName` filter in script | `OEQuery::InRadius`/`Nearest` with kind and tag filters (E4), sorted by distance | Budget in the plan: < 20 us per radius query; script loops of 50-500 iterations drop to a short loop over the result |
| `GetGameObjects(name)` / `PersonList(name)` / `VehicleList(name)` per helper object | Exact-name index, `snprintf` of the name (`FOXA_VOL_%02i`, `<veh>_dummy`) | `OETags::Find` (O(result), E3) | Both scale with matches. Tags avoid formatting and parsing names |
| Siren helper, 2 s per siren | One helper object per siren, `UpdatePos` + `GetPosition` + `SetPosition` of the helper (2 sim commands per vehicle per 2 s) | `Audio::PlaySample3D` attached to the vehicle (`v.AttachSound`) already follows the vehicle in OpenEmery: **measure** whether `UpdatePos` is needed at all; the engine can stop the sample when the vehicle stops or is hidden (the rule confirmed by play observation, behaviour.md "Sirens") | No helper objects; 0 script work per siren per second. If needed a `OEAudio::AttachLooping3D`-style call (mod-hacks H7.1) |
| Water `ZZ_Update`, every 0.5 s per pump | Many `HasCommand` flag checks, `IsCurrentAnimation` scans of crew persons | State in `OEData` (pump on, empty, full), changes by event (hose connected, valve moved); `OETimer::Every(0.5)` only while the pump is running | Idle pumps cost 0; **likely** halves the per-tick cost during a fire |
| Zero-wait loops (14 with `0.0f`) | Run every tick (50 ms) | `OETimer::Every` with a real interval, or an event | Direct: each removed zero-wait loop is one script call per tick |
| Command bar evaluation | 356 flag commands plus 275 alarm-menu command objects evaluated on every `CheckPossible` for every selection and hover | Flags in `OEData` (not commands); the 3-state buttons stay until `OEHud` | Fewer entries per selection; measure bar time |
| Hospital display | `CheckPossible` polling while selected | Event-driven (S9) | Per UI refresh: from 6 icon updates to 0 |

**What to measure before and after each migration step** (rule from AGENTS.md: one needed
measurement per change, sparingly; this plan itself ran none):
1. `oe-sim bench <game> "mod:..." Maps/freeplay.e4m` with the KH mod: cost per tick (average, p99,
   max). Run the same bench with a recorded start (the same seed) so runs compare. Add a
   **scripts-only** counter if there is none: time spent in script calls per tick and per script
   file (performance.md says script time is measured per mod and per script; **unknown** where
   it is displayed: verify and, if missing, add it to the debug HUD (docs/debug-hud.md) as the
   first "KH performance" panel).
2. Script calls per second by command name for the top 20 commands (a table in the debug HUD or
   `OE_SCRIPTS_VERBOSE`), to see which of the 221 self-re-executing commands dominate. The
   expected top: `TenSecondGameLoop`, `ZZ_Update`, `DummyUpdatePos`, `FOXCMOBJHelper`, `FOXBFEUtilsC`
   loops.
3. Frame time with `oe-viewer --sim --benchmark 60` on KH `freeplay` with KH's own start (the map
   runs `fp_freeplay.script`), with a squad responding (`--squad`) and some fires, as in
   performance.md.
4. `oe-sim net-bench` after E2: bytes per tick of the replicated stores (KH stores calls and bed
   counts there).
Record the numbers in docs/performance.md under "Scripts" per step.

## 4. Migration onto the OpenEmery APIs, in an order that keeps KH playable

Principle: every step is one commit-sized change in the KH repo, runs `oe-tool scripts` and the KH
tests (section 7) clean, and leaves the mod playable. The OE calls are guarded `#ifdef OPENEMERY`
(or a shared-library wrapper, section 5) **only while BFERF-derived copies remain**; KH itself
need not run in the original any more, so wrapper-less calls are fine once a file is KH-only.
Dependencies: none of E1-E6 has landed at the date of writing (E1 is being written). Steps
that need an E-feature wait for it; step 0 and 1 can start now.

| Step | What | Needs | Hacks replaced (counts: survey KH column) | Risk |
|---|---|---|---|---|
| **0. Hygiene, no new API** | Delete the 7 stale `Game/*.script` copies (after confirmation), rename `Sirens.SCRIPT`, set `mSirTest`, remove the diagnostic dump and the per-second log (behind `KH_DEBUG`), German hints to game strings, guard `% count`; one `KH_VERSION` constant in a log line at start | nothing | duplicates (H8.1), S7, S10-S12 | Low. Check that nothing relies on the `Game/` copies (the engine loads `Game/Command`; **likely**) |
| **1. Shared library** (section 5) | Import mechanism or concatenated build; `Xmlutil`, `AlarmHelper`, `THHelper`, `FOXCMOBJHelper`, `FoxEquipHelper` become single sources | the import feature (OpenEmery side, small) or a pre-build script | `Xmlutil` copied in 7 files, `AlarmHelper` in 9 (survey), 3 more helpers in 2 files | Medium: CINT global state and name resolution must work across the import; do one helper first |
| **2. Flags to data** | Replace flag commands by `OEData::SetBool/GetBool`: first the pure flags (`ALARM_DUMMY` 147, `FOXEquipBlock` 77, `FOXCMBLOCK` 75, `DUMMYHasSiren`, `ZZ_pumpon`, `ZZ_empty`, `ZZ_totalfull`, `AcceptsPersonal1-3`, `GoHome`), then UserData uses (siren id, "engine I work on", incident id) with named keys | **E1** (E2 for global flags) | H1.1: 2,905 `HasCommand` calls across corpora (KH 1,835); H1.2: 584 `SetUserData`/`GetUserData` | Medium: command **buttons** that are real commands stay commands; a wrapper `KH::Flag(obj, "name")` first (reads the old command and the new key), then remove the old one, one flag at a time. Run the KH tests after each batch |
| **3. Global state** | `OpenCalls`, `Calls`, `AlarmChain`, `kh_akt/kh_max`, `callTop`, `GenerationActive`, `UseUnklareLage` into global store keys; the `FOXKH` sync vehicle is deleted, the bed display reads global ints | **E2** | H2.1 (invisible dummies, coordinate-packed counts: 6 values in one vehicle), global CINT arrays (S3) | Medium-high: `OpenCalls` rows are used everywhere in `FOXCallManager` (4,991 lines). Wrap behind `Call_Get(i, field)` / `Call_Set(...)` first, then switch the body of those two functions |
| **4. Lookups to tags and queries** | `HasNamePrefix`/`PersonList(name)`/`VehicleList(name)` as categories become `OETags`; `GetObjectsInRange` and the nearest-X loops become `OEQuery`; the BMA/hydrant/distributor "fake vehicle" types (`Kupplung.e4p` is a Vehicle, `VT_THW_FGRR_RL` in BFERF) become tags | **E4** then **E3** (plan order E1, E2, E4, E3) | H5.1 (229 `GetGameObjects*`, 102 `GetObjectsInRange`), H2.2, H1.3 name-encoded state | Medium: tag names are assigned in the start-up (`VCmdInit`), so vehicles created later must run it too; the existing names stay as fallback until the tag step is proven |
| **5. Timers** | Master loop and its 10 s pass, the 30x clock, water ticks, call-marker updates, siren update, hospital arrivals' `PushActionWait` delays become `OETimer::Every/After`; the watchdog (S1) is not needed any more | **E5** | H3.1: 804 `PushActionWait` and 1,595 `PushActionExecuteCommand` calls in 93 files that have both; 221 self-re-executing names | Medium-high: timing changes subtly (50 ms resolution; game-time based, so pause/2x apply, which is a behaviour change to announce). Migrate one loop per commit, master loop last |
| **6. Events** | `FireExtinguished`, `Arrived`, `Injured`/`Died`, `EnteredArea` for incidents ("is the caller at the scene"), station crew changes, custom `kh.beds_changed`, `kh.call_opened` replace the polling checks and the hidden-command RPCs (`ExecuteCommand` 41, `PushActionExecuteCommand` with `childID` packing) | **E6** | H4.1 (`childID` packing as RPC, `-subID*10` in `FOXTacMac`), `FOXCMOBJHelper` self-poll, water `Update` | Medium: depth limit and ordering of events must be understood; keep a call's end condition in one place |
| **7. Sirens and lights** | Siren on `AttachSound` without the helper (and without `DummyUpdatePos`), blue-light patterns with the lights step 8 (flash patterns, rotating beacons, TOML sidecar), `LZA`/`wachampel` polling to events | the sound table (exists); lights step 8 | H7.1, H7.2 (98 light calls) | Low-medium. The siren rule is confirmed by play observation (behaviour.md "Sirens with BFERF and KH"): off on arrival or stop, no built-in siren beside it |
| **8. HUD** | Alarm-menu 3-state buttons, 6-icon bed display, `Deselect/Select` refresh | an `OEHud` feature (does not exist; mod-hacks H6.1 proposal), not in the E1-E6 list | H6.1: 275 `position+12345` command objects, `FOXKHDisplay`'s 6 buttons, 28 `Deselect/Select`, 698 `SetGroupID` | High and large; defer until the OEHud design exists; do **not** rewrite the buttons in the meantime |

Per step, "keep playable" means: before the step, record a 10-minute freeplay start with the KH
game-data tests green (section 7); after the step, the same tests and a manual run of the same
callouts. A step that cannot meet that is split.

Another sequencing rule: **no step touches `FOXCallManager` and `FOXBFE` in the same commit**; they
are the two files that hold more than one fifth of all KH script lines, and the survey's top hacks
all converge there.

### Progress

**Step 0, part (2026-12-16, KH commit `e02a8a2`, not pushed).** The KH repository has no `main`
branch; the commit is on the checked-out `optimizace`, which tracks `origin/optimizace`.

- Done: the 7 stale `Scripts/Game/*.script` copies deleted (they were never tracked, so they are not
  in the commit; nothing referred to them by path), `Sirens.SCRIPT` renamed to `Sirens.script`.
  This settles the "Corrections" entries about both. Backups were made
  locally, outside the repository.
- Left: `mSirTest`, `KH_DEBUG` for the dump and the per-second log, German hints to game strings,
  the `% count` guard, `KH_VERSION`.

**Shift start button (2026-12-17, not committed to KH's repository).** `VCmdStart.script`: the
single-player shift no longer starts by itself; `SpawnAll` gives the shift manager `FOXA_Start` the
power button `FOXA_StartShift`, which creates and confirms the five dispatch desks (a project
design; docs/legacy/scripts.md "KH's shift start"). A backup was made locally,
outside the repository. Left: a tooltip text for `FOXA_StartShift` in `Strings/command.xml`.

**Command rename tool** (for the move to `OECore` names, core-bundle-plan.md):
`python3 -I tools/rename_commands.py <KH dir> --map old=new[,...] --scripts --strings --dry-run`;
drop `--dry-run` to write. It has not been used to write to KH.

- KH names commands in prototypes (binary `<commands>` lists), the commands assigned in maps, script
  calls, and in `Strings/`: `<vehicle>_ac_<n>` / `_rc_<n>` values that `FOXBFEINIT` assigns and
  removes (`--strings`) and the button labels keyed by command name in `command.xml`. A rename
  without `--strings` would break vehicle set-up and lose the button texts.
- Not renamed, check by hand: the script objects themselves, names built with `snprintf`, literals
  outside command calls (the tool lists those as `left`) and the `*.e4p.xml` editor exports, which
  the game does not read.
- Matching ignores case, so a rename also unifies KH's mixed spellings (`emptycar` / `EmptyCar`).

## 5. Structure: shared code instead of copy-paste

**What the host does today (measured, read in `src/script/src/legacy_preprocess.cpp` and
`legacy_host.cpp`):** every script is loaded by CINT (`G__loadfile`) as its own file in its **own
namespace**. Lines that start with `#` outside the header (including `#include` and `#define`)
are **skipped by the preprocessor** (`skip_space_and_comments`), so the host neither includes nor
defines anything. The survey found 0 `#include` and 0 `#define` in all three corpora (modders
could not use them). The legacy `.lib` library mechanism (a `.lib` file exposed as a namespace
named after the file, engine.md "Script libraries") is documented from the em4-vscode extension,
no local mod ships one, and **where the original looks for it is unknown**; the host does not
implement it. Mods call a helper class through its name without an object
(`KHHelper::Init(ident)`) which works inside a file only.

**Options**

| Option | Cost | Pros | Cons |
|---|---|---|---|
| A. `#include "mod:Scripts/Lib/xmlutil.h.script"` implemented in the host's preprocessor (textual, in order, once per file, relative to the mod, cycle check) | Small, in `src/script` only (a few hundred lines + tests) | Familiar, no new concepts; each file still loads on its own, so error lines map to the include (the preprocessor must keep a line table) | Duplicates the included code in every namespace (CINT classes per file) unless the included classes can be shared; `object`-rewrite and the per-script constructor insertion must run on included text too |
| B. `OEScript::Import("mod:Scripts/Lib/xmlutil.script")` loading a **library script once** into a shared namespace (`.lib` semantics, namespace = file name) | Medium: a new host rule (load order, namespace lookup, unload) | One copy in memory, one set of globals, matches the legacy `.lib` idea (so a future original-compatible mod could use it if the original proves to support it) | Needs the load-order decision (**open**: engine.md); CINT cannot instantiate twice, shared globals need care |
| C. Pre-build step in the KH repo: `tools/kh_build.py` expands `//#include` markers and writes the `Scripts/` the game reads, from `Scripts-src/` | Small, outside the engine | Zero engine change, works in the original too, easy to undo | Another build step for KH authors, generated files in the repo or not, merge tooling must know |
| D. Cleanup only: delete duplicates, one file per helper, cross-file calls by `Game::ExecuteCommand` | None | No new feature | Does not remove 8-fold copies of `Xmlutil`/`AlarmHelper`; keeps the RPC-by-command pattern |

**Recommendation:** do **D now** (step 0: the 7 stale copies) and then **A as an OpenEmery feature**
(`#include "mod:..."` expanded by `legacy_preprocess`, relative paths, once per include
file per script, with a line map). It is the smallest engine change, reads like normal code, and
turns `Xmlutil` (7 copies in KH), `AlarmHelper` (9) and the 3 other helpers into single sources.
If sharing class **state** (not only functions) turns out to be needed (hospital counters, call
tables), those move to `OEData` anyway (section 4, steps 2-3), so B is not needed for state. Keep
**C** as the fallback if A hits a CINT limit, and because it lets KH keep its source and its
generated legacy-compatible output apart. Open question: is it acceptable that KH no longer
runs in the original game once it uses `#include` or any `OE*` API? (Assumed yes by the
decision of 2026-12-16; listed below to be certain.) Do not use `#include` in BFERF files,
ever. `#include` must stay a no-op for scripts that do not use the OpenEmery paths, so BFERF's
unchanged scripts keep their current behaviour (the preprocessor already ignores `#` lines; an
include of an existing legacy file with a `#include` in a comment-like position must not start
executing).

**Library layout for KH (proposal):**
```
Scripts/Lib/kh_log.script        logging, KH_DEBUG, version
Scripts/Lib/kh_consts.script     every magic number with its meaning
Scripts/Lib/kh_names.script      Xmlutil: names, prefixes, strings (one copy)
Scripts/Lib/kh_data.script       Flag / Int / Call_Get / Call_Set wrappers (old command or OEData)
Scripts/Lib/kh_alarm.script      AlarmHelper
Scripts/Lib/kh_swap.script       SwapPrototype with state keeping
```
Large files are split by subsystem, not by letter (`FOXBFEUtilsA-D` are one file cut in four parts
with identical global headers, survey H8.1).

## 6. New gameplay KH could get once the APIs exist

Keep it short; each item names the API it needs.

- **Dispatch with real ETAs** (E4 `DrivingTime`, `NearestByRoad`): the alarm menu shows the
  estimated arrival time of each free unit and the dispatcher can send the nearest by road, not the
  nearest by straight line. Dispatch rule "alarm the 3 closest free units" as one button.
- **Dispatch improvements** (E1, E3, E6): a unit that is turned out earlier stays "en route" in the
  data model, the call board shows status per call (assigned, on scene, finished), the FMS status
  codes are data and events instead of a name-prefix parser.
- **Multiplayer roles** (E2 player scope, multiplayer.md control policy, `SimSetup::control`): a
  dispatcher role (call board and alarm menu only, no unit control), fire, EMS and police
  commanders (each commands units of its service), a shared money and score. Needs the control
  policy per role (exists as `ServerOptions::control`) and per-player call views; replace the
  4-slot hospital sync (S8).
- **New callouts** (E5, E6 and `OEFire`/`OEPolice`): data-driven callout templates in `Strings`
  or a table (name, trigger, location rule by tag, units required, end condition) instead of the
  `Calls[5][100]` matrix. Candidates for the first batch: a multi-vehicle accident on the
  motorway bridge (the Autobahn routing hack in `FOXBFEUtilsA`), a hospital bed shortage that
  forces a transport to the next hospital, a building fire that spreads to the next house
  (`OEFire`), a hostage or pursuit with `OEPolice` pursuits, an ambulance call that needs a
  helicopter landing. Which of these matter is an open question (section 8).
- **Hospital that works with real numbers** (E1/E2 and events): beds as data per hospital and ward,
  transfers when full, an overview in the HUD later (OEHud), no coordinate encoding.
- **Sirens and lights** (lights step 8 and the sound table): flash patterns per vehicle class, a
  siren that switches to horn-only near the destination (slow-down and
  siren-off near the destination are wanted, behaviour.md), rotating beacons, a "silent approach" command.
- **Clock and day/night** (E5): shift change and the day/night crew tables driven by game time,
  correct under pause and 2x/4x.
- **Mod-friendly debug**: a KH panel in the debug HUD that lists open calls, their state,
  the alarm chain and the bed counts (data store keys with prefix `kh.`).

## 7. Process

### Versioning (**open question**)

KH **already has its own git repository**: `reference/mods/Kralovske Hradiste mod/.git` (**measured**,
read-only `git log`/`status`), remote `origin` on a private server (`Kralovske-Hradiste.git`), branches
`master`, `optimizace` (checked out) and `recovery-branch`, 16 commits, last commit 2026-04-06,
about 1.1 GB `.git`. The working tree is far from clean: 5,473 entries (241 untracked, 2,586
deleted, 2,646 modified; 19 of them in `Scripts/`). So the question is **not** "git or patches",
but:
1. Is that repository the home of KH's source, and may OpenEmery's KH changes be commits on a new
   branch (for example `openemery`) of it? **Proposed:** yes, a branch `openemery` cut from the
   current `optimizace` tip, scripts only, one commit per migration step, tags per milestone
   (`kh-oe-0`, `kh-oe-1`, ...). BFERF stays on its own untouched copy.
2. What is the state of the 5,473 differences (line endings, Mac vs Windows copy, deleted files
   that were never meant to go)? They must be settled by the maintainers before OpenEmery commits
   anything, otherwise the first commit would carry thousands of unrelated changes. **Never** run
   `git add -A` or a clean in that tree. A commit stages named script files only.
3. Does OpenEmery's repo need to record which KH commit a plan or a test was written against?
   **Proposed:** a line "tested against KH `<hash>`" in docs/kh-plan.md's changelog and the
   test file's header (the tests already skip without game data).
4. If the maintainers prefer no extra branch: a `patches/` folder in OpenEmery is **not**
   possible without committing mod content (AGENTS.md hard rule: no mod files in the repo). So
   patches in OpenEmery would have to be stored outside the repo, which is worse than a branch.

### Safe editing

- `reference/` is read-only for research tools; **KH script edits are done by KH
  authors or by an agent explicitly told to edit KH** (rule for KH bugs: fix the script, that is,
  edit the `reference/` script and keep a backup). This plan edits nothing.
- Before editing a KH file, make a backup outside the repo, for example
  `reference/mods/.backups/kh/<date>/Scripts/...` (or the git branch itself as the backup, once
  the working tree is clean). One file per commit, small diffs, the BFERF original left alone.
- Line endings and encoding: KH scripts are ANSI/CRLF (engine.md "Script dialect"). Keep CRLF and
  the code page on edit; check with `file` and `diff --strip-trailing-cr` before committing.
- Never edit two copies of a duplicated file: remove the stale copy first (step 0).

### Testing

- **`oe-tool scripts <game dir> "<KH dir>"`** loads every script and lists stubs and failures
  (`OE_SCRIPTS_VERBOSE=1`, `OE_SCRIPTS_FILTER=<text>`). Pass condition per step: 0 new failures, the
  stub count of the KH corpus does not rise (script-roadmap.md: 207 when KH is loaded with the
  base game and BFERF at the last count), and no new "declared twice" names.
- **Existing KH game-data tests** (skip without `OE_GAME_DIR`):
  `tests/script/test_freeplay_start_game_data.cpp` (start, call button moves the camera, hydrant
  and pump put out a fire, splitter, equipment menu, role change by prototype swap, default order),
  `test_police_game_data.cpp` (arrest, chase, callouts from the debug panel, stolen car),
  `test_siren_scripts_game_data.cpp` (the siren command of the mod's scripts).
- **New tests per migration step**, in `tests/script/`, each with the same skip rule, each named
  `KH: ...`: the master loop survives `ClearActions` (S1, step 5), a call opens and closes
  without the global arrays (step 3), a station's crew alarm uses tags and gives the same list as
  the name-based code (step 4: run both and compare), the hospital counts survive 10 players
  (step 3), `kh.beds_changed` refreshes the display (step 6). Parity tests (old code path and new
  path give the same result on the same seed) are the safest check for steps 2-4.
- **One play log per milestone**: `oe-viewer --sim --log-orders` over a 10-minute freeplay start
  with the KH callouts, kept as text and diffed after each step.
- Run only what a step needs (builds and tests are run sparingly). Not run for this plan.

### BFERF stays unchanged

- Every OpenEmery API is additive: a script that does not call `OE*` behaves as before. Nothing in
  these steps may change how `HasCommand`, `AssignCommand`, `SetUserData`, `PushActionWait` or
  `ExecuteCommand` behave. The flag-command bridge in E1 ("Legacy bridge") is documentation only.
- KH changes live in KH files only. KH shares BFERF's script **content** through copies, not links,
  so a change in KH never reaches BFERF.
- The `#include` feature (section 5) is on by path: `mod:Scripts/Lib/...` inside KH only. BFERF has
  no such lines, so it loads as today.
- Keep the BFERF cases of `tests/script/test_freeplay_start_game_data.cpp`,
  `test_siren_scripts_game_data.cpp` and `test_police_game_data.cpp` as the
  guard (**unknown**: which of their cases load BFERF; check before relying on them), run them for every engine change that comes from this plan (E-features, include, timers).
  A new test per E-feature loads **BFERF's** scripts and checks they ran identically (script call
  counts and the first callouts), as a no-regression check.
- Two script behaviours that KH changes and BFERF keeps: sirens on `AttachSound` without a helper,
  clock factor 30 (BFERF has a different mechanism), `Fahrzeuge` count. They are in KH's copies.

## 8. Project decisions (2026-12-16)

These settle part of the open questions below; where an answer contradicts the plan above,
the answer wins.

- **Permission:** KH has its authors' permission for the four files marked "not for other
  mods" (`VCmdHospital`, `LADirectionalLights`, `PCmdStretcher`, `Waterswitch`).
- **Versioning:** KH work goes on the `main` branch of KH's own repository (no separate
  `openemery` branch). KH's own remote is the source of truth.
- **Original game:** KH drops compatibility with the original Em4 engine. It may use
  `#include`, `OE*` calls and anything else OpenEmery offers. (BFERF still must run unchanged.)
- **Mod unloading:** the original can unload mods but crashes doing it. Nice to have in
  OpenEmery, but only if it takes under about 100 lines of code; otherwise drop it.
- **Duplicates:** the 7 `Game/*.script` copies are dead and may be deleted. The upper-case
  `Sirens.SCRIPT` is not intentional: rename it to `Sirens.script`.
- **Clock and limits:** unknown origin (the 1 s loop with a 30x clock; 4 hospital
  players, 21 calls, 94 vehicles). Treat them as accidents to make configurable, keeping the
  current values as defaults, and measure before changing the pace.
- **Callouts and dispatch:** no callout is removed; callouts are only added and improved.
  Units respond only when the player dispatches them: no automatic dispatch. The game loop
  stays as it is ("perfect and really hooking"); new features support it, never replace it.
- **No `#include`** (2026-12-16): no import mechanism; shared code is copied into the scripts
  that use it, which is simpler for players and mod creators. Section 5's include proposal is dropped.
- **Language:** player-facing text is Czech, maybe English too (no German). Code is 100%
  English: identifiers, comments, file names of new scripts.

## 9. Open questions

1. **Intent and legality.** Four files carry their author's header ("not allowed in other
   mods without permission", `VCmdHospital`, `LADirectionalLights`, `PCmdStretcher`, `Waterswitch`, `WaterSupplyFreeplay`). Does KH have that permission, and
   should the headers stay? (This matters if KH is ever published.)
2. **The `Game/` copies.** Confirm that the seven `Game/*.script` files are dead (the engine loads
   `Game/Command`), so they can be deleted. Is `Game/FOXGF.script` identical on purpose?
3. **The master loop.** Is `TenSecondGameLoop` meant to run every second (it does) and is the
   30x clock factor (30 game seconds per second) the intended pace of the day? How should the
   speed buttons and pause affect it?
4. **Hospital limit.** Should there be more than 4 players? What is the maximum for KH (OpenEmery
   supports up to 63 players)? Is `kh_max` (12/8/15 and 5/0/8 beds) the final capacity or placeholder?
5. **Which callouts matter most?** Rank: fire, EMS, police, technical, events. Which of the
   existing types (graffiti, bomb, paradrop, wolf, hostages, BMA/EMA alarms, deer) are really
   played and which can be dropped or rewritten? Which new ones should come first (section 6)?
6. **Dispatch.** Should the dispatcher decide everything (units never leave without an alarm), or
   should stations still respond by themselves (as `AlarmChain`/`Alarmstufe` suggests)? Real ETAs:
   shown to the player, or used by the auto-dispatch only?
7. **Multiplayer roles.** Is "dispatcher plus per-service commanders" the model you want, and do
   players share money and the call board? What happens to units of a player who leaves?
8. **Does KH still have to run in the original game?** The plan assumes no (bleeding-edge, uses
   `OE*`, `#include`). If yes for some builds, the `#ifdef OPENEMERY` wrappers stay and option C
   (a pre-build step) becomes the right way to share code.
9. **Versioning.** Section 7: use the existing KH repository with an `openemery` branch? What
   about the 5,473 changes in the working tree, who settles them, and is the LAN remote still
   the source of truth?
10. **Language.** Texts mix German (from BFERF) and Czech: all texts through game strings in Czech
    (with German/English fallback)? Which language is the mod's reference?
11. **Case.** `Sirens.SCRIPT` has an upper-case extension: is that intentional (a tool or the FMS
    client writes it), and do any tools of the mod (`1_FMS_TOOL`, `1_TOOLS_BY_BFEMP`) read
    scripts that a rename would break?
12. **Engine switches.** `e4_doocclusion = 0` and `e4_mptimeout = 1500`: may OpenEmery ignore
    them, or are they behaviour you rely on?
13. **Limits you rely on.** Are `CallLimit = 21` open calls and `Fahrzeuge = 94` vehicle names
    real design limits, or accidents of the arrays? (They decide the data model of step 3.)
