# Compatibility

## Game versions

- **Reference install**: "911: First Responders" (the US release of Emergency 4)
  in `reference/game/911 - First Responders/`. Contains both `Data/Lang/us` and `Data/Lang/de`.
  Exact patch level unknown; engine reports Vision `PC-4, 7, 28, 0`.
  `Em4.exe` has been patched with the community **mempatch** (memory patch);
  the unpatched exe is `Em4_backup.exe`. Big mods need the patch because the
  original 32-bit process runs out of memory — not an issue for a 64-bit engine.
- **German Emergency 4 / Emergency 4 Deluxe**: must be supported too. Differences
  between versions are recorded here once we have a German install to compare.

## Target mods

| Mod | Role |
|---|---|
| LA Mod (Los Angeles) | Primary target |
| Bieberfelde | Primary target |
| The project's own mods | Primary target, first to test |
| Wegberg | Runs with its DRM disabled (play observation, 2026-12-24). The DRM patch remains unsupported. See the [Wegberg 8 callouts and player guide](wegberg.md) and [legacy API findings](wegberg-api.md). |

Mod files are never committed. They live in the gitignored `reference/mods/` folder.

### Installed test mods

| Folder | Mod | Version | Needs game | Notes |
|---|---|---|---|---|
| `reference/mods/BFERF v1.0.2/` | BFERF (Bieberfelde, by BFEMP-Team and Team-RetroFitting) | 1.0.2 Final | 1.3 (`e4mod.info`) | 2.7 GB, German |
| `reference/mods/Kralovske Hradiste mod/` | Králové Hradiště, the project's own mod (authors: voj, Antiphon, OG Experience) | 0.1 | 1.3 | 4.5 GB; Czech; appears to build on BFERF (ships its FMS tool and `1_TOOLS_BY_BFEMP`, scripts reference `__ Bieberfelde` prototypes) |
| `reference/mods/ROBMP/` | Rosenburg Modifikation | 1.1 | 1.3 | German, volunteer stations |

### BFERF station equipment

The quick attack and emergency backpack tests use the server's station
walls (`FreePlay::load_collision`). The fallback footprint covers the
garage bays. With it, a crew member can accept a boarding or equipment
order and stop outside the station without reaching the vehicle.

### 112 Venlo V4.0 dispatch

In free play, dispatcher orders build local lists of crew prototypes and
spawn names when the player clicks a destination. Treating a list with
an initializer as one string pointer stopped the command after the alert
hint, before it could queue a move. The interpreter now infers the array
length from the list. A bare local string pointer declaration without
an initializer still supports direct assignment.

Set `OE_GAME_DIR` and `OE_VENLO_DIR` to run the server test
`server: 112 Venlo dispatchers send staffed vehicles to the clicked streets`.
It issues a building fire, ambulance, police and towing call from the
dispatcher groups through a local client. It checks each destination,
crew count and departure. The first ambulance and police car wait about
17 simulation seconds and the first engine about 27. The tow truck
waits 15 seconds at a randomly selected off-map marker before joining
a street (see [scripted arrivals](sim.md)).

### Brandweer Helmond 1.5

In Free Play, select either operator at the curved console in the open
room beside the engine bays. Choose **INDV**, then **TS 821** and
right-click a clear street. The mod uses **PROC** for incident types,
**AMBU** for medical units, **POL** for police and **OVR** for other
services. Its free play roster starts empty. The dispatchers use
vehicles created by the startup script.

The map stores an active, burning fire child on one object named
`bomb`. This starts a fire before the first random event. Clearing just
the burning flag in a test copy prevented the opening fire. Whether the
author intended this and how quickly it should spread are unknown.

Set `OE_GAME_DIR` and `OE_HELMOND_DIR` to run the Helmond server test.
It verifies the initial fire, the operator's command bar, the vehicle
search and the arrival of 821 with six crew. The search used to show
a vehicle unavailable hint before it had checked all candidates. See
the [interpreter changes](../third_party/cint/README.md).

### Stuttgart Modifikation (Open Beta 1.2)

Start **STGT** in Campaign. The mission schedules the first call after
10–14 simulation seconds. Click the crosshair beside a call to jump to it.
Click the incident text to select the dispatcher, then **right-click the
destination on the ground**. The alarm menu opens half a second later.
Choose vehicles or a **Löschzug** and press **Alarm**.

