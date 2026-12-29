# Graphics plan: edges, weather, night city, reflections, bounce light

Status: written 2026-12-17 from the project decisions (D-120). **Stages 0a, 0b, 1, 2, 3, 4 and 5
are merged into main (2026-12-17)**, with an optimisation pass over all of them (far rain at half size,
cheaper bloom, SSR without a pyramid D-129, cheaper wet ground, cheaper sun shadows D-130). They build
with the `check` preset; the module tests pass (707 run; three KH call tests fail because the KH mod's
call manager was being changed by another session at the time). KH freeplay at Ultra, 1280 x 720, in
rain, by day: 17.5 ms of GPU time before the optimisation pass, 13.4 ms after (`--measure-graphics`).
Not yet done: the Release benchmark (Low against the cost before the plan; the wait-for-GPU probe cannot
compare tiers on the reference laptop, whose GPU lowers its clock under a light load), a Windows run, and
thunder recordings (stage 3 plays none until the maintainers approve the CC0 downloads). Stage 6 is not
started. The shared settings header
`src/render/include/oe/render/graphics_settings.hpp` is on main as the stages' common interface.
The next coordinator hands each stage to a session; sessions write code, tests and docs, and only
the coordinator builds, compiles shaders (`tools/compile_shaders.py`) and tests (AGENTS.md).

What already exists and is reused (docs/presentation.md "Lights"):
- the MSAA scene pass;
- clustered lights;
- the baked lamp map;
- hero shadows;
- wet roads (`--wet`), fog light (`--fog`) and bloom (D-088);
- fire vents (`render::FireVent`, the facade openings the fire finds; `render/src/fire.cpp`);
- the time of day (`render/daylight.hpp`);
- `model::MapEnvironment` (fog, rain, snow, storm, lightning; native maps only).

## 1. Decisions (2026-12-17)

| Topic | Decision |
|---|---|
| Edges | **MSAA stays, SMAA 1x is added** for texture edges (fences, leaves, wires). **Low uses SMAA alone** (no MSAA); Medium and up use MSAA plus SMAA. **No TAA** on the final image: the project rejects the smear. Effects may reuse earlier frames internally (AO, SSR, GI), never the image that is shown. |
| Rain | Falling rain with splashes; wetness and puddles that build up over minutes and dry slowly (firefighting water wets the ground too); thunderstorm (flashes, thunder, heavier rain). Lightning is **looks and sound only**. Thunder: OpenEmery **ships a few CC0 thunder recordings** as engine assets (the base game has none); a mod replaces them with a file at the same path. |
| Rain and fire | **Rain slows outdoor fires only**: spread and growth of fires outdoors (vehicles, trees, roofs) are slower; indoor fires are unaffected. **A burning building's roof counts as outdoor** (rain slows it); fire in its rooms does not. Tunable values in the fire model (docs/fire.md, `oe-sim fire-params`). Nothing else in the sim changes with weather for now. |
| Snow | Falling snow; a **fake overlay** (GTA style) on roads and ground, building roofs and **vehicle roofs**; snow on a vehicle melts when it drives or burns. **Any vehicle standing still for a while** collects it (parked or waiting at a scene). Vehicles, props and people get no other snow. |
| Who sets weather | The map or mission (`MapEnvironment`), scripts (`OEWeather`), and a debug panel in the ImGui HUD (F12). No automatic weather cycle, no player choice in options for now. |
| Night city | Lit house windows on a **schedule with randomness**: most lit in the evening, going dark one by one through the night, some stay on. **One schedule for every building:** the engine does not tell homes, offices and shops apart. They reuse the window finder that fire uses (`FireVent`). **Nothing else**: no shop signs, flicker or interiors. |
| Reflections | SSR on wet roads and puddles, water, windows and glass, and car paint. |
| Bounce light (GI) | The cheap version now: a coarse probe grid updated over several frames, sources **sun and sky** and **street lamps** (fires and emergency lights do not bounce). |
| Cost | **Quality tiers** Low / Medium / High / Ultra: Low keeps today's cost (the reference laptop holds 60 fps), the target allowance for Ultra is 4 ms more. The [measured overview](performance.md#live-msaa-preset-mesh-detail-and-parallel-light-binning) exceeds it. **Every effect has its own user settings** (on/off and its quality knobs), beside the tiers. |
| Plan shape | This one document, in stages. |

