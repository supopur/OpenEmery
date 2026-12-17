# Fire research: real fire behaviour and balance values

How fire behaves in real life, and how that becomes OpenEmery's fire parameters. The
contract with the other fire sessions is in [fire.md](fire.md); this file is the
research session's working document. Real-world numbers carry their source. Values
become recommendations only once the maintainer approves them, and approved values are
marked **approved** with the date.

## The maintainer's direction (2026-12-14)

Answers to the framing questions; they decide everything below.

| Question | Answer |
|---|---|
| Realism versus forgiveness | Realistic, a bit forgiving: real growth, spread and agent rules, with some slack before a fire gets out of hand. **Wildfires must be a real challenge:** once one gets out of hand, fighting it takes 30–60 minutes. |
| Game time versus real time | Not one factor (refined in the second round). **Growth and spread run 1.5× faster than real life; extinguishing takes as long as in real life** ("the fun part is fighting the fire, and it really has to be a fight, not extinguished in 40 seconds"). **Burn-out runs 3× faster:** a house burns out in about 20 minutes, a car in 10–15. Units walk and drive at real speed. |
| Breathing apparatus | No air limit; a mask lasts as long as in the original. |
| Scenario pace | The house and car scenarios in "Calibration targets" below are **approved** as they stand. |
| Weather | Random per incident (wind and dryness); it decides how wildfires spread. |
| Hoses | European hose sizes: **D** for forest fires (long, light lines), **C** for everything else, **B** for supply (hydrant to vehicle, vehicle to splitter). Some mods already do this in scripts (KH places splitters). |
| Mod timings | Mods' `burntime`/`chargetime` count **relative to the original**: our value × (mod value / original value), clamped to 0.25×–4×. |
| Fire classes that matter | All of them: A (solids) and B (liquids), gas and explosions, electrical, metals (D) and cooking oil (F/K). |
| Smoke | Dangerous: thick smoke injures people over minutes, firefighters inside need breathing apparatus, smoke blocks the view. |
| Cars | **Cars must not explode** on their own. In the original they burn for a while and then explode; the maintainer calls that "the most terrible mechanic". (Scripts may still call `Explode()`.) |
| Extinguishing agents | New feature: water (jet and spray), foam, powder, CO2, wet chemical and others, each effective or not per fire class. Optional, and must play well alongside old mods. |
| Wrong agent | Realistic consequence. Grease and metal fires flare up: the fire grows and can burn the unit. Live electrics shock the unit unless it keeps its distance or uses spray. The game warns before such an order. |
| Old mods (water only, no classes) | Fires get a class inferred from their material, used for visuals and realism. As long as the mod has no agent units, water works on everything, only more slowly on oil and gas. |
| Foam on fire engines | Yes, from a limited foam concentrate tank, as a native vehicle property (water tank, foam tank). KH already does this in its scripts. |

How the original behaves, from the maintainer's play (**confirmed** behaviour, but
not all of it is to be kept):

- A house fire left alone stays in that house: it burns out without setting its
  neighbours on fire.
- Burning cars explode after a while (to be dropped, see above).
- Handheld extinguishers only handle small fires; cars and houses need hoses for minutes.
- Smoke injures units without masks (in buildings, for example).

## What the original data lets modders set

