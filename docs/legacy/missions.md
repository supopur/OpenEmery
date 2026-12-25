# Base-game campaign missions (Stage S3 research)

Research for **Stage S3** of [script-roadmap.md](../script-roadmap.md).
Source (read-only): `reference/game/911 - First Responders/Data/Scripts/Game/Mission/` (`1.script` through `20.script` and `tutorial.script`; `empty.script` and `animals.script` also exist in the folder but are not campaign missions).
Implementation status checked against `src/script/legacy_api_implemented.txt` **before S3 was built**
(the status columns below are out of date; [../sim.md](../sim.md) "Missions and triggers" says what exists).

Confidence markers:
- **confirmed** — directly observed in the 21 mission scripts or `src/script/legacy_api_implemented.txt`.
- **likely** — inferred from script usage and Em4 mission conventions; not verified against the original binary.
- **unknown** — exact engine-internal rule not observable from script text alone.

---

## 1. `Mission::` API table (21 campaign missions)

| Function | Missions | OpenEmery status (**confirmed**) | Behaviour & confidence |
|---|---:|---|---|
| `Mission::AddObjective` | 21 / 21 | stub | Adds an objective key to the mission objective list (**confirmed**). |
| `Mission::SetObjectiveAccomplished` | 21 / 21 | stub | Marks an objective accomplished (`true`/`false`) (**confirmed**). |
| `Mission::IsObjectiveAccomplished` | 21 / 21 | stub | Returns whether an objective is accomplished (**confirmed**). |
| `Mission::StartSingleTimer` | 21 / 21 | stub | Starts a one-shot named timer firing `OnTimer(name)` (**confirmed**). |
| `Mission::StartCutScene` | 21 / 21 | stub | Enters cutscene mode (**confirmed**). |
| `Mission::EndCutScene` | 21 / 21 | stub | Exits cutscene mode (**confirmed**). |
| `Mission::ShowBlackBars` | 21 / 21 | stub | Shows letterbox bars (**confirmed**). |
| `Mission::HideBlackBars` | 21 / 21 | stub | Hides letterbox bars (**confirmed**). |
| `Mission::PlayComment` | 21 / 21 | **implemented** | Plays a supervisor/mission voice comment (**confirmed**). |
| `Mission::PlayHint` | 20 / 21 | **implemented** | Displays a mission hint key (**confirmed**). |
| `Mission::StartIntervalTimer` | 20 / 21 | stub | Starts a repeating named timer firing `OnTimer(name)` (**confirmed**). |
| `Mission::AllObjectivesAccomplished` | 20 / 21 | stub | Returns `true` when all active objectives are accomplished (**confirmed**). |
| `Mission::GetCounter` | 20 / 21 | stub | Reads a live world counter (see Section 4) (**confirmed**). |
| `Mission::IsDefaultLogicPositive` | 20 / 21 | stub | Default win-condition gate (e.g. no active crisis/cutscene blocking win) (**likely**; exact checks **unknown**). |
| `Mission::IsDefaultLogicNegative` | 20 / 21 | stub | Default fail-condition gate (e.g. player budget/team wipeout) (**likely**; exact checks **unknown**). |
| `Mission::GetDefaultCommentForEfficiency` | 20 / 21 | stub | Returns default end-of-mission comment key based on efficiency (**confirmed**). |
| `Mission::StopTimer` | 18 / 21 | stub | Stops a named timer (**confirmed**). |
| `Mission::HasObjective` | 15 / 21 | stub | Returns `true` if the objective key is currently in the list (**confirmed**). |
| `Mission::IsCutSceneRunning` | 12 / 21 | stub | Returns `true` while a cutscene is active (**confirmed**). |
| `Mission::TimerIsStarted` | 9 / 21 | stub | Returns `true` if the named timer is running (**confirmed**). |
| `Mission::RemoveObjective` | 8 / 21 | stub | Removes an objective key (**confirmed**). |
| `Mission::CloseBlackBars` | 5 / 21 | partial | Removes the bars immediately. Fade timing is ignored. |
| `Mission::IncCounter` | 4 / 21 | stub | Increments a world counter (e.g. `"Injured Persons"`) (**confirmed**). |
| `Mission::StartCountDown` | 1 / 21 | stub | Starts a mission countdown (`3.script`), firing `OnCountDownEnded()` (**confirmed**). |
| `Mission::SetCountDownColor` | 1 / 21 | stub | Sets countdown HUD color (`3.script`) (**confirmed**). |
| `Mission::PauseTimer` | 1 / 21 | stub | Pauses a named timer (`7.script`) (**confirmed**). |
| `Mission::ResumeTimer` | 1 / 21 | stub | Resumes a paused timer (`7.script`) (**confirmed**). |
| `Mission::RemoveAllObjectives` | 1 / 21 | stub | Clears all objectives (`tutorial.script`) (**confirmed**). |
| `Mission::IsCommentPlaying` | 1 / 21 | stub | Returns `true` while a comment is playing (`tutorial.script`) (**confirmed**). |

---

## 2. `MissionScript` lifecycle methods & `On*` callbacks

### Lifecycle methods
- `Start()` (`21/21`): called once when mission starts (**confirmed**).
- `GetMissionState()` (`21/21`): polled by engine; returns `MISSION_RUNNING`, `MISSION_SUCCEEDED`, or `MISSION_FAILED` (**confirmed**).
- `SerializeTo()` / `SerializeFrom()` (`20/21`, omitted in `tutorial.script`): save/load mission state (**confirmed**).
- `Update()` (`15/21`): per-tick update (**confirmed**).
- `GetRating()` (`11/21`): returns mission rating (**confirmed**).
- `IsTutorial()` (`1/21`, `tutorial.script`): marks tutorial mission (**confirmed**).
- `GetFailReason()`, `GetFailComment()`, `GetSuccessComment()` (used in missions 11–20 + tutorial): return end-screen keys (**confirmed**).

### `On*` callbacks (which of them OpenEmery calls: [../sim.md](../sim.md) "Missions and triggers")

