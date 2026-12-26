// Pursuits (cmd::Pursue, docs/sim.md "Pursuits"). Pursuers drive the trail their quarry left, so
// several line up behind it, at a speed set by the gap. A chased getaway car runs and turns
// away from its hunters at junctions once it has no path left. It runs until it is stopped:
// boxed in by its pursuers, or unable to move for long; then its occupants flee on foot.
// OpenEmery's own design: every number here is a choice, not a measurement of the original.
#include "oe/model/vehicle_type.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"
#include "vehicle_geometry.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <string>

namespace oe::sim {

namespace {

constexpr float kTrailStep = 120;           // the quarry's trail has a point every so far
constexpr std::size_t kTrailPoints = 240;   // about 29,000 units of trail
constexpr float kTrailJoin = 350;           // a pursuer this near the trail drives it
constexpr float kStillSpeed = 40;           // a quarry slower than this stands
constexpr float kStillTime = 1;             // for this long: the chase is over ...
constexpr float kArriveReach = 600;         // ... once the pursuer is this close
constexpr float kQueueReach = 1500;         // or stands this close behind another one
constexpr float kFleeBoost = 1.2f;          // a chased getaway car's top speed
constexpr float kStallLimit = 6;            // hardly moving this long with a pursuer at it: caught
constexpr float kStuckLimit = 30;           // hardly moving this long, pursuers or not: it gives up
constexpr float kBailDelay = 6;             // seconds from standing to running
constexpr float kRunRange = 4000;           // how far the people run
constexpr float kBoxReach = 700;            // standing with a pursuer this close: caught
constexpr float kStopGap = 350;             // pursuers pull up this short of a stopped car
constexpr float kBumperGap = 40;            // between the bumpers of two stopped cars
constexpr float kBackOffSpeed = 180;        // out of a car they ended up inside
constexpr int kEvasionLegs = 6;             // junctions planned ahead while running away
constexpr float kEdgeMargin = 2500;         // a getaway does not run this close to the map's edge
constexpr std::int32_t kTrailReplan = 8;    // ticks between route updates on a trail
constexpr std::int32_t kRoadReplan = 20;    // and on the road network
constexpr float kTurnBackSpeed = 150;       // a getaway planned afresh turns back only below this

// Road nodes this close count as one junction when a getaway picks its way. Where map paths meet,
// the road graph holds join links a few dozen units long; at a crossing they can close a
// triangle, which the peeling below took for a circuit (a car "goes round" it by turning back
// the way it came), and a getaway picked its way through it (2026-12-21, KH).
constexpr float kKnot = 80;

// Junctions as knots of road nodes (`knot[node]`, members `nodes[first[k]] .. nodes[first[k+1]-1]`)
// and each node's escape rank. Peel dead ends in layers, over knots: streets remaining in the
// graph's 2-core allow indefinite travel without reversing. A car starting on a peeled branch
// reaches them by following increasing ranks. On a tree this favours longer branches while
// still allowing a turn round when there is no circuit.
void escape_topology(const RoadGraph& roads, const NavGrid& grid, std::vector<std::uint32_t>& rank,
                     std::vector<std::uint32_t>& knot, std::vector<std::uint32_t>& first,
                     std::vector<std::uint32_t>& members) {
    const auto& nodes = roads.nodes();
    const auto& edges = roads.edges();
    const auto count = static_cast<std::uint32_t>(nodes.size());

    // Knots: a short link joins its ends when one of them is a junction (so the bends of a
    // curving street, nodes of two links each, never chain up), and a link of no length always.
    std::vector<std::uint32_t> parent(count);
    std::iota(parent.begin(), parent.end(), 0u);
    const auto root = [&](std::uint32_t x) {
        while (parent[x] != x) {
            x = parent[x] = parent[parent[x]];
        }
        return x;
    };
    std::vector<std::uint32_t> links(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        for (const auto id : roads.edges_at(i)) {
            links[i] += edges[id].water ? 0 : 1;
        }
    }
    for (const auto& e : edges) {
        const float d = distance_xy(nodes[e.a], nodes[e.b]);
        if (!e.water && (d < 1 || (d < kKnot && std::max(links[e.a], links[e.b]) >= 3))) {
            parent[root(e.a)] = root(e.b);
        }
    }
    knot.assign(count, RoadGraph::kNone);
    std::uint32_t knots = 0;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto r = root(i);
        if (knot[r] == RoadGraph::kNone) {
            knot[r] = knots++;
        }
        knot[i] = knot[r];
    }
    first.assign(knots + 1, 0);
    for (std::uint32_t i = 0; i < count; ++i) {
        ++first[knot[i] + 1];
    }
    for (std::uint32_t k = 0; k < knots; ++k) {
        first[k + 1] += first[k];
    }
    members.assign(count, 0);
    std::vector<std::uint32_t> fill(first.begin(), first.end() - 1);
    for (std::uint32_t i = 0; i < count; ++i) {
        members[fill[knot[i]]++] = i;
    }

