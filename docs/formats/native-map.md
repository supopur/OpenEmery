# Native map

OpenEmery's own map format: a folder of small text files that two people can edit and git can
merge. Ours, so every field below is **confirmed** (`src/codec/src/native/map.cpp`,
`codec/native/map.hpp`). Legacy [`.e4m`](e4m.md) maps are converted 1:1: what is read back gives the
same `.e4m` bytes (checked on every base game map).

## Folder

The map is `Maps/<name>/` in a mod; its path is that of `map.toml`.

| File | Content |
|---|---|
| `map.toml` | settings, terrain size, boundary, groups, regions (entry points) |
| `cells.png` | the area grid, 8-bit grey, 16 cells along each side of a terrain chunk (256 × 256 for the usual size); only if the map has one |
| `minimap.png` | the map picture, the in-game map: PNG at native resolution, including older padded 256 × 256 images; only if the map has one. The game's `Maps/<map>.dds` (DXT1, no mipmaps) is made from it by the bake |
| `chunks/x###_y###/chunk.toml` | the objects and decals in that chunk |
| `chunks/x###_y###/height.png` | the chunk's terrain heights, 16-bit grey |
| `floor/floor.toml` | the floor's tile grid: which tile each terrain chunk shows: 16 × 16 for the usual size, at most 128 × 128 |
| `floor/tile_NNN.dds` | the tiles, BC1, as many pixels as the map wants (the legacy `.eft` holds 512), with or without mip levels; see "Floor" below |
| `network/streets.toml`, `network/paths.toml` | streets and paths. Optional path `widths` give the right-hand vehicle offset per segment, including the closing leg of loops. |
| `paint.toml`, `chunks/<chunk>/paint_<id>.png` | ground painted with materials; see "Painted ground" below |
| `network/roads.toml` | the roads drawn in the editor; see "Roads" below |
| `areas/{triggers,virtual,liquids,ambient,detail,waiting,volumes,stopping}.toml` | areas by kind |
| `spawns.toml`, `fire_objects.toml` | spawn points, fire objects |
| `meshes/<id>.mesh` | the triangles of one detail polygon or other surface (binary) |

A file with nothing to hold is not written. Other files in the folder are not the map's: a save
never replaces or removes them.

## Chunks

A chunk is a square of **2048 game units**; chunk `(x, y)` covers `x·2048 ≤ X < (x+1)·2048`,
counted from the world's origin, not the map's corner. Folder names are `x001_y-02` and so on. An
object lies in the chunk of its position, a decal in that of its first point. Moving an object
within a chunk changes one `chunk.toml`; across chunks, two.

`height.png` holds only the samples whose position is in the chunk (row 0 = lowest Y).
A sample is `z = (value - height_zero) / height_scale`, both in `map.toml` (`[terrain]`). Heights from -2032 to
2063 units use 32512 and 16, as the original's maps do, and one that this cannot hold exactly is an error.
A taller map uses the finest of 8, 4, 2 or 1 steps a unit that holds it, with a zero of 32512 or 12288, and
its heights are rounded to those steps (at most 1 cm off). The limits are -12288 and 53247 units (-245 to 1065 m).
Sculpting, grading and heightmap import quantize edits to this range before recording undo.
Paint and road paving use existing detail polygons. Their extra integer `oe_follow_ground = 1`
tells the editor to drape the mesh again after a terrain edit. Other detail polygons keep
their own mesh, each vertex rising with the ground under it. There is no schema change.

## Floor

`floor/floor.toml` (`kind = "map.floor"`): `tiles_x`, `tiles_y`, `tiles` (the count of files),
`chunk_tiles` (16 rows of 16 numbers: the tile each terrain chunk shows, row 0 at +Y, column 0 at
−X, as [e4m.md](e4m.md) "Chunk table and tile orientation"). `tile_NNN.dds` is BC1 (DXT1) of any
square size, **with a full mip chain down to 1 × 1 when it comes from `oe-tool floor-import`**; a
tile without mip levels (a converted `.eft`) is decoded by the viewer so that the GPU builds them,
a tile with its own levels goes to the GPU as it is, still compressed (D-127).

Save and recovery recognize only canonical tile names from `tile_000.dds` through
`tile_4095.dds`. A custom file sharing the prefix stays outside the save set.

**A floor folder on its own** is the same two kinds of file without the `floor/` prefix:
`floor.toml` and `tile_NNN.dds` (`write_floor`, `read_floor`). A legacy map uses one without being
converted: if the folder `<eft path without .eft>.floor/` exists, **the loader uses it instead of
the `.eft`** (`mod:Maps/map.eft` → `mod:Maps/map.floor/floor.toml`), in the viewer, in the editor
(also when it converts the map) and in `oe-tool map-import`. The `.e4m` and the `.eft` stay as they
are; a mod ships the folder beside them, and a mod higher in the stack replaces it as it replaces
any file. A folder that is there but broken (a tile missing, a bad DDS) is a warning naming the file
and the `.eft` is used. The name is by the `.eft` path, not the map's, so two maps that share an
`.eft` share the folder.

