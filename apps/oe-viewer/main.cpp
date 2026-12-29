// oe-viewer: shows a model (.v3o), a prototype (.e4p) or a whole map (.e4m) of
// the original game, with textures, lighting and animation.
//
//   oe-viewer [options] <game dir> [mod dir...] <path in vfs>
//
// See usage() for the options and controls.

#include "engine_data.hpp"
#include "game_menu.hpp"
#include "loading_host.hpp"
#include "assets.hpp"
#include "audio.hpp"
#include "debug_hud.hpp"
#include "debug_panels/panels.hpp"
#include "fire_demo.hpp"
#include "graphics_probe.hpp"
#include "supervisor_view.hpp"
#include "hud_view.hpp"
#include "input_script.hpp"
#include "light_tuning.hpp"
#include "night_windows.hpp"
#include "scene.hpp"
#include "session.hpp"
#include "flat_map.hpp"
#include "sim_view.hpp"
#include "storm_view.hpp"
#include "view_lights.hpp"

#include "oe/codec/campaign.hpp"
#include "oe/codec/image/image.hpp"
#include "oe/drivers/mod_session.hpp"
#include "oe/drivers/paths.hpp"
#include "oe/drivers/renderer.hpp"
#include "oe/render/graphics_settings.hpp"
#include "oe/render/light_shapes.hpp"
#include "ray_view.hpp"
#include "oe/render/math.hpp"
#include "oe/render/precipitation.hpp"
#include "oe/render/texture_decode.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/pack.hpp"
#include "oe/vfs/vfs.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <optional>
#include <fstream>
#include <functional>
#include <new>
#include <numbers>
#include <string>
#include <thread>
#include <vector>

// Counts C++ heap allocations, to check that frames in steady state allocate
// nothing (reported by --benchmark). Allocations inside SDL and the GPU driver
// are not C++ allocations and are not counted.
namespace {
std::atomic<std::uint64_t> g_allocations{0};
thread_local std::uint64_t t_allocations = 0; // of the calling thread
} // namespace

