// Right of way at the junctions of a road network, and zebra crossings (docs/sim.md "Road rules").
// The original's streets keep the simpler rule of vehicle_collision.cpp: one vehicle at a time.
#include "oe/sim/simulation.hpp"

#include "vehicle_geometry.hpp"


#include <algorithm>
#include <cmath>

namespace oe::sim {
namespace {

using model::ApproachRule;
using model::JunctionControl;

constexpr float kClose = 150;      // beyond the braking distance: decides whether to go
constexpr float kPatience = 4;     // seconds before the longest waiting goes, whatever the rules
constexpr float kSpare = 1.2f;     // seconds left between two vehicles' ways
constexpr float kKerb = 70;        // a person this near a crossing's end stands at it

float along(Vec3 p, Vec2 way) { return p.x * way.x + p.y * way.y; }

int rank_of(ApproachRule rule) {
    switch (rule) {
    case ApproachRule::Priority: return 3;
    case ApproachRule::Yield: return 1;
    case ApproachRule::Stop: return 0;
    default: return 2;
    }
}

} // namespace

// What is left of a vehicle's way through the junction: from its tail on.
static void leave_behind(Simulation::JunctionEntry& e, Vec3 pos) {
    std::size_t at = 0;
    float best = 1e30f, before = 0;
    for (std::size_t i = 0; i + 1 < e.points; ++i) {
        const Vec3 leg = e.way[i + 1] - e.way[i], to = pos - e.way[i];
        const float length = length_xy(leg);
        if (const float d = segment_distance(e.way[i], e.way[i + 1], pos, pos); d < best) {
            best = d, at = i;
            e.gone = before + (length > 0 ? std::clamp((to.x * leg.x + to.y * leg.y) / length, 0.0f, length) : 0.0f);
        }
        before += length;
    }
    float tail = e.length * 0.5f;
    for (; at > 0 && tail > 0; --at) tail -= distance_xy(e.way[at], e.way[at - 1]);
    e.driven = at;
}

// Whether the rest of the ways of two vehicles through the junction touch.
static bool ways_meet(const Simulation::JunctionEntry& a, const Simulation::JunctionEntry& b) {
    const float apart = (a.width + b.width) * 0.5f + 15;
    for (std::size_t i = a.driven; i + 1 < a.points; ++i) {
        for (std::size_t j = b.driven; j + 1 < b.points; ++j) {
            if (segment_distance(a.way[i], a.way[i + 1], b.way[j], b.way[j + 1]) < apart) return true;
        }
    }
    return false;
}

// How far along `a`'s way the last (or the first) place is where it touches the rest of `b`'s; -1: nowhere.
static float touching(const Simulation::JunctionEntry& a, const Simulation::JunctionEntry& b, bool last) {
    constexpr float kStep = 40;
    const float apart = (a.width + b.width) * 0.5f + 15;
    float found = -1, before = 0;
    for (std::size_t i = 0; i + 1 < a.points; ++i) {
        const float length = distance_xy(a.way[i], a.way[i + 1]);
        for (float s = 0; s < length && i >= a.driven; s += kStep) {
            const Vec3 p = lerp(a.way[i], a.way[i + 1], s / length);
            for (std::size_t k = b.driven; k + 1 < b.points; ++k) {
                if (segment_distance(b.way[k], b.way[k + 1], p, p) >= apart) continue;
                found = before + s;
                if (!last) return found;
                break;
            }
        }
        before += length;
    }
    return found;
}

// Whether `first`, on its way through, is past where the ways touch before `me` gets there.
static bool clears_before(const Simulation::JunctionEntry& first, const Simulation::JunctionEntry& me, const MoverParams& p) {
    if (first.speed < 100) return false;
    const float out = touching(first, me, true), in = touching(me, first, false);
    if (out < 0 || in < 0) return true;
    const float leaves = std::max(0.0f, out + first.length * 0.5f - first.gone) / first.speed;
    const float way = std::max(0.0f, in - me.length * 0.5f - me.gone), a = std::max(p.acceleration, 1.0f);
    return leaves + 0.3f < (std::sqrt(me.speed * me.speed + 2 * a * way) - me.speed) / a;
}

// Whether a vehicle that stands at `at` is in the way.
static bool stands_in(const Simulation::JunctionEntry& way, Vec3 at, float heading, const MoverParams& body) {
    const Vec3 half{std::cos(heading) * body.length * 0.5f, std::sin(heading) * body.length * 0.5f, 0};
    for (std::size_t i = way.driven; i + 1 < way.points; ++i) {
        if (segment_distance(way.way[i], way.way[i + 1], at - half, at + half) < (way.width + body.width) * 0.5f + 15) return true;
    }
    return false;
}

void Simulation::build_road_rules(const model::Map& map) {
    crossings_.clear();
    has_road_rules_ = !map.road_junctions.empty();
    left_hand_ = map.roads.left_hand;
    junction_reach_ = 1;
    for (std::uint32_t i = 0; i < map.road_junctions.size(); ++i) {
        const model::MapRoadJunction& from = map.road_junctions[i];
        for (const auto& c : from.crossings) {
            RoadCrossing out;
            out.a = c.a;
            out.b = c.b;
            out.middle = (c.a + c.b) * 0.5f;
            out.half_length = distance_xy(c.a, c.b) * 0.5f;
            out.half_width = c.half_width;
            if (c.signals && c.arm >= 0 && static_cast<std::size_t>(c.arm) < from.arms.size()) {
                out.node = from.node;
                out.group = from.arms[static_cast<std::size_t>(c.arm)].group;
                out.signals = true;
            }
            if (out.half_length > 1) crossings_.push_back(out);
        }
        if (from.control == JunctionControl::None && from.arms.size() < 3) continue; // only a crossing
        Junction j;
        j.centre = from.centre;
        j.radius = std::clamp(from.radius, 100.0f, kJunctionReach);
        j.ruled = true;
        j.left_hand = map.roads.left_hand;
        j.control = from.control;
        j.arms = from.arms;
        add_junction(std::move(j));
    }
}

bool Simulation::goes_before(const Junction& j, const JunctionEntry& other, const JunctionEntry& me) const {
    if (other.siren != me.siren) return other.siren;
    if (other.arm == me.arm) return false; // one behind the other: the gap ahead keeps them apart
    if (j.control == JunctionControl::None) return false; // who is there first
    if (other.arm < 0 || me.arm < 0) return false;
    const auto& theirs = j.arms[static_cast<std::size_t>(other.arm)];
    const auto& mine = j.arms[static_cast<std::size_t>(me.arm)];
    const float facing = theirs.inward.x * mine.inward.x + theirs.inward.y * mine.inward.y;
    const bool opposite = facing < -0.7f;
    if (j.control == JunctionControl::Signals && !opposite) return false; // theirs is red
    if (j.control == JunctionControl::AllWayStop) {
        if (other.stopped != me.stopped) return other.stopped;
        return other.stopped && (other.arrived != me.arrived ? other.arrived < me.arrived : other.id < me.id);
    }
    if (j.control == JunctionControl::Priority) {
        const int a = rank_of(theirs.rule), b = rank_of(mine.rule);
        if (a != b) return a > b;
    }
    const float hand = j.left_hand ? -1.0f : 1.0f; // a turn across the oncoming lane: positive
    if (opposite) {
        const bool across = me.turn * hand > 0.6f, them_across = other.turn * hand > 0.6f;
        return across && !them_across;
    }
    // From the right (keeping left: from the left). Theirs comes from my right when it heads left.
    const float left = mine.inward.x * theirs.inward.y - mine.inward.y * theirs.inward.x;
    return left * hand > 0;
}

// The speed at which `m` may go on towards the junction `index`, which its way reaches at `r[k]`'s leg.
float Simulation::ruled_junction_limit(Mover& m, Vec3 pos, float free_ahead, std::uint32_t index, bool& waits) {
    Junction& j = junctions_[index];
    const auto& r = m.route;
    const auto on_lane = [&](std::size_t leg, Vec3 q) {
        return q + right_of(r[leg].position, r[leg + 1].position) * r[leg].lane_distance(kUsualLane);
    };
    std::erase_if(j.entries, [&](const JunctionEntry& e) {
        if (e.seen + e.stride >= tick_) return false;
        // Backing up, giving way or held at a light it does not ask, but in there it is in the way.
        const Mover* o = e.granted ? world_.mover(e.id) : nullptr;
        return !o || distance_xy(world_.position(o->slot), j.centre) > j.radius + o->params.length * 0.5f;
    });
    auto it = std::find_if(j.entries.begin(), j.entries.end(), [&](const JunctionEntry& e) { return e.id == m.id; });
    if (it == j.entries.end()) {
        it = j.entries.insert(j.entries.end(), JunctionEntry{});
        it->id = m.id;
        it->arrived = tick_;
        // The way through: its lane from here on, as far as the junction goes.
        it->way[it->points++] = pos;
        for (std::size_t k = m.next; k < r.size() && it->points < it->way.size(); ++k) {
            const Vec3 end = on_lane(k - 1, r[k].position);
            const Vec3 last = it->way[it->points - 1];
            if (distance_xy(last, end) < 40 && k + 1 < r.size()) continue;
            it->way[it->points++] = end;
            if (distance_xy(end, j.centre) > j.radius && along(end - j.centre, {end.x - last.x, end.y - last.y}) > 0) break;
        }
        // By which arm: the one whose stop line the way crosses.
        float best = 300;
        for (std::size_t a = 0; a < j.arms.size(); ++a) {
            const auto& arm = j.arms[a];
            if (arm.half_width <= 0) continue;
            for (std::size_t i = 0; i + 1 < it->points; ++i) {
                const Vec3 p = it->way[i], q = it->way[i + 1];
                const float len = distance_xy(p, q);
                if (len < 1 || along(q - p, arm.inward) < 0.6f * len) continue;
                const float from = along(arm.stop - p, arm.inward), to = along(arm.stop - q, arm.inward);
                if (from < -m.params.length || to > 1) continue;
                const Vec3 at = lerp(p, q, std::clamp(from / std::max(from - to, 1.0f), 0.0f, 1.0f));
                if (const float d = distance_xy(at, arm.stop); d < best) {
                    best = d;
                    it->arm = static_cast<std::int32_t>(a);
                }
            }
        }
        if (it->points > 2) {
            const auto n = it->points;
            it->turn = wrap_angle(heading_to(it->way[n - 2], it->way[n - 1]) - heading_to(it->way[0], it->way[1]));
        }
        it->width = m.params.width;
        it->length = m.params.length;
    }
    JunctionEntry& me = *it;
    me.seen = tick_;
    me.stride = static_cast<std::uint32_t>(std::max(1.0f, std::round(dt_ / base_dt_)));
    me.siren = m.siren_call();
    const float to_stop = (me.arm >= 0 ? along(j.arms[static_cast<std::size_t>(me.arm)].stop - pos,
                                               j.arms[static_cast<std::size_t>(me.arm)].inward)
                                       : distance_xy(pos, j.centre) - j.radius) -
                          m.params.length * 0.5f;
    if (me.granted) {
        leave_behind(me, pos);
        me.speed = m.speed;
        // Blocked in there, it gives up its claim so that the others can clear its way, and asks
        // again before it goes on: some of them may be on their way through.
        me.stuck = me.stuck || m.blocked_time > 4;
        me.resuming = me.stuck && m.blocked_time <= 4;
        if (me.resuming) {
            for (const JunctionEntry& o : j.entries) {
                const bool before = !o.stuck || (o.resuming && o.id < m.id);
                if (o.id != m.id && o.granted && before && ways_meet(me, o)) {
                    waits = true;
                    return 0;
                }
            }
            me.stuck = me.resuming = false;
        }
        return 1e30f;
    }
    if (to_stop < -30) { // over the line already, set down or turned round in there
        me.granted = true;
        return 1e30f;
    }
    const float braking = m.speed * m.speed / (2 * m.params.deceleration);
    const float speed = std::max(m.speed, 150.0f);
    me.eta = to_stop / speed;
    me.speed = m.speed;
    if (m.speed > 100) me.wait = 0;
    const float hold = std::sqrt(2 * m.params.deceleration * std::max(0.0f, to_stop - 10));
    if (to_stop > braking + (me.siren ? 400 : kClose)) return 1e30f; // seen by the others, not decided yet
    if (free_ahead <= to_stop) return hold; // still behind someone else, but able to stop when that one has gone
    const bool must_stop = !me.siren && me.arm >= 0 &&
                           (j.control == JunctionControl::AllWayStop ||
                            (j.control == JunctionControl::Priority &&
                             j.arms[static_cast<std::size_t>(me.arm)].rule == ApproachRule::Stop));
    if (must_stop && !me.stopped) {
        if (m.speed < 15 && to_stop < 60) {
            me.stopped = true;
            me.arrived = tick_;
        } else {
            return std::max(hold, to_stop > 30 ? 40.0f : 0.0f); // up to the line
        }
    }
    leave_behind(me, pos);
    float way = m.params.length;
    for (std::size_t i = 0; i + 1 < me.points; ++i) way += distance_xy(me.way[i], me.way[i + 1]);
    const float clear = std::min(way, 2 * j.radius + m.params.length) / std::clamp(speed, 250.0f, 700.0f) + kSpare;
    bool go = true;
    for (const JunctionEntry& o : j.entries) {
        if (o.id == m.id || o.arm == me.arm || (me.siren && !o.siren)) continue;
        if (o.granted && o.stuck && !o.resuming) {
            // It holds up nobody but those whose way it stands in.
            const Mover* other = world_.mover(o.id);
            if (!other || !stands_in(me, world_.position(other->slot), other->heading, other->params)) continue;
            go = false;
            break;
        }
        if (!o.granted && (o.eta > me.eta + clear || !goes_before(j, o, me))) continue;
        // Whoever has waited longest goes at last, so nobody waits for ever.
        // Not in front of one that still comes on, unless that has gone on long and it can brake.
        // As long, give or take the tick that one of them has counted already, is enough: they are
        // asked one after another, and the first to go holds the junction.
        const bool longest = o.wait <= me.wait + 1.5f * dt_;
        if (!o.granted && !o.siren && longest && me.wait > (o.speed < 30 ? kPatience : 5 * kPatience) &&
            o.eta * o.speed >= o.speed * o.speed / m.params.deceleration) {
            continue;
        }
        if (ways_meet(me, o) && !(o.granted && clears_before(o, me, m.params))) {
            go = false;
            break;
        }
    }
    if (go) {
        me.granted = true;
        me.wait = 0;
        return 1e30f;
    }
    if (m.speed < 30) me.wait += dt_;
    waits = m.speed < 100;
    return hold;
}

float Simulation::crossing_limit(Mover& m, Vec3 pos, bool& waits) {
    const auto& r = m.route;
    if (crossings_.empty() || m.next == 0 || m.next >= r.size()) return 1e30f;
    const float braking = m.speed * m.speed / (2 * m.params.deceleration);
    const float reach = braking + 250 + m.params.length * 0.5f;
    float limit = 1e30f;
    for (const RoadCrossing& c : crossings_) {
        if (c.people.empty() || distance_sq_xy(pos, c.middle) > (reach + c.half_length) * (reach + c.half_length)) continue;
        // Where the way crosses it.
        float travelled = 0;
        Vec3 from = pos;
        for (std::size_t k = m.next; k < r.size() && travelled < reach; ++k) {
            const Vec3 to = r[k].position + right_of(r[k - 1].position, r[k].position) * (r[k - 1].lane_distance(kUsualLane) + m.lane_offset);
            const float rx = to.x - from.x, ry = to.y - from.y, sx = c.b.x - c.a.x, sy = c.b.y - c.a.y;
            const float cross = rx * sy - ry * sx, length = std::hypot(rx, ry);
            if (std::abs(cross) > 1) {
                const float qx = c.a.x - from.x, qy = c.a.y - from.y;
                const float t = (qx * sy - qy * sx) / cross, u = (qx * ry - qy * rx) / cross;
                if (t >= 0 && t <= 1 && u >= 0 && u <= 1) {
                    const float room = travelled + length * t - c.half_width - m.params.length * 0.5f - 25;
                    if (room < -40 || room > reach) break; // on it already: off it
                    const float lane = u * 2 * c.half_length;
                    for (const RoadCrossing::Person& p : c.people) {
                        // In front of it, or on the way there.
                        const float to_lane = (lane - p.at) * p.way;
                        if (to_lane > -(m.params.width * 0.5f + 40) && to_lane < 450) {
                            limit = std::min(limit, std::sqrt(2 * m.params.deceleration * std::max(0.0f, room)));
                            waits = waits || m.speed < 100;
                            break;
                        }
                    }
                    break;
                }
            }
            travelled += length;
            from = to;
        }
    }
    return limit;
}

void Simulation::update_crossings() {
    const auto& movers = world_.movers();
    for (RoadCrossing& c : crossings_) {
        c.people.clear();
        const Vec3 way = (c.b - c.a) * (1 / (2 * c.half_length));
        const float reach = c.half_length + c.half_width;
        const auto cell = [](float v) { return static_cast<std::int32_t>(std::floor(v / kVehicleCell)) + 1024; };
        for (std::int32_t y = cell(c.middle.y - reach); y <= cell(c.middle.y + reach); ++y) {
            for (std::int32_t x = cell(c.middle.x - reach); x <= cell(c.middle.x + reach); ++x) {
                const std::uint32_t key = (static_cast<std::uint32_t>(y) << 16) | (static_cast<std::uint32_t>(x) & 0xffff);
                auto it = std::lower_bound(people_cells_.begin(), people_cells_.end(), std::pair{key, 0u});
                for (; it != people_cells_.end() && it->first == key; ++it) {
                    const Mover& p = movers[it->second];
                    const Vec3 rel = world_.position(p.slot) - c.a;
                    const float at = rel.x * way.x + rel.y * way.y, beside = rel.x * way.y - rel.y * way.x;
                    // The ends lie on the pavements: who stands there is not crossing.
                    if (p.speed < 1 || at < kKerb || at > 2 * c.half_length - kKerb || std::abs(beside) > c.half_width ||
                        std::abs(rel.z - way.z * at) > 150) continue;
                    const float heading = std::cos(p.heading) * way.x + std::sin(p.heading) * way.y;
                    if (std::abs(heading) > 0.5f) c.people.push_back({at, heading > 0 ? 1.0f : -1.0f});
                }
            }
        }
    }
}

// The seconds until the group's light turns green; 0: it is not red.
float Simulation::red_left(std::uint32_t node, std::int32_t group) const {
    for (const Signal& s : signals_) {
        if (!s.road || s.node != node) continue;
        if (group < 0) return 1e30f;
        if (s.mode == kSignalModeOff) return 1e30f; // no lights: only what drives counts (waits_at_kerb)
        const auto phase = s.groups[static_cast<std::size_t>(group)].phase;
        if (phase == s.phase && s.step < 2) return 0;
        if (s.mode == kSignalModeAllRed) return 1e30f;
        float left = s.left;
        if (s.next >= 0) { // a script asked for a phase out of turn (OETraffic): it comes next
            left += s.step == 0 ? kSignalYellow + kSignalAllRed : s.step == 1 ? kSignalAllRed : 0;
            if (static_cast<std::size_t>(s.next) == phase) return left;
            left += s.next_green + kSignalYellow + kSignalAllRed;
            for (std::size_t p = (static_cast<std::size_t>(s.next) + 1) % s.green.size(), n = 0;
                 p != phase && n < s.green.size(); ++n, p = (p + 1) % s.green.size()) {
                left += s.green[p] + kSignalYellow + kSignalAllRed;
            }
            return left;
        }
        for (std::size_t p = s.phase, n = 0; n < s.green.size(); ++n) {
            // The rest of this phase is `left`, then what of it has not begun.
            if (n == 0) left += s.step == 0 ? kSignalYellow + kSignalAllRed : s.step == 1 ? kSignalAllRed : 0;
            else left += s.green[p] + kSignalYellow + kSignalAllRed;
            p = (p + 1) % s.green.size();
            if (p == phase) return left;
        }
        return left;
    }
    return 1e30f;
}

bool Simulation::waits_at_kerb(const Mover& m, Vec3 pos) const {
    if (m.next >= m.route.size() || world_.owner(m.slot) != kNoPlayer || m.actions.empty() ||
        m.actions.front().type != Action::Type::FollowPath) {
        return false;
    }
    for (const RoadCrossing& c : crossings_) {
        const float reach = c.half_length + kKerb;
        if (distance_sq_xy(pos, c.middle) > reach * reach) continue;
        const bool at_a = distance_sq_xy(pos, c.a) < distance_sq_xy(pos, c.b);
        const Vec3 near = at_a ? c.a : c.b, far = at_a ? c.b : c.a;
        const Vec3 way = (far - near) * (1 / (2 * c.half_length));
        const Vec3 rel = pos - near;
        const float in = rel.x * way.x + rel.y * way.y;
        if (in > kKerb * 0.5f || in < -kKerb || std::abs(rel.x * way.y - rel.y * way.x) > c.half_width) continue;
        const Vec3 to = m.route[m.next].position - pos;
        const float ahead = to.x * way.x + to.y * way.y, length = length_xy(to);
        if (ahead < 30 || ahead < 0.7f * length) continue; // it only passes by
        const float seconds = 2 * c.half_length / std::max(m.params.max_speed, 30.0f);
        if (c.signals && red_left(c.node, c.group) < seconds) return true;
        // Not in front of what can no longer stop.
        bool wait = false;
        const Vec3 middle = c.middle;
        for (const Vec3 at : {middle, near}) {
            for_each_vehicle_near(at, [&](const Mover& v) {
                if (wait || std::abs(v.speed) < 20) return;
                const Vec3 d = middle - world_.position(v.slot);
                const Vec3 f{std::cos(v.heading), std::sin(v.heading), 0};
                const float before = d.x * f.x + d.y * f.y, side = std::abs(d.x * f.y - d.y * f.x);
                const float braking = v.speed * v.speed / (2 * std::max(v.params.deceleration, 1.0f));
                if (before > -v.params.length && side < c.half_length + 50 &&
                    before < braking * (v.siren_call() ? 4.0f : 1.0f) + v.params.length * 0.5f + c.half_width + 60) {
                    wait = true;
                }
            });
        }
        return wait;
    }
    return false;
}

} // namespace oe::sim
