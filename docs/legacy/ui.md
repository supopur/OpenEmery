# The original's interface and flow (from recordings)

What the original game's screens look like, where each panel sits and how a free-play session
flows, read from two recordings of the original made on 2026-12-18 (Windows, reference desktop, US 1.3f,
debug overlay switched on in `em4.cfg`), with notes from play observation. The goal is a 1:1 copy of
the base game; BFERF and KH are mods that work once the base game is copied exactly.

**Screenshots** are local only (copyrighted game footage, gitignored): full size in
`reference/screenshots/original/`, small copies (1024 px wide JPEG) in
[`reference/screenshots/small/`](../../reference/screenshots/small/). The file name is the
capture time (`HHMMSS`). All are frames of two VLC recordings, so a VLC window frame surrounds the
game (title bar, the player's bar at the bottom, and a white "II" pause sign that is **VLC's**, not
the game's).

- **Recording A** (`2026-12-18 08-58-44.mp4`, 6:52): base game, Endless Game on the base
  free-play map, then the Esc menu, multiplayer, options, save/load and quit. Shots `085038`–`090951`.
- **Recording B** (`2026-12-18 09-10-20.mp4`, 10:08): BFERF v1.0.2 free play at night. Shots
  `092049`–`092542`.

Related: [behaviour.md](behaviour.md) (HUD panels and what scripts drive),
[../formats/ui-xml.md](../formats/ui-xml.md) (dialog files), [../presentation.md](../presentation.md)
"In-game interface" (what OpenEmery has built).

## Installed menu resources

**Confirmed** in two installations on 2026-12-20, `Data/UI/desktop.xml` lists
named windows with positions and dimensions (`x`, `y`, `w`, `h`). Their order,
count and geometry can differ between installations.

**Confirmed** in the US installation and the captures in `reference/ui/` (main menu
`090612`, loading `090658`, Esc `090747`), with paths relative to `Data/UI/Game/`.

- `MainMenu/mainmenu.xml` gives the main buttons' positions. The `mm_btn_*` textures
  supply their separate states. The full-screen art uses a 1024 × 768 area in a
  1024 × 1024 texture. `MainMenu/mainmenu_video.xml` and `MainMenu/bg_video.dds`
  separate the logo and dimming overlay from the 512 × 512 background movie at
  `Data/Video/video_background.mpg`.
- `Loading/loading.xml` uses a handheld console over a map-specific `bg_*` texture.
  Keep the console and cutout on the same scale. `Freeplay/FreeplayQuit.xml` contains
  separate single-player and network controls.
- `Multiplayer/matchmaking.xml`, `createserver.xml` and `lobby.xml` describe the
  browser, hosting and waiting room. The lobby has four player slots with red and
  green ready indicators, kick controls and chat.
- The US credits in `Data/Lang/us/credits.txt` use UTF-16 and embedded markers such
  as `§(3)`. The legacy reader strips the single-digit markers for plain text.

[OpenEmery's menu](../game.md) scales the controls uniformly and extends the movie
to cover the window. The original game's scaling is described below.

## Screen layout

**The original stretches the 1024 × 768 layout over the whole screen** (**confirmed** from the
16:9 recordings): every panel's x is scaled by `screen width / 1024` and its y by
`screen height / 768`, separately, so on a 16:9 screen the panels are wider than in the files
and sit flush with the screen edges. Measured on shot `090718` (positions in 1024 × 768 units):
navigator picture 0–629 at the bottom (629 ✓), info bar 629–1024 (395 ✓), minimap 774–1024
at the top right (250 ✓), vehicle list 0–165 (✓), bottom bar height about 165 of 768 (✓ with
the 173-high info bar and its tab), game-speed sign at x ≈ 160, y ≈ 150 (`GameSpeedWindow.xml`:
`x="160" y="150"` ✓). **OpenEmery does not copy the stretch** (project decision, 2026-12-18): the original was made for
4:3, and stretching distorts it on other screens. OpenEmery keeps the panels' proportions with
one uniform scale and anchors each panel to the screen edge or corner the original puts it at,
so a wider screen shows more of the world. What is copied is which panels exist, their order
and alignment, and what they show ([../formats/ui-xml.md](../formats/ui-xml.md) "Scale").

**Open:** the options page of recording A says *1280 × 1024*, but the picture is 16:9. Whether
the game stretches its own 4:3 layout or the monitor stretched a 5:4 picture is **unknown**
(open question). Either way the player sees a full-screen, stretched interface.

| Part | Where (1024 × 768 units) | Shots |
|---|---|---|
| Navigator (service tabs, game controls, statistics, groups, command grid) | bottom left, 0–629, picture on the bottom edge; collapse tab at the top centre of its picture | all in-game shots |
| Info bar (selected unit, passengers, second unit, status line) | bottom right, 629–1024; collapse tab at its top centre | `090753`, `092142` |
| Minimap with its button row (3 saved cameras, layers fire / injured / people / vehicles) | top right, about 774–1024 × 0–175; collapse tab under its centre | all |
| Messages panel (`basewindow.xml`) | top, 164–774. Collapsed: only the message line (newest message) with a tab under it. Open: tabs *Tasks* / *Tips*, the list, the scrolling ticker at its bottom | `090708`, `090734`, `092213` |
| Vehicle list (`VehicleBrowser.xml`) | left, 0–165, from the top down to the navigator; collapse tab on its right edge | `090612`, `090718`, `090747` |
| Purchase panel (`VehicleInfo.xml`) and info panel (`AddInfo.xml`) | right of the list: unit panel about 160–475, info panel 475–685, top to about 500; each with a collapse tab at its bottom | `090718`, `090747`, `092106` |
| Supervisor window (`supervisor.xml`, 222 × 161) | right edge, above the info bar (about 800–1024 × 440–600); collapse tab on its left edge | `090708`, `092213` |
| Game-speed sign (`GameSpeedWindow`) | x 160, y 150: a blue triangle sign (`speed0..2.dds`) for a few seconds after the speed changes | `090734`, `092518` |
| Modal dialogs (buy confirmation, Esc menu) | centred, about 300–700 × 230–540 | `090612`, `090848` |
| Debug overlay (not in a normal game: `em4.cfg` debug settings) | top left: `FPS: x (y)`, `Tris`, `ktris/s`; the newest `System::Log` line in white at about x 200, y 545 | `092100`, `092142` |

## In-game panels in detail

### Navigator (bottom left)

- **Service tabs** (left column, four stacked buttons): fire, police, ambulance, technical. In
  BFERF the fourth is drawn disabled (`092049`). A tab opens the vehicle list.
- **Game controls** (`090718`): the group button (people icon) and groups 1–6 in two rows of
  three; the speed buttons pause / 1× / 2× / 4×; then two rows of counters:
  - money (`budget`, blinks red when it changes) and time of day (`timeofday`, starts at the
    free play's `starttime`: 7:30 base, 6:00 BFERF);
  - casualties (`survivors`, a lying-person icon) and the **score** (`countdown`): Endless Game
    starts at 100 and adds each task's points (100 → 1600 after a 1500-point task, `090718` →
    `090734`); the number **flashes red when it changes** (play observation). In missions the same
    field is the countdown.
- **Command grid**: 5 columns × 4 rows. Buttons have normal, hover, pressed and disabled
  pictures. A tooltip with the command's name shows on hover (`092119` "Fahrzeuge
  initialisieren", `092415` "Brandmeldeanlage auslösen", `092527` "Streifenpfad 2 benutzen").

### Info bar (bottom right)

- Left box: the selected unit's portrait and a vertical green health bar (`092142`).
- Middle box: the passengers, one icon per seat in a grid, each with a small health bar; the
  tooltip names the person ("Notarzt (BF)", `092346`). An ambulance shows its crew seats and,
  separately, the patient (green icon, `092346`).
- Vehicle seats (**confirmed** on the personnel carrier): six crew places in the middle
  and four transport places on the right, with one officer aboard. The base dialog has
  two three-column grids, `passengers` and `transports`, each with `seat0` through
  `seat11` and a matching `seatNstate` health bar. Empty places use the blue silhouette.
  Clicking a crew seat queues an individual leave-car action on that person. The same
  action handles scripted exits. It checks the departing person's carry link, so a
  team brings its stretcher patient out. A police escort ends when the suspect boards.
  The separate transport-seat click has additional eligibility checks and is still
  display-only in OpenEmery.
- For a person, the right box shows the second unit (equipment the selected person holds: the hose picture in
  `092206`), the EKG of a casualty.
- Status line under the boxes: "<unit name> - <command>": the command under the pointer or in
  progress ("Police helicopter - Follow" `090801`, "Berufsfeuerwehrmann - Bewegen - Schlauch"
  `092206`, "Debug Leitstelle - Objekt anzünden" while hovering a tree with that command picked,
  `092423`).

### Minimap (top right)

**Confirmed** on base, Montana, AUBMP, BFERF and KH freeplay images: the 256 × 256
texture can include transparent padding. Base and Montana use the upper-left 210 × 150.
AUBMP has padding on the left as well as the right and bottom. Manhattan uses the full
texture. What it shows of the map, and that it is not stretched:
[ui-xml.md](../formats/ui-xml.md) "Minimap area".

The map picture with symbols by service, the HQ marker in the base game, fleeing suspects shown
too (play observation). BFERF's minimap picture has compass letters N/W/O/S. The row under it: three
eye buttons (saved cameras) and layer buttons.

OpenEmery prefers the catalogue service for a unit's current prototype.
Mods can spawn units that never appear in the purchase list. For these
player units the radar uses the current vehicle type or the person's
prototype squad type. An unspecified squad service and the generic
all-squad vehicle type use the technical symbol. The people and vehicle
layer buttons still apply. Hidden units and passengers are omitted.

### Messages panel (top)

- Open (`090708`): tabs *Tasks* and *Tips*. Each task row: the time it started ("07:31"), its
  name ("Vehicle on fire!"), its points once done ("1500") and its state (yellow
  *STILL OPEN*, green *COMPLETE*, `090734`).
- A click on a task row moves the camera to where that task happens (play observation, 2026-12-18;
  OpenEmery: `HudEvents::show_task`, the event's object where it is now, else its place).
- The ticker line at its bottom scrolls the event's text ("Vehicle on fire! +++ Vehicle fire,
  caused by a technical defect! Extinguish the fire …") and results ("You receive 1500 points
  for successfully completing: Vehicle on fire!").
- Collapsed (`090842`, `092213`): only the message line under the top edge.
- **Endless Game starts with the panel open** and the first event already in it (game time
  07:33, `090708`).

### Supervisor window (right)

The single-player dialog names the frame as `base:UI/Game/Supervisor/background` without
the `.dds` extension. Its background control can be larger than the dialog. OpenEmery clips the visible frame and
hit area to the dialog, anchors it above the info bar's tab and shrinks it if necessary to
clear the radar. With no space left the clip keeps playing without covering either panel.

The base dialog places its 13 × 77 collapse button at (0, 42). FUBMP's supplied
`1_DATA_FILES` dialog and BFERF's dialog use a 64 × 64 button at (43, 171) inside
the pager background (`dme.dds`). Moving that button to the right edge alone leaves
107 layout pixels of the dialog on screen. OpenEmery clips the collapsed window to
the button and hides the entire dialog between clips.

Plays the event's video with its sound: a dispatcher with a headset when Endless Game's first
event starts (`090708`). The clip is the event's `SupervisorStart` key as a file:
`Lang/<lang>/Supervisor/<key>.mpg` (the vehicle fire is `ID_SUPERV_EVENT09`; its text is in
`Lang/us/supervevents.xml`, which is what the ticker shows). 279 clips in the US version
(events, sub-objectives, awards, campaign intros, results and failures). BFERF plays a green
pager screen there ("RTW/NA Notfall 3-001 (Abdomen akut): Bieberfelde", `092213`), also a video
(play observation: the original only shows videos there). OpenEmery may also allow pictures.

### Vehicle list and purchase panel (Endless Game)

Base game (`090612`, `090718`, `090747`):

- **Vehicle list**: one row per unit of the service (`Units/…`, ordered by the folders' number
  prefix, `010RW`, `020GTF`…): picture, price at the top right, and at the bottom right the
  **number the player owns**. In the legacy HUD the wheel moves one unit at a time.
  The arrows move a page (`numDisplayElements`, nine in the base game). The last
  page stays full when there are enough units.
- **Unit panel** (`VehicleInfo.xml`): title, picture; *Deployment costs*; *Deployed n/m*
  (**n on the map, m owned**, play observation); a **buy (+)** and a **sell (−)** button; *Places*
  (the seats, filled with personnel icons); *Equipment*; *Available Personnel* (the person
  types that can sit in it; tooltip with the name, "Left-click: Enter. Right-click: Info" in
  the status line); *Deploy: Number* (+ n −); *Free Spaces* (11/35, free / total parking spaces
  at base, confirmed by `ID_TOOLTIP_REMAINING_PARKING_SPACE` in `Lang/us/gui.xml`); *Budget*; *Remaining Budget* (budget minus the deployment
  costs); two send buttons, *Send Vehicle to Meeting Point* and *Send Vehicle to Target*.
- **Info panel** (`AddInfo.xml`), right of it: the picked unit or person (picture,
  *Deployment costs*, *Deployed*) and a scrolling description with highlighted key words
  (green and yellow).
- **Buy** (`090612`): a centred dialog "Vehicle: HT Hydro tank / Free Spaces: 11 / Cost
  Price: 30.000 / Budget: 69.792 / Do you want to buy this vehicle?" with *Buy* and *Cancel*;
  hovering the buy button shows "Buy Cost Price: 30.000".

BFERF (`092106`): the list holds its dispatch centres and stations ("Singleplayer LST", "BF
Wache 1", "FF Wache 3", "Debug LST", …, price 0) and scrolls with arrows under it; the unit panel
has the same fields (budget 4.000.000). The send button's tooltip is "Fahrzeug zu Sammelpunkt
senden".

#### Buying and dispatching

**Buy changes the fleet. Send deploys a vehicle.** The two pairs of +/− controls have
different jobs. The button names below come from `Data/UI/Game/VehicleBrowser/VehicleInfo.xml`,
the labels from `Data/Lang/us/gui.xml`.

1. Open a service and pick a vehicle. Read *Deployed* as on map / owned. At 0/2 there
   are two available. At 0/0 use the **upper +** (`btnFreeplayBuy`) and confirm *Buy*
   or *Cancel*. The upper − is *Sell*. The buy dialog has no destination step.
   In `090612` the hydro tank costs 30,000 to buy and the panel behind the dialog
   quotes 3,025 to deploy with crew. Leave enough budget for both.
2. Check the prefilled seats. Click a personnel portrait to add someone, or a seated
   member to remove them. Use the **lower +/−** (`btnCountUp`, `btnCountDown`) to set
   how many vehicles to send. In `090718` one water tender costs 2,500 plus 25 for
   crew, leaving 72,475 of 75,000. The pointer is over the right send button.
3. Choose one of the two buttons below the quantity.
   - **Left, hollow circle** (`btnOk`) sends to the meeting point without picking
     a destination. The tutorial uses Home to focus that point, then has the player
     select the truck and give a separate move order.
   - **Right, solid dot** (`btnTargetOk`) enters target mode. **Right-click the
     destination in the world** to send the vehicle there. No separate selection
     or move order is needed. This is the sequence taught for the ambulance.

**Confirmed in the tutorial** (`Data/Lang/us/tutorial.xml`, TUT06–12 and TUT23–26,
and `Data/Scripts/Game/Mission/tutorial.script`). The script flashes the target button,
sets `SetShowVehiclePageAfterOrder(false)` and waits for `GetOrderTargetMode()` before
closing the browsers and showing the marker. `OnCheckSendToTarget` rejects points more
than 150 map units from that marker in XY. This is a mission restriction. The tutorial
also handles `OnSquadVehicleArrived` while waiting for the send button **or** arrival,
so it does not establish when the engine spawns the vehicle or deducts money.

**Edge cursors.** The eight directional arrows come from `base:UI/Game/Icons/Cursor/`
even when a mod such as AUBMP supplies files of the same name. Each 32 × 32 image
has its own hotspot near the arrow tip. OpenEmery prepares these as native cursors
when the HUD loads, so moving along an edge does not wait for a rendered frame.
The paths and hotspots are in [edge_cursor.hpp](../../src/ui/include/oe/ui/edge_cursor.hpp).

**Cursor**. The executable names `mod:UI/Game/icons/cursor/sendto.dds` beside
`ID_TOOLTIP_SEND_TARGET`. The base image is 64 × 32 with an arrow at the upper left
and a destination symbol. The viewer uses that image at the pointer. The ground
marker is an approximation based on the move order in `092305`. Its use specifically
for dispatch, size and duration are unverified.

**Unverified in original free play** are automatic panel closing or reopening, left-click
and minimap targeting, cancellation, and what happens after a rejected destination.
For the viewer's behavior see [Purchase](../sim.md#purchase).

### Markers in the world

- **Selection textures** (confirmed in the base game's `shader.vsf`). The normal and busy
  selectors use `Textures/selector.dds` and `Textures/selector_busy.dds`. Four player colours
  use `Textures/selector_m1.dds` through `selector_m4.dds`. Each has two depth passes
  referencing the same image, with alpha blending and rotation around its centre.
  AUBMP replaces the normal, busy and first player images with fully transparent textures.
- **OpenEmery** draws the mounted textures on unlit, alpha-blended quads centred on the
  rendered units. The busy image takes precedence while actions are queued. For multiplayer
  the local player's slot chooses the normal colour, repeating after four. Transparent
  overrides stay transparent. The viewer keeps its previous approximate visible radii
  (60 world units for people and 190 for vehicles) and treats the rotation rate as five
  degrees per simulated second. The original size rule, rotation units and precedence of
  multiplayer colours relative to busy markers remain **unverified**.

- A fleeing suspect carries a black square with a white running man above his head (`090813`)
  and shows on the minimap (play observation). The matching overhead asset is
  `Textures/escape_person.dds`. The radar dialog's `gangster` style uses
  `UI/Game/radar/e3gui_radar_map_fleeing_nos3tc.tga`, an 8 × 8 yellow and black
  symbol. The new HUD uses this image too. The legacy HUD honours a mod's
  radar style and falls back to the base image if the style or image is missing.
  OpenEmery keeps visible, uninjured gangsters on the people layer until arrest,
  even when they stop running. Only fleeing suspects and getaway vehicles get
  the overhead icon. It projects as a 72-world-unit square capped at 24 HUD
  pixels up close. The size and the rule for stationary suspects are estimates.
  A script can hide both person markers with `SetDisableGangsterSymbol(true)`.
- **Confirmed** in the old Hradecko scripts, `FOXCMSHOW` toggles `Vehicle::SetSmoking`
  with a one-second wait and removes the indicator on reveal. Play observation reports a
  yellow radar dot for smoke. The radar dialog defines `missionspot` with a yellow-orange
  tint on `e3gui_radar_map_point_nos3tc.tga`. Its use for smoke is **likely**.
- A **selected** helicopter is drawn tinted blue and see-through, rotor disc included
  (`090753`, play observation).
- A move order leaves a red ring on the ground at the target (`092305`).
- A hose is drawn as a thick bright-yellow line from the vehicle to the firefighter (`092206`).

### Names of free play events

How OpenEmery names an event in the task list (`ui::event_title`, `src/ui/src/event_names.cpp`).
The mapping to text ids is **likely**, not observed in the original:

1. The event's type without `EFPEvent` or `EFP` gives `ID_FREEPLAY_EVENT_<NAME>`; a table holds the
   names whose id is spelt differently.
2. ShortCircuit, Cigarette, GasExplosion and RandomFire happen in several ways: the dispatcher line
   (`ID_SUPERV_EVENT..`) picks the variant's id. Other types ignore the line, since mods reuse lines.
3. Without such a text, the dispatcher line's text up to `+++`. If that is blank (BFERF blanks these
   lines) or an id with no entry, the type's name in words ("Civilcar Defect").

A ticker line that is a dispatcher id without text shows the event's title instead
(`ui::ticker_text`).

## Flow of a free-play session

1. **Main menu** (`085038`, `090658`): the PDA "EM.GUARD" over a blurred background video,
   the 911 logo at the top, eight buttons (Campaign, Free Play, Multiplayer, Modifications |
   Options, Saved Games, Credits, Back to Windows) and *Continue Game* (greyed until a game
   runs). Hovering a button shows its description in the middle screen. *Modifications* is
   greyed while a game runs (`090658`). Version at the bottom left ("v1.3f - us").
2. Free Play → Endless Game (or Challenge) → **loading screen** (`090702`: "Loading … /
   Loading: Endless Game" on the PDA over a view of the map).
   Ours: `Loading/bg_*` comes from the mod and is drawn in the handheld's layout (it has a black
   hole the handheld covers); a wider window gets the scene mirrored outward and faded to dark.
3. **Start** (`090708`): the messages panel open with the first event, the supervisor video, the ticker;
   money 75.000, score 100, 07:3x.
4. Open a service tab → pick a vehicle → buy if needed → choose crew and quantity →
   send to the meeting point or pick a target with right-click. It drives in from the map edge.
5. Events arrive with a ticker line and supervisor clip; finishing one adds its points, shows
   *COMPLETE* and a ticker line.
6. **Esc** (`090848`): centred dialog *Continue Mission*, *End Mission*, *Main Menu* over the
   game.

BFERF night start (`092049`–`092142`): time 06:03, dark. Selecting the "Singleplayer
Leitstelle" and pressing its only button, *Fahrzeuge initialisieren* (`092119`), needs no
target; the debug log line shows "Einsatzfrequenz gespeichert", then "Einsatzstop". The
Leitstelle building is an open house drawn without its roof (desks BF1, BF2, DEBUG, POL, NEF,
RTW, `092134`); selecting the "Rettungsdienst-Leitstelle" shows 11 alarm buttons.

## Command behaviour seen

- **Commands without a target run on the click** (play observation): *Fahrzeuge initialisieren*
  (`092119`) and *Fahrzeug alarmbereit machen* (`092142`, `092451`: the police car drove out of
  its garage by itself) need no click in the world. The same goes for KH's firefighter
  *get hose* in the original: the script finds the vehicle itself, the player only clicks the
  command. OpenEmery demands a target for these today (to fix: [scripts.md](scripts.md)).
- **A button drawn disabled can still be clicked** (`092527`, `092542`: *Streifenpfad 2
  benutzen* looks disabled and worked). BFERF may have its normal and disabled pictures swapped;
  OpenEmery must draw whichever picture the files say and still accept the click whenever the
  original would.
- **Default command under the pointer**: with the debug Leitstelle's *Objekt anzünden* picked,
  hovering a tree names it in the status line (`092423`). The debug Leitstelle's grid
  (`092415`, `092423`) and the HLF's (`092142`) show the original's button order to compare
  with ours.
- **The emergency doctor treats a patient inside the ambulance** (`092336`–`092409`): the
  patient (about 70% health) sits in the RTW with the paramedics and the doctor from the NEF;
  the doctor can be left in the RTW to treat.
- **Doors** (BFERF scripts, **likely**): station garage doors and gates open for a vehicle
  (`092153`, `092235`, `092251`–`092305`); the HLF's side shutters open while equipment is out
  (`092206`); the RTW's rear and side doors and the NEF's tailgate open while people get in or
  out (`092357`–`092409`).

## Other screens (not planned yet)

Noted for later, with the shots that show them:

| Screen | Content | Shots |
|---|---|---|
| Main menu | PDA, 8 buttons + Continue Game, hover descriptions | `085038`, `090658` |
| Modifications | list of mods with icon and name, author and description below, OK / Back | `092049` |
| Loading | PDA with progress bar and "Loading: Endless Game" | `090702` |
| Esc menu | Continue Mission / End Mission / Main Menu | `090848` |
| Multiplayer, join | mode Direct IP / LAN / Internet (arrows), server address or list (lock, name, players, mode, latency), Refresh, Name, Password, Join / Back | `090858`, `090904`, `090907` |
| Multiplayer, host | Public / Private server, Name, Server Name, Password, mode (Endless Game), players (4), own IP, Create / Back | `090900`, `090912` |
| Options: Game | Difficulty (greyed in a running game), Tooltips, Introduction - Vehicles, Scroll Speed, Tutorial | `090923` |
| Options: Graphics | Screen Resolution, Brightness slider, Colour Depth, Details, Particle Details, Object Shadows, Floor Shadows | `090926` |
| Options: Sound | Music, SFX, Video volume sliders | `090929` |
| Options: Multiplayer | Enter Name | `090932` |
| Saved games | Load / Save tabs; columns Name, Game Time, Date, Time; thumbnail per save; OK / Back | `090936`, `090939` |
| Quit | "Do you really want to quit?" OK / Cancel | `090951` |
