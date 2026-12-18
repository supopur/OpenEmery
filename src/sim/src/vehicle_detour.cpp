// Vehicles leaving the road network: when the roads do not take a vehicle to its target, a
// planner that knows its size drives round what stands there (docs/sim.md).
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cmath>

namespace oe::sim {
namespace {

constexpr float kThere = 150;         // a route ending this close to the target arrives
constexpr float kPlanFrom = 6000;     // targets this near are planned from the vehicle itself
constexpr float kMargin = 10;         // kept clear beside the vehicle
constexpr float kOffRoadCost = 3;     // per unit, against 1 on a road
constexpr float kStanding = 30;       // a slower vehicle is an obstacle

} // namespace

// What stands now that the buildings and props do not: vehicles not moving and people.
void Simulation::gather_standing(const Mover& self, ObstacleSet& out) const {
    out.clear();
    for (const Mover& o : world_.movers()) {
        if (o.id == self.id || std::abs(o.speed) > kStanding || o.loaded_on || o.vehicle || !o.collides ||
            (world_.flags(o.slot) & (kHidden | kInVehicle | kInHouse)) != 0 ||
            std::find(self.waggons.begin(), self.waggons.end(), o.id) != self.waggons.end()) {
            continue;
        }
        const Vec3 p = world_.position(o.slot);
        Obstacle box;
        box.id = o.id;
        box.x = p.x;
        box.y = p.y;
        box.z_min = p.z;
        box.z_max = p.z + 150;
        box.heading = o.heading;
        if (o.vehicle_like()) {
            box.half_length = o.params.length * 0.5f;
            box.half_width = o.params.width * 0.5f;
        } else {
            box.half_length = box.half_width = 20;
        }
        out.add(box);
    }
}

bool Simulation::footprint_free(const Mover& m, Vec3 position, float heading, const ObstacleSet& standing,
                                const std::vector<ObjectId>& ignore) const {
    Obstacle box;
    box.x = position.x;
    box.y = position.y;
    box.heading = heading;
    box.half_length = std::max(m.params.length, 100.0f) * 0.5f;
    box.half_width = std::max(m.params.width, 60.0f) * 0.5f + kMargin;
    if (!grid_.empty()) {
        const float c = std::cos(heading), s = std::sin(heading);
        for (const float along : {-0.9f, 0.0f, 0.9f}) {
            for (const float across : {-0.7f, 0.7f}) {
                const float x = position.x + c * along * box.half_length - s * across * box.half_width;
                const float y = position.y + s * along * box.half_length + c * across * box.half_width;
                if (!grid_.passable(m.params.mover_class, x, y)) {
                    return false;
                }
            }
        }
    }
    return !static_obstacles_.blocked(box, &ignore) && !standing.blocked(box, &ignore);
}

bool Simulation::sweep_free(const Mover& m, Vec3 a, Vec3 b, const ObstacleSet& standing,
                            const std::vector<ObjectId>& ignore) const {
    const float length = distance_xy(a, b);
    const float heading = std::atan2(b.y - a.y, b.x - a.x);
    const int steps = std::min(200, static_cast<int>(length / 60) + 1);
    for (int i = 1; i <= steps; ++i) {
        if (!footprint_free(m, lerp(a, b, static_cast<float>(i) / static_cast<float>(steps)), heading, standing,
                            ignore)) {
            return false;
        }
    }
    return true;
}

// What the vehicle already touches: it may drive out of it.
std::vector<ObjectId> Simulation::touching(const Mover& m, const ObstacleSet& standing) const {
    Obstacle box;
    const Vec3 p = world_.position(m.slot);
    box.x = p.x;
    box.y = p.y;
    box.heading = m.heading;
    box.half_length = std::max(m.params.length, 100.0f) * 0.5f;
    box.half_width = std::max(m.params.width, 60.0f) * 0.5f + kMargin;
    std::vector<ObjectId> out;
    for (const ObstacleSet* set : {&static_obstacles_, &standing}) {
        set->near(box.x, box.y, box.half_length, [&](const Obstacle& o) {
            if (overlaps(box, o)) {
                out.push_back(o.id);
            }
        });
    }
    return out;
}

// Replaces the end of m.route when it does not take the vehicle to `target`.
void Simulation::detour(Mover& m, Vec3 target, PathPlan* plan) {
    const MoverClass cls = m.params.mover_class;
    if (!m.id || cls == MoverClass::Boat || cls == MoverClass::Ship || m.route.size() < 2) {
        return; // a probe of driving_distance, or water
    }
    auto note = [&](std::string text) {
        if (plan) {
            plan->log.push_back(std::move(text));
        }
    };
    gather_standing(m, standing_);
    const std::vector<ObjectId> ignore = touching(m, standing_);
    const Vec3 end = m.route.back().position;
    bool clear = true; // the legs off the road
    for (std::size_t i = 0; i + 1 < m.route.size() && clear; ++i) {
        if (m.route[i].half_width <= 0 && distance_xy(m.route[i].position, m.route[i + 1].position) > 30) {
            clear = sweep_free(m, m.route[i].position, m.route[i + 1].position, standing_, ignore);
        }
    }
    if (distance_xy(end, target) <= kThere && clear) {
        return;
    }
    note(clear ? "The road route ends short of the target: looking for a way round."
               : "Something stands in the way off the road: looking for a way round.");

    // From the vehicle, or for a far target from a point of the road route before its end.
    std::size_t keep = 0; // route points kept; 0: plan from the vehicle
    const Vec3 here = world_.position(m.slot);
    if (distance_xy(here, target) > kPlanFrom) {
        for (std::size_t i = m.route.size(); i-- > 1;) {
            if (distance_xy(m.route[i].position, target) > kPlanFrom * 0.5f) {
                keep = i + 1;
                break;
            }
        }
    }
    VehiclePlanRequest request;
    request.start = keep ? m.route[keep - 1].position : here;
    request.heading = keep >= 2 ? std::atan2(request.start.y - m.route[keep - 2].position.y,
                                             request.start.x - m.route[keep - 2].position.x)
                                : m.heading;
    request.goal = target;
    request.turn_radius = std::max(m.params.turn_radius, 120.0f);
    request.goal_radius = kThere * 0.7f;
    request.ground = [&](Vec3 position, float heading, bool& on_road) {
        if (!footprint_free(m, position, heading, standing_, ignore)) {
            return -1.0f;
        }
        on_road = false;
        if (!grid_.empty()) {
            if (const auto cell = grid_.cell_at(position.x, position.y)) {
                on_road = grid_.deck_height(position.x, position.y).has_value();
            }
        }
        return on_road ? 1.0f : kOffRoadCost;
    };
    VehiclePlanResult result;
    std::vector<Vec3> expanded;
    const bool found = plan_around(request, result, plan ? &expanded : nullptr);
    if (plan) {
        plan->explored_total += static_cast<std::uint32_t>(expanded.size());
        const std::size_t stride = expanded.size() / kMaxExplored + 1;
        for (std::size_t i = 0; i < expanded.size() && plan->explored.size() < kMaxExplored; i += stride) {
            plan->explored.push_back({expanded[i].x, expanded[i].y, ground_height(expanded[i].x, expanded[i].y)});
        }
    }
    if (!found || (clear && result.end_distance > distance_xy(end, target) - 100)) {
        note("No way found that gets nearer: keeps the road route.");
        return;
    }
    if (keep) {
        m.route.resize(keep);
    } else {
        m.route.assign(1, {here, 0, true});
    }
    m.route.back().half_width = 0;
    m.route.back().ground = true;
    for (Vec3 p : result.points) {
        p.z = ground_height(p.x, p.y);
        m.route.push_back({p, 0, true});
    }
    m.next = 1;
    note(std::string(result.reached ? "Found a way round: " : "Gets as near as it can: ") +
         std::to_string(result.points.size()) + " points, " + std::to_string(expanded.size()) + " poses tried.");
}

} // namespace oe::sim
