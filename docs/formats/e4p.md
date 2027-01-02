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

Children are stored in groups; each group holds `count` nodes. **Confirmed:**
every group in all 10,411 binary files of the base game, BFERF and KH has
`count = 1`, so the writer emits one group per child. Our model still keeps
any other grouping (`PropertyNode::child_groups`) so that such a file would
also round-trip.

### Telling binary from XML

**Confirmed:** do not test for a leading `<`. The binary form starts with the
path length, and a path of 60 characters gives `3C 00 00 00`, which begins
with `<` (base game: 25 files). Binary files always have a zero byte in their
first 8 bytes; 8-bit text XML never does; UTF-16 XML starts with a BOM.

## Implementation

`src/codec/legacy/e4p.cpp` reads both forms into `oe::model::PropertyDocument`
and writes the binary form. `oe-tool corpus` checks every prototype:

| Corpus | Files | Binary | XML | Binary byte-exact round trip |
|---|---|---|---|---|
| Base | 4295 | 4293 | 2 | 4293/4293 |
| BFERF | 3044 | 3000 | 44 | 3000/3000 |
| KH | 3161 | 3118 | 43 | 3118/3118 |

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

### Lights

`<lights>` under `<Prototype>` holds one `<light>` node per light, in houses and objects as
well as vehicles (base game: 437 prototypes, 2,838 lights). Each has `<points>` (4 ×
`<point x y z>`) and `<polydata polygon=0|1>` with zero or more
`<litpolygon litpolycolor textured texture>` nodes, each with `<point>` children. Meaning,
drawing and the flash curve: [legacy/vehicle-lights.md](../legacy/vehicle-lights.md);
value ranges: [legacy/light-survey.md](../legacy/light-survey.md).

| Attribute | Binary type | Meaning | Status |
|---|---|---|---|
| `id` | int | Unique within the prototype; maps and `SetLightEnabled` use it | confirmed |
| `radiate` | int | 1: the `<points>` quad lights the surroundings | confirmed |
| `corona` | int | 1: draw the corona | confirmed |
| `billboard` | int | "fake volume" (add-on) | unknown |
| `offset` | string `"x, y, z"` | Corona position, prototype space | confirmed |
| `flashfreq` | float | Flash speed, 0–17.4; below 0.001 (often 1e-7) steady | likely |
| `flashoffs` | float | Phase, 2 units = one cycle; 0–10 | likely |
| `ilimit` | float | Threshold of the flash curve, 0–0.99 | likely |
| `capintensity` | int | 1: full brightness above the threshold | likely |
| `coronasize` | float | 4–128, a size in the world (shrinks with distance) | unit unknown |
| `coronatex` | string | File in `Textures/Coronas/` | confirmed |
| `lightmap` | string | Radiation texture in `Textures/Lightmaps/` | confirmed |
| `color` | int | ARGB, alpha 0xFF (negative as signed); tints the radiation, not the corona | likely (radiation), confirmed (corona) |
| `lighttype` | int | 0 standard, 1 brake, 2 blue, 3 head, 4 special, 5–7 traffic green/yellow/red, 8–9 blinker left/right | confirmed |
| `lightvis` | int | 0 always, 1 at night, 2 randomly at night; decides when a standard light (`lighttype` 0) is on by itself | likely |
| `burnstatus` | int | Damage mask like a child’s `BurnStatus`; 3 excludes fully burnt | likely |
| `brightlight`, `darklight` | int | Likely select the glow or darkening polygon effect (not day and night versions) | unknown |

- `litpolycolor` is ARGB like `color`; `textured = 1` uses `texture`.
- `<points>` are the radiation quad, flat (all `z` equal) in every radiating light
  (**confirmed**). Non-radiating lights often keep the default ±100 square.
- `darklight` is missing on 38 base lights (older editor version): read it as 0.
- **XML form:** the same names; `color` and `litpolycolor` are 8 hex digits (`ff969696`),
  not signed integers (**confirmed**, BFERF).
