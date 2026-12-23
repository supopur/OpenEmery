# Specs, Lang & Strings XML data files (and `.key` files)

XML configuration and localization tables under `Data/Specs/` and `Data/Lang/` (base game), and `Specs/`, `Lang/`, `Strings/` (mods), plus the 4-byte `xml.key` / `e4mod.key` companion files.

All 118 XML files across the three surveyed corpora parse completely to EOF once decoded and normalized for TinyXML comment and ampersand quirks (**confirmed**). None of the 118 surveyed XML files are wrapped in the [compressed container](container.md), though the engine VFS unwraps containers transparently for any file (**likely**), so readers must check for `D3 C0 37 13` first.

## File counts per corpus

| Corpus | `Specs/*.xml` | `Lang/**/*.xml` | `Strings/**/*.xml` | Total XML | Parsed strictly | Parsed w/ TinyXML quirks | Failed | `.key` file |
|---|---:|---:|---:|---:|---:|---:|---:|---|
| Base (`911 - First Responders/Data`) | 29 | 29 (28 `us/`, 1 `de/`) | 0 | **58** | 58 | 0 | 0 | `Specs/xml.key` (4 B) |
| `BFERF v1.0.2` | 15 | 3 (`de/`) | 10 | **28** | 22 | 6 | 0 | `e4mod.key` (4 B) |
| `Kralovske Hradiste mod` | 16 | 3 (`de/`) | 13 (9 root, 4 `eng/`) | **32** | 24 | 8 | 0 | *(absent)* |
| **Total** | **60** | **35** | **23** | **118** | **104** | **14** | **0** | **2** |

## Wire encoding and XML layout

### Text XML framing

| Offset | Size | Type / Value | Meaning | Confidence |
|---|---|---|---|---|
| 0 | 0 or 20 | [container](container.md) | Optional `D3 C0 37 13` compressed wrapper (0 / 118 in surveyed files) | **confirmed** |
| 0 | 2 or 0 | BOM (`FF FE` or absent) | `FF FE` = UTF-16LE with BOM (116 / 118); absent in `Strings/Bieberfelde.xml` (2 / 118) | **confirmed** |
| 2 (or 0) | variable | text (`utf-16-le`, `utf-8`, `cp1252`) | Optional `<?xml version="1.0" ?>` declaration (only `Specs/missioninfos.xml` and `Specs/transaid.xml`, in base and both mods) followed by a single root element | **confirmed** |
| — | — | line endings | CRLF in 113 / 118 files; LF-only in 5 mod files (`Specs/materials.xml` and `Specs/missioninfos.xml` in both mods, `Strings/command.xml` in KH) | **confirmed** |

Encoding breakdown across all 118 files (**confirmed**):
- **UTF-16LE with BOM (`FF FE`)**: 116 / 118 (all 58 base files, 27 / 28 BFERF files, 31 / 32 KH files).
- **Windows-1252 (ANSI, no BOM)**: 1 / 118 (`BFERF/Strings/Bieberfelde.xml`, contains raw `0xE4`/`0xF6`/`0xFC` German umlauts).
- **UTF-8 (no BOM)**: 1 / 118 (`Kralovske Hradiste mod/Strings/Bieberfelde.xml`, contains `EF BF BD` replacement characters from an earlier CP1252→UTF-8 conversion).

### Variants and parser quirks

Strict XML 1.0 parsers reject **14 / 118** mod files (0 / 58 base, 6 / 28 BFERF, 8 / 32 KH) due to two TinyXML behaviors accepted by the original engine (**confirmed** from game `logfile.txt` loading those files):

1. **Double-hyphen (`--`) inside comments (`10 / 118` files):** Modders commented out `<EFPBomber>` blocks that already contained inline `<!-- ... -->` comments (e.g. `<!--<EFPBomber> <!-- Gangster zündet eine Bombe -->` ... `</EFPBomber>-->`), leaving unclosed `<!--<Tag>` prefixes that pair with the next `-->` in the stream. Affected files in both mods: `Specs/fp_params_endless.xml`, `Specs/fp_params_endless_2_mp.xml`, `Specs/fp_params_endless_3_mp.xml`, `Specs/fp_params_endless_mp.xml`, `Specs/freeplayparameters.xml`. A reader must match `<!--` non-greedily to the next `-->` without rejecting `--` inside the comment body (**confirmed**). Counting a `<!--` inside a comment as a nested one is **wrong** for these files: the block is a row of separate comments (`<!--<EFPBomber> <!-- note -->`, `<!--<Enabled .../>` … `</EFPBomber>-->`), the depth never returns to 0 and the rest of the file is lost. `read_freeplay_params` once did that (BFERF and KH `fp_params_endless*.xml` failed to load, so a free play had no engine calls and no start budget); it now reads comments to their first `-->`.
2. **Unescaped bare `&` in element text (`4 / 118` files):** `BFERF/Strings/portraits.xml`, `KH/Strings/portraits.xml`, `KH/Strings/eng/portraits.xml`, and `KH/Strings/eng/infotexts.xml` contain literal `&` (e.g., `Abschleppdienst Schulte & Sohn`). A reader must tolerate `&` that does not start a valid entity reference (`&amp;`, `&lt;`, `&gt;`, `&quot;`, `&apos;`, `&#...;`) (**confirmed**).
3. **Other documented quirks in base files:**
   - `Specs/freeplayparameters.xml` spells `<CheatPenalityScaling>` with an extra `i` (`Penality`, carried into all `fp_params_*` files) and contains two `<EFPZombie>` elements under `<events>` (the second has `<Duration value="180.0" />` and `ID_SUPERV_EVENT_D13`, matching `EFPSylvester`).
   - `Specs/metastrings.xml` (base) lists `lang:supervobj.xml` twice and lists `lang:credits.xml` (not present on disk in `911 - First Responders/Data/Lang/us/`). `BFERF/Specs/metastrings.xml` includes `<file name="mod:Specs/materials.xml" />`, which is harmlessly parsed for `<string>` entries (confirmed in `logfile.txt`: `Loaded mod:Specs/materials.xml`).
   - `Specs/campaign_params.xml` uses capitalized `<Weather>`, `<Fog>`, `<Rain>`, `<Storm>`, `<Flash>`, `<Sound>`, `<Sound2>` on one mission and lowercase `<weather>`, `<fog>`, ... on another.
   - `Specs/animationinfo.xml` lists `<animation name="BindPose" mode="1" speed="1.0" />` twice at the start of `<adultset>`.
   - String values inside `<string>` use literal two-character `\n` sequences for line breaks (e.g. `Lang/us/poi.xml`, `Lang/us/mission.xml`) and `printf`-style `%d` placeholders (e.g. `Lang/us/quest.xml`).

