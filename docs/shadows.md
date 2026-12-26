# Sun shadows

How the sun's shadows are drawn: a cache of static shadows rendered at run time,
plus a small layer for moving things drawn every frame. Decision D-016; code in
`src/render/shadows.*` (GPU-free, unit-tested), `src/drivers` (passes) and
`src/drivers/shaders/shadows.glsl` (sampling). Measurements are in
[performance.md](performance.md).

## The proposed idea, answered

> Shadows are not baked into textures. At run time all static shadows get
> baked/cached, and the cache is changed when lights or the time of day change.

**Is it a good idea?** Yes, for this game. Most of a map never moves (KH
`freeplay`: 13,600 of 17,800 instances are static), the camera looks down from
above, and the sun moves slowly. A cache turns most shadow work into a one-off
cost: in steady state only the tiles the camera scrolls into and the moving
casters are drawn. It is the same idea as the cached shadow maps in recent
engines (Unreal's virtual shadow maps cache static pages; Far Cry and Assassin's
Creed cache cascades). The cost is memory (about 110 MB of video memory at High,
25 MB at Low) and some bookkeeping, which is plain CPU code that is unit-tested.

**How does it work with levels of detail?** The cache is a clipmap: square
windows around the camera's focus, each twice as large as the previous one
(High: 6 levels, from 30 m with 1.5 cm texels to the whole map with 50 cm
texels). That is the shadow LOD: each pixel reads the finest level that covers
it and is not too fine for its size on screen. Mesh LODs, when they come, must
render the same LOD into the cache for a given level so a tile does not change
when the camera moves; the rule is "the LOD a cache level uses depends on the
level's texel size, never on the camera distance". Small casters (bounding radius
under one texel, 1.5 at Low) are skipped in coarse levels, so the far levels draw
few objects.

**How does it stay in sync?**
- *Camera moves:* the windows snap to world-aligned tiles (8×8 per level) and are
  addressed toroidally, so moving the camera renders only the newly exposed row or
  column of tiles. Nothing is copied.
- *A static object changes* (placed, removed, moved, swapped mesh, CastShadow
  toggled): the instance set records its bounding sphere; the tiles under the
  object's shadow footprint (the sphere swept along the light down to the bottom
  of the world) are marked dirty and re-rendered in the next frames.
- *Sun or time of day changes:* the sun direction used by the cache is quantized
  (0.5° at High, 1° at Low). When it moves by a step, the new direction is baked
  into a second copy of the cache over several frames (with a tile budget), while
  the old copy is still shown; then the two are cross-faded over 0.6 s. At the
  game's day speed the sun moves 0.5° every few seconds, so a re-bake is always
  finished before the next one is needed. Turning the sun fast (the debug key T,
  or `--sun-speed`) re-bakes continuously and still never shows a missing tile.
- *Dynamic lights* (sirens, fire, headlights) are local lights and do not touch this cache.
  Which of them get shadows is decided in D-083 (see "Later").
- *Moving things* (vehicles, people, anything animated) never enter the cache.
  They are drawn every frame into a separate dynamic layer with the same windows,
  and the shader takes the darker of the two.

**Does it look good?** Better than a per-frame cascade budget would allow: since
the static layer is rendered once, it can afford a 2048² texture per level (1.5
cm texels near the camera at High), soft 3×3 tent filtering and a stable result
that does not shimmer when the camera moves (texels are world-locked). Moving
casters get the same resolution and filter. Transitions between levels are
blended. Screenshots: `oe-viewer --screenshot` (see the debug view below).

**Is it worth it?** Yes for the passes, and that part is settled. Drawing every
caster in view into every level each frame measured about 4M shadow triangles and
1,500 draws per frame on KH freeplay. The cached design draws about 0.2M triangles
in about 200 draws, and its passes cost about 0.05 ms on the reference desktop. A sun re-bake
is bounded by the tile budget.
Not yet within budget: *sampling* the shadows costs 1.3 ms (Low) to 1.7 ms (High)
at 1440p on the reference desktop, against a ~1 ms target. That cost exists for any shadow
technique and comes from per-pixel work times overdraw. The fixes are a depth
pre-pass and a screen-space shadow mask; see [performance.md](performance.md).

## Design

### Levels and tiles

