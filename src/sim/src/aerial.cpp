#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cmath>

namespace oe::sim {
namespace {
using Rig = model::AerialRig;
using Pose = AerialPose;
Vec3 turn(Vec3 p, float angle) {
    const float c = std::cos(angle), s = std::sin(angle);
    return {p.x * c - p.y * s, p.x * s + p.y * c, p.z};
}
Vec3 pitch(float x, float z, float angle) {
    const auto v = turn({x, z, 0}, angle);
    return {v.x, 0, v.y};
}
Pose difference(Pose a, Pose b) {
    return {wrap_angle(b.yaw - a.yaw), b.elevation - a.elevation, b.extension - a.extension, b.jib - a.jib};
}
Pose advance(Pose p, Pose delta, float t) {
    return {wrap_angle(p.yaw + delta.yaw * t), p.elevation + delta.elevation * t,
            p.extension + delta.extension * t, p.jib + delta.jib * t};
}
constexpr Pose rates{0.42f, 0.26f, 0.28f, 0.40f};
float duration(Pose d) {
    return std::max({std::abs(d.yaw) / rates.yaw, std::abs(d.elevation) / rates.elevation,
                     std::abs(d.extension) / rates.extension, std::abs(d.jib) / rates.jib});
}
Pose clearance(const Rig& r) {
    return {0, r.elevation_limit * 0.32f, 0, r.jib_limit * 0.27f};
}
float ramp(float v) {
    return std::clamp(v, 0.f, 1.f);
}
float norm(Vec3 p) {
    return std::hypot(p.x, p.y, p.z);
}
} // namespace

std::vector<JointPose> AerialState::joints() const {
    const float level = pose.elevation - pose.jib;
    std::vector<JointPose> result{{"deploy", ramp(supports * 2.5f)},
                                  {"left", ramp(-pose.yaw / kPi)},
                                  {"right", ramp(pose.yaw / kPi)},
                                  {"boom", pose.elevation / rig.elevation_limit},
                                  {"slide", pose.extension},
                                  {"jib", rig.jib_limit > 0 ? pose.jib / rig.jib_limit : 0},
                                  {"levelup", ramp(level / rig.elevation_limit)},
                                  {"leveldown", rig.jib_limit > 0 ? ramp(-level / rig.jib_limit) : 0}};
    constexpr const char* feet[] = {"foot1r", "foot1l", "foot2r", "foot2l"};
    for (size_t i = 0; i < drops.size(); ++i)
        result.push_back({feet[i], (drops[i] * ramp((supports - .4f) / .35f) + lift) / rig.stroke});
    return result;
}

AerialGeometry aerial_geometry(const Rig& r, Pose p) {
    const Vec3 pivot{r.pivot, 0, 0};
    const auto shoulder = pivot + turn({r.shoulder, 0, r.height}, p.yaw);
    const auto elbow = shoulder + turn(pitch(r.boom + r.extension * p.extension, r.rise, p.elevation), p.yaw);
    const auto wrist = elbow + turn(pitch(r.jib, r.bend, p.elevation - p.jib), p.yaw);
    const auto basket = wrist + turn({r.floor_x, 0, r.floor_z}, p.yaw);
    return {shoulder, elbow, wrist, basket, basket + turn({r.nozzle_x, 0, r.nozzle_z}, p.yaw)};
}

std::optional<Pose> aerial_solve(const Rig& r, Pose from, Vec3 point) {
    const Vec3 offset = point - Vec3{r.pivot, 0, 0};
    const float radius = length_xy(offset);
    if (!std::isfinite(radius) || !std::isfinite(point.z) || radius > r.max_radius + .01f ||
        point.z > r.max_height)
        return {};
    std::optional<Pose> best;
    float cost = 1e9f;
    const float h = std::hypot(r.jib, r.bend);
    // Either end of the vertical plane can face the target on a folding rig.
    for (const float sign : {-1.f, 1.f}) {
        const float yaw = radius < .01f ? from.yaw : std::atan2(sign * offset.y, sign * offset.x);
        const float x = sign * radius - r.shoulder - r.floor_x;
        const float z = point.z - r.height - r.floor_z;
        const float d = std::hypot(x, z);
        if (d < .001f)
            continue;
        const auto accept = [&](float e, float slide, float j) {
            e = wrap_angle(e);
            if (e < -.0001f || e > r.elevation_limit + .0001f || j < -.0001f || j > r.jib_limit + .0001f ||
                slide < -.0001f || slide > 1.0001f)
                return;
            Pose p{yaw, std::clamp(e, 0.f, r.elevation_limit), ramp(slide), std::clamp(j, 0.f, r.jib_limit)};
            if (norm(aerial_geometry(r, p).basket - point) > .1f)
                return;
            const float score = duration(difference(from, p)) + .5f * slide;
            if (score < cost) {
                best = p;
                cost = score;
            }
        };
        if (h == 0) {
            if (d < std::abs(r.rise))
                continue;
            const float span = std::sqrt(d * d - r.rise * r.rise);
            accept(std::atan2(z, x) - std::atan2(r.rise, span),
                   r.extension > 0 ? (span - r.boom) / r.extension : 0.f, 0);
            continue;
        }
        // Telescope travel is the redundant degree of freedom. Solve both
        // elbows analytically for each length and verify by forward kinematics.
        for (int i = 0; i <= 128; ++i) {
            const float slide = static_cast<float>(i) / 128;
            const float span = r.boom + slide * r.extension, length = std::hypot(span, r.rise);
            const float alpha = std::atan2(r.rise, span);
            const float cosine = (d * d - length * length - h * h) / (2 * length * h);
            if (std::abs(cosine) > 1)
                continue;
            for (float elbow : {std::acos(cosine), -std::acos(cosine)}) {
                const float e = std::atan2(z, x) - std::atan2(h * std::sin(elbow), length + h * cosine);
                accept(e - alpha, slide, std::atan2(r.bend, r.jib) - alpha - elbow);
            }
        }
    }
    return best;
}

const AerialState* Simulation::aerial(ObjectId id) const {
    auto it = aerials_.find(id);
    return it == aerials_.end() ? nullptr : &it->second;
}

bool Simulation::aerial_clear(ObjectId id, const AerialState& s, Pose pose) const {
    const auto& r = s.rig;
    const auto* v = world_.mover(id);
    const auto base = world_.position(v->slot);
    auto world = [&](Vec3 p) { return base + turn(p, v->heading) + Vec3{0, 0, s.lift}; };
    const auto g = aerial_geometry(r, pose);
    const auto basket = world(g.basket);
    if (distance_xy(g.basket, {r.pivot, 0, 0}) > r.max_radius + .05f || g.basket.z + s.lift > r.max_height ||
        basket.z < ground_height(basket.x, basket.y) + 22)
        return false;
    const float heading = v->heading + pose.yaw;
    auto clear = [&](const Obstacle& box) {
        if (aerial_obstacles_.blocked(box))
            return false;
        bool clear_of_movers = true;
        const auto test = [&](const SpatialIndex::Entry& e) {
            const auto* m = clear_of_movers ? world_.mover(world_.id(e.slot)) : nullptr;
            if (!m || m->id == id || world_.flags(m->slot) & (kHidden | kInVehicle | kInHouse | kUnplaced))
                return;
            const auto p = world_.position(m->slot);
            const float height = m->vehicle_like() ? 175.f : 90.f;
            if (p.z + height < box.z_min || p.z > box.z_max)
                return;
            clear_of_movers = !overlaps(box, {p.x, p.y, std::max(14.f, m->params.length / 2),
                                   std::max(14.f, m->params.width / 2), m->heading, p.z, p.z + height, m->id});
        };
        for (auto group : {SpatialGroup::Person, SpatialGroup::Vehicle, SpatialGroup::Object}) {
            // Half the longest vehicle (vehicle_params clamps at 3000), or what the index knows.
            const float reach = std::hypot(box.half_length, box.half_width) +
                                std::max(1600.f, world_.spatial().max_reach(group));
            world_.spatial().for_box(group, box.x - reach, box.y - reach, box.x + reach, box.y + reach, test);
        }
        return clear_of_movers;
    };
    const Obstacle cage{basket.x, basket.y,      r.half_depth,  r.half_width,
                        heading,  basket.z - 21, basket.z + 75, id};
    if (!clear(cage))
        return false;
    for (auto x : {-r.half_depth, r.half_depth})
        for (auto y : {-r.half_width, r.half_width}) {
            const auto corner = basket + turn({x, y, 0}, heading);
            if (corner.z < ground_height(corner.x, corner.y) + 22)
                return false;
        }
    // Deck and cab stay below the shoulder. The folding wrist passes behind
    // the deck at rest. Reject a swing through the vehicle itself.
    const Obstacle body{
        base.x, base.y, std::abs(r.rear), 64, v->heading, base.z, base.z + s.lift + r.height - 18, id};
    if (cage.z_min < body.z_max && overlaps(cage, body))
        return false;
    auto link_clear = [&](Vec3 a, Vec3 b, float thickness, bool check_body) {
        a = world(a);
        b = world(b);
        const auto count = std::max(1.f, std::ceil(norm(b - a) / 52.f));
        for (float i = 0; i < count; ++i) {
            auto mid = lerp(a, b, (i + .5f) / count);
            const float dz = std::abs(a.z - b.z) / (2 * count) + thickness;
            const Obstacle part{mid.x,      mid.y,   distance_xy(a, b) / (2 * count) + thickness,
                                thickness,  heading, mid.z - dz,
                                mid.z + dz, id};
            if (mid.z - dz < ground_height(mid.x, mid.y) || !clear(part) ||
                (check_body && part.z_min < body.z_max && overlaps(part, body)))
                return false;
        }
        return true;
    };
    return link_clear(g.shoulder, g.elbow, 19, false) && link_clear(g.elbow, g.wrist, 18, r.jib != 0) &&
           link_clear(g.wrist, g.basket, 15, true);
}

namespace {
// Bound travel of any point along a simultaneous joint step. Subdivide
// until it is smaller than the thinnest collision proxy.
template <class Clear> bool sweep(const Rig& r, Pose a, Pose b, Clear clear) {
    const auto d = difference(a, b);
    const float lever = r.boom + r.extension + std::abs(r.jib) + std::abs(r.shoulder) + r.half_width;
    const float travel = lever * (std::abs(d.yaw) + std::abs(d.elevation)) +
                         r.extension * std::abs(d.extension) + std::abs(r.jib * d.jib);
    const float steps = std::max(1.f, std::ceil(travel / 12));
    for (float i = 1; i <= steps; ++i)
        if (!clear(advance(a, d, i / steps)))
            return false;
    return true;
}
} // namespace

Vec3 Simulation::aerial_station(ObjectId id, bool feed) const {
    const auto* v = world_.mover(id);
    const auto* u = unit(id);
    if (!v || !u || !u->aerial)
        return {};
    const auto& r = *u->aerial;
    auto p =
        world_.position(v->slot) + turn({feed ? r.inlet : r.pivot, feed ? -115.f : 115.f, 0}, v->heading);
    p.z = ground_height(p.x, p.y);
    return p;
}

namespace {
bool at_controls(const Simulation& sim, ObjectId id, ObjectId person, PlayerId player) {
    const auto* m = sim.world().mover(person);
    const auto* p = sim.persons().find(person);
    return m && p && !m->vehicle && !m->house && !m->equipment && !p->injured && !p->dead && p->dying == 0 &&
           !p->carried_by && !p->arrested && !p->carrying && m->speed == 0 &&
           !(sim.world().flags(m->slot) & kHidden) && sim.world().has_tag(person, "aerial.operator") &&
           sim.may_command(player, person) && sim.may_command(player, id) &&
           distance_xy(sim.world().position(m->slot), sim.aerial_station(id, false)) < 90;
}
} // namespace

bool Simulation::aerial_order(const cmd::AerialOrder& c) {
    const auto id = c.vehicle;
    auto* v = world_.mover(id);
    const auto* u = unit(id);
    if (!v || !v->vehicle_like() || !may_command(c.player, id) || !u || !u->aerial || v->speed != 0 ||
        (world_.flags(v->slot) & kHidden) || fire_.destroyed(id))
        return false;
    auto& s = aerials_[id];
    world_.edit_anim_state(id);
    s.rig = *u->aerial;
    const auto& r = s.rig;
    const auto base = world_.position(v->slot);
    const auto& op = c.operation;
    if (op == "operate") {
        if (s.attendant || water_jobs_.contains(c.target) || !at_controls(*this, id, c.target, c.player))
            return false;
        for (const auto& [other, a] : aerials_)
            if (other != id && a.attendant == c.target)
                return false;
        if (s.active()) {
            s.attendant = c.target;
            s.player = c.player;
            s.status = "staffed";
            if (s.supports < 1)
                s.deploying = true;
            return true;
        }
        // A level chassis must clear the highest wheel contact. Probe both
        // tracks as well as the four feet before moving a single jack.
        float high = base.z;
        for (auto x : {r.front, r.rear})
            for (auto y : {-r.spread, r.spread}) {
                const auto p = base + turn({x, y, 0}, v->heading);
                high = std::max(high, ground_height(p.x, p.y));
            }
        for (float x : {-.4f, 0.f, .4f})
            for (float y : {-.4f, .4f}) {
                const auto p = base + turn({x * v->params.length, y * v->params.width, 0}, v->heading);
                high = std::max(high, ground_height(p.x, p.y));
            }
        s.raised = high - base.z + r.lift;
        size_t index = 0;
        for (auto x : {r.front, r.rear})
            for (auto y : {-r.spread, r.spread}) {
                const auto p = base + turn({x, y, 0}, v->heading);
                const auto ground = ground_height(p.x, p.y);
                const float drop = base.z + r.foot - ground;
                if (drop < 0 || drop + s.raised > r.stroke) {
                    s.status = "slope";
                    return false;
                }
                const auto mid = base + turn({x, .72f * y, 0}, v->heading);
                const Obstacle pad{mid.x,      mid.y,      10,        .28f * r.spread + 9,
                                   v->heading, ground + 3, high + 72, id};
                if (aerial_obstacles_.blocked(pad)) {
                    s.status = "foot blocked";
                    return false;
                }
                for (const auto& m : world_.movers()) {
                    if (m.id == id || world_.flags(m.slot) & (kHidden | kInVehicle | kInHouse | kUnplaced))
                        continue;
                    const auto at = world_.position(m.slot);
                    if (overlaps(pad,
                                 {at.x, at.y, std::max(12.f, m.params.length / 2),
                                  std::max(12.f, m.params.width / 2), m.heading, at.z, at.z + 90, m.id})) {
                        s.status = "foot blocked";
                        return false;
                    }
                }
                s.drops[index++] = drop;
            }
        s.attendant = c.target;
        s.player = c.player;
        s.deploying = true;
        s.status = "leveling";
        s.route = {clearance(r)};
        return true;
    }
    if (!s.active() || !s.attendant || !at_controls(*this, id, s.attendant, s.player))
        return false;
    if (op == "stop") {
        s.route.clear();
        s.manual = {};
        s.stowing = s.deploying = false;
        s.fire = {};
        s.status = "stopped";
        return true;
    }
    if (op == "bed" && s.ready()) {
        s.fire = {};
        s.manual = {};
        s.route = {clearance(r), {}};
        s.status = "returning";
        return true;
    }
    if (op == "stow" && !hose_of(id)) {
        s.fire = {};
        s.manual = {};
        s.stowing = true;
        s.deploying = false;
        s.status = "stowing";
        s.route.clear();
        if (s.pose != Pose{})
            s.route = {clearance(r), {}};
        return true;
    }
    if (op == "unfeed") {
        s.fire = {};
        disconnect_hose(id);
        s.status = "disconnected";
        return true;
    }
    if (!s.ready())
        return false;
    if (op == "slow") {
        s.slow = !s.slow;
        return true;
    }
    if (op == "feed") {
        const auto* h = hose_of(c.target);
        const auto* m = world_.mover(c.target);
        if (!m || !h || h->size != HoseSize::B || !water_tank(h->source) || r.monitor_flow == 0 ||
            !may_command(c.player, c.target) || !may_command(c.player, h->source) || hose_of(id))
            return false;
        const auto inlet = base + turn({r.inlet, -65, 40 + s.lift}, v->heading);
        const auto start = hose_start(*h);
        if (!start || distance_xy(*start, inlet) * fire_.params().metres_per_unit > h->metres ||
            distance_xy(world_.position(m->slot), inlet) > 135) {
            s.status = "bring B line closer";
            return false;
        }
        for (auto& line : hoses_)
            if (line.holder == c.target) {
                s.inlet = inlet;
                line.holder = id;
                if (const auto it = water_tanks_.find(line.source);
                    it != water_tanks_.end() && line.connector >= 0 &&
                    static_cast<size_t>(line.connector) < it->second.ports.size()) {
                    it->second.ports[line.connector].holder = id;
                }
                s.status = "B line connected";
            }
        return true;
    }
    if (op == "monitor") {
        auto* h = hose_of(id);
        if (h && water_available(*h) && h->size == HoseSize::B && world_.exists(c.target) &&
            fire_.is_burning(c.target)) {
            s.fire = c.target;
            s.status = "monitor";
            return true;
        }
        s.status = "need pumped B line and fire";
        return false;
    }
    if (op == "aim") {
        s.manual = {};
        s.route.clear();
        Vec3 point = c.point;
        if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z) ||
            distance_xy(point, base) > r.max_radius + std::abs(r.pivot) + r.half_width + r.half_depth + 10) {
            s.status = "unreachable";
            return false;
        }
        if (c.target && world_.exists(c.target)) {
            // Stand clear of a picked wall, retaining the height of the hit.
            const auto delta = base + turn({r.pivot, 0, 0}, v->heading) - point;
            if (const float d = length_xy(delta); d > 1)
                point =
                    point + Vec3{delta.x, delta.y, 0} * ((std::hypot(r.half_depth, r.half_width) + 6) / d);
        }
        // A terrain pickup must clear the uphill edge of the cage too.
        const auto pivot = base + turn({r.pivot, 0, 0}, v->heading);
        const auto heading = heading_to(pivot, point);
        point.z = std::max(point.z, ground_height(point.x, point.y) + 32);
        for (auto x : {-r.half_depth, r.half_depth})
            for (auto y : {-r.half_width, r.half_width}) {
                const auto corner = point + turn({x, y, 0}, heading);
                point.z = std::max(point.z, ground_height(corner.x, corner.y) + 24);
            }
        const auto local = turn(point - base - Vec3{0, 0, s.lift}, -v->heading);
        const auto target = aerial_solve(r, s.pose, local);
        if (!target) {
            s.status = "unreachable";
            return false;
        }
        auto clear = [&](Pose p) { return aerial_clear(id, s, p); };
        if (sweep(r, s.pose, *target, clear))
            s.route = {*target};
        else {
            // Lift before swinging over the cab. Only accept a fully checked route.
            auto a = clearance(r), b = a;
            a.yaw = s.pose.yaw;
            b.yaw = target->yaw;
            if (!sweep(r, s.pose, a, clear) || !sweep(r, a, b, clear) || !sweep(r, b, *target, clear)) {
                s.status = "blocked";
                return false;
            }
            s.route = {a, b, *target};
        }
        s.status = "aiming";
        return true;
    }
    auto axis = [](float& value, float step) { value = std::clamp(value + step, -1.f, 1.f); };
    if (op == "left" || op == "right")
        axis(s.manual.yaw, op == "left" ? -1.f : 1.f);
    else if (op == "raise" || op == "lower")
        axis(s.manual.elevation, op == "raise" ? 1.f : -1.f);
    else if (op == "out" || op == "in")
        axis(s.manual.extension, op == "out" ? 1.f : -1.f);
    else if (r.jib_limit != 0 && (op == "up" || op == "down"))
        axis(s.manual.jib, op == "up" ? 1.f : -1.f);
    else
        return false;
    s.route.clear();
    s.status = s.manual == Pose{} ? "stopped" : "manual";
    return true;
}

