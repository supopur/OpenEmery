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
  `SetFloat` is "another type". The first time this happens for a key, the script's messages
  say so.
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