void* operator new(std::size_t size) {
    g_allocations.fetch_add(1, std::memory_order_relaxed);
    ++t_allocations;
    if (void* p = std::malloc(size ? size : 1)) {
        return p;
    }
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept {
    std::free(p);
}
void operator delete(void* p, std::size_t) noexcept {
    std::free(p);
}

namespace {

using Clock = std::chrono::steady_clock;

void usage() {
    std::fputs(R"(usage: oe-viewer [options] <game dir> [mod dir...] <path in vfs>

Shows a model (.v3o), a prototype (.e4p) or a map (.e4m). The game dir is the
install folder or its Data folder; mod dirs are mounted over it in order. Maps
stream in: the window opens at once and objects appear as they load.

options:
  --screenshot <file.png>  draw one frame offscreen (after loading), save it and exit
  --show                   with --screenshot: also draw in a window while preparing it,
                           and keep the window open for 3 s after saving
  --size <w>x<h>           window or screenshot size (default 1280x720)
  --clip <name>            animation clip for skinned models (default: walk, or
                           the first clip that is not the bind pose)
  --time <ms>              animation time of the screenshot (also the time since the
                           lights of --lights were switched on, for flashing ones)
  --time-of-day <HH:MM>    maps: the clock's start instead of the map's; "off": a plain sun
                           instead of the map's time gradient
  --lineup                 the path is one or more folders of prototypes (comma separated):
                           every vehicle with blue lights in them, side by side; use
                           with --lights. "<prototype>.e4p@x:y:yaw" places one
                           thing there instead
  --hose flat|tube|auto    fire hoses as a flat strip, a round tube, or (auto) by distance
  --hose-stress <n>        with --sim: n made-up moving hoses around the camera (cost)
  --hose-demo              with --squad: a firefighter lays a hose from the engine
  --fight-demo             a test squad and beside it police against a gunman, a fist fight
                           and an arrest (labels demo_cop1..3, demo_sek, demo_gunman, ...);
  --fight-cop <prototype>  the officers of --fight-demo (a mod's, e.g. mod:Prototypes/...)
  --combat-demo            with --sim: shots, blood pools, drops and bullet holes around the
                           camera, looks and sound only (docs/presentation.md "Combat")
  --log-calls              with --sim: write script API calls that break the pattern (new, or rare) to
                           call-log.txt as they happen
  --log-all-calls          the same with every call (very large)
  --log-stubs              with --sim: write stubs, script errors and refused commands to stub-log.txt
  --log-orders             with --sim: print orders, the selection's buttons and hose water marks
  --script-event <name>[,<int>[,<text>]]
                           with --sim: raise this OEEvent one second after the start, as a script's
                           OEEvent::Raise would (repeatable; a test aid for mods)
  --challenge              with --sim on a freeplay map: the challenge mode (too much chaos ends it)
  --light-stress <n>       maps without --sim: n flashing reference vehicles (blue,
                           head, special and both blinkers on); with --benchmark the
                           camera sees all of them, then flies along one row, and the
                           flash clock follows the frame number
  --light-worst            --light-stress with only the five-corona vehicle (BFERF)
  --light-parts <list>     of the lights, draw only: coronas, polygons, radiation
  --light-compare          with --benchmark: change what is drawn of the lights from
                           frame to frame (nothing, all, each part) and report the
                           difference in GPU time, which other load cannot hide
  --light-shadows on|off   the better look's real shadows of searchlights and near lamps
  --bloom <amount>         the better look's glow around lamps, coronas and fire (default 1, 0 off)
  --wet <0..1>             the better look in rain: lamps streak on wet ground (with --sim, without
                           this the wetness comes from the simulation's weather around the camera)
  --snow-cover <0..1>      snow on up-facing ground, roads and building roofs over the whole map
                           (with --sim, without this the cover comes from the simulation's weather)
  --storm <0..1>           a thunderstorm of this intensity without the simulation (with --sim the
                           simulation's storm is used): darker sky, lightning flashes (graphics
                           storm.flashes), thunder with --audio; --storm-flash holds one flash
  --fog <amount>           the better look in fog: halos and cones of light (1: a light mist)
  --model-budget <MB>      memory for a map's models; on a map that needs more, they load and go as the
                           camera moves (default: a quarter of the computer's memory, at least 2048)
  --detour <n>             with --screenshot of a map: first look at n places all over it, so that the
                           models seen were dropped and loaded again (checks --model-budget)
  --distance-fog on|off    the haze that hides the far end of a map (default on)
  --rain <0..1>            falling rain with splashes, this heavy (with --sim: instead of the simulation's
                           weather; the rest of the weather stays the simulation's)
  --snow <0..1>            falling snow, this heavy (as --rain)
  --wind <m/s>,<deg>       wind that slants rain and carries snow: speed in m/s and the direction it blows
                           towards, degrees counter-clockwise from +X (as --rain)
  --splashes on|off        rain splashes on the ground and roofs (default on; Low tier: off)
  --rain-look simple|detailed  the rain of Low and Medium, or of High and Ultra (thin streaks lit by every
                           lamp, rings and run-off, drifting veils; no splashes)
  --far-layers <0..8>      depth bands of distant rain and snow over the whole view (Low 3, Medium 4,
                           High 5, Ultra 6; 0 off)
  --night-windows on|off   the better look's lit house windows at night (default on); the windows are
                           found in the buildings' textures and follow one schedule: most lit in the
                           evening, going dark through the night (use with --time-of-day 20:00, 23:00, 03:00)
  --window-density <0..1>  the share of windows that may ever light up (default 0.7)
  --window-brightness <0..2>  how bright the lit windows glow (default 1)
  --window-light on|off    the lit windows' light on the ground through the lamp map (default on)
  --lights <list>          show these lights switched on: blue, head, brake, special, search,
                           left,
                           right, hazard, green, yellow, red (comma separated); in a model or
                           prototype view, or on every vehicle with --sim
  --camera <x,y,z,yaw,pitch,distance>
                           orbit camera: target point (map z=0 follows terrain), angles in degrees
  --list-clips             print the clips that fit the model and exit
  --benchmark <seconds>    load everything, then use --camera or fly a path (this
                           long, twice) without vsync and print frame times and counts
  --no-vsync               present as fast as possible
  --vsync                  keep vsync on (also with --benchmark)
  --msaa <n>               multisampling: 1 (off), 2, 4 (default) or 8
  --render-scale <0.5..1>  draw the scene at this part of the window's size and enlarge it
  --graphics <tier>        graphics tier: low, medium, high (default), ultra, or saved (what View/Graphics
                           in the debug HUD saved; a window without --screenshot or --benchmark starts
                           with it). The flags --msaa --shadows --water --fire --bloom --light-shadows
                           --emergency-shadows --beacons --headlights --vehicle-lights (original|new) then change single fields of the tier
  --smaa off|low|high      SMAA 1x edge smoothing on the finished picture, after multisampling and
                           before the interface (default: the tier's); low: fewer search steps, no
                           diagonals; works with any --msaa, also 1
  --style classic|photographic       scene shading
  --colour off|photoreal|cinematic|film|warm|cold|vivid
                           colour preset over the mod's look (docs/modding/look.md "Presets")
  --sky off|low|medium|high          sun, moon, stars and clouds, behind the scene and in reflections
  --look <file.toml>                 a look file over the game's and mods' (docs/modding/look.md)
  --no-look                          no look files: neither the engine's nor a mod's
  --mod-shaders                     enable GPU programs from trusted mounted mods
  --raytrace off|gpu|cpu   scene lighting with native ray queries or CPU tracing (default off)
  --ray-debug sun|mirror|bounce|lamps  inspect a ray lighting channel
  --ssr off|low|medium|high  screen-space reflections on wet ground, water, glass and car paint
                           (default: the tier's: off, low, medium, high)
  --ssr-depth-only         debug: ignore the reflection target; normals from the depth, every up-facing
                           surface wet by the frame's wetness (try --wet 1)
  --threads <n>            loader threads (default: cores - 1)
  --check-prototypes       load and upload every .e4p of the game and mods (no path
                           argument), report what fails, and exit (stability check)
  --gpu-wait               wait for the GPU after drawing each frame's scene, so
                           --benchmark shows the GPU's time (shadows included,
                           presenting not) with the window shown
  --offscreen              with --benchmark: no window; every frame is drawn offscreen at
                           --size and waited for, so frame times show the GPU's work
                           without the display's pacing
  --pipelined              with --offscreen: the CPU prepares a frame while the GPU draws the one
                           before, as in a window: the frame rate a player gets without vsync
  --shadows <q>            sun shadows: off, low or high (default)
  --sun <azimuth,elevation>  sun direction in degrees (default 37,45)
  --sun-speed <deg/s>      turn the sun (time of day); with --benchmark the speed of
                           its third pass (default 2)
  --shadow-debug           show shadow levels and cache tiles
  --water <q>              water: off, low or high (default)
  --decals <on|off>        decals and detail polygons (default on)
  --depth-prepass <on|off> draw opaque depth first, then shade each pixel once (default on)
  --audio                  play the map's ambient sound areas around the camera (and fire sounds)
  --fire <q>               fire, smoke and explosion effects: off, low or high (default)
  --fire-demo <n>          maps: set n objects burning across the map once it has loaded
                           (types in turn), with an explosion now and then
  --fire-test <type|all>   maps: light one fire (solid, plastic, liquid, gas, electrical,
                           vegetation, metal) or all 7 in a row at the camera target,
                           fully developed, with fixed time for repeatable shots
  --fire-test-agent <kind> with --fire-test: apply an agent (jet, spray, foam, powder, co2)
  --fire-test-event <kind> with --fire-test: trigger an event (explosion, flareup, arc)
  --options                the options menu with the mods' settings (oeconfig.toml) first;
                           OK saves them for this user, then loading goes on
)"
R"(  --lan-host               host a four-player LAN game (implies --sim)
  --port <1..65535>        host TCP port (default 42140)
  --no-discovery           host for direct IP only, skip LAN advertisement
  --ban-ip <address>       block an IP on the host (repeatable)
  --lan-list               discover nearby games and exit, no game files needed
  --lobby-players <1..4>    host starts automatically at this player count (including host)
  --join <host[:port]>     join a LAN game, [IPv6]:port or auto for the only matching map
  --pin <fingerprint>      require this host certificate on join
  --player <name>          display name for LAN play
  --sim                    maps: run the simulation; click to select and order units
                           (B blue lights, F7 headlights, F8 blinkers of the selection)
  --realistic-fire         host uses physical fire rules and effects (default: original)
  --no-unstuck             host: jammed player vehicles never drive through others
  --no-full-response       host: blue lights alone do not trigger siren driving (yielding, overtaking)
  --traffic                with --sim: the map's spawn points make traffic (vehicles and
                           persons that follow their path); named objects (callout assets,
                           which the mods' freeplay scripts hide) are hidden
  --sim-time <s>           with --screenshot: let the simulation run this long first
  --sim-speed <x>          with --sim: run the simulation x times faster than real time (fires develop
                           in minutes: for screenshots)
  --roads                  with --sim: show the road network (also key G)
  --squad                  with --sim: a test squad near the camera (fire engine, ambulance,
                           rescue helicopter, two firefighters, two paramedics)
  --no-hud                 with --sim: without the game's interface
  --map-view <view>        start: the map's own first view without --sim; top: all of it from above
  --ui-scale <x>           with --sim: the interface's size, 0.5 to 2 (1: the panels as high,
                           relative to the window, as the original's; they keep their shape and
                           sit at the window's edges, the world takes the rest)
  --debug-buttons          outline clickable HUD and script buttons in purple
  --debug-overlay          with --sim: the original's debug overlay (em4.cfg's debug settings): frame
                           rate and triangles at the top left, the scripts' newest log line above
                           the navigator
  --debug-hud              start with the developer debug overlay visible (F12 or ` toggles)
  --debug-panel <title>    ... and with this panel of it open, e.g. Lights
  --measure-lights         in a window: what each light feature costs the GPU (the Lights
                           panel's "Measure"), printed once the map has loaded
  --measure-graphics [n]   what each graphics effect costs the GPU: frames with one effect off in
                           turn, each waited for, n of each (default 40); prints a table and quits.
                           Use a fixed --camera, the --graphics tier and the weather to measure
  --select <name>          with --sim: select the vehicle or person with this name at the start
  --board <person>=<vehicle> with --sim: seat this person in this vehicle at the start
                           (repeatable; e.g. squad_pm1=squad_rtw with --squad)
  --hud-open <part>        with --sim: open fire, police, ambulance, technical (vehicle lists) or
                           messages, or callouts (the messages panel on its calls tab) at the start
                           (repeatable); fire:<unit id> also opens that unit's purchase panel
  --command <name>         with --select and --screenshot: press this command button of the
                           selection's command bar first
  --pointer <x>,<y>        with --screenshot: the mouse pointer there (pixels), for its cursor
  --input <file>           with --sim: play timed clicks, keys and screenshots in the window
                           (format in apps/oe-viewer/input_script.hpp)

controls:
  left drag: orbit    right drag / WASD: pan    wheel / R F: zoom    Q E: turn
  Alt / Option + wheel or two fingers: tilt and turn
  space: pause animation    N / P: next / previous clip    Esc: quit
  with --sim: left click selects, Shift selects visible peers, Ctrl / Cmd toggles one
              left drag selects a group, Ctrl / Cmd adds to it, middle drag orbits
              the command bar shows the
              selection's commands: click one to pick it, then right click its target
              (Esc drops it); right click with none picked: the default command (the
              game's command scripts decide); double click a unit: its own default
              (a vehicle lets everybody out); 1-6 groups, G roads,
              defaults from the mounted game or mod, plus WASD where free
              base game: F1-F4 services, B blue lights, P pause, numpad 1-3 speed
              N / M next unit / idle unit, numpad 0 send home, Home entry point
              PgUp/PgDown tilt, numpad + / - zoom, Ctrl + directions rotate
              numpad 5 ignite under cursor, F6 fire overlay, F11 lights look
  Bound game keys take priority over viewer shortcuts:
  J L: turn the sun    I K: raise / lower the sun    T: time of day on / off
  O: shadows off / low / high    V: shadow debug view (levels, tiles; red: just rendered)
  H: water off / low / high    B: decals and detail polygons on / off
  X: set the object under the cursor burning (again: put it out)    M: next fire type
  C: explosion at the cursor    U: hose onto the fire under the cursor (again: spray, foam, powder, CO2, off)
  F10: the options menu with the mods' settings, locked (--options edits them first)
  Tab: the calls (OECallout) on the messages panel's first tab, or close it; a click on a call
       moves the camera there
  F12 / `: debug overlay on / off
The window title shows frame time, draw calls, triangles, visible instances and
the shadow work (cache tiles rendered, re-baking).
)",
               stderr);
}

bool parse_floats(const std::string& s, std::vector<float>& out) {
    out.clear();
    std::size_t pos = 0;
    while (pos <= s.size()) {
        const std::size_t comma = s.find(',', pos);
        const std::string part = s.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
        try {
            out.push_back(std::stof(part));
        } catch (...) {
            return false;
        }
        if (comma == std::string::npos) {
            break;
        }
        pos = comma + 1;
    }
    return true;
}

std::filesystem::path to_path(const std::string& utf8) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

bool ends_with_ci(const std::string& s, const std::string& suffix) {
    return s.size() >= suffix.size() &&
           oe::vfs::fold_case(s.substr(s.size() - suffix.size())) == oe::vfs::fold_case(suffix);
}

double ms_since(Clock::time_point t) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t).count();
}

void print_load_summary(const std::string& path, const std::string& backend, double seconds,
                        const oe::viewer::AssetLoader& loader, const oe::viewer::GpuAssets& gpu,
                        const oe::viewer::Scene& scene) {
    const auto& st = loader.stats();
    std::fprintf(
        stderr,
        "%s [%s]: loaded in %.1f s: %zu models (%zu failed), %zu textures (%zu missing, %zu failed), "
        "%zu prototypes (%zu failed, %zu without model), %zu instances\n",
        path.c_str(), backend.c_str(), seconds, st.models.load(), st.models_failed.load(), st.textures.load(),
        st.textures_missing.load(), st.textures_failed.load(), st.prototypes.load(),
        st.prototypes_failed.load(), st.prototypes_without_model.load(), scene.instances.size());
    if (st.skinned_unposed || st.skin_influences_truncated || gpu.placeholders) {
        std::fprintf(stderr,
                     "%zu skinned models without bind pose, %zu vertices with more than 4 bone influences, "
                     "%zu models that could not be uploaded\n",
                     st.skinned_unposed.load(), st.skin_influences_truncated.load(), gpu.placeholders);
    }
    if (st.no_cast_shadow) {
        std::fprintf(stderr, "%zu prototypes with CastShadow = 0 (cast no shadow)\n",
                     st.no_cast_shadow.load());
    }
    for (const auto& line : scene.notes) {
        std::fprintf(stderr, "%s\n", line.c_str());
    }
    const auto warnings = loader.warnings();
    if (std::getenv("OE_VIEWER_VERBOSE")) {
        for (const auto& w : warnings) {
            std::fprintf(stderr, "  warning: %s\n", w.c_str());
        }
    } else if (!warnings.empty()) {
        std::fprintf(stderr, "%zu warnings (set OE_VIEWER_VERBOSE=1 to list them)\n", warnings.size());
    }
}

// Camera of the benchmark at `t` in [0, 1): over a map a figure eight across its
// middle, zooming in and out; around a model an orbit.
// The stress scene: the whole grid for the first half, then close along its middle row.
void stress_camera(oe::viewer::Scene& scene, const oe::render::Camera& start,
                   const oe::viewer::LightStress& stress, double t) {
    auto& cam = scene.camera;
    cam = start;
    const float u = static_cast<float>(t);
    if (u < 0.5f) {
        cam.pivot = stress.center;
        cam.look_along(start.yaw() + 0.5f * std::sin(u * 4 * std::numbers::pi_v<float>),
                       55 * std::numbers::pi_v<float> / 180);
        cam.distance = 2.6f * std::max(stress.half.x, stress.half.y);
    } else {
        cam.pivot = {stress.center.x + stress.half.x * (4 * u - 3), stress.center.y, stress.center.z};
        cam.look_along(start.yaw(), 30 * std::numbers::pi_v<float> / 180);
        cam.distance = 1100;
    }
}

void benchmark_camera(oe::viewer::Scene& scene, const oe::render::Camera& start, bool map, double t) {
    const float a = static_cast<float>(t) * 2 * std::numbers::pi_v<float>;
    auto& cam = scene.camera;
    cam = start;
    if (map) {
        const auto& b = scene.world_bounds;
        const float hx = (b.max.x - b.min.x) * 0.5f, hy = (b.max.y - b.min.y) * 0.5f;
        cam.pivot = {(b.min.x + b.max.x) * 0.5f + 0.5f * hx * std::sin(a),
                     (b.min.y + b.max.y) * 0.5f + 0.5f * hy * std::sin(2 * a), start.pivot.z};
        cam.look_along(a * 2, (45 + 15 * std::sin(3 * a)) * std::numbers::pi_v<float> / 180);
        cam.distance = 1500 + 4500 * (0.5f + 0.5f * std::cos(2 * a));
    } else {
        cam.look_along(start.yaw() + a, start.pitch());
    }
}

// What --light-compare draws of the lights, frame by frame in turn.
struct LightVariant {
    const char* name;
    std::uint8_t parts;
    bool enhanced;
    bool lamps = true;   // the fixed lamps from the lamp map, not the original's flat glow
    bool shadows = true; // the hero lights' real shadows
    bool bloom = true, wet = true, fog = true;
};
constexpr LightVariant kLightVariants[] = {
    {"none", 0, false},
    {"enhanced", oe::render::kLightAllParts, true},
    {"no lamp map", oe::render::kLightAllParts, true, false},
    {"no light shadows", oe::render::kLightAllParts, true, true, false},
    {"no bloom", oe::render::kLightAllParts, true, true, true, false},
    {"no wet road", oe::render::kLightAllParts, true, true, true, true, false},
    {"no fog light", oe::render::kLightAllParts, true, true, true, true, true, false},
    {"legacy", oe::render::kLightAllParts, false},
    {"coronas", oe::render::kLightCoronas, false},
    {"lit polygons", oe::render::kLightPolygons, false},
    {"radiation", oe::render::kLightRadiation, false}};

// One measured benchmark frame.
struct FrameRecord {
    float t = 0; // position on the camera path; the second pass runs from 1 to 2
    double ms = 0, record_ms = 0, acquire_ms = 0, gpu_ms = 0, update_ms = 0, hud_ms = 0;
    std::uint32_t draws = 0, instances = 0, ui_draws = 0, ui_vertices = 0;
    std::uint64_t triangles = 0;
    std::uint32_t shadow_draws = 0, cache_tiles = 0, dynamic_casters = 0;
    std::uint64_t shadow_triangles = 0;
    bool rebaking = false, fading = false;
    std::uint64_t allocations_before = 0, allocations_after = 0, scene_allocations = 0;
    int variant = -1;    // --light-compare: index into kLightVariants
    double light_ms = 0; // CPU time to build the frame's lights
    std::uint64_t light_allocations = 0;
    std::uint32_t lit_objects = 0, coronas = 0, polygon_vertices = 0, radiation_vertices = 0;
    std::uint32_t surface_lights = 0; // the better look's, before the flash switches them
    double hero_ms = 0;               // CPU time to choose the hero lights and cull for them
    std::uint32_t heroes = 0, hero_casters = 0;
};

// The value `q` (0..1) of the way up the sorted values; reorders them.
double quantile(std::vector<double>& v, double q) {
    if (v.empty()) {
        return 0.0;
    }
    const auto at = static_cast<std::size_t>(q * static_cast<double>(v.size() - 1) + 0.5);
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(at), v.end());
    return v[at];
}

// --light-compare: the frames of `r` whose position on the path is in [from, to), each variant
// against the "none" frame of the same turn of the cycle.
void print_light_comparison(const std::vector<FrameRecord>& r, float from, float to, const char* heading) {
    if (*heading) {
        std::printf("%s\n", heading);
    }
    double fast_none = 0;
    for (std::size_t k = 0; k < std::size(kLightVariants); ++k) {
        std::vector<double> waits, differences;
        double none = -1;
        for (const auto& f : r) {
            const float at = f.t - std::floor(f.t);
            if (at < from || at >= to) {
                continue;
            }
            none = f.variant == 0 ? f.gpu_ms : none;
            if (f.variant == static_cast<int>(k)) {
                waits.push_back(f.gpu_ms);
                if (none >= 0) {
                    differences.push_back(f.gpu_ms - none);
                }
            }
        }
        const std::size_t frames = waits.size();
        const double middle = quantile(waits, 0.5), fast = quantile(waits, 0.1);
        fast_none = k == 0 ? fast : fast_none;
        std::printf("  lights drawn: %-12s GPU median %.2f ms, difference to none %+.3f ms; fastest tenth "
                    "%.2f ms, %+.3f ms (%zu frames)\n",
                    kLightVariants[k].name, middle, quantile(differences, 0.5), fast, fast - fast_none,
                    frames);
    }
}

void print_pass(const char* name, const std::vector<FrameRecord>& all, int pass, bool stress) {
    std::vector<FrameRecord> r;
    for (const auto& f : all) {
        if (static_cast<int>(f.t) == pass) {
            r.push_back(f);
        }
    }
    if (r.empty()) {
        return;
    }
    const std::size_t n = r.size();
    const double dn = static_cast<double>(n);
    double total = 0, record = 0, acquire = 0, gpu = 0, update = 0, draws = 0, instances = 0, triangles = 0;
    double scene_alloc = 0, alloc = 0;
    std::uint32_t max_draws = 0;
    std::uint64_t max_triangles = 0;
    std::vector<double> sorted;
    for (const auto& f : r) {
        total += f.ms;
        record += f.record_ms;
        acquire += f.acquire_ms;
        gpu += f.gpu_ms;
        update += f.update_ms;
        draws += f.draws;
        instances += f.instances;
        triangles += static_cast<double>(f.triangles);
        scene_alloc += static_cast<double>(f.scene_allocations);
        alloc += static_cast<double>(f.allocations_after - f.allocations_before);
        max_draws = std::max(max_draws, f.draws);
        max_triangles = std::max(max_triangles, f.triangles);
        sorted.push_back(f.ms);
    }
    std::sort(sorted.begin(), sorted.end());
    const double avg = total / dn;
    const std::size_t worst = std::max<std::size_t>(1, n / 100);
    double worst_sum = 0;
    for (std::size_t i = n - worst; i < n; ++i) {
        worst_sum += sorted[i];
    }
    std::printf("%s: %zu frames in %.1f s\n", name, n, total / 1000);
    std::printf("  frame time: average %.2f ms (%.1f fps), median %.2f ms, 99th percentile %.2f ms, "
                "1%% low %.1f fps (average of the slowest 1%%), slowest %.1f ms\n",
                avg, 1000.0 / avg, sorted[n / 2], sorted[std::min(n - 1, n * 99 / 100)],
                1000.0 / (worst_sum / static_cast<double>(worst)), sorted.back());
    std::printf("  CPU per frame: culling and animation %.3f ms, upload and draw recording %.3f ms, "
                "waiting for the swapchain %.2f ms",
                update / dn, record / dn, acquire / dn);
    if (gpu > 0) {
        std::vector<double> g;
        for (const auto& f : r) {
            g.push_back(f.gpu_ms);
        }
        std::sort(g.begin(), g.end());
        std::printf(", waiting for the GPU %.2f ms (median %.2f, 99th percentile %.2f, slowest %.2f)",
                    gpu / dn, g[n / 2], g[std::min(n - 1, n * 99 / 100)], g.back());
    }
    std::printf("\n");
    std::printf(
        "  per frame: %.0f draw calls (max %u), %.0f visible instances, %.2fM triangles (max %.2fM)\n",
        draws / dn, max_draws, instances / dn, triangles / dn / 1e6,
        static_cast<double>(max_triangles) / 1e6);
    double shadow_draws = 0, shadow_tris = 0, tiles = 0, dynamic = 0, rebake_ms = 0, rebake_worst = 0,
           rebake_gpu = 0, rebake_gpu_worst = 0;
    std::uint32_t max_tiles = 0;
    std::size_t rebake_frames = 0, rebakes = 0;
    bool was_rebaking = false;
    for (const auto& f : r) {
        shadow_draws += f.shadow_draws;
        shadow_tris += static_cast<double>(f.shadow_triangles);
        tiles += f.cache_tiles;
        dynamic += f.dynamic_casters;
        max_tiles = std::max(max_tiles, f.cache_tiles);
        if (f.rebaking || f.fading) {
            ++rebake_frames;
            rebake_ms += f.ms;
            rebake_worst = std::max(rebake_worst, f.ms);
            rebake_gpu += f.gpu_ms;
            rebake_gpu_worst = std::max(rebake_gpu_worst, f.gpu_ms);
        }
        rebakes += f.rebaking && !was_rebaking ? 1 : 0;
        was_rebaking = f.rebaking;
    }
    if (shadow_draws > 0) {
        std::printf("  shadows per frame: %.0f draw calls, %.2fM triangles, %.2f cache tiles (max %u), %.0f "
                    "dynamic casters\n",
                    shadow_draws / dn, shadow_tris / dn / 1e6, tiles / dn, max_tiles, dynamic / dn);
    }
    if (rebake_frames > 0) {
        std::printf(
            "  sun re-bakes started: %zu; frames re-baking or cross-fading: %zu, average %.2f ms, slowest "
            "%.1f ms\n",
            rebakes, rebake_frames, rebake_ms / static_cast<double>(rebake_frames), rebake_worst);
        if (gpu > 0) {
            std::printf("  GPU wait in those frames: average %.2f ms, slowest %.2f ms\n",
                        rebake_gpu / static_cast<double>(rebake_frames), rebake_gpu_worst);
        }
    }
    if (r.front().variant >= 0) {
        print_light_comparison(r, 0, 1, "");
        if (stress) { // the two camera phases of --light-stress
            print_light_comparison(r, 0, 0.5, "  whole grid:");
            print_light_comparison(r, 0.5, 1, "  close along a row:");
        }
    }
    double light_ms = 0, light_alloc = 0, lit = 0, coronas = 0, polygons = 0, quads = 0;
    std::uint32_t surface_most = 0;
    for (const auto& f : r) {
        light_ms += f.light_ms;
        light_alloc += static_cast<double>(f.light_allocations);
        lit += f.lit_objects;
        coronas += f.coronas;
        polygons += f.polygon_vertices;
        quads += f.radiation_vertices / 6.0;
        surface_most = std::max(surface_most, f.surface_lights);
    }
    if (lit > 0) {
        std::printf("  lights per frame: %.0f lit objects, %.0f coronas, %.0f lit polygon vertices, %.0f "
                    "radiation quads; %.3f ms CPU, %.3f allocations\n",
                    lit / dn, coronas / dn, polygons / dn, quads / dn, light_ms / dn, light_alloc / dn);
        if (surface_most > 0) {
            std::printf("  surface lights in a frame: %u at most\n", surface_most);
        }
    }
    double hero_frames = 0, heroes = 0, hero_casters = 0, hero_ms = 0, hero_worst = 0;
    for (const auto& f : r) {
        if (f.heroes == 0) {
            continue;
        }
        hero_frames += 1;
        heroes += f.heroes;
        hero_casters += f.hero_casters;
        hero_ms += f.hero_ms;
        hero_worst = std::max(hero_worst, f.hero_ms);
    }
    if (hero_frames > 0) {
        std::printf("  lights with real shadows: %.1f per frame, %.0f casters drawn into them; %.3f ms CPU "
                    "(slowest %.3f ms)\n",
                    heroes / hero_frames, hero_casters / hero_frames, hero_ms / hero_frames, hero_worst);
    }
    double hud = 0, hud_worst = 0, ui_draws = 0, ui_vertices = 0;
    for (const auto& f : r) {
        hud += f.hud_ms;
        hud_worst = std::max(hud_worst, f.hud_ms);
        ui_draws += f.ui_draws;
        ui_vertices += f.ui_vertices;
    }
    if (ui_draws > 0) {
        std::printf("  interface per frame: %.3f ms CPU (slowest %.3f ms), %.1f draw calls, %.0f vertices\n",
                    hud / dn, hud_worst, ui_draws / dn, ui_vertices / dn);
    }
    std::printf("  C++ heap allocations per frame on the main thread: %.3f in culling and animation, %.2f in "
                "total (the rest inside SDL and the GPU driver)\n",
                scene_alloc / dn, alloc / dn);
    std::vector<std::size_t> slow(n);
    for (std::size_t i = 0; i < n; ++i) {
        slow[i] = i;
    }
    const std::size_t k = std::min<std::size_t>(6, n);
    std::partial_sort(slow.begin(), slow.begin() + static_cast<std::ptrdiff_t>(k), slow.end(),
                      [&](auto a, auto b) { return r[a].ms > r[b].ms; });
    std::printf("  slowest frames [ms, of which swapchain wait, scene update, draw recording, path position, draws, triangles]:");
    for (std::size_t i = 0; i < k; ++i) {
        const auto& f = r[slow[i]];
        std::printf(" [%.1f %.1f %.1f %.1f %.3f %u %.2fM]", f.ms, f.acquire_ms, f.update_ms, f.record_ms,
                    static_cast<double>(f.t) - pass, f.draws, static_cast<double>(f.triangles) / 1e6);
    }
    std::printf("\n");
}

// --script-event "name[,int[,text]]"; the text may hold commas.
std::optional<oe::server::ScriptEventRequest> parse_script_event(std::string_view arg) {
    oe::server::ScriptEventRequest event;
    const std::size_t first = arg.find(',');
    event.name = std::string(arg.substr(0, first));
    if (event.name.empty() || event.name.size() > oe::sim::kMaxEventNameLength) {
        return std::nullopt;
    }
    if (first == std::string_view::npos) {
        return event;
    }
    std::string_view rest = arg.substr(first + 1);
    const std::size_t second = rest.find(',');
    const std::string_view number = rest.substr(0, second);
    const auto end = number.data() + number.size();
    const auto parsed = std::from_chars(number.data(), end, event.user);
    if (number.empty() || parsed.ec != std::errc{} || parsed.ptr != end) {
        return std::nullopt;
    }
    if (second != std::string_view::npos) {
        event.text = std::string(rest.substr(second + 1));
    }
    return event;
}

// Loads every prototype of the mounted folders on the workers and uploads it.
int check_prototypes(const oe::vfs::Vfs& vfs, oe::viewer::AssetLoader& loader, oe::viewer::GpuAssets& gpu,
                     unsigned threads) {
    const auto start = Clock::now();
    std::size_t requested = 0;
    for (const auto& file : vfs.list()) {
        if (ends_with_ci(file, ".e4p")) {
            loader.request(file);
            ++requested;
        }
    }
    std::size_t ok = 0, no_model = 0, broken = 0, parts = 0;
    std::vector<std::shared_ptr<const oe::viewer::Prototype>> done;
    while (ok + no_model + broken < requested) {
        done.clear();
        loader.take_finished(done);
        for (const auto& p : done) {
            switch (p->status) {
            case oe::viewer::Prototype::Status::Ok:
                ++ok;
                break;
            case oe::viewer::Prototype::Status::NoModel:
                ++no_model;
                break;
            case oe::viewer::Prototype::Status::Broken:
                ++broken;
                break;
            }
            for (const auto& part : p->parts) {
                gpu.model(*part.model);
                for (const auto& t : part.model->textures) {
                    gpu.texture(t.get());
                }
                ++parts;
            }
        }
        if (done.empty()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    }
    const auto& st = loader.stats();
    std::printf(
        "checked %zu prototypes in %.1f s on %u threads: %zu drawable (%zu parts), %zu without model, "
        "%zu broken (drawn as placeholder boxes)\n",
        requested, ms_since(start) / 1000, threads, ok, parts, no_model, broken);
    std::printf(
        "models: %zu loaded, %zu failed, %zu uploads failed; textures: %zu loaded, %zu missing, %zu "
        "failed; %zu skinned models without bind pose, %zu vertices with more than 4 bone influences; "
        "%zu warnings\n",
        st.models.load(), st.models_failed.load(), gpu.placeholders, st.textures.load(),
        st.textures_missing.load(), st.textures_failed.load(), st.skinned_unposed.load(),
        st.skin_influences_truncated.load(), loader.warnings().size());
    if (std::getenv("OE_VIEWER_VERBOSE")) {
        for (const auto& w : loader.warnings()) {
            std::printf("  warning: %s\n", w.c_str());
        }
    }
    return 0;
}

struct Options {
    oe::viewer::ViewOptions view;
    std::string screenshot;
    bool show = false; // screenshot with a visible window
    std::uint32_t width = 1280, height = 720;
    bool list_clips = false;
    double benchmark_s = 0;
    bool model_budget_given = false;
    int detour = 0;
    bool vsync = true;
    bool force_vsync = false;
    bool check_prototypes = false;
    std::string look_file; // --look: a look.toml over every other
    bool offscreen = false;
    bool pipelined = false;
    bool options = false; // the options menu before loading
    bool gpu_wait = false;
    unsigned threads = 0;
    // The graphics switches (render/graphics_settings.hpp): --graphics names the tier (or "saved"),
    // and the single-field flags are applied on top of it once all arguments are read.
    std::string graphics;
    std::vector<std::function<void(oe::render::GraphicsSettings&)>> graphics_overrides;
    bool trust_mod_shaders = false; // --mod-shaders
    float benchmark_sun_speed = 2;
    bool audio = false;
    bool sim = false;            // run the map's simulation
    oe::viewer::LanOptions lan;
    bool lan_list = false;
    bool sim_traffic = false;    // send every vehicle and person somewhere at the start
    bool hud = true;             // with --sim: the game's interface
    std::string map_view;        // start: the map's own first view without --sim; top: all of it from above
    bool debug_hud = false;      // --debug-hud: start with the developer debug overlay visible
    bool debug_buttons = false;
    bool debug_overlay = false;  // --debug-overlay: the original's frame rate and script log lines
    float ui_scale = 1;          // --ui-scale: the HUD's size on top of its even scale
    std::string debug_panel;     // --debug-panel: a panel of it open from the start
    bool measure_lights = false; // --measure-lights
    int measure_graphics = 0;    // --measure-graphics: frames of each variant, 0 off
    float sim_seconds = 0;       // with --screenshot: let the simulation run this long first
    float sim_speed = 1;         // with --sim: the simulation runs this many times faster than real time
    bool roads = false;          // show the road network overlay
    bool squad = false;          // spawn a test squad near the camera
    std::string select;          // with --sim: select this unit at the start
    std::vector<std::string> hud_open;    // with --sim: parts of the interface to open at the start
    std::vector<std::pair<std::string, std::string>> board; // with --sim: who sits in what at the start
    std::string command;                  // with --screenshot: press this command button first
    float pointer_x = -1, pointer_y = -1; // with --screenshot: where the mouse is
    std::string input;                    // --input: a script of clicks and screenshots
    bool depth_prepass = true;
    std::uint32_t fire_demo = 0; // fires lit across the map
    oe::viewer::FireTestConfig fire_test;
    std::uint16_t lights = 0;       // --lights: groups shown switched on
    std::vector<std::string> light_groups; // --lights: groups of light sidecars
    bool lineup = false;            // --lineup: the path is prototype folders
    bool lights_off = false;        // --lights off
    int ray_debug = 0;
    bool ssr_depth_only = false;    // --ssr-depth-only: reflections without the reflection target
    bool lights_enhanced = true;    // --lights legacy: the original's look
    bool distance_fog = true;
    oe::viewer::LightExtras extras; // --wet, --fog: the weather the extras show
    bool wet_given = false;         // --wet: this wetness, not the simulation's
    float snow_cover = -1;          // --snow-cover: this snow everywhere, not the simulation's (< 0: not given)
    float rain = -1, snow = -1;     // --rain, --snow: falling this heavy, not the simulation's weather (-1: not given)
    bool wind_given = false;        // --wind: this wind, not the simulation's
    float wind_x = 0, wind_y = 0;   // m/s
    std::optional<float> storm;     // --storm: this storm intensity, not the simulation's
    bool storm_flash = false;       // --storm-flash: a flash that stays on, for screenshots
    std::size_t light_stress = 0;
    oe::viewer::HoseView::Style hose_style = oe::viewer::HoseView::Style::Auto;
    std::uint32_t hose_stress = 0; // --hose-stress: made-up hoses to measure
    bool hose_demo = false;
    bool fight_demo = false; // --fight-demo
    std::string fight_cop;   // --fight-cop
    bool combat_demo = false;
    bool log_orders = false;
    std::vector<oe::server::ScriptEventRequest> script_events; // --script-event
    bool log_stubs = false;
    bool log_calls = false;
    bool log_all_calls = false;
    bool challenge = false;
    bool light_worst = false;
    std::uint8_t light_parts = oe::render::kLightAllParts;
    bool light_compare = false;
};

} // namespace

namespace oe::viewer {
namespace {

// The VFS backs the script host and its lazy asset lookups across every map.
struct MapSequence {
    vfs::Vfs files;
    std::unique_ptr<server::GameServer> server;
    std::string next_map;
    InputScript script;
    double input_elapsed = 0;
    // Of the first map: the server keeps that mission's unit catalogue when the script changes maps.
    std::optional<std::int32_t> catalog_mission;
};

// The index of the campaign mission played on `map`; 0 (the general unit catalogue) without one.
std::int32_t campaign_mission_index(const vfs::Vfs& files, const std::string& map) {
    const auto campaign = codec::load_campaign([&](std::string_view path) { return files.read(path); });
    const auto* mission = campaign && *campaign ? (*campaign)->find_by_map(map) : nullptr;
    return mission ? mission->index : 0;
}

int run_scene(std::span<const std::string> argv, Session& session, MapSequence& sequence) {
    const auto argc = argv.size();
    Options opt;
    bool explicit_size = false;
    std::vector<std::string> positional;
    for (std::size_t i = 0; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        if (a == "--screenshot") {
            opt.screenshot = next();
        } else if (a == "--show") {
            opt.show = true;
        } else if (a == "--size") {
            explicit_size = true;
            const std::string s = next();
            if (std::sscanf(s.c_str(), "%ux%u", &opt.width, &opt.height) != 2 || opt.width == 0 ||
                opt.height == 0) {
                std::fprintf(stderr, "bad --size %s\n", s.c_str());
                return 2;
            }
        } else if (a == "--clip") {
            opt.view.clip = next();
        } else if (a == "--time") {
            opt.view.time_ms = std::atof(next().c_str());
        } else if (a == "--camera") {
            std::vector<float> v;
            if (!parse_floats(next(), v) || v.size() != 6) {
                std::fprintf(stderr, "--camera needs x,y,z,yaw,pitch,distance\n");
                return 2;
            }
            opt.view.camera = v;
        } else if (a == "--light-stress") {
            opt.light_stress = static_cast<std::size_t>(std::max(0, std::atoi(next().c_str())));
        } else if (a == "--light-worst") {
            opt.light_worst = true;
        } else if (a == "--light-compare") {
            opt.light_compare = true;
        } else if (a == "--light-parts") {
            const std::string list = next();
            opt.light_parts = 0;
            if (list.find("coronas") != std::string::npos) {
                opt.light_parts |= oe::render::kLightCoronas;
            }
            if (list.find("polygons") != std::string::npos) {
                opt.light_parts |= oe::render::kLightPolygons;
            }
            if (list.find("radiation") != std::string::npos) {
                opt.light_parts |= oe::render::kLightRadiation;
            }
        } else if (a == "--lights") {
            const std::string list = next();
            if (list == "off") {
                opt.lights_off = true;
            } else if (!oe::viewer::ViewLights::parse(list, opt.lights, opt.lights_enhanced,
                                                      opt.light_groups)) {
                std::fprintf(stderr,
                             "--lights takes blue, head, brake, special, search, left, right, hazard, "
                             "green, yellow, red, stage1.., ta_.., group:<name>, legacy, enhanced, off\n");
                return 2;
            }
        } else if (a == "--headlights") {
            const std::string v = next();
            if (v != "original" && v != "new") {
                std::fprintf(stderr, "--headlights takes original or new\n");
                return 2;
            }
            opt.graphics_overrides.push_back([original = v == "original"](oe::render::GraphicsSettings& g) {
                g.lights.headlights = original ? oe::render::Headlights::Original : oe::render::Headlights::New;
            });
        } else if (a == "--vehicle-lights") {
            const std::string v = next();
            if (v != "original" && v != "new") {
                std::fprintf(stderr, "--vehicle-lights takes original or new\n");
                return 2;
            }
            opt.graphics_overrides.push_back([original = v == "original"](oe::render::GraphicsSettings& g) {
                g.lights.vehicle_lights =
                    original ? oe::render::VehicleLights::Original : oe::render::VehicleLights::New;
            });
        } else if (a == "--beacons") {
            const std::string v = next();
            if (v != "on" && v != "off") {
                std::fprintf(stderr, "--beacons takes on or off\n");
                return 2;
            }
            opt.graphics_overrides.push_back(
                [on = v == "on"](oe::render::GraphicsSettings& g) { g.lights.beacons = on; });
        } else if (a == "--emergency-shadows") {
            using Emergency = oe::render::ShadowSettings::Emergency;
            const std::string v = next();
            if (v != "off" && v != "sidecar" && v != "all") {
                std::fprintf(stderr, "--emergency-shadows takes off, sidecar or all\n");
                return 2;
            }
            const Emergency chosen = v == "off" ? Emergency::Off : v == "all" ? Emergency::All : Emergency::Sidecar;
            opt.graphics_overrides.push_back(
                [chosen](oe::render::GraphicsSettings& g) { g.shadows.emergency = chosen; });
        } else if (a == "--light-shadows") {
            const std::string v = next();
            if (v != "on" && v != "off") {
                std::fprintf(stderr, "--light-shadows takes on or off\n");
                return 2;
            }
            opt.graphics_overrides.push_back(
                [on = v == "on"](oe::render::GraphicsSettings& g) { g.shadows.light_shadows = on; });
        } else if (a == "--night-windows" || a == "--window-light") {
            const std::string v = next();
            if (v != "on" && v != "off") {
                std::fprintf(stderr, "%s takes on or off\n", a.c_str());
                return 2;
            }
            opt.graphics_overrides.push_back([night = a == "--night-windows", on = v == "on"](
                                                 oe::render::GraphicsSettings& g) {
                (night ? g.night_windows.on : g.night_windows.ground_light) = on;
            });
        } else if (a == "--window-density" || a == "--window-brightness") {
            const std::string v = next();
            float amount = 0;
            const float most = a == "--window-density" ? 1.0f : 2.0f;
            if (std::sscanf(v.c_str(), "%f", &amount) != 1 || !(amount >= 0 && amount <= most)) {
                std::fprintf(stderr, "%s takes a number from 0 to %g\n", a.c_str(), static_cast<double>(most));
                return 2;
            }
            opt.graphics_overrides.push_back([density = a == "--window-density", amount](
                                                 oe::render::GraphicsSettings& g) {
                (density ? g.night_windows.density : g.night_windows.brightness) = amount;
            });
        } else if (a == "--bloom" || a == "--wet" || a == "--fog") {
            const std::string v = next();
            float amount = 0;
            if (std::sscanf(v.c_str(), "%f", &amount) != 1 || !(amount >= 0 && amount <= 8)) {
                std::fprintf(stderr, "%s takes a number from 0 to 8\n", a.c_str());
                return 2;
            }
            if (a == "--bloom") {
                opt.graphics_overrides.push_back(
                    [amount](oe::render::GraphicsSettings& g) { g.lights.bloom = amount; });
            } else {
                (a == "--wet" ? opt.extras.wet : opt.extras.fog) = amount;
            }
            opt.wet_given |= a == "--wet";
        } else if (a == "--model-budget") {
            const double mb = std::atof(next().c_str());
            if (!(mb >= 1)) {
                std::fprintf(stderr, "--model-budget takes megabytes\n");
                return 2;
            }
            opt.view.model_budget = static_cast<std::uint64_t>(mb * (1 << 20));
            opt.model_budget_given = true;
        } else if (a == "--detour") {
            opt.detour = std::atoi(next().c_str());
        } else if (a == "--distance-fog") {
            const std::string v = next();
            if (v != "on" && v != "off") {
                std::fprintf(stderr, "--distance-fog takes on or off\n");
                return 2;
            }
            opt.distance_fog = v == "on";
        } else if (a == "--snow-cover") {
            const std::string v = next();
            float amount = 0;
            if (std::sscanf(v.c_str(), "%f", &amount) != 1 || !(amount >= 0 && amount <= 1)) {
                std::fprintf(stderr, "--snow-cover takes a number from 0 to 1\n");
                return 2;
            }
            opt.snow_cover = amount;
        } else if (a == "--rain" || a == "--snow") {
            float amount = 0;
            if (std::sscanf(next().c_str(), "%f", &amount) != 1 || !(amount >= 0 && amount <= 1)) {
                std::fprintf(stderr, "%s takes a number from 0 to 1\n", a.c_str());
                return 2;
            }
            (a == "--rain" ? opt.rain : opt.snow) = amount;
        } else if (a == "--wind") {
            float speed = 0, degrees = 0;
            if (std::sscanf(next().c_str(), "%f,%f", &speed, &degrees) < 1 || !(speed >= 0 && speed <= 60)) {
                std::fprintf(stderr, "--wind takes <m/s>,<degrees>, the speed from 0 to 60\n");
                return 2;
            }
            const float radians = degrees * 3.14159265f / 180.0f;
            opt.wind_x = speed * std::cos(radians);
            opt.wind_y = speed * std::sin(radians);
            opt.wind_given = true;
        } else if (a == "--splashes") {
            const std::string v = next();
            if (v != "on" && v != "off") {
                std::fprintf(stderr, "--splashes takes on or off\n");
                return 2;
            }
            opt.graphics_overrides.push_back(
                [on = v == "on"](oe::render::GraphicsSettings& g) { g.precipitation.splashes = on; });
        } else if (a == "--rain-look") {
            const std::string v = next();
            if (v != "simple" && v != "detailed") {
                std::fprintf(stderr, "--rain-look takes simple or detailed\n");
                return 2;
            }
            opt.graphics_overrides.push_back([on = v == "detailed"](oe::render::GraphicsSettings& g) {
                g.precipitation.detailed_rain = on;
            });
        } else if (a == "--far-layers") {
            const int n = std::atoi(next().c_str());
            if (n < 0 || n > 8) {
                std::fprintf(stderr, "--far-layers takes 0 to 8\n");
                return 2;
            }
            opt.graphics_overrides.push_back([n](oe::render::GraphicsSettings& g) {
                g.precipitation.far_layers = static_cast<std::uint32_t>(n);
            });
        } else if (a == "--storm") {
            const std::string v = next();
            float amount = 0;
            if (std::sscanf(v.c_str(), "%f", &amount) != 1 || !(amount >= 0 && amount <= 1)) {
                std::fprintf(stderr, "--storm takes a number from 0 to 1\n");
                return 2;
            }
            opt.storm = amount;
        } else if (a == "--storm-flash") {
            opt.storm_flash = true;
            if (!opt.storm) {
                opt.storm = 1.0f;
            }
        } else if (a == "--time-of-day") {
            const std::string value = next();
            int h = 0, m = 0;
            if (value == "off") {
                opt.view.daylight = false;
            } else if (std::sscanf(value.c_str(), "%d:%d", &h, &m) >= 1 && h >= 0 && h < 24 && m >= 0 &&
                       m < 60) {
                opt.view.time_of_day = h * 3600.0 + m * 60.0;
            } else {
                std::fprintf(stderr, "--time-of-day: expected HH:MM or off\n");
                return 2;
            }
        } else if (a == "--lineup") {
            opt.lineup = true;
        } else if (a == "--list-clips") {
            opt.list_clips = true;
        } else if (a == "--benchmark") {
            opt.benchmark_s = std::atof(next().c_str());
            if (opt.benchmark_s <= 0) {
                std::fprintf(stderr, "--benchmark needs a number of seconds\n");
                return 2;
            }
            opt.vsync = false;
        } else if (a == "--audio") {
            opt.audio = true;
        } else if (a == "--check-prototypes") {
            opt.check_prototypes = true;
        } else if (a == "--vsync") {
            opt.force_vsync = true;
        } else if (a == "--no-vsync") {
            opt.vsync = false;
        } else if (a == "--msaa") {
            const auto samples = static_cast<std::uint32_t>(std::max(1, std::atoi(next().c_str())));
            opt.graphics_overrides.push_back(
                [samples](oe::render::GraphicsSettings& g) { g.anti_aliasing.msaa_samples = samples; });
        } else if (a == "--render-scale") {
            const auto scale = static_cast<float>(std::atof(next().c_str()));
            opt.graphics_overrides.push_back(
                [scale](oe::render::GraphicsSettings& g) { g.resolution.scale = scale; });
        } else if (a == "--graphics") {
            opt.graphics = next();
            if (opt.graphics != "saved" && !oe::render::parse_graphics_tier(opt.graphics)) {
                std::fprintf(stderr, "--graphics takes low, medium, high, ultra or saved\n");
                return 2;
            }
        } else if (a == "--smaa") {
            const auto q = oe::render::parse_smaa_quality(next());
            if (!q) {
                std::fprintf(stderr, "--smaa takes off, low or high\n");
                return 2;
            }
            opt.graphics_overrides.push_back([q](oe::render::GraphicsSettings& g) { g.anti_aliasing.smaa = *q; });
        } else if (a == "--mod-shaders") {
            opt.graphics_overrides.push_back([](oe::render::GraphicsSettings& g) { g.mod_shaders = true; });
            opt.trust_mod_shaders = true;
        } else if (a == "--look") {
            opt.look_file = next();
        } else if (a == "--no-look") {
            opt.graphics_overrides.push_back([](oe::render::GraphicsSettings& g) { g.looks = false; });
        } else if (a == "--colour") {
            const std::string v = next();
            const auto& names = oe::render::kLookPresetNames;
            const auto found = std::find(std::begin(names), std::end(names), v);
            if (found == std::end(names)) {
                std::fprintf(stderr, "--colour takes off, photoreal, cinematic, film, warm, cold or vivid\n");
                return 2;
            }
            const auto preset = static_cast<oe::render::LookPreset>(found - std::begin(names));
            opt.graphics_overrides.push_back(
                [preset](oe::render::GraphicsSettings& g) { g.look_preset = preset; });
        } else if (a == "--sky") {
            using oe::render::SkyQuality;
            const auto v = next();
            const std::string_view names[] = {"off", "low", "medium", "high"};
            const auto found = std::find(std::begin(names), std::end(names), v);
            if (found == std::end(names)) {
                std::fprintf(stderr, "--sky takes off, low, medium or high\n");
                return 2;
            }
            const auto quality = static_cast<SkyQuality>(found - std::begin(names));
            opt.graphics_overrides.push_back(
                [quality](oe::render::GraphicsSettings& g) { g.sky.quality = quality; });
        } else if (a == "--style") {
            using oe::render::SceneStyle;
            const auto v = next();
            SceneStyle style = SceneStyle::Classic;
            if (v == "photographic") style = SceneStyle::Photographic;
            else if (v != "classic") {
                std::fprintf(stderr, "--style takes classic or photographic\n");
                return 2;
            }
            opt.graphics_overrides.push_back([style](oe::render::GraphicsSettings& g) { g.style = style; });
        } else if (a == "--raytrace") {
            const auto name = next();
            auto mode = oe::render::RayMode::Off;
            if (name == "gpu") mode = oe::render::RayMode::Gpu;
            else if (name == "cpu") mode = oe::render::RayMode::Cpu;
            else if (name != "off") {
                std::fprintf(stderr, "--raytrace takes off, gpu or cpu\n");
                return 2;
            }
            opt.graphics_overrides.push_back([mode](oe::render::GraphicsSettings& g) { g.rays.mode = mode; });
        } else if (a == "--ray-debug") {
            const auto view = next();
            if (view == "sun") opt.ray_debug = 1;
            else if (view == "mirror") opt.ray_debug = 2;
            else if (view == "bounce") opt.ray_debug = 3;
            else if (view == "lamps") opt.ray_debug = 4;
            else {
                std::fprintf(stderr, "--ray-debug takes sun, mirror, bounce or lamps\n");
                return 2;
            }
        } else if (a == "--ssr") {
            const auto q = oe::render::parse_ssr_quality(next());
            if (!q) {
                std::fprintf(stderr, "--ssr takes off, low, medium or high\n");
                return 2;
            }
            opt.graphics_overrides.push_back([q](oe::render::GraphicsSettings& g) { g.reflections.quality = *q; });
        } else if (a == "--ssr-depth-only") {
            opt.ssr_depth_only = true;
        } else if (a == "--pipelined") {
            opt.pipelined = true;
        } else if (a == "--offscreen") {
            opt.offscreen = true;
        } else if (a == "--gpu-wait") {
            opt.gpu_wait = true;
        } else if (a == "--shadows") {
            const std::string q = next();
            if (q != "off" && q != "low" && q != "high") {
                std::fprintf(stderr, "--shadows takes off, low or high\n");
                return 2;
            }
            const auto chosen = q == "off"   ? oe::render::ShadowQuality::Off
                                : q == "low" ? oe::render::ShadowQuality::Low
                                             : oe::render::ShadowQuality::High;
            opt.graphics_overrides.push_back(
                [chosen](oe::render::GraphicsSettings& g) { g.shadows.sun = chosen; });
        } else if (a == "--sun") {
            std::vector<float> v;
            if (!parse_floats(next(), v) || v.size() != 2) {
                std::fprintf(stderr, "--sun needs azimuth,elevation\n");
                return 2;
            }
            opt.view.sun_azimuth = v[0];
            opt.view.sun_elevation = std::clamp(v[1], 3.0f, 90.0f);
        } else if (a == "--sun-speed") {
            opt.view.sun_speed = static_cast<float>(std::atof(next().c_str()));
            opt.benchmark_sun_speed = opt.view.sun_speed;
        } else if (a == "--water") {
            const std::string q = next();
            if (q != "off" && q != "low" && q != "high") {
                std::fprintf(stderr, "--water takes off, low or high\n");
                return 2;
            }
            const auto chosen = q == "off"   ? oe::render::WaterQuality::Off
                                : q == "low" ? oe::render::WaterQuality::Low
                                             : oe::render::WaterQuality::High;
            opt.graphics_overrides.push_back(
                [chosen](oe::render::GraphicsSettings& g) { g.water.quality = chosen; });
        } else if (a == "--decals" || a == "--depth-prepass") {
            const std::string v = next();
            if (v != "on" && v != "off") {
                std::fprintf(stderr, "%s takes on or off\n", a.c_str());
                return 2;
            }
            (a == "--decals" ? opt.view.overlays : opt.depth_prepass) = v == "on";
        } else if (a == "--fire") {
            const std::string q = next();
            if (q != "off" && q != "low" && q != "high") {
                std::fprintf(stderr, "--fire takes off, low or high\n");
                return 2;
            }
            const auto chosen = q == "off"   ? oe::render::FireQuality::Off
                                : q == "low" ? oe::render::FireQuality::Low
                                             : oe::render::FireQuality::High;
            opt.graphics_overrides.push_back(
                [chosen](oe::render::GraphicsSettings& g) { g.fire.quality = chosen; });
        } else if (a == "--fire-demo") {
            opt.fire_demo = static_cast<std::uint32_t>(std::max(0, std::atoi(next().c_str())));
        } else if (a == "--fire-test") {
            const std::string t = oe::vfs::fold_case(next());
            opt.fire_test.enabled = true;
            if (t == "all") {
                opt.fire_test.all_types = true;
            } else {
                opt.fire_test.has_fire = true;
                if (t == "solid") {
                    opt.fire_test.type = oe::model::FireType::Solid;
                } else if (t == "plastic") {
                    opt.fire_test.type = oe::model::FireType::Plastic;
                } else if (t == "liquid") {
                    opt.fire_test.type = oe::model::FireType::Liquid;
                } else if (t == "gas") {
                    opt.fire_test.type = oe::model::FireType::Gas;
                } else if (t == "electrical") {
                    opt.fire_test.type = oe::model::FireType::Electrical;
                } else if (t == "vegetation") {
                    opt.fire_test.type = oe::model::FireType::Vegetation;
                } else if (t == "metal") {
                    opt.fire_test.type = oe::model::FireType::Metal;
                } else {
                    std::fprintf(stderr, "--fire-test takes solid, plastic, liquid, gas, electrical, "
                                         "vegetation, metal or all\n");
                    return 2;
                }
            }
        } else if (a == "--fire-test-agent") {
            const std::string k = oe::vfs::fold_case(next());
            opt.fire_test.enabled = true;
            if (k == "jet") {
                opt.fire_test.agent = oe::model::AgentKind::Water;
                opt.fire_test.agent_spray = false;
            } else if (k == "spray") {
                opt.fire_test.agent = oe::model::AgentKind::Water;
                opt.fire_test.agent_spray = true;
            } else if (k == "foam") {
                opt.fire_test.agent = oe::model::AgentKind::Foam;
            } else if (k == "powder") {
                opt.fire_test.agent = oe::model::AgentKind::Powder;
            } else if (k == "co2") {
                opt.fire_test.agent = oe::model::AgentKind::CO2;
            } else {
                std::fprintf(stderr, "--fire-test-agent takes jet, spray, foam, powder or co2\n");
                return 2;
            }
        } else if (a == "--fire-test-event") {
            const std::string ev = oe::vfs::fold_case(next());
            opt.fire_test.enabled = true;
            if (ev == "explosion") {
                opt.fire_test.event = oe::model::FireEventKind::Explosion;
            } else if (ev == "flareup") {
                opt.fire_test.event = oe::model::FireEventKind::FlareUp;
            } else if (ev == "arc") {
                opt.fire_test.event = oe::model::FireEventKind::Arc;
            } else {
                std::fprintf(stderr, "--fire-test-event takes explosion, flareup or arc\n");
                return 2;
            }
        } else if (a == "--shadow-debug") {
            opt.view.shadow_debug = true;
        } else if (a == "--options") {
            opt.options = true;
        } else if (a == "--protocol-version") {
            std::printf("%u\n", unsigned(oe::net::kProtocolVersion));
            return 0;
        } else if (a == "--lan-list") {
            opt.lan_list = true;
        } else if (a == "--online-bridge") {
            opt.lan.online = true; // internal interface used by oe-online
        } else if (a == "--lan-host") {
            opt.sim = opt.lan.host = true;
        } else if (a == "--no-discovery") {
            opt.lan.advertise = false;
        } else if (a == "--lobby-players") {
            const auto arg = next();
            const auto end = arg.data() + arg.size();
            const auto r = std::from_chars(arg.data(), end, opt.lan.lobby_players);
            if (r.ec != std::errc{} || r.ptr != end || opt.lan.lobby_players < 1 ||
                opt.lan.lobby_players > 4) {
                std::fprintf(stderr, "--lobby-players needs a number from 1 to 4\n");
                return 2;
            }
        } else if (a == "--port") {
            const auto arg = next();
            const auto end = arg.data() + arg.size();
            const auto r = std::from_chars(arg.data(), end, opt.lan.port);
            if (r.ec != std::errc{} || r.ptr != end || !opt.lan.port) {
                std::fprintf(stderr, "--port needs a number from 1 to 65535\n");
                return 2;
            }
        } else if (a == "--ban-ip") {
            opt.lan.bans.push_back(next());
        } else if (a == "--join") {
            opt.sim = true;
            opt.lan.endpoint = next();
            if (opt.lan.endpoint.empty()) {
                std::fprintf(stderr, "--join needs a host or auto\n");
                return 2;
            }
        } else if (a == "--player") {
            opt.lan.player = next();
        } else if (a == "--pin") {
            opt.lan.pin = next();
            if (opt.lan.pin.size() != 64) {
                std::fprintf(stderr, "--pin needs the host's 64-character fingerprint\n");
                return 2;
            }
        } else if (a == "--allow-mismatch") {
            opt.lan.allow_mismatch = true;
        } else if (a == "--sim") {
            opt.sim = true;
        } else if (a == "--realistic-fire") {
            opt.lan.original_fire = false;
        } else if (a == "--no-unstuck") {
            opt.lan.unstuck_vehicles = false;
        } else if (a == "--no-full-response") {
            opt.lan.blue_lights_full_response = false;
        } else if (a == "--dynamic-walk") {
            opt.lan.squad_always_run = false;
        } else if (a == "--traffic") {
            opt.sim = opt.sim_traffic = true;
        } else if (a == "--sim-speed") {
            opt.sim_speed = std::max(0.1f, static_cast<float>(std::atof(next().c_str())));
        } else if (a == "--sim-time") {
            opt.sim = true;
            opt.sim_seconds = static_cast<float>(std::atof(next().c_str()));
        } else if (a == "--roads") {
            opt.sim = opt.roads = true;
        } else if (a == "--squad") {
            opt.sim = opt.squad = true;
        } else if (a == "--hose") {
            const std::string style = next();
            opt.hose_style = style == "flat"   ? oe::viewer::HoseView::Style::Flat
                             : style == "tube" ? oe::viewer::HoseView::Style::Tube
                                               : oe::viewer::HoseView::Style::Auto;
        } else if (a == "--hose-demo") {
            opt.hose_demo = true;
        } else if (a == "--fight-demo") {
            opt.sim = opt.squad = opt.fight_demo = true;
        } else if (a == "--fight-cop") {
            opt.fight_cop = next();
        } else if (a == "--combat-demo") {
            opt.combat_demo = true;
        } else if (a == "--log-calls") {
            opt.log_calls = true;
        } else if (a == "--log-all-calls") {
            opt.log_calls = opt.log_all_calls = true;
        } else if (a == "--log-stubs") {
            opt.log_stubs = true;
        } else if (a == "--log-orders") {
            opt.log_orders = true;
        } else if (a == "--script-event") {
            const auto event = parse_script_event(next());
            if (!event) {
                std::fprintf(stderr, "--script-event needs <name>[,<int>[,<text>]], the name 1 to 128 "
                                     "characters\n");
                return 2;
            }
            opt.script_events.push_back(*event);
        } else if (a == "--challenge") {
            opt.sim = opt.challenge = true;
        } else if (a == "--hose-stress") {
            opt.hose_stress = static_cast<std::uint32_t>(std::max(0, std::atoi(next().c_str())));
        } else if (a == "--map-view") {
            const std::string v = next();
            if (v != "start" && v != "top") {
                std::fprintf(stderr, "--map-view takes start or top\n");
                return 2;
            }
            opt.map_view = v;
        } else if (a == "--no-hud") {
            opt.hud = false;
        } else if (a == "--debug-buttons") {
            opt.debug_buttons = true;
        } else if (a == "--debug-overlay") {
            opt.debug_overlay = true;
        } else if (a == "--ui-scale") {
            opt.ui_scale = static_cast<float>(std::atof(next().c_str()));
        } else if (a == "--debug-hud") {
            opt.debug_hud = true;
        } else if (a == "--measure-lights") {
            opt.measure_lights = true;
        } else if (a == "--measure-graphics") {
            opt.measure_graphics = 40;
            if (i + 1 < argc && std::isdigit(static_cast<unsigned char>(argv[i + 1][0]))) {
                opt.measure_graphics = std::max(5, std::atoi(next().c_str()));
            }
        } else if (a == "--debug-panel") {
            opt.debug_hud = true;
            opt.debug_panel = next();
        } else if (a == "--select") {
            opt.sim = true;
            opt.select = next();
        } else if (a == "--board") {
            opt.sim = true;
            const std::string seat = next();
            const auto at = seat.find('=');
            if (at == std::string::npos) {
                std::fprintf(stderr, "--board: expected <person>=<vehicle>, not %s\n", seat.c_str());
            } else {
                opt.board.emplace_back(seat.substr(0, at), seat.substr(at + 1));
            }
        } else if (a == "--hud-open") {
            opt.sim = true;
            opt.hud_open.push_back(next());
        } else if (a == "--input") {
            opt.sim = true;
            opt.input = next();
        } else if (a == "--command") {
            opt.sim = true;
            opt.command = next();
        } else if (a == "--pointer") {
            const std::string v = next();
            if (std::sscanf(v.c_str(), "%f,%f", &opt.pointer_x, &opt.pointer_y) != 2) {
                std::fprintf(stderr, "--pointer wants x,y\n");
                return 2;
            }
        } else if (a == "--threads") {
            opt.threads = static_cast<unsigned>(std::max(1, std::atoi(next().c_str())));
        } else if (a == "-h" || a == "--help") {
            usage();
            return 0;
        } else if (a.starts_with("--")) {
            std::fprintf(stderr, "unknown option %s\n", a.c_str());
            usage();
            return 2;
        } else {
            positional.push_back(a);
        }
    }
    if (opt.lan_list) {
        auto games = oe::net::discover_lan();
        if (!games) {
            std::fprintf(stderr, "%s\n", games.error().message.c_str());
            return 1;
        }
        for (const auto& game : *games) {
            std::printf("%s  %s  protocol %u%s\n", game.endpoint.c_str(), game.map.c_str(), game.protocol,
                        game.protocol == oe::net::kProtocolVersion ? "" : " (incompatible)");
        }
        if (games->empty()) {
            std::printf("No LAN games found. You can still use --join host:port.\n");
        }
        return 0;
    }
    const bool joining = !opt.lan.endpoint.empty();
    if (!opt.script_events.empty() && (!opt.sim || joining)) {
        std::fprintf(stderr, "--script-event needs --sim, on the host\n");
        return 2;
    }
    if (opt.lan.online && ((!joining && !opt.lan.host) || (opt.lan.host && opt.lan.advertise))) {
        std::fprintf(stderr, "use oe-online for internet play\n");
        return 2;
    }
    if ((joining && opt.lan.host) || (!joining && !opt.lan.pin.empty()) ||
        (!opt.lan.host && (opt.lan.lobby_players || !opt.lan.bans.empty() || !opt.lan.advertise ||
                           opt.lan.port != oe::net::kLanPort))) {
        std::fprintf(
            stderr,
            "use --lan-host [--port N] [--ban-ip address] or --join host[:port] [--pin fingerprint]\n");
        return 2;
    }
    if (positional.size() < (opt.check_prototypes ? 1u : 2u)) {
        usage();
        return 2;
    }
    if (opt.check_prototypes) {
        positional.emplace_back(); // no path: every mount is a folder
    }

    // Mount the game (its Data folder if given the install folder), then the mods.
    const bool continuing = sequence.server != nullptr;
    const auto* mounted = (joining || opt.lan.host) ? session.mounts : nullptr;
    for (std::size_t i = 0; !continuing && !mounted && i + 1 < positional.size(); ++i) {
        std::filesystem::path dir = to_path(positional[i]);
        if (i == 0 && std::filesystem::is_directory(dir / "Data")) {
            dir /= "Data";
        }
        auto mount = oe::vfs::open_mount(dir);
        if (!mount) {
            std::fprintf(stderr, "%s\n", mount.error().message.c_str());
            return 1;
        }
        sequence.files.add_mount(i == 0 ? "base" : "mod" + std::to_string(i), std::move(*mount));
    }
    const auto& vfs = mounted ? *mounted : sequence.files;
    std::string path = continuing ? sequence.next_map : positional.back();
    // Use the logical map name for minimap and freeplay lookups as well as loading.
    if (ends_with_ci(path, "/map.toml") || ends_with_ci(path, "\\map.toml")) {
        path.replace(path.size() - 9, 9, ".oemap");
    }
    const bool is_map = continuing || ends_with_ci(path, ".e4m") || ends_with_ci(path, ".oemap") ||
                        oe::viewer::is_flat_map(path);
    if ((joining || opt.lan.host) && (!is_map || opt.lineup || opt.check_prototypes)) {
        std::fprintf(stderr, "LAN play needs a map or flat\n");
        return 2;
    }
    if (!opt.check_prototypes && !opt.lineup && !is_map && !ends_with_ci(path, ".v3o") &&
        !ends_with_ci(path, ".e4p")) {
        std::fprintf(stderr, "%s: unsupported file type (expected a model, prototype, .e4m, .oemap or map.toml)\n", path.c_str());
        return 1;
    }

    oe::drivers::RendererConfig config;
    config.shared_window = session.window;
    config.window =
        (opt.screenshot.empty() || opt.show) && !opt.list_clips && !opt.check_prototypes && !opt.offscreen;
    if (opt.offscreen && opt.benchmark_s <= 0) {
        std::fprintf(stderr, "--offscreen needs --benchmark\n");
        return 2;
    }
    if (session.window && explicit_size && config.window) {
        oe::drivers::configure_window(*session.window, false, static_cast<int>(opt.width),
                                      static_cast<int>(opt.height));
    }
    config.width = opt.width;
    config.height = opt.height;
    config.vsync = opt.vsync || opt.force_vsync;
    config.wait_for_gpu = opt.gpu_wait;
    config.depth_prepass = opt.depth_prepass;
    config.debug_ui = config.window && opt.screenshot.empty() && opt.benchmark_s <= 0 && !opt.offscreen;

    // The graphics settings, the one source of the switches of docs/graphics-plan.md: the tier of
    // --graphics (or High), or in a window you play in what the user saved, then the single-field
    // flags on top. Screenshots and benchmarks never read the saved file unless --graphics saved,
    // so their pictures and numbers compare.
    oe::render::GraphicsSettings graphics;
    std::filesystem::path graphics_file;
    const bool use_saved = opt.graphics == "saved" || (opt.graphics.empty() && config.debug_ui);
    if (use_saved || config.debug_ui) {
        if (auto folder = oe::drivers::preferences_folder("graphics")) {
            graphics_file = to_path(*folder) / "graphics.toml";
        }
    }
    if (const auto tier = oe::render::parse_graphics_tier(opt.graphics)) {
        graphics = oe::render::GraphicsSettings::for_tier(*tier);
    } else if (use_saved && !graphics_file.empty()) {
        const auto saved = oe::render::load_graphics_settings(graphics_file);
        for (const std::string& warning : saved.warnings) {
            std::fprintf(stderr, "graphics settings: %s\n", warning.c_str());
        }
        if (saved.found) {
            graphics = saved.settings;
        }
    }
    for (const auto& change : opt.graphics_overrides) {
        change(graphics);
    }
    graphics.sanitize();
    config.msaa_samples = graphics.anti_aliasing.msaa_samples;
    opt.view.shadows = graphics.shadows.sun; // what the scene is loaded with
    opt.view.water = graphics.water.quality;
    config.title = session.window ? "OpenEmery" : "oe-viewer - " + path;
    if (config.debug_ui) {
        if (auto folder = oe::drivers::preferences_folder("oe-viewer")) {
            config.ui_settings_file = *folder + "imgui.ini";
        }
    }
    // Mod shaders: the trust list and the crash marker are the player's; scripted runs keep neither.
    oe::drivers::ModShaderSession mod_shaders(
        config.debug_ui ? oe::drivers::graphics_preferences_folder() : std::filesystem::path(),
        opt.trust_mod_shaders);
    config.mod_shaders = mod_shaders.load(vfs, graphics.mod_shaders);
    bool mod_shaders_loaded = graphics.mod_shaders;
    auto renderer = oe::drivers::Renderer::create(config);
    if (!renderer) {
        std::fprintf(stderr, "cannot start the renderer: %s\n", renderer.error().message.c_str());
        return 1;
    }
    oe::drivers::Renderer& gpu = **renderer;
    gpu.set_pipelined(opt.pipelined);
    gpu.set_debug_ui_visible(opt.debug_hud);
    const unsigned threads =
        opt.threads ? opt.threads : std::clamp(std::thread::hardware_concurrency(), 2u, 9u) - 1;
    oe::viewer::AssetLoader loader(vfs, threads);
    oe::viewer::GpuAssets assets(gpu, loader);

    if (opt.check_prototypes) {
        return check_prototypes(vfs, loader, assets, threads);
    }

    if (opt.options &&
        !oe::viewer::run_options_screen(loader, gpu, opt.screenshot, opt.width, opt.height, opt.pointer_x,
                                        opt.pointer_y)) {
        return 0; // the window was closed
    }
    if (opt.options && !opt.screenshot.empty()) {
        return 0;
    }

    oe::viewer::SimView sim_view;
    oe::viewer::LoadingHost* const loading = opt.screenshot.empty() ? session.loading : nullptr;
    if (loading) {
        loading->open(gpu, loader, assets);
        sim_view.set_loading(loading);
    }
    if (opt.lan.host || joining) {
        opt.lan.challenge = opt.challenge;
        auto ready = sim_view.prepare_lobby(loader, gpu, path, opt.lan, config.debug_ui,session);
        if (!ready) {
            session.error=ready.error().message;
            std::fprintf(stderr, "Lobby: %s\n", ready.error().message.c_str());
            return 1;
        }
        if (!*ready)
            return 0;
        gpu.set_debug_ui_visible(opt.debug_hud);
    }
    const auto load_start = Clock::now();
    oe::viewer::Scene scene;
    if (!opt.look_file.empty()) {
        scene.look.set_extra_file(std::filesystem::path(
            std::u8string(opt.look_file.begin(), opt.look_file.end())));
    }
    if (const auto memory = oe::drivers::system_memory_bytes(); memory > 0 && !opt.model_budget_given) {
        opt.view.model_budget = std::max<std::uint64_t>(memory / 4, std::uint64_t{2} << 30);
    }
    opt.view.simulated = opt.sim;
    oe::viewer::MapStream stream;
    std::vector<oe::viewer::LineupItem> lineup;
    oe::Result<void> loaded;
    if (opt.lineup) {
        if (auto found = oe::viewer::load_lineup_view(loader, assets, gpu, path, opt.view, scene); found) {
            lineup = std::move(*found);
        } else {
            loaded = found.error();
        }
    } else {
        opt.view.use_map_camera = (opt.sim || opt.map_view == "start") && !opt.view.camera;
        if (is_map && loading) {
            std::optional<oe::model::TerrainTexture> floor;
            oe::Result<oe::model::Map> map = oe::make_error("not read");
            oe::viewer::run_loading(loading, {"Reading the map", {}, 0.08f},
                                    [&] { map = oe::server::read_map(vfs, path, &floor); });
            loading->draw({"Building the city", {}, 0.25f});
            if (map) {
                loaded = stream.start(loader, assets, gpu, *map, path, opt.view, scene, floor ? &*floor : nullptr);
            } else {
                loaded = map.error();
            }
            loading->draw({"Building the city", {}, 0.4f});
        } else {
            loaded = is_map ? stream.start(loader, assets, gpu, path, opt.view, scene)
                            : oe::viewer::load_model_view(loader, assets, gpu, path, opt.view, scene);
        }
    }
    if (!loaded) {
        std::fprintf(stderr, "%s: %s\n", path.c_str(), loaded.error().message.c_str());
        return 1;
    }
    if (is_map && opt.map_view == "top") {
        if (const auto map = oe::server::read_map(vfs, path)) { // the played part, seen from above
            const auto b = oe::server::playable_bounds(*map);
            const float aspect = static_cast<float>(opt.width) / static_cast<float>(std::max(1u, opt.height));
            const float half = std::min((b[3] - b[1]) * 0.5f, (b[2] - b[0]) * 0.5f / aspect);
            scene.camera.fov = 0.2f;
            scene.camera.look_along(0, 1.55f);
            scene.camera.pivot = {(b[0] + b[2]) * 0.5f, (b[1] + b[3]) * 0.5f, scene.camera.pivot.z};
            scene.camera.distance = half / std::tan(scene.camera.fov * 0.5f);
            opt.distance_fog = false;
        }
    }
    std::array<std::unique_ptr<oe::viewer::ScreenVideo>, oe::sim::kMaxScreenVideos> screen_videos;
    oe::viewer::HudView hud;
    // Why a mod's shaders are or are not used, once per message: the console and the message line.
    std::size_t mod_messages_shown = 0;
    bool reload_mod_shaders = false; // the debug HUD's button or a change of trust
    auto report_mod_shaders = [&] {
        const auto& messages = gpu.mod_shader_messages();
        for (; mod_messages_shown < messages.size(); ++mod_messages_shown) {
            const std::string text = oe::drivers::describe(messages[mod_messages_shown]);
            std::fprintf(stderr, "Mod shaders: %s\n", text.c_str());
            if (messages[mod_messages_shown].problem) {
                hud.notice("Mod shaders: " + text);
            }
        }
    };
    report_mod_shaders();
    if (opt.sim && is_map) {
        if (!sequence.catalog_mission) sequence.catalog_mission = campaign_mission_index(vfs, path);
        sim_view.set_catalog_mission(*sequence.catalog_mission);
    }
    if (opt.sim && is_map && opt.hud) {
        // Before the simulation: it sets the clock.
        hud.load(loader, gpu, path, *sequence.catalog_mission, scene);
        hud.set_debug_overlay(opt.debug_overlay);
        hud.debug_buttons() = opt.debug_buttons;
        hud.set_ui_scale(opt.ui_scale);
    }
    if (opt.sim && is_map) {
        if (opt.challenge) {
            sim_view.challenge();
        }
        if (opt.log_calls) {
            sim_view.log_calls("call-log.txt", opt.log_all_calls);
        }
        if (opt.log_stubs) {
            sim_view.report_scripts("stub-log.txt");
        }
        sim_view.raise_script_events(opt.script_events);
        if (opt.log_orders) {
            sim_view.log_orders();
        }
        if (auto started = sim_view.start(loader, gpu, path, scene, opt.sim_traffic, stream, opt.lan,
                                          std::move(sequence.server));
            !started) {
            if (sim_view.load_cancelled())
                return 0;
            session.error = started.error().message;
            std::fprintf(stderr, "simulation: %s\n", started.error().message.c_str());
            return 1;
        }
        if (opt.lan.host || joining)
            gpu.set_debug_ui_visible(opt.debug_hud); // the loading screen showed it
        if (session.campaign && !sim_view.lan()) {
            // Use the ordinary server dispatch queue, once even if the script changes maps.
            for (const auto& order : session.deployment)
                sim_view.call_unit(order.unit, order.service, order.cost);
            session.deployment.clear();
        }
        sim_view.show_roads(scene, opt.roads);
        sim_view.hoses().set_style(opt.hose_style);
        sim_view.hoses().stress(opt.hose_stress);
        sim_view.force_lights(opt.lights);
        sim_view.enhance_lights(opt.lights_enhanced);
        sim_view.view_lights().forced_names = opt.light_groups;
        if (opt.squad) {
            if (opt.hose_demo) {
                sim_view.demo_hose();
            }
            if (opt.fight_demo) {
                sim_view.demo_fight(opt.fight_cop);
            }
            sim_view.spawn_squad();
        }
        if (opt.sim_speed != 1.0f && sim_view.game()) {
            sim_view.game()->set_time_scale(opt.sim_speed);
        }
        if (opt.fire_demo > 0) { // the simulation's own fire: the houses nearest to the camera
            sim_view.ignite_near(scene.camera.pivot, opt.fire_demo);
        }
        if (opt.combat_demo) {
            sim_view.combat().start_demo(scene.camera.pivot);
        }
        if (!opt.select.empty() && !opt.select.starts_with("group:") && !sim_view.select_by_name(opt.select) &&
            !opt.squad) {
            std::fprintf(stderr, "--select: no vehicle or person named %s\n", opt.select.c_str());
        }
        for (const auto& part : opt.hud_open) {
            if (!hud.open(part)) {
                std::fprintf(stderr, "--hud-open: unknown part %s\n", part.c_str());
            }
        }
    }
    if (loading) {
        loading->draw({"Ready", {}, 1.0f});
        loading->close();
        if (loading->quit()) {
            return 0;
        }
    }
    oe::viewer::LightStress stress;
    if (opt.light_stress > 0) {
        if (!is_map || opt.sim || opt.lineup) {
            std::fprintf(stderr, "--light-stress needs a map, without --sim\n");
            return 2;
        }
        auto added = oe::viewer::add_light_stress(loader, assets, opt.light_stress, opt.light_worst, scene);
        if (!added) {
            std::fprintf(stderr, "%s\n", added.error().message.c_str());
            return 1;
        }
        stress = std::move(*added);
        lineup = stress.items; // their lights, as for --lineup
        if (opt.lights == 0) {
            oe::viewer::ViewLights::parse("blue,head,special,hazard", opt.lights, opt.lights_enhanced,
                                          opt.light_groups);
        }
        if (!opt.view.camera) {
            stress_camera(scene, scene.camera, stress, 0);
        }
    }
    // Lights: from the simulation with --sim; a model or prototype view shows its own.
    oe::viewer::ViewLights model_lights;
    model_lights.forced_groups = opt.lights;
    model_lights.parts = opt.light_parts;
    model_lights.enhanced = opt.lights_enhanced;
    model_lights.forced_names = opt.light_groups;
    const std::shared_ptr<const oe::viewer::Prototype> viewed =
        is_map || opt.lineup ? nullptr : loader.prototype(path);
    auto view_lights = [&](float aspect, std::uint32_t height, double seconds,
                           double frame_seconds) -> const oe::render::LightFrame* {
        if (opt.lights_off || model_lights.parts == 0) {
            return nullptr;
        }
        if (opt.sim && is_map) {
            return sim_view.lights();
        }
        model_lights.begin(loader, scene.camera, aspect, height, seconds, frame_seconds, scene.night());
        if (viewed) {
            model_lights.add(*viewed, oe::Mat4{});
        }
        // Without simulation IDs, give each placement a stable key for its flash phase and
        // emergency shadow cache. The map can still be streaming while the lineup is visible.
        oe::render::LightSwitches switches{};
        for (const auto& item : lineup) {
            ++switches.object;
            model_lights.add(*item.prototype, item.world, switches);
        }
        const auto map_base = switches.object + 1;
        switches.object = map_base + static_cast<std::uint32_t>(stream.objects());
        for (const auto& object : stream.lit_objects()) {
            model_lights.add(*object.prototype, object.world, switches, !object.mover);
            ++switches.object;
        }
        for (const auto& object : stream.placed_objects()) {
            if (object.prototype) {
                switches.object = map_base + object.index;
                model_lights.add(*object.prototype, object.world, switches, !object.mover);
            }
        }
        model_lights.end();
        return model_lights.frame();
    };
    // The better look's fixed lamps, baked into the lamp map once the map is loaded. Every frame
    // it returns must be drawn (its chunks count as done).
    auto lamp_frame = [&](double frame_seconds, bool all) -> const oe::render::LampFrame* {
        if (!is_map || opt.lights_off || model_lights.parts == 0) {
            return nullptr;
        }
        if (opt.sim) {
            return sim_view.lamps(loader, stream, scene.instances, scene.night(), frame_seconds, all);
        }
        return model_lights.lamps(loader, stream, scene.instances, scene.night(), frame_seconds, all);
    };
    // The better look's lights with real shadows. Call after lamp_frame().
    bool bloom_variant = true, wet_variant = true, fog_variant = true; // --light-compare: without
    std::shared_ptr<const oe::sim::WeatherGrids> ground_grids; // the frame's weather grids, kept alive
    oe::viewer::RayView ray_view;
    ray_view.debug = opt.ray_debug;
    // The better look's extras of one frame.
    auto set_extras = [&](oe::render::FrameParams& p) {
        const bool on = !opt.lights_off && model_lights.enhanced && model_lights.parts != 0;
        const oe::render::LightSettings& l = graphics.lights;
        p.bloom = on && bloom_variant ? l.bloom : 0.0f;
        // The weather of the simulation (stage 0b): the wetness of the ground under the camera, which
        // builds up in the rain and dries after it. --wet sets it by hand instead.
        float wet = opt.extras.wet;
        if (opt.sim && !opt.wet_given) {
            wet = 0.0f;
            if (const oe::viewer::GameLink* game = sim_view.game()) {
                const auto latest = game->view().latest;
                if (latest && latest->weather_grids) {
                    wet = latest->weather_grids->wetness_at(scene.camera.pivot.x, scene.camera.pivot.y);
                }
            }
        }
        p.wetness = on && wet_variant ? std::min(wet, 1.0f) : 0.0f;
        // What weather does to surfaces (docs/presentation.md "Weather"): the simulation's grids on a
        // small texture (the pointers stay valid: `ground_grids` holds them), or --wet and
        // --snow-cover everywhere.
        {
            const oe::render::GroundWeatherSettings& gw = graphics.ground_weather;
            oe::render::GroundWeatherFrame& g = p.ground;
            g = {};
            g.wet_quality = on && wet_variant ? (l.wet_roads ? gw.wet_quality : std::min<std::uint8_t>(gw.wet_quality, 1)) : 0;
            g.puddles = gw.puddles;
            g.detailed_rain = graphics.precipitation.detailed_rain;
            g.snow_cover = gw.snow_cover;
            g.slush_on = gw.slush;
            g.rain = std::max(opt.rain, 0.0f); // --rain; the simulation's below unless it is given
            ground_grids.reset();
            if (opt.sim) {
                if (const oe::viewer::GameLink* game = sim_view.game()) {
                    const auto latest = game->view().latest;
                    if (latest) {
                        g.rain = opt.rain < 0 ? latest->weather_now.rain : g.rain;
                        const auto& grids = latest->weather_grids;
                        const std::size_t cells = grids ? std::size_t{grids->width} * grids->height : 0;
                        if (cells > 0 && grids->wet.size() == cells) {
                            ground_grids = grids;
                            g.width = grids->width;
                            g.height = grids->height;
                            g.cell = grids->cell;
                            g.origin_x = grids->origin_x;
                            g.origin_y = grids->origin_y;
                            g.wet = grids->wet.data();
                            g.snow = grids->snow.size() == cells ? grids->snow.data() : nullptr;
                            const oe::render::SlushMap& slush = sim_view.slush();
                            if (gw.slush && gw.snow_cover && slush.any() &&
                                slush.matches(g.origin_x, g.origin_y, g.cell * static_cast<float>(g.width),
                                              g.cell * static_cast<float>(g.height))) {
                                g.slush = &slush;
                            }
                        }
                    }
                }
            }
            if (scene.water_mask) { // the river stays water: no snow or wet ground on it
                const oe::render::WaterMask& w = *scene.water_mask;
                g.water_width = w.width;
                g.water_height = w.height;
                g.water_origin_x = w.origin_x;
                g.water_origin_y = w.origin_y;
                g.water_size_x = w.size_x;
                g.water_size_y = w.size_y;
                g.water = w.bytes.data();
            }
            if (opt.wet_given) {
                g.wet_all = std::min(opt.extras.wet, 1.0f);
            }
            if (opt.snow_cover >= 0) {
                g.snow_all = opt.snow_cover;
            }
        }
        // Rain alone brings a little mist.
        p.fog = on && fog_variant && l.fog_light ? std::max(opt.extras.fog, 0.35f * std::min(wet, 1.0f))
                                                 : 0.0f;
        p.bloom_levels = l.bloom_levels;
        p.fog_divide = l.fog_divide;
        p.smaa = oe::render::smaa_params(graphics.anti_aliasing.smaa);
        p.ssr = oe::render::ssr_params(graphics.reflections);
        p.ssr.depth_only = opt.ssr_depth_only;
        p.photographic = graphics.style == oe::render::SceneStyle::Photographic;
        p.ray_ao = graphics.rays.mode != oe::render::RayMode::Off && graphics.rays.sky_occlusion;
    };
    unsigned peak_links = 0, peak_blockers = 0, peak_returns = 0;
    // The look files' light and colour (docs/modding/look.md), after everything else has set the frame
    // and before rays see its light.
    auto apply_look = [&](oe::render::FrameParams& p) {
        oe::render::LookMoment moment;
        moment.seconds = scene.day_seconds;
        std::shared_ptr<const oe::sim::Snapshot> latest; // keeps the overrides alive for the call
        if (opt.sim) {
            if (const oe::viewer::GameLink* game = sim_view.game()) {
                latest = game->view().latest;
                if (latest) {
                    moment.overrides = latest->look_overrides;
                    moment.sim_time = latest->time;
                    moment.rain = latest->weather_now.rain;
                    moment.storm = latest->weather_now.storm;
                    moment.snow = latest->weather_now.snow;
                }
            }
        }
        if (opt.rain >= 0) moment.rain = opt.rain;
        if (opt.snow >= 0) moment.snow = opt.snow;
        if (opt.storm) moment.storm = *opt.storm;
        scene.look.apply(p, moment, graphics.style == oe::render::SceneStyle::Photographic, graphics.looks,
                         oe::render::kLookPresetNames[static_cast<std::size_t>(graphics.look_preset)],
                         graphics.sky.quality, scene.sun_cycle);
    };
    auto trace_scene = [&](oe::render::FrameParams& p, bool wait) {
        if (stream.done() || scene.preview_floor) ray_view.update(scene, gpu, graphics.rays, p, wait);
        if (auto notice = ray_view.take_notice()) hud.notice(std::move(*notice));
    };
    // Falling rain and snow (docs/presentation.md "Weather"): how much falls and the wind come from the
    // simulation's weather, or from --rain, --snow and --wind. Empty (no draw) when nothing falls.
    oe::render::PrecipFrame precip_frame;
    oe::render::PrecipState precip_state; // how far the wind has moved the particles: follows the clock only
    auto set_precipitation = [&](oe::render::FrameParams& p, double clock, std::uint32_t screen_height) {
        oe::render::PrecipitationInput in;
        in.rain = std::max(opt.rain, 0.0f);
        in.snow = std::max(opt.snow, 0.0f);
        if (opt.wind_given) {
            in.wind_x = opt.wind_x;
            in.wind_y = opt.wind_y;
        }
        if (opt.sim && (opt.rain < 0 || opt.snow < 0 || !opt.wind_given)) {
            if (const oe::viewer::GameLink* game = sim_view.game()) {
                if (const auto latest = game->view().latest) {
                    const auto& w = latest->weather_now;
                    in.rain = opt.rain < 0 ? w.rain : in.rain;
                    in.snow = opt.snow < 0 ? (latest->weather.hail ? 1.0f : w.snow) : in.snow;
                    if (!opt.wind_given) {
                        in.wind_x = w.wind_x;
                        in.wind_y = w.wind_y;
                    }
                }
            }
        }
        precip_frame = {};
        if (in.rain <= 0 && in.snow <= 0) {
            p.precipitation = nullptr;
            return;
        }
        in.time = clock;
        in.focus = scene.camera.pivot;
        in.screen_height = screen_height;
        const oe::viewer::ViewLights& shown = opt.sim ? sim_view.view_lights() : model_lights;
        if (is_map && !opt.lights_off && model_lights.parts != 0) {
            in.lamps = shown.lamp_map().lamps();
            in.lamp_strength = p.lamps ? p.lamps->strength : (scene.night() ? 1.0f : 0.0f);
        }
        precip_frame = oe::render::build_precip_frame(graphics.precipitation, in, p, precip_state);
        p.precipitation = precip_frame.active() ? &precip_frame : nullptr;
    };
    auto hero_frame = [&](double frame_seconds, bool all) -> const oe::render::HeroFrame* {
        if (!is_map || opt.lights_off || model_lights.parts == 0) {
            return nullptr;
        }
        if (opt.sim) {
            return sim_view.heroes(scene.instances, scene.camera.pivot, frame_seconds, all);
        }
        return model_lights.heroes(scene.instances, {}, scene.camera.pivot, frame_seconds, all);
    };
    // The better look's lit house windows: found once the map is placed, scheduled by the time of day.
    // Call before the frame is culled and the lamp map prepared. `budget_ms` 0: all at once.
    oe::viewer::NightWindows night_windows;
    auto update_night_windows = [&](bool at_once) {
        if (!is_map || opt.lights_off || model_lights.parts == 0) {
            return;
        }
        oe::viewer::ViewLights& lit = opt.sim ? sim_view.view_lights() : model_lights;
        night_windows.update(loader, gpu, scene, stream, path, graphics.night_windows,
                             opt.sim ? &sim_view.burnt_objects() : nullptr, lit.enhanced ? &lit : nullptr,
                             at_once);
    };
    oe::viewer::FireDemo fire;
    // With --sim the effects show the simulation's fire (sim_view.fire_frame()), not the stand-in logic.
    const bool sim_fire = opt.sim && is_map;
    if (sim_fire || (is_map && opt.lan.original_fire && (opt.fire_demo || opt.fire_test.enabled))) {
        fire.load_effects(loader, gpu, sim_fire && !sim_view.original_fire());
    }
    fire.configure(graphics.fire.quality, is_map && !sim_fire ? opt.fire_demo : 0,
                   is_map && !sim_fire ? opt.fire_test : oe::viewer::FireTestConfig{});
    // The thunderstorm (graphics plan stage 3): the sim's storm intensity or --storm, lightning, the
    // storm sky; thunder goes to the audio. Client-only, never read by the simulation (D-093).
    oe::viewer::StormView storm_view;
    storm_view.configure(path, opt.storm, opt.storm_flash);
    auto apply_fog = [&](oe::render::FrameParams& frame) {
        if (!opt.distance_fog) {
            frame.fog_start = 1e30f;
            frame.fog_end = 1e31f;
        }
        std::shared_ptr<const oe::sim::Snapshot> latest;
        if (opt.sim && sim_view.game()) latest = sim_view.game()->view().latest;
        // Headlights follow what is seen: --fog, --snow and --rain over the simulation's weather.
        float fog = opt.extras.fog, snow = opt.snow, rain = opt.rain;
        if (latest) {
            fog = std::max(fog, latest->weather.fog);
            if (snow < 0) snow = latest->weather.hail ? 1.0f : latest->weather_now.snow;
            if (rain < 0) rain = latest->weather_now.rain;
        }
        frame.headlight_fog = oe::render::headlight_fog(fog, snow, rain);
        if (!latest || !(latest->weather.fog > 0)) return;
        const auto& a = latest->weather;
        frame.background = {a.fog_red, a.fog_green, a.fog_blue};
        frame.fog_start = 0;
        frame.fog_end = 12000.0f / std::clamp(a.fog, 0.01f, 1.0f);
    };
    auto storm_update = [&](double fallback_clock, oe::viewer::ViewerAudio* sound) {
        if (!is_map) {
            return;
        }
        std::shared_ptr<const oe::sim::Snapshot> latest; // keeps the state alive for the call
        if (opt.sim) {
            if (const oe::viewer::GameLink* game = sim_view.game()) {
                latest = game->view().latest;
            }
        }
        if (opt.sim) {
            const auto& screens = sim_view.navigator().screens;
            for (std::size_t i = 0; i < screens.size(); ++i) {
                auto& video = screen_videos[i];
                if (!screens[i]) {
                    video.reset();
                    continue;
                }
                if (!video) video = std::make_unique<oe::viewer::ScreenVideo>(loader, assets, gpu);
                sim_view.finish_screen(video->update(*screens[i], fallback_clock));
            }
        }
        // --rain and --storm without --sim (or over it) darken the sky as the sim's weather would.
        oe::sim::WeatherValues forced_weather{};
        const oe::sim::WeatherValues* weather = latest ? &latest->weather_now : nullptr;
        if (opt.rain >= 0) {
            forced_weather = weather ? *weather : oe::sim::WeatherValues{};
            forced_weather.rain = opt.rain;
            weather = &forced_weather;
        }
        storm_view.update(latest ? latest->time : fallback_clock, weather, scene.camera.pivot, sound,
                          latest && latest->time < latest->weather.flash_until);
    };
    // Pushes the graphics settings into what draws: the scene, the lights and the fire effects. It
    // runs before the first frame and at the start of every one (a few compares), so a flag, the
    // debug HUD's panel and the saved file all take this one path.
    std::optional<oe::render::GraphicsTier> applied_tier;
    std::optional<oe::render::MeshLodThresholds> applied_detail;
    std::optional<std::uint32_t> failed_msaa;
    auto apply_graphics = [&] {
        // Preserve manual LOD inspection until a different preset is selected.
        if (applied_tier != graphics.tier || applied_detail != graphics.mesh_detail) {
            gpu.detail_debug.mesh = 0;
            gpu.detail_debug.lod = graphics.mesh_detail;
            applied_detail = graphics.mesh_detail;
            applied_tier = graphics.tier;
        }
        gpu.set_render_scale(graphics.resolution.scale);
        const auto requested = graphics.anti_aliasing.msaa_samples;
        if (failed_msaa != requested) failed_msaa.reset();
        if (config.msaa_samples != requested && !failed_msaa) {
            if (auto changed = gpu.set_msaa_samples(requested); changed) {
                config.msaa_samples = requested;
            } else {
                std::fprintf(stderr, "MSAA: %s\n", changed.error().message.c_str());
                failed_msaa = requested;
                std::fprintf(stderr, "Keeping %u samples. Will retry %u on restart.\n", gpu.msaa_samples(),
                             requested);
            }
        }
        if (scene.shadows.quality() != graphics.shadows.sun) {
            scene.shadows.configure(graphics.shadows.sun);
        }
        scene.water = graphics.water.quality;
        fire.apply_settings(graphics.fire);
        sim_view.combat().set_settings(graphics.combat);
        const auto& gw = graphics.ground_weather;
        sim_view.set_ground_weather(gw.vehicle_snow, gw.slush && gw.snow_cover, opt.snow_cover);
        sim_view.set_vehicle_mesh_picking(graphics.vehicle_mesh_picking);
        using Casters = oe::render::LightFrameBuilder::ShadowCasters;
        using Emergency = oe::render::ShadowSettings::Emergency;
        const Casters casters = graphics.shadows.emergency == Emergency::Off   ? Casters::None
                                : graphics.shadows.emergency == Emergency::All ? Casters::All
                                                                               : Casters::Sidecar;
        for (oe::viewer::ViewLights* lights : {&model_lights, &sim_view.view_lights()}) {
            lights->beacons = graphics.lights.beacons;
            lights->original_headlights = graphics.lights.headlights == oe::render::Headlights::Original;
            lights->original_vehicle_lights =
                graphics.lights.vehicle_lights == oe::render::VehicleLights::Original;
            lights->emergency_shadows = casters;
            using oe::render::RayMode;
            const auto mode = graphics.rays.mode;
            const bool trace = mode != RayMode::Off && graphics.rays.emergency;
            const unsigned budget = mode == RayMode::Cpu ? oe::render::kSoftwareRayVehicles
                                                        : oe::render::kRayVehicles;
            lights->ray_lights = trace ? budget : 0u;
            lights->shadows = graphics.shadows.light_shadows;
        }
    };
    apply_graphics();
    bool load_reported = false;
    auto report_load = [&] {
        if (is_map) {
            stream.finish(scene);
        }
        print_load_summary(path, gpu.backend(), ms_since(load_start) / 1000, loader, assets, scene);
        load_reported = true;
        static_cast<void>(stream.stream_stats()); // the longest pump counts from here
        fire.start_demo(scene);
    };
    // What reflective clothing and signs reflect (AlphaReflection).
    if (const auto t = loader.texture("mod:Textures/alpha_spec.dds"); t && t->ok()) {
        const auto image = t->picture();
        if (auto handle = gpu.create_texture(image, false)) {
            scene.lighting.reflection_texture = *handle;
        }
    }
    if (opt.sim) {
        if (const auto t = loader.texture("mod:Textures/fullburned01.dds"); t && t->ok()) {
            const auto image = t->picture();
            if (auto handle = gpu.create_texture(image, false)) {
                scene.lighting.burn_texture = *handle;
            }
        }
    }
    // Everything at once (screenshots, benchmarks): place prototypes as they come.
    auto load_all = [&] {
        while (is_map && !stream.pump(scene, 0)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        report_load();
    };

    if (opt.list_clips) {
        load_all();
        for (const auto& name : scene.clip_names()) {
            std::printf("%s\n", name.c_str());
        }
        return 0;
    }

    if (!opt.screenshot.empty()) {
        load_all();
        if (is_map && opt.detour > 0) {
            const auto settle = [&] {
                // The first pump sees that the camera moved.
                for (stream.pump(scene, 0); !stream.settled(); stream.pump(scene, 0)) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                }
            };
            const auto home = scene.camera;
            const auto& b = scene.world_bounds;
            for (int i = 0; i < opt.detour; ++i) {
                const float t = (static_cast<float>(i) + 0.5f) / static_cast<float>(opt.detour);
                scene.camera.pivot = {b.min.x + (b.max.x - b.min.x) * t,
                                      b.min.y + (b.max.y - b.min.y) * (i % 2 ? 0.8f : 0.2f), home.pivot.z};
                settle();
            }
            scene.camera = home;
            settle();
            const auto s = stream.stream_stats();
            std::fprintf(stderr, "detour: %llu prototypes loaded and %llu dropped, %.0f of %.0f MB\n",
                         static_cast<unsigned long long>(s.loads), static_cast<unsigned long long>(s.drops),
                         static_cast<double>(s.bytes) / (1 << 20), static_cast<double>(s.budget) / (1 << 20));
        }
        double shot_clock = 20; // the fire effects' clock while the screenshot is prepared
        oe::drivers::InputFrame no_input;
        no_input.mouse_x = opt.pointer_x;
        no_input.mouse_y = opt.pointer_y;
        sim_view.frame(no_input, stream, scene, gpu, opt.width, opt.height);
        // After the first frame, which places the --squad: they act during this time too.
        if (sim_view.running() && opt.sim_seconds > 0) {
            std::this_thread::sleep_for(std::chrono::duration<double>(opt.sim_seconds));
            sim_view.frame(no_input, stream, scene, gpu, opt.width, opt.height);
        }
        if (sim_view.running()) { // units the simulation spawned (--squad): let their prototypes load
            bool pressed = opt.command.empty();
            for (int i = 0; i < 100; ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                stream.pump(scene, 0);
                std::erase_if(opt.board,
                              [&](const auto& b) { return sim_view.board_by_name(b.first, b.second); });
                // "group:N" presses the unit group's key instead (a mod's dispatch desks).
                oe::drivers::InputFrame keys = no_input;
                const bool by_group = opt.select.starts_with("group:") && sim_view.selection().empty();
                if (by_group) {
                    const int g = std::clamp(std::atoi(opt.select.c_str() + 6), 1, 6);
                    keys.controls.add(static_cast<oe::model::Control>(
                        static_cast<int>(oe::model::Control::GroupOne) + g - 1), false, true);
                } else if (!opt.select.empty() && sim_view.selection().empty()) {
                    sim_view.select_by_name(opt.select); // a squad unit, spawned meanwhile
                }
                if (!pressed) { // the command bar arrives from the simulation thread
                    for (const auto& b : sim_view.command_bar().buttons) {
                        if (oe::sim::same_command_name(b.name, opt.command) &&
                            sim_view.command_bar().units == sim_view.selection()) {
                            sim_view.press_command(b);
                            pressed = true;
                        }
                    }
                }
                const auto world = hud.frame(keys, sim_view, scene, opt.width, opt.height, 0);
                sim_view.frame(world, stream, scene, gpu, opt.width, opt.height);
                if (sim_fire) { // each frame's events of the fire reach the effects once
                    fire.update_from_frame(scene, sim_view.fire_frame(),
                                           static_cast<float>(opt.width) / static_cast<float>(opt.height),
                                           opt.height, shot_clock, 0.01f);
                    shot_clock += 0.01;
                }
            }
            if (!pressed) {
                std::fprintf(stderr, "--command: %s is not on the selection's command bar\n",
                             opt.command.c_str());
            }
            if (std::getenv("OE_PRINT_BAR")) {
                for (const auto& b : sim_view.command_bar().buttons) {
                    std::fprintf(stderr, "bar: %s icon=%s label=%s%s%s%s%s\n", b.name.c_str(), b.icon.c_str(),
                                 b.label.c_str(), b.equipment ? " equipment" : "",
                                 b.self_execute ? " self" : "", b.enabled ? "" : " disabled",
                                 b.possible ? "" : " greyed");
                }
            }
        }
        hud.frame(no_input, sim_view, scene, opt.width, opt.height, 0);
        update_night_windows(true);
        scene.update(gpu, opt.view.time_ms);
        const float aspect = static_cast<float>(opt.width) / static_cast<float>(opt.height);
        // Fire: let the stand-in logic run a while (fires develop, char), then draw at
        // an arbitrary moment (particles are a function of time, nothing to warm up).
        double fire_time = 20;
        for (int i = 0; fire.enabled() && !sim_fire && i < 120; ++i) {
            fire.update(scene, aspect, opt.height, fire_time, 0.25f);
            fire_time += 0.25;
        }
        auto frame_params = [&](bool capture = false) {
            auto p = scene.frame(aspect);
            fire.apply(p);
            sim_view.combat().apply(p);
            p.ui = hud.loaded() ? &hud.draw_list() : nullptr;
            p.lamps = lamp_frame(0, true);
            p.hero = hero_frame(0, true);
            set_extras(p);
            set_precipitation(p, opt.view.time_ms / 1000.0 + 5.0, opt.height);
            storm_update(0, nullptr);
            storm_view.apply(p, graphics.storm);
            apply_fog(p);
            p.object_lights = view_lights(aspect, opt.height, opt.view.time_ms / 1000.0, 0);
            if (p.object_lights) {
                oe::viewer::ViewLights& shown = opt.sim ? sim_view.view_lights() : model_lights;
                p.vehicle_shadows = shown.vehicle_shadows(scene.instances, scene.camera.pivot, true);
            }
            apply_look(p);
            if (capture) trace_scene(p, true);
            return p;
        };
        // Draws a frame that prepares the screenshot: offscreen, or in the window
        // with --show.
        auto draw_frame = [&](const oe::render::ShadowFrame* sf) {
            if (opt.show) {
                oe::drivers::InputFrame in;
                gpu.poll_input(in);
                in = hud.frame(in, sim_view, scene, opt.width, opt.height, 0);
                sim_view.frame(in, stream, scene, gpu, opt.width, opt.height);
                return gpu.draw(frame_params(), scene.visible(aspect), sf);
            }
            return gpu.draw_and_wait(frame_params(), scene.visible(aspect), opt.width, opt.height, sf);
        };
        // The shadow cache fills within a budget per frame: bake it completely first
        // (frames drawn and thrown away).
        // Every prepared shadow frame must be drawn: its tiles count as rendered.
        for (int i = 0; i < 400; ++i) {
            const auto* sf = scene.shadow_frame(aspect, opt.height, 1.0 / 60);
            if (!sf) {
                break;
            }
            if (auto r = draw_frame(sf); !r) {
                std::fprintf(stderr, "drawing failed: %s\n", r.error().message.c_str());
                return 1;
            }
            if (sf->stats.missing_tiles == 0 && !sf->stats.rebaking && !sf->stats.fading) {
                break;
            }
        }
        // The debug view marks tiles rendered in the last 30 frames: let them age.
        for (int i = 0; opt.view.shadow_debug && i < 32; ++i) {
            if (auto r = draw_frame(scene.shadow_frame(aspect, opt.height, 1.0 / 60)); !r) {
                return 1;
            }
        }
        // Bake the lamp map, then rebuild the lights knowing it (no flat glow under baked lamps).
        if (auto r = draw_frame(scene.shadow_frame(aspect, opt.height, 1.0 / 60)); !r) {
            std::fprintf(stderr, "drawing failed: %s\n", r.error().message.c_str());
            return 1;
        }
        sim_view.frame(hud.frame(no_input, sim_view, scene, opt.width, opt.height, 0), stream, scene, gpu,
                       opt.width, opt.height);
        const auto* shadows = scene.shadow_frame(aspect, opt.height, 1.0 / 60);
        auto img =
            gpu.draw_to_image(frame_params(true), scene.visible(aspect), opt.width, opt.height, shadows);
        if (!img) {
            std::fprintf(stderr, "drawing failed: %s\n", img.error().message.c_str());
            return 1;
        }
        const auto& s = gpu.stats();
        std::fprintf(stderr,
                     "frame: %u draws (%u depth pre-pass, %u overlays, %u water, %u particles: %u), %u "
                     "instances, %llu "
                     "triangles; shadows: %u draws, %u passes, %llu triangles\n",
                     s.draws, s.prepass_draws, s.overlay_draws, s.water_draws, s.particle_draws, s.particles,
                     s.instances, static_cast<unsigned long long>(s.triangles), s.shadow_draws,
                     s.shadow_passes, static_cast<unsigned long long>(s.shadow_triangles));
        auto png = oe::codec::image::write_png(*img);
        if (!png) {
            std::fprintf(stderr, "%s\n", png.error().message.c_str());
            return 1;
        }
        std::ofstream out(to_path(opt.screenshot), std::ios::binary);
        out.write(reinterpret_cast<const char*>(png->data()), static_cast<std::streamsize>(png->size()));
        if (!out) {
            std::fprintf(stderr, "cannot write %s\n", opt.screenshot.c_str());
            return 1;
        }
        std::fprintf(stderr, "wrote %s\n", opt.screenshot.c_str());
        for (const auto shown = Clock::now(); opt.show && ms_since(shown) < 3000;) {
            oe::drivers::InputFrame in;
            gpu.poll_input(in);
            if (in.quit || !draw_frame(scene.shadow_frame(aspect, opt.height, 1.0 / 60))) {
                break;
            }
        }
        return 0;
    }

    const bool benchmark = opt.benchmark_s > 0;
    if (benchmark) {
        load_all();
    }
    // Declared after the renderer, so it closes first (the renderer's SDL_Quit ends all of SDL).
    const auto audio = opt.audio && is_map ? oe::viewer::ViewerAudio::start(vfs, path, oe::viewer::engine_data_dir())
                                                  : nullptr;
    // The supervisor window's clips speak through the voice bus. The HUD lives longer than the audio: this
    // guard, made after it, lets go of the engine before it closes.
    if (audio) {
        if (session.window) {
            audio->set_master_volume(session.master);
            for (std::size_t i = 0; i < session.volume.size(); ++i) {
                audio->set_bus_volume(static_cast<oe::audio::Bus>(i), session.volume[i]);
            }
            audio->set_doppler_scale(session.doppler);
        }
        hud.set_audio(&audio->engine());
    }
    struct HudAudioGuard {
        oe::viewer::HudView& hud;
        ~HudAudioGuard() { hud.set_audio(nullptr); }
    } const hud_audio_guard{hud};

    // Frame loop. With --benchmark: warm-up frames, then the camera path flown
    // twice: the first pass meets every view for the first time (textures and
    // buffers the GPU has not used yet), the second shows the steady state. With
    // shadows, a third pass flies it again while the sun turns, so that the
    // shadow cache is re-baked again and again. All per-frame storage is
    // allocated before the loop.
    std::vector<FrameRecord> records;
    records.reserve(1 << 20);
    FrameRecord current;
    const oe::render::Camera start_camera = scene.camera;
    constexpr int kWarmupFrames = 60;
    const int passes = graphics.shadows.sun != oe::render::ShadowQuality::Off ? 3 : 2;
    const float start_azimuth = scene.sun_azimuth;
    int warmup = benchmark ? kWarmupFrames : 0;
    Clock::time_point measure_start{};
    bool measuring = false;

    const char* frames_env = std::getenv("OE_VIEWER_FRAMES");
    const long max_frames = frames_env ? std::atol(frames_env) : 0;
    long frames = 0;
    double time_ms = opt.view.time_ms;
    bool paused = false;
    bool game_hud = true; // the debug HUD can hide the game's interface
    auto last = Clock::now();
    const auto start_time = last;
    auto title_time = last;
    long title_frames = 0;
    double title_ms = 0, title_cpu = 0;
    char title[512];
    auto& script = sequence.script;
    if (!continuing && !opt.input.empty()) {
        std::string error;
        if (!script.load(opt.input, error)) {
            std::fprintf(stderr, "--input: %s\n", error.c_str());
            return 2;
        }
    }
    std::optional<Clock::time_point> script_start;
    std::string pending_shot;
    std::string pending_command;
    // --select of a --squad unit: it exists only once the simulation has spawned it.
    bool select_pending = !opt.select.empty() && opt.squad && sim_view.selection().empty();
    oe::viewer::DebugHud debug_hud;
    oe::viewer::LightProbe probe;                     // the debug HUD's "measure"
    int measure_wait = opt.measure_lights ? 240 : -1; // frames after loading, then start
    oe::viewer::GraphicsProbe graphics_probe;          // --measure-graphics
    int graphics_probe_wait = opt.measure_graphics > 0 ? 120 : -1;
    oe::render::GraphicsSettings graphics_saved;
    if (config.debug_ui) {
        oe::viewer::add_frame_panels(debug_hud);
        oe::viewer::add_lights_panels(debug_hud);
        oe::viewer::add_render_panels(debug_hud);
        oe::viewer::add_selection_panels(debug_hud);
        oe::viewer::add_audio_panels(debug_hud);
        oe::viewer::add_fire_panels(debug_hud);
        oe::viewer::add_sim_panels(debug_hud);
        oe::viewer::add_weather_panels(debug_hud);
        oe::viewer::add_callout_panels(debug_hud);
        oe::viewer::add_graphics_panels(debug_hud);
        oe::viewer::add_look_panels(debug_hud);
        oe::viewer::add_net_panels(debug_hud);
        oe::viewer::add_path_panels(debug_hud);
        oe::viewer::add_picking_panels(debug_hud);
        debug_hud.set_visible(opt.debug_hud);
        if (!opt.debug_panel.empty() && !debug_hud.open(opt.debug_panel)) {
            std::fprintf(stderr, "--debug-panel: no panel %s\n", opt.debug_panel.c_str());
        }
    }
    // The Esc menu: the front end's own, or the original's.
    oe::viewer::GameMenu* const own_menu = session.menu && hud.loaded() ? session.menu : nullptr;
    const bool has_exit_panel =
        session.window && config.debug_ui && (own_menu || hud.load_exit_panel(loader));
    // However this ends, the menu gives its textures back before the renderer goes.
    struct CloseMenu {
        oe::viewer::GameMenu* menu;
        ~CloseMenu() {
            if (menu) menu->close();
        }
    } const close_menu{own_menu};
    std::uint32_t menu_requests = 0;
    bool exit_open = false, resume_on_continue = false;
    auto toggle_exit = [&] {
        exit_open = !exit_open;
        if (own_menu) {
            if (exit_open) {
                own_menu->open(gpu, sim_view.lan() != nullptr);
            } else {
                own_menu->close();
            }
        }
        if (auto* game = sim_view.game(); game && !sim_view.lan()) {
            if (exit_open) {
                resume_on_continue = !game->paused();
            }
            if (resume_on_continue) {
                game->set_paused(exit_open);
            }
        }
    };
    for (;;) {
        if (auto changing = sim_view.take_map_change()) {
            sequence.server = std::move(changing);
            if (script_start)
                sequence.input_elapsed += std::chrono::duration<double>(Clock::now() - *script_start).count();
            return 0;
        }
        if (session.campaign && sim_view.game() && !sim_view.lan()) {
            const auto snapshot = sim_view.game()->view().latest;
            if (snapshot && snapshot->mission.active &&
                snapshot->mission.result != sim::MissionResult::Running) {
                *session.campaign = {snapshot->mission, snapshot->mission_objectives, snapshot->money};
                return 0;
            }
        }
        if (load_reported && graphics_probe_wait >= 0 && graphics_probe_wait-- == 0) {
            graphics_probe.start(opt.measure_graphics);
        }
        if (graphics_probe.running()) { // this frame with one effect off; put back after drawing
            graphics_saved = graphics;
            graphics_probe.apply(graphics);
        }
        apply_graphics();
        // Ticking the box, trusting a mod and "Reload" take effect at once.
        if (reload_mod_shaders || graphics.mod_shaders != mod_shaders_loaded) {
            reload_mod_shaders = false;
            mod_shaders_loaded = graphics.mod_shaders;
            gpu.reload_mod_shaders(mod_shaders.load(vfs, graphics.mod_shaders));
            mod_messages_shown = 0;
        }
        report_mod_shaders();
        oe::drivers::InputFrame in;
        gpu.poll_input(in);
        std::erase_if(opt.board, [&](const auto& b) { return sim_view.board_by_name(b.first, b.second); });
        if (select_pending && sim_view.select_by_name(opt.select)) {
            select_pending = false;
        }
        if (!script.empty() && load_reported) {
            if (!script_start) {
                script_start = Clock::now();
            }
            std::uint32_t sw = opt.width, sh = opt.height;
            if (!opt.offscreen) {
                gpu.drawable_size(sw, sh);
            }
            const double t = sequence.input_elapsed +
                             std::chrono::duration<double>(Clock::now() - *script_start).count();
            bool quit = false;
            for (const auto& a : script.apply(in, t, static_cast<float>(sw), static_cast<float>(sh))) {
                using Kind = oe::viewer::InputScript::Action::Kind;
                if (a.kind == Kind::Quit) {
                    quit = true;
                } else if (a.kind == Kind::Select && !sim_view.select_by_name(a.arg)) {
                    std::fprintf(stderr, "--input: no unit named %s\n", a.arg.c_str());
                } else if (a.kind == Kind::Look) {
                    const auto* game = sim_view.game();
                    const auto view = game ? game->view() : oe::viewer::GameLink::View{};
                    std::string name = a.arg;
                    float distance = 0;
                    if (const auto space = name.rfind(' '); space != std::string::npos) {
                        if (std::sscanf(name.c_str() + space + 1, "%f", &distance) == 1) {
                            name.resize(space);
                        }
                    }
                    if (name == "last") {
                        name = sim_view.last_called();
                    }
                    const auto* o = view.latest ? view.latest->find(sim_view.find_by_name(name)) : nullptr;
                    if (o && distance > 0) {
                        scene.camera.distance = distance;
                    }
                    if (o) {
                        scene.camera.pivot.x = o->position.x;
                        scene.camera.pivot.y = o->position.y;
                        scene.camera.pivot.z = o->position.z;
                    } else {
                        std::fprintf(stderr, "--input: no unit named %s\n", a.arg.c_str());
                    }
                } else if (a.kind == Kind::Command) {
                    pending_command = a.arg; // pressed when the command bar of the selection has arrived
                } else if (a.kind == Kind::Callout) {
                    sim_view.start_callout(std::atoi(a.arg.c_str()));
                } else if (a.kind == Kind::Shot) {
                    pending_shot = a.arg;
                }
            }
            if (quit) {
                break;
            }
        }
        if (!pending_command.empty()) { // --input "command": the bar is made on the simulation thread
            const auto bar = sim_view.command_bar();
            if (!sim_view.selection().empty() && bar.units == sim_view.selection()) {
                for (const auto& b : bar.buttons) {
                    if (oe::sim::same_command_name(b.name, pending_command)) {
                        sim_view.press_command(b);
                        break;
                    }
                }
                pending_command.clear();
            }
        }
        if (in.quit) {
            session.quit = true;
            break;
        }
        if (sim_view.running()) {
            // A text field a script made takes the whole keyboard; else the keys scripts bound.
            const bool typing = hud.loaded() && game_hud && !exit_open && hud.text_focused();
            gpu.set_text_input(typing);
            if (typing) {
                in.claim_keyboard();
            } else if (!exit_open && !hud.options_open()) {
                sim_view.script_keys(in);
            }
            in.bind_keys(sim_view.bindings());
        }
        if (config.debug_ui &&
            (in.was_pressed(oe::drivers::Key::F12) || in.was_pressed(oe::drivers::Key::Grave))) {
            debug_hud.set_visible(!debug_hud.visible());
            gpu.set_debug_ui_visible(debug_hud.visible());
        }
        const auto& interface_state = sim_view.navigator();
        if (menu_requests != interface_state.menu_requests) {
            menu_requests = interface_state.menu_requests;
            if (has_exit_panel && game_hud && !exit_open) toggle_exit();
        }
        // Escape first cancels a picked command or a full-screen script menu.
        if (in.was_pressed(oe::drivers::Key::Escape) &&
            (!interface_state.overlay || interface_state.exit_unlocked || exit_open) &&
            (exit_open || (sim_view.current_command().empty() && !sim_view.picking_call_target() &&
                           !hud.fullscreen_open()))) {
            if (!has_exit_panel || !game_hud) {
                break;
            }
            toggle_exit();
            in = {};
        }
        const auto menu_input = in;
        if (exit_open) {
            in = {};
            in.mouse_x = in.mouse_y = -1;
        }
        const auto lighting_key = sim_view.running() ? oe::drivers::Key::F11 : oe::drivers::Key::F4;
        if (in.was_pressed(lighting_key)) {
            model_lights.enhanced = !model_lights.enhanced;
            sim_view.enhance_lights(model_lights.enhanced);
        }
        loader.tidy();
        const auto now = Clock::now();
        const double frame_time = std::chrono::duration<double, std::milli>(now - last).count();
        const float dt = std::min(0.1f, static_cast<float>(frame_time / 1000));
        last = now;
        if (hud.loaded() && !game_hud) {
            gpu.show_cursor(true);
        }
        if (hud.loaded() && game_hud) {
            // The interface first: what it takes of the mouse does not reach the world.
            std::uint32_t hw = opt.width, hh = opt.height;
            if (!opt.offscreen) {
                gpu.drawable_size(hw, hh);
            }
            hud.set_frame_stats(frame_time, gpu.stats().triangles); // the last frame's, for --debug-overlay
            const double seconds = std::chrono::duration<double>(now - start_time).count();
            in = hud.frame(in, sim_view, scene, hw, hh, seconds);
            if (exit_open) {
                using Exit = oe::viewer::HudView::Exit;
                auto action = Exit::Open;
                if (own_menu) {
                    using Choice = oe::viewer::GameMenu::Choice;
                    const Choice choice = own_menu->frame(menu_input, hw, hh);
                    if (choice == Choice::None) { // else its textures may go before this frame is drawn
                        hud.draw_over(own_menu->list());
                    }
                    gpu.show_cursor(true);
                    action = choice == Choice::Continue  ? Exit::Continue
                             : choice == Choice::Menu    ? Exit::Menu
                             : choice == Choice::Desktop ? Exit::Desktop
                                                         : Exit::Open;
                } else {
                    action = hud.exit_panel(menu_input, static_cast<float>(hw), static_cast<float>(hh),
                                            seconds);
                }
                sim_view.set_pointer_over_world(false);
                if (action == Exit::Continue) {
                    toggle_exit();
                } else if (action == Exit::Desktop || action == Exit::Menu) {
                    session.quit = action == Exit::Desktop;
                    break;
                }
            }
        }
        if (sim_view.running()) in.bind_pointer(sim_view.bindings());
        if (in.debug_ui_mouse) {
            gpu.show_cursor(true);
        }

        if (benchmark) {
            if (measuring) { // the frame that just ended
                const auto& s = gpu.stats();
                current.ms = frame_time;
                current.record_ms = s.record_ms;
                current.acquire_ms = s.acquire_ms;
                current.gpu_ms = opt.offscreen ? s.acquire_ms : s.gpu_wait_ms;
                current.draws = s.draws;
                current.ui_draws = s.ui_draws;
                current.ui_vertices = s.ui_vertices;
                current.instances = s.instances;
                current.triangles = s.triangles;
                current.shadow_draws = s.shadow_draws;
                current.shadow_triangles = s.shadow_triangles;
                current.allocations_after = t_allocations;
                records.push_back(current);
            }
            if (warmup > 0 && --warmup == 0) {
                measure_start = now;
                measuring = true;
            }
            if (measuring) {
                const double t = std::chrono::duration<double>(now - measure_start).count() / opt.benchmark_s;
                if (t >= passes) {
                    break;
                }
                current = {};
                current.t = static_cast<float>(t);
                current.allocations_before = t_allocations;
                if (opt.light_stress > 0) {
                    stress_camera(scene, start_camera, stress, t - std::floor(t));
                } else if (!opt.view.camera) {
                    benchmark_camera(scene, start_camera, is_map, t - std::floor(t));
                }
                scene.sun_speed = t >= 2 ? opt.benchmark_sun_speed : 0;
                if (t < 2) {
                    scene.sun_azimuth = start_azimuth;
                }
            }
        } else {
            if (!sim_view.running() && in.was_pressed(oe::drivers::Key::Space)) {
                paused = !paused;
            }
            if (!sim_view.running() && in.was_pressed(oe::drivers::Key::N)) {
                scene.next_clip(1);
                time_ms = 0;
            }
            if (!sim_view.running() && in.was_pressed(oe::drivers::Key::P)) {
                scene.next_clip(-1);
                time_ms = 0;
            }
            scene.control(in, dt, sim_view.running());
            scene.control_sun(in, dt);
            // The keys O (shadows) and H (water) change the scene: the settings follow them.
            graphics.shadows.sun = scene.shadows.quality();
            graphics.water.quality = scene.water;
        }
        if (is_map && stream.pump(scene, load_reported ? 2 : 4) && !load_reported) {
            report_load();
        }
        scene.advance_sun(dt);
        if (audio) {
            if (const auto* game = sim_view.game()) {
                audio->script_sounds(game->view(), game->paused());
                audio->combat(sim_view.combat().cues()); // the last frame's shots and blows
            }
            audio->update(scene.camera, fire.enabled() ? &fire.fire_frame() : nullptr,
                          static_cast<float>(dt));
        }
        // After the camera moved and before the frame is built. A pause stops the clock, so no new bolts.
        storm_update(time_ms / 1000.0, audio.get());
        if (!paused) {
            time_ms += dt * 1000.0;
        }
        std::uint32_t w = opt.width, h = opt.height;
        if (!opt.offscreen) {
            gpu.drawable_size(w, h);
        }
        const float aspect = static_cast<float>(w) / static_cast<float>(h);
        sim_view.set_target_highlight(graphics.target_highlight.on);
        sim_view.frame(in, stream, scene, gpu, w, h);
        if (game_hud && !exit_open && !benchmark)
            hud.draw_markers(sim_view, scene, stream, static_cast<float>(w), static_cast<float>(h));
        if (!benchmark && !sim_fire) {
            fire.control(in, scene, w, h);
        }
        const auto update_start = Clock::now();
        const std::uint64_t allocations_before = t_allocations;
        update_night_windows(benchmark);
        scene.update(gpu, time_ms);
        const double fire_clock = std::chrono::duration<double>(now - start_time).count() + 20;
        if (sim_fire) {
            fire.update_from_frame(scene, sim_view.fire_frame(), aspect, h, fire_clock, dt);
        } else {
            fire.update(scene, aspect, h, fire_clock, dt);
        }
        const auto& visible = scene.visible(aspect);
        const auto* shadows = scene.shadow_frame(aspect, h, dt);
        if (measuring) {
            current.update_ms = ms_since(update_start);
            current.scene_allocations = t_allocations - allocations_before;
            if (shadows) {
                current.cache_tiles = shadows->stats.cache_tiles;
                current.dynamic_casters = shadows->stats.dynamic_casters;
                current.rebaking = shadows->stats.rebaking;
                current.fading = shadows->stats.fading;
            }
        }
        auto params = scene.frame(aspect);
        fire.apply(params);
        sim_view.combat().apply(params); // blood, hits, muzzle flashes over the fire's particles
        params.ui = hud.draw_selection(sim_view, static_cast<float>(w), static_cast<float>(h),
                                       hud.loaded() && game_hud);
        // In a benchmark the flash clock follows the frame number, so that runs compare.
        const double light_clock = benchmark ? static_cast<double>(records.size()) / 60.0 : time_ms / 1000.0;
        if (opt.light_compare && benchmark) {
            current.variant = static_cast<int>(records.size() % std::size(kLightVariants));
            model_lights.parts = kLightVariants[current.variant].parts;
            model_lights.enhanced = kLightVariants[current.variant].enhanced;
            model_lights.no_lamps = !kLightVariants[current.variant].lamps;
            model_lights.shadows = graphics.shadows.light_shadows && kLightVariants[current.variant].shadows;
            bloom_variant = kLightVariants[current.variant].bloom;
            wet_variant = kLightVariants[current.variant].wet;
            fog_variant = kLightVariants[current.variant].fog;
        }
        if (load_reported && measure_wait >= 0 && measure_wait-- == 0) {
            probe.start();
        }
        // The debug HUD's measurement: this frame without one of the features, waited for.
        oe::viewer::ViewLights& shown = opt.sim ? sim_view.view_lights() : model_lights;
        const bool shown_shadows = shown.shadows;
        const bool probing = probe.running();
        if (probing) {
            using P = oe::viewer::LightProbe;
            const P::Variant v = probe.variant();
            shown.no_lamps = v == P::NoLampMap;
            shown.shadows = shown_shadows && v != P::NoShadows;
            bloom_variant = v != P::NoBloom;
            wet_variant = v != P::NoWet;
            fog_variant = v != P::NoFog;
        }
        gpu.set_wait_for_gpu(config.wait_for_gpu || probing || graphics_probe.running());
        const auto light_start = Clock::now();
        const std::uint64_t light_allocations = t_allocations;
        params.lamps = lamp_frame(dt, false);
        const auto hero_start = Clock::now();
        params.hero = hero_frame(dt, false);
        set_extras(params);
        set_precipitation(params, light_clock + 5.0, h);
        storm_view.apply(params, graphics.storm);
        apply_fog(params);
        // The picked command's targets pulse blue (D-131); null while no command waits for a target.
        params.targets = opt.sim ? sim_view.target_frame(scene, aspect, graphics.target_highlight.strength) : nullptr;
        if (measuring && params.hero) {
            current.hero_ms = ms_since(hero_start);
            current.heroes = params.hero->count;
            for (std::uint32_t k = 0; k < params.hero->count; ++k) {
                current.hero_casters +=
                    static_cast<std::uint32_t>(params.hero->renders[k].list.instances.size());
            }
        }
        params.object_lights = view_lights(aspect, h, light_clock, benchmark ? 1.0 / 60 : paused ? 0 : dt);
        if (params.object_lights) {
            params.vehicle_shadows = shown.vehicle_shadows(scene.instances, scene.camera.pivot, false);
        }
        apply_look(params);
        trace_scene(params, false);
        if (benchmark && measuring && params.ray_texture != 0xffffffffu) {
            unsigned linked = 0;
            for (const auto& link : params.ray_links) {
                if (link.x > 0) ++linked;
            }
            peak_links = std::max(peak_links, linked);
            peak_blockers = std::max(peak_blockers, ray_view.stats().casting);
            peak_returns = std::max(peak_returns, ray_view.stats().returning);
        }
        if (measuring) {
            current.light_ms = ms_since(light_start);
            current.light_allocations = t_allocations - light_allocations;
            if (const auto* l = params.object_lights) {
                current.lit_objects = static_cast<std::uint32_t>(l->objects.size());
                current.coronas = l->coronas;
                current.polygon_vertices = l->polygon_vertices;
                current.radiation_vertices = l->radiation_vertices;
                current.surface_lights = static_cast<std::uint32_t>(l->surface_lights.size());
            }
            current.hud_ms = hud.last_ms();
        }
        if (probing) { // the settings as the player left them
            shown.no_lamps = false;
            shown.shadows = shown_shadows;
            bloom_variant = wet_variant = fog_variant = true;
        }
        if (config.debug_ui && debug_hud.visible()) {
            gpu.debug_ui_begin();
            oe::viewer::DebugContext ctx{gpu,           scene, sim_view,   &fire,       audio.get(),
                                         &model_lights, dt,    frame_time, &opt.extras, &probe};
            ctx.config = &config;
            ctx.paused = &paused;
            ctx.clip_time_ms = &time_ms;
            ctx.game_hud = hud.loaded() ? &game_hud : nullptr;
            ctx.debug_buttons = hud.loaded() ? &hud.debug_buttons() : nullptr;
            ctx.graphics = &graphics;
            ctx.graphics_file = &graphics_file;
            ctx.stream = &stream;
            ctx.rays = &ray_view;
            ctx.mod_shaders = &mod_shaders;
            ctx.reload_mod_shaders = &reload_mod_shaders;
            debug_hud.frame(ctx);
        }
        const auto drawn = opt.offscreen ? gpu.draw_and_wait(params, visible, w, h, shadows)
                                         : gpu.draw(params, visible, shadows);
        if (!drawn) {
            std::fprintf(stderr, "drawing failed: %s\n", drawn.error().message.c_str());
            return 1;
        }
        mod_shaders.frame();
        if (graphics_probe.running()) {
            graphics_probe.add(gpu.stats().gpu_wait_ms);
            graphics = graphics_saved;
            if (graphics_probe.done()) {
                graphics_probe.report(stdout);
                return 0;
            }
        }
        if (probing) {
            probe.add(gpu.stats().gpu_wait_ms);
            if (probe.done() && opt.measure_lights) {
                using P = oe::viewer::LightProbe;
                const auto cost = [&](P::Variant without) {
                    return probe.median(P::All) - probe.median(without);
                };
                std::printf(
                    "GPU median %.2f ms with all on; hero shadows %+.2f, lamp map %+.2f, bloom %+.2f, "
                    "wet road %+.2f, fog light %+.2f ms\n",
                    probe.median(P::All), cost(P::NoShadows), cost(P::NoLampMap), cost(P::NoBloom),
                    cost(P::NoWet), cost(P::NoFog));
                std::fflush(stdout);
            }
        }
        if (!pending_shot.empty()) { // --input: the frame just drawn, again into a picture
            if (auto img = gpu.draw_to_image(params, visible, w, h, nullptr)) {
                if (auto png = oe::codec::image::write_png(*img)) {
                    std::ofstream out(to_path(pending_shot), std::ios::binary);
                    out.write(reinterpret_cast<const char*>(png->data()),
                              static_cast<std::streamsize>(png->size()));
                    std::fprintf(stderr, "wrote %s\n", pending_shot.c_str());
                }
            }
            pending_shot.clear();
        }

        // Statistics in the title, twice a second.
        ++title_frames;
        title_ms += frame_time;
        title_cpu += gpu.stats().record_ms;
        if (std::chrono::duration<double>(now - title_time).count() >= 0.5) {
            const auto& s = gpu.stats();
            const double avg = title_ms / static_cast<double>(title_frames);
            const std::string clip = scene.clip_label();
            const char* q = oe::render::to_string(scene.shadows.quality());
            std::snprintf(
                title, sizeof title,
                "oe-viewer - %s%s%s | %.1f fps %.2f ms (render cpu %.2f ms) | %u draws, %.2fM tris, "
                "%u instances | shadows %s: %u draws, %u tiles%s, sun %.0f/%.0f%s",
                path.c_str(), clip.empty() ? "" : " - ", clip.c_str(), 1000.0 / avg, avg,
                title_cpu / static_cast<double>(title_frames), s.draws,
                static_cast<double>(s.triangles) / 1e6, s.instances, q, s.shadow_draws,
                shadows ? shadows->stats.cache_tiles : 0u,
                shadows && shadows->stats.rebaking ? " re-baking" : "", scene.sun_azimuth,
                scene.sun_elevation, load_reported || !is_map ? "" : " | loading");
            if (fire.enabled()) {
                const std::size_t len = std::strlen(title);
                std::snprintf(title + len, sizeof title - len, " | %s", fire.status().c_str());
            }
            if (sim_view.running()) {
                const std::size_t len = std::strlen(title);
                std::snprintf(title + len, sizeof title - len, " | %s", sim_view.status().c_str());
            }
            if (is_map && !load_reported) {
                const std::size_t len = std::strlen(title);
                std::snprintf(title + len, sizeof title - len, " %zu/%zu", stream.objects_placed(),
                              stream.objects());
            }
            if (!session.window) {
                gpu.set_title(title);
            }
            title_time = now;
            title_frames = 0;
            title_ms = title_cpu = 0;
        }
        if (max_frames > 0 && ++frames >= max_frames) {
            break;
        }
    }

    if (benchmark && !records.empty()) {
        std::uint32_t w = opt.width, h = opt.height;
        if (!opt.offscreen) {
            gpu.drawable_size(w, h);
        }
        if (peak_links) {
            std::printf("RT vehicle peaks: %u linked, %u with blockers, %u with wall returns\n",
                        peak_links, peak_blockers, peak_returns);
        }
        std::printf(
            "benchmark: %s [%s] %ux%u%s, MSAA %u, vsync %s, %zu instances in the scene (%zu "
            "dynamic), shadows "
            "%s, water %s, decals %s, depth pre-pass %s, %s, %.1f s x %d\n",
            path.c_str(), gpu.backend().c_str(), w, h,
            opt.offscreen
                ? (opt.pipelined ? " offscreen, one frame in flight" : " offscreen, each frame waited for")
            : opt.gpu_wait ? ", each frame waited for"
                           : "",
            gpu.msaa_samples(), config.vsync && !opt.offscreen ? "on" : "off", scene.instances.size(),
            scene.instances.dynamic_count(), oe::render::to_string(graphics.shadows.sun),
            oe::render::to_string(graphics.water.quality), opt.view.overlays ? "on" : "off",
            opt.depth_prepass ? "on" : "off",
            opt.view.camera && !opt.light_stress ? "fixed camera" : "camera path", opt.benchmark_s, passes);
        std::printf("graphics: %s%s, SMAA %s, fire %s, light shadows %s\n", oe::render::to_string(graphics.tier),
                    graphics.is_custom() ? " (custom)" : "",
                    graphics.anti_aliasing.smaa == oe::render::AntiAliasingSettings::Smaa::Off    ? "off"
                    : graphics.anti_aliasing.smaa == oe::render::AntiAliasingSettings::Smaa::Low ? "low"
                                                                                                  : "high",
                    oe::render::to_string(graphics.fire.quality), graphics.shadows.light_shadows ? "on" : "off");
        std::printf("lights on the GPU: %.2f MB\n", gpu.stats().light_bytes / 1e6);
        print_pass("first pass", records, 0, opt.light_stress > 0);
        print_pass("second pass (steady state)", records, 1, opt.light_stress > 0);
        if (is_map) {
            const auto s = stream.stream_stats();
            std::printf("models: %zu of %zu prototypes in memory, %.0f of %.0f MB; %llu loaded and %llu dropped "
                        "since the start, at most %.1f ms in a frame\n",
                        s.loaded, s.groups, static_cast<double>(s.bytes) / (1 << 20),
                        static_cast<double>(s.budget) / (1 << 20), static_cast<unsigned long long>(s.loads),
                        static_cast<unsigned long long>(s.drops), s.worst_pump_ms);
        }
        if (opt.hose_stress > 0) {
            std::fprintf(stderr, "%s\n", sim_view.hoses().summary().c_str());
        }
        if (passes > 2) {
            std::printf("third pass: the sun turns at %.1f degrees per second\n", opt.benchmark_sun_speed);
            print_pass("third pass (sun turning)", records, 2, opt.light_stress > 0);
        }
    }
    return 0;
}

} // namespace

std::filesystem::path engine_data_dir() {
    std::error_code ec;
    if (const char* env = std::getenv("OE_ENGINE_DATA"); env && *env) {
        const std::filesystem::path dir = to_path(env);
        return std::filesystem::is_directory(dir, ec) ? dir : std::filesystem::path{};
    }
    if (const std::string base = oe::drivers::base_path(); !base.empty()) {
        const std::filesystem::path installed = to_path(base) / "engine";
        if (std::filesystem::is_directory(installed, ec)) return installed;
    }
#ifdef OE_ENGINE_DATA_DIR
    if (const std::filesystem::path source = to_path(OE_ENGINE_DATA_DIR);
        std::filesystem::is_directory(source, ec)) {
        return source;
    }
#endif
    return {};
}

int run(std::span<const std::string> argv, Session& session) {
    MapSequence sequence;
    for (;;) {
        const int result = run_scene(argv, session, sequence);
        if (result != 0 || !sequence.server || !sequence.server->map_change_pending()) return result;
        auto map = sequence.server->advance_map();
        if (!map) {
            session.error = map.error().message;
            std::fprintf(stderr, "mission map change: %s\n", session.error.c_str());
            return 1;
        }
        sequence.next_map = std::move(*map);
        std::fprintf(stderr, "mission map change: %s\n", sequence.next_map.c_str());
    }
}

} // namespace oe::viewer
