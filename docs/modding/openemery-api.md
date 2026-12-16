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

## OEData: values on objects

Every game object (vehicle, person, house, object) can carry named values. The engine keeps
them, shows them in the debug HUD and sends them to the other players.

A key is a short text, best written `"<mod>.<name>"`: `"bferf.fms"`, `"kh.station"`. The
prefix keeps mods apart (every mod can read every key) and groups the values in the HUD.
Keys count upper and lower case.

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

### Old way, new way

| In the original | With OEData |
|---|---|
| A dummy command as a flag: `AssignCommand("DUMMYHasSiren")`, `HasCommand("DUMMYHasSiren")` | `SetBool(o, "mymod.siren", true)`, `GetBool(o, "mymod.siren")` |
| Taking the flag away: `RemoveCommand("DUMMYHasSiren")` | `Remove(o, "mymod.siren")` |
| A state spread over several dummy commands (`State1`, `State2`, `State3`) | one `SetInt(o, "mymod.state", 2)` |
| A number in the object's name (`"RTW_3"`), read by comparing names | `SetInt(o, "mymod.number", 3)` |
| `SetUserData` for everything, one number per object shared by all mods | a key per thing, per mod |
| An invisible helper object that holds a value or marks a place | `SetVector` or `SetObject` on the object that needs it |

### Rules

- **A missing key or a value of another type** gives the default. `GetInt` of a value set with
  `SetFloat` is "another type". The first time this happens for a key, the script's messages
  say so.
- **A null or deleted object** is ignored: writes do nothing, reads give the default.
- **Deleting an object drops its values.** Changing its prototype keeps them.
- **Text you get back** (`GetString`, `GetKey`) is a copy that stays valid for the next 63
  calls of these two functions, even if the value changes meanwhile. Copy it (for example
  with `snprintf`) to keep it longer.
- **Limits:** 128 keys on an object, 128 bytes for a key, 4096 different keys in a game. A
  write beyond a limit changes nothing and is reported in the script's messages.
- **Multiplayer:** every player's game gets the values. `SetPrivate("mymod.cause")` keeps one key, on every object, on the server: use it for
  what players must not learn from their own PC. Call it before or after writing; a key made
  private stays private until the game ends.
