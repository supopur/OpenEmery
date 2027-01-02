# Boat and ship navigation

See the [water audit](water-audit.md) for Fuchsburg ramp, current, depth and rescue measurements.

The base rescue boat (FMB, vehicle type 12) uses terrain class 5 (Boat).
The fireboat (FLB, type 10) uses class 6 (Ship). Both are confirmed on
the installed vehicle prototypes. The base terrain table permits only
the smaller boat in Shallow Water, even on a mapped channel. Both
classes can cross Deep Water and Diver sites. The simulation applies these classes
when a map vehicle or a newly dispatched unit is initialized. They skip
car parking, street lane offsets and off-road recovery.

## Routing, elevation and current

A move first checks straight-line access for the hull's terrain class. If
blocked, it uses the terrain grid, including flooded areas without authored
waterways. A click on a bank can snap to a water cell within 600 world
units, an estimate based on pickup range. Route shortening checks corners.
A street over water keeps the underlying water terrain. A vessel can use
that layer if its collision box fits below the deck, using the same top
height as vehicle collisions (150 units). A submerged slipway also permits
boat travel. In Fuchsburg the end of Turingstrasse is 98 units underwater
near LandingPoint2. A mapped channel must pass the same class and
clearance checks as open water.

The simulation shares the renderer's triangulation, including sloping
water, self-crossing outlines and [open rivers](formats/e4m.md#liquids-0x20).
A two-point river runs between two banks. A bend follows consecutive
centreline segments without a closing edge. At an XY position it interpolates the
highest active liquid triangle. Disabling a liquid removes it from height
queries and updates bridge clearance. This has no effect on separate
virtual terrain types. Placement and normal travel use the water height,
falling back to the supplied Z on grid-only maps. The sampled surface is
the movement origin. A prototype-specific draft has not been measured.

The map supplies a direction and two [speed factors](formats/e4m.md#possible-water-current-settings).
The speed cap changes linearly with the angle from the current direction.
It equals the maximum factor downstream, 1 across and the minimum factor
upstream. Fuchsburg gives 1, 1 and 0.4 respectively. No current is applied
without a usable direction. Assigned tracks keep their authored speed and
height. These factors describe directed movement. They provide no velocity
for a stationary object to drift with.

## Hull movement and encounters

The hull slows on the final leg and turns at waypoints at the simulation's
vehicle turn rate. For a rescue follow order the boat keeps the target ID
and updates the route when the target moves one grid cell from the planned
position. A deleted or boarded target ends the follow. When a pickup follows
the approach, the boat stops within the bow's reach of the casualty, capped
by the pickup action's range. A queued turn faces the casualty's position
at the start of that turn. This prevents a drifting person already beside
the hull from leading the boat back and forth over them.

Each step checks oriented boxes against other vessels, sampling the motion
of the bow as well as the centre. Existing overlaps can decrease. A
persistent blocker prompts a detour after five seconds. The boat backs
off, checks passing lanes on either side against the grid and the blocking
hull and rejoins its route. Both parties try starboard first. The five
seconds and manoeuvre are OpenEmery rules. A channel too narrow for a
detour can remain blocked. Free placement and the end of a water route
check the centre, corners and side midpoints against the vessel's navigation
grid. A shore order backs the destination up along the approach until the
hull fits. While underway or turning in place, the hull checks static
collision shapes from the waterline up, including low quays and bridge
piers, but not a deck high enough to pass underneath. A fixed obstruction
stops the boat; it does not plan a detour around unmapped scenery. When
a quay prevents the first turn away from a berth, the boat can back up
once if there is room behind it. If a fixed obstruction still blocks the
route, the action fails at the last clear position. A blocked `ReturnToBase`
leaves the boat on the map with its patients aboard and counts no rescues.
Intermediate water waypoints still use the centre for grid navigation, so
an unshaped bank can overhang the route on a tight bend. Script-assigned
tracks continue to follow their authored path.

Checks include the island and shallow channel tests in `test_navigation.cpp`,
a sloped river and a moving pickup. In `test_water_air.cpp` moored and
oncoming hulls must stay separate each tick, and a cruising boat's
displacement reflects the current in both directions. `Fuchsburg water` reads the
installed mod's freeplay map with `OE_GAME_DIR` and `OE_FUBMP_DIR` and checks
the current factors, the river at each launch point and both boat prototypes'
routes between all three trailer ramps. The Mission 12
dispatch test sends the fireboat to a rig fire and back through the water exit.

## Reaching a landing stage across a flood

In Mission 8 the initial road to the ramps is flooded. Dispatch the bridge
layer (FGRB) and use **Install** on the flooded gap. Clear the approach
before sending the TFMB across. The bridge layer aims 270 units inland
(an estimate) so its nose stays on dry ground. The road planner tests for
water along the lane and centres the route on narrow decks when the normal
lane would be underwater.
