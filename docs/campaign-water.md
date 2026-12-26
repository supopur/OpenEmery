# Campaign water rescues

Missions 8 and 20 use the rescue boat's PickUp command for people drifting
on paths. The command checks free transport seats. EmptyBoat unloads the
transport list, so storing swimmers as generic carried props stranded them
on board. People holding on to flotsam can also be saved before they start
drowning. Picking them up clears the flotsam flag.

The base Lift command tests IsInjured before checking whether the caller is
a diver. A live drowning person therefore passes IsInjured while still able
to drift. After a successful lift or boat pickup OpenEmery counts that person
as an injured civilian requiring treatment and transport. The Drowning counter
used by missions 12 and 13 falls immediately. This timing is inferred.

Missions 8 and 20 compare parameter 2 of EActionDive with a virtual
object's actor ID before revealing the victim and ordering a lift. The
simulation resolves the containing Diver polygon at callback time, including
terrain set by scripts in mission 20. A surrounding Deep Water polygon
does not identify the search site. If several Diver polygons overlap, the
first in map order wins (original precedence unknown).

Mission 12 sets panicking workers fleeing and supplies their escape sequence
as a move, turn and jump to a marked spot in the water. As long as that jump
is queued the simulation leaves their route alone. A civilian landing in
water changes to the drowning role. Jump duration and height are estimates,
and the optional boolean's meaning is unknown.

The Mission 8 server test rescues the six people holding on to flotsam
by boat, uses ShipAnchor at the bank after each pickup, searches all
three dive areas, hoists the people on roofs,
and sends casualties to hospital until the script awards victory.
It skips journeys, stages responders directly, and uses direct unloading
from the helicopter and direct ambulance loading. It resolves the rescues
before later flooding and timed building collapses.

Dive queues Move followed by Dive. The preceding leg uses the diver
terrain grid when the destination is submergible. Squad terrain alone
snapped swimmers onto shore at the second Mission 8 search site. This
does not change the unit's normal movement class on land.

Missions 8 and 20 assign paths directly to drifting people. Mission 8
also gives debris boat terrain before assigning the current and repeats
the barrel's path when it starts smoking. Unowned swimmers and objects
with boat or ship terrain now drift along those paths. Repeating the
active path preserves progress and clearing it stops the drift. The
barrel's separate rise from underwater is still missing.

The flood scenario issues PickUp, Dive and the roof rescue orders
through a local player connection. Conscious evacuees use EvacuatePerson,
while injured people use LiftWithRope. The test seats an engineer aboard
the technical helicopter and forces the landing. It issues UnfastenPerson
for a patient on the stretcher and forces the handover of seated evacuees.
All three dive sites must reveal their own victims before the mission can finish.

A rope pickup normally rejects a person assigned to a building. Mission 15
can set the integer behind the second callback parameter in OnPreAction to
allow a roof pickup. This override lasts for that action only. A successful
lift clears the patient's building assignment.

The Lift command for a drowning casualty queues Move, TurnTo and Lift.
For the approach and any retry after the casualty drifts away, the
diver can swim across surface water at the casualty's height. This uses
boat terrain because both Deep Water and Shallow Water permit boats
while only specific dive areas permit searching under water. The
Mission 12 scenario stages divers by the casualties, issues Lift via
the client and moves them to the rig for UnloadPerson.
