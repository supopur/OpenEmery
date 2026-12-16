#include "oe/model/light_convert.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string>

namespace oe::model {
namespace {

constexpr float kMaxBpm = 60000;

// The steps of one flash period: bit k is on when the legacy flash is lit in the middle of step k.
std::uint64_t flash_steps(const Flash& f, std::uint32_t steps) {
    std::uint64_t mask = 0;
    double best = -2;
    std::uint32_t peak = 0;
    for (std::uint32_t k = 0; k < steps; ++k) {
        const double s = std::sin(2 * std::numbers::pi * ((k + 0.5) / steps + f.phase));
        if (s > f.threshold) {
            mask |= std::uint64_t{1} << k;
        }
        if (s > best) {
            best = s;
            peak = k;
        }
    }
    // A pulse shorter than a step must not vanish.
    return mask != 0 ? mask : std::uint64_t{1} << peak;
}

struct PatternKey {
    LightGroup group;
    float rate;
};

} // namespace

LightSetup convert_legacy_lights(std::span<const Light> lights) {
    LightSetup setup;
    LightGroupDef stage{"stage3", 3, {}, {}};
    LightGroupDef special{"special", 0, {}, {}};
    std::vector<PatternKey> keys;
    std::vector<std::uint32_t> seen;
    for (const Light& l : lights) {
        const bool blue = l.group == LightGroup::Blue;
        if (!blue && l.group != LightGroup::Special) {
            continue;
        }
        if ((!l.corona && l.polygons.empty() && !l.glow) || setup.lights.size() >= kMaxSetupLights ||
            std::find(seen.begin(), seen.end(), l.id) != seen.end()) {
            continue; // lights of one id share a switch: one entry drives them
        }
        seen.push_back(l.id);
        SetupLight s;
        s.id = (blue ? "blue_" : "special_") + std::to_string(l.id);
        s.legacy = {l.id};
        LightGroupDef& group = blue ? stage : special;
        const float rate = l.flash.rate_hz;
        if (!(rate > 0)) {
            group.lights.push_back(s.id);
            setup.lights.push_back(std::move(s));
            continue;
        }
        if (!l.flash.full) { // the sine itself: a soft flash, as a filament gives
            s.source = LightSource::Halogen;
            s.rise = s.fall = std::min(0.15f / rate, 2.0f);
        }
        std::size_t p = 0;
        while (p < keys.size() && !(keys[p].group == l.group && keys[p].rate == rate)) {
            ++p;
        }
        if (p == keys.size()) {
            if (setup.patterns.size() >= kMaxSetupPatterns) {
                group.lights.push_back(s.id); // no room: it keeps its legacy flash
                setup.lights.push_back(std::move(s));
                continue;
            }
            std::uint32_t steps = 32;
            while (steps > 2 && rate * static_cast<float>(steps) * 60 > kMaxBpm) {
                steps /= 2;
            }
            StepPattern pattern;
            pattern.id = std::string(blue ? "blue_" : "special_") + std::to_string(p + 1);
            pattern.steps = steps;
            pattern.bpm = std::min(rate * static_cast<float>(steps) * 60, kMaxBpm);
            group.patterns.push_back(pattern.id);
            keys.push_back({l.group, rate});
            setup.patterns.push_back(std::move(pattern));
        }
        StepPattern& pattern = setup.patterns[p];
        const std::uint64_t mask = flash_steps(l.flash, pattern.steps);
        auto row = std::find_if(pattern.rows.begin(), pattern.rows.end(),
                                [&](const PatternRow& r) { return r.on == mask; });
        if (row == pattern.rows.end()) {
            if (pattern.rows.size() >= kMaxPatternRows) {
                group.lights.push_back(s.id);
                setup.lights.push_back(std::move(s));
                continue;
            }
            row = pattern.rows.insert(pattern.rows.end(), {{}, WigWag::None, mask});
        }
        row->lights.push_back(s.id);
        setup.lights.push_back(std::move(s));
    }
    for (LightGroupDef* g : {&stage, &special}) {
        if (!g->lights.empty() || !g->patterns.empty()) {
            setup.groups.push_back(std::move(*g));
        }
    }
    if (!setup.groups.empty() && setup.groups.front().name == "stage3") {
        setup.blue_switch = {"stage3"};
    }
    return setup;
}

} // namespace oe::model
