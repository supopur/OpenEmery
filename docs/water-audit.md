# Water in OpenEmery and Fuchsburg

This is the pre-fix baseline. See [water fixes and verification](water-fixes.md) for current behaviour and open questions.

This audit covers the installed base game and Fuchsburg (FUBMP). It compares map and sound
data, mod commands and OpenEmery source at `cfa1c270` through `252f7fd2`. Measurements below
use files on disk. A scripted request, a completed action and a result visible to both players
are three different things. No live play session was recorded.

| Symptom | First place to check | Evidence and reproduction |
|---|---|---|
| Truck arrives but boat never appears | Stage ID and final truck heading, then the two trailer-child water checks | [Launch and recovery](water-boats-audit.md) |
| Boat sits low, refuses a move or passes through another boat | Free-position Z, passenger count, class, fallback route and the five-second collision timeout | [Boat movement](water-boats-audit.md#where-openemery-can-diverge) |
| Diver stops at shore but a casualty appears | Move ends before a queued script requests the actual Dive. The script runs its own search. | [Divers and wrecks](water-rescue-audit.md) |
| Swimmer vanishes or never deteriorates | Compare ground and liquid heights. Record role, injury, marker and health separately. | [Drowning and rescue](water-rescue-audit.md#drowning-is-several-different-states) |
| Tank level, stream size and fire response disagree | Compare manual and automatic orders, the action the pump script sees, delivered rate and actual debit | [Water supply, cooling, aircraft and effects](water-supply-audit.md) |
| Water sounds too loud | Measure the river loop at the bank, then add a single nozzle and burning hit separately | [Audio measurements](#audio-measurements) |

## What “volume” can mean

**Sound is the strongest lead.** The river source measures 18.9 LU louder than the small-town
loop and gets full area gain anywhere inside its polygon by default. A comparison of mixed
output at matched camera positions is still needed.

**Height depends on placement.** The ten Fuchsburg water call centres lie about one unit above
the visible river. OpenEmery can place a hull or a jumper at terrain height instead. The bed
is 18–104 units below the surface at the three nominal trailer launch samples and 525 and 191
units below at the two projected jump landings. The jumps have further acceptance checks.
Lowering the whole river would move it away from the call centres and leave a variable error.

**Flow and storage have different owners.** For the same Fuchsburg hand line, OpenEmery's
automatic fallback gives four times the manual suppression input at equal pressure. Both cost
ten litres per qualifying script update. Some automatic monitor actions can escape that check
altogether. Flow also drives sound, opacity and ground wetness, each with a separate scale.
Changing a global litres conversion cannot correct the script action names or pump timing.

## Which surface does a query see?

The installed FUBMP freeplay and multiplayer maps have identical SHA-256 hashes. They contain
eight liquids, seven Diver areas, seven Shallow Water areas, four Deep Water areas and 3,492
grid bytes equal to 253. Several systems can give different answers at the same XY.

| Layer | What OpenEmery uses it for | Fuchsburg example |
|---|---|---|
| Liquid polygon | [Viewer](../apps/oe-viewer/map_surfaces.cpp) passes authored vertices to the [mesh builder](../src/render/src/water.cpp). The [shader](../src/drivers/shaders/water.frag) uses depth and animated normals. | Fluss stays at −1010.327 within 0.001. BACHC slopes from about −806 to −1102. A constant height per map would be wrong. |
| Virtual terrain | [Navigation](../src/sim/src/nav_grid.cpp) paints mover speeds. Runtime [terrain changes](../src/sim/src/simulation_world_settings.cpp) can change access. | River spans Z −1217.37 to −967.36. River_Bridge spans −1220.40 to −1170.40. Neither top defines the river surface. |
| Area grid | [Weather mask](../src/render/src/water_mask.cpp) suppresses snow and wet ground on mapped water. It represents the loaded grid. | Later flooding by script can change movement without changing this mask. |
| Simulation | [water_at](../src/sim/src/water_air.cpp) requires a water cell, excludes points at or above deck Z minus 50 and checks solid support above terrain plus 20. Inside-water overrides take priority. Automatic detection for vehicles allows up to 800 above terrain. | The centre of Landing3 lies in the liquid but outside the surveyed water terrain polygons. Its +0.7 radius point lies in Deep Water. Grid classification needs its own check. |
| Object placement | [Free placement](../src/script/src/api/range_queries.cpp) and [parking](../src/sim/src/parking.cpp) use ground or deck. Boat routes normally preserve initial Z. | A misplaced hull can remain submerged for the whole trip. Check model origin, child offset, search output and draft independently. |
| Sound | An area has its own outline, height and clip. | Fluss sound actor 6929916 has 43 points at −1011.73. Liquid 4076669 has 56 points. |

The [editor manual](legacy/editor-manual.md) calls for level boating water covered by water
terrain. It also lists current limits. The [map tail](formats/e4m.md#possible-water-current-settings)
contains a likely direction and two factors. The legacy codec preserves these bytes as
`freeplay_bounds`. The [native environment](../src/model/include/oe/model/map.hpp) has
current limits, but [vehicle driving](../src/sim/src/vehicle_drive.cpp) applies no directional
current factor. Compare equal-length upstream, downstream and cross-stream legs from cruising
speed on FUBMP, missions 8 and 14 and a neutral map. Separate prescribed path motion from
player orders and record the heading, speed cap, actual speed and elapsed time.

## Floods, physics and bridges

- **Mission 20** deactivates the second liquid at startup (line 512). At lines 1994–2034
  it enables dive terrain, deep water, boat points and the liquid, reveals ships and people,
  sets roles and paths and changes ambient volumes. The viewer builds all liquid meshes.
  `ActivateLiquid` and `DeactivateLiquid` return false in the [generated
  stubs](../src/script/generated/legacy_api_stubs.cpp). A successful rescue says little about
  the timing of the flood image. Compare the same camera before and after the trigger on
  both clients, including a late join.
- **Floating bodies** have a different problem. Mission 8 requests floatage 1.03 in its
  wagon sequence (1783), mission 13 requests 100 for four bridge pieces (605–608), and
  mission 14 tests floating at 504, 746 and 758. OpenEmery stores the floatage value in
  [water state](../src/sim/src/water_air.cpp) with no corresponding buoyancy calculation.
  [IsPhysicsObjectFloating](../src/script/src/api/physics.cpp) tests a simulated body over
  a water cell. A falling body can be over water before contact. Record initial height,
  first contact, floating transitions and repeated floatage calls. [Campaign water rescues](campaign-water.md)
  describes assigned drift paths and the separate missing barrel rise.
- **Bridges** affect boats, people above water and land routes. [Script queries](../src/script/src/api/water_air.cpp)
  use a bridge bit or prototype name, proximity to a site for objects and proximity to
  the span plus truck position for vehicles. `IsPontonBridge`, `IsBridgeInstalled`,
  `IsBridgeInUse` and `PushActionCrossBridge` are stubs. Test a bridge being built,
  occupied and removed with both a vehicle above and a hull below. The mapped waterway
  fallback accepts deck samples without a hull-height clearance test.
- **Rain, spray and snowmelt** change [ground weather](../src/sim/src/simulation_weather.cpp).
  This path has no rising river surface or automatic navigation flood. Fuchsburg also has
  a separate pump-driven basement object and scripted yacht movement.

## Audio measurements

The [viewer](../apps/oe-viewer/audio.cpp) loads the following clips. No matching overrides
were found in FUBMP. The river was the loudest of the ten distinct ambient files referenced
by the map. One of the 13 sound areas uses that file. All six stage centres and their +0.7
radius points are inside the river sound area. All six −0.8 radius samples are outside.

| File under Data/Audio | Integrated LUFS | True peak dBTP |
|---|---:|---:|
| Ambient/atmo_river_fast_loop.wav | −11.4 | −1.6 |
| Ambient/Industrial01.wav | −17.6 | −4.5 |
| Ambient/Forest01.wav | −27.9 | −13.0 |
| Ambient/atmo_town_small_loop.wav | −30.3 | −15.1 |
| FX/equipment/Hose01.wav | −8.7 | +1.0 |
| FX/Vehicles/extinguish03.wav | −8.6 | +0.2 |
| FX/Vehicles/extinguish01.wav | −18.6 | −8.3 |

These are unmixed source levels. A positive true peak indicates possible inter-sample
overshoot. The [mixer](../src/audio/src/mixer.cpp), distance, bus gains and competing voices
determine output. Repeat for each file with FFmpeg's integrated summary.

```sh
ffmpeg -hide_banner -nostats -i "$OE_GAME_DIR/Data/Audio/Ambient/atmo_river_fast_loop.wav" \
  -af ebur128=peak=true:framelog=verbose -f null -
```

[AmbientField](../src/audio/src/ambience.cpp) positions an inside voice at the listener,
including its Z. Just outside, it places the voice at the nearest polygon point at mean
area height. This can cause an abrupt distance change at altitude. [Defaults](../src/audio/include/oe/audio/ambience.hpp)
give full area volume, a 300–6,000 attenuation range and 1,500 units to narrow the spread.
For a matched recording, cross the same boundary at two zooms with fixed master and bus gains,
wait out the fade, measure equal intervals and log the actual listener and voice positions.
Then repeat with hose, monitor, burning hit and pump in turn. Keep any correction specific
to the source of the discrepancy.

For map measurements use [the boat survey procedure](water-boats-audit.md#heights-measured-in-the-maps)
and [the rescue survey procedure](water-rescue-audit.md#measured-positions-in-fuchsburg).
In [e4m_survey.py](../tools/e4m_survey.py) retain each sound actor's polygon and file name.
Compare XY membership with the same stage samples, without navigation snapping.
