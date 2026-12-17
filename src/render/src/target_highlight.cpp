#include "oe/render/target_highlight.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace oe::render {

float target_pulse(double seconds, float hz) {
    if (!(hz > 0) || !std::isfinite(seconds)) {
        return 1.0f;
    }
    // The phase alone, so a long-running clock keeps its precision.
    const double phase = std::fmod(seconds * static_cast<double>(hz), 1.0);
    return static_cast<float>(0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * phase));
}

float target_strength(double seconds, float scale) {
    const float s = kTargetMinStrength + (kTargetMaxStrength - kTargetMinStrength) * target_pulse(seconds);
    return std::clamp(s * std::max(scale, 0.0f), 0.0f, 1.0f);
}

const TargetHighlightFrame* TargetHighlight::build(const InstanceSet& set, std::span<const InstanceSet::Id> parts,
                                                   const Frustum& view, double seconds, float scale) {
    frame_.list.clear();
    frame_.strength = target_strength(seconds, scale);
    if (parts.empty() || frame_.strength <= 0) {
        return nullptr;
    }
    order_.clear();
    for (const InstanceSet::Id id : parts) {
        const auto d = set.drawable(id);
        if (d && sphere_visible(view, {d->sphere.x, d->sphere.y, d->sphere.z}, d->sphere.w)) {
            order_.emplace_back(d->mesh, id);
        }
    }
    // By mesh, so that each mesh is one range (one draw per submesh); duplicates once.
    std::sort(order_.begin(), order_.end());
    order_.erase(std::unique(order_.begin(), order_.end()), order_.end());
    for (const auto& [mesh, id] : order_) {
        frame_.list.add(mesh, set.drawable(id)->gpu);
    }
    return frame_.empty() ? nullptr : &frame_;
}

} // namespace oe::render
