// Vehicles leaving the road network: when the roads do not take a vehicle to its target, a
// planner that knows its size drives round what stands there (docs/sim.md).
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"
#include "vehicle_geometry.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <mutex>
#include <optional>
#include <thread>

namespace oe::sim {
namespace {

constexpr float kThere = 150;         // a route ending this close to the target arrives
constexpr float kApproach = 600;      // road distance reserved for the final manoeuvre
constexpr float kMargin = 4;          // kept clear beside the vehicle
constexpr float kOffRoadCost = 3;     // per unit, against 1 on a road
constexpr float kStanding = 30;       // a slower vehicle is an obstacle

// The tick and the FIFO route worker must never share a Detour query.
NavMeshScratch& vehicle_scratch() {
    thread_local NavMeshScratch scratch;
    return scratch;
}

// A unit entering at a map edge can have its rear (or nose) outside the
// playable mesh. A normal first arc rejects even its midpoint. Roll straight
// until the entire body fits, then let the ordinary search handle steering.
// At most one length without rotation: the starting and ending boxes cover
// the whole sweep, so every newly occupied strip must pass the final check.
void enter_ground(const NavGrid& grid, const Mover& m, VehiclePlanRequest& request, PathPlan* plan) {
    if (grid.empty()) return;
    const Vec3 forward{std::cos(request.heading), std::sin(request.heading), 0};
    const Vec3 side{-forward.y, forward.x, 0};
    const float length = std::max(m.params.length, 100.f);
    const float width = std::max(m.params.width, 60.f) * 0.5f + kMargin;
    for (const float direction : {1.f, -1.f}) {
        if (direction < 0 && !request.reverse) break;
        const Vec3 trailing = request.start - forward * (direction * length * 0.5f);
        const auto outside = [&](Vec3 p) {
            const auto cell = grid.cell_at(p.x, p.y);
            return !cell || grid.open_type(*cell) == NavGrid::kOutside;
        };
        if (!outside(trailing) && !outside(trailing + side * width) && !outside(trailing - side * width)) {
            continue;
        }
        bool road = false;
        if (request.ground(request.start, request.heading, road) >= 0) return;
        for (int step = 1; step <= 8; ++step) {
            const Vec3 at = request.start + forward * (direction * length * static_cast<float>(step) / 8);
            if (request.ground(at, request.heading, road) < 0) continue;
            request.start = at;
            if (plan) plan->log.push_back(direction > 0 ? "Pulls forward onto playable ground."
                                                        : "Reverses onto playable ground.");
            return;
        }
    }
}

// Puts a plan's points after `route`. They are driven exactly (`manoeuvre`): steering along
// them as along a road cut corners and started turns the plan did not have.
template <typename Height>
void append_plan(std::vector<Waypoint>& route, Vec3 stands, const VehiclePlanRequest& request,
                 const VehiclePlanResult& plan, Height&& height) {
    // `stands`: the vehicle's place at the last point, beside it when it comes along a lane.
    const Vec3 entry = request.start - stands;
    if (distance_xy(stands, request.start) > 1) {
        const float along = entry.x * std::cos(request.heading) + entry.y * std::sin(request.heading);
        route.back().gear = along < 0 ? -1 : 1;
        route.push_back({request.start, 0, true});
        route.back().heading = request.heading;
    }
    for (std::size_t i = 0; i < plan.points.size(); ++i) {
        route.back().gear = plan.backwards[i] ? std::int8_t{-1} : std::int8_t{1};
        Vec3 p = plan.points[i];
        p.z = height(p.x, p.y);
        route.push_back({p, 0, true});
        route.back().heading = plan.headings[i];
    }
}

} // namespace

// Only freeze moving traffic into a plan within the driver's lookahead. The collision
// recovery check must never exempt a moving car just because it has come close.
void Simulation::gather_standing(const Mover& self, ObstacleSet& out, bool planning,
                                 ObstacleSet* vehicles) const {
    out.clear();
    const Vec3 here = world_.position(self.slot);
    for (const Mover& o : world_.movers()) {
        if (o.id == self.id || o.loaded_on || o.vehicle || !o.collides ||
            (world_.flags(o.slot) & (kHidden | kInVehicle | kInHouse)) != 0 ||
            std::find(self.waggons.begin(), self.waggons.end(), o.id) != self.waggons.end()) {
            continue;
        }
        const Vec3 p = world_.position(o.slot);
        if (std::abs(o.speed) > kStanding &&
            (!planning || !o.vehicle_like() ||
             distance_xy(here, p) > kVehicleLookAhead + (self.params.length + o.params.length) * 0.5f)) {
            continue;
        }
        Obstacle box = mover_box(p, o);
        box.z_min = p.z;
        if (vehicles && o.vehicle_like()) {
            vehicles->add(box);
        }
        out.add(box);
    }
}

bool Simulation::vehicle_line_passable(MoverClass cls, Vec3 from, Vec3 to) const {
    if (nav_mesh_.empty() || cls == MoverClass::Boat || cls == MoverClass::Ship) {
        return grid_.empty() || grid_.line_passable(cls, from, to);
    }
    return nav_mesh_.line_passable(cls, from, to, vehicle_scratch());
}

bool Simulation::footprint_free(const Mover& m, Vec3 position, float heading, const ObstacleSet& standing,
                                const std::vector<ObjectId>& ignore, bool any_ground) const {
    Obstacle box;
    box.x = position.x;
    box.y = position.y;
    box.heading = heading;
    box.half_length = std::max(m.params.length, 100.0f) * 0.5f;
    box.half_width = std::max(m.params.width, 60.0f) * 0.5f + kMargin;
    const float ground = ground_height_near(position); // position.z says which side of a bridge
    box.z_min = ground + 30;
    box.z_max = ground + 150;
    // The boxes are far cheaper to ask than the ground.
    if (static_obstacles_.blocked(box, &ignore) || standing.blocked(box, &ignore)) {
        return false;
    }
    if (any_ground) {
        return true;
    }
    if (!nav_mesh_.empty()) {
        if (!nav_mesh_.footprint_passable(m.params.mover_class,
                                         {box.x, box.y, box.half_length, box.half_width, heading},
                                           under_bridge_possible(box.x, box.y)
                                               ? ground : std::numeric_limits<float>::quiet_NaN())) {
            return false;
        }
    } else if (!grid_.empty()) {
        const float c = std::cos(heading), s = std::sin(heading);
        for (const float along : {-0.9f, 0.0f, 0.9f}) {
            for (const float across : {-0.7f, 0.7f}) {
                const float x = position.x + c * along * box.half_length - s * across * box.half_width;
                const float y = position.y + s * along * box.half_length + c * across * box.half_width;
                if (!grid_.terrain_passable(m.params.mover_class, x, y)) {
                    return false;
                }
            }
        }
    }
    return true;
}

int Simulation::ground_points(const Mover& m, Vec3 position, float heading) const {
    constexpr int kAlong = 2, kAcross = 1;
    const float c = std::cos(heading), s = std::sin(heading);
    const float length = std::max(m.params.length, 100.0f) * 0.5f / kAlong;
    const float width = std::max(m.params.width, 60.0f) * 0.5f / kAcross;
    int on = 0;
    for (int i = -kAlong; i <= kAlong; ++i) {
        for (int j = -kAcross; j <= kAcross; ++j) {
            const float along = static_cast<float>(i) * length, across = static_cast<float>(j) * width;
            on += grid_.empty() || grid_.terrain_passable(m.params.mover_class, position.x + c * along - s * across,
                                                  position.y + s * along + c * across);
        }
    }
    return on;
}

bool Simulation::pose_free(const Mover& m, Vec3 position, float heading, const PlanView& view) const {
    static const std::vector<ObjectId> kNothing;
    const bool near_start = distance_xy(position, view.here) < std::max(m.params.length, 100.0f) * 0.75f;
    // Planned poses carry no height of their own: the vehicle's level.
    if (!footprint_free(m, {position.x, position.y, view.here.z}, heading, view.standing,
                        near_start ? view.touched : kNothing,
                        near_start && view.off_ground)) {
        return false;
    }
    if (near_start && view.off_ground && ground_points(m, position, heading) < view.on_ground) {
        return false;
    }
    if (const auto cell = grid_.cell_at(position.x, position.y); cell && grid_.water_cell(*cell)) {
        return false;
    }
    return true;
}

RoadGraph::Place Simulation::access(const Mover& m, Vec3 place, const RoadGraph::Place& nearest,
                                    const PlanView& view, PathPlan* plan) const {
    constexpr float kReach = 2400;
    const auto& edges = roads_.edges();
    if (nearest.distance <= edges[nearest.edge].half_width || nearest.distance > kReach) {
        return nearest;
    }
    const auto clear = [&](Vec3 to) {
        const float length = distance_xy(place, to);
        const float heading = heading_to(place, to);
        for (float s = std::min(length, 60.0f); s < length; s += 60) {
            if (!pose_free(m, lerp(place, to, s / length), heading, view)) {
                return false;
            }
        }
        return true;
    };
    if (clear(nearest.point)) {
        return nearest;
    }
    const GroundFlood flood(place, kReach, [&](Vec3 p, float heading) { return pose_free(m, p, heading, view); });
    view.spent += flood.tried() / 4;
    const auto& nodes = roads_.nodes();
    RoadGraph::Place best = nearest;
    float least = 1e30f;
    for (std::uint32_t i = 0; i < edges.size(); ++i) {
        const auto& e = edges[i];
        const Vec3 a = nodes[e.a], b = nodes[e.b];
        if (e.water || std::max(a.x, b.x) < place.x - kReach || std::min(a.x, b.x) > place.x + kReach ||
            std::max(a.y, b.y) < place.y - kReach || std::min(a.y, b.y) > place.y + kReach) {
            continue;
        }
        const int steps = std::max(1, static_cast<int>(e.length / 60));
        for (int k = 0; k <= steps; ++k) {
            const float t = static_cast<float>(k) / static_cast<float>(steps);
            const Vec3 p = lerp(a, b, t);
            if (const float d = flood.distance(p); d >= 0 && d < least) {
                least = d;
                best = {i, t, p, distance_xy(place, p)};
            }
        }
    }
    if (plan) {
        char text[160];
        if (least > 1e29f) {
            std::snprintf(text, sizeof(text), "The place %.0f %.0f is shut in: no street can be driven to from it.",
                          static_cast<double>(place.x), static_cast<double>(place.y));
        } else {
            std::snprintf(text, sizeof(text), "The way between %.0f %.0f and the streets is %.0f units, to %.0f %.0f.",
                          static_cast<double>(place.x), static_cast<double>(place.y), static_cast<double>(least),
                          static_cast<double>(best.point.x), static_cast<double>(best.point.y));
        }
        plan->log.push_back(text);
    }
    return best;
}

bool Simulation::step_free(const Mover& m, Vec3 from, float from_heading, Vec3 to, float to_heading,
                           const PlanView& view) const {
    if (view.inside.empty() || distance_xy(from, view.here) > std::max(m.params.length, 100.0f) * 1.5f) {
        return true;
    }
    const float turn = wrap_angle(to_heading - from_heading);
    from.z = to.z = view.here.z;
    Obstacle last = vehicle_box(from, from_heading, m.params);
    const float travel = distance_xy(from, to) + std::abs(turn) * std::hypot(last.half_length, last.half_width);
    const int steps = std::max(1, static_cast<int>(std::ceil(travel / 10)));
    for (int i = 1; i <= steps; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(steps);
        const Obstacle next = vehicle_box(lerp(from, to, t), from_heading + turn * t, m.params);
        for (const Obstacle& o : view.inside) {
            if (overlaps(next, o) && overlap_depth(next, o) >= overlap_depth(last, o)) {
                return false;
            }
        }
        last = next;
    }
    return true;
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
bool Simulation::join_ahead(Mover& m, const PlanView& view) const {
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
    float along = 0;
    for (std::size_t i = 1; i + 1 < m.route.size() && along < kLook; ++i) {
        const Vec3 a = m.route[i].position, b = m.route[i + 1].position;
        const float length = distance_xy(a, b);
        const float road = towards(a, b);
        for (float s = 0; s < length && along + s < kLook; s += kStep) {
            const Vec3 q = lerp(a, b, s / length);
            if (!ahead(q) || off(towards(from, q), road) > kMerge || !sweep_free(m, from, q, view.standing, view.touched)) {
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
    gather_standing(m, view.standing, true, &view.vehicles);
    view.touched = touching(m, view.standing);
    // Not only what it touches: the margin is beside the body, not before and behind it, and a post
    // at a corner can lie between two poses of the first arc.
    const Obstacle body = vehicle_box(view.here, m.heading, m.params);
    Obstacle round = body;
    round.half_length += 90;
    round.half_width += 90;
    for (const ObstacleSet* set : {&static_obstacles_, static_cast<const ObstacleSet*>(&view.standing)}) {
        set->near(body.x, body.y, std::hypot(round.half_length, round.half_width), [&](const Obstacle& o) {
            if (o.z_max > body.z_min && o.z_min < body.z_max && overlaps(round, o)) {
                view.inside.push_back(o);
            }
        });
    }
    view.off_ground = !footprint_free(m, view.here, m.heading, ObstacleSet{}, view.touched);
    view.on_ground = view.off_ground ? ground_points(m, view.here, m.heading) : 0;
    view.player_unit = is_player_unit(m.id);
    view.road_user = road_user(m);
    view.may_pass = setup_.unstuck_player_vehicles && view.player_unit;
    return view;
}

bool Simulation::plans_in_background(const Mover& m) const {
    return setup_.async_planning && m.id && !m.traffic && !m.chasing && m.params.mover_class != MoverClass::Boat &&
           m.params.mover_class != MoverClass::Ship && is_player_unit(m.id);
}

// One FIFO per simulation. The worker joins before the navigation data is destroyed.
struct Simulation::RouteWorker {
    using Task = std::packaged_task<PlanResult(RoadSearch&)>;
    std::mutex mutex;
    std::condition_variable ready;
    std::deque<Task> queue;
    bool stopping = false;
    std::thread thread{[this] {
        RoadSearch search;
        for (;;) {
            std::unique_lock lock(mutex);
            ready.wait(lock, [this] { return stopping || !queue.empty(); });
            if (stopping) {
                return;
            }
            Task task = std::move(queue.front());
            queue.pop_front();
            lock.unlock();
            task(search);
        }
    }};

    ~RouteWorker() {
        {
            std::lock_guard lock(mutex);
            stopping = true;
        }
        ready.notify_one();
        thread.join();
    }

    void push(Task task) {
        {
            std::lock_guard lock(mutex);
            queue.push_back(std::move(task));
        }
        ready.notify_one();
    }
};

void Simulation::wait_for_routes() const {
    // FIFO completion makes the last future a barrier before navigation data changes.
    if (!plan_jobs_.empty()) {
        plan_jobs_.back().result.wait();
    }
}

void Simulation::submit_plan(Mover& m, Vec3 target, bool direct_ok, const PathPlan* plan, bool recovery) {
    // Keep deterministic FIFO deadlines. A local order has one tick to plan, and one more for each
    // search still wanted before it: a tick must not wait for a whole group's searches. Network
    // sessions and background recovery always have the full budget.
    constexpr std::uint64_t kTicks = 6; // long enough for most searches, short enough not to be seen
    const bool local_order = !setup_.multiplayer && !recovery;
    std::uint64_t delay = kTicks;
    if (local_order) {
        const auto wanted = std::count_if(plan_jobs_.begin(), plan_jobs_.end(), [&](const PlanJob& j) {
            const Mover* other = world_.mover(j.id);
            return other && other->planning == j.serial;
        });
        delay = std::min(kTicks, 1 + static_cast<std::uint64_t>(wanted));
    }
    PlanJob job;
    job.id = m.id;
    job.recovery = recovery;
    job.serial = ++plan_job_serial_;
    job.due = tick_ + delay;
    job.traced = plan ? plan->serial : 0;
    for (const Waypoint& w : m.route) {
        job.input.push_back(w.position);
    }
    Mover copy = m;
    // Only the approach from outside navigation needs the current Move's mode.
    if (recovery && !copy.actions.empty() && copy.actions.front().type == Action::Type::Move &&
        copy.actions.front().mode == kRoadEntry) {
        copy.actions.resize(1);
    } else {
        copy.actions.clear();
    }
    PlanView view = plan_view(m);
    // A client requests each serial only once. Keep the pending trace private
    // until the worker has produced the real waypoints or a refusal.
    PathPlan pending;
    if (plan) {
        pending = std::move(traced_plans_.back());
        traced_plans_.pop_back();
    }
    RouteWorker::Task task([this, copy = std::move(copy), view = std::move(view), target, direct_ok, recovery,
                            pending = std::move(pending)](RoadSearch& search) mutable {
        const auto start = std::chrono::steady_clock::now();
        PlanResult result;
        result.log = std::move(pending);
        PathPlan* trace = result.log.serial ? &result.log : nullptr;
        if (recovery) {
            result.ok = search_way_out(copy, trace, view, search);
        } else {
            copy.route.clear();
            result.ok = search_vehicle(copy, view.here, target, direct_ok, trace, view, search);
        }
        if (trace) {
            const auto elapsed = std::chrono::steady_clock::now() - start;
            trace->milliseconds = std::chrono::duration<float, std::milli>(elapsed).count();
        }
        result.route = std::move(copy.route);
        result.next = copy.next;
        result.rerouted = copy.rerouted;
        return result;
    });
    job.result = task.get_future();
    if (!route_worker_) {
        route_worker_ = std::make_shared<RouteWorker>();
    }
    route_worker_->push(std::move(task));
    if (!local_order) m.speed = 0;
    m.planning = job.serial;
    m.plan_target = target;
    plan_jobs_.push_back(std::move(job));
}

void Simulation::apply_plans() {
    std::size_t due = 0;
    while (due < plan_jobs_.size() && plan_jobs_[due].due <= tick_) {
        PlanJob& job = plan_jobs_[due++];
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
        if (job.traced && traced_ == job.id) {
            auto& trace = result.log;
            trace.serial = ++plan_serial_;
            trace.ok = result.ok;
            if (result.ok) {
                for (const Waypoint& w : result.route) trace.route.push_back(w.position);
            }
            if (traced_plans_.size() >= kMaxTracedPlans) traced_plans_.erase(traced_plans_.begin());
            traced_plans_.push_back(std::move(trace));
        }
        if (job.recovery) {
            if (!result.ok) {
                continue; // keep the original route and the existing gridlock fallback
            }
            reset_after_recovery(*m);
            m->rerouted = result.rerouted;
        }
        if (!result.ok) {
            m->route.clear();
            m->speed = 0; // a local redirect kept its speed for a route that does not exist
            finish_action(*m, false);
            continue;
        }
        m->route = std::move(result.route);
        m->next = result.next;
        // Only carry rolling speed onto a continuation of the current heading.
        // A turnaround starts from rest. Enter a forward manoeuvre at low speed.
        if (m->speed > 0 && m->next > 0 && m->next < m->route.size()) {
            const auto& leg = m->route[m->next - 1];
            const auto next = m->route[m->next].position;
            if (leg.gear < 0 || std::abs(wrap_angle(heading_to(leg.position, next) - m->heading)) > 0.6f) {
                m->speed = 0;
            } else if (leg.gear > 0) {
                m->speed = std::min(m->speed, 200.0f);
            }
        }
    }
    plan_jobs_.erase(plan_jobs_.begin(), plan_jobs_.begin() + static_cast<std::ptrdiff_t>(due));
}

bool Simulation::search_manoeuvre(MoverClass cls, VehiclePlanRequest& request, VehiclePlanResult& result,
                                 PathPlan* plan) const {
    // A point corridor can hug corners. The hybrid search checks the whole body
    // and may still find a partial approach to a blocked destination.
    if (!nav_mesh_.empty() && request.goal_line.empty() &&
        nav_mesh_.find_path(cls, request.start, request.goal, vehicle_scratch(), request.corridor) &&
        request.corridor.size() > 1) {
        request.corridor.insert(request.corridor.begin(), request.start);
    } else {
        request.corridor.clear();
    }
    std::vector<Vec3> expanded;
    const bool found = plan_around(request, result, plan ? &expanded : nullptr);
    if (plan) {
        plan->explored_total += result.tried;
        const std::size_t stride = expanded.size() / kMaxExplored + 1;
        for (std::size_t i = 0; i < expanded.size() && plan->explored.size() < kMaxExplored; i += stride) {
            plan->explored.push_back({expanded[i].x, expanded[i].y, ground_height(expanded[i].x, expanded[i].y)});
        }
    }
    return found;
}

void Simulation::reset_after_recovery(Mover& m) {
    m.speed = m.jam_time = m.blocked_time = m.reverse_time = 0;
    m.lane_offset = m.lane_target = m.lane_hold = m.overtake_time = 0;
    m.lane_check = m.yield_time = 0;
    m.lane_free = 1e30f;
    m.blocker = {};
    m.queued = m.backing = false;
    m.recovery_tries = 0;
}

bool Simulation::search_way_out(Mover& m, PathPlan* plan, const PlanView& view, RoadSearch& search) const {
    // Before joining a street, the whole route is the short approach from a spawn.
    // Aim for its inner end. The ordinary planner takes over there.
    if (!m.actions.empty() && m.actions.front().type == Action::Type::Move &&
        m.actions.front().mode == kRoadEntry && !m.route.empty()) {
        VehiclePlanRequest request;
        request.start = view.here;
        request.heading = m.heading;
        request.turn_radius = std::max(m.params.turn_radius, 120.f);
        request.goal = m.route.back().position;
        request.goal_radius = 45;
        request.budget = 6000;
        request.ground = [&](Vec3 position, float heading, bool& on_road) {
            // The body straddles the boundary for a full vehicle length. Check obstacles
            // everywhere and require passable ground for the part already inside.
            on_road = false;
            const auto body = vehicle_box(position, heading, m.params);
            const Vec3 front{std::cos(heading), std::sin(heading), 0};
            const Vec3 side{-front.y, front.x, 0};
            for (float u : {-body.half_length, 0.f, body.half_length}) {
                for (float v : {-body.half_width, 0.f, body.half_width}) {
                    const auto p = position + front * u + side * v;
                    const auto cell = grid_.cell_at(p.x, p.y);
                    if (cell && grid_.type_of_cell(*cell) != NavGrid::kOutside &&
                        !grid_.terrain_passable(m.params.mover_class, p.x, p.y)) return -1.f;
                }
            }
            return footprint_free(m, {position.x, position.y, view.here.z}, heading, view.standing, {}, true)
                       ? 1.f
                       : -1.f;
        };
        VehiclePlanResult result;
        if (!search_manoeuvre(m.params.mover_class, request, result, plan) || !result.reached) return false;
        m.route = {{view.here, 0, true}};
        append_plan(m.route, view.here, request, result, [&](float x, float y) { return ground_height_near({x, y, view.here.z}); });
        m.next = 1;
        return true;
    }
    if (search_recovery(m, plan, view)) {
        return true;
    }
    // Only one that has stood there: a slow stretch is no reason to go round the whole map.
    constexpr float kHopeless = 15; // seconds
    if (m.rerouted || m.stranded_time < kHopeless || m.chasing || m.traffic || !view.player_unit || m.route.size() < 2) {
        return false;
    }
    if (plan) {
        plan->log.push_back("No way on along this street: looks for another way to the target.");
    }
    const Vec3 target = m.route.back().position;
    std::vector<Waypoint> before = std::move(m.route);
    m.route.clear();
    if (search_vehicle(m, view.here, target, false, plan, view, search, true) && m.route.size() > 1) {
        m.next = 1;
        m.rerouted = true;
        return true;
    }
    m.route = std::move(before);
    return false;
}

// Replace just the next stretch. Measure along the route so a nearby parallel street
// on the far side of a block cannot become the shortcut.
bool Simulation::search_recovery(Mover& m, PathPlan* plan, const PlanView& view, bool departing) const {
    VehiclePlanRequest request;
    request.start = view.here;
    request.heading = m.heading;
    request.turn_radius = std::max(m.params.turn_radius, 120.0f);
    request.goal_radius = 100;
    request.budget = 20000;
    // A stranded unit can take a passable shoulder. Keep the ordinary road
    // preference for its initial route and the full footprint checks in both searches.
    const bool bypass = view.player_unit && !m.chasing;
    const float ground_cost = bypass ? 1.25f : kOffRoadCost;
    request.kerb_cost = bypass ? 100.0f : 600.0f;
    request.sweep = [&](Vec3 a, float ha, Vec3 b, float hb) { return step_free(m, a, ha, b, hb, view); };
    request.ground = [&](Vec3 position, float heading, bool& on_road) {
        if (!pose_free(m, position, heading, view)) {
            return -1.0f;
        }
        on_road = !grid_.empty() && grid_.deck_height(position.x, position.y).has_value();
        return on_road ? 1.0f : ground_cost;
    };

    // Where to rejoin the route: the first free place at least this far along it. A leg that is
    // blocked all along (a straight leg across ground the vehicle cannot use, a long queue) is
    // given 12 tries before moving on to the next leg. A player unit can spend the
    // whole 48-sample budget on a single queue.
    float ahead = departing ? std::max(250.0f, m.params.length) : std::max(1000.0f, 3 * m.params.length);
    float lane = kUsualLane;
    int leg_samples = 12, samples = 48;
    Vec3 a = view.here;
    std::size_t next = m.next;
    bool found = false;
    for (; next < m.route.size() && !found; ++next) {
        const Vec3 b = m.route[next].position;
        const float length = distance_xy(a, b);
        if (next > 0 && m.route[next - 1].gear != 0) {
            // A manoeuvre is joined at its start or not at all: past it.
            ahead = std::max(0.0f, ahead - length);
            a = b;
            continue;
        }
        // Prefer a clear merge, driving beyond a queue if necessary.
        while (ahead < length) {
            const Vec3 middle = lerp(a, b, ahead / length);
            const float along = std::atan2(b.y - a.y, b.x - a.x);
            // Into its own lane, or the middle of the road where the lane is taken.
            for (const float to : {lane, 0.0f}) {
                const Vec3 q = middle + right_of(a, b) * (next > 0 ? m.route[next - 1].lane_distance(to) : 0.0f);
                if (footprint_free(m, q, along, view.standing, {})) {
                    request.goal = q;
                    lane = to;
                    found = true;
                    break;
                }
            }
            if (found) {
                break;
            }
            if (--samples == 0) {
                if (plan) {
                    plan->log.push_back("Stuck: no free place to rejoin the route ahead.");
                }
                return false;
            }
            if (!bypass && --leg_samples == 0) {
                ahead = length; // on to the next leg
                break;
            }
            ahead += 150;
        }
        if (found) {
            break;
        }
        ahead = std::max(0.0f, ahead - length);
        leg_samples = 12;
        a = b;
    }
    if (!found) {
        request.goal = a;
    }
    // The goal is the route from that place on, about 2500 units of it, reached facing along it:
    // the search then joins the street where a driver would, instead of looping round to touch one
    // point and leaving the car a hairpin onto the route from there. line_index[i]: the route
    // waypoint that point i of the line stands for (the first is the merge place on leg `next`).
    std::vector<std::size_t> line_index;
    if (found) {
        request.goal_line.push_back(request.goal);
        line_index.push_back(next);
        float length = 0;
        for (std::size_t i = next; i < m.route.size() && length < 2500; ++i) {
            if (i > 0 && m.route[i - 1].gear != 0) {
                break; // a manoeuvre has poses of its own
            }
            const Vec3 b = m.route[i].position;
            const Vec3 side = i > 0 ? right_of(m.route[i - 1].position, b) * m.route[i - 1].lane_distance(lane) : Vec3{};
            if (i > next) {
                request.goal_line.push_back(m.route[i - 1].position + side);
                line_index.push_back(i);
            }
            length += distance_xy(request.goal_line.back(), b + side);
            request.goal_line.push_back(b + side);
            line_index.push_back(i);
        }
        if (request.goal_line.size() < 2) {
            request.goal_line.clear();
            line_index.clear();
        }
    }
    if (plan && departing) {
        plan->log.push_back("The way leads off to the side or behind: plans the turn.");
    } else if (plan) {
        char why[160];
        std::snprintf(why, sizeof(why),
                      "Stuck (speed %.0f, stood %.1f s, blocked %.1f s, jammed %.1f s, by #%u): searching for a local "
                      "way back to the route, including reverse.",
                      static_cast<double>(m.speed), static_cast<double>(m.stall_time),
                      static_cast<double>(m.blocked_time), static_cast<double>(m.jam_time), m.blocker.value);
        plan->log.push_back(why);
        plan->raw.push_back(request.goal);
    }
    enter_ground(grid_, m, request, plan);
    VehiclePlanResult result;
    if (!search_manoeuvre(m.params.mover_class, request, result, plan) || !result.reached) {
        if (plan) {
            plan->log.push_back("No way back to the route at " + std::to_string(static_cast<int>(request.goal.x)) +
                                " " + std::to_string(static_cast<int>(request.goal.y)) + " (" +
                                std::to_string(result.tried) + " poses tried).");
        }
        return false;
    }
    std::vector<Waypoint> route{{view.here, 0, true}};
    append_plan(route, view.here, request, result, [&](float x, float y) { return ground_height_near({x, y, view.here.z}); });
    if (!line_index.empty() && result.goal_segment + 1 < line_index.size()) {
        // Joined the line on its segment to point goal_segment + 1: on from that waypoint.
        next = line_index[result.goal_segment + 1];
    }
    if (next < m.route.size()) {
        const Waypoint merge = route.back();
        route.back() = m.route[next > 0 ? next - 1 : 0];
        route.back().position = merge.position;
        route.back().heading = merge.heading;
        route.back().gear = 0;
        route.insert(route.end(), m.route.begin() + static_cast<std::ptrdiff_t>(next), m.route.end());
    }
    m.route = std::move(route);
    m.next = 1;
    return true;
}

// Buildings, props and vehicles on the road: the lane the vehicle would drive is tested along the
// whole route, and each obstructed stretch replaced by a way round it.
void Simulation::centre_over_narrow_decks(std::vector<Waypoint>& route, float lane) const {
    constexpr float kStep = 60; // units between samples of the lane
    if (grid_.empty()) {
        return;
    }
    for (std::size_t i = 0; i + 1 < route.size(); ++i) {
        Waypoint& leg = route[i];
        Vec3 a = leg.position;
        const Vec3 b = route[i + 1].position;
        if (i > 0 && route[i - 1].gear != 0 && leg.gear == 0) {
            a = a - right_of(a, b) * leg.lane_distance(lane); // as manoeuvre() leaves it
        }
        const float length = distance_xy(a, b);
        if (leg.half_width <= 0 || length < 1) {
            continue;
        }
        const Vec3 right{(b.y - a.y) / length, -(b.x - a.x) / length, 0};
        for (float s = 0; s < length; s += kStep) {
            const auto mid = lerp(a, b, s / length);
            const auto at = mid + right * leg.lane_distance(lane);
            const auto cell = grid_.cell_at(at.x, at.y);
            if (cell && grid_.water_cell(*cell) && grid_.deck_height(mid.x, mid.y)) {
                leg.half_width = 0;
                break;
            }
        }
    }
}

std::optional<Vec3> Simulation::clear_road(Mover& m, PathPlan* plan, const PlanView& view) const {
    constexpr float kStep = 60;
    constexpr float kBefore = 350; // leaves the lane this far before the obstruction
    constexpr float kAfter = 300;  // and is back this far past it
    constexpr int kMaxStretches = 6;
    constexpr float kTrafficReach = 2400; // farther queues will change before we reach them
    const MoverClass cls = m.params.mover_class;
    if (!m.id || m.traffic || m.chasing || cls == MoverClass::Boat || cls == MoverClass::Ship ||
        (static_obstacles_.empty() && view.vehicles.empty() && !m.route.front().ground)) {
        return std::nullopt;
    }
    static const std::vector<ObjectId> kNothing;
    const float lane = kUsualLane;
    float passed = -1; // along the route: up to here a shift within the lane gets by

    for (int stretch = 0; stretch <= kMaxStretches; ++stretch) {
        // The driven line, sampled.
        struct Sample {
            Vec3 at, centre; // of the lane driven, of the road
            float heading;
            std::size_t segment;
            float along;
        };
        std::vector<Sample> line;
        float along = 0;
        for (std::size_t i = 0; i + 1 < m.route.size(); ++i) {
            Vec3 a = m.route[i].position;
            const Vec3 b = m.route[i + 1].position;
            if (i > 0 && m.route[i - 1].gear != 0 && m.route[i].gear == 0) {
                a = a - right_of(a, b) * m.route[i].lane_distance(lane); // as manoeuvre() leaves it
            }
            const float length = distance_xy(a, b);
            if (length < 1) {
                continue;
            }
            const Vec3 right{(b.y - a.y) / length, -(b.x - a.x) / length, 0};
            const float heading = std::atan2(b.y - a.y, b.x - a.x);
            const Waypoint& leg = m.route[i];
            // Joining a wide or divided road, its lane starts well away from where the last one
            // ends: what stands between them (the barrier in the middle of a motorway, when the
            // slip road joins on the other side) is on the way too.
            if (const Vec3 to = a + right * leg.lane_distance(lane);
                !line.empty() && leg.half_width > 0 && leg.gear == 0 && m.route[line.back().segment].gear == 0) {
                const Vec3 from = line.back().at;
                const float gap = distance_xy(from, to);
                if (gap > 250 && (to.x - from.x) * std::cos(line.back().heading) +
                                         (to.y - from.y) * std::sin(line.back().heading) > 0) {
                    const float across = heading_to(from, to);
                    for (float s = kStep; s < gap; s += kStep) {
                        line.push_back({lerp(from, to, s / gap), a, across, i, along});
                    }
                }
            }
            for (float s = 0; s < length; s += kStep) {
                const Vec3 centre = lerp(a, b, s / length);
                line.push_back({centre + right * m.route[i].lane_distance(lane), centre, heading, i, along + s});
            }
            along += length;
        }
        const auto obstructed = [&](const Sample& s) {
            // Repair a blocked driveway locally, rejoining the planned street beyond it.
            // A manoeuvre already has its own footprint checks.
            const Waypoint& leg = m.route[s.segment];
            if (leg.gear) {
                return false; // the planner checked the actual heading, including turns in reverse
            }
            // The centre of a lane can run through flood water even if the
            // street centreline is dry. Match the collision check in drive().
            if (const auto cell = grid_.cell_at(s.at.x, s.at.y); cell && grid_.water_cell(*cell)) {
                return true;
            }
            const auto& ignore = distance_xy(s.at, view.here) < std::max(m.params.length, 100.0f) ? view.touched : kNothing;
            if (s.segment == 0 && leg.ground) {
                return !footprint_free(m, s.at, s.heading, view.standing, ignore);
            }
            Obstacle box;
            box.x = s.at.x;
            box.y = s.at.y;
            box.heading = s.heading;
            box.half_length = std::max(m.params.length, 100.0f) * 0.5f;
            box.half_width = std::max(m.params.width, 60.0f) * 0.5f;
            box.z_min = s.at.z + 30;
            box.z_max = s.at.z + 150;
            return static_obstacles_.blocked(box, &ignore) ||
                   (s.along <= kTrafficReach && view.vehicles.blocked(box, &ignore));
        };
        // Whether moving over within the lane and a little beyond (what choose_lane_shift may do)
        // gets by from sample `from` to `to`, on one shift from `held` on (the driver weaves between
        // no two things, it moves over once): the shifts reachable at each sample, moving over no
        // faster than the driver does. Most of what stands at the kerb needs no more than that,
        // and a planned manoeuvre is slow and exact.
        const auto shifts_past = [&](std::size_t from, std::size_t held, std::size_t to) {
            const float slope = lane_shift_slope(m);
            const float grid = kStep * slope;
            constexpr int kSide = 24;
            constexpr std::size_t kLevels = 2 * kSide + 1;
            const float body = std::max(m.params.width, 60.0f) * 0.5f;
            std::array<bool, kLevels> reach{};
            int start = 0;
            if (from == 0) { // where it stands beside the lane
                const Vec3 off = view.here - line[0].at;
                const float right = off.x * std::sin(line[0].heading) - off.y * std::cos(line[0].heading);
                start = std::clamp(static_cast<int>(std::lround(right / grid)), -kSide, kSide);
            }
            reach[static_cast<std::size_t>(start + kSide)] = true;
            for (std::size_t i = from + 1; i <= to; ++i) {
                const Sample& s = line[i];
                const Waypoint& leg = m.route[s.segment];
                if (leg.gear != 0 || leg.half_width <= 0) {
                    return false; // off the road the driver keeps to the line
                }
                float left = 80, right = 80;
                if (leg.half_width > 0) {
                    const float centre = leg.lane_distance(lane);
                    const float opposite = leg.divided ? 0.0f : leg.half_width * (m.siren_call() || m.chasing ? 1.0f : 0.35f);
                    const bool mirrored = leg.lanes.left_hand;
                    right = std::max(10.0f, (mirrored ? opposite : leg.half_width) - centre - body);
                    left = std::max(10.0f, centre - body + (mirrored ? leg.half_width : opposite));
                }
                const Vec3 side{std::sin(s.heading), -std::cos(s.heading), 0};
                const auto& ignore = distance_xy(s.at, view.here) < std::max(m.params.length, 100.0f) ? view.touched : kNothing;
                std::array<bool, kLevels> now{};
                bool any = false;
                for (int level = -kSide; level <= kSide; ++level) {
                    const float shift = static_cast<float>(level) * grid;
                    if (shift < -left || shift > right) {
                        continue;
                    }
                    for (const int by : {0, 1, -1}) { // moved over by, since the last sample
                        const int before = level - by;
                        if ((by != 0 && i > held) || std::abs(before) > kSide || !reach[static_cast<std::size_t>(before + kSide)]) {
                            continue;
                        }
                        const float heading = s.heading - std::atan(slope) * static_cast<float>(by);
                        const Vec3 at = s.at + side * shift;
                        Obstacle box = vehicle_box(at, heading, m.params);
                        box.half_width += 5;
                        const auto cell = grid_.cell_at(at.x, at.y);
                        const Vec3 along_body = Vec3{std::cos(heading), std::sin(heading), 0} * box.half_length;
                        if ((cell && grid_.water_cell(*cell)) || static_obstacles_.blocked(box, &ignore) ||
                            (s.along <= kTrafficReach && view.vehicles.blocked(box, &ignore)) ||
                            (level != 0 && !grid_.empty() &&
                             (!grid_.terrain_passable(cls, at.x + along_body.x, at.y + along_body.y) ||
                              !grid_.terrain_passable(cls, at.x - along_body.x, at.y - along_body.y)))) {
                            continue;
                        }
                        now[static_cast<std::size_t>(level + kSide)] = any = true;
                        break;
                    }
                }
                if (!any) {
                    return false;
                }
                reach = now;
            }
            return true;
        };
        std::size_t first = 0, last = 0;
        for (;; passed = line[last].along) {
            while (first < line.size() && (line[first].along <= passed || !obstructed(line[first]))) {
                ++first;
            }
            if (first == line.size()) {
                return std::nullopt; // clear
            }
            last = first;
            for (std::size_t i = first + 1; i < line.size() && line[i].along - line[last].along <= kAfter; ++i) {
                if (obstructed(line[i])) {
                    last = i;
                }
            }
            if (line[first].segment == 0 && m.route.front().ground && m.route.size() > 2) {
                // The straight way to the street is blocked: any other way to it, not just past this.
                while (last + 1 < line.size() && line[last + 1].segment == 0) {
                    ++last;
                }
                break;
            }
            std::size_t from = first;
            while (from > 0 && line[first].along - line[from].along < 900 && line[from - 1].along > passed - 1 &&
                   m.route[line[from - 1].segment].gear == 0) {
                --from;
            }
            if (!shifts_past(from, first, std::min(last + 1, line.size() - 1))) {
                break;
            }
            if (plan) {
                plan->log.push_back("Something stands on the lane: drives past it beside.");
            }
            first = last + 1;
        }
        const Vec3 where = line[first].at;
        if (stretch == kMaxStretches) {
            return where;
        }
        const bool entrance = line[first].segment == 0 && m.route.front().ground && m.route.size() > 2;
        std::size_t in = first, out = last;
        while (in > 0 && (entrance || line[first].along - line[in].along < kBefore)) {
            --in;
        }
        if (entrance && out + 1 < line.size()) {
            ++out;
        }
        while (!entrance && out + 1 < line.size() && line[out].along - line[last].along < kAfter) {
            ++out;
        }
        if (out <= last) {
            return where; // the obstruction reaches to the end of the route
        }
        const bool from_start = line[in].along < 1;
        VehiclePlanRequest request;
        request.start = from_start ? view.here : line[in].at;
        request.heading = from_start ? m.heading : line[in].heading;
        request.goal = line[out].at;
        request.turn_radius = std::max(m.params.turn_radius, 120.0f);
        request.goal_radius = 100;
        request.budget = entrance ? 40000 : 20000;
        // Back into the lane anywhere past the obstruction, facing along it. A single point to
        // reach left the car facing any way there, with a hairpin to drive next.
        for (std::size_t i = out; i < line.size() && line[i].along - line[out].along < 1500; ++i) {
            if (m.route[line[i].segment].gear != 0 || (i > out && obstructed(line[i]))) {
                break;
            }
            request.goal_line.push_back(line[i].at);
        }
        request.reverse = from_start; // no backing up in the middle of the road
        request.kerb_cost = 600;
        request.sweep = [&](Vec3 a, float ha, Vec3 b, float hb) { return step_free(m, a, ha, b, hb, view); };
        request.ground = [&](Vec3 position, float heading, bool& on_road) {
            if (!pose_free(m, position, heading, view)) {
                return -1.0f;
            }
            on_road = !grid_.empty() && grid_.deck_height(position.x, position.y).has_value();
            return on_road ? 1.0f : 3.0f;
        };
        if (from_start) enter_ground(grid_, m, request, plan);
        VehiclePlanResult result;
        const bool found = search_manoeuvre(cls, request, result, plan) && result.reached;
        view.spent += result.tried;
        if (!found) {
            return where;
        }
        std::vector<Waypoint> route(m.route.begin(),
                                    m.route.begin() + static_cast<std::ptrdiff_t>(line[in].segment) + 1);
        if (!from_start) {
            // On the centre line, like every road point: the lane offset is added when driving.
            route.push_back({line[in].centre, 0, false});
            route.back().heading = line[in].heading;
        } else {
            route.assign(1, Waypoint{view.here});
        }
        route.back().half_width = 0;
        append_plan(route, from_start ? view.here : line[in].at, request, result, [&](float x, float y) { return ground_height_near({x, y, view.here.z}); });
        // Back in the lane: the rest of the route from the segment the way round ends on.
        const std::size_t segment = line[std::min(out + (request.goal_line.size() > 1 ? result.goal_segment : 0), line.size() - 1)].segment;
        route.back().half_width = m.route[segment].half_width;
        route.back().divided = m.route[segment].divided;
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
    // The entrance is handled by clear_road. Only a blocked exit or a route ending
    // short of the target calls for a new final approach.
    const std::size_t last = m.route.size() - 1;
    const bool exit = m.route[last - 1].half_width <= 0;
    const Vec3 before = m.route[last - 1].position;
    if (!exit && view.player_unit && !m.chasing &&
        distance_xy(end + right_of(before, end) * m.route[last - 1].lane_distance(kUsualLane), target) < 15) {
        return; // the lane reaches the target even if the street centreline does not
    }
    const bool clear = !exit || distance_xy(before, end) <= 30 ||
                       sweep_free(m, before, end, view.standing, ignore);
    if (distance_xy(end, target) <= kThere && clear) {
        return;
    }
    note(clear ? "The road route ends short of the target: looking for a way round."
               : "The exit from the road is blocked: looking for a way round.");

    // Measure backwards along the road. Opposite sides of a block can be very close
    // in a straight line. Interpolate so a long street edge does not lose its whole length.
    std::size_t keep = 0;
    Vec3 centre{}; // of the street beside request.start
    const float lane = kUsualLane;
    VehiclePlanRequest request;
    request.start = view.here;
    request.heading = m.heading;
    float remaining = kApproach;
    for (std::size_t i = exit ? last - 1 : last; i > 0; --i) {
        const Waypoint& leg = m.route[i - 1];
        if (leg.half_width <= 0) {
            break;
        }
        const Vec3 a = leg.position, b = m.route[i].position;
        const float length = distance_xy(a, b);
        // Leaves from its lane, where the vehicle fits: the middle may be a planted strip.
        const float heading = heading_to(a, b);
        const Vec3 beside = right_of(a, b) * leg.lane_distance(lane);
        for (; remaining < length && !keep; remaining += 100) {
            centre = lerp(b, a, remaining / length);
            if (pose_free(m, centre + beside, heading, view)) {
                keep = i;
                request.start = centre + beside;
                request.heading = heading;
            }
        }
        if (keep) {
            note("Keeps the street route until the final approach.");
            break;
        }
        remaining -= length;
    }
    request.goal = target;
    request.turn_radius = std::max(m.params.turn_radius, 120.0f);
    request.goal_radius = kThere * 0.7f;
    request.budget = 60000;
    request.sweep = [&](Vec3 a, float ha, Vec3 b, float hb) { return step_free(m, a, ha, b, hb, view); };
    request.ground = [&](Vec3 position, float heading, bool& on_road) {
        if (!pose_free(m, position, heading, view)) {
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
    if (!keep) enter_ground(grid_, m, request, plan);
    auto& known = view.approach;
    if (!known.known || distance_xy(known.start, request.start) > 1 || std::abs(known.heading - request.heading) > 0.01f) {
        known = {request.start, request.heading, true, false, {}};
        known.found = search_manoeuvre(m.params.mover_class, request, known.result, plan);
        view.spent += known.result.tried;
    }
    const bool found = known.found;
    const VehiclePlanResult& result = known.result;
    // Without the way round it ends at the target's side of the road route or, where the exit is
    // blocked, on the street before it. A way that gets less near than that is no gain.
    const float without = clear ? distance_xy(end, target) - 100 : distance_xy(before, target);
    if (!found || result.end_distance > without) {
        if (!clear && last > 1) {
            m.route.pop_back(); // stop at the street instead of driving through a blocked exit
        }
        note("No way found from " + std::to_string(static_cast<int>(request.start.x)) + " " +
             std::to_string(static_cast<int>(request.start.y)) + " that gets nearer (" + std::to_string(result.tried) +
             " poses tried): keeps the road route.");
        return;
    }
    if (keep) {
        m.route.resize(keep);
        m.route.push_back({centre, 0, true});
        m.route.back().heading = request.heading;
    } else {
        m.route.assign(1, {view.here, 0, true});
    }
    m.route.back().half_width = 0;
    m.route.back().ground = true;
    append_plan(m.route, keep ? request.start : view.here, request, result, [&](float x, float y) { return ground_height_near({x, y, view.here.z}); });
    m.next = 1;
    note(std::string(result.reached ? "Found a way round: " : "Gets as near as it can: ") +
         std::to_string(result.points.size()) + " points, " + std::to_string(plan ? plan->explored_total : 0) + " poses tried.");
}

} // namespace oe::sim
