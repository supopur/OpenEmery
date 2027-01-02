#include "oe/sim/simulation.hpp"
#include "bird_flight.hpp"
#include "simulation_timing.hpp"
#include "movement_rules.hpp"
#include "oe/sim/pull.hpp"
#include "oe/sim/vec.hpp"
#include "vehicle_geometry.hpp"
#include "walk_batch.hpp"
#include "walk_vehicle.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace oe::sim {

using detail::Clock;
using detail::ms_since;
using detail::kGridBudget;
using detail::kPersonSpacing;
using detail::WalkBox;

namespace {

constexpr float kDoorwayWait = 5;        // seconds somebody waits for room behind a door

// Keep the outdoor tolerance for ramps. Inside, a car on the floor below
// must not block a responder walking above it.
float vehicle_height_tolerance(const Mover& m) {
    return m.house ? 90.f : 300.f;
}

float person_speed(const Mover& m, float factor) {
    if (m.equipment == model::kEquipShears || m.equipment == model::kEquipChainsaw) {
        factor *= 0.75f;
    }
    if (m.pulling) {
        factor *= 0.5f;
    }
    return m.params.max_speed * factor;
}

} // namespace

float Simulation::movement_speed(ObjectId unit) const {
    const Mover* m = world_.mover(unit);
    if (!m) return 0;
    if (world_.kind(m->slot) != ObjectKind::Person) return m->params.max_speed;
    return person_speed(*m, runs_now(*m) ? setup_.behaviour.run_factor : 1.0f);
}

