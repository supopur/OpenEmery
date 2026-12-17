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
- **The engine picks most clips itself (likely).** Scripts never ask for walking,
  running or using equipment; they only add clips by name: `PushActionSwitchAnim`,
  `PushActionInterruptAnim`, `SetAnimation`, and test with `HasAnimation` (`bark` marks a
  rescue dog) and `IsCurrentAnimation`. BFERF uses them a lot (`kneeldown`, `gape`,
  `case_give` when taking equipment, `idleequipped`, `holdobj2` for the jump pad).
- **Which clip fits which situation** (from the names; **likely** unless marked):

| Situation | Clip |
|---|---|
| standing | `idle` (confirmed in scripts); women `idlefemale`; variants `idle02`…`idle11` |
| walking / running | `walk` / `run` (`run` confirmed); `walkfemale`, `runfemale` |
| holding equipment | `idleequipped` (confirmed in BFERF), `walkequipped`, `runequipped` (+`2`, `3` variants) |
| heavy object | `idleheavyobj`, `dragheavyobj` |
| hose, extinguisher | `usehose`, `useextinguis` |
| axe, chainsaw, shears | `useaxe`, `usesaw`, `usescissors` (confirmed in a mission) |
| treating | `treatinjured1` (kneeling), `treatinjured2` (standing, confirmed), `defib` |
| carrying a casualty | `getinjuredup`, `idleinjured`, `walkinjured`, `putinjuredup`; the carried one the same with `02` |
| lying injured / dead | `layingwounded01`…`03`, `layingcont` (contaminated); `unconscious01`…`03` |
| getting into a car | `carenter` |
| water | `swim`, `swimidle`, `swimperson`, `diverswim` |

There is no stretcher clip; how two persons carry one is **unknown**.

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
  down. Nothing in `Specs/` or the prototypes names an attach point. The script API has
  `Person::PlaceObjectInRightHand(model)` and `RemoveObjectInRightHand()` (BFERF uses
  them, e.g. `hsr.v3o` for the hose); the clips pose `hand_r` as the holding hand.
- A script's model path is relative to `Models/Objects/` unless it starts with `mod:`
  (**likely**: base missions pass `HouseFurniture/…`, BFERF `Equipment/…`, KH full
  `mod:` paths). OpenEmery draws it over the equipment's own model until
  `RemoveObjectInRightHand` (sim command `PlaceInRightHand`).
- Which prototype the engine shows for each `EQUIP_*` is **not known**; OpenEmery maps them
  by name (`render::equipment_prototype`). Mods replace the prototypes or models of the
  same path (BFERF's axe is a Halligan tool).

## As built (2026-12-15)

`render/person_pose.hpp` chooses the clip from what a person does (moving, running,
equipment held, the action at the front of its list, injured, dead, carried or
carrying, the last `SwitchAnim`), trying names in order so that models without the
equipped clips still walk. Walk and run clips play faster with speed. The viewer gives
each skinned person its own bone palette and draws the equipment prototype at the posed
`hand_r` (the nozzle while its hose is connected). Snapshots carry what this needs
(`ObjectState::equipment`, `animation`, `action`, `Snapshot::animation_names`).

A clip a script switches to (`PushActionSwitchAnim`) plays as `Data/Specs/animationinfo.xml`
says: a looping one (`mode="1"`, `idleequipped2`) until something replaces it, a one-shot one
(`mode="0"`, `putobj03_b`, `kneeldown`) once, and then the person's own clips again
(`render::ScriptedClip`; clips the file does not list loop). The action itself ends at once,
which is why scripts wait after it (KH's `FOXUseStandrohr`: `putobj03_b`, then a 1 s wait).
Before 2026-12-17 every switched clip looped and stayed: a firefighter who had set a standpipe
kept bending over the hydrant. That the original plays a one-shot clip once and then returns
to the person's own clips is **likely** (from `mode` and the scripts' waits), not confirmed.

Not yet: `PushActionInterruptAnim` and `SetAnimation` (scripts), female clips, idle
variants, one-shot clips the person's own pose picks (`getinjuredup` loops), the
paramedic-team carrying model, the cost of animating every person every frame
(not yet measured in a Release build).
