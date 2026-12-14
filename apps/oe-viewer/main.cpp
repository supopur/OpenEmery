// oe-viewer: shows a model (.v3o), a prototype (.e4p) or a whole map (.e4m) of
// the original game, with textures, lighting and animation.
//
//   oe-viewer [options] <game dir> [mod dir...] <path in vfs>
//
// See usage() for the options and controls.

#include "assets.hpp"
#include "audio.hpp"
#include "scene.hpp"

#include "oe/codec/image/image.hpp"
#include "oe/drivers/renderer.hpp"
#include "oe/render/math.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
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
  --size <w>x<h>           window or screenshot size (default 1280x720)
  --clip <name>            animation clip for skinned models (default: walk, or
                           the first clip that is not the bind pose)
  --time <ms>              animation time of the screenshot
  --camera <x,y,z,yaw,pitch,distance>
                           orbit camera: target point, angles in degrees
  --list-clips             print the clips that fit the model and exit
  --benchmark <seconds>    load everything, then fly a fixed camera path (this
                           long, twice) without vsync and print frame times and counts
  --no-vsync               present as fast as possible
  --vsync                  keep vsync on (also with --benchmark)
  --msaa <n>               multisampling: 1 (off), 2, 4 (default) or 8
  --threads <n>            loader threads (default: cores - 1)
  --check-prototypes       load and upload every .e4p of the game and mods (no path
                           argument), report what fails, and exit (stability check)
  --audio                  play the map's ambient sound areas around the camera

controls:
  left drag: orbit    right drag / WASD: pan    wheel / R F: zoom    Q E: turn
  space: pause animation    N / P: next / previous clip    Esc: quit
The window title shows frame time, draw calls, triangles and visible instances.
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
void benchmark_camera(oe::viewer::Scene& scene, const oe::render::OrbitCamera& start, bool map, double t) {
    const float a = static_cast<float>(t) * 2 * std::numbers::pi_v<float>;
    auto& cam = scene.camera;
    cam = start;
    if (map) {
        const auto& b = scene.world_bounds;
        const float hx = (b.max.x - b.min.x) * 0.5f, hy = (b.max.y - b.min.y) * 0.5f;
        cam.target = {(b.min.x + b.max.x) * 0.5f + 0.5f * hx * std::sin(a),
                      (b.min.y + b.max.y) * 0.5f + 0.5f * hy * std::sin(2 * a), start.target.z};
        cam.yaw = a * 2;
        cam.pitch = (45 + 15 * std::sin(3 * a)) * std::numbers::pi_v<float> / 180;
        cam.distance = 1500 + 4500 * (0.5f + 0.5f * std::cos(2 * a));
    } else {
        cam.yaw = start.yaw + a;
    }
}

// One measured benchmark frame.
struct FrameRecord {
    float t = 0; // position on the camera path; the second pass runs from 1 to 2
    double ms = 0, record_ms = 0, acquire_ms = 0, update_ms = 0;
    std::uint32_t draws = 0, instances = 0;
    std::uint64_t triangles = 0;
    std::uint64_t allocations_before = 0, allocations_after = 0, scene_allocations = 0;
};

void print_pass(const char* name, const std::vector<FrameRecord>& all, int pass) {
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
    double total = 0, record = 0, acquire = 0, update = 0, draws = 0, instances = 0, triangles = 0;
    double scene_alloc = 0, alloc = 0;
    std::uint32_t max_draws = 0;
    std::uint64_t max_triangles = 0;
    std::vector<double> sorted;
    for (const auto& f : r) {
        total += f.ms;
        record += f.record_ms;
        acquire += f.acquire_ms;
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
                "waiting for the swapchain %.2f ms\n",
                update / dn, record / dn, acquire / dn);
    std::printf(
        "  per frame: %.0f draw calls (max %u), %.0f visible instances, %.2fM triangles (max %.2fM)\n",
        draws / dn, max_draws, instances / dn, triangles / dn / 1e6,
        static_cast<double>(max_triangles) / 1e6);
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
    std::printf("  slowest frames [ms, of which swapchain wait, path position, draws, triangles]:");
    for (std::size_t i = 0; i < k; ++i) {
        const auto& f = r[slow[i]];
        std::printf(" [%.1f %.1f %.3f %u %.2fM]", f.ms, f.acquire_ms, static_cast<double>(f.t) - pass,
                    f.draws, static_cast<double>(f.triangles) / 1e6);
    }
    std::printf("\n");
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
    std::uint32_t width = 1280, height = 720;
    bool list_clips = false;
    double benchmark_s = 0;
    bool vsync = true;
    bool force_vsync = false;
    bool check_prototypes = false;
    unsigned threads = 0;
    std::uint32_t msaa = 4;
    bool audio = false;
};

} // namespace

