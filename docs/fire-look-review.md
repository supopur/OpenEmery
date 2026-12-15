# Fire look review

Critique of the placeholder fire, smoke, extinguishing agent and event effects in
`render::FireEffects` (`src/render/src/fire.cpp`), `particles.vert` and `particles.frag`.
Measured with `oe-viewer --fire-test` on `Maps/tutorial.e4m` (open concrete apron, radius 90
for fires, 150 for explosion/flare-up, 80 for arc; `1600x900`).

## Cross-cutting problems

- **Pale cream/white saw-tooth cutouts.** `FlameA`/`FlameB` gave every flame quad high
  coverage across a pointed triangle silhouette with a hard horizontal cutoff at the bottom
  edge (`h = 0`). Combined with pure additive blending (`alpha = 0`) and `flame_brightness`
  1.9–7.0, 5–10 overlapping quads stacked to linear HDR values of 10–40. `pbr_neutral` tone
  mapping desaturated those highlights to pale peach/cream/white.
- **No per-pixel temperature gradient.** `particles.frag` only multiplied `in_color.rgb * tex.r`.
  Every pixel of a flame had the same hue as its particle tint, instead of transitioning from
  a hot core through saturated orange-amber to deep red-orange/crimson at the edges and
  licking tips.
- **Flat cards and floating scraps.** 64 small upright quads (`angle` ±0.25 rad) read like
  vertical picket-fence spikes, and shrinking older particles (`size1 = 0.35 * size0`) left
  detached floating triangle scraps above the fire.
- **Smooth airbrush smoke slabs.** `SmokeA`/`SmokeB` packed identical greyscale into `R=G=B`
  at 128×128, and `particles.frag` ignored `G` and `B`. Smoke puffs looked like flat blurry
  airbrush smudges up close with no 3D cauliflower lobe/crevice shading.

## Fire types

### Solid (wood, paper, furniture, buildings)

- **Bad:** Reads as a bunch of pale cream (`#FFD8A8`) jagged spikes with visible straight
  bottom quad edges against the scorch mark. Almost no rich orange or red-orange in the body
  or tips; tips look washed out and detached. Smoke is a dark blurry smudge directly above
  the flames rather than warm grey-brown rolling plumes that start darker at the base and
  lighten as they mix with air. From game camera height (`distance = 2200`+), it is
  indistinguishable from Plastic and Vegetation. Embers are sparse and barely visible in
  daylight.
- **Fix:** Replace the spiky `FlameA`/`FlameB` textures with multi-octave turbulent flame
  sheets that fade smoothly to zero on all sides and carry temperature (`R`) + filament detail
  (`G`). Use partial absorption (`flame_absorption > 0`) with premultiplied blending so stacked
  quads converge to saturated amber-orange instead of blowing out to cream, reserving
  yellow-white only for the small hot base core. Encode billow normal XY + cavity in
  `SmokeA`/`SmokeB` (`G,B` normal, `R` cavity) at 256×256 and light smoke per-pixel in
  `particles.frag`. Make Solid smoke start medium-dark charcoal-grey at the flame tops and
  lighten to warm grey-brown as it spreads.
- **After:** Rich amber-orange flames with bright golden inner ribbons, ragged licking tips
  with no straight quad cuts or floating triangle scraps, grounded cleanly over the scorch
  mark. Smoke rises smoothly from the upper flames as a warm grey-brown column with visible
  billow depth, and glowing orange embers drift upward through the plume. Remaining limitation:
  individual upright flame ribbons at close range still reveal slight parallel sheet alignment.

### Plastic (plastics, rubber, tyres, car interiors)

- **Bad:** Visually identical to Solid in flame shape and colour (pale peach spikes). The
  smoke is dark, which helps, but up close it looks like a featureless black airbrush blotch
  floating slightly detached above the cream flames rather than heavy, oily, turbulent black
  soot rolling straight out of deeper orange-red flames.
- **Fix:** Shift plastic flames hotter-to-sootier: rich deep orange-amber core transitioning
  to smoky red-orange tips that disappear into thick black soot. Spawn smoke lower
  (`smoke_start = 0.40`) with high density, larger billowing puffs and dark charcoal-black
  albedo (`0.042`) lit on sun-facing folds so the puffs keep form.
- **After:** Distinctly deeper red-orange flames visibly swallowed by dense, rolling black soot
  starting inside the upper third of the fire. Reads immediately as a synthetic/rubber fire
  from both close-up and game camera distance (`after_day_all.png`).

### Liquid (petrol, diesel, oil pools)

- **Bad:** Looks like a slightly taller stack of the same pale cream triangles with more
  floating triangle scraps detached near the top. Does not read as a wide, vigorous, rolling
  pool fire of burning fuel; the base looks narrow and spiky instead of wide and churning.
- **Fix:** Make Liquid wider at the base (`flame_spread = 1.0`) with higher density (`1.25`),
  stronger flicker and faster upward curl. Colour spans a bright yellow-orange heart through
  vivid orange into deep red-orange rolling tongues under dense, fast-rising black hydrocarbon
  smoke.
- **After:** Tall, wide, energetic orange-gold pool fire with a dense, tall black hydrocarbon
  plume clearly wider and more vigorous than Solid and taller/brighter than Plastic, with zero
  floating triangle scraps.

### Gas (gas leaks and jets)

- **Bad:** Blown-out solid white-lavender glowing cutout (`flame_base` stacked over bright
  core saturates all channels to pure pale purple-white). Hard jagged triangle silhouette,
  wrong width (looks like a bonfire rather than a pressurized jet), and faint grey smoke
  column above despite gas burning clean.