bool Simulation::plan_walk(Mover& m, Vec3 from, Vec3 target) {
    const auto t0 = Clock::now();
    ++stats_.routes_planned;
    // What this walk leads up to: the first action after its own move that is not a turn, pause or
    // animation, which scripts put in between.
    const Action* purpose = nullptr;
    const bool moving = !m.actions.empty() && m.actions.front().type == Action::Type::Move;
    for (std::size_t i = moving ? 1 : 0; i < m.actions.size() && !purpose; ++i) {
        const auto type = m.actions[i].type;
        if (type != Action::Type::TurnTo && type != Action::Type::Wait && type != Action::Type::SwitchAnim) {
            purpose = &m.actions[i];
        }
    }
    // A surface approach can project onto a different floor or the far side
    // of an obstacle. Keep a worker who can already grab the object in place.
    if (moving && purpose && purpose->type == Action::Type::Order &&
        purpose->mode == static_cast<std::uint8_t>(OrderKind::Pull) &&
        within_pull_reach(world_, purpose->other, from) &&
        within_pull_reach(world_, purpose->other, {target.x, target.y, from.z})) {
        m.route = {{from, 0, false}};
        m.next = 1;
        return true;
    }
    // A scripted search can be requested only after arrival (through ExecuteCommand).
    // Route by the person's real command list. A native Dive is itself an explicit order
    // to enter the water. A person already afloat can also approach another swimmer.
    const bool dive = moving && purpose && purpose->type == Action::Type::WaterAir &&
                      purpose->mode == static_cast<std::uint8_t>(WaterAirKind::Dive) && is_submergible(target);
    const PersonState* swimmer =
        purpose && purpose->type == Action::Type::Lift ? persons_.find(purpose->other) : nullptr;
    const auto casualty = swimmer && swimmer->drowning() ? world_.slot(swimmer->id) : World::kNoSlot;
    const bool swim = !m.house && (dive || (casualty != World::kNoSlot && inside_water(m.id)) ||
                       (world_.find_command(m.slot, "Dive") && (water_at(target) || water_at(from))));
    const MoverClass cls = m.params.mover_class;
    // Scripted approaches bypass free_stand_spot. Route to the edge of a
    // parked vehicle before the mesh search, never to a point under it.
    if (!swim && !vehicle_cells_.empty() && (!m.house || interior_houses_.contains(m.house.value))) {
        const Vec3 requested = target;
        for_each_vehicle_near(requested, [&](const Mover& other) {
            if (!other.ground_vehicle() || other.speed != 0 || target != requested) return;
            const auto at = world_.position(other.slot);
            if (std::abs(at.z - (m.house ? from.z : requested.z)) > vehicle_height_tolerance(m) ||
                WalkBox(at, other).outside(requested) >= detail::kWalkRadius) return;
            const Vec3 side = distance_sq_xy(at, requested) < 1 ? from : requested;
            target = approach_point(other.id, side, detail::kWalkCorner);
        });
    }
    m.route.clear();
    m.next = 1;
    bool ok = false;
    PathPlan* plan = begin_plan(m, PathPlanner::Walk, from, target);
    auto note = [&](std::string text) {
        if (plan) {
            plan->log.push_back(std::move(text));
        }
    };
    expanded_.clear();
    // Inside a building without an interior mesh the walk grid does not apply: walk straight.
    const bool house_mesh = m.house && interior_houses_.contains(m.house.value) && !nav_mesh_.empty();
    const bool use_grid = !m.house && (swim || nav_mesh_.empty());
    std::optional<Vec3> goal;
    if (swim && water_at(target)) {
        if (grid_.passable(MoverClass::Boat, target.x, target.y) ||
            grid_.passable(MoverClass::Diver, target.x, target.y)) goal = target;
    } else if (use_grid) {
        goal = grid_.nearest_passable(cls, target, 600);
    }
    if (m.house && !house_mesh) {
        walk_points_ = {target};
        ok = true;
        note("Inside a building: walk straight.");
    } else if (!use_grid) {
        Vec3 walk_target = target;
        if (house_mesh) {
            walk_target.z = from.z;
        }
        ok = walk_batch_->route(nav_mesh_, m, from, walk_target, *nav_scratch_, walk_points_, /*allow_partial=*/true);
        if (plan) {
            note(ok ? "Detour funnel: " + std::to_string(walk_points_.size()) + " points."
                    : "Detour found no complete walkable path.");
        }
    } else if (goal) {
        if (distance_xy(*goal, target) > grid_.cell_size()) {
            note("The target is not passable: aims " +
                 std::to_string(static_cast<int>(distance_xy(*goal, target))) + " units beside it.");
        }
        // Standing on an obstacle (next to a wall, just out of a building): from the nearest
        // spot people may stand on.
        Vec3 start = from;
        if (!swim && !grid_.passable(cls, from.x, from.y)) {
            start = grid_.nearest_passable(cls, from, 1200).value_or(from);
            note("Stands on impassable ground: starts from the nearest passable cell.");
        }
        const bool found = grid_.find_path(cls, start, *goal, grid_scratch_, walk_points_, kGridBudget,
                                           plan ? &expanded_ : nullptr, swim);
        if (plan) {
            sample_explored(*plan, expanded_, true);
            if (found && expanded_.empty()) {
                note("The target is in line of sight: no search needed.");
            } else {
                note("Grid A* expanded " + std::to_string(plan->explored_total) + " cells (budget " +
                     std::to_string(kGridBudget) + ").");
            }
            if (found && !expanded_.empty()) {
                for (const std::uint32_t cell : grid_scratch_.cells) {
                    Vec3 at = grid_.cell_center(cell);
                    at.z = ground_height(at.x, at.y);
                    plan->raw.push_back(at);
                }
                note("Shortened by line of sight: " + std::to_string(grid_scratch_.cells.size()) +
                     " cells to " + std::to_string(walk_points_.size()) + " points.");
            } else if (!found) {
                note(expanded_.size() >= kGridBudget ? "The search ran out of its budget."
                                                     : "No path: the target is cut off.");
            }
        }
        if (found) {
            if (distance_xy(start, from) > 1) {
                walk_points_.insert(walk_points_.begin(), start);
            }
            ok = true;
        }
    }
    if (!ok && use_grid && grid_.empty()) {
        walk_points_ = {target};
        ok = true;
        note("No navigation data: walk straight.");
    }
    if (!goal && use_grid) {
        note("No passable cell within 600 units of the target.");
    }
    if (ok) {
        const bool on_ground = !swim && !m.house;
        m.route.push_back({from, 0, on_ground});
        m.route.back().swim_route = swim;
        float level = from.z; // grid points carry no height: they stay on the walker's level
        for (std::size_t i = 0; i < walk_points_.size(); ++i) {
            Vec3 p = walk_points_[i];
            if (!m.house) {
                // Mesh points carry the height of their layer; the order's target its own.
                if (use_grid) p.z = i + 1 == walk_points_.size() ? target.z : level;
                if (swim && water_at(p)) {
                    const float fallback = casualty != World::kNoSlot ? world_.position(casualty).z : target.z;
                    p.z = water_height(p.x, p.y).value_or(fallback);
                } else {
                    p.z = ground_height_near(p);
                }
                level = p.z;
            } else if (house_mesh && i + 1 == walk_points_.size()) {
                if (const auto snapped = nav_mesh_.nearest_passable(cls, p, 60, *nav_scratch_)) {
                    p.z = snapped->z;
                }
            }
            m.route.push_back({p, 0, on_ground});
            m.route.back().swim_route = swim;
        }
    }
    const double ms = ms_since(t0);
    stats_.planning_ms += ms;
    end_plan(plan, m, ok, ms);
    return ok;
}

