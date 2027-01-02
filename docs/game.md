# Playing OpenEmery

## macOS developer preview

On an Apple Silicon Mac running macOS 26 or later, open the DMG and drag
**OpenEmery** and optionally **OpenEmery Editor** into **Applications**.
Eject the disk image and launch each app from Applications. Choose your
own Emergency 4 or 911: First Responders installation or its `Data` folder.
The apps remember their choices separately. Allow local network access
for LAN play. The game includes the internet multiplayer helper. The **Extras** folder
holds the licences and the Mod SDK.

The preview is ad-hoc signed and has no Apple notarization. If macOS blocks
a downloaded copy, verify its source and checksum before using **Open Anyway**
in **System Settings → Privacy & Security** for that app.

## Windows developer preview

Run the x64 installer on Windows 10 or later with a Vulkan-capable graphics driver.
Setup shows the game it found. It looks for a previous choice, registered game locations, Steam and common
installation folders. **Change** or **Choose folder** picks another copy of Emergency 4 or 911: First Responders, or its
`Data` folder. Setup checks for the main menu file. It leaves the original installation untouched.

Leave **Install the editor too** checked to include the [editor](editor.md).
You can run setup again to add or remove it. From the Windows Start menu,
choose **OpenEmery** to play or **OpenEmery Editor** to edit maps and mods.
Both programs run from `%LOCALAPPDATA%\Programs\OpenEmery` and use the game
folder you chose during setup. Close them before an update; your settings and mods stay.

