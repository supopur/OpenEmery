# Performance and stability

Performance and stability are the project's first concern among engine qualities
(decision D-013). Visuals come second ([presentation.md](presentation.md)) and may
not cost much performance. Every design choice is checked against this file.

## Targets

Proposed; adjust when the first benchmarks exist.

| Scene | Target | Status |
|---|---|---|
| KH `Maps/freeplay.e4m` with traffic and people | 60 fps or more at 1440p on a mid-range GPU (around a GeForce RTX 3060), 1% lows above 45 fps | static map only (no traffic or scripts yet), see below |
| Same scene, integrated GPU (e.g. Apple M1, Intel Iris Xe) at 1080p | 30 fps or more | not measured yet |
| Map load, cached | under 5 s | not measured yet |

### Measurements

Set `OE_VIEWER_FRAME_LOG=1` for a viewer session to print a summary to standard error
with each title update (about twice a second). It reports elapsed time, frames, average
rate, average and worst frame interval, average CPU recording time, and the last frame's
draw and instance counts. It also shows the fog range (-1 when disabled) and camera
distance in scene units. Loading intervals are marked. Frame intervals include waits,
not just drawing. Compare with `OE_VIEWER_VERBOSE=1` server ticks for simulation stalls.
Use `--benchmark` for repeatable runs; neither variable is needed for normal play.

`oe-viewer --benchmark` (M3), KH `freeplay`, static map: placed objects and
terrain, no traffic, people moving, scripts, water, decals or shadows yet.
Release build, 4× MSAA, vsync off, a fixed camera path flown twice.

| Date | Machine | Resolution | Average | 1% low | Slowest | CPU per frame | Draws |
|---|---|---|---|---|---|---|---|
| 2026-12-14 | Reference desktop (discrete GPU, Vulkan on Windows) | 3440×1369 | 2.89 ms (346 fps) | 193 fps | 5.8 ms | 0.12 ms culling + 0.4 ms recording | 644 average, 1,776 max |
| 2026-12-14 | Reference laptop (integrated GPU, Metal) | 2560×1440 | about 330 fps | about 53 fps | one display refresh | 0.2 ms culling + 0.8 ms recording | about 500 |

- The GPU sets the pace on Windows; the engine's CPU work is about 0.5 ms of a 2.9 ms frame.
- The macOS 1% low comes from frames that wait a whole display refresh in window
  presentation, not from engine work; Windows shows no such spikes.
- 0 heap allocations per frame in steady state on both.
- Loading: 1.5 s (Windows) and 2.4 s (macOS) with the files in the OS cache; 17.5 s
  for the first read from disk on Windows.

#### Physics (Jolt, D-082)

`tests/sim/test_physics.cpp` "cost of 300 bodies per tick": 300 crates dropped from 2 to 11 m onto flat
ground, 100 ticks (5 s: fall, pile-up, settling), Release, reference laptop, whole `Simulation::tick`:
mean 0.62 ms, worst 1.6 ms (the 50 ms tick leaves plenty); once everything sleeps the physics step
costs about 0.01 ms. Debug builds are 20 times slower (13 ms mean).

#### Sun shadows (D-016, [shadows.md](shadows.md))

