# Boat launch, recovery and movement in Fuchsburg

This is a static audit of OpenEmery at `252f7fd2` and the installed FUBMP
(Fuchsburg Modifikation, `e4mod.info` comment “Version 2.1”). The scripts
show which calls the mod makes. The source shows how OpenEmery handles
those calls. Neither establishes the original game's exact placement or
steering rules. The measurements below come from the supplied maps and
prototypes, without running a play session.

**Two different launch paths matter.** The [base trailer](boat-launch.md)
carries a separate boat. Fuchsburg stores the attached trailer and boat
as named children of the truck, then creates a new vehicle at the ramp.
A test of the base unload action misses both the truck alignment and
the free-position search used by Fuchsburg.

## Which truck, trailer and boat

The vehicle filenames below are under `Prototypes/Vehicles/__ Feuerwehr`
and `Prototypes/Vehicles/__RD_LANDKREIS`. Both trucks have TaskType 13.
Both launched hulls have TaskType 12, TerrainClass 5 and the commands
`MoveTo`, `ShipAnchor`, `ShipUpWater` and `PickUp`.

| Property | Fire service | DLRG |
|---|---|---|
| Truck and prototype name | GWL_01_1, 01_74_01 | BGF_DLRG_1, 16_93_01 |
| Detached trailer and TaskType | ANH_1_79_1, 7 | ANH_16_94_01, 21 |
| Name shared by trailer and spawned boat | 01_79_01 | 16_94_01 |
| Launched prototype | MZB_01_1 | MZB_DLRG |
| Matching `_trailer` child, local XYZ | −385.52, −2.97, 0 | −306.62, −0.79, 0 |
| Matching `_boot` child, local XYZ | −401.18, −4.73, 22.28 | −308.83, −1.14, 25.29 |
| Script speed, passenger seats, transport seats | 7, 5, 2 | 9, 4, 1 |
| Script search radius at launch | 800 | 2000 |

Both trucks define **both** child pairs. The DLRG unit file
`Units/Vehicles/Ambulance/22_DLRG_MZB/unit.xml` references `MZB_16_1.e4p`,
absent from that mod vehicle folder. The actual launch explicitly names
the present `MZB_DLRG.e4p`. A catalogue lookup alone can give a misleading
diagnosis.

## Follow the mod commands

Script locations below are relative to `Scripts/Game/Command`.

1. **Initialization.** `FOXBFEINIT.script` lines 1–50 and 72–107 use the
   prototype name and game strings to assign commands and hide children.
   `Strings/Command_childs.xml` lines 311–344 give the GWL `GetTrailer`,
   the fire trailer `IsTrailer` and the DLRG truck `MITBOOT`. They hide all
   four optional children on each truck. This step matters even with
   `Instantiate = 0`. In `src/script/src/api/object_animation.cpp`,
   `child_enabled` treats every vehicle child as enabled unless overridden.
   If initialization is skipped, both branches can appear loaded and
   `DummyShip` checks the fire boat first.
2. **Hitch or dispatch.** `FOXBoat.script` lines 2–80 require
   `ALARM_DUMMY` on the caller and `IsTrailer` on the target. The script
   rotates the truck to calculate a child offset, drives, realigns it,
   hides and schedules deletion of the trailer, copies its loaded state,
   and changes the truck's commands. The alternative DLRG path in
   `FOXBFE.script` lines 840–845 sets the DLRG pair and launch commands
   from `MITBOOT` on dispatch. `FOXMIT.script` lines 96–105 let the player
   change this choice before the alarm. This sequence needs neither a
   physical articulated hitch nor a hidden FMB purchased by the server.
3. **Approach.** `TrailerDropShip.script` lines 24–65 require
   `DropTrailer` and a free trailer stage. A self or water click finds
   the stage at factor −0.7. The truck queues a move by waiting-point
   ID with `TARGET_UNLOAD_TFMB`. Only a loaded child schedules
   `DummyShip`. The call to the older `DUMMYShipTrailer` is commented out.
4. **Launch.** `FOXBoat.script` lines 231–313 check the trailer child's
   world position with `Game::IsWater`. If dry, phase 0 orders a turn
   towards that point. Phase 1 recomputes the point, stops if still dry,
   otherwise disables control and waits one second. Phase 2 creates the
   boat at the **boat** child, copies the player and rotation, sets speed
   and seats, calls `FindFreePosition`, calls `SetPosition` regardless
   of search success, assigns `FOXDMove`, hides the loaded child and the
   hull's crew figures. Phase 23 enables control of both vehicles.
