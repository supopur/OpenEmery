# Winterberg Kahdeksas 8.6 free-play calls

**First identify who owns the call.** A road accident with a `ccar_*` wreck
comes from OE's free-play director. One with a `WitchDc*` wreck comes from
Winterberg. They have different patient, recovery and completion checks.
A third kind of message, such as a request for a doctor during transport,
belongs to a unit or patient. Returning a unit to base does not close all
three kinds of call.

This guide covers the installed mod's five free-play parameter files, all
15 special-call branches, and the extra events opened by command scripts.
It excludes numbered campaign missions. The conditions below are from the
scripts and OE source. **Player steps are inferred** from those conditions,
the German hints and the bundled handbook (Christmas 2008, older than these
scripts). They are leads for play checks. No full playthrough is implied.

- [Special calls by number and message](#special-calls)
- [Medical follow-ups, traffic stops and other messages](#follow-ups)
- [Ordinary events and mode differences](#director-calls)
- [Equipment, map requirements and legacy API discrepancies](winterberg-api.md)

## Dispatch and return

1. Select the appropriate desk. In `wib_init.script`, `platz1` gets fire
   commands, `platz2` medical, `platz3` police and technical services,
   `platz4` includes mass casualty dispatch. Their legacy groups 0 through
   3 correspond to OE groups 1 through 4. For fire, choose the response
   and station and target the incident. To reinforce, target the scene
   marker or leader. A second alarm can send a different set of vehicles.
2. `leitstelle.script` creates or reuses an `estelle` marker. For a station
   order, `lst_alarmieren` uses the selected response, with left Shift,
   right Shift and right Ctrl overrides for 101, 106 and usually 107.
   `lst_func::alarmierung` reads `DOC_ALARM<n>` in `Specs/wib_AAO.xml`.
   The first character selects the alarm sequence. Each further group of
   four contains flags and a three-digit request. Flags can require siren
   mode or the first alarm, bypass the station or start another group.
   `OF_LOCKED` on the marker marks a repeat. These are **response codes**.
   `DOC_MISSION101` and `DOC_ALARM101` have independent meanings.
3. `rufe_winterberg` in `kahdeksas_sydän.script` (called **core** below)
   selects units from the fleet. A particular request may need another
   station or an off-map unit. Use the group leader for orders to a crew,
   or dismount and select an individual for tools. If a truck is missing,
   check the [parking and fleet survey](compatibility.md#winterberg-kahdeksas-86).
4. **Fire attack** — put a pump within reach, assign a water supply
   (`gf_we` on a hydrant, suitable pump vehicle or deep water), start
   the pump, place a distributor (`gf_verteiler`) and send nozzle teams
   (`gf_rohrvor`). Ctrl on the supply order or a vehicle without a pump
   selects the portable pump path. The pump operator (`ma`, or `gf` in
   a small crew) and water-on state (`wama`) matter. Use breathing
   protection for smoke and chemical suits for contamination.
5. **Technical rescue** — target the ground beside the wreck with
   `gf_tec_rettung`. It rejects the vehicle itself. It assigns shears,
   cover (diver, quick attack or extinguisher) and potentially lighting.
   `gf_tec_rettung_start` searches within 800 legacy units. For manual
   cutting, equip shears, then target a stationary, accessible wreck
   with an enclosed person. Recover submerged or lifted wrecks first.
   Check the [hazard code](#hazardous-cargo) before applying water or
   moving wreckage.
6. **Medical** — give first aid, call a doctor if needed, stabilize,
   have a stretcher team lift and load the patient, then transport to
   hospital. For many patients, request the lead emergency physician
   (LNA) and rapid response group (SEG). Establish the treatment area,
   start triage and allocate transport. In `manv.script`, ordinary
   `lna_categorize` uses life before adjustment. Above 699 usually goes
   green (seated transport), above 399 yellow (collection and transport),
   otherwise red (immediate treatment), with black for dead patients
   classified by a doctor. Existing tags and forced rechecks matter.
   The normal scan excludes contaminated patients. Decontaminate first.
7. **Clear and return** — get police to remove detainees, transport
   patients and bodies, recover wrecks with the ASF tow truck and unload
   them. `asf.script` schedules deletion after unloading. Pack equipment,
   disconnect hoses, recover the boat and board the crew. In
   `gohome_winterberg`, an empty crew compartment (except the police
   getaway car), a loaded ambulance awaiting a doctor, a missing boat
   child or a GTF with a crew hose still connected can block departure.

## Special calls

The numbers are `DOC_MISSION` suffixes in `Specs/wb_parm.xml`. The draw
column gives the **nominal random integer**, assuming all gates pass.
The message column omits the `WIB_WD_` prefix where present. The last
column gives the actual `CheckWitchDoc` case in `witchdoc_action.script`
(lines 665–878). A case number is neither the random draw nor the event ID
returned by `Game::ShowEvent`.

| Mission | Draw | Message and scene | What to do | What closes the call |
|---|---|---|---|---|
| 100 | 1–9 | `VUUN` or `VUGGV`, `random_vu_init/do`. Fewer than four injured. | Secure the road, identify cargo, cover fire, extricate, transport and tow. See variants below. | 10 · No game object with prefix `WitchDc`, including people and the core wreck. |
| 101 | 10 | `BRENNTZUG`, `ehrang_brennt`. Freight engine and four wagons on `gleis2`, one smoking and a possible spill. | Isolate and ground the line, control fire and spill, then clear the consist and spill object. | 0/default · Exact name `ehrang` gone. A spill can have that name too. |
| 102 | 11 | `TANKZUG`, `herborn_do`. Fewer than three burning objects. Tanker by an accessible house entrance. | Protect the building, handle fire and casualties, remove the tanker. | 20 · No `HerbTank*`. The script removes the first `33HerbOel` spill then. It does not check the house. |
| 103 | 12 | `ORK1`, `emma`. Storm with 7–16 initial tree throws and possible later waves. | Search roads and roofs, rescue blocked people, check vehicles for entrapment, saw or recover trees. Some lose the cuttable flag. | 25 · No `emma*` game objects. Remaining objects can trigger another 3–7 throws after the script's clock threshold. |
| 104 | 13–37 | `PMESS`, `PHILO` or `ID_FREEPLAY_EVENT_SUICIDE`, `messer_do`. One civilian. | Stop bleeding and investigate the stabbing, assess the seated person, or recover the person from water. Transport promptly. | 40 · The stored victim ID must become invalid. A dead, still valid patient fails. No attacker check. |
| 105 | 38 | `VUBAHN`, `ruess_do`. Money above 1, fewer than three injured and two burning objects. | Isolate and ground rail power, search the three cars for trapped people and triage 20–69 scattered casualties. Recover the train. | 50 · No exact `regio` objects. Separately named enclosed patients are outside this count once freed. Normal passenger service uses other child codes. |
| 106 | 39 | `PLANE`, `plane_crash`. Money above 1, fewer than three injured and no burning objects. | Search the fuselage, fight nearby fires, request mass casualty support for 40–99 additional patients. Empty the open house and clear debris and wrecks. | 55 · Every remaining `Air_Berlin` is hidden, or none remain. This is the exception where hiding suffices. |
| 107 | 40–42 | `SNOW`, `Lawine`. Money above 1, fewer than four injured. | Search the ski slope with dogs, treat and evacuate skiers. Check other calls for outstanding patients. | 26 · No injured person **anywhere**. Then attempts to restart the ski spawn. [OE misses the path occupants](winterberg-api.md#skiers-and-traffic). |
| 108 | 43 | `HITB` or `HITD`, `randale`. Fewer than four injured. | Separate fighters, disperse unarmed demonstrators with `Evacuate`, contain armed suspects, remove detainees and casualties. | 60 · No person named `randale`. Afterwards the script deletes temporary `unnschuess` bystanders. |
| 109 | 44–50 | `POLU`, `ueberfall` child 0. Intended limits below three injured and three burning objects. | Secure the exit, bring police and tactical support, stop a possible getaway and remove 3–8 suspects. | 70 · No `ueberfall` people. A valid hidden getaway with passengers fails the call. |
| 110 | 51–65 | `BMAALM`, `wt_bma`. Automatic fire alarm, possibly false. | Inspect the building, evacuate, carry casualties out and extinguish. Have a leader acknowledge the lit alarm panel. | Separate `wt_bma_quittung` route. See [alarm checks](#alarm-checks). |
| 111 | 66–68 | `POLR`, `ueberfall` child 1. Raid, 2–5 suspects and evidence. | Prepare before opening the building. Pick up evidence with an empty-handed officer before removing the last suspect. | 90 → 70 · Once no `ueberfall` people remain, any `beweis` object that reports uncarried means failure. [OE mismatch](winterberg-api.md#raid-evidence). |
| 112 | 69–73 | `MYBOMB`, `Bombenfund`. One of six ordnance models at a `wt_bomb` marker. | Cordon off, send bomb disposal (`rufe_bomber`), use the object, wait for disarming, then pick it up. | 66 · Target invalid succeeds. Burn status above 1 fails. Disarming alone leaves the object valid. |
| 113 | 74–78 | `FLUT_KELLERVOLL`, `Wasser_im_Keller`. **Disabled in this copy.** | The dormant path suggests pumping out a liquid named `hydrant*` or `flut*`. | Would store the ID on the liquid. `keller_leeren` in `fz_actions.script` deactivates it and finishes for 500. |
| 114 | 79–93 | `SHIP_EM`, `freizeitcaptain` → `captain_do`. Requires `flussfisch`. | Rescue people, extinguish if necessary, recover the craft. Clear the vessel before the final survivor disappears if possible. | 27 · No `captain*`. While any remain, a destroyed `captain` vehicle or all `captain` people dead fails. An empty person list also satisfies that failure loop. |

### Variants that change the response

- **100** — `disaster::incident_pos(0)` takes an interior point on
  `traffic_car01` through `03`. Of 15 rolls, 3, 8 and 9 make the bus
  scene with two extra destroyed vehicles and 5–14 scattered patients.
  Rolls 2 and 4 select hazardous cargo with 3–9 scattered patients.
  Both can add 1–8 sliceable wrecks with possible entrapment. The default
  branch called “bicycle” scatters one patient. The bicycle creation is
  commented out. Bus, entrapment and fire hints are probabilistic.
- **104** — after injury with the shot reason, rolls 9–11 mark a crime
  and start arterial bleeding, 3–8 produce helplessness (sometimes a
  bottle), 0–2 move the victim to `aqua` and play `drown1`. Without
  `aqua` the script adds three to the roll. A water call can therefore
  exist on a map without an engine drowning path. Check the [rescue
  boat pickup conditions](winterberg-api.md#skiers-and-traffic).
- **108** — the small fight creates 7–26 people. A roll above 90 out
  of 0–99 creates 25–74 instead. One tenth, rounded down, start injured.
  Others can fight, throw stones, shoot or demonstrate. The script's
  completion condition counts people regardless of behaviour.
- **109 and 111** — both look for an unlocked open house with ground
  access. The robbery can copy a parked civilian car within 700 units.
  After the suspect loop, the raid creates one gun or box near the
  entrance. The watcher polls `IsCeilingOpen` every five seconds. Once
  open, it waits 35 seconds before ordering the suspects to attack. A raid
  can fail at the first empty suspect count, with no grace period to
  collect evidence.
- **112** — `Use` accepts a KMRD crew on `kmrd_target`. It queues
  `ggv_check` 4, which clears cargo code 4. `pickup.script` treats
  `witchbomb` specially. `aufloesen` checks vibration and schedules
  deletion after two seconds. Handling a live device can trigger the
  explosion path. This is separate from chasing an `EFPBomber`.
- **114** — yacht with 2–5 patients or freighter with 5–9. A roll above
  14 out of 0–19 starts a fire, otherwise the yacht can capsize. The
  freighter cargo branch requires a roll above 20 and cannot run.
  `Verletzte_streuen` receives a water argument but never uses it to
  set a drowning role. Check individual rescue targets.

### Alarm checks

`wt_bma_init` finds role 100 vehicles, tags them `isbma` and arms them.
`wt_bma_scharf` polls the matching virtual area every five seconds.
A real fire may therefore set off a panel outside the special draw.
The random branch can also try to light a building or a small fire in
that area. The panel changes role, switches on special lights, tries
evacuation and can close doors at night. Smoke checks can hurt unprotected
crews and opening the roof can trigger a flashover.

Use `gf_bma_quittung` in `fuehrung.script` with a `fuehrung` leader
on a lit role 100 vehicle. In the named area every person must be neither
injured nor comatose, or be carried. Every other scanned object must be
out. The mask includes props and both house types, excluding vehicles.
A clear panel switches off and rearms. Only the alarm opened with
`OF_LOCKED` sets up the special event and `FLAG_TL` for closing it.
An empty scan passes. Check the [area and list lifetime](winterberg-api.md#alarm-panels)
before concluding this was a false alarm.

### Hazardous cargo

These are **game script rules** in `gefahrgut.script`. Inspect the cargo
(`kemlerzahl`), isolate the scene and use the appropriate protective
clothing, measurement and sealing tools. `setggv` sets user data and
the `gefahrgut` command. It rolls for a leak on random cargo. The effect
loop can stop above 95% vehicle energy outside the electrical cases.
`ggv_check` distinguishes water (1), cutting (2), movement (3), repair
or disarming (4), power off (8) and grounding (18).

| Cargo | Consequences to check |
|---|---|
| 1 · Flammable liquid | Water on a burning target can cause a flare. On a leak it can move the state to 11. Cutting, moving or trying repair while still at 1 risks ignition. |
| 2 · Alkali | Water in the active hazard branch starts a five-second explosion sequence. |
| 3 · Gas, 5 · corrosive/toxic, 6 · radioactive | Water can set 13, 15 or 16. Use protected crews and `ggv_abdichten` for repair, then check for casualties and contamination. |
| 4 · Ammunition | Use bomb disposal before cutting or moving. Check that user data cleared to zero. |
| 8 and 18 · Rail electricity | Request rail support (`rufe_nfm`), switch off with `Abschalten`, then use `Bahnerdung` and the crew's `gf_erdung`. The first transition changes same-name objects to 18. The second clears their hazard commands and codes. Water or handling before clearance can trigger `Hochspannung`. |

## Follow-ups

These use separate event IDs. Searching only for `CheckWitchDoc` misses
them.

- **RTW needs a doctor.** In `Klinik_funks.script`, `PatMonTransport`
  checks life below 350, no doctor aboard, inside the map and outside
  `aufnahme`. The ambulance stops, flashes and takes the event ID in
  user data. Dispatch the NEF **to the ambulance** (handbook §5.2.4).
  Doctor boarding in `entercar.script` queues `ErwarteNA`, which closes
  a positive ID with success and −500 points and removes the command.
- **ICU and transfer.** At local handover a flagged patient can enter
  `wt_sekundaer` with offset 10. A hidden `WTSekVer` copy looks for a
  free `bett15*` bed, then reassesses after 30–120 seconds. Check
  `WIB_WD_NOICU` if no bed was available. For fire below 340 life,
  shot or energy below 250, a living patient can generate a burn-bed,
  HTG or polytrauma transfer respectively. Send transport to the clinic.
  `wt_sekundaertransport` takes the **first** named patient, fails below
  100 life, otherwise queues lifting and boarding with code 33. At
  external handover the carried patient's `FLAG_SOSI` and stored ID give
  success and 2,000 points. Multiple patients can make that first lookup
  ambiguous.
- **ICU bleeding (`NOTOP`).** For shot or energy, a roll of 8 or 9
  overrides the transfer decision. Request `opteam` for the patient.
  `op_start` assigns a doctor and `Pat_in_OP`. The `art_blutung`
  watcher in `heal.script` sees that marker and awards 1,000. The separate
  operation loop waits for over 95% life. Death of the flagged bleeding
  patient can fail the event. Ordinary field bleeding responds to
  treatment or carrying without that flag.
- **Traffic controls.** Stop a civilian car with police and check it
  (`stoppol`, `fzkontrolle`), or set up a checkpoint. A marked vehicle
  can yield a violation (−1), tailgating (−2), expired inspection (−3),
  alcohol (−4 or −10), speed (−6) or a fleeing stolen vehicle (−5).
  `erwischt` opens and immediately closes the fine. For −5 pursue and
  recover the car. ASF unloading also checks −5 and −10 for rewards.
  `Fine` in core similarly posts immediate deductions for new squad
  injuries and deaths. None of those messages needs acknowledgment.
- **Other scene scripts.** `Schneeraeumen` can reveal snow obstacles and
  request 720 on a pile. `Bauunfall` tips a crane. The Shift-gated
  `smite` in `smite2.script` can directly invoke scene builders. These
  are not extra draws. `WEMEVENT` is 0000 here, so neither the 2011 nor
  2412 startup selection is active.

## Director calls

All **31 event types** below are enabled in Endless,
Challenge and Endless MP. They are also in the two Deluxe files. The
grouped names share a response. These are OE's current mechanics, including
the conditions in `src/sim/src/freeplay*.cpp` and `crowds.cpp`. See the
[API audit](winterberg-api.md#which-map-is-running) for missing scenes,
and [legacy free play](legacy/freeplay.md) for individual XML fields.
An enabled row does not guarantee a valid scene.

| XML name | Trigger, response and endpoint |
|---|---|
| `EFPEventFall`, `EFPEventShock` | Civilian at 75% life. Assess and transport. A living patient still present and unrescued keeps the call open. |
| `EFPEventCirculatoryCollapse`, `EFPEventFoodPoisoning` | 50% life, adult required for collapse. Search inside if needed, stabilize and transport. |
| `EFPEventHeartAttack`, `EFPEventStroke` | Adult at 25% life. Send a doctor and ambulance early. All six medical types use the unknown injury reason in OE. A different dispatch label does not produce a different diagnosis for the ICU script. |
| `EFPEventFlashStrike` | Weather-dependent strike. Search for casualties as well as fires. Resolve both, losing a majority of patients fails. A flash alone need not open a task. |
| `EFPRandomFire`, `EFPEventCigarette` | Fire point or fuel near a pedestrian. Extinguish the ignition target before burnout. Check spread separately. A failed ignition can skip the call. |
| `EFPEventShortCircuit` | Possible building fire and/or resident injury. Inspect inside, transport the patient and put out the fire if both occur. |
| `EFPGasExplosion` | Needs a gas explosion marker. Search the blast radius and clear the tracked fires and casualties. |
| `EFPEventCivilcarDefect` | Burning car. Extinguish, then tow and remove it, including after an explosion. OE withholds the transportable flag while burning. |
| `EFPEventCarAccident` | Reveals a map layout. Free linked people, transport casualties and remove tracked wrecks. See [layout counts](#road-accident-layouts). |
| `EFPEarthquake` | Fires and injuries develop during the quake. Send multiple crews, search beyond the first marker, check buildings and transport all patients. |
| `EFPEventTrafficLightFailure`, `EFPEventRailwayCrossingFailure` | Protect the junction or crossing. Send the electrical or rail specialist respectively. Use the failed lamp or either failed barrier with the technical case. Losing the object can fail the call. |
| `EFPEventSuicideDrowning` | Person follows a drowning path. Dispatch at water entry, recover and transport. Check for a separate code 104 call if no path exists. |
| `EFPEventSuicideTrack` | Approach to track, then person lies down. Negotiate before a train arrives. Treat and transport after injury. |
| `EFPEventSuicideWindow` | Upper-floor marker. Negotiate at the house or set up a jump pad before the deadline. Confirm safe exit or transport the injured jumper. |
| `EFPEventShopLifting`, `EFPPickpocketing` | Shop with occupants or theft from another pedestrian. Intercept the fleeing thief. Live arrest or rescue counts, escape fails. |
| `EFPEventCarTheft` | Thief boards a parked car and flees. Stop it, arrest and remove the driver. Capture can be recorded before the task closes. |
| `EFPRabidDog` | Animal attacks a nearby civilian. Stop the dog and check victims. Injury to the dog can resolve this call. |
| `EFPRowdy`, `EFPRunningAmok`, `EFPBecomingMurderer` | Brawler, shooter or attack on a victim. Protect civilians, use police to stop and arrest the offender, then check casualties. The director tracks the perpetrator. |
| `EFPArsonist` | Repeated ignition attempts. Stop the arsonist as well as fighting the fires. The suspect is the primary target. |
| `EFPBomber` | A civilian near a charge gets a fuse deadline. Arrest alive before detonation. The script's found-bomb pickup procedure does not meet this check. |
| `EFPDemonstration` | Control or disperse the crowd and arrest violent members. OE waits for the formed crowd to disappear, even if its leader is gone. |
| `EFPHostageTaking` | Isolate the house, negotiate, protect hostages and prepare to stop an escape. The requested getaway vehicle needs a route. Check the map before waiting for acceptance. |
| `EFPBankRobbery` | Bank occupants held until departure. Intercept the escaping suspect and protect residents. Distinguish from the scripted robbery at an ordinary house. |

### Road accident layouts

`Simulation::hide_event_layouts` groups `ccar`, `ccard`, `ccarp` and
`ccars` by the digits after the underscore. A primary `ccar` vehicle is
required. These are **placed vehicles / people**, including vehicle-shaped
scenery and potential bystanders. They are upper bounds for the response,
not counts of trapped or injured people.

| Layout | freeplay | multiplayer | dfreeplay |
|---|---:|---:|---:|
| 1 | 7 / 4 | 7 / 4 | 5 / 5 |
| 2 | 4 / 4 | 4 / 4 | 7 / 7 |
| 3 | 3 / 2 | 3 / 2 | 7 / 7 |
| 5 | 7 / 8 | 7 / 8 | — |
| 6 | 2 / 3 | 2 / 3 | — |
| 7 | 1 / 2 | 1 / 2 | 4 / 2 |
| 8 | 1 / 2 | 1 / 2 | — |
| 9 | 4 / 4 | 4 / 4 | 4 / 6 |
| 10 | — | — | 2 / 3 |
| 11 | 1 / 2 | 1 / 2 | — |

OE links named occupants **within the selected scene**. Healthy unlinked
bystanders with map traits are left out of the patient count. Tracked
wrecks include the primary vehicle and other transportable or linked
vehicles. `accident_finished` waits for their movers to disappear and for
no live unrescued patients. Removing a patient without a rescue counts as
a loss. Losing more than half fails. This path bypasses the script
[enclosure lookup problem](winterberg-api.md#trapped-patients).

### Additional rows in the Deluxe files

`fp_params_endless_d.xml` enables 44 of 48 types. `fp_params_challenge_d.xml`
enables 42 of 44. The four rows unique to Deluxe Endless here are the
explosion, forest, riot and fight rows at the end. The responses for
missing mechanics are interpretations of the labels, **not playable OE
procedures**.

| XML name | Enabled in Deluxe | Response and current limits |
|---|---|---|
| `EFPBirdFlu`, `EFPRadioactiveCloud` | Bird flu in both, cloud in Challenge | OE contaminates one civilian biologically or atomically. Decontaminate and transport if injured. No flock or moving plume in this branch. |
| `EFPHail` | Both | Rain at least 0.5. Treat scattered patients, recover damaged cars. Remaining wrecks affect success. |
| `EFPAmokDrive` | Both | Stop the reckless driver, pursue on foot if needed, remove driver, car and casualties. Requires both driving and foot paths. |
| `EFPElectricShock` | Both | Keep people away from the live box. Use a technician with a case, then clear the victims. Check the mod's target restrictions. |
| `EFPSniper` | Both | Protect civilians and send tactical police. OE uses the gangster system to handle the armed suspect. |
| `EFPTrafficJam`, `EFPHydrantDamaged` | Both | Likely clear a queue or send the water utility. No director scene builder. The mod's manual traffic and pump commands are separate. |
| `EFPMissingPerson`, `EFPHomicide` | Missing person in both, homicide in Endless | Likely search and recover, or investigate and detain. No director scene builder. |
| `EFPZombie`, `EFPSylvester` | Both | Seasonal outbreak or fireworks. No director scene builder. |
| `EFPSaboteur` | Neither | Sabotage. No director scene builder. |
| `EFPBombExplosion`, `EFPForestFire` | Endless | Search the blast scene for patients and fires. Forest fire currently chooses a burnable target. Check spread and extinguish. |
| `EFPRiotMob`, `EFPPunchFest` | Neither | OE has crowd handling for both. The installed files leave these off. The mod can still generate special call 108. |
