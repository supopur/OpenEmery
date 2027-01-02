# Presentation: graphics and sound

Visuals are the project's second concern, after performance and stability
(decision D-013). The goal: completely re-imagined lighting, much better shadows
and better sound, from the original assets, without a large performance cost.
This is a later target, but the renderer and audio code are built now so that it
can be reached without a rewrite.

## Where to find rendering code

In `src/drivers/src`, `sdl_gpu_renderer.cpp` owns device lifetime and frame submission.
The backend declaration is private to the driver in `sdl_gpu_renderer.hpp`.
`gpu_input.cpp` handles platform input and file dialogs. `gpu_pipelines.cpp` builds
pipelines and render targets. `gpu_uploads.cpp` handles transfer buffers and meshes,
and `gpu_textures.cpp` manages texture residency. Scene, ground, shadow and particle
passes live in `gpu_scene.cpp`, `gpu_ground.cpp`, `gpu_shadows.cpp` and `gpu_particles.cpp`.

Run `python3 -I tools/compile_shaders.py` after shader changes and check in both
outputs. `shaders.generated.hpp` declares the descriptors and native query arrays.
`shaders.generated.cpp` defines the embedded SPIR-V and Metal code once in
`oe_drivers`. A normal build needs neither shader compiler.

In `apps/oe-viewer`, `viewer_options.cpp` parses the command line and
`viewer_benchmark.cpp` drives benchmark cameras and reports frame statistics.
`main.cpp` runs the scene and map transitions. `sim_overlays.cpp` draws routes,
selection markers and other players' cameras. `sim_animation.cpp` poses people
and attached equipment from snapshots. `sim_picking.cpp` handles hit tests and selection.

## What is built from the start

These cost little now and are expensive to retrofit:

- **Linear HDR pipeline.** Lighting is computed in linear space into a
  floating-point target; textures are decoded as sRGB; a tone-mapping pass
  produces the final image. Post effects plug in before tone mapping.
- **One lighting function, one light list.** Shaders get lights from a list
  (sun, ambient, later point and spot lights in clusters), not written into each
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

### Surface shaders: plain, photographic and full sets

The mesh, water and detail fragment shaders are compiled three times (`PLAIN` in `tools/compile_shaders.py`):
plain (`OE_PLAIN`: no ray tracing or material maps, classic style), the same in the photographic style
(`OE_PHOTO` too) and full. `mesh.frag` also has a dry build of the first two (`OE_DRY`). The renderer
(`surfaces_for`) draws the whole frame with the full set only while ray tracing or mod shaders need it. Material maps
and editor materials choose it **per draw** (`DrawItem::full`, `draw_items` in runs): one mapped mesh no longer makes
every other one slower. The pipelines of a set are made when a frame first asks for it. A uniform branch is not enough: with the
features off, the full set cost 14 % (day) to 19 % (wet night) more frame time on a GTX 1070 (2026-12-25),
and it cannot use the foliage pre-pass or the dry build, which made the photographic style 2.3 times as
slow as it is now ([performance.md](performance.md) "Scene style and colour presets"). New code of an
optional feature in these shaders goes behind `OE_PLAIN` too.

### Uniform blocks: at most 4096 bytes

SDL_GPU's Vulkan backend (3.4.16, `MAX_UBO_SECTION_SIZE`) binds only the first 4096
bytes of a uniform block, although a longer push is accepted. Reads past that return zero
on NVIDIA (undefined in general). Metal has no such limit, so a block that grew too long
looks right on macOS and is broken on Windows and Linux, with no error from SDL.

This happened to `Lighting`, which grew to 5712 bytes: `daylight`, the view axes, the light
grid, the lamp map and the hero lights all lay past byte 4096. On Vulkan every surface lit
by time of day was black, and fixed lamps, dynamic lamps and searchlights never showed.
The fire's two arrays now have their own block, `FireShapes` (`mesh_fragment.glsl`,
fragment slot 3, exactly 4096 bytes).

`tools/compile_shaders.py` rejects a larger block. A block that must grow is split (an
SDL_GPU stage has 4 uniform slots; `water.frag` uses all four) or becomes a storage buffer.

## Graphics settings

Built (docs/graphics-plan.md stage 0a, D-120): `render::GraphicsSettings`
(`src/render/include/oe/render/graphics_settings.hpp`) is the one struct that holds every graphics
switch: MSAA samples and SMAA, sun shadows, light shadows and emergency-lamp shadows, beacons,
bloom, fog light, wet roads, the sky, water, fire quality and budgets, lit night windows, combat effects ("Combat": blood, bullet holes, muzzle lights and their
counts), and the target
highlight (D-131, an interface aid kept here so it is saved with the rest). One sub-struct per
effect; a stage adds its fields to its own sub-struct **and one line to `visit_graphics_fields`**
in the header, which saving, "Custom", clamping and the debug HUD's panel all read.

- **Tiers.** Low draws at 0.75 of the resolution ("Render scale") and uses SMAA alone (`msaa_samples` 1), Low sun shadows, no light shadows,
  Low water and fire, no screen-space reflections and cheaper bloom and fog. Medium requests
  2× MSAA, High (the default) 4× and Ultra 8×. Ultra also enables shadows for all eligible
  emergency lamps, a finer fog pass and bigger fire budgets. `GraphicsSettings::for_tier`
  in `graphics_settings.cpp` defines the presets. The menus use `with_tier` to preserve the
  scene style, mod shader preference, look files setting and ray tracing options.
  `is_custom()` compares the remaining fields with the last tier applied.
- **Client-only.** Saved per user, never in maps or mods, never replicated (D-093). Weather values
  (how wet, how foggy) are not settings: `--wet` and `--fog` stay amounts of the weather, and the
  settings only switch the effects that show them.
