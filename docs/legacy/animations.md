# Person animations and held equipment

Facts about the original's person animation and equipment in hand, and what OpenEmery
builds from them. Research of 2026-12-15 (clip survey with `tools/vmo_survey.py`, the
scripts of the base game and BFERF, person and equipment prototypes).

## Clips

- **One shared clip set (confirmed).** Every standard person model (134 in the base game,
  96 in BFERF) has the same 20 bones: `anchor, pelvis, spine_1, spine_2, thigh_l, thigh_r,
  neck, clavicle_l, clavicle_r, head, upperarm_l, forearm_l, hand_l, upperarm_r,
  forearm_r, hand_r, calf_l, foot_l, calf_r, foot_r`. Their clips come from
  `Models/Persons/adult_anim.vmo` (187 clips, first `BindPose`); a `.vmo` next to a model
  comes first (aliens, BFERF's `FF_saw.vmo`/`FM_saw.vmo`, which repeat the same 187 clips).
  Paramedic teams carrying a casualty are one model with extra bones (`Dummy02`,
  `anchor01…`).
- **The engine selects walking and running clips (confirmed).** Scripts can request
  clips by name with `PushActionSwitchAnim`, `PushActionInterruptAnim` and
  `SetAnimation`, and test with `HasAnimation` (`bark` marks a
  rescue dog) and `IsCurrentAnimation`. BFERF uses them a lot (`kneeldown`, `gape`,
  `case_give` when taking equipment, `idleequipped`, `holdobj2` for the jump pad).
- **Which clip fits which situation** (from the names; **likely** unless marked):

| Situation | Clip |
|---|---|
| standing | `idle` (confirmed in scripts); women `idlefemale`; variants `idle02`…`idle11` |
| walking / running | `walk` / `run` (both confirmed), `walkfemale`, `runfemale` |
| holding equipment | `idleequipped` (confirmed in BFERF), `walkequipped`, `runequipped` (+`2`, `3` variants) |
| heavy object | `idleheavyobj`, `dragheavyobj` |
| hose, extinguisher | `usehose`, `useextinguis` |
| axe, chainsaw, shears | `useaxe`, `usesaw`, `usescissors` (confirmed in a mission) |
| treating | `treatinjured1` (kneeling), `treatinjured2` (standing, confirmed), `defib` |
| carrying a casualty | `getinjuredup`, `idleinjured`, `walkinjured`, `putinjuredup`; the carried one the same with `02` |
| lying injured / dead | `layingwounded01`…`03`, `layingcont` (contaminated); `unconscious01`…`03` |
| animal lying dead | `dead` (four-legged animals and `dove02`; they have none of the human clips, and no clip at all means a crumpled mesh); falling `die`, not played yet; cows also `swimming_dead` |
| getting into a car | `carenter` |
| water | `swim`, `swimidle`, `swimperson`, `diverswim` |
| pistol drawn | `idlegun`, `walkgun`, `rungun`; aiming `pistoltarget`, a shot `pistolshoot` (one-shot, 499 ms) |
| rifle | `idlerifle`, `walkrifle`, `runrifle`; kneeling down `kneelrifle`, up `standrifle`, kneeling `kneelrifleidle`; aiming `targetrifle`, a shot `shootrifle` (666 ms). `targetrifle` and `shootrifle` are **kneeling** poses (pelvis at 24 of 111) |
| hit by a shot | `becomeshot` (one-shot, 666 ms) |
| going down | `becomeunconsc`, `becomeunconsc2` (one-shot, 2333 ms, ending on the ground) |
| fist fight | gangsters `fistfight`, `fistfight01`, `fistfight02`; police `fistfightpol` (all loop, 3999 ms); end `fistfightend01`, `fistfightend02` (2166 ms); also `streetfight01`, `streetfight02` |
| arrest | officer walking with the person `arrest`, standing with it `arrestidle` (see "Arrest") |
| police and crowd | `stopperson`, `stopvehicle`, `sendperson`, `sendvehicle`, `talkmegaphone`, `talkto`, `demonstrate`, `waveflag`, `panic`, `hostage_kneel`, `hostage_down`, `getblended` (flash grenade, confirmed in scripts) |
| throwing | `throwgrenade01` (wind-up and throw, 1933 ms), `throwgrenade02` (the throw alone, 1700 ms) |

There is no stretcher clip for the casualty: see "Paramedic team" below.

## Paramedic team

Measured 2026-12-17 (`tools/vmo_survey.py`, `tools/e4p_tree.py`):

- **Two prototypes per team (confirmed).** `paramedic.e4p` (model `paramedic.V3O`: two
  paramedics with an empty stretcher; clips `idle`, `walk`, `run`, `paramedicget`,
  `paramedicput`, `paramedictreat*`) and `paramedicinjured.e4p` ("Paramedic with Injured",
  `paramedic_injured.V3O`; clips `idle`, `walk`, `paramedicrun2`, `paramedicget`,
  `paramedicput`). The same pattern for the upgrades (`paramedic_upgradedinjured.e4p`,
  `paramedic_upgraded2injured.e4p`), in BFERF (`BFSTinjured.e4p`, `RDSTinjured.e4p`,
  `Bestatterinjured.e4p` for the hearse crew, ...) and in KH (`DRKNS_Minjured.e4p`, ...).
- **The engine swaps them (likely).** No base or BFERF script names an `injured` prototype,
  but KH's `VCmdHospital` compares a carrying team's `GetPrototypeFileName()` with these names,
  so a team carrying a casualty *is* the `<name>injured.e4p` prototype to scripts.
- **The stretcher bone.** `paramedic_injured.vmo` has 42 bones: `Dummy02` (root), the two
  paramedics (`anchor` at x -57 with the standard bones, `anchor01` at x +62 with
  `anchor01_*`) and `Dummy03`, unrotated, at (6, 0.6, 44) in `idle`, `walk` and
  `paramedicrun2`; `paramedicput` lowers it to 7, `paramedicget` raises it from 7. The injured model has a
  patient of its own on the stretcher and the real casualty is not shown while carried
  (**confirmed** by play observation in BFERF, 2026-12-18; BFERF's `*_injured.v3o` are 33 KB bigger
  than the empty teams', the base game's compressed one 3.8 KB).
- **Lying clips lie along the person's forward axis**, head forward, the body about 10 above
  its origin (`layingwounded02`: head at x 54, feet at x -25, pelvis at 14, 11 up).

OpenEmery: `Simulation::begin_stretcher` changes a carrying team to `<prototype>injured.e4p`
when that prototype exists and back when it carries nobody (docs/sim.md "Casualties"); the
casualty gets `kPoseStretcher` and the viewer does not draw it: the team's model shows the
patient. Not yet: the team plays no one-shot clip for lifting and putting down
(`paramedicget` / `paramedicput`).

**Arrest and fight clips** (lengths measured with `tools/vmo_survey.py`, **confirmed**; which
fits which phase **likely**): `arrest` 0.999 s (the officer takes hold), `arrestidle` 6.7 s (the
officer holding), `hostage_down` 3.33 s (hands up / going down, BFERF's and KH's `ergeben`),
`kneeldown` 2.33 s, `fistfight`, `fistfight01`, `fistfight02`, `fistfightpol` (police),
`streetfight01`, `streetfight02` 4.0 s each, `fistfightend01`, `fistfightend02` 2.17 s. In
`arrest` and `arrestidle` the officer's hands reach about 31 ahead (right at shoulder height,
left at the hips; person skeleton, measured; `arrest`'s legs walk like `walk`, so it is likely the
officer walking while holding, `arrestidle` standing while holding): the suspect stands 38
straight ahead, its back (about 7 behind its middle) in the officer's hands. The simulation's phases
that pick these clips: [sim.md](../sim.md) "Arrests and fights" (`ObjectState::struggle`).

