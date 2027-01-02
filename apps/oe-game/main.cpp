#include "frontend.hpp"
#include "game.hpp"
#include "oe/codec/image/image.hpp"
#include "oe/codec/legacy/asset_refs.hpp"
#include "oe/codec/legacy/campaign.hpp"
#include "oe/codec/legacy/ui.hpp"
#include "oe/codec/native/mod_info.hpp"
#include "oe/codec/native/toml.hpp"
#include "oe/crash/crash.hpp"
#include "oe/crash/script_errors.hpp"
#include "oe/crash/send.hpp"
#include "oe/server/map_source.hpp"
#include "oe/server/mod_config.hpp"
#include "oe/vfs/container.hpp"
#include "oe/vfs/pack.hpp"
#include "oe/vfs/path.hpp"
#include "sim_view.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>

#ifdef OE_WINDOWS_PREVIEW
#include "installed_game.hpp"
#endif
#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace oe::game {
namespace {
int startup_error(const std::string& message) {
    std::fprintf(stderr, "%s\n", message.c_str());
    drivers::show_error("OpenEmery could not start", message);
    return 1;
}

Bytes small_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in || in.tellg() <= 0 || in.tellg() > 4 * 1024 * 1024)
        return {};
    Bytes data(static_cast<std::size_t>(in.tellg()));
    in.seekg(0);
    if (!in.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size())))
        return {};
    return data;
}

fs::path game_data(fs::path root) {
    std::error_code ec;
    if (fs::is_directory(root / "Data", ec))
        root /= "Data";
    return root;
}
} // namespace

namespace {
constexpr std::string_view kPackedSuffix = " (packed)";

// What a mod says of itself: mod.toml, what it leaves out from the legacy e4mod.info. `read` gives a
// file of the mod, empty if it is not there.
template <typename Read> void describe(Mod& mod, const std::string& where, const Read& read) {
    if (auto info = codec::legacy::read_legacy_mod_info(read(std::string(codec::legacy::kLegacyModInfoFile))))
        mod.info = std::move(*info);
    std::vector<std::string> warnings;
    if (const Bytes data = read(std::string(codec::native::kModInfoFile)); !data.empty()) {
        auto info = codec::native::read_mod_info({reinterpret_cast<const char*>(data.data()), data.size()},
                                                 nullptr, &warnings);
        if (info)
            mod.info = codec::native::merge_mod_info(std::move(*info), mod.info);
        else
            warnings.push_back(info.error().message);
    }
    for (const auto& warning : warnings)
        std::fprintf(stderr, "%s: mod.toml: %s\n", where.c_str(), warning.c_str());
    if (!mod.info.icon.empty())
        mod.icon = read(vfs::parse(mod.info.icon).path);
    if (mod.icon.empty())
        mod.icon = read("e4mod.dds");
}

// A pack beside a folder of the same name would otherwise be listed twice under one name.
void mark_packed(std::vector<Mod>& mods) {
    for (auto& pack : mods) {
        if (!pack.packed || pack.info.name.ends_with(kPackedSuffix))
            continue;
        const auto stem = vfs::fold_case(utf8(pack.path.stem()));
        for (const auto& other : mods)
            if (!other.packed && !other.path.empty() && vfs::fold_case(utf8(other.path.filename())) == stem) {
                pack.info.name += kPackedSuffix;
                break;
            }
    }
}

// The name and icon a pack gives through its own e4mod.info and e4mod.dds. Opening reads the
// directory only.
bool read_pack(const fs::path& file, Mod& mod) {
    auto pack = vfs::PackMount::open(file);
    if (!pack) {
        std::fprintf(stderr, "%s: not listed: %s\n", utf8(file).c_str(), pack.error().message.c_str());
        return false;
    }
    const auto read = [&](const std::string& name) -> Bytes {
        auto data = (*pack)->read_limited(vfs::fold_case(name), 4 * 1024 * 1024);
        if (data && vfs::is_container(*data))
            data = vfs::unwrap_container(*data);
        return data ? std::move(*data) : Bytes{};
    };
    describe(mod, utf8(file), read);
    if (mod.info.name.empty())
        mod.info.name = (*pack)->folder_name();
    return true;
}
} // namespace