| | Low | High |
|---|---|---|
| Texture size per level | 1024² | 2048² |
| Levels | 5 | 6 |
| Level 0 window | 4,096 units (61 m) | 2,048 units (31 m) |
| Texel size | 4 to 64 units | 1 to 32 units |
| Cache tiles rendered per frame at most | 12 | 16 |
| Sun step | 1° | 0.5° |
| Filter | 2×2 bilinear taps (4 PCF samples each) | 3×3 bilinear taps, tent weights |
| Video memory | 20 MB cache + 2.5 MB dynamic | 96 MB cache + 12 MB dynamic |
| Dynamic layer | 512², 4 taps, every 2nd frame (levels staggered), no casters under 1.5 m or 2.5 px, alpha tests ignored | 1024², 4 taps, every frame, no casters under 1.2 px |

The cache is D16 (D32 until 2026-12-26, D-157), half the memory for a depth step of the map's depth range
/ 65,536. The renderer moves receivers 1.5 steps towards the light, so rounding never makes a surface
shadow itself.

- Light space: an orthonormal basis with `forward` along the sun's rays. Levels
  are squares in the light's x/y plane centered near the camera's focus point.
  Each level is one layer of a 2D-array depth texture.
- A level's window moves only when the focus is more than 0.75 tile from its
  center, in whole tiles. The texture address of a world point is
  `fract(light_xy / extent)`, so a tile's texels never move when the window does.
- The cache depth range covers the whole map (its bounds projected onto the light
  direction), so a tile never needs re-rendering because of depth range.
- Dirty tiles are merged into rectangles that do not cross the texture's seam, and
  each rectangle is one render pass region: the region is cleared by drawing a
  full-screen triangle at depth 1 (render passes can only clear whole textures),
  then every static caster that touches it is drawn. Coarse levels come first, so
  a new view gets a complete coarse shadow at once and the fine levels fill in.
- The finest level in use follows the camera's height: levels whose texels are
  much smaller than a pixel near the bottom of the screen are not rendered at all
  (with hysteresis). In the shader each pixel starts at the level whose texel
  matches its own size on screen (×4 texels per pixel at High, ×2 at Low).
- Each level carries a 64-bit mask of ready tiles in the uniforms. A pixel whose
  tile is not ready falls back to the next coarser level; the coarsest level always
  covers the map, so nothing is ever unshadowed for lack of a bake.

### Dynamic layer

- Same windows as the cache, but a separate D16 texture, **at a lower resolution than the cache**
  (High 1024² against 2048², Low 512² against 1024²: the shader reads it with the window's 0..1
  coordinates, so the size is free), drawn every frame (every 2nd at Low), with its depth range fitted
  to the moving casters of each level.
- A moving caster is drawn into a level only if its shadow can be seen there:
  - its bounding sphere, swept along the light down to the ground, must touch
    the view frustum;
  - it is drawn from the level the shader uses at its nearest distance to the
    camera up to the first level whose window fully contains it.
- Casters smaller than the level's texel are skipped, as in the cache.
- **Cost, and the cuts of D-130.** The layer is the part of the shadows that is paid every frame, and
  on a tile GPU a pass stores its whole texture however little it drew (6 levels of 2048² D16 are 48 MB a
  frame; at 1024² 12 MB). So, in order of expected saving:
  1. *Lower resolution* (`dynamic_resolution`): a quarter of the fill, store and cache traffic.
     Its texels are twice as wide, so the layer is filtered with 4 taps (`dynamic_filter_taps`)
     and the depth bias grows by the ratio of the texel sizes (`shadow_params4.w`).
  2. *Occupancy grid.* For every level the CPU sets one bit per cell of a 16 × 16 grid over the
     window where a moving caster's shadow disc (the bounding sphere's radius, which light-space x and y
     keep along the light) can be, padded by 4 texels. The shader reads the dynamic layer, and runs its
     filter, only in set cells: vehicles and people cover a few per cent of a window, so most pixels
     skip all of the dynamic taps. 256 bytes of uniforms.
  3. *Smaller casters are skipped* (`dynamic_min_pixels`, `dynamic_min_radius`): a caster whose
     bounding radius is under a number of screen pixels at its nearest point, or (Low) under a size in
     world units (1.5 m: people and small props get no shadow at Low), is not drawn and does not
     count in the cells. Fewer draws, fewer triangles, and no level kept alive for a speck.
  4. *Staggered updates* (`dynamic_interval`, Low only): a level is redrawn every N frames, level k on the
     frames where `(frame + k) % N == 0`, and shown as it was in between (the depth fit and the grid
     are kept with it, and the texture is not cycled: `ShadowFrame::dynamic_retained`). A level is
     always redrawn at once when its window moved, the sun changed or it was not drawn before, so
     nothing is ever missing; a fast mover's shadow trails it by one frame on the other frames, which
     is why High keeps the interval at 1.
  5. *Alpha tests ignored* (`dynamic_alpha_test = false`, Low): the alpha-tested parts of moving casters
     cast as solid, so a mesh with such parts is one draw instead of one per submesh, and the pass
     keeps hidden-surface removal.
