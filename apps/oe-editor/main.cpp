// oe-editor: the editor of OpenEmery (docs/editor.md, plan in docs/editor-plan.md).
//
//   oe-editor [options] [<game dir> [mod dir...] [<model or prototype in vfs>]]
//
// The last mod dir is the open mod (a project, or a legacy mod folder to look through).

#include "crash_log.hpp"
#include "editor_app.hpp"
#include "log.hpp"

#include "oe/codec/image/image.hpp"
#include "oe/drivers/renderer.hpp"
#include "oe/editor/preferences.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

void usage() {
    std::fputs(R"(usage: oe-editor [options] [<game dir> [mod dir...] [<path in vfs>]]

The game dir is the install folder or its Data folder; mod dirs are mounted over it in order.
The last mod dir is opened as the mod; without a game dir, the last one given is used.
A path ending in .v3o or .e4p (for example mod:Models/...) is shown in the viewport.

options:
  --size <w>x<h>         window size (default: as last closed)
  --config-dir <dir>     keep the layout, preferences and crash log there, not in the user's folder
  --frames <n>           quit after n frames
  --hidden               show no window; keeps nothing unless --config-dir is given
  --test-document <file> open (or start) a test document: a list of markers, to try editing, undo
                         and recovery until maps open
  --test-edits           with --test-document: make a few edits at the start
  --project <dir>        open this mod project or legacy mod folder
  --search <text>        start the asset browser with this search
  --kinds <list>         and these kinds: prototype,model,texture,sound,map
  --select-asset <path>  and this asset selected
  --screenshot <png>     --hidden, and save a picture of the whole window after the frames (default 5),
                         or later, once the viewport's shadows are complete
)",
               stderr);
}

std::filesystem::path to_path(const std::string& utf8) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

std::string to_utf8(const std::filesystem::path& path) {
    const std::u8string s = path.u8string();
    return std::string(reinterpret_cast<const char*>(s.data()), s.size());
}

struct Options {
    std::string screenshot, config_dir, test_document;
    std::string project, search, kinds, select_asset;
    bool test_edits = false;
    std::uint32_t width = 0, height = 0;
    int frames = 0; // 0: until closed
    bool hidden = false;
    std::vector<std::string> positional;
};

bool parse(int argc, char** argv, Options& opt) {
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const bool has_value = i + 1 < argc;
        if (a == "--screenshot" && has_value) {
            opt.screenshot = argv[++i];
            opt.hidden = true;
        } else if (a == "--config-dir" && has_value) {
            opt.config_dir = argv[++i];
        } else if (a == "--frames" && has_value) {
            opt.frames = std::atoi(argv[++i]);
            if (opt.frames <= 0) {
                return false;
            }
        } else if (a == "--hidden") {
            opt.hidden = true;
        } else if (a == "--test-document" && has_value) {
            opt.test_document = argv[++i];
        } else if (a == "--test-edits") {
            opt.test_edits = true;
        } else if (a == "--project" && has_value) {
            opt.project = argv[++i];
        } else if (a == "--search" && has_value) {
            opt.search = argv[++i];
        } else if (a == "--kinds" && has_value) {
            opt.kinds = argv[++i];
        } else if (a == "--select-asset" && has_value) {
            opt.select_asset = argv[++i];
        } else if (a == "--size" && has_value) {
            if (std::sscanf(argv[++i], "%ux%u", &opt.width, &opt.height) != 2 || opt.width < 320 ||
                opt.height < 240 || opt.width > 16384 || opt.height > 16384) {
                return false;
            }
        } else if (a.starts_with("--") || a == "-h") {
            return false;
        } else {
            opt.positional.push_back(a);
        }
    }
    if (opt.hidden && opt.frames == 0) {
        opt.frames = 5; // nobody can close a hidden window; the layout settles in a few frames
    }
    return true;
}

} // namespace

