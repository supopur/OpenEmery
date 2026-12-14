// oe-viewer: shows a model (.v3o), a prototype (.e4p) or a whole map (.e4m) of
// the original game, with textures, lighting and animation.
//
//   oe-viewer [options] <game dir> [mod dir...] <path in vfs>
//
// See usage() for the options and controls.

#include "assets.hpp"
#include "scene.hpp"

#include "oe/codec/image/image.hpp"
#include "oe/drivers/renderer.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

void usage() {
    std::fputs(R"(usage: oe-viewer [options] <game dir> [mod dir...] <path in vfs>

Shows a model (.v3o), a prototype (.e4p) or a map (.e4m). The game dir is the
install folder or its Data folder; mod dirs are mounted over it in order.

options:
  --screenshot <file.png>  draw one frame offscreen, save it and exit
  --size <w>x<h>           window or screenshot size (default 1280x720)
  --clip <name>            animation clip for skinned models (default: walk, or
                           the first clip that is not the bind pose)
  --time <ms>              animation time of the screenshot
  --camera <x,y,z,yaw,pitch,distance>
                           orbit camera: target point, angles in degrees
  --list-clips             print the clips that fit the model and exit

controls:
  left drag: orbit    right drag / WASD: pan    wheel / R F: zoom    Q E: turn
  space: pause animation    N / P: next / previous clip    Esc: quit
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

} // namespace

int main(int argc, char** argv) {
    oe::viewer::ViewOptions view;
    std::string screenshot;
    std::uint32_t width = 1280, height = 720;
    bool list_clips = false;
    std::vector<std::string> positional;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        if (a == "--screenshot") {
            screenshot = next();
        } else if (a == "--size") {
            const std::string s = next();
            if (std::sscanf(s.c_str(), "%ux%u", &width, &height) != 2 || width == 0 || height == 0) {
                std::fprintf(stderr, "bad --size %s\n", s.c_str());
                return 2;
            }
        } else if (a == "--clip") {
            view.clip = next();
        } else if (a == "--time") {
            view.time_ms = std::atof(next().c_str());
        } else if (a == "--camera") {
            std::vector<float> v;
            if (!parse_floats(next(), v) || v.size() != 6) {
                std::fprintf(stderr, "--camera needs x,y,z,yaw,pitch,distance\n");
                return 2;
            }
            view.camera = v;
        } else if (a == "--list-clips") {
            list_clips = true;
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
    if (positional.size() < 2) {
        usage();
        return 2;
    }

    // Mount the game (its Data folder if given the install folder), then the mods.
    oe::vfs::Vfs vfs;
    for (std::size_t i = 0; i + 1 < positional.size(); ++i) {
        std::filesystem::path dir = to_path(positional[i]);
        if (i == 0 && std::filesystem::is_directory(dir / "Data")) {
            dir /= "Data";
        }
        auto mount = oe::vfs::DirectoryMount::open(dir);
        if (!mount) {
            std::fprintf(stderr, "%s\n", mount.error().message.c_str());
            return 1;
        }
        vfs.add_mount(i == 0 ? "base" : "mod" + std::to_string(i), std::move(*mount));
    }
    const std::string path = positional.back();

    oe::drivers::RendererConfig config;
    config.window = screenshot.empty() && !list_clips;
    config.width = width;
    config.height = height;
    config.title = "oe-viewer - " + path;
    auto renderer = oe::drivers::Renderer::create(config);
    if (!renderer) {
        std::fprintf(stderr, "cannot start the renderer: %s\n", renderer.error().message.c_str());
        return 1;
    }
    oe::drivers::Renderer& gpu = **renderer;
    oe::viewer::Assets assets(vfs, gpu);

    const auto t0 = std::chrono::steady_clock::now();
    oe::viewer::Scene scene;
    oe::Result<void> loaded = oe::make_error("unsupported file type (expected .v3o, .e4p or .e4m)");
    if (ends_with_ci(path, ".e4m")) {
        loaded = oe::viewer::load_map(assets, gpu, path, view, scene);
    } else if (ends_with_ci(path, ".v3o") || ends_with_ci(path, ".e4p")) {
        loaded = oe::viewer::load_model_view(assets, path, view, scene);
    }
    if (!loaded) {
        std::fprintf(stderr, "%s: %s\n", path.c_str(), loaded.error().message.c_str());
        return 1;
    }
    const double load_s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    const auto& st = assets.stats();
    std::fprintf(
        stderr,
        "%s [%s]: loaded in %.1f s: %zu models (%zu failed), %zu textures (%zu missing, %zu failed), "
        "%zu prototypes (%zu failed, %zu without model), %zu instances\n",
        path.c_str(), gpu.backend().c_str(), load_s, st.models, st.models_failed, st.textures,
        st.textures_missing, st.textures_failed, st.prototypes, st.prototypes_failed,
        st.prototypes_without_model, scene.instance_count());
    for (const auto& line : scene.notes) {
        std::fprintf(stderr, "%s\n", line.c_str());
    }
    if (std::getenv("OE_VIEWER_VERBOSE")) {
        for (const auto& w : assets.warnings) {
            std::fprintf(stderr, "  warning: %s\n", w.c_str());
        }
    } else if (!assets.warnings.empty()) {
        std::fprintf(stderr, "%zu warnings (set OE_VIEWER_VERBOSE=1 to list them)\n", assets.warnings.size());
    }

    if (list_clips) {
        for (const auto& name : scene.clip_names()) {
            std::printf("%s\n", name.c_str());
        }
        return 0;
    }

    if (!screenshot.empty()) {
        scene.update(gpu, view.time_ms);
        const float aspect = static_cast<float>(width) / static_cast<float>(height);
        auto img = gpu.draw_to_image(scene.frame(aspect), scene.batches(), width, height);
        if (!img) {
            std::fprintf(stderr, "drawing failed: %s\n", img.error().message.c_str());
            return 1;
        }
        auto png = oe::codec::image::write_png(*img);
        if (!png) {
            std::fprintf(stderr, "%s\n", png.error().message.c_str());
            return 1;
        }
        std::ofstream out(to_path(screenshot), std::ios::binary);
        out.write(reinterpret_cast<const char*>(png->data()), static_cast<std::streamsize>(png->size()));
        if (!out) {
            std::fprintf(stderr, "cannot write %s\n", screenshot.c_str());
            return 1;
        }
        std::fprintf(stderr, "wrote %s\n", screenshot.c_str());
        return 0;
    }

    // Interactive loop. OE_VIEWER_FRAMES=n quits after n frames and prints the
    // frame rate (for smoke tests and measurements).
    const char* frames_env = std::getenv("OE_VIEWER_FRAMES");
    const long max_frames = frames_env ? std::atol(frames_env) : 0;
    long frames = 0;
    const auto loop_start = std::chrono::steady_clock::now();
    double time_ms = view.time_ms;
    bool paused = false;
    auto last = std::chrono::steady_clock::now();
    std::string title;
    for (;;) {
        oe::drivers::InputFrame in;
        gpu.poll_input(in);
        if (in.quit || in.was_pressed(oe::drivers::Key::Escape)) {
            break;
        }
        const auto now = std::chrono::steady_clock::now();
        const float dt = std::min(0.1f, std::chrono::duration<float>(now - last).count());
        last = now;
        if (in.was_pressed(oe::drivers::Key::Space)) {
            paused = !paused;
        }
        if (in.was_pressed(oe::drivers::Key::N)) {
            scene.next_clip(1);
            time_ms = 0;
        }
        if (in.was_pressed(oe::drivers::Key::P)) {
            scene.next_clip(-1);
            time_ms = 0;
        }
        scene.control(in, dt);
        if (!paused) {
            time_ms += dt * 1000.0;
        }
        scene.update(gpu, time_ms);
        const std::string t =
            "oe-viewer - " + path + (scene.clip_label().empty() ? "" : " - " + scene.clip_label());
        if (t != title) {
            gpu.set_title(t);
            title = t;
        }
        std::uint32_t w = 0, h = 0;
        gpu.drawable_size(w, h);
        if (auto r = gpu.draw(scene.frame(static_cast<float>(w) / static_cast<float>(h)), scene.batches());
            !r) {
            std::fprintf(stderr, "drawing failed: %s\n", r.error().message.c_str());
            return 1;
        }
        if (max_frames > 0 && ++frames >= max_frames) {
            const double s =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - loop_start).count();
            std::fprintf(stderr, "%ld frames in %.2f s (%.1f fps)\n", frames, s,
                         static_cast<double>(frames) / s);
            break;
        }
    }
    return 0;
}
