# Looks: light and colour

A mod sets the light and colour of the picture in text files. No shaders, no permission, no new
assets. Nothing in them changes the game itself, and every player can turn them off
(**Settings > Graphics > Appearance > Light and colour**, or `oe-viewer --no-look`).

## Files

| File | Applies to |
|---|---|
| `<mod>/OpenEmery/look.toml` | every map |
| `<mod>/Maps/<map>.look.toml` | that map only (`Maps/freeplay.look.toml` for `Maps/freeplay.e4m`) |

The files lie over each other, **setting by setting**: OpenEmery's own
[look](../../data/engine/OpenEmery/look.toml) (photographic style only) at the bottom, then every
mounted mod's `look.toml` in mount order, then the map files, then `--look <file>`. A file holds only
what it changes. To undo something from below, write the default from the tables here.

## Format

```toml
version = 1
style = "any"            # any (default), classic or photographic: which scene style this file is for

[grade]                  # values for all hours
saturation = 0.9
shadow_tint = "#dde8ff"  # a colour: "#rrggbb" or [r, g, b]; numbers may go above 1

[[time]]                 # from this time of day; values glide to the next block, over midnight too
at = "06:30"             # "hh:mm" or hours (6.5)
haze = { amount = 0.6 }

[[time]]
at = "10:00"
haze = { amount = 0.2 }

[rain]                   # what settings become in full rain; less rain goes part of the way
grade = { saturation = 0.6 }
[storm]                  # applied over rain
[snow]
```

- A setting named in any `[[time]]` block of a file takes its whole day from those blocks; a value
  for all hours of the same file is then ignored.
- The time is the map's clock. Without a time gradient the map has no time-of-day light: tints then
  apply to the plain sun, and auto exposure does nothing.
- `tone.curve` does not blend: it switches at its time, and in weather at half strength.
- A mistake in a setting drops that setting with a warning (console and the F12 panel). Bad TOML
  drops the whole file.

## Editing live

Open the debug HUD (F12) in `oe-viewer` and pick **View > Look**. Files are read again within a
second of saving them. **Edit** holds the current values and gives every setting a slider; **Save**
writes what you see as `look.toml` beside the graphics settings file (the panel shows the path).
The saved file has one value for all hours and weathers: paste from it into your `[[time]]` blocks.

```bash
oe-viewer --time-of-day 18:00 --rain 0.5 "<game>" "<mod>" mod:Maps/freeplay.e4m
```

Screenshots for comparing: add `--screenshot out.png`, and `--no-look` for the picture without.

## Scripts

Scripts can hold any setting during play and let it go again. Every player sees the change, and it
lies over the files, the time of day and the weather. A new map starts clean.

```cpp
#ifdef OPENEMERY
    // Night vision: green, bright and grainy, fading in over two seconds.
    OELook::SetColor("grade.gain", 0.4, 1.4, 0.4, 2.0);
    OELook::Set("grade.saturation", 0.2, 2.0);
    OELook::Set("exposure.bias", 1.5, 2.0);
    OELook::Set("lens.grain", 0.08);
    // Later: everything back to the look files over three seconds.
    OELook::ClearAll(3.0);
#endif
```

| Function | What it does |
|---|---|
| `OELook::Set(setting, value, seconds = 0)` | holds a setting (`"group.name"`, the tables below) at a value, reached over `seconds` of game time |
| `OELook::SetColor(setting, r, g, b, seconds = 0)` | the same for a colour or per-channel setting |
| `OELook::Clear(setting, seconds = 0)` | lets one setting go back to the files |
| `OELook::ClearAll(seconds = 0)` | lets every setting go |
| `OELook::IsSet(setting)` | whether a script holds it |
| `OELook::Get(setting)` | what a script holds it at (the red channel of a colour); the default if none does |

- Scripts cannot read what the files say: each player's scene style decides that.
- `Set` on a colour setting makes all three channels the value. `tone.curve` takes its number:
  0 style, 1 neutral, 2 photographic, 3 filmic, 4 linear.
- An unknown setting is refused (`oe-viewer --log-stubs` lists refused commands). Values are limited
  to the setting's range, and `seconds` to an hour.
- A player who turned **Light and colour** off sees none of this, so nothing that the game depends on
  may rest on it.

## Lookup tables

For any colour change the settings cannot express, grade a picture in an image editor and ship it as
a lookup table: a PNG strip of `N` squares of `N x N` pixels side by side (16 gives 256 x 16; at
most 64). Red runs right and green down inside a square, blue from square to square. Start from a
neutral strip, apply your adjustments to it, save it.

```toml
[grade]
lut = "OpenEmery/Looks/dusk.png"
lut_strength = 0.8
```

`lut` may also stand in `[[time]]` blocks; neighbouring tables cross-fade. It is applied after the
other grading, to display colours.

## Order of operations

Sun, sky and bounce light and exposure change the scene's light. Then on the picture: sharpen,
contact shading, cloud shadows, haze, fog light and bloom, the tone curve, white balance, lift,
gamma, gain, contrast, saturation and vibrance, split tint, black and white point, lookup table,
vignette, grain.

A mod that replaces `tonemap.frag` ([shaders](graphics.md)) has to include `look.glsl` and call it,
as the [example](../../examples/photographic/OpenEmery/Shaders/tonemap.frag) does, or haze, clouds
and grading do not show.