- Attached children (doors, superstructures) carry their own lights, in their own space.

`codec::legacy::read_lights` (`oe/codec/legacy/lights.hpp`) reads them into
`model::Light`; the `PropertyDocument` still keeps every attribute (round trip is
byte-exact).

### Reflection flags

Two `int` (0/1) attributes on every `<Prototype>`, the editor's "Reflection" and
"AlphaReflections" checkboxes (**confirmed**, `UI/Dialogs/proto_obj.xml` and data):

- `Reflection`: the model reflects its surroundings (mostly vehicles).
- `AlphaReflection`: the alpha of the diffuse textures (DDS with alpha) is a reflection mask, black
  for plain surfaces, brighter for shinier ones; it is not transparency. Used for hi-vis
  clothing and signs ([reflective materials](../legacy/vehicle-lights.md#reflective-materials-alphareflection)).

## Example (house)

```
<Prototype>
  Name = 'm14_dummy'               ModelName = 'mod:Models/Houses/Dummy/m14_dummy.V3O'
  Placement = 3   CastShadow = 1   Collision = 1   TerrainNameN = 'Barricade' ...
  <Children>  <animations>  <defanim name='none'>  <commands>  <lights>
```

`TerrainNameN` (**confirmed** on hydrants and houses) names the normal terrain type.
OpenEmery stores it as `UnitPrototype::surface_terrain`. When a person outside a
building tries to walk onto an object, the corresponding movement class must have
positive speed on that surface. Unknown types keep the ground fallback. Alternate
damage states are still open.

`Collision` (0/1) is 1 on the KH fire-brigade vehicles and doors looked at
(`Prototypes/Vehicles/__ Feuerwehr/`); KH's parking marker `pos_maker.e4p` in that folder has 0. OpenEmery reads it as "others keep clear of it"
(`UnitPrototype::collision`, **likely**): vehicles drive through a 0 and parking ignores it.

Vehicles add `<Children><Child Filename=… PosX PosY PosZ Rotation Instantiate BurnStatus>`
for attached sub-prototypes (rotors, particle effects) and `<PhysicsObject>`
with `RigidBody`/`Geom` (mass, density, friction, box size, collision mode).

Print any file with `python3 -I tools/e4p_tree.py <file.e4p>`.

## Collision shapes

`<PhysicsObject>` holds `modelTransX/Y/Z` and `<RigidBody>` nodes (`x y z`) with `<Geom>`
children. A geom's centre is modelTrans + body + its own `x y z`, in prototype space
(**confirmed** on vehicles and trees against their sizes).

| Geom attribute | Meaning | Status |
|---|---|---|
| `class` | 1 box, 2 sphere, 3 cylinder, 4 capsule along Z | likely |
| `width`, `height`, `length` | box sides along X, Y, Z | confirmed (cars, tree trunks) |
| `radius`, `length` | sphere, cylinder | likely |
| `Yaw`, `Pitch`, `Roll` | radians about X, Y, Z: `R = Rz(Roll) Ry(Pitch) Rx(Yaw)` (**Roll is the vertical axis**) | likely; the signs are not checked against the game |

The editor offers four shapes (**confirmed**, screenshot of the original editor). The class 3/4
distinction is **likely** from the base files. The 102 class 3 shapes include barrels and
round tables. The 14 class 4 shapes include broken branches, a grenade and rounded tanks.
OpenEmery currently picks both as cylinders. The sibling `RouterCollisions` list contains
`Collision` rows with `body`, `geom` (zero-based indices, **likely**) and `collision`.
`Enabled`, `freezed`, `static` and `UseAlwayPhysicsGeometry` are integer switches on
`PhysicsObject` (**confirmed** spelling). A `FileRef` can name shared person geometry.

Base game: 5,146 of 5,269 geoms are boxes. Many prototypes have none (most doors and wheels,
persons), and then OpenEmery uses the map's bounds or the models'. `Collision = 0` switches the
shapes off. Read by `codec::legacy::collision_shapes`.

An open house's `<PhysicsObject>` geom covers only its floor slab (for example, KH's
`one_family_house_i_02_floor.e4p` is 102 units tall and `Bahnhof_floor.e4p` is 4 units tall); its
walls, windows, doors and ceiling are attached child prototypes whose own models are not in that
geom, so pointer picking in `oe-viewer` tests an open house's drawn triangles instead.

## Model and attached prototypes

- `ModelName` on the `Prototype` node names the `.v3o` (**confirmed**: the viewer
  draws base `m05` and KH `freeplay` from it). Particle prototypes (`isparticle = 1`)
  also have one but draw particles.
- Other prototypes are attached through `Child` nodes inside lists of the
  `Prototype` node: `Children` (e.g. particle effects), `Wheels`, `Doors` and
  `Superstructures` (e.g. a fire boat's cannon). Each `Child` has `Type` (0 = child,
  2 = wheel, 3 = door, 4 = superstructure in the samples; **likely**), `ID`, `Name`,
  `Filename` (the attached `.e4p`), `PosX/PosY/PosZ`, `Rotation`, `Instantiate`,
  `BurnStatus` and a type-specific node (`VehicleWheel`, `Door`, `VehicleSuperstructure`).
  `VehicleWheel Steering` is 1 on the front wheels and 0 on the rear ones of the base
  vehicles looked at, but play observation indicates the engine does not really define front wheels,
  so OpenEmery ignores it: the viewer finds the front axle from where the wheels are
  (docs/presentation.md "Wheels").
- `Instantiate` of a `Children` entry: 1, always there; 0, there on a map object only if the
  map lists its `ID` ([e4m.md](e4m.md#object-children), **likely**). It means nothing visible
  for `Wheels`, `Doors` and `Superstructures`, which are always drawn.
- `Rotation` holds the rows of the child-to-parent rotation, row by row:
  `parent = Rotation · child + Pos` (**confirmed** visually: with this reading the
  doors and wheels of `Vehicles/Police/stw.e4p` sit in their openings; transposed, the
  door, rotated by 90°, sticks out of the car). Same convention as `.e4m` objects.

### Fire attributes and fire children

- `<Prototype>` carries `Material` (e.g. `"Car"`, `"Person"`, `"HouseSmall"`; empty when only children burn) and `SmokeLevelDuration` (seconds, on vehicles) (**confirmed** across surveyed base/BFERF/KH `.e4p` files).
- `<FireChild>` nodes (either directly under `<Prototype>` or inside `<Children>`) define places that catch fire (`Name`, `ID`, `PosX/PosY/PosZ` in prototype space, `InnerRadius`, `OuterRadius`, `Material`, `Inhouse` `0`/`1`, `Unlink` `0`/`1`) (**confirmed**, read in `src/codec/src/legacy/fire.cpp`; zero missing materials across 4,295 base, 3,001 BFERF and 3,118 KH prototypes).

- `HalfBurnedModelName` and `FullBurnedModelName` are optional mesh paths (**confirmed**).
  In the base game's binary prototypes surveyed, 28 object roots list both and 97 list only
  the full model. None of the 684 vehicle, 181 house or 369 open-house roots list either.
- A child's `BurnStatus` is a bit mask (**confirmed**). Normal is 1, half burnt 2, fully
  burnt 4. Thus 7 permits all three, and nearly every vehicle child has it. No surveyed vehicle
  child has 0; `oe-editor` wrote it for new parts up to 0.1.4, so OpenEmery reads 0 as 7. Six open-house children in that survey specify 2 alone.

Open houses: the map places only the `*_floor.e4p`; its walls, doors and roof are attached
`Child` nodes in the lists `Walls`, `Doors` and `Ceiling` (**confirmed** on Montana's
`boutique01_floor.e4p`). OpenEmery does not draw the `Ceiling` list while a player's unit is
inside or a script has opened the ceiling.

For [open-house navigation](../legacy/open-houses.md), OpenEmery uses the normal-state
`Walls` children as static blockers, with each child's position, rotation and scale.
As in the viewer, the list identifies these parts regardless of filename or `Instantiate`.
The mesh uses the actual wall triangles, not a solid rectangle across doorways. Neither
`Doors` nor `Ceiling` is a static blocker. Inside a house with a navigation mesh, an
unreachable patrol endpoint fails the path instead of sending the walker through a wall.

### Unit data (vehicles, people, open houses)

Read by `codec::legacy::unit_prototype()` (`src/codec/src/legacy/units.cpp`) into
`model::UnitPrototype`:

- `TaskType` on `<Prototype>` is the legacy `VehicleType` enum number (**confirmed** on
  the base squad: TLF 8, STW 17, MTW 15, PHC 16, ITW 20, NEF 21, RHC 22, RTW 24, ASF 4,
  cab 25; civil cars 0). `Vehicle::GetVehicleType` returns it.
  **Confirmed** on base TLF, FLB and LPF: types 8, 10 and 11 respectively, each with
  a `cannon` superstructure and an `Extinguish` command. BFERF’s three TLF_WERFER
  helpers use 8, 8 and 11, and AUBMP’s DLK/FLB/TLF/TMF_WERFER helpers all use 8.
  These helpers have a `CANNON` superstructure and empty command lists.
- `TerrainClass` follows the order of the legacy terrain/mover classes; 8 is the
  airplane class (**confirmed** for LF, RHC and PHC, the flying ones in the base game).
  Mods do not always set it: KH's rescue helicopters (DRF, REGA, BMI, SAR) have
  `TerrainClass` 1 (car) with `TaskType` 22 (**confirmed**), and they fly in the game, so
  OpenEmery flies the helicopter types PHC 16, RHC 22 and TV_HELI 29 whatever their
  terrain class (**likely** what the engine does).
- `NumPassengers` / `NumTransports`: mostly 0 on squad vehicles (**confirmed**; ITW 4 / 9
  is an exception). The seats then come from `Specs/vehicles.xml` `space` / `loadspace`
  ([specs-xml.md](specs-xml.md)). For vehicles absent there the server also reads
  [unit.xml](units.md) capacities. Montana lists one crew seat and one transport place
  for its purchasable ranger truck there (**confirmed**). A vehicle with a `TaskType`, 0 seats and no catalogue entry
  takes nobody until a script calls `SetMaxPassengers` (**likely**: AUBMP's fire alarm panel
  `BMA_01` is such a vehicle, and its `EnterCar` refuses only a vehicle without a free seat).
  A civil car (type 0) with 0 keeps OpenEmery's default of 4.
- Doors: each `Doors` `Child` has `PosX/PosY/PosZ` and a `<Door>` node with `ActionType`
  and `Entrance`. `ActionType` 1 = equipment door, 2 = person (passenger) door,
  3 = special (rear door, loading) (**likely**: matches where the doors sit on TLF, RTW,
  STW). `Entrance = 1` marks the doors of open houses (`*_floor.e4p`) that people walk
  through (**confirmed** on `OpenHouses/ruin10/ruin10_floor.e4p` and others).
- **Likely** a non-entrance door with `ActionType = 17` starts locked. Of 94
  door children in the base open houses, eight inner doors use it, including
  the two tyre warehouse variants' named office doors. Mission 02 gives an
  axe hint near that office and checks for axe work inside the warehouse.
  Two entrances also use 17. Their initial lock still follows the building's
  placement flags. The meaning of 16 and 18 remains unknown.
- **Confirmed** on the installed base open houses. 60 include a
  `JumppadTarget` child, six with `IsUsed = 1`, including the virtual
  floors in missions 15 and 16. The target's `PosX/PosY/PosZ` are **likely**
  local to the floor. OpenEmery applies the house rotation and translation
  to obtain the target for the jump pad command. Incomplete coordinates
  and disabled targets are ignored. The target matrix is **likely** local to the house.
  OpenEmery adds its yaw from `m03` and `m00` to the house heading when placing the pad.
  All six enabled base targets use the identity matrix.
- **Confirmed** in the 369 base `Prototypes/OpenHouses` files. 58 prototypes have
  at least one wall, door or ceiling child. Of these, 52 have ceiling children,
  47 mark one entrance, ten mark two and one marks none. All 94 door child
  `ID` values differ from their one-based list positions. 25 doors have nonzero
  `Door.GroupId`. Nine first entrances have local `PosZ` at or above 100.
  Keep `Rotation` and the child ID even for `Instantiate = 0` (ruin10's virtual
  entrance is 7700). See [door points and ground entry](../legacy/open-houses.md).
- **Confirmed** on those 94 doors. All have a vertical axis and an `OpenAngle`
  of 90 or −90 degrees. 89 have `Door.Type` zero, five have type one. **Likely**
  type zero swings about the child origin. Type one's motion is **unknown**.
- Model space: x forward, +y to the left (**likely**: the passenger doors of the squad
  vehicles sit at -y, the right-hand side).
- `Flags` on `<Prototype>` holds the legacy `ObjectFlag` bits (**confirmed**: the base
  equipment tender `gtf.e4p` has 8981936, which includes `OF_HAS_FIRE_EXTINGUISHER`
  1<<16, `OF_HAS_HOSE` 1<<19 and `OF_HAS_FIREAXE` 1<<23; values from Em4.exe,
  `api/legacy/em4-enum-values.json`). The `OF_HAS_*` bits say which equipment a person can
  take from the object and become `UnitPrototype::carries` (`EQUIP_*`): extinguisher
  1<<16, shears 1<<17, chainsaw 1<<18, hose 1<<19, jump pad 1<<20, roadblock 1<<21, flash
  grenade 1<<22, axe 1<<23. Base carriers: `rw.e4p` (all), `gtf.e4p` (extinguisher, hose,
  axe), the object `Objects/Misc/firehosebox.e4p` (hose); the base TLF has none.
- Hose connectors: children named `connector0`, `connector1`, … (in `Superstructures`;
  also read from `Children`, `Doors`, `Wheels`), whose `PosX/PosY/PosZ` is where a hose
  is screwed on (**likely**: four on `gtf.e4p` at its corners, 27–28 units up; two to four
  on many BFERF fire vehicles).
- `Siren` or `SirenSound` (a sound path) on `<Prototype>`: provenance **unknown**. Neither has
  been seen in the original's or a target mod's prototypes. OpenEmery reads them as an extension
  for an attached part's siren ([audio.md](audio.md)).
- Attached prototypes are read once per file, at most 1,024 per vehicle and four deep. A part that
  is off at the start (`Instantiate` 0) adds no hose connector, even if it is switched on later.
- Hydrants: no flag marks them, neither in the prototype nor on the map (map `flags` 0,
  category "Street"). OpenEmery takes a prototype whose `Name` starts with "Hydrant",
  followed by the end, a space or a digit, and does not contain "sign" (**likely**:
  base `hydrant01.e4p` is "Hydrant 1"; mods have "Hydrant 2", KH "Hydrant 2 open"; the
  signs "Hydrant Sign" and "Hydrantenschild" and KH's vehicle "Z Hydrant" are left out).
  Whether signs also behave as usable hose connections in play is **unknown**.
- Jump pads (**confirmed** for the two base equipment prototypes). The deployed cushion
  has `Name` equal to `Jump Pad 02`, ignoring case. `Jump Pad 01` is the packed model.
  The server also recognizes the placement prototype configured by
  `deployed_jumppad` in `OpenEmery/compat.toml`. `packed_jumppad` supplies the folded clip.
- The unit loader keeps placed objects and houses with flags, connectors, doors, animations,
  surface terrain or a recognized hydrant or jump pad name.

### Attachments and clips

- **Confirmed** in the base binary prototypes. `Walls` (250 children) and singular `Ceiling`
  (52 children) contain `Child` records of Type 0 with the same transform fields as
  `Children`. Door children have Type 3. `JumppadTarget` carries `IsUsed`, `PosX/Y/Z`
  and a matrix `m00` through `m08`.
- **Confirmed** fields. `defanim.name` can name a starting clip independently of the
  `animations` list, including `none`. Individual `animation` rows store `name`, integer
  `mode` and float `speed`. **Likely** mode mapping from the original inspector choices,
  animation info and observed clips is 0 single, 1 loop, 2 ping-pong. The base binary
  prototypes contain 225, 349 and 1 entries respectively.

### Person data

**Confirmed.** The simulation retains the prototype's `Name` as the unit
label. Free play checks that label when choosing a car thief. A map object
can have a different name, and multiple files can share a label.

Only person prototypes carry these keys (**confirmed**: no vehicle or object prototype
has them). Read by `codec::legacy::unit_prototype()` into `model::PersonPrototype`:

- `Role` on `<Prototype>`: the legacy `PersonRole` (1 civilian, 2 squad, 3 gangster,
  4 drowning, 5 animal) (**confirmed** on the base squad, civilians and animals).
- `SquadType`: 1 fire, 2 police, 3 ambulance, 4 technical (**likely**: matches the
  folders of the base squad prototypes). `Gender` is 0 male, 1 female, 2 child or 3 animal per the SDK.
- `AnimalRole` gives the default animal behaviour. The SDK names 7 crow,
  8 dove and 9 seagull. These correspond to the base game's airborne `bird02`,
  `bird03` and `bird01` respectively. The ground pigeon `dove02` has 11 and the
  rescue dog has 13. A [placed animal](e4m.md) can override it.
- **Confirmed** for skeletal people. The original game applies a uniform scale of 0.7 to the
  skeleton when `Gender = 2`. Values 0, 1 and 3 leave the scale unchanged. This also applies
  to squad members. AUBMP uses 2 on 57 of its 58 squad prototypes, including the adult
  firefighter `FWM`. Apply the scale once per prototype instance. Model bounds alone cannot
  predict it, as some models already store smaller bounds while others retain full-size bounds.
- `<Resistance>` with eight `<Type index="…" value="…">` children: resistance per legacy
  injury reason (**likely**; mostly 0). Survey of the non-zero values (2026-12-17,
  `tools/e4p_tree.py`): the base game has none on Shot (index 2); fire 3000 on firefighters,
  6000 with the breathing mask, contamination 100000 on the ABC unit. BFERF: Shot 9999 only on
  `Technik/Dach.e4p` (with energy, drowning and contamination 9999); fire 3000 on many. KH:
  Shot 100 on `BPOLh.e4p` (police, SquadType 2), 10000 on every reason 2-7 on `FFTS.e4p`.
  Scripts set 999999 on every reason as "invulnerable" while a hose is attached (BFERF and KH
  `attachfirehose.script`) and back to 0. How the original turns a value into less damage is
  **unknown**; OpenEmery's formula is in [sim.md](../sim.md#violence).
- `OEVest` (float, 0..1) on `<Prototype>`: an **OpenEmery extension**, the person's ballistic
  vest (docs/sim.md "Violence"); clamped to 0..1, absent = none.
- `OELivery` (string) on `<Prototype>`: an **OpenEmery extension**, the picture behind the unit's name in the
  new interface, a path without a device (`OpenEmery/Liveries/north.png`); absent = that of its service
  ([editor.md](../editor.md#livery)).
- No key says "paramedic team" or "rescue dog". OpenEmery takes a prototype with the
  animation `paramedicget` as a paramedic team (the two-person stretcher team) and one
  with `findperson` as a rescue dog (**likely**: true for `paramedic.e4p` and
  `rescuedog.e4p` only in the base game).

## Open questions

- Full list of node and attribute names and their meaning (survey all files
  and mods, write a schema).
- Companion `.smu` files: see [smu.md](smu.md).
