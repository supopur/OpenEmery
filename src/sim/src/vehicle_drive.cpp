#include "oe/sim/simulation.hpp"
#include "simulation_names.hpp"
#include "movement_rules.hpp"
#include "oe/sim/vec.hpp"
#include "vehicle_geometry.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace oe::sim {

using detail::equal_ci;
using detail::kPhaseTime;
using detail::kReverseReach;
using detail::kTurnRadius;
using detail::kGiveUpTime;
using detail::kGiveUpMin;
using detail::kGiveUpMax;
using detail::kEntryLane;
using detail::occupied_getaway;

namespace {

constexpr float kJamTime = 20;           // seconds hardly moving before passing through (gridlock, last resort)
constexpr float kGrip = kDefaultCornerGrip; // sideways acceleration on curves, units/s^2
constexpr float kChaseGrip = 900;        // the same in a chase: harder on the tyres
constexpr float kCreep = 60;             // speed up to something on the lane that may yet be passed
constexpr float kTrackGain = 2.5f;       // lane following: how hard the front is steered back onto the lane
constexpr float kMakeWayLimit = 20;      // seconds traffic stands for a siren before creeping on
constexpr float kGhostTime = 3;          // seconds of passing through a driving blocker

// A route can carry an authored lane, plus a temporary shift around an obstacle.
struct RouteLane {
    const Mover& m;
    float lane;
    std::size_t seg;
    std::size_t stop; // first manoeuvre or end of route

    Vec3 point(std::size_t index, float t) const {
        const Vec3 a = m.route[index].position, b = m.route[index + 1].position;
        return lerp(a, b, t) + right_of(a, b) * (m.route[index].lane_distance(lane) + m.lane_offset);
    }

    // Returns the last rounded waypoint. The speed check continues from there
    // using the original route when the braking distance exceeds the curve.
    std::size_t round_corners(auto& lane_path, float t_now, float turn_radius, float lane_reach) const {
        const auto& r = m.route;
        std::size_t lane_last = seg;
        auto put = [&](Vec3 q) { lane_path.put(q); };
        Vec3 last = point(seg, t_now);
        put(last);
        float along = 0;
        for (std::size_t k = seg + 1;
             k < stop && along < lane_reach && lane_path.n + 12 < lane_path.kMax; ++k) {
            lane_last = k;
            const Vec3 node = r[k].position;
            const auto [corner, d1, angle] = lane_corner(r, k, lane, m.lane_offset);
            if (angle == 0) {
                along += distance_xy(last, corner);
                put(corner);
                last = corner;
                continue;
            }
            const Vec3 normal = right_of(node, r[k + 1].position);
            const Vec3 d2{-normal.y, normal.x, 0};
            // The rounding: tangent points at turn_radius * tan(angle / 2) either side, no further
            // than what is left of the leg behind (from the last point) and half the leg ahead.
            const float next_len = distance_xy(node, r[k + 1].position);
            const float room_in = (corner.x - last.x) * d1.x + (corner.y - last.y) * d1.y;
            if (room_in <= 1) {
                continue; // already past this corner's crossing (in the junction): on to the next leg
            }
            const float tangent = std::min({turn_radius * std::tan(std::min(std::abs(angle), 2.6f) * 0.5f),
                                            room_in, next_len * 0.5f});
            const Vec3 a = corner - d1 * tangent, b = corner + d2 * tangent;
            const int steps = std::clamp(static_cast<int>(std::abs(angle) / 0.2f), 2, 8);
            for (int i = 0; i <= steps; ++i) { // a quadratic curve through the corner: near an arc
                const float u = static_cast<float>(i) / static_cast<float>(steps);
                const Vec3 q = a * ((1 - u) * (1 - u)) + corner * (2 * u * (1 - u)) + b * (u * u);
                along += distance_xy(last, q);
                put(q);
                last = q;
            }
        }
        if (along < lane_reach) {
            const Vec3 at = point(stop - 1, 1);
            put(at);
            if (stop + 1 < r.size()) {
                const float on = std::isfinite(r[stop].heading) ? r[stop].heading
                                                                : heading_to(r[stop - 1].position, r[stop].position);
                put(at + Vec3{std::cos(on), std::sin(on), 0} * 600.0f);
            }
        }
        return lane_last;
    }

    float corner_speed(const auto& lane_path, std::size_t lane_last, Vec3 pos, bool following_path,
                       float turn_radius, float top, float decel, float brake) const {
        const auto& r = m.route;
        const auto& p = m.params;
        const bool chasing = m.chasing;
        // Sideways grip: the speed a curve allows is sqrt(grip * radius). A chase drives harder.
        const float own_grip = m.handling.corner_grip > 0 ? m.handling.corner_grip : kGrip;
        const float grip = chasing ? own_grip * (kChaseGrip / kGrip) : own_grip;
        // The one-unit rounding radius on map paths would make even a gentle bend look
        // like a hairpin to the grip calculation. Use the authored angles below instead.
        float corner_limit = 1e30f;
        for (std::size_t i = 1; !following_path && i + 1 < lane_path.n; ++i) {
            const Vec3 a = lane_path.pts[i - 1], b = lane_path.pts[i], c = lane_path.pts[i + 1];
            const float turn = std::abs(wrap_angle(heading_to(b, c) - heading_to(a, b)));
            if (turn < 0.02f) {
                continue;
            }
            const float arc = 0.5f * (distance_xy(a, b) + distance_xy(b, c));
            const float bend = std::max(arc / turn, turn_radius * 0.5f);
            float v = std::sqrt(grip * bend);
            if (turn > 0.35f) {
                v = std::min(v, top * std::clamp(1 - turn / (chasing ? 2.4f : 2.0f), chasing ? 0.3f : 0.2f, 1.0f));
            }
            const float s = std::max(0.0f, lane_path.s[i] - p.length * 0.25f);
            corner_limit = std::min(corner_limit, std::sqrt(v * v + 2 * decel * s));
        }
        // All map path corners, or the route beyond the rounded lane's reach.
        {
            float remaining = following_path ? distance_xy(pos, point(seg, 1)) : lane_path.length();
            const auto first = following_path ? seg + 1 : lane_last + 1;
            for (std::size_t k = first; k < stop && remaining < brake; ++k) {
                const Vec3 a = r[k - 1].position, b = r[k].position, c = r[k + 1].position;
                const float turn = std::abs(wrap_angle(heading_to(b, c) - heading_to(a, b)));
                float v = top * std::clamp(1 - turn / (chasing ? 2.4f : 2.0f), chasing ? 0.3f : 0.2f, 1.0f);
                if (!following_path) {
                    v = std::min(v, std::sqrt(grip * turn_radius / std::max(0.3f, turn) * 1.5f));
                }
                corner_limit = std::min(corner_limit, std::sqrt(v * v + 2 * decel * remaining));
                remaining += distance_xy(b, c);
            }
        }

        return corner_limit;
    }
};

} // namespace

