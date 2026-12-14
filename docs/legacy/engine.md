# The original engine

Facts about how `Em4.exe` works, from its files, log output and exe strings.
No decompiled code here: describe behavior in our own words.

## Components

| Part | Evidence |
|---|---|
| **Trinigy Vision Engine 4.7.28** (`vision71.dll`, `vBase71.dll`) — commercial middleware, discontinued | `logfile.txt`: `Vision(TM), Version PC-4, 7, 28, 0`; exe symbols `VisBaseEntity_cl`, `VisShaders_cl` |
| Built with **MSVC 7.1** (Visual Studio 2003), 32-bit | ships `msvcp71.dll`; `unicows.dll` for Win9x Unicode |
| Renderer runs on **OpenGL** (readme says DirectX 9, but the log shows OpenGL) | log prints GL vendor and extensions; `shader.vsf` has `PLATFORM = opengl` |
| **CINT** C/C++ interpreter (CERN ROOT) runs `.script` files | exe strings: `G__SetCppCintApiPointers`, cint usage text, bytecode compiler messages |
| Models exported from 3ds Max with Vision's "vMax" exporter 4.7.2 | `.v3o` payload header comments |
| Map format descends from Emergency 3 | `.e4m` magic `EM3M` |
| Post-processors `PerceptionCore`, `MotionBlur`, `Nightvision` | log |

## Startup (from `logfile.txt`)

`Init Filesystem` → registers FS devices **`local`**, **`base`**, **`lang`** →
`Init UpdateChain` → `Init Timer` → `Init Screen` → `Init Scriptscheduler` →
`Init GFX` → `Init Vision` (loads entity plug-ins: `VisBaseEntity_cl`,
`GameEntity_cl`, `Emitter_cl`, `BaseGameEntity_cl`, `TargetEntity_cl`, …).

## Filesystem and paths

- Paths inside data files use the `mod:` prefix (`mod:Prototypes/...`,
  `mod:Models/...`, `mod:/Maps/autosave.e4m`). `mod:` presumably resolves to
  the active mod first, then the base game. **Likely.**
- Paths are Windows paths: case-insensitive, mixed case in practice
  (`m14_dummy.V3O` referenced as `.V3O`, files on disk vary).

## Executables

- `Em4.exe` — game; `Em4.exe -editor` starts the editor (string in exe).
- `EM4P.exe` (132 KB) — small launcher, purpose unknown.
- `ModInstaller.exe` + `Vestris.ResourceLib.dll` (.NET) — installs `.e4mod` packages.
- `Em4_backup.exe` — unpatched original; `Em4.exe` here carries the community mempatch.

## Settings (`em4.cfg`)

UTF-16LE XML, flat list of `<var name="..." value="..."/>`. Prefixes: `a_`
audio, `cam_` camera, `cl_` network client (`cl_gameport` 59331, multicast
groups for LAN discovery), `e4_` game. Four chat colors `e4_chatcolor0..3`
suggest the 4-player limit.

## Scripts

- `Data/Scripts/startup.script` — runs at start (configures graphics features
  from GL extension strings via `System::` calls).
- `Data/Scripts/Game/Command/` — unit commands; `Game/Mission/` — mission
  scripts (`.script` and compressed `.pscript`); `Editor/Tools`, `Editor/Terrain` — editor scripts.
- Engine namespaces seen in scripts (functions found, base + BFERF + KH):
  `Game::` 88, `ScriptInterface::` 54 (tutorial UI: `BlinkActionButton`, …),
  `Mission::` 33, `Camera::` 28, `Math::` 14, `Weather::` 13, `Audio::` 11,
  `System::` 9, `Input::` 6. Full ranked list: [script-api-usage.md](script-api-usage.md).
- Script objects derive from exactly three engine base classes:
  `CommandScript`, `MissionScript`, `EditorScript`.
- Common types: `GameObject`, `Actor`, `Person`, `Vehicle`, `OpenHouse`,
  `Vector`, `GameObjectList`, `PersonList`, `VehicleList`, `ActorList`, `ActionCallback`.

### The SDK

