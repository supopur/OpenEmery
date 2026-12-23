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
firefighters acquiring and connecting hoses, then sends them to the warehouse.
Three ambulance crews receive Heal, Lift, EnterCar and GoHome orders. The test
uses the client for those orders, shortens travel by placing units, and uses
extra simulated water cannons on the yard fires. It skips breaking into the
office and the optional explosion sequence. On a run with only four hoses
the yard fires spread and a firefighter went down.
