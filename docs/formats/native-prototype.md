# Native prototype

OpenEmery's own prototype file, `<name>.oeproto.toml` (D-116). It holds everything a legacy
[`.e4p`](e4p.md) holds, as TOML that two people can edit and git can merge, plus the lamps and the
light setup in a form the editor changes. Ours, so every field below is **confirmed** (the code is
`src/codec/src/native/prototype.cpp`, `codec/native/prototype.hpp`; the conversion of an `.e4p` is
`src/codec/src/legacy/prototype_source.cpp`). Where the original behaves in a way we only guess, the
text says **likely**.

## Where it is used

For a reference to `a/b.e4p`, the runtime tries a mounted
[`a/b.oeproto` bake](baked.md), then `a/b.oeproto.toml`, then the original.
Each candidate uses the VFS mount order. The original does not have to exist.
A broken native file is reported with its path. This lookup supplies the asset
loader, fire data, unit data, vehicle sizes and script host.

The editor opens the source for authoring. `oe-tool bake` and **File > Bake saved
project** resolve variants into complete definitions. The generated prototype
retains the child references, so a lightbar shared by two vehicles remains one
asset. Its own prototype must be available to the loader.

## Convert a vehicle

Run `oe-tool prototype-convert --base Data --mod MyMod mod:Prototypes/Truck.e4p`
to print a complete native definition with resolved lights. Redirect the output
to a new `.oeproto.toml` file. Normal mount and override lookup applies, so
redirecting onto an input can truncate it before the tool reads it.

Use `--name Truck2 --path mod:Prototypes/Truck2.oeproto.toml` to change the
internal name and path. `--strip-commands` clears the command list.
Repeat `--remove-child NAME` to omit named attachments in the Children group.
Doors, wheels and superstructures stay in their own groups. Supply any replacement
position markers separately in the new prototype's marker file.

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

## Attachment transforms

A `Child` can carry numeric `ScaleX`, `ScaleY` and `ScaleZ` properties, each
defaulting to 1 (**confirmed**). These are factors along the attached prototype's
local axes. The loader applies scale before `Rotation` and the offset
`PosX`, `PosY`, `PosZ`. The resulting matrix places its geometry, nested parts
and lamp origins. Editing an offset leaves the original rotation text and any
omitted scale properties untouched.

## Vehicle import checks

`tests/editor/test_vehicle_import.cpp` uses each legacy file under
`Prototypes/Vehicles`, including parts, as the source for an editor document.
It writes native text, opens that text in a new document and checks that writing
again gives identical bytes. It also checks the baked runtime definition against
the imported tree, lamps and light setup, including derived doors, children and
commands. The test only reads the original folders.

Linux, 2026-12-19, all cases passed. These are counts of records in the tested
folders. A prototype can be a part, and the same part can occur on many vehicles.

| Source | Prototypes | Doors | Child entries |
|---|---:|---:|---:|
| Base | 684 | 228 | 1,081 |
| BFERF v1.0.2 | 1,238 | 631 | 2,738 |
| KH | 1,319 | 632 | 3,093 |

This checks preservation of the imported data. Behaviour when a child is
activated or a door opens requires separate runtime tests.

## What is left

