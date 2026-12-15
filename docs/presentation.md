# Presentation: graphics and sound

Visuals are the project's second concern, after performance and stability
(decision D-013). The goal: completely re-imagined lighting, much better shadows
and better sound, from the original assets, without a large performance cost.
This is a later target, but the renderer and audio code are built now so that it
can be reached without a rewrite.

## What is built from the start

These cost little now and are expensive to retrofit:

- **Linear HDR pipeline.** Lighting is computed in linear space into a
  floating-point target; textures are decoded as sRGB; a tone-mapping pass
  produces the final image. Post effects plug in before tone mapping.
- **One lighting function, one light list.** Shaders get lights from a list
  (sun, ambient, later point and spot lights in clusters), not baked into each
  material. Adding shadows, more lights or new light types does not touch
  material code.
- **Material description, not legacy shaders.** Each legacy material (texture,
  `.v3o` `SRF` flags, prototype render flags) maps to a small material
  description: base color, alpha mode, specular/reflection strength, emissive.
  `.vsf` libraries are read only to learn what the original intended
  ([formats/vsf.md](formats/vsf.md)); we do not run them.
- **Render passes as a list** (shadow, opaque, transparent, post), so passes can
  be added and reordered without restructuring the renderer.
- **Quality settings** select features per pass, so weaker machines turn off
  effects instead of getting a different renderer.

## Lights

Design (D-083) for every light emitter: vehicles, street lamps, windows, traffic lights and
map objects, plus the reflective materials that answer to them. Nothing is drawn yet. Facts
about the original: [legacy/vehicle-lights.md](legacy/vehicle-lights.md). Today only the
switches exist: the light state (blue, head, brake, special, blinker, traffic, work,
searchlight) is in `sim::World::lights(id)`, set by scripts, and the renderer draws every map
in daylight.

### Requirements

- **Legacy look by default:** the four-corner radiation quad at its height, the hand-drawn lit
  polygons, coronas and the flash curve, with the original's blend math; reflective materials
  as the original shades them.
- **"Active at night":** lamps and windows switch on by themselves, vehicles put their
  headlights on.
- **A better look as a setting** (D-026): real light on the ground and nearby surfaces, also
  for vehicles without radiation, and reflective stripes and liveries that light up when a
  lamp points at them.
- **Looks right without real occlusion:** no lamp glows through a body, light from inside
  does not leak out, and outside light does not light interiors.
- **Extensions for new and modded vehicles:** several switchable flash patterns, optional
  flashing in step, real rotating beacons.
- **Very high frame rates with about 150 flashing vehicles on screen**, in a city at night.
  Flashing lights never cast shadows.

### Data

`codec::legacy` turns a prototype's `<lights>` and `AlphaReflection` into format-free types;
nothing outside the codec knows `flashfreq` or `lightvis`.

```cpp
namespace oe::model {
enum class LightGroup { Standard, Brake, Blue, Head, Special,
                        TrafficGreen, TrafficYellow, TrafficRed, BlinkerLeft, BlinkerRight };
enum class LightSchedule { Always, Night, RandomNight };   // "active at night"
struct Flash {             // level = s <= threshold ? 0 : (full ? 1 : s), s = sin(2π(rate t + phase))
    float rate_hz = 0;     // 0: steady. Legacy: flashfreq / 2
    float phase = 0;       // cycles, [0, 1). Legacy: fract(flashoffs / 2)
    float threshold = 0;   // ilimit
    bool full = true;      // capintensity
};
struct Corona { std::string texture; float size; };       // the light's colour does not tint it
struct LitPolygon { std::vector<Vec3> points; Rgba8 color; std::string texture; PolygonBlend blend; };
struct GroundGlow { std::array<Vec3, 4> corners; std::string texture; Rgba8 color; };
struct Light {
    std::uint32_t id; LightGroup group; LightSchedule schedule; std::uint8_t states; // burnstatus
    Vec3 position; Flash flash;
    std::optional<Corona> corona; std::vector<LitPolygon> polygons; std::optional<GroundGlow> glow;
};
struct LightSet {                       // one per prototype part; vehicles and everything else
    std::vector<Light> lights;
    std::vector<LightPattern> patterns; // extension
    std::vector<Beacon> beacons;        // extension
    bool flash_in_phase = false;        // extension
};
struct DayCycle { float night_from, night_to; };          // seconds since midnight, per map
// and on the prototype's materials: bool reflective_alpha (AlphaReflection)
}
```

