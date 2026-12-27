#include "wheel_view.hpp"

#include "oe/render/math.hpp"

#include <algorithm>
#include <cmath>

namespace oe::viewer {

using render::operator*;
using render::operator-;

namespace {

constexpr float kLongAgo = 30; // seconds: a wheel lies still by then

} // namespace

void LooseWheels::next_vehicle(std::uint32_t id, const MapStream::PlacedObject& vehicle,
                               std::span<const render::Dent> dents, const Mat4& world, const GameLink& link,
                               float seconds) {
    current_ = nullptr;
    if (dents.empty()) { // most vehicles; a repaired one has its wheel back
        if (!off_.empty()) {
            off_.erase(id);
        }
        return;
    }
    auto it = off_.find(id);
    if (it == off_.end()) {
        hubs_.clear();
        for (const Scene::Part& part : vehicle.parts) {
            if (part.wheel) {
                hubs_.push_back(part.hub);
            }
        }
        const auto broken = render::broken_wheel(dents, hubs_);
        if (!broken) {
            return;
        }
        const Vec3 hub = hubs_[*broken];
        const auto part = std::ranges::find_if(vehicle.parts,
                                               [&](const Scene::Part& p) { return p.wheel && p.hub == hub; });
        // Outwards and on, a little differently for every car.
        const std::uint32_t seed = id * 2654435761u >> 8;
        const float some = static_cast<float>(seed & 255) / 255;
        const float aside = (hub.y >= 0 ? 1.0f : -1.0f) * (0.6f + 0.6f * some);
        render::LooseWheelStart start;
        start.hub = render::transform_point(world, render::dented_point(dents, hub));
        start.heading = std::atan2(world.m[1][0], world.m[0][0]) + aside;
        start.speed = 230 + 120 * some;
        start.radius = part->radius;
        start.half_width = part->radius * 0.36f;
        start.seed = seed;
        it = off_.emplace(id, Off{hub, render::LooseWheel(start, [&link](float x, float y) {
                                      return link.ground_height(x, y);
                                  })}).first;
        if (!started_) {
            it->second.wheel.advance(kLongAgo);
        }
    } else {
        it->second.wheel.advance(seconds);
    }
    it->second.seen = true;
    current_ = &it->second;
    world_ = it->second.wheel.pose();
}

const Mat4* LooseWheels::world(const Scene::Part& part) const {
    // A wheel may consist of several parts round one hub.
    return current_ && part.wheel && render::length(part.hub - current_->hub) < part.radius * 0.5f ? &world_ : nullptr;
}

void LooseWheels::end_frame() {
    std::erase_if(off_, [](const auto& entry) { return !entry.second.seen; });
    for (auto& [id, off] : off_) {
        off.seen = false;
    }
    current_ = nullptr;
    started_ = true;
}

} // namespace oe::viewer
