# Open-house walking height

OpenEmery resolves foot height separately from [door positions and routes](open-houses.md).
The door pivot can differ from the landing, a click can carry terrain height,
and a straight route can cross both a flat floor and a ramp.

On each walking step, including the walk through a door, the simulation samples
the current house's floor triangles at the new horizontal position. The query is
taken into the house's own space, and a triangle whose plan box misses the point
is skipped. It uses the walk mesh's slope convention (upward and less than 45
degrees). Where floors overlap, the one nearest the previous foot height wins.
This is an approximation, not a confirmed rule of the original engine.

This works with loaded floor geometry even without a navigation mesh. Without
a matching triangle the route height stands. The last step out uses outdoor
ground. This does not change script placements, terrain queries or routing.

The simulation tests named `open house: walking height` cover a rotated entrance,
a raised landing, a ramp, exit, overlapping floors and a walker outside.
