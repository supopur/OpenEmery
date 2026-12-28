# Plan: script extensions for modders (data, tags, timers, events, spatial queries)

Status: E7–E9 (OEUI, OEConfig, OECallout) are the second batch, **built** 2026-12-17 (D-112 to D-114); see their sections. **E1 built** (2026-12-16, D-094), **E2 built** (2026-12-16, D-095), **E4 built** (2026-12-16, D-096); **E3 built** (2026-12-16, D-098); **E5 built** (2026-12-16, D-099); **E6 built** (2026-12-16, D-100); E1-E6 are all built. Written 2026-12-16 from the project's feature list. The survey of how mods
work around the original API today (`docs/legacy/mod-hacks.md`, being written) will refine the
details; where it contradicts this plan, the survey wins and this file is updated.

Six features, built in the order below, each its own session. They share one set of rules, so
read "Common rules" first.

| # | Feature | Namespace | Depends on |
|---|---|---|---|
| E1 | Metadata on objects | `OEData` | — |
| E2 | Global and per-player stores | `OEData` (scopes) | E1 |
| E3 | Tags and fast lookup | `OETags` | E1 (storage), E6 index |
| E4 | Spatial queries | `OEQuery` | spatial index (built here, shared with E3) |
| E5 | Real timers | `OETimer` | callback mechanism (built here) |
| E6 | Event bus | `OEEvent` | E5's callbacks |
| E7 | Script-made HUD | `OEUI` | E5's callbacks, E6 |
| E8 | Mod settings | `OEConfig` | E6, E7 |
| E9 | Freeplay callouts | `OECallout` | E6, S7's freeplay director |

Order: E1 → E2 → E4 → E3 → E5 → E6. Data first, because almost every other feature stores
something; the spatial index before tags, because tag queries reuse it; timers before events,
because they settle the callback mechanism on a smaller problem.

## Common rules

**State lives in the sim.** Every store, tag, timer and subscription is part of `sim::World`
(or a sim system next to it), never of the script host or the viewer. So multiplayer
(docs/multiplayer.md, being built), replays and future save games get it without extra work.

**Writes are commands, reads are direct.** Scripts run on the sim thread, so a read
(`OEData::GetInt`) reads the world directly and returns at once. A write (`OEData::SetInt`)
goes through a sim command, like every other change (AGENTS.md hard rule), through
`bridge::execute` in `src/script/src/api/command_box.cpp`, the only file allowed to build a
`sim::Command` (docs/performance.md). A write is visible to a read in the same script call
(apply-at-once, as the existing commands already do for scripts); check how S1–S5 commands do
this and follow it.

**Declared like the other extensions.** Each namespace is a JSON file in `api/openemery/`
(like `fire.json`, `police.json`), merged by `tools/gen_legacy_bindings.py`; implementations
in `src/script/src/api/`, listed in `legacy_api_implemented.txt`. Scripts that should also run
in the original game guard calls with `#ifdef OPENEMERY`.

**CINT types.** Parameters and returns use what CINT handles well: `int`, `float`, `bool`,
`const char*` / `std::string`, `GameObject*`, `GameObjectList`, `Vector`. No templates and no
`std::variant` in the script-facing API; typed functions instead (`SetInt`, `SetFloat`,
`SetString`, `SetBool`, `SetVector`, `SetObject`).

**Names are namespaced per mod.** A key is a UTF-8 string; by convention `"<mod>.<name>"`
(`"bferf.fms"`). The engine does not enforce the prefix but the docs ask for it, and the
debug HUD groups by it. Keys are interned in the sim (key string → `KeyId`), so storage and
comparison use small integers, not strings.

**Object lifetime.** Data, tags, timers and subscriptions bound to an object die with it
(`cmd::Delete`, wreck replacement). A prototype swap (`SetPrototype`, S2) keeps them, because
mods swap prototypes to change looks, not identity. Write this rule down in docs/sim.md.

**Multiplayer.** Stores are replicated to clients by default, because the client runs
`CheckPossible` / `CheckTarget` and the HUD on replicated state. A key may be marked
server-only (`OEData::SetPrivate(key)`), for secrets such as a hidden incident cause.
Timers and subscriptions run only on the server; clients never run them.