- The cuts are one place, `ShadowConfig::for_quality`; `OE_SHADOW_TUNE` (below) overrides each of them
  for one run, to measure them one at a time.

### Shader

- `sun_shadow()` in `shadows.glsl`, called from `light_visibility()` in
  `lighting.glsl` for the light that casts shadows. Materials are untouched.
- Normal offset (1.5 texels, scaled by the angle) and a constant bias of one texel
  toward the light, plus a slope bias in the rasterizer; depth clamping instead of
  near/far clipping, so tall casters outside the depth range still cast.
- Within 5% of a level's edge the result blends into the next level; the last level fades
  out to "lit" at its outer edge.
- During a cross-fade the old set is sampled too and mixed by time.
- When every tile of a level's window is ready (nearly always) the four per-pixel tile lookups of the
  filter are one comparison of two 32-bit masks.
- The 3×3 filter first reads its four corner taps, which cover the whole 4×4 texel
  footprint; if they agree (fully lit or fully shadowed) the other five are skipped.
  The dynamic layer is not read where the cache is already fully dark.
- Alpha-tested materials (trees, fences) are alpha-tested in the shadow pass too.
- Prototype attribute `CastShadow = 0` keeps an object out of both layers
  (**likely** the original's meaning: 18 KH prototypes set it, all of them flat
  decals, light cones or glass).
- Movability: models from `prototypes/vehicles/` and `prototypes/persons/`, and
  every skinned model, are dynamic; the rest is static. (The game layer will mark
  objects that start moving later; the instance set supports changing it.)

### Tuning

`OE_SHADOW_TUNE` (an environment variable read by `ShadowConfig::for_quality`, so at start and when the
quality changes) overrides the quality's fields: `OE_SHADOW_TUNE="dyn_res=2048,dyn_taps=9,
dyn_interval=1,dyn_min_radius=0,dyn_min_px=0,dyn_alpha=1"` gives the old behaviour of the dynamic
layer at any quality; `budget=<tiles>` is the cache's tile budget, `taps=4|9` the cache filter and
`tpp=<n>` the finest texels per pixel. Without it nothing is read. It is a measuring aid, not a setting.

### Viewer controls

- `--shadows off|low|high`, key **O** cycles.
- `--sun az,el`, keys **J/L** (azimuth) and **I/K** (elevation); `--sun-speed`
  and key **T** turn the sun continuously (time of day).
- `--shadow-debug` and key **V**: each level tinted in its own colour, tile edges
  drawn, tiles rendered in the last half second shown red (cache invalidation).
- The title shows the shadow draws, cache tiles rendered this frame and whether a
  re-bake is running. `--benchmark` flies the path a third time with the sun
  turning (2°/s by default) and reports the re-bake frames separately.
- `--gpu-wait` waits for the GPU after every presented frame, so a windowed
  benchmark shows the GPU's time per frame (SDL_GPU has no timestamp queries).

## Rejected alternatives

- **Per-frame cascaded shadow maps (CSM).** Simple, but re-draws every caster
  every frame; at this map density that is the most expensive pass in the frame,
  and cascades shimmer unless texel-snapped. The dynamic layer is a CSM over
  moving casters only.
- **Virtual shadow maps** (sparse 16k pages, GPU-driven page allocation). The best
  quality, but they need GPU-driven culling, sparse or atlas paging and
  indirect drawing that SDL_GPU and the renderer do not have yet. The clipmap
  cache is a step toward them: tiles are pages with a fixed layout.
- **Baked lightmaps / shadow textures.** Ruled out by project decision: they cannot
  follow time of day, they need a bake step per map, and mods would ship them.
- **Copying the cache into the dynamic map every frame** (one shadow map to
  sample). Saves a texture read but costs a full-resolution copy per level per
  frame; sampling both layers with `min()` is cheaper.
- **A separate terrain horizon map.** Not needed: terrain is static, so it is in
  the cache, and the coarsest level covers the whole map.

## Later

- Local light shadows are decided (D-083, [presentation.md](presentation.md#lights)): street
  lamps have their occlusion baked into the static light texture; up to about 4 hero lights
  (searchlights, rotating beacons near the camera) use a small shadow atlas; flashing lights
  have none. Fire and headlight shadows are not planned yet.
- Contact-hardening (PCSS) for the High setting, screen-space contact shadows for
  small details.
- GPU culling of casters per dirty rectangle once the renderer draws indirectly.
- Mesh LODs drawn by cache level (see above).