| Callback | Missions | Triggered when (**confirmed** / **likely**) |
|---|---:|---|
| `OnPostAction` | 21 / 21 | After an object finishes an `EAction*` (**confirmed**). |
| `OnTimer` | 21 / 21 | When a single or interval timer fires (**confirmed**). |
| `OnCameraTransitionFinished` | 20 / 21 | When a scripted camera transition finishes (**confirmed**). |
| `OnPreAction` | 19 / 21 | Before an `EAction*` starts; can return `ACTION_SKIP` / `ACTION_CONTINUE` (**confirmed**). |
| `OnTrigger` | 17 / 21 | When an object enters/leaves a map trigger (`Trigger`, `Collider`) (**confirmed**). |
| `OnSquadVehicleArrived` | 12 / 21 | When a dispatched squad vehicle arrives on map (**confirmed**). |
| `OnAbortAction` | 11 / 21 | When an action is aborted (**confirmed**). |
| `OnPhysicsEvent` | 11 / 21 | Physics simulation event (bridge/house collapse, debris) (**confirmed**). |
| `OnStartBurning` | 11 / 21 | When an object/house starts burning (**confirmed**). |
| `OnExplode` | 10 / 21 | When an object explodes (**confirmed**). |
| `OnPostCommand` | 9 / 21 | After a command is executed (**confirmed**). |
| `OnMissionLeft` | 8 / 21 | When a unit/person leaves the map boundaries (**confirmed**). |
| `OnSquadArrived` | 8 / 21 | When a squad person arrives on map (**confirmed**). |
| `OnCheckCommand` | 7 / 21 | Allows mission script to block/allow a command (**confirmed**). |
| `OnCollision` | 7 / 21 | When two objects collide (**confirmed**). |
| `OnHit` | 7 / 21 | When a person/object is hit (shot/attacked) (**confirmed**). |
| `OnActionTag` | 3 / 21 | When an animation/action tag fires (**confirmed**). |
| `OnHalt` | 3 / 21 | When a vehicle is halted (**confirmed**). |
| `OnStopBurning` | 3 / 21 | When an object/house stops burning (**confirmed**). |
| `OnJumpToEntryPoint` | 2 / 21 | When camera jumps to entry point (`1`, `tutorial`) (**confirmed**). |
| `OnPersonInjured` | 2 / 21 | When a person is injured (`15`, `18`) (**confirmed**). |
| `OnCheckSendToTarget` | 1 / 21 | Filters send-to-target in `tutorial.script` (**confirmed**). |
| `OnCountDownEnded` | 1 / 21 | Countdown reaches 0 (`3.script`) (**confirmed**). |
| `OnHeliHasReachedFollowTarget` | 1 / 21 | Helicopter reaches follow target (`5.script`) (**confirmed**). |
| `OnObjectFullburned` | 1 / 21 | Object reaches full-burned state (`11.script`) (**confirmed**). |
| `OnPersonKilled` | 1 / 21 | When a person dies (`17.script`) (**confirmed**). |
| `OnPreCommand` | 1 / 21 | Before command execution (`tutorial.script`) (**confirmed**). |
| `OnRedirectVehicle` | 1 / 21 | When a vehicle is redirected (`3.script`) (**confirmed**). |
| `OnUnitSelected` | 1 / 21 | When a unit is selected (`1.script`) (**confirmed**). |
| `OnVehicleBrowserClicked` | 1 / 21 | When dispatch browser is clicked (`1.script`) (**confirmed**). |
| `OnVehicleBrowserOpened` | 1 / 21 | When dispatch browser opens (`1.script`) (**confirmed**). |

---

## 3. Triggers, virtual objects, and waiting points

| Function | Missions | OpenEmery status (**confirmed**) | Notes |
|---|---:|---|---|
| `Game::DeactivateTrigger` | 14 / 21 | stub | Disables a named map trigger (**confirmed**). |
| `Game::CollectObstaclesOnVirtualObject` | 8 / 21 | **implemented** | Collects objects overlapping a named virtual object (**confirmed**). |
| `Game::ActivateTrigger` | 2 / 21 | stub | Enables a named map trigger (**confirmed**). |
| `Game::DeactivateWaitingPoint` | 2 / 21 | stub | Disables a waiting point (`5`, `9`) (**confirmed**). |
| `Game::ActivateWaitingPoint` | 1 / 21 | stub | Enables a waiting point (`9`) (**confirmed**). |
| `Game::IsInTrigger` | 1 / 21 | stub | Checks if an object is inside a trigger (`6`) (**confirmed**). |

(Missions `3`, `4`, `5`, `10` also use `Game::IsSquadInTrigger`, `Game::CollectObstaclesOnTrigger`, and `Game::CreateAreaLightsAroundTrigger`.)

---

## 4. World counters used by `Mission::GetCounter` / `IncCounter`

**confirmed** counter names passed to `Mission::GetCounter` across the 21 missions:
- Fire: `"Burning Objects"`, `"Burning Houses"`, `"Burnt Houses"`, `"Burnt Objects"`, `"Burnt Vehicles"`.
- Casualties: `"Injured Persons"`, `"Dead Persons"`, `"Civil deaths"`, `"Person deaths"`, `"Person injuries"`, `"Dead Civils"`, `"Dead Gangsters"`, `"Injured Civils"`, `"Injured Squads"`, `"Injured Gangsters"`, `"Squad deaths"`.
- Hazards: `"Contaminated Persons"`, `"Drowning"`.

---

## 5. Per-mission summaries (1–20 + tutorial)

