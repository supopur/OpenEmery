# Wegberg 8 callouts

This is a reading of the installed mission, command scripts and maps. It covers
all **503 dispatch records** and the variants generated in play. It does not
establish which calls can be completed in OpenEmery or in the original game.
The player steps below are inferred from the commands, messages and radio
reports. The numbered conditions are what the scripts check.

- [Look up an Einsatz-ID](#incident-index) from a log. The same address can produce different incidents.
- [Find the right equipment](#getting-equipment) and [check what blocks the return](#finishing-a-call).
- [Compare the legacy API with Wegberg's assumptions](wegberg-api.md), including the vehicles with conflicting inventories.

## From the call to the scene

Wegberg runs a mission across several maps. Its dispatcher lives in
`Scripts/Game/Mission/WgbSim.script`. The main scene code is `Mission_Spawn`
in `Scripts/Game/Command/WGB_Mission.script`. These are separate scripts
with separate variables. OE's free-play incident generator doesn't choose
these calls.

1. `generateIncident` draws an ID from 0 through 502. `Lang/de/Einsaetze.xml`
   supplies the map, district, caller, address, initial mode (`Modus`), dispatch
   category (`Stichwort`), response groups, direction and scene key (`Zusatz`).
   Recent picks, the current map, weather, time and availability can cause a
   redraw. The first 50 slots can request a positive ID. Zero means no preference,
   even though ID 0 is a valid random choice. Some medical calls start with
   an ambulance radio message.
2. **Dispatch for the reported situation.** Use automatic dispatch or choose
   the category and units, including medical support. At the station, staff
   and send the vehicles. The map switch (`MapWechsel`) checks departures,
   including whether vehicles have left the station area. A training exercise
   has separate checks. The counter named `completedIncidentCount` in this copy
   advances in `executeDispatch`, so it isn't a count of successful rescues.
3. **Position the arriving vehicles.** Keep access to the building, water
   supply and ladder working area clear. Arrival normally sets radio status 4.
   Wait for the vehicle to stop. For equipment, the script looks for the
   actual command `vier` on the truck. A radio display alone doesn't prove
   the truck is eligible.
4. **Investigate before choosing tools.** Use the group leader's reconnaissance
   (`lageErkunden`), inspect the actual objects and people and give a radio
   report. Request more units or special services as needed. An initial
   report, the situation as seen on arrival and the final report can describe
   different things. `doRM` generates these from the evolving scene.
5. **Resolve the scene, hand over and return.** The mod can refuse release of
   the last unit. See [Finishing a call](#finishing-a-call).

### Why an ID can produce a different call

The log line with `Einsatz-ID`, `modusEinsatz` and `stichwortEinsatz` gives
the ID, the dispatcher's **final mode** and the category. Look up the final
mode below first. The index gives the **original** mode. A later scene
decision can change it again.

| Starting mode | Possible changes in `generateIncident` |
|---|---|
| 0, 8–13 | Daytime work-platform rescue (20). Only 8–10 and 13 occur in this range in the table. |
| 0 | One or several bins (30, 31), or a cat (19). Multiple bins depend on difficulty. |
| 2 | Hanging branch (18) or cat (19). Storms also favour 2, 18, 25 and 29. |
| 6 | Truck or trailer (32). |
| 8–11 | Carry assist (26–28), with a new medical combination. |
| 13, 15 | Household alarm (15) or a CO call (33, 34). A separate scene roll can add CO to 13 or 15. |
| 116 | Becomes 16, retaining the possibility of the explicit roof-spread variant. |

Modes 20, 26–28, 30, 33 and 34 have no rows of their own. Modes 31 and
32 also have one fixed row each. The table comments describe 11 (patient
transport crew) and 12 (no medical crew), but there are no rows or ordinary
generation paths for them here. There is no mode 17 in this set. A category
number such as 17 for a door call is a different field.

A false alarm can suppress ignition or produce a different actual scene.
In particular, category 3 can set a separate flag which also reaches the
scene as `fehlalarm`. A cold building, silent alarm or wet road can be
intentional. The script can still require investigation or an alarm reset.

## Getting equipment

Select an available firefighter with free hands. Most tools come from the
nearest eligible vehicle with stock. The crew member must be able to reach
the named compartment. Wait for the walk, shutter and pickup actions.
A group leader (`GF`) can delegate some jobs. Delegation needs a free crew
member and can bring one out of a vehicle. An injured, busy, linked or
hose-connected person, or someone carrying a tool, can be skipped.

### Where to look in the menu

During an active incident, select an ordinary firefighter or a breathing
apparatus wearer. The numbers below are **equipment table indices**. Other
button names reuse some numbers for unrelated actions.

| Menu or selection | Equipment shown by the script |
|---|---|
| Firefighting (`Brandbekämpfung`) | Hose basket 2, extinguisher 3, distributor 6, foam inductor 7, standpipe 10, nozzle 12, foam nozzle 14, chimney tools 25 |
| Technical assistance (`TH`) | Chainsaw 1, light mast 9, absorbent 17, debris pan 32, fan 33 |
| Traffic rescue (`TH VU`) | Separate mat, shears, spreader, glass and cribbing controls for the rescue set 5 |
| Hand tools | Axe 4, broom 16, Halligan 21, fork 29, bolt cutters 30, pike pole 37 |
| Scene safety | Triangle 8, cones 11, flashers 15 |
| Change clothing | Breathing apparatus 0, cut protection 18, turnout gear 19, high-visibility vest 20 |
| Firefighter directly | Medical backpack 26, door kit 27, gas detector 36 |
| DLK operator away from the station | Basket stretcher 22, holder 23, monitor 24 |
| Eligible non-DLK driver | Portable ladder 38 |

`WgbSim.OnClickedElement` explicitly hides the submersible pump 13, sealing
cushion 34 and grinder 35 under TH, and the shovel 28 and fire beater 31
under hand tools. Their request handlers still exist. The animal box 39
falls outside the equipment loop. With medical personnel or an `EL_A`
prototype the detector button toggles the CO reading. With an ordinary
firefighter it requests the instrument.

### Using the equipment

| Job | What to bring or check |
|---|---|
| Fire attack | Have the driver start the pump. Get a hose and a water or foam nozzle. Connect to a free outlet, place a distributor for branches, and feed the engine from a water supply for sustained use. A standpipe goes on the supply side. The mod also supports quick attack. |
| Hose team | Taking a distributor, foam inductor or standpipe can recruit a second firefighter for the hose. Left Shift suppresses this helper in the direct request. A nozzle holder may still get a hose. |
| Breathing apparatus (PA) | Use someone qualified (`ist_agt`), equip and activate the set and watch pressure. Carrying the set and breathing on it are separate states. The timer checks active protection in smoke. |
| Chainsaw | Change into cut protection (`Schnittschutz`), then get the saw. `UseChainSaw` tests the protection command and the engine's actual saw item. |
| Portable ladder (`Steckleiter`) | Select the driver. The script looks for three helpers, preferring breathing-apparatus personnel for a window rescue. Remove the reel first on 11/44/2 and 11/44/3. Retract the light mast on 11/44/1. |
| Turntable ladder (`DLK`) | Position and stabilise it, engage the auxiliary drive, then use its operator and basket controls. The stretcher, holder and monitor are on 11/33/1–3. Fit the holder before the basket stretcher. A monitor conflicts with the holder. |
| Rescue tools | Use the separate technical rescue controls for the mat, cribbing, glass tool, spreader and shears. For example, 11/44/1 and 11/52/1 appear in the rescue tool list. These controls check distance and equipment children. |
| Entry | Eight vehicles list the door kit (`Türöffnungswerkzeug`), including 11/42/1, 11/42/2, 11/44/1–3 and 11/33/1–3. The Halligan and bolt cutters have different uses. |

A tool shown in a hand may be a prop with a `Has…` command. Conversely a
firefighter can have a command and still lack the engine item required to
use it. [Equipment discrepancies](wegberg-api.md#equipment-discrepancies)
lists specific examples. Put down or return existing gear before retrying.
The station also tracks used hoses, absorbent and breathing apparatus.

## Fire and alarms

| Mode | Scene and player actions | What to check before leaving |
|---|---|---|
| 0 | General fire. The scene searches for fire-capable objects in the named trigger, with a nearby fallback. Check adjacent roofs, vegetation, bales and contents. Put out all seats of fire and search for smoke victims. | Check for smoke as well as flames. Smouldering straw can require pulling it apart with the fork (`Dunghacke`). |
| 3 | Clothing container. Bring a Halligan or bolt cutters, use the container, expose the contents and extinguish them. | Check the `containerRauch` child and the container's handled state 38. |
| 4 | Skip or roll-off container. Inspect the `LKW_civil_` group, open the container with the same tools and extinguish the contents. | Several objects can share the container name. A burning member can keep the group open. |
| 5 | Automatic fire alarm (BMA). Use an officer or leader at the panel, silence it, investigate the premises, extinguish any fire, then reset it. | Silence sets 459. Reset needs zero tracked fires and sets 460. A false alarm still needs the panel reset. |
| 6 | Car fire. Check the passenger compartment and surrounding objects. Extinguish, apply foam over the vehicle and contact police. | `timerPKW` and `burnPKW` can change the smoke and fire. Remaining `pkwRauch_` objects after knockdown prompt for foam. Mode 6 explicitly needs police handover. |
| 14 | Room fire. Gain access, use breathing apparatus, work inside, search rooms and rescue people at windows if present. | The attack script rejects some furniture targets from outside. Ventilate remaining house smoke. |
| 15 | Household smoke detector. Ring or knock, gain entry, find and use the detector. Check the kitchen, bin and rooms. Variants 1–2 can lack a fire, 2 can have a dead battery, 3–4 involve cookware, 5 a burning wastebasket and 6 calls the room-fire routine. Check for CO too. | The detector needs 5238, even if silent. Check the entry, lock, smoke and CO conditions below. |
| 16, 116 | Chimney. Check for a false alarm and spread to the roof. From the DLK basket use chimney tools until sweeping is complete. Request and position the chimney sweep for inspection. | For a marked chimney, below 3 means more sweeping, 3 still needs inspection and 538 records sign-off. Check the roof even on ordinary 16. |
| 23 | Roof fire. Look for roof and building parts above the initial target. Use elevated access and check the interior. | Ground attacks have height limits. Check detached burning parts and house smoke. |
| 30, 31 | Single or multiple bins. Open, cool or flood, check adjacent bins and bags and use the fork to separate smouldering contents. | Smoke children on `Muell…` can block return after flames stop. Check each bin and bag. |
| 32 | Truck, trailer or cargo. Inspect the selected trailer, its fire children and load. A finished, non-burning tarp can be used with free hands. | Check all remaining fires and any vehicle smoke. This uses a different spawn path from 6. |

For a smoky house, take a fan (`Lüfter`) to the accessible building, position
it and start it. A start can fail and need another attempt. `useLuefter`
tracks the house. `HausRauch_` objects block return until cleared. Smoke
victims (`Patient_Rauchgas`) can need window access, assessment and treatment.

## People, access and CO

RTW means ambulance, NEF the emergency physician's vehicle, RD the medical
service. A person already present at the address can be represented by a
hidden crew member or a marker until the scripted transfer.

| Mode | Scene and player actions | What changes the outcome |
|---|---|---|
| 8, 9, 10 | Ambulance requests a ladder rescue. In 8 the ambulance is there, in 9 both RTW and NEF are there, in 10 the physician is still needed. Send a firefighter through the marked entrance to investigate. Set up the DLK and stretcher at the marked window, transfer the patient and lower them for RD. | `DLK_Fenster` checks the basket's load, height and alignment. Mode 10 looks for a doctor with state 539 inside. Check the actual marker and crew, even if a vehicle has arrived. |
| 26, 27, 28 | Carry assist with the same three medical combinations. Send a firefighter in first. Follow the requested crew count and send in the ambulance crew with the Stryker stretcher. Wait for the carry and handover. | The count roll yields **two or three** additional firefighters. A four-person message exists but that roll cannot select it. A narrow stairwell switches 26/27/28 to 8/9/10 and marks a window. |
| 13 | Person behind a locked door (`P-Tür`). Try ringing or knocking. If necessary use the door kit to mill the cylinder, a Halligan for forcible entry, or bolt cutters on a chained door. Investigate inside. The person can be injured, dead, well or absent. | Examine the patient, call a physician to certify death if needed, replace a removed cylinder when prompted and hand over to police after forced entry. A report of no response doesn't establish that someone is inside. |
| 20 | Worker stranded on a platform. Bring the DLK alongside, interact with the worker from the basket and return them to ground level. | `Arbeiter_Hubsteiger` must gain `DummyIsLocked`, which here denotes rescue. An injured worker also needs classification and police handover. |
| 21, 22 | **21 is scaffolding, 22 is the construction roof** in the actual calls and radio reports. Treat on the scaffold or take medical personnel to the roof, then recover the patient by DLK basket stretcher and hand over. | The XML comment reverses the labels. Both use the numbered accident group. The radio checks RD handover. Neither has a dedicated roof-patient check in `werteEinsatz`. |
| 24 | Missing person. Ask police for the last direction. Search with commandable firefighters, follow the proximity cue, examine the person and arrange care or death certification. | The clue starts after a wait and polls every two seconds for a commandable `p_11/` squad member within 1200 map units. Police can give a hint instead of accepting handover while the person is still unexamined. |
| 33, 34 | CO call. 33 starts as a medical call and can lack an active leak. In 34 the ambulance is already involved and the leak flag is set. Use breathing apparatus and a gas detector, find and remove patients, identify the source, address it and ventilate. | Use the source-specific steps below. The same conditions can apply to 13 and 15 regardless of the initial report. |

### CO sources

The gas reading is a scripted value on a dummy object. Inspect the source
first. A source still carrying `Mission_Spawn` is unresolved. The following
are **in-game** actions.

| Source | Action | Follow-up |
|---|---|---|
| Grill | Pull it outdoors and stop pulling outside. | Ventilate. |
| Gas boiler (`Gastherme`) | Inspect and shut it off. | Request and position the energy supplier, then have the specialist check it. |
| Stove (`Kaminofen`) | Inspect and empty it using the debris pan (`Schuttmulde`). | Request and position the chimney sweep for inspection. |

After source control the reading must be **30 or lower**. The boiler and
stove also need state 538. This is separate from checking the chimney in
mode 16. The threshold is part of the mod's completion logic.

## Traffic, oil and technical rescue

**1 — Oil trail.** Follow the whole trail. Use absorbent (`Bindemittel`)
on untreated patches, then the broom (`Besen`) on treated ones. The manual
command checks for state 42 before sweeping. The mod also has an oil-cleaning
vehicle path and can request a street sweeper. `werteEinsatz` checks remaining
`oelspur…` objects whose prototype contains `Oelspur` and whose state differs
from 528. A wet-road false alarm can have no oil to remove.

**7 — Traffic accident or other technical rescue.** The incident key chooses
a group of objects, not a single accident type. Secure the scene, locate
patients, address any burning fuel or vehicles and deal with oil, trees,
fences and debris as present. Use the actual scene to choose work. These are
map markers found in the eligible records, so rows can overlap.

| Feature | IDs | Player action |
|---|---|---|
| Wrecks with trapped-person markers | 130, 148, 163, 174–178, 183–185, 217, 224, 228, 288–289, 371–373, 455–457 | Follow the extraction sequence below for each wreck. |
| Oil | 57, 130, 148–149, 163, 169, 174–175, 179–182, 186–187, 191, 217, 232, 291, 371–373, 455–458 | Apply the mode 1 sequence. |
| Glass on the road | 130, 148, 163, 169, 174–179, 181–183, 185–186, 217, 224, 289–290, 371–373, 455–456, 458 | Sweep loose glass. This is separate from cutting vehicle windows. |
| Tree | 174, 228, 241, 290 | Clear the tree and check for people underneath. |
| `Burn` markers | 174, 179–182, 184, 456–457 | Check for fire. The spawn roll for these markers always runs the ignition branch for 174. Other fuel and oil markers have separate logic. |
| Burning liquid or tanker reports | 188–190, 193, 223 | Check the spill itself as well as the vehicle. |
| Person buried | 196, 220 | Both use Recycling group 3. Find the worker at the pile, free the person and hand over to RD. The precise tool sequence is **unknown**. |
| Person behind a garage door | 219, 225, 226 | Look for the waving person and the `ptuer` marker. The report calls for forced entry and RD handover. The precise tool sequence is **unknown**. |
| Child or animal caught in a fence | 397–399, 446 | Use bolt cutters, both sides if prompted. Each remaining named fence needs `HasBolzenschneider`. |

### Wreck extraction

1. Set out the rescue mat and bring the kit. Stabilise the vehicle with
   `Unterbau`. `UseUnterbau` changes its user data to 2.
2. Remove glass with `Glasmaster`. The target needs `scheibe_0` and state
   at least 2. Completion advances to 3.
3. Start the truck's generator (`Stromerzeuger`). With the spreader or
   shears in hand, release Left Shift and connect to the truck's hydraulic
   unit (`Aggregat`). For a unit already deployed, target the unit itself.
   Each operator needs a connected line. [OE can refuse this step](wegberg-api.md#hydraulic-rescue-tools)
   even when the tool is visible.
4. At state 3 use the connected spreader (`Spreizer`) while `tuer_1` is
   enabled. After a scripted wait of 60–119 seconds it changes to `tuer_2`
   and reveals the first trapped-person slot. Use connected shears
   (`Schere`) on the roof to reach the second slot (90–149 seconds).
   Assess and treat the people who become accessible.
5. **Check for a second patient even if return is allowed.** The wreck
   condition in `werteEinsatz` only objects while the roof is enabled **and**
   `tuer_2` is off. Opening the door can clear it. IDs 130, 148, 175–178,
   217, 289, 371–373 and 455–457 have second-slot markers. ID 372 has both
   slots on each of three cars. Markers describe possible patients, not the
   final injury count.

## Weather and animals

| Mode | Player action | What the script checks |
|---|---|---|
| 2 | Fallen tree. Get cut protection and saw, cut the trunk and then the large sections. Clear branches and sweep sawdust. | Look for `baum_` with a broken-tree prototype or state 427, exact `part_1` through `part_3` and any `spaene…`. Smaller log fragments have other names. |
| 18 | Loose branch. Take the saw and cut protection up in the DLK basket. Move within reach of each enabled branch. | Both `Ast_1` and `Ast_2` on the tree must be off. Check the ground afterwards. |
| 19 | Cat in tree. Use the DLK basket or a staffed portable ladder. Approach with free hands and interact with the cat. It can escape to another branch. Bring it down and speak to the owner. | `DriveAwayPerson` sets the cat to 37 on capture. Owner handover is a separate interaction. No transport-box requirement appears in the capture check. |
| 25 | Loose roof tiles. Approach in the DLK basket with the pike pole (`Einreißhaken`), line up at roof height and remove each hazard. | `Use` checks horizontal and vertical reach. Any `dachteil` blocks completion. Loose falling tiles are separate actors. |
| 29 | Flooded street. Use the marked drain twice to lift the cover and strainer. Wait through the draining stages, then replace the strainer and cover. | The selected drain starts at 38. It cycles through liquid layers, reaches 39 and closes at 138. The check accepts **0, 39 or 138** on every `gull…` object, so it can also pass briefly at layer zero. No pump or sealing cushion is required by this path. |

## Finishing a call

`werteEinsatz` scans the whole scene. On the mission dummy, `ist_GF`
requests a diagnostic and `ist_ZF` signals success. These same names on
people can represent qualifications. Several failures overwrite the same
message, so clearing one can reveal another. Some loops also stop after
finding a problem. Recheck after queued actions finish.

- Check all fire, smoke, oil, patient, door and hazard conditions above.
  The scene check and the radio report use different evidence. There is no
  universal requirement in this function to transport every injured person.
- Ask a police officer (`p_polstw…`) for handover when required. Forced
  entry, a certified death, an injured platform worker, a car fire and
  police already on scene can trigger it. In 7 the special condition also
  looks for `Zaun` without `PKW` in the remarks. Handover runs another
  check with child ID 38 to avoid asking for handover again.
- Give a situation report and use the final report when ready. The ordinary
  return path checks a separate report flag outside training. A reminder
  timer can also set it. Stow installed equipment before releasing the
  vehicle. The last police and fire units have additional departure checks.

## Incident index

Find the row for the ID, then use the mode above unless the log records a
substitution. These are **26 starting modes**. `generateIncident` rejects
31 records by district, leaving **472 candidates** before other filters.
IDs in the last column include the 30 pointing to an absent Wildenrath map
and ID 338, which names Rath-Anhoven's map but Wildenrath as its district.

| Mode | Records | Candidate IDs | Excluded by district |
|---|---:|---|---|
| 0 | 191 | 0–5, 7–31, 39, 41, 43–44, 52–55, 66–67, 78, 111, 114–127, 131–139, 146–147, 155–158, 194–195, 197–203, 210–216, 218, 222, 227, 234–235, 237–238, 240, 242–243, 247–277, 279–282, 286–287, 346, 367, 374–376, 382–383, 385, 406–440 | 40, 42, 45–51, 62–65 |
| 1 | 21 | 32–38, 129, 140, 167–168, 170, 192, 447–449 | 56, 58–61 |
| 2 | 19 | 72–77, 141, 150–154, 172–173, 450–451 | 69–71 |
| 3 | 11 | 79–80, 142, 159–160, 244–246, 459 | 82–83 |
| 4 | 3 | 81, 110, 204 | — |
| 5 | 5 | 84–86, 205–206 | — |
| 6 | 49 | 6, 68, 87–101, 103, 106, 109, 143–145, 161–162, 164–166, 171, 207–209, 233, 239, 347, 357–362, 364, 452–454 | 104–105, 107–108 |
| 7 | 54 | 57, 130, 148–149, 163, 169, 174–191, 193, 196, 217, 219–220, 223–226, 228, 232, 241, 288–291, 371–373, 397–399, 446, 455–458 | 229–231 |
| 8 | 4 | 296, 307–308, 485 | — |
| 9 | 2 | 302, 486 | — |
| 10 | 5 | 278, 285, 387, 487–488 | — |
| 13 | 40 | 221, 309–314, 317–337, 339–343, 479–484 | 338 |
| 14 | 13 | 112–113, 128, 283–284, 368, 405, 489–494 | — |
| 15 | 13 | 292, 297–299, 301, 303, 315, 495–500 | — |
| 16 | 11 | 294, 300, 304–306, 400–404, 502 | — |
| 18 | 4 | 316, 464–466 | — |
| 19 | 6 | 236, 344, 366, 467–469 | — |
| 21 | 4 | 345, 348–349, 470 | — |
| 22 | 1 | 350 | — |
| 23 | 12 | 351–356, 384, 471–475 | — |
| 24 | 4 | 363, 369–370, 463 | — |
| 25 | 7 | 377–379, 386, 476–478 | — |
| 29 | 13 | 380, 388–396, 460–462 | — |
| 31 | 1 | 501 | — |
| 32 | 1 | 102 | — |
| 116 | 9 | 293, 295, 365, 381, 441–445 | — |
