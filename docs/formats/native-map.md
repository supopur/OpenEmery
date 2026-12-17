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
| `cells.png` | the legacy 256 × 256 area grid, 8-bit grey; only if the map has one |
| `minimap.png` | the map picture, the in-game map: PNG of 256 × 256; only if the map has one. The game's `Maps/<map>.dds` (DXT1, no mipmaps) is made from it by the bake |
| `chunks/x###_y###/chunk.toml` | the objects and decals in that chunk |
| `chunks/x###_y###/height.png` | the chunk's terrain heights, 16-bit grey |
| `floor/floor.toml` | the floor's tile grid: which tile each of 16 × 16 terrain chunks shows |
| `floor/tile_NNN.dds` | the tiles, BC1 as the legacy `.eft` holds them; no mipmaps |
| `network/streets.toml`, `network/paths.toml` | streets and paths |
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
A sample is `z = (value - 32512) / 16`; a height that this cannot hold exactly is an error.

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
  `bounds`, `scale`, `group`, `hidden`, `locked`, `children`, `animation`, `commands`, `path`.
- others: `name`, `reference`, `bounds`, `points`, `widths`, `path_mode`, `spawn_*`, `area`,
  `choice`, `mesh`, `waiting`.
- `extra`: what the legacy record has that has no name yet, kept as it is (long byte runs as hex).

Values that are the default are left out.

## Properties of the map (ours)

These keys of `map.toml` are not in the legacy map; a legacy map has none of them and a legacy
export drops them. All are optional and left out when they are the default.

- `[environment]`: `fog_intensity`, `fog_colour` (3 numbers), `storm_intensity`, `storm_speed`,
  `storm_flashes`, `snow`, `rain`, `lightning_flash`, `object_shadow`, `terrain_shadow` (0 to 1,
  1 is as dark as usual), `bloom`, `bloom_passes`, `bloom_bias`, `bloom_exponent`, `bloom_scale`,
  `bloom_offset`, `current_min`, `current_max`. The original keeps weather in a 125-byte block that
  is not decoded (e4m.md); these are ours.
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