1. **`1.script` (`Mission01` — Church construction collapse):**
   - *Collision details (confirmed in the installed script).* The timber pile ignites
     only if the barrel is already burning when debris hits it. A debris contact
     with a person can injure them, except for the first worker. See the
     [simulation notes](../sim.md#missions-and-triggers) for the approximate
     initial conditions and the installed-data rescue test.
   - *Mission::* `AddObjective`, `SetObjectiveAccomplished`, `HasObjective`, `IsObjectiveAccomplished`, `AllObjectivesAccomplished`, `GetCounter`, `StartSingleTimer`, `StartIntervalTimer`, `StopTimer`, `TimerIsStarted`, `StartCutScene`, `EndCutScene`, `ShowBlackBars`, `HideBlackBars`, `PlayHint`, `PlayComment`, `IsDefaultLogicPositive`, `IsDefaultLogicNegative`, `GetDefaultCommentForEfficiency`.
   - *Timers:* `CutDownRain` (5s interval), `HelpRTW`, `cs0` (20s), `cs1`–`cs3`, `Collapse`, `WorkersRun`, `t_endcs`, `t_wait_*`, `emptycar`, `help_plank`.
   - *Triggers/VOs:* `target_church`, `move_plank`, `target_place` (no VOs).
   - *Objectives:* `TRANSPORT_INJURED`, `EXTINGUISH_FIRES` (dynamic).
   - *Callbacks:* `Start`, `Update`, `GetMissionState`, `OnTimer`, `OnCollision`, `OnStartBurning`, `OnPreAction`, `OnPostAction`, `OnPostCommand`, `OnVehicleBrowserOpened`, `OnVehicleBrowserClicked`, `OnSquadVehicleArrived`, `OnJumpToEntryPoint`, `OnUnitSelected`, `OnTrigger`, `SerializeTo`/`From`.
   - *Flow:* Guides player through RTW/RW dispatch and plank removal (`Plank`), triggering collapse cutscene (`cs0`) and optional fire. Wins when `mCutscenePlayed && AllObjectivesAccomplished()`; fails on `"Civil deaths" > 1` or `"Burning Houses" > 0`.

2. **`2.script` (`Mission2` — Tire warehouse fire):**
   - *Mission::* `AddObjective`, `SetObjectiveAccomplished`, `RemoveObjective`, `IsObjectiveAccomplished`, `AllObjectivesAccomplished`, `GetCounter`, `StartIntervalTimer`, `StartSingleTimer`, `StopTimer`, `StartCutScene`, `EndCutScene`, `ShowBlackBars`, `HideBlackBars`, `IsCutSceneRunning`, `PlayHint`, `PlayComment`, `IsDefaultLogicPositive`, `IsDefaultLogicNegative`, `GetDefaultCommentForEfficiency`.
   - *Timers:* `CheckMissionState` (1s), `CheckTutorialState` (0.5s), `CutsceneEnd` (4s), `CutsceneEnd2` (3s), `HideCeiling` (5.5s).
   - *Triggers/VOs:* `hintbreakdoor`, `chokingarea` (no VOs).
   - *Objectives:* `EXTINGUISH_FIRES`, `TRANSPORT_INJURED`.
   - *Callbacks:* `Start`, `Update`, `GetMissionState`, `OnPhysicsEvent`, `OnCameraTransitionFinished`, `OnCheckMoveCollision`, `OnStartBurning`, `OnTimer`, `UpdateCutScene`, `OnTrigger`, `OnExplode`, `OnPostAction`, `OnPreAction`, `OnAbortAction`, `OnPathFinished`, `OnCollision`, `SerializeTo`/`From`.
   - *Flow:* GTF/hose tutorial; `cs_gasbottle` explosion and `OBS_HALFBURNED` trigger cutscenes. Wins when all objectives done; fails on `"Dead Civils" >= 2` or another building burning.

3. **`3.script` (`Mission3` — Undercover drug bust):**
   - *Mission::* `AddObjective`, `RemoveObjective`, `SetObjectiveAccomplished`, `HasObjective`, `IsObjectiveAccomplished`, `AllObjectivesAccomplished`, `GetCounter`, `StartCountDown`, `SetCountDownColor`, `StartIntervalTimer`, `StartSingleTimer`, `StopTimer`, `TimerIsStarted`, `StartCutScene`, `EndCutScene`, `ShowBlackBars`, `HideBlackBars`, `PlayHint`, `PlayComment`, `IsDefaultLogicPositive`, `IsDefaultLogicNegative`, `GetDefaultCommentForEfficiency`.
   - *Timers:* `TimerWeather` (interval), ~23 single timers (`hint_start`, `CaseOpen`, `Shooting`, `cs_heli`, etc.), plus `StartCountDown`.
   - *Triggers/VOs:* `meeting`, `flee` (no VOs).
   - *Objectives:* `M03_PREPARE_ARREST`, `M03_RETREAT`, `M03_ARREST_GANGSTERS`, `TRANSPORT_INJURED`, `EXTINGUISH_FIRES`.
   - *Callbacks:* `Start`, `Update`, `GetMissionState`, `GetRating`, `OnPostAction`, `OnCountDownEnded`, `OnTimer`, `OnCameraTransitionFinished`, `OnSquadArrived`, `OnSquadVehicleArrived`, `OnMissionLeft`, `OnPathFinished`, `OnHalt`, `OnRedirectVehicle`, `OnTrigger`, `OnHit`, `OnCheckMoveCollision`, `SerializeTo`/`From`.
   - *Flow:* Countdown ends -> sting cutscene if `M03_RETREAT` accomplished, else fail (`mFailNotPrepared`). Wins when dealers arrested, fires out, injured transported; fails if dealer escapes or hostage dies.

4. **`4.script` (`Mission4` — Street-race warehouse crash):**
   - *Mission::* `AddObjective`, `SetObjectiveAccomplished`, `HasObjective`, `IsObjectiveAccomplished`, `AllObjectivesAccomplished`, `GetCounter`, `StartIntervalTimer`, `StartSingleTimer`, `StopTimer`, `StartCutScene`, `EndCutScene`, `ShowBlackBars`, `HideBlackBars`, `PlayHint`, `PlayComment`, `IsDefaultLogicPositive`, `IsDefaultLogicNegative`, `GetDefaultCommentForEfficiency`.
   - *Timers:* `NextSpark` (interval), `HintTire`, `StartSparks`, `tcs1`, `tcs2`, `toil`.
   - *Triggers/VOs:* `inside` (polled via `IsSquadInTrigger`, no `OnTrigger`, no VOs).
   - *Objectives:* `TRANSPORT_INJURED`, `EXTINGUISH_FIRES` (dynamic).
   - *Callbacks:* `Start`, `Update`, `GetMissionState`, `GetRating`, `OnTimer`, `OnPreAction`, `OnPostAction`, `OnExplode`, `OnCameraTransitionFinished`, `OnSquadArrived`, `OnSquadVehicleArrived`, `SerializeTo`/`From`.
   - *Flow:* Sparks ignite spilled oil (`StartBurnOil`), triggering cutscenes. Wins on all objectives done; fails on max dead persons or `"Burnt Vehicles"`.

5. **`5.script` (`Mission5` — Drug dealers & train crossing):**
   - *Mission::* `AddObjective`, `SetObjectiveAccomplished`, `HasObjective`, `IsObjectiveAccomplished`, `AllObjectivesAccomplished`, `GetCounter`, `StartIntervalTimer`, `StartSingleTimer`, `StopTimer`, `StartCutScene`, `EndCutScene`, `ShowBlackBars`, `HideBlackBars`, `PlayHint`, `PlayComment`, `IsDefaultLogicPositive`, `IsDefaultLogicNegative`, `GetDefaultCommentForEfficiency`.
   - *Timers:* `TIMER_NAME_UPDATE_AREAS`, `TIMER_NAME_UPDATE_DEALERS` (interval), `TIMER_NAME_END_CUTSCENE`, `TIMER_NAME_REACTIVATE_TRIGGER1..5`.
   - *Triggers/VOs:* `NAME_AREA_OUTER`, `NAME_AREA_INNER`, `NAME_TRIGGER_DEALER1..5` (no VOs).
   - *Objectives:* `M05_TRANSPORT_DEALER`, `EXTINGUISH_FIRES`, `TRANSPORT_INJURED`.
   - *Callbacks:* `Start`, `GetMissionState`, `GetRating`, `OnPostAction`, `OnPreAction`, `OnPostCommand`, `OnPathFinished`, `OnCameraTransitionFinished`, `OnTimer`, `OnTrigger`, `OnHit`, `OnHeliHasReachedFollowTarget`, `SerializeTo`/`From`.
   - *Flow:* Police entering inner/outer triggers start dealer flight and Molotov arson. Wins when all dealers transported and fires/injured resolved; fails on dealer escape/death, civil shot, too many deaths/burning houses/innocent arrests.

6. **`6.script` (`Mission6` — Night terrorist siege on safehouse):**
   - *Mission::* `AddObjective`, `SetObjectiveAccomplished`, `HasObjective`, `IsObjectiveAccomplished`, `AllObjectivesAccomplished`, `GetCounter`, `StartIntervalTimer`, `StartSingleTimer`, `StopTimer`, `TimerIsStarted`, `StartCutScene`, `EndCutScene`, `ShowBlackBars`, `HideBlackBars`, `IsCutSceneRunning`, `PlayHint`, `PlayComment`, `IsDefaultLogicPositive`, `IsDefaultLogicNegative`, `GetDefaultCommentForEfficiency`.
   - *Timers:* `CheckMissionState` (1s), `FadeInWeather`, `FadeOutWeather`, `morning` (interval); `VanAttack_A..D`, `TerroristsBurnForest`, `AttackVanExplodes`, `cs_end`, `endcutscene`, `spark_timer1..10`.
   - *Triggers/VOs:* `alarm_terrorists` (no VOs).
   - *Objectives:* `M06_SAVE_INFORMANT`, `EXTINGUISH_FIRES`, `TRANSPORT_INJURED`.
   - *Callbacks:* `Start`, `Update`, `GetMissionState`, `OnPhysicsEvent`, `OnCameraTransitionFinished`, `OnMissionLeft`, `OnStartBurning`, `OnStopBurning`, `OnHit`, `OnExplode`, `OnTimer`, `OnTrigger`, `OnCheckCommand`, `OnActionTag`, `OnPostAction`, `OnPreAction`, `OnAbortAction`, `OnPathFinished`, `SerializeTo`/`From`.
   - *Flow:* Terrorist vans attack in waves until morning (8:00). Wins when informant saved and fires/injured resolved; fails if informant hurt inside house, >6 non-gangster deaths, or any town building burns.

7. **`7.script` (`Mission7` — Multi-train & lorry level-crossing crash):**
   - *Mission::* `AddObjective`, `SetObjectiveAccomplished`, `HasObjective`, `IsObjectiveAccomplished`, `AllObjectivesAccomplished`, `GetCounter`, `StartIntervalTimer`, `StartSingleTimer`, `StopTimer`, `PauseTimer`, `ResumeTimer`, `TimerIsStarted`, `StartCutScene`, `EndCutScene`, `ShowBlackBars`, `HideBlackBars`, `PlayHint`, `PlayComment`, `IsDefaultLogicPositive`, `IsDefaultLogicNegative`, `GetDefaultCommentForEfficiency`.
   - *Timers:* `missing_person repeat` (interval), `missing_person`, `missing_lorry`, `bang` (paused/resumed), `tcs1`, `tcs2`.
   - *Triggers/VOs:* None.
   - *Objectives:* `EXTINGUISH_FIRES`, `TRANSPORT_INJURED`.
   - *Callbacks:* `Start`, `Update`, `GetMissionState`, `OnExplode`, `OnTimer`, `OnPreAction`, `OnPostAction`, `OnAbortAction`, `OnCameraTransitionFinished`, `OnStartBurning`, `SerializeTo`/`From`.
   - *Flow:* Stop trains via signals, recover `lorrySea`, tow `lorrySmoke` before `bang` explodes. Wins on all objectives done; fails on max deaths/injuries/burning houses/out-of-control fire.

8. **`8.script` (`Mission8` — Flood & dam disaster):**
   - *Mission::* `AddObjective`, `SetObjectiveAccomplished`, `IsObjectiveAccomplished`, `AllObjectivesAccomplished`, `GetCounter`, `IncCounter`, `StartIntervalTimer`, `StartSingleTimer`, `StopTimer`, `StartCutScene`, `EndCutScene`, `ShowBlackBars`, `HideBlackBars`, `PlayHint`, `PlayComment`, `IsDefaultLogicPositive`, `IsDefaultLogicNegative`, `GetDefaultCommentForEfficiency`.
   - *Timers:* `t_weather` (10s), `t_electricity` (1s), `t_update_barrels` (2s), `t_drowning` (1.7s), `t_onhouse` (1.3s), plus `t_crash1`, `t_sink1/2`, `t_waggon`, and cutscene timers.
   - *Triggers/VOs:* Triggers `drowningtrigger1..6`, `trigger_waggon`; VOs `vo divearea1..3`, `water_house1..4`.
   - *Objectives:* `M08_RESCUE_PERSONS`, `TRANSPORT_INJURED`, `EXTINGUISH_FIRES`.
   - *Callbacks:* `Start`, `Update`, `GetMissionState`, `GetRating`, `OnPostAction`, `OnPreAction`, `OnSquadVehicleArrived`, `OnPathFinished`, `OnTimer`, `OnTrigger`, `OnMissionLeft`, `OnExplode`, `OnCheckMoveCollision`, `OnCameraTransitionFinished`, `OnPhysicsEvent`, `OnCollision`, `SerializeTo`/`From`.
   - *Flow:* Timed house collapses/sinking and waggon derailment; rescue drowning/roof/submerged victims. Wins on all objectives done; fails on `"Civil deaths" > MAX_DEAD_CIVILS`.

9. **`9.script` (`Mission9` — Blackout, hacker, elevator crash, looters):**
   - *Mission::* `AddObjective`, `SetObjectiveAccomplished`, `HasObjective`, `IsObjectiveAccomplished`, `AllObjectivesAccomplished`, `GetCounter`, `StartIntervalTimer`, `StartSingleTimer`, `StopTimer`, `StartCutScene`, `EndCutScene`, `ShowBlackBars`, `HideBlackBars`, `CloseBlackBars`, `IsCutSceneRunning`, `PlayHint`, `PlayComment`, `IsDefaultLogicPositive`, `IsDefaultLogicNegative`, `GetDefaultCommentForEfficiency`.
   - *Timers:* `t_morning` (5s), `t_u_marauders` (1.7s), `t_lift0..2`, `t_marauders`, `t_bank burn`, `t_explode`, cutscene timers.
   - *Triggers/VOs:* `trigger marauder1..4` (no VOs).
   - *Objectives:* `EXTINGUISH_FIRES`, `TRANSPORT_INJURED`, `REMOVE_VEHICLES`, `M09_TRANSPORT_MARAUDER`, `M09_TRANSPORT_HACKER`.
   - *Callbacks:* `Start`, `Update`, `GetMissionState`, `GetRating`, `OnCheckCommand`, `OnPostAction`, `OnPreAction`, `OnPathFinished`, `OnTimer`, `OnTrigger`, `OnMissionLeft`, `OnExplode`, `OnHalt`, `OnPhysicsEvent`, `UpdateCutScene`, `OnCameraTransitionFinished`, `SerializeTo`/`From`.
   - *Flow:* Multi-phase progression: pileup/hacker -> `LiftCrash()` -> `SetupMarauders()` -> bank fire cutscene. Fails if marauder escapes, >5 civil deaths, >12 injuries, or >7 burning houses.

10. **`10.script` (`Mission10` — Fireworks factory explosion):**
    - *Mission::* `AddObjective`, `RemoveObjective`, `SetObjectiveAccomplished`, `HasObjective`, `IsObjectiveAccomplished`, `AllObjectivesAccomplished`, `GetCounter`, `StartIntervalTimer`, `StartSingleTimer`, `StopTimer`, `TimerIsStarted`, `StartCutScene`, `EndCutScene`, `ShowBlackBars`, `HideBlackBars`, `PlayHint`, `PlayComment`, `IsDefaultLogicPositive`, `IsDefaultLogicNegative`, `GetDefaultCommentForEfficiency`.
    - *Timers:* `TIMER_NAME_UPDATE_FIREWORK`, `TIMER_NAME_UPDATE_OWNER`, `TIMER_NAME_UPDATE_TRIGGER` (interval), `spark_timer1..5`, collapse/cutscene timers.
    - *Triggers/VOs:* `NAME_TRIGGER_COLLAPSING_INNER`, `NAME_TRIGGER_COLLAPSING_OUTER` (no VOs).
    - *Objectives:* `EXTINGUISH_FIRES`, `TRANSPORT_INJURED`, `M10_TRANSPORT_FACTORYOWNER`.
    - *Callbacks:* `Start`, `GetMissionState`, `GetRating`, `OnCheckCommand`, `OnPhysicsEvent`, `OnCameraTransitionFinished`, `OnPostAction`, `OnSquadArrived`, `OnMissionLeft`, `OnCheckMoveCollision`, `OnPreAction`, `OnAbortAction`, `OnPathFinished`, `OnStartBurning`, `OnStopBurning`, `OnTrigger`, `OnTimer`, `SerializeTo`/`From`.
    - *Flow:* Sparks spread fires until burning houses <= 1 and injured <= 3; arrest hostile owner. Fails on max deaths/injuries, too many burning houses, or owner escape.

11. **`11.script` (`Mission11` — Airport terminal fire & airliner landing):**
    - *Mission::* `AddObjective`, `StartIntervalTimer`, `StartSingleTimer`, `StopTimer`, `TimerIsStarted`, `StartCutScene`, `EndCutScene`, `ShowBlackBars`, `HideBlackBars`, `IsCutSceneRunning`, `PlayHint`, `PlayComment`, `SetObjectiveAccomplished`, `IsObjectiveAccomplished`, `GetCounter`, `IsDefaultLogicNegative`, `IsDefaultLogicPositive`, `AllObjectivesAccomplished`, `GetDefaultCommentForEfficiency`.
    - *Timers:* `t_u_roof` (1s interval), `t_plane_sound` (0.1s), `t_hint2` (11m), `t_plane` (14m), crash/gate timers.
    - *Triggers/VOs:* Triggers `trigger h1/h3/h4/h7`, `trigger_camera`, `trigger_wave0..3`; VOs `area1`, `area2`, `area roof`, `debris_area`, `vo_inside_airport`, `vo_gate`.
    - *Objectives:* `TRANSPORT_INJURED`, `EXTINGUISH_FIRES`.
    - *Callbacks:* `Start`, `GetMissionState`, `GetFailReason`, `GetFailComment`, `GetSuccessComment`, `GetRating`, `OnCollision`, `OnPostCommand`, `OnPostAction`, `OnPreAction`, `OnCheckCommand`, `OnPathFinished`, `OnTimer`, `UpdateCutScene`, `OnTrigger`, `OnSquadArrived`, `OnSquadVehicleArrived`, `OnStartBurning`, `OnObjectFullburned`, `OnCameraTransitionFinished`, `SerializeTo`/`From`.
    - *Flow:* Clear runway `debris_area` before 14m `t_plane` landing. Fails on plane crash, out-of-control fire, or `"Civil deaths" > 6`.

12. **`12.script` (`Mission12` — Offshore oil rig):**
    - *Mission::* `StartIntervalTimer`, `StartSingleTimer`, `StopTimer`, `AddObjective`, `HasObjective`, `IsObjectiveAccomplished`, `SetObjectiveAccomplished`, `PlayComment`, `PlayHint`, `StartCutScene`, `EndCutScene`, `ShowBlackBars`, `HideBlackBars`, `IsCutSceneRunning`, `GetCounter`, `IsDefaultLogicNegative`, `IsDefaultLogicPositive`, `AllObjectivesAccomplished`, `GetDefaultCommentForEfficiency`.
    - *Timers:* `treburn` (5s), `tcontam` (2s), `tpanic` (1.7s), `oileffect` (0.25s), `Hint2` (4m), `Hint3` (8m), `endcs`.
    - *Triggers/VOs:* No `OnTrigger`; VOs `area burn`, `area contam0/1`, `jumppos`, `jumptargetpos`.
    - *Objectives:* `EXTINGUISH_FIRES`, `TRANSPORT_INJURED`, `RESCUE_DROWNING_PERSONS`, `DECONTAMINATE_PERSONS` (dynamic).
    - *Callbacks:* `Start`, `GetMissionState`, `GetFailReason`, `GetFailComment`, `GetSuccessComment`, `GetRating`, `OnPostAction`, `OnSquadVehicleArrived`, `OnTimer`, `OnExplode`, `OnCameraTransitionFinished`, `SerializeTo`/`From`.
    - *Flow:* `burn` reignites every 5s until `switch oil` is toggled; workers jump into water. Fails on `"Person deaths" > 5` or `"Burning Objects" + "Burnt Objects" > 80`.

13. **`13.script` (`Mission13` — Collapsing road bridge):**
    - *Mission::* `AddObjective`, `RemoveObjective`, `SetObjectiveAccomplished`, `IsObjectiveAccomplished`, `StartSingleTimer`, `StartIntervalTimer`, `StopTimer`, `StartCutScene`, `EndCutScene`, `ShowBlackBars`, `HideBlackBars`, `IsCutSceneRunning`, `PlayHint`, `PlayComment`, `GetCounter`, `IsDefaultLogicNegative`, `IsDefaultLogicPositive`, `AllObjectivesAccomplished`, `GetDefaultCommentForEfficiency`.
    - *Timers:* `CheckMissionState` (1s), `CrackSound1..3`, `HintBridge*`, `Cutscene`, `CutsceneEnd`.
    - *Triggers/VOs:* Empty `OnTrigger`; VOs `cranetarget`, `bridge_blocker`, `StopMoveArea`, `BridgeCollapseArea`, `WaterArea`.
    - *Objectives:* `M13_CAR_TO_SAVE*`, `TRANSPORT_INJURED`, `RESCUE_DROWNING_PERSONS`, `EXTINGUISH_FIRES`.
    - *Callbacks:* `Start`, `Update`, `GetMissionState`, `GetFailReason`, `GetFailComment`, `GetSuccessComment`, `OnPhysicsEvent`, `OnCameraTransitionFinished`, `OnCheckMoveCollision`, `OnTimer`, `UpdateCutScene`, `OnTrigger`, `OnPostCommand`, `OnPostAction`, `OnPreAction`, `OnAbortAction`, `OnPathFinished`, `OnCollision`, `SerializeTo`/`From`.
    - *Flow:* Installing `VT_THW_FGRB_BLF` collapses bridge; rescue submerged/drowning victims. Fails on `"Dead Civils" > 6`, >4 submerged cars with trapped persons, or >20 burning.

14. **`14.script` (`Mission14` — Stormy railway bridge & waterfall):**
    - *Mission::* `StartSingleTimer`, `StartIntervalTimer`, `AddObjective`, `HasObjective`, `IsObjectiveAccomplished`, `SetObjectiveAccomplished`, `StartCutScene`, `EndCutScene`, `ShowBlackBars`, `HideBlackBars`, `IsCutSceneRunning`, `PlayHint`, `PlayComment`, `GetCounter`, `IncCounter`, `IsDefaultLogicNegative`, `IsDefaultLogicPositive`, `AllObjectivesAccomplished`, `GetDefaultCommentForEfficiency`.
    - *Timers:* `CheckMissionState` (1s), `FindLoc` (6m), `WaggonFallWarning` (5m), `WaggonSlide` (11m), `PersonBridge` (10m), `StartChangeWeather` (2m), cutscene timers.
    - *Triggers/VOs:* Triggers `trigger_waterfall`, `trigger_catch`, `trigger_drowning1..4`; VOs `sh_water_fluss`, `vo_placeperson`.
    - *Objectives:* `TRANSPORT_INJURED`, `EXTINGUISH_FIRES` (dynamic).
    - *Callbacks:* `Start`, `Update`, `GetMissionState`, `GetFailReason`, `GetFailComment`, `GetSuccessComment`, `OnPostCommand`, `OnCameraTransitionFinished`, `UpdateCutScene`, `OnTimer`, `OnSquadArrived`, `OnSquadVehicleArrived`, `OnCollision`, `OnTrigger`, `OnPhysicsEvent`, `OnActionTag`, `OnPostAction`, `OnPreAction`, `OnAbortAction`, `OnPathFinished`, `SerializeTo`/`From`.
    - *Flow:* Rescue trapped passengers in train waggons, `person_bridge`, and drowning victims before waterfall. Fails on `"Person deaths" > 5` or `"Burning Houses" > 3`.

15. **`15.script` (`Mission15` — Terrorist apartment siege):**
    - *Mission::* `AddObjective`, `RemoveObjective`, `SetObjectiveAccomplished`, `IsObjectiveAccomplished`, `StartIntervalTimer`, `StartSingleTimer`, `StartCutScene`, `EndCutScene`, `ShowBlackBars`, `HideBlackBars`, `IsCutSceneRunning`, `PlayHint`, `PlayComment`, `GetCounter`, `IsDefaultLogicNegative`, `IsDefaultLogicPositive`, `AllObjectivesAccomplished`, `GetDefaultCommentForEfficiency`.
    - *Timers:* `CheckMissionState` (1s), `CheckBurnStatus` (1.5s), `TerroristsFlee` (25m), `endcutscene` (4s).
    - *Triggers/VOs:* Triggers `trigger_terroristhouse`, `trigger_asf`, `trigger_limousine`; VO `vo_nearwindow`.
    - *Objectives:* `EXTINGUISH_FIRES`, `TRANSPORT_INJURED`, `M15_TERRORISTS_DISARMED`.
    - *Callbacks:* `Start`, `Update`, `GetMissionState`, `GetFailReason`, `GetFailComment`, `GetSuccessComment`, `OnPhysicsEvent`, `OnCameraTransitionFinished`, `OnSquadVehicleArrived`, `OnPersonInjured`, `OnHit`, `OnStartBurning`, `OnMissionLeft`, `OnTimer`, `OnTrigger`, `OnPostAction`, `OnPreAction`, `OnAbortAction`, `OnPathFinished`, `SerializeTo`/`From`.
    - *Flow:* Armed terrorists fire from `terroristhouse` windows and flee by car or on foot if triggered/at 25m. Fails on `"Dead Civils" > 8`, `"Injured Persons" > 30`, town/castle burning, or terrorist escape.

16. **`16.script` (`Mission16` — Rock festival fire & rowdies):**
    - *Mission::* `AddObjective`, `RemoveObjective`, `SetObjectiveAccomplished`, `IsObjectiveAccomplished`, `StartIntervalTimer`, `StartSingleTimer`, `StopTimer`, `StartCutScene`, `EndCutScene`, `ShowBlackBars`, `HideBlackBars`, `IsCutSceneRunning`, `PlayHint`, `PlayComment`, `GetCounter`, `IncCounter`, `IsDefaultLogicNegative`, `IsDefaultLogicPositive`, `AllObjectivesAccomplished`, `GetDefaultCommentForEfficiency`.
    - *Timers:* `CheckMissionState` (1s), `PylonManFall` (660s), `HintPylonManFall` (480s), `spark_timer1..10` (30s), `endcutscene`.
    - *Triggers/VOs:* `triggerfrontgate`, `triggerpylon` (commented), virtual house `virtualhouse`.
    - *Objectives:* `EXTINGUISH_FIRES`, `TRANSPORT_INJURED`, `M16_ROWDIES` (dynamic).
    - *Callbacks:* `Start`, `Update`, `GetMissionState`, `GetFailReason`, `GetFailComment`, `GetSuccessComment`, `OnPhysicsEvent`, `OnCameraTransitionFinished`, `OnStartBurning`, `OnStopBurning`, `OnSquadArrived`, `OnTimer`, `OnExplode`, `OnTrigger`, `OnPostAction`, `OnPostCommand`, `OnPreAction`, `OnCheckCommand`, `OnAbortAction`, `OnPathFinished`, `SerializeTo`/`From`.
    - *Flow:* Extinguish spreading stage fires, rescue `pylonman` before 660s, calm/contain rowdies. Fails on `"Dead Civils" > 7`, `"Injured Persons" > 40`, or `"Burning Houses" > 0`.

17. **`17.script` (`Mission17` — Arctic research station & radioactive incident):**
    - *Mission::* `AddObjective`, `HasObjective`, `SetObjectiveAccomplished`, `IsObjectiveAccomplished`, `StartSingleTimer`, `TimerIsStarted`, `StartCutScene`, `EndCutScene`, `ShowBlackBars`, `HideBlackBars`, `IsCutSceneRunning`, `PlayHint`, `PlayComment`, `GetCounter`, `IsDefaultLogicNegative`, `IsDefaultLogicPositive`, `AllObjectivesAccomplished`, `GetDefaultCommentForEfficiency`.
    - *Timers:* `decont` (1200s), `crash` (1–20s), `tcs1*`, `tcs2*`, `tcsGenerator`.
    - *Triggers/VOs:* 11 triggers (`triggerDome`, `triggerRadioactive`, `triggerPlateau*`, etc.); VOs `stayout`, `door`.
    - *Objectives:* `M17_PLACE_INJURED`, `M17_DECONTAMINATE`, `M17_SECURE_DOCUMENTS`, `EXTINGUISH_FIRES` (dynamic).
    - *Callbacks:* `Start`, `Update`, `GetMissionState`, `GetFailReason`, `GetFailComment`, `GetSuccessComment`, `OnCameraTransitionFinished`, `OnTimer`, `OnPersonKilled`, `OnActionTag`, `OnPreAction`, `OnAbortAction`, `OnPostAction`, `SerializeTo`/`From`.
    - *Flow:* Restore power to open `lab`, secure documents, decontaminate victims, rescue `injuredPlateau` before plateau collapse. Fails on `"Civil deaths" > 4`, `"Person injuries" > 15`, or lacking required units.

18. **`18.script` (`Mission18` — Airport airliner hijacking):**
    - *Mission::* `AddObjective`, `RemoveObjective`, `HasObjective`, `SetObjectiveAccomplished`, `IsObjectiveAccomplished`, `StartIntervalTimer`, `StartSingleTimer`, `StopTimer`, `TimerIsStarted`, `StartCutScene`, `EndCutScene`, `ShowBlackBars`, `HideBlackBars`, `IsCutSceneRunning`, `PlayHint`, `PlayComment`, `GetCounter`, `IsDefaultLogicNegative`, `IsDefaultLogicPositive`, `AllObjectivesAccomplished`, `GetDefaultCommentForEfficiency`.
    - *Timers:* `t_guards` (1s), `t_planearea` (1s), `t_dusk` (5s), `t_plane` (7m), `t_kill` (2m), `t_explode`, storm/bomb/burn cutscene timers.
    - *Triggers/VOs:* Triggers `trigger h3`, `trigger gangway`, `trigger_warning`, `trigger cockpit`; VOs `grenade`, `flight_pos`, `scout`, `area_lights`, `novehicles`.
    - *Objectives:* `RESCUE_INJURED`, `M18_STOP_PLANE`, `M18_CATCH_GANGSTER`, `EXTINGUISH_FIRES` (dynamic).
    - *Callbacks:* `Start`, `Update`, `GetMissionState`, `GetFailReason`, `GetFailComment`, `GetSuccessComment`, `OnSquadArrived`, `OnPostCommand`, `OnPostAction`, `OnPreAction`, `OnSquadVehicleArrived`, `OnTimer`, `OnPathFinished`, `OnExplode`, `OnCameraTransitionFinished`, `OnStartBurning`, `OnTrigger`, `OnCheckMoveCollision`, `OnPersonInjured`, `OnHit`, `SerializeTo`/`From`.
    - *Flow:* Stop tanker refueling before 7m takeoff, neutralize/negotiate guards, storm plane, arrest `colonel`, extinguish plane. Fails on max dead/injured, bomb explosion, plane takeoff, or gangster escape.

19. **`19.script` (`Mission15` class name — Road tunnel smoke & collapse):**
    - *Mission::* `StartSingleTimer`, `StartIntervalTimer`, `StopTimer`, `AddObjective`, `RemoveObjective`, `IsObjectiveAccomplished`, `SetObjectiveAccomplished`, `StartCutScene`, `EndCutScene`, `ShowBlackBars`, `HideBlackBars`, `IsCutSceneRunning`, `PlayHint`, `PlayComment`, `GetCounter`, `IsDefaultLogicNegative`, `IsDefaultLogicPositive`, `AllObjectivesAccomplished`, `GetDefaultCommentForEfficiency`.
    - *Timers:* `CheckMissionState` (1s), `dust`, `CheckEnclosed` (5m), `collapse` (5m after entry), cutscene/debris timers.
    - *Triggers/VOs:* Triggers `trigger_inside`, `trigger_room_inside`; VOs `vo_debris_area`, `squad_place`.
    - *Objectives:* `TRANSPORT_INJURED`, `EXTINGUISH_FIRES`, `M19_EVACUATE_CIVILS`.
    - *Callbacks:* `Start`, `Update`, `GetMissionState`, `GetFailReason`, `GetFailComment`, `GetSuccessComment`, `OnPhysicsEvent`, `OnCollision`, `OnCameraTransitionFinished`, `OnStartBurning`, `OnMissionLeft`, `OnTimer`, `OnSquadArrived`, `OnSquadVehicleArrived`, `OnTrigger`, `OnPostAction`, `OnPreAction`, `OnAbortAction`, `OnPathFinished`, `SerializeTo`/`From`.
    - *Flow:* Entering tunnel starts 5m `collapse` timer; `panel` turns on ventilation fans to clear toxic smoke. Fails on `"Civil deaths" > 3`.

20. **`20.script` (Earthquake & tsunami two-scene finale):**
    - *Mission::* `StartSingleTimer`, `StartIntervalTimer`, `StopTimer`, `TimerIsStarted`, `AddObjective`, `HasObjective`, `IsObjectiveAccomplished`, `SetObjectiveAccomplished`, `StartCutScene`, `EndCutScene`, `ShowBlackBars`, `HideBlackBars`, `CloseBlackBars`, `IsCutSceneRunning`, `PlayHint`, `PlayComment`, `GetCounter`, `IncCounter`, `IsDefaultLogicNegative`, `IsDefaultLogicPositive`, `AllObjectivesAccomplished`, `GetDefaultCommentForEfficiency`.
    - *Timers:* `t_weather` (10s), `t_u_marauders` (1.7s), `t_collapse` (9m), `t_fadeout` (4s), `t_collapse1/2`, `t_marauders_a/b`, cutscene timers.
    - *Triggers/VOs:* Triggers `highway`, `skyscraper`; VOs `vo divearea1..4`, `area harbor`, `area shop`, `area collapsing1/2`, `area_water`, `boatpoint`.
    - *Objectives:* `TRANSPORT_INJURED`, `EXTINGUISH_FIRES`, `M20_CATCH_MARAUDERS` (Scene 2).
    - *Callbacks:* `Start`, `GetMissionState`, `GetFailReason`, `GetFailComment`, `GetSuccessComment`, `OnCheckCommand`, `OnPostCommand`, `OnPreAction`, `OnPostAction`, `OnAbortAction`, `OnHit`, `OnTimer`, `OnPathFinished`, `OnHalt`, `OnExplode`, `OnStartBurning`, `OnTrigger`, `OnCheckMoveCollision`, `OnCameraTransitionFinished`, `OnPhysicsEvent`, `SerializeTo`/`From`.
    - *Flow:* Scene 1 (`s3`) transitions to flooded Scene 2 (`s2`) once `"Injured Persons" <= 5`, adding sunken vehicles, collapsing houses, and looters. Fails on `"Civil deaths" > 10`, `"Burning Houses" >= 14`, or marauder escape.

21. **`tutorial.script` (`Tutorial` — 3-station training):**
    - *Mission::* `StartIntervalTimer`, `StartSingleTimer`, `IsCommentPlaying`, `PlayComment`, `StartCutScene`, `EndCutScene`, `ShowBlackBars`, `HideBlackBars`, `CloseBlackBars`, `AddObjective`, `HasObjective`, `IsObjectiveAccomplished`, `SetObjectiveAccomplished`, `RemoveAllObjectives`.
    - *Timers:* `timer_checkmission` (0.3s interval), `timer_endcutscene2..4`, `timer_grenade`, `timer_endtutorial` (`Game::ScheduleMissionStart(1, true)`).
    - *Triggers/VOs:* Triggers `trigger_field_fire`, `trigger_field_smoke`, `trigger_field_dummy`, `trigger_field_house`; VO `vo_doorblock`.
    - *Objectives:* Sequential `M21_01`..`M21_46` (no `GetCounter`).
    - *Callbacks:* `IsTutorial`, `OnJumpToEntryPoint`, `Start`, `GetMissionState`, `GetFailReason`, `GetRating`, `OnCheckCommand`, `OnCheckSendToTarget`, `OnPreCommand`, `OnPostCommand`, `OnHit`, `OnCheckMoveCollision`, `OnCameraTransitionFinished`, `OnTimer`, `UpdateCutScene`, `OnPreAction`, `OnPostAction`, `OnSquadVehicleArrived`, `OnMissionLeft`, `OnPathFinished`, `OnTrigger`.
    - *Flow:* `timer_checkmission` advances `TutorialState` step-by-step across fire, medical, and police stations, ending in `MISSION_SUCCEEDED` (no fail condition).
