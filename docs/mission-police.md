# Police mission callbacks

## Following a suspect by helicopter (mission 5)

The station raid script checks the target name and searchlight in
`OnHeliHasReachedFollowTarget`. When the light is already on, this is how it
starts the escape and disables the area timer. Turning on the light later
is handled separately by the script's command hook.

OpenEmery delivers the callback once per follow order, at the first tick
within the existing 400-unit horizontal follow radius. The helicopter keeps
following after arrival. The original radius and repeat behaviour are
**unknown**. The script test `script: water and air bridge` checks the two
actors, timing, continued follow and absence of duplicate notifications.

## Police hand signals (missions 3 and 9)

The sting mission refuses a police halt for the dealers and their car, and
refuses redirection for the same car. The blackout mission changes looter
behaviour when the officer tries to stop them. The receiver can disobey while
still reacting to the officer.

With an active mission, OpenEmery queues `OnHalt` or `OnRedirectVehicle` for
each officer and receiver when a signal reaches them. The script runs outside
the movement loop so it can safely change the world. The answer applies from
the next tick until the receiver leaves range or the officer changes orders.
A false answer vetoes the signal. Gangsters still ignore a halt by default.
Vehicle-mounted closures are separate. The original timing is **unknown**.

## Arrest callbacks (missions 5, 9, 10, 16 and 20)

In the raid, the first arrest attempt on a customer can be replaced with
another arrest requesting a fight. `EActionArrestPerson` parameter 1 must
carry that boolean request or the script keeps replacing the arrest.
Parameter 0 identifies the suspect. The script reacts to taking a person
into custody in `EActionLinkPerson` after the arrest. Blackout and the
last mission respond to arrests of looters there too.

OpenEmery also offers the pre-action name `EActionArrest` used for the
factory owner and the rowdies, and `EActionFightPerson` for the blackout
looters' fist fights. The exact original action sequence is **unknown**.
The blackout's `EActionShowHide` checks the hide flag in parameter 0 so
the engineer's hint comes when the engineer reappears.

An officer taking hold inside a house transfers the building ID, interior
flag and visibility state to the prisoner. The same applies on crossing
a doorway together. Previously the ID alone could mark someone inside
while the targeting system still saw them outside. The house escort
scenarios verify the flag on both sides of the door.

## Safehouse cover (mission 6)

The map includes an open house whose bounds describe the low floor
rather than the walls. The informant stands on it. Without cover,
the two riflemen could wound him within the first few seconds, before
the player could send a patrol. The delayed-start regression waits
30 seconds before approaching the riflemen.

For ordinary ballistic shooting, OpenEmery checks whether a target's
feet are within 100 vertical units of an open house origin and inside
its footprint. An outside shooter cannot fire directly at that person
or move through the wall to chase them. An officer or attacker already
inside can still act. The 100-unit tolerance is an approximation. This
does not assign house IDs to nearby people or model windows or stray
rounds. The optional instant-hit rules retain their existing behaviour.

## Optional objectives (mission 3)

The retreat objective is added when a squad enters the meeting square.
At countdown expiry the script checks whether retreat is complete even
when nobody entered. Treating an absent objective as unfinished failed
this route and caused repeated requests for the retreat confirmation
while the square stayed clear.

