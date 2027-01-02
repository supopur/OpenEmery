#include "oe/sim/simulation.hpp"
#include "bird_flight.hpp"
#include "simulation_timing.hpp"
#include "movement_rules.hpp"
#include "oe/sim/vec.hpp"
#include "vehicle_geometry.hpp"
#include "walk_batch.hpp"
#include "walk_vehicle.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace oe::sim {

using detail::Clock;
using detail::ms_since;
using detail::kReverseReach;
using detail::kGridBudget;
using detail::kPersonSpacing;

namespace {

constexpr float kMaxOffroad = 1500;      // vehicles leave the road for targets at most this far from it
constexpr float kDirectDrive = 800;      // closer targets are driven to straight if the ground allows
constexpr float kRoadReach = 4000;       // how far a vehicle looks for a road to join

} // namespace

bool Simulation::plan_move(Mover& m, Vec3 target) {
    // Asked again while its search runs (a follow, a repeated order): the search stands.
    if (m.planning && !m.route.empty() && distance_xy(m.plan_target, target) < 150) {
        return true;
    }
    m.planning = 0;
    const Vec3 pos = world_.position(m.slot);
    if (m.params.mover_class == MoverClass::Airplane) { // aircraft ignore roads and ground
        m.route = {{pos, 0, false}, {target, 0, false}};
        m.next = 1;
        if (PathPlan* plan = begin_plan(m, PathPlanner::Air, pos, target)) {
            plan->log.push_back("Aircraft: straight line, roads and ground are ignored.");
            end_plan(plan, m, true, 0);
        }
        return true;
    }
    return m.vehicle_like() ? plan_vehicle(m, pos, target) : plan_walk(m, pos, target);
}

std::optional<Vec3> Simulation::free_stand_spot(const Mover& m, Vec3 target, std::span<const Vec3> extra_spots) {
    constexpr int kRings = 6; // up to 270 units out: room for 127 people
    const float reach = static_cast<float>(kRings + 1) * kPersonSpacing;
    // Where the other people near the target are: the end of their walk, or where they stand.
    // People walking somewhere else (a path, fleeing, following) are only passing by.
    stand_spots_.clear();
    for (const Vec3 q : extra_spots) {
        if (distance_sq_xy(q, target) <= reach * reach) {
            stand_spots_.push_back(q);
        }
    }
    for (const Mover& o : world_.movers()) {
        if (o.id == m.id || o.id == m.linked || o.vehicle_like() || o.vehicle || o.house || o.loaded_on ||
            world_.kind(o.slot) != ObjectKind::Person ||
            (world_.flags(o.slot) & (kHidden | kInVehicle | kInHouse | kUnplaced)) != 0) {
            continue;
        }
        if (const PersonState* p = persons_.find(o.id); p && (p->carried_by || p->led_by)) {
            continue; // goes where the one carrying or leading it goes
        }
        Vec3 at;
        const Action* front = o.actions.empty() ? nullptr : &o.actions.front();
        if (front && front->started && o.route.size() >= 2 &&
            (front->type == Action::Type::Move || front->type == Action::Type::MoveWithHose)) {
            at = o.route.back().position;
        } else if (o.speed == 0) {
            at = world_.position(o.slot);
        } else {
            continue;
        }
        if (distance_sq_xy(at, target) <= reach * reach) {
            stand_spots_.push_back(at);
        }
    }
    const float gap_sq = kPersonSpacing * kPersonSpacing;
    const auto unoccupied = [&](Vec3 spot) {
        return std::none_of(stand_spots_.begin(), stand_spots_.end(),
                            [&](Vec3 q) { return distance_sq_xy(q, spot) < gap_sq; });
    };
    // Locker markers and even the centre of a truck can be script walk targets.
    // Keep the requested side and enough space for the walker, including when
    // looking for a neighbouring place for a second firefighter.
    const bool walking = !m.actions.empty() && (m.actions.front().type == Action::Type::Move ||
                                                m.actions.front().type == Action::Type::MoveWithHose);
    const auto parked_at = [&](Vec3 spot) {
        ObjectId vehicle;
        if (walking && !vehicle_cells_.empty()) {
            for_each_vehicle_near(spot, [&](const Mover& o) {
                if (vehicle || !o.ground_vehicle() || o.speed != 0) return;
                const Vec3 at = world_.position(o.slot);
                if (std::abs(at.z - spot.z) <= 300 && detail::WalkBox(at, o).outside(spot) < detail::kWalkRadius)
                    vehicle = o.id;
            });
        }
        return vehicle;
    };
    const auto vehicle = parked_at(target);
    if (!vehicle && unoccupied(target)) {
        return std::nullopt;
    }
    // Rings around the target, kPersonSpacing apart; on the nearest ring with room, the spot
    // nearest the walker, so people coming from one side fill that side first.
    const Vec3 from = world_.position(m.slot);
    const MoverClass cls = m.params.mover_class;
    const bool jumping = !m.actions.empty() && m.actions.front().type == Action::Type::Order &&
                         m.actions.front().mode == static_cast<std::uint8_t>(OrderKind::Jump);
    const bool afloat = !m.house && (jumping || world_.find_command(m.slot, "Dive")) && water_at(target);
    const auto site = afloat ? dive_site(target) : std::nullopt;
    const auto passable = [&](Vec3 spot) {
        return nav_mesh_.empty() ? grid_.empty() || grid_.passable(cls, spot.x, spot.y)
                                 : nav_mesh_.speed(cls, spot.x, spot.y, *nav_scratch_, spot.z) > 0;
    };
    if (vehicle && !afloat) {
        const auto centre = world_.position(world_.slot(vehicle));
        const Vec3 side = distance_sq_xy(centre, target) < 1 ? from : target;
        const Vec3 spot = approach_point(vehicle, side, detail::kWalkCorner);
        if (unoccupied(spot) && !parked_at(spot) && passable(spot)) return spot;
    }
    for (int ring = 1; ring <= kRings; ++ring) {
        const int count = 6 * ring;
        const float radius = kPersonSpacing * static_cast<float>(ring);
        if (jumping && radius > 200) break;
        const float turn = ring % 2 == 1 ? 0.5f : 0.0f; // odd rings half a step round: no spokes
        std::optional<Vec3> best;
        float best_d = 0;
        for (int k = 0; k < count; ++k) {
            const float angle = 2 * kPi * (static_cast<float>(k) + turn) / static_cast<float>(count);
            Vec3 spot{target.x + radius * std::cos(angle), target.y + radius * std::sin(angle), target.z};
            if (!unoccupied(spot)) continue;
            if (afloat) {
                // A second rescuer needs room on the same side of the bank and in the same site.
                if (site && !is_in_virtual_object(*site, spot)) continue;
                if (!grid_.passable(MoverClass::Boat, spot.x, spot.y) &&
                    !grid_.passable(MoverClass::Diver, spot.x, spot.y)) continue;
                spot.z = water_height(spot.x, spot.y).value_or(target.z);
                if (!water_at(spot)) continue;
            } else {
                if (!m.house) spot.z = ground_height_near(spot);
                if (parked_at(spot) || !passable(spot)) continue;
            }
            const float d = distance_sq_xy(from, spot);
            if (!best || d < best_d) {
                best = spot;
                best_d = d;
            }
        }
        if (best) {
            return best;
        }
    }
    return std::nullopt;
}

