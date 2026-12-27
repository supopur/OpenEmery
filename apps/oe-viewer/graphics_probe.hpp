#pragma once
// --measure-graphics: what each graphics effect costs the GPU. Every frame draws the settings with
// one effect switched off (or at its cheapest), in turn, each frame waited for; after `rounds`
// frames of each the medians are compared with the frames that had everything on. Interleaving the
// variants frame by frame cancels the drift of a long run (heat, other programs), so a fixed camera
// gives differences of a tenth of a millisecond. Settings that rebuild resources when they change
// (MSAA, the sun's shadow quality) are not switched here: measure those as separate runs.

#include "oe/render/graphics_settings.hpp"

#include <algorithm>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace oe::viewer {

class GraphicsProbe {
  public:
    struct Variant {
        std::string name;
        std::function<void(render::GraphicsSettings&)> change; // empty: everything as it is
        std::vector<double> samples;
    };

    GraphicsProbe() {
        using G = render::GraphicsSettings;
        add("all on", {});
        add("precipitation (all)", [](G& g) { g.precipitation.on = false; });
        add("far rain/snow", [](G& g) { g.precipitation.far_layers = 0; });
        add("splashes", [](G& g) { g.precipitation.splashes = false; });
        add("detailed rain", [](G& g) { g.precipitation.detailed_rain = false; });
        add("puddles", [](G& g) { g.ground_weather.puddles = false; });
        add("wet ground (all)", [](G& g) { g.ground_weather.wet_quality = 0; });
        add("snow cover", [](G& g) { g.ground_weather.snow_cover = false; });
        add("vehicle snow", [](G& g) { g.ground_weather.vehicle_snow = false; });
        add("slush", [](G& g) { g.ground_weather.slush = false; });
        add("reflections (SSR)", [](G& g) { g.reflections.quality = render::SsrQuality::Off; });
        add("SMAA", [](G& g) { g.anti_aliasing.smaa = render::SmaaQuality::Off; });
        add("night windows", [](G& g) { g.night_windows.on = false; });
        add("light shadows", [](G& g) { g.shadows.light_shadows = false; });
        add("emergency shadows", [](G& g) { g.shadows.emergency = render::ShadowSettings::Emergency::Off; });
        add("beacons", [](G& g) { g.lights.beacons = false; });
        add("bloom", [](G& g) { g.lights.bloom = 0; });
        add("fog light", [](G& g) { g.lights.fog_light = false; });
        add("wet roads (lights)", [](G& g) { g.lights.wet_roads = false; });
        add("water", [](G& g) { g.water.quality = render::WaterQuality::Low; });
        add("fire", [](G& g) { g.fire.quality = render::FireQuality::Off; });
        add("storm flashes", [](G& g) { g.storm.flashes = false; });
    }

    void start(int rounds) {
        rounds_ = rounds;
        frame_ = 0;
        running_ = true;
        for (Variant& v : variants_) {
            v.samples.clear();
        }
    }
    bool running() const { return running_; }
    bool done() const { return done_; }

    // Changes `g` into this frame's variant.
    void apply(render::GraphicsSettings& g) const {
        const Variant& v = variants_[static_cast<std::size_t>(frame_) % variants_.size()];
        if (v.change) {
            v.change(g);
        }
    }

    // The GPU time of the frame just drawn with apply()'s settings.
    void add(double gpu_ms) {
        if (!running_) {
            return;
        }
        Variant& v = variants_[static_cast<std::size_t>(frame_) % variants_.size()];
        if (frame_ >= static_cast<int>(variants_.size())) { // the first round only warms up
            v.samples.push_back(gpu_ms);
        }
        ++frame_;
        if (frame_ >= (rounds_ + 1) * static_cast<int>(variants_.size())) {
            running_ = false;
            done_ = true;
        }
    }

    void report(std::FILE* out) {
        const double all = median(variants_[0].samples);
        std::fprintf(out, "GPU median with all on: %.2f ms (%d frames a variant)\n", all, rounds_);
        std::fprintf(out, "%-24s %9s %9s\n", "without", "median", "cost");
        for (std::size_t i = 1; i < variants_.size(); ++i) {
            const double m = median(variants_[i].samples);
            std::fprintf(out, "%-24s %8.2f  %+8.2f ms\n", variants_[i].name.c_str(), m, all - m);
        }
        std::fflush(out);
    }

  private:
    void add(std::string name, std::function<void(render::GraphicsSettings&)> change) {
        variants_.push_back({std::move(name), std::move(change), {}});
    }
    static double median(std::vector<double> v) {
        if (v.empty()) {
            return 0;
        }
        std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2), v.end());
        return v[v.size() / 2];
    }

    std::vector<Variant> variants_;
    int rounds_ = 0;
    int frame_ = 0;
    bool running_ = false;
    bool done_ = false;
};

} // namespace oe::viewer