KH `freeplay`, Release, 2560×1440, 4× MSAA, `--offscreen` (each frame waited for,
so the GPU's time per frame), camera path flown three times, the third with the
sun turning at 2°/s (a re-bake started every 0.25–0.5 s, always cross-fading: far
more than the game's day cycle would cause).

| 2026-12-14, reference desktop, Vulkan | GPU per frame, steady | 1% low | Sun turning: average | Sun turning: slowest frame | Shadow draws / triangles |
|---|---|---|---|---|---|
| Shadows off | 1.94 ms | 217 fps | – | – | – |
| Low | 3.26 ms (+1.3) | 135 fps | 4.33 ms | 10.6 ms | 171 / 0.17M |
| High | 3.64 ms (+1.7) | 125 fps | 5.00 ms | 12.0 ms | 200 / 0.18M |

- **Over the ~1 ms budget**, and the cost is not where a classic shadow map pays it:
  the shadow passes themselves cost about 0.05 ms (measured by turning sampling off).
  Nearly all of it is per-pixel sampling in the main pass (level selection, tile
  checks, filter taps, about 0.4 ms of it the dynamic layer), multiplied by overdraw:
  there is no depth pre-pass, so hidden fragments are shadowed too. Next steps, in
  order: a depth pre-pass (helps all lighting), then a screen-space shadow mask
  (shadows computed once per pixel, at sample rate only at edges).
- An exact early-out in the 3×3 filter (the four corner taps cover the whole footprint)
  took High from 4.59 to 3.89 ms; a narrower level blend band (0.12 → 0.05 of the
  window) saved about 0.3 ms more.
- CPU: +0.1 ms culling and +0.07 ms recording per frame at High.
- Reference laptop (Metal): measured, but it was shared with other builds and its GPU
  clock varies when every frame is waited for; GPU times varied by more than the
  shadow cost (off 5.5–15 ms between runs). Not used for the budget.

**Dynamic-layer cuts (D-130, 2026-12-17, written before any measurement).** `--measure-graphics` on the
reference laptop (KH freeplay, Ultra, 1280×720, rain) had sun shadows at High at about 2.1 ms with 450 to 570
draws. Expected, to be checked one change at a time with `OE_SHADOW_TUNE` (see [shadows.md](shadows.md)
"Tuning"): the dynamic layer at 1024² instead of 2048² (`dyn_res`) about 0.5 to 0.7 ms; the occupancy grid
(the shader skips the dynamic taps; `dyn_taps=9` plus no grid is the old cost) about 0.1 to 0.3 ms; casters
under 1.2 px (`dyn_min_px`) about 0.05 to 0.15 ms and fewer draws. Aim: High under 1.0 ms. Low (512²,
every 2nd frame, no casters under 1.5 m, alpha tests ignored): aim under 0.5 ms. If High is still over, the
next steps are `dyn_interval=2` (visible as a one-frame trail on fast vehicles) and the cache as D16.

#### Water, decals, detail polygons, depth pre-pass (D-030 to D-032)

KH `freeplay` (8 liquids, 308 decals, 474 detail polygons = 496k overlay triangles in
291 batches), Release, 2560×1440, 4× MSAA, `--offscreen`, steady-state pass, water
High, decals on.

| 2026-12-14, reference desktop, Vulkan, shadows off | Frame (GPU waited for) | 1% low | Allocations per frame |
|---|---|---|---|
| Before (no water, no overlays) | 2.25 ms | 221 fps | 0 |
| Water + overlays, depth pre-pass on | 2.66 ms | 190 fps | 0 |
| Water + overlays, depth pre-pass off | 2.62 ms | 194 fps | 0 |

- Water and overlays together cost about 0.4 ms at 1440p; draws per frame rise from
  about 1,400 to about 1,900–2,600 (overlay batches and the pre-pass).
- Without shadows the pre-pass does not pay: the extra depth-only draws cost about
  as much as the shading they save. Its purpose is shadow sampling on overdraw;
  **the runs with shadows (High, pre-pass on and off) were not finished**, so whether
  it fixes the shadow cost recorded above is still open. Measure before changing its
  default.
- macOS (Metal) runs were stopped before they finished; no numbers.

For comparison, the original game runs modded maps at about 15–20 fps (play
observation; not measured).

#### In-game interface (D-078)

Base `freeplay`, `oe-viewer --sim --hud-open fire`, Release, 1920 × 1080, `--offscreen`,
steady-state pass. "Interface" is the CPU time of `HudView::frame` (snapshot to HUD
data, input, layout, building the draw list); drawing is one draw per texture change
inside the tone-mapping pass.

| 2026-12-15, reference laptop, Metal | Interface CPU per frame (slowest) | UI draws | UI vertices | Heap allocations per frame |
|---|---|---|---|---|
| First version | 0.918 ms (2.51 ms) | 62 | 395 | about 19,400 |
| Element lookups cached, texts formatted on change, unit symbols cached | 0.060–0.133 ms (0.27–0.38 ms) | 62 | 395 | 0 in the HUD; about 13 more inside SDL/Metal than `--no-hud` |

- The first version looked up elements by name, formatted every text and folded every
  picture path each frame, and found each unit's catalogue entry by prototype for the
  minimap: all of that is now done once.
- The 13 extra allocations come from the interface's copy pass and draws inside the
  GPU driver (measured: zero inside `HudView::frame` after loading).

**Command bar (D-079), 2026-12-15, reference laptop, Release.** Main thread, same benchmark with
the test squad's firefighter selected (`--squad --select squad_ff1`): 78 UI draws and 467
vertices (62 and 395 without a selection); interface CPU 0.012 ms against 0.010 ms
without a selection on a quiet machine, 0.17 ms against 0.14 ms with other builds running
(load average 4.5–8). No allocation per frame: the bar is copied from the simulation view
only when it changed (copying it every frame cost 2 allocations).

Simulation thread: one firefighter's bar costs **0.94 ms** (Release, base scripts: about
20 commands, each with its `CheckPossible` interpreted by CINT;
`test_unit_scripts_game_data.cpp` reports it). The viewer rebuilds it on a selection
change and at most every 0.3 s, so about 1 ms every sixth 50 ms tick for one unit;
several selected units cost that per unit. If large selections show up in tick times,
rebuild only the units whose state changed or spread the units over ticks. The hover
check (`CheckTarget` of each selected unit's candidates) runs at most every 0.15 s.

### Vehicle lights (step 1, D-083)

`oe-viewer --sim --traffic --squad --benchmark 10 --offscreen` at 2560×1440 on KH `freeplay`
(Release, reference laptop, 2026-12-15), with and without `--lights blue,head,special,hazard`
(forced on every vehicle):

- Frame times differ by less than the runs differ among themselves (traffic is not repeatable;
  second pass 8.3 ms with lights, 11.1 ms without).
- The light code (CPU records, `LightFrameBuilder`) allocates nothing per frame once the
  prototypes in view are baked (measured with temporary probes).
- The frame-wide count rises by about 3 allocations per frame, from SDL and the Metal driver
  for the added copy and render passes.

Night (step 2, same run with `--time-of-day 23:00` and no forced lights, 8 s path): second pass
7.2 ms average, 1% low 56 fps; culling and animation 0.02 allocations per frame.

### Nighttime ray tracing

The numbers below were measured before the ray tracer was rebuilt (instanced
structures, temporal accumulation, traced occlusion) and must be measured again.

Apple M4, Metal, Release, base game mission 05, 2026-12-25. The stress path
orbits 12 flashing vehicles on wet streets and moves in for a close pass.
This measures rendering with the simulation off. The viewer waits for each
offscreen frame. The worker updates ray geometry asynchronously. The lamp
shader uses current flash intensities on every frame.

```sh
tools/heavy.sh build/release/apps/oe-viewer/oe-viewer --raytrace gpu --size 1920x1080 \
  --graphics high --time-of-day 23:00 --time 350 --wet 1 --light-stress 12 \
  --lights blue,head --no-hud --camera 0,0,0,-18,50,2750 --offscreen --benchmark 6 \
  "$OE_GAME_DIR" mod:Maps/m05.e4m
```

| Settings | Steady fps | Steady 1% low | Turning sun fps | Turning sun 1% low |
|---|---:|---:|---:|---:|
| High, 4× MSAA | 104.8 | 51.9 | 100.5 | 53.0 |
| High, `--msaa 1 --ssr off` | 128.2 | 62.8 | 120.0 | 57.2 |

A longer repeat with `--msaa 1 --ssr off --benchmark 12` averaged 109.9 fps
steady (16.32 ms at the 99th percentile, 55.0 fps 1% low) and 100.0 fps with
the sun turning (48.5 fps 1% low). Lowering raster sun shadows with
`--shadows low --benchmark 10` still had spikes (123.1 fps steady, 50.2 fps
1% low). These runs exceed 60 fps on average and can miss the 16.67 ms
frame budget.

All runs kept SMAA High, traced reflections, sun shadows, emergency lighting
and global illumination. The benchmark reports independent peaks for live links,
vehicles with blocked rays and vehicles with nonzero wall returns. All three
reached 12. These counters describe light paths, regardless of flash phase.
The separate count of lights with shadow maps measures the raster pass.
The 1% low averages the slowest frames. Individual frames can be slower.

### KH NG photographic shading

The same M4 on KH NG freeplay with BFERF mounted underneath, Release at
1920 × 1080 offscreen, simulation off, 2026-12-25. This run uses the
photographic style (reproduce with `--style photographic`). The path has 12 flashing vehicles,
wet roads and up to 1.55 million visible triangles. All 12 vehicles had
traced blockers and wall returns in the first lighting capture.

```sh
tools/heavy.sh build/release/apps/oe-viewer/oe-viewer --graphics high --style photographic --size 1920x1080 \
  --msaa 1 --ssr off --time-of-day 22:00 --time 80 --wet 1 --light-stress 12 \
  --lights blue,head --raytrace gpu --camera 3910,-780,0,-28,43,1140 --benchmark 5 \
  --offscreen "$OE_GAME_DIR" "$BFERF_DIR" "$KH_NG_DIR" mod:Maps/freeplay.e4m
```

| Settings | Steady fps | Steady 1% low | Turning sun fps |
|---|---:|---:|---:|
| As above | 52.4 | 25.5 | 50.4 |
| Add `--shadows low --light-shadows off --smaa low` | 60.4 | 31.5 | 54.9 |

The second run reduces raster sun shadow detail, disables the separate
searchlight and nearby lamp shadows and shortens edge searches. Traced
emergency lighting stays on. Both runs occasionally exceed 16.67 ms.

### 150 flashing vehicles (step 3, D-083)

**The reference desktop numbers of the enhanced look (steps 4, 5, 6 and 8 below) are too low and need
measuring again.** Until 2026-12-16 the `Lighting` uniform block was longer than Vulkan reads
(presentation.md "Uniform blocks"), so on Windows the mesh shaders did not shade by the light grid,
the lamp map or the hero lights, and surfaces lit by time of day were black. Passes with their own
shaders (binning, coronas, lit polygons, bakes, shadow atlases) did run. The reference laptop numbers are not
affected, which is likely why the laptop looked so much more expensive at shading.

KH `freeplay` with BFERF mounted, `--time-of-day 23:00 --light-stress 150 --benchmark 30
--offscreen --light-compare` (Release, 2560x1440, 2026-12-15). The lights' cost is the median
difference in GPU time between a frame that draws them and the frame before it that draws none;
SDL_GPU has no per-pass timers.

| GPU time of the lights | Reference desktop, Windows, Vulkan | Reference laptop, Metal | Target |
|---|---|---|---|
| All, reference mix | **0.18 ms** (whole grid 0.16, close up 0.20) | 0.53 ms (0.47, 0.89) | 1.0 ms |
| All, only the five-corona vehicle | 0.18 ms (0.21, 0.18) | about 1.1 ms (0.6, 1.3; shorter run) | 1.0 ms |
| of the mix: radiation quads | 0.17 ms | 0.46 ms | |
| of the mix: lit polygons, coronas | 0.02 ms, under 0.01 ms | 0.15 ms, 0.09 ms | |
| Night city without the stress vehicles | 0.06 ms | 0.33 ms (shorter run) | 0.5 ms |

- Per frame in the mix: about 250 lit objects, 3,500 coronas, 150k lit polygon vertices and
  1,000 radiation quads; in the worst case 6,800 coronas, 200k vertices and 1,300 quads.
- CPU for the light records: about 0.1 ms (target 0.2 ms), no allocations once baked.
- GPU memory of the lights: 6.4 MB (target 10 MB).
- Radiation quads dominate: they are fill (large quads close to the camera).
- The reference laptop numbers were taken while another program used 50-80 % of its GPU, so they are too
  high, and they scatter by about 0.3 ms.

Whole frames of the same scene on the reference desktop, in a window at 3440x1369 (`--gpu-wait`): 10.2 ms
average (98 fps), median 8.2 ms, 1% low 49 fps. Offscreen at 2560x1440: 8.4 ms with lights,
8.0 ms with `--lights off` (1% low 64 and 67 fps). The whole-grid view is the expensive one
(about 11 ms of GPU time with or without lights, mostly the 150 vehicles and their shadows).
No optimisation of the legacy lights was needed.

### The enhanced look (step 4, D-084)

The same scene and method, `--benchmark 30` (2026-12-15). `--light-compare` draws the two
looks in turn; "enhanced" is everything, so what step 4 adds is its difference to "legacy".

| GPU time of the lights, reference mix | Reference desktop, Vulkan | Reference laptop, Metal | Target (reference desktop) |
|---|---|---|---|
| Legacy look | 0.19 ms | 0.4-0.9 ms | 1.0 ms |
| Enhanced look | **0.50 ms** (worst vehicle only: 0.52) | about 6.7 ms | |
| Step 4's share: grid, shading, retroreflection | about 0.3 ms | about 6 ms | 1.6 ms |

- In a window at 2560x1440 (reference desktop): 9.0 ms frames (111 fps), 1 % low 60 fps.
- Up to 1,716 surface lights in a frame before flashing darkens most. CPU 0.11 ms, no
  allocations. GPU memory of all lights 12.6 MB, of it the grid 6.2 MB (target 8 MB).
- **This measurement used one thread per screen tile.** The first version entered each light
  into its clusters with an atomic counter, and that contention alone cost 2.2 ms on the
  reference desktop (the same on the reference laptop was small). For the later parallel
  implementation see [BFERF graphics presets](#bferf-graphics-presets).
- **The reference laptop pays for the shading, not the grid** (measured with each switched off): the loop
  over a cluster's lights in the mesh shaders. Loading a light's fields only when in reach
  changed nothing. Not optimised: fewer or shorter lights per cluster would be the lever.
  The reference laptop numbers scatter by several milliseconds.

### Fixed lamps baked into a texture (step 5, D-085)

Kralovske Hradiste freeplay at 23:00, about 1,100 fixed lamps, reference desktop at 2560x1440,
`--benchmark 30 --light-compare` without stress vehicles (2026-12-15). "no lamp map" is the
enhanced look with the original's flat glow quads instead.

| GPU time over no lights | first path | close along a row | Target |
|---|---|---|---|
| Enhanced with the lamp map | 0.06 ms | 0.05 ms | |
| Enhanced, no lamp map | 0.12 ms | 0.10 ms | |
| Sampling the lamp map | below the quads it replaces | | 0.2 ms |
| Baking 8 chunks, every frame | about 0.02 ms | | 0.3 ms |

- The baked lamps are cheaper than the quads they replace. CPU for all lights 0.08 ms, no
  allocations once baked. The textures take about 6 MB (target 8 MB).
- The whole map is baked in about 110 frames after loading.

### Hero shadows (step 6, D-087)

Kralovske Hradiste freeplay at 23:00, reference desktop at 2560x1440, `--benchmark 30 --light-compare`
(2026-12-15): the enhanced look with hero shadows against without.

| Scene | GPU for the shadows | Budget |
|---|---|---|
| Plain map | 0.01 to 0.02 ms | 0.5 ms |
| `--light-stress 150` | 0.17 to 0.23 ms | 0.5 ms |

- The atlas takes 2 MB (budget 4 MB).
- The reference laptop showed about 1.2 to 1.6 ms (median, noisy runs): over the budget there, not
  looked into.
- Not measured: the CPU time of choosing and culling (budget 0.1 ms; the benchmark now
  prints it) and the cost of a searchlight, whose tile also draws the static scene.

### Bloom, wet roads, fog light (step 7, D-088)

Kralovske Hradiste freeplay at 23:00 with `--squad`, `--wet 1 --fog 1`, reference laptop, Metal,
Debug build, a 1600x1000 window: `--measure-lights` (the debug HUD's "Measure": GPU time waited
for, each feature off in turn, medians), two runs, 2026-12-15. All on: 13.9 ms.

| Feature | GPU, reference laptop | Budget (reference desktop) | Memory |
|---|---|---|---|
| Bloom | -0.04 and 0.24 ms | 0.5 ms | 6.1 MB (budget 12) |
| Wet road | 0.67 to 0.69 ms | 0.4 ms | none |
| Fog light | 0.05 to 0.08 ms | 0.8 ms | 0.6 MB (budget 8) |
| Hero shadows (step 6) | 1.15 ms | 0.5 ms | |
| Lamp map with its lamps' hero shadows (step 5) | 1.75 to 1.82 ms | 0.2 ms + share of 0.5 | 6.3 MB |

- **Not measured on the reference desktop** (it was off), so no budget is checked for step 7.
- The same view: 658 lights with surface light, 4,988 of 28,704 clusters lit, at most 44 in one
  (a list holds 64), no overflow; 28 MB of GPU memory for all lights.
- Choosing hero lights took 0.35 ms of CPU (budget 0.1 ms), in a Debug build.

### SMAA 1x (graphics plan stage 1, D-122)

**Not measured yet**: the stage was written without a build; it still has to be measured
(`oe-viewer --benchmark 20` on the KH freeplay map, Release, `--smaa off|low|high`, with `--msaa 4`
and `--msaa 1`; `--gpu-wait` for the GPU time) and filled into this table. Low's budget: cheaper than
today's 4x MSAA when it replaces it, on the reference laptop.

| Setup | GPU ms per frame | Memory | Notes |
|---|---|---|---|
| `--msaa 4 --smaa off` (before) | | | |
| `--msaa 4 --smaa low` | | | |
| `--msaa 4 --smaa high` | | | |
| `--msaa 1 --smaa low` (the Low tier) | | | |
| `--msaa 1 --smaa off` | | | |

### Screen-space reflections (graphics plan stage 5, D-128, D-129)

First version (Hi-Z pyramid, 48 steps at High; `--measure-graphics 60`, KH freeplay, Ultra, 1280 x 720,
`--rain 1 --wet 1 --camera 0,0,0,0,40,4000`, the whole frame 17.5 ms): `reflections.quality = Off`
saved **2.8 ms by day and 2.35 ms at night**. That figure includes whatever the scene pass spends on
the `reflect` target and the surface code (not only the passes). D-129 replaced it with a trace of
fewer, longer steps and no pyramid; **not measured yet**, this table is still to be filled in. Targets:
High under 0.8 ms, Medium under 0.4 ms. Memory: the trace (RGBA16F, 8 bytes per trace texel), on High two
more of the same for the history; `FrameStats::ssr_bytes`. Not counted: the `reflect` target (RGBA8,
resolved and, with MSAA, multisampled), 4 bytes per sample of the scene pass at every quality.

| Setup | GPU ms per frame | Memory | Notes |
|---|---|---|---|
| `--ssr off` (before) | | | |
| `--ssr low` | | | frame / 4, 10 samples, trace and composite |
| `--ssr medium` | | | frame / 4, 16 samples, trace and composite |
| `--ssr high` | | | frame / 2, 24 samples, history |

### Scene style and colour presets (D-161), 2026-12-27

GTX 1070, 3440 x 1372, High, BFERF freeplay with traffic, 23:00, dry, in a window,
`--camera 600,-900,0,20,38,3800`, Release; mean frame time, 1% low in brackets:

| | before | now |
|---|---|---|
| Classic | 9.2 ms, 109 fps (73) | 9.4 ms, 107 fps (67) |
| Photographic | 24.2 ms, 41 fps (29) | 10.4 ms, 97 fps (67) |
| Photographic, `--colour photoreal` | | 10.6 ms, 94 fps (63) |
| Classic, `--colour photoreal` | | 9.9 ms, 101 fps (68) |

Photographic used the full surface shaders, with ray tracing and material maps compiled in, and with them
no foliage pre-pass. It now has slim ones of its own (`OE_PHOTO`, `kPhotoSurfaces`), also for dry
weather. Ray tracing, a mod's shaders and material maps still need the full set.

### Sky (D-162), 2026-12-27

The same setup, town view at 23:00 (Low: 13:00); a second view looks mostly at the sky at 13:00. Mean of two
runs for High and Ultra in the town, one run elsewhere:

| | `--sky off` | tier's sky |
|---|---|---|
| Low (256, 14 samples) | 3.43 ms, 291 fps | 3.61 ms, 277 fps |
| High (512, 24 samples) | 8.85 ms, 113 fps | 9.16 ms, 109 fps |
| Ultra (1024, 40 samples) | 11.90 ms, 84 fps | 12.28 ms, 81 fps |
| High, camera on the sky | 2.80 ms, 357 fps | 3.23 ms, 309 fps |

Memory (computed): the map 0.7, 2.8 or 11 MB and 0.5 MB of noise (`FrameStats::sky_bytes`); a mod's picture up
to 8 MB each. Drawing the whole map at once, when the hour or weather jumps, was not measured.

### Water ripples and wakes

Fuchsburg freeplay, GTX 1070 on Vulkan, check build. Fixed view of the ramp with
`--offscreen --benchmark 4 --size 1280x720 --camera -857,-1228,-1010,35,48,1400 --graphics high --msaa 1 --time-of-day 14:00`.
The table gives whole-frame timings from the second pass without simulation.

| Water and conditions | Average | Median | 99th percentile | Draws |
|---|---:|---:|---:|---:|
| Low, clear | 2.04 ms | 1.98 ms | 2.69 ms | 159 |
| High, clear | 2.13 ms | 2.03 ms | 2.93 ms | 159 |
| High, rain 0.85 | 2.56 ms | 2.51 ms | 3.45 ms | 162 |
| High, clear with a fixed wake | 2.31 ms | 2.23 ms | 3.47 ms | 159 |

For the fixed wake, a benchmark harness supplied a synthetic hull moving
along +Y at 360 units/s for 2.4 s to (-1220, -1040, -1010.3), sampled at
60 Hz. It kept the resulting grid in the same position throughout the run.
The actual Fuchsburg launch and moving boat were checked separately with
the mod running in the viewer on Low and High.

An isolated CPU timing of High `WaterRipples` (GCC, `-O3`, 120,000 frames at a
simulated 60 Hz) took 0.49 µs per frame for one moving hull, 0.82 µs for
four and 1.48 µs for 32. The hulls travelled parallel at 360 units/s,
260 units apart, with half-length 112 and half-width 52. This includes
sampling the paths and filling the tile masks. See [water ripples](presentation.md#water-ripples-and-wakes).

### Rain and snow (graphics plan stages 3 and 4, precipitation session)

**Detailed rain (D-159), 2026-12-27.** GTX 1070, 3440 x 1372, BFERF freeplay with traffic, 23:00, in a window,
`--camera 600,-900,0,20,38,3800`, Release; mean frame time, 1% low in brackets:

| | dry | `--wet 1 --rain 0.9`, simple | detailed |
|---|---|---|---|
| High | 9.4 ms, 107 fps (73) | 12.1 ms, 83 fps (58) | 13.2 ms, 76 fps (55) |
| Ultra | 12.1 ms, 82 fps (61) | 15.3 ms, 65 fps (45) | 16.8 ms, 59 fps (46) |

The detailed column is with the rougher wet ground and without crowns (D-160); the others are from before it.

GPU time per pass at High (offscreen, a build before the last changes to the rings, with the splash crowns D-160 removed): shading 5.6 to 6.1 ms (dry: 3.8, so most of what rain costs is
the wet ground, not the rain), far pass 0.37 to 0.80 ms, drops 0.09 ms, splashes 0.18 ms.
The rest of this section is about the simple look.

**Not measured yet**: written without a build; still to be measured (KH freeplay map, Release,
`oe-viewer --benchmark 20 --rain 1` / `--snow 1` / `--rain 1 --snow 1` against no weather, `--gpu-wait`;
`--graphics low|medium|high|ultra` for the particle budgets; day and `--time-of-day 22:00`).
Expected after the culling, thinning, strips and per-vertex scene test (presentation.md "Weather"): High 0.1 to 0.3 ms, Ultra up to twice that, Low under 0.1 ms; record `FrameStats::precip_particles` too. Budget: Low costs under 0.5 ms on the reference laptop, Ultra a few ms at most; nothing falls: zero.

| Setup | GPU ms per frame | Draws | Notes |
|---|---|---|---|
| no weather (before) | | 0 | |
| `--rain 1`, Low (24576 budget, no splashes) | | | |
| `--rain 1`, High (49152 budget, splashes) | | | |
| `--rain 1`, Ultra (65536 budget, splashes) | | | |
| `--snow 1`, High | | | |
| `--rain 1 --snow 1`, High | | | |
| `--rain 1`, High, night with lamps | | | the lamp loop |
| `--snow 1`, Low and Ultra, `--camera 0,0,0,0,20,1200` | | | heavy snow: about 3000 to 6000 flakes drawn at Ultra (`FrameStats::precip_particles` counts instances, up to about 12000 with the cells' off-screen parts), a third at Low; shapes at 1.5 to 10 m |
| `--rain 1`, Low and Ultra | | | |
| `--snow 1`, High, camera low (flakes of 5 px and more) | | | the atlas read |
| `--snow 1`, High, camera looking at the sky | | 0 | every cell culled: no draw |

### Light sidecars and emergency shadows (step 8, D-104)

The `--light-stress 150` scene above on the reference desktop at 2560x1440, offscreen with `--light-compare`
(Release, 2026-12-16), second pass. "150 sidecars" gives each of those vehicles a converted
sidecar, one rotating beacon and `stage3`. GPU time of the lights over no lights, for the path /
whole grid / close up; one run each.

| | `main` before step 8 | step 8, no sidecars | step 8, 150 sidecars | Budget |
|---|---|---|---|---|
| Legacy look | 0.19 / 0.17 / 0.20 ms | 0.19 / 0.18 / 0.21 ms | 0.22 / 0.23 / 0.22 ms | 1.0 ms |
| Enhanced look | 0.87 / 0.82 / 0.88 ms | 0.88 / 0.84 / 0.90 ms | 1.83 / 1.75 / 1.95 ms | 2.5 ms |
| of it, light shadows | about 0.2 ms | about 0.2 ms | about 0.9 ms | 0.5 ms (hero shadows) |
| CPU for the lights | 0.18 ms | 0.20 ms | **0.83 ms** | 0.2 ms |

- **Over on the CPU and on shadows** with many sidecar vehicles. Not optimised yet. Whether the
  GPU budget as a whole holds is open (below).
- `--fog 0.6` added no measurable GPU time. No new heap allocations per frame.
- Frames without any lights drawn were 0.1 to 0.16 ms slower than `main`'s (one run each, so it
  may be noise). Upload per frame was not measured.
- **The enhanced-look GPU figures here are too low and must be measured again.** On Vulkan only
  the first 4096 bytes of the `Lighting` uniform block reached the shaders (found 2026-12-16, fix
  in progress); the light grid's settings start at byte 5168, so the per-pixel shading of the
  lamps, the lamp map and hero shadows cannot have run as intended (lit surfaces render black
  there at night, on `main` too). Earlier Windows figures taken with a block this large are
  suspect for the same reason.

### Audio mixer

`oe-sound bench` (Release): looping positional voices spread over 20,000 × 20,000
units around a circling listener, half of them moving (positions sent every call),
16 clips at 11–44 kHz, mono and stereo; rendered in 512-frame calls at 48 kHz.
Cost is the time inside `Engine::render` (the audio thread), as a share of one core.

| Date | Machine | 1,000 voices, 64 mixed | 1,000 voices, 128 mixed | 4,000 voices, 64 mixed | Heap allocations in the mixer |
|---|---|---|---|---|---|
| 2026-12-14 | Reference laptop, macOS | 1.3 % (141 µs per 10.7 ms call) | 2.1 % | 2.6 % | 0 |
| 2026-12-14 | Reference desktop, Windows, MSVC | 3.2 % (338 µs per call) | 5.2 % | 6.9 % | 0 |

- A mixed voice costs about 2 µs per 1,000 output frames on the reference laptop (two Hermite
  interpolations and a 2 × 2 gain matrix per frame); a virtual voice about 1/40 of that.
- In the viewer (`--audio`), base `campaign` plays 19 ambient areas with at most 8
  mixed at once: 0.6 % of one core (Release, reference laptop).

### Replication (server and client, D-093)

`oe-sim net-bench --ticks 1200`, Release, reference laptop, 2026-12-16: one client, a squad,
five houses on fire, traffic. Mean / 99th percentile, per 50 ms tick.

| | Base freeplay | Kralovske Hradiste freeplay |
|---|---|---|
| Objects, of them moving | 6807, 520 | 9306, 1629 |
| Sent to a client per tick | 5.5 / 6.0 KB | 1.5 / 3.1 KB |
| Server: snapshot, encode, send | 0.09 / 0.61 ms | 0.30 / 1.13 ms |
| of it the delta encoding | 0.02 / 0.11 ms | 0.05 / 0.26 ms |
| Client: decode and copy | 0.03 / 0.23 ms | 0.09 / 0.38 ms |
| Join: full state | 0.9 MB, 3.5 ms | 1.4 MB, 5.6 ms |

The shared part is encoded once per tick however many clients there are; each further client
adds its own part and a copy of the bytes. 5.5 KB a tick is 110 KB/s for each client, fine on a
LAN; quantizing positions and headings is the first thing to do for slower links.

### Editor materials (D-198), 2026-12-31

Mac (Metal), 1280 × 720 offscreen, MSAA 4, m05 with a car park of cobbles that fills most of the picture, steady state, each a mean of
several noisy runs (± 1 ms). A map without materials draws the same picture as before, byte for byte, in the same time.

| | High | Low |
|---|---|---|
| Detail polygons with pictures | 8.4 to 9.9 ms | 6.1 ms |
| Materials without height | 10.8 to 12.1 ms | |
| Materials with relief | 12.1 to 12.2 ms | 10.4 ms |

Those times were before D-199, when the ground was lit twice. Two 2K materials: 37 MB of pictures, 8.4 MB baked.

### Ground under materials, and painted ground (D-199), 2026-12-31

Same machine and size, average of the first pass in two runs, ± 1 ms. The map without materials still draws the same picture byte for
byte, in the same time.

| Car park of cobbles with relief | High | Low |
|---|---|---|
| Detail polygons with pictures | 10.2 ms | 6.4 ms |
| Materials with relief | 9.7 ms | 7.6 ms |

A view by the railway, High, at noon, mean of eight passes. The last two rows are harsher than a real map: all ground is painted.

| | High |
|---|---|
| Not painted | 8.4 ms |
| One material with relief everywhere | 10.6 ms |
| Two materials without relief, wide soft edges | 11.7 ms |
| Two materials with relief, wide soft edges | 13.6 ms |

What costs is the relief, and soft edges, where both materials are lit. A hard brush and a depth of 0 are cheaper.

### Hoses (D-189)

2026-12-29, reference laptop, Release. `oe-sim hose-bench`: hoses of 104 points across 400 standing cars, `hose.pressure` and
`hose.collide` on; median per tick (1 unit = 1.6 cm).

| | Tick | Snapshot |
|---|---|---|
| No hoses | 14.0 µs | 23 µs |
| 200 hoses, 44 km, at rest | 17.2 µs | 27 µs |
| the same, 20 of them laid again from end to end every tick | 452 µs | 46 µs |
| the same, all 200 laid again every tick (worst case) | 4.4 ms | 68 µs |
| 50 hoses, 10.5 km, features off, all laid again every tick | 55 µs | 29 µs |

Water rushing in (`hose.surge`) costs about 7 µs a tick for each hose of 104 points while it fills, nothing after that.

Drawing (`oe-viewer --sim --benchmark`, base freeplay map): 100 loose hoses of about 190 m (20 km, 1135 parts) with both features cost
0.31 ms of CPU a frame while they filled and the camera moved, and the frame time stayed at 8.4 ms (with one hose: 8.3 ms). `--hose-stress 200`,
every end moving in every frame: 1.3 ms for hoses of 6000 units; before the parts it was 3.1 ms for hoses of 2400 units.

### Spatial queries (E4)

Budgets of [script-extensions-plan.md](script-extensions-plan.md); measured 2026-12-16 on the
reference laptop (Release, clang), one thread:

```bash
oe-sim query-bench
oe-sim query-bench "<game>" "<KH mod>" Maps/freeplay.e4m
```

| What | Budget | Measured (mean; worst of the run) |
|---|---|---|
| Radius query, 10,000 objects (synthetic 32768 x 32768, about 110 found) | under 20 µs, no heap allocation in the sim | 4.5 to 5.8 µs (worst 17 to 23 µs); radius 500: 0.4 to 1.0 µs; radius 5000 with about 640 found: 27 µs |
| Radius query, KH freeplay (9,305 objects, about 125 found) | as above | 4.3 µs (worst 18 µs) |
| Keeping the index when an object moves | O(1), lost in the tick time | `set_position`, a short step: 0.02 µs mean (`oe-sim bench` before and after not run) |
| Count, box, nearest vehicle | as the radius query | count 1.5 to 2.0 µs; box 4000 x 4000 5.2 to 5.5 µs; nearest vehicle 0.1 µs |
| Line of sight, 3000 apart | as the radius query | 0.3 µs synthetic; 6.3 µs on KH freeplay (worst 39 µs) |
| Route queries (KH freeplay) | a route search each, once per tick for the same question | driving distance 12.7 µs first time, 0.05 µs remembered; nearest by road over 8 candidates 76 µs (worst 199 µs) |

The "worst" column is one run's slowest call and includes scheduler noise. The radius 5000
case is over the budget only because it returns more than five times as many objects.

The radius budget is for the walk and the sort; a script call also copies the matches into a
script list.

### Tags (E3)

**Not measured yet.** Budget: 10,000 tagged objects cost under 0.1 ms per tick. A tick
without a tag change costs nothing; one with a change rebuilds the replicated view (a sort of
the tagged objects and a copy of every pair) and sends the difference. `Has`, `Add` and
`Remove` are a hash lookup and a search of at most 32 tags; `Find` walks only the tag's
objects. Measure with `oe-sim net-bench` once a mod tags thousands of objects.

### Timers (E5)

**Not measured yet.** Target: the bookkeeping of 1,000 timers costs under 0.1 ms per tick.
A tick with nothing due looks at the first timer only; each run moves one entry in a sorted
set (no allocation for a repeating one) and copies its callback's name. When one of the 128
shown timers runs, the view for the debug HUD is rebuilt. The script call itself is extra and
likely the larger part: 1,000 timers of 1 s are 50 calls a tick.

## AUBMP map overview

Reference desktop under Linux, Vulkan, Release, native 3440 × 1372, windowed, VSync off.
The viewer holds an explicit `--camera` during ordinary benchmarks. Omit it for
the usual flight. This run used High with SMAA High and MSAA off, automatic
[mesh LOD](presentation.md#mesh-detail-and-map-overview) and automatic mip selection.

```sh
build/release/apps/oe-viewer/oe-viewer --sim --benchmark 6 --size 3440x1372 \
  --graphics high --msaa 1 --smaa high --camera 0,0,0,0,85,34000 \
  "reference/game/911 - First Responders" reference/mods/AUBMP mod:Maps/freeplay.e4m
```

| Pass | Average FPS | 1% low FPS | Visible instances | Scene triangles | Shadow draws |
|---|---:|---:|---:|---:|---:|
| First | 77.4 | 50.0 | 17,205 | 6.88 M | 560 |
| Second | 74.3 | 50.5 | 18,666 | 7.20 M | 876 |
| Turning sun | 64.3 | 54.9 | 19,513 | 7.40 M | 1,068 |

The mod spawns units over time. Shorter exploratory runs before opaque shadow batching
averaged 51.8 FPS with 4× MSAA in the second pass (3 seconds). At
`--camera 0,0,0,0,42,3220` the second pass averaged 55.4 FPS with 4× MSAA
(3 seconds) and 98.6 FPS with SMAA alone (4 seconds). High still defaults to 4× MSAA.

### Backface culling on AUBMP

On the same GPU, resolution and map, culling opaque back faces gained less than 1% FPS
in both views. A temporary Release viewer used counterclockwise front faces in the opaque
depth and shading passes. Alpha-tested surfaces, shadows and overlays stayed two-sided.
The depth prepass already limits opaque shading to the nearest depth. Culling still
requires the same draw calls and vertex processing.

| Fixed view | MSAA | Two-sided | Back faces culled | FPS change | Frames per mode |
|---|---|---:|---:|---:|---:|
| Courtyard, 42°, distance 3220 | Off | 10.87 ms | 10.83 ms | +0.38% | 320 |
| Overview, 85°, distance 34000 | Off | 14.24 ms | 14.17 ms | +0.45% | 240 |
| Courtyard | 4× | 15.99 ms | 15.85 ms | +0.93% | 220 |
| Overview | 4× | 20.84 ms | 20.75 ms | +0.42% | 160 |

These are mean frame times with High, SMAA High and `--offscreen --benchmark 3.5`,
without `--sim`. After 60 warm-up frames, each block ran five frames off, ten on and
five off. Only complete blocks from the two fixed-sun passes count. In three of the four
tests the saving was smaller than twice the standard error of the paired
block differences. Separate runs also varied more than the gains.

Two courtyard screenshots with culling disabled at 960 × 540 with MSAA off were identical.
Culling changed 1,465 of 518,400 pixels, including parts of the railings.
Legacy winding varies, so the renderer keeps two-sided drawing by default.

## Incident and mission queries

Linux Release, Ryzen 7 5700X, base free play with the installed unit definitions
and 6,807 objects at startup. The comparison used the same local workspace
and benchmark harness before and after the crossing and counter changes.
The benchmark keeps the map population intact, disables new incidents and
sets train cycle time to zero. Run it three times on each build.

```sh
OE_SEED=2270017262 oe-sim incident-bench --ticks 1400 --seed 1 "$OE_GAME_DIR" Maps/freeplay.e4m
```

Each entry is the median of three run means in microseconds per query. Each
run warms the counter, then times 500 counts and 500 positive checks before
the first tick. All counts matched in all six runs. Values below a tenth of a
microsecond include substantial timer overhead. Rebuilding the index on a
changed world is outside this measurement.

| Counter | Matches | Count before | Count after | Exists before | Exists after |
|---|---:|---:|---:|---:|---:|
| Vehicles | 249 | 7.42 | 0.04 | 7.39 | 0.04 |
| Usable nb objects | 0 | 237.53 | 57.76 | 237.07 | 56.07 |
| Free hose connections | 358 | 369.79 | 13.52 | 370.27 | 0.04 |
| Cutable_Objects | 1,460 | 262.28 | 88.50 | 263.13 | 0.90 |
| Free DLKs | 0 | 33.14 | 12.53 | 33.17 | 12.78 |
| Repairable cars | 0 | 26.10 | 12.07 | 26.18 | 12.66 |
| Accessible houses | 9 | 13.34 | 0.10 | 13.38 | 0.05 |
| Injured Persons | 0 | 0.95 | 1.03 | 0.95 | 1.38 |

Each run saw seven ticks with crossing arm animation changes. The median
of run medians for those ticks was 0.368 ms before and 0.380 ms after.
The **following tick**, when the old terrain edit forced a navigation
update, went from 17.506 ms to 0.410 ms. Its worst sample over all runs
went from 19.265 ms to 0.569 ms. The remaining 1,386 ticks per run had
medians of 0.345 and 0.353 ms respectively. They include startup. On the
updated build, only tick one exceeded 10 ms in each run (92–101 ms). Seven
transitions per run are too few to estimate tail percentiles.

The people-only query was slower in this sample. Its positive check rose
from 0.95 to 1.38 microseconds on an empty result. It still visits each
person. An index of vehicle and building types cannot help that case.

The paired timings above predate linking the allocation counter into
`oe-sim`. Repeating the three runs with the counter linked gave the same
eight counts and a median of 0.451 ms for the tick after a gate change.
Startup varied from 114 to 134 ms on that repeat. These runs do not
isolate the cause of the startup variance.

### Incident allocation profiles

Run the instrumented workloads three times on a Release build.

```sh
OE_SEED=2270017262 oe-sim incident-profile "$OE_GAME_DIR" Maps/freeplay.e4m
```

The profiler counts calls to scalar `operator new`
on the simulation thread. These are whole-tick measurements, including
background work, and exclude other threads and direct allocator calls.
The table reports the median of three run averages. The baseline for
allocations already had the gate and counter changes. The next change
reused a per-thread buffer when folding prototype paths for unit and
collision lookups.

| Workload | Ticks per run | Allocations/tick before | After | Mean tick after (µs) |
|---|---:|---:|---:|---:|
| Installed pad | 600 | 100.30 | 0.10 | 23.28 |
| Blocked pad | 600 | 100.50 | 0.10 | 21.17 |
| Base map without a call | 240 | 33.03 | 3.03 | 318.87 |
| Electric shock | 240 | 33.04 | 3.04 | 312.67 |
| Track rescue | 240 | 30.38 | 0.38 | 229.16 |
| Amok drive | 240 | — | 3.16 | 306.02 |

The pad scene used a synthetic house, an installer, 500 distant vehicles
and one vehicle moved over the cushion between deployment and inflation
for the blocked run. The control kept the vehicle clear. Both workloads
benefited from the unit lookup change. The blocked pad alone accounted
for about one extra allocation every five ticks before the change.

Map runs used seed 1 and sampled eight ticks after activation. Shock added
one eligible electrical box. The track rescue waited for its approach to
finish. Amok needed a traffic car and two extra paths to start reliably, so
there is no matched earlier run for that row. The differing amounts of
elapsed simulation time make comparisons between incidents unreliable.

A separate series created and removed an object between 500 positive
vehicle queries on the same map. Refreshing the candidate lists and
answering the query took 11.67 µs on average with 0.096 allocations per
query, excluding the spawn and removal commands. Timing a warmed query
alone substantially understates the cost on a changing map.

## BFERF graphics presets

BFERF v1.0.2 freeplay, 2026-12-26, GTX 1070 and Ryzen 7 5700X, Linux, Vulkan,
Release at 3440 × 1372. Each row is a separate launch using the second
pass with a fixed camera and sun. Offscreen mode waits for the GPU every frame.
These comparisons include traffic and simulation and exclude display pacing.

### BFERF: the renderer's costs

Before and after D-157, same machine, map, seed and view (night, High unless noted). `GPU` is the
time inside passes from timestamp queries, `memory` the video memory the driver was asked for, in
steps of 64 MiB (SDL's allocation unit), so small savings can hide. Everything runs serially here (the
benchmark waits for the GPU), so a window shows a higher rate.

| Preset | Frame before → after (ms) | FPS | 1% low FPS | GPU (ms) | Memory (MB) |
|---|---:|---:|---:|---:|---:|
| Low (render scale 0.75) | 19.4 → 9.9 | 51 → 101 | 36 → 63 | 13.2 → 5.3 | 1299 → 1231 |
| Medium | 26.7 → 15.8 | 37 → 63 | 29 → 45 | 19.1 → 10.2 | 1635 → 1500 |
| High | 32.4 → 18.5 | 31 → 54 | 25 → 44 | 28.7 → 13.0 | 1836 → 1635 |
| Ultra | 43.2 → 24.9 | 23 → 40 | 19 → 31 | 31.3 → 17.0 | 2172 → 1970 |

The High frame times come from five-second runs without the profiling layer (old and new alternated),
the others from two- and three-second runs with it. High still misses 16.67 ms at 3440 × 1372.

Where High's time went, step by step:

| Step | Frame (ms) | GPU (ms) | Scene triangles |
|---|---:|---:|---:|
| Before | 35.3 | 28.7 | 7.32 M |
| Alpha-tested surfaces without holes as opaque; the others tested in the pre-pass | 25.2 | 17.4 | 7.32 M |
| Detail per instance, foliage levels, nothing under 2 px | 21.9 | 13.8 | 2.92 M |
| No animation out of view, merged pre-pass draws | 20.8 | 13.7 | 2.92 M |
| Lights read their position first; SDL patch; virtual areas indexed | 18.8 | 12.4 | 2.92 M |

Findings worth knowing:
- Four tree models with 5,600 to 14,100 triangles, 469 of them on the map, were 4.5 M of the 7.3 M triangles.
- 3.1 M of 6.1 M alpha-tested triangles had a texture without a single hole.
- `VULKAN_BindFragmentSamplers` was 15 to 17 % of the process's processor time, a linear search in
  SDL; `Simulation::colliding_with_virtual_object` 10 to 12 %, a search by name through every area. Both
  are under 1 % now. Draw recording fell from 3.1 to 2.2 ms.
- Memory: the static shadow cache 201 → 101 MB (D16), one copy of the light grid instead of about four
  (21 MB), mesh blocks in the proportion they fill (about 40 MB of index space was never used). The
  simpler levels cost 44 MB.
- What is left at High: shading 7.3 ms, the 4× MSAA resolve 1.2 ms, both pre-passes 1.8 ms. Textures
  are roughly 750 MB of the memory, the MSAA targets 270 MB.

#### Second round (D-158)

What a player gets: a real window at 3440 × 1372 without vsync, the same town at night, 4-second runs,
one per row. "Before" is the build before D-157. Low draws at 0.75 of the resolution since D-157, the others at
full resolution.

| Preset | Frame before → after (ms) | FPS | 1% low FPS | Speed-up |
|---|---:|---:|---:|---:|
| Low (render scale 0.75) | 15.8 → 4.0 | 63 → 250 | 43 → 127 | 3.9× |
| Medium | 20.4 → 7.3 | 49 → 136 | 36 → 82 | 2.8× |
| High | 29.0 → 9.1 | 35 → 110 | 27 → 73 | 3.2× |
| High with 2× MSAA | 29.0 → 7.8 | 35 → 129 | 27 → 80 | 3.7× |
| Ultra | 35.5 → 12.0 | 28 → 83 | 19 → 61 | 3.0× |

Step by step at High, offscreen, processor and GPU taking turns (slower than a window):

| Step | Frame (ms) | GPU in passes (ms) | Scene triangles |
|---|---:|---:|---:|
| After D-157 | 18.5 | 12.6 | 2.96 M |
| Lights in a grid on the ground | 17.1 | 11.7 | 2.96 M |
| Six detail levels, collapsed edges | 15.9 | 10.4 | 2.03 M |
| Dry shader variant, `spirv-opt` | 14.8 | 9.3 | 2.03 M |
| Merged and cache-ordered vertices, on the loader threads | 14.7 | 9.2 | 1.99 M |
| Render targets with their own memory (SDL patch) | 12.2 | 8.5 | 1.99 M |
| Shadow lookup in one loop, SMAA only on edges | 11.6 | 7.7 | 1.99 M |
| Two headlights and tail lights per vehicle | 11.9 | 8.0 | 1.99 M |

Video memory stayed at about 1,630 MB. What is left at High: shading 3.8 ms (1.6 of it textures and
geometry, 1.0 sun shadows, 0.8 vehicle lights), both pre-passes 1.4, the MSAA resolve 0.5; the processor
needs 2.3 ms, nearly all of it for uploads and draw recording.

### Longer steady-state check

Measured before D-157.


A separate run on the same machine and map used the command below with
`--benchmark 15` at each of High and Ultra. The NVIDIA driver was 550.163.01.
Frame statistics are for the second 15-second pass. Process peak resident
memory covers the full launch. GPU memory is the highest process reading
sampled every half second with `nvidia-smi`. These figures include all scene
resources and cannot isolate a single rotor or light grid.

| Preset | Frames | Mean ms | Median ms | p99 ms | FPS | 1% low FPS | Peak RSS KiB | GPU MiB |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| High 4× | 421 | 35.66 | 35.29 | 41.72 | 28.0 | 23.3 | 6,104,376 | 1,664 |
| Ultra 8× | 342 | 43.82 | 43.20 | 49.49 | 22.8 | 18.9 | 6,108,552 | 1,984 |

Both miss the 16.67 ms target. Ultra took 8.16 ms longer per frame than High.
The slowest 1% still spans only a few frames. This is one launch per tier.

### Live MSAA, preset mesh detail and parallel light binning

Measured before D-157.

The [presets](presentation.md#graphics-settings) now apply MSAA between frames in F12.
These runs use the same seed and enhanced lighting at every tier. The benchmark reports
the active sample count. These historical three-second runs used 32 px tiles.
At these frame counts the slowest 1% amounts to one frame per run. It cannot
establish a stable tail rate. High on the GTX 1070 achieved 29.5 FPS against
the 60 FPS target. Ultra took 8.16 ms longer than High, exceeding the planned
4 ms allowance even before comparing with Low.

| Preset | MSAA | Scene triangles | Frame (ms) | GPU wait (ms) | FPS | Worst frame (FPS) |
|---|---:|---:|---:|---:|---:|---:|
| Low | 1× | 3.89 M | 19.12 | 12.97 | 52.3 | 35.5 |
| Medium | 2× | 4.25 M | 26.46 | 19.20 | 37.8 | 28.0 |
| High | 4× | 7.31 M | 33.88 | 26.06 | 29.5 | 24.3 |
| Ultra | 8× | 7.44 M | 42.04 | 33.79 | 23.8 | 17.8 |

```sh
OE_SEED=2270017262 oe-viewer --sim --traffic --benchmark 3 --offscreen \
  --size 3440x1372 --camera 0,0,0,0,48,34000 --graphics low \
  "$OE_GAME_DIR" "reference/mods/BFERF v1.0.2" mod:Maps/freeplay.e4m
```

Low drew 47% fewer scene triangles than High. With `--lights legacy` on Low the frame
took 14.43 ms (69.3 FPS), with 8.68 ms of GPU wait. Enhanced lighting therefore still
cost about 4.7 ms per frame in this view.

High retained its previous mesh thresholds and sample count. To estimate lighting
overhead, repeat High with `--lights legacy` and subtract its frame time from the
enhanced run on each build.

| High, 4× MSAA | Legacy (ms) | Enhanced (ms) | Difference (ms) | Enhanced FPS |
|---|---:|---:|---:|---:|
| Previous Release executable | 27.79 | 40.65 | 12.86 | 24.6 |
| Updated Release executable | 26.05 | 33.88 | 7.83 | 29.5 |

These whole-frame measurements include CPU work. The scenes differed by
about 300 instances (13,500 versus 13,200), so they cannot isolate the effect
of light binning. Smaller tiles increased reported light resources from
30.29 to 51.25 MB on High. See [light binning](presentation.md#dynamic-lights-clustered-forward-binned-on-the-gpu).

As a control, the updated executable was also linked with a temporary version of
`gpu_lights.cpp` that repacked the candidates into eight-slot blocks and used the
previous compute shaders, dispatch and 64 px tiles. High took 37.99 ms (26.3 FPS,
29.98 ms GPU wait) with the old lighting path and 33.88 ms with the new one. Both
drew 7.31 M triangles. The 4.11 ms difference (10.8%) is exploratory. The
temporary control was never committed and the current tile budget differs. A separate static High screenshot at 1440 × 810 with
`--time-of-day 23:00 --lights blue,head --camera 0,0,0,0,48,10000` and the same seed
matched in every RGB channel between those two versions.

### Earlier diagnosis

Before live switching, changing presets after startup on High kept 4× MSAA.
The 4× overrides below modeled that behavior. Enhanced lighting has its own switch
(F12 → **Lights → Better look**). Low disables light shadows but still lights surfaces around lamps.

| Preset | Requested MSAA | Lighting | Frame (ms) | GPU wait (ms) | FPS |
|---|---:|---|---:|---:|---:|
| Ultra | 4× | Enhanced | 43.09 | 33.91 | 23.2 |
| Low | 4× | Enhanced | 37.02 | 28.61 | 27.0 |
| Ultra | 8× | Enhanced | 50.75 | 41.24 | 19.7 |
| Low | 1× | Enhanced | 27.03 | 19.40 | 37.0 |
| Low | 4× | Legacy | 23.90 | 16.49 | 41.8 |
| Low | 4× | Object lights off | 23.64 | 16.33 | 42.3 |
| Low | 1× | Legacy | 17.96 | 10.82 | 55.7 |

Both 4× enhanced runs drew 7.49 million scene triangles across roughly 13,500 visible
instances at native resolution. Shadow draws fell from 1,019 to 294 per frame on Low.
Low still submitted up to 1,751 candidate surface lights. Switching to legacy lighting
saved 12.12 ms of GPU wait at 4×. Keeping enhanced lighting and adding
`--bloom 0 --fog 0 --wet 0` still took 28.08 ms of GPU wait (27.5 FPS).
These measurements include several passes. The Low 4× baseline and lighting comparisons
used the seed above with `--msaa 4`, adding `--lights legacy` or `--lights off` as indicated.
Use separate launches with `--sim` because `--light-compare` changes the viewer's
lighting mode while the simulation builds its own light frame.

## Why the scenes are heavy

Counted with `tools/e4m_survey.py` (**confirmed**):

| Map | Placed objects | Persons | Vehicles | Distinct prototypes |
|---|---|---|---|---|
| Base `freeplay` | 6,224 | 192 | 249 | 2,176 |
| BFERF `freeplay` | 7,012 | 695 | 826 | 4,552 |
| KH `freeplay` | 7,290 | 1,023 | 649 | 4,892 |

Static objects grow little in the mods; persons and vehicles grow three to five
times. Those are the costly ones: animated, path-finding and scripted every tick.

Likely causes of the original's slowness (**likely**, from the data, not profiled):
one thread for everything; one draw call per object, several times per object
for the multi-pass effects in `shader.vsf` (e.g. "2 pass Shadows"); no instancing;
scripts interpreted by CINT; skinning probably on the CPU.

## Loading an unbaked mod folder

What the load of a map does to stay short; none of it changes the result.

- PNGs of 8 bits, not interlaced, are inflated with zlib and unfiltered with loops per pixel size
  (`codec::image::read_png_fast`); everything else goes to stb_image.
- Mip chains (`render::with_mips`) are filtered row by row, level 0 copied without zeroing first.
- Levels of detail: one collapse per vertex and level, the loose pieces of foliage found once for
  all levels, and the simplifier's scratch kept per thread.
- A folder is indexed without resolving every file's path (only links are resolved), its
  subfolders in parallel. Directory reads use one open and one size query. Files up to
  256 KiB are read directly. Larger files reserve the final size and append 256 KiB
  blocks, avoiding a byte-by-byte initialization pass in Debug before a script spawn.
- UTF-8 `.v3o` files are parsed where they lie, without a converted copy.
- The server reads vehicle sizes, fire and unit prototypes and collision shapes in parallel and enters
  the results in the old order, so the simulation starts in the same state.
- Large texture levels are not kept (presentation.md "Texture streaming").

Free play start with server, scripts and navigation, up to the finished picture (`oe-viewer --sim
--screenshot`, Release, MacBook with 4 + 6 cores and 16 GB, 2026-12-27, files in the system's cache;
ranges are repeated runs):

| Start | Before | After |
|---|---|---|
| BFERF free play, folder | 2.6 to 3.0 s | 2.0 to 2.4 s |
| BFERF free play, `.oemod` | | 1.6 to 2.1 s |
| Base game mission `m05` | 0.5 s | 0.4 to 0.5 s |

Without the simulation the BFERF map loads in 1.9 to 2.3 s from the folder (peak memory 5.9 to 7.0 GB,
9.7 GB before the large levels were dropped) and in 0.4 to 0.6 s from a `.oemod` (3.3 to 4.4 GB; 1.5 to 1.7 s
when the file is not in the system's cache). What is left of a start is mostly the server: the mod's
`OnLoad` (BFERF 0.2 to 0.5 s) and the navigation mesh (about 0.2 s).

## Large maps

Goal: 8 times the usual area. Test map: `oe-tool map-tile` lays copies of a map side by side
(`oe-tool map-tile --base <Data> --mod <mod> --out <folder> <map> 4 2`). BFERF free play, same laptop,
2026-12-27:

| | Usual size | 8 times |
|---|---|---|
| Load without simulation | 1.9 to 2.3 s | 6.9 s |
| Frame rate (benchmark, camera circling) | 69 to 101 fps | 101 fps |
| `oe-sim bench`, per tick | 20.5 ms | 151 ms |

Culling the usual map fell from 0.409 to 0.209 ms a frame with the instance grid. **The simulation is not
ready for a full 8x map**: a tick costs about 7 times as much with 8 times the objects and traffic.

**Zoomed out until the whole 8x map is in view** (2560 × 1600, High, MSAA 4, `--pipelined`, M4 laptop):
41 fps before the ground levels, picture cards and crowd limits of D-167, 61 to 83 fps after (by view), with 1.2 to
1.4 instead of 3.3 million triangles. The distance fog makes no difference (`--distance-fog off`): what it hides
is drawn all the same. Measure with `--pipelined`: without it the GPU idles between frames and lowers its clock.

**Larger still** (2026-12-27, same laptop, `--pipelined`, camera 1200 m up): 16 copies of BFERF, 293,000 instances, load in
6.9 s and draw at 95 fps. Bare ground of 8.5 × 12.3 km (208 × 300 chunks, a sample every 5.12 m) with 800 m mountains loads
in 1.7 to 2.2 s; flat, it draws at 280 fps. All 16 copies use the same models: a world with models of its own everywhere needs streaming, below.

**Model streaming** (D-170, 2026-12-27, same laptop with 16 GB, 1920 × 1200, High, `--benchmark 10 --offscreen --pipelined`).
8 copies of BFERF, each with its own prototypes, models and textures (9592 prototypes; `oe-tool map-tile ... --own-models <mod folder>`).
The camera crosses the whole map in 10 s, roughly 330 m/s:

| | All loaded at the start | Streamed, 4 GB budget |
|---|---|---|
| Load | 17.8 s | 9.3 s |
| Peak memory (footprint) | 16.3 GB | 12.2 GB |
| Frame time, first and second pass | 7.1 and 6.5 ms | 7.5 and 7.6 ms |
| 1% low, first and second pass | 13 and 26 fps | 32 and 29 fps |
| Slowest frame | 348 ms | 67 ms |

The first column was measured with 12 s passes. About 7 GB of the peak are there on the usual BFERF map too (render targets, shadow
caches, streamed textures). The slowest frames are at the view with 5000 draw calls and mostly wait for the GPU; streaming itself took at
most 8 to 10 ms in a frame, once 49 ms, and one of about ten flights had a single frame of 449 ms that did not come
back when measured. The usual BFERF map needs 1.3 GB of the budget and is unchanged: 3.2 to 3.4 s against 3.4 to 3.8 s to load, the same frame
times, the same picture.

**Editor**, 1470 × 956, `--benchmark 3`, which measures the view as opened and then the whole map:

| Map | Whole map before | after |
|---|---|---|
| Flat, 64 × 64 chunks (4x a side), hidden | 26 fps | 154 fps |
| Flat, 128 × 128 chunks (8x a side), hidden | 3 fps | 87 fps |
| Flat, 128 × 128 chunks, in a window | not measured | 183 fps |
| 8 copies of BFERF, in a window | not measured | 123 fps |

Every ground chunk had a vertex buffer of its own and no levels of detail, because any could be edited. Now
a chunk gets its own buffer at its first edit. A hidden editor waits for each picture, so it is slower.

## Rules

### Build and test time

Each test folder is one doctest program (`oe_tests_<module>`, D-103),
`cmake/DiscoverDoctest.cmake` registers every test case as its own CTest test with the module as
its label, and the test presets run with `"jobs": 0` (CTest picks the
core count, so this works on the 10-core reference laptop, Windows with MSVC and Linux alike).
Compiling goes through Ninja, which is parallel by default. Use `ctest --preset dev -j N`
to override.

`ctest --preset dev`, Debug, 10-core reference laptop (2026-12-15), 274 tests:

| | One CTest test (before) | One per test case, parallel (after) |
|---|---|---|
| with `OE_GAME_DIR` | 141 s | 58 s (60 s at `-j 16`) |
| without | 4.4 s | 2.4 s |

With game data the wall time is now the longest single test, "fire on the test mods'
freeplay maps" (57 s alone; the next are 22 s). Splitting that test per map would take the
run to about 25 s. Without game data the game-data tests show as Skipped, not Passed.
Tests must not depend on each other or on running alone (temp folders get random names,
each process has its own script host); mark a group that cannot run in parallel with
`RESOURCE_LOCK` or `RUN_SERIAL`, not by serializing everything.

#### One test program per module and the `check` preset (2026-12-16, D-103)

Reference desktop on Windows (16 logical cores, MSVC 14.44, `-j 8`, no ccache, clean build folder, all
targets including the viewer and editor). "Before" is one `oe_tests` program in the `dev` preset.
The `dev` figures were taken with `/Zi`, before the change to `/Z7` below.

| | Before (`dev`) | `dev` | `check` |
|---|---|---|---|
| clean build | 260 s | 246 s | 248 s |
| build folder | 15.05 GB | 16.07 GB | 9.30 GB |
| rebuild after one `src/sim` `.cpp` | 8.9 s | 8.9 s | 8.0 s |
| then the tests to run, no game data | all: 6.7 s | sim: 2.0 s | sim: 2.0 s |
| all tests with game data | 68 s | 69 s | 68 s |

A fresh folder that builds only `oe_tests_sim` (`check`): **67 s, 2.81 GB**; its 180 tests
take 2 s without game data and 37 s with it.

- `check` is smaller because it has no debug information (MSVC has no line-only format). The
  object files stay at 6.7 GB without it: most of that is the mangled names of the
  `sim::Command` variant, 1.5 KB each (see the next section). `commands.cpp.obj` is 85 MB,
  `test_commands.cpp.obj` 137 MB. Keeping the variant out of most files would shrink this.
- Incremental linking stays on in `check`: without it the folder is 7.86 GB, but the sim test
  program takes about 4 s longer to link and list after each change.
- `dev` grew by 1 GB: 13 test programs each have their own PDB and `.ilk`.
- Reference laptop (Clang, `check`, `-j4`): 19 GB, of which 13.6 GB object files, so the same symbol names
  dominate; the full build took 360 s. (`dev` was about 27 GB before the split.)

#### Full parallelism and `/Z7` on Windows (2026-12-16, D-103)

The reference desktop (16 logical cores, 32 GB) builds at full parallelism; sessions had copied
the macOS `-j4` limit from `tools/heavy.sh`. MSVC debug information is embedded in the objects
(`/Z7`), and `ccache` (4.14.4) is used when installed. The effect was not timed (project decision: no
benchmarks).

Cache hits, building `oe_tests_sim` (227 compiles, 126 of them Jolt):

| | Hits |
|---|---|
| `check`, same folder again | 100% |
| `check`, another folder | 100% |
| `check`, another folder, before the two settings below | 0% |
| `dev`, same folder again | 100% |
| `dev`, another folder | 0% |

`check` needs `hash_dir=false` (ccache hashes the build folder by default) and Jolt without its
precompiled header (that file differs per folder, so Jolt's files never hit). Both are set only
for MSVC `check` builds with ccache. `dev` keeps the folder in the hash: its debug info holds
paths.

#### `sim::Command` was the whole build folder (2026-12-17, D-115)

Reference laptop (Clang 21 and libc++, `check`, `-j4`): a `check` build folder that had built only
`oe_tests_script` and what it links was **28.5 GB**, 22 GB of it object files (a complete build
with all test programs, the viewer and the editor was bigger still: folders of up to 47 GB were seen), and it filled the
disk several times.
Cause: `sim::Command` was a `std::variant` of 196 command structs. libc++ instantiates, for a
variant, one function per alternative for each of copy, move, assignment, destruction and visit,
and for its recursive storage one per (nesting level, alternative): **84,000 functions per
translation unit** that merely copies a `Command`, each with the whole type list in its mangled name
(up to 4.8 KB). That is 219 MB of symbol names, 157 MB of debug strings (even with
`-gline-tables-only`) and 372 MB per object file; 140 files did it (every test file that includes
`simulation.hpp`, most of `src/sim`). The linker kept one copy of each symbol but wrote all of them
into the symbol table (the debug map): test programs of 330 to 450 MB of which 400 MB was
`__LINKEDIT`. Not doctest, not the generated bindings, not CINT, and `-g1` was reaching every target.
How it was found: `size -m` on an object (`__debug_str` 157 MB, symbol table 219 MB), then
`nm | c++filt` grouped by function name (38,576 `variant_detail::__union` and 38,577 `__get_alt`).

Fix: `Command` is now a small tagged union of our own (commands.hpp, D-115) whose copy, move and
destroy are a table of one tiny function per alternative in `commands.cpp`; `visit` and `get_if`
are templates over the one alternative or visitor. Code that handles a few alternatives
(`apply_sounds`, `apply_equipment`, ...) names them in a `CommandSet<...>`. A first attempt, a
class derived from `std::variant` with the special members defined in `commands.cpp`, took the
test objects from 372 MB to 2 MB but left `commands.cpp.o` at 640 MB, 130 MB for every full
`std::visit` and 400 MB of symbol names in every linked program.

| | Before | After |
|---|---|---|
| `check` folder, `oe_tests_script` only | 28.5 GB | n/a |
| `check` folder, **complete** (every target, viewer and editor) | more than 28.5 GB | **1.0 GB** |
| object files | 22 GB (381 files) | 0.45 GB (621 files, a complete build) |
| largest object | `commands.cpp.o` 511 MB; 40 test files at 372 MB | `simulation.cpp.o` 8 MB |
| `liboe_sim.a` / `liboe_script.a` | 3,069 MB / 2,741 MB | 67 MB / 12 MB |
| `oe_tests_script` / `oe_tests_sim` | 332 MB / not built | 36 MB / 26 MB |
| compile `test_tags_bridge.cpp` (a typical test file) | 13.6 s CPU, 372 MB | 1.8 s CPU, 1.7 MB |
| compile `commands.cpp` | 22.5 s CPU, 511 MB | 3.5 s CPU, 2.2 MB |

Build time, same machine (`-j4`, `CCACHE_DISABLE=1`, a fresh folder, all 661 build steps of every
target, viewer and editor): **171 s, 987 MB**. Before: the compile and link steps of the
28.5 GB folder (only `oe_tests_script` and what it needs, 398 steps) added up to 1,179 s of
work in `.ninja_log`, and the earlier note above had a complete build at 360 s and
19 GB when `Command` had fewer alternatives. A rebuild after changing `commands.hpp` is no longer a
disaster either: its dependants are small. All tests (`ctest --preset check` with game data, 717
tests, `-j4`): 713 pass; the 4 failures are the known KH script errors in `Wasserlogik.script`
(`ExecuteCommand("ZZ_Schnitt", ...)`, test 316, 351, 352, 353), the same as before the change.

Rules that keep it small (check with `find build/check -name '*.o' -size +20M`: nothing should
be listed, and `du -sh build/check` for a complete build should stay near 1 GB):
- Do not put a `std::variant` of more than about 30 alternatives in a header that many files
  include. Use the pattern of `Command`, or split it.
- Do not `std::visit` a type with many alternatives in a file that needs only some of them.
- `Command::visit` instantiates the visitor for every alternative; for a handful use
  `get_if` or a `CommandSet`.

#### The script library (`oe_script`) in Debug (2026-12-15)

`liboe_script.a` reached 2.9 GB (4 GB earlier, where Apple's `ranlib` failed). Cause: 25 files in
`src/script/src/api/` each built a `sim::Command` (a `std::variant` of about 110 command structs)
through the inline `bridge::execute`. Every object then carried the variant's copy, move and
destroy tables: about 27,000 symbols with mangled names of 1.5 KB (the whole type list is in each
name), which is 41 MB of symbol strings and, with full debug info, 29 MB of debug strings per
object. Not the generated bindings (the largest, `legacy_api_dict.cpp.o`, is 1.3 MB) and not
CINT.

Fix: API code calls `bridge::execute(cmd::Something{...})`, a template that only boxes the struct
on the heap and passes its index in `sim::Command`. The one place that builds the variant is
`src/script/src/api/command_box.cpp`. (The rule "no other file in `src/script` may name a
`sim::Command`" is not needed since D-115: `Command` is cheap to copy now; the boxing stays.)

Debug build, 10-core reference laptop, `-j4`, no ccache, viewer off (`OE_BUILD_VIEWER=OFF`):

| | Before | After |
|---|---|---|
| `liboe_script.a`, `-g1` (Clang) | 2,890 MB | 249 MB with full `-g` (the stopgap `-g1` is gone) |
| largest object | 75 MB (25 of them) | `command_box.cpp.o` 103 MB (one), next 5 MB |
| full Debug build, all targets | 173 s | 160 s |
| relink of `oe_script` (one small file recompiled, then archive) | 10 s | 1 s |

Check after changes with `ls -l build/dev/src/script/liboe_script.a` (should stay well under
1 GB) and `find build/dev/src/script -name '*.o' -size +20M`: only `command_box.cpp.o` is big.

### Measure

- Every app that renders has a frame-time display (CPU and GPU), draw-call and
  triangle counts, and a `--benchmark` mode with a fixed camera path that prints
  average and 1%-low frame times. Benchmark numbers go into this file.
- Optimizations come with before/after numbers. No "should be faster".
- Profile zones (Tracy or similar, behind a compile switch) in the main loops.

### Rendering throughput

- Draw count scales with distinct mesh/material pairs, not with objects:
  batch by mesh and material, draw repeats instanced.
- Culling over flat arrays of bounds (frustum first, GPU occlusion later).
- Levels of detail generated when assets are converted.
- Skinning on the GPU.
- Shadows of static objects are cached and re-rendered only where something
  changed (camera scrolled, object changed, sun moved a step), within a tile budget
  per frame; only moving casters are drawn every frame, and only into the levels
  where their shadows can be seen ([shadows.md](shadows.md)). No per-light
  multi-pass shading.
- Textures block-compressed with mipmaps; converted once and cached.

### Simulation and threading

Measured (`oe-sim bench`, Release, reference laptop; details in [sim.md](sim.md#cost)): KH
`freeplay` with 271 vehicles and 1,023 people on the move (vehicles avoiding each
other, junctions taken one at a time) costs 0.17 ms per tick on average (p99
0.28 ms) of the 50 ms a 20 Hz tick allows; planning 1,180 routes in one tick costs
20 ms, so mass orders must spread planning over ticks or threads. Spawn-point
traffic alone (KH, BFERF) costs 0.02–0.03 ms per tick.

Fire (`oe-sim fire-bench`, Release, reference laptop; [fire.md](fire.md)): KH `freeplay`
(7,697 fires total) with 120 houses set burning (up to 470 burning, 1,941 active)
costs **0.1802 ms** per tick on average (p99 `0.3228 ms`, max `0.3904 ms`); with
400 houses (up to 1,270 burning, 4,201 active), **0.4337 ms** on average
(p99 `0.8327 ms`, max `1.1513 ms`, 0 ticks > 2 ms).

- Fixed simulation tick (20–30 Hz), separate from rendering, which interpolates.
- Work runs as jobs on all cores: pathfinding, physics, AI, asset loading, culling.
- Render-frame preparation overlaps the next simulation tick.
- Data-oriented storage for entities (arrays of components, not object graphs).
- No allocations per frame in steady state.

### Scripts

- Legacy scripts run in CINT (D-009) on the simulation thread. The server
  automatically logs each host call taking at least **50 ms** to its log
  (stderr by default). Look for `slow script`, the file, command and method,
  wall time, then up to three API entries ranked by total elapsed time with
  their call counts. Each nested host invocation has its own counters. An API
  that invokes a script includes that time, so don't add nested totals together.
  A line with no API entries can mean the time went into interpreted code.
  This diagnostic is independent of the five-second watchdog and the HUD.
- Exact object names use an ASCII case-insensitive index in `World`.
  Each name keeps all matching slots in ascending order, including unnamed,
  hidden and unplaced objects. Creation appends, swap removal updates the two
  affected groups. Kind filters still apply and prefix queries still scan.
- CINT reads preprocessed source bytes with an in-memory cursor on all
  platforms. Windows no longer writes a temporary file per script. See
  [the CINT changes](../third_party/cint/README.md) for seek and lifetime rules.
  A macOS arm64 `check` probe compared the same interpreter on a temporary binary
  stream and the memory cursor. A script called a 12-iteration helper 558 times
  with 64 KiB between the helper and caller. Median after one warm-up, 11 calls,
  same integer result each time, 6.096 ms from a file and 4.723 ms from memory.
  This is a file I/O comparison on macOS. Native Windows timings remain open.
  [KH measurements](kh-plan.md#what-each-subsystem-does-and-the-bugs-i-could-see)
  cover named lists and synchronous helicopter spawns.
- **KH free-play start** (`fp_freeplay.script`'s `OnLoad`, reference laptop, Release, 2026-12-16; the
  original takes over 20 s per play observation): 8.3 s at first, **0.9 s** after two fixes that
  apply to every script. 6.9 s was stdio flushing all open streams on every refill of the
  in-memory script source (fixed then by setting full buffering); 0.5 s was CINT's
  `fgetc` lock and string-literal table (third_party/cint/README.md, items 8 and 9). Left:
  CINT's overload matching and temporary strings.

#### Script engine

D-197. `LegacyScriptHost::Options::engine`, on in the server (`session.cpp`). At the first call after scripts were loaded,
`vm_compiler.cpp` parses each function, works out all types and overloads, and writes instructions of 16 bytes for a machine with
registers; `vm.cpp` runs them. No cache and no waiting: all of KH takes 60 ms on a Mac and 160 ms on Windows.

- **Same behaviour as CINT:** its odd syntax, variables of the whole function, null objects, array bounds, division by zero, variables whose
  declaration did not run, the watchdog, 128 nested calls. An error names the file, the line and the running functions. The line of an
  error can be one earlier than CINT's, and texts are shorter.
- **What stays in CINT:** functions with syntax errors, `static` locals, `new`, global objects of a script's own classes, `rand()`, `break` outside
  a loop, classes defined twice, everything whose types do not fit, and callers of such functions.
  `OE_SCRIPT_ENGINE_VERBOSE=1` lists them with the reason and line.
- **Constants of other scripts** are copied; a script that uses some is compiled again when any script is loaded or unloaded.
- `OE_SCRIPT_ENGINE=0` or `1` switches it off or on in every program, so `OE_SCRIPT_ENGINE=1` with the `script` tests runs all of them on the
  engine. `--log-calls` and `--log-stubs` keep everything in CINT. `slow script` lines include compiled functions.
- **After changing it** run `oe-tool script-bench` with and without `--engine` and compare the `Fingerprint` lines (below), and
  `OE_SCRIPT_ENGINE=0|1 oe-tool scripts <game> <mod>`, which calls every command of a mod: the errors must be the same ones.
  The cases of `tests/script/test_native_parity.cpp` run through CINT, the engine and, with Clang, machine code.
- A new API function needs nothing here: the generator writes its entry.

`oe-tool script-bench`, seed 1, Release, 2026-12-31. "Before" is the code before D-196; a tick has 50 ms:

| Windows (Ryzen 7 5700X, MSVC 14.44) | Before | CINT now | Engine |
|---|---|---|---|
| KH, `ReloadBoard` | 98.5 ms (whole tick) | 36.5 ms | 0.75 ms |
| KH, tick with the ten-second loop | 50.5 ms | 25.2 ms | 1.1 ms |
| KH, ticks of 1,000 that take 5 ms or more | 136 | 41 | 21 |
| KH, loading and starting the scripts | 1,863 ms | 1,018 ms | 247 ms + 157 ms compiling |
| KH, command bar of a firefighter | 2.00 ms | 0.88 ms | 0.12 ms |
| KH, pointing at a vehicle | 2.58 ms | 1.10 ms | 0.13 ms |
| BFERF, loading and starting the scripts | 949 ms | 525 ms | 69 ms + 99 ms compiling |
| BFERF, command bar of a firefighter | 1.31 ms | 0.66 ms | 0.26 ms |
| BFERF, pointing at a vehicle | 2.64 ms | 1.19 ms | 0.30 ms |

On the M4 MacBook Air the ten-second loop's tick takes 0.47 ms (CINT 12.1, machine code 0.35), KH's firefighter bar 0.05 ms and its start
116 ms + 58 ms compiling. Functions on the engine: KH 3,167 of 3,327, BFERF 1,356 of 1,428, base game 275 of 276. What is left in slow ticks is not
script time: KH's first tick (393 ms on Windows, 220 ms on the Mac) and the simulation itself.

Checked: fingerprints equal to CINT's for all three on macOS and Windows, and under AddressSanitizer and UndefinedBehaviorSanitizer; the `script` tests on Windows with
the engine off and on; the commands of every mod in `reference/mods`. Not built on Linux yet.

#### Native scripts

D-196, off by default since D-197. `LegacyScriptHost::Options::native_compile`. After loading, the scripts go in batches of
about 150 KB through `native_transpiler.cpp` (script to C++) and `native_compiler.cpp` (a Clang process with low priority, up to four at
once, fewer on machines with little memory). A finished library is taken into use between two host calls. A function that does not
translate or compile stays in CINT, and so does every function that calls it.

- **Cache:** `~/Library/Caches/OpenEmery/scripts` (macOS), `$XDG_CACHE_HOME` or `~/.cache` (Linux), at most 256 MB, by content.
- **Limits:** 1.5 GB of memory and 2 minutes for each compiler. What exceeds them is not tried again.
- **Errors:** null objects, division by zero, array bounds, endless loops and deep recursion end the call as in CINT.
- **Not covered:** Windows (CINT only). `slow script` log lines and API call counts leave out what runs natively; `--log-calls` and
  `--log-stubs` keep everything in CINT.
- `OE_SCRIPT_NATIVE=0` or `1` switches it off or on, `OE_SCRIPT_COMPILER=<path>` picks the compiler. `OE_SCRIPT_KEEP_CPP=1` keeps the
  generated `.cpp` in the cache folder and writes `<key>.skipped`: what stayed in CINT, why, and the compiler's errors. It shows only for
  libraries built in that run, so empty the folder first.

`oe-tool script-bench [--native] [--only kh|bferf|base] <game>` measures scripts without a window. Its `Fingerprint` lines (every object's
name, place, flags and commands, and all the scripts logged) must be the same with and without `--native`;
`OE_BENCH_LOG=<file>` writes both out, to find the first difference. **Run it after every change to the translator.**
It finds the mods in `reference/mods` or in `OE_MODS_DIR`. A run is comparable only with one on the same system.

Checked on Windows (MSVC 14.44, `check`, 2026-12-31, interpreter only): the `script` and `server` tests with the base game, KH, BFERF and
FUBMP, and `script-bench` for KH and BFERF. Scripts need more stack than the 1 MB of Windows' main thread, so the test programs and
`oe-tool` are linked with 16 MB, like the server thread.

M4 MacBook Air, Release, seed 1, 2026-12-31, the same machine and hour. "Before" is the code before D-196:

| | Before | CINT now | Native |
|---|---|---|---|
| KH, tick with the ten-second loop | 18.5 ms | 11.5 ms | 0.35 ms |
| KH, ticks of 1,000 that take 5 ms or more | 21 | 15 | 2 |
| KH, loading and starting the scripts | 753 ms | 438 ms | 93 ms |
| KH, command bar of a firefighter | 0.77 ms | 0.38 ms | 0.06 ms |
| KH, pointing at a vehicle | 1.01 ms | 0.47 ms | 0.10 ms |
| BFERF, loading and starting the scripts | 395 ms | 236 ms | 31 ms |
| BFERF, command bar of a firefighter | 0.54 ms | 0.27 ms | 0.10 ms |
| Base game, command bar of a firefighter | 0.20 ms | 0.12 ms | 0.03 ms |

Native functions: KH 2,832 of 3,067, BFERF 1,319 of 1,363, base game 273 of 276. Building takes 8.8 s, 7.1 s and 1.5 s the first
time and 0.1 s from the cache. The first tick of KH (218 ms) is not script time and did not change.

Windows, interpreter only (Ryzen 7 5700X, MSVC 14.44, Release, 2026-12-31, two runs each). A tick has 50 ms:

| | Before | Now |
|---|---|---|
| KH, tick with `ReloadBoard` | 98.5 ms | 38.2 ms |
| KH, tick with the ten-second loop | 50.5 ms | 26.0 ms |
| KH, loading and starting the scripts (second run) | 1,863 ms | 1,044 ms |
| KH, command bar of a firefighter | 2.00 ms | 0.90 ms |
| KH, pointing at a vehicle | 2.58 ms | 1.11 ms |
| BFERF, loading and starting the scripts (second run) | 949 ms | 555 ms |
| BFERF, command bar of a firefighter | 1.31 ms | 0.67 ms |
| BFERF, pointing at a vehicle | 2.64 ms | 1.20 ms |

### Loading

- Legacy files are read once and converted into an engine cache (keyed by
  content), so a map loads from GPU-ready data. Mods stay unchanged on disk.
- **Headless KH memory, 2026-12-30.** macOS arm64, `check`, original KH over
  base, seed 1, traffic option off, 2,000 ticks. Two pairs of fresh processes
  in opposite orders compared the previous implementations with the name index,
  CINT cursor, spawn reads and logging enabled. Peak RSS fell from 331.5 to
  309.3 MiB and from 316.7 to 298.6 MiB. Live heap at tick 2,000 was 107.66
  and 107.62 MiB respectively in both pairs. Rebuilding the index separately
  for 9,227 slots and 645 names used 93 KiB. An isolated DRF helicopter
  prototype load peaked at 75.1 and 52.3 MiB including the mounted VFS.
  These figures exclude the client, rendering and GPU allocations.
- **Open: memory.** Kralovske Hradiste freeplay with BFERF takes 6.1 GB (macOS `footprint`,
  Debug, 2026-12-15): about 3.6 GB of graphics memory and 2.2 GB of heap. The lights are not
  the cause (the same with `--lights off`), and it does not grow once loaded. macOS has
  killed a benchmark of this map on the reference laptop (16 GB of memory).

## Simulation LOD

Far areas keep simulating at a lower level of detail (D-117, [sim.md](sim.md) "Simulation LOD").
Measured with `oe-sim` (Release, reference laptop, one run each, 2026-12-17; the machine was shared, so
treat differences under 10 % as noise).

**What costs what per tick, before** (KH `freeplay`, `bench --hide-named --traffic`: 1,180 units sent
to random places, 60 simulated seconds): average 0.285 ms (p99 0.57), of which movement 0.234 ms
(82 %), fire 0.037 ms, rest 0.014 ms; physics 0. Movement is per moving object. Fire on its own
(`fire-bench`, 120 houses lit, up to 1,945 burning): 0.43 ms average, p99 0.77 ms, **of which the
spread pass is about 80 %** (up to 337,685 pairs per pass), the per-fire update the rest. All of it
is far below the 50 ms tick, which is why KH alone does not need LOD; the cost is linear in
the objects on the whole map, and streamed maps are bigger.

**KH `freeplay`** (32,768 units wide; the default radii put most of it inside the camera's reduced zone):

| Camera | Tick avg | p99 | Movement | Movers full / reduced / coarse |
|---|---|---|---|---|
| LOD off | 0.285 ms | 0.567 | 0.234 | all exact |
| middle of the map | 0.288 ms | 0.581 | 0.237 | 1,659 / 54 / 0 |
| a corner (a tenth in) | 0.220 ms (-23 %) | 0.498 | 0.173 (-26 %) | 552 / 1,161 / 0 |

Fire (`fire-bench`, camera in a corner): 0.4306 -> 0.4152 ms average. KH has no coarse fires: the whole
map is within 20,000 units of a corner camera, so only the per-fire step of reduced fires saved
anything, and the spread pass (80 % of fire cost) did not change.

**Synthetic large maps** (`oe-sim lod-bench`: a street grid every 4,096 units, cars driving to
random road nodes and re-ordered on arrival, people walking, a tenth of the crates burning, one
camera in the middle and four units of a player spread over the map; no game data):

| Map | Objects (vehicles, persons, crates) | LOD off per tick (avg / p99 / max) | LOD on | Saving (avg, movement, p99) | Movers full / reduced / coarse | Trips finished off / on |
|---|---|---|---|---|---|---|
| 4 x 4 KH (131,072 units) | 8,500 (3,000, 4,000, 1,500) | 2.78 / 3.18 / 3.33 ms | 0.56 / 0.82 / 0.92 ms | **4.96x**, 5.6x, 3.9x | 294 / 1,370 / 5,340 | 9,335 / 9,275 |
| 8 x 8 KH (262,144 units) | 34,000 (12,000, 16,000, 6,000) | 15.5 / 21.9 / 48.0 ms | 1.98 / 3.80 / 4.19 ms | **7.86x**, 10.1x, 5.8x | 227 / 1,273 / 26,504 | 6,214 / 6,262 |

The trips finished are the same within 1 %, so far movement is not lost. The 8 x 8 map without LOD is
over a third of the 50 ms budget at p99 and spikes past it; with LOD the whole tick stays under 4.2 ms.
The tick cost with LOD is the near objects (every tick), the reduced ones (every 2nd) and the coarse
ones (every 10th): about a fifth of the movers' steps are what is left on the 4 x 4 map, an eighth on the 8 x 8.
Fire on these maps is small (0.07 and 0.38 ms) and saves 1.2 to 1.3x (isolated crates: the spread
pass has little to do); the saving on spreading fires of a city far from the camera is **not measured**.

Reproduce:

```bash
oe-sim lod-bench [--size N] [--vehicles N] [--persons N] [--crates N]
oe-sim bench --hide-named --traffic [--no-lod | --lod-camera | --lod-corner] <game> <mod> Maps/freeplay.e4m
oe-sim fire-bench [--no-lod | --lod-camera | --lod-corner] <game> <mod> Maps/freeplay.e4m
```

## Stability

- Bad mod data never crashes the engine. Codecs return errors (`oe::Result`),
  never read out of bounds (`oe::ByteReader`), and the asset layer replaces a
  broken asset with a placeholder and logs it once.
- Codecs are tested against the whole corpus (`oe-tool corpus`) and with
  truncated and corrupted input; fuzzing comes next.
- Tests also run under AddressSanitizer and UndefinedBehaviorSanitizer (the
  `asan` preset) before releases and after risky changes.
- Script errors and endless loops in mod scripts are contained: a watchdog stops
  the script and reports it, the game continues.
- Crashes write a report with a stack trace and open a window ([crash-reports.md](crash-reports.md)).