Logged as **D-120** in docs/decisions.md.

## 2. Settings (every stage)

The project wants extensive user settings. Every effect stage adds its own settings and
does not hard-code a quality level.
- **A settings model:** `render::GraphicsSettings`, a plain struct in `src/render`, with one sub-struct per effect. Stage 0 builds it with the existing switches (MSAA samples, bloom, fog light, light shadows, emergency shadows, beacons).
- **Tiers set every field;** the user can then change any single field ("Custom").
- **Saved per user** in the client's config (not in maps or mods; never replicated: graphics are client-only, D-093).
- **Read by the viewer and the game client**, applied without a restart where the effect allows it; the editor uses the same struct for its viewport.
- **Shown in the debug HUD** (F12, docs/debug-hud.md) now, and later in the game's options menu (the base game's main-menu XML, see the OEConfig work).
- **Command-line overrides** in `oe-viewer` for every field, as `--wet` and `--fog` are now.
- **Settings an effect must offer** (at least): on/off, resolution scale of its buffers, quality (sample or ray counts), its distance or radius, and its update rate where it accumulates over frames.

## 3. Stages, in order

Each stage is one session's work: one change that leaves the game working. The sizes are the
expected new lines, so the coordinator can see when a stage grows past its plan.

### Stage 0: settings model and weather state (small, ~600 lines)

Split in two sessions that run side by side; they touch different files.

**Stage 0a, graphics settings:** (merged 2026-12-17, built; tests and benchmark pending; docs/presentation.md "Graphics settings")
- `render::GraphicsSettings` and the tiers (section 2), in the header already on main; `for_tier`, parsing and the TOML save in the client's preference folder. The viewer and the editor read it; a debug HUD panel (View/Graphics) shows every field and a tier picker.
- `oe-viewer --graphics low|medium|high|ultra`; the existing flags (`--msaa`, `--bloom`, `--fog`, `--light-shadows`, `--emergency-shadows`, `--beacons`, shadows, water, fire) become overrides of its fields.