The legacy rate unit and the meaning of `lightvis` on switched lights are not confirmed
([open questions](legacy/vehicle-lights.md#open-questions-for-the-maintainer)); the codec is
the one place that converts them.

**Sim.** Switches only; nothing flashes in the sim, and every change is a command.

- Per object: the groups switched on, **the tick each flashing group was switched on** (the
  pattern starts from its beginning, as in the original), single lights switched off
  (`GameObject::SetLightEnabled`) and, for the extension, the active patterns.
- Rules the game applies without a script: brake lights while slowing down, blinkers before a
  turn, headlights on at night for vehicles with a driver (which vehicles: working
  assumption).
- **Night** is `time of day` inside the map's `DayCycle`. The map loader derives the cycle
  from the time gradient (where its sunlit column crosses half brightness: 07:07 and 18:00
  for the common base gradient), a working assumption until the original's hours are known.
- The `Snapshot` carries the night flag and only the objects whose lights differ from the
  default. The map's light id lists are not applied (their meaning is unknown).
- A hidden or removed object has no lights.

**Schedules** are decided where lights are drawn, from the night flag: `Night` lights are on
then; `RandomNight` lights additionally pass a hash of (object id, light id, night number),
half of them lit (share unknown), so all clients agree and nothing is stored. A schedule
applies to `Standard` lights; the other groups follow their switch.

**Render (`render/lights`, GPU-free, unit-tested).** Per prototype, baked once at load and
kept on the GPU: a light record table (position, flash, group, schedule, colour, corona size
and texture layer), the lit polygons as one vertex buffer (each vertex names its light), the
radiation quads, and all corona textures in one 2D array.

- **Moving or switched objects** (vehicles, traffic lights): per frame, the transform, the
  mask of groups on, the switch-on times and the disabled lights of each visible object, and
  the list of (light, object) pairs to draw. Whether a light is lit at this instant is
  computed in the shaders; the CPU never evaluates a flash (the tests keep a CPU copy of the
  function).
- **Static lamps** (steady `Standard` lights of houses and map objects): merged at map load
  into world-space buffers per map chunk, one for polygons and one for quads. The night flag
  is a uniform and the random choice a per-vertex seed, so dusk costs nothing and a frame
  costs one draw per visible chunk. A removed or hidden object rebuilds its chunk.
- Flash time is sim time, so lights stop while the game is paused (as in the original):
  `now - switch-on time`, both modulo 1024 s, with rates rounded to
  1/1024 Hz, so the wrap is seamless and float precision holds.
- A flash never falls between two frames: the threshold used is
  `min(threshold, cos(π · rate · frame_time))`. This changes nothing at 60 fps and above
  for nearly all surveyed lights.

### Legacy drawing

| Part | Where | Blend and test |
|---|---|---|
| Lit polygons | MSAA scene pass, after opaque geometry | multiply, depth tested, depth bias, no depth or distance write |
| Radiation quads | single-sample pass after the scene, before particles | multiply, flat at their height, tested against the scene distance target (D-072) |
| Coronas | tone-mapping pass, after the frame and before the interface | additive in display space; one instanced draw; world-sized; visibility from a few taps of the distance target at the corona's centre, in the vertex shader, faded |
| Reflective materials | the mesh shader | add `alpha_spec.dds`, sphere-mapped, times the texture's alpha; alpha is not opacity there |

- **Night needs the time-of-day light:** surfaces are lit from the map's time gradient
  (by the sun-facing of the normal and the time), as the original does.
- **Colour math.** The original multiplies and adds 8-bit display values. A multiply
  `d·(1 + s)` there is, in linear light, a multiply by `(1 + s)^2.2`, so polygons and
  quads stay in the linear HDR frame (blend `DST_COLOR, ONE` with `(1 + s)^2.2 - 1`), smoke
  and haze cover them correctly, and several on one pixel compound as they did. Additive
  blending has no linear equivalent, so coronas go on after tone mapping. The tone curve
  still bends what saturates; step 1 compares with the original and, if lit polygons shift
  visibly, moves them after tone mapping as well.
- Fill: whole objects and chunks are culled (bounds grown by their glow quads), not light by
  light.

### Which side a light shows on

No ray tests and no shadows; cheap fakes instead, in both looks:

- **Coronas** are hidden where the scene is nearer than the lamp (the distance target, with a
  tolerance because lamps sit on or just inside the body). Each also gets an outward direction
  at bake time (from the object's middle to the lamp) and fades when seen from behind, so a
  rear lamp does not show through from the front. Lamps high up and central (roof bars,
  beacons) show all round.
- **Surface lights** (better look) light only the half space they face, so an outside lamp
  does not light the cabin through the panel behind it.
- **Interior lights** (cabins, rooms; marked in the sidecar) stay inside a box.
- The legacy radiation quads and lit polygons stay as the modder drew them.

### Better look (`lights: legacy | enhanced`)

Off by default. Coronas and lit polygons stay; radiation quads are replaced by (or added to)
surface lights, and coronas may also be drawn into the HDR frame so bloom can catch them.

- **Surface lights, merged per prototype at bake time:** lights of one group with the same
  flash within 1 m become one (colour from radiation or polygon colour, range and direction
  from the radiation quad, else 5 m and all round), at most 8 per vehicle. Vehicles without
  radiation get ground light this way.
- **Tiled forward:** screen tiles of 64 px, filled on the CPU, at most 32 lights per tile;
  the light loop in `lighting.glsl` reads the tile's list (D-014). Flash evaluated in the
  shader.
- **Distant path:** lights smaller than about 24 px on screen, and tile overflow, are
  splatted into a quarter-resolution light buffer instead.
- **Static lamps** are baked into a top-down light texture of the map (about 0.5 m per texel,
  with a height falloff) that `lighting.glsl` samples: no cost per lamp. If walls look wrong,
  they go into the tile lists, binned once.
- **Retroreflection:** masked areas light up in the same light loop, so no pass and no light
  is added: `mask · mix(texture colour, white, 0.3) · light colour · level · attenuation ·
  facing · beam · gain`, where `facing` is how much the surface faces the lamp and `beam` the
  cone of a directed lamp (headlights). The texture's colour keeps blue and yellow stripes
  blue and yellow under headlights; the bit of white lets them answer a blue lamp too. It is
  fake on purpose (no dependence on the camera), so stripes show from the game's high view
  whenever a lamp points at them: headlights, blue lights, street lamps, flashes. The gain is
  high enough that stripes are the brightest thing on a dark vehicle at night, about a quarter
  of that by day. Baked street lamps feed it through the light texture, without a direction.
- No shadows from flashing lights. Shadows of steady local lights, if ever, follow the
  cached design of [shadows.md](shadows.md).

**Where the mask comes from:** only the original's way, the alpha of the diffuse textures of a
prototype flagged `AlphaReflection`. Each attached part (doors, superstructures) is its own
prototype with its own flag. A livery without such an alpha channel does not reflect, and no
mask is guessed (maintainer). The target mods' liveries carry none (flag on 1 BFERF and 3 KH
vehicle prototypes); new liveries made with it also shine in the original.

### Patterns, sync and rotating beacons (extension)

A file next to the prototype, `<name>.oelights.toml` (native format, D-006); the original
game never reads it, and the `.e4p` stays untouched.

```toml
flash_in_phase = true           # all vehicles with the same pattern flash together

[[pattern]]                     # "stage 1", "stage 3", "traffic advisor", ...
name = "stage 1"
default = true                  # what the blue light switch turns on
step_ms = 40
[[pattern.track]]
lights = [26, 27]               # legacy light ids
steps = "x.x............."      # up to 64 steps
[[pattern.track]]
lights = [30, 31]
steps = "........x.x....."

[[beacon]]
group = "blue"
position = [-17.0, 0.0, 72.0]   # prototype units
color = "#2050ff"
rpm = 120
beams = 2                       # evenly spaced
beam_width = 35.0               # degrees
range = 600.0                   # units
replaces = [26, 27, 30, 31]     # legacy light ids hidden while this beacon is shown
```

- Several patterns can be on at once; a light is lit if any active track lights it, and a
  light named by an active pattern ignores its legacy flash. Without a sidecar a vehicle has
  only its legacy flash.
- Without `flash_in_phase` each vehicle starts its pattern when switched on. With it they
  all use one clock.
- Cost: a table of step bit masks per prototype and up to 4 active patterns per vehicle,
  evaluated in the same shaders.
- The corona of a beacon brightens as a beam sweeps past the eye; the beam lights the
  surroundings as a rotating spot in the tile lists, in both looks. A setting turns rotating
  beacons off, which shows the replaced legacy lights again. Old faked multi-corona beacons
  are never converted.
- Choosing patterns needs buttons in the interface and script functions (`OE` namespace).

### GPU budget (estimate, not measured)

The five reference vehicles average 25 coronas, 126 lit polygons (680 vertices) and 7
radiation quads. Flashing lights are lit 5–25 % of the time.

| 150 vehicles | Coronas | Lit polygons / vertices | Radiation quads |
|---|---|---|---|
| Reference mix | 3,700 | 19,000 / 100k | 1,100 |
| Worst case (all the five-corona BFERF vehicle) | 9,500 | 35,000 / 180k | 2,300 |

- **Coronas:** one draw, under 60k vertices; 8 px across with all 150 vehicles in view, so
  fill is negligible. Under 0.1 ms.
- **Lit polygons:** about 65k triangles for the mix, one instanced draw per prototype in
  view. About 0.2 ms.
- **Radiation:** fill decides. A median box (22 m²) is about 6,000 px with all vehicles in
  view and 160,000 px close up (where only about 10 vehicles fit): up to 3 screens of
  single-sample blending at 1440p, about 0.3–0.8 ms. MSAA would multiply that, hence the
  single-sample pass.
- **City at night** (the three `freeplay` maps): 900–1,200 static lamp quads, 1,600–3,200
  static polygons on night lamps and windows and up to 200 night coronas. Chunk draws, no
  CPU work, under 2 MB; about 0.5 ms at the widest view.
- **Retroreflection:** a few instructions per light on the few pixels of flagged materials:
  about 0.1 ms.
- **Buffers:** under 10 MB baked for all of KH or BFERF; under 100 kB uploaded per frame.
  The enhanced static light texture adds about 16 MB.
- **Targets** (1440p, GTX 1070): legacy lights ≤ 1 ms GPU and ≤ 0.2 ms CPU, plus ≤ 0.5 ms
  for a night city; enhanced ≤ 2.5 ms GPU in all; no heap allocations per frame, and the
  stress scene within the frame rate targets of [performance.md](performance.md).

### Benchmark plan

`oe-viewer --benchmark <s> --offscreen --light-stress 150 --time-of-day 23:00
--lights off|legacy|enhanced <map>`:

- 150 vehicles in a grid, cycling through the
  [reference vehicles](legacy/vehicle-lights.md#reference-vehicles) (BFERF and KH mounted;
  only the base ones without them), with blue, head, special and blinkers on, and persons
  with reflective clothing among them. `--light-worst` uses only the five-corona vehicle.
- Two camera phases: the whole grid on screen, then close along one row. The flash clock
  follows the frame number, so runs are comparable.
- The same map without the stress vehicles measures the night city alone, at noon and 23:00.
- Report: GPU time per frame for each setting and the difference to `off`, CPU time of the
  light lists, draws, coronas, polygons and quads submitted, allocations. Numbers go into
  [performance.md](performance.md).
- Screenshots: each reference vehicle with `--time <ms>` driving the flash clock, at two
  instants a quarter second apart, compared with screenshots from the original.

### Steps

Each is its own session, in this order.

1. **Legacy vehicle lights.** `model` light types; `codec::legacy` reader (binary and XML,
   counts checked against the survey); sim switches with switch-on times, per-light switch,
   `SetLightEnabled`, brake lights and blinkers from driving, lights in the `Snapshot`;
   `render/lights` with tests; the three drawing passes; viewer keys to switch blue lights,
   headlights and blinkers of the selection. Done when the reference vehicles look like the
   original in screenshots (the maintainer compares) and `--benchmark` on a freeplay map
   shows no allocations.
2. **Night and surroundings.** Time-of-day light from the gradient, `DayCycle` and
   schedules, headlights at night, static lamps and windows baked per chunk, traffic and
   other switched lights of objects, legacy reflective materials. Done when a night map looks
   like the original in screenshots.
3. **150 vehicles.** `--light-stress`, the benchmark above on the Windows and Mac machines,
   optimisation until the targets hold, without visible change to earlier screenshots.
4. **Better look.** Surface lights with their facing, tiles, distant path, baked static light,
   retroreflection, `lights: enhanced`, its benchmark.
5. **Extensions.** The sidecar format (a TOML parser is a new dependency: its own
   decision), patterns and their switching, flashing in step, rotating beacons, a short page
   for modders.

## Later: the visual target

- Lighting: physically based shading approximated from legacy materials, sun and
  sky with a day-night cycle driven by the maps' time-gradient textures, many
  dynamic lights (vehicle lights, sirens, fire, street lamps) through clustered
  shading.
- Shadows: sun shadows are built (a run-time cache of static shadows plus a
  per-frame layer for moving things, soft filtering, Off/Low/High; see
  [shadows.md](shadows.md), D-016). Later: shadows from local lights where it
  matters (fire, headlights).
- Ambient occlusion, bloom, fog, anti-aliasing, anisotropic filtering.
- Water: built (D-030): the original's liquid textures, scrolled as the original
  scrolls them, under animated waves, Fresnel with a sky reflection, the sun's
  highlight, sun shadows, and color and transparency by the water's depth (read
  from the terrain's heights), Off/Low/High. Later: reflections of the scene (SSR
  or planar) and refraction as higher quality levels, a real sky to reflect.
- Decals and detail polygons: built (D-031), batched by texture, blended (decals,
  lit and shadowed) or multiplied (detail polygons, as the original), pulled
  towards the camera by a fraction of their distance so they never fight the
  surface under them.
- GPU particles: built for fire, smoke and water spray (see "Fire" below). Later:
  rain, dust, vehicle exhaust on the same emitters.
- A **classic** mode that keeps the original look (mod authors tuned colors to
  it) and a **modern** mode with the features above.
- Optional HD replacement packs through the native formats; never shipped by us.

Each feature has a performance budget and a quality switch; see
[performance.md](performance.md).

## In-game interface

Built (D-078): `oe-viewer --sim` draws the original's HUD from the game's (or mod's)
`UI/Game/` dialogs, pictures, bitmap fonts and text tables
([formats/ui-xml.md](formats/ui-xml.md)):

- **Navigator** (bottom left): service tabs open the **vehicle list** above it (one row
  per unit of `Units/`, with its picture, price and count; a click buys the unit, which
  comes in at the map's entry point), game speed pause/1×/2×/4× (also keypad 0–3) set
  the sim's tick rate, money, time of day and casualties, groups 1–6 (`btnGroup` or
  Ctrl+number stores the selection, a number selects it), the **command grid** (the
  selection's commands, each button with its normal, over, pressed and disabled
  picture; the picked one shows pressed) and the equipment row below it. Scripts hide,
  open, disable and make its buttons and vehicle rows blink.
- **Command cursor:** with a command picked or a default under the pointer, the
  command's cursor picture (`UI/Game/Icons/Cursor/`) replaces the system pointer over
  the world.
- **Info bar** (bottom, right of the navigator): the selected unit's portrait, name and
  health bar; the status line adds the command under the pointer ("FWM - Move"). Its
  second box shows the casualty under the pointer: a scrolling EKG and life bar, a flat
  line for the dead, the repair picture for a damaged vehicle.
- **Minimap** (top right): the map's minimap picture with symbols for units by service,
  casualties, people and fires, four layer switches, the camera's view frame, click or
  drag to move the camera, three saved camera positions (click saves, then restores,
  right click deletes).
- **Messages panel** (top): starts collapsed to its message line.
- Every panel collapses with its tab. The layout scales evenly with the window; clicks on
  the HUD never reach the world.

Options: `--no-hud`, `--select <object name>` (select a unit at start, e.g. for
screenshots), `--hud-open fire|police|ambulance|technical|messages`. Tooltips are known
(`Hud::tooltip`) but not drawn yet. Cost: about 0.1 ms CPU per frame, 62 draws
([performance.md](performance.md)).

## Fire

Built (D-070 to D-075; input and ownership in [fire.md](fire.md)). Graphics and sound
read one device-free `model::FireFrame`: fire emitters (position, radius, intensity,
smoke, type), agent streams and events, plus a burn amount per instance.

- **Particles** (`render::FireEffects`, `particles.vert`/`.frag`): flames, smoke,
  embers, sparks, glow, heat haze, scorch marks, water and powder jets, steam, and
  bursts for explosions, collapses and flashovers. Stateless, computed in the vertex
  shader, all in one draw; a fixed budget (24,576 High, 8,192 Low) with level of detail
  by screen size. Soft where they meet surfaces, from the scene's distance target.
  Flames map per-pixel temperature and turbulent filaments through a core-to-tip colour
  ramp with partial optical absorption (`flame_absorption`) so overlapping sheets hold
  rich orange/red tones without blowing out to pale cream.
- **Smoke** is lit per pixel by the sun (256×256 billow heightfield normals + cavity
  shading in `SmokeA`/`SmokeB`, brighter when looking towards the sun through it),
  the sky and its own fire from below. Its colour, start height and density follow the
  fire type: black soot rolling straight out of plastics and fuels, charcoal-to-grey-brown
  for wood, light tan-grey for vegetation, dense white oxide for metal, white steam
  where water hits.
- **Fire light:** up to 8 flickering lights (4 on Low) in the light list, fires close
  together merged; explosions flash.
- **Char:** `--fire-demo` chars burning objects in blotches that grow with their burn amount, with
  thin glowing cracks and a glowing front while hot (mesh shader, no extra draws). The game
  view draws soot where the fire was instead (below).
- **Heat haze** distorts the image above flames (High).
- **Extinguishing agents** (D-076) look and sound as their table entry says
  (`render::AgentLook`, `audio::FireSoundSet::agents`): a water jet or a wide spray
  with white steam over fire, a foam jet that leaves a white blanket on surfaces for
  minutes, a hanging white powder cloud, a cold CO2 cloud that vanishes quickly. Water
  is the default (old mods use only water). Reactions the logic raises: a flare-up
  (water on burning fat or fuel) and an arc (water on live equipment).
- **Fire types** look different through `render::FireLook`, a table of numbers
  (colours, brightness, flame height, smoke colour, opacity, rise, embers, sparks,
  light colour, flicker), so research values replace numbers, not code.
- `oe-viewer --fire off|low|high`; `--fire-demo <n>` lights n fires on a map; `--fire-test <type|all>`
  lights one fire of the given type (or all 7 in a row) on open ground at the camera
  target with fixed time for repeatable shots (`--fire-test-agent`, `--fire-test-event`
  exercise agents and events); keys X (set the object at the cursor burning, again: put it out),
  M (next fire type), C (explosion), U (hose on the fire at the cursor; again: spray, foam,
  powder, CO2, off). `OE_FIRE_DEMO_AGENTS=1` starts the demo with every agent in use and the
  demo's stand-in reactions (water on fuel fires flares up, on electrical fires arcs).
- **Sound** (`audio::FireSounds`): crackle and roar loops per cluster of fires, mixed
  by size and fire type; the loudest 10 clusters heard; heard to about 70 m
  (3,500 units); explosions, collapses and flashovers delayed by the speed of sound;
  hoses, monitors and extinguishers at the nozzle with a hiss on the fire. The viewer
  plays the original files ([formats/fire-sounds.md](formats/fire-sounds.md));
  synthesized stand-ins fill gaps.

**In the game view (`oe-viewer --sim`)** the same effects draw the simulation's fire: `sim::write_fire_frame`
(`src/sim/src/fire_frame.cpp`) turns a snapshot into a `model::FireFrame` (fire emitters and categories to fire
types, `Snapshot::agent_jets` to agent streams, numbered `recent_fire_events` to explosions, collapses, flashovers
and flare-ups, each drawn once), `FireDemo::update_from_frame` and `audio::FireSounds` consume it, and
`apps/oe-viewer/sim_fire.cpp` places them on the burning objects and draws their damage. There is no second
path. What is drawn: burning rooms behind glowing windows with smoke and flames out of them, flames and smoke on
everything else that burns (trees, vehicles, persons, map fires); hand-line, cannon and ladder-cannon jets, with steam
where they hit fire; cooling jets; explosions (including BLEVEs, which arrive as `Exploded`), collapses, flashovers,
flare-ups and molotov fire; soot and burnt paint; fire sounds with `--audio`.

The sim's fires are a thermal model, not a picture: a burning house is a few fires (its prototype's fire points, one
per room), each some 600 units wide, inside the building, and a car's strength creeps from 0 to 0.07 over a minute.
Drawn as they are they were giant flames hanging in the air, pulsing as their strength changed. So `SimFire::anchor`
draws what such a fire looks like from outside (the maintainer's reference photos, [fire-visual-plan.md](fire-visual-plan.md)):
- **Openings.** The original's buildings have no glass: windows are painted into the facade texture.
  `apps/oe-viewer/fire_openings.cpp` finds them once per burning object: regions of dark, neutral or cool texels
  (at most 256 px per texture), roughly filled rectangles, not thin lines, not more than 40% of the texture, and set in
  a clearly lighter ring; each is found on the model's near-vertical triangles through their texture coordinates,
  which gives its centre, outward normal and size. Freeplay's office blocks give 42 and 143 openings. A row of
  windows joined by dark frames is one long opening (or is missed when it is too long); dark facade parts that are not
  glass (air conditioners) can pass.
- **A room fire reaches the openings around its fire point**, nearest first (heights count 1.6 times, so it spreads
  along its floor), farther ones as it grows: `heat = clamp((1.25 sqrt(strength) - distance / reach) * 2.5, 0, 1)` with
  reach `max(1.1 size, 350)`. An opening's glass glows and flickers from the fire inside from the start (mesh shader:
  rolling noise, brighter under the lintel, most on dark glass; `render::FireVent`, 64 per frame); dark smoke pours
  from its top, grey while the room smoulders, black once it burns; from heat 0.22 flames leave through its upper
  part.
- **Curved flames out of a window** (`FireEffects::add_vent`, `ParticleEmitterGpu::wall`): particles spawn along the
  opening's width, leave outwards, are bent up by buoyancy and pulled back towards the wall with drag (closed-form
  motion), never pass behind the wall's plane, and lean along their motion. Scaled by the opening's height after
  Law's window plumes: they project about half the opening height and reach one to two heights above the lintel.
  Few large overlapping tongues make one flame body. Late (strength above 0.7) the roof above the room burns through.
