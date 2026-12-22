// Simulation level of detail: which tier each object is in and what a lower tier does
// (lod.hpp; docs/sim.md "Simulation LOD", D-117).
#include "oe/sim/simulation.hpp"

#include <algorithm>
#include <cmath>

namespace oe::sim {

namespace {

Vec3 right_of(Vec3 a, Vec3 b) {
    const float dx = b.x - a.x, dy = b.y - a.y, len = std::sqrt(dx * dx + dy * dy);
    return len > 0 ? Vec3{dy / len, -dx / len, 0} : Vec3{};
}

// Speed and distance limits of the flow, in the same units as drive().
constexpr float kFlowLane = 150;   // sideways easing into the lane, units per second
constexpr float kFlowArrive = 40;  // within this of the end of the route: arrived

} // namespace

// The camera's ground focus: where its line of sight meets the ground.
static Vec3 view_focus(Vec3 eye, Vec3 forward, float ground) {
    const float drop = std::max(-forward.z, 0.2f);
    const float distance = std::max(eye.z - ground, 1.0f) / drop;
    return {eye.x + forward.x * distance, eye.y + forward.y * distance, ground};
}

void Simulation::update_lod() {
    const LodSettings& s = setup_.lod;
    // What a refresh found stays until the next one (`stats_` starts empty every tick).
    struct Publish {
        Simulation& sim;
        ~Publish() {
            LodStats& out = sim.stats_.lod;
            const LodStats& kept = sim.lod_stats_;
            out.interests = kept.interests;
            out.changes = kept.changes;
            for (std::size_t t = 0; t < kLodTierCount; ++t) {
                out.tier_count[t] = kept.tier_count[t];
                out.fire_tier_count[t] = kept.fire_tier_count[t];
            }
        }
    } publish{*this};
    LodStats& stats = lod_stats_;
    if (!s.enabled) {
        if (lod_active_) { // switched off while playing: everything is exact again
            for (Mover& m : world_.movers()) {
                m.lod = LodTier::Full;
            }
            for (PersonState& p : persons_.all_mutable()) {
                p.lod_period = 1;
            }
            lod_active_ = false;
        }
        return;
    }
    if (lod_refreshed_ != 0 && tick_ + 1 < lod_refreshed_ + std::max<std::uint32_t>(1, s.refresh_ticks)) {
        return;
    }
    lod_refreshed_ = tick_ + 1;

    // Interests: every view that has told its camera, and the units players own.
    lod_map_.clear();
    for (const auto& [player, view] : views_) {
        if (!view.reported) {
            continue;
        }
        const Vec3 focus = view_focus(view.eye, view.forward, ground_height(view.eye.x, view.eye.y));
        const float away = distance_xy(view.eye, focus) + std::max(0.0f, view.eye.z - focus.z);
        const float scale = std::max(1.0f, away * s.view_scale / std::max(1.0f, s.view_full));
        lod_map_.add({focus, s.view_full * scale, s.view_reduced * scale});
    }
    for (const Mover& m : world_.movers()) {
        if (world_.owner(m.slot) != kNoPlayer && !(world_.flags(m.slot) & kHidden)) {
            lod_map_.add_unit(world_.position(m.slot), s.unit_full, s.unit_reduced);
        }
    }
    stats.interests = static_cast<std::uint32_t>(lod_map_.size());
    lod_active_ = !lod_map_.empty();

    stats.changes = 0;
    stats.tier_count[0] = stats.tier_count[1] = stats.tier_count[2] = 0;
    for (Mover& m : world_.movers()) {
        const LodTier t =
            lod_active_ ? lod_map_.tier_at(world_.position(m.slot), m.lod, s.hysteresis) : LodTier::Full;
        if (t != m.lod) {
            // Nothing to convert: every tier keeps the same state (position, heading, speed,
            // route and its index), the lower ones only step it less exactly.
            m.lod = t;
            ++stats.changes;
        }
        ++stats.tier_count[static_cast<std::size_t>(t)];
    }
    for (PersonState& p : persons_.all_mutable()) {
        const Mover* m = world_.mover(p.id);
        p.lod_period = static_cast<std::uint8_t>(m ? s.period(m->lod) : 1);
    }
    // Fires: the tier of every active fire (hysteresis is not needed: a fire does not move, and
    // the period only changes the step it takes).
    stats.fire_tier_count[0] = stats.fire_tier_count[1] = stats.fire_tier_count[2] = 0;
    fire_.set_lod(
        [&](Vec3 at) -> FireSystem::LodStep {
            const LodTier t = lod_active_ ? lod_map_.tier_at(at) : LodTier::Full;
            ++stats.fire_tier_count[static_cast<std::size_t>(t)];
            return {s.fire_period(t), t == LodTier::Coarse};
        },
        lod_active_ ? s.fire_spread_cycles : 1);
}

// Whether a mover of a lower tier may take longer steps: only while it does nothing but move.
// Anything else (treating, fighting, working a ladder or a hose, a scripted command) is exact,
// and so is a unit in the air, chased, held up by a policeman or carrying.
bool Simulation::lod_steppable(const Mover& m) const {
    if (m.actions.empty() || m.chasing || m.halted_time > 0 || m.loaded_on || m.vehicle ||
        m.params.mover_class == MoverClass::Airplane || m.pulling || m.linked) {
        return false;
    }
    switch (m.actions.front().type) {
    case Action::Type::Move:
    case Action::Type::FollowPath:
    case Action::Type::Wait:
    case Action::Type::ReturnToBase:
        return true;
    default:
        return false;
    }
}

void Simulation::step_mover(Mover& m) {
    if (!lod_active_ || m.lod == LodTier::Full || !lod_steppable(m)) {
        update(m);
        return;
    }
    const std::uint32_t period = setup_.lod.period(m.lod);
    if (period > 1 && (tick_ + m.id.value) % period != 0) {
        ++stats_.lod.skipped;
        return;
    }
    // The step covers every tick since the last one (a mover that arrived on a skipped tick
    // waits at most one period to be told).
    dt_ = base_dt_ * static_cast<float>(period);
    flowing_ = m.lod == LodTier::Coarse && m.vehicle_like();
    update(m);
    flowing_ = false;
    dt_ = base_dt_;
}

// A vehicle of the coarse tier drives its route as a flow: along the road in its lane at a
// share of its top speed, with no collisions, junction claims, overtaking or steering. Same
// route, same index into it, same lane as drive(), so a vehicle that comes back to a finer tier
// carries on from where the flow left it, heading along the road.
bool Simulation::flow(Mover& m) {
    const auto& r = m.route;
    if (r.size() < 2) {
        m.speed = 0;
        return true;
    }
    m.next = std::max<std::uint32_t>(m.next, 1);
    if (m.next >= r.size()) {
        m.speed = 0;
        return true;
    }
    const float dt = dt_;
    const MoverParams& p = m.params;
    ++stats_.lod.flowing;
    const Vec3 pos = world_.position(m.slot);
    const float lane = m.response == Response::LightsAndSiren ? 0.0f : 0.5f;
    const auto offset = [&](std::size_t seg) { return right_of(r[seg].position, r[seg + 1].position); };

    // Where on the route: the segment it is on, and how far along it (never backwards).
    std::size_t seg = m.next - 1;
    const auto along = [&](std::size_t k) {
        const Vec3 a = r[k].position, b = r[k + 1].position;
        const float dx = b.x - a.x, dy = b.y - a.y, len2 = dx * dx + dy * dy;
        return len2 > 0 ? ((pos.x - a.x) * dx + (pos.y - a.y) * dy) / len2 : 1.0f;
    };
    while (seg + 2 < r.size() && along(seg) >= 1) {
        ++seg;
    }
    float t = std::clamp(along(seg), 0.0f, 1.0f);

    // Its sideways place on the road now (it may still be off its lane from exact driving), eased
    // into the lane it should keep.
    const Vec3 a0 = r[seg].position, b0 = r[seg + 1].position;
    const Vec3 centre = lerp(a0, b0, t);
    const Vec3 side = offset(seg);
    float lateral = (pos.x - centre.x) * side.x + (pos.y - centre.y) * side.y;
    const float wanted = r[seg].lane_distance(lane);
    lateral += std::clamp(wanted - lateral, -kFlowLane * dt, kFlowLane * dt);

    // Speed: a share of the top speed, braking for the end of the route.
    float remaining = distance_xy(centre, b0);
    for (std::size_t k = seg + 1; k + 1 < r.size(); ++k) {
        remaining += distance_xy(r[k].position, r[k + 1].position);
    }
    const float top = p.max_speed * setup_.lod.flow_speed;
    float target = std::min(top, std::sqrt(2 * p.deceleration * std::max(0.0f, remaining - 20)));
    m.speed = m.speed < target ? std::min(target, m.speed + p.acceleration * dt)
                               : std::max(target, m.speed - p.deceleration * dt);
    if (m.speed < 0) {
        m.speed = 0; // the flow does not back up
    }

    // Advance along the polyline, never past its end.
    const float advanced = std::min(m.speed * dt, remaining);
    float step = advanced;
    while (step > 0) {
        const float len = distance_xy(r[seg].position, r[seg + 1].position);
        const float left = len * (1 - t);
        if (step <= left || seg + 2 >= r.size()) {
            t = len > 0 ? std::min(1.0f, t + step / len) : 1.0f;
            step = 0;
        } else {
            step -= left;
            ++seg;
            t = 0;
        }
    }
    const Vec3 a = r[seg].position, b = r[seg + 1].position;
    Vec3 next = lerp(a, b, t) + right_of(a, b) * lateral;
    if (r[seg].ground) {
        next.z = ground_height(next.x, next.y);
    } else { // a street at grade is drawn on the terrain; a bridge has its own height
        const float road = a.z + (b.z - a.z) * t, terrain = terrain_height(next.x, next.y);
        next.z = std::abs(road - terrain) > 80 ? road : terrain;
    }
    const float heading = heading_to(a, b);
    m.next = static_cast<std::uint32_t>(seg + 1);
    m.heading = wrap_angle(m.heading + std::clamp(wrap_angle(heading - m.heading),
                                                  -std::abs(m.speed) / p.turn_radius * dt,
                                                  std::abs(m.speed) / p.turn_radius * dt));
    m.lane_offset = 0; // the sideways place is the vehicle's own now
    m.lane_target = 0;
    place(m, next);
    world_.set_rotation(m.slot, rotation_z(m.heading));
    world_.set_flags(m.slot, world_.flags(m.slot) | kUpright);
    // The state exact driving would keep, so that it does not read a flow as a jam.
    m.jam_time = 0;
    m.blocked_time = 0;
    m.reverse_time = 0;
    m.stuck_time = 0;
    m.ghost_time = 0;
    m.overtake_time = 0;

    if (remaining - advanced <= kFlowArrive) {
        m.speed = 0;
        return true;
    }
    return false;
}

} // namespace oe::sim
