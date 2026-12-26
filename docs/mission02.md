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
door with a client click on the inner door. That firefighter puts the axe
away and carries each casualty outside. The patient's room and indoor flag
now follow the carrier through doorways. A doctor stabilizes the casualty
outside. A stretcher team walks to the patient and boards the ambulance
through player orders. GoHome takes each patient off the map.

All responders and vehicles come from paid dispatches. The test shortens
vehicle journeys by placing the truck and ambulances at the incident and
returning the loaded ambulances to the exit. It skips the optional explosion
sequence. The [fire model](fire.md) explains how a directed stream works
through the individual fire points on the building.
