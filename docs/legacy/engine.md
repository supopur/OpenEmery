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

- **Observed on one installation.** The root of `Data/` held 2,597 numbered TGA files
  (about 31 GB). These are likely local captures. The LAN content check ignores numeric
  TGA names only at that root. Images in the game's asset folders and in mods still count.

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

**Enum values come from the exe, not the SDK.** The SDK declares most enums without
values, so the model numbers them 0, 1, 2, … The original's CINT dictionary, compiled
into `Em4.exe`, registers every enumerator as a `NAME=value` string (**confirmed**: 517
such strings, every enumerator of the model among them). 70 values differ from the SDK
numbering: `ActorType`, `CommandRestriction` and `CommandPossibleExists` are **bit
flags** (`ACTOR_OBJECT` 2, `ACTOR_VEHICLE` 8, `ACTOR_PERSON` 16, `ACTOR_OPEN_HOUSE` 8192;
`RESTRICT_NOTBURNING` 0x800000, `RESTRICT_SELFEXECUTE` 0x80000000; `CPE_ALWAYS` −1),
which is why scripts combine them with `|` (`SetValidTargets(ACTOR_VEHICLE |
ACTOR_OBJECT)`, `SetRestrictions(RESTRICT_NOTDESTROYED | RESTRICT_NOTBURNING |
RESTRICT_HASSHEARS)`); with the SDK numbering these combinations meant other single
values. `ACTOR_UNKNOWN` is 1, the same as `ACTOR_FLOOR` (**confirmed**, odd but so in the
exe). The extras' guessed values are settled too: `RESTRICT2_CANBEPICKEDUP` 4,
`PRIORITY_REALTIME` 4, `SDE_CLICKED` 1. `tools/exe_enum_values.py <game dir>` writes the
differing values to `api/legacy/em4-enum-values.json`; `tools/gen_legacy_bindings.py`
and `tools/gen_api_doc.py` apply them. The exe also registers enums no script uses,
such as `GAMEMODE_SINGLEPLAYER` 0 to `GAMEMODE_CMDRECORDER_PLAY` 10, the
`BEHAVIOUR_*` values and `TERRAIN_*` movement classes.

CINT resolves the parent of a qualified enum when the dictionary creates
its tag. Register namespaces before their enums. Otherwise startup reports
undefined types for `Process` and several OpenEmery namespaces before the
first mod script loads.

Readable reference with per-mod usage counts: [script-api.md](script-api.md).
Coverage against 512 scripts (base game, BFERF, Králové Hradiště, LA Mod
commands) identified 799 SDK function names. Later surveys found additional
overloads. The generator merges `api/legacy/em4-script-api-extra.json` into
the SDK model before generating bindings.

### Additional calls observed in mods

`System::Execute(const char* line)` runs a line of the original's console (**likely**: Em4.exe
lists a `System` function with one string argument named `Line` that the SDK does not have; the
return type is unknown). `invertcontrol [context] <control> <on|off>` is one of its input commands
(**confirmed** usage text), next to `invertaction`, `bind`, `unbind`, `controls` and `devices`.
`ui.ScrollUp` is bound to `Mouse0.Z0+` and `ui.ScrollDown` to `Mouse0.Z0-`, so
`invertcontrol ui Mouse0.Z0+ off` puts the wheel's up direction back to normal. Nothing found ties it to
the camera following a unit: that is `Camera::FollowTarget`. OpenEmery carries out `invertcontrol` for
the wheel only and logs a warning for every other line (docs/sim.md "Script camera and sound").

Emergency3 MOD 1.0.5 uses both `Camera::Get()` and `Camera::Get(Vector&)`
in mission 34. OpenEmery fills the output vector with the same eye position.
Mission 37 passes a sample path and three coordinates to `Audio::PlaySample3D`.
OpenEmery plays a positional one-shot and returns its handle. These return
types and semantics are inferred from the existing overloads.

DDR Modifikation passes a `GameDialog` to `ScriptSerializer::Read` and
`Write`. Both accept the reference and return 1, like the other serializer
overloads. They do not persist dialog state.