## Path and ID references

| Reference form | Example | Where seen | Resolution rule | Confidence |
|---|---|---|---|---|
| `mod:` prefix | `mod:Maps/m01.e4m`, `mod:Prototypes/Vehicles/Ambulance/nef.e4p`, `mod:Strings/infotexts.xml` | `campaign.xml`, `vehicles.xml`, `portraits.xml`, `campaign_params.xml`, `metastrings.xml` | Active mod folder first, falling back to base `Data/` | **likely** |
| `base:` prefix | `base:UI/Game/Awards/personrescue.dds`, `base:Video/mission01.mpg` | `awards.xml`, `campaign.xml`, `vehicles.xml` | Always resolves under base `Data/` (or base assets) | **likely** |
| `lang:` prefix | `lang:infotexts.xml`, `lang:poi.xml` | `metastrings.xml` | Resolves to `Data/Lang/<locale>/` (seen in `logfile.txt` as `EM4 Version 1.3f language us` → `Loaded lang:poi.xml`) | **confirmed** |
| Bare relative path | `Objects/Equipment/stretcher.e4p` | `Specs/protoprecache.xml` (`filepath`) | Relative to `mod:Prototypes/` | **likely** |
| Bare filename | `COMMAND_32.wav`, `contamination01.wav` | `Specs/audiocommands.xml`, `Specs/audioscreams.xml` (`file`) | Relative to audio command/scream voice directories (`Audio/FX/...`) | **likely** |
| String IDs | `ID_NAME_NEF`, `ID_SUPERV_EVENT17`, `Aim` | `vehicles.xml`, `awards.xml`, `campaign_params.xml`, `fp_params_*.xml` | Looked up in the string table loaded from `Specs/metastrings.xml` | **confirmed** |

All paths use forward slashes `/` in the surveyed XML files (**confirmed**).

---

## Base XML catalog (`Data/Specs/` and `Data/Lang/`)

Note on observed integer types below: `int(0|1)` indicates an integer attribute whose observed values in the file are only `0` and `1` (often boolean flags, though some such as `crew/@space` or `MinVictims` are integer counts that happen to be `1` in a given file).

### 1. Vehicles & Units (`Data/Specs/`)

| File | Purpose | Root | Distinct Child Kinds | Elements & Attributes (type = example) |
|---|---|---|---|---|
| `Specs/vehicles.xml` | Vehicle fleet catalog: groups, prototypes, crew, equipment, prices, unlocks, UI images. | `<vehiclespecs>` | `group` | `<vehiclespecs>`(x1); `<group>`(x4) [`name`:string=`Ambulance`]; `<vehicle>`(x29) [`name`:string=`ID_NAME_NEF`, `prototype`:string=`mod:Prototypes/Vehicles/Ambulance/nef.e4p`, `space`:int=`1`, `loadspace`:int=`0`, `requires`:string=`1 2 3 4 ...`, `speed`:int=`120`, `price`:int=`150`, `nodisplay`:int(0|1)=`1`, `sendbuttons`:int=`2`]; `<interface>`(x88) [`id`:string=`ID_PARAMEDICS_NEF`, `image`:string=`base:UI/Game/vehicleimg/...`, `bigimage`:string=`base:UI/Game/vehicleimg/...`, `trivia`:string=`ID_TRIVIA_NEF`, `purpose`:string=`ID_PURPOSE_NEF`, `tooltip`:string=`ID_TOOLTIP_NEF`]; `<crew>`(x45) [`name`:string=`ID_NAME_DOCTOR`, `prototype`:string=`mod:Prototypes/Persons/Ambulance/doctorm.e4p`, `alternative`:string=`mod:Prototypes/Persons/Ambulance/doctorf.e4p`, `space`:int(0|1)=`1`, `requires`:string=`1 2 3 4 ...`, `price`:int=`75`, `freeplayprice`:int=`75`, `defaultCount`:int(0|1)=`1`]; `<equipment>`(x14) [`name`:string=`ID_NAME_FIREEXTINGUISHER`] |
| `Specs/freeplaybase.xml` | Standard freeplay starting vehicle fleet counts per prototype (**confirmed**: the vehicles owned at the start; free spaces = `MaxParkingSpace` − their sum; read by `codec::legacy::read_freeplay_base`, docs/sim.md "Purchase"). | `<freeplaybase>` | `vehicle` | `<freeplaybase>`(x1); `<vehicle>`(x25) [`prototype`:string=`mod:Prototypes/Vehicles/Ambulance/nef.e4p`, `count`:int=`3`] |
| `Specs/freeplaybase_d.xml` | Deluxe freeplay starting vehicle fleet counts (sets `rhf.e4p` and `dekonp.e4p` count to `1` vs `0`). | `<freeplaybase>` | `vehicle` | `<freeplaybase>`(x1); `<vehicle>`(x25) [`prototype`:string=`mod:Prototypes/Vehicles/Ambulance/nef.e4p`, `count`:int=`3`] |
| `Specs/freeplaybase_mp.xml` | Multiplayer freeplay starting vehicle fleet counts. | `<freeplaybase>` | `vehicle` | `<freeplaybase>`(x1); `<vehicle>`(x23) [`prototype`:string=`mod:Prototypes/Vehicles/Ambulance/nef.e4p`, `count`:int=`3`] |
| `Specs/portraits.xml` | Maps vehicle and person prototypes to portrait text/unit IDs and optional `big` variant. | `<portraits>` | `portrait` | `<portraits>`(x1); `<portrait>`(x92) [`prototype`:string=`mod:Prototypes/Vehicles/Ambulance/nef.e4p`, `text`:string=`NEF`, `unit`:string=`NEF`, `big`:string=`fem`] |
| `Specs/protoprecache.xml` | Prototype paths (relative to `Prototypes/`) precached at startup. | `<protoprecache>` | `prototype` | `<protoprecache>`(x1); `<prototype>`(x9) [`filepath`:string=`Objects/Equipment/stretcher.e4p`] |
| `Specs/transaid.xml` | Per-mission vehicle and personnel quotas (`count="-1"` disables) for missions 17–21. | `<transaid>` | `mission` | `<transaid>`(x1); `<mission>`(x5) [`id`:int=`17`]; `<vehicle>`(x38) [`id`:string=`ITW`, `count`:int=`2`]; `<person>`(x31) [`id`:string=`DOCTOR`, `count`:int=`1`] |

