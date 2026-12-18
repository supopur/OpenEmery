// Vehicles leaving the road network: when the roads do not take a vehicle to its target, a
// planner that knows its size drives round what stands there (docs/sim.md).
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cmath>
#include <optional>

namespace oe::sim {
namespace {

constexpr float kThere = 150;         // a route ending this close to the target arrives
constexpr float kPlanFrom = 6000;     // targets this near are planned from the vehicle itself
constexpr float kMargin = 10;         // kept clear beside the vehicle
constexpr float kOffRoadCost = 3;     // per unit, against 1 on a road
constexpr float kStanding = 30;       // a slower vehicle is an obstacle

// Puts a plan's points after `route`. They are driven exactly (`manoeuvre`): steering along
// them as along a road cut corners and started turns the plan did not have.
template <typename Height>
void append_plan(std::vector<Waypoint>& route, const VehiclePlanResult& plan, Height&& height) {
    for (std::size_t i = 0; i < plan.points.size(); ++i) {
        route.back().gear = plan.backwards[i] ? std::int8_t{-1} : std::int8_t{1};
        Vec3 p = plan.points[i];
        p.z = height(p.x, p.y);
        route.push_back({p, 0, true});
    }
}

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
    const float ground = ground_height(position.x, position.y);
    box.z_min = ground + 30;
    box.z_max = ground + 150;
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

// The road's nearest point may lie beside or behind the vehicle, which would make it shuffle
// back and forth to get there. It joins the route further on instead, at the first point that
// is well ahead, along the way the road goes, and reachable in a straight line.
bool Simulation::join_ahead(Mover& m) {
    constexpr float kMinAhead = 300;  // the join is at least this far
    constexpr float kLook = 2500;     // of the route, searched for it
    constexpr float kBearing = 0.61f; // off the vehicle's heading at most (35 degrees)
    constexpr float kMerge = 1.05f;   // between the way there and the road's direction (60 degrees)
    constexpr float kStep = 100;
    const MoverClass cls = m.params.mover_class;
    if (!m.id || cls == MoverClass::Boat || cls == MoverClass::Ship || m.route.size() < 3) {
        return false;
    }
    const Vec3 from = m.route.front().position;
    const auto off = [](float a, float b) { return std::abs(std::remainder(a - b, 6.2831853f)); };
    const auto towards = [](Vec3 a, Vec3 b) { return std::atan2(b.y - a.y, b.x - a.x); };
    const auto ahead = [&](Vec3 q) {
        return distance_xy(from, q) >= kMinAhead && off(towards(from, q), m.heading) <= kBearing;
    };
    // Nothing to do when the first road point is already fine.
    if (ahead(m.route[1].position) || (distance_xy(from, m.route[1].position) < kMinAhead &&
                                       off(towards(from, m.route[1].position), m.heading) <= kBearing)) {
        return false;
    }
    gather_standing(m, standing_);
    const std::vector<ObjectId> ignore = touching(m, standing_);
    float along = 0;
    for (std::size_t i = 1; i + 1 < m.route.size() && along < kLook; ++i) {
        const Vec3 a = m.route[i].position, b = m.route[i + 1].position;
        const float length = distance_xy(a, b);
        const float road = towards(a, b);
        for (float s = 0; s < length && along + s < kLook; s += kStep) {
            const Vec3 q = lerp(a, b, s / length);
            if (!ahead(q) || off(towards(from, q), road) > kMerge || !sweep_free(m, from, q, standing_, ignore)) {
                continue;
            }
            Waypoint join = m.route[i];
            join.position = q;
            m.route.erase(m.route.begin() + 1, m.route.begin() + static_cast<std::ptrdiff_t>(i) + 1);
            m.route.insert(m.route.begin() + 1, join);
            return true;
        }
        along += length;
    }
    return false;
}

Simulation::PlanView Simulation::plan_view(const Mover& m) const {
    PlanView view;
    view.here = world_.position(m.slot);
    gather_standing(m, view.standing);
    view.touched = touching(m, view.standing);
    view.touched_static = touching(m, ObstacleSet{});
    return view;
}

bool Simulation::plans_in_background(const Mover& m) const {
    return setup_.async_planning && m.id && !m.traffic && !m.chasing && m.params.mover_class != MoverClass::Boat &&
           m.params.mover_class != MoverClass::Ship && world_.owner(m.slot) != kNoPlayer;
}

void Simulation::submit_plan(Mover& m, Vec3 target, std::vector<std::uint32_t> closed, bool road,
                             const PathPlan* plan) {
    constexpr std::uint64_t kTicks = 6; // long enough for most searches, short enough not to be seen
    PlanJob job;
    job.id = m.id;
    job.serial = ++plan_job_serial_;
    job.due = tick_ + kTicks;
    job.target = target;
    job.closed = std::move(closed);
    job.road = road;
    job.traced = plan ? plan->serial : 0;
    for (const Waypoint& w : m.route) {
        job.input.push_back(w.position);
    }
    Mover copy = m;
    copy.actions.clear();
    PlanView view = plan_view(m);
    job.result = std::async(std::launch::async, [this, copy = std::move(copy), view = std::move(view), target,
                                                 road, traced = plan != nullptr]() mutable {
        PlanResult result;
        PathPlan* log = traced ? &result.log : nullptr;
        detour(copy, target, log, view);
        if (road) {
            result.in_the_way = clear_road(copy, log, view);
        }
        result.route = std::move(copy.route);
        result.next = copy.next;
        return result;
    });
    m.planning = job.serial;
    m.plan_target = target;
    plan_jobs_.push_back(std::move(job));
}

void Simulation::apply_plans() {
    constexpr std::size_t kRoadTries = 4;
    constexpr float kRoadReach = 4000; // as in plan_vehicle
    while (!plan_jobs_.empty() && plan_jobs_.front().due <= tick_) {
        PlanJob job = std::move(plan_jobs_.front());
        plan_jobs_.erase(plan_jobs_.begin());
        PlanResult result = job.result.get();
        Mover* m = world_.mover(job.id);
        if (!m || m->planning != job.serial) {
            continue; // gone, or ordered elsewhere since
        }
        m->planning = 0;
        if (m->route.size() != job.input.size() ||
            !std::equal(job.input.begin(), job.input.end(), m->route.begin(), [](Vec3 a, const Waypoint& b) {
                return distance_xy(a, b.position) < 1;
            })) {
            continue; // something else gave it a route meanwhile
        }
        PathPlan* traced = nullptr;
        for (PathPlan& p : traced_plans_) {
            if (job.traced && p.serial == job.traced) {
                traced = &p;
            }
        }
        if (traced) {
            traced->log.insert(traced->log.end(), result.log.log.begin(), result.log.log.end());
            traced->explored.insert(traced->explored.end(), result.log.explored.begin(), result.log.explored.end());
            traced->explored_total += result.log.explored_total;
            traced->route.clear();
            for (const Waypoint& w : result.route) {
                traced->route.push_back(w.position);
            }
        }
        const Vec3 from = world_.position(m->slot);
        bool ok = !result.route.empty() && (job.road || distance_xy(result.route.back().position, from) > 1);
        if (ok && result.in_the_way) {
            // Another way by road, or none.
            const bool water = false;
            const auto edge = roads_.nearest(*result.in_the_way, water, kRoadReach);
            const auto start = roads_.nearest(from, water, kRoadReach, m->heading);
            const auto goal = roads_.nearest(job.target, water, 1e9f);
            ok = false;
            if (job.closed.size() < kRoadTries && edge && start && goal && edge->edge != start->edge &&
                edge->edge != goal->edge) {
                job.closed.push_back(edge->edge);
                if (roads_.find_route(*start, *goal, route_scratch_, route_points_, m->heading, nullptr,
                                      &job.closed)) {
                    plan_vehicle(*m, from, job.target, std::move(job.closed)); // waits again
                    continue;
                }
            }
        }
        if (!ok) {
            m->route.clear();
            finish_action(*m, false);
            continue;
        }
        m->route = std::move(result.route);
        m->next = result.next;
    }
}

// Buildings and props standing on the road: the lane the vehicle would drive is tested along the
// whole route, and each obstructed stretch replaced by a way round it. Vehicles on the road are
// left to the driving (nudging past, overtaking).
std::optional<Vec3> Simulation::clear_road(Mover& m, PathPlan* plan, const PlanView& view) const {
    constexpr float kStep = 60;
    constexpr float kBefore = 350; // leaves the lane this far before the obstruction
    constexpr float kAfter = 300;  // and is back this far past it
    constexpr int kMaxStretches = 6;
    const MoverClass cls = m.params.mover_class;
    if (!m.id || m.traffic || m.chasing || cls == MoverClass::Boat || cls == MoverClass::Ship ||
        static_obstacles_.empty()) {
        return std::nullopt;
    }
    const std::vector<ObjectId>& ignore = view.touched_static;
    const float lane = m.response == Response::LightsAndSiren ? 0.0f : 0.5f;

    for (int stretch = 0; stretch <= kMaxStretches; ++stretch) {
        // The driven line, sampled.
        struct Sample {
            Vec3 at;
            float heading;
            std::size_t segment;
            float along;
        };
        std::vector<Sample> line;
        float along = 0;
        for (std::size_t i = 0; i + 1 < m.route.size(); ++i) {
            const Vec3 a = m.route[i].position, b = m.route[i + 1].position;
            const float length = distance_xy(a, b);
            if (length < 1) {
                continue;
            }
            const Vec3 right{(b.y - a.y) / length, -(b.x - a.x) / length, 0};
            const float heading = std::atan2(b.y - a.y, b.x - a.x);
            for (float s = 0; s < length; s += kStep) {
                line.push_back({lerp(a, b, s / length) + right * (m.route[i].half_width * lane), heading, i,
                                along + s});
            }
            along += length;
        }
        const auto obstructed = [&](const Sample& s) {
            Obstacle box;
            box.x = s.at.x;
            box.y = s.at.y;
            box.heading = s.heading;
            box.half_length = std::max(m.params.length, 100.0f) * 0.5f;
            box.half_width = std::max(m.params.width, 60.0f) * 0.5f;
            box.z_min = s.at.z + 30;
            box.z_max = s.at.z + 150;
            return static_obstacles_.blocked(box, &ignore);
        };
        std::size_t first = 0;
        while (first < line.size() && !obstructed(line[first])) {
            ++first;
        }
        if (first == line.size()) {
            return std::nullopt; // clear
        }
        const Vec3 where = line[first].at;
        if (stretch == kMaxStretches) {
            return where;
        }
        std::size_t last = first;
        for (std::size_t i = first + 1; i < line.size() && line[i].along - line[last].along <= kAfter; ++i) {
            if (obstructed(line[i])) {
                last = i;
            }
        }
        std::size_t in = first, out = last;
        while (in > 0 && line[first].along - line[in].along < kBefore) {
            --in;
        }
        while (out + 1 < line.size() && line[out].along - line[last].along < kAfter) {
            ++out;
        }
        if (out <= last) {
            return where; // the obstruction reaches to the end of the route
        }
        const bool from_start = line[in].along < 1;
        VehiclePlanRequest request;
        request.start = from_start ? m.route.front().position : line[in].at;
        request.heading = from_start ? m.heading : line[in].heading;
        request.goal = line[out].at;
        request.turn_radius = std::max(m.params.turn_radius, 120.0f);
        request.goal_radius = 100;
        request.budget = 20000;
        request.reverse = from_start; // no backing up in the middle of the road
        request.kerb_cost = 600;
        request.ground = [&](Vec3 position, float heading, bool& on_road) {
            if (!footprint_free(m, position, heading, view.standing, ignore)) {
                return -1.0f;
            }
            on_road = !grid_.empty() && grid_.deck_height(position.x, position.y).has_value();
            return on_road ? 1.0f : 3.0f;
        };
        VehiclePlanResult result;
        if (!plan_around(request, result) || !result.reached) {
            return where;
        }
        std::vector<Waypoint> route(m.route.begin(),
                                    m.route.begin() + static_cast<std::ptrdiff_t>(line[in].segment) + 1);
        if (!from_start) {
            route.push_back({line[in].at, 0, false});
        } else {
            route.assign(1, m.route.front());
        }
        route.back().half_width = 0;
        append_plan(route, result, [&](float x, float y) { return ground_height(x, y); });
        // Back in the lane: the rest of the route from the segment the way round ends on.
        const std::size_t segment = line[out].segment;
        route.back().half_width = m.route[segment].half_width;
        route.back().ground = m.route[segment].ground;
        route.insert(route.end(), m.route.begin() + static_cast<std::ptrdiff_t>(segment) + 1, m.route.end());
        m.route = std::move(route);
        m.next = 1;
        if (plan) {
            plan->log.push_back("Something stands on the road: goes round it.");
        }
    }
    return std::nullopt;
}

// Replaces the end of m.route when it does not take the vehicle to `target`.
void Simulation::detour(Mover& m, Vec3 target, PathPlan* plan, const PlanView& view) const {
    const MoverClass cls = m.params.mover_class;
    if (!m.id || m.traffic || cls == MoverClass::Boat || cls == MoverClass::Ship || m.route.size() < 2) {
        return; // a probe of driving_distance, water, or traffic (too many to plan for)
    }
    auto note = [&](std::string text) {
        if (plan) {
            plan->log.push_back(std::move(text));
        }
    };
    const std::vector<ObjectId>& ignore = view.touched;
    const Vec3 end = m.route.back().position;
    bool clear = true; // the legs off the road
    for (std::size_t i = 0; i + 1 < m.route.size() && clear; ++i) {
        if (m.route[i].half_width <= 0 && distance_xy(m.route[i].position, m.route[i + 1].position) > 30) {
            clear = sweep_free(m, m.route[i].position, m.route[i + 1].position, view.standing, ignore);
        }
    }
    if (distance_xy(end, target) <= kThere && clear) {
        return;
    }
    note(clear ? "The road route ends short of the target: looking for a way round."
               : "Something stands in the way off the road: looking for a way round.");

    // From the vehicle, or for a far target from a point of the road route before its end.
    std::size_t keep = 0; // route points kept; 0: plan from the vehicle
    const Vec3 here = view.here;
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
    request.budget = 60000;
    request.ground = [&](Vec3 position, float heading, bool& on_road) {
        if (!footprint_free(m, position, heading, view.standing, ignore)) {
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
    append_plan(m.route, result, [&](float x, float y) { return ground_height(x, y); });
    m.next = 1;
    note(std::string(result.reached ? "Found a way round: " : "Gets as near as it can: ") +
         std::to_string(result.points.size()) + " points, " + std::to_string(expanded.size()) + " poses tried.");
}

} // namespace oe::sim