- **Soot follows the flames.** Each opening that flamed takes a plume-shaped stain on the facade above it, from the
  lintel up, widening upwards, darkest at the head, and the opening itself goes black: it grows over 25 s of full
  flames and stays.
- **Vehicles** burn from the cabin: a tall flame mass over it (sooty plastic flames, black smoke), flames out of any
  openings found, and from half strength burning fuel under it and four burning tyres. Its paint burns off around the
  fire point to pale grey with a rust-brown edge (instances switched on with `burn` 0.5; buildings and the rest use 1:
  black soot).
- **Everything else** (trees, persons, objects without openings) shows `ceil(size / 40)` small flames (at most 40, 40
  to 70 units wide) on its own surface around the fire point, spreading outwards in a fixed order, with a soft soot
  patch around the fire point (`render::CharSource`, 32 per frame).
- **Bases only on the burning object.** Nothing is drawn for an object whose model has not loaded; fires the map
  placed without an object are drawn where the map says.
- **No pulsing.** The strength is smoothed (about 1.5 s); looks follow its square root.

Not drawn yet: arcs (water on live equipment: the sim raises no event), air drops (one tick, no jet), a model swap
for fully burnt objects (only char), the aim of a ladder cannon (it sprays along the base heading),
`IsWaterCannonActive` (an unimplemented script stub), smoke from persons and ignition progress (only the `P`
overlay), flashover and flare-up events at an emitter's raw sim position (they are not snapped to the object),
events older than the last 64 or missed by a frame slower than that. `oe-viewer --sim` keys: `N` sets the object
under the cursor burning, `C` explodes at the cursor, `P` toggles the debug overlay (off by default), `--fire-demo
<n>` sets the n houses nearest the camera on fire through the sim, `--sim-speed <x>` runs the sim faster; `--input`
scripts have `key <letter>` and `command <name>`.