### 2. Freeplay & Challenge Parameters (`Data/Specs/`)

All 11 files share root `<freeplayparameters>`. The `_2_mp` and `_3_mp` files are minimal 6-parameter + `<Rating>` overrides for 2- and 3-player MP; `_d` files are Emergency 4 Deluxe / 911:FR extensions adding 13 Deluxe events and `<timezones>`; `freeplayparameters.xml` adds `Score*` and `<IndividualScore>`.

| File | Purpose | Root | Distinct Child Kinds |
|---|---|---|---|
| `Specs/freeplayparameters.xml` | Master freeplay parameters: scoring, medals/stars, penalties, 44 events (`EFPZombie` x2), cleanup, timezones, climate. | `<freeplayparameters>` | `Seed`, `BuyFactor`, `SellFactor`, `InjuredSavedReward`, `GlobalEventFrequencyFactor`, `TimeSpeedFactor`, `StartBudget`, `MaxBudget`, `Earnings`, `SquadPriceGrowth`, `InitialEventFrequencyBoost`, `InitialEventWaitDuration`, `starttime`, `TimeActivePlayerSwitchMP`, 52× `Score*`, `IndividualScore`, `Rating`, `InitialScorePerMinute`, `InnocentPersonWoundedPermanentPenalty`, `InnocentPersonKilledPermanentPenalty`, `InnocentVehicleShotPermanentPenalty`, `RegeneratePermanentPenaltyPerMinute`, `MaxScoreStepPerMinute`, `CheatPenaltyMinTrafficJamRatio`, `CheatPenalityScaling`, `ContaminationRange`, `TrainCycle`, `events`, `cleanup`, `timezones`, `climate` |
| `Specs/fp_params_endless.xml` | Endless freeplay parameters: economy, rating, 31 events, cleanup, climate. | `<freeplayparameters>` | `MinDurationBetweenEvents`, `MaxIdleDuration`, `Seed`, `BuyFactor`, `SellFactor`, `GlobalEventFrequencyFactor`, `TimeSpeedFactor`, `StartBudget`, `MaxBudget`, `Earnings`, `SquadPriceGrowth`, `MaxParkingSpace`, `InitialEventFrequencyBoost`, `InitialEventWaitDuration`, `starttime`, `Rating`, 7 penalty/misc scalars, `TrainCycle`, `events`, `cleanup`, `climate` |
| `Specs/fp_params_endless_d.xml` | Deluxe endless freeplay parameters: 44 events and `<timezones>`. | `<freeplayparameters>` | Same as `fp_params_endless.xml` + `timezones` (and 13 Deluxe events inside `events`) |
| `Specs/fp_params_endless_mp.xml` | Multiplayer endless freeplay parameters: budget, rating, 13 MP events, cleanup, climate. | `<freeplayparameters>` | Same top-level keys as `fp_params_endless.xml`; `events` has 13 MP events (`EFPBombExplosion`, `EFPForestFire`, `EFPRiotMob`, `EFPPunchFest`, etc.) |
| `Specs/fp_params_endless_2_mp.xml` | 2-player MP endless overrides: budget, parking limit, and rating thresholds. | `<freeplayparameters>` | `StartBudget`, `MaxBudget`, `Earnings`, `SquadPriceGrowth`, `MaxParkingSpace`, `Rating` |
| `Specs/fp_params_endless_3_mp.xml` | 3-player MP endless overrides: budget, parking limit, and rating thresholds. | `<freeplayparameters>` | `StartBudget`, `MaxBudget`, `Earnings`, `SquadPriceGrowth`, `MaxParkingSpace`, `Rating` |
| `Specs/fp_params_challenge.xml` | Challenge mode parameters: economy, rating/abort thresholds, 31 events, cleanup, climate. | `<freeplayparameters>` | Same structure as `fp_params_endless.xml` (`TimeFactor` = `0.002`) |
| `Specs/fp_params_challenge_d.xml` | Deluxe challenge mode parameters: 44 events and `<timezones>`. | `<freeplayparameters>` | Same structure as `fp_params_endless_d.xml` (`TimeFactor` = `0.002`) |
| `Specs/fp_params_challenge_mp.xml` | Multiplayer challenge mode parameters: budget, rating, 13 MP events, cleanup, climate. | `<freeplayparameters>` | Same structure as `fp_params_endless_mp.xml` (`TimeFactor` = `0.002`) |
| `Specs/fp_params_challenge_2_mp.xml` | 2-player MP challenge overrides: budget, parking limit, and rating thresholds. | `<freeplayparameters>` | `StartBudget`, `MaxBudget`, `Earnings`, `SquadPriceGrowth`, `MaxParkingSpace`, `Rating` |
| `Specs/fp_params_challenge_3_mp.xml` | 3-player MP challenge overrides: budget, parking limit, and rating thresholds. | `<freeplayparameters>` | `StartBudget`, `MaxBudget`, `Earnings`, `SquadPriceGrowth`, `MaxParkingSpace`, `Rating` |

#### Shared schema of `<freeplayparameters>` elements