bool Simulation::drive(Mover& m) {
    m.running = false;
    if (m.planning) {
        // Hold the pose used by the search, but don't discard forward momentum
        // on a local redirect. Other jobs already stop in submit_plan().
        m.speed = std::max(0.0f, m.speed - m.params.deceleration * dt_);
        return false;
    }
    auto& r = m.route;
    if (r.size() < 2 || m.next >= r.size()) {
        m.speed = 0;
        return true;
    }
    const bool track = !m.actions.empty() && m.actions.front().assigned_track;
    const bool afloat = m.params.mover_class == MoverClass::Boat || m.params.mover_class == MoverClass::Ship;
    if (track || afloat) {
        // Follow the track or water corridor exactly. Car steering cuts
        // across narrow banks and ground alignment sinks boats to the riverbed.
        Vec3 pos = world_.position(m.slot);
        float speed = m.object_path_speed > 0 ? m.object_path_speed : m.params.max_speed;
        const bool steer = afloat && !track;
        if (steer) {
            Vec3 travel = r[m.next].position - pos;
            travel.z = 0;
            speed *= water_speed_factor(travel);
            // Slow for the end of the run and for changes between reverse and forward.
            if (m.next + 1 == r.size() || (m.next > 0 && r[m.next - 1].gear != r[m.next].gear)) {
                speed = std::min(speed, std::sqrt(2 * m.params.deceleration * length_xy(travel)));
            }
        }
        m.speed = track ? speed : std::min(speed, std::max(m.speed, 0.f) + m.params.acceleration * dt_);
        float remaining = m.speed * dt_;
        const float old_heading = m.heading;
        const auto old_next = m.next;
        while (m.next < r.size()) {
            const Vec3 to = r[m.next].position;
            const float length = distance_xy(pos, to);
            const bool reverse = steer && m.next > 0 && r[m.next - 1].gear < 0;
            if (length > 0) {
                const float desired = reverse ? heading_to(to, pos) : heading_to(pos, to);
                if (steer) {
                    const float turn = wrap_angle(desired - old_heading);
                    const float limit = detail::kVehicleTurnRate * dt_;
                    m.heading = wrap_angle(old_heading + std::clamp(turn, -limit, limit));
                    if (std::abs(turn) > limit) {
                        // Rotate at the waypoint instead of cutting the bank on a tight corner.
                        m.speed = 0;
                        break;
                    }
                } else {
                    m.heading = desired;
                }
            }
            if (length > remaining) {
                pos = lerp(pos, to, remaining / length);
                break;
            }
            pos = to;
            remaining -= length;
            ++m.next;
            if (steer && reverse && (m.next == r.size() || r[m.next - 1].gear >= 0)) {
                m.speed = 0;
                break;
            }
            if (steer) break; // take the next turn at the corner itself
        }
        if (track && world_.kind(m.slot) == ObjectKind::Person) {
            if (const auto* person = persons_.find(m.id); person && person->drowning())
                pos.z = water_height(pos.x, pos.y).value_or(pos.z);
        }
        if (steer) {
            pos.z = water_height(pos.x, pos.y).value_or(pos.z);
            if (vessel_hits_shore(m, pos, old_heading, m.heading)) {
                m.speed = 0;
                m.heading = old_heading;
                const Vec3 at = world_.position(m.slot);
                // A bow flush against the quay cannot swing around. Back off once before
                // turning away, checking the new leg on the same water grid as the route.
                if (old_next == 1 && r.front().gear >= 0 && distance_xy(at, pos) < 0.01f) {
                    const Vec3 forward{std::cos(old_heading), std::sin(old_heading), 0};
                    const Vec3 delta = r[1].position - at;
                    Vec3 back = at - forward * (m.params.width * 0.5f + 1);
                    back.z = water_height(back.x, back.y).value_or(at.z);
                    const auto cls = m.params.mover_class;
                    if (delta.x * forward.x + delta.y * forward.y < 0 &&
                        grid_.line_passable(cls, at, back) && grid_.line_passable(cls, back, r[1].position) &&
                        vessel_fits(m, back, old_heading) && !vessel_hits_shore(m, back, old_heading, old_heading)) {
                        r.front().gear = -1;
                        r.insert(r.begin() + 1, Waypoint{back, 0, false});
                        m.next = 1;
                        return false;
                    }
                }
                // A stop at a fixed quay is not arrival at the water exit.
                finish_action(m, false);
                return false;
            }
            if (vessel_must_wait(m, pos, old_heading)) {
                m.speed = 0;
                m.heading = old_heading;
                m.next = old_next;
                if (m.blocked_time >= 5) {
                    // Opposing boats must both make room. Otherwise one drives
                    // forward into the exact space the other backed out of.
                    if (auto* other = world_.mover(m.blocker);
                        other && other->blocker == m.id && other->blocked_time > 0) {
                        detour_vessel(*other);
                        other->blocked_time = 0;
                    }
                    detour_vessel(m);
                    m.blocked_time = 0;
                }
                return false;
            }
        }
        place(m, pos);
        world_.set_rotation(m.slot, rotation_z(m.heading));
        if (m.next == r.size()) m.speed = 0;
        return m.next == r.size();
    }
    const bool joining = !m.actions.empty() && m.actions.front().type == Action::Type::Move &&
                         m.actions.front().mode == kRoadEntry;
    // Two units dispatched together can have intersecting turns out of the same
    // staging area. Let one clear the approach before the other starts its turn.
    if (joining && m.next == 1 && m.speed == 0 && m.actions.front().timer < 8) {
        bool wait = false;
        const Vec3 here = world_.position(m.slot);
        for_each_vehicle_near(here, [&](const Mover& other) {
            if (other.id.value >= m.id.value || other.actions.empty() || other.route.empty()) return;
            const auto& action = other.actions.front();
            if (action.type == Action::Type::Move && action.mode == kRoadEntry &&
                distance_xy(other.route.back().position, r.back().position) < m.params.length &&
                distance_xy(world_.position(other.slot), here) < m.params.length + other.params.length) {
                wait = true;
            }
        });
        if (wait) {
            m.actions.front().timer += dt_;
            return false;
        }
    }
    m.recovery_delay = std::max(0.0f, m.recovery_delay - dt_);
    if (m.next > 0 && r[m.next - 1].gear != 0) {
        return manoeuvre(m);
    }
    Vec3 pos = world_.position(m.slot);
    const float dt = dt_;
    const MoverParams& p = m.params;
    // Chasing and being chased: faster, harder on the pedals, no waiting at junctions.
    const bool chasing = m.chasing;
    float top = p.max_speed * (chasing ? m.boost : 1.0f);
    // The map's own traffic drives as fast as a drawn road allows, not as the slower speeds of the prototypes.
    if (m.traffic && !chasing && m.next > 0 && m.next <= m.route.size()) {
        const auto& here = m.route[m.next - 1].lanes;
        if (here.known && here.limit > 0) top = std::max(top, here.limit);
    }
    const float accel = p.acceleration * (chasing ? 1.6f : 1.0f);
    const float decel = p.deceleration * (chasing ? 1.4f : 1.0f);
    // Keep map paths as drawn instead of rounding junctions by the usual turning circle.
    const bool entering = !m.actions.empty() && m.actions.front().type == Action::Type::Move &&
                          m.actions.front().mode == kEntryLane;
    const bool following_path =
        entering || joining || (!m.actions.empty() && m.actions.front().type == Action::Type::FollowPath);
    const bool evading = chasing && !m.actions.empty() && m.actions.front().type == Action::Type::Evade;
    const float radius = std::isfinite(p.turn_radius) && p.turn_radius > 0 ? p.turn_radius : kTurnRadius;
    const float turn_radius = following_path ? 1.0f : radius * (evading ? 0.6f : chasing ? 0.75f : 1.0f);
    const float wheelbase = std::max(p.length * 0.6f, 100.0f);
    // Keep authored corners sharp but bound the yaw by the distance rolled.
    const float steering_radius = following_path ? wheelbase * 0.6f : turn_radius;
    // The local planner keeps vehicles that drive by themselves clear of what is on the lane
    // (vehicle_local.cpp). Map-path traffic follows its path as drawn.
    const MoverClass cls = p.mover_class;
    const bool local = !following_path && !m.traffic && m.id && cls != MoverClass::Boat &&
                       cls != MoverClass::Ship && cls != MoverClass::Airplane;

    // Lane: right-hand lane normally (also a car on the run), the middle when responding with
    // siren or pursuing, the oncoming lane while overtaking.
    float lane = kUsualLane;
    // Overtaking lasts until the overtaken vehicle is behind, unless traffic comes the other way.
    if (m.overtake_time > 0 && m.overtaken) {
        if (const Mover* o = world_.mover(m.overtaken); o && o->slot < world_.size()) {
            const Vec3 rel = world_.position(o->slot) - pos;
            const float along = rel.x * std::cos(m.heading) + rel.y * std::sin(m.heading);
            if (along > -(p.length + o->params.length) * 0.5f - 150 &&
                oncoming_clear(m, 500, r[std::clamp<std::size_t>(m.next, 1, r.size() - 1) - 1].half_width, o->id)) {
                m.overtake_time = std::max(m.overtake_time, 0.5f);
            }
        }
    }
    // A siren stays out while there is another slow one to pass on its right: the whole queue.
    if (m.overtake_time > 0 && m.siren_call() && !m.chasing && m.next > 0 && m.next < r.size()) {
        const float half_width = r[m.next - 1].half_width;
        ObjectId next_one;
        float nearest = 600;
        for_each_vehicle_near(pos, [&](const Mover& o) {
            const Vec3 rel = world_.position(o.slot) - pos;
            const float along = rel.x * std::cos(m.heading) + rel.y * std::sin(m.heading);
            const float side = (rel.x * std::sin(m.heading) - rel.y * std::cos(m.heading)) * r[m.next - 1].lanes.hand(); // + kerb
            if (o.id != m.id && !tows(m, o.id) && along > 0 && along < nearest && side > 0 && side <= half_width &&
                std::abs(o.speed) < p.max_speed * 0.6f && std::cos(o.heading - m.heading) > 0.7f) {
                nearest = along;
                next_one = o.id;
            }
        });
        if (next_one && oncoming_clear(m, 500, half_width, next_one)) {
            m.overtaken = next_one;
            m.overtake_time = std::max(m.overtake_time, 0.5f);
        }
    }
    if (m.overtake_time > 0) {
        lane = -0.5f;
        m.overtake_time = std::max(0.0f, m.overtake_time - dt);
    }
    auto project_t = [&](std::size_t seg) {
        const Vec3 a = r[seg].position, b = r[seg + 1].position;
        const float dx = b.x - a.x, dy = b.y - a.y, len = dx * dx + dy * dy;
        return len > 0 ? ((pos.x - a.x) * dx + (pos.y - a.y) * dy) / len : 1.0f;
    };
    auto distance_to = [&](std::size_t seg) {
        const Vec3 a = r[seg].position, b = r[seg + 1].position;
        const Vec3 q = lerp(a, b, std::clamp(project_t(seg), 0.0f, 1.0f));
        return distance_xy(pos, q);
    };

    // Progress: past segments whose end is behind, and on to a later segment that is
    // clearly nearer (a corner taken wide or cut). Never backwards.
    while (m.next < r.size() - 1 && project_t(m.next - 1) >= 1) {
        ++m.next;
        if (r[m.next - 1].gear != 0) {
            return manoeuvre(m);
        }
    }
    {
        const std::size_t current = m.next - 1;
        std::size_t best = current;
        float best_d = distance_to(current);
        for (std::size_t k = current + 1; k < std::min(current + 5, r.size() - 1) && r[k].gear == 0; ++k) {
            if (const float d = distance_to(k); d + 20 < best_d) {
                best = k;
                best_d = d;
            }
        }
        m.next = static_cast<std::uint32_t>(best + 1);
    }
    const std::size_t seg = m.next - 1;
    const float t_now = std::clamp(project_t(seg), 0.0f, 1.0f);
    const float brake = top * top / (2 * decel) + 200;
    // Where a planned manoeuvre begins: driven up to straight, not looked beyond (it may go on in
    // reverse, which steering along the route would take for having to turn round).
    std::size_t stop = seg + 1;
    while (stop + 1 < r.size() && r[stop].gear == 0) {
        ++stop;
    }

    // Steer towards a point ahead on the route (pure pursuit): used to see whether the way on
    // lies behind (three-point turns, backing up); driving on the lane follows it exactly below.
    float look = chasing ? std::clamp(std::abs(m.speed) * 0.25f, 150.0f, 300.0f)
                         : std::clamp(std::abs(m.speed) * 0.5f, 120.0f, 450.0f);
    const RouteLane route{m, lane, seg, stop};
    const Vec3 end = route.point(r.size() - 2, 1);
    LanePath lane_path;
    const float lane_reach = std::max(look + 3 * turn_radius + 600, brake + 300);
    const auto lane_last = route.round_corners(lane_path, t_now, turn_radius, lane_reach);

    auto point_at = [&](float ahead) { return lane_path.at(ahead); };
    // Points inside either turning circle cannot be reached driving forwards.
    auto inside_turn = [&](Vec3 q) {
        const Vec3 left{-std::sin(m.heading) * turn_radius, std::cos(m.heading) * turn_radius, 0};
        const float r2 = turn_radius * turn_radius * 0.95f;
        return distance_sq_xy(q, pos + left) < r2 || distance_sq_xy(q, pos - left) < r2;
    };
    // An aim inside a turning circle makes the vehicle back up and shunt: at a tight corner or
    // a junction it looks further along the route until the aim can be reached driving on.
    Vec3 aim = point_at(look);
    for (float extra = 40; inside_turn(aim) && extra <= 3 * turn_radius + 200; extra += 40) {
        aim = point_at(look + extra);
    }
    // A loop ends beside its start. The lane ahead is a lower bound on the
    // distance still to drive, even when the endpoint is already within reach.
    const float to_end = following_path ? std::max(distance_xy(pos, end), lane_path.length())
                                        : distance_xy(pos, end);
    // Responding: close to the destination the siren goes off and it slows down.
    float cutoff = setup_.response.siren_off_distance;
    if (m.response != Response::None) {
        world_.data().get_float(DataOwner::of(m.id), "oe.response.approach", cutoff); // the old way
        if (m.handling.response_approach >= 0) cutoff = m.handling.response_approach;
    }
    const bool approaching = !chasing && m.response != Response::None && to_end < cutoff;
    if (approaching && m.response == Response::LightsAndSiren) {
        m.response = Response::Lights;
        m.response_approached = true;
        world_.events().raise({"ResponseApproach", m.id, {}, 0, 0, to_end, {}, 0});
    } else if (!approaching && m.response_approached && m.response == Response::Lights) {
        m.response = Response::LightsAndSiren;
        m.response_approached = false;
    }
    const float err = wrap_angle(heading_to(pos, aim) - m.heading);
    // Reversing: a point close behind (within 70 degrees of straight back) is driven to
    // backwards, steering by the rear, rather than looped round to (play observation).
    const float rear_to_end = wrap_angle(heading_to(pos, end) - (m.heading + kPi));
    if (chasing || following_path || to_end <= 40) {
        m.backing = false;
    } else if (!m.backing && to_end < kReverseReach && std::abs(rear_to_end) < 1.2f && std::abs(m.speed) < 80) {
        m.backing = true;
        m.reverse_time = 0;
    } else if (m.backing && (std::abs(rear_to_end) > 1.8f || to_end > kReverseReach + 300)) {
        m.backing = false;
    }
    if (!following_path && !m.backing && to_end < 1.5f * p.turn_radius && inside_turn(end) && std::abs(m.speed) < 60) {
        m.speed = 0; // close enough: park rather than shunt back and forth
        return true;
    }
    // Jam time decays gradually. Only give up short of the goal if still crawling or shunting.
    const auto hardly_moving = [&m] { return std::abs(m.speed) < 100 || m.reverse_time > 0; };
    if (!following_path && m.jam_time > kGiveUpTime && m.ghost_time <= 0 && hardly_moving() &&
        to_end < std::clamp(p.length * 1.5f, kGiveUpMin, kGiveUpMax)) {
        m.speed = 0;
        m.reverse_time = 0;
        m.jam_time = 0;
        return true;
    }
    // The way on lies behind (out of a parking space, a turn on the road): a three-point turn,
    // backing up with the nose swinging round, instead of a wide loop.
    // A player's vehicle side-on to its route (a "T") does the same.
    const bool player_drive = !chasing && !following_path && is_player_unit(m.id);
    const bool ordered = player_drive || evading;
    const bool side_on = ordered && std::abs(err) > 1.2f &&
                         std::abs(wrap_angle(heading_to(r[seg].position, r[seg + 1].position) - m.heading)) > 1.2f;
    const Vec3 behind{pos.x - std::cos(m.heading) * 60, pos.y - std::sin(m.heading) * 60, pos.z};
    // The sweep is the costly part: ask only when there is a reason to back off.
    if (!m.backing && m.reverse_time <= 0 && std::abs(m.speed) < 60 &&
        (side_on || std::abs(err) > 1.6f || (std::abs(err) > 1.2f && inside_turn(aim))) &&
        !collides(m, pos, behind, m.heading)) {
        m.reverse_time = 3;
    }

    const bool obeys_limits = !chasing && m.response == Response::None && world_.owner(m.slot) == kNoPlayer;
    float new_heading = m.heading;
    m.blocker = {}; // a past encounter is not evidence of a current deadlock
    ObjectId traffic_blocker{};
    bool at_light = false; // waiting at a red traffic light
    bool at_rule = false;  // giving way at a junction or crossing of a road network
    if (m.backing) {
        // Backwards along the route: the rear steers towards a point ahead of it on the route.
        m.queued = false;
        m.reverse_time = 0;
        const Vec3 rear_aim = point_at(std::clamp(std::abs(m.speed) * 0.5f, 100.0f, 250.0f));
        const float rear_err = wrap_angle(heading_to(pos, rear_aim) - (m.heading + kPi));
        float target = -std::min(250.0f, p.max_speed * 0.4f);
        target = std::max(target, -std::sqrt(2 * decel * std::max(0.0f, to_end - 20)));
        if (std::abs(rear_err) > 0.8f) {
            target = std::max(target, -80.0f); // steering hard: slowly
        }
        m.speed = m.speed > target ? std::max(target, m.speed - decel * dt) : std::min(target, m.speed + accel * dt);
        const float yaw = std::abs(m.speed) / p.turn_radius * dt;
        new_heading = wrap_angle(m.heading + std::clamp(rear_err, -yaw, yaw));
    } else if (m.reverse_time > 0) {
        // Backwards with the wheels turned: the nose swings towards the aim.
        m.queued = false;
        m.reverse_time -= dt;
        const float target = -std::min(150.0f, p.max_speed * 0.3f);
        m.speed = m.speed > target ? std::max(target, m.speed - p.deceleration * dt) : target;
        const float yaw = std::abs(m.speed) / p.turn_radius * dt;
        // Giving way in a deadlock: straight back, out of the other's way.
        const float swing = m.yield_time > 0 ? 0.0f : err;
        new_heading = wrap_angle(m.heading + std::clamp(swing, -yaw, yaw));
        // A player's vehicle backs until it faces the way well enough: stopping as soon as a
        // forward arc might do made it shuffle back and forth.
        const bool done = m.yield_time > 0 ? false
                          : ordered        ? std::abs(err) < 0.5f
                                           : std::abs(err) < 0.8f ||
                                          (m.reverse_time < 2.5f && !inside_turn(aim) && std::abs(err) < 1.6f);
        if (done) {
            m.reverse_time = 0; // can go on forwards now
        }
    } else {
        // Following the lane: the heading of the lane a little ahead of the front axle, corrected
        // by how far the front is beside it (a Stanley controller), so the vehicle drives
        // straight on a straight road and round a curve on the curve, without cutting it.
        const float v = std::abs(m.speed);
        float steer = err; // far off the lane, or the way behind: towards the aim
        if (following_path && lane_path.n >= 2 && std::abs(err) < 1.2f) {
            // Track the centre of the vehicle on the authored lane. Looking past
            // the front axle sends long vehicles into the next lane on bends.
            const Vec3 q = point_at(std::max(steering_radius * 0.75f, v * 0.22f));
            const float distance = distance_xy(pos, q);
            if (distance > 1) {
                const float angle = wrap_angle(heading_to(pos, q) - m.heading);
                steer = std::atan2(2 * wheelbase * std::sin(angle), distance);
            }
        } else if (lane_path.n >= 2) {
            const Vec3 front = pos + Vec3{std::cos(m.heading), std::sin(m.heading), 0} * (wheelbase * 0.5f);
            float along = 0;
            Vec3 tangent;
            const float beside = lane_path.lateral(front, along, tangent);
            const float sample = along + std::clamp(v * 0.12f, 10.0f, 120.0f);
            Vec3 ahead = lane_path.direction_at(sample);
            if (player_drive && local) {
                // Blend across the short segments of a rounded junction. Don't
                // average across a folded path or beyond the end of the lane.
                const float span = std::min(0.35f * steering_radius, 0.5f * wheelbase);
                const Vec3 chord = lane_path.at(sample + span) - lane_path.at(sample - span);
                if (chord.x * ahead.x + chord.y * ahead.y > span) ahead = chord;
            }
            const float lane_heading = std::atan2(ahead.y, ahead.x);
            // Steer along the planned lane change as well as correcting lateral error.
            // Waiting for the front axle to fall behind the moving line clips parked cars.
            const float slope = local ? std::clamp((m.lane_target - m.lane_offset) / wheelbase,
                                                   -lane_shift_slope(m), lane_shift_slope(m)) : 0.f;
            const float want = wrap_angle(lane_heading - std::atan(slope) +
                                          std::atan(kTrackGain * beside / (v + 120.0f)));
            if (std::abs(beside) < 400 && std::abs(err) < 1.2f) {
                steer = wrap_angle(want - m.heading);
            }
        }
        // A vehicle turns only as it rolls: never more than its turning circle allows, so it
        // never spins on the spot (it backs up instead, above).
        const float max_steer = std::atan(wheelbase / steering_radius);
        const float yaw_rate = std::clamp(v / wheelbase * std::tan(std::clamp(steer, -max_steer, max_steer)),
                                          -v / steering_radius, v / steering_radius);
        new_heading = wrap_angle(m.heading + std::clamp(yaw_rate * dt, -std::abs(steer), std::abs(steer)));

        // A responding road unit does not brake just for a bend. Steering
        // around other traffic still needs the ordinary passing speed limit.
        const bool responding = m.response != Response::None && !m.traffic && m.ground_vehicle();
        const auto avoiding = [&m] {
            return m.overtake_time > 0 || std::abs(m.lane_target) >= 1 || std::abs(m.lane_offset) >= 1;
        };
        float target = top;
        if (!responding || avoiding()) {
            target *= std::clamp(1 - std::abs(steer) / (chasing ? 2.2f : 1.6f), chasing ? 0.25f : 0.15f, 1.0f);
        }
        if (!responding) {
            target = std::min(target, route.corner_speed(lane_path, lane_last, pos, following_path,
                                                         turn_radius, top, decel, brake));
        }
        if (std::abs(err) > (chasing ? 1.5f : 1.2f)) {
            target = std::min(target, 60.0f); // nearly behind: slow, so it turns on the spot or backs up
        }
        if (stop + 1 < r.size() && !following_path) { // slow enough to begin the manoeuvre
            float rest = distance_xy(pos, route.point(seg, 1));
            for (std::size_t k = seg + 1; k < stop && rest < brake; ++k) {
                rest += distance_xy(r[k].position, r[k + 1].position);
            }
            const float begin = r[stop].gear < 0 ? 60.0f : 300.0f;
            target = std::min(target, std::sqrt(begin * begin + 2 * decel * rest));
        }
        // Ordinary traffic keeps to the speed limits of a road network, and slows down in time for them.
        float cruise = top;
        if (r[seg].lanes.known && obeys_limits) {
            float ahead = 0;
            for (std::size_t k = seg; k + 1 < r.size() && ahead < brake; ++k) {
                if (const float limit = r[k].lanes.limit; limit > 0) {
                    if (k == seg) cruise = std::min(cruise, limit);
                    target = std::min(target, std::sqrt(limit * limit + 2 * decel * ahead));
                }
                ahead += k == seg ? distance_xy(pos, r[k + 1].position) : distance_xy(r[k].position, r[k + 1].position);
            }
        }
        if (approaching) {
            target = std::min(target, p.max_speed * setup_.response.approach_speed);
        }
        if (!chasing || m.dead_end) { // a chase has no end to brake for, unless the road has one
            target = std::min(target, std::sqrt(2 * decel * std::max(0.0f, to_end - 20)));
        }
        const Gap gap = gap_ahead(m, &lane_path);
        // A previous arrival can be parked at the end of the lane. Finish behind
        // it at following distance, so any onward order plans from here instead
        // of trying to occupy the same stop or backing up towards the spawn.
        if (entering && gap.parked && gap.distance <= 65 && std::abs(m.speed) < 20 &&
            distance_xy(pos, r.front().position) > p.length) {
            m.speed = 0;
            return true;
        }
        if (gap.distance < 300) {
            m.blocker = gap.id;
        }
        const bool standing = gap.distance < 400 && std::abs(gap.speed) < 5;
        // Something standing partly in the way: shift sideways past it, as far as the
        // road (and a little of its edge) allows, and keep the shift a while. Vehicles with the
        // local planner find the shift themselves, clear of kerbs and props too.
        const float needed = (p.width * 0.5f + gap.half_extent) + 15;
        const float room = following_path ? std::max(0.f, r[seg].half_width - p.width * 0.5f)
                                          : r[seg].half_width + 80;
        bool nudging = false;
        if (!local && standing && (gap.parked || !gap.queued) && std::abs(gap.side) > 15 &&
            std::abs(gap.side) < needed) {
            const float move = gap.side > 0 ? -(needed - gap.side) : needed + gap.side;
            const float base = r[seg].lane_distance(lane);
            const float left = r[seg].divided ? base : -room;
            const float want = std::clamp(m.lane_offset + move, left - base, room - base);
            if (std::abs(want - m.lane_offset) >= std::abs(move) - 1) { // there is room
                m.lane_target = want;
                m.lane_hold = 3;
                nudging = true;
            }
        }
        // Traffic pulls over to let a siren through: one coming up behind it, or towards it.
        bool making_way = false, stopped_for_siren = false;
        float passer_width = 0;
        if (!chasing && m.response == Response::None && world_.owner(m.slot) == kNoPlayer &&
            !trails_.contains(m.id.value)) {
            const Vec3 forward{std::cos(m.heading), std::sin(m.heading), 0};
            for_each_vehicle_near(pos, [&](const Mover& o) {
                const bool driving = std::abs(o.speed) >= 50 ||
                                     (!o.actions.empty() && o.actions.front().type == Action::Type::Move);
                if (o.id == m.id || !driving || (!o.siren_call() && !o.chasing)) {
                    return;
                }
                bool yield = true;
                world_.data().get_bool(DataOwner::of(o.id), "oe.response.yield", yield); // the old way
                if (o.handling.response_yield >= 0) yield = o.handling.response_yield > 0;
                if (!yield) {
                    return;
                }
                const Vec3 rel = world_.position(o.slot) - pos;
                const float ahead = rel.x * forward.x + rel.y * forward.y;
                const float side = rel.x * forward.y - rel.y * forward.x;
                const float same = std::cos(o.heading - m.heading);
                const bool coming_up = same > 0.5f && ahead < 0 && ahead > -900 && std::abs(side) < 250;
                const bool oncoming = same < -0.5f && ahead > 0 && ahead < 900 && std::abs(side) < 400;
                if (coming_up || oncoming) {
                    making_way = true;
                    passer_width = std::max(passer_width, o.params.width);
                }
            });
        }
        std::uint32_t waiting_area = 0;
        // Traffic stops before an area shut to it: red lights, stop signs, rail gates and
        // closed station exits. The vehicle keeps its place until the area reopens.
        if (!chasing && m.response == Response::None && world_.owner(m.slot) == kNoPlayer && !grid_.empty()) {
            const Vec3 forward{std::cos(m.heading), std::sin(m.heading), 0};
            const Vec3 nose = pos + forward * (p.length * 0.5f);
            const auto closed = [&](Vec3 q) { return grid_.shut_to_traffic(q.x, q.y); };
            if (!closed(nose)) { // one already inside drives out
                const float reach = std::max(150.0f, m.speed * m.speed / (2 * std::max(decel, 1.0f)) + 100);
                for (float d = 50; d <= reach; d += 50) {
                    const Vec3 probe = nose + forward * d;
                    if (closed(probe)) {
                        // Notify on contact, not every frame of the wait (that would restart
                        // the script's timer). Match the painted cell, including thin strips.
                        if (d <= 60 && mission_running()) {
                            const auto cell = *grid_.cell_at(probe.x, probe.y);
                            const Vec3 centre = grid_.cell_center(cell);
                            const auto& terrain = grid_.types()[grid_.type_of_cell(cell)].name;
                            const auto matches = [&](std::size_t i) {
                                return is_in_virtual_object(i, centre) && equal_ci(virtual_areas_[i].terrain, terrain);
                            };
                            if (m.waiting_area && matches(m.waiting_area - 1)) {
                                waiting_area = m.waiting_area;
                            } else {
                                for (auto i = virtual_areas_.size(); i > 0; --i) {
                                    if (!matches(i - 1)) continue;
                                    waiting_area = static_cast<std::uint32_t>(i);
                                    MissionCall call;
                                    call.kind = MissionCall::Kind::CheckMoveCollision;
                                    call.object = m.id;
                                    call.params[0] = static_cast<std::int32_t>(i);
                                    queue_mission_call(call);
                                    break;
                                }
                            }
                        }
                        if (waiting_area && waiting_area == m.waiting_area && m.ignore_area) break;
                        target = std::min(target, std::sqrt(2 * decel * std::max(0.0f, d - 60)));
                        break;
                    }
                }
            }
        }
        if (m.waiting_area != waiting_area) {
            m.waiting_area = waiting_area;
            m.ignore_area = false;
        }
        // Traffic waits at a red light (traffic_lights.cpp).
        const bool obey_signals = obeys_limits;
        if ((!signals_.empty() && obey_signals) || !freeplay_.trains.empty()) {
            const Vec3 forward{std::cos(m.heading), std::sin(m.heading), 0};
            const float stopping = m.speed * m.speed / (2 * std::max(decel, 1.0f));
            const auto nose = pos + forward * (p.length * 0.5f);
            const auto reach = std::max(250.0f, stopping + 150);
            const float line = obey_signals ? red_light_ahead(nose, forward, reach, stopping)
                                            : rail_stop_ahead(nose, forward, reach);
            if (line < 1e29f) {
                target = std::min(target, std::sqrt(2 * decel * std::max(0.0f, line - 30)));
                at_light = true;
            }
        }
        if (making_way) {
            const float hand = r[seg].lanes.hand(); // the kerb's side; distances from here on towards it
            const float centre = r[seg].lane_distance(lane) * hand;
            m.lane_target = std::max(r[seg].lanes.known && r[seg].half_width <= 0 ? 45.0f : 0.0f, // on a drawn route
                                     r[seg].half_width - centre - p.width * 0.5f) * hand; // to the kerb
            m.lane_hold = 1.5f;
            // Over at the side it stops, where that leaves the siren room to get by. Not in a
            // junction, and not for ever: a siren that stays put behind it must not lock both.
            const float beside = centre + m.lane_offset * hand - p.width * 0.5f + (r[seg].divided ? 0 : r[seg].half_width);
            stopped_for_siren = r[seg].half_width > 0 && std::abs(m.lane_target - m.lane_offset) <= 20 &&
                                beside >= passer_width + 30 && m.making_way_time < kMakeWayLimit &&
                                junction_at(pos, 1.0f) == kNoJunction;
            target = std::min(target, stopped_for_siren ? 0.0f : 60.0f);
        } else if (local) {
            // The room either side of the lane: the road, less the body, plus a little of the
            // kerb. A chase and a siren may use the whole road; others their own lane and a bit
            // over the middle line to get past something standing.
            const float hw = r[seg].half_width;
            const float body = p.width * 0.5f;
            float left = 80, right = 80; // off the road: a little either way
            if (hw > 0) {
                const float centre = r[seg].lane_distance(lane); // the lane's place right of the road's middle
                // Up to the kerb, not over it: what stands on the pavement is no way round.
                const float opposite = r[seg].divided ? 0 : chasing || m.siren_call() ? hw : hw * 0.35f;
                const bool mirrored = r[seg].lanes.left_hand;
                right = (mirrored ? opposite : hw) - centre - body;
                left = centre - body + (mirrored ? hw : opposite);
            }
            choose_lane_shift(m, lane_path, std::max(left, 10.0f), std::max(right, 10.0f),
                              chasing || m.siren_call());
            // Brake in time for what is on the lane and cannot be passed, then creep up to it:
            // the collision check decides at the last moment (slide past, back off, recover).
            if (m.lane_free < 1e29f) {
                target = std::min(target, std::max(kCreep, std::sqrt(2 * decel * std::max(0.0f, m.lane_free - 25))));
            }
        }
        m.making_way = stopped_for_siren;
        m.making_way_time = !making_way ? 0 : m.making_way_time + (stopped_for_siren ? dt : 0);
        m.lane_hold = std::max(0.0f, m.lane_hold - dt);
        if (m.lane_hold <= 0 && !local) {
            m.lane_target = 0;
        }
        // Moving over takes distance, not time: a slow vehicle edges over, never swings across.
        // Vehicles that are not planning locally (making way, nudging past) keep the old rate.
        const float lane_step =
            local ? (std::abs(m.speed) * lane_shift_slope(m) + 5) * dt : (chasing ? 360.0f : 150.0f) * dt;
        m.lane_offset += std::clamp(m.lane_target - m.lane_offset, -lane_step, lane_step);
        nudging = nudging || std::abs(m.lane_target - m.lane_offset) > 1;
        // Two waiting vehicles in each other's way (at a crossing, face to face): the one
        // that goes first (drive_priority, then the lower id) edges on; the collision check
        // still keeps them apart.
        const Mover* gap_mover = gap.id ? world_.mover(gap.id) : nullptr;
        const bool crossing = std::abs(wrap_angle(gap.heading - m.heading)) > 0.7f;
        const bool first = gap_mover && (drive_priority(m) > drive_priority(*gap_mover) ||
                                         (drive_priority(m) == drive_priority(*gap_mover) && m.id < gap.id));
        const bool priority = standing && !gap.parked && crossing && m.blocked_time > 2 && first;
        float gap_limit = std::sqrt(2 * decel * std::max(0.0f, gap.distance - 60));
        if (chasing) {
            // The one ahead is moving: follow at its speed, close behind.
            const float lead = std::max(0.0f, gap.speed * std::cos(gap.heading - m.heading));
            const float spare = gap.distance - 100; // closer than this: drop back
            gap_limit = spare >= 0 ? std::sqrt(lead * lead + 2 * decel * spare)
                                   : std::max(0.0f, lead + spare * 3);
            // Go round slower traffic in the way (not the others in the chase; a car on the run
            // finds its way round with the local planner).
            const Mover* ahead =
                r[seg].can_overtake() && !evading && gap.distance < 500 && lead < top * 0.5f ? gap_mover : nullptr;
            if (ahead && !ahead->chasing && !ahead->gave_up && m.overtake_time <= 0) {
                m.overtake_time = 1.5f;
            }
        }
        bool held = false; // by what is ahead: then this vehicle is queued itself
        if (gap_limit < target && !priority && !(m.ghost_time > 0 && gap.id == m.ghost_through)) {
            target = gap_limit;
            held = gap.distance < 600;
        }
        // Giving way in a deadlock: wait until the other one has gone past.
        if (m.yield_time > 0) {
            m.yield_time = std::max(0.0f, m.yield_time - dt);
            const Mover* other = world_.mover(m.yield_to);
            if (other && other->slot < world_.size()) {
                const Vec3 rel = world_.position(other->slot) - pos;
                const float ahead = rel.x * std::cos(m.heading) + rel.y * std::sin(m.heading);
                const float reach = (p.length + other->params.length) * 0.5f + 250;
                if (ahead > -p.length * 0.5f && length_xy(rel) < reach + 300) {
                    target = 0;
                    held = true;
                } else {
                    m.yield_time = 0;
                }
            } else {
                m.yield_time = 0;
            }
        }
        // Overtaking in the other lane, when it is clear of traffic coming the other way: a
        // vehicle standing for reasons of its own (parked, at work, arrived) after 1.5 s, a slow
        // one after 3 s behind it; with siren, whatever holds it up. Vehicles that wait
        // themselves (in a queue, at a junction) are not overtaken: queues stay single file.
        const bool same_way = std::cos(gap.heading - m.heading) > 0.7f;
        const bool slow = gap.distance < 300 && same_way && gap.speed > 5 && gap.speed < cruise * (r[seg].lanes.known ? 0.75f : 0.6f) && !gap.queued;
        m.follow_time = slow && held ? m.follow_time + dt : 0.0f;
        const bool siren = m.siren_call() && !chasing;
        // With a siren, anything slower ahead going the same way, queued or not, is passed at once.
        const bool in_way = siren && same_way && gap.id && gap.distance < 800 && gap.speed < top * 0.6f;
        // Room to overtake: on a road network where the markings, signs and lanes leave it so.
        bool can_overtake = r[seg].can_overtake();
        if (can_overtake && r[seg].lanes.known) {
            float ahead = distance_xy(pos, r[seg + 1].position);
            for (std::size_t k = seg + 1; k + 1 < r.size() && ahead < std::max(1500.0f, m.speed * 4) && can_overtake; ++k) {
                can_overtake = r[k].can_overtake();
                ahead += distance_xy(r[k].position, r[k + 1].position);
            }
        }
        const bool want = can_overtake && m.overtake_time <= 0 && !nudging &&
                          to_end > p.length + 400 && m.yield_time <= 0 &&
                          (in_way || (gap.distance < 400 &&
                                      ((standing && !gap.queued && m.blocked_time > 1.5f) || m.follow_time > 3)));
        if (want && oncoming_clear(m, siren ? 900.0f : 1200.0f, r[seg].half_width, gap.id)) {
            m.overtake_time = 2;
            m.overtaken = gap.id;
            m.blocked_time = 0;
            m.follow_time = 0;
        }
        const bool passing = m.overtake_time > 0 && gap.id == m.overtaken;
        if (m.yield_time <= 0 && (priority || passing || (nudging && gap.distance > 20))) {
            target = std::max(target, passing ? 120.0f : 60.0f); // creep on; the collision check has the last word
        }
        // Waiting at a light or for a siren, it claims no junction: the others need it.
        if (m.ghost_time <= 0 && !chasing && !at_light && !stopped_for_siren) {
            const float junction = junction_limit(m, pos, gap.distance, at_rule);
            held = held || junction < target;
            target = std::min(target, junction);
        }
        if (m.ghost_time <= 0 && !chasing) {
            const float zebra = crossing_limit(m, pos, at_rule);
            held = held || zebra < target;
            target = std::min(target, zebra);
        }
        m.queued = held || at_light || stopped_for_siren;
        if (held) {
            traffic_blocker = gap.id;
        }
        // A move order should get a clear road unit up to speed promptly.
        // Use the *limited* target, never a minimum speed through obstacles.
        const bool clear = !gap.id && m.lane_free >= 1e29f && !avoiding();
        const float pickup = player_drive && local && clear && m.handling.acceleration <= 0 && m.speed >= 0
                                 ? std::max(accel, top / 0.55f)
                                 : accel;
        m.speed = m.speed < target ? std::min(target, m.speed + pickup * dt)
                                   : std::max(target, m.speed - decel * dt);
    }

    if (hardly_moving()) {
        m.jam_time += dt;
    } else {
        m.jam_time = std::max(0.0f, m.jam_time - 2 * dt);
    }
    // Only the actual stop line holds a commandable unit. In single player a unit
    // may have no owner and still need to manoeuvre around a queue on patrol.
    const bool unit = ordered || (following_path && !m.traffic && is_player_unit(m.id));
    if (at_light || at_rule || m.making_way || (m.waiting_area && !m.ignore_area) || (m.yield_time > 0 && !unit) ||
        (!chasing && m.queued && !unit && world_.owner(m.slot) == kNoPlayer && signal_wait_at(pos) > 0 &&
         !occupied_getaway(*this, m))) {
        m.jam_time = 0;
    }
    // Braking can stop us before a collision ever triggers the back-off below.
    if (m.jam_time >= 2 && std::abs(m.speed) < 100 && m.reverse_time <= 0 && recover_vehicle(m)) {
        return false;
    }
    // The host's choice (SimSetup::unstuck_player_vehicles): a player's vehicle that nothing else
    // got out drives through vehicles and people until it is clear and back on its route.
    if (m.phasing_time >= 0 || (setup_.unstuck_player_vehicles && !chasing && m.jam_time > kPhaseTime &&
                                world_.owner(m.slot) != kNoPlayer)) {
        update_phasing(m, distance_to(seg) < std::max(150.0f, r[seg].half_width));
    }
    if (m.ghost_time > 0) {
        m.ghost_time = std::max(0.0f, m.ghost_time - dt);
        m.ghost_total += dt;
        // Go on until clear of the other vehicle (within reason).
        if (const Mover* b = world_.mover(m.ghost_through); m.ghost_time <= 0 && b && m.ghost_total < 10) {
            const Obstacle body = vehicle_box(pos, m.heading, p);
            const Obstacle other = vehicle_box(world_.position(b->slot), b->heading, b->params);
            if (overlaps(body, other)) {
                m.ghost_time = dt;
            }
        }
    } else if (m.blocker && m.jam_time > kJamTime && !chasing && !is_player_unit(m.id) &&
               !held_by_roadblock(m)) {
        // Last resort against gridlock that giving way did not untangle: an NPC vehicle jammed
        // for long passes through the driving vehicle in its way (never through a person or a
        // parked vehicle, nor in a chase). Players' vehicles have the unstuck setting instead.
        const Mover* b = world_.mover(m.blocker);
        if (!b || !b->vehicle_like() || b->actions.empty() || b->chasing || trails_.contains(b->id.value) ||
            b->redirect_source || (b->queued && std::cos(b->heading - m.heading) > 0.7f)) {
            m.jam_time = 0;
        } else {
            ++driving_stats_.ghosts;
            m.ghost_through = b->id;
            m.ghost_time = kGhostTime;
            m.ghost_total = 0;
            m.jam_time = 0;
            m.reverse_time = 0;
        }
    }

    // A real vehicle must hold up the response. A red light or slow turn alone does not count.
    const auto traffic_hold = [&](ObjectId blocker) {
        constexpr float delay = 1.0f;
        if (!approaching && m.response != Response::None && blocker && m.blocked_time < delay &&
            m.blocked_time + dt >= delay) {
            world_.events().raise({"ResponseBlocked", m.id, blocker, 0, 0, to_end, {}, 0});
        }
    };
    // Move; a step into another vehicle or a wall is not taken. A step that only grazes a corner
    // or a kerb turns or slides a little instead.
    Vec3 next = pos;
    next.x += std::cos(new_heading) * m.speed * dt;
    next.y += std::sin(new_heading) * m.speed * dt;
    const float direction = m.speed > 0 ? 1.0f : -1.0f;
    ObjectId hit{};
    if ((m.speed != 0 || new_heading != m.heading) && collides(m, pos, next, new_heading, &hit)) {
        const float max_turn = std::abs(m.speed) / steering_radius * dt;
        if (slide_step(m, pos, new_heading, next, direction, max_turn)) {
            ++driving_stats_.slides;
        } else {
            m.blocker = hit;
            if (hit) {
                ++driving_stats_.vehicle_blocks;
            } else {
                ++driving_stats_.static_blocks;
            }
            const Mover* other = world_.mover(m.blocker);
            const Vec3 back{-std::cos(m.heading) * 150, -std::sin(m.heading) * 150, 0};
            if (m.reverse_time > 0) {
                m.reverse_time = 0;
            } else if (other) {
                // Two vehicles in each other's way: the one that goes second gives way, backing
                // out of the way if there is room and waiting until the other has passed. The
                // first one waits for that; if the second cannot move, it backs off in turn.
                const bool other_stands = std::abs(other->speed) < 20;
                const int mine = drive_priority(m), theirs = drive_priority(*other);
                const bool second = mine < theirs || (mine == theirs && m.id > other->id);
                const float wait = second ? 0.8f : 4.0f;
                if (other_stands && m.blocked_time > wait && !collides(m, pos, pos + back, m.heading)) {
                    m.reverse_time = 1.5f;
                    m.blocked_time = 0;
                    if (second) {
                        ++driving_stats_.yields;
                        m.yield_to = other->id;
                        m.yield_time = 4;
                    }
                }
            } else if (m.blocked_time > (evading ? 0.6f : 1.5f) && !collides(m, pos, pos + back, m.heading)) {
                m.reverse_time = 1.5f; // against a wall: back off and try again
                m.blocked_time = 0;
            }
            m.speed = 0;
            m.queued = false;
            if (stranded(m)) {
                return true;
            }
            m.queued = true;
            traffic_hold(m.blocker);
            m.blocked_time += dt;
            return false;
        }
    }
    if (std::abs(m.speed) < 30 && m.reverse_time <= 0) {
        traffic_hold(traffic_blocker);
        m.blocked_time += dt;
    } else {
        m.blocked_time = 0;
    }
    // A fast turn throws the tail out.
    const float turn_rate = wrap_angle(new_heading - m.heading) / dt;
    const float slide = chasing && m.speed > 300 ? std::clamp(turn_rate * 0.15f, -0.35f, 0.35f) : 0.0f;
    m.slide += (slide - m.slide) * std::min(1.0f, 8 * dt);
    m.heading = new_heading;
    pos = next;
    const float t_new = std::clamp(project_t(seg), 0.0f, 1.0f);
    float road_z = std::numeric_limits<float>::quiet_NaN(), road_slope = 0;
    if (!r[seg].ground) {
        const Vec3 a = r[seg].position, b = r[seg + 1].position;
        const float len = distance_xy(a, b);
        road_z = a.z + (b.z - a.z) * t_new;
        road_slope = len > 1 ? (b.z - a.z) / len * std::cos(m.heading - heading_to(a, b)) : 0.0f;
    }
    set_on_ground(m, pos, m.heading + m.slide, road_z, road_slope);

    // Arrived, or circling the end: park.
    if (to_end < 40 && std::abs(m.speed) < 60) {
        m.speed = 0;
        return true;
    }
    if (!following_path && to_end < 2 * p.turn_radius && std::abs(err) > 1.75f && m.reverse_time <= 0 && !m.backing) {
        m.stuck_time += dt;
        if (m.stuck_time > 3) {
            m.stuck_time = 0;
            m.speed = 0;
            return true;
        }
    } else {
        m.stuck_time = 0;
    }
    return false;
}