**Performance budgets** (Release, freeplay with KH, measured with `oe-sim bench`):
reads O(1) with no heap allocation; a write allocates only when a key is new to an object;
1,000 live timers and 10,000 tagged objects cost < 0.1 ms per tick; a radius query over a
10,000-object map < 20 µs. Every feature adds its numbers to docs/performance.md.

**Debug HUD.** Each feature gets a debug HUD panel (docs/debug-hud.md rules): the selected
object's data and tags, global and player stores, live timers, subscriptions and recent events.

**Safety.** Bad mod input never crashes (performance.md): unknown keys return the default,
wrong types return the default and log once per key, a null or deleted object is ignored,
limits per object and per world (keys, string length, timers, subscriptions) with a logged
refusal instead of unbounded growth.

## E1 — Metadata on objects (`OEData`)

**Status:** built (2026-12-16, D-094). Code: `sim/data.hpp`, `script/src/api/data.cpp`,
`api/openemery/data.json`; rules: [sim.md](sim.md) "Script data"; for modders:
[modding/openemery-api.md](modding/openemery-api.md). Differences from the block below:
`GetKeys(o, prefix)` returns the count and `GetKey(o, prefix, index)` one name (CINT cannot
take a `std::vector<std::string>&`); `SetPrivate` is its own command, `SetDataPrivate`.
The budgets are not measured yet, and no legacy dummy command is bridged.

**Replaces:** dummy commands as boolean flags (`AssignCommand`/`HasCommand` of
`DUMMYHasSiren` and similar), state encoded in names or name prefixes, overloaded user data,
invisible helper objects that carry values.

**API (script side):**
```cpp
namespace OEData {
    bool  Has(GameObject* o, const char* key);
    void  Remove(GameObject* o, const char* key);
    void  SetInt(GameObject* o, const char* key, int v);      int   GetInt(GameObject* o, const char* key, int def = 0);
    void  SetFloat(GameObject* o, const char* key, float v);  float GetFloat(GameObject* o, const char* key, float def = 0.0f);
    void  SetBool(GameObject* o, const char* key, bool v);    bool  GetBool(GameObject* o, const char* key, bool def = false);
    void  SetString(GameObject* o, const char* key, const char* v);  const char* GetString(GameObject* o, const char* key, const char* def = "");
    void  SetVector(GameObject* o, const char* key, const Vector& v); Vector GetVector(GameObject* o, const char* key);
    void  SetObject(GameObject* o, const char* key, GameObject* v);  GameObject* GetObject(GameObject* o, const char* key); // null when gone
    int   AddInt(GameObject* o, const char* key, int delta);   // returns the new value; counters without a read-write race
    int   GetKeys(GameObject* o, const char* prefix, std::vector<std::string>& out); // for debugging and save/inspect
}
```
`SetObject` stores an `ObjectId`, so a reference never dangles: it reads as null once the
target is deleted.

**Sim:** `sim::DataStore`, a table keyed by (owner, KeyId) → `Value` (int, float, bool, string
id, vector, ObjectId), owner being an object id (E1) or a scope id (E2). Storage: a flat hash
map with small-value optimisation; strings interned in a world string table with reference
counts. Commands: `cmd::SetData{owner, key, value}`, `cmd::RemoveData{owner, key}`,
`cmd::AddData{owner, key, delta}`. Cleared by the object-deletion path.

**Legacy bridge (optional, measured first):** the survey may show that a few dummy-command
flags are so common that the HUD or other engine features need to know them; if so, document
the mapping, but do not change how legacy calls behave.

**Tests:** every type round-trips; default on missing key and on wrong type; deletion clears;
prototype swap keeps; references to deleted objects read null; limits refuse and log; the
commands encode and decode (the existing command round-trip test).

**Done when:** a sample script in `tests/script` uses every function, the debug HUD shows an
object's data, and the budgets hold.

## E2 — Global and per-player stores

