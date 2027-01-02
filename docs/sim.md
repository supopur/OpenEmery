# Simulation (`src/sim`)

This page describes **OpenEmery**. Unless a value is tied to a named file,
script or play observation, treat timings, distances and thresholds here as
implementation choices. Their accuracy for the original game is **unknown**.

The game world and how it changes: objects, vehicles and people, the commands
that change them, navigation, and the fixed-tick update. Runs without a GPU or a
window (`oe-sim`, tests). Decisions: D-017 to D-019, D-023 and D-024 in [decisions.md](decisions.md).
What the original game does, as far as known: [legacy/engine.md](legacy/engine.md),
"Movement and navigation". Street, path and area grid data:
[formats/e4m.md](formats/e4m.md), "Streets, paths and the area grid".

## What is there (M5 foundations)

| Part | File | What it does |
|---|---|---|
| World | `world.hpp` | Every object in flat arrays by slot (id, kind, position, rotation, flags, owner, name, prototype); a hash map from the stable `ObjectId` to the slot. Vehicles and people (and anything a command moved) also have a `Mover`: speed, heading, action queue, route. Movers are sorted by id. |
| Commands | `commands.hpp` | The only way to change the world: `MoveTo`, `FollowPath`, `Wait`, `TurnTo`, `EnterVehicle`, `LeaveVehicle`, `ClearActions`, `SetPosition`, `SetHeading`, `SetMaxSpeed`, `SetHidden`, `SetCommandable`, `SetOwner`, `Spawn`, `Remove`, `SetResponse`, `Flee`, `MoveGroup`, then the unit actions (see "Unit actions") `FlyTo`, `EnterHouse`, `LeaveHouse`, `PutInVehicle`, `ReturnToBase`, `DeleteOwner`, `SwitchAnim`, the interface commands `SetGameSpeed`, `SetMoney`, `AddMoney`, `SetGroup`, the casualty commands (see "Casualties") `HurtPerson`, `InjurePerson`, `KillPerson`, `SetPersonValue`, `Contaminate`, `Heal`, `Lift`, `UnloadPerson`, then the equipment and hose commands (see "Equipment and hoses"). Binary encoding for replays and the network; new commands are only appended. |
| Simulation | `simulation.hpp` | Builds the world and the navigation data from a `model::Map`; `tick()` applies the queued commands, then moves every mover one step; events (`ActionFinished`, `CommandRejected`, `Spawned`, `Removed`, `EnteredVehicle`, `LeftVehicle`, `PersonInjured`, `PersonDied`, `PersonTreated`); snapshots for the renderer. |
| Server | `src/server` | Runs a `Simulation` on its own thread at the tick rate and sends clients what changed ([multiplayer.md](multiplayer.md), D-093). `sim::Simulation` can start a route worker. |
| Road graph | `road_graph.hpp` | The street network for vehicles, with A*. |
| Persons | `persons.hpp` | Health, injuries, life, treatment and carrying of every person (`PersonSystem`; see "Casualties"). |
| Nav grid | `nav_grid.hpp` | What ground each 64-unit cell is, and A* for people. |
| LOD | `lod.hpp` | Tier of every object by distance to the players' cameras and units; people and fires can step less often while vehicles drive every tick (see "Simulation LOD"). |

### Finding the implementation

- `simulation.cpp` owns the tick sequence and immediate command execution.
  Map construction lives in `simulation_setup.cpp`, walk obstacles in
  `simulation_obstacles.cpp` and player permissions in `simulation_players.cpp`.
- `simulation_commands.cpp` routes each command to a feature handler. A handler
  returns true when it recognizes a command, including when it refuses it.
  `command_checks.hpp` records the issuer, command index and refusal reason.
  Keep the hook mute scope around the entire dispatch, including nested execution.
- `simulation_actions.cpp` queues, starts and finishes actions. `simulation_update.cpp`
  advances the current action. Unit placement, doors and prototypes live in
  `simulation_units.cpp`, casualty and fire response in `simulation_rescue.cpp`.
- `vehicle_route.cpp` plans routes, `vehicle_collision.cpp` checks junctions and
  clearances, and `vehicle_drive.cpp` advances vehicles. `simulation_walk.cpp`
  plans walks and moves people. `simulation_traffic.cpp` spawns and retires traffic.
- Include `oe/sim/snapshot.hpp` for the state and events sent to clients.
  `simulation_snapshot.cpp` writes the shared state and each player's view.

### Ticks and snapshots

- 20 ticks per second (`SimSetup::tick_rate`). Commands submitted during a tick are
  applied, in order, at the start of the next one.
- A `Snapshot` holds every mover's state (id, flags, position, heading, speed,
  rotation), sorted by id, the tick's events and the route of one watched object
  (debug drawing). The renderer draws between the previous and the latest snapshot
  (`interpolate()`), so movement is smooth at any frame rate.
- The server catches up at most 5 ticks at once (a stalled machine slows the game
  instead of spiralling).

### Actions

Like the legacy script API, every mover has a queue of actions, and a command adds
one in a legacy `ActionInsertMode` (`Append`, `Insert`, `InsertAfterFirst`,
`InsertBeforeLast`, `NewList`, `ReplaceFirst`, same numbers). An action that is
interrupted (an `Insert` before it) is planned again when it resumes. `Flee` is
inserted before the current action by default, so what the object was doing (e.g.
following its path) carries on afterwards.

Every accepted `NewList` replaces the queue, even within the same `PushActions`.
A protected front such as `LeaveVehicle` refuses both `NewList` and `ReplaceFirst`,
player orders included (whether the original does that to a player's click is
**unknown**). One exception: a queued script command that gives a unit a new list twice
gets the second one appended when the front is what that same command queued
(BFERF's `Schnellangriff`: leave the engine and fetch the hose, then walk to the outlet).
`ClearActions` bypasses protection. On an empty queue, `InsertBeforeLast` does
nothing and `ReplaceFirst` safely enqueues one action.

`Simulation::push_action` keeps separate state for route planning (`started`),
whether the current turn passed `OnPreAction` (`pre_checked`) and whether an
action has ever run (`has_run`). An interruption resets the first two. Clearing
or replacing the list queues abort notifications in queue order for **all**
actions that ran, including interrupted ones. `ReplaceFirst` sends a post even
for an unstarted head. Replacing an active head reuses its pre decision.

Queued commands run after mover iteration. A command can still see itself
in the list and push more actions. A `NewList` on its own unit appends a boundary
entry and queues aborts. At completion the last such entry and everything after
it survive. One compatibility exception covers a civilian released from hostage
behaviour during a queued command. If the script schedules an unchecked command
on that same civilian immediately before a replacement animation and waits, the
civilian runs the command after the animation sequence. Montana's `AskPerson`
uses this to send an interviewed witness back to a pedestrian path. A replacement
that includes a new movement order still cancels the old command.
Commands targeting other units replace immediately. The simulation
uses action serials to find each entry again after callbacks, which can remove
actors or change the list. Abort notifications from the queued command are
delivered after the command returns and before its post.

Any object, not only vehicles and people, can queue `Wait` and `ExecuteCommand`
(**confirmed** that mods need it): BFERF and KH run their siren loop on a hidden helper
object.

`PushActionRotateTarget` queues a relative rotation on the caller. A placed door gains a
mover so clients receive its changing transform. Five rejected turns in KH free play
matched five placed doors. KH opens and closes doors with opposite 110-degree turns in
the second angle. Interpreting that angle as relative yaw is **likely**. The first and
third angles are treated as pitch and roll, and the last argument as duration in seconds.
These three meanings remain **unconfirmed**. A nonpositive duration finishes on the first step.
Manhattan's station startup queues a −90° turn over 0.1 seconds on each ESU truck before
placing it. The two vehicles start across their bays. Scripted rotation applies the transform
even when an intermediate pose overlaps a neighbour. Driving still checks collisions.
A vehicle's `TurnTo` turns through a neighbour or wall when it fits once turned, or when it already
stands in something; a turn that would end in something is given up. BFERF's `goHome_pfs` puts a
returning vehicle in its bay and then straightens it with `PushActionTurnTo`: giving up at the
first touch left vehicles standing across their bays (**likely**, seen in play 2026-12-30).

### Unit actions

What the legacy `GameObject::PushAction…` calls of command scripts become
(`src/script/src/api/units.cpp`; [legacy/scripts.md](legacy/scripts.md), chains 1 and 2):

| Action | Command | What it does |
|---|---|---|
| Move | `MoveTo` | Vehicles on the road graph, people on the grid; a unit of the airplane class flies there instead. |
| Turn, wait | `TurnTo`, `Wait` | |
| Fly | `FlyTo` | Climbs to `kFlyHeight` (1000), turns and flies straight to the point; with `land` it descends. For helicopters, `heading` supplies a fallback landing axis (radians 0..2π, negative for any). Without `land` it stays in the air. A unit in the air is `kAirborne`. |
| Enter, leave a vehicle | `EnterVehicle`, `LeaveVehicle` | A person walks to the vehicle's person door and gets in if a seat is free (`max_passengers`). Boarding checks that the vehicle is grounded both before the walk and at the door. `SetPosition` refreshes an aircraft's airborne flag at once, including helicopters. People leaving stand side by side along the vehicle at that door. Leaving fails while the vehicle is in the air. |
| Put in a vehicle | `PutInVehicle` | A unit puts the person it leads (or the given person) into a transport place (`max_transports`). Like boarding, this requires a grounded vehicle before the walk and at the door. If the escort is already within 60 units of the rear loading point it loads there. Otherwise it walks to the crew door. Vehicles without a rear door use a point 60 units behind the body. Transports ride along like passengers. |
| Enter, leave a house | `EnterHouse`, `LeaveHouse` | Entering walks through the first marked entrance after checking reach, lock and space (waiting for room), then updates membership and `kInHouse`; leaving never strands anybody. During `OnPostAction` for `EActionLeaveHouse` the leaving person's `GetEnteredHouseID` can still identify the old house. Simulation membership is already clear. Ladder entry is separate. Inside, people route on the open house's interior floor/wall meshes when loaded (`SimSetup::interior_meshes`), or walk straight lines without one. See [open houses](legacy/open-houses.md). |
| Return to base | `ReturnToBase` | Drives, walks or flies to `SimSetup::base`, then leaves the game with its passengers (`Removed` events). Without a base (today: no map gives one) it leaves at once. |
| Delete | `DeleteOwner` | Leaves the game when the action is reached; any object. |
| Animation | `SwitchAnim` | Records the animation name (`Simulation::animation_name`); snapshots carry it with the held equipment and the current action (`ObjectState::animation`, `equipment`, `action`), from which the viewer picks the clip ([legacy/animations.md](legacy/animations.md)). A positive `duration` interrupts for that many seconds. Zero interrupts for one pass of a known shared person clip, including its speed multiplier. For an unknown duration or a plain switch the action records the new name immediately. `kPoseActionClip` marks a temporary clip owned by the current action. The recorded name survives the interruption. `ObjectState::pose` (`PoseState`) adds the other person (target, opponent, leader, led), pose bits (running, led, leading, aiming, kneeling, hostage, panic, police, gangster), the front action's mode, agent and phase, and counters of shots, blows, hits, throws and animation switches, so the client plays each one-shot clip once even when it misses snapshots. |
| Animation | `PlaceInRightHand` | A model shown in a person's right hand (`Person::PlaceObjectInRightHand`; empty takes it away); in `ObjectState::hand_model`. |

### Vehicle doors

- A person getting in or out swings the nearest passenger door (a paramedic team or a patient: the
  rear door), with the other leaves of its `GroupId`: open in 0.25 s, held 0.45 s, shut. It raises no
  script events. **OpenEmery's choice**; not checked against the original.
- Scripts open doors by type or name (`Vehicle::PlayAnimOpenDoor`). The snapshot names each leaf
  `door:<child id>`; hinged doors other than `Special` swing in at most 0.35 s. Script events keep the
  script's time.
- A plain hinge (`Door` with `Type` 0 and `AxisX`/`AxisY`/`AxisZ`, no morph clip, no `Motion`) turns
  by its `OpenAngle`. A side door (Z-hinge) stops at 68 degrees; a rear door or non-vertical hinge
  (trunk/hatch) keeps its angle up to 180 degrees.
- Shutting a vehicle door plays the compat rules' `door_close_sound` (`OpenEmery/compat.toml`);
  empty, it is silent.

People inside a vehicle accept only `LeaveVehicle`, `Wait`, `DeleteOwner` and
`SwitchAnim`; other actions are rejected.

### Move keeps the action

In the original every new order empties the queue, so a player who moves a shooting officer
or a firefighter with a hose stops the shooting or the water (`ACTION_NEWLIST`). OpenEmery keeps
it (`SimSetup::move_keeps_action`, on by default; `src/sim/src/sustained.cpp`):

- **What:** a person's `Shoot`, and `Extinguish` or `Cool` with a hand line (hose or
  extinguisher), that has started. A player's `MoveTo` or `MoveWithHose` with `NewList` (or
  `ReplaceFirst`) takes it out of the queue into `Mover::sustained`; it goes on beside the walk
  (no `AbortAction`), and the person walks at 60% of its speed (`kKeptActionWalk`).
- **Only a player's order keeps it:** `cmd::MoveTo::keep_action` / `MoveWithHose::keep_action` is
  set by the script bridge for the moves of the unit a player's command runs on
  (`script::run_command` sets `set_order_unit`), so `Move` and `MoveWithHose` command scripts need
  no change. A script's own moves (a follow in an arrest, an escape, mission scripts) end a kept
  action, as before. Appended and inserted moves leave the front alone.
- **A kept Shoot** keeps aiming at the target and fires at its rate of fire while walking (the
  queue's `Shoot` fires once). **Kept water** sprays at the target each tick, from the hose or the
  extinguisher, and puts out or cools as standing would.
- **It ends** (an `ActionFinished` of its type and the mission's PostAction/AbortAction): when the
  target is down, put out, cooled long enough or gone (success); when it is out of range (Shoot:
  the range x1.05) or out of reach (water: equipment reach x1.05), hidden, out of sight for more than
  a second (line of sight, Shoot only), or the hose comes off or the extinguisher is empty
  (failure); on any order that is not a walk (`push_action` of another action), a script's move,
  `StopMovement` (Stop), `ClearActions`; when the person is hurt, carried, led, arrested, gives up
  or gets into a vehicle.
- **After the walk** it comes back to the front of the queue and carries on standing, if its
  target is still in range or reach there; otherwise it ends. A hose holder still stops where the
  hose ends: the walk ends there, and the water goes on only if the fire is within reach.
- **Snapshot:** `ObjectState::sustained` is the kept action's type + 1 (0 none, as
  `ObjectState::action`), for the views (an upper-body clip over walking legs).
- **Legacy rule:** `move_keeps_action = false` cancels the action on every move, as the original.

### Equipment and hoses

Chain 4 of [legacy/scripts.md](legacy/scripts.md) (`src/sim/src/equipment.cpp`, script side
`src/script/src/api/equipment.cpp`). Placeholders are marked; answers from play observation go to
[legacy/behaviour.md](legacy/behaviour.md#equipment-and-hoses).

- **Hose reach.** A connected legacy hose reaches an estimated 1,200 world
  units at the default `hand_range` of 450. This estimate uses the scale of
  a gameplay view in Poland Mod. The exact maximum is unknown. A scripted
  approach uses 70% of that reach (840 units) when out of reach, and keeps
  the unit at its current position when already in reach. Changing `hand_range`
  scales both the hose and the handheld extinguisher proportionally.
  Pressure-driven nozzles still calculate their own throw. A person inside an
  open house (`m.house` or inside its footprint) cannot fight fires outside
  that building, and extinguishing moves never enter an open house to fight
  an outside fire.
- **Automatic firefighting.** Idle people with a connected hose or a usable extinguisher
  scan every 0.25 s by default (the same scan interval as combat). They spray the nearest
  visible burning point within hand range from where they stand. An installed legacy
  Extinguish command chooses the action and energy for its target. Without a script
  the engine uses the configured agent and flow. Typed hoses have their own solver.
  They stop when the flames go out, the target leaves reach or sight, or
  the supply runs out. The next scan can pick another fire. Any new order takes precedence,
  including an appended order. Manual extinguishing still includes cooling after knockdown.
  A player's Stop (`ClearActions` or `StopMovement` from a player or a player's command
  script) holds this back until the unit gets another order, a hose or other equipment.
  Idle TLF, FLB and LPF vehicles follow the same rules using cannon range.
  This includes the separate monitor vehicles spawned by mods. An explicitly disabled
  `Extinguish` command blocks automatic use. Other vehicles can target fires while their
  water cannon is switched on. Dry aerials still need their own pump and monitor orders.
  Fire targeting starts enabled. Both `Person::EnableAutoTarget` and `Vehicle::EnableAutoTarget`
  switch fire and weapon targeting. AUBMP and FUBMP use this switch in their hose attachment scripts.
- **What a person holds:** `Mover::equipment`, one legacy `EQUIP_*` value
  (`model::Equipment`; 0 = nothing). `Simulation::equipment()`.
- **Jump pads.** A firefighter within reach of the open house's target checks space at their
  feet for the fully inflated pad. The check ignores the firefighter. A blocked placement leaves
  the pad in hand. Interrupting `putobj03` keeps the pad and reports its equipment ID
  to the mission. After the clip the firefighter can walk away empty-handed.
  The packed model ignores its installer when checking clearance for `blowup`.
  A blocked pad can be recovered before inflation. Moving it breaks its link to the house. The house keeps one pad ID through
  installation, use and packing. `HasJumppad` covers all three phases. `GetJumppadID` returns
  zero when there is no pad. The `Houses for jumppad` counter counts visible houses with a target,
  even when occupied by a pad. `Installed Jumppads` counts visible pad objects independently
  of the house phase. The corresponding script queries test whether each counter is positive.
  A [deployed pad prototype](formats/e4p.md) placed directly on a map or spawned by script
  starts ready for pickup without a house. Changing the prototype updates this status.
  Inflation delays evacuation and prevents pickup. Once inflated, a person with empty hands
  can pick the pad up from less than 70 units beyond the two footprints. The difference in
  placement heights must be strictly less than the sum of both full heights. The pad folds
  (`packup`), then the firefighter bends (`putobj03`), takes the pad and stands up
  (`putobj03_b`). Cancelling before the handoff leaves the pad available. Removing a house
  removes its pad too.
  The server reads clip lengths and speeds from mounted assets. The base lengths in seconds
  are 1.099 for bending, 1.333 for the [readable inflation keys](formats/v3o.md), 2.834 for
  folding and 0.700 for standing. Each phase ends on the first simulation tick at or after
  its duration. The inflation file ends early, so its original playback length is uncertain.
  The simulation uses one object with a model override. Clearance uses the deployed collision
  boxes against map obstacles, pads, people and vehicles. Rounded or tilted obstacles use
  enclosing boxes. Missing heights fall back to the adult clip and deployed model bounds.
- **What an object carries:** `UnitPrototype::carries`, from the prototype's `OF_HAS_*`
  flags ([formats/e4p.md](formats/e4p.md#unit-data-vehicles-people-open-houses)); `carried_equipment()`. `object_flags()` gives the legacy `ObjectFlag` bits: the prototype's,
  overridden by nonzero placement flags for open houses. People inherit the placement's
  blocked bit. `SetObjectFlags` replaces the bits (game only). Script `GetFlags`
  reads those bits and `ToggleFlag` flips each requested bit independently.
  Either `OF_HIDDEN` or an explicit `Hide` hides the actor. Clearing the flag leaves
  the actor hidden until `Show` or a queued reveal clears an explicit hide.
- **Scripted pickup:** An explicit legacy `PushActionGetEquipment` can take a
  missing-flag item from the person themselves (dropped gear) or a nearby
  vehicle (script-managed stock). The source must be visible and placed.
  An inactive named compartment carrying the item still blocks this fallback.
  The single-item, reach and stock checks below still apply. Ordinary orders
  and the items offered in menus do not get this exception.
- **Hydrants:** `UnitPrototype::hydrant` (from the prototype name); in use while a hose is
  on it (`hydrant_in_use()`).
- **Vehicle connectors:** `UnitPrototype::connectors`, the `connector0..N` children of the
  prototype; free or taken by one hose each (`connector_free()`, `free_connector()`,
  `used_connectors()`, `connector_position()`, `connector_stand_point()`).
  A GTF with a hose on it reports `Vehicle::IsInstalled()` even without an Install
  action. This follows the [limited water scripts](water-fixes.md#legacy-fire-engine-tanks)
  and their use of the same query when packing up after the last hose comes off.
- **Hoses:** `Hose {id, holder, source, connector}`, from a hydrant or a vehicle connector
  to the person holding it; ids count up from 1 (the scripts' `GetFirehoseID`). The
  snapshot has a `HoseLine` per hose (holder and source positions, connector and path).
- **Hose path:** `Hose::path`, a point about every 120 units (and at height changes) where
  the holder walked; walking back cuts the loop, and a path longer than `hose_length` is
  pulled towards the straight line. Points keep the level walked on (bridge deck, terrain);
  nothing is recorded while the holder is hidden (indoors). It is for drawing: the length
  rules below use the straight distance.

| Action | Command | What it does |
|---|---|---|
| Take equipment | `GetEquipment` | One `EQUIP_*` bit that the source carries (and has left, `vehicle_stock`); an item with no `OF_HAS_*` flag (emergency case, pistol, rifle) every source gives (BFERF's and KH's `GetEmcase` take the case from their own vehicle, which has no flag for it; **likely** the original does the same, since they work there); the person must stand within the source's half size + 250. Drops any hose it held, then holds the item. |
| Put equipment away | `RemoveEquipment` | Takes the hose off what it is on, holds nothing. A held roadblock is put away in place; only placing it needs a route to a point. |
| Use equipment | `UseEquipment` | A hose connects to a hydrant or the nearest free vehicle connector on the first update after walking. Removal also ignores the duration and requires the same source within 500 units of the worker’s edge (`keep_hose_after_disconnect`). Timed tools such as shears use seconds. |
| Check connector | `CheckFreeConnector` | Fails, and clears the rest of the queue, when the vehicle has no free connector. |
| Walk with the hose | `MoveWithHose` | All three `PushActionMove` overloads queue this action when a person holds a connected hose. Carrying an unconnected hose still queues `Move`. The hose limit below applies to every walk. |
| Cool | `CoolAction` | Walks into reach and sprays: wets non-burning fire places of the target (`FireSystem::cool`) and puts out burning ones. Ends after `cool_seconds`, or (default) on another order, when the target is gone or the water stops. |
| Turn the base | `TurnBase` | Records the heading of a vehicle's turntable (`Mover::base_heading`); not drawn yet. |
| | `SetEquipment`, `ConnectHose`, `DisconnectHose`, `SetObjectFlags` | Game only: set directly. |

- **Placeholders:** every behaviour play observation has not confirmed is one field of
  `SimSetup::hoses` (`HoseRules`), so an answer is a one-line change; each field works both
  ways and `tests/sim/test_equipment.cpp` switches them all:

  | Field | Default | Meaning |
  |---|---|---|
  | `hose_length` | 3000 | World units from the hydrant or connector, straight line (placeholder: unknown). |
  | `hose_stops_walk` | true | At the end of the hose a walking holder stops and its action fails; false: the hose comes off and the walk goes on. |
  | `hose_pull_off` | 1.05 | A standing holder loses the hose when its source (a vehicle driving off, if allowed) is farther than this many hose lengths. |
  | `keep_hose_after_disconnect` | true | After unscrewing, the person still holds the hose; false: holds nothing. |
  | `extinguisher_seconds` | 0 | Seconds an extinguisher sprays before it is empty; 0: never. Taking a new one refills it. |
  | `vehicle_stock` | 0 | Items of each kind one object hands out; 0: unlimited. Items put away are not given back. |
  | `cool_seconds` | 0 | Cooling stops by itself after this long; 0: only on another order. |
  | `enter_vehicle_with_equipment` | true | A person holding equipment gets in and keeps it (project decision); false: cannot get in. Which equipment the original allows is **unknown**. |
  | `vehicle_drives_with_hoses` | false | A vehicle with hoses on its connectors cannot move (play observation); true: it drives and the hoses come off past `hose_pull_off`. |

- A hose also comes off when holder or source leaves the game, or when the holder gets
  into a vehicle.
- **Water:** a person holding a hose that is not connected, or an empty extinguisher,
  delivers no water: `Extinguish` and `Cool` fail. Vehicles and units without equipment
  are not limited here.

### Native vehicle water

[OEWater](modding/openemery-api.md#vehicle-water-and-attack-lines) is opt-in. The
server owns tanks, part reservations, hose routes, operator actions and valves.
Clients receive keyed tanks, port states, line appearance and stream cone in
protocol 31. Match client and server builds. Player-issued script actions are
checked against control of both ends. The authoritative simulation drops the
operator on injury, death, boarding, removal, hidden state, vehicle destruction,
departure from the station on the vehicle or interruption of the action.

Each active pump sends a batch of demands to a dedicated worker. It sees value
copies only. The simulation continues carry and attachment updates, then collects
the result before updating hoses. Water and suppression use the same simulation
step. The worker sleeps without demand. World access, navigation, fire effects
and script events stay on the simulation thread.

At rated flow the engine estimates pressure loss from hose length and bore with
Darcy–Weisbach and a fixed friction factor of 0.025. Elevation consumes head.
The solver limits combined demand to pump capacity and the sum of incoming flow
and drawable storage. A deficit scales each flow by the same fraction and nozzle
pressure by its square. Excess goes to storage up to capacity. The current vehicle
adapter supplies zero incoming flow. A dry vehicle stops delivering. The solver
also accepts continuous intake for later supply connections.

The attack planner estimates reach from pressure, bore and cone. Automatic nozzles
use a 30-degree pattern where practical and concentrate the stream at distance.
An object attack sweeps the active fire points in authored order and reverses at
the ends. An explicit fire point stays targeted. The planner uses the fire
model's thermal dose threshold and smoke extinction. It tries reachable points
inside the available line and falls back to withdrawal when exposed. This is a
gameplay approximation. It does not model water hammer, foam mixing, a municipal
network or a full pump curve.

### Unit data

`SimSetup::units` maps a prototype path (lower case) to a `model::UnitPrototype`: the
legacy vehicle type, the mover class, seats, transport places and doors
([formats/e4p.md](formats/e4p.md), "Unit data"). `codec::legacy::unit_prototypes()` fills
it from the prototypes the map places or spawns and every vehicle of
`Specs/vehicles.xml`, whose `space` / `loadspace` give the seats most squad prototypes
leave at 0. For a vehicle missing from that list, the server uses the free play unit
catalogue's crew and transport capacities. Scripts can still change either capacity.
Without data a vehicle has 4 seats and no transport places.

The selected vehicle's info bar shows crew beside its portrait and transported people
(patients or suspects) on the right. Empty seats remain visible up to each live capacity,
with a maximum of 12 per grid. Hover over an occupant for their name. Left-click a crew
portrait to have that person get out. A person they are carrying comes out with them.
Other transported people, including an officer's detainees, remain aboard.
The [server checks the request](multiplayer.md#messages). The casualty or repair
display temporarily replaces the right grid when active.

A typed vehicle with an explicit zero and no catalogue seats stays at zero
([prototype rules](formats/e4p.md)). The isolated BFERF siren test gives the
police van one driver seat with `SetMaxPassengers` before boarding.
`Simulation::door_point()` and `approach_point()` give where a unit stands to use a door
or reach an object; `Actor::GetTargetPoint` uses them.

### Control

Each object has an owner and a commandable flag. The game itself
(`kSystemPlayer`: scripts, AI, the map) may command anything. A player may command
commandable objects; with `ControlPolicy::Owner` (the original's rule) only those
it owns. Refused commands become `CommandRejected` events. `Spawn`, `Remove`,
`SetOwner` and `SetCommandable` are for the game only.

### Players

Selection (`SetSelected`), control groups (`SetGroup`) and the camera (`SetCamera`,
`ReportCamera`) are kept per `PlayerId`; `write_player` fills those parts of a snapshot.
Scripts that ask about "the selection" get that of `script_player()`, which the server sets
around each call. The world indexes only selected objects, with a bit per player, and
drops entries on last deselection or removal. Script lists retain world slot order and
snapshots use object ID order. `may_command(player, object)` is the control policy alone (orders through
command scripts). A raw player command also needs `kCommandable`. The legacy
`IsCommandable()` query defaults to true for squad people and squad vehicles.
`SetCommandable` overrides this in either direction. A separate flag records
that explicit choice so a disabled squad unit stays disabled. Ownership alone
does not make a civilian commandable.
A vehicle a script made uncommandable is also not selectable by players
(`selectable_by`, `kNotSelectable` in snapshots) and drops out of their selections:
BFERF's `BehandelnRTW` does this to an ambulance while it treats a patient. Scripts may
still select it, and publicly inspectable controls (`kPublicSelection`) are unaffected.
Persons stay selectable.
In multiplayer, [placed controls](multiplayer.md#placed-controls) start with
the host as owner. `kPublicSelection` allows other players to inspect them
until the first explicit `SetOwner`. It grants no orders.

### Commands of an object

Every object has a list of commands (`World::commands`, `ObjectCommand`): the names of
the command scripts it offers, each enabled or not, and pure flags that no script
declares (BFERF marks objects with `DummyIsLocked`, `DummyHasWarningLights` and
similar). The legacy `GameObject::AssignCommand`, `RemoveCommand`, `EnableCommand` and
`DisableAllCommands` become the commands `AssignCommand`, `RemoveCommand`,
`EnableCommand` and `DisableAllCommands` (game only); `HasCommand` and
`IsCommandEnabled` read the list. `Actor::SetUserData` / `GetUserData` store a free
integer per object through `SetUserData` (game only, default 0). Virtual objects keep
the same integer in the native data store under an area owner. It lasts for the game
and survives creating new script handles for the area. Fire children store independent
integers under `oe.fire_user_data.<child index>` on their parent object. Setting zero
removes the key and deleting the parent releases all its flags. Every world object also has a
bounding radius and a ground (XY) radius (`World::radius`, `radius_xy`): from its map
bounds, else a vehicle's length and width, 20 for a person, 0 otherwise
(`Actor::GetBoundingRadius*`). Names compare without ASCII case, like every command
name ([legacy/scripts.md](legacy/scripts.md#in-short)). Assigning a command the object
has already changes nothing (it stays disabled if it was); enabling a command it lacks
does nothing. A placed object starts with its saved `cmds` list, which can be
empty. A newly spawned object starts with the prototype's `<commands>` list
(`SimSetup::units`). Active children can grant further commands in either case.

## Script data

`World::data()` (`oe/sim/data.hpp`) is a typed key-value store for mod scripts
(`namespace OEData`, [modding/openemery-api.md](modding/openemery-api.md)): int, float,
bool, string, vector or object reference under a key such as `bferf.fms`. Every value has an
owner (`DataOwner`):

| Scope | Id | Holds | Gone when |
|---|---|---|---|
| `Object` | `ObjectId` | values of one object | the object is deleted |
| `Global` | 0 | one set for the whole game | the game ends |
| `Player` | `PlayerId` 1..63 | one set per player | the game ends, or the number goes to somebody else |
| `Profile` | 1-based mod | values a mod keeps between games (`OEProfile`, "Economy and profile") | never replicated; saved to the host's files |
| `Area` | 1-based virtual object index | the area's `Actor::SetUserData` integer under `oe.user_data` | the game ends or the script sets it to 0 |

Scripts write with `SetData`, `RemoveData`, `AddData` and `SetDataPrivate` (the game only,
applied at once) and read the store directly. Keys compare byte by byte (case counts). The
same key under two owners is two values.

**Lifetime rule.** Data bound to an object dies with it: any removal of the object
(`Remove`, a `DeleteOwner` or `ReturnToBase` action, traffic retiring, a passenger going
with its vehicle) drops every value (`World::remove`). A prototype swap
(`ChangePrototype`) keeps them, because mods swap prototypes to change looks, not
identity. A stored object reference keeps the id: ids are never reused, so it reads as
"none" once the object is gone. Tags and timers follow the same rule, and so will
subscriptions ([script-extensions-plan.md](script-extensions-plan.md)).

**Missing keys are not logged.** Reading a key that was never set is how scripts test for a
first run (KH's `kh.gameloop.timer`), so the default is returned silently. With
`OE_VIEWER_VERBOSE` set (`LegacyScriptHost::Options::log_missing_data_keys`) the host notes each
missing key once per run; a key holding a value of another type is always reported, once.

A player's values stay when the player leaves (`Simulation::remove_player`), for a rejoin;
who gets which number is the server's business ([multiplayer.md](multiplayer.md)
"Players"). A script may write a player's values before anybody has that number.

**Which player a script means.** `OEData::GetLocalPlayer()` is `Simulation::script_player()`,
the player whose order or command question is being answered, and the host (1) for the
game's own scripts: timers, missions, and actions that run after the order has returned.

**Limits** (a write beyond one changes nothing; the command is rejected, and the script
API reports it once in the script's messages): 128 keys on an object, 4096 global keys, 512
keys of a player, keys of 1 to 128 bytes, 4096 different key names and 100,000 values per
world, strings up to 4096 bytes, numbers must be finite.

**Storage.** Per owner a small vector of values sorted by key id; key names are interned
and kept for the world's life, string values are counted and freed with their last use.
A read allocates nothing; a write allocates when the key is new to the owner or the
string new to the world. Because names are never freed, a mod that builds keys from an
ever-growing number (`mymod.call.1`, `.2`, …) runs out of them; numbered slots that are
used again do not.

**Replication.** `Snapshot::data` is a `DataView`: the values of every owner without the keys
marked server-only, rebuilt only in a tick that changed something (that rebuild copies every
value: measure it before mods keep thousands of fast-changing ones). See
[multiplayer.md](multiplayer.md) "Replication".

## Tags

`World::tags()` (`oe/sim/tags.hpp`, `namespace OETags`) holds the names mods put on objects:
per object a small vector of tag ids sorted by id, and per tag a dense set of objects, each
entry knowing its place in the set, so adding and removing are O(1) and listing a tag's
objects costs only those (scripts get them sorted by id, so the order does not depend on the
history). A tag's id is its name's key id in the script data's table, so a name is kept once;
names are never freed. Scripts write with `AddTag` and `RemoveTag` (the game only, applied at
once) and read directly.

Tags die with their object and survive `ChangePrototype`, like script data. Limits: 32 per
object, 100,000 per world, 1 to 128 bytes without commas or blanks at the ends.
`Snapshot::tags` is a `TagView`: (object, tag) pairs sorted, without the tags whose name is
server-only, rebuilt only after a change (that rebuild sorts the tagged objects).

Tags come from scripts only for now. Tags in prototype and map data (sidecar files) come
with the editor's native format (`editor-plan.md`).

## Timers

`World::timers()` (`oe/sim/timers.hpp`, `namespace OETimer`) calls scripts back later. A timer
holds the script's number and a callback name (the simulation hands both back and knows
nothing more), an optional owner object, a user number, the tick it is due and, if it
repeats, its interval. Scripts write with `StartTimer`, `CancelTimer`, `CancelObjectTimers`
and `SetTimerPaused` (the game only, applied at once).

**Time** is the tick count: a paused game (speed 0) does not tick, and a faster one ticks more
often, so timers follow both. Seconds are rounded up to whole ticks (0.05 s), at least one.

**Order.** `tick()` applies the queued commands, then runs the due timers, then everything
else, so a timer of n ticks runs after n simulated ticks and what its callback changes counts
at once. Running timers are kept sorted by (due tick, id); ids grow with every start and are
never used again. The due ones are picked before the first call: a callback may cancel or
pause a later one (it is skipped), and what it starts waits for a later tick. A one-shot
timer is removed, and a repeating one moved on, before its call; a repeating one runs at most
once a tick.

A timer dies with its owner (`World::remove`) and survives `ChangePrototype`. Paused, it keeps
the ticks it had left.

**Callbacks** are `void F(GameObject* owner, int timer, int user)`, a function or
`Object::Method` of the calling script, checked when the timer is started. The script host
takes the calls (`Simulation::set_timer_handler`), so only the server, which has the scripts,
runs them. A timer whose script was unloaded is cancelled when due.

**Limits:** 4096 per world, 2048 per script, 1 to 128 bytes of callback name, 0 to a million
seconds. At most 256 run in a tick (`kMaxTimersFiredPerTick`); the rest run first in the next
one, and the first time that happens the host says so.

**Views.** Clients run no timers. `Snapshot::timers` (`TimerView`) is for the debug HUD: the
128 timers with the lowest ids and the total.

## Events

Script event bus (`events.hpp`, `OEEvent` in [modding/openemery-api.md](modding/openemery-api.md)):
`World::events()` (`EventBus`) holds subscriptions (`SubscribeEvent`, `UnsubscribeEvent`) and
the event queue (`RaiseEvent` and engine events).

- **Dispatch:** events are queued during the tick and dispatched at one fixed point at the end
  of `Simulation::tick()` (after all systems and `++tick_`, before `write_snapshot()`), in
  raise order; matching subscriptions run in subscription id order.
- **Handler-raised events:** `Raise` inside a handler queues for the next tick with
  `depth = current_depth + 1` and stops at `kMaxEventDepth` (8) with one warning.
- **Area events:** `EnteredArea` and `LeftArea` for virtual objects are computed from the
  spatial index (`SpatialIndex`) only when at least one subscription exists for them.
- **Lifetime:** a subscription bound to a `filter_object` dies with it (`World::remove`) and
  survives `ChangePrototype`. Unsubscribing inside a handler takes effect immediately for
  remaining handlers.
- **Limits:** 4096 subscriptions per world, 2048 per script, 1024 events dispatched per tick
  (`kMaxEventsPerTick`; overflow waits for the next tick).
- **Views:** handlers run on the server only. `Snapshot::script_events` (`EventView`) sends
  the first 128 subscriptions and last 32 recent events for the debug HUD.

## Hooks

`hooks.hpp`, `src/sim/src/hooks.cpp`, `OEHook` in
[modding/openemery-api.md](modding/openemery-api.md) "Hooks" (D-184). An event tells after the
tick; a hook is asked at the decision, on the simulation thread.

- **Registrations** (`HookTable`, changed by `cmd::SetHook` and `cmd::ClearHook`): up to 32 per
  hook, asked in order of setting. `Simulation::set_hook_handler` makes the call; the simulation
  does not know the script library.
- **Where:** `Damage`, `Injure` and `Ignite` are gates that `PersonSystem` and `FireSystem` hold
  only while such a hook is set (`refresh_hook_gates`); `Arrest` in `arrest_step`; `AutoAttack`
  in `auto_combat`, `police_respond`, return fire, `engage` (gangsters) and resisting or fighting
  back; `Order` in `script::run_command` and the server's plain moves and disembarking.
- **What is not asked:** everything a command changes while it is applied (`hook_mute_`). The
  later effects of an ordered action are the engine's decisions and are asked.
- **While a script runs** (`in_hook()`), `execute()` applies only what the bridge lets through
  and leaves the event queues and the fire events alone.
- **Continuous losses** are asked once a second per object and cause (`HookTable::memory`), a
  denied attack or ignition likewise. The memory dies with the object.
- **Failures:** `kMaxHookFailures` (3) in a row remove the registration.
- **Views:** hooks run on the server only; nothing about them is replicated.

## Damage events and players

`Damaged` (D-175). The place that takes health or energy notes `event::DamageDone` (`damage_event.hpp`:
object, attacker, amount lost, `DamageCause`, hit zone, point) into the same list as the other sim events,
only while somebody subscribes to `Damaged` (`Simulation::refresh_damage_report`). Who does the damage
is set around the call (`PersonSystem::damage_source`, `FireSystem::damage_source`). The fire system also
remembers what last took life from a person, so the health lost in `PersonSystem::update` has a cause.
`queue_sim_events` turns a discrete note into one `Damaged`, and adds continuous ones (heat, smoke, shock,
contamination, a burning vehicle) per object, told a second after the first part or earlier when the object
is injured, destroyed, dies or is removed. `DamageDone` is left out of snapshots. The other new engine events
are read from the sim events that already existed, and built only if somebody listens.

The player list is simulation state, changed only by `cmd::JoinPlayer` and `cmd::LeavePlayer` (system only),
which `GameServer` executes when a client joins or is dropped. It is not replicated: only scripts read it.

## Script interface

`System::Sleep` interprets the argument as milliseconds. Zero yields,
negative values are ignored and positive waits share a budget of one
tick, capped at 50 ms, to keep a synchronous script from blocking the
server indefinitely. Without a simulation the cap applies per call.
Use timers for gameplay delays.

**HTML pages of mods** (`OEUI::Document`, [modding/html-ui.md](modding/html-ui.md), D-188) are script elements of the
kind `Document`. `ScriptUiTable` (`ui_documents.cpp`) keeps their rows (`model::UiRow`; plain values are row 0 of the
table `""`) and notes (`model::UiNote`: an event, or the answer to an action; dropped after 5 s). A player's view holds
only the rows and notes of its own pages. `cmd::UiAction` is the one command a page causes: the server checks that
the player has the page and that the script offers the action, limits it to 30 a second, and runs the callback.

**Areas changed at run time.** `Actor::SetVirtualObjectTerrain(type)` repaints a virtual
object's grid cells; a type that restricts nobody puts the ground and streets back (other
areas overlapping it are not repainted). Road traffic without an owner stops before cells a script
closed to `Traffic` (`TLRed`, `Barricade`) and before the map's own `TLRed` areas.
A running mission receives `OnCheckMoveCollision` once when a vehicle reaches a
closed area. The engine matches the painted grid cell to the virtual object and
delivers the callback after stepping the movers so scripts can safely issue commands.
Montana uses this to start a three-second stop, check for crossing traffic and open
the lane. Calling it every tick would restart the wait. `MCC_IGNORE_CONTINUE`
lets this vehicle through while the area stays closed for others.

**Legacy clock speed, terrain and placement.** `Game::SetTimeSpeed(n)` sets how many clock
seconds pass per simulated second (**likely**). `Actor::SetTerrain` changes a mover's
`MoverClass`. `GameObject::SetPlacement` is remembered and applied when a script next moves the
object (otherwise the prototype's `Placement` applies): onto the floor if below it or within
200 units above it, tilted with the slope except for axis-aligned and persons (**likely**).
`Actor::GetBoundingRadius` and `GetBoundingRadiusXY` also report the radius of a virtual object
from its polygon centre.

**A mod's own dialogs** (legacy `GameDialog`) replicate their file path and up to 512
element overrides per dialog. `Load` resets the overrides. `Show`, `StaticText_SetText`
and `Togglebutton_SetValue` change visibility, text and checked state. Scripts can read
the initial or changed text and the current toggle value. The client draws the layout and
sends the clicked element's index. The server checks the button and its ancestors for
visibility and flips a toggle before calling the mission's
`OnClickedElement(dialog id, element id)`. This lets a dialog menu clear
other choices in the same group. The client treats literal `\n` in text overrides
as line breaks, preserving the original string for script reads. Button sounds and
text edits remain open.

The navigator starts expanded. The client reports its collapsed state independently
of script visibility so a script can hide and restore it in photo mode. This matters
for Montana 2.5, which checks `IsNavigatorWindowOpen` once at startup, sometimes
before the first client report. Its dispatch dialog has a box that extends below
the screen. The client clamps the visible controls inside such a box so empty
padding does not shift the service buttons away from the navigator.

`ScriptInterface::HideInterface()` hides the HUD and its markers.
`ResumeFromHideInterface()` or `ShowBriefing()` brings them back.
While the HUD is hidden, the map keeps receiving clicks, drags and camera
controls, including edge scrolling. Scripts that call `GetMousePos` still receive
the pointer position. `HideMouseCursor(true)` separately hides the pointer and
stops edge scrolling. Movies, cutscenes, notices and both tutorial overlays
still block world input while the HUD is hidden.

Panels, buttons, lists and bars that scripts make (`namespace OEUI`,
[modding/openemery-api.md](modding/openemery-api.md)). `ScriptUiTable` (`oe/sim/script_ui.hpp`)
in the `World` holds them as trees; an element is a `model::Widget` (format-free, no layout)
plus its owner player, owner object, calling script, callback and `user` number.

- **Writes** are commands: `CreateWidget`, `SetWidget` (one property), `SetWidgetItem` (rows),
  `DestroyWidget` (a tree, or everything of a script), all only for the game. The new id is
  `next_id()` from before the command. A player sends only `UiInput`.
- **`UiInput`** is applied if the player sees the element and it and everything around it is
  visible and enabled; it ticks the box or picks the row and queues a `WidgetInput`. After the
  tick's commands, **also while paused**, `run_ui_inputs` raises `UIClicked` / `UIChanged`
  (with the clicking player) and calls the host's `UiHandler`, which runs the callback with
  `script_player()` set to that player. A script that is no longer loaded has its elements
  removed then.
- **Lifetime:** a panel bound to an object goes with it (`World::remove`); a player's panels
  are kept when they leave and dropped when the number is given away (`clear_player_data`).
- **Views:** `view(player)` is the player's and everybody's elements, sorted by id (parents
  first), the same object until something changes. It is `Snapshot::script_ui`, replicated in
  the player part of `State`.
- **Drawing** is the client's: `ui::ScriptUi` ([`src/ui`](../src/ui/include/oe/ui/script_ui.hpp))
  lays the trees out in the 1024 x 768 layout, draws them with the HUD's fonts, command icons
  and tick box pictures, takes the mouse over its panels and returns the clicks, which the
  viewer sends as `UiInput`.

- **Places:** `WidgetKind::WorldLabel` is a second kind of root: it hangs on an object
  (`target`, the widget's object, so it dies with it) or stands at `at_x/y/z`, and is clickable
  if it has a callback (the view sets `checked`). Anchors `Fullscreen`, `CommandBar`, `InfoBar`
  are places of the HUD. A button with `toggles` (`CreateWidget::toggles`, a panel) is a tab:
  a click shows or hides the panel and the view draws it pressed while the panel is shown. A
  click on a full-screen panel is its X: it hides. `WidgetProperty::Pause` marks a panel;
  `ScriptUiTable::wants_pause(player)` is true while one is shown. The server (`tick`) sends
  `cmd::SetMenuPause` when exactly one player is joined and that changes; with it set the sim
  ticks like `game_speed 0` (commands and UI still apply). Replicated with the widgets
  (protocol 12).

**Parts of the new interface** (`OEUI::ShowPart`, `SetGroupCount`, `ResetParts`) are `cmd::SetInterface`,
for the game only. `ScriptUiTable` keeps everybody's `model::InterfaceParts` and the players' own; a
first change starts from `SimSetup::interface_parts` (the mods' `[interface]`). A player's are
`Snapshot::interface_parts`, empty while no script set them: the client then uses `mod.toml`'s. They
stay when a player leaves and come back with the full state.

## Refusals reach scripts

A script's command that the simulation refuses leaves a reason (`Simulation::take_rejection`), and
the `OE*` setters return `false` from it (`bridge::try_execute`). `WaterOrder` and `AerialOrder`
functions return whether they did anything; `OEData`, `OETags`, arrest and crowd commands report
their refusals the same way. `OE::HasFeature` reads the generated function table (D-183).
- **Text fields, markers, keys** (D-181): `WidgetKind::TextInput` is edited by the client
  (`ui::TextEdit`); only the committed line is sent, as `UiInput` with `UiInputKind::Text`, and
  `ScriptUiTable::input` checks it. `WidgetKind::MapMarker` is a root that `ui::Hud` draws on
  the minimap. Key bindings (`OEInput`, `key_bindings.cpp`) live in `ScriptUiTable` and travel in
  `ScriptUiView::keys`, so they survive a mission change with the elements. A client sends
  `cmd::KeyPress{action}` only; the sim allows 10 a second for each player, raises `KeyAction` and
  queues the callback like a click. Key names and the reserved keys are `model/key_binding.hpp`.

## Compatibility rules

What the original engine knows by name and the game's files do not say: `model::CompatRules`
(`oe/model/compat.hpp`), in `SimSetup::compat`. No such name belongs in C++ (D-153).

- **Ours** is `data/engine/OpenEmery/compat.toml`, built into the program
  (`codec::native::built_in_compat`), so a server needs no engine data folder. A test that
  builds a `SimSetup` by hand starts with empty rules; set them from `built_in_compat()` if
  they matter.
- **A mod's** `OpenEmery/compat.toml` lies over it key by key (`server::load_compat`, every
  mounted copy, lowest first): each value, each entry of `[default_transports]` and
  `[max_open_events]`, each list of `[lists]` and each field of `[squad]` it sets replaces
  that one; its `[[collapse]]` entries replace all collapses; the rest stays. A value of the
  wrong type is left out with a warning, a file of bad TOML is skipped with one.
- **Keys:**

| Key | What |
|---|---|
| `bridge_segment`, `_length`, `_height` | The floating section of a laid bridge ("Water and air"). A mod that names a segment and no length keeps ours; with a length of 0 the server takes its model's |
| `door_close_sound` | "Vehicle doors" |
| `deployed_jumppad` | Prototype placed at an open house's jump pad target |
| `[default_transports]` | Transport places by vehicle type where the prototype and the seat table give none |
| `[max_open_events]` | "Freeplay", call variety |
| `[lists]` `diver_markers` | If scripts declare any of these commands, a diver needs one of the declared markers to leave a boat individually. An empty list requires only `Dive`. |
| `[lists]` `trailer_launch` | Launch command, trailer child suffix and boat child suffix in that order. Use lowercase suffixes. An empty list disables the [empty trailer check](boat-launch.md#fuchsburg). |
| `[lists]` `campaign_sirens`, `campaign_voice_banks` | Dispatch sirens and order replies of a campaign mission |
| `[lists]` `dialog_click_<dialog ID>` | Map path without a device, replacement dialog ID for `OnClickedElement`, then the button IDs to redirect. IDs match exactly. The server still checks visibility and updates toggles on the original dialog. An empty list disables the rule. See [Stuttgart](legacy/scripts.md#stuttgart-incident-buttons). |
| `[lists]` `game_string_aliases` | Triples of map path without a device, missing string ID and full string ID. Real IDs take precedence. An empty list disables the aliases. See [Stuttgart response speeds](legacy/scripts.md#stuttgart-response-speeds). |
| `[lists]` `house_prototype_folders` | Folders under `Prototypes/` whose objects are houses (client only: their windows may reflect in the photographic scene style) |
| `[lists]` `person_<type>_prototypes`, `_commands`, `rail_vehicle_folders` | Person types; vehicles on rails |
| `[squad]` | The `--squad` units where the mod has none that fit |
| `[[collapse]]` | A collapse a mission starts with: the pieces named `debris` (prototype holding `debris_prototype`) are thrown at the person `victim`, those holding `at_trigger_prototype` at the object `trigger`, which catches fire. Only if `trigger`'s prototype holds `trigger_prototype`. Base mission 1's church |

## Mod settings

`oeconfig.toml` of mods (`namespace OEConfig`, [modding/openemery-api.md](modding/openemery-api.md)).

- **Load:** before any script, the server reads the file of **every** mounted folder
  (`Vfs::read_layers`, not the topmost copy) with `codec::native::read_mod_config`, applies the
  values saved in `ServerOptions::config_dir` (`<mod>.toml`; the viewer: `<preferences>/mods/`)
  and declares them (`Simulation::declare_config`, loaded content like the map). The loading and
  saving are public: `oe/server/mod_config.hpp`.
- **Locked while a game runs:** nothing changes a value after that; there is no command for it.
- **State:** `ConfigTable` (`oe/sim/mod_config.hpp`) in the `World`; `Snapshot::config`, the
  whole list, in the shared part of `State`, so clients see the host's values.
- **Options menu:** `ui::OptionsMenu` (`oe/ui/options_menu.hpp`) adds a "Mods" tab to the
  original's `UI/Game/MainMenu/Options/optionsmenu.xml` (read from the player's game), built from
  its own pieces, one mod per page of six settings. `oe-viewer --options` shows it before the map
  loads (OK saves); F10 shows it locked in the game. The main menu will reuse it.

## Weather

`Simulation::current_weather()` (`oe/sim/weather.hpp`, D-120, stage 0b of [graphics-plan.md](graphics-plan.md))
is the weather of the game: **rain, snow, storm** (intensities 0 to 1) and **wind** (a velocity on
the ground in m/s), and what they leave on the ground. It is simulation state, so every client sees
the same and the fire model reads it ([fire.md](fire.md) "Rain"). In free play the mode's
`Specs/fp_params_*.xml` can drive it. The named climate state (`Simulation::weather()`,
`cmd::SetWeather`) supplies rain and storm targets and a blend time. Fog intensity and colour
blend over the same interval. The legacy storm speed is not a wind vector.

**Values.** Each value has a current number and a target; `cmd::SetWeatherTarget{channels, values,
seconds}` sets the target of the channels named (`kWeatherRain`, `Snow`, `Storm`, `Wind`) and the
value moves there in a straight line over `seconds` (0: at once). Wind blends as a vector, so
turning it passes through calm. Game only (a client's command is refused), values must be numbers
and are clamped (0..1; wind at most 60 m/s). Without a climate there is no automatic cycle.
Scripts (`OEWeather`, [openemery-api.md](modding/openemery-api.md)) and the debug panel
Sim/Weather can override channels. Repeating the same state on the schedule does not undo an
override. A new named state takes control of rain and storm again; wind stays independent.
The host's **Clear** preset also sends `cmd::SetAtmosphere{}` to clear free play fog and hail
immediately, and resets the viewer's fog light amount. It does not cancel scripted events
(a free play hailstorm goes on until its time is up) or prevent the next climate transition. Map distance haze is a separate rendering setting.

**Start values** come from the map's `model::MapEnvironment` (`rain`, `snow`, `storm_intensity`);
a legacy `.e4m` has the defaults. The initial climate leaves nonzero map precipitation and storm
values and any channels set by startup scripts alone. Wind starts calm.

**Climate sounds.** A state can specify two looping sounds (`sound`, `sound2`). Shared clips
continue through a transition; the others crossfade. The first climate state still starts
those loops when `OnLoad` or the map already owns rain or storm, as long as climate still
owns the other channel. A manual rain or storm override stops
these loops, as does ending free play. Non-positional loops under `Audio/Ambient/` use the
ambience volume control. Map sound polygons have their own mixer.

**Wind is the fire model's wind.** The weather passes its current wind to the fire model each tick
it changes; the older `cmd::SetWind` (fire panel, `oe-sim --wind`) now sets the weather's wind at
once, so there is one wind and `Snapshot::wind_*` shows it.

**Ground.** Two grids of square cells over the terrain, `wetness` and `snow cover`, each 0 to 1:

| Rule | Value (`WeatherParams`, `SimSetup::weather`) |
|---|---|
| Cell size | 500 units = 8 m (`cell_units`); a 524 m map has 66 x 66 = 4,356 cells; a map of more than 65,536 cells gets cells twice as large until it fits (`max_cells`). 8 m is a street's width: fine enough for a hose's splash and for the road a wet look needs, small enough to update whole every second and to send as a delta. |
| Update | one slice of the grid per tick, every cell once per second (`update_seconds`); no allocation in the tick |
| Rain wets | heavy rain soaks dry ground in 120 s (`rain_wet_seconds`), lighter rain proportionally slower; rain keeps the ground wet up to `min(1, 0.5 + rain)` (`rain_wet_base`) |
| Drying | with no rain wet ground dries completely in 900 s (`dry_seconds`) |
| Snow builds | heavy snow covers bare ground in 300 s (`snow_build_seconds`) |
| Snow melts | there is no temperature: cover melts while the snowfall is below 0.05 (`snow_melt_below`), away in 1200 s (`snow_melt_seconds`), 7 times faster in full rain (`snow_melt_rain`) |
| Firefighting water | every hose, extinguisher and cannon jet that carries water or foam (`AgentParams::cools`), and an air drop, wets the cells within 200 units (`splash_radius`) of where it lands; 300 litres wet one cell completely (`water_wet_litres`). It dries like rain |
| Clients' copy | renewed every 2 s, and only if a byte changed (`view_seconds`) |
| Vehicle roofs | see "Snow on vehicles" below |

The fire model asks `Weather::wetness_at(x, y)` (the cell under the point) for what stands in the
open; `Weather::wet_possible()` is false on a dry day, so the fire model does nothing extra.

**Clients.** `Snapshot::weather_now`, `weather_target` and `weather_grids` (`WeatherGrids`: one
byte per cell, `wetness_at` and `snow_at` interpolate). The viewer's ground shader reads the grids per
pixel from a small texture (`--wet` and `--snow-cover` replace them, [presentation.md](presentation.md)
"Weather on surfaces"); the fog's mist still reads the cell under the camera. See [multiplayer.md](multiplayer.md) "Replication".

**Snow on vehicles.** Every vehicle carries a roof-snow value 0 to 1 (`VehicleSnowState`, kept in the
simulation by object id, looked at every 0.5 s: `update_vehicle_snow`). It **grows** while the
vehicle has stood still (speed below `vehicle_still_speed` = 10 units/s, an airborne unit is never
still) for `vehicle_still_seconds` (20 s) and it snows (above `snow_melt_below`): a bare roof is full
in 150 s of heavy snow (`vehicle_snow_seconds`), proportionally slower in light snow. It **melts**
when the vehicle drives (a full roof in `vehicle_melt_distance` = 6,250 units, 100 m, so speed times
time), in 10 s when the vehicle burns (`vehicle_burn_seconds`), and, once it no longer snows, as the
ground's snow does (`snow_melt_seconds`, faster in rain). Defaults sit in `WeatherParams`. It does
not read the ground's cover. The snapshot lists vehicles that carry some
(`Snapshot::vehicle_snow`, `VehicleSnow{id, amount}` in 255 steps, sorted by id; protocol 15); the
view whitens the vehicle's up-facing surfaces only ([presentation.md](presentation.md) "Weather on
surfaces"). Nothing else in the simulation reads it. Props and people get no snow.

**Check:** `oe-sim fire-line --rain 1 ...` runs a fire scenario in rain; tests in `tests/sim/test_weather.cpp`
(also the vehicle snow) and `tests/net/test_net.cpp`.

## Script looks

`cmd::SetLook` (the game and its scripts only; `OELook`, [modding/look.md](modding/look.md#scripts))
holds a light or colour setting. The simulation keeps one `model::LookOverride` per setting (value and
weight, each from one state to another over a span of sim time) and replicates the list in the
snapshot; it reads none of them. Clients blend them over their own look files at the snapshot's time,
so a late joiner sees the same and a paused game holds the fade.

## Hose shape, pressure and collisions

`src/sim/src/hose.cpp`, `hose.hpp`; for modders `OEHose` in [openemery-api.md](modding/openemery-api.md#oehose-shape-pressure-and-points-of-hoses)
and the `hose.*` rules. All of it is off by default: a hose then works as in "Equipment and hoses".

- **Data.** `Hose::path` holds the points, `Hose::segments` one piece more. `HoseTuning` is the rules with the hose's own
  settings laid over them (`tune_hose`). `cmd::HoseOrder` makes every change; only the game may send it.
- **Points** come from the holder's walk (`lay_hose`), from scripts (`Hose::manual`) or from collisions (`HoseSegment::corner`). Corners
  are thrown away and found again whenever the piece they belong to is laid again.
- **Collisions** use the static obstacles of the map and a set of the standing vehicles, looked at every 10 ticks. Points inside an
  obstacle go out over its nearest side; a way through one goes round it by the shorter side.
- **Pressure** runs from the source along the pieces: height, Darcy-Weisbach friction from the nozzle's flow, valves, losses and kinks.
  Water fills the hose at `fill_speed`. What the pieces lose is taken from the native water network's nozzle too (`WaterDemand::loss`).
- **Surge** (`surge_hose`, with `pressure`). `HoseSegment::surge` is 1 while water runs into a piece, then falls to 0 in `surge_seconds`. Times
  `surge_straighten` and the pressure (full at 8 bar) it diffuses the points like heat, so tight bends go first and nothing folds; the rate
  does not depend on the spacing of the points. The slack is taken up: the hose gets shorter. Moved points go through collisions in the next tick.
  `surge_jerk` goes to the clients as the piece's sway, which draws the whip and eases the points between ticks.
- **A valve or a loss** belongs to the beginning of its piece: a cut leaves it on the first part, a removed point hands it to the next piece.
- **Loose hoses** have two `HoseEnd`s in place of source and holder.

**Cost.** A hose is laid, collided and measured again only if a point, setting or end changed or a vehicle came to stand on it or left; while its
holder walks, only from the last settled point on. Pressure stops being worked out once it stands still. `Hose::version` counts what clients
see: `write_hoses` shares its list between snapshots while no version or end changes, and the network sends only the points and pieces between
the unchanged beginning and end of a hose. Numbers: [performance.md](performance.md) "Hoses".

## Script effects

`OEEffect` (effects.hpp, effects.cpp; D-179) keeps at most `kMaxEffects` (256) effects: kind (smoke,
steam, dust, sparks, flames, light), a world point or an object with an offset in its frame, colour,
size, strength and end time. Commands `PlaceEffect`, `ChangeEffect`, `StopEffect`, the game only.
An effect ends with its time (simulated seconds; 0 or less: never) or when its object is removed; no
tick step is needed. `Snapshot::effects` holds those to draw (not on hidden or unplaced objects),
replicated by id, only the changed ones. The viewer places attached ones on the object as drawn
(`SimFire::add_placed`) and draws all of them with the fire's particle and light system.

`PushActionEmitParticles(name, seconds)` waits that long and keeps a small dust effect in front of the
person (`Simulation::keep_work_dust`), as BFERF's absorbent and brush do; the clip set before it goes on
playing. Only the emitter `cardust01` is known; other names wait without an effect.

A script that changes the prototype of a unit the map placed is replicated: the unit joins
`Snapshot::spawned` and clients draw the new model. Static scenery is not covered yet.

## Particle objects

A prototype with `isparticle` draws an effect of `Emitters/` (its `ModelName`) instead of a model:
contamination clouds, fountains. Maps and scripts place them, and other prototypes attach them as
children (a leaking barrel). They run from the start: missions 4, 11, 13, 15, 17 and 19 stop theirs
first and start them later. `StartParticleEffect` and `StopParticleEffect` send `SwitchParticles`;
`Snapshot::particle_switches` holds only the switched ones. Map objects matching `quiet_particles`
in compat.toml begin stopped. Lowercase entries match a name prefix, or both ends of a name with
one `*` between them. This keeps FUBMP's incident templates quiet while scripts can start their
copies. Attached effects follow the switches of every attachment in the chain. Smoke children
listed in `fire_signal_children` also require a fire on their owner
([particle prototypes](formats/emitters.md#particle-prototypes)). The
[viewer](presentation.md#contamination) skips hidden objects. The other particle calls (`Pause`, `Resume`,
strength, direction, speed, size, `HasParticleEffectEnded`) are still stubs.

## Casualties

What the legacy `Person` health and injury calls and `PushActionHeal`, `PushActionLift`,
`PushActionUnloadPerson` become (`src/script/src/api/persons.cpp`;
[legacy/scripts.md](legacy/scripts.md), chain 3). The values and their defaults come from
the [editor manual](legacy/editor-manual.md#people-prototype-and-instance-traits) and the
map's person records ([formats/e4m.md](formats/e4m.md), "Person traits"); how they change
over time is OpenEmery's reading of the scripts. What the original does where the scripts
do not show it is in [legacy/behaviour.md](legacy/behaviour.md), "Units and casualties".

`Person::Heal(amount)` sends `HealPerson` for one immediate dose. LA's
`LAHeal` scales the patient's medical gain and checks health for standing
responders and life for casualties. A positive finite dose restores the
corresponding value up to its maximum. Full life stabilises a casualty
without making them stand up. Reaching either maximum raises `PersonTreated`
without a healer ID. Dead patients stay dead. For a living casualty a nonnegative dose returns true while life is still
below maximum, including a zero dose. For standing people OpenEmery still tests
whether health rose. See [911 patient checks](legacy/behaviour.md#patient-state).

`PersonSystem` (`persons.hpp`) keeps one `PersonState` per person, added when the map is
built, at `Spawn` and for traffic people:

- **Health** (default 1000): damage lowers it (`HurtPerson`, fire, contamination). At 0
  the person is **injured**: lies down, drops what it carries, loses its actions, and
  accepts only `LeaveVehicle`, `Wait`, `DeleteOwner` and `SwitchAnim`.
- **Life** starts at 1000. An unstable casualty loses 2 per second by default.
  At nonpositive life the injury update enters coma. Direct life assignment
  leaves the state unchanged until that update. Both state APIs read the same
  flag. The coma countdown drains one point/s independent of the injury rate.
  Healing must raise life strictly above the injury drain to clear coma.
  The update rounds the tick's life
  change to a float before adding it so a fused multiply-add cannot move an
  exact zero crossing just below zero. The ground reserve runs out at −30. A person
  being carried dies below zero. Bleeding can cause additional life loss.
  At or below zero, snapshots set `kDying` and show the remaining fraction of
  the 30-point reserve in the blinking health bar. A dead person still counts
  as injured. Direct `SetHealth(0)` and `SetLife(0)` assignments on a standing
  person cause neither injury nor death.
- **Animal casualties.** On injury, animals retain current life and lose their
  maximum life per second. Rescue dogs keep their configured drain. Both enter
  coma at −30 when life runs out and die on the next casualty update, retaining
  −30 life. With full life and 20 updates/s an untreated animal dies on update 21.
  The simulation applies the drain when injury occurs. Mission callbacks run
  with the tick's events, so the injury handler already sees the new drain.
  Free play delivers both injury and death callbacks even without an active
  campaign. See [animal casualty checks](legacy/behaviour.md#animal-casualties-and-pickup).
- **Hidden casualties wait.** A person hidden for a later scene loses no life, does
  not bleed and adds no chaos. This includes a trapped occupant while the wreck
  is hidden. Showing the wreck starts the patient's life drain even though they
  stay inside until freed. Ordinary passengers and people inside houses remain
  active. This timing is inferred from staged accidents in free play and missions.
- **Treatment inside a vehicle**: a doctor in an ambulance treats a patient in there when
  ordered onto the vehicle (or the patient); the worst off living casualty inside is picked
  (`patient_inside`) and treated without walking (BFERF's `heal.script`; play observation: "the doctor
  must be inside the ambulance, then you click the ambulance"). From outside, a vehicle is no
  target. BFERF's ambulance energy bar during this is its own script's (`BehandelnRTW`).
- **Treatment** (`Heal`) classifies the patient and stops bleeding immediately.
  After 3.5 seconds of uninterrupted care the medical gain starts on top of
  normal drain (default net gain 8 per second). A change of healer or an
  interruption restarts the delay. Full life stabilizes the casualty and sends
  `PersonTreated`. The casualty still needs transport. The `keep_alive` flag
  holds ordinary drain without raising life. A wounded squad member still
  standing receives health directly.
- **Medics stay at full life.** `Heal` on a casualty at full life goes on until another action is
  queued or the casualty is lifted; an idle doctor's automatic search still finds the next one.
  Missions get one `OnPostAction` when full life is reached, which the base tutorial waits for
  (our choice). Treating a standing squad member, or a patient in a vehicle, ends there.
- **Treated patients hold.** Once a treatment has helped (after its delay), or
  `Person::Heal` has stabilised the patient, the patient is *tended* and loses no more
  life when left alone or while a new treatment's delay runs (coma still drains). A script
  raising the life of a casualty inside a vehicle counts as treatment too (BFERF's
  `BehandelnRTW`). A new collapse, a new bleeding wound or a revival ends it.
  Keep-alive care does not tend.
- **Idle doctors** check for the nearest untreated casualty after 12 idle
  seconds and issue a normal Heal order. The default reach is 150 units.
  `SetAutoHealDistance` overrides it and zero disables it. The exact idle
  delay and default reach are estimates. See [compatibility checks](legacy/compatibility-checks.md).
- **Carrying** (`Lift`, `UnloadPerson`): a carrier next to an injured or drowning person
  picks it up; the carried person (`kCarried`) moves with the carrier. `UnloadPerson`
  puts it down 60 units in front, out of any transport and visible; a carrier inside a
  vehicle leaves the patient in its place there. A removed carrier puts its patient down
  the same way, and `RemoveTransport` takes it off a team's stretcher. Entering a vehicle with a free transport place
  (`EnterVehicle`) loads the carried person into it, as `PutInVehicle` does, and also a person led
  along (**likely**: the game's `EnterCar` asks for a free transport place for both; a rescue dog
  has its own order). At the door, an escort and prisoner need both a passenger seat and
  a transport place. If either is full, both stay outside, still linked. If a script already
  seated that prisoner in the same vehicle with `AddTransport`, the hold ends without
  releasing the prisoner from arrest. Only the officer needs a free seat. A paramedic team
  carrying someone becomes its `<prototype>injured.e4p` (the team with the casualty on its
  stretcher; `begin_stretcher`, `update_stretchers`) through `ChangePrototype`, so scripts read
  that name as in the original, and its own prototype again once it carries nobody, with the
  commands it had before lifting (also those a script assigned; **unknown** whether the original
  keeps them; BFERF's teams list theirs in the prototype, so either reading works there); the
  carried person then has `kPoseStretcher` and is not drawn: the team's injured model has the
  patient on its stretcher ([legacy/animations.md](legacy/animations.md#paramedic-team)).
  A paramedic team that gets into a vehicle with its patient **still carries it inside**
  (`IsCarryingPerson`, the `...injured.e4p` prototype): BFERF's `VCmdHospital` looks for such a
  passenger at the hospital and only then replaces the ambulance and its crew (**likely**, from that
  script). `LeaveVehicle` checks the exiting person's carry link. If the person they carry
  occupies a transport place in the same vehicle, both leave together and the carry continues.
  A separate removal that puts them in different vehicles or leaves one inside breaks the link.
  In Norway Mod's LA-style hospital script, `DummyAtHospital` sends that team to
  `hospital_entry` and queues `PushActionPutInBase` before it walks back. This hands the
  patient over and empties the stretcher. Otherwise boarding reloads the patient and
  `VcmdToFireStation` sends the occupied ambulance back to the hospital. The Norway test in
  `test_freeplay_start_game_data.cpp` starts with a team and casualty by an ambulance
  on a nearby road. It runs Lift and EnterVehicle, presses `VcmdToHospital` and
  checks arrival, handoff and reboarding. The return must reach a station bay
  with an empty queue or begin the mod's patrol route when directed to patrol.
  When choosing an exit spot the simulation allows an 18-unit walking radius around each
  vehicle. A door set into the body gets a stand point outside the nearest side.
  If a neighbour is in the way, the passenger tries a shorter step out of
  the door before looking along the vehicle and then on the other side.
  Stretcher teams and people in a transport place get in and out at the
  vehicle's rear (`Special`) door where it has one (`uses_rear_door`; **likely**: BFERF's `entercar`
  and `emptycar` send its teams to the rear point `POS_G2`).
- **Arrest** (`Arrest`, `Release`): see "Arrests and fights". The officer walks up, takes hold
  for the length of the `arrest` clip and then leads the suspect: `PersonState::leading` /
  `led_by`, `Mover::linked` of the officer, `arrested` on the suspect (not for `link_only`). The
  held person stands between the officer's hands with its rotation; its orders are refused.
  `Release` frees it. `PutInVehicle` of the held person ends the hold and keeps `arrested`. An
  injured officer, or one inside a vehicle, lets go.
- **Contamination** can spread and cause injury. See [Contamination](#contamination)
  for exposure, protection and vehicle treatment.
- **Blocked casualties.** `HasBlockedPerson` looks for a person with `OF_BLOCKED`
  within the object's horizontal bounds radius and one bounding radius vertically.
  This approximates the debris footprint. Moving or hiding the debris ends the
  overlap. Carried people and vehicle occupants do not count.
- Role (civilian, squad, gangster, drowning, animal), injury reason, paramedic team and
  rescue dog come from the prototype (`model::PersonPrototype`, [formats/e4p.md](formats/e4p.md),
  "Person data") and the map (`SimSetup::person_traits`, read by
  `codec::legacy::person_traits`). Squad members are people with an owner when spawned.
- Fire keeps its own person life (D-071); a fire collapse (`event::Injured`) injures the
  person with reason fire (energy for shock and blast), and fire life lost before it
  lowers health in proportion.

| Command | Who | What it does |
|---|---|---|
| `HurtPerson` | game | Damages a standing person after resistance, with an injury reason |
| `InjurePerson`, `KillPerson` | game | Injures (life back to full if it was 0) or kills at once |
| `SetPersonValue` | game | Sets health, max health, life, max life, the drains, the gain, the role or classified |
| `Contaminate` | game | Sets or clears one contamination kind |
| `Expose` | game | Tests one person's resistance to one kind of contamination |
| `ContaminationArea` | game | Sets, removes or checks a source's exposure radius |
| `ContaminationByObject` | game | Queues an emitter that follows a source |
| `Heal` | unit | Walks within 150 of the patient, then treats it each tick until it is stable or healed; fails when the patient is dead, carried or in a vehicle |
| `Lift` | unit | Walks within 150 of an injured or drowning person, picks it up; fails if the carrier already carries someone |
| `UnloadPerson` | unit | Puts the carried person down |
| `Arrest` | unit | Walks up to a person, takes hold of it and leads it (arrested, or only linked); the suspect may resist (`fight` is the legacy flag of PushActionArrest); fails if either already holds or is held, another officer is arresting it, or the target is dead, carried or in a vehicle |
| `SetArrestValue` | game | A person's resistance chance or modes, its next outcome, or giving up (`OEPolice`) |
| `Release` | unit | Lets go of the held person |

Events: `PersonInjured`, `PersonDied` (with the reason), `PersonTreated` (with the
healer). Snapshot: a person's `health` is its life share while injured, else its health
share; flags `kInjured` (alive and injured), `kDead`, `kCarried`. `Simulation::persons()`
gives the full state (the HUD reads it), `being_treated()` whether someone treats a
person this tick.

- **Bleeding** (`PersonState::bleeding`, health per second; D-132): a shot
  wound starts it by its hit zone ("Violence"), up to 40 per second. A walking person
  loses health at that rate and goes down (injured, reason Shot) at 0; an injured one loses
  half of it as life on top of the injured drain. Treatment (`Heal`) stops it at once, also
  for someone still on their feet. Death clears it. Scripts read and set it with
  `OEPolice::GetBleeding` / `SetBleeding` (or `SetPersonValue` Bleeding).
- **Blood puddle** (`PersonState::blood_puddle`): set when a person goes down from a shot or
  from bleeding; the script's `SetBloodPuddle` still sets or clears it. Both are replicated
  (`bleeding` next to `blood_puddle`, docs/multiplayer.md).
- **Resistance** absorbs a fixed amount from each `Hurt` hit of the corresponding type.
  A hit that gets through records the reason even if the person stays on their feet.
  Continuous heat exposure uses the fire system's material rules.

`GetPersonType` uses the squad role and prototype data, with fallbacks for
prototypes missing a task type (**likely**): the original's command names, the
squad service and the contamination resistances. What those leave open comes
from `[lists]` in `compat.toml`: `person_<type>_commands` (command names) and
`person_<type>_prototypes` (parts of prototype paths, without case), where
`<type>` is `leader_rescue_dog`, `doctor`, `engineer`, `diver`, `sharpshooter`,
`shooter`, `psychologist`, `scout`, `paramedic`, `police`, `firefighter_abc`,
`firefighter_mask` or `firefighter_normal`. No mod's names are in the code.
Exposure uses the person's actual resistance values independently of this
classification.

### Contamination

`Person::Contaminate` sets one kind directly and `Decontaminate` clears it.
`ExposeContamination` and nearby sources instead test the corresponding resistance
from the person's current state. The same test applies to script changes and
prototype or map values. Animals, rescue dogs, people already carrying that kind
and people with resistance at least 1 consume no random draw.

| Kind | Resistance index and injury reason | Spreads by proximity |
|---|---|---|
| Atomic | 5 | Yes |
| Chemical | 6 | No |
| Biological | 7 | Yes |

Each eligible exposure takes one uniform integer draw from 0 through 32,767.
It succeeds when the draw times the single-precision reciprocal of 32,767
strictly exceeds resistance. At 0 resistance only a zero draw fails. At 0.5
half the draws succeed. OpenEmery uses its seeded simulation generator, so
the sequence of individual rolls can differ from another engine or platform.

- `SetContaminationArea` registers one source with a kind and a radius in world
  units. Setting it again replaces both values. Each running simulation tick
  tests clean people at or inside the 3D radius before mission state checks.
  This lets Mission 17 see the initial exposure before announcing a clean site.
  Contact spread and damage still run after movement. Carried people and vehicle
  occupants are excluded. A person acting as a source can be exposed too.
  Removing the source or calling `RemoveContaminationArea` ends exposure without
  treating anyone. Zero radius still covers the centre.
- `CheckContamination` performs one immediate test, including people who already
  have another kind. It leaves registered areas alone.
- `PushActionContaminationByObject` moves the emitter 50 units above its
  reference object, exposes people while the action runs and ends if the
  reference disappears. The cloud is the emitter's own [particle object](#particle-objects).
- A contaminated person's first active kind in the table determines both
  transmission and damage. Contact requires a distance **below** 125 world units.
  Living sources and recipients must be in the same house or both outside.
  Comatose people stop spreading it. Dead people can still spread atomic or
  biological contamination without the same-house check. OpenEmery processes
  people in ID order and skips vehicle occupants for contact.
- Each simulation tick a standing person takes the configured contamination
  drain divided by ticks per second as a hit with the corresponding reason.
  Ordinary resistance applies to each hit. Once injured, normal injury and
  bleeding rules govern life loss. Contamination adds no second life drain.

**Treatment.** `Heal` refuses a contaminated patient and stops when one becomes contaminated, and idle
doctors pass them by (maintainer, [behaviour.md](legacy/behaviour.md#contamination)). A medic beside one
catches atomic or biological contamination by the contact rule above. `Person::Heal`, a script's direct
dose, still works.

**What clients see.** `Snapshot::contaminated` (person, kinds) and `Snapshot::decontaminating` (vehicle,
share of the time left).

**Not measured.** The contact distance (125), the 32,768-step draw, the emitter height (50) and the 10
seconds of treatment came with commit `553f35c9` without a source. Treat them as **unconfirmed** until
compared with the original ([assumptions.md](assumptions.md#casualties-rescue-and-policing)).

**DekonP.** `CanEnterDekonP` tests the entrant, independently of available
vehicles. A clean entrant with `AttachFireHose` fails. With a carried or linked
person, either `AttachFireHose` or `Arrest` prevents entry and the companion
must be contaminated. The command script and boarding action check vehicle
capacity separately.

A contaminated entrant uses a transport place. A carrier or escort needs two
available transport places before the pair can board. A clean handler with
`SendDog` and a linked person takes a crew seat. Ordinary crew boarding leaves
the treatment timer alone. A treatment arrival starts or restarts one shared
timer. `IsDecontaminating` stays true while it runs, so the base game's
`GoHome` refuses the vehicle. Time accrues during movement and freezes during
pause. Once elapsed simulation time exceeds 10 seconds and the vehicle is
stationary, all current transport occupants lose all three kinds and receive
`LeaveVehicle`. Other injuries persist and crew seats are unaffected.

The simulation and script tests cover these rules. With `OE_GAME_DIR`,
the ABC protection test uses the game's two firefighter prototypes,
vehicle catalogue and `EnterCar` and `GoHome` scripts.

## Free play call outcomes

These are OpenEmery's rules; how the original scores the same cases is **unknown**.

- A shoplifter or pickpocket who leaves the map without being arrested is a failed call.
- A fire call (including a flash strike) that lets the building or prop burn out completely fails.
- A hail call closes once the storm is over, patients are dealt with and no car is
  smoking or burning. A destroyed car makes it a failure.
- Hail spares trains, occupied and loaded vehicles and the cars of other scenes.
- A flash strike call stays open for every person it injured and every fire it lit.
- A walker on the way to a water or track rescue who gets nowhere for 30 s ends the scene.
- A confiscated police getaway car goes back to its owner, with its old role, seats and
  weapon, when the call ends.
- At a level crossing only the barrier on the near side stops traffic; a vehicle under
  it or past the middle drives on.

## Rescue dogs

A handler can call a specific free rescue dog that their player may command.
Calling on the handler selects the nearest such dog. When the dog arrives, the handler leads it through the
same two-way link that scripts query with `IsLinkedWithPerson` and
`GetArrested`. The dog stays unarrested. It walks beside the handler at the
same speed and heading. The 60-unit side offset is an estimate.

`SendDog` queues a release on the handler and a search on the dog. If the
dog acts first it waits for the release. The current search runs to the
nearest injured person on the ground within 4,000 units. That range and
target choice are approximations. Recall brings the dog back to heel.
Loading the dog into a transport seat or injuring either partner breaks
the link.

With BFERF installed, the script test takes one dog out of the two-dog van,
moves its handler, sends it to a casualty, recalls it and loads it again
using [the mod's commands](legacy/scripts-bferf.md#gamecommandhundscript).

## Behaviour and fleeing

Scripts steer persons through `Person::SetBehaviour`, `SetFleeing`, `SetEscapePath`,
`SetStandardPath`, `SetNeverResort`, `SetCivilsFleeing`, `SetCivilsFleeRange`,
`StopMovement`, `SetEnteredHouseID`, `SetIdleAnimation`, `SetInjuredAnimation`. The state is
in `PersonState` (`persons.hpp`: `behaviour`, `fleeing`, `flee_from`, `flee_range`,
`never_resort`, `resorting`, `civils_fleeing`, `civils_flee_range`, `escape_path`,
`standard_path`, `squad_type`); changes are the game commands `SetPersonBehaviour` (one
command, a `BehaviourSetting` and its value) and `StopMovement` (drops actions and route; the
person stops fleeing). Code: `src/sim/src/behaviour.cpp`.

- **Behaviour**: stored as the legacy `PersonBehaviour` number (squad members start with their
  prototype's squad type). The script call fails for a number the role does not have (civilian
  0..6, squad 0..4, gangster 0..9, animal 0..12). Hostage (civilian 2) stays when civilians flee.
- **Fleeing** (`SetFleeing(true, x)`): the person flees from the nearest person that makes
  civilians flee or is a gangster, else the nearest squad member, else from the spot behind it
  (**likely**). Inside the 3000-unit search radius a threat takes priority even over a
  closer squad member. Ties within a priority go by distance then object ID.
  A gangster flees from the nearest squad member, and one with CIVILUNARMED prefers
  safe spots with civilians around (it hides among them), until it is `BehaviourRules::flee_range` (1500) plus `safe_margin` (150) away.
  A flight is a `Flee` action (inserted before what it was doing), except when the second
  argument is `false` and the person already has queued actions (e.g. volunteer firefighters
  running along a scripted `Move`, which run at fleeing pace without an automatic flight), or
  once the person's role is `Squad`. Persons with
  `SetCivilsFleeing(true)` make every civilian within their `civils_flee_range` (default
  1500, **likely**) flee from them. Civilians also flee from attacking gangsters and from
  shots ("Gangsters and crowds").
- **Where to**: the default (`BehaviourRules::legacy_escape_paths = false`) picks a safe spot on
  the nav grid: candidate spots around the danger at the flee range (straight away first,
  then 30 degrees to either side), reachable, beyond the range, preferring spots the
  danger has no open line to (grid line check) and near the person. Legacy option
  (`legacy_escape_paths = true`): the person follows the escape path the script set and
  falls back to the safe spot without one. This is a project decision (2026-12-15): the
  original uses fixed escape paths, OpenEmery does better by default and keeps the legacy way.
- Montana's `DummyEscapeOnFoot` sets the fleeing flag, assigns a map path, then
  orders a move to the path and a run along it. While the matching path is in the
  gangster's queue, that order drives the escape. Inserting a separate automatic
  flight first sent the person away from the path and cleared the suspect marker
  while they were still running. Once the path leaves the queue the normal flight
  rules apply again.
- Montana 2.5's active shooter call (debug type 3, difficulty 2, event 4)
  moves an eligible civilian to one of five `shooter` markers, makes them an
  armed gangster and sets the fleeing flag. The call marker stays at the
  initial position. Once a second `DummySuspectActions` (102) checks for an
  eligible target within 2500 units when idle. **Inferred** priority rule for
  `CivilArmed` gangsters: while a shot is queued, keep the fleeing flag but
  let the scripted approach, turn and shot run before automatic flight.
  With no target the suspect can still leave the marker.
- **Calming down**: when beyond the range (or after the escape path, or three flights that
  did not get far enough) `fleeing` ends; unless `never_resort`, an idle person then
  follows its standard path (`resorting` until it is not on it).
- `SetEnteredHouseID(id)` puts a person into a house at once (`Mover::house`), `0` or less takes it
  out; `SetIdleAnimation` and `SetInjuredAnimation` queue the `idle` and `layingwounded01` clips.
- `IsSquadInRange`, `IsPoliceSquadInRange` (squad type 2), `IsSquadCarInRange` read the world:
  squad members outside vehicles, resp. commandable vehicles that are not traffic, within the
  range on the ground (**likely**).
## Vehicle repair

The base and Rosenburg scripts select damaged non-civilian vehicles above 10% energy.
The live `Repairable cars` counter counts visible, surviving vehicles in that range.
`Game::ExistsRepairableCar` and the command bar test whether the counter is positive,
including changes made by mission scripts.

The scripts queue a move and turn before `PushActionRepair`. OpenEmery checks
the 100-unit gap between footprints throughout the action. One mechanic works
on a vehicle at a time, adding 50 energy per simulation second up to maximum.
Cancelling keeps the energy gained. Hiding, removing or destroying the vehicle
stops the work. A finished repair ends the smoke. Repair leaves the worker's
equipment intact and refuses a connected hose or unrelated equipment. Timed event
repairs require the toolbag.

The mechanic plays `putobj` (0.633 s) and `putobj_b` (0.500 s), works in
`useobjmidloop` until energy reaches maximum, then repeats the first two clips.
The simulation uses the base adult clip lengths and its own update rate. The original
update frequency, the separate bag on the ground, garage sound and temporary command
lock on the vehicle remain open.

## Police orders

`cmd::PushOrder` queues `Action::Type::Order` (`OrderKind` in `commands.hpp`, code in `src/sim/src/orders.cpp`).
All numbers are **likely**; the original's are unknown.

- Starting **Halt** or **Redirect** stops the officer's movement on the first update.
  The signal replaces the gait and ends when the action leaves the front of the queue.
- **Halt** lasts until replaced. `HALT_PERSONS` holds nearby civilians for 0.5 s at a time.
  `HALT_VEHICLES` stops approaching civilian vehicles in front of the officer, measuring
  the script radius to each front bumper. `HALT_BOTH` does both. Turning away or clearing
  the order releases the vehicles and clears `Vehicle::WasStoppedByRoadblock()`.
- **Redirect** turns oncoming traffic back within 500 units (from any approach on a person;
  from the faced approach on a non-person object). **RedirectCar** orders a specific
  vehicle to turn around. The two legacy flags remain uninterpreted. A vehicle without a map
  path continues 3000 units in the return direction after turning.
- `traffic_control.cpp` samples officers and stationary vehicle lights before movement.
  A stop takes precedence over redirection. Player units, responders and chase vehicles
  ignore these signals. See [traffic](#traffic) for vehicle-mounted controls.
- **Negotiate** checks the horizontal gap when the conversation starts; a started one finishes
  even if the person walks on. A profiler
  within 100 units of a person talks for three seconds. Put other tools away first.
  An open house allows 225 units. The profiler stands outside, uses a megaphone
  and talks for five seconds. Removing either target interrupts the conversation.
- **AskPerson** needs a gap of at most 50 units and an [available reply](legacy/compatibility-checks.md#questioning-people).
  A civilian witness turns towards the officer, waits five seconds and answers
  immediately on the asker's ticker. Each question draws a fresh line from the
  reply group (the map's groups list `talk.xml` keys). The officer puts away
  a megaphone and talks for about 2.5 seconds. The turn and pause go ahead
  of the witness's pending orders. Special gangster responses are open.
  **SendPeople** makes civilians within the radius flee.
- **ScoutHouse** and **ScoutArea** share `EActionScout`. The scout sits down, puts
  the laptop to work and scans for 3.5 seconds, including the opening delay.
  A house must stay within a gap of 750 units. The roof stays off while the scout
  works, without opening the entrance. Interrupting the order releases the view
  unless a second scout, an occupant or a script still holds it. An area scan
  plays the mounted `minescan` effect and reports target -2. OpenEmery gives
  the effect three seconds, then allows 2.33 seconds for the scout to stand
  before advancing the queue. Both scans play the mounted laptop sound if
  available. These timings are implementation choices. Mine detection remains open.
- **Evacuate** (house, or none for everyone within 800) and **EvacuatePerson** (within 600): a unit with transport
  places takes civilians aboard (`put_in_transport`); squad members and animals stay.
- **Follow** (`PushActionMoveFollow` on a person): walks after the target until within the distance (at least
  150), running up to 1.6x when far behind.
- `PushActionDisappear` schedules a single delayed removal. The fade and final flag are unmodelled.
- `Vehicle::GetVehicleType` reads the vehicle's current role. Both a free play
  getaway and `Vehicle::SetVehicleRole` change that role on one instance
  through `cmd::SetVehicleRole`. Other vehicles sharing its prototype keep their own roles.
- **Tag**: `event::ActionTag{object, tag}`; a campaign mission hears it as `OnActionTag` ("Missions and triggers").
- **PickUp** (within 600) / **Drop**: `Mover::carried_objects`; objects are hidden and ride at the carrier's
  position; a drop puts them 80 units in front. Persons carried stay `PersonState::carrying`.
- `PersonValue::GangsterSymbolDisabled` backs Person::Set/GetDisableGangsterSymbol.
- `ActionFinished::order` is 1 + the OrderKind for Order actions.
## Pursuits

`PushActionMoveFollow` on a vehicle is `cmd::Pursue` (`src/sim/src/pursuit.cpp`). This is OpenEmery's own
design; the original's chasing was script-driven and every number here is a choice.

- **Pursuer**: drives the trail its quarry left (the newest point of it within 350), else the road
  graph to where the quarry is. Where the trail doubles back (the quarry backed out of a bay or a
  hedge) those points are left out, so the pursuer does not shunt to and fro where the quarry
  reversed. It re-plans every 8 ticks on a trail, 20 on the roads; a manoeuvre is driven to its end
  first, unless the quarry is more than 800 from where it leads; its first 500 units always are, or
  a pursuer left far behind steers back into the wall it is backing away from. (Until 2026-12-21 the
  re-plan counter, a byte, wrapped to 255 during a manoeuvre, and the pursuer drove on for 12.75 s
  to where the quarry had been.) Top speed 1.15x, 1.3x over 600 behind, 1.45x over 1500; lights and
  siren on; no waiting at junctions; goes round slower traffic. A responding pursuer keeps its
  speed through clear turns. Evaders use twice the grip of ordinary driving (900 instead of
  450, "Vehicles: local driving"). The turning
  radius is 0.75x for police and 0.6x for evaders, with the tail drawn sliding out (`Mover::slide`).
  Nobody passes through a vehicle in a chase, and a stuck pursuer recovers like a player's vehicle
  (a local manoeuvre, "Vehicles: leaving the road"); the getaway car is not an obstacle to its
  pursuers' lane choice, so they stay behind it instead of swerving round it. Several pursuers queue
  behind each other at the leader's speed. The action ends when the quarry stands and the pursuer is
  within 600 (or queued within 1500).
- **Traffic** (nobody's cars, not responding, not chased) pulls over and slows for a siren behind it.
- **Getaway car** (nobody's, vehicle type 28 `VT_GANGSTER_GETAWAY`): runs at 1.2x. When its own actions
  (a script's escape path) are done, it picks roads six junctions ahead. The simulation
  excludes waterways and roads leading off the map (margin 2500 or 10% of the smaller
  grid dimension, whichever is less). It repeatedly removes dead ends from that graph
  until every remaining junction has at least two ways out. This also removes a whole
  branching cul-de-sac. A car starting on a removed branch follows it out to the through
  streets. Among through streets it favours distance from the police and going straight,
  with a random term from the simulation. The simulation caches these ranks on first use.
  Road nodes within 80 of each other, linked by a short link that touches a junction (or by a
  link of no length), count as one junction (a knot) for both the ranks and the choice
  (`escape_topology` in `pursuit.cpp`). Where a side street crosses a street at a slant and
  ends just past it, its end is joined back to the street, and the three links close a triangle
  a few dozen units across. Taken for a circuit, that triangle outranked the street ahead,
  and a car that reached it went round it and drove back the way it came (KH, 2026-12-21).
  Now a knot is crossed in one step from the street it came by to a street out of it, never
  the way back, and its links are never a choice. Bends of a curving street (nodes of two
  links each) are not joined up.
  On a network without a circuit it favours deeper branches and can turn back. Dynamic
  blockages and disconnected roads can still prevent movement.
  **It runs until it is stopped** (project decision, 2026-12-21). It is done for when it is boxed in
  (standing, blocked for over 2 s, a pursuer within 700) for 6 s, or when it has hardly moved for
  30 s with or without pursuers. Then everyone inside gets out at once and flees on foot. At a
  dead end it turns round, into its pursuers if they follow it in. (Until 2026-12-21 it also
  gave itself up after 120 s of pursuit once pursuers had been within 600 for 25 pursuer-seconds,
  and at a dead end after 120 s: with pursuers that keep up, it stopped in open road at the
  two-minute mark.) Pursuers pull up 350 short of a stopped car, backing out first if it
  stopped where they already are.
  The occupants aim to run 4000 units, capped at 40% of the smaller grid dimension
  so they can find a destination on small maps. They are **hunted** (`PersonState::hunted`):
  at the end of each stretch they run on, away from the nearest unit of a player (a person
  on foot or a vehicle) within 3000, and calm down only when none is that near; one that
  stopped runs again when a unit comes within 1500. An arrest, a carry, being hurt or giving up
  ends it. (Before, they ran one stretch, or three short tries, and stood, unless a free-play
  event of the engine named them; KH's callouts are its own scripts.)
- **Escape** (`OEPolice::Escape(car, seconds)`, `api/openemery/police.json`, `cmd::Escape`): OpenEmery's
  extension for scripts. The car drives off along the roads before anyone follows; a pursuit takes over.
  A blocked evader may use the same local route recovery as a player vehicle,
  including reversing around parked vehicles. Its road route starts on the street's middle
  line (not at the car, which may stand at the kerb), so the lane it keeps runs along the
  street; a new leg goes on from the junction and street the last one ended with
  (`Mover::evade_at`, `evade_came`). Only when the first car length and a half (at least 300)
  of its departure is blocked (a parking bay, a fence under the nose) does it start with a
  manoeuvre (`recover_vehicle`); what stands further on is the lane planner's to drive round.
  (Until 2026-12-21 the whole way to the first route point counted, so a car parked a few hundred
  units ahead sent the getaway off on the manoeuvre search's 22.5-degree zigzags.) Where map paths
  meet without sharing a node, the road graph can hold two nodes a few units apart, and a route
  ran to one, back to the other and on (a 12-unit stub off a street in KH): such spikes (a leg
  under 60 where the route turns back by more than 2.3 rad, or two points together) are taken out
  of a new escape route, except its last two points, which the next leg goes on from. The lane
  curve folded back on itself there, and a getaway beside the street aimed away from it, nose
  first through a hedge (2026-12-21). The pursuit trail still guides the
  pursuing cars. Recovery also applies during a scripted escape before pursuit.
  Scripts are loaded with the macro `OPENEMERY`, so a mod can put extension calls behind
  `#ifdef OPENEMERY` and still run in the original.
- Scripts give escape paths with `SetObjectPath` / `GetObjectPath` / `RemoveObjectPath` and drive them with
  `PushActionUsePath`.
- **Montana stolen vehicle.** In the carjacking variant, the person left at the scene
  is the victim. The thief is already a passenger in a vehicle with the getaway role.
  `DummyIsStolenCar` drives to the nearest point of one of four escape paths and follows
  it immediately. Questioning the victim completes the investigation separately.
  The remaining objectives are arrest and towing. Reaching the end of the escape
  path with the thief aboard triggers mission failure for that callout.
  An occupied getaway can use local recovery on the approach and the path itself,
  including when it started as spawned traffic. A nearby junction alone does not
  suppress recovery. A red light in front of the car or a police hold still stops it.
- **KH**: its `FOXChase` command was changed (in the project's copy of the mod) to use `PushActionMoveFollow` instead of
  repeated moves to where the car was; a missing `&&` in its `CheckTarget` was added. Its stolen car call
  (721) was rewritten in the same way (`CreateGetaway` in `FOXCallManager.script`, behind
  `#ifdef OPENEMERY`): the Audi starts at the scene with its thieves and drives off by itself. It is
  parked along the street there (`AlongStreet`, from two pairs of `OEQuery::NearestRoadPoint`),
  facing the way traffic goes on its side; created without a rotation it stood crosswise, nose to
  the kerb, and had to get out of that with the first police car right behind it (2026-12-21). BFERF and
  the base game have no ground chase; the base game's `Follow` is the helicopter's (`PushActionHeliFollow`).

The KH pursuit tests start the synthetic getaway on a street and allow the stolen
car time to reverse out of its parking bay. They check sustained movement before
adding a roadblock to test the stop and the occupants' escape on foot. The
stolen car call can order the occupants out when police are nearby, before
the engine's own surrender timer expires.

The KH pursuit test expects the edited follow command above. The local KH copy
checked on 2026-12-21 has the follow call commented out and repeatedly orders a
move to a position. That does not register a pursuer or start evasion.
Set `OE_KH_DIR` to an installation with the edited pursuit, equipment selection
and OECallout scripts when running the KH freeplay integration tests.

## Vehicle handling

`cmd::SetVehicleHandling` (`src/sim/src/vehicle_handling.cpp`; scripts: `OEVehicle`) changes how one
vehicle drives. The driving values are written into the mover's `MoverParams` (world units, seconds),
so ordinary driving, pursuits (their factors multiply) and the manoeuvre searches all use them; a
search on another thread works on a copy of the mover. `Mover::handling` remembers which were set, for
reset and `ChangePrototype`. The turning radius is at least 120, the least the searches plan with.
Corner grip limits non-response driving only: default 450, doubled in a chase. The response settings override
the data keys `oe.response.approach` and `oe.response.yield`, which still work when unset. Nothing is
replicated: clients see only the movement. All ranges are **choices to tune**.

## Towing

Order kinds `Pull`, `StopPull`, `LoadUp`, `Unload`, `LiftWithCrane`, `DropWithCrane`, `PutInBase`
(`cmd::PushOrder`, `src/sim/src/orders.cpp`), plus `cmd::SetTrainWaggon`. All distances are **likely**
(the original's are unknown).

- Pull requires a person within 100 units of the object surface. We approximate this with
  the placement radius in plan view and the height difference to the object origin.
  The approach keeps a worker already in reach in place, including in overlapping rooms.
  The object trails the worker (`Mover::pulling`) and keeps its elevation indoors until
  StopPull or until the worker is hurt, held or in a vehicle.
  The first successful grab turns static scenery into a mover so clients receive the transform.
  Its walking obstacle and fire geometry follow it. `TARGET_OBJECTSURFACE` approaches from
  the caller's side to avoid routing into solid debris.
- A vehicle's load (crane, flatbed, trailer) is `Mover::carried_objects` of the carrier, with
  `Mover::loaded_on` on the load. It stays visible 60 units above a flatbed or trailer and 220
  above a crane without a boom (see [Crane](#crane)). The load cannot act. The carrier accepts one load within `kCraneReach` (1500).
  The [recovery crane](campaign-actions.md) deploys its outriggers before lifting.
  It remains installed through the drop and must take them in before driving.
  Lifting static debris makes it a mover so clients receive its position and orientation.
  Its walk obstacle and fire geometry follow it through pickup, movement and drop.
- LoadUp: if the target is a transporter (vehicle type 101 trailer, 13 boat trailer) and the caller is
  not, the caller is the load (a dozer driving onto its trailer); otherwise the caller takes the target
  (crane, boat trailer loading a boat). Unload uses the water side of the requested
  [boat launch](boat-launch.md) or sets the load down behind the vehicle. A vehicle
  that rolled off a transporter is commandable again. DropWithCrane puts it at the point.
- On a successful return to base, a tow truck (type 4) takes its empty, non-burning
  `OF_TRANSPORTABLE` vehicle off the map even when a script supplied it outside a Freeplay
  incident. This does not award incident credit. Event wrecks, campaign loads and rescue
  boats on boat trailers keep their own delivery rules. Otherwise removing a carrier
  sets its load down where the carrier stood, free again.
- Trains: `SetTrainWaggon` couples waggons (`Mover::waggons`, one train each); they line up straight
  behind the train, spaced by their bounding radii.
- `PutInBase` delivers a carried patient or an escorted prisoner (not a rescue dog). A vehicle delivers its
  arrested transports. The script chooses the drop-off location.
- `Vehicle::IsUplifted` reads the raised, stationary basket state in `World::ladder`.
  `IsUplifting` covers basket motion in either direction.

### Crane

A recovery crane whose prototype has the children `arm` and `hook` (the stock crane and those of the
known mods; also `base`, `arm2`..`arm4`) works its boom (`crane.hpp`, `crane.cpp`, `CraneState`):

- **Lift:** outriggers, boom up, round and out over the load, hook down, 0.8 s to attach, then up. The
  load is checked again until it hangs. It keeps its heading and place under the hook and comes level
  within 2 s.
- An order given once the load hangs ends the lift as done, so a drop can be ordered while the load
  still rises. Before that the lift cannot be replaced.
- **Drop** uses the heading the load will have after the boom turns. `crane_can_drop` refuses a
  point out of reach or one where the load would overlap a vehicle, building or person.
  The check runs again before the hook goes down.
- **After work** the boom folds away by itself after 1.5 s; taking in the outriggers waits for that and
  is refused with a load. An interrupted lift folds up; with a load on the hook it stays as it is.
- The boom turns only once it is 0.2 rad up. It prefers 0.6 rad and gets steeper near the truck. Every
  axis has a top speed and acceleration. Sounds: `crane01.wav` for the boom, `Winch01.wav` for the
  hook, `klonk01.wav` and `klonk02.wav` for attaching and setting down.
- Clients get the pose as `JointPose` channels `crane:*` (`CranePose::joints`). The viewer moves the
  parts (`crane_transform`; a section pulled out farther than it is long is stretched) and draws a
  cable (`crane_view.cpp`).

Speeds, angles, sounds and the height at which slings meet are **choices to tune**; how the original
moves its crane was not compared. A crane without these parts lifts and drops at once.

## Violence

Shots, fists, thrown things and aiming (`oe/sim/violence.hpp`, `src/violence.cpp`; D-081,
D-132). Everything changes through commands (`cmd::Shoot`, `FistFight`, `ThrowAction`,
`EquipWeapon`, `AimAction`, `SetCombat`); hits hurt persons through `PersonSystem::wound` /
`hurt` (reason Shot), the same path as `cmd::HurtPerson`.

Two rule sets (`SimSetup::combat`, `CombatRules`):

- **`CombatRules::legacy()`, the original** (play observation, 2026-12-15): `instant_hits`, every
  shot hits its target at once, nothing blocks it (except the walls of an open house: nobody is
  shot from the other side of them), one shot per `Shoot` action, no return fire,
  no hit zones (a person hit counts as a torso hit, power 1x), no bleeding.
- **The default, OpenEmery's ballistic rules**, described below. **Every number below is an
  OpenEmery choice** (inspired by real weapons and bodies; 62.5 world units are about a metre,
  a person is 111 tall), not a value of the original, unless it says otherwise.

**Stats per unit** (`model::CombatStats` in `UnitPrototype::combat`, an **OpenEmery
extension**: range, power, interval, accuracy; 0 or negative accuracy = the default). The app
fills `SimSetup::units`; reading them from prototype files is not done yet. For gangsters only,
`SetShootRange` (×50), `SetShootPower` (health per hit) and `SetShootFrequency`
(whole milliseconds, truncated) override them for one object (`CombatState`).
Autonomous shooting checks 3D distance against the effective range minus ten world units. Defaults: power 100, interval
1.5 s, accuracy 0.8 (`Simulation::shot_stats`).

**Weapons** (`WeaponKind`, `CombatRules::weapons`): the shooter's weapon is a **car rifle** for a
vehicle (a getaway car), a **rifle** for a person with the rifle equipment, a **submachine gun**
for a person with the rifle equipment whose long gun is `LONGGUN_SMG` (`OEPolice::SetLongGun`,
`PersonValue::LongGun`; same model as the rifle), the **gangster pistol** for a gangster with
none, else a **pistol**. `ShotFired::weapon` tells the client which, for the sound and the look.
Each has a `WeaponProfile`:

| Weapon | Effective range | Falloff | Power | Accuracy | Vest piercing |
|---|---|---|---|---|---|
| Pistol | 1500 (24 m) | 1 | 1x | +0 | 0 |
| Rifle | 12000 (190 m) | 0.5 | 2x | +0.15 | 0.7 |
| Car rifle | 2000 (32 m) | 1.5 | 2x | -0.2 | 0.7 |
| Gangster pistol | 1000 (16 m) | 1.5 | 1x | -0.1 | 0 |
| Submachine gun | 4500 (72 m) | 0.8 | 1.2x | +0.1 | 0 |

Power factor and accuracy bonus only change the defaults (a script's or prototype's value wins).

**Firing pattern** (project decision, 2026-12-17: bursts, pauses, reloads). Each weapon fires bursts of
`burst` rounds `burst_gap` apart (from 3, one more or less at random), then pauses for the
shooter's interval (the rules' 1.5 s, the prototype's or `SetShootFrequency`'s; from 0.8 to 1.2
times it, so shooters are no metronome); after `magazine` rounds it reloads for `reload` seconds.
`CombatState::burst_left` and `rounds_fired` keep count. The legacy rules fire one round per
interval and never reload.

| Weapon | Burst | Gap | Magazine | Reload |
|---|---|---|---|---|
| Pistol (CZ 75 D) | 2 | 0.3 s | 15 | 2.2 s |
| Rifle (G36) | 3 | 0.15 s | 30 | 3 s |
| Car rifle | 4 | 0.12 s | 30 | 3.5 s |
| Gangster pistol | 3 | 0.25 s | 8 | 3 s |
| Submachine gun (MP5) | 4 | 0.08 s | 30 | 2.8 s |

**Range is line of sight.** A shooter engages what it can see within `sight_range` (20000,
320 m); a script's `SetShootRange` or the prototype's range is an upper bound below that (the
legacy rules use `range` 2500, a rifle twice that). `Simulation::can_see(from, to)` is one ray
(`line_of_sight`, docs "Spatial queries": houses and big objects block, low ones are passed
over) plus the terrain under the line every 600 units (at most 16 samples: a hill above the
line, eye height 85, hides the target). The answer is kept for the scan interval (0.25 s): one
ray per pair per scan, whatever asks.

**Aim spread** (`Simulation::aim_spread`): `(1 - accuracy) * max_spread` radians (`max_spread`
0.2); beyond the weapon's effective range it grows by `falloff` times itself per further
effective range (a pistol at 48 m misses by twice what it does at 24 m), at most 1.2 rad. The
error is triangular (small errors likelier) and drawn twice, sideways and up or down.

**A shot** (`Simulation::fire_shot`): from the muzzle (85 above the ground, 90 from a car) to the
target's chest (72; a lying person 25; a vehicle or object its middle), turned by the aim error.
The ray runs past the target (at most twice the distance, at least 3000 more), cut where it goes
into the ground, and is walked in pieces of 2000 through the spatial index (persons, vehicles,
houses, objects), nearest first:

- **Persons** (hit circle `body_radius` 30): hit where the ray passes their height (111
  standing; lying persons are passed over unless they are the target). The **hit zone**
  (`HitZone`) comes from the height: above 94 head, below 52 legs, between them torso, or an arm
  when the ray passes farther than 0.6 of the hit circle from the middle; a lying target is
  always hit in the torso.
- **Houses**, **vehicles** (height 95 when unknown) and objects at least `big_object_radius`
  (300) wide stop the shot and take its damage (their height from the footprint as in line of
  sight; a target is always as tall as a person). Cars are full cover (play observation, 2026-12-17);
  a `vehicle_pass` above 0 makes them thin cover like small objects.
- **Thin cover** (smaller objects): the shot goes through with `object_pass` (0.6) of its
  power, damages the cover, and stops
  when below `min_power_share` (0.2) of its power. The first pierced cover is reported.
  Objects lower than 15 (plazas, kerbs, flat decals) are passed over.
- `event::ShotFired`: shooter, target, `hit`, origin, impact (3D), `hit_zone` (0 none, 1 head,
  2 torso, 3 arms, 4 legs: a contract with the client), `pierced` and `pierce_point`, and the
  travel time (distance / 40000 per second). The shot is resolved in the tick it is fired;
  the travel time is only reported.

**Damage to a person** (`Simulation::shot_wound`): power times the zone's factor (head 4,
torso 1.5, arms 0.6, legs 0.8), and bleeding of the zone's rate (head 15, torso 6, arms 2,
legs 3 health per second) scaled by the power left after cover. Then, in order:

- **Ballistic vest** (`PersonState::vest`, 0..1, torso only): the vest stops
  `vest * (1 - vest_piercing)` of the hit. When that is at least `vest_stop` (0.5) the hit only
  bruises: the rest of the damage, no bleeding. A rifle round (piercing 0.7) goes through a
  0.85 vest with 75% of its damage and bleeding. A person gets a vest from the prototype
  (`OEVest`, formats/e4p.md) or a script (`OEPolice::SetVest`); a squad police prototype
  (SquadType 2) with at least 100 Shot resistance counts as wearing a 0.85 vest, and its Shot
  resistance then is not also applied.
- **Shot resistance** of 100 absorbs the first 100 damage of each shot. OpenEmery scales
  new bleeding by the fraction of damage that gets through. A fully absorbed shot
  causes no new bleeding.
- `PersonSystem::wound` adds the bleeding (at most 40 per second) and hurts (reason Shot).
  Bleeding: see "Casualties".

**Damage to things** (`Simulation::shot_damage`): a vehicle loses fire energy (0.02 per unit of
power: a pistol hit 2 of 100; at 0 it is destroyed, `event::Destroyed`, through
`FireSystem::damage_energy`); houses and objects only count the power in
`CombatState::shot_damage` (nothing breaks yet). A hit or pierced object gets the scripts'
`Damaged` / hit event like the hit target.

**Actions:**

- `Shoot` (one order fights to the end): walks toward the target until it is in range and seen
  (it stops as soon as a scan sees it; at a hidden target in range it walks half the way and
  looks again; up to 3 tries), takes aim `aim_time` (0.6 s) unless aiming, then fires at its
  interval until the target is down (a person injured, a vehicle out of energy) or, at a vehicle
  or object, `object_burst` (3) shots were fired. `continuous_fire` off (legacy) fires once. A
  shot from auto targeting or return fire does not chase: it ends when the target is out of
  range or sight. The order fails at a target that is already down.
- `FistFight` (walks up, hits every `fist_interval` for `fist_rounds` rounds, or until the target
  is down), `Throw` (walks into `throw_range`, winds up `throw_time`; stone: hurts persons near
  the point; molotov: adds heat to every object within the radius through the fire system;
  flash grenade: used up, no effect yet), `EquipWeapon` (draw: a pistol, a rifle stays;
  holster), `PrepareAim` / `AimEnd` (`CombatState::aiming`, reset by holstering).

**By themselves:** only where a script enabled it, as in the original (play observation, 2026-12-15):
`EnableAutoTarget(true)` (`CombatState::auto_target`) for people, `SetAutoShoot(true)` with a
rifle for getaway cars; both are off by default. Every `scan_interval` (0.25 s) such people, if
armed (pistol or rifle in hand, or a gangster without equipment) and idle, pick a target they can
see and push a `Shoot`: gangsters hit `Squad` persons, squad members `Gangster` persons, the
primary target first (any role); of the others the six nearest are checked for sight, nearest
first. The psychologist (person type 9) only with `ShootAtPsychologist`. `Simulation::aim_target`
is what scripts see as `GetAimTargetID` (-1 when none). Gangsters with an attacking behaviour
fight by themselves without it ("Gangsters and crowds").

**Return fire** (`CombatRules::return_fire`, an OpenEmery improvement, on by default; off in
`legacy()`): an armed person that is shot at (hit or missed) with an empty action queue (no
order) shoots back at the shooter.

**Police take on shooters** (`BehaviourRules::police_respond_range`, 3000; project decision,
2026-12-17; off with `return_fire`): when someone who is not squad fires, idle squad people within
the range who see the shooter (`sees_target`) and hold a gun, or have an enabled `DrawWeapon`
command, draw and shoot at the shooter until it is down. Busy units (any queued action: a
player's order, a treatment) keep to it.

**Context-aware running** (`BehaviourRules::alert_running`; project decision, 2026-12-17): a walking
person runs at twice its walking speed (`run_factor`) while `PersonState::alert_until`
lies ahead, or while its health is below `low_health` (0.4) of the most. `Simulation::update_alerts`
sets it every tick: for `fight_memory` (60 s) the shooter, the target and the hit person of a shot
and both sides of a fist blow; for `shot_alert_time` (10 s) everyone within `shot_alert_range`
(2000) of where a shot was fired and half that of where it landed; and, at the scan interval,
everyone within `danger_range` (1500) of an armed gangster. A person that shoots or sprays while it
walks (a kept action), carries, leads, is carried, led, arrested or injured never runs. **Not yet:** fire
as danger.

With dynamic squad speed, the approach to boarding, picking up or using equipment,
treatment, cooling and extinguishing also counts as urgent. The simulation looks
past moves, turns, waits and animations to the next task. A queued command targeting
a vehicle counts as a locker or boarding visit, an inference for scripts that implement
these operations themselves. An ordinary move alone still uses walking speed.

**Not yet:** houses and objects do not break from shots, flash grenade effect, the stone as an
object (`SetStoneThrowLifeDuration` is stored only), `ShootOutOfGetawayCar`, drive-by animation; combat
stats and the vest are not read from prototype files other than `OEVest`.

## Arrests and fights

Arrests, resisting and fist fights (`oe/sim/arrest.hpp`, `src/sim/src/struggle.cpp`;
`SimSetup::arrest`, `ArrestRules`). Tests: `tests/sim/test_arrest.cpp`.

**The arrest** (`cmd::Arrest`, legacy `PushActionArrest`), as the original plays it (play observation):

1. The officer walks up to the suspect (follows it if it walks off, gives up after `max_tries`
   = 4 arrivals out of reach: `ArrestFailed` Escaped) until it is within `reach` (150).
2. It faces the suspect and the resistance is rolled (below). If it complies, the officer
   takes hold for `take_hold_time` (1.0 s, the length of the `arrest` clip, 999 ms in
   `adult_anim.vmo`): the suspect stops, drops its queue, turns its back to the officer and is
   brought evenly to where it will be held. Its `PersonState::arrest_by` names the officer; its
   orders are refused. Event `ArrestStarted`.
3. The officer holds and leads it (`leading` / `led_by`, `arrested`): event `Arrested`. The
   suspect stands `hold_forward` (38) straight in front of the officer (`hold_side` 0), with the
   officer's rotation; it walks as fast as the officer (its `speed` is the officer's, for the legs'
   clip) and goes through doors with it. In `arrest` and `arrestidle` the officer's hands reach
   about 31 ahead (measured on the clips with the person skeleton) and a person's back is about 7
   behind its middle, so the hands are on the suspect's back; the views draw the held person at
   the same point. Before this the offset was 40 ahead and 45 to the left, and the suspect stood
   beside the officer. During pickup and escort, the suspect follows terrain at the hold
   point. Indoors or when the officer is more than 10 units above or below the terrain,
   the suspect follows the officer's height instead, including in a ladder basket.
4. `Release`, `PutInVehicle` (putincar) and PutInBase work as before.

A link (`link_only`, PushActionLinkPerson) takes hold at once and is never resisted. An injured
officer lets go (`ArrestFailed` OfficerDown while it was taking hold).

**Resisting** (an OpenEmery extension; never in the original, whose arrests always succeed): only
a person a script gave a resistance resists (`OEPolice::SetArrestResistance(person, chance,
modes)`, `cmd::SetArrestValue`). At the start of each try it resists with that chance, times
`resist_decay` (0.5) for each time it resisted already, by a mode picked evenly from its modes;
`SetArrestOutcome` forces the next one. A person that gave up, is injured or is only linked never
resists. Each resistance raises `ArrestResisted` (`GetInt()` = the outcome).

- **Shove:** it pushes the officer off; the officer staggers back `shove_distance` (120) over
  `shove_time` (0.8 s) and the arrest fails (`ArrestFailed` Shoved). The suspect stands for the
  shove, then carries on.
- **Fight:** the suspect fights the officer to the end; the officer fights back until the suspect
  gives up or goes down, then takes hold of it (the arrest comes back after the fight; a beaten
  suspect does not resist again).
- **Flee:** it runs off (the `Flee` action, 2.2x walking speed, `flee_range` 2500 from the officer)
  with `flee_head_start` (1 s) before the officer follows.

**A suspect on the run** (it fled from the arrest, or bailed out of a getaway: `PersonState::fleeing`
or a `Flee` action) is chased: the officer runs at `chase_run_factor` (2.4) times its walking speed,
checks the route every ten ticks (half a second at 20 Hz) after moving, and
catches the suspect within reach. The arrest stops the flight. The pursuit
tests cover a side interception and a chase from behind where the suspect
keeps running beyond the first 4000 units. The officer gives up
(`ArrestFailed` Escaped) only once the suspect is `lose_range` (3500) away. `max_tries` counts only
for a suspect that walks off. (Until 2026-12-21 the officer walked to where the suspect had been
and gave up after `max_tries` such walks, about 5 s behind a running suspect.)

The legacy `fight` flag of PushActionArrest (the base game sets it for gangsters) is stored on the
action (`Action::agent`) but makes nobody resist unless `fight_flag_resists` is set (off, so the
base game and BFERF play as in the original). `ArrestRules::legacy()` turns resistance and
fighting back off.

**Fist fights** (`cmd::FistFight`, legacy `PushActionFistFight`): the attacker walks up (within
`fist_reach` 90, following up to `chase_time` 8 s once it was engaged), faces the target and hits
every `fist_interval` (0.8 s) for `fist_power` (40). The one hit:
- gives up when it is not of the squad and below `give_up_share` (half) of its health: it stops,
  faces the winner, raises its hands for `give_up_time` (10 s; `GaveUp` event, `PersonState::gave_up`,
  orders refused) and is arrested without resisting. A fight that is not to the end stops at a
  person that gave up.
- fights back if it is a gangster or of the squad and has nothing to do or is not a player's unit
  (`fight_back`, an OpenEmery improvement; off in `legacy()`): a `FistFight` until the attacker gives
  up or goes down, starting half a round later so the blows alternate. A player's busy unit carries
  on with its order.
- otherwise turns to the attacker and cowers (a short `Wait`), then goes on.

Police against gangster and gangster against gangster work the same way; the `fistfight` /
`fistfightpol` / `streetfight` clips are 4.0 s long and `fistfightend01/02` 2.17 s
([legacy/animations.md](legacy/animations.md)).

**Phases for the views** (`ObjectState::struggle` with `partner`, `Simulation::struggle_of`;
`OEPolice::GetStruggle`): `Arresting` / `BeingArrested` while taking hold, `Leading` / `Led`,
`Shoving` / `Shoved`, `FistStrike` (the `strike_time` 0.4 s after a hit) / `FistGuard` (in reach,
between hits) / `FistHit` (the one being struck), `GaveUp`. Replicated with the mover fields
(protocol 20).

**Script events** (OEEvent; `GetObject()` = the suspect, `GetOther()` = the officer):
`ArrestStarted`, `Arrested`, `ArrestResisted` (`GetInt()` = `ARREST_*` outcome), `ArrestFailed`
(`GetInt()` = `ARRESTFAIL_*` reason), `GaveUp` (`GetOther()` = the winner, if any).

## Gangsters and crowds

Gangsters act on their legacy behaviour, people gather in crowds that riot, and a person can be
made an active shooter (`oe/sim/gangsters.hpp`, `src/gangsters.cpp`, `src/crowds.cpp`). What the
original's behaviours mean: legacy/behaviour.md "Gangsters". Rules: `SimSetup::gangsters`
(`GangsterRules`; `enabled = false` only stores behaviours, as before). This state is the
server's alone (`Simulation::npc()`): it is not replicated and needs no protocol; clients see
its effects (actions, shots, roles, aim targets).

- **Who acts:** persons with the gangster role whose behaviour a script (`SetBehaviour`) or the
  engine (rioters, free play) set. A gangster nobody set waits: behaviour 0 is ATTACKALL, and the
  base maps place gangsters that wait for their script (**likely**). CIVILARMED and CIVILUNARMED
  start nothing (the missions script them). The role civilian switches all of it off.
- **The look:** every `scan_interval` (0.25 s), spread over the ticks, each looks for a target it
  sees (`line_of_sight`, at most 8 tests) among the 24 nearest persons, the primary target first,
  and pushes `Shoot`, `FistFight` or `Throw` before what it was doing (`ActionInsert::Insert`, so
  a walk or path resumes; a fight under way or a script's order that is not a walk, path, wait,
  turn or animation is left alone). The target is the aim target (`GetAimTargetID`) for that
  look. Hostages, hidden people, vehicle occupants and people down, carried, led or
  arrested are excluded. Psychologists require `ShootAtPsychologist`. A guard inside
  an open house can engage squad members in the same building. A shot cannot hit a
  person on the other side of the entrance. The simulation treats the interior as
  one room for this check, so internal partitions do not provide ballistic cover.

| Behaviour | Targets | Range |
|---|---|---|
| ATTACKALL (0) | squad and civilians | `sight_range` (8000); walks into shot range |
| ATTACKSQUAD (1) | squad | `sight_range`; walks into shot range (charges) |
| ATTACKSQUAD_SMART (8) | squad | its shot range only; below `smart_backoff_health` (half) it flees from the target to its shot range |
| GUARDHOSTAGE (2), GUARDPASSAGE (3) | squad | within `guard_range` (2000) of its post and its shot range; walks back to the post when farther than `guard_leash` (400) |
| FISTFIGHT (7) | squad | `melee_range` (1500); drops its weapon |
| THROWSTONES (6) | squad | `melee_range`; one stone per `stone_interval` (10.5 s) |
| THROWMOLOTOV (9) | squad vehicles first, then the squad | `molotov_range` (2500); one per `molotov_interval` (20 s) |

  The post is where the guard stood when it got the behaviour. A gangster that is fleeing
  (script or its own wounds) does not look. All numbers are **likely**.
- **Civilians:** an attacking gangster (one with a target) makes civilians within its
  `civils_flee_range` flee, unless a script set `SetCivilsFleeing` or a range of 0
  (`civils_flee_attackers`); civilians within `shot_panic_range` (2000) of any shot flee from the
  shooter. Hostages stay.
- **Crowds** (`Crowd`, `cmd::SetCrowd` with a `CrowdOp`; the game only): a sorted member list, a
  leader (a member; the first one when it leaves), a mood 0..1 that changes by `mood_rate` per
  second and rises by `crowd_arrest_anger` / `crowd_hurt_anger` when a member is arrested or
  goes down (who then leaves). Recruiting: once a second up to two idle civilians within the
  radius join until the size is reached and walk to within `crowd_gather_radius` of the centre
  (the leader); with a riot kind they become rioters. A brawl crowd's fist fighters hit each
  other when no squad member is near. Rioter (Fists, Stones, Molotovs, Gun) = role gangster with
  FISTFIGHT, THROWSTONES, THROWMOLOTOV or ATTACKSQUAD (Gun arms it); calming = role civilian,
  behaviour 0, attacks dropped, weapon put away. Disperse: members calm down and flee from a
  point; the crowd ends. A crowd's molotovs catch with its chance and wait its interval.
  Script events: `CrowdMood` (object leader, user crowd, extra 0..4 = the mood's quarter,
  value mood) when the quarter changes, `CrowdEnded` (user crowd, extra 1 when dispersed).
- **Active shooter** (`BehaviourSetting::ActiveShooter`, value = how far it looks, default
  3000; `ShooterSurrender`, `ShooterSightAngle`): the person becomes a gangster with a weapon and
  every look shoots a squad member within `shooter_threat_range` (1200), else the nearest
  civilian it sees, else a squad member. With nobody in sight it walks to the nearest civilian it
  knows within twice its range, else `shooter_roam_step` (1500) on at random. Seeing
  `shooter_outnumbered` (3) squad members, one that surrenders drops its weapon, stops and turns
  CIVILUNARMED (it waits for the arrest; also below `shooter_surrender_health`); one that does
  not runs from the police and holds that cover for `shooter_hold_time` (45 s), shooting only
  what comes into its shot range. It ends when down, arrested or gone. Civilians within its range
  flee when it shoots. Events: `ActiveShooterStarted`, `ActiveShooterVictim` (other the victim,
  user the count), `ActiveShooterCornered` (other a policeman, user how many it sees),
  `ActiveShooterSurrendered`, `ActiveShooterStopped` (user 0 switched off, 1 down, 2 arrested,
  3 gone; extra victims). This is OpenEmery's design (D-134); the original has only the
  free play's running amok.
- **Free play** (`spawn_gang_event`, numbers from the mode file: distances in metres x100, but `InfectRadius` in world units, **likely** both):
  `EFPRunningAmok` makes a civilian an active shooter (ReactionRange, ShootRange, Spread as
  accuracy, ShootPower in per cent, ShotDuration, SightAngle, ResistanceShot); `EFPRowdy` a fist
  fighter that starts on the nearest bystander within MaxDistance; `EFPBecomingMurderer` a
  gunman that shoots the nearest bystander within MaxDistanceToVictim, then fights the police;
  `EFPDemonstration` a crowd that recruits up to MaxDemonstrants within MaxAttractRadius, whose
  mood rises to 1 in MaxMolCockTime without police near (then its leader throws molotovs) and
  falls to 0 in CalmDownTime with police near (then it disperses); `EFPRiotMob` a stone-throwing
  mob of MinMobSize..MaxMobSize within InfectRadius led by a molotov thrower (ChanceMolotovFire,
  MolotovPause); `EFPPunchFest` a brawl of MinPunchFestSize..MaxPunchFestSize within InfectRadius.
- **Scripts:** `namespace OEPolice` ([modding/openemery-api.md](modding/openemery-api.md)).
- **Not yet:** taking cover behind objects (SMART and the shooter only keep distance or run),
  shooting from vehicles by behaviour, gangsters in houses (they do not look out), barricading
  doors, the original's exact ranges, a gangster symbol tied to the behaviour.

**What the client sees** (docs/presentation.md "Combat"): `ShotFired::hit_zone` is 0 (none or an
object) or the `HitZone`, with the bit `kHitZoneStopped` (0x80) when a vest stopped the round (no
bleeding, no blood shown); `pierced` / `pierce_point` the first cover it went through. Shots, fist
hits and throws reach the client as `Snapshot::recent_combat_events`, bleeding persons as
`Snapshot::blood`.

## Physics

Jolt Physics ([D-082](decisions.md)) behind `oe/sim/physics.hpp`. A body exists only for an object
whose physics a script switched on; the step runs at the end of the tick and writes dynamic bodies
back (position, rotation; `kUpright` is cleared once an object tips over).

| Legacy call | Becomes |
|---|---|
| `EnablePhysics` / `DisablePhysics` | `SetPhysics Enabled` (kinematic body / none) |
| `EnablePhysicsSimulation(..)` / `DisablePhysicsSimulation` / `IsPhysicsSimulationEnabled` | `Simulating` (dynamic; the bools are ignored: **unknown**) |
| `FreezePhysics` / `UnfreezePhysics` / `IsPhysicsFreezed`, `SetPhysicsStatic` | `Frozen`, `Static` (static body) |
| `SetPhysicsVelocity`, `GetPhysicsLinearVelocity(0, v)`, `SetPhysicsPosition`, `GetPhysicsPosition`, `GetPhysicsMass`, `SetPhysicsFriction` | `Velocity`, `Position`, `Friction`; world units per second, kilograms |
| `ApplyForce(body, point, force)` | Applies a force at a world point for one update. Only body 0 is available. The native command also supports impulses. |
| `AddExplosionForceField(name)` | `cmd::ExplosionForce`: 15 m radius, 15 m/s at the centre, any name (**likely**) |
| `SetCollisionMode`, `DisableCollisionResponse` | layers: NOWORLD ignores the ground, NOEXTERNAL/NOINTERNAL bodies, NONE (-9) both; NORESPONSE and `DisableCollisionResponse` make the body a sensor |
| `HasPhysicsCollision`, `ActivateOBBCollision`, `GetOBBCollision`, `EnableOnContactCallback` | contact flags of the last step; contacts become `event::Contact` |
| `StartPhysicsEvent(n)` | Schedules one event after n physics steps on an enabled body. Delivery is at the end of the tick containing the deadline. Disabling physics cancels it. |
| `CheckCollision(pos)` | the object's shape at `pos` against the ground and other bodies |
| `IsPhysicsObjectFloating` | The dynamic body displaced liquid on the last physics step. See [Water and air](#water-and-air). |

Mission scripts receive `OnPhysicsEvent` from the simulation.
`SetCollisionResponseByForces` only stores its threshold. Bodies use boxes and require
explicit activation. Map scenery, decks and houses lack automatic collision bodies.
`ReplacePhysicsObject` and `GetPhysicsAngularVelocity` are pending. Sleeping bodies make no contacts, so
`HasPhysicsCollision` is false for a body at rest.

### Hitched vehicles

`cmd::HitchVehicle` and `cmd::SetHitchAxle` (the game's own; scripts use `OEVehicle::Hitch`,
[modding/openemery-api.md](modding/openemery-api.md)), in `src/sim/src/hitch.cpp`. Nothing here is
taken from the original, which has no such thing.

The follower is `Mover::loaded_on` its leader, so it cannot act and every collision, routing and
crash query leaves it out. After `follow_tow` each tick it is placed so that its hitch point sits on
the leader's. Its heading points from where its rear axle was towards the pivot, kept within the
angle limits; its pitch keeps that axle near the ground. Chains are placed front first. Clients
need nothing new: they get its position like any vehicle's.

Not done: collision of the follower, its footprint in routing and parking, reversing as a trailer
would, joints between rigid bodies.

### Vehicle bodies

Any number of ground vehicles driven straight at speed and handed to rigid bodies as they touch
(`vehicle_body.hpp`, `src/sim/src/vehicle_body.cpp`). The engine does the physics; who crashes, how
fast, and what a blow means (injury, trapped people, wrecks, sounds) are scripts'
([modding/openemery-api.md](modding/openemery-api.md), `OEPhysics`). All numbers are **choices to tune**
(`VehicleBodyRules`); nothing here is taken from the original. All commands are the game's own.

| Command | Does |
|---|---|
| `SetVehicleBody` | registers the vehicle and stops it; length, width, height, mass, centre of mass, `crumple_ends`, `crumple_sides` (values <= 0 are worked out) |
| `LaunchVehicle` | drives straight along its heading at a constant speed (0 to 2500, 144 km/h), ignoring roads and orders; registers a default body if needed |
| `SetVehicleGrip` | how hard the tyres hold along and across the wheels (default 640 and 1000 units/s2; 0, 0: not at all) |
| `ReleaseVehicleBody` | back to ordinary driving at once |

- **States:** registered (stands or drives by orders), launched, dynamic (a rigid body). While launched
  or dynamic a vehicle's orders are dropped, its heading follows the body and a trapped person goes
  with it.
- **What gets hit:** every registered vehicle and every other ground vehicle, parked or driving: visible, not
  loaded, not in the air, with collision. It is given a default body the tick before it would be touched
  and is shoved, released and reported like the others (a scene on it is cancelled). One that was driving
  loses its orders and stays where it came to rest; both events say so (`driving`), so that a script can
  decide what becomes of it. Traffic keeps its orders if the two meet at less than 120 units/s
  (`struck_speed`) or overlapped already. The side or end of it that faces the other gives way as far as
  the other's bodywork does, less if they meet more slowly than that one was sent off. Only vehicles near
  a launched or dynamic body are tested.
- **Refused:** a missing object, not a vehicle, aircraft, hidden or unplaced, loaded on another, not on
  the ground (bodies), a bad number, launching one that is still rolling.
- **Size and mass:** length and width default to the footprint. Height is the top of the prototype's
  collision shapes, without any 62 units times width / 83 for a wider vehicle (40 to 250); only the
  shapes the simulation was given count (the prototypes the map places). Mass is length x width x height
  at the density that makes a 180 x 83 x 62 car 1400 kg (600 to 20000 kg). Centre of mass at 22/62 of
  the height. `crumple_ends` and `crumple_sides` (0 to 45, at most a quarter of the length or width) shrink the rigid
  body at front and rear and at the sides: with the depth of the dents to come, dented cars touch instead of
  leaving a gap. Only shrink what will be struck: two narrow bodies meeting head-on slide past each other.
- **Hand over:** a launched or dynamic vehicle looks 2 ticks ahead. It and whatever vehicle it would
  overlap become dynamic bodies with their speeds; a launched one also when it would run into a static
  obstacle more than 25 units high. Obstacles within 1900 units of a new body become fixed boxes, shared
  between bodies and removed with the last that needs them. About 62.5 units are a metre, but `physics.cpp` counts a unit as a centimetre, so gravity is
  1.6 times too strong at this scale. The bodies hardly rub on the ground (friction 0.01).
- **Bridges:** the bodies' ground is the bare terrain, so before the first launch every street that runs
  above it becomes a fixed surface (`add_bridge_decks`): between the cell centres of the walk grid, one
  cell wider than the street, as high as the nearest map path up to 40 units above it (maps draw some
  streets a little under the bridge one sees). An edge with a drop of 60 units or more beside it gets a rail
  50 units high, whether the map shows one or not. Holes of up to 4 cells in the streets (maps have them
  where a bridge meets its bank) are closed when the same height goes on behind them. Made again after a ladder adds a bridge. A vehicle more
  than 100 units under a deck is under the bridge and stays on the terrain there ("Under bridges").
- **Tyres:** once it touched something (or after 0.3 s), each of the four wheels of an upright vehicle
  pushes against its motion over the ground, up to the grip (1 g is 613 units/s2). On its side or roof
  there are no tyres and friction is 0.4.
- **Blows:** `event::VehicleImpact` for every contact of a dynamic vehicle with another or with scenery
  (not the ground) in a tick in which its velocity changed by 60 or more: the other vehicle (none for
  scenery), a point on its bodywork and the direction into it, both in the world for where it stands at
  the end of the tick, and `delta_v`. A blow from above or below has a zero direction. The event is not
  replicated.
- **Letting go:** a dynamic body is released when it and all dynamic bodies within 1000 units stood
  (below 10 units/s) for 0.75 s, or 12 s after it became one. A launched vehicle that meets nothing is
  stopped and released after 10 s. Each raises `event::VehicleAtRest` (`settled` false when time ran
  out). Released vehicles stand where they came to lie and have no body. Removing, hiding, loading or
  changing the prototype of a vehicle drops its body silently.

### Vehicle damage

`src/sim/src/vehicle_damage.cpp`; values **choices to tune**.

- `DentVehicle` (world point, direction, depth) bends the body: the point moves onto the side the blow
  came through (from sill to window height), depth is clamped to 0..60. A blow within 24 units of an
  older dent deepens it; at most 6 per vehicle. `Snapshot::vehicle_dents` sends them to every client
  (presentation.md "Dents"). They stay until `RepairVehicle`, removal or a new prototype.
- `RepairVehicle` also puts back parts a scene took off and forgets the scenes done.
- `ThrowDebris` (point, direction out, change of speed up to 2500) raises `event::VehicleDebris`, which
  reaches clients in `Snapshot::recent_combat_events`.
- `Simulation::door_crush` says what the dents did to the first door of use Person: the opening runs 62
  units backwards from the door's position, from 0.2 to 0.75 of the body's height; a grid of 6 x 4 points
  on that side of the undamaged box goes through the dent maths of the picture (`model::dented_point`).
  `push` is how far towards the centre line, `shorten` how much shorter. Without a person door, `push`
  is the deepest dent. When that counts as jammed is a script's rule.
- `FreeEnclosedPerson` takes the trapped person out, visible: beside the person door (70 units out, 130
  where a door fell beside the vehicle), else on a free side of the vehicle. Legacy `UseShears` works
  independently of it.

### Clear runs

For a script that sends a vehicle straight somewhere (`src/sim/src/clear_run.cpp`; `OEQuery`):

- `clear_run(from, to, width, ignore)`: a strip up to 2000 wide and 20000 long is free of walls and
  large objects (more than 25 units high), standing vehicles (but `ignore`), slopes above 0.12, water,
  off-map ground and bridge decks. It asks about ground, not roads.
- `road_junctions(centre, radius)`: road nodes with three or more arms, nearest first, at most 64.
- `road_arms(at)`: headings of the streets leaving the road node nearest to `at`, at most 8.

The same map and query give the same answer.

### Actions of mods

`OEAction::Push` (`cmd::PushCustomAction`, the game only) queues `Action::Type::Custom`
(`custom_action.hpp`, `src/sim/src/custom_action.cpp`). `Action::other` is the target, `value` the seconds
left, `phase` 0 walking up, 1 turning, 2 working. It walks or drives until the gap to the target's bounding
circle is within `reach` (the way is planned again when the target has moved 150 units; a walk that ends up
to 120 units short still works), turns to the target, then counts down. An aircraft and a vehicle that
cannot drive (ladder set up, hoses) cannot walk up. A person's clip goes into the pose's action-clip slot
while it works, and the viewer loops it.

The simulation keeps a record of every pushed action beside the queue. At the end of each tick, after the
script events (also when paused), it compares them: an action no longer queued was finished (marked when
removed as done) or else cancelled; a unit that is dead, injured, arrested, carried or led, that went into a
vehicle after starting, or whose target is gone has the entry removed there. Calls are made after the
comparison, so a callback may push the next action. No record, no work.

`OEAction::NameAt` gives the engine's actions their `EAction...` class names; `IsCurrentAction` also answers
to a mod's own name.

### Joint scenes

Several people work in step on a vehicle, person, object or house: walk to places around it, start together and play clips
through timed phases while a part comes off (`scene.hpp`, `src/sim/src/scene.cpp`). Scenes come from the
mods' `OpenEmery/scenes.toml` (`model::SceneDef`, format below) and run only when a script asks
(`OEScene`); a game without the file has no scenes, state or snapshot entries. Legacy `useshears`, the
enclosed person and mission scenes are untouched. The server runs them, clients draw the snapshot; what
is cut off stays off if a scene ends early. Distances and times here are **choices to tune**.

- **Join** (`cmd::JoinScene`, the person's owner or the game): the person takes a free role whose
  equipment it holds (roles that want equipment first). Its actions are replaced by a walk to the
  role's place, a turn to the vehicle and `Action::Type::Scene`, which waits. Refused: unknown or
  finished scene, a person who cannot act (dead, injured, hidden, inside something, held) or has
  `protected` actions, no free role for it or already in one, another scene on the vehicle, a vehicle
  that moves, burns, is hidden, loaded or launched or rolling as a body, or lacks a named part (`door`: the
  first door of use Person). Any standing vehicle can take a scene: which fits (say, whether the doors are
  jammed) is the script's rule.
- **Start:** when every role is filled and each person waits within 60 units of its place. All phases
  run on simulation time; the clip of each role is in `Snapshot::scene_actors` with one start time.
  The people keep holding their tools.
- **Parts:** a part appears in `Snapshot::vehicle_parts` when a phase first moves it, with the
  vehicle's pose at that moment; `ground` is the ground under its end place. While a phase moves a
  part, the people move by the same horizontal change and face the way they go.
- **Other end:** if the place where a roof or child part ends is taken (`place_free` with the vehicle's own
  size) and the mirrored one is free, the part goes there (`x` turned round), decided when the scene starts.
- **Fall** (`move = { part, fall = true }`): the part is not carried. It goes into `vehicle_parts` with
  `fall` set, to tip over its lower outer edge and land flat right beside its place (`ground` is taken 30
  units outwards). It counts as landed: a cancelled scene lets it finish, later moves leave it.
- **Stand** (`stand = { <role> = [x, y] }`, anchored as the role's `at`): the role walks there in a straight
  line over the phase, facing the way it goes, and faces the vehicle's middle when it arrives. Without a
  clip of its own it plays `walk`. A role that a phase does not move turns to the vehicle's middle at its
  start if the phase before moved it. Not in a phase that carries a part.
- **Events** (`event = "<name>"`): at the end of the phase scripts hear `SceneEvent` with that name. Taking
  the trapped person out is such a script's `FreeEnclosedPerson`.
- **Other than vehicles** (`SceneDef::on`): the role places are relative to the object's position and
  heading; there are no parts and no door anchors. A person must be alive, not carried, led, hidden or
  inside anything, and still when joined; 30 units of movement end the scene. An object must be still and
  not burning, a house only there and visible. In `SceneRun`, commands and events `vehicle` is that object.
- **End:** the waiting actions are taken off, the scene is remembered as done for that object.
- **Cancel:** `cmd::CancelScene` (the game, or the owner of one of those helping), or an actor that
  dies, is injured, hidden, removed, loses the equipment, gets another order or cannot reach its place,
  or a vehicle that moves, burns, is hidden or loaded. Everyone is left idle; parts not yet lying drop
  flat where they are in 0.5 s. A later run skips the phases about parts already off (their
  events are still raised). Removing the vehicle or changing its prototype drops all its scene
  state and parts.
- Scripts hear `ScenePhase` and `SceneEvent` (`user`: the phase), `SceneDone` and `SceneCancelled` through
  `OEEvent`, with the vehicle as object and as text the scene name (`SceneEvent`: the phase's event name).

**File format.** `[scene.<name>]` with `on = "vehicle"` (or `"person"`, `"object"`, `"house"`), `roles`, `parts` and `phase`. Positions are
in vehicle space (x forward, y left, z up). A role with `from = "door"`, and a door's `to`, are measured
from the door with y outward, so one file fits both sides.
- `roles`: `{ name, equipment, from, at }`, at most 8.
- `parts`: `{ name, part, height }`, at most 4; `part` is `door`, `roof` (cut at `height`, a share of the
  vehicle's height) or `child:<name>`.
- `phase`: `{ name, seconds, clips, move, stand, event }`, at most 16, run in order. `clips` names one clip
  per role (`all` for the others, none: idle). `move = { part, to, lay, fall }`, `to` being the offset from
  the part's place on the vehicle; `lay` brings it flat onto the ground.
- A scene with a bad role, part or move is left out with a warning; numbers are clamped (0.1 to 120 s,
  2000 units). An unknown key is warned about and ignored. The reader is full TOML 1.0, so each inline
  table is on one line. A later mod's scene of the same name replaces an earlier one.

## Spatial queries

`sim::SpatialIndex` (`oe/sim/spatial_index.hpp`) is a sparse uniform grid over the ground,
one map of cells for each of persons, vehicles, houses (open ones too) and other objects, so
a query for vehicles never walks persons. `World` owns it and keeps it at every create,
remove and `set_position` (O(1) each), so it is never stale. It follows from positions and
kinds alone: it is not saved, not hashed and never sent over the network. Hidden objects and
owners are not indexed; queries test them inside the walk. Cells are 1/32 of the map
(256 to 8192 units), 1024 in a world without a map. Virtual objects are polygons of the map,
not objects: a query takes one as its area and never returns one.

`oe/sim/queries.hpp` has the reads over it (radius, count, k nearest, box, line of sight),
ordered by distance then id; a filter may ask for a tag ("Tags"), tested on each candidate
of the walk. `Simulation` adds those that need more: virtual areas (the same
test as `IsCollidingWithVirtualObject`), `driving_distance` / `driving_time` and
`nearest_by_road`. Route queries use `plan_move` on a stand-in mover. Vehicle estimates
follow streets and account for heading and reversing. They skip live obstacle collection,
lane checks and detours. People use the mesh when available and aircraft fly straight. The cache keeps
answers for one tick, keyed by start, destination, movement class, indoor status, heading,
speed, traffic status and pursuit status. See `namespace OEQuery` ([modding/openemery-api.md](modding/openemery-api.md)).

Line of sight is coarse: a house, or an object at least 1.6 m across, is a circle of 0.7 of
the circle around its bounds, as high as the bounds, looked at from 1.6 m. Terrain is not
looked at. A thing that contains either end does not block.

The fire module keeps its own sorted list of fire sources for spreading (`fire.cpp`): they
are points, several to an object and some without one, and the order they are visited in is
part of its results. It shares the index's cell arithmetic (`cell_coord`, `cell_key`).

## Navigation

### Under bridges

Where a street runs more than 112 units (`kUnderBridge`, a person's height) above the terrain
there are two levels of ground, and a point's z says which one is meant:

- **The rule** (`ground_height_near`): the terrain if z is more than 112 under the deck and at
  most 50 under the terrain; else the deck (`ground_height`, as everywhere else). So a height
  nobody set, below the terrain, still means the deck. A script's `Vector` with z = 0 on a map
  whose terrain is at 0 there does mean the ground beneath: that is the ground at that height.
- **Picking** (`MapGeometry::ground_hit`): a ray meets a deck only from above; one passing
  beneath goes on to the terrain.
- **Orders:** the server keeps the click's z, `cmd::MoveTo` turns it into the deck's or the
  terrain's height, and approach, door and get-out spots stay on the level of what they belong
  to.
- **Moving:** walkers and vehicles stay on the level they are on; ramps lead up, as they are
  under 112 above the terrain where they start. A drive between the two levels goes by the
  roads, never straight. The nearest street for a place at a bridge is one on its level
  (others count 1500 units farther). The nav mesh has both layers; queries take the layer
  nearest in height.
- **Limits:** one deck per place (the highest street); walking obstacles and terrain areas
  set on a column apply to both levels; scripted terrain edits change the upper level only;
  without a nav mesh, walkers and straight drives do not look for a ramp.

A street's height reaches half its width past each of its points, and the higher one counts. Where a
wide, steep ramp meets a flat deck this makes one step: above 24 units nobody on foot can walk up it.

In AUBMP's harbour, every point of street S19 lies at −781 while the terrain and parked trucks
are at −857. Following the street height there raised vehicles by 76 units. At map load the grid
and road graph subtract a constant offset when an entire street sits more than 20 and at most
80 units above dry, level terrain. The street and terrain must each stay within one unit of
their starting heights, including samples between street points. Water, ramps and high bridges
keep their authored heights. This is a heuristic. A deliberately raised flat platform on level
land within this range can look the same.

### Vehicles: the road graph

- Built from the map's streets: one node per street point; where two streets cross
  at the same height (z within 150), both segments are split at a shared node (also
  where one street passes through another's point); a street end within
  max(60, the other street's half width) of another street joins it with a short
  edge, as wide as the narrower of the two (with a motorway's width, the lane of a slip road's
  last stretch lay 400 units beside it, D-152). Bridges stay apart from the roads below them.
- Streets mostly over water (water cells of the nav grid) are waterways, a network
  of their own for boats (KH's river `Fluss`).
- Routing: the nearest point of the network to the vehicle (within 4,000 units;
  an edge along the vehicle's heading wins over a crossing one up to 80 units nearer, so
  a vehicle in a junction starts on the street it drives on) and to the target, A* between
  them over virtual start and goal points on their edges. Leaving through the end of the
  start edge behind the vehicle costs half the straight-line distance extra, capped at
  3,000 units. Both ends are seeded and the search cannot double back over the start edge.
  A clear target in reversing range behind a slow vehicle bypasses the graph. Route points
  under 30 units apart (a crossing split into several nodes, a join's stub) are merged.
- Following: progress along the route by projection (on to a later segment that is
  clearly nearer when a corner is cut; never backwards), then tracking a lane (below; before
  2026-12-21 pure pursuit, which cut across the road and weaved) offset into the right-hand lane (`+0.5 × half width`), the middle with
  `Response::LightsAndSiren`, the left lane while overtaking. Road routes and paths
  using fallback street widths check for a solid median when planned. If a vehicle-wide strip along the centre hits
  static collision geometry and the parallel right lane is clear in that section
  (up to 500 units), the leg keeps to the right even with a siren and excludes overtaking.
  This is a heuristic. A single pole can also trigger it. A vehicle already in that lane
  skips the sideways join to the blocked centre.
  The lane ahead is a curve:
  at each corner the lane lines of the two legs meet where they cross (on a right turn
  before the junction's middle, on a left turn after it), rounded with the vehicle's
  turning circle (a quadratic curve through the crossing, its ends at most half the next
  leg and what is left of this one away), so the vehicle turns in before the corner.
  When the intersection would put the corner more than three lane offsets along the
  incoming line, the two offsets blend at the node. This avoids spikes at width changes.
  Before, each leg's lane ran on to the junction's middle, and right turns overshot by
  half a lane and swung back. The look-ahead is half the speed in units, 120 to 450
  (a chase: a quarter, 150 to 300). The aim must lie outside
  both turning circles: at a tight corner the vehicle looks further along the route
  (up to 3 turning radii more) until it does, so it takes the corner as tightly as it can
  instead of shunting. On road routes the vehicle steers its front axle onto the lane curve (a Stanley
  controller, "Vehicles: local driving"); pure pursuit on the aim is kept for a lane more than
  400 units away or an aim more than 1.2 rad off the nose. Turning is limited by the turning radius: the yaw rate is the
  speed divided by it, so a vehicle turns only as it rolls and never on the spot (a
  standing vehicle used to keep turning while it waited). The radius is 180 units for
  every vehicle (`kTurnRadius`, **ours**: project decision: one good-enough radius,
  not one per vehicle). A vehicle following a map path (`FollowPath`: traffic, a path a
  script set) keeps the authored sharp bends. Its heading change per tick is limited
  by the distance rolled on a radius of 0.6 wheelbases. Collision slides use the same
  radius with a small allowance.
  This keeps a right turn from flipping the car round in one tick. A pursuit uses 0.75 of the usual
  180-unit radius. Speed depends on response mode, steering and curve grip (below), the end of the
  route, the free way the local planner found, and the gap to the vehicle ahead, looked for
  along the lane curve so a vehicle just round a bend is seen (a
  spatial hash of vehicles, 1,024-unit cells). Speed is negative while backing up.
- Reversing (project decision: vehicles must be able to go in reverse): a destination at most
  1,200 units away and within 70 degrees of straight behind is driven to backwards
  (`Mover::backing`), the rear steering towards a point on the route behind it, at most
  250 units/s (0.4 of the top speed; 80 while steering hard), braking for the end. It
  stops backing when the end swings past 100 degrees off the rear or more than 1,500 away.
  Not for chases or map paths.
- Turning: when the way on lies behind (the aim more than 92 degrees off the nose, or
  inside the turning circle), a slow vehicle makes a three-point turn: it backs up for up
  to 3 s with the nose swinging towards the aim, and drives on once the nose is within 46
  degrees of it (or, after 0.5 s, the aim can be reached forwards within 92 degrees); near
  the end it parks instead. A vehicle circling
  its end point for 3 s parks. (This replaced driving in circles round such
  points.)
- Vehicles check the full oriented rectangle against live vehicle and pedestrian positions
  and individual solid shapes. Each step samples translation and rotation with at most
  25 units of corner travel between samples. A vehicle spawned inside a shape can take a
  step that reduces the overlap. This also applies during reverse moves and recovery.
  A step refused by a vehicle,
  a building or a prop first tries a little more or less steering or a small sideways ease
  (`Simulation::slide_step`), only as much as the wheels allow in that step (extra turn up to
  the step over 0.4 of the length, sideways up to 0.3 of the step), so a grazed corner or kerb
  does not stop a vehicle and a standing one cannot wriggle out of a box. A vehicle whose
  prototype says `Collision = 0` (`UnitPrototype::collision`, `Mover::collides`; KH's
  parking marker `pos_maker.e4p`) is driven through.
- Queued: a vehicle held back by what is ahead (the gap to the vehicle ahead, a
  junction, a collision) is `Mover::queued`. A vehicle standing for reasons of its own
  (parked, at work, arrived: not queued) is shifted past sideways within the road (and
  80 units of its edge) when it stands partly in the way. On authored paths the
  sideways move must fit the body inside the road and stay on this side of a median.
- Overtaking, in the left lane, only when no vehicle comes the other way within 1,200
  units (and nothing stands in that lane within 600; `oncoming_clear`), not within a
  length + 400 of the end: a vehicle standing for reasons of its own after 1.5 s; a slow
  one (moving, under 0.6 of the top speed, same way, not queued) after 3 s behind it;
  with siren, whatever holds it up. It lasts until the overtaken vehicle is behind,
  unless traffic comes within 500. Queued vehicles are never overtaken by normal traffic:
  queues stay single file.
- **On a siren call** (`Mover::siren_call`, the approach included) a vehicle overtakes anything
  slower than 0.6 of its top speed within 800, queued or not, without first slowing down for
  it, when nothing comes within 900; it stays out while there is another slow one to pass on
  its right, so a whole queue is passed at once. Never across a median.
- **A siren does not wait its turn at junctions:** it takes the next junction from braking
  distance + 400 (from at most 700 away), so the others stop before it, unless another siren
  holds it or something on its own approach is still ahead. It keeps to its right-hand lane
  like everyone else (2026-12-28; before, sirens and chasers drove the middle of the road).
- **Traffic makes way** for a siren (or a chase) coming up to 900 behind it, or towards it:
  an unowned vehicle moves over to the kerb and stops once there, if that leaves the siren
  room to pass, outside junctions, for at most 20 s; else it creeps on at 60
  (`Mover::making_way`). `oe.response.yield` = false on the responder turns this off.
- Junctions (three or more streets meet; nodes close together count as one): one
  vehicle at a time. A vehicle claims the next junction on its route when it is
  within braking distance + 150 of its edge and the road up to it is clear (so a
  vehicle in a queue never holds the junction the queue waits for); the others stop
  before the edge. A holder blocked for 4 s loses its claim. This is an all-way stop
  (lights add to it, below); the original's right of way is an open question.
- **Traffic lights** (`src/sim/src/traffic_lights.cpp`). Maps name them: an object
  `traffic_<junction>_<group>_<seconds>` (a light mast, or only a sign) belongs to a group,
  and the virtual object `traffic_<junction>_<group>` is the group's stop line, a thin strip
  across the incoming lanes (BFERF, Montana; Em4.exe reports a light without its virtual
  object). **Ours, likely not the original's exact timing:** groups with parallel stop lines
  share a phase (all parallel: odd and even groups take turns), green lasts the largest
  `<seconds>` of the phase, then 3 s yellow and 3 s all red. Lamps show the state
  (overriding `EnableTrafficLight` on these objects at the next change). Only unowned traffic
  without emergency lights stops, only on the way in; a waiting car claims no junction and is
  not cleared away as jammed. The stop lines are tested as geometry: the walk grid's 64-unit
  cells are wider than some of them.
- **Road rules** (`src/sim/src/road_rules.cpp`, D-173; ours): only on roads drawn in the editor, which hand
  the simulation `model::MapRoadRules` and their junctions' arms. Unowned traffic keeps to its lane and
  limit, gives way or stops as the junction says (main road, priority to the right, or to the left where
  traffic keeps left, all-way stop), waits for people on crossings and overtakes a slower vehicle where the
  line allows and the way is clear. Ordered vehicles use the lanes, bus and emergency lanes for those allowed
  there; with lights and siren they are not bound by any of it. Maps without such roads behave as before.
  Whoever is let into a junction stays noted there until it has left, also while it backs up or stands. The
  next one may roll in once those before it will have passed where the ways cross. A vehicle held up inside
  lets others go whose way it does not stand in, and goes on when they are through. Waiting for one's turn
  counts a quarter towards the 30 s after which stuck traffic is removed. A small crossroads passes about 0.27
  vehicles a second at the prototypes' own speeds (before the change below), so four road ends sending a car every 15 s
  each fill it; the default is 20 s (measured with `oe-sim bench --traffic`, 300 s, 2026-12-28).
- Deadlocks: two vehicles in each other's way settle who goes first by priority
  (`Simulation::drive_priority`: in a chase 400, lights and siren 300, another response 100,
  a player's 100, not traffic 20; equal: the lower id). When the other one stands, the second
  backs up for 1.5 s after 0.8 s blocked, and then gives way (`Mover::yield_time`, 4 s:
  it stays put while the first passes); the first waits 4 s before it backs off in turn. A
  vehicle against a wall backs off after 1.5 s (an evader: 0.6 s). A vehicle crossing in
  front is waited for. A stalled vehicle driving to a point can try local hybrid A*
  after 2 seconds. Every recovery step still checks collisions. A player's vehicle that has stood
  for 15 s without getting 150 units further may leave the street it is on for another, once per
  order; after 60 s its move order ends (`Simulation::stranded`). Waiting for a vehicle that is
  itself on its way does not count. Other vehicles can remain blocked indefinitely, including when
  every camera moves away.
- Waggons coupled behind a vehicle and what it carries are never in its way; vehicles
  loaded on or inside another are not in the collision index.
- On the ground: a vehicle stands on the terrain under its wheels (4 points at 0.4 of
  its length and width; on a crest, not into it) and tilts with it; on a road, each wheel
  takes the higher of the terrain and the street deck so bridge crossings transition
  smoothly without dipping into the bank (streets more than 80 units below the terrain
  keep their own height as tunnels).
  Tilted vehicles are not `kUpright`; drawing blends their rotation between ticks.
- Off the network: targets closer than 800 units are driven to straight if the
  ground allows. Otherwise the vehicle drives along the roads to the point nearest
  the target, then leaves the road if the target is at most 1,500 units away and the
  straight line there is passable for its class, else parks on the road. (Play
  observation: "distance + terrain"; the exact rule of the original is **unknown**.)
- Aircraft (`MoverClass::Airplane`) fly straight and ignore the ground.

### Gliding and parking

`parking.cpp`. How the original parks is in
[legacy/behaviour.md](legacy/behaviour.md#parking-ctrl--right-click): drive, glide the rest,
then move clear of what is in the way. KH does it in its scripts with three engine calls,
which are real here, so its `move.script` runs unchanged:

  Limits are true to the size of the roads: 50 km/h is 694 units a second (`model::kRoadUnitsPerKmh`). The map's own traffic
  drives that fast even where its prototypes are slower (500 by default). Units on orders and legacy maps keep their speeds.
  A single lane that merges into another road's lane is a junction too: the road has priority, and both stop lines lie where the
  two lanes come nearer than 3 m to each other.
- **`cmd::MoveToPoint`** (`GameObject::PushActionMoveToPoint`, action class
  `EActionMoveToPoint`): the unit glides in a straight line into the present place and
  rotation of another object at the given speed
  (script m/s × 50). Each tick covers the share of what is left that one tick is of the
  time left, so place and rotation arrive together and evenly; the rotation turns along the
  shortest way (quaternion slerp; tilted objects of the missions keep their tilt). A ground
  vehicle turns at most half a turn a second (`kGlideTurnRate`, **ours**), so a slow glide
  of a few units still turns smoothly. Speed 0: there at once. The target gone: the action
  fails. Ground vehicles stop at the last clear pose and fail the glide if a solid object,
  another vehicle, a person or open water blocks the way. Only scripts can order a glide.
  An installed ladder or connected hoses keep a vehicle put, as for `Move`.
- **`Simulation::place_free` / `nearest_free_place`** (`Game::FindFreePosition` for a
  vehicle): a place is free when the unit's footprint (length × width, facing the given
  way) fits entirely on passable mesh polygons. We clip the polygons against
  the oriented rectangle and sum the covered area. Each tile caches polygon
  bounds in world XY when installed or rebuilt. A bounding box check skips
  distant polygons before any rotation or clipping. This catches narrow strips
  inside the body, even across tile seams. Collision shapes at vehicle height
  block walls and props, leaving garage interiors available. Houses without
  shapes retain their bounds unless the prototype disables collision.
  The disabled case matters at Fuchsburg's second ramp, which the hospital's
  bounds cover. On maps without a mesh the grid checks nine samples and
  colliding houses use their bounds. Boat and shore searches check obstacles
  at the water or bank height so overhead structures can leave room beneath.
  Other vehicles block placement
  except hidden, loaded or non-colliding ones and the unit's own waggons.
  People step aside.
  A positive-radius vehicle search outside the playable area can keep its
  centre if a street leads inside within 1,500 units (see scripted arrivals
  below). If occupied, a nearby point outside navigation must also have
  a way in. Vehicles and solid obstacles still block placement.
  The search keeps the heading and tries rings 25 units apart, points about 25 apart on
  each, nearest first. The circle search for other objects and `FindAvailablePosition`
  collects possible blockers once from the spatial index, including their ground radii.
  A person checks only other people and walkable terrain. The KH splitter and
  standpipe tests load the station's collision shapes as the server does. With only
  the building footprint the grid would block the whole garage.
  Every ring tests 12 directions, including a final
  ring at the requested radius if it falls between steps. Placement rings stop at
  3200 units (128 vehicle rings) to bound work for extreme script radii. Houses without
  usable bounds supply no fallback rectangle. Explicit collision shapes still apply.
- **`GetSpeed`** is the vehicle's top speed (see "Script speeds"): KH keeps it in a childID while
  it glides slowly and restores it after.

KH's `MoveToOrient` (Ctrl + right click with a vehicle selected) places the marker,
selects it so the player can turn it (`TurnTo`), drives the vehicle there (`PushActionMove`),
then `command_frei` glides it in (`PushActionMoveToPoint` at its top speed, at 0.3 m/s
when within 50 units), and when the glide ends, or at the latest 2 s later (a helper
object's timer), takes the marker's rotation (`SetRotation`), asks `FindFreePosition`
within 500 units and puts the vehicle there (`SetPosition`). Before this, the vehicle
stopped behind its own marker (driven round as a vehicle), the glide did nothing (a stub)
and `GetSpeed` of a standing vehicle was 0, so `command_frei` never reached its last step
and set the vehicle's top speed to 0.3 m/s.

### People: the nav grid

People route on the navigation mesh when available (see "Plan: a navigation mesh").
The grid supplies terrain and obstacle rules for the mesh, the fallback search,
bridge heights, road coverage, traffic closures and local lane checks.

Where a building or prop has collision shapes, only those of them at body height block
walking. The mesh checks the oriented boxes against whole 16-unit cells, including
thin doors between cell centres. Only the fallback grid widens walls to 80 units.
Without shapes the map bounds supply the footprint.

A prototype's surface type (`TerrainNameN`) decides whom its shapes stop: where the type
lets Civilian and Squad in, they are no walk obstacle, and where it lets Car, Truck and
SquadCar in, no obstacle to ground vehicles (**likely**, from the data: `Barricade` is the
usual value, and the others are on floors, helipads, street pieces and gates). Unknown
types block. The LA mod's `fire_station_gate` is `Road`, so its shapes allow passage.
The script (`LAFireStation.script`) closes and opens
the way by setting the terrain of a virtual object under the gate to `Barricade` or
`Freely Accessible`. The LA map places these gates posed `closed` over `Freely accessible`
areas, so until a script first closes one, movers pass through it. Whether the original does
the same is **unknown**.

In Manhattan, `fs_gate023` has a single `Barricade` box across the bays of Engine 54
and Ladder 4. The script changes the terrain of `fs_gate02` and `fs_gate03` out on
the street, leaving the box across the exit. OpenEmery infers a movable panel from a
standalone object with both `open` and `close` clips and just one box at least 60 units
tall and four times as wide as it is thick. Starting `open` or `opened` removes the box
from pathfinding for walkers and vehicles. Stopping the animation or switching to a
different pose restores it if the object is visible and still in the pathfinder.
This changes clearance immediately, without tracking the panel through the animation.
Separate terrain restrictions and the building's own walls still apply.

- Cells of 64 units over the terrain (512 × 512 for a 32,768-unit map). Each cell has
  a terrain type with a speed factor per mover class (`model::TerrainTypes`, from
  `Specs/terrain.xml`; 0 = may not enter). Built in three steps: the map's area grid
  (outside, land, water); then the map's virtual objects whose terrain type restricts
  someone (barricades, "No vehicles", "Deep Water", diver zones...); then streets,
  which make their cells road over land and water (bridges), but not over areas that
  restrict the road (gates, barricades). Types that let both cars and boats in (e.g.
  "Freely accessible", used for script areas) change nothing.
- "Starts outside the playable area" means its middle or a corner of its body is there
  (`NavGrid::reaches_outside`), for this and for the drive in to the nearest street: BFERF
  stages its Kripo car 11 units inside the western edge with half the body over it.
- When a vehicle starts outside the playable area, the lane probe accepts
  other outside cells along its approach. It still checks gates, obstacles and
  traffic. Inside the playable area the usual boundary checks apply.
- Grid fallback: A* over 8 neighbours (no cutting corners), cost divided by the speed factor,
  octile heuristic, a budget of 150,000 expanded cells; the result is shortened by
  line of sight. Searches reuse their buffers and do not allocate in steady state.
- Heights (`ground_height`): the terrain, or a street's height where the street runs more
  than 20 units above the terrain or over water (a bridge), after the offset check above.
  Before, every street cell
  gave its one height, so people and vehicles stepped above and below the drawn ground.
- Obstacles (`NavGrid::add_obstacle`, `Simulation::add_obstacles`): the land cells whose
  centre lies in a building's footprint (inset by 40 units for doors, capped at a
  quarter of each half-extent so narrow buildings stay solid) or a solid prop's become
  the type "Obstacle" with the land's speeds, but
  Civilian, Squad and Animal may not enter. Vehicles, roads, water and areas are
  unchanged by the grid. Ground vehicles use explicit shapes and fallback building
  footprints. Prop bounds alone can include enough empty space to block street access.
  Explicit body-height shapes take priority over folder and bounds heuristics. With
  no shapes a prop counts when it is at least 80 units high, stands on the ground
  (bottom at most 80 above it), is at most 3,000 across, lies less than 20 % on street
  cells (bridges, road pieces), and its prototype folder is none of trees, bushes,
  plants, particles, children and vehicle parts, dummies, debris, street, highway,
  bridges, railway, signs, lanterns, traffic lights and equipment (**ours**: the
  prototypes' "router collision" flag of the original is not found yet; `collMode` is 4
  on nearly all).
  Hiding an object (including pickup and hidden accident scenes) or removing it
  takes its obstacles out of the router. Showing it restores them unless a script
  removed it from the router. A person standing on an obstacle starts its walk
  from the nearest free spot within 1200 units. If none exists the walk fails.
- `MoveGroup` spreads people on rings 90 units apart. Ground vehicles keep the common
  destination. When a drive starts, including a script move or the final leg after a purchase,
  the simulation reserves a place in line behind vehicles already headed there. The line
  follows the nearby street or the approach direction off road. Spacing accounts for vehicle
  size. The search tries behind the click, then ahead, then to either side. Each direction
  extends up to three vehicle lengths or 1200 units, whichever is greater. This keeps a
  blocked queue from sending responders several blocks away from a call.
  Followers check every ten ticks for places freed by redirected units. Entry lanes
  use following distance instead. Scripted `MoveToPoint` manoeuvres keep their exact targets.
- A ground vehicle sent beside a street (within the road, or up to its own width past the edge)
  parks parallel to it (maintainer): `Simulation::park_along` ends the route with a lane change and
  a straight piece of 0.6 × its length + 100 units along the street. Before, the last leg ran
  slantwise from the lane to the click and the vehicle stopped at that angle. On a street that is
  too short (under 300 units the same way) or whose verge is blocked it still ends slantwise.
- **Options → Mods → OpenEmery → Park on road shoulders** (`oe.park_on_shoulders`, on by
  default) puts shared stops near the right edge of a wide enough road where the vehicle fits.
  Turning it off keeps the line. The host sets this before loading the map.
- A person whose walk (`Move`, `MoveWithHose`: script moves and orders alike) starts towards a
  point where another person stands, or where another person's walk ends, goes to the nearest
  free spot instead: rings 45 units apart around the point (up to six, the first free passable
  spot of the nearest ring, nearest the walker). So people a script sends one by one to one
  place (KH's demonstration, `FOXDemo.script`) stand side by side, as in the original
  ([legacy/behaviour.md](legacy/behaviour.md) "Civilians"). People passing by, carried, led, in
  a vehicle or a house do not count. The search also checks standing ground vehicles.
  A locker marker inside the body or within the walker's radius is projected out from
  the nearest side, with 22 units of clearance. A marker at the vehicle's centre
  uses the side facing the walker. If another responder occupies the spot, the ring
  search still checks the vehicle footprint. When stepping aside for another
  person or sliding around a vehicle, walkers check the step and the way back to
  the route. Vehicle detours and skipping covered waypoints also check line of sight
  on the mesh, falling back to the grid when necessary.

### Vehicles: joining the road

A vehicle more than 30 units beside a street's centre line does not have to drive to the
nearest point of it. If that point is not ahead (more than 35 degrees off the heading), it
joins at the first point of its route that is, at least 300 units away, within 2500 units of
route, meeting the road at under 60 degrees and with a free straight way there
(`Simulation::join_ahead`). With no such point (the target is behind) the route is unchanged.

### Vehicles: side-on to the route

A player's vehicle standing or crawling side-on to its route (more than 69 degrees off both
the point it steers at and the road) backs up while turning until it is within 29 degrees,
for at most 3 s, then drives on.

### Vehicles: obstructions on the road

The lane is checked for buildings, props and parked vehicles along the whole route.
Slow traffic with an active order (up to 30 units/s) counts within 2,400 units
of the start. Faster traffic enters the
snapshot only within 900 units plus both half-lengths. Driveways and final approaches
use full footprint checks. Planned manoeuvres already check the vehicle's turning pose.

`Simulation::clear_road` first asks whether moving over sideways within the lane, as far as and no
faster than the driver can (`choose_lane_shift`), gets by: most of what stands at the kerb needs no
more, and a planned manoeuvre is slow. Else it tries a detour from 350 units before an obstruction
to 300 past it, or from the vehicle to the street when the way out to the street is what is blocked.
Where the next street's lane starts more than 250 units from the last one's end, the ground between
them is checked too. If traffic prevents a complete route, the planner retries against permanent
obstacles alone. Live collision checks, passing and local recovery handle traffic as the vehicle
reaches it. Only a remaining obstruction closes the edge for another road search (up to six, and
none after 60,000 poses). When every one is obstructed the vehicle goes as near as it can; it
refuses only if it cannot get anywhere. Traffic following map paths and chases skip the lane check.

### Vehicles: local driving

`src/sim/src/vehicle_local.cpp` (D-145). Every land vehicle that drives a route of its own
(not traffic on a map path, not a boat, ship or aircraft) plans the next stretch of its lane
itself, every 0.15 s, so it keeps a small clearance from what is beside the road and passes
what stands in it without bumping into it.

- **The lane** (`Simulation::LanePath`): the lane curve of "Following" as a polyline of up to
  96 points with distances along it, from the vehicle on as far as
  max(look-ahead + 3 turning radii + 600, braking distance + 300).
- **Choosing a sideways shift** (`choose_lane_shift`): the vehicle's footprint is moved along
  the lane, shifted sideways by a candidate amount, every 40–90 units (0.6 of its half length),
  as far as max(750, min(1200, 1.6 × speed + its length)). Each sample is tested against the
  walk grid (its four corners), buildings and props (`static_obstacles_`), standing vehicles,
  and in a chase moving vehicles too, where they will be at constant speed. A shift is
  eased in over distance, not time: at most 0.27 sideways per unit driven (about 15 degrees;
  0.36 in a chase, `lane_shift_slope`), and the footprint is tested turned by the angle it
  has while moving over. (Until the play-test of 2026-12-21 the offset moved at a fixed 150
  or 360 units/s and the footprint was tested parallel to the lane: a car at moderate speed
  swung 40–60 degrees across the lane and put its nose into the planters at the kerb.) Two margins:
  touching (0, `hard`) ends the free way, coming within 30 (`soft`) is avoided when it can be.
  The probe includes its last point, even when less than one step remains. It tries
  shifts of ±20, 40, 70, 100, 140, 190 and 250 from the current target, clamping each
  side to the exact limit so a narrow gap between trials is considered. On the right
  the limit is the
  kerb (the body stays on the road), on the left up to 0.35 of the road's half width
  past its middle line (the whole road in a chase or with siren); a vehicle off the road ±80. The cost prefers
  a small shift, the current one, and the longest free way. A chosen shift is held 1.2 s
  (keeping it does not renew the hold), then the vehicle goes back to its lane as soon as that
  is clear. The local probe can disregard an initial contact to look for a way out.
  The final collision check requires each overlapping shape to become less deeply embedded.
  Parked cars stay in the probe while the rear passes them. Vehicles with orders
  behind or beside it going the same way,
  queued ones, its towed load and its quarry in a chase are left out. On a siren call moving
  and queued vehicles going the same or the opposite way count in the choice of shift (as
  seen driving at 0.7 of the top speed or more), but not in the free way, so a car ahead that
  cannot be passed is followed rather than braked for as a wall. Crossing traffic is waited for.
- **The free way** (`Mover::lane_free`): what the best shift leaves, counted down as the
  vehicle drives between checks. The vehicle is never faster than it can stop in it (25 units
  short), and creeps on at 60 when it is gone, so the collision check (sliding, backing off,
  recovery) decides at the last moment.
- **Steering on road routes** (Stanley): the front axle, half a wheelbase ahead of the
  middle (wheelbase 0.6 of the length, at least 100), is held on the lane. The wheels point along the lane's heading 0.12 s ahead (10–120 units)
  plus a correction for the planned sideways shift and atan(2.5 × lateral error / (speed + 120)), limited to the turning
  circle. A car on a straight street therefore drives straight down its lane; pure pursuit
  (aiming at a point ahead) turned towards the point and overshot, which made getaway cars
  weave and hit the kerb. On a player's ordinary road route a short chord through the
  look-ahead point blends the headings of consecutive curve samples. A start or target
  within 15 units of the driven lane need not merge from or park beside the centreline.
- **Pickup**: on a clear road a player unit without an explicit acceleration setting
  can reach cruise in 0.55 s. This is a tuning choice, not an original-game measurement.
  The speed target still includes braking, grip, approach and traffic limits. Following a
  map path, overtaking, avoiding nearby traffic, reversing and chasing keep their own rates.
- **Response turns**: a road unit responding with lights alone or lights and siren
  keeps 100% of its speed target through a clear bend. Neither steering angle nor
  upcoming curvature lowers that target. This does not force a minimum speed:
  passing, obstacles, traffic, a turn back toward an aim behind the vehicle,
  planned manoeuvres and the final approach still limit it. Steering radius and
  collision checks are unchanged. This is a tuning choice, not a retail measurement.
- **Other driving**: at each point of the lane the radius of its curve sets a speed,
  √(grip × radius), with grip 450 units/s² (a chase 900); the vehicle brakes in time to be at
  that speed there, and for route corners beyond the lane by the old angle rule.
  Map paths and entry lanes use the angle rule throughout. Their one-unit corner rounding
  radius would cap even a gentle bend at about 21 units/s and trip the jam timer.
  For braking and arrival the remaining distance includes at least the lane visible
  ahead, so a patrol can leave its starting point even when its loop ends there.
- **Counting** (`Simulation::driving_stats`, `DrivingStats`): steps refused at walls and props
  and at vehicles, slides, lane shifts and yields, and the two last resorts: `ghosts` (NPC
  gridlock) and `phasings` (unstuck player vehicles).

Measured with `oe-sim drive-check` ("Debugging traffic") on KH Next Gen's free-play map, 8
chases of 60 s from random streets, the Audi getaway against the FSTW police car (2026-12-21,
before and after this change):

| | seed 5 before | seed 5 after | seed 9 before | seed 9 after |
|---|---|---|---|---|
| getaway: average speed, units/s | 314 | 306 | 332 | 394 |
| getaway: time standing | 13.3% | 15.1% | 15.0% | 4.7% |
| getaway: time off the road | 10.1% | 3.0% | 13.0% | 5.6% |
| getaway: weaves per 100,000 units | 209 | 93 | 177 | 69 |
| police: average speed, units/s | 120 | 303 | 143 | 385 |
| police: time standing | 68.8% | 25.6% | 68.9% | 13.4% |
| police: weaves per 100,000 units | 181 | 74 | 97 | 53 |

One start of seed 5 is in a corner of the map with hardly a way out and accounts for most of
its standing in both. Traffic on map paths is not measured by it.

After a play test the same day (a getaway put its nose into the planters at the
kerb) four more fixes went in: the gentle, yaw-tested shift above, the short departure check
("Pursuits"), the shift hold that never ran out, and the rejoin search of a stuck vehicle
("Vehicles: leaving the road"). Measured on the reference laptop (its numbers differ from the reference desktop's
above) before and after them: seed 5 getaway standing 15.1% → 9.3%, police average speed
187 → 257 units/s, police standing 43.6% → 23.8%, steps refused at walls and props 1,070 → 50;
seed 9 getaway standing 16.5% → 7.8%, police 278 → 332 units/s, police standing
26.3% → 15.0%.

### People: vehicles and each other

A walker whose way to its next route point crosses a vehicle's rectangle (25 units of room)
within 200 units makes for a corner of it (`Simulation::walk_aim`). The vehicle it is going to,
or is already against, is not gone round. After 8 s of going round it walks straight. A
player's walker also sidesteps people right in front of it (`past_people`).

To keep NPCs cheap (those with no owner, traffic): they look for vehicles every fourth tick,
do not sidestep people, and NPC traffic gets no detour planning.

### Vehicles: searching on other threads

The server enables `SimSetup::async_planning`. After the short direct-drive check, a player's
land vehicle queues its search on one dedicated FIFO worker per simulation. The worker starts
on demand and reuses its own A* scratch space. It finds the road endpoints, searches the road
graph, joins the route, plans detours and retries blocked roads against the same snapshot.
Chases, traffic, boats and walkers still plan on the tick.

Hidden movers are omitted from the standing obstacles copied into each job. Hidden buildings
and props are disabled in the static obstacle set and removed from the walk grid. Only the server applies
results, in submission order, discarding replaced orders. Ordinary solo orders are due on
the following tick, plus one tick for each search still wanted before them (at most six), so that
ordering a group does not make one tick wait for all its searches. Recovery searches and
multiplayer keep the six-tick deadline. A solo
redirect holds the pose during planning, retaining forward speed less braking for the wait.
It only carries speed onto a compatible heading, never into reverse. A late search can
still stall that tick. Changes to pathfinder obstacles or area terrain wait for the queue
before writing shared navigation data. Shutdown joins the active search and drops queued work.

### Vehicles: leaving the road

A vehicle's route follows the streets (A* on the road graph). When that route ends more than 150
units from the target, or the final leg off the road is blocked, `Simulation::detour` plans the rest
with `plan_around` (`oe/sim/obstacles.hpp`): a hybrid A* over position and 32 headings counted from
the one it starts with, arcs forwards and in reverse (three-point turns; reverse costs double,
changing direction 200) no tighter than the turning circle, guided by a coarse distance field around
obstacles. For a point goal Detour also finds a corridor through the allowed terrain. The search
favours poses near its bends, with a penalty capped at 500. A blocked endpoint still permits a
partial approach. A rejoin along a line keeps the distance field to all its possible goals. The
vehicle follows the planned way exactly (`Waypoint::gear`, `manoeuvre`), slower in turns and in
reverse, turning evenly to the heading the plan gives each point (`Waypoint::heading`), so it takes
the poses that were tested.

The coarse distance field (`WayToGoal`, cells of 60 units or more, a cell being free if the
vehicle fits anywhere in it in one of four directions) counts what the ground costs, and ends
1,500 units past the start. When it does not come near the start at all, the search gets 6,000
poses instead of its full budget: one of the two is shut in.

For a final approach whose arrival circle is entirely off the road, the search counts the
unavoidable kerb cost in the estimate while still on the road. It drops out of the estimate
when the step pays it. This avoids exploring long stretches of street before trying the exit.
The check includes cells touching the edge of the arrival area. It does not apply to a lane
rejoin or when the coarse field cannot reach the start. A step that cannot improve the cost
of a known pose even on the cheapest ground needs no footprint checks. Otherwise the endpoint
price can still rule it out before testing the midpoint and sweep.

**Which street a place belongs to** (`Simulation::access`): the nearest one is often behind a wall.
If the straight way there is blocked, `GroundFlood` (60-unit cells, 2,400 units around) measures
the drive from the place to the streets, and the nearest by that is taken, for the start and the
target. When the route sets off more than 0.9 rad to the side or backwards, the turn is planned
too (`depart`).

A vehicle at the playable boundary may have a clear centre line while part of its body still lies
outside the navigation mesh. The first turn would fail the footprint check even halfway through the
step. In this case the solver first looks straight ahead or behind for a pose fully on allowed
terrain, up to one vehicle length away. With no rotation the two footprints cover that whole
movement. The vehicle drives this short leg with normal collision checks before steering onto the
planned route. The planner checks the whole footprint with 4 units of side clearance against
passable mesh polygons, the collision shapes of buildings and props and stationary vehicles and
people, which have the very box the driver's collision check gives them (`mover_box`; a person's is
not turned with them). Off the road costs 3 per unit and leaving the road 2500 once. The final
manoeuvre starts 600 units or more back along the street route, from the vehicle's lane, where it
fits, interpolating within a long edge. Shorter routes and trips without a road start the manoeuvre
at the vehicle. This retains the road around a block even when the destination is close across the
block. A blocked approach to the first street is repaired locally by `clear_road`, rejoining the
route beyond the obstruction. At most 60,000 poses for the final manoeuvre; if the target is not
reached the vehicle drives as near as was found, unless the street it leaves from gets at least as
near: then it stops there. A place to park along the street gets its lane change only while the last
piece up to it is free, so a blocked one is still approached from the street. Boats and ships do not do this. When a player
vehicle stalls while steering or driving a manoeuvre, it takes a fresh obstacle snapshot and
searches up to 20,000 poses, including reverse. The merge point is the first free place at least
1,000 units or three vehicle lengths along the remaining route, or the end if closer. The solver
tries up to 48 places 150 units apart. Outside a chase, a player unit can spend all 48 on one long
queue. It pays 100 to cross the kerb and 1.25 per unit off road during recovery, even when
drive-through recovery is disabled. Other searches for a way out try 12 places per leg and pay 600
and 3 respectively. If the vehicle already touches something, the second try lets it move out of
that only within 0.75 of its length of where it stands. The goal is not that one place but the route
from there on, about 2,500 units of it (`VehiclePlanRequest::goal_line`): the search ends on any
point of it, driving forwards. Both the direction of the final step and the vehicle's heading
must be within 0.7 rad of the street, including after any optional last arc. The route goes on
from the segment it joined (`VehiclePlanResult::goal_segment`). Aimed at one point, with any heading, a
getaway leaving a car park looped round to touch it and was left a hairpin onto the street from
there (2026-12-21). The vehicle drives the detour exactly and resumes the remaining route. A failed
search leaves the previous route and gridlock timers intact. A blocked manoeuvre more than 1.5
vehicle lengths (clamped to 400–800 units) from the end keeps retrying instead of reporting arrival
after 8 s. Searches are spaced at least 5 s apart on the same order and use the same worker as
initial planning. Commandable units on scripted patrols can also reverse and rejoin their path. A
nearby signal alone does not reset a unit's jam timer, even when the unit has no player owner.
Actual red lights and scripted stops still hold the unit. Ordinary map traffic does not trigger
recovery. Occupied getaways can recover on scripted paths even before pursuit. In a chase both the
getaway car and its pursuers recover.

### Map paths

Vehicles and persons placed on a map path follow it from the nearest point. A vehicle
already level with that point or past it, and less than 600 units beside the path (traffic
spawned in its lane), joins the line where it is instead: a leg sideways to the point was
never passed, and the vehicle flipped to and fro on it at its spawner.
Outdoor pedestrians keep clear segments and patrols wholly beyond a map edge as drawn. On the mesh they route around
blocked segments. They can skip up to three consecutive unreachable intermediate
points to rejoin a patrol. Ordinary pedestrian traffic can follow the authored
line as a last resort. Gangsters and fleeing pedestrians instead fail the action
if there is no walkable route. For a final point outside the playable area, the
solver aims for the boundary on the last segment. Montana's four pedestrian
escape routes lead out of town this way. A failed route does not fire
`OnPathFinished`. A traffic pedestrian recruited as a gangster remains available
for arrest when their orders fail or are interrupted. Successful path completion
can still retire them.
Closing a gate across a path also triggers replanning, including during flight. Path modes as the legacy `PathType`:
0 forward, 1 backward, 2 loop, 3 ping-pong (**likely**; see the e4m doc).

Vehicle paths have their own right-hand offsets (`MapEntity::widths`, one per
segment, [layout and evidence](formats/e4m.md#streets-paths-and-the-area-grid)).
A street can carry several paths with different offsets. At load time each path
gets a displacement per vertex. Straight legs use the right normal, corners use
the bisector with the average offset and a cap at sharp turns. The reverse
direction subtracts the displacement. Spawn position, clearance, heading, route
progress, steering, the coarse simulation and the HUD share that lane. No street
offset is added to it, even with a siren. A zero offset means drive as drawn.
Offsets outside 0–1024 units or nonfinite values are treated as zero.
Pedestrians use the original points. Script distance and nearest position use the
3D centre line. The nearest index selects a vertex. Indexed points use the forward
lane and backward paths start at the opposite end on the reverse lane.
`GetPathSpeed` reads the authored speed, defaulting to 5 when absent.

Only paths missing a complete set of offsets fall back to street widths. A
roughly parallel segment within 0.3 street half widths of the centre gets the
street's lane offset. Other segments stay as drawn. Junction claims still apply.

On map paths and entry lanes, steering tracks the vehicle centre along a circular
arc to a point ahead (pure pursuit, 0.22 seconds or 0.75 steering radii, whichever
is farther). Steering from beyond the front axle cut across the lane on long
vehicles. Speed still follows the turn angles and traffic ahead. The game-data
test drives short and long vehicles along free-play paths in isolation so queues
and signals cannot mask steering errors.

`SetCurrentPathSpeed(speed, step)` uses a target speed and a signed change per
path update. Zero step applies immediately, even while paused. A zero speed
holds the path without discarding its direction or remaining points. A nonzero
step changes speed on each unpaused update and stops at the target. Without
a front path action only immediate changes update the stored assignment.
See the [braking check](legacy/compatibility-checks.md#path-speed-and-arrival).

`SetObjectPath` remembers the assignment. For a vehicle set to `TrackVehicle`, it also
queues a rail run from the selected end of the path (**likely**, inferred from Montana).
The train follows the authored points and heights at path speed, independent of street
lanes, junctions and closed crossing terrain. It retains its separate `GetSpeed` setting.
Replacing or removing the assignment cancels that run. Pause and path completion
use the usual path actions and mission callbacks. The same run carries unowned boats,
ships and drowning people (flood currents). They join the current at its nearest
stretch from where they are, unless they are hidden or off the map, and are not moved
back to its start.

Montana's `DummyTrain` picks one of two tracks using the speed setting and never queues
`PushActionUsePath`. In a command-only run on the mission map, the locomotive completed
the track but had no wagons. The script looks up the wagon group by user data, initially
zero, while the map groups are numbered 1–5. The siren command later writes a sound
handle into the same field. The locomotive loop stays at its initial sample position
unless the script updates it.

`HasObjectPath(NULL)` checks for any assigned,
active or queued path (KH and Montana use this before cancelling patrols). A name
restricts the check, ignoring ASCII case. `GetObjectPath` prefers the assignment, then
the first path in the action queue. Passing a `Path*` preserves its index even when
two paths share a name. `PushActionUsePath` applies a positive top speed only when
the action starts. The direction argument is interpreted as true for forward,
false for backward (**likely**, from patrol and redirection scripts). A native
`FollowPath` without a direction uses the map mode. The last optional flag of
the `Path*` overload is still **unknown**.

### Flying animals on paths

The base game's crow, dove and seagull behaviours (7–9 on the animal role)
follow map paths directly over obstacles, crossings and traffic. Ground pigeons
(11) still walk. The prototype supplies the behaviour unless the map or script
overrides it. The path itself stays unchanged for other actors and queries.

**Height assumption.** In missions 1, 11 and 15, birds start 800 units above
terrain, even where the path rises higher. Some missions have points below
terrain. OpenEmery uses 800 as minimum clearance at spawn, at waypoints and
over ridges between them. It keeps higher absolute path heights. The exact
original flight curve is unknown. AUBMP's balloon uses the seagull behaviour
on a path close to the ground. Its basket is already about 240 units above
the model origin, which is independent of flight height. Set `OE_GAME_DIR`
and `OE_AUBMP_DIR` to test the full route with the mod's original terrain.

### Traffic

NPC traffic comes from the map's spawn points (`SimSetup::traffic`; the viewer's
and `oe-sim bench`'s `--traffic`), never from parked vehicles: parked vehicles
never start driving (play observation). Each active spawn point whose path exists
spawns, every `interval` seconds while fewer than `limit` of its objects are alive,
a weighted random choice of its prototypes at the path's start (its end for a
backward path), vehicles in the right-hand lane and only when no vehicle is within
500 units. A path set to delete its owner queues removal until all movers have stepped.
Spawn clearance uses the live spatial index after these removals, including vehicles
spawned earlier in the same tick. Spawned objects carry `kTraffic`, follow the path and are removed (event
`Removed`) at its end. The snapshot lists the traffic alive with its prototype, so
views create and drop what they draw.

Vehicle spawn points set the initial cruising speed of their own traffic, using
the [script speed](#script-speeds) scale of 50 world units/s per speed unit
(an inference, not a measured retail conversion for spawn points). A speed of
6 requests 300 units/s; 16 requests 800. Zero, missing or invalid values outside
the editor range (0 to 100) keep the vehicle's normal speed. This does not set
pedestrian speeds or replace drawn road limits, later script orders, braking or
collision avoidance. Resetting the speed restores the vehicle's initial value.

Maps can also place civilian cars partway along a vehicle spawn route. Montana's
mission map does this on ten routes. These cars retire with the stream at the exit,
retain their map IDs and use no spawn slots. They inherit the route's vehicle spawn
speed only if its active sources agree and the car is neither parked nor given
custom placement parameters. The snapshot omits them from the list
of newly spawned objects. A parked car or a unit on a separate patrol stays independent,
and so does a named map vehicle (a name other than "Unnamed"): scripts find it by that
name, so it is never traffic and stays at the end of its path.

**Stuck traffic and gridlock recovery.** The 800-unit progress test below is capped
at 15 seconds of travel at the vehicle's maximum speed so that a deliberately slow
stream is not considered stuck. Spawned traffic leaves on successful completion
of its final non-repeating path, or when its path fails. Untouched NPC traffic (spawned
vehicles and pedestrians, plus placed unnamed NPC vehicles following a map path) that
stays within 800 units (vehicles) or 300 units (pedestrians) for 30 s is removed
as stuck (`traffic_stuck`), unless held by a police roadblock. A vehicle queued behind
another vehicle gets 60 s. Both limits include additional time for red lights. Explicit
removal, path deletion flags and returns to base still work. A removed vehicle's
passengers and transports are reported as removed with it. Spawners check the chosen
vehicle's footprint in addition to the 500-unit spacing rule.

As a last resort against gridlock (`ghost_time`), an NPC vehicle jammed for 20 s behind
another driving vehicle passes through that one vehicle for 3 s (extended up to 10 s while
still overlapping). It never passes through people, parked vehicles or anything in a chase,
not while the police hold it or the queue it is in, and players' vehicles never do it (they
have "Unstuck vehicles" below). With that option disabled, a player vehicle can still
plan a collision-free detour around parked cars and rejoin its route.

**Failed way-around searches back off** (5, 10, 20, then 40 s) until a search succeeds or a
new route is planned, so vehicles that stay jammed do not search all the time.
The near-goal jam timeout only ends a move while the vehicle is still crawling
or shunting. A vehicle that has regained speed can finish its approach even
while the previous jam time is counting down.

**Unstuck player vehicles** (`SimSetup::unstuck_player_vehicles`, D-149). The host's
"Unstuck Vehicles" option, on by default (`oe-viewer --no-unstuck`). A player's vehicle
jammed for 15 s, not in a chase, drives through vehicles and people for at least 3 s and
until no vehicle is close and it is back on its route, at most 30 s. Walls, props and water
stay solid. A move order of a shut-in vehicle is not refused for the vehicles around it.

**Traffic advisors.** A stationary ground vehicle with legacy special lights closes the
road. Native [advisor groups](modding/vehicle-lights.md#traffic-advisors) can direct
drivers left, right, out from the center, or back. A closure or officer's redirect makes
a car turn 180 degrees in an arc or a three-point turn and follow the opposite lane of
its path. Arrows guide it past the vehicle and back to the remaining waypoints. The
driver checks room before committing, waits and retries when blocked, and checks
collisions while driving.

If a closure goes up in front of a standing queue, the nearest driver tries
progressively longer retreats before turning. If only the next car blocks a turn,
the driver requests a gap. Each follower uses the space behind it and passes the
remaining request back between nearby, aligned bumpers, even around a bend beyond
the sign's range. A parked vehicle, a player unit or a police halt stops the
request. Followers reverse a tick at a time with collision checks. The lead car
rechecks the whole turn with everyone present before moving, and the next driver
holds the gap until the turn is clear. The return route skips waypoints already
passed while reversing. Distances and manoeuvre geometry are OpenEmery choices.

Vehicle sizes come from the prototype's main model (`codec::legacy::vehicle_sizes` for
placements and `prototype_data` for new units). Its x extent is the length and y the
width. Child models, including POS markers, add nothing to those extents regardless of
visibility. Placed vehicles without a size in `SimSetup::vehicle_sizes` fall back to
the map bounds.
Walking, driving and the debug view use those sizes even for small stationary
units. Montana's fire station control panel (#242449) is a vehicle with collision
enabled. Its footprint measures 20.89 × 56.12 units. Valid dimensions are bounded
to 1–3000 units long and 1–600 wide.

**Walkers and vehicles** (`Simulation::walk_aim`, `outside_vehicles`): a walker whose way crosses
a vehicle takes the shortest way over the corners of the footprints nearby and makes for its first
corner. The boxes have fixed sizes, so walking along that way does not change which way is
shortest (choosing a corner by where the walker stands made them turn back and forth). A vehicle
can cover an intermediate waypoint, as at Montana's control panel. The walker then aims around
the vehicle towards the next uncovered point. It skips the covered bend only once the walk mesh
allows the shortcut. Steering still skirts the vehicle when the stand point is
right beside a door on the far side. In a crowded depot the six closest footprints supply
detour corners; the step itself checks nearby vehicles even if not selected for steering.
The same checks apply on an open house's interior mesh, with a tighter height tolerance so
vehicles on another floor do not block the walker.

The walker has an 18-unit radius. Recessed doors and scripted targets inside a parked
ground vehicle route to the exterior. Use and follow actions measure the approach to the body.
Boarding is a separate action; if there is no safe exit a passenger stays aboard.
Water and air rescues can still target their craft. A ground vehicle covering a waypoint
after planning remains solid. A step crossing its body or sliding into a wall or another
vehicle waits instead of completing the walk. After 20 consecutive seconds of obstruction,
the action fails instead of passing through the vehicle. An unobstructed step resets the timer.

### Closures and signals

`OETraffic` ([modding/openemery-api.md](modding/openemery-api.md), D-177). A closure (`road_closures.cpp`) is a set
of road graph edges with a mask of who it is for (traffic or players' units, `is_player_unit`). `RoadGraph::find_route`
skips them. A route that would still drive along a closed edge (off-road legs, detours, straight drives) is refused:
"along" means within 0.6 half widths of the centre line, within 45 degrees of it, and away from junction middles.
A vehicle standing on a closed stretch has that connected stretch opened for its search. Changes wait for the route
worker, so results do not depend on thread timing, and vehicles under way are searched again in the next tick.
Civilian cars on map paths use the advisor closure's turn-back (`redirect_vehicle`). With nothing closed, none of
this runs. Closures are simulation state only; nothing is replicated.

Signals take a held phase (`cmd::SetSignalPhase`) or a mode (`cmd::SetSignalMode`: normal, all red, off). Lamps show
it through `LightState::traffic` as before.

## Simulation LOD

Level of detail by distance to the players (`lod.hpp`, `simulation_lod.cpp`; D-117). Project decision
(2026-12-17): bigger, streamed maps must keep simulating far-away areas at lower
detail, **never stop them**. Units keep moving, callouts progress and fires keep burning; only
the logic runs there at a lower LOD. Measured costs: [performance.md](performance.md)
"Simulation LOD".

**Interests.** An object's tier follows its distance on the ground to the nearest *interest*:

- every view that has told its camera (`cmd::ReportCamera`, per player, so in multiplayer the
  union of all players): a disc around the camera's focus on the ground. Full radius 8,000 units,
  reduced 20,000 (the default camera, distance 6,000, sees about 5,000 around its focus); a camera
  further away scales both (`view_scale`, 1.6 times its distance to the focus, if that is more);
- every visible unit a player owns (`owner != kNoPlayer`): full 3,500, reduced 9,000. Units
  in the same 1,024-unit cell count once. A squad driving across the map keeps what is around it
  exact wherever the camera is, so a siren still sees the traffic it passes.

With **no interest at all** (tests, the bench without a camera, a server whose clients have not
reported yet) everything is `Full`. `SimSetup::lod.enabled = false` is the old behaviour. The
radii are **values to tune**, chosen from the default camera and not measured against play (open question).

**Tiers.** `Full` is exact. `Reduced` (distance up to the second radius) steps its objects every
2nd tick with a 2-tick step. `Coarse` (beyond) steps them every 10th tick (0.5 s) with a 10-tick
step for eligible actions. Vehicles drive every tick in every tier. Tiers are recomputed every 10 ticks, with a
15 % margin on the radius of the tier an object is in, so an object on a border does not
flap. A step is staggered by the object's id so the cost spreads over the ticks. Everything is
deterministic: tiers depend on the world and on the cameras players reported (a command).

| System | Reduced | Coarse |
|---|---|---|
| Vehicles moving | exact | exact |
| People moving or waiting | every 2nd tick | every 10th tick |
| Everything else a mover does (treating, fighting, ladders, hoses, being chased, carrying, flying, a policeman's halt, scripted commands) | exact | exact |
| Persons (health, injury, life drain, fire damage) | every 2nd tick, step 2 ticks | every 10th tick, step 0.5 s; one being treated stays exact |
| Fire (`FireSystem::set_lod`) | each active fire steps every 2nd tick with a 2-tick step | every 10th tick, step 0.5 s |
| Driving lights (`update_driving_lights`) | every tick | every 10th tick (nobody sees them) |
| Vehicle index, spatial index, snapshots | every tick | every tick |
| Callouts, timers, scripts, missions, events | every tick (they are clocked, not placed) | every tick |

What a lower tier does **not** change: ignition dose, burn-down, fuel and life are integrals of a
rate over time, so a longer step gives the same result (a first-order step; a fire that
would burn out or a person who would die inside a step does so at the next one, at most 0.5 s
late). The tests compare far and near runs.

All tiers share the same position, route and action queue. Only a system taking a longer
step sees a longer time interval. Moving vehicles remain in the collision index and
continue to claim junctions, queue and obey traffic controls at any distance (D-148).
Snapshots still include distant objects.

**Debugging.** `TickStats::lod` (interests, movers by tier, steps skipped, tier
changes at the last refresh, fires by tier). `oe-sim lod-bench` compares LOD off and on on a
large synthetic map; `oe-sim bench --lod-camera [--no-lod]` does it on a real map.

## Units and speeds (placeholders)

Until the vehicle specs and prototypes are read for movement, defaults stand in:
vehicles (class Car) 500 units/s top speed, 220 acceleration, 500 deceleration,
turning radius 120 (300 at first: far too wide in a play test), footprint from the map's bounds.
These vehicle values are estimates. Ordinary people walk at 100 world units/s and run at
200. [Walking and running](legacy/animations.md#playback-in-openemery) lists the equipment
and pulling modifiers. The viewer takes the chosen gait from the snapshot (`kPoseRunning`).
`Specs/vehicles.xml` has a `speed` attribute (NEF 120, RTW 100, ITW 80, RHC 160)
whose unit is **unknown**; a person in KH is about 113 units tall, so a unit is
probably about 1.6 cm.

## Script speeds

[911 movement and shooting checks](legacy/behaviour.md#movement-and-shooting-distances)
give 50 world units per speed unit per second before route constraints and
a gangster targeting limit of 50 × range − 10. The following scales describe
OpenEmery.

The speeds legacy scripts pass and read (`SetSpeed`, `GetSpeed`, `Path::GetPathSpeed`) are
**likely** metres per second: the base game lands its plane at 80 (288 km/h), people walk
at 1.7–2.0 and cars drive 6–9 (the editor manual), a dog runs 6.5, BFERF drives 6.4 without
and 12 with blue lights (23 and 43 km/h), KH 6.0 and 13. The script layer converts with
**50 world units per script speed unit per second** (`bridge::kUnitsPerScriptSpeed`).
The [911 measurements](legacy/behaviour.md#movement-and-shooting-distances)
cover two route updates before collision or arrival constraints. Other systems
can use their own scale.

For a person, `SetSpeed` sets the unladen running speed. The simulation stores
half that value as the walking speed. Its normal run factor of 2 restores the
supplied value. Mods can change `behaviour.run_factor`. A value of zero passed to
`SetSpeed` stops movement and a positive speed lets the person continue.
`GetSpeed` reports the pace for an ordinary move, including gait, heavy tools and
pulling, even while standing. For example, a walking person given 2.81 reports
1.405. A script copying that value to another person's `SetSpeed` sets the
recipient's running speed. The [911 person speed table](legacy/behaviour.md#movement-and-shooting-distances)
gives examples. Special action speeds and path speeds have their own rules.

For vehicles `GetSpeed` returns the set top speed even at rest. KH's parking
command saves it in a childID and restores it after gliding. Zero passed to
`SetSpeed` restores the vehicle's default.

## Script sounds and messages

`oe/sim/sounds.hpp`, `src/sounds.cpp` (D-089). What `Audio::PlaySample` and `PlaySample3D`
play is state of the simulation: id, VFS path, position or object it is attached to, loop,
volume, length (from the file's header) and start tick. Commands `PlaySound`, `StopSound`,
`MoveSound`, `AttachSound`, `SetSoundVolume` (game only).

- Ids start at 1 and are never reused. A missing or unreadable file gives 0 and no sound.
- `PlaySample3D(handle, position, loop)` updates an existing sample. Switching
  off looping lets the current pass finish, keeping the handle, volume and
  attachment. The simulation computes the remaining time from the sample length
  and elapsed ticks. The mixer changes the loop flag without seeking. Ordinary
  `UpdatePos` leaves looping unchanged.
- `IsPlaying`: a looping sound until it is stopped, a one-shot until its length has passed.
  An ended one-shot stays in the table half a second more, so a view lets it finish.
- An attached sound follows its object; `UnattachSound` removes it. A looping sound ends
  with its object, and when the object is hidden (**likely**): BFERF's fire alarm (BMA) attaches
  its loop, passes `StopSample` its own list number instead of the handle and then hides the
  alarm. A loop attached to something already hidden plays. An unplaced script helper controls the lifetime only. The snapshot
  keeps the sample's own position and subsequent `UpdatePos` changes. Montana's
  crossing bell uses this pattern.
- At most 512 at once.

`Game::ShowHelpTextWindow` and `ScriptInterface::ShowMessageTickerText…` become
`ShowMessage`; the last 32 are in the snapshot, `oe-viewer --sim` prints them, and the
HUD draws them: ticker texts run from right to left along the top panel's message line,
one behind the other with "+" between them (`ui::Ticker`: a new one never moves what is
on the line, and the speed goes by time, not frames; 75 layout units a second, the
original's is **unknown**), and hints show in `HelpTextWindow.xml` over the navigator
(5 s without a duration of their own, **unknown**). Zero keeps the instruction
visible until the next one or an empty close message. Showing a hint by itself
does not change game speed. During a simulation pause, UI callbacks continue and
`EnableUpdateMissionOnPause(true)` also runs `Update` without advancing timers.

## Script camera and sound

State of the simulation that every view carries out itself (D-110): `model::ScriptCamera` and
`model::ScriptAudio` (`oe/model/script_view.hpp`) in `Snapshot::script_camera` and `script_audio`.
The camera is **per player** (D-111): each player's `PlayerView` holds its `ScriptCamera`, the snapshot carries
it in the per-player part (`write_player`, field `kScriptCamera` of the player mask), and a script's camera
call moves only the player it targets. Music and ambient volumes are shared. Both are changed by game-only commands (`CameraMove`, `CameraFollow`, `CameraSpin`, `CameraShake`,
`CameraShakeEnabled`, `CameraLock`, `SetCameraPitchLimit`, `PlayMusic`, `SetMusicLevel`,
`SetAmbientVolume`; `src/presentation.cpp`). Each camera command and `SetMissionCutscene` has a `player`
field: none means `Simulation::camera_player()`, the player a script named (below), else the one it answers
(`script_player`), else the host (the mission's player); an invalid player is refused.

- **Moves:** `Camera::StartTransition(name, seconds)`, `StartTransition(pos, yaw, pitch, roll, seconds)`,
  `Move(name, seconds)` become a `CameraMove`; `SetCameraToLocation`, `SetRotation`, `LookAt` and
  `LookAtPoint` are moves without the report. A named camera comes from the map (`SimSetup::cameras`,
  `codec::legacy::map_cameras`, docs/formats/e4m.md "Named cameras"); the angles are degrees and the
  yaw counts counter-clockwise from +X (**likely**). An unknown name still makes a move (to where the camera
  is), so a mission waiting for it goes on. When a reporting move's time has passed (the simulation's clock,
  so pause and game speed apply) `OnCameraTransitionFinished` is queued once; `IsCameraTransitioning` is true
  until then. Without a view, the simulation takes the pose as the camera's, so `Camera::Get` and
  `GetRotation` answer; a view's own `ReportCamera` replaces it.
- **Follow, look, turn:** `FollowTarget(object, offset, flag)` keeps the view on an object (zero offset: at
  the distance it has), `LookAtTarget` turns it to one, `Rotate(yaw, pitch, roll, speed)` turns around the
  point looked at by `yaw` degrees at `speed` degrees a second, counter-clockwise for a positive angle (**likely**;
  pitch, roll and the flag arguments are not applied; the base mission 8 and 11 cut-scenes call
  `Rotate(-10000, 0, 0, -10)`). A new move, `Camera::Set` or the end of a cut-scene lets go of all three.
- **Locks:** `LockCameraMovement/Rotation/Zoom` and `Disable/EnableCameraXYMovement/ZMovement/Rotation`
  (the same bits, **likely**) stop the player's input on the view; the view also takes no input during a
  cut-scene or a move (**confirmed** by play observation, 2026-12-17: the original locks the player's camera
  during a cut-scene). `Set/GetMin/MaxCamPitch` limit the pitch in degrees.
- **Following during play:** `FollowTarget` works without a cut-scene. The player can still turn and zoom, but
  not move away; `FollowTarget(NULL, offset, true)` lets go. (`Mission::StartCutScene` locks all input.)
- **Wheel:** `System::Execute("invertcontrol ui Mouse0.Z0+ on")` (`Z0-` for the other direction, `off` for normal)
  makes that direction of the player's mouse wheel do the opposite: `cmd::InvertWheel`, kept in
  `ScriptCamera::inverted_wheel`, applied by the view to its key bindings (`model::with_inverted_wheel`). That
  inverting swaps the two scroll actions is **likely**. Other console lines only log a warning.
- **Shake** uses `StartCamShake(seconds, strength)` and `SetShakingEnabled`.
  OpenEmery maps one strength unit to 10 world units of sway.
- **Cut-scene end:** `Mission::EndCutScene(true, seconds)` moves each view back to where it was when
  `StartCutScene` began (the view keeps that; **likely**); no `OnCameraTransitionFinished` for it.
- **The view:** `render::ScriptCameraDriver` (`src/render`, tests without a window) applies it after the
  player's input each frame: a move starts from the view's own camera and eases (smoothstep) to the pose; a
  view that joins late does not replay a move that is over.
- **Music:** `Audio::PlaySoundtrack(name, level)` (the second argument is the start intensity, **likely**),
  `StopSoundtrack`, `SetMusicLevel`, `GetMusicLevel`. `audio::MusicPlayer` (`src/audio`) plays the soundtrack
  of `Audio/Soundtracks/soundtracks.xml` (`codec::legacy::read_soundtracks`): the piece whose level matches;
  on a level change a `<transition target mode>` of the playing piece switches at once (`start`) or
  cross-fades from the same position (`fade_sync`, 1.5 s, **unknown**); without one the new level waits for
  the piece to end; an ended piece goes to its `next` (an id, `prev`, `2loop` as piece 2, `stop`).
- **Ambient volume:** `Game::SetAmbientSoundVolumeByName(area, v)` / `BySound(file, v)` / `StopAmbientSound`
  set `ScriptAudio::ambient`; `AmbientField::set_volume` applies them (also to areas that load later).
- **Not done:** `Camera::StartTransition` with six floats, `Move(pos, look, seconds)`, `ZoomIn/Out(To)`,
  `Restrict`, `EnableEntryPoint`, `Synchronize*`, `Audio::PlaySample3DAndReplace`,
  `Game::SetMapBoundsBlockCamera` and the soundtrack of free play without
  a script. `oe-viewer` plays music only with `--audio`.

**Multiplayer (project decision, 2026-12-17; D-111):** a script's camera move affects only the player it targets;
the others keep their cameras. A script names one with `OECamera::SetTargetPlayer(player)` (a player number,
`ClearTargetPlayer()` goes back to the default, `GetTargetPlayer()` reads it; the choice is the host's, not
replicated). `Camera::Get*`, `IsCameraTransitioning` and the other queries read the target's camera.
`StartCutScene` marks the target's camera as in a cut-scene (`ScriptCamera::cutscene`: the view takes no
world input and remembers its camera); `EndCutScene` and the end of the mission let every such camera go.
The base game's missions never name a player, so in single-player everything is the host's.

**Viewer presentation.** With the HUD loaded, a cut-scene suppresses gameplay input,
markers and the normal HUD for the targeted camera. Mission help text appears as a
wrapped caption. Script controls such as a skip button still accept clicks unless
a movie, a notice or an explicit interface hide takes precedence.
A view that first renders during a cut-scene applies the latest camera move
even when it finished during loading. Outside cut-scenes, late joins skip completed moves.
Both `HideBlackBars` and `CloseBlackBars` remove the bars immediately.
The bars use 12% of the screen at each edge
(no fade, original dimensions **unknown**). A standalone request for bars reaches all views.
`Audio::PlayVideo` queues a mounted movie path as a numbered Video message. The viewer
uses the supervisor's MPEG player, fits the picture to the screen and routes its sound to
Voice. A movie replaces the playing clip, requires the supervisor dialog and runs on the
client clock. The server continues ticking. Playback completion and skipping are unsynchronised.

`Audio::PlayTextureVideo` drives up to eight silent in-world screens per player,
independently of the HUD. The cap bounds decoder threads and upload buffers. A ninth
distinct request returns false. Replaying a material replaces only its clip, using
the same mounted path normalization as the asset cache. The first decoded frame
overrides that material. Stop, failure and the end of a non-looping clip restore it.
Each client acknowledges its own completed requests by number, so a late reply cannot
clear a replacement. Without a viewer the request stays active until stopped.

`SetRadarTexture` normalizes mounted paths and supplies the default DDS suffix only
when the file has no extension. Empty input restores the map image. The unlock mask
addresses command indices 0 through 31. Later commands retain their normal availability.

**Tutorial.** Each client reports the open service, selected unit, crew, order targeting,
equipment, objectives tab and ticker to the server. Notices use a sequence number so an
old click cannot dismiss the next question. The opening tutorial question uses
the localized Training and Skip buttons from the same string table. The script maps
an affirmative answer to training and the other answer to skipping. The text of the latest tutorial instruction
stays in the hint window until replaced or closed. The instruction handle is local to
the mission and does not play voice or place the window at script offsets. Objectives
use the first messages tab and wait for the user to open it. Blink requests address the
command grid, equipment, service and purchase buttons. The popup command uses the grid,
the main menu uses the viewer exit panel and map visibility follows radar visibility.
The simulation owns the script weather controls and one interface per player. Script
calls use the current player (host by default). Each player's order queries remember
their last successful vehicle order and last targeted order. Mouse queries return that
player's drawable pixels after the first request. The tutorial timer is per player.
Tools without a simulation use state owned by the active script host. These are compatibility
choices, with original behaviour **unknown**. `EditorScript::LoadDialog` reads flat
name/caption controls through the UI codec. A bound host creates OEUI widgets and
delivers clicks through `SDialog::GetEvent`. Script deletion unregisters the handle
and removes its panel. Rebinding the host releases the remaining dialogs before
switching simulations. Edit boxes currently display their initial
caption. The standalone editor still needs a script host for tool interaction.

The legacy weather interface sends RGB fog (channels 0–2, assumed), hail and immediate
flashes through simulation commands. Intensity setters clamp to [0, 1] and show
their channel above 0.01. A forced flash enables the channel for lightning
and starts a 0.25 game second pulse. Hiding it cancels the pulse.
`IsFlashing` reports the pulse independently of storm intensity. Hail currently
uses snow particles. Storm speed remains a script value and automatic lightning uses
the viewer storm schedule.

**Mission end:** `EndMission` writes the comment into the ticker (red for a failure) and plays
`Audio/FX/misc/failed.wav` (failure) or `points.wav` (success), a non-positional `PlaySound`
(**confirmed** by play observation, 2026-12-17). The original shows no statistics screen (play observation, 2026-12-17).

## Virtual objects

`Actor::GetID` and `Game::GetActor` use separate script ID ranges for virtual objects,
spawn points and fires (bases 0x40000000, 0x50000000 and 0x60000000 respectively).
An object and a fire can have the same internal number. Both `Game::ExecuteCommand`
and `PushActionExecuteCommand` preserve virtual object and spawn point targets. The
queued form carries the map kind and index. Montana's stop signs use a virtual
object's user data and pass that area to a later command.

A map's virtual objects are ground polygons with a name. `IsCollidingWithVirtualObject` and
`Game::CollectObstaclesOnVirtualObject` test a vehicle's footprint (length by width) or an
object's ground circle against every polygon of the name (without ASCII case), found through an
index of the folded names and rejected by bounding box first: scripts ask every tick. Hidden
objects touch nothing.

The map's spawn points are script-visible actors too (`Game::GetActors(ACTOR_SPAWNPOINT)`,
`SpawnPoint(const Actor*)`, `GetPosition`, `Actor::GetID` = `kSpawnIdBase` + index + 1).
`Simulation::num_spawn_points`, `spawn_point_name` and `spawn_point_position` hold their name
and position. `SpawnPointList(name)` matches without ASCII case and keeps map order.
`GetNumSpawnPoints` and `GetSpawnPoint` enumerate the matches. `SetEnabled` changes the
spawn point's enabled state. `SpawnSingleObject` is still a stub.

## Things made at run time

`OEMap` (D-178, `runtime_map.cpp`) makes areas, paths and spawners while the game runs. They join
`virtual_areas_`, `paths_`, `spawners_` and `spawn_points_`, so scripts find them like the map's.

- **Indices are ids**, so entries are never erased. A removed one is marked dead, its name is
  cleared and its index is not given out again. Loops over the lists must skip dead areas
  (`virtual_object_alive`), spawn points (`spawn_point_alive`), paths and spawners (`removed`).
- **Area terrain** is a layer over the grid (`NavGrid::set_layer`) and the navigation mesh
  (`NavMesh::set_layer`). Other terrain changes go under the layers and show once the made area
  is removed. The map's areas keep writing the ground directly (`cmd::SetAreaTerrain`).
- **Made paths** need two points before they can be followed. They have no lane offsets. The free
  play director ignores them, as it keeps path indices.
- **Made spawners** run without NPC traffic switched on and ignore free play's time-of-day factor.
  What they make is ordinary traffic.
- Nothing of this is replicated: clients only see the objects a spawner makes. No client or debug
  panel reads these lists.

## Free play start

BFERF and KH make their stations' vehicles with their own scripts, which also give them
their commands. What the engine does for that (D-090):

- **The mission script.** On a `freeplay*.e4m` map `oe-viewer --sim` loads
  `Scripts/Game/Mission/fp_freeplay.script` and calls `OnLoad()` before the simulation
  thread starts, as the original does ([legacy/scripts.md](legacy/scripts.md), "Missions";
  `LegacyScriptHost::start_mission`, with its own two-minute time limit).
  In multiplayer the host treats `multiplayer.e4m` and its native equivalent
  as `mp_freeplay` for mode, parameters, fleet and startup. The physical map path
  stays unchanged. These maps, `freeplay*` and `mp_freeplay*` prefer `mp_challenge.script` for
  challenge mode, then `mp_freeplay.script`, then the regular `fp_freeplay.script` if
  the multiplayer entry point is absent. This fallback is an OpenEmery choice. Guests
  receive the result through replication. The base game ships no free play startup script.
- **Deluxe free play.** `dfreeplay` and `freeplay_d` (case-insensitive, including native maps)
  keep their own map paths. OpenEmery looks for `Specs/fp_params_endless_d.xml` or
  `fp_params_challenge_d.xml` and `Specs/freeplaybase_d.xml`. For each, the active mod's
  regular file takes precedence over an inherited Deluxe file. Within a layer, Challenge
  tries its Deluxe and regular settings before the two Endless files. The server takes
  the start time from these settings unless `--time-of-day` overrides it. If the
  settings cannot be loaded, the map's saved time is used, or noon if absent.
  In `Scripts/Game/Mission`, Challenge tries `fp_challenge.script` first, then both modes
  try `fp_dfreeplay.script` and `fp_freeplay.script` in that order. The same mod priority
  applies, and multiplayer entry points still take precedence. These fallbacks are
  OpenEmery compatibility choices, not verified original-engine behaviour.
- **FUBMP** uses [purchased antennas](multiplayer.md#fubmp) to assign stations.
  Hidden commandable vehicles can be selected by scripts and recalled by the player
  through a group. They remain hidden from picking. Ownership changes under the
  owner policy clear the previous owner's selection and group references.
- **KH** starts by itself: `OnLoad` runs `SpawnAll` on the map object `SpawnObject`, which
  creates the fleet at the virtual object `FZspwn` and hidden desk vehicles with the
  dispatch commands (`__Leitstand/*_DISPO`, the overview desks `FOXAZ`).
- **BFERF** waits for the player: call `BFE_ALL` ("Singleplayer LST", a radio antenna, free,
  in the fire department's list, then **send** on its purchase panel) and run its
  `VCmdStartInit` (select it, press its alarm button, then click anywhere), which spawns all
  13 stations. It comes in at the map's west-edge entry (-15707, 1492) and stops 1,193 units
  in, on the road. Until 2026-12-17 OpenEmery took a record with a garbage distance as the
  entry and the antenna landed in a far corner off the playable area, where nobody could
  select it (docs/formats/e4m.md "Entry points"). BFERF ships the **send to target** button's
  pictures fully transparent: the mod hides it (OpenEmery still takes a click there).
- **The car accident scenes are hidden.** Free play maps hold prepared accident layouts:
  wrecks `ccar_<n>`, debris, oil, props and people `ccard_<n>`, injured `ccarp_<n>` (BFERF also
  `ccars_<n>`), on both the base game's and BFERF's map. The original shows none of them at the
  start (play observation, 2026-12-17); a traffic accident call brings one in. `Simulation`
  hides every object whose name starts with `ccar` (ASCII case ignored) when
  `SimSetup::freeplay` is set (`hide_event_layouts`). Em4.exe names `ccar`, `ccard` and `ccars`
  in one list with the other free play event prefixes (`bomb`, `hostages`, `demotarget_`,
  `bank`, `house_person`, `trafficobj_`, ...); BFERF's tutorial hides them again itself
  (`Game::HideObjects(Game::GetGameObjectsWithPrefix("ccar"))`). The hidden injured wait without
  losing life or increasing chaos. KH uses its own script-managed `FCM_*` scenes
  ([legacy/freeplay.md](legacy/freeplay.md)).
- **Scripted wrecks** can link to patients outside the engine's accident layouts.
  At map load, after reserving the `ccar*` objects, the simulation resolves vehicles
  with the enclosed-person flag and a named patient through `SetEnclosedPerson`.
  Neither side can belong to a reserved layout. This lets
  [Elisa City](legacy/freeplay.md#elisa-city-em4resource-edit) stage an accident
  by hiding just the vehicle. Only linked wrecks inherit the map's towing and
  crane flags at free play startup.
- Each new vehicle runs the mod's `VCmdInit`, which creates it again under its call sign,
  assigns its commands and moves it to the map's virtual object of that name or to a
  `P_<name>` object. KH's `FOXBFEINIT` uses `SetPosition` followed by
  `PushActionTurnTo` for virtual parking spots. For an initially unplaced ground vehicle,
  the first system turn queued in the placement tick sets its facing at the usual rate
  even if the body swings through adjacent bays. Later turns check collisions as usual.
- **Prototypes named at run time** (from game strings) have no preloaded unit data:
  `SimSetup::load_prototype` reads commands, seats, doors, fire data and size when a unit
  is first made from one.
- Views learn every unit made while the game runs from `Snapshot::spawned`, and every object a
  script creates (`Game::CreateObject`; BFERF's triage tags): such an object stays a plain object,
  and `Snapshot::objects` carries its place (as for a mover) so the view can draw it.
- `Game::GetActors(name)` also finds the map's virtual objects, **before** any unit: the
  scripts name the new vehicle after its call sign and take the first actor of that name as
  its parking spot. A virtual object's position is the centre of its polygon (**likely**).
- `PushActionShowHide(mode, hide)` is `cmd::ShowHide`: `true` hides. An injury clears a person's
  queue, except a hide or show that is its next action: BFERF's patient transports (`KT_Start`)
  queue the hide and injure the patient in the same call (**likely**).
- `Game::AddToGroup(object, n)` puts the object into the player's unit group `n + 1`
  (keys 1..9; the original has six groups): scripts count from 0 (**likely**: KH puts its overview desk in group 5 and
  its start text calls it group 6). Queued script commands retain the initiating player for camera and group changes.
- `Camera::SetMinCamZ` / `SetMaxCamZ` limit the eye's height (`cmd::SetCameraLimit`);
  before a script sets one there is no limit (**unknown** what the original's are).
- `Game::ShowEvent` writes to the ticker. `Mission::PlayHint` shows the hint and plays the
  [matching voice recording](formats/audio.md#campaign-audio) when present.
- `Mission::PlayComment(key)` puts the key's text (KH: the call's title) in the ticker and plays the
  key's clip in the supervisor window (`Lang/us/Supervisor/<key>.mpg`, or the file a path names: KH's
  callers in `Lang/de/Melder/*.mpg`), as a `TextMessage` of kind `Supervisor` with the key as the
  script gave it (docs/presentation.md "In-game interface"). See "Script texts" below.
- `Camera::Set(pos)` puts the player's eye there with its direction unchanged
  (`cmd::SetCamera`); `Camera::Get` and `GetDirection` answer from what the view reports
  (`cmd::ReportCamera`). KH's call list moves to a call this way.

## Script texts

Where a script passes a name and the interface shows text, the script layer looks the name up
in the game's text tables before it makes the command, so a view only ever gets text
(`src/script/src/api/texts.hpp`, `texts::resolve`). It covers `ShowMessageTickerTextForAll`,
`ShowMessageTickerTextForSinglePlayer`, `Mission::ShowMessageTickerText`, `Game::ShowHelpTextWindow`
and `ShowHelpText`, `Mission::PlayHint`, `Mission::PlayComment`, `Game::ShowEvent` and a
mission's end comment. Objective comments retain their keys until playback.

- **Tables.** The host's `set_game_string` lookup; the server fills it with every table of
  `Specs/metastrings.xml` (`codec::legacy::load_string_tables`). The manifest and each `mod:`
  file are read mod first, then base game, and a later table replaces an earlier entry, so a
  mod's text wins over the base game's. The server first checks the exact key, then
  accepts a unique match ignoring ASCII case. KH's `FHint_25` is in its `Strings/hints.xml`.
- **A name with no entry** is shown as it is (**likely**: scripts also pass plain text).
- **A caller's video.** KH passes `mod:Lang/de/Melder/EVENT_FEU1` to `Mission::PlayComment` and to
  the ticker. The path is itself a key of the mod's `Lang/de/supervevents.xml` (the call's title),
  so it is looked up like any name; a path without its extension (`.mpg`) is also tried without
  it. A virtual path (`mod:`, `base:`, `lang:`, `data:`) or a media file (`.mpg`, `.wav`...) with
  no entry shows **nothing**, never the path (**likely**). The supervisor window plays the video,
  whose sound is the caller's voice (docs/presentation.md "In-game interface").
- Tests: `tests/script/test_message_texts_bridge.cpp`.

## Callouts

`namespace OECallout` (`sim/callouts.hpp`, `src/sim/src/callouts.cpp`): freeplay calls a mod
writes as script objects with a few methods (docs/modding/openemery-api.md).

- **State:** `CalloutTable` in the simulation: types (weight, category, limit), running calls
  (phase Setup → Hidden → Revealed → Arrived → Ended), their objectives, things, hidden things,
  escalation and pending removal. Changed by `cmd::RegisterCallout`, `SetCalloutRule`,
  `StartCallout`, `SetCallout`, `AddObjective` and `CompleteObjective`, taken from the game only.
- **Running:** `Simulation::run_callouts`, at the end of the tick (not while paused), starts
  random calls, then steps each: setup and report, reveal, arrival, escalation, `Process` once a
  second, objectives, end, removal. Methods are called through `set_callout_handler`; without
  scripts nothing is called. Objects that appear while a method runs are the call's (the ids
  between `World::next_id()` before and after).
- **Hidden until revealed:** the call's things get `kHidden` (not drawn, not pickable, not found
  by queries) and their flames are left out of the snapshot; they burn and bleed all the same.
- **Escalation:** while no unit has arrived, `cmd::Ignite` on a burnable thing (never a person) of no player
  within 800 of a burning thing of the call every `30 / speed` s, and the life drain of its
  injured times `speed` (restored on arrival).
- **Views:** `Snapshot::callouts` (`CalloutList`: id, name, place, report time, casualties,
  fires, urgency, revealed), rebuilt twice a second, the same for every player.
- **The client's list** (project decision): the **first tab** of the original's
  messages panel (`basewindow.xml`, left of the minimap), labelled "Calls"; the other four tabs
  are empty for now. The viewer fills `HudData::callouts` (`ui::CalloutRow`) from the snapshot;
  `ui::Hud` draws a row per call on the lines of the original's objectives list
  (`boxObjectives`: `ob_text`, `ob_score`, `ob_status` columns, 20 pixels apart, the panel's
  font): the **name in the urgency colour** (`ui::callout_colour`: grey, orange, red; the
  text's own colour, lighter under the pointer), the **time since the report** (`m:ss`), and
  the **casualties and fires** as the minimap buttons' icons with counts, **only above zero**.
  No place (it is not known to the player). A click on a row answers `HudEvents::show_callout`
  and the viewer moves the camera to the call, revealed or not. The panel's own arrows open
  it; **Tab** (`Hud::toggle_callouts`) opens it on the calls, or closes it when it already
  shows them; nothing opens it by itself when a call comes in. More calls than lines (19 in
  the base game's box): the **wheel** scrolls a line at a time and the tips tab's scroll bar
  (`boxTipps`: `bmpScrollbar`, the `sliderInfo` knob) shows where the list is; the bar takes
  no clicks. `oe-viewer --hud-open callouts` opens it for screenshots.
- **Shared with the director (S7):** `FreeplayState::rng` and `rng_weighted`; a reported call is
  a freeplay event (`cmd::ShowFreeplayEvent`, `FinishFreeplayEvent` at its end).

### KH Next Gen truck fire

Call 106 (Požár nákladního vozidla) uses the nine `FCM_6_1` through `FCM_6_9`
markers in KH's freeplay map. Each is just a tractor cab. The generic crash
handler copies the cab and leaves the yard without a trailer. In the mod's
`FOXCallManager.script`, `SpawnCall` must handle 106 before the generic crash
branch. The three trailer sections share the marker's rotation and an origin
300 units behind it. The script ignites all three and registers a fire objective
covering the scene. The fourth section is the attached cab. In the detached
variant a separate tractor stands 300 units ahead of the marker.

The script test `KH: truck fire spawns a burning trailer behind the cab`
needs `OE_GAME_DIR` and the corrected Next Gen installation in `OE_KH_DIR`.
It brings an officer to the scene before checking visibility because a hidden
call can already be burning.

## Water and air

`src/sim/src/water_air.cpp`, `water_air.hpp`. State per object in `World::water_air`
(`WaterAirState`: inside-water override, floatage, bridge-layer empty, laid bridge, engineer let
down), changed by `cmd::SetWaterAir` and bridge installation. Map features include landing
stages (waiting points of type 6 trailer / 7 boat, see formats/e4m.md), bridge points and
dive areas (terrain with a positive diver speed, `is_submergible`).

A bridge layer can install once at a [mapped span](formats/e4m.md). Clicking
within 300 units of the span in 3D selects the site and sends the truck to the nearer bank.
The action requires the truck within 500 units of either bank and consumes
one load. The first truck to finish claims the crossing. It stamps a road
deck on the ground grid, as wide as the site's record says (164 units on the
base maps), and updates pedestrian navigation. Replicated pontoon sections use
the site's own prototype reference or else the compat rules' `bridge_segment`,
with its length and height (225 and 34 units, inferred from the model). The number of
sections rounds up, with slight overlap to avoid gaps. Deployment time,
reach and deck height are approximations. Named `bridge_install*` markers
without a span still accept an installation but supply no deck geometry.

Each pontoon stores the site ID so all sections answer the same installation
and usage queries even on long spans. `PushActionCrossBridge` takes this map
ID. The active action reserves the crossing while approaching the nearer bank
and crossing to the other. Further actions wait. The approach uses normal
routing and the deck uses a direct walk or vehicle manoeuvre after an obstacle
check at the mover's width. Completion, interruption and removal release the
reservation. Ordinary Move orders still use the road and walk grids. The
assembly boat effects and original deployment and teardown timings remain open.

[Boats and ships](boat-navigation.md) sample the same liquid triangles as the viewer.
They check hull overlap during movement. After five seconds blocked by another vessel
they try to back off and pass on either side. Waiting continues if both lanes are blocked.

Water queries use the exact virtual terrain outlines when the map provides water terrain,
including any newly assigned dive areas. A false second argument to `Game::IsWater`
requires a point strictly within the area's vertical bounds where those exist. A true
argument drops this additional height filter. A deck above the liquid separates
road traffic from the water below. Inside-water checks also account for an object
standing on a roof above a flooded area. A grid-only map uses the water and diver
masks of its cells. On a mixed map the bare water cells still count as water for
objects. In Mission 12 the fireboat can reach the rig in open sea between two
Deep Water polygons.

Dynamic bodies displace water through Jolt's buoyancy impulse. `SetFloatage` multiplies
a factor that starts at 1. The input to Jolt is this factor times the mass of water
displaced by the full shape divided by body mass, using 1,000 kg/m³ for fresh water.
Jolt calculates submerged volume and the centre of buoyancy. The linear and angular
drag coefficients are Jolt's suggested 0.5 and 0.01. `IsPhysicsObjectFloating` reports
whether the body displaced liquid at the start of the last physics step, including
a sinking object. This model samples the active surface at the body origin and uses
a horizontal plane through that height. It has one shape per simulated object, so the
response of independent articulated parts and terrain beyond a shoreline is approximate.

When a script activates Deep Water after a Diver zone, the local dive area remains active
in both the grid and the navigation mesh. Mission 20 sets up its flooded harbour in this order.
Water and air orders use `cmd::WaterAirAction`. [Dive](campaign-water.md)
starts on the water in a search site, plays the descent, waits underwater
for the requested time, checks for a marker target and plays the ascent.
The simulation supports a single route across a bank and into a site,
including when a mod schedules the search by a second script call.
EmptyBoat puts occupants ashore
individually at a [boat stage](boat-launch.md) while space remains.
`HasEngineerOnBoard` looks for a passenger with a repair command, including
dynamic assignments and configured aliases. LetDownEngineer reserves a
walkable landing spot within vertical reach and rejects a descent through
a static obstacle such as an overhead beam. Snapshots show that engineer
descending over two seconds (an OpenEmery estimate). They stay in their seat
for game logic until touchdown, so cancellation restores the seated view.
The action checks the passenger and the drop again before releasing the seat.
The viewer does not draw the cable.

The script flies to a casualty before LiftWithRope. The action checks
a horizontal gap of at most 30 units between the two footprints. The
technical helicopter needs an engineer and one free stretcher. A hoisted
patient moves with the helicopter and leaves with it, separately from
transport seats. UnfastenPerson hands the patient over on the ground.
`IsOnGround` checks the police, medical and technical helicopters against
local ground height with a 15-unit tolerance. OpenEmery approximates the
winch sequence with a three-second delay, keeps the engineer aboard during
hoisting and still uses ordinary transport seats for medical helicopter lifts.

Ordinary boarding and manual loading use the aircraft's current height above the
landing surface, even after a script moves it with `SetPosition`. These checks
refresh the flight flag used for leaving. They do not apply to rope rescues.

HeliFollow reports arrival once, within 1000 horizontal
units and more than 15 units above the ground. In free play a police
helicopter within that distance of an occupied getaway car, and at least half
its cruise height up, that has had the moving car in sight for 1 s clears both queues and the
occupants bail out. A follow
climbs to cruise height even when the target is near. Other follows keep tracking the target within 400 units until another order.
The script query `ExistsFreeLandingStage` checks enabled stages. The
separate simulation helper `landing_stage_free` checks vehicle occupancy.
`GetValidLandingAngle` and the coordinate overload `IsValidLandingPosition`
try 0, 45, 90 and 135 degrees in that order. Both return a negative value
when the site is blocked. Only police, medical and technical helicopters
use the search. Other callers get −1 from the vector method and 0 from
the coordinate method. When terrain types are available, a clicked object
must admit the helicopter landing class on its surface. A ground click
uses the terrain at that point. The search allows an extra 8 units around
each aircraft collision shape. Spawned aircraft also load these shapes.
Without them the simulation uses a box based on the vehicle dimensions.

For helicopter `FlyTo` orders, takeoff waits for the start animation.
After touchdown the stop animation runs before the next action. The
simulation waits for the longest matching clip on the body or a rotor
attachment with a `fly` animation. The loader looks at up to 32 attachments
and ignores durations over two minutes. If only clip names are available,
start takes 3 s and stop takes 5.101 s on the medical and police
helicopters, 7.501 s on the technical helicopter and 2.934 s on
the TV helicopter. Missing clips use a half-second wait. Follow and base
return still use the direct flight path without the two waits.

If the approach heading fits at ground level, the helicopter keeps it.
Otherwise it turns in place toward the requested axis before descending.
A turn greater than 90 degrees tries the opposite heading first, provided
the tail clears the obstacles there. The turn runs at up to 6 radians per
second. Descent starts at 600 units per second and eases below 500 units
of clearance to a minimum of 100 units per second.

Flight steps test the proposed pose against fixed obstacles, people and vehicles
at that height. A blocked descent holds for 4 s before trying to regain
cruising height at 600 units per second and failing the order. If the climb
is also blocked it holds at the last clear position. The simulation treats
the highest landing surface below the aircraft as ground, including a deck
over water. Deck tops and moving blockers use boxes, so sloping surfaces,
thin shapes and unusual vehicles can differ from their visible outlines.

## Cost

With `--traffic` (spawn points only, nothing sent, 300 simulated seconds, Release,
reference laptop):

| Map | Spawn points | Per tick: average | p99 | max | Spawned | Reached the end | Removed stuck |
|---|---|---|---|---|---|---|---|
| KH `freeplay` | 22 | 0.023 ms | 0.045 ms | 0.12 ms | 136 | 77 | 0 |
| BFERF `freeplay` | 31 | 0.031 ms | 0.056 ms | 0.095 ms | 194 | 102 | 1 |

Driving traffic stays about half a half width from the centre line (KH 186 units
for a half width of 374).

Sending everyone (the older load test):

Measured with `oe-sim bench --hide-named` (Release, reference laptop): named objects hidden
by the explicit benchmark flag, every other vehicle within 600 units of a street sent to
a random road node and every other person to a random point up to 1,500 units
away, 60 simulated seconds:

| Map | Vehicles / sent | Persons | Build | First tick (all routes) | Per tick: average | p99 | max | Arrived in 60 s |
|---|---|---|---|---|---|---|---|---|
| KH `freeplay` | 649 / 271 | 1,023 | 8.0 ms | 20 ms (1,180 routes) | 0.17 ms | 0.28 ms | 0.36 ms | 934 of 1,180 |
| BFERF `freeplay` | 826 / 129 | 695 | 7.0 ms | 4.2 ms (824 routes) | 0.18 ms | 0.23 ms | 0.30 ms | 553 of 824 |
| base `freeplay` | 249 / ~100 | 192 | 2.8 ms | 6.0 ms (340 routes) | 0.051 ms | 0.064 ms | 0.075 ms | 222 of 340 |

The bench also reports vehicles that turned 1.5 circles within 10 s (none since
the driving rewrite), vehicle pairs on top of each other (BFERF places 58 such pairs
in the map itself), and why vehicles still on the way stand.

One core, a 50 ms tick budget: the movement itself is far below it. Planning all
routes in one tick is the only spike; when many units get orders at once, planning
should be spread over ticks (a per-tick budget) or moved to worker threads.

### Fire (`oe-sim fire-bench` / `oe-sim fire-line`)

See [fire.md](fire.md). Measured on KH `freeplay` (7,697 fires, Release, reference laptop):
120 houses set burning (up to 470 burning, 1,941 active) costs **0.1802 ms** avg
(p99 `0.3228 ms`, max `0.3904 ms`); 400 houses (up to 1,270 burning, 4,201 active)
costs **0.4337 ms** avg (p99 `0.8327 ms`, max `1.1513 ms`).
`oe-sim fire-line --prototype <vfs path> --hose agent:L/s:start_s` runs single- or
multi-object fire & attack scenarios on real prototypes.

## Viewer

`oe-viewer --sim` runs the simulation of the map being viewed. See [gameplay shortcuts](building.md#gameplay-shortcuts).
Left click selects one unit,
even if it was already selected. Empty ground clears the selection. Ctrl or Cmd toggles one
unit. Shift replaces the selection with the clicked unit and its visible peers. Vehicles
match by current type, people by prototype and held equipment. Left drag selects a group
and Ctrl or Cmd + drag adds to it. Middle drag orbits. See
[selection and orders](legacy/behaviour.md#selection-and-orders-engine).
Right click sends the selection there (several units use `MoveGroup`). The debug HUD (F12) shows the
road network (yellow centre lines, cyan street edges at the street width, `street_half_width()`, blue
waterways) and the route of the first selected unit (Route overlay, off by default), ignites the burnable object
or map fire under the cursor, and toggles the 3D fire debug overlay (heat
release pillars, ignition dose progress rings, burn status; off by default). `--traffic` leaves named objects under map and script control and lets the spawn points
make traffic (see "Traffic"); spawned objects are placed when their prototype has
loaded, and the parts of removed ones are reused for the next of the same
prototype. `--roads` shows the network from the start. Its Fire panel also explodes at the cursor (`ExplodeAt`). `--sim-speed <x>`
runs the simulation faster (below 1: slower). `--script-event <name>[,<int>[,<text>]]` (repeatable) raises an
`OEEvent` a second after the start, to drive a mod's scripts without clicking. `--fire-demo <n>` sets the n houses nearest the camera on fire through the sim. The sim's
fire is drawn by the fire effects (docs/presentation.md "Fire": `Snapshot::agent_jets`, one `AgentJet` per hose,
extinguisher, cannon or ladder cannon delivering this tick; `Snapshot::recent_fire_events`, numbered events a view
draws once however many ticks passed between frames). Code: `apps/oe-viewer/sim_view.cpp` and `apps/oe-viewer/fire_debug.cpp`.

Orders go through the game's own command scripts (`Scripts/Game/Command/`, every
file loaded at start, run by the legacy script host on the simulation thread) and the
HUD's command bar ([legacy/scripts.md](legacy/scripts.md#as-openemery-runs-them),
`oe/script/legacy_command_dispatch.hpp`):

- The bar shows the selection's commands (`script::settled_command_bar`, refreshed on a
  selection change, when Shift or Ctrl changes, after an order and every 0.3 s; a bar that
  differs from the last one sent is evaluated twice, so a state that lasts one evaluation never
  shows). A click picks one (`set_current_command`, its
  cursor at the pointer); one that acts on the unit itself keeps it selected (**likely**:
  KH's dispatch desks mark one vehicle after another and then send them with a right click
  on the street); a self-executing one (`RESTRICT_SELFEXECUTE`: GoHome,
  EmptyCar, LightOn…) runs on the unit at once. **Esc** drops the picked command.
- A right click runs the picked command or resolves one shared default for the selection.
  With no command in common, each unit runs its own default.
  Each unit checks the target before running the command. Ground orders spread out around
  the point. Right-clicking a selected unit targets each caller itself and may pick a
  command for the next click. A double-click uses the first eligible double-clickable
  command on that unit. See [default actions](legacy/scripts.md#default-actions).
- In single-player missions, a civilian with commands saved on the map placement
  can be selected before the mission makes them commandable. This uses the same
  inspection flag as multiplayer dispatch panels and leaves ownership unchanged.
- Left click gives priority to a single selectable person whose projected model rectangle
  contains the cursor. For zero or several such people, the nearest selectable hit along
  the camera ray wins. People use posed boxes. Vehicles use a box to reject misses,
  then test triangles of visible parts at their rendered transforms for both selection
  and orders. **Settings → Graphics → Picking → Vehicle mesh picking** defaults to on.
  Switch it off to skip vehicle triangle tests and use the whole box, including empty
  space beside a wreck. Placeholders always use boxes. Person priority and drag
  selection are the same in both modes.
  Drag starts beyond two drawable pixels on either axis. The client tests unit origins and
  projected physics box edges on release. HUD capture cancels the gesture.
  The viewer refreshes the model bounds every four simulation ticks and uses the rendered
  position and rotation each frame.
- For orders, the viewer sends hits on units, scenery and visible flames together in
  ray-depth order. The server skips objects that the selected unit's picked command
  or default action will not take (`script::scenery_click`). A move-only hit counts as
  ground, except for open houses that a person can enter. With no accepted object,
  the order uses the ground point. The command cursor reports the nearest object
  accepted by any of the selected units. The [picking overlay](debug-hud.md#picking)
  distinguishes that answer from the local selection and keeps the last matching
  answer during a refresh. Parts switched off by the map or scripts are skipped.
- Prototype children the map leaves off are not drawn: an entry of a prototype's `Children`
  list with `Instantiate 0` is there only if the map object lists its ID
  (`model::child_on_at_start`, [e4m.md](formats/e4m.md#object-children)). KH's closed
  hydrants (`hydrant02.e4p`) had shown their open lid (`hydrant02_open.e4p`, an opaque
  model whose texture has transparent corners) as a black-cornered square. The simulation
  applies the map's optional child IDs before granting child commands. For placed
  scenery, `HasChild` checks whether the named attachment is enabled. This rule
  is **likely**. In EMERGENCY3_MOD mission 40, ten debris objects have a prototype
  with the contamination effect. The map enables it on eight, exactly the capacity
  of the mission's array. Once a script calls `SetChildEnabled`, the viewer
  uses the replicated child IDs for both movers and scenery. Attached parts keep their
  original transforms and the scenery triangle picker respects their visibility.
  Examples include KH's hydrant lid and supply racks.
- **Commands of functional children:** an active child's commands are granted when the object
  is made or changes prototype. Disabling the child takes back only those: a command the
  prototype, the map or `AssignCommand` gave stays.
- The server charges for the vehicle and its crew, then spawns them at the
  [map entry](formats/e4m.md#entry-points-section-9) for their medium and vehicle type.
  It prefers the entry farthest from the playable area's centre among equal matches.
  The server records each land entry's spawn and destination in `SimSetup::entry_lanes`,
  including lanes that start inside the playable bounds. A vehicle move matching both
  ends follows the lane as drawn, with collision checks. LA v2.1's CHP car starts
  inside the playable rectangle on terrain the planner rejects (3,400 units onto the map),
  and Manhattan's ladder truck and engine share a 2,800-unit approach inside the map.
  Once clear of the spawn, a vehicle that stops behind a parked one finishes its entry
  there. On base
  mission 1 this takes the truck 2,500 units east across ground the route planner
  rejects. The truck stops there unless the player picked a destination
  (`net::CallUnit::to_target`), in which case a second move uses normal routing.
- **Scripted arrivals.** Montana's `DummyMutualAid` places units at `spawn05`,
  outside the playable area beside CR70. `DummyDriveToScene` checks for free
  space again after the wait. Each failed check moves the search 100 units
  along both axes, up to 20 times, potentially beyond the terrain. The script
  orders a move straight to the incident without an explicit entry lane.
  For ground units starting outside navigation, OpenEmery looks along the
  nearest street for a drivable point inside the boundary within 3,200
  units. The search follows successive segments of that street up to a
  junction. In 112 Venlo one tow truck approach crosses a segment boundary
  before the whole vehicle fits inside navigation. A vehicle facing away
  from its entry plans a turn around obstacles, checking the portion of
  its footprint already inside against the terrain. When two vehicles
  start close together and share an entry, the higher ID waits up to eight
  seconds for room to turn. After entry, the original move continues with
  ordinary routing and parking.

Placed objects use the map's command list. Spawned objects (traffic, bought units,
`cmd::Spawn`) use the prototype's defaults.
The scripts' refusals and messages go to stderr. `--squad` puts a test squad of the
player's on the roads nearest the camera (TLF, RTW, RHC, two firefighters, two
paramedics), because maps place no squad. `--input <file>` plays timed clicks, keys, calls (`<s> callout <id>`) and
screenshots in the window (`apps/oe-viewer/input_script.hpp`) to check orders without a
person at the controls. A timed right-click accepts an optional final `lctrl` or
`rctrl` argument. For example, `7 right 0.415 0.720 lctrl` holds left Ctrl through
both the press and release frames. The server receives the same modifier as on a manual order.

## Lights of vehicles and objects

Only switches are in the sim; what a lamp looks like and when it flashes is the renderer's
([presentation.md](presentation.md#lights)). `LightState` (per object):

- `cmd::SetLight` switches a group (blue, head, brake, special, blinker, traffic, work,
  searchlight). Players can switch blue lights on commandable vehicles under their
  control. Other light switches require a game command. `cmd::SetLightEnabled`
  (`GameObject::SetLightEnabled`) switches one light of an object off by its id.
- The tick each group was last switched on is kept: a flash pattern starts from its
  beginning. Blinkers that are on restart together when either changes.
- **Without a script** (`DrivingLightRules`, all values **likely**): brake lights while a
  vehicle slows by more than a quarter of its braking power, and 0.4 s after; a blinker
  1,500 units before a turn of its road route sharper than 0.95 rad within 500 units, until
  1.5 s after it. Not for aircraft; no blinkers off the road.
- `Snapshot::lights` holds the objects with a group on or a light disabled, sorted by id,
  with the switch-on times in simulated seconds.

- The clock is `cmd::SetTimeOfDay`; `cmd::SetDayCycle` (sent by the map loader, from the map's
  time gradient) says when it is night for scenery. Vehicle headlights use their own
  window from 20:00 through 08:00, plus fog, hail, snow or rain above 0.3. Traffic and
  vehicles with someone aboard follow it automatically. A script can switch them off
  even with crew aboard. An explicit on request stays set but the snapshot omits
  the beam outside that window in clear weather. Without a day cycle, explicit
  switches work at any hour. See [presentation.md](presentation.md#headlights-and-surface-lighting).
- Legacy `Game::CreateVehicle` starts squad vehicles with blue lights enabled before
  returning to the script. Station initializers such as AUBMP's then toggle them off.
  This default does not apply to ordinary map placements or civilian vehicles.
- `Snapshot::time_of_day` and `Snapshot::night` tell views the same.

## Debugging traffic

`oe-sim bench` options: `--traffic` runs the spawn points (with `--no-vehicles
--no-people` nothing else moves), `--vehicles N` sends only N vehicles,
`--hide-named` hides named objects first, `--no-people`, `--no-vehicles`.
`oe-sim spawns` lists the spawn points with their path and settings. Environment variables:

- `OE_SIM_TRACE=<id>`: one line per half second for that vehicle (position, speed,
  heading, route point, backing up, blocked time, overtaking, lane shift).
- `OE_SIM_SCENE=<id>,<tick>,<file.svg>`: draws streets (at their width), junctions
  (orange: claimed, with a line to the holder), vehicles (red: that one; green:
  driving; grey: parked; orange: named; dark blue: hidden) and its route, 3,600 units
  around it. `rsvg-convert` makes a PNG.
- `OE_SIM_DUMP=1`: lists vehicles still standing at the end and the nearest vehicle
  in front of each.

`oe-sim drive-check <game> [mods...] <map> --getaway <e4p> --police <e4p>` measures chases
(`apps/oe-sim/drive_check.cpp`): each run picks a random street (at least 900 long and 160
wide), puts the getaway car (vehicle type 28) in its right lane and a player's police car 650
behind it, lets the car escape and the police pursue after 2 s, and reports for each the
distance driven, time standing (under 50 units/s), time off the road (more than 20 beyond the
street's half width), weaves (the turning direction flipping above 0.25 rad/s at over
200 units/s) and the `DrivingStats`. `--runs N` (8), `--seconds S` (90), `--seed N`, `--run N`
only that run, `--verbose` a line per second (with `--run`, per 4 ticks) of both vehicles'
state, `--trace car|police` that vehicle's route searches with their decisions in words (as the
debug HUD's Pathfinding panel), each time it comes to a stop its route and the buildings and
props beside it, and with `--verbose` its next route points (with the gear of manoeuvre legs) on
every line. `--at x,y,degrees` starts the getaway there instead (one run), with the police 650
behind or at `--police-at x,y,degrees`: a stuck car from a play log (the debug HUD's Pathfinding
panel prints `path: unit ... pos x y, heading d deg`) is reproduced without the viewer.

`oe-sim trip-check <game> [mods...] <map>` measures ordinary move orders
(`apps/oe-sim/trip_check.cpp`): each trip puts a random vehicle of the map in a lane or beside a
street (`*` in its line), orders it to another such place, both of which an exhaustive search finds
connected to a street, and reports whether it arrived, stopped short, refused or got stuck, the way
driven against the shortest, time standing, below a third of top speed (summary only) and off the road, shunts (changes of direction) and the
time spent planning in the order's tick. This tool plans synchronously; that time is not a
measurement of a live game's wait for its route worker. `--trips N`, `--seed N`, `--traffic`,
`--siren`, `--strict` (no driving through
others), `--vehicle <e4p>`, `--run N` only that trip with its searches in words, `--verbose` with
its state every half second. Without a filter it also picks what cannot drive a road (trains,
barges, an aeroplane).

`oe-sim roads <game> [mods...] <map> --near x,y[,r]` lists the road nodes within r (800) of a
point with every link out of each (the node at its other end, street, half width, length), and the
props there whose shapes the tool has loaded: for
reading a junction a car drove strangely at.

## Plan: a navigation mesh

**Phase 5 (D-146, D-147)** uses Recast and Detour for walking, off-road
vehicle corridors and footprint placement. Street routes still use `RoadGraph`
and Stanley steering. Direct land drives and road exits use mesh raycasts.
The vehicle filter is Car by default and honours the prototype's mover class
for trucks and other specialised vehicles. Boat and ship routing stays on
the water network. The 64-unit grid retains `deck_height`, `shut_to_traffic`,
`road_share`, local lane checks and fallback when no mesh exists.

- Vehicle queries reuse thread-local scratch on the tick and the FIFO worker.
  A dirty rebuild waits for queued routes before replacing tiles. Unchanged
  ticks need no barrier.
- The host's Sim/Pathfinding panel can request `NavMesh::debug_polygons`.
  The server sends world-space triangles, decoded area IDs and terrain
  access for the watched class, capped at 512 triangles. The viewer draws
  these independently of collision boxes. See [Pathfinding](debug-hud.md#pathfinding).
- Map load collects active building and prop rectangles before building tiles.
  Each Detour polygon carries one flag per allowed mover class. Each class has
  an immutable filter with inverse speed costs. A missing or nonpositive speed
  blocks entry. Civilian and Squad pay 1.2 times the usual path cost on roads
  so they prefer nearby ground. This leaves their speed unchanged. Water
  supports divers and boats according to the terrain table.
- Each querying thread owns a `NavMeshScratch` with a Detour query, 16,384
  search nodes and reusable corridor and funnel buffers. Callers reuse output
  vector capacity. A raycast tests line of sight. Walking snaps endpoints within
  1200 units of the start and 600 of the goal in the ground plane. The funnel
  omits the start and preserves the destination. A partial corridor fails strict
  queries (`find_path` default), while walking orders (`allow_partial`) walk to
  the closest reachable point when the destination is cut off.
  A stranded walker goes directly to the nearest passable start and then follows
  the corridor. A failed search never authorizes a straight walk to the goal.
- A lone outdoor Move or MoveWithHose order runs inline. For larger batches
  the simulation thread takes the first request and shares the rest with up
  to four persistent workers using an atomic index. Workers read copied
  requests and immutable mesh data. The tick resolves standing spots in mover
  order before running the batch, so crowded moves to the same point still
  pathfind in parallel. Changed
  destinations and action-specific walks query synchronously. People in houses without
  usable interior navigation still walk straight.
- The mesh owns a heightfield copy and a terrain table. Each tile retains its
  resolved terrain, underlying ground or road, sparse deck heights and a border.
  The temporary fine grid can then be released. A rebuild rasterizes only that
  tile's triangles and reuses the saved inputs.
- Each tile counts identical oriented rectangles. A footprint splits Recast
  regions, then clears Civilian, Squad and Animal flags on the covered polygons.
  Footprints are not widened by the walker's radius, so paths can graze walls; widening
  by 16 units blocked the way in campaign Mission 1.
  A dragged object's footprint follows in steps of 64 units (or 20 degrees) and catches
  up when it comes to rest, so a drag does not rebuild tiles every tick.
  Other classes keep the underlying terrain costs. Spawning a non-mover with
  known collision shapes, repositioning or turning a tracked object, hiding,
  showing and deletion update footprints. A collapse removes the standing walls
  for walkers. Separately placed rubble retains its own collision shapes.
- `SetAreaTerrain` queues polygons in command order. A type allowing cars and
  boats restores the ground and streets. Other types use the terrain table index.
  The mesh applies edits at cell centres, preserving outside cells and footprints.
  Door and gate edits overlapping a tile border also update the neighbouring tile.
- Before the tick's walking batch, `rebuild_dirty_tiles` replaces each affected
  tile at most once with Detour remove/add. Later edits wait for the next tick.
  Paused ticks flush after callbacks. Active outdoor Move and MoveWithHose orders
  replan if a segment crossing a rebuilt tile becomes blocked. Group spots for walkers, vehicle exits
  and standing spots use the mesh when available.
- An empty mesh enables grid fallback, including after a build failure or
  exhaustion of the area table. A failed search on a valid mesh never retries
  on the grid.
- On the fallback grid, long thin barriers cover at least one cell across their width;
  removal uses the same dimensions. Road cells stay open. With no explicit shape, a
  stationary, narrow, upright street panel away from roads can also block walking.
  This bounds-based inference is a heuristic, not a decoded router flag.
- `nav_mesh.cpp` rotates Z-up (x, y, z) to Recast's Y-up (x, z, −y) and back. Each tile
  covers 64 × 64 cells of 16 units (1,024 units across). Its four-cell border
  lets neighbouring tiles erode the same ground before trimming their edges.
  The initial person settings are radius 16, height 112, climb 24 and slope
  below 45 degrees. Vertical resolution is 4 units.
- Each tile rasterizes the heightfield triangles it overlaps. A temporary
  16-unit `NavGrid` resolves the area grid, virtual objects and streets once
  for the whole build. The highest interpolated street deck replaces the
  terrain in road cells, including over steep banks. Terrain with a person's
  height (112 units) under the deck stays as a second layer ("Under bridges"),
  with the area grid's type there (water under a bridge stays water, land counts
  as road). Outside cells
  stay excluded even if a virtual object extends over them.
- Detour IDs 1–3 are land, water and road. IDs 4–62 hold the first 59 distinct
  named types encountered in grid order. More types fail the build.
  ID 63 is reserved for Recast. `area_at(x, y)` tests the containing tile's polygons and returns
  the grid index (4 plus the source index for named types) or 0 off the mesh.
- Up to eight workers including the loader build tiles from immutable inputs.
  The loader inserts finished tiles into Detour in row order for stable references.
  With 64-bit references, an unused vertex pads the tile when needed to align
  Detour 1.6's link array. Missing or malformed heightfields, extents above
  65,536 units per axis and build failures yield an empty mesh.

Next steps for navigation:

1. **Object footprints**. Refine the rectangles derived from collision shapes
   and bounds, accounting for doors and projected render meshes.
2. **Local avoidance** for people and vehicles (velocity obstacles such as ORCA),
   so units walk past each other instead of through each other (the original lets
   people overlap; the project wants better).
3. **Formations for groups**: ordered spots around the target (started with
   `MoveGroup`), several lanes of movement instead of one queue, slots kept while
   walking.
4. **Danger**: flee targets chosen on the mesh, away from fire, explosions and
   shootings, using each unit's heat resistance.

## Open questions

Facts to get from play observation of the original game (not to guess):

- Units: where a squad vehicle comes from and goes back to (`ReturnToBase`; no map field
  for it is known), whether people inside open houses can be seen, which door the
  original picks when a vehicle has several of one kind, and how fast helicopters climb
  and turn in cruise (today 300 units/s and 2 rad/s, placeholders).

- What exactly each response level allows: lights only vs lights and siren (lanes,
  red lights, speed). Today only `LightsAndSiren` drives in the middle.
- The rule for leaving the road vs parking at the road's end.
- Units of `Specs/vehicles.xml` `speed` and the precise interpretation of path offsets and speed.
- What the stored street width is. A close top-down view of `m05` puts the stored
  value at the middle of each lane and the kerb at about twice it; parked cars along
  KH streets stand just outside twice the value. The engine now reads twice the
  stored value as the half width (`street_half_width()`).
- Right of way at junctions: does the original have priority rules or stop signs that AI
  traffic obeys? Today every junction is an all-way stop, one vehicle at a time, plus the
  traffic lights above.
- Traffic lights: which groups does the original show green together, what are the
  `<seconds>` in their names, and how long are yellow and all red?
- How the original resolves gridlock: do vehicles pass through each other, wait, or
  get removed? OpenEmery lets the lower priority give way, and only after 20 s does an NPC vehicle pass
  through the driving one in its way (D-150).
- End of path: the official editor manual ([editor-manual.md](legacy/editor-manual.md))
  says objects on *Forward* and *Backward* paths are deleted at the end, while *Loop* and
  *PingPong* repeat. Placed vehicles should follow the same rule (today a placed vehicle
  stays where its path ends). Normal speeds per the manual: people 1.7–2.0, cars 6–9.
- The meaning of a spawn point's `limit` (most alive at once?). The `active` flag is
  **likely** the editor's "enabled at start" (off: spawns only once a script enables it).
- How the original handles barricades and gates on streets: do vehicles route
  around them, wait, or are gates script-controlled? (The road graph ignores areas
  today; the walk grid respects them.)

### Open questions: simulation LOD

- The radii (8,000 / 20,000 around a camera, 3,500 / 9,000 around a unit) come from the default camera
  (distance 6,000), not from play: how far do players zoom out and scroll while a call is going on far away?
- **Confirmed by play observation (2026-12-17):** a callout's place is *not* an interest; callouts go by
  distance only, like everything else.
- Coarse spread of fire (once in 4 passes) is tested on two houses only; a burning city far from every
  player has not been measured or compared with exact spread.
- Interest management of the replication (not sending far objects to a client at all) is the next
  step; the tiers are there to drive it.

## Ladder and basket

`cmd::PushLadder` pushes `Action::Type::Ladder` (`LadderOp`: BasketUp, BasketDown, EnterBasket, StopUseCannon, WaterOn, WaterOff, Install, Deinstall, MoveBucket, UseCannon). Per-vehicle state is `LadderState` (`World::ladder`, `src/sim/include/oe/sim/ladder.hpp`); timings are `SimSetup::ladder` (**likely**: 4 s install, 6 s basket, 2 s bucket; rule `ladder.turn_speed`, 0.6 rad/s). Rules:

- An installed vehicle does not drive (Move, Fly, FollowPath, ReturnToBase fail) until Deinstall (needs basket down and empty).
- Pack-up scripts order the vehicle BasketDown and Deinstall with somebody still in the basket (BFERF
  `remove.script`). With a Deinstall queued on the vehicle, BasketDown lowers the basket if it is up,
  then puts its person on the ground at the boarding point, so Deinstall succeeds. Without one the
  person stays in the basket (**ours**).
- For a DLK, the legacy move script gets `UnInstall` when the supports are out and
  `BasketDown` when the empty basket is raised. It queues lowering, retraction and driving
  in that order. OpenEmery refuses the move while the basket is occupied or moving, or
  while the supports are in motion.
- DLKs that declare `dlk_support_out` and `dlk_support_in` play those clips on setup and
  retraction through the replicated object animation. An interruption restores the starting
  pose. Clip duration is visual. The action still takes `install_time`.
- Install at a house needs the house within `install_reach`; in the open the target is the vehicle itself. The basket rises only at a house; it goes up and down in `basket_time`, a person in it follows its place (`Simulation::basket_position`).
- The folded ladder lies over the cab with its basket in front of the vehicle. `TARGET_DLK_BASKET_BASE`
  is the ground boarding point under it (the place of the attached `basket` prototype; without the
  parts, 40 units ahead of the front bumper, **estimate**), even when the basket is up.
  `TARGET_DLK_BASKET` follows the basket. A person climbing out stands on the ground there, or at
  the nearest passable place.
- A turntable ladder with attached prototypes `l1` and `basket` (and `base`, what it turns about) moves
  them. Its base turns at `ladder.turn_speed`: to the window before and while the basket is up there;
  in the open to where the person in the basket aims (TurnBase, Extinguish, Cool), the sections staying
  folded; otherwise back over the cab. The basket rises or lowers only once the ladder points at the
  window; Install and Deinstall advance only with it over the cab; a person boards a lowered basket only
  then; water from the basket waits until the ladder points within 0.1 rad of the target.
- What clients draw is `LadderPose` (supports out, turn, elevation, extension, basket lift, axis and
  foot), sent as ten `ladder:*` joint poses in the vehicle's `ChildStates::joints`.
- A person in the basket has `Mover::vehicle` = the ladder (not a seat). It may only do cannon work (Extinguish/Cool in cannon reach, no walking), TurnBase (turns the ladder), BasketDown (climb out when the basket is down), EnterHouse (basket up at that house), or a scripted LinkPerson at a stationary raised basket.
  Mission 20 uses DriveAwayPerson at the installed window to attach the civilian.
  The civilian follows the basket down with the firefighter.
- The basket operator uses the cannon during Extinguish and Cool or while holding
  the controls between UseCannon and StopUseCannon. The script WaterOn and
  WaterOff commands switch the police water cannon (type 18).
  See [water fixes](water-fixes.md) for monitor widths and cooling.
- With `water_on`, the cannon sprays ahead when it has no directed jet. An idle vehicle can
  aim it at a fire automatically (see “Automatic firefighting” above). Bucket effects remain open.

## Freeplay

Base-game script-less freeplay (`Specs/fp_params_*.xml` loaded by `codec::legacy::read_freeplay_params` into `model::FreeplayParams`, `src/sim/src/freeplay.cpp`, `src/sim/include/oe/sim/freeplay.hpp`).

- **State (`FreeplayState`):** deterministic RNG (`std::mt19937` seeded from `FreeplayParams::seed`, falling back to `SimSetup::seed`; the server sets that to a new number each game, `OE_SEED=<n>` repeats one, D-151), `event_frequency_factor` (initialized from `GlobalEventFrequencyFactor`, changed via `cmd::SetEventFrequency`), active `ActiveFreeplayEvent` list (`cmd::ShowFreeplayEvent`, `cmd::FinishFreeplayEvent`), and `freeplay_score` — all replicated in `Snapshot`, as are `freeplay_over` and `weather` (protocol version 10). The task list `FreeplayState::tasks` keeps every event shown (type, ticker key, start time of day, state open/complete/failed, points, and where it happens: the event's position and, for a director event, its target object, which a click on the task's row looks at), the oldest finished dropped past `kKeptTasks` (64); `Snapshot::freeplay_tasks` shares it (a new list only when it changes) and `Snapshot::freeplay` says the map is free play: the HUD's Tasks tab and score (protocol 26).
- **Director (`Simulation::update_freeplay`):** runs when `SimSetup::freeplay` and `SimSetup::freeplay_params` are set and `event_frequency_factor > 0`. Respects `InitialEventWaitDuration`, `MinDurationBetweenEvents` (+ per-event `MinDurationBetweenEventsOffset`), `MaxIdleDuration`, `InitialEventFrequencyBoost`, and chaos rating (`UpperLimitHard` with `Rating` weights). Spawns `EFP*` events through sim commands (`Ignite`, `ExplodeAt`, `InjurePerson`, `Contaminate`, `SetPersonBehaviour`) and auto-completes them when their primary target is extinguished, rescued, or arrested (casualties: see "Free play casualties" below). Random numbers come from `std::mt19937` through our own mapping (the standard distributions differ between compilers). The three freeplay commands are accepted from the game only. `EFPRunningAmok`, `EFPRowdy`, `EFPBecomingMurderer`, `EFPDemonstration`, `EFPRiotMob` and `EFPPunchFest` are played out ("Gangsters and crowds"); crime events without a dedicated scene use a fleeing civilian converted to an unarmed gangster. The snapshot marks fleeing gangsters, occupied getaway cars and vehicles executing `Evade` with `kFleeingSuspect` for the running-person radar and overhead icons. Panicking civilians stay unmarked. A crowd event ends when its crowd has gone, not when its first member is arrested. Player-owned units are never dispatched by the director.
- **Opening calls.** The director starts with one slot. Closing a scene, including
  failure, raises the limit to two, then three. At three, closing an event with
  ID above two lifts this limit. Script notifications consume no slots and
  closing them has no effect on pacing.
- **Call timing.** Each eligible class rolls independently per tick. Its chance
  is its frequency per ten minutes times the time or weather factor, global
  frequency and tick duration in seconds divided by 600. The initial boost
  applies until the first passing roll and again when no calls are open and
  more than `MaxIdleDuration` seconds have passed since the last scene closed.
  The minimum gap still runs from the previous start.
- **Call variety.** By default only one scene of a class can be open at once.
  `[max_open_events]` in `OpenEmery/compat.toml` overrides this by class.
  OpenEmery draws randomly among passing classes, trying a repeat of the
  latest task last so single-class scenarios still work. With a climate, lightning frequency
  scales with the current weather's flash factor. LA v2.1 endless sets theft
  to 50 and lightning to 90 per ten minutes, against 0.7 for each medical type.
- **Car theft** (`EFPEventCarTheft`). A civilian with a matching prototype label
  from `compat.toml`'s `car_thieves` list needs an unoccupied parked vehicle named
  `stolencar`. Horizontal edge distance must be below `MaxRadius` (default 50
  world units). Each qualifying pedestrian gets one draw. The thief walks to
  the car and boards before dispatch. Interrupted boarding releases the seat
  reservation. OpenEmery gives the approach 30 seconds. The driver takes the
  nearest `carthief*` lane and uses the attack-squad behaviour. OpenEmery
  replenishes the parking spot after cleanup once both ends are clear of
  players, the site is free and the vehicle is no longer being handled.
- **Amok driving** (`EFPAmokDrive`). A civilian traffic car already assigned
  to a path needs an `amokdrivepath*` lane closer than `MaxPathDistance`
  (default 1000 world units) and a pedestrian `escapepath*`. The director
  seats an unarmed gangster from `amok_drivers` and announces the call at once.
  A moving car can injure pedestrians on contact. After a stop the driver
  takes the pedestrian path. Recovery includes towing the car and clearing
  casualties from the scene.
- **Pursuit and scoring.** Both calls use occupied getaway cars, so normal
  pursuit and bailouts apply. A spikestrip can stop either car without
  an active ground pursuit. The tyre trap uses its oriented footprint. The car and driver escape together
  on completing their route. A stop alone earns no points. The director
  remembers custody until the driver leaves the map. A living injured thief
  taken to hospital also counts as rescued. Death starts a timer
  lasting 90% of the minimum cleanup wait. Once that expires, an exposed
  body on the ground is removed and the call fails.
  Both calls and breakdowns exclude player units and rolling stock, including
  vehicles identified by the `rail_vehicle_folders` compatibility list.
- **Civilian breakdowns** (`EFPEventCivilcarDefect`). The director prefers civilian traffic
  and path followers, falling back to anonymous or parking cars. It stops the car and
  sets it on fire before announcing the call. Traffic retirement and wreck cleanup leave
  it in place. The mode's `AverageTimeTillExplode` is in seconds (fallback 90). We interpret
  the stated 50% spread as a seeded uniform draw from half to one and a half times the mean.
  If still burning at the deadline, the car attempts to explode once. A script veto consumes
  the timer and leaves the fire and towing objectives in place. Putting out the fire cancels
  the timer and enables towing. A new fire blocks loading and return to base until it is out.
  The tow vehicle must return to base with the car to earn the reward, even after a blast.
  The simulation handles blast damage. Deleting the car calls off the event without payment.
- **Traffic accidents** (`EFPEventCarAccident`, `Simulation::start_accident`). The director
  draws an unused layout with a primary `ccar_<n>` vehicle. It matches the numeric part exactly,
  including leading zeros and allowing patient suffixes like `_a`. It skips incomplete layouts
  and checks `SafetyRadius` around the primary wreck for player units (**likely** metres).
  A layout is unavailable while its call is open. If none are available the director skips this event.
  - **Reuse (OpenEmery rule):** on success or failure, `FinishFreeplayEvent` restores the hidden
    layout. Each replacement wreck and patient gets a fresh ID and its original placement,
    commands, person traits and blocked-person flag. Completed tasks keep the old IDs.
    Surviving static debris is hidden in place so the same map collision shapes can be
    switched on again. The next selection still
    respects the configured event interval and safety radius. There is no separate per-scene
    delay. The original game's reuse timing is **unknown**.
  - Visible casualties need medical care. As for scripted layouts, the director requires
    [the enclosure flag](legacy/freeplay.md) and a named patient in the same scene.
    A trapped patient stays hidden but loses life (`LifeDrain` in life per second,
    **likely**) until a firefighter finishes `UseEquipment` with shears within reach.
    The patient appears by the firefighter. Stale or broken links do not trap anyone.
    Unflagged scenery vehicles need no tow.
  - **Placement (OpenEmery rule):** after the tick's scripts, check visible civilian
    accident patients and newly freed occupants once, in ID order, including while paused.
    Keep clear positions
    and leave carried, escorted or explicitly blocked patients in place.
    If a patient's footprint overlaps a solid ground vehicle at the same height, look
    within 400 world units for dry, passable ground clear of vehicles and other people.
    Keep the requested position if no spot fits. For script-managed calls without a
    director layout, an initially injured, newly injured, shown or first-placed patient needs an overlapping
    wreck (occupied by a trapped person, towable, reserved for recovery or destroyed)
    to trigger this search. When a wreck is shown later, overlapping patients are checked
    again. Confirmed accident patients and extractions sharing a roadside spot are separated
    after the vehicle overlaps are resolved. Later traffic does not displace a patient.
  - **Confirmed by play observation:** transport the patients and remove the wrecks to finish.
    A loaded wreck leaves with its carrier on `ReturnToBase`. The usual automatic wreck
    cleanup skips active accident wrecks.
    **OpenEmery rule:** as with medical calls, losing more than half the patients fails
    the call. A patient who disappears without rescue counts as lost. The call still waits
    for the remaining living patients and every wreck. The original failure threshold is unknown.
  - Tests in `test_freeplay.cpp` cover mixed scripted and prepared placements, rotated
    wrecks, stale and broken links, timed extraction, treatment, transport, towing,
    safety distance and reuse after success and failure.
- **Medical calls** (`freeplay_incidents.cpp`). The director picks an available civilian
  already on the map, including a resident of an open house. Falls and shock start at
  75% of maximum life, food poisoning and circulatory collapse at 50%, heart attacks and
  strokes at 25%. Collapse, heart attacks and strokes require an adult. An empty pool
  skips the call. A dead patient fails the call after 90% of the minimum cleanup wait
  once the body can be removed.
- **Random and cigarette fires** draw one fire child on a prop or building. An indoor,
  exhausted or inactive point cancels the draw. The `NoHouses` variants use props only.
  Cigarette calls draw an adult near fuel. `MaxDropDistance` expands the search from
  that adult to all overlapping 128-unit cells. OpenEmery tests object centres against
  these cells. The standard supervisor clips rotate among 28–31 for cigarette fires
  and 33–35 for random fires. Custom supervisor keys are preserved.
- **Lightning strikes** sample random locations in the walk grid until a bolt hits
  or `SearchDamageRounds` runs out (default 1, capped at 1024). A miss flashes
  without opening a task. `DamageRadius` (default 5 world units) measures horizontal
  distance to pedestrians and individual active exterior fire points. All eligible
  hits at that location take effect. OpenEmery visits nearby objects in increasing
  distance from the strike, breaking ties by ID. If the last hit is a pedestrian,
  the task tracks that patient, otherwise it tracks the ignited objects. The exact
  search bounds, visit order and attribution of subsequent fire spread remain open.
- **Short circuits** draw an open house with ground access one time in five and a
  closed house otherwise. `BurnHouse` and `InjureInhousePersons` are independent
  percentage rolls, each defaulting to 50. Only the open house branch can injure
  one resident. A fire starts on one usable exterior point. A call needs at least
  one outcome. A combined call stays open for both firefighting and patient delivery.
  The supervisor uses 03, 04 or 05 for a fire, injury or both.
- **Free play casualties.** A living patient is rescued when a vehicle leaves the map
  with them in a transport place (`ReturnToBase`) or a carrier hands them over at a
  scripted hospital (`PutInBase`). `Simulation::rescue_patient` credits
  `InjuredSavedReward` once per rescue. Giving this reward at an on-map hospital
  is an OpenEmery assumption. Treatment and loading alone leave the call open.
  Group casualties fail when more than half die. Decontamination clears an uninjured
  hazmat victim. The director adds the configured `Score<Name>` to the budget on
  success and deducts it on failure, separately from `Worth` in points. Whether
  `MaxBudget` applies to this reward is unknown.
- **A call closes only when it is over (2026-12-18).** A play test saw a demonstration complete on its own within seconds. Rules now (`Simulation::update_freeplay`): *fire* — over when the fire is out **after it burned** (seen burning, or burning at the start); a thing that never caught within 15 s is called off, and a car with no fire data is never picked. *Crowds* (demonstration, riot mob, brawl) — over when the crowd has gone **after it had two members**, whatever happens to its first person; a crowd that ended before it gathered, or is still one person after 120 s, is called off. A demonstration with a unit of ours near goes home after `CalmDownTime` seconds of it, not at once (its mood starts at 0, which used to count as "calmed down"). *Casualties* — as above. *Crime* — arrested, dead or gone. **Called off** means the task is Failed with 0 points and no money. *No scene, no call:* an event that finds no target (nobody to be the perpetrator, nothing that burns) is not shown at all, and the director tries the remaining passing classes in the same tick; the kinds it does not play out (for example `EFPZombie`) therefore never appear (they would stay in the list for ever). Tests: `tests/sim/test_gangsters.cpp` (lone demonstration, calm after `CalmDownTime`), `BFERF: calls of the director are still open half a minute after they came in`. The exact cause of the observed instant close is **not known** (it could not be run); these rules remove every path that could close a call before its scene existed, and the BFERF test lists a call that still closes early.
- **Loading:** the server reads `Specs/fp_params_endless.xml` of the mod (else the game's); a file that does not load gives a note and **no director at all** (no calls, weather, clean-up or start budget). Comments end at their first `-->` ([formats/specs-xml.md](formats/specs-xml.md)): counting nested `<!--` made BFERF's and KH's files fail (BFERF free play had no calls; fixed 2026-12-17). Tests: `tests/codec/test_freeplay_params.cpp`, and `BFERF: the engine's director sends calls...` in `tests/script/test_freeplay_start_game_data.cpp` (the harness loads the params only with `start(mod, true)`).
- **Script API:** `Game::ShowEvent` creates an active freeplay event and returns its id; `Game::SetEventFinished` closes an active event and updates score; `Game::Get/SetGlobalEventFrequencyFactor` read and update the simulation's frequency factor.
- **Time of day (`<timezones>`, **likely**):** each block holds from its `starttime` until the next one; before the first of the day the day's last holds. A block's factor multiplies the event's `AverageFrequency` (pickpocketing, runningamok, murderer, shoplifting, bomber, rowdy, hostagetaking, arsonist, rabiddog, demonstration, bankrobbery; other events are not scaled), and `vehicletraffic` / `persontraffic` divide the wait between NPC spawns (0 stops them). The map's spawn limit stays.
- **Weather (`<climate>`, likely):** starts in `initial`, stays a random `minduration`..`maxduration` seconds, then moves along a weighted `transition` (`cmd::SetWeather`, the game only). `Snapshot::weather` carries the named state and current fog; the live values, ground wetness and sound loops follow the transition as described under [Weather](#weather).
- **Clean-up (`<cleanup>`, **likely**):** once a second, destroyed vehicles and dead people that belong to no player are removed `wait min`..`max` seconds after they appear, once no player unit is within `deletewreck` / `killedperson` `safetyradius` (metres, 62.5 units; a huge value such as KH's 2000000000 means never). Occupied, towed, loaded and carried ones stay. `choppedtree`, `deleteobject`, `unburnobject`, `restoreposition` and `sliceablecar` are read or ignored but not applied.
- **Challenge:** `ServerOptions::challenge` (`oe-viewer --challenge`), or a map with `challenge` in its name, loads `fp_params_challenge(_mp).xml`. The rating limits rise by `TimeFactor` each tick (the file's own comment). When the rating exceeds `UpperLimitHard` (risen) by `ChallengeAbortRatingDifference` (**likely**), `cmd::EndFreeplay` sets `Snapshot::freeplay_over`, shows a message of our own text and stops the director. The clock and the units keep running; there is no end screen.
- **Pickpocketing and shoplifting** (`freeplay_theft.cpp`). Both need two distinct civilians.
  A pickpocket follows someone within `MaxDistance` (50 world units per metre), turns and
  must still be within 80 units to steal. Only then do the task and supervisor message appear.
  A missing victim, a failed route or an interrupted approach cancels the setup without points.
  The victim protests for 20 seconds. An armed pickpocket gets a pistol and the attack-squad
  behaviour. Street thefts without a named escape route use normal flight.
  Shoplifting requires an open house named `shop`, a ground entrance and a pedestrian
  `escapepath*`. The thief leaves first. After `VictimWaitTime` the witness walks
  `VictimMoveDistance` metres beyond the door, waves for `VictimWaveTime` seconds and returns.
  `Armed` and `IsArmed` are percentages, so 0.5 means half a percent. A shoplifter uses the
  civilian-like armed or unarmed gangster behaviour. Thieves take the nearest escape path
  by segment distance. Arrest or removal closes the call, a dead thief fails it.
  **Approximations** include the 30-second approach limit, ordinary movement speeds,
  immediate scoring on arrest or death and the civilian filters. The base map has three
  empty shops. Until indoor traffic is simulated, a completely empty shop can draw two
  temporary actors from enabled pedestrian spawn points. Existing occupants take precedence.
  The cleanup pass retires temporary actors from shops and window rescues
  when their scene and actions are over and they no longer need care or custody.
- **Automatic trains** (`freeplay_trains.cpp`). The first unassigned vehicle named
  `train<number>` leads the remaining cars with the same name in placement order.
  A matching open path is required. Names ignore case. Cars wait 8000 units back
  along the first segment. Once more than `TrainCycle` seconds have passed, the
  train follows the path forward and continues 5000 units beyond its end before
  the next wait starts. Zero allows departure on the next tick. Pausing event
  selection or losing a challenge leaves trains running. The track mover starts at the entrance and
  uses 1500 world units/s (**likely**). Cars follow in a straight line as above.
  The simulation checks the locomotive and each carriage against nearby mover
  footprints with a 100-unit height tolerance (**approximation**). A struck
  road vehicle becomes a towable wreck. An ordinary pedestrian takes an energy
  injury with 100 life and loses 5 per second until stabilized. The injured
  person leaves ambient traffic but stays in the client snapshot for rescue.
- **Level crossings** (`freeplay_trains.cpp`). For train N, crossing I (0–9)
  pairs `railgate_aI_N` with `railgate_bI_N`. The two sides can have
  `railgatelight_` lamps and `railgatearea_` virtual objects with the same suffixes.
  During a run, pedestrians following paths wait in the `railtrigger_I_N` strips
  (player units and squad members are never held).
  Those already between the arms can finish crossing. Each moving arm
  plays its own sound at its location.
  Every ten ticks the lamps turn red and each arm checks its own area. A person
  or vehicle in the way delays that arm. A closed gate temporarily applies
  Barricade movement speeds where the terrain types are available. The grid
  tracks overlapping arms independently. Route jobs plan on the underlying
  terrain and walkers can wait at an arm without losing their route. Civilian
  drivers brake at the crossing. The arms reopen and the lamps go dark when
  the train clears the route. Gate changes leave the walk mesh and any
  script edits to the underlying terrain intact.
- **Automatic gates** (`mission.cpp`). Map triggers named `gate_*` (case-insensitive,
  such as base HQ `gate_amb`/`gate_fir` or mod barriers like `gate_bf1`/`gate_bf1_2`)
  open every `Object` of the same name whose prototype defines `open` and `close`
  animations while any active trigger with that name holds a matching actor (using the
  trigger's own filter flags, e.g. `kSquadVehicle`), and close them again once all
  matching triggers are clear. Runs in both free play and missions, playing `gate01.wav`
  at the gate on each transition.
- **Traffic light failure** (`EFPEventTrafficLightFailure`). The director
  chooses a visible, intact lamp in a signal group, excluding burning lamps,
  active event targets and objects already marked usable. The lamp stays dark
  through phase changes and gains `OF_USABLE`. The base engineer's `Use` takes
  ten seconds (an OpenEmery estimate, as for crossings). Interrupted work
  leaves the call open. Completion removes the flag and restores the current
  signal colour. The other lamps keep their normal phases.
  Drivers ignore the signal when the whole group is dark.
  A script can also close the event or queue a direct repair.
- **Railway crossing failure** (`EFPEventRailwayCrossingFailure`). The director
  draws a train and then a pair. It cannot fail a crossing during a run. The
  call points to side A. Both lamps show yellow and both arms stay open and
  gain `OF_USABLE`. The engineer's `Use` takes ten seconds on either arm.
  Interrupted work leaves both arms available. Completing the action scores
  the event once and clears the fault on both sides. A script closing the call
  also removes the fault. An incomplete pair cannot start a call. Missing lamps
  are tolerated so a mod's crossing remains repairable.
- **Water rescue** (`EFPEventSuicideDrowning`, `freeplay_rescues.cpp`). The director
  picks an outdoor civilian, then looks for the nearest `drowning*` path within
  `MaxDistance` metres (one metre by default). The walk reserves a call slot.
  Interrupting the walk or the jump cancels the setup without a dispatch. The
  civilian jumps at the bank and the call appears after the splashdown, where
  they landed. OpenEmery projects the last leg
  another 200 world units and requires water there with no bridge deck.
  A jump across the bank uses the active liquid's surface for impact.
  Injury and life loss start on entry for civilians without Dive. Pickup ends drowning and preserves the
  remaining life. The call stays open until the patient leaves the map.
- **Window rescue** (`EFPEventSuicideWindow`). A hidden `person_suicide_window`
  marks the position and facing at an open house. The marker stays available for
  later calls. The visible civilian uses a loaded prototype from the compatibility
  list `window_civilians`, falling back to the marker's prototype. The house
  accepts a megaphone. Each completed negotiation there rolls `ChanceChangeMind`.
  Acceptance ends the countdown and the civilian leaves after ten seconds.
  Refusal adds `WaitingTimeIncrease` to the remaining `WaitingTime`. A jump pad
  stops the countdown during inflation and the rescue completes on landing.
  A linked civilian must be released outside. On expiry OpenEmery waits for
  the civilian to become idle, then starts the fall. OpenEmery
  places them on the ground 150 units ahead immediately. Both rescue calls
  defer failure after death until cleanup (90% of the minimum cleanup wait).
- **Railway rescue** (`EFPEventSuicideTrack`, `freeplay_track.cpp`). The director looks for
  an available civilian within 50 world units of a `path_suicide_track*` segment. A loop,
  a path without a second point or an interrupted walk cannot open a call. The walk reserves
  a director slot. On arrival the person lies down in `layingwounded03` and takes the
  unarmed gangster role so the profiler can target them. They remain uninjured.
  A completed `Negotiate` on this person rolls `ChanceChangeMind` as a percentage.
  Refusal allows another attempt. On success the person waits one second, resumes their
  civilian role and takes the same path back. Arrest or removal from the tracks by a
  rescuer also succeeds. The task fails if the person dies or disappears without rescue.
  **Approximations** include choosing among civilians already near a path, immediate
  scoring on rescue or loss, and testing the footprint of a moving track vehicle at
  the person's height. The train schedule is independent of the call. The base-map check
  leaves ordinary placed paths running.
- **Bank robbery and hostage taking** (`freeplay_hostages.cpp`). The director
  picks an outdoor civilian whose prototype label matches the mod's
  `house_robbers` list and an unlocked open house named `bank` or `hostages`.
  The distance must be strictly below `MaxDistance` in metres, including height.
  The call opens at the building only after the suspect walks through its
  entrance and finds a resident. The guard draws a pistol and the residents
  become hostages. A dead hostage fails the standoff. Releasing the survivors
  restores their prior behaviours and clears only a megaphone flag added by
  this incident. The director allows one scene of each kind at a time.
  OpenEmery reserves the participants during the approach while other
  call types remain eligible. The 60-second approach limit is an approximation. Banks need one resident.
  A hostage site needs two, or one designated `house_person` as on the base
  map, where indoor pedestrian traffic is still missing.
- **Bank exit.** After `TimeInBank` (default 15 seconds) the robber releases
  the residents, leaves on foot and heads for the nearest `escapepath*`.
  Arrest or removal resolves the call: arrest succeeds, removal without custody
  counts as got away and fails. Finishing the escape route fails it.
  A dead robber fails it after the same cleanup delay as a dead car thief.
- **Getaway demand.** A hostage site accepts a megaphone. The initial window
  is 300 seconds. The first completed negotiation at that building shows
  `ID_FLIGHT_CAR` and restarts the clock with `TimeFlightCar` once. Expiry fails
  the call and the guard attacks the captives using normal combat rules.
  A stopped police getaway car (type 19) within 25 metres can be handed over
  even before negotiation. OpenEmery requires an empty, usable car and a
  `carescapepath*` on the map. The guard releases the captives and walks
  outside to board. If boarding stalls for 60 seconds, OpenEmery sends the
  guard on foot instead. The car loses player control, becomes a one-seat gangster
  getaway (type 28) and takes the nearest matching route. Its `rifle` child,
  if present, enables automatic fire while occupied. The original task stays
  open through pursuit and bailout. Escape fails it and removing a suspect
  taken into custody succeeds. Boarding retries at most once per second.
  If the car disappears or boarding takes a minute, OpenEmery falls back
  to the pedestrian exit.
- **Area hazards.** Earthquakes schedule house fires and injuries during the shake. Hail damages
  vehicles and injures people over ten seconds. An electrical fault stays live until a worker
  finishes using the box. Flash strikes can hit several people and fire points. Gas and bomb
  explosions use separate marker materials. See [freeplay events](legacy/freeplay.md) for
  eligibility, timing and completion. Bird flu contaminates biologically and radioactive clouds
  atomically. Arsonists periodically ignite nearby fuel. Snipers use a longer-range active shooter.
- **Open** work includes window fall animation, area damage, calendar events, several Deluxe
  incidents and full editor script support.

## Purchase

Free play's vehicles are owned (`sim/fleet.hpp`, `src/sim/src/fleet.cpp`): the base holds a
number of them, the player buys more and sells them, and only an owned vehicle at the base can be
sent in. Facts from the original: docs/legacy/ui.md "Vehicle list and purchase panel"; the
interface: docs/presentation.md "In-game interface".

- **State:** `Simulation::fleet()` (`Fleet`): `active`, `parking` (the base's spaces) and per
  vehicle of the catalogue (`FleetUnit`) how many are `owned` and the `buy_price` and
  `sell_price`. Which are on the map is not stored as a count: `cmd::DeployUnit` links the object
  made to its unit, and `fleet_deployed(unit)` counts the linked objects that still exist. A
  vehicle that leaves the map (sent home, removed) is back at the base.
- **The start:** `Session::create` reads `Specs/freeplaybase.xml` (`freeplaybase_mp.xml` on
  `mp_` maps, `freeplaybase_d.xml` on `_d.` maps, falling back to the first;
  `codec::legacy::read_freeplay_base`) on a free play map without a mission and executes
  `cmd::SetFleet{make_fleet(...)}`: one entry per vehicle of the catalogue with a free play
  prototype listed in the mode's fleet file and not marked `<hidden>`. A count of zero
  permits buying. An omitted vehicle stays out of the menu. The initial fleet size comes
  from `<vehicle prototype count>` (matched by prototype, case and slashes ignored). The base game's file
  lists 24 vehicles (NEF 3, RTW 3, RW 3, TLF 2, GTF 2, DLK 1, STW 3, MTW 1, SW 1, PHC 1, FGRI 1,
  ASF 3), BFERF's its desk units (`__Leitstand`, BFE_ALL once). Without the file, outside free
  play and in missions there is no fleet (`active` false) and every unit is sent without owning
  it, as before.
- **Prices:** cost price = the unit's free play `<price>` × `BuyFactor` (**confirmed**: the LPF,
  3000 × 10 = 30.000 on shot 090612); sale price = cost price × `SellFactor` (**likely**; 0.5).
  Deployment costs, paid when one is sent in = the vehicle's price + the prices of the persons in
  its seats (**confirmed**: TLF 2500 + 25 = 2.525, LPF 3000 + 25 = 3.025). The MTW on shot 090747
  shows 926 where its parts add up to 875 (500 + 3 × 25 + 300 for the profiler): **unknown**,
  perhaps `SquadPriceGrowth`, which is not applied.
- **Free Spaces** = `parking` (`MaxParkingSpace`, 35) − vehicles owned (**confirmed**: 35 − 24 = 11
  at the base game's start; the tooltip calls them the base's free parking spaces). Vehicles on
  the map still take their space.
- **Commands:** `cmd::BuyUnit{unit}` (any player: needs a fleet, the unit, a free space and the
  cost price; takes the money), `cmd::SellUnit{unit}` (any player: one at the base; pays the sale
  price), `cmd::SetFleet{fleet}` and `cmd::DeployUnit{unit, object}` (the game only). Refusals
  answer `event::CommandRejected`. Money is the shared `Simulation::money()`; there is no money
  per player yet.
- **Sending one in:** the client sends `net::CallUnit` with the crew chosen in the purchase panel
  (`crew_chosen`, `crew`: person unit ids, at most `kMaxCallCrew`; the server checks they fit the
  seats and may sit in it, `UnitCatalog::crew_fits`). The server takes the deployment costs, and
  with a fleet needs one owned that is not on the map; after spawning it executes
  `cmd::DeployUnit`. A host's free unit (`free`) costs nothing and is not counted.
- **Views:** `Snapshot::fleet`, the fleet with `deployed` filled, rebuilt only when it or a
  deployed count changed, and replicated whole when it changed (protocol 26). The viewer turns it
  into `ui::HudFleet`. Send to target holds the unit, crew and quantity locally until a
  right-click on the ground. Escape cancels. Left-clicking the minimap moves the camera.
  Each targeted call asks the mission's `OnCheckSendToTarget(Vector*)` about the ground
  position before charging or spawning. A false result vetoes the call. The viewer
  leaves targeting on submission and gets no rejection notification. An accepted vehicle
  clears its entry lane before heading to the target. Replacing a destination
  while driving in keeps that approach and replaces the orders after it.
  The LF requires a [drop point](fire.md). A boat trailer (vehicle type 13) arrives with a
  [rescue boat](boat-launch.md): the catalogue's hidden vehicle of type 12 (the base game's
  `FMB`). A mod without one gets the empty trailer and a line in the ticker saying so.
- **Busy land entries.** The server checks the incoming vehicle's oriented footprint against
  live ground vehicles, including those created earlier in the same tick, with 80 units of
  clearance along the lane. Each client can have up to 64 calls waiting; the limit does not
  touch calls that can go at once. Every five ticks the server retries them in order at each
  entrance. A waiting call holds its money and fleet vehicle: a new call cannot spend them.
  Funds and fleet availability are checked again at dispatch (a script may have spent the
  money), and a player whose waiting call fails is told in the ticker (addressed through one of
  their objects; a player with none yet: everybody reads it). Waiting calls disappear on
  disconnect and on a map change. Set `OE_GAME_DIR` and `OE_MANHATTAN_DIR` to run the server
  regression for a simultaneous ladder, engine and two ambulance dispatch and the ESU headings.
- **Freeplay income.** The clock starts at `starttime` and advances at 24 times
  `TimeSpeedFactor` until a script overrides the speed. Crossing noon naturally
  adds `Earnings` to the shared budget up to `MaxBudget`, including zero. A higher existing balance
  stays intact. A pause or script clock jump pays nothing. The [911 payout checks](legacy/freeplay.md#noon-income-in-911)
  also found a cap at zero. Other modes and clock multipliers remain open.
- **Not built:** `SquadPriceGrowth`, money per player in
  multiplayer; buying persons (the original buys only vehicles; persons are paid per deployment).
- Tests: `tests/sim/test_fleet.cpp`, `tests/codec/test_freeplay_params.cpp` (freeplaybase),
  `tests/net/test_net.cpp` (replication), `tests/ui/test_hud_purchase.cpp`.

## Economy and profile

`OEEconomy` and `OEProfile` ([modding/openemery-api.md](modding/openemery-api.md)), `economy.cpp`.

- **Commands.** `AddMoney`, `BuyUnit` and `SellUnit` as before; `SetFleetOwned`, `SetFleetPrice`,
  `SetUnitAvailable`, `SetProfileData` and `RemoveProfileData` (the game only). `EndFreeplay` has
  `quiet`: a script's end shows no "challenge lost" line.
- **Money** is clamped to int32 (`Simulation::set_money`); the mission rating's `spent` is computed
  in 64 bits.
- **Events** `MoneyChanged`, `UnitBought`, `UnitSold` are queued only while somebody is subscribed.
- **Out of service.** `Fleet::unavailable` (unit ids, vehicles and persons) is part of the
  replicated fleet, so the purchase panel greys Buy and Send. `BuyUnit` and the server's call of a
  unit (the unit or one of its crew) are refused; selling and vehicles already on the map are not
  touched. `cmd::SetFleet` keeps the list, and a change of map carries it on. The server tells the
  simulation the catalogue's ids (`set_unit_ids`), so that a mistyped name is refused.
- **Profile values** live in the data store under `DataScope::Profile`, one owner per mod
  (at most 64 mods, 512 keys each, strings of 1024 bytes of UTF-8; int, float, bool, string).
  They are not part of any view. The mod is the folder the running script's file came from; a
  script that is no file of the mounted folders uses the key up to its first dot. The name is made
  safe for a file (`profile_mod_id`).
- **Files** (`oe/server/profile.hpp`): `<config folder>/profile/<mod>.toml`, a `[values]` table in
  the native writer's form, beside the mod settings. All files there are read when a game is
  created, before any script. The server writes changed mods on another thread at most every
  5 s, and on a change of map and at the end, into `<name>.new` then renamed. A file that is not
  TOML, has no `[values]` or is over 4 MiB is renamed to `<name>.broken` with a warning. Values
  that do not fit are dropped with a warning (and gone at the next save). Without a config folder
  (tools, tests) nothing is read or written.

## Missions and triggers

Stage S3 of [script-roadmap.md](script-roadmap.md). State and rules: `oe/sim/mission.hpp`,
`src/sim/src/mission.cpp`; script side: `src/script/src/api/mission.cpp`.

**Start.** On a map that `Specs/campaign.xml` lists (`codec::legacy::read_campaign`,
`model::Campaign`), the server starts with the mission's budget and calls
`LegacyScriptHost::start_campaign_mission`: it loads the script, makes the mission active
(`cmd::SetMissionActive`) and calls `Start()` on its `MissionScript` object
(`ServerOptions::campaign`, on by default). `oe-tool scripts <game dir>` starts every
mission of the campaign this way and runs it for 60 game seconds.

**Briefing order.** Mission 20 opens its second briefing before assigning the
new mission text. Showing the briefing restores the interface hidden for the
scene transition, or the player cannot resume giving orders. An open briefing follows changes to that text. A dismissed
briefing stays closed and a separate notice keeps its own text.

**Changing maps.** In an active single-player campaign, `Game::LoadMap(path)`
requests a change at the end of the tick. The server checks its mounted map
layers before accepting one request. Missing maps, duplicate requests and
multiplayer return false. A true result means the request was accepted.
The server reports any decoding error when it loads the destination.

The new simulation inherits the mission state, clock, speed, budget and
script interface. Named timers keep their absolute deadlines. The same
script host binds to the new simulation without calling `Start()` again.
Map objects, actions, selections, triggers and pending object callbacks stay
behind. The next map's random seed follows from the one before it (the server's notes print
each), so a campaign started with the same seed repeats. The mission's unit catalogue and the
[compatibility rules](#compatibility-rules) apply on every map.

<a id="campaign-checks"></a>

**Checking startup.** `oe-tool missions <game dir> [<mod dir>...]` skips the neutral
script calls. It runs the base campaign, then each mod separately over the base,
using the mounted campaign (which can include freeplay placeholders). Set
`OE_SCRIPTS_FILTER` to a case-sensitive substring of the mission script path.
Each corpus must run at least one mission. Missing non-add-on maps, startup
failures and script errors fail this check. A running mission can pass.

**Checking completion.** `OE_CAMPAIGN_REQUIRE_SUCCESS=120 oe-tool missions <game dir>`
(also available on the base campaign in `oe-tool scripts`)
stops at a terminal result or the given time limit in game seconds (1–86400), lists
pending and failed objectives and exits unsuccessfully for a timeout, loss, script
error or empty run. It issues no player orders. The 120-second base run on 2026-12-21
left all 20 missions and the tutorial running without script errors.
The [installed campaign scenarios](campaign.md) issue orders and check for victories separately.
The separate script survey supplies a nonempty integer interval to `GetRandomValue`.

**Mission 1.** The server test in `tests/script/test_mission01_game_data.cpp`
mounts the installed game and runs the campaign mission. Run it with
`OE_GAME_DIR` set, targets `oe_tests_server oe_tests_audio` and
`ctest --preset check -R "Mission 01"`. The audio test mixes the installed soundtrack.
A local client exercises dispatch, entry jump, selection, the first patient's Lift and
EnterCar orders, and the firefighter's Pull, MoveTo and StopPull orders. It checks the
plank's replicated position, mission audio and the transition back to the doctor.
It also reselects the firefighter carrying the freed patient, requests the command
bar and pointer, and runs through the collapse. In the viewer, carried patients
are excluded from selection so an overlapping patient cannot take the carrier's click.
The test still shortens journeys by placing units near work sites and issues some
simulation actions directly. The script decides both rescue and two-death failure.
Mouse picking and other guided detours need manual checks.

The first patient's guidance checks for exactly one selected paramedic team until the
patient is carried. Clearing selection immediately on Lift sent the tutorial back to
team selection during the approach. OpenEmery keeps the team selected on Lift during
missions unless the command specifies its own deselection rule. The original timing
is **unknown**.

The first ambulance check depends on `EActionLeaveCar`. Parameter 0 contains
the vehicle ID both before and after exit, even once the passenger has left.
Interpreted actor members can hold zeros or stale bytes when a script asks
`IsValid` before construction. On the supported C++ ABIs these handles have
a virtual table pointer in their first word. The binding compares that word
with live instances of the requested class and its subclasses. An unknown
table returns false without an indirect call. This assumes readable storage.

The server supplies a starting fire on the matching church scene's barrel.
The two frozen pieces receive approximate horizontal velocities on release
because the physics world lacks the church surfaces. One travels towards the
barrel and the other towards the second worker. The worker has a contact sensor.
Jolt reports the impacts and the script handles the injury, force, sparks and
wood pile fire. The original deflection and initial fire setup are **unknown**.
A velocity assigned to a frozen body takes effect once when it becomes dynamic.

**Native maps.** Outside free play, a map with conditions starts a mission. The server
checks at the first tick and every five ticks thereafter. All positive conditions must
hold together, any matching negative wins ties and a map with only negative conditions
cannot auto-win. A visible condition uses its text or counter name as objective key.
These are OpenEmery rules. Legacy campaign scripts still decide via `GetMissionState`.

**State** (all changed through commands; the mission's commands are for the game only, a
client's copy is rejected): result and cut-scene flags (`MissionStatus`), objectives, the
countdown, named timers, counters. Status, objectives and countdown are replicated
(protocol version 9). `cmd::EndMission` ends a mission once; after it nothing is called.

**Calls into the script.** The simulation asks its mission handler
(`Simulation::set_mission_handler`, `sim::MissionCall`); only while a mission is active and
running:

| Callback | When | |
|---|---|---|
| `Update` | every tick | |
| `GetMissionState` | every running tick after Update; a result ends the mission with `GetFailReason`/`GetFailComment` or `GetSuccessComment`, and `GetRating` | rate **likely** |
| `OnTimer(name, seconds)` | a named timer is due | |
| `OnCountDownEnded` | the countdown reaches 0 | |
| `OnTrigger(name, actor)` | each matching actor overlapping an active trigger on each running mission tick | |
| `OnCheckMoveCollision` | a vehicle reaches a virtual area closed to traffic | halt or ignore and continue |
| `OnStartBurning`, `OnStopBurning`, `OnObjectFullburned`, `OnCollision`, `OnPhysicsEvent`, `OnHit`, `OnActionTag`, `OnPersonInjured`, `OnPersonKilled` | from the tick's events | |
| `OnExplode(object)` | before a blast from an object, also in freeplay. Any explicit false answer suppresses the engine blast while keeping scripted effects. | |
| `OnPreAction(name, data)` | Before an action starts or resumes. `ACTION_SKIP` drops it and `ACTION_CLEAR` empties its list. | |
| `OnPostAction` | On ordinary completion, `ACTION_SKIP` retains the entry for another pre callback. Replacement ignores the return value. | |
| `OnAbortAction` | On failure and for each previously running action when its list is cleared or replaced. | |
| `OnPathFinished(path, object)` | a followed path ends; `PATH_DELETE` removes the object | |
| `OnSquadArrived(person)`, `OnSquadVehicleArrived(vehicle)` | a unit bought through the server, with its crew (`cmd::AnnounceSquadArrival`) | **likely**: once per crew member too |
| `OnVehicleBrowserOpened`, `OnVehicleBrowserClicked` | service opens or changes, then a different unit is picked | the server resolves the type from the catalogue |
| `OnJumpToEntryPoint` | the player uses the entry camera control | |
| `OnUnitSelected` | before a player selects a new object | an explicit false vetoes the selection |
| `OnMissionLeft(object)` | a unit leaves the map (before it is removed) | |
| `OnCheckCommand(cmd, caller, target)` | a command is checked or run; `false` refuses it | **likely**: asked on hover too |
| `OnPreCommand` / `OnPostCommand` | around a command a player runs | |

On a running campaign tick, trigger checks precede actions. Countdown expiry
and named timers precede `Update` and `GetMissionState`. Timers due together
run in bytewise name order. A callback sees the timer as started and can
cancel later callbacks or replace itself. Intervals retain excess elapsed
time on the game clock. Sub-millisecond periods fire at most once per tick.
The total catch-up budget is 4096 calls per tick.
`ModifyTimeOut` adds to the duration, keeps elapsed time and returns the
new duration or −1 for a missing name.

The third timer argument selects accumulated game deltas in whole milliseconds
(false) or the difference of whole-second physics samples (true). Physics
timers catch up on resume and rebase after an interval fires. `Game::GetTick`
and `Game::GetPhysicsStep` currently report the same count since OpenEmery runs
one physics step per tick.
A cutscene holds existing timers independently of explicit pauses. New or
restarted timers run inside the scene. The countdown and `OETimer` are separate.
See the [911 campaign checks](legacy/compatibility-checks.md#campaign-results-for-911).

`PlayComment` sets the script playback flag for 70 ticks, an approximation
independent of client playback and clip length.

With a mission handler in freeplay or an active campaign, object explosions wait for a
safe point in the tick after commands, fire simulation or freeplay updates. This lets
`OnExplode` change the world outside fire and movement loops. The simulation checks
the source again before applying damage, ignition or a tank fireball. The same check
covers metal and gas cloud blasts. A callback cannot explode its own source recursively.
Missing, void or failed callbacks allow the default blast. A point explosion without
a source object has no callback.

`data.Parameters[0]` and `[3]` of an action hold the target's id, `[1]` the linked object's,
`[2]` the equipment (**likely**). A move is reported as `EActionMove` and again as
`EActionFindPath`, which mission scripts test (**likely**).

**Objective comments.** `AddObjective` and `AddObjectivePlayComment` register the
same task without playing a clip. The two optional arguments are supervisor
keys. `SetObjectiveAccomplished(key, false)` plays the first key and
`SetObjectiveAccomplished(key, true)` plays the second, even for a repeated
assignment. The pending key also supplies the hint while the task is open.
Mission 01 uses both keys for the fire and transport tasks. Objective keys
ignore case. Adding an existing key preserves the original comments and state.
Remove the task first to register it afresh.

**Win and lose rules.** `IsDefaultLogicPositive` checks that all positive map
conditions hold, and `IsDefaultLogicNegative` checks for any matching negative
condition. Empty sets give true and false respectively. Checking these gates
does not by itself end the mission. Scripts can combine them with objectives.

**Counters.** `Mission::GetCounter` reads signed 32-bit values. OpenEmery matches
names without case. `SetCounter`, `IncCounter` and `DecCounter` can set negative
values. Adjustments to live counts last until the next tick. Running totals
such as `Civil deaths` and `Person injuries` and custom counters keep their
adjustments. A name such as `Dead witnesses` is a custom counter.

OpenEmery indexes vehicles, buildings, objects and hydrants by slot. A change
to the object table or loaded prototypes refreshes these lists on demand.
Prototype stamps let unchanged objects reuse their default flags. Each query
still reads live flags and state, including edits made earlier in the same tick.
An existence check may finish on the first match unless the script adjusted
that counter. An offset requires the full signed sum, including wraparound.
[Measurements](performance.md#incident-and-mission-queries) include misses.

`Persons` counts all person actors, including animals and hidden actors. `Civils`
counts civilians and `Drowning` counts a separate role. For casualties, a drowning
person counts as a civilian. `Injured Persons` includes the dead and patients
being carried or transported, but excludes casualties hidden for a later scene.
The `Dead Persons` and `Contaminated Persons` counts include hidden people.
`Squad Vehicles` uses each vehicle's current role and excludes burnt vehicles.

The checks for injured people, drowning people, wounded squad members,
askable people and free rescue dogs read the corresponding counters. The
non-injured check compares `Persons` with `Injured Persons`. A positive check
can enable a command even when the particular target requires another check.
For example, a carried patient still counts, but cannot be lifted twice.

Animals and rescue dogs count in the animal casualty group, excluded from
person and squad casualty totals. Population counts still follow role. The HUD
uses the snapshot flag `kAnimalCasualty` to omit both from casualty totals.
`PickableAnimal` is recounted once per simulation tick and shared with
`Game::ExistsPickableAnimal()`. It requires animal role, death and the pullable
object flag (32), independent of visibility, carrying or pulling. A squad rescue
dog therefore cannot qualify.

**Burning Objects** counts ordinary objects only. **Burning Houses** includes houses
and open houses. Burning people and vehicles contribute to neither count.

The [911 trigger checks](legacy/compatibility-checks.md#trigger-filters-and-overlap)
cover filter combinations and boundary contact. The [civilian query](legacy/compatibility-checks.md#civilian-and-squad-queries)
uses the final boolean to require injured civilians. Vehicles of type 0 or
25–29 count as civilian. Other vehicles count as squad and also pass the
civilian query when carrying a transport. Occupant queries scan the first
matching trigger even when its callbacks are disabled. The XY test accepts
a corner inside or crossing edges. Mere contact and full enclosure of the
trigger by the actor miss. Actor boxes are estimated from mover dimensions
and heading or the horizontal radius.

**Map triggers** send repeated callbacks while occupied, including for a stationary
person in smoke. Filters select objects (1), vehicles (2), people (4), squad vehicles
(16) and squad personnel (32). Bit 8 adds a case-insensitive target name test or,
alone, matches the trigger's own name. An explicit zero selects nobody. Missing
filters default to people and vehicles. Actor queries approximate vertical overlap
using the actor radius and trigger bounds. `IsInTrigger` checks the XY polygon
even when callbacks are disabled. Scripts ask
`IsInTrigger`, `CollectObstaclesOnTrigger`, `IsSquadInTrigger`, `IsCivilianInTrigger`,
`Activate`/`DeactivateTrigger`; the virtual-object forms ask the same of a virtual
object's area. `PushActionUse` walks a person to an object and waits for
the duration supplied by `OnPreAction` before reporting completion.
If the approach took the worker into a building, the target must lie in its
footprint. This lets the engineer operate Mission 12's indoor oil switch.
An engineer with a tool case plays `useobjmidloop` during that wait.
`RESTRICT_USABLE` requires `OF_USABLE` on the individual target even when
another object has enabled the command. In Montana 2.5 the sparks and electrical
box share a position. Only the box accepts the order. The mission sets a
15-second duration and its post-action callback queues `Use` with child ID 99
to clear the fault, remove the sparks and update the objective.

The Montana server tests use the mission's debug menu on the installed map.
The hostage case checks that the guard enters the witness's house and both
appear hidden under its roof. The burglary case checks the marked building,
the hidden load marker and the staged suspects associated with that building
for seed 42. Neither case plays through the subsequent arrests.
See [mission parameters](mission-parameters.md) for the writable slots.

During a cut scene the script host calls `UpdateCutScene` after the regular update.
Mission scripts can set server speed and query actor counts, crew by profession and
free vehicles by type. Vehicle availability checks seats, transport slots, visibility and damage.

**Waiting points.** Missions 8 and 20 activate or deactivate landing stages by name.
All matching boat or trailer stages change together, ASCII case ignored. Disabled
stages cannot be found, occupied or reported free. Civilian wait durations are open.
For a walk out of an open house with no footprint, the clicked actor decides whether
the destination is inside. With a footprint its geometry decides.

Mission 3 checks `HasArrived` after sending people along named paths. We test the
ground distance to the first matching path's endpoint, even during another route.
Direction and path mode select the endpoint. Loop and ping-pong paths use
the reverse lane's end in either direction. The base result strings contain five pairs of comments
(`SUPERV_RES01A/B` through `05A/B`). `GetDefaultCommentForEfficiency` uses
inclusive cutoffs of 90%, 70%, 50% and 30%, chooses a variant with the script
random generator and avoids repeating the previous key. On mission success, `GetSuccessComment`
receives a `MissionScoring` computed from the map's legacy scoring table (injuries, deaths,
burnt houses/vehicles/objects, minutes, budget) and `GetRating()` when defined.
The replicated success rating is this weighted efficiency, including the script
multiplier (default 1), even on maps that provide no success comment.
`StartCutScene` pauses running mission timers while timers started during the cutscene
continue to run. False temporarily sets camera limits to 100 and 100000.
True keeps the limits. Exit restores saved limits, game speed and timer holds.
For a cutscene started on the mission activation tick, OpenEmery also holds
the fire simulation until the scene ends. Fires remain visible and scripts can
still ignite or extinguish them. This keeps the player from losing civilians to
a spreading fire during a long introduction. Later cutscenes leave fires running.

**Guidance effects.** `CreateAreaLightsAroundTrigger` samples the trigger perimeter
at the requested spacing (up to 128 named markers). Scripts can show or hide them
as a group. The viewer uses pulsing ground rings for them and for `SetHighlighted`.
`StartParticleEffect` starts a [particle object](#particle-objects). Its emitted light is
still missing. `Game::SetDefaultMessageGroup` changes the map default.
`Person::SetMessageGroup` selects a group or explicitly disables replies with an
empty name. `Person::SetDefaultMessageGroup` restores inheritance and clears the
personal name read by `GetMessageGroup`. Voice selection remains open.

**Police callbacks.** `OnHalt` and `OnRedirectVehicle` let missions reject an
officer's signal for a particular receiver. `OnHeliHasReachedFollowTarget`
runs once at the first approach during a follow order. See [police missions](mission-police.md)
for the timing, arrest callbacks and client scenarios.

**Remaining callbacks** include other collision types, the done/clear-list results
of `OnCheckMoveCollision` and `SerializeTo`/`From`.

## Script-made units, building ranges, roofs

See [open houses](legacy/open-houses.md) for entry, visibility and regression coverage.

- A person or vehicle from `Game::CreatePerson` / `CreateVehicle` is not shown until the script
  places it (`SetPosition`, or it leaves a vehicle or house): mods keep "virtual" people such as
  dispatchers this way (**likely** what the original does). Scripts still find and select it.
  `GetPosition` reports `(-65500, 65500, -65500)` while unplaced. The simulation
  excludes unplaced actors from spatial queries and movement avoidance.
- `UpdatePlacement` leaves a newly created person unplaced until the script supplies
  a position. On the first `SetPosition`, custom placement (the default for a new
  person) also accepts a point 200 or more units above walkable dry ground and
  brings the person down to the local ground or bridge deck. This extra reach
  excludes people in buildings or vehicles. `SetPlacementNone` preserves the
  supplied height. **Likely** behaviour inferred from AUBMP's electrical cabinet
  call 512. Its script calls `UpdatePlacement` before injuring the technician,
  then adds 500 to the Z returned by `FindFreePosition`, with no further update.
  The technician and 179 other AUBMP person prototypes use placement mode 6.
  Person placement and `FindFreePosition` use an open-house floor when that
  floor is nearer to the requested height than the terrain (see
  [open-house floors](legacy/open-house-floors.md)). AUBMP's drunk-person call
  copies a civilian onto such a floor; snapping that copy to the terrain put
  the person under the building.
- Script closest-object searches measure to a building's footprint (0 inside it), not to its
  origin (**likely**: Montana searches 20 units for an open house around a point deep inside one).
- An open house is drawn without its ceiling while an active squad member is inside or after
  `ShowCeiling(false)`.
  Clicks pass through a ceiling that is not drawn.
- MoveTo of a person inside an open house: a point within the house's footprint keeps them inside,
  any other leads them out through the door.

### Overseas evacuation

Mission 17 takes a snapshot of vehicles at startup and credits injured,
decontaminated people in their transport places. The map already has an
evacuation aircraft (type 400). The installed PutInCar command accepts it,
but the installation supplies no usable patient capacity. On missions with
a deployment allowance the server gives this type 32 transport places when
no capacity is specified. The number is an OpenEmery fallback. The original
capacity is unknown.

The installed Mission 17 test dispatches fire and decontamination vehicles,
enters the lab for the documents, treats the contaminated group one trip at a
time and carries casualties into the aircraft. It checks all three objectives
and the script's final result. It places responders at work sites and moves
clean patients away from incoming casualties. It skips debris removal, long
journeys and the command menu checks for those actions.

## Rules by name

The numbers in `SimSetup`'s rule structs have dotted names (`sim/rules.hpp`, table in
`src/sim/src/rules.cpp`, list in [modding/rules.md](modding/rules.md)). The server writes the
mods' `OpenEmery/rules.toml` into the setup before it makes the simulation; `cmd::SetRule`
(system only) changes one later. `Simulation::apply_rules` refreshes the copies that parts keep
(wound rules, vehicle body rules, weather rates). The value before the first change is kept, so
that a reset returns to the default plus the mods' files. Nothing of it is replicated. A new
field of a rule struct gets an entry in `rules.cpp` and a row in `modding/rules.md`.
