# Water fixes and verification

The [audit](water-audit.md) records the previous behaviour. The changes here use the
player's own map, prototypes, animations, command scripts and audio.

## Launching in Fuchsburg

Dispatch a DLRG carrier with its trailer or attach the boat trailer to the fire service
carrier. Select the truck. When its deployment command is available, a ring marks each
active trailer ramp on the river and a boat icon appears on the minimap. Right-click
inside a ring or on its minimap icon. Left-clicking the minimap still moves the camera.
Selecting another targeting command gives that command priority.

The ring is a horizontal disc at the stage centre, with the authored click radius.
The order uses a wet point in the corresponding 3D stage. The server checks the order
through the vehicle's command. An icon identifies a launch action across different
command names. A replacement command with a different icon won't advertise these areas.
A marker gives a destination, with no reservation of the ramp or guarantee that the
truck can reach it. Stages are sent with the command bar and disappear on selection
changes. See [launch and recovery](boat-launch.md) for what happens at the ramp.

## Height, movement and rescue

* [Boat navigation](boat-navigation.md) covers liquid triangles, bridge clearance,
  current, hull avoidance, placement and following moving targets. The map sets
  the river height. A global height correction would be wrong on the sloping streams.
* [Campaign water rescues](campaign-water.md) describes the bank crossing, submerged
  markers, hidden occupants, injury transition, dive callbacks and pickup. A drowning
  role change starts an injury once. The casualty still needs treatment after rescue.
* Some rivers store a centre line and two widths. The mesh follows the line and
  uses the sum of those widths on each side. This puts the falling carriage in
  Mission 14 in the river. The campaign test checks that it floats and the
  cutscene ends. The exact joins and end caps are unverified.
* Named liquid activation applies to all case-insensitive matches. Active triangles
  supply heights to movement, placement and physics. The viewer changes surface
  visibility from shared state, including on join. Scripts control the terrain
  permissions independently. Rain does not change the liquid level. The baked weather
  mask and reflection geometry are separate from visibility.
* Physics applies buoyancy to the dynamic body using Jolt's submerged volume at the
  sampled water plane. Floatage calls multiply. This uses one shape and a local
  horizontal plane. The original force, drag, draft and multipart response have
  not been measured. A floating query reports a buoyancy impulse on the last update.
* Pontoon sections share an installation site and a crossing checks occupancy.
  Cancelling a crossing releases it. Assembly visuals and teardown timing are open.

## Map ambience

The original level requests for a single loop with unit multipliers are the reference
for the offline mixer tests. Coverage uses the number of visible cells in the union of
the loop's polygons. At most ten hits silence the loop. Above that threshold, with
`x = hits × multiplier / (visible + 1)`, the level in hundredths of a decibel is
`min(-700, round(5000 × (ln(1 + (e − 1) × x) − 1)))`. The gain is `10^(level / 2000)`.
The ambience bus and master gain still apply.

| Hits in 100 cells | 10 | 11 | 25 | 50 | 75 | 90 | 100 |
|---|---:|---:|---:|---:|---:|---:|---:|
| Level in dB | silent | −41.42 | −32.28 | −19.22 | −8.88 | −7 | −7 |

The viewer tests cell centres against the camera frustum. A shallow view can include
distant sound polygons, so the viewer also supplies its ground focus (the camera
position in first person). Inside a polygon the shared loop uses full coverage
(`x = multiplier`, silent for a zero multiplier), independent of how many cells
are visible. This keeps small areas and the far side of a venue audible when
turning the camera. Outside, a smoothstep over 1500 world units blends back
to the visible-cell mix. Both contributions fade with horizontal distance
from 300 to 6000 units. These defaults are not measured legacy cutoffs.
Only horizontal distance counts: zooming out does not by itself mute a nearby area.
For a shared clip the nearest polygon contributes first, then each additional
polygon contributes only its increase in coverage gain, faded by its own distance.
Overlapping cells count once. With no focus supplied, audio-only coverage checks
still use the original table above.

The exact set of cells
marked by the original renderer and its transition to silence are unknown. The
FUBMP test loads the real map and sound library, finds ten distinct clips, and
controls the visible cell set to measure the Fluss gain. A separate constant-signal
test measures samples on the output bus. Neither test compares loudspeaker output
or identical live camera recordings. The source audio and global volume are unchanged.

## Fire suppression

An idle legacy hose or roof monitor with a loaded Extinguish script now offers the
target object to that script. This includes a monitor controlled by another vehicle,
even if it has no command button of its own. The script chooses the energy and action.
Automatic delivery keeps checking range, line of sight, targeting permission and the
burning child. Typed OE hoses use their own supply solver. A manual command can send a firefighter to a new firing position. For automatic
attacks already in range, the simulation starts delivery in place when only movement and
turning precede it. A sustained attack stays
visible to the pump's current-action queries during movement. The mod controls tank
debits and supply flags. The [supply audit](water-supply-audit.md) lists the separate
pump cadence, pressure and flow questions. Separate Fuchsburg checks connect a hand
line to a hydrant and enable an idle monitor. With original fire settings the resulting
jets carry 0.833 and 3.000 L/s respectively. These are OpenEmery rates from the mod's
energy values of 5 and 18. The tests do not measure original pump throughput.

