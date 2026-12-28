# Plan: OpenEmery Core, a clean-room script bundle for mods

Status: **plan**, not built. Written 2026-12-16. Research and docs only: nothing was built, run
or written under `reference/`.

**Repository:** a local repository `OpenEmery-Core` beside this one (no remote yet). By
2026-12-21 (`52251a3`) it holds core utils, config tables, lights and siren, vehicle commands,
crew and equipment and water in whole or part; its README lists what is planned. The "Phases"
table below is the original order, not the status. Lights and siren against KH:
[core/specs/lights-siren.md](core/specs/lights-siren.md).

**OpenEmery Core** (working name) is a set of command and utility scripts that mod
developers start from instead of copy-pasting the community frameworks (the `VCmd*` vehicle
commands and the BFE/FOX framework: `FOXBFE*`, `FOXUTILS`, alarm menus, call manager, equipment,
personnel, stations, FMS). It is written for OpenEmery's script APIs, is fast on them, and is
released under a fully open licence that needs no credit.

Sources: [kh-plan.md](kh-plan.md) (especially section 8, the project decisions),
[script-extensions-plan.md](script-extensions-plan.md) (E1-E6), [legacy/mod-hacks.md](legacy/mod-hacks.md)
(the hack survey), [legacy/scripts.md](legacy/scripts.md), [legacy/scripts-bferf.md](legacy/scripts-bferf.md),
[legacy/scripts-base.md](legacy/scripts-base.md), [multiplayer.md](multiplayer.md),
[modding/openemery-api.md](modding/openemery-api.md), [presentation.md](presentation.md) "Lights",
D-089 in [decisions.md](decisions.md) (script sound table). Line counts are from the directory
listing of KH's `Scripts/Game/Command` (2026-12-16, `wc -l`).

## Project decisions (2026-12-16, second round)

These override anything below that disagrees, in particular "Clean-room process" and "Licence".

- **Name:** OpenEmery Core, prefix `OECore`.
- **Licence:** **MIT-0** (not CC0).
- **Writing process, simplified to save tokens:** no separate spec writer, reviewer and
  implementer, and no hidden `reference/`. One writer agent reads the original source,
  understands what it does, and writes its own fresh code that gives the same behaviour.
  It does not copy structure or text. A parity test checks the behaviour. Provenance is
  one line per module (which originals it replaces). The project has permission from the
  creators of the LA mod and of Fuchsburg (which KH is based on), so legal process and
  telling the original authors are not needed.
- **Base-command replacements (module 12):** wanted if worth it; keep it optional and last.
- **KH switching to new command names:** edit KH's prototypes and maps, with a small
  refactoring tool that renames command references in bulk (`tools/`, reads and writes the
  KH folder only when asked, makes a backup). Built: `tools/rename_commands.py`
  (kh-plan.md "Progress").
- **Water, ladder and boat:** go into the bundle (later phases).
- **Language:** the bundle starts in English; KH is fully Czech.
- **No `#include`:** dropped (project decision, 2026-12-16). A mod creator copies the bundle's script
  files into their mod's scripts; nothing is imported. Each command stays a self-contained
  script file, and shared helpers are copied into the scripts that use them.

## Decided (2026-12-16)

