# Rescue boat launch and recovery

The base TFMB is a road vehicle. Its companion FMB is hidden in the
unit catalogue. The server finds the pair by vehicle type (13, the
catalogue's hidden vehicle of type 12), not by name. Buying the trailer attaches a separate player-owned
boat before the dispatch order starts. The boat becomes commandable
on launch and loses that flag when loaded again.

Select **ShipDropWater** on the transporter and click water near an
active trailer stage. The command passes a waiting point ID to both
Move and Unload. It is independent of the IDs of vehicles and scenery.
The driver heads inland by 0.7 stage radii and the boat launches the
same distance towards the water. Both endpoints snap to passable
terrain inside the stage. The stage height approximates the waterline.
The simulation checks the active stage and trailer distance again
at release. The extra 150 units of arrival tolerance are estimated.

Use **ShipAnchor** near the shore to unload survivors onto walkable
ground. Maps such as Mission 20 and base freeplay have trailer stages
(type 6) without separate berths (type 7). The boat can use the trailer
stage there. Return the empty boat to a trailer stage and use
**ShipUpWater** between the boat and the transporter to load it again.

The water and air tests cover the two stage endpoints, interrupted launch,
recovery, command availability and passenger placement. Run them with
`ctest --preset check -R 'water air:|script: boat trailer'`.