A dedicated cannon cooling order keeps an unlit target and its chosen fire child.
Original fire mode uses the observed tenfold energy setting for cooling, leaving
flow unchanged. The resulting heat loss is an OpenEmery model. The script WaterOn
and WaterOff actions apply to police water cannons. A ladder operator can start
and stop using the basket monitor. Stream width accessors apply to TLF, FLB and LPF.
A negative width leaves the effect profile in control.

The two firehose waypoint getters and the separate PushActionAppear rise of
the Mission 8 barrel remain unresolved. The audit found no calls to the
waypoint getters in the target scripts. The original pump cadence, weapon retarget priority, aircraft
refill behaviour and trailer animation timing remain unverified.

## Legacy fire engine tanks

Beaverhead County V1.5, West Falls, Harbor City 5.0.5 and London v1.3 all check
`Vehicle::IsInstalled()` before counting hand lines on a GTF. The hose attachment
script uses equipment on a connector without queuing an Install action. Beaverhead
also checks for the last hose coming off a quint's pump with `!IsInstalled()`.
These scripts imply that a connected hose makes the GTF installed. Looking only at
outrigger deployment skipped the entire hose count, even while a jet was visible.

In Beaverhead's `SystemScript_WaterSupplyFreeplay.script`, a hidden helper carries
the gallons left into the next `DummyUpdateWaterLevel` call as its `childID`.
With a pump operator and no supply line, each active hand line costs 6 gallons
per update (a 2 s wait). The mod samples Extinguish and Cool. It calculates the
percentage before subtracting water, so it can lag the gallons by one update.
The button reports full down to 80%. Pressing it also requests the numeric reading
on the next update. The Beaverhead free play test starts with 1,000 gallons and
one line cooling a vehicle. It checks for 994 gallons (100%), then 988 (99%),
then presses the button below 80% and checks the new message and icon.

## Reproducing the checks

On an existing check build with the installed data, from the repository root run

```sh
export OE_GAME_DIR="$PWD/reference/game/911 - First Responders"
export OE_FUBMP_DIR="$PWD/reference/mods/FUBMP"
export OE_MODS_DIR="$PWD/reference/mods"
tools/heavy.sh cmake --build --preset check --target oe-viewer oe_tests_server oe_tests_sim \
  oe_tests_script oe_tests_audio oe_tests_net oe_tests_ui oe_tests_render oe_tests_codec oe_tests_editor
tools/heavy.sh ctest --preset check --output-on-failure \
  -R 'FUBMP|Fuchsburg water|water|boat|diver|drown|pontoon|launch rings|matching liquids|Mission 0[478]|Mission 1[234]|Mission 20|all base game maps read|map ambience|hud minimap'
```

The server test takes station 16 through the ambulance dispatch desk, requests the
command bar over a local connection, checks all three ramp targets and orders the
launch. The two carrier tests use the vehicles created by the mod's freeplay startup.
They check trailer children, alignment, launch and recovery. The DLRG test places
a responder ashore and uses EnterCar before ordering the boat to Dive04. The fire
service test hitches the trailer and checks the restored boat after detachment.
A route test covers both hulls in both directions between all three ramps.
A separate native incident test uses the two Fuchsburg drowning paths, controlling
civilian selection and event frequency to test the jump and injury in isolation.
The BFT test stages a hidden victim in the mod's wreck format at Dive04. These tests
run the unmodified mod scripts.

The viewer also accepts a timed input file. For a visual check at LandingPoint2
use the Linux Vulkan viewer with the Fuchsburg freeplay map. The input collapses
the objectives panel, selects the carrier, presses its alarm button, reselects
the loaded carrier and right-clicks the centre of the ramp. The shot should show
the ring and minimap icons. The order log should name TrailerDropShip and the
wet target near (−857, −1228). The timings allow the station to load on the
test machine. Slower machines may need longer.

~~~sh
cat >/tmp/oe-ramp.input <<'EOF'
1 move 0.5 0.5
5 left 0.453 0.658
9 select 16_93_01
10 command VCmdAlarm
20 select 16_93_01
21 move 0.5 0.5
22 shot /tmp/oe-ramp.png
23 right 0.5 0.5
36 quit
EOF
tools/heavy.sh build/check/apps/oe-viewer/oe-viewer --sim --sim-speed 8 \
  --graphics low --water high --size 1024x768 --offscreen --benchmark 40 \
  --input /tmp/oe-ramp.input --log-orders --camera '-578.2,-1209.2,-1009.7,0,65,2600' \
  "$OE_GAME_DIR" "$OE_FUBMP_DIR" mod:Maps/freeplay.e4m
~~~

For the minimap check at this resolution and camera, replace the two pointer
coordinates at 21 and 23 seconds with `0.87 0.109`. In place of the quit step
use `52 select 16_94_01`, `54 shot /tmp/oe-boat.png` and `56 quit` on separate
lines, and set the benchmark duration to 70. Both input routes sent the same
TrailerDropShip order. In the longer run the carrier parked with the trailer
towards the water and the deployed boat was selectable with ShipAnchor,
ShipUpWater and PickUp. The boat needs a crew before MoveTo becomes available.
