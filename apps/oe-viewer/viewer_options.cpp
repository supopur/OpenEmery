#include "viewer_options.hpp"
#include "view_lights.hpp"
#include "oe/render/light_shapes.hpp"
#include "oe/vfs/path.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <numbers>

namespace oe::viewer {
namespace {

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
  --studio <file>          film a recording (.oereplay) or go on with a film (.oefilm)
  --record <minutes>       keep the last minutes: F5 saves them, Shift+F5 records by hand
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
  --edge-scroll <speed>    with --sim: off, slow, medium (default) or fast
  --map-view <view>        start: the map's own first view without --sim; top: all of it from above
  --ui-scale <x>           with --sim: the interface's size, 0.5 to 2 (1: the panels as high,
                           relative to the window, as the original's; they keep their shape and
                           sit at the window's edges, the world takes the rest)
  --unit-pictures <folder> draw the pictures of all units into this folder and stop (no path at the end);
                           with --own-units only those of the last mod, for a bake
  --new-hud                with --sim: the bottom bar of the new interface (an HTML page) instead of the original's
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

} // namespace

std::optional<int> parse_options(std::span<const std::string> argv, Options& opt) {
    const auto argc = argv.size();
    auto& positional = opt.positional;
    for (std::size_t i = 0; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        // Two chains: MSVC takes at most 128 nested blocks, and every else-if counts as one.
        bool known = true;
        if (a == "--screenshot") {
            opt.screenshot = next();
        } else if (a == "--show") {
            opt.show = true;
        } else if (a == "--size") {
            opt.explicit_size = true;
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
        } else if (a == "--unit-pictures") {
            opt.unit_pictures = next();
        } else if (a == "--own-units") {
            opt.own_units = true;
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
        } else {
            known = false;
        }
        if (known) {
            continue;
        }
        if (a == "--sun") {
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
        } else if (a == "--studio") {
            opt.sim = true;
            opt.hud = false;
            opt.studio = next();
        } else if (a == "--record") {
            opt.record = std::clamp(static_cast<float>(std::atof(next().c_str())), 0.0f, 60.0f);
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
        } else if (a == "--edge-scroll") {
            const auto speed = vfs::fold_case(next());
            if (speed == "off") opt.edge_scroll = 0;
            else if (speed == "slow") opt.edge_scroll = 0.5f;
            else if (speed == "medium") opt.edge_scroll = 1;
            else if (speed == "fast") opt.edge_scroll = 2;
            else {
                std::fprintf(stderr, "--edge-scroll needs off, slow, medium or fast\n");
                return 2;
            }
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
        } else if (a == "--new-hud") {
            opt.new_hud = true;
        } else if (a == "--hud-pictures") {
            std::istringstream list(next());
            for (std::string item; std::getline(list, item, ',');) {
                const auto eq = item.find('=');
                const std::string kind = item.substr(0, eq), from = eq == std::string::npos ? "" : item.substr(eq + 1);
                model::PictureSource* const to = kind == "vehicles"   ? &opt.hud_vehicles
                                                 : kind == "people"   ? &opt.hud_people
                                                 : kind == "services" ? &opt.hud_services
                                                                      : nullptr;
                if (!to || (from != "rendered" && from != "original")) {
                    std::fprintf(stderr, "--hud-pictures: \"%s\" is not vehicles, people or services=rendered or original\n",
                                 item.c_str());
                    return 2;
                }
                *to = from == "rendered" ? model::PictureSource::Rendered : model::PictureSource::Original;
            }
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
    if (positional.size() < (opt.check_prototypes || !opt.unit_pictures.empty() ? 1u : 2u)) {
        usage();
        return 2;
    }
    if (opt.check_prototypes || !opt.unit_pictures.empty()) {
        positional.emplace_back(); // no path: every mount is a folder
    }
    return std::nullopt;
}

} // namespace oe::viewer
