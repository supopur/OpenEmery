// oe-viewer: shows a model (.v3o), a prototype (.e4p) or a whole map (.e4m) of
// the original game, with textures, lighting and animation.
//
//   oe-viewer [options] <game dir> [mod dir...] <path in vfs>
//
// See viewer_options.cpp for the options and controls.

#include "engine_data.hpp"
#include "game_menu.hpp"
#include "loading_host.hpp"
#include "assets.hpp"
#include "audio.hpp"
#include "contamination_view.hpp"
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
#include "viewer_benchmark.hpp"
#include "unit_pictures.hpp"
#include "viewer_options.hpp"
#include "session.hpp"
#include "flat_map.hpp"
#include "sim_view.hpp"
#include "cinematic_view.hpp"
#include "photo_view.hpp"
#include "recording.hpp"
#include "studio_view.hpp"
#include "storm_view.hpp"
#include "view_lights.hpp"

#include "oe/model/interface.hpp"
#include "oe/crash/crash.hpp"
#include "oe/crash/script_errors.hpp"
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
    Options opt;
    if (const auto exit_code = parse_options(argv, opt)) return *exit_code;
    const auto& positional = opt.positional;
    const bool joining = !opt.lan.endpoint.empty();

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
    if (!opt.check_prototypes && opt.unit_pictures.empty() && !opt.lineup && !is_map && !ends_with_ci(path, ".v3o") &&
        !ends_with_ci(path, ".e4p")) {
        std::fprintf(stderr, "%s: unsupported file type (expected a model, prototype, .e4m, .oemap or map.toml)\n", path.c_str());
        return 1;
    }

    oe::drivers::RendererConfig config;
    config.shared_window = session.window;
    config.window =
        (opt.screenshot.empty() || opt.show) && !opt.list_clips && !opt.check_prototypes && !opt.offscreen &&
        opt.unit_pictures.empty();
    if (opt.offscreen && opt.benchmark_s <= 0) {
        std::fprintf(stderr, "--offscreen needs --benchmark\n");
        return 2;
    }
    if (session.window && opt.explicit_size && config.window) {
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
    if (!opt.unit_pictures.empty()) {
        return draw_unit_pictures(vfs, config, std::clamp(std::thread::hardware_concurrency() / 2, 1u, 4u),
                                  to_path(opt.unit_pictures), opt.own_units);
    }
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
    if (const auto folder = oe::drivers::preferences_folder("materials")) {
        loader.set_material_cache(to_path(*folder));
    }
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

    std::unique_ptr<oe::viewer::StudioView> studio;
    if (!opt.studio.empty()) {
        auto film = oe::viewer::StudioView::load(opt.studio);
        if (!film) {
            session.error = film.error().message;
            std::fprintf(stderr, "Studio: %s\n", film.error().message.c_str());
            return 1;
        }
        studio = std::move(*film);
    }
    std::optional<oe::viewer::Recording> recording; // outlives sim_view, whose connection it taps
    if (opt.sim && !studio && opt.screenshot.empty() && opt.benchmark_s <= 0) {
        oe::viewer::RecordingSettings keep;
        keep.minutes = opt.record;
        keep.player = opt.lan.player;
        for (std::size_t i = 1; i + 1 < positional.size(); ++i) {
            auto folder = to_path(positional[i]);
            if (!folder.has_filename()) folder = folder.parent_path(); // a trailing separator
            const auto name = folder.filename().u8string();
            keep.mods.push_back({std::string(name.begin(), name.end()), {}});
        }
        recording.emplace(std::move(keep));
    }
    oe::viewer::SimView sim_view;
    if (studio) sim_view.play(studio->replay());
    if (recording) sim_view.set_recording(&*recording);
    sim_view.set_key_choices(session.keys);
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
        hud.load(loader, assets, gpu, path, *sequence.catalog_mission, scene, opt.screenshot.empty());
        hud.set_debug_overlay(opt.debug_overlay);
        hud.debug_buttons() = opt.debug_buttons;
        hud.set_ui_scale(opt.ui_scale);
        if (opt.new_hud) {
            oe::model::InterfaceOptions chosen;
            chosen.vehicles = opt.hud_vehicles;
            chosen.people = opt.hud_people;
            chosen.services = opt.hud_services;
            hud.use_new_interface(loader, chosen, {positional.begin(), positional.empty() ? positional.end() : positional.end() - 1},
                                  session.program);
        }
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
            model_lights.add(*viewed, oe::Mat4{}, {}, false, false, oe::viewer::ViewLights::MeshInstances{scene.instances});
        }
        // Without simulation IDs, give each placement a stable key for its flash phase and
        // emergency shadow cache. The map can still be streaming while the lineup is visible.
        oe::render::LightSwitches switches{};
        for (const auto& item : lineup) {
            ++switches.object;
            model_lights.add(*item.prototype, item.world, switches, false, false,
                             oe::viewer::ViewLights::MeshInstances{scene.instances, item.first});
        }
        const auto map_base = switches.object + 1;
        switches.object = map_base + static_cast<std::uint32_t>(stream.objects());
        for (const auto& object : stream.lit_objects()) {
            model_lights.add(*object.prototype, object.world, switches, !object.mover, false,
                             oe::viewer::ViewLights::MeshInstances{scene.instances, object.first});
            ++switches.object;
        }
        for (const auto& object : stream.placed_objects()) {
            if (object.prototype) {
                switches.object = map_base + object.index;
                model_lights.add(*object.prototype, object.world, switches, !object.mover, false,
                                 oe::viewer::ViewLights::MeshInstances{
                                     scene.instances, object.parts.empty() ? 0 : object.parts.front().id});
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
    oe::viewer::PhotoView photo;
    oe::viewer::CinematicView cinematic; // while Z is held
    // What lies over the game's picture: Studio's film, else photo mode's shot.
    oe::viewer::ShotView& shot_view = studio ? studio->view() : photo.view();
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
            if (scene.water_mask) { // water (with height for bridges) and sheltered ground under roofs
                const oe::render::WaterMask& w = *scene.water_mask;
                g.water_width = w.width;
                g.water_height = w.height;
                g.water_origin_x = w.origin_x;
                g.water_origin_y = w.origin_y;
                g.water_size_x = w.size_x;
                g.water_size_y = w.size_y;
                g.water_z_min = w.z_min;
                g.water_z_span = w.z_span;
                g.water = w.bytes.empty() ? nullptr : w.bytes.data();
                g.water_z = w.water_z.empty() ? nullptr : w.water_z.data();
                g.water_shelter = w.shelter.empty() ? nullptr : w.shelter.data();
            }
            if (opt.wet_given) {
                g.wet_all = std::min(opt.extras.wet, 1.0f);
            }
            if (opt.snow_cover >= 0) {
                g.snow_all = opt.snow_cover;
            }
            shot_view.apply_ground(p);
        }
        // Rain alone brings a little mist.
        p.fog = on && fog_variant && l.fog_light ? std::max(shot_view.fog().value_or(opt.extras.fog), 0.35f * std::min(wet, 1.0f))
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
        if (shot_view.active()) {
            oe::sim::WeatherValues shown;
            shown.rain = moment.rain;
            shown.storm = moment.storm;
            shown.snow = moment.snow;
            shot_view.apply(shown);
            moment.rain = shown.rain;
            moment.storm = shown.storm;
            moment.snow = shown.snow;
        }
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
        shot_view.apply(in);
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
    oe::viewer::ContaminationSounds contamination_sounds;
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
        const auto photo_fog = shot_view.fog();
        if (photo_fog) fog = *photo_fog;
        frame.headlight_fog = oe::render::headlight_fog(fog, snow, rain);
        if (photo_fog && !(*photo_fog > 0)) return;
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
        if (shot_view.active()) {
            if (weather != &forced_weather && weather) forced_weather = *weather;
            shot_view.apply(forced_weather);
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
                    using Control = oe::model::Control;
                    const int g = std::clamp(std::atoi(opt.select.c_str() + 6), 1, oe::model::kMaxUnitGroups);
                    const int control = g <= 6 ? static_cast<int>(Control::GroupOne) + g - 1
                                               : static_cast<int>(Control::OnKey7) + g - 7;
                    keys.controls.add(static_cast<Control>(control), false, true);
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
                const auto params = frame_params();
                return gpu.draw(params, scene.visible(aspect), sf);
            }
            const auto params = frame_params();
            return gpu.draw_and_wait(params, scene.visible(aspect), opt.width, opt.height, sf);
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
        hud.draw_markers(sim_view, scene, stream, static_cast<float>(opt.width), static_cast<float>(opt.height));
        const auto* shadows = scene.shadow_frame(aspect, opt.height, 1.0 / 60);
        const auto params = frame_params(true);
        auto img = gpu.draw_to_image(params, scene.visible(aspect), opt.width, opt.height, shadows);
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
    if (studio) {
        studio->open(gpu, scene, sim_view, audio.get(), [&] {
            return oe::viewer::ViewerAudio::offline(vfs, path, oe::viewer::engine_data_dir());
        });
    }
    struct CloseStudio {
        oe::viewer::StudioView* studio;
        oe::viewer::Scene& scene;
        ~CloseStudio() {
            if (studio) studio->close(scene);
        }
    } const close_studio{studio.get(), scene};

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
    double shown_seconds = 0; // the clock of everything that moves by itself: stands still in photo mode
    bool paused = false;
    bool game_hud = true; // the debug HUD can hide the game's interface
    auto last = Clock::now();
    const auto start_time = last;
    auto title_time = last;
    long title_frames = 0;
    double title_ms = 0, title_cpu = 0;
    const bool log_frames = std::getenv("OE_VIEWER_FRAME_LOG") != nullptr;
    double peak_ms = 0;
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
    // Photo mode gives its textures back before the renderer goes, too.
    struct ClosePhoto {
        oe::viewer::PhotoView& photo;
        oe::viewer::Scene& scene;
        oe::viewer::SimView& sim;
        ~ClosePhoto() { photo.leave(scene, sim); }
    } const close_photo{photo, scene, sim_view};
    std::uint32_t menu_requests = 0;
    bool exit_open = false, resume_on_continue = false, script_errors_told = false;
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
        std::uint32_t w = opt.width, h = opt.height;
        if (!opt.offscreen) gpu.drawable_size(w, h);
        std::erase_if(opt.board, [&](const auto& b) { return sim_view.board_by_name(b.first, b.second); });
        if (select_pending && sim_view.select_by_name(opt.select)) {
            select_pending = false;
        }
        if (!script.empty() && load_reported) {
            if (!script_start) {
                script_start = Clock::now();
            }
            const double t = sequence.input_elapsed +
                             std::chrono::duration<double>(Clock::now() - *script_start).count();
            bool quit = false;
            for (const auto& a : script.apply(in, t, static_cast<float>(w), static_cast<float>(h))) {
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
        cinematic.restore(scene); // the game goes on with the player's camera
        const auto photo_input = in; // before the game's key bindings take theirs out (WASD)
        if (studio) { // it alone has the input
            in = {};
            in.mouse_x = in.mouse_y = -1;
        }
        if (recording && !exit_open && !photo.typing()) recording->keys(in, sim_view.bindings());
        if (sim_view.running()) {
            // A text field a script made takes the whole keyboard; else the keys scripts bound.
            const bool typing = hud.loaded() && game_hud && !exit_open && hud.text_focused();
            const bool menu_typing = exit_open && own_menu && own_menu->typing();
            gpu.set_text_input(typing || menu_typing || (photo.open() && photo.typing()) ||
                               (studio && studio->typing()));
            if (typing) {
                in.claim_keyboard();
            } else if (!exit_open && !hud.options_open() && !photo.open()) {
                sim_view.script_keys(in);
            }
            in.bind_keys(sim_view.bindings());
        }
        const bool photo_key = in.controls.was_pressed(oe::model::Control::PhotoMode);
        if (config.debug_ui && !(exit_open && own_menu && own_menu->typing()) &&
            (in.was_pressed(oe::drivers::Key::F12) || in.was_pressed(oe::drivers::Key::Grave))) {
            debug_hud.set_visible(!debug_hud.visible());
            gpu.set_debug_ui_visible(debug_hud.visible());
        }
        const auto& interface_state = sim_view.navigator();
        if (menu_requests != interface_state.menu_requests) {
            menu_requests = interface_state.menu_requests;
            if (has_exit_panel && game_hud && !exit_open && !photo.open() && !studio) toggle_exit();
        }
        // Escape first cancels a picked command or a full-screen script menu.
        if (!photo.open() && in.was_pressed(oe::drivers::Key::Escape) && !(exit_open && own_menu && own_menu->in_page()) &&
            (!interface_state.overlay || interface_state.exit_unlocked || exit_open) &&
            (exit_open || (sim_view.current_command().empty() && !sim_view.picking_call_target() &&
                           !hud.fullscreen_open()))) {
            if (!has_exit_panel || !game_hud) {
                break;
            }
            toggle_exit();
            in = {};
        }
        // Once: the first errors come together, while the scripts load. The Esc menu has them all.
        if (own_menu && !script_errors_told && oe::crash::script_error_count() > 0) {
            script_errors_told = true;
            hud.notice("This mod has script errors. Esc shows them.");
        }
        // Photo mode (F9). While it is open it alone has the input.
        if (!exit_open && photo_key && load_reported && !benchmark && !photo.typing()) {
            if (photo.open()) {
                photo.leave(scene, sim_view);
            } else if (sim_view.running()) {
                photo.enter(gpu, loader, scene, sim_view, opt.extras.fog);
            }
            in = {};
        }
        const auto menu_input = in;
        if (exit_open || photo.open()) {
            in = {};
            in.mouse_x = in.mouse_y = -1;
        }
        const bool cinematic_held = sim_view.running() && !studio && !benchmark && !hud.options_open() &&
                                    in.controls.is_held(oe::model::Control::Cinematic);
        if (cinematic.active()) { // nothing to click on
            in = {};
            in.mouse_x = in.mouse_y = -1;
        }
        loader.tidy();
        bool menu_picture = false; // this frame is for the menu's bug report
        const auto now = Clock::now();
        const double frame_time = std::chrono::duration<double, std::milli>(now - last).count();
        const float dt = std::min(0.1f, static_cast<float>(frame_time / 1000));
        last = now;
        // Sample before the HUD consumes the press and before edge scrolling gates pointer_active.
        sim_view.script_input(in);
        if (!sim_view.running() || !load_reported || scene.camera_pan_locked || opt.edge_scroll == 0)
            in.pointer_active = false;
        bool taking_photo = false;
        if (photo.open()) {
            photo.frame(photo_input, std::max(w, 1u), std::max(h, 1u), dt, scene, stream, sim_view);
            taking_photo = photo.taking();
            gpu.show_cursor(true);
        }
        if (studio) {
            if (!studio->frame(photo_input, std::max(w, 1u), std::max(h, 1u), dt, scene, stream, sim_view,
                               graphics.ground_weather.puddles)) {
                break;
            }
            taking_photo = studio->taking();
            gpu.show_cursor(true);
            if (studio->jumped()) {
                fire.restart();
                storm_view.restart();
            }
        }
        // The world's own step: nothing while photo mode holds the picture, a tick when it goes one on.
        const float world_dt = studio         ? studio->world_dt()
                               : !photo.open() ? dt : photo.stepped() ? 0.05f : 0.0f;
        shown_seconds += static_cast<double>(world_dt);
        sim_view.set_presentation_time(shown_seconds);
        if (hud.loaded() && !game_hud) {
            gpu.show_cursor(true);
        }
        if (hud.loaded() && game_hud && !photo.open() && !cinematic.active()) {
            // The interface first: what it takes of the mouse does not reach the world.
            hud.set_frame_stats(frame_time, gpu.stats().triangles); // the last frame's, for --debug-overlay
            const double seconds = std::chrono::duration<double>(now - start_time).count();
            in = hud.frame(in, sim_view, scene, w, h, seconds);
            if (exit_open) {
                using Exit = oe::viewer::HudView::Exit;
                auto action = Exit::Open;
                if (own_menu) {
                    using Choice = oe::viewer::GameMenu::Choice;
                    const Choice choice = own_menu->frame(menu_input, w, h);
                    menu_picture = choice == Choice::None && own_menu->wants_picture();
                    if (choice == Choice::None && !menu_picture) { // else its textures may go before this frame is drawn
                        hud.draw_over(own_menu->list());
                    }
                    gpu.show_cursor(true);
                    action = choice == Choice::Continue  ? Exit::Continue
                             : choice == Choice::Menu    ? Exit::Menu
                             : choice == Choice::Desktop ? Exit::Desktop
                                                         : Exit::Open;
                } else {
                    action = hud.exit_panel(menu_input, static_cast<float>(w), static_cast<float>(h),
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
        } else if (!photo.open() && !studio) {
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
            const Vec2 edge = drivers::edge_travel(in, w, h, dt, opt.edge_scroll);
            scene.control(in, dt, sim_view.running(), edge);
            // The debug HUD changes shadows and water in the scene: the settings follow them.
            graphics.shadows.sun = scene.shadows.quality();
            graphics.water.quality = scene.water;
        }
        if (is_map && stream.pump(scene, load_reported ? 2 : 4) && !load_reported) {
            report_load();
        }
        if (studio) studio->set_settled(load_reported && stream.settled());
        scene.advance_sun(world_dt);
        if (taking_photo) {
            w = studio ? studio->picture_width() : photo.picture_width();
            h = studio ? studio->picture_height() : photo.picture_height();
        }
        const std::uint32_t window_w = w, window_h = h;
        if (studio && !taking_photo && studio->part().width > 0) { // the monitor, not the whole window
            w = studio->part().width;
            h = studio->part().height;
        } else if (photo.open() && !taking_photo && photo.part().width > 0) { // beside the panel
            w = photo.part().width;
            h = photo.part().height;
        }
        const float aspect = static_cast<float>(std::max(w, 1u)) / static_cast<float>(std::max(h, 1u));
        oe::viewer::ViewerAudio* const sound = studio ? studio->audio() : audio.get();
        if (sound) {
            if (const auto* game = sim_view.game()) {
                const auto game_view = game->view();
                std::span<const oe::audio::ScriptSoundState> coughs;
                if (game_view.latest) {
                    coughs = contamination_sounds.update(
                        *game_view.latest,
                        [&](oe::sim::ObjectId id) {
                            const auto* unit = sim_view.unit(id);
                            return unit ? std::string_view{unit->prototype} : std::string_view{};
                        },
                        loader);
                }
                sound->script_sounds(game_view, studio ? !(world_dt > 0) : game->paused(), coughs);
                sound->combat(sim_view.combat().cues()); // the last frame's shots and blows
            }
            sound->update(scene.camera, fire.enabled() ? &fire.fire_frame() : nullptr,
                          world_dt, aspect, studio || photo.open());
        }
        // After the camera moved and before the frame is built. A pause stops the clock, so no new bolts.
        storm_update(time_ms / 1000.0, sound);
        if (studio) storm_view.placed(studio->bolts(), scene.camera.eye(), studio->bolts_heard() ? sound : nullptr);
        if (!paused) {
            time_ms += static_cast<double>(world_dt) * 1000.0;
        }
        sim_view.set_target_highlight(graphics.target_highlight.on);
        bool cinematic_done = false;
        sim_view.frame(in, stream, scene, gpu, w, h, [&] {
            cinematic.frame(cinematic_held, dt, scene, sim_view, &stream);
            cinematic_done = true;
        });
        if (!cinematic_done) {
            cinematic.frame(cinematic_held, dt, scene, sim_view, &stream);
        }
        shot_view.apply_time(scene);
        if (game_hud && !photo.open() && !cinematic.active() && !exit_open && (!benchmark || !pending_shot.empty()))
            hud.draw_markers(sim_view, scene, stream, static_cast<float>(w), static_cast<float>(h));
        if (recording && game_hud && !photo.open() && !cinematic.active() && !exit_open)
            hud.draw_recording(recording->by_hand(), recording->take_notice(),
                               std::chrono::duration<double>(now - start_time).count(), static_cast<float>(w),
                               static_cast<float>(h));
        const auto update_start = Clock::now();
        const std::uint64_t allocations_before = t_allocations;
        update_night_windows(benchmark);
        scene.update(gpu, time_ms);
        const double fire_clock = shown_seconds + 20;
        if (sim_fire) {
            fire.update_from_frame(scene, sim_view.fire_frame(), aspect, h, fire_clock, world_dt);
        } else {
            fire.update(scene, aspect, h, fire_clock, dt);
        }
        if (measuring) {
            current.update_ms = ms_since(update_start);
            current.scene_allocations = t_allocations - allocations_before;
        }
        auto params = scene.frame(aspect);
        fire.apply(params);
        sim_view.combat().apply(params); // blood, hits, muzzle flashes over the fire's particles
        params.ui = studio ? (taking_photo ? &studio->picture_list() : &studio->list())
                    : cinematic.active() ? nullptr
                    : photo.open() ? (taking_photo ? nullptr : &photo.list())
                                 : hud.draw_selection(sim_view, static_cast<float>(w), static_cast<float>(h),
                                                      hud.loaded() && game_hud);
        if (studio && !taking_photo) params.part = studio->part();
        if (photo.open() && !taking_photo) params.part = photo.part();
        // Glow, grain and sharpening look the same in the preview and the picture, whatever their sizes: a
        // film's as at 1080 lines, a photo's as in the whole window.
        if (studio || photo.open()) {
            std::uint32_t lines = opt.height, across = opt.width;
            if (!opt.offscreen) gpu.drawable_size(across, lines);
            params.detail_scale = static_cast<float>(h) / (studio ? 1080.0f : static_cast<float>(std::max(lines, 1u)));
        }
        shot_view.add_lights(params);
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
        params.object_lights = view_lights(aspect, h, light_clock, benchmark ? 1.0 / 60 : paused ? 0 : world_dt);
        if (params.object_lights) {
            params.vehicle_shadows = shown.vehicle_shadows(scene.instances, scene.camera.pivot, false);
        }
        apply_look(params);
        // While an export waits, the window's frames are not the film's.
        shot_view.apply_lens(params, aspect, h, studio ? studio->frame_dt() : dt,
                             !studio || !studio->exporting() || studio->taking());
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
        // Linked meshes need this frame's light switches before culling and shadow preparation.
        const auto cull_start = Clock::now();
        const auto before_cull = t_allocations;
        const auto& visible = scene.visible(aspect);
        const auto* shadows = scene.shadow_frame(aspect, h, dt);
        if (measuring) {
            current.update_ms += ms_since(cull_start);
            current.scene_allocations += t_allocations - before_cull;
            if (shadows) {
                current.cache_tiles = shadows->stats.cache_tiles;
                current.dynamic_casters = shadows->stats.dynamic_casters;
                current.rebaking = shadows->stats.rebaking;
                current.fading = shadows->stats.fading;
            }
        }
        if (probing) { // the settings as the player left them
            shown.no_lamps = false;
            shown.shadows = shown_shadows;
            bloom_variant = wet_variant = fog_variant = true;
        }
        if (menu_picture) {
            char where[64];
            const auto& at = scene.camera.pivot;
            std::snprintf(where, sizeof where, "%.0f, %.0f, %.0f", static_cast<double>(at.x),
                          static_cast<double>(at.y), static_cast<double>(at.z));
            oe::crash::context("View", where);
            auto taken = gpu.draw_to_image(params, visible, w, h, shadows);
            own_menu->take_picture(taken ? std::move(*taken) : oe::model::Image{});
            continue;
        }
        if (recording) {
            if (recording->wants_picture() && !photo.open() && !exit_open) {
                auto small = params;
                small.ui = nullptr;
                recording->take_picture(gpu.draw_to_image(small, visible, oe::viewer::Recording::kPictureWidth,
                                                          oe::viewer::Recording::kPictureHeight, shadows));
                continue;
            }
        }
        if (taking_photo) {
            auto taken = gpu.draw_to_image(params, visible, w, h, shadows);
            if (studio) {
                studio->take(taken);
            } else {
                photo.take(std::move(taken));
            }
            continue;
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
        const auto drawn = opt.offscreen ? gpu.draw_and_wait(params, visible, window_w, window_h, shadows)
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
            if (auto img = gpu.draw_to_image(params, visible, window_w, window_h, shadows)) {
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
        if (log_frames) peak_ms = std::max(peak_ms, frame_time);
        if (std::chrono::duration<double>(now - title_time).count() >= 0.5) {
            const auto& s = gpu.stats();
            const double avg = title_ms / static_cast<double>(title_frames);
            if (log_frames) {
                std::fprintf(stderr,
                             "frames: %.2f s, %ld frames, %.1f fps, %.2f ms avg, %.2f ms worst, "
                             "%.2f ms recording, %u draws, %u instances, fog %.0f..%.0f, camera %.0f%s\n",
                             std::chrono::duration<double>(now - start_time).count(), title_frames,
                             1000.0 / avg, avg, peak_ms, title_cpu / static_cast<double>(title_frames),
                             s.draws, s.instances, params.fog_start < 1e20f ? params.fog_start : -1.0f,
                             params.fog_end < 1e20f ? params.fog_end : -1.0f, scene.camera.distance,
                             load_reported || !is_map ? "" : ", loading");
                peak_ms = 0;
            }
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