Still planned are bulk conversion of a mod folder and editing an attached child
prototype's own file in place from the parent vehicle. Child prototypes' own
light setups (with per-attachment scoped IDs), doors, equipment, sirens and
commands are now merged into the parent vehicle and gated by `SetChildEnabled`
([vehicle acceptance criteria](../editor-plan.md#vehicle-authoring-acceptance-criteria-phase-6)).
The original's fields outside the prototype are a separate import concern.

## Mesh children

**Confirmed** by the loader and editor. Each glTF mesh node with triangles yields one
child, even when two nodes reuse geometry. The node name wins, then the mesh name,
then `mesh0`, `mesh1` and so on by emitted node index. Explicit child names are reserved.
Duplicates gain `#2`, `#3`, etc. Mounted nodes get an attachment prefix such as
`bar/` or `c0/` for an unnamed attachment. The prototype stores only visibility overrides
in the `MeshChildren` list under `Prototype`. Each `MeshChild` holds `Name` and
`Instantiate` (0 hidden, 1 visible). Light links use [the embedded light setup](../modding/vehicle-lights.md#glowing-model-surfaces).
The model retains its original collision and placement.

The editor shows the current model's own nodes. At run time, after assigning the
mesh IDs, the loaders also assign visual IDs to named entries in nested `Children`
lists, innermost first in each subtree. A script can address a nested attachment
and its mesh independently. These paths and [mounted light group paths](../modding/vehicle-lights.md#scripts)
are derived at load time and need no extra records in the parent file.

## Motion tracks for attached parts

A native prototype can drive several root attachments with one named
`OEAnimation::Play` channel. Declare each channel as a `Motion` child of the
root `animations` list with a text property `name`. Each affected `Child`
has a `Motion` node with property `Channel` and one or more `Key` children.
A key uses the same `PosX/Y/Z`, `Rotation` and `ScaleX/Y/Z` properties as
a placed part. Rotations are nine space-separated row-major numbers.
The default transform is identity.

Keys are equally spaced from closed (0) to open (1). Translations are in
prototype units. The renderer interpolates translation and scale linearly
and rotation by quaternion slerp. Each sampled matrix left-multiplies the
part's placement in prototype space, in document order. For an inclined
scaling axis, an optional `Rotation` on the motion defines the basis.
Each key then includes that basis in its rotation. The renderer applies
the basis inverse before the sampled matrix, so a first key equal to the
basis preserves the rest pose.

Use **Edit prototype → Animations** to preview channel values and **Frame**
to fit the posed assembly. **Reset part motions** restores the rest pose.
The preview values are transient. These tracks affect displayed parts and
their picking bounds. Collision shapes and simulation markers remain fixed.

## Articulated aerials

A root child named `Aerial` opts a vehicle into the fixed-step controller in
`src/sim/src/aerial.cpp`. Geometry is expressed in prototype units. X is
forward and Z is up. Angles are radians. The controller reads the following
properties from the native prototype tree.

| Properties | Meaning |
|---|---|
| `pivot`, `shoulder`, `height` | Turntable X, shoulder X relative to the pivot and absolute shoulder Z |
| `boom`, `rise`, `extension` | Main rest vector X and Z and additional X at full telescope |
| `jib`, `bend` | Return vector X and Z. Set both to zero for a straight ladder |
| `floor_x`, `floor_z` | Level offset from the wrist to the basket floor |
| `elevation_limit`, `jib_limit` | Maximum angles from transport. Use zero jib limit on a straight ladder |
| `max_radius`, `max_height` | Horizontal radius about the turntable and height ceiling |
| `half_depth`, `half_width` | Basket collision box half extents |
| `front`, `rear`, `spread` | Front and rear jack X and absolute jack Y |
| `foot`, `stroke`, `lift` | Pad underside at rest, available vertical travel and wheel clearance |
| `monitor_flow`, `nozzle_x`, `nozzle_z`, `inlet` | Rated L/min, nozzle offset from the floor and B inlet X |

A child can bind to several tracks. Apply `LevelUp` or `LevelDown`, `Jib`,
`Slide`, `Boom`, then `Left` or `Right` in that order. Each yaw track covers
half a revolution from rest. The two meet at 180 degrees for continuous
rotation. `Deploy` spreads the supports. `Foot1R`, `Foot1L`, `Foot2R` and
`Foot2L` each cover the full jack stroke. The server replicates all phases
and a common root lift in `ChildStates` with protocol 32.

Give an operator the `aerial.operator` tag. Walk them to
`OEAerial::Station(vehicle, false)` before calling `OEAerial::Operate`. The
server checks ownership, fitness, proximity and empty hands. An absent
attendant stops work. Use `OEAerial::Aim` for a world point or
`OEAerial::Order` with `left/right`, `raise/lower`, `out/in`, `up/down`,
`slow`, `stop`, `bed` or `stow`. The command argument is one word from
a pair. The opposite command stops that axis. A dry monitor requires a
firefighter holding a B line from an engine at the inlet station. Use
`Feed`, then `Monitor` with a burning target, and `Order` with `unfeed` to
disconnect. See `api/openemery/aerial.json` for all signatures.
