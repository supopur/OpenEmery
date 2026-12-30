# BFERF scripts in detail

What each of the 95 `.script` files of BFERF v1.0.2 ("Bieberfelde") does. The overview, the
calling protocol and what OpenEmery needs are in [scripts.md](scripts.md); read that first.
Base game scripts that BFERF keeps are described in [scripts-base.md](scripts-base.md).
Surveyed 2026-12-15.

- 91 command files and 4 mission files. 40 of the command files replace a base game file of
  the same path; the other 56 base command files stay active under BFERF.
- 92 of the 95 files ship in the EM4 container and already preprocessed by the original
  engine (`class CLASS_X : public CommandScript` plus a global instance, in a
  `namespace … { const int PROCESS_ID=…; }`); the host uses them as they are
  ([engine.md](engine.md#preprocessing)). That wrapping is not repeated per script.
- `*` after a function: still a stub in our host on 2026-12-15. Since then the
  `CommandScript::Set…` setters, `AssignCommand`, `RemoveCommand`, `EnableCommand`,
  `DisableAllCommands`, `IsCommandEnabled`, `HasCommand` and `ScriptInterface::Set/IsCurrentCommand`
  are real and lost their mark ([scripts.md](scripts.md#in-short)), and so did the casualty
  functions of chain 3 and the equipment, hose and hydrant functions of chain 4
  ([scripts.md](scripts.md#engine-functions-to-implement-first)).
- Mod scripts are summarised in our own words; nothing is copied. **confirmed** means the
  script plainly does it, **likely** marks what an engine call presumably does.

German terms used on this page: *Einsatz* = incident, *Wache* = station, *Alarm* = call-out, *Zug* = turnout of several vehicles, *Melder* = caller voice clip, *Leitstelle* = dispatch centre, *BMA* (Brandmeldeanlage) = automatic fire alarm, *EMA* (Einbruchmeldeanlage) = burglar alarm, *Ölspur* = oil spill, *Ruhestörung* = noise complaint, *Mord* = murder, *Bombenfund* = bomb found, *KT* (Krankentransport) = patient transport, *Springer* = spare crew, *Alarmstufe* = alarm level, *Pylone* = traffic cone; *Einsatz* = incident/operation, *Trage* = stretcher, *Koffer* = case, *Sammelpunkt* = assembly point, *Knast* = jail, *Gewahrsam* = custody, *Leiche* = corpse, *Sichtung* = triage, *Umleitung* = diversion, *Rauswinken* = wave out (traffic), *Heckwarnsystem* = rear warning light bar, *Sondersignal* = siren + blue lights, *LZA* (Lichtzeichenanlage) = traffic-light gantry, *KRAD* = police motorcycle, *Futter* = (dog) food, *Dach* = roof; *Krankenhaus (KH)* = hospital, *Notaufnahme* = emergency room, *Schockraum* = trauma room, *Betten* = beds, *Intensiv* = intensive care, *NEF* = emergency doctor's car, *NA* (Notarzt) = emergency doctor, *RA/NFS* = paramedic, *EH* = first aider, *RTW* = ambulance, *KTW* = patient-transport ambulance, *ITW* = intensive-care ambulance, *RHC* = rescue helicopter, *Leiche* = corpse, *Leichentuch* = body sheet, *Rea* = resuscitation, *Stabilisieren* = stabilise, *Uebernahme* = handover, *PA / Atemschutz* = breathing apparatus (BA), *AGT* = BA wearer, *CSA* = chemical protection suit, *HS* = heat protection suit, *KSS* = chainsaw protective gear, *HuPF* = standard turnout gear, *Standrohr* = standpipe, *Verteiler* = hose distributor (dividing breeching), *Wasserversorgung (WV)* = water supply line, *Pumpenstand* = tank level, *TS (Tragkraftspritze)* = portable pump, *Faltbehälter* = folding water tank, *Werfer/Monitor* = roof water cannon, *Schnellangriff* = rapid attack (pre-connected hose), *Lichtmast (LM)* = light mast, *Streife* = patrol, *Radarfalle/Kontrollstelle* = speed trap / checkpoint, *Bußgeld* = fine, *Werkstatt* = workshop, *Wachampel* = station exit traffic light, *Imbiss* = snack bar, *Abbauen* = dismantle / pack up, *GF (Gruppenführer)* = crew commander, *Maschinist* = pump operator, *FMS* = radio status code (German status messaging, 1–9).

## The mod's maps (names only)

`reference/mods/BFERF v1.0.2/Maps`: `freeplay.e4m` (+ `.eft`, `.dds`), `multiplayer.e4m` (+ `.dds`),
`m01.e4m` (+ `.dds`), `autosave.e4m`, and two stray `.eft` files without a map, `BFERF.eft` and
`NeuKamp.eft`. `Specs/campaign.xml` lists one mission, "BFE Tutorial" (index 1,
`mod:Maps/m01.e4m`, script `mod:Scripts/Game/Mission/1.script`), plus a "Tutorial" entry for
`mod:Maps/tutorial.e4m`, a map the mod does not ship.

## How BFERF's freeplay works, end to end

**1. Loading the map.** For freeplay the engine runs `mod:Scripts/Game/Mission/fp_freeplay.script`
(`mp_freeplay.script` in multiplayer endless, `mp_challenge.script` in multiplayer challenge) and
calls its global `bool OnLoad()`. **Confirmed**: `Em4.exe` holds the three strings
"run mod:Scripts/Game/Mission/<name>.script" and `OnLoad()`. These files are plain functions, not a
`MissionScript`. `OnLoad` calls `start()`, which does the following:
- hides the event props (oil spills, bombs, EMA markers, `POS_*`, `gsg*`, `ding*`);
- turns the level-crossing lights `Gleis1..5_HP` red;
- locks 2 of 3 open houses (flag `DummyIsLocked`);
- gives civilians their fire resistance;
- hides the person `EINSATZGEBER` and queues `bmaeinsatz_initialisierung` and `esetzen` on it,
  which arms the BMA system and saves the event frequency;
- 120 s later, starts `civilInOpenHouse`;
- puts out every fire (`Game::ExtinguishAllFires`);
- creates `water_supply_main`;
- sets `e4_doocclusion 0` and `e4_mptimeout 1500`, and ends with `Process::Kill()`.

**2. Buying the stations.** The vehicle browser shows only the "Leitstand" vehicles listed in
`Specs/freeplaybase*.xml` (`__Leitstand/*.e4p`: Leitstelle1_FW, BFE_ALL, Feuerwehr_BF01/02,
FF03–06, Rettung_RD01/02/03/05, Pol_POL01–03; every real vehicle has `count="0"`). Each of these
prototypes carries `VCmdStartInit` (in `VCmdStart.script`).
- It spawns the whole station: `DUMMYStartSpawn` N times, 1.5 s apart. Each call reads the game
  string `BF01<i>` and so on from `Strings/Command_childs.xml` / `Bieberfelde.xml` for the
  prototype path, creates the vehicle at the actor `Fzspwn`, and then runs **`VCmdInit`**.
- `BFE_ALL` ("Singleplayer LST", a radio antenna model, unit folder
  `Units/Vehicles/Fire Department/01BFE_ALL`, price 0) spawns all 13 stations and first runs
  `estop`. Its `VCmdStartInit` has no `CheckPossible`: select the antenna, press its alarm
  button and click. It arrives at the map's west-edge entry. BFERF's
  `UI/Game/Icons/Commands/sendto_*.dds` are fully transparent, which hides the purchase panel's
  "send to target" button: vehicles only come in at the entry (docs/sim.md "Free play start").
- `VCmdInit` re-creates the vehicle under its prototype name (for example `01_46_01`), moves it to
  the station parking actor of the same name, and gives it its command set from
  `Command_childs.xml`. Units that are off the map are hidden.

**3. Calling vehicles out ("Alarm").** There are three ways.
- **Single vehicle.** Every station vehicle has **`VCmdAlarm`** ("Fahrzeug alarmbereit machen").
  - Clicking the vehicle itself (self target) turns out in place and follows a path named after
    the vehicle.
  - Clicking the ground also creates a target marker and drives there.
  - The turnout spawns the crew at the station door (`Create_Person`), lets them walk to the
    vehicle and board, plays the station gong, opens the gate, switches on the lights and drives
    off.
- **Whole turnout (Zug).** The two control-desk persons `feuerwehr_bf01_b` / `feuerwehr_bf02_b`
  carry `VCmdHZW1/LZW1/RZW1/ABC` (and the `…2` variants). Each runs `VcmdAlarm` (note the case)
  on a fixed list of vehicles in turn, then sends all of them to the marker.
- **Off-map units.** The Leitstelle vehicles `11_00_00`, `13_00_00` and `15_00_00`, the `bfb`
  person and the ELW carry `Alarm_<unit>` buttons. Each of these:
  - finds the hidden vehicle and queues its crew;
  - waits a fixed "approach time" (20–300 s);
  - shows the vehicle and drives it from the map edge with siren (`Xmlutil::Alarmext`).

**4. Events.** Two sources run side by side.
- **Engine events** come from `Specs/fp_params_endless.xml` (`GlobalEventFrequencyFactor` 2.0;
  `MinDurationBetweenEvents` 70; 29 of 33 `EFP*` events enabled, among them
  CirculatoryCollapse, Fall, RandomFire, CarAccident, BankRobbery and Demonstration).
  - **OpenEmery (fixed 2026-12-17):** these engine events never came because the engine could not load this file (its comment block `<!--<EFPBomber> <!-- … -->` read as nested comments cut the file off, see docs/sim.md "Freeplay" > Loading). `esetzen` (mission start) saves `Game::GetGlobalEventFrequencyFactor()` = 2.0; `BFE_ALL` runs `estop` (0) and the last RD01 vehicle `51_83_01` (KTW_BFE_RD_518_1, the 14th, ~50 s later) runs `estart` and restores it. The first call then comes `InitialEventWaitDuration` (120 s) after the start, with the 1000× initial boost, i.e. at once. Starting only single stations (not `BFE_ALL`) never runs `estop`.
  - **What starts a call by itself (read from the scripts, 2026-12-18):** only the engine's director. The mod's own calls (`Zufallseinsatz` and the starters of group J) have no timer and no engine-event callback: the free-play mission scripts hold only `OnLoad`, no command script calls `StartIntervalTimer`/`StartSingleTimer`, and none of the API functions on these paths is a stub. They start after an ambulance delivered a patient to a hospital (`VCmdHospital`, with `Game::GetGlobalEventFrequencyFactor() > 0`, probability rising with each delivery: `rand % 40 < EinsatzInit`, reset to -25 after every try, so the first one needs many deliveries), from the BMA monitor when a covered building burns, and from `KT_Start` (10 % per delivery). Calls do not end by themselves; the scripts close them. Project reading: the original's calls are a chance-based director, i.e. `fp_params_endless.xml` (about 30 events, `GlobalEventFrequencyFactor` 2.0); the script calls are the extras. `feueinsatz` shows its call only after 20–200 s (`melderfeu`), and `KT_Start` gives up at night (75 %). Tests: `BFERF: which of the mod's own call starters make a call`, `BFERF: calls of the director are still open half a minute after they came in` (`tests/script/test_freeplay_start_game_data.cpp`).
  - The debug buttons `estart` / `estop` / `eboost` set the global factor to the saved value,
    to 0 or to 22.
  - Spawning the RD vehicle `51_83_01` runs `estart`.
  - `Lang/de/events.xml` renames these engine events into German dispatch codes, for example
    "3-001 (ACS/Infarkt)".
- **Script events.** These come from `Bieberfelde.script`.
  - `Zufallseinsatz` picks one of 16 event types. It runs only when an ambulance delivers a
    patient to hospital (`VCmdHospital` → `DummyAtHospital`), and only while the frequency factor
    is above 0. There is also a 10 % chance of `KT_Start`.
  - It counts calls (`EinsatzInit`) and starts an event with probability `EinsatzInit/40`. After
    an event it resets `EinsatzInit` to -25.
  - Only one script event runs at a time: the global `EinsatzID` holds its id, and -1 means
    "free".
  - The `10_00_00` debug Leitstand has a button for every event.
  - The tutorial and freeplay scripts also start BMA monitoring, which raises an event whenever
    anything burns inside a BMA-covered building.

**5. Showing an event.**
- `Game::ShowEvent*(text, pos)` registers it in the event list and returns its id. The text is
  a hint id (`BHint_*` in `Strings/hints.xml`) or a literal string.
- `Mission::PlayHint*` shows the text.
- `Mission::PlayComment*` plays a caller clip: `mod:Lang/de/Melder/ID_SUPERV_EVENTP01..P13`,
  `EVENT33`, `EVENTALARMSTUFE`, or `mod:Supervisor/ID_SUPERV_EVENT17..22`, `_D01`, `_D11`,
  `_D07A`. Their subtitles are listed in `Lang/de/supervevents.xml`.
- The id is kept in `EinsatzID` and often also in the UserData of an object or person.

**6. Ending and scoring.**
- The script closes an event with `Game::SetEventFinished*(id, true, 1)` on success or
  `(id, false, 0)` on failure, and sets `EinsatzID = -1`.
- Closing happens when the work is done. For example:
  - the leak is sealed;
  - the last burglar is arrested;
  - the BMA is reset by an Einsatzleiter;
  - the noise house is entered;
  - the patient is delivered;
  - the bomb is defused, or it explodes (failure).
- The script never computes a score itself: `Punkte` is set but never read. The score comes from
  the engine (**likely**), using the `Rating` factors and per-minute values in
  `fp_params_endless.xml` (Burning Houses 30, Injured Persons 20, Contaminated 50,
  InitialScorePerMinute 500, …).
- `Mission::GetCounter*("Burning Objects" | "Burning Houses" | "Injured Persons" |
  "Injured Civils" | "Injured Squads")` is read to decide when a fire event is over and whether
  `Alarmstufe` may be raised.

**7. Going home.**
- `VCmdParking` loads the crew back, which runs `entercar`, whose last member triggers
  `goHome_pfs`. The vehicle then drives to a turning point, through the gate, to its station
  spot. The crew is deleted, the vehicle reports FMS status 2, and `END_ALARM` clears the
  in-service flags.
- Off-map units drive out and are hidden again.

**XML read at run time** (through `Game::GetGameString*`; all `Strings/*.xml` are merged into one
string table, **likely**):
- `Strings/Command_childs.xml`:
  - `Squad1..57`: person prototypes;
  - `<vehicle>_ac/_rc/_sc/_hc` lists: the per-vehicle command set;
  - `BF01<i>`… : station prototypes;
  - `Protovec*` / `Protoper*`: wreck and person lists, unused.
- `Strings/Bieberfelde.xml`:
  - `RESISTANCE_FWM/AGT/ZIV_FIRE`;
  - `FF1..5_ATIME`, `RD01/02_ATIME`, `NA01/02_ATIME`, `PP01_ATIME`, `BK01..04_ATIME`,
    `ED01_ATIME`: turnout delays;
  - `civilspeed`, `carspeed`, `truckspeed`, `PP_*_speed`;
  - `SHEARS_TIME`.
- `Strings/hints.xml`: `BHint_*`, `Tut_STATE_*`.
- `Strings/command.xml`: button labels.
- Engine-side, not read by the scripts: `Specs/fp_params_*.xml`, `Specs/freeplaybase*.xml`,
  `Lang/de/events.xml`, `Lang/de/supervevents.xml`.

**Expected failures with our stubs.** Several generators pick a random element with
`rand() % count`. Our stubbed lists are empty, so the count is 0 and CINT reports a division by
zero:
- `feueinsatz` (objects named `feu…`);
- `ruhestoerung` (`PolEinsatz` houses);
- `Mord` (`rand % (n*2/3)` over civilians);
- also `Vermisst` (trees), `EBox`, `EMA_A`, `pretteinsatz`, `KT_Start` (random house) and
  `GenRD`.

This is expected until `GetGameObjects` / `GetActors` return real objects. `feueinsatz` also
has a `while (!burnable)` search that never ends if no object can burn.

## Hidden flag commands and follow-up commands

BFERF uses commands as per-object boolean flags far more than the base game. A flag command is
an ordinary `CommandScript` (often with empty callbacks, `CheckPossible` returning false, or a
group ID that keeps it off the command bar) that is attached with `AssignCommand("X")`, tested
with `HasCommand("X")` and cleared with `RemoveCommand("X")`. Examples:
`DUMMY_G1`/`DUMMY_G2` (vehicle door is open, `Bombman`, `UmziehenLNA`, `GetEmcase`), `ALARM_DUMMY`
(vehicle is in service, `DirectionalLights`), `DummyHasWarningLights`, `DummyIsLocked`,
`DummyHasZiehFix`, `ICH_HABE_STRETCHER`, `PolEinsatz`/`KTEinsatz` on houses, `Helicopter_Target`,
`DummyHasSiren`, `DummySetCommandable`. Real commands are also swapped in and out at run time to
change a unit's button bar: `DrawWeapon`/`HolsterWeapon` swap `Arrest`⇄`Arrest2`,
`VcmdDirectionalLightsOn`⇄`Off`, `VCmdAutoSirenOn`⇄`Off`, `GetShears`⇄`RemShears`,
`GetEKoffer`⇄`RemoveEKoffer`.

**Per-unit command lists from XML.** `Strings/Command_childs.xml` holds, per actor name (e.g.
`04_19_01`, `15_00_00`), a count `<name>_ac` and entries `<name>_ac_<i>` = commands to assign,
`_rc` = commands to remove, `_sc`/`_hc` = model children to enable/disable. `Xmlutil::init` in
`Bieberfelde.script` reads them with `Game::GetGameString` and applies `AssignCommand`,
`RemoveCommand`, `SetChildEnabled` when a vehicle is initialised. So "0 prototypes" in the
command table does not mean "unused": check this file too.

Sequencing is done with **follow-up commands**: `PushActionExecuteCommand(mode, "Cmd", target,
childID, false)` queues "run command Cmd on this target with this childID" at the end of the
caller's action list, and `Game::ExecuteCommand("Cmd", caller, target)` runs one at once. The
`childID` is used as a *step number* or *mode selector* (e.g. `DummyCheckDoor` 0–5,
`ZZ_Schnitt` 3 / 101 for the water logic, `Create_Person` 2049). Invisible helper objects
(`unsichtbar.e4p`, `empty.e4p`) are created to host timer loops: the helper pushes
`Wait(1 s)` + `ExecuteCommand(self)` and so polls a condition once a second.

## What else the scripts rely on

- **Command names are matched case-insensitively — likely.** Many references only work that way:
  `"entercar"` (only `EnterCar` exists; VCmdHospital, VCmdMount, rufe_NEF), `"pumpenstand"` vs
  `Pumpenstand` (Wasserlogik), `"verteiler"` vs `Verteiler`, `VcmdSiren` (13×) for the defined
  `VCmdSiren`, `VCmdWarningLightsOn` (33×) for the defined `VcmdWarningLightsOn`,
  `DUMMYDisableSiren` for `DummyDisableSiren`. Strongest case: WarningLights sets the flag
  `DummyHasWarningLights`, while move, essen, Werkstatt, VCmdHospital and entercar test and
  clear `DUMMYHasWarningLights`. Counter-indication: `dummy.script` defines `DUMMYHasSiren` and
  `Sirens.script` defines `DummyHasSiren` — two objects differing only in case (**unknown** which
  wins; both are pure flags, so it does not matter in practice).
- **Last `bool` of `PushActionExecuteCommand(mode, name, target, childID, bool)`** is likely
  "check the target first": helpers whose `CheckTarget` rejects self-targets are queued with
  `false` (rufe_NEF queues `rufe_1_82` on itself with `false`; its `CheckTarget` rejects self),
  commands with permissive `CheckTarget` are queued with `true` (`Warte_ZNA`, `RemDog` 424).
  **Likely**, not confirmed.
- **Script globals persist across calls** and hold game state: water tables (Wasserlogik),
  hospital bed counts (VCmdHospital), breathing-set counters (VCmdChange), event frequency
  (VCmdStart), per-file `advanced` switches (toggled by childID 99). Our host must keep one
  interpreter state per file alive for the whole session (**confirmed**: Wasserlogik's own comment
  says its list exists only in that instance).
- **Undefined commands are referenced** and must be a silent no-op / `false`:
  `oelspureinsatzAbschliessen`, `gefahrgut_explode`, `gefahrgut_check`, `DummyCrane`,
  `Weihnachten`, `mount`, `DummyWaterSupplyOn`, `HabeSchere`, `DummyHosesAreOn`, `leck_abdichten`
  (has a button label but no script). No BFERF or base script defines them (**confirmed** by a search of both trees).
- **CINT dialect relied on** (all **confirmed** in source): variables declared in an inner block
  used after it (VCmdHospital, attachfirehose `GF_Hydrant`, WaterSupplyFreeplay, VCmdChange
  `PCmd_AGT`, Verkehrskontrolle `parken`); `break` outside a loop (heal, VCmdHospital1,
  VCmdUpgrade, useshears); non-static members called through the class name (`Verwaltung::`,
  `Firehose::`, `AbbauenHelper::`); statements at namespace scope (Wasserlogik table fill,
  VCmdHospital bed table); members with initialisers; writing into string literals
  (attachfirehose_TLF); callbacks without a `return` (`DUMMYArrest`, zoom); the token `< =`
  (entercar, also in base); a `return;` inside a `bool` function (remove.script).

## Command scripts at a glance

| Script | What | OpenEmery |
|---|---|---|
| ARM_SetCommandable.script | helper commands that switch the caller (vehicle or person) to not-commandable / commandable. | run unchanged (needs `SetCommandable`). |
| arrest.script | "Festnehmen" (arrest): as base — check the target, move to it, `PushActionArrest`. | run unchanged |
| arrest2.script | arrest at gunpoint. | run unchanged. |
| askperson.script | "Person befragen" (question a person): **Changes vs base (confirmed):** also targets objects | run unchanged. |
| attachfirehose.script | the BFERF hose and water-supply network (**confirmed**). | run unchanged |
| attachfirehose_RapidDeployment.script | unload crew, BFA/FFA persons get hoses, `DUMMYDisableSiren`, special lights. | dead — replaced by `Schnellangriff` |
| attachfirehose_TLF.script | "Monitor aufbauen/abbauen" (deploy/stow roof monitor): On: creates helper vehicle `TLF_WERFER` / `TLF_WERFER2` (01_24_01) / `TLF_WERFER3` (08_29_01) named `<name>_Werfer` at child … | run unchanged. |
| attachfirehose_Tragkraftspritze.script | "TS setzen / TS aufnehmen" (set down / pick up the portable pump): needs flag `habe_TS`, not in VO `fs_squad01` | run unchanged. |
| BFERFhelicopter.script | "Hubschrauberlandeplatz einrichten" (set up a helicopter landing site): A police officer plays the `wavehelp` (wave) animation and gets the hidden `Helicopter_Target` command, which marks him as the … | run unchanged. |
| Bombman.script | "Bombenschutzanzug anlegen" (put on bomb-disposal suit): The person walks to the vehicle that has the same name as he does, opens rear doors `G_1`/`G_2` if not yet open (flags … | run unchanged. |
| cool.script | "Objekt kühlen" (cool an object): **Changes vs base (confirmed):** the monitor vehicles `TLF_WERFER/2/3` skip the move into range | run unchanged |
| Dach.script | "Dach ein-/ausblenden" (show/hide roof): When the caller is the dispatcher object named `dach_panel`, every object named `dach` is hidden or shown, toggled through user … | run unchanged. |
| DirectionalLights.script | "Heckwarnsystem an/aus" (rear traffic-warning light bar on/off): On: creates two invisible objects (`unsichtbar.e4p`) behind the vehicle (135 and 100 units back, rotated 180°): `pRedirect` runs … | run unchanged. |
| DrawWeapon.script | "Waffe ziehen" (draw weapon): Pushes `PushActionEquipWeapon(true)`, then swaps the arrest command: removes `Arrest`, assigns `Arrest2` (`arrest2.script`, armed … | run unchanged. |
| DriveAwayPerson.script | "Person wegführen" (lead a person away): Walks to the civilian (entering the house first if the caller stands in a DLK basket at that house) | run unchanged. |
| dummy.script | pure per-object booleans (group 20, `CheckTarget` false, empty `PushActions`) used through `AssignCommand`/`HasCommand`/`RemoveCommand`. | run unchanged. |
| emptycar.script | "Alle Einsatzkräfte aussteigen" (all crew get out): Base: every passenger except dogs (`bark` anim) gets `PushActionLeaveCar`. | run unchanged |
| EmptyEvac.script | "Personen aussteigen lassen" (let the people get out): Every *transported* person of the vehicle gets `PushActionLeaveCar`. | run unchanged. |
| EnterBasket.script | "Korb betreten" (enter the turntable-ladder basket): Assigns `BasketDown` to the person, installs (outriggers) the DLK if needed, and if the basket is free and not moving: walks to … | run unchanged. |
| entercar.script | "In Fahrzeug einsteigen" (enter vehicle) plus automated boarding sequences. | run unchanged |
| EnterHouse.script | "Gebäude betreten" (enter building): Several special cases before the base behaviour: - Police (unit has `DrawWeapon`) can click a house flagged … | run unchanged. |
| essen.script | "Etwas essen gehen" (go and get something to eat): police crews drive to a food place, with opening hours from `Game::GetTime` (snack bar 9–20 h, … | run unchanged (needs `Game::GetTime`). |
| Evacuate.script | replaces the base helicopter command with a ground evacuation system. | run unchanged. |
| extinguish.script | "Objekt löschen" (extinguish): Base: hose/extinguisher/DLK cannon/vehicle cannon with move into range and per-tool strength. | run unchanged |
| FlyTo.script | "Helikopter bewegen" (move helicopter): As base, but only if the helicopter has exactly 3 passengers (full crew) | run unchanged. |
| FlyToLanding.script | "Landen" (land): BFERF lands only next to a marshal: the target must be a person carrying the hidden `Helicopter_Target` flag (set by … | run unchanged, but the inverted test needs attention: **unknown** whether BFERF relies on … |
| Futter.script | an easter egg: "dog food run". | broken or dead — not reachable. |
| GetAxe.script | "Halligan-Tool holen" (fetch the Halligan tool; base: fire axe, `EQUIP_FIREAXE`): Step 0: pick the locker for this vehicle by actor name (a hard-coded table of BFERF vehicle names → locker 1/2/3/8), walk to … | run unchanged. |
| GetChainsaw.script | "Kettensäge holen" (fetch chainsaw): Same pattern as `GetAxe` with its own name table (lockers 1–5, 7) | run unchanged. |
| GetEmcase.script | "Notfallrucksack holen" (fetch the emergency backpack): Finds the vehicle that has the caller's own name | run unchanged. |
| GetExtinguisher.script | "Feuerlöscher holen" (fetch fire extinguisher): Same pattern as `GetAxe` (lockers 1–4, 6, 8 | run unchanged. |
| GetFirehose.script | "Schlauch holen" (fetch hose): Same pattern as `GetAxe` (lockers 1–6, includes `AB_WASSER`), `EQUIP_FIREHOSE`. | run unchanged. |
| GetPatient.script | "Patient holen" (fetch patient): The person walks to the rear door of the vehicle/tent, then step 1 takes the *last* transported patient out (`RemoveTransport`), … | run unchanged. |
| GetRoadBlock.script | "Straßensperre holen" (fetch road block): Walks to child `POS_GR`, opening animation, step 42: for the van prototype `__ Polizei/MTW_01_1.e4p` run `VCmdWarn` unless … | run unchanged. |
| GetShears.script | "Rettungsschere holen" (fetch hydraulic rescue cutter): BFERF counts the rescue sets (*Rüstsätze*) per vehicle | run unchanged. |
| gohome.script | "Zurück zur Basis" (back to base): **Changes vs base (confirmed):** before returning it queues `BSW_abtransport` childID 3 (hearse body-removal follow-up, … | run unchanged. |
| heal.script | "Person behandeln" (treat a person) with qualification levels. | run unchanged |
| HolsterWeapon.script | "Waffe holstern" (holster weapon): `PushActionEquipWeapon(false)`, then swaps `Arrest2` back to `Arrest`. | run unchanged. |
| hund.script | "Schutzhund aus Fahrzeug holen / ins Fahrzeug bringen" (get the dog out of / into the vehicle): `GetDog`: the handler (target = own vehicle with a transported dog) walks to `POS_G1`, door G_1 opens (`DUMMY_G1`), he gets … | run unchanged. |
| Hydrant.script | "In der Nähe nach Hydranten suchen" (search for hydrants nearby): Walk to the clicked point, then (step 1) for every object whose name contains `water` within 1100 units, show a `minefound.e4p` … | run unchanged. |
| install.script | "Installieren" (set up DLK turntable ladder / bridge layer): **Only change vs base:** a DLK without passengers does nothing (**confirmed**). | run unchanged. |
| Knast.script | a police car with prisoners drives to the jail and hands them over. | run unchanged. |
| KRAD.script | "Stableuchte" (light rod) on the police motorcycle: toggles between prototype `RAD_.e4p` (riding) and `RAD_aufgebaut.e4p` (parked with the warning … | run unchanged. |
| Leichencheck.script | "Leiche untersuchen" (examine corpse): The detective walks to (or, from a DLK, into the house of) an injured person flagged `Mord` ("murder", set by … | run unchanged. |
| licht_umschalten.script | "Blaulicht/Gelblicht umschalten" (switch blue/yellow lights): swaps the vehicle between `BSW_02_1.e4p` and `BSW_02_1_orange.e4p` (`ChangePrototype`), … | run unchanged. |
| lift.script | "Person transportieren" (carry an injured person): **Changes vs base (confirmed):** no carrying of a murder victim (`Mord`) | run unchanged |
| LiftWithCrane.script | "Objekt anheben" (lift object with the crane): Unchanged base logic: target a recoverable, not burning, resting object or a wrecked/parked vehicle | run unchanged. |
| loadup.script | "Objekt aufladen" (tow truck loads a vehicle): Base: move to load point, `PushActionLoadUp`. | run unchanged. |
| LZA.script | motorway lane control (*Lichtzeichenanlage*, overhead lane signals): "Autobahn West-Ost/Ost-West linke/rechte Spur sperren/freigeben" (close/open … | run unchanged. |
| Monorail.script | "Monorail-Verkehr steuern" (control monorail traffic): toggles the spawn points `Tram West_Ost` and `Tram Ost_West` off/on, hints `BHint_143` … | run unchanged if reachable. |
| move.script | "Bewegen" (move), the right-click default for all units. | run unchanged |
| PCmdOpenGate.script | "Tor öffnen/schließen" (open/close gate): A person walks to child `POS` of a switch object and then, by type: - switch named `gate_*` with flag `DUMMYIsGateSwitch`: … | run unchanged. |
| PCmdStretcher.script | stretcher handling by *swapping prototypes*. | run unchanged. |
| PCmdUmleitung.script | "Fahrzeuge herauswinken" (wave vehicles out / divert): The officer plays `sendvehicle` | run unchanged, but see note. |
| pickup.script | "Aufnehmen" (pick up), **repurposed to pick up a hose distributor** (**confirmed**): `CheckTarget` accepts only a vehicle with flag `Verteiler` and … | run unchanged. |
| pickup2.script | the base game's `PickUp` under a new name ("Aufnehmen"): fire boat picks up flotsam/drowning persons, bulldozer picks up objects, persons pick up … | run unchanged. |
| putincar.script | "Person in Fahrzeug transportieren" (put the carried/led person into a vehicle): **Changes vs base (confirmed):** priority 202 | run unchanged |
| Redirect.script | "Fahrzeuge umleiten" (redirect traffic): `PushActionRedirect` as base, except when the officer stands on the virtual object `AUTOBAHN` (motorway): … | run unchanged. |
| remove.script | "Alles abbauen/zusammenpacken" (pack everything up), for the crew commander. | run unchanged. |
| RemoveEquipment.script | "Ausrüstung ablegen" (put equipment down): - Person with equipment: `PushActionRemoveEquipment`, and loses `DummyHasZiehFix`. | run unchanged. |
| removefirehose.script | "Schlauch deinstallieren" (disconnect hose): Base: walk the hose back to its hydrant/vehicle and remove it. | run unchanged |
| rufe_NEF.script | alarm sequence for the two doctor's cars `11_82_01` (call sign 1/82) and `64_82_01` (12/82), whose doctors come from a hospital / practice. | run unchanged if the map objects exist |
| Shoot.script | "Feuern" (fire): As base: turn to target, `PushActionShoot`. | run unchanged. |
| Sichtung.script | triage (*Sichtung*) of casualties with coloured tags. | run unchanged. |
| Sirens.script | "Sondersignal an/aus" (siren on/off) with per-vehicle siren sounds. | run unchanged. |
| Throw.script | "Blendgranate werfen" (throw flash grenade): As base (move to a throw position if needed, turn, `PushActionThrow`) | run unchanged. |
| Tram.script | "tram control": a two-tram shuttle loop. | not needed — unreachable. |
| UmziehenLNA.script | "Zum LNA umziehen" / "Zum NA umziehen" (change into lead emergency doctor / emergency doctor). | run unchanged. |
| Unload.script | "Objekt abladen" (unload object, tow/crane trucks): As base, plus: an empty `Wait(0)` first, and for vehicles with a `down` animation (tilting tow bed): command lock … | not needed for BFERF (dead) |
| Use.script | "Objekt benutzen" (use object), rebuilt around BFERF's freeplay events. | run unchanged. |
| UseAxe.script | "Halligan-Tool benutzen" (use Halligan tool; base: fire axe): As base: cut a cutable object (move to `TARGET_AXE`, `PushActionUseEquipment` 45 s) or break a locked entrance door / inner door … | run unchanged. |
| UseChainsaw.script | "Motorsäge benutzen" (use chainsaw): As base (move to `TARGET_CHAINSAW`, `PushActionUseEquipment` 10 s) | run unchanged. |
| useshears.script | "Objekt aufschneiden" (cut open a crashed car with hydraulic shears): **Changes vs base (confirmed):** group 41 with `CheckGroupVisibility` (only shown while holding shears) | run unchanged. |
| VCmdChange.script | changing a firefighter's outfit at his vehicle: "Atemschutzgerät anlegen" (put on BA, `ChangePA`), "Chemikalienschutzanzug anlegen" (chemical suit, … | run unchanged |
| VCmdHospital.script | "Fahrzeug zum Krankenhaus fahren" (drive the vehicle to hospital) with a loaded patient, including escort rules, hospital choice, bed accounting, … | run unchanged |
| VCmdLichtmast.script | "Lichtmast aufbauen" (raise light mast): disables `MoveTo`, flag `LMA`, vehicle anim `LM_UP`, per-vehicle doors, sound player 6 | run unchanged. |
| VCmdLights.script | "Blaulicht an/aus" (blue lights on/off): Off → civil speed (game string `civilspeed`), siren off (`VcmdSiren`) if `DummyHasSiren`. | run unchanged. |
| VCmdMount.script | meant to call the crew back (pack up equipment, remove hoses, re-board via `"entercar"` childID 114). | broken or dead — never assigned |
| VCmdStart.script | start-up of the BFERF free-play map. | run unchanged |
| VCmdStreife.script | "Streifenpfad N benutzen" (use patrol path N): `VcmdPatrol` picks a path (`patrolpath01..04`): random within 4000 units or the nearest, measured with temporary invisible … | partly broken — the "nearest path" branch has a syntax error (a `for` header missing its … |
| VCmdUpgrade.script | "Fahrzeug-Downgrade": swaps a vehicle for its variant (STW_01_1→_2, MTW_01_1→_2, RTW_BFE_FW_182_1→_2) when not on duty, for `<proto>_Kosten` from … | run unchanged. |
| Verkehrskontrolle.script | "Kontrollstelle aufbauen" (set up a speed-trap checkpoint): Child 0: van drives to VO `BlitzFzg` (needs ≥ 4 crew, else `BHint_92`), siren off, FMS 9. | run unchanged (returns early if the map lacks the VOs). |
| wachampel.script | "Wachampel aktivieren" (switch on the station exit traffic light when vehicles turn out): Child 0: by vehicle name prefix `01_`/`02_` (or `ZugalarmW1/2`) lights `wachampel_01/02` and makes the exit VOs `wachampel_0N_vo` … | run unchanged |
| WarningLights.script | "Warnblinker an/aus" (hazard lights toggle): `EnableBlinker(BLT_BOTH/NONE)` + flag `DummyHasWarningLights` | run unchanged (needs case-insensitive command lookup). |
| Wasserlogik.script | limited water for fire engines (**confirmed**). | run unchanged — the heaviest per-second script of the mod (one helper per vehicle and … |
| WaterSupplyFreeplay.script | an older, independent water system: a scanner object `water_supply_main` every 2 s gives GTF/TLF/LPF/DLK vehicles `VcmdWaterSupply` and a hidden … | dead — superseded by Wasserlogik |
| Waterswitch.script | `PcmdPumpSwitch` ("Pumpe starten", start pump) is the live one: the machinist walks to the vehicle's `wasservers` child (child 0) | `PcmdPumpSwitch` run unchanged |
| Werkstatt.script | "Ab in die Werkstatt" (off to the workshop): claims a free bay flag `platz1..3` on the `werkstatt` object, drives via VO `platzN_w` to `platzN`, FMS … | run unchanged if the pointer-as-group-ID is accepted. |
| zoom.script | "Erweiterter Zoom aus/an" (extended zoom toggle): switches camera limits between height 300–8000 / pitch 25–85° and 1400–3500 / 47–74° | not needed — likely unused |

`Bieberfelde.script` and `Equipment.script` hold 152 and 37 objects; they are described by group [below](#bieberfeldescript).

## Command scripts

### `Game/Command/ARM_SetCommandable.script`
Objects: `DUMMYSetCommandableFalse`, `DUMMYSetCommandableTrue` (CommandScript). Header says it
comes from the "A-Rescue Mod" / "Fachzug 22".
- **What:** helper commands that switch the caller (vehicle or person) to not-commandable / commandable.
- **Who:** no prototype; executed as follow-ups (`PushActionExecuteCommand`) by other scripts.
- **Trigger:** automatic follow-up via ExecuteCommand.
- **Setup:** none.
- **Callbacks:** `CheckPossible`/`CheckTarget` always true; `PushActions` calls `SetCommandable(false|true)` on the caller as Vehicle or Person.
- **Engine functions:** Objects/state: `GameObject.SetCommandable*`, `Actor.GetType`.
- **Reads:** nothing.
- **OpenEmery:** run unchanged (needs `SetCommandable`).
- **Notes:** a way to change commandability at a precise point inside an action queue.

### `Game/Command/arrest.script` (replaces base)
Objects: `Arrest` (CommandScript).
- **What:** "Festnehmen" (arrest): as base — check the target, move to it, `PushActionArrest`. **Changes vs base (confirmed):** `CheckTarget` rejects a contaminated caller or target; officer `PP_10_07` may only arrest inside VO `bhf_vorplatz` (station forecourt); "Demoklausel" (demonstration clause): a target with flag `demop` makes the actor whose ID is in the target's UserData run `demop` childID 20 (demo crowd logic in Bieberfelde). A dead line declares a shadowing `bool fight=false` inside an `if` (no effect).
- **Who:** 13 police person protos (polm, polw, zpolm, polhund, pols …).
- **Trigger:** button / right-click on a suspect (default as in base).
- **Callbacks:** `CheckPossible`, `CheckTarget`, `PushActions` (move, arrest, demo follow-up).
- **Engine functions:** Movement: `PushActionExecuteCommand*`, `PushActionMove*`; Vehicles: `IsPhysicsSimulationEnabled*`, `GetEnteredCarID*`; Persons/medical: `GetRole`, `GetState*`, `IsCarryingPerson`, `IsContaminated`, `IsLinkedWithPerson*`; Police: `PushActionArrest*`, `GetBehaviour*`; Equipment: `IsEquipped`; Objects/state: `GetUserData*`, `Game::GetActor*`, `HasCommand`, `IsCollidingWithVirtualObject*`.
- **OpenEmery:** run unchanged; core of the arrest chain.

### `Game/Command/arrest2.script`
Objects: `Arrest2`, `DUMMYArrest` (CommandScript).
- **What:** arrest at gunpoint. `Arrest2` (shown while the pistol is drawn; `DrawWeapon`/`HolsterWeapon` swap `Arrest`⇄`Arrest2`): move to throw position, turn, anim `pistoltarget`, then `DUMMYArrest`: officer shoot power 600; non-gangsters and 3 of 6 gangsters surrender (target's actions and path cleared, anim `hostage_down` 20 s; officer waits 2 s, `HolsterWeapon` childID 42, follows, `PushActionArrest`); 2 of 6 start a fist fight (if unarmed) and the officer shoots; 1 of 6 throws a molotov and the officer shoots. Demo clause as in arrest.script.
- **Who:** assigned at run time by DrawWeapon (0 protos).
- **Setup:** icon/cursor `Arrest`, `EQUIP_PISTOL`, priority 800.
- **Engine functions:** Movement: `ClearActions*`, `PushActionExecuteCommand*`, `PushActionMove*`, `PushActionTurnTo*`, `PushActionWait*`, `RemoveObjectPath*`; Vehicles: `IsPhysicsSimulationEnabled*`, `GetEnteredCarID*`; Persons/medical: `GetEnteredHouseID*`, `GetRole`, `GetState*`, `GetThrowPosition*`, `IsCarryingPerson`, `IsContaminated`, `IsLinkedWithPerson*`; Police: `PushActionArrest*`, `PushActionFistFight*`, `PushActionShoot*`, `PushActionThrowMolotov*`, `SetBehaviour*`, `SetShootPower*`; Equipment: `GetEquipment`, `IsEquipped`; Objects/state: `GetUserData*`, `Game::GetActor*`, `Game::GetCommandPos*`, `HasCommand`, `IsCollidingWithVirtualObject*`, `PushActionSwitchAnim*`; Math/strings: `Math::rand`.
- **OpenEmery:** run unchanged. `DUMMYArrest` has empty `CheckPossible`/`CheckTarget` bodies (no `return`) and is only run via `PushActionExecuteCommand`; whether the engine consults them there is **unknown** (it evidently worked in the original) — our host must not refuse it for a missing return value.

### `Game/Command/askperson.script` (replaces base)
Objects: `AskPerson` (CommandScript).
- **What:** "Person befragen" (question a person). **Changes vs base (confirmed):** also targets objects; priority −600 (base +600); no askable-person restriction and no `CanBeAsked` check; `PP_80_61` only inside `bhf_vorplatz`; targets named `ding`/`Torci` get priority 1000. Murder investigation by childID: 1 = search an object: flag `Mord` (murder) → hint `BHint_0`, a random civilian is replaced by a gangster "Moerder" (murderer) plus a 3D marker, after 60 s child 3 makes him attack everyone; else `BHint_1`; 2 = witness hint `BHint_2`; 4 = sound `istTorcid.wav` (easter egg). On objects the officer kneels (`treatinjured2`, 4 s) then child 1; `ding` → `Weihnachten` (Christmas easter egg; undefined — **likely** no-op).
- **Who:** 10 police person protos.
- **Engine functions:** Movement: `SetPosition*`, `IsInsideMap*`, `PushActionDeleteOwner*`, `PushActionExecuteCommand*`, `PushActionMove*`, `PushActionTurnTo*`, `PushActionWait*`, `SetPlacementNone*`; Vehicles: `GetEnteredCarID*`; Persons/medical: `GetEnteredHouseID*`, `GetRole`, `IsCarryingPerson`, `IsDead`, `IsInjured`, `IsLinkedWithPerson*`, `SetRole`; Police: `PushActionAskPerson*`, `SetBehaviour*`, `SetDisableGangsterSymbol*`; Objects/state: `Show*`, `HasNamePrefix`, `IsHidden*`, `Game::CreateObject*`, `Game::CreatePerson*`, `AssignCommand`, `HasCommand`, `IsCollidingWithVirtualObject*`, `PushActionSwitchAnim*`, `RemoveCommand`; UI: `Mission::PlayHint*`, `ScriptInterface::ShowMessageTickerTextForSinglePlayer*`; Audio: `Audio::PlaySample3D*`; Math/strings: `Math::rand`.
- **Reads:** gangster prototypes `gangster_0N`, sound `istTorcid.wav`.
- **OpenEmery:** run unchanged.

### `Game/Command/attachfirehose.script` (replaces base)
Objects: `AttachFireHose`, `attachfirehose_wv`, `DummyAttachFirehose`, `DummyRemoveFirehose`, `PlaceVerteiler`, `Schnellangriff`, `GF_Hydrant`, `has_wv`, `gibt_wv` (CommandScript, raw `object X : CommandScript` form); class `Firehose`; global `bool advanced = true`.
- **What:** the BFERF hose and water-supply network (**confirmed**). Base only connected a hose to a hydrant/vehicle connector.
  - `AttachFireHose` ("Schlauch anschließen"; person → hydrant or vehicle) branches on the **target's name**: own vehicle (same name as the person, not a distributor/standpipe/tank/pump) → move to connector, `DummyAttachFirehose` 7; `standrohr` → 0; portable pump `TS`, folding tank `Falt`, `AB_WASSER`, 06_45_01 → 0 (needs a supply line `has_wv` unless `advanced` is off, `BHint_3`); `Verteiler` → 7; tankers 01_24_01/05_21_01/06_23_01 → 7 (`BHint_4/5`); other vehicle → `BHint_6`. Underground hydrant `hydrant02.e4p` → child 1 (set a standpipe) or, if one stands there, `AttachFireHose` on the standpipe; other hydrants → `UseEquipment` + 0.
  - `attachfirehose_wv` ("Wasserversorgung aufbauen", lay a supply line from a hydrant to a vehicle's `wasservers` intake): rejects own hydrant (`BHint_126`), DLK from a standpipe (`BHint_7`), too many lines (`BHint_8`) → move, `DummyAttachFirehose` 2.
  - `DummyAttachFirehose` childIDs: 0 connect (non-distributor: remove right-hand object, open door G_R, give the person `attachfirehose_wv`/`PlaceVerteiler`, `UseEquipment`, then 8; distributor: place nozzle model `hsr.v3o`, `ZZ_Schnitt` 3); 1 create standpipe vehicle `Standrohr.e4p` named `standrohr` at the hydrant (not selectable, flag `Stand`, UserData = hydrant ID), then 0; 2 supply line: > 50 away → `BHint_9`; else flags `has_wv`/`gibt_wv`, the person is **hidden and made invulnerable at the intake** (UserData = vehicle ID), doors open, and **a clone (same prototype, name, health, upgrade level 3) is created next to the vehicle** to stand in for him (selected if he was); `ZZ_Schnitt` 101 + 3; 3 move to the intake, then 4; 4 dismantle: un-hide the original, restore prototype and resistances, delete the clone, `ZZ_Schnitt` 3/101, `RemoveFirehose`; 6 rapid-attack connect (doors, nozzle, auto-target, assign `Extinguish`/`Cool`, `ZZ_Schnitt` 3); 7 → 0 with door animations; 8 remove `Extinguish`/`Cool` until water flows; 9 auto-target off; 99 toggle `advanced`.
  - `DummyRemoveFirehose`: deletes an unused standpipe (clears `Stand` on the hydrant); 1 equipment none; 2 remove right-hand object.
  - `PlaceVerteiler` ("Verteiler setzen", place distributor; self, priority 1100): kneel 2.5 s, `DummyEquipment` 12 (Equipment.script creates it), guarded by `SPERRE` 0/1 (command lock).
  - `Schnellangriff` (rapid attack; vehicle with `ALARM_DUMMY`; priority 400 with Ctrl, else 50): picks a passenger with `RemoveFirehose` (+ a second with `PcmdPumpSwitch`), opens per-vehicle doors, the first leaves to `POS_SA`, takes a hose and connects (6); the second starts the pump.
  - `GF_Hydrant` (find the nearest water source, send a crew member): unassigned.
  - `Firehose` class: hose bookkeeping on `w_<name>` objects; `GetNumHoseConnected` counts visible hose holders on a vehicle including through distributors.
- **Who:** `AttachFireHose` 15 firefighter protos; `Schnellangriff` 14 fire vehicles via `Command_childs.xml`; the rest at run time.
- **Setup:** `AttachFireHose` group `CGROUP_FIREHOSE` leader, `RESTRICT2_ISHYDRANT`, priority 220.
- **Engine functions:** Movement: `GetBoundingRadiusDistXYToObject*`, `SetPosition*`, `GetRotation*`, `IsMoving*`, `SetRotation*`, `Game::FindFreePosition*`, `ClearActions*`, `GetObjectsInRange*`, `PushActionDeleteOwner*`, `PushActionExecuteCommand*`, `PushActionMove*`, `PushActionTurnTo*`, `PushActionWait*`; Vehicles: `GetEnergy`, `PushActionLeaveCar*`, `GetEnteredCarID*`, `GetMaxEnergy`, `GetNumPassengers*`, `GetPassengers*`, `GetVehicleType*`, `IsInstalled*`, `PlayAnimOpenDoor*`; Persons/medical: `GetHealth`, `IsCarryingPerson`, `IsLinkedWithPerson*`, `PlaceObjectInRightHand*`, `RemoveObjectInRightHand*`, `SetHealth`, `SetUpgradeLevel*`; Fire: `GetFirehoseID`, `GetHydrant`, `IsHydrant`, `IsHydrantInUse`, `SetResistance*`, `EnableAutoTarget*`, `GetNumUsedConnectors`, `IsConnectorFree`; Equipment: `GetEquipment`, `IsEquipped`, `PushActionGetEquipment`, `PushActionRemoveEquipment`, `PushActionUseEquipment`, `SetEquipment`; Objects/state: `GetUserData*`, `SetUserData*`, `Game::CreatePerson*`, `Game::CreateVehicle*`, `Game::GetGameObjects`, `AssignCommand`, `ChangePrototype*`, `ClearFlag`, `GetChildPosition*`, `GetPrototypeFileName*`, `HasChild*`, `HasCommand`, `IsFlagSet`, `IsPulling*`, `PushActionSwitchAnim*`, `RemoveCommand`, `SetAnimation*`, `SetChildEnabled*`, `SetCommandable*`, `SetFlag`; UI: `IsSelected*`, `Select*`, `SetSelectable*`, `Input::LCtrlPressed*`, `Input::RCtrlPressed*`, `Mission::PlayHint*`, `ScriptInterface::ShowMessageTickerTextForSinglePlayer*`; Audio: `Audio::PlaySample3D*`, `Audio::StopSample*`; Game/freeplay: `Game::GetGameString*`, `GetPlayerMP*`, `SetPlayerMP*`, `System::Log`; Math/strings: `Math::atoi`, `Math::dist`.
- **Reads:** `Standrohr.e4p`, model `hsr.v3o`, game strings `RESISTANCE_AGT_FIRE`/`RESISTANCE_FWM_FIRE`.
- **OpenEmery:** run unchanged; vital for the fire chain. Needs hidden persons that keep their hose connection, `CreatePerson` clones and the hose functions. `GF_Hydrant` is broken (uses `Pumpe` outside its block).
- **Notes:** the hidden-original/visible-clone trick is how BFERF lets a person "stay" at a supply line while the player keeps a usable unit.

### `Game/Command/attachfirehose_RapidDeployment.script`
Objects: `VcmdRapidDeployment` (CommandScript); a commented-out `GF_Hydrant` duplicate.
- **What:** unload crew, BFA/FFA persons get hoses, `DUMMYDisableSiren`, special lights.
- **Who:** nobody (0 protos, no XML, no script reference).
- **Engine functions:** Movement: `Game::FindFreePosition*`, `PushActionExecuteCommand*`, `PushActionMove*`, `PushActionTurnTo*`, `PushActionWait*`; Vehicles: `EnableSpecialLights*`, `PushActionLeaveCar*`, `GetNumPassengers*`, `GetPassengers*`; Equipment: `PushActionGetEquipment`; Objects/state: `GetPrototypeFileName*`, `HasCommand`, `SetChildEnabled*`, `SetCommandable*`.
- **OpenEmery:** dead — replaced by `Schnellangriff`; also an `&&`/`||` precedence bug.

### `Game/Command/attachfirehose_TLF.script`
Objects: `Activate_Cannon`, `TLF_Extinguish`, `TLF_Cool` (CommandScript); global `advanced`.
- **What:** "Monitor aufbauen/abbauen" (deploy/stow roof monitor). On: creates helper vehicle `TLF_WERFER` / `TLF_WERFER2` (01_24_01) / `TLF_WERFER3` (08_29_01) named `<name>_Werfer` at child `WERFER`, assigns `TLF_Extinguish`/`TLF_Cool` to the truck (disabled while `ZZ_empty` or without `ZZ_pumpon`). Off: deletes the monitor, removes the commands. `TLF_Extinguish`/`TLF_Cool` ("Objekt löschen/kühlen") forward to the monitor vehicle with `Game::ExecuteCommand("Extinguish"/"Cool")`. Child 99 toggles `advanced`.
- **Who:** `Activate_Cannon` lfw_02_1, tlf_02_1, tlf_05_1, ulf_08_1; needs `ALARM_DUMMY`. `remove.script` stows it.
- **Engine functions:** Movement: `SetPosition*`, `ClearActions*`, `PushActionDeleteOwner*`, `PushActionExecuteCommand*`, `PushActionWait*`; Vehicles: `GetVehicleType*`, `IsOnGround*`; Fire: `IsBurning`, `GetNumActiveFireChilds`, `EnableAutoTarget*`; Objects/state: `Game::CreateVehicle*`, `Game::GetGameObjects`, `AssignCommand`, `EnableCommand`, `GetChildPosition*`, `HasCommand`, `RemoveCommand`, `SetChildEnabled*`; UI: `Mission::PlayHint*`; Game/freeplay: `GetPlayerMP*`, `SetPlayerMP*`, `System::Log`.
- **Reads:** `TLF_WERFER*` prototypes.
- **OpenEmery:** run unchanged. `TLF_Cool` declares `RESTRICT_NOTBURNING` but its `CheckTarget` needs active fire children, so it is **likely** never usable. Writes into a string literal (`"   "` buffer).

### `Game/Command/attachfirehose_Tragkraftspritze.script`
Objects: `VcmdTSInstall`, `VcmdTSDeinstall`, `VcmdFaltInstall`, `VcmdFaltDeinstall` (CommandScript); class `Xmlutil` (same class name as in Bieberfelde.script).
- **What:** "TS setzen / TS aufnehmen" (set down / pick up the portable pump): needs flag `habe_TS`, not in VO `fs_squad01`; creates `Equipment_TS.e4p` named `TS` 250–300 units behind the vehicle (rotated 180°, no passengers, UserData = owner), swaps the commands, sound `Tools01.wav`, registers with Wasserlogik as an empty tank (`ZZ_Schnitt` 20); missing `habe_TS` → `BHint_11`. Pick-up only without hoses/supply line on it: drive there, delete, `ZZ_Schnitt` 100. `VcmdFalt…` ("Faltbehälter aufbauen/abbauen", folding tank `Equipment_Falt.e4p`) work the same. Child 99 toggles `advanced`.
- **Who:** `VcmdTSInstall` gwl_06_1, hlf_04_1, lfw_01_1, tlf_01_1. `VcmdFaltInstall` is only assigned by its own deinstall (**likely** dead).
- **Engine functions:** Movement: `GetTargetPoint*`, `SetPosition*`, `GetRotation*`, `SetRotation*`, `Game::FindFreePosition*`, `PushActionDeleteOwner*`, `PushActionExecuteCommand*`, `PushActionMove*`, `PushActionWait*`, `UpdatePlacement*`, `Math::EulerToMatrix*`, `Math::MultiplyMatrices*`, `Math::RotateVector*`; Vehicles: `GetNumPassengers*`, `GetNumTransported*`, `PlayAnimOpenDoor*`, `SetMaxPassengers*`, `SetMaxTransports*`; Fire: `GetNumUsedConnectors`; Objects/state: `GetUserData*`, `SetUserData*`, `Game::CreateVehicle*`, `AssignCommand`, `GetPrototypeFileName*`, `HasCommand`, `IsCollidingWithVirtualObject*`, `RemoveCommand`, `SetChildEnabled*`; UI: `Mission::PlayHint*`; Audio: `Audio::PlaySample3D*`; Game/freeplay: `GetPlayerMP*`, `SetPlayerMP*`.
- **OpenEmery:** run unchanged. Bug: a `NEWLIST` wait in deinstall overwrites the queued `ZZ_Schnitt` 100, so the removed pump stays registered (**confirmed**). The duplicate `Xmlutil` class lives in another file's namespace in the unwrapped form (**likely** harmless).

### `Game/Command/BFERFhelicopter.script`
Objects: `Helicopter_einweisen`, `Helicopter_Target`, `Helicopter_Hint` (CommandScript).
- **What:** "Hubschrauberlandeplatz einrichten" (set up a helicopter landing site). A police officer plays the `wavehelp` (wave) animation and gets the hidden `Helicopter_Target` command, which marks him as the landing marshal; other scripts (likely the rescue-helicopter logic in `Bieberfelde.script`) look for it. `Helicopter_Hint` shows hint `BHint_71` (caller named `01_84_01`, Christoph 11) or `BHint_88` (`01_84_02`, SAR 71) as help window, or message ticker in multiplayer.
- **Who:** `Helicopter_einweisen`: 11 police person prototypes (polm, polw, zpolm, bepol …). `Helicopter_Target`: flag, assigned at run time. `Helicopter_Hint`: no prototype, executed by other scripts.
- **Trigger:** `Helicopter_einweisen` self-click on the person (command bar button); others hidden/follow-up.
- **Setup:** `Helicopter_einweisen`: icon `FlyToLanding`, targets persons, `RESTRICT_SELFEXECUTE`, group `CGROUP_GETEQUIPMENT`. `Helicopter_Target`: group 21, always impossible.
- **Callbacks:** `CheckPossible`/`CheckTarget`: unequipped, not linked, not in a car, target is self.
- **Engine functions:** Persons: `Person.IsLinkedWithPerson*`, `Person.GetEnteredCarID*`, `GameObject.IsEquipped`; Objects/state: `GameObject.PushActionSwitchAnim*`, `GameObject.AssignCommand`; UI: `Game::ShowHelpTextWindow*`, `ScriptInterface::ShowMessageTickerTextForAll*`; Game: `Game::IsMultiplayer*`; CommandScript setters `*`.
- **Reads:** strings `BHint_71`, `BHint_88` (`Strings/hints.xml`, likely).
- **OpenEmery:** run unchanged.
- **Notes:** the flag is never removed in this file. **Likely** consumed by `Bieberfelde.script` (not checked here).

### `Game/Command/Bombman.script`
Objects: `Bombman` (CommandScript).
- **What:** "Bombenschutzanzug anlegen" (put on bomb-disposal suit). The person walks to the vehicle that has the same name as he does, opens rear doors `G_1`/`G_2` if not yet open (flags `DUMMY_G1`/`DUMMY_G2` on the vehicle), becomes uncommandable, walks to child `POS_G1`, turns to the vehicle, plays `gape`, waits 5 s, then runs `Create_Person` (in `Bieberfelde.script`) on the vehicle with childID 2049 (spawns person type 49, likely the bomb-suit officer) and deletes himself.
- **Who:** prototype `krd_man` (bomb squad person).
- **Trigger:** command bar button, target = his own vehicle (CheckTarget needs target name == caller name).
- **Setup:** `RESTRICT_NOTDESTROYED|RESTRICT_NOTBURNING`, callers persons.
- **Callbacks:** `CheckTarget`: not carrying/equipped/linked/in car, vehicle with caller's name exists and is not destroyed; stores it in a member. `PushActions` as above.
- **Engine functions:** Movement: `PushActionMove*`, `PushActionTurnTo*`, `PushActionWait*`; Vehicles: `Vehicle.PlayAnimOpenDoor*`, `Vehicle.IsDestroyed`, `VehicleList.GetVehicle*`, `GameObject.GetChildPosition*`; Objects/state: `AssignCommand`, `HasCommand`, `SetCommandable*`, `PushActionSwitchAnim*`, `PushActionDeleteOwner*`, `PushActionExecuteCommand*`; Persons: `IsCarryingPerson`, `IsLinkedWithPerson*`, `GetEnteredCarID*`, `IsEquipped`.
- **Reads:** nothing directly (prototype chosen by `Create_Person`).
- **OpenEmery:** run unchanged.
- **Notes:** "find my vehicle by my own name" is a BFERF convention: a unit and its vehicle share an actor name. The vehicle found in `CheckTarget` is kept in a member and reused in `PushActions` (relies on CheckTarget running right before PushActions for the same caller).

### `Game/Command/cool.script` (replaces base)
Objects: `Cool` (CommandScript).
- **What:** "Objekt kühlen" (cool an object). **Changes vs base (confirmed):** the monitor vehicles `TLF_WERFER/2/3` skip the move into range; a hazmat target (UserData 302 with flag `gefahrgut`) triggers `gefahrgut_explode` (undefined — **likely** no-op).
- **Who:** 28 firefighter protos; enabled/disabled at run time by Wasserlogik; forwarded from `TLF_Cool`.
- **Engine functions:** Movement: `GetTargetPoint*`, `PushActionExecuteCommand*`, `PushActionMove*`, `PushActionTurnBase`, `PushActionTurnTo*`; Vehicles: `GetEnteredCarID*`, `GetEnteredCarTargetID`, `GetVehicleType*`, `IsOnGround*`; Fire: `GetFirehoseID`, `GetNumActiveFireChilds`, `IsBurningOutside`, `PushActionCannonExtinguish`, `PushActionCool`, `CanUseDLKCannon`, `CheckDLKExtinguishDistance*`, `CheckExtinguishDistance`; Equipment: `GetEquipment`; Objects/state: `GetUserData*`, `GetParentHouseID`, `GetPrototypeFileName*`, `HasCommand`.
- **OpenEmery:** run unchanged; part of the extinguish chain.

### `Game/Command/Dach.script`
Objects: `VcmdRoof` (CommandScript). By Hoppah.
- **What:** "Dach ein-/ausblenden" (show/hide roof). When the caller is the dispatcher object named `dach_panel`, every object named `dach` is hidden or shown, toggled through user data 0/1; the command's icon switches `roof`/`noroof`.
- **Who:** the map object `dach_panel` in `freeplay.e4m` and `multiplayer.e4m` carries it (**confirmed** by the map scan); no prototype.
- **Trigger:** self-click command bar button on that object.
- **Setup:** cursor and icon `roof`.
- **Callbacks:** `CheckPossible`: only in freeplay or multiplayer. `CheckTarget`: target is caller.
- **Engine functions:** Objects/state: `Actor.GetUserData*`, `Actor.SetUserData*`, `Hide*`, `Show*`, `Game::GetGameObjects`; Game: `Game::IsFreeplay*`, `Game::IsMultiplayer*`; UI: `SetIcon` (called at run time).
- **Reads:** nothing.
- **OpenEmery:** run unchanged. Needs `SetIcon` to work outside the constructor (changes the button icon live).
- **Notes:** the global `DummyGroup = 20` is declared but unused. Icon changes per object of the list, last one wins.

### `Game/Command/DirectionalLights.script`
Objects: `VcmdDirectionalLightsOn`, `VcmdDirectionalLightsOff`, `DummyDirectionalLights` (CommandScript). By Hoppah.
- **What:** "Heckwarnsystem an/aus" (rear traffic-warning light bar on/off). On: creates two invisible objects (`unsichtbar.e4p`) behind the vehicle (135 and 100 units back, rotated 180°): `pRedirect` runs `PushActionRedirect` (diverts traffic around the vehicle) and `DummyRedirect` runs the `DummyDirectionalLights` watchdog loop. Both get the vehicle's player and its ID as user data. If the vehicle has a patrol path (`patrolpath01..04`) `DummyPatrol` (`VCmdStreife.script`) is executed; hazard blinkers are turned off if it has `DummyHasWarningLights`; special lights on; button swaps to Off. Off: deletes both helpers of this vehicle, blinkers back to both sides (if flagged), special lights off, swaps button to On. Watchdog: every 1 s checks the vehicle; if destroyed, invalid, smoking or currently running `EActionFindPath` (driving off) it removes the redirect helper, turns lights off, swaps the button and deletes itself.
- **Who:** `VcmdDirectionalLightsOn` on 59 vehicle prototypes (fire engines, ELW, RTW/KTW, police vans…). `Off` assigned at run time. `DummyDirectionalLights` executed by the helper object.
- **Trigger:** self-click command bar button; watchdog = timer loop via `PushActionWait` + `PushActionExecuteCommand`.
- **Setup:** On/Off: icon+cursor `directionalon`/`directionaloff`, group 27 leader, `RESTRICT_SELFEXECUTE`. Dummy: group 27.
- **Callbacks:** On `CheckPossible`: vehicle with flag `ALARM_DUMMY` (in service). Off: any vehicle. Dummy has empty `CheckPossible`/`CheckTarget` (no return statement: undefined value in C++, CINT likely returns 0).
- **Engine functions:** Objects/state: `Game::CreateObject*`, `SetPosition*`, `SetRotation`, `UpdatePlacement*`, `SetSelectable*`, `SetPlayerMP*`/`GetPlayerMP*`, `Get/SetUserData*`, `AssignCommand`, `RemoveCommand`, `HasCommand`, `HasObjectPath*`, `IsCurrentAction*`, `PushActionDeleteOwner*`, `PushActionWait*`, `PushActionExecuteCommand*`, `Game::ExecuteCommand*`; Vehicles: `EnableSpecialLights*`, `EnableBlinker*`, `IsDestroyed`, `IsSmoking`; Police/traffic: `PushActionRedirect*`; Math: `RotateVector*`, `EulerToMatrix*`, `MultiplyMatrices*`.
- **Reads:** `mod:Prototypes/Objects/Equipment/unsichtbar.e4p`.
- **OpenEmery:** run unchanged. Needs `PushActionRedirect` working on a plain object (not only a person), and `IsCurrentAction("EActionFindPath")`.
- **Notes:** removes `DummyFollow`, which no BFERF script defines (dead). The watchdog does not delete the `DummyRedirect` partner list entries other than itself; fine. Unused constant hint "Can't execute command!".

### `Game/Command/DrawWeapon.script`
Objects: `DrawWeapon` (CommandScript). Replaces base.
- **What:** "Waffe ziehen" (draw weapon). Pushes `PushActionEquipWeapon(true)`, then swaps the arrest command: removes `Arrest`, assigns `Arrest2` (`arrest2.script`, armed arrest).
- **Who:** 13 police person prototypes (polm, polw, pols SEK, polhund, zpol…).
- **Trigger:** command bar button; double-click (`SetDoubleClickable`).
- **Setup:** targets persons, double-clickable, group `CGROUP_DRAW_WEAPON` leader, equipment none, `RESTRICT_SELFEXECUTE`, keeps selection, priority 700.
- **Callbacks:** `CheckGroupVisibility`: person not equipped. `CheckTarget`: self, not equipped, not linked.
- **Engine functions:** Police: `PushActionEquipWeapon*`; Objects/state: `AssignCommand`, `RemoveCommand`; Persons: `IsEquipped`, `IsLinkedWithPerson*`.
- **Reads:** nothing.
- **Change vs base:** only the `Arrest`→`Arrest2` swap is added.
- **OpenEmery:** run unchanged.

### `Game/Command/DriveAwayPerson.script`
Objects: `DriveAwayPerson` (CommandScript). Replaces base.
- **What:** "Person wegführen" (lead a person away). Walks to the civilian (entering the house first if the caller stands in a DLK basket at that house); a gangster is fist-fought first, otherwise `PushActionArrest` (the engine "take by the arm" action).
- **Who:** 24 firefighter and rescue person prototypes (bf*, ff*, bk*).
- **Trigger:** command bar button / click on a person.
- **Setup:** targets persons, group `CGROUP_ARREST` leader, `RESTRICT_NOTARRESTED|NOTINJURED|NOTLINKED`, equipment none, callers persons, exists `CPE_NONIJURED_PERSON`.
- **Callbacks:** `CheckGroupVisibility`: not linked. `CheckTarget`: house/DLK reachability rules as base; target not squad, not drowning, normal state, not an animal.
- **Engine functions:** Movement: `PushActionMove*`, `PushActionTurnTo*`, `PushActionEnterHouse*`; Police: `PushActionArrest*`, `PushActionFistFight*`; Persons: `GetRole`, `GetState*`, `IsDrowning`, `IsContaminated`, `IsCarryingPerson`, `IsLinkedWithPerson*`, `GetEnteredCarID*`, `GetEnteredCarTargetID`, `GetEnteredHouseID*`, `IsInHouseWithGroundEntrance*`, `CanLeaveDLK*`, `GameObject.IsPulling*`, `HasCommand`.
- **Reads:** nothing.
- **Change vs base:** one added test: a contaminated target can only be led away by a unit that has `GetDichtmittel` (i.e. the hazmat equipment command, defined in `Bieberfelde.script`), and a contaminated caller cannot do it at all.
- **OpenEmery:** run unchanged.
- **Notes:** `enterHouse` is a member set in `CheckTarget` and read in `PushActions`.

### `Game/Command/dummy.script`
Objects: ~85 flag commands (CommandScript), e.g. `ICH_BIN_NA` (I am emergency doctor), `ICH_BIN_RA` (paramedic), `ICH_BIN_EH` (first aider), `ICH_BIN_AGT`, `ICH_BIN_CSA`, `ich_bin_ein_einsatzleiter` (incident commander), `ICH_HABE_PA/CSA/HS/STRETCHER/EKOFFER` (vehicle carries BA / chem suit / heat suit / stretcher / first-aid case), door-open flags `DUMMY_G1…G8`, `DUMMY_GR`, `DUMMY_AS`, `DUMMY_PU`, `DUMMY_RS`, `DUMMY_PLANE`, `ALARM_DUMMY` (vehicle in service), `DUMMY_INIT`, `DUMMY_EQUIPPED`, `DUMMYHasSiren`, station flags `BF01`, `BF02`, `FF01..03`, `RD01..04`, `PP01..05`, `WF01`, light-mast `LM`/`LMA`, oil-spill `DummyIsOelspur`, `…Abgestreut` (binder spread), `…Verursacher` (causer), `DummyHasBesen` (broom), `DummyIsLocked`, `TOR_H`, `PolEinsatz(Aktiv)`, `KTEinsatz`, `KR`/`KRA`, `Stand`, `Verteiler`, `Verteiler_block`, `habe_TS`, `PERSON_TOT` (dead), `platz1..3`, `GENERATOR_ON`, `PUMPE_ON`, `gesichtet_vu` (accident scene inspected), `DummyTentInstalled` …
- **What:** pure per-object booleans (group 20, `CheckTarget` false, empty `PushActions`) used through `AssignCommand`/`HasCommand`/`RemoveCommand`. Two do something: `DUMMYEnableLights` (childID 1 traffic light red, 2 off) and `DUMMY_ALLERTFINISHED` (ticker "<veh>: 1/<n-1>/<n> raus zum Einsatz!", crew strength out to the call).
- **Who:** assigned by Bieberfelde init, `Command_childs.xml` and many scripts.
- **Engine functions:** Vehicles: `EnableTrafficLight*`, `GetPassengers*`; Objects/state: `GetPrototypeName*`; UI: `Game::ShowHelpTextWindow*`, `ScriptInterface::ShowMessageTickerTextForAll*`; Game/freeplay: `Game::GetGameString*`, `Game::IsMultiplayer*`.
- **OpenEmery:** run unchanged. A native tag set per object would be cheaper, but the scripts need `HasCommand` semantics.
- **Notes:** `PolEinsatzAktiv` contains a stray member without return type (CINT accepts it); `DummyTentInstalled.CheckTarget` returns true (inconsistent, harmless).

### `Game/Command/emptycar.script` (replaces base)
Objects: `EmptyCar`, `DUMMY_BIKE` (CommandScript).
- **What:** "Alle Einsatzkräfte aussteigen" (all crew get out). Base: every passenger except dogs (`bark` anim) gets `PushActionLeaveCar`. **Changes vs base (confirmed):** priority 101 (base 100); not possible with `PA_BLOCK`; a patrolling vehicle runs `DummyPatrol` and drops its path; the vehicle is stopped (wait 0.05 s NEWLIST) unless extinguishing/cooling; childID 38 = only the crew commanders (`BFG/FFG/FFRG`) get out and are selected instead of the vehicle (from `GF_Absitzen` in Bieberfelde); a paramedic team is placed at `POS_G2` and plays `heckani` (rear-door animation, PCmdStretcher) when the rear door is closed; an NA without equipment queues `GetEmcase`, a person with `GetEKoffer` queues it (they fetch their case automatically); FGRT_BH also unloads transports; random: 60 % directional/rear warning lights on, 20 % that plus blue lights off, 20 % blue lights off; vehicle `PP_20_50` hides its `PERSON` child. `DUMMY_BIKE` (bicycle protos rad_, rad_aufgebaut): hides the rider child `PERSON` (entercar's `Dummy_EnterCar` shows it again).
- **Who:** 108 vehicle protos; also assigned by Bieberfelde/VCmdHospital to replacement vehicles.
- **Trigger:** button, double-click on the vehicle, self-execute; follow-up childID 38.
- **Setup:** target = self, `RESTRICT_SELFEXECUTE`, `SetDoubleClickable(true)`, priority 101.
- **Engine functions:** Movement: `SetPosition*`, `Game::ExecuteCommand*`, `HasObjectPath*`, `IsCurrentAction*`, `PushActionExecuteCommand*`, `PushActionWait*`, `RemoveObjectPath*`; Vehicles: `IsBlueLightEnabled*`, `PushActionLeaveCar*`, `GetNumPassengers*`, `GetPassengers*`, `GetTransports*`, `GetVehicleType*`, `IsDestroyed`, `IsOnGround*`; Persons/medical: `IsParamedicTeam`; Equipment: `GetEquipment`; Objects/state: `GetChildPosition*`, `GetPrototypeFileName*`, `HasAnimation*`, `HasCommand`, `SetChildEnabled*`; UI: `Deselect*`, `IsSelected*`, `Select*`.
- **OpenEmery:** run unchanged; core of the leave-vehicle chain.
- **Notes:** misleading indentation: the paramedic-team block runs for every person, not only in the `else` branch (**confirmed**; harmless).

### `Game/Command/EmptyEvac.script`
Objects: `EmptyEvac` (CommandScript).
- **What:** "Personen aussteigen lassen" (let the people get out). Every *transported* person of the vehicle gets `PushActionLeaveCar`.
- **Who:** prototype `abc_dekon` (decontamination vehicle); also assigned to the bus `BS_03_01` through `Strings/Command_childs.xml`.
- **Trigger:** self-click button; double-click.
- **Setup:** icon/cursor `emptycar`, targets vehicles, double-clickable, `RESTRICT_SELFEXECUTE`, priority 100.
- **Callbacks:** `CheckPossible`: vehicle with at least one *passenger* and the `EmptyEvac` command. `CheckTarget`: true.
- **Engine functions:** Vehicles: `Vehicle.GetPassengers*`, `Vehicle.GetTransports*`, `PushActionLeaveCar*`; `HasCommand`, `PersonList.*`.
- **Reads:** nothing.
- **OpenEmery:** run unchanged.
- **Notes:** quirk: the check counts passengers but the action unloads transports (evacuated civilians).

### `Game/Command/EnterBasket.script`
Objects: `EnterBasket` (CommandScript). Replaces base.
- **What:** "Korb betreten" (enter the turntable-ladder basket). Assigns `BasketDown` to the person, installs (outriggers) the DLK if needed, and if the basket is free and not moving: walks to the basket point (or house entrance), optionally calls the basket up/down, enters it, then runs `ZZ_Schnitt` with childID 3 on the DLK (`Wasserlogik.script`, registers a water connection, "AddCON").
- **Who:** 39 person prototypes (firefighters, rescue, emergency doctor `adaclr_doc`, police `80polm`…).
- **Trigger:** click on a DLK vehicle.
- **Setup:** as base: targets vehicles, group `CGROUP_DLK_BASKET` leader, `RESTRICT_NOTDESTROYED|RESTRICT_IDLE`, callers persons, exists `CPE_FREE_DLK`, priority 250.
- **Callbacks:** `CheckGroupVisibility`/`CheckPossible`: not in a basket. `CheckTarget`: base rules plus additions below.
- **Engine functions:** Vehicles: `GetVehicleType*`, `IsInstalled*`, `IsUplifted*`, `IsUplifting*`, `IsBasketEmpty*`, `GetInstallTargetID*`, `PushActionInstall*`, `PushActionBasketUp*`, `PushActionBasketDown*`, `Actor.GetTargetPoint*`; Persons: `PushActionEnterBasket*`, `IsInDLKBasket*`, `GetEnteredHouseID*`, `GetEnteredHouseEntrancePosition*`, `IsInHouseWithGroundEntrance*`, `GetEnteredCarID*`, `IsLinkedWithPerson*`, `IsCarryingPerson`; Fire: `GetFirehoseID`; Movement: `PushActionMove*`; Objects: `AssignCommand`, `PushActionExecuteCommand*`, `GetPrototypeFileName*`; Input: `Input::LShiftPressed*`; Game: `IsMultiplayer*`.
- **Reads:** prototype path compared: `mod:Prototypes/Persons/Ambulance/rt_doc_mp.e4p`; unused constants for `firefightermask.e4p` and `firefighternorm_upgrade2.e4p`.
- **Change vs base:** (1) a person named `p_na` or with the `rt_doc_mp` prototype passes `CheckTarget` at once, skipping every other test; (2) with left Shift held everyone else is refused (so Shift+click falls through to another command); (3) a person holding a hose cannot enter; (4) in multiplayer a person in a house without ground entrance always passes; (5) the DLK install is pushed first and the command returns early when the basket is busy; (6) the `ZZ_Schnitt` follow-up; (7) `BasketDown` assigned to the person.
- **OpenEmery:** run unchanged.
- **Notes:** for the `p_na` shortcut and the multiplayer case `mode` may stay uninitialised, so the switch may do nothing or garbage (bug, **likely** harmless in CINT where locals start at 0 → "enter directly"). `install` member is now unused.

### `Game/Command/entercar.script` (replaces base)
Objects: `EnterCar`, `BehandelnRTW`, `await_bording`, `await_bording_personal`, `Dummy_EnterCar`, `DummyIsOfficer` (CommandScript).
- **What:** "In Fahrzeug einsteigen" (enter vehicle) plus automated boarding sequences.
  - `EnterCar` **changes vs base (confirmed):** own `CheckPossible` (base used `Commands::IsEnterCarPossible`): a contaminated squad needs a free decon vehicle (`DEKONP`), not while pulling. `CheckTarget`: no civil cars, vehicle energy > 10 %; per vehicle type mostly as base, but WAW allowed for police-capable persons, BKF for firefighters, ASF needs `Repair`, NEF and ITW need `GetEmcase` (base: `Heal`), RTW/RHC also accept `DummyIsOfficer`. `PushActions`: carrying a gangster into helicopter `01_84_` → `BHint_153`; carried person with UserData 43 and life < 0 → "classify first" ticker; an unclassified patient into an ambulance → ticker + sound; sets/clears `Intensiv` on the vehicle (patient UserData < 120 or burn < 300); door target points as base; a person leading a linked person (not decon) first puts him in through the rear door (`PushActionPutInCar`), then enters by the passenger door (base did this only for the dog handler with an arrested person); bicycles (`DUMMY_BIKE`) → `Dummy_EnterCar` 1 shows the rider; a paramedic team walks to `POS_G2`, with `DUMMY_G2` plays `heckani`.
  - childIDs used when other scripts run `"entercar"` (**confirmed**): 10 — NEF follows the ambulance to the own hospital (VO `Krankenhaus`): `await_bording_personal`, warning lights, move, FMS 8, `VCmdBlue`, and disables `EmptyCar`, `MoveTo`, `VCmdEinsteigen`, `VCmdParking`, `Werkstatt`, `FahrzeugPosition`, directional lights while escorting; 20 — same to external hospital `KHA_n` (from its `To_KH_n` flag, which is removed); 30 — doctor boarded, `NEF_los`; 31 — FMS 3 + commandable; 113 — wait for crew, `DummyEquipment` 20, `goHome_pfs` 113 (Pfungstadt fire brigade); 114 — wait + `VCmdBlue` (**broken**: undeclared `obj`).
  - `await_bording` (vehicle): re-queues itself every 2 s with `ACTION_INSERTBEFORELAST` until transported persons ≥ childID. `await_bording_personal`: same until passengers ≥ number of persons with the vehicle's name (ignoring injured, persons in other cars, dogs). This makes the vehicle's later queued actions wait for boarding.
  - `BehandelnRTW` ("Im Fahrzeug behandeln", treat in the vehicle; icon `behandelninrtw`; free play/multiplayer only; needs a transported patient and `ALARM_DUMMY`): child 0: paramedic (life > 400 rule) or NA aboard and patient life < 850 → child 1 (target = patient), else straight to `VCmdHospital`. Child 1: vehicle not commandable, energy bar used as progress (UserData = max/(1000−life)), wait 45 s, child 2. Child 2 loop: +25 life per step until ≥ 970 → life 1000, energy full, commandable, `VCmdHospital`.
  - `DummyIsOfficer`: flag (group 20, `CheckPossible` false).
- **Who:** `EnterCar` 91 person protos; `BehandelnRTW` 21 ambulance protos; others via ExecuteCommand (VCmdHospital, VCmdMount, rufe_NEF, Bieberfelde).
- **Trigger:** `EnterCar` button / right-click on own vehicle; the rest follow-ups and polling loops.
- **Engine functions:** Movement: `Game::FindFreePosition*`, `PushActionExecuteCommand*`, `PushActionMove*`, `PushActionTurnTo*`, `PushActionWait*`; Vehicles: `GetEnergy`, `SetEnergy`, `Game::ExistsFreeVehicle*`, `IsBlueLightEnabled*`, `PushActionEnterCar*`, `PushActionPutInCar*`, `CanEnterDekonP*`, `GetEnteredCarID*`, `GetFreePassengers*`, `GetFreeTransports*`, `GetMaxEnergy`, `GetNumPassengers*`, `GetNumTransported*`, `GetPassengers*`, `GetTransports*`, `GetVehicleType*`, `IsCivilCar*`, `IsInLandingStage*`, `IsOnGround*`; Persons/medical: `Game::IsParamedicWithInjuredInSelection*`, `GetCarried`, `GetInjuryReason`, `GetLife`, `GetPersonType*`, `GetRole`, `IsCarryingContaminatedPerson`, `IsCarryingPerson`, `IsClassified`, `IsContaminated`, `IsDead`, `IsInjured`, `IsLinkedWithContaminatedPerson*`, `IsLinkedWithPerson*`, `IsParamedicTeam`, `SetLife`; Fire: `GetFirehoseID`; Equipment: `GetEquipment`; Objects/state: `GetUserData*`, `SetUserData*`, `HasNamePrefix`, `Game::GetActors`, `AssignCommand`, `EnableCommand`, `GetChildPosition*`, `GetObjectType`, `HasAnimation*`, `HasCommand`, `IsPulling*`, `RemoveCommand`, `SetChildEnabled*`, `SetCommandable*`; UI: `SetSelectable*`, `Input::PriorityKeyPressed*`, `Mission::PlayHint*`, `ScriptInterface::ShowMessageTickerTextForAll*`, `ScriptInterface::ShowMessageTickerTextForSinglePlayer*`; Audio: `Audio::PlaySample*`; Game/freeplay: `Game::IsFreeplay*`, `Game::IsMultiplayer*`, `System::Log`.
- **OpenEmery:** run unchanged; core of the enter-vehicle chain. `ACTION_INSERTBEFORELAST` must be supported.
- **Notes:** the STW rule is buggy (`!p.GetPersonType() == PT_x` negates before comparing); `< =` token as in base; commented-out code in `PushActions`.

### `Game/Command/EnterHouse.script`
Objects: `EnterHouse`, `DummyCheckDoor` (CommandScript). Header: modified by "Heros" to allow interior attack with a hose.
- **What:** "Gebäude betreten" (enter building). Several special cases before the base behaviour:
  - Police (unit has `DrawWeapon`) can click a house flagged `PolEinsatz`+`PolEinsatzAktiv` (police incident; only with one unit selected, or in MP) or any open house.
  - A stretcher crew (`PcmdStretcherVehicle`) can click a house flagged `KTEinsatz` (patient-transport job).
  - In `PushActions`, a house *named* `PolEinsatz` or `KH_KT`: walk to its `PolEinsatz` child (or to actor `Notaufnahme`, emergency room), wait 0–59 s, then run `KTAufnehmen` (if the house has `KTEinsatz` and the unit `ICH_HABE_STRETCHER`) or `ruhestoerungAbschliessen` (close a noise-complaint incident; both in `Bieberfelde.script`), and the unit becomes uncommandable.
  - A house named `kellerbrand` (cellar fire) is simply hidden.
  - From a DLK basket: enter directly, then `ZZ_Schnitt` childID 101 on the DLK (water logic: remove connection), remove `in_dlk`.
  - Otherwise walk to the door, then `DummyCheckDoor` childID 0: enter if not locked (and clear alarm flag `EMA_Z` for police `PP*`); if flagged `DummyIsLocked` and the unit has `DummyHasZiehFix` (lock-pulling kit): drop equipment, place a `thwbag.e4p` case next to him (step 3), crouch/work/stand up animations ~13 s, open door 0 (step 1), clear `DummyIsLocked` (step 2), delete the bag and make the unit commandable (step 4), take `EQUIP_THW_CASE` back, enter. Locked house: hint `BHint_63`; flagged locked without kit: `BHint_64`. Step 5 clears `DummyIsLocked`.
- **Who:** `EnterHouse` on 89 person prototypes (all squad persons). `DummyCheckDoor` executed as follow-up.
- **Trigger:** click on a house; `DummyCheckDoor` = follow-up chain with childID steps.
- **Setup:** keeps selection, callers persons, targets `ACTOR_OPEN_HOUSE|ACTOR_HOUSE`, priority 110.
- **Callbacks:** `CheckPossible`: not inside a house. `CheckTarget`: special cases above, a police person named `PP_80_61` only inside trigger `bhf_vorplatz` (station forecourt); a person in a basket, or one who can enter from the DLK, passes; otherwise passes unless he carries an axe and the house is locked.
- **Engine functions:** Movement: `PushActionMove*`, `PushActionTurnTo*`, `PushActionEnterHouse*`, `PushActionLeaveHouse*`, `PushActionWait*`; Houses: `OpenHouse.HasGroundEntrance*`, `GetEntrancePosition*`, `IsLocked*`, `IsDoorLocked*`, `OpenDoor*`, `IsOpen*`, `GetEntranceDoorID*`, `Person.CanEnterHouseFromDLK*`, `IsInDLKBasket*`, `GetEnteredHouseID*`, `GetEnteredCarID*`; Equipment: `PushActionRemoveEquipment`, `PushActionGetEquipment`, `GetEquipment`; Objects/state: `Game::CreateObject*`, `SetPosition*`, `SetRotation`, `SetSelectable*`, `SetPlayerMP*`, `GetPlayerMP*`, `SetCommandable*`, `HasCommand`, `RemoveCommand`, `Hide*`, `PushActionSwitchAnim*`, `PushActionDeleteOwner*`, `PushActionExecuteCommand*`, `GetChildPosition*`, `IsFlagSet`; Game: `Game::GetSelectedGameObjects*`, `Game::IsInTrigger*`, `Game::GetActor*`, `Game::GetActors`, `Game::GetGameObjects`, `IsMultiplayer*`; UI: `Mission::PlayHint*`, `ShowMessageTickerTextForAll*`; Math: `RotateVector*`, `rand`; `System::Log`.
- **Reads:** `mod:Prototypes/Objects/Equipment/thwbag.e4p`; hints `BHint_61` (basket: cannot enter here), `BHint_62` (no ground entrance), `BHint_63`, `BHint_64`.
- **Change vs base:** base targets only open houses, refuses persons holding a hose (`SetNeedsConnectedHose(CFN_FAIL)` and a `GetFirehoseID` test) and requires `CPE_ACCESSIBLE_HOUSE`; BFERF drops all three (hose inside allowed), adds `CheckPossible`, the police / patient-transport / cellar-fire / locked-door (ZiehFix) cases and the water-logic hook. The base checks (house accessible, door present, not open) are now in a branch that can never run because it is preceded by `if(true||…) return true` — so BFERF effectively lets any squad person "enter" any open house.
- **OpenEmery:** run unchanged.
- **Notes:** `CheckTarget` tests `HasCommand("PolEinsatz")` but `PushActions` tests `HasName("PolEinsatz")`: the police path in PushActions only triggers if the house is also *named* so (**likely** the mod names those houses that way). Dead store `fromDLK = true` after a `return`. Relies on members (`fromDLK`, `moveOut`) set in `CheckTarget`. `in_dlk` is not defined by any BFERF script (removal is a no-op).

### `Game/Command/essen.script`
Objects: `essen` (CommandScript). Authors "EM4Modder, edit by xKnolle & DerWeiseler".
- **What:** "Etwas essen gehen" (go and get something to eat): police crews drive to a food place, with opening hours from `Game::GetTime` (snack bar 9–20 h, burger stand 11–23, ice-cream parlour 10–18, McDonald's 8–23, fruit shop 11–16, kebab house 11–23, Subway 11–23, "Oma Frieda" lunch from 12); closed → hint with the hours. Child 0: clear actions/path, warning lights, siren and blue lights off, civil speed, hint (e.g. "Auf zum Imbiss", off to the snack bar), FMS 1, drive to the place (actor `pessen…`), turn, child 1. Child 1: crew leaves, walks to `tessen…`, plays `drink` 5 s, **health set to 1000**, then child 2: a ticker line (e.g. "Mmmh... Lecker..."). The döner-shop entry for `PP_80_61` is commented out.
- **Who:** 10 police vehicle protos (mtw, stw, rad_); PP_20_22/PP_20_50 via `Command_childs.xml`. The vehicle name (`PP_10_21`, `PP_10_22`, `PP_10_71`, `PP_10_72`, `PP_20_50`, `PP_20_21`, `PP_20_71`, `PP_20_22`) selects the place.
- **Trigger:** button (self-execute); needs passengers and no transported persons.
- **Engine functions:** Movement: `Game::ExecuteCommand*`, `ClearActions*`, `PushActionExecuteCommand*`, `PushActionMove*`, `PushActionTurnTo*`, `PushActionWait*`, `RemoveObjectPath*`, `SetSpeed*`; Vehicles: `EnableBlinker*`, `EnableBlueLights*`, `IsBlueLightEnabled*`, `PushActionLeaveCar*`, `GetPassengers*`, `GetTransports*`; Persons/medical: `SetHealth`; Objects/state: `Game::GetActors`, `HasCommand`, `PushActionInterruptAnim*`, `RemoveCommand`, `SetChildEnabled*`; UI: `Mission::PlayHint*`, `Mission::ShowMessageTickerText*`; Game/freeplay: `Game::GetGameString*`, `Game::GetTime*`; Math/strings: `Math::atof`.
- **OpenEmery:** run unchanged (needs `Game::GetTime`). Flavour, and a "heal the crew" trick.
- **Notes:** another vehicle name leaves the list empty → `GetActor(0)` on an empty list (our host must return an invalid actor, not crash). The final follow-up is queued on the last passenger only.

### `Game/Command/Evacuate.script`
Objects: `Evacuate`, `ZZ_Evacuate`, `Sammelpunkt`, `del_Sammelpunkte`, `GatherInfected`, `BombEvac` (CommandScript).
- **What:** replaces the base helicopter command with a ground evacuation system.
  - `Evacuate` "Gebäude evakuieren" (evacuate building/area): the unit walks to the house (or the clicked ground point) and runs `ZZ_Evacuate` step 1.
  - `ZZ_Evacuate` (step machine by childID): 1 = on a house, hint `BHint_65` ("leave the building at once") and every uninjured, living non-squad person inside walks to the door, leaves the house and runs step 2; on open ground, hint `BHint_66` ("clear the area at once"), a 3 s `minescan.e4p` particle effect, and each civilian within 1100 units who is uninjured, alive, outside cars/houses gets step 2 with 70 % chance (`comeout`). 2 = person looks for the nearest assembly point (objects with name prefix `Sammel_`, max 5000 units) or the bus `BS_03_01` if nearer and it has free transport places; walks there and runs step 3 (at a point) or 4 (bus). 3 = at the assembly point: re-queues step 3 in front of the action list (`ACTION_INSERT`), i.e. the person stays parked there forever. 4 = bus: `AddTransport` if room, else back to step 2.
  - `Sammelpunkt` (set assembly point, icon `Sammeln_final`): creates `starterflag.e4p` named `Sammel_<callerID>` at the clicked position, swaps its button for `del_Sammelpunkte`.
  - `del_Sammelpunkte` "Sammelpunkte entfernen" (remove assembly points): deletes this unit's flags and swaps back.
  - `GatherInfected` "Infizierte zum Sammelpunkt schicken" (send contaminated people to the assembly point): every contaminated, uninjured, alive civilian within 2000 units (skipping people in locked houses) walks to the first `Sammel_` object; hint `BHint_76` if there is none, ticker `BHint_135` otherwise.
  - `BombEvac` (vehicle loudspeaker evacuation): needs `Sammel_` points (else `BHint_31`), shows the loudspeaker text `BHint_33`, plays `FFevaku.wav`, wraps a 10 s wait between `COMMANDOSPERRE` 0/1 (command lock, `Bieberfelde.script`), and sends ~90 % of uninjured civilians within 1300 units to the first assembly point.
- **Who:** `Evacuate`: 9 prototypes (bfb, bfe, bfg, ffabc, ffe, ffg, ffre, ffrg command/officer persons, and the `tvheli01` helicopter). `Sammelpunkt`: same 8 persons. `del_Sammelpunkte`, `GatherInfected`: `ffabc` (hazmat leader). `ZZ_Evacuate`: follow-up only. `Sammelpunkt` and `BombEvac` are also assigned to vehicle `04_19_01` through `Strings/Command_childs.xml` (see the pattern section).
- **Trigger:** `Evacuate`/`Sammelpunkt`: click on house/ground (button). `del_Sammelpunkte`: self-click. `ZZ_Evacuate`: follow-up chain on civilians.
- **Setup:** `Evacuate` icon/cursor `evacuatebuilding`, no valid-target mask (commented out; `CheckTarget` accepts open house, street, floor). `Sammelpunkt` targets street|floor. `GatherInfected` callers persons. `BombEvac` callers vehicles.
- **Engine functions:** Movement: `PushActionMove*`, `PushActionTurnTo*`, `PushActionLeaveHouse*`, `PushActionWait*`, `Actor.GetTargetPoint*`, `Game::GetCommandPos*`; Persons: `IsInjured`, `IsDead`, `IsContaminated`, `GetRole`, `GetEnteredCarID*`, `GetEnteredHouseID*`, `OpenHouse.GetNonSquadPersonsInside*`, `OpenHouse.GetEntrancePosition*`, `OpenHouse.IsLocked*`; Vehicles: `GetFreeTransports*`, `AddTransport*`, `GetNumPassengers*`, `VehicleList.GetVehicle*`; Objects/state: `Game::CreateObject*`, `SetPosition*`, `Show*`, `StartParticleEffect*`, `PushActionDeleteOwner*`, `AssignCommand`, `RemoveCommand`, `GetObjectsInRange*`, `DistanceXY*`, `Game::GetGameObjectsWithPrefix`, `Game::GetGameObjects`, `PushActionExecuteCommand*`; UI: `Mission::PlayHint*`, `Game::ShowHelpTextWindow*`, `ShowMessageTickerTextForAll*`, `ShowMessageTickerTextForSinglePlayer*`; Audio: `Audio::PlaySample3D*`; Math: `rand`.
- **Reads:** `mod:Prototypes/Objects/Equipment/starterflag.e4p`, `mod:Prototypes/Objects/Particles/minescan.e4p`, `mod:Audio/FX/FFevaku.wav`; hints `BHint_31`, `BHint_33`, `BHint_65`, `BHint_66`, `BHint_76`, `BHint_135`.
- **Change vs base:** base `Evacuate` was a helicopter command (fly to an open house, `PushActionEvacuate`); its `CheckPossible` required a person and `CheckTarget` a vehicle, so the base one could hardly ever run. BFERF throws it away completely; `PushActionEvacuate` is no longer used.
- **OpenEmery:** run unchanged. Step 3 is an endless self-re-queue per parked civilian: the host must make an `ExecuteCommand` action that re-inserts itself cheap (it runs every tick, **likely**).
- **Notes:** `BombEvac` filter `Zufall != (2 || 6)` is a C slip: it compares with 1, so 90 % instead of the intended 80 %. Hints `BHint_*` live in `Strings/hints.xml`.

### `Game/Command/extinguish.script` (replaces base)
Objects: `Extinguish` (CommandScript).
- **What:** "Objekt löschen" (extinguish). Base: hose/extinguisher/DLK cannon/vehicle cannon with move into range and per-tool strength. **Changes vs base (confirmed):** priority 120; DLK cannon strength 50 (base 25); LPF airport tender 100 (base 25); hose 9 (base 20), extinguisher 5 (base 12.5); monitor helpers `TLF_WERFER/2/3` skip the move; a hazmat target (UserData 302 with `gefahrgut`) triggers `gefahrgut_explode` (undefined — **likely** no-op).
- **Who:** 28 firefighter protos; enabled/disabled per hose holder by Wasserlogik; forwarded from `TLF_Extinguish`.
- **Engine functions:** Movement: `GetTargetPoint*`, `PushActionExecuteCommand*`, `PushActionMove*`, `PushActionTurnBase`, `PushActionTurnTo*`; Vehicles: `GetEnteredCarID*`, `GetEnteredCarTargetID`, `GetVehicleType*`; Fire: `IsBurning`, `GetFirehoseID`, `GetNumActiveFireChilds`, `IsBurningInside`, `IsBurningOutside`, `PushActionCannonExtinguish`, `PushActionExtinguish`, `CanUseDLKCannon`, `CheckDLKExtinguishDistance*`, `CheckExtinguishDistance`; Equipment: `GetEquipment`; Objects/state: `GetUserData*`, `GetParentHouseID`, `GetPrototypeFileName*`, `HasCommand`.
- **OpenEmery:** run unchanged; the strengths are BFERF balance values passed to `PushActionExtinguish`/`PushActionCannonExtinguish` (our fire model maps them, D-071).

### `Game/Command/FlyTo.script`
Objects: `FlyTo` (CommandScript). Replaces base.
- **What:** "Helikopter bewegen" (move helicopter). As base, but only if the helicopter has exactly 3 passengers (full crew); then queues `FMS` childID 3 (radio status, `Bieberfelde.script`), `PushActionFlyTo` to the clicked point, `FMS` childID 4. Otherwise hint `BHint_67` ("crew not complete").
- **Who:** helicopters `d-hdec`, `tvheli01`, `uh1d`.
- **Trigger:** right-click on map (move).
- **Setup:** cursor/icon `moveto`, no highlighting, keeps selection.
- **Callbacks:** `CheckTarget` (as base): vehicle; not with priority key; lets an injured, uncarried person fall through to `LiftWithRope` when there is room; refuses an uninjured person when a THW/engineer heli has its engineer on board.
- **Engine functions:** Vehicles: `PushActionFlyTo*`, `GetPassengers*`, `GetFreeTransports*`, `GetVehicleType*`, `HasEngineerOnBoard*`, `HasTransportOnStretcher*`; Persons: `IsInjured`, `IsCarried`; Input: `Input::PriorityKeyPressed*`; `Game::GetCommandPos*`; `PushActionExecuteCommand*`; UI: `ShowHelpTextWindow*`, `ShowMessageTickerTextForAll*`; `IsMultiplayer*`.
- **Reads:** hint `BHint_67`.
- **Change vs base:** crew-of-3 requirement and FMS status follow-ups.
- **OpenEmery:** run unchanged. Our move-order path must still call scripted `FlyTo` for aircraft.
- **Notes:** unused local `PilotAnBord` ("pilot on board").

### `Game/Command/FlyToLanding.script`
Objects: `FlyToLanding` (CommandScript). Replaces base.
- **What:** "Landen" (land). BFERF lands only next to a marshal: the target must be a person carrying the hidden `Helicopter_Target` flag (set by `Helicopter_einweisen`). If the marshal no longer plays `wavehelp` the flag is removed and nothing happens. Otherwise the landing point is 400 units in front of the marshal, an approach point 1000 units in front; `GetValidLandingAngle` is asked; then (crew of 3 required, else `BHint_67`) `FMS` 3, fly to approach point, turn to marshal, fly down to the landing point, `FlyToLanding` childID 4240 on the marshal (removes the flag, idle animation), `FMS` 4.
- **Who:** helicopters `d-hdec`, `tvheli01`, `uh1d`.
- **Trigger:** click on the marshal (command bar button / target click).
- **Setup:** no valid-target mask; priority 5000 set in `CheckPossible`.
- **Callbacks:** `CheckPossible`: is a vehicle. `CheckTarget`: no stretcher transport on board (except THW heli), target person has `Helicopter_Target`. childID 4240 = cleanup step.
- **Engine functions:** Vehicles: `PushActionFlyTo*`, `GetValidLandingAngle*`, `GetPassengers*`, `GetVehicleType*`, `HasTransportOnStretcher*`; Movement: `PushActionTurnTo*`; Persons: `IsCurrentAnimation*`, `SetIdleAnimation*`; Objects: `HasCommand`, `RemoveCommand`, `GetRotation`, `PushActionExecuteCommand*`; Math: `RotateVector*`; UI: `Mission::PlayHint*`, `ShowHelpTextWindow*`, `ShowMessageTickerTextForAll*`.
- **Reads:** hint `BHint_67`; literal hint text "Landeplatz blockiert" (landing site blocked).
- **Change vs base:** base lands at any clicked floor/object point whose landing angle is valid (`>= 0`). BFERF requires the marshal, and **inverts** the angle test: it reports "blocked" when the angle is `>= 0` and lands when it is negative.
- **OpenEmery:** run unchanged, but the inverted test needs attention: **unknown** whether BFERF relies on the engine returning a negative angle here for some reason (e.g. the marshal himself counted as an obstacle) or whether it is a bug that makes landing at marshals fail. Check in the original game before implementing `GetValidLandingAngle`.
- **Notes:** `TargetPos`/`landingDirection` are members.

### `Game/Command/Futter.script`
Objects: `Hundefutter`, `Futter_geholt` (CommandScript); globals `dog`, `pol` (Person).
- **What:** an easter egg: "dog food run". The dog-unit vehicle drives to the map actor `aldi_p` (supermarket car park), the handler gets out, walks to `aldi_p2` (entrance) and hides himself; a notice asks "Which food would you like? Own brand or Frolic?"; when the notice is closed, OK makes the dog 5× faster, Cancel halves its speed; the handler comes back and gets in. `Futter_geholt` ("food fetched") is a flag on the vehicle so it only happens once; only between 08:00 and 20:59 game time and not in multiplayer.
- **Who:** no prototype lists `Hundefutter` and no script assigns it: **dead** in BFERF 1.0.2. `Futter_geholt`: flag.
- **Trigger:** would be a vehicle button; steps 0–3 chained by `PushActionExecuteCommand` with childID; step 3 polls `NoticeIsHidden` by re-queueing itself.
- **Setup:** group 815; `Futter_geholt` group 20.
- **Engine functions:** Vehicles: `PushActionMove*`, `PushActionWait*`, `PushActionLeaveCar*`, `PushActionEnterCar*`, `GetPassengers*`, `IsBlueLightEnabled*`; Persons: `HasAnimation*`, `GetSpeed*`, `SetSpeed*`, `PushActionShowHide*`; UI: `ScriptInterface::ShowNotice*`, `NoticeIsHidden*`, `DidUserHitOK*`; Game: `Game::GetTime*`, `Game::GetActors`, `IsMultiplayer*`; `AssignCommand`, `HasCommand`, `PushActionExecuteCommand*`.
- **Reads:** map actors `aldi_p`, `aldi_p2`.
- **OpenEmery:** broken or dead — not reachable.
- **Notes:** calls `VCmdWarningLightsOn` and tests `DUMMYHasWarningLights`, but the defined commands are `VcmdWarningLightsOn`/`DummyHasWarningLights` (different case): **unknown** whether the original matches command names case-insensitively. The dog speed change is permanent.

### `Game/Command/GetAxe.script`
Objects: `GetAxe` (CommandScript). Replaces base. Globals `sc`, `sd`, `sg` (char[255]).
- **What:** "Halligan-Tool holen" (fetch the Halligan tool; base: fire axe, `EQUIP_FIREAXE`). Step 0: pick the locker for this vehicle by actor name (a hard-coded table of BFERF vehicle names → locker 1/2/3/8), walk to child `POS_G<n>` (or the equipment door if unknown), turn, play `opendoor`, wait, then follow-up `GetAxe` childID 42 opens door anim `G_<n>` once (flag `DUMMY_G<n>`), play `case_give`, `PushActionGetEquipment(EQUIP_FIREAXE)`.
- **Who:** 20 firefighter person prototypes.
- **Trigger:** click on an equipment vehicle; step 42 follow-up.
- **Setup:** as base: targets vehicles|objects, group `CGROUP_GETEQUIPMENT`, `RESTRICT_NOTDESTROYED|NOTBURNING|HASFIREAXE`, callers persons, `SetNeedsCarWithFlagSet(OF_HAS_FIREAXE)`.
- **Callbacks:** `CheckPossible`: not while the unit has `leck_abdichten` (not defined anywhere in BFERF) or `DummyHasBesen` (holding a broom). `CheckTarget`: as base plus not contaminated.
- **Engine functions:** Movement: `PushActionMove*`, `PushActionTurnTo*`, `PushActionWait*`; Equipment: `PushActionGetEquipment`, `GetEquipment`, `IsFlagSet`; Vehicles: `PlayAnimOpenDoor*`, `GetChildPosition*`, `Actor.GetTargetPoint*`; Persons: `IsCarryingPerson`, `IsLinkedWithPerson*`, `GetFirehoseID`, `IsPulling*`, `GetEnteredCarID*`, `IsContaminated`; Objects: `HasCommand`, `AssignCommand`, `PushActionSwitchAnim*`, `PushActionExecuteCommand*`, `GetObjectType`.
- **Change vs base:** base just walks to the equipment door, turns and takes the axe. BFERF adds named locker positions, door animations with open-door flags, opening/handing animations, the contamination test and the broom/leak flags.
- **OpenEmery:** run unchanged. Needs vehicle child positions `POS_G<n>` and door animations `G_<n>` from the models.
- **Notes:** the door names are kept in file globals between step 0 and step 42; two units taking equipment at the same time from different vehicles can open the wrong door (race). The open-door flags `DUMMY_G<n>` are closed again elsewhere (**likely** `Bieberfelde.script`).

### `Game/Command/GetChainsaw.script`
Objects: `GetChainsaw` (CommandScript). Replaces base.
- **What:** "Kettensäge holen" (fetch chainsaw). Same pattern as `GetAxe` with its own name table (lockers 1–5, 7); the bus `BS_01_01` uses child `POS_GR` and door `G_R` (flag `DUMMY_GR`). `EQUIP_CHAINSAW`.
- **Who:** `bfs`, `ffrs`, `ffs`, `stm` (sawyers, THW).
- **Trigger/Setup/Callbacks:** as `GetAxe` with `OF_HAS_CHAINSAW`, `RESTRICT_HASCHAINSAW`.
- **Engine functions:** same set as `GetAxe`.
- **Change vs base:** as `GetAxe`.
- **OpenEmery:** run unchanged.
- **Notes:** bug: for a vehicle that is not in the table and not `BS_01_01`, the equipment-door position is overwritten by `GetChildPosition("POS_G0")` (**likely** the vehicle origin or a zero vector), so the unit walks to the wrong place.

### `Game/Command/GetEmcase.script`
Objects: `GetEmcase` (CommandScript). New in BFERF (the base game has no such command).
- **What:** "Notfallrucksack holen" (fetch the emergency backpack). Finds the vehicle that has the caller's own name; hint `BHint_70` ("car not found") if none. Walks to the locker of a long name table (lockers 1–5), opens it (`opendoor`, door anim `G_<n>`, flag `DUMMY_G<n>`, step 42), takes `EQUIP_EMERGENCY_CASE`, and gets the `Heal` command assigned (step 42).
- **Who:** 24 medical person prototypes (emergency doctors, paramedics, single-crew rescue persons, `bfm`, `ffm`, …).
- **Trigger:** self-click button (target is ignored).
- **Setup:** cursor `sendto`, icon `PAX`, `RESTRICT_SELFEXECUTE`, group `CGROUP_GETEQUIPMENT`.
- **Callbacks:** `CheckPossible`: no broom/leak flag, not contaminated, no equipment. `CheckTarget`: looks up the own vehicle into members; refuses if vehicle `01_56_01` has its child `Unsichtbar` (invisible) enabled.
- **Engine functions:** as `GetAxe`, plus `VehicleList.GetNumVehicles*`, `IsChildEnabled*`, `HasNamePrefix`, `Mission::PlayHint*`, `SetCursor`/`SetIcon`.
- **Reads:** hint `BHint_70`.
- **OpenEmery:** run unchanged.
- **Notes:** `Heal` (base `heal.script`, or BFERF's version) is given only after taking the case, so healing needs the case. Same global-string race as `GetAxe`.

### `Game/Command/GetExtinguisher.script`
Objects: `GetExtinguisher` (CommandScript). Replaces base.
- **What:** "Feuerlöscher holen" (fetch fire extinguisher). Same pattern as `GetAxe` (lockers 1–4, 6, 8; prototype `RW2_01_1.e4p` → 8). Police vehicles (`PP_` prefix) use `POS_GR`/door `G_R`; the police van `PP_10_71` instead runs `VCmdWarn` (in `Bieberfelde.script`) unless it has flag `KRA`.
- **Who:** 28 firefighter person prototypes.
- **Trigger/Setup:** as `GetAxe` with `OF_HAS_FIRE_EXTINGUISHER`, `RESTRICT_HASFIREEXT`.
- **Callbacks:** as `GetAxe`; also refuses vehicle `01_56_01` while its `Unsichtbar` child is enabled.
- **Engine functions:** as `GetAxe`, plus `IsChildEnabled*`, `GetPrototypeFileName*`, `HasNamePrefix`.
- **Reads:** prototype path compared `mod:Prototypes/Vehicles/__ Feuerwehr/RW2_01_1.e4p`.
- **Change vs base:** as `GetAxe`.
- **OpenEmery:** run unchanged.
- **Notes:** for a `PP_` vehicle not in the table (`ic == 0`) the equipment door is used, and step 42 still runs the `PP_` door branch.

### `Game/Command/GetFirehose.script`
Objects: `GetFirehose` (CommandScript). Replaces base.
- **What:** "Schlauch holen" (fetch hose). Same pattern as `GetAxe` (lockers 1–6, includes `AB_WASSER`), `EQUIP_FIREHOSE`.
- **Who:** 15 firefighter person prototypes.
- **Trigger/Setup/Callbacks:** as `GetAxe` with `OF_HAS_HOSE`, `RESTRICT_HASFIREHOSE`.
- **Engine functions:** as `GetAxe`.
- **Change vs base:** as `GetAxe`.
- **OpenEmery:** run unchanged.

### `Game/Command/GetPatient.script`
Objects: `GetPatient` (CommandScript). New in BFERF; header: "to take patients out of the SEG tent", by Bass-Ti.
- **What:** "Patient holen" (fetch patient). The person walks to the rear door of the vehicle/tent, then step 1 takes the *last* transported patient out (`RemoveTransport`), places him at the person and pushes `PushActionLift` (carry him).
- **Who:** 13 paramedic/stretcher person prototypes (adaclr, bfnfs, bfst, rdjuh, rdktw, rdsan, rdst, sar, wfst…).
- **Trigger:** click on a vehicle; step 1 is a follow-up.
- **Setup:** icon/cursor `GetPatient`, targets vehicles, `RESTRICT_NOTDESTROYED|NOTBURNING`, callers persons, equipment none, priority 220.
- **Callbacks:** `CheckGroupVisibility`: person not carrying. `CheckTarget`: caller not contaminated or equipped; not a rescue helicopter (`VT_AMBULANCE_RHC`); vehicle has a transported person unless it is a `VT_AMBULANCE_ITW` (the SEG tent / treatment vehicle type, **likely**).
- **Engine functions:** Movement: `PushActionMove*`, `PushActionTurnTo*`, `Actor.GetTargetPoint*` (`TARGET_REARDOOR`); Vehicles: `GetVehicleType*`, `GetNumTransported*`, `GetTransports*`, `RemoveTransport*`; Persons/medical: `PushActionLift`, `IsCarryingPerson`, `IsContaminated`, `SetPosition*`; `PushActionExecuteCommand*`.
- **Reads:** nothing.
- **OpenEmery:** run unchanged.
- **Notes:** an ITW with nobody inside passes `CheckTarget`; step 1 then does nothing.

### `Game/Command/GetRoadBlock.script`
Objects: `GetRoadBlock` (CommandScript). Replaces base.
- **What:** "Straßensperre holen" (fetch road block). Walks to child `POS_GR`, opening animation, step 42: for the van prototype `__ Polizei/MTW_01_1.e4p` run `VCmdWarn` unless flagged `KRA`, otherwise open door `G_R` once (flag `DUMMY_GR`); then `EQUIP_ROADBLOCK`.
- **Who:** police `80polm`, `polm`, `polm_bepol`, `polw`, `polw_bepol`.
- **Setup:** as base (`OF_HAS_ROADBLOCK`, `RESTRICT_HASROADBLOCK`, etc.); base `CheckTarget` kept plus not contaminated.
- **Engine functions:** as `GetAxe`, plus `Vehicle.IsDestroyed`, `GetPrototypeFileName*`.
- **Reads:** prototype path compared `mod:Prototypes/Vehicles/__ Polizei/MTW_01_1.e4p`.
- **Change vs base:** base walks to the equipment door; BFERF uses the rear position and door animation.
- **OpenEmery:** run unchanged.

### `Game/Command/GetShears.script`
Objects: `GetShears`, `aggregat`, `RemShears`, `ZZ_Shears` (CommandScript); counters `rue_01_46_01`, `rue_01_46_03`, `rue_02_46_01` (1 each), `rue_02_52_01` (2).
- **What:** "Rettungsschere holen" (fetch hydraulic rescue cutter). BFERF counts the rescue sets (*Rüstsätze*) per vehicle; only the four named vehicles carry them. `GetShears`: if the vehicle still has a set, walk to `POS_G1` (or `POS_G4` for `02_52_01`), `opendoor` animation, then `aggregat` ("power unit"). `aggregat`: decrements the counter, opens the doors `G_1`, `RS`, `PU`, `G_2` (or `G_3`, `G_4`, `G_6`, `RS`) once each (flags `DUMMY_*`), gives the person `RemShears`, disables his `RemoveEquipment` button, stores the vehicle ID in his user data, flags the vehicle `TH_ENTNOMMEN` ("technical rescue gear taken") and `GENERATOR_ON`, stops the vehicle's current sound (sample handle kept in the vehicle's user data) and runs `SOUND_PLAYER` childID 6 (generator sound, `Bieberfelde.script`), then `PushActionGetEquipment(EQUIP_SHEARS)`. If none is left: hint text "Florian Bieberfelde <vehicle>: no rescue sets left on the vehicle". `RemShears` (icon/cursor `drop`, "put back"): click a firefighter vehicle in service (`ALARM_DUMMY`) to return the cutter if that vehicle has room for one (counter back up), walk there, `PushActionRemoveEquipment`, swap buttons back; otherwise hint "no more rescue sets can be loaded on the vehicle". `ZZ_Shears` childID 0: resets the counter of the calling vehicle (run by `Bieberfelde.script` via `Game::ExecuteCommand`).
- **Who:** `GetShears`: `bfm`, `bfz`. `RemShears`: assigned at run time. `aggregat`: follow-up. `ZZ_Shears`: executed by `Bieberfelde.script`.
- **Trigger:** click on vehicle; follow-ups.
- **Setup:** `GetShears` targets vehicles only (base: vehicles|objects), rest as base. `RemShears` priority 1000.
- **Callbacks:** `GetShears.CheckTarget`: any vehicle in service (`ALARM_DUMMY`) passes, without the person checks (those only run for non-vehicle targets, which are not valid targets).
- **Engine functions:** as `GetAxe`, plus `GameObject.EnableCommand`, `Actor.SetUserData*`/`GetUserData*`, `Audio::StopSample*`, `RemoveCommand`, `PushActionRemoveEquipment`, `Vehicle.IsFirefighter*`, `Mission::PlayHint*`.
- **Reads:** no files; hint texts are literal German.
- **Change vs base:** base: walk to equipment door, take shears from any `OF_HAS_SHEARS` vehicle. BFERF: limited stock per named vehicle, explicit put-back command, door/generator effects.
- **OpenEmery:** run unchanged. Needs `EnableCommand` (grey out a button) and the sound-handle-in-user-data trick (`Audio::StopSample` on an int handle).
- **Notes:** the "not one of the four vehicles" branch declares a new `pos` in a block (harmless, `change` is false there and the hint is shown). Counters are script globals: not saved, and shared in multiplayer per machine (**likely**).

### `Game/Command/gohome.script` (replaces base)
Objects: `GoHome` (CommandScript).
- **What:** "Zurück zur Basis" (back to base). **Changes vs base (confirmed):** before returning it queues `BSW_abtransport` childID 3 (hearse body-removal follow-up, Bieberfelde); childID ≠ 0 → `oelspureinsatzAbschliessen` (close the oil-spill incident; undefined — **likely** no-op), then return (used by LoadUp after towing the causer's car). The rest (lights off first, DLK basket down/deinstall, refuse while decontaminating, FGRT hint) equals base.
- **Who:** 117 vehicle protos; removed from replacement vehicles by VCmdHospital/licht_umschalten (they use `VCmdParking`).
- **Trigger:** button (self-execute); follow-up from LoadUp.
- **Engine functions:** Movement: `PushActionExecuteCommand*`; Vehicles: `GetCarriedObjects*`, `PushActionBasketDown*`, `PushActionDeinstall*`, `PushActionLightOn*`, `PushActionReturnToBase*`, `GetNumPassengers*`, `GetNumTransported*`, `GetVehicleType*`, `HasTransportOnStretcher*`, `IsDecontaminating*`, `IsInstalled*`, `IsLightOn*`, `IsReady*`, `IsUplifted*`, `IsUplifting*`; UI: `ScriptInterface::ShowMessageTickerTextForSinglePlayer*`.
- **OpenEmery:** run unchanged.

### `Game/Command/heal.script` (replaces base)
Objects: `Heal`, `Stabilisieren`, `Uebernahme`, `Rea`, `Leichentuch` (CommandScript).
- **What:** "Person behandeln" (treat a person) with qualification levels. Base: move to treatment point, turn, `PushActionHeal` (priority 300, self-click). **BFERF (confirmed):** needs the emergency case (`EQUIP_EMERGENCY_CASE`) and an uncontaminated healer; target person (not flagged `PERSON_TOT`, not contaminated) or a vehicle with an enclosed person. Push: move, turn, `Uebernahme` (handover), keep the lowest life in the patient's UserData; then by qualification: NA (`ICH_BIN_NA`) heals everyone, dead → `Leichentuch`; paramedic heals if life > 400, first aider if > 900; otherwise `Stabilisieren`.
  - `Stabilisieren` (group 20): life < 1 → ticker "Reanimation", creates an invisible helper `WREA` running `Rea` with **the patient's ID in childID**, `PushActionHeal`; else "<name>: Kann Person nicht transportfähig machen!" (cannot make the patient fit for transport), life drain divided by 5, `PushActionHeal(…, true)` (keep alive only).
  - `Uebernahme`: a lower-qualified healer already treating this patient is interrupted and the caller waits 1 s (handover to the higher qualification).
  - `Rea`: loops every tick while patient life < 30, then ticker `BHint_72`, the healer runs `Stabilisieren`, helper deleted.
  - `Leichentuch` (body sheet): hint `BHint_73` (murder victim, `Mord`) or `BHint_74`; creates a corpse person `Leiche` (`leiche.e4p`) on the spot, flag `PERSON_TOT`, injured/killed/classified, UserData = original ID; the original is hidden.
- **Who:** `Heal` listed only by bestatter_single; given at run time by `GetEmcase`/Equipment when a medic takes his case. Others via follow-ups (Mission/1 uses `Stabilisieren`).
- **Engine functions:** Movement: `SetPosition*`, `SetRotation*`, `GetObjectsInRange*`, `IsCurrentAction*`, `PushActionDeleteOwner*`, `PushActionExecuteCommand*`, `PushActionMove*`, `PushActionTurnTo*`, `PushActionWait*`; Vehicles: `GetEnteredCarID*`; Persons/medical: `PushActionHeal`, `IsCarried`, `GetEnteredHouseID*`, `GetInjuredLifeDrain`, `GetInjuryReason`, `GetLife`, `GetRole`, `Injure`, `IsContaminated`, `IsDead`, `IsDrowning`, `IsHealing`, `IsInjured`, `IsRescueDog`, `IsWoundedSquad`, `SetClassified`, `SetEnteredHouseID*`, `SetInjuredLifeDrain`, `Kill`; Equipment: `GetEquipment`; Objects/state: `GetUserData*`, `SetUserData*`, `Hide*`, `Game::CreateObject*`, `Game::CreatePerson*`, `Game::GetActor*`, `AssignCommand`, `HasCommand`, `IsFlagSet`; UI: `ScriptInterface::ShowMessageTickerTextForAll*`, `ScriptInterface::ShowMessageTickerTextForSinglePlayer*`; Game/freeplay: `Game::GetGameString*`, `Game::IsMultiplayer*`.
- **Reads:** `leiche.e4p`, the empty-object prototype for `WREA`.
- **OpenEmery:** run unchanged; core of the treat chain.
- **Notes:** an illegal `break` in the NA branch (**confirmed**).

### `Game/Command/HolsterWeapon.script`
Objects: `HolsterWeapon` (CommandScript). Replaces base.
- **What:** "Waffe holstern" (holster weapon). `PushActionEquipWeapon(false)`, then swaps `Arrest2` back to `Arrest`. With childID 42 the action is inserted in front of the current list (`ACTION_INSERT`) instead of replacing it.
- **Who:** the same 13 police person prototypes as `DrawWeapon`; also queued with childID 42 by `arrest2.script` (when a suspect surrenders at gunpoint: holster, then take him by the arm).
- **Trigger:** command bar button / double-click; follow-up with childID 42.
- **Setup:** as base: targets persons, double-clickable, group `CGROUP_DRAW_WEAPON` (not leader), `RESTRICT_SELFEXECUTE`, keeps selection, priority 700.
- **Callbacks:** `CheckGroupVisibility`/`CheckTarget`: has `EQUIP_PISTOL`.
- **Engine functions:** Police: `PushActionEquipWeapon*`; `GetEquipment`, `AssignCommand`, `RemoveCommand`.
- **Change vs base:** the arrest-command swap and the childID-42 insert mode.
- **OpenEmery:** run unchanged. `ACTION_INSERT` must put the action before the running one.

### `Game/Command/hund.script`
Objects: `GetDog`, `Dograus`, `RemDog` (CommandScript).
- **What:** "Schutzhund aus Fahrzeug holen / ins Fahrzeug bringen" (get the dog out of / into the vehicle). `GetDog`: the handler (target = own vehicle with a transported dog) walks to `POS_G1`, door G_1 opens (`DUMMY_G1`), he gets `CallDog`/`SendDog`/`RemDog`, plays `gape` 3 s, then `Dograus`: the dog leaves the car, is placed at `POS_G1` (childID 424), the handler calls it (`PushActionCallDog`). `RemDog`: walk to `POS_G1`, `PushActionPutInCar` the linked dog, childID 424 closes the door.
- **Who:** `GetDog` rhf_juh (rescue-dog handler) and handlers created by Bieberfelde; `RemDog` also queued by Bieberfelde.
- **Engine functions:** Movement: `SetPosition*`, `PushActionExecuteCommand*`, `PushActionMove*`, `PushActionTurnTo*`, `PushActionWait*`; Vehicles: `PushActionLeaveCar*`, `PushActionPutInCar*`, `GetNumTransported*`, `GetTransports*`, `IsDestroyed`, `PlayAnimCloseDoor*`, `PlayAnimOpenDoor*`; Persons/medical: `IsLinkedWithPerson*`; Police: `PushActionCallDog*`; Objects/state: `AssignCommand`, `GetChildPosition*`, `HasCommand`, `PushActionSwitchAnim*`, `RemoveCommand`.
- **OpenEmery:** run unchanged.

### `Game/Command/Hydrant.script`
Objects: `SucheHydrant` (CommandScript).
- **What:** "In der Nähe nach Hydranten suchen" (search for hydrants nearby). Walk to the clicked point, then (step 1) for every object whose name contains `water` within 1100 units, show a `minefound.e4p` particle marker for 10 s.
- **Who:** `bfe`, `bfg`, `ffe`, `ffg`, `ffre`, `ffrg` (fire officers).
- **Trigger:** click on street/floor; step 1 follow-up.
- **Setup:** icon `Hydrant`, cursor `ScoutMine`; no target mask (checked in `CheckTarget`: street or floor).
- **Engine functions:** Movement: `PushActionMove*`, `Game::GetCommandPos*`; Objects: `GetObjectsWithNameInRange*`, `Game::CreateObject*`, `SetPosition*`, `StartParticleEffect*`, `PushActionWait*`, `PushActionDeleteOwner*`, `PushActionExecuteCommand*`.
- **Reads:** `mod:Prototypes/Objects/Particles/minefound.e4p`.
- **OpenEmery:** run unchanged. Needs name-substring search in range (**likely** substring, the base API name says "WithName").

### `Game/Command/install.script` (replaces base)
Objects: `Install` (CommandScript).
- **What:** "Installieren" (set up DLK turntable ladder / bridge layer). **Only change vs base:** a DLK without passengers does nothing (**confirmed**).
- **Who:** dlk, dlk_01_1, sw2_05_1; Bieberfelde references it.
- **Engine functions:** Movement: `GetTargetPoint*`, `PushActionMove*`; Vehicles: `Game::ExistsFreeBridgeInstallPoint*`, `PushActionBasketDown*`, `PushActionDeinstall*`, `PushActionInstall*`, `GetBridgeInstallPoint*`, `GetInstallTargetID*`, `GetNumPassengers*`, `GetVehicleType*`, `IsFGRBEmpty*`, `IsInstalled*`, `IsUplifted*`, `IsUplifting*`; Persons/medical: `HasGroundEntrance*`; Objects/state: `Game::GetCommandPos*`, `IsFlagSet`.
- **OpenEmery:** run unchanged.

### `Game/Command/Knast.script`
Objects: `Knast`, `DUMMYFPGefTrans`, `InGewahrsam` (CommandScript). Header: "A-Rescue Mod – freeplay prisoner transport".
- **What:** a police car with prisoners drives to the jail and hands them over. `Knast` ("jail"): switch blue lights off and stop their sound (handle in user data), pick the first free prisoner parking bay `arrestp1..4` (taken bays are marked by hidden objects `ParkplatzBelegt_<vehicle>` created from `pb.e4p` with the bay number in user data); if all are taken run `goHome_pfs` childID 906 and hint `BHint_151` ("all cells occupied, drive to your station"). Then `FMS` 6, `COMMANDOSPERRE` 0 (lock commands), drive to the bay, face along it, `DUMMYFPGefTrans` 0. `DUMMYFPGefTrans`: step 0 turns warning lights on (if not flagged), step 1 pairs passengers with prisoners: prisoner becomes a normal civilian, loses equipment, both leave the car, officer (uncommandable) takes him by the arm (`PushActionArrest`), walks to actor `arrest` (prisoner reception), `PushActionPutInBase` (prisoner disappears into the building, **likely**), runs `InGewahrsam` and gets back in; vehicle waits 15 s and repeats step 1 while prisoners remain, then `COMMANDOSPERRE` 1 and `VCmdParking` (drive back). `InGewahrsam` ("in custody"): plays `ingewahrsam.wav`, makes the officer commandable, deletes the bay marker.
- **Who:** no prototype. `Knast` is executed by `Bieberfelde.script` (when a `PP_10*` police vehicle with prisoners is sent home); the others are follow-ups.
- **Trigger:** automatic follow-up via ExecuteCommand.
- **Setup:** `Knast`: targets vehicles, `RESTRICT_SELFEXECUTE`, callers vehicles, group `DummyGroup` (declared `int DummyGroup = "99"`, a string assigned to an int: **unknown** value in CINT, likely the pointer, so the group is garbage but harmless).
- **Callbacks:** `Knast.CheckTarget`: self, not destroyed, has passengers and transports.
- **Engine functions:** Movement/vehicles: `PushActionMove*`, `PushActionTurnTo*`, `PushActionWait*`, `PushActionLeaveCar*`, `PushActionEnterCar*`, `Game::FindFreePosition*`, `GetPassengers*`, `GetTransports*`, `GetNumPassengers*`, `GetNumTransported*`, `IsDestroyed`, `IsBlueLightEnabled*`; Police: `PushActionArrest*`, `PushActionPutInBase*`, `Person.SetFleeing*`, `SetRole`, `SetBehaviour*`, `RemoveEquipment*`, `IsEquipped`; Objects: `Game::CreateObject*`, `Hide*`, `Get/SetUserData*`, `PushActionDeleteOwner*`, `SetCommandable*`, `HasCommand`, `Game::GetGameObjectsWithPrefix`, `Game::GetGameObjects`, `Game::GetActors`, `PushActionExecuteCommand*`; Audio: `PlaySample3D*`, `StopSample*`; UI: `ShowHelpTextWindow*`, `ShowMessageTickerTextForSinglePlayer*`, `Mission::PlayHint*`; `System::Log`.
- **Reads:** `mod:Prototypes/Objects/Dummy/pb.e4p`, `mod:Audio/FX/ingewahrsam.wav`; map actors `arrestp1`..`arrestp4`, `arrest`; hint `BHint_151`.
- **OpenEmery:** run unchanged.
- **Notes:** `FindFreePosition(&v, parkpos)` is called but the bay position is then used directly (the adjusted position is kept in `parkpos` by reference, **likely**). `InGewahrsam` searches the marker by the *officer's* name while it was created with the *vehicle's* name: works only because BFERF gives crew and vehicle the same name. Uses `DUMMYHasWarningLights`/`VCmdWarningLightsOn` spelling (see `Futter.script`).

### `Game/Command/KRAD.script`
Objects: `krad_aufbau` (CommandScript).
- **What:** "Stableuchte" (light rod) on the police motorcycle: toggles between prototype `RAD_.e4p` (riding) and `RAD_aufgebaut.e4p` (parked with the warning light rod up). Unfold: uncommandable, blue lights off, `open` animation, 2 s, step 1 = `ChangePrototype` to the set-up model, re-assign its commands (`VCmdDebug`, `VCmdEinsteigen`, `ALARM_DUMMY`, `VCmdWarningLightsOn`, `VCmdBlue`), 1 passenger, blue light on via `VCmdBlue`, `VcmdDirectionalLightsOn`, commandable. Fold: blue off, change back to `RAD_.e4p`, remove `GoHome`/`VCmdInit`, assign `DUMMY_INIT`, `VCmdDebug`, `ALARM_DUMMY`, `VCmdAlarm`, `FahrzeugPosition`, `VCmdEinsteigen`, `VCmdParking`, `VcmdPatrol_Path1..4`, `VCmdWarningLightsOn`, `VCmdBlue`; `close` animation, step 2 = blue light on, commandable.
- **Who:** prototypes `rad_` and `rad_aufgebaut`.
- **Trigger:** self-click button; steps 1/2 follow-ups.
- **Setup:** icon/cursor `krad_aufbau`.
- **Callbacks:** `CheckPossible`: vehicle in service (`ALARM_DUMMY`) with a rider. `CheckTarget`: self.
- **Engine functions:** Vehicles: `ChangePrototype*`, `EnableBlueLights*`, `IsBlueLightEnabled*`, `SetMaxPassengers*`, `GetNumPassengers*`, `SetAnimation*`, `PushActionSwitchAnim*`; Objects: `SetCommandable*`, `AssignCommand`, `RemoveCommand`, `HasCommand`, `GetPrototypeFileName*`, `PushActionWait*`, `PushActionExecuteCommand*`.
- **Reads:** `mod:Prototypes/Vehicles/__ Polizei/RAD_.e4p`, `…/RAD_aufgebaut.e4p`.
- **OpenEmery:** run unchanged. `ChangePrototype` must keep the object's ID, name, passengers and running action list (the follow-up after it still runs), and it drops the old command list (**likely**, which is why the script re-assigns commands).
- **Notes:** assigns `VCmdWarningLightsOn` (defined name is `VcmdWarningLightsOn`) and `VcmdPatrol_Path4` (the strings file only names paths 1–3): case/existence questions as in `Futter.script`.

### `Game/Command/Leichencheck.script`
Objects: `CheckLeiche` (CommandScript).
- **What:** "Leiche untersuchen" (examine corpse). The detective walks to (or, from a DLK, into the house of) an injured person flagged `Mord` ("murder", set by `Bieberfelde.script`), kneels 5 s, then step 9999: stands up, removes `Mord`, shows hint `BHint_75` (a joke text: a modder was killed; find the weapon).
- **Who:** detectives `zpolm`, `zpolw` (plain-clothes police).
- **Trigger:** click on the victim; step 9999 follow-up.
- **Setup:** targets persons, priority 1000, exists `CPE_INJURED_PERSON`, equipment none, icon/cursor `checkvictim`.
- **Callbacks:** `CheckGroupVisibility`: person. `CheckTarget`: same reachability tests as the base `heal` command, target injured, not carried, not an animal or rescue dog, and flagged `Mord`.
- **Engine functions:** Movement: `PushActionMove*`, `PushActionTurnTo*`, `PushActionEnterHouse*`, `PushActionWait*`; Persons: `IsInjured`, `IsCarried`, `GetRole`, `IsRescueDog`, `GetEnteredCarID*`, `GetEnteredCarTargetID`, `GetEnteredHouseID*`, `IsInHouseWithGroundEntrance*`, `IsCarryingPerson`, `IsLinkedWithPerson*`, `IsPulling*`, `IsEquipped`; `PushActionSwitchAnim*`, `HasCommand`, `RemoveCommand`, `PushActionExecuteCommand*`; UI: `Mission::PlayHint*`.
- **Reads:** hint `BHint_75`.
- **OpenEmery:** run unchanged.

### `Game/Command/licht_umschalten.script`
Objects: `licht_umschalten` (CommandScript).
- **What:** "Blaulicht/Gelblicht umschalten" (switch blue/yellow lights): swaps the vehicle between `BSW_02_1.e4p` and `BSW_02_1_orange.e4p` (`ChangePrototype`), keeps speed, stops its siren sample, removes `GoHome`/`VCmdInit`, re-assigns the standard set (`DUMMY_INIT`, `VCmdDebug`, `ALARM_DUMMY`, `VCmdAlarm`, `FahrzeugPosition`, `VCmdEinsteigen`, `VCmdParking`, `VCmdWarningLightsOn`, `VCmdBlue`), max 2 passengers, blue lights on.
- **Who:** bsw_02_1, bsw_02_1_orange; needs `ALARM_DUMMY` and passengers.
- **Engine functions:** Movement: `GetSpeed*`, `PushActionExecuteCommand*`, `SetSpeed*`; Vehicles: `IsBlueLightEnabled*`, `GetNumPassengers*`, `SetMaxPassengers*`; Objects/state: `GetUserData*`, `AssignCommand`, `ChangePrototype*`, `GetPrototypeFileName*`, `HasCommand`, `RemoveCommand`; Audio: `Audio::StopSample*`.
- **Reads:** the two prototypes under `mod:Prototypes/Vehicles/__ Polizei/`.
- **OpenEmery:** run unchanged. Shows that `ChangePrototype` resets the command list to the prototype's (the script re-assigns it) — **likely**.

### `Game/Command/lift.script` (replaces base)
Objects: `Lift` (CommandScript).
- **What:** "Person transportieren" (carry an injured person). **Changes vs base (confirmed):** no carrying of a murder victim (`Mord`); dead persons / `PERSON_TOT` only by hearse staff (`BSW`) or firefighters (`GetFirehose`); contaminated persons only by CSA wearers (`ICH_BIN_CSA`).
- **Who:** 48 person protos; Bieberfelde queues `Lift` childID 1.
- **Engine functions:** Movement: `PushActionMove*`, `PushActionTurnTo*`; Vehicles: `GetEnteredCarID*`, `GetEnteredCarTargetID`; Persons/medical: `Game::ExistsDrowningPerson`, `Game::ExistsInjuredPerson`, `PushActionEnterHouse*`, `PushActionLift`, `IsCarried`, `GetEnteredHouseID*`, `GetRole`, `IsCarryingPerson`, `IsContaminated`, `IsDead`, `IsDrowning`, `IsInHouseWithGroundEntrance*`, `IsInjured`, `IsLinkedWithPerson*`, `IsRescueDog`; Equipment: `IsEquipped`; Objects/state: `HasCommand`, `IsPulling*`.
- **OpenEmery:** run unchanged; part of the treat/transport chain.

### `Game/Command/LiftWithCrane.script`
Objects: `LiftWithCrane` (CommandScript). Replaces base.
- **What:** "Objekt anheben" (lift object with the crane). Unchanged base logic: target a recoverable, not burning, resting object or a wrecked/parked vehicle; if the crane can take it from here, `PushActionLiftWithCrane`; else, if ready, de-install, drive to a reachable position, lift.
- **Who:** `fgr` (THW recovery vehicle), `kran_7_71_1_aufgebaut` (set-up crane).
- **Trigger:** click on vehicle/object.
- **Setup:** as base: targets vehicles|objects, group `CGROUP_CRANE` leader, `RESTRICT_RECOVERABLE`.
- **Engine functions:** Vehicles: `PushActionLiftWithCrane*`, `PushActionDeinstall*`, `PushActionMove*`, `CanBeTaken*`, `FindReachablePosition*`, `IsReady*`, `IsParking*`, `IsDestroyed`, `IsSmoking`, `GetEnergy`, `GetMaxEnergy`, `GetCarriedObjects*`; Physics: `IsPhysicsSimulationEnabled*`, `IsPhysicsFreezed*`, `GetPhysicsLinearVelocity*`, `Vector.GetLen`; `IsBurning`, `IsFlagSet`.
- **Change vs base:** one addition: the vehicle named `07_71_01` (the BFERF crane) may always lift from where it stands (no reach check, no repositioning).
- **OpenEmery:** run unchanged.
- **Notes:** as base, the "angular velocity" is read with `GetPhysicsLinearVelocity` too (base bug kept).

### `Game/Command/loadup.script` (replaces base)
Objects: `LoadUp` (CommandScript).
- **What:** "Objekt aufladen" (tow truck loads a vehicle). Base: move to load point, `PushActionLoadUp`. **BFERF (confirmed)** adds a step machine by childID: 0 → 1 (move to `TARGET_LOADUP`) → 2: an oil-spill causer car (`DummyIsOelspurVerursacher`) is loaded only when no other visible car of that name lacks the flag (else `BHint_77`); child 4 then creates a hidden flagged copy (keeps the incident alive), load, child 6 → `GoHome` childID 1; other cars: 10 % chance the wreck starts smoking (`BHint_78`) instead of loading; else load, child 3 → `GoHome`. Trucks with a `down` animation use `ASF_up` (drive behind the car, lock commands with `COMMANDOSPERRE`, `down`/`up` animations, hide the car (7), delete it (10)). 5: hazmat (`gefahrgut_check` 3; undefined — **likely** no-op) then load; 8/9/11 helpers (distance check, plane child, hide), called by `Unload.script`. Target checks: no smoking vehicle; broken, destroyed, causer or parked cars allowed.
- **Who:** asf_1..4 (tow trucks); Bieberfelde queues child 0.
- **Engine functions:** Movement: `SetPosition*`, `GetRotation*`, `SetRotation*`, `DistanceXY*`, `PushActionDeleteOwner*`, `PushActionExecuteCommand*`, `PushActionMove*`, `PushActionWait*`, `Math::RotateVector*`; Vehicles: `GetEnergy`, `EnableBlueLights*`, `GetCarriedObjects*`, `IsCarryingAnything`, `PushActionLoadUp*`, `GetMaxEnergy`, `IsDestroyed`, `IsParking*`, `IsSmoking`, `SetSmokeLevelDuration`, `SetSmoking`; Equipment: `Game::ExistsObjectWithFlagSet*`; Objects/state: `Hide*`, `IsHidden*`, `Game::CreateVehicle*`, `AssignCommand`, `GetObjectType`, `GetPrototypeFileName*`, `HasAnimation*`, `HasCommand`, `IsFlagSet`, `PushActionSwitchAnim*`, `RemoveCommand`, `SetAnimation*`, `SetChildEnabled*`; UI: `Mission::PlayHint*`, `ScriptInterface::ShowMessageTickerTextForAll*`; Game/freeplay: `Game::IsMultiplayer*`, `System::Log`; Math/strings: `Math::rand`.
- **OpenEmery:** run unchanged.
- **Notes:** case 5 falls through into 6 and 9 into 10 (missing `break`); child 3's test `!A || !B` is always true, so every tow truck goes home (**confirmed**).

### `Game/Command/LZA.script`
Objects: `ZZ_LZA`, `LZA_O_li`, `LZA_O_re`, `LZA_W_li`, `LZA_W_re` (CommandScript); globals `LZA_W`, `LZA_O` (0 free, 1 lane 2 closed, 2 lane 1 closed, 3 both).
- **What:** motorway lane control (*Lichtzeichenanlage*, overhead lane signals): "Autobahn West-Ost/Ost-West linke/rechte Spur sperren/freigeben" (close/open left/right lane, westbound/eastbound). Each button toggles a hidden controller object `LZA_<dir>_<lane>` (created from `empty.e4p` on first use) and flips the signal objects of that name (special lights = green arrow, blue lights = red X, **likely**). When closing, the controller runs `ZZ_LZA` step 0: every vehicle named `BAB <dir> <lane>` (traffic on that lane) is moved to the other lane's path `BAB <dir>_<other> <lane>`: set speed, `SetObjectPath`, walk the path to a point ≥5000 units ahead, move there, `ZZ_LZA` step ≥10 on the path (keeps re-inserting moves until within 500 units of the path), then `PushActionUsePath`; marked `ZZ_LZA`. Burning-out cars (energy ≤10 %) are left. Then every 3 s step 2 repeats and deletes new unmarked cars on the closed lane. Step 1 (unused here) deletes all unmarked vehicles. Step ≥20 deletes the caller. Opening removes the controller's flag and clears its action list.
- **Who:** the four lane buttons are assigned to the police dispatcher object `15_00_00` through `Strings/Command_childs.xml`. `ZZ_LZA`: follow-up and flag.
- **Trigger:** self-click button on that object; timer loop on the hidden controller.
- **Setup:** only `ZZ_LZA` sets group 20; buttons have no icon set in the script.
- **Engine functions:** Movement/paths: `SetObjectPath*`, `GetObjectPath*`, `Path.GetNearestPointIndex*`, `Path.GetNearestPoint*`, `Path.GetPoint*`, `Path.GetNumPoints*`, `PushActionUsePath*`, `PushActionMove*`, `GetSpeed*`, `SetSpeed*`, `Distance*`; Vehicles: `GetEnergy`, `GetMaxEnergy`, `EnableSpecialLights*`, `EnableBlueLights*`; Objects: `Game::CreateObject*`, `Game::GetGameObjects`, `AssignCommand`, `HasCommand`, `RemoveCommand`, `PushActionWait*`, `PushActionDeleteOwner*`, `PushActionExecuteCommand*`; `System::Log`.
- **Reads:** `mod:Prototypes/Objects/Misc/empty.e4p`; map paths `BAB W_O 1` etc. and vehicles named `BAB W 1` etc. (spawned by the map's traffic).
- **OpenEmery:** run unchanged. Needs `PushActionExecuteCommand` with a `Path` as target (a path is an Actor here).
- **Notes:** the closed-lane loop runs every 3 s on the controller until the open branch replaces its action list (`PushActionWait(ACTION_NEWLIST, 0)`). In the do-while the found point is stored in an inner `target` that shadows the outer one; in standard C++ the vehicle would be sent to a zero vector. Whether the original CINT treats such a re-declaration as an assignment to the outer variable is **unknown** (BFERF code relies on re-declarations elsewhere, e.g. `DoorFront` twice in one scope in `EnterHouse.script`).

### `Game/Command/Monorail.script`
Objects: `DeactiveMonoSpawn` (CommandScript).
- **What:** "Monorail-Verkehr steuern" (control monorail traffic): toggles the spawn points `Tram West_Ost` and `Tram Ost_West` off/on, hints `BHint_143` ("monorail traffic stopped") / `BHint_144` ("released again"), and swaps its icon `Stop`/`Use`.
- **Who:** the map object `dach_panel` in `freeplay.e4m` and `multiplayer.e4m` carries it (**confirmed** by the map scan); no prototype or script assigns it.
- **Trigger:** command bar button.
- **Engine functions:** Game: `SpawnPointList.GetSpawnPoint*`, `SpawnPoint.SetEnabled*`; UI: `Mission::PlayHint*`, `SetIcon`.
- **Reads:** hints `BHint_143`, `BHint_144`; map spawn points.
- **OpenEmery:** run unchanged if reachable.
- **Notes:** state in a script global (`SpawnMono`), shared by all callers.

### `Game/Command/move.script` (replaces base)
Objects: `MoveTo` (CommandScript). Header "Version 1.6" (Hoppah-style auto-siren).
- **What:** "Bewegen" (move), the right-click default for all units. Base: `CheckTarget` via `Commands::CheckMoveConditions`; `PushActions` by move mode (to position / into house / house to house / house to position; hose holders `PushActionMoveWithHose`), light off, DLK/FGRR auto-deinstall and basket down. **BFERF keeps that and adds (confirmed):**
  - Priority 200. `CheckPossible` blocks vehicles with hoses on (`DummyHosesAreOn`), a connected hose (`DummyAttachFirehose`), an active monitor (`TLF_Cool`), or not yet alarmed (`DUMMY_INIT` without `ALARM_DUMMY`). `CheckTarget` rejects vehicles without crew, and officer `PP_10_07` outside trigger `bhf_vorplatz`.
  - `PushActions`: an empty vehicle with free seats does nothing. After the move: warning-light flag → insert `VCmdWarningLightsOn`; append `DummyDisableSiren` childID 2. Vehicles: stop their sound sample (UserData); crane `crane_rev` (not commandable, deinstall, `DummyCrane` — undefined, **likely** no-op); **auto-siren**: no siren yet, has `VCmdAutoSirenOff`, right Ctrl not held → distance > 1200: speed 11, insert `FMS` childID 3 (status "en route"), run `VcmdSiren`; else speed 4; right Ctrl with blue lights → `VCmdBlue` (lights off); a patrol path → `DummyPatrol`; special lights off; directional/warning-light swap.
- **Who:** 205 protos (every unit).
- **Trigger:** right-click on the map (default move), button.
- **Setup:** as base + priority 200.
- **Callbacks:** `CheckPossible`, `CheckTarget`, `PushActions` (+ the follow-ups above).
- **Engine functions:** Movement: `Commands::CheckMoveConditions*`, `Game::ExecuteCommand*`, `HasObjectPath*`, `PushActionExecuteCommand*`, `PushActionMove*`, `PushActionWait*`, `SetSpeed*`; Vehicles: `EnableBlinker*`, `EnableSpecialLights*`, `IsBlueLightEnabled*`, `IsSpecialLightEnabled*`, `PushActionBasketDown*`, `PushActionDeinstall*`, `PushActionLightOn*`, `GetFreePassengers*`, `GetNumPassengers*`, `GetPassengers*`, `GetVehicleType*`, `IsLightOn*`; Persons/medical: `PushActionEnterHouse*`, `PushActionLeaveHouse*`; Fire: `GetFirehoseID`, `PushActionMoveWithHose`; Objects/state: `GetUserData*`, `Game::GetCommandPos*`, `Game::IsInTrigger*`, `AssignCommand`, `GetPrototypeFileName*`, `HasCommand`, `RemoveCommand`, `SetCommandable*`; UI: `Input::RCtrlPressed*`; Audio: `Audio::StopSample*`; Math/strings: `Math::dist`.
- **OpenEmery:** run unchanged; core of the move chain. Depends on Sirens (`VCmdSiren`, `DummyDisableSiren`), Bieberfelde (`FMS`), VCmdLights, VCmdStreife, WarningLights. `DummyHosesAreOn` is not defined in any BFERF or base script (text search), so that test is always false.

### `Game/Command/PCmdOpenGate.script`
Objects: `DUMMYDoors`, `PCmdGates`, `DUMMYIsOpenGate`, `DUMMYIsGateSwitch`, `DUMMYIsGateObject` (CommandScript).
- **What:** "Tor öffnen/schließen" (open/close gate). A person walks to child `POS` of a switch object and then, by type:
  - switch named `gate_*` with flag `DUMMYIsGateSwitch`: `DUMMYDoors` step 3 toggles every object of the switch's name: flag `DUMMYIsOpenGate`, `open`/`close` animation and `Switch02.wav` on objects flagged `DUMMYIsGateObject`, and sets the virtual objects of the same name to terrain "Freely accessible" or "Barricade" (pathfinding blocker); then `DUMMYSounds` (not defined anywhere, no-op or error).
  - `housedoor_*` objects pass `CheckTarget` and also take this branch.
  - `b_gate_<X>` (motorway maintenance depot gates ABAS, ABMANV, ABEL, ABMULDE, ABDEKON): unit uncommandable, `gape` 3 s, step 4 toggles gate `gate_<X>` (state 38/39 in user data) and virtual objects `vo_gate_<X>`, unit commandable again.
  - `tramswitch`: step 5 toggles the switch flag; on, gives every object with prefix `Tram ` the command `PcmdGates` and starts step 6 (every 5 s delete trams without that command, i.e. new ones) with hint `BHint_80`; off, stops the loop with hint `BHint_79`.
  - steps 1/2 (passenger door open/close with head lights on) are not used in this file.
- **Who:** `PCmdGates` on 28 person prototypes (firefighters, police, THW `stm`); `DUMMYIsGateSwitch` on prototype `switchbox02`; other flags placed on map objects (**likely** by the editor).
- **Trigger:** click on a switch object; follow-ups with step numbers.
- **Setup:** `PCmdGates` priority 500, icon/cursor `use`, targets objects. Flags group 20.
- **Callbacks:** `PCmdGates.CheckPossible`: only one unit selected, person, free hands, not in a car.
- **Engine functions:** Movement: `PushActionMove*`, `PushActionTurnTo*`, `PushActionWait*`; Objects: `GetChildPosition*`, `PushActionSwitchAnim*`, `Get/SetUserData*`, `AssignCommand`, `RemoveCommand`, `HasCommand`, `SetCommandable*`, `PushActionDeleteOwner*`, `Game::GetGameObjects`, `Game::GetGameObjectsWithPrefix`, `Game::GetActors`, `Game::GetSelectedGameObjects*`, `PushActionExecuteCommand*`; Navigation: `Actor.SetVirtualObjectTerrain*`; Vehicles: `PlayAnimOpenDoor*`, `PlayAnimCloseDoor*`, `EnableHeadLights*`; Audio: `PlaySample3D*`; UI: `Mission::PlayHint*`.
- **Reads:** `mod:Audio/FX/misc/Switch02.wav`; hints `BHint_79`, `BHint_80` (texts are reinforcement calls, apparently reused hint IDs: **unknown** whether intended).
- **OpenEmery:** run unchanged. Needs `SetVirtualObjectTerrain` to change walkability/drivability at run time (our navigation must re-read blocked areas).
- **Notes:** step 3 uses `break` outside a loop to leave the function (not valid C++; CINT accepts it, **likely** as return). Assigns `PcmdGates` (lower-case c) to trams while the command is `PCmdGates`: case question as in `Futter.script`; the tram loop relies on that flag to tell old trams from new ones.

### `Game/Command/PCmdStretcher.script`
Objects: `PcmdStretcherGet`, `PcmdStretcherVehicle`, `heckani` (CommandScript). By Hoppah.
- **What:** stretcher handling by *swapping prototypes*. A single paramedic (`*_single.e4p`) and a stretcher team (`BFST.e4p`, `RDST.e4p`, … two carriers with a stretcher, **likely**) are different person prototypes.
  - `PcmdStretcherGet` "Trage holen" (fetch stretcher): only with exactly one unit selected, which must have `GetEmcase` (user data set to 0). Finds the vehicle with the caller's name (else `BHint_70`), refuses if the vehicle already has `ICH_HABE_STRETCHER` ("I have the stretcher") or is `15_89_01`/`15_19_01`; walks to `POS_G2`, `heckani` 0 opens the rear doors, step 1: hides the caller, creates the matching stretcher-team person with the same name at `POS_G2` (hidden 3 s, then shown), gives it `PcmdStretcherVehicle` and `ICH_HABE_STRETCHER`, flags the vehicle, deletes the caller.
  - `PcmdStretcherVehicle` "Trage ins Fahrzeug zurückbringen" (return stretcher to the vehicle): reverse; hint "<vehicle name>: the vehicle has no stretcher any more!" when the vehicle lacks the flag (vehicle name from `Game::GetGameString(prototype name)`); creates the single person, `heckani` 1 closes the doors.
  - `heckani` ("rear animation"): 0/1 open/close door anims `trage1`/`trage2` (flag `DUMMY_G2`); vehicle `14_86_01` first plays `trage3` and then steps 2/3.
- **Who:** `PcmdStretcherGet` on the 9 `*_single` paramedic prototypes; `PcmdStretcherVehicle` on the 9 stretcher-team prototypes (adaclr, bfnfs, bfst, rdjuh, rdktw, rdsan, rdst, sar, wfst). `heckani`: follow-up, also used by BFERF `entercar.script` and `emptycar.script`.
- **Trigger:** self-click buttons; follow-ups.
- **Setup:** both buttons `RESTRICT_SELFEXECUTE`, callers persons; icons `stretcher`/`drop`, cursors `sendto`/`drop`.
- **Callbacks:** `CheckPossible`: free hands, not in a car, not treating (`IsCurrentAction("EActionTreatPerson")`), not contaminated; Get refuses stretcher prototypes, Vehicle accepts them at once.
- **Engine functions:** Persons: `Game::CreatePerson*`, `SetPosition*`, `SetRotation`, `UpdatePlacement*`, `SetPlayerMP*`/`GetPlayerMP*`, `Hide*`, `PushActionShowHide*`, `PushActionDeleteOwner*`, `IsCurrentAction*`, `IsContaminated`, `IsCarryingPerson`, `IsLinkedWithPerson*`, `GetFirehoseID`, `IsPulling*`, `GetEnteredCarID*`; Vehicles: `PlayAnimOpenDoor*`, `PlayAnimCloseDoor*`, `GetChildPosition*`, `VehicleList.*`; Objects: `GetPrototypeFileName*`, `GetPrototypeName*`, `Get/SetUserData*`, `SetCommandable*`, `AssignCommand`, `RemoveCommand`, `HasCommand`, `Game::GetSelectedGameObjects*`, `PushActionExecuteCommand*`, `PushActionWait*`; Strings: `Game::GetGameString*`; UI: `Mission::PlayHint*`, `ShowHelpTextWindow*`, `ShowMessageTickerTextForAll*`.
- **Reads:** 18 person prototypes `mod:Prototypes/Persons/__ Bieberfelde/{BFST,RDST,RDKTW,RDSAN,WFST,ADACLR,BFNFS,RDJUH,SAR}[_single].e4p`; hint `BHint_70`; vehicle display names from the string tables.
- **OpenEmery:** run unchanged. Creating a person with the same name as the one being deleted must work (scripts find crew by name).
- **Notes:** the `Person p2 = …` declarations sit inside each `if` branch and `p2` is used after them: relies on CINT's function-wide scoping. In the original source the `heckani` constructor is misspelled `hechani()`, so it is an ordinary method that never runs; the preprocessor added an empty constructor, i.e. its target/group setup never applies (harmless, it is only run by `ExecuteCommand`). `CMD_DOORS` constant unused.

### `Game/Command/PCmdUmleitung.script`
Objects: `Cmd_Rauswinken` (CommandScript).
- **What:** "Fahrzeuge herauswinken" (wave vehicles out / divert). The officer plays `sendvehicle`; every civil car within 1800 units that stands in the same diversion zone as he does (virtual objects `UM_N1`, `UM_S1`, `UM_N2`) is sent along path `UMLEITUNG_01`/`_03`/`_02` at speed 6 (unless already on it). Every 1.2 s the command re-executes itself (endless loop until the officer gets another order).
- **Who:** traffic police `polm_traffic`, `polmw`.
- **Trigger:** self-click button; then timer loop via `PushActionWait` + `PushActionExecuteCommand`.
- **Setup:** icon/cursor `ableiten`, targets persons, `RESTRICT_SELFEXECUTE`.
- **Callbacks:** `CheckPossible`/`CheckTarget`: unequipped or holding the redirect sign, not linked, not in a car; target self.
- **Engine functions:** Movement/paths: `PushActionUsePath*` (by path name), `HasObjectPath*`; Objects: `GetObjectsInRange*`, `IsCollidingWithVirtualObject*`, `SetAnimation*`, `PushActionWait*`, `PushActionExecuteCommand*`; Vehicles: `IsCivilCar*`; Persons: `GetEquipment`, `IsEquipped`, `IsLinkedWithPerson*`, `GetEnteredCarID*`.
- **Reads:** map virtual objects and paths named above.
- **OpenEmery:** run unchanged, but see note.
- **Notes:** the file is shipped already preprocessed, and the base-class initializer `: CommandScript("CLASS_Cmd_Rauswinken", "Cmd_Rauswinken")` ended up *inside a `//` comment* on the constructor line (the author's comment ran to the end of the line). The engine learns a command's name from that initializer, so in the original the command may be nameless: **unknown** whether it worked there. Our host currently still calls it by name (`scripts_verbose.txt`).

### `Game/Command/pickup.script` (replaces base)
Objects: `PickUp` (CommandScript).
- **What:** "Aufnehmen" (pick up), **repurposed to pick up a hose distributor** (**confirmed**): `CheckTarget` accepts only a vehicle with flag `Verteiler` and returns false before the old roadblock/jump-pad/animal checks (unreachable). `PushActions`: target name ≠ caller name → help text "Verteiler abbauen nicht möglich - falsches Fahrzeug!" (cannot pick up the distributor — wrong vehicle); move to it; traffic cone `TrCone` → `DummyEquipment` 3; own `wFreeplay/verteiler.e4p` → `DummyEquipment` 13 (Equipment.script removes it). The base behaviour moved to `PickUp2`. Persons may use it with no equipment or with the dealer case.
- **Who:** 32 firefighter/police protos; queued by `GFAbbauen` (remove.script) for distributors.
- **Setup:** group `CGROUP_PICKUP` leader; targets object|vehicle (base also person); no `EQUIP_NONE` restriction.
- **Engine functions:** Movement: `GetTargetPoint*`, `HasAnyAction*`, `PushActionExecuteCommand*`, `PushActionMove*`, `PushActionTurnTo*`; Vehicles: `IsCarryingAnything`, `PushActionMoveBucket*`, `PushActionPickUp*`, `GetFreeTransports*`, `GetVehicleType*`, `IsBucketUp*`; Persons/medical: `Game::ExistsDrowningPerson`, `GetRole`, `IsDead`; Police: `GetArrestedID*`; Equipment: `Game::ExistsNormalObjectWithFlagSet*`, `GetEquipment`, `IsJumppad*`, `IsRoadblock*`; Objects/state: `GetObjectType`, `GetPrototypeFileName*`, `HasCommand`, `IsFlagSet`; UI: `Game::ShowHelpTextWindow*`.
- **OpenEmery:** run unchanged.

### `Game/Command/pickup2.script`
Objects: `PickUp2` (CommandScript).
- **What:** the base game's `PickUp` under a new name ("Aufnehmen"): fire boat picks up flotsam/drowning persons, bulldozer picks up objects, persons pick up installed roadblocks/jump pads and dead animals. **Differences from base PickUp:** no command group / `CheckGroupVisibility`; holders of `GetDichtmittel` (sealant) also qualify.
- **Who:** 8 protos (80polm, bfc, ffc, ffrc, polm, polw, polm_bepol, polw_bepol).
- **Engine functions:** Movement: `GetTargetPoint*`, `HasAnyAction*`, `PushActionMove*`, `PushActionTurnTo*`; Vehicles: `GetCarriedObjects*`, `IsCarryingAnything`, `PushActionMoveBucket*`, `PushActionPickUp*`, `GetFreeTransports*`, `GetVehicleType*`, `IsBucketUp*`; Persons/medical: `Game::ExistsDrowningPerson`, `GetRole`, `IsDead`, `IsDrowning`; Police: `GetArrestedID*`; Equipment: `Game::ExistsInstalledJumppad*`, `Game::ExistsInstalledRoadblock*`, `Game::ExistsNormalObjectWithFlagSet*`, `Game::ExistsPickableAnimal*`, `IsEquipped`, `IsJumppad*`, `IsRoadblock*`; Objects/state: `GetObjectType`, `HasCommand`, `IsFlagSet`.
- **OpenEmery:** run unchanged.

### `Game/Command/putincar.script` (replaces base)
Objects: `PutInCar` (CommandScript).
- **What:** "Person in Fahrzeug transportieren" (put the carried/led person into a vehicle). **Changes vs base (confirmed):** priority 202; police vehicles (STW/MTW/SW/GTW) accept any person leading a linked person (base required `UseRoadBlock` or `Aim`, i.e. police officers); a dead carried person is refused with `BHint_150`; the patient's lowest life is stored in UserData (read by VCmdHospital/BehandelnRTW).
- **Who:** 61 person protos; queued by entercar for linked persons.
- **Engine functions:** Movement: `GetTargetPoint*`, `PushActionMove*`, `PushActionTurnTo*`; Vehicles: `PushActionPutInCar*`, `GetEnteredCarID*`, `GetFreeTransports*`, `GetVehicleType*`, `IsDestroyed`, `IsOnGround*`; Persons/medical: `GetCarried`, `GetLife`, `IsCarryingPerson`, `IsClassified`, `IsContaminated`, `IsDead`, `IsLinkedWithPerson*`; Police: `GetArrested*`; Objects/state: `GetUserData*`, `SetUserData*`, `HasCommand`; UI: `Mission::PlayHint*`, `ScriptInterface::ShowMessageTickerTextForAll*`, `ScriptInterface::ShowMessageTickerTextForSinglePlayer*`; Game/freeplay: `Game::IsMultiplayer*`.
- **OpenEmery:** run unchanged; part of the enter-vehicle and arrest chains.

### `Game/Command/Redirect.script`
Objects: `Redirect` (CommandScript). Replaces base.
- **What:** "Fahrzeuge umleiten" (redirect traffic): `PushActionRedirect` as base, except when the officer stands on the virtual object `AUTOBAHN` (motorway): help window "Umleiten des Verkehrs auf der Autobahn nicht möglich!" (redirecting traffic on the motorway is not possible).
- **Who:** 12 police person prototypes.
- **Trigger:** self-click button.
- **Setup:** as base: targets persons, `RESTRICT_SELFEXECUTE`.
- **Engine functions:** Police: `PushActionRedirect*`; Navigation: `Game::CollectObstaclesOnVirtualObject*`; UI: `Game::ShowHelpTextWindow*`; Persons: `IsEquipped`, `GetEquipment`, `IsLinkedWithPerson*`, `GetEnteredCarID*`.
- **Reads:** nothing (message is a literal string, Windows-1252 "ö").
- **Change vs base:** the motorway test only.
- **OpenEmery:** run unchanged. `ShowHelpTextWindow` gets a literal text, not a string ID: the host must show unknown IDs as text.

### `Game/Command/remove.script`
Objects: `GFAbbauen`, `BaueAb`, `CantChange` (CommandScript); helper class `AbbauenHelper`. "Script by Antiphon, edit by xKnolle".
- **What:** "Alles abbauen/zusammenpacken" (pack everything up), for the crew commander. `GFAbbauen` plays `wavehelp`, then `AbbauenHelper::abbauen` walks all persons with the vehicle's name and gives each the next pack-up step, marking handled persons with flag `BaueAb`: stow the monitor (`Activate_Cannon`), lower the light mast (`TurnLM`), dismantle the command post (`VCmdUninstallELW`); the machinist leaves the pump; people in a DLK basket → basket down, deinstall; hose holders → `RemoveFirehose`; people with equipment → walk to the vehicle, then `RemShears` (on the car stored in UserData) or `RemoveEquipment`; hidden supply-line holders / distributor blockers → another member runs `RemoveFirehose`/`PickUp` on them. While anything is still in progress `GFAbbauen` re-queues itself (wait 0.2 s, childID 1); when nothing is left, the commander walks to the vehicle and the vehicle runs `VCmdEinsteigen` (everyone boards). An incident commander (`einsatzleiter_bma_reset`) does this for every alarmed fire vehicle (name prefixes 01_…08_) within 3500 units, delegating to that vehicle's own commander if present.
- **Who:** `GFAbbauen` bfb, bfe, bfg, ffg, ffrg (crew commanders); `BaueAb`/`CantChange` flags.
- **Trigger:** button (self-execute); self-re-queue loop.
- **Engine functions:** Movement: `IsMoving*`, `Distance*`, `GetObjectsInRange*`, `HasAnyAction*`, `IsCurrentAction*`, `IsIdle*`, `PushActionExecuteCommand*`, `PushActionMove*`, `PushActionTurnTo*`, `PushActionWait*`; Vehicles: `PushActionBasketDown*`, `PushActionDeinstall*`, `PushActionLeaveCar*`, `GetEnteredCarID*`, `IsInDLKBasket*`, `GetVehicleType*`, `IsBasketEmpty*`, `IsInstalled*`, `PlayAnimCloseDoor*`; Persons/medical: `GetState*`, `IsCarryingPerson`, `IsDead`, `IsInjured`, `IsLinkedWithPerson*`, `IsRescueDog`; Fire: `GetFirehoseID`; Equipment: `GetEquipment`; Objects/state: `GetUserData*`, `HasNamePrefix`, `Game::GetActor*`, `AssignCommand`, `HasCommand`, `IsCurrentAnimation*`, `IsFlagSet`, `IsPulling*`, `PushActionSwitchAnim*`, `RemoveCommand`, `SetCommandable*`; Game/freeplay: `System::Log`.
- **OpenEmery:** run unchanged. Polls every 0.2 s over all crews in range: cheap but frequent.
- **Notes:** `abbauen` has a bare `return;` in a `bool` function and tests the undefined flag `HabeSchere`; `AbbauenHelper::` calls non-static members (**confirmed**). Changing outfits back is commented out.

### `Game/Command/RemoveEquipment.script`
Objects: `RemoveEquipment`, `RemoveObjectInHand` (CommandScript). Replaces base.
- **What:** "Ausrüstung ablegen" (put equipment down).
  - Person with equipment: `PushActionRemoveEquipment`, and loses `DummyHasZiehFix`.
  - Clicking the ground (new: floor is a valid target) is only allowed with `EQUIP_DEALERCASE`: walk there, then `DummyEquipment` step 2 (`Equipment.script`, places the case, **likely**).
  - Person holding a broom (`DummyHasBesen`), sealing material (`leck_abdichten_zufall`) or binder (`UseBindemittel`): uncommandable, `putobj2` animation, `RemoveObjectInHand` (drops the right-hand prop, removes `DummyHasBesen`, `UseBesen`, `UseBindemittel`, `leck_abdichten`, `leck_abdichten_zufall`, commandable again), `putobj2_b`.
  - Person with a stretcher child `Trage` but no patient child `Trage_Patient` and no equipment: walk to the vehicle named like the caller with the first letter replaced by `v`, at child `Trage_Pos`, then `DummyStretcher` step 2 — **no BFERF script defines `DummyStretcher`**, so this branch is dead (a leftover from Hoppah's stretcher script).
- **Who:** `RemoveEquipment` on 60 person prototypes; `RemoveObjectInHand` follow-up, also used by `Bieberfelde.script`.
- **Trigger:** self-click button (no longer double-click), or click on the ground.
- **Setup:** icon/cursor `drop`, targets person|floor, `RESTRICT_SELFEXECUTE`, `SetNeedsConnectedHose(CFN_FAIL)`, keeps selection, priority 600 (base also double-clickable).
- **Callbacks:** `CheckPossible`: as base plus stretcher and hand-prop cases; falls off the end without `return` when nothing applies (undefined in C++, **likely** 0 in CINT). `CheckTarget`: no hose, not in car, not an un-holstered pistol, not the redirect sign; ground only for the dealer case.
- **Engine functions:** Equipment: `PushActionRemoveEquipment`, `GetEquipment`, `Person.RemoveObjectInRightHand*`; Objects: `HasChild*`, `GetChildPosition*`, `IsCommandEnabled`, `HasCommand`, `RemoveCommand`, `SetCommandable*`, `PushActionSwitchAnim*`, `PushActionWait*`, `PushActionExecuteCommand*`, `Game::GetGameObjects`; Movement: `PushActionMove*`, `PushActionTurnTo*`, `Game::GetCommandPos*`; `GetFirehoseID`, `GetEnteredCarID*`.
- **Change vs base:** base only removes equipment (target self, double-clickable). BFERF adds the ground target, hand props, ZiehFix flag and the dead stretcher path.
- **OpenEmery:** run unchanged.

### `Game/Command/removefirehose.script` (replaces base)
Objects: `RemoveFirehose` (CommandScript); global `advanced`.
- **What:** "Schlauch deinstallieren" (disconnect hose). Base: walk the hose back to its hydrant/vehicle and remove it. **BFERF (confirmed):** a hose holder leaves a house if needed, `PushActionMoveWithHose` to the hydrant/connector, `UseEquipment` 10 s, `ZZ_Schnitt` 101, `DummyRemoveFirehose` 2 and 0 (delete an unused standpipe) or 1 (distributor). An empty-handed person targeting a vehicle with a supply line (`has_wv`, child `wasservers`): if the hidden supply-line holder has his name → `DummyAttachFirehose` 3 (dismantle the line); else hint "Falsche Person: <vehicle> benötigt: <name>" (wrong person, the vehicle needs <name>). Priority 1000, or 100 when the target vehicle is installed. Child 99 toggles `advanced`.
- **Who:** 15 firefighter protos; queued by remove.script.
- **Engine functions:** Movement: `GetTargetPoint*`, `PushActionExecuteCommand*`, `PushActionMove*`; Vehicles: `IsInstalled*`; Persons/medical: `PushActionLeaveHouse*`, `GetEntranceDoorID*`, `GetEntrancePosition*`, `HasGroundEntrance*`, `GetEnteredHouseID*`; Fire: `GetFirehoseID`, `GetHydrant`, `IsHydrant`, `IsHydrantInUse`, `PushActionMoveWithHose`, `GetUsedConnectorPosition`, `IsUsingConnector`; Equipment: `GetEquipment`, `PushActionUseEquipment`; Objects/state: `GetUserData*`, `Game::GetActor*`, `Game::GetGameObjects`, `HasChild*`, `HasCommand`, `IsFlagSet`, `RemoveCommand`; UI: `Mission::PlayHint*`.
- **OpenEmery:** run unchanged; part of the extinguish chain.

### `Game/Command/rufe_NEF.script`
Objects: `rufe_1_82`, `rufe_64_82`, `ausrichten`, `Warte_ZNA`, `NEF_los` (CommandScript). Header "Freeplay Alarm TLF v1.0" (a-rescue and Magicman).
- **What:** alarm sequence for the two doctor's cars `11_82_01` (call sign 1/82) and `64_82_01` (12/82), whose doctors come from a hospital / practice. `rufe_1_82`: destroyed vehicle → hint "1/82 wurde zerstoert…" (destroyed, no longer available); creates the driver (`RDKTW_single.e4p` / `RDST_single.e4p`) at VO `RD01`/`RD02`, shows him after 7 s, he runs `"entercar"` on the car; the car waits 8–10 s, `await_bording_personal` 1, `VCmdBlue`, drives to `1_82_wait`/`64_82_01_wait`, aligns with the parking object `<name>_p` (`ausrichten` copies its rotation) and reverses onto it (`PushActionMoveToPoint`), then `Warte_ZNA` (wait for the doctor) childID 1/2 (alarm mode 0) or 10/20 (mode 1). `Warte_ZNA`: after 0–30 s a doctor (`RDNm`/`RDNw`, random male/female) appears at VO `NA01`/`NA02` and runs `"entercar"` childID 30 (→ `NEF_los`) or 31 (FMS 3 + commandable only). `NEF_los`: FMS 3, siren on, drive to object `<name>_ao` (**likely** the incident address), commandable.
- **Who:** queued by the NEF alarm commands in `Bieberfelde.script` (childID 0 when the alarm target is floor/street, else 1).
- **Trigger:** follow-up chain only.
- **Setup:** `Warte_ZNA` group 99; `rufe_*` `CheckTarget` rejects self, yet they are queued on self with check flag `false`.
- **Engine functions:** Movement: `SetPosition*`, `GetRotation*`, `SetRotation*`, `Game::FindFreePosition*`, `PushActionExecuteCommand*`, `PushActionMove*`, `PushActionMoveToPoint*`, `PushActionShowHide*`, `PushActionWait*`, `Math::EulerToMatrix*`, `Math::MultiplyMatrices*`, `SetAutoHealDistance*`; Vehicles: `IsDestroyed`; Objects/state: `Game::CreatePerson*`, `Game::GetActors`, `Game::GetGameObjects`, `HasCommand`, `RemoveCommand`, `SetCommandable*`; UI: `Mission::PlayHint*`; Game/freeplay: `Game::IsMultiplayer*`, `GetPlayerMP*`, `SetPlayerMP*`, `System::Log`.
- **Reads:** prototypes `RDKTW_single`, `RDST_single`, `RDNm`, `RDNw`; map objects `1_82_wait`, `64_82_01_wait`, `<name>_p`, `<name>_ao`; VOs `RD01`, `RD02`, `NA01`, `NA02`.
- **OpenEmery:** run unchanged if the map objects exist; dereferences `GetActor(0)` of possibly empty lists (must not crash).

### `Game/Command/Shoot.script`
Objects: `Shoot` (CommandScript). Replaces base.
- **What:** "Feuern" (fire). As base: turn to target, `PushActionShoot`. Added: the officer named `PP_80_61` (railway/federal police unit) may only shoot targets standing on virtual object `bhf_vorplatz` (station forecourt).
- **Who:** 13 police person prototypes.
- **Trigger:** click on person/vehicle/object while armed.
- **Setup:** as base: targets person|vehicle|object, `RESTRICT_SHOOTABLE|NOTDESTROYED|NOTINJURED`, priority 700 (lowered to −700 at run time for squad vehicles).
- **Engine functions:** Police: `PushActionShoot*`, `PushActionTurnTo*`; `GetEquipment`, `IsCollidingWithVirtualObject*`, `Vehicle.IsCivilCar*`, `GetVehicleType*`, `IsOnGround*`; `SetPriority` at run time.
- **Change vs base:** the `PP_80_61` restriction.
- **OpenEmery:** run unchanged. `SetPriority` is changed inside `CheckTarget`, per target: the host must read the priority after `CheckTarget` when choosing the default command.
- **Notes:** `CheckPossible` falls off the end without `return` for unarmed persons (base bug kept).

### `Game/Command/Sichtung.script`
Objects: `sichten`, `sichten_einzel`, `dummy_sichten`, `sichten_vu` (CommandScript); prototype path globals and `versch = 100`, `range = 1000`.
- **What:** triage (*Sichtung*) of casualties with coloured tags.
  - `sichten` "Sichtung durchführen" (perform triage; only with left Shift held): finds the first injured or dead, untagged, non-animal person within 1000 units, walks to him and runs `sichten_einzel` 1; it also queues itself again first, so the emergency-doctor leader keeps triaging everyone in range.
  - `sichten_einzel` (single triage): move to the treatment point, kneel 2 s, stand up, `dummy_sichten` 1 on the patient, then `sichten` again.
  - `dummy_sichten`: flag on triaged persons and tag logic. Step 1: delete old tag, store life in the patient's user data, flag him, `SetClassified(true)`, create a tag object `Anhaengekarte` ("tag card") 100 units above him: black if dead, blue if life < 100 (expectant), red < 400, yellow < 900, else green; the tag runs step 2. Step 2 (loop on the tag): hide while the patient is carried, delete when he is no longer injured, otherwise follow his position. Step 3 (called elsewhere, **likely** by `Bieberfelde.script` or not at all): replace the tag with blue.
  - `sichten_vu` "Verunfallte Fahrzeuge sichten" (triage crashed vehicles; only with left Ctrl and without emergency case): walk to a vehicle with a trapped person (not in water, not carried, not yet flagged), uncommandable, `gape` 10 s, hint `BHint_132` ("vehicle checked by EMS; trapped person may now be freed"), flag `gesichtet_vu` (required by BFERF `useshears.script`).
- **Who:** `sichten` on `rdlnam` (lead emergency doctor); `sichten_vu` on 19 medical person prototypes; others follow-ups/flags.
- **Trigger:** self-click with Shift (`sichten`), click on vehicle with Ctrl (`sichten_vu`); loops via follow-ups.
- **Setup:** icons `sichtung`, `sichtung_vu`; `sichten_vu` targets vehicles.
- **Engine functions:** Movement: `PushActionMove*`, `PushActionTurnTo*`, `PushActionWait*`, `Actor.GetTargetPoint*`; Persons/medical: `GetLife`, `IsInjured`, `IsDead`, `IsCarried`, `GetRole`, `SetClassified`, `IsContaminated`, `GetEquipment`; Vehicles: `HasEnclosedPerson*`, `IsInsideWater*`; Objects: `Game::CreateObject*`, `SetPlacementNone*`, `SetPosition*`, `Show*`, `Hide*`, `Get/SetUserData*`, `AssignCommand`, `HasCommand`, `GetObjectsInRange*`, `PushActionDeleteOwner*`, `PushActionSwitchAnim*`, `SetCommandable*`, `PushActionExecuteCommand*`; Input: `LShiftPressed*`, `LCtrlPressed*`; UI: `ShowHelpTextWindow*`, `ShowMessageTickerTextForAll*`.
- **Reads:** `mod:Prototypes/Objects/Misc/sichtung_{rot,gelb,gruen,blau,schwarz}.e4p`; hint `BHint_132`.
- **OpenEmery:** run unchanged. `SetClassified` is the engine's own triage marker (**likely** shown in the casualty UI).
- **Notes:** when nobody is left to triage, `sichten` re-queues itself with no wait: a busy loop of one `ExecuteCommand` per tick until the player gives another order (cheap but endless). Each tag polls every tick too. Several `PushActionExecuteCommand` calls pass only 4 arguments (the bool defaults). Uses `Target==0` on an `Actor*` to detect a deleted patient.

### `Game/Command/Sirens.script`
Objects: `VCmdSiren`, `DummyUpdatePos`, `DummyDisableSiren`, `DummyFindPath`, `DummyHasSiren`, `VCmdAutoSirenOn`, `VCmdAutoSirenOff` (CommandScript). By Bass-Ti, modified by Hoppah.
- **What:** "Sondersignal an/aus" (siren on/off) with per-vehicle siren sounds.
  - `VCmdSiren` on (no `DummyHasSiren`, or childID 2): blue lights on via `Game::ExecuteCommand("VCmdBlue")` if needed; plays the looping 3D sample `mod:Audio/FX/Sirens/<prototype name>_<c>.wav`, where `<c>` is one character of the prototype *file path* at a fixed offset (44, 49 or 42 depending on the vehicle-name prefix `0`/`1`/`P`/`01_8`/`02_8`; **likely** the variant digit in the file name); attaches the sound to the vehicle; reuses or creates a hidden helper `<vehicle name>HelpingObjekt_Hoppah` (`empty.e4p`) that stores the sound handle and runs `DummyUpdatePos` with the handle as childID; flags `DummyHasSiren`; handle also in the vehicle's user data. Off: blue off if childID 1, unattach and stop the sample, stop the helper's loop, run `FMS` 4 (radio status) unless the vehicle is in a hospital zone (virtual objects `KH_Back`, `Krankenhaus`, `POL_KH`), remove the flag. The icon is switched between `sirenson`/`sirensoff` inside `CheckPossible`.
  - `DummyUpdatePos` (timer loop on the helper, every tick): while the vehicle exists, has energy, is visible, the sample plays, blue lights are on and it is moving or has actions, move the sound and the helper to the vehicle; else stop the siren, `FMS` 4 (outside hospital zones), clear the flag and delete the helper.
  - `DummyDisableSiren`: the same switch-off, run by BFERF `move.script`, `VCmdStreife.script`, `VCmdHospital.script` (childID 1 also blue off, 3 no FMS).
  - `DummyHasSiren`, `DummyFindPath`: pure flags.
  - `VCmdAutoSirenOn`/`Off` "Sondersignal Automatik an/abschalten" (automatic siren on/off): just swap each other; the state is read by BFERF `move.script`, `Bieberfelde.script`, `VCmdStreife.script` (siren starts automatically on an emergency move when `…AutoSirenOff` is present, i.e. automatic mode is on).
- **With the move order** (BFERF and KH `move.script`, **confirmed** from the scripts): a
  vehicle's move stops the siren sample (`StopSample` on the vehicle's user data). With
  automatic siren on and no `DummyHasSiren` it then starts the siren if the way is long
  enough (BFERF more than 1,200 units, KH 600). So a siren already on goes silent with a new
  order, and its loop switches it off; **unknown** whether players see this in the original.
- **KH differences:** the sample is `Audio/FX/Sirens/<prototype name>.wav`, the helper waits
  2 s before it first checks, and the loop wants the vehicle moving (so a siren switched on
  while standing is heard for 2 s).
- **OpenEmery:** both run unchanged (`tests/script/test_siren_scripts_game_data.cpp`).
- **Who:** `VCmdSiren` on 93 vehicle prototypes, `VCmdAutoSirenOff` on 89, `VCmdAutoSirenOn` on 3 KTWs (patient transport: automatic off by default); also assigned/removed by `Bieberfelde.script`, `Verkehrskontrolle.script`. Flags/loops: run time.
- **Trigger:** self-click button; helper loop via `PushActionExecuteCommand`; executed by other scripts.
- **Setup:** `VCmdSiren`: icon/cursor `sirenson`, `RESTRICT_SELFEXECUTE`, callers vehicles, priority 75. Auto buttons: group 23 leader, `RESTRICT_SELFEXECUTE`, icons `autosirenon`/`autosirenoff`. Flags: group 22.
- **Callbacks:** `VCmdSiren.CheckPossible`: vehicle in service (`ALARM_DUMMY`) unless named `AB_*`. `CheckTarget`: self and has `MoveTo` (the condition also tests `!GetVehicleType() == VT_…`, an operator-precedence slip that is always false, so effectively "has `MoveTo`").
- **Engine functions:** Audio: `Audio::PlaySample3D*` (returns a handle), `StopSample*`, `IsPlaying*`, `UpdatePos*`, `GameObject.AttachSound*`, `UnattachSound*`; Vehicles: `IsBlueLightEnabled*`, `GetEnergy`, `GetVehicleType*`, `IsMoving*`, `GetNumActions*`, `IsCurrentAction*`, `IsHidden*`, `IsCollidingWithVirtualObject*`; Objects: `Game::CreateObject*`, `Hide*`, `SetPosition*`, `Get/SetUserData*`, `GetPrototypeName*`, `GetPrototypeFileName*`, `AssignCommand`, `RemoveCommand`, `HasCommand`, `PushActionWait*`, `PushActionDeleteOwner*`, `PushActionExecuteCommand*`, `Game::ExecuteCommand*`, `Game::GetGameObjects`; UI: `SetIcon` at run time.
- **Reads:** `mod:Audio/FX/Sirens/*.wav` (named after the vehicle prototype, e.g. `01_10_01_1.wav`), `mod:Prototypes/Objects/Misc/empty.e4p`.
- **OpenEmery:** run unchanged. Requirements: `PlaySample3D` must return an integer handle usable later from any script; `AttachSound` should make the sound follow the vehicle (the script also moves it every tick as a fallback); `SetIcon` from `CheckPossible` must change the button icon. Our siren could later replace this, but the flags must stay because other scripts read them.
- **Notes:** the update loop runs one `ExecuteCommand` per tick per siren (no wait). In `VCmdSiren` off, if no helper matches, `mSirTest` is uninitialised and `list.GetObject(garbage)` is used (**likely** harmless as a null object in the original). The `mDummy` declared inside `if`/`else` and used after them relies on CINT scoping. Both spellings `VCmdAutoSirenOff` and `VcmdAutoSirenOff` are used across scripts.

### `Game/Command/Throw.script`
Objects: `Throw` (CommandScript). Replaces base.
- **What:** "Blendgranate werfen" (throw flash grenade). As base (move to a throw position if needed, turn, `PushActionThrow`); added: plays `flashbang_sound.wav` at the thrower at once (when the order is given, not when the grenade lands).
- **Who:** `pols` (SEK/SWAT).
- **Trigger:** click on floor/object/house; self-click activation.
- **Setup:** as base: targets floor|object|virtual|house|open house, keeps selection, `SetSelfClickActivation(true)`, no highlighting, priority 600.
- **Engine functions:** Police: `PushActionThrow*`, `Person.GetThrowPosition*`; Movement: `PushActionMove*`, `PushActionTurnTo*`, `Game::GetCommandPos*`; Audio: `PlaySample3D*`; `GetEquipment`, `GetEnteredCarID*`.
- **Reads:** `mod:Audio/FX/equipment/flashbang_sound.wav`.
- **Change vs base:** the sound only.
- **OpenEmery:** run unchanged.

### `Game/Command/Tram.script`
Objects: `TramSteuerung` (CommandScript).
- **What:** "tram control": a two-tram shuttle loop. Step 0: trams `TOW` and `TWO` show, drive to `TOWtarget`/`TWOtarget` with `PushActionMoveToPoint` (speed 30), hide, step 1: teleport back to `TOWstart`/`TWOstart`, wait 10 s, step 0 again.
- **Who:** no prototype; the only caller (`Game/Mission/mp_freeplay.script`) is commented out: **dead** in BFERF 1.0.2 (the monorail now uses spawn points, see `Monorail.script`).
- **Trigger:** would be a follow-up loop.
- **Engine functions:** `PushActionMoveToPoint*`, `PushActionShowHide*`, `PushActionWait*`, `SetPosition*`, `VehicleList.GetVehicle*`, `Game::GetGameObjects`, `PushActionExecuteCommand*`.
- **OpenEmery:** not needed — unreachable.
- **Notes:** step 0 is run on the caller passed through (`Caller` is forwarded as the *target* of step 1, and step 1 uses `Caller`); passes 4 arguments to `PushActionExecuteCommand`.

### `Game/Command/UmziehenLNA.script`
Objects: `UmziehenLNA`, `UmziehenNA` (CommandScript).
- **What:** "Zum LNA umziehen" / "Zum NA umziehen" (change into lead emergency doctor / emergency doctor). Same as `Bombman`: walk to `POS_G3` of the vehicle with the same name, open door `G_1` once (`DUMMY_G1`), `gape` 5 s, `Create_Person` with childID 2037 (LNA, type 37) or 2016 (NA, type 16), delete self.
- **Who:** `UmziehenLNA` on `bfnm` (fire-service doctor); `UmziehenNA` on `rdlnam` (lead emergency doctor).
- **Trigger:** click on own vehicle.
- **Setup:** icons/cursors `LNA`/`NA`, `RESTRICT_NOTDESTROYED|NOTBURNING`, callers persons.
- **Engine functions:** as `Bombman.script`.
- **OpenEmery:** run unchanged.
- **Notes:** a role change is implemented as delete + spawn of another prototype (state such as user data and flags is lost).

### `Game/Command/Unload.script`
Objects: `Unload` (CommandScript). Replaces base.
- **What:** "Objekt abladen" (unload object, tow/crane trucks). As base, plus: an empty `Wait(0)` first, and for vehicles with a `down` animation (tilting tow bed): command lock (`COMMANDOSPERRE` 0), `LoadUp` 11, `down` anim, 6 s, `LoadUp` 9, `up` anim, 6 s, unlock.
- **Who:** no BFERF prototype lists `Unload` and no script assigns it (base: `asf`, `asf2`, `robot`). BFERF tow trucks (`asf_1..4`) only have `LoadUp`, and BFERF `loadup.script` sends them home after loading; it has no case for childIDs 9/11 either. **Likely dead** in BFERF.
- **Trigger:** self-click/double-click button.
- **Setup:** as base: icon/cursor `drop`, targets vehicles, double-clickable, `RESTRICT_SELFEXECUTE`, priority −10.
- **Callbacks:** as base: carries something and `CheckUnloadPossible` at the unload target point for each carried object.
- **Engine functions:** Vehicles: `PushActionUnload*`, `CheckUnloadPossible*`, `GetCarriedObjects*`, `IsCarryingAnything`, `Actor.GetTargetPoint*`, `HasAnimation*`, `PushActionSwitchAnim*`, `PushActionWait*`, `PushActionExecuteCommand*`.
- **OpenEmery:** not needed for BFERF (dead); the base version is needed for the base game.

### `Game/Command/Use.script`
Objects: `Use`, `DummySetCommandable`, `GetEKoffer`, `PlaceKoffer`, `RemoveEKoffer`, `DeleteKoffer` (CommandScript).
- **What:** "Objekt benutzen" (use object), rebuilt around BFERF's freeplay events.
  - `Use`: enable and walk to the target's child `POS`, turn. For an electrical box (`ebox*`, needs `ICH_HABE_EKOFFER`): uncommandable, `putobj`, step 1 drops the right-hand case and places `emcase3.e4p` (`bswbag`) next to him, step 2 works 30 s (`useobjmidloop`), step 10. Other usable objects go to step 10 at once. Step 10 ends the event: disables children `blitz1`/`blitz2` (sparks), clears the object's actions, `Game::SetEventFinished(<event id from the object's user data>, true, 1)`, user data −1, clears `OF_USABLE`; if the worker is `BS_02_01` he takes the case back (`PlaceKoffer`, `DeleteKoffer`) and becomes commandable.
  - `GetEKoffer` "Werkzeugkoffer holen" (fetch tool case): walk to `POS_GR` of the vehicle with the caller's name, open the equipment door 6 s, close it, `PlaceKoffer`, remove `PickUp`, `Pull`, `StopPull`, `RemoveEquipment`, `GetPylone`, `Repair`, `RemovePylone`, assign `RemoveEKoffer`.
  - `PlaceKoffer`: `PlaceObjectInRightHand("Equipment/emcase3.V3O")`, flag `ICH_HABE_EKOFFER`, commandable.
  - `RemoveEKoffer` "Werkzeugkoffer ablegen" (put tool case down): animation, removes the prop, gives the seven commands back, removes itself and the flag.
  - `DeleteKoffer`: deletes all `bswbag` objects. `DummySetCommandable` 0/1: uncommandable/commandable.
- **Who:** `Use` on `adac_man`, `bomb_man`, `krd_man`, `swb` (breakdown service, bomb squad, utility worker); `GetEKoffer` on `swb` (utility company, *Stadtwerke*); others follow-ups / assigned at run time.
- **Trigger:** `Use`: click on usable object, also self-click activation; others self-click buttons or follow-ups.
- **Setup:** `Use` as base: targets object|house|open house|vehicle, `RESTRICT_USABLE`, priority 700, self-click activation. `GetEKoffer`: icon/cursor `ekoffer`, `RESTRICT_SELFEXECUTE`, group `CGROUP_GETEQUIPMENT`. `RemoveEKoffer`: icon/cursor `drop`, `RESTRICT_SELFEXECUTE`.
- **Callbacks:** `Use.CheckPossible`: person and any `OF_USABLE` object exists. `CheckTarget`: e-boxes need the case. `GetEKoffer.CheckTarget`: target is the own vehicle, caller not equipped.
- **Engine functions:** Objects: `SetChildEnabled*`, `GetChildPosition*`, `ClearActions*`, `ClearFlag`, `Get/SetUserData*`, `Game::ExistsObjectWithFlagSet*`, `Game::CreateObject*`, `SetPosition*`, `PushActionDeleteOwner*`, `SetCommandable*`, `AssignCommand`, `RemoveCommand`, `HasCommand`, `PushActionSwitchAnim*`, `PushActionWait*`, `PushActionExecuteCommand*`, `Game::GetGameObjects`; Persons: `PlaceObjectInRightHand*`, `RemoveObjectInRightHand*`; Vehicles: `PlayAnimOpenDoor*`, `PlayAnimCloseDoor*` (`DAT_EQUIPMENT`), `VehicleList.GetVehicle*`; Movement: `PushActionMove*`, `PushActionTurnTo*`; Game: `Game::SetEventFinished*`.
- **Reads:** `mod:Prototypes/Objects/Equipment/emcase3.e4p`, model `Equipment/emcase3.V3O` (a model path relative to the mod's `Models/`, **likely**).
- **Change vs base:** base walks to the target and calls the engine action `PushActionUse`. BFERF never calls `PushActionUse`: using an object always means "finish the event stored in its user data". Base mission objects that rely on `PushActionUse` would not work under BFERF (not relevant for BFERF's own maps).
- **OpenEmery:** run unchanged. `PlaceObjectInRightHand` takes a model path, not a prototype.
- **Notes:** `Game::Game::SetEventFinished` is written with a doubled scope (CINT accepts it). `DummySetCommandable` duplicates `ARM_SetCommandable.script`.

### `Game/Command/UseAxe.script`
Objects: `UseAxe` (CommandScript). Replaces base.
- **What:** "Halligan-Tool benutzen" (use Halligan tool; base: fire axe). As base: cut a cutable object (move to `TARGET_AXE`, `PushActionUseEquipment` 45 s) or break a locked entrance door / inner door (`PushActionUseEquipment` 7 s). Added: if the house is flagged `DummyIsLocked` (needs the ZiehFix kit, see `EnterHouse`), `DummyCheckDoor` step 5 clears that flag before the door is forced.
- **Who:** 20 firefighter person prototypes.
- **Trigger:** click on object/house while holding the tool.
- **Setup:** as base (targets object|open house, callers persons, equipment `EQUIP_FIREAXE`, exists `CPE_CUTABLE_OBJECTS|CPE_LOCKED_HOUSE`) plus group 40 and a `CheckGroupVisibility` (holding the tool).
- **Callbacks:** `CheckTarget` as base; sets the cursor (`usechainsaw` for cutting, `useaxe` for doors) per target.
- **Engine functions:** Equipment: `PushActionUseEquipment`; Houses: `OpenHouse.IsLocked*`, `IsDoor*`, `IsDoorLocked*`, `GetEntrancePosition*`, `GetDoorPosition*`, `GetChildPosition*`; Movement: `PushActionMove*`, `PushActionTurnTo*`; `IsFlagSet`, `IsBurning`, `HasCommand`, `PushActionExecuteCommand*`, `SetCursor` at run time.
- **Change vs base:** group 40, group visibility, the `DummyIsLocked` hook.
- **OpenEmery:** run unchanged. `SetCursor` changed in `CheckTarget` per target must be honoured by the cursor UI.

### `Game/Command/UseChainsaw.script`
Objects: `UseChainSaw` (CommandScript). Replaces base.
- **What:** "Motorsäge benutzen" (use chainsaw). As base (move to `TARGET_CHAINSAW`, `PushActionUseEquipment` 10 s); added: then `CloseEvent` (`Bieberfelde.script`) with the target's user data as childID (event ID), and for objects named `sturm` (storm debris) a follow-up childID 9738 that deletes the object.
- **Who:** `bfm`, `bfs`, `bfz`, `ffm`, `ffrm`, `ffrs`, `ffs`, `stm`.
- **Trigger:** click on a cutable object while holding a chainsaw.
- **Setup:** as base (targets objects, `RESTRICT_CUTABLE|NOTBURNING`, callers persons, equipment chainsaw, exists `CPE_CUTABLE_OBJECTS`) plus group 42 and a group-visibility check.
- **Engine functions:** Equipment: `PushActionUseEquipment`; Movement: `PushActionMove*`, `PushActionTurnTo*`; Objects: `Actor.GetUserData*`, `PushActionDeleteOwner*`, `PushActionExecuteCommand*`, `GetEquipment`, `GetEnteredCarID*`.
- **Change vs base:** event closing and storm-debris removal.
- **OpenEmery:** run unchanged.

### `Game/Command/useshears.script` (replaces base)
Objects: `UseShears` (CommandScript).
- **What:** "Objekt aufschneiden" (cut open a crashed car with hydraulic shears). **Changes vs base (confirmed):** group 41 with `CheckGroupVisibility` (only shown while holding shears); cutting time from game string `SHEARS_TIME` (base 6 s); the rescuer's own vehicle must be within 800 units of the car (`BHint_82`, followed by an illegal `break`); the car must have been inspected first (flag `gesichtet_vu`, else `BHint_131`).
- **Who:** bfm, bfz.
- **Engine functions:** Movement: `GetTargetPoint*`, `Distance*`, `PushActionMove*`, `PushActionTurnTo*`; Vehicles: `GetPhysicsLinearVelocity*`, `IsPhysicsFreezed*`, `IsPhysicsSimulationEnabled*`, `GetEnteredCarID*`, `HasEnclosedPerson*`; Persons/medical: `IsCarried`; Equipment: `GetEquipment`, `PushActionUseEquipment`; Objects/state: `HasCommand`, `IsInsideWater*`; UI: `Game::ShowHelpTextWindow*`, `Mission::PlayHint*`, `ScriptInterface::ShowMessageTickerTextForAll*`; Game/freeplay: `Game::GetGameString*`, `Game::IsMultiplayer*`; Math/strings: `Math::atoi`.
- **OpenEmery:** run unchanged.

### `Game/Command/VCmdChange.script`
Objects: `ChangePA`, `ChangeHupf`, `ChangeCSA`, `ChangeHS`, `ChangeKSS`, `DummyChange`, `PERSON_ANI`, `PA_BLOCK`, `MIT_PA`, `OHNE_PA`, `PCmd_AGT`, `RESETAGT` (CommandScript); string constants for the BF/FF/FFR/BK person prototypes per role (AGT, FWM, CSA, HOT, SAW).
- **What:** changing a firefighter's outfit at his vehicle: "Atemschutzgerät anlegen" (put on BA, `ChangePA`), "Chemikalienschutzanzug anlegen" (chemical suit, `ChangeCSA`), "Hitzeschutzanzug anlegen" (heat suit, `ChangeHS`), "Waldarbeiterausrüstung anlegen" (chainsaw gear, `ChangeKSS`), "Zusatzausrüstung ablegen" (take extra gear off, `ChangeHupf`). The person walks to the vehicle's equipment door, the door opens, he kneels (`treatinjured2`, not commandable; `PERSON_ANI`) for 6 s (BA, chainsaw) or 12 s (suits), then `DummyChange` swaps his **prototype** (model, commands, abilities) to the matching role file. **Confirmed.**
- **Who:** `ChangePA` 8 protos (bfh, bfm, bfz, bkm, ffh, ffm, ffrh, ffrm); `ChangeHupf` 14; `ChangeCSA` 3 (bfa, ffa, ffra); `ChangeHS` 4; `ChangeKSS` 4 (machinists). `PCmd_AGT` (11 fire vehicles) and `MIT_PA`/`OHNE_PA` (9) are assigned through `Strings/Command_childs.xml`; `RESETAGT` is executed by `Bieberfelde.script`.
- **Trigger:** button with the own vehicle as target; follow-ups (`DummyChange` childID, `PERSON_ANI`); hidden flag `PA_BLOCK`; button toggle `MIT_PA`⇄`OHNE_PA` ("Anfahrt ohne/mit PA", drive out without/with BA; read by Mission/1 and Bieberfelde when crews are created).
- **Setup:** person callers, vehicle targets; change buttons in group `CGROUP_GETEQUIPMENT`; flags group 20.
- **Callbacks:** `ChangePA.CheckTarget`: vehicle has `ICH_HABE_PA`, is not a standpipe (`Stand`), 01_56_01 only without `Unsichtbar`. `PushActions`: decrements a per-vehicle global counter (`pa_<vehicle>`; `csa_`/`hs_` likewise), opens door G1…G5/AS, moves to `POS_Gx`, `PERSON_ANI` 1, wait, `DummyChange` childID 1 (AGT, fire resistance 250), 2 (CSA), 4 (HOT), 5 (SAW), 6 (FWM, resistance 150). Empty pool → "Florian Bieberfelde <veh>: Keine PA-Geräte mehr…" (no BA sets left). `ChangeHupf` returns the set (full → "vehicle already has the maximum number of BA sets"). `PCmd_AGT` ("Atemschutzgeräteträger ausrüsten", equip BA wearers): a hidden helper `pa_helper` turns two FWM passengers into AGT after 12–41 s; ticker "Angriffstrupp rüstet sich mit Atemschutz aus" (attack team dons BA). `RESETAGT` refills the counters.
- **Engine functions:** Movement: `GetTargetPoint*`, `PushActionDeleteOwner*`, `PushActionExecuteCommand*`, `PushActionMove*`, `PushActionTurnTo*`, `PushActionWait*`; Vehicles: `IsInDLKBasket*`, `GetNumPassengers*`, `GetPassengers*`, `PlayAnimOpenDoor*`; Persons/medical: `IsContaminated`, `RemoveObjectInRightHand*`; Fire: `SetResistance*`; Equipment: `IsEquipped`, `RemoveEquipment*`; Objects/state: `Hide*`, `Game::CreateObject*`, `AssignCommand`, `ChangePrototype*`, `GetChildPosition*`, `GetPrototypeFileName*`, `GetPrototypeName*`, `HasCommand`, `IsChildEnabled*`, `IsFlagSet`, `RemoveCommand`, `SetAnimation*`, `SetCommandable*`; UI: `Game::ShowHelpTextWindow*`, `Mission::PlayHint*`, `ScriptInterface::ShowMessageTickerTextForAll*`; Game/freeplay: `Game::GetGameString*`, `Game::IsMultiplayer*`; Math/strings: `Math::rand`.
- **Reads:** person prototypes `mod:Prototypes/Persons/__ Bieberfelde/{BF,FF,FFR,BK}*.e4p`; game strings `RESISTANCE_*`.
- **OpenEmery:** run unchanged; needs `ChangePrototype` (keeping position, name, health — **likely**), `SetResistance`, door animations.
- **Notes:** `ChangeHupf` always increments the BA counter, even when a CSA/heat suit is taken off, so CSA/HS pools never refill except via `RESETAGT` (**confirmed** bug). `RESETAGT` resets wrong variables for some vehicles (copy-paste). `DummyChange` leaves the target file uninitialised when no case matches. The local copy already has the `ChangePA` fix (engine.md).

### `Game/Command/VCmdHospital.script`
Objects: `VCmdHospital`, `VCmdHospital1`, `hide_childs`, `ZZ_KHManager`, `Close_NA`, `Show_Bet`, `To_KH_0`…`To_KH_4`, `Intensiv`, `NEF_wait`, `DummyAtHospital`, `checkvo`, `DummyGoHome` (CommandScript); globals: bed table (max normal/intensive: Waldkrankenhaus 18/5, Klinik am Ring 22/7, Medikus-Klinikum 30/10; start 6/2, 10/2, 12/4), ER-open flags `okh0..2`, `advanced`. Header: Hoppah "To hospital" v1.3, heavily extended.
- **What:** "Fahrzeug zum Krankenhaus fahren" (drive the vehicle to hospital) with a loaded patient, including escort rules, hospital choice, bed accounting, vehicle replacement and disinfection. Flow (**confirmed**):
  1. `VCmdHospital` (button): needs map VO `KH_Back`, a transported patient, `ALARM_DUMMY`, vehicle not at `KH_Back`. Counts the crew of the vehicle's name aboard; incomplete → "<veh>: Es müssen beide Notfallsanitäter im RTW sitzen" (both paramedics must be aboard). Chosen hospital's ER closed → "Die Notaufnahme des Zielkrankenhauses ist geschlossen". Else `VCmdHospital1` NEWLIST.
  2. `VCmdHospital1`: special lights off, doors G_1/G_2 closed, blue lights off. Patient life < 850 → "patient must be stabilised in the vehicle first". Flag `Intensiv` if patient UserData < 120 or burn < 300. Escorts: patient needing a doctor (UserData < 400 or shot) needs an NA aboard; a gangster patient needs police aboard; obese (`Adipositas`) needs vehicle 14_86_01, baby (`Baby_NAW`) needs 11_83_01. Missing escort → show a sign child on the vehicle (`na`, `pol`, `napol`, `adi`, `Baby`) and stop. Helicopter (`01_84_`) → "transports by air to trauma room"; ground → "Mit Signal Schockraum!" (with siren to trauma room).
  3. Hospital: own (`To_KH_0`; VOs `KH_Back`, `Krankenhaus`, `POL_KH`) or, when `advanced` and not `To_KH_0`, or for patient transport (`Patient_KT`), a random external `KHA_1..4`.
  4. Escorts: the NA's NEF gets FMS 7 and follows (own hospital: its RA walk to it and run `"entercar"` childID 10; external: childID 20, the NEF gets a `To_KH_n` flag). Police escort re-boards, `await_bording_personal`, FMS 6, drives to `POL_KH`.
  5. Vehicle: `hide_childs`, warning lights, FMS 7, move (siren via `VcmdSiren`), helicopters via `VCmdParking`; on arrival FMS 8, `DummyAtHospital` 0 (own) / 11 (external).
  6. `DummyAtHospital` childIDs: 0 own hospital: no bed → switch to `To_KH_1` and rerun step 2, else take a bed and hand over (`atKH`): an event patient finishes his event (`Game::SetEventFinished(atoi(name))`); foreign NA/police go home (`NEF_wait`, 4/5/7); the old vehicle is replaced by a **new vehicle of the same prototype and name with a fresh crew** (`*_single` prototypes, equipment commands trimmed, standard command set and station flag `RD01..RD04`); then 1: `oelspureinsatzAbschliessen` (undefined — **likely** no-op), old vehicle deleted, wait 30–60 s, `checkvo`. 8: external bed accounting with travel delays (+120/+240/+500 s; full → next hospital), vehicle hidden, then 9/10 back on the map. 11: `atKH(true)`.
  7. `checkvo`: polls every 3 s until VO `KH_Back2` is free, shows the vehicle, civil speed; 20 % "vehicle temporarily not ready due to disinfection" (UserData 6, not selectable); `DummyGoHome` → `VCmdParking`; with event frequency > 0 may start `Zufallseinsatz` (random incident) or, 10 %, `KT_Start` (patient transport).
- **Who:** `VCmdHospital` 25 ambulance/NEF/KTW protos; `To_KH_0` 21 (cycles 0→1→2→3→0, skipping closed ERs; labels "Transport ins Waldkrankenhaus / in die Klinik am Ring / ins Medikus-Klinikum …"); control centre `11_00_00` gets `To_KH_0`, `Show_Bet` ("Freie Betten", free beds) and `Close_NA` ("Notaufnahmen schließen", close ERs) via `Command_childs.xml`; `ZZ_KHManager` started by Bieberfelde.
- **Trigger:** button (self-execute); follow-ups; timers (`ZZ_KHManager` every 180 s refills random beds up to max; `NEF_wait` 5 s; `checkvo` 3 s).
- **Setup:** `VCmdHospital` group 33 leader, self-execute, priority 98 (115 when critical); icon `tohospital`; flags group 20.
- **Callbacks:** as in the steps. `To_KH_n` on the control centre shows "Betten <hospital> Intensiv: i, Normal: n" or, in `Close_NA` mode, toggles the ER (hints `BHint_12x_o/_c`).
- **Engine functions:** Movement: `SetPosition*`, `GetRotation*`, `IsMoving*`, `SetRotation*`, `Game::ExecuteCommand*`, `Game::FindFreePosition*`, `PushActionDeleteOwner*`, `PushActionExecuteCommand*`, `PushActionMove*`, `PushActionShowHide*`, `PushActionWait*`, `SetSpeed*`; Vehicles: `EnableBlueLights*`, `EnableHeadLights*`, `EnableSpecialLights*`, `IsBlueLightEnabled*`, `IsSpecialLightEnabled*`, `PushActionLeaveCar*`, `AddPassenger*`, `GetNumTransported*`, `GetPassengers*`, `GetTransports*`, `GetVehicleType*`, `PlayAnimCloseDoor*`; Persons/medical: `GetInjuryReason`, `GetLife`, `GetRole`, `IsCarryingPerson`, `IsInjured`, `IsParamedicTeam`; Objects/state: `Show*`, `GetUserData*`, `SetUserData*`, `HasNamePrefix`, `Hide*`, `Game::CreatePerson*`, `Game::CreateVehicle*`, `Game::GetActors`, `Game::IsSquadInVirtualObject*`, `AssignCommand`, `EnableCommand`, `GetPrototypeFileName*`, `GetPrototypeName*`, `HasCommand`, `IsChildEnabled*`, `IsCollidingWithVirtualObject*`, `RemoveCommand`, `SetChildEnabled*`, `SetCommandable*`; UI: `Game::ShowHelpTextWindow*`, `SetSelectable*`, `Mission::PlayHint*`, `ScriptInterface::ShowMessageTickerTextForAll*`, `ScriptInterface::ShowMessageTickerTextForSinglePlayer*`; Game/freeplay: `Game::GetGameString*`, `Game::GetGlobalEventFrequencyFactor*`, `Game::IsMultiplayer*`, `Game::SetEventFinished*`, `GetPlayerMP*`, `SetPlayerMP*`, `System::Log`; Math/strings: `Math::atof`, `Math::atoi`, `Math::rand`.
- **Reads:** `mod:Prototypes/Persons/__ Bieberfelde/*_single.e4p`, `RDNm`/`RDNw`; game strings for speeds; map VOs `KH_Back`, `KH_Back2`, `Krankenhaus`, `POL_KH`, `KHA_1..4`.
- **OpenEmery:** run unchanged; needs vehicle creation/replacement, VO queries, show/hide, `SetEventFinished`, name-based lookups (`VehicleList(name)`, `PersonList(name)`).
- **Notes:** depends on `entercar` 10/20, `FMS`, `VCmdParking`, `VCmdSiren`, `Zufallseinsatz`, `KT_Start` (Bieberfelde). Bugs: illegal `break`, `for (int i; …)` with uninitialised index, `To_KH_2` shows the hint of hospital 1, `To_KH_4` empty, variables used outside their block (**confirmed**).

### `Game/Command/VCmdLichtmast.script`
Objects: `VCmdLiMa`, `RWLightOn02`, `TurnLM`, `RWLightOff`, `RWLightOff02` (CommandScript). Author tag "godra".
- **What:** "Lichtmast aufbauen" (raise light mast): disables `MoveTo`, flag `LMA`, vehicle anim `LM_UP`, per-vehicle doors, sound player 6; `RWLightOn02` creates `_VehicleParts_childs/<name>_Lichtmast.e4p` at child `LM`, hides the child, assigns `TurnLM`. `TurnLM` ("Lichtmast abbauen", aim cursor): click on the map → mast turns to the command position, lights on; click on self → lights off, turn back, `RWLightOff`/`RWLightOff02` delete the mast object, `LM_DOWN`, remove `LMA`, re-enable `MoveTo`/`VCmdLiMa`. **Confirmed.**
- **Who:** vehicles with child `LM`; assigned at run time (VCmdUpgrade, Bieberfelde init).
- **Trigger:** button; follow-ups; `TurnLM` uses `Game::GetCommandPos`.
- **Setup:** needs `ALARM_DUMMY`; self-execute.
- **Callbacks:** `CheckPossible` tests `ALARM_DUMMY`/`LMA`; `PushActions` chained with `PushActionExecuteCommand`.
- **Engine functions:** Movement: `GetTargetPoint*`, `SetPosition*`, `GetRotation*`, `PushActionDeleteOwner*`, `PushActionExecuteCommand*`, `PushActionTurnTo*`, `PushActionWait*`, `UpdatePlacement*`; Vehicles: `EnableSpecialLights*`, `IsSpecialLightEnabled*`, `PlayAnimOpenDoor*`; Objects/state: `GetUserData*`, `Game::CreateObject*`, `Game::GetCommandPos*`, `Game::GetGameObjects`, `AssignCommand`, `EnableCommand`, `GetChildPosition*`, `HasCommand`, `RemoveCommand`, `SetAnimation*`, `SetChildEnabled*`; UI: `IsSelected*`, `Select*`; Audio: `Audio::StopSample*`; Game/freeplay: `Game::IsMultiplayer*`, `GetPlayerMP*`, `SetPlayerMP*`.
- **Reads:** `mod:Prototypes/Objects/_VehicleParts_childs/<name>_Lichtmast.e4p`.
- **OpenEmery:** run unchanged.
- **Notes:** a `NEWLIST` push overwrites the queued 10 s wait, so the timing is shorter than written (**confirmed**).

### `Game/Command/VCmdLights.script`
Objects: `VCmdBlue` (CommandScript).
- **What:** "Blaulicht an/aus" (blue lights on/off). Off → civil speed (game string `civilspeed`), siren off (`VcmdSiren`) if `DummyHasSiren`. On (unless `VCmdAutoSirenOn`) → speed from game strings `<prototype>_speed` → key → value.
- **Who:** ab_mn_01; assigned at run time to all emergency vehicles (Bieberfelde init, VCmdHospital, licht_umschalten).
- **Trigger:** button; follow-up from move (RCtrl), VCmdHospital, entercar, rufe_NEF, emptycar.
- **Setup:** group 24 leader; needs `ALARM_DUMMY`.
- **Engine functions:** Movement: `Game::ExecuteCommand*`, `SetSpeed*`; Vehicles: `EnableBlueLights*`, `IsBlueLightEnabled*`; Objects/state: `GetPrototypeName*`, `HasCommand`; Game/freeplay: `Game::GetGameString*`; Math/strings: `Math::atof`.
- **OpenEmery:** run unchanged. `snprintf` size 255 into 10-byte buffers (overflow with long strings; the shipped strings are short).

### `Game/Command/VCmdMount.script`
Objects: `VCmdMount`, `Geraet_abbauen` (CommandScript).
- **What:** meant to call the crew back (pack up equipment, remove hoses, re-board via `"entercar"` childID 114).
- **Who:** nobody (0 protos, no XML entry, no script reference).
- **Engine functions:** Movement: `PushActionExecuteCommand*`, `PushActionWait*`; Vehicles: `PushActionBasketDown*`, `PushActionDeinstall*`, `IsInDLKBasket*`, `GetVehicleType*`, `IsInstalled*`, `IsUplifted*`; Persons/medical: `IsInjured`; Fire: `GetFirehoseID`; Objects/state: `GetUserData*`, `Game::GetCommandPos*`.
- **OpenEmery:** broken or dead — never assigned; variable used before its declaration, undefined `mount` command, and its `entercar` 114 path hits the `obj` bug there. Superseded by `GFAbbauen` (remove.script) and `VCmdParking`.

### `Game/Command/VCmdStart.script`
Objects: `esetzen`, `estart`, `estop`, `eboost`, `soundDebug`, `VCmdStartInit`, `DUMMYStartSpawn`, `feuerAnzuenden` (CommandScript). Credits "Paddy1995 & noBlubb 2014".
- **What:** start-up of the BFERF free-play map. `VCmdStartInit` ("Fahrzeuge initialisieren", initialise vehicles) on a station control desk spawns that station's fleet: `BFE_ALL` spawns the 13 desks 3 s apart and pauses incidents (`estop`); each desk spawns N vehicles (BF01 13, BF02 13, FF03 4, FF04 3, FF05 4, FF06 4, POL01 11, POL02 7, POL03 5, RD01 14, RD02 6, RD03 5, RD05 10) via `DUMMYStartSpawn`: prototype path from game string `<desk><i>`, created at VO `Fzspwn`, not commandable, after 2.5 s `VCmdInit` (Bieberfelde). `esetzen` stores the event frequency (called by missions); `estart`/`estop`/`eboost` (×22) set `Game::SetGlobalEventFrequencyFactor`. `soundDebug` stops sample IDs 0…49999. `feuerAnzuenden` ("Objekt anzünden") ignites the target (debug).
- **Who:** `VCmdStartInit` 14 desk protos (bfe_all, feuerwehr_bf01 …); `esetzen` from Mission/1, fp_freeplay, mp_freeplay, mp_challenge; `estart`/`estop` from scripts; `eboost`, `soundDebug`, `feuerAnzuenden` unreferenced.
- **Trigger:** button on desk objects; mission start; follow-ups.
- **Engine functions:** Movement: `SetPosition*`, `Game::ExecuteCommand*`, `PushActionDeleteOwner*`, `PushActionExecuteCommand*`, `PushActionWait*`; Fire: `Burn`, `IsBurning`, `GetNumFireChilds`; Objects/state: `Game::CreateVehicle*`, `Game::GetActors`, `GetPrototypeName*`, `RemoveCommand`, `SetCommandable*`; UI: `Game::ShowHelpTextWindow*`, `SetSelectable*`; Audio: `Audio::IsPlaying*`, `Audio::StopSample*`; Game/freeplay: `Game::GetGameString*`, `Game::GetGlobalEventFrequencyFactor*`, `Game::IsMultiplayer*`, `Game::SetGlobalEventFrequencyFactor*`, `GetPlayerMP*`, `SetPlayerMP*`.
- **Reads:** game strings (vehicle prototype paths per desk), map VO `Fzspwn`.
- **OpenEmery:** run unchanged; the 50 000 `StopSample` calls of `soundDebug` must be cheap.

### `Game/Command/VCmdStreife.script`
Objects: `VcmdPatrol`, `VcmdPatrol_Path1`…`4`, `DummyPatrol` (CommandScript).
- **What:** "Streifenpfad N benutzen" (use patrol path N). `VcmdPatrol` picks a path (`patrolpath01..04`): random within 4000 units or the nearest, measured with temporary invisible markers (`unsichtbar.e4p`); sets the object path, speed 6.4, random direction, flag `DummyPatrol`, civil speed, blue lights off, drives to the nearest point, FMS 9, `PushActionUsePath`. `DummyPatrol` (run by move/emptycar when the vehicle has a path) removes the path and restores `<proto>_speed`.
- **Who:** `Path1` stw_01_2, `Path2` mtw_01_2; the police-motorcycle script (KRAD) references all.
- **Trigger:** button; `DummyPatrol` follow-up.
- **Engine functions:** Movement: `SetPosition*`, `Game::ExecuteCommand*`, `DistanceXY*`, `GetObjectPath*`, `HasObjectPath*`, `IsCurrentAction*`, `PushActionDeleteOwner*`, `PushActionExecuteCommand*`, `PushActionMove*`, `PushActionUsePath*`, `PushActionWait*`, `RemoveObjectPath*`, `SetObjectPath*`, `SetSpeed*`, `GetNearestPoint*`; Vehicles: `EnableSpecialLights*`, `IsBlueLightEnabled*`, `GetFreePassengers*`, `IsPolice*`; Objects/state: `Show*`, `GetUserData*`, `SetUserData*`, `Game::CreateObject*`, `Game::GetGameObjects`, `AssignCommand`, `GetPrototypeName*`, `HasCommand`, `RemoveCommand`; UI: `ScriptInterface::ShowMessageTickerTextForSinglePlayer*`; Game/freeplay: `Game::GetGameString*`; Math/strings: `Math::atof`, `Math::rand`.
- **OpenEmery:** partly broken — the "nearest path" branch has a syntax error (a `for` header missing its keyword); whether CINT rejects the file (lazy body parsing, engine.md) or only that branch is **unknown**.

### `Game/Command/VCmdUpgrade.script`
Objects: `VCmdUpgrade` (CommandScript).
- **What:** "Fahrzeug-Downgrade": swaps a vehicle for its variant (STW_01_1→_2, MTW_01_1→_2, RTW_BFE_FW_182_1→_2) when not on duty, for `<proto>_Kosten` from game strings; no money → `BHint_86`. Copies the pose, assigns the standard command set, `VCmdLiMa` if child `LM`; message "Fahrzeug Downgrade erfolgt - N Euro … abgezogen" (done, N euro deducted).
- **Who:** rtw_bfe_fw_182_1; 02_83_01, PP_10_21, PP_10_71 via `Command_childs.xml`.
- **Engine functions:** Movement: `SetPosition*`, `GetRotation*`, `SetRotation*`, `GetSpeed*`, `PushActionDeleteOwner*`, `PushActionExecuteCommand*`, `PushActionWait*`, `SetSpeed*`; Vehicles: `EnableBlinker*`, `EnableHeadLights*`, `EnableSpecialLights*`, `EnableTrafficLight*`, `IsBlueLightEnabled*`, `GetVehicleType*`; Objects/state: `Game::CreateVehicle*`, `AssignCommand`, `GetPrototypeFileName*`, `GetPrototypeName*`, `HasChild*`, `HasCommand`, `IsChildEnabled*`, `RemoveCommand`, `SetChildEnabled*`; UI: `IsSelected*`, `Select*`, `Mission::PlayHint*`, `ScriptInterface::ShowMessageTickerTextForAll*`; Game/freeplay: `Game::GetGameString*`, `Game::IsMultiplayer*`, `GetPlayerMP*`, `SetPlayerMP*`; Mission: `Mission::GetMoneyLeft*`, `Mission::SetMoney*`; Math/strings: `Math::atoi`.
- **OpenEmery:** run unchanged. Illegal `break` after the hint.

### `Game/Command/Verkehrskontrolle.script`
Objects: `Radarfalle_Aufstellen`, `Radarfalle_Abbauen`, `Radarfalle_Messung`, `Rauswinken`, `Bussgeld`, `parken`, `erwischt` (CommandScript). From the "Florian Hamburg" mod (Eins Eins Zwo Modifications 2008/09).
- **What:** "Kontrollstelle aufbauen" (set up a speed-trap checkpoint). Child 0: van drives to VO `BlitzFzg` (needs ≥ 4 crew, else `BHint_92`), siren off, FMS 9. Child 1: driving commands removed, 4 officers to VOs `P1_1…P4_1` (one gets a case, one a redirect sign, one the `Bussgeld` (fine) command), swap in `Radarfalle_Abbauen` ("Kontrollstelle abbauen"). Child 2: shows object `Speedtrap` and gives it `Radarfalle_Messung`. Measurement: while the squad stands at `P1_1`, a civil car/bus in trigger `Messung` gets a random speed 50–150 km/h, sounds `Laserbeep`/`blitzer`, speed hint; speeders get UserData 1000+fine (30…800 €) and `Rauswinken` (wave out: 1–2 `dealer01` drivers, path `Kontrollweg`), others −1 (`BHint_90`). `Bussgeld`: fine hints `BHint_94..113`, money added, ~10 % of drivers become armed gangsters; serious cases park via path `Abstellweg` + `parken`, others resume their old path. `erwischt` = caught flag.
- **Who:** `Radarfalle_Aufstellen` mtw_02_1; `Radarfalle_Messung` on the `radarfalle` proto; rest at run time.
- **Trigger:** button, follow-ups, polling via the radar object's action loop.
- **Engine functions:** Movement: `Game::FindFreePosition*`, `ClearActions*`, `GetObjectPath*`, `GetSpeed*`, `PushActionExecuteCommand*`, `PushActionMove*`, `PushActionShowHide*`, `PushActionTurnTo*`, `PushActionUsePath*`, `PushActionWait*`, `SetObjectPath*`, `SetSpeed*`, `GetNearestPointIndex*`, `GetPathSpeed*`, `GetPoint*`, `GetPath*`; Vehicles: `EnableBlinker*`, `EnableBlueLights*`, `EnableBrakeLights*`, `EnableHeadLights*`, `EnableSpecialLights*`, `PushActionLeaveCar*`, `AddPassenger*`, `GetNumPassengers*`, `GetNumTransported*`, `GetPassengers*`, `GetVehicleType*`, `SetMaxPassengers*`, `SetParking*`; Persons/medical: `GetRole`, `SetRole`; Police: `SetBehaviour*`; Equipment: `GetEquipment`, `PushActionGetEquipment`, `PushActionRemoveEquipment`, `SetEquipment`; Objects/state: `GetUserData*`, `SetUserData*`, `Game::CollectObstaclesOnVirtualObject*`, `Game::CreatePerson*`, `Game::GetActors`, `AssignCommand`, `GetPrototypeFileName*`, `HasCommand`, `IsCollidingWithTrigger*`, `PushActionSwitchAnim*`, `RemoveCommand`, `SetAnimation*`, `SetChildEnabled*`; UI: `Mission::PlayHint*`; Audio: `Audio::PlaySample*`; Game/freeplay: `Game::GetGameString*`, `Game::IsMultiplayer*`, `GetPlayerMP*`, `SetPlayerMP*`; Mission: `Mission::GetMoneyLeft*`, `Mission::SetMoney*`; Math/strings: `Math::atof`.
- **Reads:** the VOs/paths/triggers above; sounds `Laserbeep`, `blitzer`; person prototype `dealer01`.
- **OpenEmery:** run unchanged (returns early if the map lacks the VOs).
- **Notes:** bugs: `waf == (7||10)` compares with 1; fine amount uninitialised in one case; `kontrolle == 15` unreachable; `parken` child 1 uses an undeclared vehicle (**confirmed**).

### `Game/Command/wachampel.script`
Objects: `wachampel` (CommandScript).
- **What:** "Wachampel aktivieren" (switch on the station exit traffic light when vehicles turn out). Child 0: by vehicle name prefix `01_`/`02_` (or `ZugalarmW1/2`) lights `wachampel_01/02` and makes the exit VOs `wachampel_0N_vo` impassable (`SetVirtualObjectTerrain("Barricade")`); `03_`/`04_` light `ff3_licht`/`ff4_licht`. Each light waits 60 s (FF: game string `FF1_ATIME`/`FF2_ATIME` + 20/15 s), then child 1 switches it off and restores "Freely accessible".
- **Who:** run with `Game::ExecuteCommand` (no target) by 8 alarm commands in Bieberfelde.
- **Engine functions:** Movement: `PushActionExecuteCommand*`, `PushActionWait*`; Vehicles: `EnableSpecialLights*`; Objects/state: `SetVirtualObjectTerrain*`, `HasNamePrefix`, `Game::GetActors`, `Game::GetGameObjects`; Game/freeplay: `Game::GetGameString*`; Math/strings: `Math::atoi`.
- **OpenEmery:** run unchanged; needs `SetVirtualObjectTerrain` (civil traffic must honour the barricade — sim road graph).

### `Game/Command/WarningLights.script`
Objects: `VcmdWarningLightsOn`, `DummyHasWarningLights` (CommandScript). Hoppah v1.1.
- **What:** "Warnblinker an/aus" (hazard lights toggle): `EnableBlinker(BLT_BOTH/NONE)` + flag `DummyHasWarningLights`; LA-mod tiller-truck leftover code.
- **Who:** assigned at run time (callers spell it `VCmdWarningLightsOn`); follow-up from move, VCmdHospital, entercar.
- **Setup:** group 25; needs `ALARM_DUMMY`.
- **Engine functions:** Vehicles: `EnableBlinker*`; Objects/state: `GetUserData*`, `AssignCommand`, `GetPrototypeFileName*`, `HasCommand`, `RemoveCommand`; Game/freeplay: `System::Log`.
- **OpenEmery:** run unchanged (needs case-insensitive command lookup).

### `Game/Command/Wasserlogik.script` — the active water-supply system
Objects: `ZZ_Schnitt` (dispatcher), `ZZ_Update`, `Test_run`, `Pumpe_starten`, `Pumpenstand`, flags `ZZ_totalfull`, `ZZ_empty`, `ZZ_pumpon`, `ZZ_W20/40/60/80` (CommandScript); classes `Fahrzeug`, `FahrzeugList`, `Con`, `ConList`, `Verwaltung` (manager).
- **What:** limited water for fire engines (**confirmed**). Constants: outflow per second hose 8 l, supply line 80, DLK cannon 50, TLF roof monitor 75; hydrant inflow 85 l/s; max 2 supply lines and 4 connections per vehicle; tank size per vehicle name (21 entries, e.g. 01_24_01 5000 l, 08_29_01 8000, `AB_WASSER` 15000, `Falt` 5000, `TS` 100, 01_46_01 2000). A registered **tank vehicle** (`Fahrzeug`) gets the button `Pumpenstand` ("Wasserstand im Tank", tank level) and an invisible helper `Pumpi_<id>` running `ZZ_Update` every 1 s. A **connection node** (`Con`: distributor, standpipe) gets `Con_<id>` and mirrors `ZZ_empty`/`ZZ_pumpon` of its upstream vehicle.
- **Per second (`Verwaltung::checkwater`):** pump on if a person with `ZZ_pumpon` whose UserData = vehicle ID is in anim `useextinguis` (the machinist from `PcmdPumpSwitch`), else off. Outflow = DLK cannon + TLF monitor + every person extinguishing/cooling with a hose from this vehicle + supply lines feeding other `Pumpenstand` vehicles + Con user data. Inflow = supply lines from hydrants/other vehicles (only with the pump on, or for a DLK). Level clamped; flags `ZZ_totalfull`, `ZZ_empty`, `ZZ_W20..80` set; on change `aktivateext`/`deaktivateext` enable/disable `Extinguish`/`Cool`/auto-target on the hose persons and the monitor.
- **`ZZ_Schnitt` childIDs:** 1 init (also on first call; creates `WV_Admin`), 2 add vehicle (Bieberfelde at vehicle init), 20 add with empty tank (portable pump), 3 add connection Caller→Target (DLK gets `ZZ_empty`), 100 remove vehicle, 101 remove connection, 200 update, 201 ticker "Wasserstand: N lit." (water level N litres; the `Pumpenstand` button runs this). Callers: attachfirehose, removefirehose, Equipment, EnterHouse (101), EnterBasket (3), Tragkraftspritze (20/100).
- **Who:** all objects 0 protos; reached only via the calls above. `Test_run` (debug, vehicles `FZG_1..5`) and `Pumpe_starten` are unreferenced.
- **Trigger:** follow-ups and 1 s loops on helper objects (`PushActionWait` + `PushActionExecuteCommand` on itself); `ZZ_Update` deletes itself and the entry when its vehicle is gone.
- **Callbacks:** all logic in `PushActions`; the `Pumpenstand` icon is chosen from the level flags (`water0…water100`).
- **Engine functions:** Movement: `ClearActions*`, `GetObjectsInRange*`, `IsCurrentAction*`, `PushActionDeleteOwner*`, `PushActionExecuteCommand*`, `PushActionMove*`, `PushActionWait*`; Vehicles: `GetEnergy`, `IsInDLKBasket*`, `GetMaxEnergy`, `GetVehicleType*`, `IsBasketEmpty*`, `IsInstalled*`, `IsUplifted*`; Fire: `GetFirehoseID`, `EnableAutoTarget*`, `IsCannonInUse*`; Objects/state: `GetUserData*`, `SetUserData*`, `Game::CreateObject*`, `Game::GetActor*`, `AssignCommand`, `EnableCommand`, `HasCommand`, `IsCurrentAnimation*`, `IsFlagSet`, `PushActionSwitchAnim*`, `RemoveCommand`; UI: `ScriptInterface::ShowMessageTickerTextForSinglePlayer*`; Game/freeplay: `System::Log`.
- **OpenEmery:** run unchanged — the heaviest per-second script of the mod (one helper per vehicle and node, scanning person lists); watch its cost. A native water model is a candidate for `OEFire` later.
- **Notes:** relies on case-insensitive `HasCommand("pumpenstand")`, on non-static `Verwaltung::` calls and on namespace-scope statements to fill its tables (**confirmed**).

### `Game/Command/WaterSupplyFreeplay.script`
Objects: `DummyCheckWaterSupply`, `DummyUpdateWaterLevel`, `VcmdWaterSupply`, `SettingWater`, flags `DummyEmptyTank`, `DummyWater20..100Perc`, `DummyInUse`, `DummyPumpEnabled` … (CommandScript). Hoppah "Limited Water Supply" v1.1.
- **What:** an older, independent water system: a scanner object `water_supply_main` every 2 s gives GTF/TLF/LPF/DLK vehicles `VcmdWaterSupply` and a hidden `WaterTankDummy` looping `DummyUpdateWaterLevel` every 1 s, **carrying the water level in childID** (−1 = became empty); counts hoses (recursing through distributors), cannons, supply lines (80/85 l/s). Messages "Wasserstand %s: %d lit. (%d%%)", "Der Tank ist leer!" (tank empty). `SettingWater` ("Wasserlogik umschalten") toggles `advanced` in five scripts via childID 99.
- **Who:** nobody: the `DummyCheckWaterSupply` start calls are commented out in Mission/1, fp_freeplay, mp_freeplay, mp_challenge; `SettingWater` is unassigned.
- **Engine functions:** Movement: `Game::ExecuteCommand*`, `ClearActions*`, `GetObjectsInRange*`, `IsCurrentAction*`, `PushActionDeleteOwner*`, `PushActionExecuteCommand*`, `PushActionWait*`; Vehicles: `GetEnteredCarID*`, `GetVehicleType*`, `IsBasketEmpty*`, `IsDestroyed`, `IsInstalled*`, `IsSmoking`, `IsUplifted*`; Fire: `GetFirehoseID`, `GetHydrant`, `CanUseDLKCannon`, `EnableAutoTarget*`, `GetNumUsedConnectors`, `IsCannonInUse*`; Equipment: `GetEquipment`; Objects/state: `GetUserData*`, `SetUserData*`, `Hide*`, `IsHidden*`, `Game::CreateObject*`, `Game::GetActor*`, `Game::GetGameObjects`, `AssignCommand`, `EnableCommand`, `GetPrototypeFileName*`, `GetPrototypeName*`, `HasCommand`, `IsCommandEnabled`, `IsCurrentAnimation*`, `IsFlagSet`, `PushActionSwitchAnim*`, `RemoveCommand`; UI: `Game::ShowHelpTextWindow*`, `Mission::PlayHint*`, `ScriptInterface::ShowMessageTickerTextForSinglePlayer*`; Game/freeplay: `Game::IsMultiplayer*`, `System::Error`, `System::Log`.
- **OpenEmery:** dead — superseded by Wasserlogik; must still parse. `TankEmpty` is one member shared by all vehicles (bug).

### `Game/Command/Waterswitch.script`
Objects: `VcmdCannonSwitch`, `VcmdPumpSwitch`, `PcmdPumpSwitch`, `DummyPumpEnabled`, `DummyLimitedWater` (CommandScript). Hoppah, from the NYC mod.
- **What:** `PcmdPumpSwitch` ("Pumpe starten", start pump) is the live one: the machinist walks to the vehicle's `wasservers` child (child 0); child 1: he and the vehicle get `ZZ_pumpon`, his UserData = vehicle ID, he plays `useextinguis` held by `PushActionNOP`; door G_R opens, sound `pumpe_start.wav`. Wasserlogik treats the pump as running while he stays in that animation; any new order stops it. `VcmdCannonSwitch` (spawns an `engine01_cannon.e4p` operator; LA/NY leftover) and `VcmdPumpSwitch` (vehicle variant for WaterSupplyFreeplay) are unused.
- **Who:** `PcmdPumpSwitch` 10 machinist protos (bfa, bfc, bfm, bka, bkm, ffa, ffc, ffm, ffra, ffrm); second person of `Schnellangriff`.
- **Setup:** `PcmdPumpSwitch` group 32 leader; target GTF or DLK with child `wasservers` and energy > 10 %; priority 199, raised to 2000 when the vehicle is set up (installed, supply line, monitor, occupied DLK basket).
- **Engine functions:** Movement: `SetPosition*`, `GetRotation*`, `SetRotation*`, `Game::FindFreePosition*`, `ClearActions*`, `GetObjectsInRange*`, `PushActionDeleteOwner*`, `PushActionExecuteCommand*`, `PushActionMove*`, `PushActionNOP*`, `PushActionTurnTo*`, `PushActionWait*`, `SetPlacement*`, `UpdatePlacement*`; Vehicles: `GetEnergy`, `PushActionLeaveCar*`, `PushActionRotateTarget*`, `GetEnteredCarID*`, `IsInDLKBasket*`, `AddPassenger*`, `GetFreePassengers*`, `GetMaxEnergy`, `GetNumPassengers*`, `GetPassengers*`, `GetVehicleType*`, `IsBasketEmpty*`, `IsDestroyed`, `IsInstalled*`, `IsSmoking`, `PlayAnimOpenDoor*`, `RemovePassenger*`; Persons/medical: `GetEnteredHouseID*`, `IsCarryingPerson`, `IsContaminated`, `IsDead`, `IsInjured`, `IsLinkedWithPerson*`; Fire: `EnableAutoTarget*`; Equipment: `IsEquipped`, `SetEquipment`; Objects/state: `GetUserData*`, `SetUserData*`, `Game::CreateVehicle*`, `Game::GetGameObjectsWithPrefix`, `AssignCommand`, `EnableCommand`, `GetChildPosition*`, `HasChild*`, `HasCommand`, `IsCommandEnabled`, `IsCurrentAnimation*`, `IsPulling*`, `PushActionSwitchAnim*`, `RemoveCommand`, `SetAnimation*`, `SetChildEnabled*`, `SetCommandable*`; UI: `SetSelectable*`; Audio: `Audio::PlaySample3D*`; Game/freeplay: `GetPlayerMP*`, `SetPlayerMP*`.
- **OpenEmery:** `PcmdPumpSwitch` run unchanged; the other two dead. It also tests the undefined flag `DummyWaterSupplyOn`.

### `Game/Command/Werkstatt.script`
Objects: `Werkstatt`, `Freigeben`, `heilemachen`, flags `platz1..3` (CommandScript).
- **What:** "Ab in die Werkstatt" (off to the workshop): claims a free bay flag `platz1..3` on the `werkstatt` object, drives via VO `platzN_w` to `platzN`, FMS 6, `heilemachen` sets energy to full, wait 30 s, `Freigeben` releases the bay, commandable, `VCmdParking`. Messages "Die Werkstatt ist voll belegt!" (workshop full), missing-VO messages.
- **Who:** 57 vehicle protos. **Trigger:** button, only while left Ctrl (and not right Ctrl) is held.
- **Setup:** group ID from a string literal `"92"` assigned to an `int` (value **unknown**).
- **Engine functions:** Movement: `PushActionExecuteCommand*`, `PushActionMove*`, `PushActionTurnTo*`, `PushActionWait*`, `SetSpeed*`; Vehicles: `SetEnergy`, `EnableBlinker*`, `EnableBlueLights*`, `PushActionDeinstall*`, `GetFreePassengers*`, `GetMaxEnergy`, `GetPassengers*`, `GetVehicleType*`, `IsDestroyed`; Objects/state: `Game::GetActors`, `Game::GetGameObjects`, `AssignCommand`, `HasCommand`, `RemoveCommand`; UI: `Input::LCtrlPressed*`, `Input::RCtrlPressed*`, `Mission::PlayHint*`, `ScriptInterface::ShowMessageTickerTextForAll*`; Game/freeplay: `Game::IsMultiplayer*`.
- **OpenEmery:** run unchanged if the pointer-as-group-ID is accepted.

### `Game/Command/zoom.script`
Objects: `zoom` (CommandScript). "Erweiterter Zoom-Script by 112Tim".
- **What:** "Erweiterter Zoom aus/an" (extended zoom toggle): switches camera limits between height 300–8000 / pitch 25–85° and 1400–3500 / 47–74°; hint "Erweiterter Zoom an/aus".
- **Who:** nobody found (0 protos, no `Command_childs.xml` entry, no script reference).
- **Setup:** activation by left click, priority −600.
- **Engine functions:** UI: `Mission::PlayHint*`; Camera: `Camera::GetMinCamZ*`, `Camera::SetMaxCamPitch*`, `Camera::SetMaxCamZ*`, `Camera::SetMinCamPitch*`, `Camera::SetMinCamZ*`.
- **OpenEmery:** not needed — likely unused; OpenEmery's own camera settings replace it. `CheckTarget` falls off the end when the target is not self.


## Bieberfelde.script

`Game/Command/Bieberfelde.script`: 11,810 lines, 152 objects and one helper class.

The groups below cover every object.

### Group A: helper class `Xmlutil` and globals

- **Objects:** class `Xmlutil` (static-style helpers called as `Xmlutil::f()`, a CINT dialect
  feature).
- **Globals:**
  - `EinsatzID` (current script event, -1 = none), `EinsatzInit`, `bereit`;
  - `WACHE_1/2_SPRINGER`, `WACHE_1/2_ALARMSTUFE`, `wlfeinsatz`, `wlf2einsatz`;
  - `AlarmString`, `FireResistance`, `Punkte`, `DummyObj`, `dlk1`, `perzahl`;
  - `GANGSTER[9]` (prototype paths).
- **What:**
  - `init(v, name)` applies the `Command_childs.xml` lists to a vehicle: assign commands,
    remove commands, enable and hide children.
  - `Alarmext(v, pos, wait, sound)` is the off-map turnout:
    1. Lights and FMS 3.
    2. Wait `wait` s.
    3. Show the vehicle, siren on.
    4. Create an `alarmSound_<n>` object that runs `AlarmSoundFirst`.
    5. `FindFreePosition`, then move.
    6. Assign `ALARM_DUMMY`, `COMMANDOSPERRE 1`.
  - `MoveTo(v, obj)`: siren and speed 11 above 1200 units unless right Ctrl is held, otherwise
    speed 4.
  - `CreateSquad(i, name)`: person from `Squad<i>`.
  - `DreheUm`: rotate by Euler angles.
  - `GetIntegerArgfor`, `GetRandomCar/Per`: unused.
- **Engine functions:**
  - Game/freeplay: GetGameString\*, FindFreePosition\*, CreateObject\*, CreatePerson\*.
  - Vehicles: EnableBlinker\*, EnableHeadLights\*, EnableBlueLights\*, SetSpeed\*.
  - Movement: PushActionWait\*, PushActionShowHide\*, PushActionMove\*, PushActionExecuteCommand\*.
  - Objects/state: AssignCommand, HasCommand.
  - UI: Input::RCtrlPressed\*.
  - Math/strings: Math::EulerToMatrix\*, MultiplyMatrices\*, RotateVector\*.
- **Notes:** `attachfirehose_Tragkraftspritze.script` declares its own class `Xmlutil` with a
  different `init`. Each file has its own namespace, so the two do not clash (**likely**).

### Group B: vehicle set-up, `VCmdInit`

- **Objects:** `VCmdInit`.
- **Trigger:** `ExecuteCommand` from `DUMMYStartSpawn` and `VCmdDebug` right after a vehicle is
  created. It is listed on 105 vehicle prototypes.
- **Setup:** hidden (CheckPossible false).
- **What (representative step by step):**
  1. Create a fresh copy of the caller's prototype, named after the prototype; delete the caller.
  2. Find the parking actor with that name (`01_84_01` uses `CH31`, `01_84_02` uses `SAR71`).
  3. Remove `GoHome`/`VCmdInit`. Assign `DUMMY_INIT`, `VCmdDebug`, `VCmdWarningLightsOn`,
     `VCmdBlue`, `FahrzeugPosition`, `VCmdAlarm`, `VCmdEinsteigen`, `VCmdParking`, and
     `DummyHasPylone5` if the vehicle has `DummyHasPylonen`. Then `Xmlutil::init`.
  4. A long per-name table sets the heading and `SetMaxPassengers*/SetMaxTransports*`, and hides
     the off-map units (`05_*`, `06_*`, `13_8x`, `14_86`, `15_81`, `16_82`, `17_*`, `55_*`,
     `51_*`, `79_*`, `07_*`, `08_*`, `PP_30/40/50/60/70/90`, `KR_01_01`).
  5. Special cases:
     - `03_*` vehicles go to helper objects `P_<name>`.
     - `01_11_01` creates the `AlarmSound` gong object.
     - GTF vehicles create `w_<name>`.
     - `11_00_00` / `13_00_00` run `ZZ_KHManager 98`.
     - `51_83_01` runs `estart`.
     - Leitstelle vehicles lose the movement commands.
     - `01_45_01`, `01_46_03` and `02_74_01` become unselectable.
  6. Lights off, `SetPosition*` at the station, turn.
  7. Queue `ActionEmptyPF`, `DUMMYSetCommandableTrue`, `FMS 2`, `ZZ_Schnitt 2`; speed from
     `civilspeed`.
- **Engine functions:**
  - Vehicles: CreateVehicle\*, SetMaxPassengers\*, SetMaxTransports\*, GetVehicleType\*,
    EnableBlueLights\*, EnableHeadLights\*, EnableBlinker\*, EnableSpecialLights\*,
    EnableTrafficLight\*, SetSpeed\*.
  - Objects/state: AssignCommand, RemoveCommand, HasCommand, SetChildEnabled\*,
    IsChildEnabled\*, HasChild\*, SetSelectable\*, SetPosition\*, SetRotation\*, Hide\*,
    SetUserData\*, GetPrototypeName\*, GetPrototypeFileName\*, Get/SetPlayerMP\*.
  - Movement: PushActionTurnTo\*, PushActionWait\*, PushActionDeleteOwner\*,
    PushActionExecuteCommand\*.
  - Game/freeplay: GetActor\*, GetActors, GetGameObjects, GetGameString\*, ExecuteCommand\*,
    CreateObject\*, IsMultiplayer\*.
- **OpenEmery:** runs unchanged once prototypes, named actors and commands work. It is the
  backbone of the mod.

### Group C: station turnout, `VCmdAlarm` and its helpers

- **Objects:** `VCmdAlarm`, `Create_Person`, `COMMANDOSPERRE`, `LIGHTS`, `FMS`, `SOUND_PLAYER`,
  `OpenGate`, `CloseGate`, `OpenGateH`, `CloseGateH`, `AlarmSoundFirst`, `PlayAlarmSound`,
  `SirDummy`.
- **Who:** every station vehicle (assigned by `VCmdInit`).
- **Trigger:**
  - `VCmdAlarm` is a player button: group 26, priority 201, target = self or floor/street.
    It is also run by the Zug buttons through `ExecuteCommand("VcmdAlarm")`.
  - The helpers are run only through `PushActionExecuteCommand` with a childID.
- **CheckPossible** blocks `VCmdAlarm` when:
  - `ALARM_DUMMY` is set (the vehicle is already in service);
  - the vehicle is decontaminating;
  - an installed vehicle is busy;
  - a roll-off (WLF) vehicle has no spare crew;
  - `PP_80_61` is outside the trigger `bhf_vorplatz`.
- **What (`VCmdAlarm` step by step):**
  1. `COMMANDOSPERRE 0` (not commandable); `FMS 10`; open the gate for some vehicles.
  2. A per-vehicle table queues `Create_Person` with childID = station × 100 + squad code. For
     example, the HLF `01_46_01` gets one group leader and five crew.
     - Springer logic: `01_44_01` / `02_40_01` with `OHNE_WT`.
     - Time-of-day availability via `GetTime*`: `11_83_02` by day, `64_85_01` by night,
       `11_85_01`, `BS_01_01`.
     - Volunteer stations `03_*` / `04_*` wait `FF1_ATIME` / `FF2_ATIME` and get a random crew
       size. `04_19_01` can fail with "radio_fail".
     - Police waits `PP01_ATIME`, keyed by prototype file. `11_82_01` / `64_82_01` call the
       doctor (`rufe_1_82` / `rufe_64_82`).
  3. Station gong through `Dummy_FW1..4` + `PlayAlarmSound` / `AlarmSoundFirst`. A sound code
     selects `Wegberg/wachgong.wav`, `BFE/HZW1.wav` and so on. The next gong waits until
     `Audio::IsPlaying*` is false.
  4. `OpenGate 42` (closes again after 10–30 s); `SOUND_PLAYER 0` (engine start,
     `car sounds/<name>_starting.wav`); `LIGHTS 2`; blue light.
  5. Assign `ALARM_DUMMY`; `FMS 3`; `Pcmd_AGT` if `OHNE_PA`; `COMMANDOSPERRE 1`;
     `DUMMY_ALLERTFINISHED` for volunteer stations.
  6. Floor target: run `wachampel`, create a `houselight2` marker `<name>_ao`, siren, then move.
     Self target: `PushActionUsePath*` on the path named after the vehicle.
- **What (`Create_Person`):**
  1. The station actor (`BF01`, `BF02`, `FF01..03`, `RD01..03`, `WF01`, `PP01..05`,
     `notaufnahme`, `NA01/02`, `BK01..04`, `ED01`) gives the door.
  2. `Squad<code>` gives the prototype.
  3. Set the fire resistance from `RESISTANCE_*`.
  4. Codes 10/11/26 become Einsatzleiter; 26 also gets `einsatzleiter_bma_reset`.
     21/22/27/28/36/55 get `DummyIsOfficer`; 36 gets a dog.
  5. Walk to the vehicle's door child, then `PushActionEnterCar*`.
- **What (`FMS`):** plays `Wegberg/Status<n>.wav` and shows a message-ticker text such as
  "Florian Bieberfelde xx.xx.xx --3--". childID is the status; 8 also turns off the blue light.
- **Engine functions:**
  - Movement: PushActionMove\*, PushActionUsePath\*, PushActionEnterCar\*, PushActionTurnTo\*,
    PushActionWait\*, PushActionShowHide\*, PushActionSwitchAnim\*, PushActionDeleteOwner\*,
    SetSpeed\*, FindFreePosition\*, GetCommandPos\*.
  - Persons/medical: CreatePerson\*, SetResistance\*, SetAutoHealDistance\*.
  - Vehicles: IsDecontaminating\*, IsInstalled\*, IsReady\*, IsUplifted\*, IsUplifting\*,
    IsPolice\*, GetNumTransported\*, EnableHeadLights\*, EnableBlinker\*, IsBlueLightEnabled\*.
  - Objects/state: AssignCommand, RemoveCommand, HasCommand, SetCommandable\*,
    SetAnimation\*, Hide\*, Get/SetUserData\*, GetTargetPoint\*.
  - Audio: Audio::PlaySample\*, PlaySample3D\*, IsPlaying\*, StopSample\*.
  - UI: ScriptInterface message ticker\*, ShowHelpTextWindow\*, Input::RCtrlPressed\*.
  - Game/freeplay: GetTime\*, IsInTrigger\*, GetGameString\*, CreateObject\*, ExecuteCommand\*.
  - Mission: PlayHint\*.
  - Math/strings: Math::atoi, rand, dist.
- **Notes:**
  - `break;` outside a loop is used to abort the turnout when no crew is available (for
    example `01_65_01` without a crew, `11_83_02` at night). CINT apparently treats it as
    "leave the function" (**likely**; it is accepted in the original).
- **OpenEmery:** run unchanged. This is the central player flow.

### Group D: turnout of several vehicles (Zug)

- **Objects:** `VCmdHZW1`, `VCmdLZW1`, `VCmdRZW1`, `VCmdHZW2`, `VCmdLZW2`, `VCmdRZW2`,
  `VCmdABC`, `Zugalarm_Block`, `ABC_erkunden`.
- **Who:** the control-desk persons `feuerwehr_bf01_b` / `feuerwehr_bf02_b` (named `ZugalarmW1`
  and `ZugalarmW2` by `VCmdInit`). `ABC_erkunden` is on the person `ffabc`.
- **Trigger:** player button with a floor target.
- **What (`VCmdHZW1` step by step):**
  1. `Zugalarm_Block` locks both desks for 45 s.
  2. Create a `houselight2` marker at `GetCommandPos*`; `wachampel`; gong code 11–17.
  3. childIDs -1, 1, 2, 3, 4 chain through `PushActionExecuteCommand`. Each step calls
     `Game::ExecuteCommand("VcmdAlarm", <vehicle>)` for one vehicle of the turnout (HZW1:
     `01_11_01`, `01_46_01`, `01_44_01`, `01_33_01`). If the ladder is busy (`dlk1`), it falls
     back to `Alarm_05_33_01`.
  4. Final step: every vehicle still inside the virtual object `LZW1` / `ABC` gets
     `Xmlutil::MoveTo` to the marker.
- **`ABC_erkunden`:** moves the person, shows hint BHint_29, waves.
- **Engine functions:**
  - Game/freeplay: ExecuteCommand\*, GetCommandPos\*, CreateObject\*, GetTime\*.
  - Objects/state: IsCollidingWithVirtualObject\*, SetCommandable\*, Assign/Has/RemoveCommand,
    Get/SetUserData\*.
  - Movement: PushActionExecuteCommand\*, PushActionWait\*.
- **Notes:**
  - It depends on case-insensitive command lookup: `VcmdAlarm` vs `VCmdAlarm`; also
    `VcmdHZW1` etc. in `Command_childs.xml`.
  - **Unknown** but **likely** in the original. If the lookup were case-sensitive, the turnouts
    would do nothing.

### Group E: off-map unit call-outs, `Alarm_*` and `Alarmstufe`

- **Objects (36):**
  - Fire: `Alarm_05_17_01`, `_05_21_01`, `_05_33_01`, `_05_45_01`, `_06_12_01`, `_06_23_01`,
    `_06_45_01`, `_06_73_01`, `_01_45_01`, `_01_46_03`, `_02_74_01`, `_Kran`, `_SWBF`.
  - Medical: `Alarm_13_82_01`, `_13_83_01/02`, `_13_85_01`, `_14_86_01`, `_15_81_01`,
    `_16_82_01`, `_17_82_01`, `_17_83_01`, `_79_83_01/02`, `_01_84_01/02` (helicopters),
    `_55_24_01/02`, `_SEG_Transport`, `_SEG_Behandlung`, `_RettHunde`.
  - Police: `Alarm_KRD`, `_Kripo`, `_PP_30_21`, `_PP_40_21`, `_PP_50_71`, `_AutobahnPo`,
    `_BePo`, `_BePo2`.
  - `Alarmstufe`.
- **Who:**
  - Leitstelle vehicles `11_00_00`, `13_00_00`, `15_00_00`, through `Command_childs.xml`.
  - The person `bfb`: `Alarmstufe`, `Alarm_Kran`, `_01_45_01`, `_01_46_03`, `_SWBF`,
    `_02_74_01`.
  - The ELW `kdow_6_10_1`: `Alarm_05_*` / `06_*`, assigned at run time by `VCmdInstallELW`.
  - `FFE.e4p` also lists `Alarm_05_24_01`, `_05_44_01` and `_05_63_01`, which do not exist.
- **Setup:** valid target ACTOR_FLOOR, icon = vehicle name, cursor "alarm".
- **CheckPossible:** in multiplayer always true; otherwise the named vehicle exists and lacks
  `Alarm_Dummy`. The flag is assigned as `ALARM_DUMMY`, so this needs case-insensitive lookup.
- **What (`Alarm_05_17_01` step by step):**
  1. Hint BHint_46.
  2. Loop over vehicles named `05_17_01` and queue `Create_Person 5` twice (two crew).
  3. `Xmlutil::Alarmext(v, CommandPos, 80 s, sound 6)`.
  - The helicopters use `PushActionFlyTo*` instead.
  - `_01_46_03` and `_SWBF` (vehicles `08_42_01`, `08_29_01`) require `WACHE_1_ALARMSTUFE`;
    otherwise BHint_149.
- **What (`Alarmstufe`):**
  - CheckPossible is true only when one counter is high: Burning Houses > 5, Burning
    Objects > 30, Injured Civils > 7, and so on.
  - It sets `WACHE_*_ALARMSTUFE`, runs `FMS 11` through a dummy `missing.e4p` vehicle, and
    plays hint BHint_30 and Melder `ALARMSTUFE`.
- **Engine functions:**
  - Game/freeplay: GetActors, GetGameObjects, CreateVehicle\*, CreatePerson\*,
    FindFreePosition\*, GetCommandPos\*, IsMultiplayer\*, GetTime\*.
  - Movement: PushActionShowHide\*, PushActionFlyTo\*, PushActionWait\*,
    PushActionExecuteCommand\*.
  - Vehicles: AddTransport\*, SetMaxPassengers\*, SetMaxTransports\*.
  - Mission: GetCounter\*, PlayHint\*, PlayComment\*.
  - UI: message ticker\*.
  - Weather: Get(Fog|Rain|Storm)Intensity\*, IsFlashing\* (helicopters refuse bad weather).
  - Objects/state: IsInsideVirtualObject\*, IsHidden\*, SetSelectable\*.

### Group F: crew-size toggles

- **Objects:** `OHNE_WT`/`MIT_WT`, `OHNE_NA`/`MIT_NA`, `P01`→`P02`→`P03`→`P01`,
  `B01`→`B02`→`B03`→`B01`.
- **Trigger:** player button on the vehicle (self), group `DummyGroup_b`.
- **What:** each swaps itself for the next flag. `VCmdAlarm` reads the flags. For example, `P02`
  changes police passenger and transport counts, and `OHNE_WT` sends a crew without the spare
  team.
- **Engine functions:** AssignCommand, RemoveCommand.
- **Notes:** `DummyGroup_b` and `DummyGroup_af` are `int`s initialised from string literals
  (`"23"`, `"29"`). CINT accepts this; the resulting group ID is **unknown** (a pointer value,
  **likely**).

### Group G: boarding, returning home and clean-up

- **Objects:** `VCmdParking`, `VCmdEinsteigen`, `aufsitzen`, `einsteigen`, `fahrzeug_voll`,
  `GF_Absitzen`, `goHome_pfs`, `GoWache`, `END_ALARM`, `ActionEmptyPF`, `Desi_Startklar`.
- **Trigger:**
  - `VCmdParking` is a button on vehicles with `ALARM_DUMMY`: group `DummyGroup_af`; Shift
    raises the priority to 400.
  - `goHome_pfs` comes from `VCmdParking`, `entercar.script` (childID 113, the last crew
    member) and `Knast.script` (906).
  - `GF_Absitzen` is a double-click on `hlf_03_2` / `tlf_01_1` (priority 100).
- **What (`VCmdParking`):**
  1. Remove patrol paths. The RTW hides its children; the LMA turns.
  2. For each crew member: take down equipment (`Geraet_abbauen`, `RemoveFirehose`, dog
     commands), then `entercar` with the crew index. The last member gets childID 113.
  3. Injured crew go through `await_bording_personal` / `Knast` / `goHome_pfs`.
- **What (`goHome_pfs`):**
  1. Find the station actor and the per-vehicle turning point (`wendep`).
  2. Close the door animations (`DUMMY_PU/AS/RS/GR/PLANE/G1..G8`); remove the warning board.
  3. Police with prisoners go to `Knast`. Send FMS 6 or FMS 1.
  4. Drive to the turning point, open the gates (`OpenGate`/`OpenGateH`), drive to the station.
     Helicopters `01_84_*` use `PushActionFlyTo*`, then `VCmdDebug 5`.
  5. `GoWache` snaps the vehicle onto its station spot. Off-map units are hidden again.
  6. `ActionEmptyPF` twice (deletes the crew), `FMS 2`, `COMMANDOSPERRE 1`, `LIGHTS 1`, close
     the gates.
  7. UserData 6 (needs disinfection, set by `VCmdHospital` at a 20 % chance) leads to
     `Desi_Startklar` after 100–300 s.
  8. `GetBindemittel 2` refills the stock; `END_ALARM`.
- **`ActionEmptyPF`:** also closes events. A transported gangster flagged `Mord` or `GenRD`
  finishes that event.
- **`END_ALARM`:** removes `ALARM_DUMMY`, `TOR_H` and `ICH_HABE_STRETCHER`, resets the springer
  and alarm-level flags, and runs `ZZ_Shears`.
- **Engine functions:**
  - Movement: PushActionMove\*, PushActionFlyTo\*, PushActionEnterCar\*, PushActionLeaveCar\*,
    PushActionPutInCar\*, PushActionUnloadPerson\*, PushActionRelease\*,
    PushActionRemoveEquipment\*, PushActionBasketDown\*, PushActionDeinstall\*,
    PushActionTurnTo\*, PushActionShowHide\*, RemoveObjectPath\*, HasObjectPath\*.
  - Vehicles: GetPassengers\*, GetTransports\*, GetNumPassengers\*, GetFreePassengers\*,
    GetNumTransported\*, GetNumUsedConnectors\*, IsInstalled\*, IsUplifted\*, IsOnGround\*,
    PlayAnimCloseDoor\*, IsFirefighter\*, IsPolice\*.
  - Persons/medical: IsCarryingPerson\*, IsLinkedWithPerson\*, IsCarryingContaminatedPerson\*,
    IsLinkedWithContaminatedPerson\*, IsInDLKBasket\*, IsRescueDog\*, IsDead\*, GetRole\*,
    SetRole\*, SetBehaviour\*.
  - Equipment: GetEquipment\*, IsEquipped\*, GetFirehoseID\*.
  - Game/freeplay: SetEventFinished\*, FindFreePosition\*.
  - UI: Input::L/RShiftPressed\*.
- **Notes:** `fahrzeug_voll` calls `VCmDWache` at childID 1, but no such command exists
  (dead branch).

### Group H: target marker, `FahrzeugPosition`

- **Objects:** `FahrzeugPosition`, `TurnTo`, `makerRechts`, `makerLinks`, `makerHalt`,
  `makerGo`, `command_frei`.
- **Trigger:** `FahrzeugPosition` is a button on vehicles and on `asf_1-4`, `ffg`, `ffrg`. The
  others are buttons on the marker it creates.
- **What:**
  - `FahrzeugPosition` creates the vehicle `__ Feuerwehr/pos_maker.e4p` as `maker_<id>` at
    `GetCommandPos*` and selects it (`PP_80_61` only inside `bhf_vorplatz`).
  - `makerRechts` / `makerLinks` rotate it by ±15°.
  - `makerGo` drives the owner there, with siren above 1200 units.
  - `command_frei` snaps the owner onto it; `makerHalt` deletes it.
- **Engine functions:** CreateVehicle\*, GetCommandPos\*, Select\*, Deselect\*, SetRotation\*,
  PushActionMove\*, PushActionTurnTo\*, SetSpeed\*, IsInTrigger\*, IsInstalled\*.

### Group I: event generator, `Zufallseinsatz`

- **Objects:** `Zufallseinsatz`.
- **Trigger:** `Game::ExecuteCommand` from `VCmdHospital` (`DummyAtHospital`), after each
  delivered patient while the frequency factor is above 0.
- **What:**
  1. The first call only sets `bereit`.
  2. Later calls, only while `EinsatzID < 0`: `EinsatzInit++`. If `rand % 40 < EinsatzInit`,
     set `EinsatzInit = -25` and run one of 16 events by `rand % 16`:
     - 0 `zufall_gefahrgut`, 1 `bmaeinsatz`, 2 `oelspureinsatz`, 3 `pretteinsatz`,
       4 `feueinsatz`, 5 `ruhestoerung`, 6 `Mord`, 7 `bombenfund`;
     - 8 `demo`, 9 `GenRD`, 10 `Vermisst`, 11 `Betrunken`, 12 `EBox`, 13–14 `EMA_A`,
       15 `bmaeinsatz`.
  - A comment says 0 is excluded; it is not.
- **Engine functions:** ExecuteCommand\*, Math::rand, System::Log.
- **OpenEmery:** run unchanged. Events stall unless ambulances deliver patients, which the
  engine's own medical events produce.

### Group J: event starters and their closers

Every starter is also a button on the debug Leitstand `10_00_00`. Each registers one event
(ShowEvent\*) and sets `EinsatzID`. The table names the closer.

| Event | Picks | Closed by |
|---|---|---|
| `zufall_gefahrgut` (hazmat) | object `gsg<rand%11>`; flags `gefahrgut`, `has_leck`; contamination area; shows `<name>_contam` | person `bfc`/`ffc`/`ffrc` runs `GetDichtmittel` (case `GSGKoffer.v3o`) → self-click `leck_abdichten_zufall` (10 s anim) → `RemoveContamination` → `EinsatzAbschliessen` |
| `bmaeinsatz` (fire alarm) | random BMA marker (vehicles `VT_THW_FGRR_RL`); 20 % lights a fire child in an open house inside its virtual object, otherwise a false alarm at once | `bmaeinsatz_scharf` polls every 3 s for burning objects → `bmaeinsatz_alarm` (special lights, `BMA_0n.wav`, BHint_16, Melder P01); Einsatzleiter runs `einsatzleiter_bma_reset` (12 s) → `bmaeinsatz_reset` succeeds if nothing burns and no one is injured, otherwise BHint_18; re-arms |
| `oelspureinsatz` (oil spill) | shows vehicles `oel_1..7`; spill 5 also runs `estop` | binder and broom in `Equipment.script` change the spill prototype; **no script finishes the event**, so `EinsatzID` stays set and blocks further script events (**likely** a bug) |
| `pretteinsatz` | person named `prett…` injured (life 600–999), BHint_15 | `VCmdHospital` on delivery, using UserData |
| `feueinsatz` | 40 % object `feu…`, otherwise any burnable TYPE_OBJECT; burns at 80 %; `melderfeu` after 20–200 s shows "FEU 1 # Unklare Feuermeldung" + Melder EVENT33 | `FeuereinsatzAbschliessen` after 120 s polls the "Burning Objects" counter; its re-queue uses the misspelt `FeuerEinsatzAbschliessen` (works only case-insensitively) |
| `ruhestoerung` (noise) | random `PolEinsatz` house; flags `PolEinsatz`/`PolEinsatzAktiv`; looping `Ruhestörung<n>.wav`; BHint_115, Melder P07 | `EnterHouse.script` runs `ruhestoerungAbschliessen` |
| `Mord` (murder) | kills a civilian; hides the weapon flag `Mord` in a hedge/bush/litter bin or creates `gun.e4p` `Mordwaffe`; a witness waves; fake event names HEARTATTACK/FALL/CIRCULATORY_COLLAPSE | `Leichencheck`/`askperson`/`heal` (outside slice) find it; `ActionEmptyPF` finishes it when the gangster is unloaded but sets `EinsatzID = 0`, not -1. Its own guard is `EinsatzID > 0`, unlike the others. |
| `bombenfund` | shows a random `bombe`; BHint_114, comment ID_SUPERV_EVENT14 | `bombeentschaerfen` (person `bomb_man`): if civilians are within 3800, spawns an `absperr.e4p` marker; otherwise kneels 30–90 s, explodes at 10 %, else succeeds. Without disposal, after 300–420 s the event fails and the bomb burns. `BombEvacCounter` (Ctrl) shows civilians with particles. |
| `demo` / `demop` | 4 sites `demotarget_N`/`demoarea_N`; up to 20 walkers get signs | child 1 polls until everyone has left (success); 10 % escalation with molotovs, stones and fist fights (failure) |
| `GenRD` | random civilian, if "Injured Persons" < 11; replaced by an injured clone named after the event id; 6 fake event names with ID_SUPERV_EVENT17–22 | `VCmdHospital` or `ActionEmptyPF`; `CheckEID` resets `EinsatzID` |
| `Vermisst` (missing person) | random tree; hidden person + `empty.e4p` dummy waiting for the dog team `51_59_01` within 800 | dummy reveals the person (BHint_13); rescue and transport close it via `VCmdHospital` (**likely**) |
| `EBox` | random `ebox` with UserData ≤ 1000; sparks; every 2 s injures persons within 150 (not `BS_02_01`); event ID_FREEPLAYDELUXE_EVENT_ELECTRICITY | `Use.script` (outside slice) |
| `EMA_A` (burglar alarm) | `ema` marker near an open house within 16000 with no squad inside; up to 3 gangsters (`GANGSTER[]`, escape paths); `EMA_01.wav`; house gets `EMA_Z`; BHint_155, Melder P12 | police person `EMA_Z` on the marker: walk, open the door (`BMA_DOOR`), wait 10 s → child 420 finishes when no gangster remains, otherwise BHint_156 |
| `KT_Start` (patient transport) | at night skipped 75 %; 50 % house `KH_KT` (BHint_1201) else a `PolEinsatz` house (BHint_1203); hidden patient `Patient_KT` with UserData = event id | `EnterHouse` → `KTAufnehmen` (lift the patient, walk out); `VCmdHospital` on delivery |
| `Sturm` (storm) | trees named `baum` become broken trees; collisions injure people, civil cars become wrecks; "TH # Baum"; BHint_118, Melder P10 | child 2 polls until no `sturm` object remains |
| `Betrunken` (drunk) | — | dead: an inner `bool found = true` shadows the outer one, so it always returns at once |

- **Other objects in this group:**
  - Closers: `CloseEvent` (finishes the event given as childID, used by `UseChainsaw`),
    `EinsatzAbschliessen` (finishes the current event; also a debug button), `CheckEID`.
  - Flags: `gefahrgut`, `has_leck` (group 20, CheckTarget false).
  - Other: `bmaeinsatz_initialisierung` (from the mission scripts on `EINSATZGEBER`: creates
    `inHouseDummy` and runs `bmaeinsatz_scharf` on every BMA), `bmaeinsatz_brandgase` (never
    called), `BMA_DOOR`, `civilInOpenHouse` (every 20–70 s hurts people inside burning open
    houses).
- **Trigger:**
  - Starters: `ExecuteCommand` (from `Zufallseinsatz`, `VCmdHospital` or debug buttons).
  - Continuations: `PushActionExecuteCommand` on a hidden dummy with childID as the step
    (for example `Sturm` 0 → 1 → 2 → 3, `bombenfund` 1, `EBox` 9999 as a periodic tick).
  - Player closers: buttons on persons with CheckTarget on the event object.
- **Engine functions:**
  - Game/freeplay: ShowEvent\*, SetEventFinished\*, CreatePerson\*, CreateVehicle\*,
    CreateObject\*, FindFreePosition\*, FindAvailablePosition\*, GetPotentialCollisions\*,
    CollectObstaclesOnVirtualObject\*, GetTime\*, GetActors, GetGameObjects.
  - Fire: Burn, IsBurning, SetFireObjectBurning, GetFireChild, GetNumFireChilds,
    HasFireChilds, GetObjectType.
  - Persons/medical: Injure\*, Hurt\*, Kill\*, SetLife, GetLife, SetHealth\*, SetInjuredLifeDrain\*,
    SetClassified\*, SetRole\*, SetBehaviour\*, SetEscapePath\*, SetCivilsFleeing\*,
    SetCivilsFleeRange\*, PlaceObjectInRightHand\*, RemoveObjectInRightHand\*, Set/GetEnteredHouseID\*,
    GetEnteredCarID\*, IsContaminated\*, IsComatose\*, PushActionLift\*, PushActionThrowMolotov\*.
  - Objects/state: SetContaminationArea\*, RemoveContaminationArea\*, StartParticleEffect\*,
    EnableSpecialLights\*, UnfreezePhysics\*, SetFlag\*, SetChildEnabled\*,
    GetClosestObjectInRange\*, GetObjectsInRange\*, IsInsideMap\*, OpenHouse
    Get(Non)SquadPersonsInside\*.
  - Vehicles: IsCivilCar\*, SetEnclosedPerson\*.
  - Audio: PlaySample\*, PlaySample3D\*, AttachSound\*, SetVolume\*, StopSample\*.
  - Mission: PlayHint\*, PlayComment\*, GetCounter\*.
  - Math/strings: Math::RotateVector\*, rand.
- **Notes:**
  - In `zufall_gefahrgut`, `zuf=1` is an assignment, so biological contamination never happens.
  - `EMA_Z` and `bmaeinsatz_reset` stop the alarm sound with `StopSample(UserData)`. That
    UserData holds the house or event ID, not the sound handle, so the sound keeps playing
    (**likely**).
  - The debug list names a button "Baum umgestürzt", which is no command name. `Sturm` is
    therefore unreachable from the debug list.

### Group K: debug and test commands

- **Objects:** `VCmdDebug`, `PCmDExAll`, `PCmDEndGame`, `ZZ_PCmDEndGame`, `PCmDDelAll`,
  `DeleteFahrzeug`.
- **Who:** every vehicle (`VCmdDebug`), and the debug Leitstand `10_00_00`.
- **What:**
  - `VCmdDebug` (left Shift) deletes a vehicle and its crew (crew that are not paramedics are
    injured). With Ctrl it only deletes; otherwise it re-creates the vehicle and runs
    `VCmdInit`. It is also used as a step by `goHome_pfs` (childID 5).
  - `PCmDExAll` stops every fire child.
  - `PCmDDelAll` deletes moving civil cars.
  - `PCmDEndGame` assigns `ZZ_PCmDEndGame`, which is empty.
- **Engine functions:** Input::L/RCtrlPressed\*, LShiftPressed\*, CreateVehicle\*, Person
  Injure\*, IsParamedicTeam\*, FireObject.Stop, GetFireChild, IsBurning, IsCurrentAction\*,
  IsUsingConnector\*.
- **OpenEmery:** not needed for play. Keep them working, because testers use them.

### Group L: special vehicles and installations

- **Objects:** `VCmdInstallELW`/`VCmdUninstallELW`, `VCmdInstallCrane`/`VCmdUninstallCrane`,
  `VcmdInstallTent`/`VcmdDeinstallTent`, `VCmdWarn`/`VCmdWarnAb`,
  `VCmdWLFUnload`/`VCmdWLFLoadup`, `ab_parken`, `rufe_ASF`, `alarm_BSW`, `BSW_abtransport`.
- **Trigger:** player buttons on the vehicles (`kdow_6_10_1`, `kran_7_71_1`, `wlf_01/02_1`,
  roll-off containers) or on police persons (`rufe_ASF` with Ctrl, `alarm_BSW` with Shift).
- **What:**
  - **ELW:** needs a fire officer aboard (`BFE/BFM/BFZi/BFB/FFRE/FFRM`). It plays animation
    "a" and assigns the `Alarm_05_*` / `06_*` buttons.
  - **Crane and tent:** swap the prototype by creating a new vehicle (`KRAN_7_71_1` ⇄
    `KRAN_7_71_1_Aufgebaut`; `AB_MANV`/`55_28_01` → `SEG_ZELT_01_1`;
    `03_93_01`/`02_74_01` → `ABC_Dekon`) and copy the passengers (`AddPassenger*`).
  - **Warning board:** `VCmdWarn` creates `Tafel_<name>`.
  - **WLF:** unloads or loads the container (`AB_MU_01`, `AB_DE_01`, `AB_WASSER_01`, `AB_MN_01`)
    chosen by child flags.
  - **Tow truck (`rufe_ASF`):** spawns `ASF_1-3` at `ASF_1..8` and lifts a destroyed or parked
    vehicle.
  - **Undertaker:** `alarm_BSW` / `BSW_abtransport` spawn `Bestatter_1/2` with a person, fetch
    the body `Leiche` and return.
- **Engine functions:**
  - Vehicles: CreateVehicle\*, AddPassenger\*, Get(Passengers|Transports)\*, PlayAnimOpenDoor\*,
    PlayAnimCloseDoor\*, IsDestroyed, IsSmoking, GetEnergy, IsParking\*.
  - Objects/state: SetAnimation\*, EnableCommand, UpdatePlacement\*.
  - Movement: PushActionLift\*, PushActionMove\*, PushActionSwitchAnim\*.
  - Game/freeplay: IsSquadInVirtualObject\*.
  - Math/strings: Math::EulerToMatrix\*, MultiplyMatrices\*.
- **Notes:**
  - `VCmdWLFUnload` and `VCmdWLFLoadup`: in the shipped preprocessed text, the constructor line
    ends in a `//` comment, so the base initializer `: CommandScript(...)` was swallowed into
    that comment.
  - Whether the original then registers these commands is **unknown**. The same happens in
    `rufe_NEF.script` and `PCmdUmleitung.script`.

### Group M: flag and dummy commands defined here

- **Hidden flags** (CheckPossible false, no callbacks; tested with `HasCommand`): `gefahrgut`,
  `has_leck`, and the state commands `COMMANDOSPERRE`, `LIGHTS`, `SOUND_PLAYER`, `SirDummy`,
  `Desi_Startklar`, `GoWache`.
- **Used but defined nowhere** (case-insensitive check against all BFERF and base command
  names):
  - `VCmDWache`, `DummyAttachFirehose`, `Geraet_installiert`, `has_wv`,
    `ich_bin_ein_notarzt`, `leck_abdichten`.
  - In Equipment: `PutAway_Supporter`, `UseSupporter`.
  - These are **likely** flags that appear only in prototype command lists, or leftovers.
    `HasCommand` on them is simply false.


## Equipment.script

`Game/Command/Equipment.script`: 2,567 lines, 37 objects.

- **Objects:**
  - `DummyEquipment`, `SPERRE`, `GetZiehFix`.
  - `GetBesen`, `UseBesen`, `GetBindemittel`, `UseBindemittel`.
  - Cones: `GetPylone`, `SetPylone`, `AbortSetPylon`, `RemovePylone`, `DummyHasPylonen`,
    `DummyHasPylone1..5`, `DummyIsPylone`.
  - Flashing lights: `GetEuroblitz`, `SetEuroblitz`, `AbortSetEuroblitz`, `RemoveEuroblitz`,
    `DummyHasEuroblitz`, `DummyHasEuroblitz1..5`, `DummyIsEuroblitz`.
  - Warning triangles: `GetFaltsignal`, `SetFaltsignal`, `AbortSetFaltsignal`,
    `RemoveFaltsignal`, `DummyHasFaltsignale`, `DummyHasFaltsignal1..3`, `DummyIsFaltsignal`.
- **What:** equipment taken from vehicle doors.
  - `DummyEquipment` is a dispatcher run by other scripts. Its childID selects the item:
    1 dealer case, 4 emergency case, 5 shears, 6 roadblock, 7 jump pad, 8 hose,
    9 extinguisher, 10 chainsaw, 11 axe, 14 starter flag, 15 bottle. Each requires the person
    to be within 50 units of the vehicle; otherwise "Fahrzeug zu weit weg!".
    - 12 / 13 place or remove a hose distributor: a `verteiler.e4p` vehicle named after the
      person; the person is hidden and replaced by a clone.
    - 18 / 19 handle a wheel chock.
    - 20 returns the item if it is installed.
  - **Oil spill:** `GetBindemittel` checks the per-vehicle stock in globals `bin_<vehicle>`,
    2–6 bags each. With the bag in hand, `UseBindemittel` on an object flagged `DummyIsOelspur`
    swaps the `Oelspur*.e4p` prototype for its `*b` variant and sets
    `DummyIsOelspurAbgestreut`. `UseBesen` then sweeps (particles) and hides it. `goHome_pfs`
    refills the stock with childID 2.
    Neither `UseBindemittel` nor `UseBesen` plays a sound (**confirmed**: nothing in the scripts, the
    `cardust01` emitter, `animationinfo.xml` or the stain prototypes, whose `Sound` is -1). AUBMP has the
    same scripts with a sound added: `ROBSound` 18 (`broom.wav`) and 19 (`sand.wav`); FUBMP's are silent
    too. The `usesaw` clip itself is **likely** silent in the original: FUBMP's `TANUseChainsawBranch`
    plays `chainsaw02.wav` by hand beside it.
  - **Cones, flashing lights, triangles:**
    1. The person takes an item from a door child (`POS_G1..G7`, `GR`).
    2. `Set…` creates `wFreeplay/pylon.e4p` (or `Euroblitz.e4p` / `Faltsignal.e4p`) at
       `GetCommandPos*`. It stays hidden until the person arrives.
    3. The vehicle's count flag goes down by one (`DummyHasPylone5` → `4` …). `Abort…` returns
       it; `Remove…` picks the items up again.
  - **`SPERRE`:** turns a person's commandable state off or on (childID 0/1) while a distributor
    is placed.
- **Who:**
  - `GetBesen`, `GetBindemittel`: persons `bfm`, `ffm`, `ffrm`, `stm`.
  - `GetPylone`: 15 persons. `RemovePylone`: 16.
  - Euroblitz and Faltsignal: police `80polm`, `polm`, `polm_traffic`, `polmw`, `polw`.
  - `GetZiehFix`: 11 fire persons.
  - `DummyHasPylonen`: 47 vehicles. `DummyHasPylone5`: 17. Euroblitz and Faltsignal count
    flags: 12 police vehicles.
- **Trigger:**
  - Player buttons with a vehicle target (CheckTarget: vehicle type plus
    `Game::IsFreeplay*` or multiplayer).
  - `DummyEquipment` and `SPERRE` are run by `attachfirehose` (12), `entercar` (20),
    `RemoveEquipment` and `pickup`.
- **Callbacks:** `CheckPossible`, `CheckTarget`, `PushActions`; group `DummyGroup` = 20 for the
  flags.
- **Engine functions:**
  - Equipment: SetEquipment\*, GetEquipment\*, IsEquipped\*, PushActionGetEquipment\*,
    PlaceObjectInRightHand\*, RemoveObjectInRightHand\*, GetFirehoseID\*, GetHydrant\*,
    IsPulling\*.
  - Objects/state: ChangePrototype\*, SetFlag\*, ClearFlag\*, SetPlacement\*,
    UpdatePlacement\*, Assign/Has/RemoveCommand, SetCommandable\*, SetSelectable\*,
    Select\*, Deselect\*.
  - Movement: PushActionMove\*, PushActionTurnTo\*, PushActionSwitchAnim\* (45 calls),
    PushActionEmitParticles\*, PushActionWait\*, PushActionDeleteOwner\*.
  - Vehicles: PlayAnimOpenDoor\*, IsInstalled\*, GetVehicleType\*, CreateVehicle\*.
  - Persons/medical: CreatePerson\*, SetResistance\*, SetUpgradeLevel\*, Get/SetHealth\*,
    EnableAutoTarget\*, IsCarryingPerson\*, IsLinkedWithPerson\*, IsContaminated\*.
  - Game/freeplay: IsFreeplay\*, IsMultiplayer\*, GetCommandPos\*, FindFreePosition\*,
    GetGameString\*.
  - UI: ShowHelpTextWindow\*, PlayHint\*.
  - Math/strings: Math::EulerToMatrix\*, MultiplyMatrices\*, RotateVector\*,
    `Actor.GetBoundingRadiusDistXYToObject*`.
- **Reads:** `RESISTANCE_AGT_FIRE`, `RESISTANCE_FWM_FIRE`.
- **OpenEmery:** run unchanged. It needs `ChangePrototype`, child positions and
  hand-held props.
- **Notes:**
  - `CMD_GETAXE` holds the string `"GetExtinguisher"` (misnamed constant).
  - `RemovePylone` can read an uninitialised count.
  - `UseSupporter` and `PutAway_Supporter` are undefined, so the wheel-chock branches 18/19 only
    half work.
  - `Game::Game::SetEventFinished` (in `Use.script`) shows that CINT accepts
    a doubled scope.


## Mission scripts

### `Game/Mission/fp_freeplay.script`, `mp_freeplay.script`, `mp_challenge.script`

- **What:** freeplay start-up. These are plain C++ functions, not `MissionScript` objects.
  `fp_freeplay.script` and `mp_freeplay.script` ship as plain text; `mp_challenge.script` is a
  container.
- **Callbacks:**
  - `bool OnLoad()`: called once by the engine after the freeplay map has loaded. **Likely**
    timing; the string `OnLoad()` and the three "run mod:Scripts/Game/Mission/…" strings in
    `Em4.exe` are **confirmed**. It calls `start()` and returns true.
  - No other callback.
- **Setup (`start()`):**
  - Hide objects flagged `DummyIsOelspur` / `DummyIsOelspurVerursacher` and named `bombe` /
    `ema`.
  - Set `Gleis1..5_HP` lights red (`EnableTrafficLight*`).
  - Assign `DummyIsLocked` to 2/3 of open houses, except bank, shop and "offen".
  - Give `Unnamedz` persons `RESISTANCE_ZIV_FIRE`.
  - Hide `EINSATZGEBER` and queue `bmaeinsatz_initialisierung` + `esetzen` on it.
  - Make `dispo*` persons unselectable. Hide `POS_*` and `gsg*`. `LZA_*` get special lights on
    and blue lights off.
  - `HideObjects*("ding")`; `inHouseDummy` → `civilInOpenHouse` after 120 s; speed-trap person
    shown.
  - `ExtinguishAllFires`; create `water_supply_main`.
  - `SetEnv*` `e4_doocclusion 0`, `e4_mptimeout 1500`; log the vehicles in status 6;
    `Process::Kill()`.
- **Differences:**
  - `mp_freeplay` skips the `inHouseDummy`, `ExtinguishAllFires` and the water supply, and has a
    commented-out tram controller.
  - `mp_challenge` is namespace-wrapped; it also does not hide `ema` or set the `Gleis` lights.
- **Engine functions:**
  - Objects/state: Hide\*, PushActionShowHide\*, SetSelectable\*, EnableTrafficLight\*,
    EnableSpecialLights\*, EnableBlueLights\*, AssignCommand, HasCommand, IsCommandable\*,
    GetPrototypeName\*.
  - Game/freeplay: GetGameObjects, GetGameObjectsWithPrefix, HideObjects\*, CreateObject\*,
    ExtinguishAllFires, GetGameString\*.
  - Persons/medical: SetResistance\*.
  - Other: System::SetEnv\*, Process::Kill\*.
- **Reads:** `RESISTANCE_ZIV_FIRE`.
- **OpenEmery:** run unchanged. Our loader must accept a non-`MissionScript` file and call its
  global `OnLoad`. `Process::Kill()` without arguments probably ends this script process
  (**unknown**). Once this runs, the traffic-mode hiding stopgap in `docs/sim.md` can go.

### `Game/Mission/1.script` (tutorial "BFE Tutorial", map `m01.e4m`)

- **Objects:** `Mission01 : MissionScript`, with `int status` from 0 to 16.
- **Callbacks**, and when the engine calls them (the timing is **likely**, from the SDK names
  and the base missions):
  - `void Start()`: once when the mission begins. Runs the same set-up as freeplay, hides `ccar`
    and `UebungVU`, shows help `Tut_STATE_00`, and makes the navigator buttons blink.
  - `void OnTimer(const char*, float)`: when a timer from `Mission::StartSingleTimer*` expires.
    Timers: `Buschan`, `Containeran`, `Alarm2`, `VUan`, `Alarm3`, `Hint_KH`, `Feueraus`,
    `FlyELW`, `FlyRD`, `FlyPOL`, `Ende`, and `Tut_STATE_*` (help texts).
  - `void Update()`: every mission tick. This is the state machine:
    - Check that the stations exist (vehicle lists `01_11_01`, `11_00_00`, `15_00_00`,
      `PP_20_01`).
    - Read the counters Burning Objects / Burning Houses.
    - Check `ALARM_DUMMY`, `standrohr`, `has_wv` (undefined) and `GetNumUsedConnectors`,
      `DummyPumpEnabled`.
    - Read the life of `ccarp_42`, whether `ccard_42` is hidden, and whether `ccar_42` is gone.
    - It drives the camera (`Camera::StartTransition*` to `Halle`, `Container`, `VU`, `Busch`,
      `RDLST`, `POLLST`) and lights fires (`Burn`).
  - `MissionState GetMissionState()`: polled. `MISSION_SUCCEEDED` at status 16, otherwise
    `MISSION_RUNNING`. It never fails.
  - `ActionCallbackResult OnPreAction(const char*, ActionCallback*)` and `OnPostAction(…)`:
    before and after unit actions. They watch EActionExtinguish, EActionCool, EActionLeaveCar,
    EActionTreatPerson and EActionUseEquipment, and always return ACTION_CONTINUE.
  - `void OnPostCommand(const char*, GameObject*, Actor*)`: after a command has run. It watches
    `VCmdAlarm`, `MIT_PA`, `Schnellangriff`, `PlaceVerteiler`, `Stabilisieren`, `VCmdHospital`
    and `VCmdInstallELW` to advance the tutorial.
  - `void OnVehicleBrowserOpened(OrderGroupID)`: when the player opens the buy list (checks
    GROUP_FIREDEPT).
  - `void OnVehicleBrowserClicked(VehicleType)`: when a vehicle in the list is clicked.
  - `void OnSquadVehicleArrived(Vehicle*)`: when a bought vehicle arrives. For
    `Feuerwehr_BF01` it makes `VCmdStartInit` blink.
  - `bool OnUnitSelected(GameObject*)`: when the player selects a unit.
  - `void OnTrigger(const char*, Actor*)`: when an actor enters a trigger (`Evt03`).
  - `const char* GetFailReason()`, `GetFailComment()`: at the end screen; they return
    "UNKNOWN".
  - `const char* GetSuccessComment(Mission::MissionScoring*)`: at the end screen. It returns
    `GetDefaultCommentForEfficiency*`.
  - `bool SerializeTo(ScriptSerializer*)`, `SerializeFrom(…)`: on save and load. Both return
    true and do nothing.
- **Engine functions:**
  - UI: ScriptInterface::BlinkActionButton\*, BlinkFireDepartmentVehicle\*,
    BlinkNavigatorAmbulanceButton\*, BlinkNavigatorFireDepartmentButton\*,
    BlinkSendVehicleButton\*, ShowHelpTextWindow\*, SetHighlighted\*, Select\*.
  - Camera: Camera::StartTransition\*.
  - Mission: StartSingleTimer\*, PlayHint\*, GetCounter\*, GetDefaultCommentForEfficiency\*.
  - Fire: Burn, StopBurning, ExtinguishAllFires.
  - Game/freeplay: ShowObjects\*, HideObjects\*, GetGameObjectsWithPrefix.
  - Vehicles: VehicleList\*, GetNumUsedConnectors\*.
  - Other: System::SetEnv\*.
- **OpenEmery:** runs unchanged once the mission callbacks are dispatched.
- **Notes:**
  - `FireResistance` is used without a declaration in this file. Unless CINT resolves it from
    another loaded script's global, `Start` fails at that line (**unknown**).
  - A 163-byte `1.pscript` sits next to it. It holds only the namespace header, so it is a
    stale preprocessor cache.
