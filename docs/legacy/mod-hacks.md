# Modder workarounds in Emergency 4 `.script` files

Survey of the ugly, fragile, or slow workarounds modders use in Emergency 4 `.script` files to work
around gaps in the original Vision/CINT script API, paired with clean OpenEmery API proposals
(`namespace OE*`) that preserve backwards compatibility with existing scripts. Surveyed 2026-12-16.

- **Corpora measured** (each `Scripts/` tree counted independently after unwrapping EM4 compressed
  containers and stripping preprocessor headers):
  - **Base** (`reference/game/911 - First Responders/Data/Scripts`): **125** `.script` files
    (125 non-empty, 41,410 lines).
  - **BFERF** (`reference/mods/BFERF v1.0.2/Scripts`): **95** `.script` files
    (95 non-empty, 92 EM4-containerized, 35,699 lines).
  - **KH** (`reference/mods/Kralovske Hradiste mod/Scripts`): **149** `.script` files
    (143 non-empty, 58,637 lines; includes 4 near-duplicate file pairs under `Game/` and
    `Game/Command/`).
- **Methodology & labelling:** All counts are **measured** by Python regex scans over
  comment-stripped unwrapped `.script` source (`calls / files`). Inferences about original engine
  constraints or modder intent not explicitly stated in comments are marked **likely**. Short quotes
  are taken directly from the unwrapped source; no whole functions or scripts are copied.
- **API convention:** Proposed `OE*` namespaces follow [api/openemery/](../../api/openemery/)
  (`OEFire`, `OEPolice`) and use CINT-compatible C++ types (`Actor*`, `GameObject*`, `Vector`,
  `const char*`, `char*`, `int`, `float`, `bool`). Scripts targeting both engines can guard calls
  with `#ifdef OPENEMERY`.

## Measured overview

| Pattern / primitive | Base (`calls/files`) | BFERF (`calls/files`) | KH (`calls/files`) |
|---|---:|---:|---:|
| `AssignCommand()` | 16 / 8 | 555 / 51 | 860 / 77 |
| `HasCommand()` | 79 / 15 | 991 / 69 | 1,835 / 105 |
| `RemoveCommand()` | 13 / 6 | 328 / 42 | 590 / 70 |
| `EnableCommand()` | 15 / 2 | 86 / 9 | 178 / 17 |
| `CommandScript` defs with no/empty `PushActions` | 0 / 100 | 139 / 514 | 356 / 1,217 |
| `SetUserData()` / `GetUserData()` | 7 / 3 | 266 / 34 | 584 / 68 |
| `SetEnergy()` / `GetEnergy()` | 9 / 7 | 20 / 10 | 21 / 10 |
| `HasName()` / `HasNamePrefix()` / `GetName()` | 528 / 33 | 1,668 / 57 | 2,359 / 79 |
| `snprintf()` / `StrCompare()` | 6 / 2 | 436 / 48 | 1,129 / 82 |
| `SetChildEnabled()` / `IsChildEnabled()` / `GetChildPosition()` | 4 / 2 | 230 / 32 | 664 / 57 |
| `ChangePrototype()` / `ChangeModel()` | 3 / 1 | 23 / 5 | 70 / 14 |
| `SetPosition()` / `Hide()` / `Show()` | 378 / 18 | 236 / 35 | 486 / 68 |
| Dummy prototype spawns (`empty`/`unsichtbar`/`invisible`/`houselight2`/`CallInd`/`pos_maker`) | 0 / 0 | 50 / 11 | 49 / 20 |
| `VirtualObject` queries/mutators (`IsInside*`/`CollectObstacles*`/`IsColliding*`/`Set*Terrain`) | 50 / 10 | 76 / 13 | 88 / 25 |
| `Game::GetGameString()` | 0 / 0 | 82 / 20 | 402 / 41 |
| `System::SetEnv()` / `GetEnv*()` | 0 / 0 | 8 / 4 | 8 / 4 |
| `PushActionWait()` | 62 / 15 | 648 / 59 | 804 / 93 |
| `PushActionExecuteCommand()` | 1 / 1 | 1,088 / 74 | 1,595 / 117 |
| `Game::ExecuteCommand()` | 0 / 0 | 95 / 11 | 41 / 17 |
| Files containing both `PushActionWait` and `PushActionExecuteCommand` | 0 | 59 | 93 |
| `Mission::StartSingleTimer()` / `StartIntervalTimer()` | 356 / 21 | 16 / 1 | 16 / 1 |
| `Game::GetGameObjects()` (no-arg full-world scan) | 20 / 19 | 7 / 6 | 10 / 9 |
| `GetGameObjects*()` (all) / `GetActors()` | 189 / 31 | 246 / 34 | 229 / 54 |
| `GetObjectsInRange()` / `GetObjectsWithNameInRange()` | 4 / 1 | 27 / 12 | 102 / 33 |
| `Distance()` / `DistanceXY()` / `Math::dist()` | 14 / 12 | 18 / 9 | 112 / 43 |
| `SetGroupID()` | 40 / 40 | 242 / 50 | 698 / 95 |
| `SetIcon()` / `SetCursor()` / `SetPriority()` | 113 / 63 | 536 / 69 | 836 / 114 |
| `Input::*Pressed()` | 2 / 2 | 31 / 8 | 140 / 23 |
| `PlayHint()` / `ShowHelpTextWindow()` / `ShowMessageTicker*()` | 399 / 23 | 413 / 42 | 425 / 68 |
| `Audio::PlaySample3D()` / `StopSample()` / `UpdatePos()` | 46 / 11 | 64 / 15 | 152 / 41 |
| `EnableSpecialLights` / `EnableBlueLights` / `EnableBlinker` / `EnableTrafficLight` | 35 / 10 | 91 / 22 | 98 / 34 |
| `Deselect()` / `Select()` | 8 / 1 | 18 / 7 | 28 / 13 |
| `Game::FindFreePosition()` | 4 / 3 | 43 / 11 | 108 / 38 |
| `#include` / `#define` | 0 / 0 | 0 / 0 | 0 / 0 |

---

## 1. Storing data on objects