int main(int argc, char** argv) {
    Options opt;
    std::vector<std::string> positional;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        if (a == "--screenshot") {
            opt.screenshot = next();
        } else if (a == "--size") {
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
            opt.msaa = static_cast<std::uint32_t>(std::max(1, std::atoi(next().c_str())));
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
    if (positional.size() < (opt.check_prototypes ? 1u : 2u)) {
        usage();
        return 2;
    }
    if (opt.check_prototypes) {
        positional.emplace_back(); // no path: every mount is a folder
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
    const bool is_map = ends_with_ci(path, ".e4m");
    if (!opt.check_prototypes && !is_map && !ends_with_ci(path, ".v3o") && !ends_with_ci(path, ".e4p")) {
        std::fprintf(stderr, "%s: unsupported file type (expected .v3o, .e4p or .e4m)\n", path.c_str());
        return 1;
    }

    oe::drivers::RendererConfig config;
    config.window = opt.screenshot.empty() && !opt.list_clips && !opt.check_prototypes;
    config.width = opt.width;
    config.height = opt.height;
    config.vsync = opt.vsync || opt.force_vsync;
    config.msaa_samples = opt.msaa;
    config.title = "oe-viewer - " + path;
    auto renderer = oe::drivers::Renderer::create(config);
    if (!renderer) {
        std::fprintf(stderr, "cannot start the renderer: %s\n", renderer.error().message.c_str());
        return 1;
    }
    oe::drivers::Renderer& gpu = **renderer;
    const unsigned threads =
        opt.threads ? opt.threads : std::clamp(std::thread::hardware_concurrency(), 2u, 9u) - 1;
    oe::viewer::AssetLoader loader(vfs, threads);
    oe::viewer::GpuAssets assets(gpu, loader);

    if (opt.check_prototypes) {
        return check_prototypes(vfs, loader, assets, threads);
    }

    const auto load_start = Clock::now();
    oe::viewer::Scene scene;
    oe::viewer::MapStream stream;
    oe::Result<void> loaded = is_map
                                  ? stream.start(loader, assets, gpu, path, opt.view, scene)
                                  : oe::viewer::load_model_view(loader, assets, gpu, path, opt.view, scene);
    if (!loaded) {
        std::fprintf(stderr, "%s: %s\n", path.c_str(), loaded.error().message.c_str());
        return 1;
    }
    bool load_reported = false;
    auto report_load = [&] {
        if (is_map) {
            stream.finish(scene);
        }
        print_load_summary(path, gpu.backend(), ms_since(load_start) / 1000, loader, assets, scene);
        load_reported = true;
    };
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
        scene.update(gpu, opt.view.time_ms);
        const float aspect = static_cast<float>(opt.width) / static_cast<float>(opt.height);
        auto img = gpu.draw_to_image(scene.frame(aspect), scene.visible(aspect), opt.width, opt.height);
        if (!img) {
            std::fprintf(stderr, "drawing failed: %s\n", img.error().message.c_str());
            return 1;
        }
        const auto& s = gpu.stats();
        std::fprintf(stderr, "frame: %u draws, %u instances, %llu triangles\n", s.draws, s.instances,
                     static_cast<unsigned long long>(s.triangles));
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
        return 0;
    }

    const bool benchmark = opt.benchmark_s > 0;
    if (benchmark) {
        load_all();
    }
    // Declared after the renderer, so it closes first (the renderer's SDL_Quit ends all of SDL).
    const auto audio = opt.audio && is_map ? oe::viewer::ViewerAudio::start(vfs, path) : nullptr;

    // Frame loop. With --benchmark: warm-up frames, then the camera path flown
    // twice: the first pass meets every view for the first time (textures and
    // buffers the GPU has not used yet), the second shows the steady state. All
    // per-frame storage is allocated before the loop.
    std::vector<FrameRecord> records;
    records.reserve(1 << 20);
    FrameRecord current;
    const oe::render::OrbitCamera start_camera = scene.camera;
    constexpr int kWarmupFrames = 60;
    int warmup = benchmark ? kWarmupFrames : 0;
    Clock::time_point measure_start{};
    bool measuring = false;

    const char* frames_env = std::getenv("OE_VIEWER_FRAMES");
    const long max_frames = frames_env ? std::atol(frames_env) : 0;
    long frames = 0;
    double time_ms = opt.view.time_ms;
    bool paused = false;
    auto last = Clock::now();
    auto title_time = last;
    long title_frames = 0;
    double title_ms = 0, title_cpu = 0;
    char title[512];
    for (;;) {
        oe::drivers::InputFrame in;
        gpu.poll_input(in);
        if (in.quit || in.was_pressed(oe::drivers::Key::Escape)) {
            break;
        }
        const auto now = Clock::now();
        const double frame_time = std::chrono::duration<double, std::milli>(now - last).count();
        const float dt = std::min(0.1f, static_cast<float>(frame_time / 1000));
        last = now;

        if (benchmark) {
            if (measuring) { // the frame that just ended
                const auto& s = gpu.stats();
                current.ms = frame_time;
                current.record_ms = s.record_ms;
                current.acquire_ms = s.acquire_ms;
                current.draws = s.draws;
                current.instances = s.instances;
                current.triangles = s.triangles;
                current.allocations_after = t_allocations;
                records.push_back(current);
            }
            if (warmup > 0 && --warmup == 0) {
                measure_start = now;
                measuring = true;
            }
            if (measuring) {
                const double t = std::chrono::duration<double>(now - measure_start).count() / opt.benchmark_s;
                if (t >= 2) {
                    break;
                }
                current = {};
                current.t = static_cast<float>(t);
                current.allocations_before = t_allocations;
                benchmark_camera(scene, start_camera, is_map, t - std::floor(t));
            }
        } else {
            if (is_map && !load_reported && stream.pump(scene, 4)) {
                report_load();
            }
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
        }
        if (audio) {
            audio->update(scene.camera);
        }
        if (!paused) {
            time_ms += dt * 1000.0;
        }
        std::uint32_t w = 0, h = 0;
        gpu.drawable_size(w, h);
        const float aspect = static_cast<float>(w) / static_cast<float>(h);
        const auto update_start = Clock::now();
        const std::uint64_t allocations_before = t_allocations;
        scene.update(gpu, time_ms);
        const auto& visible = scene.visible(aspect);
        if (measuring) {
            current.update_ms = ms_since(update_start);
            current.scene_allocations = t_allocations - allocations_before;
        }
        if (auto r = gpu.draw(scene.frame(aspect), visible); !r) {
            std::fprintf(stderr, "drawing failed: %s\n", r.error().message.c_str());
            return 1;
        }

        // Statistics in the title, twice a second.
        ++title_frames;
        title_ms += frame_time;
        title_cpu += gpu.stats().record_ms;
        if (std::chrono::duration<double>(now - title_time).count() >= 0.5) {
            const auto& s = gpu.stats();
            const double avg = title_ms / static_cast<double>(title_frames);
            const std::string clip = scene.clip_label();
            std::snprintf(
                title, sizeof title,
                "oe-viewer - %s%s%s | %.1f fps %.2f ms (render cpu %.2f ms) | %u draws, %.2fM tris, "
                "%u instances%s",
                path.c_str(), clip.empty() ? "" : " - ", clip.c_str(), 1000.0 / avg, avg,
                title_cpu / static_cast<double>(title_frames), s.draws,
                static_cast<double>(s.triangles) / 1e6, s.instances,
                load_reported || !is_map ? "" : " | loading");
            if (is_map && !load_reported) {
                const std::size_t len = std::strlen(title);
                std::snprintf(title + len, sizeof title - len, " %zu/%zu", stream.objects_placed(),
                              stream.objects());
            }
            gpu.set_title(title);
            title_time = now;
            title_frames = 0;
            title_ms = title_cpu = 0;
        }
        if (max_frames > 0 && ++frames >= max_frames) {
            break;
        }
    }

    if (benchmark && !records.empty()) {
        std::uint32_t w = 0, h = 0;
        gpu.drawable_size(w, h);
        std::printf(
            "benchmark: %s [%s] %ux%u, MSAA %u, vsync %s, %zu instances in the scene, camera path of %.0f s "
            "flown twice\n",
            path.c_str(), gpu.backend().c_str(), w, h, opt.msaa, config.vsync ? "on" : "off",
            scene.instances.size(), opt.benchmark_s);
        print_pass("first pass (every view new to the GPU)", records, 0);
        print_pass("second pass (steady state)", records, 1);
        std::fprintf(stderr, "%ld frames\n", frames);
    }
    return 0;
}
