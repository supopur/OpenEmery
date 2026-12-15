# Fire visuals in the game view: plan (draft for review)

Status: the first pass is built (docs/presentation.md "Fire", game view): openings found in the textures, glowing
windows, smoke from their tops, curved flames out of them, plume-shaped soot stains, vehicles from the cabin with a
pool and tyres. Still open: flame ribbons and puffing, flashover bursts at all openings of a room, interior lights,
rollover inside, stage-dependent smoke colour per fire type, a fixed `--fire-test window` scene. Replaces the earlier
stand-in. Today every fire is drawn as
vertical billboard flames rising from points on the object's surface. Char is drawn as round soot
patches.

## What is wrong now

- **No source.** A flame has no base: no bright, dense bed where the fuel burns and no glow
  inside the room. Tongues just appear on a wall.
- **No path.** Particles only rise straight up. Real flames come out of an opening, lean out and
  curl up along the facade. Here they shoot vertically out of the wall.
- **No openings.** The flames sit on random surface points. The building's windows, doors and
  roof edges are unknown, and fire comes out of those.
- **Char has no shape.** Round patches do not look like soot. Real soot is a plume-shaped stain
  above each opening.

## How a burning building looks (what to reproduce)

Sources: window-plume fire engineering (Law's method, EN 1991-1-2 Annex B) and photos of
facade fires. Numbers to be confirmed in docs/fire-research.md.

1. **Inside the room** the fire builds a hot smoke layer under the ceiling. The window glows
   orange and flickers. Grey smoke trickles from the top of the opening.
2. **Out of the opening.** Hot gas leaves through the upper part of the window, above the
   neutral plane, and cool air enters below. Flames therefore come out of the top half only.
   - They are about as wide as the window.
   - They leave horizontally, reaching about 2/3 of the window height outwards.
   - Then they **bend upwards** and lean against the wall above.
   - The flame tip reaches roughly 1 to 2 window heights above the lintel and grows with heat
     release per window width, (Q/W)^(2/3).
   - Wind pushes the plume sideways or flattens it against the wall.
3. **The flame body** has a bright yellow-white base where it leaves the opening. It turns
   orange, then red with black sooty tips. Tongues detach and "puff" upward at a regular rate:
   large fires puff slowly and small fires quickly (pool fires puff at about 1.5/√D Hz).
4. **Smoke** comes from the flame tips. It is thick black for furniture and plastics, rolls up
   the facade, then leaves it. The fire below lights it orange.
5. **Stages.** The look changes as the fire develops:
   - ignition: glow inside and a smoke trickle;
   - growth: flames licking out now and then;
   - flashover: all openings of the room flame at once;
   - fully developed: steady window plumes, then fire through the roof;
   - decay: lower flames, grey-white smoke, embers;
   - out: charred and smouldering.
6. **Soot stains** are tongue-shaped, starting at each window head and widening upwards. Frames
   go black, glass breaks, and the interior goes black.

## What the maintainer's reference photos show

Three photos (not in the repo): a brick building burning through its roof, a container fire
(training) and a high-rise with window plumes.

- **Most of the fire is inside, seen through the windows.** Whole panes glow orange-yellow,
  clipped by the window frame, with flames moving behind the glass. Only some windows have
  flames outside. This is the cheapest and most important look: a burning room is first of all
  a glowing window.
- **Flames that do come out are compact tongues from the top of the opening.** They lean up
  the facade (high-rise, dormers) and are about as wide as the window. They are not thin
  vertical streaks.
- **A big fire is one flame mass, not many sprites.** The roof and corner in the brick photo
  show layered sheets with a yellow-white core, orange edges and dark sooty pockets inside the
  flame. It rolls over edges and curls, with a sharp turbulent outline.
- **Rollover (container):** a sheet of flame runs along the ceiling towards the opening and
  curls up at its edge. Below it, separate tongues rise from a bright fuel bed with gaps
  between them, under a dark smoke layer.
- **Smoke is the biggest volume.** It is grey-brown to black and huge, comes from the
  windows' tops and the roof, hugs the facade, then leans away with the wind. In the high-rise
  photo almost everything visible is smoke and the flames are small bright accents.
- **Soot** blackens the facade above burning windows (high-rise).
- **Collapse:** a burst of sparks and embers and falling burning debris.
- **Water:** hose jets are arcs that break into mist.
- **Car (fourth photo):**
  - The fire sits inside the cabin. Flames pour out of the empty window openings and over the
    roof frame and curl upward, much taller than the car.
  - Burning fluid pools on the ground under the car and around a wheel: a low flame bed with
    small tongues. The tyre burns.
  - Thick black smoke billows straight up, several times the car's size.
  - Burnt panels are not black: paint burns off to grey-white, with rust-brown edges. The
    front still has its paint, because the fire spreads from the cabin forward.
  - The glass is gone.

  So burnt metal gets its own char look (pale grey-white, rust-brown edge), different from
  burnt wood and brick (black soot).

What this means for the plan: interior window glow (section 2, "Interior") moves to milestone
1, together with smoke from the top of the openings. Flame masses use the ribbon or sheet
rendering with dark pockets in the colour ramp. Smoke volume and darkness go up a lot.

## Plan

### 1. Fire sources and openings (data)

- **Source:** each prototype FireChild (`PosX/Y/Z`, radius, `Inhouse`) is a fire source,
  usually a room. The sim already lights children one after the other (`Burn()` lights the
  first and heat spreads to the others), so the spread between rooms comes from the sim.
- **Openings:** found once per building model when it loads, then cached.
  - Window and door faces come from the mesh: glass materials (alpha, or material and texture
    names) plus planar quads on the outer facade. Each opening records its centre, outward
    normal, width, height and sill height.
  - Roof edges and roof cells (up-facing faces at the top) are fallback vents for the late
    stage.
- **Linking:** each FireChild owns the openings of its room: those on the same floor (z band)
  within its radius. Fire is only ever drawn at an opening or vent of a burning source, never at
  random points. Objects with no openings (cars, trees, persons) get their own source types
  (section 5).

### 2. A fire base and a curved plume (rendering, all on the GPU)

New emitter kinds in `render::FireEffects`. They stay stateless, so per particle the cost is
unchanged.

- **Base (bed):** a dense, low, short-lived bright layer of flame along the top of the opening
  (or the fuel surface), plus an emissive glow card. This is "the source".
- **Path:** particles follow a curve instead of rising straight.
  - They start just inside the opening's top half, with velocity out along the facade normal.
  - Buoyancy accelerates them up, and drag slows the outward motion.
  - Past the projection depth, a weak pull back towards the wall plane makes the plume hug the
    facade. Wind bends it.
  - The emitter needs the wall plane (normal, offset) and the attraction strength. One more
    vec4 in `ParticleEmitterGpu`.
- **Flame ribbons instead of round billboards.** Each tongue is a camera-facing strip of N
  segments, built in the vertex shader from the same path function.
  - Width follows the plume: about the window width at the exit, narrowing at the tip.
  - A scrolling noise flow texture gives the licking and flicker.
  - Tongues detach in puffs at the puffing frequency.
  - This gives the coherent, curved flame coming out of a window. Billboards stay for embers
    and small fires.
- **Colour along the path:** yellow-white at the base, orange, red, then soot-black tips, with
  partial absorption so overlaps do not blow out to cream.
- **Smoke from the tips:** rolls up along the facade (the same wall pull, weaker), then lifts
  off and is carried by the wind. It is dark and lit from below by the fire.
- **Interior:**
  - The window glass becomes emissive and flickers orange while its room burns (per-instance
    or per-material flag).
  - A fire light sits inside the room, so the inner walls glow through the window.
  - Optional: a shader "broken glass" mask once the window fails.
- **Heat haze** above the plume tips (already exists, kept).

### 3. Growth from the sim's state

Per FireChild, the sim's intensity, smoke and events map to a stage, and the stage sets the
openings' look:

| Stage | Inside | Openings | Roof |
|---|---|---|---|
| ignition (intensity < 0.1) | glow, light smoke | smoke trickle from the top | — |
| growth (0.1–0.5) | bright | intermittent tongues, one opening first | — |
| flashover (event) | full | every opening of the room at once (burst) | — |
| fully developed (> 0.5) | full | steady plumes, height from Q/W | late: flames through the roof vents |
| decay (falling) | embers | low flames, grey-white smoke | smouldering |
| out | dark | smoke wisps for a while | — |

Strength is smoothed over about 1.5 s, so nothing pulses. A higher intensity changes plume
length and steadiness. It does not change the number of random flames.

### 4. Soot stains that follow the fire

- Char sources become **oriented stains** instead of spheres: one per opening (plane, width,
  height).
- The mesh shader evaluates the stain in the facade plane: the plume envelope, widening
  upwards from the window head, darkest at the head and fading with height, with faint vertical
  streaks. No blotch noise and no glowing cracks.
- Darkness grows with how long and how strongly that opening flamed, so it only shows where
  flames were.
- Frames and the opening's surround go black; roof stains around roof vents.

### 5. Other burning things

- **Cars:**
  - The source is the cabin (or the engine bay for an engine fire). The window openings of the
    car model are found the same way as a building's (glass faces).
  - Flames pour out of them and over the roof and curl upward, up to two to three times the
    car's height when it is fully involved.
  - A burning pool on the ground under the car, and burning tyres.
  - A thick black smoke column.
  - The char spreads from the source over the body as burnt paint: pale grey-white with
    rust-brown edges, not black. The glass disappears.
- **Trees:** flames climb the crown from the bottom up, with many short tongues and embers.
- **Persons:** flames on the body, not floating above it.
- **Pools (fuel):** a wide bed with puffing tongues.

### 6. How it gets checked

- A fixed test scene `--fire-test window`: one building with a lit room, fixed time and fixed
  camera, front and side views. Before/after images go in the session, not the repo.
- Each stage frozen (`--fire-test-stage growth|flashover|developed|decay`), so you review
  looks, not chance.
- Frame budget: particles and ribbons within the existing 24,576 (High) / 8,192 (Low) budget.
  The cost of `--benchmark` is measured on the freeplay map with 10 burning buildings.
- You review the moving result in the window yourself at each milestone. I run no screenshot
  loops beyond the fixed test scene.

## Milestones

1. **Openings + fire sources + glowing windows + smoke from the openings.**
   - Window detection from the mesh and room linking, with a debug view of what was found.
   - The windows of a burning room glow and flicker from inside.
   - Dark smoke pours from the tops of the openings and climbs the facade.
   - You check it on a few base and mod buildings.
2. **Base + curved plume** with billboards first: flames leave windows and curl up the facade.
3. **Flame ribbons + flow noise:** coherent tongues, puffing.
4. **Stages + interior glow + smoke along the facade.**
5. **Plume-shaped soot stains.**
6. Cars, trees, persons, pools.

## Questions for the maintainer

- How should it look compared with the original? EM4 draws sprite emitters at the fire
  children. Should we keep that spirit and make it better, or aim for realistic facade fires as
  described here?
- Are there mod buildings with known window or opening data (special children, emitter points
  in the prototypes) that we should prefer over detection from the mesh?
