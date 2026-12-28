# Joint scenes: `OpenEmery/scenes.toml`

A scene is several people working in step on a vehicle, a person, an object or a house, such as
cutting a door off or two paramedics tending a patient. A mod
declares it in `OpenEmery/scenes.toml`, and a command script starts it with
[`OEScene`](openemery-api.md#oescene-people-working-on-a-vehicle-together). Without both
nothing changes; the original `useshears` command stays as it is. How the simulation runs
scenes is in [../sim.md](../sim.md) "Joint scenes".

Typical scenes are taking a door off (one cuts, one braces, the door falls off, the driver gets
out) and taking the roof off (one cuts, then four carry it away), each with a command script of
its own.

The engine does not decide which scene a vehicle takes or what happens at the end of one: a
script checks its own rule (such as a door pushed in, `OEDamage::GetDoorPush`) before
`OEScene::Join`, and acts on `SceneEvent` (for example `OETrapped::Free`). The original shears
command keeps working on any car.

## Format
TOML. An inline table `{ }` stays on one line; arrays may span lines. Vehicle space: x forward,
y left, z up, 62.5 units to the metre. Anything measured from a door has y **outward** from the
car, so one file fits a door on either side.

```toml
[scene.door_removal]
on = "vehicle"
roles = [ { name = "cut1", equipment = "shears", from = "door", at = [5, 45] } ]
parts = [{ name = "door", part = "door" }]
phase = [
  { name = "cut", seconds = 12, clips = { all = "usescissors" } },
  { name = "lay", seconds = 2, clips = { all = "putheavyobj" }, move = { part = "door", to = [0, 80, 0], lay = true }, event = "person_out" },
]
```

| Key | Meaning |
|---|---|
| `[scene.<name>]` | the name scripts use |
| `on` | what the scene works on: `"vehicle"` (default), `"person"`, `"object"` or `"house"` |
| `target` | the older spelling of `on = "vehicle"`; nothing else is accepted |
| `roles` | 1 to 8, one per person |
| role `name` | its own, not `all` |
| role `equipment` | what the person must hold: `extinguisher`, `shears`, `chainsaw`, `jumppad`, `roadblock`, `flashgrenade`, `firehose`, `fireaxe`, `emergencycase`, `megaphone`, `jackhammer`; left out: nothing |
| role `at` | `[x, y]` or `[x, y, z]`: where the person stands until a phase moves a part |
| role `from` | `"object"` or `"vehicle"` (the same, default): `at` from the object's origin, along its heading; `"door"`: from the car's first door for people (vehicles only) |
| `parts` | up to 4; may be left out; vehicles only |
| part `name` | your name for it, used by `move` and `OEScene::HasPartRemoved` |
| part `part` | `"door"` (the first door for people), `"roof"` (cut from the body), or `"child:<name>"` (an entry of the prototype's Children list) |
| part `height` | roof only: where to cut, as a share of the car's height (0.05 to 0.95, default 0.66) |
| `phase` | 1 to 16 steps, run in order; each starts when every role finished the one before |
| phase `name` | for people reading the file |
| phase `seconds` | how long (0.1 to 120; 1 if missing) |
| phase `clips` | animation per role name; `all` covers the roles not named; none: idle |
| phase `move` | `{ part = ..., to = [x, y, z], lay = true }` or `{ part = ..., fall = true }` |
| phase `stand` | `{ <role> = [x, y] }`: that role walks there in a straight line during the phase, in the anchor of its `at` (walk animation unless `clips` says otherwise); not in a phase that carries a part |
| move `to` | where the part is at the end, measured from its place on the car (not from the last phase); every role moves along. Left out: it stays. If something stands there and the other end of the car is free, `x` is turned round (not for a door) |
| move `lay` | ends flat on the ground (`to`'s z is then not used) |
| move `fall` | the part drops by itself and ends flat on the ground beside its place; nobody moves along (`to` and `lay` are not used) |
| phase `event` | any name: at the end of the phase the engine raises `SceneEvent` with it (`OEEvent`) |

## People, objects and houses
`OEScene::Join` and the other calls take the person, object or house where they take a vehicle,
and `OEEvent` reports it as the object.

| `on` | Can be joined while | The scene ends early when |
|---|---|---|
| `"vehicle"` | it stands, is not burning, hidden, loaded or rolling | the same stops being true, or it moves or turns |
| `"person"` | the person is alive, stands or lies still, and is not carried, led, hidden or inside a vehicle or house | the person dies, is carried or led away, or moves more than 30 units (it may turn) |
| `"object"` | it is there, visible, still and not burning | it moves, turns, burns or goes |
| `"house"` | it is there and visible (it may burn) | it goes, moves or turns |

A patient need not be injured. A healthy person who walks off ends the scene, so stop them first
(`ClearActions`). The one worked on cannot take a role. Places are relative to the object's
position and heading; for a large house put them outside the walls, or nobody can walk there.
A scene with `parts`, a move of a part or `from = "door"` must be a vehicle's, otherwise it is left
out with a warning. A scene finished on something is done for good on it (`IsDone`).

```toml
[scene.first_aid]
on = "person"
roles = [ { name = "lead", equipment = "emergencycase", at = [0, 45] }, { name = "help", at = [0, -45] } ]
phase = [ { name = "treat", seconds = 8, clips = { all = "treatinjured1" }, event = "treated" } ]
```

## Limits and errors
Up to 64 scenes, names up to 64 bytes, offsets up to 2000 units per number, a file up to 256 KB.
A scene with a bad role, part or move is left out with a warning; numbers out of range are
clamped and lists over their limit cut. A later mod's scene replaces an earlier one of the same
name. A car without what a scene names (no door for people, for example) refuses to join.

## Giving the command to people
The command is an ordinary command script: a person has its button only if the command is in the
prototype's command list, or a script calls `AssignCommand`. A command also needs a picture:
`SetIcon` may name one of the game's (such as `useshears`).