bool Simulation::walk_clear(const Mover& m, Vec3 from, Vec3 to) const {
    const auto cls = m.params.mover_class;
    if (!m.route.empty() && m.route.front().swim_route) return grid_.line_passable(cls, from, to, true);
    return nav_mesh_.empty() ? grid_.empty() || grid_.line_passable(cls, from, to)
                             : nav_mesh_.line_passable(cls, from, to, *nav_scratch_);
}

std::optional<Vec3> Simulation::walk_aim(Mover& m, Vec3 pos) {
    // The box nobody walks a straight way through, and where the way round turns. The first is
    // inside what outside_vehicles keeps a walker out of, at a corner too, so a walker is never
    // inside it; the sizes are fixed, so a step along a way does not change which way is shortest.
    constexpr float kBlock = detail::kWalkBlock, kCorner = detail::kWalkCorner, kReached = 8;
    constexpr std::size_t kMost = 6;
    if (vehicle_cells_.empty() || (m.house && !interior_houses_.contains(m.house.value))) {
        m.avoiding = false;
        return std::nullopt;
    }
    // NPCs look every fourth tick, staggered, and keep their corner in between.
    const bool npc = m.traffic || !is_player_unit(m.id);
    if (npc && (tick_ + m.id.value) % 4 != 0) {
        if (!m.avoiding) {
            return std::nullopt;
        }
        if (distance_xy(pos, m.avoid) > kReached && walk_clear(m, pos, m.avoid)) {
            return m.avoid;
        } // at the corner: look now
    }
    m.avoiding = false;
    auto& r = m.route;
    std::array<WalkBox, kMost> boxes;
    std::size_t count = 0;
    for_each_vehicle_near(pos, [&](const Mover& o) {
        const Vec3 op = world_.position(o.slot);
        if (std::abs(op.z - pos.z) > vehicle_height_tolerance(m) ||
            distance_xy(pos, op) > o.params.length * 0.5f + 350) {
            return;
        }
        const WalkBox box(op, o);
        if (count < kMost) {
            boxes[count++] = box;
        } else {
            // In a depot, keep the closest bodies rather than the first six spawned.
            auto farthest = std::ranges::max_element(
                boxes, {}, [&](const WalkBox& b) { return b.outside(pos); });
            if (box.outside(pos) < farthest->outside(pos)) *farthest = box;
        }
    });
    // A vehicle can cover a bend in the mesh route. Plan round it towards the
    // next uncovered waypoint, but keep the bend until the mesh permits skipping it.
    auto rejoin = m.next;
    while (rejoin + 1 < r.size() &&
           std::any_of(boxes.begin(), boxes.begin() + count, [&](const WalkBox& box) {
               return box.outside(r[rejoin].position) < kCorner;
           })) {
        ++rejoin;
    }
    const Vec3 goal = r[rejoin].position;
    if (rejoin != m.next && walk_clear(m, pos, goal)) {
        m.next = rejoin;
    }
    // Keep steering and the actual collision check in agreement.
    std::size_t kept = 0;
    for (std::size_t k = 0; k < count; ++k) {
        if (boxes[k].outside(pos) > kBlock && !boxes[k].allows_entry(m)) {
            boxes[kept++] = boxes[k];
        }
    }
    count = kept;
    const auto clear = [&](Vec3 p, Vec3 q) {
        for (std::size_t k = 0; k < count; ++k) {
            if (boxes[k].blocks(p, q, kBlock)) {
                return false;
            }
        }
        return true;
    };
    std::optional<Vec3> aim;
    if (m.next != rejoin || !clear(pos, goal)) {
        // The shortest way over the boxes' corners (Dijkstra; at most 4 * kMost + 2 points).
        std::array<Vec3, 4 * kMost + 2> node{};
        std::size_t n = 0;
        node[n++] = pos;
        node[n++] = goal;
        for (std::size_t k = 0; k < count; ++k) {
            const WalkBox& b = boxes[k];
            for (const float sx : {-1.0f, 1.0f}) {
                for (const float sy : {-1.0f, 1.0f}) {
                    const float x = sx * (b.hl + kCorner), y = sy * (b.hw + kCorner);
                    const Vec3 q{b.centre.x + x * b.c - y * b.s, b.centre.y + x * b.s + y * b.c, pos.z};
                    // The vehicle can move away mid-detour. Keep a clear return
                    // to the route even if this corner becomes the last one.
                    bool free = walk_clear(m, q, goal);
                    for (std::size_t other = 0; other < count && free; ++other) {
                        free = boxes[other].outside(q) > kBlock;
                    }
                    if (free) {
                        node[n++] = q;
                    }
                }
            }
        }
        std::array<float, 4 * kMost + 2> cost;
        std::array<std::size_t, 4 * kMost + 2> from{};
        std::array<bool, 4 * kMost + 2> done{};
        cost.fill(1e30f);
        cost[0] = 0;
        for (;;) {
            std::size_t best = n;
            for (std::size_t k = 0; k < n; ++k) {
                if (!done[k] && cost[k] < 1e30f && (best == n || cost[k] < cost[best])) {
                    best = k;
                }
            }
            if (best == n || best == 1) {
                break;
            }
            done[best] = true;
            for (std::size_t k = 1; k < n; ++k) {
                const float c = cost[best] + distance_xy(node[best], node[k]);
                if (!done[k] && c < cost[k] && clear(node[best], node[k]) &&
                    walk_clear(m, node[best], node[k])) {
                    cost[k] = c;
                    from[k] = best;
                }
            }
        }
        if (cost[1] < 1e30f) {
            // The first point of the way that is not where the walker stands.
            std::array<std::size_t, 4 * kMost + 2> way{};
            std::size_t length = 0;
            for (std::size_t k = 1; k != 0; k = from[k]) {
                way[length++] = k;
            }
            while (length > 1 && distance_xy(pos, node[way[length - 1]]) <= kReached &&
                   walk_clear(m, pos, node[way[length - 2]])) {
                --length;
            }
            if (way[length - 1] != 1) {
                aim = node[way[length - 1]];
            }
        }
    }
    if (aim) {
        m.avoid = *aim;
        m.avoiding = true;
    }
    return aim;
}