    const float span = grid.cell_size() * static_cast<float>(std::min(grid.width(), grid.height()));
    const float margin = std::min(kEdgeMargin, 0.1f * span);
    std::vector<std::uint32_t> krank(knots, RoadGraph::kNone);
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto p = nodes[i];
        if (grid.width() && (!grid.cell_at(p.x - margin, p.y - margin) ||
                             !grid.cell_at(p.x + margin, p.y + margin))) {
            krank[knot[i]] = 0;
        }
    }
    // Count distinct neighbouring knots, or two links between the same junctions masquerade as
    // a driveable circuit.
    std::vector<std::uint32_t> seen(knots, RoadGraph::kNone);
    const auto visit = [&](std::uint32_t k, auto fn) {
        for (std::uint32_t m = first[k]; m < first[k + 1]; ++m) {
            const auto node = members[m];
            for (const auto id : roads.edges_at(node)) {
                const auto& e = edges[id];
                const auto other = knot[e.a == node ? e.b : e.a];
                if (!e.water && other != k && krank[other] && seen[other] != k) {
                    seen[other] = k;
                    fn(other);
                }
            }
        }
    };
    std::vector<std::uint32_t> degree(knots);
    std::vector<std::uint32_t> leaves;
    for (std::uint32_t k = 0; k < knots; ++k) {
        visit(k, [&](std::uint32_t) { ++degree[k]; });
        if (krank[k] && degree[k] <= 1) {
            krank[k] = 1;
            leaves.push_back(k);
        }
    }
    std::fill(seen.begin(), seen.end(), RoadGraph::kNone);
    for (std::size_t i = 0; i < leaves.size(); ++i) {
        const auto k = leaves[i];
        visit(k, [&](std::uint32_t other) {
            if (krank[other] == RoadGraph::kNone && --degree[other] == 1) {
                krank[other] = krank[k] + 1;
                leaves.push_back(other);
            }
        });
    }
    rank.resize(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        rank[i] = krank[knot[i]];
    }
}


// Spikes in a road route: where map paths meet without sharing a node, the graph can hold two
// nodes a few units apart, and a route may run to one, back to the other and on (in KH a 12-unit
// stub off a street). Driven, that is a reversal: the lane curve folds back on itself and the
// steering aims somewhere beside the street. Points from `first` on, the last kept, are dropped
// where a leg is this short (`short_leg`) and the route turns back there, or where two points
// coincide; the last two are kept.
void drop_spikes(std::vector<Waypoint>& route, std::size_t first, float short_leg = 60) {
    constexpr float kReversal = 2.3f; // radians
    const std::size_t start = std::max<std::size_t>(first, 1);
    // The last two points stay: the next extension goes on from them (evade_at, evade_came).
    for (std::size_t i = start; i + 2 < route.size();) {
        if (route[i].gear != 0 || route[i - 1].gear != 0) {
            ++i; // a manoeuvre is driven exactly
            continue;
        }
        const Vec3 a = route[i - 1].position, b = route[i].position, c = route[i + 1].position;
        const float in = distance_xy(a, b), out = distance_xy(b, c);
        bool drop = in < 2;
        if (!drop && (in < short_leg || out < short_leg) && out >= 2) {
            const float turn =
                std::abs(wrap_angle(std::atan2(c.y - b.y, c.x - b.x) - std::atan2(b.y - a.y, b.x - a.x)));
            drop = turn > kReversal;
        }
        if (drop) {
            route.erase(route.begin() + static_cast<std::ptrdiff_t>(i));
            i = std::max(start, i - 1); // the point before may now turn back
        } else {
            ++i;
        }
    }
}

} // namespace