5. **Board and move.** `entercar.script` lines 72–93 and 329–341 try
   both stage types at −0.2. Outside them the FMB check requires
   `Dive`. At a stage the person moves, turns, boards, then refreshes
   `P1` through `P4` or `P5` via `CheckShipPersonal`. The figures track
   passengers, independently of transported casualties. An empty boat
   refusing a move can be correct for this mod. `move.script` lines
   153–169 and 546–581 reject a vehicle with zero passengers in
   `MoveTo.CheckTarget`. The marker `FOXDMove` does not supply a crew.
6. **Rescue and berth.** The FMB branch of `pickup.script` lines 41–44,
   79–100 and 137–144 needs a passenger and free transport space. It
   accepts a person with flotsam flag, drowning state or `FOXCMWATER`,
   checks water again, then orders move with `TARGET_FOLLOW`, turn and
   pickup. `ShipAnchor.script` finds a stage on a shore click at +0.7,
   then queues move, empty boat, drop and crew refresh.
7. **Recover and detach.** `ShipUpWater.script` lines 44–100 accept
   either click direction and run `DummyShip` phase 3 on the boat.
   Both success returns precede the stage checks in that file. In
   `FOXBoat.script` lines 314–352 the boat name selects the truck's
   empty trailer child, which must be in water. The boat approaches,
   empties, drops cargo and turns. The truck waits 1.2 seconds, orders
   deletion of the boat and enables the matching loaded child.
   `DropTrailer` recreates the detached vehicle. `TrailerToStation`
   handles the fire station gate and parking. `FOXBFEUtilsA.script`
   lines 632–647 check DLRG child state and outstanding vehicles by
   name before allowing return.

## Heights measured in the maps

Both `Maps/freeplay.e4m` and `Maps/multiplayer.e4m` contain eight liquid
polygons and the same six stages. River polygon 4076669 has 56 vertices
at Z −1010.327 within 0.001. The three unsnapped +0.7 radius points
of the trailer stages are inside it. The table compares three independent
heights in world units. The last two columns sample the terrain at that
nominal point. Actual hull placement still needs a play trace.

| Stage | ID | Centre XY | Radius | Centre Z | Terrain Z at +0.7 | Surface above terrain |
|---|---:|---|---:|---:|---:|---:|
| LandingPoint1 | 6677888 | 912.4, 15126.1 | 355.9 | −1003.5 | −1028.0 | 17.7 |
| LandingPoint2 | 6683876 | −578.2, −1209.2 | 400.4 | −1009.7 | −1102.3 | 92.0 |
| LandingPoint3 | 6683878 | −12581.8, −9707.4 | 402.5 | −984.0 | −1113.9 | 103.6 |
| Landing1 | 6875983 | −1611.7, 3061.3 | 335.4 | −1010.3 | −1100.7 | 90.4 |
| Landing2 | 6875984 | −3076.3, 4153.3 | 319.6 | −1047.1 | −1186.1 | 175.8 |
| Landing3 | 6875985 | −5871.7, −7104.6 | 354.3 | −1140.2 | −1071.5 | 61.1 |

For reproduction, use `tools/e4m_survey.py`'s `parse_file(path)[0]`.
For each `waiting_points` record with `data[57]` equal to 6 (trailer)
or 7 (berth), read seven little-endian floats at byte 28 of `data`.
Use direction XYZ, centre XYZ and radius in that order. Add 0.7 times
the radius along normalized XY to the centre. Sample `heights` bilinearly
at column `256 + x/64`, row `256 - y/64` with stride 513, then subtract
32512 and divide by 16. Compare with the enclosing `liquids` polygon's
point heights. Use `python3 -I tools/e4p_tree.py "<prototype>"` for the
child offsets and types. See [the map format](formats/e4m.md).

The river surface stays level while both the bed and stage height vary.
A global change to water height cannot reconcile those differences.
Measure hull origin and draft separately from the rendered water surface.

## Where OpenEmery could diverge at the audited revision

The following observations describe the baseline at `252f7fd2`. For current
behaviour see [boat launch](boat-launch.md) and [navigation](boat-navigation.md).

- **Approach and orientation.** In `src/script/src/api/water_air.cpp`,
  `find_stage` searches within radius + 300. For a primary match it can
  return the stage ID even when no passable landing point exists. The
  integer move overload in `units.cpp` will then reject the move. When
  successful it emits an ordinary point move, losing the stage ID and
  direction. `simulation_actions.cpp` permits normal truck parking.
  The script's one corrective turn is towards the previous rear child
  position. If the truck arrived broadside, a half turn still leaves it
  broadside. Record the final heading and the two water checks before
  diagnosing a failed launch. There is no evidence for a fixed extra
  offset or scripted forced success.