`Specs/materials.xml` lists 151 materials in the base game; BFERF has 152 and
Kralovske Hradiste (KH) 154. Each has nine attributes. What the original does with them
is **unknown** (we have no description of the engine's fire code). The logic session
reads them as: `combustion` the heat absorbed before ignition, `maxtemp` the heat given
off by a full fire, `burntime` the seconds of full fire, `chargetime` the seconds from
ignition to full fire, `cooling` the heat lost per second, `heatres` heat taken without
effect, `force`/`forceradius` an explosion, `explode` whether it explodes. Scripts read
`maxtemp` back through `GetMaxMaterialTemperature()` and set temperatures relative to
it (for example half of it).

Values in the base game, by group (**confirmed** from the file):

| Group | Materials | combustion | maxtemp | burntime s | chargetime s | cooling | heatres | explode |
|---|---|---|---|---|---|---|---|---|
| Houses | `HouseVerySmall` … `HouseVeryLarge` | 50,000–350,000 | 2,000–3,500 | 240–360 | 80–120 | 20–500 | 0–75 | 0 |
| Trees, bushes | `TreeSmall`, `TreeLarge`, `Forest`, `Bush Hedge` … | 750–7,500 | 200–500 | 180–300 | 40–80 | 5–80 | 0–25 | 0 |
| Cars, trucks | `Car`, `EmVehicle_01..03`, `truckm03` … | 10,000–300,000 | 70,000–100,000 | 1 | 1 | 20–200 | 5–49,999 | 1 |
| Oil pools | `Oilm04`, `oil_d03_*`, `BurningOil_*` | 2,000–40,000 | 3,000–5,000 | 45–300 | 5–30 | 0–1 | 0 | 0 |
| Gas bottles, tanks | `GasBottle_*`, `Gastank01M12` | 1,000–3,500,000 | 100,000 | 1–5 | 0–30 | 0 | 0 | 1 |
| Persons | `Person`, `EmPerson_01..03b`, `PersWeak` | 1 | 1 | 1 | 1 | 0 | 1–5,000 | 0 |
| Small things | `Wood`, `Plastic`, `Standard`, `Tire`, `Barrel2` | 1,000–120,000 | 100–500 | 120–500 | 30–50 | 0–100 | 0 | 0 |

Observations:

- **Persons** differ only in `heatres`: 290 for civilians and the basic firefighter,
  rising to 800, 1,500, 2,500, 4,000 and 5,000 for the better protected units, and 1 for
  `PersWeak`. So `heatres` is how a person resists heat.
- **Fireproof objects** are made with huge `combustion` and `heatres`
  (`carTerroristM15`: 10,000,000 and 150,000,000; the mods' `Train`: 999,999 and 99,999).
- For non-exploding materials `force` equals `forceradius` and is often `maxtemp`/100
  (houses, oil). It looks like an editor default rather than a value someone chose.
- 24 of 151 materials explode; all cars and trucks are among them.

### What the two mods changed

Both mods changed the same things in the same direction, and largely to the same
values, so they probably share an ancestor. This is the community's verdict on the
original's balance:

| Change | Base | BFERF | KH |
|---|---|---|---|
| House `burntime` (s) | 240–360 | 3,000 | 4,000 |
| House `chargetime` (s) | 80–120 | 500–650 | 500 |
| `HouseInterior` | `combustion` 90,000, `maxtemp` 300, `burntime` 360 | 900,000, 4,000, 3,000 | 900,000, 3,600, 4,000 |
| Offices, apartments, bank `burntime` | 300–420 | 1,500–3,000 | 1,500–15,720 |
| Trees and forest `burntime` | 180–300 | 600–700 | 1,200–1,300 |
| Trees and forest `chargetime` | 50–80 | 300 | 500–800 |
| Oil pools, pipelines `burntime` | 45–300 | 500–2,700 | 500–2,700 |
| `Car` | explodes, `chargetime` 1 | no explosion, `chargetime` 100 | no explosion, `chargetime` 100 |
| Gas bottles | `forceradius` 500–1,000 | 2,500 | 900–1,500 |

In short: fires in the mods burn about ten times longer, vegetation is five to ten
times slower to ignite, and cars no longer explode. That matches the maintainer's
direction above.

### Agents in mod scripts (KH)

KH already models some agent rules in its scripts (read for behaviour only):

- A unit carries a foam branch pipe once it has fetched a foam canister (commands
  `FOXGetSchaumKanister`, `FOXHabeSchaumrohr`); `DUSES` marks another foam carrier.
- Extinguishing a burning electrical box (`ebox`) injures the unit by electric shock,
  with a hint to the player.
- Hazardous-goods objects (`gefahrgut`) are flagged for whether they react to water
  (`FOXCMWATREACT`) or to foam (`FOXCMSCHAUMREACT`); the wrong agent triggers a
  scripted reaction.
- Water (not foam) on a burning oil trail (`DummyIsOelspur`) spreads it two times
  in three: a new burning oil patch appears 0.5–1.5 m further, away from the unit.

So native rules for old mods must stay forgiving (water is forgiven, see the direction above), or a mod like
KH would punish the same mistake twice: once in its script, once in the engine.

### Scale

A world unit is about 1.6 cm (**likely**, docs/sim.md), so a base map is about 0.5 km
across. Distances below are in metres; divide by 0.016 for world units.

## Time scale

Three factors, all named parameters so they can be tuned in one place:

| Parameter | Value | Applies to | Status |
|---|---|---|---|
| `fire_growth_time_scale` | 1.5 | ignition, growth to full fire, flashover, spread to other objects, wildfire rate of spread | **approved** 2026-12-14 |
| `fire_burnout_time_scale` | 3.0 | fuel consumption: how long a full fire lasts until it burns out | **approved** 2026-12-14 |
| `fire_extinguish_time_scale` | 1.0 | water and agent needed to knock a fire down | **approved** 2026-12-14 |

A real duration `t` becomes `t / scale` in the game. Effects on people (heat and smoke
doses) run at real speed, since units move at real speed.

## People: heat and smoke (approved 2026-12-14; details left to the research session by the maintainer)

### Findings

**Radiant heat on bare skin** (SFPE Handbook via the NCEES PE Fire Protection
Reference Handbook, https://engproguides.com/pe-fir-handbook-1-2.pdf §10.3.3; NIST Fire
Dynamics, https://www.nist.gov/el/fire-research-division-73300/firegov-fire-service/fire-dynamics):

| kW/m² | Effect |
|---|---|
| 1 | Sunny day |
| 2.5 | Tolerable for several minutes; the typical firefighter exposure |
| 3–5 | Pain within seconds |
| 5 | Second-degree burn after about 40 s |
| 10 | A fully equipped firefighter lasts about 1 minute (Foster and Roberts, in NIST TN 1474, https://nvlpubs.nist.gov/nistpubs/Legacy/TN/nbstechnicalnote1474.pdf) |
| 12.5 | Piloted ignition of wood (some later work says 7.5) |
| 20 | At the floor at flashover |
| 60–200 | Inside flames |

Burn injury follows a **thermal dose** `q^(4/3) · t` (q in kW/m², t in s; unit
"TDU"). The SFPE form is `t = r / q^1.33`; ISO 13571 and SFPE agree within about 2×.
Commonly used thresholds are about 92 TDU for pain and 290 TDU for a second-degree
burn (O'Sullivan and Jagger, quoted by the UK HSE; **likely**, not re-read in full).
NIST's thermal classes for firefighters in gear: 25 min at 100 °C and 1 kW/m², 15 min
at 160 °C and 2 kW/m², 5 min at 260 °C and 10 kW/m², under 1 min beyond.

**Smoke kills more people than flames.** NFPA (2019 data): smoke alone caused 38 % of
fire deaths, burns alone 30 % (NFPA Journal, Fall 2022,
https://nxtbook.com/nxtbooks/nfpa/journal_2022fall/index.php?startid=76). The toxic
dose model of ISO 13571 (as reproduced by the Dutch fire service academy,
https://archief.nipv.nl/documenten/appendix-1-comparison-between-the-iso-standard-sfpe-handbook-and-aegl):

```
FED = Σ ( CO/35000 + HCN^2.36 / 1.2e6 ) · exp(CO2% / 5) · Δt      (ppm, minutes)
```

A person is incapacitated at FED 1; SFPE treats FED 2 as death. In SFPE's single
armchair room burn, CO reached 6,000 ppm and HCN 174 ppm by minute 6, which gives
incapacitation between minutes 5 and 6. Modern furnished rooms became untenable after
about 3 minutes on average (NIST TN 1455-1,
https://www.nist.gov/document/execsummaryfromnisttn1455-1feb2008pdf).

**Visibility.** Extinction coefficient `K = 8.7 m²/g × soot density` (FDS and CFAST
value); visibility is `3/K` for reflecting objects and `8/K` for lit signs (SFPE). The
tenability limit is 5 m of visibility in small rooms and 10 m in large spaces.
Walking speed in irritant smoke falls from about 1.2 m/s to about 0.3 m/s once K
reaches 0.4–0.5 per metre.

### Model and values

The heat model came out of the original's own numbers: the civilian `heatres` (290)
equals the second-degree burn dose in TDU, and the firefighter values fit NIST's
"fully equipped, about 1 minute at 10 kW/m²". So `heatres` keeps its meaning for mods.

| Parameter | Value | Meaning |
|---|---|---|
| `person_heat_dose_threshold_kw_m2` | 1.5 | radiant heat below this adds no dose |
| `person_heat_dose` | Σ max(0, q − 1.5)^(4/3) · dt | collected per person (q kW/m², dt s) |
| `person_heat_burn_dose` | the material's `heatres`; 290 if it has none | burned (injured, `INJUREREASON_FIRE`) when the dose reaches it |
| `person_heat_flee_fraction` | 0.3 | at 30 % of the burn dose (the pain threshold, 92 of 290) the person moves away from the heat |
| `person_heat_dose_recovery_half_life_s` | 30 | the dose decays with this half-life once q is below the threshold (skin cools) |
| `person_smoke_fed_per_min` | 0.22 × K × `smoke_toxicity` | toxic dose rate; K is the local extinction coefficient (1/m) |
| `person_smoke_cough_fed` | 0.3 | the person coughs, moves slower and loses health slowly |
| `person_smoke_collapse_fed` | 1.0 | the person collapses and becomes an injured person who must be rescued; the original's life drain then decides death |
| `person_smoke_fed_recovery_half_life_s` | 300 | the dose decays in clean air (more forgiving than real CO clearance) |
| `smoke_toxicity` | 1.0 by default; 0.5 wood and vegetation; 1.5 plastics, foam, tyres, cables | per material |
| mask | FED rate 0 | breathing apparatus stops the toxic dose; no air limit |

Resulting times (civilian, bare skin): 35 s at 5 kW/m², 13 s at 10 kW/m². A firefighter
with `heatres` 1500 lasts 70 s at 10 kW/m². In thick smoke (K = 1.5, 2 m visibility)
FED 1 comes after 3 minutes, in light smoke (K = 0.3, 10 m visibility) after about 15.

## Fire behaviour: findings

Source abbreviations: **Kerber** = UL, "Analysis of changing residential fire dynamics"
(2012), https://technicalpanels.fsri.org/docs/Analysis_of_Changing_Residential_Fire_Dynamics_and_Its_Implications_on_Firefighter_Operational_Timeframes.pdf;
**Lönnermark** = Lönnermark, "On the characteristics of fires in tunnels" (thesis, 2005),
https://lucris.lub.lu.se/ws/files/4559367/; **NCEES** = the SFPE Handbook tables as
reprinted in the NCEES PE Fire Protection Reference Handbook,
https://engproguides.com/pe-fir-handbook-1-2.pdf; **ERG** = US Emergency Response
Guidebook 2020, https://gacc.nifc.gov/oncc/docs/2020/2020%20ERG.pdf.

### Ignition

| Material | Critical heat flux (kW/m²) | Time to ignite at 20 / 40 / 70 kW/m² | Source |
|---|---|---|---|
| Wood (Douglas fir) | 12.5 with a pilot flame (some later work: 7.5) | 254 / 34 / 12 s | Hirschler's cone calorimeter table, via NIST |
| PU foam (furniture) | low | 12 / 1 / 1 s | same |
| Polyethylene, polypropylene, polystyrene | about 15 | 218–417 / 86–159 / 41–50 s | same |
| Paper, dry grass | about 10 without a flame (NIST TN 1481); grass only smoulders below 40 kW/m² without wind | – | NIST TN 1481 |
| Tyre rubber | 15–20 with a pilot flame, 25–30 without | – | search summaries (**likely**) |
| Car plastics (neighbouring car) | 10–20 | – | Tewarson, in VTT P521, https://sarjaweb.vtt.fi/pdf/publications/2004/P521.pdf |

Liquids: petrol has a flash point of about −43 °C (a spark ignites it); diesel 38–96 °C
(it needs heating first). Autoignition temperatures vary widely between sources (petrol
246–456 °C, diesel 177–336 °C).

### Heat release rate and energy

| Object | Peak heat release | Energy | Time to peak | Source |
|---|---|---|---|---|
| Paper wastebasket | 20–35 kW | – | – | NIST |
| Flat-screen TV | 0.31 MW | – | – | NIST TN 2303 |
| Armchair | up to 1.7 MW | – | – | NIST TN 2303 |
| Sofa | 1.8–5.2 MW | 0.6–1.4 GJ | 6–10 min | NIST TN 2303 |
| Mattress | 0.16–7.1 MW | – | – | NIST TN 2303 |
| Dry Christmas tree | 7.4 MW | – | 31 s (a watered one did not ignite) | NIST TN 2131 |
| Living room, modern furniture | about 7.5 MW | – | 7.5 min (flashover at 3:20–4:45) | Kerber |
| Living room, legacy furniture | about 6 MW | – | 37 min (flashover at 29:30–34:15, or never) | Kerber |
| Flashed-over room into a 1.8 m gap | 14.1 MW (incl. the burning facade) | – | 5 min | NIST TN 1600, https://nvlpubs.nist.gov/nistpubs/Legacy/TN/nbstechnicalnote1600.pdf |
| Whole house | no measurement; **derived** 20–50 MW for a fully involved two-storey house | 150 m² × 780 MJ/m² ≈ 117 GJ of contents | – | fire load from EN 1991-1-2 |
| Passenger car | 1.5–8.5 MW, mean 4.1 MW | 2–8 GJ | about 5 min (2010s cars), 10–38 min (older) | Lönnermark; UK EV car park guidance |
| Electric car | similar, about 8 MW incl. a 2 MW burner | 6–9 GJ | two peaks (cabin, battery) | UK EV car park guidance, https://assets.publishing.service.gov.uk/government/uploads/system/uploads/attachment_data/file/1168956/covered-car-parks-fire-safety-guidance-for-electric-vehicles.pdf |
| Bus | 29–30 MW | 41 GJ | 7–8 min | Lönnermark |
| Lorry trailer (HGV) | 13–202 MW | 10–244 GJ | 8–18 min | Lönnermark |
| Petrol pool | 1.5–2.3 MW per m² | – | seconds | Marková et al. 2020, https://www.ebi.ac.uk/europepmc/webservices/rest/PMC7014283/fullTextXML |
| Thin fuel spill | 1/8–1/4 of a pool of the same area; a spill under a car burned out in about 60 s | – | seconds | NIJ, https://www.ojp.gov/txtfiles1/nij/186634.txt |
| Douglas fir tree, 3–7 m | 7.5–42 MW | 154–885 MJ | 7–18 s; burns 2–6 min | NIST, https://www.nist.gov/node/1874341 |

Fire loads (EN 1991-1-2 Annex E, mean values): dwelling 780 MJ/m², office 420, shopping
600, library 1,500. Maximum heat release per m² of burning floor: 250 kW/m² (500 for
libraries and theatres).

### Growth, flashover, burn-out

- **t-squared growth.** Time to 1 MW is 600 / 300 / 150 / 75 s for slow, medium, fast
  and ultra-fast fires (EN 1991-1-2; dwellings and offices are "medium", shops "fast").
- **Flashover** comes at about 600 °C in the upper gas layer and 20 kW/m² at the floor.
  Modern furnished rooms flash over after 3–5 minutes, legacy ones after about 30 or
  never (Kerber). Modern houses run short of air after 8–10 minutes; opening a door or
  window then brings flashover within about 2 minutes (UL/DHS 2010,
  https://technicalpanels.fsri.org/docs/UL-FSRI-2010-DHS-Report_Comp.pdf).
- **Air-limited fire size** is about 1,500 × opening area (m²) × √(opening height, m) kW.
- **Burn-out of a room** (**derived**): 780 MJ/m² × 15 m² ≈ 12 GJ; at 4 MW through a
  window that lasts about 50 minutes, at 10 MW about 20 minutes.
- **Collapse.** Unprotected engineered floors collapsed after 6 minutes in UL furnace
  tests, solid timber floors after 18.5; with real contents in basement fires,
  3:28–12:45 (engineered floors 7:00 on average, timber 11:57). With plasterboard
  ceilings 23–45 minutes. Steel keeps 60 % of its strength at 550 °C, 40 % at 600 °C.
- **Cars.** Fire spreads from the engine bay to the cabin in 5–25 minutes, or 1–4
  minutes with burning fuel underneath (UW vehicle fire study,
  https://depts.washington.edu/vehfire/fire-pattern/proptime.html). Fuel tanks melt and
  leak rather than explode; tyres, gas struts, bumper struts and airbag inflators can
  burst. EVs burn about 90 minutes if left and can re-ignite hours later.

### Spread

| Path | Finding | Source |
|---|---|---|
| Window flames to a house 1.8 m away | up to 140 kW/m² on the facing wall; it ignited 80 s after the flames left the window | NIST TN 1600 |
| Shed to house | safe separation 3 m (small shed) to 4.6 m (larger) for a fire-hardened house; an ordinary house ignited from a small wood shed at 3 m within 6 min | NIST, https://www.nist.gov/node/1814176 |
| Design limit for a receiving wall | 12.6 kW/m² (piloted ignition of wood) | UK BR 187 (via summaries) |
| Building codes | houses with windows and combustible walls may be only 1.8 m apart (US) | NIST TN 1600 |
| Car to car | 9–20 min to the second car, then the rest of the row within about 3 min (BRE); EVs 3–46 min | BAFSA, https://www.bafsa.org.uk/assets/Downloads/BIF10a_CarParks-1.pdf |
| Most car fires | do not spread at all | FPA, https://www.thefpa.co.uk/news/parking-lessons |
| Grass | rate of spread ≈ 20 % of the wind speed at 10 m (dry, cured grass); does not spread below about 20 % curing | Cruz et al. 2022, https://mdpi.com/2571-6255/5/2/55 |
| Forest and shrub | rate of spread ≈ 10 % of the wind speed (dry fuel, strong wind) | Cruz & Alexander 2019, https://www.nrfirescience.org/node/19774 |
| Crown fire | about 3.3 × the surface rate; 27–188 m/min | Rothermel 1991, https://www.fs.usda.gov/rm/pubs_int/int_rp438.pdf |
| Slope | rate doubles per 10° uphill; downhill no lower than about half the flat rate | CSIRO |
| Embers (spotting) | the main cause of house losses in bushfires; spot fires up to 30 km ahead in extreme fires | CSIRO |
| Flame length | L (m) = 0.0775 × I^0.46 (I = fireline intensity, kW/m); hand tools are said to work up to about 1.2 m flames, engines up to 2.4 m (**unsourced** NWCG rule) | Byram |

Inside a building the fire is limited by air (ventilation-limited), outside by fuel.

### Temperatures

Flames about 900 °C (large pools 1,100–1,200 °C, flame tips 320–400 °C); flashover at
600 °C; fully developed rooms 900–1,000 °C (up to 1,200 °C); car cabins 900–1,000 °C;
lorry fires in tunnels up to 1,365 °C.

## Smoke: findings (for logic and graphics)

Smoke colour shows mostly the **stage of heating and the distance from the fire**, not
only the fuel ("reading smoke", Dodson, Fire Engineering,
https://www.fireengineering.com/firefighting/david-dodson-the-art-of-reading-smoke/):

| Colour | Meaning |
|---|---|
| Clean white, clears quickly | steam: early heating, or **water hitting the fire** (expected right after a hose starts) |
| Dirty white, grey | hot fire far inside; grey after water means the attack is working |
| Tan, brown | wood structure burning: the fire has moved from the contents into the building; **collapse warning** |
| Yellow, yellow-brown | sulphur compounds, little oxygen: **backdraft warning** |
| Black | soot from incomplete burning: plastics, fuels, tyres; dense, turbulent black smoke ("black fire") means flashover is close |

Soot yields (g of soot per g of fuel, SFPE via NCEES): wood 0.015, petrol about 0.04,
mineral oil 0.10, polystyrene 0.16, PVC 0.17, flexible PU foam 0.13–0.23, aromatic
liquids 0.18. Under-ventilated fires make about 3× more smoke and 5× more CO. No lab
value was found for tyres; treat them like polystyrene (**assumption**). Electrical fires
burn PVC cable insulation: grey-black, acrid smoke with HCl (inferred from PVC data).

Smoke production for the simulation: soot (g/s) = soot yield × heat release (kW) / heat
of combustion (kJ/g). A 7.5 MW room of wood gives about 9 g/s of soot; of modern
upholstered furniture about 80 g/s. Visibility from soot density: see "People" above.

## Extinguishing: findings

Source abbreviations: **FLOW** = Grimwood, "Flow-rate" (2020),
https://www.highrisefire.co.uk/docs/FLOW-RATE%20202004.pdf; **SFPE NZ** =
https://www.highrisefire.co.uk/docs/sfpe-TP2004-1.pdf; **FSRI 2013** =
https://technicalpanels.fsri.org/docs/DHS2013_Part_III_Full_Scale.pdf.

### Fire classes

From Wikipedia "Fire class", which tabulates ISO 3941, EN 2, NFPA 10 and AS/NZS 1850
(https://en.wikipedia.org/wiki/Fire_class):

| What burns | Europe (EN 2) | US (NFPA 10) | Examples |
|---|---|---|---|
| Solids | A | A | wood, paper, textiles, furniture, many plastics, buildings |
| Liquids | B | B | petrol, diesel, oil, paint, solvents |
| Gases | C | B (with liquids) | natural gas, propane, butane, hydrogen |
| Metals | D | D | magnesium, sodium, lithium metal |
| Live electrical equipment | no class (a pictogram) | **C** | switchboards, transformers, appliances |
| Cooking oil and fat | F | K | deep fryers, chip pans |
| Lithium-ion batteries | L (new, ISO 3941:2026) | none | e-bikes, EV batteries |

The letter C means gas in Europe but live electrics in the US. The engine should key
behaviour to what burns and show the letters of the player's region (the model enum
`FireClass` already does: Solid, Liquid, Gas, Metal, Electrical, CookingOil).

### Agents against classes

✔ works · (✔) limited · ✖ useless · ☠ dangerous. Sources: Wikipedia "Fire class"; ERG
guides 115 (gas), 128 (liquids), 147 (lithium), 170 (metals).

| Agent | A solids | B liquids | C gas | D metal | Live electrics | F cooking oil |
|---|---|---|---|---|---|---|
| Water jet | ✔ reaches deep | ☠ splashes and spreads the burning liquid | ✖ (cools tanks) | ☠ hydrogen, explosive | ☠ conducts | ☠ boil-over fireball |
| Water spray | ✔ best cooling per litre | (✔) heavy oils only; ✖ petrol | ✖ flame; ✔ cools tanks, disperses gas | ☠ | (✔) only at distance | ☠ |
| Class A foam, wetting agent (0.1–1 %) | ✔ penetrates better | ✖ | ✖ | ☠ | ☠ | ☠ |
| Class B foam (AFFF, fluorine-free; 3 %) | ✔ | ✔ the standard for spills | ✖ | ☠ | ☠ | (✔) |
| CO2 | (✔) surface only, re-ignites | ✔ small fires | ✔ small fires | ☠ magnesium burns in CO2 | ✔ preferred, no residue | ✖ |
| ABC powder | ✔ but no cooling | ✔ | ✔ | ✖ | ✔ (residue ruins electronics) | ✖ |
| D powder (sodium chloride, graphite), dry sand | ✖ | (✔) sand dams a spill | ✖ | ✔ | – | ✖ |
| Wet chemical | ✔ | (✔) | ✖ | ☠ | ☠ | ✔ the only proper agent |
| Fire blanket, lid | (✔) small | (✔) small | ✖ | (✔) | – | ✔ (a lid is better) |

The dangerous cases, quantified:

- **Water on burning cooking oil:** the oil is far above 100 °C, water sinks, flashes
  to steam (1 L → about 1.7 m³) and throws out burning oil: a fireball of about 1 m from
  a few millilitres in a classroom demonstration, several metres from a pan
  (https://edu.rsc.org/exhibition-chemistry/a-flash-in-the-pan/3007814.article).
- **Water on metal fires:** hydrogen forms and can explode, worst indoors (ERG 170).
- **Water on live electrics:** German VDE 0132 minimum distances for a C nozzle
  (100–200 L/min): spray 1 m up to 1 kV, 3–5 m for high voltage; solid jet 5 m up to
  1 kV, 5–8 m for high voltage; unknown voltage 5 m spray, 10 m jet. Larger B nozzles
  need 6–18 m (https://forum-verlag.com/fachwissen/elektrosicherheit-und-elektrotechnik/din-vde-0132-abstaende-brandbekaempfung/).
  Counterpoint: water on burning EV batteries caused no measurable current at the nozzle
  (FPRF 2013, https://www.energy.gov/sites/prod/files/2014/02/f8/final_report_nfpa.pdf).
- **Extinguishing a leaking gas flame:** do not, unless the leak can be stopped; the gas
  then forms an explosive cloud (ERG 115). Close the valve and let it burn out.
- **CO2 in closed rooms:** above 17 % people die within a minute; 72 deaths from CO2
  system discharges 1975–2000 (US EPA, https://www.epa.gov/sites/production/files/2015-06/documents/co2report.pdf).
- **CO2 and powder do not cool:** hot solids re-ignite unless water follows.

### Devices: flow, reach, duration

| Device | Flow | Reach | Lasts | Source |
|---|---|---|---|---|
| Water extinguisher 9 L | about 0.15 L/s | 5–6 m | 55–90 s | Gloria, Amerex data sheets |
| Foam extinguisher 9 L | about 0.15 L/s | 4–4.5 m | 60–80 s | Gloria |
| ABC powder 6 kg (34A–43A, 233B) | about 0.3 kg/s | about 6 m | 15–22 s | Gloria P 6 PRO |
| CO2 5 kg (89B) | about 0.38 kg/s | 3–5 m | 9–16 s | Gloria, Chubb |
| Wet chemical 6 L (75F) | about 0.12 L/s | 1–4 m | 35–60 s | Fireblitz |
| D line, hollow-jet nozzle | ≤ 100 L/min | – | tank | Bavarian TLF-W specification, https://www.innenministerium.bayern.de/assets/stmi/sus/feuerwehr/d2_16a_03_22_techn_baubeschreibg_tlf_wb_202207.pdf |
| C line, hollow-jet nozzle | 100–235 L/min | up to 36 m | tank or hydrant | same; Rosenbauer |
| B nozzle | 380–715 L/min | 40–50 m (750 L/min model) | – | Rosenbauer |
| US 1¾" line | 380–680 L/min (150 gpm typical) | about 19 m (smooth bore) | – | Firehouse; Fire Engineering |
| Deck gun, portable monitor | 600–4,000 L/min | up to 41 m | – | TFT Masterstream |
| Aerial ladder waterway | about 3,800 L/min (1,000 gpm) | – | – | Pierce |
| Airport crash tender, roof turret | 6,000–9,000 L/min | about 100 m | – | Rosenbauer Panther |
| Fireboat (FDNY) | up to 189,000 L/min in all | – | – | Wikipedia |

Extinguisher ratings: 13A / 21A / 27A mean a burning wood crib 1.3 / 2.1 / 2.7 m long;
233B means a 7.3 m² tray of heptane, the largest test fire. In the US, 1-A is worth
4.7 L of water and 1-B about 0.09 m² for an untrained user.

Vehicle tanks: German LF 10 1,200 L, HLF 20 1,600 L, LF 20 2,000 L, TLF 4000 4,000 L
water plus 500 L foam concentrate (DIN 14530-21); US pumper at least 1,135 L (300 gal),
typically 1,500–2,800 L; airport crash tender 10,000–12,500 L water, 1,370–1,500 L foam
concentrate and 250 kg powder. KH's water script uses 100–10,000 per vehicle type, a hose
draw of 10 per second, a tank engine cannon 37, a ladder cannon 25, a supply line 50
(37 from a hydrant); probably litres and litres per second (**likely**).

Foam: class B spills need 4.1 L/min of foam solution per m² (NFPA 11), applied at least
15 minutes; airport foam at 5.5 L/min/m² controls 90 % of a fuel fire in 1 minute (FAA
AC 150/5210-6C). Concentrate is mixed at 3 % (class B) or 0.1–1 % (class A): 100 L of
concentrate makes 3,300 L of class B foam solution.

### How much water

- 1 L/s of water absorbs 2.6 MW when it evaporates (SFPE NZ). Only part of it does:
  about a third in classic research, 0.5 for a jet and 0.75 for a fog nozzle in SFPE NZ's
  design values, 5–10 % in interior attacks by FSRI's estimate.
- **There is a critical flow** below which water only delays burn-out, and a broad
  optimum above it (Särdqvist, Lund 1999, https://lup.lub.lu.se/search/files/4905619/1266413).
- Real knockdown: a single room fire took under 380 L (often under 100 gal), one
  11-second burst cooled a flashed-over room from 260 °C to under 120 °C outside the door
  (FSRI 2013); 87 % of 290 NZ working structure fires were put out with 600 L/min or
  less (FLOW). Hidden fire regrows within about 40 seconds when the attack pauses.
- A conventional car fire takes 2,000–4,000 L (CTIF, https://ctif.org/node/2042) or
  750–1,100 L in another comparison; about 5 minutes. EV battery fires 1,000–10,000 L in
  tests, up to 88,800 L in a real one; 13 % re-ignite.
- Required flow by area: the US NFA formula asks 13.6 L/min per m² of fully involved
  floor, European practice 1.1–5 L/min/m² (FLOW). A 50 % chance of saving the building
  is lost once the fire reaches about 86 m².

### Gas and BLEVE

- Burning gas: close the supply, let it burn out; do not aim water at the release point.
  Isolate 100 m for a leak, 1,600 m for a gas tank in a fire (ERG 115).
- A pressure vessel heated by fire fails (BLEVE). ERG minimum time to failure under flame
  impingement: 4 min for a 100 L tank, 5 min for 2,000 L, 9 min for 140,000 L; 2-tonne
  propane vessels in jet-fire tests all failed within 5 minutes (HSL,
  https://www.icheme.org/media/10224/xv-paper-09.pdf).
- Cooling water (ERG): L/min ≈ 3.8 × 5 × √(US gallons); 97 L/min for a 100 L tank,
  435 L/min for 2,000 L.
- Fireball: diameter 5.8 × M^(1/3) m and duration 0.45 × M^(1/3) s (M = kg of fuel,
  below 30 t). At about 4 fireball radii, exposed skin burns in 2 s.

## The model (proposed to the logic session)

Every quantity is a named parameter; real-world values are given before time scaling.

### Per burning place

A burning place is a prototype's fire child or a map FireObject. It has:

- `ignition_dose` (kJ/m²): heat collected towards ignition;
- `heat_release` (MW): its fire size now; `heat_release_peak` (MW) for its category;
- `fuel` (MJ): what is left to burn;
- `residual_heat` (0–1): heat left in the fuel after the flames are knocked down;
- its fire class, smoke yield and toxicity, from its category.

### Ignition

`ignition_dose += max(0, q − critical_heat_flux) · dt` (q = heat flux on the place,
kW/m²); it ignites when the dose reaches `ignition_energy`. Below the critical flux the
dose decays (half-life 60 s; the original's `cooling` scales it). Flame contact counts as
q = 60 kW/m². A place being wetted (water or foam on it in the last 60 s) cannot ignite:
that is how crews protect exposures.

### Growth and burn-out

- Growth: `heat_release = peak · (t / time_to_peak)²` until the peak (t-squared), with
  `time_to_peak` divided by `fire_growth_time_scale`.
- Inside a building the peak is capped by air until a window breaks or a door is opened;
  then flashover follows (modern rooms: about 2 min real).
- Fuel: `fuel −= heat_release · fire_burnout_time_scale · dt`. Below 30 % of the start
  fuel, heat release falls in proportion (decay). At zero the place has burned out
  (`OBS_FULLBURNED`).

### Heat to the surroundings

Radiation from a point source: `q = 0.3 · heat_release / (4π r²)` (30 % radiated), with r
measured from the place's centre and at least its flame radius. Wind leans the flames:
downwind flux is multiplied by `1 + 0.03 · wind_kmh · cos θ` (a game approximation, not a
sourced formula). People and other places receive the sum from all fires. The prototypes'
fire child outer radius can cut the reach for speed.

### Extinguishing

Each agent stream has a suppression power `S` (MW) = flow × `agent_power[agent][class]`.
With `critical_fraction` f = 0.3:

- if `S < f · heat_release`: the fire is not controlled; it only grows more slowly
  (growth × (1 − S / (f · heat_release)));
- otherwise `d(heat_release)/dt = −(S − f · heat_release) / knockdown_time[category]`.

So a stream that is twice the critical value knocks a fire down in about
`knockdown_time / f × ln 2`; a weak stream never does. This reproduces the critical flow
and the approved scenario times.

After knockdown `residual_heat` is 1. Cooling agents (water, foam, wet chemical) remove it
at `S / (heat_release_peak · overhaul_time[category])` per second; it also decays on its
own with half-life `cooldown_time[category]`. If it is above 0.3 and no cooling agent has
reached the place for 30 s, the fire re-ignites at 20 % of its peak. Powder and CO2 knock
flames down but leave `residual_heat` at 1, so they need water to follow.

### Wrong agents (approved: realistic consequences, with a warning before the order)

| Case | Effect |
|---|---|
| Water (jet or spray) or foam on cooking oil | fireball: radius 2 m (pan) to 4 m (fryer) for 2 s at 100 kW/m²; the fire jumps to full size and ignites places within the fireball |
| Water or foam on burning metal | flare-up: heat release +50 %, and every 5 s of water a small hydrogen blast (1–2 m, light injuries) |
| Water jet on a burning liquid | the burning liquid spreads: pool area +20 % per 10 s of jet (as KH does in its script) |
| Water near live electrics | electric shock (`INJUREREASON_ENERGY`) inside the distance: jet 5 m (low voltage) or 10 m (high voltage), spray 1 m or 5 m. Outside it water works, but the fire re-ignites until the power is cut |
| CO2 inside a building | the unit collects smoke dose 0.2 per 5 kg discharged (low oxygen) unless masked |
| Leaking gas flame put out while the valve is open | a gas cloud forms; it explodes after 10–30 s unless the valve is closed |

### Agents switched off (approved for old mods)

When the loaded mods have no units with agents other than water (no native agent
property), the class still comes from the material (for smoke and visuals), but water
works on every class with `agent_power` at half its class A value, with no hazards: a
gas flame can be put out with water, electrics are not live, nothing flares up. Mods
that script their own penalties (KH) keep them; the engine adds none.

### Gas

- A gas leak flame burns at a size set by the leak (0.5–2 MW for a cylinder valve) until
  the valve is closed (a new command) or the container is empty; closing it puts the
  flame out within 5 s.
- A gas cylinder or tank in flames counts down to a BLEVE: 4 min real (100 L), up to
  9 min (large tanks), divided by `fire_growth_time_scale`. Cooling at the ERG rate stops
  and reverses the countdown; half the rate halves its speed.
- The BLEVE is a fireball of diameter 5.8 × M^(1/3) m lasting 0.45 × M^(1/3) s (11 kg
  propane: 13 m, 1 s) plus a blast; materials that set `force`/`forceradius` use those
  for the blast.

### Vehicles

Vehicles never explode on their own (approved), whatever `explode` says for vehicle
materials. Tyres, struts and airbag inflators pop (a sound and a 1 m puff that injures
only someone touching the car). A script's `Explode()` still works.

### Electrical

A place of class Electrical is "live" until the power is cut (a new command or a script).
While live, its `residual_heat` never decays, so it keeps re-igniting, and water shocks
units as above. Once cut, it burns as class A (or B for transformer oil).

### Wildland and weather (random per incident)

Vegetation burns place by place (trees, bushes; grass as cells), driven by the same
radiation and ignition rules, with rate-of-spread targets that the logic tunes against:
grass ≈ 20 % of the wind speed, forest surface fire ≈ 1–5 m/min real in moderate wind,
crown fire ≈ 3.3 × the surface rate; ×2 per 10° uphill. Proposed weather roll per
incident: calm (0–5 km/h) 30 %, moderate (10–20 km/h) 50 %, strong (25–40 km/h) 20 %;
dryness normal, dry or very dry. Strong wind with dry fuel adds embers that start spot
fires 50–200 m downwind.

### Smoke

Each place emits soot at `soot_yield × heat_release / heat_of_combustion`. Inside a
building the soot fills its volume and leaves through openings (the logic chooses the
zones); outside it forms a plume that leans with the wind. The extinction coefficient
K = 8.7 m²/g × soot density gives visibility (3/K) and the toxic dose (see People).
Graphics take colour from the table below and add white steam where water evaporates.

### Mapping the original's material values

| Attribute | Use |
|---|---|
| `burntime` | scales our burn duration by (value / the same material's value in the base game), or by (value / base median of its category) for materials the base game lacks; clamped to 0.25×–4× (approved) |
| `chargetime` | scales `time_to_peak` the same way |
| `combustion` | scales `ignition_energy` the same way; 1,000,000 or more means fireproof |
| `maxtemp` | the script-visible temperature scale: temperature = heat_release / peak × `maxtemp` (scripts set temperatures as fractions of `GetMaxMaterialTemperature()`) |
| `cooling` | scales the decay of `ignition_dose` relative to the base value |
| `heatres` | for persons: the burn dose in TDU (approved); for objects: ignored |
| `force`, `forceradius` | blast of a non-vehicle material that explodes |
| `explode` | honoured for gas bottles, tanks and explosion materials; ignored for vehicles (approved) |

Material names decide the category for old mods (case-insensitive): `House`, `Office`,
`Apartm`, `Bank`, `Shop`, `Facility`, `Factory`, `Depot`, `Hall` → building; `Interior`,
`room` → room; `Car`, `Vehicle`, `truck`, `bus`, `convoy` → car or lorry; `Tree`,
`Forest` → tree; `Bush`, `Hedge` → bush; `Oil`, `fuel`, `pipeline` → liquid fuel;
`Gas` → gas container; `Tire` → tyres; `Plastic` → plastic; `Explosion`, `bomb`,
`kazonka` → explosion; `Person` → person; anything else → `Standard` (solid).

## Values per category (real-world, before time scaling)

Status: derived from the sources above to meet the approved scenario targets; the logic
session tunes `ignition_energy`, `knockdown_time` and `overhaul_time` against the
calibration targets.

| Category | Class | Peak heat release | Time to peak | Fuel | Critical flux kW/m² | Ignition energy kJ/m² | Knockdown time s | Overhaul time s | Soot yield | Toxicity | Smoke colour |
|---|---|---|---|---|---|---|---|---|---|---|---|
| Room (interior child) | A | 7.5 MW | 5 min (flashover 3.5–5 min) | 12 GJ | 12.5 | 300 (furniture) | 30 | 60 | 0.10 | 1.5 | grey → black; brown once the structure burns |
| Building part (exterior child) | A | 10 MW | 10 min after its room | 20 GJ | 12.5 | 1,500 | 45 | 120 | 0.03 | 1.0 | brown → black |
| Car | A (fuel B) | 5 MW | 6 min | 5 GJ | 15 | 1,500 | 45 | 180 | 0.10 | 1.5 | black |
| Bus, lorry | A | 25 MW | 12 min | 40 GJ | 15 | 2,000 | 60 | 240 | 0.10 | 1.5 | black |
| Tree (conifer) | A | 10 MW | 30 s | 2.5 GJ (game; real 0.15–0.9) | 10 | 600 | 20 | 60 | 0.015 | 0.5 | white-grey, darker when fast |
| Bush, hedge | A | 2 MW | 60 s | 0.6 GJ (game; real about 0.1) | 10 | 400 | 15 | 30 | 0.015 | 0.5 | white-grey |
| Grass (per m²) | A | 0.2 MW | seconds | 7 MJ | 10 | 50 | 5 | 0 | 0.015 | 0.5 | white-grey |
| Petrol pool (per m²) | B | 2 MW (thin spill 0.4) | seconds | 32 MJ per mm depth | any flame | 0 | 10 | 0 | 0.04 | 1.0 | black |
| Diesel, oil pool (per m²) | B | 1.5 MW | 30 s | 36 MJ per mm | 20 | 500 | 15 | 30 | 0.10 | 1.0 | heavy black |
| Gas leak flame | C | 0.5–2 MW | instant | container | – | – | 5 | 0 | 0.005 | 0.2 | almost none |
| Electrical cabinet | Electrical | 0.5 MW | 3 min | 0.3 GJ | 15 | 1,000 | 20 | 60 | 0.17 | 2.0 | grey-black, acrid |
| Deep fryer | F | 1 MW | 30 s | 0.6 GJ (20 L) | – | – | 10 | 120 | 0.10 | 1.0 | black |
| Metal (magnesium) | D | 1 MW | 60 s | 0.5 GJ | 30 | 3,000 | 30 | 120 | 0 (white oxide) | 1.0 | brilliant white |
| Tyres (stack, per tyre pair) | A | 1 MW | 3 min | 1 GJ | 15 | 1,500 | 60 | 240 | 0.16 | 1.5 | thick black |
| Standard solid, wood | A | 0.5 MW | 3 min | 0.2 GJ | 12.5 | 800 | 20 | 60 | 0.015 | 0.5 | grey |
| Plastic | A | 0.5 MW | 2 min | 0.2 GJ | 15 | 1,000 | 20 | 60 | 0.16 | 1.5 | black |

### Agent power (MW per L/s or per kg/s)

Water: 2.6 MW per L/s × efficiency (jet 0.35, spray 0.6). Powder and CO2 calibrated so
that a 6 kg / 5 kg extinguisher puts out its rated tray fire (233B / 89B) within its
discharge time.

| Agent | A | B | C | D | Electrical | F | Cools |
|---|---|---|---|---|---|---|---|
| Water jet | 0.9 | ☠ spreads | 0 | ☠ | ☠ inside distance, else 0.9 | ☠ | yes |
| Water spray | 1.6 | 0 petrol, 0.5 heavy oils | 0 (cools tanks) | ☠ | ☠ inside distance, else 1.6 | ☠ | yes |
| Class A foam (water + 0.5 %) | 2.0 | 0 | 0 | ☠ | ☠ | ☠ | yes |
| Class B foam (3 %) | 1.6 | blanket: controls `flow / 4.1 L/min` m² in 60 s, no re-ignition for 15 min | 0 | ☠ | ☠ | 0.5 | yes |
| CO2 | 3 | 15 | 15 | ☠ | 15 | 0 | no |
| ABC powder | 6 | 30 | 30 | 0 | 20 | 0 | no |
| D powder, dry sand | 0 | 2 (sand) | 0 | 10 | 0 | 0 | no |
| Wet chemical | 1.6 | 0.5 | 0 | ☠ | ☠ | 8 | yes |
| Fire blanket | small fires only (≤ 0.3 MW): out at once | | | | | ✔ pans ≤ 1 MW | no |

With agents switched off: water jet 0.45 and spray 0.8 on every class other than A,
no ☠.

### Hoses and equipment (European sizes, approved)

| Equipment | Flow (default) | Range | Reach jet / spray | Notes |
|---|---|---|---|---|
| D line | 50–100 L/min (75) | – | 15 m / 5 m | light and long; forest fires |
| C line | 100–235 L/min (200) | – | 25 m / 8 m | everything else |
| B nozzle | 400 L/min (380–715) | – | 35 m / 12 m | two firefighters |
| B supply line | up to 1,200 L/min | – | – | hydrant to vehicle, vehicle to splitter |
| Splitter | B in; 2 C and 1 B out (2B-CBC, Luxembourg handout) | – | – | – |
| Hydrant | 800–1,600 L/min (DVGW W 405 over 2 h) | – | – | unlimited water |
| Tank engine cannon | 2,000 L/min | – | 45 m | from the tank |
| Ladder (DLK) monitor | 1,600 L/min | – | 40 m from the basket | needs a supply line |
| Airport crash tender turret | 6,000 L/min | – | 80 m | foam |
| Fireboat monitor | 5,000 L/min each | – | 80 m | unlimited water |
| Extinguishers | see "Devices" above | | | refill at a vehicle |

Vehicle tanks as a native vehicle property (approved): water litres, foam concentrate
litres. Defaults: LF 10: 1,200 + 60; HLF 20: 1,600 + 120; TLF 4000: 4,000 + 500; airport
crash tender: 12,000 + 1,400 + 250 kg powder. (The foam litres of LF 10 and HLF 20 are
**unsourced** proposals; the TLF 4000 value is from DIN 14530-21.)

## Calibration targets (game time)

The logic session tunes the placeholders until these come out.

| Scenario | Without intervention | With intervention | Status |
|---|---|---|---|
| **Room fire in a detached house** | flashover at about 3 min; whole house about 10 min; roof collapse 5–10 min after that; burned out about 20 min; neighbours at 6 m or more do not catch (as in the original) | one C line before flashover: knocked down in about 1 min; after flashover the house needs 2–3 lines and 10–15 min | **approved** 2026-12-14 |
| **Car fire** | cabin burning at about 4 min; burned out about 12 min; a car parked next to it catches after 6–13 min; no explosion, tyres pop | extinguisher works only in the first ~2 min (needs water after); one C line: about 5 min including cooling, 800–1,200 L | **approved** 2026-12-14 |
| **Forest edge** | front moves 1.5–7 m/min with the weather; a 200 m wood burns 30–120 min | each C or D line holds about 20 m of front; a fire that got away needs 4–8 lines or 30–60 min | shown with the weather question; **approved in outline** |
| **Fuel spill** (20 m² of petrol from a crashed car) | flares to full size in seconds (8 MW as a thin spill); burns out in about 20 s to 1 min unless a leak feeds it; ignites cars within about 2 m | one C line with class B foam: controlled in about 1 min, no re-ignition after; water jet spreads it; agents off: water puts it out in 2–3 min | proposed |
| **Row of terraced houses** | the next house catches through the roof space after 7–13 min; a row of six burns over about an hour | protect the neighbours with spray (a wet house cannot catch) while 2–3 lines attack | proposed |
| **Gas cylinder in a house fire** | BLEVE after about 3 min of flames on it: 13 m fireball, blast | cool it with about 100 L/min of spray and the countdown stops | proposed |

## Open questions

- **Scale:** one world unit ≈ 1.6 cm is **likely** (docs/sim.md); every distance here
  depends on it.
- **The original's own fire rules** (what `combustion`, `cooling` and the fire child
  radii do) are **unknown**; the relative mapping works without knowing them.
- **New commands:** who closes a gas valve and who cuts the power (a firefighter, the
  utility company, a script), and how long it takes.
- **Hose lengths:** proposed maximum before pressure runs out: D 300 m, C 200 m, B
  1,000 m (with relay pumps); not yet discussed with the maintainer.
- **Weather roll:** the percentages above are a proposal.
- **Lithium-ion and EV fires** (class L): not discussed yet; the findings above are ready.
- **Building collapse:** what it does to units inside and to fire children (logic and
  scripts).
- **Smoke inside buildings:** one zone per building or per fire child.

## Rain

What the game does with rain is in [fire.md](fire.md) "Rain": outdoor fires (vehicles, trees, roofs
and walls of a building, things in the open) spread and grow slower, rooms and persons are
unaffected. **The three numbers are balance choices, not measured values**, and no source here
fixes them. The direction is the one fire science gives: wet fuel needs more heat to ignite (more of
the absorbed energy goes into drying it) and burns and spreads slower, until moisture alone stops
spread (the "moisture of extinction" of Rothermel's surface fire model, USDA Forest Service
INT-115, 1972); a fire in a building's rooms is shielded from rain. Starting values were picked
(by calculation and a unit test, not by a measured run) so that a house 6 m away that ignites
downwind in a 5 m/s wind (`oe-sim fire-line --spacing 375`) does not in heavy rain, and a fire in a
downpour on wet ground grows at about 40 % of its dry speed. To
calibrate: run `oe-sim fire-line --rain <0..1>` with the cases of "Balancing" and compare time to
peak and whether the neighbour ignites; tell the maintainer what looks wrong.

