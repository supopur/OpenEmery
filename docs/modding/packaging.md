# Packaging a mod

Commands of `oe-tool` (code: `src/bake`, format: [../formats/baked.md](../formats/baked.md)).
`--base` is the game's `Data` folder, `--mod` a mod that yours runs on top of (lowest first). The
mod's own folder is only read.

```
oe-tool mod-unused --base <Data> [--mod <lower>]... <mod dir>               what would not be kept
oe-tool mod-bake   --base <Data> [--mod <lower>]... <mod dir> <out.oemod>   one file, to play
oe-tool mod-export --base <Data> [--mod <lower>]... <mod dir> <out dir>     a folder, to edit
oe-tool mod-toml   <mod dir>                                                mod.toml from e4mod.info
```

In the editor the same is **File > Pack mod**.

Options: `--report <file>` (TOML if the name ends in `.toml`), `--keep-unused`, `--threads <n>`,
`--legacy-maps` and `--legacy-prototypes` (leave those files as they are). The export folder must
be empty or not exist. Neither output may be inside the mod.

## What is converted

| File | In the `.oemod` | In the export |
|---|---|---|
| `.e4m` map | baked native map, **same name** | native map folder `Maps/<name>/` (the `.eft` stays too) |
| native map folder | `Maps/<name>.oemap` | as it is |
| `.e4p` prototype | baked prototype, **same name** | `.oeproto.toml` (see below) |
| `.v3o` model | baked mesh, **same name** | as it is |
| the mod's `.glb`/`.gltf` | `.oemesh` (kept as it is when it has [PBR materials](#materials)) | as it is |
| texture used only by models (PNG, TGA, BMP, JPEG, uncompressed DDS; sides a multiple of 4) | BC1 DDS (opaque) or BC3 DDS (with transparency) with all mip levels, **same name** (lossy). Mips that a DDS brings are kept | as it is |
| BC1 (opaque) or BC3 DDS without mips, used only by models | its own blocks with the mip levels added, **same name** | as it is |
| material `.oemat.toml` | the file, and its textures ([below](#materials)) | as it is, with its pictures |
| `.script` | the script, and its preprocessed form beside it (`.script.oec`) | as it is |
| `e4mod.info` | as it is | as it is, and [`mod.toml`](../formats/native-mod.md) beside it |
| everything else | as it is | as it is |

Beside each static model the bake also writes `<model file>.oelod`, its levels of detail, so that
they are not computed at every load ([../formats/oemod.md](../formats/oemod.md)).

The bake keeps the original texture if compression would change whether it has holes,
carries a shine mask or counts as an invisible placeholder. It also keeps uncompressed
textures with intermediate alpha when a model uses them to identify glass triangles
(see [lightbar covers](../formats/v3o.md#surface-opacity)).

A file that would not read back exactly stays as it was, and the report counts it under "Not
converted". Same names mean that scripts, maps and prototypes find the files as before, and that a
mod loaded on top still replaces them.

The export keeps an `.e4p` when it has a light sidecar, or is used as a wheel and has lamps or
attachments: the engine reads a native file differently there. It keeps `.v3o`: nothing reads a
`.glb` for a `.v3o` name, and glTF does not carry all the model holds.

A mod loaded **on top of an export** cannot replace an exported prototype with an `.e4p` of the
same name (a native file wins over a legacy one in any mod). It can on top of a `.oemod`.

## Materials

A [material](materials.md) (`.oemat.toml`) that something uses keeps its file, and the bake writes its
textures beside it, as `<name>.oemat.baked/color.dds`, `surface.dds` and `response.dds` (only those it
needs), so that players never read your source pictures. The pictures of a baked material are **left
out** of the `.oemod`, unless something else names them too. A material nothing names is dropped with
its pictures, and `<model file>.materials.toml` is kept when its model is.

If a material cannot be converted, or one of its maps cannot be read, its pictures stay and the report
says why. The report lists how large the materials' pictures were and what came out. `mod-export` keeps
the material files and the pictures as they are.

A mod on top of your `.oemod` can use a baked material, but cannot make a variant (`extends`) or a layer
of it, because the pictures are not there. Publish such a material's pictures by naming them in
`oe-keep.txt`.

A `.glb` or `.gltf` whose materials have more than a colour picture (normal map, roughness and so on) is
packed as it is, with the files beside it, instead of as `.oemesh`, which cannot hold them.

## Pictures

A `.oemod` also gets the pictures that the game's menus show of the mod, so that players do not wait for
their own game to draw them: `OpenEmery/Screens/<map>.<view>.jpg`, `Maps/freeplay01.e4m` being
`maps.freeplay01`.

| View | Of |
|---|---|
| `night` | the map behind the main menu (`menu.map` of [mod.toml](../formats/native-mod.md)), unless the mod has its own `menu.background` |
| `top` | each free play map of the mod, from above |
| `day` | each campaign map of the mod |

`oe-tool` and the editor run `oe-game` or `oe-viewer` for it, so they need a graphics card and some
seconds a map; `--renderer <program>` names one, `--no-pictures` leaves them out. A picture that cannot be
drawn is a warning, and the player's game draws it. To use a picture of your own, put it there under that
name: the bake keeps it, and the game takes it from a mod folder too.

The bake also draws the picture of every vehicle and person of the mod for the in-game interface, as
`OpenEmery/Units/<prototype>.png`. A file of your own there, or `picture.png` in the unit's folder, is kept instead.
Units of the base game that the mod reuses are drawn by the player's computer, once.

The vehicle of the loading screen is drawn while it turns, so there is nothing to bake; to show pictures
instead, set `loading.images`.

## What is not kept

A file is kept when something refers to it, or the engine looks for it by itself. When in doubt it
is kept. A file that **replaces one of the game or of a lower mod** (same path, letter case aside)
is always kept, used or not: without it the other one would come back. Savegames and the files
listed as never kept below are the exception. The report lists every file that will **not** be kept, with its size, by folder, then the
files kept only by a pattern. **Read it before you publish.** The scan cannot see a name that a
script computes entirely at run time.

- Always read as referrers: every file of the game and lower mods (so a replaced game texture is
  kept), every script, `.xml`, `.toml`, `.cfg`, `.def`, and every map. Material files and
  `.materials.toml` count only when something uses them.
- Kept folders (the engine lists them or computes names): `Scripts`, `Specs`, `UI`, `Lang`,
  `Strings`, `Units`, `Config`, `OpenEmery`, `Supervisor`, `Emitters`, `Fonts`, `Video`, `Bridges`,
  `Maps`, `Audio/FX/voices`, `Audio/Ambient`, `Audio/Soundtracks`, `Textures/{Coronas, Lightmaps,
  Detailpoly, Timegradients, Smut, Dirtspots}`, files directly in `Textures`,
  `Prototypes/Objects/Equipment`.
- Files the engine names in its code (`kEngineNames` in `src/bake/src/usage.cpp`; keep that list in
  step when the engine gets a new fixed name) and in its built-in compat rules.
- Files beside a used file: `<texture stem>_refmask.*` ([reflective paint](materials.md#reflective-paint-on-models)),
  `.surface.png`, `.response.png`, `.materials/`, `.materials.toml`, `.oelod`,
  `.vmo`, `.import.toml`, `.oelights.toml`, `.oemarkers.toml`, `.floor/`, `.baked/` of a material,
  `<prototype>injured.e4p`.
- Strings in scripts (comments do not count), XML and TOML count with or without extension, in any
  letter case, with `\` or `/`, with `mod:` or `base:`. A folder (`".../Folder/"`), a `%s` or `%d`
  pattern and the start of a path (`"mod:Prototypes/Vehicles/fire_"`) keep all they can name; in
  scripts also a leading or trailing piece (`"_burned.e4p"`, `"fire_"`).

Never kept, even if named: OS metadata (`.DS_Store`, `Thumbs.db`, `._*`, `desktop.ini`), `.bak`,
`.old`, `.tmp`, archives (`.zip`, `.rar`, `.7z`, `.e4mod`, `.oemod`), savegames (`Save/`, `.e4s`),
and `.git`, `.svn`, `.vs`, `.vscode`, `.idea`, `.oe-editor`, `.oe-bake`, `__MACOSX`.

## Keep list

`oe-keep.txt` in the mod's folder, one glob per line (`#` comments). `*` matches anything, also
`/`; `?` one character. A pattern with `/` is matched against the whole path, without it against
the file name. Letter case does not matter.

```
# prototypes a script builds names for
Prototypes/Vehicles/Special/*
*_night.dds
```

## Multiplayer

The `.oemod` stores, for each gameplay file, the digest of the file **as it was before conversion**,
so a host with the baked mod and a guest with the folder can match (**unknown** until tried; it
needs the content check to use the stored digests). Two cases cannot match, and there all players
need the same `.oemod`: a mod with native map folders (the `.oemap` is another file), and an export
with `.oeproto.toml` against its source.