### H1.1 Commands abused as boolean flags
- **Goal:** Attach arbitrary boolean tags/flags to vehicles, people, houses, or map props (for example: *siren active*, *house locked*, *unit on-call*, *hose connected*, *busy mutex*, *unit role*).
- **How they do it now:** Modders define empty `CommandScript` objects whose `PushActions` is empty (or omitted) and hide them from the UI via `SetGroupID(20..29)` or `CheckPossible() { return false; }`. Scripts then call `AssignCommand`, `HasCommand`, and `RemoveCommand` as a per-object boolean bitset (`EnableCommand(..., false)` is also used as a boolean in `KH/Game/Command/FOXUTILS.script:64`).
  - `BFERF/Game/Command/dummy.script:41-42`:
    ```cpp
    CLASS_DummyIsOelspurVerursacher() : CommandScript("CLASS_DummyIsOelspurVerursacher", "DummyIsOelspurVerursacher"){SetGroupID(20);}
    bool CheckTarget(GameObject *Caller, Actor *Target, int childID){return false;}
    ```
  - `KH/Game/Command/FOXUTILS.script:19-21`:
    ```cpp
    FOX_Bin_Taucher(){SetGroupID(20);}
    bool CheckTarget(GameObject *Caller, Actor *Target, int childID){return true;}
    void PushActions(GameObject *Caller, Actor *Target, int childID){}
    ```
- **Measured frequency:** `AssignCommand` / `HasCommand` / `RemoveCommand` appear **16 / 79 / 13** times in Base, **555 / 991 / 328** in BFERF (280 unique command strings; 139 of 514 `CommandScript` definitions have empty/absent `PushActions`), and **860 / 1,835 / 590** in KH (446 unique strings; 356 of 1,217 `CommandScript` definitions have empty/absent `PushActions`, including `FOXEquipBlock` 77x, `FOXCMBLOCK` 75x, `ALARM_DUMMY` 147x).
- **What breaks / is slow:** Pollutes the command registry and `CommandScript` table with hundreds of fake commands; every HUD update evaluates `CheckPossible`/`CheckGroupVisibility` on flag commands; typos in string names silently become permanent false flags; group IDs (`20..29`) collide across mods; **likely** causes command-bar flicker or unintended `CheckTarget` hits if a flag forgets `SetGroupID` or `CheckPossible`.
- **Proposed OpenEmery API:**
  ```cpp
  namespace OEData {
      void SetBool(Actor* obj, const char* key, bool value);
      bool GetBool(Actor* obj, const char* key, bool default_val = false);
      bool HasKey(Actor* obj, const char* key);
      void RemoveKey(Actor* obj, const char* key);
  }
  ```
  Existing `AssignCommand`/`HasCommand`/`RemoveCommand` of unknown or empty commands continue to store flags in `sim::World` so legacy scripts keep working.

### H1.2 Overloading `UserData`, `Energy`, and `Life` as untyped storage
- **Goal:** Store per-object integers/floats such as audio sample IDs, incident IDs, water levels, referenced object IDs, saved property values, or damage thresholds.
- **How they do it now:** `Actor::SetUserData(int)` / `GetUserData()` is the **only** arbitrary per-object storage field in the legacy API, so unrelated systems overwrite each other on the same object:
  - Audio handle (`BFERF/Game/Command/Sirens.script:111`): `v.SetUserData(soundID);`
  - Saved health/smoke duration (`BFERF/Game/Command/Bieberfelde.script:1139`, `Base/Game/Mission/19.script:1054`): `patient.SetUserData(patient.GetLife());` and `vc.SetUserData(vc.GetSmokeLevelDuration());`
  - Foreign-key object ID (`KH/Game/Command/Equipment.script:252`): `p.SetUserData(v.GetID());`
  - Incident link (`BFERF/Game/Command/Bieberfelde.script:1076`): `house.SetUserData(EinsatzID);`
  - Vehicle damage threshold (`Base/Game/Command/LiftWithCrane.script:32`): `if (v.GetEnergy() <= 0.1f * v.GetMaxEnergy() && !v.IsSmoking())`
- **Measured frequency:** `[GS]etUserData`: **7** (3 files) in Base, **266** (34 files) in BFERF, **584** (68 files) in KH. `[GS]etEnergy`: **9** (7 files) in Base, **20** (10 files) in BFERF, **21** (10 files) in KH.
- **What breaks / is slow:** Only one `int` per actor exists — if two subsystems (say, siren sound tracking and incident ownership) touch the same vehicle or person, one silently clobbers the other. There is no `float` or `const char*` storage, forcing truncation or extra dummy objects.
- **Proposed OpenEmery API:**
  ```cpp
  namespace OEData {
      void SetInt(Actor* obj, const char* key, int value);
      int GetInt(Actor* obj, const char* key, int default_val = 0);
      void SetFloat(Actor* obj, const char* key, float value);
      float GetFloat(Actor* obj, const char* key, float default_val = 0.0f);
      void SetString(Actor* obj, const char* key, const char* value);
      bool GetString(Actor* obj, const char* key, char* out, int max_len);
  }
  ```

### H1.3 Object names & prefixes as mutable state and foreign keys (plus missing `SetName`)
- **Goal:** Tag objects with categories, link spawned helper objects back to their owner, or rename objects when state changes.
- **How they do it now:** The original API has `GetName()`, `HasName()`, and `HasNamePrefix()`, **no `SetName()`**. Modders therefore encode state or relational keys (`"<ownerName>_ao"`, `"w_<vehName>"`, `"%i_ziehfix"`, `"FOXCM_CALL_%i"`) into the name passed to `CreateObject`/`CreatePerson`/`CreateVehicle`, or pass `Caller->GetName()` verbatim so owner and helper share a name:
  - `BFERF/Game/Command/Bieberfelde.script:510-511`:
    ```cpp
    snprintf(dummy_nam,30,"w_%s",v.GetName());
    Game::CreateObject("mod:Prototypes/Objects/Misc/empty.e4p",dummy_nam);
    ```
  - `KH/Game/Command/EnterHouse.script:351`: `snprintf(name, 32, "%i_ziehfix", p.GetID());`
  - `KH/Game/Command/FOXDemo.script:185`: `&& !p.HasNamePrefix("F");` (encoding roles in name prefixes).
