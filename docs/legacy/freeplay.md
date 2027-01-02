# Freeplay engine, `fp_params_*.xml`, and `EFP*` events

Research for **Stage S7** of [script-roadmap.md](../script-roadmap.md). Sources (read-only):
- Base game (`911 - First Responders/Data/Specs/`): `fp_params_endless.xml`, `fp_params_endless_d.xml` (Deluxe), `fp_params_challenge.xml`, `fp_params_endless_mp.xml`.
- Mods: `BFERF v1.0.2/Specs/fp_params_endless*.xml`, `Kralovske Hradiste mod/Specs/fp_params_endless*.xml`, and their `Scripts/Game/Mission/{fp,mp}_freeplay.script` and command scripts.
- OpenEmery codebase: `src/script/src/api/{freeplay.cpp,game_queries.cpp}`, `src/script/generated/legacy_api*.cpp`, `src/server/src/session.cpp`.

Confidence markers used throughout:
- **confirmed** — directly observed in files, scripts or play. An OpenEmery
  test or log establishes only what OpenEmery does. Unless attributed to a
  specific source, event formulas, distances and timings describe our director.
  Their accuracy for the original game is **unknown**.
- **likely** — inferred from parameter names, values, supervisor keys, and mod behaviour; not verified against the original binary.
- **unknown** — exact formula, threshold, or engine-internal detail not observable from data files alone.

---

## 1. How freeplay works in base game, BFERF, and KH

### Base game (script-less)
- **confirmed:** `911 - First Responders/Data/Scripts/Game/Mission/` has **no** `fp_freeplay.script`, `fp_challenge.script`, or `mp_freeplay.script`.
- **confirmed:** Base freeplay and challenge maps (`freeplay.e4m`, `freeplay_d.e4m`, `multiplayer.e4m`) are driven entirely by the C++ engine using `Specs/fp_params_<mode>.xml` and map objects/triggers/virtual objects.

The US multiplayer **map** is `Maps/multiplayer.e4m`. In a LAN session OpenEmery maps
that name to the multiplayer free play mode for parameter and script lookup. Mods can
supply `Scripts/Game/Mission/mp_freeplay.script`.

