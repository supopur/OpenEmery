# Boat and ship navigation

See the [water audit](water-audit.md) for Fuchsburg ramp, current, depth and rescue measurements.

The base rescue boat (FMB, vehicle type 12) uses terrain class 5 (Boat).
The fireboat (FLB, type 10) uses class 6 (Ship). Both are confirmed on
the installed vehicle prototypes. The base terrain table permits only
the smaller boat in Shallow Water, even on a mapped channel. Both
classes can cross Deep Water and Diver sites. The simulation applies these classes
when a map vehicle or a newly dispatched unit is initialized. They skip
car parking, street lane offsets and off-road recovery.

A move first checks straight-line access for the hull's terrain class.
If blocked, it uses the terrain grid, including flooded areas without
authored waterways. A click on a bank can snap to a water cell within
600 world units, an estimate based on pickup range. A bridge deck may
cut the grid in two. In that case the vessel can follow an authored
waterway if both ends are reachable from the water.

The vessel follows the route at its starting elevation. This assumes a
level water surface. Map path and entry lane orders supply their own
heights. Routing checks the centre of the hull and relies on mapped
waterways for bridge clearance. Hull separation, turning radius and
changing surface levels remain approximate.

The simulation test `water navigation: boats and ships move around an
island at launch height` checks both terrain classes on a synthetic map
without waterways and a second order aimed at the shore.

The fireboat keeps the water entry's elevation. When the shoreward
approach for a cannon order is on land, the boat searches for water
within cannon range of the target. On Mission 12 the installed dispatch
test shuts off the oil supply, orders the ship to extinguish a fire
on the rig and sends it back through the water exit.

## Reaching a landing stage across a flood

In Mission 8 the initial road to the ramps is flooded. Dispatch the bridge
layer (FGRB) and use **Install** on the flooded gap. Clear the approach
before sending the TFMB across. The bridge layer aims 270 units inland
(an estimate) so its nose stays on dry ground. The road planner tests for
water along the lane and centres the route on narrow decks when the normal
lane would be underwater.
