# Debug HUD (Dear ImGui)

A developer overlay for `oe-viewer`: switch features on and off, tune values live, and
read statistics, without restarting with other command line flags. It is a tool for
developers only; the game's own interface stays `oe::ui` (D-078). Decision: D-086.

Status: **first version done** on branch `debug-hud`: Frame, Render, Camera, Sim, Selection, Fire, Lights and Audio panels; Graphics added by stage 0a of the graphics plan.

## What the user sees

- `F12` or `` ` `` (the key left of `1`) shows and hides the debug HUD. Hidden is the default.
  `--debug-hud` starts with it shown.
- A main menu bar at the top lists every panel; each panel is a movable ImGui window.
  Which windows are open and where they are is remembered between runs (`imgui.ini` in the
  user's preference folder, `SDL_GetPrefPath("OpenEmery", "oe-viewer")`).
- While the pointer is over a debug window, clicks and the wheel do not reach the world or the
  game HUD; while a text field has focus, keys do not move the camera.
- In game, tick **View → Render → Display & animation → UI button bounds** or start
  `oe-viewer` with `--debug-buttons`. Purple borders show button hit areas in the
  game HUD and script dialogs. The button under the pointer has a lighter border.
  Press F12 again to hide the debug windows while keeping the borders visible.
  The borders are drawn with the game UI and appear in screenshots. A script
  can leave a button without an action even if the UI accepts the click.
- Screenshots (`--screenshot`, `--input` shots) never show the debug HUD.

## Architecture

Only `src/drivers` includes SDL, so the ImGui *platform and GPU backends*
(`imgui_impl_sdl3`, `imgui_impl_sdlgpu3`) live there. ImGui's core (`imgui.h`) has no
platform types, so the viewer calls `ImGui::Begin` and friends directly.

Dear ImGui is its `docking` branch (D-097), which `oe-editor` needs; the HUD does not turn
docking on.

`oe::drivers`:
- `RendererConfig::debug_ui` (default false): create the ImGui context and backends. Off for
  offscreen renderers, benchmarks and `--screenshot`. `ui_settings_file` says where window
  positions are kept (empty: nowhere). `editor_ui`, `hidden_window`, `draw_to_view`, `draw_ui`
  and `ui_to_image` serve `oe-editor` ([editor.md](editor.md)).
- `Renderer::debug_ui_begin()`: starts an ImGui frame (backend `NewFrame`s, `ImGui::NewFrame`).
  Call it once per frame, after `poll_input` and before building windows. A frame without it
  draws no ImGui.
- The viewer calls `set_debug_ui_visible` at startup and on each toggle. Hiding clears queued
  events, held keys, drag state and text focus. While hidden, gameplay events bypass ImGui
  entirely. The editor keeps input enabled. To check, hide with F12, click and scroll where a
  checkbox and slider were, then reopen. Neither control should change.
- With the HUD visible, `poll_input` forwards SDL events to `ImGui_ImplSDL3_ProcessEvent` and, when ImGui wants
  the mouse (`WantCaptureMouse`) or keyboard (`WantCaptureKeyboard`), leaves those inputs out of
  the `InputFrame` it returns (the debug toggle key is always reported). `InputFrame` gains
  `debug_ui_mouse` and `debug_ui_keyboard` (true when ImGui took them) for callers that care.
- `draw()` renders the ImGui draw data last, straight into the swapchain image after the game
  interface (`FrameParams::ui`). `draw_to_image` and `draw_and_wait` never draw it.
- New keys: `Key::F12`, `Key::Grave`.

`apps/oe-viewer/debug_hud.{hpp,cpp}`: the `DebugHud` class: visibility, the menu bar and a list
of panels. A panel is a name, a menu path and a function that draws its window contents:

```cpp
struct DebugContext {            // what panels may look at and change; filled by main.cpp
    drivers::Renderer& gpu;
    Scene& scene;
    SimView& sim;                // sim.game() is null without --sim
    FireDemo* fire = nullptr;    // the fire effects (fire_demo.hpp), if any
    ViewerAudio* audio = nullptr; // with --audio
    float dt = 0;                // seconds since the last frame
    double frame_ms = 0;
};

