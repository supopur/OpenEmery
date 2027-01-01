#pragma once

#include "fire_demo.hpp"
#include "light_tuning.hpp"
#include "scene.hpp"
#include "sim_view.hpp"
#include "oe/model/interface.hpp"
#include "oe/render/graphics_settings.hpp"

#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace oe::viewer {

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
    std::string studio; // a recording or film to open in Studio (UTF-8)
    float record = 0;   // minutes kept while playing; 0: off
    bool lan_list = false;
    bool sim_traffic = false;    // send every vehicle and person somewhere at the start
    bool hud = true;             // with --sim: the game's interface
    std::string map_view;        // start: the map's own first view without --sim; top: all of it from above
    bool debug_hud = false;      // --debug-hud: start with the developer debug overlay visible
    bool debug_buttons = false;
    std::string unit_pictures;   // --unit-pictures: draw them into this folder and stop
    bool own_units = false;      // --own-units: with it, only the last mod's, for a bake
    bool new_hud = false;        // --new-hud: the new interface
    // --hud-pictures vehicles=rendered|original,people=…,services=…: over what the mod says
    model::PictureSource hud_vehicles = model::PictureSource::Unset, hud_people = model::PictureSource::Unset,
                         hud_services = model::PictureSource::Unset;
    bool debug_overlay = false;  // --debug-overlay: the original's frame rate and script log lines
    float edge_scroll = 1;      // --edge-scroll: multiplier, zero disables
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
    bool explicit_size = false;
    std::vector<std::string> positional;
};

// An exit code means the command line was handled (help, discovery or an error).
std::optional<int> parse_options(std::span<const std::string> argv, Options& opt);

} // namespace oe::viewer