bool Simulation::plan_vehicle(Mover& m, Vec3 from, Vec3 target) {
    const auto t0 = Clock::now();
    ++stats_.routes_planned;
    const MoverClass cls = m.params.mover_class;
    const bool water = cls == MoverClass::Boat || cls == MoverClass::Ship;
    target.z = water ? water_height(target.x, target.y).value_or(from.z) : ground_height_near(target);
    m.route.clear();
    m.next = 1;
    m.ghost_time = 0;
    m.ghost_total = 0;
    m.phasing_time = -1;
    m.recovery_delay = 0;
    m.recovery_tries = 0;
    m.stranded_time = 0;
    m.rerouted = false;
    m.jam_time = 0;
    m.blocked_time = 0;
    m.backing = false;
    m.yield_time = 0;
    m.lane_check = 0;
    m.lane_free = 1e30f;
    const float distance = distance_xy(from, target);
    const bool reverse = !water && !m.traffic && !m.chasing && distance < kReverseReach &&
                         std::abs(m.speed) < 80 &&
                         std::abs(wrap_angle(heading_to(from, target) - (m.heading + kPi))) < 1.2f;
    const bool local = distance < kDirectDrive || reverse;
    // Between the two levels at a bridge there is no straight way: the roads lead up and down.
    const bool other_level = !water && std::abs(from.z - target.z) > kUnderBridge &&
                             (under_bridge_possible(from.x, from.y) || under_bridge_possible(target.x, target.y));
    bool direct_ok = !other_level && vehicle_line_passable(cls, from, target);
    if (direct_ok && m.id && !water &&
        (local || (!m.traffic && roads_.nodes().empty()))) {
        gather_standing(m, standing_, true);
        direct_ok = sweep_free(m, from, target, standing_, touching(m, standing_));
    }
    const std::uint8_t user = m.id ? road_user(m) : probe_road_user_;
    if (direct_ok) {
        std::vector<std::uint8_t> scratch;
        if (const auto* shut = closures_for(user, from, scratch)) {
            direct_ok = !drives_closed(from, target, *shut, user) && !on_closed_road(target, *shut, user);
        }
    }
    PathPlan* plan = begin_plan(m, PathPlanner::Vehicle, from, target);
    auto note = [&](std::string text) {
        if (plan) {
            plan->log.push_back(std::move(text));
        }
    };
    auto done = [&](bool ok) {
        if (ok && water && distance > 0) {
            // A shore click describes where the bow should arrive, not where the centre can sit.
            // Back up along the actual approach, including short final legs of a grid path.
            ok = false;
            const float step = std::max(1.f, grid_.cell_size() * 0.5f);
            float left = 600.f + m.params.length * 0.5f;
            while (m.route.size() > 1 && left >= 0) {
                auto& end = m.route.back().position;
                const Vec3 prev = m.route[m.route.size() - 2].position;
                const float len = distance_xy(prev, end);
                const float heading = len > 0 ? heading_to(prev, end) : m.heading;
                for (float back = 0; back <= left && back < len; back += step) {
                    Vec3 at = lerp(end, prev, back / len);
                    at.z = water_height(at.x, at.y).value_or(from.z);
                    if (!vessel_fits(m, at, heading)) continue;
                    end = at;
                    ok = true;
                    break;
                }
                if (ok) break;
                left -= len;
                m.route.pop_back();
            }
            if (!ok) {
                note("No room for the hull at the destination.");
                m.route.clear();
            }
        }
        const double ms = ms_since(t0);
        stats_.planning_ms += ms;
        end_plan(plan, m, ok, ms);
        return ok;
    };
    auto straight = [&] {
        m.route = {{from, 0, !water}, {target, 0, !water}};
        return done(true);
    };
    if (plan) {
        note("Target " + std::to_string(static_cast<int>(distance_xy(from, target))) + " units away.");
        note(direct_ok ? "Straight line to it is passable." : "Straight line to it is blocked.");
    }
    if (water) {
        // Flooded areas and rivers need not have an authored waterway. Use
        // the class-specific grid and the liquid at each waypoint.
        if (direct_ok) return straight();
        auto goal = grid_.nearest_passable(cls, target, 600);
        if (!goal) {
            note("No navigable water near the target.");
            return done(false);
        }
        goal->z = water_height(goal->x, goal->y).value_or(from.z);
        expanded_.clear();
        if (grid_.find_path(cls, from, *goal, grid_scratch_, walk_points_, kGridBudget,
                            plan ? &expanded_ : nullptr)) {
            if (plan) sample_explored(*plan, expanded_, true);
            note("Follows navigable water to the target or its nearest bank.");
            m.route.push_back({from, 0, false});
            for (auto point : walk_points_) {
                point.z = water_height(point.x, point.y).value_or(from.z);
                m.route.push_back({point, 0, false});
            }
            return done(true);
        }
        // A mapped channel may span a longer distance than the grid search budget.
        // It must still be navigable at every segment and both endpoints.
        const auto start = roads_.nearest(from, true, kRoadReach, m.heading);
        const auto end = roads_.nearest(*goal, true, kMaxOffroad);
        if (!start || !end || !grid_.line_passable(cls, from, start->point) ||
            !grid_.line_passable(cls, end->point, *goal) ||
            !roads_.find_route(*start, *end, road_search_.scratch, road_search_.points, m.heading)) {
            note("No connected water route.");
            return done(false);
        }
        note("Follows a mapped waterway between navigable stretches.");
        m.route.push_back({from, 0, false});
        for (const auto& point : road_search_.points) {
            // Waterways are shared by both classes, but ships cannot
            // inherit a smaller boat's access to shallow water.
            const Vec3 last = m.route.back().position;
            const Vec3 next{point.position.x, point.position.y,
                            water_height(point.position.x, point.position.y).value_or(from.z)};
            if (!grid_.line_passable(cls, last, next)) {
                m.route.clear();
                note("The channel crosses terrain this vessel cannot enter.");
                return done(false);
            }
            m.route.push_back({next, 0, false});
        }
        m.route.push_back({*goal, 0, false});
        return done(true);
    }
    if (local && direct_ok) {
        note(reverse ? "Clear behind: back directly to the target." : "Nearby target: drive straight.");
        return straight();
    }
    if (direct_ok && roads_.nodes().empty()) {
        note("No road network: drive straight.");
        return straight();
    }
    if (plans_in_background(m)) {
        // Keep the action alive while drive() waits for the real route.
        m.route = {{from, 0, true}, {from, 0, true}};
        submit_plan(m, target, direct_ok, plan);
        stats_.planning_ms += ms_since(t0);
        return true;
    }
    // Distance probes skip detours, lane checks and joining ahead. No live obstacles needed.
    PlanView view = m.id ? plan_view(m) : PlanView{};
    view.road_user = user;
    return done(search_vehicle(m, from, target, direct_ok, plan, view, road_search_));
}

