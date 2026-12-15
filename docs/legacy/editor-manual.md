# What the official editor manual says

The publisher's *Emergency 4 – Editor Manual* (45 pages, English, for `Em4.exe -editor`)
describes what the map and prototype settings mean. It is the closest thing we have to a
specification from the original developers. The PDF is not in the repository (the
maintainer has a copy); this page records its facts in our own words. "Manual" below means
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
