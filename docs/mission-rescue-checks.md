# Campaign rescue checks

With `OE_GAME_DIR` set, build `oe_tests_server` and run
`ctest --preset check -R 'campaign: Mission (02|07|13|14|15)'`.
Each test requires the installed mission script to report success.
[Mission 02](mission02.md) uses client orders through treatment and boarding.

The other four tests in `tests/script/test_mission_disasters_game_data.cpp`
exercise mission callbacks and objective logic. They place responders beside
targets and issue client orders for cutting occupied wrecks, lifting swimmers
and putting them down on shore. They apply water using simulated vehicles and
send dispatched ambulances to base. They skip most travel, treatment and
stretcher work by loading patients directly. Extra responders and suppression
equipment are spawned without charge. The tests do not establish that the
missions are playable within the available time, budget and command options.

Mission 15 runs the escape trigger. A spawned officer with a strip uses
the player command to install it on the getaway route and approaches the
building. All suspects must board the car. When the strip stops the car,
the mission script orders the occupants out. Dispatched patrols are placed
in free spaces near the stop. Officers dismount, chase the suspects on foot,
arrest them and walk them back to their vehicles through client orders.
Each patrol starts the escort as soon as it has its prisoner. Waiting for
every foot pursuit to end leaves the other officers exposed to gunfire.
The test moves each loaded patrol to the exit before GoHome. It does not
set any officer's indoor state or place them at the suspect's coordinates.

| Mission | Exercised | Still to check |
|---|---|---|
| 07 | Signal switches, recovering the submerged truck by crane, three wrecks, fires and transports | Train evacuation and later escalation |
| 13 | Two crane recoveries, eight wrecks, two swimmer rescues, client bridge installation at the map site, passable deck and all three collapse phases | Driving units across the new span from either bank |
| 14 | Jump pad rescue, recovery of the sliding carriage and locomotive, cutting open carriages, passenger placement, four swimmer rescues and the falling carriage cutscene | Delayed train movement and the waterfall |
| 15 | Water drops, escape by car, strip stop, foot pursuit, arrests and transport, two wrecks, fire and casualty objectives | Uninterrupted escape, fire spread without immediate drops |

Mission 15 collects window routes with `Game::GetActors(ACTOR_PATH)` and
`HasNamePrefix`. Path actors have the same indices as `PathList` entries
and a distinct ID range so that `Game::GetActor` can recover the same path.
Actor position uses the path's starting point, including backward paths.

Tow trucks use placement flag 16. Crane recovery uses 2048, including on
the sliding wagon in Mission 14, which has no other placement flags. Both
flags survive extraction of a trapped occupant.

Missions 13 and 14 list dive sites before the larger water areas around them.
The terrain grid preserves these sites under deep or shallow water. A completed
dive identifies the submerged object inside the site and gives its ID to the
mission callback. See [campaign water rescues](campaign-water.md) for the
selection and the locomotive's placement bounds.

The crane test starts at ground level on a driveable bank. It checks the
ground click against the water volume, verifies the command ran and waits
for the load to come off the hook on dry ground. The crane checks clearance
at the heading the load will have once the boom has turned. It checks again
before lowering in case somebody moved under the load during the swing.

At the centre of Mission 13's pontoon site, the riverbed is at −2032,
the water at −1667.27 and the span at −1587.43. A click on the visible
surface falls within the 300-unit bridge search radius. Projecting it to
the riverbed would put the command out of range.

For a crane load with physics configured by a script, lowering it to the
ground leaves the body at rest. In Mission 14 the script waits for this
before revealing both sections of the sliding carriage for cutting.

The hanging carriage in Mission 14 has its centre 1,215 units above the
riverbed, past the edge of the road grid. Classifying it as submerged
prevents the shears command. A vehicle above the active liquid surface
counts as clear of the water. In areas with no liquid mesh, the estimated
clearance threshold is 800 units above the terrain. Explicit water state
overrides both checks.
