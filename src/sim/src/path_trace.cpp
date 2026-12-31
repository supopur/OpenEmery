// Recording the pathfinder's decisions for the debug view (oe/sim/path_trace.hpp).
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"
#include "vehicle_geometry.hpp"
#include "walk_vehicle.hpp"

#include <algorithm>
#include <cmath>

namespace oe::sim {

void Simulation::trace_path(ObjectId unit) {
    if (unit != traced_) {
        traced_ = unit;
        traced_plans_.clear();
    }
}

PathPlan* Simulation::begin_plan(const Mover& m, PathPlanner planner, Vec3 from, Vec3 target) {
    if (!traced_ || m.id != traced_) {
        return nullptr;
    }
    if (traced_plans_.size() >= kMaxTracedPlans) {
        traced_plans_.erase(traced_plans_.begin());
    }
    PathPlan& plan = traced_plans_.emplace_back();
    plan.serial = ++plan_serial_;
    plan.tick = tick_;
    plan.planner = planner;
    plan.from = from;
    plan.target = target;
    return &plan;
}

void Simulation::end_plan(PathPlan* plan, const Mover& m, bool ok, double milliseconds) {
    if (!plan) {
        return;
    }
    plan->ok = ok;
    plan->milliseconds = static_cast<float>(milliseconds);
    if (ok) {
        for (const Waypoint& w : m.route) {
            plan->route.push_back(w.position);
        }
    }
}

// Keeps every n-th of the expanded places, so a long search stays a small message.
void Simulation::sample_explored(PathPlan& plan, const std::vector<std::uint32_t>& expanded, bool cells) const {
    plan.explored_total = static_cast<std::uint32_t>(expanded.size());
    const std::size_t stride = expanded.size() / kMaxExplored + 1;
    for (std::size_t i = 0; i < expanded.size(); i += stride) {
        Vec3 p = cells ? grid_.cell_center(expanded[i]) : roads_.nodes()[expanded[i]];
        if (cells) {
            p.z = ground_height(p.x, p.y);
        }
        plan.explored.push_back(p);
    }
}

PathLive Simulation::path_live(bool polygons) {
    PathLive live;
    const Mover* m = traced_ ? world_.mover(traced_) : nullptr;
    if (!m) {
        return live;
    }
    live.exists = true;
    live.vehicle = m->vehicle_like();
    live.position = world_.position(m->slot);
    if (polygons) {
        live.polygons = nav_mesh_.debug_polygons(live.position, 512, m->params.mover_class);
    }
    live.heading = m->heading;
    live.speed = m->speed;
    live.length = m->params.length;
    live.width = m->params.width;
    live.radius = world_.radius_xy(m->slot);
    live.next = m->next;
    // The green line shows the intended lane. The plan retains the road graph
    // coordinates for comparison. Keep one point per waypoint for live.next.
    const auto& route = m->route;
    const float lane = m->overtake_time > 0 ? -0.5f : kUsualLane;
    const auto offset = [&](std::size_t k) {
        return right_of(route[k].position, route[k + 1].position) * route[k].lane_distance(lane);
    };
    for (std::size_t i = 0; i < route.size(); ++i) {
        Vec3 q = route[i].position;
        if (i > 0 && i + 1 < route.size()) {
            q = lane_corner(route, i, lane, 0).point;
        } else if (route.size() > 1) {
            q = q + offset(i == 0 ? 0 : i - 1);
        }
        live.route.push_back(q);
    }
    live.blocker = m->blocker;
    live.lane_offset = m->lane_offset;
    live.blocked_time = m->blocked_time;
    live.jam_time = m->jam_time;
    live.overtake_time = m->overtake_time;
    live.reverse_time = m->reverse_time;
    live.backing = m->backing;
    live.queued = m->queued;
    live.lane_target = m->lane_target;
    live.lane_free = m->lane_free < 1e29f ? m->lane_free : -1;
    live.stall_time = m->stall_time;
    live.recovery_delay = m->recovery_delay;
    live.yield_time = m->yield_time;
    live.gear = m->next > 0 && m->next <= m->route.size() ? m->route[m->next - 1].gear : 0;
    live.action = m->actions.empty() ? 0 : static_cast<std::uint8_t>(static_cast<int>(m->actions.front().type) + 1);
    live.chasing = m->chasing;
    const Vec3 fwd{std::cos(m->heading) * 10, std::sin(m->heading) * 10, 0};
    const Vec3 ahead = live.position + fwd, back = live.position - fwd;
    if (live.vehicle) {
        live.forward_refused = collides(*m, live.position, ahead, m->heading, &live.forward_by);
        live.back_refused = collides(*m, live.position, back, m->heading, &live.back_by);
        build_vehicle_index(); // the last tick's may name movers that are gone
        const Gap gap = gap_ahead(*m);
        if (gap.id) {
            live.gap = gap.distance;
        }
    } else {
        live.radius = detail::kWalkRadius;
        live.blocked_time = m->avoid_time;
        live.phasing = m->avoid_time > detail::kWalkGiveUp;
        if (!m->house || interior_houses_.contains(m->house.value)) {
            live.forward_refused = !walk_clear(*m, live.position, ahead);
            live.back_refused = !walk_clear(*m, live.position, back);
        }
    }
    for (const Mover& o : world_.movers()) { // every mover: ten times a second, one unit
        if (o.id == m->id || !o.vehicle_like() || !o.collides || o.loaded_on || o.vehicle ||
            (world_.flags(o.slot) & (kHidden | kInVehicle | kUnplaced))) {
            continue;
        }
        const Vec3 at = world_.position(o.slot);
        const float distance_sq = distance_sq_xy(at, live.position);
        const float reach = (o.params.length + o.params.width) * 0.5f + detail::kWalkRadius + 10;
        if (!live.vehicle && !m->house && !live.phasing && distance_sq <= reach * reach &&
            std::abs(at.z - live.position.z) <= 300) {
            const detail::WalkBox box(at, o);
            if (box.push_out(live.position, ahead, *m)) {
                live.forward_refused = true;
                live.forward_by = o.id;
            }
            if (box.push_out(live.position, back, *m)) {
                live.back_refused = true;
                live.back_by = o.id;
            }
        }
        // Keep the step blockers visible even in a crowded vehicle depot.
        const auto blocker = [&](ObjectId id) { return id == live.forward_by || id == live.back_by; };
        if (blocker(o.id) || (live.others.size() < 64 && distance_sq < 1500 * 1500)) {
            const PathBox box{o.id, at, o.heading, o.params.length, o.params.width};
            if (live.others.size() < 64) {
                live.others.push_back(box);
            } else {
                auto it = std::find_if(live.others.rbegin(), live.others.rend(),
                                       [&](const PathBox& b) { return !blocker(b.id); });
                if (it != live.others.rend()) *it = box;
            }
        }
    }
    static_obstacles_.near(live.position.x, live.position.y, 1500, [&](const Obstacle& o) {
        if (live.obstacles.size() < 256) {
            live.obstacles.push_back(
                {o.id, {o.x, o.y, o.z_min}, o.heading, o.half_length * 2, o.half_width * 2, o.z_max - o.z_min});
        }
    });
    if (!grid_.empty() && m->params.mover_class != MoverClass::Airplane) {
        const float cell = grid_.cell_size();
        live.cell_size = cell;
        constexpr int kRadius = 16; // cells each way
        const auto here = grid_.cell_at(live.position.x, live.position.y);
        if (here) {
            const Vec3 centre = grid_.cell_center(*here);
            for (int dy = -kRadius; dy <= kRadius; ++dy) {
                for (int dx = -kRadius; dx <= kRadius; ++dx) {
                    const float x = centre.x + static_cast<float>(dx) * cell;
                    const float y = centre.y + static_cast<float>(dy) * cell;
                    if (grid_.cell_at(x, y) && !grid_.passable(m->params.mover_class, x, y)) {
                        live.blocked_cells.push_back({x, y, ground_height(x, y)});
                    }
                }
            }
        }
    }
    return live;
}

} // namespace oe::sim