Vec3 Simulation::past_people(const Mover& m, Vec3 pos, Vec3 next) const {
    constexpr float kApart = 45;
    // NPCs pass through each other: a crowd is many, and it shows little.
    if (m.house || m.traffic || !is_player_unit(m.id)) {
        return next;
    }
    const float step = distance_xy(pos, next);
    if (step < 0.01f) {
        return next;
    }
    const Vec3 forward{(next.x - pos.x) / step, (next.y - pos.y) / step, 0};
    const auto cx = static_cast<std::int32_t>(std::floor(pos.x / kVehicleCell)) + 1024;
    const auto cy = static_cast<std::int32_t>(std::floor(pos.y / kVehicleCell)) + 1024;
    float push = 0;
    const auto& movers = world_.movers();
    for (std::int32_t dy = -1; dy <= 1; ++dy) {
        for (std::int32_t dx = -1; dx <= 1; ++dx) {
            const std::uint32_t key =
                (static_cast<std::uint32_t>(cy + dy) << 16) | (static_cast<std::uint32_t>(cx + dx) & 0xffff);
            auto it = std::lower_bound(people_cells_.begin(), people_cells_.end(), std::pair{key, 0u});
            for (; it != people_cells_.end() && it->first == key; ++it) {
                const Mover& o = movers[it->second];
                if (o.id == m.id || o.id == m.linked || o.linked == m.id) {
                    continue;
                }
                const Vec3 rel = world_.position(o.slot) - next;
                const float ahead = rel.x * forward.x + rel.y * forward.y;
                const float side = rel.x * forward.y - rel.y * forward.x; // + on the right
                if (ahead > 0 && ahead < kApart && std::abs(side) < kApart) {
                    push = side >= 0 ? -1.0f : 1.0f; // head on: to the left, both of them
                }
            }
        }
    }
    const Vec3 aside{next.x + forward.y * push * step * 0.7f, next.y - forward.x * push * step * 0.7f, next.z};
    if (push != 0 && walk_clear(m, pos, aside) &&
        (m.next >= m.route.size() || walk_clear(m, aside, m.route[m.next].position))) {
        return aside;
    }
    return next;
}

