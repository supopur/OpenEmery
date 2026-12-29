#include "viewer_benchmark.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>

namespace oe::viewer {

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

// Camera of the benchmark at `t` in [0, 1): over a map a figure eight across its
// middle, zooming in and out; around a model an orbit.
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

// The value `q` (0..1) of the way up the sorted values; reorders them.
static double quantile(std::vector<double>& v, double q) {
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

} // namespace oe::viewer
