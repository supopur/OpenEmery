# The in-game interface

What a mod can change about the new in-game interface (the bottom bar, minimap, messages and buy menu). The original's
interface (`--legacy-ui`, or the player's choice in the settings) reads the mod's `UI/` files as before and ignores this
page, except `interface.use`.

| To change | Use |
|---|---|
| Which interface the mod is made for | `interface.use` in [`mod.toml`](../formats/native-mod.md) |
| Which parts show from the start, and how many groups | `[interface.show]` in `mod.toml` |
| Parts during play, for everybody or one player | [`OEUI::ShowPart`, `SetGroupCount`, `ResetParts`](openemery-api.md#parts-of-the-new-interface) |
| Colours | `[interface.colors]` in `mod.toml` |
| Drawn or original pictures of vehicles, people and services | `[interface.pictures]` in `mod.toml` |
| A picture or a strip | the files below |
| Panels of your own | [`OEUI`](openemery-api.md#oeui-script-made-hud) or [HTML pages](html-ui.md) |

Command icons are the original's files (`UI/Game/Icons`); old icons work unchanged.

## Picture files

Paths are inside the mod. PNG, with transparency.

| File | Picture | Size the engine draws |
|---|---|---|
| `picture.png` in a unit's folder under `Units/`, else `OpenEmery/Units/<unit>.png` | a vehicle or person; `picture_<variant>.png` is one look of a person | vehicles 640 x 400, people 320 x 268 |
| `OpenEmery/Units/service_fire.png`, `service_police.png`, `service_ambulance.png`, `service_technical.png` | a service button; left out: the service's first vehicle | as a vehicle |
| `OpenEmery/UI/Hud/livery_fire.png`, `livery_police.png`, `livery_medic.png`, `livery_tec.png` | the strip behind the name of a service's units | 102 high |
| `OpenEmery/Liveries/<any name>` | strips to choose for single units (also JPEG, TGA, BMP, DDS) | 848 x 102 is a good size |
| `OpenEmery/Units/<unit>_livery.png` | the strip of one unit, without changing its prototype | the same |

`<unit>` is the prototype's path without `Prototypes/` and the ending, in lower case with dots for slashes:
`Prototypes/Vehicles/Fire/hlf.e4p` becomes `vehicles.fire.hlf`. Vehicles and people without a picture of their own are drawn from
their models; [baking](packaging.md) the mod does that beforehand. These pictures show only where `[interface.pictures]` or the player chose `rendered`.

## Liveries

The strip behind a unit's name is the first of these that exists:

1. the picture its prototype names in `OELivery`, a path such as `OpenEmery/Liveries/north.png`,
2. `OpenEmery/Units/<unit>_livery.png`,
3. the strip of its service.

Choose `OELivery` in the editor, under **Livery** of a vehicle or squad person ([editor.md](../editor.md#livery)). In a text prototype:

```toml
[node.props]
OELivery = "OpenEmery/Liveries/north.png"
```

A strip keeps its proportions and is cut off at the right. Transparent parts show the dark band. The name is dark on a light picture and
white on a dark one.