- **Top-level scalar tags (`<Tag value="..."/>`):**
  - `int`: `StartBudget` (`75000`), `MaxBudget` (`160000`), `Earnings` (`30000`), `MaxParkingSpace` (`35`), `InjuredSavedReward` (`100`), `Score*` (`250`–`15000`).
  - `int(0|1)`: `Seed` (`0`).
  - `float`: `MinDurationBetweenEvents` (`30.0`), `MaxIdleDuration` (`5.0`), `BuyFactor` (`10.0`), `SellFactor` (`0.5`), `GlobalEventFrequencyFactor` (`1.0`), `TimeSpeedFactor` (`1.0`), `SquadPriceGrowth` (`30.0`), `InitialEventFrequencyBoost` (`100000.0`), `InitialEventWaitDuration` (`5.0`), `TimeActivePlayerSwitchMP` (`60.0`), `InitialScorePerMinute` (`500.0`), `InnocentPersonWoundedPermanentPenalty` (`75.0`), `InnocentPersonKilledPermanentPenalty` (`90.0`), `InnocentVehicleShotPermanentPenalty` (`75.0`), `RegeneratePermanentPenaltyPerMinute` (`0.001`), `MaxScoreStepPerMinute` (`1.0`), `CheatPenaltyMinTrafficJamRatio` (`0.5`), `ContaminationRange` (`10.0`), `TrainCycle` (`240.0`).
  - `string` / `empty`: `starttime` (`"7:30"`), `CheatPenalityScaling` (`""`).
- **`<IndividualScore>`** (`freeplayparameters.xml`): `<score id:int="0" points:int="4"/>`, `<star id:int="0" points:int="100000"/>`, `<medal stars:int="4"/>`.
- **`<Rating>`**: `<UpperLimitEasy value:float="35.0"/>`, `<UpperLimitMedium value:float="50.0"/>`, `<UpperLimitHard value:float="75.0"/>`, `<ChallengeAbortRatingDifference value:float="100.0"/>`, `<ScoreUpperLimitBonus value:float="0.0"/>`, `<TimeFactor value:float="0.002"/>`, `<Factor name:string="Burning Houses" value:float="15.0"/>`.
- **`<events>`**: contains `<EFP*>` blocks (up to 44 in Deluxe SP, 13 in MP):
  - Common children in every `<EFP*>`: `<Enabled value:int(0|1)="1"/>`, `<AverageFrequency value:float="0.6"/>`, `<Worth value:float="4.0"/>`, `<SupervisorStart value:string="ID_SUPERV_EVENT17"/>`, `<SupervisorFinish value:string=""/>`.
  - Event-specific parameter tags (`<Tag value="..."/>`): `int`: `SearchDamageRounds` (`100`), `MaxDemonstrants` (`10`), `MaxMolCockBurnChance` (`75`), `AverageTimeTillExplode` (`90`), `ShootPower` (`250`), `AverageNumberOfBurningHouses` (`2`), `AverageNumberOfInjuredPersons` (`5`), `MinVictims` (`4`), `MaxVictims` (`8`), `MinDamagedVehicles` (`1`), `MaxDamagedVehicles` (`3`), `MinMobSize` (`3`), `MaxMobSize` (`6`), `MolotovPause` (`30`), `MinPunchFestSize` (`4`), `MaxPunchFestSize` (`10`), `NumCarsStart` (`20`), `NumCarsFinish` (`10`); `int(0|1)`: `IgnoreDate` (`0`); `float`: `DamageRadius` (`25.0`), `MaxDropDistance` (`10.0`), `IsArmed` (`0.5`), `VictimWaitTime` (`3.0`), `VictimMoveDistance` (`4.0`), `VictimWaveTime` (`30.0`), `MaxRadius` (`75.0`), `SafetyRadius` (`12.0`), `LifeDrain` (`2.0`), `Resistance` (`10000.0`), `MaxDistance` (`50.0`), `MinBombTime` (`90.0`), `MaxBombTime` (`120.0`), `Armed` (`75.0`), `TimeFlightCar` (`180.0`), `TimeToNextArson` (`45.0`), `MinDurationBetweenEventsOffset` (`30.0`), `MaxAttractRadius` (`25.0`), `MaxMolCockTime` (`30.0`), `CalmDownTime` (`60.0`), `TimeInBank` (`15.0`), `ChanceChangeMind` (`50.0`), `WaitingTime` (`180.0`), `WaitingTimeIncrease` (`30.0`), `InjureInhousePersons` (`50.0`), `BurnHouse` (`50.0`), `ReactionRange` (`25.0`), `ShootRange` (`20.0`), `Spread` (`5.0`), `ShotDuration` (`1.0`), `SightAngle` (`120.0`), `ResistanceShot` (`0.0`), `MaxDistanceToVictim` (`25.0`), `CameraShakeDuration` (`10.0`), `CameraShakeStrength` (`30.0`), `ContamRange` (`5.0`), `MaxPathDistance` (`2000.0`), `CountdownTime` (`300.0`), `SaboteurTime` (`15.0`), `WaitTime` (`30.0`), `AreaRadius` (`100.0`), `ActionRange` (`30.0`), `CivilsFleeRange` (`12.0`), `InjureFactor` (`0.1`), `AttractorRadius` (`1000.0`), `ContaminationRadius` (`1000.0`), `Duration` (`90.0`), `BurnRange` (`500.0`), `InfectRadius` (`1000.0`), `ChanceMolotovFire` (`25.0`).
  - Distinct `<EFP*>` elements: `EFPAmokDrive`, `EFPArsonist`, `EFPBankRobbery`, `EFPBecomingMurderer`, `EFPBirdFlu`, `EFPBombExplosion`, `EFPBomber`, `EFPCarAccidentNoWater`, `EFPDemonstration`, `EFPEarthquake`, `EFPElectricShock`, `EFPEventCarAccident`, `EFPEventCarTheft`, `EFPEventCigarette`, `EFPEventCirculatoryCollapse`, `EFPEventCivilcarDefect`, `EFPEventFall`, `EFPEventFlashStrike`, `EFPEventFoodPoisoning`, `EFPEventHeartAttack`, `EFPEventRailwayCrossingFailure`, `EFPEventShock`, `EFPEventShopLifting`, `EFPEventShortCircuit`, `EFPEventStroke`, `EFPEventSuicideDrowning`, `EFPEventSuicideTrack`, `EFPEventSuicideWindow`, `EFPEventTrafficLightFailure`, `EFPForestFire`, `EFPGasExplosion`, `EFPHail`, `EFPHomicide`, `EFPHostageTaking`, `EFPHydrantDamaged`, `EFPMissingPerson`, `EFPPickpocketing`, `EFPPunchFest`, `EFPRabidDog`, `EFPRadioactiveCloud`, `EFPRandomFire`, `EFPRiotMob`, `EFPRowdy`, `EFPRunningAmok`, `EFPSaboteur`, `EFPSniper`, `EFPSylvester`, `EFPTrafficJam`, `EFPZombie`.
