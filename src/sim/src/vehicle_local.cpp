// Local driving of road vehicles (docs/sim.md "Vehicles: local driving"): what lies on the lane
// ahead, the sideways shift that keeps the body clear of it, the gap to the vehicle ahead along
// the lane, sliding past a corner the body would graze, and who gives way in a deadlock.
// OpenEmery's own design; the numbers are choices, not measurements of the original.
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"
#include "vehicle_geometry.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace oe::sim {

namespace {

constexpr float kHardMargin = 0;    // the footprint itself: what collides() refuses
constexpr float kSoftMargin = 30;   // kept clear when there is room
constexpr float kStandingSpeed = 30; // a slower vehicle is something to drive round
constexpr float kLaneCheck = 0.15f;  // seconds between looks at the lane
constexpr float kShiftHold = 1.2f;   // seconds a chosen shift is kept before trying the lane again

struct Other {
    Vec3 position;
    float heading = 0, speed = 0;
    const MoverParams* params = nullptr;
};

} // namespace

void Simulation::LanePath::put(Vec3 q) {
    if (n == kMax) {
        return;
    }
    if (n > 0) {
        const float d = distance_xy(pts[n - 1], q);
        if (d < 1e-3f) {
            return;
        }
        s[n] = s[n - 1] + d;
    } else {
        s[0] = 0;
    }
    pts[n++] = q;
}

Vec3 Simulation::LanePath::at(float along) const {
    if (n == 0) {
        return {};
    }
    if (along <= 0 || n == 1) {
        return pts[0];
    }
    const auto it = std::upper_bound(s.begin(), s.begin() + static_cast<std::ptrdiff_t>(n), along);
    const std::size_t i = static_cast<std::size_t>(it - s.begin());
    if (i >= n) {
        return pts[n - 1];
    }
    const float len = s[i] - s[i - 1];
    return lerp(pts[i - 1], pts[i], len > 0 ? (along - s[i - 1]) / len : 0.0f);
}

Vec3 Simulation::LanePath::direction_at(float along) const {
    if (n < 2) {
        return {1, 0, 0};
    }
    const auto it = std::upper_bound(s.begin(), s.begin() + static_cast<std::ptrdiff_t>(n), std::max(along, 0.0f));
    std::size_t i = static_cast<std::size_t>(it - s.begin());
    i = std::clamp<std::size_t>(i, 1, n - 1);
    const Vec3 a = pts[i - 1], b = pts[i];
    const float len = std::max(distance_xy(a, b), 1e-3f);
    return {(b.x - a.x) / len, (b.y - a.y) / len, 0};
}

float Simulation::LanePath::lateral(Vec3 q, float& along, Vec3& tangent) const {
    along = 0;
    tangent = {1, 0, 0};
    if (n < 2) {
        return 0;
    }
    float best = 1e30f, best_signed = 0;
    for (std::size_t i = 1; i < n && s[i - 1] < 900; ++i) {
        const Vec3 a = pts[i - 1], b = pts[i];
        const float dx = b.x - a.x, dy = b.y - a.y, len2 = dx * dx + dy * dy;
        if (len2 <= 0) {
            continue;
        }
        const float t = std::clamp(((q.x - a.x) * dx + (q.y - a.y) * dy) / len2, 0.0f, 1.0f);
        const float px = a.x + dx * t, py = a.y + dy * t;
        const float d2 = (q.x - px) * (q.x - px) + (q.y - py) * (q.y - py);
        if (d2 < best) {
            best = d2;
            const float len = std::sqrt(len2);
            tangent = {dx / len, dy / len, 0};
            along = s[i - 1] + t * len;
            // + right of the way along the polyline
            best_signed = -(tangent.x * (q.y - py) - tangent.y * (q.x - px));
        }
    }
    return best_signed;
}