The following are OpenEmery compatibility extensions. Original engine
support for the spellings is **unknown**.

- Norway Mod's riot pickup command calls `PushActionRiotPickUp` in the
  boat and loader branches where the base command uses `PushActionPickUp`.
  Both queue the same pickup order.
- DDR Modifikation's clothing command calls `AddPassenger` on an
  `Actor*` with a `Person*`. OpenEmery checks that the target represents
  a vehicle, then uses the existing passenger command. Invalid targets
  return false.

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
- `for (int i == 1; ...)` (KH, AUBMP, AUBWE): CINT ignores the value. A new variable starts at 0; one
  declared earlier in the same function keeps its value.
- `int index = 10;` as a member of an object: the value is ignored, the member starts at 0.
- Variables may be named like C++ keywords CINT has no use for (`char new[14];`, KH).
- A `bool` takes one byte, in arrays and objects too.
- Winterberg Kahdeksas 8.6 uses `#pragma compile` in command scripts.
  OpenEmery interprets these scripts and ignores the compilation hint.
  How the original handles it is **unknown**.
- `snprintf`, `StrCompare`, `StrFind` are engine-provided (CINT lacks `snprintf`).
  `StrCompare` behaves like `strcmp` and `StrFind` like `strstr` (**likely**, from
  how scripts test the results). Two asset paths (`mod:...`) compare without case (**likely**):
  BFERF spawns `mod:.../__RD_Feuerwehr/RTW_BFE_FW_182_1.e4p` while its `VCmdUpgrade` compares
  `GetPrototypeFileName` with `mod:.../__RD_FEUERWEHR/...`. With `strcmp` the downgrade deleted
  the ambulance and made no new one. Whether the original ignores case there or
  `GetPrototypeFileName` gives the name as on disk is unknown; both let this script work.
- **Likely** — scripts using a writable string literal as a buffer can
  request the full payload length in `snprintf` and `Game::GetGameString`.
  Winterberg needs both to read its fleet. OpenEmery tracks the original
  literal capacity, caps writes to it and reserves the trailing NUL.
  For arrays and pointers of unknown capacity the supplied size still
  includes the NUL. The original engine's exact truncation rules are **unknown**.
- **No `#include` anywhere** (512 scripts surveyed). Code is shared only through
  `.lib` libraries (above) or by copying.
- Mods put shared "helper" code in a class in the same file and call its
  **non-static** member functions through the class name, without an object:
  `KHHelper::Init(ident)`. Standard C++ rejects this; CINT accepts it. This is
  why legacy scripts must run on CINT and not on a standards-conforming compiler.
- **Confirmed by the maintainer** (2026-12-27): the original accepts `#ifdef OPENEMERY ... #else ... #endif` in a
  script and runs the `#else` part. None of the surveyed original mods uses it.
- File-scope global variables (`int x, y; Vector pos; Vehicle SyncVehicle;`)
  and C library calls (`snprintf`) are used. Unqualified variable lookups that miss
  the script's own scope and global scope fall back to other top-level script
  namespaces (`third_party/cint/README.md`, change 24; e.g. Montana's
  `LASiren.script` referencing `USERDATA_DELETE` from `Use.script`).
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
- A mod omits the `;` after a `Type name(args)` declaration and runs in the original
  (**likely** that its interpreter ends the declaration at the line break). Our CINT does
  so whenever the next token is on a later line, whatever statement follows
  (`third_party/cint/README.md`).
- Scripts use operators of `Vector` that the SDK does not declare (`+`, `-`, `*`
  and `/` by a float, unary `-`, the compound forms, `==`, `!=`, `float * Vector`),
  `Mission::MissionScoring` (the SDK lists `MissionScoring` at global scope) and
  `RESTRICT2_CANBEPICKEDUP` (not in the SDK; value 4, **confirmed** from Em4.exe, below). These are in
  `api/legacy/em4-script-api-extra.json`, each with the scripts that use it.