std::size_t Game::add_mod(const fs::path& folder) {
    std::error_code ec;
    auto absolute = fs::weakly_canonical(folder, ec);
    if (ec || absolute == base)
        return active;
    const bool packed = fs::is_regular_file(absolute, ec) &&
                        vfs::fold_case(utf8(absolute.extension())) == ".oemod";
    if (!packed && !fs::is_directory(absolute, ec))
        return active;
    for (std::size_t i = 0; i < mods.size(); ++i)
        if (mods[i].path == absolute)
            return i;
    Mod mod;
    mod.path = absolute;
    mod.packed = packed;
    if (packed) {
        if (!read_pack(absolute, mod))
            return active;
    } else {
        // The files beside each other are found whatever case they are written in.
        std::map<std::string, fs::path> top;
        for (fs::directory_iterator it(absolute, ec), end; !ec && it != end; it.increment(ec))
            top.emplace(vfs::fold_case(utf8(it->path().filename())), it->path());
        describe(mod, utf8(absolute), [&](const std::string& name) {
            const auto it = top.find(vfs::fold_case(name));
            return small_file(it != top.end() ? it->second : absolute / path_of(name));
        });
        if (mod.info.name.empty())
            mod.info.name = utf8(absolute.filename());
    }
    mods.push_back(std::move(mod));
    mark_packed(mods);
    return mods.size() - 1;
}

fs::path Game::user_mods_folder() {
    auto dir = drivers::preferences_folder("mods");
    return dir ? path_of(*dir) : fs::path();
}

void Game::discover(const fs::path& root) {
    std::error_code ec;
    base = fs::absolute(game_data(root), ec).lexically_normal();
    if (ec || base.empty()) {
        message = "Choose the installation or its Data folder.";
        return;
    }
    mods.clear();
    mods.emplace_back().info.name = "Original game";
    if (!mount(0))
        return;
    const auto install = base.parent_path();
    std::vector<fs::path> roots{install / "Mods", install / "mods"};
    if (install.parent_path().filename() == "game")
        roots.push_back(install.parent_path().parent_path() / "mods");
    if (auto own = user_mods_folder(); !own.empty())
        roots.push_back(std::move(own));
    for (auto& dir : roots) {
        ec.clear();
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
            if (!utf8(it->path().filename()).starts_with('.')) // an install in progress, old copies
                add_mod(it->path());
    }
    std::sort(mods.begin() + 1, mods.end(), [](auto& a, auto& b) { return a.info.name < b.info.name; });
}

bool Game::mount(std::size_t index) {
    vfs::Vfs next;
    for (const auto& path : {base, mods[index].path}) {
        if (path.empty())
            continue;
        auto mounted = vfs::open_mount(path);
        if (!mounted) {
            message = mounted.error().message;
            return false;
        }
        next.add_mount(next.mount_count() ? "mod1" : "base", std::move(*mounted));
    }
    const codec::legacy::FileReader read = [&](const std::string& path) -> std::optional<Bytes> {
        auto bytes = next.read(path);
        if (bytes)
            return std::move(*bytes);
        return std::nullopt;
    };
    auto xml = next.read("base:UI/Game/MainMenu/mainmenu.xml");
    if (!xml) {
        message = "Main menu missing. Choose the installed game or its Data folder.";
        return false;
    }
    auto dialog = codec::legacy::read_ui_dialog(*xml, read);
    if (!dialog) {
        message = dialog.error().message;
        return false;
    }
    home = std::move(*dialog);
    strings = codec::legacy::load_string_tables(read, "us");
    credits.clear();
    if (auto bytes = next.read("Lang/us/credits.txt"))
        credits = codec::legacy::read_credits(*bytes);
    missions.clear();
    if (auto bytes = next.read("Specs/campaign.xml")) {
        if (auto campaign = codec::legacy::read_campaign(*bytes)) {
            for (auto& m : campaign->missions) {
                if (next.exists(m.map) && next.exists(m.script))
                    missions.push_back(std::move(m));
            }
        }
    }
    std::stable_sort(missions.begin(), missions.end(), [](auto& a, auto& b) { return a.order < b.order; });
    operation = 0;
    if (index == 0) {
        const auto next_mission = std::find_if(missions.begin(), missions.end(), [&](const auto& m) {
            return !m.tutorial && !best_scores.contains(m.name);
        });
        if (next_mission != missions.end())
            operation = static_cast<std::size_t>(next_mission - missions.begin());
    }
    maps.clear();
    assets.clear();
    for (auto& name : next.list()) {
        auto key = vfs::fold_case(name);
        // Advertise the same logical name as the session, even for an unpacked native map.
        if (key.ends_with("/map.toml")) {
            name.replace(name.size() - 9, 9, ".oemap");
            key = vfs::fold_case(name);
        }
        const auto kind = codec::legacy::asset_kind(name);
        if (kind == model::AssetKind::Map || key.ends_with(".oemap")) {
            if (key.ends_with(".oemap") && std::any_of(maps.begin(), maps.end(), [&](const auto& map) {
                    return vfs::fold_case(map) == key;
                }))
                continue;
            maps.push_back(name);
        } else if (kind != model::AssetKind::Model && kind != model::AssetKind::Prototype)
            continue;
        assets.push_back(name);
    }
    freeplay = server::freeplay_maps(next, maps);
    maps.emplace_back("flat");
    assets.emplace_back("flat");
    prefs.mod = server::load_mod_config(next, viewer::mod_settings_folder(),
                                        [](const auto& s) { std::fprintf(stderr, "%s\n", s.c_str()); });
    files = std::move(next);
    active = index;
    mod_replaces_panels = codec::native::replaces_panels(files);
    std::string mod = index ? mods[index].info.name : std::string();
    if (index && !mods[index].info.version.empty())
        mod += " " + mods[index].info.version;
    crash::context("Mod", mod);
    page = Page::Home;
    message.clear();
    return true;
}