Later: a shadow from the strongest fire light (High); the original's emitter effects
([formats/emitters.md](formats/emitters.md)) and smut patches ([formats/smu.md](formats/smu.md))
for mods that define their own; fire children's positions from prototypes.

## Sound

Built (D-020, `src/audio`):

- The mixer runs on the audio device's thread (SDL3 audio out through `drivers`),
  fed by a lock-free command queue; it never allocates or waits. Music streams from
  Ogg on a streaming thread.
- Original `.wav`/`.ogg` assets as they are ([formats/audio.md](formats/audio.md)),
  resampled with 4-point Hermite interpolation to 48 kHz (the original mixed at 22 kHz).
- Positional sound: distance attenuation, equal-power panning, Doppler from
  velocities (sirens passing by), a spread control for sounds that surround the
  listener, and map ambience as areas that you hear from inside or from their edge.
- Many voices: 1,024 playing, the 64 most important (priority, then loudness) mixed,
  the rest virtual at almost no cost. A peak limiter keeps a loud scene from clipping.
- Volume buses as in the original's settings: effects, ambience, music, voice, interface.

Later:

- Reverb by environment (street, inside buildings) and occlusion by buildings,
  per voice and per bus, without changing the voice model.
- Music by intensity from `soundtracks.xml` (`SetMusicLevel`, crossfades).
- The script API (`Audio::PlaySample3D`, `AttachSound`, …) on top of the engine.
