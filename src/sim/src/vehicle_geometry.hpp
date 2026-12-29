// Shapes of vehicles on the ground, shared by the driving code (vehicle_drive.cpp) and the local
// planner (vehicle_local.cpp). Internal to src/sim.
#pragma once

#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace oe::sim {
namespace {

constexpr std::uint8_t kRoadEntry = 2; // first leg of a scripted move from outside navigation
constexpr float kVehicleCell = 1024; // vehicle index cell size
[[maybe_unused]] Obstacle vehicle_box(Vec3 pos, float heading, const MoverParams& p) {
    return {pos.x, pos.y, std::max(p.length, 100.f) * 0.5f, std::max(p.width, 60.f) * 0.5f,
            heading, pos.z + 30, pos.z + 150, {}};
}

// What another mover is to a vehicle, for the driver's collision check and for the plans alike. A
// plan that turned a person's box with them passed by a hand's breadth where the driver, whose box
// is not turned, saw a corner in the way and stood there for good.
[[maybe_unused]] Obstacle mover_box(Vec3 pos, const Mover& other) {
    Obstacle box = other.vehicle_like() ? vehicle_box(pos, other.heading, other.params)
                                        : Obstacle{pos.x, pos.y, 18, 18, 0, pos.z, pos.z + 150, {}};
    box.id = other.id;
    return box;
}

[[maybe_unused]] Vec3 right_of(Vec3 a, Vec3 b) {
    const float dx = b.x - a.x, dy = b.y - a.y, len = std::sqrt(dx * dx + dy * dy);
    return len > 0 ? Vec3{dy / len, -dx / len, 0} : Vec3{};
}

struct LaneCorner {
    Vec3 point, incoming;
    float angle;
};

// Intersect the two offset lane lines. At a width change on a slight bend
// their intersection can be several streets away. Blend across the node there.
[[maybe_unused]] LaneCorner lane_corner(const std::vector<Waypoint>& route, std::size_t k, float lane, float shift) {
    const Vec3 node = route[k].position;
    const Vec3 n = right_of(route[k - 1].position, node), t = right_of(node, route[k + 1].position);
    const Vec3 incoming{-n.y, n.x, 0};
    const float a = route[k - 1].lane_distance(lane) + shift, b = route[k].lane_distance(lane) + shift;
    const Vec3 p = node + n * a, q = node + t * b;
    const float cross = n.x * t.y - n.y * t.x, dot = n.x * t.x + n.y * t.y;
    const float angle = std::atan2(cross, dot);
    if (std::abs(angle) >= 0.05f && std::abs(cross) >= 1e-3f) {
        const float along = (b - a * dot) / cross;
        if (std::abs(along) <= 3 * std::max(std::abs(a), std::abs(b))) {
            return {p + incoming * along, incoming, angle};
        }
    }
    return {(p + q) * 0.5f, incoming, 0};
}

// How steeply a vehicle moves over to a new lane shift (Mover::lane_offset): sideways units per
// unit driven, about 15 degrees (20 in a chase). The local planner tests the shift with the
// yaw this gives. Moving over at a fixed sideways speed swung a slow car's body across the lane,
// nose first into what stands at the kerb.
[[maybe_unused]] float lane_shift_slope(const Mover& m) {
    return m.chasing ? 0.36f : 0.27f;
}

// Distance on the ground between segments ab and cd.
[[maybe_unused]] float segment_distance(Vec3 a, Vec3 b, Vec3 c, Vec3 d) {
    auto point_segment = [](Vec3 p, Vec3 s0, Vec3 s1) {
        const float dx = s1.x - s0.x, dy = s1.y - s0.y, len = dx * dx + dy * dy;
        const float t = len > 0 ? std::clamp(((p.x - s0.x) * dx + (p.y - s0.y) * dy) / len, 0.0f, 1.0f) : 0.0f;
        const float ex = s0.x + dx * t - p.x, ey = s0.y + dy * t - p.y;
        return std::sqrt(ex * ex + ey * ey);
    };
    auto side = [](Vec3 o, Vec3 p, Vec3 q) { return (p.x - o.x) * (q.y - o.y) - (p.y - o.y) * (q.x - o.x); };
    const float d1 = side(a, b, c), d2 = side(a, b, d), d3 = side(c, d, a), d4 = side(c, d, b);
    if (((d1 > 0) != (d2 > 0)) && ((d3 > 0) != (d4 > 0))) {
        return 0;
    }
    return std::min({point_segment(a, c, d), point_segment(b, c, d), point_segment(c, a, b), point_segment(d, a, b)});
}

// Waggons coupled behind `m` and what it carries ride with it: never in its way.
[[maybe_unused]] bool tows(const Mover& m, ObjectId other) {
    return std::find(m.waggons.begin(), m.waggons.end(), other) != m.waggons.end() ||
           std::find(m.carried_objects.begin(), m.carried_objects.end(), other) != m.carried_objects.end();
}

// A vehicle's footprint as a capsule: the segment along its length (less the
// rounded ends), radius half its width.
[[maybe_unused]] std::pair<Vec3, Vec3> spine(Vec3 centre, float heading, const MoverParams& p) {
    const float half = std::max(0.0f, (p.length - p.width) * 0.5f);
    const Vec3 d{std::cos(heading) * half, std::sin(heading) * half, 0};
    return {centre - d, centre + d};
}

} // namespace

template <typename Fn> void Simulation::for_each_vehicle_near(Vec3 p, Fn&& fn) const {
    const auto cx = static_cast<std::int32_t>(std::floor(p.x / kVehicleCell)) + 1024;
    const auto cy = static_cast<std::int32_t>(std::floor(p.y / kVehicleCell)) + 1024;
    const auto& movers = world_.movers();
    for (std::int32_t dy = -1; dy <= 1; ++dy) {
        for (std::int32_t dx = -1; dx <= 1; ++dx) {
            const std::uint32_t key =
                (static_cast<std::uint32_t>(cy + dy) << 16) | (static_cast<std::uint32_t>(cx + dx) & 0xffff);
            auto it = std::lower_bound(vehicle_cells_.begin(), vehicle_cells_.end(), std::pair{key, 0u});
            for (; it != vehicle_cells_.end() && it->first == key; ++it) {
                fn(movers[it->second]);
            }
        }
    }
}

} // namespace oe::sim