- **`<cleanup>`**: `<wait min:float="300.0" max:float="600.0"/>`, `<choppedtree safetyradius_nopeople:float="8.0" safetyradius_nofire:float="50.0"/>`, `<killedperson safetyradius:float="20.0"/>`, `<deleteobject safetyradius:float="20.0"/>`, `<deletewreck safetyradius:float="20.0"/>`, `<unburnobject safetyradius:float="100.0"/>`, `<restoreposition safetyradius_source:float="10.0" safetyradius_destination:float="10.0"/>`, `<sliceablecar waitmultiplier:int="5"/>`.
- **`<timezones>`** (`_d.xml`, `freeplayparameters.xml`): `<timezone starttime:string="06:00">` containing 13 multiplier tags `<Tag factor:float="0.5"/>`: `pickpocketing`, `runningamok`, `murderer`, `shoplifting`, `vehicletraffic`, `persontraffic`, `bomber`, `rowdy`, `hostagetaking`, `arsonist`, `rabiddog`, `demonstration`, `bankrobbery`.
- **`<climate initial:string="fair">`**: `<weather name:string="fair" changeduration:float="15.0" minduration:int="60" maxduration:int="180">` containing `<fog intensity:float="0.0" color:string="ffffff"/>`, `<rain intensity:float="0.0"/>`, `<storm intensity:float="0.0" speed:float="0.0"/>`, `<flash frequencyfactor:float="0.0"/>`, `<sound name:string=""/>`, `<sound2 name:string=""/>`, `<transition state:string="cloudy" weight:float="1.5"/>`.

### 3. Campaign & Missions (`Data/Specs/`)

| File | Purpose | Root | Distinct Child Kinds | Elements & Attributes (type = example) |
|---|---|---|---|---|
| `Specs/campaign.xml` | Campaign mission table: order, budget, map `.e4m`, script, intro `.mpg`, and flags. | `<campaign>` | `mission` | `<campaign>`(x1); `<mission>`(x24) [`name`:string=`MISSION01`, `index`:int=`1`, `order`:int=`0`, `budget`:int=`7500`, `map`:string=`mod:Maps/m01.e4m`, `script`:string=`mod:Scripts/Game/Mission/1.script`, `video`:string=`base:Video/mission01.mpg`, `hasCampaign`:int(0|1)=`1`, `transevac`:int(0|1)=`1`, `transevacBudget`:int=`25000`, `final`:int(0|1)=`1`, `tutorial`:int(0|1)=`1`, `specialMission`:int(0|1)=`1`] |
| `Specs/campaign_params.xml` | Per-mission campaign parameters: start time, quests/tasks, event areas, ambient events, weather. | `<freeplayparameters>` | `GlobalEventFrequencyFactor`, `MinDurationBetweenEvents`, `MaxIdleDuration`, `TimeSpeedFactor`, `TrainCycle`, `Missions` | Top-level scalars (`value`:float); `<Missions>`(x1); `<Mission>`(x19) [`index`:int=`2`]; `<InitialEventWaitDuration>` [`value`:float=`42.0`]; `<MaxConcurrentlyEvents>` [`value`:int=`1`]; `<FinalMaxConcurrentlyEvents>` [`value`:int=`2`]; `<StartBudget>` [`value`:int=`12500`]; `<InjuredSavedReward>` [`value`:int=`500`]; `<StartTime>` [`hour`:int=`16`, `minute`:int=`00`]; `<IntroText>` [`id`:string=`ID_CAMP_INTRO_M02`]; `<SolvedText>` [`id`:string=`ID_CAMP_SOLVED_01`]; `<Quest>` [`<Task>` [`<Type value:int="1"/>`, `<Text id:string="ID_QUEST_M02_TASK01"/>`, `<Vehicle id:string="NEF" price:int="15000"/>`, `<Upgrade id:string="AMBULANCE" level:int="1" price:int="25000"/>`, `<Event id:string="EFPBecomingMurderer" number:int="3"/>`, `<CheckSpecialMessage value:int(0|1)="1"/>`, `<CheckBudget value:int="20000"/>`, `<SpecialMessage id:string="ID_SUPERV_CAMP_INTRO_B"/>`]]; `<EventAreas>` [`<Area name:string="camp00"/>`]; `<events>` [26 `<EFP*>` types incl. `EFPRandomFireNoHouses`, `EFPEventCigaretteNoHouses`, adding `<ResolveValue value:int="12000"/>`]; `<Weather>` / `<weather>` [`<fog>`/`<Fog>` (`intensity`:float, `color`:hex-string=`606060`), `<rain>`/`<Rain>`, `<storm>`/`<Storm>`, `<flash>`/`<Flash>`, `<sound>`/`<Sound>` (`name`:string, `volume`:float), `<sound2>`/`<Sound2>`] |
| `Specs/missioninfos.xml` | Campaign overview map hit-regions and marker coordinates per mission index. | `<infos>` | `missions` | `<infos>`(x1); `<missions>`(x1); `<mission>`(x20) [`index`:int=`1`, `posx`:int=`196`, `posy`:int=`1`, `sizex`:int=`98`, `sizey`:int=`126`, `pointx`:int=`257`, `pointy`:int=`77`] |
| `Specs/awards.xml` | Unlockable campaign awards, UI labels/icons, and minimum mission efficiency conditions. | `<awards>` | `award` | `<awards>`(x1); `<award>`(x6) [`id`:string=`ambulance`, `text`:string=`ID_STATIC_AWARD_AMBULANCE`, `image`:string=`base:UI/Game/Awards/personrescue.dds`]; `<condition>`(x12) [`missionindex`:int=`9`, `minefficiency`:int=`90`] |

### 4. World, Materials & Animation (`Data/Specs/`)

