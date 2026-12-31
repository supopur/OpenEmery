# Rescue boat launch and recovery

Select a loaded carrier. The server lists active trailer stages with a
water target while the launch command is available. The map shows the
launch areas. Right-click a marked area to order the carrier to that
ramp. For each marker the server tries the waterline 0.7 radii out,
then samples nearby points inside the same click area if that spot is dry.
The same command goes through the mod's target checks and actions as a
launch from the command bar.

## Finding a ramp

Trailer ramps are waiting points of type 6 and berths are type 7.
`FindLandingStage` picks the closest active centre within the point's
click radius. `IsInLandingStage` measures from the vehicle using the
vehicle radius. Both tests include the boundary and height difference.
They return the centre plus the authored XYZ direction times the vehicle
radius and requested factor. `FindLandingStageFMB` compares the returned
positions for both kinds, preferring the ramp on a tie.
`Game::ExistsFreeLandingStage` checks for an enabled stage of the requested
kind. A vehicle in the area doesn't disable the stage by itself.

`TARGET_UNLOAD_TFMB` keeps the map ID through route planning, separately
from object IDs. The carrier heads to passable ground 0.7 radii inland,
skips roadside parking and turns its rear towards the water. This turn
uses OpenEmery's vehicle turn controller. The precise reversing manoeuvre
of the original game remains unverified.

## Fuchsburg

Dispatch the DLRG truck (Pelikan 6/93) with its boat selected or couple the fire
service truck to the loaded trailer. In free play the mod's `SpawnAll`
loads the DLRG truck from RD0125 and the fire service truck and trailer
from FF0111 and FF0115. The trailer prototype has no commands of its
own. The station queues `VCmdInit`, which reads the
mod's string table and gives the trailer `IsTrailer`. The mod controls
which trailer and boat children are visible. `TrailerDropShip` orders
the approach. `DummyShip` tests the transformed trailer child for water
and creates a boat using the separate boat child. Its free-position
search looks on the water surface. The mod sets the owner, speed and
seats and restores control after launch. Board a crew before moving
the boat.

After launch the trailer stays attached. Fuchsburg leaves `TrailerDropShip`
assigned and can still use it to move an empty trailer. OpenEmery hides the
deployment button and ramp markers and rejects player deployment orders
while the active `<name>_trailer` has its matching `<name>_boot` switched
off. Recovery restores them when the mod enables the boat again. This
player-facing rule leaves the mod's command list intact. Keep the trailer
at the ramp for recovery.

An individual seat click or `PushActionLeaveCar` on a vessel requires
`Dive`. Fuchsburg also gives that command to the DLRG boat outfit.
When the mod declares `FOX_Bin_Taucher`, OpenEmery checks that the
person has this qualification too, as in Fuchsburg's `Dive.CheckPossible`.
The BFT diver can enter the water at a free spot beside the hull.
The DLRG pilot and anyone carrying a patient stay aboard until the boat
puts them ashore at a landing stage.

Use **ShipAnchor** near the shore to unload survivors. EmptyBoat requires
a rescue boat within a berth or ramp. Each occupant needs a free dry spot
within 200 units of the point 0.8 radii inland. When space runs out, people
already ashore stay there and the rest remain aboard. OpenEmery cancels
the rest of the boat's action list in this case. This protects the crew
from a later scripted removal of the hull and lets the player retry once
the bank is clear. The original game's cancellation behaviour is unknown.

For recovery use **ShipUpWater** between the boat and its carrier while
the empty trailer is still in the water. The mod moves the boat, unloads
it, removes the hull and shows the matching boat child again. See the
[script and prototype survey](water-boats-audit.md) for the two pairs.

## Base game

The server pairs a purchased TFMB (type 13) with the catalogue's hidden
FMB (type 12). It attaches this separate player-owned boat before
dispatch. **ShipDropWater** passes a waiting point ID to Move and Unload.
Release rechecks the active ramp, trailer position and facing and searches
within 120 units of the point 0.7 radii out on the water. Failure leaves
the boat attached. Launch makes it commandable and loading removes that
flag. The full stock trailer transfer animation remains unimplemented.
On maps with no separate berths, such as Mission 20 and base freeplay,
use trailer ramps to put people ashore.

The sim and script tests cover ramp selection, blocked launch, passenger
placement and recovery. Two FUBMP tests use the installed mod and its
commands on the freeplay river. One dispatches the DLRG carrier, creates
a DLRG responder on shore, boards them with `EnterCar` and navigates to
Dive04. The other couples the fire service truck to a detached trailer
and verifies that the load returns to it after launch and recovery.
The server test follows the command bar through deployment and recovery
and sends individual seat requests for the DLRG pilot and a BFT diver.
See [building](building.md) for test data setup.
