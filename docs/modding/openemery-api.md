# OpenEmery script API, for modders

Functions that OpenEmery adds to the original script API. They replace tricks mods need in
the original game. The original engine does not know them, so a script that should still run
there guards every use:

```cpp
#ifdef OPENEMERY
    OEData::SetBool(Caller, "mymod.siren", true);
#else
    Caller->AssignCommand("DUMMYHasSiren");
#endif
```

## Startup scripts

A mod can run code on every map (free play, mission, plain map, multiplayer) without a command
or a mission script: every file `Scripts/OpenEmery/*.script` in the mounted folders (not in
subfolders) is loaded after the map's own scripts have started, and its global `OnLoad()` is
called once. The original engine never looks in that folder, so the files need no `#ifdef`.

| Point | Behaviour |
|---|---|
| Order | the order of the mounted files; a mod's file replaces one of the same path |
| `OnLoad()` | optional; subscribe to events, build a panel, set up `OEData` |
| Errors | a script that fails to load or whose `OnLoad()` fails is a note in the log; the others still run |
| Map change | on a mission's next map the scripts stay loaded with their globals, and `OnLoad()` runs again, so subscriptions are made anew |

```cpp
void OnGo(GameObject *Obj, int Sub, int User)
{
    OEData::AddInt(NULL, "mymod.goes", 1);
}

void OnLoad()
{
    OEEvent::Subscribe("mymod.go", "OnGo");
}
```

To try it without clicking, `oe-viewer --sim --script-event mymod.go,3,text` raises the event one
second after the start, as `OEEvent::Raise` would (repeatable).

## OEData: values on objects, for the game and per player

Every game object (vehicle, person, house, object) can carry named values, and so can the
game as a whole and each player. The engine keeps them, shows them in the debug HUD and sends
them to the other players.

A key is a short text, best written `"<mod>.<name>"`: `"bferf.fms"`, `"kh.station"`. The
prefix keeps mods apart (every mod can read every key) and groups the values in the HUD.
Keys count upper and lower case.

### On an object

| Function | What it does |
|---|---|
| `Has(o, key)` | whether the object has a value under this key |
| `Remove(o, key)` | drops it |
| `SetInt(o, key, v)`, `GetInt(o, key, def = 0)` | whole numbers |
| `SetFloat(o, key, v)`, `GetFloat(o, key, def = 0.0f)` | numbers with a fraction |
| `SetBool(o, key, v)`, `GetBool(o, key, def = false)` | yes or no |
| `SetString(o, key, v)`, `GetString(o, key, def = "")` | text, up to 4096 bytes |
| `SetVector(o, key, v)`, `GetVector(o, key)` | a position or direction (0, 0, 0 if missing) |
| `SetObject(o, key, other)`, `GetObject(o, key)` | another object; `NULL` if none or deleted |
| `AddInt(o, key, delta)` | adds to a whole number (a missing one is 0) and returns the result |
| `GetKeys(o, prefix = "")` | how many of the object's keys start with `prefix` |
| `GetKey(o, prefix, index)` | the name of one of them, in alphabetical order; `""` past the end |
| `SetPrivate(key)` | this key stays on the server (below) |

All of them are in `namespace OEData`; `o` and `other` are `GameObject*`.

```cpp
// A counter per vehicle: how often it was sent out.
int calls = OEData::AddInt(Vehicle, "mymod.calls", 1);

// Which house this engine is assigned to. No name prefixes, no search.
OEData::SetObject(Engine, "mymod.house", House);
GameObject* h = OEData::GetObject(Engine, "mymod.house");
if (h != NULL) {
    Engine->PushActionMove(ACTION_NEWLIST, h->GetPosition());
}

// Everything the object carries under "mymod.".
for (int i = 0; i < OEData::GetKeys(Engine, "mymod."); i++) {
    System::Log("%s", OEData::GetKey(Engine, "mymod.", i));
}
```

### For the whole game

The same functions with `Global` in the name and no object: `HasGlobalKey(key)`,
`RemoveGlobalKey(key)`, `SetGlobalInt(key, v)`, `GetGlobalInt(key, def = 0)`, likewise
`Float`, `Bool`, `String`, `Vector` and `Object`, `AddGlobalInt(key, delta)`,
`GetGlobalKeys(prefix = "")` and `GetGlobalKey(prefix, index)`.

```cpp
// How many calls have come in, known to every script and every player.
int number = OEData::AddGlobalInt("mymod.calls", 1);
```

### For one player

The same again with `Player` in the name and the player's number first: `HasPlayerKey(player,
key)`, `RemovePlayerKey(player, key)`, `SetPlayerInt(player, key, v)`,
`GetPlayerInt(player, key, def = 0)`, …, `GetPlayerKeys(player, prefix = "")`,
`GetPlayerKey(player, prefix, index)`.

`OEData::GetLocalPlayer()` is the number of the player the script is acting for. Players are
numbered from 1; the host, and so the player of a single-player game, is 1.

- In `CheckPossible`, `CheckTarget` and `PushActions` it is the player who is looking or
  ordering.
- In scripts that nobody asked for (timers, missions, commands an action list runs later) it
  is the host. If such a script needs the player who gave the order, store the number in
  `PushActions`, for example `SetInt(Caller, "mymod.by", OEData::GetLocalPlayer())`.

```cpp
// Which call desk this player has open.
OEData::SetPlayerInt(OEData::GetLocalPlayer(), "mymod.desk", 2);
```

Every player's game gets every player's values, so a panel can show what the others do. Use a
private key for what they must not know. A player who leaves and joins again under the same
name finds their values; they last until the game ends, not in the next one.

### Old way, new way

| In the original | With OEData |
|---|---|
| A dummy command as a flag: `AssignCommand("DUMMYHasSiren")`, `HasCommand("DUMMYHasSiren")` | `SetBool(o, "mymod.siren", true)`, `GetBool(o, "mymod.siren")` |
| Taking the flag away: `RemoveCommand("DUMMYHasSiren")` | `Remove(o, "mymod.siren")` |
| A state spread over several dummy commands (`State1`, `State2`, `State3`) | one `SetInt(o, "mymod.state", 2)` |
| A number in the object's name (`"RTW_3"`), read by comparing names | `SetInt(o, "mymod.number", 3)` |
| `SetUserData` for everything, one number per object shared by all mods | a key per thing, per mod |
| An invisible helper object that holds a value or marks a place | `SetVector` or `SetObject` on the object that needs it |
| An invisible object placed on the map only to be a global variable | a global value (below) |
| One global script variable, or one per player slot | a global or a player value: kept by the engine, visible in the HUD, sent to everybody |

A counter the old way needs a hidden object on every map, and every script has to find it:

```cpp
// Old: "mymod_counter" is an invisible vehicle that exists only to hold one number.
VehicleList list("mymod_counter");
Vehicle* counter = list.GetVehicle(0);
counter->SetUserData(counter->GetUserData() + 1);
```

```cpp
// New: nothing on the map.
OEData::AddGlobalInt("mymod.calls", 1);
```

### Rules

- **A missing key or a value of another type** gives the default. `GetInt` of a value set with
  `SetFloat` is "another type". The first time a key holds another type, the script's messages
  say so; a key that is not there is silent (a first read is normal), unless the game runs with
  `OE_VIEWER_VERBOSE` set.
- **A null or deleted object**, or a player number outside 1 to 63, is ignored: writes do
  nothing, reads give the default.
- **Deleting an object drops its values.** Changing its prototype keeps them.
- **Text you get back** (the `…String` and `…Key` getters) is a copy that stays valid for the next 63
  calls of these functions, even if the value changes meanwhile. Copy it (for example
  with `snprintf`) to keep it longer.
- **Limits:** 128 keys on an object, 4096 global keys, 512 per player, 128 bytes for a key,
  4096 different key names in a game. A write beyond a limit changes nothing and is reported
  in the script's messages. Key names are not freed: number things by slots you use again
  (`mymod.call.3.type`), not by an ever-growing number.
- **Multiplayer:** every player's game gets the values. `SetPrivate("mymod.cause")` keeps one key, wherever it is used, on the server: use it for
  what players must not learn from their own PC. Call it before or after writing; a key made
  private stays private until the game ends.

## OETags: tags on objects

A tag is a name on an object that says what it is or what it is for: `"kh.medic"`,
`"mymod.station3"`, `"mymod.evacuate"`. An object can carry many, any number of objects can
share one, and the engine keeps a list per tag, so finding them does not search the map.

| Function | What it does |
|---|---|
| `Add(o, tag)` | gives the object the tag (nothing if it has it) |
| `Remove(o, tag)` | takes it away |
| `Has(o, tag)` | whether it has it |
| `Find(tag)` | every object with the tag, oldest first |
| `FindFirst(tag)` | the oldest one |
| `Count(tag)` | how many there are |
| `FindAll("a,b")` | the objects that have all of the listed tags |

### Old way, new way

A name prefix as a category, and a search of the whole map for it:

```cpp
// Old: every fire engine of the mod is named "fw_...".
GameObjectList all = Game::GetGameObjects();
for (int i = 0; i < all.GetNumObjects(); i++) {
    GameObject* o = all.GetObject(i);
    if (o->HasNamePrefix("fw_")) {
        // ...
    }
}
```

```cpp
// New: tagged once, when the script creates or first sees the vehicle.
OETags::Add(Engine, "mymod.fire_engine");

