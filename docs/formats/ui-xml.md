# UI dialogs (`UI/**/*.xml`)

The original's interface is described by XML dialogs under `Data/UI/` (`desktop.xml`,
`Game/`, `Dialogs/`); mods replace single files. Read by `codec::legacy::read_ui_dialog`
into `model::UiDialog`; laid out and drawn by `src/ui` (`ui::Panel`, `ui::Hud`).
Base game: 124 dialogs read, BFERF 125, KH 124, none fail.

Confidence: **confirmed** (checked against many files and the original's look),
**likely**, **unknown**.

## Files

- UTF-16LE with BOM, like the other XML of the game; parsed with the legacy XML reader
  (TinyXML quirks: duplicate attributes, stray text). **confirmed**
- Top element `<dialog version="1" id x y width height>`; a few files use `<page>`. Style
  sheets (`<stylesheet>` as the top element) hold only templates. **confirmed**
- Paths name a device: `base:` is the base game only, `mod:` the mod over the base game.
  Mods that change a dialog switch its paths to `mod:` (BFERF's navigator, info bar and
  minimap). Folder and file case does not matter (`def_templates.xml` is
  `DEF_Templates.xml` on disk). **confirmed**
- Coordinates are pixels of a 1024 × 768 screen. **confirmed** (the bottom bar's pictures
  add up to 1024: navigator 629 + selected unit 395)

## Templates

- `<stylesheet file="…"/>` inside a dialog loads the `<define>` elements of another file
  (which may load more). `<define id … attributes/>` anywhere in a dialog defines a
  template. **confirmed**
- `call="a;b"` applies templates in order, each overriding the one before; a template may
  call others. The element's own attributes win over all templates (e.g. a
  `textmargintop="4"` next to `call` of a template with `textmargintop="5"`). **confirmed**
- A repeated attribute: the last one counts (`navigator.xml`'s `boxNavigator` has
  `y="0" … y="200"`). **likely**: with `y="200"` the navigator's 256-high picture ends
  at the dialog's bottom (455).
- A `call` to a missing template is ignored with a warning (base files call `defFont`
  from files that do not define it). **confirmed**

## Elements

| Tag | Model kind | What |
|---|---|---|
| `box` | Box | group; children are placed relative to it |
| `staticbitmap` | Bitmap | a picture |
| `statictext`, `texttemplate` | Text | a text |
| `em3blinktext` | BlinkText | a text that can blink (`blinkcolor`) |
| `button`, `togglebutton` | Button, ToggleButton | clicked / switched |
| `em3simplebutton` | Button | a picture the game sets (the purchase panel's crew and equipment icons; only `VehicleInfo.xml` uses it) |
| `em3scrolltext` (`textwindow`, `texttemplate`, `slider`) | ScrollText | scrolling text |
| `em3vehiclelist` (`prev`, `next`, `element`) | ItemList | the vehicle list: `element` is the row template |
| `modelpreview` | ModelPreview | a 3D model |
| anything else | Style | a named look the game uses (minimap symbols such as `firedeptvehicle`) |

State children of buttons: `normal`, `highlighted`, `pressed`, `disabled`, and for toggle
buttons `true` (switched on) and `false`. A state only lists what differs. **confirmed**
for the tags, **likely** for the fallbacks OpenEmery uses (pressed → highlighted → normal;
on → pressed).

**Order.** Children are listed front to back: backgrounds come last in every dialog
(`bg`, `radarbackground`, `background`). Drawn in reverse order, picked in listed order.
**likely** (every dialog fits; nothing contradicts it)

## Attributes

| Attribute | Meaning | Confidence |
|---|---|---|
| `id` | name the game looks elements up by; not unique (`.` for tooltip-only buttons) | confirmed |
| `x`, `y`, `width`, `height` | relative to the parent; without a size, the picture's size, else the parent's | likely |
| `image` | picture path; drawn texel for pixel from the element's top left, cut at its edges, repeated over larger elements (`white4x4.dds` fills 1024 × 768) | confirmed (32 × 20 speed buttons use 32 × 32 pictures whose visible part is 32 × 21; BFERF hides buttons with `width="1" height="1"`) |
| `imagewidth`, `imageheight` | that part of the picture (texels) stretched over the element | likely (portrait: `big.dds` 128 × 128 with 110 × 95 used, element 109 × 94, `imagewidth="109" imageheight="93"`) |
| `imagecolor` | multiplies the picture: `rrggbb` or `rrggbb:aa` (hex) | confirmed |
| `text` | literal text or a text table id (`ID_…`) | confirmed |
| `font` | bitmap font path without extension: `.def` + `.dds` ([fonts.md](fonts.md)) | confirmed |
| `color`, `textcolor` | text colour, same syntax as `imagecolor` | confirmed |
| `blinkcolor` | the colour a blinking text alternates with | likely |
| `textheight` | glyph scale (always 1 in the base game) | likely |
| `texthalign` | `left`, `center`, `right` | confirmed |
| `textvalign` | `top`, `center`, `bottom`; `left` appears and is read as top | likely |
| `textmarginleft/top/right/bottom` | text inset in pixels | likely |
| `charspaceh`, `charspacev` | added glyph / line spacing in tenths of a pixel (`-60` with `arial_8_bold` whose glyph cells carry a 6-pixel shadow margin) | likely |
| `singleline` | `true`/`1`: no word wrap | likely |
| `canbepicked` | `false`: clicks go through | confirmed |
| `useclipping` | `false`: children are not cut at the element's edges (the minimap's view frame) | likely |
| `tooltip` | text table id | confirmed |
| `contentTopEdge`, `elementHeight`, `numDisplayElements` | list rows: first row's y, row height, rows shown | likely (vehicle list: 14, 61, 9 fill the 600-high window) |
| `fixedknobsize`, `enforceSelection`, `adjustToParent`, … | kept in `UiElement::extra`; meaning **unknown** | unknown |

