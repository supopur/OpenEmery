// Vehicles leaving the road network: when the roads do not take a vehicle to its target, a
// planner that knows its size drives round what stands there (docs/sim.md).
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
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
constexpr float kMargin = 10;         // kept clear beside the vehicle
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
void append_plan(std::vector<Waypoint>& route, const VehiclePlanRequest& request,
                 const VehiclePlanResult& plan, Height&& height) {
    const Vec3 entry = request.start - route.back().position;
    if (distance_xy(route.back().position, request.start) > 1) {
        const float along = entry.x * std::cos(request.heading) + entry.y * std::sin(request.heading);
        route.back().gear = along < 0 ? -1 : 1;
        route.push_back({request.start, 0, true});
    }
    for (std::size_t i = 0; i < plan.points.size(); ++i) {
        route.back().gear = plan.backwards[i] ? std::int8_t{-1} : std::int8_t{1};
        Vec3 p = plan.points[i];
        p.z = height(p.x, p.y);
        route.push_back({p, 0, true});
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
            if (vehicles) {
                vehicles->add(box);
            }
        } else {
            box.half_length = box.half_width = 20;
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
    // The boxes are far cheaper to ask than the ground.
    if (static_obstacles_.blocked(box, &ignore) || standing.blocked(box, &ignore)) {
        return false;
    }
    if (!nav_mesh_.empty()) {
        if (!nav_mesh_.footprint_passable(m.params.mover_class,
                                         {box.x, box.y, box.half_length, box.half_width, heading})) {
            return false;
        }
    } else if (!grid_.empty()) {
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
    view.player_unit = is_player_unit(m.id);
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
    constexpr std::uint64_t kTicks = 6; // long enough for most searches, short enough not to be seen
    PlanJob job;
    job.id = m.id;
    job.recovery = recovery;
    job.serial = ++plan_job_serial_;
    job.due = tick_ + kTicks;
    job.traced = plan ? plan->serial : 0;
    for (const Waypoint& w : m.route) {
        job.input.push_back(w.position);
    }
    Mover copy = m;
    copy.actions.clear();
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
            result.ok = search_recovery(copy, trace, view);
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
        return result;
    });
    job.result = task.get_future();
    if (!route_worker_) {
        route_worker_ = std::make_shared<RouteWorker>();
    }
    route_worker_->push(std::move(task));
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
        }
        if (!result.ok) {
            m->route.clear();
            finish_action(*m, false);
            continue;
        }
        m->route = std::move(result.route);
        m->next = result.next;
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
        plan->explored_total += static_cast<std::uint32_t>(expanded.size());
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

