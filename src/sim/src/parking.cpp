// Gliding and parking (docs/sim.md "Gliding and parking"): the MoveToPoint action, which
// glides a unit into the place and rotation of another object, and the search for a free
// place for a unit, which GameObject::FindFreePosition answers with.
#include "oe/sim/simulation.hpp"
#include "movement_rules.hpp"
#include "simulation_placement.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <numbers>
#include <optional>
#include <vector>

namespace oe::sim {
namespace {

// Ground vehicles turn no faster than this while gliding (radians per second): a marked
// rotation half a turn away takes a second, not a snap. **Ours**: the original's rate is unknown.
constexpr float kGlideTurnRate = kPi;
// Rings of the free place search are this far apart (world units).
constexpr float kSearchStep = 25;
// Buildings and vehicles further than this beyond the search radius cannot be in the way.
constexpr float kSearchMargin = 100;
// A unit without a size is a square this wide.
constexpr float kMinFootprint = 40;

struct Quat {
    float w = 1, x = 0, y = 0, z = 0;
};

Quat normalized(Quat q) {
    const float n = std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
    if (!(n > 1e-6f) || !std::isfinite(n)) {
        return {};
    }
    return {q.w / n, q.x / n, q.y / n, q.z / n};
}

// The rotation of a matrix (row-major, acting on column vectors) as a unit quaternion.
Quat to_quat(const Mat3& r) {
    const auto& m = r.m;
    const float trace = m[0][0] + m[1][1] + m[2][2];
    Quat q;
    if (trace > 0) {
        const float s = std::sqrt(trace + 1) * 2;
        q = {0.25f * s, (m[2][1] - m[1][2]) / s, (m[0][2] - m[2][0]) / s, (m[1][0] - m[0][1]) / s};
    } else if (m[0][0] > m[1][1] && m[0][0] > m[2][2]) {
        const float s = std::sqrt(std::max(0.0f, 1 + m[0][0] - m[1][1] - m[2][2])) * 2;
        q = {(m[2][1] - m[1][2]) / s, 0.25f * s, (m[0][1] + m[1][0]) / s, (m[0][2] + m[2][0]) / s};
    } else if (m[1][1] > m[2][2]) {
        const float s = std::sqrt(std::max(0.0f, 1 + m[1][1] - m[0][0] - m[2][2])) * 2;
        q = {(m[0][2] - m[2][0]) / s, (m[0][1] + m[1][0]) / s, 0.25f * s, (m[1][2] + m[2][1]) / s};
    } else {
        const float s = std::sqrt(std::max(0.0f, 1 + m[2][2] - m[0][0] - m[1][1])) * 2;
        q = {(m[1][0] - m[0][1]) / s, (m[0][2] + m[2][0]) / s, (m[1][2] + m[2][1]) / s, 0.25f * s};
    }
    return normalized(q);
}

Mat3 to_mat(Quat q) {
    const float w = q.w, x = q.x, y = q.y, z = q.z;
    Mat3 r;
    r.m = {{{1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)},
            {2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)},
            {2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)}}};
    return r;
}

float dot(Quat a, Quat b) {
    return a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z;
}

// The angle of the turn from a to b (0..pi).
float angle_between(Quat a, Quat b) {
    return 2 * std::acos(std::min(1.0f, std::abs(dot(a, b))));
}

// The rotation the share t of the way along the shortest turn from a to b.
Quat slerp(Quat a, Quat b, float t) {
    float d = dot(a, b);
    if (d < 0) {
        b = {-b.w, -b.x, -b.y, -b.z};
        d = -d;
    }
    if (d > 0.9995f) {
        return normalized({a.w + (b.w - a.w) * t, a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t,
                           a.z + (b.z - a.z) * t});
    }
    const float theta = std::acos(d);
    const float sa = std::sin(theta);
    const float wa = std::sin((1 - t) * theta) / sa, wb = std::sin(t * theta) / sa;
    return normalized({a.w * wa + b.w * wb, a.x * wa + b.x * wb, a.y * wa + b.y * wb, a.z * wa + b.z * wb});
}

bool finite(const Mat3& r) {
    for (const auto& row : r.m) {
        for (const float v : row) {
            if (!std::isfinite(v)) {
                return false;
            }
        }
    }
    return true;
}

