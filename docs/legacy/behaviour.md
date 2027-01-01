# How the original plays: facts from play observation

Facts about the original game's behaviour that cannot be read from the data files,
gathered by play observation (2026-12-15). Treat them as **confirmed**
behaviour to reproduce unless a point says we do better. Movement facts from
2026-12-14 are in [engine.md](engine.md#movement-and-navigation).

The general rule: OpenEmery plays 1:1 like the original. Where exact reproduction is
not possible because the original's internals are unknown (fire maths, pathfinding),
we build something better that keeps what scripts and players observe, and each such
feature can be switched between `legacy` and `enhanced` (D-026).

Units go under bridges: an order clicked beneath one takes people and vehicles under it, not
onto it (maintainer report, 2026-12-30; rules in [sim.md](../sim.md#under-bridges)).

See also [compatibility checks](compatibility-checks.md) for a
comparison with OpenEmery and checks still needed on 911.

## Much of the game is in the scripts

Most gameplay is not engine code: it lives in the `.script` files (base game and mods)
and their XML and prototypes. The engine's job is to run those scripts faithfully. The
following were identified as script-driven:

- **Moving units.** Right-clicking the map with a unit selected runs the active command
  script, which is the move command by default. Movement is a script, not engine logic.
- **Calling in vehicles** (where they appear, how long, what they cost, sending them
  back): scripts and XML.
- **Hoses** (hydrant or vehicle connection, length): scripts; KH has the most complete
  version.
- **Seats and who may drive**: vehicle and unit prototypes, scripts, XML.
- **Injuries and treatment**: health, downing, resuscitation, treatment, transport, the
  dead: scripts (BFERF's healing scripts for paramedics).
- **Criminals and police**: shooting, fleeing, arresting: scripts.
- **Freeplay and missions**: events, escalation, money, score, ending: scripts.
- **Gates, barriers and doors**: scripts and maps.

So these need the engine functions those scripts call, behaving as the original does,
rather than engine-side logic of our own.
What each script does, and how the engine must call the command scripts for the input
rules below (default actions, the active command, right-click on the map), is in
[scripts.md](scripts.md).

## Selection and orders (engine)

- **Vehicle roles and squad lists.** Script department checks use the current
  role, including after `SetVehicleRole`. The flatbed (`VT_FIREFIGHTERS_ASF`)
  counts as technical rescue. `IsCivilCar` includes the gangster getaway,
  ordinary traffic, the TV helicopter and invalid vehicle handles.
  `ContainsSquad` includes the police getaway but `ContainsPoliceSquad`
  excludes it. For squad personnel the latter tests for an assigned `Arrest`,
  `Aim`, `ScoutHouse`, `Negotiate` or `Shoot` command.
  `ContainsNonSquad` looks specifically for people with the civilian role.

- **Multiplayer selection and commands are separate.** In isolated checks of
  the original game's click handling, each of the four players could select
  the same type 7 vehicle independently. Disabling selection blocked the click.
  The vehicle's multiplayer owner starts at 0. With commands enabled, only
  player 0 reached the command's target check. Assigning player 1 moved that
  access to player 1. Disabling commands denied the owner as well.
- **AUBMP** places one `toggle` vehicle of type 7 with `FoxToogle` and
  `FOXCM_Schicht`. Its startup script selects it without assigning a player.
  The power button targets the caller itself, queues call generation when
  inactive and removes itself. See [OpenEmery's control rules](../multiplayer.md#placed-controls).
- **AUBMP Left Shift + Debug** (`VCmdDebug`). In OpenEmery freeplay, dispatching
  `FuSTW_1` or `1_RTW_A` and pressing Debug with the crew aboard removed the old vehicle
  and its two crew. The script queues deletion and runs `VCmdInit` on a temporary vehicle.
  The final replacement appears at the original station. The callsign message precedes
  completion. The next dispatch supplies the crew.
- **Original single-click picking** (checked in isolation with controlled projections and
  trace results). When no command consumes the click, the game projects all eight corners
  of each candidate person's current visual bounds. It tests the enclosing screen rectangle,
  edges included. Exactly one person under the pointer wins without tracing, even when a
  vehicle overlaps. The selectability check comes later, so a person with selection
  disabled can still occupy that rectangle. Vehicles alone never take this shortcut.
- **Zero or multiple people** under the pointer trigger an entity trace. The first hit
  supplies the initial target. With multiple hits, the game considers up to 16 entries.
  A secondary pass can replace the target with the farthest qualifying actor origin from
  the trace start. It checks selectability and a counter above three. This counter is
  **likely** an occlusion indicator. The visibility pass updates it and the same threshold
  switches the material to its `_Occ` variant.
- **Original left click** clears the previous selection and selects the clicked unit,
  even if it was already selected. Empty ground or a hit with selection disabled clears
  the selection even with a modifier held. **Ctrl** toggles one unit and takes precedence
  over Shift. Both left and right modifier keys work.
- **Original Shift + click** clears first and selects the clicked unit. When group
  selection is enabled, it also gathers visible peers. Vehicles match by `VehicleType`.
  People must match the held equipment and prototype filename. The filename comparison
  also accepts a match after dropping the last five characters from both paths.
- **Original drag** starts when the projected endpoints differ by more than two units
  on either screen axis. Ctrl preserves the previous selection, otherwise it clears first.
  The rectangle tests projected object origins and can also catch projected physics box
  edges crossing the rectangle. Recollection from play is that standing people take priority
  over downed people in mixed groups. That filtering remains **unverified**.
- **OpenEmery** follows those click and modifier rules, with Cmd as another Ctrl on macOS.
  Shift uses the camera picture for visibility. The client filters out ineligible units before
  testing person rectangles. For ambiguous hits it compares the depth of person boxes
  and vehicle triangles. A vehicle without model geometry falls back to its box.
  Drag tests the projected origin and the edges of the combined collision bounds, falling
  back to visible bounds for units without collision shapes. A mixed drag keeps standing
  people and skips downed people. Ctrl adds the new group without toggling its members.
  The client sends `SetSelected` for the server to check. See
  `src/net/include/oe/net/click_selection.hpp` and `tests/net/test_click_selection.cpp`.
- **Downed people** (own units or civilians) can be selected with a left click, to see their
  health in the interface.
- **Only the players' units are selectable** (play observation, 2026-12-17): not parked or passing
  cars, placed objects (a standpipe), civilians, gangsters or animals. OpenEmery's rule
  (`Simulation::is_player_unit`, `selectable_by`): commandable, owned by a player, a squad person
  (`PersonRole::Squad`) or a squad vehicle (VehicleType 1-24 without 19, the getaway car, and
  100-102, 200, 300, 400, 500) that the player controls or can inspect via
  `kPublicSelection`, plus downed persons. KH uses type 100 or 200 vehicles without wheels
  for its standpipe, hydrant, splitter (`verteiler`) and BMA alarm panels. These are unselectable
  (play observation); the base game's vehicles of those types all have wheels. KH's dispatch desks
  (`FOXAZ`, types 7, 17, 21, no wheels) stay selectable. Not selectable only means not
  selectable: a right-click order still targets the object (a hose to a standpipe). The server checks every
  `SetSelected` from a player. Snapshots identify player units with `kPlayerUnit` and
  downed people with `kInjured` or `kDead`. Scripts may still select anything not made
  unselectable. See also [selection textures](ui.md#markers-in-the-world).
- **Right click on a selected unit** offers each selected unit itself as the target.
  It can run a shared action or pick a command for the next click.
- **Double click on a unit** selects it and uses the first eligible double-clickable
  command (see [default actions](scripts.md#default-actions)).
- **Right click on the map** with units selected sets their new goal by running the active
  command (normally move).
- **Right click with a command active** (picked in the command bar) runs that command on the
  clicked target.

## Parking (Ctrl + right click)

An ordinary drive order beside a street also ends parallel to the street, not at an angle
(maintainer, 2026-12-30).

Recollection from play (2026-12-17; **likely**, not confirmed): ordering a vehicle to
park at a spot with a rotation, the parking script

1. drives the vehicle there as far as the way goes;
2. if the way does not reach the exact spot, or once it is close, glides (tweens) it into the
   exact place and rotation over a short time, with no visible jump;
3. then checks that the place is valid: not inside a building or another vehicle, on ground
   it may drive on. If not, it moves the vehicle to the nearest valid place and rotation.

This is a mod's script, not the engine: the base game and BFERF have no Ctrl order (no
script of theirs reads Ctrl for moving, **confirmed** by search). KH's `move.script`
(`MoveToOrient`, `command_frei`) does exactly the three steps with `PushActionMove`,
`PushActionMoveToPoint`, `SetRotation`, `Game::FindFreePosition` and `SetPosition`, and a
2-second fallback that ends a glide that has not arrived; its marker `pos_maker.e4p` has
`Collision = 0`. What OpenEmery does with those calls: [sim.md](../sim.md#gliding-and-parking).

## In-game interface (HUD)

Where each panel sits, what it shows and how a free-play session flows, from recordings of the
original: [ui.md](ui.md).

From play observation and a screenshot of the base game (2026-12-15). Layout and graphics
come from the UI XML and its textures; which script functions drive each part is listed
per panel (names from [script-api.md](script-api.md)).

**Bottom bar: four panels, left to right.** Each panel can be collapsed with a tab on its
top edge (**confirmed**).

1. **Vehicle menu** ("Navigator" in the script API). Tabs per service: fire, police,
   ambulance (EMS), and a fourth (technical service; **likely**). Opening a tab lists the
   vehicles that can be bought or called. Some mods disable it (KH's own call system),
   through `EnableNavigator…Button`, `BlinkNavigator…Button`, `HideNavigator`,
   `IsNavigatorWindowOpen`, `IsFireDepartmentWindowOpen`, `IsFireDepartmentVehicleSelected`,
   `BlinkFireDepartmentVehicle`. OpenEmery implements these functions so mods can enable,
   disable and highlight it.
2. **Game controls and map statistics.**
   - Game speed buttons: pause, normal, 2× and 4× (**confirmed**).
   - Statistics: money (`GetMoneyLeft`), time of day, the number of injured or downed people,
     and a fourth field (`countdown`): in free play the **score**, starting at 100 and growing by
     each finished task's points, flashing red when it changes (**confirmed**, recordings of
     2026-12-18, [ui.md](ui.md)); in missions the countdown. Dead people are counted too.
   - After a speed change the game-speed sign (`GameSpeedWindow`) shows for a few seconds
     (**confirmed**, [ui.md](ui.md)).
   - **Groups:** buttons 1–6 and a group button. Units can be put into groups; a group may be
     a single unit. Mods define groups by default, e.g. for dispatch-centre (Leitstelle)
     logic. Script side: `IsInGroup` and related functions.
3. **Commands.** The command buttons of the selected unit, or the commands that all selected
   units share, in a grid (5 per row), sorted by the commands' group number (**likely**, the
   recollection from play, 2026-12-17; ungrouped commands first is OpenEmery's reading). Picking one makes it the active command (right-click
   then runs it). Script side: `EnableCommand`, `IsCommandEnabled`, `SetCurrentCommand`,
   `IsCurrentCommand`, `SetCommandable`, `BlinkPopupMenuCommand`. How OpenEmery fills and
   runs the bar, and what is still a guess: [scripts.md](scripts.md#as-openemery-runs-them).
4. **Selected unit.** Portrait and health bar of the selected unit. For a paramedic treating
   someone, the casualty is shown next to it, with its own health bar and icons for the
   transport it needs (ambulance, helicopter). A status line shows the unit's name and the
   command under the mouse or in progress (e.g. "paramedic – enter vehicle").
   OpenEmery shows, beside a selected unit, the casualty it is treating or carrying
   (`ObjectState::patient`), otherwise a damaged vehicle under the pointer (not a person), with the ambulance and
   helicopter icons on or off by the transport it may take ("Transport icons" below).

**Top right: minimap**, collapsible. Below it, toggle buttons: three eye buttons for saved
camera positions (**confirmed**) and layers for fire, injured, people and vehicles. Dots by
service colour, fires as a heat map (see Minimap above).

**Top centre:** a collapsible panel for messages and mission objectives
(**confirmed**; `BlinkNavigatorObjectivesButton` makes its button blink).

**As built (2026-12-15).** The command bar, the command cursor, default right clicks,
buying from the vehicle list (price paid, refused without the money, the unit comes in at
the map's entry point) and the script navigator functions work in `oe-viewer --sim`. The
infobar's second box (`info`: EKG strip `puls1.dds` scrolling, flat line `puls0.dds` for
the dead, `repair.dds` for a vehicle, a life bar) shows the casualty or damaged vehicle
under the pointer; which unit the original shows there is **unknown**
([questions](scripts.md#open-questions)).

**The Equip button (confirmed** from screenshots of the base game and BFERF and
the navigator layout**).** Commands of group `CGROUP_GETEQUIPMENT` (GetFirehose, GetExtinguisher,
GetAxe, …; mods add their own) never show in the command bar themselves. When a unit has any,
the bar's first cell is an Equip button (label `GetEquipment`, "Equip"/"Ausrüsten"; pictures
`UI/Game/Icons/Commands/get_*.dds`, which mods replace with their own) and the commands follow
it. Pressing Equip keeps it pressed and fills the rest of the grid with the equipment commands
(the navigator's `buttonEqu0..9`, which start at the second cell); pressing it again shows the
commands again. Picking an item is an ordinary command: click it, then the vehicle to fetch
it from. OpenEmery also closes the equipment when another unit is selected; whether the original
closes it once an item is picked is **unknown**.

**How often the original asks for the bar (likely).** Every frame, with the keys held then. KH
needs both: its firefighters' equipment tabs (`FOXEG1`–`3`) hide their own button for exactly
one evaluation after they are pressed, which nobody sees at one frame, and its debug commands
show only while Ctrl is held. OpenEmery asks every 0.3 s, on a selection change and when Shift
or Ctrl changes, and skips a bar that lasts one evaluation; details and the open question of
the tab items' order in [scripts.md](scripts.md#as-openemery-runs-them).

**Command constructors read game texts (confirmed, 2026-12-17).** KH's alarm desks (unit groups
1–5 after the shift start) build each vehicle's button group from a game text in the command's
constructor, which runs while the scripts load; the texts must be there by then, or the desk
shows one button per station ([scripts.md](scripts.md#as-openemery-runs-them)).

**What the UI files say, compared** (OpenEmery's HUD, D-078, [formats/ui-xml.md](../formats/ui-xml.md)):
the bottom bar is two dialogs with one collapse tab each: `navigator.xml` holds panels 1–3
(service tabs, game controls, statistics, groups and the command grid in one picture) and
`infobar.xml` panel 4. Whether the original collapses parts of the navigator separately is
open. The time field is named `timeofday` and free play starts it at
`fp_params_endless.xml`'s `starttime` (7:30 base, 6:00 BFERF), so it **likely** shows the
time of day rather than elapsed time; OpenEmery shows the time of day until play observation
shows otherwise. There is no separate dead counter in the files (`survivors` only).

## Units and casualties (scripts)

- Own units can be injured and killed. People have a health counter; below 0 they are
  downed and their life drains.
- **Resuscitation is the base game's (play observation, 2026-12-17):** when a casualty's life reaches
  0 a brief countdown of about 20-30 s starts, in which a doctor's ordinary treatment (the normal
  Heal command) revives it; it then goes back to normal treatment. When the countdown runs out it
  is dead for good. The countdown shows on the life bar or as an icon (which exactly is
  **unknown**; OpenEmery blinks the life bar showing the time left). In BFERF paramedics cannot
  revive, only the emergency doctor (whether its scripts or the engine stop them is **unknown**;
  OpenEmery lets ordinary treatment revive, which in the base game means a doctor).
  The [simulation](../sim.md#casualties) models this as a 30-point reserve.
  Ground coma drains one point per second. Carrying remains a separate case.

Answered by play observation (2026-12-15) and how OpenEmery implements it
([sim.md](../sim.md), "Casualties"):

- **Time to death: about 8 minutes.** A downed person's life (1000) drains at 2 per
  second, 500 s from full, as the data's defaults say. Health (1000) is the counter that
  takes the person down at 0.
- **A fully treated casualty stays stable:** it no longer dies and waits to be carried off.
  The default medical gain is 10 per second. Injury drain continues during treatment.
- **Treated patients stop losing health** (maintainer): once a patient has been treated, it
  does not drain when left alone.
- **Medics keep treating at full health** (maintainer): doctors and paramedics stay with the
  patient until they get another order or it is picked up.
- **An ambulance treating a patient is not selectable** (maintainer, BFERF).
- **The dead are carried only to the hearse.** BFERF does this in its scripts (its lift
  command lets only the hearse crew, named `BSW`, or firefighters lift the dead), so the
  engine lets anyone lift the dead and leaves the rule to the scripts. The dead still
  count as injured (the scripts test `IsInjured` before `IsDead`).
- **Back to base with a patient** (play observation, 2026-12-17): an ambulance sent home
  (`GoHome`, `PushActionReturnToBase`) drives to the edge of the map and vanishes there; the
  patient it carries counts as rescued. There is no hospital on base maps. It drives to the
  point where bought units arrive on the map.
- **Transport icons** (infobar `transprtw` / `transprhc`, on and off pictures; play observation,
  2026-12-17): an icon that is on says the casualty may be transported by that vehicle. A
  casualty at about half its condition may go only by rescue helicopter (RHC on, RTW off); from
  90% of max life by ambulance too (both on). Whether the engine also refuses to load a
  casualty into the wrong vehicle is **unknown**.
- **A free-play casualty event ends when its patient has left the map** in an ambulance, not
  when it is treated or loaded (play observation, 2026-12-17).
- **Money in free play** (play observation, 2026-12-17): a rescued patient earns money and a death
  costs money. The amounts are to be found in the game data (**unknown** so far).
- <a id="contamination"></a>**Contamination** (maintainer, 2026-12-30):
  - The icon of a contaminated person shows in the info bar and above the person.
  - The time a decontamination vehicle still needs shows as a floating bar above the vehicle.
  - Contaminated people who are still on their feet cough.
  - Paramedics and doctors cannot treat a contaminated casualty before it is decontaminated, and
    they catch the contamination themselves.
  - Whether the cloud of an `industry_contam*` building starts when that building burns is
    **unknown** ([freeplay.md](freeplay.md#industry-clouds)).
- **Injury grades** (which casualty needs a doctor, which a paramedic team): the
  **unknown** (play observation does not settle it). OpenEmery treats doctors and paramedics alike and leaves it
  to the scripts (BFERF's triage colours read life: under 100, 400 and 900).

## Arrest

Answered by play observation (2026-12-15); the numbers are **likely** (not measured):

- While an arrested person is led away, the officer **holds** the suspect: the suspect
  copies the officer's position and rotation at a fixed offset (maybe with an animation).
  OpenEmery: between the officer's hands, 38 units straight ahead (measured on the
  `arrest` clip, [animations.md](animations.md); it was 40 ahead and 45 left before), same
  rotation, ground height from the terrain; the suspect cannot take orders while held.
- The arrest is a timed action (play observation, 2026-12-17): the officer walks up, faces the
  suspect, plays `arrest` (about one second) and then holds and leads it. OpenEmery takes hold
  for that second ([sim.md](../sim.md) "Arrests and fights").
- The base `Arrest` script moves the officer to the suspect (`TARGET_FOLLOW`) and then
  pushes `PushActionArrest` (with `fight` set for gangsters). In the original the arrest
  always succeeds; what `fight` does there is **unknown** (likely nothing visible). OpenEmery
  keeps the flag but lets only scripts make a suspect resist (`OEPolice`).
  `ReleaseArrested` pushes `PushActionRelease`.
  `PutInCar` walks to the van's rear door and `PushActionPutInCar`: the suspect goes into a
  transport place, the hold ends, and the person stays arrested.
- The hold also ends when the officer is injured, gets into a vehicle or is removed.
- `PushActionLinkPerson` (campaign missions) holds a person like an arrest but does not
  mark it arrested. `PushActionUnfastenPerson` releases a patient from a
  grounded technical helicopter's stretcher. To let go of a person use
  `PushActionRelease`.

## Equipment and hoses

Answered by play observation 2026-12-15. Each rule is one field of `sim::HoseRules` (in
brackets, [sim.md](../sim.md#equipment-and-hoses)):

- **Hose length:** unknown (not settled by play observation). Placeholder: 3000 units,
  straight line; the walk stops at the end (`hose_length`, `hose_stops_walk`).
- **An equipment tender with hoses on its connectors cannot drive** (`vehicle_drives_with_hoses`
  = false).
- **After the hose is taken off the hydrant, the firefighter still holds it**
  (`keep_hose_after_disconnect`).
- **A hand extinguisher never runs empty** (`extinguisher_seconds` = 0).
- **A vehicle's equipment is unlimited** in the base game; mods' scripts limit it
  themselves (`vehicle_stock` = 0).
- **Cool runs until another order** (`cool_seconds` = 0).
- **People can get into a vehicle while holding equipment** and keep it
  (`enter_vehicle_with_equipment` = true, a project decision, replacing the earlier
  answer that nobody can). **Unknown:** which equipment the original lets into a vehicle
  (a doctor's medibag, probably yes? a firefighter's hose, probably no?).

**Fetching equipment (scripts, research of 2026-12-15).**
- **Base game: always a click on a vehicle (confirmed).** The eight `Get*` commands
  (axe, chainsaw, extinguisher, hose, flash grenade, jump pad, road block, shears) take
  a vehicle or object with the matching `OF_HAS_*` flag as target. The person walks to its
  equipment door, turns and takes it. Any person may take from any vehicle, and nothing
  limits the stock. Recollection from play is that some equipment is being fetched without
  clicking a vehicle; the base scripts do not do that, so it is either engine behaviour
  or a mod (**open question**).
- **BFERF:** `GetEmcase` and `GetEKoffer` run at once and use the person's own vehicle,
  found by name (crew carry their vehicle's name; `VehicleList(Caller->GetName())`).
  Cones, strobes and folding signs come only from the person's own vehicle
  (`v.HasName(Caller->GetName())`). Shears and binding agent have a limited stock in
  script globals. Several items go into the right hand with `PlaceObjectInRightHand`.
- **KH (`FOXEquip.script`):** most `Get*` commands work either way. A click on a vehicle
  uses it. Pressing the button alone (without Left Shift) takes from the **nearest**
  qualifying vehicle within 2500 units (`GetObjectsInRange`), with hint `FHint_68` if
  none. Many items are one per vehicle (the vehicle's command is disabled until the item
  is put back, to the same vehicle through `SetUserData`), or counted per vehicle.
- **What this needs from OpenEmery:** nothing beyond the script API, which has it since
  2026-12-15: `VehicleList` (by name and by type range), `GameObject::GetObjectsInRange`
  (ground distance, nearest first, without the caller), `Person::PlaceObjectInRightHand` /
  `RemoveObjectInRightHand`, `Input::LShiftPressed`, `Actor::SetUserData` / `GetUserData`,
  `Actor::GetBoundingRadius`, `GetBoundingRadiusXY` and `GetBoundingRadiusDistXYToObject`
  (ground distance less both radii, not below 0). How the original measures radii and
  ranges is **likely**, not confirmed.

## Violence

- **Original (play observation, 2026-12-15):** shots are instant and always hit. OpenEmery keeps that
  as a legacy option (`CombatRules::instant_hits`); its default is ballistic: shots can be blocked
  by objects, shooters miss by an aim spread, accuracy, damage and rate are per-unit stats that
  mods can define ([sim.md](../sim.md#violence), D-081).
- **Fact (play observation, 2026-12-23):** a person inside an open house can never be shot from
  outside it.
- **Likely, not confirmed:** `SetShootRange` is in metres (mission 6 uses 10), `SetShootFrequency`
  in milliseconds (2000), `SetShootPower` is health taken per hit (terrorists 100, health 1000);
  `PushActionFistFight`'s bool means "to the end"; `PushActionThrowStone`'s float is the damage;
  `PushActionThrowMolotov`'s floats are heat and fire radius (default 250); `PushActionThrow` throws
  the held flash grenade; `PushActionShoot(mode, int)` takes an object ID; `SetAutoShoot` returns
  whether the car has a rifle; persons with auto target enabled and a weapon in hand shoot the other side
  (gangsters and the squad), gangsters count as armed without equipment; `GetAimTargetID` is -1 when
  the unit aims at nothing. Open question: what stones and flash grenades do to people.
- **Fact (play observation, 2026-12-15):** in the base game armed units do not pick targets by
  themselves; the player orders them. Some mods make units fire automatically
  (`EnableAutoTarget`, `SetAutoShoot`). OpenEmery keeps that opt-in (both default off) and adds
  its own improvement, `CombatRules::return_fire`: a unit that is shot at shoots back if it has a
  weapon and no order (off in the legacy preset).
- **Resistance (scripts and prototypes, 2026-12-17):** base missions 3 and 5 hurt people with
  `INJUREREASON_SHOT`; no base person prototype has Shot resistance; mods use 100 (KH federal
  police), 9999 and the scripts' 999999 ("invulnerable" while holding a hose). The
  [nonlethal checks](#patient-state) show direct subtraction per hit. OpenEmery
  treats squad police with 100 or more as wearing a vest (D-132) and avoids
  applying the same resistance a second time.
- **OpenEmery choices, not the original (D-132):** one `Shoot` order fires until the
  target is down (the legacy preset fires once per action; base mission 3 pushes a new
  `PushActionShoot` whenever the old one ended, which works with both), shots hit zones and make
  people bleed, vehicles and small objects are thin cover, range is line of sight. Open questions to check in
  the original game: does one Shoot order in the original fire once or keep firing; do units shoot
  through cars; is the blood puddle the engine's or only the scripts'?

## Gangsters (research, 2026-12-17)

What each `BEHAVIOUR_GANGSTER_*` value does, read from how base missions 3, 5, 6, 9, 10, 15, 16,
18 and 20, KH (`FOXCallManager.script` `CreateGangster`, `FOXDemo.script`) and the free play
mode files use it. BFERF sets no gangster behaviour. **Confirmed** below means "many scripts rely
on it"; the engine's code was not looked at. What OpenEmery does with it: docs/sim.md "Gangsters
and crowds".

The number means something only with the role: gangster 0 ATTACKALL, 1 ATTACKSQUAD,
2 GUARDHOSTAGE, 3 GUARDPASSAGE, 4 CIVILARMED, 5 CIVILUNARMED, 6 THROWSTONES, 7 FISTFIGHT,
8 ATTACKSQUAD_SMART, 9 THROWMOLOTOV (civilian 2 is HOSTAGE).

- **CIVILARMED does not attack by itself (confirmed).** Mission 15's terrorists sit in their
  house as CIVILARMED ("silently") and the script switches them to ATTACKSQUAD_SMART only when
  the squad shoots one; mission 6 switches between CIVILARMED (hiding, walking its path) and
  SMART (fighting) on a timer, and its snipers are CIVILARMED with scripted `PushActionShoot`.
  KH's bank robbers are CIVILARMED and only shoot what the script orders.
- **CIVILUNARMED is a plain person whose flight is scripted (confirmed).** Mission 10's factory
  owner and mission 18's guards are CIVILUNARMED; the scripts call `SetFleeing`,
  `SetEscapePath` and `PushActionUsePath` themselves and switch to an attacking behaviour at the
  path's end. KH's demonstrators (call 718, `FOXDemo`) are CIVILUNARMED and stand still. The
  editor manual's "flees and hides among civilians" is therefore what happens when a script makes
  one flee (**likely**).
- **ATTACKSQUAD attacks the squad (confirmed)**: mission 3's dealers barricaded in the house
  (turned to the entrance), mission 5's dealers, mission 20's armed marauders. **SMART** is the
  careful variant (mission 6, 15, 18): **likely** it keeps its distance and takes cover where
  ATTACKSQUAD charges. Gangsters with an attacking behaviour act by themselves (project
  decision, 2026-12-17: "shoot police on sight"); the note under "Violence" that armed units pick no
  targets is about `EnableAutoTarget`, which stays opt-in.
- **ATTACKALL** is used by KH's traffic check ("Verkehrskontrolle"); seven base scripts name it.
  By its name it attacks everybody, civilians too (**likely**).
- **GUARDHOSTAGE, GUARDPASSAGE** stay where they are and fight who comes (**likely**): mission
  3's dealers guard a hostage (`SetShootAtPsychologist(true)` with it) and turn ATTACKSQUAD when
  there is none; mission 10's owner guards inside the house after its flight.
- **FISTFIGHT, THROWSTONES, THROWMOLOTOV** go for the squad (confirmed by mission 9's comment
  "attack emergency forces"): mission 9's marauders become one of them when a squad member comes
  within 12.5 m (`12.5*50` units), molotovs only when a squad *car* is within 15 m
  (`IsSquadCarInRange`), with `SetStoneThrowLifeDuration(10)`. The scripts then read
  `GetAimTargetID() == -1` to see the fight is over, so the engine gives these behaviours an
  aim target too (confirmed). Mission 16's rowdies and mission 20's unarmed marauders are
  FISTFIGHT; KH's brawl (703) is 2 to 14 FISTFIGHT gangsters with no target.
- **Switching off (confirmed):** mission 16 ends a fight by `SetRole(ROLE_CIVILIAN)` and
  `StopMovement`; KH's demo ends by setting the role back to civilian.
- **Civilians flee from attacking gangsters (likely):** missions 9 and 16 call
  `SetCivilsFleeRange(0)` right after making someone a fighter, which only makes sense if
  civilians would otherwise run from it. KH's `CreateGangster` sets `SetCivilsFleeing` and
  `SetCivilsFleeRange` per call.
- **Hostages** are civilians with BEHAVIOUR_CIVILIAN_HOSTAGE (mission 3, KH 726/729 with the
  `hostage_kneel` animation) and stay where they are. Killing a hostage when the squad enters is
  scripted (mission 3), not the engine's.
- **Map persons** carry no behaviour: scripts set it at the mission's start (the map's person
  traits have no behaviour field). What a gangster does whose behaviour nobody set is
  **unknown**; OpenEmery lets it wait.

Free play (`Data/Specs/fp_params_endless*.xml`): `EFPRowdy` (Resistance 100 against energy,
MaxDistance 25 m), `EFPDemonstration` (MaxDistance 50, MaxAttractRadius 25, MaxDemonstrants 10,
MaxMolCockTime 30, CalmDownTime 60), `EFPRunningAmok` (ReactionRange 25, ShootRange 20, Spread 5
degrees, ShootPower 250 %, ShotDuration 1, SightAngle 120, ResistanceShot 0: the original's
active shooter), multiplayer `EFPRiotMob` (InfectRadius 1000, ChanceMolotovFire 25, mob size 3
to 6, MolotovPause 30), `EFPPunchFest` (InfectRadius 500, 4 to 10), `EFPBecomingMurderer`
(MaxDistanceToVictim 25). The names are the original's; what they do was not watched in the
game (**likely**, from the names and values).

## Civilians

- **Onlookers** gather at incidents in the original. That logic is wanted, but the
  original's version was basic: it made circles of people who died because they stood in a
  dangerous place. OpenEmery keeps onlookers and places them sensibly (enhanced).
- **People sent to one place stand apart** (play observation, 2026-12-17): KH's demonstration
  (`FOXDemo.script`) sends 12 to 34 people one by one with `PushActionMove` to random points
  within ±200 units of one spot, and in the original they stand side by side, never inside each
  other. Whether the original moves the end of the walk to a free spot or keeps people apart
  while they walk is **unknown**; OpenEmery picks a free spot when the walk starts (docs/sim.md
  "People: the nav grid").

### Fleeing (OpenEmery choice)

The original makes fleeing civilians run along a fixed escape path (play observation, 2026-12-15).
OpenEmery does that only as the legacy option (`BehaviourRules::legacy_escape_paths`, with a
path set by `SetEscapePath`); by default they run to a safe spot found with the nav grid and
calm down, see docs/sim.md "Behaviour and fleeing". What triggers fleeing, the
meaning of `SetFleeing`'s second argument and `SetCivilsFleeing` (here: per person, civilians in its
range flee from it) are **likely**, not confirmed.

## Traffic

- **Civilian cars do not react to sirens or lights** in the original. The project wants
  this as an enhanced feature (pulling over, stopping), switchable (D-026).
- **Blocked vehicles:** in the original they get stuck and cause large traffic jams.
  OpenEmery: civilian (NPC) vehicles that are stuck despawn; player vehicles try to find a
  way around and stop if they cannot.

## Default controls

EM4 looks up `mod:Specs/keys.xml` through the mounted files. A successful load
replaces the built-in table. A missing or unreadable file uses the built-in table.
Escape opens the menu independently of the table. The choice matters for Space
and for actions a mod omits.

The installed US game's `Data/Specs/keys.xml` declares **46 bindings** for 44 actions.
The assignments below are **confirmed** in that file. They describe the original game's
configuration. Some actions depend on game mode or scripts. Their presence in the file
does not guarantee they are active. See [viewer controls](../building.md) for OpenEmery.

| Input | Configured action |
|---|---|
| Left / right mouse | Select / issue an order, subject to the [click rules](#selection-and-orders-engine) |
| Wheel up / down | Scroll up / down, zoom in the world view (tutorial step 5) |
| Arrow keys | Move the camera in the corresponding direction |
| Page Up / Page Down | Tilt camera down / up |
| Home | Jump to the vehicles' rally point (tutorial step 10) |
| Numpad + / − | Zoom in / out |
| Enter / Return | `CenterCamZ`, exact camera adjustment **unknown** |
| Left / right Ctrl | `ToggleRotate`, also used for selection |
| N / M | Jump to a squad / an idle squad |
| Numpad 0 | Send home through the `GoHome` command |
| Numpad 1 / 2 / 3 | Select speed setting 1 / 2 / 3 |
| Top row 1–6 | Select group 1–6 |
| Top row 7, 8, 9, 0 | `OnKey7`, `OnKey8`, `OnKey9`, `OnKey0`. Effects **unknown** |
| Space | `OnVoice`. The built-in fallback instead jumps to an idle squad. |
| Tab | Toggle objectives |
| F1 / F2 / F3 / F4 | Switch base panel to fire / police / ambulance / technical services |
| Numpad 4 / 5 | `Kill` / `Burn`. Availability and targets **unknown** |
| B | Toggle blue lights (not in OpenEmery, D-201) |
| P | Toggle pause |
| F5 / F9 | Save / load |
| T | Chat |

**Additional controls.** Tutorial step 4 describes middle-button drag left or right to
rotate the camera. The built-in defaults associate Escape with the menu. Neither is
listed in the base binding file. The file alone cannot establish every hardcoded shortcut.

**AUBMP** declares 49 bindings. It adds WASD for camera movement and F1–F5 as aliases
for groups 1–5. It omits the four base-panel bindings and the save and load bindings.
The omitted bindings stay unassigned.

## Camera

- The [default controls](#default-controls) list the camera bindings. The base file does
  not list WASD or Q, E, R and F.
- Edge scrolling is on by default. The outer two pixels of each edge request movement
  along the camera's heading or sideways. Both axes run at full speed in a corner.
  The direction cursor tracks the pointer immediately. The velocity on each axis closes
  half the gap to its target every 0.1 seconds, including when leaving an edge.
- At Medium, each axis covers 30% of the camera's height above the ground per second
  at steady speed. Slow halves this and Fast doubles it. Shift multiplies travel by
  four. The ground reference is sampled 4,500 world units along the viewing direction.
- OpenEmery applies the steady speed immediately and stops on the first frame off
  the edge. This removes the delay when starting, reversing or stopping a pan.
  It uses its terrain heightfield for the ground sample, falling back to the pivot
  height outside the map. Its free camera can look level, so the height used for
  scrolling has a minimum of 20% of the eye-to-pivot distance. Edge motion stops at
  the terrain bounds. The [Game settings](../game.md#settings) also offer Off.
- Zoom: yes.
- Rotation: the original's limits are restrictive. OpenEmery allows free rotation,
  limited only so the camera never looks into the sky or under the map.

### Script camera (2026-12-17)

- **In multiplayer** a script's camera move affects only the player it targets; the others keep their
  own cameras (**confirmed**, play observation). The target is, by default, the player who caused it or the
  mission's player; the script can name one (OpenEmery: `OECamera::SetTargetPlayer`;
  [sim.md](../sim.md) "Script camera and sound", D-111).
- **Player input while a script has the camera:** the original locks the player's camera during a
  cut-scene (**confirmed**, play observation, 2026-12-17). OpenEmery locks the camera input of the targeted
  player during a cut-scene and during a move, and until the script lets go (during a move: **likely**).

## Missions (2026-12-17)

- **End of a mission:** on success or failure the original only shows a message in the sliding text
  bar (the HUD message ticker) and plays a sound, `failed.wav` or `points.wav` (**confirmed**). There is no statistics screen (**confirmed**,
  play observation).
- **Money:** every mission has a budget. Ordering units during a mission costs money from it, and
  running out of money blocks ordering (**confirmed**, play observation). The campaign budget comes from
  `Specs/campaign.xml` (the server starts with it); what an order costs is the unit's price in the
  vehicle list ([sim.md](../sim.md) "Missions and triggers").

## Minimap

- Shows dots for units, coloured by service (fire, police, EMS), fires (as a heat map),
  people, injured casualties and more. Each layer can be toggled with buttons. Layout,
  colours and buttons come from the UI XML and its graphics.

## Game speed

- Pause, normal, 2× and 4×.

## Mods

- KH's call system is the mod feature that matters first; the aim for now is that the mod
  works, not that OpenEmery implements the call system itself.

## Responding and vehicle lights

Play observation, 2026-12-15 (**confirmed**): `EnableBreakLights` is `EnableBrakeLights`; a blinker
or traffic light value outside the enum switches the light off; `TLT_NONE` is a dark
traffic light; blue lights on mean the vehicle is responding (emergency driving) and the
siren raises the response level further.
- Unknown to him: what `Vehicle::IsLightOn` / `PushActionLightOn` are (headlights or a work
  light). OpenEmery reads them as a work light, **likely**, since `EnableHeadLights` exists.
- OpenEmery: blue lights set `Mover::response` to Lights (the siren stays), or to
  `LightsAndSiren` when the host's "Blue Lights Response" option is set to Full (the default
  in `oe-game`, off with `oe-viewer --no-full-response`), off sets None; `SetResponse` sets the
  blue lights. Within the rule `response.siren_off_distance` of the route end a siren drops to
  Lights and the speed is capped at `approach_speed` of top speed (both **likely** values).
  Faster driving and junction right-of-way rules while responding are not implemented yet;
  traffic yielding, queue overtaking, and junction priority apply to `LightsAndSiren`
  (details of the driving, **ours**: [sim.md](../sim.md) "Vehicles: local driving").

Sirens with BFERF and KH (play observation, 2026-12-15, **confirmed**): the sound ends when the
vehicle arrives or stops moving, the blue lights stay; nothing turns it off on the
approach. Turning it off and slowing down near the destination is wanted for later (the
engine's `response.*` rules above already slows a responding vehicle there). Only the mod's
siren is heard, no built-in one beside it. All of this is the mods' own scripts
([scripts-bferf.md](scripts-bferf.md) `Sirens.script`).

## Turntable ladder basket

Play observation from the maintainer (**confirmed**):

- The firefighter boards the DLK basket at the front, by the cab.
- In the open the ladder stays folded and only its base turns. It extends only at house windows.

## Station vehicles in KH and BFERF free play

Play observation, 2026-12-16 (**confirmed**): KH creates an invisible unit at load that carries
the start command. That is also how units are split in multiplayer: each player calls a
dispatch desk and initialises their units from it. The unit group keys (1..6) are the base
game's; a script only puts units into a group.

## Object damage from fire

The original tracks flames and damage separately. Igniting an object does not by itself
change its prototype. Each fire point contributes its remaining fraction equally. With two
points at 0% and 100% a normal object stays normal. At 0% and 80% it becomes half burnt.
The boundary is strictly below 50% remaining. A half-burnt object becomes fully burnt at
0.5% remaining or less, even with flames still present. Extinguishing alone does not repair it.
An abrupt drop from normal to empty passes through half on the first status check and full
on the next. Vehicle destruction can set full damage directly.

The state selects eligible attachments and optional replacement meshes
([prototype fields](../formats/e4p.md)). The original also has burn materials that multiply
the surface colour by a burn texture. How it chooses among the three full-burn textures and
how it blends partial damage remain open.

## Open

The official editor manual answers several map and data questions:
[editor-manual.md](editor-manual.md).

- Fire behaviour of the original (burning people, smoke, burning houses, timings): not
  answered yet.
- Whether any mod relies on an original quirk: unknown.
- The base game's Evacuate command looks unusable (its two checks want a person and a
  vehicle). It is **unknown** whether it works in the original; BFERF has its
  own Evacuate command, **likely** its own script. Reproduce the script as it is.
- How the original keeps people apart: does a person's walk end on the nearest free spot (as
  OpenEmery does), do people push each other aside while standing, or do they walk around each
  other? And how far apart do people stand in a crowd (OpenEmery: 45 units)?
- Version: the US *911: First Responders* and Emergency 4 Deluxe behave the same for our
  purposes.

## 911 compatibility measurements

These checks use the local **911: First Responders** Windows build (SHA-256
`018b704a6d66f6f07257230b0c57c6bd5c843b7c128f499644dfdbf4eccb4156`).
They isolate individual operations with controlled inputs. No map, GUI or network
session was running. Results describe this build only. Examples calculated from
the rules are distinguished from measured inputs.

### Patient state

With maximum life 100, set life to 21, 20, 19, 1, 0, −1 and −30 in each
starting state. All 28 immediate reads preserved the starting state. For a
valid person the predicates agreed with `GetState` throughout.

| State | IsInjured | IsComatose | IsDead |
|---|---|---|---|
| 0 normal | no | no | no |
| 1 injured | yes | no | no |
| 2 comatose | yes | yes | no |
| 3 dead | yes | no | yes |

On the next ordinary injury update with zero drain, a grounded injured person
remained injured at 21, 20, 19 and 1 and entered coma at 0 and −1. The check
stopped at the state decision, before animation or other side effects. Subsequent
coma updates use their own countdown. At 20 updates/s, starting at zero, one step
gave −0.05 for injury drains 0, 1 and 10 alike. Death occurs at or below −30
on the coma update. This predicts about 30 seconds from zero for an unattended
ground casualty. Vehicle and carrier transitions need separate checks.

For separate `Heal` calls starting in coma at zero life, maximum 100 and injury
drain 2, the dose, resulting state and boolean were as follows. Animation and
notification effects were suppressed.

| Dose | Life after dose | State | Return |
|---|---|---|---|
| 0, 1, 2 | dose | comatose | true |
| 3, 99 | dose | injured | true |
| 100, 101 | 100 | injured | false |

Recovery requires positive life strictly above the drain value. In this case
true means life is still below the maximum. A zero dose and a finishing dose
distinguish this from a test for an increase.

For nonlethal hits starting at health 10, all 384 combinations of eight injury
reasons, four states, resistance 0, 0.5, 1 or 2 and damage 1, 3 or 7 gave the
same rule. Only normal people lost health. Each lost the positive excess of
damage over resistance for that reason. Only a loss changed the recorded reason.
This checks damage delivered to a person. Weapon scaling before the hit and
vehicle damage are separate questions.

### Animal casualties and pickup

**Confirmed for this build.** For a normal, damageable person, `Injure` applies
current health plus resistance to the given reason plus 10 as damage. Its optional
boolean defaults to true. False clears the fall animation flag and refreshes the
casualty animation immediately. The script binding converts the argument to an
integer and tests for nonzero, so `250.0f` acts like true. Neither value selects death.

The shared damage path sets health to zero and state to injured when damage
exhausts health. It reports `OnPersonInjured` before setting injured life drain to
maximum life per second for anyone still injured with `ROLE_ANIMAL` (5). Current
life is retained. The rule applies across damage reasons. Directly assigning
health is a separate operation.

An isolated check started with life and maximum life 1000, drain 2 and 20 updates/s.
With no treatment or interruptions, the animal's drain became 1000. On update 20
life reached zero and the animal entered coma with life set to −30. The next coma
update set state to dead, keeping life at −30. Death reports `OnPersonKilled` after
the state change. Both callbacks are optional. `IsInjured` stays true throughout,
`IsDead` first becomes true at death and health stays zero.

The base rescue dog has squad role (2). In the same check a squad rescue dog
kept drain 2 and had about 998 life after 20 updates. A separate low-life check
confirmed that rescue dogs also enter coma at −30 when life runs out.

- Both animals and rescue dogs contribute to `Animal injuries`, `Animal deaths`
  and, while dead, `Dead Animals`. They are excluded from `Person injuries`,
  `Person deaths`, `Injured Persons` and `Dead Persons`. The HUD casualty field
  reads a named counter which defaults to `Injured Persons`.
- `Game::ExistsPickableAnimal()` reads whether the stored `PickableAnimal` count
  is positive. The recount requires a person of role 5 in state 3 with
  `OF_PULLABLE` (32). It has no separate hidden, carried or pulled check. A
  change to flags or world membership can still change the next count.
  A squad rescue dog does not qualify.

**Likely hover result.** Montana 2.5 gives the park ranger both `PickUp` and
`PcmdPutAnimalInCar`. Its mission sets `OF_PULLABLE` in `OnPersonInjured`.
After death and recount, an empty-handed, free ranger hovering the carcass
should see `PickUp` (cursor `liftwithcrane`). `MoveTo` excludes person targets,
drive-away requires a healthy animal, and first aid and lift exclude animals.
Pickup moves to the animal, turns and starts pulling. Base `PickUp` explicitly
checks the target's pullable flag as well as death and role. Montana's animal
target branch checks death and role and requires a caller who is not pulling.
The global availability check alone does not identify the hovered animal.
The cursor and full callout still need a live check.

### Movement and shooting distances

The [911 checks](#911-compatibility-measurements) isolated the distance
calculation in two movement updates. Both multiply the current movement
speed by elapsed seconds and **50**. The twelve inputs below cover both
updates. Entries are requested distances in world units before route
constraints, collision or final placement.

| Speed | 50 ms | 100 ms |
|---:|---:|---:|
| 0 | 0 | 0 |
| 2 | 5 | 10 |
| 8 | 20 | 40 |

`SetSpeed` writes a base value. The generic getter reads that value.
Person and vehicle getters can use role or vehicle details and directional
modifiers. `GetCurrentPathSpeed` reads a separate value. Consequently
a configured speed alone does not predict displacement on a particular
route. The factor above does not establish a universal physical scale.

For ordinary movement on foot, a person's `SetSpeed` supplies the **running**
speed before modifiers. The default is 4. Walking halves the supplied value.
Shears or a chainsaw multiply it by 0.75, and pulling multiplies it by 0.5.
`GetSpeed` includes the gait and load even at rest. Zero sets the base speed
to zero. The child skeleton scale does not enter this calculation.

| Unladen person | Running `GetSpeed` | Walking `GetSpeed` | Running units/s | Walking units/s |
|---|---:|---:|---:|---:|
| Default | 4 | 2 | 200 | 100 |
| `SetSpeed(2.81)` | 2.81 | 1.405 | 140.5 | 70.25 |
| `SetSpeed(1)` | 1 | 0.5 | 50 | 25 |
| `SetSpeed(0)` | 0 | 0 | 0 | 0 |

These are calculated targets for straight travel. A separate mission check on
flat ground compared a firefighter and civilians with parallel move orders.
Over ten updates at steady speed the firefighter covered about 100 units by
default and 70 with 2.81. A civilian with 2.81 covered about 35. The firefighter
with zero stayed at the start. See [AUBMP squad speed](animations.md#playback-in-openemery).

For each of the six person roles, the same input 12.75 was supplied to
`SetShootRange`, `SetShootPower` and `SetShootFrequency`. Only
`ROLE_GANGSTER` accepted the changes. Range and power retained 12.75
and frequency stored 12.

For an armed gangster with one standing target in the candidate list,
the inclusive distance limit for queuing a shot was **50 × range − 10**.
The check recorded the request to shoot, with action execution suppressed.
Each row was repeated along X, Y and Z separately, giving 27 decisions.

| SetShootRange | Inside, shot | Boundary, shot | Outside, no shot |
|---:|---:|---:|---:|
| 1 | 39 | 40 | 41 |
| 10 | 489 | 490 | 491 |
| 18 | 889 | 890 | 891 |

The wider target scan uses 50 × range for candidate collection before
the tighter distance test. This result applies to gangster target selection.
Player-issued shots, hit resolution and crowd or cleanup radii need separate
checks.
