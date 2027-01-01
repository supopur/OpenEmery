# Campaign water rescues

Missions 8 and 20 use the rescue boat's PickUp command for people drifting
on paths. The command checks free transport seats. EmptyBoat unloads the
transport list, so storing swimmers as generic carried props stranded them
on board. People holding on to flotsam can also be saved before they start
drowning. Picking them up clears the flotsam flag. Mission 8 also assigns
boat terrain to these people for their drift paths. OpenEmery restores
pedestrian terrain on rescue so the shore search can accept dry ground.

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

The Mission 14 server test checks the falling carriage's buoyancy during
the cutscene. The script starts its second camera transition only after
the carriage floats. The [river centreline](formats/e4m.md#liquids-0x20)
has to cover the impact point for that transition to run.

## Entering water and searching

`Person::CanDive` reads the current command list. In Fuchsburg the BFT also
needs the script's `FOX_Bin_Taucher` marker. The base command queues a move
and a dive. Fuchsburg instead queues a move and a second script call that
requests a 15-second dive after arrival. A diver can cross the bank in
either direction even when the native action has yet to be queued. Surface
travel combines the person's normal land mask with Boat and Diver terrain
in a single grid search. It requires a continuous route from the person's
actual cell. An explicit native Dive order also allows the approach, and
a rescuer already in water can follow a drifting casualty for Lift.

The route samples the active liquid under the swimmer and terrain ashore.
The configured current affects swimming speed. Deep and shallow water allow
surface travel. Searching requires a Diver polygon at the person's position.
On maps without virtual water terrain the simulation uses the grid mask.

The action plays `diverdown`, hides the diver for the requested interval,
reveals them and plays `diverup`. The two clips use the person animation
durations from game data. Each base clip runs for 2999 ms at speed 1,
adding almost six seconds to the five seconds underwater in the base
command or the fifteen requested by Fuchsburg. Cancellation restores
visibility and any prior explicit inside-water setting. The server supplies the descent and splash
sounds when available. Snapshots distinguish swimming, diving capability
and drowning so the viewer can play swimming and rescue clips, including
`swimperson`. The viewer attaches the mod's `waves01` effect to a visible
diver and `watersplashes01` to other swimmers until pickup, death, coma or
leaving the water.

At the start of ascent the simulation checks the site again and searches
it for a visible submerged vehicle or object. A linked occupant is optional.
It excludes rescue boats, loaded targets and objects with unbounded map
extents, such as the bubble effects above the Mission 14 locomotive. It
compares the site's ceiling against each placement's upper extent. The
Mission 14 locomotive's box ends at −130.44, below the site's −129.20
ceiling, while its collision hull reaches −116.50. The placed top follows
translations. After changes of pitch, roll, prototype or model, and for
objects spawned later, the simulation uses collision shapes when available.
An existing `fgrr_signal` suppresses a duplicate buoy. A crane lifting the
marker acts on its target. The target and marker IDs occupy callback
parameters 0 and 1, with −1 for missing IDs. Parameter 2
identifies the search site. Grid-only maps retain the local occupied-wreck
search because they lack a polygon. Overlapping sites and tied objects use
map and world order respectively. The original spatial ordering is unknown.

Fuchsburg runs its own named-occupant search at the beginning of its
scripted dive. `OF_HIDDEN` and an explicit `Hide` independently hide the
actor. Clearing the object flag leaves an explicit hide in place until the
queued reveal runs. This follows the order of the mod's delayed rescue.
The exact interaction of the two flags in the original remains unverified.

## Drowning and recovery

A script changing a person to the drowning role triggers the regular
drowning injury once. Repeating the role preserves the patient's life and
drain. A person already injured retains their injury. Map-authored role and
injury fields remain separate. `IsDrowning` also recognizes a current
scripted animation containing `drown`. The mission counter uses the role.
A successful rescue clears the water animation and restores positional
detection after release. Held and transported casualties remain dry.

The freeplay event projects 200 units along the final leg of the approach
and aims 600 units lower. The jump resolves the landing against the liquid,
using ground only when no liquid is available. If occupied it checks for
a free water position within 200 units. Dive-capable people enter without
receiving the drowning role. The measured Fuchsburg riverbed at the two
landings is roughly 525 and 191 units below the surface.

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
The diver can retry when a casualty drifts away, using the casualty's
height when the map provides no liquid. The Mission 12 scenario stages
divers by the casualties, issues Lift via the client and moves them to
the rig for UnloadPerson.

The FUBMP test in freeplay startup (`tests/script/test_freeplay_start_game_data.cpp`, removed)
loads the mod's map, terrain, collision, prototypes and scripts. It stages a
BFT on the bank by Dive04 and issues the mod's commands. It checks the
queued script, search location and elevation, both animations, time hidden,
the mod's search and delayed reveal of a named occupant, lift, rejection of
unloading in water and return ashore. It stages a wreck and occupant with
the mod's flags. It does not test the dispatcher's choice of incident or
the firefighter's outfit change. [Water action tests](../tests/sim/test_water_air.cpp)
also exercise an unreachable bank, interrupted submersion, marker cleanup
and repeated role assignment. Script tests (`tests/script/test_equipment_bridge.cpp`, removed)
check hiding and delayed reveal independently.