// Replace just the next stretch. Measure along the route so a nearby parallel street
// on the far side of a block cannot become the shortcut.
bool Simulation::search_recovery(Mover& m, PathPlan* plan, const PlanView& view) const {
    VehiclePlanRequest request;
    request.start = view.here;
    request.heading = m.heading;
    request.turn_radius = std::max(m.params.turn_radius, 120.0f);
    request.goal_radius = 100;
    request.budget = 12000;
    // A stranded unit can take a passable shoulder. Keep the ordinary road
    // preference for its initial route and the full footprint checks in both searches.
    const bool bypass = view.player_unit && !m.chasing;
    const float ground_cost = bypass ? 1.25f : kOffRoadCost;
    request.kerb_cost = bypass ? 100 : 600;
    // The parked car right under the nose may already touch the padded footprint.
    // Keep it in the search so the first move must take the vehicle clear of it.
    request.ground = [&](Vec3 position, float heading, bool& on_road) {
        if (!footprint_free(m, position, heading, view.standing, {})) {
            return -1.0f;
        }
        on_road = !grid_.empty() && grid_.deck_height(position.x, position.y).has_value();
        return on_road ? 1.0f : ground_cost;
    };

    // Where to rejoin the route: the first free place at least this far along it. A leg that is
    // blocked all along (a straight leg across ground the vehicle cannot use, a long queue) is
    // given 12 tries before moving on to the next leg. A player unit can spend the
    // whole 48-sample budget on a single queue.
    float ahead = std::max(1000.0f, 3 * m.params.length);
    int leg_samples = 12, samples = 48;
    Vec3 a = view.here;
    std::size_t next = m.next;
    bool found = false;
    for (; next < m.route.size() && !found; ++next) {
        const Vec3 b = m.route[next].position;
        const float length = distance_xy(a, b);
        // Prefer a clear merge, driving beyond a queue if necessary.
        while (ahead < length) {
            const Vec3 q = lerp(a, b, ahead / length);
            if (footprint_free(m, q, std::atan2(b.y - a.y, b.x - a.x), view.standing, {})) {
                request.goal = q;
                found = true;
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
            length += distance_xy(request.goal_line.back(), m.route[i].position);
            request.goal_line.push_back(m.route[i].position);
            line_index.push_back(i);
        }
        if (request.goal_line.size() < 2) {
            request.goal_line.clear();
            line_index.clear();
        }
    }
    if (plan) {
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
        // If already wedged against a kerb, prop or vehicle, allow backing out of what it touches:
        // near where it stands only, so the way out does not lead on through the same cars.
        if (view.touched.empty()) {
            return false;
        }
        static const std::vector<ObjectId> kNothing;
        const float free_reach = std::max(m.params.length, 100.0f) * 0.75f;
        // The body as the drive tests it (collides): it refuses a step deeper into a building or
        // prop the vehicle already overlaps, so a way out may not go deeper into one either.
        const auto body = [&](Vec3 position, float heading) {
            Obstacle b;
            b.x = position.x;
            b.y = position.y;
            b.heading = heading;
            b.half_length = std::max(m.params.length, 100.0f) * 0.5f;
            b.half_width = std::max(m.params.width, 60.0f) * 0.5f;
            return b;
        };
        const Obstacle start_body = body(view.here, m.heading);
        std::vector<std::pair<Obstacle, float>> inside; // and how deep it is in now
        static_obstacles_.near(view.here.x, view.here.y, start_body.half_length + start_body.half_width + 100,
                               [&](const Obstacle& o) {
                                   if (overlaps(start_body, o)) {
                                       inside.emplace_back(o, overlap_depth(start_body, o));
                                   }
                               });
        request.ground = [&](Vec3 position, float heading, bool& on_road) {
            const bool near_start = distance_xy(position, view.here) < free_reach;
            if (!footprint_free(m, position, heading, view.standing, near_start ? view.touched : kNothing)) {
                return -1.0f;
            }
            if (near_start) {
                const Obstacle b = body(position, heading);
                for (const auto& [o, now] : inside) {
                    if (overlap_depth(b, o) >= now) {
                        return -1.0f;
                    }
                }
            }
            on_road = !grid_.empty() && grid_.deck_height(position.x, position.y).has_value();
            return on_road ? 1.0f : ground_cost;
        };
        result = {};
        if (!search_manoeuvre(m.params.mover_class, request, result, plan) || !result.reached) {
            return false;
        }
    }
    std::vector<Waypoint> route{{view.here, 0, true}};
    append_plan(route, request, result, [&](float x, float y) { return ground_height(x, y); });
    if (!line_index.empty() && result.goal_segment + 1 < line_index.size()) {
        // Joined the line on its segment to point goal_segment + 1: on from that waypoint.
        next = line_index[result.goal_segment + 1];
    }
    if (next < m.route.size()) {
        const Vec3 merge = route.back().position;
        route.back() = m.route[next > 0 ? next - 1 : 0];
        route.back().position = merge;
        route.insert(route.end(), m.route.begin() + static_cast<std::ptrdiff_t>(next), m.route.end());
    }
    m.route = std::move(route);
    m.next = 1;
    return true;
}

// Buildings, props and vehicles on the road: the lane the vehicle would drive is tested along the
// whole route, and each obstructed stretch replaced by a way round it.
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
    const std::vector<ObjectId>& ignore = view.touched;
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
            // A narrow pontoon can replace the full road. Centre the
            // approach before steering a lane offset over the edge.
            auto& leg = m.route[i];
            if (leg.half_width > 0 && !grid_.empty()) {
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
            for (float s = 0; s < length; s += kStep) {
                line.push_back({lerp(a, b, s / length) + right * m.route[i].lane_distance(lane), heading, i,
                                along + s});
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
        request.start = from_start ? view.here : line[in].at;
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
        if (from_start) enter_ground(grid_, m, request, plan);
        VehiclePlanResult result;
        if (!search_manoeuvre(cls, request, result, plan) || !result.reached) {
            return where;
        }
        std::vector<Waypoint> route(m.route.begin(),
                                    m.route.begin() + static_cast<std::ptrdiff_t>(line[in].segment) + 1);
        if (!from_start) {
            route.push_back({line[in].at, 0, false});
        } else {
            route.assign(1, Waypoint{view.here});
        }
        route.back().half_width = 0;
        append_plan(route, request, result, [&](float x, float y) { return ground_height(x, y); });
        // Back in the lane: the rest of the route from the segment the way round ends on.
        const std::size_t segment = line[out].segment;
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
        if (length > remaining) {
            keep = i;
            request.start = lerp(b, a, remaining / length);
            request.heading = std::atan2(b.y - a.y, b.x - a.x);
            note("Keeps the street route until the final approach.");
            break;
        }
        remaining -= length;
    }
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
    if (!keep) enter_ground(grid_, m, request, plan);
    VehiclePlanResult result;
    const bool found = search_manoeuvre(m.params.mover_class, request, result, plan);
    if (!found || (clear && result.end_distance > distance_xy(end, target) - 100)) {
        if (!clear && last > 1) {
            m.route.pop_back(); // stop at the street instead of driving through a blocked exit
        }
        note("No way found that gets nearer: keeps the road route.");
        return;
    }
    if (keep) {
        m.route.resize(keep);
        m.route.push_back({request.start, 0, true});
    } else {
        m.route.assign(1, {view.here, 0, true});
    }
    m.route.back().half_width = 0;
    m.route.back().ground = true;
    append_plan(m.route, request, result, [&](float x, float y) { return ground_height(x, y); });
    m.next = 1;
    note(std::string(result.reached ? "Found a way round: " : "Gets as near as it can: ") +
         std::to_string(result.points.size()) + " points, " + std::to_string(plan ? plan->explored_total : 0) + " poses tried.");
}

} // namespace oe::sim