- **Measured frequency:** `HasName`/`HasNamePrefix`/`GetName`: **528** (33 files) in Base, **1,668** (57 files) in BFERF, **2,359** (79 files) in KH. `snprintf`/`StrCompare`: **6** (2 files) in Base, **436** (48 files) in BFERF, **1,129** (82 files) in KH.
- **What breaks / is slow:** Fixed `char[30..32]` buffers risk truncation; name collisions break lookups (`Game::GetGameObjects(name)` returns all matching objects); renaming an existing object requires destroying and recreating it; every lookup does string formatting + string comparison.
- **Proposed OpenEmery API:**
  ```cpp
  namespace OEData {
      void SetActorRef(Actor* obj, const char* key, int target_id);
      int GetActorRef(Actor* obj, const char* key); // -1 if unset or dead
      void SetName(Actor* obj, const char* name);
  }
  ```

### H1.4 Model children (`SetChildEnabled` / `IsChildEnabled` / `GetChildPosition`) as state checklists and 3D anchors
- **Goal:** Track multi-slot state (equipment racks, water ports, mutual-aid vehicle checklists) or read 3D attachment coordinates defined in the editor without rendering a visible submesh.
- **How they do it now:**
  1. **Boolean checklist slots:** `KH/Game/Command/FOXUTILS.script:485-491` tracks which mutual-aid units have arrived at an event by disabling children `"ELW"`, `"LF1"`, `"LF2"`, `"DLK"` on the call marker; `KH/Game/Command/Equipment.script:218-219` tracks used distributor ports with `"water1"`/`"water2"`.
  2. **Hidden 3D locators:** `GetChildPosition` **likely** requires or is paired with enabling the child first, so scripts briefly toggle it on, read its position, and disable it again (`KH/Game/Command/EnterHouse.script:474-476`, `FOXCallManager.script:3684-3694`):
     ```cpp
     G.SetChildEnabled("pos", true);
     tpos = G.GetChildPosition("pos");
     G.SetChildEnabled("pos", false);
     ```
- **Measured frequency:** `SetChildEnabled`/`IsChildEnabled`/`GetChildPosition`: **4** (2 files) in Base, **230** (32 files) in BFERF, **664** (57 files) in KH.
- **What breaks / is slow:** Couples gameplay state to 3D `.v3o` mesh hierarchy; mutating child visibility sends render/sync updates just to query a coordinate; limited to child names baked into the `.e4p`.
- **Proposed OpenEmery API:**
  ```cpp
  namespace OEEntity {
      bool GetChildPosition(GameObject* obj, const char* child_name, Vector& out_pos, bool include_disabled = true);
  }
  ```
  Combined with `OEData::SetBool` / `SetInt` for non-visual state slots.

### H1.5 `ChangePrototype` / `ChangeModel` for attribute or visual-state changes
- **Goal:** Change a unit's appearance, equipment capability, or role (e.g., volunteer turning into BA firefighter, oil spill turning into absorbed/cleaned oil spill, tent setup/teardown).
- **How they do it now:** Because prototypes bundle model, commands, resistances, and role together and many are not script-mutable or lack variant swaps, scripts replace the entire prototype string dynamically (`KH/Game/Command/Equipment.script:661-662`, `KH/Game/Command/FOXBFEPers.script:144-145`):
  ```cpp
  snprintf(ref2,arleng,"%s%i","Squad",childID);
  Game::GetGameString(ref2,anz2,arleng);
  p.ChangePrototype(anz2);
  ```
- **Measured frequency:** `ChangePrototype`/`ChangeModel`: **3** (1 file) in Base, **23** (5 files) in BFERF, **70** (14 files) in KH.
- **What breaks / is slow:** `ChangePrototype` wipes and replaces the object's command list (forcing `AdjustPerson` / `FOXBFEPers.script:147` to manually save and re-assign runtime flags like `"FOXFussStreifeEnd"`), resets state, and requires authoring duplicate `.e4p` files (`Oelspur.e4p` vs `Oelspurb.e4p`).
- **Proposed OpenEmery API:**
  ```cpp
  namespace OEEntity {
      bool SetModel(GameObject* obj, const char* model_path); // visual swap without resetting commands/data
  }
  namespace OEUnit {
      void SetRoleTraits(Person* p, const char* gear_profile); // resistance, speed, outfit without wiping commands
  }
  ```

### H1.6 Extreme coordinates and `Hide()`/`Show()` for off-map storage and vertical motion
- **Goal:** Store off-map standby units, hide state sync proxies underground, or simulate vertical drops (paratroopers).
- **How they do it now:** `KH/Game/Command/VCmdHospital.script:185` parks its invisible sync vehicle at `z = -400`; `KH/Game/Command/ETHG.script:36` teleports a paratrooper `5000` units up (`p.SetPosition(Vector(pos.x, pos.y, pos.z+5000));`) and spawns an invisible `empty.e4p` `"para"` at `z+50`. Off-map units in BFERF/KH are kept on the map hidden with `Hide()` / `SetFlag(OF_HIDDEN)`.
- **Measured frequency:** `SetPosition` / `Hide` / `Show`: **378** (18 files) in Base, **236** (35 files) in BFERF, **486** (68 files) in KH.
- **What breaks / is slow:** Hidden entities sitting on the map still participate in `GetGameObjects()` scans, spatial indices, or virtual-object overlap checks unless callers remember `!IsHidden() && !IsFlagSet(OF_HIDDEN)` every time; extreme coordinates (`z = -400` or `+5000`) break shadow/culling bounds and camera picking.
- **Proposed OpenEmery API:**
  ```cpp
  namespace OEEntity {
      void SetOffMap(Actor* obj, bool off_map); // excluded from world/collision/range queries while retaining state
      bool IsOffMap(Actor* obj);
  }
  ```

---

## 2. Global state & configuration