**Stage 0b, weather (merged 2026-12-17, built; tests pending; the command is `cmd::SetWeatherTarget` because `cmd::SetWeather` is the free play climate's; [sim.md](sim.md) "Weather"):**
- **Weather state:**
  - `sim` gets `Weather` (rain, snow and storm intensities, wind; target values and how fast they change); a `cmd::SetWeather` command; replication to clients (docs/multiplayer.md).
  - The map's `MapEnvironment` sets the start values.
  - Wetness and snow cover are **sim state** (they build up over time and the fire model reads them), kept per map tile at a coarse resolution, so every client sees the same.
- **`OEWeather` script API** (`api/openemery/weather.json`): `SetRain`, `SetSnow`, `SetStorm`, `SetWind`, `Get*`, each with a time to blend. Docs: docs/sim.md "Weather", docs/modding/openemery-api.md.
- **Fire coupling:** outdoor fires read rain intensity; spread and growth factors are tunable. Indoor fires (fire inside a building's rooms) are unaffected. Tests in `tests/sim`.
- **Debug HUD:** a Weather panel with sliders for each value and buttons for the presets (clear, rain, storm, snow).
- `--wet` and `--fog` stay as overrides.

### Stage 1: SMAA (small, ~500 lines plus SMAA's lookup textures) — merged 2026-12-17 (D-122), built, not yet measured
- **SMAA 1x** after the scene resolve, on the tone-mapped image: edge detection on luma, blend weights, neighbourhood blend. The SMAA reference code is MIT: a dependency decision, logged in docs/decisions.md. Its area and search textures are generated or embedded.
- **Settings:** off / low / high (thresholds and search steps).
- **Check:** fences, trees, cables and hoses in a still screenshot; cost per frame in performance.md.
- **Built (not compiled yet):** `render/smaa.hpp` (`SmaaQuality`, `SmaaParams`, presets, lookup tables),
  `FrameParams::smaa`, `gpu_smaa.cpp` and `shaders/smaa_*.frag`, `oe-viewer --smaa off|low|high`,
  tests in `tests/render/test_smaa.cpp`; docs/presentation.md "Anti-aliasing". Tier values to put in
  `GraphicsSettings::for_tier`: **Low** `msaa_samples = 1`, `smaa = Low`; **Medium** `msaa_samples = 2`,
  `smaa = Low`; **High** `msaa_samples = 4`, `smaa = High`; **Ultra** `msaa_samples = 4` (or 8 where
  supported), `smaa = High`. The viewer and editor still pick MSAA from `--msaa` / `RendererConfig`.

### Stage 2: lit windows at night (medium, ~900 lines) — merged 2026-12-17, built and looked at (night screenshots), not yet measured
Done: docs/presentation.md "House windows at night". The finder moved to `src/assets/openings.{hpp,cpp}`
(fire and windows share `find_object_openings`), the schedule and the window set are
`src/render/night_windows.{hpp,cpp}` with tests in `tests/render/test_night_windows.cpp`, the viewer's
side is `apps/oe-viewer/night_windows.{hpp,cpp}`. Flags: `--night-windows`, `--window-density`,
`--window-brightness`, `--window-light`. Left: night screenshots at 20:00, 23:00 and 03:00, the cost, the
debug HUD controls, the editor viewport. The original's "random at night" window lights are dark while
the night windows run.
- **Which windows:** reuse the facade-opening finder behind `FireVent` (render/src/fire.cpp and its caller) to list every building's windows once per map load, cached. Doors stay dark.
- **One schedule for every building** (project decision: the engine does not care whether it is a home, office or shop).
- **Schedule:** per window, a seeded random "on from" / "off at" time:
  - on from dusk (spread over about an hour), most off by 23:00–01:00, a few all night, a few on again before dawn;
  - the seed is the map and the window index, so every client and every run shows the same city.
- **Look:** a warm emissive quad on the window, a few colour temperatures, slight variation in brightness, bloom. Light falls on the ground in front of a lit window only through the lamp map (baked, cheap), never as cluster lights.
- **A burning building's windows** follow the fire (FireVent glow), not the schedule.
- **Settings:** on/off, density (share of windows that may ever light up), light on the ground on/off.
- **Check:** a night screenshot of the KH freeplay city at 20:00, 23:00 and 03:00.

### Stage 3: rain, thunderstorm, wetness (medium, ~1500 lines) — merged 2026-12-17: built, render tests and the weather modules' tests pass, screenshots checked; thunder sounds (CC0) not yet fetched, Release benchmark pending
- **Precipitation session (falling rain, splashes): written 2026-12-17, not built, not run.** Docs:
  presentation.md "Weather". `render/precipitation.{hpp,cpp}` (CPU, tested in
  `tests/render/test_precipitation.cpp`), `drivers/src/gpu_precip.{hpp,cpp}`, shaders `precip.vert/.frag` and
  `precip_splash.vert/.frag`, `FrameParams::precipitation`, viewer flags `--rain`, `--snow`, `--wind`,
  `--splashes`. Stateless GPU particles in a box around the camera's focus, hidden by the scene's distance
  (so they stop on ground and roofs), splashes from random screen pixels on up-facing surfaces, the 8
  nearest lamps and fires make streaks glow. Left for the coordinator: build, shader compile, night and day
  screenshots, the cost (performance.md "Rain and snow"). Not done: rain sound, the drops lit by the cluster
  grid or shadowed, a map's own `MapEnvironment` rain.
  **Fix 2026-12-17 (from playtesting):** drops moved with the camera and snow flakes glowed as huge orbs. Now
  world-stable cells (16 m, hashed per cell, only time and wind move them), flakes 1 to 2 cm and at most 4 px
  on screen, a near fade within 3 m, colour capped under the bloom threshold and a rare glint.
  **Next 2026-12-17 (D-124):** procedural snowflake shapes (atlas from `tools/gen_snowflakes.py`), CPU frustum
  culling and distance thinning of the cells, strips, and the scene test moved into the vertex shader.
- **Falling rain:**
  - GPU particles in a box around the camera: streaks, lit by the cluster lights and lamps at night.
  - Splashes on the ground and roofs, from a depth lookup.
  - Wind tilts the streaks.
- **Wetness:**
  - The sim's per-tile wetness (stage 0) drives today's wet-road look; it builds up over minutes and dries afterwards.
  - Puddles fill low spots, from a noise mask and the terrain's slope.
  - Water from hoses wets the tiles it lands on.
- **Thunderstorm:**
  - A lightning flash lights the whole scene for a few frames (a sky-coloured directional light).
  - The thunder is delayed by a random distance; sound through `src/audio`.
  - The sky darkens and the rain gets heavier.
  - Lightning does nothing in the sim.
- **Settings:** particle count, splashes on/off, puddles on/off, wet-road quality, lightning flashes on/off (for players who are sensitive to flashes).

**Surfaces part of stages 3 and 4, ground session (written 2026-12-17, nothing built or run yet):**
wet ground from the sim's grids sampled per pixel (`GroundWeatherFrame`, a small RGBA8 texture
renewed when a byte changes), puddles, rain ripples, the snow overlay with a noise edge, slush from a
client-side tyre track map, and per-vehicle roof snow (sim value, replicated, protocol 15). Details,
rules and what is not done: docs/presentation.md "Weather on surfaces", docs/sim.md "Snow on vehicles".
Flags: `--snow-cover`, `--wet`. The particles and the storm are other sessions.

### Stage 4: snow (medium, ~1200 lines) — merged 2026-12-17: built and checked in screenshots (falling snow with procedural flake shapes, cover, slush, vehicle roofs); Release benchmark pending
- **Precipitation session (falling snow): written 2026-12-17 with the rain**, the same system with
  flakes (slower, carried by the wind, sway, glitter in sun and lamps). Snow cover, vehicle roofs and slush
  are the ground session's. Heavy snow (2026-12-17, D-124 amended): 2.5 to 6 cm flakes with atlas shapes at 1.5 to 10 m, `max_particles` a density (65536 = 1 flake a m³), about 3000 to 6000 flakes in view at Ultra, a third at Low.
- **Falling snow:** GPU particles that drift with the wind and glitter in lights.
- **Snow cover, the fake overlay:**
  - Roads and ground, building roofs and vehicle roofs turn white over time from the sim's per-tile snow cover.
  - Roads stay darker slush where traffic drives: a fading mask of wheel paths.
  - Applied in the shader to surfaces whose normal faces up, masked per material (no snow on water or on hot surfaces) and by a noise edge.
- **Vehicle roofs:**
  - A parked vehicle collects snow on its up-facing surfaces.
  - The snow melts off when the vehicle drives (speed and time) or when it burns.
  - This is a per-vehicle value in the sim, replicated.
- **Nothing else gets snow:** props, people and the sides of vehicles stay as they are.
- **Settings:** particle count, snow cover on/off, vehicle-roof snow on/off.

### Stage 5: screen-space reflections (medium, under ~2000 lines; a project limit)
- **Reflection pass:** a hierarchical depth trace (Hi-Z) at half resolution on surfaces that ask for it, through a reflectivity value per material:
  - wet road and puddle, from the wetness;
  - water;
  - glass (building and vehicle windows);
  - car paint (glossy vehicle materials).
- **Where the trace misses** (off screen), fall back to today's analytic light reflections and a sky colour. Never black.
- **Frame-to-frame reuse:** a short history for the reflection buffer only, with reprojection and rejection, so the final image is never blurred (section 1).
- **Settings:** off / low / medium / high (resolution, steps), plus per surface type on/off.
- **Stop rule:** if the stage passes about 2000 lines, the session stops and reports instead of growing it.
- **Status (2026-12-17), in two phases (D-128, docs/presentation.md "Reflections").** **Phase 1 written,
  not compiled:** `render/ssr.hpp` (quality to steps, resolution, distance, thickness; tests in
  `tests/render/test_ssr.cpp`), the passes (`gpu_ssr.cpp`, `shaders/ssr_*.frag`), the hook after the
  particles in `record_scene`, `oe-viewer --ssr off|low|medium|high` and `--ssr-depth-only` (a debug mode
  that needs no reflection target: try `--wet 1`). **Phase 2 written (not compiled; main merged in):** the
  `reflect` target in the scene pass and the mesh shaders' side (`lighting.glsl`, `mesh_fragment.glsl`,
  `water.frag`: wet ground and puddles from the ground session's wetness and puddle mask, water, glass,
  glossy car paint; glass and paint are guessed from colour and snow, see presentation.md "Reflections").