void Simulation::update_aerials() {
    std::erase_if(aerials_, [&](auto& entry) { return !world_.mover(entry.first); });
    for (auto& [id, s] : aerials_) {
        auto* v = world_.mover(id);
        if (s.attendant && (!at_controls(*this, id, s.attendant, s.player) ||
                            fire_.destroyed(id))) {
            s.attendant = {};
            s.fire = {};
            s.route.clear();
            s.manual = {};
            s.stowing = s.deploying = false;
            s.status = "machinist required";
            continue;
        }
        const auto& r = s.rig;
        const float step = dt_ * (s.slow ? .1f : 1.f);
        if (s.deploying || (s.stowing && s.route.empty())) {
            s.supports = ramp(s.supports + (s.deploying ? 1 : -1) * dt_ / 3);
            s.lift = ramp((s.supports - .75f) * 4) * s.raised;
            if (s.supports == 1) {
                s.deploying = false;
                s.status = "raising";
            } else if (s.supports == 0) {
                s.stowing = false;
                s.attendant = {};
                s.slow = false;
                s.status = "parked";
            }
        } else if (!s.route.empty() || s.manual != Pose{}) {
            Pose next;
            if (!s.route.empty()) {
                const auto d = difference(s.pose, s.route.front());
                const auto seconds = duration(d);
                next = seconds <= step ? s.route.front() : advance(s.pose, d, step / seconds);
            } else {
                auto jog = [&](float angle, float& dir, float rate, float maximum) {
                    const float x = angle + dir * rate * step;
                    if (x < 0 || x > maximum)
                        dir = 0;
                    return std::clamp(x, 0.f, maximum);
                };
                auto& m = s.manual;
                next = {wrap_angle(s.pose.yaw + m.yaw * rates.yaw * step),
                        jog(s.pose.elevation, m.elevation, rates.elevation, r.elevation_limit),
                        jog(s.pose.extension, m.extension, rates.extension, r.extension > 0 ? 1.f : 0.f),
                        jog(s.pose.jib, m.jib, rates.jib, r.jib_limit)};
            }
            if (!sweep(r, s.pose, next, [&](Pose p) { return aerial_clear(id, s, p); })) {
                s.manual = {};
                s.route.clear();
                s.stowing = false;
                s.status = "blocked";
            } else {
                s.pose = next;
                if (!s.route.empty() && next == s.route.front())
                    s.route.erase(s.route.begin());
                if (s.route.empty() && s.manual == Pose{} && !s.stowing)
                    s.status = "holding";
            }
        }
        const auto g = aerial_geometry(r, s.pose);
        const auto origin = world_.position(v->slot) + Vec3{0, 0, s.lift};
        s.basket = origin + turn(g.basket, v->heading);
        s.nozzle = origin + turn(g.nozzle, v->heading);
    }
}
} // namespace oe::sim
