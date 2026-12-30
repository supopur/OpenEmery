# Engine data

Files that belong to OpenEmery itself, not to the original game: sounds and other assets the base
game lacks. Everything here must be **CC0 or public domain** (the one exception: fonts under the SIL Open Font
License, with the licence beside them), and the source and licence of each file
is written in [SOURCES.md](SOURCES.md) when it is added. Never put original game or mod files here.

The folder is read like a game folder, below the base game: the game's own mounts and mods are looked
at first, so **a mod replaces an engine file by putting a file at the same path** in its own folder.
The macOS DMG and the Windows installer carry it as `engine` beside the program (in the app bundle's
`Resources`), where the game looks first; a developer build falls back to this folder of the source
tree (`OE_ENGINE_DATA_DIR`), and `OE_ENGINE_DATA=<dir>` names another one. Design:
[docs/presentation.md](../../docs/presentation.md) "Engine data folder", D-123.

## Files

| Path | What |
|---|---|
| `OpenEmery/compat.toml` | The names and numbers the original engine knows and the game's files do not say ([docs/sim.md](../../docs/sim.md#compatibility-rules), D-153). Built into the program. Unlike other engine files, a mod's file at this path does not replace it but lies over it key by key |
| `OpenEmery/sky.toml` | What clouds, sun and stars become in rain, storm and snow ([docs/modding/look.md](../../docs/modding/look.md) "The sky"), built into the program, under every look |
| `OpenEmery/look.toml`, `OpenEmery/Looks/*.toml` | The look of the photographic style and the colour presets ([docs/modding/look.md](../../docs/modding/look.md)), built into the program |
| `OpenEmery/UI/Fonts/SofiaSans*.ttf`, `OFL.txt` | The font of the menus and the loading screen (D-186). SIL OFL 1.1 |
| `OpenEmery/UI/icons.png` | The menus' icons, one white cell each. Made by `tools/ui_icons.py` from `tools/ui_icons/*.svg` |
| `OpenEmery/UI/Hud/*` | The new in-game interface: one page with its parts (bar, minimap, messages, buying), styles and scripts; its pictures are made by `tools/hud_icons.py` (D-194, D-195) |
| `OpenEmery/UI/Editor/*.svg` | The editor's icons and [their style](OpenEmery/UI/Editor/README.md) (D-191) |
| `OpenEmery/Sounds/Weather/thunder_near_01.ogg` … `_03.ogg` | Thunder of a bolt closer than about 1.5 km: a sharp crack and a roll. Mono or stereo, Ogg Vorbis, 5 to 12 s |
| `OpenEmery/Sounds/Weather/thunder_far_01.ogg` … `_03.ogg` | Thunder of a far bolt: a long low rumble without a crack, 8 to 20 s |

| `OpenEmery/Sounds/Combat/pistol_01.ogg` … `_03.ogg` | A pistol shot heard close: a sharp crack, dry, under 1 s. Mono |
| `OpenEmery/Sounds/Combat/rifle_01.ogg` … `_03.ogg` | A rifle shot heard close: louder and longer than the pistol, under 1.5 s. Mono |
| `OpenEmery/Sounds/Combat/smg_01.ogg` … `_03.ogg` | A submachine gun shot (a gun fired from a vehicle). Optional: without it the rifle's play. Mono |
| `OpenEmery/Sounds/Combat/impact_flesh_01.ogg` … `_03.ogg` | A bullet hitting a body: a short dull thud |
| `OpenEmery/Sounds/Combat/impact_vest_01.ogg` … `_03.ogg` | A bullet stopped by a vest: a muffled thump |
| `OpenEmery/Sounds/Combat/impact_metal_01.ogg` … `_03.ogg` | A bullet hitting a car body: a metallic clank with a ring |
| `OpenEmery/Sounds/Combat/impact_glass_01.ogg` … `_03.ogg` | A bullet through a window: a crack and falling splinters |
| `OpenEmery/Sounds/Combat/impact_hard_01.ogg` … `_03.ogg` | A bullet hitting concrete or stone: a sharp chip, a little ricochet |
| `OpenEmery/Sounds/Combat/impact_ground_01.ogg` … `_03.ogg` | A bullet into soil or asphalt: a short dull puff |
| `OpenEmery/Sounds/Combat/fist_01.ogg` … `_03.ogg` | A punch landing |

`.wav` works in place of `.ogg` for the combat sounds. Any of them may be missing. Thunder: the engine uses the
other kind, and with none at all thunder is silent and the log says so once. Combat: the original game's own file is
used first where it has one (pistol and rifle shots, glass, fists: docs/presentation.md "Combat"; a mod's file at
the path above beats it), else the file here, else a synthesized stand-in, and the log says once how many are
stand-ins. The far, low-passed version of a shot and its echo are made from these; no separate files. No recordings are in the repository yet: the maintainers approve each one before
it is added.