| File | Purpose | Root | Distinct Child Kinds | Elements & Attributes (type = example) |
|---|---|---|---|---|
| `Specs/materials.xml` | Fire and combustion physics parameters per material. | `<Materials>` | `material` | `<Materials>`(x1); `<material>`(x151) [`name`:string=`AirplaneM11`, `combustion`:float=`200000.00`, `maxtemp`:float=`3500.00`, `burntime`:float=`240.00`, `chargetime`:float=`60.00`, `cooling`:float=`200.00`, `heatres`:float=`100.00`, `force`:float=`0.00`, `forceradius`:float=`0.00`, `explode`:int(0|1)=`0`] |
| `Specs/terrain.xml` | Terrain passability and speed multipliers per movement class. | `<terrains>` | `terrain` | `<terrains>`(x1); `<terrain>`(x28) [`name`:string=`Barricade`]; children (all `value`:float=`0.0` or `1.0`): `car`, `truck`, `offroad`, `track`, `boat`, `ship`, `diver`, `airplane`, `civilian`, `squad`, `squadcar`, `helilanding`, `animal`, `virtualfloor`, `traffic`, `anything` |
| `Specs/animationinfo.xml` | Adult character skeletal animation playback mode (loop/once) and speed. | `<animationinfo>` | `adultset` | `<animationinfo>`(x1); `<adultset>`(x1); `<animation>`(x187) [`name`:string=`BindPose`, `mode`:int(0|1)=`1`, `speed`:float=`1.0`] |

### 5. Input & Localization Manifest (`Data/Specs/`)

| File | Purpose | Root | Distinct Child Kinds | Elements & Attributes (type = example) |
|---|---|---|---|---|
| `Specs/keys.xml` | Default mouse and keyboard input bindings. | `<keys>` | `binding` | `<keys>`(x1); `<binding>`(x46) [`key`:string=`Mouse0.Button0`, `action`:string=`LeftClick`] |
| `Specs/metastrings.xml` | Ordered manifest of string-table XML files loaded into the localization store. | `<meta>` | `file` | `<meta>`(x1); `<file>`(x30) [`name`:string=`lang:infotexts.xml`] |

### 6. Audio (`Data/Specs/`)

| File | Purpose | Root | Distinct Child Kinds | Elements & Attributes (type = example) |
|---|---|---|---|---|
| `Specs/audiocommands.xml` | Maps unit command names (with German comments) to `.wav` confirmation samples. | `<xml>` | `command` | `<xml>`(x1); `<command>`(x88) [`name`:string=`Aim`, `comment`:string=`Aktion Zielen mit dem Schützen`]; `<sample>`(x259) [`file`:string=`COMMAND_32.wav`] |
| `Specs/audioscreams.xml` | Maps pedestrian/victim scream reasons to `.wav` audio samples. | `<xml>` | `reason` | `<xml>`(x1); `<reason>`(x10) [`name`:string=`contamination`]; `<sample>`(x19) [`file`:string=`contamination01.wav`] |

### 7. Localization & UI Text (`Data/Lang/`)

All **29** base `Data/Lang/` files share the identical schema: root `<strings>` (no attributes), distinct child kind `string` (`<string name:string="...">text:string</string>`).

| File | Purpose | Root | Child Kinds | Entries | Example (`name` = text) |
|---|---|---|---|---:|---|
| `Lang/de/command.xml` | German UI labels for unit commands (shipped alongside US locale in 911:FR). | `<strings>` | `string` | 113 | `Aim` = `Zielen` |
| `Lang/us/command.xml` | English UI labels for unit commands. | `<strings>` | `string` | 106 | `Aim` = `Aim` |
| `Lang/us/events.xml` | Freeplay event ticker/alert descriptions. | `<strings>` | `string` | 102 | `ID_FREEPLAY_EVENT_SHORTCIRCUIT_PERSON` = `Person has been injured by receiving ...` |
| `Lang/us/fail.xml` | Mission failure reason messages. | `<strings>` | `string` | 22 | `TOO_MANY_FIRES` = `Fires are out of control!` |
| `Lang/us/gui.xml` | In-game HUD tooltips, panel labels, and status strings. | `<strings>` | `string` | 231 | `ID_TOOLTIP_NAVIGATION` = `Navigation` |
| `Lang/us/hints.xml` | In-mission gameplay hints and situation warnings. | `<strings>` | `string` | 168 | `HINT_10_FACTORY_OWNER` = `What's with the factory owner? Do we ...` |
| `Lang/us/infotexts.xml` | Unit/vehicle/equipment display names, purposes, trivia, and tooltips. | `<strings>` | `string` | 183 | `ID_NAME_FGRI` = `OV Operations vehicle` |
| `Lang/us/ingamehelp.xml` | Contextual in-game help popups per mission. | `<strings>` | `string` | 128 | `M03_HELP_SW` = `Request a number of police special ca...` |
| `Lang/us/mainmenu.xml` | Main menu, campaign, freeplay, multiplayer, and settings UI strings. | `<strings>` | `string` | 184 | `ID_STATIC_MAINMENU` = `Main Menu` |
| `Lang/us/mission.xml` | Campaign mission briefing texts. | `<strings>` | `string` | 22 | `ID_01` = `Church tower has collapsed! A crane h...` |
| `Lang/us/missiontips.xml` | Per-mission tactical tips. | `<strings>` | `string` | 23 | `M01_TIPS` = `Casualties can be treated with the he...` |
| `Lang/us/missiontitles.xml` | Campaign mission titles. | `<strings>` | `string` | 20 | `MISSION01` = `Construction crane falls on church!` |
| `Lang/us/objectives.xml` | Mission objective checklist texts. | `<strings>` | `string` | 76 | `M20_CATCH_MARAUDERS` = `Arrest and remove all armed looters!` |
| `Lang/us/poi.xml` | Point-of-interest / equipment tutorial help texts. | `<strings>` | `string` | 169 | `POI_FGRR_01` = `Lift object\n \nSelect a salvage vehi...` |
| `Lang/us/portraits.xml` | Unit portrait display names. | `<strings>` | `string` | 59 | `ID_PORTRAIT_ASF` = `Tow truck` |
| `Lang/us/quest.xml` | Between-mission campaign quest task prompts (with `%d` credit placeholders). | `<strings>` | `string` | 39 | `ID_QUEST_M02_TASK01` = `Buy vehicle for emergency doctor (EDV...` |
| `Lang/us/score.xml` | Post-mission score screen and award headings. | `<strings>` | `string` | 12 | `ID_STATIC_AWARD_AMBULANCE` = `Special Award for Rescue Forces!` |
| `Lang/us/strings.xml` | Miscellaneous system, loading, multiplayer, and copy-protection strings. | `<strings>` | `string` | 23 | `ID_COPY_NOCD` = `Copy protection check failed. Please ...` |
| `Lang/us/supervaward.xml` | Supervisor voiceover subtitles for unlocked awards. | `<strings>` | `string` | 6 | `ID_SUPERV_AWARD01` = `Congratulations, you have just receiv...` |
| `Lang/us/supervevents.xml` | Supervisor voiceover subtitles for freeplay event starts. | `<strings>` | `string` | 46 | `ID_SUPERV_EVENT01` = `Attention - traffic accident! Attend ...` |
| `Lang/us/superveventsobj.xml` | Supervisor voiceover subtitles for completed freeplay sub-objectives. | `<strings>` | `string` | 18 | `ID_SUPERV_EVOBJ_01` = `You have extinguished the fires. Well...` |
| `Lang/us/supervfail.xml` | Supervisor voiceover subtitles for mission failures. | `<strings>` | `string` | 54 | `SUPERV_M01_FAIL01` = `It's important to coordinate the care...` |
| `Lang/us/supervobj.xml` | Supervisor voiceover subtitles for mid-mission objective updates. | `<strings>` | `string` | 59 | `SUPERV_M01_OBJ03` = `Caution - more casualties in the oper...` |
| `Lang/us/supervquest.xml` | Supervisor voiceover subtitles for campaign quest assignments. | `<strings>` | `string` | 25 | `ID_CAMP_SOLVED_02` = `We have an emergency, and you have be...` |
| `Lang/us/supervresult.xml` | Supervisor voiceover subtitles for mission completion ratings. | `<strings>` | `string` | 62 | `SUPERV_RES01A` = `Excellent! I can't criticise your per...` |
| `Lang/us/supervtut.xml` | Supervisor voiceover subtitles for the tutorial. | `<strings>` | `string` | 9 | `SUPERV_TUT01` = `Hang on, I'm switching to channel fif...` |
| `Lang/us/talk.xml` | Civilian and unit dialogue subtitles in missions. | `<strings>` | `string` | 166 | `M01_CIVIL01` = `Let's hope the church tower's rafters...` |
| `Lang/us/tutorial.xml` | Tutorial step-by-step instruction prompts. | `<strings>` | `string` | 48 | `TUT01` = `Click on the flashing icon to open th...` |
| `Lang/us/voices.xml` | Spoken unit/crowd callout subtitles (evacuate, resist). | `<strings>` | `string` | 3 | `ID_EVACUATE` = `This is the police! Please evacuate t...` |