// A street can be drawn down a planted median. Check both strips in short
// sections so the spatial query stays local and follows changes in deck height.
static void mark_divided_roads(Mover& m, const ObstacleSet& obstacles) {
    if (obstacles.empty()) return;
    for (std::size_t i = 0; i + 1 < m.route.size(); ++i) {
        auto& leg = m.route[i];
        if (leg.half_width < m.params.width || leg.lanes.known) continue;
        const Vec3 a = leg.position, b = m.route[i + 1].position;
        const float length = distance_xy(a, b);
        if (length < 1) continue;
        const Vec3 shift = right_of(a, b) * (leg.half_width * 0.5f);
        const float heading = heading_to(a, b);
        const int steps = static_cast<int>(std::min(1024.f, std::ceil(length / 500)));
        for (int j = 0; j < steps; ++j) {
            const Vec3 q = lerp(a, b, (static_cast<float>(j) + 0.5f) / static_cast<float>(steps));
            Obstacle strip{q.x, q.y, length / (2 * static_cast<float>(steps)), m.params.width * 0.5f,
                           heading, q.z + 30, q.z + 150, {}};
            if (!obstacles.blocked(strip)) continue;
            strip.x += shift.x;
            strip.y += shift.y;
            if (!obstacles.blocked(strip)) {
                leg.divided = true;
                break;
            }
        }
    }
}

