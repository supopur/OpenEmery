# `mod.toml`: the manifest of a native mod

Ours (D-097, [editor-plan.md](../editor-plan.md) section 3.3). The folder that holds it is the mod,
and the editor's project. Written by `oe::editor::write_mod_toml`, read by `read_mod_toml`
(`src/editor`); UTF-8 TOML, canonical (the same data gives the same bytes).

```toml
schema = 1
kind = "mod"
id = "kh"
name = "Královské Hradiště"
version = "0.1.0"
author = ""
info = ""
```

| Key | Type | Content |
|---|---|---|
| `schema` | integer | 1. A newer number opens the mod read only |
| `kind` | string | `"mod"`; anything else is refused |
| `id` | string | letters, digits, `_` |
| `name` | string | shown to people |
| `version` | string | `major.minor.patch` |
| `author`, `info` | string | free text |

The `game_min_version` of the plan is not written yet: there is no released game version to name.

A new mod also gets the folders `Maps`, `Prototypes/{Objects,Vehicles,Persons,Houses}`, `Prefabs`,
`Missions`, `Models`, `Textures`, `Sounds`, `Scripts`, `UI` and a `.gitignore` with `.oe-editor/`
(recovery, undo spill, caches) and `.oe-bake/`.