A `button` or `togglebutton` without these centres its text (**likely**: the navigator's group
numbers in the original); other elements start at the top left.

For `image` attributes the reader also accepts `mod::` and `base::` as
spellings of `mod:` and `base:`. Dienst Speciale Interventies uses
`mod::` for several button images. The VFS path rules stay unchanged.

## The in-game HUD

Where the game puts each dialog is decided by the program, not the files (most say
`x="0" y="0"`). The table gives where the original has each one on its 1024 × 768 layout (from
the pictures) and to which screen edge OpenEmery anchors it (`ui::Hud::place`, "Scale" below):

| Dialog | Place | Confidence |
|---|---|---|
| `Game/Navigator/navigator.xml` (630 × 455) | left edge; its picture (`bg`) on the bottom edge | confirmed for the base game; BFERF leaves the picture's left part transparent (no service tabs drawn in it) |
| `Game/InfoBar/infobar.xml` (594 × 173, `x="430" y="595"`) | right of the navigator's picture, on the bottom edge; on wider windows at the right edge | confirmed at 1024 × 768 (629 + 395); wider windows: OpenEmery's choice |
| `Game/radar/radar.xml` (250 × 205) | top right | likely |
| `Game/BaseWindow/basewindow.xml` (610 × 512, `x="164"`) | top, left of the minimap (164 + 610 = 1024 − 250); OpenEmery: top centre, never under the minimap, so on 4:3 where the original has it | likely |
| `Game/VehicleBrowser/VehicleBrowser.xml` (165 × 600) | left, above the navigator, while a service tab is on | likely |
| `Game/VehicleBrowser/VehicleInfo.xml` (box `box_p` at `x="160"`, 318 × 475) | right of the vehicle list (where the list's 165 pixels end), its top at the list's top, while a unit picked in the list is shown | x confirmed by the file; the top is OpenEmery's choice (**unknown**) |
| `Game/GameSpeedWindow/GameSpeedWindow.xml` (`x="160" y="150"`) | where the file says, for a while after the game speed changed; pictures `speed0.dds` (1×, one triangle), `speed1.dds`, `speed2.dds` | position and 1×: confirmed; 2× and 4×: likely; how long it shows: unknown (OpenEmery: 3 s) |

- **Scale:** the original was made for 4:3 and stretches the whole 1024 × 768 layout to the
  window, distorting it on other shapes ([legacy/ui.md](../legacy/ui.md)). That is a fact about the
  original only. OpenEmery does not copy it (project decision, 2026-12-18): it copies which panels
  exist, their order, alignment and contents, and adapts the layout to the screen.
  - One even scale for every panel, `min(width / 1024, height / 768)` times the player's UI scale
    (`Hud::set_ui_scale`, 0.5 to 2, `oe-viewer --ui-scale`), so nothing is distorted. On 4:3 the
    panels fill the screen as the original's; on 16:10, 16:9 and 21:9 they are as high, relative
    to the screen, as on 4:3 (1920 × 1080: 1.41; 2560 × 1440: 1.88; 3440 × 1440: 1.88), and the
    room left over goes to the world view, not into wider panels.
  - Each panel anchored to its edge or corner: navigator bottom left, info bar bottom right
    (never over the navigator; on 4:3 the two meet), minimap top right, messages panel top
    centre (never under the minimap), vehicle list left above the navigator with the purchase
    panel beside it, supervisor window at the right above the info bar
    (`Hud::above_infobar`), the game-speed sign near the top left (layout 160, 150).
- **Collapsing:** each of these has `btnOpen` and `btnClose` at the same place; one shows
  at a time. The bottom panels slide down to their tab, the minimap and the messages
  panel slide up (the messages panel keeps its message line, `boxMessageTicker`, and tab).
  Arrows point where the panel will go. **likely**. Collapsed, the messages panel shows its
  message line only while a message runs, else only its tab (**confirmed** from screenshots).
  It starts collapsed; in Endless Game the first task opens it on the Tasks tab (**likely**).
- **Navigator ids:** `btnFireDept`, `btnPolice`, `btnAmbulance`, `btnTHW` (service tabs),
  `btnGroup` and `btnGroup1`–`6`, `btnSpeed0`–`3` (pause, 1×, 2×, 4×), `budget`,
  `timeofday` (`07:33`), `survivors` (casualties still in the area), `countdown` with
  `btnCountdown`/`bmpCountdownBG` (an `em3blinktext`, `color` and `blinkcolor` `ff0000`: a
  mission's countdown in red; in free play the score in white, blinking red after it changed,
  **confirmed** from screenshots), `boxCommands` with `button0`–`19` (toggle
  buttons, 5 per row) and `buttonEqu0`–`9` (equipment), all without pictures: the game
  sets command icons at run time. **confirmed** ids, **likely** roles.
- **Info bar ids:** `selection` (`selected` portrait, `selstate` 7 × 90 health bar,
  transport icons `transprtw`/`transprhc`, `contam`), `passengers` (`seat0`–`11` with
  `seatNstate` bars), `info` (a second unit: `ekg` pulse, `repair`, `selectedinfo`),
  `transports`, `infotext` (status line). **confirmed** ids, **likely** roles.
- **Minimap ids:** `radar_map` (the map picture, `emptymap.dds` until the game sets the
  map's own), `radar_map_button` (clicks), `radar_clip/radardisplay/radar_square` (the
  view frame), `radar_position1`–`3` (saved camera positions; pictures `cam1_on/ov/cl`
  and `cam1_set_on/ov/cl` once saved; tooltips: left click saves, then restores, right
  click deletes), `radar_fires`, `radar_injuries`, `radar_men`, `radar_vehicles` (layers;
  `_on/_ov/_cl` and `_cl_ov`: OpenEmery shows `_cl` while a layer is on, **likely**).
  Symbol styles: `firedeptvehicle`/`person`, `policevehicle`/`person`,
  `ambulancevehicle`/`person`, `civilprotectionvehicle`/`person`, `fire`, `injured`,
  `gangster`, `missionspot`, `tfmbspot`, `fgrbspot`, `teammatevehicle`/`person`, `border`,
  `mark`, `ping`, each with a picture, size and colour.
- **Minimap area:** `Maps/<map>.dds` (256 × 256) holds a picture of at most 210 × 150 at the top left,
  with grid, black or transparent margins. **Confirmed** by laying the streets of the base game's and
  seven mods' maps over their pictures: the map in it is **not stretched** (one scale both ways), centred in
  the picture, and free-play pictures show the whole terrain. **Likely**: pictures of smaller playable
  areas show the bounding box of the outer boundary polygon and about 800 units more on each side.
  They are made by hand ([editor manual](../legacy/editor-manual.md)), so a few are some pixels off.
  For pictures with a complete rectangle of opaque terrain between translucent grid strips,
  both HUDs use its actual edges if they match the expected fit to within one 4-pixel block.
  This accounts for slightly asymmetric margins without changing maps with ambiguous alpha.
- **Messages panel ids:** `btn1`–`btn5` (the five tabs, toggle buttons whose labels the game
  sets), `boxMessageTicker/messagetext` (the running message line), and one box per tab, all
  at (33, 48), 542 × 386: `boxQuests` (`q_button`/`q_text`/`q_buy` 0–9, 35 apart),
  `boxTipps` (an `em3scrolltext` with the `sliderInfo` knob, `scrollhandle.dds` 22 high, and
  `bmpScrollbar`), `boxScores` (`player0`–`3`), `boxObjectives` (`ob_button`, `ob_text` at
  x 20, 330 wide, `ob_score` at x 355, `ob_status` at x 420, 0–9, 20 apart, `defFont`), and
  `map_Box` (`point0`–`29`, `btnStartMission0`–`19`). **confirmed** ids, **likely** roles
  (quests, tips, scores, objectives, mission map). In free play the game names two tabs,
  `ID_STATIC_OBJECTIVES` ("Tasks") and `ID_STATIC_TIPS` ("Tips"); the others do not show.
  Tasks lists each event: start time and name (`ID_FREEPLAY_EVENT_<NAME>`, `Lang/*/events.xml`)
  at `ob_text`, the points once over at `ob_score`, the state at `ob_status` (`ID_RUNNING`
  "STILL OPEN", `ID_SOLVED` "COMPLETE", `ID_FAILED` "FAILED"), the row in basewindow.xml's
  `defRunningColorNormal` (`ffff00`), `defSolvedColorNormal` (`50ff50`) or
  `defFailedColorNormal` (`ff5050`). **confirmed** texts and colours, **likely** columns.
  OpenEmery lists the freeplay calls after the tasks (docs/sim.md "Callouts").
- **Vehicle list:** one row per unit of the open service from `Units/`
  ([units.md](units.md)); row texts `textPrice`, `textCount`, `textRemainingTime`; the
  button `btnSelect` takes the unit's `browser_on/ov/cl/dis.dds`. **likely**
- **Purchase panel (`VehicleInfo.xml`):** a click on a unit of the list opens it (play
  observation: the original shows the unit's information, price and two send buttons there).
  Ids: `btnIcon` (150 × 125; OpenEmery shows the unit's `big.dds` there),
  `v_bitmap_p` (`modelpreview`, the 3D model over it), `v_name_p` (name), `textPrice`,
  `textVehicleCounter` (how many are in play, "active"), `bntActCrewp0`–`5` (the crew it comes
  with; OpenEmery: the crew units' `icon_on.dds`), `bntPotCrewp0`–`5` (personnel it may take
  besides), `bntEquipp0`–`5` (equipment), `textCount` with `btnCountUp`/`btnCountDown` (how many
  to send), `btnOk` (send: tooltip `ID_TOOLTIP_SEND`, `send_*.dds`) and `btnTargetOk` (send to a
  target: `ID_TOOLTIP_SEND_TARGET`, `sendto_*.dds`; BFERF replaces these pictures with fully
  transparent ones, hiding the button), `btnCancel` (close), `btnInfo` (opens
  `AddInfo.xml`), `btnFreeplayBuy`/`btnFreeplaySell` with `boxFreeplay`
  (`textRemainingParkingSpace`, `budget_p_FP`, `textRemainingBudget_FP`) for free play and
  `boxMission` (`budget_p`, `textRemainingBudget`, blinking red) for missions, `textHelp`,
  `overlay` (`disable_overlay.dds`) and `bmpPauseOverlay` (the whole screen, black at half
  alpha). **confirmed** ids and pictures, **likely** roles. Not shown by OpenEmery yet: the 3D
  preview, `btnInfo`, the free play's parking spaces and buy/sell buttons (it shows
  `boxMission`'s budget lines in every game), the equipment, `overlay` and `bmpPauseOverlay`
  (whether the original pauses while the panel is open is **unknown**).
- **Score:** Endless Game's score starts at 100 and adds each task's points; where the 100
  comes from is **unknown** (no file has it), and so is how the original reckons a task's
  points (a task of `Worth` 5 gave 1,500).
- **Free play values:** start money (`StartBudget`) and the clock's start (`starttime`,
  e.g. `7:30`) from `Specs/fp_params_endless.xml`; `timeofday` shows `h:mm`. **likely**

## Open questions

- Recollection from play is of four collapsible bottom panels; the files have two tabs on
  the bottom bar (navigator: service tabs, game controls and commands in one picture;
  info bar: the selected unit). Which parts collapse separately?
- The budget's number format (OpenEmery: `75,000`), whether dead people are shown next to
  the casualties, and whether layer buttons look pressed while the layer is shown.
