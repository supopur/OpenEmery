# `mod.toml`: what a mod says of itself

Ours (D-097, [editor-plan.md](../editor-plan.md) section 3.3). The folder that holds it is the mod,
and the editor's project. The game reads it too: any mod can have one, a legacy mod beside its
`e4mod.info`. Read and written by `src/codec/src/native/mod_info.cpp`; UTF-8 TOML, canonical (the same data gives the same bytes).

```toml
schema = 1
kind = "mod"
id = "kh"
name = "Královské Hradiště"
version = "0.1.0"
author = ""
info = ""
icon = "e4mod.dds"
em4_version = "1.3"

[menu]
background = "UI/menu.mpg"       # leave it out for the game's own picture of the map
map = "Maps/freeplay01.e4m"

[loading]
images = ["UI/loading1.jpg", "UI/loading2.jpg"]   # leave it out for a turning vehicle
vehicles = ["Prototypes/Vehicles/Fire/hlf.e4p"]

[interface]                      # everything here is optional
use = "new"                      # or "legacy"

[interface.show]
services = ["fire", "ambulance"] # an empty list hides all four
groups = 3
stats = false

[interface.colors]
accent = "#f7c600"

[interface.pictures]
vehicles = "original"
```

| Key | Type | Content |
|---|---|---|
| `schema` | integer | 1. A newer number opens the mod read only |
| `kind` | string | `"mod"`; anything else is refused |
| `id` | string | letters, digits, `_` |
| `name` | string | shown to people |
| `version` | string | `major.minor.patch` |
| `author`, `info` | string | free text |
| `icon` | string | the picture in the game's list of mods: DDS, PNG, JPEG or TGA in the mod's folder. `--legacy-ui` shows DDS only. Default `e4mod.dds` |
| `em4_version` | string | the Emergency 4 version a legacy mod asked for (`major` and `minor` of `e4mod.info`); the game does nothing with it |
| `menu.background` | string | a picture, or an MPEG-1 video (`.mpg`, played over and over without its sound), behind the main menu. `"dynamic"` or left out: the first view of `menu.map` at night |
| `menu.map` | string | the map of the dynamic picture. Default: the first `Maps/freeplay*` |
| `loading.images` | list | pictures of the loading screen, one of them each time. `"dynamic"` or left out: a vehicle turns in the dark |
| `loading.vehicles` | list | prototypes for the dynamic screen, one of them each time; they need not be vehicles. Default: any fire engine, ambulance or police car of the game |
| `interface.use` | string | `"new"` or `"legacy"`: the in-game interface the mod is made for. The player's choice for this mod wins over it, it wins over the player's choice for all mods |
| `interface.show.services` | list | which of the service buttons `"fire"`, `"police"`, `"ambulance"`, `"technical"` show. Left out: all four; empty: none |
| `interface.show.groups` | integer | how many unit groups show, 0 to 9. Default 9 |
| `interface.show.speed`, `.stats`, `.commands`, `.unit`, `.minimap`, `.minimap_buttons`, `.messages` | boolean | `false` hides that part. Default `true` |
| `interface.colors.panel`, `.well`, `.button`, `.text`, `.accent`, `.fire`, `.police`, `.ambulance`, `.technical` | string | `"#rrggbb"`. Left out: the interface's own colour |
| `interface.pictures.vehicles`, `.people`, `.services` | string | `"rendered"` (from the models) or `"original"` (the original game's files). Default rendered; the player's choice wins |

Pictures and strips a mod can supply: [interface.md](../modding/interface.md). The legacy interface reads only `use`. A bad value is reported and left out; a default is not written back.

Paths are game paths, with or without `mod:`. A path that does not exist is as if it was left out, and
the bake reports it. Pictures fill the window and lose their edges where its shape differs: 1920 × 1080
fits most. Unknown keys are reported and ignored. `--legacy-ui` keeps the original's menus.

## Legacy mods

`e4mod.info` and `e4mod.dds` keep working. With both files, what `mod.toml` sets wins and the rest comes
from `e4mod.info`; the editor still treats such a folder as a legacy mod.
`oe-tool mod-toml <mod dir>` writes a `mod.toml` from them, and `mod-export` does it by itself:

| `e4mod.info` | `mod.toml` |
|---|---|
| `name`, `author` | `name`, `author`; `id` is made of the name |
| `comment` | `info` |
| `major`, `minor` | `em4_version` |
| the file `e4mod.dds` | `icon` |

The `game_min_version` of the plan is not written yet: there is no released game version to name.

A new mod also gets the folders `Maps`, `Prototypes/{Objects,Vehicles,Persons,Houses}`, `Prefabs`,
`Missions`, `Models`, `Textures`, `Sounds`, `Scripts`, `UI` and a `.gitignore` with `.oe-editor/`
(recovery, undo spill, caches) and `.oe-bake/`.