float length(Vec3 v) {
    return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
}

// Two rectangles on the ground overlap (separating axis test). Touching is not overlapping.
template <class F> bool overlap(const F& a, const F& b) {
    const float ac = std::cos(a.heading), as = std::sin(a.heading);
    const float bc = std::cos(b.heading), bs = std::sin(b.heading);
    const std::array<std::array<float, 2>, 4> axes{{{ac, as}, {-as, ac}, {bc, bs}, {-bs, bc}}};
    const float dx = b.x - a.x, dy = b.y - a.y;
    for (const auto& u : axes) {
        const float ra = a.half_length * std::abs(ac * u[0] + as * u[1]) + a.half_width * std::abs(-as * u[0] + ac * u[1]);
        const float rb = b.half_length * std::abs(bc * u[0] + bs * u[1]) + b.half_width * std::abs(-bs * u[0] + bc * u[1]);
        if (std::abs(dx * u[0] + dy * u[1]) >= ra + rb) {
            return false;
        }
    }
    return true;
}

template <class F> float reach_of(const F& f) {
    return std::hypot(f.half_length, f.half_width);
}

} // namespace

// --- MoveToPoint -------------------------------------------------------------------

// Each step covers the share of what is left that one tick of the remaining time is, so the
// unit arrives at the target's place and rotation at the same moment, moving and turning
// evenly, also when the target moves on (it follows the target's present place).
void Simulation::glide_step(Mover& m, Action& a) {
    const std::uint32_t ts = world_.slot(a.other);
    if (ts == World::kNoSlot) {
        m.speed = 0;
        finish_action(m, false);
        return;
    }
    m.route.clear();
    m.next = 0;
    m.slide = 0;
    const Vec3 pos = world_.position(m.slot);
    const Vec3 goal = world_.position(ts);
    const Mat3& goal_rotation = world_.rotation(ts);
    const bool turn = finite(goal_rotation) && finite(world_.rotation(m.slot));
    const Quat from = turn ? to_quat(world_.rotation(m.slot)) : Quat{};
    const Quat to = turn ? to_quat(goal_rotation) : Quat{};
    const float distance = length(goal - pos);
    float left = a.value > 0 ? distance / a.value : 0.0f;
    if (turn && m.vehicle_like() && m.params.mover_class != MoverClass::Airplane) {
        left = std::max(left, angle_between(from, to) / kGlideTurnRate);
    }
    const bool done = left <= dt_;
    const float share = done ? 1.0f : dt_ / left;
    const Vec3 next = done ? goal : lerp(pos, goal, share);
    Mat3 r = turn && !done ? to_mat(slerp(from, to, share)) : goal_rotation;
    if (m.ground_vehicle() && collides(m, pos, next, turn ? heading_of(r) : m.heading)) {
        m.speed = 0;
        finish_action(m, false);
        return;
    }
    place(m, next);
    if (turn) {
        m.heading = heading_of(r);
        const bool upright = r.m[2][2] > 0.999f;
        if (upright) {
            r = rotation_z(m.heading);
        }
        world_.set_rotation(m.slot, r);
        const std::uint32_t f = world_.flags(m.slot);
        world_.set_flags(m.slot, upright ? f | kUpright : f & ~kUpright);
    }
    m.speed = done ? 0.0f : distance * share / dt_;
    if (done) {
        finish_action(m, true);
    }
}

// --- Free places --------------------------------------------------------------------

void Simulation::add_building_footprint(ObjectId id, const Aabb& bounds, float heading) {
    const float ex = (bounds.max.x - bounds.min.x) * 0.5f, ey = (bounds.max.y - bounds.min.y) * 0.5f;
    if (!(ex > 0) || !(ey > 0) || !std::isfinite(ex) || !std::isfinite(ey)) {
        return; // no model bounds known
    }
    Footprint f;
    f.id = id;
    f.x = (bounds.min.x + bounds.max.x) * 0.5f;
    f.y = (bounds.min.y + bounds.max.y) * 0.5f;
    // The rectangle whose turned outline fits the bounds (the map keeps only those). Near 45
    // degrees length and width cannot be told apart: the square inside the bounds.
    const float c = std::abs(std::cos(heading)), s = std::abs(std::sin(heading));
    const float det = c * c - s * s;
    const float half_l = std::abs(det) >= 0.3f ? (c * ex - s * ey) / det : 0.0f;
    const float half_w = std::abs(det) >= 0.3f ? (c * ey - s * ex) / det : 0.0f;
    if (half_l > 0 && half_w > 0) {
        f.half_length = half_l;
        f.half_width = half_w;
        f.heading = heading;
    } else {
        f.half_length = f.half_width = std::min(ex, ey) * std::numbers::sqrt2_v<float> * 0.5f;
        f.heading = kPi / 4;
    }
    building_footprints_.push_back(f);
}