GameObjectList engines = OETags::Find("mymod.fire_engine");
for (int i = 0; i < engines.GetNumObjects(); i++) {
    GameObject* o = engines.GetObject(i);
    // ...
}
```

| In the original | With OETags |
|---|---|
| `HasNamePrefix("fw_")` as "is a fire engine" | `Has(o, "mymod.fire_engine")` |
| A loop over `GetGameObjects` for the objects of a kind | `Find`, `Count` |
| Two kinds at once, by clever names (`fw_st3_...`) | two tags and `FindAll("mymod.engine,mymod.station3")` |
| Hidden helper objects that mark a place or a group | a tag on the objects that matter |
| Nearest of a kind, by a loop with distances | `OEQuery::Nearest(pos, radius, kinds, "mymod.medic")` |

### Rules

- A tag is 1 to 128 bytes of text, without commas and without spaces at its ends. Upper and
  lower case count. Start it with your mod's name, as with keys.
- `Find`, `Count` and `FindAll` include hidden objects; `OEQuery` includes them only with
  `OEQuery::HIDDEN`.
- A null or deleted object is ignored. **Deleting an object drops its tags**; changing its
  prototype keeps them.
- **Limits:** 32 tags on an object, 100,000 in a game. Tag names and `OEData` key names share
  the 4096 different names of a game. A write beyond a limit changes nothing and is reported
  in the script's messages.
- **Multiplayer:** every player's game gets the tags. `OEData::SetPrivate("mymod.suspect")`
  keeps the tag of that name, like the key, on the server.

## OETimer: doing something later, or every so often

A timer calls a function of your script after a time, once or again and again. The unit does
nothing meanwhile: no action, no hidden helper object, no command that runs itself.

| Function | What it does |
|---|---|
| `After(seconds, callback, owner, user)` | calls `callback` once, `seconds` from now; returns the timer's number |
| `Every(seconds, callback, owner, user, first)` | calls it every `seconds`; the first time after `first` seconds (left out: after `seconds`) |
| `Cancel(timer)` | stops it for good |
| `CancelAll(owner)` | stops every timer of an object |
| `IsActive(timer)` | whether it is still going (paused counts) |
| `Remaining(timer)` | seconds until the next call, `0` if not active |
| `SetPaused(timer, paused)` | holds it, or lets it go on with the time it had left |

**The callback** is a function of the script that starts the timer, written `"OnTick"`, or a
method of one of its objects, written `"CmdSiren::OnTick"`. It takes three parameters:

```cpp
void OnTick(GameObject *Owner, int Timer, int User)
```

`Owner` is the object the timer was started for (for a timer without one, an object whose
`IsValid()` is false), `Timer` its number, `User` the number given to `After` or `Every`.

### Old way, new way

A command that repeats by queuing itself:

```cpp
// Old: one step, wait, run the same command again, for ever.
object CmdSiren : CommandScript
{
    void PushActions(GameObject *Caller, Actor *Target, int childID)
    {
        // ... one step ...
        Caller->PushActionWait(ACTION_APPEND, 1.0);
        Caller->PushActionExecuteCommand(ACTION_APPEND, "CmdSiren", Caller, 0, false);
    }
};
```

```cpp
// New: the command starts a timer once, and the step is a method it calls.
object CmdSiren : CommandScript
{
    void PushActions(GameObject *Caller, Actor *Target, int childID)
    {
        OETimer::Every(1.0, "CmdSiren::Step", Caller);
    }

    void Step(GameObject *Owner, int Timer, int User)
    {
        // ... one step ...
        // when it is over:
        // OETimer::Cancel(Timer);
    }
};
```

**One difference matters.** The old loop sat in the unit's action list, so a new order ended
it. A timer goes on whatever the unit does: stop it with `Cancel` or `CancelAll` when your
mod's rules say so.

| In the original | With OETimer |
|---|---|
| `PushActionWait(n)`, then the command executes itself | `Every(n, ...)` |
| `PushActionWait(n)`, then a command that does the next thing | `After(n, ...)` |
| A hidden object that only waits, or that polls every second | `After` or `Every` without an owner |
| `childID` or the object's name as the step number | the `User` number, or `OEData` on the owner |

### Rules

- **Time is game time.** A paused game holds every timer; a faster game speed runs them
  faster. The game counts in ticks of 0.05 s: a time is rounded up to whole ticks, and is at
  least one tick.
- Timers due in the same tick run in the order of their due time, then of their numbers. A
  timer started inside a callback runs in a later tick.
- `After` and `Every` return `0` when they cannot: no such callback, other parameters, an
  owner that is no object, a time below 0 or above a million seconds, or a limit. The reason
  is in the script's messages, once. Start timers from `OnLoad`, commands or callbacks, not
  from an object's constructor.
- **Deleting the owner stops its timers**; changing its prototype keeps them.
- Inside the callback of an `After` timer, `IsActive` is already false.
- A callback that fails is in the script's messages; an `Every` timer keeps going.
- An object of a command script is one for all units: keep what differs per unit in `OEData`
  on the owner, not in members.
- **Limits:** 2048 timers of a script, 4096 in a game. More than 256 due in one tick wait for
  the next.
- **Multiplayer:** timers run on the server only, like all scripts.

## OECamera: whose camera a script moves

In multiplayer a `Camera::` call of a script (shots, follow, shake, locks, a cut-scene) moves the camera of
**one player**; the others keep theirs. By default that is the player the script answers (who caused the
call), else the host: the player of the mission. A script can name another.

| Function | What it does |
|---|---|
| `SetTargetPlayer(player)` | the `Camera::` calls and `Mission::StartCutScene` that follow act on this player (1 is the host) |
| `ClearTargetPlayer()` | back to the default |
| `GetTargetPlayer()` | the player the calls act on now |

`Camera::GetRotation`, `IsCameraTransitioning` and the other questions answer for the same player.
Single-player scripts never need it. Guard calls with `#ifdef OPENEMERY` in scripts that also run in the original.

## OEEvent: reacting to what happens

Subscribe to engine events (fires, arrivals, injuries, virtual areas, commands) or custom
events raised by scripts, without polling every second.

| Function | What it does |
|---|---|
| `Subscribe(event, callback, filterObject, filterTag)` | registers `callback` for `event` (optionally only when the primary object is `filterObject` or has `filterTag`); returns the subscription id or `0` |
| `Unsubscribe(subscription)` | stops a subscription |
| `Raise(event, object, user, text, extra)` | queues a custom event for this tick's dispatch (or next tick if raised inside a handler) |
| `RaiseLater(event, seconds, object, user, text, extra)` | queues a custom event to dispatch after `seconds` |
| `GetObject()` | inside a handler: the event's primary object |
| `GetOther()` | inside a handler: the secondary object (e.g. vehicle in `EnteredVehicle`, attacker in `Damaged`) |
| `GetInt()` | inside a handler: the `user` int (same as the 3rd callback parameter) |
| `GetInt2()` | inside a handler: the `extra` int |
| `GetFloat()` | inside a handler: the float payload (e.g. damage amount) |
| `GetText()` | inside a handler: the text payload (e.g. virtual object name, command name, custom text) |
| `GetPoint()` | inside a `VehicleImpact` handler: where on the bodywork the blow landed (zero elsewhere) |
| `GetDirection()` | inside a `VehicleImpact` handler: unit vector into the vehicle, level (zero for a blow from above or below, and elsewhere) |

**The callback** has the same signature as `OETimer`:

```cpp
void OnEvent(GameObject *Object, int Subscription, int User)
```

### Engine events

