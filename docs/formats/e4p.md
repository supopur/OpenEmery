# `.e4p` — prototype

A prototype defines a placeable thing: building, object, vehicle, person,
particle. It is a **property tree**: named nodes with typed attributes and
child nodes. Stored in two encodings:

- **Binary** — 4293 of 4295 base-game files. Grammar below parses all of them
  exactly to the last byte. **Confirmed.**
- **UTF-16LE XML** with BOM — 2 files (`Persons/PersonPhysics.e4p`,
  `Persons/PersonChildPhysics.e4p`), root `<Prototype Name="…">`. The engine
  evidently accepts both, so our codec must too. Mods use it as well (BFERF:
  `Vehicles/Zivilfahrzeuge_Spezial/VW_T6.1_Strom.e4p`).

BFERF v1.0.2: 3000 of 3001 binary files parse with the grammar below; the
other one is the XML form. Mods also contain **`.e3p`** files: Emergency 3-era
prototypes in the same UTF-16 XML form (BFERF: 43).

## Binary grammar

```
file   := lstr path, groups
groups := u32 nGroups, { u32 count, node × count } × nGroups
node   := lstr name, groups, u32 nAttrs, attr × nAttrs
attr   := lstr key, u32 type, value
lstr   := u32 nChars, nChars × UTF-16LE code unit  (no terminator)
```

All integers little-endian. `path` is the prototype's own path with the
`mod:` prefix, e.g. `mod:Prototypes/Houses/Dummy/m14_dummy.e4p`.

### Attribute types

| Type | Value | Examples | Confidence |
|---|---|---|---|
| 1 | 32-bit integer (also used for booleans) | `Placement`, `CastShadow`, `ID`, `class` | likely (signedness unknown) |
| 2 | 32-bit float | `PosX`, `mass`, `density`, `speed` | likely |
| 4 | string (`lstr`) | `Name`, `ModelName`, `Filename`, `Rotation` | confirmed |

No other type ids occur in the base game. Some numbers are stored as strings:
`Rotation` is a 3×3 matrix written as nine space-separated decimals.

### Groups

Children are stored in groups; each group holds `count` nodes. In the base game
every group seen so far has `count = 1`, which looks like the writer emitting
one group per child. **Open:** check mods for `count > 1`; a byte-exact writer
must keep the original grouping.

Independently confirmed by the community Blender add-on
(`reference/tools/blender/io_scene_e4p.zip`), whose binary writer emits exactly
this structure.

## Community XML text form (`BinaryPrototype`)

The community tools use an XML text form of the same tree (not read by the game;
converted to binary by a separate community compiler, "generator 1.1.1"):

```xml
<BinaryPrototype path="mod:Prototypes/Vehicles/LightingTool/x.e4p" generator="1.1.1">
  <Prototype str:Name="x" int:isparticle="0" float:ResistanceShot="0" ...>
    <Children/> <animations/> <defanim str:name="none"/> <commands/>
    <lights> <light int:id="0" ...> <points> <point float:x=".." .../> </points> ... </light> </lights>
  </Prototype>
</BinaryPrototype>
```

The attribute prefix gives the type: `int:` = 1, `float:` = 2, `str:` = 4.
This is a lossless text form, useful for diffing and as a debug dump format.

### Lights (from the add-on)

`<lights>` holds one `<light>` per light, each with `<points>` (4 × `<point x y z>`)
and `<polydata int:polygon>` with optional `<litpolygon litpolycolor textured texture>`
+ points. Light attributes: `id radiate corona billboard offset("x, y, z" string)
flashfreq flashoffs coronasize color lightmap coronatex capintensity ilimit
lighttype lightvis burnstatus brightlight darklight`.
`color` is 32-bit ARGB with alpha 0xFF (`0xFF000000 | rgb`), so it reads as a
negative signed int.

## Example (house)

```
<Prototype>
  Name = 'm14_dummy'               ModelName = 'mod:Models/Houses/Dummy/m14_dummy.V3O'
  Placement = 3   CastShadow = 1   Collision = 1   TerrainNameN = 'Barricade' ...
  <Children>  <animations>  <defanim name='none'>  <commands>  <lights>
```

Vehicles add `<Children><Child Filename=… PosX PosY PosZ Rotation Instantiate BurnStatus>`
for attached sub-prototypes (rotors, particle effects) and `<PhysicsObject>`
with `RigidBody`/`Geom` (mass, density, friction, box size, collision mode).

Print any file with `python3 -I tools/e4p_tree.py <file.e4p>`.

## Open questions

- Full list of node and attribute names and their meaning (survey all files
  and mods, write a schema).
- Companion `.smu` files next to some prototypes.
