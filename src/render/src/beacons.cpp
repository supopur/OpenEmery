#include "oe/render/beacons.hpp"

#include <algorithm>
#include <cmath>

namespace oe::render {

float beacon_angle(const model::Beacon& beacon, std::span<const model::BeaconControl> controls, double t,
                   double offset) {
    bool held = beacon.angle.has_value();
    float angle = beacon.angle.value_or(0);
    bool sweeps = beacon.sweep.has_value();
    float low = sweeps ? (*beacon.sweep)[0] : 0, high = sweeps ? (*beacon.sweep)[1] : 0;
    float rpm = beacon.rpm;
    // What is said for all of them first, then this one's own.
    const model::BeaconControl* own = nullptr;
    const model::BeaconControl* all = nullptr;
    for (const model::BeaconControl& c : controls) {
        if (c.beacon.empty()) {
            all = &c;
        } else if (c.beacon == beacon.id) {
            own = &c;
        }
    }
    const model::BeaconControl* control = own ? own : all;
    if (control) {
        if (control->has_rpm) {
            rpm = control->rpm;
        }
        if (control->has_sweep) {
            sweeps = true;
            held = false;
            low = control->sweep_min;
            high = control->sweep_max;
        }
        if (control->has_angle) {
            held = true;
            angle = control->angle;
        }
        if (control->frozen) {
            t = control->frozen_at + offset;
        }
    }
    if (held) {
        return angle;
    }
    if (sweeps) {
        const double span = high - low;
        const double speed = std::abs(rpm) * 6.0; // degrees a second
        if (!(span > 0)) {
            return low;
        }
        double x = std::fmod(t * speed + beacon.start, 2 * span);
        x += x < 0 ? 2 * span : 0;
        return static_cast<float>(x < span ? low + x : high - (x - span));
    }
    return static_cast<float>(std::fmod(beacon.start + t * rpm * 6.0, 360.0));
}

float pattern_frequency(float bpm, std::uint32_t steps) {
    const float hz = bpm / 60.0f / static_cast<float>(std::max(steps, 1u));
    return std::max(std::round(hz * 1024.0f), 1.0f) / 1024.0f;
}

std::uint32_t pattern_step(float bpm, std::uint32_t steps, double t) {
    const double phase = t * pattern_frequency(bpm, steps);
    const auto step = static_cast<std::uint32_t>((phase - std::floor(phase)) * steps);
    return std::min(step, std::max(steps, 1u) - 1);
}

double pattern_offset(std::uint32_t object) {
    std::uint32_t h = object * 2654435761u;
    h = (h ^ (h >> 16)) * 2146121773u;
    return static_cast<double>(h >> 16) / 64.0; // 0 .. 1024 s
}

} // namespace oe::render
