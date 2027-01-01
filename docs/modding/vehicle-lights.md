# Vehicle lights, for modders

OpenEmery can give a vehicle more than the original's lights: stages your scripts switch,
step patterns, wig-wags, a traffic advisor and rotating beacons. They are described in a file
of their own beside the prototype, so the prototype stays as it is and the original game
ignores the whole thing.

```
Prototypes/Vehicles/My/elw.e4p             the vehicle, unchanged
Prototypes/Vehicles/My/elw.oelights.toml   what OpenEmery adds
```

Without the file a vehicle looks and behaves as before. A mistake in the file never stops the
game: the broken part is left out and a warning says which.

## Start from the vehicle's own lights

```bash
oe-tool lights-convert --base "<game>/Data" --mod "<mod>" Prototypes/Vehicles/My/elw.e4p > elw.oelights.toml
```

This writes a `stage3` that flashes the vehicle's blue lights as they flash now. Its `legacy`
numbers are the light ids of the prototype (the editor's light list), which you need to take
a lamp over.

## The file

```toml
schema = 1
kind = "lights"

[lights]
sync = false               # true: the patterns run on the world clock, synced vehicles flash together
blue_switch = ["stage3"]   # what EnableBlueLights() turns on; [] nothing, left out: the highest stage

# A lamp of the prototype, taken over: it keeps its corona, lit polygons and glow.
[[lights.light]]
id = "front_left"
legacy = [3]
shape = "linear"

# A new lamp.
[[lights.light]]
id = "amber_left"
position = [-190, 40, 120]
direction = [-1, 0, 0]
color = "#ffa000"
range = 12                 # metres
shape = "linear"
source = "halogen"         # fades in and out like a filament; default "led"

[[lights.pattern]]
id = "double"
bpm = 900                  # steps a minute
steps = 8

[[lights.pattern.row]]
lights = ["front_left"]
on = "x.x....."            # one character a step, x on and . off

[[lights.pattern.row]]
lights = ["head_left"]
wigwag = "head_left"       # head_left, head_right, tail_left, tail_right
on = "xxxx...."

[[lights.group]]
name = "stage1"
patterns = ["double"]

[[lights.group]]
name = "ta_right"
lights = ["amber_left"]

[[lights.beacon]]
id = "roof"
position = [0, 0, 190]
color = "#285aff"
rpm = 140                  # turns a minute; negative turns clockwise
beams = 2                  # 1 to 4, evenly spaced
cone = 16                  # half angle of a beam, degrees
range = 25                 # metres
groups = ["stage2", "stage3"]
replaces = [7, 8]          # prototype lamps the beacon takes the place of
```

Positions are in the prototype's own units (65 to a metre): +x is the front, +y the left, +z
up. Angles are degrees from the front, positive to the left. Ranges are in metres.

### Lights

| Key | Meaning |
|---|---|
| `id` | name used by patterns and groups |
| `legacy` | prototype light ids it takes over |
| `position` | a new lamp's place; on a taken over lamp it moves where the light comes from |
| `color`, `range`, `intensity` | of the light it casts; `intensity` 1 is a normal blue lamp |
| `shape` | `omni` all round, `round` a spot with `cone`, `wide` a flood lens, `linear` a light bar head (wide sideways, narrow up and down) |
| `direction` | where it points; default: out of the body |
| `source` | `led`, or `halogen` with `rise` and `fall` seconds |
| `flash` | `{ hz, offset, cutoff, full }`: how it flashes when a group lights it without a pattern |
| `corona` | `{ texture, size }`: a file in `Textures/Coronas/`; a new lamp without one gets a soft glow |

### Lit polygons, a radiation quad and moved lamps

A lamp in the sidecar can bring its own lit polygons and radiation quad, in the vehicle's space.
They replace those of the lamps it takes over and switch with the first of them.
List the points around the outline in either direction. The last point connects to the first
automatically. The outline can bend inward, but its edges should never cross.

```toml
[[lights.light]]
id = "scene"
position = [0, 60, 150]

[[lights.light.polygon]]                 # 3 to 16 points in outline order; up to 16 polygons
points = [[0, 60, 150], [20, 60, 150], [20, 60, 160]]
color = "#ffffff"                        # or "#rrggbbaa"
blend = "brighten"                       # or "glow", "darken"
texture = "lamp.tga"                     # optional, a file in Textures/Lightmaps/

[lights.light.quad]                      # the radiation: top left, top right, bottom right, bottom left
corners = [[0, 100, 0], [200, 100, 0], [200, 300, 0], [0, 300, 0]]
texture = "radiation.tga"
```

`[[lights.move]]` puts a legacy lamp's corona, and the light it casts, somewhere else without
taking the lamp over:

```toml
[[lights.move]]
legacy = 3                # the prototype's light id
index = 1                 # optional: which of the lamps with that id; default all
position = [-190, 40, 130]
```

`hide` under `[lights]` switches lamps of the prototype off for good: no corona, no lit polygons,
no radiation, no light on the surroundings, and no script switch brings them back.

```toml
[lights]
hide = [84, 85, 86]       # the prototype's light ids
```

A `[[lights.light]]` that takes one of these ids over still shows: `hide` is about the lamp the
prototype has, for a lamp you have replaced by nothing or by a light of your own with another
position. Unknown ids are ignored.

### Patterns and groups

A group is a switch with lamps (`lights`, flashing by their own `flash` or steady) and
`patterns`. `priority` decides a lamp that two groups that are on both want: the higher wins.
Defaults: `stage1` 1, `stage2` 2, `stage3` 3, names starting `ta_` 10 (a traffic advisor takes
its lamps from the stages), others 0. Patterns have up to 64 steps.

A `wigwag` row drives a head or tail lamp. It lets go while that side's blinker is on, and a
tail lamp also while the vehicle brakes: blinkers and brake lights always win.

### Traffic advisors

On a stationary ground vehicle, switch one of these groups with
`OELights::SetGroup(&vehicle, "ta_left", true)`. The direction is the approaching
driver's left or right when looking at the rear of the sign vehicle. The host can also
select a vehicle and use **F12 → Lights → Selection → Traffic advisor** in the viewer.

| Group | Driver response |
|---|---|
| `ta_left` | Pass on the left and rejoin the path. |
| `ta_right` | Pass on the right and rejoin the path. |
| `ta_center` | Split outward. Prefer the nearer side and try the other if blocked. |
| `ta_closed` | Turn around and drive back along the return lane. |

Turning one on switches the other three off. Pass `false` to release that group.
The light sidecar controls the lamps. The server recognizes these names even without
a sidecar. A legacy `EnableSpecialLights(true)` closes the road whenever no native
advisor group is active. Switch it off as well to reopen the road. Helicopter
searchlights have no traffic effect. A car already turning finishes its manoeuvre.

### Beacons

A beacon shows a flare when it points at the camera, a faint beam in clear air and a strong
one in fog. `sweep = [-60, 60]` turns it back and forth, `angle = 90` holds it, `start` is the
angle at time 0. A beacon is switched by its `groups`.

### Glowing model surfaces

In **Prototype → Mesh children**, leave the lens checked, choose a light or beacon and
adjust **Glow**. In **Lights → Link object** you can also choose a named attachment.
To link an individual lens inside a mounted bar, open the bar's prototype.
Use one link per target. Several targets can follow one lamp. Save the prototype as usual.

```toml
[[lights.surface]]
light = "amber_left"
mesh = "lens_left"
intensity = 3.0
```

`light` is a light or beacon ID. `mesh` is the child name shown by the editor.
The part appears during the light's pulses and disappears between them. The linked
surface emits its own texture colour, scaled by the flash level and `intensity`
(0–20, default 1). Zero gives visibility switching alone. The light controls its own
corona and illumination of nearby objects. A hidden parent or a script calling
`SetChildEnabled` with false keeps the mesh hidden even during a pulse.

Each setup accepts up to 64 surfaces. The separate `model`, `position` and
`material` selectors remain reserved. A separate `model` suppresses the lamp's
lit polygon.

## Scripts

```cpp
#ifdef OPENEMERY
    OELights::SetGroup(Caller, "stage2", true);
    OELights::SetBeaconSweep(Caller, -45.0f, 45.0f);        // all beacons
    OELights::SetBeaconSpeed(Caller, 60.0f, "roof");        // one of them
#else
    Caller->EnableBlueLights(true);
#endif
```

| Function | What it does |
|---|---|
| `SetGroup(o, name, on = true)` | switches a group |
| `HasGroup(o, name)` | whether the vehicle or an attached part defines the group |
| `IsGroupOn(o, name)` | whether it is on |
| `AllOff(o)` | every group off (the original's blue switch and the beacon settings stay) |
| `SetBeaconSweep(o, from, to, beacon = NULL)` | back and forth between two angles |
| `SetBeaconSpeed(o, rpm, beacon = NULL)` | turns a minute |
| `SetBeaconAngle(o, degrees, beacon = NULL)` | holds it there |
| `FreezeBeacon(o, frozen = true, beacon = NULL)` | stops it where it is, or lets it go on |
| `ResetBeacon(o, beacon = NULL)` | as the file says again |
| `SetSync(o, on)` | patterns on the world clock or on the vehicle's own |

Use a slash between attachment names and the group to switch just one installation.

```cpp
if (OELights::HasGroup(Caller, "roof/front/stage1"))
    OELights::SetGroup(Caller, "roof/front/stage1", true);
OELights::SetGroup(Caller, "roof/rear/stage1", false);
```

The shared `stage1` switch and the blue switch still light all matching groups. Leave
those off for independent control. `IsGroupOn` reads the exact switch you name.
Use the bare `ta_*` groups for traffic orders. Qualified switches control visuals only.

`GroupCount` and `GroupName` list the available names, including paths. Match case
exactly. Use distinct attachment names where possible. Identical paths receive a
suffix such as `bar/stage1#2`. The 32 group slots on one object go to shared names
first, then to paths in attachment order, alphabetically within each attachment.
Paths over 64 UTF-8 bytes are skipped. Check `HasGroup` before using a path.

Every player sees the same step and angle.

## Looking at it

```bash
oe-viewer --lights stage3,ta_right --fog 0.5 --time-of-day 23:00 "<game>" "<mod>" Prototypes/Vehicles/My/elw.e4p
```

`--lights` takes `stage1`, `stage2`, `stage3`, `ta_…` and `group:<name>` besides the
original's names. `--beacons off` shows the lamps the beacons replace. With `--sim`, the
debug HUD (F12, Lights) switches the groups of the selected vehicle, shows each pattern's
step, and freezes or aims its beacons.

## Driving response

`OELights::SetResponse(vehicle, blue, siren)` runs the simulation's SetResponse
command. With blue off, driving is normal. Blue alone uses the lights response,
and both flags together request the lights-and-siren response. The simulation
controls emergency speed and lane choice. This also sets the blue switch, works
without a sidecar and leaves playback of the siren sample to the script.