- Scripts copy engine objects by value (`Actor a; a = *list.GetActor(0);`,
  `Vehicle v = Game::CreateVehicle(...)`). CINT copies such objects byte for byte, so
  the engine's script-facing classes must be plain handles that survive a `memcpy`
  (an id, not a pointer that owns something). This constrains M5.
- Montana 2.5's `DummySuspectActions::GetNearestPerson` declares an `Actor` result
  but returns the address of a local actor. The generated CINT dictionary also
  accepts a pointer as a source for the Actor copy constructor. Without it a
  valid target inside the helper reached its caller as an invalid handle (ID 0)
  with no script error. This conversion is inferred from mod usage.
- Function bodies are parsed when a function first runs, not when the file loads, so
  a script with errors in a function body loads, and fails only when that function is
  called. Mods rely on this: they ship code that never compiled (see below).
- **A loop that declares `Type name = expr;`** (KH's `FOXCallManager.script`, `Person p =
  Game::CreatePerson(...)` in a spawn loop inside a member function): CINT compiles loops to
  bytecode after the first pass (we run optimize level 3, loops only), and the bytecode of this
  declaration (copy construction from the returned temporary, the previous pass's object
  destroyed, `REDECL`) left the interpreter's scope state changed. Afterwards the member function
  lost its class (`Show(...)`: "not defined in current scope") or its `this` ("Can't use 'this'
  pointer in static member func"), and in a smaller script a later call crashed in `malloc`. CINT
  has no block scope, so the object is declared again on every pass. Fixed in our CINT
  (`third_party/cint/README.md`, change 23): such a loop is not compiled, it runs interpreted.
  Scripts need no workaround (the one used so far, calling the member function before the loop,
  can go). An explicit constructor (`Vector v = Vector(x, y, z);`) is still compiled.
  Tests: `tests/script/test_create_objects_bridge.cpp`, the three "loop_scope" cases.
  The exact bytecode instruction that goes wrong is **likely** the temporary or `SETSTROS` handling
  (found by reading; confirm with an ASan run of the first case if it ever returns).

A text command in Brandweer Helmond 1.5 has a stray SOH byte
(`0x01`) between a closing double quote and a closing parenthesis.
OpenEmery warns and treats it as a space immediately after a quoted
argument before `)` or `,`. Bytes inside literals remain unchanged.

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

The legacy host (`src/script`, decision D-022) does the same rewrite on the source
text and keeps line numbers by editing within lines instead of `#line`. Its namespace
names are `_<stem>_<hash>` (its own hash). Files already in the preprocessed layout
are used as they are, with this host's namespace and `PROCESS_ID` put in.

AUBMP's preprocessed files have a different header (**confirmed** on all 153): `12 12 12 12`,
`12 00 00 00`, `[longpath]d<n>`, NULs, `_<stem>d<n>`, `12 00 00`, then the source to the end of the
file. There are no usable lengths, and the namespace in the source is `<stem>`, without the `_`.
The host recognizes the `[longpath]` mark and takes the source from its `namespace`.

### What the legacy host runs today (M4)

`oe-tool scripts <game dir> [mod dir...]` loads every `.script` of the base game and
of each mod (on top of the base game), then calls every function and every object
method once with neutral arguments against the stub API. Results on 2026-12-14, unchanged
on 2026-12-15 after the string comparison, command name and command settings fixes (the
mod bugs fixed column is what `reference/mods/` holds now):

| Corpus | Scripts loaded | Objects | Calls ok, mod as shipped | Calls ok, mod bugs fixed |
|---|---|---|---|---|
| Base game | 125 / 125 | 128 (100 commands, 23 missions, 5 editor) | 895 / 895 | — |
| BFERF v1.0.2 | 95 / 95 | 511 | 1210 / 1218 | 1211 / 1218 |
| Králové Hradiště | 149 / 150 (150 / 150 fixed) | 1192 | 3228 / 3254 | 3254 / 3256 (2 more calls: the script that now loads) |