- `ObjectCreated`, `ObjectRemoved` (`GetObject()`)
- `FireStarted`, `FireExtinguished` (`GetObject()`, `GetInt()` = fire id)
- `ResponseApproach` fires on automatic downgrade from lights and siren to lights. `GetFloat()` gives distance to destination. Set per-vehicle `OEData::SetFloat(v, "oe.response.approach", distance)` to override the default 2500 world units. Zero disables the approach slowdown and siren cutoff.
- `ResponseBlocked` fires when a responding vehicle reaches one second of low speed while held by another vehicle outside the approach zone. `GetOther()` identifies the blocker. Set `OEData::SetBool(v, "oe.response.yield", false)` to disable ambient traffic making way (pulling over and stopping, both directions) for this responder. Yielding defaults to enabled.
- `ResponseInterrupted` signals a stop, cleared actions, replacement of a responding move by a different action, hiding or switching off the blue light via SetLight.
- `SoundEnded` reports an attached sample by handle in `GetInt()`. `GetInt2()` is 1 on natural completion or 0 on explicit stop. Handle comparisons protect replacement sounds from delayed notifications.
- `Arrived` (`GetObject()` finished `Move`, `FollowPath`, or `FlyTo`; `GetInt()` = 1 on success)
- `EnteredArea`, `LeftArea` (`GetObject()`, `GetText()` = virtual object name)
- `Damaged` (`GetObject()`, `GetOther()` = attacker if any, `GetFloat()` = amount)
- `Injured`, `Died` (`GetObject()`, `GetInt()` = injury reason)
- `EnteredVehicle`, `LeftVehicle` (`GetObject()` = person, `GetOther()` = vehicle)
- `CommandExecuted` (`GetObject()` = caller, `GetOther()` = target, `GetText()` = command name, `GetInt()` = childID)
- `LightChanged` (`GetObject()`, `GetInt()` = light kind)
- `Selected`, `Deselected` (`GetObject()`, `GetInt()` = player id)
- `ArrestStarted`, `Arrested` (`GetObject()` = suspect, `GetOther()` = officer)
- `ArrestResisted` (`GetObject()` = suspect, `GetOther()` = officer, `GetInt()` = `ARREST_*` outcome)
- `ArrestFailed` (`GetObject()` = suspect, `GetOther()` = officer, `GetInt()` = `ARRESTFAIL_*` reason)
- `GaveUp` (`GetObject()` = the person, `GetOther()` = who beat it, if anyone)
- `VehicleImpact` (`GetObject()` = a vehicle with a body that was struck, `GetOther()` = the other vehicle, invalid for
  scenery; `GetFloat()` = change of its speed in units per second, at least 60; `GetPoint()`, `GetDirection()`;
  `GetText()` = `driving` if it was on its way by its own orders when it was drawn in (they are gone), else empty).
  At most one per vehicle and other in one tick. See [OEPhysics](#oephysics-vehicles-that-collide).
- `VehicleAtRest` (`GetObject()` = a vehicle the engine let go of, `GetInt()` = 1 if it came to rest, 0 if time ran out,
  `GetText()` as in `VehicleImpact`). A car that was `driving` stays there without orders: give it new ones or remove it.
- `ScenePhase` (`GetObject()` = vehicle, `GetText()` = scene, `GetInt()` = phase), `SceneDone` and `SceneCancelled`
  (`GetText()` = scene), and `SceneEvent` (`GetText()` = the `event` of a phase of `scenes.toml`, `GetInt()` = phase),
  raised at the end of that phase

### Old way, new way

Polling whether an object started burning with a self-queuing command vs subscribing to `FireStarted`:

```cpp
// Old: poll in a loop with PushActionWait + PushActionExecuteCommand.
object CmdWatchFire : CommandScript
{
    void PushActions(GameObject *Caller, Actor *Target, int childID)
    {
        if (Caller->IsBurning()) {
            // react to fire
            return;
        }
        Caller->PushActionWait(ACTION_APPEND, 0.5);
        Caller->PushActionExecuteCommand(ACTION_APPEND, "CmdWatchFire", Caller, 0, false);
    }
};
```

```cpp
// New: subscribe once; the engine calls OnFire when it ignites.
void OnFire(GameObject *Obj, int Sub, int User)
{
    // react to fire
    OEEvent::Unsubscribe(Sub);
}

// At setup:
OEEvent::Subscribe("FireStarted", "OnFire", MyBuilding);
```

### Rules

- Events are queued during the tick and dispatched once at the end of the tick, in raise order;
  matching subscriptions run in subscription id order.
- Events raised inside a handler dispatch on the next tick, up to depth `8` (beyond that, dropped
  with a warning).
- **Deleting `filterObject` removes its subscriptions**; changing its prototype keeps them.
- A handler that fails 3 times in a row is unsubscribed with a warning.
- **Limits:** 4096 subscriptions per game, 2048 per script, 1024 events dispatched per tick
  (excess waits for the next tick).
- **Multiplayer:** handlers run on the server only.

## OEQuery: finding objects

"Which vehicles are near this fire", "who is the closest free medic", "what stands in the
parking area": the engine keeps every object sorted by place, so it answers without the script
walking the whole map. A query changes nothing in the game.

| Function | What it gives |
|---|---|
| `InRadius(center, radius, kinds, tag, owner)` | the objects within `radius` |
| `Count(center, radius, kinds, tag, owner)` | how many those are, without making a list |
| `Nearest(from, maxRadius, kinds, tag, exclude, owner)` | the closest one, leaving out `exclude` |
| `InBox(min, max, kinds, tag, owner)` | the objects inside a rectangle, listed from its middle |
| `InVirtualObject(name or area, kinds, tag, owner)` | the objects touching a virtual object of the map: all of that name, or the one `Actor` |
| `LineOfSight(a, b)` | whether no house or large object stands between two points |
| `DrivingDistance(unit, to)` | estimated route length by street, without live traffic or detours. A person walks. A negative value means no route was found |
| `DrivingTime(unit, to)` | the same at the unit's top speed, in seconds |
| `NearestRoadPoint(position)` | closest land road centre line point within 50,000 world units, or the input position if none is found |
| `NearestByRoad(to, kinds, tag, maxCandidates, owner)` | the unit with the shortest way to `to`, of the `maxCandidates` (8) nearest in a straight line |
| `IsClearRun(from, to, width, ignore)` | whether a strip `width` wide is free land: no walls, large objects, standing vehicles (but `ignore`), steep slope, water or bridge edge. Up to 20000 units long, 2000 wide |
| `JunctionCount(center, radius)` | road places where three or more streets meet within `radius` (at most 64) |
| `Junction(center, radius, index)` | one of them, nearest first; `center` if the index is out of range |
| `RoadArmCount(at)` | streets leaving the road node nearest to `at` (at most 8) |
| `RoadArm(at, index)` | the heading of one of them, in radians; 0 if the index is out of range |

All but `center`, `radius`, `from`, `min`, `max`, `to` and the area have defaults, so
`OEQuery::Nearest(pos, 5000)` is a complete call (`NearestByRoad` also needs `kinds`).

- **kinds**: `OEQuery::PERSONS`, `VEHICLES`, `HOUSES`, `OBJECTS`, joined with `|`; `ALL` (the
  default) is all four. Add `OEQuery::HIDDEN` to find hidden objects too, people inside
  vehicles and buildings among them.
- **owner**: a player number, `0` for objects nobody owns, `-1` (the default) for anyone's.
- **tag**: only objects with this tag (`OETags`); `NULL` or `""` for any.
- **Order**: nearest first. Distances are on the ground, height is ignored, and an object is
  where its position is, however large.
- **Nothing found**: an empty list, or an object whose `IsValid()` is false.
- **LineOfSight** is rough: houses and large objects count as round, a bit narrower than
  they are, and hills are not looked at.
- **Routes** cost far more than the other queries (a search over the streets each). Ask when
  you need to, not for every unit on the map. `NearestByRoad` only considers units that can
  move, busy ones included: check that yourself.

### Old way, new way

The closest ambulance to a victim. The old way looks at every object of the map, and many
scripts do it every second:

```cpp
GameObjectList all = Game::GetGameObjects();
GameObject* best = NULL;
float bestDistance = 1000000.0;
for (int i = 0; i < all.GetNumObjects(); i++) {
    GameObject* o = all.GetObject(i);
    if (!StrCompare(o->GetName(), "rtw") == 0) {
        continue;
    }
    Vector d = o->GetPosition() - victim->GetPosition();
    if (d.GetLength() < bestDistance) {
        bestDistance = d.GetLength();
        best = o;
    }
}
```

```cpp
// New: the closest vehicle of the player, by the road if it has to drive there.
GameObject* best = OEQuery::NearestByRoad(victim->GetPosition(), OEQuery::VEHICLES, NULL, 8, 1);
```

| In the original | With OEQuery |
|---|---|
| `GetGameObjects` and a loop comparing distances | `InRadius`, `Nearest` |
| Counting what is near with the same loop | `Count` |
| A dummy virtual object and `CollectObstaclesOnVirtualObject` | `InVirtualObject` (still of a virtual object), or `InBox` without one |
| Straight-line distance as a guess at who arrives first | `DrivingTime`, `NearestByRoad` |

## OEUI: script-made HUD

Scripts make their own panels, buttons, lists and bars, drawn in the HUD's look. They replace
hidden commands, dummy objects used as buttons and hint windows used as status displays.
A working example with every element: `tests/mods/oeui-example` in the source.

```cpp
int panel = OEUI::Panel(OEUI::TOP_LEFT, "Station");
OEUI::Label(panel, "Crews ready", "Crews waiting at the station");
OEUI::Button(panel, "Send", "OnSend", "Send an engine");

// The callback: the panel's object (or NULL), the clicked element and its `user` number.
void OnSend(GameObject* owner, int element, int user)
{
    OEUI::SetText(element, "Sent");
    OEUI::SetEnabled(element, false);
}
```

**Keep labels to one to three words** and put the explanation into the tooltip.

### Making elements

Every function returns the element's number, or `0` if it could not be made (a warning in the
log says why). Numbers are never reused within a game.

| Function | What it makes |
|---|---|
| `Panel(anchor, title = "", player = 0, owner = NULL)` | a window; everything else goes into one |
| `Row(parent)`, `Column(parent)` | a box whose children stand side by side, or below each other |
| `Label(parent, text, tooltip = "")` | a line of text |
| `Button(parent, text, callback = "", tooltip = "", user = 0)` | a button with text |
| `IconButton(parent, icon, callback = "", tooltip = "", user = 0)` | a button with a command icon, by the icon's name (`"extinguish"`) |
| `List(parent, callback = "", rows = 6, user = 0)` | selectable rows; more than `rows` scroll |
| `ProgressBar(parent, value = 0.0f, tooltip = "")` | a bar, 0 to 1 |
| `Image(parent, path, tooltip = "")` | a picture of the game or the mod |
| `CheckBox(parent, text, checked = false, callback = "", tooltip = "", user = 0)` | a tick box |
| `Tab(strip, text, panel, tooltip = "")` | a button that shows and hides `panel`, drawn pressed while it is shown |
| `WorldLabel(object, text, icon = "", player = 0, callback = "", user = 0)` | text and a picture above a unit or object in the 3D world |
| `WorldLabelAt(position, text, icon = "", player = 0, callback = "", user = 0)` | the same above a point of the world |

- **anchor**: `OEUI::TOP_LEFT`, `TOP`, `TOP_RIGHT`, `LEFT`, `CENTER`, `RIGHT`, `BOTTOM_LEFT`,
  `BOTTOM`, `BOTTOM_RIGHT`. Panels on the same anchor without an offset stand below each other.
  Three more are places in the HUD, see "Where an element can be" below.
