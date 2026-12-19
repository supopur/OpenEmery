# What the official editor manual says

The publisher's *Emergency 4 – Editor Manual* (45 pages, English, for `Em4.exe -editor`)
describes what the map and prototype settings mean. It is the closest thing we have to a
specification from the original developers. The PDF is not in the repository (the
maintainer has a copy, and the US install’s `Data/Lang/us/editor.pdf` is a one-page placeholder); this page records its facts in our own words. "Manual" below means
this document. Facts here are **confirmed by the manual** unless marked otherwise; how the
engine really uses them can still differ, and observations win over the manual.

## Materials (fire)

Every burnable object needs a material; without one nothing burns. Fields of
`Specs/materials.xml` ([specs-xml.md](../formats/specs-xml.md)) as the manual explains them:

| Field | Meaning in the manual |
|---|---|
| `combustion` | Energy the object must take in before it ignites. Higher burns later. |
| `burntime` | Average seconds of fire. Water sprayed on it in the meantime changes it. |
| `maxtemp` | The highest temperature the burning object reaches. |
| `chargetime` | Seconds from ignition until it reaches `maxtemp`. |
| `cooling` | Objects that took in energy but did not ignite lose this much again once the source stops (a building next to a burnt-out bush cools back down). `0`: it keeps the energy forever. |
| `heatres` | A threshold: a neighbour radiating a temperature below it has no effect at all (example: resistance 100, a neighbour at 90 → nothing happens). |
| `force` (BlastForce) | Explosion force at the centre, 30 (small) to 10000 (heavy bomb). `0` = no explosion. |
| `forceradius` (BlastRadius) | Radius of the explosion in map units, usually 250–2500. The force falls off exponentially towards the edge. |
| `explode` | When set, the object explodes instead of catching fire once its `combustion` is reached. |

Fire objects of a prototype ("Edit Fire Objects") have a material, a burn-mark (smut)
texture and radius, an **inner and outer radius** of the radiated energy (the core is the
hottest), and fire effects in two stages: *small effects* while the fire starts and *large
effects* at its peak. Fire objects can also be placed freely on a map ("Burning Objects",
F6) to steer how a fire spreads. The editor can show "fire chains" (which objects ignite
which) and energy bars. See [fire.md](../fire.md) for how OpenEmery uses these fields.

## People (prototype and instance traits)

The traits editor of a person shows:

- Flags: blocked, visible, usable, portable, is fleeing.
- **Role** (civilian, …) and **function**: normal, gazer (onlooker), hostage, taxi user,
  bus user.
- Standard path and escape path; equipment.
- **Health 1000** by default; injured flag with its own life value, a reason and a blood
  puddle.
- **Injury life drain 2.0**, **contamination life drain 2.0** and **medicate life gain
  10.0** (defaults shown; the unit is **likely** life points per second).
- Contamination: atomic, biological, chemical.
- **Resistances** per damage type: fire, shot, energy, drowning, contamination (default 0).
- Message pool: none, default or custom (what the person says).

## Paths, streets, spawns, waiting and stopping points

- **Paths** (civilians and civilian cars) have a type: *Forward* and *Backward* walk or
  drive the path once and **the object is deleted at its end**; *Loop* and *PingPong*
  repeat forever. People and cars always keep to the right side of a path. Normal speeds:
  people 1.7–2.0, cars 6–9.
- **Streets** are only for the route finder of the emergency vehicles. They must form a
  connected network; vehicles drive on the right. Streets are car streets or water
  streets.
- **Spawn points** put people, vehicles or objects on paths at fixed intervals: interval
  and variance, initial speed, target path, "spawn on path", escape path, civilian
  behaviour type, **"enabled at start"**, and a list of prototypes each with a
  probability.
- **Waiting points** are used only by civilians on paths (and as landing stages for fire
  boats): when a walker passes one it stops there with a probability, for a duration plus
  a random variance, looking in the set direction. A waiting point off the path counts
  for the nearest path point. Types include civil wait and (T)FMB landing stage (where the
  boat transporter can be clicked; radius about 300, arrow towards the water).