Simulation::LaneProbe Simulation::probe_lane(const Mover& m, const LanePath& lane, float shift, float reach,
                                             bool traffic_too, const std::vector<ObjectId>& touched) const {
    LaneProbe out;
    if (lane.n < 2) {
        return out;
    }
    reach = std::min(reach, lane.length());
    if (reach <= 1) {
        return out;
    }
    const Vec3 here = world_.position(m.slot);
    const float hl = m.params.length * 0.5f;
    const float hw = m.params.width * 0.5f;
    const float step = std::clamp(hl * 0.6f, 40.0f, 90.0f);
    // With a siren, traffic is judged at the speed it wants to drive: behind a car it has slowed
    // for, its own speed would never bring it there.
    const bool responding = traffic_too && !m.chasing && m.siren_call();
    const float speed = std::max({std::abs(m.speed), 150.0f, responding ? m.params.max_speed * 0.7f : 0.0f});
    const Vec3 my_fwd{std::cos(m.heading), std::sin(m.heading), 0};
    // The shift is reached gradually, over the distance drive() takes for it (lane_shift_slope),
    // so the body is angled to the lane by at most that much while it moves over.
    const float delta = shift - m.lane_offset;
    const float ramp = std::max(step, std::abs(delta) / lane_shift_slope(m));

    // The car a pursuer is after is followed (gap_ahead), not driven round.
    const ObjectId quarry =
        !m.actions.empty() && m.actions.front().type == Action::Type::Pursue ? m.actions.front().other : ObjectId{};
    // The vehicles that can be in the way, gathered once.
    std::array<Other, 32> others;
    std::size_t count = 0;
    for_each_vehicle_near(lane.at(reach * 0.5f), [&](const Mover& o) {
        if (count == others.size() || o.id == m.id || o.id == quarry || tows(m, o.id)) {
            return;
        }
        const Vec3 op = world_.position(o.slot);
        if (std::abs(op.z - here.z) > 300) {
            return;
        }
        const Vec3 rel = op - here;
        const float along = rel.x * my_fwd.x + rel.y * my_fwd.y;
        const float same = std::cos(o.heading - m.heading);
        const bool standing = std::abs(o.speed) < kStandingSpeed;
        // Followers and those beside it going the same way are the collision check's business;
        // a queue ahead is followed (gap_ahead), not driven round, except on a siren call.
        // Keep parked cars alongside in the probe until our rear clears them.
        if (same > 0.5f && !o.actions.empty() && (along < hl || (!responding && o.queued))) {
            return;
        }
        // Crossing traffic is waited for, not swerved round.
        if (responding && !standing && std::abs(same) < 0.5f) {
            return;
        }
        if (!standing && !traffic_too) {
            return;
        }
        others[count++] = {op, o.heading, standing ? 0.0f : o.speed, &o.params};
    });

    // A mission can dispatch a staged unit along an approach road outside
    // the playable area. Its starting terrain is no obstacle to driving in.
    const bool arriving = !grid_.empty() && grid_.reaches_outside(here, m.heading, hl, hw);
    const auto clear = [&](Vec3 c, float heading, float margin, float time) {
        Obstacle box;
        box.x = c.x;
        box.y = c.y;
        box.heading = heading;
        box.half_length = hl + margin * 0.5f;
        box.half_width = hw + margin;
        box.z_min = c.z + 30;
        box.z_max = c.z + 150;
        if (!grid_.empty()) {
            const bool center_passable = shift == 0 && margin == kHardMargin &&
                                         grid_.passable(m.params.mover_class, c.x, c.y);
            const float cs = std::cos(heading), sn = std::sin(heading);
            for (const float al : {-0.9f, 0.9f}) {
                for (const float ac : {-1.0f, 1.0f}) {
                    const float x = c.x + cs * al * hl - sn * ac * box.half_width;
                    const float y = c.y + sn * al * hl + cs * ac * box.half_width;
                    if (grid_.passable(m.params.mover_class, x, y)) continue;
                    const auto cell = grid_.cell_at(x, y);
                    if (center_passable && cell && grid_.water_cell(*cell)) continue;
                    if (!arriving || !cell || grid_.type_of_cell(*cell) != NavGrid::kOutside) return false;
                }
            }
        }
        if (!static_obstacles_.empty() && static_obstacles_.blocked(box, &touched)) {
            return false;
        }
        for (std::size_t i = 0; i < count; ++i) {
            const Other& o = others[i];
            const Vec3 at = o.position + Vec3{std::cos(o.heading), std::sin(o.heading), 0} * (o.speed * time);
            if (overlaps(box, vehicle_box(at, o.heading, *o.params))) {
                return false;
            }
        }
        return true;
    };

    // Include the end even on a short approach to a fence or a parked car.
    for (float s = std::min(step, reach); s <= reach; s = std::min(s + step, reach)) {
        const Vec3 dir = lane.direction_at(s);
        const float u = std::clamp(s / ramp, 0.0f, 1.0f);
        // The path carries lane_offset already; the rest of the shift eases in (smoothstep).
        const float lateral = delta * (u * u * (3 - 2 * u));
        const Vec3 c = lane.at(s) + Vec3{dir.y, -dir.x, 0} * lateral;
        // The body is turned as the car moves over, not parallel to the lane: tested as it will
        // stand, so a corner swung into a hedge or a planter is seen. + right is - yaw.
        const float slope = u < 1 ? delta * 6 * u * (1 - u) / ramp : 0.0f;
        const float heading = std::atan2(dir.y, dir.x) - std::atan(slope);
        const float time = s / speed;
        if (out.soft > 1e29f && !clear(c, heading, kSoftMargin, time)) {
            out.soft = std::max(0.0f, s - step);
            if (!clear(c, heading, kHardMargin, time)) {
                out.hard = out.soft;
                return out;
            }
        } else if (out.soft < 1e29f && !clear(c, heading, kHardMargin, time)) {
            out.hard = std::max(0.0f, s - step);
            return out;
        }
        if (s >= reach) break;
    }
    return out;
}