The legacy `Mission::IsObjectiveAccomplished` therefore treats an absent
named objective as already satisfied during an active mission ([911 objective checks](legacy/compatibility-checks.md#objectives)).
`HasObjective` still reports absence and the mission display and counts
include only explicitly added tasks. Adding a task makes it pending.

## Returning through a two-lane map gate

The installed stadium, station and safe-house maps have adjacent entry
and exit points about 350–380 units apart. A car already at the entry
could fail route planning while trying to cross to the neighbouring exit
and strand everyone aboard. A ground vehicle within 500 horizontal units
of both endpoints of such a gate may leave immediately on ReturnToBase.
The endpoints themselves must also be within 500 units of each other.
This is an OpenEmery tolerance. Other approaches still use the planner.

## The exchange (mission 3)

The script assigns paths to both cars with `SetObjectPath` and waits for
`OnPathFinished` before revealing the people. The undercover officer
finishing the walk to the meeting starts the exchange. No separate path
orders are issued. During campaign cutscenes OpenEmery runs these path
assignments for actors without a player owner on their authored points,
including elevation. The exact movement and collision rules during the
original scene are **unknown**.

The Mission 3 helicopter joins two flight segments using the first two
point IDs on each path. The tutorial uses the same `PushActionFlyTo`
overload without endpoints. OpenEmery expands an inclusive point range
into flight orders at normal cruising height. Omitted endpoints use the
path ends. Invalid ranges leave the queue untouched. The bridge test
checks both explicit and omitted endpoints and queue order. Exact flight
height and turns through waypoints remain unverified.

## Installed campaign tests

With `OE_GAME_DIR` set, the server tests for missions 5 and 6 start the
installed scripts, call real patrol cars through a local client and
exercise arrests, loading, returning to base and the script's victory
condition. Both use player orders to disembark, arrest, load and
return to base. Mission 5 dispatches a police helicopter, switches on
its searchlight and follows a dealer. The script must stop its area
timer before the first arrest. It takes all five dealers into custody.
Mission 6 starts officers near both riflemen and arrests them before
the dispatched patrol enters the safehouse. A direct raid exposed the
informant to gunfire during the arrest. The scenario verifies he stays
uninjured through extraction and leaves by patrol car. The tests move
responders near work
sites and to the gate. They do not verify picking, road routing,
the full siege or all branches.

Mission 03 has a headless success route in `test_mission03_game_data.cpp`.
Keep the square clear, wait out the countdown, play the exchange to the end,
arrest both dealers, treat the wounded informant and leave in an ambulance.
The local client issues dispatch, arrest, loading, first aid, lifting,
boarding and return orders. The scenario skips journeys by placing the
responders. It does not cover picking or the retreat branch.

`tests/script/patrol_rescue.hpp` lets the disaster and police scenarios
free enclosed casualties together. It supplies a responder with shears
at each visible wreck. The timed use action must release each trapped
patient before the scenario can move on to transport.

## Factory owner (mission 10)

Mission 10 starts the factory owner in behaviour 5. The installed script
refuses the first arrest and switches him to guard behaviour 3. Client
orders trigger that refusal and then arrest and transport him. The
server scenario also cuts out trapped patients, fights the
fires and evacuates the casualties. The factory can reignite until the
number of outstanding casualties drops. The scenario skips vehicle journeys,
medical treatment and flight time and verifies the final mission result.

## Stage rescue (mission 16)

The placed stage girders carry the flotsam bit (4096) in the map.
The mission-specific shears command requires that flag and the script
replaces it with pullable (32) after cutting. Static objects use their
nonzero placement flags, falling back to prototype flags when zero.

The actor overload of `PushActionTurnTo` must preserve the target in
`EActionTurnTo` callback parameter 3. That tells the festival script which
girder to release. `OrderKind::TurnToActor` carries both the position
and the ID through the existing order command and becomes a normal turn
on submission. Turning to coordinates alone still has no actor target.

Once the [jump pad](sim.md#equipment-and-hoses) inflates, it sends standing civilians
assigned to the house by script to the landing point via a jump order.
This excludes people who walked in through a door, injured people and
people already being led or carried. The firefighter reports equipment use for the
festival. The pad reports inflation separately for the railway rescue.
Both forced setups start the firefighter beside the target so the command can calculate
a retreat direction. Starting exactly on the target leaves the firefighter in the way.

The installed Mission 16 server test reaches script success. It issues
`UseJumppad`, `M16UseShears`, `Pull` and `StopPull` through the client,
checks that the man on the pylon lands on the pad, retrieves it with `PickUp`, verifies both girder
flag transitions, pulls the sections away and arrests and transports the
four rowdies. Crews fetch equipment from the dispatched rescue vehicle
and officers load each prisoner into a patrol car through player orders.
The test shortens travel and skips treatment and stretcher loading. It drags
each girder by moving the firefighter directly and forces the fires out.
Persistent pad placement and retrieval after deployment remain unimplemented.
The test does not check visual effects or the ladder route.

## Collision recovery (mission 9)

The blackout map has separate inbound and outbound lanes about 6600 units
apart. Ground vehicles at the exit (within 50 units) can leave even when
the road planner cannot route to a point at the map edge. A returning
campaign truck takes its cargo with it. `OnMissionLeft` runs for the wreck
before deletion so the script can count all seven recoveries.
The server fixture can shorten return journeys to a specific exit.

Each of the seven accident vehicles has the transportable bit (16)
set on the map. Three also have an occupant. The `LoadUp` command needs
the transportable bit and rejects vehicles with a trapped person. A
vehicle remains transportable after the occupant is cut free.

For `TARGET_LOADUP`, flatbeds stop on the near side of the wreck. The
simulation uses 65% of the crane reach as a working distance and keeps
a truck already within this distance in place. Routing to the rear door
could drive the truck into the collision footprint and stall recovery.

When the flatbed already occupies the requested work position, the move
finishes in place. Planning a trip out to the road and back could leave
the truck stuck before the load order at the smoking wreck.

The installed Mission 9 test reaches script success. Client orders handle
arrests, flatbed loading and return trips. It arrests the hacker,
releases trapped drivers, tows all seven vehicles, evacuates the first
casualties, waits for the lift crash, evacuates again and takes all eight
looters into custody. The crowd timer credits their arrests. The scenario
then waits for the bank sequence and extinguishes the fires. It shortens
journeys, uses simulation actions and skips treatment. It does not cover
a delayed response, a looter escape or the window damage sequence.

The hacker is inside an unnamed building with a locked entrance. The
test supplies a firefighter with an axe, then issues `UseAxe` on the
house. Once the entrance unlocks, a dispatched officer enters, reveals
the room, arrests the hacker, walks back outside and loads the patrol car.
The test uses the location of the hacker to identify the building. A
matching location alone does not establish a house ID on the map actor.
The installed map has glass emitters but no game objects named `window`
or `windowbroken`, so the script logs both missing objects on startup.