- **Fix:** Narrow, fast vertical jet (`flame_spread = 0.38`, `flame_speed = 2.0`), very low
  absorption (`0.04`), translucent cyan-blue premixed zone (`{0.08, 0.48, 1.55}`) mixed cleanly
  into the lower 35% of young particles and transitioning to a bright yellow-orange upper plume.
  Drop smoke opacity to near zero (`0.03`) and moderate haze (`0.75`).
- **After:** Compact, fast vertical jet with an unmistakable translucent cyan-blue lower cone
  and bright yellow-orange upper plume, virtually smokeless with a clean heat-shimmer column
  above. Reads unmistakably at all distances and at dusk.

### Electrical (switchgear, cables)

- **Bad:** Reads as a smaller, weaker copy of Solid (pale cream spikes) with a handful of
  tiny dim straight needles and plain dark grey smoke. Does not read as energized electrical
  faulting or arcing at a glance, especially from medium/game camera height.
- **Fix:** Give Electrical smaller, sputtery orange-yellow insulation flames (`flame_height =
  1.3`) over a pulsing cyan-blue arc core (`flame_base = {0.20, 0.68, 1.9}`, strong fast
  flicker), paired with abundant cyan-white electric sparks (`sparks = 3.2`, `spark_color =
  {0.55, 0.85, 1.0}`) and acrid dark grey-blue smoke.
- **After:** Immediately recognizable at both close-up and game height (`after_day_all.png`,
  `after_electrical_med.png`): small erratic orange flames rising out of a flickering cyan-blue
  electrical base, spraying bright blue-white sparks onto the ground under dark grey-blue
  smoke.

### Vegetation (grass, bushes, trees)

- **Bad:** Indistinguishable from Solid in `before_day_all.png` except slightly lighter grey
  smoke. Pale cream triangles, almost no visible drifting glowing embers in daylight (`ember`
  size 4→2 is sub-pixel at medium distance), and uniform upright flame cards.
- **Fix:** Airy, fast-flickering yellow-orange flames (`flame_absorption = 0.12`, `flame_speed =
  1.35`, `flicker = 0.55`), boosted larger drifting glowing embers (`embers = 4.0`, size
  `6.5→2.8`), and light warm tan-grey/ash-white smoke (`{0.52, 0.49, 0.44}`).
- **After:** Lighter, airier yellow-orange fire with clearly visible glowing orange embers
  drifting high into a distinctly lighter tan-grey smoke plume — clearly separated from Solid,
  Plastic and Liquid in both close-up and overview shots.

### Metal (magnesium and other metals)

- **Bad:** A clump of solid `#FFFFFF` paper cutouts with jagged edges, plus a featureless
  blurry white airbrush smoke cloud. Reads as white paint rather than an incandescent metal
  fire.
- **Fix:** Pure radiative flame (`flame_absorption = 0.0`) with cool white-silver core and
  pale warm-gold outer edge, strong white-blue `Glow` halo (`light_power = 2.4`), dense
  white-gold sparks (`sparks = 3.5`), and sunlit white magnesium-oxide smoke with 3D billow
  shading.
- **After:** Blindingly bright white-silver core with soft halo glow, brisk shower of white-gold
  sparks across the ground, and thick sunlit billowing white oxide smoke. Remaining limitation:
  without post-process bloom, the white core relies on tone-map highlight saturation and `Glow`
  halo rather than true optical glare.

## Extinguishing agents and events

### Agents (`water jet`, `water spray`, `foam`, `powder`, `CO2`)

- **Bad:** `water spray` is almost invisible; `water jet` and `foam` look thin and painted;
  `powder` and `CO2` streams are sparse rows of small dots with weak clouds.
- **Fix:** Raise stream particle counts (`256` water/foam, `128` powder/CO2) and steam/cloud
  counts (`48` on fire), raise spray size (`spray_size = 2.0`) and opacity (`0.36 * (1 - 0.3
  * spray)`), use textured `SmokeA` puffs for unstretched mist/powder/CO2 streams, widen powder
  cloud sizes and give CO2 a denser crisp horn cone that fades quickly (`opacity * 0.08` at
  end).
- **After:** All five agents are clearly visible and distinct: coherent pressurized `water jet`
  with steam plume, visible misty `water spray` fan cone + heavy steam, frothy `foam` stream
  + persistent ground blanket, dense billowing white-chalk `powder` cone and hanging cloud,
  and sharp snow-white `CO2` cone that disperses rapidly.

### Events (`explosion`, `flare-up`, `arc`)

- **Bad:** `explosion` blows out to flat `#FFFDF0` cream with heavy glass-ripple haze and
  little visible blast smoke; `flare-up` looks like a pale cream fire without visible burning
  droplets; `arc` looks like an ordinary pale fire with a faint blue smudge.
- **Fix:** Add temperature gradient and mild absorption (`0.16`) to `Explosion` and `FlareUp`
  fireballs, expand `Explosion` fireball radially (`upright = false` for non-upward bursts),
  enlarge and accelerate `Explosion` blast smoke (`fade_in` over `t = 0..0.025`, `shape = 1.8r
  → 4.5r`), tame shock haze (`1.3`), enlarge `FlareUp` falling droplets (`18→8`), and boost
  `Arc` cyan-white flash (`* 5.2`) and electric spark burst (`96` sparks, `7→3`, stretch
  `0.075`).
- **After:** `Explosion` shows a turbulent golden-orange fireball veined with dark blast smoke,
  streaking sparks and subtle shock distortion; `FlareUp` throws a tall rolling orange fireball
  with white steam and bright falling fuel droplets; `Arc` produces an intense cyan-white flash
  and dense spray of electric sparks.
