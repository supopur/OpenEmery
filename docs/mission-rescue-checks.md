# Campaign rescue checks

With `OE_GAME_DIR` set, build `oe_tests_server` and run
`ctest --preset check -R 'campaign: Mission (02|07|13|14|15)'`.
Each test requires the installed mission script to report success.
[Mission 02](mission02.md) uses client orders through treatment and boarding.

The other four tests in `tests/script/test_mission_disasters_game_data.cpp`
exercise mission callbacks and objective logic. They place responders beside
targets, cut occupied wrecks with shears, apply water using simulated vehicles
and send dispatched ambulances to base. They skip most travel, treatment and
stretcher work by loading patients directly. Extra responders and suppression
equipment are spawned without charge. The tests do not establish that the
missions are playable within the available time, budget and command options.

| Mission | Exercised | Still to check |
|---|---|---|
| 07 | Three wrecks, mine fires and transports | Moving obstructions, train evacuation and later escalation |
| 13 | Eight wrecks, two swimmer rescues, bridge-layer installation and all three collapse phases | Crane recovery before cutting submerged cars, actual bridge placement and crossing |
| 14 | Seven wrecks, scripted passenger placement and four swimmer rescues | Some placements report no free position, plus delayed train movement and the waterfall |
| 15 | Two window paths, water drops, police arrests and transport, two wrecks, fire and casualty objectives | Fire spread without immediate drops, later escape routes |

Mission 15 collects window routes with `Game::GetActors(ACTOR_PATH)` and
`HasNamePrefix`. Path actors have the same indices as `PathList` entries
and a distinct ID range so that `Game::GetActor` can recover the same path.
Actor position uses the path's starting point, including backward paths.

Tow trucks use placement flag 16. Crane recovery uses 2048, including on
the sliding wagon in Mission 14, which has no other placement flags. Both
flags survive extraction of a trapped occupant.