void Simulation::choose_lane_shift(Mover& m, const LanePath& lane, float left, float right, bool traffic_too) {
    m.lane_check -= dt_;
    if (m.lane_check > 0) {
        if (m.lane_free < 1e29f) {
            m.lane_free = std::max(0.0f, m.lane_free - std::abs(m.speed) * dt_); // come that much nearer
        }
        return;
    }
    m.lane_check = kLaneCheck;
    // The lane path already carries m.lane_offset; shifts are absolute offsets like lane_target.
    const float reach = std::clamp(std::abs(m.speed) * 1.6f + m.params.length, 750.0f, 1200.0f);
    std::vector<ObjectId> touched;
    if (!static_obstacles_.empty()) {
        const auto box = vehicle_box(world_.position(m.slot), m.heading, m.params);
        static_obstacles_.near(box.x, box.y, box.half_length + box.half_width, [&](const Obstacle& o) {
            if (overlaps(box, o)) {
                touched.push_back(o.id);
            }
        });
    }
    // With a siren, moving and queued traffic steers the choice of shift, but only what stands
    // sets the free way: a car ahead that cannot be passed is followed, not braked for as a wall.
    const bool responding = traffic_too && !m.chasing && m.siren_call();
    const auto free_way = [&](float shift, const LaneProbe& probe, float length) {
        return responding ? probe_lane(m, lane, shift, length, false, touched).hard : probe.hard;
    };
    const float keep = std::clamp(m.lane_target, -left, right);
    // Back to the lane itself once the hold is over and it is clear.
    if (keep != 0 && m.lane_hold <= 0) {
        const LaneProbe home = probe_lane(m, lane, 0, reach, traffic_too, touched);
        if (home.soft >= reach) {
            m.lane_target = 0;
            m.lane_free = free_way(0, home, reach);
            return;
        }
    }
    const LaneProbe now = probe_lane(m, lane, keep, reach, traffic_too, touched);
    if (now.soft >= reach) {
        // The hold set when the shift was chosen runs out as it drives; keeping the shift does
        // not renew it, or a car once moved over never went back to its lane.
        m.lane_target = keep;
        m.lane_free = now.hard;
        return;
    }
    // Something on the lane: try shifts either way, nearest first.
    static constexpr std::array<float, 14> kSteps{20, -20, 40, -40, 70, -70, 100, -100, 140, -140, 190, -190, 250, -250};
    const auto cost = [&](float shift, const LaneProbe& probe) {
        float c = std::abs(shift) * 0.4f + std::abs(shift - keep) * 0.6f;
        if (probe.hard < reach) {
            c += (reach - probe.hard) * 4;
        }
        if (probe.soft < reach) {
            c += reach - probe.soft;
        }
        return c;
    };
    float best = keep, best_cost = cost(keep, now);
    LaneProbe best_probe = now;
    // The gap between the last two trial shifts can be wider than the
    // clearance left beside a parked car. Try each lane limit once.
    float last_left = keep, last_right = keep;
    for (const float d : kSteps) {
        const float shift = std::clamp(keep + d, -left, right);
        float& last = d < 0 ? last_left : last_right;
        if (shift == last) continue;
        last = shift;
        const LaneProbe probe = probe_lane(m, lane, shift, reach, traffic_too, touched);
        const float c = cost(shift, probe);
        if (c < best_cost) {
            best = shift;
            best_cost = c;
            best_probe = probe;
            if (probe.soft >= reach && std::abs(d) <= 40) {
                break; // a small shift clears it: good enough
            }
        }
    }
    if (best != keep) {
        ++driving_stats_.lane_shifts;
    }
    m.lane_target = best;
    m.lane_hold = best != 0 ? kShiftHold : 0;
    m.lane_free = free_way(best, best_probe, reach);
}

