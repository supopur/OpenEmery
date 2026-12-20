# Playing OpenEmery

Start `oe-game`. Select the installed Emergency 4 or 911: First Responders folder, or
its `Data` directory. You can also give the path on the command line.

```bash
./build/check/apps/oe-game/oe-game "/path/to/911 - First Responders" "/optional/path/to/a/mod"
```

The first argument takes precedence over `OE_GAME_DIR`, then the remembered installation.
The installation supplies the [menu art](legacy/ui.md), background movie, music and game
data. The menus use English labels and the US string tables. OpenEmery writes preferences
outside the installation.

## Main menu

- **Modifications** lists the installation's `Mods` or `mods` directory. In the repository
  layout it also searches `reference/mods`. Extra paths on the command line and **Add folder**
  add entries for this run. Select one and press **Load**. Loading **Original game** clears
  the active mod. Each launch of the program starts with the original game.
- **Free Play** offers Endless Game and Challenge on installed free play maps.
- **Campaign** lists missions with both a map and a script in campaign order. Each starts
  independently. Mission scripting is incomplete, progression is unavailable and **Saved Games**
  is disabled.
- **Multiplayer** opens the [LAN browser and lobby](multiplayer.md#lan-play). Load the same
  mod on all machines before joining.
- Press **Esc** during play for **Continue**, **Main Menu** or **Quit to Desktop**.
  The menu pauses single-player. Other players keep playing in a network session.
  Returning to the menu ends your session and keeps the selected mod. A host leaving ends
  the game for everyone. Without a HUD, Esc returns directly to the menu.

## Settings

**Apply** saves changes and **Cancel** discards the draft. **Reset page** resets the
selected tab in the draft. File names below are relative to OpenEmery's preferences folder.

| Tab | Controls |
|---|---|
| Game | Window size, fullscreen, vertical sync, HUD visibility and scale, civilian traffic and multiplayer name |
| Graphics | Quality presets and individual renderer settings, shared with the F12 Graphics panel through `graphics/graphics.toml` |
| Audio | Enable audio, master volume, effects, ambience, music, voice, interface and Doppler scale |
| Mods | Settings declared by the active mod through [OEConfig](sim.md#mod-settings), loaded by the server at game start |
| Advanced | Search by name or viewer flag, pick a mounted asset or type a target, choose whether to run the simulation and use **Apply and run** |

Game and Audio preferences live in `oe-game/game.toml`. Advanced overrides stay in memory
until cleared or the program exits. Only **Apply and run** uses them. In particular,
starting a campaign, free play or LAN game never repeats a screenshot, benchmark or input
script. **Clear overrides** keeps the selected target. Hover a control to see its CLI flag.
For example, enter `flat`, keep **Run simulation** checked, search for `squad`, enable
**Spawn test squad** and click **Apply and run**. Use **F12** for the [live debug HUD](debug-hud.md).
Logs and diagnostic output use the same files and console as `oe-viewer`.

## Session lifetime

`oe-game` owns the native window for the entire process (D-139). The menu releases its
movie worker, audio and renderer before calling `viewer::run` in the linked `oe_gameplay`
library. Gameplay can create different GPU pipelines, including a different MSAA level,
on the same window. A callback lets the front end draw the lobby with the connected client
before entering play. Each session releases its renderer, client, integrated server and
workers before the next menu starts. The standalone `oe-viewer` executable is a small
command-line entry point into the same library.