Simulation::Footprint Simulation::footprint_of(const Mover* m, std::uint32_t slot, Vec3 pos, float heading) const {
    Footprint f;
    f.id = world_.id(slot);
    f.x = pos.x;
    f.y = pos.y;
    f.heading = heading;
    if (m && m->params.length > 0 && m->params.width > 0) {
        f.half_length = m->params.length * 0.5f;
        f.half_width = m->params.width * 0.5f;
    } else {
        f.half_length = f.half_width = std::max(world_.radius_xy(slot), kMinFootprint * 0.5f);
    }
    return f;
}

// Plan against live Move actions, including vehicles waiting for a worker route.
// A replaced action immediately loses its reservation. Once parked, the physical
// vehicle takes over from the reservation in free_places().
ParkingSlot Simulation::parking_slot(const Mover& m, const Action& move) const {
    const Vec3 from = world_.position(m.slot);
    const Vec3 target = move.target;
    // The trailer's rear must reach the ramp. A shoulder or a queue along the
    // adjacent road would change the launch location selected by the script.
    if (move.type == Action::Type::Move && move.path) {
        if (const auto* stage = trailer_stage(move.path)) return {target, stage->direction * -1.f, move.serial};
    }
    const bool refresh = m.parking.serial == move.serial && m.parking.trailing;
    const float approach = heading_to(from, target);
    Vec3 direction = refresh ? m.parking.direction : Vec3{std::cos(approach), std::sin(approach), 0};
    struct Occupant {
        Vec3 point;
        float clearance;
    };
    std::vector<Occupant> reserved;
    const auto clearance = [&](const Mover& other) {
        return 0.5f * (std::hypot(m.params.length, m.params.width) +
                       std::hypot(other.params.length, other.params.width)) + 80;
    };
    bool shared = refresh;
    for (const Mover& other : world_.movers()) {
        if (other.id == m.id || !other.ground_vehicle() || other.traffic || other.loaded_on ||
            (world_.flags(other.slot) & (kHidden | kInVehicle))) continue;
        const auto* front = other.actions.empty() ? nullptr : &other.actions.front();
        if (front && front->type == Action::Type::Move && front->mode == 0) {
            const bool same = distance_sq_xy(front->target, target) < 1;
            shared |= same;
            if (front->started && other.parking.serial == front->serial) {
                const float gap = clearance(other);
                if (distance_xy(other.parking.point, target) < gap) shared = true;
                reserved.push_back({other.parking.point, gap});
                if (same && !refresh) direction = other.parking.direction;
            }
        } else if (other.collides && other.speed == 0) {
            const Vec3 at = world_.position(other.slot);
            // A stopped car beside a lone click can leave before we arrive.
            // Only displace that click if it is actually inside the parked car.
            const Vec3 delta = target - at;
            if (distance_sq_xy(at, target) > 6000 * 6000) continue;
            const float c = std::cos(other.heading), s = std::sin(other.heading);
            if (std::abs(delta.x * c + delta.y * s) < other.params.length * 0.5f &&
                std::abs(delta.y * c - delta.x * s) < other.params.width * 0.5f) shared = true;
            reserved.push_back({at, clearance(other)});
        }
    }

    Vec3 anchor = target;
    if (const auto road = roads_.nearest(target, false, 500, std::numeric_limits<float>::quiet_NaN(),
                                         under_bridge_possible(target.x, target.y))) {
        const auto& edge = roads_.edges()[road->edge];
        if (road->distance <= edge.half_width && edge.length > 1) {
            Vec3 along = roads_.nodes()[edge.b] - roads_.nodes()[edge.a];
            along.z = 0;
            const float dot = direction.x * along.x + direction.y * along.y;
            direction = along * ((dot < 0 ? -1.0f : 1.0f) / edge.length);
            const auto* shoulders = world_.config().find("oe.park_on_shoulders");
            const float offset = edge.half_width - m.params.width * 0.5f;
            if (shared && (!shoulders || shoulders->value.integer) && offset > 30) {
                anchor = road->point + Vec3{direction.y, -direction.x, 0} * offset;
            }
        }
    }
    const auto available = [&](Vec3 p) {
        return std::none_of(reserved.begin(), reserved.end(), [&](const Occupant& other) {
            return distance_xy(p, other.point) < other.clearance;
        });
    };
    if (!shared) return {target, direction, move.serial, false};

    const float heading = heading_to({}, direction);
    // Keep a short queue behind the click, then try ahead. Extending an
    // approach line through buildings can put the next truck several blocks
    // away. If both sides are blocked, look around the click instead.
    const float step = std::max(100.0f, m.params.length * 0.25f);
    constexpr int reach = 12; // three vehicle lengths, at least 1200 units
    std::vector<Vec3> candidates;
    candidates.reserve(4 * reach + 1);
    const bool shoulder = distance_sq_xy(anchor, target) > 1;
    for (float sign : {-1.0f, 1.0f}) {
        for (int i = sign < 0 ? 0 : 1; i <= reach; ++i) {
            const Vec3 shift = direction * (sign * step * static_cast<float>(i));
            if (!available(anchor + shift)) continue;
            candidates.push_back(anchor + shift);
            if (shoulder && available(target + shift)) candidates.push_back(target + shift);
        }
    }
    // Only followers in the line close gaps. A side spot is not a vacancy
    // at the front of the line, even though its longitudinal offset is zero.
    const auto line_end = candidates.size();
    if (!refresh) {
        const Vec3 across{direction.y, -direction.x, 0};
        for (int i = 1; i <= reach; ++i) {
            const Vec3 shift = across * (step * static_cast<float>(i));
            for (Vec3 p : {target + shift, target - shift}) {
                if (available(p)) candidates.push_back(p);
            }
        }
    }
    // Gather obstacles once for the whole queue and stop at the first fit.
    if (!candidates.empty()) {
        const auto free = free_places(m.id, candidates, target, heading, 0, candidates.size(), 1);
        for (std::size_t i = 0; i < free.size(); ++i) {
            if (!free[i]) continue;
            const Vec3 p = candidates[i];
            const bool trailing = i < line_end && distance_sq_xy(p, anchor) > 1 && distance_sq_xy(p, target) > 1;
            return {p, direction, move.serial, trailing};
        }
    }
    return refresh ? m.parking : ParkingSlot{target, direction, move.serial, false};
}