## Not yet

Scripts cannot set a lookup table, weather tables cannot depend on the time of day, fog weather has no
table, and lamps, lit windows and water have no settings here.

## Settings

Lengths are world units (the camera is usually a few thousand from the ground).

### `[exposure]`

| Setting | Default | Range | What it does |
|---|---|---|---|
| `bias` | 0 | -6 to 6 | Exposure in stops (EV). +1 is twice as bright. |
| `auto` | 0 | 0 to 1 | Adapt exposure to the time-of-day light: 0 off, 1 fully. |
| `key` | 0.55 | 0.02 to 4 | Brightness of the daylight that auto exposure aims for. |
| `min` | -1 | -6 to 6 | Least auto exposure adds, in stops. |
| `max` | 1.5 | -6 to 6 | Most auto exposure adds, in stops. |

### `[light]`

| Setting | Default | Range | What it does |
|---|---|---|---|
| `sun_color` | [1, 1, 1] | 0 to 4 | Tint of the direct sunlight. |
| `sun_strength` | 1 | 0 to 8 | Strength of the direct sunlight. |
| `sky_color` | [1, 1, 1] | 0 to 4 | Tint of the sky light: what fills shadows. |
| `sky_strength` | 1 | 0 to 8 | Strength of the sky light. |
| `bounce_color` | [1, 1, 1] | 0 to 4 | Tint of the light from below. |
| `bounce_strength` | 1 | 0 to 8 | Strength of the light from below. |
| `background_color` | [1, 1, 1] | 0 to 4 | Tint of the background, fog and mirrored sky. |

### `[grade]`

| Setting | Default | Range | What it does |
|---|---|---|---|
| `temperature` | 0 | -1 to 1 | White balance: -1 blue, +1 amber. |
| `tint` | 0 | -1 to 1 | White balance: -1 green, +1 magenta. |
| `saturation` | 1 | 0 to 2 | 0 grey, 1 unchanged. |
| `vibrance` | 0 | -1 to 1 | Saturation of dull colours only. |
| `contrast` | 1 | 0.25 to 3 | Contrast around the pivot. |
| `pivot` | 0.45 | 0.05 to 0.95 | Display brightness contrast turns around. |
| `lift` | [0, 0, 0] | -0.5 to 0.5 | Moves the shadows, per channel. |
| `gamma` | [1, 1, 1] | 0.2 to 4 | Bends the midtones; above 1 is brighter. |
| `gain` | [1, 1, 1] | 0 to 4 | Scales the highlights, per channel. |
| `shadow_tint` | [1, 1, 1] | 0 to 2 | Colour of the dark parts. |
| `highlight_tint` | [1, 1, 1] | 0 to 2 | Colour of the bright parts. |
| `split_balance` | 0.5 | 0.05 to 0.95 | Where the dark parts end and the bright begin. |
| `lut_strength` | 1 | 0 to 1 | How much of the lookup table applies. |

### `[tone]`

| Setting | Default | Range | What it does |
|---|---|---|---|
| `curve` | 0 | 0 to 4 | Tone curve: style, neutral, photographic, filmic or linear. |
| `black_point` | 0 | 0 to 0.2 | Display value that becomes black. |
| `white_point` | 1 | 0.5 to 1.5 | Display value that becomes white. |

### `[haze]`

| Setting | Default | Range | What it does |
|---|---|---|---|
| `amount` | 0 | 0 to 1 | Most of the picture the haze can cover. |
| `color` | [0.65, 0.65, 0.65] | 0 to 4 | Colour of the haze (linear). |
| `sun_color` | [1, 1, 1] | 0 to 4 | Tint of the haze towards the sun. |
| `start` | 3000 | 0 to 100000 | Distance from the eye where haze begins. |
| `distance` | 12000 | 100 to 200000 | Distance over which haze reaches two thirds. |
| `height` | 3000 | 50 to 100000 | Height over which the haze thins out. |
| `ground` | 0 | -10000 to 10000 | World height where haze is thickest. |

### `[clouds]`

| Setting | Default | Range | What it does |
|---|---|---|---|
| `strength` | 0 | 0 to 1 | How dark cloud shadows are. |
| `coverage` | 0.45 | 0 to 1 | Share of the ground in shadow. |
| `scale` | 6000 | 500 to 100000 | Size of a cloud, world units. |
| `softness` | 0.25 | 0.01 to 1 | Softness of a shadow's edge. |
| `speed_x` | 120 | -5000 to 5000 | Drift east, units a second. |
| `speed_y` | 40 | -5000 to 5000 | Drift north, units a second. |

### `[lens]`

| Setting | Default | Range | What it does |
|---|---|---|---|
| `vignette` | 0 | 0 to 1 | Darkening of the corners. |
| `vignette_size` | 0.75 | 0.2 to 1.5 | Where the darkening begins. |
| `sharpen` | 0 | 0 to 1 | Sharpens the scene before the tone curve. |
| `grain` | 0 | 0 to 0.2 | Film grain. |

### `[effects]`

| Setting | Default | Range | What it does |
|---|---|---|---|
| `bloom` | 1 | 0 to 4 | Multiplies the glow of lamps and fire. |
| `contact_shadows` | 1 | 0 to 4 | Multiplies the contact shading of the photographic style. |