- **Feasible and wanted.** KH (the project's bleeding-edge mod) is the first user. KH drops
  compatibility with the original engine. BFERF stays untouched on the legacy path and keeps
  running unchanged.
- **Separate project, not part of the engine.** The bundle is **not shipped with the engine**. It
  has its **own repository and releases** (a zip, and a template mod folder). Most mods in the
  scene are submods of the LA mod and work by copying a base and changing it; Core fits that
  habit: a mod author downloads a release, copies its files into the mod's own folder
  (for example `Scripts/Core/...`), and edits that copy freely. There is no `core:` VFS layer
  and no engine-side bundle loading.
- **Clean-room only.** The bundle is not derived from VCmd, FOX or BFE code or from base-game
  scripts. Several of those files carry "no use without the author's permission" headers
  (`VCmdHospital`, `LADirectionalLights`, `PCmdStretcher`, `Waterswitch`), and KH's permission does not let us
  republish them under a free licence. Process in "Clean-room process".
- **Licence:** fully open, no credit required (recommendation below: CC0 1.0).
- **Built on the OE APIs:** E1-E6 (`OEData`, stores, `OETags`, `OEQuery`, `OETimer`, `OEEvent`),
  the lights switches, the script sound table, multiplayer (server-authoritative, per-player
  functions), and later an HUD API for buttons and panels. Heavy logic goes native in the
  engine where it is a hot path; the bundle keeps commands readable and editable.
- **Game rules (project decision) for anything dispatch-related:** units respond only when the player
  dispatches them, never on their own. The game loop stays as it is. Callouts are only ever
  added or improved. Player text is Czech and/or English, in string tables, not in code; code,
  identifiers, comments and file names are 100% English.

## 1. Goals and non-goals

**Goals**
1. A mod author gets working, documented, multiplayer-safe building blocks: sirens and lights,
   vehicle commands, crew and equipment, stations, dispatch and callouts, hospitals, police.
2. Each block is small files with a clear split between **config you edit** and **core you
   should not need to edit** (section 2), so a mod's edited copy stays easy to upgrade.
3. Faster than the scripts it replaces (budgets in section 5) because it uses `OEData`,
   `OETags`, `OEQuery`, `OETimer` and `OEEvent` instead of polling, name scans and dummy flags.
4. Free to copy, change and publish without credit, so no mod is stuck on a licence question.
5. KH can adopt it module by module and stays playable after each.

**Non-goals**
- Not a replacement for the base game's own scripts at first: every player owns them. An
  **optional late phase** writes open replacements of base commands so a mod can run without
  depending on any original script (module 12, wanted or not: open question).
- Not engine code. Anything that must be native (a hot path, determinism, replication) is built
  in the engine as a generic feature (`OEConfig`, an HUD API, `#include`) usable by any mod, and
  the bundle only calls it.
- Not compatible with the original engine. A mod that must still run in the original keeps
  its legacy scripts (BFERF does).
- Not a game-design change: no automatic dispatch, no removed callouts, same loop pace by
  default (the game rules above).
- Does not touch BFERF, base game files or `reference/`.

## 2. Layout, distribution, import and upgrades

### What the engine must offer (generic features, not bundle-specific)

| Engine feature | Why | Status |
|---|---|---|
| `#include "mod:Scripts/Core/..."` and relative includes | split the bundle into small files; today the preprocessor **skips every `#` line** (`src/script/src/legacy_preprocess.cpp`, kh-plan section 5), and no corpus uses `#include` or `#define` | **not built**; kh-plan section 5 recommends option A. Needed by phase 0 |
| `OE::HasFeature(const char* name)` | capability check for the engine features the bundle uses (`"OEData"`, `"OETimer"`, `"OEEvent"`, `"OEConfig"`, `"OEHud"`, `"include"`) | built (D-183); it answers for namespaces and functions, not `"include"` |
| `OEConfig` read-only tables | typed settings and tables without the `GetGameString` + `atoi` abuse (module 2) | **not built**; design in module 2 |
| An HUD API (`OEHud`) | buttons with state, badges, panels, numeric displays (module 11) | **not built**, not designed |
| A script test runner for a folder outside the repo | bundle tests live in the bundle's repo (section 5) | **not built**; small (`oe-tool` subcommand) |

The include rules (to be written into docs/sim.md or a new docs/script-include.md when built):
textual, in order, once per script file (an implicit "pragma once" per script), paths relative to
the including file or `mod:`-rooted, a cycle check, and a line map so an error points at the
included file and line. It is on by path: a script without `#include` loads exactly as today,
and BFERF contains none. Included text goes through the same `object` rewrite and constructor
insertion as the including script (kh-plan section 5, option A). **Known cost:** every script
that includes a helper holds its own copy in its own namespace; keep the shared helper layer
small and mostly native calls, and measure load time (budget in section 5).

### The bundle's repository

```
openemery-core/                 own repo, own releases (zip + template mod folder)
  LICENSE                       CC0 1.0 (or MIT-0, see "Licence")
  README.md                     what it is, how to copy it into a mod
  VERSION                       semver, one line
  CHANGELOG.md                  every release: added / changed / removed, "edit-files touched" marked
  UPGRADING.md                  step by step: how a mod moves to a newer release
  Scripts/Core/
    config/                     EDIT HERE: tables and constants a mod is expected to change
      core_settings.script      the settings table (one line per value, each with its meaning)
    core/                       DO NOT EDIT: logic. One module per folder, small files
      util/  lights/  vehicle/  crew/  personnel/  station/  dispatch/  hospital/  police/  hud/
    ext/                        EDIT HERE: empty hook files a mod fills in (extension points)
  Strings/core_en.xml, core_cs.xml     player text (keys prefixed core.)
  Config/                       data tables (vehicle catalogue, shift times, call templates): EDIT HERE
  tests/                        script tests run by the engine's runner
  docs/                         one page per module, "old way -> new way"
```

**Naming:** every command object, global and data key the bundle owns starts with `OECore`
(objects, functions: `OECoreSiren`, `OECore::Lights::Blue`) or `core.` (data keys, string keys,
config keys), so it never collides with a mod's own names or with the VCmd/FOX names. The
bundle never reuses a VCmd/FOX/BFE name (clean-room; also avoids the case-insensitive collision
problem of scripts.md).

### Edit here versus do not edit (keeps local edits small)

Mods copy and change the bundle, so the layout is built for that:
1. **Config before code.** Every number, name list and switch a mod would plausibly change is in
   `config/` or `Config/` (vehicle catalogue, shift hours, call limits, bed counts, ranges,
   speeds, sample names, which module is on). The 20 magic numbers kh-plan S6 found (`Fahrzeuge`,
   `CallLimit`, `maxdif`, 30x clock, ...) become settings with the current values as defaults.
2. **Extension points before edits.** Each module documents named hooks (a function in `ext/`
   called at a fixed point, or an `OEEvent` the module raises: `core.dispatch.alarmed`). A mod
   adds behaviour there instead of editing logic. An empty hook file is never changed by an
   upgrade.
3. **Small files, one idea each,** stable order of functions, no file over about 400 lines
   (the originals reach 4,991: `FOXCallManager`), so a three-way merge or a plain diff of a
   release against a mod's copy stays readable.
4. **No hidden coupling:** a module talks to others only through documented functions, data
   keys and events (never through shared globals or "keep in sync" constants).
5. **Header in each file:** `// OECore <module>/<file> v<semver> (do not edit | edit here)` plus the
   SPDX line. A mod's copy shows what is untouched.

### Upgrading a mod to a newer release

1. Read `CHANGELOG.md`: each entry says Added, Changed (behaviour), Removed, and **which edit-here
   files changed**. Breaking changes only in major versions.
2. Diff the new release's `core/` folder against the mod's copy of it. Untouched files are
   replaced wholesale. A file the mod edited is merged by hand from the diff (small files make
   this short).
3. `config/` and `Config/` are merged by key: new keys are added with their default, removed keys
   are listed in the changelog. A helper `tools/core_upgrade.py` (in the bundle repo; plain
   Python, reads two folders, prints "unchanged / replace / merge" per file by comparing with the
   release's `MANIFEST.sha256`) does steps 2-3 report-only; it never writes.
4. Run the bundle's script tests against the mod's folder (the runner takes a folder), then the
   mod's own tests.
5. Mods that heavily edited a module can pin it: `UPGRADING.md` explains how to keep one module at
   an older version while taking others, which works because modules talk only through the
   documented surface.

### Versioning and stability promises

- Semver for the bundle. `OECore::Version()` returns the numbers; `OECore::HasModule("lights")`
  tells which modules a mod's copy contains (a mod may ship only some).
- **Stable within a major version:** documented command names (`OECore*`), documented functions,
  `core.` data keys and string keys documented as public, event names, config keys and their
  meaning, and the folder split above. **Not stable:** anything in `core/` without a doc entry,
  keys starting `core.internal.`, file names of `core/` files other than modules' entry files.
- Engine features: the bundle checks `OE::HasFeature` at load (in `OECore::Init`) and logs one
  clear message per missing feature, then disables only the modules that need it, rather than
  failing at the first call. A release states the engine version it needs.
- Deprecation: a function or key is deprecated for one minor release (logs once) before removal
  in the next major.

## 3. Modules

For each: purpose, public surface (names are proposals), engine features needed, what it
replaces in KH (file names with lines from the listing), size estimate (script lines, bundle
side, excluding tests, strings and docs). The engine-side work (C++) is named where it exists.
"Replaces" is a pointer for the **spec writers**, who may read those files; implementers may
not (see process).

Engine order of E-features: E1 (built), E2, E4, E3, E5, E6.

### 1. Core utils

- **Purpose:** the small shared layer: logging with levels and one debug switch, safe random
  pick, safe spawn at a free position, prototype swap helper, string-table text with arguments,
  player lookup, constant checks. Everything else uses it, so it stays tiny and mostly thin wrappers
  over native calls.
- **Public:** `OECore::Init()`, `OECore::Version()`, `OECore::HasModule(name)`, `OECore::Log(level, ...)`,
  `OECore::Debug` (setting, default off), `OECore::RandomOf(list)` (count 0 safe),
  `OECore::SpawnFree(proto, name, hint, radius)`, `OECore::SwapPrototype(obj, proto)` (data and
  tags survive a swap in OE, so it is a one-liner plus logging), `OECore::Text(key)` and
  `OECore::TextFormat(key, ...)`, `OECore::Player()` (the issuing player).
- **Needs:** E1; `OE::HasFeature`; `#include`.
- **Replaces:** `FOXUTILS` (1,041: a mixed file of small commands and helper classes),
  `FOXCMUtils` (409), the helper layers inside `FOXBFEUtilsA-D` (3,603 lines in total, one
  file cut in four, shared across modules below), and the copies of `Xmlutil` (7 in KH),
  `AlarmHelper` (9), `THHelper`, `FOXCMOBJHelper`, `FoxEquipHelper` (kh-plan section 5).
- **Size:** about 900 lines.

### 2. Config tables (does it need `OEConfig`? Yes, a small one)

- **Today:** `Game::GetGameString` is a key-value database (304 calls in dispatch, 402 in KH);
  values are strings parsed with `atoi`, built with `snprintf` into fixed buffers, names of
  lists are comma-separated text (mod-hacks H2.3). Untyped, unvalidated, slow to parse in CINT, and the
  same value is "synced" by comment in several files.
- **Proposal (engine feature `OEConfig`):** read-only, typed, layered tables loaded natively from
  data files at load, with mod files overriding by key (as mod files override base files). Not
  a command, no sim writes, so it is static data replicated like the object table. Script side:
  `OEConfig::GetInt(key, def)`, `GetFloat`, `GetBool`, `GetString`, and tables:
  `OEConfig::Rows(table)`, `OEConfig::Row(table, index)`, `OEConfig::Field(table, row, column)`,
  `OEConfig::FindRow(table, key)`. Parse errors and unknown keys log once and return the
  default (performance.md rule). Debug HUD panel lists tables and the file each value came from.
- **File format:** the same sidecar format that the lights step 8 and tags-from-data need
  (script-extensions-plan open question; presentation.md "Lights" step 8 plans TOML). One
  format decision for three features.
- **Without it (fallback):** a script-only `OECore::Config` over game strings, slower and
  untyped, usable in phase 2 only if `OEConfig` is late. Not recommended beyond that.
- **Needs:** E1 (for override data), the sidecar format decision.
- **Replaces:** the `GetGameString` + `atoi` configuration in `FOXBFE`, `FOXPersonal`,
  `FOXCallManager`, `VCmdHospital`; the "keep in sync" constants (`Fahrzeuge`, `CallLimit`,
  `maxdif`). The vehicle catalogue (94 names, `Fahrzeuge` in two files) becomes one table.
- **Size:** about 400 script lines plus about 700 lines of C++ (engine, not bundle).

### 3. Vehicle lights and siren (first module)

- **Purpose:** blue lights, hazard lights, rear warning bar, siren and the emergency speed
  rule. The engine already has the switches (`cmd::SetLight` groups blue, head, brake, special,
  blinker, work, searchlight; sim.md "Lights of vehicles and objects") and the sound table
  (D-089: scripts' sounds are sim state, `v.AttachSound`). So the module is mostly policy
  and buttons.
- **Public:** commands `OECoreBlueLights`, `OECoreSiren`, `OECoreHazard`, `OECoreRearWarning`
  (on/off pairs as one button with a state); functions `OECore::Lights::Blue(v, on)`,
  `Siren(v, on)`, `IsSirenOn(v)`, `Hazard(v, on)`, `RearWarning(v, on)`. State in `OEData`
  (`core.siren`, `core.blue`), not in dummy commands or `UserData` (kh-plan S7 "siren id in
  UserData"). Settings: siren sample per vehicle class (table), civil and emergency speed per
  class (table), whether blue lights imply siren.
- **Rules (project decision):** only the mod's siren is heard, no built-in siren beside it (D-089);
  siren off on arrival or when the vehicle stops; slow down and siren off near the destination
  (behaviour.md, listed as wanted).
- **No helper object, no `UpdatePos` loop:** the sound is attached to the vehicle (the sound
  table follows the object). Stop-on-stop: with E6 by `Arrived` and a stopped vehicle event, with
  E5 by one timer per active siren; **before either exists** one 2 s check inside a core-internal
  function, replaced later without changing the public surface. Measure whether the check is needed at all
  (kh-plan section 3: the engine can stop the sample when the vehicle stops or is hidden).
- **Needs:** E1 (built), the light switches and sound table (built); E5/E6 as upgrade;
  `#include`. An engine-native emergency speed multiplier (mod-hacks H7.2 `OEVehicle`) is
  proposed, not required.
- **Replaces:** `Sirens.SCRIPT` (330 lines, with its uninitialised `mSirTest`), `VCmdLights`
  (109), `LADirectionalLights` (rear warning bar, author-restricted), the siren stop in
  `move.script`, the `DUMMYHasSiren` / `DummyHasSiren` pair, the helper objects and 2 s loops
  (H7.1).
- **Size:** about 600 lines.

### 4. Vehicle commands

- **Purpose:** put a vehicle in service (start), crew mount and dismount, upgrade or downgrade
  variant, raise or lower the light mast, change outfit (breathing apparatus, chemical suit).
- **Public:** commands `OECoreStart`, `OECoreMount`, `OECoreUpgrade`, `OECoreMast`,
  `OECoreChangeOutfit`; functions `OECore::Vehicle::PutInService(v)`, `Mount(v)`, `Dismount(v)`.
  Vehicle role and capability (has BA, has mast, variant chain) are `OEData` and tags, set from the
  catalogue table in config, not from ~85 flag commands.
- **Needs:** E1, E3 (tags), E5 (waits), E4 (nearest crew); config (module 2).
- **Replaces:** `VCmdStart` (429), `VCmdMount` (90, broken or dead in BFERF), `VCmdUpgrade` (98),
  `VCmdLichtmast` (189), `VCmdChange` (1,138). `VCmdStreife` (221) goes to module 10.
- **Size:** about 1,800 lines.

### 5. Crew and equipment

- **Purpose:** who rides where, who carries what, taking and putting back equipment, equipment use
  (hoses, portable pump, chainsaw, shears, e-case), per-person carrying state.
- **Public:** `OECore::Equip::Give(person, item)`, `Take`, `Has`, `Carried(person)`; commands
  `OECoreEquip*` (menu of the equipment a unit has); item catalogue in a config table; carried
  items in `OEData`, never a flag command per item.
- **Needs:** E1, E3, E4, E5; the engine's equipment (S-series, built).
- **Replaces:** `FOXEquip` (1,996), `FOXEquipUse` (729), `FOXEquipTS` (455), `FOXEquipDummy`
  (95), `FOXEquipPol` (120), KH's empty `GetAxe`/`GetEmcase`/`GetExtinguisher`/`GetFirehose`/
  `GetShears` and `Equipment.script`; the 77 `FOXEquipBlock` flag uses.
- **Size:** about 3,000 lines.

### 6. Personnel

- **Purpose:** the people of a station: roster, roles (emergency doctor, paramedic, first aider,
  breathing-apparatus wearer, commander), day and night shifts, spare crew, filling a vehicle's
  seats when it is alarmed.
- **Public:** `OECore::Crew::Fill(vehicle)`, `Roster(station)`, `Role(person)`, shift settings;
  roles as data, not 85 `ICH_BIN_*` flag commands.
- **Needs:** E1, E2 (global shift state), E3, E5 (shift change by game time, so pause and
  speed buttons apply); config.
- **Replaces:** `FOXPersonal` (737), `FOXBFEPers` (391), the crew pass of `FOXBFE`'s 10 s loop
  (a station x 94 vehicle name scan), role swaps by prototype change.
- **Size:** about 1,100 lines.

### 7. Stations and FMS

- **Purpose:** the station registry (stations, their vehicles and parking, exit lights), the
  radio status codes (the FMS, German status messaging 1-9) as data and events, the free-play
  start that spawns every station's vehicles (sim.md "Free play start"), and the clock and loop
  that run the day.
- **The loop:** stays as it is (project decision): same 1 s pace, same clock factor, as defaults in
  settings; it becomes an `OETimer::Every` on the server with a documented extension point. The
  pass over vehicles touches only stations whose crew changed (kh-plan section 3).
- **Public:** `OECore::Station::Find(id)`, `Vehicles(station)`, `Status(vehicle)`,
  `SetStatus(vehicle, code)`; event `core.status_changed`; the settings for loop pace and
  clock factor.
- **Needs:** E1, E2, E3, E4, E5, E6; config.
- **Replaces:** `FOXBFE` (2,491; the master loop `TenSecondGameLoop`, status codes, vehicle name
  chains), `FOXBFEINIT` (837), `FOXSpawn` (1,016), `FOXGF` (655), `FOXTHL` (999),
  `FOXGSteuerung` (188), `FOXExtern` (235), `wachampel` (station exit light).
- **Size:** about 2,200 lines.

### 8. Dispatch, alarm and callout framework (the largest)

- **Purpose:** callouts (incidents), the call board, the alarm menu, alarm chains (several vehicles
  for one call), call states, call abort, and the generator. Data-driven: a callout template is a
  config row (name, trigger, location rule by tag, required units, end condition), so
  **callouts can only be added or improved** (project decision), not removed, and existing ones keep
  their behaviour.
- **Rule:** nothing in this module sends a unit anywhere by itself. A unit moves because a player
  dispatched it (alarm button, order). A test enforces it (section 5).
- **Public:** `OECore::Dispatch::OpenCall(template, place)`, `CloseCall(call)`, `Calls()`,
  `Assign(call, vehicle)`, `Eta(call, vehicle)` (from `OEQuery::DrivingTime`), `NearestFree(call)`;
  events `core.call_opened`, `core.call_assigned`, `core.call_closed`; commands for the alarm
  menu. Call state in the global store (E2) **keyed by id, with no fixed row count** (the 21 and
  the 94 of the original arrays are accidents; kept as default settings only).
- **Native part (engine):** a **call board** structure in the sim (open calls, assigned units,
  states, ETAs; commands `cmd::OpenCall` and friends, replicated), if `OEData` keys prove too
  slow or awkward for the board and the HUD; decide after the data-model session. The alarm
  menu's per-call lists and ETA ranking are the hot path (`NearestByRoad` is E4).
- **Needs:** E1, E2, E3, E4, E5, E6; config; module 7; the HUD API for the menu's states
  (interim: the legacy 3-state button trick, hidden behind `OECore::Ui`, module 11).
- **Replaces:** `FOXCallManager` (4,991), `FOXBFEEinsatz` (1,104), `FOXDemo` (402),
  `FOXEinsatzAbbruch` (191), the alarm menus `FOXAlarmMenuFIREA` (431), `FIREB` (466), `POL`
  (799), `RDA` (522), `RDB` (641): about 9,500 lines in all, and the global arrays `OpenCalls`,
  `Calls`, `AlarmChain`.
- **Size:** about 6,500 lines, in three sessions (data model and call board; callout templates and
  generator; alarm menus).

### 9. Hospital and beds

- **Purpose:** hospitals with wards and bed counts, choosing a hospital for a transported patient,
  transfer when full, the bed display.
- **Public:** `OECore::Hospital::Beds(h, ward)`, `Reserve`, `Release`, `Choose(patient)`;
  event `core.beds_changed`; hospitals and wards and capacities (KH defaults 12/8/15 and 5/0/8)
  from the config table. No player limit, no coordinate encoding (kh-plan: 4-slot sync vehicle).
- **Needs:** E1, E2, E6; the HUD API for a good display.
- **Replaces:** `VCmdHospital` (1,426; author-restricted), `FOXKHDisplay` (194),
  `PCmdStretcher`, `GetPatient`, `Sichtung`, `heal`, `Evacuate`: about 2,400 lines in the survey.
- **Size:** about 1,300 lines.

### 10. Police and traffic

- **Purpose:** patrols, arrest, traffic control (checkpoints, diversion, road blocks), pursuits,
  police dogs, motorway signals.
- **Public:** commands `OECoreArrest`, `OECoreChase` (on `OEPolice` pursuits, docs/sim.md
  "Pursuits", instead of a hand-made chase), `OECoreCheckpoint`, `OECoreDiversion`, `OECorePatrol`.
- **Needs:** E1, E4, E5, E6; `OEPolice` (built).
- **Replaces:** `FOXPOL` (601), `FOXPuma` (575), `FOXEquipPol` (120, shared with module 5),
  `VCmdStreife` (221), `FOXAutobahn` (92), `arrest`, `arrest2`, `Verkehrskontrolle`, `SendDog`,
  `CallDog`, `hund`, `PCmdUmleitung`, `LZA`: about 3,600 lines in the survey.
- **Size:** about 1,700 lines.

### 11. HUD buttons (needs an HUD API)

- **Purpose:** multi-state buttons, badges, numeric displays and panels, written against an
  engine HUD API (`OEHud`) instead of the command-bar tricks (275 vehicle slots x 3 command objects
  swapped with `SetGroupID(position + 12345)`, `Deselect()`+`Select()` redraws, 6-icon displays
  inside `CheckPossible`: mod-hacks H6.1).
- **Until the API exists:** modules 8 and 9 reach the UI only through `OECore::Ui` (a thin
  layer in `core/hud/`) that does the legacy trick in one place; when `OEHud` lands, only this
  layer changes. Do not rewrite the buttons in the meantime (kh-plan step 8).
- **Public:** `OECore::Ui::StateButton(...)`, `Badge(...)`, `Number(...)` (names depend on the
  HUD API design, which does not exist yet).
- **Needs:** `OEHud` (engine; high and large); E2 (per-player), E6.
- **Replaces:** the button code spread over `FOXAlarmMenu*`, `FOXKHDisplay`, `FOXCM*`
  (836 `SetIcon`/`SetCursor`/`SetPriority`, 698 `SetGroupID` in KH).
- **Size:** about 700 lines, after the API.

### 12. Optional: base-command replacements

- **Purpose:** open implementations of base commands (move, enter car, extinguish, ...) so a mod
  can run without any original script. About 125 base scripts exist; most are 50-200 lines.
- **Not scheduled** until the maintainers want it (open question). Specs would come from
  [legacy/scripts-base.md](legacy/scripts-base.md); the same process; each command is a separate
  optional file so a mod takes only what it needs.
- **Size:** about 10,000 lines (rough: 100 commands x 100 lines); not estimated further.

Not in the list, candidates for later: water supply and pumps (`Wasserlogik`, `Waterswitch`,
`WaterSupplyFreeplay`), ladders and boats (`FOXDLK` 1,443, `FOXBoat` 371, `Ship*`), event and
mission glue. KH's technical, water and equipment group is 11,900 lines (kh-plan); decide after
module 5.

### Summary

| # | Module | Phase | Size (script lines) | KH lines replaced (listing) |
|---|---|---|---:|---:|
| 1 | Core utils | 0-2 | ~900 | ~5,000 (shared across modules) |
| 2 | Config tables (+ `OEConfig`) | 2 | ~400 (+700 C++) | spread |
| 3 | Lights and siren | 1 | ~600 | ~440 |
| 4 | Vehicle commands | 3 | ~1,800 | ~1,950 |
| 5 | Crew and equipment | 4 | ~3,000 | ~3,400 |
| 6 | Personnel | 4 | ~1,100 | ~1,100 |
| 7 | Stations and FMS | 5 | ~2,200 | ~6,400 |
| 8 | Dispatch, alarm, callouts | 6 (three sessions) | ~6,500 | ~9,500 |
| 9 | Hospital and beds | 7 | ~1,300 | ~2,400 |
| 10 | Police and traffic | 8 | ~1,700 | ~3,600 |
| 11 | HUD buttons | 9 | ~700 | spread |
| 12 | Base-command replacements (optional) | 10 | ~10,000 | n/a |

Modules 1-11 sum to about 20,200 lines against the 33,400 lines of KH's `FOX*`, `VCmd*` and `Sirens`
files; the smaller number comes from data tables instead of code, events instead of polling and
no duplicate copies. These are estimates, not measurements.

## 4. Phases

Each phase is **one implementation session**, preceded by its **spec session** (specs only read,
so they can be written ahead, in parallel, long before the E-features they depend on land).
After each phase KH switches the matching commands in KH's own repository (`main`, project
decision) and stays playable: its old scripts for that module are removed only after the parity
tests pass (git history is the backup).

| Phase | Content | Prerequisites |
|---|---|---|
| **0** | Specs and process: the clean-room process written to `docs/core/clean-room.md`, spec template, provenance tooling, **specs for modules 1 and 3**; engine: `#include` (generic), `OE::HasFeature`, the script test runner for an outside folder; bundle repo created with licence, layout and CI; measure the KH baseline (script time per tick and per script file, kh-plan section 3) | E1 (built) |
| **1** | **Lights and siren** as the proof: the module in the bundle repo, copied into KH's `Scripts/Core/`, KH's blue-light, siren and rear-bar commands switched to it (KH's prototypes name the new commands, or an alias table in KH maps old names to new ones; the alias is KH data, not bundle code) | phase 0 |
| **2** | Core utils (full) and config tables with `OEConfig` (engine session first, then the bundle part); KH's duplicate helpers replaced | phase 0; E2 helps (global settings); sidecar format decision |
| **3** | Vehicle commands | phase 2; E3 and E5 |
| **4** | Personnel, then crew and equipment (two sessions) | phase 3; E1-E5 |
| **5** | Stations and FMS, including the loop on `OETimer` | phase 4; E2-E6 |
| **6** | Dispatch, alarm, callouts (three sessions: data model and call board, templates and generator, alarm menus). New callouts from kh-plan section 6 come after parity | phase 5; E4-E6; engine call board decision |
| **7** | Hospital and beds | phase 6; E2, E6 |
| **8** | Police and traffic | phase 6; E4-E6; `OEPolice` |
| **9** | HUD buttons | an HUD API design and build (not planned yet) |
| **10** | Optional base-command replacements | maintainers' decision |

Phases 1 and 2 can run now or soon (E1 is built); the rest follow the engine order E2, E4, E3,
E5, E6, so the plan lines up with the engine work and nothing in a module waits for a feature
that is not scheduled. Phases 7 and 8 are independent of each other.

## 5. Quality bar

**Tests (per module, in the bundle repo, `tests/`):**
- Script tests run by the engine's runner against the bundle folder: each public command and
  function, the config defaults, error cases (null object, missing key, empty list) giving the
  default and a logged message, no crash on bad input (performance.md).
- Game-data tests (skip without `OE_GAME_DIR`, and without `OE_CORE_DIR` in the engine's own tests)
  that run on KH or BFERF data: a vehicle with the module does the same observable thing
  (same lights, same sample, same orders, same data) as the old scripts. **Parity tests** run the
  old KH scripts as a black box (running them is not reading them) and the new module on the same
  seed and compare the observable result, as kh-plan section 7 does for its steps.
- Rule tests: a test that no unit receives an order without a dispatch by a player (project
  rule); a test that `CheckPossible` and `CheckTarget` write nothing.
- Engine-side: the engine's `tests/script` keeps a thin job that points at a pinned bundle
  release through `OE_CORE_DIR` and checks the engine still runs it; BFERF's unchanged-run tests
  stay as the guard for every engine change this plan causes.

**Performance budgets** (Release, KH freeplay, `oe-sim bench`; targets until the baseline is
measured in phase 0, then fixed in docs/performance.md per module):
- No module runs script work that grows with the number of objects on the map: lookups are O(result)
  (tags, queries), per-tick work only for active things (a timer per active siren, not a loop per
  vehicle).
- Each module costs at most half of the time of the scripts it replaces for the same scene, and
  idle (nothing active) costs 0 script calls per tick except one loop for the station pass.
- Zero zero-wait loops (`PushActionWait(0.0)`), no `Game::GetGameObjects()` without a filter, no
  per-second log line.
- Loading all included files of a module: target under 50 ms (the include cost, section 2).
- A script-time counter per module (debug HUD panel "Core") is part of phase 0 or 1.

**Multiplayer-safety rules** (checked by a lint script, `tools/core_lint.py`, in the bundle repo):
- The server is authoritative: game state is in `OEData` (global or player scope, E2), never in CINT
  globals or arrays; CINT globals only for constants and caches that can be rebuilt (kh-plan S3).
- `CheckPossible` and `CheckTarget` only read (no counting, no mutation, kh-plan S9).
- No `Input::*Pressed()` in game logic (client-local); key chords wait for the input API or become two
  explicit buttons (S8).
- Per-player functions: every function that reads or writes per-player state takes the player id
  (`OECore::Player()` gives the issuer); no "there is one player" and no player limits (4, 63).
- Everything a client must show is replicated state (keys not marked private), and no module relies on
  `Game::IsMultiplayer()` being true or false.
- Timers and event callbacks run on the server only (E5/E6).
- Player text through string keys only, keys prefixed `core.`, Czech and English tables; the
  lint fails on a hard-coded player-facing string.
- A per-player message function does not exist yet (multiplayer.md: hint windows and the
  navigator state are not yet per player); modules use `OECore::Ui` so the call site is one place.

**Docs for modders** (in the bundle repo `docs/`, and linked from `docs/modding/` here when a
release exists): one page per module with what it does, the public surface, the settings table,
the extension points, and "old way -> new way" pairs taken from mod-hacks; plus a
"Start from the template" and an "Upgrading" page (section 2). The engine-side features
(`#include`, `OE::HasFeature`, `OEConfig`) are documented in [modding/openemery-api.md](modding/openemery-api.md).
This repo's docs describe the project (this plan, the clean-room process, the specs); the bundle
repo holds the shipped docs.

## Clean-room process

Goal: nothing in the bundle is a copy or a close paraphrase of code (or comments, texts, structure)
of VCmd, FOX, BFE or base-game scripts. Ideas, observable behaviour and interface facts are free
(copyright does not cover them); expression is not. This is a working discipline, not legal advice;
the maintainers may want a lawyer's look before the first release.

**Roles.** A session (an agent or a contributor) holds one role per module.

| Role | May read | May not read | Produces |
|---|---|---|---|
| **Spec writer** | the original scripts (reference mods, base game), the legacy docs, game and mod data, may run the original in the viewer and the parity harness | the bundle's code (for the module being specified) | `docs/core/specs/<module>.md` |
| **Spec reviewer** | the spec; the originals only to spot-check | must not be the writer or the implementer of that module | review notes, "cleared" or "return" |
| **Implementer** | cleared specs, the OE API docs (`docs/modding/`, `api/openemery/`, `docs/sim.md`, `docs/legacy/script-api.md` for call signatures), engine tests and engine source, bundle code | **every file under `reference/`**, the legacy docs `docs/legacy/scripts*.md` and `mod-hacks.md`, KH's and BFERF's scripts in any place (including copies in other folders, other worktrees, chat logs) | module code, unit tests from the spec |
| **Parity tester** | may run the original (as a black box); reads results and behaviour | the implementer's reasoning is not needed | parity tests that compare observable results |

Implementers work in a **fresh worktree**, which has no `reference/` folder (it is gitignored), so
the separation is physical and not only a rule. The brief for an implementer lists the forbidden
paths and the allowed ones. An implementer who sees original code by accident stops, says so
in the provenance record and a different session continues the module.

**What a spec contains** (template in `docs/core/specs/_template.md`, written in phase 0):
1. Purpose and the player-visible behaviour, as the player sees it: what a button does, what
   happens in what order, what the player hears and sees.
2. Inputs and outputs in the engine's terms: which events occur, which orders are given, which data
   the thing reads and leaves behind. Observable timing as numbers with units where they affect play.
3. Calibrated numbers (ranges, delays, speeds, counts) as a table of facts with how they were
   observed ("measured in the viewer", "read from the data", "play observation"), never as code.
4. Edge cases and failure behaviour (deleted object, no crew, full hospital).
5. Which facts are **interface facts** that must match to work with existing mod data: command
   names a prototype lists, string keys, prototype names, animation names, sound file names, data
   formats the maps use. Those are recorded as identifiers, because they are facts, not expression.
6. Known bugs of the original, and the decided behaviour (fix, keep, or the maintainers' call).
7. What the spec writer did not understand: **unknown**, never a guess (AGENTS.md rule).

A spec **must not** contain: code or pseudo-code that follows the original's control flow line by
line, the original's comments, function or variable names beyond interface facts, author names or
headers, a structure copied from the file layout of the original, or German hint texts.

**Review checklist** (spec reviewer, written in the review file, one line each): behaviour not
structure; no code-shaped text; no verbatim comments or strings; identifiers only where marked
interface facts; numbers have a source; unknowns are marked; no module of the original is
described function by function in order. A spec is **cleared** when all lines pass. The
reviewer's verdict and the spec's commit hash are recorded. A spec that changes after clearing is
cleared again.

**Parity feedback:** when a parity test fails, the parity tester writes the **observable
difference** in behaviour terms ("the engine arrives 8 s later; the siren stays on after arrival")
to the spec writer, who updates and clears the spec; the implementer then sees the changed spec.
The failing test's text goes to the implementer, the original's source never does.

**Provenance, per module,** `provenance/<module>.toml` in the bundle repo:
- module, bundle version, files of the module;
- spec file and its commit hash, spec writer session, reviewer session, date cleared;
- implementer session and date; the list of paths the implementer was allowed to read (the brief);
  an attestation line: "no file under reference/ or any original script was read";
- originals that the spec writer consulted: path, the mod's git hash or the game version (names only,
  no content);
- deviations from the original (decided changes, bug fixes) with the spec line that allows them;
- the similarity check result (below).

**Mechanical check** (`tools/core_provenance_check.py`, run on a contributor's machine because it
needs `reference/`): every core file has a provenance entry; every core file has the SPDX header;
and a similarity scan compares normalized token shingles (identifiers lower-cased and
renamed to a placeholder, comments and whitespace dropped, 8-token windows) of each core file
with every original script and fails above a threshold the maintainers set; it prints scores and
the file pair, never the matching text. Matching command and string names are expected and are
excluded by an allow-list built from the interface facts of the specs. Run it in phase 0 on a
sample to set the threshold, and again before each release.

## Licence

**Recommendation: CC0 1.0 Universal** (a public domain dedication with a fallback permissive licence
where a dedication is not possible). Reasons:
- It requires **no credit and no notice**, which is the goal, and it is the same for software,
  text and data. The bundle is not only code: string tables (Czech and English), config tables,
  callout templates and documentation are CC0 too; MIT-0 and 0BSD are software licences and are
  less clear on data and prose.
- People will copy, edit and republish it inside their own mods under any licence; CC0 puts nothing
  on the result. A mod can even become closed or have a licence of its own.
- It is compatible with the engine's GPL: the repo's licence is **GPL-3.0-or-later**
  (`LICENSE`, README), and CC0 code may be included in GPL work. The engine and the bundle do not
  need to mix: the bundle is a separate repository, not shipped with or linked into the engine, and
  the scripts it holds run inside the engine's host as data. The GPL of the engine does not reach
  scripts a mod copies; the bundle's CC0 does not reach the engine.
- Fallback: if the maintainers prefer a licence that the OSI approves as a software licence (CC0
  is not on its list), **MIT-0** (MIT without the attribution clause) or **0BSD** do the same for
  code; the data then needs the same licence written for it. The bundle's `LICENSE` is the only
  place that says which, plus the SPDX identifier (`CC0-1.0`, `MIT-0`) at the top of each file.
- Contributions to the bundle repo are accepted only under the same licence (a short
  `CONTRIBUTING.md`); a contributor who copied from an original does not get merged (the process
  above).

How the two repos coexist: the **engine repo** stays GPL-3.0-or-later and mentions the bundle only in
docs (this plan, `docs/modding/`); it contains no bundle files except, if used, a pinned test
fixture under its own CC0 notice. The **bundle repo** has its own `LICENSE`, its own contributors
and its own release cycle. A mod that copies the bundle owns its copy.

## Risks

| Risk | Why it matters | Mitigation |
|---|---|---|
| **Clean-room discipline** breaks (an agent reads originals while writing code, or a spec is code in prose) | the bundle could not be released openly; the whole point is lost | physical separation by worktree; implementer briefs with forbidden paths; spec review; provenance files; the similarity scan; a stop-and-restart rule |
| **Scope creep** | 20,000 lines are a lot; modules 8 and 12 can eat the project | phases are small; module 12 is not scheduled; a module is released only with its tests and docs; the optional parts stay optional |
| **Behaviour drift** from what players know (alarm order, timing, button layout) | KH players expect their game | parity tests on observable behaviour; the loop and callout rules of the project are tests; changes are listed in the changelog, never silent |
| **Dependency on E1-E6 and the HUD API** | modules 4-11 are blocked by engine work; modules 8, 9 and 11 are the most dependent | start with modules that need only E1 (1, 3); specs can run ahead; the interim paths (`OECore::Ui`, one internal 2 s check) keep the public surface stable |
| **`#include` cost and CINT limits** | every file that includes a helper compiles it again in its own namespace; CINT may hit limits | small helper layer, mostly native calls; measure load time in phase 0; fall back to a pre-build step in the bundle repo (kh-plan option C) |
| **Edited copies diverge** from the release, upgrades get hard | the scene works by copying and changing | config before code, hooks, small files, manifest and diff tool, "pin a module" advice (section 2) |
| **Author expectations** (the original authors may not like a free reimplementation) | community goodwill | no code reused; the bundle's README states it is a new work from behaviour specs; crediting is voluntary and not required, but a thanks to the community is allowed in docs; offering the authors a look at the process |
| **Contributor capacity** | few contributors, mostly AI sessions | each phase leaves KH playable; the plan is useful even if it stops after phase 1 |
| **Case-insensitive command names** (scripts.md: names match without case) | `OECoreSiren` and `OECORESiren` clash silently | the lint rejects names that differ only in case |

## Open questions

Answered on 2026-12-16; see "Project decisions" at the top.


1. **Name.** "OpenEmery Core" with script prefix `OECore`, or something shorter or friendlier for
   a scene that says "LA mod", "BFE"? (Candidates: OpenEmery Core, OE Core, Emery Core Pack.)
2. **Licence.** CC0 1.0 (recommended, covers data and text) or MIT-0/0BSD (OSI-approved software
   licences)? One choice for the whole repo.
3. **Base-command replacements** (module 12): wanted at all? If yes, are they in the same repo
   as an optional folder, or a second release?
4. **Spec writers and the legacy docs.** `docs/legacy/scripts-*.md` and `mod-hacks.md` are written
   in our own words but follow the originals' structure and names closely. This plan lets only spec
   writers read them and keeps them from implementers. Is that strict enough, or should specs be
   written from scratch from the viewer's behaviour where possible?
5. **KH's old names.** Switching KH to Core means its prototypes and maps reference new command
   names. Is an alias table in KH (old name to new command) acceptable, or should the prototypes
   and maps be edited? (An alias needs a small engine feature; editing data does not.)
6. **Water, ladders, boats and other KH subsystems** (about 11,900 lines): in the bundle later, or
   only in KH?
7. **Language of the shipped strings.** Czech and English for all keys from the start, or English
   first and Czech with KH's own tables?
8. **Legal review** of the process and the licence before the first public release: wanted?
9. **Authors.** Is it wanted to tell the original authors about the clean-room reimplementation,
   or leave it?
