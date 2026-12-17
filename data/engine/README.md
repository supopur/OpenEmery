# Engine data

Files that belong to OpenEmery itself, not to the original game: sounds and other assets the base
game lacks. Everything here must be **CC0 or public domain**, and the source and licence of each file
is written in [SOURCES.md](SOURCES.md) when it is added. Never put original game or mod files here.

The folder is read like a game folder, below the base game: the game's own mounts and mods are looked
at first, so **a mod replaces an engine file by putting a file at the same path** in its own folder.
The viewer finds this folder from where it was built (`OE_ENGINE_DATA_DIR`); `OE_ENGINE_DATA=<dir>`
names another one. Design: [docs/presentation.md](../../docs/presentation.md) "Engine data folder", D-123.

## Files

| Path | What |
|---|---|
| `OpenEmery/Sounds/Weather/thunder_near_01.ogg` … `_03.ogg` | Thunder of a bolt closer than about 1.5 km: a sharp crack and a roll. Mono or stereo, Ogg Vorbis, 5 to 12 s |
| `OpenEmery/Sounds/Weather/thunder_far_01.ogg` … `_03.ogg` | Thunder of a far bolt: a long low rumble without a crack, 8 to 20 s |

Any of them may be missing (the engine uses the other kind). With none at all, thunder is silent and
the log says so once. No recordings are in the repository yet: the maintainer approves each one before
it is added.