void Game::play(std::string target, std::vector<std::string> extra) {
    if (target.starts_with("--") || target == "-h") {
        message = "Choose an asset path.";
        return;
    }
    loading_map = target;
    launch = {"--graphics", "saved", "--ui-scale", std::to_string(prefs.scale),
              "--edge-scroll", kEdgeScroll[prefs.edge_scroll], "--sim"};
    if (!prefs.original_fire)
        launch.push_back("--realistic-fire");
    if (!prefs.unstuck_vehicles)
        launch.push_back("--no-unstuck");
    if (!prefs.blue_lights_full_response)
        launch.push_back("--no-full-response");
    if (!prefs.squad_always_run)
        launch.push_back("--dynamic-walk");
    if (prefs.traffic)
        launch.push_back("--traffic");
    if (prefs.audio)
        launch.push_back("--audio");
    if (!prefs.hud)
        launch.push_back("--no-hud");
    if (!prefs.vsync)
        launch.push_back("--no-vsync");
    if (uses_new_interface(prefs)) {
        launch.push_back("--new-hud");
        // Only what the player chose: the viewer takes the rest from the mod.
        std::string pictures;
        const auto kind = [&](const char* name, model::PictureSource source) {
            if (source == model::PictureSource::Unset)
                return;
            if (!pictures.empty())
                pictures += ',';
            pictures += name;
            pictures += source == model::PictureSource::Rendered ? "=rendered" : "=original";
        };
        kind("vehicles", prefs.vehicle_pictures);
        kind("people", prefs.people_pictures);
        kind("services", prefs.service_pictures);
        if (!pictures.empty()) {
            launch.push_back("--hud-pictures");
            launch.push_back(std::move(pictures));
        }
    }
    if (prefs.record) {
        launch.push_back("--record");
        launch.push_back(std::to_string(prefs.record_minutes));
    }
    launch.insert(launch.end(), extra.begin(), extra.end());
    launch.push_back(utf8(base));
    if (active)
        launch.push_back(utf8(mods[active].path));
    launch.push_back(std::move(target));
}

// Only how it looks and sounds: a replay brings its own rules, and nothing is simulated or recorded.
void Game::play_replay(std::string target, const std::string& path, const std::vector<std::size_t>& used) {
    if (target.starts_with("--") || target == "-h") {
        message = "Choose an asset path.";
        return;
    }
    loading_map = target;
    launch = {"--graphics", "saved", "--ui-scale", std::to_string(prefs.scale), "--studio", path};
    if (prefs.audio)
        launch.push_back("--audio");
    if (!prefs.vsync)
        launch.push_back("--no-vsync");
    launch.push_back(utf8(base));
    for (const std::size_t i : used)
        if (i && i < mods.size())
            launch.push_back(utf8(mods[i].path));
    launch.push_back(std::move(target));
}

// Pictures for the menus (Backdrops): this program once more, as oe-viewer without a window.
int render_picture(int argc, char** argv) {
    viewer::Session session;
    const std::vector<std::string> arguments(argv + 2, argv + argc);
    return viewer::run(arguments, session);
}