// A script can stage a vehicle beyond the playable area with no authored entry lane.
// The closest point on the street may itself be outside. Follow the street inward
// until there is room to turn the whole vehicle over to the normal planner.
std::optional<Vec3> Simulation::road_entry(const Mover& m, Vec3 from) const {
    if (grid_.empty() || !m.ground_vehicle() || m.traffic) return std::nullopt;
    const auto cell = grid_.cell_at(from.x, from.y);
    // About half the body outside counts as staged there. With less, the normal planner turns
    // the vehicle back in by itself.
    if (cell && !grid_.reaches_outside(from, m.heading, m.params.length * 0.125f, m.params.width * 0.125f)) {
        return std::nullopt;
    }
    constexpr float kReach = 3200;
    const auto origin = grid_.origin();
    const float xmax = origin.x + static_cast<float>(grid_.width()) * grid_.cell_size();
    const float ymax = origin.y + static_cast<float>(grid_.height()) * grid_.cell_size();
    if (!(from.x >= origin.x - kReach && from.x <= xmax + kReach &&
          from.y >= origin.y - kReach && from.y <= ymax + kReach)) {
        return std::nullopt;
    }
    const auto road = roads_.nearest(from, false, kReach);
    if (!road) return std::nullopt;
    const auto& edge = roads_.edges()[road->edge];
    const float inset = std::hypot(m.params.length, m.params.width) * 0.5f + 50;
    std::optional<Vec3> best;
    const auto search = [&](std::uint32_t node) {
        auto segment = road->edge;
        Vec3 start = road->point;
        float length = distance_xy(start, roads_.nodes()[node]);
        float along = 0;
        float inside_start = 0;
        for (float d = 0; d <= kReach; d += 32) {
            // A street can have several short segments outside the playable area.
            // Keep the sampling interval and clearance across splits, stopping at junctions.
            while (d - along > length || length == 0) {
                const auto adjacent = roads_.edges_at(node);
                if (adjacent.size() != 2) return;
                segment = adjacent[0] == segment ? adjacent[1] : adjacent[0];
                const auto& next = roads_.edges()[segment];
                if (segment == road->edge || next.water || next.street != edge.street || next.length < 1) {
                    return;
                }
                along += length;
                start = roads_.nodes()[node];
                node = next.a == node ? next.b : next.a;
                length = next.length;
            }
            const Vec3 p = lerp(start, roads_.nodes()[node], (d - along) / length);
            if (distance_xy(from, p) > kReach) return;
            const auto at = grid_.cell_at(p.x, p.y);
            if (!at || grid_.open_type(*at) == NavGrid::kOutside) {
                inside_start = d + 32;
                continue;
            }
            if (!grid_.passable(m.params.mover_class, p.x, p.y)) return;
            if (d - inside_start < inset) continue;
            if (!best || distance_sq_xy(from, p) < distance_sq_xy(from, *best)) best = p;
            return;
        }
    };
    search(edge.a);
    search(edge.b);
    if (!best) return std::nullopt;
    // The approach can cross outside cells, never a closed gate or water on the way in.
    const float distance = distance_xy(from, *best);
    for (float d = 0; d < distance; d += 32) {
        const auto p = lerp(from, *best, d / distance);
        const auto at = grid_.cell_at(p.x, p.y);
        if (at && grid_.type_of_cell(*at) != NavGrid::kOutside &&
            !grid_.passable(m.params.mover_class, p.x, p.y)) return std::nullopt;
    }
    return best;
}