`oe-tool floor-import [--mip-filter linear|srgb] [--no-mips] [--fast] [--threads n] --out <folder>
<picture>` makes such a folder from one big picture (PNG, JPEG, TGA, BMP): square, north up, its side
a multiple of 16 (4 to 4096 pixels a tile; 16384 gives 1024). It cuts 16 × 16 tiles, tile `k` =
picture block row `k / 16`, column `k % 16`, `chunk_tiles[k] = k`, so tile `k` lands where tile `k` of
a legacy floor of the same map does. Each tile is encoded to BC1 (stb_dxt, two refinement steps; `--fast`
one) with its own mip chain. **Mip levels are averaged in linear light** (colours to linear, mean of
2 × 2, back to sRGB), which is what the GPU does when it filters an sRGB texture, so a far view is
not darker; `--mip-filter srgb` averages the 8-bit values instead. Level 0 is always the picture's
own pixels. The tiles are encoded one per thread and written as soon as they are done; the one big
thing in memory is the decoded picture (about 1 GB for 16384² RGBA, about twice that while a JPEG is
being decoded). 16384² makes 256 files of 700 KB (about 180 MB).

## Text files

TOML, written canonically (`write_toml`): the same map gives the same bytes on every system.
Each file starts with `schema = 1` and `kind = "..."` (`map`, `map.chunk`, `map.floor`,
`map.path`, `map.spawn_point`, ...).

Objects are `[[object]]` blocks, everything else a block named by its kind (`[[decal]]`,
`[[path]]`, `[[trigger]]`, `[[spawn_point]]`, ...). Common keys:

- `id`: 13 characters of base32, the element's identity for life. The order of the map's lists is
  the order of the ids. Imported maps get 1, 2, 3, ... (the same on every import); new elements get
  time-ordered ids (milliseconds since 2026-01-01 in the high bits, random below), so that two
  people adding things do not collide.
- `map_id`: the number the game's records and scripts use.
- objects: `kind`, `name`, `category`, `prototype`, `position`, `rotation` (9 numbers, row by row),
  `bounds`, `scale`, `group`, `hidden`, `locked`, `children`, `animation`, `commands`, `path`,
  `parked` (initial vehicle parking flag, false by default),
  `object_flags` (unsigned 32-bit mask) and `linked_object` (name, e.g. a trapped driver).
  Earlier conversions stored the last two in `extra` as `flags` and `linked_object`.
  The reader promotes them when opening these maps. For earlier vehicle imports
  it also moves the last byte of a ten-byte `extra.vehicle_a` to `parked`.
  An explicit `parked` value takes priority.
- others: `name`, `reference`, `bounds`, `points`, `widths`, `path_mode`, `spawn_*`, `area`,
  `choice`, `mesh`, `waiting`. The `waiting` table has `direction`, `centre`,
  `radius`, `type`, optional `click_radius` (defaults to the vehicle radius for
  [boat stages](../boat-launch.md)) and optional `active` (default true).
