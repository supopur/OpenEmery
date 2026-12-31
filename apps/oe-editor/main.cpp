// oe-editor: the editor of OpenEmery (docs/editor.md, plan in docs/editor-plan.md).
//
//   oe-editor [options] [<game dir> [mod dir...] [<model or prototype in vfs>]]
//
// The last mod dir is the open mod (a project, or a legacy mod folder to look through).

#include "editor_app.hpp"
#include "log.hpp"
#include "ui_script.hpp"

#include "oe/codec/image/image.hpp"
#include "oe/codec/legacy/asset_refs.hpp"
#include "oe/drivers/renderer.hpp"
#include "oe/editor/preferences.hpp"
#include "oe/render/graphics_settings.hpp"
#include "oe/vfs/path.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifdef OE_WINDOWS_PREVIEW
#include "installed_game.hpp"
#endif

namespace {

void usage() {
    std::fputs(R"(usage: oe-editor [options] [<game dir> [mod dir...] [<path in vfs>]]

The game dir is the install folder or its Data folder; mod dirs are mounted over it in order.
The last mod dir is opened as the mod; without a game dir, the last one given is used.
A model or prototype path (including .oeproto.toml) is shown in the viewport.

options:
  --size <w>x<h>         window size (default: as last closed)
  --config-dir <dir>     keep the layout, preferences and crash reports there, not in the user's folder
  --frames <n>           quit after n frames
  --hidden               show no window; keeps nothing unless --config-dir is given
  --test-document <file> open (or start) a test document: a list of markers, to try editing, undo
                         and recovery until maps open
  --test-edits           with --test-document: make a few edits at the start
  --project <dir>        open this mod project or legacy mod folder
  --map <path>           open this map (for example Maps/freeplay.e4m)
  --select <words>       with --map: select the first thing the search finds, and frame it
  --check-maps           --hidden, and open every map of the mod and the game in turn, point at
                         everything on it and report what cannot be picked; --map checks only that one
  --ui-script <file>     click and type as the file says (ui_script.hpp), then quit; fails on stderr
  --benchmark <seconds>  with --map: once it is loaded, turn the camera that long, first as opened, then with
                         the whole map in view, without vsync; print the frame times and quit
  --benchmark-edit       with --map: without vsync, drag one object, many and all of them, then build
                         an edited scene and undo and redo all of it; print the frame times of each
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
    std::string map, select;
    std::string ui_script;
    bool check_maps = false, benchmark_edit = false;
    int benchmark = 0;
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
        } else if (a == "--map" && has_value) {
            opt.map = argv[++i];
        } else if (a == "--select" && has_value) {
            opt.select = argv[++i];
        } else if (a == "--ui-script" && has_value) {
            opt.ui_script = argv[++i];
        } else if (a == "--benchmark" && has_value) {
            opt.benchmark = std::atoi(argv[++i]);
            if (opt.benchmark <= 0) {
                return false;
            }
        } else if (a == "--benchmark-edit") {
            opt.benchmark_edit = true;
        } else if (a == "--check-maps") {
            opt.check_maps = true;
            opt.hidden = true;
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

bool save_png(const oe::model::Image& picture, const std::string& file) {
    const auto png = oe::codec::image::write_png(picture);
    std::ofstream out(to_path(file), std::ios::binary);
    if (png) {
        out.write(reinterpret_cast<const char*>(png->data()), static_cast<std::streamsize>(png->size()));
    }
    out.close();
    return png && out;
}

// Opens every map in turn and points at everything on it. One line per map on stdout, flushed before
// the map is opened, so that a crash names it.
int check_maps(oe::drivers::Renderer& gpu, oe::editor_app::EditorApp& app, const std::string& only) {
    using Clock = std::chrono::steady_clock;
    double time = 0;
    bool closed = false;
    const auto step = [&] {
        oe::drivers::InputFrame input;
        gpu.poll_input(input);
        closed = closed || input.quit;
        gpu.debug_ui_begin();
        app.frame(time, 1.0f / 60);
        time += 1.0 / 60;
        if (const auto picture = gpu.ui_to_image(); !picture) {
            std::fprintf(stderr, "cannot draw: %s\n", picture.error().message.c_str());
            closed = true;
        }
    };
    for (int i = 0; i < 6000 && !app.assets_listed() && !closed; ++i) {
        step();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    const std::vector<std::string> maps = only.empty() ? app.map_paths() : std::vector<std::string>{only};
    std::printf("%zu maps\n", maps.size());
    int failed = maps.empty() ? 1 : 0;
    for (const std::string& path : maps) {
        if (closed) {
            return 1;
        }
        std::printf("%s ... ", path.c_str());
        std::fflush(stdout);
        const auto start = Clock::now();
        app.open_map(path);
        if (app.view_path() != path) {
            std::printf("FAILED: cannot be read\n");
            ++failed;
            continue;
        }
        while (!app.view_loaded() && !closed && Clock::now() - start < std::chrono::minutes(10)) {
            step();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        for (int i = 0; i < 5 && !closed; ++i) {
            step(); // drawn, listed and inspected
        }
        if (!app.view_loaded() || !app.view() || !app.view()->document()) {
            std::printf("FAILED: not loaded\n");
            ++failed;
            continue;
        }
        const double loaded = std::chrono::duration<double>(Clock::now() - start).count();
        for (const auto& element : app.view()->document()->elements()) {
            static_cast<void>(app.view()->document()->properties(element.id));
        }
        const oe::editor_app::MapCheck result = app.view()->check();
        std::printf("%s: %zu things, %zu objects, %zu not pickable, loaded in %.1f s\n",
                    result.failures.empty() ? "ok" : "FAILED", result.elements, result.objects,
                    result.failures.size(), loaded);
        for (std::size_t i = 0; i < result.failures.size() && i < 10; ++i) {
            std::printf("    %s\n", result.failures[i].c_str());
        }
        failed += result.failures.empty() ? 0 : 1;
        // And everything at once, from far above.
        app.view()->frame_all();
        step();
    }
    std::printf("%zu maps checked, %d failed\n", maps.size(), failed);
    return failed ? 1 : 0;
}

// --benchmark-edit: what editing costs, in the frames the user would see. Each phase prints its
// frame times and the time the edit itself took on the main thread.
int benchmark_edit(oe::drivers::Renderer& gpu, oe::editor_app::EditorApp& app, const std::string& map) {
    using Clock = std::chrono::steady_clock;
    using oe::editor::ElementId;
    using oe::editor_app::Action;
    const auto ms = [](Clock::duration d) { return std::chrono::duration<double, std::milli>(d).count(); };
    bool closed = false, drawn = true;
    const auto begun = Clock::now();
    auto last = begun;
    const auto step = [&] {
        oe::drivers::InputFrame input;
        gpu.poll_input(input);
        closed = closed || input.quit;
        app.pinch(input.pinch);
        if (!input.dropped.empty()) {
            std::vector<std::filesystem::path> files;
            for (const std::string& file : input.dropped) {
                files.emplace_back(std::u8string(file.begin(), file.end()));
            }
            app.drop_files(std::move(files));
        }
        app.motion(input.mouse_dx, input.mouse_dy);
        const auto now = Clock::now();
        const float dt = static_cast<float>(std::min(std::chrono::duration<double>(now - last).count(), 0.1));
        last = now;
        gpu.debug_ui_begin();
        app.frame(std::chrono::duration<double>(now - begun).count(), dt);
        if (auto r = gpu.draw_ui(); !r) {
            std::fprintf(stderr, "cannot draw: %s\n", r.error().message.c_str());
            drawn = false;
            closed = true;
        }
    };
    app.open_map(map);
    while (!closed && !(app.view_settled() && app.tools()) &&
           Clock::now() - begun < std::chrono::minutes(10)) {
        step();
    }
    if (closed || !app.tools()) {
        std::fputs("the map did not load\n", stderr);
        return 1;
    }
    for (int i = 0; i < 120; ++i) {
        step();
    }
    oe::editor_app::MapView& view = *app.view();
    oe::editor::MapDocument& document = *view.document();
    oe::editor::MapEdit& edit = app.tools()->edit();
    std::printf("%s: %zu objects\n", map.c_str(), app.object_count());

    // Runs `frames` frames, `work` before each; prints what they took.
    const auto phase = [&](const char* name, int frames, const std::function<void(int)>& work) {
        std::vector<double> frame, edits;
        for (int i = 0; i < 10 && !closed; ++i) {
            step();
        }
        auto previous = Clock::now();
        for (int i = 0; i < frames && !closed; ++i) {
            const auto t0 = Clock::now();
            if (work) {
                work(i);
            }
            edits.push_back(ms(Clock::now() - t0));
            step();
            const auto now = Clock::now();
            frame.push_back(ms(now - previous));
            previous = now;
        }
        if (frame.empty()) {
            return;
        }
        const auto summary = [](std::vector<double>& v, double& mean, double& p99, double& worst) {
            std::sort(v.begin(), v.end());
            double sum = 0;
            for (const double x : v) {
                sum += x;
            }
            mean = sum / static_cast<double>(v.size());
            p99 = v[v.size() * 99 / 100];
            worst = v.back();
        };
        double mean, p99, worst, emean, ep99, eworst;
        summary(frame, mean, p99, worst);
        summary(edits, emean, ep99, eworst);
        std::printf(
            "%-28s %4zu frames: mean %6.2f ms, p99 %6.2f, max %7.2f | edit mean %5.2f ms, max %6.2f\n", name,
            frame.size(), mean, p99, worst, emean, eworst);
        std::fflush(stdout);
    };

    // The objects nearest the middle of the view.
    const oe::Vec3 middle = view.scene().camera.pivot;
    std::vector<std::pair<float, ElementId>> near;
    for (const auto& e : document.elements()) {
        if (oe::editor::is_object_layer(e.layer)) {
            const float dx = e.position.x - middle.x, dy = e.position.y - middle.y;
            near.emplace_back(dx * dx + dy * dy, e.id);
        }
    }
    std::sort(near.begin(), near.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    const auto select = [&](std::size_t count) {
        std::vector<ElementId> ids;
        for (std::size_t i = 0; i < std::min(count, near.size()); ++i) {
            ids.push_back(near[i].second);
        }
        document.selection().assign(ids, ids.empty() ? ElementId{} : ids.front());
    };
    // One drag, from the frame that takes hold to the frames after letting go.
    const auto drag = [&](const char* name, std::size_t count, int frames) {
        select(count);
        double grabbed = 0, released = 0, applying = 0, syncing = 0;
        std::size_t held = 0;
        phase(name, frames + 12, [&](int i) {
            const auto a = Clock::now();
            if (i == 0) {
                if (edit.begin_gesture("Move")) {
                    std::vector<ElementId> ids;
                    for (const auto& c : edit.gesture_objects()) {
                        ids.push_back(c.id);
                    }
                    held = ids.size();
                    view.begin_drag(ids);
                }
                grabbed = ms(Clock::now() - a);
            } else if (i <= frames) {
                const float t = static_cast<float>(i) * 0.05f;
                edit.apply_gesture({{std::sin(t) * 400, (1 - std::cos(t)) * 400, 0}});
                const auto b = Clock::now();
                view.sync();
                applying += ms(b - a);
                syncing += ms(Clock::now() - b);
            } else if (i == frames + 1) {
                edit.end_gesture();
                view.end_drag();
                released = ms(Clock::now() - a);
            }
        });
        std::printf("%-28s %zu held; per frame: document %.2f ms, viewport %.2f ms; taking hold %.2f ms, "
                    "letting go %.2f ms\n",
                    name, held, applying / frames, syncing / frames, grabbed, released);
        phase("  and undone", 20, [&](int i) {
            if (i == 0) {
                edit.history().undo();
                view.sync();
            }
        });
    };

    phase("still", 300, {});
    phase("camera turning", 300, [&](int) { view.scene().camera.orbit(0.004f, 0); });
    select(1);
    phase("one selected", 200, {});
    drag("drag 1", 1, 300);
    drag("drag 100", 100, 200);
    drag("drag 1000", 1000, 200);
    select(near.size());
    phase("all selected", 200, {});
    drag("drag all", near.size(), 100);

    // A scene: place, paste, move, turn, scale, delete; then all of it undone and redone.
    document.selection().clear();
    edit.history().clear();
    select(100);
    const std::string hundred = edit.copy();
    const auto initial = app.object_count();
    int did = 0;
    constexpr const char* kEdits[] = {"paste 100", "move", "rotate", "duplicate", "scale", "delete"};
    double worst[6] = {}, total[6] = {}, drawing[6] = {};
    phase("build a scene", 120, [&](int i) {
        const auto begin = Clock::now();
        const oe::Vec3 at{middle.x + static_cast<float>(i % 10) * 300,
                          middle.y + static_cast<float>(i / 10) * 300, middle.z};
        switch (i % 6) {
        case 0:
            did += edit.paste(hundred, at).ok();
            break;
        case 1:
            did += edit.transform({{200, 100, 0}}, "Move");
            break;
        case 2:
            did += edit.transform({{}, {0, 0, 1}, 0.4f, {1, 1, 1}}, "Rotate");
            break;
        case 3:
            did += edit.duplicate({400, 0, 0});
            break;
        case 4:
            did += edit.transform({{}, {0, 0, 1}, 0, {1.1f, 1.1f, 1.1f}}, "Scale");
            break;
        default:
            did += edit.remove_selected();
            break;
        }
        const auto changed = Clock::now();
        view.sync();
        drawing[i % 6] += ms(Clock::now() - changed);
        const double took = ms(Clock::now() - begin);
        worst[i % 6] = std::max(worst[i % 6], took);
        total[i % 6] += took;
    });
    for (int k = 0; k < 6; ++k) {
        std::printf("  %-10s mean %5.2f ms, max %5.2f ms, of it the viewport %5.2f ms\n", kEdits[k],
                    total[k] / 20, worst[k], drawing[k] / 20);
    }
    const auto built = app.object_count();
    const int steps = static_cast<int>(edit.history().position());
    phase("undo it all", steps, [&](int) {
        edit.history().undo();
        view.sync();
    });
    const auto undone = app.object_count();
    phase("redo it all", steps, [&](int) {
        edit.history().redo();
        view.sync();
    });
    std::printf("scene: %d edits, %d steps, objects %zu -> %zu -> %zu (undo) -> %zu (redo)\n", did, steps,
                initial, built, undone, app.object_count());

    app.environment().time_of_day = 23 * 3600.0;
    phase("night, camera turning", 300, [&](int) { view.scene().camera.orbit(0.004f, 0); });
    select(1);
    drag("night, drag 1", 1, 200);
    edit.history().clear(); // nothing to ask about
    return drawn && undone == initial && app.object_count() == built ? 0 : 1;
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
        const auto kind = codec::legacy::asset_kind(opt.positional.back());
        if (kind == model::AssetKind::Model || kind == model::AssetKind::Prototype) {
            model_path = opt.positional.back();
            opt.positional.pop_back();
        }
    }
    for (std::size_t i = 0; i < opt.positional.size(); ++i) {
        std::error_code error;
        if (!std::filesystem::is_directory(to_path(opt.positional[i]), error)) {
            std::fprintf(stderr, "%s: not a folder\n", opt.positional[i].c_str());
            return 1;
        }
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
        if (!opt.hidden) {
            crash::install({.name = "OpenEmery Editor",
                            .folder = config / "crashes",
                            .log = {},
                            .arguments = {argv, argv + argc}});
        }
        preferences = editor::load_preferences(config / "preferences.ini");
    }

    // The user's graphics settings (render/graphics_settings.hpp), saved by oe-viewer's View/Graphics
    // panel, and the same file for both programs. A hidden or scripted run reads none, so that its
    // pictures do not depend on whose machine it is.
    render::GraphicsSettings graphics;
    if (!opt.hidden && opt.config_dir.empty()) {
        if (auto folder = drivers::preferences_folder("graphics")) {
            const render::GraphicsSettingsLoad loaded =
                render::load_graphics_settings(to_path(*folder) / "graphics.toml");
            for (const std::string& warning : loaded.warnings) {
                std::fprintf(stderr, "graphics settings: %s\n", warning.c_str());
            }
            graphics = loaded.settings;
        }
    }

    drivers::RendererConfig renderer_config;
    renderer_config.title = "oe-editor";
    renderer_config.msaa_samples = graphics.anti_aliasing.msaa_samples;
    renderer_config.width = opt.width ? opt.width : preferences.window_width;
    renderer_config.height = opt.height ? opt.height : preferences.window_height;
    renderer_config.debug_ui = true;
    renderer_config.editor_ui = true;
    renderer_config.hidden_window = opt.hidden;
    renderer_config.vsync = renderer_config.vsync && opt.benchmark == 0 && !opt.benchmark_edit;
    if (!config.empty()) {
        renderer_config.ui_settings_file = to_utf8(config / "layout.ini");
    }
    auto renderer = drivers::Renderer::create(renderer_config);
    if (!renderer) {
        std::fprintf(stderr, "cannot start the renderer: %s\n", renderer.error().message.c_str());
#ifdef OE_WINDOWS_PREVIEW
        if (!opt.hidden) {
            drivers::show_error("OpenEmery Editor could not start", renderer.error().message);
        }
#endif
        return 1;
    }
    drivers::Renderer& gpu = **renderer;
    gpu.detail_debug.lod = graphics.mesh_detail;

    Log log;
    log.add("oe-editor on " + gpu.backend());

    // What the asset browser shows: the game (as given, or as last time), the mods under the open
    // one, and the open one.
    editor_app::WorkspaceSetup setup;
    setup.graphics = graphics;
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
#ifdef OE_WINDOWS_PREVIEW
    } else if (auto folder = windows::installed_game(); !opt.hidden && !folder.empty()) {
        setup.base = std::move(folder);
#endif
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

    editor_app::EditorApp app(gpu, preferences, log, setup);
    if (!project_folder.empty()) {
        if (const std::string error = app.open_mod(project_folder); !error.empty()) {
            log.add(to_utf8(project_folder) + ": " + error);
        }
    }
    // A window a person uses opens what the last run had, unless the command line says otherwise.
    const bool restore = !opt.hidden && opt.map.empty() && model_path.empty();
    if (!opt.hidden) {
        app.restore_session();
    }
    app.start();
    crash::test_point();
    if (restore) {
        app.restore_view();
    }
    if (!model_path.empty()) {
        app.show_model(model_path);
    }
    if (opt.check_maps) {
        return check_maps(gpu, app, opt.map);
    }
    if (opt.benchmark_edit) {
        return benchmark_edit(gpu, app, opt.map);
    }
    if (!opt.map.empty()) {
        app.open_map(opt.map);
    }
    std::string select = opt.select; // once the map is loaded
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

    editor_app::UiScript script;
    const bool scripted = !opt.ui_script.empty();
    if (scripted) {
        if (auto r = script.load(to_path(opt.ui_script)); !r) {
            std::fprintf(stderr, "%s: %s\n", opt.ui_script.c_str(), r.error().message.c_str());
            return 1;
        }
        opt.frames = 0; // the script ends the run
    }

    std::vector<double> frame_ms; // of --benchmark
    std::chrono::steady_clock::time_point measured_from{}, frame_from{};
    bool benchmarked = false; // the view as opened is done
    int settled_frames = 0;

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
        app.pinch(input.pinch);
        if (!input.dropped.empty()) {
            std::vector<std::filesystem::path> files;
            for (const std::string& file : input.dropped) {
                files.emplace_back(std::u8string(file.begin(), file.end()));
            }
            app.drop_files(std::move(files));
        }
        app.motion(input.mouse_dx, input.mouse_dy);
        // A hidden run is a check: its time steps by the frame, so that it repeats.
        const double time =
            opt.hidden ? frame / 60.0
                       : std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        const float dt = static_cast<float>(std::min(time - last_time, 0.1));
        last_time = time;
        if (scripted) {
            if (!script.step(app, log)) {
                status = script.failed() ? 1 : status;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2)); // the loaders have the work
        }
        gpu.debug_ui_begin();
        app.frame(time, dt);
        if (!select.empty() && app.view_loaded()) {
            if (!app.select_element(select)) {
                log.add("nothing on the map matches '" + select + "'");
            }
            select.clear();
        }
        // A picture also waits (for a while) until the viewport and the asset browser are complete.
        const bool complete = opt.screenshot.empty() || app.view_settled() ||
                              std::chrono::steady_clock::now() - start > std::chrono::seconds(180);
        if (opt.hidden && !opt.screenshot.empty() && !complete) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10)); // the workers have the work
        }
        const bool last = opt.frames > 0 && frame + 1 >= opt.frames && complete;
        const bool report = app.bug_dialog().wants_picture();
        if (opt.hidden || report) { // a report's picture takes the place of one frame in the window
            const auto picture = gpu.ui_to_image();
            if (report) {
                app.bug_dialog().open(picture ? *picture : model::Image{});
            }
            if (!picture && opt.hidden) {
                std::fprintf(stderr, "cannot draw: %s\n", picture.error().message.c_str());
                status = 1;
                break;
            }
            std::string wanted = scripted ? script.take_screenshot() : std::string();
            if (last && !opt.screenshot.empty()) {
                wanted = opt.screenshot;
            }
            if (picture && !wanted.empty() && !save_png(*picture, wanted)) {
                std::fprintf(stderr, "cannot write %s\n", wanted.c_str());
                status = 1;
            }
        } else if (auto drawn = gpu.draw_ui(); !drawn) {
            std::fprintf(stderr, "cannot draw: %s\n", drawn.error().message.c_str());
            status = 1;
            break;
        }
        if (opt.benchmark > 0 && app.view() && app.view_settled() && ++settled_frames > 60) {
            const auto now = std::chrono::steady_clock::now();
            app.view()->scene().camera.orbit(dt * 0.2f, 0);
            if (measured_from.time_since_epoch().count() == 0) {
                measured_from = now;
            } else {
                frame_ms.push_back(std::chrono::duration<double, std::milli>(now - frame_from).count());
            }
            frame_from = now;
            if (now - measured_from > std::chrono::seconds(opt.benchmark) && !frame_ms.empty()) {
                std::sort(frame_ms.begin(), frame_ms.end());
                double sum = 0;
                for (const double ms : frame_ms) {
                    sum += ms;
                }
                const double mean = sum / static_cast<double>(frame_ms.size());
                const double slow = frame_ms[frame_ms.size() * 99 / 100];
                std::printf("%s: %zu frames, mean %.2f ms (%.0f fps), 99th percentile %.2f ms\n",
                            benchmarked ? "the whole map" : "as opened", frame_ms.size(), mean, 1000 / mean, slow);
                if (std::exchange(benchmarked, true)) {
                    break;
                }
                app.view()->frame_all();
                frame_ms.clear();
                measured_from = {};
                settled_frames = 0;
            }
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
    app.remember_session();
    save_preferences();
    return status;
}