The [mission's dialog IDs](legacy/scripts.md#stuttgart-incident-buttons)
differ from the button layout. Set `OE_GAME_DIR` and `OE_STUTTGART_DIR`
(the mod root) to run the `server: Stuttgart` test. It checks the camera
jump, dispatcher selection, assignment, [response speeds](legacy/scripts.md#stuttgart-response-speeds)
and arrival of all four Wache 2 vehicles near an obstructed destination.

### Dienst Speciale Interventies

The phone displays the first alert after 30 simulation seconds. The keypad is
part of the picture. The alert header accepts clicks but the mission has no
action for them. To dispatch from the base:

1. Select an officer and right-click the first van (`ATV01`) to board.
2. Select the staffed van and choose **Get Ready** (the hand icon).
3. When the alert appears, click the curved arrow above the phone.

The mission checks the third van twice and skips the second van in its
dispatch check. Readying the second van alone leaves dispatch blocked.

Select a vehicle before pressing the leftmost siren key on the H-ECU.
Only six keys are buttons. The [debug HUD](debug-hud.md) can outline them.
The dispatch arrow, purchase buttons and switch indicators use a doubled
separator in their [image paths](formats/ui-xml.md).

Set `OE_GAME_DIR` and `OE_DSI_DIR` to run the DSI server test. It checks
the siren in both states, the warning when no unit is ready, boarding,
readiness and the transition to the incident map.

### DDR Modifikation

The first campaign tutorial introduces four vehicles and five responders over
156 simulation seconds. Three objects start burning on the map. Any injury
fails the mission, so the [opening cutscene](sim.md) holds fire progression.
When the bars disappear, select the waving woman. The mission gives her
control on its next one-second timer. Send her to a phone booth to call
the fire brigade.

The tutorial boards both crews in a single pass through the unfiltered
`Game::GetGameObjects()` list. OpenEmery returns that list in object ID order
so both trucks precede their crew. In file order some crew appear first and
the second truck leaves empty. This ordering is inferred from the mission.

Set `OE_GAME_DIR` and `OE_DDR_DIR` to run the DDR server tests. The first checks both
the full introduction and the skip button through the phone call and the
arrival of the first engine with five crew in Original fire mode.

The second tutorial presents the medical units for two minutes. Its first
camera move lasts only 0.1 seconds. A viewer loading into the cutscene must
apply the destination even if the move has finished. Both watching and
skipping lead to a short construction accident sequence. After the fall,
the mission closes the bars and releases the camera. Select the worker
on the green circle to start the rescue. The second test checks both
paths through worker selection.

In the third tutorial, approaching the rally with a uniformed officer
scatters the crowd. With traffic enabled, use the officer’s
“Person um Hilfe bitten” command on a passing civilian outside the rally.
Recruitment costs 100. Send the civilian to the speaker’s vehicle and
leave them there to listen. The rally test waits five seconds after
recruitment before issuing the move order and checks that the recruit
is still present when the bus and crowd control objectives appear.
Pedestrians who join the squad leave traffic tracking so they can idle
between orders without being removed.

### Poland Mod 1.0

The Skoda OPI uses a wheel prototype containing four more wheel entries and
25 lights. Following those references gave the car 16 extra wheels and several
copies of a vehicle lighting setup. In the original game the car appears with
four wheels. OpenEmery uses only the model of a legacy wheel attachment.
Set `OE_GAME_DIR` and `OE_POLAND_DIR` to run the asset test for the Skoda.
It checks the body, four wheels and the car's own 24 lights.

### Welfordshire station panels

The free play map saves different command lists for four instances of one
prototype. The two fire stations have separate mobilisation and booking
orders, the unnamed mountain rescue panel has two orders and the police
panel has a roof switch. Merging prototype defaults into these lists used
to add nine `VcmdCall*` orders to each panel. Those scripts expect spawn
and movement markers absent from this map. A failed call can create a
person before the position lookup fails.

Set `OE_GAME_DIR` and `OE_WELFORDSHIRE_DIR` to run the server test
`server: Welfordshire station panels use their saved orders and mobilise distinct crews`.
It checks that the extra orders are absent, issues the saved orders through
a local client and checks the crews' queued actions and roof visibility.
Calling the unused personnel scripts directly bypasses the panel lists
and still fails on missing positions.

### Winterberg Kahdeksas 8.6

See the [free-play callouts and player guide](winterberg.md) for dispatch,
patient care and what closes each event. The [legacy API and equipment
audit](winterberg-api.md) traces the two schedulers, map requirements,
vehicle stock and calls where OE can disagree with the scripts.
[Headless checks](winterberg-api.md#winterberg-play-checks) cover nine
equipment pickups, extrication and the finish conditions of five
special call types on the unmodified default map.

The in-game installer places this mod in the per-user `mods/Kahdeksas`
folder. All 27 maps round-trip byte-for-byte (see [virtual object
tails](formats/e4m.md#virtual-object-tail)). All 90 command files load.
Free play reaches the dispatch welcome message and the second core
initialization stage. The standalone command survey still reports three
failed calls in `aufsitzen`, `EmptyCar` and `zum_krankenhaus`.

Free play reads all 109 fleet entries. With the installed `freeplay.e4m`,
the fleet script calls `Game::CreateVehicle` 83 times. It rejects 26 entries
because the map lacks the named parking objects (23 of those names occur
on `dfreeplay.e4m`). Its on-screen total counts entries visited, including
the rejected ones. Check the calls with `oe-viewer --sim --log-all-calls`
and the parking warnings with `--log-stubs`.

Police crews queue a vehicle-targeted `MoveTo` before `EnterCar`. An outdoor
pedestrian returns `MOVE_ABORT` for that move, leaving the boarding action to
choose a door. Walking to the last click instead sends the startup crew to
the origin and dispatched officers to the incident on foot. The former
police boarding check is in `tests/script/test_winterberg_game_data.cpp`
at `e650e2ce^`. It was removed in `e650e2ce`.

The script uses [writable literal buffers](legacy/engine.md#script-dialect-what-cint-accepts-and-mods-rely-on)
for both lookup keys and results. Losing one character from the nine-byte
key makes the loop stop at the first entry. Truncating a six-digit value
changes its station and vehicle type and can lead to invalid array indices.

### Rosenburg dispatch

In free play, `FOXCMStart` enables automatic calls. `ROBRunCall` looks up the
incident and the district's day or night response in `Strings/AAO.xml`.
It splits the station list on `+`, then reads the support units. CINT used
to reject the first `strtok(NULL, ...)` continuation, so only the first
alarm ran. A direct station alarm bypasses that parsing step.

In a headless run with map collision, incident 13 requested `21+31`. Before
the fix only station 2 responded. After the fix both stations had volunteers
with the `FFenc` command and the script processed the police request.
To trace an arrival, follow `FFAD` from the hidden timer through the walk
or car ride, then children 201 (station), 202 (after changing) and 205
(equip and make commandable). Staffing and delays vary by time and random draw.

In single player, wait for initialization, then use **Einsatzstart** in
group 6. Groups 1–4 control stations and group 5 sets destinations. For
automatic staffing, place a vehicle's destination first and use the
station's dispatch command. A qualified driver must be available.
The seeded free-play test allows up to four simulated minutes for a station 2
crew to board and drive across town. It checks that the engine is within 300
map units of the incident, then orders the crew out. The mod hides incidents until units approach.

Rosenburg represents its ten roll containers as persons. A missing
semicolon before an `if` in `RCInit` used to abort the script before it
placed them at their helpers. The test stages the dispatched GW-L1 outside
its bay and a firefighter near a pump cart. It checks pickup, loading via
the tail lift, unloading, pump deployment and retrieval. The mod uses
the person arrest link to move a cart.

The [multiplayer test](multiplayer.md#rosenburg-robmp) checks station and
alarm groups with two local clients. With the mod in `reference/mods/ROBMP`,
run all three scenarios after building `oe_tests_script` and `oe_tests_server`.

```bash
OE_GAME_DIR="$PWD/reference/game/911 - First Responders" OE_ROBMP_DIR="$PWD/reference/mods/ROBMP" \
  ctest --preset check -R Rosenburg
```

These headless checks cover simulation and scripts. Live network play,
incident resolution, the next call, HUD and rendering need separate
verification. Black bars
currently switch without a fade.

The broader `oe-tool scripts` probe includes both `Scripts/Game` and
the bundled `Scripts/Source` copies. Its one load failure is the source
copy of `ROBSchleifen` including `string.h`. Two calls with synthetic
arguments fail in the game copy of `FOXBFE`. The accompanying source
suggests why: `VCmdAlarm` calls a helper's `CheckTarget`, but the helper
defines `CheckGroupTarget`. In `VCmdDebug` a passenger check uses a
vehicle before its declaration. These paths need in-game reproduction.
The successful station dispatch test does not exercise every alarm path.

### Corpus results

| Check | Base game | BFERF 1.0.2 | Králové Hradiště 0.1 |
|---|---|---|---|
| Compressed container unpacks | 3691/3691 (3 short) | 210/210 | 72/72 (1 short: `Models/objects/Plants/Grass04.dds`) |
| `.e4p` binary grammar | 4293/4293 (+2 XML) | 3000/3000 (+1 XML) | 3118/3118 |
| Script files surveyed | 146 | 96 | 151 |

The local `Los Angeles Mod v2.1/Scripts` tree contains 117 script files.
The API survey's `LA` corpus uses 119 scripts from the em4-vscode test folder
(103 commands, 15 missions, 1 library). Counts can differ between these sets.

Static checks of v2.1 found six direct treatment calls in `LAHeal`. Mission 4
changes the assigned race car path speed, and mission 6 increments the plane's
speed while following a path. See [Casualties](sim.md#casualties) and the
path speed notes in [simulation](sim.md). Mission 8 uses the existing
`SetPausePath` binding for convoys. These checks do not establish playability.

Set `OE_GAME_DIR` and `OE_LA_DIR` (the LA v2.1 mod root) to run
`ctest --preset check -R "server: LA freeplay"` after building
`oe_tests_server`. It dispatches a CHP patrol car with an officer through
the local client and checks the drive from the map entry.

macOS copies can add `._*` AppleDouble files (magic `00 05 16 07`); they were
removed from `reference/`. The VFS must ignore `._*` and `.DS_Store` when
indexing, because players on macOS will have them too. Do not skip every name
starting with `._`: Králové Hradiště contains a real prototype named
`Prototypes/Vehicles/__ TechOrg/._1.e4pe4p`. Check the magic.

### Multiplayer file comparisons

Multiplayer only hashes effective gameplay files (selected map geometry/data,
`Prototypes/**/*.e4p`, `Units/**/unit.xml`, gameplay `Specs/*.xml` and
`Strings/Command_childs.xml`) with container unwrapping, text/XML line-ending
normalization, and Unicode NFC + case folding so Windows, macOS and Linux
installations (including US vs German base games, custom skins/audio, and server-only
script tweaks) match without false refusals. If gameplay files still differ, the guest
can choose **Accept risk** to proceed anyway.

Kralovske Hradiste had 415 paths under `Models/` and `Units/` using decomposed accents
on macOS and composed letters on Linux. The VFS uses Unicode NFC for lookup, listing,
map names and multiplayer comparison (D-144). It reads each file with its original disk
spelling. A folder containing two different files with canonically equivalent names
produces an explicit error so neither file silently disappears.

AUBMP had 32 identical model and texture files under differently decoded paths.
The VFS recognizes the four German DOS bytes for ü, ä, ö and ß or their Mac
Central European readings Ā, Ą, Ē and Š, including decomposed forms. It requires
all four in a consistently encoded model tree and refuses ambiguous collisions.
Only the index changes. Files are read under their original names.

### Things mods depend on beyond file formats

- **`logfile.txt` output.** BFERF ships `1_FMS_TOOL/EmLogSyncer.exe`, an
  external tool configured by JSON that apparently reads the game log (FMS =
  German radio status system). If it parses log lines, our log format for those
  lines is part of the compatibility surface. It matches the lines BFERF writes with
  `System::Log`: the vehicle's radio name from its `config.json` (`"log": "Florian Bieberfelde
  01.10.01"`) followed by the status, e.g. `Florian Bieberfelde 01.83.01 -3-` and, at the free
  play's start, `Florian Bieberfelde <prototype> --6--` (`fp_freeplay.script`). With the debug
  setting on, the original also shows the newest log line on screen
  ([legacy/ui.md](legacy/ui.md)). **Open:** the exact line format the tool parses (a log of a
  BFERF session would show it).
- **Mod installers** (`1_TOOLS/gui_installer_1.1.exe`) that modify the game
  folder. To check what they change.

## Rules

- A behavior difference that breaks a target mod is a bug, even if the original
  behavior looks wrong. Record such quirks in `docs/legacy/` with the mod and
  the script or file that depends on them.
- "Compatible" is measured, not claimed: the `oe-tool` corpus test parses every
  file of the base game and of each target mod, and reports failures per format.
- Script API coverage comes from scanning target mods for every API call they
  make, ranked by how often each is used.