- **Stopping points** are for buses, taxis and cars that halt: bus stop or taxi stand,
  each with a trigger area (on the vehicle's path), a halt area and a wait area. People
  marked bus user or taxi user get in and out there.

## Map properties

- Light texture (time-of-day gradient), map time, fog (intensity and colour), storm
  (intensity, speed, flashes), snow, rain, lightning flash, object and terrain shadow
  intensity, bloom (passes, bias, exponent, scale, offset, on/off), water current
  (min/max).
- Camera starting position; **camera locations** (named, e.g. `cs0`) exist only for
  scripted cut-scenes. (The three eye buttons in the game are the player's own saved
  positions, see [behaviour.md](behaviour.md).)
- Entry and exit points for land, air and water vehicles; outer and inner level
  boundaries (inner can be generated); the travel map (the in-game map's roads); the
  mission scoring table and budget.

## Map areas

- **Virtual objects** (F5) are polygons with a height and a terrain property (e.g. deep
  water, shallow water) that decides which moving prototypes may enter and how fast
  (`Specs/terrain.xml`). Blocking properties win where they overlap. Flags: leave tracks,
  snow effects (needed by the rescue dogs).
- **Triggers** (F3) exist only for scripts: a polygon with a height, triggered by objects,
  vehicles, persons, person squads, vehicle squads or a given name.
- **Ambient sound polygons** set the background sound of an area.
- **Bridge install points** mark where the bridge-laying vehicle can lay a bridge.
- **Water bodies** (sea or river) have a shader effect, width, border and distortion;
  boats need them level and covered by shallow or deep water virtual objects.
- **Detail polygons** add detailed textures on the terrain: closed (area) or open (line);
  blend modes *blend* (alpha border), *modulate* (darkens) and *detail* (darkens below
  127, lightens above).
- **Decals** are DDS textures laid flat on the terrain (street marks, manhole covers),
  from `Data/Textures/Decals/`, with width and height.

## Mission conditions

Missions end by positive or negative conditions: a counter compared with a value
(e.g. burnt houses equal to 10), optionally shown as an objective. The counters are:
objects, persons, civilians, squads (emergency units), drowning persons, gangsters,
animals, vehicles, squad vehicles, houses, burning and burnt houses, burning and burnt
objects, exploded vehicles; injured, dead and contaminated counts per group (civilians,
squads, gangsters, animals, all persons); and running totals of deaths and injuries per
group.

## Prototypes and physics

- Prototypes are grouped into objects, vehicles, persons and houses, and further into
  groups. Changing a prototype changes every map that uses it; an instance can override
  some settings, stored in the map.
- Physics geometry per prototype: sphere, box, capsule or cylinder bodies with mass,
  friction, bounce and density; flags "always use physics geometry" (else the mesh is
  used), "freeze at startup", "static" and **"router collision"** (the shape blocks the
  route finder of vehicles and people).
- Children: extra parts switchable per instance for variety; open houses and vehicles have
  their own child editors (doors, wheels, jump pads, roofs, interiors). Lights per
  prototype, switchable per instance.

## Editor (for our own editor, goal 6)

Modes on function keys: F1 scene, F2 terrain, F3 triggers, Shift+F3 waiting points (the
manual also lists Shift+F3 for bridge install points), F4 liquids, Shift+F4 detail
polygons, F5 virtual objects, Shift+F5 ambient sounds, F6 burning objects, F7 paths,
Shift+F7 streets, Shift+F8 stopping points, F9 spawn points, Shift+F9 map properties.
Polygon tools: add, insert, move, delete, subdivide, subdivide smooth, optimize, move to
floor, move to ground, flatten. A hide/show menu toggles every helper layer. Models are
converted between binary and text `.v3o` with "unpack file"/"pack file".

## Workflows and tools of the original editor (second pass)

Added 2026-12-16 from the full manual, for [editor-plan.md](../editor-plan.md). Facts are
**confirmed by the manual** (the manual itself has typos and one contradiction, noted).

### Mods, models, maps

- **New mod:** menu "Modifications" > "Create a new mod ...", enter a name; the mod folder is
  made under the game's `Mods` folder and every change made while it is active lands there.
  Switching mods is another entry of the same menu and asks for confirmation.
- **Models** are binary, so editing one is: "unpack file ..." (overwrites the `.v3o` with its
  ASCII form), edit in a text editor, "pack file ..." (overwrites the ASCII file with binary).
  There is no model editor; our editor replaces this with glTF import.
- **Maps** are loaded and saved from the "Maps" menu. One `.e4m` holds all map data; it stores the
  *name* of the floor texture, not the picture. The in-game radar picture is a separate file
  (below).

### Terrain

- **Floor texture, existing:** Floor > Load texture, pick an `.eft` (for example of `m01`) from the
  `maps` folder.
- **Floor texture, own:** paint a **24-bit TGA**, width and height a **multiple of 512**, at most
  8192 wide (the manual says 9192 high, **likely a typo**). Scale: **1 metre = 12.5 pixels**,
  so the largest side is 655.36 m. Floor > Import texture converts it to an `.eft` file under a
  name the user types (for example `Maps/test`). The editor shows it as tiles, centred in the
  available map space.
- **Height** is a black and white heightmap that can be painted in an image program and is shown in the
  terrain mode (the manual names F2 and, a few lines later, F12 for it: **contradiction**);
  F11 toggles wireframe, which helps when shaping height.
- **Brushes**: *Raise*, *Lower*, *Set* (right click picks the height to set, then paint it),
  *Soften* (a blur). Power, size and shape are settable per brush.
- **Masks** ("Edit Masks"): paint a mask that either shields areas from the brush or is the only
  place the brush works. The mask mode must be left again before editing heights.

### Scene mode (F1)

- Selecting and moving the camera work as in the game; **Pause** toggles a free-fly camera (arrow
  keys and mouse).
- Left button selects, places and moves; **Alt + left** raises or lowers along Z (depends on the
  prototype's "placement" option); **right button** rotates around local Z; Shift or Ctrl + right
  rotates around world X or Y.
- **Copy and paste (Ctrl+C, Ctrl+V) work only in scene mode.** F1 again hides the prototype window.
- Prototype window: classes (objects, vehicles, persons, houses), groups, **Edit** (changes the
  prototype for every map that uses it) and **Clone** (copies it to a new prototype; the
  manual's advice is to clone instead of editing). **Properties** edits the *instance*, stored in the map
  (for example a person's paths and traits); some options exist only there.
- Prototype editors: **Edit Physics** (preview window with Shift, Ctrl, Alt and Space plus left or
  right mouse to edit bodies; "Always use physics geometry"; "router collision"),
  **Edit Children**, **Edit Fire Objects** (right mouse drag sets the radiation radius, Shift + right
  drag the fire source; small and large effects), **Edit Lights** (forms, colours, intensities;
  each light switchable per instance). Open houses and vehicles have their own children editors.
- **Hide/Show** bar (bottom left) toggles every helper layer; a "Lights Off" toggle (bottom centre)
  and "Map/Cam bounds" (bottom bar) show the boundaries.
- Console on **F10**, with `set r_clipfar <value>` (the editor uses 32000 normally);
  Shift+Enter sets the time to 12:00.

### Area modes, controls

| Mode | Controls and notes in the manual |
|---|---|
| Waiting points (Shift+F3) | Left click: position. Alt + left: height. Right: size of the zone. Ctrl + right: look direction. Shift + right: radius of the green circle (landing stage types). Probability, duration, size, type and look direction are fields. |
| Triggers (F3), virtual objects (F5), liquids (F4), detail polygons (Shift+F4), ambient (Shift+F5) | Polygons: the "Polygon" window picks add, insert, move or delete for the next left click. Virtual objects should follow the floor grid and never span the map. |
| Detail polygons | Textures from `Textures\Detailpoly\`; may carry alpha; may overlap; blend modes blend, modulate, detail; closed = area, open = line. |
| Decals | Dialog with a list of placed decals (left) and of available textures (right); left drag moves, right drag rotates, width and height fields scale. New decals are DDS files copied into `data\textures\decals\` (sub-folders allowed). |
| Water bodies (F4) | A shader effect per body; may slope, but a body with boats must be level and covered by shallow or deep water virtual objects. |
| Map properties (Shift+F9) | Light texture, weather, camera start, entries and exits ("Edit Entries/Exits"), boundaries ("Edit Boundaries"), travel map ("Edit Ingame Map"), scoring table ("Edit scoring table"), camera locations. |
| Edit menu | "Mission conditions" (the counters listed above, positive or negative) and "Materials" (fire materials, above). |

### Making the radar picture (an all-manual workflow)

The in-game radar picture is made from an editor screenshot: hide every layer except scene (F1),
liquids (F4) and ceilings; lights off; time 12:00; map properties: light texture
`Timegradient.tga`, object shadow intensity 20, terrain shadow intensity 40; raise `r_clipfar` to
99999 and fly far above the map; take a screenshot; restore `r_clipfar`. In an image program:
correct the perspective to the floor's borders, brightness +20, contrast +20, saturation -60,
scale to at most 210 x 150 keeping proportions, sharpen, centre on a black 210 x 150 canvas,
extend the canvas to 256 x 256 anchored top-left, save as **DXT1 DDS without alpha or mipmaps**
named like the map, next to the `.e4m`. Our editor should render this picture itself.

### What the original editor lacks (observed in the manual)

No undo or redo is mentioned anywhere; no multi-select or group placement beyond copy and paste
in scene mode; no search or thumbnails for prototypes; no model editing (text round trip only);
no road drawing helpers beyond polygon points; no live preview of lights; no test play inside the
editor; no packaging of a mod; the terrain texture is one imported picture, not paintable.