bool Simulation::vehicle_headlight_time() const {
    // The original uses a separate clock for Head, independent of the sky gradient.
    return (day_cycle_ && (time_of_day_ <= 8 * 3600 || time_of_day_ >= 20 * 3600)) ||
           freeplay_.weather.fog > 0.1f || freeplay_.weather.hail ||
           weather_.now().rain > 0.3f || weather_.now().snow > 0.1f;
}

// Brake lights while slowing down and blinkers before a turn, without any script
// (docs/sim.md, "Lights").
void Simulation::update_driving_lights() {
    const DrivingLightRules& rules = setup_.driving_lights;
    const bool headlight_time = vehicle_headlight_time();
    for (Mover& m : world_.movers()) {
        if (!m.vehicle_like() || m.params.mover_class == MoverClass::Airplane) {
            continue;
        }
        // Nobody sees the lights of a coarse vehicle (LOD); they are kept up every few ticks.
        if (lod_active_ && m.lod == LodTier::Coarse && (tick_ + m.id.value) % setup_.lod.coarse_period != 0) {
            continue;
        }
        const float speed = std::abs(m.speed);
        const float slowed = m.light_speed - speed;
        m.light_speed = speed;
        if (slowed > rules.brake_share * m.params.deceleration * dt_) {
            m.brake_hold = rules.brake_hold;
        } else {
            m.brake_hold = std::max(0.0f, m.brake_hold - dt_);
        }
        std::uint8_t turn = 0;
        if (m.speed > 0 && m.next > 0 && m.next < m.route.size()) {
            turn = upcoming_turn(m);
        }
        if (turn != 0) {
            m.blinker_hold = rules.blinker_hold;
            m.blinker_side = turn;
        } else {
            m.blinker_hold = m.speed > 0 ? std::max(0.0f, m.blinker_hold - dt_) : 0.0f;
        }
        const bool brake = m.brake_hold > 0;
        // Headlights at night and in bad weather for vehicles somebody drives: civilian traffic,
        // or a crew on board.
        const LightState& current = world_.lights(m.id);
        const bool head = !current.head_controlled && headlight_time && (m.traffic || !m.passengers.empty());
        const std::uint8_t blinker = m.blinker_hold > 0 ? m.blinker_side : 0;
        if (current.auto_brake != brake || current.auto_blinker != blinker || current.auto_head != head) {
            LightState& l = world_.edit_lights(m.id);
            const std::uint16_t before = l.groups();
            l.auto_brake = brake;
            l.auto_blinker = blinker;
            l.auto_head = head;
            l.switched(before, tick_);
        }
    }
}