---

## Mod comparison (`BFERF v1.0.2` and `Kralovske Hradiste mod`)

### Overrides and additions

Both mods use `Specs/metastrings.xml` to redirect localization lookups from `lang:*` to `mod:Strings/*` and `mod:Lang/de/*`, and also use `Strings/*.xml` (`Bieberfelde.xml`, `Command_childs.xml`) as script-readable key/value tables (**confirmed**). Every file in both mods' `Lang/` and `Strings/` uses the same `<strings><string name="...">text</string></strings>` schema (**confirmed**).

| Mod | Overridden base relative paths | Added relative paths |
|---|---|---|
| `BFERF v1.0.2` (28 files) | **15**: `Specs/campaign.xml`, `Specs/fp_params_challenge_mp.xml`, `Specs/fp_params_endless.xml`, `Specs/fp_params_endless_2_mp.xml`, `Specs/fp_params_endless_3_mp.xml`, `Specs/fp_params_endless_mp.xml`, `Specs/freeplaybase.xml`, `Specs/freeplaybase_mp.xml`, `Specs/freeplayparameters.xml`, `Specs/keys.xml`, `Specs/materials.xml`, `Specs/metastrings.xml`, `Specs/missioninfos.xml`, `Specs/portraits.xml`, `Specs/protoprecache.xml` | **13**: `Lang/de/events.xml`, `Lang/de/events_backup.xml`, `Lang/de/supervevents.xml`, `Strings/Bieberfelde.xml`, `Strings/Command_childs.xml`, `Strings/command.xml`, `Strings/gui.xml`, `Strings/hints.xml`, `Strings/infotexts.xml`, `Strings/mainmenu.xml`, `Strings/mission.xml`, `Strings/portraits.xml`, `Strings/strings.xml` |
| `Kralovske Hradiste mod` (32 files) | **16**: same 15 as BFERF + `Specs/terrain.xml` | **16**: same `Lang/de/` (3) and `Strings/` (9, minus `Strings/strings.xml` which KH falls back to `lang:strings.xml`) + `Strings/eng/command.xml`, `Strings/eng/hints.xml`, `Strings/eng/infotexts.xml`, `Strings/eng/portraits.xml` |

Notes on `Lang/de/`:
- `Lang/de/events.xml` and `Lang/de/supervevents.xml` are German equivalents of `Lang/us/events.xml` and `Lang/us/supervevents.xml` (because BFERF is based on German Emergency 4 and references `mod:Lang/de/...` directly in `Specs/metastrings.xml`).
- `Lang/de/events_backup.xml` in both mods and `Strings/eng/*.xml` in KH are not listed in `Specs/metastrings.xml` (inactive backups / alternate English translations).

### Mod-only elements and attributes

- **Globally mod-only element names:** **0** in BFERF, **0** in KH (**confirmed**). Every XML tag used in either mod already exists in the base game's `Data/Specs/` + `Data/Lang/`.
- **Globally mod-only attribute names:** **0** in BFERF, **0** in KH (**confirmed**).
- **Per-file tags imported from other base `fp_params_*` variants:** Both mods expand `Specs/fp_params_endless_2_mp.xml` and `Specs/fp_params_endless_3_mp.xml` from minimal 6-key overrides into full parameter files (importing 71 tags from `fp_params_challenge_mp.xml`/`fp_params_endless_mp.xml`), and import Deluxe/MP event blocks and `<timezones>` into `Specs/fp_params_endless.xml`, `Specs/fp_params_endless_mp.xml`, and `TimeActivePlayerSwitchMP` into `Specs/fp_params_challenge_mp.xml` (**confirmed**).