class DebugHud {
  public:
    using DrawFn = std::function<void(DebugContext&)>;
    // menu: "View/Render", "Sim/Selection", ... (the part before '/' is the menu).
    void add_panel(std::string menu, DrawFn draw, bool open_by_default = false);
    void frame(DebugContext& ctx); // call between gpu.debug_ui_begin() and gpu.draw()
    bool visible() const;
    void set_visible(bool);
};
```

Each area's panel is one file `apps/oe-viewer/debug_panels/<area>.cpp` with one function
`void add_<area>_panels(DebugHud&)`, declared in `apps/oe-viewer/debug_panels/panels.hpp`.
A panel that needs more than `DebugContext` adds a member to it (one line in the struct,
one line in `main.cpp`).

## Rules for panels

- **Simulation state changes go through sim commands** (AGENTS.md hard rule), never by writing
  into `sim::World` from the viewer thread. The sim runs on its own thread: read from the latest
  `sim::Snapshot`. If a value has no command yet, add one (a small `sim` command type) or mark the
  control read-only and note it in this file under "Missing".
- Render and viewer state (`Scene`, `ViewOptions`, `FireDemo`, the renderer's settings) is owned
  by the main thread and may be changed directly.
- Every control that a command line flag also sets uses the same code path as that flag. The graphics switches (`--shadows`, `--water`, `--fire`, `--bloom`, `--light-shadows`, `--emergency-shadows`, `--beacons`, and the fog and wet-road switches) are fields of `render::GraphicsSettings`, reachable as `DebugContext::graphics`: a panel (View/Render, Lights, Fire and View/Graphics alike) changes that struct and nothing else; `main.cpp` applies it to the scene every frame.
- No per-frame heap allocations when the HUD is hidden; `DebugHud::frame` does nothing then.
- A panel shows a `(?)` tooltip for any value whose unit or meaning is not obvious.

## Panels

| Menu | Panel | Owner | State |
|---|---|---|---|
| View | Frame: frame time graph, `FrameStats`, sim tick cost | hud-core | done |
| View | Render: VSync, wait for GPU, game interface, animation pause and clip, shadows, water, overlays, depth pre-pass, sun, time of day, fire quality | hud-render | done |
| View | Ray tracing. Mode, quality and effect switches; backend, fallback reason, camera resolution, instances, triangles, rays, people, glass, water, emergency paths, vehicle counts with blockers or wall returns, occlusion tiles left and worker duration. Freeze updates or inspect sun, mirror, diffuse bounce and emergency transfer (red for blocked paths, cyan for returns). Save the settings from Graphics. | render | built |
| View | Graphics: the tier buttons and "Custom" (with a reset), every field of `render::GraphicsSettings` (drawn from `visit_graphics_fields`, so new stages appear by themselves), the active MSAA count, Save and Load saved (`graphics.toml`, presentation.md "Graphics settings") | gfx-0a | done |
| View | LOD & Mipmaps: mesh levels, tint, thresholds, shadow LOD, mip sampling, native resolution, MSAA and VSync status | hud-render | done |
| View | Camera: position, target, distance, Focus ground on maps, copy as `--camera` | hud-render | done |
| Sim | Sim: pause, speed, traffic, squad, roads overlay, tick stats | hud-sim | done |
| Sim | Selection: inspector for the selected objects (prototype, state, actions, script data by key prefix, commands) | hud-select | done |
| Sim | Selection, command bar: with a command picked, the number of its targets the server named and the target highlight's draws (D-131); the Frame panel's draw line counts them as `targets` | target-highlight | written, not built |
| Sim | Script data: the global values and each player's (`OEData`; server-only keys do not show) | E2 | written, not built |
| Sim | Selection: the selected object's tags (`OETags`) above its script data | E3 | written, not built |
| Sim | Script timers (`OETimer`): all in Script data, the object's own in Selection; callback, time left, interval, paused (the first 128) | E5 | written, not built |
| Sim | Weather: sliders for rain, snow, storm and wind, a blend time, presets (clear, rain, storm, snow), the values now and the ground's wetness and snow under the camera; every change is a `cmd::SetWeatherTarget`; needs `--sim` | weather | written, not built |
| Sim | Net: the server's tick loop (tick, snapshot and send, receive, interval, late start, ticks per wake-up, overruns) and the client's playout clock (snapshot interval, states per frame, delay, ticks behind, jitter, ran out of states, jumps), docs/multiplayer.md "Smooth movement"; needs `--sim` | net | written, not built |
| Sim | Callouts: start any of the mod's callouts (KH's call manager, through its `FOXCMInsertCall`). The list is read from the `AddCallToList(id, service, type, ...); // name` lines of `FOXCallManager.script`, which KH's `FOXCMInit` also registers the OECallout types from; `FOXCMInsertCall` maps `id + 1000 * place` to the type (`kh.calltype.<id>`) and calls `OECallout::Start` | callouts | done |
| Sim | Pathfinding: see "Pathfinding" below; needs `--sim` and the host | pathfinding | done |
| Sim | Picking: see "Picking" below; needs `--sim` | picking | done |
| Fire | Fire: overlay, ignite, explosion, balance values; without `--sim` also hoses, clear and `--fire-test` scenes | hud-fire | done |
| Lights | Lights: groups of the selection, searchlight, host traffic advisor controls, forced groups (search too), night, look, flash speed, counts | hud-lights | done |
| Lights | Light features: GPU cost, hero shadows, bloom, wet road, fog, lamp map, light grid | hud-lights | done |
| Audio | Audio: volumes, ambience areas, voices in use | hud-audio | done |

