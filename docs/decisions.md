# Decision log

Newest first. Each entry: decision, reason, rejected alternatives. Change a
decision by adding a new entry that supersedes the old one; don't edit history.

## D-201 — 2027-01-01 — The player's own keys are differences from the mod's key map
**Settings → Controls** gives each action a primary and a secondary key. Only actions whose keys differ from
`Specs/keys.xml` are stored (`model::KeyChoices`), for all mods together, and laid over the map when a session starts.
Our own actions (rotate, photo mode, cinematic camera, recording) are `model::Control`s like the original's, so
there is one map from keys to actions. Rejected: storing the whole map (a mod's own keys would be lost) and one
set of choices per mod (players expect their keys everywhere).
The original's `ToggleBL` (B) is read but does nothing, by the maintainer's decision: mods switch blue lights with their own commands.
The viewer's fixed debug keys (sun, shadows, water, decals, roads, fire, lighting style) and the original's `Burn` are
gone, also by the maintainer's decision: they clashed with players' and mods' keys. Their switches are in the debug HUD
(F12), and mods may bind those keys.

## D-200 — 2026-12-31 — Photo mode, replays and Studio: recorded messages, a program of its own, system video encoders
The plan is [studio-plan.md](studio-plan.md); nothing is built yet.
**Replays** store the server's messages and play them through a `net::Connection`, so a replay is drawn by the code of a multiplayer
guest. Rejected: recording commands and simulating again (scripts and floats do not repeat exactly across machines, D-007, and
seeking would mean simulating). Accepted: a new protocol version makes old replays unreadable.
**Studio** is `oe-studio`, a thin program over `oe_gameplay` that `oe-game`'s menu also opens. Rejected: a part of `oe-editor`,
which does not have the drawing of a live game. Photo mode is in the game and freezes only its own player's picture.
**Blur in rendered pictures** is the average of many draws across aperture and shutter, exact for every surface. Live pictures use one
cheap pass. D-120 (no TAA) stands: play never mixes frames.
**Video** is written by AVFoundation and Media Foundation, on Linux by an installed `ffmpeg`, and as PNG and WAV anywhere. Rejected:
shipping FFmpeg or x264 (size, builds, patents); a format without system encoders, which few sites and players take.
Recording is off by default. Project decision: no sharing of replays, no gamepads, no Studio files from mods.

## D-199 — 2026-12-31 — Painted ground stays live materials; ground under a material is not lit
**Painting.** The brush stores a weight per material on a 0.5 m grid, and the map draws the materials themselves. Not baked into one
big picture: a map of 650 m at the sharpness of a 2K material on 2 m would need a picture about 660 000 pixels wide, a coarser one is
blurred up close, and relief, puddles, highlights and later changes of the material would be lost. Baking a mod packs the weights
and each material once. Any number of materials (64 at most) can meet, without more texture slots: each lies on the one below as triangles,
whole cells joined into large opaque pieces, only soft edges blended.
**Speed.** What an opaque ground material covers is not lit any more. The scene pass draws covering materials first, topmost first,
each leaving its rank in the stencil; the terrain and lower materials are skipped there. They use slim shaders of their own
(`ground.frag`, soft edges `ground_blend.frag`). Rejected: writing depth, which would let raised paint eat objects near the ground; a
splat map in the terrain shader, whose 16 texture slots are all used and which would read several materials at every pixel.
Without a stencil format, without the depth pre-pass or with a mod's own shaders the old way is used.

## D-198 — 2026-12-31 — Editor materials: one Principled-like shader, three compressed textures, no node graph
Modders make materials in the editor: an `.oemat.toml` with maps and sliders named as in Blender. All types (Standard, Car Paint, Glass,
Foliage, Layered) are one shader with values, so that no mod brings slow shaders of its own. Pictures are converted once to at most three
block-compressed textures of the size they can show, so a 16K picture on a small object costs what a small one does.
Layers are mixed at conversion, not per pixel. Detail polygons still take plain pictures, and legacy looks do not change.
New dependencies, all built in and only used by `src/codec`: **bc7enc_rdo** (MIT or public domain; BC5 and BC7 encoder), **bcdec** (MIT or
public domain; decoder), **OpenEXRCore 3.3.9** (BSD-3) with **libdeflate** (MIT), because Poly Haven ships normal maps as DWAA-compressed EXR.
Rejected: a node graph (each graph is a shader to compile and optimise); texture arrays (all maps would need one size and format; the two
layouts already fit the 16 samplers); TinyEXR (cannot read DWAA); the C++ part of OpenEXR (brings Imath); KTX2 (our DDS reader and packs already hold BC5
and BC7); MikkTSpace tangents in the vertices (24 to 32 bytes a vertex; the shader derives them from the screen, slightly less exact).

## D-197 — 2026-12-31 — A script engine of our own runs the legacy scripts, with CINT as the fallback
When a script loads, `src/script/src/vm_compiler.cpp` turns its functions into compact typed instructions, and `vm.cpp` runs them. Names,
types and overloads are worked out once, where CINT reads the text again on every call. It is ordinary C++ in our program, so it is the
same on Windows, Linux and macOS and nothing is shipped or installed. The game's functions are called through tables that
`tools/gen_legacy_bindings.py` writes (`generated/legacy_api_vm.cpp`). Variables stay in CINT's memory, so both mix freely.
A function the compiler does not understand completely stays in CINT, with the functions that call it. When in doubt it is left
out, so mods never depend on it. KH's board reload on Windows went from 38 to 0.8 ms.
It is on in the server. The machine code of D-196 is now off by default: it is little faster and needs Clang.
Rejected: shipping a compiler (D-196); Lua or another existing machine (it would need the same compiler for CINT's dialect, and slower calls
into the game); generating machine code ourselves (not needed at this speed; it could later start from the same instructions).

## D-196 — 2026-12-31 — Legacy scripts are compiled to native code, with CINT as the fallback
KH's scripts took 20 to 37 ms in some ticks. `src/script` now translates each `.script` to C++, compiles it with the
installed Clang into a shared library in the user's cache folder and loads that. Modders and players do nothing: CINT runs the scripts
until the library is ready, and keeps every function the translator or the compiler does not take. Without a compiler, on Windows and
where GCC is the only compiler and rejects the code, everything stays in CINT, so CINT was made faster as well.
Both sides must do the same: `oe-tool script-bench` prints a fingerprint of the world and of the script log, equal with and without `--native`.
A compiler gets 1.5 GB and two minutes, then it is stopped and that input is not tried again: a wrong array size once made
three of them take 200 GB and froze the machine.
This does not change D-004 (Clang does not read `.script` files directly: the dialect is not C++) or D-009.
Rejected: CINT's own whole-function bytecode (crashes, D-022); shipping a compiler with the game (maintainer: too big, never). Players
without Clang, and all on Windows, therefore need a way that has no compiler in it: D-197, which is what the game uses now.

## D-195 — 2026-12-30 — New interface by default, the original's as a choice; unit pictures from the models
The player chooses between the new and the original's interface in the settings of `oe-game`, for all mods and for the current one. In order of
strength: the choice for this mod, `interface.use` in its `mod.toml`, the choice for all. A mod that brings panels of its own and says
nothing makes the menu ask once, because the new interface cannot show them. Mods hide parts, set colours and choose picture sources in
`mod.toml`; scripts change parts during play (`OEUI::ShowPart`, `SetGroupCount`), and what they set is part of the game state.
Pictures of vehicles and people are drawn from their models and baked into `.oemod` files; the original's drawn ones are used only on request.
Commands keep the original's icons: they have no model, and mods' icons must keep working.
Rejected: a configuration file per picture (file names are enough); own newly drawn command icons.

## D-194 — 2026-12-30 — The new in-game interface is an HTML page, the bottom bar first
The maintainer chose HTML over our menu kit for the interface that will stand beside the original's: hiding parts, colours, liveries
and a layout that adapts are what CSS does. The limit was 1 ms a frame; the bar takes 0.04 ms with 200 units selected and 0.36 ms when
everything in it changes every frame. `ui::HudPage` turns the same `HudData` into the page's rows and its clicks into the same
`HudEvents`, so the game does not know which interface is on. The other panels followed in D-195.
Rejected: our kit (`oe::ui::modern::Kit`), unless the page had been too slow; a second source of data for the page.

## D-193 — 2026-12-30 — CSS grid for mods' pages, added to RmlUi
RmlUi 6.3 has flexbox but no grid, and interfaces of panels with fixed cells need one. The layout is our own
(`src/webui/rmlui/GridFormattingContext.cpp`), compiled into RmlUi's library; `cmake/PatchRmlUi.cmake` adds the properties and
the calls to it, and stops the configuration if RmlUi's source no longer matches. Variables were in RmlUi already; only `:root`
and `html` were missing, which `html.cpp` turns into `body`. Checked against a
browser with 720 random grids: in 718 every item was within one pixel. The other two have items that span several automatic
tracks and overlap.
Rejected: `calc()` for now (a length would need two units everywhere in RmlUi); translating grids to flexboxes
(no spans, no areas); another HTML engine.

## D-192 — 2026-12-30 — The Windows installer: Inno Setup with our own window (supersedes the NSIS choice in D-140)

Inno Setup 7 installs, updates and uninstalls; `oe-setup` is the window, drawn without a GPU like `oe-bugsquasher`
([building.md](building.md#windows-installer)). It runs the setup program again silently and shows its progress.
**Why:** the installer is the first thing players see, and NSIS pages cannot look like OpenEmery's menus. Replacing files,
rolling back and uninstalling are where installers go wrong, so a proven tool does them. **Rejected:** NSIS with
custom pages (Windows controls, no scaling); an installer of our own (updates, uninstalling and antivirus trust to
maintain); restyling Inno Setup's wizard (its own layout and buttons remain); Velopack (asks no questions, so no choice of
game folder or editor).

## D-191 — 2026-12-29 — The editor's icons are SVG files in one style, drawn by LunaSVG

Every pictogram of `oe-editor` is a file in `data/engine/OpenEmery/UI/Editor`, in the style of the maintainer's own
drawings (rules in its README). LunaSVG 3.5.0 with PlutoVG (MIT) draws each once per size, at the display's
resolution, into Dear ImGui's texture. Only `apps/oe-editor/icons.cpp` includes it. **Why:** icons drawn by C++ calls had no common style
and only a programmer could change them. **Rejected:** NanoSVG (ignores the `<style>` classes that Illustrator
writes); a baked picture atlas as in D-186 (blurred at the editor's many sizes, and a step to forget); an icon font
(the same step); traffic colours on signs (they broke the set's single colour).

## D-190 — 2026-12-29 — Crash reports: a program that watches, and a window right after the crash

The game and the editor start `oe-bugsquasher`, which sleeps until they end. After a crash it saves a report and opens
its window at once ([crash-reports.md](crash-reports.md)). With the player's consent reports go to
the maintainer's own server, with limits on both ends so that one broken mod cannot flood it, through the system's `curl` or WinHTTP. **Why:** a crashed
program cannot be trusted to draw a window or allocate memory, and Windows reads a stack best from outside. The
window is drawn without a GPU because the driver may be the cause. **Rejected:** asking at the next start (players
have forgotten what they did); Crashpad or Breakpad (large builds, minidumps only, and still no window or script
stack); a hosted service (reports hold mod code); automatic updates of the game (unsigned programs that download
programs look like malware, and nobody pays for signing).

## D-189 — 2026-12-29 — Hoses: rules, per-piece values and an `OEHose` API, built for kilometres

Mods set resolution, pressure, the surge of water rushing in, and collisions in `[hose]` of `OpenEmery/rules.toml` and change them per hose and per piece from
scripts, which can also place the points or lay hoses without a holder. Everything is off by default. Work follows changes: a hose at rest costs
nothing in the simulation, on the wire or on the GPU upload, and drawing goes by parts with their own level of detail. **Why:** a large incident
has several kilometres of hose. **Rejected:** a rope simulation in the physics engine (hundreds of bodies per hose, hard to replicate, no
control for scripts); keeping the exact length while a surge straightens the hose (tight bays fold over themselves); a file of its own for hose settings (`rules.toml` already does this, with ranges and defaults); solving pressure per piece
in the water network (its nodes are pumps and splitters; the hose only reports what it loses).

## D-188 — 2026-12-29 — HTML interfaces of mods: RmlUi, FreeType and QuickJS

A mod's script opens an HTML page for a player (`OEUI::Document`, docs/modding/html-ui.md). RmlUi 6.3 (MIT) lays it
out, FreeType 2.14.3 (FTL) makes its letters and quickjs-ng 0.19.0 (MIT) runs its script. `src/webui` turns the result
into the `render::UiDrawList` the HUD uses, so no renderer changed. The server keeps the page's data as typed rows and
replicates changed rows only; a page can only show itself and send named actions, which the script on the server
checks and answers. **Why:** modders know HTML, and large interfaces such as a dispatch desk are painful with `OEUI`'s
elements, which stay for small ones. **Rejected:** the system's web view (a separate window over the game, three
different browsers, missing on many Linux systems); Chromium (150 MB and more); Ultralight (proprietary); Lua (modders
who write HTML know JavaScript); sending JSON (untyped data from clients). It does not replace the menus of D-186.

## D-187 — 2026-12-28 — `mod.toml` is read by the game, and baked mods bring their menu pictures

The editor's `mod.toml` now describes any mod to the game too: everything `e4mod.info` holds, the icon, and what the
main menu and the loading screen show (a picture, a video, or drawn by the game from a map or vehicles the mod names).
Baking runs `oe-game` or `oe-viewer` once per map and stores the pictures under `OpenEmery/Screens`. **Why:** players
waited for pictures that are the same for everybody, and mods could not have a look of their own. A legacy mod keeps
its files; `mod-export` and `oe-tool mod-toml` port them. **Rejected:** a second file for screens (two places for one
mod's properties); `oeconfig.toml` (that is what players change); rendering inside `src/bake` (it knows no GPU);
storing the turning vehicle as a video (large, and drawing it takes no waiting).

## D-186 — 2026-12-28 — oe-game's own menus and loading screen, without Dear ImGui

The menus, the lobby and the loading screen of `oe-game` have a look of their own, drawn with a small kit of ours
(`oe::ui::modern::Kit`, `src/ui`): it makes a `render::UiDrawList` like the HUD does, knows no GPU and is unit tested.
What the pages do is `MenuLogic` (`apps/oe-game/menu_logic.cpp`), shared with the original's look, which
`--legacy-ui` brings back unchanged. The interface in play is not touched, except the Esc menu (2026-12-29): the
viewer asks the front end for its picture (`viewer::GameMenu`) and lays it over the HUD.
Text is Sofia Sans (SIL OFL 1.1, three files in `data/engine/OpenEmery/UI/Fonts`): one look on every system, with
Czech and Cyrillic letters. This reverses D-092's "no font file" for the menus only; the HUD keeps the system's fonts.
Pictures behind the menus are the installed game's own maps, rendered once by a hidden run of the same program and kept
in the user's folder: nothing of the game is shipped, and a mod shows its own city without doing anything.
The loading screen is one of the game's emergency vehicles on a turntable, drawn while a worker loads the map.
**Rejected:** HTML in a web view (size, a second renderer); restyled ImGui (a debug toolkit: its layout, focus and text are
the reason the old menus feel rough); a shipped picture or video of the city (it would be original game art).

## D-185 — 2026-12-28 — Detail polygons keep their own blend mode

Refines D-031, which multiplied every detail polygon onto the ground. The mode stored per polygon
([formats/e4m.md](formats/e4m.md) "Detail polygons") now decides, and the editor can set it:

- **Blend** goes through the overlay pass as a lit picture, on the layer of replacement materials:
  above multiplied polygons, below roads and decals.
- **Detail** stays as it was (twice, mid grey changes nothing).
- **Modulate** is `Shading::Modulate`: the same pass and shader, multiplied once.
- A replacement material wins over the mode. Unknown values are drawn as Detail and kept in the file.

**Rejected:** guessing the mode from the texture's name or alpha (the map says it); drawing polygons
in the map's order (it would break the batches by texture, and the original's order is not known).

## D-184 — 2026-12-28 — OEHook: a mod is asked before the engine decides

Supersedes the rejection in D-100 of handlers at the moment of the change, for this one narrow
kind of handler; events stay as D-100 has them. A script can refuse or change six engine
decisions: damage, collapse, catching fire, arrest, attacking unprompted and a player's order
([sim.md](sim.md) "Hooks"). D-100's two objections are met by rules:

- **Half a tick is visible**, but only to read. Every command is refused in one place
  (`command_box.cpp`) except those that touch nothing the engine walks: OEData values,
  `OEEvent::Raise` (queued) and timers. Script writes that are no commands (vehicle parking,
  floor placement, camera owner, current command, map loading, navigator, video and tutorial
  state) are refused or go to a copy.
- **The tick cannot be changed under the engine's feet**, and the interpreter is never entered
  twice: what a command changes asks no hook, and a hook is skipped if a script is running.
- **Every call is on the simulation thread.** The fire and person systems update serially.
- **Failure is safe:** error, missing function or more than 100 ms gives the normal decision;
  3 failures in a row remove the hook.
- **Cost:** nothing registered is one test per decision, and no behaviour changes. Continuous
  losses and denials are remembered for a second, so a script is not called every tick.

**Rejected:** answering through OEEvent (too late); letting hooks send commands to a queue
(order and results would be unclear; `OETimer` and `OEEvent::Raise` already do this); asking
about damage a script orders (hooks would nest, and the script can decide itself); a hook for
freeplay incident attacks (they are the incident, not a unit's choice).

## D-183 — 2026-12-28 — Native setters answer, `OE::HasFeature`, units written down

Setters of `OEWater`, `OEAerial`, `OELights`, `OEPolice`, `OETags` and `OEData` return `bool`, so a
script sees a refusal. `OE::HasFeature` answers from the generated function table; `OE::ApiVersion`
goes up only on breaking changes. **Why:** a mod could not tell that an order did nothing, or
whether a build has a function. The namespace is `OE`, as the Core bundle plan names it (`OECore`
is the bundle's). The different lengths of a world unit (50, 62.5, 65, 100 to a metre) are only
documented: changing them would change play without a measurement to calibrate against.
Rejected: a hand-written feature list (goes out of date), error strings instead of `bool`.

## D-182 — 2026-12-28 — Scripts change money and the fleet, and keep values between games

`OEEconomy` reads and changes money, the fleet (owned, prices, units out of service) and ends free
play; `OEProfile` keeps int, float, bool and string values per mod in the host's preferences
folder ([sim.md](sim.md) "Economy and profile"). The simulation holds the values
(`DataScope::Profile`); only the server touches files, atomically and off the tick. The mod is the
folder of the running script's file, so a mod cannot write another's values by choosing a key.
Today's prices and rules stay until a script changes them. **Rejected:** saving in the mod's folder
(mods are read-only, and may be packs); one file for all mods (one broken write loses all); taking
the mod from the key only (collisions); file access in the simulation; save games (still open).

## D-181 — 2026-12-28 — Scripts get typed text, bound keys and minimap markers

`OEUI::TextInput` sends only the committed line, `OEInput` only the name of a bound action, and both
are checked by the server. Keys the engine uses cannot be bound without Ctrl or Alt, and a player's
own key map wins over a plain binding. **Why:** mods need names and hotkeys without ever seeing raw
keys, and a mod must not silently take the camera or group keys. Rejected: sending key events to
scripts (a key logger in multiplayer), letting a binding override game keys, and a per-player
rebinding screen (later).

## D-180 — 2026-12-28 — Mods have actions of their own, and scenes work on any object

`OEAction::Push` puts a named action in a unit's queue: walk within reach, turn, work with a clip, and tell the mod's
callback how it ended. How it ended is decided from the simulation's own record against the queue at the end of each
tick, so every way of losing a queue entry (orders, clearing, injury, removal, a mission skipping it) gives exactly one
`CANCELLED` without a hook at each of those places. Joint scenes take `on = "person"`, `"object"` or `"house"`
besides vehicles; parts to take off and places measured from a door stay vehicle-only, since only vehicles are drawn
with parts missing. **Rejected:** building the action from `Move`, `TurnTo` and `Wait` entries (the mod's action could
not be counted, named or cancelled as one); callbacks from inside the queue (a callback that changes the queue would
change it while it is being walked).

## D-179 — 2026-12-28 — Scripts place effects and lights; looks only

`OEEffect` puts smoke, steam, dust, sparks, flames and point lights at a point or on an object
([modding/openemery-api.md](modding/openemery-api.md), [sim.md](sim.md) "Script effects"). The
simulation keeps up to 256 and ends them by time or object; nothing in it reacts to them. They are
drawn by the fire's particles and lights, so the fire quality setting applies, `Off` included.
**Why:** the original's particle calls and `Game::PlayEmitter` are stubs, and mods had no way to show
smoke, sparks or a light. **Rejected:** making the stubbed calls work (their behaviour is not known);
a separate renderer or shader; flames that ignite (that is `OEFire`); tinting light colours.

## D-178 — 2026-12-28 — Areas, paths and spawners made at run time join the map's lists

`OEMap` adds to the lists the map fills, so every lookup by name works for both. Entries are never
erased, since other code keeps indices: removed ones are dead for good. A made area's terrain is a
layer over the grid and the navigation mesh, so removing it restores the ground however the map's
areas changed meanwhile. Rejected: a second set of lists (every by-name lookup twice) and
restoring a saved copy of the cells (wrong once anything else changed them).

## D-177 — 2026-12-28 — Road closures and signal control are engine state that mods command

`OETraffic` closes road graph edges for traffic, players' units or both, holds junction phases and switches lights
to all red or off (sim.md "Closures and signals"). Path traffic reuses the traffic advisor's turn-back. **Why:** mods
want police cordons and green waves, and the engine already owns routing and lights. **Rejected:** closures through
the area grid (it blocks everyone and follows cells, not streets); a second turn-back for closures; `DriveVia`
(the action queue cannot drive through a point without stopping).

## D-176 — 2026-12-28 — Scripts set how one vehicle drives (OEVehicle)

Acceleration, braking, turning radius, corner grip and the two response settings are set per vehicle
with one command and have getters, beside reads of speed, response, blocking and destination
([sim.md](sim.md) "Vehicle handling"). 0 is the default, so untouched vehicles drive as before. Values are
world units, unlike the metres per second of the legacy speed calls, and are clamped to safe ranges. The
hidden data keys `oe.response.*` keep working when the new setting was never made. **Rejected:** more data
keys (no checks, no getters of the value in effect); a turning radius under 120 (the manoeuvre search plans
nothing tighter, so the car could not be planned for as it drives); reading handling from new prototype
fields (no format of ours for that yet).

## D-175 — 2026-12-28 — `Damaged` carries what was lost, and scripts see more events and the players

One hit gives one `Damaged` with the health or energy actually lost, noted where it is taken; small continuous
damage is added up and told at most once a second; `Destroyed`, explosion, fire, shot, treatment, action and
player events are new, and `OEPlayers` reads a player list the server keeps in the simulation by command.
**Why:** the documented amount was always 0 or 1, and mods had to poll. Rejected: working the amount out after
the tick from health differences (no attacker or cause, and healing hides it) and a `Damaged` for every tick of
fire (floods the bus). Events only inform; nothing can be cancelled or changed by a handler.

## D-174 — 2026-12-28 — The simulation's rules are named numbers mods can change

The rule structs of `SimSetup` (combat and its weapons, arrests, gangsters, behaviour, hoses,
ladders, blue light driving, wounds, ground weather, vehicle bodies) get a table of dotted names
with type, unit and range (`sim/rules.hpp`), set by `OpenEmery/rules.toml` before the game and by
`cmd::SetRule` (`OERules`) while it runs. Defaults are unchanged. **Why:** the values are our own
choices or unknown in the original, and no mod could reach them. Left out: values fixed at load
(weather grid size) and values the views assume equal (arrest hold place, throw wind-up).
Rejected: a script function per value (hundreds of them), and per-unit overrides here.

## D-173 — 2026-12-28 — Roads are a network of curved segments with a cross-section; everything else is made from it

A native map stores nodes, segments and their lanes (`model::RoadNetwork`, `network/roads.toml`) and nothing derived.
`oe::roads` lays them out, and from that come the surfaces and markings, and when the game loads the map the streets,
exact traffic paths with spawns, stop lines, parking areas and junction rules (`roads::expand`). One road tool has two
modes over the same data: Simple (presets, + and - for lanes, automatic junctions) and Advanced (tables of lanes, links and
rules, for roads already painted on the ground's picture: what it draws has no surface), so switching loses nothing ([editor.md](editor.md) "Roads"). Signs are rules only; the post
is an ordinary map object. Surfaces are plain colours that a mod replaces by name ([modding/roads.md](modding/roads.md)).
A single lane can hang on one lane of another road (`RoadLaneEnd`): the road stays whole, and the link between the lanes is the
only place that says where. **Rejected:** making every slip road a junction of whole roads, which cuts and centres them.
A one-lane road traced at a low angle into (or out of) a lane in its driving direction hangs on it in the same way, since a
junction there would cut the whole road open for metres; steeper, or with more lanes, it makes a junction (2026-12-28).
**Why:** streets, paths, stop lines and paving kept by hand drift apart with the first edit.
**Rejected:** extending the generators of the legacy Street tool (independent copies, no lanes or junctions); saving what is
derived (two truths, larger merges); a second file format for Advanced; textures of our own; running the simulation for the
editor's live traffic (it needs scripts and a loaded game; `roads::Preview` is a light stand-in by the same rules).
Legacy maps keep their streets and paths and behave as before; **Convert streets** is the mapper's choice.

## D-172 — 2026-12-28 — Signal lights use the mods' light maps by default
Supersedes D-084 for lamps outside the head and standard groups. Blue, blinker, brake, special
and traffic lamps light the surfaces under their radiation quads with the mod's light maps, and
legacy lamps cast no other computed light (presentation.md "Signal lights"). **Why:** legacy
vehicles are authored with these light maps as their only light effect, and replacing them lost
the modder's work. Rejected: the original's screen multiply (invisible on a dark road) and adding
a fixed ground brightness to it (a flat haze). Headlights keep their own setting. The computed
look stays as "Signal lights: New".

## D-171 — 2026-12-27 — Crashes and rescues are mod scripts; the engine offers the building blocks

The engine gives vehicles rigid bodies (`OEPhysics`), dents and thrown parts (`OEDamage`), people held inside
(`OETrapped`), several people working in step (`OEScene`, `OpenEmery/scenes.toml`) and questions about streets and
clear ground (`OEQuery`), and says what happened (`VehicleImpact`, `VehicleAtRest`, `SceneEvent`). Who crashes, who
is hurt or trapped, when a door is jammed and what the crew does are scripts
([modding/openemery-api.md](modding/openemery-api.md)). `Scripts/OpenEmery/*.script` run on every map, so a mod needs no map
script for this. Nothing changes for a mod that uses none of it: the original shears and placed wrecks work as before.
**Rejected:** crash rules in the engine (the first version; every mod wants others); a swap to a wreck model at the blow
(it changes the car's colour and shape, and fits no dent); crashes of ordinary traffic (they would change the old mods).

## D-170 — 2026-12-27 — A map's models have a memory budget; what matters least from the camera is dropped

`MapStream` keeps the prototypes that look largest from the camera (size over distance), as many as
`--model-budget` holds (default a quarter of the computer's memory, at least 2 GB), and loads and drops the others as the
camera moves ([presentation.md](presentation.md) "Model streaming"). A map that fits, which is every mod we have, loads completely and
draws the same picture as before. With the simulation or in the editor, vehicles, persons, named and burnable objects always stay.
**Rejected:** a fixed ring around the camera (a tower far away matters more than a bin nearby, and no radius fits both a
village and a city); dropping instances instead of parking them (everything that holds an instance id would have to follow).
Mesh memory in the renderer can now be given back: a range allocator per shared buffer, used again four frames later.

## D-168 — 2026-12-27 — Map heights take a coarser step when the original's range is too small

The original's 16-bit code (`height_scale` 16) ends at 41 m. The writer now takes the finest of five scales that
holds all of a map's heights, up to 1065 m ([formats/native-map.md](formats/native-map.md)). Maps in the usual range are
written as before. **Rejected:** 32-bit heights (larger files, not needed for 2 cm steps); a scale chosen by the map maker
(one more thing to get wrong). Older versions of the engine refuse a tall map with an error.

## D-167 — 2026-12-27 — Far views draw pictures of objects, coarser ground and less detail in crowds

An 8x map seen as a whole held more triangles than the screen has pixels. Ground, paving and decals now
have levels of detail, small objects are five quads with pictures of themselves, and views of more than
10,000 instances raise the pixel limits ([presentation.md](presentation.md) "Mesh detail and map overview").
The light grid takes larger cells when the lamps in view span more than one period, where lamps of far
parts of the map used to share cells and drop out. Shader packs that include the lighting code
stay right on maps of the usual size; for larger ones they should be rebuilt. The editor uploads ground like the game and gives a chunk
an editable buffer only when it is first edited. **Rejected:** hiding the distance in fog (people look at
whole maps, in the editor above all); merging far objects into one mesh per region (memory, and any
moved or burnt object would rebuild it); a lower render scale when zoomed out (visible everywhere).

## D-166 — 2026-12-27 — Large texture levels are read when they are needed, not kept

The loader kept every level of every texture in memory, although the GPU holds only the levels the
picture needs. Now levels up to 256 px stay and the larger ones are read again on a loader thread when
the renderer asks ([presentation.md](presentation.md) "Texture streaming"). Block-compressed levels in a
`.oemod` are used straight from the mapped file and never copied. Free play of BFERF peaks at 5.9 to
7.0 GB instead of 9.7. **Rejected:** keeping compressed copies in memory (encoding costs more than the
load saves); smaller textures by default (visible).

## D-165 — 2026-12-27 — Maps of any size in whole terrain chunks, culled by a grid

A native map may have more (or fewer) than 16 × 16 terrain chunks, goal 8 times the usual area.
Instances lie in a sparse grid of 2048-unit cells, so culling and shadows skip whole regions; this also
halves the culling time of today's maps ([performance.md](performance.md) "Large maps"). **Rejected:** a
quadtree (more pointers, no gain at this density); loading and unloading objects around the camera (the
server needs all of them, and textures are what takes the memory).

## D-164 — 2026-12-27 — A mod in one `.oemod` file, tables in binary

`oe-tool mod-bake` writes a whole mod into one mapped file with GPU-ready textures, prepared meshes and
levels of detail, preprocessed scripts and the multiplayer digests; `mod-export` writes an editable
folder ([modding/packaging.md](modding/packaging.md)). Baked TOML is stored as an exact binary tree,
because parsing the text was slower than reading the legacy files. Files nothing refers to are left out
and reported. **Rejected:** zip (entries are not page-aligned, so nothing can be used in place);
compiled scripts as machine code (CINT has no portable compiled form).

## D-163 — 2026-12-27 — A baked mod keeps the legacy file names

In a `.oemod` a converted `.e4m`, `.e4p`, `.v3o` or model texture keeps its name; the codec for that
name accepts the baked content by its magic. Scripts, maps, prototypes, listings, mount order and
the multiplayer content check then work unchanged. **Rejected:** new names (`.oemap`, `.oeproto`,
`.oemesh`, `.dds`) with fallback lookups: many places ask for the legacy name, and a base-game or
lower-mod file of that name would shadow the converted one. See [formats/baked.md](formats/baked.md).

## D-162 — 2026-12-27 — A computed sky in a small map, open to mods in `look.toml`

The background was one colour. The sky is now computed (air, sun, moon, stars, marched clouds) into a map
that is renewed a strip per frame, shown behind the scene and mirrored by wet ground, water, glass and paint
([presentation.md](presentation.md) "Sky"). Mods, maps, weather and scripts set it through a `[sky]` group of
`look.toml` ([modding/look.md](modding/look.md)) and can bring panoramas. Its brightness and hours follow
the map's time gradient, so old mods need nothing. It costs about 0.3 ms on High on a GTX 1070.

- **By default the classic style keeps its light** (`sky.light` 0); the photographic one takes 0.6 of the
  sky's colour.
- **Shadows do not follow the sun:** the shadow cache is static (D-016), so the sun keeps the map's azimuth.
- **Rejected:** shipping HDRIs as the standard sky (one hour and weather each, 6 MB a piece, horizons with
  foreign buildings; they stay possible for mods); marching clouds per screen pixel (many times the cost, and
  reflections would need it again); a cube map (six passes, half of it under the ground); `.exr` (a new
  dependency for what `.hdr` does).
- The mod shader interface is version 4: the surface shaders have a sky map at sampler 12, water at 9.

## D-161 — 2026-12-27 — A camera-like photographic look and colour presets for players

**Decision.** The photographic style gets a new display curve and a brighter engine look with filled
shadows, less haze and less sharpening. Three new look settings do what old mods need: `light.natural`
(less colour cast in the map's time-of-day light), `grade.calm` and `grade.foliage`. Players choose a
colour preset over any mod ([modding/look.md](modding/look.md#presets)); it is a look file, off by default,
and wins over the mod's files, since the player chose it. The style also gets surface shaders of its own
without ray tracing and material maps: 41 to 97 fps at High on a GTX 1070
([performance.md](performance.md) "Scene style and colour presets").

**Rejected.** Presets as lookup-table images: they cannot change sun, sky or exposure, which is most of the
difference, and nobody can review them. The three settings cost a few instructions in the tone pass
instead. Presets under the mod's files: on a mod with its own look, choosing one would seem to do nothing.

## D-160 — 2026-12-27 — Wet ground is not a mirror, and detailed rain has no splash crowns

**Decision.** Wet roads and puddles reflect less and more roughly: lower reflectance, a Fresnel term that
roughness dampens, images smeared along the line of sight, small waves on puddles
([presentation.md](presentation.md) "Reflections"). With detailed rain the splash crowns of D-159 are gone:
the rings alone show the drops, and the two did not blend. The simple look keeps its splashes.

**Rejected.** Crowns only at High: the same clash there. More trace samples in place of the smear: the
trace is the expensive pass, the smear is seven reads on wet pixels only.

## D-159 — 2026-12-27 — Detailed rain on High and Ultra

**Decision.** Low and Medium keep the cheap rain. High and Ultra get a second look
([presentation.md](presentation.md) "Weather", "Detailed rain"): thin streaks of drops of every size, lit
by all lamps through the light grid; splash crowns with droplets drawn in the fragment shader; rings that
bend what puddles mirror; a drifting veil of rain. Still stateless, no particles stored. It costs 0.9 ms
at High and 1.3 ms at Ultra on a GTX 1070 ([performance.md](performance.md) "Rain and snow").
The ring texture replaces the ripple flipbook on every tier.

**Rejected.** Splash sprites from a texture: they repeat, and up close they are blurred. A height map from above to
place the splashes: one more pass over the town, and moving vehicles would need it every frame; the search
along the scene's distance already finds roofs and vehicles.

## D-158 — 2026-12-27 — Shade less: a light grid on the ground, a dry shader, targets with their own memory

**Decision.** Second round on BFERF ([performance.md](performance.md) "BFERF: the renderer's costs"):
- Surfaces find their lights in a grid of 2 m ground cells instead of screen tiles. Mod shaders that read
  the light lists need rebuilding (mod interface 3).
- The scene shader has a variant without ground weather, used while it is dry; shaders pass `spirv-opt`,
  a new tool for whoever changes shaders.
- Six detail levels, edge collapses for solid surfaces, merged and cache-ordered vertices, all on the
  loader threads.
- SDL's Vulkan driver gives each render target of 1 MiB and more its own allocation and says so to the
  driver. NVIDIA compresses only those; without it clears, resolves and bandwidth cost 2.3 ms a frame.
- SMAA's second pass runs only on edge pixels (a depth mask).
- The game raises its limit of open files: NVIDIA's Linux driver holds over 1,200 for a large map, and at
  the usual limit of 1,024 a window died with "out of device memory".
- Legacy vehicles have two headlights at their lamps, with a shape of their own
  ([presentation.md](presentation.md) "Headlights and surface lighting").

**Rejected.** Small objects skipping the depth pre-pass, and a separate shader path for the common shadow
case: measured, no gain. Coarser distant models at High: 0.3 ms for 1.5 times the threshold, not worth
the risk of visible switching.

## D-157 — 2026-12-26 — Draw less: foliage in the pre-pass, detail per instance, render scale

**Decision.** From measurements of BFERF freeplay on a GTX 1070 (28 fps at High,
[performance.md](performance.md) "BFERF: the renderer's costs"):
- Alpha-tested materials whose texture has no holes are drawn as opaque. The others are tested in the
  depth pre-pass and shaded with an equal-depth test.
- Mesh detail is chosen per instance, with five levels and a rule of its own for foliage, instead of
  two levels by the largest instance of a batch. Skinned models have levels too.
- Objects under 1 to 4 px are not drawn. Animation out of view or tiny is skipped or slowed. Both are
  presentation only; the simulation does not know.
- The static sun shadow cache is D16.
- A render scale with a spatial upscaler, 0.75 on Low.
- The fetched SDL is patched (`cmake/PatchSdl.cmake`): its Vulkan driver searched a list of all textures of
  the frame at every texture change, 15 % of the game's processor time. The patch stops the
  configuration if a new SDL release no longer fits. A system SDL is used unpatched.

**Rejected.** Temporal upscaling (DLSS, FSR 2 and later, XeSS): they mix earlier frames into the picture,
against D-120, and need motion vectors nobody writes yet. GPU-driven culling and mesh shaders: SDL_GPU
has no mesh shaders and no indirect count, and drawing calls are no longer what the time goes to.
Merging corners across texture seams, bones or loose car panels: cheaper, but it visibly broke cars.

## D-156 — 2026-12-25 — Looks: light and colour as data, per mod and map
Mods set light and colour in `OpenEmery/look.toml` and `<map>.look.toml`, layered setting by setting,
with times of day and weather. The engine's own look is a file of the same kind, for the
photographic style, so classic without a mod's file keeps the original picture. Data needs no
trust and works on every GPU; mod shaders (D-155) stay for what data cannot say. One parameter list
drives the reader, blending and editing panel. Auto exposure comes from the time-of-day light, not
from the screen: no pumping, no readback, repeatable screenshots. Haze and cloud shadows are in the
tone-mapping pass, leaving the scene shaders alone; mod shader interface is now 2. Added by project
decision. Rejected: settings only in the player's graphics options; values hard-coded in shaders.
See [modding/look.md](modding/look.md).

## D-155 — 2026-12-25 — Mod shaders: structural checks, whole mods, per-mod trust

A mod's shader packs ([formats/oes.md](formats/oes.md)) are checked against the engine's own
programs by reflecting the SPIR-V: resources, block layouts, outputs, capabilities. A mod is
used whole or not at all, each mod is trusted on its own, and every refusal is shown. A mod
cannot take the game down with a bad file: what the driver rejects falls back to the engine's
program. We ruled out a hand-written resource-count check (it let changed layouts through), a
hash of the engine's sources as the version (any comment change would break every mod) and
spirv-cross at run time to build Metal from the SPIR-V (a large dependency; the price is that
the Metal source is only checked for what it binds). A generic mod uniform block was ruled out:
several stages already use all four SDL_GPU uniform buffers, so only tone mapping has one.

## D-154 — 2026-12-25 — Native triangle queries for local map lighting

Use Metal acceleration structures and Vulkan 1.2 with KHR acceleration structures
and ray queries. A worker thread owns a separate device and passes a small
lighting texture to SDL_GPU. This avoids depending on private SDL handles or
replacing the raster renderer. The cost is a second device on Vulkan, geometry
uploads, readback and some lighting latency. A CPU BVH implements the same
`render::RayBackend` interface at reduced resolution. Tracing is opt-in. We ruled
out a vendor-specific SDK to keep AMD and NVIDIA on one path, and a Direct3D 12
backend because SDL draws with Vulkan on Windows.

Meshes have cached bottom-level structures and each update builds a top level of
instances. Flattening the scene into one triangle soup per update was rejected:
it forced triangle budgets that dropped geometry and rebuilt everything. The
tracing logic lives in `src/render` so that it is tested without a GPU. Ground
ambient occlusion uses the same rays; the separate height-field compute bake was
removed (it treated bridges as solid, missed walls and never updated).

Vulkan-Headers 1.3.296 (Khronos, Apache-2.0 or MIT) supplies declarations on
non-Apple builds. Prefer the system package, otherwise fetch the pinned archive.
`OE_RAY_TRACING=OFF` builds without it. The Vulkan library is loaded at run time
so the ray backend can fail alone.
See [map lighting](presentation.md#dynamic-ray-tracing).

## D-153 — 2026-12-24 — What the original knows by name is data, not code

Some behaviour of the original depends on names its executable holds and no file of the game says:
the pontoon of a laid bridge, the evacuation aircraft's capacity, mission 1's collapsing church,
dispatch sirens, person types told by prototype names. These were string literals in C++.
- **One file.** `data/engine/OpenEmery/compat.toml` holds them (`model::CompatRules`,
  docs/sim.md "Compatibility rules"). No mod, mission, object or prototype name belongs in C++.
- **Built in.** CMake writes the file into the program, so a dedicated server, the tools and the
  tests need no engine data folder and no install step.
- **Mods lie over it key by key**, so a mod can add one list without copying the rest.
- **Rejected:** fields on the legacy codec's output (the codec then knows prototype names);
  replacing the whole file per mod (every mod would freeze a copy of our defaults); reading it
  only from the engine data folder (a server without the folder would silently lose behaviour).

## D-152 — 2026-12-24 — Vehicle routes are planned as they are driven

Ordinary drive orders got stuck, were refused or wandered. The road search and the hybrid A* stay;
what changed is that a plan now holds only what the driver can do, and that it is asked about the
right place (docs/sim.md "Vehicles: leaving the road"):
- **Same bodies.** 32 headings counted from the vehicle's own, a heading at every planned point,
  and one box per vehicle or person shared by the planner and the collision check (`mover_box`).
- **Right street.** Start and target belong to the street that can be driven to, not the nearest
  one, which is often behind a wall (`access`, `GroundFlood`). Links between streets are as wide as
  the narrower one.
- **Moving over first.** What stands at the kerb is passed within the lane; a manoeuvre is planned
  only when that does not do.
- **An end.** After 15 s standing a player's vehicle may take another street, once per order; after
  60 s against something that will not move its move order ends. It used to stand there for good.

Measured with the new `oe-sim trip-check`, 536 orders on three maps without traffic: 502 arrive
instead of 431, none stay stuck (33 did), 6 are refused (52 were).
**Rejected.** Smaller search budgets (25,000 to 30,000 poses): faster, but 14 of 179 trips fewer
arrived; the search was made cheaper instead. Taking another street at the first jam: cars circled
the map.

## D-151 — 2026-12-23 — Every game gets a fresh random seed

Missions came in the same order every game: the mods' `<Seed value="0"/>` fell back to
`SimSetup::seed` 1, and the scripts' `Math::rand()` and `rand()` started at 1 too. The server now
picks one seed per game (`ServerOptions::random_seed`, else `OE_SEED`, else the mod's non-zero
`<Seed>`, else `std::random_device`) for the director, the spawners and both script generators,
and notes it in the log. `SimSetup` keeps the default 1, so tests of the simulation repeat.
Reading `Seed 0` as "random" is an inference from how the original plays.

## D-150 — 2026-12-23 — Restore stuck NPC vehicle recovery and deletion

Amends D-148 and D-149. Restores the two stuck-vehicle safeguards removed in D-148:
- **Stuck NPC deletion (`retire_traffic`)**: untouched spawned traffic vehicles and
  placed unnamed NPC vehicles following a map path are removed after 30 s without
  progress (plus any signal wait), unless held by a police roadblock
  (`stopped_by_roadblock`).
- **Gridlock pass-through (`ghost_time`)**: an NPC vehicle jammed for 20 s behind
  another driving vehicle (not parked, chasing, or a pursuit trail) passes through
  that one vehicle for 3 s (up to 10 s while overlapping), unless held by a roadblock.
  Players' vehicles keep to the D-149 setting.
**Why.** Without NPC stuck deletion and gridlock pass-through, jammed NPC traffic
could deadlock indefinitely. This gives up D-148's rule that a timer never clears
a queue, and D-149's solid queues for traffic; police roadblocks still hold.

## D-149 — 2026-12-22 — Unstuck player vehicles is a setting; failed traffic is removed

Amends D-148. The host chooses "Unstuck Vehicles" (Options, Game tab; on by
default, `oe-viewer --no-unstuck`): a player's vehicle jammed for 15 s drives
through vehicles and people until it is clear, never through walls or water.
Traffic cars are removed when their path fails, or when a building, prop or
water has held them for 30 s. Behind vehicles and people they still wait.
**Why.** Both were project decisions taken after D-148. Rejected: passing through
for everyone (queues must stay solid).

## D-148 — 2026-12-22 — Persistent traffic and vehicle collisions

Supersedes the vehicle timeout in D-024, distant vehicle flow in D-117 and
pass-through recovery. An obstruction should hold traffic
until it can move safely. Vehicles drive and check collisions every tick.
The cost of distant driving increases, but a camera move or a timer can no
longer clear a queue. A successful map exit still retires spawned traffic.

Police stops, redirects and [traffic advisors](modding/vehicle-lights.md#traffic-advisors)
use the existing server orders and light commands. Legacy special lights
indicate road closure. Native groups add directional advice. The simulation
can therefore direct traffic even on a headless server with no light renderer.

## D-147 — 2026-12-21 — Hybrid street and terrain navigation

Keep street A* on RoadGraph and the Stanley lane controller. Detour supplies
terrain corridors for off-road driving. Hybrid A* checks vehicle size, turns,
reverse and live obstacles because the point path alone can cut a corner
too tightly. Placement checks the same polygon coverage at the requested
heading. This avoids baking a separate mesh for each vehicle size.

Recast tiles span 64 × 64 cells of 16 world units (1,024 per side), plus a
four-cell build border for consistent erosion. The private helpers in
`nav_mesh.cpp` rotate world (x, y, z) to (x, z, −y) and back, preserving
handedness and units. NavGrid retains bridge heights, traffic closures,
road coverage and fallback queries. See [Navigation](sim.md#navigation).

## D-146 — 2026-12-21 — Recast and Detour for the navigation mesh

Build only Recast and Detour from the pinned Recast Navigation v1.6.0 archive
(zlib license) as a private static dependency of `oe_sim`. Building from source
keeps Detour's 64-bit polygon references and virtual query filters consistent
between the library and its callers. A system package could use a different ABI.
The mesh will serve walkers, off-road corridors and placement. Street routing
and lane tracking stay with the road graph and Stanley controller.

## D-145 — 2026-12-21 — Vehicles plan their lane locally and track it

Land vehicles on routes of their own plan the next stretch of their lane every 0.15 s
(`vehicle_local.cpp`, docs/sim.md "Vehicles: local driving"): footprints along the lane,
shifted sideways by a few candidate amounts and ramped in, are tested against the walk
grid, buildings, props and standing vehicles (in chases moving ones too, predicted at
constant speed) with a touching margin and a 30-unit soft margin; the cheapest shift
wins and its free way caps the speed. They steer with a Stanley controller on the front
axle, take curves at √(grip × radius) (450, chases 900), slide a little past a grazed
corner within what the wheels allow, and settle deadlocks by priority (the second gives
way and waits). Passing through vehicles stays only as a last resort after 20 s (player
phasing after 15 s), never in a chase.

Why: play observation showed getaway cars that could not drive straight and crashed
into the kerb, traffic that ignored other vehicles, vehicles stuck on a corner by a
couple of units, and the ghost-through after 6 s as the way jams cleared. Pure pursuit
on a point ahead overshot and weaved; nothing looked at the space beside the lane, so a
corner poking into the road stopped a car dead. `oe-sim drive-check` measured, on KH's
free-play map (two seeds of 8 chases): getaway time off the road 10–13% → 3–6%, weaves
more than halved; police average speed 120–143 → 303–385 units/s.

Rejected: a full search (hybrid A* or a lattice) every few ticks for every vehicle, too
costly for hundreds of vehicles and jerky when the answer changes; a velocity-obstacle
method (ORCA), which needs every vehicle to take part and ignores lanes and kerbs;
growing the collision clearance, which would make vehicles stick on corners more, not
less; keeping pure pursuit with a shorter look-ahead, which weaves more at speed.

## D-144 — 2026-12-20 — Compose virtual paths before ASCII case folding

Use the same pinned utf8proc 2.11.3 (MIT, with Unicode data notices) on all
platforms to normalize valid UTF-8 paths to NFC. Keep the disk spelling for
reads and preserve undecoded archive bytes. Normalizing only the multiplayer
digest could admit a client whose asset lookups still fail. Platform-specific
APIs would make the Unicode tables depend on the operating system version.
NFC keeps distinct names such as H₂O and H2O separate. Reject a mount when
two physical spellings would collapse to the same virtual name through NFC.
Protocol 38 already transmits the desired fingerprint for composed names.

## D-143 — 2026-12-20 — Internet sessions from the game menu

Let `oe-game` run the adjacent `oe-online` as a child for a directory query or the
lifetime of an internet session. SDL pipes carry bounded tab-separated UTF-8 fields,
including the ephemeral local bridge key. The game keeps the password, window,
data checks, chat and pre-load roster. Launching the standalone viewer from the
menu would lose the shared window and duplicate session setup. A started public
game registers as unlisted under its existing ID so reconnects can find the host
without offering closed seats to new players. No directory upgrade is required.

## D-142 — 2026-12-20 — Freeze multiplayer seats before map loading

LAN and internet viewers use the same [lobby](multiplayer.md#lan-play). The host
confirms the roster before anybody loads the map. Carry the original connections
through loading and assign seats by authenticated guest identity in lobby order.
Wait for every game client before releasing tick zero. Joining in load order
would let disk speed decide who controls a mod's per-player objects.

Use the existing owner policy in viewer multiplayer. FUBMP uses the standard
purchase panel and scripted vehicle commands to allocate stations. Keep this
logic in the mod. A separate engine station picker would bypass mod restrictions
and miss the hidden dispatch vehicles and their control groups.

## D-141 — 2026-12-20 — Internet launcher and paired relay

[Internet play](../online/README.md) uses an optional Go launcher and service. Pion
WebRTC v4 (MIT) provides reliable ordered data channels and ICE. Its STUN package
handles address discovery. Go's standard TLS library protects the directory connection.
Use x/time/rate for forwarding limits and x/term for hidden password and invite input.
The Go module and checksums pin the dependencies. Go is needed only for internet builds.
The launcher starts the same viewer on Windows, macOS and Linux by design. Only the Linux
viewer has been exercised with it so far.

Keep WebRTC outside the game process to reuse the existing game TLS authentication,
replication, reconnect and backpressure. This avoids adding an ICE, DTLS and SCTP stack
to every C++ build. The cost is a child process and a loopback copy. A protected pair
of outbound directory connections can carry the encrypted game stream on TCP when
UDP fails. Prefer this over a TURN allocation service for the pilot because the relay
can only connect two accepted sockets, has one TCP port and needs no target address
or public relay port range. TCP head-of-line blocking, relay limits and reliance on
the directory for new introductions are trade-offs. Revisit TURN if measurements warrant it.

## D-140 — 2026-12-20 — Per-user Windows developer preview

Use [NSIS 3](https://nsis.sourceforge.io/) as an optional build tool for the
[Windows installer](building.md#windows-developer-preview). Its custom page can
check an existing game installation before writing files. The installer stores
that selection per user. The **OpenEmery** Start menu shortcut opens
`oe-game.exe` directly. The optional **OpenEmery Editor** is selected by default,
has its own shortcut to `oe-editor.exe` and reads the same game folder.
The integrated server in the game process supports LAN
play. A separate launcher and a Windows service would duplicate those roles.

The x64 Release build links the pinned libraries and MSVC runtime statically.
The installer lists individual payload files so a development tool, personal
log, mod or original game file cannot slip in from a build directory. It leaves
firewall decisions to the player. There is no custom game icon in this preview.

## D-139 — 2026-12-20 — One window for menus, lobby and play

[`oe-game`](game.md) owns the player-facing flow and lends its native window to the
gameplay session. Both it and the standalone developer CLI `oe-viewer` link `oe_gameplay`.
A second process would need a handoff for input, window state and errors. A permanent
renderer would couple the menus to session resources and graphics choices such as MSAA.
The menu and game therefore create successive renderers on the same window. No game
assets are bundled. Menu resources come from the installed base game at run time.

This moves D-138's LAN controls out of the debug HUD. The front end draws a lobby through
a session callback after connection and content checks. The integrated server owns the
roster and gates the first tick on readiness and host approval. A local pause on each
client would let their start times diverge and allow premature orders. Direct CLI hosts
retain immediate start for development.

## D-138 — 2026-12-20 — Direct LAN play in the viewer

The [first multiplayer phase](multiplayer.md#lan-play) keeps the authoritative integrated
server and the existing ordered byte protocol. Use binary WebSockets over TLS on one TCP
port so manual IP connections can traverse TCP-only tunnels. A worker handles socket I/O.
Client-consumption acknowledgements let the server resynchronize a slow guest without
delaying other players. Player identity comes from mutual TLS, with local first-use host
pins or an explicit fingerprint. Display names alone cannot protect returning players' data.

- Boost.Beast and Asio (Boost Software License, fetched Boost 1.90.0) provide bounded
  WebSocket messages, TLS integration, asynchronous sockets and timeouts. Avoid hand-written
  framing and platform socket loops. Defer the larger WebRTC stack to internet play.
- Use system OpenSSL 3 or fetched LibreSSL 4.4.1 for TLS, local certificates and SHA-256.
  No shared installation secret or central certificate service is needed.
- Mattias Jansson's public-domain mdns.h handles DNS-SD packets and multicast sockets.
  This keeps discovery independent of an installed Bonjour or Avahi daemon. Multicast
  can be disabled or blocked, so direct entry works independently.

## D-137 — 2026-12-18 — Videos: pl_mpeg for the stream and the pictures, minimp3 for the sound; the supervisor window on the client
Every `.mpg` of the base game and the target mods is an MPEG-1 system stream ([formats/mpeg.md](formats/mpeg.md)).
- **Dependencies.** pl_mpeg (MIT, one C header, D-002) demultiplexes and decodes the video. Its sound decoder
  knows only Layer II, and 11 of BFERF's clips carry **Layer III**; minimp3 (CC0, one C header, Layers I, II
  and III) decodes all sound from pl_mpeg's demultiplexed packets, so there is one sound path. Both are
  pinned to a commit (neither has releases), compiled as C in a library of their own without our warning
  flags, and wrapped in `codec/video` (not `codec/legacy`: MPEG is not the original's format), which gives
  errors for bad files.
- **Threads.** `MpegPlayer` reads, opens and decodes on a worker thread, a few pictures ahead into buffers
  made when the clip opens; the frame loop takes the picture due at its clock. The sound is a
  `model::SoundStream` read by the audio engine's streaming thread, started in the same frame as the
  picture clock. The renderer gained streamed textures (`create_stream_texture`, `update_stream_texture`:
  a persistent transfer buffer per texture, mapped with cycling, copied at the start of the next frame).
- **The supervisor window is the client's** (D-093): the server sends only the clip's name, as a
  `TextMessage` of a new kind `Supervisor` (protocol 26), from the free-play director (`SupervisorStart`,
  `SupervisorFinish`), `Mission::PlayComment`, `AddObjectivePlayComment` and `OEUI::ShowSupervisor`. Each
  view finds the file in its own data and plays it; the queue (wait or cut off, how many wait) is a view
  setting, since the original's is not known.
- **Pictures** (an OpenEmery extension added by project decision): a picture file in place of a video,
  shown for a duration the message carries.
Rejected: FFmpeg (large, LGPL, far more than MPEG-1 needs); pl_mpeg's own Layer II decoder plus minimp3 for
Layer III only (two sound paths for one kind of file); decoding on the render thread (a 720 × 416 intro
picture costs milliseconds); a new snapshot field for the clip queue (the message list already carries
numbered one-shot texts to every client, and a view that joins late need not replay old clips).

## D-136 — 2026-12-17 — Combat looks and sound: marks and bursts on the fire's particle system, events and blood replicated, the original's shot sounds first
The police work needs shooting to be seen and heard. Everything is on the client (D-093), from what the server
replicates:
- **Replication (protocol 20).** `Snapshot::recent_combat_events`: the last 128 `ShotFired`, `FistHit`,
  `PersonInjured` and `PersonDied` events, numbered with the fire events' counter, as a keyed list, so a view shows
  each once whatever its frame rate. `Snapshot::blood`: `{id, bleeding, puddle}` of every person that bleeds or has a
  puddle, keyed by id (the puddle flag was only in `Details` of a selected object before). `ShotFired::hit_zone`
  (0 none, 1 head, 2 torso, 3 arms, 4 legs; bit 0x80 `kHitZoneStopped`: a vest stopped it) and
  `PersonState::bleeding` are the shared contract with the simulation's damage work, which fills them.
- **Drawing.** No decal pass: a new particle kind, `Mark`, projects a texture layer along a normal onto what the
  scene's distance target shows, as the fire's scorch marks already did. Pools, drops, bullet holes and cracked
  glass are one emitter each in fixed, bounded arrays (oldest fades out); spurts, sparks, dust, flashes, smoke and
  tracers are short stateless bursts under a particle budget. All of it goes into the fire's one particle draw.
  Counts and switches are `GraphicsSettings::combat`, per tier.
- **Sound.** Positional voices; far shots low-passed and late by the speed of sound; an echo of two later, duller
  copies where houses stand close (counted from the replicated object table, no geometry). Files: a mod's file at
  the engine path `OpenEmery/Sounds/Combat/`, then the original's (`Shot01.wav`, `Shot02.wav`,
  `Glasbreak01.wav`, `fistfight01/02.wav`), then the engine data folder, then a synthesized stand-in. The original's
  come before the engine's so a mod that replaced `Shot01.wav` (BFERF, KH) sounds as it did; no CC0 recordings are
  added yet (maintainers approve each, D-123).
Rejected: a deferred decal pass or decal meshes (a new pass, pipeline and buffers for a few hundred small marks);
sending blood marks from the server (looks only, each client places its own); per-frame `Snapshot::events` for shots
(only one tick's events: a client running slower than the server would miss shots); a reverb send on the mixer for
echoes (the mixer has none; two voices are cheaper and enough for gunshots).

## D-135 — 2026-12-17 — Combat and police animation: event counters in the snapshot, upper-body layering, the led person drawn in the officer's hands
Play observation: fighting, arresting, leading and shooting did not animate. What the viewer needs is in
`ObjectState::pose` (protocol 20); the clip choice stays on the client (`render::PersonAnimator`).
- **Counters, not events, for one-shot clips.** Shots fired, blows struck, hits taken, things thrown and
  animation switches are per-person counters (one byte each, wrapping) in the snapshot. A client that skips a
  snapshot still sees every change, a new client plays nothing old, and nothing extra goes over the wire while
  nobody fights (the pose is one more delta field). Rejected: replicating `ShotFired`/`FistHit` events (clients
  join late and states are played out a few ticks behind, D-125); timing from the action alone (the sim's shot
  is not at the action's start).
- **Upper-body layering by rotation of `spine_2`.** While moving and aiming, the legs come from the walk clip
  and the `spine_2` subtree from the aim or shot clip, its root turned to the target. Cheap: one extra clip
  sample and a few matrix products per layered person, on kept scratch arrays. Rejected: per-bone weights and
  additive clips (the original has no additive clips; full blending costs more and the masks need authoring).
- **The led person is drawn in the officer's hands** (38 ahead, from the `arrest` clip's grip) by the viewer,
  from the officer's interpolated transform; the simulation's place is unchanged here because the arrest logic
  is another session's. Rejected: drawing it at the simulation's place (40 ahead, 45 to the side: beside the
  officer, the reported bug).
- **Rifle aiming kneels**, because the original's only rifle aim and shot clips are kneeling.

## D-134 — 2026-12-17 — Gangsters act on their behaviour; crowds and the active shooter are engine features
The goal was gangsters that fight by themselves, demonstrations and riots as in the
original, and an active shooter for KH. Research of the base missions and KH (legacy/behaviour.md
"Gangsters") decided how far the engine goes; docs/sim.md "Gangsters and crowds" has the rules.
- **Attacking behaviours act, civilian-like ones wait.** ATTACKALL, ATTACKSQUAD(_SMART), the
  guards, FISTFIGHT, THROWSTONES and THROWMOLOTOV look for a target they can see every 0.5 s and
  push the existing violence actions; CIVILARMED and CIVILUNARMED do nothing by themselves,
  because missions 6, 10, 15 and 18 and KH's demonstrations rely on that (the brief asked for
  CIVILUNARMED to flee by itself; the scripts already make it flee, and an engine flight would
  break KH's standing demonstrators). Only gangsters whose behaviour a script or the engine set
  act: behaviour 0 is ATTACKALL and map-placed gangsters must not open fire before their mission
  script runs.
- **Server-only state.** Memory, crowds and shooters live in `Simulation::npc()`, not in
  `PersonState`, so the replicated protocol is unchanged; one new game command, `cmd::SetCrowd`,
  and three `BehaviourSetting` values carry every change.
- **Crowds are small parts** (members, leader, mood, recruiting, riot kind, brawl, disperse) that
  scripts and the free play director combine, not one "demonstration" object: KH's `FOXDemo`
  keeps its own flow and can move to them step by step.
- **Active shooter:** shoots police close by, else bystanders, else police; walks on to find
  more; outnumbered (3 police in sight) it surrenders if told to, else runs from the police and
  holds that cover for 45 s. The free play's `EFPRunningAmok` uses it. Rejected: barricading in a
  house (houses are not entered by the sim's people yet), a fixed script per shooter.
- **Rejected:** making the behaviours depend on `EnableAutoTarget` (the missions never call it
  for gangsters that are meant to fight); putting crowd state into `PersonState`.

## D-133 — 2026-12-17 — Arrests take time and can be resisted; fist fights are fought back; a player's Move keeps shooting and spraying
Project goal: arrests as in the original, working fist fights, and moving units that do not stop
shooting or extinguishing.
- **The arrest** is a timed action: walk up, face, take hold for the length of the `arrest` clip (1.0 s), then
  lead. The led person stands where the officer's hands are in the clip (38 straight ahead, measured), not the
  old guess (40 ahead, 45 left), which put it beside the officer. The phases are in the snapshot
  (`ObjectState::struggle`, `partner`) so the views pick clips without guessing.
- **Resisting is opt-in per person** (`OEPolice::SetArrestResistance`, `SetArrestOutcome`, `GiveUp`): shove,
  fight or flee, rolled at each try with the chance halved each time. The original's arrests always succeed and
  the base game and BFERF set no resistance, so they play unchanged. The legacy `fight` flag of
  `PushActionArrest`, which the base game sets for every gangster, does not make anyone resist
  (`ArrestRules::fight_flag_resists`, off): turning it on would change the base game. KH opts in.
- **Fist fights** were one-sided (the target stood still and lost 40 of 1000 health a hit, about 20 s with
  nothing to see, and nothing started one). Now the one hit fights back (gangsters and the squad, unless a
  player's busy unit), others cower, and anyone not of the squad gives up below half its health. Off with
  `ArrestRules::legacy()`.
- **Move keeps the action** (`SimSetup::move_keeps_action`, on): a player's Move takes a running Shoot,
  Extinguish or Cool out of the queue into `Mover::sustained`; it goes on while the unit walks (at 60% speed)
  until its target is gone, out of reach or sight, or another order or Stop comes. Only player orders do it
  (the bridge marks the moves of the unit a player's command runs on), so scripts' own moves behave as before
  and no command script changes. A hose holder still stops at the hose's end; the water goes on from there only
  if the fire is in reach. Off: every move cancels, as the original.
- Script events through the OEEvent bus: `ArrestStarted`, `Arrested`, `ArrestResisted`, `ArrestFailed`,
  `GaveUp`. Protocol 20.
Rejected: making the legacy `fight` flag start a fight (changes the base game's gangster arrests); a second
action queue for upper-body actions (every action and script that reads the queue would need to know it; one
kept action is enough for Shoot and water); keeping the action for scripts' moves too (KH's and BFERF's own
follow moves would then keep shooting where the original stops); a random resistance for every gangster by
default (the original never resists).

## D-132 — 2026-12-17 — Gunfights: sight range, hit zones, cover, vests and bleeding
Gunfights did not work under the ballistic rules of D-081: low map objects (plazas, kerbs) and the
full footprint circles of houses stopped shots that should pass, one `Shoot` order fired one shot,
targets were picked through walls, and Shot resistance was never applied. What is built now
([sim.md](sim.md#violence)):
- **Range is line of sight** within 20000 units; a script's `SetShootRange` stays an upper bound.
  One ray (plus a few terrain samples) per shooter and target, kept for the 0.25 s scan.
- **Weapons** (pistol, rifle, getaway car's rifle, gangster pistol) each have an effective range
  beyond which the aim spread grows, a power factor, an accuracy bonus and vest piercing.
- **One order fights to the end**: `Shoot` fires at its interval until the person is down (a
  vehicle or object gets a burst of 3). The legacy rules still fire once per action.
- **Hit zones** from the ray's height (head, torso, arms, legs; lying = torso) set damage and
  bleeding; `ShotFired::hit_zone` is a contract with the client.
- **Cover**: houses, vehicles and big objects stop a shot (vehicles lose fire energy); small
  objects let it through weakened and take damage. Vehicles were thin cover at first; a
  project decision made cars stop bullets (2026-12-17); `CombatRules::vehicle_pass` above 0 brings
  that back for a mod.
- **Vests** (`OEPolice::SetVest`, prototype `OEVest`, or a squad police prototype with Shot
  resistance of 100 or more) protect the torso; **Shot resistance** scales damage by
  `100 / (100 + resistance)`.
- **Bleeding** (`PersonState::bleeding`, replicated) drains health, then life; treatment stops it;
  the blood puddle is set when a person goes down from a shot or bleeding.
- `CombatRules::legacy()` keeps the original's instant, always-hitting single shots without zones
  or bleeding.
All numbers are OpenEmery's choices. The original's resistance formula is unknown: the corpus uses
only 0, 100, 9999 and 999999 (the last as "invulnerable"), which the formula keeps meaningful.
Rejected: a fixed engagement range per weapon (shooters fired through houses or stood idle with
the target in plain view); a ray per tick per shooter for sight (cost; the scan interval is enough);
treating vehicles as hard cover (cars do not stop rounds; officers behind them still benefit
from the weakened power); applying the Shot resistance on top of the vest it stands for (double
protection); per-bullet objects flying for several ticks (as D-081).

## D-131 — 2026-12-17 — Target highlight: the server names a picked command's targets, the client tints them blue
A project decision: while the player has picked a command that wants a target, everything it could be
used on pulses blue. The original shows only the cursor over one object at a time; this is our addition, for the
base game's commands and so for every mod, since the scripts decide.
- **The server decides** (D-093): `RequestTargets` (protocol 17) carries the selection, the command and where the
  view looks; the server runs the command's `CheckTarget` (after `SetValidTargets`, as a click does) for the 256
  objects nearest the view's centre within the radius (at most 12000 units) and the first 4 selected units, and
  answers with `Targets`. The client never guesses from types: only the script knows that Treat wants a hurt
  person. Commands that turn highlighting off (`SetHighlightingEnabled(false)`, ground commands) show none; the
  callers themselves are left out (the selection marks them).
- **Cost is bounded by asking little:** only while a command is picked; at once on a new command or selection,
  again when the view moved by a quarter of its radius (at most four times a second) and otherwise twice a
  second; one request out at a time. Expected, not measured: well under 1 ms of server time a request for a
  command that takes persons, at most about 30 ms for a command every object accepts (256 × 4 script calls).
- **Drawing:** the targets' instances once more, last in the scene pass, with the scene's own vertex shaders (the
  same depth) and a small fragment shader that blends towards blue, stronger at the silhouette, 1.5 pulses a
  second, divided by the exposure so it reads by day and at night. Its own pipeline and shader file: no change to
  `mesh_fragment.glsl` (other work touches it), no full-screen pass, nothing drawn while no command is picked.
- **Switch:** `render::GraphicsSettings::target_highlight` (`on`, `strength`), on at every tier. It sits with the
  graphics settings because they are the player's saved client settings; there is no separate interface file.
Rejected: a per-instance flag in the mesh shader (`GpuInstance` is full at 64 bytes, and the shader is shared
with other work); a stencil outline (a second pass over the screen, and outlines of houses are noisy); asking the
server every frame or for the whole map (hundreds of script calls a frame); evaluating `CheckTarget` on the
client (CINT allows one host per process, and the scripts' state is the server's).

## D-130 — 2026-12-17 — Sun shadows: a cheaper dynamic layer (lower resolution, occupancy grid, size cuts, staggered levels at Low)
Measured on the reference laptop (integrated GPU, Metal) (`--measure-graphics`, KH freeplay, Ultra, 1280×720, rain): sun shadows at High
cost about 2.1 ms of a 14.7 ms frame, with 450 to 570 shadow draws, nearly all of them the dynamic layer
(the static cache is idle in a steady view). D-016's design stays (cache plus dynamic layer, same windows);
what changed is how much the dynamic layer is paid for:
- **The dynamic layer has its own resolution**: High 1024² (the cache 2048²), Low 512² (1024²). The shader
  reads it by the window's 0..1 coordinates, so no sampling code depended on the size; the layer is
  filtered with 4 taps and its depth bias is scaled by the texel ratio. On a tile GPU each pass stores
  its whole texture, so this is a quarter of the store traffic and fill.
- **An occupancy grid** (16 × 16 bits per level, 256 bytes of uniforms) lets the shader skip the dynamic
  layer where no moving caster's shadow can be. The CPU fills it from the casters' bounding spheres
  (their light-space disc is exact along the light).
- **Small moving casters are skipped**: under 1.2 px (High) or 2.5 px and 1.5 m (Low). People get no
  shadow at Low.
- **Low redraws a level every 2nd frame** (levels staggered, state kept in `SunShadows`, no texture
  cycling when a level is kept). High keeps every frame: a car's shadow trailing it by a frame
  at 60 fps is 13 px at the game's zoom and would flicker.
- **Low ignores alpha tests of moving casters** (one draw per mesh), High does not. The static cache keeps
  alpha tests at every quality (a tree's shadow must look like a tree).
- Small things: `ceil_log2` by `frexp` in the CPU's level search, and one mask comparison replacing four
  tile lookups in the shader when the whole window is ready.
- `OE_SHADOW_TUNE` overrides these fields for one run, so each can be measured alone. The numbers are
  expected savings until measured; they are written in [shadows.md](shadows.md) and [performance.md](performance.md).
Rejected: a 16-bit cache (halves the cache's traffic, but acne at coarse levels and the whole-map depth range
could not be judged without looking); a screen-space shadow mask (the real fix for sampling cost, but it
belongs to `lighting.glsl` and the frame's pass order, not to this change); skipping a level whose casters did
not move (animation does not change an instance's transform, so a hash would miss people).

## D-129 — 2026-12-17 — Cheaper reflections: no pyramid, a short jittered march, quarter-size trace, the weight at full size
`--measure-graphics` (KH freeplay, Ultra, 1280 x 720, rain, wet) put the first version of D-128 at 2.35
to 2.8 ms of a 17.5 ms frame (bloom: 0.7 to 1.0 ms), and the project decision was to optimise hard, with
dirty hacks allowed. Changes, all in `ssr_*`, `gpu_ssr.*` and `render/ssr.*`:
- **The Hi-Z pyramid and its five passes are gone.** The trace samples the resolved distance target
  directly (nearest), comparing the ray's depth with `distance / ray length` (the length is a square
  root of two squares, the view axes being orthogonal). The march is 10 to 24 steps of at least three
  frame pixels, started at a per-pixel gradient noise, with a 3-step binary refine at the first
  crossing and a thickness that grows with the depth and the step. It misses thin things and can hit
  the back of a thick one; the first version missed nothing it could see, and cost five times more.
- **Quarter-size trace at Low and Medium** (frame / 4: 320 x 180 at 720p), half size on High.
- **The Fresnel weight moved to the composite**, computed at full size from the surface's own target
  values; the trace returns only colour. That keeps edges sharp at a quarter-size trace (the colour
  bleeding across an edge is a reflection colour, not a surface) and removes the weight from the
  history. Where nothing reflects the trace writes the sky colour, never black, so upsampling cannot
  darken a neighbour.
- **The history (jittered pixel, blur, reprojection) is High only**; Low and Medium take the block's
  middle pixel and have no resolve pass: two passes in all (the trace and the composite).
- **An early out:** a pixel's first fetch is its reflectance; nothing else is fetched where it is 0.
- **Not done:** a tile list or stencil of reflecting pixels (on a wet map most of the ground reflects, so
  it would skip little), reusing last frame's colour for the hit (a history of the shown picture, D-120).
Kept from D-128: the `reflect` target, the surfaces that write it, the composite's blend, the sky on a
miss, the debug mode.

## D-128 — 2026-12-17 — Screen-space reflections: a reflection target written by the scene pass, a Hi-Z of the resolved distance, a history for the reflection buffer only (graphics plan stage 5)
Reflections ([presentation.md](presentation.md) "Reflections") are screen-space reflections on wet
ground and puddles, water, glass and car paint, between the scene pass and the bloom. The renderer is
forward and multisampled, so the decisions are about what the pass can read:
- **Per-pixel inputs: a third colour target in the scene pass, `reflect` (RGBA8, MSAA-resolved like the
  HDR colour and the distance target).** `rg`: the shading normal, octahedral, in the world; `b`: the
  reflectance at normal incidence F0 (0 = does not reflect; the pass adds the Fresnel term); `a`:
  roughness. The mesh shaders (opaque, alpha-tested, water) write it where they shade; the depth
  pre-pass, overlays and details mask it (write mask 0, as they do for the distance target); it is
  cleared to 0, so anything that does not write it does not reflect. The scene pass already has a
  second target (`dist`, the distance from the eye, R16F, written the same way), so this is one more
  of the same kind, not a new mechanism. The per-surface settings (wet ground, water, glass, car
  paint) are applied where it is written, so the pass itself does not know surface kinds.
- **Depth: the resolved `dist` target, not the multisampled depth buffer** (which is not stored: the
  pass uses `DONT_CARE`). The first pyramid level turns distance into depth along the camera's
  forward axis and takes the minimum of the block it covers. A distance resolve averages the samples
  of an edge pixel; that only matters at silhouettes, and the fog already lives with it. Water must
  write its own distance (`water.frag` does, replacing the distance target) so that a reflection starts at
  the water, not at the bed under it.
- **The `reflect` target always exists, also at Off.** A pipeline whose fragment shader writes a target it
  does not have is a portability risk (D3D12 and Metal validate it; Vulkan does not), and shader variants
  per quality would double the pipelines. The cost is 4 bytes per sample of the scene pass; the surfaces
  write F0 0 while the pass is off. **Glass and car paint are guessed in the shader** (very dark and not
  facing up; any other vehicle-or-prop surface), because the loaded materials carry no such flag; a
  loader-set `Material` flag would be exact and is the open follow-up.
- **Hi-Z as one texture per level (R16F, up to five), not one mip chain.** Rendering into one mip
  while sampling the one above it of the same texture is a hazard SDL_GPU does not promise to handle,
  and `tools/compile_shaders.py` does not do compute shaders with textures. The trace binds the five
  levels as five samplers and picks one with a `switch`. The pass is fragment-only, so it needs
  nothing the other post passes do not.
- **Trace at half the frame, one pixel of each 2 x 2 block per frame** (a quarter of the frame on
  Low, the same rule with 4 x 4). The jitter picks a different pixel each frame, so the history
  fills the block in four frames. The ray is walked in screen space as a line in (uv, 1 / depth),
  cell by cell through the pyramid, with a thickness of a few units plus a share of the depth.
- **A miss is the sky colour (the frame's clear colour), never black**, and the reflection is mixed
  in as `scene * (1 - w) + reflection * w` with `w` the Fresnel weight: the analytic reflections the
  mesh shaders already put in the lit colour (lamp streaks, the shine of reflective materials) are
  what is left of `scene * (1 - w)`, so the fallback to "today's" look is built in. Hits fade
  towards the frame's edges and the end of the ray into the sky colour.
- **History for the reflection buffer only (no TAA, D-120).** The resolve blurs the new trace a
  little and mixes it with last frame's resolved buffer, found by projecting the pixel's world
  position with last frame's camera; it rejects off-screen history, history of surfaces that moved
  more than a few texels, and history outside the colour range of the 3 x 3 around. The shown
  picture, tone mapping and SMAA never see an earlier frame.
- **Where the pass sits:** after the particles (so a fire is in the scene it reflects), before the
  fog and the bloom (so a bright reflection blooms). It reflects what is in the frame, particles
  included; the particles then lie over the reflection they themselves are in. Not exact, cheap.
- **Not supported:** orthographic cameras (the editor's side views: the pass does nothing), reflecting
  things off screen (sky colour instead), rough reflections of a cone (roughness only weakens the weight
  and, with the blur, softens it).
- **Debug mode, `--ssr-depth-only`:** without the target, normals are rebuilt from the distance and
  every up-facing surface counts as wet ground by the frame's wetness, to look at the trace before the
  mesh shaders write the target. Off by default.
Rejected: SSR in the mesh shaders against last frame's colour (a history of the shown picture, which
D-120 rules out, and it traces per fragment); a G-buffer pre-pass with normals (a third geometry
pass for one effect); reconstructing normals from depth only (cannot tell a puddle from dry road or
water from ground, and costs four fetches per pixel); a compute Hi-Z into mips (above); a cube-map
probe for the fallback (bounce light, stage 6); TAA-style jitter of the whole image (D-120).
## D-127 — 2026-12-17 — Sharper map floors: BC1 encoder (stb_dxt), `oe-tool floor-import`, a native floor folder beside a legacy `.eft`
A 16384 × 16384 ground picture was made for KH's `freeplay` map (the area of `Maps/map.eft`,
which holds 8192 × 8192 as 16 × 16 BC1 tiles of 512 pixels). The viewer decoded every tile to RGBA so
that the GPU built mip levels: 16384² that way is about 1.4 GB of GPU memory (the 8192² `.eft` already
takes about 360 MB), too much for the reference laptop with its 16 GB of unified memory.
- **Encoder: `stb_dxt` (public domain), from the stb release we already pin** (`oe::stb`, commit
  2186693; `cmake/Dependencies.cmake` also requires `stb_dxt.h` of a system stb). No new dependency,
  no new download or hash. `codec/image/bc1.hpp` `encode_bc1` wraps it: whole mip chain, high quality
  (two refinement steps) by default. It keeps no state, so tiles encode in parallel.
- **Mips are made by us, in linear light** (colours to linear, mean of 2 × 2, back to sRGB; a table
  for the way back), which is what the GPU computes for an sRGB texture, so a far view is not
  darker than a near one. `--mip-filter srgb` averages the 8-bit values. Level 0 is the picture's own
  pixels, never a round trip.
- **Format:** the native floor (`floor.toml` + `tile_NNN.dds`, native-map.md) already took any BC1 DDS,
  with mips as the DDS header says; only the docs said "no mipmaps". It can now be a folder on its
  own (`write_floor`, `read_floor`). A tile with `mip_levels > 1` goes to the GPU as it is
  (`SdlGpuRenderer::upload_texture` already uploaded the levels of a texture); a tile without (the
  legacy `.eft`) takes the old path, decoded so the GPU builds the levels. No change in `src/drivers`.
- **`oe-tool floor-import`** cuts a square picture (side a multiple of 16, north up) into 16 × 16
  tiles, tile `k` from block row `k / 16`, column `k % 16`, `chunk_tiles[k] = k` (the orientation of
  e4m.md), encodes one tile per thread and writes each as soon as it is done. The decoded picture is
  the one big thing in memory (about 1 GB at 16384², about twice that while a JPEG is decoded: stb has
  no scanline decoding).
- **A legacy map picks it up without touching the `.e4m`:** the loader looks for
  `<.eft path without .eft>.floor/floor.toml` (`mod:Maps/map.eft` → `mod:Maps/map.floor/`) and uses
  that instead of the `.eft`: `AssetLoader::floor_texture` (viewer and editor), the editor's
  conversion on save and `oe-tool map-import`, all through `codec::native::read_floor_beside`. A
  broken folder is a warning and the `.eft` is used. Code outside the loaders sees a
  `model::TerrainTexture`, as before.
- **GPU memory for KH's floor:** before 8192² RGBA with mips, about 360 MB; after 16384² BC1 with
  mips, about 170 MB, with four times the pixels.
- **Rejected:** changing the `.eft` codec (fixed at 512 px by the original); rgbcx / bc7enc_rdo (better
  BC1 quality, but a new dependency to pin and a hash to keep, for a one-off tool: the encoder is behind
  one function, swap it if the stb result is not good enough); a BC7 floor (twice the memory, and the
  ground picture in question has no alpha); decoding to RGBA and letting the GPU build the mips (the 1.4 GB
  above); one 16384² texture instead of 256 tiles (the terrain draws one chunk at a time, and a tile
  is a streaming unit later); mips built from the whole picture instead of per tile (the same for
  tiles of a power of two, and it would need the whole picture's levels in memory).
## D-125 — 2026-12-17 — The client plays states out on the server's tick timeline, a few ticks behind
Single-player units moved for about a second and then stood for about a second. The client drew by the
time a state *arrived* (`alpha` = time since the newest arrival over one period, clamped to 1, between
the last two states), so every irregularity of the server was a visible freeze or skip, and the server
loop made up for a late tick with a burst of ticks (up to five periods) that bunched the arrivals
([multiplayer.md](multiplayer.md) "Smooth movement").
- **Decision:** `GameClient` keeps the states of the last 12 ticks and runs a clock in server ticks
  at the server's pace, following (newest tick + time since its arrival - playout delay) by speeding up
  or slowing down by at most half, jumping only when 8 ticks off. The delay is 2 ticks, grown up to 6
  (and at most 0.35 s) by the lateness of states measured from the server's send times. With no newer
  state it extrapolates half a tick (`alpha` up to 1.5), then holds. `View` has `newest` beside
  `previous` / `latest`. The server loop **does not catch up with bursts** any more: the schedule never
  lags more than a quarter period behind, so an overloaded loop is slow but even. Both sides measure
  themselves (`LoopStats`, `GameClient::TimelineStats`), shown by `OE_VIEWER_VERBOSE` and the Sim / Net
  debug panel.
- **Cost:** the picture is about 100 ms behind the simulation (what is not interpolated follows it, the
  player's own selection uses `newest`); memory for 12 snapshots; game time is lost, not made up, when a
  tick runs late.
- **Rejected:** a longer fixed delay (input lag for everyone, still no answer to a pause longer than it);
  extrapolating by velocity for long (vehicles stopping at lights would overshoot); interpolating by
  arrival time with smoothing (the arrival times are the thing that is uneven); running ticks on the
  viewer's frame (breaks the server/client split, D-093); a bigger thread pool for the tick (the tick is
  one thread's work; the pauses are in what runs in it, which the new measurements name).

## D-124 — 2026-12-17 — Snowflake shapes from a procedural atlas; culled, thinned, strip-drawn precipitation (graphics stage 4)
The goal was real snowflake shapes instead of round dots and a faster precipitation pass. A
reference sheet of macro photographs of snowflakes was shown as a look to aim for; **we ship none of it**
(source and licence unknown, and it is not used as data).
- **Decision:** the shapes are our own, made by `tools/gen_snowflakes.py` from random parameters with a
  fixed seed: six-fold symmetric dendrites, ferns, stars, plates with hollow windows, sectored plates
  (hexagon core, tapering arms, side branches at 60 degrees, branches of branches). 64 flakes of 32 x 32 pixels,
  one byte each, written as a generated array `src/render/src/snowflake_atlas.cpp` (65,536 bytes) like the
  SMAA tables, with an FNV-1a checksum that `tests/render/test_snowflakes.cpp` pins and checks beside the
  half-turn symmetry, the empty border and the variety. R8 texture, linear filter, one fetch.
- **When:** a flake uses the shape only when its true size covers at least 5 pixels across; smaller ones stay the
  soft dot (the shader picks per flake). The look stays the diffuse, capped, non-glowing one (D-120 notes).
- **Optimisation:** the CPU culls the cells against the view frustum and the fade, thins far cells smoothly,
  and gives the draw exactly the visible particles as instances (a cell list in the uniform block, a binary
  search in the vertex shader); quads are four-vertex strips; the scene-distance test moved from the
  fragment to the vertex shader, so the fragment shader reads at most the atlas and has no loop. Per frame:
  one uniform block per kind, no allocation, no buffer upload.
- **Amended 2026-12-17 (heavy snow):** the first version was too sparse (a few dozen dots, no shapes).
  Flakes are 2.5 to 6 cm aggregates (radius 0.6 to 1.4 of 1.4 units), the near fade 1.5 m to 3 m, and
  `max_particles` became a **density**: 65536 is one flake a cubic metre at snow 1 (rain a quarter of that),
  so heavy snow at Ultra puts about 3000 to 6000 flakes on a 1280 x 720 frame (a third at Low). The cells
  shrank to 8 m (13 x 13 grid, 24 m tall, 169 at most in the list) to cull and thin finer; snow is thinned by
  `(10 m / distance)^2` (never under 0.04), rain by `45 m / distance` (never under 0.3). Tiers 24576 /
  40960 / 49152 / 65536 with density 0.9 / 0.9 / 1 / 1.
- **Rejected:** shipping or tracing the photographs (licence); a 3D snowflake mesh (cost, and invisible at a
  few pixels); a fragment-shader flake drawn from a formula (a loop per pixel); mipmaps for the atlas
  (a flake is drawn at 5 to 12 pixels from 32, and cells would bleed).

## D-123 — 2026-12-17 — Engine data folder `data/engine`, below the base game; thunder is the first thing in it (graphics stage 3, storm)
OpenEmery needs a few files the original game does not have (CC0 thunder recordings first, D-120).
They live in the repository in **`data/engine/`**, laid out like a game folder
(`data/engine/OpenEmery/Sounds/Weather/thunder_near_01.ogg` ...). Decisions:
- **Looked up second.** A lookup of an engine path asks the game's VFS (base game and mods) first and
  `data/engine` only if it has no such file, so **a mod replaces any engine file by putting a file at the
  same path**. The engine folder is *not* a mount of that VFS: mounting it first would make it the
  `base:` device (the first mount) and shift the "mod 1" numbering that tools use. Code that reads
  engine data holds a second `Vfs` of its own (`audio::load_thunder_sounds` takes both).
- **Found from the build.** The viewer gets the folder from `OE_ENGINE_DATA_DIR` (the source tree's
  `data/engine`, set by CMake) or the `OE_ENGINE_DATA` environment variable. Installing and packaging
  (copying it beside the executable) comes with the first release; the lookup is one function
  (`engine_data_dir()` in the viewer) to change then. (2026-12-24: the DMG and the installer now copy it
  as `engine` beside the program, which `engine_data_dir()` tries before the source tree.)
- **Licence rule.** Only CC0 or public domain files, each listed with source and licence in
  `data/engine/SOURCES.md`; maintainers approve every file before it is added. No audio file is
  committed yet: without them thunder is silent and the log says so once.
- **Fixed paths.** `audio::kThunderPaths`: three `near` (bolt under about 1.5 km: crack and roll) and
  three `far` (rumble). Any may be missing; a mod may bring a `.wav` of the same name. This is also the
  pattern for later engine sounds (rain loops, ...): `OpenEmery/Sounds/<group>/<name>`.
Rejected: embedding the recordings in the executable (hundreds of KB per file, and no way for a mod to
replace them without a second path scheme); mounting `data/engine` as the lowest mount of the game's VFS
(see above); a download at first run (network at start-up, and a missing file would stop the game).

## D-122 — 2026-12-17 — SMAA 1x: our own GLSL port of the reference, its lookup textures embedded (graphics plan stage 1)
SMAA 1x (Jimenez et al., [iryoku/smaa](https://github.com/iryoku/smaa), MIT) runs after the scene's
MSAA resolve and tone mapping, before the game interface and the debug HUD, as three full-screen
passes in `src/drivers` (`gpu_smaa.cpp`, `shaders/smaa_edges.frag`, `smaa_weights.frag`,
`smaa_blend.frag`, `smaa_common.glsl`). Decisions:
- **Port, not vendored header.** The reference `SMAA.hlsl` takes its settings from `#define`s and
  reaches GLSL through a layer of macros (`float2`, `mad`, `lerp`, ...). We wrote the passes as plain
  Vulkan GLSL (`#version 450`, the same style as our other shaders) with thresholds and search steps
  as **uniforms**, so Off / Low / High switch live without new pipelines. The algorithm and constants
  are the reference's, the files carry its licence notice, and `third_party/smaa/` holds the licence
  text and where it came from (commit 71c806a, 2013). The reference's vertex-shader offsets are
  computed in the fragment shaders (they are affine in the texture coordinate), so `fullscreen.vert`
  is reused. Only SMAA 1x: no temporal, no predication, no depth edges (TAA is rejected, D-120).
- **Lookup textures embedded.** The area texture (160 x 560 RG8, 179,200 bytes) and the search
  texture (64 x 16 R8) are produced by the authors' own scripts from numerical integration; we embed
  their published bytes in `src/render/src/smaa_tables.cpp`, written by `tools/gen_smaa_tables.py`
  from the reference's two headers (kept out of the repository). They live in `src/render` so a
  test can pin their sizes and checksums without a GPU. Nothing is fetched at build time, so
  `cmake/Dependencies.cmake` is unchanged.
- **Presets.** Low is the reference's "medium" (threshold 0.1, 8 search steps, no diagonals, no corner
  rounding), High its "high" (threshold 0.1, 16 steps, 8 diagonal, corner rounding 25).
  `FrameParams::smaa` carries them each frame; a default frame has SMAA off, so the editor and every
  other caller draw as before until they ask for it.
- **Interface.** The tone-mapped picture (coronas included) goes into an RGBA8 texture first, SMAA
  writes the output, and the interface is drawn over that, so text is never smoothed.
Rejected: vendoring `SMAA.hlsl` and compiling its GLSL branch (macro layer, compile-time settings,
`textureLodOffset` and flipping quirks we cannot test without the shader tools); generating the area
texture at start-up (a large port of `AreaTex.py` with nothing to compare it against but the
published bytes); FXAA (blurs texture detail); SMAA T2x (a TAA, D-120).

## D-121 — 2026-12-17 — Weather in the sim: `Weather`, `cmd::SetWeatherTarget`, 8 m wetness and snow grids (graphics stage 0b)
The weather ([sim.md](sim.md) "Weather") is a `sim::Weather` of the `Simulation`: rain, snow, storm
(0..1) and wind (a vector in m/s) blend towards targets over a time; `cmd::SetWeatherTarget` sets
channels of it (game only). It is **not** called `cmd::SetWeather` (as D-120 wrote): that name was
already the free play climate's command, which stays and is not linked to this yet. **The wind is
the fire model's wind** (one wind; the old `cmd::SetWind` sets it at once). Wetness and snow cover
are two float grids of 8 m cells (500 units; 66 x 66 on a standard map), one slice per tick so every
cell is renewed once a second; clients get byte copies every 2 s when a byte changed, sent as
the cell-by-cell difference from what the client has in runs of equal differences (rain over the
whole map is a few runs). Firefighting water wets cells from the jets and air drops. Fire: outdoor
fires (not `inside`, not a person's: so a building's roof and walls count, its rooms do not) take
less flux and grow slower by `rain_spread_slow`, `rain_growth_slow` and `rain_direct_share` of
`FireParams`. Snow melts while the snowfall is under 0.05 and faster in rain, because the sim has no
temperature. The values are tunable (`WeatherParams`, `FireParams`) and are balance choices.
Rejected: wetness as a client effect (clients disagree, fire cannot read it); a per-tile float
sent whole (about 20 KB/s per client for rain); a second wind for weather and fire; renaming the
free play command now (it touches the free play code and its tests for nothing).

## D-120 — 2026-12-17 — Graphics plan: SMAA without TAA, weather as sim state, lit windows, SSR, probe bounce light, tiers plus per-effect settings
The plan is [graphics-plan.md](graphics-plan.md). Edges: MSAA stays and SMAA 1x is added on the
tone-mapped image; **Low uses SMAA alone** (no MSAA). **No TAA** on the shown image (its smear
is rejected); effects may reuse earlier frames internally. Weather (rain, snow, storm, wind)
is **sim state** set by the map's `MapEnvironment`, by scripts (`OEWeather`) and by a debug panel,
changed only through `cmd::SetWeather`; wetness and snow cover are kept per coarse map tile in the
sim, so every client sees the same and the fire model can read them. Rain slows **outdoor fires
only**; a burning building's roof is outdoor, its rooms are not. Lightning is looks and sound only;
OpenEmery ships a few CC0 thunder recordings (the base game has none), which a mod may replace.
Snow is a fake overlay on up-facing ground, roofs and the roofs of any vehicle that stands still for
a while. Lit windows at night reuse the fire's window finder and follow **one** seeded schedule for
every building (no home, office or shop kinds). Reflections are SSR on wet ground, water, glass and
car paint; bounce light is a coarse probe grid lit by sun, sky and street lamps. Every effect has its
own settings in `render::GraphicsSettings` beside Low / Medium / High / Ultra tiers; graphics
settings are client-only and never replicated (D-093).
Rejected: TAA (smear); FXAA (blurs texture detail more than SMAA for the same edges); weather as a
client-only effect (clients would disagree on wetness, and fire needs it); building kinds guessed
from names (not wanted, by project decision); an automatic weather cycle and a player weather
option (not now).

## D-119 — 2026-12-17 — Map properties are ours, in the native map; areas are drawn like Blender's (editor phase 4)
The properties the official editor's manual lists but the original's `.e4m` keeps in blocks we have
not decoded (weather and shadows in a 125-byte block, the scoring table, mission conditions) are
**native-map data**: `[environment]`, `[scoring]` and `[[condition]]` in `map.toml`
([formats/native-map.md](formats/native-map.md)), additive optional keys, so no schema bump. A legacy
map reads with the defaults; the legacy writer drops them. Mission conditions are a counter, a
comparison and a value, win or lose, with an optional objective text: plain forms now, and the later
node-graph mission editor reads the same records. The counter names are ours (**likely** the
manual's list). The map picture (the game's 256 × 256 map) is a PNG, `minimap.png`, in the map's
folder; the editor makes it from a render from above with the manual's touch-up or imports one; the
bake writes the DXT1 `Maps/<map>.dds`. Areas, lines and points are drawn, grabbed (G) and deleted
(X, Backspace) the way Blender does it, with batch select; entries, exits and cameras are edited as
the map header's records and written back as they were. Editor-made areas are saved natively only:
the legacy writer lacks bytes of the original's records that they need.
Rejected: a node graph first (plain forms are wanted now); decoding the weather block
before editing it (it blocks the editor on research that cannot be done yet); a rendering of the
picture in a separate tool (the editor has the renderer).

## D-118 — 2026-12-17 — glTF import through cgltf, wrapped in `codec/gltf` (editor phase 5)
Models in glTF 2.0 (`.glb`, `.gltf`) load wherever a `.v3o` does: the asset loader picks the codec
by extension, so a prototype's `ModelName` may name a `.glb`. cgltf 1.14 (MIT, one C header,
parse only, fetched by CMake with a pinned hash, or taken from the system) is wrapped in
`codec/gltf` so that a bad file is an error and never a crash: limits on file size, vertices,
triangles, nodes and depth; indices and accessors checked; nothing outside the model's folder is
read. Built: meshes with positions, normals, first UV set and vertex colours, node transforms
baked (a mirrored node keeps its faces outwards), materials (base colour texture, alpha mode,
double sided), named empty nodes as attachment points, embedded and external images, a `.gltf`
with its buffers, `<model>.import.toml` (`scale`, `up`), and `write_glb` / `oe-tool glb-export`
for static legacy models. Not built yet: skins, morph targets and animations (a warning says so),
tangents and other material maps, `.oemesh` bake, live reimport, the editor's import UI, the
export of skinned models (persons).
- **Units:** 50 engine units per glTF metre (editor-plan 3.5, **likely**), Y up to Z up by
  (x, y, z) -> (x, -z, y), a proper rotation, so winding is kept. Both can be set per model.
- **Fuzzing:** the unit tests cut a file at every 7th byte and flip bytes in 3000 files and in
  3000 JSON texts; none may crash or give inconsistent output. A libFuzzer target and an ASan run
  are still to be added.
Rejected: tinygltf (JSON library, exceptions), fastgltf (heavier to vendor), Assimp (huge).

## D-117 — 2026-12-17 — Simulation LOD: far areas keep simulating, at lower detail
Everything keeps running wherever it is; **nothing is paused or frozen** (project decision, 2026-12-17:
bigger, streamed maps must keep simulating far-away areas at lower detail). Each object has a tier,
`Full`, `Reduced` or `Coarse`, by its distance on the ground to the nearest *interest*: a player's
camera (`ReportCamera`, so in multiplayer the union of all players') or a unit a player owns. With no
interest, everything is `Full`. A lower tier steps its objects less often with a longer step
(reduced: every 2nd tick, coarse: every 10th), and a coarse vehicle follows its route as a flow
(no collisions, junctions or lanes, 80 % of its top speed). Persons and fires step less often the
same way, and coarse fires pass their heat on once in 4 spread passes with their last contribution
kept between. Every tier keeps the same state, so a tier change converts nothing and teleports
nothing. Details: docs/sim.md "Simulation LOD"; costs: docs/performance.md.
Why: the cost of a tick grows with the whole map, but only the part around the players is seen
or acted on; the original's maps were small enough not to care, a streamed map is not.
Rejected: freezing far areas (breaks callouts, fires and traffic that must arrive); per-system
switches without a shared tier (each system would pick its own distance); moving far objects only
on the road graph without the route they have (a second representation to keep in step when an
object changes tier); LOD in the clients (the server is where the cost is, D-093); dropping far
objects from the world and recreating them (loses state, scripts hold their ids).
**Confirmed by project decision (2026-12-17):** a callout's place is not an interest (callouts go by
distance only, like everything else), and coarse cars flowing without jams is fine as it is.
Consequences: the radii (8,000 / 20,000 around a camera, 3,500 / 9,000 around a unit) are values to tune,
chosen from the default camera, not from play; a fire or person that would change state inside a long
step does so up to 0.5 s late; two coarse cars can drive through each other (confirmed fine).

## D-116 — 2026-12-17 — Prototypes are converted whole into native files; legacy mods are writable (editor phase 5)
Supersedes D-105. Project decision:
- **Opening a legacy prototype converts it.** The editor builds a native prototype at once
  (`<name>.oeproto.toml`, docs/formats/native-prototype.md): every property of the `.e4p`, and every
  lamp (corona, lit polygons, radiation, switch group, schedule, flash) as an editable lamp. There
  are no "legacy lamp" rows, no Convert or Take over step and no Hidden list: a lamp is deleted,
  moved, duplicated or batch edited like any light. Saving writes the native file next to the
  `.e4p`, which is never deleted.
- **The game uses the converted file.** When a prototype has both `X.e4p` and `X.oeproto.toml`, the
  native one wins in the game, viewer, server and tools (`codec::legacy::read_prototype_source`, the
  one place that pairs the names). It is read from the source folder as TOML, through the same
  `model::` types, so nothing downstream knows the difference. This is the part of the bake
  (editor-plan phase 3) that prototypes need; the baked binary `.oeproto` is later.
- **Legacy mods are writable.** The editor refuses nothing by mod: it can save into any mod folder
  the modder opened, legacy ones too, after one ordinary question when the file is new ("converts X in
  <mod>"). The preference `writable_legacy_mod` and the read-only lock on legacy mods are removed.
  "Never write into the base game or BFERF" stays a rule for agents, scripts and unit tests, which
  work on temp copies; it is not a restriction of the program. A legacy mod's recovery data stays
  outside its folder (cache root).
- **Variants.** A native prototype may `extends` another (native or legacy, up to 8 deep). The file
  holds only what differs; the editor shows the complete prototype and marks each value as its own
  or the base's, so a variant changes with its base. Tables merge by key, lists of tables by
  identity (`id`, else `name`, else place), with explicit markers for removal (`drop`, `del`,
  `del_props`) and order.
- **Lamps of attached prototypes** (doors, wheels) are not copied into the vehicle: they stay with
  their own prototypes, so converting a vehicle does not duplicate them.
- The old `<name>.oelights.toml` sidecar is still read beside a legacy prototype that has no native
  file, and applied when the editor converts it.
Rejected: keeping legacy lamps as read-only rows beside native lights (the old model, confusing);
writing the converted prototype only as a sidecar (every other field of the `.e4p` stays closed);
a permission list for legacy mods (the modder picks the folder to open; the question on first save is
enough); converting on disk silently (the choice should be offered at save time).
## D-115 — 2026-12-17 — `sim::Command` is our own tagged union, not a `std::variant`
`Command` (196 alternatives) is a class in `commands.hpp` with the same operations a variant
had (`index()`, `get_if<T>()`, `holds<T>()`, `get<T>()`, `visit(f)`) and its copy, move and
destroy code in one table in `commands.cpp`. Code that handles a few alternatives uses
`get_if` or a `CommandSet<...>`. Write `command.get_if<cmd::X>()`, not `std::get_if<cmd::X>(&command)`;
`Command::kCount` and `Command::Alternative<I>` replace `std::variant_size_v` and
`std::variant_alternative_t`.

Reason: libc++ instantiates, for a variant, a function per alternative for every copy, move,
assignment, destruction and visit, and one per (level, alternative) for its recursive storage,
each with the whole type list in its mangled name: about 84,000 symbols of up to 4.8 KB in
every translation unit that copied a `Command`. 140 such files made 372 MB objects each, a
`check` build folder of 28 GB, and test programs of 450 MB (their symbol tables); it filled the
disk of a development machine several times. Numbers: [performance.md](performance.md) "Build and test
time". Libstdc++ and MSVC have the same recursion, with shorter names.

Rejected: a derived class of `std::variant` with out-of-line special members (measured: test
objects 372 MB to 2 MB, but `commands.cpp` stays at 640 MB, a full visit costs 130 MB per file
and every linked program carries 400 MB of symbol names for the one file); `extern template`
for the variant (its bases are libc++ internals); precompiled headers or unity builds (they
repeat the instantiation or hide it, not remove it); `-Wl,-S` (strips the debug map: no file
and line in sanitizer reports); splitting the protocol into several smaller variants (changes
the encoding and every `apply_*` site).

## D-114 — 2026-12-17 — OECallout: freeplay callouts as sim state, methods written in scripts (E9)
A callout type is a script object with `OnSetup`, `OnSpawn`, `OnReveal`, `OnArrived`,
`Process` and `OnEnd`; the simulation keeps types, calls and objectives, picks calls by weight
with the S7 director's RNG, and publishes the list of calls to every client, which shows it with
`ui::CalloutList`. The flow copies KH's `FOXCallManager` (weighted calls, hidden until found or
after a wait, ended by the state of their things) without its call level.
Rejected: callouts written wholly in scripts (every mod would rebuild the manager); callouts in
data files (the mods' calls are full of special behaviour).

**Project decision:** a dispatcher game, so a call is listed as soon as it is reported
and "revealed" means visible in the world (by range or time, per callout); the list is an
expandable panel at the top, on Tab, with the name, time since the call, casualty and fire icons
with counts and an urgency colour (engine-defined, a mod may override); a click jumps the camera
there; it replaces KH's "6 menu" for mods using OECallout, legacy mods unchanged; ignored calls
escalate (configurable per callout, `Process` adds steps) and can fail; cleanup is `OnEnd`'s,
the engine only offers helpers; no tracking of units on scene or on the way, no ETA.

**Changed by project decision (2026-12-17):** the list is no longer a panel of its own at the top
of the screen (`ui::CalloutList`, removed) but the **first tab of the original's messages
panel**, drawn natively on its objectives' lines: the name in the urgency colour with no strip,
the time since the report, casualty and fire counts only above zero, no place; the panel's
arrows open it, Tab opens it on the calls or closes it, no opening by itself; the wheel scrolls
a long list (OpenEmery's choice, with the tips tab's scroll bar showing the position). Details:
docs/sim.md "Callouts".

Chosen without prior review, **open questions to confirm**:
- Random calls start by themselves once a type is registered (`SetEnabled(false)` stops them);
  by default one every 60 to 180 s while fewer than 3 run, one of each type.
- Load is limited by counts (running calls, per category, per type), not by KH's computed
  "call level".
- A successful call adds its worth to the score, a failed one takes it (as `SetEventFinished`).
- Objectives count only once the call is revealed; a fire or casualty that never happened counts
  as done after 30 s.
- Urgency: red while a casualty is not stabilised or an escalated fire burns unattended, grey
  once every objective is done or the call ended, else orange. Ended calls stay listed for 30 s.
- Escalation: on by default, a new fire within 800 units every 30 s and the injured's own life
  drain while no unit has arrived (people with no drain do not die).
- "Out of view" means no player's unit within 4000 units (the server does not know the cameras).
- The director's own events keep running beside callouts.

## D-113 — 2026-12-17 — OEConfig: mod settings in TOML, the host's values, locked while playing (E8)
A mod declares settings in `oeconfig.toml` at its root; the server reads every mounted folder's
with the host's saved values, keeps them as sim state and replicates them; the options menu is
the original game's with a "Mods" tab, loaded from the player's files.
Rejected: values saved in the mod folder (mods are read only and shared); client-side settings
(scripts run on the server, and all players must see one game); an ImGui page.

**Project decision:** settings change only before a game starts (locked once a map is
loaded, so no live change event); they are changed on an in-game options page per mod, saved per
player; the host's values count in multiplayer; the page is built from the original options menu's
layout and pictures.

Chosen without prior review, **open questions to confirm**:
- Keys are one namespace for all mods (mods prefix them); the lowest layer's declaration wins.
- The mod's id (file name of the saved values) is `id` in the file, else the folder's name.
- The original tabs (Game, Graphics, Sound, Multiplayer) are hidden until they do something.
- String settings are shown but cannot be typed (no text field yet).
- `oe-viewer --options` opens the menu before the map; F10 shows it locked in the game.

## D-112 — 2026-12-17 — OEUI: script-made HUD as sim state (E7)
Scripts make panels, buttons, lists, bars, pictures and tick boxes. The elements are sim state
changed by commands; each client is sent its own and everybody's and draws them with `src/ui`;
a click is a `UiInput` command of the player, answered by a callback and an `OEEvent`.
Rejected: ImGui (not the HUD's look, and the debug HUD's library); elements made on the client
by client scripts (there are none, scripts run on the server, D-093); sending draw lists from
the server (no local layout or hover, and far more traffic).

Chosen without prior review, **open questions to confirm**:
- Callbacks have the timer's signature `(owner, element, user)`; a list's row is read with
  `GetSelected`, not passed.
- A panel for everybody has one state: one player's tick or picked row shows for all.
- A leaving player's panels are kept (like their script data) and dropped with their number.
- Clicks and callbacks work while the game is paused.
- No built-in close button or dragging; a script adds a button.
- Limits: 256 elements and 32 panels of a player, 4096 in a game, 8 levels, 128 rows.
- A button's icon is a command icon by name; texts that name a string-table entry are translated.
- `sim::ScriptEvent` carries the player, so event handlers know who clicked (protocol 9).

### D-112 addendum — 2026-12-17 — OEUI places and pausing (project answers)
Allowed by project decision: free windows, extra HUD tabs and buttons (command bar and info panels),
world labels (text and icons above units and places) and full-screen menus (station
management); a window or menu may ask to pause the game, the modder's choice, single-player
only, never in multiplayer. Built as `COMMAND_BAR` / `INFO_BAR` strips, `Tab`, `WorldLabel(At)`,
`FULLSCREEN` panels and `SetPause`; the pause is a server decision (`cmd::SetMenuPause`) taken
only with one joined client.

Chosen without prior review, **open questions to confirm**:
- A strip sits above the part of the HUD, not inside it: a strip does not move or resize the
  original's panels (they have fixed art). Modders get a row of tabs and buttons.
- A full-screen menu closes with its X or Escape; a modal one takes all input, including the
  world's, while it is shown.
- A world label hangs about 2 m above the object; it is not occluded by buildings and is drawn
  at one size regardless of distance.
- A label without a callback lets the pointer through; it has no tooltip.
- A menu that pauses keeps clicks working; the pause ends when it is hidden or destroyed, or when a
  second player joins.

## D-111 — 2026-12-17 — Script camera targets one player; the end of a mission is a ticker line (S6, S3)

Answers from play observation ([behaviour.md](legacy/behaviour.md) "Script camera", "Missions"):
- A script camera move affects only the player it targets, by default the player who caused it or the
  mission's player; a script can name one. So the camera commands of D-110 get a target player
  (`PlayerId`, none = the one the script answers, else the host) and each player's `ScriptCamera` lives in
  their `PlayerView` and travels in the per-player part of the snapshot (player mask bit `kScriptCamera`),
  not the shared one. A script names the target with `OECamera::SetTargetPlayer` (`api/openemery/camera.json`).
  Music and ambient volumes stay shared. Built.
- The mission end needs no result screen: the ticker message and a sound are enough, which is what
  `EndMission` does; the files are `failed.wav` and `points.wav` of `Audio/FX/misc` (failure and success;
  **confirmed** by play observation, 2026-12-17).
- Player camera input is locked while a script has the camera (cut-scene, move, locks): **confirmed** by
  play observation (2026-12-17) for cut-scenes.

## D-110 — 2026-12-17 — Script camera and sound are state that views carry out (S6)

`Camera::`, `Audio::PlaySoundtrack/SetMusicLevel` and the ambient volume functions change nothing in the world, but
scripts read some of it back (`IsCameraTransitioning`, `GetMusicLevel`) and a mission is told when a camera move
ends. So the simulation keeps *what was asked* (`model::ScriptCamera`, `model::ScriptAudio`, set by game-only
commands, replicated in the snapshot, protocol 11) and times the moves; **each view carries it out with its own
camera and mixer** (`render::ScriptCameraDriver`, `audio::MusicPlayer`, `AmbientField::set_volume`), starting a
move from where its own camera is. Rejected: the server moving the camera (a cut-scene would also move a second
player's camera, and the original's own free-roam view is per player); a client-side timer for
`OnCameraTransitionFinished` (clients would disagree and a replay would not reproduce it). Videos and the
interface hiding of a cut-scene are not done.

## D-109 — 2026-12-17 — Free play time zones, weather, clean-up and challenge end (S7)

All four are run by the director in the simulation, on its seeded RNG.
- **Weather** is replicated state (`Snapshot::weather`), changed by `cmd::SetWeather`, so a client or a later
  `Weather::` script API has one source. Drawing it is left to presentation.
- **Challenge** is an option of the server, not a property of the map: the base game plays it on the same
  `freeplay.e4m` as the endless mode, with another parameter file.
- **Clean-up** only removes what belongs to no player and only what it can name today (burnt-out vehicles,
  dead people). Rejected: deleting burnt houses or props, which the other `<cleanup>` entries seem to restore.

## D-108 — 2026-12-17 — Campaign missions: the simulation calls, the script host answers (S3)

Mission state (objectives, timers, countdown, counters, result, triggers) lives in the
simulation and changes only through commands, so it replicates and replays. The script's
callbacks are one handler taking a `sim::MissionCall` value and returning an int, so the
simulation knows nothing about scripts and `OnPreAction` can veto. Which mission runs on a
map is read from `Specs/campaign.xml` by the server. Command vetoes (`OnCheckCommand`) are
asked in the server's command dispatch, not in the simulation. Rejected: one handler per
callback (some thirty setters); running missions in the client.

## D-107 — 2026-12-17 — The viewport camera behaves like Blender's
The editor's camera was found unusable (in a front view it could not be moved up or
down: panning always moved over the ground). `render::OrbitCamera` is replaced, not patched, by
`render::Camera` (pivot, distance, orientation as a quaternion, perspective or orthographic) with no
input code, `editor::ViewportController` that maps devices to it, and tests of both
([editor.md](editor.md) "Navigating"). `oe-viewer` uses the same camera with its own game-like keys.
- **Orthographic stays a very long lens** (at most 0.012 rad, the eye at least 60000 units away)
  instead of an orthographic matrix: light clustering, coronas, fog and the overlay pull assume a
  perspective. The error of panning off the pivot's plane is under 1%. Decals are now pulled towards
  the eye as with the usual lens, so they no longer show through things in these views.
- **As Blender, against what the editor did before:** a left drag selects with a box (it orbited),
  the middle button orbits (it panned), the right button no longer flies (Shift+` or Shift+F does),
  Home frames all (Shift+F did), framing keeps the way the view looks. Alt + left drag stands for the
  middle button.

## D-106 — 2026-12-17 — Native maps (editor phase 2)
Format: [formats/native-map.md](formats/native-map.md). Decided without prior review;
**open questions to confirm**:
- **Floor tiles stay as the legacy 512 px BC1 tiles** (`floor/tile_NNN.dds` and a grid), not a
  `color.png` per chunk as the plan sketched: the conversion is exact and costs nothing. Painted
  layers (phase 9) replace them.
- **Our PNGs are uncompressed** (deflate "stored" blocks), so that a picture is the same bytes on
  every system without a zlib dependency. A compressor of our own settings can come later.
- **Surface meshes are binary files** (`meshes/<id>.mesh`): KH `freeplay`'s detail polygons were
  142 MB as text.
- **Reading is strict:** any bad value refuses the whole map with the file's name; a newer schema
  is refused too (not opened read only). Unknown keys are kept and written back.
- **Ids:** an imported map's elements are 1, 2, 3, ... (the same on every import); new ones are
  time-ordered. The order of the ids is the order of the map's lists.
- **Chunk folders are named from the world's origin**, so that resizing a map moves nothing.
- **Saving an original map** (Ctrl+S) makes `Maps/<its name>/` in the open mod and never overwrites
  a folder that is there. In a legacy mod listed as writable (D-105) it asks first; the original
  game does not read the folder.
- **Rename** (asset browser) works in mod projects only, not in legacy mods, whose own maps and
  prototypes would lose the file. It rewrites the mod's native maps; files of the original formats
  that name it are counted and left.
- Duplicate leaves the copy of the active object active.
- No schema 2 exists, so the upgrade test runs a made-up chain of steps.
Rejected: one big map file (merge conflicts, slow saves); YAML or JSON (TOML is already in use).
## D-105 — 2026-12-16 — The light editor may write a sidecar into a listed legacy mod (KH)
Legacy mod folders are otherwise read only. The project allows one exception, for KH: the light
editor may write `<prototype>.oelights.toml` there, after asking before it adds a file. It is ours,
the original game never reads it, and without this a KH vehicle could only get lights after the
whole mod was made a project. Which legacy mods may be written is a per-user editor setting, empty
by default, so no mod's name is in the code. The game's own folder is refused even if listed, and
every other legacy mod (BFERF among them) stays strictly read only. Mod projects are writable as
before. Rejected: every legacy mod writable after asking; saving only in mod projects (none of the
mods in use is one yet); keeping sidecars outside the mod (the engine would not find them).

## D-104 — 2026-12-16 — Light sidecars: rules in the bake, angles on the CPU, shadows per vehicle
Lights step 8 (spec: presentation.md) as built:
- A lamp's groups and patterns are baked into a short list of rules (group bit, wig-wag side,
  steps, 64-bit mask, frequency) that the shaders walk in priority order. The frame sends only a
  group mask and a time offset per vehicle, so switching and flashing cost no CPU and no upload.
- Pattern phase and beacon angle are pure functions of game time (plus a per-object offset for
  unsynced vehicles), so every client of a server agrees and nothing is sent while they turn.
- Emergency shadows are one set of four maps per vehicle, from a point above its emergency
  lamps, not one per lamp: the lamps sit close together and the parked bake then serves every
  pattern step and beacon angle. They are on by default only for vehicles with a sidecar, so
  that vehicles without one look exactly as before (the spec's condition).
- Group names travel with the vehicle's light state as text; the renderer maps them to bits of
  its prototype. An unknown name does nothing.
- The commands `SetLightGroup`, `SetBeacon` and `SetLightSync` are appended to `Command` and the
  light state replicates with them (`kProtocolVersion` 8).
Rejected: evaluating patterns on the CPU and uploading brightness each frame; a shadow map per
lamp; converting legacy fake beacons automatically (spec).

## D-103 — 2026-12-16 — Cheaper builds: one test program per module, a `check` preset, faster Windows
Each `tests/<module>/` builds `oe_tests_<module>` (shared doctest main, CTest label `<module>`),
so a change relinks and runs only its module's tests. `oe_tests` still builds them all, and a
CTest test checks that names are unique across programs. New preset `check`
(`OE_DEBUG_INFO=lines`): Debug with warnings as errors, line tables only on Clang and GCC, no
debug information on MSVC, third-party code included. Agents and CI use it; `dev` keeps full
debug info.

Windows builds use ninja's default job count; the 4-job limit of
`tools/heavy.sh` is for macOS only. MSVC debug information goes into the object files (`/Z7`),
third-party code included, so compiles do not serialise on `mspdbsrv` and can be cached; `ccache`
is used when installed. `check` builds also set `hash_dir=false` and compile Jolt without a
precompiled header, so that all build folders share the cache. Recipe: AGENTS.md "Windows".

Numbers: [performance.md](performance.md) "Build and test time". Reason: the reference laptop
has 16 GB of memory and little disk (rule "Build and test economy" in AGENTS.md), and Windows
builds felt slow. Rejected: less debug info in `dev` itself (stepping through code must keep
working); `/Zi` with a shared PDB; unity builds (one changed file would recompile a whole
batch); no incremental linking (saves 1.4 GB on Windows but costs about 4 s on every rebuild);
`/DEBUG:FASTLINK` (linking is a small part of a rebuild after a change).

## D-102 — 2026-12-16 — Editor gizmos are our own
Move, rotate and scale handles are `oe::editor` code (`gizmo.hpp`: shapes, picking, what a drag
means) drawn over the picture by the app. Rejected: ImGuizmo, a dependency that would keep the drag
logic inside ImGui, where it cannot be unit-tested, and would need adapting to our cameras and Z-up
units.

## D-101 — 2026-12-16 — Freeplay director in the simulation, on a portable seeded RNG (S7)

The base game's script-less freeplay events (`EFP*`) are made by `Simulation::update_freeplay`, from
`Specs/fp_params_*.xml` read by `codec::legacy::read_freeplay_params` (the only place that knows the XML).
The director only acts through sim commands (`Ignite`, `InjurePerson`, `Contaminate`, `SetPersonBehaviour`,
and the new `SetEventFrequency`, `ShowFreeplayEvent`, `FinishFreeplayEvent`, appended to `Command`; the
three are for the game only, a client's copy is rejected). Its state (RNG, active events, score, frequency
factor) is part of the snapshot, so clients show events without touching the simulation
(`kProtocolVersion` 7). The director never dispatches player units. The RNG is `std::mt19937` with our own
mapping to numbers, because `std::uniform_*_distribution` differs between libc++, libstdc++ and MSVC, and a
seed must give the same game everywhere (tests, replays). Rejected: a script-side director (the base
game has no scripts for it; the server must run it with or without a script host).

## D-100 — 2026-12-16 — OEEvent: a queue dispatched at the end of the tick (E6)
Script events ([sim.md](sim.md) "Events", plan E6 in [script-extensions-plan.md](script-extensions-plan.md)).
- **Queue and dispatch:** events (engine and script-raised) go into a queue and are dispatched once, at
  the end of the tick, in raise order, to the subscriptions in id order. Delayed events (`RaiseLater`)
  are counted in ticks, so pause and game speed apply.
- **Handler-raised events** go to the next tick, with a chain depth limit of 8 (`kMaxEventDepth`); one
  past it is dropped with one message.
- **Limit per tick:** `kMaxEventsPerTick` is 1024; the overflow is carried to the next tick, in order,
  with one warning.
- **Engine events:** `ObjectCreated`, `ObjectRemoved`, `FireStarted`, `FireExtinguished`, `Arrived`,
  `Damaged`, `Injured`, `Died`, `EnteredVehicle`, `LeftVehicle`, `EnteredArea`, `LeftArea` (virtual
  areas), `Selected`, `Deselected` (only when the object really was selected) and `CommandExecuted`.
- **Callbacks** are `void F(GameObject*, int subscription, int user)` (a function or `Object::Method`),
  checked when subscribing; the payload is read in the handler with `OEEvent::GetInt`, `GetInt2`,
  `GetFloat`, `GetText` and `GetOther`.
- **Failures:** a handler that fails 3 calls in a row is unsubscribed, with one message. A success
  resets the count.
- **Replication:** the first 128 subscriptions (lowest ids) and the last 32 events go to views for the
  debug HUD; protocol version 6.
- **Cost:** `EnteredArea` and `LeftArea` run spatial queries around each subscribed area every tick.
  **Not measured yet**; measure before a mod subscribes to many areas.
- **Pause fix:** a paused tick applies commands and used to return before the events were queued, so
  their events were cleared next tick. It now queues and dispatches them at its own dispatch point.
Rejected: calling handlers at the moment of the change (a handler would see half a tick, and could
change what the tick is still computing).

## D-099 — 2026-12-16 — OETimer: a sorted queue run at the start of a tick (E5)
Timers that call a script back ([sim.md](sim.md) "Timers", plan E5 in [script-extensions-plan.md](script-extensions-plan.md)).
- **Queue:** a set sorted by (due tick, id), so cancelling leaves nothing behind and ties run in the
  order the timers were started. Time is counted in ticks, so pause and game speed apply.
- **Running:** at the start of a tick's simulation, at most 256 per tick; more wait for the next tick
  (one warning). A callback that starts a timer waits for a later tick.
- **Callbacks** are `void F(GameObject*, int timer, int user)` (a function or `Object::Method` of the
  starting script), checked when the timer is registered; a wrong one gives 0 and one message.
  A timer cannot be started from a constructor (no script object exists yet to call back).
- **Replication:** the first 128 timers (lowest ids) go to views for the debug HUD; protocol version 5.
- **Failures:** a repeating (`Every`) timer whose callback fails 3 calls in a row cancels itself, with one
  message, so a broken callback does not fill the script's messages for ever. A success resets the count.
- **Orders:** timers do not stop when a unit gets a new order; only the owner's deletion, `Cancel`,
  `CancelAll` or the script's unloading stop them.
Rejected: a per-tick scan of all timers; a priority queue (cancelling leaves dead entries).

## D-098 — 2026-12-16 — OETags: interned tag names, inverted index, `Find` sorted by id (E3)
Objects carry tags (`OETags`, [sim.md](sim.md) "Tags", plan E3 in [script-extensions-plan.md](script-extensions-plan.md)).
- **Names are interned and shared with data keys** (`DataStore::key_id` / `intern_key`, now public), so a tag
  name and a data key of the same text are one id.
- **Inverted index** tag -> objects, so `Find` costs the size of the answer, not of the world. `Find`
  returns objects **sorted by id** (deterministic for scripts, replays and network). Hidden objects are
  included; `OEQuery` has the real tag filter.
- **Limits:** 32 tags per object, 100,000 tag assignments per world; going over fails the call, never crashes.
- **`SetPrivate` also hides a tag** from replication, like data keys.
- **Protocol version 4** (tags are replicated whole, then as changes).
Rejected: string tags per object (memory, slow compare), a scan of all objects for `Find`.

## D-097 — 2026-12-16 — The editor: `oe-editor`, native text plus baked binary
Plan: [editor-plan.md](editor-plan.md) (milestone M8). Project decision:
- **Separate executable `oe-editor`** sharing the engine libraries; Windows, Linux, macOS; built for
  the KH mod workflow first. GUI is Dear ImGui (D-086) in a dockable layout.
- **Editors in order:** map (placing props first, then terrain, roads and traffic network, prefabs and
  bulk placement), prototype (vehicles, visual lights and sirens tied to lights step 8, persons,
  fire, damage), mission node graph on OEEvent, OETimer and OEData. No script IDE.
- **Formats:** legacy `.e4m`, `.e4p`, `.v3o`, `.eft` are read only. The native format is text source
  (diff-friendly folders of small files) plus a baked binary the game loads; every file has a schema
  version with automatic upgrade; prototypes inherit (base plus overrides). Models come in as glTF 2.0.
  Terrain is a heightmap with painted layers and holes; maps are larger than the original and streamed
  in chunks.
- **Undo:** single user, unlimited, through editor commands (separate from sim commands), autosave and
  crash recovery; teams use git on the text format.
- **Testing:** a Play button (save, bake, launch the game) first; play-in-editor last. Mods are
  self-contained projects with an asset browser and a pack step (release zip, used files only).
Choices of the plan, not separate project decisions: **TOML** for the text source (D-006, and the lights step 8
sidecar already uses it), parsed with **toml++** (new dependency, MIT, header-only) and written by our
own canonical writer so output is stable; heights and splat weights as 16-bit and RGBA PNG side files;
**cgltf** (new dependency, MIT, single C header, parse only) for glTF; chunks of 2048 units like the legacy
floor; the ImGui **docking** branch. Rejected: JSON (no comments, noisy diffs), a custom format, tinygltf
(JSON library, exceptions), fastgltf, Assimp.
**Phase 0a (the shell, [editor.md](editor.md)):** Dear ImGui is pinned to the `docking` branch at commit
`9b4eb24` (tag `v1.92.9-docking`: the same 1.92.9 as before plus docking), fetched as a tarball with its
hash; `oe-viewer`'s debug HUD (D-086) uses it unchanged. A viewport is the scene rendered into a texture of
the renderer's that ImGui shows (`Renderer::draw_to_view`), so SDL stays inside `src/drivers` and more
viewports need no new path. Rejected: drawing the scene into the window behind a transparent central dock
node (one viewport only). The viewer's asset loading and `Scene` are a static library (`oe_view`) the
editor links, not copied or moved yet (other work changes these files; phase 0c reshapes them).
**Phase 0c (project and assets):** **toml++ 3.4.0** is in (system copy when present, else the release
tarball pinned by hash), used to parse only, inside `codec/native`; `oe::codec::native` has its own
value tree and canonical writer, so toml++ types stay inside one file. The viewer's asset loading
moved to **`src/assets`** (`oe::assets`); `Scene` stays in `apps/oe-viewer`. What a legacy file refers
to is read by `codec/legacy` (`asset_refs`), so the asset database knows no legacy format. A legacy
mod folder opens read only and its caches go under the editor's user folder. The asset index is a
flat list searched by substring (a few ms for 29,000 assets) with a binary cache; rejected: a
database library (nothing needs queries yet).
**Phase 0d (legacy map view):** a legacy map is a `MapDocument` in memory, held beside the test
document and not through `OpenDocument`: it has no file, journal or commands until the native format
(phases 1 and 2). The viewport's content is replaced as a whole (`Renderer::release_scene`), for maps
and mods alike. Picking is on the CPU against the drawn triangles (`editor::PickShapes`, no GPU id
buffer: testable without a device, and fast enough for a click); lines and marks of entities are drawn
with Dear ImGui over the picture. A small click-and-type script (`--ui-script`) checks the interface
instead of an ImGui test engine (a dependency with its own licence terms). `toml++`'s asserts are
turned off in the one file that includes it, and non-ASCII outside strings and comments is refused
before it parses: damaged-input tests found an abort and undefined behaviour there; rejected: writing
our own TOML parser. A run without a window keeps one picture and one read-back buffer in the
renderer: making and freeing them every frame made an allocation fail on Vulkan ("Failed to bind memory
for buffer", reference desktop (discrete GPU, Vulkan on Windows)) after a few thousand frames.

## D-096 — 2026-12-16 — Spatial index and OEQuery (E4)
Plan: [script-extensions-plan.md](script-extensions-plan.md) E4; how it works: [sim.md](sim.md) "Spatial queries".
- **Index**: `sim::SpatialIndex`, a sparse uniform grid, one map of cells per group of object kinds
  (person, vehicle, house, other), so a query for vehicles never walks persons. `World` keeps it at
  create, remove and `set_position` (O(1)), so it is never stale; it is derived from positions and
  kinds, never saved, hashed or sent over the network. Cells are 1/32 of the map (256 to 8192
  units). Rejected: a dense array (maps are large and mostly empty), a quadtree (more cost per move
  for no gain at these sizes), rebuilding every tick.
- **Fire grid not merged** (differs from the plan): the fire module's grid holds fire sources, which
  are points, several per object and some without one, and the order they are visited in is part of
  fire results, which must stay identical. It shares only the cell arithmetic
  (`cell_coord`, `cell_key`). Rejected: one index for both, which would change fire behaviour.
- **Virtual objects are query areas, not results** (differs from the plan): they are polygons of the
  map, not game objects, so `InVirtualObject` takes a name or an `Actor*` and the index never
  returns one.
- **Filters**: `kinds` bit mask (with `OEQuery::HIDDEN` as a bit, hidden objects excluded unless
  asked), `owner` as a trailing argument, tag argument ignored until E3. Hidden objects and owners
  are not indexed; the walk tests them. Results are ordered by distance, then id.
- **Rough line of sight**: houses and objects at least 1.6 m across count as circles, 0.7 of the
  circle around their bounds, looked at from 1.6 m; terrain is ignored; a thing containing either
  end does not block. Cheap and deterministic over exact geometry nobody asked for.
- **Route cache key**: route queries plan what a move order would on a stand-in mover and keep the
  answer until the next tick, keyed by start, destination and movement class (the plan said road
  node and destination), so people and aircraft share the mechanism and the sim's state does not
  change.
- **No debug HUD panel** (differs from the plan): the index lives in the server's simulation, which
  the HUD does not reach.
- Built and fixed after review: `oe::simtool` namespace in `query-bench`, `Simulation::set_spatial_cell_size`
  for the test knob. Budget numbers: [performance.md](performance.md).

## D-095 — 2026-12-16 — OEData: global and per-player stores (E2)
Plan: [script-extensions-plan.md](script-extensions-plan.md) E2; rules: [sim.md](sim.md) "Script data".
- **Scopes**: besides objects, data lives in one global store and one store per player, written
  by commands like object data.
- **Replication**: global and player values go to all clients; keys marked private go to none.
- **Rejoin**: a player who leaves and comes back finds their values again, matched by name.
- **Limits**: 128 keys per object, 4096 global, 512 per player; key names are interned and never
  freed.
- **`GetLocalPlayer()`** returns the host (player 1) when no player is asking, and the script's
  player after `set_script_player`.

## D-094 — 2026-12-16 — OEData: script data on objects (E1)
Plan: [script-extensions-plan.md](script-extensions-plan.md) E1; rules: [sim.md](sim.md) "Script data".
- **Storage** is a world-owned store (`sim/data.hpp`) keyed by (object, key name), with key names
  interned and strings kept once with a use count. Hard limits (keys per owner, key length,
  string length, key names and values per world) refuse a write and change nothing. An object's
  data goes when the object does; a prototype swap keeps it.
- **Writes are commands** (appended to the `Command` variant after the existing ones, like every
  state change); scripts, UI and network all use them. `SetPrivate` is its own command. Players
  cannot write; limit errors are reported to the script.
- **Replication** sends the per-object view without private keys, and it is the same while
  nothing changes. Clients never see private data.
- **API shape:** `GetKeys(o, prefix)` returns the count and `GetKey(o, prefix, index)` one name
  in alphabetical order (`""` past the end). Rejected: returning a `std::vector<std::string>&`,
  which CINT cannot take. Returned text is a copy valid for a few further calls.
- Null objects are safe (reads return defaults, writes do nothing), as in the legacy API.

## D-093 — 2026-12-16 — Single-player is an integrated server with one client
The multiplayer foundation, built before more features add state that is not network-ready
(project decision). Protocol and rules: [multiplayer.md](multiplayer.md).
- **One code path**, as in Minecraft: `oe::server` runs the simulation, scripts and tick in the
  game process; the viewer is a client. Rejected: a single-player mode that reads the
  simulation directly (it would rot the network path).
- **The local connection passes encoded bytes**, not pointers, so nothing can leak around the
  protocol. Sockets (ENet, GameNetworkingSockets) are a later decision.
- **Snapshots plus deltas** against what was last sent: the connection is reliable and ordered.
  Exact floats for now. Interest management later, as per-client filtering.
- **`CheckPossible`/`CheckTarget` are server queries.** Rejected: a read-only script host on the
  client's copy (CINT allows one host per process, and scripts keep state the client lacks).
- **The host is player 1**, others 2, 3, …; 0 stays "no player". Selection, groups and camera
  are per player; money is shared.
- **Control policy is checked on the server** against the connection's player; `shared` is the
  default, `owner` the original's rule, anything else a function (`SimSetup::control`).
- Replaces `sim::SimRunner`; the tick thread is the server's.

## D-091 — 2026-12-16 — Hoses: one smooth hose along the walked path, KH's look
How a hose is drawn ([presentation.md](presentation.md) "Hoses").
- **One continuous hose (European)**, not the original's chain of segments with couplings in
  between: a smooth curve through the points the holder walked, pulled straighter when the
  path is longer than the hose. Couplings only at the source.
- **One kind of hose** (project decision): the engine has the base game's rules, no B/C classes.
  Who may connect what stays with the mods' scripts.
- **A round tube with levels of detail**, a flat strip far away (project decision: try 3D). Rejected
  for now: the original's flat banner only.
- **The path is simulation state** (`Hose::path`): every player and replay sees the same line,
  and it keeps the level the holder walked on (not the highest surface).
- **`flat` instead of a map** gives the viewer an empty ground for trying units and hoses.

## D-090 — 2026-12-16 — Station vehicles come from the mods' own start scripts
What made BFERF and KH free play spawn their fleets ([sim.md](sim.md) "Free play start").
- **The mods' scripts place the vehicles**, not the engine: nothing names a script, command,
  vehicle or spot. Rejected: placing station vehicles in the engine (they would have no
  commands, and every mod does it differently).
- **Prototype data is read when first needed** (`SimSetup::load_prototype`): scripts take
  prototype paths from game strings, so no list is complete in advance. Rejected: loading
  every prototype of the game and mod at start (slow, and grows with each mod). The reads
  happen on the simulation thread; the answer depends only on the files, so replays agree.
- **Queued hiding and camera limits are commands** (`ShowHide`, `SetCameraLimit`), like all
  other state changes.

## D-089 — 2026-12-15 — Script sounds are sim state; script speeds are m/s
What made the BFERF and KH sirens run.
- **Sounds scripts start live in the simulation** ([sim.md](sim.md) "Script sounds and
  messages"): a table with file, place or object, loop, volume, start tick and the length read
  from the file's header. Scripts loop on `Audio::IsPlaying`, so the answer must be the same
  without a sound device, in replays and on every computer in multiplayer. Views mirror the
  table. Rejected: asking the mixer (nondeterministic, and no server has one).
- **Ticker and hint texts are sim state too**, for the same reason: every view shows them.
- **A script speed is metres per second, 62.5 world units per metre** (**likely**,
  [sim.md](sim.md) "Script speeds"). Passing the number through made a siren's vehicle crawl.
- **Any object may wait and run commands**, as in the original: both mods drive the siren
  from a hidden helper object.
- **No built-in siren beside a mod's** (project decision: only the mod's siren is heard).

## D-088 — 2026-12-15 — Bloom, wet roads, light in fog
Step 7 of the lights (presentation.md "Extras").
- **Fog light is integrated per low-resolution pixel** up to the scene's distance, not into a
  froxel volume: no compute shader with textures, no 3D texture, no banding from slices.
  Transparent things and particles do not get their own depth; a volume can replace it if
  that shows.
- **Wetness wets everything that faces the sky**: the maps do not say which surfaces are road,
  and rain wets roofs too.
- **Weather is a viewer switch** until the engine reads the maps' weather.
- **The extras belong to the enhanced look**; the legacy look stays as the original's.

## D-087 — 2026-12-15 — Hero shadows
Step 6 of the lights (presentation.md "Shadows from lights").
- **A lamp's tile holds only what moves**, and the shader takes that lamp's light away from
  the lamp map where it is shaded. Its static shadows are already baked. Rejected: taking the
  chosen lamps out of the map and drawing them whole (a re-bake at every change of choice).
- **Lamps are chosen by distance to the camera's focus**, not by size on screen: simpler and
  steady. A chosen lamp counts as a fifth nearer, so two do not swap back and forth.
- **A searchlight is a flying unit's special lights** (**likely** the same in the original;
  the game's `SearchLightOn` switches the special lights on). Its lamp sits under the nose
  and points at the followed unit, else down and ahead: the prototypes have no lamp for it.

## D-086 — 2026-12-15 — Debug HUD with Dear ImGui, backends inside the drivers layer
`oe-viewer` gets a Dear ImGui developer overlay (F12) to switch features, tune values and read
statistics live ([debug-hud.md](debug-hud.md)). ImGui was already chosen for debug UI and the
editor (D-002). Its SDL3 platform backend and SDL_GPU renderer backend live in `src/drivers`,
the only module that includes SDL; the viewer uses ImGui's platform-free core. ImGui draws last,
straight into the swapchain, and never into screenshots. Panel controls change simulation state
only through sim commands. Rejected: converting ImGui's draw data into `render::UiDrawList`
(it has no per-batch scissor and clips quads on the CPU, while ImGui emits clipped triangles),
and forwarding raw SDL events out of the drivers layer.
## D-085 — 2026-12-15 — How fixed lamps are baked
Step 5 of the lights (presentation.md "Static lights").
- **One texture over what the lamps reach**, about 1 m a texel, not a 0.5 m texture addressed
  by map chunk: maps up to 1 km fit 1024², about 6 MB for the Kralovske Hradiste freeplay
  map, and the shader needs no address table. Half the texel size would be four times that.
- **Occlusion from one height map of the static scene** (ray march in the bake), not a shadow
  render per lamp: thousands of lamps cost a fixed few renders. Rejected: per-lamp top-down
  depth. The price: nothing is lit under a roof or bridge that hides the ground from above.
- **The bake is a fragment pass**, since our shader tool has no textures in compute yet.
- **A lamp is as bright as its radiation quad's colour** (100 of 255 is the usual lamp), so
  that the maps' dim coloured lamps stay dim.

## D-084 — 2026-12-15 — The enhanced lights are the default
Supersedes D-083's "legacy look is the default". Project decision, when step 4 was built:
- **Start in the enhanced look.** `--lights legacy` (F4 in the viewer) gives the original's.
- **The original's flat glow patches (radiation quads) of switched lamps are replaced** by
  real light in the enhanced look, not drawn under it. Static lamps keep theirs until the
  baked light texture (step 5).
- **Reflective stripes answer strongly**, as real hi-vis does: the brightest thing on a dark
  person or vehicle at night, much weaker by day.

Built differently from D-083's design, until a measurement asks for more: no tile bounds and
no separate depth pre-pass (clusters behind walls are filled too), and binning is one thread
per screen tile going through all lights, with 64 fixed slots per cluster (a fuller cluster
drops the same lights every frame). Rejected after measuring: one thread per light entering
itself with atomic counters (2.2 ms of contention on the reference desktop).

## D-083 — 2026-12-15 — Lights: legacy look by default, clustered and baked enhanced look
One system for vehicles, street lamps, windows and map objects. Design, budgets and steps in
[presentation.md](presentation.md#lights), facts about the original in
[legacy/vehicle-lights.md](legacy/vehicle-lights.md) (survey: `tools/light_survey.py`).
- **Legacy look is the default:** coronas, lit polygons, radiation quads, the flash curve and
  the alpha-mask reflection, with the original's blends (from its shader definitions).
  Multiplying parts are converted to linear light and stay in the HDR frame; additive coronas
  are drawn after tone mapping.
- **Data in `model`, converted by `codec::legacy`** (flash rate and phase in cycles, so the
  uncertain legacy units live in one place). **The sim holds switches and their switch-on
  times only**; `src/render` draws. Flash is evaluated on the GPU.
- **"Active at night"** is each light's schedule (from `lightvis`) against the map's day
  cycle, taken from its time gradient.

**The engine architecture of the enhanced look is a project decision:**
- **Dynamic lights: clustered forward, binned on the GPU** (3D screen clusters, compute
  shaders, bounds from a separate depth pre-pass through the scene distance target, since
  SDL_GPU cannot sample or resolve MSAA depth). No CPU work per light.
- **Static lights: a baked top-down light texture per map chunk** (about 0.5 m per texel),
  baked on the GPU at load, re-baked only for a chunk whose lamps change.
- **Shadows from lights: baked plus a few hero lights.** Lamp occlusion is baked into that
  texture; up to about 4 searchlights or nearby rotating beacons get a small shadow atlas.
  Flashing lights are shadowless.
- **Extras, each an optional quality setting:** wet-road reflections of lamps in rain (from
  the cluster lists; screen-space reflections later), light in fog and rain (a low-resolution
  froxel volume on the cluster grid), HDR bloom (the legacy coronas stay).

Also: **fake retroreflection** in the same light loop, masked only by the `AlphaReflection`
alpha (project decision: a livery without that alpha is not supported); **sides are faked** (depth
test and outward direction for coronas, a half space for surface lights, a box for interior
lights); **extensions in a TOML file beside the prototype** (switchable patterns, several at
once, flashing in step, rotating beacons).

Rejected, for the architecture (project choices; the reasons are the design's):
- **CPU-filled screen tiles:** CPU work that grows with the number of lights, and no depth
  slices, so tiles collect lights in front of and behind what they show.
- **A half-resolution light buffer** for distant lights: a second lighting path with edge
  artefacts against MSAA geometry; light LOD by screen size does the job.
- **Deferred shading:** a second shading path and large buffers, a poor fit with MSAA on
  SDL_GPU, and transparent things would stay forward anyway.
- **Light probes** for static light (maybe later): more bake machinery and blurrier light.
- **All static lamps as dynamic lights:** thousands of lamps binned and shaded every frame
  for light that never changes.
- **No shadows from lights:** street lamps would shine through buildings. **Baked shadows
  only:** searchlights and beacons move.
- **An automatic quality scaler:** not chosen.

Rejected, otherwise: one real light per legacy light as the default (changes every vehicle's
look); flashing evaluated on the CPU; one global flash clock (the original starts each
vehicle at switch-on); lights as particles (the fire particle budget and soft fading do not
fit coronas); mask pictures or guessed masks for liveries without the alpha; physically based
retroreflection (from the game's high camera it would rarely show); extra attributes inside
`.e4p` (the original editor may drop them); turning faked multi-corona beacons into rotating
ones automatically.

## D-082 — 2026-12-15 — Rigid bodies with Jolt Physics, inside the sim tick
Jolt Physics (MIT) was chosen for rigid bodies (S5). Version 5.5.0, found as a system
package if present (`find_package(Jolt 5.3)`), otherwise fetched as a pinned, hash-checked tarball
and built static (`cmake/Dependencies.cmake`: no samples or tests, no object stream, no
profiler or debug renderer, SSE4.2 only on x86, not cross-platform deterministic).
- **Only `src/sim` links it** (`physics.cpp` is the only file that includes it; the public
  `physics.hpp` is Jolt-free). Units: the world is centimetres, Jolt metres; converted at the edge.
- **Threading:** `PhysicsSystem::update` runs inside `Simulation::tick`, on the sim thread, one fixed
  step per tick (3 collision sub-steps for the 50 ms tick), with Jolt's single-threaded job system:
  a few hundred bodies cost under a millisecond ([performance.md](performance.md)); a thread
  pool is a later switch. Legacy scripts run on the same thread and read the state of the last step.
- **State and commands:** settings are in the simulation (`PhysicsSystem::settings`, sorted by
  object id); changes are `cmd::SetPhysics`, `ApplyForce`, `ExplosionForce`, accepted from the
  system player (scripts) only; results are events (`PhysicsEvent`, `Contact`).
- **Bodies only where asked:** an object gets a body when a script enables its physics (a box from
  its bounding radii; persons 40 x 40 x 180). Static or frozen: static body; enabled only:
  kinematic (follows the object); simulating: dynamic, written back into the world each step. The
  ground is the map's terrain as a height field, built when the first body appears; map objects
  have no bodies yet.
- **Determinism and multiplayer:** the server is authoritative and clients get state, never
  re-simulate (architecture.md), so physics need not be bit-exact across machines. Same binary, same
  inputs, same thread: reproducible, which is enough for tests and local replays. Cross-platform
  determinism (Jolt has a build option, costing speed) is not wanted unless lockstep or
  cross-machine replays come back.
Rejected: our own rigid body code (collision, stacking and sleeping are a project of their own);
Bullet and PhysX (heavier, less fitted to a fixed-step, multi-body-count game);
a physics module outside `sim` with its own state (breaks the command model and replays).

## D-081 — 2026-12-15 — Violence: ballistic shots by default, the original's instant hits as an option
Weapons live in the simulation ([sim.md](sim.md#violence)); scripts only give actions
(`PushActionShoot`, `FistFight`, `Throw*`, aiming) and settings (`SetShootRange`, `Power`,
`Frequency`, ...), which become commands.
- **Original (play observation, 2026-12-15):** shots are instant and always hit. Kept as
  `CombatRules::instant_hits` (a legacy option, off by default).
- **Default:** a shot is a ray resolved in the tick it is fired (cheap: one pass over the
  objects per shot, a few shots a second). Objects with a large enough footprint stop it, a
  person on the line takes it (friendly fire, bystanders), and the shooter misses by an aim
  spread that comes from the unit's accuracy. The bullet's travel time is only reported.
- **Per-unit stats** (`model::CombatStats`: range, power, interval, accuracy) are an OpenEmery
  extension of the unit prototype (mods define them); scripts override them per object; the
  rules' values are the fallback. A rifle scales the fallbacks.
- **State** (`CombatState`: stats, primary target, aim target, aiming, rifle, auto flags) is in
  `sim::World`, sorted by id, never in the script layer.
Rejected: keeping shots instant only (realism is wanted by default); simulating
bullets as objects that fly for several ticks (cost, and no gain at these speeds and ranges);
a separate combat module owned by scripts (breaks replays and network play).

## D-080 — 2026-12-15 — Hoses are sim objects; water only through a connected hose
Equipment and hoses live in the simulation, not in the script host, so every client,
replay and AI sees the same state and changes it only through commands
([sim.md](sim.md#equipment-and-hoses)).
- **State:** a person holds one `EQUIP_*` item (`Mover::equipment`); what an object carries
  comes from its prototype's `OF_HAS_*` flags; a hose is a `Hose {id, holder, source,
  connector}` from a hydrant or a vehicle connector to its holder, with a length limit
  checked every tick.
- **Data:** hydrants by prototype name and connectors by `connector<N>` children, read in
  `codec::legacy` into `UnitPrototype` ([formats/e4p.md](formats/e4p.md)); nothing else
  knows how they are found.
- **Water:** the extinguishing actions ask the simulation whether the person's hose is
  connected; the fire model itself knows nothing of hoses.
- **Placeholders:** every behaviour not confirmed by play observation (hose length and its
  end, pulling off, holding the hose after unscrewing, extinguisher capacity, vehicle stock,
  when Cool stops, equipment in vehicles) is one field of `SimSetup::hoses` (`HoseRules`)
  that works both ways, so an answer is a one-line change
  ([legacy/behaviour.md](legacy/behaviour.md#equipment-and-hoses)).
Rejected: keeping hose state in the script host (invisible to the network, replays and the
renderer); routing hoses around obstacles now (costly, and the original's behaviour is not
known); a hydrant flag in our own data files (mods could not add hydrants unchanged).

## D-079 — 2026-12-15 — Command bar and orders through the command scripts, on the sim thread
The HUD drives orders only through the game's command scripts, as the original does:
`script::command_bar`, `check_target`, `run_command` and `default_command`
(`oe/script/legacy_command_dispatch.hpp`) run on the simulation thread, posted by the viewer;
the main thread reads their results (bar, cursor) under a lock and never calls a script.
- **Cost bounded by time, not frames:** the bar is rebuilt on a selection change and every
  0.3 s; the hover check every 0.15 s or when the target changes. A unit's command calls
  `CheckPossible` per command, so a frame never pays for it.
- **No engine shortcuts:** what a click does is whatever the scripts decide (priorities,
  valid targets, deselecting). The viewer's hardcoded MoveTo/EnterCar/FlyTo choice and the
  F1–F3 test keys are gone, and so is the HasCommand stopgap.
- **Picking matches drawing:** an element that cuts its children when drawn (dialogs and
  boxes included) cuts them for the pointer too; before, the collapsed message window took
  right clicks in the middle of wide screens.
Rejected: an engine-side table of default actions per unit type (would not follow mods);
calling scripts from the main thread (races with the simulation tick).

## D-078 — 2026-12-15 — In-game interface: the original's dialogs, our own small UI layer
The HUD is built from the game's own `UI/*.xml` dialogs, pictures, fonts and text tables,
so mods that change the interface keep working and it looks like the original.
- **Split:** `codec::legacy` reads dialogs, text tables and unit lists into format-free
  `model::UiDialog`, `StringTable`, `UnitCatalog` ([formats/ui-xml.md](formats/ui-xml.md));
  `src/ui` (`oe::ui`) lays out (`Panel`), picks and drives the HUD (`Hud`) without a GPU;
  `render::UiDrawList` holds the quads and text; the driver draws it.
- **Drawing:** one vertex/index upload per frame, one draw per texture change, drawn after
  tone mapping into the final image (the interface is not lit or tone mapped). Clipping
  is done on the CPU when quads are made (no scissor state per element, batches stay long).
  Pictures repeat past their size, as the original does.
- **Layout:** the 1024 × 768 layout scaled evenly by `min(width / 1024, height / 768)`,
  each panel anchored to its screen edge by its picture's visible part, not its dialog
  box (the dialogs say `x="0" y="0"`).
- **Input:** the HUD sees the mouse first; anything over a visible, pickable element (by
  the picture's alpha) or a press that started on the HUD does not reach the world.
- **State:** the HUD changes the game only through events the viewer turns into sim
  commands (`SetGameSpeed`, `SetGroup`; `SetMoney`/`AddMoney` are system commands).
Rejected: Dear ImGui or another GUI library for the game HUD (would not draw the
original's dialogs; ImGui stays for the editor and debug UI); a retained scene graph with
per-element GPU state; scissor rectangles per element (breaks batching).

## D-026 — 2026-12-15 — 1:1 with the original; enhanced features switchable per feature
Project rule: OpenEmery plays 1:1 like the original. Where that is not possible
because the original's internals are unknown and cannot be reproduced exactly (fire maths,
pathfinding), we build something better that keeps what scripts and players observe. Every
such feature, and every new behaviour (civilian cars yielding to sirens, sensible onlooker
placement), has a setting that switches between `legacy` and `enhanced` or turns it off, so
players can disable what breaks their mods and keep what they like. New features beyond the
original are not a goal right now. Gameplay that lives in the original's scripts is not
reimplemented in the engine: the engine runs those scripts faithfully
([legacy/behaviour.md](legacy/behaviour.md)).
Rejected: one global "classic/modern" switch (too coarse for mods that break on one feature
only); enhanced behaviour without a switch.

## D-077 — 2026-12-14 — Temperature-ramped flame absorption and billow-normal smoke
Critique of the initial fire visuals (`docs/fire-look-review.md`) showed three structural
causes behind uniform pale-cream spikes and flat dark smoke slabs: pure additive flame
blending stacked 5–10 quads into `pbr_neutral` desaturation, `particles.frag` multiplied
a single particle tint rather than mapping temperature per pixel, and `SmokeA`/`SmokeB`
left `G`/`B` unused at 128×128. Without adding passes or per-particle CPU state:
- **Multi-channel 256×256 particle textures:** `FlameA`/`FlameB` pack spatial temperature
  (`R`), turbulent filament ribs (`G`) and border-faded ragged coverage (`A`); `SmokeA`/`SmokeB`
  pack ambient cavity (`R`) and tangent-space billow normal XY (`G`, `B`) from heightfield
  gradients for per-pixel sun/fire shading in `particles.frag`.
- **Partial optical absorption in flames:** `FireLook::flame_absorption` sets premultiplied
  alpha inside the dense flame heart so overlapping layers converge to saturated amber/red
  instead of blowing out to cream (0 for pure radiative metal/gas); `particles.frag` maps
  pixel temperature along a curved `flame_tip` → orange mid → `flame_core` ramp and confines
  `flame_base` (gas blue, electrical arc) to the lower young zone.
- **Data-driven fire-type geometry cues:** `FireLook` gains `flame_spread`, `flame_speed`,
  `smoke_start` and `spark_color` so gas jets stay tight/fast, liquid pools wide, and
  electrical/metal sparks carry their own colour without shader branches per type.
- **Viewer `--fire-test <type|all>`** (plus `--fire-test-agent`, `--fire-test-event`)
  places repeatable, open-ground test fires at fixed time for visual verification.
Rejected: per-type shader variants or extra render passes (breaks the single-draw particle
budget); pure tone-mapper changes (would alter scene lighting); keeping pure additive flames
at lower brightness (loses daylight contrast against sunlit concrete).

## D-076 — 2026-12-14 — Extinguishing agents and fire reactions are data per agent
Project direction: agents are distinct (water, foam, powder, CO2...), and some
fail on the wrong fire (water on electrical or fat fires). Graphics and sound therefore
look every agent up in a table: `render::AgentLook` (jet colour, speed, gravity,
sizes, scatter, streaks; the cloud where it lands and the larger one over fire;
foam's blanket) and `audio::FireSoundSet::agents` (start, loop, monitor loop, on-fire
loop, volume, pitch). `AgentStream::spray` turns a jet into a wide spray (slower,
scattered mist, hissing higher). Foam leaves blankets on the surfaces it lands on:
patches on a 200-unit grid that grow while fed and decay over four minutes, drawn as
coloured projected marks with the soot marks. Two reaction events, which the logic
raises when an agent does not suit the fire: `FlareUp` (water on burning fat or fuel: a
fireball, steam, burning drops, an orange flash; the flashover whoosh lower) and `Arc`
(water on live equipment: a blue-white flash, sparks, smoke; the original's
`electricity01.wav`). Water stays the default in both tables, because old mods only use
water. The original has no foam, powder or CO2 sounds: foam reuses the water recordings
lower, powder and CO2 the one extinguisher pair (CO2 higher).
Rejected: hard-coded looks per agent in the shader or code (research values would need
code changes); reactions decided inside graphics or sound (they are fire logic; the
viewer's demo only stands in for it).

## D-075 — 2026-12-14 — Fire sound: clustered loops, events delayed by distance
`audio::FireSounds` turns the same `model::FireFrame` into voices. Fires are grouped by
a 1,500-unit ground grid; each cluster's sound is a crackle loop and a roar loop at its
area-weighted centre, mixed by the cluster's equivalent radius (the square root of its
summed burning area) and by the dominant fire type (`audio::FireVoice`: crackle, roar,
pitch, loudness). Only the `max_clusters` (10) loudest clusters at the listener get
voices; a playing cluster's score gets a 25 % bonus so that two similar clusters do not
swap voices back and forth. A big cluster near the listener spreads around them.
Explosions, collapses and flashovers play once after the time sound needs to reach the
listener (about 17,000 units per second), from 32 waiting at most. Hoses, monitors and
extinguishers loop at the nozzle, with a hiss where water hits fire. The sounds come in
a `FireSoundSet` that the caller fills (the viewer: the original files the engine names
itself, [formats/fire-sounds.md](formats/fire-sounds.md)); `synthesize_fire_sounds`
fills anything missing with shaped noise, so fire is never silent without game data.
Rejected: one voice per fire (100 fires would take 200 voices; the engine would
virtualize most, but the cost of positioning and sorting them remains, and distant fires
in one place sound like one fire anyway); distance-dependent cluster sizes (fires would
change clusters as the camera moves, restarting loops).

## D-074 — 2026-12-14 — Burn per instance: char and embers in the mesh shader
`GpuInstance` carries `burn` (char, 0–1) and `heat` (ember glow, 0–1)
(`InstanceSet::set_burn`). The mesh fragment shader chars the surface in blotches of 3D
value noise that grow with `burn`, darkens it with soot before that, and while `heat` is
above 0 adds a thin glowing band at the char front and sparse glowing cracks in the
char. No textures and no extra draws; instances that do not burn pay one branch.
Rejected: decals for char (do not follow complex models, cost draws); the original's
smut patches (`.smu`) alone (fixed soot spots, no char progression; they can still be
drawn as decals later).

## D-073 — 2026-12-14 — Fire lights: up to 16 lights, a budget, merged and flickering
`kMaxLights` rises from 8 to 16. `render::FireEffects` adds at most 8 fire lights on
High and 4 on Low, merging fires closer than 600 units into one light (weighted by
strength), picking the strongest by strength over distance, and flickering each with a
sum of sines. Point lights now fall off as window² / (d² + 0.01 range²), so a light
close to a surface has no hot spot. An explosion adds a short bright flash.
A shadow for the strongest fire light is not built yet (planned: a cached cube shadow on
High). Rejected: clustered lighting now (the light count is still small; the light list
stays the one place to change when it arrives).

## D-072 — 2026-12-14 — Scene distance target, soft particles in their own pass
The scene pass gets a second colour target: the distance from the eye (R16F, R32F where
R16F cannot be multisampled), cleared to 65,000 and resolved. The depth pre-pass,
opaque surfaces when the pre-pass is off, and alpha-tested surfaces write it; overlays,
water and detail do not. Particles are drawn after the scene pass in a single-sample
pass on the resolved HDR image, without a depth buffer: the fragment shader compares
its distance with the scene's to hide particles behind surfaces and to fade them where
they meet one. Scorch marks are projected decals rebuilt from the same distance. Heat
haze writes screen offsets (RG16F) in the same pass; the tone mapper offsets its lookup
by them. Rejected: sampling the MSAA depth buffer (SDL_GPU can neither sample nor resolve
multisampled depth); drawing particles inside the MSAA scene pass with depth testing (no
soft edges, and four times the fill cost of the large smoke quads).

## D-071 — 2026-12-14 — Stateless GPU particles, one draw for all fire
Every fire, smoke column, ember stream, hose jet, explosion and scorch mark is an
emitter of 176 bytes (`render::ParticleEmitterGpu`) in a storage buffer; a block table
names the emitter of every 16 particles. One instanced draw (6 vertices per particle)
computes each particle in the vertex shader from its emitter, its index and the time:
continuous emitters give birth at a fixed rate and particle 0 is always the newest, so
no particle state is kept and nothing runs on the CPU per particle. Counts are powers of
two; level-of-detail by screen size shifts birth indices (a coarser level keeps every
second particle, which grows to cover). A fixed budget (24,576 particles on High, 8,192
on Low) coarsens the farthest emitters first, then drops them. Premultiplied blending
lets added light (flames, embers, sparks: alpha 0) and smoke (alpha = opacity) share the
draw, sorted far to near by emitter. Looks are data (`render::FireLook` per
`model::FireType`) so that research values change numbers, not code. `--fire off|low|high`.
Rejected: CPU particles (per-particle work and uploads every frame); compute-shader
simulation with persistent buffers (state to keep, more passes, no gain for effects
whose motion has a closed form); the original's emitter XML as the primary look (its
textures and curves are tuned for its renderer; [formats/emitters.md](formats/emitters.md)
documents it for a later import).

## D-070 — 2026-12-14 — Fire's input to graphics and sound: `model::FireFrame`
Graphics and sound read one device-free description (`oe/model/fire.hpp`): fire
emitters (id, position, radius, intensity 0–1, smoke 0–1, `FireType`, inside), agent
streams (water, foam, powder, CO2; nozzle, target, flow, monitor, hits fire) and events
(explosion, collapse, flashover), plus a burn amount per instance (D-074). Fire types are
what eyes and ears tell apart (solid, plastic, liquid, gas, electrical, vegetation,
metal), not the legal fire classes. It lives in `src/model` so that `src/render` and
`src/audio` share it without depending on `src/sim`; the viewer fills it by hand
(`--fire-demo`, keys X, M, C, U) until the simulation's snapshot feeds it.
Rejected: render and audio reading `sim` types (couples them to the simulation's
internals and threads); separate inputs for graphics and sound (two translations of the
same state).

## D-065 — 2026-12-15 — Agents opt-in via declared `FireClass` alongside old mods (supersedes D-062)
`FireParams::agents_enabled` defaults to `1`, but agent rules consult only a fire's
*declared* `FireClass` (`std::optional<FireClass>` from `Specs/materials.xml` `fireclass`,
`.e4p` prototype/`FireChild` `FireClass`, `.e4m` `FireObject`, or `OEFire::SetFireClass` /
`SetFireValue(Class)`). Undeclared fires remain ordinary Class A (`Solid`) for agent
suppression and wrong-agent hazards while inferred `FireCategory` still drives heat, growth,
smoke and visuals, so unmodified mods using only water actions play unchanged. Declared
`Electrical` and `CookingOil` fires give water (`WaterJet`, `WaterSpray`) `0` power.
Setting `agents_enabled = 0` turns the system off completely: every agent acts like water on
Class A with all hazards disabled.
Rejected: inferring agent failures/hazards from legacy material names (breaks old mods that
only have hoses), or giving water non-zero suppression on declared electrical/grease fires.

## D-064 — 2026-12-15 — Viewer fire debug controls (`N` / `P`) and `IgnitionProgress` in `Snapshot`
`oe-viewer --sim` adds `fire_debug.cpp` (`N` to ignite the burnable object or map
fire under the cursor via `cmd::Ignite`, `P` to toggle a 3D debug overlay showing
heat release, smoke halo, ignition dose progress and burn status). `Snapshot`
adds `ignition_progress` (`FireSystem::write_ignition_progress`) so heated unburning
objects are observable across threads without exposing internal `FireSystem` state.
Rejected: adding new keys in `src/drivers/` or debug rendering in `src/render/`
(belongs to graphics/sound session).

## D-063 — 2026-12-15 — `OEFire` API as third generator source; engine-only script handles
`api/openemery/fire.json` defines `namespace OEFire` (`FIRECLASS_*`, `AGENT_*`,
`SetFireParam`, `GetFireParam`, `GetHeatRelease`, `GetIgnitionDose`,
`PushActionExtinguishWith`, `CutPower`, `CloseGasValve`) and is merged by
`tools/gen_legacy_bindings.py` after `em4-script-api.json` and `em4-script-api-extra.json`.
`LegacyScriptHost::set_simulation(sim::Simulation*)` attaches a simulation; `Actor`
carries hidden `(oe_id_, oe_kind_)` handles and `*List` classes carry `(oe_list_id_,
oe_list_gen_)` handles into a 4,096-slot host ring buffer so copied lists share handles
and stale handles read safely as empty, without polluting CINT memvar metadata.
Rejected: per-list heap allocations with reference counting (risks dangling handles in
CINT temporary-copy patterns), or exposing engine handles as script fields.

## D-062 — 2026-12-15 — `agents_enabled = 0` default for base/mod compatibility
`FireParams::agents_enabled` defaults to `0`: legacy water actions extinguish every
fire class (at `agents_off_water_factor = 0.5` off Class A) with wrong-agent hazards
disabled so unmodified original scripts play normally. Mods or modern scripts enable the
full 8-agent matrix and hazards by setting `agents_enabled = 1` (e.g. `OEFire::SetFireParam`).
Rejected: enforcing incompatible-agent explosions/electrocution on legacy water-only scripts
from day one.

## D-061 — 2026-12-15 — Calibrated `wall_factor = 0.35` and `burnt_out_fuel_fraction = 0.02`
Set `wall_factor = 0.35` (up from the `0.25` initial draft in D-033 research) and
`burnt_out_fuel_fraction = 0.02`. This originally matched `full_burned_at = 0.98`.
The [object damage threshold](fire.md#growth-radiation-spread-smoke--burnout) now differs
from the individual fire cutoff. At `0.25`, a
flashover room (`60 kW/m²` flame contact -> `15 kW/m²` across wall -> `2.5` net
`kW/m²`) needed 400 s to reach `Building` ignition (`1500 kJ/m²`), exceeding the
room's steady-burning window; `0.35` gives `21 kW/m²` (`~118 s`) so room flashover
reliably breaks through the exterior wall (observed at `225 s` in `one_family_house_i_01_floor`)
while detached `summerhouse01` 6 m apart remains safe without wind (`12.2 * 0.35 = 4.3 kW/m²`).
Rejected: lowering `cat.building.ignition_energy`, which would distort open-air building-to-building
spread spacing.

## D-060 — 2026-12-15 — Physical fire model replaces placeholder linear model (D-033)
`FireSystem` now runs the physical fire model designed in `docs/fire-research.md` (D-033):
18 `FireCategory` presets (`src/model/fire_data.hpp`), mod/base `Specs/materials.xml` relative
scaling clamped to `[0.25, 4.0]`, fireproof checks, `t²` growth (`1.5×`), burnout (`3.0×`),
inverse-square radiation + contact flux + wind (`m/s -> km/h`), ISO 13571 smoke FED and SFPE
thermal dose on persons (`mask_heatres = 800`), no vehicle auto-explosions, 8 extinguishing
agents (`WaterJet`..`WetChemical`), knockdown + overhaul cooling + Class B blankets, wrong-agent
hazards (cooking-oil boil-over, metal blasts, jet oil spread, electrical shock, indoor CO2
asphyxiation, live gas cloud explosion) and pressurized gas BLEVE + cooling reversal.
Every constant and per-category/per-agent property lives in `FireParams`.
Rejected: keeping the ad-hoc `combustion` / `heatoutput` linear placeholder.

## D-033 — 2026-12-14 — Fire balance: realistic pace, no exploding cars, agents per fire class
The balance of fire was set by project decision (details and sources in docs/fire-research.md):
fire grows and spreads 1.5× faster than in reality, fuel burns out 3× faster, and
extinguishing takes as long as in reality, because fighting the fire is the game; units
move at real speed. Cars never explode on their own. Extinguishing agents (water jet and
spray, foam from vehicle tanks, powder, CO2, wet chemical, D powder) work per fire class,
and a wrong agent has a realistic consequence (fireball, flare-up, electric shock) after a
warning. Old mods without agent units get water that works on everything (half power
outside class A, no hazards), so script-made penalties are not doubled. Mods' timing
values count relative to the base game's, clamped to 0.25×–4×. Persons' `heatres` is a
thermal burn dose; smoke dose follows ISO 13571; masks have no air limit.
Rejected: one time factor for everything (fire would outrun real-speed units, or
extinguishing would take seconds); the original's exploding cars; using mods' timings as
absolute seconds (base houses would burn 5 minutes, BFERF houses 50); ignoring them.

## D-025 — 2026-12-14 — M5 is about making the script API work; fire first, compatible but more advanced
Project direction: the main goal now is that the legacy script API actually
works, which needs the core systems behind it. Core logic matches the original game
wherever scripts or players can observe it. Fire comes first and goes further than the
original (more physical burning and spread, better graphics) while staying 100%
compatible with mods: the states and transitions the script API exposes (energy, burn
status, burning children, extinguishing) behave as in the original. Work is split into
three parallel sessions along the boundaries in [fire.md](fire.md): logic (with the
script API), graphics with sound, and real-world research whose proposed values
maintainers approve. Fire follows real fire behaviour closely enough to work as a
rough training tool, balanced as a game.
Rejected: a fire model of our own whose script-visible states differ (breaks mods);
copying the original's simplistic fire unchanged (misses the visual and gameplay goal).

## D-032 — 2026-12-14 — Depth pre-pass before the scene's shading
The scene pass first draws the opaque surfaces' depth only (a fragment shader that
does nothing), then shades them with depth test EQUAL and no depth writes, so the
lighting and the shadow sampling run once per visible pixel instead of once per
overlapping surface. Alpha-tested surfaces are not in the pre-pass (their shader must
run to discard), and are shaded as before. Mesh vertex shaders declare
`invariant gl_Position` so that both passes compute the same depth (MSL 2.1 for
`[[invariant]]`). `RendererConfig::depth_prepass`, `oe-viewer --depth-prepass on|off`;
on by default. It is the fix recorded in docs/shadows.md for the cost of shadow
sampling on overdraw; numbers in docs/performance.md (without shadows it does not
pay; the measurement with shadows is still to be done, and may turn it off by default).
Rejected: a pre-pass that includes alpha-tested surfaces (doubles their texture work
for little coverage in our maps); sorting front to back instead (the instanced draws
are grouped by mesh; sorting would break the batching).

## D-031 — 2026-12-14 — Decals and detail polygons: world-space batches by texture
Decals and detail polygons (stored ready to draw in the map, docs/formats/e4m.md)
are copied into world-space vertex buffers at load, grouped by layer, texture and
8192-unit cell (`render::OverlayBatcher`): KH freeplay's 308 decals and 474 detail
polygons (496,000 triangles) become 291 meshes, one instanced draw each, culled by
cell. No draw per decal and no projection at run time.
- **Decals** blend by alpha over the ground, lit and shadowed like other
  surfaces, without writing depth. Changed on 2026-12-29: they are drawn before the objects, not over
  everything opaque, because they lie about 8 units above the ground and covered feet, tyres and flat
  objects ([presentation.md](presentation.md) "Map markings and object depth").
- **Detail polygons** are detail maps: they multiply what is under them by twice
  their texture (mid grey changes nothing), faded by the vertex alpha (blend
  destination color times source color; no lighting of their own since the surface
  under them is lit). Drawn before decals.
- **No z-fighting at any distance**: overlays are drawn as if closer to the camera by
  0.2% of their distance, at least 0.5 units (in the vertex shader, on the reversed
  depth value). A fixed depth bias fails with reversed infinite depth: what it is
  worth in world units grows with the square of the distance.
- `oe-viewer --decals on|off`, key B.
Rejected: projected (deferred) decals (the original's are geometry, and projection
needs a depth copy and per-pixel matrix work); a draw per decal (8,908 decals in the
corpus); hardware depth bias (see above).

## D-030 — 2026-12-14 — Water: the original's liquids, shaded as water
The renderer and simulation share `model::liquid_surface`. Closed liquid
outlines use ear clipping or the even-odd rule for a self-crossing outline.
[Open rivers](formats/e4m.md#liquids-0x20) use cross sections along the
centreline. Both preserve the authored heights. Water is drawn after everything else with
premultiplied blending by `water.frag`:
- **The original's look as the base**: the effect named by the liquid in `shader.vsf`
  gives the texture and how its two layers scroll. The liquid textures are very dark
  (the original lit them twice over and added an environment pass), so the viewer
  scales them to a body color of fixed brightness, keeping their hue, and gives
  nearly grey ones a river green-blue.
- **Added**: waves from a generated tileable normal map (`render::build_wave_normal_map`,
  sums of cosines with integer wave vectors), two layers (three on High) drifting
  with the flow; Fresnel (Schlick, F0 0.02) between the water's body and the
  reflected sky (a gradient from the fog color, the hook for a real sky later); GGX
  sun highlight; sun shadows on the light inside the water and on the highlight.
- **Depth from the terrain**: the terrain's heights go to the GPU once
  (`render::build_height_texture`, R16 UNORM); the shader knows the water's depth
  per pixel, so shallow water is clear and shows the ground, deep water takes the
  liquid's color (absorption, `exp` of path length), and the edge fades out over
  10 units instead of cutting the terrain. On High, foam in the last units.
  This needs no depth pre-pass and no copy of the scene's depth.
- **Quality** `render::WaterQuality` Off / Low / High (`oe-viewer --water`, key H).
  Reflections of the scene (SSR or planar) and refraction are left for later levels.
- The original's vertex waves are not reproduced: the polygons are coarse (a few
  dozen points per river) and the normal map gives the motion.
Rejected: a flat textured plane (the original's own look, reads as "bare ground"
in a modern renderer); reading depth from a copy of the depth buffer (costs a
resolve of the multisampled depth every frame; the terrain is the only thing under
water that matters).

## D-024 — 2026-12-14 — NPC traffic from spawn points; stuck NPC vehicles are removed
Traffic is made by the map's spawn points (typed as `model::MapSpawnSettings`), which
the simulation runs itself (`SimSetup::traffic`): spawned objects follow their path
and are removed at its end. Parked vehicles never drive. NPC vehicles that stand 30 s
while following a path (spawned or placed, never owned by a player) are removed.
Vehicle sizes come from the prototypes' models, read by
`codec::legacy::vehicle_sizes` and handed in as a table.
- **Why.** Play observation: vehicles come from spawners, parked vehicles never start
  driving, stuck NPC vehicles should be removed but never the player's. Spawning in
  the simulation keeps it deterministic and the same for every client; views follow
  the snapshot's list of traffic alive.
- **Rejected.** Sending parked vehicles to random destinations (the first traffic
  test: wrong, and it jammed). Spawning from the viewer (not replayable, not
  networked). Computing sizes in `sim` (it would need the legacy model format).

## D-023 — 2026-12-14 — Typed street widths, path modes and terrain types
`model::MapEntity` gains `widths` (streets: one value per point, as stored) and
`path_mode` (paths); the `.e4m` codec reads and writes them instead of keeping them as
hex in `extra` (round trips stay byte-exact). `model::TerrainTypes` holds
`Specs/terrain.xml` (speed factor per type and mover class, `MoverClass` numbered as
the legacy `TerrainClass`), read by `codec::legacy::read_terrain_types`.
- **Why.** The simulation needs them; code outside `codec/legacy/` must not parse
  legacy bytes. Whether the stored street width is half or full is decided in one
  function, `sim::street_half_width()`, so a correction is one line.
- **Rejected.** Reading them in `sim` from `extra` (legacy knowledge outside codecs).

## D-022 — 2026-12-14 — Legacy script host: one CINT per process, original preprocessing, contained errors
How `src/script` (M4) runs the original `.script` files.
- **One host per process.** CINT keeps all its state in globals, so there is one
  `LegacyScriptHost` at a time (`create` refuses a second). It runs on the thread that
  calls it (the sim thread, see architecture.md). Scripts share one dictionary; each
  script gets its own namespace, so equal names in two scripts do not clash.
- **Preprocessing as the original does it.** The original rewrites `object Name : Base`
  to `class CLASS_Name : public Base`, adds a global instance `CLASS_Name Name;` and
  passes `("CLASS_Name", "Name")` to the base constructor; the file is wrapped in a
  namespace that defines `PROCESS_ID` (seen in its `.pscript` cache files, see
  docs/formats/pscript.md). We do the same and keep every line where it was, so CINT's
  line numbers are the file's. Supersedes the `object` → `struct` rewrite of D-009.
- **Errors are contained.** A script that fails to load is unloaded again; an error in
  a call ends that call with an error result and the interpreter is reset. Calls
  through null (or never-constructed) engine objects are refused by the bindings, not
  executed. A watchdog stops a call after `call_time_limit_ms` (default 5 s): CINT asks
  it on every backward jump.
- **CINT's whole-function bytecode compiler is off** (`G__optimizemode(3)`, loops are
  still compiled). Level 4 crashes on 64-bit with base game scripts (`Aim.script`);
  levels 0 to 3 run them. The interpreter is fast enough for now; revisit with
  measurements in M5.
- **Process-wide signal handlers** that CINT installs are put back after its start.
- Not sandboxed: scripts are C++ and can reach memory through pointers, as in the
  original. The bindings check what they can (null and small addresses).
Rejected: one CINT per script (CINT cannot be instantiated twice in a process);
running scripts unpreprocessed (objects would not exist, `PROCESS_ID` undefined).

## D-021 — 2026-12-14 — Script API bindings: our own generator writes CINT dictionaries
`tools/gen_legacy_bindings.py` reads `api/legacy/em4-script-api.json` (the SDK) plus
`api/legacy/em4-script-api-extra.json` (what scripts use that the SDK lacks, each with
evidence) and writes `src/script/generated/`: a C++ header of the API
(`oe::legacy_api`), a neutral stub for every function, the CINT dictionary (the setup
functions and call wrappers `makecint` would write) and a table of every function with
a call counter. `src/script/legacy_api_implemented.txt` lists the functions that have
a real implementation (in `src/script/src/api/`); everything else stays a stub that
counts its calls and returns a neutral value (0, false, empty string, a neutral object).
M5 replaces stubs one at a time by adding to that list.
Reasons: `makecint` needs CINT's preprocessor setup, cannot express our neutral stubs,
null checks and call counters, and is not part of our build (D-015). A Python
generator is small, runs anywhere, and its output is committed so the build needs no
Python. Rejected: Reflex/Cling dictionaries (not CINT 5), hand-written bindings
(1,354 functions).

## D-020 — 2026-12-14 — Audio: own mixer on SDL3 audio, stb_vorbis, virtual voices
The audio engine (`src/audio`, `drivers::AudioDevice`), built to D-013: cheap,
never crashing on bad files, better sound than the original without much CPU.
- **Backend: SDL3 audio with our own mixer.** SDL3 is already the platform layer;
  `drivers` opens one float-stereo stream on the default device (WASAPI, Core Audio,
  PulseAudio/PipeWire) and SDL converts to the device's format. Mixing,
  positional sound, priorities and streaming are ours, in `src/audio`, with no
  platform code, so they are unit-tested offline. Rejected: miniaudio (a second
  device layer next to SDL and a large dependency whose mixer we would not use),
  OpenAL Soft (LGPL, its own voice model and threading).
- **Decoders:** WAV is our own code (`codec/audio`, bounds-checked; PCM 8–32-bit,
  float, `WAVE_FORMAT_EXTENSIBLE`). Ogg Vorbis uses **stb_vorbis** (public domain or
  MIT) from the stb package we already fetch (D-014): no new dependency; the system
  stb is used only if it has `stb_vorbis.c`. Every corpus file is Vorbis
  (docs/formats/audio.md); Opus (D-006 names it as a native format) would need
  libopus and waits until a native asset needs it. Rejected: libvorbis/libogg (two
  more dependencies for the same result), dr_wav (our reader is small and follows
  our ByteReader rules).
- **Threads.** The device's callback thread runs the mixer: no allocation, lock or
  wait (checked: `oe-sound bench` counts 0 heap allocations in it). The game thread
  talks to it only through a lock-free single-producer queue of small commands
  (`core/spsc_queue.hpp`) and gets "voice ended" events back the same way; a sound's
  samples are released on the game thread after that event, never on the audio
  thread. Music streams decode on the engine's own streaming thread into ring
  buffers of about one second.
- **Voices.** Up to 1,024 playing voices, of which the 64 with the highest priority,
  then the loudest at the listener, are mixed each 256-frame block (5.3 ms); the rest
  are virtual (they keep time, cost about 1/40 of a mixed voice) and fade in and out
  over one block when they change sides. Hundreds of map and unit sounds stay cheap.
- **Sound quality** at small cost: 4-point Hermite resampling from every source rate
  (8–96 kHz) to 48 kHz (the original mixed at 22,050 Hz), parameters ramped per block
  (no zipper noise), equal-power panning, inverse-distance attenuation that fades to
  zero at the max distance, Doppler from source and listener velocities, a spread
  control (a stereo ambience keeps its stereo image around the listener), and a peak
  limiter on the master so many loud voices compress instead of clipping. Reverb by
  environment and occlusion come later and plug in per voice and per bus.
- **Map ambience** is played as areas (`audio::AmbientField`): the sound surrounds
  the listener inside its polygon and narrows to the nearest point of the polygon
  outside, as the original's Sound entities suggest.
- Rejected: decoding every sound to float (twice the memory; samples stay 16-bit and
  are converted while mixing), a mixer thread of our own feeding SDL (one more hop
  of latency for no gain), mixing every voice (cost grows with the map instead of
  with what is audible).

## D-019 — 2026-12-14 — Navigation: a road graph for vehicles, a terrain grid for people (first step)
Vehicles route on a graph built from the map's streets (A*); people on a grid of
64-unit cells typed from the area grid, the map's areas and the streets (A* with
line-of-sight smoothing). Aircraft fly straight. Details in [sim.md](sim.md).
- **Why.** The original's vehicles follow streets and people walk over terrain and
  around obstacles (play observation, [legacy/engine.md](legacy/engine.md)). The streets are
  in the map; a grid from data we can already read gives working movement now. Both
  searches reuse buffers: no allocation per search, about 0.02 ms per route on KH.
- **Rejected for now.** A navigation mesh right away (needs object footprints and
  a mesh builder; planned next, see sim.md); flow fields (good for many units to one
  goal, but each unit has its own goal here).
- **Consequences.** People walk through buildings until object footprints and the
  mesh come. The road graph ignores barricades and gates (open question).
- **Vehicle traffic (same day, after watching KH).** Vehicles collide (capsule
  bodies), queue single file, pass only parked vehicles, back up out of tight turns,
  and take junctions one at a time (an all-way stop). Last resort against gridlock:
  a vehicle jammed for 8 s passes through the one driving vehicle in its way.
  **Why:** the first version piled cars into heaps at junctions and spun them in
  circles round unreachable points. **Rejected for now:** traffic lights and right
  of way (how the original does it is an open question), and full local avoidance
  (planned with the navigation mesh).

## D-018 — 2026-12-14 — Commands: a variant of plain structs with a binary encoding; legacy action queues
`sim::Command` is a `std::variant` of small structs naming objects by `ObjectId`,
sent with the issuing player (`CommandMessage`). `encode`/`decode` write a compact
little-endian form (type byte, issuer, fields in order); decoding refuses unknown
types, out-of-range enums, non-finite numbers, oversized strings and lists, and
truncation. Movers keep legacy-style action queues filled in the legacy
`ActionInsertMode`s.
- **Why.** One protocol for UI, scripts, AI, network and replays (architecture). The
  variant gives exhaustive handling at compile time; the field lists are written
  once for both directions, so encoding and decoding cannot disagree. Legacy scripts
  map onto the queues directly (`PushActionMove` with an insert mode).
- **Rejected.** Virtual command classes (allocation per command, no exhaustiveness
  check); a schema compiler such as protobuf or flatbuffers (a dependency and a
  build step for a few dozen small structs; can come later if the protocol must be
  read by other programs).

## D-017 — 2026-12-14 — Simulation core: flat arrays, stable ids, 20 Hz fixed tick on its own thread
`src/sim` keeps objects in flat arrays (structure of arrays) found through a hash map
from a stable 32-bit `ObjectId` (map ids kept; new objects get the next id). Moving
objects have a `Mover`, sorted by id. `Simulation::tick()` runs at a fixed 20 Hz;
`SimRunner` runs it on a thread of its own and publishes immutable snapshots from a
reused pool; the renderer interpolates between the last two.
- **Why.** Determinism and replays need a fixed step; 20 Hz is the low end of the
  20–30 Hz target and leaves 50 ms per tick (the movement of KH's 1,672 movers costs
  0.2 ms). Snapshots let the renderer read without locks while the next tick runs.
  Sorted ids make snapshots comparable in one pass. Flat arrays keep the hot loops
  cache-friendly without a library.
- **Rejected for now.** An ECS library (EnTT, named as an option in
  architecture.md): the first systems are few and the layout is easy to move to one
  later; adding a dependency is its own decision. Locking the world for the
  renderer (stalls both sides).
- **Consequences.** `sim` depends only on `core` and `model`. Systems such as fire,
  physics and scripts plug into `tick()` later; parallel systems come with the job
  system.

## D-016 — 2026-12-14 — Sun shadows: a run-time cache of static shadows plus a per-frame dynamic layer
Design and answers to design questions in [shadows.md](shadows.md).
- **Decision.** Static shadows are rendered at run time into a cache and kept until
  something changes; nothing is baked into files. The cache is a clipmap of square,
  world-aligned windows around the camera's focus (High: six 2048² levels, level 0 is
  31 m with 1.5 cm texels, the last covers the map; Low: five 1024² levels), addressed
  toroidally, so camera movement renders only newly exposed tiles. Static changes
  invalidate the tiles under the caster's shadow; a sun change (quantized to 0.5° or 1°)
  is baked into a second copy over several frames within a tile budget, then
  cross-faded. Moving casters (vehicles, people, anything skinned) are drawn every frame
  into a separate dynamic layer with the same windows, culled per level to where their
  shadows can be seen; the shader takes the darker of the two layers.
- **Why.** Most of a map is static and the sun moves slowly, so a cache turns the
  heaviest pass into a one-off cost, frees the per-frame budget for higher resolution
  and softer filtering, and gives stable (world-locked) texels. Measured on KH freeplay:
  see docs/performance.md.
- **Rejected.** Per-frame cascaded shadow maps (re-draw every caster each frame:
  about 4M triangles per frame on KH); virtual shadow maps (need GPU-driven paging and
  indirect drawing we do not have yet; the tile cache is a step toward them); baked
  lightmaps (no time of day, a bake step per map); copying the cache into one map per
  frame (a full copy per level costs more than a second texture read); a separate
  terrain horizon map (terrain is in the cache, whose coarsest level covers the map).
- **Consequences.** About 240 MB of video memory at High, 50 MB at Low. `InstanceSet`
  knows each instance's mobility and whether it casts shadows, and records static
  changes. Future mesh LODs must pick their LOD per cache level, not per camera distance.
  Local-light shadows are a separate, later system.

## D-015 — 2026-12-14 — CINT is vendored in `third_party/cint`, pruned and patched
CINT 5.18 (ROOT `v5-34-00-patches`), MIT license (compatible with GPL-3.0-or-later),
built by our CMake as the static library `oe::cint`. Only the interpreter library is
kept; the import commit holds it unmodified, and every OpenEmery change is listed in
[third_party/cint/README.md](../third_party/cint/README.md) (LLP64 port for 64-bit
Windows, source hook, watchdog, error API, fixes for crashes found with the game's
scripts). Reasons: no package manager ships CINT 5; we must patch it (64-bit
Windows, crashes, containment); upstream is frozen, so there is nothing to track.
Rejected: fetching ROOT at configure time (huge, needs patches anyway), a git
submodule of ROOT (same), CINT 7 / Cling (different dialect, see D-004).

## D-014 — 2026-12-14 — Renderer: SDL_GPU, offline shaders, instanced and culled drawing, GPU skinning, linear HDR
For M3 (`apps/oe-viewer`) and the game after it. Built to the priorities of D-013
(performance and stability first, then visuals that cost little); measured with
`oe-viewer --benchmark` on KH `freeplay` (see docs/roadmap.md).
- **Modules.** `render` holds everything that needs no GPU and is unit-tested without
  a display: meshes laid out for drawing, the instance set and culling, clip sampling,
  morph playback, terrain geometry, cameras, frame and light parameters, BC decoding.
  `drivers` holds the SDL3 / SDL_GPU renderer behind `oe::drivers::Renderer` (handles,
  no SDL types in its header); it is the only code that includes SDL. Legacy lookup
  rules (texture fallbacks, prototype children) stay in the viewer app until an
  `assets` layer exists.
- **Data-oriented scene, culled on the CPU.** `render::InstanceSet` keeps every
  placed mesh in flat arrays sorted by mesh (transform, world bounding sphere, bone
  palette). Each frame one pass tests the spheres against the view frustum and writes
  the visible instances, grouped by mesh, into a `DrawList` (64 bytes per instance).
  The same arrays can be uploaded for GPU culling later. Terrain is split into its
  256 chunks, each a mesh that is culled on its own.
- **Batched, instanced drawing.** Each (mesh, material) pair in view is one
  instanced draw, so the draw count follows the distinct meshes in view, not the
  objects (KH freeplay: about 500 draws for about 1,500 visible instances). Draws are
  bucketed static/skinned × opaque/alpha-tested; static meshes are packed into large
  shared vertex and index buffers, so buffers are rarely rebound and later
  GPU-driven (indirect) drawing can reach all geometry. Per-frame data (instances,
  bones) goes through transfer buffers that are reused every frame: no allocations in
  steady state (checked by the benchmark's allocation counter).
- **GPU skinning** in the vertex shader, straight from D-011: every vertex keeps up to
  four influences, each with its position and normal in the bone's space, and the
  shader sums weight × bone × position. Bones come from one storage buffer of
  model-space palettes; each instance names its palette, so all people of a model
  share the bind pose, and per-person animation is a palette each. Vertices with
  more than four influences keep the four strongest (renormalized). The CPU skinning
  function stays as the reference for tests and bounds.
- **Linear HDR.** Scenes render into an RGBA16F target (4× MSAA where supported);
  color textures are sampled as sRGB, so lighting happens in linear space; a final
  pass applies exposure and the Khronos PBR Neutral tone curve (keeps the original
  art's colors up to about 0.8, rolls off highlights without hue shifts) and encodes
  sRGB. All lighting is in one shader file (`lighting.glsl`): a light list (up to 8
  directional, point or spot lights per frame), hemisphere ambient, fog, and one
  `evaluate_lighting` function, with marked hooks for shadow maps
  (`light_visibility`) and ambient occlusion (`ambient_light`). Clustered lights,
  shadows, SSAO and bloom plug in there without changing materials. Materials are a
  small format-free description (`render::Material`: texture, alpha test, unlit,
  color) that legacy data maps to; the original `.vsf` shaders are not emulated.
- **Shaders** are written once in Vulkan GLSL (`src/drivers/shaders`) and compiled
  offline by `tools/compile_shaders.py` (glslangValidator to SPIR-V, spirv-cross to
  MSL) into a committed header, so building needs no shader tools. The script checks
  SDL_GPU's resource layout, renumbers the MSL buffers the way SDL_GPU binds them, and
  writes each shader's resource counts. Consequence: the GPU backends are Metal
  (macOS) and Vulkan (Windows, Linux); D3D12 would need DXIL. Rejected:
  SDL_shadercross (pulls DXC and SPIRV-Cross into the build), hand-writing MSL and
  SPIR-V separately (two copies drift).
- **Loading off the render thread.** Worker threads read and parse models,
  textures, animations and prototypes into shared CPU caches (each file once); the
  render thread uploads what is ready within a time budget, so a map's window opens at
  once and objects stream in, nearest first. Anything missing or broken is logged
  once and drawn as a placeholder (a checker texture, a box at the object's stored
  bounds); exceptions from bad data are caught per asset.
- **Dependencies:** SDL3 3.4.16 (zlib license) and stb_image / stb_image_write
  (public domain or MIT; PNG, JPEG, TGA, BMP textures of mods and PNG screenshots).
  Both: system package first, else a pinned download checked by SHA-256. SDL3 is only
  needed with `OE_BUILD_VIEWER` (default on).
- Reversed-depth infinite projection with a 32-bit float depth buffer (maps are 32 km
  wide, cameras get close); no back-face culling (the data's winding is not
  consistent) and normals turned towards the camera. Screenshots (`--screenshot`)
  render the same frame offscreen and download it, so rendering can be checked
  without a window, e.g. over a remote shell on the reference desktop.
- **Not available:** GPU timestamps (SDL_GPU has no timer queries). The benchmark
  reports CPU time and the time spent waiting for the swapchain, which is where a
  GPU-bound frame shows.
- Rejected for now: GPU culling and indirect drawing (CPU culling of 18k instances
  takes about 0.2 ms; the data layout is ready for it), bindless textures (SDL_GPU has
  none), per-object draw calls (what the first version of the viewer did: one draw
  per mesh per material for every placed mesh regardless of visibility).

## D-013 — 2026-12-14 — Performance and stability first, then visuals
Project priorities among engine qualities: performance and stability
first; great visuals second (re-imagined lighting, better shadows, better sound),
without a large performance cost. The visual target is later, but the renderer is
built from the start for it: linear HDR with tone mapping, lighting through one
light list, legacy materials mapped to a material description (no `.vsf`
emulation), batched and instanced drawing, GPU skinning, measurement in every
renderer app. Details: docs/performance.md, docs/presentation.md.
Rejected: a simple renderer first and a rewrite for the visual target (the
renderer's data layout is hard to change later); emulating the original `.vsf`
multi-pass shaders (slow, and it locks us into the old look).

## D-012 — 2026-12-14 — Binary legacy layouts are written once, for reading and writing
The `.e4m` codec describes the layout once, as templates over an archive type: an
`In` archive reads each value into the model, an `Out` archive writes it from the
model. Reader and writer cannot drift apart, and the byte-exact writer comes almost
for free, which proves the reader keeps every byte. Unknown values live in
`extra` property nodes (raw blocks as hex strings) so an editor can save maps it
does not fully understand. Rejected: a separate hand-written writer (twice the code
and a second place for layout mistakes), and keeping only the understood fields
(an editor would silently drop data from mod maps).

## D-011 — 2026-12-14 — Mesh model keeps per-bone local vertex positions
`.v3o` stores a skinned vertex once per influencing bone, in that bone's local space,
and no bind pose (the rest pose comes from the `.vmo` `BindPose` clip). The
`oe::model::Mesh` keeps exactly that (`SkinInfluence::local_position`) instead of
converting to the usual "model-space vertex + inverse bind matrices": the
conversion needs the animation, which the mesh codec does not have, and would lose
precision. A renderer can skin from local positions directly (sum of weight × bone
pose × local position), or the asset layer can bake bind-space data once mesh and
animation are both loaded.

Also decided: model readers for legacy formats are **lenient** where mods ship broken
files (skip and warn; `.v3o`, XML), and **strict** where every known file is clean
and a writer reproduces it byte for byte (`.e4p` binary, `.vmo`, `.smu`). Strict
readers fail on unknown values so that a mismatch is found instead of silently lost.

## D-010 — 2026-12-14 — Prototypes read into a generic PropertyTree; pugixml for legacy XML
- `oe::model::PropertyTree` (`PropertyDocument`/`PropertyNode`) is the lossless model
  for prototype-like data: named nodes, ordered typed properties (int32, float,
  string), children. Both `.e4p` encodings and the legacy XML files read into it.
  A typed `Prototype` view with a schema comes later and reads from the tree, so
  unknown or mod-specific keys are never lost.
- Values from XML stay strings; typed accessors convert on demand (C locale).
- The legacy XML reader uses **pugixml** (MIT): it is fast and, like TinyXML in the
  original engine, accepts several root elements, duplicate attributes, a bare `&`
  and `--` in comments. Rejected: a strict parser (mod data would fail), our own parser
  (no benefit).

## D-009 — 2026-12-14 — CINT confirmed on arm64; bindings generated from the API model
The spike in [spikes/cint/](../spikes/cint/README.md) ran EM4-style scripts in
CINT embedded in a C++20 host on Apple Silicon, including compiled base classes,
the helper-call quirk, and host→script calls (~1.2 µs). CINT is MIT-licensed
(compatible with GPL-3.0). Consequences:
- The legacy host's CINT dictionaries are generated by our own tool from
  `api/legacy/em4-script-api.json`, not by `makecint`, so we control every stub.
- Variadic API functions get stubs that format CINT's typed argument list
  themselves; CINT's stack-copy varargs is never used (it fails on arm64).
- The host preprocesses scripts: `object Name` → `struct Name`.
- CINT is built as an isolated third-party library (gnu++98/gnu89) behind a
  small facade; engine code never includes CINT headers.
Resolves the open points of D-004 (license, 64-bit behaviour).

## D-008 — 2026-12-14 — No original save games, no network compatibility
Project decision: only maps and mods must load. Old saves and play against the
original game are out of scope. Frees the sim and net design entirely.

## D-007 — 2026-12-14 — Server-authoritative multiplayer with pluggable control policy
See [architecture.md](architecture.md#multiplayer). Rejected: deterministic
lockstep (interpreted scripts and float behavior across compilers make
bit-exactness unrealistic). The original "only the owner controls a unit" rule
is kept as the `legacy` policy, optional.

## D-006 — 2026-12-14 — Native formats: TOML, glTF, KTX2, Ogg
See [architecture.md](architecture.md#new-formats-native-codecs). XML is kept only
for reading and writing legacy files. Rejected: YAML (ambiguous typing,
whitespace-sensitive), JSON for hand-edited files (no comments), XML (verbose,
the original's UTF-16 XML is what we are leaving).

## D-005 — 2026-12-14 — UTF-8 everywhere internally
Legacy encodings (UTF-16LE XML, Windows code pages) are converted inside legacy
codecs only. Text rendering uses FreeType + HarfBuzz so all scripts render.

## D-004 — 2026-12-14 — Legacy scripts run on embedded CINT
The original `Em4.exe` embeds CINT (CERN ROOT's C/C++ interpreter) to run
`.script` files. Embedding CINT gives the same dialect and quirks. Rejected:
Cling/Clang JIT (stricter than CINT: rejects sloppy code mods rely on; large),
writing our own C++ interpreter (huge, never quite compatible).
**Open:** confirm CINT's license allows embedding in our license; confirm
which CINT version the game uses and that a 64-bit build behaves the same.

## D-003 — 2026-12-14 — License: GPL-3.0-or-later
Like OpenTTD, OpenMW and OpenRCT2: keeps forks open, standard for game
reimplementations. Mods are data and scripts interpreted by the engine and are
not affected by the engine's license. Rejected: MIT (allows closed commercial forks).
`LICENSE` holds the official GPLv3 text (added 2026-12-14).

## D-002 — 2026-12-14 — C++20, CMake, SDL3; GPU through SDL_GPU first
C++ because the mod API and CINT are C/C++. SDL3 for window, input and audio
devices. SDL_GPU uses Vulkan on Windows/Linux and Metal on macOS, so we get
Vulkan without maintaining MoltenVK. The `drivers` layer hides it, so a raw
Vulkan backend can replace it later if profiling shows a need.
Other libraries: Jolt (physics), miniaudio, pl_mpeg (original `.mpg` videos),
pugixml (legacy XML), Dear ImGui (editor, debug UI), zlib/miniz.
Rejected: Rust (FFI friction with a C++ script API), raw Vulkan from day one
(large up-front cost before anything is visible).

## D-001 — 2026-12-14 — Model / codec / driver architecture
Format-independent model types; codecs convert files; drivers wrap platforms.
Required because file formats, encodings and protocols will keep
coming up and must not leak into game logic. See [architecture.md](architecture.md).

## D-092 — 2026-12-16 — Interface text in the system's fonts
The games' bitmap fonts lack most accented letters (KH's Czech showed as "?"), so `oe-viewer`
draws the interface with the installed Arial, Arial Black or Tahoma (Liberation Sans or DejaVu on
Linux), which those bitmaps are renderings of. Each face is sized from the bitmap font it replaces
(capital height, baseline, cell padding), so layouts stay; rasterized at twice the size with
stb_truetype. Without any of these fonts the bitmap font is drawn. Added by project decision.
Rejected: composing missing letters from the bitmap glyphs; shipping a font file.
