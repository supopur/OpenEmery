// Pursuits (cmd::Pursue, docs/sim.md "Pursuits"). Pursuers drive the trail their quarry left, so
// several line up behind it, at a speed set by the gap. A chased getaway car runs and turns
// away from its hunters at junctions once it has no path left. When boxed in early, its
// occupants flee immediately. Ordinary pressure can end the chase after two minutes.
// OpenEmery's own design: every number here is a choice, not a measurement of the original.
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cmath>

namespace oe::sim {

namespace {

constexpr std::int32_t kGetawayType = 28;   // VT_GANGSTER_GETAWAY
constexpr float kTrailStep = 120;           // the quarry's trail has a point every so far
constexpr std::size_t kTrailPoints = 240;   // about 29,000 units of trail
constexpr float kTrailJoin = 350;           // a pursuer this near the trail drives it
constexpr float kStillSpeed = 40;           // a quarry slower than this stands
constexpr float kStillTime = 1;             // for this long: the chase is over ...
constexpr float kArriveReach = 600;         // ... once the pursuer is this close
constexpr float kQueueReach = 1500;         // or stands this close behind another one
constexpr float kFleeBoost = 1.2f;          // a chased getaway car's top speed
constexpr float kMinChase = 120;            // minimum before ordinary surrender
constexpr float kPressureReach = 600;       // pursuers this close wear the driver down
constexpr float kPressureLimit = 25;        // pursuer-seconds until it loses it
constexpr float kStallLimit = 6;            // hardly moving this long: crashed
constexpr float kBailDelay = 6;             // seconds from standing to running
constexpr float kRunRange = 4000;           // how far the people run
constexpr float kShakenReach = 1800;        // nobody this close: the driver recovers
constexpr float kBoxReach = 700;            // standing with a pursuer this close: caught
constexpr float kStopGap = 350;             // pursuers pull up this short of a stopped car
constexpr float kBumperGap = 40;            // between the bumpers of two stopped cars
constexpr float kBackOffSpeed = 180;        // out of a car they ended up inside
constexpr int kEvasionLegs = 6;             // junctions planned ahead while running away
constexpr float kEdgeMargin = 2500;         // a getaway does not run this close to the map's edge
constexpr std::int32_t kTrailReplan = 8;    // ticks between route updates on a trail
constexpr std::int32_t kRoadReplan = 20;    // and on the road network

// Peel dead ends in layers. Streets remaining in the graph's 2-core allow
// indefinite travel without reversing. A car starting on a peeled branch
// reaches them by following increasing ranks. On a tree this favours longer
// branches while still allowing a turn round when there is no circuit.
std::vector<std::uint32_t> escape_ranks(const RoadGraph& roads, const NavGrid& grid) {
    const auto& nodes = roads.nodes();
    const float span = grid.cell_size() * static_cast<float>(std::min(grid.width(), grid.height()));
    const float margin = std::min(kEdgeMargin, 0.1f * span);
    std::vector<std::uint32_t> rank(nodes.size(), RoadGraph::kNone);
    std::vector<std::uint32_t> degree(nodes.size());
    std::vector<std::uint32_t> leaves;
    for (std::uint32_t i = 0; i < nodes.size(); ++i) {
        const auto p = nodes[i];
        if (grid.width() && (!grid.cell_at(p.x - margin, p.y - margin) ||
                             !grid.cell_at(p.x + margin, p.y + margin))) {
            rank[i] = 0;
        }
    }
    // Two street ends can each link to the other. Count distinct neighbours,
    // or the two zero-length links masquerade as a driveable circuit.
    std::vector<std::uint32_t> seen(nodes.size(), RoadGraph::kNone);
    const auto visit = [&](std::uint32_t node, auto fn) {
        for (const auto id : roads.edges_at(node)) {
            const auto& e = roads.edges()[id];
            const auto other = e.a == node ? e.b : e.a;
            if (!e.water && rank[other] && seen[other] != node) {
                seen[other] = node;
                fn(other);
            }
        }
    };
    for (std::uint32_t i = 0; i < nodes.size(); ++i) {
        visit(i, [&](std::uint32_t) { ++degree[i]; });
        if (rank[i] && degree[i] <= 1) {
            rank[i] = 1;
            leaves.push_back(i);
        }
    }
    std::fill(seen.begin(), seen.end(), RoadGraph::kNone);
    for (std::size_t i = 0; i < leaves.size(); ++i) {
        const auto node = leaves[i];
        visit(node, [&](std::uint32_t other) {
            if (rank[other] == RoadGraph::kNone && --degree[other] == 1) {
                rank[other] = rank[node] + 1;
                leaves.push_back(other);
            }
        });
    }
    return rank;
}

} // namespace

void Simulation::update_pursuits() {
    auto& movers = world_.movers();
    for (Mover& m : movers) {
        if (m.bail_time > 0) {
            m.bail_time -= dt_;
            if (m.bail_time <= 0) {
                bail_out(m);
            }
        }
    }
    hunters_.clear();
    for (Mover& m : movers) {
        m.chasing = false;
        if (!m.actions.empty() && m.actions.front().type == Action::Type::Pursue) {
            hunters_.push_back(m.id);
        }
    }
    if (hunters_.empty()) {
        trails_.clear();
        return;
    }
    std::vector<ObjectId> quarries;
    for (const ObjectId id : hunters_) {
        Mover& m = *world_.mover(id);
        const ObjectId quarry = m.actions.front().other;
        const std::uint32_t ts = world_.slot(quarry);
        m.chasing = true;
        if (m.response == Response::None) {
            m.response = Response::LightsAndSiren;
        }
        if (ts == World::kNoSlot) {
            continue;
        }
        const Vec3 there = world_.position(ts);
        // Faster the farther behind, so a pursuit closes up.
        const float behind = distance_xy(world_.position(m.slot), there);
        m.boost = behind > 1500 ? 1.45f : behind > 600 ? 1.3f : 1.15f;
        if (std::find(quarries.begin(), quarries.end(), quarry) != quarries.end()) {
            continue;
        }
        quarries.push_back(quarry);
        if (const Mover* t = world_.mover(quarry); t && t->vehicle_like()) {
            std::vector<Vec3>& trail = trails_[quarry.value];
            if (trail.empty() || distance_xy(trail.back(), there) > kTrailStep) {
                if (trail.size() >= kTrailPoints) {
                    trail.erase(trail.begin(), trail.begin() + kTrailPoints / 4);
                }
                trail.push_back(there);
            }
        }
    }
    std::erase_if(trails_, [&](const auto& entry) {
        return std::none_of(quarries.begin(), quarries.end(),
                            [&](ObjectId q) { return q.value == entry.first; });
    });

    // The getaway cars being chased.
    for (const ObjectId quarry : quarries) {
        Mover* t = world_.mover(quarry);
        if (!t || !t->vehicle_like() || t->gave_up || world_.owner(t->slot) != kNoPlayer ||
            vehicle_type(quarry) != kGetawayType) {
            continue;
        }
        const Vec3 pos = world_.position(t->slot);
        int close = 0;
        bool near = false, boxed = false;
        for (const ObjectId id : hunters_) {
            const Mover& h = *world_.mover(id);
            if (h.actions.front().other != quarry) {
                continue;
            }
            const Vec3 rel = world_.position(h.slot) - pos;
            const float d = std::hypot(rel.x, rel.y);
            close += d < kPressureReach ? 1 : 0;
            near = near || d < kShakenReach;
            boxed = boxed || (d < kBoxReach && std::abs(t->speed) < kStillSpeed && t->blocked_time > 2);
        }
        if (close > 0) {
            t->pressure += static_cast<float>(std::min(close, 2)) * dt_;
        } else if (!near) {
            t->pressure = std::max(0.0f, t->pressure - dt_);
        }
        t->chase_time += dt_;
        t->stall_time = std::abs(t->speed) < 100 ? t->stall_time + dt_ : 0;
        if (t->chase_time < kMinChase && boxed && t->stall_time > kStallLimit) {
            // The car is pinned. Continue the escape on foot without the usual delay.
            stop_getaway(*t);
            t->bail_time = 0;
            bail_out(*t);
            continue;
        }
        if (t->chase_time >= kMinChase &&
            (t->pressure >= kPressureLimit || boxed || t->stall_time > kStallLimit)) {
            stop_getaway(*t);
            continue;
        }
        t->chasing = true;
        t->boost = kFleeBoost;
        if (t->actions.empty()) {
            Action run;
            run.type = Action::Type::Evade;
            push_action(quarry, run, ActionInsert::NewList);
        }
    }
}

// The quarry's trail from where the pursuer joins it, else the roads to where the quarry is.
void Simulation::plan_chase(Mover& m, Action& a, Vec3 to) {
    const Vec3 pos = world_.position(m.slot);
    if (const auto it = trails_.find(a.other.value); it != trails_.end() && it->second.size() > 1) {
        const std::vector<Vec3>& trail = it->second;
        // The latest pass near it: a quarry that came back is followed back, not round again.
        std::size_t join = trail.size();
        for (std::size_t i = trail.size(); i-- > 0;) {
            if (distance_sq_xy(pos, trail[i]) < kTrailJoin * kTrailJoin) {
                join = i;
                break;
            }
        }
        if (join < trail.size()) {
            m.route.clear();
            m.next = 1;
            m.route.push_back({pos, 0, false});
            for (std::size_t i = join + 1; i < trail.size(); ++i) {
                m.route.push_back({trail[i], 0, false});
            }
            m.route.push_back({to, 0, false});
            a.tries = kTrailReplan;
            return;
        }
    }
    plan_vehicle(m, pos, to);
    a.tries = kRoadReplan;
}

void Simulation::pursue_step(Mover& m, Action& a) {
    const std::uint32_t ts = world_.slot(a.other);
    const auto end = [&](bool done) {
        m.route.clear();
        m.next = 0;
        m.speed = 0;
        finish_action(m, done);
    };
    if (ts == World::kNoSlot || (world_.flags(ts) & kHidden)) {
        end(false);
        return;
    }
    const Mover* t = world_.mover(a.other);
    const Vec3 there = world_.position(ts);
    const float moved = distance_xy(there, a.target);
    a.target = there;
    a.value = moved < kStillSpeed * dt_ ? a.value + dt_ : 0;
    const bool running = t && t->chasing && t != &m && !t->gave_up &&
                         vehicle_type(a.other) == kGetawayType && world_.owner(t->slot) == kNoPlayer;
    const bool still = (t && t->gave_up) ||
                       (!running && a.value > kStillTime && (!t || std::abs(t->speed) < kStillSpeed));
    const float behind = distance_xy(world_.position(m.slot), there);
    if (still && behind < kStopGap) { // short of it, not into it
        // It can stop where a pursuer already is (it squeezed past, or turned round): back out.
        if (t && t->vehicle_like() && behind < (m.params.length + t->params.length) * 0.5f + kBumperGap) {
            const Vec3 fwd{std::cos(m.heading), std::sin(m.heading), 0};
            Vec3 pos = world_.position(m.slot);
            const float ahead = (there.x - pos.x) * fwd.x + (there.y - pos.y) * fwd.y;
            m.speed = ahead >= 0 ? -kBackOffSpeed : kBackOffSpeed;
            pos = pos + fwd * (m.speed * dt_);
            pos.z = ground_height(pos.x, pos.y);
            place(m, pos);
            return;
        }
        m.speed = 0;
        end(true);
        return;
    }
    if (still && (behind < kArriveReach || (behind < kQueueReach && m.blocked_time > 1))) {
        m.boost = 0; // brake
        if (std::abs(m.speed) < kStillSpeed || m.blocked_time > 1) {
            end(true);
            return;
        }
    }
    if (a.tries <= 0 || m.next >= m.route.size()) {
        plan_chase(m, a, there);
    }
    --a.tries;
    drive(m);
}

void Simulation::stop_getaway(Mover& m) {
    m.gave_up = true;
    m.chasing = false;
    m.boost = 1.0f;
    m.actions.clear();
    m.route.clear();
    m.next = 0;
    m.speed = 0;
    m.slide = 0;
    m.planning = 0;
    m.reverse_time = 0;
    m.backing = false;
    m.jam_time = 0;
    m.bail_time = kBailDelay;
}

// Everyone inside gets out and runs from where the car stands.
void Simulation::bail_out(Mover& m) {
    m.gave_up = true;
    m.chasing = false;
    m.boost = 1.0f;
    m.actions.clear();
    m.route.clear();
    m.next = 0;
    m.speed = 0;
    m.slide = 0;
    m.planning = 0;
    m.reverse_time = 0;
    m.backing = false;
    m.jam_time = 0;
    std::vector<ObjectId> inside = m.passengers;
    inside.insert(inside.end(), m.transports.begin(), m.transports.end());
    const Vec3 here = world_.position(m.slot);
    // A 4000-unit destination may be outside every edge of a small map.
    const float span = grid_.cell_size() * static_cast<float>(std::min(grid_.width(), grid_.height()));
    for (const ObjectId id : inside) {
        PersonState* p = persons_.find(id);
        if (!world_.mover(id) || !p || p->dead || p->injured) {
            continue;
        }
        Action leave;
        leave.type = Action::Type::LeaveVehicle;
        push_action(id, leave, ActionInsert::NewList);
        p->fleeing = true;
        p->flee_from = here;
        p->flee_range = span > 0 ? std::min(kRunRange, span * 0.4f) : kRunRange;
        p->flee_tries = 0;
        p->flee_retry = 0;
        p->resorting = false;
    }
}

// A way along the roads that leads away from the pursuers, with some chance in it.
void Simulation::plan_evasion(Mover& m) {
    const Vec3 pos = world_.position(m.slot);
    m.route.clear();
    m.next = 1;
    m.dead_end = false;
    const auto start = roads_.nearest(pos, false, 4000);
    if (!start) {
        return;
    }
    const auto& nodes = roads_.nodes();
    const auto& edges = roads_.edges();
    const auto hunter_distance = [&](Vec3 p) {
        float best = 1e9f;
        for (const ObjectId id : hunters_) {
            if (const Mover* h = world_.mover(id); h && !h->actions.empty() && h->actions.front().other == m.id) {
                best = std::min(best, distance_xy(world_.position(h->slot), p));
            }
        }
        return std::min(best, 6000.0f);
    };
    if (evasion_rank_.empty()) {
        evasion_rank_ = escape_ranks(roads_, grid_);
    }
    const Vec3 forward{std::cos(m.heading), std::sin(m.heading), 0};
    std::uint32_t came = start->edge;
    const Vec3 to_a = nodes[edges[came].a] - pos, to_b = nodes[edges[came].b] - pos;
    const bool ahead_is_a = to_a.x * forward.x + to_a.y * forward.y > to_b.x * forward.x + to_b.y * forward.y;
    std::uint32_t at = ahead_is_a ? edges[came].a : edges[came].b;
    const auto opposite = at == edges[came].a ? edges[came].b : edges[came].a;
    if (evasion_rank_[opposite] > evasion_rank_[at]) {
        at = opposite;
    }
    Vec3 from = pos;
    m.route.push_back({pos, edges[came].half_width, false});
    // A getaway can start in a parking bay. Join the street before turning
    // towards the junction instead of cutting across the next parked cars.
    if (start->distance > edges[came].half_width && distance_xy(start->point, nodes[at]) > 150) {
        m.route.push_back({start->point, edges[came].half_width, false});
        from = start->point;
    }
    m.route.push_back({nodes[at], 0, false});
    for (int leg = 0; leg < kEvasionLegs; ++leg) {
        const Vec3 along = nodes[at] - from;
        const float along_len = std::max(1.0f, std::hypot(along.x, along.y));
        const std::uint32_t arrived_by = came;
        const auto previous = edges[came].a == at ? edges[came].b : edges[came].a;
        std::uint32_t best = RoadGraph::kNone, best_node = at;
        std::uint32_t best_rank = 0;
        float best_score = -1e30f;
        for (const std::uint32_t e : roads_.edges_at(at)) {
            const std::uint32_t other = edges[e].a == at ? edges[e].b : edges[e].a;
            if (other == previous || edges[e].water || !evasion_rank_[other] ||
                evasion_rank_[other] < best_rank) {
                continue;
            }
            const Vec3 out = nodes[other] - nodes[at];
            const float out_len = std::max(1.0f, std::hypot(out.x, out.y));
            const float straight = (along.x * out.x + along.y * out.y) / (along_len * out_len);
            const float block_penalty = street_block_penalty(nodes[at], nodes[other], edges[e].half_width, m.id);
            const float score = hunter_distance(nodes[other]) + straight * 400 + random01() * 800 - block_penalty;
            if (evasion_rank_[other] > best_rank || score > best_score) {
                best_rank = evasion_rank_[other];
                best_score = score;
                best = e;
                best_node = other;
            }
        }
        if (best == RoadGraph::kNone) {
            if (m.chase_time >= kMinChase) {
                m.dead_end = true; // nowhere left to go
                break;
            }
            // Too soon to be caught: it turns round.
            best = arrived_by;
            best_node = edges[best].a == at ? edges[best].b : edges[best].a;
            if (!evasion_rank_[best_node]) {
                break;
            }
        }
        m.route.back().half_width = edges[best].half_width;
        came = best;
        if (distance_sq_xy(nodes[at], nodes[best_node]) > 0) {
            from = nodes[at];
            m.route.push_back({nodes[best_node], 0, false});
        }
        at = best_node;
    }
}

void Simulation::evade_step(Mover& m, Action& a) {
    const bool hunted = std::any_of(hunters_.begin(), hunters_.end(), [&](ObjectId id) {
        const Mover* h = world_.mover(id);
        return h && !h->actions.empty() && h->actions.front().other == m.id;
    });
    if (!hunted && a.value > 0) { // a script's Escape: off it goes before anyone follows
        a.value -= dt_;
        m.chasing = true;
        m.boost = kFleeBoost;
    }
    if ((!hunted && a.value <= 0) || m.gave_up) {
        m.route.clear();
        m.next = 0;
        m.speed = 0;
        finish_action(m, true);
        return;
    }
    if (m.route.size() < 2 || (!m.dead_end && m.next + 1 >= m.route.size())) {
        const bool departing = m.route.empty() && std::abs(m.speed) < kStillSpeed;
        plan_evasion(m);
        if (departing && m.route.size() >= 2) {
            // Search while there is still room to steer, before the bumper
            // touches the obstacle. A clear departure needs no manoeuvre.
            const auto view = plan_view(m);
            if (!sweep_free(m, view.here, m.route[1].position, view.vehicles, view.touched)) {
                recover_vehicle(m);
            }
        }
    }
    if (m.stall_time > 2 && m.route.size() >= 2 && m.recovery_delay <= 0) {
        // Steering attempts can reset the ordinary jam timer without moving the car.
        // Measure the stall from actual speed, including failed attempts to reverse.
        if (!recover_vehicle(m)) {
            plan_evasion(m);
            m.recovery_delay = 2;
        }
    }
    if (m.route.size() >= 2 && drive(m) && m.dead_end) {
        stop_getaway(m);
    }
}

} // namespace oe::sim
