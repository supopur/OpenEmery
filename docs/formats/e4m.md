# Map Formats: `.e4m`, `.eft`, `.lit`, `.v3d`

Little-endian binary and ASCII formats used for Emergency 4 / 911: First Responders maps, terrain textures, and Vision terrain templates.

## Overview & Purpose

- **`.e4m`** (`EM3M` magic, inherited from Emergency 3): Complete map scene graph — terrain heightmap, companion `.eft` floor path, map bounds, prototype precache list, placed objects/houses/vehicles/persons/open houses with transforms, liquids, virtual objects, paths, fire objects, triggers, spawn/waiting/stopping points, detail polygons, sound emitters, decals, a 256×256 surface/navigation byte grid, environment settings, and optional freeplay regions.
- **`.eft`**: Companion terrain floor texture archive storing a 16×16 chunk index table and packed 512×512 DXT1 texture tiles.
- **`Maps/empty.lit`** (`VLIT` magic): Vision Engine lightmap atlas/index template referencing `litpage1ofempty.dds` for a 16×16 heightfield terrain grid.
- **`Maps/empty.v3d`** (`[VNUM=1.72]` ASCII text): Vision Engine world geometry template defining the 16×16 (`256` heightfields, `17×17 = 289` vertices) base terrain mesh and shader/texture references.

## File Counts & Compression

Surveyed across all three corpora using [tools/e4m_survey.py](../../tools/e4m_survey.py):

| Corpus | `.e4m` | `.eft` | `.lit` | `.v3d` | Container (`D3 C0 37 13`) | Complete Parse Rate |
|---|---|---|---|---|---|---|
| Base (`911 - First Responders/Data`) | 26 | 25 | 1 (`Maps/empty.lit`) | 1 (`Maps/empty.v3d`) | 0 / 53 | 53 / 53 |
| BFERF (`BFERF v1.0.2`) | 4 | 3 | 0 | 0 | 0 / 7 | 7 / 7 |
| KH (`Kralovske Hradiste mod`) | 3 | 2 | 0 | 0 | 0 / 5 | 5 / 5 |
| **Total** | **33** | **30** | **1** | **1** | **0 / 65** | **65 / 65** |

None of the 65 surveyed files are wrapped in the `D3 C0 37 13` zlib container (uncompressed directly on disk), though engines/tools should still unwrap the container if encountered. Note that `autosave.e4m` exists in all three corpora without its own `.eft`, instead referencing `base:/maps/default/default.eft` (base, KH) or `mod:Maps/freeplay.eft` (BFERF).

---

## `.e4m` Binary Map Format

### Shared Primitive Types (`32/32` modern maps; `lstr8` also in `0x105`)

- **`lstr8`**: `u32 char_count` + `char_count` Latin-1 bytes + `u8 0x00` null terminator (**confirmed** `33/33`; empty string = `5` bytes).
- **`lstr16`**: `u32 char_count` + `char_count * 2` UTF-16LE bytes + `u16 0x0000` null terminator (**confirmed** `32/32`; empty string = `6` bytes). Differs from [`.e4p`](e4p.md), which omits the null terminator.
- **`bbox`**: `6 × f32` (`min_x, min_y, min_z, max_x, max_y, max_z`), 24 bytes (**confirmed**).
- **`poly` (`always_bbox` parameter)**:
  - `u32 ver` (`0x101` or `0x102`), `u32 count`, `count × 3 × f32` points (12 bytes/point), `u8 flag`.
  - If `flag != 0` or `always_bbox` is true: `3` bytes (`0xff 0xff 0xff` or `0xa0 0xa0 0xa0`, **unknown**) + `6 × f32` AABB (`27` extra bytes, **confirmed** `32/32`).
  - **Quirk**: `always_bbox` holds inside `0x20` Liquids (always reads the 27-byte tail even when `flag == 0`, **confirmed**).

### Version Variants & Quirks

| `v1` | `v2` | Count & Corpora | Structural Differences | Confidence |
|---|---|---|---|---|
| `0x102` (`258`) | `0x105` (`261`) | 1 (`Base/Maps/default/default.e4m`) | Legacy minimal template: 24-byte header, flat `513×513` heightmap (`0x4e20 = 20000` everywhere), `lstr8` `.eft` path, then 52 trailing bytes (zeros + `u32 12` + `u32 0` + `u32 1` + `00 00 00`). No actor/object sections. | **confirmed** |
| `0x103` (`259`) | `0x122` (`290`) | 17 (Base `m01,m02,m04..m08,m10..m12,m14..m20`) | 24-byte header; omits the `v2 >= 0x123` 28-byte freeplay bounds + region list near EOF. | **confirmed** |
| `0x103` (`259`) | `0x123` (`291`) | 6 (Base `campaign,freeplay,multiplayer,m03,m09,m13`) | 24-byte header; includes the `v2 >= 0x123` freeplay bounds + region list near EOF. | **confirmed** |
| `0x103` (`259`) | `0x124` (`292`) | 9 (Base `autosave,tutorial`, 4/4 BFERF, 3/3 KH) | **25-byte header**: inserts `u8 hdr_byte` (`0x00` in all 9/9) at offset `0x0c` before `v3`; includes `v2 >= 0x123` freeplay bounds + region list. | **confirmed** |

Note: Both mods (BFERF and KH) exclusively use `v1=0x103, v2=0x124`, the newest editor/patch map version (`32/32` modern maps; `9/9` for `0x124`).

### Top-Level Layout (`v2` in `0x122..0x124`, `32/32` files)

| Offset | Size | Type | Meaning | Confidence |
|---|---|---|---|---|
| `0x00` | 4 | `char[4]` | Magic `"EM3M"` | **confirmed** (`33/33`) |
| `0x04` | 4 | `u32` | Format major version `v1` (`0x102` or `0x103`) | **confirmed** (`33/33`) |
| `0x08` | 4 | `u32` | Format minor version `v2` (`0x105`, `0x122`, `0x123`, `0x124`) | **confirmed** (`33/33`) |
| `0x0c` | 0 or 1 | `u8` | Present only if `v2 >= 0x124`; always `0x00` (`9/9`) | **confirmed** (`9/9`) |
| `0x0c` / `0x0d` | 4 | `u32` | `v3` — next/max actor ID counter (`0` in `0x105`; matches max/initial `aid`, e.g. `89` in KH `autosave`) | **likely** (`32/32`) |
| `0x10` / `0x11` | 4 | `u32` | Heightmap width `w` (`513` in all `33/33` files) | **confirmed** (`33/33`) |
| `0x14` / `0x15` | 4 | `u32` | Heightmap height `h` (`513` in all `33/33` files) | **confirmed** (`33/33`) |
| `0x18` / `0x19` | `2*w*h` | `u16[w*h]` | Terrain heightmap (`526,338` bytes for `513×513`; `20000` flat baseline in `default.e4m`). See "Terrain heights" below | **confirmed** (`33/33`) |
| var | `lstr8` | `lstr8` | Floor `.eft` texture path (e.g. `"mod:Maps/m01.eft"`, `"base:/maps/default/default.eft"`) | **confirmed** (`33/33`) |
| var | 2 × `poly` | `poly[2]` | Two boundary polygons (map perimeter and playable/camera area; `0`, `4`, `6`, `7`, or `10` pts, `flag=1`) | **confirmed** (`32/32`) |
| var | 4 + 4 | `u32, u32` | `n_objs` (placed object count) and `n_protos` (precache entry count) | **confirmed** (`32/32`) |
| var | `n_protos` | `lstr16[]` | Precache prototype paths (`50,337` total across `32/32` maps, all `mod:Prototypes/...`) | **confirmed** (`32/32`) |
| var | `n_objs` | Object[] | Placed objects (`0x2`, `0x4`, `0x8`, `0x10`, `0x2000`), `124,243` total across `32/32` maps | **confirmed** (`32/32`) |
| var | list | Section[] | Ordered typed actor, scene, environment, grid, and region sections through EOF (table below) | **confirmed** (`32/32`) |

### Placed Objects (`n_objs` entries: `0x2, 0x4, 0x8, 0x10, 0x2000`)

Every placed entity in the main object array shares a common header (`124,243/124,243` entries):