Vec3 Simulation::outside_vehicles(const Mover& m, Vec3 from, Vec3 next) const {
    if (m.route.empty() || vehicle_cells_.empty() || (m.house && !interior_houses_.contains(m.house.value))) {
        return next;
    }
    const Vec3 intended = next;
    const float vertical_reach = vehicle_height_tolerance(m);
    for_each_vehicle_near(next, [&](const Mover& o) {
        const Vec3 op = world_.position(o.slot);
        if (next == from || std::abs(op.z - next.z) > vertical_reach) {
            return;
        }
        const WalkBox box(op, o);
        const auto out = box.push_out(from, next, m);
        if (out) {
            // If sliding would cross a wall, wait here instead of stepping into the vehicle.
            const bool clear = *out != from && walk_clear(m, from, *out) &&
                               (m.next >= m.route.size() || walk_clear(m, *out, m.route[m.next].position));
            if (clear) {
                next = *out;
            } else if (box.outside(from) >= 0) {
                next = from;
            }
        }
    });
    // A later slide can push someone back into a vehicle already checked.
    if (next != intended && next != from) {
        for_each_vehicle_near(next, [&](const Mover& o) {
            const auto at = world_.position(o.slot);
            if (!o.ground_vehicle() || std::abs(at.z - next.z) > vertical_reach) return;
            const WalkBox box(at, o);
            if (box.outside(from) >= 0 && box.blocks(from, next, 0)) next = from;
        });
    }
    return next;
}

