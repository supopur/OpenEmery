# Mission 02 — Tyre yard

Missions 01 and 02 inspect parameter 1 of the `EActionGetEquipment` post-action
callback to distinguish a hose from other equipment. OpenEmery passes the source
ID in slot 0 and the requested equipment in slot 1, retaining the item in slot 2
for compatibility. In Mission 02 the expected result after ordering a GTF,
unloading a firefighter and taking a hose is the hose help window and the end
of the `CheckTutorialState` interval timer.