// The side of a sharp turn of the road route ahead of a vehicle (1 left, 2 right), or 0.
std::uint8_t Simulation::upcoming_turn(const Mover& m) const {
    const DrivingLightRules& rules = setup_.driving_lights;
    const auto& r = m.route;
    const Vec3 pos = world_.position(m.slot);
    float ahead = distance_xy(pos, r[m.next].position); // to route point k
    for (std::size_t k = m.next; k + 1 < r.size() && ahead < rules.blinker_distance; ++k) {
        // Turns gathered over a short stretch, so that a corner of several small legs counts and a
        // long bend does not. Only on roads (off them a vehicle is manoeuvring).
        float turned = 0, stretch = 0;
        for (std::size_t j = k; j + 1 < r.size() && stretch <= rules.blinker_span; ++j) {
            if (r[j - 1].half_width <= 0 || r[j].half_width <= 0) {
                break;
            }
            turned += wrap_angle(heading_to(r[j].position, r[j + 1].position) -
                                 heading_to(r[j - 1].position, r[j].position));
            if (std::abs(turned) > rules.blinker_turn) {
                return turned > 0 ? 1 : 2;
            }
            stretch += distance_xy(r[j].position, r[j + 1].position);
        }
        ahead += distance_xy(r[k].position, r[k + 1].position);
    }
    return 0;
}

} // namespace oe::sim
