# Example: hoses

A hose laid in bays, with pressure and the surge of the water rushing in, on any map. It shows the `[hose]` rules
([OpenEmery/rules.toml](OpenEmery/rules.toml)) and `OEHose` ([the script](Scripts/OpenEmery/Hoses.script)). CC0 (public domain). It
contains no game files: prototypes are used by path from your own copy of the game.

## Run it

```bash
oe-viewer --sim "<game dir>" examples/hoses "mod:Maps/freeplay.e4m"
```

`flat` in place of the map is an empty ground, the clearest view. Press **Start** in the Hoses window: a firefighter connects to
a hydrant and walks the hose out, it is laid in bays, and something to put out burns. Then tick **Water**.

| Control | What happens |
|---|---|
| Start, Clear | builds the scene on free ground near the camera and looks at it; removes it |
| Water | the valve at the hydrant. The hose fills from there; shut, it runs empty and lies flat |
| Surge | the water rushing in jerks the hose and pulls the bays open |
| `-` `+` | 2 to 16 bar at the hydrant; below 8 bar the surge is weaker |
| Bays | lays the bays again. To see the surge again: Water off, wait until it is empty, Bays, Water on |
| Fire | lights the fire again |

The bar and the line below it show the pressure at the nozzle and how much hose lies on the ground. The firefighter is yours to
command.

Without clicking, water already on: `--script-event hoses.start,8` (the number is the pressure in bar).