- Liquids store their points in `area`. Empty or omitted `widths` gives a
  closed outline. A pair of widths gives an open river centreline, whose
  outer half-width is their sum. The native reader also recovers the pair
  from earlier imports with `extra.b12`. See [liquid records](e4m.md#liquids-0x20).
- `extra`: what the legacy record has that has no name yet, kept as it is (long byte runs as hex).

Values that are the default are left out.

## Properties of the map (ours)

These keys of `map.toml` are optional and left out when they are the default. Only the
water current below also has a decoded legacy representation.

- `[environment]`: `fog_intensity`, `fog_colour` (3 numbers), `storm_intensity`, `storm_speed`,
  `storm_flashes`, `snow`, `rain`, `lightning_flash`, `object_shadow`, `terrain_shadow` (0 to 1,
  1 is as dark as usual), `bloom`, `bloom_passes`, `bloom_bias`, `bloom_exponent`, `bloom_scale`,
  `bloom_offset`, `current_direction` (3 numbers), `current_min`, `current_max`. The [water
  current](../boat-navigation.md) controls movement speed against and along the given
  direction. A zero direction disables it. The original keeps weather in a separate
  125-byte block.
- `[scoring]`: `budget` and `[[scoring.row]]` with `name` and `points`.
- `[[condition]]`: `positive` (true: win, false: lose), `counter`, `comparison` (`==`, `!=`, `<`,
  `<=`, `>`, `>=`), `value`, `objective`, `text`. Counters (ours, **likely** what the manual lists):
  `objects`, `persons`, `civilians`, `squads`, `drowning`, `gangsters`, `animals`, `vehicles`,
  `squad_vehicles`, `houses`, `houses_burning`, `houses_burnt`, `objects_burning`, `objects_burnt`,
  `vehicles_exploded`, and for each of `civilians`, `squads`, `gangsters`, `animals`, `persons`:
  `injured_`, `dead_`, `contaminated_`, `total_deaths_`, `total_injuries_` plus that name.
- `[[boundary]]` (outer, then inner), `[[region]]` and the entry points, exits and cameras (in `extra`,
  as the legacy records) are the legacy ones; the editor edits them.

Unknown keys of these tables are an error, so a typo is found and not dropped.

## Roads

`network/roads.toml` (`kind = "map.roads"`, `src/codec/src/native/roads.cpp`, D-173) holds what the mapper drew. Streets, traffic
paths, stop lines, parking areas and surfaces are made from it on loading (`roads::expand`) and are never saved. Positions and
handles are world units, widths and heights metres, speeds km/h. Defaults are left out; unknown keys are an error.

- `left_hand`: traffic keeps left, on the whole map.
- `[[node]]`: `id`, `position`, `lift` (above the ground), `corner` (radius, 0: automatic), `control` (`auto`, `none`,
  `right_hand`, `priority`, `all_way_stop`, `signals`), `walk_signals` (`auto`, `on`, `off`), and
  - `[[node.approach]]`: `segment`, `rule` (`auto`, `priority`, `yield`, `stop`), `crossing`, `green` (seconds), `phase`;
  - `[[node.link]]`: `from`, `from_lane`, `to`, `to_lane`: a way through the junction set by hand. Lanes are places in the segment's
    list, from 0. A lane with links goes only there; `to = 0`: nowhere;
  - `[node.gate]`: `on`, `interval`, `limit`, `people_interval`, and lists `car`, `bus`, `person` of `prototype` and `weight`.
- `[[segment]]`: `id`, `name`, nodes `a` and `b`, `lane_a` and `lane_b` (only where that end hangs on one
  lane of another road: how far the curve's end lies from the node; the `[[node.link]]` between the two lanes says on which), `handle_a` and `handle_b` (of a cubic curve, from its ends; it
  runs between the two directions, on a one-way road along the middle between the kerbs), `surface`
  (`asphalt`, `dark_asphalt`, `concrete`, `cobble`, `gravel`, `dirt`, `hidden`), `speed`, `overtaking`, and
  - `[[segment.lane]]`, from the left seen from `a`: `kind` (`car`, `bus`, `emergency`, `bike`, `parking`, `angled_parking`, `shoulder`,
    `median`, `verge`, `sidewalk`), `width`, `way` (`on`: from a to b, `back`), `turns` (`left straight right`), `line` (on its
    right: `none`, `dashed`, `solid`, `double_solid`, `solid_dashed`, `dashed_solid`);
  - `[[segment.sign]]`: `kind` (`speed`, `speed_end`, `no_overtaking`, `overtaking_end`, `no_entry`), `at` (0 at a, 1 at b), `way`,
    `value`.

A legacy export drops the roads.

## Mesh files

`OEMESH01`, then three `u32` (vertices, triangles, vertex colours), then per vertex 8 `f32`
(position, normal, uv), per triangle 4 `u32` (three vertex indices, material) and per colour one
`u32`; little-endian, no padding. The materials and the rest of the mesh are in the element's
`mesh` table.

## Reading and versions

- A value of the wrong type or out of range is an error that names the file; nothing is dropped
  silently.
- Keys this version does not know (hand edits, a later version's additions) are kept and written
  back where they were.
- A file of an older schema is upgraded on reading (`upgrade_schema`, one step per version). A newer
  schema is an error: the map is not opened.

## Saving

A save writes each changed file as `<file>.oenew`, then `.oesave`, the list of what to move and
remove, then does it and removes the list. A save cut short after the list is written is finished
the next time the map is read; one cut short before it leaves the old map.

The editor's journal and autosave hold the whole map as one block (`OEMAPSET`).

`oe-tool map-import --base <dir> [--mod <dir>]... --out <folder> <map.e4m>` converts a legacy map
and checks that it reads back and saves the same.

## Painted ground

`paint.toml` (`kind = "map.paint"`, D-199) lists the materials, the lowest first: `[[layer]]` with `id` (1 or more, its own) and `material`
(an `.oemat.toml`). At most 64. The weights of layer 3 in a chunk are `chunks/x###_y###/paint_003.png`: 8-bit grey, 64 × 64, a sample every
32 units, 255 for only this material. Column 0, row 0 is the chunk's lowest X and Y. The weights of a sample add up to at most 255; what is
missing shows the floor. Files of layers that are not listed, or of another size, are errors. A map that is not painted has none
of these files. Exporting to `.e4m` leaves paint out.