bool Simulation::is_roadblock(ObjectId id) const noexcept {
    return id && world_.exists(id) && std::find(roadblocks_.begin(), roadblocks_.end(), id) != roadblocks_.end();
}

bool Simulation::has_roadblock() const noexcept {
    return std::any_of(roadblocks_.begin(), roadblocks_.end(),
                       [&](ObjectId id) { return world_.exists(id); });
}

bool Simulation::hit_strip(const Mover& car) const {
    const auto pos = world_.position(car.slot);
    const auto body = mover_box(pos, car);
    return std::ranges::any_of(roadblocks_, [&](ObjectId strip) {
        const auto slot = world_.slot(strip);
        const auto at = world_.position(slot);
        if (std::abs(at.z - pos.z) > 60) return false;
        const float length = world_.radius_xy(slot);
        return overlaps(body, Obstacle{at.x, at.y, std::max(60.f, length), 10.f,
                                        heading_of(world_.rotation(slot)), at.z, at.z + 10, strip});
    });
}

void Simulation::update_pursuits() {
    std::erase_if(roadblocks_, [&](ObjectId id) { return !world_.exists(id); });
    // A free play route can cross an installed strip before anyone starts a pursuit.
    if (!roadblocks_.empty()) {
        for (const auto& [id, scene] : freeplay_.getaways) {
            auto* car = world_.mover(scene.car);
            if (car && !car->gave_up && !scene.on_foot && !scene.captured && hit_strip(*car))
                bail_out(*car);
        }
    }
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
        if (!t || !t->vehicle_like() || t->gave_up || world_.owner(t->slot) != kNoPlayer) {
            continue;
        }
        const bool has_gangster = std::any_of(t->passengers.begin(), t->passengers.end(), [&](ObjectId id) {
            const PersonState* p = persons_.find(id);
            return p && p->role == PersonRole::Gangster;
        });
        if (vehicle_type(quarry) != model::vehicle_type::kGangsterGetaway && !has_gangster) {
            continue;
        }
        const Vec3 pos = world_.position(t->slot);
        // Driving over an installed spikestrip / roadblock stops the getaway immediately.
        if (hit_strip(*t)) {
            stop_getaway(*t);
            t->bail_time = 0;
            bail_out(*t);
            continue;
        }
        // Boxed in: standing, blocked, with a pursuer at it.
        bool boxed = false;
        for (const ObjectId id : hunters_) {
            const Mover& h = *world_.mover(id);
            if (h.actions.front().other == quarry) {
                boxed = boxed || (distance_xy(world_.position(h.slot), pos) < kBoxReach &&
                                  std::abs(t->speed) < kStillSpeed && t->blocked_time > 2);
            }
        }
        t->chase_time += dt_;
        t->stall_time = std::abs(t->speed) < 100 ? t->stall_time + dt_ : 0;
        // It runs until it is stopped: boxed in for a while, or stuck for good. Then the escape
        // goes on on foot at once. (Until 2026-12-21 it also gave up by itself after two
        // minutes once pursuers had been close for a while: the car stopped in open road.)
        if ((boxed && t->stall_time > kStallLimit) || t->stall_time > kStuckLimit) {
            stop_getaway(*t);
            t->bail_time = 0;
            bail_out(*t);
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
            // Where the quarry backed up (out of a parking bay, a hedge), its trail doubles back:
            // a pursuer following that shunted to and fro there long after the quarry had gone.
            drop_spikes(m.route, 1, 400);
            a.tries = kTrailReplan;
            return;
        }
    }
    // A new road route every second must not make a stuck pursuer look as if it had just started.
    const float jam = m.jam_time, blocked = m.blocked_time, recovery = m.recovery_delay;
    plan_vehicle(m, pos, to);
    m.jam_time = jam;
    m.blocked_time = blocked;
    m.recovery_delay = recovery;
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
    const bool getaway = vehicle_type(a.other) == model::vehicle_type::kGangsterGetaway;
    const bool running =
        t && t->chasing && t != &m && !t->gave_up && getaway && world_.owner(t->slot) == kNoPlayer;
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
            if (collides(m, world_.position(m.slot), pos, m.heading)) {
                end(true);
                return;
            }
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
    // A manoeuvre out of where it got stuck (recover_vehicle) is driven to its end first, unless
    // the car it chases has gone far from where it leads: a pursuer that set off into a car park
    // after a getaway standing there went on shunting there long after the getaway had left.
    constexpr float kStaleManoeuvre = 800;
    // Its first few lengths are driven whatever the quarry does: dropped at once because the quarry
    // was far away already, they left the pursuer steering back into the wall it had just backed
    // away from, for the rest of the chase.
    constexpr float kFreed = 500;
    const bool manoeuvring = m.next > 0 && m.next < m.route.size() && m.route[m.next - 1].gear != 0 &&
                             (distance_xy(m.route.back().position, there) < kStaleManoeuvre ||
                              distance_xy(m.route.front().position, world_.position(m.slot)) < kFreed);
    if ((a.tries <= 0 && !manoeuvring) || m.next >= m.route.size()) {
        plan_chase(m, a, there);
    }
    // `tries` is a byte: decremented below 0 during a manoeuvre it wrapped to 255, and the
    // pursuer then went 12.75 s without a new route, driving on to where the quarry had been.
    if (a.tries > 0) {
        --a.tries;
    }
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
        p->hunted = true;
        p->flee_from = here;
        p->flee_range = span > 0 ? std::min(kRunRange, span * 0.4f) : kRunRange;
        p->flee_tries = 0;
        p->flee_retry = 0;
        p->resorting = false;
    }
}

