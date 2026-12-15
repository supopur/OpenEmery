#pragma once
// What the better look's extras are set to (--bloom, --wet, --fog and the debug HUD change the
// same values), and the debug HUD's measurement of what each light feature costs the GPU.

#include <algorithm>
#include <array>
#include <cstddef>
#include <vector>

namespace oe::viewer {

struct LightExtras {
    float bloom = 1;      // glow around lamps, coronas and fire; 0 off
    float wet = 0;        // rain on the ground, 0..1: the engine reads no weather yet
    float fog = 0;        // light scattered in fog; 1 a light mist
    int bloom_levels = 6; // quality: halved textures of the bloom, 1..6
    int fog_divide = 8;   // quality: the fog's pass is the frame divided by this
};

// SDL_GPU has no timestamp queries, so a feature's cost is found by drawing frames with all on
// and with that one off in turn, each waited for, and comparing the medians.
struct LightProbe {
    enum Variant { All, NoShadows, NoLampMap, NoBloom, NoWet, NoFog, kVariants };
    static constexpr int kFrames = 120; // of each variant

    bool running() const { return frame_ >= 0; }
    bool done() const { return done_; }
    void start() {
        frame_ = 0;
        done_ = false;
        for (auto& s : samples_) {
            s.clear();
        }
    }
    // The variant of the frame about to be drawn, and after drawing it the GPU's time for it.
    Variant variant() const { return static_cast<Variant>(frame_ % kVariants); }
    void add(double gpu_ms) {
        samples_[static_cast<std::size_t>(variant())].push_back(static_cast<float>(gpu_ms));
        if (++frame_ < kFrames * kVariants) {
            return;
        }
        for (std::size_t v = 0; v < kVariants; ++v) {
            auto& s = samples_[v];
            std::nth_element(s.begin(), s.begin() + static_cast<std::ptrdiff_t>(s.size() / 2), s.end());
            median_[v] = s[s.size() / 2];
        }
        frame_ = -1;
        done_ = true;
    }
    float median(Variant v) const { return median_[static_cast<std::size_t>(v)]; }

  private:
    int frame_ = -1;
    bool done_ = false;
    std::array<std::vector<float>, kVariants> samples_;
    std::array<float, kVariants> median_{};
};

} // namespace oe::viewer