### BFERF v1.0.2
- **confirmed:** `Scripts/Game/Mission/fp_freeplay.script` and `mp_freeplay.script` define `OnLoad()` -> `start()` -> `Process::Kill(); return true;` (no `MissionScript` class).
- **confirmed:** `start()` hides map callout props (`DummyIsOelspur`, `DummyIsOelspurVerursacher`, `bombe`, `ema`, `POS_`, `gsg`, `ding`), locks random `ACTOR_OPEN_HOUSE` doors, sets civilian fire resistance, and on the hidden `Person` `"EINSATZGEBER"` queues:
  1. `bmaeinsatz_initialisierung` (BMA alarm setup)
  2. `esetzen` (only saves `Game::GetGlobalEventFrequencyFactor()` for `estart`; it does not set it to 0. Read from the decompressed `VCmdStart.script`, 2026-12-17. Events are paused by `estop`, which `BFE_ALL`'s `VCmdStartInit` runs before it spawns the stations).
- **confirmed:** OpenEmery runs `fp_freeplay.script` on the BFERF map without script errors (2026-12-17; `oe-viewer --sim` log shows the hint "Einsatzfrequenz gespeichert" from `esetzen`).
- **confirmed (play observation, 2026-12-17):** the map's prepared car accident layouts (`ccar_<n>` wrecks, `ccard_<n>` debris and people, `ccarp_<n>` injured, BFERF also `ccars_<n>`) are not shown at the start of free play; a traffic accident call brings one in. The base `freeplay.e4m` has them too. Play observation confirmed that patients must be transported and wrecks removed to complete a call. See [the simulation rules](../sim.md#free-play-start).
- **Engine and script responsibilities.** The installed base scripts contain no freeplay accident
  generator. The map supplies the layouts and the mode XML configures `EFPEventCarAccident`.
  The base command scripts `UseShears` and `LoadUp` check object flags and order equipment use
  or loading. The API also exposes `Vehicle::SetEnclosedPerson`, `Game::ShowEvent` and
  `Game::SetEventFinished`. OpenEmery runs the default event lifecycle in the engine and
  leaves custom incidents to mod scripts. Exactly when the original reuses a layout is **unknown**.
- **Confirmed on the installed freeplay maps:** the base game has 12 primary wrecks and 20 named vehicle-to-person links. BFERF has 28 primary wrecks and 50 links. Secondary wrecks can be named `ccard_*` or `ccars_*`. Some `ccard_*` vehicles in BFERF have zero flags and no patient. OpenEmery treats these as scenery (**likely**).
- **Confirmed on the base freeplay map** (`tools/e4m_survey.py`): all 20 linked vehicles
  have placement flags 2449, including bit 0 (`OF_PERSON_ENCLOSED`). The two unlinked
  vehicles (`ccard_4`, `ccard_10`) have 2448. Both scenes also place a person with the
  same name as that vehicle. In scene 10 their saved bounding boxes overlap; this alone
  does not establish entrapment. **Inferred:** a name without the flag is not an
  enclosure instruction. Explicit script calls to `SetEnclosedPerson` are separate.
- **KH also has prepared accidents.** The installed KH map uses `FCM_*` scene names. Its `FOXCallManager` script assigns trapped victims and its `UseShears` script handles extraction. Some vehicles still have old `ccarp_*` link strings. Those strings alone do not identify a director scene.
- **confirmed:** BFERF still keeps several `EFPEvent*` entries enabled in `Specs/fp_params_endless*.xml` (medical, fire, accidents, some police, plus Deluxe `EFPBirdFlu` and `EFPZombie`).

### Elisa City (EM4Resource Edit)

**Confirmed in the installed single-player map and scripts.** Of the 41 injured
people on `Maps/freeplay.e4m`, 24 have `MVC` names and two have `OD` names.
`fp_freeplay.script` hides both groups on load. The other 15 have `Entrap_*`
names. Each is the named occupant of an `MVC_*` vehicle with the enclosed-person
flag. The startup script hides those vehicles. The `MVCEntrap` command in
`EventScript.script` shows objects by collision prefix without naming the occupants.
The multiplayer map uses the usual `ccar*` layouts.

**Inferred.** The vehicle links take effect before startup scripts run, so a trapped
person waits with the hidden wreck and needs extraction once it appears.

**OpenEmery check.** The installed-map test reveals a staged wreck and
checks the transition from a trapped occupant to a released casualty.
It does not exercise every collision variant or prove the original timing.

### FUBMP

- **Play observation.** In the original all players gather in the session
  before the host confirms and map loading begins. Players then call antennas to
  choose the units they control.
- **Confirmed in the installed mod.** `freeplaybase_mp.xml` provides two dispatch
  vehicles per service. `VCmdStart.script` numbers the four overview vehicles
  from zero and unlocks confirmation after the spawn sequence. `FOXSpawn.script`
  switches station commands on the caller, copies the caller's multiplayer owner
  to the assigned vehicles and a new hidden desk, then selects and groups the desk
  during a command availability check. That check scans the whole object list.
  The script bridge keeps command arguments separate from borrowed list results
  so a long scan cannot change which antenna is the caller.

- **Confirmed in the installed scripts.** Both `fp_freeplay.script` and `mp_freeplay.script`
  return false from `OnExplode` for vehicles and true for other objects. The vehicle branch
  also has a one-in-50 chance to check people within 150 units for scripted fire injuries.
  KH's freeplay script uses the same pattern. FUBMP's endless parameters still specify
  a 160-second mean breakdown timer. The script suppresses the default vehicle blast.

### Kralovske Hradiste mod (KH)
- **confirmed:** `Scripts/Game/Mission/fp_freeplay.script` and `mp_freeplay.script` keep the mission script alive (`//Process::Kill();` commented out) and define `object fp_freeplay : MissionScript` / `mp_freeplay : MissionScript` with `OnPreAction`, `OnExplode`, and `OnRedirectVehicle`.
- **confirmed:** `start()` runs the same `EINSATZGEBER` setup (`bmaeinsatz_initialisierung`, `esetzen`) and triggers `SpawnAll` on `"SpawnObject"`.
- **confirmed:** `VCmdStart.script` exposes `esetzen`, `estart` (restores saved frequency), `estop` (sets `0.f`), and `eboost` (sets `22.f`). `SpawnAll` calls `Game::ShowEvent("ID_FREEPLAY_EVENT_START" / "ID_FREEPLAY_EVENT_MPSTART", ...)` on `"FOXA_Start"`, assigns `TenSecondGameLoop` to `"FOXA5"`, and runs `FOXCMInit`.
- **confirmed:** `FOXCallManager.script` runs its own call generator (`FOXCMLOOP`, toggled by `FOXCMStart`) which uses `Mission::PlayHint`, `Mission::PlayComment`, `Audio::PlaySample`, and `ShowMessageTickerTextForSinglePlayer` (it does **not** call `Game::ShowEvent`).
- **confirmed:** Scripted side-events in `FOXBFEEinsatz.script` and patient transports in `VCmdHospital.script` **do** call `Game::ShowEvent(key, pos)` and `Game::SetEventFinished(id, success, rating)`.

---

## 2. Script API and current OpenEmery status

| Function | Original behaviour | Current OpenEmery status (**confirmed**) |
|---|---|---|
| `bool Game::IsFreeplay()` | True in freeplay/challenge modes (**confirmed**) | Reads the [simulation flag](../../src/script/src/api/game_queries.cpp), false without a simulation. |
| `float Game::GetGlobalEventFrequencyFactor()` | Returns current global multiplier for engine events (**confirmed**) | Reads the simulation factor, 1 without a simulation. |
| `void Game::SetGlobalEventFrequencyFactor(float)` | Zero pauses engine events (**confirmed**) | Sends SetEventFrequency. The [director](../../src/sim/src/freeplay.cpp) clamps negative values to zero and substitutes 1 for non-finite values. |
| `int Game::ShowEvent(const char* key, Vector pos)` | Returns an event ID (**confirmed**). Exact alert and marker effects are **likely**. | The [binding](../../src/script/src/api/freeplay.cpp) submits a localized event at the position and returns its active ID or zero. |
| `bool Game::SetEventFinished(int id, bool success, int score)` | Closes the event (**confirmed**). Exact score and marker handling are **likely**. | Returns false for an inactive ID. For an active ID it submits completion and returns true. The simulation adds score on success and subtracts it on failure. |

- The [server](../../src/server/src/session.cpp) reads the mode parameter file through
  `read_freeplay_params`, falling back to the endless file if the selected file is missing.
  See the [behaviour register](../assumptions.md#freeplay-traffic-and-money) for timing and budget checks.
- **confirmed (XML quirk):** Both BFERF and KH `fp_params_*.xml` comment out `<EFPBomber>` line by line: `<!--<EFPBomber> <!-- Gangster ... -->`, then `<!--<Enabled value = "0" />`, field lines, `<!-- MaxDistance: ... -->`, `<!--<MaxDistance .../>`, ..., and the last comment runs from `<!--<Armed .../>` to `</EFPBomber>-->`. Every comment ends at its first `-->`, so nothing is nested and all 23 `fp_params_*.xml` / `freeplayparameters.xml` of the base game, BFERF and KH are well-formed (pugixml reads them, 2026-12-17). Until 2026-12-17 `read_freeplay_params` stripped comments counting `<!--` as nesting; that swallowed real elements and failed with "Start-end tags mismatch", so BFERF started with the defaults (0 money instead of `StartBudget` 4,000,000). It now parses the text as it is. `read_legacy_xml` also drops an end tag that closes no open element (a block commented out by its start tag only), OpenEmery's leniency.

---

## 3. `Specs/fp_params_*.xml` structure

All scalar tags under `<freeplayparameters>` use `value="..."`.

### Top-level scalar parameters

| Tag | Base Endless | Base Deluxe | Base Challenge | Base MP | BFERF | KH | Meaning & confidence |
|---|---|---|---|---|---|---|---|
| `MinDurationBetweenEvents` | `30.0` | `30.0` | `30.0` | `20.0` | `70.0` | `70.0` | Minimum seconds between two engine-generated events (**likely**). |
| `MaxIdleDuration` | `5.0` | `5.0` | `5.0` | `10.0` | `120.0` | `120.0` | Seconds after the last event closes before the initial frequency boost applies again while idle (**likely**). |
| `Seed` | `0` | `0` | `0` | `0` | `0` | `0` | RNG seed (`0` = time/random seed) (**likely**). |
| `BuyFactor` | `10.0` | `10.0` | `10.0` | `10.0` | `0.0` | `0.0` | Multiplier on vehicle purchase price (`0.0` in mods = free/disabled base shop) (**likely**). |
| `SellFactor` | `0.5` | `0.5` | `0.5` | `0.5` | `0.0` | `0.0` | Refund fraction when sending/selling a unit back (**likely**). |
| `GlobalEventFrequencyFactor` | `1.0` | `1.0` | `1.0` | `2.0` | `2.0` | `2.0` | Initial value of `Game::GetGlobalEventFrequencyFactor()`; scales all `AverageFrequency` values (**confirmed**). |
| `TimeSpeedFactor` | `1.0` | `1.0` | `1.0` | `1.0` | `1.0` | `1.0` | Game-clock speed multiplier (**likely**). |
| `StartBudget` | `75000` | `80000` | `75000` | `160000` | `4000000` | `4000000` | Starting money (**confirmed**). |
| `MaxBudget` | `160000` | `450000` | `160000` | `300000` | `300000000` | `300000000` | [Income cap](#noon-income-in-911) (**confirmed** on the 911 local payout path). |
| `Earnings` | `30000` | `45000` | `30000` | `90000` | `0` | `0` | Paid at noon in one [Deluxe run](compatibility-checks.md#freeplay-clock-and-budget) and on [911 morning crossings](#noon-income-in-911). |
| `SquadPriceGrowth` | `30.0` | `30.0` | `30.0` | `20.0` | `0.0` | `0.0` | Percentage/rate by which unit prices scale over time or per purchase (**unknown** exact formula). |
| `MaxParkingSpace` | `35` | `35` | `35` | `50` | `140` | `140` | Maximum vehicles allowed in base/on map at once (**likely**). |
| `InitialEventFrequencyBoost` | `100000.0` | `100000.0` | `100000.0` | `100000.0` | `1000.0` | `1000.0` | Multiplier on event chances at startup and after an idle spell (**likely**). |
| `InitialEventWaitDuration` | `5.0` | `5.0` | `5.0` | `5.0` | `120.0` | `80.0` | Seconds after start before the first engine event can spawn (**likely**). |
| `TimeActivePlayerSwitchMP` | — | — | — | — | `400.0` | `400.0` | Cooldown/interval (s) for switching active player/units in MP (**unknown**). |
| `starttime` | `7:30` | `7:30` | `7:30` | `7:30` | `6:00` | `10:00` (`8:00` MP) | Initial time of day (`HH:MM`) (**confirmed**). |
| `InitialScorePerMinute` | `500.0` | `500.0` | `500.0` | `500.0` | `500.0` | `500.0` | Base score awarded per minute (**likely**). |
| `InnocentPersonWoundedPermanentPenalty` | `75.0` | `75.0` | `75.0` | `75.0` | `75.0` | `75.0` | Permanent rating/score penalty when an innocent person is wounded by player (**likely**). |
| `InnocentPersonKilledPermanentPenalty` | `90.0` | `90.0` | `90.0` | `90.0` | `90.0` | `90.0` | Permanent penalty when an innocent person is killed by player (**likely**). |
| `InnocentVehicleShotPermanentPenalty` | `75.0` | `75.0` | `75.0` | `75.0` | `75.0` | `75.0` | Permanent penalty when an innocent vehicle is shot by player (**likely**). |
| `RegeneratePermanentPenaltyPerMinute` | `0.001` | `0.001` | `0.001` | `0.001` | `0.001` | `0.001` | Decay rate of permanent penalty per minute (**likely**). |
| `MaxScoreStepPerMinute` | `1.0` | `1.0` | `1.0` | `1.0` | `1.0` | `1.0` | Clamp on score rate change per minute (**unknown** exact formula). |
| `CheatPenaltyMinTrafficJamRatio` | `0.5` | `0.5` | `0.5` | `0.5` | `0.5` | `0.5` | Traffic-jam ratio threshold triggering anti-cheat/stall penalty (**unknown**). |
| `CheatPenalityScaling` | `""` | `""` | `""` | `""` | `0` | `0` | Scaling factor for cheat penalty (`""` / `0` = disabled) (**unknown**). |
| `ContaminationRange` | `10.0` | `10.0` | `10.0` | `10.0` | `50.0` | `50.0` | Radius around hazmat/contaminated sources that contaminates nearby persons (**likely**). |
| `TrainCycle` | `240.0` | `240.0` | `240.0` | `240.0` | `0` | `0` | Seconds of rest before a train runs, including its first trip. Zero allows departure on the next tick if a train is present. |

Commented-out legacy tags in base XMLs (unused): `CheatPenaltyMinSpawnsBlockedPerMinute`, `CheatPenaltyMaxSpawnsBlockedPerMinute`, `BurningHousePenalty`, `BurningObjectPenalty`, `InjuredPersonPenalty`, `ContaminatedPersonPenalty`, `DeadPersonPenalty`, `DestroyedVehiclesPenalty`, `UnarmedGangsterPenalty`, `ArmedGangsterPenalty`, `HostagePenalty`.

### `<Rating>`
Controls city-chaos rating (used to gate new events and trigger Challenge-mode game over).
- `UpperLimitEasy` (`35` base / `30` deluxe / `20` challenge / `85` base MP / `50` BFERF&KH / `150` BFERF&KH MP): rating threshold for easy/low intensity (**likely**).
- `UpperLimitMedium` (`50` / `45` / `30` / `100` / `100` / `240`): medium threshold (**likely**).
- `UpperLimitHard` (`75` / `70` / `45` / `120` / `150` / `350`): hard threshold; above this, new events stop spawning until chaos drops (**likely**).
- `ChallengeAbortRatingDifference` (`100` base / `550` challenge / `200` MP / `1000` mods): excess above `UpperLimitHard` that ends a Challenge game (**likely**).
- `ScoreUpperLimitBonus` (`0.0`): bonus score when rating stays below limits (**unknown**).
- `TimeFactor` (`0.0` endless, `0.002` challenge): rate at which rating limits tighten over time in Challenge (**likely**).
- `Factor name="..."` weights per active entity (**confirmed** names):
  - `Burning Houses`: `15.0` (base), `30.0` (BFERF/KH)
  - `Burning Objects`: `8.0` (`5.0` MP), `10.0` (BFERF/KH)
  - `Gangsters`: `10.0` (`20.0` BFERF/KH)
  - `Injured Persons`: `8.0` (`5.0` MP), `20.0` (BFERF/KH)
  - `Dead Persons`: `5.0` (`3.0` MP), `5.0` (BFERF/KH)
  - `Contaminated Persons`: `10.0` (`50.0` BFERF/KH)

### `<cleanup>`
Background sweeper that removes leftover wrecks, corpses, debris, and chopped trees when no player unit/person is nearby (**likely**).
- `<wait min="..." max="..."/>` gives the cleanup delay range in seconds
  (`300..600` base, `240..480` MP, `340..580` BFERF/KH). OpenEmery uses 90% of `min`
  for the failure delay after a driver dies in a theft or amok call.
- `<choppedtree safetyradius_nopeople="8.0" safetyradius_nofire="50.0"/>`: clearance from persons and fire before deleting felled trees (**likely**).
- `<killedperson safetyradius="..."/>`: clearance before removing dead bodies (`20.0` base, `200.0` BFERF, `2000000000.0` KH to disable corpse cleanup) (**confirmed** KH disables it).
- `<deleteobject safetyradius="20.0"/>`: clearance before deleting temporary debris (**likely**).
- `<deletewreck safetyradius="..."/>`: clearance before deleting burned/destroyed wrecks (`20.0` base, `200.0` BFERF/KH) (**likely**).
- `<unburnobject safetyradius="100.0"/>`: clearance before resetting burned/charred objects (**unknown**).
- `<restoreposition safetyradius_source="10.0" safetyradius_destination="10.0"/>`: clearance for restoring displaced map props (**unknown**).
- `<sliceablecar waitmultiplier="5"/>`: extra wait multiplier for wrecks that must be cut open with shears (**likely**).

### `<timezones>`
Absent in `base_endless`, `base_challenge`, `base_mp`. Present in `base_deluxe` (9 blocks: `06:00`, `07:00`, `10:00`, `12:00`, `13:00`, `15:00`, `18:00`, `21:00`, `02:00`) and BFERF/KH (10 blocks, adding `17:00`).
Each `<timezone starttime="...">` scales ambient traffic and crime event frequencies via `<* factor="..."/>` (**likely**):
`pickpocketing`, `runningamok`, `murderer`, `shoplifting`, `vehicletraffic`, `persontraffic`, `bomber`, `rowdy`, `hostagetaking`, `arsonist`, `rabiddog`, `demonstration`, `bankrobbery`.

### `<climate initial="fair">`
Present in all files. Defines 6 `<weather>` states (`fair`, `cloudy`, `misty`, `light rain`, `heavy rain`, `thunderstorm`) with `changeduration`, `minduration`, `maxduration`, plus child tags `<fog intensity color/>`, `<rain intensity/>`, `<storm intensity speed/>`, `<flash frequencyfactor/>`, `<sound name/>`, `<sound2 name/>`, and weighted Markov `<transition state weight/>` (**confirmed**).

OpenEmery uses the active mode's climate for [live weather](../sim.md#weather). Optional
`<snow intensity="..."/>` is an OpenEmery extension, not an observed stock tag. A state
without it clears snow started by the previous climate state, but leaves independent map
or script snow alone. An explicit intensity of zero requests a thaw.

---

### Money

- **confirmed:** only the master `Specs/freeplayparameters.xml` has `InjuredSavedReward` (`100`)
  and one `Score<Name>` per event (`ScoreHeartAttack` `1000`, `ScoreFall` `250`, ...,
  `ScoreZombie` `15000`); the `fp_params_*.xml` mode files have neither. OpenEmery reads them
  from the master file into the mode's parameters (`load_freeplay_params`), a mode's own value
  winning.
- **play observation (2026-12-17):** a rescued patient earns money and a death costs money; a casualty
  event ends when its patient has left the map in an ambulance; a single-casualty event fails
  when its casualty dies, a multi-casualty one when most of them die; fire and police events do
  not fail on deaths.
- **likely** (amounts unknown; play observation does not give them): each patient taken off the map alive earns
  `InjuredSavedReward`; a finished event earns its `Score<Name>`, a failed one costs it. The name
  is the event's without `EFPEvent` / `EFP` (`EFPElectricShock` -> `ScoreElectricShock`).
  Implementation: [sim.md](../sim.md), "Free play casualties".

## 4. All 48 `<EFP*>` event types

Common child elements on every `<EFP*>` block (all use `value="..."`):
- `Enabled`: `1` = active, `0` = disabled (**confirmed**).
- `AverageFrequency`: average occurrences per 10 minutes (**likely**; scaled by `GlobalEventFrequencyFactor` and `<timezones>`).
- `Worth`: score/points awarded on completion (**likely**). Note: BFERF/KH use `ResolveValue` on several events (`Fall`, `Shock`, `FoodPoisoning`, `RandomFire`, `Cigarette`, `CarTheft`, `Arsonist`, `Pickpocketing`), either as an Em4 alias or mod-specific field (**unknown** whether base engine reads `ResolveValue`).
- `SupervisorStart`: string key for supervisor announcement/ticker on start (**confirmed**).
- `SupervisorFinish`: string key on finish (`""` in all 8 inspected files) (**confirmed**).
- `MinDurationBetweenEventsOffset`: extra cooldown seconds after this event (**likely**).

### A. Base game events (31 in Endless/Deluxe/Challenge; 13 active in Base MP)

| Event tag | `SupervisorStart` | Sub-parameters (beyond common) | Behaviour & confidence |
|---|---|---|---|
| `EFPEventFall` | `ID_SUPERV_EVENT17` | *(common only)* | An existing civilian suffers a fall and starts at 75% life. Absent in `base_mp`. |
| `EFPEventShock` | `ID_SUPERV_EVENT18` | *(common only)* | An existing civilian suffers shock and starts at 75% life. Absent in `base_mp`. |
| `EFPEventCirculatoryCollapse` | `ID_SUPERV_EVENT19` | *(common only)* | An adult civilian collapses and starts at 50% life. Absent in `base_mp`. |
| `EFPEventFoodPoisoning` | `ID_SUPERV_EVENT20` | *(common only)* | A civilian suffers food poisoning and starts at 50% life. Absent in `base_mp`. |
| `EFPEventHeartAttack` | `ID_SUPERV_EVENT21` | *(common only)* | An adult civilian suffers a heart attack and starts at 25% life. Active in all 8. |
| `EFPEventStroke` | `ID_SUPERV_EVENT22` | *(common only)* | An adult civilian suffers a stroke and starts at 25% life. Active in all 8. |
| `EFPEventFlashStrike` | `ID_SUPERV_EVENT36` | `DamageRadius` (`25`/`15`/`45`), `SearchDamageRounds` (`100`) | Samples up to `SearchDamageRounds` positions. The first hit can injure people and ignite exterior fire points within the horizontal radius. A miss still flashes. |
| `EFPRandomFire` | `ID_SUPERV_EVENT33` (`34` mods) | *(common only)* | Draws one fire point on a prop or building. An unusable point skips the call. Absent in `base_mp`. |
| `EFPEventCigarette` | `ID_SUPERV_EVENT28` | `MaxDropDistance` (`10.0` base) | Looks for fuel in the 128-unit cells touched by the drop area around an adult pedestrian. Absent in `base_mp`. |
| `EFPEventShopLifting` | `ID_SUPERV_EVENT23` | `IsArmed` (`0.5`/`0.3`), `VictimWaitTime` (`3.0`), `VictimMoveDistance` (`4.0`/`5.0`), `VictimWaveTime` (`30.0`) | Two occupants of a house named `shop`. The suspect uses the nearest `escapepath*`. The witness waits, walks outside, waves and returns. Absent in `base_mp`. |
| `EFPEventCarTheft` | `ID_SUPERV_EVENT02` | `MaxRadius` (`75.0`/`300.0`) | A civilian with an eligible prototype label boards an empty parked `stolencar` within `MaxRadius` and follows the nearest `carthief*` lane. The call opens on boarding (**confirmed**). Absent in `base_mp`. |
| `EFPEventCarAccident` | `ID_SUPERV_EVENT01` (`45` MP/mods) | `SafetyRadius` (`12`/`6`/`0.1`), `LifeDrain` (`2.0` base) | Vehicle collision/wreck with trapped/injured driver; `LifeDrain` drains victim health (**likely**). Active in all 8. |
| `EFPRabidDog` | `ID_SUPERV_EVENT15` | `Resistance` (`10000.0`), `MaxDistance` (`50.0`) | Aggressive dog attacks civilians (**likely**). Absent in `base_mp` & KH. |
| `EFPEventTrafficLightFailure` | `ID_SUPERV_EVENT37` | *(common only)* | Enabled in the installed 911 Endless Game parameters (**confirmed**). The base engineer uses `Use` on usable objects and `Repair` on vehicles. The original effect on traffic is **unknown**. Disabled in `bferf_mp`, enabled in `kh_mp`, absent in `base_mp`/`bferf_endless`/`kh_endless`. |
| `EFPEventRailwayCrossingFailure` | `ID_SUPERV_EVENT38` | *(common only)* | A pair of barriers fails open. The engineer can use either arm. Base SP/deluxe/challenge only. |
| `EFPRowdy` | `ID_SUPERV_EVENT10` | `Resistance` (`100`/`300`), `MaxDistance` (`25.0`) | Rowdy civilian attacks people/objects (**likely**). Absent in `base_mp`. |
| `EFPBomber` | `ID_SUPERV_EVENT14` | `MaxDistance` (`75`/`50`), `MinBombTime` (`90`/`120`), `MaxBombTime` (`120`/`160`), `Armed` (`75`/`100`) | Gangster plants timed bomb (**likely**). Commented out in BFERF/KH; absent in `base_mp`. |
| `EFPHostageTaking` | `ID_SUPERV_EVENT13` (`40` mods) | `TimeFlightCar` (`180`/`300`), `MaxDistance` (`50`/`150`) | At `hostages`, negotiation requests a police getaway car and resets the initial 300-second deadline to `TimeFlightCar`. Delivery within 25 m leads to `carescapepath*`. Absent in `base_mp`. |
| `EFPArsonist` | `ID_SUPERV_EVENT12` | `TimeToNextArson` (`45`/`5`), `MaxDistance` (`50`/`4`) | Arsonist sets fires periodically (**likely**). Absent in `base_mp`. |
| `EFPDemonstration` | `ID_SUPERV_EVENT11` | `MaxDistance`, `MaxAttractRadius`, `MaxDemonstrants`, `MaxMolCockTime`, `CalmDownTime` | Illegal demonstration grows up to `MaxDemonstrants` and throws Molotovs after `MaxMolCockTime` (**likely**). Disabled in `kh_mp`. |
| `EFPBankRobbery` | `ID_SUPERV_EVENT25` | `TimeInBank` (`15`/`120`/`150`), `MaxDistance` (`50.0`) | The guard holds residents in `bank` for `TimeInBank` seconds, then leaves on foot for `escapepath*`. Disabled in KH; absent in `base_mp`. |
| `EFPPickpocketing` | `ID_SUPERV_EVENT24` | `MaxDistance` (`50.0`), `Armed` (`25.0`) | The thief approaches a second civilian and turns to face them. At contact the victim protests for 20 seconds. `Armed` is a percentage. Absent in `base_mp`. |
| `EFPEventSuicideDrowning` | `ID_SUPERV_EVENT26` | `MaxDistance` (optional, metres) | An outdoor civilian follows a nearby `drowning*` path. Dispatch starts at the jump. Water entry causes injury. Enabled in `kh_mp`, disabled in `bferf_mp`, absent in `base_mp`/`bferf_endless`/`kh_endless`. |
| `EFPEventSuicideTrack` | `ID_SUPERV_EVENT26` | `ChanceChangeMind` (`50.0`) | A civilian follows a nearby `path_suicide_track*` and lies down at its end. Negotiation can persuade them to leave. Base SP/deluxe/challenge only. |
| `EFPEventSuicideWindow` | `ID_SUPERV_EVENT27` | `ChanceChangeMind` (`25`), `WaitingTime` (`180`), `WaitingTimeIncrease` (`30`) | A civilian appears at a `person_suicide_window` marker. Negotiate at the house or deploy a jump pad. Refusal extends the timer. Disabled in `base_deluxe`, BFERF, KH; absent in `base_mp`. |
| `EFPEventCivilcarDefect` | `ID_SUPERV_EVENT09` | `AverageTimeTillExplode` (`90`/`75`/`160`) | Already burning when announced. Extinguish and tow even after an explosion (play observation). XML specifies seconds and 50% spread. The exact distribution is unknown. Active in all 8. |
| `EFPGasExplosion` | `ID_SUPERV_EVENT32` | *(common only)* | Selects a prop with a single `gasexplosion` fire child. Active in all 8. |
| `EFPEventShortCircuit` | `ID_SUPERV_EVENT03` | `InjureInhousePersons` (`50`/`60`/`80`), `BurnHouse` (`50`/`100`/`80`) | Independent percentage rolls for a fire and one injured resident. Only the open house branch (one in five) can injure someone. Active in all 8. |
| `EFPRunningAmok` | `ID_SUPERV_EVENT40` | `ReactionRange`, `ShootRange`, `Spread`, `ShootPower`, `ShotDuration`, `SightAngle`, `ResistanceShot` | Armed gunman shoots civilians/police (**likely**). Active in all 8. |
| `EFPBecomingMurderer` | `ID_SUPERV_EVENT39` | `MaxDistanceToVictim` (`25.0`) | Civilian becomes murderer and attacks nearby victim (**likely**). Absent in `base_mp`. |
| `EFPEarthquake` | `ID_SUPERV_EVENT16` | `AverageNumberOfBurningHouses`, `AverageNumberOfInjuredPersons`, `CameraShakeDuration`, `CameraShakeStrength` | Schedules house fires and injuries separately over the shake duration. Active in all 8. |

**Lightning radius is uncertain.** The installed base `fp_params_endless.xml`
labels `DamageRadius` in metres and supplies 25 with 100 search rounds.
OpenEmery compares that number directly to scene distances. The fallback
value of 5 applies only if the field is absent. Multiplying every distance
by a single scale would change this search and several unrelated event
types. A controlled comparison of strike locations is still needed.

### B. Base multiplayer-only events (4 in `base_mp`; 2 adopted by BFERF/KH)

| Event tag | `SupervisorStart` | Sub-parameters | Availability & behaviour |
|---|---|---|---|
| `EFPBombExplosion` | `ID_SUPERV_EVENT41` | *(common only)* | `base_mp` only. Selects a prop with a single `bombexplosion` fire child. The alternate announcement is `ID_SUPERV_EVENT42`. |
| `EFPForestFire` | `ID_SUPERV_EVENT44` | `BurnRange` (`500.0`) | `base_mp` only: forest fire spreading within `BurnRange` (**likely**). |
| `EFPRiotMob` | `ID_SUPERV_EVENT43` | `InfectRadius`, `ChanceMolotovFire`, `MinMobSize`, `MaxMobSize`, `MolotovPause` | `base_mp`, BFERF, KH: violent mob recruiting bystanders and throwing Molotovs (**likely**). |
| `EFPPunchFest` | `ID_SUPERV_EVENT46` | `InfectRadius`, `MinPunchFestSize`, `MaxPunchFestSize` | `base_mp`, BFERF, KH: mass brawl recruiting bystanders (**likely**). |

OpenEmery plays out `EFPRunningAmok`, `EFPRowdy`, `EFPBecomingMurderer`, `EFPDemonstration`,
`EFPRiotMob` and `EFPPunchFest` with the parameters above (docs/sim.md "Gangsters and crowds").
How the original uses them was not watched: what they do there is **likely** (from the names
and values), and so are the units (metres for the distances, world units for `InfectRadius`).

### C. Deluxe-only events (13 in `base_deluxe`; 4 in BFERF; 0 in KH)

| Event tag | `SupervisorStart` | Sub-parameters | Availability & behaviour |
|---|---|---|---|
| `EFPBirdFlu` | `ID_SUPERV_EVENT_D01` | `ContamRange` (`5.0`) | `base_deluxe` & BFERF (enabled): contaminated birds/area (**likely**). |
| `EFPHail` | `ID_SUPERV_EVENT_D02` | `MinVictims` (`4`), `MaxVictims` (`8`), `MinDamagedVehicles` (`1`), `MaxDamagedVehicles` (`3`) | `base_deluxe` only. Requires rain intensity of at least 0.5. Draws separate counts of pedestrians and vehicles, excluding the upper bounds. |
| `EFPAmokDrive` | `ID_SUPERV_EVENT_D03` | `MaxPathDistance` (`2000.0`), `MinDurationBetweenEventsOffset` (`30.0`) | `base_deluxe` (enabled), BFERF (`Enabled=0`). A civilian car on a path needs an `amokdrivepath*` lane strictly within range and a separate `escapepath*` for its driver (**confirmed**). |
| `EFPSaboteur` | `ID_SUPERV_EVENT_D04` | `SaboteurTime` (`15`), `WaitTime` (`30`), `AverageTimeTillExplode` (`90`), `MinDurationBetweenEventsOffset` (`60`) | `base_deluxe` only: saboteur plants explosive/sabotages object (**likely**). |
| `EFPTrafficJam` | `ID_SUPERV_EVENT_D05` | `NumCarsStart` (`20`), `NumCarsFinish` (`10`), `CountdownTime` (`300.0`) | `base_deluxe` only: traffic congestion threshold event (**likely**). |
| `EFPHydrantDamaged` | `ID_SUPERV_EVENT_D06` | *(common only)* | `base_deluxe` only: burst hydrant flooding/requiring repair (**likely**). |
| `EFPMissingPerson` | `ID_SUPERV_EVENT_D07` | `InjureFactor` (`0.1`) | `base_deluxe` only: missing person search (**likely**). |
| `EFPHomicide` | `ID_SUPERV_EVENT_D08` | `AttractorRadius` (`1000.0`) | `base_deluxe` only: homicide investigation (**likely**). |
| `EFPRadioactiveCloud` | `ID_SUPERV_EVENT_D09` | `ContaminationRadius` (`1000.0`) | `base_deluxe` only: radioactive hazard cloud (**likely**). |
| `EFPSniper` | `ID_SUPERV_EVENT_D10` | `MinDurationBetweenEventsOffset` (`30.0`) | `base_deluxe` only: sniper incident (**likely**). |
| `EFPElectricShock` | `ID_SUPERV_EVENT_D11` | `AreaRadius` (`100.0`) | `base_deluxe` (enabled), BFERF (`Enabled=0`). A live `ebox*` shocks passersby until a worker uses it. |
| `EFPZombie` | `ID_SUPERV_EVENT_D12` | `IgnoreDate` (`0`) | `base_deluxe` & BFERF (enabled): Halloween/date-gated zombie event (**likely**). |
| `EFPSylvester` | `ID_SUPERV_EVENT_D13` | `Duration` (`90.0`), `IgnoreDate` (`0`) | `base_deluxe` only: New Year's Eve fireworks/fires (**likely**). |

### Earthquakes and electrical boxes

An earthquake starts with `earthquake.wav` and camera shake. The default
duration is five seconds and strength is 20. Both averages are floats, with
defaults of three buildings and eight patients. Each count is independently
scaled by 0.75 to 1.25, then rounded to a whole number. Over the shake,
fires and injuries follow independent schedules. A missed draw can be retried
and any remaining draws are attempted at the end. The first fire anchors the
call. Without a fire, OpenEmery announces an existing injured civilian when
the shaking stops. An empty scene produces no task. The director caps each
count at 64 and approximates the two building pools with ordinary and open
houses. It tracks direct fires, including fires at interior points.

The Deluxe electrical fault requires a map object whose name starts with
`ebox`. The chosen box gains `OF_USABLE`. Until repaired, it repeatedly checks
outdoor people within `AreaRadius` (default 250 world units), including new
arrivals. Having the `Use` command protects a worker. Other exposed people
suffer an energy injury and start at half their maximum life. The positional
`electricity01.wav` cue first plays after 10–15 seconds and repeats every
4–6.5 seconds. A completed four-second `Use` removes the flag and stops the
hazard. OpenEmery uses a horizontal radius and has no spark particles yet.

Clear the fires or repair the box and rescue the patients. A death starts
a failure delay of 90% of the minimum cleanup wait.

### Explosion sites and hail

Gas and bomb incidents activate the fire child of a matching prop and play one
positional sound at the marker. Gas uses the fifth or sixth destruction sample,
bombs use the third or fourth. The marker material controls the fire and blast.
OpenEmery tracks the selected marker to completion. The gas site's nearby fuel
check, clearing cold points in the area and attributing secondary fires to the
incident remain open.

Hail lasts ten seconds, with rain intensity 0.25 during the storm and a single
non-positional hailstorm sample. Each group spreads its hits over that time.
The first damaged vehicle anchors the call. If no vehicle is hit, the call
opens at the end of the storm on a patient. A storm with no targets leaves
no task. OpenEmery uses available outdoor civilians and unowned ground vehicles
with fire data. It stops each damaged car, sets its energy to zero, starts
smoke and reserves it for recovery. The call stays open for patients, smoking
cars and wrecks. A death starts the failure delay at 90% of the minimum cleanup
wait. A simultaneous wreck also makes the death fatal to the task immediately.
The exact eligibility of squad units and passenger evacuation remain open.

---

## 5. What OpenEmery needs for Stage S7

This is the original planning checklist. For implementation status see section 2 and [the simulation notes](../sim.md).

Per [script-roadmap.md](../script-roadmap.md), Stage S7 has two parts:

### Part 1: BFERF / KH freeplay support (immediate priority)
1. **Lenient `fp_params_*.xml` loader:**
   - Parse `<freeplayparameters>` (`StartBudget`, `MaxBudget`, `Earnings`, `BuyFactor`, `SellFactor`, `GlobalEventFrequencyFactor`, `TimeSpeedFactor`, `starttime`, `ContaminationRange`, `<Rating>`, `<cleanup>`, `<timezones>`, `<climate>`, and `<events>`).
   - Strip nested `<!-- ... -->` comments leniently so BFERF/KH's commented `<EFPBomber>` block loads without error.
2. **Real `Game::ShowEvent` and `Game::SetEventFinished`:**
   - Store active freeplay events in `oe::sim::Simulation` (ID, title/string key, position, status) so state is deterministic and replicated in multiplayer.
   - `Game::ShowEvent(key, pos)` creates an active event, emits a map marker/minimap alert + localized message, and returns the new event ID.
   - `Game::SetEventFinished(id, success, score)` closes the event, removes the marker, updates score/money if applicable, and returns `true` when `id` was active.
3. **Simulation-owned `GlobalEventFrequencyFactor`:**
   - Move `g_event_frequency_factor` from local script static into `oe::sim::Simulation` (initialized from `fp_params_*.xml`) so `esetzen` / `estart` / `estop` / `eboost` work deterministically and in MP.
4. **Clock and weather initialization:**
   - Initialize sim time of day from `starttime` and `TimeSpeedFactor`, and initial weather from `<climate initial="..."/>`.

### Part 2: Base-game script-less freeplay engine (`EFP*`)
1. **Event scheduler:** periodic tick gated by `GlobalEventFrequencyFactor > 0`, `InitialEventWaitDuration`, `MinDurationBetweenEvents`, `MaxIdleDuration`, `<timezones>` multipliers, and `<Rating>` `UpperLimitHard`.
2. **`EFP*` event generators:** implement the 31 base + 4 MP + 13 Deluxe event types on top of existing sim primitives (injure/contaminate/kill person, ignite house/object, spawn gangster/riot/traffic wreck, camera shake), starting with the medical, fire, accident, and basic crime events that BFERF/KH also leave enabled.
3. **`<cleanup>` & `<Rating>` loop:** periodic safe removal of wrecks/debris/corpses (respecting `safetyradius`) and Challenge-mode rating/abort evaluation.
4. **`EditorScript::` support** (M8, as scoped in S7).

## Industry clouds

**Confirmed** in the maps: a building, a `contam3` particle object and a trigger area share a name.
`freeplay.e4m` has `industry_contam02` (`Industry/facility04`, the chemical plant beside the bridge) and
`industry_contam03` (`TrainStation/servicehall01`, the warehouse at the docks); `multiplayer.e4m` has
`industry_contam01` to `05`. `Em4.exe` holds the name `industry_contam`, no script does. **Likely** the
engine starts the cloud and contaminates the area when the building burns; nobody has seen it yet.
OpenEmery keeps these clouds stopped (`quiet_particles` in compat.toml).

## Noon income in 911

The [911 build](behaviour.md#911-compatibility-measurements) samples whether
the hour is before 12. On the local payout path a morning sample followed by
an afternoon sample pays once. Another morning arms the next payment. The
test supplied hours 11, 12, 13, 23, 0, 11 and 15 in that order, starting with
the morning flag clear. Only the second and seventh samples could add money.

| Start | MaxBudget | Earnings | After 12 | After next day's 15 |
|---:|---:|---:|---:|---:|
| 10 | 100 | 30 | 40 | 70 |
| 90 | 100 | 30 | 100 | 100 |
| 100 | 100 | 30 | 100 | 100 |
| 120 | 100 | 30 | 120 | 120 |
| 10 | 0 | 30 | 10 | 10 |
| 10 | 100 | 0 | 10 | 10 |

The increase is limited to the room below the cap. A zero cap blocks income,
and an existing excess survives. The check used local budget writes with
display updates suppressed. Some modes bypass the check or the local write.
The 11 to 15 change establishes that seeing 12 exactly is unnecessary.
Whether a script time change reaches the check with the same prior sample,
and how pausing affects sampling, still need full-session observations.