bool Simulation::search_open_vehicle(Mover& m, Vec3 from, Vec3 target, bool direct_ok, PathPlan* plan,
                                     const PlanView& view, RoadSearch& search, bool not_ahead) const {
    const MoverClass cls = m.params.mover_class;
    const bool water = cls == MoverClass::Boat || cls == MoverClass::Ship;
    std::vector<std::uint32_t> closed;
    auto note = [&](std::string text) {
        if (plan) {
            plan->log.push_back(std::move(text));
        }
    };
    // From the street the vehicle faces along, and preferably on in the way it faces (no U-turn
    // first, no start along a crossing street in the middle of a junction).
    auto start = roads_.nearest(from, water, kRoadReach, m.heading,
                                !water && under_bridge_possible(from.x, from.y));
    auto goal = roads_.nearest(target, water, 1e9f, std::numeric_limits<float>::quiet_NaN(),
                               !water && under_bridge_possible(target.x, target.y));
    if (m.id && !m.traffic && !m.chasing && !water) {
        // The nearest street may lie behind the yard's wall and its gate on another one.
        if (start) {
            start = access(m, from, *start, view, plan);
        }
        if (goal) {
            goal = access(m, target, *goal, view, plan);
        }
    }
    search.expanded.clear();
    std::uint32_t not_out = RoadGraph::kNone, not_in = RoadGraph::kNone;
    if (not_ahead && start) {
        const auto& e = roads_.edges()[start->edge];
        const Vec3 along = roads_.nodes()[e.b] - roads_.nodes()[e.a];
        not_out = along.x * std::cos(m.heading) + along.y * std::sin(m.heading) > 0 ? e.b : e.a;
    }
    // Road closures: the search does not take closed edges. An end of the route on one is
    // refused, unless it is at a junction: then the closed edge is not driven along.
    std::vector<std::uint8_t> open_scratch;
    const std::uint8_t user = view.road_user;
    const auto* shut = closures_for(user, from, open_scratch);
    bool goal_shut = false;
    if (shut && start && goal) {
        const auto far_end = [&](const RoadGraph::Place& at) {
            const auto& e = roads_.edges()[at.edge];
            return at.t < 0.5f ? e.b : e.a;
        };
        if ((*shut)[start->edge] & user) {
            not_out = far_end(*start);
        }
        if ((*shut)[goal->edge] & user) {
            goal_shut = on_closed_road(goal->point, *shut, user);
            not_in = far_end(*goal);
        }
    }
    const bool routed = start && goal && !goal_shut &&
                        roads_.find_route(*start, *goal, search.scratch, search.points, m.heading,
                                          plan ? &search.expanded : nullptr, &closed, not_out, not_in,
                                          m.siren_call() || m.chasing ? 2.0f : 8.0f, shut, user);
    if (not_ahead && !routed) {
        return false; // there is no other way
    }
    if (plan) {
        if (!start) {
            note("No " + std::string(water ? "waterway" : "road") + " within " +
                 std::to_string(static_cast<int>(kRoadReach)) + " of the vehicle.");
        } else {
            note("Joins the network " + std::to_string(static_cast<int>(start->distance)) + " units away.");
        }
        if (goal) {
            note("The network's nearest point to the target is " +
                 std::to_string(static_cast<int>(goal->distance)) + " units from it.");
        }
        sample_explored(*plan, search.expanded, false);
        note("Road search expanded " + std::to_string(plan->explored_total) + " nodes.");
    }
    // Only closed roads lead there: no way, rather than one along the verge beside them.
    if (!routed && shut && !direct_ok && start && goal &&
        roads_.find_route(*start, *goal, search.scratch, search.points, m.heading)) {
        note("The only way there is along a closed road: does not go.");
        m.route.clear();
        return false;
    }
    if (!routed) {
        if (!direct_ok || (m.id && !water && !m.traffic &&
                           !sweep_free(m, from, target, view.standing, view.touched))) {
            m.route = {{from, 0, true}, {from, 0, true}};
            detour(m, target, plan, view);
            const bool moved = distance_xy(m.route.back().position, from) > 1;
            // Only vehicles and people shut it in: set off anyway, it gets unstuck on the way.
            if (!moved && view.may_pass && sweep_free(m, from, target, ObstacleSet{}, view.touched)) {
                note("Shut in: drive straight and get unstuck.");
                m.route = {{from, 0, true}, {target, 0, true}};
                return true;
            }
            if (!moved) {
                m.route.clear();
                note("No road route and no way round: the order fails.");
            }
            return moved;
        }
        note("No road route: drive straight.");
        m.route = {{from, 0, true}, {target, 0, true}};
        return true;
    }
    if (plan) {
        for (const auto& point : search.points) {
            plan->raw.push_back(point.position);
        }
    }
    constexpr int kRoadTries = 6;
    for (int attempt = 0;; ++attempt) {
        // Onto the road (if not on it), along it, then off-road to the target if it is
        // close enough to the road and the ground allows; otherwise park at the road's
        // nearest point (docs/legacy/engine.md, "Movement and navigation"). A vehicle beside the
        // road joins it ahead (join_ahead).
        const bool beside = start->distance > 30;
        if (beside) {
            m.route.push_back({from, 0, true});
        }
        for (std::size_t i = 0; i < search.points.size(); ++i) {
            const auto& p = search.points[i];
            // Nodes a few units apart (a crossing split into several, a join's stub) only make the
            // route zigzag in the junction: keep one.
            if (!m.route.empty() && i + 1 < search.points.size() && distance_xy(m.route.back().position, p.position) < 30) {
                continue;
            }
            m.route.push_back({p.position, p.half_width, false});
            LegLanes& lanes = m.route.back().lanes;
            lanes = p.lanes;
            m.route.back().divided = lanes.divided;
            // A unit under way to a call has the bus or emergency lane to itself.
            if (lanes.priority < LegLanes::kNone && (m.siren_call() || m.response != Response::None)) {
                if (!lanes.can_pass()) lanes.passing = lanes.usual;
                lanes.usual = lanes.priority;
            }
        }
        if (m.id && !water) mark_divided_roads(m, static_obstacles_);
        const auto beside_median = [&] {
            if (m.route.size() < 3 || !m.route[1].divided) return false;
            const auto& road = m.route[1];
            const Vec3 right = right_of(road.position, m.route[2].position);
            const Vec3 delta = from - road.position;
            const float across = delta.x * right.x + delta.y * right.y;
            return across > 0 && across <= road.half_width && distance_xy(from, road.position) <= road.half_width;
        };
        // The road search projects onto the centreline, but the driver follows
        // the offset lane. A click in that lane needs neither a merge nor a
        // kerb manoeuvre. Keep the actual road legs (and their traffic rules).
        const auto in_lane = [&](std::size_t leg, Vec3 at, Vec3 point) {
            const auto& a = m.route[leg];
            const auto b = m.route[leg + 1].position;
            const auto offset = right_of(a.position, b) * a.lane_distance(kUsualLane);
            return view.player_unit && !m.traffic && !m.chasing && !water && a.half_width > 0 &&
                   distance_xy(at + offset, point) < 15;
        };
        if (beside && m.route.size() >= 3 && in_lane(1, m.route[1].position, from)) {
            m.route.erase(m.route.begin());
            note("Already in the travel lane.");
        } else if (beside && beside_median()) {
            m.route.erase(m.route.begin());
            note("Already in the lane beside a blocked centre line.");
        } else if (beside && join_ahead(m, view)) {
            note("The road's nearest point is beside or behind: joins it further ahead.");
        }
        if (goal->distance > 30 && m.route.size() >= 2 &&
            in_lane(m.route.size() - 2, m.route.back().position, target)) {
            note("The target is in the travel lane.");
        } else if (goal->distance > 30 && goal->distance <= kMaxOffroad && vehicle_line_passable(cls, goal->point, target)) {
            // Beside the street it parks parallel to it: out of the lane early, then a straight
            // piece along the street up to the target.
            if (!(m.parking.serial && distance_sq_xy(m.parking.point, target) < 1 &&
                  goal->distance <= roads_.edges()[goal->edge].half_width + m.params.width &&
                  park_along(m, target, view))) {
                m.route.back().ground = true;
                m.route.back().half_width = 0;
            }
            m.route.push_back({target, 0, true});
            note("Leaves the road for the last stretch to the target.");
        } else if (goal->distance > kMaxOffroad) {
            note("The target is more than " + std::to_string(static_cast<int>(kMaxOffroad)) +
                 " off the road: parks at the road's nearest point.");
        } else if (goal->distance > 30) {
            note("The ground to the target is blocked: parks at the road's nearest point.");
        }
        if (m.route.size() < 2) {
            m.route.insert(m.route.begin(), {from, 0, true});
        }
        // Traffic is a snapshot, not a road closure. If it prevents a complete plan,
        // retry the original street route against permanent obstacles before closing an edge.
        std::vector<Waypoint> streets;
        if (!view.vehicles.empty() && !m.traffic && !m.chasing && !water) {
            streets = m.route;
        }
        detour(m, target, plan, view);
        // A narrow pontoon can replace the full road: centre the route over it before a lane
        // offset steers over the edge.
        const bool driven = m.id && !m.traffic && !m.chasing && !water;
        if (driven) centre_over_narrow_decks(m.route, kUsualLane);
        auto in_the_way = clear_road(m, plan, view);
        if (in_the_way && !streets.empty()) {
            note("Retries the street route with live traffic avoidance while driving.");
            m.route = std::move(streets);
            m.next = 1;
            PlanView fixed;
            fixed.here = view.here;
            fixed.touched = view.touched;
            fixed.spent = view.spent;
            detour(m, target, plan, fixed);
            if (driven) centre_over_narrow_decks(m.route, kUsualLane);
            in_the_way = clear_road(m, plan, fixed);
            view.spent = fixed.spent;
        }
        // Setting off to the side or backwards: the turn onto the road is planned round what stands
        // there. Steering found it by trial, shunting against the walls beside the car.
        const auto depart = [&] {
            if (!m.id || m.traffic || m.chasing || water || m.route.size() < 2 || m.route.front().gear != 0) {
                return;
            }
            Vec3 on = m.route[1].position;
            for (std::size_t i = 1; i + 1 < m.route.size() && distance_xy(from, on) < 250 && m.route[i].gear == 0; ++i) {
                on = m.route[i + 1].position;
            }
            if (std::abs(wrap_angle(heading_to(from, on) - m.heading)) > 0.9f) {
                m.next = 1;
                search_recovery(m, plan, view, true);
            }
        };
        if (!in_the_way) {
            depart();
            return true;
        }
        const auto edge = roads_.nearest(*in_the_way, water, kRoadReach);
        constexpr std::uint32_t kEnough = 60000; // poses: about half a second
        if (attempt < kRoadTries && edge && view.spent < kEnough) {
            // Its own street or the target's is blocked one way: the other way along it is left.
            const auto& e = roads_.edges()[edge->edge];
            if (edge->edge == start->edge && search.points.size() > 2) {
                not_out = distance_xy(roads_.nodes()[e.a], search.points[1].position) < 1 ? e.a : e.b;
            } else if (edge->edge == goal->edge && search.points.size() > 2) {
                not_in = distance_xy(roads_.nodes()[e.a], search.points[search.points.size() - 2].position) < 1 ? e.a : e.b;
            } else {
                closed.push_back(edge->edge);
            }
            if (roads_.find_route(*start, *goal, search.scratch, search.points, m.heading, nullptr, &closed,
                                  not_out, not_in, m.siren_call() || m.chasing ? 2.0f : 8.0f, shut, user)) {
                note("No way round there: tries another road.");
                m.route.clear();
                continue;
            }
        }
        // As near as it gets: up to what is in the way.
        std::size_t leg = 0;
        float nearest = 1e30f, at = 0;
        for (std::size_t i = 0; i + 1 < m.route.size(); ++i) {
            const Vec3 a = m.route[i].position, b = m.route[i + 1].position;
            const float length = distance_xy(a, b);
            const float t = length > 1 ? std::clamp(((in_the_way->x - a.x) * (b.x - a.x) +
                                                     (in_the_way->y - a.y) * (b.y - a.y)) / (length * length), 0.0f, 1.0f)
                                       : 0.0f;
            const float d = distance_xy(lerp(a, b, t), *in_the_way);
            if (d < nearest - 1) {
                nearest = d;
                leg = i;
                at = length * t;
            }
        }
        float back = m.params.length * 0.5f + 200;
        while (leg > 0 && at < back) {
            back -= at;
            --leg;
            at = distance_xy(m.route[leg].position, m.route[leg + 1].position);
        }
        if (at - back > 1 && m.route[leg].gear == 0) {
            const Vec3 a = m.route[leg].position, b = m.route[leg + 1].position;
            const Vec3 stop = lerp(a, b, (at - back) / std::max(1.0f, distance_xy(a, b)));
            if (distance_xy(from, stop) > 400 && distance_xy(stop, target) + 200 < distance_xy(from, target)) {
                m.route.resize(leg + 1);
                m.route.push_back({stop, 0, m.route.back().ground});
                note("The way is obstructed and there is no other: goes as near as it can.");
                depart();
                return true;
            }
        }
        note("The way is obstructed and there is no other: does not go.");
        m.route.clear();
        return false;
    }
}