bool Simulation::place_free(ObjectId who, Vec3 pos, float heading) const {
    return nearest_free_place(who, pos, heading, 0).has_value();
}

std::optional<Vec3> Simulation::nearest_free_place(ObjectId who, Vec3 pos, float heading,
                                                   float max_radius) const {
    return free_places(who, {&pos, 1}, pos, heading, max_radius).front();
}

// Whether a crane can set `load` down at `point`: a little overlap with a neighbour is fine, a person
// underneath is not.
bool Simulation::crane_spot_free(ObjectId load, Vec3 point) const {
    const std::uint32_t slot = world_.slot(load);
    if (slot == World::kNoSlot) return true;
    const Mover* cargo = world_.mover(load);
    const Mover* carrier = cargo ? world_.mover(cargo->loaded_on) : nullptr;
    float heading = heading_of(world_.rotation(slot));
    Vec3 ground_point = point;
    if (carrier) {
        const Vec3 at = world_.position(carrier->slot);
        ground_point.z = at.z;
        // The load rotates with the boom. A wreck that fits on the riverbank at its
        // original angle can overlap the crane or a bystander once it swings ashore.
        if (const auto* boom = crane(carrier->id); boom && boom->load == load) {
            const auto local = detail::unrotate(world_.rotation(carrier->slot), point - at);
            const auto pose = aim_crane(boom->pose.rig, local, local.z + boom->load_top);
            heading = wrap_angle(carrier->heading + pose.turn + boom->load_heading);
        }
    }
    const float ground = ground_height_near(ground_point);
    Footprint mine = footprint_of(cargo, slot, point, heading);
    mine.half_length *= 0.85f;
    mine.half_width *= 0.85f;
    const float reach = reach_of(mine);
    for (const Footprint& b : building_footprints_) {
        const std::uint32_t bs = world_.slot(b.id);
        if (b.id != load && !b.shaped && bs != World::kNoSlot && !(world_.flags(bs) & kHidden) && overlap(mine, b))
            return false;
    }
    for (const Mover& o : world_.movers()) {
        if (o.id == load || o.loaded_on || o.vehicle || o.house || (world_.flags(o.slot) & (kHidden | kInVehicle | kUnplaced)))
            continue;
        const Vec3 at = world_.position(o.slot);
        const bool person = world_.kind(o.slot) == ObjectKind::Person;
        if ((!person && (!o.vehicle_like() || !o.collides)) || std::abs(at.z - ground) > 300) continue;
        const Footprint f = footprint_of(&o, o.slot, at, o.heading);
        const float r = reach + reach_of(f);
        if (distance_sq_xy(at, point) <= r * r && overlap(mine, f)) return false;
    }
    const Obstacle box{mine.x, mine.y, mine.half_length, mine.half_width, mine.heading, ground + 30, ground + 150, load};
    return !static_obstacles_.blocked(box);
}