### H2.1 Invisible dummy objects as global variables and multiplayer sync proxies
- **Goal:** Hold global mod state, persist timers across commands in Freeplay, and replicate custom state (hospital beds, call indicators) to multiplayer clients.
- **How they do it now:**
  1. **Singleton dummy entities:** `fp_freeplay.script` creates `empty.e4p` objects named `"water_supply_main"` and `"inHouseDummy"` (BFERF: lines 71, 78) or repurposes a hidden civilian `"EINSATZGEBER"` to host global command loops and flags.
  2. **Position-encoded MP sync proxy:** Because CINT global arrays (`int kh_akt[3][2]`, `int OpenCalls[21][10]`) are **likely** not replicated in multiplayer whereas `GameObject` positions are, `KH/Game/Command/VCmdHospital.script:178-187` spawns a hidden `CallInd.e4p` (`"FOXKH"`), encodes **6 integer bed counts** into its `(X, Y)` world coordinates, and calls `SetPosition` **twice** so the MP layer sends a delta:
     ```cpp
     Vector pos = Vector(10* c(kh_akt[0][0]) + 100* c(kh_akt[1][0]) + 1000* c(kh_akt[2][0] + 0.5f),
                         10* c(kh_akt[0][1]) + 100* c(kh_akt[1][1]) + 1000* c(kh_akt[2][1] + 0.5f), -400);
     SyncVehicle.SetPosition(Vector(0,0,0));
     SyncVehicle.SetPosition(pos); // Double for MP??
     ```
- **Measured frequency:** Spawning known dummy prototypes (`empty.e4p`, `unsichtbar.e4p`, `invisible.e4p`, `houselight2.e4p`, `CallInd.e4p`, `pos_maker.e4p`): **0** in Base, **50** (11 files) in BFERF, **49** (20 files) in KH.
- **What breaks / is slow:** Extremely brittle (coordinate rounding, `(0,0,0)` flicker, dummy objects leaking if not deleted); mixes simulation state with world geometry.
- **Proposed OpenEmery API:**
  ```cpp
  namespace OEGlobal {
      void SetInt(const char* key, int value);      // replicated in MP
      int GetInt(const char* key, int default_val = 0);
      void SetFloat(const char* key, float value);
      float GetFloat(const char* key, float default_val = 0.0f);
      void SetBool(const char* key, bool value);
      bool GetBool(const char* key, bool default_val = false);
      void SetString(const char* key, const char* value);
      bool GetString(const char* key, char* out, int max_len);
  }
  ```

### H2.2 Repurposing `VehicleType`s, `Person`s, and `VirtualObject`s as tags and switches
- **Goal:** Categorize custom map objects (fire alarm panels, hose distributors, speed cameras) for fast queries, and dynamically gate road/pedestrian access.
- **How they do it now:**
  - `BFERF/Game/Command/Bieberfelde.script:1771`: Fire-alarm panels (BMA) are built as **Vehicle** prototypes with unused type `VT_THW_FGRR_RL` so `VehicleList bl(VT_THW_FGRR_RL, VT_THW_FGRR_RL)` finds all of them without scanning `Game::GetGameObjects()`.
  - `KH/Game/Command/Equipment.script:217`: Hose distributors (`Kupplung.e4p`) are Vehicles; `fp_freeplay.script:74` makes speed traps `Person`s (`PersonList("Speedtrap")`).
  - `KH/Game/FOXBFEUtilsB.script:66,77`: Gates/bays toggle passability via `fzb.SetVirtualObjectTerrain("Land / no persons")` / `"Freely accessible"`.
- **Measured frequency:** `VirtualObject` queries/mutators (`IsInsideVirtualObject`, `CollectObstaclesOnVirtualObject`, `IsCollidingWithVirtualObject`, `SetVirtualObjectTerrain`): **50** (10 files) in Base, **76** (13 files) in BFERF, **88** (25 files) in KH.
- **What breaks / is slow:** Pollutes `VehicleList` / `PersonList` counts and `Game::Exists*` engine checks (e.g., BMA boxes register as `VT_THW_FGRR_RL` vehicles); terrain string names are locale/editor-dependent.
- **Proposed OpenEmery API:**
  ```cpp
  namespace OEQuery {
      void AddTag(Actor* obj, const char* tag);
      void RemoveTag(Actor* obj, const char* tag);
      bool HasTag(Actor* obj, const char* tag);
      GameObjectList FindByTag(const char* tag, unsigned int actor_mask = 0xFFFFFFFF);
  }
  namespace OEZone {
      void SetPassable(const char* vo_name, unsigned int actor_mask, bool passable);
  }
  ```

### H2.3 `Strings/*.xml` (`Game::GetGameString`) abused as a key-value config database
- **Goal:** Store structured mod config (vehicle prototype lists per station, command lists per unit, speed profiles, turnout delays, fire resistances) outside compiled scripts.
- **How they do it now:** Modders stuff arrays and integers into XML localization strings (`Strings/Command_childs.xml`, `Strings/Bieberfelde.xml`), build keys dynamically with `snprintf`, and parse strings back to numbers with `Math::atoi` / `Math::atof` (`BFERF/Game/Command/Bieberfelde.script:47-53`, `VCmdLights.script:47-52`, `KH/Game/Command/FOXAlarmMenuFIREA.script:19-20`):
  ```cpp
  snprintf(ref2,arleng,"%s%s_%i",nam,"_ac",i);
  Game::GetGameString(ref2,anz2,arleng);
  obj.AssignCommand(anz2);
  ```
- **Measured frequency:** `Game::GetGameString`: **0** in Base, **82** (20 files) in BFERF, **402** (41 files) in KH.
- **What breaks / is slow:** Mixes UI translations with gameplay configuration; no native arrays, ints, or floats (requires `<name>_ac` count keys + loop + `atoi`/`atof`); fixed `char` buffers (`char vehcname[10]` overflow in `BFERF/VCmdLights.script:36,47`).
- **Proposed OpenEmery API:**
  ```cpp
  namespace OEConfig { // reads mod:/Config/*.json or *.xml tables
      int GetInt(const char* path, int default_val = 0);
      float GetFloat(const char* path, float default_val = 0.0f);
      bool GetString(const char* path, char* out, int max_len);
      int GetArrayLength(const char* path);
      bool GetArrayString(const char* path, int index, char* out, int max_len);
  }
  ```