// The route ends on the street beside `target`: replaces its end by a lane change and a straight
// piece parallel to the street, so the vehicle stands along it on arrival. False (route unchanged)
// where the street is too short or bends too much for that, or something is in the way.
bool Simulation::park_along(Mover& m, Vec3 target, const PlanView& view) const {
    auto& r = m.route;
    if (r.size() < 2 || r[r.size() - 2].half_width <= 0) return false;
    const Vec3 on = r.back().position;
    std::size_t last = r.size() - 2; // the start of the last leg long enough to have a direction
    while (last > 0 && distance_xy(r[last].position, on) < 60 && r[last - 1].half_width > 0) --last;
    const float leg = distance_xy(r[last].position, on);
    if (leg < 1) return false;
    const Vec3 dir = (on - r[last].position) * (1 / leg);
    const Vec3 delta = target - on;
    const float across = std::abs(delta.x * dir.y - delta.y * dir.x);
    const float straight = m.params.length * 0.6f + 100;
    const float wanted = straight + std::max({across * 2.5f, m.params.length * 1.5f, 350.0f});
    // Back along the street as far as it runs the same way.
    std::size_t from = r.size() - 1;
    float back = 0, before = 0; // before: what is left of the leg the lane change begins in
    Vec3 entry = on;
    while (from > 0 && back < wanted && r[from - 1].half_width > 0 && r[from - 1].gear == 0) {
        const Vec3 a = r[from - 1].position, b = r[from].position;
        const float length = distance_xy(a, b);
        if (length > 1) {
            if (((b.x - a.x) * dir.x + (b.y - a.y) * dir.y) / length < 0.9f) break;
            const float take = std::min(length, wanted - back);
            entry = lerp(b, a, take / length);
            back += take;
            before = length - take;
            if (take < length) break; // inside the leg from - 1
        }
        --from;
    }
    if (back < 300) return false;
    const std::size_t keep = std::max<std::size_t>(from, 1); // points before the lane change
    Waypoint road = r[keep - 1];
    // It leaves from the lane it drives in, not from the middle of the street. Half the lane's
    // distance: lane_corner() takes the middle between the lane of the street's leg, which starts
    // from this point too, and the point itself. A short leg of its own keeps the rest straight.
    const Vec3 middle = entry;
    entry = entry + right_of(entry, entry + dir) * (road.lane_distance(kUsualLane) * 0.5f);
    const Vec3 along = target - dir * std::min(straight, back * 0.45f);
    const auto cls = m.params.mover_class;
    if (!vehicle_line_passable(cls, entry, along) || !vehicle_line_passable(cls, along, target)) return false;
    // Something stands on the last piece: detour() plans the approach afresh, and for that it
    // needs the street up to its end, not a lane change nobody will drive.
    if (!sweep_free(m, along, target, view.standing, view.touched)) return false;
    r.resize(keep);
    if (before > 100) {
        road.position = middle - dir * std::min(200.0f, before - 50);
        r.push_back(road);
    }
    r.push_back({entry, 0, true});
    r.push_back({along, 0, true});
    return true;
}