- **The file** `graphics.toml` lives in the user's preference folder
  `SDL_GetPrefPath("OpenEmery", "graphics")`, shared by `oe-viewer` and `oe-editor` (the path lookup
  is the program's; `render` only reads and writes a path). TOML through `codec/native`'s canonical
  writer (`oe_render` links `oe::codec` privately for it): `schema = 1`, `kind = "graphics"`,
  `tier`, then one table per sub-struct with every field. Reading starts from the file's tier, so
  keys the file lacks keep the tier's value; unknown keys are ignored; a value of the wrong type is
  left out, a number out of range is clamped and the sample count snaps to 1, 2, 4 or 8, each with a
  warning. Only bad TOML, another kind of file or a newer schema is an error, and then the program
  uses the defaults. Saving goes through a temporary file.
- **`oe-viewer`.** `--graphics low|medium|high|ultra|saved` picks the tier. A window you play in
  (no `--screenshot`, `--benchmark` or `--offscreen`) starts from the saved file, else from High;
  screenshots and benchmarks start from High so that pictures and numbers compare, unless
  `--graphics saved`. The single-field flags (`--msaa`, `--render-scale`, `--shadows`, `--water`, `--sky`, `--fire`,
  `--bloom`, `--light-shadows`, `--emergency-shadows`, `--beacons`) are applied on top of the tier,
  whatever their order on the command line. `main.cpp` copies the settings to the scene, the lights
  and the fire effects at the start of every frame, so a flag, the **View/Graphics** panel and a
  loaded file all take one path. What the debug HUD changes in the scene (shadows, water) is written back into the settings.
- **Live changes in F12.** **View → Graphics** applies the preset and MSAA controls on
  the next frame. The panel shows the active sample count and any higher request the GPU
  could not support. Save writes the request for future sessions. A switch may briefly
  pause drawing while the driver compiles pipelines. `SdlGpuRenderer::set_msaa_samples`
  builds replacement mesh and light polygon pipelines, depth buffers and multisampled
  colour targets before releasing the old ones. Failure keeps the previous set. Resolved
  images, shadow caches, uploaded assets and the simulation stay in place.
  F12 → **Lights → Better look** toggles enhanced and legacy lighting independently during play.
  See the [BFERF measurements](performance.md#bferf-graphics-presets).
- **`oe-editor`.** Reads the saved file at start (not with `--hidden` or `--config-dir`): its MSAA
  samples, mesh detail, sun shadows, water, bloom, fog light and wet roads. It has no panel for it; change them
  in the viewer.

## Viewer camera on maps

For map views, `--camera x,y,0,yaw,pitch,distance` targets the terrain at X/Y.
A nonzero Z sets an explicit world height. Panning, minimap jumps and task or callout
jumps sample the terrain again. F12 → View → Camera → Focus ground recentres the
pivot vertically without changing X/Y. Map zoom goes down to one world unit,
subject to the debug zoom limits and any scripted camera height restrictions.
At AUBMP freeplay (−4220.4, −9232.1) the ground is at Z −782. Orbiting Z 0 there
would leave the camera far above the road even at the smallest distance.

### Picking and streamed objects

The viewer shares one terrain hit and one unit hit pass between cursor actions in a
frame. Scenery is grouped into 1600-unit cells with bounds covering the full extent of
each member. The exact ray test only visits boxes in intersected cells. When a script
turns a placed object, its model, pick bounds and attached lights follow the replicated
transform. Its cell expands conservatively to keep overhangs pickable.

The viewer compares sorted spawn lists only when the backing list changes. Departing
traffic releases its placement slot before new units arrive. Only map scenery contributes
to the persistent hidden-object set and its lamp updates.

## Mesh detail and map overview

The renderer builds up to six simpler versions of a model on the loader threads (`render::build_mesh_lods`,
D-157, D-158): vertex clusters on grids of 256, 128, 64, 32, 12 and 6 cells along the longest side, so a
cluster stays about one or two pixels. A solid surface takes collapsed edges instead (`mesh_simplify.hpp`,
quadric error) where they leave fewer triangles. A version is kept only if it saves enough; a missing one
falls back to the finer. Before that, identical vertices are merged and triangles put in vertex-cache order
(`mesh_order.hpp`). Rewritten vertex buffers, water and blended overlays keep their geometry.

- **Solid surfaces**: the corners of a cluster move to one of them. Each face keeps its own texture
  coordinates and normal (a new vertex where they differ), so textures do not smear.
- **Skinned models** (people, vehicles with bones): corners on different bones never merge, and no
  vertices are added.
- **Foliage** keeps 100, 50, 25, 12, 6 and 4 % of its leaf cards, enlarged to cover the same area.
  Clustering would eat the cards. Foliage is an alpha-tested surface of at least 64 loose pieces
  (faces that touch count as one piece) of at most 16 triangles and 30 % of the model's size, which make
  up at least 70 % of its triangles; larger pieces (trunks) stay. Vehicles are alpha-tested too
  and made of loose faces, but those touch.

The projected diameter of the bounding sphere picks the level **for each instance**
(`render::split_by_lod`), in scene pixels: up to half of *coarse*, *coarse*, *medium*, twice, four
and eight times *medium*; the full model above. Objects under *smallest* are not drawn (people always are).

| Preset | Coarse up to | Medium up to | Cards up to | Smallest |
|---|---:|---:|---:|---:|
| Low | 64 | 128 | 48 | 4 |
| Medium | 40 | 80 | 32 | 3 |
| High | 24 | 48 | 24 | 2 |
| Ultra | 16 | 32 | 16 | 1 |

For views of a large map from high up (D-167):

- **Ground** (`terrain_lod.hpp`): a terrain chunk's levels halve its triangles where the ground is flat enough
  (about half a pixel of error); skirts hide the gap to a neighbour of another level. Paving and decals
  on the ground get levels the same way.
- **Picture cards** (`object_cards.hpp`): a small object is drawn as five quads with 32-pixel pictures of
  its sides and top, made on the loader threads. Not for skinned models.
- **Crowds** (`crowd_thresholds`): with more than 10,000 instances in view the pixel limits grow with the
  count, to at most 2.5 times (the smallest size to 1.5 times). Usual views keep the tier's values.

These are tier defaults. The viewer, game and editor read `coarse_px`, `medium_px`, `card_px` and `cull_px`
from `[mesh_detail]`. Medium cannot fall below coarse. Depth, shading and target tint share the
choice; dynamic shadows use the level of the model's largest instance. Cached static sun shadows stay
independent of the camera. Picking still uses the original model. F12 → View → Render shows a level's
tint, forces one and counts the instances of each.

### Alpha-tested surfaces

Most materials that mods mark as alpha-tested have a texture without holes: in BFERF half of all
alpha-tested triangles. The loader draws those as opaque (`render::has_cutouts`, `Material::matte`
keeps their look: no puddles, no guessed reflections). What does have holes is tested once, in the depth
pre-pass (`prepass_alpha.frag`, a texture read and nothing else); the lighting then runs once per
pixel with an equal-depth test, as for solid surfaces. Before, every leaf card in front of another
paid for the whole lighting shader.

The loader and mod bake share [the rules for invisible attachments and lightbar
covers](formats/v3o.md#surface-opacity). A mixed surface gets a separate glass draw for the translucent
triangles so the housing can still write depth and cast shadows. Both draws share the
texture and point to the same material slot in the editor.

### Animation only where it shows

`render::ViewCut` says how large an object looks, 0 out of view (with a margin of 800 units for its
shadow). It changes the picture only, never the simulation (`sim_view.cpp`):

| Looks like | Skeletons | Wheels | Doors and script animations |
|---|---|---|---|
| out of view | not posed | not turned | not moved |
| under 10 px | 10 times a second | not turned | moved |
| 10 to 20 px | 20 times a second | not turned | moved |
| 20 to 40 px | 40 times a second | not turned | moved |
| 40 px and more | every frame | turned | moved |

### Smooth object animations

Morph clips of objects are sampled finely enough not to jerk (`render::morph_pose_sample`): a one-shot
clip in steps of at most 8 ms (30 to 4000 steps), a looping one in steps of about 16 ms (60 to 600).
Positions and normals are both blended between the two nearest keys.

An object's script animation also drives matching clips on its enabled children,
including named ones. Named doors and other independent attachments keep their own
timelines. AUBMP's roll-off trucks illustrate why this distinction matters. The
sliding frame and the selected container both carry `wlf_ab` and `wlf_auf` clips.
After ten seconds of unloading the script hides the container child and creates
a separate vehicle 379.26 units behind the truck. On pickup it enables the child
again in the lowered pose. The viewer uses the current snapshot's child switches
so it skips the other container models and poses a newly enabled one immediately.

### Turntable ladder

The viewer moves the attached parts `base`, `l1` to `l4`, `basket` and `cannon` from the replicated
`sim::LadderPose`, interpolated between snapshots (`sim_view.cpp`, `Scene::ladder_transform` in
`scene.cpp`). All turn about the base. The sections tilt about the foot of the ladder; `l1` stays in
length, `l4` slides the full extension and the two between take a third and two thirds. The basket and
cannon are moved without tilting, so the basket stays level. A part's `dlk_basket_down` morph clip
follows how far the supports are set up.

### Render scale

`[resolution] scale` (0.5 to 1, `--render-scale`) draws the scene, its post effects and SMAA at that
part of the window's width and height; `gpu_upscale.cpp` enlarges the result with a sharpened
Catmull-Rom filter held within the neighbouring pixels. The interface is drawn afterwards at full
resolution. Texture streaming and mesh detail follow the smaller size. Low uses 0.75, the others 1.
No earlier frame is involved (D-120).

### Scene targets

Scene targets are the output dimensions times the render scale. The depth prepass follows
the Render panel setting. The HDR scene uses R11G11B10 floating-point RGB where the
device supports it at the requested sample count, with RGBA16F as fallback. This halves
the bytes per colour sample with lower channel precision. Later passes only read RGB.
When SSR is off or reconstructing from depth, the driver skips resolving the unused
reflection data. Opaque LODs pack unchanged ranges after simplified ranges to keep
each opaque caster in one shadow draw.
See [performance](performance.md#aubmp-map-overview) for the fixed-camera measurement.

## Water ripples and wakes

**Low** draws a pair of bow waves aligned with the moving hull, pulses
behind the stern, rings around swimmers and moored boats, shore foam and
one layer of raindrop impacts. **Off** hides the surface and clears the history.

**High** tracks the actual course of each visible rescue boat and fireboat.
`SimView` supplies the interpolated hull transform and model bounds.
The renderer uses these to estimate the bow position. Every 0.24 seconds
of simulation time, `render::WaterRipples` closes a segment of that path.
The current partial segment reaches the bow.
Fast-forward can cross several sample times in one frame. A visibility gap,
large position jump or height change over 40 world units breaks the path.
Switching quality or rewinding the clock clears it.

The water shader projects a point onto each nearby segment to find how long
ago the hull passed. Waves spread away from that course for up to 4.5 seconds,
including after a turn or stop. Overlapping ends blend neighbouring segments.
The leading waves travel farther than the smaller trailing crests. Curved
waves cross the wash between them and broken foam fades behind the stern.
The same wave texture that animates the open water breaks up the foam.
Crossing wind ripples, highlights on tilted wave faces, longer trains of
swimmer rings and a second scale of rain impacts also run on High.
The wave normals feed lighting, sky and screen-space reflections. Fine
detail fades as it approaches pixel size. This is an analytic visual effect.
The speeds and scales are tuned for presentation and do not affect navigation.

Swimmer and moored hull pulses last 2.25 seconds. A struggling swimmer
produces more frequent pulses. Hidden divers, carried people and dead or
dying people produce no new rings. The client stores up to 32 wave records
per frame in fixed storage, prioritising current bows and then the newest
records. Crowded scenes can therefore have shorter trails. A 16 × 16 grid
covers the world bounds of the waves. A bit mask in each tile lets
`water.frag` visit just the records overlapping that tile and skip other
elevations. The grid occupies 2,064 bytes of the 2,112-byte water uniform
block. Without sources the renderer pushes just the first 48 bytes.
There is no extra pass, draw call, texture or network traffic.

## Vehicle water monitors

The viewer turns the `cannon` attachment around its mount toward the replicated water
jet target. It takes the shortest turn at up to one revolution per second and returns
to its rest pose when the stream stops. The stream starts at the centre of the mesh’s
forward (+X) rim. Models without a separate cannon keep the simulation’s nozzle position.
Scripted aerial joint tracks take precedence. Turning is visual and adds no delay to
the water delivered by the simulation.

## Wheels

Wheels are the parts a vehicle prototype attaches through its `Wheels` list
(`assets::PrototypePart::wheel`). For a legacy prototype in this slot, only
the wheel mesh is used. Native attachments can still carry lights and child parts.
The steering ones are the front axle, found from where the
wheels are (the front quarter of their spread along +X; `VehicleWheel Steering` is not relied
on), and each wheel's side from its hub's Y. The viewer turns
each about its hub (the middle of its model's bounds) in the vehicle's space: rolled about
the vehicle's Y axis by the distance the vehicle moved along its heading divided by the
wheel's radius (half its largest extent), and the steering wheels turned about the up axis
for the turn the vehicle makes, the inner wheel more than the outer (Ackermann:
atan2(wheelbase × bend, 1 − hub Y × bend), bend the turn per unit driven, eased in, at most
0.8 rad). Both come from the
interpolated pose each frame (`SimView::wheels_`), so nothing is replicated for them; a
jump of over 1,000 units does not roll them. Vehicles tilt with the ground in the
simulation (docs/sim.md "Vehicles: the road graph").

## Lights

Design (D-083) for every light emitter: vehicles, street lamps, windows, traffic lights and
map objects, plus the reflective materials that answer to them. Facts about the original:
[legacy/vehicle-lights.md](legacy/vehicle-lights.md). Steps 1 (legacy vehicle lights), 2
(night and surroundings), 3 (150 vehicles, measured in
[performance.md](performance.md)) and 4 (the enhanced look for switched lamps: clusters,
retroreflection, fire lights), 5 (the baked lamp map), 6 (hero shadows) and 7 (bloom, wet
roads, light in fog) are built; step 8 is not.

### What is drawn now

- **Reader:** `codec::legacy::read_lights` (binary and XML `.e4p`) into `model::Light`; the
  counts match [the survey](legacy/light-survey.md) on the base game, BFERF and KH.
- **Switches:** in the sim ([sim.md](sim.md#lights-of-vehicles-and-objects)).
- **`render/lights`:** bakes each prototype once (`LightLibrary`: 64-byte light records,
  polygon and quad vertices, one 2D array of coronas and one of lightmaps) and writes per frame
  one 144-byte record per visible object and one entry per 16 coronas (`LightFrameBuilder`).
  Flashing is evaluated in the vertex shaders (`light_common.glsl`; `flash_level` is the CPU
  copy for tests).
- **Passes** (`src/drivers/src/gpu_lights.cpp`), as in [Legacy drawing](#legacy-drawing):
  lit polygons in the scene pass (brightening, then darkening), radiation quads in their own
  pass before the particles, coronas after tone mapping (so they also lie over smoke).
  One instanced draw per prototype and kind, one draw for all coronas.
- **Which lights:** every group as the switches say, `Standard` lights by their schedule
  ("random at night": half of them, chosen by a hash of where the object stands and the light),
  on vehicles, persons and map objects (street lamps, windows).
- **Time of day** (maps with a time gradient; `render/daylight`): a surface is its texture
  times the gradient at (how much it faces the sun, time) times 2, as the original; a surface in
  sun shadow reads as facing away. Smoke, water and the sky follow approximately. The tone
  mapper keeps dark values on such maps. The sun itself does not move (**assumption**).
- **Clock:** the map's start time (free play: the mod's `starttime`), then the simulation's.
  Night is while the gradient's sunlit column is darker than half (the common base gradient:
  07:07 and 18:06; **assumption**). Vehicle headlights have separate hours, 20:00 through
  08:00, for traffic and vehicles with somebody on board.
- **Reflective materials:** `AlphaReflection` prototypes add `Textures/alpha_spec.dds`, seen as
  on a mirrored ball, times the texture's alpha. As in the original it ignores all lights.
- **Choices the original's data does not settle** (check against the original):
  - `coronasize` is the side of the sprite;
  - a light flashes `flashfreq / 2` times a second;
  - radiation quads and lit polygons are `d·(1 + s)`, radiation tinted by the light's colour;
  - `brightlight` polygons take the glow texture, `darklight` ones multiply; textured and glow
    polygons with other than four corners are mapped by their extent;
  - `burnstatus` is ignored;
  - junction traffic lights cycle by themselves (sim.md "Traffic lights"); other traffic
    lights show what a script switches.
- **Differences from the original:** a corona fades with how much of five taps of the scene
  distance around it are hidden (the original traces each corona), and lamps on a side of the
  body facing away fade out (below; the outward direction is the nearest side of the model's
  box, and lamps in its upper quarter show all round). Radiation is tested against the scene
  distance with a small tolerance, so quads at ground height do not fight with the ground.
- **Enhanced look** (default, D-084): [as designed below](#better-look-lights-legacy--enhanced),
  with what differs noted there.
- **Viewer:** `oe-viewer --sim`: F12 → **Lights → Better look** switches between the enhanced and the original look (`--lights legacy`). `--lights blue,head,brake,special,left,right,hazard,green,yellow,red` shows groups
  switched on in a model or prototype view (`--time <ms>` is the time since) or on every
  vehicle of a map with `--sim`. `--time-of-day HH:MM` sets a map's clock (or lights a model or
  lineup view by the base gradient), `off` gives the plain sun.
- **Stress scene:** `--light-stress 150` puts that many flashing reference vehicles on a map
  (`--light-worst`: only the five-corona one). Each placement in a lineup or stress scene gets a
  stable ID for its flash phase and emergency shadow cache. Earlier runs assigned every vehicle
  ID zero, so their emergency shadow timings need a new baseline. With `--benchmark` the camera sees the whole grid,
  then flies along one row, and the flash clock follows the frame number. `--light-compare`
  changes what is drawn of the lights from frame to frame (nothing, enhanced, legacy, and each
  part of legacy) and reports
  the GPU time against nothing, which holds up when other programs use the machine.
  `--light-parts coronas,polygons,radiation` and `--lights off` draw less.
- **Not as designed:** lamps and windows are not merged per map chunk; each lit object in view
  costs one record per frame. Step 3 measured this as cheap (night city: under 0.1 ms CPU), so
  it stays until a map needs it.

### Requirements

- **Legacy look by default:** the four-corner radiation quad at its height, the hand-drawn lit
  polygons, coronas and the flash curve, with the original's blend math; reflective materials
  as the original shades them.
- **"Active at night":** lamps and windows switch on by themselves, vehicles put their
  headlights on.
- **A better look as a setting** (D-026): real light on the ground and nearby surfaces, also
  for vehicles without radiation, and reflective stripes and liveries that light up when a
  lamp points at them.
- **Looks right:** no lamp glows through a body, light from inside does not leak out, and
  outside light does not light interiors. Real shadows only where they are cheap.
- **Extensions for new and modded vehicles:** several switchable flash patterns, optional
  flashing in step, real rotating beacons.
- **Very high frame rates with about 150 flashing vehicles on screen**, in a city at night.
  Flashing lights never cast shadows.
- **No CPU work per light:** the CPU writes records per vehicle and per prototype; the GPU
  evaluates, culls and bins the lights.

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
([open questions](legacy/vehicle-lights.md#open-questions)); the codec is
the one place that converts them.

**Sim.** Switches only; nothing flashes in the sim, and every change is a command.

- Per object: the groups switched on, **the tick each flashing group was switched on** (the
  pattern starts from its beginning, as in the original), single lights switched off
  (`GameObject::SetLightEnabled`) and, for the extension, the active patterns.
- Rules the game applies without a script: brake lights while slowing down, blinkers before a
  turn, headlights from 20:00 through 08:00 or in poor visibility for driven vehicles (which vehicles: working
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
kept on the GPU: a light record table (position, direction, flash, group, schedule, colour,
corona size and texture layer), the lit polygons as one vertex buffer (each vertex names its
light), the radiation quads, and all corona textures in one 2D array.

- **Moving or switched objects** (vehicles, traffic lights): per frame the CPU writes one
  record per visible object (transform, prototype, groups on, switch-on times, disabled
  lights, patterns). Shaders find the (object, light) pair from the instance or thread index
  through a block table, as the particles do (D-071). Whether a light is lit at this instant
  is computed on the GPU; the CPU never evaluates a flash (the tests keep a CPU copy of the
  function).
- **Static lamps** (steady `Standard` lights of houses and map objects): their lit polygons
  and quads are merged at map load into world-space buffers per map chunk. The night flag is
  a uniform and the random choice a per-vertex seed, so dusk costs nothing here and a frame
  costs one draw per visible chunk. A removed or hidden object rebuilds its chunk.
- Flash time is sim time, so lights stop while the game is paused (as in the original):
  `now - switch-on time`, both modulo 1024 s, with rates rounded to 1/1024 Hz, so the wrap is
  seamless and float precision holds.
- A flash never falls between two frames: the threshold used is
  `min(threshold, cos(π · rate · frame_time))`. This changes nothing at 60 fps and above
  for nearly all surveyed lights.

### Legacy drawing

Both lighting modes fill the closed outline of each lit polygon. At load time the renderer
projects it onto the coordinate plane with the largest projected area. If a triangle from
the first corner would fold back across a recessed edge, the renderer uses ear clipping
on that projection. The triangles retain the original 3D positions and texture coordinates.

| Part | Where | Blend and test |
|---|---|---|
| Lit polygons | MSAA scene pass, after opaque geometry | multiply, depth tested, depth bias, no depth or distance write |
| Radiation quads | single-sample pass after the scene, before particles | multiply, flat at their height, tested against the scene distance target (D-072) |
| Coronas | tone-mapping pass, after the frame and before the interface | additive in display space; one instanced draw; world-sized; visibility from a few taps of the distance target at the corona's centre, in the vertex shader, faded |
| Reflective materials | the mesh shader | `AlphaReflection` uses the alpha for a sphere-mapped highlight. A [separate mask](modding/materials.md#reflective-paint-on-models) instead returns local light toward its source and keeps alpha for opacity |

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

Cheap fakes, in both looks; real shadows are only the two cases under "Shadows" below.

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

On by default (D-084). Coronas and lit polygons stay; the radiation quads of fixed lamps are
replaced by the baked texture, headlights as "Headlights" below says, the other switched and
flashing lamps as "Signal lights" says. The architecture below is a project decision
(2026-12-15, D-083).

#### Signal lights: light maps or computed light

Graphics setting `lights.vehicle_lights` (`--vehicle-lights original|new`, "Signal lights" in
oe-game, default original, a project decision of 2026-12-28). It covers the lamps outside the
head and standard groups: blue, blinker, brake, special and traffic lights. **Original**: each
radiation quad is a light in the scene pass (`render::kQuadShape`). Its light map, tinted by the
quad's colour, adds irradiance to whatever lies under the quad (taken as a parallelogram), so a
dark road shows it with its own texture; it follows the lamp's flash. The original instead
multiplies the picture, which vanishes on our nearly black night road. Legacy lamps cast no other
computed light. The light map texels go to the shaders in a storage buffer (32 x 32 a layer),
as the material shaders use all their texture slots. Lamps that a light sidecar adds without a
quad, and beacons, stay computed. **New**: computed surface lights instead of the quads.

Brightening polygons in the Blue group emit light even over a black lens. The bake puts
them first in the brightening range. Enhanced mode draws that prefix additively into HDR
(`ONE, ONE`) after the ordinary brightening polygons and before darkening. The shader keeps
the authored colour, texture, flash and fog falloff. The result feeds bloom. Surface lights
still handle illumination of nearby objects. Legacy mode multiplies the whole range as before.

Legacy scenery (not vehicles, people or native prototypes) also puts flat, untextured
brightening faces at most a metre across in the emitting prefix. For a compact
single-piece marker with one mesh peak, a nearly horizontal many-sided corona lamp
outline enclosing that peak just below it can follow the tip instead of being
occluded by it. This changes the overlay triangles, not the model or depth test.
In enhanced mode the remaining scenery panels get an extra diffuse pass over the
same vertices: multiply the lit surface by `1 + 4 * pow(s, 2.2) * level * clarity`.
This lifts dark room and stage textures without putting a translucent veil over
the scene. Both passes use the same light record, switches and schedule. Darkening
polygons still run last.

Vehicle previews and lineups place the floor at the lowest visible tyre.
This keeps helper models below ground, such as the two warning children 144 units
below FUBMP's MTW, from raising the vehicle. Without wheels the preview uses the
whole model's lower bound. On a map, the simulation sets vehicle height.

#### Headlights and surface lighting

Graphics setting `lights.headlights` (`--headlights original|new`, default new). **Original**: the
head group's radiation quads are drawn as the original game did (`LightSetRange::glow_head`) and
its surface lights are off (`cluster_expand.comp`); the rest of the better look stays. **New**:
what follows. No head-group quads, and a vehicle with beams has no other steady white head glow.

- **Two headlights.** Legacy vehicles have one radiation quad for both headlights, at the
  vehicle's centre (base game, some mods) or on one of the two lamps (three quarters of BFERF).
  `place_beams` (`render/src/lights.cpp`) turns it into a left and a right beam at the lamps
  furthest ahead, straight along the vehicle, reaching at least 20 m. The quad gives colour (as authored), width and length. A head quad whose middle is ahead of its lamp is a beam
  even when it reaches back under the vehicle. Without lamps ahead the beams start at the model's box;
  a vehicle under about 1.2 m wide gets one.
- **Markers and tail lights.** Head lamps along the sides light nothing: they only have their
  corona. Those at the back are weak red lights. They must not take part in placing the beam, nor
  merge with it: that put the light inside the vehicle and made it shine all round.
- **Shape.** A headlight has its own emission shape (`head_gain`, `light_shapes.hpp` and `.glsl`,
  shape 3 of `SurfaceLightGpu::record`), a low beam as it shows on a wall: a sharp cut-off just
  under the lamp's height that steps up to the right, the brightest band right below it, fading
  downwards (the road is lit evenly, the bumper is not burnt out), a hot spot in a wide soft
  spread and a little stray light above. The beam is level with the vehicle whatever the quad's
  tilt. Its cone is the quad's, unchanged, and bounds the light for the grid, so the shape costs
  no more pixels. In fog the visible cone has the same shape (`fog_light.frag`), sampled where the
  view ray passes closest to a line just under the cut-off and scaled by 0.7: flat on top from
  the side, spread as wide as the beam from above, wider in the fog mode. The colour is the one the light's
  properties give.
- **Weather modes.** `headlight_fog()` (`light_shapes.hpp`) is 0 in clear weather and rises to 1
  with map fog above 0.1, snow above 0.1 or rain above 0.5 (full from 0.43, 0.6 and 0.9);
  `FrameParams::headlight_fog` carries it to `cluster_expand.comp`, which blends every head lamp
  into a fog lamp: 60 % of the range, a 52 degree half angle without hot spot, aimed about 3
  degrees lower, in the same colour. Area lit stays below the low beam's. There is no high beam. The sim
  switches driven vehicles' headlights on by day in fog, hail, snow or rain above 0.3.
- A glow around the vehicle that is stored at its centre (some blue lights) comes from the group's
  lamps, else from the roof.
- Lamps meet the ground with the square root of the usual cosine, so grazing headlights still light
  the road.
- Water is lit by the sun and fire only, not by lamps.

**Surface lights** are merged per prototype at bake time: lights of one group with the same
flash within 1 m become one (colour from radiation or polygon colour, range and direction from
the radiation quad, else 5 m and all round), at most 12 per vehicle, the weakest dropped. The left
and right headlight never merge, nor lamps more than 3 m apart. Vehicles without
radiation get ground light this way.

#### Dynamic lights: clustered forward, binned on the GPU

Two grids (`cluster_common.glsl`, D-158):
- The **ground grid**, for surfaces: 256 × 256 square cells of 128 units (2 m), on larger maps up to 512 × 512
  larger cells when the lamps in view span more (`ground_grid_shape`, D-167), seen from above, each listing
  up to 64 lights whose reach touches the column over it. It wraps around the map. From high up a screen tile
  held a whole street's lights; a ground cell never does.
- The **screen grid**, for the fog's view rays, built only when fog light is drawn: 24 depth slices per
  screen tile, up to 64 lights each. Tiles start at 64 × 64 pixels. The driver doubles both dimensions
  until at most 1,282 tiles cover the viewport.

1. `LightFrameBuilder` packs one pair of object and surface indices per candidate in
   draw order. A distant vehicle with two candidates uses two slots. Previously every
   object with lights occupied a multiple of eight slots.
2. `cluster_expand.comp` evaluates schedules and flash patterns, transforms the lights
   into world space and computes tile, depth and ground bounds. Dark lights get empty bounds.
   The first depth slice extends to the camera. The 200-unit start of logarithmic spacing
   only sets the slice scale. Rejecting a sphere by depth requires its entire reach to lie
   behind the eye. Otherwise a spotlight aimed toward the camera can lose its pool of
   light on the ground during a close zoom while its corona stays visible.
3. `ground_bin.comp` runs a group of 64 threads per 8 × 8 cells, `cluster_bin.comp` one per tile. They test
   up to 512 bounds at a time, recording hits in a shared bit mask. Then each cell or slice scans
   set bits in ascending order, checks the light against itself and writes the
   first 64 matches. Counts include overflow for the debug HUD. The ordering makes the
   same lights win even if the threads finish in a different order.
4. `lighting.glsl` reads the list of the cell under each pixel. Fire lights share
   the lists when clustering is active. The sun stays a uniform. Fog follows the same
   slices along the view ray. The grid depends on light bounds and camera projection,
   so it can be built before the scene's depth prepass. Without ray tracing the loop reads only a light's
   position until it is known to reach the pixel and to be in front of the surface.

The live lights, their bounds and the grid are written and read by the GPU alone, so there is one copy
of each, not one per frame under way.

**Dry variant.** The scene's fragment shader is compiled a second time without the wet ground, puddles and
snow code (`OE_DRY`), used while the ground is dry. The shaders go through `spirv-opt`.

#### Static lights: a baked top-down light texture

Street lamps, windows and other objects lit at night do not go into the clusters. Their light
is baked on the GPU into a top-down texture of the map, addressed by map chunk (16 × 16
chunks of 2,048 units, 64 × 64 texels each, about 0.5 m per texel: 1024² for a whole 490 m
map), with a second texture for the lamp height and the direction it comes from.

- `lighting.glsl` samples it once per pixel: a fixed cost, whatever the number of lamps.
  Height gives the vertical falloff (roofs above a lamp stay dark); the sample point is moved
  along the surface normal so walls read the light in front of them.
- Baked at load, and re-baked only for a chunk whose lamps change: switching at dusk or
  dawn, a lamp destroyed, an object hidden. A few chunks per frame, cross-faded, as the
  shadow cache does (D-016); nothing is baked into files.
- Flashing and switchable lights are never baked.

**Built (step 5):** `render/lamps` (what to draw and bake each frame, unit-tested),
`gpu_lamps.cpp`, `lamp_bake.frag`, `lamp_lighting()` in `lighting.glsl` (D-085).
- A fixed lamp is a steady light of the standard group on a map object that does not move.
  Its reach and colour come from its radiation quad (the quad's brightness is the lamp's),
  else from its lit polygon (4 m) or corona (3 m), both weaker.
- One texture, not chunks by address: it covers what the lamps reach, at 64 units (about
  1 m) a texel, at most 1024². Work goes by chunks of 32 × 32 texels.
- First the heights of the static scene, seen from above (D16, twice the light's resolution,
  4 chunks a frame), then the light (a fragment pass, 8 chunks a frame). A lamp's way to a
  texel is checked against the heights in 16 steps; heights within 2 m of the lamp are its
  own post and are skipped.
- The bake stores what arrives before the surface's angle, and the average direction and
  height it comes from. Vehicles and persons throw no shadows from fixed lamps.
- At dusk the whole map fades in over 1.5 s (no re-bake). A hidden object's lamps are taken
  out by baking the light again, chunk by chunk, what was there staying shown. Heights are
  not drawn again, so a collapsed building still blocks light until the next load, and a
  burned building's windows keep their light.

#### House windows at night (graphics plan stage 2)

Built, in the better look (`--lights enhanced`, the default) with `--night-windows on` (default).
`render::NightWindowSettings`: `on`, `density`, `ground_light`, `brightness`.

- **Which windows.** The original's buildings have no glass: windows are painted into the facade
  texture. The window finder that fire uses (`assets::OpeningFinder`, `src/assets/openings.hpp`,
  [Fire](#fire) "Openings") lists every window of every closed house prototype (`Prototype::house`
  and not `OpenHouse`, skipping doors, ceilings, wheels, uninstantiated child parts, and transparent
  cutout texels) once per map load
  (`apps/oe-viewer/night_windows.cpp`: a few milliseconds a frame while it works, at once for
  screenshots); each placed building gets the list moved to its place. Doors stay dark: an opening
  whose sill is within 0.8 m of the building's foot and which is more than 1.2 m tall is a door
  (`render::window_is_door`). Fire and windows run the same `find_object_openings`, so they see the
  same openings.
- **One schedule for every building** (project decision: the engine does not tell homes, offices and shops
  apart). `render::plan_window` draws, per window, from a seed of the map's name (file name without
  folder, case or extension), the building's map id and the window's index in the building: integer
  SplitMix64 only, no `std::` distribution, so every client and run shows the same city. Times are
  relative to the map's dusk and dawn (`DayCycle`, from the time gradient; a plain 18:00 / 07:00 if
  that makes no sense):
  - on from 15 minutes before dusk to an hour after it (spread about an hour);
  - 6 % stay on all night, into the morning; 6 % go to bed early (45 minutes to 4 hours after coming
    on); 70 % go dark between 23:00 and 01:00 (triangle around midnight); 10 % sit up until 01:00 to
    03:30; 8 % go dark with the main group but come on again between 2.5 and 1 hours before dawn;
  - a building shifts its off times by up to 25 minutes, so a block goes to bed together-ish;
  - lights fade in over 2.5 minutes and out over 4; the level is a continuous function of the time of
    day, so a time-lapse never pops.
  `density` is the share of windows that may ever light (each has a fixed random rank; a window lights
  only if its rank is below the density), so lowering it removes windows, never reshuffles them.
- **Burning buildings.** A building fire has touched (`SimFire::burnt_objects`, those that show char)
  has all its scheduled windows dark; its openings glow with the fire through `FireVent` as before.
- **Look.** One glowing quad per window: inset in the glass (84 % x 80 %), 1 unit off the wall, unlit,
  with a little 32 x 32 picture (soft edge, brighter in the middle and below it, a dim bar between two
  panes). Four colour temperatures (tungsten 40 %, warm white 32 %, soft white 18 %, a cool one 10 %)
  and brightness from 0.55 to 1.0 per window, squared so a few are much brighter; the brightest pass 1 in
  the HDR frame and bleed into the bloom (threshold 1). No flicker, signs or interiors.
- **Storage and why.** Thousands of windows do not fit a 4096-byte uniform block ([Uniform blocks](#uniform-blocks-at-most-4096-bytes)), and a loop
  over windows per pixel is not affordable. So the windows are geometry: one **dynamic overlay mesh per
  8192-unit cell of the map** (`AlphaMode::Blend`, unlit, layer 7, depth-tested, pulled towards the
  camera like decals), four vertices a window, the window's colour in the vertex colour and its light
  in the vertex alpha. A fully dark window has alpha 0 and costs nothing at the pixel. The CPU
  (`render::NightWindowSet`) recomputes the levels at most every 10 s of game time and rewrites only the
  cells whose windows changed (`Renderer::update_vertices`, 144 bytes a window). No shader change is
  needed for the glow itself, and the burning building needs none either.
- **Cost.** By day, or with the setting off, the cells are hidden instances: no draw, no update (one
  comparison per frame). At night: one overlay draw per cell in view (a handful), 4 vertices x 36 bytes
  per window of vertex data (a map of 8,000 windows: 1.2 MB), and an upload of the cells that changed a
  few times a minute. Not measured yet.
- **Ground light**, behind `ground_light`: windows up to 6 m over the building's foot that are lit
  become weak lamps (reach 5 m, a quarter of a street lamp's strength, 0.6 m off the wall) in the
  **lamp map** above, never as cluster lights. Their set is taken at steps of 10 game minutes, so the
  map is baked again (a few chunks a frame, what was there stays shown) at most every 10 minutes, and
  only when the set changed. The lamp map is made over the area the windows can reach, once, when they
  are first known.
- **The original's random windows go dark.** Prototypes with `lightvis = "random at night"` lights
  (their lit polygons, 872 in the base `freeplay`) are dark while the night windows run, in the lights
  drawn (`LightFrame::windows_replaced` -> the light view's `clock.z = 2` -> `light_level()`) and in
  the lamp map (`LightLibrary::night_lamps(..., windows = false)`); otherwise half of them would stay
  lit all night and ignore the schedule. `--lights legacy` and `--night-windows off` bring them back.
- **Not built:** the debug HUD controls (use the flags), the editor's viewport (it can use
  `NightWindows` from `oe_view` and `OpeningFinder` from `oe_assets`), windows of runtime-spawned
  buildings, windows on models whose glass is not found in the texture (the finder's limits, see
  Fire), and the measurement of the cost (the coordinator's `--benchmark`).

#### Shadows from lights: baked, plus a few hero lights

- **Static lamps:** occlusion is part of the bake (each lamp is rendered looking down and the
  texels test against that depth), redone only with the chunk.
- **Hero lights:** up to about 4 searchlights and rotating beacons near the camera get real
  shadows from a small atlas (4 × 512²), chosen by size on screen with some hysteresis.
  Vehicle prototypes have no searchlight lamp in their data, so that step defines where it
  sits.
- **Emergency lights:** shadows too, baked while the vehicle stands still (step 8, "Shadows: every
  emergency light, made affordable").

Built (D-087, `render/hero_lights`): searchlights first, then the fixed lamps within 4,000 units
of what the camera looks at, nearest first, faded over 0.4 s; 4 tiles of 512 texels, drawn
every frame. No rotating beacons yet (step 8). `--light-shadows off` keeps the searchlight,
unshadowed.

#### Retroreflection

**Separate masks.** A model texture with a [`_refmask` image](modding/materials.md#reflective-paint-on-models)
uses its linear red channel for retroreflection. This replaces the legacy effect per material.
Ambient light, sun, sky, radiation quads and the fixed highlight picture contribute no
extra return. Ordinary diffuse lighting and weather still apply.

The shader compares the directions from the surface to the lamp and to the eye.
The response peaks when they coincide. A narrow central peak and wider shoulder
fall off as the camera moves away from the beam, fading out by about 41°.
These widths are visual tuning for an elevated game camera. Light colour, range,
beam shape, shadowing, surface angle, snow and damage affect the result. The baked
lamp map uses its average light direction. A soft cap limits bleaching at close range.

**Legacy alpha masks.** Masked areas light up in the same cluster light loop, so no pass and no light is added:
`mask · mix(texture colour, white, 0.3) · light colour · level · attenuation · facing · beam ·
gain`, where `facing` is how much the surface faces the lamp and `beam` the cone of a directed
lamp (headlights). The texture's colour keeps blue and yellow stripes blue and yellow under
headlights; the bit of white lets them answer a blue lamp too. It is fake on purpose (no
dependence on the camera), so stripes show from the game's high view whenever a lamp points at
them. The gain is high enough that stripes are the brightest thing on a dark vehicle at night,
about a quarter of that by day. Baked street lamps feed it through the light texture.

Without a separate mask, the source is the diffuse alpha of a prototype flagged
`AlphaReflection`. Each attached part (doors, superstructures) is its own
prototype with its own flag. A livery without such an alpha channel does not reflect, and no
mask is guessed (project decision). A texture that is opaque everywhere (JPEG, a PNG without alpha,
DXT1, or an alpha of 255 throughout) counts as unmasked, so that one flagged prototype with a
painted livery and plain detail textures does not light up whole. The target mods' liveries carry none (flag on 1 BFERF and 3 KH
vehicle prototypes); new liveries made with it also shine in the original.

#### Extras, each an optional quality setting

They read the same cluster lists, which are built whenever a setting needs them.

- **Wet-road reflections:** in rain, blue lights and headlights streak on wet asphalt, as an
  analytic glossy term stretched towards the camera (next to the glossy variant water uses).
  Baked lamps do not streak. Screen-space reflections come later.
- **Light in fog and rain:** halos around lamps and cones from headlights, from a small
  froxel volume (the cluster grid at 4 × 4 per tile, same slices) filled from the cluster
  lists and integrated along the view. Off when the map has neither fog nor rain.
- **HDR bloom:** bright lamps, coronas and fire bleed light. The legacy sprite coronas stay
  as they are; they are also drawn into the bloom's input.

Built (D-088), in the enhanced look only. The engine reads no weather from maps yet, so rain
and fog are switched on in the viewer: `--wet <0..1>`, `--fog <amount>` (1: a light mist),
`--bloom <amount>` (default 1).

- **Wet roads** (`lighting.glsl`): every surface that faces the sky darkens and mirrors the
  cluster lights, narrow across the view and long along it, sharper in puddles (noise).
- **Fog light** (`fog_light.frag`, `drivers/gpu_fog`): not a froxel volume but one pass at an
  eighth of the frame's size that follows each view ray through the grid's depth slices up to
  what it hits, with the closed integral of 1/distance² per lamp; the fixed lamps from the lamp
  map over the ray's last stretch. Rain alone adds a little mist.
- **Bloom** (`bloom_down.frag`, `bloom_up.frag`, `drivers/gpu_bloom`): six halved levels of
  R11G11B10 from what is brighter than the threshold (`1.0` in classic, `4.5` in photographic
  where `CAMERA_WHITE = 6` puts sunlit surfaces at `1.5–3.9`), plus the coronas four times as
  bright as their sprites. NaN pixels of the source count as black, so that they do not spread
  through the chain.
- **Light sidecars** (step 8, [modder page](modding/vehicle-lights.md)): `<name>.oelights.toml`
  (`codec/native/lights`, `model::LightSetup`) adds lights, beacons, step patterns and groups to
  a prototype. `LightLibrary` bakes them with the legacy lamps: a lamp in groups or wig-wags gets
  a list of rules by priority (`LightRuleGpu`), which the shaders evaluate from the frame's group
  mask and the light clock. A prototype without a sidecar bakes and draws as before.
  - **Shapes** (`render/light_shapes.hpp`, `light_shapes.glsl`): small tables for `wide` and
    `linear`, in the cluster loop and the fog volume.
  - **Beacons:** the CPU computes each visible beacon's angle from game time
    (`render/beacons`); the corona flares when a beam points at the camera, the beams light
    surfaces through the clusters and the air through the fog volume (faint in clear air).
  - **LOD and culling:** nothing below 1.5 px; a painted glow on the ground where surface lights
    stop; weak lights among many strong ones light no surfaces.
  - **Emergency shadows** (`render/emergency_shadows`): a 2048 atlas of 64 slots, four faces a
    vehicle. A standing vehicle bakes once and again when something near it moves; moving ones
    use the maps the hero lights leave and may take two from the lamps, nearest first. Default: only vehicles with a sidecar
    (`--emergency-shadows off|sidecar|all`).
- **Not yet:** drawing the emissive glTF surfaces of the spec. Their sidecar keys are read, and a
  surface with a light head of its own (`model`) already hides the lit polygon of the lamps it
  follows, so nothing is drawn there until editor phase 5.
- **Not yet:** the editor's sequencer (editor phase 8).

### Optimisation

| Strategy | Here |
|---|---|
| GPU-driven binning | flash, schedule, culling and cluster lists in compute; indirect dispatch and draws where they save CPU work |
| Per-prototype bake | light records, merged surface lights, polygon and quad buffers, facing: once at load |
| Instanced coronas | one draw; occlusion in the vertex shader from the distance target (a Hi-Z mip chain if the taps prove too few); dark and hidden ones become degenerate |
| Persistent upload buffers | the per-frame transfer buffers are kept and cycled (D-014); no allocations |
| Static/dynamic split | per-chunk geometry and light texture, invalidated by events (dusk, dawn, destroyed, hidden) |
| Light LOD by screen size | vehicles under about 24 px on screen keep 2 merged surface lights, under about 8 px none; hero shadows only when large |
| Amortised far work | chunk re-bakes under a per-frame budget; far slices of the fog volume every other frame, reprojected; farther hero shadow maps every second or third frame |

### Step 8 spec: rotating lights, light shapes, step patterns and groups

Project decisions of 2026-12-16 (answers to the step 8 questions). They replace the earlier
draft of this section. Numbers first given for this spec (ranges, vehicle counts, LOD distances)
are rough direction, not targets: pick real defaults by measurement and by comparing with the
original, keep them tunable and say where each came from.

**Where the data lives.** A file next to the prototype, `<name>.oelights.toml`, read with toml++
(already a dependency, D-097); the original game never reads it and the `.e4p` stays untouched.
Without it a vehicle keeps its legacy lights exactly. Its tables are the same ones the native
prototype format (`.oeproto.toml`, editor phase 5) will hold under `[lights]`, so the editor
writes them later without a second format. Schema version and upgrade rules as in
docs/editor-plan.md.

**Hiding legacy lamps (added 2026-12-16).** `[lights]` may hold `hide = [84, 85, ...]`, legacy light
ids whose lamps draw nothing: no corona, lit polygons, radiation or cast light, and they never
flash. A sidecar light that takes one of those ids over still shows (hiding is about the
prototype's own lamp). Ids that are negative, not integers or unknown to the prototype are
ignored; at most 256. Without the list nothing changes.

#### Lights

Every light (legacy or new) can light its surroundings in the enhanced look.

- **Range and intensity per light.** Defaults chosen so a scene of parked units visibly lights
  the street around it; rotating lights reach further than flashing heads. Calibrated by
  screenshots, not taken from chat numbers.
- **Emission shape: presets only** (no IES/LDT import, no curve editor). At least: `round`
  (spot with a cone angle and soft edge), `wide` (polar, LEDIL-style wide flood), `linear`
  (a light bar head: wide sideways, narrow up and down) and `omni`. Each preset is a small fixed
  lookup the shader samples; a preset costs the same as a plain spot.
- **LED or halogen per light.** `led` (default) switches 0/1 at once. `halogen` has rise and fall
  times; the pattern stays the same and the light smooths it. Legacy lights keep their sine
  flash curve.
- **One colour per light.** A multi-colour head is several lights at the same place.
- **LOD.** Lights off screen and far away cost nothing: no pattern evaluation work beyond a
  bit test, no beam, no shadow; far lights become a corona only, then nothing.

#### Rotating lights (beacons)

- Settings: position, colour, speed (rpm), beams (count, evenly spaced), cone angle, range,
  intensity, emission shape, group.
- **Sweep (SLR mode).** Instead of a full turn a beacon may sweep back and forth between a min
  and a max angle (relative to the vehicle), or be frozen at one angle (takedown). The
  prototype sets the defaults; scripts can change sweep limits and speed, freeze it, or set the
  angle directly (relative to the vehicle).
- **Look.** When a beam points at the camera the corona flares strongly; when it points away
  the head still glows softly. The beam is faintly visible in clear night air and strongly in
  fog, rain and snow (the step-7 fog volume, no extra pass). Reference: screenshots of a red
  beacon in snow.
- **Cost.** Off screen: no rotation work at all (the angle is computed from the clock when it
  is next seen). Far away: a cheap fake (corona brightness from the angle only, no beam, no
  light on surfaces).
- Legacy multi-corona fake beacons are never converted automatically; a beacon may list legacy
  light ids it `replaces`, hidden while the beacon shows (a setting turns beacons off and
  shows them again).

#### Patterns: legacy or step sequencer

A modder picks per light: the legacy flash (frequency, offset, cut-off) or the step sequencer.

- **Step sequencer.** A pattern has a speed in steps per minute ("BPM", 600 = 10 steps a
  second), a step count, and per light (or per group of lights) a row of on/off steps. Separate
  rows for headlight left/right and taillight left/right give wig-wags. While the vehicle
  brakes or blinks, that side's brake light or blinker wins and the wig-wag pauses there.
- **Sync.** Optional per vehicle. A synced vehicle runs its pattern from one world clock, so all
  synced vehicles on the map with the same pattern flash together (like Whelen's GPS sync).
  Unsynced vehicles start at a random phase. In multiplayer the clock is game time, so every
  client sees the same phase.
- **Convert.** One action turns a legacy vehicle's flashing lights into groups and a step
  pattern that look the same, as a starting point (a tool function now; the editor button in
  editor phase 8).

#### Groups

Only emergency lights and traffic advisors are in groups; headlights, brake lights and blinkers
are not.

- A prototype names its groups and which lights and patterns each switches. Standard names that
  scripts and the HUD may rely on: `stage1`, `stage2`, `stage3`, `ta_left`, `ta_right`,
  `ta_center`. Modders add any other names (park, takedown, cruise, ...).
- Several groups can be on at once. Each group has a priority; a light that belongs to more
  than one active group follows the highest one (so a traffic advisor can take the rear bar
  while stage 3 keeps the rest flashing).
- Which key or button switches which group is up to the scripts; the engine only provides the
  functions. Vehicles without a sidecar keep the legacy blue-light switch.
- Script API, a new `api/openemery/lights.json` (`namespace OELights`): switch a group on or off
  and query it, set a beacon's sweep limits, speed, frozen angle or direct angle, set sync.
  Changes go through sim commands and are replicated like other light state (D-093).

#### Shadows: every emergency light, made affordable

Scope (project decision, 2026-12-16, "whichever is easier"): only vehicles with a lights sidecar get
emergency-light shadows; vehicles with legacy lights only stay shadowless, as built.

The goal is for scenes full of lit units to look like a party, so emergency lights cast
shadows too (this replaces "flashing lights stay shadowless"). It must stay cheap:

- **Bake when parked.** Most vehicles at a scene stand still. When a vehicle has not moved for a
  moment, each of its lights renders its shadow (and its light contribution where useful) once
  into a cache; from then on the pattern only changes the brightness. A rotating beacon bakes
  one all-round shadow and only the beam direction changes. A cache entry is redone only when
  the vehicle or something near it moves. Each vehicle's four shadow faces share a single pass
  through the casters. Nearby casters go into every face their bounding sphere touches. Each
  draw list keeps space for the casters it has needed. Setting a door to its existing pose mesh
  leaves the instance order and shadow cache alone.
- **Moving vehicles** use the hero-light slots (step 6), nearest and brightest first.
- **Culling and importance.** Lights off screen or blocked are skipped; a weak light near many
  strong ones adds nothing visible and is dropped (no light on surfaces, corona only). Far
  lights fall back to a fake glow on the ground.
- A quality setting caps the cache memory and the number of shadowed lights. Budgets are
  measured with `--light-stress`, not guessed.

**Which lamps a vehicle's map is valid for (bug found 2026-12-17, light editor).** A vehicle has
one map of four faces, cast from one point above the mean of its emergency lamps
(`emergency_shadow_origin`), and every lamp of the vehicle reads that map as if it stood at that
point. Two things went wrong when a test light was put 134, 287 and 450 units behind
a car (yaw 180, aimed away from it):

- the far lamp counted into the mean, so the point left the car (at 450 it was over 100 units
  behind it). `CullFilter::under` skips "the vehicle that stands under the point" so that a map
  is not made of its own roof; now the car was no longer under the point, was drawn into the map
  as a caster and shadowed the ground around itself: dark car-shaped wedges and blocks inside the
  lit area, and the further the light, the worse;
- the far lamp read the map of a point hundreds of units away from it. A shadow cast from there
  has nothing to do with what lies between the lamp and the ground, however it is clamped.

The rule now (`kShadowReach` = 3 m = 195 units, across; keep `cluster_expand.comp`'s
`SHADOW_REACH` in step): the origin is the mean of the biggest group of lamps within reach of one
another, the farthest lamp out of reach of the mean dropped one by one (`emergency_shadow_origin`);
a lamp farther than the reach from the origin gets no shadow (`shadow.w = 0` in the cluster
expansion), so it counts as lit everywhere, and its light is not multiplied by anything. The
lookup itself (`vehicle_visibility`) was already right: outside the four faces' range, or behind
the near plane, it reads as lit, and it is applied inside the beam's own term (`beam > 0`). The
real vehicles' lamps are inside the reach (KH ambulances span 200 units, 3 m is the span of a lamp
group); a vehicle longer than about 6 m between its two end lamps loses the shadow of one end.
Tested in `tests/render/test_light_setup_render.cpp` (origin with a far lamp, `stands_under`, the
faces' directions, one tile per vehicle). A proper per-lamp map (a lamp's own origin) is the
later answer if a lamp must stand far from the rest and still cast.

**A vehicle never shadows its own lamps (second fix, same day).** The first fix was not enough: a
light at -138, inside the reach, still had a car-shaped shadow stretching back from the bumper.
Path check: a sidecar "light" entry of a vehicle goes through the emergency map described above,
in the viewer and in the editor alike (`ViewLights::vehicle_shadows`, called from `light_tools.cpp`
for the editor's viewport); the hero lights (`render/hero_lights`) serve only searchlights and the
fixed lamps of the lamp map, never a vehicle's own lamps, so a spot-frustum direction (yaw 180) is
not involved. The cause is the old way of leaving the vehicle out of its own map,
`CullFilter::under`: skip instances whose middle is within 0.6 radius of the point above the lamps.
That works for a body that is one instance, not for a vehicle of parts (cab, rear box, doors): a
part whose middle is a metre or two from the point stays in the map, and from a point above the
roof its far end hides the ground behind the bumper, ground that the lamp at the bumper sees
perfectly well. Any lamp near an end of the vehicle shows it, whatever the reach.

Decision: option "no self-shadow", made geometric. Lamps sit on the outside of a vehicle and shine
outward, so a vehicle occluding its own lamp is rare and its absence is barely seen; a map cast
from one shared point cannot say it right anyway (it shadows what the roof point cannot see, not
what the lamp cannot see). The maps' casters now skip what belongs to the vehicle: every instance
no bigger than 1.25 times the model's half-diagonal whose middle is inside the model's box (grown
10 units) in the vehicle's own space (`CullFilter::Body`, `vehicle_body`, the box comes from
`LightSetRange::body` and travels in `ShadowCandidate::body`). Other vehicles, people, buildings
and trees still cast; terrain (far bigger) too. Rejected: depth comparison against the lamp in the
shared map (a shadow-compare sampler cannot give the occluder's depth, and a second lookup per
lamp and pixel is expensive), real spot maps per lamp (a tile and a pass each; hero lights are
that, and four tiles are for searchlights). The lamp's own shadow from other vehicles remains an
approximation from the shared point; a per-lamp map is the later answer if that shows.
`CullFilter::under` and `stands_under` are no longer used by the shadows.

#### Emissive surfaces from glTF models

The editor links named mesh children or attachments to lights and beacons through
[`lights.surface`](modding/vehicle-lights.md#glowing-model-surfaces). The viewer resolves
the record indices once per prototype. For linked parts it evaluates the same switches,
pattern clock, priorities, flash and halogen fade as `light_common.glsl`. A light covering
several lamps uses the brightest current level. The light gate and script visibility are
independent. Mounted lightbars qualify light IDs and child names when they are assembled.

The mesh shader adds base colour times the chosen intensity times the lamp level (scaled by
4× in enhanced mode, matching lit lamp polygons so default-intensity lenses bloom and tone-map
like emitters), keeping texture alpha and any existing emissive map. The light itself illuminates
the surroundings.
The 64-byte instance keeps heat in 0–1 and adds twice the emission rounded to 1/1024 units
in the same word. The shader separates them before weather and fire calculations.
Material-wide links and separate light-head model files remain planned.

#### Not in step 8

The visual sequencer and lights editor (preview, step grid, head/tail rows) come with editor
phase 8. Step 8 gives the engine, the file, the script API, the conversion function and a small
preview in the debug HUD Lights panel (switch groups, see the step position, freeze or aim a
beacon).

### GPU budget (estimate, not measured)

The five reference vehicles average 25 coronas, 126 lit polygons (680 vertices) and 7
radiation quads. Flashing lights are lit 5–25 % of the time.

| 150 vehicles | Coronas | Lit polygons / vertices | Radiation quads |
|---|---|---|---|
| Reference mix | 3,700 | 19,000 / 100k | 1,100 |
| Worst case (all the five-corona BFERF vehicle) | 9,500 | 35,000 / 180k | 2,300 |

- **Coronas:** one draw, under 60k vertices; 8 px across with all 150 vehicles in view, so
  fill is negligible. Under 0.1 ms.
- **Lit polygons:** about 65k triangles for the mix, one instanced draw per visible prototype
  per blend mode in use. About 0.2 ms.
- **Radiation:** fill decides. A median box (22 m²) is about 6,000 px with all vehicles in
  view and 160,000 px close up (where only about 10 vehicles fit): up to 3 screens of
  single-sample blending at 1440p, about 0.3–0.8 ms. MSAA would multiply that, hence the
  single-sample pass.
- **City at night** (the three `freeplay` maps): 900–1,200 static lamp quads, 1,600–3,200
  static polygons on night lamps and windows and up to 200 night coronas. Chunk draws, no
  CPU work, under 2 MB; about 0.5 ms at the widest view.

Targets per feature (1440p, reference desktop, the 150-vehicle night scene), all estimates:

| Feature | Setting | GPU | CPU | GPU memory |
|---|---|---|---|---|
| Legacy vehicle lights (polygons, quads, coronas) | always | ≤ 1.0 ms | ≤ 0.2 ms | ≤ 10 MB |
| Night city, legacy static geometry | always | ≤ 0.5 ms | about 0 | ≤ 2 MB |
| Expand and bin (tile bounds included) | enhanced | ≤ 0.3 ms | ≤ 0.05 ms | ≤ 8 MB |
| Clustered shading of surface lights | enhanced | ≤ 1.2 ms | 0 | – |
| Retroreflection | enhanced | ≤ 0.1 ms | 0 | – |
| Baked light texture: sampling | enhanced | ≤ 0.2 ms | 0 | ≤ 8 MB |
| Baked light texture: re-bake, only in frames that do it | enhanced | ≤ 0.3 ms | ≤ 0.1 ms | scratch ≤ 4 MB |
| Hero shadows (≤ 4) | light shadows | ≤ 0.5 ms | ≤ 0.1 ms | 4 MB |
| Wet-road reflections, in rain | own setting | ≤ 0.4 ms | 0 | – |
| Light in fog and rain | own setting | ≤ 0.8 ms | 0 | ≤ 8 MB |
| HDR bloom | own setting | ≤ 0.5 ms | 0 | ≤ 12 MB |

- The enhanced look without the extras (the enhanced rows and hero shadows) stays within
  **2.5 ms**; the legacy rows within 1 ms plus 0.5 ms for the night city; the three extras add
  at most 1.7 ms. No heap allocations per frame, under 100 kB uploaded per frame, and the
  stress scene stays within the frame rate targets of [performance.md](performance.md).

### Benchmark plan

`oe-viewer --benchmark <s> --offscreen --light-stress 150 --time-of-day 23:00
--lights off|legacy|enhanced <map>`, with `--light-shadows`, `--wet`, `--fog` and `--bloom` to
switch each feature (rain and fog forced on):

- 150 vehicles in a grid, cycling through the
  [reference vehicles](legacy/vehicle-lights.md#reference-vehicles) (BFERF and KH mounted;
  only the base ones without them), with blue, head, special and blinkers on, and persons
  with reflective clothing among them. `--light-worst` uses only the five-corona vehicle.
- Two camera phases: the whole grid on screen, then close along one row. The flash clock
  follows the frame number, so runs are comparable.
- The same map without the stress vehicles measures the night city alone, at noon and 23:00.
- Report: GPU time per frame for each setting and the difference to `off` (the budget table
  row by row), CPU time for the light records, draws, coronas, polygons and quads submitted,
  lights binned, the fullest cluster and overflows, chunks re-baked, allocations. Numbers go
  into [performance.md](performance.md).
- Screenshots: each reference vehicle with `--time <ms>` driving the flash clock, at two
  instants a quarter second apart, compared with screenshots from the original.

### Steps

Each is its own session, in this order.

1. **Legacy vehicle lights.** `model` light types; `codec::legacy` reader (binary and XML,
   counts checked against the survey); sim switches with switch-on times, per-light switch,
   `SetLightEnabled`, brake lights and blinkers from driving, lights in the `Snapshot`;
   `render/lights` with tests; the three drawing passes; viewer keys to switch blue lights,
   headlights and blinkers of the selection. Done when the reference vehicles look like the
   original in screenshots (compared by eye) and `--benchmark` on a freeplay map
   shows no allocations.
2. **Night and surroundings** (still the legacy look). Time-of-day light from the gradient,
   `DayCycle` and schedules, headlights at night, static lamps and windows merged per chunk,
   traffic and other switched lights of objects, legacy reflective materials. Done when a
   night map looks like the original in screenshots.
3. **150 vehicles.** `--light-stress`, the benchmark above on the reference desktop and the reference laptop,
   optimisation until the legacy targets hold, without visible change to earlier screenshots.
4. **Clustered core.** Compute shaders in `tools/compile_shaders.py` and the driver; expand
   and bin on the GPU; fire lights in the clusters; surface lights with their facing, light
   LOD, retroreflection, `lights: enhanced` for moving lights. Done when its budget rows hold
   (the tile bounds and depth pre-pass only if they do not).
5. **Baked light texture.** The per-chunk bake with occlusion, sampling, re-bake on events,
   static lamps in `lights: enhanced`.
6. **Hero shadows.** The shadow atlas, choosing the lights, the searchlight's lamp.
7. **Extras.** Bloom, then wet-road reflections, then light in fog and rain, each with its
   setting and budget.
8. **Extensions** (spec: "Step 8 spec" above). The sidecar file, lights with range and preset
   shapes, LED/halogen, rotating beacons with sweep and freeze, step patterns with head/tail
   wig-wags and sync, groups with priorities, `OELights`, legacy conversion, shadows baked while
   parked, a debug-HUD preview, a short page for modders. Done when a KH vehicle with a sidecar
   runs stage 1-3 and a traffic advisor with a rotating beacon at night in fog, a scene of many
   lit units holds its measured budget, and vehicles without a sidecar look exactly as before.

## Weather on surfaces

Stages 3 and 4 of [graphics-plan.md](graphics-plan.md), the ground session (D-120). What falls
(particles) and the storm are other sections; this is what rain and snow do to **surfaces**. All in
`lighting.glsl` ("Ground weather"), applied to every mesh the scene shaders light (terrain, roads,
buildings, vehicles); water is its own shader and gets none.

**Where it comes from.** The sim's wetness and snow grids ([sim.md](sim.md) "Weather", one byte per
8 m cell, renewed every 2 s) go to one small RGBA8 texture (`r` wetness, `g` snow) that the
renderer renews only when a byte differs from what it holds (`SdlGpuRenderer::upload_ground`; a
compare of 2 x 4,356 bytes a frame, an upload every ~2 s at most). The shader samples it bilinearly
by world position, so wet and dry areas show. `render::GroundWeatherFrame` (`FrameParams::ground`)
carries the grid, the settings and the constants that replace it: `--wet` and `--snow-cover`
(`wet_all`, `snow_all`), and `FrameParams::wetness` for a view with no grid (the editor). With no
wet and no snow anywhere the shader returns after reading a few uniforms (the renderer sets the
flags from the grid's contents).

**Rings.** `make_ripple_rings()` makes one tiling texture of 160 discs that touch no other: how far in, the
way out, and when in the cycle the drop falls. `ripple_slope` runs a ring with two waves behind it from
the middle of each disc, smooth at any frame rate, and which discs are hit changes every cycle with the
rain's strength. Two layers, four in the puddles of detailed rain, a fetch and a sine each; gone by 100 m.
It replaced a flipbook of 16 frames. An overcast sky is one grey, so the tilt alone shows nothing:
with detailed rain the side of a ring that leans away mirrors more and the other less (`wet_gloss`), and
lamps' images break up on the rings (`surface_ripple`). Detailed rain also has faint rings in the film on
hard ground, darker puddles that mirror more, with softer edges, and walls and leaves that darken, with
darker runs where water comes down. `--rain` without a simulation drives the rings too.

**Melting.** Snow melts on a surface only while it burns: `GpuInstance::heat` (the viewer sets it
on burning objects each frame). Char and damage stay dark after the fire and collect snow again.

**Per instance.** `GpuInstance::snow` (render/instances.hpp, the old reserved word of the 64-byte
instance; vertex attribute 7 is now `vec3 burn, heat, snow`): below 0 (the default) the instance is
ground, road or building and takes the grid's snow where it stands; 0..1 is its own snow on its
up-facing surfaces (a vehicle's roof, the simulation's value); 0 none. The viewer's `Scene::place`
gives 0 to people, vehicles (until the simulation view sets theirs), **open-house interiors** (non-ceiling parts of prototypes with a `Ceiling` list, and open-house floor meshes) and **static parts with a
footprint under 4 x 4 m** (props, trees, lamps): the prototypes have no type to tell a building from
a prop, so size stands in (decision of this session: it may later be replaced with a per-prototype
flag). Roads, pavements and terrain take the grid's snow. Static parts above the footprint get
`kSnowOnScenery` (-2): the grid's snow and wetness; roofs and tree canopies darken and gloss when
wet and whiten in snow, and only **flat, grey roofs** may hold a puddle (rule in the table below),
where terrain and roads (the default `kSnowFromGround`, -1) take puddles on their grey surfaces. Burnt or burning instances (`burn` or
`heat` above 0) keep no snow.

| Effect | Rule (`GroundWeatherSettings`) |
|---|---|
| **Wet ground** | `wet_quality` 0 off, 1 darker albedo (30%) and a subtle sky mirror that grows towards grazing angles (Fresnel; a quarter as strong on coloured ground such as grass, which only darkens), 2 also the lamps' streaks (the cluster loop's images, as before) and rain ripples. Only on flat surfaces (normal.z above 0.9), patchy while it dries (a noise threshold on the grid's value), none under snow |
| **Puddles** (`puddles`) | Standing water, only where the surface is **grey or black like asphalt or concrete**: a colour mask on the surface's own albedo (before the weather: saturation `(max - min) / max` under ~0.14 fading out by 0.30, luminance under ~0.30 fading out by 0.50, both soft so the texture's pixels do not show), multiplied with the noise and the wetness. Grass, dirt, sand and any coloured surface get none, however wet; no game data classifies anything. On terrain and roads (`kSnowFromGround`), and on **flat roofs only** (scenery with the world normal above ~0.97, about 14 degrees, fading in from 0.965; pitched roofs get none) that also pass the mask. Never on alpha-tested surfaces (foliage), props, people or vehicles. Wetness above 0.45 fills them (full at 1: up to about a quarter of the grey ground). Darker, mirror-like (sky at a strong Fresnel, much sharper lamp streaks), and at `wet_quality` 2 with rain falling, ripple rings ("Rings" above). No height lookup yet: noise stands for the low spots; SSR (stage 5) replaces the sky reflection |
| **Snow** (`snow_cover`) | Surfaces facing up (normal.z 0.55 to 0.85 for ground, roads and roofs; 0.78 to 0.93 for a vehicle's own) mix to snow white by the grid's cover, with a ragged edge from the weather noise (two octaves baked into one channel): patches at low cover, everywhere at 1 |
| **Water and shelter** | `render::WaterMask` (512 × 512 RGBA8 over the terrain) packs three channels into one fetch: `R` is mapped water (area grid 253), `G` is the rasterised liquid surface height (`z_min` + `g * z_span` in `fire_params.zw`) so only surfaces at or below the water surface are suppressed while bridges above a river keep snow, wetness and slush, and `B` is sheltered ground stamped from placed building roofs (`stamp_shelter_mesh`) so terrain and overlays inside buildings (including open houses with `kRoofOff`) stay dry and snow-free while the buildings' own roofs still collect snow. Vehicles parked inside an open house also stay snow-free (`update_vehicle_snow`) |
| **Slush** (`slush`) | `render::SlushMap` traces each visible, attached wheel between interpolated vehicle poses. The hub and radius set the path and width. Ruts reveal some road through compacted snow and fade in about four minutes. Airborne vehicles, hidden parts, stationary vehicles, jumps of 300 units or more per wheel and models without wheel parts leave none. Uses the viewer's wheel animation distance cutoff. Client-only, never replicated. |
| **Vehicle roof snow** (`vehicle_snow`) | The simulation's per-vehicle value ([sim.md](sim.md) "Snow on vehicles"), replicated; `SimView` writes it to `set_snow` of the vehicle's instances each frame |

With `--sim --snow-cover 1`, driving also leaves tracks on a dry simulation grid.
The track mask uses the existing ground shader sampler and weather rectangle. It aims for
six world units per pixel, capped at 4096 × 4096 (16 MiB R8). The first impression initializes
the GPU texture. Later uploads pack only changed 64 × 64 tiles into one transfer buffer.
The CPU stores pixels only for active tiles and fades them in roughly four-second steps
staggered across 32 groups.
Disabling Slush tracks or snow cover stops stamping. Low graphics disables slush by default.

`--snow-cover <0..1>` shows snow over the whole map without a simulation, `--wet <0..1>` the wet
ground; precipitation flags belong to the particle session.

**Cost** (`--measure-graphics`, 2026-12-17: KH freeplay, Ultra, 1280x720, rain 1, wet 1, whole frame
17.5 ms: `wet_quality` 0 saved 2.5 ms by day, 2.35 ms at night; puddles 0.15-0.3 ms, snow up to 0.4
ms). The pixel shader had five `value_noise3` calls (8 integer hashes each) and the procedural
ripples (8 hashes, `sin`, `exp`). It now does, in this order, and leaves as soon as it can:

1. Surfaces facing away from the sky (normal.z under 0.9 for wet, 0.55 or 0.78 for snow: walls,
   steep roofs, people's sides) leave before any fetch.
2. One fetch of the grid (none with `--wet`/`--snow-cover` constants); the water mask is read only
   where there is wetness or snow, the slush map only where snow is drawn on the ground. Bare, dry
   ground ends here.
3. **One** fetch of the weather noise (`render/weather_textures.hpp`): a 256 x 256 RGBA8 tiling
   texture made on the CPU at start-up, 2560 world units a tile, one scale per channel: patchy
   drying (r), puddle shape (g), snow edge (b), width of the lamps' images (a). Each channel is
   value noise with a mean of 0.5 like the one it replaces. It uses world xy, not 3D.
4. Ripples (`wet_quality` 2, rain falling; puddles, with detailed rain all hard wet ground): two to four
   fetches of a 512 x 512 texture, "Rings" above.
5. The Fresnel term is multiplications, not `pow`.

Expected: about 1.5-2 ms back at Ultra in the setup above (measured by the coordinator, not by the
author). Not done: one fetch for grid, slush and water together (they have different resolutions and
extents; merging means re-rasterising on the CPU whenever the slush changes).

Not done: wetness and snow ignore terrain height (puddles are noise, not the real lows), snow on
flat roofs follows the grid cell under the building, not a roof's own history, and a vehicle's snow
edge is a world-space noise, so it swims while the vehicle drives (it is melting then).

- **A grey sky in the rain** (2026-12-17). `FrameParams::overcast` (0 clear, 1 grey; rain alone 0.84,
  set by `apply_storm_sky`) takes the blue out of the sky mirrored in wet ground and puddles
  (`sky_radiance`, the `w` of the lighting block's `fog_color`) and out of the sky a missed SSR ray
  sees. Without it, puddles under rain mirrored a clear blue noon sky. `--rain` without `--sim` now
  darkens the sky as the sim's rain does (it used to make only the particles).

## Later: the visual target

- Lighting: physically based shading approximated from legacy materials, sun and
  sky with a day-night cycle driven by the maps' time-gradient textures, many
  dynamic lights (vehicle lights, sirens, fire, street lamps) through clustered
  shading.
- Shadows: sun shadows are built (a run-time cache of static shadows plus a
  per-frame layer for moving things, soft filtering, Off/Low/High; see
  [shadows.md](shadows.md), D-016). Shadows from local lights are baked for
  street lamps and real for a few hero lights ([Lights](#lights)).
- Ambient occlusion, bloom (designed under [Lights](#lights)), fog,
  anisotropic filtering. Anti-aliasing is built: [Anti-aliasing](#anti-aliasing).
- Water: built (D-030): the original's liquid textures, scrolled as the original
  scrolls them, under animated waves, Fresnel with a sky reflection, the sun's
  highlight, sun shadows, and color and transparency by the water's depth (read
  from the terrain's heights), Off/Low/High. Later: reflections of the scene (SSR
  or planar) and refraction as higher quality levels, a real sky to reflect.
- Decals and detail polygons: built (D-031), batched by texture, blended (decals and
  [replacement materials](modding/materials.md#replacing-the-painted-ground-with-a-material),
  lit and shadowed, as are detail polygons in the *Blend* mode, D-185) or multiplied (the other
  detail polygons: twice in the *Detail* mode, once in *Modulate*), pulled
  towards the camera by a fraction of their distance so they never fight the
  surface under them. Use a constant scale on clip-space Z across each triangle.
  The old minimum pull could double Z behind the eye, making large clipped floor
  polygons appear over parked trucks as the camera turned.
- [Translucent covers](formats/v3o.md#surface-opacity) draw after decals at their own depth,
  even with decals disabled. They test depth without writing it or casting solid
  shadows. Overlapping covers use mesh submission order.
- GPU particles: built for fire, smoke and water spray (see "Fire" below). Later:
  rain, dust, vehicle exhaust on the same emitters.
- A **classic** mode that keeps the original look (mod authors tuned colors to
  it) and a **modern** mode with the features above.
- Optional HD replacement packs through the native formats; never shipped by us.

Each feature has a performance budget and a quality switch; see
[performance.md](performance.md).

## Anti-aliasing

Edges come from two stages (graphics plan stage 1, [graphics-plan.md](graphics-plan.md), D-120):
**MSAA** in the scene pass (geometry edges; `--msaa`, resolved into the HDR target) and
**SMAA 1x** on the tone-mapped picture (texture edges that MSAA does not see: fences, leaves,
cables, hoses). No TAA: the shown image is never mixed with an earlier frame (D-120). Low uses SMAA
alone (`--msaa 1`), Medium and up both.

**Built (D-122):** `FrameParams::smaa` (`render::SmaaParams`, from `render::smaa_params(SmaaQuality)`,
default off). In `record_tonemap` (`sdl_gpu_renderer.cpp`) the tone-mapping pass, with the coronas, draws
into an RGBA8 texture instead of the output; `GpuSmaa` (`gpu_smaa.cpp`) then runs three passes:
1. **edges** (`smaa_edges.frag`, RG8, cleared, edge-less pixels discarded): luma of the sRGB-encoded
   picture, a threshold and local contrast adaptation;
2. **weights** (`smaa_weights.frag`, RGBA8, cleared): for every edge pixel, search along the edge for
   the line's ends (horizontal and vertical, and diagonals on High), then the covered area from the
   area texture with the search texture's help, and corner rounding on High;
   The edges pass also marks its pixels in a D16 target, and an equal-depth test skips all others before
   their shader runs (0.4 → 0.08 ms at 3440 × 1372);
3. **blend** (`smaa_blend.frag`): each pixel is mixed with the neighbour its weights point to, written
   to the output; the game interface and then the debug HUD are drawn over it, unsmoothed.

| Setting | Threshold | Search steps | Diagonal steps | Corners |
|---|---|---|---|---|
| Off | | | | |
| Low (the reference's "medium") | 0.1 | 8 | none | untouched |
| High (the reference's "high") | 0.1 | 16 | 8 | rounding 25 |

- **Live changes.** SMAA uses shader uniforms. MSAA switches pipelines between frames.
  Screenshots also use `oe-viewer --smaa off|low|high` (default high).
- **Memory:** colour RGBA8 + edges RG8 + weights RGBA8 and the D16 mask at the output's size (12 bytes
  per pixel, about 25 MB at 1920 x 1080; `FrameStats::smaa_bytes`) and 180 KB of lookup textures.
- **Cost: to be measured** (docs/performance.md "SMAA"); expected well under 1 ms at 1080p on the
  reference laptop, as the weights pass only runs its searches on edge pixels.
- **Not done:** SMAA's temporal and predicated modes; separate on/off for the diagonal and corner
  parts (they follow the setting).
- **Source:** our port of the reference (MIT), tables from its published bytes: D-122,
  `third_party/smaa/README.md`.

## Photographic shading

**Graphics → Appearance → Scene style** is shared by the game and viewer.
Classic is the default in every tier. [Mod shaders](modding/graphics.md) replace individual GPU stages.
Override with `--style classic|photographic` or change the style live in **F12 → View → Graphics**. Ray tracing is independent. A ray diagnostic
view temporarily bypasses the photographic lighting and tone curve.

The photographic path keeps the map's time gradient. It separates sky fill
and direct sunlight, with cooler shadows and warm diffuse sunlight. The sun
also drives a GGX highlight on vehicle paint and glass. Rigid vehicle parts
carry a tag in the unused bone index of their instance (`kRigidVehicle`). Skinned actors retain
their palette index. A clear coat comes only from what the data says: a material's surface
shine, a glass material, or a dark upright surface of a house (prototypes under the folders of
the compat list `house_prototype_folders`); brightness alone makes nothing on a car glass. Reflections use the sky or the latest ray hit. A
reduced contribution from the original reflection map keeps authored highlights.

[Authored maps](modding/materials.md) provide normal, height, roughness and
response on terrain, overlays, liquids and rigid or skinned meshes. Close-up
parallax fades with pixel footprint. Dark neutral ground collects
snow later than rooftops. Leaf cards retain some of their texture through
frost. These are visual approximations and leave traction, fire and weather
state unchanged. Dark paving can be classified as asphalt.

The tone pass estimates contact shading from four opposing sample pairs in
the resolved camera-distance buffer before adding fog light and bloom. It
fades each pair out as the depth jump grows from 0.75 to twice its sample
span (span capped at 24 world units). This keeps the ground behind a
person from picking up a dark outline at close zoom. Some contacts near screen edges or behind
foreground objects can be missed. Bright pixels (lamps, fire) are not darkened.
The display curve (`photographic_curve`, D-161) is a camera's: a soft toe, middle grey (0.18) lifted to
0.20, a long shoulder to white at 6. Each channel bends by itself, so bright light fades towards white, and
part of the hue is kept for coloured beacons. The interface is drawn afterwards.
No new full-resolution render targets or mod assets are required.

## Material maps

Materials made in the editor ([format](formats/native-material.md), [for modders](modding/materials.md), D-198) are drawn by the full
surface shaders with a real-time subset of Blender's Principled BSDF: GGX, Smith and Schlick over Lambert, metallic workflow, clear coat,
emission, translucency.

- **Textures** (`oe::materials::convert`): base colour as BC7. The rest takes two more: normal XY as BC5 with occlusion, roughness, metallic
  and height as BC7, or, with an emission map, two BC7 (`convert.hpp` has the layouts). Mips of the data are averaged as data; where
  normals average away, the roughness grows. All three are streamed like other textures.
- **Size**: a picture of up to 16384 px is shrunk to what one repeat can show, 512 px a metre, 512 to 4096 px (up to 8192 only if the
  material says so). One conversion runs at a time. The results are kept in the player's cache folder (4 GB, by the pictures' content);
  a baked mod has them ready.
- **Values** (sliders) are uniforms (`render::SurfaceValues`, `map_*` in `material_maps.glsl`), not baked in, except in layered materials:
  layers are mixed once, at conversion, and cost nothing to draw.
- **Height**: parallax occlusion in 4 to 16 steps, fading out where the relief is less than about a pixel deep. The relief shades itself
  from the sun (4 steps), and low places get less light from the sky. Silhouettes stay flat. An import sets the depth by how much of its
  range the height map uses.
- **Rain**: water rises out of the joints by the height map (`material_holds`, `material_flooded` in `lighting.glsl`), lies flat and hides the
  relief under it. Ground materials write their own reflection data (`material_pipeline`); other overlays leave that of what is under them.
- **What a material covers is not lit** (D-199). `MaterialMaps::solid` marks batches that are opaque and nowhere faded. They are drawn before the
  terrain, the topmost first, and leave a rank in the stencil that keeps the ground below from being shaded (`order_ground`,
  `create_cover_pipelines`). They and their soft edges use slim shaders (`ground.frag`, `ground_blend.frag`).
- **Painted ground** (`render/ground_paint.hpp`, `apps/oe-viewer/paint_surfaces.cpp`): per chunk and material, fully covered cells joined into
  rectangles, and blended cells at the edges. Order from the ground up: multiplying detail polygons, paint, polygons with a colour or
  material, roads, markings, decals.
- **Break-up**: *natural* mixes two places of the picture by noise (two reads a map instead of one), *patterned* only varies the tone.
- **Lamps** (vehicle lights, searchlights, street lamps) make highlights on mapped materials (`add_glint`), old `.surface.png` pairs too.
  Unmapped surfaces are lit as before.
- Detail polygons with a material are laid by the world in metres, follow the terrain and replace the ground's colour. Their soft border can
  follow the height map (`edge_blend`). Polygons with a picture are drawn as before.

The older `<texture>.surface.png` and `.response.png` pairs keep their layout and are still uploaded uncompressed (limit 512 MB).

## Map markings and object depth

Terrain chunks, road surfaces, map overlay batches and the floors of open houses (models in
`OpenHouses/` with "floor" in their name) set `RenderMesh::ground`. Maps lay decals on such floors
(dirt in AUBMP's `factory03`), which are models and would otherwise be drawn over them.
The scene pass draws opaque ground, detail polygons and layered map paint before
shading objects. Paint writes no depth, so rigid and skinned objects test against
the road itself even when the map author raised a marking above it. The optional
depth pre-pass still covers both ground and objects. Object overlays such as
lit windows follow the objects.

## Looks

Light and colour from `look.toml` files ([modding/look.md](modding/look.md)). The parameters are one
list, `OE_LOOK_PARAMS` (`model/look.hpp`): reader (`codec/native/look.cpp`), weather and time blending
(`render/look.cpp`) and the F12 panel follow from it. `render::apply_look` changes the frame's sun,
sky, bounce, background, exposure and bloom on the CPU; haze, cloud shadows and grading are in the
tone-mapping pass (`shaders/look.glsl`), so the scene shaders are untouched. The viewer and editor use
`LookView` (`apps/oe-viewer/look_view.cpp`). The engine's own look is
`data/engine/OpenEmery/look.toml`, built into the program, for the photographic style only: classic
without a mod's file looks as before. Auto exposure follows the time-of-day light, not the pixels on
screen, so it cannot pump and screenshots repeat.

**Colour presets** (D-161, `render::LookPreset`, the setting `appearance.colour_preset`, `--colour <name>`)
are look files in `data/engine/OpenEmery/Looks/`, built into the program. `LookView` lays the chosen one
over the mods' and map's files and under `--look` and scripts; it also shows with **Light and colour** off.
To add one: the file, its name in `src/codec/CMakeLists.txt`, `LookPreset` and `kLookPresetNames`.

## Sky

Built (D-162): a sky with sun, moon, stars and clouds for every hour and weather, or a mod's pictures,
behind the scene and in what mirrors it. What modders set: [modding/look.md](modding/look.md) "The sky".

- **`render::apply_sky`** (`render/sky.hpp`), after `apply_look`, fills `FrameParams::sky`. Sunrise and
  sunset are where the map's sunlit gradient column is a quarter of the way up (`sun_cycle`; `day_cycle`,
  which lamps and windows use, asks for a fixed brightness and is wrong for dim gradients). The sun
  follows half a sine to `sun_height`, at the azimuth of the map's light, because shadows do not move.
- **Brightness.** Everything in the map is in units of the sky's own mean, and `SkyFrame::strength`
  (the map's sky light) scales it when drawn. Mods' gradients stay in charge, and a lightning flash or
  another exposure redraws nothing.
- **Air:** single scattering in 12 steps, with a constant share for the rest. `clear_sky` is in C++ (the
  mean, the horizon's colour, the sun's) and in `shaders/sky.glsl`: **change both together.**
- **The map** (`GpuSky`, `shaders/sky_map.frag`): the upper half of the sky on a square (`sky_dome.glsl`),
  RGBA16F with mip levels, 256 (Low), 512 (Medium) or 1024 (High) a side. 1/64 of it is drawn per frame,
  all of it when hour, weather or picture jump. Alpha is how much of the stars and the sun shows. The mip
  levels, made once a round, are the blur of rough surfaces.
- **Clouds:** a layer from 1.3 to 3 km, marched through a 64³ noise made on the CPU while the map loads
  (evenly spread, so `cloud_cover` is about the share of sky covered), with four samples towards the sun or
  moon. Four neighbouring texels start a quarter of a step apart, and `sky.frag` averages squares of two by
  two, which removes the pattern.
- **Behind the scene** (`shaders/sky.frag`): a full-screen triangle at the far plane after the solid
  surfaces, so only empty pixels pay. Disc, moon and stars are drawn here at the screen's sharpness. Below
  the horizon it is hazy land. Orthographic cameras draw none.
- **Mirrored:** `sky_radiance(dir, roughness)` in `lighting.glsl` for surfaces and water, and the same map
  in `ssr_composite.frag`. The surface shaders use all 16 samplers; the weather noise and the rain rings
  share an array texture to make room.
- **Pictures** are stored as RGBA8 (square roots with a shared factor, `encode_sky_image`), measured without
  their sun and fitted to the hour's brightness.
- **Off** (`--sky off`, the setting **Sky**, or `sky.on = 0`): the plain gradient as before.

## Dynamic ray tracing

In **Options -> Graphics -> Ray tracing**, select GPU or CPU. All presets leave
tracing as it is, and it starts off. The viewer accepts `--raytrace gpu|cpu|off`
on maps with terrain, model previews and vehicle lineups.

**Settings** (`render::RaySettings`, saved under `[ray_tracing]`): mode, quality,
and one switch each for sun shadows, reflections, global illumination, emergency
lighting and ground ambient occlusion.

| Quality | GPU rows / bounce rays / occlusion tiles per update | CPU |
|---|---|---|
| Low | 144 / 2 / 8 | 56 / 1 / 1 |
| Medium | 216 / 3 / 16 | 72 / 2 / 1 |
| High | 288 / 4 / 24 | 96 / 3 / 2 |

The width follows the camera's aspect ratio, rounded to 8 and held to 64 to 640.

**Code.** `src/render` holds everything that needs no GPU: `ray_scene` (the
`RayBackend` interface and a CPU tracer), `ray_lighting` (`RayTracer`, which
turns a `RayInput` into the lighting planes, and `RayWorker`, one persistent
thread), `ray_ao` (the occlusion grid) and `ray_shared.h` (constants shared with
the shaders). `src/drivers` implements `RayBackend` on Metal and Vulkan.
`apps/oe-viewer/ray_view` only gathers the scene and uploads the result.

**Geometry.** Every visible instance of the scene with a registered mesh is
traced: scenery, vehicles with their doors, burnt models, morphed and rebuilt
meshes, hoses, water and the terrain exactly as drawn. The 96 skinned meshes
nearest the camera (within 8000 units) are traced in their current pose, farther
ones in the bind pose. Cut-out materials are alpha tested through 64 x 64 masks.
Panes and water receive rays from the camera only. Particles, fire, decals and
other blended effects are not geometry and are not traced.

Each mesh keeps its own bottom-level structure, built once and again when its
vertices change. Every update builds only the top level over the instances, so a
moving vehicle costs a transform. The CPU tracer does the same with one SAH BVH
per mesh under a BVH over the instances, stops at the first hit for shadow rays
and runs on a pool of up to eight threads.

**Lighting.**
- **Sun shadows** combine traced visibility with the usual shadow map. Off by default: at
  the traced resolution they are coarser than the maps and smear thin things into blobs.
- **Reflections** follow the reflected view ray and read the texture where it
  hits. Wet roads, paint, glass and water blend the result with existing light.
- **Global illumination** is one diffuse bounce with cosine-weighted rays whose
  directions change every update. It is averaged over up to 12 updates, rejected
  where another surface or a moving object is seen, then smoothed.
- Hit surfaces are lit by the daylight or sun and sky, snow, burn marks and the
  map's point lights of that frame. Street lamps baked into the map are not
  sampled at hits.
- **Emergency lighting** needs the enhanced light look. It takes the nearest
  active vehicles (12 on the GPU, 6 on the CPU). Each uses one origin for its
  flashers. A blocked path removes direct light and the wet-road streak; with GI,
  24 rays around the vehicle find upright surfaces and a clear return path adds
  their bounce. The raster shader multiplies this by the lamp's current colour
  and flash. It does not depend on the emergency shadow map setting.

**Result and reuse.** The tracer returns six stacked RGBA8 planes (colours are
square-root encoded up to 8, lamp transfer up to 4; view depth is 16-bit
logarithmic). Fragments reproject into the traced view and reject samples whose
depth or normal differs. When a traced caster has since moved or gone, its shadow
and reflection are removed from the picture until the next update. Updates come
at most every 33 ms on the GPU and 100 ms on the CPU. Screenshots wait for the
update of the captured frame. Thin objects can disappear at low resolution.

**Devices.** `triangle.query` compiles to Metal intersection queries and Vulkan
SPIR-V. Metal needs a GPU that reports ray tracing support. Vulkan needs 1.2,
buffer device addresses, ray queries, acceleration structures and deferred host
operations. The driver takes the GPU that draws when its name is known, else a
discrete one first. Buffers are kept between updates, rays go in batches of
65,536 and every wait has a timeout. When the device cannot be used, or fails
three times, tracing continues on the CPU and the reason is shown in the game and
in **F12 -> View -> Ray tracing**. `-DOE_RAY_TRACING=OFF` builds without the
native backends. There is no Direct3D 12 backend (SDL draws with Vulkan on
Windows).

The F12 panel also freezes updates and shows counts, sun visibility, reflections,
diffuse light and emergency paths (red for blocked, cyan for wall returns).
`--ray-debug sun|mirror|bounce|lamps` selects the same views in screenshots.

## Ray-traced ground ambient occlusion

With tracing on, maps darken the ground and lower walls where nearby scenery
blocks the sky (switch `sky_occlusion`, on by default). `render::RayOcclusion`
keeps a square grid over the terrain: up to 1024 cells a side on the GPU and 256
on the CPU, no finer than 16 units. Each cell sends 16 cosine-weighted rays of up
to 800 units against the standing geometry with the same tracer as the lighting.

The grid is baked in tiles of 32 x 32 cells on the ray thread, nearest first, a
few tiles per update (all of them for a screenshot). When standing scenery
appears, goes or moves (fire, demolition, streaming), the tiles around it are
baked again. It can be switched on at any time and is freed when tracing is off.

Mesh lighting interpolates ground height and occlusion from four cells and fades
the effect with height. Direct sunlight, lamps and emissive light keep their
strength. One height per cell means a bridge deck and the road below share a
value, and features smaller than a cell are blurred.

## Reflections

Screen-space reflections (graphics plan stage 5, [graphics-plan.md](graphics-plan.md), D-128) on
wet ground and puddles, water, glass (building and vehicle windows) and glossy car paint. The settings are
`render::ReflectionSettings` (quality Off / Low / Medium / High and one flag per surface kind), mapped to
the pass's values by `render::ssr_params` (`render/ssr.hpp`); `oe-viewer --ssr off|low|medium|high` changes
the quality. Tiers: Low off, Medium Low without car paint, High Medium, Ultra High.

**The passes** (between the scene and the fog and bloom: `gpu_ssr.cpp`, `shaders/ssr_*.frag`;
`SdlGpuRenderer::record_scene` calls it after the particles). Full-screen fragment passes, made cheap in
D-129 (the first version, a Hi-Z pyramid of five passes and a 48-step walk through it, cost 2.35 to 2.8 ms
at 720p in `--measure-graphics`):
1. **Trace** (`ssr_trace.frag`), at a fraction of the frame (`divide`): for one pixel of each block, if its
   reflectance and roughness say it reflects (the first fetch ends the pixel otherwise), the reflected ray
   is marched in screen space straight through the scene's distance target: a few long steps (at least 3
   frame pixels, at most `max_steps`), the ray's depth compared with the surface's, a start moved by an
   interleaved gradient noise so the steps' banding becomes grain, and at the first step just behind a
   surface (by less than its thickness: the quality's, 3 % of the depth, and the step's length) a 3-step
   binary search for the crossing. Output: the lit scene's colour at the hit times how sure the hit is
   (fading near the frame's edge and the ray's end), and that share as alpha; 0 on a miss. The composite
   decides what stands in for the rest.
2. **Resolve** (`ssr_resolve.frag`), **High only**: the trace takes one of the block's four pixels per
   frame; this blurs it a little and mixes it with **the history of this buffer only** (last frame's
   result, moved by last frame's camera, rejected off screen, after fast motion and outside the colour
   range of its neighbours). The shown picture has no history (no TAA, D-120).
3. **Composite** (`ssr_composite.frag`), at full size: takes the surface's own normal, reflectance and
   roughness (so edges stay sharp: only the colour comes from the small, bilinearly upsampled result),
   and weighs the reflection. **Glass and paint:** Schlick's Fresnel times `strength`, `scene * (1 - w) +
   reflection * w`, the sky where the ray hit nothing. **Ground and water** (what faces up, D-160) hold
   their mirrored sky in the lit colour already, so only where the trace hit something 85 % of that sky is
   taken back and the hit added, weighed by `water_fresnel`; seven taps smear the image up and down the
   screen by the roughness. Pixels that do not reflect or are sky are left alone.

| Quality | Trace size | Samples | Longest ray | History | Passes |
|---|---|---|---|---|---|
| Low | frame / 4 | 10 | 3000 units (48 m) | none | trace, composite |
| Medium | frame / 4 | 16 | 5000 units (80 m) | none | trace, composite |
| High | frame / 2 | 24 | 8000 units (128 m) | 0.8, jittered pixel | trace, resolve, composite |

Thickness 50 units plus 3 % of the depth plus the step; hits fade over the outer 12 % of the frame and the
last 30 % of the ray; reflected light is clamped to 24 (a lamp or flame does not leave a firefly). All values
are shader uniforms, so changing the setting needs no new pipeline. Thin things (a lamp post, a wire) can be
missed between two steps; that is the price (D-129).

**What the pass reads from the scene pass: the `reflect` target (phase 2, written, not compiled).** RGBA8,
the scene pass's third colour target (multisampled and resolved like the HDR colour): `rg` the world normal
(octahedral, `shaders/ssr_normal.glsl`), `b` the reflectance at normal incidence F0 (0 does not reflect),
`a` the roughness; cleared to 0. It is always allocated and written (4 bytes per sample of the scene
pass, also at Off: a shader that writes a target the pipeline does not have is not portable across
Vulkan, D3D12 and Metal); the surfaces write F0 0 when `FrameParams::ssr` is off. With `--ssr-depth-only`
(debug) the pass ignores it: normals from the distance, every up-facing surface wet by
`FrameParams::wetness` (use `--wet 1`). Reasons and the alternatives: D-128.

**Phase 2: who writes what** (`lighting.glsl`, `mesh_fragment.glsl`, `water.frag`; the lighting block has
`reflect_flags.x`, the `SsrSurface` bits that are on, so a switched-off kind writes F0 0):

| Surface | F0 | Roughness | Normal | Where it comes from |
|---|---|---|---|---|
| Wet ground (bit 1) | `wet_reflectance`: 0.04 on roads (dark grains more, light ones less), 0.11 in puddles, times `shine` | `wet_roughness`: 0.55 on roads, 0.12 in puddles, towards 1 where `shine` is low | the ground weather's `mirror_normal` (puddle ripples) | `evaluate_lighting`, from the weather grid's wetness and the puddle mask of `ground_weather`; wet grass has a low `shine`, dry ground none |
| Water (bit 2) | 0.05 at the shore fading to 0 | 0.05 | the wave normal | `water.frag`; it also writes its own **distance**, so a reflection starts at the water |
| Glass (bit 4) | 0.06 | 0.04 | the surface normal | a guess: very dark (luma under 0.03 to 0.07) and not facing up (windows, windscreens) |
| Car paint (bit 8) | 0.05 | 0.3 | the surface normal | a guess: any other surface of an instance that has its own snow (vehicles; props and people share it) |

Not written (F0 0): foliage (alpha-tested), overlays and details, unlit materials, burning surfaces. The data
carries no glass or paint flag, so those two are guessed (a black tyre can read as glass, a person as paint);
a `Material` flag set by the loader would be exact (open). A surface with a
[material response map](modding/materials.md) writes its authored reflectance and roughness instead of the
guess, under the same rules of who reflects (bits 4 and 8), and not where snow, char or fire cover it.

**Pipelines:** every scene-pass pipeline has the third target: written by the opaque, alpha-tested and
post-pre-pass shading pipelines and by water (replacing, not blending, with the distance target too); masked
(write mask 0) in the depth pre-pass, overlays, details and the lit polygons of `gpu_lights`.

**Limits:** orthographic cameras (the editor's side views) get nothing; things off the screen reflect as the
sky colour; roughness only weakens the reflection and softens it with the resolve's blur (no cone tracing);
particles are in the scene the trace sees and lie over the reflection they are in; several targets drawn
in one frame (the editor's viewports) share one history, which the motion test rejects.

**Cost: to be measured** (docs/performance.md "Screen-space reflections").
- **Who reflects** (project decision, 2026-12-17). People never reflect: their dark clothes passed the glass
  guess (very dark, not facing up) and mirrored like windscreens. `skinned.vert` sends the heat as
  `-1 - heat`, and a negative value marks a person in `mesh_fragment.glsl`. A vehicle's or prop's glass
  and paint (an instance with its own snow) reflect only in heavy rain, fading in from rain 0.5 to 0.9;
  buildings' windows always.

## Weather

Graphics plan stages 3 and 4 ([graphics-plan.md](graphics-plan.md), D-120). This section is the
**falling precipitation**: rain streaks with splashes, and snow flakes. Wet ground, puddles, the snow
overlay and vehicle roof snow are the ground session's (`lighting.glsl`), lightning and thunder the storm
session's. What falls and how hard is the sim's weather ([sim.md](sim.md) "Weather"); the settings only say
how it is drawn.

**Where it is.** `render::build_precip_frame` (`render/precipitation.{hpp,cpp}`, no GPU, tested in
`tests/render/test_precipitation.cpp`) turns the weather (`PrecipitationInput`: rain and snow 0..1, wind in
m/s, the clock, the focus, the lamps), `GraphicsSettings::precipitation` and the frame into a
`PrecipFrame` of about forty numbers. `FrameParams::precipitation` points to it; null or `!active()` means
**no pass and no draw**. `GpuPrecip` (`gpu_precip.cpp`) draws it, in `record_scene` after the fire particles
and before the fog and bloom passes, so bloom and SMAA see the rain. Without a GPU pipeline (it could not be
made) frames are drawn without it, with a line in the log.

**Stateless, world-stable particles.** As the fire particles (D-070): nothing is spawned, stored or read
back; the vertex shader computes each particle, the CPU uploads one uniform block per draw (about 0.6 KB,
about 3.2 KB, under the 4096-byte limit).
- **Cells.** The world is tiled in cells of a constant 8 m. A cell's particles come from a hash of
  (cell x, cell y, index in the cell), so **a particle's place never depends on the camera**: panning,
  turning and zooming change only which cells are drawn (a 13 x 13 grid around the focus, the point the
  camera looks at, `scene.camera.pivot`, so a high strategy camera still sees rain on the ground) and how
  far out they fade (from 31 m to 48 m from the focus). `max_particles` is a **density** (flakes per
  65536 m³ at snow 1; 65536 is one flake a cubic metre, which is heavy snow).
- **Culling and thinning (CPU, per frame, no allocation).** Each cell's box (24 m tall, 1 m wider) is tested
  against the five planes of the view frustum (read from `projection * view`) and against the fade circle;
  cells that cannot be seen are not drawn at all. A far cell keeps fewer particles: for rain `45 m / distance of its
  middle from the eye`, never under 0.3, for snow `(10 m / distance)²`, never under 0.04 (flakes are
  small, so the screen holds about as many per ring of distance beyond 10 m), and the rest are up to twice as opaque.
  The share falls smoothly with the distance, so no particle pops. The visible cells go to the vertex shader
  as one list in the uniform block (`PrecipCell`: cell, first instance, particles; at most 169), and a draw
  has exactly the visible particles as instances; an eight-step binary search finds an instance's cell. This
  changes only whether a particle is drawn, never where it is.
- **Motion.** Fall and wind move every particle by one displacement (`PrecipState`, kept by the viewer and
  added up frame by frame from the weather's clock, so a gust bends the paths instead of jumping the
  field); a particle wraps inside its own cell, in x and y at the cell's sides and in z between the
  cell's bottom (6 m under the focus' height rounded to 8 m) and 24 m above it. The height is taken
  modulo 24 m from the world's zero, not from the bottom, so a step of the bottom moves no particle. Only
  time and wind move a particle. The clock is the game clock (`time_ms`, stopped by a pause, the frame
  number in a benchmark), never the camera's.
- **Count.** `snow * density * max_particles / 65536` flakes a cubic metre (rain: a quarter of that, drops are
  bigger; both may fall at once, two draws), so a cell (8 x 8 x 24 m) holds `count * 1536 / 65536` (1536
  flakes at Ultra in snow 1). The per-cell count is fractional: particle `j` of a cell shows with `min(1, per_cell - j)`, so a changing intensity
  fades particles in and out. Below 0.004 intensity nothing is drawn.
- **Near the eye.** Nothing nearer than 1.5 m is drawn, fully there from 3 m (no huge discs or streaks in
  front of the lens). Colour is capped at 0.6 of the bloom threshold (`0.6 / exposure`), for rain and snow
  alike: particles are never lights. Only a glint passes it.
- **Rain.** A quad stretched along the drop's velocity (9 m/s, tilted by the wind: 0.6 of the wind speed,
  the angle capped at 0.8 of the fall speed), `0.05 s` long, at least 5 pixels and at most 8 % of the
  distance; half a width of 1.4 cm, never less than 0.6 pixel (a thinner streak is widened and made
  fainter). A round head, a fading tail. Opacity 0.32, mostly added light. Lamp light at a gain of 0.5.
- **Snow.** Camera-facing quads: falling aggregates 2.5 to 6 cm across (radius 0.6 to 1.4 of 1.4 units), **clamped on screen to 1.4 to 12 pixels across** (a smaller
  one is fainter instead). **Shapes (D-124):** a flake whose true size covers at least 5 pixels across takes
  the shape of a snowflake from a small atlas (`render/snowflakes.hpp`, `snowflake_atlas.cpp`: 8 x 8
  procedural six-fold flakes of 32 x 32 pixels, R8, 64 KB, written by `tools/gen_snowflakes.py`): a cell
  picked from its hash, a random turn about the view axis, a slow spin, and a slow tumble (the quad
  squeezed along one axis by `|cos|` of a turning angle, at least 0.3). A smaller flake stays a soft dot.
  The colour is the same diffuse, capped one either way; a flake drawn 6 pixels across or more takes a
  shape (at most 20 pixels), smaller ones are a soft dot of 1.4 to 6 pixels. The atlas has four mip levels
  (32 down to 4 pixels a cell, box filtered, made when it is uploaded) and a little contrast in the
  fragment shader, so the arms survive at 6 to 20 pixels instead of filtering into a round blob
  (playtest feedback, 2026-12-17: "the snow is still just a white circle"). 1.2 m/s, carried by 0.85 of the wind (at most 6 m/s), a gentle sway. A flake
  is a white diffuse thing, not a light: colour = 0.8 x (ambient + sun while up x 0.75 + lamp light x 0.4
  at the flake), capped as above, so at night flakes are dim grey-blue except by a lamp. One flake in
  thirty has a rare, short glint (up to 1.5, for a fraction of a second every few seconds). Sway and glint
  use whole-number turns per 600 s of the wrapped clock (`PrecipFrame::time`).
- **Ground and roofs.** There is no depth buffer in the pass. `precip.vert` reads the scene's distance from the
  eye (the target the fire particles use) once, at the particle's own pixel, and drops the particle when it
  is behind a surface: it fades out over 0.5 m as it reaches one, and "stops" on whatever the camera sees,
  with no terrain or roof heights. The fragment shader reads no scene distance. (A streak is tested at its
  head.)
- **Splashes** (`precip_splash.vert`, behind `splashes`, rain only, perspective only). **World-stable
  and faint** (playtest feedback, 2026-12-17: the first version's big rings looked bad, slid with the camera and
  were far too many; then the faint version was too few to see). A world grid of 3 m cells, 17 each side
  of the focus' cell (51 m), 8 slots a cell (2312 instances); a slot shows a splash in a 0.3 s cycle with
  a chance of 0.8 x rain x density, at a
  point of its cell picked from a hash of (cell, slot, cycle). The camera decides nothing about where a
  splash is. Its height: walking a vertical line through the point from 30 m above the focus to 30 m
  under it, 2 m a step, until the point goes behind what the camera sees, then seven halvings; the point
  must then lie on the seen surface (within 3 % of its distance), and that surface must face up (normal z
  at least 0.8, from two neighbouring pixels). So ground, roofs and car roofs get splashes, and a point
  hidden behind a wall gets none. A small speck with a hint of a ring, 11 cm at most (at least 1.2
  pixels), see-through: it only adds light (alpha 0, nothing of the ground is covered), at 0.5 fading
  with its age, lit 1.5 times as bright as the ground it lands on (spray catches the light), so it
  reads as a faint translucent fleck on roofs, roads and water. Puddles get their own ripples from the
  ground shading (`lighting.glsl`), not from here.
- **Far rain and snow** (`precip_far.frag` + `precip_far_composite.frag`, `far_layers`, Low 3 / Medium 4
  / High 5 / Ultra 6, `--far-layers`). The near particles fill a box of about 100 m around the focus;
  from a high camera that box is a patch of rain in a dry city (playtest feedback, 2026-12-17). The far pass
  draws rain over the whole view without a particle: per pixel and per depth band (30 m from the eye,
  each 1.5 times farther), the ray's point at that distance picks two world cells (1, 2, 4 or 8 m, with
  stacks of 3 to 24 m, so the near particles' wrapped phase moves them too), each with one drop or none
  from a hash; the pixel is lit where the ray passes within a fraction of a pixel of that drop's streak,
  in front of the scene. World-fixed like the near drops; a drop fades out as the band's point leaves its
  cell, so nothing pops. Drawn at **half the width and height** into its own target and laid over the
  picture with one bilinear read: measured 3.0 ms at full size, 0.47 ms at half size (KH freeplay, Ultra,
  1280 x 720, reference laptop, `--measure-graphics`). The far precipitation target always uses
  RGBA16F. Its alpha stores coverage for the composite. Reusing the scene's packed R11G11B10
  format makes even clear pixels sample with alpha 1, replacing the scene with black between drops.
- **Light.** Sun and sky as the frame has them (as `FireEffects::set_sky`), plus a few lights taken from
  the frame by `build_precip_frame`: the **8 lights nearest the focus** out of the frame's point and spot
  lights (fires) and the fixed lamps of the lamp map (`LampMap::lamps()`, scaled by the lamps' strength:
  zero by day, so day costs no lamp work). A drop or flake near one glows (`(1 - d / range)^2` times the
  light, capped), and the bloom spreads it, so a street lamp in rain gets glittering streaks. The
  cluster light grid is not read: eight lights cost nothing, and the fog pass (light in rain, halos and cones)
  already lights the air itself. The glow is per particle, not per pixel; lamps farther than the 8th do
  not light the rain.
- **Detailed rain** (D-159; `detailed_rain`, High and Ultra, `--rain-look simple|detailed`; rain only, the
  bullets above are the simple look and all of the snow). The same stateless, world-stable particles with
  these differences:
  - *Streaks:* 5 times the drops of the simple look, of every size (most small and faint, few big and bright), smeared over 0.035 s,
    2 to 8 mm wide and so nearly always a pixel wide and fainter for it. Within 14 m of the eye they go out
    of focus: wide and pale. Brightness wobbles along a streak, directions differ a little.
  - *Light* (`precip_light.glsl`): every lamp instead of the nearest eight. The vertex shader reads the
    ground light grid (at most 24 lights of the cell, with their beam shapes) and the lamp map. Water bends
    light forward, so a drop in front of a lamp flashes and one beside it glimmers (`drop_phase`).
  - *No splashes* (D-160): the rings on the ground show where drops land. Crowns on top of them looked
    pasted on.
  - *Air* (`precip_far.frag`): finer far drops, two nearer bands while the eye is far from the particle
    box, a grey veil (`1 - exp(-distance / 450 m)` in heavy rain) in sheets that drift with the wind, and
    puffs of spray over hard ground.
  - *Surfaces* (`lighting.glsl`, bit 2 of `ground_flags.y`): "Rings" under "Weather on surfaces".
- **Orthographic views** (an editor axis view): rain and snow work (the pixel size is a constant), splashes
  are not drawn.

**Settings** (`PrecipitationSettings`): `on`, `density` (0..1), `max_particles`, `splashes`, `detailed_rain`. Tiers (Low /
Medium / High / Ultra): 24576 / 40960 / 49152 / 65536, density 0.9 / 0.9 / 1 / 1, so the flakes of snow 1 are
0.34 / 0.56 / 0.75 / 1 a cubic metre, splashes off on Low. **Expected look (snow 1, Ultra, a low camera 12 m
from the focus on a 1280 x 720 frame): about 3000 to 6000 flakes drawn, a third of that at Low**; snow 0.3 is light. Flags: `oe-viewer --rain <0..1>`, `--snow <0..1>`, `--wind <m/s>,<degrees>` (degrees
counter-clockwise from +X, the direction it blows towards), `--splashes on|off`. With `--sim` the
simulation's weather (the snapshot's `weather_now`: rain, snow, wind) drives it; a flag replaces just that
value. The View/Graphics panel shows the settings (they come from `visit_graphics_fields`); the weather itself
is Sim/Weather. Screenshots: `--rain 0.8 --wind 8,30 --time-of-day 21:00`, `--snow 0.6`.

**Cost and optimisation.** Four vertices a particle (triangle strip), the visible cells' particles only (the
frustum test and the thinning above), no hidden-instance early-outs, a fragment shader with one texture
read at most (the atlas, for a shaped flake) and no loop, no vertex or index buffer, and per frame one
uniform block of about 3.2 KB per kind (the 8 lights, the cell list): no allocation, no other upload.
**Expected, not measured** (reference laptop, 1080p): snow or rain 1 at High about 15 to 20 k particles after
culling (60 to 80 k vertices, each with an eight-light loop, a texture read and a six-step search) and a
few pixels each: 0.1 to 0.3 ms; Ultra up to twice that; Low (12 k budget, no splashes) under 0.1 ms; the
splashes 2312 quads, each a vertical search of up to 31 + 8 scene-distance reads (in the vertex shader,
four times), under 0.1 ms. Before the culling it was about twice the
vertices. To be measured: docs/performance.md "Rain and snow". Nothing is drawn, uploaded or allocated
while nothing falls or nothing is in view.

**Not done / known limits.** Splashes use the camera's view, so something hidden has none and a wall's foot
may get a speck that reaches slightly past the wall; rain does not fall *under* a roof from a side view
only because of the scene-distance test; a hill higher than the cells' top (36 m) hides the rain behind it
correctly but a valley deeper than 4 m under the focus shows a gap; no rain sound, no rain on the camera;
the glow does not use shadows (a lamp lights drops through walls); no per-map `MapEnvironment` values yet
(the viewer takes the sim's weather).

## In-game interface

Built (D-078): `oe-viewer --sim` draws the original's HUD from the game's (or mod's)
`UI/Game/` dialogs, pictures, bitmap fonts and text tables
([formats/ui-xml.md](formats/ui-xml.md)):

- **Navigator** (bottom left): service tabs open the **vehicle list** above it (one row
  per vehicle of `Units/`, in folder order, with its picture, price and, in free play, how many
  are owned; a click opens the unit's **purchase panel** beside it, see "Purchase" below).
  The list and purchase panel shrink together when needed to fit above the navigator,
  keeping the scroll arrows on screen. Hidden panels cancel held presses and pending trades.
  Game speed pause/1×/2×/4× (also P and keypad 1–3) set
  the sim's tick rate (for three seconds after a change the game-speed sign,
  `UI/Game/GameSpeedWindow/speed0–2.dds`, shows at layout (160, 150)), money, time of day and
  casualties, the fourth counter (a mission's countdown in red, else free play's score in
  white: 100 plus the tasks' points; money and score blink red for three seconds when they
  change), groups 1–6 (`btnGroup` or
  Ctrl+number stores the selection, a number selects it), the **command grid** (the
  selection's commands, each button with its normal, over, pressed and disabled
  picture; the picked one shows pressed) and the equipment row below it. Scripts hide,
  open, disable and make its buttons and vehicle rows blink.
- **Purchase** (`src/ui/src/hud_purchase.cpp`; the original: docs/legacy/ui.md "Vehicle list
  and purchase panel"; the rules: docs/sim.md "Purchase"):
  - the **purchase panel** (`VehicleInfo.xml`): a rotating 3D view of the selected vehicle,
    its name, **deployment costs** (its price and its seated crew's), **Deployed n/m**
    (on the map / owned; without a fleet, how many are in play), **buy (+)** and **sell (−)**
    (free play only; their tooltips name the price: "Buy Cost Price: 30.000,-"), the **seats**
    (who sits in them; empty seats as a dark person icon, **likely**), the **equipment** on board
    (`Units/Equipment/<folder>/unit.xml` icons), the **person types** it can seat (left click:
    one gets in, while a seat is free; on a seat: gets out; right click: described in the info
    panel; the status line `textHelp` says so), how many to send (no more than are at the base),
    **Free Spaces** n/35, budget and remaining budget (blinking when short), **send** (they come
    in at the map's entry point, with the crew chosen) and **send to target**.
    The Classic viewer draws only the selected vehicle, including wheels and attached
    parts, at up to 30 frames per second. While the model loads on a worker or when
    the model or off-screen view is unavailable, the panel uses the unit's own portrait
    or button image. A late result cannot replace a newer selection. The info panel
    keeps its own picture.
    While targeting, the viewer hides the vehicle browser and replaces the command cursor
    with the mounted `sendto.dds`. Right-click the ground as in the
    [original tutorial](legacy/ui.md#buying-and-dispatching). Escape cancels. The minimap
    still moves the camera. The service list returns if `show_after_order` is set and
    the service is still open. Sending needs a vehicle at the base and enough money.
    A red ring and centre dot mark the click for 0.8 seconds in the world, once the server
    has made the unit (within 2 seconds of the click). A refused call shows no marker and,
    so far, no message.
  - the **info panel** (`AddInfo.xml`, right of it; its **i** tab and close button toggle it):
    the vehicle or the person last picked, its picture, its own price, deployed count and its
    description (`ID_PURPOSE_<id>`), word-wrapped with the infotexts markup (`§(2)§` green key
    words, `§(-1)§` back, `§{POI_X}§...§{}§` a link (not followed yet), `\n` line breaks;
    `ui::parse_info_text`); the wheel and its arrows scroll it, the knob shows where.
  - the **buy / sell dialog** (`FreeplayBuySell.xml`) in the middle of a darkened screen:
    Vehicle, Free Spaces, Cost Price (Sale Price), Budget, "Do you want to buy this vehicle?",
    Buy (Sell) and Cancel. While it is open nothing else takes clicks. Buy and Sell send
    `cmd::BuyUnit` / `SellUnit`.
  - Money in these panels is written as the original does: "75.000,-" (`ui::money_text`).
- **Command cursor:** with a command picked or a default under the pointer, the
  command's cursor picture (`UI/Game/Icons/Cursor/`) replaces the system pointer over
  the world.
- **Info bar** (bottom, right of the navigator): the selected unit's portrait, name and
  health bar; the status line adds the command a click on the world under the pointer
  would run, picked or default ("FWM - Move"; over the HUD the last answer stays, and a
  hovered button only shows its tooltip, as in the original). Its
  second box shows the casualty the selected unit treats or carries (a scrolling EKG and life
  bar, a flat line for the dead), or else the repair picture for a damaged vehicle under the
  pointer. Hovering a person does not show their vitals.
- **Minimap** (top right): the map's minimap picture with symbols for units by service,
  casualties, people and fires, four layer switches, the camera's view frame, click or
  drag to move the camera, three saved camera positions (click saves, then restores,
  right click deletes). A picture is drawn without its margins and in its own shape, centred; only a square one without margins
  fills the radar rectangle. Symbols, the camera marker and drag input use the part of the world it shows
  (`ui::map_picture`, [ui-xml.md](formats/ui-xml.md)).
  The original radar camera image rotates about its centre with camera yaw.
  Smoking vehicles use the mission dot, and only emitters with
  positive intensity use the fire symbol. Smoke-only, non-selectable vehicle markers
  omit the world plume. The mod controls blinking. Fleeing gangsters get both the radar
  symbol and the overhead icon described in [legacy/ui.md](legacy/ui.md).
  The same markers follow occupied getaway vehicles and vehicles running an
  escape action. Passengers stay hidden. After they bail out, fleeing suspects
  on foot carry their own markers. The radar symbol uses the People layer.
- **Messages panel** (top): starts collapsed (to its tab; to its message line while a message
  runs). Its first tab, **Tasks**, lists free play's tasks ("07:31 Vehicle on fire!", the
  points once over, STILL OPEN in yellow, COMPLETE in green, FAILED in red), then the calls;
  the first task opens the panel on it. A click on a task's or a call's row moves the camera
  there (a task: its object where it is now, else the event's place). The second tab is **Tips**; the other three are hidden.
- **Tooltips:** a dark box with one white line just below and right of the pointer, for the
  elements that have one in the files and for command buttons (the command's name).
- Every panel collapses with its tab. Clicks on the HUD never reach the world.
- **Layout adapts to the screen.** The original was made for 4:3 and stretches its 1024 × 768
  layout over any window; OpenEmery does not (project decision, 2026-12-18). The panels keep their
  proportions with one even scale, `min(width / 1024, height / 768)` times the UI scale
  (`--ui-scale`, 0.5 to 2), and each is anchored to the edge or corner the original puts it at:
  navigator bottom left, info bar bottom right, minimap top right, messages panel top centre
  (never under the minimap), vehicle list left, the supervisor window at the right above the
  info bar (`Hud::above_infobar`), the game-speed sign near the top left. On a wide screen the
  free room goes to the world view ([formats/ui-xml.md](formats/ui-xml.md) "Scale").
- **Debug overlay** (`--debug-overlay`, off by default; the original's debug settings): frame
  rate ("FPS: 21.46 (200)": averaged over half a second, then 1000 / the last frame's whole
  milliseconds), triangles and ktris/s at the top left, and the scripts' newest `System::Log`
  line at layout x 200, 223 pixels above the bottom. The server sends that line to the client
  in a `ScriptLog` message ([multiplayer.md](multiplayer.md)).

- **Supervisor window** (right edge, above the info bar; `UI/Game/Supervisor/supervisor.xml`,
  `ui::SupervisorWindow`, `apps/oe-viewer/supervisor_view.cpp`, D-137): plays the dispatcher's clip with
  its sound when a free-play event starts (its `SupervisorStart` key, `ID_SUPERV_EVENT09` for a vehicle
  fire), when its parameters name a `SupervisorFinish` clip and it is solved, for `Mission::PlayComment`,
  for objective state comments and for `OEUI::ShowSupervisor`. The ticker
  shows the clip's text as before. The server sends the clip's name as a text message of kind
  `Supervisor`; each view finds the file itself (`ui::find_supervisor_file`): a key in
  `Lang/<lang>/Supervisor/`, `Supervisor/` (BFERF), `Lang/us/`, `Lang/de/`, a mod's own file first; a
  name with a folder or device (`mod:Lang/de/Melder/EVENT_FEU1`) as a file, `.mpg` added when it has no
  extension. The video ([formats/mpeg.md](formats/mpeg.md)) is decoded on a worker thread a few
  pictures ahead, its pictures go to a streamed texture drawn in the dialog's `supervisor` picture
  (stretched over it: BFERF's is 148 × 85), its sound plays on the voice bus. A clip with no file shows
  its text alone. The whole window stays hidden until the first video frame or still picture
  is ready. When playback ends, the frame and button disappear and stop taking mouse input.
  Collapsing the window during playback limits both drawing and input to the button at the
  right edge, even when a mod places it inside the pager artwork.
  - **A still picture** (OpenEmery): a `.png`, `.jpg`, `.dds`, `.tga` or `.bmp` file in place of the
    video, by path or under a key in the same folders, stays for its seconds (default 6).
  - **Behaviour, ours where the original's is not known:** a new clip waits for the one that plays
    (**unknown**; `SupervisorSettings::queue`), at most 4 wait and the oldest waiting is dropped; a
    collapsed window opens when a clip starts (**unknown**). The clips play on while the game
    is paused (**unknown**).
  - Cost: the clip's file is read and opened on the worker; per frame one 77 KB copy into the texture
    when a new picture is due (25 a second), no allocation.

**Not built:** the multiplayer form of the window (`mpalarm.xml`: players' names, a *Next* button
and a countdown), the sub-objective clips of free-play events (`ID_SUPERV_EVOBJ_*`, "You have
extinguished the fires", **unknown** when the original plays them), the awards (`ID_SUPERV_AWARD*`,
the original plays them from the engine at a mission's end) and the other videos: mission intros
(`Video/missionNN.mpg`), the menu background, the tutorial clips. The decoder plays all of them
([formats/mpeg.md](formats/mpeg.md)).

Options: `--no-hud`, `--select <object name>` (select a unit at start, e.g. for
screenshots), `--hud-open fire|police|ambulance|technical|messages|callouts` (`callouts`: the messages panel on
its first tab, the calls), `--ui-scale <x>`, `--new-hud` ("New interface" below), `--debug-overlay`. Cost: about 0.1 ms CPU per frame, 62 draws
([performance.md](performance.md)).

### New interface

The new in-game interface (D-194, D-195) is on by default in `oe-game`; `oe-viewer` shows it with `--new-hud`. It is one page of the
engine, `data/engine/OpenEmery/UI/Hud/bar.html`, which includes `minimap.html`, `messages.html` and `buy.html`
(`<!--include x.html-->`). A mod replaces its files by files at the same path. The original's supervisor window, subtitles and
the panels of scripts (`OEUI`) stay as they are and are drawn under the page where they overlap it.

- `HudView` fills one `HudData` for both interfaces. Four classes in `src/ui` write the page's rows and turn its clicks into
  `HudEvents`: `HudPage` (bar), `HudMinimap`, `HudMessagesPage`, `HudBuyPage`. Clicks take effect in the same frame.
- **Left:** the services, up to nine groups (count, and a stripe for each service in it; Ctrl + click sets a group), speed, money, time,
  injured, score or countdown, and the 20 commands. Old command pictures are shown whole, in their own four states.
- **Right:** the unit's name on the livery of its service, what a click on the world would do, picture, health and seats, or its patient.
  Several units: one button per type with its count; a click keeps only that type selected. Nothing selected: no right half.
- **Minimap:** the panel takes the shape of the map, and the grid margins of the original's pictures are cut off. The engine draws the map, its symbols and the view lines into an opening of the
  page, so hundreds of units cost no page elements. Three cameras and four layers below it.
- **Messages:** closed to a tab at the top. The dispatcher's line stands still for 5 s and longer for long texts, and does not scroll.
- **Buying:** the list of a service, the unit's window (figures, crew, equipment, number, the two send buttons, buy and sell) and its
  description, with the functions of the original's.
- In a narrow window the services get half as wide; below 1028 CSS pixels the page gets smaller, so both halves always fit.
- **Parts, colours, pictures** come from the mod's [`mod.toml`](formats/native-mod.md); scripts show and hide parts with
  `OEUI::ShowPart`, which wins over the file. The layout closes the gaps.
- **Not there yet:** new command icons (told apart by file name), translated words (Fire, Pause and
  so on are English).

**Unit pictures.** Vehicles, people and the service buttons show pictures drawn from the 3D models; commands have no model and
keep the original's icons. `apps/oe-viewer/unit_pictures.cpp` draws them: vehicles whole at 640 x 400, people from the chest up at 320 x 268,
animals and stretcher teams whole. In this order: `picture.png` in the unit's folder, `OpenEmery/Units/<prototype>.png` (what a
[bake](modding/packaging.md) adds), a picture this computer drew before. What is missing is drawn once by a second process while the
game runs; until it arrives the place is empty. Base game: 78 pictures in 3 s, BFERF: 289 in 11 s, 10 to 15 s while its map is played (Apple M4).
`oe-viewer --unit-pictures <folder> <game> [mods]` draws them all. `--hud-pictures vehicles=original,people=rendered,services=original` and the
settings of `oe-game` choose the source of each kind.
Own files of a mod: `OpenEmery/Units/service_<fire|police|ambulance|technical>.png` for a service button,
`OpenEmery/UI/Hud/livery_*.png` for the stripes behind the names of a service's units. A single unit's are what its prototype names
(`OELivery`, [chosen in the editor](editor.md#livery)), else `OpenEmery/Units/<prototype>_livery.png`. `ui::light_livery()` decides whether
the name on such a picture is dark or white.

Cost, Apple M4, Release, `oe_tests_webui --no-skip --test-case="hud page: cost*"`, mean of all work in a frame:

| | Time |
|---|---|
| 200 units selected, nothing changes | 0.06 ms |
| the money changes every frame | 0.42 ms |
| everything changes every frame | 0.51 ms |
| another selection every frame | 0.69 ms |
| loading the page, once | 6 to 7 ms |

In the game (base game free play, one vehicle selected, 1920 x 1080) it was 0.11 ms, and 10 ms in the slowest frame.
Icons and liveries: `tools/hud_icons.py`.

### Target highlight

Built (D-131), our addition: the original shows only the command's cursor over a valid target.
While the player has picked a command that wants a target (extinguish, treat, cut open, connect a
hose…), every object near the view that the command's `CheckTarget` accepts pulses with a soft
blue tint, stronger at its silhouette. It works for every mod, since the scripts decide. Which
objects, and how often the client asks the server: [multiplayer.md](multiplayer.md#target-highlight).

- **Look** (`render/target_highlight.hpp`): the surface is blended towards a light blue
  (`kTargetColour`, linear 0.12, 0.42, 1.0, divided by the exposure so it reads the same by day and
  at night): `colour · k + scene · (1 − k)` with `k = strength · (0.4 + 0.6 · rim)` and
  `rim = (1 − |n·v|)²`. The strength pulses 1.5 times a second between 0.15 and 0.5 (a raised
  cosine, `target_pulse`), so the targets stay marked between pulses; each pick starts at the dim
  point. Alpha-tested materials (leaves, fences) are cut as in the scene; blended overlays,
  glass and water are not tinted.
- **Drawing** (`src/drivers`, `target_highlight.frag`): `FrameParams::targets` holds the targets'
  visible instances, grouped by mesh (`render::TargetHighlight`, built from the instances of the
  objects the server named and culled by the view). The renderer appends them to the frame's
  instance buffer and draws them **last in the scene pass**, after water, with the scene's own
  vertex shaders (`mesh.vert`, `skinned.vert`: `invariant` positions, so a depth test of
  greater-or-equal passes exactly on the visible surfaces) and a small fragment shader; depth is
  tested, not written, and only the colour target is written (distance and reflection masked).
  No change to the mesh shaders and no full-screen pass.
- **Cost (expected, not measured).** Nothing while no command is picked. With one: one draw per
  submesh of each target mesh in view (typically 10–60 draws, `FrameStats::highlight_draws`), the
  targets' triangles once more, and a fragment shader of a texture read and a few ALU ops on
  their pixels, with MSAA's per-sample blending; well under 0.1 ms on the reference laptop for a few
  dozen targets. CPU: one pass over the placed objects to find the targets' instances (a binary
  search each) and a sort of at most a few hundred instances. Uniforms: 32 bytes.
- **Switch:** the graphics settings' `target_highlight` table (`on`, default true at every tier;
  `strength`, 0..2, 1 as designed), in the debug HUD's **View/Graphics** panel. The debug HUD's
  command bar shows the number of targets and the highlight's draws.

## Fire

Built (D-070 to D-075; input and ownership in [fire.md](fire.md)). Graphics and sound
read one device-free `model::FireFrame`: fire emitters (position, radius, intensity,
smoke, type), agent streams and events, plus a burn amount per instance.

**Original** loads [emitter layers](formats/emitters.md) from the mounted game and
mods. The client places effects at prototype and map fire points using the server's
small or large stage. It packs up to 256 sprites into a 2048² atlas and uploads up to
8192 layer profiles with 16 samples of colour, size, integrated speed and spin.
The vertex shader evaluates individual births, lifetimes, motion and variation.
The fragment shader samples the sprite and handles soft depth, blending and haze.
Fire and firefighting share one instanced particle draw. The server needs no GPU.

Hoses and monitors use `waterjet01` along an arc to the current target with
`watersplashes01` at impact. Each water layer spreads its particles over the
flight time so that even a fast birth rate fills the arc. The stream widens
from the nozzle to the authored sprite width, with increasing scatter
perpendicular to the direction of travel. Hand extinguishers use `useextinguish`, aircraft
use `watercloud01`. Missing placements use category defaults. Missing effects
fall back to procedural particles where available. Jet trajectories, collision,
explosion choice and some emitter shapes and alignments are approximate.

**Realistic** uses the following procedural effects. Both modes share particle
budgets, scene depth and lighting.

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
  exercise agents and events); the debug HUD's Fire panel lights, hoses and clears them. `OE_FIRE_DEMO_AGENTS=1` starts the demo with every agent in use and the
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
draws what such a fire looks like from outside (the reference photos, [fire-visual-plan.md](fire-visual-plan.md)):
- **Openings.** The original's buildings have no glass: windows are painted into the facade texture.
  `src/assets/src/openings.cpp` (`assets::OpeningFinder`, shared with the night windows) finds them once per burning object: regions of dark, neutral or cool texels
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
  black soot). Moving an instance preserves its burn and heat values. Returning a spawned object
  to the pool clears both so the next vehicle starts intact.
- **Everything else** (trees, persons, objects without openings) shows `ceil(size / 40)` small flames (at most 40, 40
  to 70 units wide) on its own surface around the fire point, spreading outwards in a fixed order, with a soft soot
  patch around the fire point (`render::CharSource`, 32 per frame).
- **Bases only on the burning object.** Nothing is drawn for an object whose model has not loaded; fires the map
  placed without an object are drawn where the map says.
- **No pulsing.** The strength is smoothed (about 1.5 s); looks follow its square root.

Not drawn yet: arcs (water on live equipment: the sim raises no event), air drops (one tick, no jet), a model swap
for fully burnt objects (only char), the aim of a ladder cannon (it sprays along the base heading),
`IsWaterCannonActive` (an unimplemented script stub), smoke from persons and ignition progress (only the debug
overlay), flashover and flare-up events at an emitter's raw sim position (they are not snapped to the object),
events older than the last 64 or missed by a frame slower than that. In `oe-viewer --sim` the debug HUD's Fire panel
ignites and explodes at the cursor and toggles the debug overlay (off by default), `--fire-demo
<n>` sets the n houses nearest the camera on fire through the sim, `--sim-speed <x>` runs the sim faster; `--input`
scripts have `key <letter>` and `command <name>`.

Remaining work includes a shadow from the strongest fire light on High and
[smut patches](formats/smu.md) for mods that define their own.

Effects scripts place (`OEEffect`, sim.md "Script effects") go through the same `FireEffects`: one
continuous emitter each, without glow, haze or soot, and lights that are never merged with a fire's.

### Contamination

- **Clouds** are the game's own effects (`contam` to `contam4`), as are all other
  [particle objects](sim.md#particle-objects). `MapStream` notes which placed or spawned objects have
  particles, `SimFire::add_particles` puts those that run into `FireFrame::authored`, and
  `FireEffects::add_effect` draws them with the fire's particles, also with fire effects off. The whole
  effect library is loaded in both fire modes; `ParticleLibrary::fires` says whether fires use it too
  (the original's fire) or keep our own look. A layer's reach (spread, size and drift) decides culling.
- **Icons**: `contam_atomic`, `contam_chemical` or `contam_biologic.dds` in the info bar's `contam` slot
  and above the person (`HudView::draw_markers`). With several kinds the first one shows, which is also
  the one that spreads and hurts.
- **Decontamination vehicle**: a bar with the time left above it, and `decontaminate.wav` in a loop.
- **People**: a contaminated casualty lies in `layingcont`. One on its feet coughs every 8 to 13 seconds
  (`contamination01` or `02.wav` of a voice of its sex) and plays the `cough` clip if it stands idle.
  Clip and sound follow the simulation clock (`contamination_view.cpp`), so nothing is replicated for it.

## Hoses

Built (D-091; `render/hose.hpp`, `apps/oe-viewer/hose_view`). The simulation records where
the holder walked ([sim.md](sim.md) "Equipment and hoses"); the viewer draws a centripetal
Catmull-Rom curve through those points, from the hydrant or vehicle connector to the
holder's hand.

- **Look:** `mod:Textures/firehose.dds`, one width (9 units), lifted to lie on the ground;
  the coupling model `Prototypes/Objects/Equipment/firehose_connector01.e4p` at the source.
- **Parts.** A hose is drawn in parts of about 1500 units, each a mesh with its own bounds, so what is off the screen is culled. Neighbours
  share the direction at the point where they meet, so no seam shows. Meshes come from a pool by sides, rings (16 to 256) and colour.
- **Levels of detail** by the distance of each part from the camera: under 2500 a tube of `tube_sides` (8), under 6000 half of them and rings
  1.8 times as far apart, then a flat strip (3 times), beyond 14000 a coarse one (6 times). A part changes only when the camera is 10% past the
  border, and at most 8 parts a frame change only for that. Straight stretches get no rings in between. `--hose flat|tube|auto` forces one.
- **Pressure and pieces** ([sim.md](sim.md) "Hose shape, pressure and collisions"): an empty piece is a flat, wider ellipse on the ground; width and
  roundness blend between pieces. A piece with a colour is drawn plain. Pieces that jerk because water rushes in
  are rebuilt every frame near the camera, and their points ease from tick to tick.
- **Cost:** a part is rebuilt only when its points, look or level change; a hose at rest is skipped by its version. `--benchmark` with
  `--hose-stress <n>` (6000 units a hose, ends moving) measures it, numbers in [performance.md](performance.md) "Hoses".
- **Water:** a hand line's jet starts at the nozzle in the holder's hands.
- **Missing:** floors inside houses (the simulation has none yet: a holder indoors is hidden
  and the hose ends at the door).

**Ends.** A coupling sits at both ends. A hose in hand rises to it over the last steps.
A hidden holder leaves the hose on the ground (`Snapshot::HoseLine::in_hand`). Indoors
or in a vehicle the hose ends at the door.

**Splitters.** AUBMP and FUBMP equipment scripts hide the original firefighter holding
the feed hose, store the splitter's ID in the holder's user data and place the splitter
35 units ahead. Its body is a decorative door offset about 23–27 units sideways.
The numbered connectors are outlets. For an ordinary hose linked to this kind of
nearby wheelless fixture, `Simulation::hose_end` estimates the inlet by projecting
the holder onto the door's forward axis and moving the coupling 3 units towards the
body for overlap. Both the laid path and the snapshot use this point. The holder
stays where the script put it. A missing, distant or wheeled target leaves the end
at the holder.


## Dents

A vehicle with `Snapshot::vehicle_dents` (docs/sim.md "Vehicle damage") is drawn with bent bodywork.
`render::dent_mesh` (`src/render/src/dents.cpp`) copies a part's mesh, splits long edges
(over 4 units near the blow, 9 further away; at most 60,000 vertices a part), pushes the metal in, raises ridges across
the blow that fade out behind the struck face, and turns the normals with the surface. The steps keep the order of the
points, so metal never passes through metal; the waves must stay much longer than the edges, or the metal looks torn.
Everything follows from the position in the vehicle, so body and doors stay together, seams do
not crack and every client sees the same dent. Where a point goes is `model::dented_point` (`src/model/src/dents.cpp`),
which the simulation uses too, for jammed doors. The viewer makes the mesh once per part when the dents change
(`Scene::set_dents`); it has no levels of detail and is freed with the vehicle or its dents. Wheels are not bent:
`render::dented_wheel` moves them with the metal, and where that is pushed far they lean in and turn (both front wheels
the same way), as with a broken suspension. The wheel pushed furthest comes off when that is far enough (`render::broken_wheel`, at most one a
vehicle): `render::LooseWheel` rolls it away, tips it over and leaves it flat (`apps/oe-viewer/wheel_view.cpp`). It is for looks only and
bumps into nothing; it goes when the vehicle is removed or repaired.
Not bent: skinned parts and parts that show a morph pose (an opening door). Glass bends instead of breaking, and lamps
stay where they were. All values are **choices to tune**.

## Debris

A script throws debris (`OEDamage::ThrowDebris`, `cmd::ThrowDebris`); `event::VehicleDebris` travels in
`Snapshot::recent_combat_events` (docs/sim.md "Vehicle damage"). The vehicle needs no dent. On the client only:

- **At the blow:** `HitSurface::Crash` of the combat effects: sparks, a glitter of glass and a cloud of dust,
  with breaking glass. Events within 60 units and 0.1 s of each other make one shower and one glass sound.
  The crash sound itself is the script's.
- **On the road:** `render::CrashDebris` (`src/render/src/crash_debris.cpp`), one heap per event: glass, broken
  plastic, a bent bumper skin or trim strip, a wheel cover, coloured lamp glass, and paint chips cut from the picture of the
  panel that was struck. The harder the hit, the more. The pieces fly, bounce, scrape to a stop and settle flat. One mesh per heap, whose
  vertices are rewritten until all lie still (1 to 3 s); after that it costs one draw per material. The viewer keeps the last 16 heaps
  (`apps/oe-viewer/debris_view.cpp`). Pieces pass through vehicles and are not cleared away yet.

A client that joins later sees the dents but not the debris. All values are **choices to tune**.

## Removed parts and crews

Built (client), from `Snapshot::vehicle_parts` and
`Snapshot::scene_actors` alone, so a late joiner and every client show the same. Times are the simulation
time the picture shows.

- **A part taken off** (`render/removed_part.hpp`, `apps/oe-viewer/scene_parts.*`) is the vehicle's own
  instance, placed as on the car where it came off, then moved by the offset and turned by the heading.
  `lay` turns the thinnest axis of its bounds up (outer face on top) and lands its lowest point on the
  ground. It keeps its dents, is not opened by door animations, its lamps go out, and it does not count
  into the car's pick box. It goes away with the car. A `child` part is matched by attachment name
  (only its models and lamps).
- **A falling part** (`fall`, a door that just drops off) tips about its lower edge on the side away
  from the car's middle line, slowly at first, while that edge drops to the ground; it ends flat, painted
  face down, after one small bounce.
- **A cut roof** (`Kind::Roof`; `render/roof_cut.hpp`, `apps/oe-viewer/roof_view.*`). `height` is a
  share of the height of the vehicle's rigid non-wheel parts, undamaged. Every such part crossing that
  plane is dented first, then split exactly: the lower half stays on the car, the upper halves (and
  parts wholly above, such as a light bar) move together as one piece, moved as `lay` says. The body
  (largest own part) gets a dark floor at 28 % of the height, inner walls up to the cut and simple seats
  (two in front, a bench behind), all built from the convex hull of the cut; the roof gets a dark lining.
  A door that came off before the roof is not cut. The meshes are made once per change of height, dents
  or models. Rays see the halves without the interior and lining. A part cut in two shows no morph door
  animation; lamps of parts that left with the roof still shine where they were; the roof piece is not
  charred by fire.
- **A crew member** plays the scene's clip at `time - start` (looping or holding as
  `animationinfo.xml` says), with a 150 ms blend from the clip before and a cut on leaving. No clip, or
  one the model lacks: the idle that fits what it holds. The tool stays in the hand, except during a
  clip whose name contains `heavyobj` or `injured` (carried with both hands).

## Combat

Built (D-136; `render/combat.hpp`, `audio/combat.hpp`, `apps/oe-viewer/combat_view.*`).
Looks and sound only, on the client (D-093): the simulation decides who is hit
([sim.md](sim.md) "Violence"); the client sees it through two replicated lists (protocol 20,
[multiplayer.md](multiplayer.md) "Replication"): `Snapshot::recent_combat_events`, the last 128
`ShotFired`, `FistHit`, `PersonInjured` and `PersonDied` events numbered like the fire's, so a view
shows each once however many ticks passed between frames; and `Snapshot::blood`, every person that
bleeds (`PersonState::bleeding`, per second) or has `blood_puddle`, keyed by id.
`ShotFired::hit_zone` says where a person was hit (0 none or an object, 1 head, 2 torso, 3 arms,
4 legs) with the bit `kHitZoneStopped` (0x80) when a vest stopped it.

- **Blood pools.** A ground mark under a person who has `blood_puddle` and lies on the ground (not
  carried, hidden, in a vehicle or house, or up again). One pool per person and place (keyed by id;
  a person lying somewhere else starts a new one), radius by
  the wound (head and torso larger) or `30 + 4 × bleeding` (30 to 70 units). It grows over
  `pool_seconds` (40 s), starts glossy dark red and darkens to brown as it dries over `dry_seconds`
  (240 s). The pool stays while the body lies on it; `blood_seconds` (120 s, our own choice, not a
  fact about the original) after it is left it fades over 18 s and is removed. At most `max_pools`;
  the oldest fades out over 3 s when a new one needs its slot.
- **Blood trail.** A walking bleeder leaves a small mark of a few drops every `60 / density` units
  walked (or every `3 / density` s standing), `density = clamp(bleeding / 5, 0.2, 3)`. At most
  `max_drops`, oldest out, and each fades like a left pool `blood_seconds` after it fell; not drawn beyond `drop_distance` (6000, about 120 m).
- **Hits.** At the time the bullet arrives (`ShotFired::travel`): on a person a spurt and a mist of
  blood at the zone's height (head 82, torso 62, arms 58, legs 30 units) and drops on the ground
  behind; a hit a vest stopped shows a grey puff of fabric and no blood. On a vehicle bright sparks
  (vehicles count as metal: the simulation has no damage to glass yet, so cracked glass shows only
  where a caller says `HitSurface::Glass`, as `--combat-demo` does). On a house or object dust, chips
  and a few sparks, and a bullet hole; on the ground a kick of dust and a small hole. Holes and cracks
  keep up to `max_holes`, oldest out.
- **Muzzle.** At the shooter's right hand (the same hand points the hoses use; the origin of the
  shot otherwise): a flash sprite, a few sparks and a wisp of powder smoke, and a short orange light
  (60 ms) in the frame's light list, at most 2 at once (the brightest, nearest). A rifle (or a
  getaway car's) also draws a faint tracer that runs from the muzzle to the impact in the shot's
  travel time.
- **How it draws.** No new pass, pipeline or buffer: every effect is emitters of the fire's stateless
  particle system (D-070), uploaded with the fire's in the same draw. Lasting marks are one emitter
  each of a new kind, `ParticleKind::Mark`: the particle pass projects a texture (four new layers of
  the particle texture array: pool, drops, bullet hole, cracked glass) along the mark's normal onto
  whatever the scene's distance target shows there (terrain, road, a wall, a car), within a depth
  (8 units on the ground, 60 on objects). Marks come first in the frame, then the fire, then the short
  effects. Shaders: `particles.vert`, `particles.frag`.
- **Cost (expected, not measured).** A mark is one emitter (176 bytes) and one block of 16 vertex
  shader instances of which one draws; at High at most 32 + 256 + 96 marks, about 70 KB of upload in
  a long fight, nothing when there is none. Short effects share a budget of 6144 particles a frame
  (High; the farthest bursts are dropped first, `CombatStats::budget_limited`); a burst ends
  2.5 s after its impact. A mark covers a few hundred pixels and its fragment work is a depth read and one texture tap.
  CPU: one pass over the marks and bursts a frame, no allocation once the arrays have grown. Measure
  with `--combat-demo` and `--benchmark`.
- **Settings** (`GraphicsSettings::combat`, group "combat"): `blood`, `decals` (holes and cracks),
  `muzzle_lights`, `tracers`, `max_pools`, `max_drops`, `max_holes`, `budget`. Low: no muzzle lights,
  12 / 64 / 32 marks, budget 2048; Medium 20 / 128 / 64, 4096; High 32 / 256 / 96, 6144; Ultra
  64 / 512 / 192, 12288.
- **Sound** (`audio::CombatSounds`). A shot is heard from the muzzle, an impact from where it hit, as
  positional voices with their own distance curves (shots 300 to 45000 units, impacts 150 to 3000).
  Beyond 5000 units (100 m) the shot plays a low-passed copy (cut at 1.4 kHz), late by the distance
  over the speed of sound (343 m/s). Where houses stand close (`enclosure`, the houses in the 3 × 3
  cells of 40 m around the shooter, divided by 8) two quieter, later, duller copies follow from
  either side as an echo. Fist fights play a hit at most every 1.2 s per fighter. Impacts: flesh,
  vest, metal, glass, hard, ground. At most 48 sounds wait for their time.
- **Which files.** The first that exists, per sound: a mod's file at the engine's path
  `OpenEmery/Sounds/Combat/<name>_01` … `_03` (`.ogg` or `.wav`); the original's file (pistol
  `Audio/FX/equipment/Shot01.wav`, rifle `Shot02.wav` (likely: the base game never plays it from a
  script), glass `Audio/FX/destruction/Glasbreak01.wav`, fists `Audio/FX/misc/fistfight01.wav` and
  `02.wav`; BFERF and KH replace `Shot01.wav` with their own); the engine data folder
  ([data/engine/README.md](../data/engine/README.md)); else a short synthesized stand-in, and the log
  says once how many are stand-ins. Names: `pistol`, `rifle`, `impact_flesh`, `impact_vest`,
  `impact_metal`, `impact_glass`, `impact_hard`, `impact_ground`, `fist`, `smg`.
- **Which gun.** The shot event names the weapon (`ShotFired::weapon`): a rifle plays `rifle`, a
  submachine gun (`OEPolice::SetLongGun(p, LONGGUN_SMG)`) and a shot fired from a vehicle play
  `smg` (the original has no file for it; without one it plays the rifle's sounds), pistols
  `pistol`. KH brings its own (2026-12-17, the KH authors' recordings, kept in the mod): a CZ 75 D
  for the pistol, a G36 for the rifle and an MP5 for the submachine gun, single shots cut from
  recorded sequences, mono, the same peak level.
- **Viewer.** `--combat-demo` (with `--sim`): three pools of different ages, a trail, and a shot every
  0.2 s at a head, a torso, a vest, a car, a window, a wall and the ground in turn, rifle every third,
  around the camera; with `--audio` it is heard. The debug status line shows the marks and particles.
  `--fight-demo` (a test squad, like `--squad`) adds the real thing beside the fire engine: two officers
  (one with a rifle) against a gunman who opens fire, an officer in a fist fight with a rowdy and an
  officer arresting a gangster, so screenshots show the clips (labels `demo_cop1`..`3`, `demo_sek`,
  `demo_gunman`, `demo_rowdy`, `demo_suspect`).
- **Not done.** No glass damage on vehicles or houses from the simulation (cracks need that signal);
  bullet holes are not attached to moving vehicles (they stay where the car was); no blood on
  clothes or skin; no ricochets; impacts on water; tuned looks (from the first screenshots).

## Weather

### Thunderstorm (graphics plan stage 3, the storm session; looks and sound only)

Lightning does nothing in the simulation and is not replicated (D-093): every client runs its own
schedule from the same seed, and the sim's storm intensity (`sim::WeatherValues::storm`, 0..1) is
the only input. Where it lives: `src/render/storm.hpp` (`Lightning`, `apply_flash`,
`apply_storm_sky`), `src/audio/thunder.hpp` (`ThunderSounds`), glue in `apps/oe-viewer/storm_view.*`.
- **Schedule.** Time is cut into 0.5 s slots; each slot rolls once, from a hash of the seed (the map's
  path) and the slot number, whether a bolt strikes in it. The chance follows the storm: none up to
  0.2, then 1.5 bolts a minute rising linearly to 14 at 1 (`LightningSettings`, all tunable). The
  clock is the sim's time (so clients agree on when), or the viewer's without a sim. A bolt lands 250 m
  to 4 km from where the camera looks, area-uniform (most are far), and has 1 to 3 pulses within
  about 0.3 s, each a 10 ms rise and a 35 ms exponential fall. Frame rate does not change which
  bolts happen; a clock that jumps skips the missed slots instead of replaying them. Positions are
  relative to the camera when the bolt is rolled, so players looking at different places see different
  bolts at the same moment: "well enough", not exact.
- **Flash.** For the frames of a pulse the frame gets a cold blue-white **directional light** (appended to
  the light list, without shadows, 35 degrees up, **from the bolt's side**: surfaces facing it light up, the
  rest stays dark), a little of it in the ambient terms and the time-of-day light, and a pale violet
  on the sky (also the distance fog's colour). It is a flash, not an overcast day, so it depends on
  how bright the scene already is (`day` 0..1, a smoothstep of the luminance of the brightest
  time-of-day column, 0.08 to 0.6): key light **0.7 at night, 0.35 by day (the midday sun is about 1.35)**; ambient **+0.06 at night,
  +0.15 by day** (ground ambient 0.4 of it); sky **+0.22 at night, +0.10 by day** in
  (0.65, 0.55, 0.95). A far bolt flashes at 0.3 of a near one. No shader change: it is all
  `FrameParams` (`FlashLook`, **tuned from the first screenshot; tune again**). Settings: `storm.flashes`
  off draws none (thunder still plays), `storm.flash_strength` scales it; both are in the Graphics panel.
- **Storm sky.** `storm_darkness = max(storm, 0.6 rain)`; at 1 the sun is 15% as strong, the time-of-day
  light loses 60% of its sun-side contrast and 45% of its level, ambient light turns grey and 30%
  darker, the sky (and the fog colour) 55% darker and greyer, and fog starts at 60% and ends at 70% of its
  distances (only where the map has fog).
- **Viewer.** `--storm <0..1>` shows a storm without `--sim` (rain 0.8 of it), `--storm-flash` holds one
  flash for screenshots; with `--sim` the simulation's weather is used. Flashes need no `--audio`;
  thunder does.
- **Not done.** No rain particles or wet look of its own (precipitation and ground sessions); no
  lightning bolt drawn in the sky; the flash does not light the ground's puddles specially.

### Menus and loading screen

`oe-game` draws them with `oe::ui::modern::Kit` (D-186; `src/ui/include/oe/ui/modern/kit.hpp`): an
immediate-mode kit over `render::UiDrawList` in units of a 900-high window. A page is a function that draws
and answers in the same call. `Frontend` (`apps/oe-game/frontend.hpp`) gives it fonts, pictures and input;
pages are `modern_menu.cpp` and `modern_lobby.cpp`, what they do is `MenuLogic`. Icons: put an SVG into
`tools/ui_icons`, run `python3 -I tools/ui_icons.py`, use `Icon::Name`.

`viewer::LoadingHost` lets the program that starts a session draw while it loads: `run_loading` runs a step
on a worker and draws until it is done. `viewer::LoadingView` is the turntable: an own small scene with studio
light, fog that hides the ground's edge, and the vehicle's real lamps. `Backdrops` starts this program as
`oe-game --render <oe-viewer options>`, with `--map-view start` (the map's own first view, no simulation) or
`top` (the played part from above).

### Engine data folder

Sounds the base game lacks are shipped in `data/engine/` ([data/engine/README.md](../data/engine/README.md),
D-123), looked up after the game's own folders so a mod replaces them by a file at the same path.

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
- **Helicopter rotors** use one positional voice per aircraft. The service and TV
  helicopters use the Rotor samples, with the Thwrotor set for technical rescue.
  Mods can set `rotor_samples` and `technical_rotor_samples` under `[lists]`
  in `OpenEmery/compat.toml`. Each takes three mounted audio paths in startup,
  loop and shutdown order. Incomplete lists fall back to the stock paths.
  With the defaults, startup plays 02. Once airborne (above 15 units of clearance
  in flight, not when placed idle above ground), 01 loops once startup has finished.
  Touchdown replaces the current voice with 03. The server reads each sample's
  frame count and rate once from the mounted audio. A missing startup sample
  allows the loop to begin as soon as the aircraft clears the ground.
  Startup and touchdown each release a `helidust01` cloud at the aircraft's
  position. The burst stays there, follows the layer delays and replaces any
  earlier cloud from that aircraft. A small procedural cloud covers missing
  emitters. Rotor dust remains visible with fire effects off. In simulation
  views, the event age and expiry both use the snapshot clock. A pause keeps
  the burst alive and accelerated play advances it with the simulation.
  The viewer plays the model's `start`, `fly`, `stop` and `still` morph clips from the
  animation timestamp, including named rotor attachments that have a `fly` clip.
  Flight loops sample 60 phases including the transition back to the first key.
  One-shot clips use 30 intervals and hold their last pose. Each animated instance
  rewrites one dynamic mesh and its picking geometry as the pose changes.
- **Script sounds** (`audio/script_sounds.hpp`, D-089): each frame the view hands the
  player the sounds that exist in the simulation ([sim.md](sim.md) "Script sounds and
  messages"), and it starts, moves and stops voices to match, with Doppler from the
  interpolated movement and silence while paused. Sounds attached to hidden objects still follow
  their positions, but jumps of script helpers do not change pitch. How far they carry (full volume to 400
  units, silent at 6,000) is a guess.

- **Thunder** (`audio/thunder.hpp`, D-123): a bolt of the client's lightning schedule
  ([Weather](#weather)) calls `ThunderSounds::strike()`; the sound reaches the listener after
  distance / speed of sound (343 m/s, 50 units per metre) plus the bolt's own delay, as a positional voice
  at the bolt on the Ambience bus (full volume to 400 m, rolloff 0.35, silent from 8 km). Under 1.5 km it
  plays one of the three `thunder_near_*` recordings (sharp, a little spread), beyond that one of the
  `thunder_far_*` (pitch 0.92, volume 0.9, spread 0.7: a rumble from all around); a missing kind falls
  back to the other. The files are looked up at `OpenEmery/Sounds/Weather/thunder_{near,far}_0{1,2,3}.ogg`
  in the game's VFS first (a mod puts its own there, `.wav` too), then in the engine data folder. With
  none, thunder is silent and one log line says so. At most 16 thunders wait at once. There is no low-pass
  filter in the mixer, so "far" is a different recording plus lower pitch, not a filtered near one.

Later:

- Reverb by environment (street, inside buildings) and occlusion by buildings,
  per voice and per bus, without changing the voice model.
- Music by intensity from `soundtracks.xml` (`SetMusicLevel`, crossfades).
- `PlaySample3D(int, …)` and `PlaySample3DAndReplace`, `AttachSound` with a file name.

## Model streaming

For maps with more models than memory (D-170). `render::ModelStreaming` decides without loading anything; `MapStream`
does the work, `pump()` once a frame.

- A *group* is a prototype with all its places on the map. Its importance is the largest (radius / distance)² of its
  places, looked at 16,384 places a frame. The most important missing groups load first, 256 at a time while the map
  loads and 16 in flight. Over the budget the least important one goes, but only for one that looks
  1.5 times larger (in area), so a camera on a border does not load the same things again and again.
- The budget counts vertices, indices, levels of detail, cards and the small texture levels, on the CPU and the GPU. Large
  texture levels have their own budget ("Texture streaming").
- A dropped object's instances are *parked* (`InstanceSet::park`): the id and all that was set on it stay, but no cell holds
  it. `GpuAssets::acquire` and `release` count uses, so a model or texture that two prototypes share goes with
  the last one. Uploads stop after 2 ms a frame; one model is never split.
- Never dropped: skinned and animated models and broken prototypes; with `ViewOptions::simulated` also vehicles, persons,
  named objects, open houses and what fire can char. The editor keeps everything. These can exceed the budget.
- What the simulation does to scenery that is not loaded (moved, children switched) is applied when it arrives.
- Shadows: changes by streaming let the cached tiles be shown until they are drawn again, two a frame, oldest first
  (`SunShadows::outdate`). Drawing them at once cost up to 16 tiles in every frame of a flight.
- Lamps and lit windows of a dropped house stay on, so lights show from further away than the houses. With a very small budget
  windows can be seen without their house. New houses get theirs in batches; a loader thread looks for them.
- What is not loaded shows nothing yet.

Check it with `--model-budget 700`, and with `--detour 6 --screenshot`, which visits six places first so that the models
in the picture were dropped and loaded again. `--benchmark` prints what was loaded and dropped.

## Texture streaming

A texture of a mesh takes graphics memory by how large it is on the screen, not by how large its
file is: the GPU holds one mip level and the smaller ones. KH-sized mods bring several GB of
uncompressed PNG, more than an 8 GB card holds with everything else.

- The loader gives every decoded picture its mips (averaged in linear light) on its worker
  (`render::with_mips`); DDS files bring their own. A texture of 256 px or more with mips starts on
  the GPU at 64 px (`Renderer::create_streamed_texture`).
- Each frame the renderer asks every drawn submesh how many pixels one repeat of its texture covers
  (`render::texture_world_size` of its triangles, the nearest instance, the focal length), takes
  twice that for slanted surfaces, and loads the levels needed, at most 32 MB a frame (a saved
  screenshot: all at once). While nothing is missing it looks only every sixth frame.
- Nothing is taken back until the streamed textures reach the budget (2048 MB,
  `OE_TEXTURE_BUDGET_MB`); then what has not been drawn for longest goes back first.
- The CPU keeps the levels up to 256 px; larger ones are read from the mod again on the loader threads
  when the renderer asks (`render::TextureSource`, `assets::TexturePixels`; at most 24 at once, the
  level that is there is drawn until then). `AssetLoader::tidy()`, called once a frame, drops them after
  120 quiet frames, and while loading at most 1.5 GB of them stay. Block-compressed levels in a
  `.oemod` are used from the mapped file and need neither.
- A texture that gives levels back is shrunk by a copy on the GPU, without reading anything.
- The interface, particles, water maps and other textures not drawn through meshes are not streamed.

