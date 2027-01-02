# The original's scripts: what they do and what OpenEmery needs

Most gameplay of Emergency 4 lives in the C++ `.script` files that CINT runs, not in the
engine ([behaviour.md](behaviour.md)). This page says how the engine calls those scripts,
which of them OpenEmery must run and which it can drop, and which engine functions to
implement first. Surveyed 2026-12-15.

- Per-script details: [scripts-base.md](scripts-base.md) (the 125 base game scripts) and
  [scripts-bferf.md](scripts-bferf.md) (the 95 BFERF v1.0.2 scripts). KH is not surveyed;
  where it replaces a BFERF script outright is listed [below](#kh-against-bferf).
- Facts about the original are marked **confirmed** (the scripts or data plainly show it),
  **likely** or **unknown**. What an engine call really does is inferred from its name and
  how scripts use it, so it is **likely** at best. Mod scripts are summarised, never copied.
- `*` after a function name: still a stub in our host (not in
  `src/script/legacy_api_implemented.txt` on 2026-12-15).
- Counts come from `tools/script_survey.py` (per-script API calls with stub marks, which
  prototypes and maps list each command, callback signatures) and `oe-tool scripts`. They
  scan source text, so a method name is sometimes counted for the wrong class.

## In short

- **Almost every script is needed.** Of the 125 base and 95 BFERF scripts, only the start-up
  script, the editor scripts, the `.pscript` caches and a few dead mission commands and mod
  leftovers can go. Everything else must run unchanged on CINT
  ([list](#what-openemery-needs-and-what-it-does-not)).
- **Three host problems came before any engine function; all three are fixed**
  (2026-12-15):
  1. **String comparison** (fixed). All 21 mission scripts dispatch their callbacks with
     `switch (name) { case "x": … }` or `name == "x"`. Upstream CINT compared the addresses,
     so no mission timer, trigger, action or command hook fired. The original compares
     `char*` by content (**confirmed** that it must: many case labels, such as `case
     TIMER_HINT2:`, are `const char[]` arrays, which no address can match). Our CINT now
     compares two non-null `char*` with `strcmp` in `==`, `!=` and `switch`, interpreted
     and in bytecode; a null `char*` is still a pointer (third_party/cint/README.md, change
     17; test `tests/script/scripts/string_compare.script`).
  2. **Command names ignore case** (fixed). Scripts, prototypes and XML spell the same
     command differently in dozens of places (`VcmdAlarm` / `VCmdAlarm`, `"extinguish"` /
     `Extinguish`, `GetFlashGrenade` / `GetFlashgrenade`); BFERF's turnouts and automatic
     siren rely on it. The host finds a command script by
     name with the exact spelling first, then ignoring ASCII case
     (`LegacyScriptHost::find_command`); `AssignCommand`, `HasCommand`, `RemoveCommand`,
     `EnableCommand`, `IsCommandEnabled`, `DisableAllCommands` and
     `ScriptInterface::Set/IsCurrentCommand` compare names without case. Reassigning a command succeeds
     without moving it or changing its enabled state, even after `DisableAllCommands`. A name that no
     script declares does nothing in `EnableCommand` and `SetCurrentCommand`, and is kept as
     a flag by `AssignCommand`, so `HasCommand` finds it. The commands of an object live in
     the simulation ([sim.md](../sim.md#commands-of-an-object)); map objects start with their
     map `cmds` list. Still to do with the command dispatch: `ExecuteCommand`,
     `PushActionExecuteCommand` and the prototypes' `<commands>` lists must look names up
     the same way.
  3. **Command settings are recorded** (fixed). Every `CommandScript::Set…`, `Add…` and
     `Remove…Restriction` call is stored per command (`oe::script::CommandSettings`, read
     with `LegacyScriptHost::find_command`), including calls made inside callbacks; a
     setting no script set stays empty. They were the most-called stubs (`SetValidTargets`:
     85 base and 154 BFERF calls). Their masks use the enum values of `Em4.exe`, where
     `ACTOR_*`, `RESTRICT_*` and `CPE_*` are bit flags; the SDK's numbering was wrong
     ([engine.md](engine.md#the-sdk)).
- **BFERF runs on the action queue.** Its state lives in hidden "flag" commands
  (`AssignCommand`/`HasCommand`/`RemoveCommand`: more than 750 calls in `Bieberfelde.script`
  and `Equipment.script` alone) and its control flow in commands that queue commands
  (`PushActionExecuteCommand`: more than 670 calls there, with `childID` as a step number).
- **Freeplay.** The base game's freeplay has no script: its events are engine classes driven
  by `Specs/fp_params_*.xml` and `freeplaybase*.xml` (**confirmed**: no base script, the
  `EFP*` event names are in the exe). BFERF adds a script layer on top of those events
  (`fp_freeplay.script` and the 152 objects of `Bieberfelde.script`).

## How the engine calls scripts

### Kinds of script and how they are found

| Kind | Where | How it starts | Callbacks |
|---|---|---|---|
| Command (`CommandScript` object) | `mod:/Scripts/Game/Command/*.script` | object looked up **by name** when a prototype, map object or script names the command | [below](#command-scripts) |
| Mission (`MissionScript` object) | the file named per mission in `Specs/campaign.xml` | the engine loads the map, then calls `Start()` (**likely**) | [below](#mission-callbacks) |
| Freeplay | `mod:/Scripts/Game/Mission/fp_freeplay.script`, `mp_freeplay.script`, `mp_challenge.script` (names fixed in the exe, **confirmed**) | `run <file>`, then the global `bool OnLoad()`; plain functions, no object | `OnLoad()`; `OnUnload()` and `OnThink()` exist as exe strings, unused by these mods |
| Start-up | `Data/Scripts/startup.script` | run at start (**confirmed**, `logfile.txt`) | global `OnLoad()` |
| Editor (`EditorScript` object) | `base:/Scripts/Editor/<folder>/*.script` (base folder only) | the editor's tool menu | [below](#editor-callbacks) |

Every script runs as a "process": it has a `PROCESS_ID`, may end itself with
`Process::Kill()`, and the exe logs "Process %s (%i) started/terminated" (**confirmed** from
strings). How the original schedules processes is **unknown**; our host runs each call to its
end.

**How a callback is invoked.** The exe holds one `printf` format per callback, such as
`%s.OnTrigger("%%s", (Actor*)%%d);` and `%s.PushActions((GameObject*)%%d, (Actor*)%%d,
(int)%%d);` (**confirmed**, exe strings). The engine **likely** formats a C expression with
the object name and the argument values and lets CINT evaluate it: string arguments then
reach the script as string literals and pointers as integers cast back. The format for
`OnLoadUp` lacks a `(`, so that callback **likely** never worked.

### Command scripts

Each command is one global object, shared by every unit and player (**confirmed**: the
preprocessor creates exactly one instance per object). Its constructor sets metadata; it has
up to five callbacks:

| Callback | Signature | Defined by | Role |
|---|---|---|---|
| `CheckPossible` | `bool (GameObject *Caller)` | 44 of 100 base, 245 of 510 BFERF objects | is the button usable for this unit; false shows it greyed out, still in its place and still pressable (**likely**, [below](#pressing-a-button)); missing = usable |
| `CheckGroupVisibility` | `bool (GameObject *Caller)` | 32 base, 29 BFERF | which member of a command group fills the group's one button slot |
| `CheckTarget` | `bool (GameObject *Caller, Actor *Target, int childID)` | all | is this target valid for this unit; runs on hover (**likely**) |
| `PushActions` | `void (GameObject *Caller, Actor *Target, int childID)` | all base, 409 BFERF | carry the command out: queue actions, or change state at once |
| `PushActionsWithPosition` | `(GameObject*, float, float, float)` | none in base or BFERF; 9 in Montana | a command queued with `PushActionExecuteCommand(mode, name, Vector&)` calls this instead of `PushActions`, without `CheckTarget` ([911 checks](#command-checks-in-911)); Montana station starts loop without it |

The setters describe the command to the engine; the host records them
(`oe/script/legacy_commands.hpp`). Their meaning, **likely** from how the scripts use them:

| Setter | Meaning | Calls (base / BFERF) |
|---|---|---|
| `SetValidTargets(ACTOR_* mask)` | actor types the command can target (floor, object, house, open house, vehicle, person, virtual) | 85 / 154 |
| `SetRestrictions(RESTRICT_*)`, `SetRestrictions2` | engine pre-filter on the target before `CheckTarget`: burning, injured, arrested, linked, `OF_*` flags, hydrant. `RESTRICT_SELFEXECUTE`: acts on the caller itself | 55 / 131 |
| `SetPossibleCallers(ACTOR_*)`, `SetPossibleEquipment(EQUIP_*)` | caller must be this type / hold this equipment | 33 / 71, 13 / 15 |
| `SetPossibleExists(CPE_*)` | button only while such a thing exists on the map (an injured person, a free ladder truck, a locked house…); replaced script code that called `Game::Exists…` | 20 / 14 |
| `SetNeedsCarWithFlagSet(OF_HAS_*)` | button only while some vehicle carries that equipment | 8 / 7 |
| `SetNeedsConnectedHose(CFN_*)` | `CFN_NEEDED`: a hose holder must have it connected; `CFN_FAIL`: not while holding a connected hose | 8 / 5 |
| `SetGroupID(id)`, `SetGroupLeader(bool)` | a group shares one button slot; the leader owns it. Built-in `CGROUP_*` and mod numbers (BFERF uses 20, 22, 23, 29 to hide flag commands) | 40 / 243, 16 / 45 |
| `SetPriority(int)` | ranks commands that accept the same click (default actions, below) | 44 / 97 |
| `SetDoubleClickable(true)` | candidate for the default action on the unit itself | 20 / 6 |
| `SetSelfClickActivation(true)` | pick this command when clicking the selected caller | 10 / 6 |
| `SetActivationByLeftClick(true)` | **unknown** (commented out in base; one BFERF `zoom` command) | 0 / 1 |
| `SetKeepAsCurrentCommand(true)` | stays the active command after use (Extinguish, Cool, AimedShot) | 3 / 4 |
| `SetDeselectCaller(false)` | the unit stays selected after the order (so the default **likely** deselects) | 25 / 9 |
| `SetHighlightingEnabled(false)` | no highlight of the target under the cursor (ground clicks) | 10 / 4 |
| `SetIcon`, `SetCursor` | button icon and mouse cursor; names are matched without case (**likely**) | 33 / 257, 36 / 190 |

Of these OpenEmery applies `RESTRICT_SELFEXECUTE` and `RESTRICT_PULLABLE` (the target needs
`OF_PULLABLE`); the others are left to `CheckTarget`.

Scripts also call `SetPriority`, `SetIcon` and `SetCursor` inside `CheckPossible`,
`CheckTarget` and `PushActions` (**confirmed**: EnterCar raises its priority from 200 to 2000
while the priority key is held; GoHome returns 105 instead of 0 when an ambulance carries a
patient; Shoot drops to −700 on squad cars; UseAxe changes its cursor per door). The object is
shared, so the engine must read these values right after each callback, for that unit.

#### The command bar

OpenEmery starts from the selected unit's assigned commands and filters by
`SetPossibleCallers`. Groups 0 and 100 keep individual buttons. For each other group,
the first enabled member passing `CheckGroupVisibility(Caller)` gets the slot. If none
qualifies, the group leader gets it if present. Typical pairs have complementary
conditions (LightOn/LightOff, DrawWeapon/HolsterWeapon, AttachFireHose/RemoveFirehose,
Lift/UnloadPerson, PickUp/Drop, Pull/StopPull, Install/Deinstall, Arrest/ReleaseArrested…).

For an enabled button, `CheckPossible(Caller)` can grey it out without removing it
or changing the group representative (see [pressing a button](#pressing-a-button)).

With several units selected the bar shows the commands all of them share
([behaviour.md](behaviour.md#in-game-interface-hud)). Hidden flag commands never show: BFERF
keeps them off the bar with a private group ID, or with a `CheckPossible` that is always false
and no picture at all (its five such commands have none, so the greyed button has nothing to
draw); KH ships a `_disable` picture only for the two of its 148 always-false commands that it
means to show (`DLKAction3`/`4`) and for `FOXA_1`, whose only picture is `FOXA_1_disable.dds`.

#### Targeting and running a command

1. **Hover.** With a command active, for the actor under the cursor the engine **likely**
   filters by `SetValidTargets` and `SetRestrictions`, calls `CheckTarget(Caller, Target,
   childID)` and shows the command's cursor if the target is valid. That this runs on hover
   is **likely**: AimedShot switches the scope overlay on inside `CheckTarget`, and two
   mission commands write to the log on every call.
2. **Arguments.**
   - `Caller` is the selected unit, a person or a vehicle.
   - `Target` is the clicked actor. A click on bare ground arrives as a **non-null but
     invalid** `Target`, and the point is read with `Game::GetCommandPos()` (**confirmed**:
     several scripts depend on it). Some scripts still test for a null `Target`.
   - `childID` is the clicked part of the target: the door of a house (UseAxe) and, passed on
     to `Commands::CheckMoveConditions` and `PushActionUseEquipment`, **likely** other
     children. Scripts that queue commands themselves use it as a free integer (below).
   - Scripts wrap the pointers in typed handles (`Person p(Caller)`, `Vehicle v(Target)`,
     `OpenHouse h(Target)`). A handle of the wrong kind must simply be invalid with neutral
     getters: several scripts use that as their type test.
     That includes the functions inherited from `GameObject`: Montana's `MoveTo` queues
     `DummyStartEngine` for walking people too, which stops at `Vehicle(Target).HasCommand("MoveTo")`.
     With a live handle it assigned the command to the person, where it won the click on a truck
     over `PcmdPutAnimalInCar`.
3. **Click.** For each selected unit the engine calls `CheckTarget` and, if it returns true,
   `PushActions` with the same arguments **immediately after**. This is a **confirmed**
   requirement: about 25 base and BFERF commands store results of `CheckTarget` in object
   members and read them in `PushActions` (MoveTo's `MoveResult`, EnterCar's target position,
   Extinguish's ladder-truck flag). Nothing may call the same command object in between, not
   even a hover.
4. **Mission hooks.** A running mission can veto the command with `bool OnCheckCommand(const
   char *Command, GameObject *Caller, Actor *Target)` and hears about it through
   `OnPreCommand` / `OnPostCommand` (same arguments). The order **likely** is OnCheckCommand →
   CheckTarget → OnPreCommand → PushActions → OnPostCommand (**unknown** beyond the names).
5. **Afterwards** the unit is deselected unless `SetDeselectCaller(false)`, and the command
   stops being the active one unless `SetKeepAsCurrentCommand(true)` (**likely**).

Most `RESTRICT_SELFEXECUTE` commands (LightOn, EmptyCar, GoHome, DrawWeapon, Stop, WaterOn…) test
`Target == Caller` in `CheckTarget`. Pressing their button runs them on the unit at once,
without a target click; so do other commands that accept the unit itself (next section).

**Inferred from scripts and play reports.** A self-executing command that explicitly
includes `ACTOR_FLOOR` in `SetValidTargets` also competes for right-clicks on
the ground and the other listed target types. Its button still acts on the caller.
Self-executing toggles with no such declaration remain confined to the caller.
In AUBMP and FUBMP, deploying a powered light mast disables movement and assigns
`TurnLM`. A ground click gives the Aim cursor and turns on the separate mast
object facing `Game::GetCommandPos()`. Pressing the button instead folds the
mast and restores movement. AUBMP waits two seconds for deployment before
accepting a new direction. The installed-script tests use `OE_GAME_DIR` with
`OE_AUBMP_DIR` or `OE_FUBMP_DIR`.

#### Pressing a button

**Rule** (**likely**, read from the scripts and screenshots of the original from 2026-12-18; no
script or document states it): pressing a command button offers the unit itself as the
target. The command's target types (`SetValidTargets`) must allow the unit's own type, or the
command declares none, or it is `RESTRICT_SELFEXECUTE`; then `CheckTarget(Caller, Caller, 0)`
runs, and if it passes, `PushActions(Caller, Caller, 0)` runs at once and the command is not
left picked. Otherwise the command becomes the picked one and waits for a click on the world.
`CheckPossible` returning false does not stop the press: it only greys the button out.

Evidence that the unit is offered as target:

- Nearly every targeted command of the base game refuses `Target == Caller` explicitly in
  `CheckTarget` (MoveTo, EnterCar, FlyTo, Heal, Extinguish …). That test only makes sense if
  the engine does offer the caller, and these are exactly the commands that must wait for a
  target.
- Base commands without `RESTRICT_SELFEXECUTE` whose `CheckTarget` accepts the caller act on
  the press: BasketUp, BasketDown, UnloadPerson, ReleaseArrested, SendDog, RemoveFirehose,
  ShipDropWater. BFERF has dozens written only for that, `CheckTarget` true exactly when the
  target is the caller (estop, eboost, `To_KH_0`–`3`, the `LZA_*`, sichten, VcmdRoof,
  Radarfalle_Abbauen …).
- BFERF *Fahrzeuge initialisieren* (`VCmdStartInit`) declares no targets, its `CheckTarget`
  is always true, and a screenshot of the original shows it working on the press.
- BFERF *Fahrzeug alarmbereit machen* (`VCmdAlarm`) has its `SetValidTargets` and
  `RESTRICT_SELFEXECUTE` commented out; its `CheckTarget` takes floor or street (priority 1000,
  so it is also the vehicle's default right-click on the ground: the HLF screenshot shows its
  cursor there) and otherwise only the vehicle itself. It runs on the press in the original.
- KH's equipment commands (`GetFirehose` …, `FoxEquipHelper::CheckTarget`) accept the
  firefighter itself when Shift is not held and `childID` is 0, and then find a vehicle on
  their own; with Shift they want a vehicle clicked. Their target types include
  `ACTOR_PERSON`.

Evidence that the target types filter the unit itself: every double-clickable command of the
base game, BFERF and KH lists its caller's own type, and BFERF's `aggregat` (vehicle or object,
`CheckTarget` always true) is a "get equipment" button of persons that must wait for a vehicle.

**Greyed buttons.** In the debug desk screenshot (092415) `VCmdDebug` (`CheckPossible`: Shift
held) and `BombEvacCounter` (Ctrl held) show their disabled pictures in their places; nothing
disabled them with `EnableCommand`. In 092527 a police car with two free seats shows BFERF's
`VcmdPatrol_Path2` greyed (its `CheckPossible` wants no free seat and sets the icon
`patrolpath02disabled`), yet the click worked: the car took path 2. The picture is the same
either way (`patrolpath02disabled_normal.dds` and `patrolpath02_disable.dds` are byte for byte
the same file), so the icon is not what greys it. Whether a button disabled with
`EnableCommand(…, false)` can be pressed is **unknown** (OpenEmery refuses it).

**Status line** (**likely**, screenshots 092119, 092415, 092423, 092451, 092527): it reads
"<unit> - <label>", where the label (`SetCommandName`, from `Lang/<lang>/command.xml`) is that of
the command a click on the world under the pointer would run: the picked one where it accepts
the target, else the default action. Hovering a button only shows its tooltip, and over the
interface the last answer from the world stays (092527 reads "Bieber 20/22 - Bewegen" with the
pointer on *Streifenpfad 2*). With the debug desk's *Objekt anzünden* picked, a tree under the
pointer shows "Debug Leitstelle - Objekt anzünden".

#### Command checks in 911

The [911 checks](behaviour.md#911-compatibility-measurements) supplied a valid
caller and a known command with logging callbacks. The two direct calls used
a session allowing immediate execution. The queued checks varied position
versus actor, target checking on or off, and acceptance or refusal.

| Entry | Observed callback order |
|---|---|
| Direct, caller only | `PushActions` with no target and child 0 |
| Direct, actor supplied | `PushActions` with that target and child 0 |
| Queued actor, checks enabled | `CheckTarget` once, then `PushActions` only on acceptance |
| Queued actor, checks disabled | `PushActions` only |
| Queued position | `PushActionsWithPosition` only |

No case called `CheckPossible`. The queued actor kept child 42 through
both callbacks. The direct entry has a session restriction and can reject
multiplayer execution before looking up the command. The two direct forms
do not establish how KH's extra fourth argument behaves.

Separate checks isolated candidate selection with controlled input order.

- Group numbers sort ascending, preserving assignment order within each
  group even when priorities are reversed.
- The ordinary comparison kept the first of two 2000s. With −100000
  and −100001 neither won. A lone −200000 ran through the single-candidate
  shortcut. Double-click chose the first eligible entry even at 100 versus 105.
- An accepted current movement command won over both 2000 and 3000.
  On refusal, 3000 won. On a self click with self activation, the first
  possible caller needed no target check. With self activation off, the
  same caller was checked against itself.

These checks do not count how many times the interface initiates a search
during hover or button press.

For movement, 72 combinations covered six insertion modes, three target
forms, the move flag and hose attachment. All connected cases selected
hose movement. Without a hose, changing the flag selected a different
route request for a position. Both actor and ID forms still used the
actor route and forwarded the requested target point. The resulting
path and final approach remain open.

#### Default actions

The server uses `choose_command` for hover and for a default order. It chooses one
command for the whole selection. Each caller still gets its own target check before
`PushActions`. A caller that cannot take the target skips the order.

When the selection has no command in common for a click (a vehicle that drives and one that
flies), each unit runs its own default instead. A command picked by self-click activation is
skipped then, since picking takes the whole selection. The hover asks at most the first 8
units one by one. A unit list from a client is taken once per unit and at most 512 units.

- **Movement.** On bare ground OpenEmery gives a single enabled movement mode
  (`MoveTo` or `FlyTo`) first choice. With both modes enabled, neither gets that
  preference. On an actor, movement competes by priority, even when the actor
  accepts walking. For example, `EnterCar` (5000) beats `MoveTo` (350)
  on a fire engine. An explicitly picked command always gets the first target
  check. If a picked movement command refuses, context selection continues.
  A refused non-movement command does not fall back to another action.
- **Other candidates.** Ordinary groups supply their representative. Ungrouped commands
  and equipment commands compete individually, with equipment evaluated last. At least
  one caller must pass the availability and target checks. Read priority after the
  script has checked the target. A single candidate runs directly. With multiple
  candidates, the highest signed priority above −100,000 wins and ties keep the first
  candidate. For example, AttachFireHose (220) beats EnterCar (200) when both qualify.
- **Right-click on a selected unit.** The server uses each caller as its own target.
  `SetSelfClickActivation(true)` lets a possible command enter the comparison without
  testing its own caller as a destination. If it wins, the command becomes current
  and waits for a target. Other commands can run immediately. A loaded ambulance can
  raise GoHome to 105 in `CheckTarget`, ahead of EmptyCar at 100.
- **Double-click.** The viewer selects just the clicked unit and uses the first eligible
  command with `SetDoubleClickable(true)`. No priority comparison is needed.

- **Right-click on the map.** The active command runs, by default `MoveTo` (base: no priority
  set, **likely** 0, the fallback; BFERF's `move.script` sets 200). MoveTo accepts floor, objects, virtual objects, houses and open
  houses and hands the decision to `Commands::CheckMoveConditions`, whose `MoveResult` says
  walk there, into a house, from house to house or out of a house, and whether to uninstall a
  vehicle or lower a ladder basket first. MoveTo then queues the moves, with the hose when one
  is connected, and switches the lights back on for a vehicle that had them on.

#### As OpenEmery runs them

`oe/script/legacy_command_dispatch.hpp` (`command_bar`, `check_target`, `run_command`,
`default_command`), called on the simulation thread by the viewer. Where the original's rule is
unknown, this is our reading of the data; each such point is in the
[questions](#open-questions).

- **Bar.** Per unit: its enabled commands in their order (the saved list for a placement or
  prototype defaults for a spawn, followed by commands granted at run time), dropping
  flags (commands without a script), those whose `SetPossibleCallers` excludes the unit,
  those that need equipment the person does not
  hold (`SetPossibleEquipment`: the simulation keeps no equipment yet, so every person holds
  none and those commands stay hidden). A command whose `CheckPossible` returns false keeps
  its place and shows greyed out (`CommandButton::possible`); a command the world has disabled
  shows its disabled picture too. For an ordinary group, the first enabled member in list
  order passing `CheckGroupVisibility` represents the group. If none qualifies, the leader
  is the fallback. Only then does `CheckPossible` determine whether the enabled button is
  greyed out. A later usable member cannot displace a visible greyed button.
  **Order** follows ascending group number, with ties in assignment order. `SetPriority`
  does not sort buttons. Ungrouped commands (`CGROUP_DEFAULT` = 0) precede positive groups,
  which keeps KH's ungrouped tab buttons (`FOXEG1`–`3`) and a unit's
  `MoveTo` in front, where they would otherwise move whenever a tab shows a different number
  of items. A command removed and assigned again comes back to its group's place. With
  several units: the commands all of them have, in the first unit's order. Group 100
  (`CGROUP_GETEQUIPMENT`: GetExtinguisher, GetAxe, GetShears…) goes to the navigator's
  equipment row (`buttonEqu0`–`9`, **likely**), the rest to the 5 × 4 grid. The button shows
  `UI/Game/Icons/Commands/<icon>_normal|_over|_mousedown|_disable.dds` (`SetIcon`, else the
  command's name in lower case). A command whose picture is missing or blank (the `_disable`
  one for a greyed button, the `_normal` one otherwise; blank is less than 1 % of it visible:
  KH's `sendto` has two faint texels) takes no slot: mods hide
  commands that way and use such commands to keep notes about a person (**confirmed** by
  play observation for blank pictures, 2026-12-16; missing pictures **likely**). The status line shows its
  text from `Lang/us/command.xml` (`SetCommandName`), e.g. "FWM - Move", for the command a
  click under the pointer would run ([status line](#pressing-a-button); the server's `Pointer`
  answer carries the label).
- **Against the original** (screenshots 092415 and 092423, BFERF's debug desk `10_00_00`,
  2026-12-18). The desk starts with `MoveTo`, `GoHome` and `VCmdInit`; `VCmdInit` rebuilds it with
  `DUMMY_INIT` (group 20), `VCmdDebug` and the 28 commands of its `10_00_00_ac_*` list. The
  original's grid matches our order where it can be read: the equipment toggle first, then the
  ungrouped commands in list order (`bmaeinsatz`, `EMA_A`, `Vermisst`, `GenRD`, `Demo`,
  `Bombenfund`, `Ruhestoerung`, `Pretteinsatz`, `Feueinsatz`, `Mord`, `KT_Start`, `Gefahrgut`,
  `Betrunken`, `Oelspur`, `Zoom`, `BombEvacCounter` greyed, `EBox`); the list's entries without a
  script (*Baum umgestürzt*, *Verkehrsunfall*) take no cell. Its equipment page holds the group
  100 commands in list order (`estop`, `estart`, `eboost`, `DeleteFahrzeug`, `soundDebug`,
  `PCmDExAll`, `feuerAnzuenden`, `EinsatzAbschliessen`, `PCmDDelAll`). Open: the second and third
  cells, `VCmdDebug` (greyed) and a greyed `sendto` picture, are not in the order we give
  ([questions](#open-questions)). The HLF, RTW, Rettungsdienst-Leitstelle and
  police car grids (092142, 092409, 092134, 092518) were not compared cell by cell.
- **When the bar is asked.** The client asks the server on a selection change, when Shift or
  Ctrl is pressed or released (the scripts read them through `Input::LShiftPressed` and the
  rest: KH shows its debug commands only while Ctrl is held and switches its alarm buttons with
  Shift and Ctrl), after each order and every 0.3 s. The original **likely** evaluates the bar
  every frame: KH's equipment tabs depend on it (below). So the server
  (`script::settled_command_bar`) evaluates the bar once more whenever it differs from the bar
  it last sent that player, and sends the second answer: a state that lasts one evaluation,
  one frame in the original, is never shown.
- **KH's equipment tabs** (`FOXEquip.script`). A firefighter (`FFM.e4p`, `THWM.e4p`, …) has
  three self-executing tab buttons, `FOXEG1`–`FOXEG3` (`ICON_EG1`–`3`), and the items to fetch
  (`GetExtinguisher`, `FOXGetStandrohr`, …), each a group of one member (`SetGroupID(30101)`
  …: 301xx tab 1, 302xx tab 2, 303xx tab 3) whose `CheckGroupVisibility` passes only while its
  tab is open. A tab button counts the `CheckTarget` calls since its last `CheckPossible`: the
  second one (a press asks twice, above) opens the tab, and the next `CheckPossible` returns
  false, so the tab's own button is greyed for exactly one evaluation of the bar. When such a
  button was still dropped from the bar, showing that for 0.3 s moved every later button one
  cell to the left and back (the "jumping buttons", fixed 2026-12-17 by the settled bar above;
  since buttons are greyed rather than dropped, the cells no longer move anyway). The item
  buttons find the vehicle themselves on a press ([pressing a button](#pressing-a-button));
  with Shift held they wait for a vehicle to be clicked. Items of persons without `FOXEG1` (`FFI.e4p`,
  the instructor) ignore the tabs and always show. OpenEmery shows tab 1 as KH numbers it: `GetExtinguisher` 30101,
  `GetFirehose`, `FOXGetBSchlauch`, `FOXGetVerteiler`, `ChangePA`, `FOXGetStandrohr`,
  `FOXGetSchaumrohr`, `FOXGetZumischer`, `FOXGetSchaumKanister`, `FOXGetSaug`, `FOXTSGet` 30111,
  after the tab buttons and the ungrouped commands.
- **KH's alarm desks** (`FOXSpawn.script`, `FOXAlarmMenuFIRE*.script`). At the shift start KH
  makes one hidden desk vehicle per unit group (`Feuerwehr_BF01_B.e4p`, named `FOXAZ`, keys 1–5)
  and gives it one self-executing button per station vehicle, `FOXA_<vehicle>` (plus `MIT4MLF`,
  `MIT4HLF`, `wachampel`, …). Each button's constructor reads the vehicle's place on the board
  from a game text (`Game::GetGameString("<vehicle>_int", number, 3)`, `Strings/Bieberfelde.xml`:
  `10_10_01_int` = 1 … `01_42_01_int` = 6 …) and makes it its group: `SetGroupID(place + 12345 +
  station offset)`, leader. So the game texts must be readable **while the command scripts
  load**: the constructors run then (**confirmed** by the bug of 2026-12-17: OpenEmery set the
  texts only after loading, `GetGameString` returned the key's first two characters, every
  vehicle of a station got the same group, and the desk showed one button per station, 5 for
  group 1). `FOXA_1` … hold a station's first place (`CheckPossible` false). The places are
  numbered in board order; sorted by group, desk 1 reads `MIT4MLF` (300), `MIT4HLF` (400),
  `wachampel` (401), then station 10 (`10_10_01`, `10_40_01`, `10_46_01`, `10_33_01`,
  `10_65_01`: places 1–5) and station 1 (`01_42_01`, `01_33_01`, `01_74_01`, `01_11_01`,
  `01_58_01`, `01_56_01`, `01_19_01`). `FOXA_01_79_01` is assigned but no script declares it, so
  it is a flag and has no button.
- **Picking.** A click on a button makes it the current command and asks the script host to
  `set_current_command` (scripts' `IsCurrentCommand`); its cursor is
  `UI/Game/Icons/Cursor/<SetCursor>.dds`. A self-executing command (`RESTRICT_SELFEXECUTE`)
  runs on the unit at once instead. A self-executing command that refuses itself is
  asked a second time within the same click (**likely**: KH's call buttons arm on the first
  `CheckTarget` and move the camera on the second, and reset in `CheckPossible`).
  Any other command is picked and also offered the selected units as targets
  (`script::press_command`, the client's `Order` with `on_self`): a unit whose `CheckTarget`
  takes itself runs it at once, at its own position (`Game::GetCommandPos`), and the command is
  dropped again; otherwise it stays picked (`CommandRun::waits`). Greyed buttons press the same
  way; buttons the world disabled do not. Clicking the current command again, Esc, or an empty
  selection drops it.
- **Target check.** `SetValidTargets` first (bare ground counts as `ACTOR_FLOOR`; the unit
  itself passes when the command is self-executing, declares no targets or lists the unit's
  own type), then `CheckTarget`; settings are read right after the call (priority, cursor,
  highlight, label). A ground click's `Target` is a non-null invalid object whose `GetType()`
  is `ACTOR_FLOOR` (`script::ground_ref`): BFERF's `VCmdAlarm` and its station turnout buttons
  (`VCmdHZW1` …) test for `ACTOR_FLOOR` or `ACTOR_STREET` there and refused every ground click
  before (2026-12-18).
- **Target highlight** (ours, D-131). While a command is picked, the server also calls its
  `CheckTarget` for the objects nearest the view (at most 256, the first 4 selected units, twice a
  second and when the view moves; [multiplayer.md](../multiplayer.md#target-highlight)), the way a
  hover does. A script that logs or switches something in `CheckTarget` does so once a candidate;
  state kept for `PushActions` is safe, since an order runs both back to back.
- **Running.** `CheckTarget` and `PushActions` back to back with the same arguments, unit after
  unit. Afterwards the unit is deselected unless `SetDeselectCaller(false)`, and the current
  command is dropped unless `SetKeepAsCurrentCommand(true)`. During missions a paramedic
  team's Lift defaults to keeping selection for [patient guidance](../sim.md). An explicit
  script setting still wins.
- **Default.** With no command picked, use the selection's shared commands as in
  [default actions](#default-actions). Checked
  against the base game's own scripts: a doctor's right click on the ground walks (MoveTo), on
  an RTW gets in (EnterCar, 200), a double click on an RTW with someone inside lets them out
  (EmptyCar). `paramedic_single` does not get into an RTW: EnterCar wants `Heal` or a
  paramedic team, which it is not (the game's own rule).
- **Left-click activation.** With a current command that has `SetActivationByLeftClick(true)`,
  a left click on the world runs it instead of selecting (**likely**).

#### Commands that run other commands

- `Game::ExecuteCommand(name, Caller[, Target[, childID]])` runs a command at once (75 calls in
  BFERF's freeplay). See [911 dispatch results](#command-checks-in-911). The SDK lists only
  the two- and three-argument forms; KH also calls a **four-argument form**
  (`Game::ExecuteCommand("ZZ_Schnitt", Owner, Owner, 200)`, `Wasserlogik.script`). The fourth
  argument is **likely** the `childID` given to `PushActions`, as in `PushActionExecuteCommand`
  (KH's `ZZ_Schnitt` takes step numbers such as 2, 3, 101 there). Without it `childID` is 0. The
  overload is in `api/legacy/em4-script-api-extra.json`, since the SDK model lacks it.
- `GameObject::PushActionExecuteCommand(mode, name, Target = NULL, childID = 0, bool
  CheckTarget = true)` queues a command as an action of the unit. When the action is reached
  the command runs, after its `CheckTarget` unless the last argument is false ([911 checks](#command-checks-in-911)). BFERF passes `childID` as a **step number** (GetAxe: 0 = walk to
  the vehicle, 42 = open the door; `ZZ_Evacuate` 1–4) or as a **parameter** (an event id, a
  sound handle, a person type), and re-queues the same command to build state machines and
  timers (`PushActionWait(n)` then execute itself; some loops run every tick).

  **Implemented (S2):** `Game::ExecuteCommand` finds the command like `find_command` (case ignored,
  unknown names do nothing) and calls `PushActions` at once with `childID` 0, or the fourth argument.
  `PushActionExecuteCommand` queues a
  sim action (`ExecuteCommand`, also with a `Vector` target); when reached, the sim hands it to the
  script host at the end of the tick's movement phase (**likely**: the original runs it when the
  action starts), which runs `CheckTarget` (unless disabled) then `PushActions` with the caller,
  target and `childID`.
- **Hidden flag commands.** A command can be attached to any object only to mark it:
  `AssignCommand("DummyIsLocked")`, `HasCommand(…)`, `RemoveCommand(…)`. Maps carry such
  flags too (BFERF `freeplay.e4m`: `DummyIsOelspur` on 166 cars, gate markers on 46 objects).
  The flag commands exist as script objects but never show.
- **Commands per unit from XML.** BFERF's `Strings/Command_childs.xml` lists, per actor name,
  commands to assign and remove and model children to show or hide; `Xmlutil::init` applies
  them when a vehicle spawns. A command that no prototype lists is therefore not necessarily
  unused.
- **Script globals persist.** Globals of a script file hold game state for the whole session:
  BFERF's water tank and hose tables, hospital beds, breathing-set stock, event frequency and a
  per-file `advanced` switch that a command toggles with `childID` 99 (**confirmed**). One
  interpreter state per file must live as long as the game; all units share it.
- **Unknown command names do nothing.** BFERF assigns, tests and executes commands that no
  script defines (`oelspureinsatzAbschliessen`, `gefahrgut_explode`, `DummyCrane`, `Weihnachten`,
  `HabeSchere`, …); these must be silent no-ops, and `HasCommand` must still work for them,
  because some are pure flags.
- **Commands on map objects.** A map object's `cmds` list ([e4m.md](../formats/e4m.md)) gives
  it buttons. BFERF puts the station's turnout buttons (`VCmdLZW1`, `VCmdHZW1`, …) on
  `ZugalarmW1/W2`, the roof switch `VcmdRoof` and `DeactiveMonoSpawn` on `dach_panel`, and the
  workshop places `platz1–3` on `werkstatt`. The base game's maps assign none.

#### Actions

OpenEmery passes each insertion mode to the [simulation](../sim.md).
Within a single `PushActions` call, each accepted `ACTION_NEWLIST`
replaces the unit's queue. If the current action blocks replacement,
the script can still append another action or call `ClearActions`.

Water in the two mods, checked end to end by `tests/script/test_freeplay_start_game_data.cpp`:
KH connects the engine to a hydrant (`attachfirehose_wv`), a second firefighter connects a hose
to the engine, and `Extinguish` is enabled by `Wasserlogik.script` once the pump is on (only for
an engine that has `ALARM_DUMMY`, i.e. was dispatched, and is parked). BFERF's `Schnellangriff`
gets the crew out; only a vehicle's own crew (same name) may use its outlets. BFERF's
`PlaceVerteiler` runs `DummyEquipment`, which the mod does not ship (KH does), so no distributor
can be placed with BFERF alone. Scripts see the engine's action classes by name:
`IsCurrentAction("EActionCool")`, and missions receive `OnPreAction`, `OnPostAction` and
`OnAbortAction(const char *Action, ActionCallback *Data)` with names such as
`EActionEnterCar`, `EActionTreatPerson`, `EActionExtinguish`, `EActionArrestPerson`
(**confirmed**, in scripts and exe strings). OpenEmery's actions must keep these names and the
`ActionCallback` layout (`Owner`, `Parameters[0..4]` with `iValue`/`fValue`).
`PushActionTag(name)` makes the engine call `OnActionTag(name)`.

### Mission callbacks

Names and argument casts come from the exe's format strings (**confirmed**); return types and
use from the 23 base mission scripts. Helper methods with other names (`ShowHint`,
`RunCutscene`, …) belong to the script; the engine must not call them.

| Callback | Returns | When (**likely**, from use) |
|---|---|---|
| `Start()` | void | after the map is loaded |
| `Update()` | void | every frame or tick; also while paused after `Game::EnableUpdateMissionOnPause(true)` |
| `GetMissionState()` | `MissionState` | polled; running, succeeded or failed. Mission 9 advances its phases here |
| `GetFailReason()`, `GetFailComment()`, `GetSuccessComment(Mission::MissionScoring*)`, `GetRating()` | key strings, float | result screen; keys in `fail.xml` and the supervisor XML; the rating is a score factor |
| `OnTimer(const char *Name, float Time)` | void | a `Mission::StartSingleTimer` / `StartIntervalTimer` timer fired |
| `OnTrigger(const char *Name, Actor*)` | void | a matching actor overlaps an active map trigger ([editor-manual.md](editor-manual.md#map-areas)) |
| `OnPreAction`, `OnPostAction`, `OnAbortAction(const char*, ActionCallback*)` | `ActionCallbackResult` | See [mission callbacks in OpenEmery](../sim.md#missions-and-triggers). |
| `OnActionTag(const char*)` | void | an action list reached a `PushActionTag` |
| `OnCheckCommand`, `OnPreCommand`, `OnPostCommand(const char*, GameObject*, Actor*)` | bool or void | around player commands (above) |
| `OnCheckSendToTarget(Vector*)` | bool | may veto where a called vehicle goes (tutorial) |
| `OnPathFinished(const char*, GameObject*)` | `PathFinishedAction` | an object reached the end of a named path |
| `OnCheckMoveCollision(GameObject*, Actor*)` | `MoveCollCheck` | a moving object is blocked |
| `OnCollision(GameObject*, GameObject*)`, `OnPhysicsEvent(GameObject*)`, `OnContact(…)` | void | physics |
| `OnStartBurning`, `OnStopBurning`, `OnExplode`, `OnObjectFullburned(GameObject*)` | bool or void | fire state changes; `OnExplode` returning false suppresses the default explosion (**likely**) |
| `OnHit(GameObject*, GameObject*, Vector*)` | bool | a shot hit something |
| `OnSquadArrived(Person*)`, `OnSquadVehicleArrived(Vehicle*)`, `OnPersonArrived`, `OnVehicleArrived` | void | an ordered unit entered the map; missions swap commands here |
| `OnMissionLeft(GameObject*)` | void | an object left the map |
| `OnHalt(Person*, GameObject*)`, `OnRedirectVehicle(Person*, Vehicle*)`, `OnGangsterWarning(Person*)` | bool | police actions |
| `OnPersonInjured`, `OnPersonKilled(Person*)`, `OnVehicleDestroyed`, `OnVehicleStolen(Vehicle*)`, `OnStretcherCreated`, `OnTreeChopped`, `OnTreeLogCreated`, `OnLoadUp`, `OnStartPull`, `OnStartLiftWithCrane`, `OnStartPhysicsMovement` | void | event notifications |
| `OnCameraTransitionFinished()`, `UpdateCutScene()`, `OnCountDownEnded()` | void | cut-scenes and countdowns |
| `OnUnitSelected(GameObject*)`, `OnVehicleBrowserOpened(OrderGroupID)`, `OnVehicleBrowserClicked(VehicleType)`, `OnCommandPopup(bool, Actor*)`, `OnClickedElement`, `OnTextEditFinished`, `OnKey7`…`OnKey0(bool, bool)`, `OnJumpToEntryPoint()`, `IsTutorial()` | | interface guidance (tutorial, mission 1) |
| `SerializeTo`, `SerializeFrom(ScriptSerializer*)` | bool | saving and loading |

Mission conditions use the engine's counters (`Mission::GetCounter("Burning Houses")`,
`"Injured Persons"`, …), the set the editor manual lists
([editor-manual.md](editor-manual.md#mission-conditions)).

### Editor callbacks

`OnThink()` (every frame), `OnFloorClicked(float, float, float)`, and `OnPlaceObject(float,
float, float)` and `OnObjectPlaced()` returning `ScriptResult` (exe strings, **confirmed**). The
terrain scripts do their work in the constructor and end with `Process::Kill()`.

### Stuttgart incident buttons

Stuttgart Open Beta 1.2 puts the three incident rows (`bmeldung0` to
`bmeldung2`), their camera buttons (`b_camfly0` to `b_camfly2`) and the
reinforcement button (`b_nachalarm`) in `UI/Game/GUI/GuiCMD.xml`.
In both `Scripts/Game/Mission/1.script` and its preprocessed copy,
`OnClickedElement` handles those IDs only in the `GuiAlarm` branch.
Passing `GuiCMD` therefore leaves the dispatcher unselected. The other
command buttons still need `GuiCMD`.

OpenEmery supplies the dialog ID expected by those seven handlers through
a [map-specific compatibility rule](../sim.md#compatibility-rules).
How the original engine resolves this mismatch is **unknown**.

### Stuttgart response speeds

In Open Beta 1.2, `alarm_speed` and `normal_speed` in
`Scripts/Game/Command/vehicle_actions.script` look up a vehicle's speed in
two steps. For example, `2441_speed` selects `truckspeed`, which defaults
to 10 in `Strings/stuttgart.xml`. The response command adds 3.

The intermediate buffer holds ten bytes. With a terminating zero the
second lookup receives `truckspee`, so the number parses as zero and the
response speed falls to 3. The shorter `carspeed` fits. OpenEmery keeps
the bounded write and resolves the shortened ID through a
[map-specific alias](../sim.md#compatibility-rules), so edits to the
mod's speed table still apply.

### What the host must accept

Beyond [engine.md](engine.md#script-dialect-what-cint-accepts-and-mods-rely-on):

- `char*` compared by content in `switch`, `==` and `!=` (above). Done (CINT change 17).
- Callbacks a command does not define get defaults: missing `CheckPossible` or `CheckTarget`
  means true (**likely**); many BFERF helpers define only `PushActions`.
- `childID` passed through as any `int`, and `Target` as `NULL` when a script runs a command
  without one.
- Non-static members called through the class name, statements at namespace scope, writing
  into a string literal, `return;` in a `bool` function (BFERF).
- `< =` and `> =` written with a space (`entercar.script`, `Mission/5.script`).
- Functions that end without `return` give 0 or false (`Shoot.CheckPossible`, several BFERF
  checks, tutorial functions).
- `break` outside a loop, variables declared inside an `if` and used after it, one variable
  declared twice in a scope, a string literal assigned to an `int` (BFERF).
- Command, icon and label names matched without case. Done for command names; icons and
  labels when the command bar comes. Two BFERF objects differ only in case (`DummyHasSiren`
  in `Sirens.script`, `DUMMYHasSiren` in `dummy.script`); a lookup then prefers the exact
  spelling, else the first loaded.
- A preprocessed file whose base-class initialiser sits inside a `//` comment
  (`PCmdUmleitung.script`, `VCmdWLFUnload` and `VCmdWLFLoadup`) still declares its object;
  whether the original could call such an object by name is **unknown**.

## What OpenEmery needs and what it does not

### Run unchanged

Everything not listed below. In the base game: the 96 command files except the dead mission
commands, the 20 campaign missions, the tutorial, and `empty.script` (**likely** the default
when a campaign entry names no script). In BFERF: the 91 command files except the dead ones
below, `fp_freeplay`, `mp_freeplay`, `mp_challenge` and the tutorial `1.script`. Under BFERF,
40 base command files are replaced by the mod's and the other 56 stay active.

"Unchanged" includes the original's bugs: they are listed per script in the detail pages and
must not be fixed silently (for example BFERF's oil-spill event never closes, which blocks
later script events; `Cool` queues its action twice; `UseShears` reads the linear speed twice).

### Not needed

| Script | Why |
|---|---|
| `startup.script` | probes OpenGL extensions to switch features of the old renderer; nothing in it is gameplay |
| `Game/Mission/*.pscript` (21) | the engine's preprocessed copies; identical to their `.script` (**confirmed**). We read the `.script` |
| `Editor/Terrain/noise`, `random_terrain`, `soften`, `star`, `Editor/Tools/sprayer` | tools of `Em4.exe -editor`; our editor (goal 6) replaces them. They stay loadable; offering them later needs only the `EditorScript` callbacks and terrain functions |
| BFERF debug commands (`estart`, `estop`, `eboost`, the `10_00_00` debug station, `SoundDebug`) | developer buttons; keep them working, they are not part of play |
| `System::SetEnv("e4_doocclusion" / "e4_mptimeout")` calls | settings of the old engine; accept and ignore, or map to ours |

### Dead or broken (load them, expect nothing)

| Script or object | Why |
|---|---|
| base `M10EnterHouse`, `M14UseShears`, `M18EnterStation`, `M18EvacuateStation`, `M19EnterPanelRoom` | never assigned (the missions' assignments are commented out). `M19EnterPanelRoom` also has a syntax error in `CheckTarget` that only lazy parsing hides |
| base `Evacuate` | `CheckPossible` wants a person, `CheckTarget` a vehicle, and only helicopters list it, so it is **likely** never usable. It is **unknown** whether it works in the original: reproduce it as it is. BFERF replaces it with a ground evacuation |
| base `animals.script` | loads a map that does not exist; not in `campaign.xml` |
| base `campaign.xml` entries `MISSIOND01`–`D03` | deluxe missions listed but not installed |
| base missions 2–20 under BFERF | BFERF's `campaign.xml` lists only its tutorial |
| BFERF `Futter.script`, `Tram.script`, `Unload.script`, `WaterSupplyFreeplay.script`, `VCmdMount.script`, `attachfirehose_RapidDeployment.script`, `zoom.script` | never assigned or called (`WaterSupplyFreeplay` was replaced by `Wasserlogik`, `attachfirehose_RapidDeployment` by `Schnellangriff`) |
| BFERF objects `GF_Hydrant`, `VcmdCannonSwitch`, `VcmdPumpSwitch`, `DummyLimitedWater`, `VcmdFaltInstall`/`Deinstall`, `To_KH_4`, `Test_run`, `Pumpe_starten` | never assigned, empty or debug leftovers |
| BFERF `TLF_Cool` | **likely** never usable: its restriction wants a target that is not burning, its `CheckTarget` wants active fire |
| BFERF `VCmdStreife` nearest-path branch, `Verkehrskontrolle` `parken`, `entercar` childID 114 | syntax error or undeclared variable in code that is reached rarely or never; the files still load in our host |
| BFERF `Betrunken`, `bmaeinsatz_brandgase`, `ZZ_PCmDEndGame` and other objects of `Bieberfelde.script` | unreachable or empty ([details](scripts-bferf.md)) |
| BFERF references to commands that do not exist (`VCmDWache`, `DummyFollow`, `UseSupporter`, `Alarm_05_24_01`, …) | the calls do nothing and must not fail |

### Engine functions to implement first

**0. Before any chain:** the three host fixes (string comparison, case-insensitive command
names, recording the `CommandScript::Set…` metadata; done) and the command dispatch itself:
command bar, `CheckTarget` on hover, `CheckTarget` → `PushActions` on click, default actions,
`ExecuteCommand` and `PushActionExecuteCommand`.

Then the five chains. Counts are scripts that call the function: base game, and BFERF
together with the base scripts it keeps. Everything is a stub today unless marked real.

**Chains 1 and 2 are real** (2026-12-15; `PushActionMoveWithHose` with chain 4): the functions
are in `src/script/src/api/units.cpp` and map to sim commands ([sim.md](../sim.md), "Unit
actions"). The base game's MoveTo, EnterCar, EmptyCar, GoHome, FlyTo and FlyToLanding
run unchanged in `oe-viewer --sim` and in `tests/script/test_unit_scripts_game_data.cpp`.
Also real for them: `ClearActions`, `IsMoving`, `HasAnyAction`, `GetNumActions`,
`IsCurrentAction`, `Person::GetEnteredHouseID`, `PushActionDeleteOwner`,
`PushActionSwitchAnim`. Where the original's meaning is not known OpenEmery picks
something and says so:

- `PushActionMove`'s `bool` and `PushActionTurnTo`'s `float` are ignored (meaning
  **unknown**).
- `PushActionFlyTo`'s landing direction is read as degrees (FlyToLanding passes
  `Vehicle::GetValidLandingAngle`, which searches four axes and returns a negative number on failure).
- `TARGET_MEGAPHONE_DISTANCE` adds 200 units beyond the footprints and keeps a
  profiler outside the target house. Other `GetTargetPoint` gaps are estimates.
  Doors and the engine use 60 units, treatment 40, safe distance from a house 600,
  extinguishing 0.7 of the hose range and others 30.
- `CheckMoveConditions` handles to-position, into-house, house-to-house and
  house-to-position moves through the houses' entrance doors. For a DLK it also
  tells the move script when to lower the basket and retract the supports.

**1. Moving a unit** (MoveTo, FlyTo, and the first step of nearly every other command):

| Function | Base | BFERF |
|---|---|---|
| `GameObject::PushActionMove` (to a point, to an actor's target point; the `bool` flag) — real | 63 | 95 |
| `GameObject::PushActionTurnTo` — real | 43 | 69 |
| `Actor::GetTargetPoint` (door, treatment, hose hook-up and extinguish points of prototypes) — real | 24 | 32 |
| `Game::GetCommandPos` — real | 16 | 24 |
| `GameObject::PushActionWait` — real | 15 | 73 |
| `GameObject::PushActionFlyTo` — real | 11 | 11 |
| `GameObject::PushActionEnterHouse`, `PushActionLeaveHouse` — real | 8, 4 | 10, 6 |
| `GameObject::SetAnimation`, `SetAnimationTime`, `StopAnimation`, `HasAnimation`, `IsCurrentAnimation`, `PushActionInterruptAnim`, `SetChildEnabled`, `IsChildEnabled`, `HasChild`, `GetChildPosition`, `Vehicle::PlayAnimOpenDoor/CloseDoor` — real (**likely**: state in `sim::World::anim_state` set by `cmd::SetObjectAnimation`, `SetChildEnabled`, `PlayDoorAnimation`; `HasAnimation` reads the prototype's `<animations>`; children are `UnitPrototype::children` (Children, Wheels, Doors, Superstructures), enabled at start iff `Instantiate` is not 0; door animations keyed `type:<DoorUse>` or door child name; the viewer does not play them yet) | — | — |
| `OpenHouse` door, entrance, ceiling and occupant queries, `OpenHouseList`, `Person::GetEnteredHouseEntrancePosition`, `IsInHouseWithGroundEntrance` — use prototype child IDs, server door state and the shared roof flag. See [open houses](open-houses.md). | — | — |
| `GameObject::PushActionPull/StopPulling/LoadUp/Unload/LiftWithCrane/DropWithCrane/PutInBase`, `IsPulling`, `Vehicle::CanBeTaken/CanBeDropped/CheckUnloadPossible/HasVehicleUploaded/HasBoatUploaded/IsUplifted/IsUplifting/AddTrainWaggon/RemoveTrainWaggon` — real (S5, docs/sim.md "Towing"; all reaches and offsets **likely**; the basket state is never set yet) | | |
| `Person::IsComatose`, `SetBloodPuddle`, `SetResistance`, `SetUpgradeLevel`, `SetAutoHealDistance`, `ClearReceivedEnergies`, `Carried`, `CanEnterDekonP`, `SetObjectToEquipmentLocation`, `GameObject::PushActionCallDog/DogSearch/DogDig`, `Game::ExistsFreeRescueDog`, `ExistsObjectWithFlagSet`, `ExistsNormalObjectWithFlagSet`, `GetNrObjectsWithFlagSet` — real (**likely**: comatose = injured with under 20 % life; "normal" objects are not hidden or houses; dog search runs to the nearest casualty; dig is a wait; equipment location is attach-to-person; `IsCivilianInTrigger` returns false until triggers; `IsInDLKBasket` see the ladder row) | | |
| `GameObject::EnablePhysics`, `DisablePhysics`, `EnablePhysicsSimulation`, `DisablePhysicsSimulation`, `IsPhysicsSimulationEnabled`, `FreezePhysics`, `UnfreezePhysics`, `IsPhysicsFreezed`, `ApplyForce`, `AddExplosionForceField`, `SetPhysicsVelocity`, `GetPhysicsLinearVelocity`, `Set/GetPhysicsPosition`, `GetPhysicsMass`, `SetPhysicsFriction`, `SetPhysicsStatic`, `IsPhysicsObjectFloating`, `HasPhysicsCollision`, `StartPhysicsEvent`, `SetCollisionMode`, `DisableCollisionResponse`, `SetCollisionResponseByForces`, `ActivateOBBCollision`, `GetOBBCollision`, `CheckCollision`, `EnableOnContactCallback` — real through Jolt ([sim.md](../sim.md#physics), D-082); `ApplyForce` takes body index, application point and force. `StartPhysicsEvent` schedules `OnPhysicsEvent` in physics steps. Force units remain **likely** | | |
| `Commands::CheckMoveConditions` and `MoveResult`, `PushActionMoveWithHose` — real | 2 | 2 |

**2. Entering and leaving vehicles** (EnterCar, EmptyCar, GoHome):

| Function | Base | BFERF |
|---|---|---|
| `Person::GetEnteredCarID` — real | 53 | 66 |
| `Vehicle::GetVehicleType` — real | 35 | 49 |
| `Vehicle::GetPassengers`, `GetNumPassengers`, `GetTransports`, `GetNumTransported`, `GetFreeTransports`, `GetFreePassengers` and `PersonList` — real | 3–5 each | 6–19 each |
| `Vehicle::IsOnGround` — real | 11 | 13 |
| `GameObject::PushActionEnterCar`, `PushActionLeaveCar` — real | 5, 5 | 8, 17 |
| `PushActionPutInCar`, `PushActionReturnToBase`, `Commands::IsEnterCarPossible` (base only), `Input::PriorityKeyPressed` — real | 1–2 | 1–4 |

**3. Treating a casualty** (Heal, Lift, UnloadPerson; BFERF adds stretcher, triage, hospital) — real except what the last row lists; the
functions are in `src/script/src/api/persons.cpp` and map to sim commands ([sim.md](../sim.md),
"Casualties"). The base game's Heal, Lift and UnloadPerson run unchanged in
`tests/script/test_unit_scripts_game_data.cpp`. Also real for them: `GetHealth`/`SetHealth`,
`GetMaxLife`/`SetMaxLife`, `GetMaxHealth`/`SetMaxHealth`, `GetInjuredLifeDrain`,
`GetMedicalLifeGain`, `IsWoundedSquad`, `GetInjuryReason`, `GetResistance`, `IsHealing`,
`IsBeingHealed`, `SetClassified`, `SetRole`, `Hurt`, `Kill`, `Contaminate`, `Decontaminate`,
`ExposeContamination`, `IsContaminated`, `IsCarryingContaminatedPerson`,
`GameObject::IsCarried`, `IsCarryingAnything`, `Game::ExistsNonInjuredPerson`,
`ExistsDrowningPerson`, `ExistsWoundedSquad`, `GetNumInjuredPersonNotOnTransport`, and
`IsCurrentAction("EActionTreatPerson")` (BFERF and KH ask it). OpenEmery's choices where
the original's meaning is not known:

- `Injure(reason, bool)`: the `bool` is ignored (**unknown**).
- `PushActionHeal(target, bool)`: `true` keeps the patient alive without raising life
  (BFERF's stabilising command passes it) (**likely**).
- A dead person still counts as injured (`IsInjured` true): BFERF's lift and heal scripts
  test `IsInjured` first and `IsDead` after (**likely**).
- `SetLife` changes the injured's life; it does not make a person get up (**likely**).


| Function | Base | BFERF |
|---|---|---|
| `Person::IsInjured`, `GetLife`, `SetLife` | real | real |
| `Person::GetRole` — real | 26 | 34 |
| `Person::IsCarryingPerson`, `IsCarried`, `GetCarried` — real | 22, 11, 4 | 33, 13, 3 |
| `Person::IsDead`, `IsDrowning`, `IsRescueDog`, `IsParamedicTeam`, `IsClassified` — real | 10, 8, 5, 3, 3 | 21, 8, 8, 5, 2 |
| `Person::Injure`, `SetInjuredLifeDrain`, `SetMedicalLifeGain` (drain 2.0, gain 10.0 by default per the [editor manual](editor-manual.md#people-prototype-and-instance-traits)) — real | 10, 1, 1 | 11, 3, 1 |
| `GameObject::PushActionHeal`, `PushActionLift`, `PushActionUnloadPerson` — real | 1, 3, 2 | 1, 5, 2 |
| `Game::ExistsInjuredPerson` (or `SetPossibleExists`) — real | 3 | 3 |
| `Person::GetPersonType`, `IsDoctor`, `IsEngineer`, `IsFireFighterABC`, `IsPolarBear`, `GetGender`, and `Vehicle::IsPolice`, `IsAmbulance`, `IsFirefighter`, `IsThw`, `IsCivilCar` — real (`src/script/src/api/unit_kinds.cpp`; person `.e4p` files have no `TaskType`, so `GetPersonType` infers from `squad_type`, commands, resistances and prototype path — **likely**; `IsPolarBear` checks `Animal` + `AnimalRole == 12` — **likely**) | | |
| Still stubs: `SetResistance`, `Heal(float)`, `Vehicle::RemoveTransport`/`AddTransport`, and what BFERF's stretcher and hospital scripts add (`Game::CreatePerson`, `ExecuteCommand`, equipment) | | |

**4. Extinguishing** (GetFirehose, GetExtinguisher, AttachFireHose, Extinguish, Cool,
RemoveFirehose; BFERF adds its water supply). **Real** (2026-12-15): the functions are in
`src/script/src/api/equipment.cpp` and map to sim commands ([sim.md](../sim.md), "Equipment
and hoses"). The base game's GetFirehose, GetExtinguisher, AttachFireHose, Extinguish, Cool,
RemoveFirehose and RemoveEquipment run unchanged in
`tests/script/test_equipment_scripts_game_data.cpp`.

| Function | Base | BFERF |
|---|---|---|
| `GameObject::GetEquipment`, `IsEquipped`, `SetEquipment` — real | 38, 12 | 49, 27 |
| `GameObject::IsFlagSet` (`OF_HAS_*` from the prototype's `Flags`; `OF_HIDDEN` from the world), `SetFlag`, `ClearFlag`, `SetFlags`, `ClearFlags` — real | 21 | 28 |
| `GameObject::GetFirehoseID` (a holder's hose, or the hose on a hydrant or vehicle) — real | 19 | 26 |
| `GameObject::PushActionGetEquipment`, `PushActionRemoveEquipment`, `PushActionUseEquipment` — real | 8, 1, 8 | 14, 6, 8 |
| `GameObject::IsHydrant`, `IsHydrantInUse`, `GetHydrant`, `Vehicle::IsConnectorFree`, `GetNumUsedConnectors`, `IsUsingConnector`, `GetUsedConnectorPosition`, `PushActionCheckFreeConnector`, `PushActionMoveWithHose`, `Game::ExistsFreeHoseConnection` — real | 1–3 | 1–4 |
| `PushActionCool`, `PushActionTurnBase`, `Vehicle::CheckExtinguishDistance` — real | 1–2 | 1–3 |
| `GameObject::GetParentHouseID` — real, always -1: no objects inside houses yet | 1–2 | 1–3 |
| `PushActionExtinguish`, `PushActionCannonExtinguish`, `IsBurning…`, fire children — real; a person holding a hose that is not connected delivers no water | real | real |

Choices where the original's meaning is not known:

- `PushActionUseEquipment`'s `float` is read as seconds before the hose is screwed on or off
  (**likely**, from `UseRoadBlock`'s comment; AttachFireHose passes 1, RemoveFirehose 10).
- A hydrant is a prototype whose `Name` starts with "Hydrant" (**likely**; no flag marks it,
  [e4p.md](../formats/e4p.md#unit-data-vehicles-people-open-houses)).
- Hose length, what a too-short hose does, extinguisher capacity, vehicle stock and when
  Cool stops are placeholders (`sim::HoseRules`) until play observation answers them
  ([behaviour.md](behaviour.md#equipment-and-hoses)).
- Cool and Extinguish accept only targets with `GetNumActiveFireChilds() > 0`. Ours counts
  burning fire children, so the base Cool refuses an object that does not burn yet (cooling
  what stands next to a fire). In the original "active" may mean enabled (`FireObject::SetActive`)
  rather than burning (**unknown**); the fire logic decides.
- BFERF's water supply (`attachfirehose.script`, `Wasserlogik`) also needs `CreatePerson`,
  `ChangePrototype`, `SetUserData` and others outside this chain; they are still stubs.

**Object queries and speed** (`src/script/src/api/object_queries.cpp`): `GameObject::Distance`,
`DistanceXY`, `GetPrototypeName`, `GetPrototypeFileName`, `GetSpeed`, `SetSpeed`
(`sim::cmd::SetMaxSpeed`), `IsIdle`, `IsWaiting`, `GetDestination`,
`RelativeToWorldPosition`, and `GetLookatDir` are real. `GetPrototypeName` returns the
prototype's name with its filename stem as fallback. `GetModelFileName` returns the
`ChangeModel` override or the prototype's model path, preserving its spelling.
`GetSpeed` returns the vehicle's top speed or the person's pace with gait and
load applied, even standing ([script speeds](../sim.md#script-speeds)). OpenEmery uses the action queue
for `IsIdle` and `IsWaiting`. `GetDestination` can write coordinates even when
it returns false. `HasArrived(path, radius)` is true within `radius` of the path's last point
(ground plane), and false while the mover follows a different path; what the original tests
is **unknown**. `HasChild` and `GetChildPosition` are also implemented.

**Gliding and free places** (`units.cpp`, `range_queries.cpp`): `PushActionMoveToPoint`
(`sim::cmd::MoveToPoint`: a straight glide into another object's place and rotation, speed in
m/s; the base game's mission cutscenes, BFERF's trams and doctor's cars, KH's parking and
`FOXPuma`) is real; `Game::FindFreePosition` for a vehicle checks its footprint, facing its
heading, against the ground, the map's houses and other vehicles
([sim.md](../sim.md#gliding-and-parking)).

**Object lifecycle** (`src/script/src/api/create_objects.cpp`): `Game::CreateObject`,
`Game::CreatePerson` and `Game::CreateVehicle` use `sim::cmd::Spawn` without an owner.
Until placed they report an off-map position. `Game::RemoveGameObject` removes the
object. `Vehicle::Destroy` marks it destroyed through `FireValue::DestroyVehicle`
and leaves the handle valid.

**5. Arresting** (Arrest, PutInCar, DriveAwayPerson, ReleaseArrested; BFERF adds custody and
jail):

| Function | Base | BFERF |
|---|---|---|
| `Person::IsLinkedWithPerson` | 29 | 43 |
| `Person::GetState`, `GetArrested`, `GetArrestedID` | 3, 3, 3 | 5, 3, 3 |
| `GameObject::PushActionArrest`, `PushActionRelease`, `PushActionFistFight`, `PushActionPutInCar` | 4, 3, 2, 2 | 6, 4, 3, 4 |
| `GameObject::PushActionEquipWeapon`, `PushActionShoot` (DrawWeapon, Shoot) | 3, 5 | 3, 6 (**real since S4 violence**: with `PushActionFistFight`, `Throw*`, aiming, `SetShoot*`, `GetAimTargetID`, `EnableAutoTarget`, getaway cars; see [sim.md](../sim.md#violence)) |

**Arrest chain, real** (`src/script/src/api/arrest.cpp`, `cmd::Arrest`, `cmd::Release`):
`Person::IsLinkedWithPerson`, `IsLinkedWithContaminatedPerson`, `GetState` (**likely**: no
comatose state), `GetArrested`, `GetArrestedID` (-1 without), `IsArrested` and
`GameObject::PushActionArrest` (`fight` ignored, **likely**), `PushActionRelease`,
`PushActionLinkPerson`, `PushActionUnfastenPerson` (person caller: release; stretcher: not built).
The base `Arrest`, `ReleaseArrested` and `PutInCar` scripts run unchanged
(tests/script/test_arrest_scripts_game_data.cpp); see [behaviour.md](behaviour.md#arrest).

**For BFERF, before any chain works:** `PushActionExecuteCommand` (75 scripts), `HasCommand`
(79), `AssignCommand` (59), `RemoveCommand` (48), `PushActionDeleteOwner` (38),
`Actor::GetUserData`/`SetUserData` (37, 25), `PushActionSwitchAnim` (34), `Game::IsMultiplayer`
(28), `SetCommandable` (26), `Game::GetGameString` (20, reads `Strings/*.xml`),
`Game::ExecuteCommand` (11), `Mission::PlayHint` (50), and the freeplay event calls
`Game::ShowEvent` and `Game::SetEventFinished`.
**For the campaign:** the `Mission::` timer, objective, counter, hint and cut-scene functions,
each used by 20 or 21 of the 21 missions, and the mission callbacks above.

**Selection, visibility, commandability, placement and squad lists** (`src/script/src/api/selection.cpp`):
`GameObject::Select`, `Deselect`, `IsSelected`, `SetSelectable`, `SetCommandable`,
`IsCommandable`, `Hide`, `Show`, `IsHidden`, `SetPosition` (`Actor`, `FireObject`,
`GameObject` variants), `GameObjectList::ContainsSquad`, `ContainsPoliceSquad`,
`ContainsNonSquad`, `Game::GetNumSelectedGameObjects`, `GetSelectedGameObjects` and
`SetObjectsSelectable` are real. Hidden objects are treated as not drawn, not selectable
and without collision (**likely**); hiding or marking an object unselectable clears its
selection and blocks `Select()` (**likely**). `ContainsSquad` / `ContainsPoliceSquad` /
`ContainsNonSquad` use the squad role. Police classification also checks assigned
commands such as `Arrest` and `Aim`. Mods that rename these commands can
replace `police_commands` under `[lists]` in `OpenEmery/compat.toml`. The same
section provides `repair_commands` for engineers, `handler_orders` for dog
handlers and `crane_parts` for attachment names used to estimate reach.

Implemented `Game::` queries (`src/script/src/api/game_queries.cpp`): `IsFreeplay` (reads `SimSetup::freeplay`), `IsMultiplayer` (returns `false`), `GetTime()`, `GetTime(int&,int&,int&)`/`SetTime(int,int,int)` (via system-only `cmd::SetTimeOfDay`; **likely**: advances at 1 game second per sim second, wrapping at 24 h), `GetLastTickDuration`, `HasNamePrefix`, `GetActor`, `GetGroundHeight`, `GetFloorHeight` (**likely**: matches `Simulation::ground_height`, which includes street/bridge decks and terrain, without separate building-roof heights), `IsWater` (**likely**: uses `NavGrid::water_cell`, which excludes bridges and does not yet distinguish shallow vs deep water), `GetGameString` (via `LegacyScriptHost::Options::game_string` hook; **likely**: writes the key itself into `buffer` and returns `false` when unset or missing), and `GetGlobalEventFrequencyFactor`/`SetGlobalEventFrequencyFactor` (stored locally).

**Paths, 3D math, modifier keys, GFX info and serializer** (`src/script/src/api/paths_math.cpp`,
real): `PathList` (`GetNumPaths`, `GetPath`) and `Path` (`GetNumPoints`, `GetPoint`,
`GetPointID`, `GetDistance`, `GetNearestPoint`, `GetNearestPointIndex`, `GetStartPosition`,
`GetPathSpeed`) read `Simulation::paths()` ([sim.md](../sim.md#map-paths)); `GetPointID`
returns the point index (**likely**), `GetDistance` measures 3D polyline distance (**likely**),
`GetNearestPoint` returns the nearest vertex (**likely**), and `GetPathSpeed` returns 100.0
for valid paths until `.e4m` path speed fields are confirmed (**likely**).
`Math::EulerToMatrix` (degrees, intrinsic Z-Y-X row-major, **likely**), `MultiplyMatrices`
(`a = a * b`, **likely**) and `RotateVector` (`M * v`) operate on row-major 3×3 matrices.
`Input::LCtrlPressed`, `RCtrlPressed` and `RShiftPressed` mirror `LShiftPressed` via
`oe::script::set_*`. `System::GetGFXVendorString`, `GetGFXRendererString` and
`GetGFXExtensionsString` return fixed strings, and `ScriptSerializer::Read`, `ReadBool` and
`Write` are harmless no-ops returning success (1 / `false`).

**Range, spatial and reachability queries** (`src/script/src/api/range_queries.cpp`,
real): `GameObject::GetObjectsWithNameInRange` (case-insensitive name + XY distance,
sorted ascending) and `GetClosestObjectInRange` (with optional min distance) follow
`GetObjectsInRange`. `IsInsideMap` checks `NavGrid` cells against `kOutside` (**likely**,
`true` on empty test worlds). `IsCommandInRange` checks XY distance to the active command
position (**likely**), and `CanStopAction` is `true` when the mover has a front action
other than `DeleteOwner` (**likely**). `Game::FindFreePosition` searches concentric
rings for a passable, non-overlapping point (**likely**). For a person the
result Z is the open-house floor at that XY when it is nearer to the requested
height than the terrain or a bridge deck ([open-house floors](open-house-floors.md)).
`Game::FindAvailablePosition`
prefers `RoadGraph::nearest` for road/water vehicles and falls back to ring search /
`NavGrid::nearest_passable` (**likely**); `Game::GetPotentialCollisions` collects
non-hidden/outside-vehicle objects whose XY bounding radius + margin overlaps (**likely**);
and `Vehicle::FindReachablePosition` queries `RoadGraph::nearest` + `find_route` (or
`NavGrid::nearest_passable` / `approach_point`) toward the target (**likely**).

**Hidden objects are not in range** (**likely**, 2026-12-19): `GetObjectsInRange` leaves out
hidden objects, also people inside vehicles and houses. AUBMP's call manager shows the cars of a
crash one at a time and deletes each that has another vehicle near it; with the hidden ones
counted it deleted them all and the call finished as soon as it was revealed.

**Groups, variables, clock, routing** (**likely**): `Game::IsInGroup` reads the unit groups.
`System::SetEnv` / `GetEnvString` keep values for the session (`s_language` is `en`); the engine
acts on none. `Game::GetRealTime` is wall-clock seconds since its first call.
`Actor::RemoveFromRouter` takes a map object's obstacles out of route planning for good.
`GameObject::SetPausePath` holds an object where it is on its path.

**More small functions** (**likely**, 2026-12-19): `SpawnPoint::SetEnabled` turns a map spawn
point's traffic on or off, also one the map starts inactive. `FireObject::Large` sets a fire to
full size. `Weather::IsFlashing` is true in a storm. `IsParamedicWithInjuredInSelection` looks
for a selected paramedic carrying or leading a casualty. `GetCurrentPathSpeed` is metres per
second, 0 off a path.

**Prototype/model swapping and vehicle load** (`src/script/src/api/vehicle_load.cpp`,
real): `GameObject::ChangePrototype` and `ChangeModel` update `World::prototype` /
`World::model` through `cmd::ChangePrototype` and `cmd::ChangeModel` (**likely**:
`ChangePrototype` clears any `ChangeModel` override; the renderer picks both up from the
world). `ChangePrototype` also gives the object the new prototype's commands in place of all
old ones and a person its role (**likely**: KH's `VehicleOut` turns volunteers into crew this
way and re-assigns the one command it keeps). `SetFlag` / `ClearFlag` with `OF_HIDDEN` hide
and show the object. `FindFreePosition` for a person keeps clear of other people, colliding
vehicle bodies (by their oriented box, not their round `radius_xy`), and impassable ground,
so there is room beside a vehicle without placing people inside one. `Vehicle::SetMaxPassengers`, `SetMaxTransports`, `RemovePassenger`,
`AddTransport` and `RemoveTransport` update `Mover::passengers` / `Mover::transports` and
their limits through sim commands (**likely**: `force == false` keeps the cap at or above
the current count instead of evicting occupants). `Vehicle::HasEnclosedPerson`,
`SetEnclosedPerson`, `RemoveEnclosedPerson` and `Game::ExistsCarWithEnclosedPerson`
track `Mover::enclosed_person` and `OF_PERSON_ENCLOSED` on `Simulation::object_flags`.

**Vehicle and traffic lights** (`src/script/src/api/vehicle_lights.cpp`, real, S5):
`EnableBlueLights`, `IsBlueLightEnabled`, `EnableHeadLights`, `EnableBrakeLights`,
`EnableBreakLights` (**likely** the same lights as Brake), `IsBrakeLightEnabled`,
`EnableSpecialLights`, `IsSpecialLightEnabled`, `EnableBlinker` / `GetBlinkerStatus`
(`BLT_*`), `EnableTrafficLight` (`TLT_*`) store a `sim::LightState` per object in
`World::lights(id)` through `cmd::SetLight` (game only; out-of-range values rejected).
`PushActionLightOn(mode, on)` queues `Action::Type::LightOn` (done at once when its turn
comes) which sets the work light; `Vehicle::IsLightOn` reads it. **Likely:** for a flying
unit the same action also sets `IsSearchlightOn`. Lights do not yet affect behaviour
(`Response::LightsAndSiren` is separate) and nothing draws them yet
([presentation.md](../presentation.md#lights)).

## KH against BFERF

KH ships 73 scripts at the same paths as BFERF's 95; the other 22 BFERF files (among them
`Bieberfelde.script`, `Knast.script`, `Tram.script`, `Werkstatt.script`) are absent from KH.
Compared line by line after unwrapping, without comments:

- **Emptied by KH** (0 bytes; the command no longer exists): `GetAxe`, `GetEmcase`,
  `GetExtinguisher`, `GetFirehose`, `GetShears`. KH gets equipment in its own
  `Equipment.script`.
- **Rewritten** (under 45 % of lines in common): `dummy`, `arrest`, `Equipment`, `move`,
  `RemoveEquipment`, `VCmdChange`, `useshears`, `VCmdLights`, `fp_freeplay`, `mp_freeplay`.
- **Changed a lot** (45–65 %): `GetChainsaw`, `VCmdStart`, `VCmdLichtmast`, `EnterHouse`,
  `wachampel`, `FlyToLanding`, `GetPatient`, `heal`, `VCmdHospital`, `PCmdStretcher`, `lift`,
  `VCmdUpgrade`, `Evacuate`, `hund`, `Sichtung`, `Wasserlogik`, `emptycar`.
- The other 46 keep 65–99 % of BFERF's lines; KH's `1.script` and `mp_challenge` are nearly
  identical to BFERF's.

Water and air (S5, `src/script/src/api/water_air.cpp`, rules in docs/sim.md "Water and air"): `FindLandingStage`, `FindLandingStageFMB`, `IsInLandingStage` (**likely**: the argument is how many radii out from the stage centre, along its direction, the returned point lies; -1 when none), `GetValidLandingAngle` (degrees; **likely**), `GetHeliSound` (**likely**: the rotor sound handle, 0 while silent), `GetFollowTarget`, `HasEngineerOnBoard`, `IsValidEngineerDropPosition`, `PushActionDive/EmptyBoat/LiftWithRope/LetDownEngineer/HeliFollow`, `IsInsideWater`, `SetInsideWater`, `SetFloatage`, `IsBridge`, `GetBridgeInstallPoint`, `Game::ExistsFreeLandingStage/ExistsDiveArea/IsSubmergible/ExistsFreeBridgeInstallPoint/ExistsEmptyFGRR_RL/_TRL`, `IsFGRBEmpty`. Bridge install points: where the map stores them is **unknown**; entities named `bridge_install*` stand in. `IsFGRBEmpty` is false until the (not yet written) install code sets the bridge-empty value.

## Open questions

- `HasArrived(path)`: must the object have followed that path, or is standing at its end enough?
- A mod ships voices only in `Lang/de` while the game is US English: does the original play
  them, or the US files? (OpenEmery plays the mod's own.)
- On a burning object, does a firefighter holding a hose extinguish or walk there?
- Is a unit deselected after an order unless the command says otherwise?
- What do `PushActionMove(…, true)` and `PushActionReturnToBase` do in the original?
- Where does a unit sent home (`GoHome`, `PushActionReturnToBase`) drive to before it
  disappears: the map edge it came from, a base, or does it vanish where it stands?
- What is `PushActionTurnTo`'s `float`, and in what unit is `PushActionFlyTo`'s landing
  direction? What is the last `float` of `PushActionMoveToPoint` (3.5 and 7 in the base game's
  mission 14; ignored here), and does its glide limit how fast a vehicle turns? Do people inside an open house stay visible?
- The base game's `Evacuate`: checked 2026-12-15, it is **unknown** whether it
  works; reproduce it as it is.
- Do the "get equipment" commands (group 100) appear in the row of small buttons below
  the grid? Does a command whose `CheckPossible` fails vanish or
  show greyed out? (Answered by screenshots, 2026-12-18: greyed, in its place, still pressable;
  see [pressing a button](#pressing-a-button).)
- Pressing a button (2026-12-18, OpenEmery's reading): can a button disabled with
  `EnableCommand(…, false)` be pressed, as a greyed one can? With several units selected, does a
  press run the command on each unit that takes itself and leave it picked for the others
  (OpenEmery drops it as soon as one unit ran it)?
- The debug desk's bar (092415): its third button shows the `sendto` picture greyed. Which
  command is it (`MoveTo` on a vehicle?), and why does `VCmdDebug` stand before it although the
  desk's list has `MoveTo` first?
- Does the bar ever have more than 20 buttons, and what happens then (OpenEmery drops the rest)?
- The shift-start person: answered 2026-12-17, see "KH's shift start" below.
- Which unit does the infobar's second box show (EKG and life bar): the casualty under the
  pointer, the one the selected paramedic treats, or the selected casualty? We show the person
  under the pointer (and a damaged vehicle with the repair picture) until we know.
- Where does a bought unit come in: which entry point of the map, and does it drive to a
  particular place or stop after the entry's distance? Does buying need the unit to fit a
  station or a limit?

## Ambulances and medical bags

FUBMP's `GetEmcase` in `FOXEquip.script` takes the first game object with the
medic's name as the ambulance. The ambulance is created before its crew. Removing
an unrelated object can move a medic to an earlier storage slot. Treating that
medic as a vehicle gives an invalid door or locker point at the origin and no
equipment source. OpenEmery returns exact-name game object lists in ascending
object ID order, as it does for the full list. This preserves the first match
without giving any object type priority. The optional script test uses
`OE_GAME_DIR` and `OE_FUBMP_DIR` for the manual and queued pickup paths.

The VMP medical scripts keep the emergency-case equipment bit while replacing
its model. They select a variant using the ambulance prototype or unit name and
can switch from a hand prop to a separate animated object during treatment.
Removing a custom hand prop during a Heal with the case equipped leaves drawing
the case to the mod for that action (`TreatmentPhase::ScriptedCase`). The
equipment stays usable and the next Heal can use the normal case again.

## KH's shift start (2026-12-17)

- **confirmed (KH's scripts):** the person KH selects when the shift starts is `FOXA_Start`
  (`STA.e4p`, "Berufsfeuerwehr Start"; the free-play map has 9 of them and `SpawnAll` takes the
  first). Its prototype lists no commands, the map gives none, and no KH script assigns any, so its
  bar is empty, in the original too as far as the scripts go.
- **confirmed (KH's scripts):** the shift is started by `VcmdConfirm` ("Potvrdit výběr", confirm
  selection; `FOXSpawn.script`), the power-symbol button (`standbyon`, the only power picture in
  KH; `VCmdInit` uses it too, for a vehicle's own set-up). It sits on the dispatch desks
  `Feuerwehr_DISPO`, `Rettung_DISPO` and `Pol_DISPO` (a radio-antenna model), whose other buttons
  `FOXA_101` to `FOXA_127` pick the crew types (at most 20 crew). Confirming creates the alarm desk
  (`FOXAZ`, `Feuerwehr_BF01_B.e4p`), gives it the stations' vehicles of those types, puts it on
  group keys 1-5 and reloads the board.
- **confirmed (KH's scripts):** in single-player `SpawnAll` (`VCmdStart.script`) created the five
  desks itself once every vehicle had spawned and pressed their crew buttons and `VcmdConfirm`.
  In multiplayer no desk is created: the players buy them (play observation).
- **Project decision (2026-12-17):** the shift manager has the power button and pressing
  it starts the shift and the personnel logic. KH (the bleeding-edge mod, docs/kh-plan.md) now
  does that: `SpawnAll` gives `FOXA_Start` the new command `FOXA_StartShift` (power picture,
  self-executing, single-player only) instead of creating the desks; pressing it creates and
  confirms the five desks as before and removes the button. Multiplayer is unchanged. The engine
  needed no change. Backup of the old file: `.claude/kh-backups/2026-12-17-startshift/` in the main
  checkout.
- `estart` is not this button: it is the debug "Start/Stop událostí" (start or stop events) of
  KH's debug vehicle `10_00_00` (with `estop`, `eboost`; its `_ac` list in
  `Strings/Command_childs.xml`).

## KH's standpipe on a hydrant (2026-12-17)

`FOXGetStandrohr` (`FOXEquip.script`) takes a standpipe from a vehicle with `FOXHabeStandrohr`;
the person then holds `EQUIP_JACKHAMMER` and gets `FOXUseStandrohr` (`FOXEquipUse.script`). Its
`CheckTarget` wants an object (`ACTOR_OBJECT`) that `IsHydrant()`, is not `IsHydrantInUse()` and
has no `FOX_Hyd_OF`, `Stand` or `FOXCMBLOCK`; its `PushActions` walks there, plays the
animations, creates the vehicle `Standrohr.e4p` named `standrohr` on the hydrant and turns the
hydrant's `cover` child on (`SetChildEnabled`). KH's 133 underground hydrants are
`hydrant02.e4p` (`Hydrant 2`, named `water` on the map); `AttachFireHose` refuses them without a
standpipe (only `FOX_Hyd_OF` hydrants). The whole chain runs in OpenEmery (checked on a hydrant
in the open in KH free play: the order ran and the person's equipment was used up).

"The standpipe cannot be connected" had two causes. `FOXUseStandrohr`'s button picture is KH's
blank `sendto`, so it has no button (like every `FOXUse*` command of KH): the player sets the
standpipe with a plain right click on the hydrant. The hydrant's normal surface is
`Barricade`, impassable for a firefighter. `CheckMoveConditions` rejects walking onto
that surface, so `FOXUseStandrohr` can win even at zero priority. A closed house of that
surface is refused the same way (**likely**): in BFERF a stretcher crew fetches a transport
patient by a right click on the house (maintainer), and `MoveTo` (200) would outrank
`EnterHouse` (110). A test that picks
`FOXUseStandrohr` by name cannot see this. Second, where a bush's leaves hang over the hydrant the ray met the
bush first, `FOXUseStandrohr` refused the bush and the server made the click the ground. The
server now also tries the objects behind the first hit ([sim.md](../sim.md) "Viewer"). After
the standpipe was set the firefighter kept bending over the hydrant: the script's last
`PushActionSwitchAnim("putobj03_b")` is a one-shot clip, which OpenEmery looped forever; it now
plays once ([animations.md](animations.md)). The chain itself ends (child 3 makes him
commandable again). The black square on closed hydrants was their open lid, a child
the map leaves off ([e4m.md](../formats/e4m.md#object-children)). Left in KH:
`FOXUseStandrohr` stays on the person's bar after the standpipe is set (seen in OpenEmery;
whether the original removes it is **unknown**).

## Ladder basket, install, cannon and bucket (S5, `api/ladder_basket.cpp`)

Real: `GameObject::PushActionBasketUp/BasketDown/EnterBasket/StopUseCannon/WaterOn/WaterOff/Install` (both overloads)`/Deinstall/MoveBucket`, `IsWaterCannonActive`; `Vehicle::IsInstalled/GetInstallTargetID/IsBasketEmpty/IsCannonInUse/IsBucketUp/IsBucketMoving/IsReady`; `Person::IsInDLKBasket/CanLeaveDLK/CanEnterHouseFromDLK/CanStopUseDLKCannon/CanUseDLKCannon/CheckDLKExtinguishDistance/GetEnteredCarTargetID`.

[Simulation rules and timing estimates](../sim.md#ladder-and-basket) use
`sim::World::ladder`. `Vehicle::IsUplifted` means the basket is up and stationary.
`IsUplifting` covers both directions of travel. `GetInstallTargetID` returns -1 in
the open. A firefighter can leave a stationary basket on the ground or step into
the house at its raised position.

**Confirmed in BFERF v1.0.2** on `01_33_01`, the truck's own `Install` needs a passenger.
A firefighter's `EnterBasket` can set up the truck itself. It asks for
`TARGET_DLK_BASKET_BASE` before lowering a raised basket, then queues boarding and
`ZZ_Schnitt` with child ID 3 for the water connection. The truck declares the
`dlk_support_out` and `dlk_support_in` animations.