### Pathfinding

Sim/Pathfinding follows the selected unit ("Lock" keeps it after deselecting). Vehicles in a chase
are listed as buttons ("Getaway #id", "Pursuer #id", from the snapshot's current action): one click
follows that vehicle and locks on it, so a getaway car, which nobody owns and nobody can select,
can be watched too. "Print" writes the unit's state to the console (`path:` lines: position,
heading, action, gear, lane, the stuck timers, whether a short step forwards or backwards would be
refused and by what, the route ahead, props and vehicles near, the last plans with their logs); a
locked vehicle that stands 3 s is printed once by itself, so a stuck car can be read from the log
after play. While locked, it also writes a line a second (`path: #id at x y heading ... speed ...,
waypoint i of n gear g -> x y`) and the whole state on each new plan, so a chase can be read back
afterwards. Plans are "vehicle" (the stuck-car search), "escape" (a getaway's road route, with
why: going on from a junction, planned afresh and why, turning back) and the others; a stuck plan
says what made it count as stuck (speed, time stood, blocked, jammed, by which vehicle). The panel asks
the server ten times a second (`net::RequestPathDebug` / `PathDebug`), and from then on the
simulation records that unit's route searches, until another unit is asked for (`Simulation::trace_path`,
`oe/sim/path_trace.hpp`, the last 8 on the server, 16 in the panel). Recording never changes the
game. The server publishes a background vehicle search only once its result is
applied. The panel caches each serial once, so publishing the temporary pair of
identical start points would hide the final route or failure. The reported search
time for a background plan measures the worker's computation.

For people, **Now** and **Print** show the 18-unit walking radius, the vehicle
avoidance timer and clearance 10 units forwards and backwards along the current
heading. Each probe reports free space, blocked navigation or a vehicle ID. These
are straight steps, so a walker steering sideways can still make progress.
Speed is the requested pace before the simulation pushes the walker out of a
vehicle footprint. A stationary control panel can be a vehicle, as in Montana.
**Vehicles near** shows collidable vehicles for walkers too. The printed list
includes their footprint dimensions.

Drawn over the world with ImGui (so through buildings), while the panel is open and not
collapsed:

