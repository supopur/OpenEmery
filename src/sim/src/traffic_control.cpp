// Police hand signals and vehicle-mounted traffic advisors. The simulation owns both the
// decision and the driveable route. A light sidecar is optional.
#include "vehicle_geometry.hpp"

#include <algorithm>
#include <cmath>

namespace oe::sim {

TrafficControl traffic_advisor(std::string_view group) {
    if (group == "ta_left") return TrafficControl::Left;
    if (group == "ta_right") return TrafficControl::Right;
    if (group == "ta_center") return TrafficControl::CenterOut;
    if (group == "ta_closed") return TrafficControl::Closed;
    return TrafficControl::None;
}

namespace {

float along(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y; }

Vec3 forward_of(const Mover& m) { return {std::cos(m.heading), std::sin(m.heading), 0}; }

struct TrafficInstruction {
    const Mover* source;
    TrafficControl mode;
    float radius;
};

} // namespace

// Sample all signals before the first vehicle moves. A halt wins over an arrow and a
// nearer sign wins over a more distant one, independent of the order movers were added.
void Simulation::update_traffic_controls() {
    std::vector<TrafficInstruction> signals;
    for (Mover& m : world_.movers()) {
        if (m.vehicle || m.house || m.loaded_on || (world_.flags(m.slot) & kHidden)) continue;
        if (!m.vehicle_like()) {
            if (m.actions.empty() || m.actions.front().type != Action::Type::Order) continue;
            const Action& a = m.actions.front();
            const auto kind = static_cast<OrderKind>(a.mode);
            if (kind == OrderKind::Halt && a.agent != 0) {
                signals.push_back({&m, TrafficControl::Stop, a.value});
            } else if (kind == OrderKind::Redirect) {
                signals.push_back({&m, TrafficControl::Closed, 500});
            }
            continue;
        }
        if (!m.ground_vehicle()) continue;
        if (m.stopped_by_roadblock) {
            m.stopped_by_roadblock = false;
            m.halted_time = 0;
            m.queued = false;
        }
        m.redirect_retry = std::max(0.f, m.redirect_retry - dt_);
        if (m.redirect_source) {
            const Mover* source = world_.mover(m.redirect_source);
            const bool turning = m.next && m.next < m.route.size() && m.route[m.next - 1].gear != 0;
            if (!source || !turning) m.redirect_source = {};
        }
        if (std::abs(m.speed) > 5) continue;
        const LightState& lights = world_.lights(m.id);
        auto mode = lights.special ? TrafficControl::Closed : TrafficControl::None;
        for (const auto& group : lights.groups_on) {
            if (const auto ta = traffic_advisor(group); ta != TrafficControl::None) mode = ta;
        }
        if (mode != TrafficControl::None) signals.push_back({&m, mode, 0});
    }
    if (signals.empty()) return;
    for (Mover& car : world_.movers()) {
        if (!car.ground_vehicle() || !car.collides || car.loaded_on || car.vehicle || car.chasing ||
            car.response != Response::None || is_player_unit(car.id) ||
            (world_.flags(car.slot) & kHidden)) continue;
        const Action* a = car.actions.empty() ? nullptr : &car.actions.front();
        if (a && a->type == Action::Type::Order && a->mode == static_cast<unsigned>(OrderKind::RedirectCar))
            continue;
        const Vec3 pos = world_.position(car.slot), fwd = forward_of(car);
        const TrafficInstruction* best = nullptr;
        float nearest = 0;
        for (const TrafficInstruction& signal : signals) {
            const Mover& source = *signal.source;
            if (car.id == source.id) continue;
            const Vec3 d = world_.position(source.slot) - pos;
            const float ahead = along(d, fwd);
            if (ahead <= 0 || std::abs(d.z) > 150) continue;
            const float side = std::abs(d.x * fwd.y - d.y * fwd.x);
            const Vec3 face = forward_of(source);
            const float alignment = along(face, fwd);
            if (!source.vehicle_like()) {
                // A constable faces the approaching traffic. Measure range to the front bumper.
                if (alignment > -0.5f || along(d, face) >= 0 ||
                    std::hypot(std::max(0.f, ahead - car.params.length * 0.5f), side) > signal.radius)
                    continue;
            } else {
                const bool closure = signal.mode == TrafficControl::Closed;
                const float reach = (source.params.length + car.params.length) * 0.5f;
                if (ahead > reach + (closure ? 420.f : 680.f) ||
                    side > (source.params.width + car.params.width) * 0.5f + 150) continue;
                // Arrows on the rear address following traffic. A closure may be parked across a road.
                if (!closure && (alignment < 0.6f || along(d, face) <= 0)) continue;
            }
            if (signal.mode != TrafficControl::Stop &&
                (!a || !a->started || car.path_paused || car.planning || car.redirect_source == source.id ||
                 (a->type != Action::Type::FollowPath && a->type != Action::Type::Move) ||
                 !car.next || car.next >= car.route.size() || car.route[car.next - 1].gear != 0)) continue;
            if (!best || (signal.mode == TrafficControl::Stop && best->mode != TrafficControl::Stop) ||
                ((signal.mode == TrafficControl::Stop) == (best->mode == TrafficControl::Stop) &&
                 (ahead < nearest || (ahead == nearest && source.id < best->source->id)))) {
                best = &signal;
                nearest = ahead;
            }
        }
        if (!best) continue;
        if (best->mode != TrafficControl::Stop && car.redirect_retry <= 0) {
            if (redirect_vehicle(car, best->mode, best->source)) {
                car.redirect_source = best->source->id;
                continue;
            }
            car.redirect_retry = 0.75f;
        }
        car.halted_time = dt_;
        car.stopped_by_roadblock = car.queued = true;
        car.speed = car.jam_time = car.blocked_time = car.reverse_time = 0;
    }
}

bool Simulation::redirect_vehicle(Mover& m, TrafficControl mode, const Mover* source) {
    const Vec3 pos = world_.position(m.slot), fwd = forward_of(m);
    const Vec3 right{fwd.y, -fwd.x, 0};
    ObstacleSet standing;
    gather_standing(m, standing, true);
    std::vector<Waypoint> route{{pos}};
    const auto add = [&](Vec3 p, float heading, std::int8_t gear) {
        if (!footprint_free(m, p, heading, standing, {})) return false;
        route.back().gear = gear;
        route.push_back({p});
        return true;
    };
    const auto back_up = [&](float distance) {
        for (float d = 0; d < distance;) {
            d = std::min(d + 35, distance);
            if (!add(pos - fwd * d, m.heading, -1)) return false;
        }
        return true;
    };
    Action& a = m.actions.front();
    if (mode == TrafficControl::Closed) {
        // Find the incoming segment, including the closing leg of a loop. Retrace the
        // map path using the other direction's own lane offsets through every bend.
        std::vector<Waypoint> back;
        float separation = m.params.width + 60;
        const bool following = a.type == Action::Type::FollowPath;
        if (following || (a.type == Action::Type::Order && a.rounds > 0)) {
            const auto path_index = following ? a.path : static_cast<std::uint32_t>(a.rounds - 1);
            if (path_index >= paths_.size()) return false;
            const MapPath& path = paths_[path_index];
            const bool forward = m.path_direction > 0;
            const std::size_t n = path.points.size();
            const bool loop = path.mode == 2;
            std::size_t start = 0;
            float best = 1e30f;
            const std::size_t segments = loop ? n : n - 1;
            for (std::size_t i = 0; i < segments; ++i) {
                const std::size_t j = (i + 1) % n;
                const Vec3 p = path.vehicle_point(i, forward);
                const Vec3 leg = path.vehicle_point(j, forward) - p;
                if (along(leg, fwd) * m.path_direction <= 0) continue;
                const float u = std::clamp(along(pos - p, leg) / std::max(1.f, along(leg, leg)), 0.f, 1.f);
                const float d = distance_xy(p + leg * u, pos);
                if (d >= best) continue;
                best = d;
                start = forward ? i : j;
                const Vec3 opposite = lerp(path.vehicle_point(i, !forward), path.vehicle_point(j, !forward), u);
                separation = std::max(m.params.width + 30, along(pos - opposite, right));
            }
            if (best > 600) return false;
            const float width = following ? m.route[m.next - 1].half_width : 0.f;
            if (width > 0) separation = std::max(separation, width);
            const std::size_t count = loop ? n : (forward ? start + 1 : n - start);
            for (std::size_t i = 0; i < count; ++i) {
                const std::size_t k = (start + (forward ? n - i : i)) % n;
                Vec3 point = path.vehicle_point(k, !forward);
                // On an unmarked single line leave space for the cars still queuing
                // along it. Each bend has its own normal in the return direction.
                if (width == 0 && distance_xy(point, path.points[k]) < 1) {
                    const auto prev = (k + (forward ? 1 : n - 1)) % n;
                    point = point + right_of(path.points[prev], path.points[k]) * separation;
                }
                back.push_back({point});
            }
            if (path.lane.empty()) set_path_lanes(back);
        }
        // A broad road permits one continuous arc. A narrow one takes three arcs
        // (forward, reverse, forward) with the same final heading and displacement.
        const float radius = std::max({m.params.turn_radius, m.params.length * 0.5f, separation * 0.5f});
        if (!std::isfinite(radius) || radius > 5000) return false;
        const float split = std::acos(0.5f - separation / (4 * radius));
        float angle = 0;
        const auto arc = [&](float end, std::int8_t gear) {
            while (end - angle > 0.0001f) {
                const float next = std::min(end, angle + 30.f / radius);
                const Vec3 step = fwd * (std::sin(next) - std::sin(angle)) +
                                  right * (std::cos(next) - std::cos(angle));
                if (!add(route.back().position + step * (radius * gear), wrap_angle(m.heading + next), gear))
                    return false;
                angle = next;
            }
            return true;
        };
        const auto turn = [&] {
            angle = 0;
            return arc(split, 1) && arc(kPi - split, -1) && arc(kPi, 1);
        };
        if (!turn()) {
            // The light may have been switched on after the queue reached the sign.
            route.resize(1);
            if (!back_up(radius) || !turn()) return false;
        }
        if (back.empty()) {
            back.push_back({route.back().position - fwd * 3000.f});
        } else {
            m.path_direction = static_cast<std::int8_t>(-m.path_direction);
            if (following) {
                a.mode = static_cast<std::uint8_t>(m.path_direction > 0 ? cmd::PathDirection::Forward
                                                                        : cmd::PathDirection::Backward);
            }
        }
        route.insert(route.end(), back.begin(), back.end());
    } else {
        // Ease out before the rear bumper, stay clear for both vehicle lengths and
        // merge onto the original lane beyond the front. Test the entire path first.
        const Vec3 delta = world_.position(source->slot) - pos;
        const float ahead = along(delta, fwd), side = along(delta, right);
        const float half = (source->params.length + m.params.length) * 0.5f;
        const float clearance = (source->params.width + m.params.width) * 0.5f + 50;
        const float reverse = std::max(0.f, 2.5f * clearance - (ahead - half));
        if (!std::isfinite(reverse) || reverse > 5000) return false;
        const float ramp = ahead - half + reverse;
        const float past = ahead + half;
        std::size_t join = m.next;
        while (join + 1 < m.route.size() && along(m.route[join].position - pos, fwd) < past + 450) ++join;
        const Vec3 end = m.route[join].position;
        const Vec3 begin = m.route[join - 1].position;
        const float run = along(end - begin, fwd);
        if (run <= 0 || along(end - pos, fwd) < past + 100) return false;
        const float t = std::clamp((past + 450 - along(begin - pos, fwd)) / run, 0.f, 1.f);
        const Vec3 merge = lerp(begin, end, t) + right_of(begin, end) * m.route[join - 1].lane_distance(0.5f);
        const float length = along(merge - pos, fwd);
        if (length <= past || length > 5000) return false;
        const auto smooth = [](float x) { return x * x * (3 - 2 * x); };
        const auto pass = [&](float sign) {
            route.resize(1);
            if (!back_up(reverse)) return false;
            const float shift = side + sign * clearance;
            for (float x = -reverse; x < length;) {
                x = std::min(x + 40, length);
                float offset = shift;
                if (x + reverse < ramp) offset *= smooth((x + reverse) / ramp);
                if (x > past) {
                    offset = std::lerp(shift, along(merge - pos, right), smooth((x - past) / (length - past)));
                }
                const Vec3 p = pos + fwd * x + right * offset;
                if (!add(p, heading_to(route.back().position, p), 1)) return false;
            }
            return true;
        };
        const bool left = mode == TrafficControl::Left ||
            (mode == TrafficControl::CenterOut && (side > 0 || (side == 0 && (m.id.value & 1u))));
        const float first = left ? -1.f : 1.f;
        if (!pass(first) && (mode != TrafficControl::CenterOut || !pass(-first))) return false;
        if (t < 1.f) route.push_back(m.route[join]);
        else {
            route.back().half_width = m.route[join].half_width;
            route.back().divided = m.route[join].divided;
        }
        route.insert(route.end(), m.route.begin() + join + 1, m.route.end());
    }
    const float speed = m.speed;
    reset_after_recovery(m);
    m.speed = std::clamp(speed, 0.f, 250.f);
    m.route = std::move(route);
    m.next = 1;
    return true;
}

} // namespace oe::sim
