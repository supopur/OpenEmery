# Implementation notes on uncertain behaviour

Companion to the [behaviour register](assumptions.md). These are leads from source comments, grouped by file. A comment describes the author’s reasoning at the time. It can lag behind the implementation or a later observation. In particular, play observation confirmed the brake-light alias and several equipment defaults in [behaviour.md](legacy/behaviour.md).

This snapshot covers comments marked likely, assumed, approximate, inferred, uncertain, unconfirmed, unverified, estimated, not measured or not known, plus selected unknowns and placeholders. It excludes generated code, third-party code and engineering notes unrelated to game behaviour. Links point to the source files. Search by function name or wording within each file.

The [911 patient checks](legacy/behaviour.md#patient-state) supersede the
percentage and state guesses in persons.hpp, arrest.cpp and person_state.cpp.

The [911 civilian query](legacy/compatibility-checks.md#civilian-and-squad-queries) resolves the final argument in mission.cpp.

The [911 timer checks](legacy/compatibility-checks.md#named-timers) resolve
the clock flag and timeout adjustment questions in mission.cpp.

See [911 speed and targeting checks](legacy/behaviour.md#movement-and-shooting-distances)
for the scope of the conversion guesses in bridge.hpp and violence.cpp.

[911 dispatch checks](legacy/scripts.md#command-checks-in-911) cover the direct
call in execute_command.cpp and distinguish the position flag in units.cpp.

## src/sim

### include/oe/sim/commands.hpp

- [source](../src/sim/include/oe/sim/commands.hpp) Queues a police or carrying order (legacy PushActionHalt, Redirect, RedirectCar, Negotiate, AskPerson, SendPeople, Evacuate, EvacuatePerson, Tag, PickUp, Drop). Which fields count: Halt: value (radius), halt_type (0 persons, 1 vehicles, 2 both); SendPeople: point, value (radius); Negotiate, AskPerson, EvacuatePerson, PickUp: target; Evacuate: target (the house, or none for everyone around); Tag: text; RedirectCar: flag_a, flag_b (kept; meaning unknown).
- [source](../src/sim/include/oe/sim/commands.hpp) GameObject::AttachSound (`attach`): the sound follows the object. UnattachSound: a sound attached to this object stops (likely; every script also stops it).

### include/oe/sim/fire.hpp

- [source](../src/sim/include/oe/sim/fire.hpp) Per-category parameters (research table, real-world before time scaling). Gaps filled with clearly marked logic placeholders (Person, Explosion, Gas/Fryer critical flux).
- [source](../src/sim/include/oe/sim/fire.hpp) Petrol (20 m^2 thin spill placeholder: 8 MW, 320 MJ)
- [source](../src/sim/include/oe/sim/fire.hpp) Gas leak flame (critical flux / ignition energy: logic placeholder)
- [source](../src/sim/include/oe/sim/fire.hpp) Fryer (critical flux / ignition energy: logic placeholder)
- [source](../src/sim/include/oe/sim/fire.hpp) Explosion (logic placeholder)
- [source](../src/sim/include/oe/sim/fire.hpp) Person (logic placeholder)

### include/oe/sim/fleet.hpp

- [source](../src/sim/include/oe/sim/fleet.hpp) `std::int32_t sell_price = 0;` — "Sale Price": the cost price times SellFactor (likely)

### include/oe/sim/freeplay.hpp

- [source](../src/sim/include/oe/sim/freeplay.hpp) The tasks kept: past this the oldest that is over is dropped (unknown whether the original keeps them all).

### include/oe/sim/gangsters.hpp

- [source](../src/sim/include/oe/sim/gangsters.hpp) How gangsters, crowds and active shooters behave (SimSetup::gangsters). Distances are world units, times seconds; the values were chosen reading a unit as 1 cm ([open question](assumptions.md#movement-vehicles-and-physics)). The original's numbers are not known: every value is a choice (docs/legacy/behaviour.md "Gangsters").
- [source](../src/sim/include/oe/sim/gangsters.hpp) A script (SetBehaviour) or the engine (rioters, free play) gave it its behaviour. Only those act by themselves: a gangster nobody set is behaviour 0, ATTACKALL, and the base missions place gangsters that wait for their script (likely; the original's default is not known).

### include/oe/sim/interface_state.hpp

- [source](../src/sim/include/oe/sim/interface_state.hpp) false: its CheckPossible failed. The button keeps its place and shows its disabled picture, and a press still offers it the units (likely: BFERF's greyed patrol buttons work).
- [source](../src/sim/include/oe/sim/interface_state.hpp) `bool left_click = false;` — SetActivationByLeftClick: once picked, a left click runs it (likely)

### include/oe/sim/ladder.hpp

- [source](../src/sim/include/oe/sim/ladder.hpp) Turntable ladders (DLK), their rescue basket and cannon, and the other things a vehicle sets up or moves with a timed action: outriggers (install), a bucket, a water cannon (docs/sim.md, "Ladder and basket"). All numbers are placeholders (likely): the original's are unknown. State is per vehicle in World::ladder and changes only through cmd::PushLadder actions. The turning speed, the boarding point without ladder parts and letting the person out when a Deinstall is queued behind BasketDown are ours.

### include/oe/sim/lights.hpp

- [source](../src/sim/include/oe/sim/lights.hpp) How a responding vehicle (blue lights on, Mover::response) drives. All values likely: the behaviour is only known from a description of play (docs/legacy/behaviour.md "Responding").
- [source](../src/sim/include/oe/sim/lights.hpp) Rules the driving applies without a script (docs/sim.md, "Lights"). All values likely.

### include/oe/sim/persons.hpp

- [source](../src/sim/include/oe/sim/persons.hpp) `bool flee_panic = false;` — second argument of SetFleeing (meaning unknown; stored)

### include/oe/sim/physics.hpp

- [source](../src/sim/include/oe/sim/physics.hpp) Units: the physics takes a world unit as 1 cm, Jolt works in metres; the conversion is inside. Everything here is likely where the original's behaviour is unknown (docs/legacy/scripts.md).

### include/oe/sim/road_graph.hpp

- [source](../src/sim/include/oe/sim/road_graph.hpp) `street_half_width` — Half the width of a street (kerb to centre line), from the value the map stores per segment. The stored value is most likely the distance from the centre line to the middle of each lane, so the road is twice as wide (docs/formats/e4m.md, "Streets"). This is the one place that reads it.

### include/oe/sim/simulation.hpp

- [source](../src/sim/include/oe/sim/simulation.hpp) How equipment and hoses behave where the original's behaviour is not known yet: one field per open question about the original (docs/legacy/behaviour.md, "Equipment and hoses"). Each default is a placeholder; an answer changes one line here.
- [source](../src/sim/include/oe/sim/simulation.hpp) How far (world units, straight line on the ground) a person can take a connected hose from its hydrant or connector. Still a placeholder: it is not known.
- [source](../src/sim/include/oe/sim/simulation.hpp) A person holding equipment may get into a vehicle and keeps it (true, a project decision), or cannot get in at all (false). A connected hose comes off. Which equipment the original lets in (a doctor's medibag? a firefighter's hose?) is unknown.
- [source](../src/sim/include/oe/sim/simulation.hpp) How people behave where the original is not known or can be done better (docs/sim.md, "Behaviour and fleeing").
- [source](../src/sim/include/oe/sim/simulation.hpp) How far a person flees when nothing says (world units; likely).
- [source](../src/sim/include/oe/sim/simulation.hpp) `std::uint8_t mode = 0;` — 0 forward, 1 backward, 2 loop, 3 ping-pong (likely, docs/formats/e4m.md)
- [source](../src/sim/include/oe/sim/simulation.hpp) `virtual_object_position` — The middle of its polygon's area (likely the original's position of it).

### include/oe/sim/world.hpp

- [source](../src/sim/include/oe/sim/world.hpp) How far a crane reaches from the middle of its vehicle (OrderKind::LiftWithCrane, DropWithCrane); flatbeds and trailers load from as far (OrderKind::LoadUp). likely: the original's value is unknown.

### src/behaviour.cpp

- [source](../src/sim/src/behaviour.cpp) `Simulation::flee_danger` — What a person runs from when a script just says "flee": the nearest person that makes civilians flee or is a gangster, else the nearest squad member, else a spot behind (likely: the original's choice is not known).
- [source](../src/sim/src/behaviour.cpp) An unarmed gangster on the run looks for people to vanish among (likely: the editor manual's "flees and hides among civilians" for BEHAVIOUR_GANGSTER_CIVILUNARMED).
- [source](../src/sim/src/behaviour.cpp) Shots: civilians near whoever fired run from the shooter (likely; the police's shots too, since a bystander cannot tell).

### src/crowds.cpp

- [source](../src/sim/src/crowds.cpp) Metres of the free play mode files in world units (likely: the script scale of SetShootRange; the original's is not known).

### src/fire.cpp

- [source](../src/sim/src/fire.cpp) Person and vehicle bodies have separate health/energy systems. Their one-second placeholder materials do not describe the fuel of a fire child.
- [source](../src/sim/src/fire.cpp) Approximation for script energy units: a full hand line arrests growth at the point it hits. Partial flow still allows some growth. Otherwise a material gaining 25 units/s defeats even a 25-unit cannon.

### src/freeplay.cpp

- [source](../src/sim/src/freeplay.cpp) World units per metre of the clean-up radii (likely metres; the script scale).
- [source](../src/sim/src/freeplay.cpp) Durations are likely seconds.
- [source](../src/sim/src/freeplay.cpp) `Simulation::update_cleanup` — Removes what nobody will: burnt-out vehicles and bodies of nobody's, a random wait after they appear and only while no player unit is near (&lt;cleanup&gt;, likely).
- [source](../src/sim/src/freeplay.cpp) The text is ours: the original's end screen is not known.
- [source](../src/sim/src/freeplay.cpp) The event's closing clip, if its parameters name one (every one of the base game is empty; likely played on success only).

### src/ladder.cpp

- [source](../src/sim/src/ladder.cpp) `if (!ls.installed) {` — nothing to take in (likely: not an error, a crane's chain may ask)

### src/mission.cpp

- [source](../src/sim/src/mission.cpp) `fill_params` — A mission action's parameters (ActionCallback::Parameters; likely: [0] and [3] the object the action is on, [1] the person put somewhere, [2] the equipment).
- [source](../src/sim/src/mission.cpp) The original only writes a line into the ticker and plays a sound (play observation, 2026-12-17); which file is likely: the engine names failed.wav and points.wav (docs/legacy/behaviour.md).
- [source](../src/sim/src/mission.cpp) Counters of what is there now are counted anew each tick, as the original does (likely): the scripts add the people still waiting for rescue to "Injured Persons" before every check, so what IncCounter added to them does not stay. Running totals ("... deaths", "... injuries") and the scripts' own counters keep theirs.

### src/orders.cpp

- [source](../src/sim/src/orders.cpp) Police and carrying orders (Action::Type::Order, docs/sim.md "Police orders"). The original's numbers are unknown: every distance and time here is likely, picked to look right.
- [source](../src/sim/src/orders.cpp) `constexpr float kPullGap = 60;` — a dragged object trails this far behind the person's edge (likely)
- [source](../src/sim/src/orders.cpp) `constexpr float kFlatbedLift = 60;` — a vehicle on a flatbed or trailer sits this high above it (likely)
- [source](../src/sim/src/orders.cpp) `constexpr float kCraneLift = 300;` — a load on a crane hook hangs this high (likely)
- [source](../src/sim/src/orders.cpp) `Simulation::attach_load` — Puts `load` on `carrier` (one load at a time, likely): it rides above it and cannot act.
- [source](../src/sim/src/orders.cpp) likely: a vehicle that was put on a flatbed was made unusable by the script; it is usable again when it rolls off.
- [source](../src/sim/src/orders.cpp) `if (t && t->arrested) {` — likely: only prisoners are taken to the base

### src/parking.cpp

- [source](../src/sim/src/parking.cpp) Ground vehicles turn no faster than this while gliding (radians per second): a marked rotation half a turn away takes a second, not a snap. Ours: the original's rate is unknown.

### src/persons.cpp

- [Hidden casualties](../src/sim/include/oe/sim/person_presence.hpp) wait without losing life or raising chaos, including occupants of hidden wrecks. Inferred from staged incidents in BFERF and [Elisa City](legacy/freeplay.md#elisa-city-em4resource-edit).

### src/physics.cpp

- [source](../src/sim/src/physics.cpp) `box_of` — The body's box from the object's bounding radii, and its mass. likely: the origin is at the bottom, and the footprint is square; persons are 40 x 40 x 180 and weigh 80 kg, vehicles 1500 kg, everything else 400 kg per cubic metre (the editor manual lists real geometry per prototype; later).
- [source](../src/sim/src/physics.cpp) Force units: a world unit is a centimetre, so a force of 100 units is 1 N (likely).
- [source](../src/sim/src/physics.cpp) Away from the centre, and a lift so that things fly (likely).

### src/simulation_actions.cpp

- [source](../src/sim/src/simulation_actions.cpp) `constexpr float kDogSearchRange = 4000;` — a searching dog finds casualties this near (likely)
- [source](../src/sim/src/simulation_actions.cpp) Runs to the nearest casualty that is still on the ground (likely: the original's dogs find the trapped by smell; here the injured within kDogSearchRange).

### src/simulation_obstacles.cpp

- [source](../src/sim/src/simulation_obstacles.cpp) Ignore bounds without collision shapes for plants (their bounds are the crown), road and rail pieces, signs and poles, parts of other things, effects and helpers (likely; the prototypes' "router collision" flag is not read yet, docs/sim.md "People: the nav grid").

### src/simulation_players.cpp

- [source](../src/sim/src/simulation_players.cpp) `squad_vehicle_type` — Squad vehicle types of the legacy VehicleType (likely): no traffic (taxi, bus, driver car), no getaway car, no TV helicopter.

### src/simulation_setup.cpp

- [source](../src/sim/src/simulation_setup.cpp) Placeholders until the vehicle specs are read (docs/sim.md, "Units and speeds").

### src/simulation_units.cpp

- [source](../src/sim/src/simulation_units.cpp) `Simulation::uses_rear_door` — A stretcher goes in and out at the back (likely: BFERF's entercar sends its stretcher teams to the ambulance's rear point POS_G2, and its emptycar puts them there before they get out).

### src/simulation_update.cpp

- [source](../src/sim/src/simulation_update.cpp) likely: the work light of any vehicle; a flying unit's is its searchlight.
- [source](../src/sim/src/simulation_update.cpp) A paramedic team still carries its patient on the stretcher inside: BFERF's VCmdHospital asks a passenger IsCarryingPerson and reads its "...injured.e4p" (likely, docs/legacy/animations.md "Paramedic team"). LeaveVehicle keeps the pair together.

### src/simulation_visual_orders.cpp

- [source](../src/sim/src/simulation_visual_orders.cpp) The game's searchlight commands switch a helicopter's special lights and ask IsSearchlightOn (likely one and the same).

### src/water_air.cpp

- [source](../src/sim/src/water_air.cpp) `constexpr float kHoistSeconds = 3;` — likely
- [source](../src/sim/src/water_air.cpp) `constexpr float kEngineerSeconds = 3;` — likely
- [source](../src/sim/src/water_air.cpp) `constexpr float kFollowDistance = 400;` — likely: a following helicopter keeps within this
- [source](../src/sim/src/water_air.cpp) likely: lands facing as the clicked object does, else as the helicopter does now.
- [source](../src/sim/src/water_air.cpp) `Simulation::valid_engineer_drop` — requires an engineer aboard and, when there is a grid, ground passable for a civilian.
- [source](../src/sim/src/water_air.cpp) A completed dive identifies the closest occupied wreck for the crane. Approximate the search by a small circle around the diver.

## src/server

### include/oe/server/map_source.hpp

- [source](../src/server/include/oe/server/map_source.hpp) The world rectangle (x0, y0, x1, y1) the game is played in, which the minimap picture shows: the bounding box of the map's outer boundary polygon (likely, docs/formats/ui-xml.md "Minimap"); without one, the whole terrain.

### src/server.cpp

- [source](../src/server/src/server.cpp) A button that acts on the unit itself keeps it selected (likely): the mods' dispatch desks mark one vehicle after another and then send them.
- [source](../src/server/src/server.cpp) `for (const std::string& person : crew) {` — seated inside (unnamed: likely)

### src/session.cpp

- [source](../src/server/src/session.cpp) `start_collapse` — The simplified physics scene lacks the church surfaces deflecting the falling pieces. Approximate their initial outward motion, then let Jolt and the mission handle contacts, forces and ignition. Only the matching stock scene needs this.

## src/script

### include/oe/script/legacy_command_dispatch.hpp

- [source](../src/script/include/oe/script/legacy_command_dispatch.hpp) `press_command` — The player pressed the command's button, for one selected unit: the original first offers the unit itself as the target (likely, from what the scripts declare: docs/legacy/scripts.md "Pressing a button"). run_command(unit, unit) at the unit's position: when the target types and CheckTarget take the unit, the command runs at once (BFERF's VCmdAlarm and VCmdStartInit, KH's GetFirehose, the base game's BasketUp, UnloadPerson, RemoveFirehose). Otherwise a self-executing command (RESTRICT_SELFEXECUTE) does nothing, and any other `waits`: it stays picked for a click on a target (MoveTo, Heal, Extinguish refuse their own unit).

### include/oe/script/legacy_commands.hpp

- [source](../src/script/include/oe/script/legacy_commands.hpp) What a command says about itself. Values are the legacy API's, as Em4.exe defines them (api/legacy/em4-enum-values.json): masks of ACTOR_*, RESTRICT_*, RESTRICT2_*, CPE_*, EQUIP_* and OF_* bits; CGROUP_* and CFN_* numbers. A setting that no call set is empty: the original's defaults are mostly unknown. Scripts also change settings inside CheckPossible, CheckTarget and PushActions (priority, icon, cursor), so read them right after each call into the command.


### src/api/audio.cpp

- [source](../src/script/src/api/audio.cpp) `play` — The handle of the new sound, or 0: no simulation, no file, or not a sound (likely what the original answers: IsPlaying is false for it).
- [source](../src/script/src/api/audio.cpp) `Audio::UpdatePos` — The third argument's meaning is unknown (the sirens pass true); it changes nothing here.
- [source](../src/script/src/api/audio.cpp) `Audio::SetVolume` — likely: 0 silent to 1 full.
- [source](../src/script/src/api/audio.cpp) `Audio::PlaySoundtrack` — The second argument is likely the intensity to start at (every call passes 0).
- [source](../src/script/src/api/audio.cpp) `Game::StopAmbientSound` — likely: the area falls silent.

### src/api/bridge.hpp

- [source](../src/script/src/api/bridge.hpp) Speeds scripts pass and read are metres per second (likely: the base game lands its plane at 80, people walk at 1.7-2.0, cars drive 6-9, BFERF and KH set 6-13); the simulation works in world units per second. docs/sim.md "Script speeds".

### src/api/camera.cpp

- [source](../src/script/src/api/camera.cpp) What the getters answer without a limit is unknown: the whole range.
- [source](../src/script/src/api/camera.cpp) `Camera::StartTransition` — Moves to look at a point from a height (Montana's "go to the callout": the point, the camera's height, yaw, pitch, roll, seconds). Likely, from that one use.
- [source](../src/script/src/api/camera.cpp) `Camera::LookAtPoint` — The second argument's meaning is unknown; the last is likely the time it takes.
- [source](../src/script/src/api/camera.cpp) `Camera::LookAtTarget` — The arguments after the target are unknown (the base game passes true, 50, 10).
- [source](../src/script/src/api/camera.cpp) `Camera::FollowTarget` — The third argument's meaning is unknown (the base game passes true with a zero offset).
- [source](../src/script/src/api/camera.cpp) `Camera::Rotate` — Rotate(-10000, 0, 0, -10) turns until something else moves the camera: likely the first argument is the angle in degrees and the last the speed in degrees per second. Pitch and roll are not applied.
- [source](../src/script/src/api/camera.cpp) `GameObject::IsInSight` — On the player's screen: likely. Judged from the camera the player last reported, with a generous cone, since the window's shape is not known here.

### src/api/equipment.cpp

- [source](../src/script/src/api/equipment.cpp) `GameObject::PushActionUseEquipment` — The float is the time it takes, in seconds (likely: UseRoadBlock's comment says so).

### src/api/execute_command.cpp

- [source](../src/script/src/api/execute_command.cpp) likely: Game::ExecuteCommand skips CheckPossible and CheckTarget and runs PushActions.
- [source](../src/script/src/api/execute_command.cpp) likely: a command queued at a position calls PushActionsWithPosition. It has no target actor, so CheckTarget is not asked. Montana's station start depends on it: its vehicles queue VcmdPoliceStart at their own position, and running PushActions instead spawned the whole station again each time.

### src/api/fire.cpp

- [source](../src/script/src/api/fire.cpp) An object without fire children burns as a whole: its own fire counts as one. The game's Extinguish refuses targets with none, yet burning cars and trees can be put out in the original (likely; docs/fire.md "Script API").

### src/api/freeplay.cpp

- [source](../src/script/src/api/freeplay.cpp) What the getters answer while no script has set a limit (unknown in the original): no lower and no upper bound, so a script that only widens the range leaves it alone.
- [source](../src/script/src/api/freeplay.cpp) `sim_group` — Scripts count unit groups from 0: KH puts its overview desk in group 5, which its own start text calls group 6 (likely the keys 1..6 of the original).
- [source](../src/script/src/api/freeplay.cpp) `Mission::PlayHint` — The second argument's meaning is unknown. Voice files use the hint key.

### src/api/game_queries.cpp

- [source](../src/script/src/api/game_queries.cpp) likely: Simulation::ground_height includes street/bridge decks and terrain; building roofs and walkable object floors are not tracked separately yet.
- [source](../src/script/src/api/game_queries.cpp) likely: NavGrid::water_cell checks (Boat && !Car), which excludes bridges; shallow vs deep water is not distinguished separately by NavGrid yet.
- [source](../src/script/src/api/game_queries.cpp) likely: returns the key itself in `buffer` when the host's lookup hook is unset or finds nothing (mods compare output to the key to detect missing entries), and returns whether an entry was found.
- [source](../src/script/src/api/game_queries.cpp) `SetTimeSpeed` — How fast the day passes: likely clock seconds per second (Montana fits its shift into the hours left with it).

### src/api/ladder_basket.cpp

- [source](../src/script/src/api/ladder_basket.cpp) `Vehicle::IsReady` — likely: set up and not busy setting up or taking in.

### src/api/messages.cpp

- [source](../src/script/src/api/messages.cpp) `Game::ShowHelpText` — The same window; no script of the corpora uses it (unknown how it differs).

### src/api/mission.cpp

- [source](../src/script/src/api/mission.cpp) EndCutScene(true, 4.0f): likely the camera goes back to where the player had it, in that many seconds.

### src/api/object_animation.cpp

- [source](../src/script/src/api/object_animation.cpp) `GameObject::HasAnimation` — likely: an object has the animations its prototype lists in `<animations>`; a person also has every clip of the shared person animation set (`adult_anim.vmo`, a mod's own when it ships one).
- [source](../src/script/src/api/object_animation.cpp) `GameObject::SetAnimationTime` — likely: the second flag says whether the animation goes on playing from that time.
- [source](../src/script/src/api/object_animation.cpp) `GameObject::PushActionInterruptAnim` — **likely** plays a temporary clip for the supplied seconds or, for a known shared person clip, one pass when no positive time is supplied. The previous setting survives. The last flag is unknown and ignored. See [person animations](legacy/animations.md).
- [source](../src/script/src/api/object_animation.cpp) `Vehicle::PlayAnimOpenDoor` — likely: the third argument is the person using the door; the time is in seconds.

### src/api/object_queries.cpp

- [source](../src/script/src/api/object_queries.cpp) `GameObject::GetSpeed` — likely: the top speed SetSpeed sets (or the unit's own), in m/s, also while it stands; 0 for an object that cannot move. Every script that calls it passes the value back to SetSpeed (KH: `SetSpeed(GetSpeed() + 3)`, `SetSpeed(GetSpeed() * 0.6f)`, its parking command keeps the speed in a childID to restore it), which only makes sense for the set speed, not the present one.
- [source](../src/script/src/api/object_queries.cpp) `GameObject::GetDestination` — For script compatibility, return false even when all three outputs are filled. The choice of route endpoint or queued target is still an approximation.

### src/api/objects.cpp

- [source](../src/script/src/api/objects.cpp) likely: hidden vehicles and things are not found, hidden persons are. AUBMP shows its crash cars one at a time and checks that the space around each is free of vehicles: the hidden ones must not count. BFERF finds the hidden person holding a supply hose this way.

### src/api/open_houses.cpp

- [source](../src/script/src/api/open_houses.cpp) Likely: a script opening a door also unlocks it (base mission 17 opens the lab this way).

### src/api/paths_math.cpp

- [source](../src/script/src/api/paths_math.cpp) Likely: degrees, intrinsic Z-Y-X (yaw around +Z, pitch around +Y, roll around +X), row-major 3x3 matching oe::sim::rotation_z and LADirectionalLights.script.
- [source](../src/script/src/api/paths_math.cpp) Likely: row-major 3x3 in-place product a = a * b.

### src/api/person_state.cpp

- [source](../src/script/src/api/person_state.cpp) `Person::Carried` — likely: Carried(on, _, carrier) notes that the person is (not) carried by `carrier`; the second flag (an animation switch) is ignored. Without a carrier only "off" does anything.
- [source](../src/script/src/api/person_state.cpp) `Person::SetObjectToEquipmentLocation` — SetObjectToEquipmentLocation(object, true) attaches the object to the person (it goes where the person goes); false puts it down in front of the person. likely: the original attaches it to a bone of the person's hand.
- [source](../src/script/src/api/person_state.cpp) `GameObject::PushActionCallDog` — likely: the caller whistles; with a target dog that one comes, else the nearest free one.
- [source](../src/script/src/api/person_state.cpp) `GameObject::PushActionDogDig` — likely: digging is the dog standing still for `seconds` (no animation yet).
- [source](../src/script/src/api/person_state.cpp) `ExistsNormalObjectWithFlagSet` — likely: "normal" objects leave out hidden ones and buildings.

### src/api/persons.cpp

- [source](../src/script/src/api/persons.cpp) The bool's meaning is unknown (scripts pass true or a float); it is ignored.

### src/api/physics.cpp

- [source](../src/script/src/api/physics.cpp) `GameObject::EnablePhysicsSimulation` — The bools are not understood yet (likely: whether to keep the speed, ...); ignored.
- [source](../src/script/src/api/physics.cpp) `GameObject::AddExplosionForceField` — likely: the name picks a preset; every name gets a 15 m burst that gives 15 m/s at the centre.
- [source](../src/script/src/api/physics.cpp) `GameObject::GetPhysicsLinearVelocity` — likely: the int is the body index; only body 0 exists.
- [source](../src/script/src/api/physics.cpp) `GameObject::IsPhysicsObjectFloating` — likely: floating means a simulated body standing over water.
- [source](../src/script/src/api/physics.cpp) `GameObject::GetOBBCollision` — likely: whether the last step touched something with the OBB option on.

### src/api/placement.cpp

- [source](../src/script/src/api/placement.cpp) How an object sits on the floor, likely as the editor's placement: it is applied when a script moves the object. The map's own objects are already placed, so setting it moves nothing.

### src/api/police.cpp

- [source](../src/script/src/api/police.cpp) `GameObject::PushActionRedirectCar` — likely: lets a stopped vehicle go and sends it back the way it came. The two flags (3.script passes true, true) are kept but not used.
- [source](../src/script/src/api/police.cpp) `GameObject::PushActionUse` — A person walks up to the object and uses it (likely: nothing more happens by itself, the mission script reacts to the action).
- [source](../src/script/src/api/police.cpp) `GameObject::PushActionMoveFollow` — A vehicle chases the target (sim "Pursuits"). likely: a person walks after it until within the first distance (at least a body's reach); the second distance is not used.
- [source](../src/script/src/api/police.cpp) `GameObject::PushActionScoutHouse` — What the original shows about the house is unknown: the scout takes a while over it.

### src/api/police_npc.cpp

- [source](../src/script/src/api/police_npc.cpp) `Person::IsHostage` — A civilian taken hostage (BEHAVIOUR_CIVILIAN_HOSTAGE; likely the original's meaning).

### src/api/range_queries.cpp

- [source](../src/script/src/api/range_queries.cpp) `GameObject::IsInsideMap` — likely: inside the map's playable NavGrid cells (type != kOutside); empty test worlds return true.
- [source](../src/script/src/api/range_queries.cpp) `GameObject::IsCommandInRange` — likely: XY distance from this object to the active command click position &lt;= max_dist.
- [source](../src/script/src/api/range_queries.cpp) `GameObject::CanStopAction` — likely: true when the mover has an active action that is not DeleteOwner.
- [source](../src/script/src/api/range_queries.cpp) `Vehicle::FindReachablePosition` — likely: finds the nearest reachable road/waterway/grid point to target for this vehicle.
- [source](../src/script/src/api/range_queries.cpp) `FindFreePosition` — likely: searches around pos within radius for a passable point free of overlapping objects. A vehicle keeps its rotation and its footprint is checked against the ground it may drive on, the map's buildings and other vehicles (Simulation::nearest_free_place; KH's parking command turns the vehicle to its marker, then asks this, then puts it there).
- [source](../src/script/src/api/range_queries.cpp) `FindAvailablePosition` — likely: finds the nearest walkable/drivable free point within radius using RoadGraph / NavGrid.
- [source](../src/script/src/api/range_queries.cpp) `GetPotentialCollisions` — likely: collects objects within XY bounding radius + margin matching actor_types.

### src/api/selection.cpp

- [source](../src/script/src/api/selection.cpp) `GameObject::Hide` — Hidden: treated as not drawn, not selectable, no collision (likely).
- [source](../src/script/src/api/selection.cpp) `IsParamedicWithInjuredInSelection` — likely: a selected paramedic who carries or leads a casualty.

### src/api/strings.cpp

- [source](../src/script/src/api/strings.cpp) `StrCompare` — Likely strcmp: scripts compare the result with 0. Two `mod:` paths compare without case.
- [source](../src/script/src/api/strings.cpp) `StrFind` — Likely strstr: scripts test the result against NULL.

### src/api/system.cpp

- [source](../src/script/src/api/system.cpp) `Game::GetRealTime` — likely seconds of wall clock since the first call; scripts only log it.

### src/api/texts.hpp

- [source](../src/script/src/api/texts.hpp) The name is looked up in the game's text tables (the host's `set_game_string`: the tables of Specs/metastrings.xml, the mod's own files over the base game's, so a mod's entry wins). A name with no entry is shown as it is (likely: scripts also pass plain text). Free of CINT.
- [source](../src/script/src/api/texts.hpp) `resolve` — The text of `name`: its table entry (a media path also by itself without the extension), else the name as it is. A media path with no entry gives "": it is a file, not text, and is never shown (likely; unknown what the original does for one that has no title).

### src/api/towing.cpp

- [source](../src/script/src/api/towing.cpp) Pulling, towing, crane lifts, loading onto flatbeds and trailers, train waggons and taking prisoners to the base (Stage S5, docs/sim.md "Towing"). Every action becomes a sim::cmd::PushOrder; queries read the movers of sim::World. Reach values are likely (sim::kCraneReach): the original's are unknown.
- [source](../src/script/src/api/towing.cpp) `GameObject::PushActionPutInBase` — Norway's hospital script uses this for a carried patient and BFERF's jail script for a prisoner. Delivery of arrested transports by a vehicle remains **likely**.
- [source](../src/script/src/api/towing.cpp) `Vehicle::CheckUnloadPossible` — likely: unloading works whenever the vehicle carries `obj`; the original may also test the point (water for boats).

### src/api/unit_kinds.cpp

- [source](../src/script/src/api/unit_kinds.cpp) Base game bear01.e4p has Role=5 (Animal) and AnimalRole=12 (likely).
- [source](../src/script/src/api/unit_kinds.cpp) Person .e4p files do not carry TaskType; infer PersonType from prototype squad_type, commands, resistances, and prototype path (likely).

### src/api/units.cpp

- [source](../src/script/src/api/units.cpp) Gaps (world units) between a target and where a unit stands to work at it. The original's distances are unknown; these look right with the base game's units.
- [source](../src/script/src/api/units.cpp) `GameObject::PushActionMove` — The bool of PushActionMove is unknown (docs/legacy/scripts.md, "Open questions"): accepted and ignored.
- [source](../src/script/src/api/units.cpp) `GameObject::PushActionTurnTo` — The float of PushActionTurnTo (1, 20, 0.4 in scripts) is unknown: ignored.
- [source](../src/script/src/api/units.cpp) `GameObject::PushActionMoveToPoint` — Glides straight into the place and rotation of `target` at `speed` m/s (as SetSpeed takes it: the base game's missions move planes at 50 and 100, falling waggons at 2 to 10), through anything in the way. The last float (3.5 and 7 in the base game's mission 14, KH once thought of passing distance / speed) is unknown: ignored.
- [source](../src/script/src/api/units.cpp) `GameObject::PushActionFlyTo` — The landing direction is likely in degrees (GetValidLandingAngle); negative: any.
- [source](../src/script/src/api/units.cpp) `bridge::equal_ci` — EActionFindPath (likely): walking or driving to a point, which scripts also test as EActionMove.
- [source](../src/script/src/api/units.cpp) A solid surface can reject a walk while still accepting an interaction. Unknown surfaces keep the existing ground fallback.

### src/api/vehicle_lights.cpp

- [source](../src/script/src/api/vehicle_lights.cpp) `GameObject::SetLightEnabled` — likely: applies to the lights with this id of the object and its attached parts.
- [source](../src/script/src/api/vehicle_lights.cpp) `GameObject::EnableBlinker` — likely: a value outside the enum switches the blinker off.
- [source](../src/script/src/api/vehicle_lights.cpp) `GameObject::EnableTrafficLight` — likely: TLT_NONE switches the traffic light off (dark).
- [source](../src/script/src/api/vehicle_lights.cpp) `GameObject::PushActionLightOn` — likely: switches the work light (and a helicopter's searchlight) when the action's turn comes.

### src/api/vehicle_load.cpp

- [source](../src/script/src/api/vehicle_load.cpp) `GameObject::ChangeModel` — likely: stores a model path override on World::model(slot) without changing the prototype, leaving the renderer to pick it up from the world.
- [source](../src/script/src/api/vehicle_load.cpp) `Vehicle::SetMaxPassengers` — likely: `force == false` keeps max_passengers at or above the current passenger count instead of evicting seated people; `force == true` sets the cap unconditionally.
- [source](../src/script/src/api/vehicle_load.cpp) `Vehicle::SetMaxTransports` — likely: same `force` rule as SetMaxPassengers.

### src/api/violence.cpp

- [source](../src/script/src/api/violence.cpp) `GameObject::PushActionShoot` — The target by its ID (likely: what GetID returns).
- [source](../src/script/src/api/violence.cpp) `GameObject::PushActionFistFight` — The bool: fight to the end, until the opponent is down (likely; without it a few rounds).
- [source](../src/script/src/api/violence.cpp) `GameObject::PushActionThrowStone` — The float is the stone's damage (likely).
- [source](../src/script/src/api/violence.cpp) `GameObject::PushActionThrowMolotov` — The floats are the molotov's power (the heat it adds, 1000 to 150000 in the scripts) and the radius of its fire in world units (likely).
- [source](../src/script/src/api/violence.cpp) `Vehicle::SetAutoShoot` — Whether the car fires by itself (on by default once it has a rifle). The result is true if the car has a rifle, so that the setting applies (likely).

### src/api/water_air.cpp

- [source](../src/script/src/api/water_air.cpp) `constexpr float kLandingReach = 300;` — likely: a click this far outside a stage's circle still finds it
- [source](../src/script/src/api/water_air.cpp) `stage_point` — likely: the point of a stage where a boat floats is `factor` radii out from the centre along the stage's direction (towards the water); a negative factor goes the other way.
- [source](../src/script/src/api/water_air.cpp) `GameObject::IsBridge` — likely: a laid bridge (set by the bridge layer) or an object whose prototype is called a bridge.
- [source](../src/script/src/api/water_air.cpp) `GameObject::GetBridgeInstallPoint` — likely: the id of the bridge point the object lies on, -1 if none.
- [source](../src/script/src/api/water_air.cpp) `Vehicle::IsFGRBEmpty` — likely: the bridge layer (FGRB) carries its bridge until it has laid it.
- [source](../src/script/src/api/water_air.cpp) `Vehicle::GetHeliSound` — likely: the rotor sound handle, 0 while silent.

### src/legacy_command_dispatch.cpp

- [source](../src/script/src/legacy_command_dispatch.cpp) A self-executing button asks twice (likely): KH's call list arms itself on the first and moves the camera on the second.
- [source](../src/script/src/legacy_command_dispatch.cpp) Game::GetCommandPos on a press: the unit's own place (BFERF's VCmdAlarm reads it for one vehicle); what the original gives there is unknown.

### src/legacy_preprocess.cpp

- [source](../src/script/src/legacy_preprocess.cpp) KH writes "Object" three times; whether the original accepts that is unknown (docs/legacy/engine.md). The pattern after it must match all the same.

## src/model

### include/oe/model/animation.hpp

- [source](../src/model/include/oe/model/animation.hpp) Units: lengths (bounds, matrix translations) are in the model units of the mesh the animation belongs to, NOT metres: the scale of those units relative to metres is not known yet, so values are kept as stored. Times are milliseconds.

### include/oe/model/daylight.hpp

- [source](../src/model/include/oe/model/daylight.hpp) When a map counts as night, in seconds after midnight: from night_from until night_to the next morning. Legacy maps have no hours; they are derived from the map's time gradient (render::day_cycle), a working assumption until the original's are known.

### include/oe/model/decal.hpp

- [source](../src/model/include/oe/model/decal.hpp) The vertices form one or more square grids, stored one after another. The grid sizes are not part of this type: they come from the decal definitions of the owning object, in the same order, and the vertex count is the sum of their sizes. Within a grid, vertices are most likely stored row by row, with u growing along a row and v from row to row; triangulation is not yet known.

### include/oe/model/fire_data.hpp

- [source](../src/model/include/oe/model/fire_data.hpp) `float inner_radius = 0;` — the flames' extent (likely)
- [source](../src/model/include/oe/model/fire_data.hpp) `float outer_radius = 0;` — reach of the fire's heat (likely)
- [source](../src/model/include/oe/model/fire_data.hpp) `bool unlink = false;` — Unlink: meaning unknown
- [source](../src/model/include/oe/model/fire_data.hpp) `float smoke_level_duration = 0;` — SmokeLevelDuration (vehicles); meaning unknown

### include/oe/model/light.hpp

- [source](../src/model/include/oe/model/light.hpp) `std::uint8_t states = 7;` — damage states the light works in (legacy burnstatus; unconfirmed)

### include/oe/model/map.hpp

- [source](../src/model/include/oe/model/map.hpp) The IDs of the prototype's "Children" list entries that are switched on for this object (likely, docs/formats/e4m.md "Object children"); see child_on_at_start.
- [source](../src/model/include/oe/model/map.hpp) `std::uint32_t kind = 0;` — 1: vehicles, 0: persons (likely)
- [source](../src/model/include/oe/model/map.hpp) `float interval = 0;` — likely: seconds between spawns (14 to 40 for traffic)
- [source](../src/model/include/oe/model/map.hpp) `float limit = 0;` — unknown: 5 in most; perhaps the most alive at once
- [source](../src/model/include/oe/model/map.hpp) `float speed = 0;` — likely: speed of what spawns (6 cars, 1.7 persons; unit unknown)
- [source](../src/model/include/oe/model/map.hpp) likely: 1 spawns from the start, 0 waits for a script (the base freeplay's script-driven spawn points have 0; every mod traffic spawn point has 1).
- [source](../src/model/include/oe/model/map.hpp) likely: 0 civil wait, 6 landing stage of the boat trailer (TFMB), 7 of the fire boat (FMB); the names of base and mod waiting points agree (tfmb1, fmb2, LandingStage1, LandingPoint1).
- [source](../src/model/include/oe/model/map.hpp) Path: how it is followed; likely the legacy PathType: 0 forward, 1 backward, 2 loop (the last point joins the first), 3 ping-pong.
- [source](../src/model/include/oe/model/map.hpp) A place where units arrive on or leave the map (docs/formats/e4m.md, "Entry points"): records with a distance are entries (units appear here and move that far along `direction`), records without one are exits (likely).
- [source](../src/model/include/oe/model/map.hpp) The mission's scoring table and budget. The manual names the dialog but not its fields, so a row is a name and a number (unknown what the original lists); ours, native maps only.

### include/oe/model/person.hpp

- [source](../src/model/include/oe/model/person.hpp) Service of a squad member: 0 none, 1 fire, 2 police, 3 ambulance, 4 technical (likely).
- [source](../src/model/include/oe/model/person.hpp) `std::int32_t gender = 0;` — 0 to 3; meaning unknown (1 on female doctors)
- [source](../src/model/include/oe/model/person.hpp) `bool blood_puddle = false;` — likely: the injured lies in a puddle of blood
- [source](../src/model/include/oe/model/person.hpp) Words whose meaning is unknown (offsets 0 and 4 of the record, injured bit removed).

### include/oe/model/script_view.hpp

- [source](../src/model/include/oe/model/script_view.hpp) A camera saved in a map. Angles in degrees as the map stores them: yaw from +X counter-clockwise (likely), pitch positive downwards.

### include/oe/model/unit.hpp

- [source](../src/model/include/oe/model/unit.hpp) `bool instantiate = true;` — made with the object (likely: enabled from the start)
- [source](../src/model/include/oe/model/unit.hpp) The commands the prototype gives every object made from it (`<commands>`), in the prototype's order: the order of the command bar (likely).

## src/codec

### include/oe/codec/gltf/gltf.hpp

- [source](../src/codec/include/oe/codec/gltf/gltf.hpp) Engine units per glTF metre (docs/editor-plan.md 3.5: 50 per metre, likely).

### include/oe/codec/legacy/e4m.hpp

- [source](../src/codec/include/oe/codec/legacy/e4m.hpp) `map_start_camera` — The camera the map starts with (24 bytes like a named camera, likely), without a name.

### include/oe/codec/legacy/fonts.hpp

- [source](../src/codec/include/oe/codec/legacy/fonts.hpp) All three read into a BitmapFont. Character codes become Unicode code points: .xff and .vfn store Windows-1252 bytes, .def stores UCS-2 code units. Header fields whose meaning is unknown are checked against the values seen in every known file; anything else is rejected rather than silently dropped.

### include/oe/codec/legacy/terrain_types.hpp

- [source](../src/codec/include/oe/codec/legacy/terrain_types.hpp) `read_terrain_types` — Reads the terrain types. Classes a type does not list get speed 0; unknown class elements and values that are not numbers are ignored.

### include/oe/codec/legacy/tex.hpp

- [source](../src/codec/include/oe/codec/legacy/tex.hpp) Header word at offset 4: 1 on PlainWhite and perlinnoise, 0 on the two "_nos3tc" files. Meaning unknown (likely: may be compressed on upload).

### include/oe/codec/legacy/units.hpp

- [source](../src/codec/include/oe/codec/legacy/units.hpp) `is_hydrant_name` — Whether a prototype with this Name is a hydrant (legacy GameObject::IsHydrant). The prototypes carry no flag for it; the hydrants of the base game and the mods are named "Hydrant 1", "Hydrant 2", "Hydrant 2 open", while "Hydrant Sign" and "Hydrantenschild" are signs (likely: docs/formats/e4p.md, "Unit data").
- [source](../src/codec/include/oe/codec/legacy/units.hpp) `campaign_siren` — Stock campaign dispatch loop by VehicleType. Empty for unverified assignments.

### src/legacy/e4m.cpp

- [source](../src/codec/src/legacy/e4m.cpp) Heights: world z = (sample - kHeightZero) / kHeightScale (likely; see the doc).
- [source](../src/codec/src/legacy/e4m.cpp) `x_bytes(io, e.extra, "b24", 24);` — zeros in every file (an empty bbox, likely)

### src/legacy/fonts.cpp

- [source](../src/codec/src/legacy/fonts.cpp) Pixels are 3 bytes, rows top to bottom (confirmed by glyph shapes), white glyphs on black. The channel order cannot be told from the known file; we read B, G, R like Direct3D's R8G8B8. The format has no alpha: we use the brightest channel, so the black background becomes transparent like the other embedded fonts. How the original engine keys the background is unknown.

### src/legacy/lights.cpp

- [source](../src/codec/src/legacy/lights.cpp) polygon=0 switches the polygons off (likely); a missing flag keeps them.

### src/legacy/tex.cpp

- [source](../src/codec/src/legacy/tex.cpp) Channel order is unknown (see the doc); read B, G, R as in .tga and .xff.

### src/legacy/units.cpp

- [source](../src/codec/src/legacy/units.cpp) TaskType holds the VehicleType number of vehicles (TLF 8, RTW 24, ITW 20, taxi 25, civil cars 0) and, likely, the PersonType of persons.
- [source](../src/codec/src/legacy/units.cpp) Likely a locked inner door, e.g. the tyre warehouse office. A placed house's entrance lock comes from its own flags.
- [source](../src/codec/src/legacy/units.cpp) Provenance unknown: neither field has been seen in the original's or a target mod's prototypes. OpenEmery reads them as an extension (docs/formats/e4p.md).
- [source](../src/codec/src/legacy/units.cpp) Helicopters fly whatever their terrain class says: mods' rescue helicopters (KH's DRF, REGA and BMI) keep TerrainClass 1 (car) with TaskType 22 (likely the engine flies the helicopter vehicle types: VT_POLICE_PHC 16, VT_AMBULANCE_RHC 22, VT_TV_HELI 29).

## src/audio

### include/oe/audio/script_sounds.hpp

- [source](../src/audio/include/oe/audio/script_sounds.hpp) How far a script's sound carries. The original's values are unknown; 6000 is its soundMaxDistance (docs/formats/audio.md).

### src/combat.cpp

- [source](../src/audio/src/combat.cpp) Likely the longer, heavier shot of the original (which of its two a rifle plays is unknown).

### src/music.cpp

- [source](../src/audio/src/music.cpp) `constexpr float kCrossFade = 1.5f;` — seconds, for "fade_sync" (likely)

## src/render

### include/oe/render/fire.hpp

- [source](../src/render/include/oe/render/fire.hpp) How one fire type looks. Linear colours; flame colours are emitted light (HDR, before exposure), smoke colours are the smoke's albedo. Values are placeholders chosen by eye until docs/fire-research.md has approved ones.

### include/oe/render/person_pose.hpp

- [source](../src/render/include/oe/render/person_pose.hpp) Which animation clip a person plays, from what it is doing. The clip names are those of the shared person animations (Models/Persons/adult_anim.vmo; mods ship copies with the same names). The engine chooses these itself; scripts only add clips by name (SwitchAnim). The choice is ours from the clip names and their poses (docs/legacy/animations.md; which clip the original plays when is mostly likely, not confirmed).
- [source](../src/render/include/oe/render/person_pose.hpp) `person_kneels` — Whether a rifleman kneels: it has taken aim, or it aims or shoots while standing (the rifle's aim and shot clips kneel; likely). A light gun never kneels.
- [source](../src/render/include/oe/render/person_pose.hpp) `fist_strikes_ms` — Times (ms) in a fist fight clip where a fist lands (the hand furthest ahead; read from adult_anim.vmo, likely), empty for other clips. A blow of the simulation moves the clip to the next of them, so the fists meet the hits.
- [source](../src/render/include/oe/render/person_pose.hpp) `equipment_prototype` — The prototype drawn in a person's right hand (bone hand_r, the model's origin at the grip) for held equipment, or empty. `hose_connected`: the hose is connected, the nozzle shows instead of the rolled hose. From the equipment prototypes' names (Prototypes/Objects/Equipment/, which mods replace); likely, the engine's own table is not known.
- [source](../src/render/include/oe/render/person_pose.hpp) Where a held (arrested or linked) person is drawn: this far straight ahead of the officer who holds it, with the officer's heading. The officer's arrest clips reach 31 units ahead with both hands and a person's back is about 7 behind its origin (adult_anim.vmo; likely). Keep it equal to sim::ArrestRules::hold_forward, where the simulation holds the person.

### src/fire.cpp

- [source](../src/render/src/fire.cpp) The built-in looks. Placeholders by eye; docs/fire-research.md will replace them.

### src/person_pose.cpp

- [source](../src/render/src/person_pose.cpp) No clip has the hands behind the back: a held person walks or stands as itself (likely).
- [source](../src/render/src/person_pose.cpp) The times the hand furthest ahead peaks (adult_anim.vmo, likely).

## src/drivers

### shaders/mesh_fragment.glsl

- [source](../src/drivers/shaders/mesh_fragment.glsl) Reflections (docs/presentation.md "Reflections"). Wet ground and puddles come from the lighting (lighting.glsl, the weather grid's wetness and the puddle mask). Nothing in the data says which materials are glass or paint, so they are guessed: glass is very dark and not facing up (windows, windscreens), paint is any other surface of a vehicle or prop (an instance with its own snow, which people share). Foliage, unlit and burning surfaces do not reflect. People never do (project decision, 2026-12-17: their dark clothes passed for glass and mirrored); a vehicle's or prop's glass and paint only in heavy rain, when they are wet; buildings' windows always.

## src/ui

### include/oe/ui/hud.hpp

- [source](../src/ui/include/oe/ui/hud.hpp) How long a counter blinks after its value changed, and how long the game-speed sign shows after the speed changed (both unknown in the original; picked to match the recordings).
- [source](../src/ui/include/oe/ui/hud.hpp) A piece of an info text (Lang/&lt;lang&gt;/infotexts.xml, the info panel's description) in one colour. The markup: "§(2)§" switches to colour 2 (green in the original), "§(-1)§" back to the text's colour; "§{POI_X}§" starts a link to a text of poi.xml and "§{}§" ends it; a written "\n" is a line break. Unknown markup is dropped (docs/presentation.md "In-game interface").

### include/oe/ui/supervisor.hpp

- [source](../src/ui/include/oe/ui/supervisor.hpp) A clip asked for while another plays waits for it (unknown in the original, which may cut the playing one off; false does that).
- [source](../src/ui/include/oe/ui/supervisor.hpp) A collapsed window opens when a clip starts (unknown in the original).
- [source](../src/ui/include/oe/ui/supervisor.hpp) The file a clip plays, or "" if there is none. `exists` answers for a virtual path ("mod:..." is the whole stack, "base:..." the base game alone). docs/presentation.md "In-game interface": - A name with a folder or a device ("mod:Lang/de/Melder/EVENT_FEU1", "lang:Supervisor/x") is a file: as it is when it has a video or picture extension, else with .mpg, then a picture's extension. `lang:` is Lang/&lt;language&gt;/; a name without a device is looked up through `mod:`. - A key ("ID_SUPERV_EVENT09") is looked for in Lang/&lt;language&gt;/Supervisor/, Supervisor/ (BFERF keeps its own event clips there, likely a folder the original reads too), then Lang/us/ and Lang/de/, each as .mpg, then as a picture. A file only a mod has wins over the base game's in any of these folders, so a mod's clip in its own language replaces the base game's.
- [source](../src/ui/include/oe/ui/supervisor.hpp) `show_picture` — The screen shows `image` (a path of the resources), of which the top left `width` x `height` texels are the picture, stretched over the screen. Empty: the background's screen, as when idle (likely: what the original shows between clips is not recorded).

### include/oe/ui/ticker.hpp

- [source](../src/ui/include/oe/ui/ticker.hpp) `static constexpr float kSpeed = 75.0f;` — layout units per second (the original's is unknown)

### src/hud.cpp

- [source](../src/ui/src/hud.cpp) The first task opens the messages panel on it: Endless Game starts so, with the first event in it (`090708`); BFERF, which has none at the start, keeps it closed (`092100`). Whether later tasks open it again is unknown; they do not.
- [source](../src/ui/src/hud.cpp) The game-speed sign, for a while after the speed changed: speed0 for 1x, speed1 for 2x, speed2 for 4x (1x shows one triangle, `090734`, `092518`; likely for the others), nothing while paused (likely).

### src/hud_purchase.cpp

- [source](../src/ui/src/hud_purchase.cpp) `info_colour` — The colours of the info texts' markup: 2 is the green of the original's key words (confirmed, shots 090718 and 090747); others are not used by the base game (unknown).
- [source](../src/ui/src/hud_purchase.cpp) `return rgba(255, 220, 40);` — yellow (unknown)
- [source](../src/ui/src/hud_purchase.cpp) `return rgba(236, 72, 56);` — red (unknown)
- [source](../src/ui/src/hud_purchase.cpp) Empty seats: the first person type's icon, dark (likely: shots 090718 and 090747 show dark silhouettes in the seats a vehicle has and no person sits in).
- [source](../src/ui/src/hud_purchase.cpp) Buy and sell: with a fleet. Buying needs a free space and the money (likely), selling a vehicle at the base.

### src/panel.cpp

- [source](../src/ui/src/panel.cpp) `constexpr float kBlinkPeriod = 0.5f;` — seconds per colour (likely; not measured)

### src/supervisor.cpp

- [source](../src/ui/src/supervisor.cpp) Collapsed, only the button stays at the right edge; the window slides out to the right (likely: the collapsed window is not recorded).

## src/editor

### include/oe/editor/entity_edit.hpp

- [source](../src/editor/include/oe/editor/entity_edit.hpp) `polygon_surface` — A detail polygon's triangles: the outline cut up (ear clipping), with extra vertices on a grid of `cell` units so that the surface follows the terrain; empty for fewer than three corners. Texture coordinates are x and y over 2048 times `repeat` (1 gives the original's; its own scale is kept apart, in the polygon's extra values). Vertices on the outline have alpha 0 and the rest 255, so that the texture fades out at the edge as the original's do (likely). One material, without a texture: the caller names it.

### src/entity_edit.cpp

- [source](../src/editor/src/entity_edit.cpp) `put_f32(b, 4, 64);` — what the original has in its second and third float (unknown)
- [source](../src/editor/src/entity_edit.cpp) `put_i(e, "flags", 0x30);` — what most maps have; the meaning is not known

## apps

### oe-viewer/hud_view.cpp

- [L161](../apps/oe-viewer/hud_view.cpp#L161) What free play's score shows at the start: Endless Game begins at 100 and adds each task's points (`090708`, `090734`); where the 100 comes from is unknown (no file has it).
- [L165](../apps/oe-viewer/hud_view.cpp#L165) `task_title` — The name a task's row shows: the event's ID_FREEPLAY_EVENT_&lt;NAME&gt; (Lang/*/events.xml: the event's name without its EFPEvent or EFP prefix, upper case; a few are spelt otherwise) where the tables have it, else the part of its ticker text before "+++" ("Vehicle on fire! +++ Vehicle fire, caused by …"), else its text. Which text the original takes is likely.

### oe-viewer/map_surfaces.cpp

- [L20](../apps/oe-viewer/map_surfaces.cpp#L20) World size one repeat of a liquid's texture covers (our choice: the original's mapping of polygon to texture coordinates is not known).
- [L314](../apps/oe-viewer/map_surfaces.cpp#L314) The last float of the 20-byte block: how often the texture repeats (likely).

### oe-viewer/sim_picking.cpp

- [source](../apps/oe-viewer/sim_picking.cpp) `return has_mesh ? nearest : box_hit;` — placeholders have no triangles

### oe-viewer/sim_overlays.cpp

- [source](../apps/oe-viewer/sim_overlays.cpp) Click feedback for a dispatch the server accepted, independent of the debug route. Approximate the red ring and centre dot in reference frame 092305.

## Partial script calls

The [runtime report](../src/script/src/script_report.cpp) identifies these implemented calls as incomplete. This is a separate list of known limits. The missing behaviour may itself be unknown.

| Call | Current limit |
|---|---|
| `GameObject::PushActionScoutArea` | timed scout action only, no mine detection |
| `GameObject::PushActionJump` | estimated arc and timing, optional flag ignored |
| `GameObject::HasBlockedPerson` | bounds overlap with a flagged person |
| `GameObject::PushActionContaminationByObject` | exposure and tracking, emitter visuals pending |
| `Game::CreateAreaLightsAroundTrigger` | up to 128 named ground markers |
| `Game::SetDefaultMessageGroup` | group stored, voice selection pending |
| `GameObject::SetHighlighted` | mission ground ring |
| `Audio::PlayTextureVideo` | up to eight silent material videos per player |
| `Weather::SetHail` | uses snow particles |
| `ScriptInterface::ShowTutorialInstruction` | latest text only, ignores mode, x and y |
| `ScriptInterface::ShowTutorialMessage` | timed player hint, audio shared |
| `ScriptInterface::ShowMap` | shows the radar |
| `ScriptInterface::HideMap` | hides the radar |
| `ScriptInterface::DisableMap` | disables radar input |
| `ScriptInterface::ShowBriefing` | uses a notice with mission text |
| `ScriptInterface::HideBriefing` | closes the current notice |
| `ScriptInterface::OpenTips` | shows the first pending objective hint |
| `ScriptInterface::ShowTips` | shows the first pending objective hint |
| `ScriptInterface::BlinkAmbulanceVehicle` | shares unit ids with fire vehicles |
| `ScriptInterface::UnlockActionButton` | HUD only, indices 0 to 31 |
| `ScriptInterface::UnlockExit` | allows the exit panel through an overlay |
| `ScriptInterface::IsTargetOkButtonBlinking` | returns requested blink state |
| `ScriptInterface::IsVehicleOrdered` | last successful vehicle order only |
| `ScriptInterface::IsVehicleOrderedWithTarget` | last targeted vehicle order only |
| `ScriptInterface::SetVehicleBrowserAutohide` | outside click in tutorial mode only |
| `ScriptInterface::OpenActionBar` | shows actions and opens the navigator |
| `ScriptInterface::ShowObjectives` | opens first messages tab |
| `ScriptInterface::HideObjectives` | collapses the messages panel |
| `ScriptInterface::OpenObjectives` | opens first messages tab |
| `ScriptInterface::CloseObjectives` | collapses the messages panel |
| `SDialog::GetEvent` | click events only |
| `Weather::SetStormSpeed` | stored for scripts only |
| `Weather::SetStormVisible` | stored for scripts only |
| `ScriptInterface::ShowMainMenu` | opens the viewer exit panel |
| `ScriptInterface::BlinkPopupMenuCommand` | highlights the command bar |
| `ScriptInterface::GetMousePos` | calling player drawable pixels after first report |
| `EditorScript::LoadDialog` | flat controls, edit boxes are labels |
| `Game::ActivateWaitingPoint` | boat landing stages only |
| `Game::DeactivateWaitingPoint` | boat landing stages only |
| `Weather::SetStormIntensity` | remembered, has no effect |
| `Mission::ShowBlackBars` | no fade |