## Equipment in the hand

- **Right hand (confirmed for scripts, likely for the engine).** Equipment models are
  separate, unboned `.v3o` files (`Models/Objects/Equipment/`), with prototypes in
  `Prototypes/Objects/Equipment/` (`fireextinguisher`, `firehose01` rolled hose,
  `firehose02` nozzle, `fireaxe`, `chainsaw`, `jawsoflife`, `jumppad01`, `roadblock`,
  `emcase`, `flashgrenade`, …). Their grip is at the model's origin with the body hanging
  down (`-Z`, e.g. `emcase`, `fireextinguisher`, `chainsaw`, `jawsoflife`, `firehose01`,
  `thwbag`, `jackhammer`; `starterflag` up along `+Z`). Nothing in `Specs/` or the prototypes
  names an attach point. In `adult_anim.vmo`, `hand_r`'s `+X` runs along the arm: in
  `idleequipped`, `walkequipped`, `runequipped`, `usehose` and `waveflag`, `hand_r`'s `+X`
  points down and `+Z` points forward (so Z-up props need `-90°` about Y); in `useextinguis`,
  `usesaw` and `usescissors`, `hand_r`'s `+X` points forward, `+Y` up and `+Z` right (so Z-up
  props need `-90°` about X); guns (`idlegun`, `pistoltarget`, `idlerifle`, `targetrifle`),
  `talkmegaphone` and `useaxe` / `idleequipped2` already match `hand_r` (`render::hand_attachment_offset`).
  The script API has
  `Person::PlaceObjectInRightHand(model)` and `RemoveObjectInRightHand()` (BFERF uses
  them, e.g. `hsr.v3o` for the hose); the clips pose `hand_r` as the holding hand.