The script API is published by the community as C++ declarations:
the em-hub.de lexicon (category SDK, 26 entries) and the `sdk/` folder of the
GPL-3.0 **em4-vscode** extension (same declarations, with comments). Our
structured model of it is `api/legacy/em4-script-api.json` (built by
`tools/sdk_extract.py`): 1320 functions in 35 scopes and 395 enum values. The
two sources agree on every shared function and every enum value.

Readable reference with per-mod usage counts: [script-api.md](script-api.md).
Coverage against 512 scripts (base game, BFERF, Králové Hradiště, LA Mod
commands): 799 SDK function names are called; **no engine call was found that
the SDK lacks**. The legacy host therefore implements this model and nothing more.

### Script libraries (`.lib`)

Per the em4-vscode extension: a `.lib` script file exposes its global
declarations to other scripts through a namespace named after the file,
case-insensitively. `lang.lib` → `Lang::PlayHint(...)`. None of our local mods
ship a `.lib`; LA Mod's scripts reference one (`test/scripts/Library` in the
extension repo). **Open:** where the engine looks for `.lib` files and when it loads them.

### Script dialect (what CINT accepts and mods rely on)

- `object Name : Base { … }` declares a script class; `class` and `struct` also
  occur. The base needs no `public`. `object` is not a CINT keyword, and its
  members are called from outside without `public:`, so it behaves like
  `struct` (see spikes/cint/README.md).
- `snprintf`, `StrCompare`, `StrFind` are engine-provided (CINT lacks `snprintf`).
- **No `#include` anywhere** (512 scripts surveyed). Code is shared only through
  `.lib` libraries (above) or by copying.
- Mods put shared "helper" code in a class in the same file and call its
  **non-static** member functions through the class name, without an object:
  `KHHelper::Init(ident)`. Standard C++ rejects this; CINT accepts it. This is
  why legacy scripts must run on CINT and not on a standards-conforming compiler.
- File-scope global variables (`int x, y; Vector pos; Vehicle SyncVehicle;`)
  and C library calls (`snprintf`) are used.
- Default arguments, `Vehicle v(Caller)` construction from a `GameObject*`,
  pointer and value use mixed freely.
- Source encoding: ANSI (assumed Windows-1252), CRLF.

## Movement and navigation

Facts given by the maintainer from playing the original (2026-12-14); they cannot
be read from the data files. Treat them as **confirmed** behaviour to reproduce,
except where a point says we deliberately do better.

- **NPCs on paths** (civilians placed on a map path, and civilian traffic cars spawned
  onto traffic paths) follow their path blindly: they stay on it, stop for traffic
  lights and obstacles, and do not re-route. Crowded areas may need many NPCs on one
  path close together (something better than single file is wanted later).
- **NPCs react to danger**: fires, explosions, shootings make them flee or panic: they
  leave their path for a safe place where the danger does not reach them. Scripts also
  make them flee (evacuations), so calm/panic must be scriptable.
- **Player persons** ignore the predefined paths and find their way over the terrain
  around objects and obstacles.
- **Player persons protect themselves**: a unit does not let itself burn to death. Some
  units resist heat to a degree (firefighters), some fully.
- **Persons pass through each other** in the original; there is no avoidance. Many units
  sent to one point line up in single file along the one shortest route, which takes
  long. OpenEmery adds avoidance and spreads groups out on purpose.
- **Player vehicles follow the streets** and can overtake. When the road gets them as
  close as it can to the target, they decide between going off-road (the target is close
  enough and the ground in between is passable for them) and parking on the road.
- **Responding** means driving with emergency lights *or* siren. Lights only is the
  calmer response, still fast; lights and siren is the aggressive one.
- **Lanes**: vehicles drive in the right-hand lane when not responding (patrolling,
  normal driving), and also when responding with little traffic; when responding they
  take the middle of the road if that is faster. (Which of the two response levels
  allows what exactly is **unknown**; ask.)
- **Vehicles collide** with each other.
- **Helicopters and other aircraft** ignore streets entirely.

`Specs/terrain.xml` sets, per terrain type, a speed factor for each class of mover (0:
may not enter); map areas (virtual objects) name a terrain type. See
[../formats/specs-xml.md](../formats/specs-xml.md).