// A way along the roads that leads away from the pursuers, with some chance in it.
// Extends the existing route smoothly when already driving on it; plans from scratch when
// starting or recovering from a stall.
void Simulation::plan_evasion(Mover& m) {
    const Vec3 pos = world_.position(m.slot);
    const auto& nodes = roads_.nodes();
    const auto& edges = roads_.edges();
    if (evasion_rank_.empty()) {
        escape_topology(roads_, grid_, evasion_rank_, evasion_knot_, evasion_knot_first_, evasion_knot_nodes_);
    }
    const auto knot = [&](std::uint32_t node) { return evasion_knot_[node]; };
    // The streets out of the junction `node` belongs to, except into the junction `skip`.
    const auto for_exits = [&](std::uint32_t node, std::uint32_t skip, auto fn) {
        const std::uint32_t k = knot(node);
        for (std::uint32_t i = evasion_knot_first_[k]; i < evasion_knot_first_[k + 1]; ++i) {
            const std::uint32_t n = evasion_knot_nodes_[i];
            for (const std::uint32_t e : roads_.edges_at(n)) {
                const std::uint32_t other = edges[e].a == n ? edges[e].b : edges[e].a;
                if (!edges[e].water && knot(other) != k && knot(other) != skip) {
                    fn(e, other);
                }
            }
        }
    };

    // Distance to the nearest pursuing hunter, or (during an unchased Escape) the nearest
    // player unit so the getaway flees away from arriving police cars too.
    std::vector<Vec3> threats;
    for (const ObjectId id : hunters_) {
        if (const Mover* h = world_.mover(id); h && !h->actions.empty() && h->actions.front().other == m.id) {
            threats.push_back(world_.position(h->slot));
        }
    }
    if (threats.empty()) {
        for (const Mover& o : world_.movers()) {
            if (o.id != m.id && o.vehicle_like() && is_player_unit(o.id) &&
                distance_sq_xy(pos, world_.position(o.slot)) < 6000.0f * 6000.0f) {
                threats.push_back(world_.position(o.slot));
            }
        }
    }
    const auto threat_distance = [&](Vec3 p) {
        float best = 6000.0f;
        for (const Vec3& th : threats) {
            best = std::min(best, distance_xy(th, p));
        }
        return best;
    };

    // Try to extend the current road route smoothly instead of wiping and re-snapping to
    // the nearest edge (which can jerk onto a side street mid-drive).
    std::uint32_t came = RoadGraph::kNone;
    std::uint32_t at = RoadGraph::kNone;
    Vec3 from = pos;
    bool extending = false;
    std::vector<std::uint32_t> visited;

    // Go on from where the route ends: the junction and the street it came by were kept when it
    // was planned. A route that was replaced (a manoeuvre out of a corner keeps the road route's
    // end) still ends there; anything else is planned afresh.
    if (m.route.size() >= 2 && m.next < m.route.size() && !m.dead_end && m.stall_time < 1.0f &&
        m.evade_at < nodes.size() && m.evade_came < edges.size() &&
        distance_sq_xy(m.route.back().position, nodes[m.evade_at]) < 1.0f) {
        at = m.evade_at;
        came = m.evade_came;
        from = m.route[m.route.size() - 2].position;
        extending = true;
    }

    PathPlan* plan = begin_plan(m, PathPlanner::Escape, pos, pos);
    const auto note = [&](std::string text) {
        if (plan) {
            plan->log.push_back(std::move(text));
        }
    };
    if (extending) {
        note("Goes on from the junction the route ended at.");
    } else if (m.route.size() >= 2) {
        note(m.stall_time >= 1.0f ? "Planned afresh: it has stood " + std::to_string(m.stall_time).substr(0, 3) + " s."
             : m.dead_end        ? "Planned afresh: the last route ran into a dead end."
                                 : "Planned afresh: the route did not end at its junction.");
    } else {
        note("Planned afresh: no route yet.");
    }

    if (extending) {
        // Trim already-passed waypoints while keeping the active segment so steering stays smooth.
        const std::size_t keep_from = m.next > 0 ? m.next - 1 : 0;
        if (keep_from > 0) {
            m.route.erase(m.route.begin(), m.route.begin() + static_cast<std::ptrdiff_t>(keep_from));
            m.next -= static_cast<std::uint32_t>(keep_from);
        }
        visited.push_back(knot(at));
    } else {
        m.route.clear();
        m.next = 1;
        m.dead_end = false;
        // The street it drives on, not a crossing one that happens to be a little nearer.
        const auto start = roads_.nearest(pos, false, 4000, m.heading);
        if (!start) {
            note("No street within 4000.");
            end_plan(plan, m, false, 0);
            return;
        }
        const Vec3 forward{std::cos(m.heading), std::sin(m.heading), 0};
        came = start->edge;
        const Vec3 to_a = nodes[edges[came].a] - pos, to_b = nodes[edges[came].b] - pos;
        const bool ahead_is_a = to_a.x * forward.x + to_a.y * forward.y > to_b.x * forward.x + to_b.y * forward.y;
        at = ahead_is_a ? edges[came].a : edges[came].b;
        const auto opposite = at == edges[came].a ? edges[came].b : edges[came].a;
        // Back the other way only from (nearly) a standstill: a car at speed that is planned
        // afresh (it slowed behind a pursuer, its route ran out) turned round on the spot.
        if (evasion_rank_[opposite] > evasion_rank_[at]) {
            if (std::abs(m.speed) < kTurnBackSpeed) {
                at = opposite;
                note("Turns back: the street behind leads further away.");
            } else {
                note("Keeps going: the street behind leads further away, but it is moving.");
            }
        }
        // On the street the route starts on its middle line, so the lane it keeps to runs along
        // the street (from the car's own place, off the middle, the lane would run slanted across
        // the road to the junction). A getaway can start in a parking bay: it joins the street
        // before turning towards the junction instead of cutting across the next parked cars.
        if (start->distance <= edges[came].half_width && distance_xy(start->point, nodes[at]) > 50) {
            m.route.push_back({start->point, edges[came].half_width, false});
            from = start->point;
        } else {
            m.route.push_back({pos, edges[came].half_width, false});
            if (distance_xy(start->point, nodes[at]) > 150) {
                m.route.push_back({start->point, edges[came].half_width, false});
                from = start->point;
            }
        }
        m.route.push_back({nodes[at], 0, false});
        visited.push_back(knot(at));
    }

    const auto in_visited = [&](std::uint32_t node) {
        return std::find(visited.begin(), visited.end(), knot(node)) != visited.end();
    };
    // Penalize road edges that cut across curbs, bushes, walls, or impassable terrain
    // (for example a short street-join link spanning a median or parking-lot hedge).
    const auto edge_obstacle_penalty = [&](Vec3 a, Vec3 b) {
        if (grid_.empty() && static_obstacles_.empty()) {
            return 0.0f;
        }
        const float len = distance_xy(a, b);
        if (len < 1.0f) {
            return 0.0f;
        }
        const float heading = std::atan2(b.y - a.y, b.x - a.x);
        const int steps = std::clamp(static_cast<int>(len / 120.0f), 2, 16);
        const float hl = std::max(m.params.length, 100.0f) * 0.5f;
        const float hw = std::max(m.params.width, 60.0f) * 0.5f;
        for (int i = 1; i < steps; ++i) {
            const Vec3 p = lerp(a, b, static_cast<float>(i) / static_cast<float>(steps));
            if (!grid_.empty() && !grid_.passable(m.params.mover_class, p.x, p.y)) {
                return 5000.0f;
            }
            if (!static_obstacles_.empty()) {
                Obstacle box;
                box.x = p.x;
                box.y = p.y;
                box.heading = heading;
                box.half_length = hl;
                box.half_width = hw;
                const float gz = ground_height(p.x, p.y);
                box.z_min = gz + 30.0f;
                box.z_max = gz + 150.0f;
                if (static_obstacles_.blocked(box)) {
                    return 5000.0f;
                }
            }
        }
        return 0.0f;
    };

    for (int leg = 0; leg < kEvasionLegs; ++leg) {
        const Vec3 along = nodes[at] - from;
        const float along_len = std::max(1.0f, std::hypot(along.x, along.y));
        const std::uint32_t arrived_by = came;
        const auto previous = edges[came].a == at ? edges[came].b : edges[came].a;
        std::uint32_t best = RoadGraph::kNone, best_node = at;
        std::uint32_t best_rank = 0;
        float best_score = -1e30f;
        // The streets out of this junction, the links inside it left out, so a knot of nodes
        // is crossed in one step and the way back out of it is never a choice.
        for_exits(at, knot(previous), [&](std::uint32_t e, std::uint32_t other) {
            if (!evasion_rank_[other] || evasion_rank_[other] < best_rank) {
                return;
            }
            const Vec3 out = nodes[other] - nodes[at];
            const float out_len = std::max(1.0f, std::hypot(out.x, out.y));
            const float straight = (along.x * out.x + along.y * out.y) / (along_len * out_len);
            const float block_penalty = street_block_penalty(nodes[at], nodes[other], edges[e].half_width, m.id) +
                                        edge_obstacle_penalty(nodes[at], nodes[other]);
            const float hairpin_penalty = straight < -0.25f ? 1500.0f : 0.0f;
            const float loop_penalty = in_visited(other) ? 2000.0f : 0.0f;

            // 2-ply lookahead: prefer streets whose continuation stays open and away from threats.
            float lookahead = -1200.0f;
            for_exits(other, knot(at), [&](std::uint32_t ne, std::uint32_t next_node) {
                if (!evasion_rank_[next_node]) {
                    return;
                }
                const Vec3 nout = nodes[next_node] - nodes[other];
                const float nout_len = std::max(1.0f, std::hypot(nout.x, nout.y));
                const float nstraight = (out.x * nout.x + out.y * nout.y) / (out_len * nout_len);
                const float nblock = street_block_penalty(nodes[other], nodes[next_node], edges[ne].half_width, m.id) +
                                     edge_obstacle_penalty(nodes[other], nodes[next_node]);
                const float nscore = threat_distance(nodes[next_node]) + nstraight * 250.0f - nblock -
                                     (nstraight < -0.25f ? 800.0f : 0.0f);
                lookahead = std::max(lookahead, nscore * 0.45f);
            });

            const float score = threat_distance(nodes[other]) + straight * 450.0f + random01() * 600.0f -
                                block_penalty - hairpin_penalty - loop_penalty + lookahead;
            if (evasion_rank_[other] > best_rank || score > best_score) {
                best_rank = evasion_rank_[other];
                best_score = score;
                best = e;
                best_node = other;
            }
        });
        if (best == RoadGraph::kNone) {
            // A dead end: it turns round (into its pursuers, which may box it in).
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
            visited.push_back(knot(best_node));
        }
        at = best_node;
    }
    drop_spikes(m.route, std::max<std::size_t>(m.next, 1));
    m.evade_at = at;
    m.evade_came = came;
    if (plan) {
        plan->target = m.route.empty() ? pos : m.route.back().position;
    }
    end_plan(plan, m, m.route.size() >= 2, 0);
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
        // Track stalls even before a pursuer locks on, so recovery still triggers.
        m.stall_time = (!m.planning && std::abs(m.speed) < 100) ? m.stall_time + dt_ : 0;
    }
    if ((!hunted && a.value <= 0) || m.gave_up) {
        m.route.clear();
        m.next = 0;
        m.speed = 0;
        finish_action(m, true);
        return;
    }
    if (m.route.size() < 2 || (!m.dead_end && m.next + 2 >= m.route.size())) {
        const bool was_empty = m.route.size() < 2;
        plan_evasion(m);
        if (was_empty && m.route.size() >= 2 && m.recovery_delay <= 0) {
            // Hemmed in where it stands (a parking bay, a fence under its nose): a manoeuvre out,
            // searched before the bumper touches. Only the first car length or so counts: what
            // stands further along is the lane planner's to drive round. Sweeping all the way to
            // the first route point handed a getaway's whole departure to the coarse manoeuvre
            // search, which drove it off in 22.5-degree zigzags, nose into the kerb.
            const auto view = plan_view(m);
            const Vec3 first = m.route[1].position;
            const float to_first = distance_xy(view.here, first);
            const float reach = std::min(to_first, std::max(m.params.length * 1.5f, 300.0f));
            const Vec3 near = to_first > 1 ? lerp(view.here, first, reach / to_first) : first;
            if (!sweep_free(m, view.here, near, view.vehicles, view.touched)) {
                recover_vehicle(m);
            }
        }
    }
    if (m.stall_time > 2 && m.route.size() >= 2 && m.recovery_delay <= 0) {
        // Steering attempts can reset the ordinary jam timer without moving the car.
        // Measure the stall from actual speed, including failed attempts to reverse.
        if (!recover_vehicle(m)) {
            m.route.clear();
            plan_evasion(m);
            m.recovery_delay = 2;
        }
    }
    if (m.route.size() >= 2 && drive(m) && m.dead_end) {
        stop_getaway(m);
    }
}

} // namespace oe::sim