| Field | Size | Type | Meaning | Confidence |
|---|---|---|---|---|
| `atype` | 4 | `u32` | Actor type flag (`0x2` Object, `0x4` House, `0x8` Vehicle, `0x10` Person, `0x2000` OpenHouse) | **confirmed** |
| `aver` | 4 | `u32` | Actor record version (`0x102` or `0x103`) | **confirmed** |
| `atype2` | 4 | `u32` | Duplicate of `atype` (`atype == atype2` on all `124,243` entries) | **confirmed** |
| `aid` | 4 | `u32` | Unique actor ID | **confirmed** |
| `name` | var | `lstr16` | Instance name (often `"Unnamed"`, or script target name) | **confirmed** |
| `bbox` | 24 | `bbox` | Axis-aligned bounding box (`6 × f32`) | **confirmed** |
| `gover`, `gflag` | 8 | `u32, u32` | Game-object version (`0x118` observed) and flag | **unknown** |
| `category` | var | `lstr16` | Editor/object category (e.g. `"Street"`, `"Vehicles"`) | **confirmed** |
| `proto_path` | var | `lstr16` | Prototype reference (`mod:Prototypes/.../*.e4p`) | **confirmed** |
| `u_placed` | 4 | `u32` | Placement/state flags | **unknown** |
| `pos` | 12 | `3 × f32` | World position `(x, y, z)` | **confirmed** |
| `rot` | 36 | `9 × f32` | 3×3 rotation matrix, stored row by row: the rows of the object-to-world rotation, `world = rot · local + pos` (see "Object placement" below) | **confirmed** |
| `ua`, `ub` | 8 | `u32, u32` | Unknown object integers (`1, 0` typical) | **unknown** |
| `children` | `4 + 4*n` | `u32 + u32[]` | `n_child`, then `n_child` `u32` IDs: the prototype's `Children` entries switched on for this object (see [Object children](#object-children)) | layout **confirmed**, meaning **likely** |
| `uc` | 4 | `u32` | Unknown integer | **unknown** |
| `anim` | var | `lstr8` | Current/initial animation name (e.g. `"none"`) | **confirmed** |
| `cmds` | var | `u32 + lstr8[]` | Saved script commands for this instance (`n_cmds` × `lstr8`), possibly empty | layout **confirmed**, complete list **likely** |
| `m1`, `l1`, `u1`, `l2` | var | `i32, u32[], u32, u32[]` | `m1` (`-1`), `n_l1` + `u32[]`, `u1` (`1`), `n_l2` + `u32[]`: light ids of the object (prototype `<light id>`; [e4p.md](e4p.md#lights)). The rest of the group is unknown | `l2` holds prototype light ids: **confirmed** (base maps: 849 lists equal the prototype's ids, 52 are subsets, none disjoint, most are empty). What listing an id means is **unknown** ([lights](../legacy/vehicle-lights.md#which-switch-turns-a-light-on)) |
| `tail_meta` | 10 | `u8, u32, i32, u8` | `b0 (0)`, `flags` (`MapObject::object_flags`, **likely** object flags, see below), `m2 (-1)`, `b_has_lights` | **unknown** |
| `lights` (historical extra key) | `4 + 6*n` | `u32 + (u32,u8,u8)[]` | Prototype fire child ID and two state bytes | ID **confirmed**, state **likely** |
| `b1, b2, tname` | `2 + lstr16` | `u8, u8, lstr16` | Unknown 2 bytes + target/trait `lstr16` | **unknown** |
| `sub_ver` | 4 | `u32` | Subtype block version (`0x101`, `0x108`, or `0x10c`) | **confirmed** |

OpenEmery uses `cmds` as the placement's own command list. The editor lets
the mapper remove commands or restore the prototype defaults.
[Welfordshire's station panels](../compatibility.md#welfordshire-station-panels)
share a prototype but save distinct lists. Combining each list with the defaults
exposes personnel calls for spawn points that the map does not contain.

All 211 IDs in the six-byte fire child records on base maps match a `FireChild` on the placed
prototype. The state bytes are **likely** active and burning, respectively.
OpenEmery starts the 71 children marked `1,1` burning and disables the 140 marked
`0,0`. Unlisted children remain enabled and unlit. In `m02` the burning records
mark three tyre piles and one of the warehouse's four fire children. In `m01`
they mark the barrel that the mission script explicitly allows to keep burning.
The codec keeps the raw records in `extra` for lossless writing.

**Likely** bit 31 of a person's `tail_meta.flags` is `OF_BLOCKED`. In base mission 4
the person under the tire and in mission 17 the three people under the debris all
have this bit set. The mission scripts query `HasBlockedPerson` on those four objects.

**Confirmed** across the 81 open-house placements surveyed in the base maps,
five have bit 1 set in `tail_meta.flags`, including the holiday house in mission 9.
**Likely** this is the entrance lock. OpenEmery uses nonzero placement flags
for these buildings, including bit 6 for accessibility. See [open houses](../legacy/open-houses.md).

Subtype suffixes immediately follow `sub_ver`:
- **`0x2` Object / `0x4` House / `0x2000` OpenHouse** (`sub_ver == 0x101`): 0 additional bytes (**confirmed**).
- **`0x8` Vehicle** (`sub_ver == 0x108`): `10B + lstr16 str1` (assigned path name, e.g. `"traffic_car04"`) `+ lstr16 str2 + lstr16 str3` (paired object name, `MapObject::linked_object`, e.g. `"ccarp_10"`) `+ 8B` (**confirmed**).
  Byte 9 of the ten-byte prefix (zero-based) is the vehicle's initial parking
  flag. A set byte lets a recovery crew target a parked vehicle even at full
  energy. This is separate from the transportable and recoverable object flags.
  The codec stores the first nine bytes in `extra.vehicle_a` and the parking
  flag in `MapObject::parked`.
  The middle string is empty (six bytes) in the original survey, but some mods
  populate it with a non-empty string. Its meaning is **unknown**. Treating it as
  fixed padding makes the next length start inside the string. The codec
  preserves it in `extra.vehicle_str2` and accepts the old six-byte
  `vehicle_b` on export of earlier native imports.
  On the base and BFERF freeplay maps all 70 prepared accident vehicles with a named
  patient have bits 0 and 4 set in `tail_meta.flags`. All 70 names resolve to people
  in their respective layouts (**confirmed**). Bit 0 **likely** denotes an enclosed
  person and bit 4 **likely** means transportable, matching the script flags.
  Across the 20 base campaign maps, 43 vehicles in missions 4, 7, 9, 10, 11,
  13, 14, 15, 19 and 20 have a nonempty third string. All 43 have bit 0
  set and refer to injured people (**confirmed**). In mission 14 the names
  `loc_person` and `waggon_fall_person` each match two people. The original
  tie-break is **unknown**. OpenEmery uses the first match in map order.
- **`0x10` Person** (`sub_ver == 0x10c`): `120B + lstr16 str1` (assigned path) `+ lstr16 str2 + u32 pver (0x101) + u32 pmode`:
  - `pmode in (1, 2, 5)`: `5B + u8 b_no_hall`; if `b_no_hall == 0` -> `lstr8 waiting_point + 9B`, else `14B` (**confirmed**).
  - `pmode == 3`: `48B` (**confirmed**).
  - `pmode == 4`: `16B` (**confirmed**).
  - **Likely** mode 3 overrides the prototype with the gangster role. The
    little-endian word at offset 25 of the 48-byte block is **likely** its
    behaviour. Across all 20 campaign maps the 20 mode-3 people have values
    1 (2), 3 (6), 4 (2), 5 (6) and 8 (4) (**confirmed**). Both dealers in
    mission 3 have 4 (armed civilian behaviour). The five dealers in mission
    5 and the factory owner in mission 10 have 5 (unarmed civilian behaviour).
    The mission 3 script checks the gangster role at departure and mission
    10 checks the factory owner's behaviour at arrest. OpenEmery reads this
    override for mode 3 with a valid behaviour in 0–9.
  - **Likely** mode 4 overrides the prototype with the drowning role. Across
    the 20 campaign maps all 11 placements in mode 4 (five in mission 12,
    two in 13 and four in 14) are injured with drowning reason 4 (**confirmed**).
    All six in missions 13 and 14 have assigned drowning paths. Reason 4 alone
    also occurs on people in mode 1 in missions 8 and 20.
  - **Likely** mode 1 on a gangster prototype means a civilian bystander.
    Mission 16 and mod concert crowds place spectators this way. OpenEmery
    honours a five-byte mode-1 block for these people, leaving other prototype
    roles alone: mode 1 also occurs on squad members and on an animal in
    mission 9. Script spawns without placement data retain the prototype role.
  - **Likely** mode 5 gives an animal's behaviour in the little-endian word at
    offset 1 of the five-byte `person_b`. The base maps place `bird01` with 9,
    `bird02` with 7 and `bird03` with either 8 or 7. A placement can thus differ
    from its prototype. OpenEmery accepts 0–13 and keeps the prototype default
    for an invalid value or block.
  - **Likely** the placed person role. Across 25 base, three old KH and four BFERF
    maps, all 58 people with mode 2 have `u_placed = 10`. The little-endian word at
    offset 1 in the five-byte `person_b` block matches squad behaviour values
    (firefighter 1, police 2, rescue 3, technical 4) in named examples.
    In old KH multiplayer, nine people named `FOXA_Start` use the same squad
    prototype. Only the shift manager has mode 2 and a map command. The other
    eight have mode 1 and `u_placed = 9`. Multiplayer ownership semantics are **unknown**.

### Person traits (the 120 bytes of a person record)

The first 120 bytes after a person's `sub_ver` hold its traits from the editor's traits
dialog ([editor-manual.md](../legacy/editor-manual.md#people-prototype-and-instance-traits)).
The map reader keeps them as hex in `extra.person_a`; `codec::legacy::person_traits()`
decodes them into `model::PersonTraits`. Survey: 3,080 persons in the base maps, 4,773 in
BFERF and KH, all 120 bytes with the layout below.

| Offset | Type | Meaning | Confidence |
|---|---|---|---|
| 0 | `u32` | Flags (bits `0x40`, `0x80`, `0x100` and others seen; **likely** the editor's blocked, visible, usable, portable, fleeing) | **unknown** |
| 4 | `u32` | State: bit 0 = injured (280 base persons, every one with health 0); bit 1 set on two `m06` persons | bit 0 **likely**, bit 1 **unknown** |
| 8 | `f32` | Health (1000 by default, 0 on the injured) | **confirmed** |
| 12 | `f32` | Life (1000 by default) | **likely** |
| 16 | `u32` | Injury reason (legacy `InjuryReason`: 0 unknown, 1 fire, 2 shot, 3 energy, 4 drowning, 5–7 contamination); 4 on the 9 drowning persons of `m20`, who are not injured | **likely** |
| 20 | `u32` | 3 on every person | **unknown** |
| 24–38 | | Mostly 0; byte 28 is 1 on two `m17` persons | **unknown** |
| 39 | `u32` | Number of resistances (8) | **likely** |
| 43 | 8 × (`u32`, `f32`) | Resistance per injury reason (index, value); 0 except index 1 (fire) at 3000 or 6000 on a few | **likely** |
| 107 | `f32` | Injured life drain (2.0 on 2,833 base persons, the manual's default) | **likely** |
| 111 | `f32` | Contamination drain (2.0 health per second before per-hit resistance) | **likely** (order as in the editor dialog) |
| 115 | `f32` | Medical life gain (10.0) | **likely** |
| 119 | `u8` | Blood puddle under the injured | **likely** |

### Object placement

An object's model is placed in the world by `world = rot · local + pos`, where `rot`
is the 3×3 matrix whose rows are the 9 stored floats in file order (row-major, acting
on column vectors, as in `oe/core/math.hpp`). **Confirmed** against the world-space
`bbox` the map stores for each object: transforming the bounds of the prototype's
models both ways and keeping the objects where only one reading matches the stored
`bbox` (within 2 units + 2 %), base `m05` gives 537 objects for the row reading and 0
for the transposed one, KH `freeplay` 1,230 and 7 (mod objects whose prototype
children widen the bounds). `tests/render/test_map_placement_game_data.cpp` checks
`m05` with the main model only (546 and 1). Rendered maps show the same: buildings sit
on their floor-texture footprints and street furniture lines up with the roads.

The `bbox` is the axis-aligned box around the placed object, including its child
prototypes (**likely**: it fits the models' bounds transformed by `rot` and `pos`).

### Object children

The `children` list holds the `ID`s of the entries of the prototype's `Children` list
([e4p.md](e4p.md#model-and-attached-prototypes)) that are switched on for this object; an entry
with `Instantiate 1` is there anyway, one with `Instantiate 0` only if listed. `Wheels`, `Doors`
and `Superstructures` are always there. Squad members placed by the map follow the same
rule for optional equipment. Persons created during the game start with their
`Instantiate 0` children off (crews' stretchers and ladders, **likely**). **Likely**, from these observations (2026-12-17):

- base `airplane02` lists none of its engine fires and `airplane03` none of its explosions;
  missions switch them on later;
- `Hangar01` objects list different subsets of the same prototype's children;
- `water_base` lists `water_flow` but not its `pump` and `sparks` effects;
- KH's wrecks list `U1`–`U4`, which `FOXCallManager` later switches off (`SetChildEnabled`);
- KH's 133 closed hydrants (`hydrant02.e4p`) list none, so their open lid (`cover`,
  `hydrant02_open.e4p`, ID 72736) is off; `FOXUseStandrohr` switches it on.

**Likely:** map-placed people outside the squad keep their props even with an empty list
(KH's shoppers carry a trolley). Extending that rule to squad prototypes (`Role 2`) put a
pallet truck and its cargo on Wegberg 8's dispatcher at the desk. The station map's
`bdienst_weekend` and `bdienst_night` list no children. Their prototype marks the truck,
crate and hoses `Instantiate 0`, and the mission checks whether the truck is enabled
before playing its equipped animation. Script switches still override these defaults.

`Instantiate 0` alone
does not mean hidden: it is the majority (base game: 3,157 `Children`, 713 `Wheels`, 323
`Doors` and 118 `Superstructures` entries). The viewer follows this
(`model::child_on_at_start`), except on vehicles. A vehicle placed by the map has all its children
too, listed or not (**likely**): practically every vehicle child is `Instantiate 0`, the original
editor lists all of them when the vehicle is placed (over 90 % of the placed vehicles with children in
eight corpora), and the lists that miss some are mostly out of date (NY Submod's hold IDs its
prototypes no longer have). A modder reports that a light mast and a parked ladder added to
vehicles show in the original and were missing here (2026-12-30). A vehicle created during the game (a script's `CreateVehicle`,
bought units) has no map list and starts with all its children on (**likely**, play observation,
2026-12-19): AUBMP creates every vehicle by script, its ladder trucks' folded ladder is an
`Instantiate 0` child (`Leiterpark`), and it switches off the ones it does not want. BFERF's
ambulance signs, seen off on 2026-12-17, are presumably switched off by its scripts. A script switches
them later with `SetChildEnabled`, which the viewer follows (`Snapshot::child_states`). Child names
are matched without case (BFERF's `hide_childs` switches `baby` off for the child `Baby`; whether
the original ignores case is **unknown**).

The vehicle exception applies only to the root list. For instance, nine AUBMP
vehicle prototypes including `1_HLF_1` attach the Weber rescue set as `TH`.
The set itself marks both hose connectors (`h0`, `h1`) and tools (`SC`, `SP`)
`Instantiate 0`. OpenEmery keeps these nested switches independent of `TH`.
A script can show a named part such as `TH/h0` while its parent is visible.
An unnamed, disabled entry below the root has no map or script switch. Its
meshes, lamps and particles stay hidden in every burn state.

### Sequential Sections After Placed Objects (`32/32` files)

Unless noted, each counted list begins with `u32 count`, and each actor entry begins with `actor_hdr`: `u32 aver` (`0x102`/`0x103`), `u32 atype`, `u32 aid`, `lstr16 name` (**confirmed** — note no duplicate `atype` word here, unlike `n_objs`).

| Order | Flag / Kind | Surveyed Total | Record Layout (after `actor_hdr` unless noted) | Confidence |
|---|---|---|---|---|
| 1 | `0x20` Liquid | 141 | `28B` (bbox + `u32`) + `poly(always_bbox=True)` + `12B` + `lstr8` (type/mat) + `6B` | **confirmed** |
| 2 | `0x40` VirtualObject | 3,337 | `24B` bbox + `u32 vover` + `4B` (height) + `lstr8` (terrain) + `poly` + tail (see below) | **confirmed** in base maps |
| 3 | `0x100` Path | 1,357 | `32B` (bbox + `8B`) + `u32 cnt` + `cnt×12B` (`3f` pts) + `28B` + `u32 pm` + `4*(seg+1)+1` B (`seg = cnt` if `pm==2` else `max(0, cnt-1)`). The `28B` look like a polygon tail: `u8` flag, 3-byte tint (`a0 a0 a0`), bbox (**likely**, from samples). Field meanings: see "Streets, paths and the area grid" | **confirmed** |
| 4 | `0x80` FireObject | 58 | `48B` (`6f` bounds + `u32` ver `0x104` + `3f` position + `f32` `inner_radius` + `f32` `outer_radius`) + `lstr8 mat` (e.g. `"kazonka8"`) + `4B` + `u32 c1` + `c1×(lstr8+24B)` + `u32 c2` + `c2×(lstr8+24B)` (particles) | **confirmed** |
| 5 | `0x200`, `0x400` | 0, 0 | Two `u32` counts; `0, 0` in all `32/32` maps | **confirmed** |
| 6 | `0x800` Trigger | 232 | `36B` (bbox + `u32` ver `0x102` + `f32` height, e.g. `1500.0` + `u32` flags, e.g. `0x30`, `0x0c`) + `lstr16 target` + `poly` | **confirmed** |
| 7 | `0x1000` Street | 944 | `32B` + `u32 cnt` + `cnt×12B` (`3f` pts) + `28B` + `max(1, cnt) × f32` widths. Streets: centre lines with a width per segment; see "Streets, paths and the area grid" | **confirmed** |
| 8 | `0x4000` SpawnPoint | 338 | actor header + `24B` + `u32 0x103` + `u32 kind` + `f32 interval` + `f32 limit` + `u8 1` + `u8 active` + `lstr16 path` + `lstr16` + `3f position` + `f32 100` + `u32 n_sp` + `n_sp×(lstr16 proto + f32 weight)` + `f32 speed` + `u32` | **confirmed** (layout) |
| 9 | Time / EntryPoints | 32 maps | No `actor_hdr`: `12B` (time h,m,s) + `u32 n_ep` + `n_ep×44B` + `23B` + `lstr8 timegradient` (e.g. `"Textures/Timegradients/timegradient_satur.tga"`) | **confirmed** |
| 10 | `0x8000` DetailPolygon | 1,564 | `28B` + `poly` + `20B` + `lstr8 tex` + `5B` + `u32 n` + `n×108B`: `n` unindexed triangles of 3 vertices of 36 bytes: `3f` position, `u32` color, `2f` uv, `3f` normal (see below) | **confirmed** |
| 11 | `0x10000` WaitingPoint | 382 | `77B`: bbox `6f`, `u32 0x104`, direction `3f`, centre `3f`, radius `f32`, then bytes and floats, ending with a second, independent float (see below) | **confirmed** |
| 12 | `0x20000` Sound | 323 | `28B` + `poly` + `lstr16 wav` (e.g. `"Wind01.wav"`) | **confirmed** |
| 13 | Cameras & reply groups | 32 maps | No `actor_hdr`: `24B` start cam + `u32 n_cam×(lstr8 + 24B)` (the 24 bytes of a start or named camera are `3f` eye, `f32` yaw, `f32` pitch, `f32` roll: see "Named cameras") + `u32 n_grp×(lstr8 + u32 n_mem×lstr16)` + `lstr8 preset` | **confirmed** |
| 14 | `0x40000` Bridge install point (`m08,m13,m14`) | 3 | Before `actor_hdr`: `u32 sub_ver (0x102)` + `actor_hdr` + `118B` (see below) | **confirmed** |
| 15 | `0x80000` StoppingPoint | 27 | `24B` bbox + `u32 sv (0x102)` + `60B` (`6f` + `9f` rot) + `poly` + `lstr16` + `5B` (bus stops / civil targets) | **confirmed** |
| 16 | Minimap/Pair Lists | 32 maps | `16B` (`4 × f32`) + `u32 (3)` + `3 × (u32 n + n×8B)` + `lstr8` | **confirmed** sizes for empty strings, **likely** string layout for nonempty values |
| 17 | `0x100000` Decal | 8,908 | `24B` bbox + `u32 dver (0x102)` + `lstr16 dds` + `24B` + `u32 nv, u32 ni, u32 nt` + `nv×32B` (`3f pos, 2f uv, 3f normal`) + `ni×u16` + `24B` bbox. `ni = 3 × nt`, a triangle list (**confirmed**, all decals). Vertices and the final bbox are offsets from the position in the `24B` placement block before the counts (see "Decals" below) | **confirmed** |
| 18 | Env Config & 256×256 Grid | 32 maps | `125B` (mission incident weights + fog/light floats) + `65,536B` (`256×256` `u8` area grid: outside / land / water, see below) | **confirmed** |
| 19 | Post-grid Extras (`m03,m04`) | 2 | `u32 n_extra` + `n_extra×(lstr8 + u8 flag + (8B if 0 else 76B))` (`n_extra=1` in `m03, m04`, `0` elsewhere) | **confirmed** |
| 20 | Direction, two factors and regions | 32 maps | `20B` (`5 × f32`); if `v2 >= 0x123`: `24B` (`3f` pos + `f32` `1200.0` + `u32, u32`) + `u32 n_reg` + `n_reg×(lstr8 name + 3f pos + u32 id)`; finally the trailer below (16 bytes without conditions) | **confirmed** |

The final five bytes of section 16 were zero in the initial corpus. Emergency3 MOD
1.0.5 free play has a length of 18, an ASCII identifier and a NUL in that position.
Treating the length as a fourth pair count misaligns the decals and grid. The
identifier's purpose is **unknown**. The codec keeps it in `minimap_label` and
preserves the older `pairs_3` and `pairs_flag` representation for empty strings.

### Virtual object tail

Before `vover 0x104` the tail is 2 bytes (**confirmed**, meaning **unknown**).
From `0x104` the observed layout is 3 bytes followed by an `lstr8` (**confirmed**
on base maps and Winterberg Kahdeksas 8.6, meaning **unknown**). An empty
string occupies 5 bytes, giving the 8-byte tail seen in base maps.

Winterberg's freeplay, winterberg_sommer, tutorial, multiplayer and
winterberg_winter maps store names including `desertdust02` here. Assuming
8 bytes misreads part of the name as the next actor version (`0x72657365`).
The codec preserves the prefix and name in `tail_prefix` and `tail_name`.
It also writes older native imports with the combined 8-byte `tail`.

### Terrain heights

- World height of a sample: `z = (sample − 32512) / 16` (**likely**). On level
  ground the bottoms of placed objects' bounds sit at this height: flat
  `20000` gives `−782`, matching the `−781`/`−782` z of boundary polygons and of
  most objects; KH `freeplay` hills at `28964` give `−219.75`, where objects stand
  at about `−220`.
- Rows run from **+Y to −Y**, columns from −X to +X (**likely**). With this order
  532 of 699 objects on level, non-default ground in base `m05` stand within 36
  units of the terrain; with rows reversed, 30 of 466.
- Spacing 64 units, `513 × 513` samples covering `−16384..+16384` on both axes
  (**likely**; matches `Maps/empty.v3d`).

### Detail polygon vertex colors

In all 33 maps the low 24 bits of the color are `0xFFFFFF`; the top byte takes all
256 values (**confirmed**). It is most likely alpha (the color read as
`0xAARRGGBB`), fading the detail texture out at polygon edges (**likely**). About 198,000 of
KH `freeplay`'s 1.45 million detail vertices have alpha 0, all on polygon edges;
the rest are `0xE0..0xFF`.

### Liquids (`0x20`)

Studied on all 141 liquids of the three corpora; drawn by `oe-viewer` (decision
D-030).

- **Points** describe a closed outline or an open river centreline. They
  carry their own heights. Most liquids are flat, but streams slope.
  KH and Fuchsburg `BACHC` reach about −806 at the high end and −1102 at
  the low end.
- **Head** `28B`: the world bbox, then `u32 0x105` in all 141 (**confirmed**).
  The polygon's 27-byte tail always has color `ffffff` (**confirmed**).
- **Reference** (`lstr8`): the name of an `EFFECT` in `Data/shader.vsf`:
  `Liquid0..8`, `River0`, `River2`, `River4` (**confirmed**: every name found
  there; no mod ships its own `shader.vsf` or liquid textures).
- **12 bytes** after the polygon hold two floats and a u32. In all 109 base
  game liquids the last word agrees with the polygon flag. The 95 closed
  outlines have polygon flag 1 and last word 0. The 14 open lines have
  polygon flag 0 and last word 1. Two points suffice for an open line.
  The closed records preserve these bytes for round trips.
- For **every open line** in the base game, the sum of the two floats gives
  the padding on each of the four XY sides of the actor's bounding box
  relative to the centreline extrema, within 0.001 map units. OpenEmery
  uses that sum for the distance from the centreline to either outer bank.
  This reproduces the extent implied by the bounds. The contributions of
  the individual terms and the original joins and end caps remain unverified.
  OpenEmery averages neighbouring segment normals at a bend and ends the
  surface at the first and last cross sections. Each section includes the
  authored point so the middle of the stream follows its slope.
- Fuchsburg and KH `Fluss` are closed, with values (550, 50, 0).
  Their `BACHC` is open (150, 50, 1). The base freeplay river is open
  (1050, 1, 1). Mission 14's `fluss1` is open (1157.584, 50, 1). The
  falling carriage and splash effects lie outside the polygon formed by
  closing its centreline, over the river surface at −142.905.
- **`6B`** at the end: `u8 1`, `u32` (100, 200, 180, 10, …), `u8 0|1` (**unknown**).

What the shader library says about liquids (read from `shader.vsf`, described in
our own words):

- Each `LiquidN`/`RiverN` effect falls back through a main shader and an `_Env`
  shader (**confirmed**). The main shader is alpha-blended (source alpha, one
  minus source alpha), does not write depth, and draws `Textures\liquidN.dds` in two
  stages, each scrolled over time (`texturescroll`, about 0.005 to 0.015 repeats
  per second; rivers flow faster in one direction, `Liquid5` scrolls at 0.13).
  A vertex program moves the vertices along their normal by a polynomial wave of
  the texture coordinate (`frq 0.2`, `amp 8`) (**likely**: read from parameter
  names). The `_Env` pass adds a `water*.tga` reflection and noise.
- The "extreme" variants (`Liquid4`, `River4`) use `liquid11.dds` plus an additive
  sky-box cube map reflection (**confirmed** in the file). There is no
  `liquid4.dds`; `Liquid2`'s first stage uses `liquid1.dds`.
- The liquid textures are 512² dark noise with alpha 204..255 (mean linear color
  from about 0.006, `liquid7`, near black, to 0.06 in blue for `liquid6`).
- So the original's water moves: scrolling textures and vertex waves (**likely**;
  not checked against the running game).

### Decals (`0x100000`)

Studied on KH `freeplay` (308 decals, 37 textures) and the base maps.

- The `24B` before the counts is six `f32`: an angle in radians (unbounded, e.g.
  `7.9`), `64`, `256`, then the decal's position `x, y, z` (**confirmed**: the
  position plus the stored vertices give exactly the world bbox before it, in
  every decal). The vertices are already rotated; the angle is only kept for
  the editor (**likely**). The meaning of `64` and `256` is **unknown** (likely the
  editor's size and texture size).
- Normals are `(0, 0, 1)`; a typical decal has 10 vertices and 24 indices
  (**confirmed** for KH).
- Decals lie a few units above what they mark (2.98 above the position in a KH
  sample, on a street model) and are not projected onto the ground at run time
  (**likely**: the geometry is stored ready to draw).
- `shader.vsf`'s decal shader blends by source alpha, alpha test 0.1, no depth
  writes, back faces culled, a depth offset of −1000, lit by the map's time
  gradient (**confirmed** in the file).

### Detail polygons (`0x8000`)

Studied on KH `freeplay` (474 polygons, 483,432 triangles) and base `freeplay`
(31).

- The triangles are in world space, already cut along the 64-unit terrain grid,
  and lie 1 unit above the terrain (**confirmed** on flat ground: `z = −781`
  over `−782`).
- Texture: a bare file name found in `Textures/Detailpoly/` of the game or the mod
  (**confirmed** for all KH names).
- The textures are detail maps, not pictures: mid grey on average (linear mean
  about 0.2, sRGB about 0.5), with alpha 0 in 24 of the 25 textures KH uses
  (**confirmed**; `Elberfeld06.dds` has alpha 1). The shader library's `DetailPoly` shader takes its blend function and
  its texture scale as parameters per polygon (`blendmode`, `texscale2`); it does
  not write depth and has a depth offset of −20 (**confirmed** in the file).
  With alpha-0 textures only a multiplying blend shows anything, so polygons in the
  usual mode multiply the terrain by twice the texture ("modulate 2x": mid grey
  changes nothing), faded by the vertex alpha (**likely**; drawn that way the KH
  roads, paths and beach look right, while blending them as colors paints the
  ground grey).
- `28B` head: zeros and `258` in KH (**unknown**).
- `20B` after the polygon: `f32` (150, or 8, 60 in a few), `f32 1.0`, `u8` flag
  (0 or 1; 1 on 122 of 474 KH polygons, mostly sidewalk stones and curbs; **unknown**, perhaps
  an open (line) polygon or its drawing order), three zero bytes, `u32` blend mode (below), `f32` texture scale (5.6, 6.8, 5.0, 4.0, 12.0, …)
  (**likely**: the scale gives tiles of a plausible size).
- **Blend mode**: only 0, 1 and 2 occur. The original's editor has three modes, *blend*,
  *modulate* and *detail* ([editor manual](../legacy/editor-manual.md)). Counts over the maps of the
  base game and all test mods, copies of maps included:
  - `0` (101 polygons): *blend*, the texture as a picture over the ground by its alpha. Mostly
    `blend_*` textures, nearly all DXT3 with an alpha channel (`blend_512_asphalt10`,
    `blend_256_waste01`, `blend_256_crash01`); base `m03`, `m04`, `m10`, `m11` have some (**likely**).
  - `1` (8,274): *detail*, all of KH `freeplay` (**likely**).
  - `2` (20): *modulate*, by elimination (**likely**); base `freeplay` and `campaign` have one each.
    In `freeplay` it is asphalt on the planted strip at (12093, 12379), which it makes much darker;
    not yet compared with the original.
- Texture coordinates: world `xy / 2048` for 85% of the vertices (**confirmed** for
  KH); the texture repeats `scale` times over that.

---

## `.eft` Terrain Floor Texture Format (`30/30` files)

Every surveyed `.eft` file matches exact byte length `1040 + w * h * 131072` (`30/30` **confirmed**).

| Offset | Size | Type | Meaning | Confidence |
|---|---|---|---|---|
| `0x000` | 4 | `u32` | Reserved / unknown, always `0` (`30/30`) | **confirmed** |
| `0x004` | 4 | `u32` | Format version `0x101` (`257`) (`30/30`) | **confirmed** |
| `0x008` | 4 | `u32` | Tile grid width `w` (`1..16` across surveyed files) | **confirmed** |
| `0x00c` | 4 | `u32` | Tile grid height `h` (`1..16` across surveyed files) | **confirmed** |
| `0x010` | 1024 | `i32[256]` | 16×16 chunk-to-tile index table (`0..w*h-1`; `[-3..3]` observed in KH `greenscreen.eft`) | **confirmed** |
| `0x410` | `w*h*131072` | `u8[...]` | `w * h` raw DXT1 texture tiles, each `512×512` (`128×128` 8-byte DXT1 blocks = `131,072` bytes, no DDS header) | **confirmed** |

### Chunk table and tile orientation

The terrain is cut into 16 × 16 chunks of 32 × 32 heightmap cells (2,048 × 2,048
units each). Table entry `i = row * 16 + column` names the tile drawn on chunk
`(column, row)`, where row 0 is the chunk at **+Y** and column 0 the chunk at **−X**:
the same order as the heightmap samples. One tile covers one chunk exactly; tile pixel
row 0 lies along the chunk's +Y edge and pixel columns run towards +X. **Confirmed**
visually: a top-down render of base `m05` matches the map's minimap `Maps/m05.dds`
(same layout, not mirrored or rotated), roads and crossings continue across chunk
borders, and buildings stand on their footprints in `m05` and KH `freeplay`. Chunks
outside the playable area share tiles (the table repeats indices). Tiles have no mip
levels; the viewer decodes them and lets the GPU build mipmaps. A sharper floor does not
belong in an `.eft` (fixed at 512 pixels): a native floor folder beside it replaces it, see
[native-map.md](native-map.md) "Floor".

#### Borders between tiles

Not part of the format: how OpenEmery avoids a line at chunk borders. A sampler that repeats
bleeds the opposite side of a tile into the border; a clamped one still stops filtering half a
texel short of the neighbour. `render::build_floor_tiles` (`oe/render/floor_tiles.hpp`) makes
BC1 tiles with a 4-texel ring (one block) of the neighbouring chunks' texels and a mip chain.
Level 0 copies the source blocks without loss; the map's outer edge repeats the tile's own edge.
The levels below are the engine's own data, made at load time, and are encoded at the encoder's
normal quality (one refinement step), not the high one.

`Maps/<map>.dds` beside each map is its 256 × 256 minimap (**likely**: it shows the
playable area of the map from above, +Y up). What part of the map it
shows is in [ui-xml.md](ui-xml.md) "Minimap area". The 16-byte `minimap` record
of the map is not that rectangle: base `freeplay` holds the floats 369, 120, 369, 121
(**unknown**).

---

## E4M+ expanded maps (4 × area)

E4M+ (EM4Resource's third-party launcher, v3.7) makes the original game load maps twice as long on
each side. It builds patched local copies of the game's program files and patches memory; only the
data layout matters to us. Facts below come from the launcher's shipped template files and the text it
shows. Nothing was decompiled or run. **No converted map with content has been checked.**

| What | Original | E4M+ | Confidence |
|---|---|---|---|
| Heightmap | 513 × 513 | 1025 × 1025, same 64-unit spacing, ±32,768 units | **confirmed** (template `default.e4m`, `empty.v3d`) |
| Area grid ("SceneGrid") | 256 × 256 | 512 × 512 | **likely** (converter text; the template has no grid) |
| `.eft` tiles | up to 16 × 16 | 32 × 32 (16,384² floor) | **confirmed** (template `default.eft`) |
| `.eft` chunk table | 256 entries | still 256 entries, although there are 1,024 chunks and tiles | **confirmed** (file size) |
| Tile order | by the table | row-major, first row at +Y, table not used | **unknown** (the template's tiles are all equal) |

- The converter says it keeps objects and other metadata byte for byte, with the old map centred in
  the new one. No new `.e4m` version is known: the size is the only mark of an expanded map.
- E4M+ also raises the game's object limit to 32,767 and offers a launch option that reverses the
  side of the road ("EU Roads"). Neither is stored in the map files read here.

**OpenEmery** reads and writes both sizes (`codec/legacy/e4m.cpp`): a 1025 x 1025 terrain has a
512 x 512 area grid, and a floor of 32 x 32 tiles is laid on 32 x 32 chunks row by row. Its 256 table
entries are ignored on reading and written as 0..255. **The tile order is assumed**, so check it with
a converted map that has a real floor.

---

## `Maps/empty.lit` Format (`VLIT`, `1/1` file, `19,529` bytes)

Binary Vision Engine lightmap atlas metadata accompanying `empty.v3d`. All offsets consumed to EOF (`19,529/19,529` bytes).

| Offset | Size | Type | Meaning | Confidence |
|---|---|---|---|---|
| `0x0000` | 4 | `char[4]` | Magic `"VLIT"` | **confirmed** |
| `0x0004` | 8 | `u32, u32` | Version `3`, sub-version `2` | **likely** |
| `0x000c` | 1 | `u8` | `0x00` | **unknown** |
| `0x000d` | 20 | `char[20]` | Fixed tag `"ELOM"` (`"MOLE"` backwards) + 16 zero bytes | **confirmed** |
| `0x0021` | 8 | `u32, u32` | `data_offset` (`0x31 = 49`) and `data_size` (`0x4c18 = 19,480`; `49 + 19,480 = 19,529 = EOF`) | **confirmed** |
| `0x0029` | 8 | `char[8]` | Sub-chunk tag `"IL"` + 6 zero bytes | **confirmed** |
| `0x0031` | 24 | `u32[6]` | `(n_pages=1, page_w=1024, page_h=1024, n_recs=256, unk=0, unk=0)` | **likely** |
| `0x0049` | `256 * 72` | Record[256] | One 72-byte entry per `HF` patch: `(u32 id 1..256, u32 flags=1, u32 px_x, u32 px_y, u32 px_w=33, u32 px_h=33, u32 n_uv=4, 8×f32 uv_quad, u32 4, 8B zeros)` | **likely** |
| `0x4849` | `1 * 1024` | `char[1024]` | NUL-padded page texture filename (`"litpage1ofempty.dds"`) | **confirmed** |

---

## `Maps/empty.v3d` Format (`[VNUM=1.72]`, `1/1` file, `574` lines)

ASCII Vision Engine world geometry template (`71,141` bytes) representing a flat 16×16 grid of terrain heightfields matching `.e4m`'s `512×512` cell coordinates (`-1638400..+1638400` in `D` vertices = `±16384.0` when scaled by `/100` as in [`.v3o`](v3o.md)).

- **Header tags (`[KEY=VALUE]`)**: `[VNUM=1.72]`, `[NUMSURFACES=1]`, `[NUMVERTICES=289]`, `[NUMHEIGHTFIELDS=256]`, `[NUMHEIGHTMAPS=1]`, `[NUMVERTEXREFS=1024]`, plus 18 zero-count section declarations (`TEXTUREPLANES`, `POLYGONS`, `PATCHES`, `LIGHTS`, `EVENTAREAS*`, `VISAREAS*`, `ENTITIES`, `TRILISTS`, `PATHNODES`, `PATHS`, `SHADOWMODELS`, `WALLMARKS`).
- **Body records**:
  - `GLOBALS, <16 ints>`: global scene/render defaults (all `0` in `empty.v3d`).
  - `FXLIB, shader.vsf`: Vision shader library reference.
  - `SRF, grass, ..., Textures\grass.jpg, ..., Terrain, 0`: surface/material definition (`1` record).
  - `HMAP, Textures\floor_nos3tc.tex, 0, 0, 1, 0, 0, 0`: heightmap texture descriptor (`1` record).
  - `D, x, y, z, u, v, ...`: `289` (`17×17`) terrain corner vertices in `1/100` fixed-point coordinates (`-1638400` to `+1638400`, step `204800`).
  - `HF, idx, v0, v1, v2, v3, ...`: `256` (`16×16`) heightfield patches tiling `(0,0)..(512,512)` in 32×32 heightmap blocks, referencing `33×33` lightmap sub-regions matching `empty.lit`.

---

## External File References & Prefixes

Unlike [`.e4p`](e4p.md), `.e4m` files do **not** reference `.v3o` mesh paths directly; geometry is resolved indirectly through `.e4p` prototype paths.

| Asset Kind | Format & Field | Encoding | Exact Prefix / Form Observed |
|---|---|---|---|
| Floor texture (`.eft`) | `.e4m` `eft_path` | `lstr8` | `mod:Maps/<name>.eft` (`30/33`) or `base:/maps/default/default.eft` (Base `autosave`, Base `default`, KH `autosave`; `3/33`) |
| Prototypes (`.e4p`) | `.e4m` precache & placed objects | `lstr16` | Exclusively `mod:Prototypes/.../*.e4p` (`50,337` precache + `124,243` object refs; `0` `base:` refs) |
| Decals (`.dds`) | `.e4m` `0x100000` Decals | `lstr16` | `mod:/Textures/Decals/.../*.dds` (note leading `/` after `mod:`) |
| Detail polys (`.dds`) | `.e4m` `0x8000` DetailPolygons | `lstr8` | Bare filename, e.g. `detail_512_grass10.dds`, `dp_asphalt_2.dds` |
| Time gradients (`.tga`) | `.e4m` env block | `lstr8` | Relative path `Textures/Timegradients/timegradient_satur.tga` |
| Sounds (`.wav`) | `.e4m` `0x20000` Sounds | `lstr16` | Bare filename, e.g. `Wind01.wav`, `atmo_town_small_loop.wav` |
| Fire materials/particles | `.e4m` `0x80` FireObjects | `lstr8` | Bare identifiers (`"kazonka8"`, `"burningobject03a"`) |
| Template assets | `empty.lit` / `empty.v3d` | ASCII / fixed char | `litpage1ofempty.dds`; `shader.vsf`, `Textures\grass.jpg`, `Textures\floor_nos3tc.tex` (Windows `\`) |

---

### Streets, paths and the area grid

Studied for the simulation (M5) with `tools/e4m_survey.py` (which parses these
records) on base `freeplay` and `m05`, BFERF `freeplay` and KH `freeplay`, and
checked in `oe-viewer --sim --roads`, which draws the street centre lines and,
at the stored width on each side, the street edges.

**Streets (`0x1000`).** What vehicles drive on. Counts: base `freeplay` 28 streets /
242 points, `m05` 17, KH 108 / 1,085, BFERF 102 / 1,331.

| Field | Meaning | Confidence |
|---|---|---|
| `32B` head | bbox (all zeros in every file) + `u32 0x101`, `u32 0x102` | **confirmed** (all files) |
| points | centre line, world units; `z` is the street surface (bridges and ramps are higher than the ground) | **confirmed** (lines lie on the roads in the viewer) |
| `28B` | `u8 0` + 3-byte tint (`a0 a0 a0` or `ff ff ff`) + `6f` bbox (min, max) of the points | **likely** |
| widths | one `f32` per point: value `i` is the width of the segment from point `i` to `i+1`; the last value is unused (`0` in base; some KH streets store a non-zero last value) | **confirmed** (count); meaning **likely** |

- Values: base median 132 (0.16 to 251), KH median 101 (up to 498), BFERF up to 607.
  A car is about 100–110 wide and 200–315 long in these maps.
- What the value measures is **unknown**; two readings were seen. From a distance,
  lines drawn at that distance on each side of the centre line fall near the kerbs
  of two-lane roads in base `m05`. A close top-down view of `m05` puts them at the
  middle of each lane instead, with the kerb at about twice the value, and parked
  cars along KH streets stand just outside twice the value. The engine takes twice
  the value as the half width (the value is the lane offset), in one place:
  `sim::street_half_width()`. To be confirmed in the original editor.
- Streets do not store their connections. Their ends lie on or beside another
  street (a T junction): in KH 4 ends lie within 10 units of another street's point,
  24 within 50, 107 within that street's width, 80 match nothing (dead ends and
  gates). Streets also cross each other (base `freeplay` 39 crossings between
  segments, `m05` 13, KH 147, BFERF 132), some at a shared point, some mid-segment.
  Bridges cross other streets at a different height.
- Names: KH uses names like `HauptstrasseA`, `Kreuzung ...` (crossroads),
  `Spurwechseln ...` (lane change), gate names (`W1Tor5`), and `Fluss` (river): a
  street whose points are all on water, so boats have streets too (**likely**).

**Paths (`0x100`).** Routes that civilians and traffic follow.

| Field | Meaning | Confidence |
|---|---|---|
| `32B` head | bbox (zeros) + `u32 0x105`, `u32 0x102` | **confirmed** |
| `pm` | `0`/`2` in the files; `2` closes the path (one more segment, last point to first), so `pm` is most likely the legacy `PathType`: 0 forward, 1 backward, 2 loop, 3 ping-pong | **likely** |
| offsets | `max(0, cnt-1)` floats, one for each consecutive pair of points. Likely lateral distance to the right of the line, in world units. Read into `MapEntity::widths` | **confirmed** count, **likely** meaning |
| speed | one `f32` even on loops, before the closing offset. Stored in `extra.speed` | **confirmed** |
| closing offset | one more `f32` for the last-to-first segment of a nonempty loop only | **likely** |
| flag | final `u8`, stored in `extra.flag` | **unknown** |

The editor manual says cars keep right on paths and distinguishes these from
the streets used by the route finder. The offsets are independent. In KH Next
Gen free play, a stretch of CivilCar4 stores about 193 where the matching street
stores 410. Another stretch stays at 295 across changing street widths. Base
traffic_car04 keeps 134 throughout. Paths drawn directly on a lane can have
nearly zero offsets. This explains why borrowing the street width could put
traffic over the kerb or make it swerve at a junction.

Survey of 1,357 paths (base, KH Next Gen and BFERF maps, including multiplayer
copies) with `tools/e4m_survey.py`: the likely speed matches the spawn speed
within 0.001 for 252 of 292 matching path/spawner name pairs. The 53 loops
include KH patrols with 5 in this slot followed by values around 166–410.
The largest observed offset was about 559. Exact corner interpolation and
the meaning of the final byte remain **unknown**.

Placed vehicles and persons name the path they follow (`MapObject::path`). Base
`freeplay` traffic and pedestrians use this; all 649 vehicles and 1,023 persons of KH
`freeplay` have an empty path.

**SpawnPoints (`0x4000`).** Typed in `model::MapEntity` (`reference`, `points[0]`,
`spawn`, `spawns`); the rest stays in `extra`. Every base and mod map round-trips byte
for byte. After the actor header:

| Field | Values seen | Meaning | Confidence |
|---|---|---|---|
| `24B` | zeros in every file | perhaps an empty bounding box | **unknown** |
| `u32` | `0x103` | record version | **likely** |
| `u32 kind` | 1, 0 | 1 spawns vehicles, 0 persons (matches the prototypes listed) | **confirmed** |
| `f32 interval` | 14–40 for traffic, 400 street sweeper, 10,000 balloon | seconds between spawns | **likely** |
| `f32 limit` | 5 in most | most objects of this point alive at once | **unknown** |
| `u8` | 1 in every file | | **unknown** |
| `u8 active` | 1; 0 on 16 base `freeplay` points (the script-driven `firecheck…` ones and `traffic_car06`) | spawns from the start; 0 waits for a script | **likely** |
| `lstr16 path` | `traffic_car02` | the path spawned objects follow; usually the name, but differs in some maps. All 22 KH and 31 BFERF points find their path; 14 base `freeplay` points name none that exists (script-driven) | **confirmed** |
| `lstr16` | empty | | **unknown** |
| `3f` | | the position, at the path's start (its end for a backward path, mode 1) | **confirmed** |
| `f32` | 100 in every file | perhaps a radius | **unknown** |
| choices | | prototypes with weights | **confirmed** |
| `f32 speed` | 6 cars, 8.5–14 motorway, 1.7–2 persons | speed of what spawns; unit unknown | **likely** |
| `u32` | 0 | | **unknown** |

**WaitingPoints (`0x10000`, 77 bytes).** bbox `6f`, `u32 0x104`, a direction `3f`, the
centre `3f`, a radius `f32`, then bytes and floats (0.4/0.7/1.0, 5.0, 3.0).
KH names them `LandingPoint` (helicopters). The base game has
`traffic_person` waiting points (**likely**: places where traffic or pedestrians wait).
The byte at offset 57 of the 77 bytes is the type (**likely**, base and KH maps): 0 civil wait,
6 landing stage of the boat trailer (`tfmb1`, `LandingStage1`), 7 of the rescue boat (`fmb1`,
`LandingPoint1`). The typed view reads offset 56 as the initial enabled byte
for types 6 and 7.

**Two radii.** On types 6 and 7 the model reads the little-endian floats at offsets
52 and 73 as vehicle radius and click radius respectively. These roles are inferred
from the two ranges used by the stage queries. They differ on all 26 type 6 and 7
records across 25 base maps and all six on FUBMP freeplay. The last can be larger
or smaller. At Fuchsburg LandingPoint1 the pair is 355.891 and 373.039. Both ranges
include height. The [boat ramp](../boat-launch.md) offsets use the first radius.

Bridge installation sites are the volume records above. They name no deck model: the original
executable holds `mod:Prototypes/Vehicles/TEC/fgrb_ponton_super.e4p` as a fixed string
(**likely** the only source), which OpenEmery keeps in its compat rules (`bridge_segment`,
[sim.md](../sim.md#compatibility-rules)), not in the codec. Entities named `bridge_install*` are
also treated as sites, for maps without a volume.

**Area grid (section 18, `256×256` bytes).** One byte per block of the map:
the terrain extent divided into 256 × 256 (in base maps 128 × 128 world units).

| Value | Meaning | Confidence |
|---|---|---|
| 255 | outside the playable area | **likely** (m05: 42,054 blocks, the map's edge) |
| 254 | land | **likely** |
| 253 | water | **likely** (KH: the river) |

Row 0 lies at **−Y** (the heightmap's row 0 is at +Y): with this order 11 KH vehicles
and persons stand on water (boats, wrecks, people on bridges), with the other order
102 (**likely**). Rivers and lakes are also drawn as virtual objects with the terrain
type `Deep Water` (KH: 12,000 cells of 64 units), which the grid does not show.

### Possible water current settings

Section 20 starts with **five little-endian floats** following the counted post-grid extras.
In [the survey reader](../../tools/e4m_survey.py), inspect the 20 bytes immediately before
the version-dependent region header. Across 25 base maps and both installed Fuchsburg maps
the first three values form a horizontal unit vector to rounding precision. The last two
are 1 and 1 on 23 base maps. The [editor manual](../legacy/editor-manual.md) describes
minimum and maximum water current settings. This interpretation is **likely**. Confirm by
editing the current alone in a copy and comparing the resulting fields.

| Map | Direction XYZ | Factors |
|---|---|---|
| m08 | 0.98676, −0.16218, 0 | 0.2, 1 |
| m14 | −0.85050, −0.52597, 0 | 0.6, 1.4 |
| FUBMP freeplay and multiplayer | 1, 0, 0 | 0.4, 1 |

The codec reads and writes these as `MapEnvironment::current_direction`,
`current_min` and `current_max`. A native file imported before these fields
were decoded can still export the opaque `freeplay_bounds` block if it has no
direction. See [boat navigation](../boat-navigation.md) for movement checks.

## Implementation

`src/codec/legacy/e4m.cpp` reads `.e4m` into `oe::model::Map` and `.eft` into
`oe::model::TerrainTexture`, and writes both back. The `.e4m` layout is written
once, as templates over a reading and a writing archive, so the two cannot
disagree.

### Reply groups (section 13)

**Confirmed** on 20 campaign maps. The groups after the cameras hold reply
keys for questioning people. The trailing preset names the default group.
Across 44 groups, two are empty. All 330 nonempty explicit assignments
matched a group on the same map. Another 150 explicitly selected no replies.
For person modes 1, 2 and 5, the byte retained as `b_no_hall` selects
inheritance when set. Zero selects the following group name (historical
property `waiting_point`), including the empty string. The codec exposes
this as an optional name. See [eligibility](../legacy/compatibility-checks.md#questioning-people).

### Named cameras (section 13)

The 24 bytes of the start camera and of each named camera (`Camera::GetTransition`,
`StartTransition("name", ...)`, `SetCameraToLocation`; base missions name them `cs1`, `cutscene1`,
`CS2`, `hotel_1`, ...) are `3f` eye position, then yaw, pitch and roll in **degrees** (**confirmed**
for the layout, 18 base maps: pitch is 40 to 88, roll 0). The pitch is the angle down from the
horizon (**confirmed**: nearly all are 40 to 60 with the eye 400 to 3500 high). The yaw runs
counter-clockwise from the +X axis, so the view direction is `(cos yaw cos pitch, sin yaw cos pitch,
-sin pitch)` (**likely**: of eight possible conventions this one puts the most named objects
within 600 units of where the base maps' cameras look; the next best has half as many). The reader
keeps them in `Map::extra`; `codec::legacy::map_cameras` decodes them.

### Mission conditions in the trailer

**Confirmed** on EMERGENCY3_MOD mission 36 (version `0x124`), which has
one record. Four bytes precede a `u32` count. Eight bytes follow the list.
The usual 16-byte trailer corresponds to an empty list. Each observed
record contains, in order, `u32 0x104`, an `lstr8` name, a `u32` (4),
an `lstr16` label, 12 bytes, an `lstr8` message key and a byte (0).
The two strings after the name refer to burning buildings and a fire limit.
The condition interpretation is **likely**. The meaning of the numeric
parameters and other record versions is **unknown**. OpenEmery preserves
these records for round trips. It does not evaluate them as mission rules.
`tools/e4m_survey.py` reads the minimap label and these records so that
`script_survey.py mapcmds` can inspect assignments on these maps. The command
renamer leaves both fields untouched, even if a string matches a command name.

### Entry points (section 9)

Where called units arrive and leave. `n_ep` records of 44 bytes
(`codec::legacy::map_entry_points` reads them into `model::MapEntryPoint`):

| Offset | Type | Field | Status |
|---|---|---|---|
| 0 | `u32` | `258` (`0x0102`) in base, BFERF, KH, LA Mod | **confirmed** |
| 4 | `u32` | role: `0` = entry, `1` = exit | **confirmed** (base, BFERF, KH, LA Mod) |
| 8 | `u32` | medium: `0` = land, `1` = water, `2` = air | **confirmed** (base, BFERF, KH, LA Mod) |
| 12 | `3f` | position (world units) | **confirmed** |
| 24 | `3f` | direction, unit length along x or y | **confirmed** |
| 36 | `f32` | distance: > 0 an entry (how far a unit drives in), 0 an exit | **likely** |
| 40 | `u32` | `VehicleType` (e.g. `8` = TLF, `24` = RTW) or `500` = any/default | **confirmed** (base, BFERF, KH, LA Mod) |

Base `freeplay` holds 27 records: land entries per `VehicleType` (`1..24`, `200`, `300`) at
`(−11454..−10676, −1225..−1272)` with distance 1,400, an air entry at the west edge
`(−16140, −2640)` (`u2 = 2`, `u10 = 500`, distance 6,700), and a water entry at the south river
`(−1061, −15417)` (`u2 = 1`, `u10 = 500`, distance 1,400). LA Mod `freeplay` holds 32 records:
land entries per `VehicleType` at the map edges and fire/police stations, a water entry in the
northwest ocean (`u2 = 1`, `u10 = 500`, `z = −1252.6`), and an air entry (`u2 = 2`, `u10 = 500`).
BFERF `freeplay` holds 11 at the map's edges, with `u10 = 500` and garbage distances on exits
(`u1 = 1`: `1.8e-40`, `5.2e-31`, `1.9e31`, which the reader drops when not finite or `>= 1e7`).
KH's map has the same records moved. OpenEmery filters out exits (`u1 == 1`), matches the unit's
medium (`Boat`/`Ship` → `1`, `Airplane`/`HeliLanding` → `2`, else `0`) and `VehicleType`
(falling back to `500`/`0`, and never spawning land vehicles at water `u2 == 1` entries), and
uses land exits (`u1 == 1`, `u2 == 0`) for the base return point. Ships and aircraft
use exits of their own medium, falling back to the corresponding entry when absent.

- **Lossless.** Values whose meaning is unknown go into the records' `extra`
  nodes, under the field names of this document (`aver`, `gover`, `u_placed`,
  `m1`, `l1`, `pmode`, …). Raw blocks are lowercase hex strings (`person_a` =
  the person's 120 bytes, `b28`, `tail`, …); counted lists of fixed-size items
  (`l1`, `lights`, `entry_points`, `pairs_0`) are hex of the items. Fire particles,
  camera bookmarks and post-grid entries are child nodes.
- **Typed:** terrain (heights in world units, rows from −Y; see above), floor
  texture path, the two boundary polygons, precache list, placed objects (kind, id,
  name, category, prototype, bounds, position, rotation, children, animation,
  commands, vehicle/person path), the other entities (bounds, polygon, points,
  street widths, path offsets and mode, spawn lists, a reference string per kind), decal and detail polygon geometry as
  `Mesh` (detail colors in `Mesh::vertex_colors`), reply groups, freeplay regions,
  time gradient, preset, the 256×256 grid.
- **Strict.** Unknown versions, types, person modes and post-grid flags fail; so do
  trailing bytes.
- `.eft` tiles become 512×512 BC1 `Texture`s; the chunk table is kept as stored.
- Single-byte strings are read as Windows-1252.

`oe-tool corpus`:

| Corpus | `.e4m` read | Byte-exact round trip | `.eft` read | Byte-exact round trip |
|---|---|---|---|---|
| Base | 26/26 | 26/26 | 25/25 | 25/25 |
| BFERF | 4/4 | 4/4 | 3/3 | 3/3 |
| KH | 3/3 | 3/3 | 2/2 | 2/2 |

`tests/codec/test_e4m_game_data.cpp` also checks the base-game object and entity
totals against `tools/e4m_survey.py`, and the terrain orientation through m05.

## Open Questions

1. **`default/default.e4m` (`v2 = 0x105`) trailing 52 bytes**: Exact field meaning of the final 52 bytes (including `u32 12` and `u32 1`) cannot be confirmed from a single file.
2. **Actor type `0x40000`** is `ACTOR_BRIDGEINSTALLPOINT` (**confirmed** by the actor type value and one placement on each of m08, m13 and m14). Its 118-byte payload contains 24 zero bytes, three **likely** half extents (length varies, 82 and 100 are constant), the centre at byte 36, a rotation matrix at 48 and world bounds at 84, followed by two floats and two bytes of **unknown** meaning. The centre ± the first matrix column times the half length gives the two banks (**likely**, fits the bounds on all three maps). The model keeps the `Volume` kind for compatibility and exposes these endpoints in `points`, the second half extent (half the deck's width) in `widths` and the box in `bounds`. Editor builds that knew only a first box at byte 0 wrote it there, so it is read when the box at 84 is all zeros.
3. **Reserved slots `0x200` and `0x400`**: Always count `0` across all 32 modern maps; their element record layout cannot be inferred from existing files.
4. **Opaque byte blocks inside placed objects & tail**: Several fixed-size regions in `0x8` Vehicle (`10B, 8B`), `0x10` Person (`120B` + `pmode` blocks), `0x10000` WaitingPoints (`77B`), section 18 (`125B` env/incident parameters and `256×256` cell byte meanings), section 19 (`m03`/`m04` post-grid entries), and the bytes surrounding the mission condition list parse deterministically by length/branch, but individual field semantics inside those blocks remain to be mapped.
5. ~~Rotation matrix convention~~: resolved, rows (see "Object placement").
6. ~~Floor texture chunk order~~: resolved, same row order as the heightmap, +Y first (see "Chunk table and tile orientation").
7. **`.lit` / `.v3d` variants**: Only one `.lit` (`empty.lit`) and one `.v3d` (`empty.v3d`) exist across all three corpora (`NUMEVENTAREAS=0`, `NUMENTITIES=0`, etc.), so non-empty `.lit` multi-page or `.v3d` sub-record syntax is unverified.