// Started from Explorer, the Finder or a menu, stderr goes nowhere: then it gets a log file beside the
// preferences. The logs of the last starts are kept.
fs::path open_log(const fs::path& folder) {
    const auto log = folder / "OpenEmery.log";
#ifdef _WIN32
    crash::rotate_log(log);
    const bool opened = _wfreopen(log.c_str(), L"w", stderr) != nullptr;
#else
    struct stat out{}, nowhere{};
    if (fstat(STDERR_FILENO, &out) == 0 &&
        (stat("/dev/null", &nowhere) != 0 || !S_ISCHR(out.st_mode) || out.st_rdev != nowhere.st_rdev))
        return {};
    crash::rotate_log(log);
    const bool opened = std::freopen(log.c_str(), "w", stderr) != nullptr;
#endif
    if (!opened)
        return {};
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    return log;
}

int start(int argc, char** argv) {
    if (argc > 2 && std::string_view(argv[1]) == "--render")
        return render_picture(argc, argv);
    Game game;
    game.program = path_of(argv[0]);
    std::error_code program_error; // a bare name is found again the way it was found now
    if (game.program.has_parent_path())
        game.program = fs::absolute(game.program, program_error);
    game.load_preferences();
    std::string page_arg;
    std::vector<std::string> positional;
    for (int i = 1; i < argc; ++i) {
        std::string_view a = argv[i];
        if (a == "--help" || a == "-h") {
            std::puts("oe-game [--legacy-ui] [--screenshot <file.png>] [--page <name>] [game directory [mod folders...]]");
            return 0;
        }
        if (a == "--legacy-ui") {
            game.legacy_ui = true;
        } else if (a == "--screenshot" && i + 1 < argc) {
            game.screenshot = argv[++i];
        } else if (a == "--page" && i + 1 < argc) {
            page_arg = argv[++i];
        } else {
            positional.emplace_back(a);
        }
    }
    if (!game.file.empty() && game.screenshot.empty()) {
        const auto folder = game.file.parent_path();
        crash::install({.name = "OpenEmery",
                        .folder = folder / "crashes",
                        .log = open_log(folder),
                        .arguments = {argv, argv + argc}});
        crash::always_send_script_errors(game.prefs.send_script_errors);
    }
    if (!positional.empty())
        game.base = path_of(positional[0]);
    else if (const char* dir = std::getenv("OE_GAME_DIR"))
        game.base = path_of(dir);
#ifdef OE_WINDOWS_PREVIEW
    else if (auto folder = windows::installed_game(); !folder.empty())
        game.base = std::move(folder);
#endif
    if (!game.base.empty()) {
        game.discover(game.base);
        if (game.page == Page::Home) {
            for (std::size_t i = 1; i < positional.size(); ++i)
                game.add_mod(path_of(positional[i]));
            if (!positional.empty() && game.screenshot.empty())
                game.save_preferences();
        }
    }
    if (!page_arg.empty() && game.page == Page::Home) {
        if (page_arg == "home") game.page = Page::Home;
        else if (page_arg == "mods") game.page = Page::Mods;
        else if (page_arg == "campaign") game.page = Page::Campaign;
        else if (page_arg == "freeplay") game.page = Page::Freeplay;
        else if (page_arg == "credits") game.page = Page::Credits;
        else if (page_arg == "quit") game.page = Page::Quit;
        else if (page_arg == "network") game.page = Page::Network;
        else if (page_arg == "host") game.page = Page::Host;
        else if (page_arg == "direct") game.page = Page::Direct;
        else if (page_arg == "loading") {
            if (positional.size() > 1) game.mount(game.add_mod(path_of(positional[1])));
            game.show_loading = true;
        }
        else if (page_arg == "bug") game.page = Page::Bug;
        else if (page_arg == "pause") game.show_pause = true;
        else if (page_arg == "bug-picture") game.show_bug = true;
        else if (page_arg == "script-errors") game.show_script_errors = true;
        else if (page_arg == "settings" || page_arg == "settings:game") { game.page = Page::Settings; game.initial_tab = 0; }
        else if (page_arg == "settings:graphics") { game.page = Page::Settings; game.initial_tab = 1; }
        else if (page_arg == "settings:audio" || page_arg == "settings:sound") { game.page = Page::Settings; game.initial_tab = 2; }
        else if (page_arg == "settings:mods") { game.page = Page::Settings; game.initial_tab = 3; }
        else if (page_arg == "settings:studio") { game.page = Page::Settings; game.initial_tab = 4; }
        else if (page_arg == "settings:controls") { game.page = Page::Settings; game.initial_tab = kControlsTab; }
        else if (page_arg == "studio" && !game.legacy_ui) game.page = Page::Studio;
        else if (page_arg == "settings:interface" || page_arg == "mod-interface") {
            if (positional.size() > 1) // with the first mod given in use
                game.mount(game.add_mod(path_of(positional[1])));
            if (page_arg == "mod-interface") {
                game.show_interface_question = true;
            } else {
                game.page = Page::Settings;
                game.initial_tab = 0;
                game.show_interface_settings = true;
            }
        }
    }
    if (!game.screenshot.empty()) {
        drivers::RendererConfig config;
        config.window = true;
        config.hidden_window = true;
        config.debug_ui = game.legacy_ui;
        config.msaa_samples = 1;
        config.width = static_cast<std::uint32_t>(game.prefs.width);
        config.height = static_cast<std::uint32_t>(game.prefs.height);
        auto gpu = drivers::Renderer::create(config);
        if (!gpu) {
            std::fprintf(stderr, "%s\n", gpu.error().message.c_str());
            return 1;
        }
        if (!game.legacy_ui) {
            Frontend frontend(game);
            if (game.show_loading) {
                viewer::AssetLoader loader(game.files, 2);
                viewer::GpuAssets assets(**gpu, loader);
                ModernLoading loading(frontend);
                loading.open(**gpu, loader, assets);
                game.loading_title = "Free play";
                const auto picture = loading.capture({"Placing the units", {}, 0.75f}, 1.2);
                loading.close();
                const auto saved = picture ? frontend.save(*picture) : Result<void>(make_error(picture.error().message));
                if (!saved)
                    std::fprintf(stderr, "%s\n", saved.error().message.c_str());
                return saved ? 0 : 1;
            }
            frontend.bind(**gpu);
            if (game.show_pause) {
                PauseMenu page(frontend);
                game.loading_title = "Free play";
                page.open(**gpu, false);
                page.frame({}, static_cast<std::uint32_t>(game.prefs.width), static_cast<std::uint32_t>(game.prefs.height));
                render::FrameParams frame;
                frame.ui = &page.list();
                const auto picture = (*gpu)->draw_to_image(frame, {}, frontend.pixel_width(), frontend.pixel_height());
                const bool saved = picture && frontend.save(*picture);
                page.close();
                return saved ? 0 : 1;
            }
            if (game.show_bug) { // with a made-up picture, to see the page
                model::Image view{1920, 1200, {}};
                for (std::uint32_t i = 0; i < 1920u * 1200u; ++i)
                    view.rgba.insert(view.rgba.end(), {static_cast<std::uint8_t>(i % 1920 / 8),
                                                       static_cast<std::uint8_t>(i / 1920 / 5), 90, 255});
                frontend.begin();
                frontend.bug.open(frontend, std::move(view));
                frontend.bug.draw(frontend);
                const auto picture = frontend.capture();
                return picture && frontend.save(*picture) ? 0 : 1;
            }
            if (game.show_script_errors) { // two of them, to see the page
                constexpr std::string_view kCode =
                    "bool VcmdSiren::CheckPossible(GameObject *Caller)\n{\n    if (!Caller->IsValid())\n"
                    "        return false;\n    Vehicle v(Caller);\n    GameObject *crew = 0;\n"
                    "    crew->GetName();\n    return true;\n}\n";
                for (int i = 0; i < 24; ++i)
                    crash::script_error({"mod:Scripts/Game/Command/VcmdSiren.script", 7,
                                         "Error: illegal pointer to class object crew", "CheckPossible", {}},
                                        [&] { return crash::code_around(kCode, 7); });
                crash::script_error({"mod:Scripts/Game/Command/DummyHoseCommands.script", 0,
                                     "the interpreter rejected the script without saying why", {}, {}}, {});
                PauseMenu page(frontend);
                page.take_script_errors();
                frontend.begin();
                page.script_errors();
                const auto picture = frontend.capture();
                return picture && frontend.save(*picture) ? 0 : 1;
            }
            modern_menu(frontend);
            return game.quit ? 0 : 1;
        }
        Menu menu(game, **gpu);
        menu.draft = game.prefs;
        menu.tab = game.initial_tab;
        menu.run();
        return game.quit ? 0 : 1;
    }
    auto window = drivers::create_window("OpenEmery", game.prefs.width, game.prefs.height);
    if (!window)
        return startup_error(window.error().message);
    game.window = *window;
    if (game.prefs.fullscreen)
        drivers::configure_window(**window, true, 0, 0);
    Frontend frontend(game);
    crash::test_point();
    while (!game.quit) {
        {
            drivers::RendererConfig config;
            config.shared_window = game.window;
            config.debug_ui = game.legacy_ui;
            config.msaa_samples = 1;
            auto gpu = drivers::Renderer::create(config);
            if (!gpu)
                return startup_error(gpu.error().message);
            if (game.legacy_ui) {
                Menu(game, **gpu).run();
            } else {
                frontend.bind(**gpu);
                modern_menu(frontend);
                frontend.release();
            }
        }
        if (game.quit || game.launch.empty())
            continue;
        crash::begin_script_errors();
        crash::context("Map", game.launch.back());
        viewer::Session session;
        game.report = {};
        if (game.page == Page::Briefing) {
            session.campaign = &game.report;
            session.deployment.swap(game.deployment);
        }
        session.window = game.window;
        session.program = utf8(game.program);
        session.mounts = &game.files;
        session.master = game.prefs.master;
        session.volume = game.prefs.volume;
        session.doppler = game.prefs.doppler;
        session.keys = game.prefs.keys;
        ModernLoading loading(frontend);
        PauseMenu pause(frontend);
        if (game.legacy_ui) {
            session.lobby = [&game](auto& renderer, auto& client, auto& lan) {
                return lobby(game, renderer, client, lan);
            };
            session.wait_setup = [&game](auto& renderer, const auto& poll) {
                return wait_setup(game, renderer, poll);
            };
            session.confirm_mismatch = [&game](auto& renderer, const std::string& reason) {
                return confirm_mismatch(game, renderer, reason);
            };
        } else {
            // The viewer opens the loading screen first: it lends the frontend its renderer.
            session.loading = &loading;
            session.menu = &pause;
            session.lobby = [&frontend](auto&, auto& client, auto& lan) { return modern_lobby(frontend, client, lan); };
            session.wait_setup = [&loading](auto&, const auto& poll) { return loading.wait(poll); };
            session.confirm_mismatch = [&frontend](auto&, const std::string& reason) {
                return modern_confirm(frontend, reason);
            };
        }
        if (game.internet.helper) {
            session.bridge = game.internet.bridge;
            session.publish = [&game](std::uint16_t port, const std::string& pin, const std::string& map) {
                return game.internet.helper->send(
                    {"publish", std::to_string(port), pin, std::to_string(net::kProtocolVersion), map});
            };
        }
        game.message.clear();
        const bool from_studio = game.page == Page::Studio;
        if (viewer::run(game.launch, session) != 0) {
            game.message = session.error.empty() ? "Could not start. Check the game folder and settings."
                                                 : session.error;
        }
        crash::save_script_errors(); // how often each came
        crash::context("Map", "");
        crash::context("View", "");
        game.internet.drain = {}; // stop reading before the helper is destroyed
        game.internet = {};
        game.quit = game.quit || session.quit;
        if (std::find(game.launch.begin(), game.launch.end(), "--size") != game.launch.end())
            drivers::configure_window(*game.window, game.prefs.fullscreen, game.prefs.width,
                                      game.prefs.height);
        game.launch.clear();
        game.page = from_studio ? Page::Studio : Page::Home;
        if (game.report.status.active) {
            game.page = Page::Debriefing;
            const auto& m = game.missions[game.operation];
            if (!game.active && game.report.status.result == sim::MissionResult::Succeeded) {
                auto& best = game.best_scores[m.name];
                best = std::max(best, static_cast<int>(std::lround(
                    std::clamp(game.report.status.rating, 0.f, 1.f) * 100.f)));
                game.save_preferences();
            }
        }
        game.prefs.graphics = render::load_graphics_settings(game.graphics_file).settings;
    }
    return 0;
}
} // namespace oe::game

int main(int argc, char** argv) {
    return oe::game::start(argc, argv);
}