int main(int argc, char** argv) {
    using namespace oe;
    using editor_app::Log;

    Options opt;
    if (!parse(argc, argv, opt)) {
        usage();
        return 2;
    }

    // The model or prototype is the last argument, if it looks like one; the rest are folders.
    std::string model_path;
    if (opt.positional.size() > 1) {
        const std::string last = vfs::fold_case(opt.positional.back());
        if (last.ends_with(".v3o") || last.ends_with(".e4p")) {
            model_path = opt.positional.back();
            opt.positional.pop_back();
        }
    }
    vfs::Vfs files;
    for (std::size_t i = 0; i < opt.positional.size(); ++i) {
        std::filesystem::path dir = to_path(opt.positional[i]);
        if (i == 0 && std::filesystem::is_directory(dir / "Data")) {
            dir /= "Data";
        }
        auto mount = vfs::DirectoryMount::open(dir);
        if (!mount) {
            std::fprintf(stderr, "%s\n", mount.error().message.c_str());
            return 1;
        }
        files.add_mount(i == 0 ? "base" : "mod" + std::to_string(i), std::move(*mount));
    }

    // What is remembered between runs. A hidden run keeps nothing, so that a check leaves the
    // user's layout alone.
    std::filesystem::path config;
    if (!opt.config_dir.empty()) {
        config = to_path(opt.config_dir);
        std::error_code ignored;
        std::filesystem::create_directories(config, ignored);
    } else if (!opt.hidden) {
        if (auto folder = drivers::preferences_folder("oe-editor")) {
            config = to_path(*folder);
        } else {
            std::fprintf(stderr, "nothing will be remembered: %s\n", folder.error().message.c_str());
        }
    }
    editor::Preferences preferences;
    if (!config.empty()) {
        editor_app::install_crash_log(config / "crash.log");
        preferences = editor::load_preferences(config / "preferences.ini");
    }

    drivers::RendererConfig renderer_config;
    renderer_config.title = "oe-editor";
    renderer_config.width = opt.width ? opt.width : preferences.window_width;
    renderer_config.height = opt.height ? opt.height : preferences.window_height;
    renderer_config.debug_ui = true;
    renderer_config.editor_ui = true;
    renderer_config.hidden_window = opt.hidden;
    if (!config.empty()) {
        renderer_config.ui_settings_file = to_utf8(config / "layout.ini");
    }
    auto renderer = drivers::Renderer::create(renderer_config);
    if (!renderer) {
        std::fprintf(stderr, "cannot start the renderer: %s\n", renderer.error().message.c_str());
        return 1;
    }
    drivers::Renderer& gpu = **renderer;

    Log log;
    log.add("oe-editor on " + gpu.backend());
    viewer::AssetLoader loader(files, 1);
    viewer::GpuAssets assets(gpu, loader);
    viewer::Scene scene;
    const viewer::ViewOptions view;
    if (!model_path.empty()) {
        if (auto loaded = viewer::load_model_view(loader, assets, gpu, model_path, view, scene); !loaded) {
            log.add(model_path + ": " + loaded.error().message);
            model_path.clear();
        } else {
            log.add("showing " + model_path);
        }
    }
    if (model_path.empty()) {
        scene.apply_view_options(view);
    }
    for (const auto& note : scene.notes) {
        log.add(note);
    }
    for (const auto& warning : loader.warnings()) {
        log.add("warning: " + warning);
    }

    // What the asset browser shows: the game (as given, or as last time), the mods under the open
    // one, and the open one.
    editor_app::WorkspaceSetup setup;
    if (!config.empty()) {
        setup.cache_root = config / "cache";
    }
    std::filesystem::path project_folder =
        opt.project.empty() ? std::filesystem::path() : to_path(opt.project);
    for (std::size_t i = 1; i < opt.positional.size(); ++i) {
        setup.below.push_back(to_path(opt.positional[i]));
    }
    if (project_folder.empty() && !setup.below.empty()) {
        project_folder = setup.below.back();
        setup.below.pop_back();
    }
    editor::Preferences saved = preferences;
    if (!opt.positional.empty()) {
        setup.base = to_path(opt.positional.front());
    } else if (!preferences.game_dir.empty()) {
        setup.base = to_path(preferences.game_dir);
    }
    if (!setup.base.empty() && std::filesystem::is_directory(setup.base / "Data")) {
        setup.base /= "Data";
    }
    if (std::error_code error; !setup.base.empty() && std::filesystem::is_directory(setup.base, error)) {
        preferences.game_dir = to_utf8(std::filesystem::absolute(setup.base, error));
    } else {
        setup.base.clear();
    }

    editor_app::EditorApp app(gpu, scene, preferences, log, model_path, setup);
    if (!project_folder.empty()) {
        if (const std::string error = app.open_mod(project_folder); !error.empty()) {
            log.add(to_utf8(project_folder) + ": " + error);
        }
    }
    app.start();
    if (!opt.search.empty()) {
        app.assets().set_query(opt.search);
    }
    if (!opt.kinds.empty()) {
        unsigned mask = 0;
        constexpr const char* kNames[] = {"prototype", "model", "texture", "sound", "map"};
        for (unsigned k = 0; k < std::size(kNames); ++k) {
            if (opt.kinds.find(kNames[k]) != std::string::npos) {
                mask |= 1u << k;
            }
        }
        app.assets().set_kinds(mask);
    }
    if (!opt.select_asset.empty()) {
        app.assets().select(opt.select_asset);
    }
    if (!opt.search.empty() || !opt.kinds.empty() || !opt.select_asset.empty()) {
        app.show_assets();
    }
    if (!opt.test_document.empty()) {
        app.open_test_document(to_path(opt.test_document));
    }
    if (opt.test_edits) {
        app.make_test_edits();
    }
    const auto save_preferences = [&] {
        if (config.empty()) {
            return;
        }
        if (auto r = editor::save_preferences(config / "preferences.ini", preferences); !r) {
            log.add(r.error().message);
        }
        saved = preferences;
    };

    const auto start = std::chrono::steady_clock::now();
    double last_time = 0;
    int status = 0;
    for (int frame = 0; !app.quit_requested(); ++frame) {
        drivers::InputFrame input;
        gpu.poll_input(input);
        if (input.quit) {
            if (opt.hidden) {
                break; // nobody could answer; unsaved changes are offered again next time
            }
            app.request_quit();
        }
        // A hidden run is a check: its time steps by the frame, so that it repeats.
        const double time =
            opt.hidden ? frame / 60.0
                       : std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        const float dt = static_cast<float>(std::min(time - last_time, 0.1));
        last_time = time;
        gpu.debug_ui_begin();
        app.frame(time, dt);
        // A picture also waits (for a while) until the viewport and the asset browser are complete.
        const bool complete = opt.screenshot.empty() || app.view_settled() ||
                              std::chrono::steady_clock::now() - start > std::chrono::seconds(180);
        if (opt.hidden && !opt.screenshot.empty() && !complete) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10)); // the workers have the work
        }
        const bool last = opt.frames > 0 && frame + 1 >= opt.frames && complete;
        if (opt.hidden) {
            const auto picture = gpu.ui_to_image();
            if (!picture) {
                std::fprintf(stderr, "cannot draw: %s\n", picture.error().message.c_str());
                status = 1;
                break;
            }
            if (last && !opt.screenshot.empty()) {
                const auto png = codec::image::write_png(*picture);
                std::ofstream out(to_path(opt.screenshot), std::ios::binary);
                if (png) {
                    out.write(reinterpret_cast<const char*>(png->data()),
                              static_cast<std::streamsize>(png->size()));
                }
                out.close();
                if (!png || !out) {
                    std::fprintf(stderr, "cannot write %s\n", opt.screenshot.c_str());
                    status = 1;
                }
            }
        } else if (auto drawn = gpu.draw_ui(); !drawn) {
            std::fprintf(stderr, "cannot draw: %s\n", drawn.error().message.c_str());
            status = 1;
            break;
        }
        // Panels are saved as they are toggled; the window's size when the editor closes.
        editor::Preferences panels = preferences;
        panels.window_width = saved.window_width;
        panels.window_height = saved.window_height;
        if (panels != saved) {
            save_preferences();
        }
        if (last) {
            break;
        }
    }
    save_preferences();
    return status;
}