The same run lists the command scripts (2026-12-15): base game 100, all with settings;
BFERF 510, 427 with settings (the rest are flags and helpers that set nothing), one name
declared twice in different case (`DummyHasSiren`, `DUMMYHasSiren`); KH 1186, 1034 with
settings, 99 names declared twice, nearly all because KH ships copies of its command files
outside `Scripts/Game/Command/` that `oe-tool` loads too. Stubs called: base 338 of 443
functions called (357 before), BFERF 226 of 321 (249), KH 231 of 336 (254).

What still fails is a division by zero (BFERF 7, KH 2): `Math::rand() %
list.GetNumObjects()` and the like, with a stub that returns 0 objects. These go away
with real implementations (on a map without such objects they fail in the original
too; the mods do not check for an empty list).

**Bugs in the mods.** It was decided that they may be fixed in local test copies
(`reference/mods/`; originals kept in `reference/backup-originals-2026-12-14/`). They
are bugs in any engine; mod authors may want them:
- **BFERF `VCmdChange.script`**, object `ChangePA`: `CheckGroupVisibility(GameObject
  *Caller)` declares `Vehicle v(Target);`, but `Target` is not a parameter (and `v` is
  unused). Fails whenever it runs (lazy parsing, above). Fixed by commenting the line
  out; the file is container-wrapped and preprocessed, so it was unwrapped and wrapped
  again (the first 4 bytes of the payload, possibly a checksum, were kept unchanged).
- **KH `FOXGSteuerung.script`** (did not load): declares `char * SoundOpen[MaxSounds];`
  and then "assigns" the elements with `const char SoundOpen[0] = "...";`, a
  redeclaration that CINT 5.18 rejects. Whether the original's CINT accepted it is
  **unknown**. Fixed with an initializer list. OpenEmery now accepts the element
  declaration too (CINT patch 25). A conflicting scalar declaration still fails.
- **KH `FOXCMUtils.script`** (23 calls): the helper declares
  `void Adjust(int num; int call)` (`;` instead of `,`), so every
  `FOXCMOBJHelper::Adjust(n, call)` finds no function.
- **KH `PCmdPylon.script`**, `AbortSetPylon`: declares `Vehicle v` inside an `if`
  in a loop and uses it after the loop; when no vehicle matched it was never
  constructed (the host refuses the call on a null object). Fixed by declaring `v`
  before the loop and stopping when none was found.
- **KH `move.script`**: calls `Xmlutil::DreheUm`, but defines no `Xmlutil`; several
  other KH scripts each define their own `Xmlutil`, only two of them with `DreheUm`.
  CINT resolves a class name it does not find in the file's namespace to a class of
  that name in another script, so which one it gets depends on load order. Fixed by
  giving `move.script` its own `Xmlutil` with `DreheUm` (copied from
  `FOXBFEPers.script`).

**Host bug found this way:** after a script failed to load in the middle of its
namespace, CINT kept declaring the next file's globals in the failed file's scope
(KH `FOXPersonal.script`: `FM`, `RH`, `Personal` "not defined" or 0). Fixed in CINT
(third_party/cint/README.md, change 16).

**Host gap closed (2026-12-15):** a `switch` on a `const char*` and `==` between a `char*`
and a literal compared addresses, so they never matched a callback's string argument
(**confirmed** with a test script). All base missions dispatch `OnTimer`, `OnTrigger`,
`OnPreAction` and the command hooks this way, so the original compares by content; our
CINT now does too (third_party/cint/README.md, change 17). See
[scripts.md](scripts.md#in-short), which also documents how the engine calls command and
mission scripts.

Behaviour of CINT itself that we changed is listed in
[third_party/cint/README.md](../../third_party/cint/README.md) (crashes on 64-bit and
with the game's scripts; the whole-function bytecode compiler is off, D-022).

## Movement and navigation

More facts from play observation (selection, orders, casualties, traffic, camera):
[behaviour.md](behaviour.md).

Facts from play observation of the original (2026-12-14); they cannot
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
