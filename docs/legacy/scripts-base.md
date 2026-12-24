# Base game scripts in detail

What each of the 125 `.script` files of the base game (`Data/Scripts/`) does. The overview,
the calling protocol and what OpenEmery needs are in [scripts.md](scripts.md); read that
first. Surveyed 2026-12-15 from the US *911: First Responders* install.

- 96 command files (100 command objects: `TutorialCommands.script` holds five), 23 mission
  scripts, 5 editor scripts and `startup.script`.
- `*` after a function: still a stub in our host on 2026-12-15. Since then the
  `CommandScript::Set…` setters, `AssignCommand`, `RemoveCommand`, `EnableCommand`,
  `DisableAllCommands`, `IsCommandEnabled`, `HasCommand` and `ScriptInterface::Set/IsCurrentCommand`
  are real and lost their mark ([scripts.md](scripts.md#in-short)), and so did the casualty
  functions of chain 3 and the equipment, hose and hydrant functions of chain 4
  ([scripts.md](scripts.md#engine-functions-to-implement-first)).
- Button labels are from `Data/Lang/us/command.xml`; "Who" lists the prototypes whose
  `<commands>` name the command (`robot.e4p`, a test person that lists almost every command,
  is left out unless it is the only one).
- "BFERF" says whether BFERF v1.0.2 ships its own file of the same path; then the base file is
  not active under BFERF ([scripts-bferf.md](scripts-bferf.md)).
- Shorthand: a **self-command** targets the caller itself (`RESTRICT_SELFEXECUTE`,
  `CheckTarget` demands `Target == Caller`); the **std guard** is the test that caller and
  target are valid at the top of `CheckTarget`.
- Behaviour is described in our own words from reading the scripts; **confirmed** means the
  script plainly does it, **likely** marks what an engine call presumably does.

## Command scripts at a glance

| Script | What | OpenEmery |
|---|---|---|
| Aim.script | "Aim": Sharpshooter shoulders the rifle and enters aim mode: pushes `PushActionPrepareAim(NEWLIST)`. | run unchanged. |
| AimedShot.script | "Fire": Sharpshooter in aim mode shoots the clicked person, vehicle or object: `PushActionShoot(INSERT, Target)`. | run unchanged. |
| AimEnd.script | "Stop aiming": `PushActionAimEnd(NEWLIST)`. | run unchanged. |
| arrest.script | "Arrest person": Police walks to a person and arrests (handcuffs) them | run unchanged. |
| askperson.script | "Question suspect": Walk to a person and question them (mission clues). | run unchanged. |
| attachfirehose.script | "Connect hose": A firefighter carrying a hose connects it to a free hydrant or to a free connector on a GTF (water tender). | run unchanged. |
| BasketDown.script | "Lower cage": Turntable ladder (DLK) basket goes down: `PushActionBasketDown(NEWLIST, Game::GetCommandPos())`. | run unchanged. |
| BasketUp.script | "Raise cage": `PushActionBasketUp(NEWLIST)` on the DLK. | run unchanged. |
| CallDog.script | "Recall dog": Dog handler calls the rescue dog back: `PushActionCallDog(NEWLIST, Target)` with Target = handler. | run unchanged. |
| cool.script | "Cool object": Spray water on a non-burning object that has fire children nearby (to stop it catching fire), by a person with extinguisher/hose, … | run unchanged (fire actions are ours, D-071 area). |
| deinstall.script | "Uninstall": DLK retracts its outriggers/ladder (back to drivable). | run unchanged. |
| Dive.script | "Dive": Diver walks to the clicked water point and dives: `PushActionMove(NEWLIST, pos)` then `PushActionDive(APPEND, 5)`. | run unchanged. |
| DrawWeapon.script | "Draw weapon": `PushActionEquipWeapon(NEWLIST, true)`. | run unchanged. |
| DriveAwayPerson.script | "Take person away": Firefighter leads a non-injured civilian away | run unchanged. |
| drop.script | "Deposit object": Put down a carried object (roadblock, jump pad, dead animal, bulldozer load). | run unchanged. |
| DropWithCrane.script | "Deposit object": Crane truck sets down what it carries at the clicked point: `PushActionDropWithCrane(NEWLIST, pos)`. | run unchanged. |
| emptycar.script | "All personnel out": Every passenger leaves the vehicle. | run unchanged. |
| EnterBasket.script | "Enter cage": Firefighter climbs into the DLK basket | run unchanged. |
| entercar.script | "Get in vehicle": A person walks to a vehicle and gets in | run unchanged, **if** our CINT accepts `< =` (see Notes). |
| EnterHouse.script | "Enter building": Walk to the door front, turn to the door, enter. | run unchanged. |
| Evacuate.script | "Evacuate building": Helicopter flies to the house and evacuates people from it: `PushActionFlyTo(NEWLIST, point, false, 0)` then … | likely broken in the original — CheckPossible and CheckTarget contradict each other … |
| EvacuatePerson.script | "Hoist up uninjured person": Rescue helicopter flies over a civilian and hoists him up: `PushActionFlyTo(NEWLIST, personPos, false, -1)` then … | run unchanged. |
| extinguish.script | "Extinguish object": A firefighter with extinguisher or connected hose, a fire vehicle with a cannon (TLF, FLB, LPF), or a firefighter at the DLK … | run unchanged |
| FlyTo.script | "Move helicopter": Fly to the clicked point: `PushActionFlyTo(NEWLIST, Game::GetCommandPos(), false, -1)` (no landing, keep heading). | run unchanged. |
| FlyToLanding.script | "Land": Fly to the clicked point and land with a computed heading: `PushActionFlyTo(NEWLIST, pos, true, landingDirection)`. | run unchanged. |
| Follow.script | "Follow": Airborne helicopter follows a vehicle or person: `PushActionHeliFollow(NEWLIST, Target)`. | run unchanged. |
| GetAxe.script, GetChainsaw.script, GetExtinguisher.script, GetFirehose.script | fetch one piece of equipment from a vehicle (or object) that carries it: walk to the vehicle's equipment door … | run unchanged. |
| gohome.script | "Back to the base": The vehicle (with whoever is inside) drives off the map and is returned. | run unchanged. |
| Halt.script | "Stop civilians": Policeman stops pedestrians around him: `PushActionHalt(NEWLIST, 250, HALT_PERSONS)` (250 = likely radius in world units). | run unchanged. |
| HaltVehicle.script | "Stop vehicles": Same as Halt with `HALT_VEHICLES`, radius 250. | run unchanged. |
| heal.script | "Treat casualty": A doctor (or paramedic_upgraded2) walks to an injured person or a wounded squad member and treats them. | run unchanged. |
| HolsterWeapon.script | "Holster weapon": `PushActionEquipWeapon(NEWLIST, false)`. | run unchanged. |
| install.script | "Install": DLK: set up (outriggers) at its spot, or drive to a building's window parking point and set up there. | run unchanged. |
| LetDownEngineer.script | "Abseil engineer": Rescue helicopter flies to the clicked point and lowers its engineer on a rope: `PushActionFlyTo(NEWLIST, pos, false, … | run unchanged. |
| lift.script | "Remove person": Carry a casualty: paramedic team lifts an injured person onto the stretcher, a firefighter carries one out, a diver pulls a … | run unchanged. |
| LiftWithCrane.script | "Lift object": Crane truck lifts a wreck/recoverable object. | run unchanged. |
| LiftWithRope.script | "Hoist up person": Rescue helicopter flies over an injured person, turns to face along the person's look direction (point 100 units ahead), and … | run unchanged. |
| LightOff.script, LightOn.script | "Deactivate/Activate floodlight" on the RW (equipment truck light mast): `PushActionLightOn(NEWLIST, false/true)`. | run unchanged. |
| loadup.script | "Load object" (`Loadup` in command.xml): Crane truck lifts a transportable object or a wrecked/parked vehicle. | run unchanged. |
| M10EnterHouse.script | Mission 10 variant of EnterHouse (no label): accepts only objects named `villa`, `crash_house`, `piece*` (prefix | dead — never assigned. |
| M11EnterStation.script | "Enter airport terminal" (Mission 11): Click on the object named `s2` while not inside trigger `area roof` → walk (flag true) to the nearest actor named `enter`. | run unchanged. |
| M11EvacuateStation.script | "Evacuate airport terminal": Helicopter flies to the nearest actor named `enter` and runs `PushActionEvacuate(APPEND, NULL)`. | run unchanged. |
| M14UseShears.script | "Use jaws of life" (Mission 14 variant): Cuts an enclosed person out of a vehicle: move to `TARGET_SHEARSDOOR`, turn, `PushActionUseEquipment(APPEND, Target, childID, … | dead — never assigned. |
| M15LiftWithRope.script | "Hoist up person" (Mission 15): LiftWithRope that also accepts injured persons inside the open house named `recover_house`. | run unchanged. |
| M16UseShears.script | "Use jaws of life" (Mission 16): Walk to `TARGET_EXTINGUISH` point of the object, turn, play the `usescissors` animation for 7 s (`PushActionInterruptAnim(APPEND, … | run unchanged. |
| M18EnterStation.script, M18EvacuateStation.script | EnterStation: click actor `entrance` while outside trigger `inside_station` → walk to the nearest actor `enter`. | dead — leftovers of an earlier Mission 18 design. |
| M19EnterPanelRoom.script | "Enter console room": Click `room_roof` outside trigger `trigger_room_inside` → walk to nearest `trigger_room_enter`. | broken and dead. |
| M19EnterTunnel.script | "Enter/drive into tunnel" (Mission 19): Person clicking `panel_area_top` outside `trigger_room_inside` → walk to nearest `trigger_room_enter`. | run unchanged. |
| M4EnterStation.script | "Enter/drive into hall" (Mission 4): Click `roof` or `arena` while outside trigger `inside` → move (flag true) to the nearest actor `enter`. | run unchanged. |
| move.script | "Move": The default order: walk/drive to the clicked point, into or out of buildings on the way. | run unchanged |
| Negotiate.script | "Negotiate": Profiler talks to a gangster or a panicking civilian, or uses the megaphone on a house flagged OF_USABLE_WITH_MEGAPHONE: move … | run unchanged. |
| pickup.script | "Pick up" (`Pickup` in command.xml): Pick up an installed roadblock (police) or jump pad / dead animal (firefighters) | run unchanged. |
| planate.script | "Level": Bulldozer flattens/clears an object (rubble) with its bucket. | run unchanged. |
| Pull.script | "Pull object away": Firefighter walks to the object surface and drags it: `PushActionMove(NEWLIST, Target, TARGET_OBJECTSURFACE)`, … | run unchanged. |
| putincar.script | "Move person into vehicle": Put a linked (arrested) suspect into a police vehicle, or a carried casualty into an ITW | run unchanged. |
| Redirect.script | "Redirect vehicles": Policeman starts directing traffic: `PushActionRedirect(NEWLIST)`. | run unchanged. |
| ReleaseArrested.script | "Release person": Let go of the person currently led/arrested: `PushActionRelease(NEWLIST)`. | run unchanged. |
| RemoveEquipment.script | "Put down equipment": `PushActionRemoveEquipment(NEWLIST)`. | run unchanged. |
| removefirehose.script | "Disconnect hose": The firefighter walks back (dragging the hose) to the hydrant or GTF connector and disconnects. | run unchanged. |
| repair.script | "Repair vehicle": Engineer repairs a damaged squad vehicle. | run unchanged. |
| ScoutHouse.script | "Scout building": Scout walks to a point 500 units in front of the house entrance, turns to the house (1.0), and scouts it: `PushActionScoutHouse`. | run unchanged. |
| SearchLightOff.script | "Searchlight off" (`SearchLightOFF` in command.xml): Turns a helicopter's searchlight off. | run unchanged. |
| SearchLightOn.script | "Searchlight on": Turns the searchlight on, only while airborne. | run unchanged. |
| SendDog.script | "Command dog to search": The dog handler, who is linked to the dog, releases it and the dog starts searching (for buried/hidden people). | run unchanged. |
| SendPeople.script | "Send person away": Police clears civilians from an area: civilians within a radius of the clicked point walk away. | run unchanged. |
| ShipAnchor.script | "Moor motorboat": The motorboat drives to a landing stage near the click, unloads everyone and drops what it carries. | run unchanged. |
| ShipDropWater.script | "Launch motorboat into water": The boat trailer (TFMB) drives to a slipway and puts the boat into the water. | run unchanged. |
| ShipUpWater.script | "Load motorboat": Boat back onto the trailer | run unchanged. |
| Shoot.script | "Fire": SEK officer with pistol or rifle shoots at a person, vehicle or object. | run unchanged. |
| stop.script | "Cancel action": A policeman stops redirecting traffic or halting civilians. | run unchanged. |
| StopPull.script | "Drop object": Stop pulling/dragging an object. | run unchanged. |
| StopUseCannon.script | "Stop water cannon": A firefighter in the DLK (turntable ladder) basket stops using its cannon. | run unchanged. |
| Throw.script | "Throw stun grenade" at a point. | run unchanged. |
| TutorialCommands.script | restricted replacements of "move" and "throw" used only by the tutorial, so the player can only send a unit onto a tutorial target marker. | run unchanged (needed for the tutorial). |
| UnfastenPerson.script | "Set person down": The rescue helicopter with a winch (FGR_T / "BH") sets down a person hanging on its stretcher. | run unchanged. |
| Unload.script | "Unload object": A crane truck (ASF) sets down what it carries. | run unchanged. |
| unloadperson.script | "Deposit person": Put down the carried person on the ground. | run unchanged. |
| UnloadVehicle.script | "Unload vehicle": The low-loader (FGRR TRL) unloads the vehicle it carries. | run unchanged. |
| UploadVehicle.script | "Load vehicle": Loads the bulldozer (FGRR RL) onto the low-loader (FGRR TRL) | run unchanged. |
| Use.script | "Use object": Engineer operates an object flagged usable (switch, valve, gate…). | run unchanged. |
| UseAxe.script | "Use axe": cut a cuttable object (fence, tree), break a locked house entrance or a locked inner door. | run unchanged. |
| UseChainsaw.script | "Use chainsaw" on a cuttable object. | run unchanged. |
| UseJumppad.script | "Activate jump cushion": lay the jump cushion at a house's jump point. | run unchanged. |
| UseRoadBlock.script | "Use roadblock": place a carried roadblock at the clicked point (or on a bridge object). | run unchanged. |
| useshears.script | "Cut object open" (jaws of life): Cut a trapped person out of a wrecked vehicle. | run unchanged. |
| WaterOff.script | "Water gun off": Water cannon truck (WaW) stops its cannon. | run unchanged. |
| WaterOn.script | "Water gun on": Same as WaterOff, inverted | run unchanged. |

## Command scripts

### `Game/Command/Aim.script`
Objects: `Aim` (CommandScript)
- **What:** "Aim". Sharpshooter shoulders the rifle and enters aim mode: pushes `PushActionPrepareAim(NEWLIST)`.
- **Who:** sharpshooter (3 upgrade levels), robot.
- **Trigger:** command bar button; self-command, double-clickable (likely the default action on self while holding a rifle).
- **Setup:** targets person; DoubleClickable; RESTRICT_SELFEXECUTE; DeselectCaller(false); PossibleCallers person; Priority 600.
- **Callbacks:** `CheckPossible` — caller is a person, not linked to another person, equipment is EQUIP_RIFLE, not already aiming, current action is not `EActionShoot`. `CheckTarget` — same tests plus target == caller. `PushActions` — prepare aim.
- **Engine functions:** Persons: Person.IsLinkedWithPerson*; Equipment: GameObject.GetEquipment; Objects/state: GameObject.IsAiming*, GameObject.IsCurrentAction*; Police: GameObject.PushActionPrepareAim*; Command setup: SetValidTargets, SetDoubleClickable, SetRestrictions, SetDeselectCaller, SetPossibleCallers, SetPriority.
- **Reads:** nothing.
- **OpenEmery:** run unchanged.
- **Notes:** member `Range` declared, never used. `IsCurrentAction` takes the engine's action class name as a string (`"EActionShoot"`), so action names are part of the script ABI (**confirmed**).

### `Game/Command/AimedShot.script`
Objects: `AimedShot` (CommandScript)
- **What:** "Fire". Sharpshooter in aim mode shoots the clicked person, vehicle or object: `PushActionShoot(INSERT, Target)`.
- **Who:** sharpshooter (3 levels), robot.
- **Trigger:** command bar / right-click on target while aiming (stays the current command: `SetKeepAsCurrentCommand(true)`).
- **Setup:** icon/cursor `shoot`; targets person|vehicle|object; RESTRICT_SHOOTABLE|RESTRICT_NOTINJURED; DeselectCaller(false); KeepAsCurrentCommand(true); PossibleCallers person; `SetActivationByLeftClick` is commented out. Range member = 2048.
- **Callbacks:** `CheckPossible` — person with rifle and aiming. `CheckTarget` — not self; rifle+aiming; XY bounding-radius distance ≤ 2048; person target only if in the same house as the shooter (both outdoors = −1); vehicle target if not destroyed, flag OF_SHOOTABLE, shooter outdoors, and not an airborne police/rescue helicopter (VT_POLICE_PHC/VT_AMBULANCE_RHC with `!IsOnGround`); object target if OF_SHOOTABLE and its parent house equals the shooter's house. Each success calls `Game::ActivateSceneLens(true)` (scope overlay) as a side effect of the check (**confirmed**). `PushActions` — insert a shoot action (ACTION_INSERT, not NEWLIST).
- **Engine functions:** Police: GameObject.PushActionShoot*, GameObject.IsAiming*; Camera/UI: Game::ActivateSceneLens*; Objects/state: Actor.GetBoundingRadiusDistXYToObject*, GameObject.IsFlagSet, GameObject.GetParentHouseID; Persons: Person.GetEnteredHouseID*; Vehicles: Vehicle.GetVehicleType*, Vehicle.IsDestroyed, Vehicle.IsOnGround*; Equipment: GameObject.GetEquipment; setup: SetIcon, SetCursor, SetValidTargets, SetRestrictions, SetDeselectCaller, SetKeepAsCurrentCommand, SetPossibleCallers.
- **OpenEmery:** run unchanged.
- **Notes:** nothing in this file deactivates the scene lens; who turns it off (engine when the cursor leaves / aim ends, or `AimEnd`'s action) is **unknown**. `CheckTarget` is called on hover, so it must be cheap and side-effect tolerant.

### `Game/Command/AimEnd.script`
Objects: `AimEnd` (CommandScript)
- **What:** "Stop aiming". `PushActionAimEnd(NEWLIST)`.
- **Who:** sharpshooter (3 levels). (Robot lists Aim but not AimEnd.)
- **Trigger:** button; self-command, double-clickable (likely default while aiming, alternating with Aim).
- **Setup:** as Aim but no DeselectCaller call; Priority 600.
- **Callbacks:** `CheckPossible` — caller `IsAiming()`. `CheckTarget` — caller valid, target == caller, aiming. `PushActions` — aim end.
- **Engine functions:** GameObject.IsAiming*, GameObject.PushActionAimEnd*; setup setters*.
- **OpenEmery:** run unchanged.
- **Notes:** `CheckTarget` does not check `Target->IsValid()` before `GetID()`; the host must tolerate an invalid/null-handle target there.

### `Game/Command/arrest.script` (core)
Objects: `Arrest` (CommandScript)
- **What:** "Arrest person". Police walks to a person and arrests (handcuffs) them; gangsters fight back.
- **Who:** all policemen, shooter (+upgraded); robot. Mission 18 tests for it.
- **Trigger:** command bar, then click a person.
- **Setup:** targets person; group `CGROUP_ARREST`, leader (partner ReleaseArrested); equipment `EQUIP_NONE` (empty-handed only); restrictions not injured, not arrested, not linked; callers persons; exists `CPE_NONIJURED_PERSON` (sic, the engine's constant name).
- **Callbacks:**
  - CheckPossible: valid person, not linked with a person, not carrying a person, not in a vehicle, physics simulation off (e.g. not falling/ragdoll).
  - CheckGroupVisibility: person not linked (when linked, the group shows ReleaseArrested instead, **likely**).
  - CheckTarget: caller valid and not equipped; target valid, not self; caller not linked, not carrying, not in a car; target is a valid person with `GetState() == PERSONSTATE_NORMAL`, role not `ROLE_ANIMAL` and not `ROLE_SQUAD`.
  - PushActions (in order): `PushActionMove(NEWLIST, Target, TARGET_FOLLOW)` (follow a moving person) → `PushActionArrest(APPEND, Target, fight)` with `fight = (role == ROLE_GANGSTER)`.
- **Engine functions:** Police: `PushActionArrest*`; Movement: `PushActionMove*` (Actor + TargetPoint overload); Persons: `GetState*`, `GetRole`, `IsLinkedWithPerson*`, `IsCarryingPerson`, `GetEnteredCarID*`, `IsPhysicsSimulationEnabled*`; Equipment: `IsEquipped`.
- **OpenEmery:** run unchanged. **BFERF:** replaced.
- **Notes:** after the arrest, the suspect is "linked" to the officer; later steps (PutInCar into STW/MTW/SW/GTW/PHC, EnterCar refusals) use `IsLinkedWithPerson`/`GetArrested`. Fleeing and the fight itself are engine action behaviour (**likely**).

### `Game/Command/askperson.script`
Objects: `AskPerson` (CommandScript)
- **What:** "Question suspect". Walk to a person and question them (mission clues).
- **Who:** all policemen, profiler (+upgrades), scout (+upgrades), shooter (+upgraded).
- **Trigger:** command bar or automatic right-click on an askable person (self-click activation).
- **Setup:** targets person; restrictions not arrested, not injured; keeps selection; callers persons; exists `CPE_ASKABLE_PERSON`; priority 600; self-click activation.
- **Callbacks:** CheckPossible: not linked, not carrying (the `ExistsAskablePerson` call is commented out). CheckTarget: not self, person caller not in car/linked/carrying; target person not a gangster and `CanBeAsked`. PushActions: move `TARGET_FOLLOW`, turn, `PushActionAskPerson`.
- **Engine functions:** Persons: `CanBeAsked*`, `GetRole`, `IsLinkedWithPerson*`, `IsCarryingPerson`, `GetEnteredCarID*`; Police: `PushActionAskPerson*`; Movement: `PushActionMove*`, `PushActionTurnTo*`.
- **OpenEmery:** run unchanged. **BFERF:** replaced.

### `Game/Command/attachfirehose.script` (core)
Objects: `AttachFireHose` (CommandScript)
- **What:** "Connect hose". A firefighter carrying a hose connects it to a free hydrant or to a free connector on a GTF (water tender).
- **Who:** firefighters mask and norm variants (not abc); robot.
- **Trigger:** command bar (hose equipped, not yet connected).
- **Setup:** targets object | vehicle; group `CGROUP_FIREHOSE`, leader (partner RemoveFirehose); callers persons; equipment `EQUIP_FIREHOSE`; exists `CPE_FREE_HOSE_CONNECTION`; `SetNeedsConnectedHose(CFN_FAIL)` (not possible while already connected, **likely**); `SetRestrictions2(RESTRICT2_ISHYDRANT)`; priority 220. Old CheckPossible commented out.
- **Callbacks:**
  - CheckGroupVisibility: person whose `GetFirehoseID() == 0` (no hose connected).
  - CheckTarget: not self; no hose connected; person, not in car; equipment hose; then object target → `IsHydrant && !IsHydrantInUse`; vehicle target → type `VT_FIREFIGHTERS_GTF`, energy > 10 % of max, `IsConnectorFree`. Anything else false.
  - PushActions (in order): `PushActionMove(NEWLIST, Target, TARGET_FREE_CONNECTOR)` → only for vehicles `PushActionCheckFreeConnector(APPEND, Target)` (re-check on arrival, **likely**) → `PushActionUseEquipment(APPEND, Target, childID, 1.0)` (the hook-up itself).
- **Engine functions:** Fire/equipment: `GetFirehoseID`, `GetEquipment`, `IsHydrant`, `IsHydrantInUse`, `Vehicle.IsConnectorFree`, `PushActionCheckFreeConnector`, `PushActionUseEquipment`; Vehicles: `GetVehicleType*`, `GetEnergy`, `GetMaxEnergy`; Movement: `PushActionMove*`; Persons: `GetEnteredCarID*`.
- **OpenEmery:** run unchanged. **BFERF:** replaced (BFERF also adds attachfirehose_* variants).
- **Notes:** the hose state is engine data per person (`GetFirehoseID` ≠ 0 once connected). Connecting is a `UseEquipment` with the hose on a hydrant/vehicle target.

### `Game/Command/BasketDown.script`
Objects: `BasketDown` (CommandScript)
- **What:** "Lower cage". Turntable ladder (DLK) basket goes down: `PushActionBasketDown(NEWLIST, Game::GetCommandPos())`.
- **Who:** dlk vehicle; all firefighter persons (norm/mask/abc, all levels, tutorial) and robot — persons use it while standing in the basket.
- **Trigger:** button. Vehicle: self-command (target == vehicle). Person in basket: click on floor (target invalid), the clicked position is passed (likely where the person wants to be let down — **likely**).
- **Setup:** targets vehicle|floor; DoubleClickable; GroupID CGROUP_DLK_BASKET (with BasketUp, EnterBasket); Priority 80.
- **Callbacks:** `CheckGroupVisibility` — person: in DLK basket and `CanLeaveDLK()`; vehicle: `IsUplifted()`. `CheckTarget` — vehicle: target self, installed, uplifted, not currently uplifting, and not (has install target and cannon in use); person: target must be invalid (floor) and `CanLeaveDLK()`. `PushActions` — basket down to command position.
- **Engine functions:** Vehicles (DLK): Vehicle.IsInstalled*, IsUplifted*, IsUplifting*, GetInstallTargetID*, IsCannonInUse*, GameObject.PushActionBasketDown*; Persons: Person.IsInDLKBasket*, Person.CanLeaveDLK*; Input: Game::GetCommandPos*; setup: SetValidTargets, SetDoubleClickable, SetGroupID, SetPriority.
- **OpenEmery:** run unchanged. BFERF keeps the base file (43 prototypes list it).
- **Notes:** `ACTOR_FLOOR` targets arrive as an *invalid* `Target` (**confirmed** by the `!Target->IsValid()` test), the position comes from `Game::GetCommandPos()`.

### `Game/Command/BasketUp.script`
Objects: `BasketUp` (CommandScript)
- **What:** "Raise cage". `PushActionBasketUp(NEWLIST)` on the DLK.
- **Who:** dlk vehicle.
- **Trigger:** button; self-command on the vehicle (not RESTRICT_SELFEXECUTE, but CheckTarget demands target == caller); double-clickable.
- **Setup:** targets vehicle; DoubleClickable; GroupID CGROUP_DLK_BASKET; no priority.
- **Callbacks:** `CheckGroupVisibility` — person in basket that cannot leave; vehicle not uplifted. `CheckTarget` — std guard, target self, installed, not uplifted, not uplifting, has an install target (house) and cannon not in use. `PushActions` — basket up.
- **Engine functions:** same DLK set as BasketDown minus GetCommandPos; GameObject.PushActionBasketUp*.
- **OpenEmery:** run unchanged. BFERF keeps it (3 protos).
- **Notes:** for a person caller `CheckTarget` wraps the person as a `Vehicle` → invalid → always false, so the group-visibility branch for persons is useless (no person prototype lists BasketUp anyway). The condition mixes `&&`/`||` without brackets; net effect: requires an install target and a free cannon (**confirmed**). The basket only rises when the DLK is installed at a house.

### `Game/Command/CallDog.script`
Objects: `CallDog` (CommandScript)
- **What:** "Recall dog". Dog handler calls the rescue dog back: `PushActionCallDog(NEWLIST, Target)` with Target = handler.
- **Who:** leaderrescuedog (3 levels), robot.
- **Trigger:** button; self-command.
- **Setup:** targets person; GroupID CGROUP_DOG; RESTRICT_NOTARRESTED|NOTINJURED|SELFEXECUTE; DeselectCaller(false); Priority 300.
- **Callbacks:** `CheckGroupVisibility` — person not linked with another person. `CheckPossible` — same plus `Game::ExistsFreeRescueDog()`. `CheckTarget` — caller not equipped, target == caller, not in a car; then true if "on self and not linked" or (target has a `bark` animation, is in normal state, and caller carries nobody). `PushActions` — call dog.
- **Engine functions:** Persons: Person.IsLinkedWithPerson*, GetEnteredCarID*, IsCarryingPerson, GetState*; Objects: GameObject.HasAnimation*, GameObject.IsEquipped; Game: Game::ExistsFreeRescueDog*; GameObject.PushActionCallDog*; setup setters*.
- **OpenEmery:** run unchanged. BFERF keeps it (2 protos).
- **Notes:** because target must equal caller, the "target is a dog" branch can only pass if the handler himself had a `bark` animation — effectively self-click only (**confirmed** by logic). Which dog comes is decided by the engine (**likely** the nearest free one).

### `Game/Command/cool.script`
Objects: `Cool` (CommandScript)
- **What:** "Cool object". Spray water on a non-burning object that has fire children nearby (to stop it catching fire), by a person with extinguisher/hose, a fire vehicle with a cannon, or a firefighter at the DLK cannon.
- **Who:** all firefighter persons; flb (fireboat), lpf, tlf; robot.
- **Trigger:** command bar; stays the current command after use.
- **Setup:** targets vehicle | object | house | open house; restrictions coolable, not burning; `SetKeepAsCurrentCommand(true)`; callers person | vehicle; equipment extinguisher | hose; exists `CPE_COOLABLE_OBJECTS`; `SetNeedsConnectedHose(CFN_NEEDED)`. Old CheckPossible commented out.
- **Callbacks:** CheckTarget: not self, not a person; target must have `GetNumActiveFireChilds() > 0`; airborne PHC/RHC rejected; hose users cannot target objects inside a house (`GetParentHouseID > -1`). DLK-cannon branch (`CanUseDLKCannon`): sets `useDLKlogic`, enforces the basket's current target (`GetEnteredCarTargetID`), not its own vehicle, `CheckDLKExtinguishDistance`, and rejects when the person has a car target or when the object is burning outside. Otherwise person must not be in a car, and caller is a vehicle, has an extinguisher, or has a hose with `GetFirehoseID() != 0`. PushActions: DLK → (turn base if no car target) + `PushActionCannonExtinguish(target, 100, true)`; vehicle → if not `CheckExtinguishDistance`, move to `TARGET_ENGINE_EXTINGUISH` (vehicle target) or `TARGET_EXTINGUISH`, then `PushActionCool`; person → move (engine point for vehicles, `TARGET_EXTINGUISH` otherwise), turn, then `PushActionCool`.
- **Engine functions:** Fire: `PushActionCool`, `PushActionCannonExtinguish`, `GetNumActiveFireChilds`, `IsBurningOutside`, `Vehicle.CheckExtinguishDistance`, `Person.CanUseDLKCannon`, `CheckDLKExtinguishDistance*`, `PushActionTurnBase`; Equipment: `GetEquipment`, `GetFirehoseID`; Persons: `GetEnteredCarID*`, `GetEnteredCarTargetID`; Objects: `GetParentHouseID`, `Actor.GetTargetPoint*`; Vehicles: `GetVehicleType*`, `IsOnGround*`; Movement: `PushActionMove*`, `PushActionTurnTo*`.
- **OpenEmery:** run unchanged (fire actions are ours, D-071 area). **BFERF:** replaced.
- **Notes:** bug: in the vehicle branch, when out of range, the script queues `PushActionCool` twice (once inside the branch, once at the end, both appended) and when in range it queues it as NEWLIST and again at the end. Harmless if the second Cool finds nothing to do (**likely**). The DLK "burning outside → reject" test is the inverse of Extinguish (cool only what is not burning outside).

### `Game/Command/deinstall.script`
Objects: `Deinstall` (CommandScript)
- **What:** "Uninstall". DLK retracts its outriggers/ladder (back to drivable).
- **Who:** dlk.
- **Trigger:** command on self.
- **Setup:** targets vehicle; group `CGROUP_INSTALL` (not leader; partner Install); self-execute.
- **Callbacks:** CheckGroupVisibility: `IsInstalled`. CheckTarget: self vehicle, installed, not uplifted/uplifting, basket empty. PushActions: `PushActionDeinstall`.
- **Engine functions:** Vehicles: `IsInstalled*`, `IsUplifted*`, `IsUplifting*`, `IsBasketEmpty*`, `PushActionDeinstall*`.
- **OpenEmery:** run unchanged. **BFERF:** kept.

### `Game/Command/Dive.script`
Objects: `Dive` (CommandScript)
- **What:** "Dive". Diver walks to the clicked water point and dives: `PushActionMove(NEWLIST, pos)` then `PushActionDive(APPEND, 5)`.
- **Who:** diver (3 levels, tutorial), robot.
- **Trigger:** button, then click on water (no valid-target filter; uses command position).
- **Setup:** HighlightingEnabled(false); Priority 500. No SetValidTargets (default target set **unknown**, likely "anything/floor").
- **Callbacks:** `CheckPossible` — person, not carrying/linked, `Game::ExistsDiveArea()`. `CheckTarget` — stores `Game::GetCommandPos()` in a member, true if `Game::IsSubmergible(pos)`. `PushActions` — move then dive.
- **Engine functions:** Movement: GameObject.PushActionMove*; Persons: IsCarryingPerson, IsLinkedWithPerson*, GameObject.PushActionDive*; Game/terrain: Game::ExistsDiveArea*, Game::IsSubmergible*, Game::GetCommandPos*; setup: SetHighlightingEnabled, SetPriority.
- **OpenEmery:** run unchanged. BFERF keeps it.
- **Notes:** meaning of the `5` argument (float) is **unknown** (duration or depth). State is carried from `CheckTarget` to `PushActions` in a member — the host must call both on the same object instance, in that order, for the same click (pattern used in many scripts).

### `Game/Command/DrawWeapon.script`
Objects: `DrawWeapon` (CommandScript)
- **What:** "Draw weapon". `PushActionEquipWeapon(NEWLIST, true)`.
- **Who:** shooter/SEK (3 levels), robot.
- **Trigger:** button; self-command; double-clickable (the documented "right-click self = draw/holster" default; **likely**).
- **Setup:** targets person; DoubleClickable; GroupID CGROUP_DRAW_WEAPON, GroupLeader; PossibleEquipment EQUIP_NONE; RESTRICT_SELFEXECUTE; DeselectCaller(false); Priority 700.
- **Callbacks:** `CheckGroupVisibility` — person not equipped. `CheckTarget` — target self, not equipped, not linked. `PushActions` — equip weapon.
- **Engine functions:** GameObject.IsEquipped, Person.IsLinkedWithPerson*, GameObject.PushActionEquipWeapon*; setup: SetPossibleEquipment, SetGroupID, SetGroupLeader, others*.
- **OpenEmery:** run unchanged. **BFERF replaces this file.**
- **Notes:** pairs with HolsterWeapon in one group: exactly one of them is visible at a time.

### `Game/Command/DriveAwayPerson.script`
Objects: `DriveAwayPerson` (CommandScript)
- **What:** "Take person away". Firefighter leads a non-injured civilian away; for a gangster he fist-fights instead. Steps: (if inside a DLK basket: enter the house the DLK is installed at) → move to touch the target → (gangster: fist fight) → turn to target → (non-gangster: `PushActionArrest`).
- **Who:** all firefighter persons (norm/mask/abc, all levels, tutorial), robot.
- **Trigger:** button, then click a person.
- **Setup:** targets person; GroupID CGROUP_ARREST, GroupLeader; RESTRICT_NOTARRESTED|NOTINJURED|NOTLINKED; PossibleEquipment EQUIP_NONE; PossibleCallers person; PossibleExists CPE_NONIJURED_PERSON (engine-side precondition replacing the commented-out CheckPossible).
- **Callbacks:** `CheckGroupVisibility` — caller not linked. `CheckTarget` — both persons, not self, caller unequipped, not linked/carrying/pulling; target not ROLE_ANIMAL; if caller sits in a vehicle (DLK basket) he must `CanLeaveDLK` and the target must be in the house the DLK serves (sets member `enterHouse`); if caller and target are in different houses, each house involved needs a ground entrance; target not ROLE_SQUAD, not drowning, state normal. `PushActions` — as above.
- **Engine functions:** Movement: PushActionMove* (`TARGET_TOUCHPERSON`), PushActionTurnTo*, PushActionEnterHouse*; Police: PushActionArrest*, PushActionFistFight*; Persons: GetRole, GetState*, IsDrowning, IsLinkedWithPerson*, IsCarryingPerson, GameObject.IsPulling*, GetEnteredCarID*, GetEnteredCarTargetID, CanLeaveDLK*, GetEnteredHouseID*, IsInHouseWithGroundEntrance*; Equipment: IsEquipped; setup setters* incl. SetPossibleExists.
- **OpenEmery:** run unchanged. **BFERF replaces this file.**
- **Notes:** the "arrest" action is reused for leading civilians away (**confirmed** call; engine behaviour for a civilian target **likely** "link and walk away"). Declares `Person t(Target)` twice in one scope (CINT accepts; a C++ compiler would not). Accesses `t.GetRole()` before checking `t.IsValid()`.

### `Game/Command/drop.script`
Objects: `Drop` (CommandScript)
- **What:** "Deposit object". Put down a carried object (roadblock, jump pad, dead animal, bulldozer load).
- **Who:** fgr_rb_dozer, fgr_rb_super, fgrrrl_super, paramedic_single (+tut, upgrades).
- **Trigger:** command on self; double-click.
- **Setup:** targets vehicle | person | object; double-clickable; group `CGROUP_PICKUP` (not leader; partner PickUp); self-execute; keeps selection.
- **Callbacks:** CheckGroupVisibility: `IsCarryingAnything`. CheckTarget: self; a bulldozer (RL) must have its bucket up; `IsCarryingObjects`. PushActions: `PushActionDrop`.
- **Engine functions:** Objects: `IsCarryingAnything`, `IsCarryingObjects*`, `PushActionDrop*`; Vehicles: `GetVehicleType*`, `IsBucketUp*`.
- **OpenEmery:** run unchanged. **BFERF:** kept.
- **Notes:** constructs `Vehicle` from a person caller; must yield an invalid handle with neutral answers, not fail.

### `Game/Command/DropWithCrane.script`
Objects: `DropWithCrane` (CommandScript)
- **What:** "Deposit object". Crane truck sets down what it carries at the clicked point: `PushActionDropWithCrane(NEWLIST, pos)`.
- **Who:** fgr (crane vehicle).
- **Trigger:** button, then click ground.
- **Setup:** cursor/icon `drop`; GroupID CGROUP_CRANE (leader is LiftWithCrane); HighlightingEnabled(false).
- **Callbacks:** `CheckGroupVisibility` — vehicle carrying ≥1 object. `CheckTarget` — carrying something; `Vehicle.CanBeDropped(pos)` and pos not water (`Game::IsWater(pos,false)`). `PushActions` — drop.
- **Engine functions:** Vehicles: GameObject.GetCarriedObjects*, Vehicle.CanBeDropped*, GameObject.PushActionDropWithCrane*; Game: Game::GetCommandPos*, Game::IsWater*; GameObjectList.GetNumObjects; setup: SetCursor, SetIcon, SetGroupID, SetHighlightingEnabled.
- **OpenEmery:** run unchanged. BFERF keeps it (2 protos).

### `Game/Command/emptycar.script` (core)
Objects: `EmptyCar` (CommandScript)
- **What:** "All personnel out". Every passenger leaves the vehicle.
- **Who:** dekonp, dlk, fgr_t, fgri, gtf, itw, lpf, mtw, nef, phc, rhc, rhf, rtw, rw, stw, sw, tlf, tvheli01.
- **Trigger:** right-click / double-click on the selected vehicle (its default self action), or command on self.
- **Setup:** targets vehicle; double-clickable; self-execute; priority 100.
- **Callbacks:**
  - CheckPossible: vehicle; a vehicle that has the `FlyTo` command (helicopter) must be on the ground; `GetNumPassengers() > 0`.
  - CheckTarget: caller and target are the same vehicle, valid, not destroyed, helicopter on ground, has passengers.
  - PushActions (in order): unless the vehicle's current action is `EActionCool` or `EActionExtinguish`, push `PushActionWait(NEWLIST, 0.05)` on the vehicle (comment: stop car); then for each passenger (`GetPassengers`) that has no `bark` animation (dogs stay): `PushActionLeaveCar(NEWLIST, Target)` on the person; for `VT_THW_FGRT_BH` also each transported person (`GetTransports`) leaves.
- **Engine functions:** Vehicles: `GetNumPassengers*`, `GetPassengers*`, `GetTransports*`, `GetVehicleType*`, `IsOnGround*`, `IsDestroyed`, `PushActionLeaveCar*`; Objects: `HasCommand`, `IsCurrentAction*`, `HasAnimation*`, `PushActionWait*`; lists: `PersonList.GetNumPersons*`, `GetPerson*`.
- **OpenEmery:** run unchanged. **BFERF:** replaced.
- **Notes:** `IsCurrentAction` takes engine action class names as strings (`EActionCool`, `EActionExtinguish`): our action names must match. A vehicle firing its cannon keeps doing so while the crew leaves. The command pushes actions on other objects (the passengers). With GoHome (priority 0 or 105) this shows priority deciding the self-click default: an ambulance carrying a patient goes home on right-click, otherwise empties (**likely**).

### `Game/Command/EnterBasket.script`
Objects: `EnterBasket` (CommandScript)
- **What:** "Enter cage". Firefighter climbs into the DLK basket; installs the DLK first if needed, and calls the basket up or down as required. Modes: 0 enter directly; 1 raise basket then walk and enter; 2 lower basket (to 0,0,0 = home) then walk and enter. Walk target: DLK basket base point, or (inside a house without ground entrance) the house's inner entrance position.
- **Who:** all firefighter persons (norm/mask/abc, all levels, tutorial).
- **Trigger:** button, then click a DLK.
- **Setup:** targets vehicle; GroupID CGROUP_DLK_BASKET, GroupLeader; RESTRICT_NOTDESTROYED|RESTRICT_IDLE; PossibleCallers person; PossibleExists CPE_FREE_DLK; Priority 250.
- **Callbacks:** `CheckGroupVisibility`/`CheckPossible` — caller not in a basket. `CheckTarget` — target is VT_FIREFIGHTERS_DLK, not uplifting, basket empty; caller not in a vehicle; if DLK not installed, caller must not carry/link anyone (sets `install`); caller outdoors, or in a house with ground entrance, or in the house the DLK is installed at. `PushActions` — computes mode and pushes on caller *and on the vehicle* (`v.PushActionBasketUp/Down`, `v.PushActionInstall(NEWLIST, Target)`).
- **Engine functions:** Movement: PushActionMove*, Actor.GetTargetPoint* (`TARGET_DLK_BASKET_BASE`), Person.GetEnteredHouseEntrancePosition*; Vehicles: GetVehicleType*, IsUplifting*, IsUplifted*, IsBasketEmpty*, IsInstalled*, GetInstallTargetID*, PushActionInstall*, PushActionBasketUp*, PushActionBasketDown*, PushActionEnterBasket*; Persons: GetEnteredCarID*, GetEnteredHouseID*, IsInHouseWithGroundEntrance*, IsInDLKBasket*, IsLinkedWithPerson*, IsCarryingPerson; setup setters*.
- **OpenEmery:** run unchanged. **BFERF replaces this file.**
- **Notes:** a command orders a *second* unit (the vehicle) from `PushActions` (**confirmed**). When install is needed, the vehicle's `PushActionInstall(NEWLIST, itself)` replaces any basket action pushed just before. `mode` is uninitialised on one path that `CheckTarget` already excludes.

### `Game/Command/entercar.script` (core)
Objects: `EnterCar` (CommandScript)
- **What:** "Get in vehicle". A person walks to a vehicle and gets in; carrying/linked persons take the casualty/suspect along; contaminated units go to the decon vehicle; a dog handler puts the dog in first.
- **Who:** every squad person type (doctors, paramedics incl. team and single, rescue-dog leaders, divers, all firefighters, policemen, profilers, scouts, sharpshooters, shooters, engineers); robot. 57 prototypes.
- **Trigger:** command bar or automatic right-click on a vehicle (self-click activation); `SetPriority(2000)` while the priority key is held.
- **Setup:** targets vehicle; restriction not destroyed; `SetNeedsConnectedHose(CFN_FAIL)` (not while a hose is connected); priority 200; self-click activation.
- **Callbacks:**
  - CheckPossible: `Commands::IsEnterCarPossible(Caller)` only. The original script logic is left commented out above it and documents what that engine function **likely** does: per person type, whether a free vehicle of a suitable type exists (`Game::ExistsFreeVehicle(types…, seats, transports)`): contaminated squad → DekonP; FMB for anyone; engineer → FGRI/FGRT; dog leader → RHF; shooter → SW/MTW/PHC (not when linked); sharpshooter → SW/PHC; police/psychologist → SW/MTW/PHC/STW; scout → SW/MTW/PHC; doctor → ITW/NEF/RHC/RTW; paramedic → RHC/RTW with a transport slot when carrying, else ITW/RHC/RTW; firefighters (fall-through) → GTF, DekonP, then DLK/RW/TLF/LPF; diver → DLK/RW/TLF/LPF.
  - CheckTarget (in order): valid vehicle target; resets priority to 200, 2000 with `Input::PriorityKeyPressed`; reject if vehicle energy ≤ 10 % of max (written `< =` with a space, see Notes); caller must be a person, not already in a car; DekonP seat/transport rules (contaminated needs 1 transport, linked/carrying needs 2); other vehicles need a free passenger seat unless linked/carrying; carrying or linked needs a free transport slot; helicopter (`HasCommand("FlyTo")`) must be on ground; not while pulling or with a connected hose. Then a switch on vehicle type decides who may enter, mostly by which commands the person has (`HasCommand`): civil/taxi/bus/driver car/GTW/WaW/BKF/BLF/getaway → never; FGRI/FGRT → needs `Repair` (engineer); ASF/DLK/RW/TLF/LF/FLB/LPF/TFMB/GTF → `Extinguish`, `GetShears` or `Dive`; DekonP → `DriveAwayPerson` or contaminated, and `CanEnterDekonP`; FMB → if `IsInLandingStage(false/true, pos, -0.2)` finds a shore point it is stored and anyone may enter, else only divers (`Dive`); SW/PHC → `Aim`/`Arrest`/`GetFlashgrenade`/`Negotiate`/`ScoutHouse`, not linked; STW → `Arrest` or `Negotiate` and *not* `GetFlashgrenade`, not linked; MTW → `Arrest`/`GetFlashgrenade`/`Negotiate`/`ScoutHouse`, not linked; RHF → `SendDog`/`CallDog`; ITW → not carrying, `Heal`/`UnloadPerson`/`PutInCar`, and not `Extinguish`/`GetRoadBlock`; NEF → `Heal`, then falls through to RHC/RTW → a free seat and (`Heal` or `IsParamedicTeam`); default → never. Finally a firefighter (`HasCommand("extinguish")`, lower case) carrying/linked, or any contaminated person, may only enter a DekonP.
  - PushActions: if carrying a person who is not yet classified (triage, `IsClassified`) and the vehicle is ITW/RTW/RHC → ticker message `ALLM_CLASSIFY_FIRST` and nothing is queued. Then it picks a door: ITW → passenger door; FGRT_BH → rear door; FMB → at a landing stage: move to the stored shore point, turn, `PushActionEnterCar`, return; else object surface; paramedic team, or a healer when the vehicle already transports someone or `Game::IsParamedicWithInjuredInSelection` → rear door; otherwise passenger door; contaminated/carrying firefighter into DekonP → rear door. Dog handler with a linked dog (`HasCommand("SendDog")` and `GetArrestedID() != -1`): move to rear door, turn, `PushActionPutInCar` (the dog), move to passenger door, turn, `PushActionEnterCar`. Everyone else: `PushActionMove(NEWLIST, Target, door)` → `PushActionTurnTo(APPEND, Target)` → `PushActionEnterCar(APPEND, Target)`.
- **Engine functions:** Vehicles: `Commands::IsEnterCarPossible*`, `GetVehicleType*`, `GetFreePassengers*`, `GetFreeTransports*`, `GetNumTransported*`, `IsOnGround*`, `IsInLandingStage*`, `GetEnergy`, `GetMaxEnergy`, `PushActionEnterCar*`, `PushActionPutInCar*`; Persons/medical: `IsCarryingPerson`, `IsLinkedWithPerson*`, `GetCarried`, `IsClassified`, `IsContaminated`, `CanEnterDekonP*`, `IsParamedicTeam`, `GetArrestedID*`, `GetEnteredCarID*`, `Game::IsParamedicWithInjuredInSelection*`; Equipment/fire: `GetEquipment`, `GetFirehoseID`, `IsPulling*`; Objects: `HasCommand`, `GetObjectType`; Movement: `PushActionMove*`, `PushActionTurnTo*`; UI: `ScriptInterface::ShowMessageTickerTextForSinglePlayer*`; Input: `Input::PriorityKeyPressed*`.
- **Reads:** text key `ALLM_CLASSIFY_FIRST` (ticker string table).
- **OpenEmery:** run unchanged, **if** our CINT accepts `< =` (see Notes). **BFERF:** replaced.
- **Notes:** (1) The operator is written `< =` (line 97 raw); Mission/5.script has `> =`. The original's CINT accepted this (both are in shipped code paths that run; **likely**). Our host must accept it too; the base-game smoke test may not reach that line because stubs return early. (2) `HasCommand` is called with `"extinguish"` lower case and with `"GetFlashgrenade"` whereas the object is `GetFlashGrenade`; missions call `HasCommand("useshears")` for `UseShears`: command-name matching is case-insensitive (**likely**). (3) The STW condition has mixed `&&`/`||` without brackets: "(no Arrest and no Negotiate) or has GetFlashgrenade" → reject. (4) There is no "drive" step: the person's `EnterCar` action does the rest (seat, carried casualty into transport slot, linked suspect along, **likely**). Carrying a casualty into an RTW/RHC goes through EnterCar, not PutInCar (PutInCar accepts only ITW for carried casualties).

### `Game/Command/EnterHouse.script`
Objects: `EnterHouse` (CommandScript)
- **What:** "Enter building". Walk to the door front, turn to the door, enter. If the person is inside another house, first walk to that house's inner entrance and leave it. From a DLK basket, enter a house without ground entrance directly (through the upper floor).
- **Who:** 53 person prototypes: doctors, paramedics, dog handlers, all firefighters, policemen, profiler, scout, sharpshooter, shooter, engineers, robot (nearly every person unit).
- **Trigger:** button, then click an open house (ACTOR_OPEN_HOUSE); likely also the right-click default on an enterable house (**likely**, Priority 110).
- **Setup:** targets ACTOR_OPEN_HOUSE; DeselectCaller(false); PossibleCallers person; NeedsConnectedHose(CFN_FAIL) (not usable while holding a connected hose); PossibleExists CPE_ACCESSIBLE_HOUSE; Priority 110.
- **Callbacks:** `CheckTarget` — rejects hose holders; DLK case (in vehicle, house without ground entrance, `CanEnterHouseFromDLK`) sets `fromDLK`; otherwise house must be valid, door not open (`IsOpen()` false), have a ground entrance, flag OF_ACCESSIBLE, an entrance door; caller not in a car; locked house + axe → false so that the axe's UseEquipment wins; if inside a house that has a ground entrance, sets `moveOut`, `h0` and the exit position. `PushActions` — as described; moves use the "true" flag of `PushActionMove(…, bool)`.
- **Engine functions:** Movement: PushActionMove*, PushActionTurnTo*, PushActionEnterHouse*, PushActionLeaveHouse*; Houses: OpenHouse.IsOpen*, HasGroundEntrance*, GetEntranceDoorID*, GetEntrancePosition*, IsLocked*, GameObject.IsFlagSet; Persons: GetEnteredCarID*, GetEnteredHouseID*, CanEnterHouseFromDLK*, GetFirehoseID, GetEquipment; Game::GetActor*; setup: SetNeedsConnectedHose, SetPossibleExists, others*.
- **OpenEmery:** run unchanged. **BFERF replaces this file.**
- **Notes:** `OpenHouse` objects built from `Actor` handles (`OpenHouse h(&actor)`). Declares `DoorFront`/`DoorBack` twice in one scope (CINT tolerates). Meaning of the bool on `PushActionMove` (likely "precise/ignore blocking" or "run") is **unknown**. Mission 11 and 19 remove this command and assign replacements.

### `Game/Command/Evacuate.script`
Objects: `Evacuate` (CommandScript)
- **What:** "Evacuate building". Helicopter flies to the house and evacuates people from it: `PushActionFlyTo(NEWLIST, point, false, 0)` then `PushActionEvacuate(APPEND, house)`.
- **Who:** phc (police helicopter), tvheli01.
- **Trigger:** button, then click an open house.
- **Setup:** icon/cursor `evacuatebuilding`; targets ACTOR_OPEN_HOUSE.
- **Callbacks:** `CheckPossible` — **requires the caller to be a person** and at least one open house to exist. `CheckTarget` — caller must be a vehicle (`GetObjectType()==TYPE_VEHICLE`), target an open house. `PushActions` — fly to `GetTargetPoint(TARGET_ANY)`, evacuate.
- **Engine functions:** Vehicles: PushActionFlyTo*, PushActionEvacuate*; Game::GetNumActors*; Actor.GetTargetPoint*, GameObject.GetObjectType; setup: SetIcon, SetCursor, SetValidTargets.
- **OpenEmery:** likely broken in the original — CheckPossible and CheckTarget contradict each other (person vs vehicle), so on helicopters the button is probably never possible. **Unknown** whether the original engine consults `CheckPossible` for vehicle buttons; check in the original game whether "Evacuate building" works outside Mission 11. Run unchanged either way. **BFERF replaces this file** (9 protos there).
- **Notes:** Mission 11 removes it and assigns M11EvacuateStation; the mission listens for the `EActionEvacuate` action.

### `Game/Command/EvacuatePerson.script`
Objects: `EvacuatePerson` (CommandScript)
- **What:** "Hoist up uninjured person". Rescue helicopter flies over a civilian and hoists him up: `PushActionFlyTo(NEWLIST, personPos, false, -1)` then `PushActionEvacuatePerson(APPEND, Target)`.
- **Who:** fgr_t (THW/TEC rescue helicopter with engineer).
- **Trigger:** button, then click a person.
- **Setup:** cursor/icon `evacuate`; targets person; RESTRICT_NOTINJURED.
- **Callbacks:** `CheckPossible` — vehicle with free transport slots, engineer on board, a non-injured person exists. `CheckTarget` — not self; rejects persons in water close to the ground (`IsWater` and z−20 ≤ ground height); free transports, target not carried/drowning, outdoors, ROLE_CIVILIAN, not a rescue dog, engineer on board. `PushActions` — as above.
- **Engine functions:** Vehicles: GetFreeTransports*, HasEngineerOnBoard*, PushActionFlyTo*, PushActionEvacuatePerson*; Persons: IsCarried, IsDrowning, GetEnteredHouseID*, GetRole, IsRescueDog; Game: ExistsNonInjuredPerson, IsWater*, GetGroundHeight*; Actor.GetPosition; setup setters*.
- **OpenEmery:** run unchanged. Not used by BFERF prototypes.

### `Game/Command/extinguish.script` (core)
Objects: `Extinguish` (CommandScript)
- **What:** "Extinguish object". A firefighter with extinguisher or connected hose, a fire vehicle with a cannon (TLF, FLB, LPF), or a firefighter at the DLK basket cannon puts out a burning object/house/vehicle.
- **Who:** all firefighter persons; flb, lpf, tlf; robot.
- **Trigger:** command bar; stays the current command (`SetKeepAsCurrentCommand(true)`).
- **Setup:** targets object | vehicle | house | open house; `RESTRICT_BURNING`; keep as current command; callers person | vehicle; equipment extinguisher | hose; exists `CPE_EXTINGUISHABLE_OBJECTS`; `SetNeedsConnectedHose(CFN_NEEDED)`. Old CheckPossible (vehicle, or extinguisher, or hose with `GetFirehoseID != 0`, plus `Game::ExistsExtinguishableObject`) commented out.
- **Callbacks:**
  - CheckTarget (in order): not self, target not null and valid; persons rejected (burning people are not extinguished here); target must be `IsBurning` and have `GetNumActiveFireChilds() > 0`. Person caller: with a hose, objects inside a house (`GetParentHouseID() > -1`) are rejected. DLK branch (`CanUseDLKCannon`): sets member `useDLKlogic = true`; if the basket is at a house/target (`GetEnteredCarTargetID != -1`) the clicked target must be that one; never its own vehicle; with a car target, the object must be burning inside, without one it must be burning outside; `CheckDLKExtinguishDistance` must pass. Otherwise a person in a vehicle is rejected. Then `useDLKlogic = false`; accept a vehicle caller, an extinguisher, or a hose that is connected (`GetFirehoseID != 0`).
  - PushActions: DLK: without a car target `PushActionTurnBase(NEWLIST)` then `PushActionCannonExtinguish(APPEND, target, 25, false)`; with one only the latter (NEWLIST). Vehicle: strength 25 (TLF), 30 (FLB), 25 (LPF), else 70; if `!CheckExtinguishDistance(target)` → `PushActionMove(NEWLIST, Target, TARGET_EXTINGUISH)` + `PushActionExtinguish(APPEND, target, strength)`, else `PushActionExtinguish(NEWLIST, …)`. Person: vehicle target → move `TARGET_ENGINE_EXTINGUISH`, turn to `GetTargetPoint(Caller, TARGET_ENGINE)`; other target → move `TARGET_EXTINGUISH_PERSON`, turn to `GetTargetPoint(Caller, TARGET_FLAME_EFFECT)`; then `PushActionExtinguish(APPEND, target, 20 for hose / 12.5 for extinguisher)`.
- **Engine functions:** Fire: `IsBurning`, `IsBurningInside`, `IsBurningOutside`, `GetNumActiveFireChilds`, `PushActionExtinguish`, `PushActionCannonExtinguish`, `Vehicle.CheckExtinguishDistance`, `Person.CanUseDLKCannon`, `CheckDLKExtinguishDistance*`, `PushActionTurnBase`; Equipment: `GetEquipment`, `GetFirehoseID`; Persons: `GetEnteredCarID*`, `GetEnteredCarTargetID`; Objects: `GetParentHouseID`, `Actor.GetTargetPoint*`; Vehicles: `GetVehicleType*`; Movement: `PushActionMove*`, `PushActionTurnTo*`.
- **OpenEmery:** run unchanged; the fire functions are implemented (fire session, docs/fire.md). **BFERF:** replaced.
- **Notes:** the extinguishing strengths per unit (12.5 / 20 / 25 / 30 / 70) are set here, not in the engine: our `PushActionExtinguish` must interpret the third argument as the strength. The person target point is chosen with `TARGET_EXTINGUISH_PERSON` (the stand-off point for a person), not "extinguish a person".

### `Game/Command/FlyTo.script`
Objects: `FlyTo` (CommandScript)
- **What:** "Move helicopter". Fly to the clicked point: `PushActionFlyTo(NEWLIST, Game::GetCommandPos(), false, -1)` (no landing, keep heading).
- **Who:** fgr_t, phc, rhc, tvheli01 (all helicopters).
- **Trigger:** the helicopters' move command — right-click on the map (**likely**; they list FlyTo instead of MoveTo).
- **Setup:** cursor/icon `moveto`; HighlightingEnabled(false); DeselectCaller(false); no SetValidTargets (default target set **unknown**).
- **Callbacks:** `CheckTarget` — vehicle, not self; false if `Input::PriorityKeyPressed()` (lets another command win when the priority key is held, **likely**); over a person: false if the person is injured and not carried and the heli has free transports (or is an FGRT without a stretcher load) — comment says this is so the LiftWithRope cursor appears; false for FGRT with engineer on board and an uninjured person (so EvacuatePerson wins). `PushActions` — fly.
- **Engine functions:** Vehicles: PushActionFlyTo*, GetFreeTransports*, GetVehicleType*, HasEngineerOnBoard*, HasTransportOnStretcher*; Persons: IsInjured, IsCarried; Input::PriorityKeyPressed*; Game::GetCommandPos*; setup setters*.
- **OpenEmery:** run unchanged. **BFERF replaces this file.**
- **Notes:** demonstrates command arbitration: when several commands accept the hovered target, scripts return false on purpose so a more specific one wins (**confirmed** by the comment). `Vehicle v(Caller)` declared twice in one scope.

### `Game/Command/FlyToLanding.script`
Objects: `FlyToLanding` (CommandScript)
- **What:** "Land". Fly to the clicked point and land with a computed heading: `PushActionFlyTo(NEWLIST, pos, true, landingDirection)`.
- **Who:** fgr_t, phc, rhc, tvheli01.
- **Trigger:** button, then click ground/object/virtual area.
- **Setup:** targets floor|object|virtual; HighlightingEnabled(false).
- **Callbacks:** `CheckPossible` — caller is a vehicle (on-ground test commented out). `CheckTarget` — vehicle not self; non-FGRT helicopters carrying a stretcher patient may not land; `Vehicle.GetValidLandingAngle(&obj, pos)` ≥ 0 required, stored in member. `PushActions` — fly and land.
- **Engine functions:** Vehicles: GetValidLandingAngle*, GetVehicleType*, HasTransportOnStretcher*, PushActionFlyTo*; Game::GetCommandPos*; setup: SetValidTargets, SetHighlightingEnabled.
- **OpenEmery:** run unchanged. **BFERF replaces this file.**

### `Game/Command/Follow.script`
Objects: `Follow` (CommandScript)
- **What:** "Follow". Airborne helicopter follows a vehicle or person: `PushActionHeliFollow(NEWLIST, Target)`.
- **Who:** phc, tvheli01.
- **Trigger:** button, then click a vehicle or person.
- **Setup:** targets vehicle|person; RESTRICT_NOTINJURED|RESTRICT_NOTDESTROYED.
- **Callbacks:** `CheckPossible` — vehicle, not on ground. `CheckTarget` — tests the raw pointers for null (not `IsValid`); airborne; target valid person or vehicle; not a destroyed vehicle, not a PHC/RHC helicopter. `PushActions` — heli follow.
- **Engine functions:** Vehicles: IsOnGround*, IsDestroyed, GetVehicleType*, GameObject.PushActionHeliFollow*; setup: SetValidTargets, SetRestrictions.
- **OpenEmery:** run unchanged. BFERF keeps it (tvheli01 only).
- **Notes:** a FIXME comment asks whether only getaway cars/gangsters should be followable; as written any vehicle/person qualifies.

### `Game/Command/GetAxe.script`, `GetChainsaw.script`, `GetExtinguisher.script`, `GetFirehose.script`, `GetJumppad.script`, `GetShears.script`, `GetRoadBlock.script`, `GetFlashgrenade.script`
Objects: one CommandScript each, same name as the file. Eight copies of one template.
- **What:** fetch one piece of equipment from a vehicle (or object) that carries it: walk to the vehicle's equipment door (`GetTargetPoint(TARGET_EQUIPMENTDOOR)`), turn to it, `PushActionGetEquipment(APPEND, vehicle, EQUIP_x)`. Labels: Fetch axe / Fetch chainsaw / Fetch fire extinguisher / Fetch hose / Fetch jump cushion / Fetch jaws of life / Fetch roadblock / Get stun grenade.
- **Who:**
  - GetAxe, GetExtinguisher: all firefighters (norm/mask/abc, all levels, tutorial), robot (11).
  - GetChainsaw, GetFirehose, GetJumppad, GetShears: firefighternorm and firefightermask (all levels, tutorial), robot (8) — the ABC (hazmat) firefighter cannot.
  - GetRoadBlock: policemen (all), shooter (all), robot (10).
  - GetFlashgrenade: shooter (3 levels), robot.
- **Trigger:** button (group CGROUP_GETEQUIPMENT: the engine shows them behind one Equip button, label `GetEquipment`, icon `get_*.dds`; **confirmed**, [behaviour.md](behaviour.md#in-game-interface-hud)), then click a vehicle.
- **Setup:** targets vehicle|object; GroupID CGROUP_GETEQUIPMENT; RESTRICT_NOTDESTROYED|NOTBURNING|RESTRICT_HAS<item>; PossibleCallers person; `SetNeedsCarWithFlagSet(OF_HAS_<item>)` (engine-side precondition: some vehicle with that flag must exist; replaces the commented-out CheckPossible). GetFlashgrenade also sets icon/cursor `getgrenade`.
- **Callbacks:** `CheckTarget` only — not self; caller is a person, does not already hold that item, target has flag OF_HAS_<item>; caller not carrying/linked/holding a hose/pulling/in a car. GetRoadBlock also rejects destroyed vehicles explicitly. GetFlashgrenade only checks linked/in-car (bracket-less `a && b || c`, net effect same), not carrying/hose/pulling. `PushActions` — move, turn, get equipment.
- **Engine functions:** Movement: PushActionMove*, PushActionTurnTo*, Actor.GetTargetPoint*; Equipment: GameObject.PushActionGetEquipment, GetEquipment, GetFirehoseID; Objects: GameObject.IsFlagSet, GetObjectType; Persons: IsCarryingPerson, IsLinkedWithPerson*, GameObject.IsPulling*, GetEnteredCarID*; Vehicles: Vehicle.IsDestroyed (RoadBlock); setup: SetValidTargets, SetGroupID, SetRestrictions, SetPossibleCallers, SetNeedsCarWithFlagSet.
- **OpenEmery:** run unchanged. **BFERF replaces** GetAxe, GetChainsaw, GetExtinguisher, GetFirehose, GetRoadBlock, GetShears; keeps GetFlashgrenade (1 proto); GetJumppad is unused there.
- **Notes:** label keys `GetFlashGrenade` / `GetJumpPad` differ in case from the object and prototype names `GetFlashgrenade` / `GetJumppad`: label lookup must be case-insensitive (**likely**). The commented-out CheckPossible uses `Game::ExistsNormalObjectWithFlagSet`, i.e. `SetNeedsCarWithFlagSet` is the engine-side replacement (**likely**).

### `Game/Command/gohome.script`
Objects: `GoHome` (CommandScript)
- **What:** "Back to the base". The vehicle (with whoever is inside) drives off the map and is returned.
- **Who:** 28 vehicles: asf, asf2, dekonp, dlk, fgr, fgr_rb, fgr_t, fgrb, fgri, flb, getawaycar, gtf, gtw, itw, lpf, mtw, nef, phc, rhc, rhf, rtw, rw, stw, sw, tfmb, tlf, tvheli01, waw.
- **Trigger:** command on self; also the right-click default on an ambulance that transports a patient (priority 105 > EmptyCar's 100, **likely**).
- **Setup:** targets vehicle; self-execute. Priority set dynamically in CheckTarget.
- **Callbacks:** CheckPossible: not while decontaminating; when installed: BKF must be ready and empty, DLK not uplifting, GTF never (an installed water tender cannot leave). CheckTarget: target self; priority 0, or 105 for RTW/ITW/RHC with transported persons; same installed rules, set member `deinstall = true` if installed; not decontaminating. PushActions: not installed: if the light (floodlight) is on → `PushActionLightOn(false)` then `PushActionReturnToBase`; FGRT_BH with someone on the stretcher → ticker `HINT_FGRT_NOBACKTOBASE` and nothing; else `PushActionReturnToBase`. Installed: DLK uplifted → basket down (zero vector), deinstall, return; else deinstall, return.
- **Engine functions:** Vehicles: `PushActionReturnToBase*`, `IsDecontaminating*`, `IsInstalled*`, `IsReady*`, `IsUplifting*`, `IsUplifted*`, `HasTransportOnStretcher*`, `GetNumTransported*`, `GetVehicleType*`, `IsLightOn*`, `PushActionLightOn*`, `PushActionBasketDown*`, `PushActionDeinstall*`; Objects: `GetCarriedObjects*`, list `GetNumObjects`; UI: `ShowMessageTickerTextForSinglePlayer*`.
- **Reads:** text key `HINT_FGRT_NOBACKTOBASE`.
- **OpenEmery:** run unchanged. **BFERF:** replaced.
- **Notes:** "return to base" drives to the edge of the map and vanishes; a patient on board counts as rescued (play observation, 2026-12-17, [behaviour.md](behaviour.md#units-and-casualties-scripts)). Which edge point, and whether prisoners are credited the same way, is **unknown**. BFERF replaces this, likely to send vehicles to its station instead.

### `Game/Command/Halt.script`
Objects: `Halt` (CommandScript)
- **What:** "Stop civilians". Policeman stops pedestrians around him: `PushActionHalt(NEWLIST, 250, HALT_PERSONS)` (250 = likely radius in world units).
- **Who:** policemen (6 protos), robot.
- **Trigger:** button; self-command (not double-clickable).
- **Setup:** targets person; RESTRICT_SELFEXECUTE.
- **Callbacks:** `CheckPossible`/`CheckTarget` — person unequipped or holding the redirect sign, not linked/carrying, not in a car; CheckTarget also target == caller. `PushActions` — halt.
- **Engine functions:** Police/traffic: GameObject.PushActionHalt*; Persons: IsLinkedWithPerson*, IsCarryingPerson, GetEnteredCarID*; Equipment: IsEquipped, GetEquipment; setup: SetValidTargets, SetRestrictions.
- **OpenEmery:** run unchanged. BFERF keeps it (17 protos).

### `Game/Command/HaltVehicle.script`
Objects: `HaltVehicle` (CommandScript)
- **What:** "Stop vehicles". Same as Halt with `HALT_VEHICLES`, radius 250.
- **Who / Trigger / Setup / Callbacks / Engine functions:** identical to Halt.
- **OpenEmery:** run unchanged. BFERF keeps it (12 protos).
- **Notes:** traffic stopping needs the civilian traffic system to honour a halt area (engine work).

### `Game/Command/heal.script` (core)
Objects: `Heal` (CommandScript)
- **What:** "Treat casualty". A doctor (or paramedic_upgraded2) walks to an injured person or a wounded squad member and treats them.
- **Who:** doctor_f/m (+tut, upgrades), paramedic_upgraded2; robot. EnterCar also uses `HasCommand("Heal")` to recognise medics; mission 18 tests for it.
- **Trigger:** command bar or automatic right-click on a casualty (self-click activation).
- **Setup:** targets person; restriction not arrested; callers persons; exists `CPE_INJURED_PERSON | CPE_WOUNDED_SQUAD`; priority 300; self-click activation.
- **Callbacks:**
  - CheckPossible: not (paramedic team carrying a person) (the `ExistsInjuredPerson/WoundedSquad` call is commented out).
  - CheckTarget (in order): caller and target valid, not self; caller not a carrying paramedic team; target is a person that is not drowning, not already being healed (`IsHealing`), not an animal, not a rescue dog, is injured or a wounded squad member, not in a vehicle, not carried.
  - PushActions (in order): `PushActionMove(NEWLIST, Target, TARGET_TREATMENT)` → `PushActionTurnTo(APPEND, Target)` → `PushActionHeal(APPEND, Target)`.
- **Engine functions:** Persons/medical: `IsInjured`, `IsWoundedSquad`, `IsHealing`, `IsDrowning`, `IsRescueDog`, `IsCarried`, `IsParamedicTeam`, `IsCarryingPerson`, `GetRole`, `GetEnteredCarID*`, `PushActionHeal`; Movement: `PushActionMove*`, `PushActionTurnTo*`.
- **OpenEmery:** run unchanged. **BFERF:** replaced (BFERF's healing is script-driven, behaviour.md).
- **Notes:** everything medical (stabilising, classification/triage making `IsClassified` true, life bar) happens inside the engine's Heal action in the base game (**likely**). The next steps of the chain are Lift (paramedic team picks up) → EnterCar (into RTW/RHC rear door) or PutInCar (ITW) and UnloadPerson.

### `Game/Command/HolsterWeapon.script`
Objects: `HolsterWeapon` (CommandScript)
- **What:** "Holster weapon". `PushActionEquipWeapon(NEWLIST, false)`.
- **Who:** shooter (3 levels), robot.
- **Trigger:** button; self-command, double-clickable.
- **Setup:** targets person; DoubleClickable; GroupID CGROUP_DRAW_WEAPON (not leader); RESTRICT_SELFEXECUTE; DeselectCaller(false); Priority 700.
- **Callbacks:** `CheckGroupVisibility`/`CheckTarget` — equipment is EQUIP_PISTOL (CheckTarget: target self).
- **Engine functions:** GetEquipment, PushActionEquipWeapon*; setup setters*.
- **OpenEmery:** run unchanged. **BFERF replaces this file.**
- **Notes:** RemoveEquipment checks `IsCommandEnabled("HolsterWeapon")` to avoid offering "put down" for a pistol.

### `Game/Command/install.script`
Objects: `Install` (CommandScript)
- **What:** "Install". DLK: set up (outriggers) at its spot, or drive to a building's window parking point and set up there. FGRB/BLF (bridge layer): lay a bridge at a free bridge install point.
- **Who:** dlk, fgrb.
- **Trigger:** command on self (DLK) or command then click house/ground.
- **Setup:** targets vehicle | open house | floor; group `CGROUP_INSTALL`, leader (partner Deinstall); priority 50.
- **Callbacks:** CheckGroupVisibility: not installed. CheckPossible: BLF → `Game::ExistsFreeBridgeInstallPoint`; DLK → always (a `ExistsFreeDLKInstallPosition` call is commented out). CheckTarget: stores vehicle type; DLK: valid target, not uplifting; open house → must not have a ground entrance, must have `OF_ACCESSIBLE`, and not be the current install target; self → not installed and not uplifted. BLF: not self, not empty (`IsFGRBEmpty`), `GetBridgeInstallPoint(command pos)` ≠ −1 (stored). PushActions: BLF → `PushActionMove(NEWLIST, pointID, TARGET_INSTALL_FGRB)`, `PushActionInstall(APPEND, pointID)`. DLK on a house: target point `TARGET_ENTRY_WINDOW_PARKING`; if installed/uplifted, basket down and/or deinstall first; move there; then `PushActionInstall(APPEND, Target)`.
- **Engine functions:** Vehicles: `IsInstalled*`, `IsUplifted*`, `IsUplifting*`, `IsFGRBEmpty*`, `GetInstallTargetID*`, `GetBridgeInstallPoint*`, `Game::ExistsFreeBridgeInstallPoint*`, `PushActionInstall*`, `PushActionDeinstall*`, `PushActionBasketDown*`; Houses: `OpenHouse.HasGroundEntrance*`, `IsFlagSet`; Movement: `PushActionMove*` (Vector and point-ID overloads), `GetCommandPos*`, `Actor.GetTargetPoint*`.
- **OpenEmery:** run unchanged. **BFERF:** replaced.
- **Notes:** bug: after the "basket down only" branch, a trailing "if not deinstalling, move (NEWLIST)" replaces the queued basket-down, and in the plain branch it queues the same move twice as NEWLIST (harmless). The engine (or Move) presumably lowers the basket anyway.

### `Game/Command/LetDownEngineer.script`
Objects: `LetDownEngineer` (CommandScript)
- **What:** "Abseil engineer". Rescue helicopter flies to the clicked point and lowers its engineer on a rope: `PushActionFlyTo(NEWLIST, pos, false, landingDirection)` then `PushActionLetDownEngineer(APPEND)`.
- **Who:** fgr_t.
- **Trigger:** button, then click ground/object/virtual.
- **Setup:** targets floor|object|virtual; HighlightingEnabled(false); Priority −100 (lowest of the base commands surveyed here).
- **Callbacks:** `CheckPossible` — vehicle airborne with engineer on board. `CheckTarget` — same plus `Vehicle.IsValidEngineerDropPosition(&obj, Game::GetCommandPos())`. `PushActions` — as above.
- **Engine functions:** Vehicles: IsOnGround*, HasEngineerOnBoard*, IsValidEngineerDropPosition*, PushActionFlyTo*, PushActionLetDownEngineer*; Game::GetCommandPos*; setup setters*.
- **OpenEmery:** run unchanged.
- **Notes:** member `landingDirection` is never assigned (its computation is commented out), so FlyTo gets whatever the member holds (CINT zero-initialises members → 0, **likely**). Dead `return false` after a return.

### `Game/Command/lift.script` (core)
Objects: `Lift` (CommandScript)
- **What:** "Remove person". Carry a casualty: paramedic team lifts an injured person onto the stretcher, a firefighter carries one out, a diver pulls a drowning person from the water.
- **Who:** diver (+tut, upgrades), all firefighter persons, paramedic team (paramedic, upgrades, "injured" variants).
- **Trigger:** command bar or automatic right-click on a casualty (self-click activation).
- **Setup:** icon/cursor `liftperson`; targets person; group `CGROUP_CARRY_PERSON`, leader (partner UnloadPerson); priority 400; self-click activation; exists `CPE_DROWNING_PERSONS | CPE_INJURED_PERSON`; equipment `EQUIP_NONE`.
- **Callbacks:** CheckGroupVisibility: not carrying; divers (`HasCommand("Dive")`) need `Game::ExistsDrowningPerson`, others `ExistsInjuredPerson`. CheckTarget: caller not equipped, not self; caller not carrying/linked/pulling; target injured, not carried, not animal, not rescue dog; a caller inside a vehicle (DLK basket) may only lift people in the house the basket is at (`GetEnteredCarTargetID == target's GetEnteredHouseID`); a caller on foot may not lift someone inside another house unless that house has a ground entrance; divers lift only drowning people, others never drowning ones. PushActions: on foot: divers `PushActionMove(APPEND, Target, TARGET_FOLLOW)`, others `PushActionMove(NEWLIST, Target, TARGET_TOUCHPERSON)`; then turn. From the DLK basket: if target's house is the basket's target → `PushActionEnterHouse(NEWLIST, houseID)`, move `TARGET_TOUCHPERSON`, turn; else only turn. Finally `PushActionLift(APPEND, Target)`.
- **Engine functions:** Persons/medical: `IsInjured`, `IsCarried`, `IsDrowning`, `IsRescueDog`, `GetRole`, `IsCarryingPerson`, `IsLinkedWithPerson*`, `GetEnteredCarID*`, `GetEnteredCarTargetID`, `GetEnteredHouseID*`, `IsInHouseWithGroundEntrance*`, `Game::ExistsDrowningPerson`, `ExistsInjuredPerson`, `PushActionLift`; Movement: `PushActionMove*`, `PushActionTurnTo*`, `PushActionEnterHouse*` (house-ID overload); Objects: `HasCommand`, `IsEquipped`, `IsPulling*`.
- **OpenEmery:** run unchanged. **BFERF:** replaced.
- **Notes:** quirk: the diver's move is `ACTION_APPEND` (queued after current actions), others `NEWLIST`. Casualty does not need to be treated first in this script (the engine's Lift action may refuse, **unknown**).

### `Game/Command/LiftWithCrane.script`
Objects: `LiftWithCrane` (CommandScript)
- **What:** "Lift object". Crane truck lifts a wreck/recoverable object. If it can reach the object from where it stands, it lifts at once; otherwise it de-installs (folds supports), drives to a reachable position, then lifts.
- **Who:** fgr.
- **Trigger:** button, then click a vehicle or object.
- **Setup:** targets vehicle|object; GroupID CGROUP_CRANE, GroupLeader; RESTRICT_RECOVERABLE.
- **Callbacks:** `CheckGroupVisibility` — vehicle carrying nothing. `CheckTarget` — vehicle targets qualify if wrecked (energy ≤ 10 % of max and not smoking, or destroyed); otherwise only if parked; target not burning; crane carries nothing; target has OF_RECOVERABLE or is named `fgrr_signal` or is a wreck; physics object must be at rest unless `fgrr_signal`; then `Vehicle.CanBeTaken(&obj)` → lift in place (member `move=false`), else if `IsReady()` → `FindReachablePosition(&obj, TargetPos)`. `PushActions` — `PushActionDeinstall`, `PushActionMove`, `PushActionLiftWithCrane` or just the lift.
- **Engine functions:** Vehicles/crane: CanBeTaken*, FindReachablePosition*, IsReady*, IsParking*, IsDestroyed, IsSmoking, GetEnergy, GetMaxEnergy, GetCarriedObjects*, PushActionDeinstall*, PushActionLiftWithCrane*; Movement: PushActionMove*; Fire: IsBurning; Physics: IsPhysicsSimulationEnabled*, IsPhysicsFreezed*, GetPhysicsLinearVelocity*, Vector.GetLen; Objects: IsFlagSet, HasName; setup setters*.
- **OpenEmery:** run unchanged. **BFERF replaces this file.**
- **Notes:** bug — "angular" velocity is read with the linear-velocity function, and the object counts as moving only if both exceed their thresholds (8.0 and 0.2), so the rest test is weak. Map objects named `fgrr_signal` are special-cased (**confirmed**).

### `Game/Command/LiftWithRope.script`
Objects: `LiftWithRope` (CommandScript)
- **What:** "Hoist up person". Rescue helicopter flies over an injured person, turns to face along the person's look direction (point 100 units ahead), and hoists him up on the stretcher: `PushActionFlyTo` → `PushActionTurnTo(APPEND, point, 3.0)` → `PushActionLiftWithRope(APPEND, Target)`.
- **Who:** fgr_t. Mission 15 swaps it for M15LiftWithRope.
- **Trigger:** button, or right-click on an injured person (FlyTo yields to it, **likely**).
- **Setup:** cursor/icon `liftpersonrope`; targets person.
- **Callbacks:** `CheckPossible` — vehicle, no stretcher load, engineer on board, an injured person exists. `CheckTarget` — rejects living persons standing in water; target injured, not carried, not drowning, outdoors, not an animal or rescue dog; FGRT needs its engineer. `PushActions` — as above.
- **Engine functions:** Vehicles: HasTransportOnStretcher*, HasEngineerOnBoard*, GetVehicleType*, PushActionFlyTo*, PushActionTurnTo*, PushActionLiftWithRope*; Persons/medical: IsInjured, IsDead, IsCarried, IsDrowning, GetEnteredHouseID*, GetRole, IsRescueDog, GetLookatDir*; Game: ExistsInjuredPerson, IsWater*; setup setters*.
- **OpenEmery:** run unchanged.

### `Game/Command/LightOff.script` / `LightOn.script`
Objects: `LightOff`, `LightOn` (CommandScript each)
- **What:** "Deactivate/Activate floodlight" on the RW (equipment truck light mast): `PushActionLightOn(NEWLIST, false/true)`.
- **Who:** rw.
- **Trigger:** button; self-command on the vehicle, double-clickable (likely the RW's right-click-on-self default toggles the light).
- **Setup:** targets vehicle; DoubleClickable; GroupID CGROUP_LIGHT (LightOn is the leader); RESTRICT_SELFEXECUTE; DeselectCaller(false); Priority 50.
- **Callbacks:** `CheckGroupVisibility` — vehicle with light on (Off) / off (On). `CheckTarget` — target self and matching light state. `PushActions` — toggle.
- **Engine functions:** Vehicles: Vehicle.IsLightOn*, GameObject.PushActionLightOn*; setup setters*.
- **OpenEmery:** run unchanged. Not used by BFERF prototypes (BFERF has its own light scripts).

### `Game/Command/loadup.script`
Objects: `LoadUp` (CommandScript)
- **What:** "Load object" (`Loadup` in command.xml). Crane truck lifts a transportable object or a wrecked/parked vehicle.
- **Who:** asf, asf2.
- **Trigger:** command bar, then click target.
- **Setup:** icon/cursor `liftwithcrane`; targets vehicle | object; `RESTRICT_TRANSPORTABLE`.
- **Callbacks:** CheckPossible: vehicle, not carrying, `ExistsObjectWithFlagSet(OF_TRANSPORTABLE)`. CheckTarget: caller vehicle, carries nothing, target has `OF_TRANSPORTABLE` and not `OF_PERSON_ENCLOSED`; vehicles: accept if wrecked and no longer smoking (energy ≤ 10 %), or destroyed, or parking; otherwise reject. PushActions: move `TARGET_LOADUP`, `PushActionLoadUp`.
- **Engine functions:** Vehicles: `PushActionLoadUp*`, `IsDestroyed`, `IsParking*`, `IsSmoking`, `GetEnergy`, `GetMaxEnergy`; Objects: `IsCarryingAnything`, `GetCarriedObjects*`, `IsFlagSet`, `Game::ExistsObjectWithFlagSet*`; Movement: `PushActionMove*`.
- **OpenEmery:** run unchanged. **BFERF:** replaced.

### `Game/Command/M10EnterHouse.script`
Objects: `M10EnterHouse` (CommandScript)
- **What:** Mission 10 variant of EnterHouse (no label): accepts only objects named `villa`, `crash_house`, `piece*` (prefix; redirected to the `crash_house` open house) or `spark_object2` (enterable from the DLK basket). Otherwise the EnterHouse flow (leave current house, door front, turn, enter).
- **Who:** no prototype. Mission 10 would assign it in `OnSquadArrived`, but those lines are commented out.
- **Trigger:** would be button/right-click like EnterHouse.
- **Setup:** icon/cursor `EnterHouse`; DeselectCaller(false); PossibleCallers person; NeedsConnectedHose(CFN_FAIL); PossibleExists CPE_ACCESSIBLE_HOUSE; SetValidTargets commented out.
- **Callbacks:** `CheckTarget`, `PushActions` (as above; `Game::GetGameObjects("crash_house").GetObject(0)`, logs if missing).
- **Engine functions:** as EnterHouse plus Actor.HasName, HasNamePrefix, Game::GetGameObjects, GameObjectList.GetObject, System::Log.
- **OpenEmery:** dead — never assigned. Load it, nothing more.
- **Notes:** default-constructs `OpenHouse` then assigns from a temporary — needs `OpenHouse` value copy.

### `Game/Command/M11EnterStation.script`
Objects: `M11EnterStation` (CommandScript)
- **What:** "Enter airport terminal" (Mission 11). Click on the object named `s2` while not inside trigger `area roof` → walk (flag true) to the nearest actor named `enter`. Click on an open house → full EnterHouse logic (copy).
- **Who:** assigned at run time by `Mission/11.script` `OnSquadArrived` to every arriving person that has MoveTo; EnterHouse is removed from them.
- **Trigger:** button / right-click on the terminal.
- **Setup:** icon/cursor `enterhouse`; targets object|open house; DeselectCaller(false); PossibleCallers person; NeedsConnectedHose(CFN_FAIL); PossibleExists CPE_ACCESSIBLE_HOUSE.
- **Callbacks:** `CheckTarget` (third parameter named `ChildID`), `PushActions`.
- **Engine functions:** as EnterHouse plus Game::GetActors, ActorList.GetNumActors/GetActor, Actor.GetPosition, Game::IsInTrigger*, Math::dist, Vector.Set, Actor.HasName.
- **Reads:** map actors `s2`, `enter`, trigger `area roof`.
- **OpenEmery:** run unchanged.

### `Game/Command/M11EvacuateStation.script`
Objects: `M11EvacuateStation` (CommandScript)
- **What:** "Evacuate airport terminal". Helicopter flies to the nearest actor named `enter` and runs `PushActionEvacuate(APPEND, NULL)`.
- **Who:** assigned by `Mission/11.script` `OnSquadVehicleArrived` to vehicles that have Evacuate (phc, tvheli01), replacing Evacuate. The mission reacts to the `EActionEvacuate` action.
- **Trigger:** button, then click `s2` or `evac` (object/house/open house).
- **Setup:** icon/cursor `evacuatebuilding`; targets object|house|open house.
- **Callbacks:** `CheckTarget` — target named `s2`/`evac`; computes nearest `enter`; returns true even when none found (then flies to 0,0,0). `PushActions` — fly (no landing, heading 0) and evacuate with a null target.
- **Engine functions:** PushActionFlyTo*, PushActionEvacuate*, Game::GetActors, ActorList.*, Math::dist, Vector.Set, HasName; setup setters*.
- **OpenEmery:** run unchanged. `PushActionEvacuate` must accept a null target.

### `Game/Command/M14UseShears.script`
Objects: `M14UseShears` (CommandScript); file constant `NAME_SLICEABLE` = `waggon_fall`.
- **What:** "Use jaws of life" (Mission 14 variant). Cuts an enclosed person out of a vehicle: move to `TARGET_SHEARSDOOR`, turn, `PushActionUseEquipment(APPEND, Target, childID, 6.0)`. For the vehicle named `waggon_fall` the target is accepted but `PushActions` does nothing.
- **Who:** nobody — the assignment in `Mission/14.script` is commented out.
- **Setup:** icon/cursor `useshears`; targets vehicle; RESTRICT_NOTDESTROYED.
- **Callbacks:** `CheckPossible` — person with EQUIP_SHEARS and a car with an enclosed person exists. `CheckTarget` — not in a car; holds shears; vehicle has an enclosed person or is `waggon_fall`. `PushActions` — as above (passes `childID` through to UseEquipment).
- **Engine functions:** PushActionMove*, PushActionTurnTo*, PushActionUseEquipment, Actor.GetTargetPoint*, Vehicle.HasEnclosedPerson*, Game::ExistsCarWithEnclosedPerson*, GetEquipment, GetEnteredCarID*, HasName.
- **OpenEmery:** dead — never assigned.

### `Game/Command/M15LiftWithRope.script`
Objects: `M15LiftWithRope` (CommandScript)
- **What:** "Hoist up person" (Mission 15). LiftWithRope that also accepts injured persons inside the open house named `recover_house`.
- **Who:** assigned by `Mission/15.script` `OnSquadVehicleArrived` to vehicles with LiftWithRope (fgr_t), replacing it.
- **Setup:** cursor/icon `liftpersonrope`; targets person.
- **Callbacks:** as LiftWithRope; `CheckTarget` looks up `recover_house` via `Game::GetGameObjects` on every call and logs each call (`System::Log` "checktarget").
- **Engine functions:** as LiftWithRope plus Game::GetGameObjects, GameObjectList.*, System::Log.
- **OpenEmery:** run unchanged. Note: logs on every hover — the log sink must be cheap.

### `Game/Command/M16UseShears.script`
Objects: `M16UseShears` (CommandScript)
- **What:** "Use jaws of life" (Mission 16). Walk to `TARGET_EXTINGUISH` point of the object, turn, play the `usescissors` animation for 7 s (`PushActionInterruptAnim(APPEND, "usescissors", 7.0, true)`). No real equipment action: `Mission/16.script` reacts to the `EActionTurnTo` event on the sliceable objects (plays their `slice` animation, swaps OF_FLOTSAM for OF_PULLABLE) and vetoes other targets in `OnCheckCommand`.
- **Who:** assigned by `Mission/16.script` `OnSquadArrived` to persons with `useshears`, replacing it.
- **Setup:** targets object; RESTRICT_FLOTSAM (comment: a rarely used flag set only on the sliceable objects, for performance); icon/cursor `useshears`.
- **Callbacks:** `CheckPossible`/`CheckTarget` — person holding shears (target not self).
- **Engine functions:** PushActionMove*, PushActionTurnTo*, PushActionInterruptAnim*, Actor.GetTargetPoint*, GetEquipment.
- **OpenEmery:** run unchanged. Shows that a `RESTRICT_*` flag filters targets by object flag (`OF_FLOTSAM`) in the engine before CheckTarget (**likely**).

### `Game/Command/M18EnterStation.script`, `M18EvacuateStation.script`
Objects: `M18EnterStation`, `M18EvacuateStation` (CommandScript each)
- **What:** EnterStation: click actor `entrance` while outside trigger `inside_station` → walk to the nearest actor `enter`. EvacuateStation: click `entrance`/`wall`/`s1_roof01`/`s2_roof01`/`roof02` → fly to the target's `TARGET_ANY` point (the nearest-`heli` search result is overwritten) and evacuate with a null target.
- **Who:** nobody — `Mission/18.script` never assigns them; no label in command.xml.
- **Setup:** icon/cursor only; no valid targets set.
- **Engine functions:** Game::GetActors, ActorList.*, Game::IsInTrigger*, Math::dist, PushActionMove*, PushActionFlyTo*, PushActionEvacuate*, Actor.GetTargetPoint*.
- **OpenEmery:** dead — leftovers of an earlier Mission 18 design.

### `Game/Command/M19EnterPanelRoom.script`
Objects: `M19EnterPanelRoom` (CommandScript)
- **What:** "Enter console room". Click `room_roof` outside trigger `trigger_room_inside` → walk to nearest `trigger_room_enter`.
- **Who:** nobody — the assignment in `Mission/19.script` is commented out; M19EnterTunnel absorbed this logic.
- **OpenEmery:** broken and dead. `CheckTarget` has an unbalanced parenthesis in its `if` (a closing bracket after the first `HasName(...)`), a syntax error. It loads because CINT parses function bodies lazily; it would fail when `CheckTarget` reaches that line (our stub run returned before it).

### `Game/Command/M19EnterTunnel.script`
Objects: `M19EnterTunnel` (CommandScript)
- **What:** "Enter/drive into tunnel" (Mission 19). Person clicking `panel_area_top` outside `trigger_room_inside` → walk to nearest `trigger_room_enter`. Anyone clicking `s2` or `tunnel_top` outside `trigger_inside` → move to nearest `trigger_enter`. Always `PushActionMove(NEWLIST, pos, true)`.
- **Who:** assigned by `Mission/19.script` to arriving persons that have EnterHouse (EnterHouse removed) and to arriving vehicles that have MoveTo.
- **Setup:** icon/cursor `enterhouse`; no valid targets.
- **Engine functions:** Game::GetActors, ActorList.*, Game::IsInTrigger*, Math::dist, Vector.Set, Actor.GetName, HasName, System::Log, PushActionMove*.
- **OpenEmery:** run unchanged. Logs the target name on every `CheckTarget` (hover).

### `Game/Command/M4EnterStation.script`
Objects: `M4EnterStation` (CommandScript)
- **What:** "Enter/drive into hall" (Mission 4). Click `roof` or `arena` while outside trigger `inside` → move (flag true) to the nearest actor `enter`.
- **Who:** assigned by `Mission/4.script` to arriving persons and vehicles that have MoveTo.
- **Setup:** icon/cursor `enterhouse`.
- **Engine functions:** Game::GetActors, ActorList.*, Game::IsInTrigger*, Math::dist, Vector.Set, HasName, PushActionMove*.
- **OpenEmery:** run unchanged.
- **Notes:** M4/M11/M18/M19 share one copied "nearest named marker" loop.

### `Game/Command/move.script` (core)
Objects: `MoveTo` (CommandScript)
- **What:** "Move". The default order: walk/drive to the clicked point, into or out of buildings on the way.
- **Who:** 87 prototypes: every ground person and ground/water vehicle (not helicopters, which use FlyTo). Tutorial and missions 4/11/19 remove it or test for it (`RemoveCommand("MoveTo")`, `AssignCommand("MoveToField…")`).
- **Trigger:** right-click on the map with units selected (it is the active command by default, behaviour.md).
- **Setup:** targets floor | object | virtual | house | open house; no target highlighting; keeps selection. `SetActivationByLeftClick(true)` is commented out. No CheckPossible, no group, no priority.
- **Callbacks:**
  - CheckTarget: stores `mr = Commands::CheckMoveConditions(Caller, Target, childID)` in the object's member; false if `mr.Mode == MOVE_ABORT`. No validity checks at all: the engine function decides everything (reachability, house entry/exit, whether a DLK/BKF must pack up).
  - PushActions (reads the stored `mr`): by `mr.Mode`: `MOVE_TO_POSITION` → a person with a connected hose (`GetFirehoseID() > 0`) gets `PushActionMoveWithHose(NEWLIST, mr.Target)` and the function returns; otherwise `PushActionMove(NEWLIST, mr.Target, true)`. `MOVE_INTO_HOUSE` → move to `mr.Intermediate1`, `PushActionEnterHouse(&mr.EnterHouse)`, move to `mr.Target`. `MOVE_HOUSE_TO_HOUSE` → move to `Intermediate1`, `PushActionLeaveHouse(&mr.LeaveHouse)`, move to `Intermediate2`, enter `mr.EnterHouse`, move to `Target`. `MOVE_HOUSE_TO_POSITION` → move to `Intermediate1`, leave house, move to `Target`. All moves pass `true` as third argument (meaning **unknown**; maybe "run"/"use road graph"). Then, for vehicles with the floodlight on, `PushActionLightOn(ACTION_INSERT, false)` (switch it off before driving). Then, if `mr.UnInstall`: BKF → insert `PushActionDeinstall`; DLK → insert Deinstall then insert BasketDown (so the queue runs BasketDown, Deinstall, …, **likely** since INSERT puts at the front).
- **Engine functions:** Movement: `Commands::CheckMoveConditions*`, `PushActionMove*` (Vector + bool overload), `PushActionMoveWithHose`, `PushActionEnterHouse*`, `PushActionLeaveHouse*`; Vehicles: `GetVehicleType*`, `IsLightOn*`, `PushActionLightOn*`, `PushActionDeinstall*`, `PushActionBasketDown*`; Fire/equipment: `GetFirehoseID`.
- **OpenEmery:** run unchanged; `Commands::CheckMoveConditions` and the `MoveResult` struct (Mode, Target, Intermediate1/2, UnInstall, BasketDown, EnterHouse, LeaveHouse) are the engine core of moving. **BFERF:** replaced.
- **Notes:** dead path: the `mr.BasketDown`-only branch sits inside `if (mr.UnInstall)`, so a basket-down without uninstall is never queued. Member `mr` carries state from CheckTarget to PushActions: the engine must call PushActions for a caller right after its own CheckTarget (protocol, below). With a hose, house entry/exit modes do not use MoveWithHose.

### `Game/Command/Negotiate.script`
Objects: `Negotiate` (CommandScript)
- **What:** "Negotiate". Profiler talks to a gangster or a panicking civilian, or uses the megaphone on a house flagged OF_USABLE_WITH_MEGAPHONE: move (`TARGET_MEGAPHONE_DISTANCE` for houses, `TARGET_FOLLOW` for persons), turn, `PushActionNegotiate`.
- **Who:** profiler (3 levels), robot.
- **Trigger:** button; `SetSelfClickActivation(true)` (clicking the button activates the command cursor instead of executing, **likely**).
- **Setup:** targets person|open house; PossibleCallers person; PossibleExists CPE_NONIJURED_PERSON|CPE_USABLE_WM_OBJECTS; Priority 700; SelfClickActivation.
- **Callbacks:** `CheckTarget` — not self; open house with megaphone flag; or uninjured person that is ROLE_GANGSTER, or ROLE_CIVILIAN with behaviour BEHAVIOUR_CIVILIAN_PANIC. `PushActions` — as above.
- **Engine functions:** Movement: PushActionMove*, PushActionTurnTo*; Police: PushActionNegotiate*; Persons: GetRole, GetBehaviour*, IsInjured; Objects: IsFlagSet; setup: SetSelfClickActivation, SetPossibleExists, others*.
- **OpenEmery:** run unchanged.

### `Game/Command/pickup.script` (core)
Objects: `PickUp` (CommandScript)
- **What:** "Pick up" (`Pickup` in command.xml). Pick up an installed roadblock (police) or jump pad / dead animal (firefighters); the motorboat (FMB) picks up flotsam or drowning people; the bulldozer (FGRR RL) picks up objects with its bucket.
- **Who:** policemen, shooter (+upgraded), firefighternorm (+tut, upgrades), abc/mask *_upgraded2, paramedic_single (+tut, upgrades), fmb (+anim, super), fgr_rb_dozer, fgr_rb_super, fgrrrl_super; robot.
- **Trigger:** command bar, then click target.
- **Setup:** icon/cursor `liftwithcrane`; targets object | person | vehicle (vehicle "for the motorboat" per comment); `SetRestrictions2(RESTRICT2_CANBEPICKEDUP)`; group `CGROUP_PICKUP`, leader (partner Drop); equipment `EQUIP_NONE`.
- **Callbacks:**
  - CheckGroupVisibility: vehicles: RL only when not carrying, other vehicles always; persons when not carrying.
  - CheckPossible: FMB → free transport slot and (`ExistsNormalObjectWithFlagSet(OF_FLOTSAM)` or `ExistsDrowningPerson`); RL → not carrying and `ExistsNormalObjectWithFlagSet(OF_CARRYABLE_BY_BULLDOZER)`; persons with a linked person (`GetArrestedID != -1`) → false; carrying anything → false; `HasCommand("GetRoadBlock")` → `ExistsInstalledRoadblock`; `HasCommand("Extinguish")` → `ExistsInstalledJumppad` or `ExistsPickableAnimal`; otherwise false.
  - CheckTarget (in order): caller valid and not equipped, target valid, not self. RL: carries nothing and target has `OF_CARRYABLE_BY_BULLDOZER` → true. FMB: free transport needed; flotsam object or drowning person → true. Other callers: vehicle targets rejected. Then: not carrying; a jump pad with any action running is rejected; a jump pad or roadblock object (not a person/vehicle) → true; a person with `OF_PULLABLE` that is a dead animal → true.
  - PushActions: FMB → move `TARGET_FOLLOW`, turn, `PushActionPickUp`. Others → move to `GetTargetPoint(Caller, TARGET_ANY)`, turn; RL with bucket up → `PushActionMoveBucket(target, false)` (lower) before and `(target, true)` (raise) after `PushActionPickUp`.
- **Engine functions:** Objects: `PushActionPickUp*`, `IsCarryingAnything`, `GetCarriedObjects*`, `IsFlagSet`, `IsJumppad*`, `IsRoadblock*`, `HasAnyAction*`, `HasCommand`, `IsEquipped`, `GetObjectType`; Game: `ExistsNormalObjectWithFlagSet*`, `ExistsDrowningPerson`, `ExistsInstalledRoadblock*`, `ExistsInstalledJumppad*`, `ExistsPickableAnimal*`; Persons: `GetArrestedID*`, `IsDead`, `GetRole`, `IsDrowning`; Vehicles: `GetVehicleType*`, `GetFreeTransports*`, `IsBucketUp*`, `PushActionMoveBucket*`; Movement: `PushActionMove*`, `PushActionTurnTo*`, `Actor.GetTargetPoint*`.
- **OpenEmery:** run unchanged. **BFERF:** replaced (and pickup2.script added).
- **Notes:** paramedic_single has neither `GetRoadBlock` nor `Extinguish`, so CheckPossible is always false for it: PickUp is listed on its prototype but never usable (only Drop is). `Vehicle v(Caller)` is built for person callers too.

### `Game/Command/planate.script`
Objects: `Planate` (CommandScript)
- **What:** "Level". Bulldozer flattens/clears an object (rubble) with its bucket.
- **Who:** fgr_rb_dozer, fgr_rb_super, fgrrrl_super.
- **Trigger:** command bar, then click target.
- **Setup:** targets object | person | vehicle; `RESTRICT_BULLDOZABLE`.
- **Callbacks:** CheckTarget: caller not equipped, not self, caller is a `VT_THW_FGRR_RL` carrying nothing, target valid object. PushActions: move to `GetTargetPoint(TARGET_ANY)`, turn, lower bucket if up, `PushActionPlanate`, raise bucket.
- **Engine functions:** Vehicles: `GetVehicleType*`, `IsBucketUp*`, `PushActionMoveBucket*`, `PushActionPlanate*`; Objects: `GetCarriedObjects*`, `IsEquipped`, list `GetNumObjects`; Movement: `PushActionMove*`, `PushActionTurnTo*`, `GetTargetPoint*`.
- **OpenEmery:** run unchanged. **BFERF:** kept.

### `Game/Command/Pull.script`
Objects: `Pull` (CommandScript)
- **What:** "Pull object away". Firefighter walks to the object surface and drags it: `PushActionMove(NEWLIST, Target, TARGET_OBJECTSURFACE)`, `PushActionPull(APPEND, Target)`.
- **Who:** all firefighters (norm/mask/abc, all levels, tutorial), robot. Mission 16 turns sliced objects pullable.
- **Trigger:** button, then click an object.
- **Setup:** icon/cursor `liftwithcrane` (reused crane icon); targets object; RESTRICT_PULLABLE; GroupID CGROUP_PULLING, GroupLeader; PossibleCallers person; PossibleExists CPE_OBJECTS_PULLABLE.
- **Callbacks:** `CheckGroupVisibility` — not pulling. `CheckPossible` — not equipped, not pulling/carrying/linked/in car. `CheckTarget` — same plus target valid, not self, not carried. `PushActions` — move, pull.
- **Engine functions:** PushActionMove*, PushActionPull*, IsEquipped, IsPulling*, IsCarried, IsCarryingPerson, IsLinkedWithPerson*, GetEnteredCarID*; setup setters*.
- **OpenEmery:** run unchanged. BFERF keeps it (25 protos).
- **Notes:** `StopPull` is the other member of `CGROUP_PULLING`.

### `Game/Command/putincar.script` (core)
Objects: `PutInCar` (CommandScript)
- **What:** "Move person into vehicle". Put a linked (arrested) suspect into a police vehicle, or a carried casualty into an ITW; both into a TransEvac.
- **Who:** paramedic team (+upgrades, "injured" variants), all firefighter persons, all policemen, shooter (+upgraded); robot.
- **Trigger:** command bar, then click a vehicle.
- **Setup:** icon/cursor `putintocar`; targets vehicle. No priority, no restrictions.
- **Callbacks:**
  - CheckPossible: person that is linked with a person or carrying one.
  - CheckTarget (in order): valid vehicle target, person caller; vehicle not `VT_NOSQUAD` and with ≥ 1 free transport slot; not destroyed; caller not in a car, not contaminated; default door = rear; a linked person who is contaminated → reject. Allowed combinations: carrying → ITW; linked and (has `UseRoadBlock` or `Aim`, i.e. police/SEK) → STW, MTW, SW, GTW, or PHC on the ground; TransEvac with carrying or linked. Door: passenger door for SW, ITW, TransEvac, MTW; rear door otherwise. Stored in member `targetPoint`.
  - PushActions (in order): if carrying an unclassified casualty and the vehicle is ITW/RTW/RHC → ticker `ALLM_CLASSIFY_FIRST`, return. Otherwise `TargetPos = Target->GetTargetPoint(Caller, targetPoint)` → `PushActionMove(NEWLIST, TargetPos)` → `PushActionTurnTo(APPEND, Target)` → `PushActionPutInCar(APPEND, Target)`.
- **Engine functions:** Persons/police: `IsLinkedWithPerson*`, `IsCarryingPerson`, `GetArrested*`, `GetCarried`, `IsClassified`, `IsContaminated`, `GetEnteredCarID*`, `PushActionPutInCar*`; Vehicles: `GetVehicleType*`, `GetFreeTransports*`, `IsDestroyed`, `IsOnGround*`; Objects: `HasCommand`; Movement: `PushActionMove*`, `PushActionTurnTo*`, `Actor.GetTargetPoint*`; UI: `ShowMessageTickerTextForSinglePlayer*`.
- **Reads:** text key `ALLM_CLASSIFY_FIRST`.
- **OpenEmery:** run unchanged. **BFERF:** replaced.
- **Notes:** a comment says the vehicle should be followed if it moves, but the script moves to a fixed point computed once. RTW/RHC are not accepted here: casualties go into those through EnterCar (the team gets in with the stretcher).

### `Game/Command/Redirect.script`
Objects: `Redirect` (CommandScript)
- **What:** "Redirect vehicles". Policeman starts directing traffic: `PushActionRedirect(NEWLIST)`.
- **Who:** policemen (6), robot.
- **Trigger:** button; self-command.
- **Setup:** targets person; RESTRICT_SELFEXECUTE.
- **Callbacks:** `CheckPossible`/`CheckTarget` — person unequipped or holding EQUIP_REDIRECTSIGN, not linked, not in car (target self).
- **Engine functions:** PushActionRedirect*, IsEquipped, GetEquipment, IsLinkedWithPerson*, GetEnteredCarID*.
- **OpenEmery:** run unchanged. **BFERF replaces this file.**

### `Game/Command/ReleaseArrested.script`
Objects: `ReleaseArrested` (CommandScript)
- **What:** "Release person". Let go of the person currently led/arrested: `PushActionRelease(NEWLIST)`.
- **Who:** firefighters (all), policemen (all), shooter (all), robot (20).
- **Trigger:** button; double-clickable; target may be the caller or the linked person.
- **Setup:** targets person; DoubleClickable; GroupID CGROUP_ARREST (shares the slot with Arrest/DriveAwayPerson); DeselectCaller(false); Priority 600.
- **Callbacks:** `CheckGroupVisibility` — caller is linked with a person. `CheckTarget` — `Person.GetArrested()` valid, caller not in a car, target is caller or that arrested person. `PushActions` — release.
- **Engine functions:** Police: Person.GetArrested*, PushActionRelease*; Persons: IsLinkedWithPerson*, GetEnteredCarID*; setup setters*.
- **OpenEmery:** run unchanged. BFERF keeps it (37 protos).

### `Game/Command/RemoveEquipment.script`
Objects: `RemoveEquipment` (CommandScript)
- **What:** "Put down equipment". `PushActionRemoveEquipment(NEWLIST)`.
- **Who:** firefighters, policemen, shooters (all levels), robot (20).
- **Trigger:** button; self-command; double-clickable (likely the right-click-on-self default while holding equipment).
- **Setup:** icon/cursor `drop`; targets person; DoubleClickable; RESTRICT_SELFEXECUTE; NeedsConnectedHose(CFN_FAIL); DeselectCaller(false); Priority 600.
- **Callbacks:** `CheckPossible` — person holds something other than EQUIP_NONE, not the redirect sign, and not a pistol when the unit has HolsterWeapon enabled. `CheckTarget` — same, target self, no connected hose, not in a car.
- **Engine functions:** Equipment: GetEquipment, GetFirehoseID, PushActionRemoveEquipment; Objects: GameObject.IsCommandEnabled, GetObjectType; Persons: GetEnteredCarID*; setup setters*.
- **OpenEmery:** run unchanged. **BFERF replaces this file.**

### `Game/Command/removefirehose.script`
Objects: `RemoveFirehose` (CommandScript)
- **What:** "Disconnect hose". The firefighter walks back (dragging the hose) to the hydrant or GTF connector and disconnects.
- **Who:** firefighters mask and norm variants; robot.
- **Trigger:** command on self, or click the hydrant/vehicle the hose is on.
- **Setup:** targets person | vehicle | object; group `CGROUP_FIREHOSE` (not leader); `SetRestrictions2(RESTRICT2_ISHYDRANTORSELF)`; priority 1000.
- **Callbacks:** CheckGroupVisibility: person with `GetFirehoseID() != 0`. CheckTarget: hose equipped and connected; target self → true; hydrant in use with the same hose ID → true; vehicle with `IsUsingConnector(Caller)` → true. PushActions: `GetHydrant()` (the object the hose is on); target point `TARGET_FIREHOSE_HOOKUP` for a hydrant or `GetUsedConnectorPosition` for a vehicle; `PushActionMoveWithHose(NEWLIST, pos)`, `PushActionUseEquipment(APPEND, &hydrant, childID, 10)`.
- **Engine functions:** Fire/equipment: `GetFirehoseID`, `GetHydrant`, `IsHydrant`, `IsHydrantInUse`, `Vehicle.IsUsingConnector`, `GetUsedConnectorPosition`, `PushActionMoveWithHose`, `PushActionUseEquipment`, `GetEquipment`; Movement: `Actor.GetTargetPoint*`.
- **OpenEmery:** run unchanged. **BFERF:** replaced.
- **Notes:** `GetHydrant()` returns a `GameObject` by value; `Vehicle v(&hydrant)` builds a vehicle from its address. Disconnecting is a `UseEquipment` on the hydrant, like connecting.

### `Game/Command/repair.script`
Objects: `Repair` (CommandScript)
- **What:** "Repair vehicle". Engineer repairs a damaged squad vehicle.
- **Who:** engineer (+tut, upgrades); robot. EnterCar uses `HasCommand("Repair")` to recognise engineers; mission 9 tests for it.
- **Trigger:** command bar or automatic right-click on a damaged vehicle (self-click activation).
- **Setup:** targets vehicle; callers persons; exists `CPE_REPAIRABLE_CAR` (old CheckPossible commented out); priority 600; self-click activation.
- **Callbacks:** CheckTarget: not self; vehicle valid, airborne helicopters rejected; not a civil car and energy strictly between 10 % and 100 % of max. PushActions: move `TARGET_ANY`, turn, `PushActionRepair`.
- **Engine functions:** Vehicles: `PushActionRepair*`, `IsCivilCar*`, `GetEnergy`, `GetMaxEnergy`, `GetVehicleType*`, `IsOnGround*`; Movement: `PushActionMove*`, `PushActionTurnTo*`.
- **OpenEmery:** run unchanged. **BFERF:** kept.
- **Notes:** a vehicle at ≤ 10 % energy counts as wrecked (same threshold in EnterCar, AttachFireHose, LoadUp).

### `Game/Command/ScoutHouse.script`
Objects: `ScoutHouse` (CommandScript)
- **What:** "Scout building". Scout walks to a point 500 units in front of the house entrance, turns to the house (1.0), and scouts it: `PushActionScoutHouse`.
- **Who:** scout (3 levels).
- **Trigger:** button with `SetSelfClickActivation(true)`, then click a house.
- **Setup:** targets ACTOR_OPEN_HOUSE; PossibleCallers person; PossibleExists CPE_ACCESSIBLE_HOUSE; Priority 600; SelfClickActivation.
- **Callbacks:** `CheckTarget` — person, open house, no hose, not in car, door not open, not already inside that house. `PushActions` — move, turn, scout.
- **Engine functions:** OpenHouse.GetEntrancePosition* (with distance), IsOpen*, PushActionMove*, PushActionTurnTo*, PushActionScoutHouse*, GetFirehoseID, GetEnteredCarID*, GetEnteredHouseID*.
- **OpenEmery:** run unchanged.

### `Game/Command/SearchLightOff.script`
Objects: `SearchLightOff` (CommandScript)
- **What:** "Searchlight off" (`SearchLightOFF` in command.xml). Turns a helicopter's searchlight off.
- **Who:** phc (police helicopter), tvheli01 (TV helicopter).
- **Trigger:** command button on self; double-click.
- **Setup:** icon/cursor `lightoff`; targets vehicle; double-clickable; group `CGROUP_SEARCHLIGHT` (not leader); `RESTRICT_SELFEXECUTE`; keeps caller selected; priority 200.
- **Callbacks:** CheckGroupVisibility: caller is a vehicle with searchlight on. CheckTarget: target is the caller itself and its light is on. PushActions: `EnableSpecialLights(false)` directly (no action queued).
- **Engine functions:** Vehicles: `Vehicle.IsSearchlightOn*`; Objects/state: `GameObject.EnableSpecialLights*`.
- **OpenEmery:** run unchanged. **BFERF:** kept.
- **Notes:** state change happens immediately in PushActions, not through an action. Pair with SearchLightOn (same group, On is leader).

### `Game/Command/SearchLightOn.script`
Objects: `SearchLightOn` (CommandScript)
- **What:** "Searchlight on". Turns the searchlight on, only while airborne.
- **Who:** phc, tvheli01.
- **Trigger:** command button on self; double-click.
- **Setup:** as SearchLightOff but icon `lighton`, group leader of `CGROUP_SEARCHLIGHT`.
- **Callbacks:** CheckGroupVisibility: light is off. CheckPossible: light off and not on ground. CheckTarget: self, light off, not on ground. PushActions: `EnableSpecialLights(true)`.
- **Engine functions:** Vehicles: `IsSearchlightOn*`, `IsOnGround*`; Objects: `EnableSpecialLights*`.
- **OpenEmery:** run unchanged. **BFERF:** kept.

### `Game/Command/SendDog.script`
Objects: `SendDog` (CommandScript)
- **What:** "Command dog to search". The dog handler, who is linked to the dog, releases it and the dog starts searching (for buried/hidden people).
- **Who:** leaderrescuedog (+ upgraded variants).
- **Trigger:** command bar, then click the handler or the dog.
- **Setup:** targets person; group `CGROUP_DOG`, leader (the other member is CallDog); priority 300.
- **Callbacks:** CheckGroupVisibility: caller is a person linked with a person (the dog). CheckTarget: the "arrested"/linked person (`GetArrested`, i.e. the dog on the leash) exists, handler not in a vehicle, the dog has a `bark` animation, and target is the handler or the dog. PushActions: handler: release (new list), switch anim `senddog`, wait 2 s, switch anim `Idle`; dog: `PushActionDogSearch` (new list).
- **Engine functions:** Persons: `Person.GetArrested*`, `GetEnteredCarID*`, `IsLinkedWithPerson*`; Movement/actions: `PushActionRelease*`, `PushActionSwitchAnim*`, `PushActionWait*`, `PushActionDogSearch*`; Objects: `GameObject.HasAnimation*`.
- **OpenEmery:** run unchanged. **BFERF:** kept.
- **Notes:** **confirmed** that the dog is handled as a person "linked" to the handler through the same mechanism as an arrested suspect (`GetArrested`). A dog is recognised by having a `bark` animation (EmptyCar uses the same test).

### `Game/Command/SendPeople.script`
Objects: `SendPeople` (CommandScript)
- **What:** "Send person away". Police clears civilians from an area: civilians within a radius of the clicked point walk away.
- **Who:** all policemen, firefighters *_upgraded2 (abc, mask, norm).
- **Trigger:** command bar, then click on ground/object.
- **Setup:** targets floor | object; no target highlighting.
- **Callbacks:** CheckPossible: person, no equipment or redirect sign, not linked, not in a vehicle. CheckTarget: not self; `Commands::CheckMoveConditions` must not abort (the point must be reachable); same caller tests; `IsCommandInRange(800)`. PushActions: `PushActionSendPeople(new list, 250, GetCommandPos())` (radius 250 **likely**).
- **Engine functions:** Movement: `Commands::CheckMoveConditions*`, `Game::GetCommandPos*`, `GameObject.IsCommandInRange*`; Police: `PushActionSendPeople*`; Equipment: `GetEquipment`, `IsEquipped`; Persons: `GetEnteredCarID*`, `IsLinkedWithPerson*`.
- **OpenEmery:** run unchanged. **BFERF:** kept.
- **Notes:** `IsCommandInRange(800)` is a distance limit between unit and click point (**likely**).

### `Game/Command/ShipAnchor.script`
Objects: `ShipAnchor` (CommandScript)
- **What:** "Moor motorboat". The motorboat drives to a landing stage near the click, unloads everyone and drops what it carries.
- **Who:** fmb, fmb_anim, fmb_super (motorboat).
- **Trigger:** command bar, then click on shore/landing area.
- **Setup:** no target highlighting; no SetValidTargets (engine default, **unknown** which).
- **Callbacks:** CheckPossible: vehicle and a free landing stage of either kind exists. CheckTarget: rejects clicks on vehicles/persons; target position = command pos; must be a valid object or a non-water point, and `FindLandingStageFMB(pos, 0.7)` must succeed (it rewrites the position to a point in the water). PushActions: move to that position (new list), `PushActionEmptyBoat`, `PushActionDrop`.
- **Engine functions:** Vehicles: `Game::ExistsFreeLandingStage*`, `Vehicle.FindLandingStageFMB*`, `PushActionEmptyBoat*`; Movement: `PushActionMove*`, `Game::GetCommandPos*`, `Game::IsWater*`; Equipment/objects: `PushActionDrop*`.
- **OpenEmery:** run unchanged. **BFERF:** kept (0 BFERF prototypes list it; base fmb prototypes do).

### `Game/Command/ShipDropWater.script`
Objects: `ShipDropWater` (CommandScript)
- **What:** "Launch motorboat into water". The boat trailer (TFMB) drives to a slipway and puts the boat into the water.
- **Who:** tfmb.
- **Trigger:** command bar, then click self or water.
- **Setup:** targets vehicle | floor; group `CGROUP_SHIPDROP`, leader (partner ShipUpWater).
- **Callbacks:** CheckGroupVisibility: trailer carries a boat (`HasBoatUploaded`). CheckPossible: a free TFMB landing stage exists. CheckTarget: target is self, or an invalid target (floor) on water; boat loaded; `FindLandingStage(true, pos, -0.7)` returns a landing point ID ≥ 0, stored in a member. PushActions: move to that landing point (`PushActionMove(new, id, TARGET_UNLOAD_TFMB)`), then `PushActionUnload(append, id)`.
- **Engine functions:** Vehicles: `HasBoatUploaded*`, `FindLandingStage*`, `Game::ExistsFreeLandingStage*`, `PushActionUnload*`; Movement: `PushActionMove*` (point-ID overload), `GetCommandPos*`, `IsWater*`.
- **OpenEmery:** run unchanged. **BFERF:** kept.
- **Notes:** a floor click arrives as a non-null `Target` that is not valid (**likely**, from the `!Target->IsValid() && IsWater` test).

### `Game/Command/ShipUpWater.script`
Objects: `ShipUpWater` (CommandScript)
- **What:** "Load motorboat". Boat back onto the trailer; works from either side (select trailer and click boat, or select boat and click trailer).
- **Who:** fmb (+anim, super), tfmb.
- **Trigger:** command bar, then click the other vehicle.
- **Setup:** targets vehicle; group `CGROUP_SHIPDROP` (not leader).
- **Callbacks:** CheckGroupVisibility: TFMB without boat, or any FMB. CheckPossible: TFMB needs a free FMB to exist, FMB needs a free TFMB. CheckTarget: click must be on water (for the trailer case), partner of the right type, not destroyed, trailer empty, boat has no passengers/transported people, and the boat must be inside a landing stage (`IsInLandingStage(true, pos, -0.7)` ≥ 0); remembers point ID and whether roles are swapped. PushActions: the trailer (caller or target) moves to the point (`TARGET_UNLOAD_TFMB`) and `PushActionLoadUp(boat)`.
- **Engine functions:** Vehicles: `GetVehicleType*`, `HasBoatUploaded*`, `IsInLandingStage*`, `GetNumPassengers*`, `GetNumTransported*`, `IsDestroyed`, `Game::ExistsFreeFMB*`, `ExistsFreeTFMB*`, `PushActionLoadUp*`; Movement: `PushActionMove*`, `GetCommandPos*`, `IsWater*`; Objects: `GetCarriedObjects*`, `GameObjectList.GetNumObjects`.
- **OpenEmery:** run unchanged. **BFERF:** kept.
- **Notes:** in the swapped case the script pushes actions on the *target* vehicle, not on the caller (commands may order other units). In the FMB case the water check on the click is skipped.

### `Game/Command/Shoot.script`
Objects: `Shoot` (CommandScript)
- **What:** "Fire". SEK officer with pistol or rifle shoots at a person, vehicle or object.
- **Who:** shooter (+upgraded); robot. Mission 6 assigns it at run time (`AssignCommand("Shoot")`); mission 18 tests for it.
- **Trigger:** command bar, then click target.
- **Setup:** targets person | vehicle | object; restrictions shootable, not destroyed, not injured; priority 700.
- **Callbacks:** CheckPossible: person, not linked, not in a car, equipment pistol or rifle. CheckTarget: resets priority to 700; caller tests; if the target is a vehicle that is not a civil car, priority −700 (so shooting own vehicles is never the preferred command); airborne helicopters (PHC, RHC, FGRT_BH) rejected; equipment pistol or rifle. PushActions: turn to target, shoot.
- **Engine functions:** Police: `PushActionShoot*`; Movement: `PushActionTurnTo*`; Equipment: `GetEquipment`; Vehicles: `GetVehicleType*`, `IsCivilCar*`, `IsOnGround*`; Persons: `GetEnteredCarID*`, `IsLinkedWithPerson*`.
- **OpenEmery:** run unchanged. **BFERF:** replaced.
- **Notes:** bug: CheckPossible has no return on the "wrong equipment" path (falls off the end; CINT returns 0/false **likely**). Shows that `SetPriority` called from inside CheckTarget is honoured per target.

### `Game/Command/stop.script`
Objects: `Stop` (CommandScript)
- **What:** "Cancel action". A policeman stops redirecting traffic or halting civilians.
- **Who:** all policemen.
- **Trigger:** command on self.
- **Setup:** self-execute; keeps selection. No SetValidTargets.
- **Callbacks:** CheckPossible: current action is `EActionRedirect` or `EActionHalt`. CheckTarget: target self and `CanStopAction()`. PushActions: `PushActionTag(NEWLIST, "stopped")` (a new action list containing only a tag replaces the running action).
- **Engine functions:** Objects: `IsCurrentAction*`, `CanStopAction*`, `PushActionTag*`.
- **OpenEmery:** run unchanged. **BFERF:** kept.
- **Notes:** again engine action class names as strings. A tag action as "do nothing" idiom.

### `Game/Command/StopPull.script`
Objects: `StopPull` (CommandScript)
- **What:** "Drop object". Stop pulling/dragging an object.
- **Who:** all firefighter persons (abc, mask, norm, tut, upgrades).
- **Trigger:** command on self; double-click.
- **Setup:** icon/cursor `drop`; targets person; double-clickable; group `CGROUP_PULLING` (not leader; leader is Pull); self-execute; keeps selection; callers persons; priority 600.
- **Callbacks:** CheckGroupVisibility: `IsPulling` (validity check commented out). CheckTarget: person, pulling, target is self. PushActions: `PushActionStopPulling`.
- **Engine functions:** Objects: `GameObject.IsPulling*`, `PushActionStopPulling*`.
- **OpenEmery:** run unchanged. **BFERF:** kept.

### `Game/Command/StopUseCannon.script`
Objects: `StopUseCannon` (CommandScript)
- **What:** "Stop water cannon". A firefighter in the DLK (turntable ladder) basket stops using its cannon.
- **Who:** all firefighter persons.
- **Trigger:** command on self; double-click.
- **Setup:** targets person; double-clickable; self-execute; keeps selection; callers persons. No group, no priority.
- **Callbacks:** CheckPossible and CheckTarget: `Person.CanStopUseDLKCannon` (target must be self). PushActions: `PushActionStopUseCannon`.
- **Engine functions:** Fire/vehicles: `Person.CanStopUseDLKCannon*`, `PushActionStopUseCannon*`.
- **OpenEmery:** run unchanged. **BFERF:** kept.

### `Game/Command/Throw.script`
Objects: `Throw` (CommandScript)
- **What:** "Throw stun grenade" at a point.
- **Who:** shooter (+upgraded). Tutorial removes it at one step.
- **Trigger:** command bar or automatic right-click while holding a grenade (self-click activation, see protocol).
- **Setup:** targets floor | object | virtual | house | open house; keeps selection; `SetSelfClickActivation(true)`; no highlighting; priority 600.
- **Callbacks:** CheckPossible: person with `EQUIP_FLASHGRENADE`. CheckTarget: same, not self, not in a car. PushActions: if `Person.GetThrowPosition(pos)` finds a throwing spot, move there and turn to the click; else just turn; then `PushActionThrow(click pos)`.
- **Engine functions:** Police: `PushActionThrow*`, `Person.GetThrowPosition*`; Movement: `PushActionMove*`, `PushActionTurnTo*`, `GetCommandPos*`; Equipment: `GetEquipment`.
- **OpenEmery:** run unchanged. **BFERF:** replaced.

### `Game/Command/TutorialCommands.script`
Objects: `MoveToFieldFire`, `MoveToFieldSmoke`, `MoveToFieldDummy`, `MoveToFieldHouse`,
`TutThrow` (all CommandScript)
- **What:** restricted replacements of "move" and "throw" used only by the tutorial, so the
  player can only send a unit onto a tutorial target marker. `MoveToFieldX` accepts only a
  target object named `field_fire` / `field_smoke` / `field_dummy` / `field_house`, remembers its
  position and pushes a move there. `TutThrow` throws the flash grenade only at the object named
  `field_grenade`.
- **Who:** 0 prototypes. Assigned at run time by `Game/Mission/tutorial.script`
  (`RemoveCommand("MoveTo")` + `AssignCommand("MoveToField...")` + `EnableCommand(..., true)` on
  the RW, RTW, the firefighter with breathing apparatus, the marksman and the sniper; `TutThrow`
  replaces `Throw` on the marksman). **Confirmed.**
- **Trigger:** command on a map object (the tutorial's blinking target fields); whether it is
  the right-click default after `MoveTo` is removed is **unknown** (no self-click/left-click
  flags set).
- **Setup:** `MoveToField*`: only `SetCursor("moveto")`, `SetIcon("moveto")` (no valid-targets
  restriction, so the default applies). `TutThrow`: `SetValidTargets(ACTOR_OBJECT)`,
  `SetHighlightingEnabled(false)`, `SetRestrictions(RESTRICT_FLOTSAM)`, `SetDeselectCaller(false)`,
  cursor/icon `throw`.
- **Callbacks:** `MoveToField*`: `CheckTarget` = valid target with that name (stores
  `GetPosition` in a member), `PushActions` = `PushActionMove(ACTION_NEWLIST, pos[, true])`
  (fire/smoke/dummy pass `true` as 3rd argument; house does not). `MoveToFieldHouse` moves the
  target 120 units in −y if the caller has command `aimend` (sharpshooter), and switches the
  `field_house` object to no-collision (`SetTraceAccuracy_NoCollision`,
  `PHYSIC_COLLISION_NOTRACELINE`). `TutThrow`: `CheckPossible` = person with equipment
  `EQUIP_FLASHGRENADE`; `CheckTarget` = also not in a car, not itself, target named
  `field_grenade`; `PushActions` = move to `GetThrowPosition` (if one exists) then turn to and
  `PushActionThrow` at `Game::GetCommandPos()`.
- **Engine functions:** Movement: `PushActionMove*`, `PushActionTurnTo*`,
  `SetTraceAccuracy_NoCollision*`, `SetCollisionMode*`; Persons: `GetEnteredCarID*`,
  `GetThrowPosition*`; Equipment: `GetEquipment`, `PushActionThrow*`; Objects: `HasName`,
  `HasCommand`, `GetID`, `GetType`, `Game::GetGameObjects`; Game: `GetCommandPos*`; UI:
  `SetCursor`, `SetIcon`, `SetHighlightingEnabled`, `SetDeselectCaller`, `SetRestrictions`,
  `SetValidTargets`; `System::Log`.
- **OpenEmery:** run unchanged (needed for the tutorial).
- **Notes:** `MoveToFieldHouse` logs a `Vector` as `%d` after casting to int — harmless.

### `Game/Command/UnfastenPerson.script`
Objects: `UnfastenPerson` (CommandScript)
- **What:** "Set person down". The rescue helicopter with a winch (FGR_T / "BH") sets down a person hanging on its stretcher.
- **Who:** fgr_t.
- **Trigger:** command on self.
- **Setup:** targets vehicle; self-execute.
- **Callbacks:** CheckPossible/CheckTarget: vehicle on ground and `HasTransportOnStretcher`; target self. PushActions: `PushActionUnfastenPerson`.
- **Engine functions:** Vehicles: `IsOnGround*`, `HasTransportOnStretcher*`, `PushActionUnfastenPerson*`.
- **OpenEmery:** run unchanged. **BFERF:** kept.

### `Game/Command/Unload.script`
Objects: `Unload` (CommandScript)
- **What:** "Unload object". A crane truck (ASF) sets down what it carries.
- **Who:** asf, asf2.
- **Trigger:** command on self; double-click.
- **Setup:** icon/cursor `drop`; targets vehicle; double-clickable; self-execute; priority −10.
- **Callbacks:** CheckPossible: vehicle carrying something; for every carried object, `GetTargetPoint(obj, TARGET_UNLOAD)` gives a set-down point and `Vehicle.CheckUnloadPossible(obj, point)` must pass. CheckTarget: same test, target self. PushActions: `PushActionUnload` (no point argument).
- **Engine functions:** Vehicles: `CheckUnloadPossible*`, `PushActionUnload*`; Objects: `IsCarryingAnything`, `GetCarriedObjects*`, `Actor.GetTargetPoint*`, list `GetNumObjects`, `GetObject`.
- **OpenEmery:** run unchanged. **BFERF:** replaced.

### `Game/Command/unloadperson.script` (core)
Objects: `UnloadPerson` (CommandScript)
- **What:** "Deposit person". Put down the carried person on the ground.
- **Who:** divers, all firefighter persons, paramedic team (+"injured" variants); robot.
- **Trigger:** command on self or on the carried person; double-click.
- **Setup:** targets person; double-clickable; group `CGROUP_CARRY_PERSON` (not leader; Lift is leader); priority 500. No self-execute restriction.
- **Callbacks:**
  - CheckGroupVisibility: person carrying a person.
  - CheckTarget (in order): caller and target valid; caller valid person, carried person (`GetCarried`) valid, caller not in a vehicle; not inside water (a diver cannot drop someone while swimming); target is the caller or the carried person.
  - PushActions: `PushActionUnloadPerson(NEWLIST)` (no target).
- **Engine functions:** Persons: `GetCarried`, `IsCarryingPerson`, `GetEnteredCarID*`, `PushActionUnloadPerson`; Objects: `IsInsideWater*`.
- **OpenEmery:** run unchanged. **BFERF:** kept.

### `Game/Command/UnloadVehicle.script`
Objects: `UnloadVehicle` (CommandScript)
- **What:** "Unload vehicle". The low-loader (FGRR TRL) unloads the vehicle it carries.
- **Who:** fgr_rb (base prototype list; the type checks use `VT_THW_FGRR_TRL`).
- **Trigger:** command on self.
- **Setup:** targets vehicle (floor commented out); group `CGROUP_UNLOADVEHICLE`, leader; self-execute; priority 200.
- **Callbacks:** CheckGroupVisibility: `HasVehicleUploaded`. CheckTarget: target self and a vehicle is loaded (a "click on land" alternative is commented out). PushActions: `PushActionUnload`.
- **Engine functions:** Vehicles: `HasVehicleUploaded*`, `PushActionUnload*`; Movement: `GetCommandPos*` (stored, unused).
- **OpenEmery:** run unchanged. **BFERF:** kept.

### `Game/Command/UploadVehicle.script`
Objects: `UploadVehicle` (CommandScript)
- **What:** "Load vehicle". Loads the bulldozer (FGRR RL) onto the low-loader (FGRR TRL); either can be selected.
- **Who:** fgr_rb, fgr_rb_dozer, fgrrrl_super.
- **Trigger:** command bar, then click the partner vehicle.
- **Setup:** targets vehicle; group `CGROUP_UNLOADVEHICLE` (not leader).
- **Callbacks:** CheckGroupVisibility: TRL without load, or RL. CheckPossible: the partner type must exist empty (`ExistsEmptyFGRR_RL/TRL`). CheckTarget: one is TRL and the other RL, neither destroyed, transporter not loaded and carrying nothing, dozer without passengers. PushActions: works out transporter and dozer; if the transporter is moving, `ClearActions` on it; sets the dozer `SetCommandable(false)`; computes a point behind the transporter (position minus its look-at direction × sum of both XY bounding radii); dozer moves there and `PushActionLoadUp(transporter)`.
- **Engine functions:** Vehicles: `GetVehicleType*`, `HasVehicleUploaded*`, `GetNumPassengers*`, `GetNumTransported*`, `IsDestroyed`, `IsMoving*`, `Game::ExistsEmptyFGRR_RL*`, `ExistsEmptyFGRR_TRL*`, `PushActionLoadUp*`; Movement: `PushActionMove*`, `ClearActions*`, `GetLookatDir*`, `GetPosition`, `Actor.GetBoundingRadiusXY*`; UI/state: `SetCommandable*`.
- **OpenEmery:** run unchanged. **BFERF:** kept.
- **Notes:** CheckGroupVisibility has no return for other vehicle types (falls off). Uses both the 3-float and the Vector-returning `GetLookatDir` overloads. Who makes the dozer commandable again is not in this script (engine on unload, **likely**).

### `Game/Command/Use.script` (core)
Objects: `Use` (CommandScript)
- **What:** "Use object". Engineer operates an object flagged usable (switch, valve, gate…).
- **Who:** engineer (+tut, upgrades); robot.
- **Trigger:** command bar or automatic right-click on a usable object (self-click activation).
- **Setup:** targets object | house | open house | vehicle; `RESTRICT_USABLE` (engine filters to targets with `OF_USABLE`, **likely**); priority 700; self-click activation.
- **Callbacks:**
  - CheckPossible: caller is a person and `Game::ExistsObjectWithFlagSet(OF_USABLE)`.
  - CheckTarget: caller and target valid, not self, target constructs as a valid `GameObject`. Nothing else: the usability test is left to the restriction.
  - PushActions (in order): `PushActionMove(NEWLIST, Target, TARGET_USE)` → `PushActionTurnTo(APPEND, Target)` → `PushActionUse(APPEND, Target)`.
- **Engine functions:** Objects: `Game::ExistsObjectWithFlagSet*`, `PushActionUse*`; Movement: `PushActionMove*`, `PushActionTurnTo*`.
- **OpenEmery:** run unchanged. **BFERF:** replaced.
- **Notes:** what "use" does is the engine action plus mission scripts reacting to it (**likely**; missions poll object state).

### `Game/Command/UseAxe.script`
Objects: `UseAxe` (CommandScript)
- **What:** "Use axe": cut a cuttable object (fence, tree), break a locked house entrance or a locked inner door.
- **Who:** all firefighter persons.
- **Trigger:** command bar (axe equipped).
- **Setup:** targets object | open house; callers persons; equipment `EQUIP_FIREAXE`; exists `CPE_CUTABLE_OBJECTS | CPE_LOCKED_HOUSE`. The old CheckPossible (equipment + `Game::ExistsCutableObject/LockedHouse`) is commented out and replaced by these setters.
- **Callbacks:** CheckTarget: person, not in car, axe equipped; then three cases, each also setting the cursor: object with `OF_CUTABLE` and not burning (cursor `usechainsaw`); locked open-house (cursor `useaxe`); `childID` is a door of the house and that door is locked (cursor `useaxe`). PushActions: cuttable → move to `TARGET_AXE`, turn, `UseEquipment(target, childID, 45 s)`; locked house → move to the entrance front position, turn toward the back position, `UseEquipment(…, 7)`; locked inner door → move to that door's front position, turn to the child's position, `UseEquipment(…, 7)`.
- **Engine functions:** Equipment: `PushActionUseEquipment`, `GetEquipment`; Houses: `OpenHouse.IsLocked*`, `IsDoor*`, `IsDoorLocked*`, `GetEntrancePosition*`, `GetDoorPosition*`, `GameObject.GetChildPosition*`; Objects: `IsFlagSet`, `IsBurning`; Movement: `PushActionMove*`, `PushActionTurnTo*`; Persons: `GetEnteredCarID*`.
- **OpenEmery:** run unchanged. **BFERF:** replaced.
- **Notes:** `childID` is the clicked sub-object (door) of a house: **confirmed** use. `SetCursor` inside CheckTarget implies CheckTarget runs on hover to choose the cursor (**likely**). Durations 45/7 s are the 4th argument (meaning **likely** seconds).

### `Game/Command/UseChainsaw.script`
Objects: `UseChainSaw` (CommandScript; file name differs in case)
- **What:** "Use chainsaw" on a cuttable object.
- **Who:** firefighters mask and norm variants (not abc).
- **Trigger:** command bar.
- **Setup:** targets object; restrictions cuttable, not burning; callers persons; equipment `EQUIP_CHAINSAW`; exists `CPE_CUTABLE_OBJECTS` (old CheckPossible commented out).
- **Callbacks:** CheckTarget: chainsaw equipped, person, not in car, valid object. PushActions: move `TARGET_CHAINSAW`, turn, `UseEquipment(target, childID, 10)`.
- **Engine functions:** Equipment: `PushActionUseEquipment`, `GetEquipment`; Movement: `PushActionMove*`, `PushActionTurnTo*`; Persons: `GetEnteredCarID*`.
- **OpenEmery:** run unchanged. **BFERF:** replaced.
- **Notes:** prototypes list it as `UseChainSaw`, command.xml has `UseChainsaw`: name lookups are case-insensitive (**likely**).

### `Game/Command/UseJumppad.script`
Objects: `UseJumppad` (CommandScript)
- **What:** "Activate jump cushion": lay the jump cushion at a house's jump point.
- **Who:** firefighters mask and norm variants.
- **Trigger:** command bar (jump pad equipped).
- **Setup:** targets open house; callers persons; equipment `EQUIP_JUMPPAD`; exists `CPE_HOUSE_FOR_JUMPPAD` (old CheckPossible commented out).
- **Callbacks:** CheckTarget: equipment jumppad, person, not in car, target is an open house with `HasJumppadTarget`. PushActions: move to `GetJumppadTarget()`, `UseEquipment(house, childID, 3)`, then move back 300 units from the pad along the line from the pad to the unit's current position.
- **Engine functions:** Houses: `OpenHouse.HasJumppadTarget*`, `GetJumppadTarget*`; Equipment: `PushActionUseEquipment`, `GetEquipment`; Movement: `PushActionMove*`, `GetPosition`; Math: `Math::dist`.
- **OpenEmery:** run unchanged. **BFERF:** kept.
- **Notes:** quirk: the first move uses `ACTION_APPEND`, not `ACTION_NEWLIST`, so it queues behind whatever the unit was doing (**confirmed** in code; effect in game **unknown**).

### `Game/Command/UseRoadBlock.script`
Objects: `UseRoadBlock` (CommandScript)
- **What:** "Use roadblock": place a carried roadblock at the clicked point (or on a bridge object).
- **Who:** all policemen, shooter (+upgraded).
- **Trigger:** command bar or automatic right-click while carrying a roadblock (self-click activation).
- **Setup:** targets floor | object; callers persons; equipment `EQUIP_ROADBLOCK`; priority 700; self-click activation.
- **Callbacks:** CheckTarget: roadblock equipped, not self, person, an object target must be a bridge (`IsBridge`), not in car. PushActions: if target is self, `UseEquipment(target, childID, 3)`; else `UseEquipment(GetCommandPos(), 3)` (position overload).
- **Engine functions:** Equipment: `PushActionUseEquipment` (Actor and Vector overloads), `GetEquipment`; Objects: `IsBridge*`; Movement: `GetCommandPos*`; Persons: `GetEnteredCarID*`.
- **OpenEmery:** run unchanged. **BFERF:** kept.
- **Notes:** the "self" branch in PushActions is dead, since CheckTarget refuses self, unless the engine calls PushActions without CheckTarget (**unknown**). No walk action: the engine's UseEquipment walks there itself (**likely**). command.xml spells it `UseRoadblock`.

### `Game/Command/useshears.script`
Objects: `UseShears` (CommandScript)
- **What:** "Cut object open" (jaws of life). Cut a trapped person out of a wrecked vehicle.
- **Who:** firefighters mask and norm variants; robot. Missions 14 and 16 remove it at run time (`RemoveCommand("useshears")`).
- **Trigger:** command bar (shears equipped).
- **Setup:** targets vehicle; restriction not destroyed; callers persons; equipment `EQUIP_SHEARS`; exists `CPE_CAR_W_ENCLOSED_PERSON` (old CheckPossible commented out).
- **Callbacks:** CheckTarget: vehicle target, not self, person caller not in a car; if the vehicle is physics-simulated and not frozen, it is "not quiet" when linear speed > 8 and "angular" speed > 0.2; a moving vehicle is rejected unless it is named `fgrr_signal`; then shears equipped, `HasEnclosedPerson`, not in water, not carried (by a crane). PushActions: move to `GetTargetPoint(TARGET_SHEARSDOOR)`, turn, `UseEquipment(target, childID, 6)`.
- **Engine functions:** Equipment: `PushActionUseEquipment`, `GetEquipment`; Vehicles: `HasEnclosedPerson*`; Objects/physics: `IsPhysicsSimulationEnabled*`, `IsPhysicsFreezed*`, `GetPhysicsLinearVelocity*`, `IsInsideWater*`, `IsCarried`, `Actor.HasName`; Math: `Vector.GetLen`; Movement: `PushActionMove*`, `PushActionTurnTo*`, `GetTargetPoint*`.
- **OpenEmery:** run unchanged. **BFERF:** replaced.
- **Notes:** bug: both velocities are read with `GetPhysicsLinearVelocity`, so the "angular" test is really linear speed > 0.2; the combined test is effectively linear speed > 8. `fgrr_signal` is a hard-coded object name (a mission vehicle, **likely**). Mission 14/16 call `HasCommand("useshears")` lower case.

### `Game/Command/WaterOff.script`
Objects: `WaterOff` (CommandScript)
- **What:** "Water gun off". Water cannon truck (WaW) stops its cannon.
- **Who:** waw.
- **Trigger:** command on self; double-click.
- **Setup:** targets vehicle; double-clickable; group `CGROUP_CANNON_WAW` (not leader); self-execute; keeps selection; priority 200.
- **Callbacks:** CheckGroupVisibility/CheckTarget: `IsWaterCannonActive`; target self (pointer null checks instead of IsValid). PushActions: `PushActionWaterOff`.
- **Engine functions:** Vehicles: `IsWaterCannonActive*`, `PushActionWaterOff*`.
- **OpenEmery:** run unchanged. **BFERF:** kept.

### `Game/Command/WaterOn.script`
Objects: `WaterOn` (CommandScript)
- **What:** "Water gun on". Same as WaterOff, inverted; group leader.
- **Who:** waw.
- **Trigger/Setup/Callbacks:** mirror of WaterOff; `PushActionWaterOn`.
- **Engine functions:** Vehicles: `IsWaterCannonActive*`, `PushActionWaterOn*`.
- **OpenEmery:** run unchanged. **BFERF:** kept.
- **Notes:** what the cannon does once on (aiming, targets, people pushed back) is engine behaviour behind the action (**unknown**).


## Missions

| Script | Mission | Map, scenario | OpenEmery |
|---|---|---|---|
| 1.script | Mission 1 "Construction crane falls on church!" | `m01.e4m`: a crane fell onto a church in the rain | run unchanged |
| 2.script | Mission 2 "Tyre yard on fire!" | `m02.e4m`: fire at a tyre yard with dense smoke | run unchanged |
| 3.script | Mission 3 "Sting on drugs cartel!" | `m03.e4m`: police-only sting: a 4-minute countdown (`Mission::StartCountDown`, red) to position units unseen around the … | run unchanged |
| 4.script | Mission 4 "Accident at Monster Truck Show!" | `m04.e4m`: two monster trucks crashed into the stands | run unchanged |
| 5.script | Mission 5 "Raid in station area!" | `m05.e4m`: find and arrest up to 5 drug dealers in a night-time station district | run unchanged |
| 6.script | Mission 6 "Protection for top informant!" | `m06.e4m`: terrorists besiege a safe house at night | run unchanged |
| 7.script | Mission 7 "Disaster in open pit!" | `m07.e4m`: a bucket-wheel excavator collapsed onto a warehouse | run unchanged |
| 8.script | Mission 8 "Breached levee near the town!" | `m08.e4m`: dam burst floods a town in heavy rain and lightning | run unchanged |
| 9.script | Mission 9 "Hacker causes total blackout!" | `m09.e4m`: night-time city blackout until morning | run unchanged |
| 10.script | Mission 10 "Explosion in fireworks factory!" | `m10.e4m`: fireworks factory exploded | run unchanged |
| 11.script | Mission 11 "Collision at Airport!" | `m11.e4m`: a passenger plane rammed a light aircraft and crashed into the terminal | run unchanged |
| 12.script | Mission 12 "Oil rig on fire!" | `m12.e4m`: burning oil rig reachable only by helicopters and boats | run unchanged |
| 13.script | Mission 13 "Motorway bridge collapses!" | `m13.e4m`: a freighter hit a bridge pier | run unchanged |
| 14.script | Mission 14 "High speed train derailed!" | `m14.e4m`: a high-speed train hit a coach and derailed by a river | run unchanged |
| 15.script | Mission 15 "Bomb attack at summit!" | `m15.e4m`: bomb at a summit | run unchanged |
| 16.script | Mission 16 "Fire at open air concert!" | `m16.e4m`: a firework hit the stage | run unchanged |
| 17.script | Mission 17 "Explosion destroys polar station!" | `m17.e4m`: destroyed polar station | run unchanged |
| 18.script | Mission 18 "Hi-Jack!" | `m18.e4m`: hijacked plane on a desert airport at dusk | run unchanged |
| 19.script | Mission 19 "Accident in motorway tunnel!" | `m19.e4m`: pile-up in a smoke-filled tunnel | run unchanged |
| 20.script | Mission 20 "The Big One" | `m20.e4m`: earthquake: fires, collapsed motorway bridge with people clinging to it, a skyscraper that collapses … | run unchanged |
| tutorial.script | Tutorial | `tutorial.e4m`: step-by-step tutorial on a training ground: 46 objectives `M21_01`–`M21_46` (`Lang/objectives.xml`): … | run unchanged |
| animals.script |  | — | broken or dead — developer test |
| empty.script |  | — | run unchanged |

### What all missions share

Every campaign mission file defines exactly one `object MissionNN : MissionScript` (19.script
is named `Mission15`, a copy-paste; harmless because each file has its own namespace). The
campaign table `Data/Specs/campaign.xml` names, per mission, the map
(`mod:Maps/mNN.e4m`), the script (`mod:Scripts/Game/Mission/NN.script`), the budget, the intro
video and an `order` (position in the campaign; 1-based index ≠ play order). Mission titles
come from `Lang/us/missiontitles.xml` (`MISSIONNN`), the briefing from `mission.xml` (`ID_NN`).
No mission script loads its map itself; the engine loads the map then calls `Start()`
(**likely**; only `animals.script` calls `Game::LoadMap`, 13.script has it commented out).

Shared mechanics (confirmed from the code, behaviour of the engine side likely):
- **State check:** `GetMissionState()` is polled by the engine (rate **unknown**, likely every
  tick or second). Every mission keeps objectives in step with engine counters
  (`Mission::GetCounter("Burning Objects")`, `"Injured Persons"` …), adds/ticks objectives
  (`Mission::AddObjective(key)` → `Lang/objectives.xml`; 1.script uses a 3-argument form with
  supervisor comment keys) and returns `MISSION_FAILED` on its own limits, on
  `Mission::IsDefaultLogicNegative()`, and `MISSION_SUCCEEDED` when
  `IsDefaultLogicPositive() && AllObjectivesAccomplished()` (+ mission flags).
- **Result texts:** `GetFailReason()` returns a key in `Lang/us/fail.xml` (`TOO_MANY_DIED`,
  `TOO_MANY_FIRES`, `Mxx_...`, `UNKNOWN`); `GetFailComment()` / `GetSuccessComment(scoring)`
  return supervisor keys `SUPERV_Mxx_FAILnn` / `SUPERV_Mxx_RESnn` (supervisor XMLs), falling back
  to `Mission::GetDefaultCommentForEfficiency(scoring->Efficiency)`. `GetRating()` (11 files)
  returns a factor, 1.0 except 4.script (−0.166 per dead racer) and 10.script (0.85 if the
  factory owner died/vanished): **likely** a score multiplier.
- **Counters used** (engine names, all present as strings in the exe): `Burning Houses`,
  `Burning Objects`, `Injured Persons`, `Dead Persons`, `Dead Civils`, `Dead Gangsters`,
  `Injured Civils/Squads/Gangsters`, `Contaminated Persons`, `Drowning`, `Burnt Houses`,
  `Burnt Objects`, `Burnt Vehicles`, `Civil deaths`, `Person deaths`, `Person injuries`,
  `Squad deaths`. Two kinds: current-state counts (Burning…, Injured…, Dead…) and cumulative
  event counts (… deaths, … injuries, Burnt …) — **likely** from the names and how the limits
  use them. Scripts also `Mission::IncCounter` (`Injured Persons` in 8/14/16/20 for victims they
  create; 8.script writes `"Civil Deaths"` with a capital D, probably a different counter from
  the engine's `"Civil deaths"`: **likely bug**, case sensitivity **unknown**).
- **Timers:** `Mission::StartSingleTimer(name, seconds)` / `StartIntervalTimer(name, seconds)`
  / `StopTimer` / `TimerIsStarted` / `PauseTimer` / `ResumeTimer` → engine calls
  `OnTimer(const char *name, float time)`. Used for hints, cutscene phases, effects, periodic
  checks. Timer names are mission-local strings.
- **Cutscenes:** `Mission::StartCutScene` + `ShowBlackBars`, `Camera::StartTransition(...)`,
  engine calls `OnCameraTransitionFinished()` when a camera move ends, script chains phases,
  then `HideBlackBars`/`EndCutScene`; `UpdateCutScene()` is an engine callback (exe string)
  used by 2, 9, 11, 13, 14, tutorial (3.script's `UpdateCutscene` with lower-case s is a helper
  it calls from `Update`). All 21 missions have at least one cutscene.
- **Hints and comments:** `Mission::PlayHint(key)` (`Lang/us/hints.xml`, supervisor voice),
  `Mission::PlayComment(key)`; many files wrap it in a `ShowHint(int)` helper with a
  once-only counter per hint.
- **Saves:** `SerializeTo/SerializeFrom(ScriptSerializer*)` write/read a version int and every
  member (objects, lists, paths by value; bools via `ReadBool`). 20 missions (not tutorial).
- **Squad arrival hooks:** `OnSquadArrived(Person*)` / `OnSquadVehicleArrived(Vehicle*)` —
  called when an ordered unit enters the map (**likely**); used to swap a standard command
  for a mission command (below) or to start guidance.
- **Mission commands** (`Game/Command/Mxx*.script`, 0 prototypes each): assigned at run time
  by the missions — 4: `M4EnterStation` (persons and vehicles that have `MoveTo`); 11:
  `M11EnterStation` (replaces `EnterHouse` on persons with `MoveTo`), `M11EvacuateStation`
  (replaces `Evacuate` on vehicles); 15: `M15LiftWithRope` (replaces `LiftWithRope` on
  vehicles); 16: `M16UseShears` (replaces `useshears`); 19: `M19EnterTunnel` (persons: replaces
  `EnterHouse`; vehicles with `MoveTo`: added). **Dead** (never assigned, only commented-out
  code): `M10EnterHouse` (10.script), `M14UseShears`, `M14DropWithCrane` (14.script; the latter
  has no script either), `M19EnterPanelRoom` (19.script), `M18EnterStation`,
  `M18EvacuateStation` (18.script uses the standard `EnterHouse` instead, removing it from the
  psychologist on arrival and giving it back later). 6.script gives the guards `Shoot`
  (disabled, not commandable).
- **String switches:** all 21 mission files dispatch callback strings with `switch (name) {
  case "x": ... }` or `if (Cmd == "EnterHouse")`, and case labels are often `const char X[] =
  "..."` arrays (12.script: `case TIMER_HINT2:`). See protocol section: this needs
  content comparison, not pointer comparison.
- **Common engine functions** (used by ≥15 of the 21 missions, nearly all stubs): Mission:
  `AddObjective*`, `SetObjectiveAccomplished*`, `IsObjectiveAccomplished*`,
  `AllObjectivesAccomplished*`, `GetCounter*`, `IsDefaultLogicNegative*`,
  `IsDefaultLogicPositive*`, `GetDefaultCommentForEfficiency*`, `PlayHint*`, `PlayComment*`,
  `StartSingleTimer*`, `StartIntervalTimer*`, `StopTimer*`, `StartCutScene*`, `EndCutScene*`,
  `ShowBlackBars*`, `HideBlackBars*`; Camera: `StartTransition*`; Audio: `PlaySoundtrack*`,
  `SetMusicLevel*`; Game: `GetGameObjects`, `GetActor*`; Objects: `IsValid`, `GetPosition`,
  `Show*`, `Hide*`, `HasName`, `GetID`, `GetType`, `SetObjectPath*`,
  `StartParticleEffect*`, `StopParticleEffect*`; Persons: `GetRole`, `IsInjured`; Lists:
  `GameObjectList.GetNumObjects/GetObject`; Save: `ScriptSerializer.Write*/Read*/ReadBool*`;
  `System::Log`. Across all 21 missions: 483 distinct functions, 430 of them stubs.
  Per mission below: total / stubs and the functions used by at most 3 missions.
- **OpenEmery (all campaign missions):** run unchanged — they are the campaign. Prerequisites:
  string-switch semantics (protocol section), the engine counters with these exact names,
  timers, cutscene/camera transitions, objectives/hints/comments, saving via the serializer.

### `Game/Mission/1.script` — Mission 1 "Construction crane falls on church!"
Object `Mission01`, 4430 lines. Map `m01.e4m`, budget 7500, order 0 (first campaign mission).
**Scenario:** a crane fell onto a church in the rain; rescue, treat and transport the injured,
with a guided first-mission walkthrough: a big state machine (`STATE_1A1`…`STATE_6B2`) in
`Update()` shows `Game::ShowHelpTextWindow("M01_STATE_...")` texts, blinks interface buttons
(`ScriptInterface::Blink*`) and waits for the player to open the vehicle browser, pick the RTW
or RW, send it, empty it, pull the plank (`EActionPull`) off a victim, get the hose, lift
persons. A cutscene (timers `cs0`–`cs3`, `Collapse`, `WorkersRun`, sounds
`csmission01_a/b.wav`) collapses more of the church; a barrel and sparks start fires; rain
is cut down over time (`CutDownRain`, Weather).
- **Callbacks:** `Start`, `Update`, `OnTimer`, `OnTrigger` (`move_plank` hint once,
  `target_church` arrival of the awaited vehicle), `OnCollision`, `OnStartBurning`,
  `OnPreAction` (Extinguish, Cool, LeaveCar, TreatPerson), `OnPostAction` (LeaveCar, LiftPerson,
  EnterCar, Pull, FindPath, StopPulling, GetEquipment, UseEquipment), `OnPostCommand` (GoHome,
  MoveTo, EnterCar), `OnVehicleBrowserOpened(OrderGroupID)`, `OnVehicleBrowserClicked(VehicleType)`,
  `OnSquadVehicleArrived`, `OnJumpToEntryPoint`, `OnUnitSelected` (returns bool),
  `GetMissionState`, `GetFailReason`, `GetFailComment`, `GetSuccessComment`, `SerializeTo/From`.
- **Success/fail:** fail if `Civil deaths` > 1, any `Burning Houses`, or default logic
  negative; success after the cutscene when default logic positive and objectives
  `EXTINGUISH_FIRES`/`TRANSPORT_INJURED` done. `Game::EnableUpdateMissionOnPause(true)` keeps
  `Update` running while help texts pause the game.
- **Engine (111 / 97 stubs), distinctive:** `Game::ShowHelpTextWindow*`, `CloseHelpTextWindow*`,
  `EnableUpdateMissionOnPause*`, `ExistsFreeVehicle*`, `GetDoctors*`, `GetFirefighters*`,
  `GetParamedics*`, `Get(Num)SelectedGameObjects*`, `GetGameObjectsWithPrefix`,
  `StopAmbientSound*`, `CreateAreaLightsAroundTrigger*`; `ScriptInterface::Blink*` (8 kinds),
  `IsCurrentCommand`, `IsEquipmentMenuOpen*`, `IsFireDepartmentVehicleSelected*`,
  `GetNumVehicleCrewMembersAdded*`; `GameObject.IsHydrantInUse`, `GetFirehoseID`,
  `IsPulling*`, `IsSelected*`, `SetHighlighted*`, `PushActionUnloadPerson`;
  `Person.IsCarried`, `GetCarried`, `IsCarryingPerson`, `IsHealing`, `IsClassified`,
  `GetMaxLife`; `Vehicle.GetPassengers*`, `GetTransports*`; `Weather::Get/SetRainIntensity*`,
  `SetRainVisible*`; `System::GetTickCount*`.
- **Notes:** in BFERF this file is replaced by the mod's own `1.script` ("BFE Tutorial").

### `Game/Mission/2.script` — Mission 2 "Tyre yard on fire!"
Object `Mission2`, 733 lines. Map `m02.e4m`, budget 10000, order 1.
**Scenario:** fire at a tyre yard with dense smoke; choking areas hurt people without
breathing apparatus (`chokingarea` trigger, `IsSpecialFireFighter`), gas bottles in the
warehouse can explode (`OnExplode`, warning hint), a locked office door must be broken with an
axe (`hintbreakdoor` trigger); intro cutscenes open the tyre hall's ceiling for the camera
(`OpenHouse.ShowCeiling`) and restore it 5.5 s after (`HideCeiling` timer). Light guidance:
`CheckTutorialState` (0.5 s interval timer) walks the player through ordering a GTF via
`ShowHelpTextWindow("M02_HELP_GTF")` and blinking navigator buttons.
- **Callbacks:** `Start`, `Update`, `OnTimer`, `OnTrigger`, `OnPhysicsEvent`,
  `OnCameraTransitionFinished`, `OnCheckMoveCollision`, `OnStartBurning`, `UpdateCutScene`,
  `OnExplode`, `OnPreAction` (AskPerson), `OnPostAction` (UseEquipment, LeaveCar, GetEquipment,
  Pull), `OnAbortAction`, `OnPathFinished`, `OnCollision`, `GetMissionState`, result texts,
  `SerializeTo/From`.
- **Success/fail:** fail at ≥2 `Dead Civils`, another building burning, or default negative;
  success on default positive + objectives (extinguish, transport injured).
- **Engine (67 / 55):** `Game::PlayEmitter*`, `ShowHelpTextWindow*`; `Person.Hurt`,
  `GetHealth`, `GetGender*` (choking voice samples by gender); `GameObject.IsPulling*`,
  `IsWaiting*`; `ScriptInterface::EnableNavigatorFireDepartmentButton*`,
  `BlinkNavigatorFireDepartmentButton*`, `BlinkFireDepartmentVehicle*`,
  `IsFireDepartmentWindowOpen*`, `IsFireDepartmentVehicleSelected*`.
- **Notes / bug:** `GetMissionState` starts with `if (Mission::IsCutSceneRunning())
  MISSION_RUNNING;` — the `return` is missing, so the line does nothing (**confirmed**).
  Contamination voice samples `voices/{man,woman,child}/0/contamination01.wav`.

### `Game/Mission/3.script` — Mission 3 "Sting on drugs cartel!"
Object `Mission03`, 1925 lines. Map `m03.e4m`, budget 14000, order 2.
**Scenario:** police-only sting: a 4-minute countdown (`Mission::StartCountDown`, red) to
position units unseen around the meeting square (`meeting` trigger, area lights) before an
undercover agent (`vman`) buys drugs; scripted meeting cutscene (case swap, TV helicopter
arrives and spooks the dealers), then the two dealers flee by car or on foot, possibly with a
hostage, from their hideout; roadblocks (`OnRedirectVehicle`, `WasStoppedByRoadblock`),
halting (`OnHalt`), negotiation (`EActionNegotiate`). Weather fog over time.
- **Callbacks:** `Start`, `Update` (drives cutscene + dealer AI), `OnTimer`, `OnTrigger`
  (`flee`), `OnPostAction` (Negotiate), `OnCountDownEnded`, `OnCameraTransitionFinished`,
  `OnSquadArrived`, `OnSquadVehicleArrived`, `OnMissionLeft`, `OnPathFinished`,
  `OnHalt(Person*, GameObject*)`, `OnRedirectVehicle(Person*, Vehicle*)`, `OnHit`,
  `OnCheckMoveCollision`, `GetMissionState`, result texts, `GetRating`, `SerializeTo/From`.
- **Success/fail:** fail if not prepared when the countdown ends (`M03_NOT_PREPARED`), too
  many victims, burning houses, hostage died, a dealer left the map not arrested
  (`M03_DEALER_ESCAPED`), default negative; success when both dealers are away (arrested and
  transported) + default positive.
- **Engine (122 / 107):** `Mission::StartCountDown*`, `SetCountDownColor*`;
  `GameObject.PushActionArrest*`, `PushActionShoot*`, `PushActionRedirectCar*`,
  `PushActionRelease*`, `PushActionFlyTo*`, `SetCommandable*`, `IsInsideMap*`, `HasArrived*`,
  `GetDestination*`, `CheckCollision*`, `GetOBBCollision*`; `Person.SetShootAtPsychologist*`,
  `GetArrestedID*`, `IsFleeing*`, `Push/PopIgnoreEnergy`, `SetObjectToEquipmentLocation*`;
  `Vehicle.AddRifleToGetawayCar*`, `SetAutoShoot*`, `SetVehicleRole*`, `WasStoppedByRoadblock*`,
  `GetHeliSound*`, `IsUplifted*`, `IsUplifting*`, `PlayAnimOpen/CloseDoor*`, `SetParking*`,
  `SetMaxPassengers*`; `OpenHouse.GetEntrancePosition*`, `NumSquadPersonsInside*`;
  `Weather::Set/GetFogIntensity*`, `SetFogVisible*`; `Audio::SetVolume*`.

### `Game/Mission/4.script` — Mission 4 "Accident at Monster Truck Show!"
Object `Mission04`, 710 lines. Map `m04.e4m`, budget 12000, order 3.
**Scenario:** two monster trucks crashed into the stands; drivers trapped in their vehicles
(`HasEnclosedPerson`), a victim under a tyre in the stands, a short circuit in a wreck starts
sparks then burning oil (`StartSparks`, `toil`), stadium roof object created at start
(`Game::CreateObject` with `Prototypes/Objects/Missionspec/stadion01_roof.e4p`). Every arriving
person or vehicle that has `MoveTo` also gets `M4EnterStation` (to enter the stadium, **likely**).
- **Callbacks:** `Start`, `Update`, `OnTimer`, `OnPreAction` (LoadUp), `OnPostAction` (LoadUp,
  EnterCar, PutInCar), `OnExplode`, `OnCameraTransitionFinished`, `OnSquadArrived`,
  `OnSquadVehicleArrived`, `GetMissionState`, result texts, `GetRating`, `SerializeTo/From`.
- **Success/fail:** fail when `Person deaths` + dead racers reach the limit, `Burnt Vehicles`
  limit, default negative; success default positive + objectives.
- **Engine (51 / 40):** `Game::CreateObject*`, `GetNumInjuredPersonNotOnTransport`,
  `IsSquadInTrigger*`, `SetAmbientSoundVolumeByName*`; `GameObject.HasBlockedPerson*`;
  `Vehicle.HasEnclosedPerson*`; `FireObjectList.GetNumFireObjects`, `GetFireObject`.
- **Reads:** `mod:Prototypes/Objects/Missionspec/stadion01_roof.e4p`.

### `Game/Mission/5.script` — Mission 5 "Raid in station area!"
Object `Mission05`, 985 lines. Map `m05.e4m`, budget 40000, order 8.
**Scenario:** find and arrest up to 5 drug dealers in a night-time station district; inner
and outer trigger areas warn the dealers when police come close, dealers flee along
`flight1`–`flight5`, throw Molotovs at houses, may be shot (forbidden to kill); arresting
customers or innocents counts against the player; a police helicopter with searchlight follows
targets (`OnHeliHasReachedFollowTarget`, `SearchLightOn` command hook); a train passes.
- **Callbacks:** `Start`, `OnTimer`, `OnTrigger` (`outer`, `inner`, `tdealer1`–`5`),
  `OnPreAction` (ArrestPerson), `OnPostAction` (ThrowMolotov, LinkPerson), `OnPostCommand`
  (SearchLightOn), `OnPathFinished` (flight paths, `trainpath1`), `OnCameraTransitionFinished`,
  `OnHit`, `OnHeliHasReachedFollowTarget(GameObject*, GameObject*)`, `GetMissionState`, result
  texts, `GetRating`, `SerializeTo/From`.
- **Success/fail:** fail on dealer escaped/killed, civilian shot by police, ≥5 `Civil deaths`,
  ≥9 burning houses, ≥3 innocents arrested, default negative; success on objective
  `M05_TRANSPORT_DEALER` + default positive.
- **Engine (72 / 61):** `Game::ActivateTrigger*`, `DeactivateTrigger*`;
  `GameObject.PushActionThrowMolotov*`, `PushActionArrest*`, `PushActionSwitchAnim*`,
  `IsCollidingWithTrigger*`, `GetClosestObjectInRange*`, `DistanceXY*`;
  `GameObjectList.ContainsPoliceSquad*`; `Person.IsPoliceSquadInRange*`; `Vehicle.AddTrainWaggon*`,
  `GetFollowTarget*`, `IsSearchlightOn*`; `Camera::GetTransition*`.

### `Game/Mission/6.script` — Mission 6 "Protection for top informant!"
Object `Mission6`, 1725 lines. Map `m06.e4m`, budget 32000, order 15.
**Scenario:** terrorists besiege a safe house at night; bring the informant out alive (to
base). Time runs fast until morning (`Game::SetTimeSpeed`, fog colour/intensity changes),
waves of terrorist vans (`VanAttack_A`–`D`) and groups on foot attack, snipers, a car bomb
(cutscene), terrorists set the forest on fire, sparks spread fire (`spark_timer1`–`10`);
town buildings must not burn. Guards get a disabled `Shoot` command.
- **Callbacks:** `Start`, `Update`, `OnTimer`, `OnTrigger` (`alarm_terrorists`),
  `OnPhysicsEvent`, `OnCameraTransitionFinished`, `OnMissionLeft` (informant leaves via
  vehicle → saved), `OnStartBurning`, `OnStopBurning`, `OnHit`, `OnExplode`, `OnCheckCommand`,
  `OnActionTag` (`tag_t1`, `tag_t2`), `OnPreAction`, `OnPostAction` (Tag, PutInCar, EnterCar,
  LeaveCar), `OnAbortAction`, `OnPathFinished`, `GetMissionState`, result texts,
  `SerializeTo/From`.
- **Success/fail:** fail when non-gangster dead > 6, informant dead (cutscene shown), any town
  building burned, default negative; success on `M06_SAVE_INFORMANT` + others.
- **Engine (112 / 90):** `Game::SetTimeSpeed*`, `GetTime*`; `GameObject.PushActionTag*`,
  `PushActionShoot*`, `PushActionEnterHouse*`, `RemoveRouterObject*`, `SetCommandable*`,
  `EnableCommand`, `SetSelectable*`; `Person.SetPrimaryTarget*`, `SetResistance*`,
  `SetShootFrequency/Power/Range*`; `Vehicle.AddTransport*`, `SetMaxTransports*`,
  `SetAutoShoot*`, `SetVehicleRole*`, `WasStoppedByRoadblock*`, `GetMaxEnergy`;
  `Path.GetNearestPointIndex*`, `GetNumPoints*`; `Weather::SetFogColor*`, fog functions.

### `Game/Mission/7.script` — Mission 7 "Disaster in open pit!"
Object `Mission07`, 1079 lines. Map `m07.e4m`, budget 21000, order 12.
**Scenario:** a bucket-wheel excavator collapsed onto a warehouse; fires, buried persons
(missing-person hints), a missing lorry and driver, three mine trains (wagons + tanker,
`AddTrainWaggon`) waiting at signals: using a signal (`EActionUse`) sends that train out along
its path only if no part of it is burning (`IsTrainBurning`, else hint), a lorry on a tow truck
still burning; fire must not reach the factory.
- **Callbacks:** `Start`, `Update`, `OnTimer`, `OnExplode`, `OnPreAction` (Use),
  `OnPostAction` (LiftWithCrane, LoadUp, Unload, Use), `OnAbortAction` (Unload),
  `OnCameraTransitionFinished`, `OnStartBurning`, `GetMissionState`, result texts,
  `SerializeTo/From`.
- **Success/fail:** fail on too many `Civil deaths`/`Person injuries`, burning + burnt houses
  over the limit or fire out of control, default negative; success default positive + objectives.
- **Engine (55 / 38):** `Game::GetNrObjectsWithFlagSet*`; `Mission::PauseTimer*`,
  `ResumeTimer*`; `Vehicle.AddTrainWaggon*`, `HasVehicleUploaded*`, `SetSmokeLevelDuration`;
  `FireObject.SetActive`.

### `Game/Mission/8.script` — Mission 8 "Breached levee near the town!"
Object `Mission08`, 2251 lines. Map `m08.e4m`, budget 16000, order 7.
**Scenario:** dam burst floods a town in heavy rain and lightning; people on roofs of houses
that can collapse (`HouseSink`, cutscene), people swept along by the current
(`drowningtrigger1`–`6`, `drowningpath1`–`6`), floating debris created from prototypes, people
trapped in sunken cars (divers, `EActionDive`), a power line in the water until switched off
(`EActionUse`), a derailed train carriage drifting into a house (cutscene). Pontoon bridge
needed.
- **Callbacks:** `Start`, `Update`, `OnTimer`, `OnTrigger`, `OnPreAction` (Use), `OnPostAction`
  (Use, PickUp, Dive, EvacuatePerson, LiftWithRope), `OnSquadVehicleArrived`, `OnPathFinished`,
  `OnMissionLeft`, `OnExplode`, `OnCheckMoveCollision`, `OnCameraTransitionFinished`,
  `OnPhysicsEvent`, `OnCollision`, `GetMissionState`, result texts, `GetRating`,
  `SerializeTo/From`.
- **Success/fail:** fail on default negative or `Civil deaths` over the limit; success default
  positive + objectives.
- **Engine (113 / 89):** `Game::CreateObject*`, `FindFreePosition*`, `SetGameSpeed*`,
  `DeactivateWaitingPoint*`; `GameObject.SetFloatage*`, `SetInsideWater*`,
  `AddExplosionForceField*`, `PushActionLift`, `PushActionAppear*`, `RelativeToWorldPosition*`;
  `Vehicle.Destroy*`, `Damage`; `Camera::FollowTarget*`, `LookAtTarget*`, `Rotate*`;
  `Actor.SetTerrain*`; `Path.GetPathSpeed*`, `GetStartPosition*`; Weather rain and flash.
- **Reads:** 10 prototypes `mod:Prototypes/Objects/Missionspec/flood_*.e4p` (trees, car
  wrecks, barrel, embankment fragments, cat, dead cow, horse) and
  `Objects/Particles/chute05.e4p`; sounds `destruction/*.wav`, `misc/*.wav`.
- **Notes:** `IncCounter("Civil Deaths")` capitalisation (above).

### `Game/Mission/9.script` — Mission 9 "Hacker causes total blackout!"
Object `Mission09`, 2126 lines. Map `m09.e4m`, budget 32000, order 6.
**Scenario:** night-time city blackout until morning; traffic accidents (wrecks to tow, a
still-smoking truck), people stuck in two lifts (one crashes in a cutscene, the other must be
lowered with a switch), a bank's generator catches fire, looters gather (`trigger
marauder1`–`4`), steal, throw stones and Molotovs and flee; find the hacker by having an engineer
use the computers, then arrest him.
- **Callbacks:** `Start`, `Update`, `OnTimer`, `OnTrigger`, `OnCheckCommand` (EnterHouse,
  ScoutHouse), `OnPreAction` (FightPerson, Shoot, TreatPerson, ArrestPerson, ThrowStone,
  EnterHouse), `OnPostAction` (LoadUp, Unload, ThrowMolotov, Pull, Use, LinkPerson, Negotiate,
  ShowHide, ThrowStone, EnterHouse), `OnPathFinished`, `OnMissionLeft`, `OnExplode`, `OnHalt`,
  `OnPhysicsEvent`, `UpdateCutScene`, `OnCameraTransitionFinished`, `GetMissionState`, result
  texts, `GetRating`, `SerializeTo/From`.
- **Success/fail:** fail if the hacker dies, default negative, `Civil deaths` > 5 or
  `Person injuries` > 12, ≥7 burning houses, a looter left the map. `GetMissionState` also
  drives the phases: each time default logic is positive and all current objectives are done it
  starts the next phase instead of succeeding — lift crash cutscene, then looters (adds
  `M09_TRANSPORT_MARAUDER`), then the bank fire cutscene — and only after all three returns
  `MISSION_SUCCEEDED` (**confirmed**). So the engine must keep polling it and tolerate
  objectives being added from inside it.
- **Engine (116 / 91):** `Game::SetTimeSpeed*`; `Actor.Get/SetUserData*`;
  `GameObject.PushActionThrowStone*`, `PushActionShowHide*`, `PushActionDrop*`,
  `EnableHeadLights*`, `EnableOnContactCallback*`; `Person.PlaceObjectInRightHand*`,
  `RemoveObjectInRightHand*`, `SetStoneThrowLifeDuration*`, `IsLinkedWithPerson*`,
  `IsResorting*`, `IsSquad(Car)InRange*`, `GetAimTargetID*`, `StopMovement*`; `Math::VectorLen`.

### `Game/Mission/10.script` — Mission 10 "Explosion in fireworks factory!"
Object `Mission10`, 1450 lines. Map `m10.e4m`, budget 31000, order 14.
**Scenario:** fireworks factory exploded; rockets keep firing (`t_firework`, `t_rocket`),
sparks set houses alight, an unstable residential block collapses (cutscene, triggers
`collapse outer/inner`), a person blocked by debris (shears), the factory owner flees by car or
on foot and must be found and arrested.
- **Callbacks:** `Start`, `OnTimer`, `OnTrigger`, `OnCheckCommand` (`useshears`),
  `OnPhysicsEvent`, `OnCameraTransitionFinished`, `OnPreAction` (Extinguish, Cool, Shoot,
  LinkPerson, Arrest), `OnPostAction` (Pull, Extinguish, Cool, EnterCar, UpdateEnteredHouse,
  LiftWithCrane), `OnAbortAction` (Extinguish, Cool), `OnSquadArrived`, `OnMissionLeft`,
  `OnCheckMoveCollision`, `OnPathFinished` (`flighthouse`, `flight`), `OnStartBurning`,
  `OnStopBurning`, `GetMissionState`, result texts, `GetRating`, `SerializeTo/From`.
- **Success/fail:** fail on default negative, `Civil deaths` > 5 or `Person injuries` > 30,
  too many burning+burnt houses, a protected spark destination burning, owner left the map;
  success default positive + objectives (transport injured, owner).
- **Engine (100 / 80):** `Camera::LookAtPoint*`, `GetDirection*`; `GameObject.PushActionEquipWeapon*`,
  `PushActionEnterHouse*`, `HasParticleEffectEnded*`, `SetPhysicsStatic*`;
  `OpenHouse.SetCeilingCollision*`; `Person.GetBehaviour*`, `IsPoliceSquadInRange*`.
- **Notes:** `M10EnterHouse` assignment commented out (dead command).

### `Game/Mission/11.script` — Mission 11 "Collision at Airport!"
Object `Mission11`, 1323 lines. Map `m11.e4m`, budget 47500, order 18.
**Scenario:** a passenger plane rammed a light aircraft and crashed into the terminal; open the
perimeter gates via switches (`switch1/2`, `EActionUse`), cut the light-aircraft pilot free,
evacuate the terminal and tower (persons get `M11EnterStation`, vehicles get
`M11EvacuateStation`), use the turntable ladder, clear debris from the runway before an
emergency landing (`t_plane`, landing sound, `DebrisAreOnRunway`) — else the plane explodes.
- **Callbacks:** `Start`, `OnTimer`, `OnTrigger` (`trigger_camera`, `trigger_wave0`–`3`,
  `trigger h1/h3/h4/h7`), `OnCollision`, `OnPostCommand`, `OnCheckCommand` (vehicles may not
  Extinguish/Cool targets whose user data is 1), `OnPreAction` (Evacuate), `OnPostAction` (MoveToPoint, Pull, Use),
  `OnPathFinished`, `UpdateCutScene`, `OnSquadArrived`, `OnSquadVehicleArrived`,
  `OnStartBurning`, `OnObjectFullburned(GameObject*)`, `OnCameraTransitionFinished`,
  `GetMissionState`, result texts, `GetRating`, `SerializeTo/From`.
- **Success/fail:** fail on plane exploded or fire out of control (a `fail` building burning),
  default negative, `Civil deaths` > 6; success default positive + objectives.
- **Engine (103 / 85):** `Actor.IsInsideVirtualObject*`, `Get/SetUserData*`;
  `Vehicle.SetIgnoreUserData*`; `GameObject.ActivateOBBCollision*`,
  `SetCollisionResponseByForces*`, `SetChildEnabled*`; `GameObjectList.ContainsSquad*`,
  `ContainsNonSquad*`; `Camera::SetShakingEnabled*`, `FollowTarget*`, `Rotate*`;
  `Audio::UpdatePos*`; `Game::HasNamePrefix*`, `GetCommandPos*`; `Path.GetDistance*`.

### `Game/Mission/12.script` — Mission 12 "Oil rig on fire!"
Object `Mission12`, 907 lines. Map `m12.e4m`, budget 34000, order 10.
**Scenario:** burning oil rig reachable only by helicopters and boats; panicked workers jump
into the water (`StartJump`, `PushActionJump`) and drown unless rescued; the oil fountain and
three pipelines must be shut off with switches (`EActionUse` on `switch oil`, `switch1`–`3`)
before fires can be put out (re-burn timer); toxic spill contaminates areas; a tank explodes.
- **Callbacks:** `Start`, `OnTimer`, `OnPostAction` (Use), `OnSquadVehicleArrived`, `OnExplode`,
  `OnCameraTransitionFinished`, `GetMissionState`, result texts, `GetRating`, `SerializeTo/From`.
- **Success/fail:** fail on default negative, `Person deaths` over the limit, burning+burnt
  objects over the limit; success default positive + objectives.
- **Engine (73 / 52):** `Game::FindAvailablePosition*`, `GetFloorHeight*`;
  `GameObject.PushActionJump*`; `Person.ExposeContamination`, `IsContaminated`,
  `IsDrowning`, `ClearReceivedEnergies*`, `IsResorting*`; `FireObject.SetActive`, `Restart`;
  `GameObjectList.GetNumBurningObjects`; `Audio::SetVolume*`.

### `Game/Mission/13.script` — Mission 13 "Motorway bridge collapses!"
Object `Mission13`, 1501 lines. Map `m13.e4m`, budget 26000, order 4.
**Scenario:** a freighter hit a bridge pier; vehicles fell into the river with people trapped
inside; build a pontoon bridge, recover cars with crane/divers (objectives
`M13_CAR_TO_SAVE[_1/_2/_3]`), rescue drowning people; the bridge cracks (warning hints and
crack sounds on timers) and collapses in a cutscene (splash particles).
- **Callbacks:** `Start`, `Update`, `OnTimer`, `OnTrigger` (empty), `OnPhysicsEvent`,
  `OnCameraTransitionFinished`, `OnCheckMoveCollision`, `UpdateCutScene`, `OnPostCommand`
  (LiftWithCrane), `OnPostAction` (LiftPerson, PickUp, Install, Dive, DropWithCrane, Pull),
  `OnPreAction`, `OnAbortAction`, `OnPathFinished`, `OnCollision`, `GetMissionState`, result
  texts, `SerializeTo/From`.
- **Success/fail:** fail when `Dead Civils` > 6, after the collapse more than 4 vehicles with
  enclosed persons under water, burning objects+houses > 20, default negative; success needs
  the bridge to have collapsed + default positive + objectives.
- **Engine (75 / 60):** `GameObject.PushActionLiftWithCrane*`, `PushActionDeinstall*`,
  `SetFloatage*`, `IsInsideWater*`, `Enable/DisablePhysics*`, `DisablePhysicsSimulation*`,
  `Get/SetPhysicsPosition*`, `UpdatePlacement*`; `Vehicle.SetEnclosedPerson*`,
  `HasEnclosedPerson*`, `RemoveEnclosedPerson*`, `Destroy*`; `System::Print`.
- **Notes:** `OnPostAction` has an empty `case "DropWithCrane":` without the `EAction`
  prefix (all other action names have it) — harmless leftover.

### `Game/Mission/14.script` — Mission 14 "High speed train derailed!"
Object `Mission14`, 1394 lines. Map `m14.e4m`, budget 24000, order 11.
**Scenario:** a high-speed train hit a coach and derailed by a river; find the locomotive,
rescue passengers from carriages (one on a failing railway bridge, one half in the water that
slides in — `WaggonSlide`, `tag_WaggonSlide/Fallen`), a person clinging to the bridge, people
swept toward a waterfall (`trigger_waterfall`, force applied along the waterfall), weather
change.
- **Callbacks:** `Start`, `Update`, `UpdateCutScene`, `OnTimer`, `OnTrigger`
  (`trigger_drowning1`–`4`, `trigger_catch`, `trigger_waterfall`), `OnPostCommand`,
  `OnCameraTransitionFinished`, `OnSquadArrived`, `OnSquadVehicleArrived`, `OnCollision`,
  `OnPhysicsEvent`, `OnActionTag`, `OnPreAction` (BasketDown, UseEquipment, DropWithCrane),
  `OnPostAction` (BasketUp, LiftWithCrane, LiftPerson, PickUp, UseEquipment, JumppadBlowup),
  `OnAbortAction`, `OnPathFinished`, `GetMissionState`, result texts, `SerializeTo/From`.
- **Success/fail:** fail on `Person deaths` > 5, `Burning Houses` > 3, default negative;
  success default positive + objectives.
- **Engine (97 / 80):** `GameObject.PushActionLinkPerson*`, `PushActionTag*`,
  `IsPhysicsFreezed*`, `IsPhysicsObjectFloating*`, `SetPhysicsFriction*`, `ActivateOBBCollision*`,
  `SetCollisionResponseByForces*`; `Person.SetInjuredLifeDrain`; `Vehicle.GetInstallTargetID*`;
  `Actor.GetTargetPoint*`; `Game::FindFreePosition*`; Weather rain.
- **Notes:** `M14UseShears`/`M14DropWithCrane` swaps commented out (dead).

### `Game/Mission/15.script` — Mission 15 "Bomb attack at summit!"
Object `Mission15`, 1032 lines. Map `m15.e4m`, budget 32000, order 5.
**Scenario:** bomb at a summit; victims under debris and in limousines, fires spreading toward
the castle and the avenue, terrorists hide in a house, shoot from windows (`DamageWindow`), then
flee in a van or on foot (`TerroristEnterCar`, `StartFlight`) — stop them. Rope-lifting
vehicles get `M15LiftWithRope`.
- **Callbacks:** `Start`, `Update`, `OnTimer`, `OnTrigger` (`trigger_terroristhouse`,
  `trigger_limousine`, `trigger_asf`), `OnPhysicsEvent`, `OnCameraTransitionFinished`,
  `OnSquadVehicleArrived`, `OnPersonInjured(Person*)`, `OnHit`, `OnStartBurning`,
  `OnMissionLeft`, `OnPreAction` (Shoot, LiftWithRope), `OnPostAction`, `OnAbortAction`,
  `OnPathFinished`, `GetMissionState`, result texts, `SerializeTo/From`.
- **Success/fail:** fail on `Dead Civils` > 8, `Injured Persons` > 30, terrorist escaped, a city
  building burning, default negative; success default positive + objectives (incl.
  `M15_TERRORISTS_DISARMED`).
- **Engine (94 / 73):** `GameObject.ChangeModel*`, `GetPrototypeName*`, `IsInsideMap*`;
  `Game::PlayEmitter*`, `HasNamePrefix*`; `Vehicle.SetAutoShoot*`, `SetVehicleRole*`,
  `WasStoppedByRoadblock*`, `GetNumPassengers*`, `SetMaxPassengers*`; `Person.GetBehaviour*`.

### `Game/Mission/16.script` — Mission 16 "Fire at open air concert!"
Object `Mission16`, 1079 lines. Map `m16.e4m`, budget 36000, order 17.
**Scenario:** a firework hit the stage; panicking crowd, fire spreading through the forest
toward the campsite and the town, drunk rioters attack units (`MakeRowdyAggressive`), a
spectator on a mast must be fetched with the ladder basket (`PylonManFall` if too slow),
injured at the front gate. Persons get `M16UseShears` instead of `useshears`; `OnCheckCommand`
blocks `EnterHouse` on the virtual house and `M16UseShears` on non-cuttable targets.
- **Callbacks:** `Start`, `Update`, `OnTimer`, `OnTrigger` (`triggerfrontgate`, `triggerpylon`),
  `OnPhysicsEvent`, `OnCameraTransitionFinished`, `OnStartBurning`, `OnStopBurning`,
  `OnSquadArrived`, `OnExplode`, `OnPreAction` (LiftPerson, BasketDown, LinkPerson, Arrest,
  Evacuate, EvacuatePerson, UseEquipment, AskPerson), `OnPostAction` (BasketUp, Negotiate,
  Drop, TurnTo, Pull), `OnPostCommand`, `OnCheckCommand`, `OnAbortAction`, `OnPathFinished`,
  `GetMissionState`, result texts, `SerializeTo/From`.
- **Success/fail:** fail on `Dead Civils` > 7, `Injured Persons` > 40, any `Burning Houses`,
  default negative; success default positive + objectives (incl. `M16_ROWDIES`).
- **Engine (71 / 59):** `GameObject.PushActionLinkPerson*`, `IsInsideMap*`;
  `Person.SetResistance*`, `StopMovement*`; `Vehicle.GetInstallTargetID*`; `Camera::GetTransition*`.

### `Game/Mission/17.script` — Mission 17 "Explosion destroys polar station!"
Object `Mission17`, 1719 lines. Map `m17.e4m`, budget 0 with `transevac="1"`,
`transevacBudget="25000"` (units come by transport aircraft, **likely**), order 9.
**Scenario:** destroyed polar station; injured and buried people, radioactive containers and
contamination (decontaminate), polar bears attack (`EActionFistFight`), unstable ice plateaus
that break in cutscenes, a power failure: start a generator, then use the control box to open
the lab dome lock; debris lifted with crane or rope (`SetRecoverableFlagForDebris`); casualties
must be put into rescue vehicles (`GetNumInjuredInTransports`). Fails if the units left cannot
finish (`IsLackingUnit`).
- **Callbacks:** `Start`, `Update`, `OnTimer`, `OnCameraTransitionFinished`,
  `OnPersonKilled(Person*)`, `OnActionTag` (`fgrr_debris_touched`), `OnPreAction` (Use,
  LiftWithCrane, DropWithCrane, FistFight, LiftWithRope), `OnAbortAction`, `OnPostAction`,
  `GetMissionState`, result texts, `SerializeTo/From`.
- **Success/fail:** fail on too many `Civil deaths`/`Person injuries`, lacking units
  (`M17_LACKING_UNITS`), default negative; success default positive + objectives.
- **Engine (111 / 93):** `Game::IsInTrigger*`, `IsCivilianInTrigger*`, `SetGameSpeed*`;
  `GameObject.SetContaminationArea*`, `SetPhysicsVelocity*`, `GetPhysicsMass*`,
  `EnableBrakeLights*`, `HasBlockedPerson*`; `OpenHouse.OpenDoor*`, `GetEntranceDoorID*`,
  `GetEntrancePosition*`; `Person.IsPolarBear*`, `IsDoctor*`, `IsEngineer*`, `IsFireFighterABC*`,
  `IsParamedicTeam`, `IsContaminated`, `SetHealth`, `SetMaxHealth`; `Vehicle.IsAmbulance*`,
  `IsFirefighter*`, `IsPolice*`, `IsThw*`, `GetTransports*`, `GetNumTransported*`;
  `FireObject/Vehicle.Get/SetEnergy`.
- **Notes:** uses `ScriptInterface::ShowTutorialInstruction*`/`CloseTutorialInstruction*`
  (also 3, 9, 18) for in-mission instructions.

### `Game/Mission/18.script` — Mission 18 "Hi-Jack!"
Object `Mission18`, 2159 lines. Map `m18.e4m`, budget 0, transevac budget 22000, order 16.
**Scenario:** hijacked plane on a desert airport at dusk; tanker cars refuel it
(`path_fuel_car*`, stop refuelling or it takes off along `flightpath`), negotiate with a
psychologist (six negotiation stages, `EActionNegotiate`), guards at the gangway and the door,
a grenade-thrower, storm on the plane, the "Colonel" escapes through a cockpit trapdoor; four
alternative cutscenes (hostage thrown out, bomb, plane rolls, plane burns). Arriving
psychologists lose `EnterHouse` (`OnSquadArrived`) and get it back later in the scenario.
- **Callbacks:** `Start`, `Update`, `OnTimer`, `OnTrigger` (`trigger h3`, `trigger cockpit`),
  `OnSquadArrived`, `OnSquadVehicleArrived`, `OnPostCommand`, `OnPreAction` (Scout, Negotiate,
  Use), `OnPostAction` (EnterCar, LoadUp, Use, Tag, Negotiate, EnterHouse), `OnPathFinished`,
  `OnExplode`, `OnCameraTransitionFinished`, `OnStartBurning`, `OnCheckMoveCollision`,
  `OnPersonInjured`, `OnHit`, `GetMissionState`, result texts, `GetRating`, `SerializeTo/From`.
- **Success/fail:** fail when all doctors (with injured left) or all policemen (with the
  objective open) are gone (`M18_SQUADS_MISSING`), default negative, deaths > 2 or injuries >
  18, fire out of control, a gangster left, plane took off, bomb exploded; success needs the
  plane-burnt flag + default positive + objectives.
- **Engine (130 / 105):** `GameObject.PushActionScoutHouse*`, `SetAnimationTime*`,
  `StopAnimation*`, `GetLookatDir*`, `SetFireObjectBurning`; `OpenHouse.OpenDoor*`,
  `SetDoorCollision*`, `IsCeilingOpen*`, `NumSquadPersonsInside*`; `Person.SetShootAtPsychologist*`,
  `IsEngineer*`; `Game::SetTimeSpeed*`, `ActivateTrigger*`, `FindAvailablePosition*`,
  `GetNumInjuredPersonNotOnTransport`; `Actor.SetTerrain*`.

### `Game/Mission/19.script` — Mission 19 "Accident in motorway tunnel!"
Object `Mission15` (sic), 1389 lines. Map `m19.e4m`, budget 24000, order 13.
**Scenario:** pile-up in a smoke-filled tunnel; breathing apparatus needed, trapped persons in
cars, switch on ventilation at a panel (`EActionUse`), evacuate civilians, part of the ceiling
collapses (cutscene, dust), debris to clear with a salvage vehicle, cars destroyed by fire on
timers. Persons and vehicles get `M19EnterTunnel`.
- **Callbacks:** `Start`, `Update`, `OnTimer`, `OnTrigger` (body commented out),
  `OnPhysicsEvent`, `OnCollision`, `OnCameraTransitionFinished`, `OnStartBurning`,
  `OnMissionLeft`, `OnSquadArrived`, `OnSquadVehicleArrived`, `OnPreAction` (LoadUp),
  `OnPostAction` (Use, Unload, LoadUp), `OnAbortAction`, `OnPathFinished`, `GetMissionState`,
  result texts, `SerializeTo/From`.
- **Success/fail:** fail on default negative or `Civil deaths` > 3; success default positive +
  objectives (incl. `M19_EVACUATE_CIVILS`).
- **Engine (97 / 73):** `Game::GetLastTickDuration*`, `FindFreePosition*`;
  `GameObject.GetPhysicsLinearVelocity*`, `RemoveEquipment*`, `StopBurning`;
  `Person.SetBloodPuddle*`, `Hurt`, `SetLife`, `GetGender*`; `Vehicle.Get/SetSmokeLevelDuration`,
  `GetTransports*`; `Actor.Get/SetUserData*`, `GetTargetPoint*`.

### `Game/Mission/20.script` — Mission 20 "The Big One"
Object `Mission20`, 2575 lines. Map `m20.e4m`, budget 65000, `final="1"`, order 19.
**Scenario:** earthquake: fires, collapsed motorway bridge with people clinging to it, a
skyscraper that collapses (cutscenes, dust), two looter groups (A and B) — then phase 2 on the
same map: a tsunami floods the port (`StartScene2`: plays `mod:Video/mission20b.mpg`, shows a
new briefing, `ScriptInterface::SetMission("ID_20b")`, radar texture `mod:Maps/m20b`), with
people on roofs, sunken cars (dive areas), houses that sink, floating obstacles.
- **Callbacks:** `Start`, `OnTimer`, `OnTrigger` (`highway`, `skyscraper`), `OnCheckCommand`,
  `OnPostCommand`, `OnPreAction` (BasketDown), `OnPostAction` (BasketUp, Dive, PickUp,
  JumpOnPad, EnterHouse, LinkPerson, Negotiate), `OnAbortAction` (FistFight), `OnHit`,
  `OnPathFinished`, `OnHalt`, `OnExplode`, `OnStartBurning`, `OnCheckMoveCollision`,
  `OnCameraTransitionFinished`, `OnPhysicsEvent`, `GetMissionState`, result texts, `GetRating`,
  `SerializeTo/From` (restores phase-2 UI via timer `t_after_serializefrom`).
- **Success/fail:** fail on ≥14 burning houses, default negative, `Civil deaths` > 10, fire out
  of control or a looter left; success only in phase 2 (scene-2 flag) + default positive +
  objectives.
- **Engine (123 / 106):** `ScriptInterface::SetMission*`, `SetRadarTexture*`, `ShowBriefing*`,
  `HideInterface*`; `Audio::PlayVideo*`; `Game::ActivateLiquid*`, `DeactivateLiquid*`,
  `Activate/DeactivateWaitingPoint*`, `RemoveGameObject*`, `SetGameSpeed*`;
  `Camera::SetCameraToLocation*`; `Mission::CloseBlackBars*`; `GameObject.PushActionFistFight*`,
  `PushActionNOP*`, `PushActionLift`, `GetObjectsInRange*`; Weather fog and storm.
- **Reads:** `mod:Video/mission20b.mpg`, `mod:Maps/m20b` (radar `.dds`, present in Data/Maps).

### `Game/Mission/tutorial.script` — Tutorial
Object `Tutorial`, 2422 lines. Map `tutorial.e4m`, budget 5000, campaign.xml `index="21"
tutorial="1"`, no intro video.
**Scenario:** step-by-step tutorial on a training ground: 46 objectives `M21_01`–`M21_46`
(`Lang/objectives.xml`): open/close mission window, move/rotate/zoom camera, open the vehicle
browser, order an RW with an extra firefighter, press Home (jump to entry point), drive to a
target, unload, take a hose, connect to a hydrant, extinguish, order an RTW, open a door with
the engineer, send a firefighter with breathing apparatus into a smoke hall, carry a dummy to a
marker, treat, load into the RTW, send home, scout a house, stun grenade + sniper on a
kidnapper. Background scenes: helicopter, crane lifting a car
(`PushActionExecuteCommand(..., "LiftWithCrane", &car)`), plane; videos on a screen texture.
Each step allows exactly one command (`OnCheckCommand` returns false for any other command than
the current `mAllowedCmd`) and restricts where vehicles may be sent (`OnCheckSendToTarget`
within 150 units of the marker). Uses the `TutorialCommands.script` objects. At the end:
`ScriptInterface::DisableTutorialMode()` and `Game::ScheduleMissionStart(1, true)` (starts
mission 1, **likely**).
- **Callbacks:** `Start`, `IsTutorial()` (returns true), `OnJumpToEntryPoint`, `OnCheckCommand`,
  `OnCheckSendToTarget(Vector*)`, `OnPreCommand`, `OnPostCommand`, `OnHit`,
  `OnCheckMoveCollision`, `OnCameraTransitionFinished`, `OnTimer` (`timer_checkmission` drives
  the state machine `CheckMissionState(time)`), `UpdateCutScene`, `OnPreAction` (FindPath,
  Extinguish, TreatPerson, Use), `OnPostAction`, `OnSquadVehicleArrived`, `OnMissionLeft`,
  `OnPathFinished`, `OnTrigger` (`trigger_field_fire/smoke/dummy/house`), `GetMissionState`
  (succeeded only at the end state), `GetFailReason`, `GetRating`. No serializer (tutorial
  cannot be saved, **likely**).
- **Engine (140 / 124):** almost the whole `ScriptInterface::` tutorial/UI set (Blink*,
  Enable/Show/Hide Navigator, ActionBar, InfoBar, objectives window lock, `EnableTutorialMode*`,
  `DisableTutorialMode*`, `UnlockExit*`, `DidUserHitOK*`, `ShowNotice*` …), `Camera::Enable/Disable*`
  movement/rotation/zoom, `EnableEntryPoint*`, `Game::ScheduleMissionStart*`,
  `SetMapBoundsBlockCamera*`, `SetObjectsSelectable*`, `EnableMultiSelection*`, `CreateObject*`,
  `Audio::PlayTextureVideo*`, `Mission::IsCommentPlaying*`, `RemoveAllObjectives*`,
  `GameObject.Select*`, `Deselect*`, `PushActionExecuteCommand*`, `PushActionDropWithCrane*`,
  `PushActionUnloadTransEvac*`, `Vehicle.AddSquad*`, `Person.SetAutoHealDistance*`,
  `SetMedicalLifeGain`, `Person/Vehicle.EnableAutoTarget*`.
- **Notes:** `OnPreCommand` and `OnPostCommand` are declared `bool` but contain `return;`
  without a value, and `OnPostCommand` has no return at all (CINT accepts; value undefined).
  1, 5, 13 also define `OnPostCommand` as `void` — the engine must not depend on its value.
  Many tutorial texts (`ShowTutorialMessage`) are commented out; the shipping tutorial speaks
  through `Mission::PlayComment` + objectives.

### `Game/Mission/animals.script`
Object `Mission01` (MissionScript). `Start()` calls `Game::LoadMap("base:/Maps/test/animals.e4m")`.
- **OpenEmery:** broken or dead — developer test; not in campaign.xml and the map
  `Data/Maps/test/` does not exist. Only use of `Game::LoadMap` in the base game.

### `Game/Mission/empty.script`
Object `GenericMission` (MissionScript): empty `Start`; `GetMissionState` = failed if
`Mission::IsDefaultLogicNegative()`, succeeded if `IsDefaultLogicPositive()`, else running;
`GetFailReason` = `"UNKNOWN"`.
- **Who:** the exe contains `mod:/Scripts/Game/Mission/empty.script` right after the
  campaign.xml attribute names (`video`, `script`, `order` …) and next to
  `mod:/Maps/default/default.e4m`: **likely** the default `script` of a campaign entry that has
  none (as `default.e4m` is the default map). Whether freeplay or editor test runs also use it is
  **unknown**.
- **OpenEmery:** run unchanged; it documents "default logic" as the fallback rule.


### The `.pscript` files beside the missions

- All 21 `.pscript` (1–20, tutorial) unwrap (container + 3 length-prefixed strings,
  [formats/pscript.md]) to source that is **identical to the `.script` of the same name**
  after undoing the preprocessor rewrite (namespace + `PROCESS_ID`, `class CLASS_X : public
  Base` / `public:`, constructor base initializer, global instance, `#line`). Checked by
  normalising both and diffing: the only difference in every file is the namespace's closing
  `};`. **Confirmed.** No mission has a `.pscript` that differs from its `.script`.
- `PROCESS_ID` in them is 98–105 (98 in most), i.e. each was written in a different session
  where the mission script was the ~98th process started. **Confirmed** (values); that they are
  dumps of one play session each is **likely**.
- The exe contains the format strings `%S/%S/%S.pscript` and `%s%s%s.pscript` next to the
  preprocessor strings (`class `, `CLASS_`, `#line %i`, `namespace %s { const int
  PROCESS_ID=%i;`, `_%s%x%x`, "Script file not found"). So the engine builds `.pscript`
  names itself; the plain string `.pscript` does not occur anywhere else. Whether it **writes**
  them (debug dump of the preprocessed text) or also **reads** them as a cache is **unknown**;
  writing is **likely** (they match the `.script` exactly, campaign.xml and the console only
  name `.script`, and a stale cache would be dangerous). OpenEmery: ignore `.pscript` beside
  a `.script`; load the `.script`. (A file *named* `.script` in pscript layout — BFERF — is a
  different matter and is already handled by the host.)


## Freeplay and the campaign map

- **No base script drives freeplay. Confirmed:** the base game ships no `fp_freeplay.script`,
  `fp_challenge.script`, `mp_freeplay.script` or `mp_challenge.script`. The exe names exactly
  these four (`mod:Scripts/Game/Mission/<x>.script` as UTF-16 path plus the console command
  `run mod:Scripts/Game/Mission/<x>.script`), next to the maps `freeplay.e4m`,
  `multiplayer.e4m`, `campaign.e4m`. **Likely:** for each mode the engine checks whether the
  file exists and runs it with the console `run` command if it does — mods (BFERF, KH) ship
  `fp_freeplay.script` etc. to add their own freeplay logic; in the base game nothing is run.
- **Freeplay events are engine code. Confirmed** from `logfile.txt` ("Loading parameters for
  event EFPEventCarAccident" … for ~24 `EFP*` classes; "Freeplay: car accident found" while
  scanning the map) and exe strings (`EFreeplay::SerializeFrom`, `ID_FREEPLAY_EVENT_*` for ~60
  event kinds, `reloadfreeplayparameters` console command).
- **Parameters** (exe UTF-16 paths, **confirmed** names): `mod:Specs/freeplayparameters.xml`
  (per-event parameter roots; "Event root not found in freeplayparameters.xml"),
  `fp_params_endless.xml` / `fp_params_challenge.xml` (+ `_mp`, `_2_mp`, `_3_mp` for 2–4
  players): event frequency, budget/earnings, buy/sell factors, start time, rating limits and
  counter weights (the same counter names as the missions: `Burning Houses` 15, `Burning
  Objects` 8 …), score per event; `freeplaybase.xml` / `freeplaybase_mp.xml`: starting vehicle
  pool by prototype and count. `_d` variants (`freeplaybase_d.xml`, `fp_params_*_d.xml`) are
  not referenced by any string in this exe (deluxe edition leftovers, **likely**).
- **Campaign map between missions:** `campaign.xml` entries with `hasCampaign="1"` and
  `Specs/campaign_params.xml` (per-mission `<Mission index>` blocks with event wait times and
  limits) — freeplay-style events on `campaign.e4m` before each mission, also engine-driven
  (**likely**; no script involved). campaign.xml also lists three deluxe missions
  `d01`–`d03` (`specialMission="1"`) whose maps and scripts are absent from this install.
- **BFERF:** replaces `Specs/campaign.xml` with only "BFE Tutorial" (index 1, its own `1.script`)
  and the base tutorial (index 21) — base missions 2–20 are unreachable in BFERF (**confirmed**
  from the file); it ships its own `fp_freeplay.script`, `mp_freeplay.script`,
  `mp_challenge.script`.
- **OpenEmery:** freeplay events, event parameters and scoring must be engine features driven
  by these XML files (`replaced by` our own freeplay system, data-compatible); the four
  `fp_*/mp_*` script names must be run when a mod ships them.


## Start-up and editor scripts

### `startup.script`
Objects: none — global functions `SetGFXFeatures()`, `bool OnLoad()`; enum `FXBitSet`.
- **What:** runs once at engine start (exe string `run base:/Scripts/startup`, **confirmed**;
  `logfile.txt` line 9 shows its `System::Log` output "Graphics system: NVIDIA ..." right after
  "Init Scriptscheduler", **confirmed**). Reads the GL vendor/renderer/extension strings and
  sets graphics feature flags by substring search: `GLSL` (has "shading_language"),
  `FragmentShader` ("fragment_shader"), `PBuffer` ("NV_render_depth" or "ARB_depth_texture"),
  `VBO` ("vertex_buffer_object"); `Bloom` = GLSL and FragmentShader; `Shadows` =
  FragmentShader and PBuffer. Then `Process::Kill()` ends its own process; `OnLoad` returns true.
- **Who / Trigger:** engine at start-up (`OnLoad`), base: path, so mods cannot replace it
  (**likely**, path is `base:` not `mod:`).
- **Engine functions:** System: `GetGFXVendorString*`, `GetGFXRendererString*`,
  `GetGFXExtensionsString*`, `SetGFXFeatureFlag*`, `Log`; Process: `Kill`; strings: `StrFind`.
- **OpenEmery:** not needed — our renderer decides its own features;
  the host should still be able to run it harmlessly (return plausible strings, accept the
  flags, ignore them). If we ever map the flags to settings: Bloom and Shadows toggles.
- **Notes:** shows the non-object script form: global `OnLoad()` (exe also has `OnUnload()`
  and global `OnThink()` strings next to it). Every script is a "process" with a
  `PROCESS_ID`; `Process::Kill()` ends it.

### `Editor/Terrain/noise.script`
Objects: `Noise` (EditorScript)
- **What:** fills the whole 513×513 terrain height map with random heights 0–1023 in one
  `AddTerrainBitmap(0,0,513,513,map)` inside a `BeginTerrainPaint`/`EndTerrainPaint` pair, in
  its first `OnThink()`, then kills itself.
- **Who / Trigger:** editor (`Em4.exe -editor`): the exe lists `base:/scripts/editor/%s/*.script`
  and runs `base:/scripts/editor/%s/%s`, so each subfolder (`Terrain`, `Tools`) is a menu of
  scripts, one run per click (**likely**). Constructor runs on start, `OnThink()` every frame
  until `Process::Kill()` (**likely**).
- **Engine functions:** Editor: `BeginTerrainPaint*`, `AddTerrainBitmap*`, `EndTerrainPaint*`;
  Math: `rand`; Process: `Kill`.
- **OpenEmery:** run unchanged once the editor exists (goal 6); low priority.
- **Notes:** member array `unsigned short Map[513*513]` (≈526 KB) inside the script object —
  CINT must allocate large objects. Confirms the editor terrain grid is 513×513 samples
  (**likely** for every map) and heights are 10-bit-ish values (range the editor accepts:
  **unknown**).

### `Editor/Terrain/random_terrain.script`
Objects: `RandomTerrain` (EditorScript)
- **What:** in the constructor: 200–699 random brush strokes; each picks a mode
  `(ETEditMode)(rand()%3)`, strength 1000–10999 and size 5–104 (soften: strength ×4–11 and
  size ×2), one of the brushes `base:/Textures/Brushes/08|05|06|10.tga`, and paints at a
  random point of 0–512. Then kills itself.
- **Engine functions:** Editor: `ChangeTerrainMode*`, `SetTerrainBrushStrength*`,
  `SetTerrainBrushSize*`, `SetTerrainBrush*`, `TerrainPaint*`, `Begin/EndTerrainPaint*`;
  Math: `rand`; Process: `Kill`.
- **Reads:** brush textures `base:/Textures/Brushes/*.tga`.
- **OpenEmery:** run unchanged with the editor.
- **Notes:** implies `ETEditMode` values 0, 1, 2 are three paint modes including
  `TERRAIN_RAISE` and `TERRAIN_SOFTEN` (a third, probably lower; order and values
  **unknown**). Note the name clash: `TERRAIN_*` is also the terrain-class enum for movement.

### `Editor/Terrain/soften.script`
Objects: `Soften` (EditorScript)
- **What:** one soften stroke over the whole map (size 513, strength 32768, brush
  `00.tga`, at 256,256), then restores brush size 20 and kills itself. Engine functions and
  status as random_terrain. **OpenEmery:** run unchanged with the editor.

### `Editor/Terrain/star.script`
Objects: `Star` (EditorScript)
- **What:** draws a raised 8-armed star in the middle of the map (raise mode, size 20,
  strength 3000, brush `04.tga`, points every 5 samples from 192 to 320 along both diagonals,
  the vertical and the horizontal), then softens along the same lines (strength 40000, brush
  `00.tga`, every 10). Kills itself. Demo/test tool. **OpenEmery:** run unchanged with the editor.

### `Editor/Tools/sprayer.script` (+ `sprayer.xml`)
Objects: `Sprayer` (EditorScript)
- **What:** "object sprayer": while the user drags to place an object, keeps placing copies of
  the currently selected prototype at the cursor, each with a random yaw, whenever the cursor
  object has moved at least *spacing* from the last placed copy.
- **Setup:** constructor boosts its own process to `PRIORITY_REALTIME`
  (`Process::Boost(PROCESS_ID, ...)`), loads dialog `base:/Scripts/Editor/Tools/sprayer.xml`
  ("Sprayer"), ticks the "Active" checkbox and shows it. `sprayer.xml` (UTF-16LE dialog, 181×146):
  checkbox `Active` ("Sprayer active"), editbox `Units` (default "1000") with labels "Spray
  every" / "cm", button `Quit` ("Quit sprayer").
- **Callbacks:** `ScriptResult OnPlaceObject(float x,y,z)` → sets "placing" when active;
  `ScriptResult OnObjectPlaced()` → clears it; both return `CONTINUE` ("continue with other
  scripts", so several editor scripts can chain on one event, **likely**). `void OnThink()` —
  drains dialog events (`GetEvent` until false; `SDE_CLICKED` on `Quit` → delete dialog and
  kill), then if placing: spacing = `atof(Units)/2` (min 1), `GetMousePrototype()`,
  `Input::GetFloorPos`, `GetMouseObject()` position; place with `PlaceObject(proto,x,y,z,yaw,0,0)`.
- **Engine functions:** Editor: `LoadDialog*`, `GetMousePrototype*`, `GetMouseObject*`,
  `PlaceObject*`; UI (dialog): `SDialog.CheckboxSetChecked*`, `CheckboxIsChecked*`, `GetEvent*`,
  `GetControl*`, `GetCaption*`, `Show*`; Input: `GetFloorPos*`; Math: `atof`, `dist`, `rand`;
  Process: `Boost*`, `Kill`; objects: `IsValid`, `GetPosition`.
- **Reads:** `base:/Scripts/Editor/Tools/sprayer.xml`.
- **OpenEmery:** run unchanged with the editor (needs the script dialog system).
- **Notes:** a function-local `static float lx,ly,lz` remembers the last point (CINT statics in
  member functions). The value is halved before use: either the field is a diameter or world
  units are not cm (**unknown**). Pitch/roll variance members exist but are unused (commented
  out). The exe also has `OnFloorClicked(float,float,float)` for editor scripts; no base script
  uses it.