**Status:** built (2026-12-16, D-098). Same files as E1; rules: [sim.md](sim.md) "Script
data", [multiplayer.md](multiplayer.md) "Players". Decided while writing it: every player's
values go to every client (private keys to none); a leaver's number is kept for their name
while it holds values; `GetLocalPlayer()` is the host in scripts that answer no player. The
other functions are `HasGlobalKey`, `RemoveGlobalKey`, `AddGlobalInt`, `GetGlobalKeys` and
`GetGlobalKey`, and the same for `Player`. The budgets are not measured.

**Replaces:** invisible dummy objects used as global variables, virtual objects as switches,
`Mission` or `Game` values misused to keep mod state.

**API:** the E1 functions in two more scopes, so modders learn one API:
```cpp
namespace OEData {
    // Global (one per game):
    void SetGlobalInt(const char* key, int v);  int GetGlobalInt(const char* key, int def = 0);  // … same set of types
    // Per player (ids as in the multiplayer protocol; GetLocalPlayer() on a client, the issuer in a command):
    void SetPlayerInt(int player, const char* key, int v);  int GetPlayerInt(int player, const char* key, int def = 0);  // … same types
    int  GetLocalPlayer();
}
```
**Sim:** the same `DataStore`, with owners `Scope::Global` and `Scope::Player(id)`. Player
stores live as long as the player is in the session; on leave they are kept for a rejoin
until the session ends (decide with the multiplayer session).

**Persistent profile data** (survives between games) is **not** in this step: it needs the
save-game decision (open question in docs/script-roadmap.md). Leave room for a
`Scope::Profile` owner.

Built later (2026-12-28, D-182) as its own namespace, `OEProfile`, without save games.

**Done when:** a global counter and a per-player value work in the two-client in-process
test of the multiplayer work (both clients see the same global value; each sees its own
player values unless marked private).

## E4 — Spatial queries (`OEQuery`)

**Status:** built (2026-12-16, D-096). How it works: [sim.md](sim.md) "Spatial queries";
for modders: [modding/openemery-api.md](modding/openemery-api.md). What differs from the
sketch below: virtual objects are areas to ask about, not results (they are not game
objects), so `InVirtualObject` takes a name or an `Actor*`; `owner` is a trailing argument
and `OEQuery::HIDDEN` a bit of `kinds`; the tag argument filters since E3; the route cache
is keyed by start and destination; the fire module shares the cell arithmetic, not the object
index (its grid holds fire sources); no debug HUD panel (the index lives in the server's
simulation, which the HUD does not reach).

**Replaces:** `Game::GetGameObjects` + loop + distance or name compare, done every second by
many scripts at once.

**Spatial index first:** `sim::SpatialIndex`, a uniform grid over the map (cell size from the
map's bounds; the fire module already has a spatial hash grid, `fire.cpp` "Spread & spatial
grid": reuse or merge, do not keep two). Updated incrementally when objects move (the sim
already knows every position change), O(1) per move. Indexed by object kind (person, vehicle,
house, object, virtual object) so a query for vehicles never walks persons.

**API:**
```cpp
namespace OEQuery {
    GameObjectList InRadius(const Vector& center, float radius, int kinds = OEQuery::ALL, const char* tag = nullptr);
    GameObject*    Nearest(const Vector& from, float max_radius, int kinds = OEQuery::ALL, const char* tag = nullptr,
                           GameObject* exclude = nullptr);
    GameObjectList InBox(const Vector& min, const Vector& max, int kinds = OEQuery::ALL, const char* tag = nullptr);
    GameObjectList InVirtualObject(GameObject* area, int kinds = OEQuery::ALL, const char* tag = nullptr);
    bool           LineOfSight(const Vector& a, const Vector& b);   // houses and large objects block
    int            Count(const Vector& center, float radius, int kinds = OEQuery::ALL, const char* tag = nullptr);
    // Route queries (road graph and walk grid, docs/sim.md):
    float          DrivingDistance(GameObject* vehicle, const Vector& to);   // < 0: unreachable
    float          DrivingTime(GameObject* vehicle, const Vector& to);       // seconds, with the vehicle's speed
    GameObject*    NearestByRoad(const Vector& to, int kinds, const char* tag = nullptr, int max_candidates = 8);
}
```
Results sorted by distance, filters (kind, tag, owner, hidden excluded unless asked) applied
inside the index walk. `NearestByRoad` takes the nearest few by straight line and runs the
road search only on those, with a cache per (road node, destination) for the tick.

