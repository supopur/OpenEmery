# `.e4m` + `.eft` Import Checklist (`oe-editor` Phases 2 & 4)

Checklist of every data kind in legacy `.e4m` maps (`33/33` surveyed) and `.eft` floor textures (`30/30` surveyed), where it lands in the native TOML + binary layout ([editor-plan.md](editor-plan.md) §3.3), what `src/codec/src/legacy/e4m.cpp` (`read_e4m`, `read_eft`, `map_entry_points`) already parses into typed `oe::model::Map` / `TerrainTexture` fields vs. `extra` raw blocks, and which Base / BFERF / KH maps exercise each kind.

---

## 1. Master checklist: `.e4m` + `.eft` → native layout

**Reader status legend:**
- **Typed** — decoded into typed `oe::model::Map` / `TerrainTexture` fields (`map.hpp`).
- **Extra (lossless)** — preserved byte-for-byte in `PropertyNode extra` (scalar/hex/child nodes) so round-trips are exact, not yet promoted to typed native fields.
- **Partial** — primary fields are typed, remaining unknown/opaque bytes stay in `extra`.

| # | Legacy `.e4m` / `.eft` data kind | Current C++ reader status (`e4m.cpp` → `model::Map`) | Native layout target ([editor-plan.md](editor-plan.md) §3.3) | Notes / gaps for Phase 2 & 4 |
|---|---|---|---|---|
| 1 | **Header & version** (`EM3M`, `v1`, `v2`, `hdr_byte`, `v3` actor ID counter) | **Extra**: `m.extra` (`v1`, `v2`, `hdr_byte`, `v3`) | `map.toml` (`schema`, `kind = "map"`, `next_id`) | Only `v2` ∈ `{0x105, 0x122, 0x123, 0x124}` accepted; `0x105` (`default.e4m`) stops after `floor_texture` + `52B` `legacy_tail`. |
| 2 | **Terrain heightmap** (`513×513` `u16`, spacing 64, origin `(-16384,-16384)`, `z = (s - 32512)/16`) | **Typed**: `m.terrain` (`Heightfield`: `width`, `height`, `spacing`, `origin`, `heights` reordered `-Y`→`+Y`) | `chunks/xNNN_yNNN/height.png` (16-bit grayscale, `n×n` owned samples) + `map.toml` (`height_scale`, `height_offset`) | Needs 16-bit PNG support in `codec/image` (Phase 2). |
| 3 | **Floor texture** (`.eft`: `16×16` chunk index table + `512×512` BC1 tiles) | **Typed**: `m.floor_texture` + `read_eft` → `TerrainTexture` (`tiles_x`, `tiles_y`, `chunk_tiles[256]`, `tiles[]`) | `chunks/xNNN_yNNN/color.png` (512² per chunk, or `layers.toml` + `splat0/1.png` in Phase 9) | `autosave.e4m` (Base, KH) references `base:/maps/default/default.eft`; KH `greenscreen.eft` has negative `chunk_tiles` (`-3..3`). |
| 4 | **Boundary polygons** (`2 × poly`: map perimeter & playable/camera area) | **Typed + Extra**: `m.boundaries[0..1]` (`MapPolygon`: `points`, `bounds`, `extra` `version`/`flag`/`tint`) | `map.toml` (`[boundaries]`) | Phase 4 exposes editable boundary polygons. |
| 5 | **Prototype precache list** (`n_protos × lstr16`) | **Typed**: `m.precache` (`vector<string>`) | Derived at bake time (or `map.toml` / dropped in native) | All 50,337 entries are `mod:Prototypes/.../*.e4p`. |
| 6 | **Placed Objects / Houses / OpenHouses** (`0x2`, `0x4`, `0x2000`) | **Partial**: `m.objects[]` (`kind`, `id`, `name`, `category`, `prototype`, `bounds`, `position`, `rotation`, `children`, `animation`, `commands`, `object_flags`); unknown metadata (`aver`, `gover`, `gflag`, `u_placed`, `ua..uc`, `m1/l1/u1/l2`, `tail_meta`, `lights`, `b1/b2/tname`, `sub_ver`) in `o.extra` | `chunks/xNNN_yNNN/chunk.toml` (`[[instance]]`, owned by chunk at position) | Phase 1/2 places instances by chunk; Phase 4/8 resolves `l2` light IDs and `lights` state. |
| 7 | **Placed Vehicles** (`0x8`) | **Partial**: same as #6 + `o.path` (`str1`) and `o.linked_object` (`str2`). `vehicle_a` (10B), `vehicle_b` (6B), `vehicle_c` (8B) in `o.extra` | `chunks/xNNN_yNNN/chunk.toml` (`[[instance]]`, with vehicle overrides) | `linked_object` can name a trapped person (e.g. `ccarp_10`). |
| 8 | **Placed Persons** (`0x10`) | **Partial**: same as #6 + `o.path`; `person_a` (120B traits), `person_str2`, `pver`, `pmode`, `person_b`, `b_no_hall`, `waiting_point`, `person_c` in `o.extra` (`codec::legacy::person_traits` decodes `person_a` → `PersonTraits`) | `chunks/xNNN_yNNN/chunk.toml` (`[[instance]]`, with `[traits]` override) | `pmode` ∈ `{1..5}` layout confirmed; traits decoder exists, needs native TOML mapping in Phase 2/4. |
| 9 | **Liquids** (`0x20`) | **Partial**: `MapEntity` (`id`, `name`, `bounds`, `area` polygon, `reference` shader name); `u0`, `b12`, `b6` in `e.extra` | `areas/liquids.toml` | `b12` / `b6` semantics unknown; preserve in TOML until understood. |
| 10 | **Virtual Objects** (`0x40`) | **Partial**: `MapEntity` (`id`, `name`, `bounds`, `reference` terrain type, `area` polygon); `vover`, `height`, `tail` in `e.extra` | `areas/virtual.toml` | Heavily used by scripts (`CollectObstaclesOnVirtualObject`). |
| 11 | **Paths** (`0x100`) | **Partial**: `MapEntity` (`id`, `name`, `bounds`, `points`, `path_mode`); `b8`, `b28`, `tail` (segment speeds/flags) in `e.extra` | `network/paths.toml` | Segment float meanings in `tail` (`4*(seg+1)+1` bytes) still unknown; Phase 11 promotes to typed road/path network. |
| 12 | **Fire Objects** (`0x80`) | **Partial**: `MapEntity` (`id`, `name`, `reference` fire material); `b48` (bounds, `0x104`, pos, `inner_radius`, `outer_radius`), `b4`, `particles_a[]`, `particles_b[]` in `e.extra` | `fire_objects.toml` | `b48` layout is confirmed in `docs/formats/e4m.md` but not yet typed in `model::MapEntity`. |
| 13 | **Reserved sections** (`0x200`, `0x400`) | **Checked = 0**: `expect_u32(0)` | *(none — unused)* | Always `0` in all 32 modern maps. |
| 14 | **Triggers** (`0x800`) | **Partial**: `MapEntity` (`id`, `name`, `bounds`, `reference` target, `area` polygon); `ver`, `height`, `flags` in `e.extra` | `areas/triggers.toml` | Phase 4 makes trigger `height` and `flags` typed/editable. |
| 15 | **Streets** (`0x1000`) | **Partial**: `MapEntity` (`id`, `name`, `bounds`, `points`, `widths[]`); `b8`, `b28` in `e.extra` | `network/streets.toml` | Phase 11 converts to typed road graph; confirm width vs. lane-offset convention in original editor. |
| 16 | **Spawn Points** (`0x4000`) | **Partial**: `MapEntity` (`id`, `name`, `points[0]`, `reference` path, `spawns[]` proto+weight, `spawn` `kind`/`interval`/`limit`/`speed`/`active`); `b24`, `sver`, `flag_a`, `str2`, `radius`, `tail_u32` in `e.extra` | `spawns.toml` | Phase 4 makes spawn points editable. |
| 17 | **Start Time, Entry Points & Time Gradient** (section 9) | **Partial**: `m.start_time` (`HH:MM:SS` → seconds), `m.time_gradient` (`lstr8`); `time`, `entry_points` (44B×N, decoded on demand by `map_entry_points()`), `env_a` (23B) in `m.extra` | `map.toml` (`start_time`, `time_gradient`, `[[entry_point]]`) | Phase 4 promotes `entry_points` to typed `map.toml` blocks; `env_a` (23B) semantics still unknown. |
| 18 | **Detail Polygons** (`0x8000`) | **Partial**: `MapEntity` (`id`, `name`, `area` polygon, `mesh` with unindexed tris, `vertex_colors`, `materials[0].texture`); `b28`, `b20`, `b5` in `e.extra` | `areas/detail.toml` | `b20` holds texture scale (`f32` at tail) and flags; Phase 4/9 needs typed scale/blend fields. |
| 19 | **Waiting Points** (`0x10000`) | **Partial**: `MapEntity` (`id`, `name`, read-only `waiting` view: `direction`, `centre`, `radius`, `type`); raw `77B` `data` in `e.extra` | `areas/waiting.toml` | Currently `write_e4m` writes `e.extra["data"]`, ignoring edits to `e.waiting`; Phase 4 needs writable fields. |
| 20 | **Sound Emitters** (`0x20000`) | **Partial**: `MapEntity` (`id`, `name`, `bounds`, `area` polygon, `reference` WAV); `u0` in `e.extra` | `areas/ambient.toml` | `u0` meaning unknown; preserve in TOML. |
| 21 | **Camera Bookmarks, Squad Groups & Preset** (section 13) | **Partial**: `m.groups[]` (`name`, `members[]`), `m.preset`; `start_camera` (24B) and `camera[]` (`name`, 24B `data`) in `m.extra` | `map.toml` (`[camera]`, `[[camera_bookmark]]`, `[[squad_group]]`, `preset`) | Phase 4 promotes `start_camera` and `camera[]` to typed `map.toml` fields. |
| 22 | **Volumes** (`0x40000`) | **Extra**: `MapEntity` (`id`, `name`); `sub_ver` + `118B` `data` in `e.extra` | `areas/detail.toml` or `areas/volumes.toml` | Only 3 instances exist (Base `m08`, `m13`, `m14`); exact editor class unknown. |
| 23 | **Stopping Points** (`0x80000`) | **Partial**: `MapEntity` (`id`, `name`, `bounds`, `area` polygon, `reference` target); `sub_ver`, `b60` (`6f`+`9f` rot), `tail` (5B) in `e.extra` | `areas/stopping.toml` | Phase 4 promotes `b60` transform and `tail` flags. |
| 24 | **Minimap & Pair Lists** (section 16) | **Extra**: `m.extra` (`minimap` 16B, `pairs_0..pairs_3` 8B×N, `pairs_flag`) | `map.toml` (`[minimap]`) | `minimap` floats and `pairs_*` semantics unknown; preserve until mapped. |
| 25 | **Decals** (`0x100000`) | **Partial**: `MapEntity` (`id`, `name`, `bounds`, `mesh` indexed tris + `materials[0].texture` + `mesh.bounds`); `dver`, `placement` (24B: angle, 64, 256, pos) in `e.extra` | `chunks/xNNN_yNNN/chunk.toml` (`[[decal]]`) | `placement` pos + `mesh` vertices reconstruct world bounds. |
| 26 | **Environment Config & 256×256 Area Grid** (section 18) | **Partial**: `m.cell_grid` (`65,536B` `256×256` `u8`, 255=outside, 254=land, 253=water); `environment` (125B: incident weights + fog/light floats) in `m.extra` | `map.toml` (`[environment]`, `[weather]`) + `area_grid.bin` (or chunk mask) | `environment` 125B fields need mapping in Phase 4. |
| 27 | **Post-Grid Extras** (section 19) | **Extra**: `m.extra["post_grid"]` (`name`, `flag` 0/1, 8B or 76B `data`) | `map.toml` (`[[post_grid_extra]]`) | Only present in Base `m03` and `m04` (`1` entry each). |
| 28 | **Freeplay Bounds, Camera & Regions** (section 20) | **Partial**: `m.regions[]` (`name`, `position`, `id`); `freeplay_bounds` (20B), `freeplay_camera` (24B, `v2 >= 0x123`), `trailer` (16B) in `m.extra` | `map.toml` (`[freeplay]`, `[[region]]`) | Phase 4 promotes `freeplay_bounds` and `freeplay_camera`. |

