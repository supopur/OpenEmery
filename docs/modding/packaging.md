# Packaging a mod

Three commands of `oe-tool` (code: `src/bake`, format: [../formats/baked.md](../formats/baked.md)).
`--base` is the game's `Data` folder, `--mod` a mod that yours runs on top of (lowest first). The
mod's own folder is only read.

```
oe-tool mod-unused --base <Data> [--mod <lower>]... <mod dir>               what would not be kept
oe-tool mod-bake   --base <Data> [--mod <lower>]... <mod dir> <out.oemod>   one file, to play
oe-tool mod-export --base <Data> [--mod <lower>]... <mod dir> <out dir>     a folder, to edit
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
| the mod's `.glb`/`.gltf` | `.oemesh` | as it is |
| texture used only by models (PNG, TGA, BMP, JPEG, uncompressed DDS; sides a multiple of 4) | BC1 DDS (opaque) or BC3 DDS (with transparency) with all mip levels, **same name** (lossy). Mips that a DDS brings are kept | as it is |
| BC1 (opaque) or BC3 DDS without mips, used only by models | its own blocks with the mip levels added, **same name** | as it is |
| `.script` | the script, and its preprocessed form beside it (`.script.oec`) | as it is |
| everything else | as it is | as it is |

Beside each static model the bake also writes `<model file>.oelod`, its levels of detail, so that
they are not computed at every load ([../formats/oemod.md](../formats/oemod.md)).

A texture stays as it was when, compressed, the game would draw it differently: when the holes an
alpha test cuts or the presence of a shine mask would change, or when a model looks for translucent
parts in it (glass of Blender2v3o exports).

A file that would not read back exactly stays as it was, and the report counts it under "Not
converted". Same names mean that scripts, maps and prototypes find the files as before, and that a
mod loaded on top still replaces them.

The export keeps an `.e4p` when it has a light sidecar, or is used as a wheel and has lamps or
attachments: the engine reads a native file differently there. It keeps `.v3o`: nothing reads a
`.glb` for a `.v3o` name, and glTF does not carry all the model holds.

A mod loaded **on top of an export** cannot replace an exported prototype with an `.e4p` of the
same name (a native file wins over a legacy one in any mod). It can on top of a `.oemod`.

## What is not kept

A file is kept when something refers to it, or the engine looks for it by itself. When in doubt it
is kept. A file that **replaces one of the game or of a lower mod** (same path, letter case aside)
is always kept, used or not: without it the other one would come back. Savegames and the files
listed as never kept below are the exception. The report lists every file that will **not** be kept, with its size, by folder, then the
files kept only by a pattern. **Read it before you publish.** The scan cannot see a name that a
script computes entirely at run time.

- Always read as referrers: every file of the game and lower mods (so a replaced game texture is
  kept), every script, `.xml`, `.toml`, `.cfg`, `.def`, and every map.
- Kept folders (the engine lists them or computes names): `Scripts`, `Specs`, `UI`, `Lang`,
  `Strings`, `Units`, `Config`, `OpenEmery`, `Supervisor`, `Emitters`, `Fonts`, `Video`, `Bridges`,
  `Maps`, `Audio/FX/voices`, `Audio/Ambient`, `Audio/Soundtracks`, `Textures/{Coronas, Lightmaps,
  Detailpoly, Timegradients, Smut, Dirtspots}`, files directly in `Textures`,
  `Prototypes/Objects/Equipment`.
- Files the engine names in its code (`kEngineNames` in `src/bake/src/usage.cpp`; keep that list in
  step when the engine gets a new fixed name) and in its built-in compat rules.
- Files beside a used file: `.surface.png`, `.response.png`, `.materials/`, `.oelod`, `.vmo`,
  `.import.toml`, `.oelights.toml`, `.oemarkers.toml`, `.floor/`, `<prototype>injured.e4p`.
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