bool Simulation::walk(Mover& m, float factor) {
    auto& r = m.route;
    if (r.size() < 2 || m.next >= r.size()) {
        m.speed = 0;
        return true;
    }
    const bool flight = !m.actions.empty() && m.actions.front().type == Action::Type::FollowPath &&
                        detail::flying_bird(persons_.find(m.id));
    if (!flight && !freeplay_.trains.empty() && waits_at_crossing(m)) {
        m.speed = 0;
        return false;
    }
    if (!flight && !crossings_.empty() && waits_at_kerb(m, world_.position(m.slot))) {
        m.speed = 0;
        return false;
    }
    Vec3 pos = world_.position(m.slot);
    const MoverParams& p = m.params;
    const float dt = dt_;
    const bool swimming = r.front().swim_route && water_at(pos);
    if (swimming) factor *= water_speed_factor(r[m.next].position - pos);
    const bool run = !swimming && factor >= 1 && runs_now(m);
    m.running = run || factor > 1; // fleeing, chasing or catching up can request a faster pace
    if (run) {
        factor = std::max(factor, setup_.behaviour.run_factor);
    }
    m.speed = std::min(person_speed(m, factor), m.speed + p.acceleration * dt);
    float step = m.speed * dt;
    const Vec3 began = pos;
    const auto original_next = m.next;
    if (const auto aim = flight ? std::nullopt : walk_aim(m, pos)) {
        // Round a vehicle: towards its corner, the route point waits.
        const float d = distance_xy(pos, *aim);
        if (d > 0.01f) {
            const float err = wrap_angle(heading_to(pos, *aim) - m.heading);
            m.heading = wrap_angle(m.heading + std::clamp(err, -p.turn_rate * dt, p.turn_rate * dt));
            const float t = std::min(1.0f, step / d);
            pos.x += (aim->x - pos.x) * t;
            pos.y += (aim->y - pos.y) * t;
        }
        step = -1;
    }
    // Walk through as many route points as this step reaches.
    while (step >= 0 && m.next < r.size()) {
        const Vec3 target = r[m.next].position;
        const float d = distance_xy(pos, target);
        if (d > 0.01f) {
            const float desired = heading_to(pos, target);
            const float err = wrap_angle(desired - m.heading);
            m.heading = wrap_angle(m.heading + std::clamp(err, -p.turn_rate * dt, p.turn_rate * dt));
        }
        if (step < d) {
            const float t = step / d;
            pos.x += (target.x - pos.x) * t;
            pos.y += (target.y - pos.y) * t;
            break;
        }
        step -= d;
        pos.x = target.x;
        pos.y = target.y;
        ++m.next;
    }
    const Vec3 intended = flight ? pos : past_people(m, began, pos);
    if (!flight) pos = outside_vehicles(m, began, intended);
    // A collision can undo the final step. Do not consume a waypoint or
    // complete an interaction from the wrong side of an obstruction.
    const bool blocked = distance_sq_xy(pos, intended) > 0.0001f;
    if (blocked) m.next = original_next;
    m.avoid_time = blocked ? m.avoid_time + dt : 0;
    if (!flight && !freeplay_.trains.empty() && grid_.rail_gate_blocks(p.mover_class, pos) &&
        !grid_.rail_gate_blocks(p.mover_class, began) && waits_at_crossing(m, pos)) {
        m.next = original_next;
        m.speed = 0;
        return false;
    }
    const std::size_t seg = std::min<std::size_t>(m.next, r.size() - 1) - 1;
    if (r[seg].swim_route) {
        // The ground can be hundreds of units below the water. Never interpolate to the
        // riverbed on a leg that crosses the bank. Bare terrain maps may lack a liquid.
        const auto dest = r[seg + 1].position;
        const float fallback = water_at(dest) ? dest.z : began.z;
        pos.z = water_at(pos) ? water_height(pos.x, pos.y).value_or(fallback) : ground_height_near(pos);
    } else if (r[seg].ground) {
        pos.z = ground_height_near(pos);
    } else {
        const Vec3 a = r[seg].position, b = r[seg + 1].position;
        const float len = distance_xy(a, b);
        pos.z = len > 0 ? a.z + (b.z - a.z) * std::clamp(distance_xy(a, pos) / len, 0.0f, 1.0f) : b.z;
    }
    // A ridge can rise above the line between two distant path points.
    place(m, flight ? detail::flight_point(*this, pos) : pos);
    world_.set_rotation(m.slot, rotation_z(m.heading));
    world_.set_flags(m.slot, world_.flags(m.slot) | kUpright);
    if (m.next >= r.size()) {
        m.speed = 0;
        return true;
    }
    return false;
}

