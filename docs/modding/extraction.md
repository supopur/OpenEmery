# Joint scenes: `OpenEmery/scenes.toml`

A scene is several people working on a vehicle in step, such as cutting a door off. A mod
declares it in `OpenEmery/scenes.toml`, and a command script starts it with
[`OEScene`](openemery-api.md#oescene-people-working-on-a-vehicle-together). Without both
nothing changes; the original `useshears` command stays as it is. How the simulation runs
scenes is in [../sim.md](../sim.md) "Joint scenes".

The example mod [examples/crashes](../../examples/crashes/README.md) has a
`door_removal` scene (one cuts, one braces, the door falls off, the driver gets out), a
four-role `roof_removal` scene (one cuts, then all carry the roof off) and a command script for each.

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
target = "vehicle"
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
| `target` | only `"vehicle"` (the default) |
| `roles` | 1 to 8, one per person |
| role `name` | its own, not `all` |
| role `equipment` | what the person must hold: `extinguisher`, `shears`, `chainsaw`, `jumppad`, `roadblock`, `flashgrenade`, `firehose`, `fireaxe`, `emergencycase`, `megaphone`, `jackhammer`; left out: nothing |
| role `at` | `[x, y]` or `[x, y, z]`: where the person stands until a phase moves a part |
| role `from` | `"vehicle"` (default): `at` from the car's origin; `"door"`: from the car's first door for people |
| `parts` | up to 4; may be left out |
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

## Limits and errors
Up to 64 scenes, names up to 64 bytes, offsets up to 2000 units per number, a file up to 256 KB.
A scene with a bad role, part or move is left out with a warning; numbers out of range are
clamped and lists over their limit cut. A later mod's scene replaces an earlier one of the same
name. A car without what a scene names (no door for people, for example) refuses to join.

## Giving the command to people
The command is an ordinary command script: a person has its button only if the command is in the
prototype's command list, or a script calls `AssignCommand`. A command also needs a picture:
`SetIcon` may name one of the game's (the example uses `useshears`).