- A script's model path is usually relative to `Models/Objects/`. Base missions pass
  `HouseFurniture/…`, BFERF `Equipment/…`, KH full `mod:` paths. OpenEmery also accepts
  paths starting at `Models/` and keeps explicit device prefixes. A script prop replaces
  the equipment model until `RemoveObjectInRightHand` (sim command `PlaceInRightHand`).
  Even without native equipment, a prop selects the equipped idle and gait. A script
  can override the idle with its own clip and use `SetIdleAnimation` to restore the
  automatic choice.
- Which prototype the engine shows for each `EQUIP_*` is **not known**; OpenEmery maps them
  by name (`render::equipment_prototype`). Mods replace the prototypes or models of the
  same path (BFERF's axe is a Halligan tool).

## Playback in OpenEmery

`render/person_pose.hpp` chooses the clip from what a person does (moving, running,
equipment held, the action at the front of its list, injured, dead, carried or
carrying, the last `SwitchAnim`), trying names in order so that models without the
equipped clips still walk. The viewer gives each skinned person its own bone palette
and draws the equipment prototype at the posed
`hand_r` (the nozzle while its hose is connected). Snapshots carry what this needs
(`ObjectState::equipment`, `animation`, `action`, `Snapshot::animation_names`).

The viewer advances clips and cross-fades by the interpolated simulation time used for
positions. A pause or a stalled playout clock holds the pose. A part reused for a different
person starts with fresh playback state.

**Medical treatment.** The 911 emergency case and the replacements in AUBMP, FUBMP and
ROBMP contain `opening`, `open`, `closing` and `closed` morph clips. In those models the
rest mesh is closed. Their timings differ, so the viewer samples each transition using
the loaded model's keys. The extra `emcase2` models in those mods have no morph keys.

During `Heal` on a casualty on the ground the simulation sends `TreatmentPhase` in the
usual action pose. With the emergency case the doctor bends (`putobj`), releases the
case, straightens (`putobj_b`) and kneels (`kneeldown`) as the case opens. The case
stays open for `treatinjured1`. When the doctor stays with a stable patient the case
closes during `standup` and the bend repeats to pick it up. Standing patients use
`treatinjured2`. These phases run alongside healing and never delay pickup or orders.
An interruption returns the case to the hand immediately. The placement on the
doctor's right and the timing of pickup are estimates. A script's custom hand prop
takes precedence. When a script removes that prop during treatment, it can show
its own case on the ground without the viewer adding a second one
([medical bags](scripts.md#ambulances-and-medical-bags)).

**Walking and running.**

**Confirmed in 911.** The gait decision selects a clip. Playback uses the clip speed
from `Specs/animationinfo.xml` multiplied by `e4_animspeed` (default 1). The base
`walk` and `run` both loop at 1×. One cycle takes 999 ms for `walk` and 799 ms for
`run` in the shared adult set. The default skeletal transition takes 250 ms
(`e4_animtranstime`). OpenEmery uses those global defaults and the mounted clip settings.

Ordinary person travel starts from a running speed of 4 and halves it for walking.
The [route scale](behaviour.md#movement-and-shooting-distances) gives the following
targets before acceleration or obstacles. Shears and chainsaws apply a factor of
0.75. Pulling an object applies a further factor of 0.5.

| Person | Walking (world units/s) | Running (world units/s) |
|---|---:|---:|
| Unladen | 100 | 200 |
| With shears or chainsaw | 75 | 150 |
| Pulling an object | 50 | 100 |
| Pulling with either tool | 37.5 | 75 |

The simulation sends `kPoseRunning` with the pose. A runner starts the run clip on
the first moving tick, even below walking speed. Changes in travel speed leave the
clip clock alone. Switching between `walk…` and `run…` clips carries the elapsed time
into the new cycle, wrapping at its duration. For example, 915 ms into a walk becomes
116 ms into a run. Special orders can set their own pace. The rules for when a squad
member or civilian decides to run are [OpenEmery settings](../sim.md#behaviour-and-fleeing).

**AUBMP squad speed.** AUBMP uses the [0.7 child scale](../formats/e4p.md#person-data)
on 57 of its 58 squad prototypes. Its firefighter `FWM` has only a bind pose in its
own animation file and uses the shared gait clips. In OpenEmery the scale changes
the length of each stride while travel speed and clip duration stay the same.

`Change_Helper::AdjustPerson` in AUBMP's `FOXBFEPers.script` sets speed to 2.81
when creating crew. Under the [person speed rules](behaviour.md#movement-and-shooting-distances)
this gives 140.5 world units/s running and 70.25 walking. At steady speed the
firefighter covers about 112 units per 799 ms run cycle, about 70% of the 160
units a default runner covers. Applying the model scale to travel as well would
slow the crew twice.

An axe, extinguisher or starter flag uses `walkequipped2` and `runequipped2`.
A jump pad or jackhammer uses the pair ending in `3`. Shears and chainsaws request
`walkequipped2` or `runequipped5` followed immediately by the pair ending in `3`.
OpenEmery picks the final request first and keeps the earlier one as a fallback.

The first visible skinned part with a right hand supplies the grip for the whole
person. The main mesh comes first. Montana's `mpfd_ff` has a second firefighter
(`secondFF`) about 193 units behind it for carrying a ladder. That child also
has a right hand, even while hidden. It must not move the lead firefighter's
equipment, scripted props or hose endpoint.

The base chainsaw's bar extends toward model −X and down from the grip. The
viewer turns the saw 180° around local Z for carrying. For `usesaw` the right
hand takes the rear handle (estimated at +25 along model X). Model +X follows
the wrist's +Z and model −Z follows the wrist's +X, so the front grip reaches
toward the left hand and the bar follows the cutting stroke. Checked visually
on Montana's `mpfd_ff`. A script replacing the equipment model keeps the ordinary
clip rotation.

A script's `PushActionSwitchAnim` completes immediately. A loop (`mode="1"`, e.g.
`idleequipped2`) can play again when idle. A one-shot (`mode="0"`, e.g. `kneeldown`)
holds its last frame until replaced or interrupted by movement or work. BFERF's medic
stays kneeling until the script plays `standup` (play observation, 2026-12-17).
The base set contains both clips, lasting 2333 and 2999 ms respectively (**confirmed**).
Missing clips fall back to the person's own poses. Reissuing the same clip restarts its
sample clock. During a timed axe action the firefighter repeats the swing, while a
scripted `useaxe` still plays once.

Both playback and the server's action durations use the mounted clip speed multiplier.
The base entries all specify 1.0. Poland Mod 1.0 sets `usescissors` to 0.5 and Miami-Dade
v2.2 sets `diverwalk` to 3.0 (**confirmed** in their animation settings).

## Scripted object animations

`SetAnimation` starts a clip immediately. `PushActionSwitchAnim` starts it
when the action reaches the front of the queue. For objects other than people,
the server sends the clip name and clock in `Snapshot::child_states`, including
objects placed as static scenery. `SetAnimationTime` can seek or freeze the
clip. `StopAnimation` restores the mesh's rest pose.

The viewer matches the main mesh's morph clip without regard to case,
interpolates the vertex offsets and holds the last key. The last key's
duration would interpolate back to the first key in a looping preview.
The viewer shares 31 mesh poses per clip as needed, including both endpoints.
This covers one-shot object clips such as gates and supply reels.

## Police and combat (research of 2026-12-17)

From the clips' bone poses in `adult_anim.vmo` (`hand_r` and `pelvis` per frame) and
`Data/Specs/animationinfo.xml` (`mode` 1 loops, 0 plays once). All **likely** unless marked.

- **Weapons in the hand.** The pistol and rifle models (`Models/Objects/Equipment/`) have the
  barrel along +x and the grip at the origin (pistol x -4…16, rifle x -22…51); the aiming
  clips point `hand_r`'s +x at the target. So they hang from `hand_r` like other equipment,
  with no extra offset.
- **Rifle shooting kneels.** `targetrifle`, `shootrifle` and `kneelrifleidle` have the
  pelvis at 24 (standing: about 57). A rifleman going to aim plays `kneelrifle`, and
  `standrifle` when he gets up. There is no standing rifle aim clip. OpenEmery's light long guns
  (MP5, G36: `OEPolice::LONGGUN_SMG`, `LONGGUN_CARBINE`) never kneel: `idlerifle` with the upper
  body of `targetrifle`, and `shootrifle` on the upper body only (D-135, project decision 2026-12-17).
- **Fist strikes.** The times the leading fist is furthest ahead (ms): `fistfight` 666, 1666,
  2333; `fistfight01` 833, 1999, 3333; `fistfight02` 433, 1166, 2499; `fistfightpol` 1666, 2166,
  3499; `streetfight01` 1333, 2999; `streetfight02` 666, 1333, 2166
  (`render::fist_strikes_ms`).
- **Arrest.** No clip puts hands behind a back. `arrest` has the feet of `walk` (999 ms, the
  same keys) with the right hand forward at shoulder height (31 ahead of the pelvis) and the
  left hand forward at the waist: the officer walks **holding the person ahead of him**.
  `arrestidle` is the same grip standing. `fistfightend01` ends in that grip (the winner grabs
  the loser). `fistfightend02` moves its person forward and turns him 180° (the loser being
  grabbed). The led person walks with its own `walk`, so for the hands to rest on its back it
  must be about **38 straight ahead** of the officer (`render::kLeadForward`), not to the side.
  How the original places them is **not confirmed** (no measurement of the game itself).

## As built: police and combat (2026-12-17)

**What the simulation sends.** `ObjectState::pose` (`sim::PoseState`, protocol 20) holds what
the snapshot alone cannot say: the other person (target, opponent, the officer leading, the
person led), bits (led, leading, aiming, kneeling, hostage, panicking, police, gangster), the
front action's `mode`, `agent` and `phase`, and counters of shots fired, blows struck, hits
taken and things thrown. The counters only grow (wrapping at 256), so a client that misses a
snapshot still plays every shot, and a new client does not replay old ones. The animation
serial grows with each `SwitchAnim` or `SetAnimation`, so the same clip asked for twice
plays twice.

**How the viewer picks clips** (`render::person_clips`, the first the model has wins):

| Person | Clip |
|---|---|
| pistol drawn | `idlegun`, aiming `pistoltarget`; walking `walkgun`, running `rungun` |
| rifle | `idlerifle`; aiming or shooting kneels: `kneelrifle`, then `targetrifle` / `kneelrifleidle`, `standrifle` back up; walking `walkrifle`, `runrifle` |
| shooting | `pistolshoot` / `shootrifle` once per shot the simulation fires (the shot counter) |
| hit, not in a fist fight | `becomeshot` once (the hit counter) |
| goes down | `becomeunconsc` or `becomeunconsc2` (by the person's id), then the lying clips |
| fist fight | police `fistfightpol`, others one of `fistfight`, `fistfight01`, `fistfight02` by id |
| arresting (the action) | `fistfightend01`, then `arrestidle` |
| leading someone | moving `arrest`, standing `arrestidle` |
| led | its own `walk` / `run` / `idle`, drawn 38 ahead of the officer |
| throwing | `throwgrenade01` while walking up to throw, `throwgrenade02` once when the thing flies |
| halting persons / vehicles, redirecting vehicles | `stopperson` / `stopvehicle` / `sendvehicle` |
| negotiating, asking | `talkmegaphone` with a megaphone, else `talkto` |
| hostage, panicking | `hostage_kneel`; `panic` (civilian behaviours 2 and 6, or fleeing) |
| a flag starter | `waveflag` |

The base Halt, HaltVehicle and Redirect buttons replace the action list (**confirmed** in
the command scripts). Their signals stop the officer immediately and override movement,
aim and earlier combat gestures. A fall still takes priority. A new move ends the signal.
`RedirectCar` runs on the vehicle itself.

Checked in the viewer on the flat map with the base command scripts and `--fight-demo`.
The selected `demo_cop2` ran to a ground click, signalled with Redirect, moved again
and switched to Halt and then HaltVehicle. The officer's feet stayed planted during the
signals while the arms continued to move.

**One-shot clips** (`render::PersonAnimator`) play once over the base clip and fade back
(250 ms cross-fade on clip changes). When two arrive together the stronger one plays:
falling over kneeling over throwing over shooting over being hit. Walking off cuts a
whole-body one-shot, except the fall. `throwgrenade01` is stretched to 800 ms so the arm comes
forward when the thing leaves the hand. A blow moves the fight clip to its next strike (60 ms
before it), so the fist lands as the simulation counts the hit; both fighters face each other
because the simulation turns them.

**Shooting while moving: upper-body layering.** The upper body is the `spine_2` subtree
(both arms, neck, head: 14 of the 20 bones; `render::upper_body_mask`). While a moving person
aims or shoots, the legs and hips come from `walkgun`/`walkrifle`/`run…`, and the upper body
from `pistoltarget`/`targetrifle` or the shot clip (`render::layer_upper_body`): `spine_2`
keeps the orientation it has in the upper clip, turned about z by the angle to the target
(at most ±1.6 rad; the rest is the hips', since the person turns to its target), and the
position it has in the walk. Standing persons are turned the same way when the simulation's
facing lags the aim. Cost per layered person per frame: one more clip sample, two 3-bone
chains and 14 copies, on scratch arrays the view keeps (no allocation); a cross-fade is one
more sample and 20 rigid blends. Not measured.

**Arrest drawing.** The simulation holds the led person at its own place (`hold_point`, 40
ahead and 45 to the left in `src/sim/src/simulation.cpp` as of 2026-12-17), which put it beside
the officer, out of his hands. The viewer draws a led person (`kPoseLed`) at the officer's
interpolated transform plus 38 ahead, at its own height, blending there over 0.4 s from where
it was drawn (`SimView::place_held`). Only the picture moves; picking and the simulation use the
simulation's place. The arrest work (`ArrestRules::hold_forward` 38, `hold_side` 0, branch
`claude/police-arrest-fight-824d2c`) moves the simulation's place there too; then the viewer only smooths.

**Scripts.** `PushActionInterruptAnim` temporarily overrides the person's recorded clip.
Explicit seconds control the action length (mission 16 uses seven seconds of `usescissors`).
Without a positive duration a known shared person clip gets one pass (**likely**).
OpenEmery plays `cough` once per cough on idle contaminated people. Missions 2 and 19 insert `cough` while a person is idle or waiting, and mission 18
sets `throwgrenade02` before interrupting with `throwgrenade01`. The previous setting
is available again on completion or cancellation. Without a known timeline an untimed
interrupt still behaves like a switch. The last boolean is **unknown** and ignored.
`IsCurrentAnimation` checks the running action's clip before the recorded name.

Not yet: `fistfightend02` (the simulation snaps the held person into place, so the turn would
jump), `streetfight01`/`02` and the `mg_*` clips (no situation picks them), `demonstrate` and
`hostage_down` without a script asking, `getblended` without a script asking (no flash-grenade
effect sends one), a standing rifle aim (no clip), female clips, idle variants, one-shot clips
the person's own pose picks (`getinjuredup` loops), the paramedic team's lift and put-down clips, the cost
of animating every person every frame (not yet measured in a Release build).