---

## 2. Test maps exercising each data kind

Surveyed across all `33` `.e4m` maps (`26` Base, `4` BFERF, `3` KH) using `tools/e4m_survey.py`:

| Data kind | Base test maps | BFERF test maps | KH test maps |
|---|---|---|---|
| **Version `0x105` (minimal)** | `default/default.e4m` | — | — |
| **Version `0x122`** | `m01.e4m`, `m05.e4m`, `m20.e4m` (17 maps) | — | — |
| **Version `0x123` (regions)** | `freeplay.e4m` (10 reg), `multiplayer.e4m` (14 reg), `campaign.e4m` (12 reg), `m03`, `m09`, `m13` | — | — |
| **Version `0x124` (25B header)** | `tutorial.e4m`, `autosave.e4m` | `freeplay.e4m`, `m01.e4m`, `multiplayer.e4m`, `autosave.e4m` | `freeplay.e4m`, `multiplayer.e4m`, `autosave.e4m` |
| **Objects (`0x2`)** | `campaign.e4m`, `freeplay.e4m`, `m06.e4m` (4,915 total objs) | `m01.e4m` (7,380), `multiplayer.e4m` (7,012) | `freeplay.e4m` / `multiplayer.e4m` (7,290) |
| **Houses (`0x4`)** | `multiplayer.e4m` (167) | `freeplay.e4m` / `multiplayer.e4m` (217) | `freeplay.e4m` / `multiplayer.e4m` |
| **Vehicles (`0x8`)** | `freeplay.e4m`, `m05.e4m` | `m01.e4m` (935), `freeplay.e4m` (826) | `freeplay.e4m` (649) |
| **Persons (`0x10`)** | `m06.e4m`, `m17.e4m`, `m20.e4m` (traits/drowning) | `autosave.e4m` (696), `freeplay.e4m` (695) | `freeplay.e4m` / `multiplayer.e4m` (1,023) |
| **OpenHouses (`0x2000`)** | `m01.e4m`, `m15.e4m`, `freeplay.e4m` | `m01.e4m` (148), `freeplay.e4m` (106) | `freeplay.e4m` / `multiplayer.e4m` (188) |
| **Liquids (`0x20`)** | `m08.e4m` (28), `m14.e4m` (15), `m01.e4m` (12) | `freeplay.e4m` | `freeplay.e4m` (8, sloped `BACHC`) |
| **VirtualObjects (`0x40`)** | `freeplay.e4m`, `m11.e4m` | `freeplay.e4m` / `multiplayer.e4m` (446) | `freeplay.e4m` / `multiplayer.e4m` (369) |
| **FireObjects (`0x80`)** | `m20.e4m` (40), `m04.e4m` (7), `m18.e4m` (4), `m09.e4m` (3) | *(0)* | *(0)* |
| **Paths (`0x100`)** | `freeplay.e4m`, `m05.e4m` | `freeplay.e4m` (147) | `freeplay.e4m` (149) |
| **Triggers (`0x800`)** | `freeplay.e4m` (21), `m17.e4m` (11) | `freeplay.e4m` (24) | `freeplay.e4m` |
| **Streets (`0x1000`)** | `freeplay.e4m` (28), `m05.e4m` (17) | `freeplay.e4m` (102) | `freeplay.e4m` (108) |
| **SpawnPoints (`0x4000`)** | `campaign.e4m` (59), `freeplay.e4m` (45) | `freeplay.e4m` (31) | `freeplay.e4m` (22) |
| **DetailPolygons (`0x8000`)** | `freeplay.e4m` (31) | `freeplay.e4m` (68) | `freeplay.e4m` (474) |
| **WaitingPoints (`0x10000`)** | `campaign.e4m` (53), `m03.e4m` (48), `freeplay.e4m` (41) | `freeplay.e4m` | `freeplay.e4m` (6, `LandingPoint*`) |
| **Sounds (`0x20000`)** | `freeplay.e4m` (29), `campaign.e4m` (19) | `m01.e4m` (21), `freeplay.e4m` (17) | `freeplay.e4m` (13) |
| **Volumes (`0x40000`)** | `m08.e4m` (1), `m13.e4m` (1), `m14.e4m` (1) | *(0)* | *(0)* |
| **StoppingPoints (`0x80000`)** | `campaign.e4m` (7), `freeplay.e4m` (5), `m03.e4m` (4), `m05.e4m` (3) | *(0)* | *(0)* |
| **Decals (`0x100000`)** | `multiplayer.e4m` (949), `freeplay.e4m` (870), `campaign.e4m` (788) | `freeplay.e4m` (569) | `freeplay.e4m` (308) |
| **Post-grid extras** | `m03.e4m` (1), `m04.e4m` (1) | *(0)* | *(0)* |
| **`.eft` floor textures** | `freeplay.eft`, `m05.eft`, `default/default.eft` | `freeplay.eft`, `m01.eft`, `multiplayer.eft` | `map.eft`, `greenscreen.eft` |

**Recommended minimal test set covering 100% of `.e4m` / `.eft` features:**
1. `KH/freeplay.e4m` + `map.eft` (and `greenscreen.eft`) — `v2=0x124`, 9,305 objects, 474 detail polygons, 308 decals, 108 streets, 149 paths, sloped liquids, waiting points.
2. `Base/freeplay.e4m` + `freeplay.eft` — `v2=0x123`, `Regions`, `StoppingPoints`, `SpawnPoints` (active & inactive), `EntryPoints`, `Triggers`, `Sounds`.
3. `Base/m20.e4m` — `v2=0x122`, `FireObjects` (40), `Person` drowning traits.
4. `Base/m03.e4m` & `Base/m08.e4m` — `Post-grid extras` (`m03`), `Volume 0x40000` (`m08`), `Liquids` (28).
5. `Base/default/default.e4m` + `default.eft` — `v2=0x105` minimal template.
6. `BFERF/m01.e4m` + `m01.eft` — `v2=0x124`, highest vehicle/object count (9,250 objects, 935 vehicles).