- **Vertical placement.** `range_queries.cpp::FindFreePosition` sends
  vehicle movers to `Simulation::nearest_free_place`. On these maps
  `src/sim/src/parking.cpp::free_places` returns the terrain or deck
  via `ground_height_near`. It never samples the liquid. A failed
  search leaves the input position unchanged. The script still places
  the hull. Normal water routes retain the starting Z. The
  base `PushActionUnload` uses a landing point derived from the stage
  and `orders.cpp::detach_load` avoids grounding the boat. Neither path
  establishes a draft relative to the liquid.
- **Stage availability.** `src/sim/src/water_air.cpp::landing_stage_free`
  counts any vehicle centre inside the radius, without filtering hidden
  vehicles, height or owner. There is no reservation there. The anchor
  query prefers a berth and falls back to a trailer stage. Base release
  rechecks the stage and a radius + 150 truck distance in `orders.cpp`.
  Fuchsburg's creation path bypasses this check. The base server's
  catalogue search in `server.cpp` also applies to any purchased type 13
  when a hidden type 12 exists. Verify actual catalogue contents before
  attributing an extra hull to that branch.
- **Navigation.** `units.cpp::CheckMoveConditions` returns a position
  for a boat without checking navigability. `vehicle_route.cpp::plan_vehicle`
  checks a straight centre line, then a class-specific grid path with a
  600-unit goal search, then mapped waterways with accessible endpoints.
  The fallback accepts otherwise blocked samples with a deck height.
  It does not measure overhead clearance. `vehicle_drive.cpp::drive`
  accelerates along the polyline, adopts each segment's heading directly
  and stops at the endpoint. Assigned tracks use their own positions and
  skip the vessel wait. `vehicle_collision.cpp::vessel_must_wait` checks
  other collidable hulls at the proposed pose. After five seconds it lets
  the hull pass through the blocker. This does not resolve a head-on
  meeting by steering or finding another route.
- **Moving casualty and boarding.** `TARGET_FOLLOW` goes through the
  default approach calculation in `units.cpp`. The boat move receives
  coordinates without a continuing link to the moving person. Pickup in
  `orders.cpp` checks 600 units in XY at execution and uses a transport
  seat. Boarding follows the ordinary door or centre approach and
  half-length + 200 reach check in `simulation_actions.cpp` and
  `simulation_update.cpp`. A script accepting a stage does not guarantee
  the person can complete that walk.
- **Unloading and failed recovery.** `EmptyBoat` in `water_air.cpp`
  finds the nearest Squad cell within 800, then scatters occupants
  around it. It has no chosen bank, stage ID or distinct-slot guarantee.
  With no shore it fails before clearing either list. A failed action
  alone does not clear subsequent actions in `remove_finished_action`.
  The Fuchsburg recovery sequence does not recheck distance or occupants
  before restoring the child and deleting the boat. This is a risk to
  reproduce. No loss has been observed here. Base `attach_load` explicitly refuses
  a boat with passengers, transports, stretcher patient or cargo.

## Checks still needed

`tests/script/test_emergency_dispatch.cpp` covers base dispatch, release
and reload, plus fireboat cannon use. `tests/sim/test_navigation.cpp`
checks island routing at constant Z. `tests/sim/test_water_air.cpp`
checks unloading, rescue, interrupted release and a moored blocker.
The blocker case checks early waiting and eventual progress, leaving
hull overlap between those observations unconstrained. The FUBMP tests in
`tests/script/test_freeplay_start_game_data.cpp` and `tests/server/test_server.cpp`
exercise explosion veto and station ownership. None proves the above
mod command chain.

1. With `OE_GAME_DIR` and `OE_FUBMP_DIR`, start from the real station
   commands through a client. Record the initial attached children and
   commands, including how the detached fire trailer becomes available.
   Check the DLRG dispatch both with and without `MITBOOT`. A manually
   spawned boat cannot establish these prerequisites.
2. For each truck and ramp, approach from different headings. Capture
   stage ID, requested and actual pose, both transformed child positions,
   water checks, free-search result, hull Z, ownership and selectable
   state. Repeat with an occupied stage and an interrupted approach.
3. Board via each stage type, test a diver outside a stage, and compare
   uncrewed and crewed moves. Rescue a drifting casualty, fill transport
   capacity, unload on the intended bank and recover from either click
   direction. Check both players' views of the occupants and children.
4. Repeat with blocked water, a moving truck and an unreachable shore.
   Track every person and boat ID through deletion and return. Validate
   hull clearance through bends, bridges and head-on encounters at every
   step. Compare the same orders in the original game before choosing
   arrival tolerances, turning rates, draft or failure semantics.
