# Mission 04 — Stadium

The two wrecks, `truck1` and `truck2`, link to `racer1` and `racer2`. OpenEmery
resolves named occupants of wrecks after placing the scene, so a person can
follow their vehicle in map order. The first valid wreck holds its driver and
the linked person is hidden and in the vehicle until freed. Shears release the
driver. Mission 13 can transfer a driver to another wreck by removing and
setting the link. Free play keeps placing occupants when the accident starts.

The headless `test_mission04_game_data.cpp` scenario reaches script success.
It dispatches an RW and ambulances through the local client, cuts both drivers
free, moves the tyre and treats and transports all exposed casualties. It uses
direct simulation actions for equipment and rescue work, places responders
beside their targets and boards the stretchers in open space. This leaves
driving, picking, the optional crane route and delayed hazards untested.
