// Road closures that mods make (docs/sim.md "Closures and signals"). A closure is a set of
// road graph edges closed to traffic, to the players' units or to both. Route searches skip
// them, and a finished route that would still drive along one is refused. All of it costs
// nothing while nothing is closed.
#include "oe/sim/simulation.hpp"

#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cmath>

namespace oe::sim {
namespace {

constexpr float kClosureSnap = 1000;  // from a point given for a closure to its road
constexpr float kLane = 0.6f;         // of a half width from the centre line: driving along the road
constexpr float kAlong = 0.7f;        // cosine: along the road, not across it
constexpr float kSampleReach = 600;   // no road is wider
constexpr float kSample = 60;         // between the points of a leg that are looked at

bool finite(Vec3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

float distance_to_segment(Vec3 p, Vec3 a, Vec3 b) {
    const float dx = b.x - a.x, dy = b.y - a.y, length = dx * dx + dy * dy;
    const float t = length > 0 ? std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / length, 0.0f, 1.0f) : 0.0f;
    return distance_xy(p, lerp(a, b, t));
}

} // namespace

bool Simulation::close_road(const cmd::CloseRoad& c) {
    constexpr std::uint8_t kEveryone = kRoadTraffic | kRoadUnits;
    if (c.closure <= last_closure_ || closures_.size() >= kMaxRoadClosures || c.who == 0 || c.who > kEveryone ||
        !finite(c.from) || !finite(c.to) || !std::isfinite(c.radius) || c.radius < 0 ||
        c.radius > kMaxClosureRadius) {
        return false;
    }
    RoadClosure closure{c.closure, c.who, {}};
    const auto& edges = roads_.edges();
    const auto& nodes = roads_.nodes();
    if (c.radius > 0) {
        for (std::uint32_t i = 0; i < edges.size(); ++i) {
            if (!edges[i].water && distance_to_segment(c.from, nodes[edges[i].a], nodes[edges[i].b]) <= c.radius) {
                closure.edges.push_back(i);
            }
        }
    } else {
        const auto a = roads_.nearest(c.from, false, kClosureSnap);
        const auto b = roads_.nearest(c.to, false, kClosureSnap);
        if (!a || !b) {
            return false;
        }
        if (a->edge == b->edge) {
            closure.edges.push_back(a->edge);
        } else if (roads_.find_route(*a, *b, road_search_.scratch, road_search_.points)) {
            const auto& points = road_search_.points;
            for (std::size_t i = 0; i + 1 < points.size(); ++i) {
                if (distance_xy(points[i].position, points[i + 1].position) < 1) {
                    continue;
                }
                const Vec3 middle = lerp(points[i].position, points[i + 1].position, 0.5f);
                if (const auto at = roads_.nearest(middle, false, 10)) {
                    closure.edges.push_back(at->edge);
                }
            }
        }
    }
    if (closure.edges.empty()) {
        return false;
    }
    std::sort(closure.edges.begin(), closure.edges.end());
    closure.edges.erase(std::unique(closure.edges.begin(), closure.edges.end()), closure.edges.end());
    wait_for_routes(); // searches on the worker read the closures
    last_closure_ = c.closure;
    closures_.push_back(std::move(closure));
    rebuild_shut();
    closures_changed_ = true;
    return true;
}

bool Simulation::open_road(std::int32_t closure) {
    const auto it = std::ranges::find(closures_, closure, &RoadClosure::id);
    if (it == closures_.end()) {
        return false;
    }
    wait_for_routes();
    closures_.erase(it);
    rebuild_shut();
    return true;
}

void Simulation::rebuild_shut() {
    shut_.clear();
    shut_who_ = 0;
    route_cache_.clear();
    if (closures_.empty()) {
        return;
    }
    shut_.assign(roads_.edges().size(), 0);
    for (const RoadClosure& closure : closures_) {
        shut_who_ |= closure.who;
        for (const std::uint32_t edge : closure.edges) {
            shut_[edge] |= closure.who;
        }
    }
}

std::uint8_t Simulation::road_user(const Mover& m) const {
    const MoverClass cls = m.params.mover_class;
    // A chase and a car on the run go where they go.
    if (!m.id || m.chasing || cls == MoverClass::Boat || cls == MoverClass::Ship || cls == MoverClass::Airplane) {
        return 0;
    }
    return is_player_unit(m.id) ? kRoadUnits : kRoadTraffic;
}

bool Simulation::road_closed(Vec3 point) const {
    if (shut_.empty() || !finite(point)) {
        return false;
    }
    const auto at = roads_.nearest(point, false, kClosureSnap);
    return at && shut_[at->edge] != 0 && at->distance <= std::max(roads_.edges()[at->edge].half_width, 100.0f);
}

bool Simulation::on_closed_road(Vec3 p, const std::vector<std::uint8_t>& shut, std::uint8_t who,
                                const Vec3* direction) const {
    // Only the nearest road counts: an open road beside a closed one stays open.
    const auto at = roads_.nearest(p, false, kSampleReach);
    if (!at || !(shut[at->edge] & who)) {
        return false;
    }
    const RoadEdge& e = roads_.edges()[at->edge];
    if (at->distance > e.half_width * kLane) {
        return false;
    }
    // In the middle of a junction the closed road is only touched.
    const float margin = std::min(e.half_width, e.length * 0.4f);
    if ((roads_.edges_at(e.a).size() >= 3 && at->t * e.length < margin) ||
        (roads_.edges_at(e.b).size() >= 3 && (1 - at->t) * e.length < margin)) {
        return false;
    }
    if (direction) {
        const Vec3 along = roads_.nodes()[e.b] - roads_.nodes()[e.a];
        const float length = std::max(1.0f, std::hypot(along.x, along.y));
        return std::abs(along.x * direction->x + along.y * direction->y) / length >= kAlong;
    }
    return true;
}

const std::vector<std::uint8_t>* Simulation::closures_for(std::uint8_t who, Vec3 from,
                                                          std::vector<std::uint8_t>& scratch) const {
    if (!(shut_who_ & who)) {
        return nullptr;
    }
    if (!on_closed_road(from, shut_, who)) {
        return &shut_;
    }
    scratch = shut_;
    const auto at = roads_.nearest(from, false, kSampleReach);
    std::vector<std::uint32_t> open{at->edge};
    const auto keep = static_cast<std::uint8_t>(~who);
    scratch[at->edge] &= keep;
    while (!open.empty()) {
        const RoadEdge& e = roads_.edges()[open.back()];
        open.pop_back();
        for (const std::uint32_t node : {e.a, e.b}) {
            for (const std::uint32_t next : roads_.edges_at(node)) {
                if (scratch[next] & who) {
                    scratch[next] &= keep;
                    open.push_back(next);
                }
            }
        }
    }
    return &scratch;
}

bool Simulation::drives_closed(Vec3 a, Vec3 b, const std::vector<std::uint8_t>& shut, std::uint8_t who) const {
    const float length = distance_xy(a, b);
    if (!(length >= 1)) {
        return false;
    }
    const Vec3 direction{(b.x - a.x) / length, (b.y - a.y) / length, 0};
    const int steps = static_cast<int>(std::min(4096.0f, std::ceil(length / kSample)));
    for (int i = 1; i <= steps; ++i) {
        if (on_closed_road(lerp(a, b, static_cast<float>(i) / static_cast<float>(steps)), shut, who, &direction)) {
            return true;
        }
    }
    return false;
}

bool Simulation::route_closed(const std::vector<Waypoint>& route, std::size_t next, Vec3 from,
                              const std::vector<std::uint8_t>& shut, std::uint8_t who) const {
    for (std::size_t i = next; i < route.size(); ++i) {
        if (drives_closed(from, route[i].position, shut, who)) {
            return true;
        }
        from = route[i].position;
    }
    return false;
}

bool Simulation::search_vehicle(Mover& m, Vec3 from, Vec3 target, bool direct_ok, PathPlan* plan,
                                const PlanView& view, RoadSearch& search, bool not_ahead) const {
    if (!search_open_vehicle(m, from, target, direct_ok, plan, view, search, not_ahead)) {
        return false;
    }
    // Off the road, round an obstacle or joining ahead, a route can still end up along a
    // closed road.
    std::vector<std::uint8_t> scratch;
    const auto* shut = closures_for(view.road_user, from, scratch);
    if (shut && route_closed(m.route, 0, from, *shut, view.road_user)) {
        m.route.clear();
        if (plan) {
            plan->log.push_back("The only way there is along a closed road: does not go.");
        }
        return false;
    }
    return true;
}

bool Simulation::closed_road_ahead(const Mover& m, float& ahead) const {
    Vec3 from = world_.position(m.slot);
    std::vector<std::uint8_t> scratch;
    const auto* shut = closures_for(kRoadTraffic, from, scratch);
    if (!shut) {
        return false;
    }
    const float reach = m.params.length * 0.5f + 420; // as far as a parked closure is seen
    float walked = 0;
    for (std::size_t i = m.next; i < m.route.size() && walked < reach; ++i) {
        const Vec3 to = m.route[i].position;
        const float length = distance_xy(from, to);
        if (length >= 1) {
            const Vec3 direction{(to.x - from.x) / length, (to.y - from.y) / length, 0};
            for (float d = 40; d < length + 40 && walked + d <= reach + 40; d += 40) {
                if (on_closed_road(lerp(from, to, std::min(d, length) / length), *shut, kRoadTraffic, &direction)) {
                    ahead = walked + std::min(d, length);
                    return true;
                }
            }
        }
        walked += length;
        from = to;
    }
    return false;
}

void Simulation::replan_for_closures() {
    if (!closures_changed_) {
        return;
    }
    closures_changed_ = false;
    std::vector<std::uint8_t> scratch;
    for (Mover& m : world_.movers()) {
        if (!m.ground_vehicle() || m.vehicle || m.loaded_on || m.actions.empty() || !m.actions.front().started ||
            m.route.size() < 2 || m.next >= m.route.size()) {
            continue;
        }
        // Map paths turn back or stop (update_traffic_controls); chases ignore closures.
        const auto type = m.actions.front().type;
        if (type == Action::Type::FollowPath || type == Action::Type::Pursue || type == Action::Type::Evade) {
            continue;
        }
        const std::uint8_t user = road_user(m);
        const Vec3 from = world_.position(m.slot);
        const auto* shut = closures_for(user, from, scratch);
        // A search still running was made before the closure: it is made again.
        if (!m.planning && (!shut || !route_closed(m.route, m.next, from, *shut, user))) {
            continue;
        }
        if (m.planning && !(user & shut_who_)) {
            continue;
        }
        const Vec3 target = m.planning ? m.plan_target : m.route.back().position;
        m.planning = 0;
        if (!plan_move(m, target)) {
            finish_action(m, false);
        }
    }
}

} // namespace oe::sim