**Done when:** queries match a brute-force reference in randomized tests, the budgets hold on
KH freeplay, and the fire module uses the shared index.

## E3 — Tags and fast lookup (`OETags`)

**Status:** built (2026-12-16, D-098). How it works: [sim.md](sim.md) "Tags"; for
modders: [modding/openemery-api.md](modding/openemery-api.md). `OEQuery` filters by tag. Tags
in prototype and map data (sidecar files) come with the editor's native format
(`docs/editor-plan.md`, being written), not now.

**Replaces:** name prefixes as categories (`HasNamePrefix`), scanning every object for "the
station 3 garage", hidden helper objects as markers.

**API:**
```cpp
namespace OETags {
    void Add(GameObject* o, const char* tag);
    void Remove(GameObject* o, const char* tag);
    bool Has(GameObject* o, const char* tag);
    GameObjectList Find(const char* tag);                       // all objects with the tag
    GameObject*    FindFirst(const char* tag);
    int            Count(const char* tag);
    GameObjectList FindAll(const char* tags_csv);               // objects with every listed tag
}
```
**Sim:** tags are interned `KeyId`s; per object a small sorted vector of tag ids; an inverted
index tag → object set (dense set, O(1) add and remove). Spatial queries take a tag filter
(E4) by checking the object's tags during the index walk.