---

## 3. Timers and polling loops

### H3.1 Self-re-executing `PushActionWait` + `PushActionExecuteCommand` loops
- **Goal:** Run periodic background checks (water supply ticks, BMA polling, FMS status, siren position updates, delayed event spawns) — especially in Freeplay, where `MissionScript` timers (`Mission::StartSingleTimer` / `StartIntervalTimer`) are not available (**confirmed**: 356 timer calls in Base's 21 missions vs 0 custom Freeplay timers in Base; BFERF/KH have 16 `Mission::Start*Timer` calls only in `1.script`, their single campaign/tutorial mission).
- **How they do it now:** Scripts spawn an invisible `empty.e4p` (or `CallInd.e4p`) or use an existing object and push `PushActionWait` followed by `PushActionExecuteCommand` targeting the same command name (`BFERF/Game/Command/LZA.script:56-57`, `Wasserlogik.script:104-105`):
  ```cpp
  obj.PushActionWait(ACTION_NEWLIST,0.5);
  obj.PushActionExecuteCommand(ACTION_APPEND,"ZZ_Update",&v,id,false);
  ```
- **Measured frequency:** `PushActionWait`: **62** (15 files) in Base, **648** (59 files) in BFERF, **804** (93 files) in KH. `PushActionExecuteCommand`: **1** (1 file) in Base, **1,088** (74 files) in BFERF, **1,595** (117 files) in KH. Files containing **both** `PushActionWait` and `PushActionExecuteCommand`: **0** in Base, **59** in BFERF, **93** in KH (`165` self-re-executing command names in BFERF, `221` in KH).
- **What breaks / is slow:** Couples background timers to world entities' action queues — calling `ClearActions()` or `ACTION_NEWLIST` on the host object silently kills the daemon; spawning dummy `empty.e4p` objects per timer adds world-entity and path/collision overhead; zero-wait loops (`DummyUpdatePos` without `PushActionWait`) run every single tick.
- **Proposed OpenEmery API:**
  ```cpp
  namespace OETimer {
      int StartOnce(float delay_sec, const char* command, Actor* target = 0, int tag = 0);
      int StartInterval(float interval_sec, const char* command, Actor* target = 0, int tag = 0);
      void Cancel(int timer_id);
      bool IsActive(int timer_id);
  }
  ```

---

## 4. Talking between scripts

### H4.1 `ExecuteCommand` + `childID` packing as cross-script RPC and state machines
- **Goal:** Call functions defined in another `.script` file, pass parameters/state-machine step numbers, and coordinate multi-step sequences.
- **How they do it now:** Because each `.script` file runs in isolation with no `#include` or cross-file symbol sharing, scripts invoke `Game::ExecuteCommand("Cmd", caller, target)` or `PushActionExecuteCommand(..., "Cmd", target, childID, ...)` as RPCs. The single `int childID` parameter is overloaded as step number, enum selector, packed sub-ID (`-subID*10` in `KH/Game/Command/FOXTacMac.script:25,41`), or `soundID` (`BFERF/Game/Command/Sirens.script:108`). Cross-script locks use dummy flag commands (`FOXEquipBlock` 77x, `FOXCMBLOCK` 75x in KH).
- **Measured frequency:** `PushActionExecuteCommand` + `Game::ExecuteCommand`: **1 + 0** in Base, **1,088 + 95** in BFERF, **1,595 + 41** in KH.
- **What breaks / is slow:** Every RPC passes through the CommandScript dispatch pipeline (and `CheckTarget`), lacks type checking or multiple arguments, and collides when two callers queue commands onto the same target's action queue.
- **Proposed OpenEmery API:**
  ```cpp
  namespace OEEvent { // or OEScript
      void Emit(const char* topic, GameObject* sender, Actor* target, const char* payload);
      int Subscribe(const char* topic, const char* handler_command);
      void Unsubscribe(int sub_id);
  }
  ```
  Plus typed key-value arguments via `OEData` or direct `OEImport` (Section 8).

### H4.2 Mutable `CommandScript` singleton fields (`CheckTarget` → `PushActions`) & `CheckPossible` polling
- **Goal:** Pass computed data (target position, ladder flag, move result) from `CheckTarget` into `PushActions`, or run per-frame UI updates without a tick hook.
- **How they do it now:** Every `CommandScript` is a single global instance. Commands store fields computed in `CheckTarget` on `this` and read them in `PushActions` (e.g., `MoveResult` in Base `MoveTo`). Worse, `KH/Game/Command/FOXKHDisplay.script:194-248` puts its 6-digit hospital-bed polling and `SetIcon` mutations directly inside `CheckPossible()` because the engine polls `CheckPossible` every UI refresh while the control desk is selected!
- **Measured frequency:** `CommandScript` definitions with mutable member fields: **28** in Base, **16** in BFERF, **390** in KH (most of KH's are `int position;` in `FOXAlarmMenu*` plus stateful command helpers).
- **What breaks / is slow:** Not re-entrant or multiplayer-safe if two players/units evaluate `CheckTarget` and `PushActions` interleaved; running state-sync polling inside `CheckPossible` only ticks while that unit is selected and breaks if selection changes or multiple units share the command.
- **Proposed OpenEmery API:**
  - Engine guarantee: pass per-invocation context (`OECommandContext`, or atomic `CheckTarget` → `PushActions` per unit, as already noted in [scripts.md](scripts.md#targeting-and-running-a-command)).
  - For periodic UI updates: `OEHud` state bindings + `OETimer` instead of `CheckPossible` polling.

---

## 5. Missing queries

### H5.1 Full-world `GetGameObjects()` scans, linear filters, and manual distance loops
- **Goal:** Find all objects matching a role/prototype/flag/prefix, find the nearest available vehicle/person/house, or pick a random valid target.
- **How they do it now:** Scripts call `Game::GetGameObjects()` (no arguments — returning every object on the map) or `Game::GetActors()` and loop with `HasName`, `HasNamePrefix`, `StrCompare(GetPrototypeName(), ...)`, `HasCommand`, and manual `Distance()` comparisons (`BFERF/Game/Mission/fp_freeplay.script:25-69`, `KH/Game/Command/FOXUTILS.script:79-90`). Type checks cast `Person(Target).IsValid()` or `Vehicle(Target).IsValid()`. Random event pickers loop `while (!valid)` or `rand() % count` over full lists (causing division by zero when lists are empty, [scripts-bferf.md](scripts-bferf.md#how-bferfs-freeplay-works-end-to-end)).
- **Measured frequency:** `Game::GetGameObjects()` (no-arg): **20** (19 files) in Base, **7** (6 files) in BFERF, **10** (9 files) in KH. All `GetGameObjects*()` / `GetActors()`: **189** (31 files) in Base, **246** (34 files) in BFERF, **229** (54 files) in KH. `GetObjectsInRange*()`: **4** in Base, **27** in BFERF, **102** in KH. `Distance`/`DistanceXY`/`Math::dist`: **14** in Base, **18** in BFERF, **112** in KH.
- **What breaks / is slow:** Allocates and copies huge `GameObjectList`s over CINT; O(N) script-loop iterations across thousands of map props; duplicated filtering boilerplate in dozens of files.
- **Proposed OpenEmery API:**
  ```cpp
  namespace OEQuery {
      GameObjectList FindByTag(const char* tag, unsigned int actor_mask = 0xFFFFFFFF);
      GameObjectList FindByPrototype(const char* proto_substring, unsigned int actor_mask = 0xFFFFFFFF);
      GameObjectList FindInRadiusSorted(const Vector& pos, float radius, unsigned int actor_mask = 0xFFFFFFFF, const char* required_tag = 0);
      Actor* FindNearest(const Vector& pos, unsigned int actor_mask, const char* required_tag = 0, float max_radius = -1.0f);
  }
  ```

---

## 6. UI, command-bar, and input hacks

### H6.1 Hijacking the command bar for menus, multi-state buttons, and numeric displays
- **Goal:** Build custom dispatch menus, show vehicle status (available / alarmed / unavailable), display live numeric counters (hospital beds), and force HUD updates.
- **How they do it now:** Because mods cannot add custom HUD widgets or menus in `.script`:
  1. **Buy-menu dispatch desks (`__Leitstand`):** BFERF & KH register fake vehicles (`Leitstelle1_FW`, `Feuerwehr_BF01`, `BFE_ALL`) in `freeplaybase*.xml` so clicking "buy vehicle" acts as a station-spawning or dispatch button.
  2. **Three commands per slot (`position+12345`):** `KH/Game/Command/FOXAlarmMenuFIREA.script:19-74` defines **three** `CommandScript` objects per vehicle (`FOXA_10_10_01`, `_alarm`, `_dis`), reads a slot index from XML (`GetGameString("%s_int")`), sets `SetGroupID(position+12345)` on all three, and swaps which command is assigned/enabled to fake a 3-state button.
  3. **6-digit numeric display out of command icons:** `KH/Game/Command/FOXKHDisplay.script:13-68` splits two coordinates from `SyncVehicle` into 6 digits and calls `SetIcon("FOXA_show_bet_%i", digit)` on 6 dummy `CommandScript` buttons (`FOXKH_1..22`).
  4. **Forced HUD refresh:** `Deselect()` followed by `Select()` (`BFERF/Game/Command/Bieberfelde.script:3830-3855`, `KH/Game/Command/Equipment.script:278-279`) forces the engine to redraw the command bar after `AssignCommand`/`RemoveCommand`.
- **Measured frequency:** `SetGroupID`: **40** in Base, **242** in BFERF, **698** in KH (`275` `position+12345` alarm-menu `CommandScript`s in KH). `SetIcon`/`SetCursor`/`SetPriority`: **113** in Base, **536** in BFERF, **836** in KH. `Deselect`/`Select`: **8** in Base, **18** in BFERF, **28** in KH.
- **What breaks / is slow:** Exhausts command-bar slots and `GroupID` space; requires authoring dozens of `.dds` digit icons and hundreds of boilerplate `CommandScript` classes; dynamic `SetIcon` mutates a shared command object, which breaks if two selected units want different icons; `Deselect`/`Select` causes selection flicker and camera/sound glitches.
- **Proposed OpenEmery API:**
  ```cpp
  namespace OEHud {
      void SetCommandState(GameObject* unit, const char* cmd, const char* icon_override, const char* tooltip, bool enabled);
      void SetCommandBadge(GameObject* unit, const char* cmd, const char* badge_text); // e.g., bed/water count
      void RefreshSelectionHud(GameObject* unit);
      int CreatePanel(const char* panel_id, const char* title);
      void SetPanelItem(int panel_id, const char* item_id, const char* label, const char* icon, const char* callback_cmd, int state);
      void ShowPanel(int panel_id, int player_mp, bool visible);
  }
  ```

### H6.2 Multiplayer-unsafe notifications and modifier-key chords
- **Goal:** Show status messages that work in both singleplayer and multiplayer, and expose secondary command behaviors (e.g., silent arrival without siren, alternate basket entry).
- **How they do it now:** `Game::ShowHelpTextWindow` fails or disrupts in multiplayer, so scripts branch `if (Game::IsMultiplayer()) ScriptInterface::ShowMessageTickerTextForAll(...) else Game::ShowHelpTextWindow(...)` (`BFERF/Game/Command/BFERFhelicopter.script:66-67`, `KH/Game/Command/dummy.script:98-99`). Alternate command modes poll `Input::RCtrlPressed()` / `Input::LShiftPressed()` inside `PushActions` or `CheckPriority` (`BFERF/Game/Command/Bieberfelde.script:144`, `KH/Game/Command/EnterBasket.script:42`).
- **Measured frequency:** `PlayHint`/`ShowHelpTextWindow`/`ShowMessageTicker*`: **399** in Base, **413** in BFERF, **425** in KH. `Input::*Pressed()`: **2** in Base, **31** in BFERF, **140** in KH.
- **What breaks / is slow:** Key states (`Input::*Pressed`) are client-local — reading them directly in `PushActions` desyncs multiplayer unless forwarded in the command invocation; players have no discoverable UI hint for Shift/Ctrl chords.
- **Proposed OpenEmery API:**
  ```cpp
  namespace OEHud {
      void NotifyPlayer(int player_mp, int style, const char* text); // -1 = all players; safe in SP & MP
  }
  namespace OEInput {
      // Captured at command-issue time and forwarded deterministically in sim commands:
      unsigned int GetCommandModifiers(); // bitmask of Shift/Ctrl/Alt at click time
  }
  ```

---

## 7. Sound & lighting hacks

### H7.1 Sound-carrier dummy objects, `UpdatePos` loops, and audio sequencing
- **Goal:** Attach looping 3D sounds (sirens, alarms, protest chants) to moving vehicles or buildings, stop them cleanly when the host dies/hides, and play a second clip after the first finishes.
- **How they do it now:**
  1. **Siren tracking loop:** `BFERF/Game/Command/Sirens.script:97-111,168-179` starts `Audio::PlaySample3D(SoundName, CarPos, true)`, stores `soundID` in `UserData` on both the vehicle and a newly created hidden `empty.e4p` (`HelpingObjekt_Hoppah`), calls `v.AttachSound(soundID)`, and runs a zero-delay self-re-executing `DummyUpdatePos` command on the dummy every tick to call `Audio::UpdatePos(childID, v.GetPosition(), true)` and clean up when `!v.IsValid() || v.IsHidden() || !v.IsBlueLightEnabled()`.
  2. **Audio sequencing by polling:** `BFERF/Game/Command/Bieberfelde.script:11651-11684` (`PlayAlarmSound`) polls `Audio::IsPlaying(SoundID.GetUserData())` every 2 s via `PushActionWait(2.f)` + `PushActionExecuteCommand` to play `zug.wav` after the station gong finishes.
- **Measured frequency:** `Audio::PlaySample3D`/`StopSample`/`UpdatePos`: **46** in Base, **64** in BFERF, **152** in KH.
- **What breaks / is slow:** Zero-wait `DummyUpdatePos` loops hammer the action queue every tick per active emergency vehicle; leaked `soundID`s keep looping forever if the dummy is cleared or `UserData` is overwritten; 2 s polling leaves awkward gaps between sequenced audio clips.
- **Proposed OpenEmery API:**
  ```cpp
  namespace OEAudio {
      int AttachLooping3D(Actor* host, const char* sample_path, float volume = 1.0f); // auto-follows host & auto-stops on hide/destroy/off-map
      void StopAttached(Actor* host, int handle = -1);
      int PlaySequence3D(const Vector& pos, const char* first_sample, const char* second_sample);
      int PlayWithCallback(const char* sample_path, const char* on_finish_cmd, Actor* target = 0, int tag = 0);
  }
  ```

### H7.2 Lights, traffic signals, waypoints, and fake particle markers
- **Goal:** Render 3D dispatch target markers, smoke indicators, flashing alarm strobes, traffic-light gantries, and emergency vehicle speed boosts.
- **How they do it now:**
  - `BFERF/Game/Command/Bieberfelde.script:5018-5023` spawns `houselight2.e4p` at `Game::GetCommandPos()` with `PushActionWait(120)` + `PushActionDeleteOwner` as a temporary glowing dispatch beacon.
  - `KH/Game/Command/FOXCallManager.script:964-969` spawns a dummy `Vehicle` (`CallInd.e4p`), sets `SetSmoking(true)` + `SetSmokeLevelDuration(30.0f)` just to display timed smoke particles.
  - `BFERF/Game/Command/VCmdLights.script:46-53` manually looks up vehicle speed strings in XML and calls `Caller->SetSpeed(...)` on every blue-light toggle.
  - `BFERF/Game/Command/LZA.script:17-75` runs a 3 s polling loop checking `BAB W/O 1/2` vehicles, toggling `EnableSpecialLights`/`EnableBlueLights`, and forcing highway lane changes (`SetObjectPath`).
- **Measured frequency:** `EnableSpecialLights`/`EnableBlueLights`/`EnableBlinker`/`EnableTrafficLight`: **35** in Base, **91** in BFERF, **98** in KH. `houselight2.e4p` spawns: **0** in Base, **8** in BFERF, **2** in KH.
- **What breaks / is slow:** Requires authoring fake `.e4p` vehicles/houses just to borrow a particle emitter or light corona; vehicle speed resets or drifts if another action overwrites `SetSpeed`.
- **Proposed OpenEmery API:**
  ```cpp
  namespace OELight {
      int SpawnBeacon(const Vector& pos, float r, float g, float b, float duration_sec);
      void SetLightChannel(GameObject* obj, const char* channel, bool enabled);
  }
  namespace OEEffect {
      int SpawnParticle(const char* effect_path, const Vector& pos, float duration_sec);
  }
  namespace OEVehicle {
      void SetEmergencySpeedMultiplier(Vehicle* v, float multiplier); // applied automatically while blue lights / response active
  }
  ```

---

## 8. Language, tooling, and engine workarounds

### H8.1 Copy-pasted utility libraries, sharded monoliths, and no `#include`
- **Goal:** Share helper functions and global state across commands without hitting CINT/file limits or duplicating bugs.
- **How they do it now:** EM4 `.script` files have **0** `#include` and **0** `#define` directives across all 3 corpora. Each `.script` compiles/runs in its own namespace/scope, so modders:
  - Copy-paste entire helper classes (`Xmlutil` in **2** BFERF and **7** KH files; `AlarmHelper` in **9** KH files; `FOXAbbauenHelper`, `THHelper`, `FOXCMOBJHelper`, `FoxEquipHelper` in **2** KH files each) and duplicate whole script files (`Game/FOXGF.script` == `Game/Command/FOXGF.script`; `FOXBFE.script`, `FOXUTILS.script`, `FOXTHL.script` duplicated with slight drift between `Game/` and `Game/Command/`).
  - Cram all shared state into huge monoliths (`BFERF/Bieberfelde.script` at 47 KB; `KH/FOXCallManager.script` at 4,992 lines with raw 2D `int` tables `int OpenCalls[21][10]` truncating floats with `Math::ceil`) or shard one file into `FOXBFEUtilsA/B/C/D.script` with identical global variable headers (`Vector eingang; ... int DummyGroup_b = "23";`).
- **What breaks / is slow:** Bug fixes in one copy of `Xmlutil` or `AlarmHelper` silently miss the other 6–8 copies; `Game/` vs `Game/Command/` duplicates diverge; flat `int[21][10]` matrices are brittle and lose precision.
- **Proposed OpenEmery API:**
  - Support `#include` (mod-relative paths) or `OEScript::Import("mod:Scripts/lib/utils.script")` with shared module namespaces, plus `OEGlobal` / `OEData` so scripts do not need 5,000-line monoliths just to share a struct/array.

### H8.2 Workarounds for engine bugs, CINT quirks, and pathfinding gaps
- **Goal:** Prevent vehicles spawning overlapping/stuck, avoid occlusion/MP-timeout freezes, prevent dropped actions, and route vehicles around problematic map areas.
- **How they do it now:**
  - **Engine cvars at load:** Both BFERF and KH `fp_freeplay.script` / `mp_*.script` / `1.script` (**8/4** calls each) execute `System::SetEnv("e4_doocclusion", 0);` and `System::SetEnv("e4_mptimeout", 1500);`.
  - **Spawn unsticking:** `Game::FindFreePosition` (**4** Base, **43** BFERF, **108** KH) is called after `Create*` or wrapped in a dedicated `FOXUnstuck` button (`KH/Game/Command/FOXUTILS.script:1-16`).
  - **Action-queue & `ACTION_INSERT` quirks:** `PushActionWait(ACTION_NEWLIST, 0.1f)` or `0.0f` before real actions (`KH/LADirectionalLights.script:83`, `BFERF/Bieberfelde.script:120`) to avoid engine race/drop bugs; `ACTION_INSERT` calls written in reverse order (`//umgekehrt`, `BFERF/LZA.script:72-73`).
  - **Manual routing workarounds:** `KH/Game/Command/FOXBFEUtilsA.script:158-227` (`AltstadtCheck`, `AutobahnFahrtCheck`) tests `IsInsideVirtualObject(start)` / `goal` and injects hardcoded `FOXP_A_EXIT` / `FOXP_A_ENTRY` / `B10_Exit_%i` `PushActionMove` waypoints because the pathfinder routes poorly across bridges/gates.
  - **Path-string byte indexing:** `BFERF/Game/Command/Sirens.script:86-96` indexes `v.GetPrototypeFileName()[44]` / `[49]` / `[42]` to read a single character from a hardcoded folder path length!
- **Proposed OpenEmery API:**
  ```cpp
  namespace OESpawn {
      GameObject CreateAtFreePos(const char* proto, const char* name, const Vector& hint_pos, float search_radius = 200.0f);
  }
  namespace OENav {
      void AddWaypointHint(const char* from_zone, const char* to_zone, const Vector& via_pos);
  }
  ```
  Plus `OEData` / prototype metadata queries so scripts never slice `GetPrototypeFileName()[44]`.

---

## Summary: top findings ranked by API impact

Ranked by how much a clean OpenEmery API improves engine performance, multiplayer reliability, and mod maintainability (while keeping legacy scripts working via compatibility shims):

1. **Per-object typed key-value storage (`OEData`)** — replaces `AssignCommand`/`HasCommand`/`RemoveCommand` dummy flags (2,905 `HasCommand` calls across corpora; 495 empty `CommandScript`s), `UserData` collisions (857 calls), name-prefix `snprintf` encoding (1,571 `snprintf`/`StrCompare` calls), and `SetChildEnabled` state slots.
2. **Global replicated key-value state (`OEGlobal`)** — replaces invisible `empty.e4p`/`CallInd.e4p` dummy stores and KH's coordinate-encoded `SyncVehicle.SetPosition(0,0,0); SetPosition(pos)` multiplayer sync hack.
3. **Freeplay timers & event bus (`OETimer` / `OEEvent`)** — replaces 152 files of `PushActionWait` + `PushActionExecuteCommand` polling loops (2,684 `PushActionExecuteCommand` calls) and `childID` integer packing.
4. **Indexed spatial & tag queries (`OEQuery`)** — replaces full-world `Game::GetGameObjects()` scans (664 `GetGameObjects*`/`GetActors` calls), `VT_THW_FGRR_RL` fake-vehicle abuse for BMA panels, and O(N) distance loops.
5. **Custom HUD panels, badges & MP-safe notifications (`OEHud` / `OEInput`)** — replaces 275 `FOXA_*` 3-state button hacks, `FOXKHDisplay`'s 6-icon coordinate-encoded counter, `__Leitstand` buy-menu hacks, `Deselect()+Select()` HUD refreshes, and `Input::*Pressed` MP desyncs.
6. **Attached looping 3D audio & sequencing (`OEAudio`)** — replaces `HelpingObjekt_Hoppah` per-tick `DummyUpdatePos` loops and `PlayAlarmSound` 2 s `IsPlaying` polling.
7. **Structured mod config tables (`OEConfig`)** — replaces 484 `Game::GetGameString` + `atoi`/`atof` key-value hacks in `Strings/*.xml`.
8. **Shared script imports (`#include` / `OEScript::Import`)** — eliminates copy-pasted `Xmlutil`/`AlarmHelper`/`FOXUTILS` files and 5,000-line monoliths.
9. **Off-map entities, model swaps & child locators (`OEEntity`)** — replaces `z = -400` / `z+5000` teleports, `ChangePrototype` state wipes, and enable-read-disable `GetChildPosition("pos")` dances.
10. **Spawn-at-free-pos, light/particle helpers & zone passability (`OESpawn`, `OELight`, `OEEffect`, `OEZone`)** — replaces `houselight2.e4p` beacons, `CallInd.e4p` smoke dummies, `FindFreePosition` boilerplate, and raw `SetVirtualObjectTerrain` strings.