bool Simulation::slide_step(const Mover& m, Vec3 pos, float& heading, Vec3& next, float direction,
                            float max_turn) const {
    const float step = distance_xy(pos, next);
    if (step < 1e-3f) {
        return false;
    }
    // Turning a little more or less, or easing sideways off a kerb or a corner: smallest first.
    struct Try {
        float turn, side;
    };
    static constexpr std::array<Try, 14> kTries{{{0.03f, 0}, {-0.03f, 0}, {0, 3}, {0, -3}, {0.07f, 0}, {-0.07f, 0},
                                                 {0, 6}, {0, -6}, {0.12f, 3}, {-0.12f, -3}, {0.12f, -3},
                                                 {-0.12f, 3}, {0, 10}, {0, -10}}};
    // Only as much as the wheels allow for this step: a car does not crab sideways or spin on the
    // spot, so a nearly standing car cannot wriggle out of a box by sliding.
    const float max_extra = step / std::max(m.params.length * 0.4f, 40.0f);
    const float max_side = step * 0.3f;
    for (const Try& t : kTries) {
        if (std::abs(t.turn) > max_turn + 0.12f || std::abs(t.turn) > max_extra) {
            continue;
        }
        const float side = std::clamp(t.side, -max_side, max_side);
        if (t.turn == 0 && side == 0) {
            continue;
        }
        const float h = wrap_angle(heading + t.turn);
        Vec3 n = pos + Vec3{std::cos(h), std::sin(h), 0} * (step * direction);
        n = n + Vec3{std::sin(h), -std::cos(h), 0} * side; // + right
        n.z = next.z;
        if (!collides(m, pos, n, h)) {
            heading = h;
            next = n;
            return true;
        }
    }
    return false;
}

int Simulation::drive_priority(const Mover& m) const {
    int p = 0;
    if (m.chasing) {
        p += 400;
    }
    if (m.response == Response::LightsAndSiren) {
        p += 300;
    } else if (m.response != Response::None) {
        p += 100;
    }
    if (is_player_unit(m.id)) {
        p += 100;
    }
    if (!m.traffic) {
        p += 20;
    }
    return p;
}