---

## `.key` files (`Data/Specs/xml.key` and `e4mod.key`)

Both `Data/Specs/xml.key` and `e4mod.key` are raw 4-byte binary files (no container header, no BOM).

| Offset | Size | Type | Meaning | Confidence |
|---|---|---|---|---|
| 0 | 4 | `u32` (endianness unknown) | 4-byte key/checksum value (`xml.key` for base specs; `e4mod.key` for installed `.e4mod` mods) | **likely** (purpose); **unknown** (algorithm) |

Observed values across the three corpora (**confirmed**):

| Corpus | File | Size | Raw bytes (hex) | LE `u32` | BE `u32` |
|---|---|---:|---|---:|---:|
| Base game | `Data/Specs/xml.key` | 4 | `0a 00 12 38` | `0x3812000a` | `0x0a001238` |
| `BFERF v1.0.2` | `e4mod.key` | 4 | `ff 21 8f ea` | `0xea8f21ff` | `0xff218fea` |
| `Kralovske Hradiste mod` | *(absent)* | — | — | — | — |

Observed facts from game binaries (string references only, no disassembly):
- `ModInstaller.exe` contains `\e4mod.key` alongside `"Could not create key file. Aborting."` and `"The mod package is corrupted"`, showing that `ModInstaller.exe` generates `e4mod.key` when unpacking/installing an `.e4mod` package (**likely**). This explains why `Kralovske Hradiste mod` (distributed as an unpacked folder/git repository) has no `e4mod.key`.
- `Em4.exe` references `xml.key` next to `specs/` and `%s/e4mod.key` next to `"Modification successfully initialized"`.
- Testing standard CRC-32 and Adler-32 over concatenated `Data/Specs/*.xml` files (all 29, or excluding `_d.xml`) did not reproduce `0x3812000a` or `0x0a001238`.
- **Hypothesis:** `xml.key` and `e4mod.key` are 32-bit data/mod integrity or multiplayer compatibility keys checked when initializing base specs or a mod (**likely**).

---

## Implementation

`src/codec/legacy/xml.cpp` (`read_legacy_xml`, pugixml) reads every XML file of the
three corpora into a `PropertyDocument`: base 482/482, BFERF 792/792, KH 790/790
(`oe-tool corpus`). Typed views (vehicle lists, freeplay parameters, strings) are
left to the modules that use them.

`src/codec/legacy/terrain_types.cpp` (`read_terrain_types`) reads `Specs/terrain.xml`
into `model::TerrainTypes` for the simulation (D-023): per `<terrain name>`, the
`value` of each class element (`anything`, `car`, `truck`, `offroad`, `track`, `boat`,
`ship`, `diver`, `airplane`, `civilian`, `squad`, `squadcar`, `helilanding`, `animal`,
`virtualfloor`, `traffic`, case ignored) as a speed factor; classes not listed are 0.
Base has 28 types, e.g. `Land` (car 0.5, civilian 1), `Barricade` (only aircraft),
`Freely accessible` (all 1 except `virtualfloor`; `diver` not listed). KH ships its own
`terrain.xml`. How the types are used: [../sim.md](../sim.md).

## Open questions

- Exact algorithm or source input used to compute `Data/Specs/xml.key` (`0a 00 12 38`) and `e4mod.key` (`ff 21 8f ea`), and whether `Em4.exe` rejects or warns on mismatch in singleplayer vs multiplayer.
- Whether `Data/Specs/vehicles.xml` is overridden only for campaign/base fleet or also read alongside `Units/` XMLs (XML files under `Data/Units/` and `Data/UI/` were outside this survey).
- Exact semantics of `Specs/freeplayparameters.xml` vs `Specs/fp_params_endless.xml` / `fp_params_endless_d.xml` fallback/override order in the engine.
- Exact `Specs/transaid.xml` `count="-1"` behavior and `Specs/campaign.xml` `specialMission` / `transevac` flags.

Validate or dump any file with `python3 -I tools/specs_catalog.py <file.xml>` or `--survey <dir>`.

## Beyond Specs/Lang/Strings: every XML file in a corpus

Added by review, 2026-12-14. `tools/specs_catalog.py --survey <dir>` over the whole folder:

| Corpus | XML files | Strict XML | TinyXML quirks | Not well-formed |
|---|---|---|---|---|
| Base `Data/` | 482 | 480 | 0 | 2 |
| BFERF | 792 | 785 | 6 | 1 |
| KH | 790 | 771 | 8 | 11 |

- **confirmed** Base `UI/Game/ingame_defs.xml` ends with a closing tag `</dialog>` that has
  no opening tag, after the `<stylesheet>` root (an earlier version of this note called it a
  second top-level element). Base `UI/Game/Navigator/navigator.xml` and one BFERF file repeat
  an attribute on one element. The game loads these, so the legacy XML reader accepts stray
  closing tags after the last element and duplicate attributes (last or first wins: **unknown**).
- **confirmed** KH ships 10 `*.e4p.xml` files next to the `.e4p` of the same name: the
  community `BinaryPrototype` XML form (`str:`/`int:`/`float:` attribute prefixes, see e4p.md),
  leftovers of editing with that converter. The game reads the `.e4p`; these are not game data.
- 1 BFERF file is Windows-1252 and 7 mod files are UTF-8 without BOM; all others are UTF-16LE with BOM.

### Campaign deployment and films

In the US installation, **confirmed** from the table, missions 17 and 18 have
zero regular budget and a separate `transevacBudget` of 25000 and 22000.
The loader keeps the two amounts separate. As an interim gameplay rule the
menu and server use the deployment allowance for dispatch when `transevac`
is set and the regular budget is zero. This does not reproduce advance
transport selection or enforce the loadout restrictions in `transaid.xml`.
The briefing film is the `video` path, including the suffix on the final
mission. The tutorial is a mission with `tutorial="1"` and no film.