- **player**: who sees the panel, `0` for everybody. A panel for everybody is one panel: a tick
  or a picked row shows for all.
- **owner**: a game object. The panel is removed with it, and the callbacks get it.
- **Text** that is the name of a string-table entry shows that entry, so a mod can translate.

### Where an element can be

- **Free window:** a panel on one of the nine screen anchors.
- **HUD strip:** `Panel(OEUI::COMMAND_BAR)` is a row above the command bar (the unit's
  commands), `Panel(OEUI::INFO_BAR)` a row above the info panel (the selected unit). A strip has
  no frame; its elements (usually `Tab`s and buttons) stand side by side, and the strips of one
  part stand next to each other. A tab shows or hides a panel of your own: a window, or a menu.
- **Full-screen menu:** `Panel(OEUI::FULLSCREEN, "Title")` fills the screen's middle, dims the
  game, takes all input and has an "X"; the X and Escape hide it (a `UIClicked` event with the
  panel's number). Make it hidden (`SetVisible(menu, false)`) and open it with a `Tab` or
  `SetVisible(menu, true)`. Station management is such a menu.
- **World label:** text and an optional picture above a unit (`WorldLabel(object, ...)`, it
  hangs above the object's head and goes when the object does) or above a place
  (`WorldLabelAt(position, ...)`). It is clickable only if it has a callback, otherwise the
  pointer goes through it. A label is not a panel: it takes no children and does not count
  toward the 32 panels.

```cpp
int strip = OEUI::Panel(OEUI::COMMAND_BAR);
int menu = OEUI::Panel(OEUI::FULLSCREEN, "Station management");
OEUI::SetVisible(menu, false);
OEUI::SetPause(menu, true);                       // the game stands still while it is open
OEUI::Tab(strip, "Station", menu, "Manage the station");
OEUI::WorldLabel(chief, "Chief", "", 0, "OnChief"); // above a unit
```

**Pausing.** `SetPause(panel, true)` asks for the game to stand still while the panel is
shown. The server grants it **only when exactly one player is connected**, so it never stops
a multiplayer game. Clicks keep working while the game is paused.

### Changing and reading

| Function | What it does |
|---|---|
| `SetText`, `SetTooltip`, `SetIcon(element, text)` | text of a label, button, tick box or panel title |
| `SetValue(element, value)`, `GetValue(element)` | a progress bar |
| `SetChecked(element, on)`, `IsChecked(element)` | a tick box |
| `SetEnabled(element, on)`, `SetVisible(element, on)` | grey it out or hide it, with everything in it |
| `SetPause(panel, on)` | the game stands still while this panel is shown (single-player only) |
| `SetOffset(element, x, y)` | moves a panel from its anchor toward the middle of the screen |
| `SetSize(element, width, height)` | a fixed size; `0` takes it from the content |
| `AddItem(list, text, user = 0, tooltip = "")` | appends a row, returns its index or `-1` |
| `SetItem(list, index, text)`, `RemoveItem(list, index)`, `ClearItems(list)`, `ItemCount(list)` | the rows |
| `Select(list, index)`, `GetSelected(list)` | the picked row, `-1` for none |
| `GetItemText(list, index)`, `GetItemUser(list, index)` | what a row holds |
| `Exists(element)`, `GetText(element)` | |
| `Destroy(element)` | removes it and everything in it |
| `DestroyAll()` | removes every element this script made |
| `GetPlayer()` | in a callback or `UIClicked` / `UIChanged` handler: who clicked |

Lengths are pixels of the original's 1024 x 768 screen; they grow with the window like the HUD.
A function given a number that does not exist (any more) does nothing.

### Clicks

A callback is `void F(GameObject* owner, int element, int user)` in the script that made the
element, by name (`"OnSend"` or `"MyObject::OnSend"`). Buttons call it when pressed, tick
boxes when ticked, lists when a row is picked. `user` is the element's own number; a list's row
is `OEUI::GetSelected(element)` and its number `OEUI::GetItemUser(element, row)`.

The same click also raises an `OEEvent`: `UIClicked` (buttons) or `UIChanged` (lists and tick
boxes), with `GetObject()` = the panel's owner, `GetInt()` = the element, `GetInt2()` = the
row or `0`/`1`, `GetText()` = the element's or row's text.

Clicks work while the game is paused.

### Rules

- **Limits:** 256 elements and 32 panels of one player (and as many for "everybody"), 4096 in a
  game, 8 levels deep, 128 rows in a list, 256 bytes of text, 512 of tooltip.
- **There is no close button** (except the X of a full-screen menu) unless the script adds one.
- **Multiplayer:** the server keeps the elements; a player is sent only its own panels and
  everybody's, and can press only those. A panel of a player who left stays for their return.

### Supervisor window

The small window at the right above the info bar plays the dispatcher's videos. The original only plays
videos there (`Mission::PlayComment`); OpenEmery also shows a still picture, for as long as you ask:

```cpp
void OEUI::ShowSupervisor(const char* clip, float seconds = -1.0f);

OEUI::ShowSupervisor("mod:Pictures/Pager/fire_alarm.png", 8.0f); // a picture for 8 seconds
OEUI::ShowSupervisor("mod:Lang/de/Melder/EVENT_FEU1");          // a video (.mpg added), as PlayComment
OEUI::ShowSupervisor("MY_PAGER_CALL");                           // a key: Supervisor/MY_PAGER_CALL.png...
```

- **`clip`:** a file (`mod:`, `base:` or `lang:` path; without an extension `.mpg` is tried, then
  `.png`, `.jpg`, `.dds`, `.tga`), or a key looked up in `Lang/<language>/Supervisor/`, `Supervisor/`,
  `Lang/us/Supervisor/` and `Lang/de/Supervisor/`, as a video and then as a picture. Your mod's own
  file wins over the base game's of the same name.
- **`seconds`:** how long a picture stays; negative: 6 seconds. A video plays to its end, with its
  sound.
- It does not write the ticker; use `Mission::PlayComment` for a clip with its text, or
  `ShowMessageTickerTextForAll` beside this call.
- Clips wait for the one that plays (at most 4 wait); every player sees it. A collapsed window opens.

**Old way, new way.** A pager screen as a video: render the text into an `.mpg` with sound, one file per
message (BFERF's `Lang/de/Melder/`). With OpenEmery: one picture per message, or the same video:
`ShowSupervisor` plays both. Guard the call with `#ifdef OPENEMERY` if the script also runs in the
original.

## Position markers and animated attachments

In a map, choose **Add → Position marker** and click the terrain. For a prototype,
choose **Edit prototype**, then **+** beside **Position markers** in the Outliner.
The new prototype marker starts at the camera pivot. Select a marker in the Outliner
or viewport to edit its transform, door and equipment in the Inspector. **Ctrl+S**
writes the companion file in the project. See [editing markers](../editor.md#position-markers).

Markers have no rendered model, collision, actor ID or selection footprint in game.
Maps use world coordinates. Vehicle, building and other prototype markers use local
coordinates. Yaw is in degrees from +X towards +Y. A map named `Maps/freeplay.e4m`
uses `Maps/freeplay.oemarkers.toml`. A native `Maps/town/map.toml` uses
`Maps/town.oemarkers.toml`. A prototype named `engine.e4p` uses
`engine.oemarkers.toml`. A native `engine.oeproto.toml` uses
`engine.oeproto.oemarkers.toml`. Reload the session after editing.

```toml
schema = 1

[[marker]]
name = "G5"
x = -158.26
y = 84.14
z = -9.5
yaw = -90
door = "G_5"
[marker.equipment]
extinguisher = 2
firehose = 2
```

Only `name`, `x`, `y`, `z` and `yaw` are required. Names and equipment keys are
case-sensitive and unique per file. One marker can have several items. Give each
item a capacity of 1–65535 and an ID up to 72 bytes. The file limit is 1 MiB.

Pass a game object as the first argument of each `OEMarkers` call, or `NULL` for the
active map. Lists are zero-based. The first lookup caches the definitions and indexes
for the session. Position and direction are transformed on each read.

| Call | Result |
|---|---|
| `Count(obj)`, `Name(obj, i)` | Number of markers and marker name in file order |
| `Find(obj, name)`, `ForItem(obj, key)` | Marker index, or -1 if missing |
| `Position(obj, i)`, `Forward(obj, i)` | World point and world direction vector |
| `Door(obj, i)` | Optional named attachment |
| `ItemCount(obj, i)`, `Item(obj, i, j)` | Equipment key count and key at index j |
| `Capacity(obj, i, key)` | Authored count. Keep remaining stock per vehicle in OEData. |

Missing entries yield empty text, zero counts or zero vectors. Check the index before
using a point. To turn a person towards the authored facing, add a multiple of
`Forward` to `Position` and use the result as the turn target.

`OEAnimation::Play(obj, name, open, seconds)` drives a named attachment. An empty
name addresses the object's own open/close morph. The simulation owns timing.
`IsOpen(obj, name)` reports the requested endpoint and `Moving(obj, name)` reports
unfinished motion. Reversing uses the current pose and scales duration to remaining
travel. Viewers receive the start pose, timestamp and duration with child states.
Models need matching open/close morphs for visible motion.

Subscribe on the animated object for `DoorOpened`, `DoorClosed`, `AnimationFinished`
(whole object) and `AnimationInterrupted` (superseded motion). `OEEvent::GetText()`
gives the lower-case attachment name and `GetInt()` is 1 for opening, 0 for closing.

## Vehicle water and attack lines

`OEWater` opts a vehicle into native water simulation once at spawn. Author named
parts under **Water connectors** in the prototype editor. The existing part supplies
the position. `HoseSize` is None (0), B (1), C (2) or D (3). `WaterDirection` is
Input (0), Output (1) or Reversible (2). Only named parts with both properties and a
real size become ports. Duplicate names are ignored. Counts come from the parts.
A reversible port has a single occupant. An attack line can use a C or D output or
reversible port. Mods with their own fittings can use [supply networks](#oewater-supply-networks).

| Call | Effect |
|---|---|
| `Configure(vehicle, waterLitres, foamLitres, pumpLitresPerMinute, pumpBar)` | Load named ports and create full tanks. Repeated configuration leaves consumption intact. |
| `Capacity(vehicle)`, `Litres(vehicle)`, `Flow(vehicle)`, `Pumping(vehicle)` | Capacity, remaining water, delivered L/min and whether an operator is working |
| `PortCount(vehicle)`, `PortName(vehicle, index)`, `PortSize(vehicle, index)` | Zero-based prototype order and B, C or D size |
| `IsOpen(vehicle, index)`, `SetValve(vehicle, index, open)` | Isolate one port without disconnecting the line |
| `PortFlow(vehicle, index)`, `PortPressure(vehicle, index)` | Delivered L/min and nozzle pressure in bar |
| `Operate(person, vehicle, markerIndex, animation)` | Append a sustained action after the approach. At the marker the operator adopts its yaw. Replacing the order stops the pump. |
| `HasOutlet(person, vehicle, size)` | Whether a matching attack port is free. Pass "C" or "D". |
| `Connect(person, vehicle, size, metres, litresPerMinute, color, seconds)` | With a hose in hand, reserve the nearest free outlet, approach and couple. Flow is rated at 6 bar. Color is packed RGB. |
| `Connected(person)`, `Disconnect(person)` | Check the native hose or queue a walk back and uncoupling. The person keeps the equipment. |
| `SetNozzle(person, bar, degrees, automatic)` | Select 1–6 bar, 0–120 degrees or automatic adjustment. Use `NozzlePressure`, `NozzleSpread` and `AutomaticNozzle` to read the settings. |
| `Refill(vehicle)` | Fill a stopped, disconnected vehicle without an active operator. The calling mod decides where this is allowed. |

The server applies water orders, checks control of the actor and vehicle, owns
reservations and cancels abandoned operations. Observe `PumpStarted`, `PumpStopped`,
`HoseConnected`, `HoseDisconnected` and `ValveChanged` on the vehicle. The other
object is the firefighter where present. Connector events include the index and
part name. `TankLevelChanged` carries remaining litres at rounded-litre changes
and empty. `TankRefilled` signals replenishment. `WaterFlowChanged` signals flow
ending. For a vertical level indicator, set an `OEUI::ProgressBar` taller than
its width and update its fraction with `OEUI::SetValue`.

Use the normal extinguish or cool actions directly on the target. Native lines
evaluate the current location first, then test walkable firing positions against
sight, hose length, reach, radiant heat and smoke. The solver works on isolated
fixed-step inputs. See [simulation details](../sim.md#native-vehicle-water).

### OEWater supply networks

For mods with their own coupling and pump commands, register each actor with
`Supply` instead of `Configure`. The two ownership models are mutually exclusive
per actor. No additional buttons are required. The server solves the connected
network each fixed step, independently of the mod's status refresh interval.
Read `Litres`, `Capacity`, `Foam`, `Flow`, `Intake`, `Charged` and `Pumping` on
the supply actor. Flow and intake are L/min, stored liquids are litres and
`Pumping` indicates a dedicated operator. Automatic devices can be charged
without one.

| OEWater call | Effect |
|---|---|
| `Supply(actor, litres, foam, ratedFlow, bar, kind)` | Register once, initially full. Kind 0 is a stopped pump, 1 a passive distributor and 2 an unlimited external source with a flow limit. Use zero capacity for dry fittings. |
| `RunPump(actor, operatorOrNull, enabled, draftRate)` | Start or stop. Only use positive draft for a verified external water source. For finite pools register a tank and feed the pump from it. |
| `Feed(source, receiver, ratedFlow)` | Add or update a B line. Returns false for missing nodes, self-feeds and loops. |
| `Stream(source, outlet, mode, ratedFlow, mixture, classB)` | Bind an outlet to one source. Mode 1 uses the person's connected hose. Mode 2 is a monitor or basket. Mode 3 sprays continuously. Use zero mixture for water or litres of concentrate per litre of water for foam. |
| `SetLevels(actor, water, foam)` | Set both volumes within rated capacity for initial inventory, canisters and station service. |
| `Unlink(a, b)`, `RemoveSupply(actor)` | Remove the connection or unregister a node and its connections. |

The network uses the same friction, elevation and throw equations as native
attack lines. It measures hand lines along the hose path and feeds between
endpoints. Distributors inherit upstream head. Requests propagate upstream,
then the solver shares available flow downstream and debits only accepted
volumes. Foam depletion limits foam streams separately. Physical actions and
reassignment, device eligibility, sounds and gauge updates stay with the mod.
Poll network state for those effects. The events listed above apply to the
separate port and action API.

## OEConfig data tables

Put read-only rows in `Config/oetables.toml` in a mounted mod. The first table query
reads each layer once per script host. Layers load from lowest to highest priority.
A later row with the same case-sensitive string `id` replaces the whole earlier row
at its original index. New IDs append. Invalid TOML, files over 1 MiB and rows with
no nonempty string ID produce warnings and are skipped.

```toml
[[units]]
id = "engine"
crew = 3
speed = 2.5
blue = true
```

`OEConfig::RowCount("units")` returns the number of rows. Indices start at zero.
`OEConfig::FindRow("units", "engine")` returns the index, or -1 on a miss.
Read a field with `OEConfig::RowInt("units", index, "crew", 0)`. The other readers
are `RowFloat`, `RowBool` and `RowString`. Missing rows, absent fields and type
mismatches return the required fourth argument. RowFloat accepts integers too.
These files never appear in the player's settings.

## OEConfig: mod settings

A mod declares settings, the player changes them on an options page, scripts read them. A
working example: `tests/mods/oeconfig-example` in the source.

Put `oeconfig.toml` into the mod's root folder:

```toml
id = "mymod"          # optional: names the player's saved file (default: the folder's name)
title = "My mod"      # optional: the heading on the options page

[[setting]]
key = "mymod.calls"
type = "bool"
default = true
label = "Calls"
tooltip = "New emergency calls appear"

[[setting]]
key = "mymod.units"
type = "int"          # or "float"
default = 4
min = 1
max = 12
step = 1              # what "-" and "+" add; default 1 (float: a tenth of min..max)
label = "Units"

[[setting]]
key = "mymod.level"
type = "choice"
choices = ["Easy", "Normal", "Hard"]
default = "Normal"
label = "Level"

[[setting]]
key = "mymod.station"
type = "string"
default = "Station 1"
label = "Station"
```

- **key**: letters, digits, `_`, `-` and `.`, at most 64. All mods share the keys, so begin
  them with your mod's name. If two mounted mods declare one key, the lower one wins.
- **label**: one to three words. Put the explanation into `tooltip`.
- **What the player changes** is saved in their own preferences folder, per mod, never in your
  mod. Only values that differ from the default are saved.
- **A bad file or value** never stops the game: the file or setting is skipped, or the default
  used, and the log says why.
- `oeconfig.toml` and the saved values are read when a game starts.

Reading them:

| Function | What it gives |
|---|---|
| `Has(key)` | whether some mod declares the key |
| `GetBool(key, def = false)` | a bool; a number counts as true if not 0 |
| `GetInt(key, def = 0)` | an int; a choice's index (first is 0); a float cut to a whole number |
| `GetFloat(key, def = 0.0f)` | a float or int |
| `GetString(key, def = "")` | a string; a choice's text |

`def` is returned for a key nobody declares, or of another kind.

**The options menu** is the original game's, with a "Mods" tab listing your settings. Players
change values there before a game starts; while a map is loaded they are locked, so a script
can read them once, at the start. In `oe-viewer`, `--options` opens it before the map and F10
shows it (locked) during the game. Strings are shown but cannot be typed yet. Scripts cannot
change settings.

**Multiplayer:** the host's values count and everyone gets them.

## OELook: light and colour

`OELook::Set`, `SetColor`, `Clear`, `ClearAll`, `IsSet` and `Get` change the light and colour of the
picture during play, for every player. Settings, examples and rules: [look.md](look.md#scripts).

## OEWeather: rain, snow, storm and wind

The weather of the game: rain and snow wet the ground and cover it, rain slows fires outdoors
([fire.md](../fire.md) "Rain"), a storm is darkness, lightning and thunder (looks and sound only), wind
pushes fire along. Every client sees the same. Nothing changes the weather by itself: the map sets
where it starts, and a script (or the debug panel) changes it.

```cpp
#ifdef OPENEMERY
    OEWeather::SetRain(0.8, 30.0);    // rain builds up to 0.8 over 30 seconds
    OEWeather::SetWind(12.0, 90.0);   // 12 m/s blowing along +Y, at once
#endif
```

| Function | What it does |
|---|---|
| `SetRain(intensity, seconds = 0)` | rain, 0 (none) to 1 (heaviest), blending over `seconds` |
| `SetSnow(intensity, seconds = 0)` | snowfall, 0 to 1 |
| `SetStorm(intensity, seconds = 0)` | thunderstorm, 0 to 1: looks and sound only, set the rain yourself |
| `SetWind(speed, direction, seconds = 0)` | wind in m/s (at most 60) blowing towards `direction`, in degrees counter-clockwise from +X; it is the fire model's wind too |
| `GetRain()`, `GetSnow()`, `GetStorm()` | the value now (a blend has not reached its target yet) |
| `GetWindSpeed()`, `GetWindDirection()` | wind now; direction in degrees 0..360 (0 when calm) |
| `GetWetness(x, y)`, `GetSnowCover(x, y)` | how wet and how snowy the ground is at a point, 0 to 1 |

- **Blending.** A value moves to its new target in a straight line over the seconds given;
  setting it again meanwhile starts from where it is. Wind blends as a vector.
- **The ground** builds up and dries slowly: heavy rain soaks dry ground in about two minutes and
  it dries in fifteen; snow covers in five and melts in twenty minutes once it stops falling
  (faster in rain). Water from fire hoses wets the ground too. Values: [sim.md](../sim.md) "Weather".
- **Intensities** outside 0 to 1 are brought into range; a number that is not a number is ignored.
- **The map** can start with weather (`[environment]` of a native map: `rain`, `snow`,
  `storm_intensity`); a legacy `.e4m` starts clear.
- **Multiplayer:** the weather is game state on the server; scripts run there.

Not the same as free play's `<climate>` in `freeplay.xml`, which the engine does not link to this yet.

## OEPolice: arrests and fights

In the original an arrest always succeeds. With OpenEmery a suspect can resist: it shoves the
officer off, fights or runs. Nobody resists unless a script says so, so the base game and
BFERF play as before. How the engine plays an arrest and a fist fight: [sim.md](../sim.md)
"Arrests and fights".

```cpp
#ifdef OPENEMERY
    // A rowdy resists one arrest in three, by fighting or running.
    OEPolice::SetArrestResistance(&Target, 0.33f, OEPolice::RESIST_FIGHT | OEPolice::RESIST_FLEE);
#endif
    Caller->PushActionArrest(ACTION_APPEND, &Target, fight);
```

The constants are in the namespace too: write `OEPolice::RESIST_FLEE`, `OEPolice::STRUGGLE_LED`.

| Function | What it does |
|---|---|
| `SetArrestResistance(person, chance, modes = RESIST_ANY)` | how likely (0 to 1) the person resists each arrest, and how: `RESIST_SHOVE`, `RESIST_FIGHT`, `RESIST_FLEE`, or'ed |
| `GetArrestResistance(person)` | that chance |
| `SetArrestOutcome(person, outcome)` | what it does at its next arrest, whatever the chance: `ARREST_COMPLY`, `ARREST_SHOVE`, `ARREST_FIGHT`, `ARREST_FLEE` (`ARREST_ROLL`: the chance again) |
| `IsBeingArrested(person)` | an officer is walking up to arrest it or taking hold of it (not yet leading it) |
| `GetArrestingOfficer(person)` | that officer, or an invalid object |
| `GiveUp(person, seconds = 10)` | hands up: it drops what it does, cannot be ordered about and is arrested without resisting; `0` ends it |
| `HasGivenUp(person)` | it has its hands up |
| `GetStruggle(person)` | what it does in an arrest or a fight now: `STRUGGLE_NONE`, `ARRESTING`, `BEINGARRESTED`, `LEADING`, `LED`, `SHOVING`, `SHOVED`, `FISTSTRIKE`, `FISTGUARD`, `FISTHIT`, `GAVEUP` (all `STRUGGLE_...`) |

- **The roll:** at each try the chance is halved for every time the person resisted already. A
  person that gave up, is injured, or is only linked (`PushActionLinkPerson`) never resists.
- **Shove:** the officer staggers back and the arrest fails (`ArrestFailed`, `ARRESTFAIL_SHOVED`);
  order it again. **Fight:** a fist fight; the officer arrests the suspect once it gives up or is
  down. **Flee:** it runs; the officer follows and catches it where it stops, or loses it
  (`ARRESTFAIL_ESCAPED`).
- **Fist fights** (`PushActionFistFight`): a gangster or a squad member that is hit fights back
  unless it is a player's unit busy with an order; anyone else not of the squad gives up when
  beaten below half its health (`GaveUp`).
- **Events** (OEEvent, above): `ArrestStarted`, `Arrested`, `ArrestResisted`, `ArrestFailed`,
  `GaveUp`.
- **The legacy `fight` argument** of `PushActionArrest` does not make anyone resist.
- **Multiplayer:** the values are game state on the server; only scripts (the game) change them.

`OEPolice::Escape(car, seconds)` (a getaway car that flees) is in [sim.md](../sim.md) "Pursuits".

## OECallout: freeplay callouts

Emergency calls that come in by themselves, each written as a few methods. A working example
with all three kinds of reveal: `tests/mods/oecallout-example` in the source.

The game is a dispatcher's: a call is **listed as soon as it comes in**, so the player knows of
it, but what is there need not be visible yet.

```cpp
object TrashFire : CommandScript
{
    bool OnSetup(int call)                  // choose the place; false cancels the call
    {
        OECallout::SetPlace(call, Vector(1000.0f, 500.0f, 0.0f));
        OECallout::SetTitle(call, "Bin fire");
        OECallout::SetWorth(call, 100);
        OECallout::Hide(call, 120.0f, 2500.0f); // seen after 2 minutes, or when a unit is near
        return true;
    }
    void OnSpawn(int call)                  // make the things, say what has to be done
    {
        GameObject bin = Game::CreateObject("mod:Prototypes/Objects/Street/garbagebag01.e4p", "bin");
        bin.SetPosition(OECallout::GetPlace(call));
        bin.Burn();
        OECallout::AddFire(call, &bin, 500.0f);
    }
    void OnEnd(int call, bool success)      // cleaning up is yours
    {
        OECallout::RemoveSpawnedOutOfView(call);
    }
};

bool OnLoad()
{
    OECallout::Register("TrashFire", 3.0f, "fire");
    return true;
}
```

**Methods**, all optional except that the object has `OnSetup` or `OnSpawn`. They run on the
server; `call` is the call's number.

| Method | When |
|---|---|
| `bool OnSetup(int call)` | the call is chosen: set its place (or a target); `false` cancels |
| `void OnSpawn(int call)` | right after: make the things and the objectives. Then the call is reported |
| `void OnReveal(int call)` | it can be seen now |
| `void OnArrived(int call, GameObject* unit)` | the first unit of a player reached the place |
| `void Process(int call)` | every second while the call runs; add your own escalation here |
| `void OnEnd(int call, bool success)` | it ended; clean up |

A call that has no place after `OnSpawn` is cancelled. A cancelled call takes back what it made.

**Choosing calls.** While random calls are on (they are, once a type is registered), a new one
starts every 60 to 180 seconds if fewer than 3 run, picked by weight.

| Function | What it does |
|---|---|
| `Register(name, weight, category = "", maxActive = 1)` | adds the script object `name` as a call type (again: replaces it) |
| `SetEnabled(on)` | random calls on or off |
| `SetInterval(min, max)` | seconds between random calls |
| `SetMaxActive(n)` | random calls wait while this many run |
| `SetCategoryEnabled(category, on)`, `SetCategoryLimit(category, n)` | switch off or limit a kind of call ("fire", "ems", ...) |
| `SetWeight(name, weight)` | change a type's chance |
| `Start(name)` | a call of that type now; returns its number, 0 if there is none |

**A call**

| Function | What it does |
|---|---|
| `SetPlace(call, position)`, `SetTarget(call, object)` | where it is; with a target the place follows it |
| `SetTitle(call, text)` | the name shown (a key of the mod's texts, or plain text) |
| `SetWorth(call, points)` | added to the score when it succeeds, taken when it fails |
| `Hide(call, delay = -1, radius = 0)` | report it, but hide what it makes: until `delay` seconds pass, a player's unit comes within `radius`, or `Reveal` |
| `Reveal(call)` | show it now |
| `SetArrivalRadius(call, radius)` | how near counts as arrived (1500) |
| `SetEscalation(call, on, speed = 1)` | what happens while no unit arrives; on by default |
| `SetUrgency(call, urgency)` | the colour in the list: `OECallout::HANDLED` (grey), `ACTIVE` (orange), `ESCALATING` (red); `AUTOMATIC` gives it back to the engine |
| `End(call, success = true)` | end it now (`false`: the call failed) |
| `RemoveSpawned(call, delay = 0)` | remove what the call made |
| `RemoveSpawnedOutOfView(call)` | the same, each thing once no player's unit is near |
| `AddObject(call, object)`, `KeepObject(call, object)` | count this one as the call's; never remove this one |

What the methods create (`Game::CreatePerson` and the like) belongs to the call. Objects made
elsewhere (a timer, an event) need `AddObject`. Nothing is removed unless you ask: ask in
`OnEnd` (an ended call is gone 30 seconds later). A thing a player owns stays; one a player's
unit carries or transports waits until it is let go.

**Escalation.** While no unit has arrived, the engine makes an ignored call worse: every 30
seconds (at speed 1) its fire catches one more thing nearby (never a person), and its injured lose life at
`speed` times their rate until they die. Arriving stops it.

**Objectives** say what has to be done. When all are done, the call ends, successfully if none
failed. A call without objectives ends only by `End`. Each `Add...` returns the objective's
number.

| Function | Done when | Failed when |
|---|---|---|
| `AddFire(call, object, radius = 0)` | nothing burns on the object, or within `radius` of it | |
| `AddCasualty(call, person)` | no longer injured or contaminated, or taken away | dead |
| `AddRescue(call, person)` | carried or in a player's vehicle, or taken away | dead |
| `AddArrest(call, person)` | arrested | dead or gone |
| `AddTask(call, text)` | the script calls `Complete(objective, success)` | `success` false |

`IsDone(objective)`, `GetOpenObjectives(call)`, `IsActive(call)`, `IsRevealed(call)`,
`GetPlace(call)`, `GetType(call)` and `GetActiveCount()` read them.

Objectives only count once the call is revealed. There is no tracking of which units are on
scene or on the way.

**The callout list.** The calls are the first tab ("Calls") of the game's messages panel, left
of the minimap; its arrows or **Tab** open it there (Tab again closes it). A row is the call's
name in its urgency colour (grey, orange, red), the time since it came in, and its casualties
and fires as icons with counts when there are any; the wheel scrolls a long list. A click on a
row moves the camera there, revealed or not. For mods that use
OECallout it replaces their own menus of calls.

## OEPolice: pursuits, vests and bleeding

| Function | What it does |
|---|---|
| `Escape(car, seconds = 30)` | the car flees from the police for that long (docs/sim.md "Pursuits") |
| `SetVest(person, protection)`, `GetVest(person)` | a ballistic vest, 0 (none) to 1 |
| `SetLongGun(person, kind)`, `GetLongGun(person)` | what the person's `EQUIP_RIFLE` is: `OEPolice::LONGGUN_RIFLE` (marksman's rifle, default, aims kneeling), `LONGGUN_SMG` (submachine gun: shorter reach, weaker, its own sound) or `LONGGUN_CARBINE` (light assault rifle such as the G36: shoots as the rifle); the light ones aim standing; same model |
| `SetBleeding(person, rate)`, `GetBleeding(person)` | how fast a wound bleeds, in health per second (0: not bleeding) |

**Vests** protect the chest and belly only; head, arms and legs are hit as without one. A
pistol round on a vest of at least 0.5 only bruises: a small share of the damage, no bleeding.
A rifle round goes through most vests, weakened. A person also gets a vest from its prototype
(`OEVest`, docs/formats/e4p.md), and squad police prototypes with a Shot resistance of 100 or more
count as wearing a 0.85 vest. Taking the vest off for an operation and back on:

```cpp
#ifdef OPENEMERY
    OEPolice::SetVest(officer, 0.85f);
#endif
```

**Bleeding** comes from shots (a head or chest hit bleeds most). A bleeding person on their feet
loses health and goes down when it runs out; an injured one dies sooner. A paramedic's treatment
stops it. A script can start it (a stab wound) or stop it (a tourniquet):

```cpp
#ifdef OPENEMERY
    if (OEPolice::GetBleeding(victim) > 0.0f)
        OEPolice::SetBleeding(victim, 0.0f);
#endif
```

`Person::SetResistance(INJUREREASON_SHOT, value)` keeps working: a hit does
`100 / (100 + value)` of its damage. All of this is in docs/sim.md "Violence".

**Multiplayer:** the server decides; everyone sees the bleeding and the vest.
## OEPolice: crowds, rioters and active shooters

Gangsters already fight by their behaviour (`SetBehaviour(BEHAVIOUR_GANGSTER_ATTACKSQUAD)` and
the others, docs/sim.md "Gangsters and crowds"). These functions add what the original leaves to
long scripts: groups of people with a mood, people who riot, and a gunman who shoots anybody. A
null person or a crowd number that is none changes nothing and reads as empty (0, NULL).

### Active shooter

| Function | What it does |
|---|---|
| `SetActiveShooter(person, on = true, radius = 3000.0f, accuracy = -1.0f, surrender = false)` | makes the person a gangster with a weapon that shoots whoever it sees within `radius` (police close by first, then bystanders, then police), walks on to find more, and runs for cover when outnumbered; `surrender` true: gives up instead. `accuracy` 0..1, negative keeps the person's own |
| `IsActiveShooter(person)` | still at it (not down, arrested, gone or switched off) |
| `GetShooterState(person)` | -1 none, 0 roaming, 1 holding out in cover, 2 surrendered |
| `GetShooterVictims(person)` | people it brought down |
| `SetShooterSightAngle(person, degrees)` | sees only ahead (0: all round); the police right next to it are always seen |

Events (`OEEvent`): `ActiveShooterStarted`, `ActiveShooterVictim` (`GetOther()` the victim,
`GetInt()` the count), `ActiveShooterCornered` (`GetOther()` a policeman), `ActiveShooterSurrendered`,
`ActiveShooterStopped` (`GetInt()` 0 switched off, 1 down, 2 arrested, 3 gone). `GetObject()` is the
shooter.

### Rioters

`MakeRioter(person, kind = OEPolice::RIOT_FISTS)` makes anybody a gangster who goes for the police:
`OEPolice::RIOT_FISTS`, `RIOT_STONES`, `RIOT_MOLOTOVS` (police cars first) or `RIOT_GUN`.
`CalmRioter(person)` makes it a civilian again and stops the fight.

### Crowds

| Function | What it does |
|---|---|
| `CreateCrowd(leader = NULL)` | a new crowd (its number, never reused), the leader its first member |
| `RemoveCrowd(crowd)`, `IsCrowd(crowd)` | |
| `JoinCrowd(crowd, person)`, `LeaveCrowd(person)`, `GetCrowd(person)` | a person is in one crowd at most; 0: none |
| `SetCrowdLeader(crowd, person)`, `GetCrowdLeader(crowd)` | the leader is a member; when it leaves, another member leads |
| `GetCrowdSize(crowd)`, `GetCrowdMembers(crowd)`, `GetCrowdCentre(crowd)` | the centre is the leader's position |
| `SetCrowdMood(crowd, m)`, `AddCrowdMood(crowd, m)`, `GetCrowdMood(crowd)` | 0 calm .. 1 furious |
| `SetCrowdMoodRate(crowd, perSecond)` | the mood changes by itself (negative: calms down) |
| `SetCrowdRecruit(crowd, radius, maxSize, riot = -1)` | idle bystanders within `radius` join until `maxSize`, and riot as `riot` if it is a kind |
| `SetCrowdBrawl(crowd, on = true)` | its fist fighters hit each other when no police are near |
| `SetCrowdMolotovChance(crowd, chance)`, `SetCrowdMolotovInterval(crowd, seconds)` | its molotovs catch fire with `chance` (0..1), one per `seconds` |
| `RiotCrowd(crowd, kind)`, `CalmCrowd(crowd)` | every member riots, or calms down (they stay in the crowd) |
| `DisperseCrowd(crowd, from, range = 0.0f)` | the members calm down and run from `from`; the crowd ends |

The mood rises by itself when the police arrest or hurt a member. Events: `CrowdMood`
(`GetObject()` the leader, `GetInt()` the crowd, `GetFloat()` the mood) when the mood passes a
quarter, `CrowdEnded` (`GetInt()` the crowd) when it is removed, dispersed or has nobody left.

### Old way, new way

A demonstration that turns violent, in the original (KH's `FOXDemo.script`): a list of names,
a timer that picks members and pushes `PushActionThrowStone` and `PushActionFistFight` at the
nearest policeman every few seconds, and a loop that counts who is left.

```cpp
#ifdef OPENEMERY
    int demo = OEPolice::CreateCrowd(leader);
    OEPolice::SetCrowdRecruit(demo, 2500.0f, 20);   // bystanders join
    OEPolice::SetCrowdMoodRate(demo, 1.0f / 120.0f); // furious after two minutes
    OEEvent::Subscribe("CrowdMood", "OnDemoMood");   // at 1: OEPolice::RiotCrowd(demo, OEPolice::RIOT_STONES)
#endif
```

## OEPhysics: vehicles that collide

A vehicle given a body can be launched and can hit others and the scenery as rigid bodies. The
engine moves them and reports; it decides nothing about injuries, jammed doors or rescue. That
is the mod's job.
`vehicle` is a `GameObject*`; speeds are world units per second (62.5 units are a metre).

| Function | What it does |
|---|---|
| `bool SetBody(v, length = 0, width = 0, height = 0, mass = 0, centreHeight = 0, crumpleEnds = 0, crumpleSides = 0)` | gives the vehicle a body and stops it. A value of 0 or less is worked out from the vehicle; mass is in kg; `crumpleEnds` (front and rear) and `crumpleSides` (0 to 45, at most a quarter of the length or width) are how far the bodywork gives way: pass the depth of the dents you will make, where you will make them, so that dented vehicles touch. `false` while it moves |
| `bool Launch(v, speed)` | drives it straight ahead along its heading at constant speed (0 to 2500), ignoring roads and orders, until it is about to touch another vehicle, parked or driving, or something higher than a kerb; then both become rigid bodies with their speeds. Gives a default body if there is none |
| `bool SetGrip(v, along, across)` | how hard the tyres hold, units/s2 (default 640 and 1000; 0, 0: not at all); gives a default body if there is none |
| `bool Release(v)` | back to ordinary driving now; `false` without a body |
| `bool HasBody(v)` | it was given a body and not released |
| `bool IsMoving(v)` | launched or a rigid body |
| `Vector GetSize(v)` | length, width and height as its body has them or would get them |
| `bool ApplyImpulse(v, impulse, point)` | pushes a vehicle that is a rigid body (after its first contact) at a world point; the zero point is its centre of mass |
| `Vector GetVelocity(v)`, `Vector GetSpin(v)` | of its body (a launched vehicle: its speed ahead, no spin); zero otherwise |

A NULL, removed or non-vehicle object, a number that is none, or a request the engine refuses
(hidden, loaded on another, flying, an aircraft) gives `false` or zero.

Rules and limits: a launched vehicle that meets nothing is let go after 10 s. A rigid body is let
go when it and all moving bodies within 1000 units stood still for 0.75 s, or 12 s after it
started. Vehicles without a body are given one when they are struck, also
traffic, unless it is touched gently. Streets on bridges are solid, with a rail at the edges. Orders to a moving vehicle are dropped; a
trapped person travels with it.

Two cars facing each other, named `car_a` and `car_b`, sent into each other and dented where they
hit (a startup script; raise `mymod.crash` to start):

```cpp
void OnImpact(GameObject *Car, int Sub, int User)
{
    float depth = OEEvent::GetFloat() * 0.04;   // change of speed, units/s
    if (depth > 40.0) depth = 40.0;
    OEDamage::Dent(Car, OEEvent::GetPoint(), OEEvent::GetDirection(), depth);
}

void OnCrash(GameObject *Obj, int Sub, int User)
{
    GameObjectList a = Game::GetGameObjects("car_a");
    GameObjectList b = Game::GetGameObjects("car_b");
    GameObject *first = a.GetObject(0);
    GameObject *second = b.GetObject(0);
    OEPhysics::Launch(first, 1000.0);           // does nothing if there is no such car
    OEPhysics::Launch(second, 1000.0);
}

void OnLoad()
{
    OEEvent::Subscribe("VehicleImpact", "OnImpact");
    OEEvent::Subscribe("mymod.crash", "OnCrash");
}
```

## OEDamage: dents, doors and debris

| Function | What it does |
|---|---|
| `bool Dent(v, point, direction, depth)` | bends the bodywork at a world point, `direction` into the vehicle, for the vehicle as it stands now. Wheels near a deep dent are knocked askew, and the one pushed furthest may come off and roll away (looks only). `true` if the bodywork changed |
| `int GetDentCount(v)` | how many dents it has |
| `bool Repair(v)` | drops the dents and the parts that were removed; `false` if there is nothing to repair |
| `float GetDoorPush(v)` | how far the frame of its first person door is pushed towards the centre line; without such a door, the deepest dent |
| `float GetDoorShorten(v)` | how much shorter that door opening is |
| `bool ThrowDebris(v, point, out, strength)` | pieces, sparks, dust and breaking glass at `point`, flying towards `out`; `strength` is their change of speed (at most 2500). Looks only; a script plays its own crash sound |

At most 6 dents, each at most 60 units deep; a blow within 24 units of an older dent deepens it,
and a blow from above or below is refused. The engine does not decide that a door is jammed: read
`GetDoorPush` / `GetDoorShorten` and apply your own limit.

## OETrapped: somebody inside

| Function | What it does |
|---|---|
| `bool Put(v, person)` | the person is inside, out of sight and out of reach; `false` if somebody is there already or the person sits in a vehicle |
| `Person Get(v)` | who is inside; `IsValid()` is false if nobody is |
| `bool Free(v)` | lets them out, visible, beside the person door or on a free spot beside the vehicle |

It is the same state as the original `Vehicle::SetEnclosedPerson` and `HasEnclosedPerson`. The
engine does not decide who is injured or whether a trapped person can get out: the mod does.

## Asking: Has, Is and Get calls

These read what a script, a prototype or the game has set. They change nothing. A null, removed or
wrong object, and a number that does not exist, give `false`, 0, `""` or the value named below.

| Call | Gives |
|---|---|
| `OEPolice::IsRioter(p)`, `GetRiotKind(p)` | whether `MakeRioter` (or a riot among a crowd) made them a rioter; the `RIOT_*` kind, else -1. A dead, arrested or calmed person is none, and so is one given another behaviour |
| `OEPolice::IsCrowdRioting(crowd)` | at least one member is a rioter |
| `OEPolice::GetCrowdMoodRate`, `GetCrowdRecruitRadius`, `GetCrowdRecruitMax`, `GetCrowdRecruitRiot` (-1: recruits only join), `IsCrowdBrawl`, `GetCrowdMolotovChance`, `GetCrowdMolotovInterval` (0: the engine's) | what the matching `SetCrowd*` holds |
| `OEPolice::GetShooterSightAngle(p)` | degrees an active shooter sees ahead; 0: all round, or no shooter |
| `OEPolice::IsEscaping(car)` | an `Escape` is waiting or under way |
| `OEPolice::GetArrestOutcome(p)` | what `SetArrestOutcome` holds for the next arrest; `ARREST_ROLL` when nothing does |
| `OEFire::IsLive(target)` | powered electrics or an open gas valve (what `CutPower` and `CloseGasValve` end) |
| `OECallout::GetActive(i)` | the number of the i-th running call, oldest first; 0 past the last |
| `OECallout::GetTitle`, `GetWorth`, `GetTarget`, `GetUrgency` (-1: no such call or not listed yet) | what the call holds |
| `OECallout::IsCategoryEnabled(category)`, `IsRegistered(name)` | the matching rule or call type |
| `OETrapped::HasPerson(v)`, `IsTrapped(p)` | somebody is inside the vehicle; this person is inside one |
| `OELights::GroupCount(v)`, `GroupName(v, i)` | the light groups of the vehicle and its parts that start on, by name |
| `OELights::HasBeacon(v, name)` | it has that beacon, named as `SetBeacon*` takes it (`"c0/name"` on an attached part); `""`: any |
| `OELights::GetBeaconSpeed(v, name)`, `IsBeaconFrozen(v, name)` | what a script set for it or for all beacons; 0 when no script set a speed (the light file's applies) |
| `OELights::GetSync(v)` | `SetSync`'s setting: -1 as the light file says, 0 off, 1 on |
| `OEWater::HasTank(v)`, `HasPort(v, name)`, `HasSupply(v)`, `IsLinked(a, b)` | a configured tank, a port of that name, a supply node; a feed or stream between the two either way |
| `OETags::TagCount(o)`, `GetTag(o, i)` | the object's tags, alphabetical |
| `OEUI::IsVisible(e)`, `IsEnabled(e)` | the element's own setting; a hidden parent does not show here |
| `OETimer::IsPaused(timer)` | the timer is paused |
| `OELook::GetColor(setting)` | r, g, b in x, y, z; `Get`'s value in all three when no script holds it |
| `OEPhysics::GetGripAlong(v)`, `GetGripAcross(v)` | the body's tyre grip; 0 without a body |

## OEUnit: reading what the original API only sets

| Call | Gives |
|---|---|
| `IsHeadLightOn(o)` | switched on by a script (`EnableHeadLights`) or by the night |
| `IsSelectable(o)`, `IsHighlighted(o)` | what `SetSelectable` and `SetHighlighted` hold |
| `GetMaxPassengers(v)`, `GetMaxTransports(v)` | seats and transport places |
| `GetSirenFile(v)` | the siren sound of the prototype or an active part |
| `GetShootRange(p)`, `GetShootPower(p)`, `GetShootFrequency(p)` | metres, power and milliseconds as set by `SetShoot*`; 0 when nothing set it and the engine's default applies |

For a vehicle's role use the original `Vehicle::GetVehicleType`. `SetSightAngle`, `SetSpreadAngle`
and `SetSirenFile` do nothing in OpenEmery yet, so there is no call that reads them.

## OEScene: people working on a vehicle together

Joint scenes come from a mod's `OpenEmery/scenes.toml` ([extraction.md](extraction.md)): for
example a firefighter with shears cutting a car door off while another helps. A small command script starts one.
The server runs the scene.

| Function | What it does |
|---|---|
| `bool Has(scene)` | a mounted mod has a scene of this name |
| `bool CanJoin(scene, vehicle, person)` | the person could join it now: a role is free whose equipment the person holds, the vehicle stands and has every part of the scene |
| `bool Join(scene, vehicle, person)` | walks the person to a free role's place; the scene starts when every role is filled and in place. `false` if `CanJoin` is |
| `bool Cancel(vehicle)` | stops the scene on the vehicle; what was already taken off stays off. `false` if there is none |
| `bool IsRunning(vehicle)` | a scene is being joined or is running on it |
| `bool IsDone(vehicle, scene)` | this scene was finished on it |
| `int GetPhase(vehicle)` | the current phase, counted from 0 (also while people walk there); `-1`: no scene |
| `bool HasPartRemoved(vehicle, part)` | the part of that name (in `parts`, case matters) is off |

`vehicle` is a `GameObject*` and `person` a `Person*`. A null or removed object gives `false` or
`-1`. A scene is cancelled when one of its people dies, is injured, loses the equipment or gets
another order, or the vehicle moves, burns or goes away. `OEEvent` tells about it: `ScenePhase`,
`SceneDone`, `SceneCancelled` and `SceneEvent`, with the vehicle as `GetObject()`. Whether a
vehicle takes a scene at all (a jammed door, for example) is the mod's rule: check it before `Join`.

```cpp
    void PushActions(GameObject *Caller, Actor *Target, int childID)
    {
#ifdef OPENEMERY
        Person p(Caller);
        Vehicle veh(Target);
        OEScene::Join("door_removal", &veh, &p);
#endif
    }
```
