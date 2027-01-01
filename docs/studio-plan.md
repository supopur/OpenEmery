# Studio plan: photo mode, replays, clips and video export

Status 2027-01-01 (D-200): **photo mode, recording, replays, Studio and export are built** (macOS checked;
Windows and Linux not compiled yet). Feature list agreed with the maintainer. How players use it:
[game.md](game.md#photo-mode-and-studio).

Not built: many samples for photo mode's stills (stage 4; export has them), headlights and lit windows forced on
or off. The preview plays music only at normal speed.
Blood, debris, foam and tracks from before a jump are missing after it.

Three parts:

- **Photo mode**: a free camera with a real lens, inside a running game.
- **Replays**: the game remembers the last minutes; the player saves them.
- **Studio** (`oe-studio`): films replays with keyframed cameras, weather, light and time, cuts the
  clips together and writes a video.

## 1. Decisions

| Topic | Decision |
|---|---|
| Where | Studio is a program of its own, `oe-studio`, and an entry **Studio** in `oe-game`'s main menu. Like `oe-viewer`, it is a thin program over the linked `oe_gameplay` library; the menu calls the same function in its own window. Not in `oe-editor`: that links only `oe_view`, without the drawing of a live game (crews, fire, hoses, combat). |
| Photo mode | Inside the game, since it photographs what is happening now. |
| Freezing | Local only. In multiplayer the simulation runs on for everybody and only this player's picture stands still. Single-player pauses, as under the Esc menu. |
| Recording | Off by default. Settings get a page **Studio** that switches it on. Photo mode works without it. |
| Interface | Native, `oe::ui::modern::Kit`, in the style of the new menus. No HTML, no ImGui. |
| Stills | PNG only. |
| Video | H.264 and AAC in MP4 through the system's encoder on macOS and Windows; no video library is shipped. Linux uses an installed `ffmpeg`. A PNG sequence with a WAV works everywhere. |
| Game state | Studio changes only the picture: weather, light and time are overridden in the view, never through commands. |

**Not planned:** sharing replays; gamepads; files or scripts of mods for Studio; ISO; EXR; panoramas;
watermarks; posing units; wipes and glitch transitions; beat markers; 120 fps or 8K video; GIF, WebM;
an export queue.

## 2. Features

**Photo mode**
- Free camera with roll, lens 14 to 400 mm, orthographic view.
- Step through time a tick at a time.
- Depth of field from f/1.2 to f/22. Focus by click, by distance or locked on a unit; focus peaking.
- Bokeh: round or 5 to 9 blades, rotation, cat-eye, anamorphic. Tilt-shift.
- Shutter speed with motion blur.
- Exposure, white balance, colours, lookup tables, vignette, grain, sharpening, bloom (all exist as
  [look](modding/look.md) settings), chromatic aberration, lens distortion, flares and starbursts.
- Colour presets, and saving your own.
- Aspect ratios with bars (1:1, 9:16, 16:9, 2.39:1), guides (thirds, centre, horizon).
- Stills at window size, 4K, 8K and larger.

**World**, in photo mode and clips
- Time of day, sun direction and height, rain, snow, storm, wind, fog, wet ground, sky.
- Lightning at a chosen moment.
- Studio lights: spot and point, colour, shadows.
- Blue lights, headlights and lit windows forced on or off. Units and persons hidden.

**Replays**
- "Save the last minutes" (10 by default), manual start and stop, a bookmark key.
- Works in multiplayer. A library with names and pictures.
- Scrubbing, slow motion, fast forward.

**Cameras**
- Keyframes for every camera, lens, world and colour value; easing presets, later a curve editor.
- Paths drawn and edited in the world.
- Follow, orbit or look at a unit; mounted on a vehicle or helicopter; helmet camera; handheld and
  crash shake; recording one's own flying.
- **Cinematic camera**, as GTA has when its key is held in a vehicle: cuts by itself between good angles
  of one vehicle. In play while a key is held with a vehicle selected, and as a camera kind in Studio.

**Clips and export**
- Several clips on a timeline: trim, split, reorder. Several cameras on one moment. Speed ramps.
- Cuts, fades, crossfades, titles.
- Own music and voice files, volume keyframes, sound that follows slow motion.
- Undo, autosave, saved projects.
- 720p to 4K at 24, 25, 30 or 60 fps, also upright. A quick draft and a many-sample quality mode.

## 3. How it is built

### Replays: a recorded connection

The client already draws the game from the server's messages (`net::GameClient`, [multiplayer.md](multiplayer.md)).
A replay stores those messages, and `ReplayConnection`, another `net::Connection`, plays them back.
Drawing, HUD-free, stays the code of a multiplayer guest: map and mods load as when joining, and no server
or script host runs.

- **Recorder** (`src/net`, `ReplayRecorder`): keeps the received `ServerMessage` bytes with their ticks.
  Deltas need a start, so a chunk of 20 s begins with a full state written by `write_shared` and
  `write_player` from the client's own state.
- **Size:** measured on KH, 5.5 KB a tick (110 KB/s) and up to 1.4 MB for a full state
  ([performance.md](performance.md)). Ten minutes are about 66 MB of deltas and 42 MB of full states before
  compression. Finished chunks are compressed on a worker. Writing a full state took 3.5 to 5.6 ms at a
  join, so it must not run on the frame thread.
- **File** (`.oereplay`, in the preferences folder): header with protocol version, map, mods and their
  fingerprints, a picture, bookmarks, chunks with an index. All numbers and sizes are checked on reading.
- **Limits:** a replay opens only with the same protocol version, map and mods. **An update that changes the
  protocol makes old replays unreadable**; the library says so instead of failing. A replay holds what
  its player was sent: other players' selections and panels are not in it.
- **Seeking:** decode the chunk's full state, then its deltas. `GameClient` needs a playout clock that is
  set from outside (seek, rate, hold) beside today's, which follows arrivals.
- **Even times:** states are stamped as they arrive, some 20 ms early or late, and shown at those times all
  motion stutters. On loading a chunk `even_out` (`src/net/src/replay.cpp`) puts each tick on a line fitted
  through its neighbours. Measured on one recording of 84 s: the change of speed from one state to the next fell
  from 22.5 % to 2.0 % (95th percentile) and from 99 % to 7 % at most.

### One clock for the picture

The viewer's effects read several clocks: `combat_view`, `sim_fire` and `look_view` ask `steady_clock`
themselves, the main loop has `start_time` and `time_ms`. Slow motion, holding still and frame-by-frame
export need **one presentation clock** (time, step, seek counter) handed to all of them. This comes first.

Effects with a memory (fire, smoke, water, blood, loose wheels, tyre tracks) cannot run backwards.
After a seek they are cleared and run forward for some seconds without drawing. How long looks right has to
be tried per effect. While scrubbing they may be missing.

### Photo mode in a running game

- The client goes on receiving, so the connection stays healthy. The view holds its two states and `alpha`.
- Stepping forward uses the states that arrived meanwhile (single-player steps the server); stepping back
  needs recording to be on.
- Leaving shows the newest state at once, with effects restarted as after a seek.
- Orders, HUD and hotkeys are off while it is open.

- The preview lies beside the panel in the shape of the photo (`PhotoMode::picture`), so the panel covers
  nothing that is saved. What is measured in pixels (bloom, grain, sharpening) grows with the picture through
  `FrameParams::detail_scale`: a photo looks as in the whole window at any size, a film as at 1080 lines in both
  Studio's monitor and the export. Focus peaking and guides are only in the preview.
- In photo mode and Studio, exports included, the world is heard from the camera itself
  (`ViewerAudio::update`, `from_camera`); while playing, from above the point the camera looks at.

### Lens

`model::Shot` holds camera, lens, focus, shutter and format. World scale is 62.5 units a metre
([sim.md](sim.md)); the picture is a full-frame sensor 24 mm high, so `fov = 2 atan(12 / mm)`.

| | Live (preview, play) | Rendered (stills, export) |
|---|---|---|
| Depth of field | one gather pass on the linear picture from the camera-distance target, half size | many draws from points across the aperture, averaged |
| Motion blur | camera motion only, from the distance target | the same draws spread over the shutter time: vehicles, persons and wheels blur too |
| Weak spots | edges in front of the focus; smoke and glass have no distance of their own | cost; small bright lights show single dots with too few samples |

- **Best quality as built** (export only): 32 finished pictures a frame, averaged in linear light on the processor
  (`studio::PictureSum`). `render::sample_shot` moves the eye over the aperture, keeps the plane in focus in place
  with `Camera::shift` and moves each picture within a pixel; the live blur, at a far smaller aperture, fills the
  gaps between the samples. The samples are spread over the shutter time, at most one frame long. Film grain
  averages out. This does not touch D-120 (no TAA): play is unaffected.
- **Cost, measured** (2027-01-01, Apple GPU, AUBMP free play, 1080p, another window drawing too): 15 frames in
  9 s, about 0.6 s a frame, so 30 s of video at 30 fps take about 9 minutes. Draft has half the size and one
  sample.
- **Large stills:** up to the GPU's texture limit in one piece; larger ones in tiles with an overlap. Bloom and
  reflections reach across tiles, so the overlap and the largest size have to be tested.
- Bokeh shape, cat-eye and anamorphic are the shape of the sampled aperture in both columns.

### World overrides

`SceneOverrides`, applied after the replicated weather, `apply_look` and `apply_sky`, before the frame is
drawn: hour, sun, weather values, uniform wetness and snow in place of the sim's grids, a list of bolts
for `render::Lightning`, extra lights, forced lamps, hidden objects. Colours use the look's
settings, so a saved preset is an ordinary `look.toml` in the player's folder.

**Road wetness** keeps the existing `world.wetness` track (0 to 1). The inspector samples the replay's
wetness and snow cover at the camera pivot until a track takes over. Preview and export set both the
frame wetness and the uniform ground override, leaving the other channel of the weather grid intact.
**Puddles** (`world.puddles`) is a step track that defaults to the graphics setting. An explicit wet
surface or enabled puddles use at least basic wet shading. Rain controls falling drops and ripples
independently. Neither track changes the replay.

### Projects

`src/studio` (`oe::studio`), without GPU, window or legacy formats, with unit tests:

- `Project` → `Clip` (replay, in, out, speed curve) → `Track`s of `Key`s per value; camera cuts; titles; sounds.
- Evaluation is a pure function: project and output time give clip, replay time, `Shot`, overrides, volumes.
  Preview and export call the same one.
- Positions run through a centripetal Catmull-Rom spline (no loops at uneven keys), rotations
  through quaternions, focus distance and focal length in logarithms.
- The easing *Smooth*, the default, is one monotone curve through all keys: the motion does not stop at each.
- Shake is seeded noise over output time, so every render gives the same picture.
- TOML through `codec/native`, undo by commands, autosave.
- One project uses one map and one set of mods. Replays from several games on it can be mixed.
- **Crossfades** need both clips at once, each with its own effects. Export draws the end of the first
  to disk, then blends. The preview draws the end of the first clip once, when the playhead gets there (up to 60
  pictures, 30 a second, at most 960 wide), and lays it over the second. Until then it shows a cut.
- **Lightning**: `Clip::bolts`, key `B`. A placed bolt is at its brightest from its first moment, so that the
  picture under the playhead shows it.
- **Units**: `Clip::units` hides units or holds their blue lights on or off for a whole clip. Picture only.

### Curves

`studio_curves.cpp`, key `G`, in place of the timeline's rows. One line per animated value; values with several
numbers (position, direction, colour) show how far along the keys they are, so that the pace can be bent but not
the path. Dragging a handle turns that side of the key, and the side across, into Bezier without changing its
shape first; `Alt` moves one side alone. A double click adds a key.

### Export

- `drivers::VideoWriter` takes RGBA frames and float sound. Backends: `AVAssetWriter` (macOS),
  Media Foundation's sink writer (Windows), a pipe to `ffmpeg` (found on `PATH`, never downloaded), PNG and WAV.
  Windows N has no Media Foundation unless its user adds it: there and on Linux without `ffmpeg` the
  dialog offers PNG and WAV.
- Time is fixed: every frame advances by `1 / fps`, however long it takes to draw. The scene waits for textures
  and models to be loaded before it draws a frame.
- Sound: a second `audio::Engine` with `streaming_thread = false`; its `render()` is called for exactly the
  samples of each frame. No sound device is involved.
- Export can be cancelled and writes to a temporary name until it is finished. The disk is checked first.

### Interface

Labels of one to three words. It fits 1470 × 956 and works with a touchpad. Studio is laid out and worked like
Premiere (the maintainer's wish): effect controls on the left, the program monitor with the playback buttons, the
project's recordings and the timeline with its tools below. The gaps between them drag. Photo mode has only its
panel on the right. Code: `apps/oe-viewer/studio_*.cpp`.

- **Picture:** drawn only into the monitor (`FrameParams::part`), at the film's proportions, so nothing covers it.
- **Moving the camera** has no mode: dragging or WASD in the monitor starts it. The view runs on
  `free_camera` until it comes to rest; then `write_view` puts it into the film as one undo step.
- **Keyframes** (`studio_keys.hpp`): a value with its stopwatch off is one number for the clip, kept as a single
  key at its start. On, a change makes or changes the key at the playhead. What a camera shows (place,
  direction, orbit) has one stopwatch for all its tracks.
- **Timeline rows:** titles, clips, each camera with its keyframes combined (the arrow unfolds them), the world's
  values, sounds. The razor cuts clips, titles and sounds.

## 4. Stages

Each stage leaves a working game and is one or a few sessions.

| # | Stage | Done when |
|---|---|---|
| 1 | **Clock and shot**: one presentation clock, `model::Shot`, roll and millimetres, local hold | effects stop and go on with the clock in play |
| 2 | **Photo mode**: camera, interface, look, world overrides, guides, formats, PNG | a photo can be taken in single-player and as a guest while the game runs on |
| 3 | **Lens**: live depth of field, bokeh, flares, aberration, distortion, tilt-shift, camera motion blur | cost measured; nothing costs time with photo mode closed |
| 4 | **Rendered stills**: many samples, shutter, 4K, 8K, tiles | a night shot at f/1.4 without visible dots |
| 5 | **Replays**: recorder, file, settings page, library, playback, seeking, `oe-studio`, menu entry | ten minutes of KH recorded, saved and scrubbed; recorder cost measured |
| 6 | **Cameras**: tracks, keys, paths, easing, following, mounts, shake, own flying, cinematic camera (also in play) | a keyframed shot plays the same twice |
| 7 | **Clips**: timeline, trims, camera cuts, speed ramps, fades, titles, projects, undo | a film of three clips saves and opens again |
| 8 | **Export**: writers, offline sound, music, volume keys, draft and quality | an MP4 with sound in step on macOS, Windows and Linux |
| 9 | **Curve editor** (built) | a dragged handle bends the value without a kink |

A silent PNG sequence (`oe-studio --render`) comes with stage 6, to check cameras before stage 8.

**Rules for all stages:** closed photo mode and switched-off recording cost nothing measurable. A broken replay or
project gives a message, never a crash.

## 5. Open

- How long effects must run ahead after a seek, and what that costs on a large fire.
- Whether script sounds and sounds of one shot can be started in the middle after a seek.
- The largest still that is free of seams.