### Stage 6: bounce light from probes (medium to large, ~2000 lines)

The optional [native ray path](presentation.md#dynamic-ray-tracing) now estimates
one bounce on visible scene surfaces, including emergency light returning from
walls. The full 3D probe volume and other lamp contributions remain planned.

- **The probe grid:**
  - A coarse 3D grid of light probes over the visible map area: about 2 m apart near the camera, coarser further away.
  - Each probe stores irradiance as low-order spherical harmonics.
  - It is updated over several frames from the sun and sky, and from the lamp map's street lamps.
  - Fires and emergency lights are not in it.
- **How a probe is lit:** gather from a few rays per probe per frame, traced in a compute shader against a simplified scene (terrain heights and building boxes from the instances), or a short cube-map-free approximation; the session picks one and logs why.
- **Static scenes:** probes are recomputed only when the time of day or the lamps change.
- **Shading:** surfaces blend the nearby probes into their ambient term (`lighting.glsl`), with a leak guard against walls.
- **Settings:** off / low / high (probe spacing, rays per frame, update rate), and its strength.

## 4. Order and parallel work

- **Stage 0a, 0b, 1 and 2 run side by side** (project decision, 2026-12-17: speed). The shared `graphics_settings.hpp` is on main first, with the sub-structs of stages 0–2, so stage 1 and 2 add their fields to their own sub-struct and read it without waiting for 0a. Files each owns:
  - 0a: `graphics_settings.{hpp,cpp}`, the viewer's flags and a View/Graphics HUD panel, the editor viewport;
  - 0b: `src/sim` (weather, wetness, fire coupling), `src/net`, `src/script` + `api/openemery/weather.json`, a Weather HUD panel; no shaders;
  - 1: new SMAA shaders and the post pass in `src/drivers`; does not touch `lighting.glsl`;
  - 2: the window list in `src/render`, the window emissive in the scene shaders (`lighting.glsl` is its own while it runs).
  Merge order: 0a, 0b, 1, 2; the coordinator resolves the small conflicts in the renderer and viewer files.
- **Stages 3 and 4 share the particle system;** 4 builds on 3. **Run instead as three side-by-side sessions (2026-12-17)**, split by files, with their settings sub-structs (`PrecipitationSettings`, `GroundWeatherSettings`, `StormSettings`) already on main:
  - *precipitation*: falling rain and snow, splashes, wind tilt; new particle shaders only;
  - *ground*: wet ground and puddles, the snow overlay, slush, snow on vehicle roofs (a replicated per-vehicle sim value); owns `lighting.glsl`;
  - *storm*: lightning flash, sky darkening, thunder sound (`src/audio`); no shader changes beyond frame parameters. **Status (2026-12-17): written, not built or tested** (render/storm, audio/thunder, viewer `--storm`; presentation.md "Weather"). The engine data folder `data/engine` exists (D-123) but holds **no recordings yet**: thunder is silent until the maintainers approve CC0 files (candidates in the session report).
- **Stages 5 and 6 come last;** 5 uses the wetness of stage 3.
- **Shaders:** every stage changes `lighting.glsl` or adds passes. Never run two shader-changing sessions at once on the same files. The coordinator regenerates `shaders.generated.hpp` and `shaders.generated.cpp` after each merge. Sessions do not commit either file.

## 5. Checks per stage (the coordinator runs them)

- Build `oe_tests_render` and the module tests of what changed (`sim` for weather, `net` for replication, `script` for `OEWeather`), then run them.
- `oe-viewer --screenshot` of the KH freeplay map:
  - day and night (`--time-of-day 21:00`);
  - with the stage's effect at Low and at Ultra;
  - put the pictures in the session's report.
- `oe-viewer --benchmark 20` (Release) at Low and Ultra. Low must not cost more than before; record the numbers in docs/performance.md.
- A Windows run (MSVC, D3D12 or Vulkan) before a stage is called done, when a Windows machine is available.

## 6. Answers to open questions (2026-12-17)

1. Snow on vehicle roofs: **any vehicle standing still for a while**, parked or not.
2. Window schedules: **no kinds of building at all**; one schedule with randomness for every building.
3. Rain and fire: **a burning building's roof is outdoor** (rain slows it); its rooms are not.
4. Thunder: **ship a few CC0 recordings** with OpenEmery; a mod may replace them. The base game has none (BFERF and KH have lightning particle emitters only).
5. SMAA: **Low uses SMAA alone**, without MSAA; Medium and up use both.