The multiplayer lobby supports [LAN](multiplayer.md#lan-play) and, when the installer
includes `oe-online.exe`, [internet play](multiplayer.md#internet-play).
All installed executables use the Windows GUI subsystem. The file check before
hosting or joining shows progress and can be cancelled with Escape.
Allow the game on the private network if Windows asks. Setup adds no firewall rules.
After a crash a window opens with a report ([crash-reports.md](crash-reports.md)). Errors in a mod's scripts
are listed in the Esc menu. The log is
`%APPDATA%\OpenEmery\oe-game\OpenEmery.log`; those of the last five starts are beside it. Uninstall through Windows Settings → Apps.
Preferences and the private LAN identity stay in your profile.

## Starting the game

Start `oe-game`. Select the installed Emergency 4 or 911: First Responders folder, or
its `Data` directory. You can also give the path on the command line.

```bash
./build/check/apps/oe-game/oe-game "/path/to/911 - First Responders" "/optional/path/to/a/mod"
```

The first argument takes precedence over `OE_GAME_DIR`, then the Windows preview's
installer selection, then the path remembered by the in-game picker.
The installation supplies the music, films and game data. `--legacy-ui` starts the game with the
original's menus ([menu art](legacy/ui.md), PDA and background movie) and its Esc menu instead of the
new ones. The interface in play is chosen in the settings, see [In-game interface](#in-game-interface). The menus use English labels and the US string tables. OpenEmery writes preferences
outside the installation.

## In-game interface

To launch a rescue boat, select the carrier with its loaded trailer. When the
launch command becomes available, trailer ramps appear as rings in the world
and boat icons on the minimap. Right-click inside a ring or on its icon. In
Fuchsburg, send a responder aboard before ordering the boat to move. The
carrier's launch button and ramp markers return when you recover the boat.
Only divers can leave by clicking their seat. Use **ShipAnchor** at a
landing stage to put the crew ashore.
See [launch and recovery](boat-launch.md) for the controls at the bank.

**Settings → Game → Interface** chooses the new or the original's ("Legacy") interface for all mods, and another one for the
current mod. *Automatic* there follows the mod's `mod.toml`, then the choice for all mods. The next game start uses it. When you
switch to a mod that brings its own panels, which the new interface cannot show, the menu asks once: *Switch to legacy UI* or
*Keep new UI*. The answer counts for that mod only.

Vehicle pictures, people pictures and service buttons can each be *Rendered* from the 3D models or *Original*. Rendered is the default.
What the new interface shows: [presentation.md](presentation.md#new-interface).

## Photo mode and Studio

The keys below are the defaults, see [Keys](#keys).

**Photo mode** (`F9`) holds the picture and gives you a free camera with a real lens; in single-player the game
pauses. `F` takes a photo as PNG, `Esc` leaves. What you see beside the panel is the whole photo.

**Recording** is off until you switch it on in **Settings → Studio**. While playing: `F5` saves the last minutes,
`F8` (or `Shift` + `F5`) starts and stops a recording, `Ctrl` + `F5` sets a bookmark. A red circle at the top left
shows that a recording runs. Hold `Z` with a vehicle selected
for the cinematic camera.

**Studio** in the main menu makes a film of a recording. Move the camera by dragging in the picture or with
`W` `A` `S` `D`, `Q` and `E`; the wheel or a pinch goes closer. Set a keyframe, move the playhead, move the camera
again. A value's stopwatch makes it change over time as well. You hear the world from where the camera is.

For wet roads after a storm, select a clip and open **Effect Controls → World**. Leave **Rain** at
`0`, turn on **Puddles** and drag **Road wetness** to `1`. Puddles start filling above `0.45` on
flat surfaces such as asphalt. Turn off **Puddles** to keep just the wet sheen. Both controls have
stopwatches. Before you edit wetness, the number shows the recording at the camera's focus point.
An edit applies across the scene for that clip. Reset restores the recording's local wetness.

Finished videos are in the folder `OpenEmery` of your **Videos** (macOS: **Movies**), photos in `OpenEmery` of your
**Pictures**. After an export, **Folder** opens the place and **Play** the video; photo mode has a **Folder** button
too. Recordings and films are listed in **Studio** itself. Their files are in `replays` and `films`, next to the
settings: `%APPDATA%\OpenEmery` (Windows), `~/Library/Application Support/OpenEmery` (macOS),
`~/.local/share/OpenEmery` (Linux).

**Units** in a clip's Effect Controls hides a unit or holds its blue lights on or off. **Best** quality in the export
window makes real depth of field and motion blur from many pictures a frame: about 9 minutes for 30 seconds of 1080p
on a Mac. Film grain is lost in it.

| Key | |
|---|---|
| `Space`, `J` `K` `L` | Play and pause; back a second, pause, play (again: faster) |
| `←` `→`, with `Shift` | One frame, five frames |
| `↑` `↓` | Previous, next cut or keyframe |
| `V`, `C` | Selection, razor |
| `F` | Camera keyframe |
| `G` | Curves: drag keyframes and the handles of the picked one (`Alt`: one side alone); a double click adds a keyframe |
| `B` | Lightning at the playhead |
| `1` to `9` | Switch to this camera from here on |
| `Q`, `W` (timeline clicked last) | Trim the clip up to, or from, the playhead |
| `Ctrl`/`Cmd` + `K` | Cut at the playhead |
| `S`, `/` | Snap, fit the film to the timeline |
| `Delete` | Delete what is picked |
| `Ctrl`/`Cmd` + `Z`, `S`, `M` | Undo (with `Shift`: redo), save, export |
| `` ` `` | Picture alone |

## Main menu

The picture behind the menus is the first view of the current game's or mod's free play map at night.
OpenEmery renders it itself the first time, which takes some seconds, and keeps it in the preferences
folder under `backdrops`; free play and campaign maps get their pictures the same way. Deleting the
folder is safe. A baked mod brings them along ([packaging](modding/packaging.md#pictures)), and a mod can
have its own picture or video there ([mod.toml](formats/native-mod.md)). The keyboard works everywhere: the arrows go to the neighbour on that side, Tab goes through everything in order, Enter chooses, Esc goes back. Left and right change a slider. In the settings, Page Up and Page Down switch pages.

- A mod is a folder or one baked `.oemod` file ([packaging](modding/packaging.md)) in the same
  places; its name and icon come from its `mod.toml`, or `e4mod.info` and `e4mod.dds`, either way. With both
  `<name>/` and `<name>.oemod`, the file is listed with " (packed)" after its name. A damaged
  `.oemod` is left out (the reason is printed).
- **Mods** lists the installation's `Mods` or `mods` directory. In the repository
  layout it also searches `reference/mods`. Extra paths on the command line and **Add folder**
  add entries for this run. Select one and press **Use this mod**. Loading **Original game** clears
  the active mod. Each launch of the program starts with the original game.
  **Install mod** unpacks a mod package into your own
  OpenEmery `mods` folder (not the game's installation), where it is listed on every start. A mod
  of the same name is replaced; the old copy is kept in `mods/.previous`.
- **Free play** offers Endless and Challenge on installed free play maps.
  Use **Map** to switch between `freeplay.e4m` and the Deluxe map `dfreeplay.e4m`
  when both are installed. The active mod's maps come first, with regular Freeplay
  first if the mod has both. Both menus use the same list. To start Deluxe directly:
  `oe-viewer --sim "<game>" "<mod>" "mod:Maps/dfreeplay.e4m"` (add `--challenge`
  before the folders for Challenge; omit the mod folder for the base game).
  The game opens at the map's saved camera when it looks down onto the
  terrain. Otherwise the view starts over the centre. Some mods place
  dispatchers in the opening view. For example, [Helmond](compatibility.md#brandweer-helmond-15)
  takes calls through its two operators.
  In base-game free play, select an engineer on foot and right-click the dark
  traffic light at the incident marker. The engineer needs about ten seconds
  to restore the light. If you interrupt the work, give the order again.
- **Campaign** lists missions with both a map and a script in campaign order. Each starts
  independently. On victory, **Next mission** follows campaign order. The tutorial is separate.
  Mission scripting is incomplete and there are no saved games.
  For **Montana Mod 2.5**, start **Campaign → Freeplay**. The four service
  buttons select dispatchers. Their commands appear beside the numbered groups.
  To call an engineer, click **TEC**, choose the white **Monida Pass utility
  truck** and right-click the ground. Unload the engineer, select them and
  right-click the sparking electrical box. Allow 15 seconds of uninterrupted
  work after the engineer reaches it.
- **Multiplayer** lists the games on your [local network](multiplayer.md#lan-play) and the
  [public ones on the internet](multiplayer.md#internet-play) together. An address or a private code
  goes into the field at the top. **Host a game** asks who can join: the local network, players with
  your address, everybody, or players with a code.
  Load the same mod on all machines before joining.
- Press **Esc** during play for **Continue**, **Main menu**, **Quit to desktop** or **Report a bug**, which can send a picture of the game along ([crash-reports.md](crash-reports.md#bug-reports)).
  The menu pauses single-player. Other players keep playing in a network session.
  Returning to the menu ends your session and keeps the selected mod. A host leaving ends
  the game for everyone. Without a HUD, Esc returns directly to the menu.

## Settings

**Done** saves changes; Back discards them. **Reset page** resets the page shown. Pointing at a
line explains it on the right. File names
below are relative to OpenEmery's preferences folder.

| Page | Controls |
|---|---|
| Game | Fullscreen, window size, vertical sync, game interface visibility and scale, edge scrolling, civilian traffic, player name and the [in-game interface](#in-game-interface) |
| Controls | [Keys](#keys), a primary and a secondary one for each action |
| Graphics | Quality presets and individual renderer settings, shared with the F12 Graphics panel through `graphics/graphics.toml` |
| Sound | Enable audio, master volume, effects, ambience, music, voice, interface and Doppler scale |
| Mods | Settings declared by the active mod through [OEConfig](sim.md#mod-settings), loaded by the server at game start |

**Game → Edge scrolling** controls how fast the camera pans when you hold the pointer
at a screen edge. Choose Slow, Medium (the default), Fast or Off. Corners move the view
diagonally. Hold **Shift** to scroll four times faster. The setting is local to each
player and leaves keyboard and drag controls unchanged.

### Keys

**Settings → Controls** lists the actions with their two keys. Enter or a click on a key, then the new key, sets it;
Esc cancels. Delete, Backspace or a right click clears it. A key has one action: the one that had it loses it, and the
page says which. **Reset page** brings all keys of the game or mod back.

The page starts from the key map of the game or mod in use (`Specs/keys.xml`). Only your changes are kept, in `[keys]` of
`oe-game/game.toml`, and they apply to every mod. Esc is always the menu. The mouse, the keys inside photo mode and
Studio, the developer keys (`F10` to `F12`) and keys that mods' scripts bind are not on the page; if you give an action
a key that a script uses, yours wins. `--legacy-ui` has no Controls page, but uses your keys.

Under **Graphics → Appearance**, choose [Photographic](presentation.md#photographic-shading)
for enhanced shading on any map or Classic for the original lighting.
Both work with ray tracing off. **Colour preset** lays a
[look](modding/look.md#presets) over any mod: Photorealistic calms the loud colours of old ones. Enable [custom shaders](modding/graphics.md) only for trusted mods.

Under **Graphics → Ray tracing**, GPU uses native ray queries where supported and
falls back to CPU. CPU uses fewer rays and a lower resolution. Dynamic sun shadows,
scene reflections, emergency lighting and global illumination have separate switches.
Enable both emergency lighting and global illumination for light bouncing off walls.
Ray quality sets its resolution and ray count. Tracing defaults to Off and quality
presets leave it, the style and mod shaders as they are. For busy scenes,
start with High, set MSAA samples to 1, keep SMAA High and disable screen-space
reflections. Then enable GPU ray tracing, including scene reflections. The nearest 12 eligible
vehicles get traced emergency lighting on GPU, or six on CPU.
[1080p measurements](performance.md#nighttime-ray-tracing).
See [dynamic ray tracing](presentation.md#dynamic-ray-tracing).

**F12 → View → Graphics** changes MSAA and mesh detail live.
Save there to keep the settings between sessions.
Game and Sound preferences live in `oe-game/game.toml`. Developer flags, benchmarks and
offscreen captures remain on the standalone `oe-viewer` CLI. Use **F12** in play for the
[live debug HUD](debug-hud.md). Development builds log to the console like `oe-viewer`.

## Loading screen

One of the current game's fire engines, ambulances or police cars turns in the dark while the map
loads; its blue lights come on about halfway. A mod can name the vehicles or show pictures instead
([mod.toml](formats/native-mod.md)). The map is read on a worker, so the
vehicle keeps turning; uploading to the GPU can still stop it for a moment. With
`--legacy-ui`, and in `oe-viewer`, the window stays as it was before.

The rotating vehicle keeps mounted child models even with `Instantiate` off,
as it does in play. Direct model attachments bring their lamps with them;
script switches still override their initial state. The preview excludes
detached helpers but keeps long attachments reaching back to the body.
For a screenshot, `oe-game --page loading --screenshot preview.png <game> <mod>`
uses the selected mod's loading screen.

## Session lifetime

`oe-game` owns the native window for the entire process (D-139). The menu releases its
movie worker, audio and renderer before calling `viewer::run` in the linked `oe_gameplay`
library. Gameplay can create different GPU pipelines, including a different MSAA level,
on the same window. A callback lets the front end draw the lobby with the connected client
before entering play. Each session releases its renderer, client, integrated server and
workers before the next menu starts. The standalone `oe-viewer` executable is a small
command-line entry point into the same library.

### Mission briefings

Select **Campaign**, choose an operation and press **Briefing**. The installation's
film plays before the written orders. Use **Skip**, Space or Esc to go straight to
the text. **Replay film** plays it again, **Back** returns to the list and **Start**
deploys. Missing films do not prevent deployment. The simulation starts after the
briefing, so reading the orders costs no mission time.

### Overseas deployment

In Missions 17 and 18, **Plan** opens a vehicle list before launch. Use **+** and
**−** to adjust the quantities. Prices include standard crews. Hover over the
name to see the personnel and check the remaining funds at the bottom. **Deploy**
starts the mission and issues the orders through the normal dispatch queue.
An empty list is valid. The deployment allowance also pays for later orders
from the HUD, where crews can be customised. **Back** returns to the briefing.
Reopening the planner starts a fresh list.

The planner uses the same vehicles and costs as the server. Units arrive from
the map entries after startup, so a script inspecting its squads during initial
setup cannot see the planned units yet. Aircraft loading and unloading at
deployment are not simulated.


### Mission results

When the server reports victory or failure, the campaign shows the mission's
objectives, remaining funds and any result or failure message. **Retry** or
**Replay** returns to the briefing. **Missions** goes back to the full list.
After a win the base game stores the best efficiency percentage for each
mission in the `[campaign]` section of `oe-game/game.toml`. A new launch selects
the first unfinished operation. Mods do not change these scores. All operations
remain available directly. Intervening city management and unit purchases
between missions are not implemented.
