# Campaign action targets

Mission 04 uses the recovery crane to move the tire trapping a casualty.
The first lift deploys the outriggers before attaching a load. Moving or
removing the load during deployment can invalidate the lift. The crane stays
installed through the drop. Taking in the outriggers frees it to drive.
The stadium check waits for this deployment using the dispatched crane and
the player's commands. Missions 07 and 13 also use crane recovery after dives.

A stowed recovery crane can seek a working position with
`FindReachablePosition`. It tries the side of the load facing the truck at
five increasing extensions, then searches around the load in 20-degree
steps. OpenEmery approximates the fixed section with the stowed arm and
hook positions when present, and uses the common 1500-unit reach estimate.
The pickup query rejects a load more than 350 units above the truck.
The simulation represents the hook's final height, 220 units above the
truck, without animating the intervening arm movements.

The vector and coordinate forms of `CanBeDropped` check a crane destination.
The object form checks space in front of a bulldozer. OpenEmery uses the
placement footprint for that probe. The exact boom limits, obstructions
above a load and intermediate hook clearances remain open.

Mission 17 uses the first parameter of the crane drop callbacks to update
debris recovery flags. Mission 19 uses the same slot after unloading a
vehicle to restore its smoke timer. Both commands can be queued before
the load is aboard. OpenEmery resolves the cargo when the action reaches
the front and keeps its ID through the callback after detachment.

The base Negotiate command permits an open house with the megaphone
flag as well as a person. Mission 18 represents the hijacked plane as
an open house and advances negotiations on EActionNegotiate completion
with the plane's ID. AskPerson still requires a person.

Mission 11 distinguishes stages of the plane's landing by the speed argument
to MoveToPoint. Slot 0 is a float in script units. The airport evacuation
command passes a null building to Evacuate. The script expects -1 in slot 0
and replaces the generic evacuation with its own sequence.

When shears free a trapped person, mission 14 reads the wreck ID from
slot 0 and the freed person's ID from slot 3. It hides the placeholder
patient before placing the passengers. Repeating the wreck ID in both
slots hid the train instead.

Mission 18 also identifies its plane from slot 0 of EActionScout. The
five-second scouting action now carries the building ID throughout, so
the mission can issue its hint when the scout arrives. The duration
remains an estimate.

A casualty enclosed in a wreck still needs transport. The hospital
transport query used by missions 4 and 18 counts them until evacuated.
A hidden wreck and its occupant wait together without life drain or
active casualty counts. This matters when mission 13 stages vehicles
for the bridge collapse.

The Mission 18 server test uses the installed map and mission script. It
places a profiler and two engineers beside the guards and fuel trucks,
issues negotiation and use orders through the local client, checks
the 15-second work interval and the cancellation of takeoff, then
negotiates with the plane and checks the hostage deadline reset.
It sends EnterHouse through the client to board the plane, arrests
the guards and leader, waits for the bomb sequence, loads casualties and
uses four water cannons on the aircraft until the script awards a win.
This checks mission progression. It skips dispatch and travel, stages
prisoners outside the fire, uses direct arrest commands and uses
AddTransport for patient loading and does not check every survivor's
condition. The mission can award a win while individual people still burn.

The Mission 11 server test opens the airport gates, pulls away the four
debris objects, cuts the pilot free and dispatches ambulances for all
visible patients. The script confirms victory after air drops extinguish
the remaining fires and the ambulances leave. The test shortens travel,
skips water refills, treatment and stretcher loading, and resolves the
emergency before the late aircraft crash sequence.

Mission 19 deactivates the tunnel trigger and polls the area for civilians,
responders and evacuees aboard vehicles. Deactivation suppresses trigger
events. Occupancy queries still return visible objects in the area.

Mission 12 names an oil shutoff console that exists only as a child of
the control building's floor. The console prototype has the usable flag
(bit 2). The map stores the activated child IDs on the open house. At
runtime the server and viewer give each enabled, named, usable child a
separate object ID after the existing object and entity IDs. Its position
and orientation compose the floor and child transforms. A runtime marker
on the floor tells the viewer which attached meshes to skip so the
console has a single pick target. This leaves the editor's saved placements
unchanged. Eligibility beyond named usable children is unknown.

The Mission 12 server test checks all four switches, the rig shutoff
timer, the cutscene, diver rescues, helicopter transport, and suppression
by fireboats. Mission 19 checks the tunnel occupants even with the
trigger deactivated. It uses the fan panel, moves walking civilians to
a safe area and extracts trapped casualties. Both tests shorten travel
and use direct loading for patient transport. They verify the mission's
success decision, without testing pathfinding to each casualty.

Missions 11, 12 and 19 send the engineers' Use command through a
local player connection. Mission 19 dispatches the technical van,
checks that M19EnterTunnel sends it toward the entrance, then uses
EmptyCar to deploy the engineer. The tests shorten travel to the
panels. The installed command handles restrictions, approach and
turning before the script receives the panel action.

Mission 19's EnterTunnel command chooses the closest trigger named
trigger_enter. Actor lists now expose each trigger as ACTOR_TRIGGER
even after deactivation, with a stable ID for Game::GetActor. The
position uses the mean of the polygon vertices, an estimate that
matches the rectangular entry areas. It may fall outside a concave
polygon. Multiple triggers with the same name retain distinct IDs.

Mission 11 assigns the trapped civilians to the terminal shop and the
wrecked aircraft. Both are open houses. Responders on foot inside them
can pull furniture to free the casualties. The person must still be in
reach, unoccupied and outside any vehicle. In particular the fourth
casualty is under an aircraft seat in the wreck, where approaching on
the outdoor grid leaves firefighters beyond the seat's reach.

The Mission 11 scenario now checks the blocked flag before and after each
Pull. It uses player orders for shears, pulling, releasing debris, raising
the ladder basket and entering the aircraft from it. Crews and equipment
are staged directly. Ground-floor door entry, ladder installation and
boarding the basket use simulation commands.