void Simulation::plan_path(Mover& m, const MapPath& path) {
    const Vec3 pos = world_.position(m.slot);
    const std::size_t n = path.points.size();
    const bool forward = m.path_direction > 0;
    if (!m.actions.empty() && m.actions.front().assigned_track) {
        m.route.clear();
        for (std::size_t i = 0; i < n; ++i) {
            m.route.push_back({path.points[forward ? i : n - 1 - i], 0, false});
        }
        if (n && path.mode == 2) m.route.push_back(m.route.front());
        m.next = 1;
        Action& run = m.actions.front();
        // Keep driving beyond the last point until the rear cars clear the map.
        for (const auto& train : freeplay_.trains) {
            if (train.run == run.serial) {
                m.route.push_back({train.exit, 0, false});
                break;
            }
        }
        // What drifts on the water is already where the current finds it. Trains and staged
        // actors start at the track entrance.
        const auto* drifter = persons_.find(m.id);
        const auto run_class = m.params.mover_class;
        const bool afloat = run_class == MoverClass::Boat || run_class == MoverClass::Ship ||
                            (drifter && drifter->drowning());
        const bool stored = (world_.flags(m.slot) & (kHidden | kUnplaced)) ||
                            (!grid_.empty() && !grid_.cell_at(pos.x, pos.y));
        if (run.phase == 0 && (!afloat || stored)) {
            if (n) place(m, m.route.front().position);
            run.phase = 1;
        } else {
            run.phase = 1;
            // Join the nearest stretch (also when resumed after an inserted action).
            float best = std::numeric_limits<float>::max();
            for (std::size_t i = 0; i + 1 < m.route.size(); ++i) {
                const Vec3 a = m.route[i].position, d = m.route[i + 1].position - a;
                const float length2 = d.x * d.x + d.y * d.y;
                const float t = length2 > 0
                    ? std::clamp(((pos.x - a.x) * d.x + (pos.y - a.y) * d.y) / length2, 0.0f, 1.0f)
                    : 0.0f;
                const float distance = distance_xy(pos, a + d * t);
                if (distance < best) {
                    best = distance;
                    m.next = static_cast<std::uint32_t>(i + 1);
                }
            }
        }
        return;
    }
    const bool authored_lane = m.vehicle_like() && !path.lane.empty();
    const auto point = [&](std::size_t i) {
        return authored_lane ? path.vehicle_point(i, forward) : path.points[i];
    };
    std::size_t nearest = 0;
    for (std::size_t i = 1; i < n; ++i) {
        if (distance_sq_xy(pos, point(i)) < distance_sq_xy(pos, point(nearest))) {
            nearest = i;
        }
    }
    m.route.clear();
    m.route.push_back({pos, 0, false});
    // Scripted patrols can run entirely outside the terrain. Do not project
    // such segments onto the map edge, even if a nearby polygon is available.
    const auto off_map = [&](Vec3 a, Vec3 b) {
        const auto origin = grid_.origin();
        return std::max(a.x, b.x) < origin.x || std::max(a.y, b.y) < origin.y ||
               std::min(a.x, b.x) >= origin.x + static_cast<float>(grid_.width()) * grid_.cell_size() ||
               std::min(a.y, b.y) >= origin.y + static_cast<float>(grid_.height()) * grid_.cell_size();
    };
    const bool loop = path.mode == 2;
    const auto count = loop ? n : (forward ? n - nearest : nearest + 1);
    // A vehicle already level with the nearest point or past it, and beside the path (spawned
    // in its lane), joins the line where it is. A leg sideways to that point is never passed:
    // the vehicle flips to and fro on it where it stands.
    std::size_t first = 0;
    if (m.vehicle_like() && count > 1) {
        const Vec3 a = point(nearest), b = point((nearest + (forward ? 1 : n - 1)) % n);
        const float dx = b.x - a.x, dy = b.y - a.y, len = std::hypot(dx, dy);
        if (len > 1) {
            const float along = ((pos.x - a.x) * dx + (pos.y - a.y) * dy) / len;
            const float beside = std::abs((pos.x - a.x) * dy - (pos.y - a.y) * dx) / len;
            if (along > -50 && along < len && beside < 600) {
                m.route.front().position = lerp(a, b, std::max(along, 0.0f) / len);
                first = loop ? 0 : 1; // a loop already starts with the point after the nearest
            }
        }
    }
    const auto* person = m.vehicle_like() ? nullptr : persons_.find(m.id);
    const bool flight = detail::flying_bird(person) && !m.actions.empty() &&
                        m.actions.front().type == Action::Type::FollowPath;
    if (flight) m.route.front().position = detail::flight_point(*this, pos);
    const bool escape = (person && (person->role == PersonRole::Gangster || person->fleeing)) ||
                        (!m.actions.empty() && m.actions.front().type == Action::Type::Flee);
    unsigned missed = 0;
    for (std::size_t k = first; k < count; ++k) {
        const auto offset = loop ? k + 1 : k;
        Vec3 to = point((nearest + (forward ? offset : n - offset)) % n);
        if (flight) {
            // Fly over obstacles on the original line, independent of walkability.
            m.route.push_back({detail::flight_point(*this, to), 0, false});
            continue;
        }
        const Vec3 from = m.route.back().position;
        // Escape paths can end far beyond the playable area. Route to the exit
        // on its boundary rather than drawing a straight line through the last block.
        if (escape && !loop && k + 1 == count && !grid_.empty()) {
            const auto inside = [&](Vec3 p) {
                const auto cell = grid_.cell_at(p.x, p.y);
                return cell && grid_.open_type(*cell) != NavGrid::kOutside;
            };
            if (inside(from) && !inside(to)) {
                Vec3 end = from;
                for (int step = 0; step < 20; ++step) {
                    const Vec3 mid = lerp(end, to, 0.5f);
                    if (inside(mid)) end = mid;
                    else to = mid;
                }
                to = end;
            }
        }
        // Preserve authored points and heights on clear stretches. A path can join
        // from far away or cross a wall added since the path was drawn.
        const bool house_mesh = m.house && interior_houses_.contains(m.house.value) && !nav_mesh_.empty();
        if (m.vehicle_like() || (m.house && !house_mesh) || (!escape && nav_mesh_.empty()) || off_map(from, to) ||
            walk_clear(m, from, to)) {
            const std::size_t leg = nearest + offset; // ends at this point
            if (m.vehicle_like() && forward && leg > 0 && leg - 1 < path.limits.size()) {
                LegLanes& lanes = m.route.back().lanes; // driven as drawn: only the limit and where to overtake
                lanes.known = true;
                lanes.left_hand = left_hand_;
                lanes.limit = path.limits[leg - 1];
                const float pass = leg - 1 < path.passes.size() ? path.passes[leg - 1] : 0;
                lanes.passing = pass != 0 ? pass : LegLanes::kNone;
            }
            m.route.push_back({to, 0, false});
            missed = 0;
            continue;
        }
        const bool reached =
            nav_mesh_.empty()
                ? grid_.find_path(m.params.mover_class, from, to, grid_scratch_, walk_points_, kGridBudget)
                : walk_batch_->route(nav_mesh_, m, from, to, *nav_scratch_, walk_points_);
        if (!reached) {
            // A waypoint can project into a closed courtyard. Try rejoining
            // beyond it from the last reachable point, never skip the end.
            if (k + 1 < count && ++missed <= 3) {
                continue;
            }
            if (escape || house_mesh) {
                // Neither a failed escape nor an indoor path may cut through a solid wall.
                m.route.clear();
                m.next = 0;
                return;
            }
            // No way round: the path is authored, so walk it as drawn. Dropping the route
            // left many of the base game's pedestrians standing where they start.
            m.route.push_back({to, 0, false});
            missed = 0;
            continue;
        }
        missed = 0;
        for (auto walk_point : walk_points_) {
            m.route.back().ground = !m.house;
            if (!m.house) {
                walk_point.z = ground_height_near({walk_point.x, walk_point.y, m.route.back().position.z});
            }
            m.route.push_back({walk_point, 0, false});
        }
    }
    m.next = 1;
    if (m.vehicle_like() && !authored_lane) {
        set_path_lanes(m.route);
        mark_divided_roads(m, static_obstacles_);
    }
    if (PathPlan* plan = begin_plan(m, PathPlanner::MapPath, pos, m.route.back().position)) {
        plan->log.push_back("Follows the map path \"" + path.name + "\" from its nearest point.");
        end_plan(plan, m, true, 0);
    }
}