std::vector<std::optional<Vec3>> Simulation::free_places(ObjectId who, std::span<const Vec3> points,
                                                         Vec3 centre, float heading,
                                                         float max_radius, std::size_t preferred,
                                                         std::size_t ring_size, bool ashore) const {
    std::vector<std::optional<Vec3>> result(points.size());
    const std::uint32_t slot = world_.slot(who);
    if (slot == World::kNoSlot || !std::isfinite(centre.x) || !std::isfinite(centre.y) ||
        !std::isfinite(heading)) {
        return result;
    }
    max_radius = std::isfinite(max_radius) ? std::clamp(max_radius, 0.0f, kMaxPlacementRadius) : 0.0f;
    const Mover* me = world_.mover(who);
    const Footprint mine = footprint_of(me, slot, centre, heading);
    const float my_reach = reach_of(mine);
    const MoverClass cls = me                                              ? me->params.mover_class
                           : world_.kind(slot) == ObjectKind::Person       ? MoverClass::Civilian
                                                                           : MoverClass::Car;

    const bool afloat = cls == MoverClass::Boat || cls == MoverClass::Ship;
    // Gather what could be in the way of any place the search may look at.
    std::vector<Footprint> boxes;
    float spread = 0;
    for (const Vec3& p : points) spread = std::max(spread, distance_xy(p, centre));
    const float reach = spread + max_radius + my_reach + kSearchMargin;
    // The hull and bank tests below check the actual obstacle heights.
    // A 2D house outline can cover a river or ramp on a different level.
    if (!afloat && !ashore) {
        for (const Footprint& b : building_footprints_) {
            const std::uint32_t bs = world_.slot(b.id);
            if (bs == World::kNoSlot || (world_.flags(bs) & kHidden)) continue;
            if (b.shaped) {
                if (!nav_mesh_.empty()) continue;
                if (const auto* building = unit(b.id); building && !building->collision) continue;
            }
            const float r = reach + reach_of(b);
            if ((b.x - centre.x) * (b.x - centre.x) + (b.y - centre.y) * (b.y - centre.y) <= r * r) {
                boxes.push_back(b);
            }
        }
    }
    for (const Mover& o : world_.movers()) {
        if (o.id == who || !o.vehicle_like() || o.loaded_on || o.vehicle ||
            (world_.flags(o.slot) & (kHidden | kInVehicle)) != 0) {
            continue;
        }
        if (me && std::find(me->waggons.begin(), me->waggons.end(), o.id) != me->waggons.end()) {
            continue;
        }
        if (!o.collides) {
            continue; // a marker: nothing parks clear of it
        }
        const Vec3 op = world_.position(o.slot);
        const Footprint f = footprint_of(&o, o.slot, op, o.heading);
        const float r = reach + reach_of(f);
        if (distance_sq_xy(op, centre) <= r * r) {
            boxes.push_back(f);
        }
    }

    // People unloading from a boat need distinct places, including anyone just
    // disembarked in this same tick. The spatial index is still one frame behind.
    std::vector<Vec3> occupied;
    if (ashore) {
        for (const Mover& person : world_.movers()) {
            if (person.id == who || person.vehicle || person.house ||
                world_.kind(person.slot) != ObjectKind::Person ||
                (world_.flags(person.slot) & (kHidden | kInVehicle | kUnplaced | kCarried))) continue;
            const Vec3 at = world_.position(person.slot);
            if (distance_xy(at, centre) <= reach + detail::kPersonSpacing) occupied.push_back(at);
        }
    }

    const auto search = [&](Vec3 pos) -> std::optional<Vec3> {
    // Keep an off-map spawn marker usable for FindFreePosition, including its
    // second check when the delayed unit appears. Still test all physical blockers.
    const auto entry = !afloat && max_radius > 0 && me ? road_entry(*me, pos) : std::nullopt;
    const bool staging = entry && distance_xy(pos, *entry) <= 1500;
    auto free_at = [&](float x, float y) {
        Footprint f = mine;
        f.x = x;
        f.y = y;
        if (std::any_of(boxes.begin(), boxes.end(), [&](const Footprint& b) { return overlap(f, b); })) {
            return false;
        }
        // A second arrival may need a neighbouring staging point with its own way in.
        const Vec3 candidate{x, y, pos.z};
        if (ashore) {
            const float ground = ground_height_near(candidate);
            if (water_at({x, y, ground})) return false;
            if (nav_mesh_.empty() && static_obstacles_.blocked(
                    {x, y, f.half_length, f.half_width, heading, ground + 30, ground + 150, who})) return false;
            for (const auto& at : occupied)
                if (distance_xy(candidate, at) < detail::kPersonSpacing) return false;
        }
        const bool at_spawn = staging && ((x == pos.x && y == pos.y) ||
                                          (distance_xy(candidate, *entry) <= 1500 && road_entry(*me, candidate)));
        if (afloat) {
            const float z = water_height(x, y).value_or(pos.z);
            if (!grid_.passable(cls, x, y) || !water_at({x, y, z})) return false;
            const Obstacle hull{x, y, f.half_length, f.half_width, heading, z + 30, z + 150, who};
            if (static_obstacles_.blocked(hull)) return false;
        } else if (!nav_mesh_.empty()) {
            const float ground = ground_height_near({x, y, pos.z});
            if (!at_spawn &&
                !nav_mesh_.footprint_passable(cls, {x, y, f.half_length, f.half_width, heading},
                                              under_bridge_possible(x, y)
                                                  ? ground : std::numeric_limits<float>::quiet_NaN())) {
                return false;
            }
            const Obstacle box{x, y, f.half_length, f.half_width, heading, ground + 30, ground + 150, who};
            if (static_obstacles_.blocked(box)) {
                return false;
            }
        } else if (!at_spawn && !grid_.empty()) {
            // The middle, the corners and the middles of the sides on ground it may use.
            const float c = std::cos(heading), s = std::sin(heading);
            for (const float u : {0.0f, -0.9f, 0.9f}) {
                for (const float v : {0.0f, -0.9f, 0.9f}) {
                    const float lx = u * f.half_length, ly = v * f.half_width;
                    if (!grid_.passable(cls, x + c * lx - s * ly, y + s * lx + c * ly)) {
                        return false;
                    }
                }
            }
        }
        return true;
    };

    auto on_ground = [&](float x, float y) {
        Vec3 p{x, y, pos.z};
        if (afloat) {
            p.z = water_height(x, y).value_or(pos.z);
        } else if (!grid_.empty() || terrain_.width >= 2) {
            p.z = ground_height_near(p);
        }
        return p;
    };
    if (free_at(pos.x, pos.y)) {
        return on_ground(pos.x, pos.y);
    }
    // Rings outwards, nearest first; points on a ring about a step apart.
    for (float r = kSearchStep; r <= max_radius + 0.5f; r += kSearchStep) {
        const auto n = std::max(8, static_cast<int>(std::ceil(2 * kPi * r / kSearchStep)));
        for (int i = 0; i < n; ++i) {
            const float angle = 2 * kPi * static_cast<float>(i) / static_cast<float>(n);
            const float x = pos.x + r * std::cos(angle), y = pos.y + r * std::sin(angle);
            if (free_at(x, y)) {
                return on_ground(x, y);
            }
        }
    }
    return std::nullopt;
    };
    std::size_t end = points.size();
    for (std::size_t i = 0; i < end; ++i) {
        if (std::isfinite(points[i].x) && std::isfinite(points[i].y)) result[i] = search(points[i]);
        if (!result[i] || !ring_size) continue;
        if (i < preferred) break;
        end = i + std::min(end - i, ring_size - (i - preferred) % ring_size);
    }
    return result;
}

} // namespace oe::sim
