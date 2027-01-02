#include "oe/sim/simulation.hpp"
#include "simulation_timing.hpp"
#include "movement_rules.hpp"
#include "oe/sim/vec.hpp"
#include "vehicle_geometry.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <utility>

namespace oe::sim {

using detail::Clock;
using detail::ms_since;
using detail::kPhaseTime;
using detail::kGiveUpMin;
using detail::kGiveUpMax;
using detail::occupied_getaway;

namespace {

constexpr float kTunnel = 80; // a street this far below the terrain is a tunnel/underpass

constexpr float kPhaseLeast = 3;         // at least this long, to get moving into what holds it
constexpr float kPhaseLimit = 30;        // and for how long at most


constexpr float kJunctionCell = 1024;

std::uint32_t junction_cell(float x, float y) {
    const auto cx = static_cast<std::uint32_t>(static_cast<std::int32_t>(std::floor(x / kJunctionCell)) + 1024);
    const auto cy = static_cast<std::uint32_t>(static_cast<std::int32_t>(std::floor(y / kJunctionCell)) + 1024);
    return (cy << 16) | (cx & 0xffff);
}

} // namespace

void Simulation::add_junction(Junction j) {
    junction_cells_.emplace_back(junction_cell(j.centre.x, j.centre.y), static_cast<std::uint32_t>(junctions_.size()));
    std::sort(junction_cells_.begin(), junction_cells_.end());
    if (j.ruled) junction_reach_ = std::max(junction_reach_, static_cast<std::int32_t>(std::ceil(j.radius / kJunctionCell)));
    junctions_.push_back(std::move(j));
}

void Simulation::build_junctions(const model::Map& map) {
    junctions_.clear();
    junction_cells_.clear();
    build_road_rules(map);
    const auto& nodes = roads_.nodes();
    std::vector<std::uint8_t> degree(nodes.size(), 0);
    std::vector<float> width(nodes.size(), 0);
    for (const auto& e : roads_.edges()) {
        if (e.water) {
            continue;
        }
        for (const std::uint32_t n : {e.a, e.b}) {
            degree[n] = static_cast<std::uint8_t>(std::min(255, degree[n] + 1));
            width[n] = std::max(width[n], e.half_width);
        }
    }
    // Nodes close together (a crossing split into several nodes) make one junction.
    for (std::uint32_t n = 0; n < nodes.size(); ++n) {
        if (degree[n] < 3) {
            continue;
        }
        const float radius = std::max(width[n], 100.0f) + 60;
        const std::uint32_t near = junctions_.empty() ? kNoJunction : junction_at(nodes[n], 1.0f);
        if (near != kNoJunction) {
            Junction& j = junctions_[near];
            if (j.ruled) continue; // of the road network: it knows its size
            j.radius = std::max(j.radius, distance_xy(j.centre, nodes[n]) + radius);
            continue;
        }
        Junction j;
        j.centre = nodes[n];
        j.radius = radius;
        add_junction(std::move(j));
    }
}

std::uint32_t Simulation::junction_at(Vec3 p, float radius_share) const {
    const auto cx = static_cast<std::int32_t>(std::floor(p.x / kJunctionCell));
    const auto cy = static_cast<std::int32_t>(std::floor(p.y / kJunctionCell));
    std::uint32_t best = kNoJunction;
    float best_d = 1e30f;
    const std::int32_t around = junction_reach_;
    for (std::int32_t dy = -around; dy <= around; ++dy) {
        for (std::int32_t dx = -around; dx <= around; ++dx) {
            const std::uint32_t key =
                (static_cast<std::uint32_t>(cy + dy + 1024) << 16) | (static_cast<std::uint32_t>(cx + dx + 1024) & 0xffff);
            auto it = std::lower_bound(junction_cells_.begin(), junction_cells_.end(), std::pair{key, 0u});
            for (; it != junction_cells_.end() && it->first == key; ++it) {
                const Junction& j = junctions_[it->second];
                const float d = distance_xy(p, j.centre);
                if (d < j.radius * radius_share && d < best_d) {
                    best = it->second;
                    best_d = d;
                }
            }
        }
    }
    return best;
}

float Simulation::junction_limit(Mover& m, Vec3 pos, float free_ahead, bool& waits) {
    const auto& r = m.route;
    if (junctions_.empty() || m.next == 0 || m.next >= r.size()) {
        return 1e30f;
    }
    const auto claim = [&](Junction& j) {
        j.holder = m.id;
        j.seen = tick_;
        j.stride = static_cast<std::uint32_t>(std::max(1.0f, std::round(dt_ / base_dt_)));
    };
    const auto is_free = [&](const Junction& j) {
        if (j.holder == m.id || !j.holder || j.seen + j.stride < tick_) {
            return true;
        }
        // A holder that cannot move on (blocked inside) gives up its claim, so the
        // others can clear the way for it.
        const Mover* h = world_.mover(j.holder);
        // A siren takes the junction from anyone without one.
        return !h || h->blocked_time > 4 || (m.siren_call() && !h->siren_call());
    };
    const bool on_path = !m.actions.empty() && m.actions.front().type == Action::Type::FollowPath;
    // The junction the vehicle is in: keep it until out.
    if (const std::uint32_t in = junction_at(pos, 1.0f); in != kNoJunction && !junctions_[in].ruled && junctions_[in].holder == m.id) {
        claim(junctions_[in]);
    }
    // Of a road network: a straight leg may lead right through a junction and end far behind it.
    if (has_road_rules_) {
        constexpr float kRuledReach = 1000;
        float before = 0;
        bool found = false;
        for (std::size_t k = m.next; k < r.size() && before < kRuledReach && !found; ++k) {
            if (!on_path && r[k - 1].half_width <= 0 && r[k].half_width <= 0) break;
            const Vec3 from = k == m.next ? pos : r[k - 1].position, to = r[k].position;
            const float length = distance_xy(from, to);
            for (float s = 0; before + s < kRuledReach; s += 200) {
                const std::uint32_t ji = junction_at(lerp(from, to, length > 0 ? std::min(s / length, 1.0f) : 1.0f), 1.0f);
                if (ji != kNoJunction && junctions_[ji].ruled) {
                    const float limit = ruled_junction_limit(m, pos, free_ahead, ji, waits);
                    if (limit < 1e29f) return limit;
                    found = true; // free to go: an old street's junction may still come before it
                }
                if (found || s >= length) break;
            }
            before += length;
        }
    }
    // The next junction on the route within reach.
    constexpr float kReach = 700;
    float along = distance_xy(pos, r[m.next].position);
    for (std::size_t k = m.next; k < r.size() && along < kReach; ++k) {
        if (!on_path && r[k - 1].half_width <= 0 && r[k].half_width <= 0) {
            break; // off the road: no junction rules (map paths, such as traffic's, keep them)
        }
        if (const std::uint32_t ji = junction_at(r[k].position, 0.6f); ji != kNoJunction && !junctions_[ji].ruled) {
            Junction& j = junctions_[ji];
            const float to_edge = along - j.radius;
            if (to_edge <= 0) {
                if (is_free(j)) {
                    claim(j); // in it (or almost): carry on
                }
                return 1e30f;
            }
            const float braking = m.speed * m.speed / (2 * m.params.deceleration);
            // A siren does not wait its turn: it takes the junction early, so the others stop,
            // once nothing on its own approach is still ahead of it.
            if (m.siren_call() && is_free(j)) {
                if (to_edge < braking + 400 && free_ahead > to_edge) {
                    claim(j);
                }
                return 1e30f;
            }
            // Claim when close, and only if the road up to the junction is clear (so a
            // vehicle queued behind others does not hold the junction they wait for).
            if (to_edge < braking + 150 && free_ahead > to_edge && is_free(j)) {
                claim(j);
                return 1e30f;
            }
            if (is_free(j) && to_edge >= braking + 150) {
                return 1e30f; // not close yet
            }
            if (j.holder == m.id) {
                return 1e30f;
            }
            const float stop_at = to_edge - m.params.length * 0.5f - 10;
            return std::sqrt(2 * m.params.deceleration * std::max(0.0f, stop_at));
        }
        if (k + 1 < r.size()) {
            along += distance_xy(r[k].position, r[k + 1].position);
        }
    }
    return 1e30f;
}

void Simulation::build_vehicle_index() {
    vehicle_cells_.clear();
    people_cells_.clear();
    const auto& movers = world_.movers();
    for (std::uint32_t i = 0; i < movers.size(); ++i) {
        const Mover& v = movers[i];
        if (world_.flags(v.slot) & kUnplaced) continue;
        // One that collides with nothing (a marker) is driven through.
        // A vehicle carried by another (on a flatbed, inside) moves with it.
        if (!v.vehicle_like() && !v.vehicle && !v.house &&
            !(world_.flags(v.slot) & (kHidden | kInVehicle | kInHouse)) &&
            !(lod_active_ && v.lod == LodTier::Coarse)) {
            const Vec3 p = world_.position(v.slot);
            const auto cx = static_cast<std::uint32_t>(static_cast<std::int32_t>(std::floor(p.x / kVehicleCell)) + 1024);
            const auto cy = static_cast<std::uint32_t>(static_cast<std::int32_t>(std::floor(p.y / kVehicleCell)) + 1024);
            people_cells_.emplace_back((cy << 16) | (cx & 0xffff), i);
        }
        if (!v.vehicle_like() || !v.collides || v.loaded_on || v.vehicle ||
            (world_.flags(v.slot) & (kHidden | kInVehicle))) {
            continue;
        }
        const float c = std::cos(v.heading), s = std::sin(v.heading);
        const Vec3 p = world_.position(v.slot);
        const float px = p.x + v.params.center_x * c - v.params.center_y * s;
        const float py = p.y + v.params.center_x * s + v.params.center_y * c;
        const float ex = std::abs(c) * v.params.length * 0.5f + std::abs(s) * v.params.width * 0.5f;
        const float ey = std::abs(s) * v.params.length * 0.5f + std::abs(c) * v.params.width * 0.5f;
        const auto x0 = static_cast<std::int32_t>(std::floor((px - ex) / kVehicleCell)) + 1024;
        const auto x1 = static_cast<std::int32_t>(std::floor((px + ex) / kVehicleCell)) + 1024;
        const auto y0 = static_cast<std::int32_t>(std::floor((py - ey) / kVehicleCell)) + 1024;
        const auto y1 = static_cast<std::int32_t>(std::floor((py + ey) / kVehicleCell)) + 1024;
        for (std::int32_t cy = y0; cy <= y1; ++cy) {
            for (std::int32_t cx = x0; cx <= x1; ++cx) {
                vehicle_cells_.emplace_back((static_cast<std::uint32_t>(cy) << 16) |
                                                (static_cast<std::uint32_t>(cx) & 0xffff),
                                            i);
            }
        }
    }
    std::sort(vehicle_cells_.begin(), vehicle_cells_.end());
    std::sort(people_cells_.begin(), people_cells_.end());
    update_crossings();
}

float Simulation::street_block_penalty(Vec3 from, Vec3 to, float half_width, ObjectId ignore) const {
    const Vec3 out = to - from;
    const float out_len = std::max(1.0f, std::hypot(out.x, out.y));
    const Vec3 out_dir{out.x / out_len, out.y / out_len, 0};
    const float hw = std::max(half_width, 100.0f);
    float penalty = 0;
    // The vehicle index only reaches one cell around a point: walk along a long edge, each
    // vehicle counting in the slice it stands in.
    const int slices = std::max(1, static_cast<int>(std::ceil(out_len / kVehicleCell)));
    const float slice = out_len / static_cast<float>(slices);
    for (int i = 0; i < slices; ++i)
    for_each_vehicle_near(from + out_dir * ((static_cast<float>(i) + 0.5f) * slice), [&](const Mover& o) {
        if (o.id == ignore) {
            return;
        }
        const Vec3 rel = world_.position(o.slot) - from;
        const float proj = rel.x * out_dir.x + rel.y * out_dir.y;
        if (proj < -100 || proj > out_len + 100 ||
            std::clamp(static_cast<int>(std::floor(proj / slice)), 0, slices - 1) != i) {
            return;
        }
        const float perp = std::abs(rel.x * (-out_dir.y) + rel.y * out_dir.x);
        if (perp > hw + 80) {
            return;
        }
        if (is_player_unit(o.id)) {
            penalty += 2200.0f;
        } else if (std::abs(o.speed) < 30) {
            penalty += 900.0f;
        }
    });
    return penalty;
}

bool Simulation::entry_clear(const std::string& prototype, Vec3 position, float heading) {
    ensure_prototype(prototype);
    auto body = vehicle_box(position, heading, vehicle_params(prototype));
    body.half_length += 80; // leave a starting gap behind the preceding vehicle
    // The spatial index may not yet include another dispatch from this tick.
    for (const Mover& other : world_.movers()) {
        if (!other.ground_vehicle() || other.loaded_on || other.vehicle || other.house ||
            (world_.flags(other.slot) & (kHidden | kInVehicle | kInHouse | kUnplaced))) continue;
        const auto box = vehicle_box(world_.position(other.slot), other.heading, other.params);
        if (box.z_max > body.z_min && box.z_min < body.z_max && overlaps(body, box)) return false;
    }
    return true;
}

bool Simulation::collides(const Mover& m, Vec3 from, Vec3 to, float heading, ObjectId* hit_by) const {
    const float turn = wrap_angle(heading - m.heading);
    Obstacle last = vehicle_box(from, m.heading, m.params);
    const float reach = std::hypot(last.half_length, last.half_width);
    const float travel = distance_xy(from, to) + std::abs(turn) * reach;
    if (!std::isfinite(travel) || travel > 10000) {
        return true;
    }
    // Bound the movement of every corner, including at high script speeds and low tick rates.
    const int steps = std::max(1, static_cast<int>(std::ceil(travel / 25.f)));
    for (int i = 1; i <= steps; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(steps);
        const Vec3 at = lerp(from, to, t);
        const Obstacle next = vehicle_box(at, m.heading + turn * t, m.params);
        // A bad spawn can already intersect something. Permit escaping that exact shape
        // only as long as penetration decreases. Never exempt the rest of the object.
        const auto blocks = [&](const Obstacle& o) {
            if (o.z_max <= next.z_min || o.z_min >= next.z_max || !overlaps(next, o)) {
                return false;
            }
            return o.z_max <= last.z_min || o.z_min >= last.z_max ||
                   overlap_depth(next, o) >= overlap_depth(last, o);
        };
        bool hit = false;
        // A vehicle can cross a cell boundary earlier in this same tick. The live index
        // tracks this and lets a long vehicle be found even when its centre is far away.
        const auto check = [&](const SpatialIndex::Entry& e) {
            if (world_.flags(e.slot) & (kHidden | kInVehicle | kInHouse | kUnplaced)) return;
            const auto index = world_.mover_index(e.slot);
            if (index == World::kNoSlot) return;
            const Mover& other = world_.movers()[index];
            if (other.id == m.id || (m.ghost_time > 0 && other.id == m.ghost_through) || other.loaded_on ||
                other.vehicle || other.house || !other.collides || tows(m, other.id)) return;
            const Vec3 p = world_.position(other.slot);
            if (blocks(mover_box(p, other))) {
                if (hit_by && (!hit || other.id < *hit_by)) *hit_by = other.id;
                hit = true;
            }
        };
        // A vehicle getting unstuck passes vehicles and people, never what follows.
        if (m.phasing_time < 0) {
            const auto& index = world_.spatial();
            const float range = reach + std::max(200.f, index.max_reach(SpatialGroup::Vehicle));
            index.for_box(SpatialGroup::Vehicle, at.x - range, at.y - range, at.x + range, at.y + range,
                          check);
            if (!hit && m.ground_vehicle()) {
                const float edge = reach + 26;
                index.for_box(SpatialGroup::Person, at.x - edge, at.y - edge, at.x + edge, at.y + edge,
                              check);
            }
            if (hit) return true;
        }
        if (m.ground_vehicle() && !grid_.empty()) {
            // Map traffic enters and leaves beyond the grid. A water cell on the map,
            // however, requires a bridge, even for an authored path or a parking glide.
            const auto cell = grid_.cell_at(at.x, at.y);
            if (cell && grid_.water_cell(*cell)) {
                if (hit_by) *hit_by = {};
                return true;
            }
        }
        if (m.ground_vehicle() && !static_obstacles_.empty()) {
            static_obstacles_.near(at.x, at.y, reach, [&](const Obstacle& o) {
                if (!hit && o.id != m.id && blocks(o)) hit = true;
            });
            if (hit) {
                if (hit_by) *hit_by = {};
                return true;
            }
        }
        last = next;
    }
    return false;
}

bool Simulation::oncoming_clear(const Mover& m, float distance, float half_width, ObjectId ignore) const {
    const LegLanes lanes = m.next > 0 && m.next <= m.route.size() ? m.route[m.next - 1].lanes : LegLanes{};
    if (lanes.known && !lanes.can_pass()) return false;
    const float over = lanes.passing - lanes.usual; // where the other lane is, seen from this one
    const Vec3 p = world_.position(m.slot);
    const Vec3 fwd{std::cos(m.heading), std::sin(m.heading), 0};
    // The other lane: left of this vehicle's own (side < 0), about one lane over.
    const float near_side = -std::max(40.0f, half_width * 0.3f), far_side = -(half_width * 1.5f + 200);
    bool clear = true;
    for (float step = 0; step <= distance + kVehicleCell && clear; step += kVehicleCell) {
        for_each_vehicle_near(p + fwd * step, [&](const Mover& o) {
            if (!clear || o.id == m.id || o.id == ignore || tows(m, o.id)) {
                return;
            }
            const Vec3 rel = world_.position(o.slot) - p;
            const float ahead = rel.x * fwd.x + rel.y * fwd.y, side = rel.x * fwd.y - rel.y * fwd.x;
            const bool coming = std::abs(o.speed) > 10 && std::cos(o.heading - m.heading) < 0.3f;
            if (lanes.known) {
                const float from = m.lane_offset + (m.overtake_time > 0 ? lanes.passing - lanes.usual : 0);
                if (std::abs(rel.z) > 300 || ahead > distance || std::abs(side + from - over) > 110) return;
                if (coming) clear = clear && ahead < -m.params.length;
                else if (!o.making_way) // the same way: room to move over, and nobody faster just behind
                    clear = clear && (ahead > m.params.length + 400 ||
                                      ahead < -m.params.length - 100 - 2 * std::max(0.0f, o.speed - m.speed));
                return;
            }
            if (std::abs(rel.z) > 300 || ahead < -m.params.length || ahead > distance || side > near_side ||
                side < far_side) {
                return;
            }
            if (o.making_way && !coming) return; // pulled over for this siren
            clear = !coming && ahead > 600; // something standing in the other lane, close: not now
        });
    }
    return clear;
}

void Simulation::set_on_ground(Mover& m, Vec3 pos, float heading, float road_z, float road_slope) {
    const float c = std::cos(heading), s = std::sin(heading);
    const float hl = std::max(m.params.length * 0.4f, 1.0f), hw = std::max(m.params.width * 0.4f, 1.0f);
    // On a road, take the higher of the terrain and the street deck per wheel so bridge
    // crossings transition smoothly without dipping into the bank and jumping onto the deck.
    // A street far below the terrain is a tunnel/underpass and keeps its own height.
    const bool on_road = std::isfinite(road_z);
    const bool tunnel = on_road && road_z < terrain_height(pos.x, pos.y) - kTunnel;
    auto surface = [&](float along, float across) {
        if (tunnel) {
            return road_z + road_slope * along;
        }
        const float x = pos.x + c * along - s * across, y = pos.y + s * along + c * across;
        if (on_road) {
            return std::max(terrain_height(x, y), road_z + road_slope * along);
        }
        return ground_height_near({x, y, pos.z});
    };
    const float front = surface(hl, 0), back = surface(-hl, 0), left = surface(0, hw), right = surface(0, -hw);
    pos.z = std::max(surface(0, 0), (front + back + left + right) * 0.25f); // on a crest: not into it
    place(m, pos);
    const float sx = std::clamp((front - back) / (2 * hl), -0.6f, 0.6f);
    const float sy = std::clamp((left - right) / (2 * hw), -0.6f, 0.6f);
    if (std::abs(sx) < 0.003f && std::abs(sy) < 0.003f) {
        world_.set_rotation(m.slot, rotation_z(heading));
        world_.set_flags(m.slot, world_.flags(m.slot) | kUpright);
        return;
    }
    // Tilted with the ground: forward axis up the slope, up axis the ground's normal.
    auto normalize = [](Vec3 v) {
        const float l = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
        return l > 0 ? v * (1 / l) : Vec3{0, 0, 1};
    };
    const Vec3 x = normalize({1, 0, sx});
    const Vec3 z = normalize({-sx, -sy, 1});
    const Vec3 y{z.y * x.z - z.z * x.y, z.z * x.x - z.x * x.z, z.x * x.y - z.y * x.x};
    Mat3 r;
    const Vec3 axes[3] = {x, y, z};
    for (int j = 0; j < 3; ++j) { // column j: the axis turned by the heading
        r.m[0][j] = c * axes[j].x - s * axes[j].y;
        r.m[1][j] = s * axes[j].x + c * axes[j].y;
        r.m[2][j] = axes[j].z;
    }
    world_.set_rotation(m.slot, r);
    world_.set_flags(m.slot, world_.flags(m.slot) & ~kUpright);
}

bool Simulation::recover_vehicle(Mover& m) {
    const auto cls = m.params.mover_class;
    // An evading car has a road route of its own. It can manoeuvre round a parked
    // vehicle even before anyone pursues it. Pursuers must keep following the trail.
    const bool evading = !m.actions.empty() && m.actions.front().type == Action::Type::Evade;
    const bool moving_to_point = !m.actions.empty() && m.actions.front().type == Action::Type::Move;
    const bool following = !m.actions.empty() && m.actions.front().type == Action::Type::FollowPath;
    if (m.stopped_by_roadblock || m.recovery_delay > 0 || m.phasing_time >= 0 || m.ghost_time > 0 ||
        cls == MoverClass::Boat || cls == MoverClass::Ship) {
        return false;
    }
    const bool escaping = (moving_to_point || following) && occupied_getaway(*this, m);
    const bool patrol = following && !m.traffic && !m.chasing && is_player_unit(m.id);
    if (!escaping && !patrol && (m.traffic || following || (!evading && !moving_to_point && !is_player_unit(m.id)))) {
        return false;
    }
    const auto start = Clock::now();
    ++stats_.routes_planned;
    // 5, 10, 20, 40 s: a driver with no way out must not search for one all the time.
    m.recovery_delay = static_cast<float>(5 << std::min<int>(m.recovery_tries, 3));
    m.recovery_tries = static_cast<std::uint8_t>(std::min(m.recovery_tries + 1, 3));
    const Vec3 target = m.route.back().position;
    PathPlan* plan = begin_plan(m, PathPlanner::Vehicle, world_.position(m.slot), target);
    if (plans_in_background(m)) {
        submit_plan(m, target, false, plan, true);
        m.speed = 0;
        stats_.planning_ms += ms_since(start);
        return true;
    }
    const bool found = search_way_out(m, plan, plan_view(m), road_search_);
    if (found) {
        reset_after_recovery(m);
    }
    const double ms = ms_since(start);
    stats_.planning_ms += ms;
    end_plan(plan, m, found, ms);
    return found;
}

void Simulation::update_phasing(Mover& m, bool on_route) {
    if (m.phasing_time < 0) {
        ++driving_stats_.phasings;
        m.phasing_time = 0;
        m.jam_time = 0;
        m.reverse_time = 0;
        return;
    }
    m.phasing_time += dt_;
    const Vec3 pos = world_.position(m.slot);
    bool overlapping = false;
    Obstacle body = vehicle_box(pos, m.heading, m.params);
    body.half_length += 20; // some room, not merely not touching
    body.half_width += 20;
    for_each_vehicle_near(pos, [&](const Mover& o) {
        if (!overlapping && o.id != m.id && !tows(m, o.id) && std::abs(world_.position(o.slot).z - pos.z) <= 120) {
            overlapping = overlaps(body, vehicle_box(world_.position(o.slot), o.heading, o.params));
        }
    });
    if ((!overlapping && on_route && m.phasing_time > kPhaseLeast) || m.phasing_time > kPhaseLimit) {
        m.phasing_time = -1;
        m.jam_time = 0;
    }
}

bool Simulation::stranded(Mover& m) {
    constexpr float kHopeless = 60; // seconds: recover_vehicle has had four searches by then
    const Vec3 pos = world_.position(m.slot);
    // Another vehicle on its way will drive on; a parked one, or a person standing there, will not.
    const Mover* other = world_.mover(m.blocker);
    const bool waits = m.queued || (other && other->vehicle_like() && !other->actions.empty());
    if (distance_xy(pos, m.stranded_at) > 150 || waits) {
        m.stranded_at = pos;
        m.stranded_time = 0;
        return false;
    }
    m.stranded_time += dt_;
    if (m.stranded_time < kHopeless || m.traffic || m.chasing || !is_player_unit(m.id) || m.actions.empty() ||
        m.actions.front().type != Action::Type::Move) {
        return false;
    }
    m.stranded_time = 0;
    return true;
}

bool Simulation::manoeuvre(Mover& m) {
    constexpr float kReverse = 150, kTurning = 250;
    constexpr float kBlockedGiveUp = 8; // seconds
    const Waypoint& from = m.route[m.next - 1];
    const float gear = static_cast<float>(from.gear);
    const Vec3 to = m.route[m.next].position;
    const Vec3 pos = world_.position(m.slot);
    const float dt = dt_;
    m.backing = false;
    m.reverse_time = 0;
    m.queued = false;
    m.stuck_time = 0;
    if (m.speed * gear < 0) {
        m.speed = 0; // stopped to change direction
    }
    const float left = distance_xy(pos, to);
    // Brake for the end and for a change of direction; slower in turns and in reverse.
    float ahead = left;
    std::size_t last = m.next;
    while (last + 1 < m.route.size() && m.route[last].gear == from.gear && ahead < 2000) {
        ahead += distance_xy(m.route[last].position, m.route[last + 1].position);
        ++last;
    }
    // The heading the leg ends with: the planned one, or along the leg.
    const float planned = m.route[m.next].heading;
    const float want = std::isfinite(planned) ? planned
                       : left > 5            ? wrap_angle(heading_to(pos, to) + (from.gear < 0 ? kPi : 0.0f))
                                             : m.heading;
    const float turn = wrap_angle(want - m.heading);
    float top = from.gear < 0 ? kReverse : std::abs(turn) > 0.15f ? kTurning : m.params.max_speed * 0.6f;
    top = std::min(top, std::max(60.0f, std::sqrt(2 * m.params.deceleration * ahead)));
    const float speed = std::max(std::min(std::abs(m.speed) + m.params.acceleration * dt, top),
                                 std::abs(m.speed) - m.params.deceleration * dt);
    const float step = std::min(speed * dt, left);
    Vec3 next = left > 1e-3f ? pos + (to - pos) * (step / left) : to;
    float heading = m.heading;
    if (std::isfinite(planned)) {
        // Turned evenly over what is left of the leg: the poses between two points of the plan are
        // the ones the search tested. Steering towards the next point lagged behind them, and a
        // long vehicle's corners swung into what the plan had missed by a hand's breadth.
        heading = wrap_angle(heading + turn * (left > step ? step / left : 1.0f));
    } else if (left > 5) {
        const float yaw = 1.5f * speed / std::max(m.params.turn_radius, 120.0f) * dt;
        heading = wrap_angle(heading + std::clamp(turn, -yaw, yaw));
    }
    if (m.phasing_time >= 0 || (setup_.unstuck_player_vehicles && !m.chasing && m.jam_time > kPhaseTime &&
                                world_.owner(m.slot) != kNoPlayer)) {
        update_phasing(m, true);
    }
    if (collides(m, pos, next, heading, &m.blocker)) {
        m.speed = 0;
        m.jam_time += dt;
        m.blocked_time += dt;
        if (stranded(m)) {
            return true;
        }
        if (m.blocked_time >= 2 && recover_vehicle(m)) {
            return false;
        }
        if (m.blocked_time > kBlockedGiveUp && !m.traffic && !m.redirect_source &&
            !m.actions.empty() && m.actions.front().type == Action::Type::Move) {
            // A wait partway through a detour is not arrival. Keep the route and
            // let the next recovery attempt use a fresh snapshot of the queue.
            const float near_goal = std::clamp(m.params.length * 1.5f, kGiveUpMin, kGiveUpMax);
            if (distance_xy(pos, m.route.back().position) > near_goal) {
                return false;
            }
            m.blocked_time = 0;
            return true;
        }
        return false;
    }
    m.blocked_time = 0;
    m.jam_time = std::max(0.0f, m.jam_time - 2 * dt);
    m.speed = speed * gear;
    m.heading = heading;
    set_on_ground(m, next, heading, std::numeric_limits<float>::quiet_NaN(), 0);
    if (left - step < 1) {
        ++m.next;
        if (m.next >= m.route.size()) {
            m.speed = 0;
            return true;
        }
        Waypoint& on = m.route[m.next - 1];
        if (on.gear == 0 && on.half_width > 0) {
            // It stands in its lane already: the road's middle is that much to the left. Taking
            // this point for the middle steered it a lane further right, over the kerb.
            on.position = on.position - right_of(on.position, m.route[m.next].position) * on.lane_distance(kUsualLane);
            m.lane_offset = m.lane_target = 0;
        }
    }
    return false;
}

namespace {

// Unlike a car, a boat cannot step over a low wall at the waterline.
Obstacle hull_box(Vec3 at, float heading, const MoverParams& params) {
    auto hull = vehicle_box(at, heading, params);
    hull.z_min = at.z;
    return hull;
}

bool hull_moves_into(const MoverParams& params, Vec3 from, Vec3 to, float start, float end,
                     const Obstacle& body) {
    const auto now = hull_box(from, start, params);
    if (body.z_max <= std::min(from.z, to.z) || body.z_min >= std::max(now.z_max, to.z + 150)) return false;
    const float turn = wrap_angle(end - start);
    const float travel = distance_xy(from, to) + std::abs(turn) * std::hypot(now.half_length, now.half_width);
    const float step = std::min(now.half_width, std::max(1.f, body.half_width));
    const int steps = std::max(1, static_cast<int>(std::ceil(travel / step)));
    const auto penetration = [&](const Obstacle& hull) {
        if (body.z_max <= hull.z_min || body.z_min >= hull.z_max || !overlaps(hull, body)) return 0.f;
        return overlap_depth(hull, body);
    };
    float depth = penetration(now);
    for (int i = 1; i <= steps; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(steps);
        const auto pose = hull_box(lerp(from, to, t), start + turn * t, params);
        const float overlap = penetration(pose);
        if (overlap > depth) return true;
        depth = overlap;
    }
    return false;
}

} // namespace

bool Simulation::vessel_fits(const Mover& m, Vec3 at, float heading) const {
    const auto hull = hull_box(at, heading, m.params);
    const float c = std::cos(heading), s = std::sin(heading);
    for (float x : {-hull.half_length, 0.f, hull.half_length}) {
        for (float y : {-hull.half_width, 0.f, hull.half_width}) {
            if (!grid_.passable(m.params.mover_class, at.x + x * c - y * s, at.y + x * s + y * c))
                return false;
        }
    }
    return !aerial_obstacles_.blocked(hull);
}

bool Simulation::vessel_hits_shore(const Mover& m, Vec3 to, float from_heading, float to_heading) const {
    if (!m.collides || aerial_obstacles_.empty()) return false;
    const Vec3 from = world_.position(m.slot);
    const float reach = distance_xy(from, to) + 0.5f * std::hypot(m.params.length, m.params.width);
    bool blocked = false;
    // The full height index includes low quays and bridge piers omitted by the road filter.
    aerial_obstacles_.near(from.x, from.y, reach, [&](const Obstacle& body) {
        if (!blocked && hull_moves_into(m.params, from, to, from_heading, to_heading, body)) blocked = true;
    });
    return blocked;
}

bool Simulation::vessel_must_wait(Mover& m, Vec3 to, float old_heading) {
    if (!m.collides) return false;
    const Vec3 from = world_.position(m.slot);
    const Obstacle next = hull_box(to, m.heading, m.params);
    ObjectId blocker;
    const auto check = [&](const SpatialIndex::Entry& e) {
        if (world_.flags(e.slot) & (kHidden | kInVehicle | kInHouse | kUnplaced)) return;
        const auto index = world_.mover_index(e.slot);
        if (index == World::kNoSlot) return;
        const Mover& other = world_.movers()[index];
        const auto cls = other.params.mover_class;
        if (other.id == m.id || (cls != MoverClass::Boat && cls != MoverClass::Ship) || other.loaded_on ||
            other.vehicle || !other.collides || tows(m, other.id)) return;
        const Obstacle body = hull_box(world_.position(e.slot), other.heading, other.params);
        if (!hull_moves_into(m.params, from, to, old_heading, m.heading, body)) return;
        if (!blocker || other.id < blocker) blocker = other.id;
    };
    const auto& index = world_.spatial();
    const float range = std::hypot(next.half_length, next.half_width) +
                        std::max(200.f, index.max_reach(SpatialGroup::Vehicle));
    index.for_box(SpatialGroup::Vehicle, std::min(from.x, to.x) - range, std::min(from.y, to.y) - range,
                  std::max(from.x, to.x) + range, std::max(from.y, to.y) + range, check);

    if (m.blocker != blocker) m.blocked_time = 0;
    m.blocker = blocker;
    if (blocker) m.blocked_time += dt_;
    return static_cast<bool>(blocker);
}

void Simulation::detour_vessel(Mover& m) {
    const auto* other = world_.mover(m.blocker);
    if (!other || m.next >= m.route.size()) return;
    const auto here = world_.position(m.slot);
    const auto there = world_.position(other->slot);
    const auto body = mover_box(there, *other);
    const auto own = mover_box(here, m);
    const auto goal = m.route[m.next].position;
    const auto along = heading_to(here, goal);
    const Vec3 forward{std::cos(along), std::sin(along), 0};
    const Vec3 side{forward.y, -forward.x, 0};
    const float cos_angle = std::abs(std::cos(other->heading - along));
    const float sin_angle = std::abs(std::sin(other->heading - along));
    // Clear the other hull even while turning at either end of the parallel leg.
    const float reach = cos_angle * body.half_length + sin_angle * body.half_width +
                        std::hypot(own.half_length, own.half_width) + 1;
    const float offset = sin_angle * body.half_length + cos_angle * body.half_width + own.half_width + 1;
    const float run = 2 * own.half_length;
    // Keep the reverse leg on our own centreline. Turning towards the other
    // boat's centreline at this distance can put the bow straight into it.
    const auto delta = there - here;
    const float gap = delta.x * forward.x + delta.y * forward.y;
    const Vec3 start = here - forward * std::max(0.f, reach + run - gap);
    const auto clear = [&](Vec3 a, Vec3 b) {
        return grid_.line_passable(m.params.mover_class, a, b);
    };
    // Back away before turning. Try starboard first so oncoming vessels separate.
    for (const float sign : {1.f, -1.f}) {
        const auto lane = there + side * (sign * offset);
        const std::array<Vec3, 5> leg{here, start, lane - forward * reach, lane + forward * reach, goal};
        bool valid = true;
        for (std::size_t i = 1; i < leg.size() && valid; ++i) {
            const Vec3 a = leg[i - 1], b = leg[i];
            if (!clear(a, b)) {
                valid = false;
                break;
            }
            const float heading = i == 1 ? heading_to(b, a) : heading_to(a, b);
            const int steps = std::max(1, static_cast<int>(std::ceil(distance_xy(a, b) / own.half_width)));
            for (int step = 0; step <= steps; ++step) {
                const auto p = lerp(a, b, static_cast<float>(step) / static_cast<float>(steps));
                if (overlaps(vehicle_box(p, heading, m.params), body)) {
                    valid = false;
                    break;
                }
            }
        }
        if (!valid) continue;
        m.route.erase(m.route.begin(), m.route.begin() + static_cast<std::ptrdiff_t>(m.next));
        m.route.insert(m.route.begin(), {{here, 0, false, -1}, {start}, {leg[2]}, {leg[3]}});
        m.next = 1;
        return;
    }
}

} // namespace oe::sim