// Fallback for paths without authored offsets. A
// segment that lies on a street's centre line gets the street's width (the lane
// offset comes from it). A path drawn off the centre is followed as drawn.
void Simulation::set_path_lanes(std::vector<Waypoint>& route) const {
    for (std::size_t i = 0; i + 1 < route.size(); ++i) {
        const Vec3 a = route[i].position, b = route[i + 1].position;
        if (distance_xy(a, b) < 1) {
            continue;
        }
        const Vec3 mid = (a + b) * 0.5f;
        const auto on = roads_.nearest(mid, false, 400);
        if (!on) {
            continue;
        }
        const RoadEdge& e = roads_.edges()[on->edge];
        const Vec3 ea = roads_.nodes()[e.a], eb = roads_.nodes()[e.b];
        const Vec3 along{eb.x - ea.x, eb.y - ea.y, 0}, dir{b.x - a.x, b.y - a.y, 0};
        const float cos_angle = std::abs(along.x * dir.x + along.y * dir.y) /
                                std::max(1e-3f, std::hypot(along.x, along.y) * std::hypot(dir.x, dir.y));
        if (on->distance < e.half_width * 0.3f && cos_angle > 0.9f) {
            route[i].half_width = e.half_width;
        }
    }
}

} // namespace oe::sim