Simulation::Gap Simulation::gap_ahead(const Mover& m, const LanePath* lane) const {
    // The way ahead as a polyline from the vehicle's centre (along the lane where there is one, so
    // a vehicle round a bend is seen and one in the next lane of a bend is not); a vehicle whose
    // footprint comes within the clearance of it is in the way.
    const Vec3 p = world_.position(m.slot);
    const Vec3 fwd{std::cos(m.heading), std::sin(m.heading), 0};
    const float probe = m.params.length * 0.5f + kVehicleLookAhead;
    std::array<Vec3, 14> way;
    std::array<float, 14> way_s{};
    std::size_t ways = 0;
    way[ways++] = p;
    if (lane && lane->n >= 2 && distance_xy(lane->pts[0], p) < 300) {
        // From the centre to the lane, then along it.
        float along = 0;
        Vec3 tangent;
        (void)lane->lateral(p, along, tangent);
        for (float s = along + 80; ways + 1 < way.size() && way_s[ways - 1] < probe; s += 120) {
            const Vec3 q = lane->at(s);
            const float d = distance_xy(way[ways - 1], q);
            if (d < 1) {
                break; // the end of the lane
            }
            way_s[ways] = way_s[ways - 1] + d;
            way[ways++] = q;
        }
    }
    if (ways == 1 || way_s[ways - 1] < probe) {
        const Vec3 last = way[ways - 1];
        const Vec3 dir = ways >= 2 ? (way[ways - 1] - way[ways - 2]) *
                                         (1 / std::max(1.0f, distance_xy(way[ways - 2], way[ways - 1])))
                                   : fwd;
        const float rest = probe - way_s[ways - 1];
        way[ways] = last + dir * std::max(rest, 1.0f);
        way_s[ways] = way_s[ways - 1] + std::max(rest, 1.0f);
        ++ways;
    }
    Gap gap;
    if (m.phasing_time >= 0) {
        return gap; // getting unstuck: nothing is in the way
    }
    for_each_vehicle_near(p, [&](const Mover& o) {
        if (o.id == m.id || tows(m, o.id)) {
            return;
        }
        const Vec3 op = world_.position(o.slot);
        const Vec3 rel = op - p;
        if (std::abs(rel.z) > 300) {
            return; // on a bridge above or a road below
        }
        const auto [c, d] = spine(op, o.heading, o.params);
        const float clearance = (m.params.width + o.params.width) * 0.5f;
        for (std::size_t i = 1; i < ways; ++i) {
            const Vec3 a = way[i - 1], b = way[i];
            if (segment_distance(a, b, c, d) >= clearance) {
                continue;
            }
            const float len = std::max(distance_xy(a, b), 1e-3f);
            const Vec3 dir{(b.x - a.x) / len, (b.y - a.y) / len, 0};
            // Distance along the way to the nearest end of its footprint.
            const float ac = (c.x - a.x) * dir.x + (c.y - a.y) * dir.y;
            const float ad = (d.x - a.x) * dir.x + (d.y - a.y) * dir.y;
            if (i == 1 && std::max(ac, ad) <= 0) {
                return; // behind
            }
            const float ahead = way_s[i - 1] + std::max(0.0f, std::min(ac, ad));
            const float g = ahead - m.params.length * 0.5f - o.params.width * 0.5f;
            if (g < 0) {
                // Already alongside: in the way only if going on brings the two closer.
                const auto [sa, sb] = spine(p, m.heading, m.params);
                const Vec3 step = fwd * 50;
                if (segment_distance(sa + step, sb + step, c, d) >= segment_distance(sa, sb, c, d) - 1) {
                    return;
                }
            }
            if (g < gap.distance) {
                const float across = std::abs(std::sin(o.heading - std::atan2(dir.y, dir.x)));
                gap.distance = g;
                gap.heading = o.heading;
                gap.speed = o.speed;
                gap.id = o.id;
                gap.parked = o.actions.empty();
                gap.queued = o.queued && !o.actions.empty();
                const Vec3 from_a = op - a;
                gap.side = from_a.x * dir.y - from_a.y * dir.x;
                gap.half_extent = (o.params.width * (1 - across) + o.params.length * across) * 0.5f;
            }
            return;
        }
    });
    return gap;
}

} // namespace oe::sim