void Simulation::cross_house(Mover& m, Action& a) {
    const bool entering = a.type == Action::Type::EnterHouse;
    if (!entering) {
        if (!m.house) { // already outside: the rest of the order stands
            m.speed = 0;
            finish_action(m, false);
            return;
        }
        if (!a.other) {
            a.other = m.house;
        }
    }
    const ObjectId house = a.other;
    const auto fail = [&] {
        // The rest of the route assumes the person reached the opposite side.
        m.speed = 0;
        while (m.actions.size() > 1 && (m.actions[1].type == Action::Type::Move ||
               m.actions[1].type == Action::Type::EnterHouse || m.actions[1].type == Action::Type::LeaveHouse)) {
            remove_finished_action(m, 1, false);
        }
        finish_action(m, false);
    };
    if (!house || !world_.exists(house) || (entering && m.house) || (!entering && house != m.house)) return fail();
    const auto* u = unit(house);
    const auto* d = u ? u->entrance_door() : nullptr;
    const Vec3 here = world_.position(m.slot);
    const auto done = [&] {
        m.house = entering ? house : kNoObject;
        m.house_entry = entering ? HouseEntry::Door : HouseEntry::Assigned;
        const auto flags = world_.flags(m.slot);
        world_.set_flags(m.slot, entering ? flags | kInHouse : flags & ~kInHouse);
        finish_action(m, true);
    };
    // Getting out never strands anybody: where there is no walking through the door (no ground
    // entrance, put inside by a script far from it), they appear outside it at once.
    const auto leave_at_once = [&] {
        if (auto out = door_point(house, model::DoorUse::None, here, true)) {
            out->z = ground_height_near({out->x, out->y, here.z});
            world_.set_position(m.slot, *out);
        }
        done();
    };
    if (entering && in_basket(m)) {
        leave_basket(m);
        if (const auto inside = door_point(house, model::DoorUse::None, here, true, -60))
            world_.set_position(m.slot, *inside);
    } else if (!d) {
        return done(); // nothing to walk through (a plain house): only the membership changes
    } else {
        if (!u->has_ground_entrance()) return entering ? fail() : leave_at_once();
        const auto& doors = world_.house_state(house).doors;
        const auto it = doors.find(d->id);
        const bool locked = it != doors.end() && it->second.second;
        if (locked && entering) return fail(); // from inside, a locked door still lets people out
        const float gap = entering ? 60.0f : -60.0f;
        const auto start = house_door_point(house, d->id, gap);
        const auto end = house_door_point(house, d->id, -gap);
        if (!start || !end) return entering ? fail() : leave_at_once();
        if (!a.phase) {
            const float reach = (entering ? 50 : 100) + world_.radius_xy(m.slot);
            if (distance_xy(here, *start) > reach) return entering ? fail() : leave_at_once();
            // The exterior grid can mark the entire interior as a building obstacle.
            // Try nearby points on the same side, reserving each walker's destination.
            const Vec3 axis = *end - *start;
            const Vec3 side = Vec3{-axis.y, axis.x, 0} * (kPersonSpacing / std::max(1.0f, length_xy(axis)));
            const auto free = [&](Vec3 spot) {
                if (!entering) {
                    const auto cls = m.params.mover_class;
                    if (nav_mesh_.empty()) {
                        if (!grid_.empty() && !grid_.passable(cls, spot.x, spot.y)) return false;
                    } else if (nav_mesh_.speed(cls, spot.x, spot.y, *nav_scratch_, spot.z) <= 0) {
                        return false;
                    }
                }
                for (const Mover& o : world_.movers()) {
                    if (o.id == m.id || o.id == m.linked || o.vehicle ||
                        (world_.flags(o.slot) & (kHidden | kInVehicle | kCarried))) continue;
                    const bool crossing = !o.actions.empty() && o.actions.front().type == a.type &&
                                          o.actions.front().other == house && !o.route.empty();
                    if (!crossing && o.house != (entering ? house : kNoObject)) continue;
                    const Vec3 at = crossing ? o.route.back().position : world_.position(o.slot);
                    if (distance_xy(at, spot) < kPersonSpacing) return false;
                }
                return true;
            };
            const auto cross = [&](Vec3 spot) {
                if (!entering) spot.z = ground_height_near({spot.x, spot.y, here.z});
                m.route = {{here}, {spot}};
                m.next = 1;
                a.phase = 1;
                a.timer = 0.25f;
                if (!locked) set_house_door(house, d->id, true, false);
            };
            for (int shift : {0, 1, -1, 2, -2}) {
                const Vec3 spot = *end + side * static_cast<float>(shift);
                if (!free(spot)) continue;
                cross(spot);
                break;
            }
            if (!a.phase) {
                // Every spot is taken: wait for room, and rather stand close than drop the order.
                m.speed = 0;
                a.timer += dt_;
                if (a.timer < kDoorwayWait) return;
                cross(*end);
            }
        }
        a.timer -= dt_;
        if (a.timer > 0 || !walk(m, 1)) return;
        // A non-squad person does not keep the roof off, so update_roofs() will not close
        // the door it opened to cross; close it here unless a squad member is inside.
        if (!reveals_house(m) && !locked && it != doors.end() && it->second.first &&
            !world_.house_state(house).ceiling_hidden) {
            const bool revealed = std::ranges::any_of(world_.movers(), [&](const Mover& o) {
                return o.house == house && reveals_house(o);
            });
            if (!revealed) set_house_door(house, d->id, false, false);
        }
    }
    done();
}

} // namespace oe::sim
