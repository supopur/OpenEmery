# Mission 04 — Stadium

The two wrecks, `truck1` and `truck2`, link to `racer1` and `racer2`. OpenEmery
resolves named occupants of wrecks after placing the scene, so a person can
follow their vehicle in map order. The first valid wreck holds its driver and
the linked person is hidden and in the vehicle until freed. Shears release the
driver. Mission 13 can transfer a driver to another wreck by removing and
setting the link. Free play keeps placing occupants when the accident starts.

The headless `test_mission04_game_data.cpp` scenario reaches script success.
The client orders dispatch an RW, a crane and four ambulances, collect
shears, cut the drivers free, lift and set down the tyre and treat and
evacuate the patients. The tyre carries the recoverable flag, so the
crane command is available. The scenario skips journeys by placing the
responders beside their targets and boards the stretchers in open space.
It leaves driving, picking and delayed hazards untested.
