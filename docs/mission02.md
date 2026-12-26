# Mission 02 — Tyre yard

Missions 01 and 02 inspect parameter 1 of the `EActionGetEquipment` post-action
callback to distinguish a hose from other equipment. OpenEmery passes the source
ID in slot 0 and the requested equipment in slot 1, retaining the item in slot 2
for compatibility. In Mission 02 the expected result after ordering a GTF,
unloading a firefighter and taking a hose is the hose help window and the end
of the `CheckTutorialState` interval timer.

## Headless rescue check

With `OE_GAME_DIR` set, the server test `campaign: Mission 02 tyre yard`
reaches the mission script's success result with both objectives complete and
no civilian deaths. It checks the GTF selection prompts and four masked
firefighters acquiring and connecting hoses. They attack one fire each,
then reinforce the warehouse as lines become available. One firefighter
returns the hose, collects an axe, enters the warehouse and forces the office
door with a client click on the inner door. Three ambulance crews receive
Heal, Lift, EnterCar and GoHome orders. Doctors withdraw from the smoke after
stabilizing each patient. All responders and vehicles come from paid dispatches.
The test skips travel to the equipment lockers and places hose crews at
the working distance for this yard. After a lift it moves the stretcher team
out of the building to the ambulance rear doors, clearing the indoor state
as part of that move. It skips the optional explosion sequence. The [fire model](fire.md) explains how a directed
stream now works through the individual fire points on the building.
