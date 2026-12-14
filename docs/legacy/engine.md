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

- `object Name : Base { … }` declares a script object; `class` and `struct` also
  occur. The base needs no `public`, and members need no `public:`. `object` is
  not C++: the engine rewrites it before CINT runs (Preprocessing, below).
- `snprintf`, `StrCompare`, `StrFind` are engine-provided (CINT lacks `snprintf`).
  `StrCompare` behaves like `strcmp` and `StrFind` like `strstr` (**likely**, from
  how scripts test the results).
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
- `Object` with a capital O: Králové Hradiště writes it 3 times (`Object
  Alarm_Flughafen : CommandScript`). Unpreprocessed, CINT reads the file without these
  commands. Whether the original accepts `Object` is **unknown**; we accept it.
- A constructor written with a return type, `void FOXCM0() {...}` (KH, 39 objects),
  is treated as the constructor.
- Objects without a constructor (33 in the surveyed corpus) get one from the
  preprocessor; class members with initializers (`DialogResult mDialog = 0;` in the
  base game's editor `sprayer.script`) are accepted by CINT.
- Scripts use operators of `Vector` that the SDK does not declare (`+`, `-`, `*`
  and `/` by a float, unary `-`, the compound forms, `==`, `!=`, `float * Vector`),
  `Mission::MissionScoring` (the SDK lists `MissionScoring` at global scope) and
  `RESTRICT2_CANBEPICKEDUP` (not in the SDK; value **unknown**, we use 3). These are in
  `api/legacy/em4-script-api-extra.json`, each with the scripts that use it.
- Scripts copy engine objects by value (`Actor a; a = *list.GetActor(0);`,
  `Vehicle v = Game::CreateVehicle(...)`). CINT copies such objects byte for byte, so
  the engine's script-facing classes must be plain handles that survive a `memcpy`
  (an id, not a pointer that owns something). This constrains M5.
- Function bodies are parsed when a function first runs, not when the file loads, so
  a script with errors in a function body loads, and fails only when that function is
  called. Mods rely on this: they ship code that never compiled (see below).

### Preprocessing

The engine rewrites every script before CINT sees it; the stored result is the
`.pscript` layout ([formats/pscript.md](../formats/pscript.md)). **Confirmed** from the
21 base game `.pscript` files:

- The file is wrapped in its own namespace (`_` + stem + hash), which starts with
  `const int PROCESS_ID = <n>;`. Scripts use `PROCESS_ID`.
- `object Name : Base { ... };` becomes `class CLASS_Name : public Base { public: ... };`
  followed by the global instance `CLASS_Name Name;`. The constructor `Name()`
  becomes `CLASS_Name()` with the base initializer `: Base("CLASS_Name", "Name")`, so
  the engine learns each object's name from its base class constructor.
- `#line` directives keep CINT's line numbers equal to the file's.

The legacy host (`src/script`, decision D-017) does the same rewrite on the source
text and keeps line numbers by editing within lines instead of `#line`. Its namespace
names are `_<stem>_<hash>` (its own hash). Files already in the preprocessed layout
are used as they are, with this host's namespace and `PROCESS_ID` put in.

### What the legacy host runs today (M4)

`oe-tool scripts <game dir> [mod dir...]` loads every `.script` of the base game and
of each mod (on top of the base game), then calls every function and every object
method once with neutral arguments against the stub API. Results on 2026-12-14:

| Corpus | Scripts loaded | Objects | Calls ok |
|---|---|---|---|
| Base game | 125 / 125 | 128 (100 commands, 23 missions, 5 editor) | 895 / 895 |
| BFERF v1.0.2 | 95 / 95 | 511 | 1210 / 1218 |
| Králové Hradiště | 149 / 150 | 1191 | 3223 / 3254 |

Every remaining failure is a bug in the mod's script or a stub returning 0; none is a
host problem:
- **Division by zero** (BFERF 7, KH 2): `Math::rand() % list.GetNumObjects()` with a
  stub that returns 0 objects. Goes away with real implementations.
- **BFERF `VCmdChange.script`** `CheckGroupVisibility(GameObject *Caller)` uses
  `Target`, which is not a parameter: fails whenever it runs (lazy parsing, above).
- **KH `FOXGSteuerung.script`** (the one load failure) declares
  `char * SoundOpen[MaxSounds];` and then "assigns" the elements with
  `const char SoundOpen[0] = "...";`. CINT 5.18 rejects the redeclaration. Whether
  the original's CINT accepted it is **unknown**.
- **KH `FOXCMUtils.script`** (23 calls): the helper declares
  `void Adjust(int num; int call)` (a `;` in the parameter list), so every
  `FOXCMOBJHelper::Adjust(n, call)` call finds no function.
- **KH `FOXPersonal.script`** (5): uses `FM`, `RH` and `Personal`, which nothing
  defines.
- **KH `PCmdPylon.script`** `AbortSetPylon`: uses `Vehicle v` after the `if` that
  declares it; when that `if` never ran the object was never constructed. The host
  reports a call on a null object.

Names that scripts use but neither they nor the API define, all in code that is not
reached in these runs: `DreheUm`, `OldCivilPath`, `wlfDFac` (KH).

Behaviour of CINT itself that we changed is listed in
[third_party/cint/README.md](../../third_party/cint/README.md) (crashes on 64-bit and
with the game's scripts; the whole-function bytecode compiler is off, D-017).
