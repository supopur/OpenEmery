# Native prototype

OpenEmery's own prototype file, `<name>.oeproto.toml` (D-116). It holds everything a legacy
[`.e4p`](e4p.md) holds, as TOML that two people can edit and git can merge, plus the lamps and the
light setup in a form the editor changes. Ours, so every field below is **confirmed** (the code is
`src/codec/src/native/prototype.cpp`, `codec/native/prototype.hpp`; the conversion of an `.e4p` is
`src/codec/src/legacy/prototype_source.cpp`). Where the original behaves in a way we only guess, the
text says **likely**.

## Where it is used

A prototype `a/b.e4p` is read from `a/b.oeproto.toml` **when that file exists** (the native one wins,
in the mod that has both and in the order of the mount list as for any file); otherwise from the
`.e4p`. This is one function, `codec::legacy::read_prototype_source`, used by the asset loader (viewer,
editor, game), the server's fire data, unit data, vehicle sizes and the script host. A native file
that is broken is an error with its name, not a silent fall back to the `.e4p`. A mod may also ship
only the native file (no `.e4p`): `a/b.e4p` is then found through its native sibling.

Not built yet (phase 3's bake): a binary `.oeproto` baked from these files, and `oe-tool bake`. The
engine reads the TOML from the source folder directly, through the same `model::PrototypeDefinition`.

## File

```toml
schema = 1
kind = "prototype"
origin = "legacy:Prototypes/Vehicles/x.e4p"   # what it was converted from (informational)
extends = "mod:Prototypes/Vehicles/base.oeproto.toml"   # optional, below
path = "Prototypes/Vehicles/x.e4p"            # the path the .e4p stored for itself, if any

[[node]]                  # the property tree: top-level nodes
name = "Prototype"
[node.props]              # properties, in file order (a TOML table keeps it)
Mass = 1200
[[node.child]]            # child nodes, nested the same way
name = "Doors"
[node.child.props]
Count = 2

[[lamp]]                  # one per lamp of the old <lights>; see below
id = 3
group = "blue"
position = [0.5, 1.0, 0.8]

[lights]                  # the light setup (lights, beacons, patterns, groups): as in modding/vehicle-lights.md
```

Values: a property is an integer (32 bit), a decimal or text, as in the `.e4p`; a decimal is written
with the shortest text that reads back to the same **float** (0.1 is `0.1`). `schema` is checked: a
newer one is refused. A file bigger than 16 MiB, with more than 200,000 nodes, deeper than 32
levels, or with more than 4096 lamps is cut at the limit with a warning; unknown keys are ignored.

### The tree

A node is a table: `name`, and optionally

| Key | Meaning |
|---|---|
| `props` | a table of the node's properties, when no key repeats |
| `plist` | a list of `[key, value]` pairs instead, in file order, when a key **does** repeat (the original allows it, e.g. several `Child` entries) |
| `groups` | how the original grouped the children (only to reproduce a file byte for byte; `child_groups`) |
| `child` | the child nodes, each a node table |

`<lights>` of the `.e4p` is **not** in the tree: it became the `[[lamp]]` list. Lamps of attached
prototypes (doors, wheels ...) are not copied into the vehicle; they stay with their own prototypes.

### Lamps

One `[[lamp]]` per lamp of the `<lights>` node, all fields of `model::Light`:

| Key | Meaning |
|---|---|
| `id` | the lamp's number; lamps of one number share a switch (not unique) |
| `group` | `standard`, `brake`, `blue`, `head`, `special`, `traffic_green`, `traffic_yellow`, `traffic_red`, `blinker_left`, `blinker_right`: what turns it on |
| `schedule` | `always` (default), `night`, `random_night` |
| `states` | the bit set of vehicle states it is on in (default 7) |
| `position` | `[x, y, z]` |
| `flash` | `hz`, `offset`, `cutoff`, `full` (omitted when steady) |
| `corona` | `size` and `texture` of the corona sprite |
| `polygon` | the lit polygons: `points`, `color` (`#rrggbb[aa]`), `blend` (`glow`, `darken`; default brighten), `texture` |
| `quad` | the radiation quad on the ground: `corners`, `color`, `texture` |

The meaning of the original fields is in [../legacy/vehicle-lights.md](../legacy/vehicle-lights.md);
the conversion keeps them as the renderer uses them, so a converted vehicle draws the same lights.
Fields the renderer does not use (such as the `billboard` attribute) are not kept (**likely**
irrelevant).

### `[lights]`

The editor's light setup, the same tables as the `[lights]` of a `.oelights.toml` sidecar
([../modding/vehicle-lights.md](../modding/vehicle-lights.md)): `light`, `beacon`, `pattern`, `group`,
`surface`, `move`, `hide`, `blue_switch`, `sync`. A prototype with a native file ignores a sidecar
beside it. A light there may take over lamps (`legacy = [ids]`), as before.

## Conversion of an `.e4p`

`convert_prototype` (the editor does it when a prototype is opened) copies the
tree without `<lights>`, reads the lamps with the legacy light reader, and applies an existing
`.oelights.toml` of the old light editor: lamps in its `hide` list are removed, `move` entries
change lamp (and polygon, glow) positions; entries that match none of the prototype's own lamps
(lamps of attached prototypes) stay in `[lights]`. Reading the saved file back gives the same
`model::PrototypeDefinition`; the tests check this for every prototype of the base game and KH (the
unit, fire and light data derived from it are equal too).

## Variants: `extends`

`extends` names a base prototype (a native file, or a legacy one, which is converted; at most 8 deep;
a cycle or a missing base is an error). A file with `extends` holds **only what differs**; reading
it makes the complete prototype (`resolve_prototype`), and the editor saves the difference
(`diff_prototype`) again. A change of the base therefore reaches every variant that did not change
that value. The rules work on tables, so the tree, lamps and lights share them:

- A scalar replaces the base's. A table merges key by key.
- A list of tables merges by identity: `id` (lamps, lights, beacons, patterns, groups), else
  `name`, for the tree `Name#id` if a node has an `id` else `Name@n` (n-th of that name; the
  top-level nodes by place, because a variant may rename one). Items not in the base are added.
- Markers in an override item: `drop = true` takes an inherited item out; `del = [keys]` removes keys
  of that table; `del_props = [keys]` removes properties of a node; `<list>_order = [identities]`
  gives a list a new order.
- A list whose items have no usable unique identity (the lamps of one number, say) is replaced whole.

The editor's inspector marks every property as `own` or `base` (`own_property_paths`) and **Reset**
gives the base's value back.

## What is left

Not done: a binary bake of prototypes (`.oeproto`); a command that converts a whole mod folder;
the lamps of attached prototypes are not editable from the vehicle; the original's engine fields
that `.e4p` files do not carry (such as the unknown `.v3o` side) are untouched. Phase 5's glTF
import is a separate format ([../editor-plan.md](../editor-plan.md)).