| Colour | What |
|---|---|
| mesh triangles | Enable **Navigation mesh** for polygons whose bounds touch a 1,024-unit square around the watched unit (up to 512 triangles). Red means forbidden to its class, yellow road, blue water and green other passable terrain. Vehicle collision boxes are separate. |
| yellow | the unit's collision box (vehicles: footprint, the mark is the front; people: their circle and their fallback grid cell) |
| blue | cells or road nodes the shown search expanded (a long search is thinned to 6000) |
| orange | the search's own path, before line of sight shortened it (vehicles: the road route) |
| violet | the planned waypoints, including street centres |
| green | remaining route in the intended lane, with lane crossings at corners. Temporary sideways shifts and corner rounding are omitted |
| red crosses | cells near the unit its mover class may not enter |
| cyan | buildings and props a vehicle drives round (their collision shapes) |
| grey / red boxes | nearby vehicles / the one ahead of a driver or those overlapping a walker's forward or backward step |

The panel lists the plans with each one's decisions in words, what holds the vehicle up now
(gap ahead, lane offset, jam time, overtaking, reversing, passing through) and a log of changes
while moving. Orders that need no search (inside a building, aircraft, map paths) say so.

### Picking

Sim/Picking draws the first box tested for each vehicle, person and moving prop.
A single box encloses the visible parts in the object's local space. **Vehicle mesh
picking** toggles the extra triangle test live. On (default) requires a hit on a
visible part's triangles. Off accepts the vehicle box alone. Use **View → Graphics
→ Save** to keep the change in `graphics.toml` (`picking.vehicle_mesh`).
The AUBMP crashed Sprinter has geometry
far to either side, so its box includes empty space beside the body. For skinned models,
it uses the current posed vertices, so a person lying down has a low box. Bounds refresh
every four simulation ticks, and the box follows the rendered position and rotation each frame.
The panel also draws the scenery bounds and collision shapes and a sphere for each flame.
**Selection** shows the local click candidate. **Order** shows the object the server
accepted for the current command or default action. A dash means no object is available.
When both exist, yellow follows selection unless the command takes left clicks.
Range limits the overlay to the surroundings of the view's middle.

### Lights: what the numbers mean

- **GPU cost** is measured, not read: SDL_GPU has no timestamp queries. "Measure" draws 120
  frames with everything on and 120 with each feature off, in turn, waiting for the GPU after
  each (`light_tuning.hpp`), and shows the difference of the medians against the budget of
  presentation.md "Lights". Keep the camera still. A feature that is off reads about 0; on a
  laptop the noise is around a millisecond.
- **Light grid** is read back from the GPU without waiting (`Renderer::cluster_stats`), so it
  is a few frames old; it is read only while the panel is open.
- `--debug-panel <title>` starts with a panel open ("Light features").
- `--measure-lights` (in a window) runs "Measure" once the map has loaded and prints the result.

## Missing

- Startup options outside the HUD include `--audio`,
  `--threads`, `--light-stress`, `--no-hud` (the game interface is then not loaded).
- `Fire/Fire`: `mod_ratio_*`, `fireproof_*`, `*_inner_radius`, `*_outer_radius`, `vehicle_max_energy`, and `person_max_life` in `FireParams` are read at `build()`/`add_object()` time; changing them via `SetFireParam` only affects newly loaded/spawned objects.


## LOD & Mipmaps

Open **View → LOD & Mipmaps** with F12 or start with `--debug-panel "LOD & Mipmaps"`.
These are live session overrides. Closing the panel keeps them active. Choosing another
tier in **View → Graphics** restores automatic mesh selection with the new thresholds.
Reset detail settings restores the current tier's thresholds and default filtering. The [mesh detail rules](presentation.md#mesh-detail-and-map-overview)
describe which geometry can simplify. Tint identifies actual full (green), medium (amber)
and coarse (magenta) batches. The scene stays at native resolution at every zoom.

Force mip level clamps the scene material sampler relative to each texture's resident
chain. Level zero is its sharpest loaded image. Automatic sampling exposes a bias (SDL
ignores bias on Metal). Anisotropy and blending between levels affect material sampling.
These controls leave streaming residency, shadow alpha tests and HUD textures alone.