**Tags from data, not only scripts:** prototypes and maps could carry tags (a TOML sidecar,
like the lights' step 8 plan, or a map layer), so a modder tags fire stations once instead of
in a start-up script. That needs the sidecar format decision (D-083 step 8); plan for it,
build it when the sidecar exists.

**Done when:** `Find` is O(result size), tag filters in E4 work, the HUD inspector shows tags.

## E5 — Real timers (`OETimer`)

**Status:** built (2026-12-16, D-099). How it works: [sim.md](sim.md) "Timers"; for
modders: [modding/openemery-api.md](modding/openemery-api.md). What differs from the sketch
below: the timers are a set sorted by (tick, id), so that cancelling leaves nothing behind;
a callback's parameters are checked with its name; views get the first 128 timers for the
debug HUD. Not done of "Done when": no mod's siren was rewritten, and the 1,000-timer budget
is not measured.

**Replaces:** commands that re-execute themselves with `PushActionWait` + `ExecuteCommand`,
endless polling loops, hidden objects that exist only to wait.

**Callbacks (decided here, reused by E6):** a callback is a function in a loaded script,
named by the script (`ScriptId` of the caller, recorded automatically) and a function or
method name: `"OnSirenTick"` for a free function, `"VCmdSiren::OnTick"` for a method of a
command object. The host already calls both by name (`LegacyScriptHost::call_function`,
`call_method`). Arguments are fixed and simple: the owner object (or null), the timer or
event id, and an int user value. Names are resolved once at registration (a missing
function is refused and logged, not discovered when the timer fires).

**API:**
```cpp
namespace OETimer {
    int  After(float seconds, const char* callback, GameObject* owner = nullptr, int user = 0);
    int  Every(float seconds, const char* callback, GameObject* owner = nullptr, int user = 0, float first = -1.0f);
    void Cancel(int timer);
    void CancelAll(GameObject* owner);
    bool IsActive(int timer);
    float Remaining(int timer);
    void SetPaused(int timer, bool paused);
}
```
**Sim:** a timer wheel or binary heap keyed by tick (game time, so pause and the speed buttons
apply; 20 Hz tick, so the resolution is 50 ms, documented). Due timers run at a fixed point in
the tick, in due order then id order, so runs are reproducible. A callback that throws or runs
too long is ended like any script call (the host's existing guard) and the timer stays
registered unless `After`. Owner deleted → its timers cancelled. Limits per script and world.

**Done when:** a script re-implements a siren-style repeat with `Every` and gives the same
behaviour as the legacy loop, pause stops timers, and 1,000 timers hold the budget.

## E6 — Event bus (`OEEvent`)

**Status:** built (2026-12-16, D-100). Code: `sim/events.hpp`, `src/sim/src/events.cpp`,
`src/script/src/api/event.cpp`, `api/openemery/event.json`; rules: [sim.md](sim.md) "Events";
for modders: [modding/openemery-api.md](modding/openemery-api.md). Differences from the sketch
below: callback signature matches `OETimer` (`void F(GameObject*, int sub, int user)`);
`GetInt2()` added alongside `GetInt()`; handler-raised events dispatch on the next tick (with
depth limit 8); `EventView` (first 128 subscriptions + last 32 events) is replicated at protocol
version 6 for the debug HUD. Budget (1,000 events/tick) not measured yet.

**Replaces:** polling every second for "did this burn / arrive / get damaged / enter the area",
and executing hidden commands on other objects to call functions in another script.

**Engine events** (raised by the sim where the change already happens; the list grows over
time, each with its fixed argument meaning):
`ObjectCreated`, `ObjectDeleted`, `Damaged` (object, amount), `Injured`, `Died`,
`FireStarted`, `FireExtinguished`, `Arrived` (object, path or target), `EnteredArea` /
`LeftArea` (object, virtual object), `Selected` / `Deselected` (object, player),
`CommandExecuted` (object, command name id), `LightChanged` (object, group),
`EnteredVehicle` / `LeftVehicle`, `PlayerJoined` / `PlayerLeft`.

**API:**
```cpp
namespace OEEvent {
    int  Subscribe(const char* event, const char* callback, GameObject* filter_object = nullptr, const char* filter_tag = nullptr);
    void Unsubscribe(int subscription);
    // Custom events between scripts and mods:
    void Raise(const char* event, GameObject* object = nullptr, int user = 0, const char* text = "");
    void RaiseLater(const char* event, float seconds, GameObject* object = nullptr, int user = 0, const char* text = "");
    // Inside a callback:
    GameObject* GetObject();  GameObject* GetOther();  int GetInt();  float GetFloat();  const char* GetText();
}
```
**Sim:** events are recorded into a per-tick queue where they happen (no callback runs inside
sim internals), then dispatched at one fixed point in the tick, after the systems and before
the snapshot, in raise order. Callbacks may raise more events; those go to the same tick's
queue with a depth limit (logged when hit) so two scripts cannot loop forever. Subscriptions
are indexed by event and by object and tag, so an `EnteredArea` for one object does not look
at every subscriber. `EnteredArea`/`LeftArea` come from the spatial index (E4), computed only
for areas that have subscribers.

**Multiplayer:** callbacks run on the server only. Selected events (selection, messages) carry
the player; custom events raised by a client script go through a command with the issuer.

**Done when:** an incident script reacts to `FireExtinguished` and `Arrived` without polling,
two mods exchange a custom event, the debug HUD lists recent events, and the dispatch cost
for 1,000 events per tick holds its budget.

## E7 — Script-made HUD (`OEUI`)

**Status:** built (2026-12-17). Decisions: D-112. Modders' page:
[modding/openemery-api.md](modding/openemery-api.md) "OEUI"; engine: [sim.md](sim.md)
"Script interface"; example mod: `tests/mods/oeui-example`.

**Replaces:** hidden commands and dummy objects used as buttons, hint windows used as
status displays, and command icons that only exist to be clicked (KH's station menus,
BFERF's selection buttons).

**Model.** Elements form trees under panels. Kinds: panel (a window, optional title), row,
column, label, button (text or command icon), list (selectable rows), progress bar, image,
checkbox. Every element has a tooltip. A panel is anchored to a screen edge, a corner or the
centre, with an offset from there toward the middle; a panel, row and column lay their
children out in creation order. Sizes are layout pixels of the original's 1024 × 768 screen,
automatic from the content unless a script sets them.

**State** lives in the sim (`sim::ScriptUiTable` in the `World`) and changes only through
commands. A panel belongs to one player or to everybody (player 0); a panel may be bound to a
game object and dies with it. The server replicates to each client only what that player
sees, in the player part of the state. Elements of a panel for everybody are shared: one
player's tick of a checkbox shows for all.

**API** (ids are positive ints; 0 and -1 mean failure; every function ignores bad ids):
```cpp
namespace OEUI {
    enum Anchor { TOP_LEFT, TOP, TOP_RIGHT, LEFT, CENTER, RIGHT, BOTTOM_LEFT, BOTTOM, BOTTOM_RIGHT };
    int Panel(int anchor, const char* title = "", int player = 0, GameObject* owner = nullptr);
    int Row(int parent);       int Column(int parent);
    int Label(int parent, const char* text, const char* tooltip = "");
    int Button(int parent, const char* text, const char* callback = "", const char* tooltip = "", int user = 0);
    int IconButton(int parent, const char* icon, const char* callback = "", const char* tooltip = "", int user = 0);
    int List(int parent, const char* callback = "", int rows = 6, int user = 0);
    int ProgressBar(int parent, float value = 0.0f, const char* tooltip = "");
    int Image(int parent, const char* path, const char* tooltip = "");
    int CheckBox(int parent, const char* text, bool checked = false, const char* callback = "", const char* tooltip = "", int user = 0);
    // SetText, SetTooltip, SetIcon, SetValue, SetChecked, SetEnabled, SetVisible, SetOffset, SetSize
    // AddItem, SetItem, RemoveItem, ClearItems, ItemCount, Select, GetSelected, GetItemUser, GetItemText
    // Exists, GetText, IsChecked, GetValue, Destroy, DestroyAll (the calling script's), GetPlayer
}
```

**Callbacks** are E5's: `void F(GameObject* owner, int element, int user)` of the script that
made the element. While it runs, the player is the one who clicked
(`OEUI::GetPlayer()`, `OEData::GetLocalPlayer()`). The same click also raises the engine
events `UIClicked` (buttons) and `UIChanged` (list selection, checkbox) with the element id as
`GetInt()`, the row or 0/1 as `GetInt2()` and the element's text as `GetText()`.

**Input path.** A click or toggle is a `cmd::UiInput` from the player; the sim checks that the
player sees the element and that it is visible and enabled, updates it (selection, tick) and
queues the callback, which runs right after the tick's commands (also while paused).

**Client.** `ui::ScriptUi` in `src/ui` lays out and draws with the HUD's own fonts, command
icons and checkbox pictures on dark panels like the HUD's; it takes the mouse over its panels
and shows tooltips. Text that names a string-table entry shows that entry, so mods can
translate.

**Places** (project decision): free windows, extra HUD buttons and tabs, world labels and full-screen
menus.
- `OEUI::Panel(OEUI::COMMAND_BAR)` and `Panel(OEUI::INFO_BAR)` are strips of the HUD above the
  command bar and below the info bar: no frame, the elements side by side.
- `OEUI::Tab(parent, text, panel, tooltip)` is a button that shows and hides a panel, drawn
  pressed while it is shown.
- `OEUI::Panel(OEUI::FULLSCREEN, title)` is a full-screen menu (station management and the
  like): it dims the game, takes all input and closes with its "X" or Escape.
- `OEUI::WorldLabel(object, text, icon)` and `WorldLabelAt(position, text, icon)` are text and a
  picture above a unit or a place, clickable if given a callback; a label dies with its object.

**Pausing** (project decision): `OEUI::SetPause(panel, true)` pauses the game while the panel or menu
is shown, in single-player only (one client connected), never in multiplayer. The server decides
and tells the sim with `cmd::SetMenuPause`; clicks and callbacks still work while paused.

**Limits:** 256 elements and 32 panels per player (and as many for "everybody"), 4096 in a
world, 8 levels, 128 rows in a list, 256 bytes of text, 512 of tooltip; one past a limit is
refused and logged once.

**Done when:** a sample script uses every element, a click reaches it from a client of the
in-process server, two clients see only their own and the shared panels, the layout and
picking have tests, and `oe-viewer --sim` shows the example.

## E8 — Mod settings (`OEConfig`)

**Status:** built (2026-12-17). Decisions: D-113. Modders' page:
[modding/openemery-api.md](modding/openemery-api.md) "OEConfig"; engine: [sim.md](sim.md)
"Mod settings"; example mod: `tests/mods/oeconfig-example`.

**Replaces:** editing constants in scripts, command buttons that only toggle a setting, and
per-mod config tricks kept in dummy objects.

**Declaring.** A mod puts `oeconfig.toml` in its root:
```toml
id = "mymod"              # optional: names the saved file; default: the folder's name
title = "My mod"          # optional: heading on the options page

[[setting]]
key = "mymod.calls"       # letters, digits, "_", "-", "."
type = "bool"             # bool, int, float, choice, string
default = true
label = "Calls"           # 1-3 words
tooltip = "New emergency calls appear"

[[setting]]
key = "mymod.level"
type = "choice"
choices = ["Easy", "Normal", "Hard"]
default = "Normal"
label = "Level"
# int and float also take min, max and step
```
Every mounted folder may have one; keys are one namespace, so mods prefix them, and the first
declaration of a key (the lowest layer) wins.

**Values.** The server reads the declarations and the host's saved values when it starts, before
any script, and keeps them as sim state (`sim::ConfigTable`), replicated to every client. They
are **locked once a map is loaded** (project decision): no script, command or player changes them
during a game, and there is no change event. Saved values that differ from the default go to
`<preferences>/mods/<id>.toml`, never into the mod.

**API:**
```cpp
namespace OEConfig {
    bool Has(const char* key);
    bool GetBool(const char* key, bool def = false);
    int GetInt(const char* key, int def = 0);          // a choice: its index
    float GetFloat(const char* key, float def = 0.0f);
    const char* GetString(const char* key, const char* def = ""); // a choice: its text
}
```

**Options menu** (project decision): the original game's options menu
(`Data/UI/Game/MainMenu/Options/optionsmenu.xml`, loaded from the player's game, never copied)
with a "Mods" tab built from its own pieces: one mod per page, a row per setting with the left
and right arrows of its "Tooltips" row, the help line for tooltips, OK and Cancel. The original
tabs are hidden until OpenEmery has their settings. There is no game main menu yet, so
`oe-viewer` shows it (`--options` before the map, F10 locked during the game); **the real main
menu will reuse it** (`ui::OptionsMenu`, `server::load_mod_config` / `save_mod_config`).
Strings are shown only (no text field yet).

**Bad input.** A file that is not TOML is skipped; a bad setting is left out; a bad or
out-of-range saved value falls back to the default (numbers are clamped to the range). Each
logs one warning.

**Limits:** 512 settings, 32 choices, 64 bytes for keys and labels, 512 for tooltips, 256 for
string values.

**Done when:** a sample mod declares every type, scripts and every client see the saved values,
the menu changes and saves them before a game and only shows them during one, and bad files are
tested.

## E9 — Freeplay callouts (`OECallout`)

**Status:** built (2026-12-17). Decisions: D-114.

**Replaces:** the call managers mods write themselves (KH's `FOXCallManager`, ~5,000 lines;
BFERF's `Zufallseinsatz` in `Bieberfelde.script`), and in mods that use it, KH's "6 menu" of
calls. BFERF and other legacy mods are unchanged.

**How the mods do it today.** KH (read 2026-12-17): a loop about once a second starts a new call
while the current load is below a "call level", picking by weight among the call types that are
switched on (fire, EMS, police), with no second call of a kind that must be alone. The call is
announced at once, but its contents appear only when a crewed unit comes within range, or after
600 s, grown with the waiting time. A fire call ends when nothing burns there; others end when
the people and vehicles named after the call are dealt with. BFERF starts one of 16 events with a
growing chance after a patient reaches hospital, one at a time.

**This is a dispatcher game** (project decision): the player learns of a call through its report, so a
call is **listed as soon as it spawns**. **Revealed** means visible in the world.

A callout type is a script `object` with any of:
```cpp
object TrashFire : CommandScript
{
    bool OnSetup(int call);                      // choose the place; false cancels
    void OnSpawn(int call);                      // make the things, add the objectives
    void OnReveal(int call);                     // it can be seen now
    void OnArrived(int call, GameObject* unit);  // the first unit reached the place
    void Process(int call);                      // every second while the call runs
    void OnEnd(int call, bool success);          // and clean up
};
OECallout::Register("TrashFire", 3.0f, "fire");  // weight 3, category "fire"
```

- **Choosing.** While random calls are on, a new one starts a random time (between the
  interval's ends) after the last, if fewer than the maximum run; the type is picked by weight
  among those whose category is on and whose own limit (and the category's) is not reached.
  `OECallout::Start(name)` starts one now. The pick and the times use the freeplay director's
  RNG (S7), so a seed gives the same calls.
- **Report and reveal.** After `OnSpawn` the call is reported (the message and freeplay event of
  S7, and the callout list). It is visible at once unless `OnSetup` calls
  `Hide(call, delay, radius)`: then what it made is hidden (flames too) until `delay` seconds
  passed (if >= 0), a player's unit comes within `radius` (if > 0) or the script calls `Reveal`.
  Hidden things burn and bleed all the same.
- **Arrival.** The first player unit within the arrival radius of a revealed call.
- **Callout list.** A panel in the top HUD, opened and closed with **Tab**: a row per call with
  its name, the time since the report, and the casualties and fires linked to it as icons with
  counts. A click on the name moves the camera there, revealed or not. The colour is the
  urgency: **red** escalating or a life in danger, **orange** active, **grey** handled. The
  engine decides; `SetUrgency` overrides.
- **Escalation.** While no unit has arrived, the engine makes the call worse: the fire catches
  something near and casualties lose life until they die. Per call on or off, and how fast
  (`SetEscalation`); `Process` can add its own steps. A call can fail.
- **Objectives** are what the player has to do; there is no list of who is on scene or on the
  way, and no ETA. Fire (nothing burns on the object or around it), casualty (healed or taken
  away; failed if dead), rescue (carried, in a player's vehicle, or taken away; failed if dead),
  arrest (arrested; failed if dead or gone), and a task the script completes. When all are done,
  the call ends, successful if none failed. A call without objectives ends only by `End`.
- **Cleanup is the modder's** (project decision): `OnEnd` decides. Helpers: `RemoveSpawned(call,
  delay)` and `RemoveSpawnedOutOfView(call)` (each thing once no player's unit or view is near).
  What a player owns, carries or transports is left.

**State** is sim state (`sim::CalloutTable`), changed only by commands; the methods run on the
server inside the tick. The list is replicated (`Snapshot::callouts`).

**Not included:** ETA and unit tracking, caller voices, and BFERF's own trigger (a call after a
patient reaches hospital: a script can do it with `Start`).

**Limits:** 256 types, 64 running calls, 64 objectives and 256 things of a call.

**Done when:** a sample mod (under `tests/`) runs a callout of each reveal kind from report to
cleanup, the list shows and jumps to them, the pick is reproducible from a seed, and bad input
is refused.

## First user: KH

Kralovske Hradiste is the mod that adopts these features first (project decision, 2026-12-16); BFERF stays
unchanged. Which hacks of KH each feature replaces, in what order and with what risk:
[kh-plan.md](kh-plan.md).

The bundle of commands and utilities built on these features (separate repo, CC0, clean-room): [core-bundle-plan.md](core-bundle-plan.md).

## Documentation for modders

When E1 is built, start `docs/modding/openemery-api.md`: one page for modders (not engine
developers) with each namespace, short examples, and "old way → new way" pairs taken from
the mod-hacks survey. Every later feature adds its section there in the same change.

## Open questions

- Should mods be able to read each other's keys (cooperation between mods) or should a mod
  only see its own prefix? Plan: open by default, documented convention.
- Should stores, tags and timers survive in save games once OpenEmery has its own saves?
  Plan: yes, designed for it, built with saves.
- Tags in prototype and map data need the sidecar format (lights step 8 decides TOML): one
  sidecar format for both?
