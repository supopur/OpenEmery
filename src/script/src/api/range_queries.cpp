// Range, spatial, and reachability queries for GameObject, Vehicle, and Game
// (docs/sim.md; Stage S2).
#include "api/bridge.hpp"

#include "legacy_api.hpp"
#include "oe/model/vehicle_type.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace oe::legacy_api {
namespace {

sim::Simulation* bound_object(const Actor& a, sim::ObjectId& id, std::uint32_t& slot) {
    sim::Simulation* s = bridge::simulation();
    id = bridge::as_object(a);
    if (!s || !id) {
        slot = sim::World::kNoSlot;
        return nullptr;
    }
    slot = s->world().slot(id);
    return slot != sim::World::kNoSlot ? s : nullptr;
}

sim::MoverClass mover_class_of(const sim::Simulation& s, sim::ObjectId id, std::uint32_t slot) {
    if (const sim::Mover* m = s.world().mover(id)) {
        return m->params.mover_class;
    }
    switch (s.world().kind(slot)) {
    case sim::ObjectKind::Person:
        return sim::MoverClass::Civilian;
    case sim::ObjectKind::Vehicle:
        return sim::MoverClass::Car;
    default:
        return sim::MoverClass::Anything;
    }
}

float object_radius_xy(const sim::Simulation& s, std::uint32_t slot) {
    const float r = s.world().radius_xy(slot);
    if (r > 0.0f) {
        return r;
    }
    switch (s.world().kind(slot)) {
    case sim::ObjectKind::Person:
        return 20.0f;
    case sim::ObjectKind::Vehicle:
        return 60.0f;
    default:
        return 0.0f;
    }
}

bool is_road_vehicle_class(sim::MoverClass c) {
    switch (c) {
    case sim::MoverClass::Car:
    case sim::MoverClass::Truck:
    case sim::MoverClass::Offroad:
    case sim::MoverClass::TrackVehicle:
    case sim::MoverClass::SquadCar:
    case sim::MoverClass::Traffic:
        return true;
    default:
        return false;
    }
}

bool is_water_class(sim::MoverClass c) {
    return c == sim::MoverClass::Boat || c == sim::MoverClass::Ship;
}

bool is_air_class(sim::MoverClass c) {
    return c == sim::MoverClass::Airplane || c == sim::MoverClass::HeliLanding;
}

// People may stand beside a vehicle or object (outside its actual body, while
// walls are the grid's business), so vehicles block people by their oriented
// body box rather than their oversized round radius_xy.
struct Blocker {
    Vec3 center;
    float clearance_sq = 0;
    // Non-zero half-extents mark an oriented vehicle box instead of a circle.
    float c = 1, s = 0, hl = 0, hw = 0, margin = 0;
};

// Collect once for the whole search, including objects whose centres lie beyond its boundary.
std::vector<Blocker> blockers_in(const sim::World& world, sim::ObjectId ignore, Vec3 center,
                                 float radius, float obj_radius, bool check_collision) {
    std::vector<Blocker> blockers;
    if (!check_collision) {
        return blockers;
    }
    const bool person = world.exists(ignore) && world.kind(world.slot(ignore)) == sim::ObjectKind::Person;
    const auto& index = world.spatial();
    for (const auto group : {sim::SpatialGroup::Person, sim::SpatialGroup::Vehicle,
                             sim::SpatialGroup::House, sim::SpatialGroup::Object}) {
        if (person && group != sim::SpatialGroup::Person && group != sim::SpatialGroup::Vehicle) {
            continue;
        }
        const float reach = radius + obj_radius + index.max_reach(group);
        index.for_box(group, center.x - reach, center.y - reach, center.x + reach, center.y + reach,
                      [&](const sim::SpatialIndex::Entry& entry) {
            const auto slot = entry.slot;
            const sim::ObjectId id = world.id(slot);
            if (id == ignore ||
                (world.flags(slot) & (sim::kHidden | sim::kInVehicle | sim::kInHouse)) != 0) {
                return;
            }
            if (person && group == sim::SpatialGroup::Vehicle) {
                const sim::Mover* m = world.mover(id);
                if (!m || !m->vehicle_like() || !m->collides) {
                    return;
                }
                const Vec3 at = world.position(slot);
                if (std::abs(at.z - center.z) > 300.0f) {
                    return;
                }
                const float c = std::cos(m->heading);
                const float s = std::sin(m->heading);
                const float hl = m->params.length * 0.5f;
                const float hw = m->params.width * 0.5f;
                if (hl > 0.0f && hw > 0.0f) {
                    const Vec3 box_center{at.x + m->params.center_x * c - m->params.center_y * s,
                                          at.y + m->params.center_x * s + m->params.center_y * c, at.z};
                    const float limit = radius + obj_radius + std::hypot(hl, hw);
                    if (sim::distance_sq_xy(center, box_center) <= limit * limit) {
                        blockers.push_back({box_center, 0.0f, c, s, hl, hw, obj_radius});
                    }
                    return;
                }
            }
            const float clearance = obj_radius + world.radius_xy(slot);
            const float limit = radius + clearance;
            if (clearance > 0 && sim::distance_sq_xy(center, world.position(slot)) <= limit * limit) {
                blockers.push_back({world.position(slot), clearance * clearance});
            }
        });
    }
    return blockers;
}

bool has_overlap_xy(const std::vector<Blocker>& blockers, Vec3 pos) {
    return std::any_of(blockers.begin(), blockers.end(), [&](const Blocker& b) {
        if (b.hl > 0.0f && b.hw > 0.0f) {
            const float dx = pos.x - b.center.x;
            const float dy = pos.y - b.center.y;
            const float lx = dx * b.c + dy * b.s;
            const float ly = -dx * b.s + dy * b.c;
            return std::max(std::abs(lx) - b.hl, std::abs(ly) - b.hw) < b.margin;
        }
        return sim::distance_sq_xy(pos, b.center) < b.clearance_sq;
    });
}

float placement_height(const sim::Simulation& s, sim::ObjectId obj_id, Vec3 at, float requested_z) {
    if (obj_id) {
        const auto slot = s.world().slot(obj_id);
        if (slot != sim::World::kNoSlot && s.world().kind(slot) == sim::ObjectKind::Person) {
            return s.floor_height_near({at.x, at.y, requested_z});
        }
    }
    return s.ground_height(at.x, at.y);
}

bool placement_terrain(const sim::Simulation& s, sim::MoverClass mc, Vec3 pos) {
    if (s.grid().empty()) return true;
    if (!s.grid().passable(mc, pos.x, pos.y)) return false;
    if (!is_water_class(mc)) return true;
    pos.z = s.water_height(pos.x, pos.y).value_or(pos.z);
    return s.water_at(pos);
}

std::optional<Vec3> search_free_ring(const sim::Simulation& s, sim::MoverClass mc, Vec3 center,
                                     float radius, float obj_radius, const std::vector<Blocker>& blockers) {
    const auto free_at = [&](Vec3 pos) {
        return placement_terrain(s, mc, pos) && !has_overlap_xy(blockers, pos);
    };
    if (free_at(center)) {
        return center;
    }
    const float step = std::max(32.0f, obj_radius);
    const int rings = static_cast<int>(std::ceil(radius / step));
    constexpr int kDirections = 12;
    constexpr float kTwoPi = 6.28318530717958647692f;
    for (int ring = 1; ring <= rings; ++ring) {
        const float r = std::min(static_cast<float>(ring) * step, radius);
        for (int i = 0; i < kDirections; ++i) {
            const float angle = (kTwoPi * static_cast<float>(i)) / static_cast<float>(kDirections);
            const Vec3 candidate{center.x + r * std::cos(angle), center.y + r * std::sin(angle), center.z};
            if (free_at(candidate)) {
                return candidate;
            }
        }
    }
    return std::nullopt;
}

GameObject closest_object_in_range(const GameObject& self, float max_range, float min_range,
                                   int actor_types) {
    sim::ObjectId caller_id;
    std::uint32_t caller_slot = sim::World::kNoSlot;
    sim::Simulation* s = bound_object(self, caller_id, caller_slot);
    if (!s || !(max_range >= 0.0f) || !std::isfinite(max_range) || !std::isfinite(min_range)) {
        return {};
    }
    const float min_clamped = std::max(0.0f, min_range);
    if (min_clamped > max_range) {
        return {};
    }
    const Vec3 origin = s->world().position(caller_slot);
    const float min_sq = min_clamped * min_clamped;
    const float max_sq = max_range * max_range;
    const auto type_mask = static_cast<std::uint32_t>(actor_types);

    sim::ObjectId best_id = sim::kNoObject;
    float best_tie = 0;
    float best_dist_sq = std::numeric_limits<float>::infinity();
    for (std::uint32_t slot = 0; slot < s->world().size(); ++slot) {
        if (slot == caller_slot ||
            (s->world().flags(slot) & (sim::kHidden | sim::kInVehicle | sim::kInHouse)) != 0) {
            continue;
        }
        const auto type_bit = static_cast<std::uint32_t>(bridge::actor_type_of(s->world().kind(slot)));
        if ((type_mask & type_bit) == 0) {
            continue;
        }
        const float dist_sq = s->range_distance_sq(slot, origin);
        // Buildings that both hold the point: the one whose origin is nearer.
        const float tie = sim::distance_sq_xy(origin, s->world().position(slot));
        if (dist_sq >= min_sq && dist_sq <= max_sq &&
            (dist_sq < best_dist_sq || (dist_sq == best_dist_sq && tie < best_tie))) {
            best_tie = tie;
            best_dist_sq = dist_sq;
            best_id = s->world().id(slot);
        }
    }
    if (!best_id) {
        return {};
    }
    GameObject out;
    out.oe_kind_ = bridge::kObject;
    out.oe_id_ = best_id.value;
    return out;
}

} // namespace

// --- GameObject --------------------------------------------------------------

GameObjectList GameObject::GetObjectsWithNameInRange(float range, const char* name, int actor_types) {
    sim::ObjectId caller_id;
    std::uint32_t caller_slot = sim::World::kNoSlot;
    sim::Simulation* s = bound_object(*this, caller_id, caller_slot);
    if (!s || !name || !(range >= 0.0f) || !std::isfinite(range)) {
        return {};
    }
    const Vec3 origin = s->world().position(caller_slot);
    const float max_dist_sq = range * range;
    const auto type_mask = static_cast<std::uint32_t>(actor_types);
    const std::string_view target_name(name);

    struct Entry {
        float dist_sq;
        std::uint32_t id;
    };
    std::vector<Entry> matches;
    for (std::uint32_t slot = 0; slot < s->world().size(); ++slot) {
        if (slot == caller_slot ||
            (s->world().flags(slot) & (sim::kHidden | sim::kInVehicle | sim::kInHouse)) != 0) {
            continue;
        }
        const auto type_bit = static_cast<std::uint32_t>(bridge::actor_type_of(s->world().kind(slot)));
        if ((type_mask & type_bit) == 0) {
            continue;
        }
        if (!bridge::equal_ci(s->world().name(slot), target_name)) {
            continue;
        }
        const float dist_sq = sim::distance_sq_xy(origin, s->world().position(slot));
        if (dist_sq <= max_dist_sq) {
            matches.push_back({dist_sq, s->world().id(slot).value});
        }
    }
    std::stable_sort(matches.begin(), matches.end(),
                     [](const Entry& a, const Entry& b) { return a.dist_sq < b.dist_sq; });

    std::vector<bridge::HandleItem> items;
    items.reserve(matches.size());
    for (const Entry& m : matches) {
        items.push_back({bridge::kObject, m.id});
    }
    GameObjectList out;
    std::tie(out.oe_list_id_, out.oe_list_gen_) = bridge::alloc_list(std::move(items));
    return out;
}

GameObject GameObject::GetClosestObjectInRange(float range, int actor_types) {
    return closest_object_in_range(*this, range, 0.0f, actor_types);
}

GameObject GameObject::GetClosestObjectInRange(float range, float min_range, int actor_types) {
    return closest_object_in_range(*this, range, min_range, actor_types);
}

// **likely**: inside the map's playable NavGrid cells (type != kOutside); empty test worlds return true.
bool GameObject::IsInsideMap() {
    sim::ObjectId id;
    std::uint32_t slot = sim::World::kNoSlot;
    sim::Simulation* s = bound_object(*this, id, slot);
    if (!s) {
        return false;
    }
    if (s->grid().empty()) {
        return true;
    }
    const Vec3 pos = s->world().position(slot);
    const auto cell = s->grid().cell_at(pos.x, pos.y);
    return cell.has_value() && s->grid().type_of_cell(*cell) != sim::NavGrid::kOutside;
}

// **likely**: XY distance from this object to the active command click position <= max_dist.
bool GameObject::IsCommandInRange(float max_dist) const {
    sim::ObjectId id;
    std::uint32_t slot = sim::World::kNoSlot;
    sim::Simulation* s = bound_object(*this, id, slot);
    if (!s || !(max_dist >= 0.0f) || !std::isfinite(max_dist)) {
        return false;
    }
    const Vec3 pos = s->world().position(slot);
    return sim::distance_sq_xy(pos, bridge::command_pos()) <= max_dist * max_dist;
}

// **likely**: true when the mover has an active action that is not DeleteOwner.
bool GameObject::CanStopAction() const {
    sim::ObjectId id;
    std::uint32_t slot = sim::World::kNoSlot;
    sim::Simulation* s = bound_object(*this, id, slot);
    if (!s) {
        return false;
    }
    const sim::Mover* m = s->world().mover(id);
    return m && !m->actions.empty() && m->actions.front().type != sim::Action::Type::DeleteOwner;
}

// --- Vehicle -----------------------------------------------------------------

namespace {

// Try the target's near side at successively longer boom extensions first.
// A blocked approach falls back to the closest free spot on the first usable ring.
std::optional<Vec3> crane_approach(const sim::Simulation& s, const sim::Mover& crane, Vec3 target) {
    const auto here = s.world().position(crane.slot);
    const float bearing = std::atan2(here.y - target.y, here.x - target.x);
    // The stowed arm and hook approximate the fixed section. Full extension
    // still uses the shared reach estimate until section lengths are available.
    float fixed = 0;
    if (const auto* unit = s.unit(crane.id)) {
        const auto child = [&](std::string_view name) {
            return std::ranges::find_if(unit->children, [&](const auto& c) {
                return bridge::equal_ci(c.name, name);
            });
        };
        const auto& lists = s.compat_rules().lists;
        const auto it = lists.find("crane_parts");
        const bool configured = it != lists.end() && it->second.size() == 2;
        const auto arm = child(configured ? it->second[0] : "arm");
        const auto hook = child(configured ? it->second[1] : "hook");
        if (arm != unit->children.end() && hook != unit->children.end()) {
            const float length = sim::distance_xy(arm->position, hook->position);
            if (length < sim::kCraneReach) fixed = length;
        }
    }
    constexpr float extensions[] = {0.25f, 0.4f, 0.55f, 0.7f, 0.85f};
    constexpr int kAngles = 18; // every 20 degrees
    // The near side first, then each ring; searched together against one set of obstacles.
    std::vector<Vec3> points;
    points.reserve(std::size(extensions) * (kAngles + 1));
    const auto add = [&](float extension, float angle) {
        const float reach = std::lerp(fixed, sim::kCraneReach, extension);
        points.push_back({target.x + reach * std::cos(angle), target.y + reach * std::sin(angle), target.z});
    };
    for (float extension : extensions) add(extension, bearing);
    for (float extension : extensions) {
        for (int i = 0; i < kAngles; ++i) add(extension, static_cast<float>(-180 + 20 * i) * sim::kPi / 180);
    }
    const auto places = s.free_places(crane.id, points, target, crane.heading, 50, std::size(extensions), kAngles);
    for (std::size_t i = 0; i < std::size(extensions); ++i) {
        if (places[i]) return places[i];
    }
    for (std::size_t ring = 0; ring < std::size(extensions); ++ring) {
        std::optional<Vec3> best;
        for (std::size_t i = 0; i < kAngles; ++i) {
            const auto& p = places[std::size(extensions) + ring * kAngles + i];
            if (p && (!best || sim::distance_sq_xy(*p, here) < sim::distance_sq_xy(*best, here))) best = p;
        }
        if (best) return best;
    }
    return std::nullopt;
}

} // namespace

bool Vehicle::FindReachablePosition(GameObject* target, Vector& out_pos) const {
    sim::ObjectId vehi_id;
    std::uint32_t vehi_slot = sim::World::kNoSlot;
    sim::Simulation* s = bound_object(*this, vehi_id, vehi_slot);
    if (!s || !bridge::valid_ptr(target)) {
        return false;
    }
    const sim::ObjectId target_id = bridge::as_object(*target);
    const std::uint32_t target_slot = target_id ? s->world().slot(target_id) : sim::World::kNoSlot;
    if (target_slot == sim::World::kNoSlot) {
        return false;
    }

    const Vec3 vehi_pos = s->world().position(vehi_slot);
    const Vec3 target_pos = s->world().position(target_slot);
    const sim::MoverClass mc = mover_class_of(*s, vehi_id, vehi_slot);

    auto finish = [&](Vec3 p) {
        if (is_water_class(mc)) {
            p.z = s->water_height(p.x, p.y).value_or(p.z);
        } else if (!s->grid().empty()) {
            p.z = s->ground_height(p.x, p.y);
        }
        out_pos = bridge::vec_to_legacy(p);
        return true;
    };

    if (s->recovery_crane(vehi_id)) {
        const auto* crane = s->world().mover(vehi_id);
        if (!crane || target_id == vehi_id) return false;
        const auto approach = crane_approach(*s, *crane, target_pos);
        return approach && finish(*approach);
    }

    if (is_air_class(mc)) {
        return finish(target_pos);
    }

    if (is_water_class(mc)) {
        // Waterways on the road graph don't know whether a hull fits through
        // shallows or under a deck. Ask the same planner as the subsequent move.
        const auto path = s->find_vehicle_route(vehi_id, target_pos);
        return !path.empty() && finish(path.back());
    }
    if (is_road_vehicle_class(mc) && !s->roads().edges().empty()) {
        const auto dst = s->roads().nearest(target_pos, false, 1e6f);
        if (dst) {
            if (const auto src = s->roads().nearest(vehi_pos, false, 1e6f)) {
                sim::RouteScratch scratch;
                std::vector<sim::RoutePoint> route;
                if (s->roads().find_route(*src, *dst, scratch, route)) {
                    return finish(dst->point);
                }
            } else {
                return finish(dst->point);
            }
        }
    }

    if (!s->grid().empty()) {
        if (auto p = s->grid().nearest_passable(mc, target_pos, 2000.0f)) {
            return finish(*p);
        }
        return false;
    }

    return finish(s->approach_point(target_id, vehi_pos, 100.0f));
}

bool Vehicle::FindReachablePosition(GameObject* target, float& x, float& y, float& z) {
    Vector v;
    if (!static_cast<const Vehicle*>(this)->FindReachablePosition(target, v)) {
        return false;
    }
    x = v.x;
    y = v.y;
    z = v.z;
    return true;
}

// --- Game --------------------------------------------------------------------

namespace Game {

void extract_object_info(const sim::Simulation& s, GameObject* obj, sim::ObjectId& out_id,
                         sim::MoverClass& out_mc, float& out_radius) {
    out_id = sim::kNoObject;
    out_mc = sim::MoverClass::Anything;
    out_radius = 20.0f;
    if (!bridge::valid_ptr(obj)) {
        return;
    }
    out_id = bridge::as_object(*obj);
    if (!out_id) {
        return;
    }
    const std::uint32_t slot = s.world().slot(out_id);
    if (slot != sim::World::kNoSlot) {
        out_mc = mover_class_of(s, out_id, slot);
        out_radius = object_radius_xy(s, slot);
    }
}

// **likely**: searches around pos within radius for a passable point free of overlapping objects.
// A vehicle keeps its rotation and its footprint is checked against the ground it may drive on,
// the map's buildings and other vehicles (Simulation::nearest_free_place; KH's parking command
// turns the vehicle to its marker, then asks this, then puts it there).
bool FindFreePosition(GameObject* obj, Vector& pos, float radius) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !std::isfinite(pos.x) || !std::isfinite(pos.y) || !(radius >= 0.0f) ||
        !std::isfinite(radius)) {
        return false;
    }
    radius = std::min(radius, sim::kMaxPlacementRadius);
    sim::ObjectId obj_id;
    sim::MoverClass mc;
    float obj_r;
    extract_object_info(*s, obj, obj_id, mc, obj_r);
    const Vec3 center = bridge::vec_from_legacy(pos);
    if (const sim::Mover* m = obj_id ? s->world().mover(obj_id) : nullptr; m && m->vehicle_like()) {
        const auto found = s->nearest_free_place(obj_id, center, m->heading, radius);
        if (found) {
            pos = bridge::vec_to_legacy(*found);
        }
        return found.has_value();
    }
    if (obj_id && s->persons().find(obj_id) && s->inside_water(obj_id) && s->water_at(center))
        mc = sim::MoverClass::Boat; // surface placement, even away from a dive site
    const auto blockers = blockers_in(s->world(), obj_id, center, radius, obj_r, true);
    const auto found = search_free_ring(*s, mc, center, radius, obj_r, blockers);
    if (!found) {
        return false;
    }
    Vec3 out = *found;
    if (is_water_class(mc)) {
        out.z = s->water_height(out.x, out.y).value_or(center.z);
    } else if (!s->grid().empty()) {
        out.z = placement_height(*s, obj_id, out, center.z);
    }
    pos = bridge::vec_to_legacy(out);
    return true;
}

// **likely**: finds the nearest walkable/drivable free point within radius using RoadGraph / NavGrid.
bool FindAvailablePosition(GameObject* obj, Vector& pos, float radius, bool check_collision) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !std::isfinite(pos.x) || !std::isfinite(pos.y) || !(radius >= 0.0f) ||
        !std::isfinite(radius)) {
        return false;
    }
    radius = std::min(radius, sim::kMaxPlacementRadius);
    sim::ObjectId obj_id;
    sim::MoverClass mc;
    float obj_r;
    extract_object_info(*s, obj, obj_id, mc, obj_r);
    const Vec3 center = bridge::vec_from_legacy(pos);
    if (obj_id && s->persons().find(obj_id) && s->inside_water(obj_id) && s->water_at(center))
        mc = sim::MoverClass::Boat; // surface placement, even away from a dive site
    const auto blockers = blockers_in(s->world(), obj_id, center, radius, obj_r, check_collision);

    auto finish = [&](Vec3 p) {
        if (is_water_class(mc)) {
            p.z = s->water_height(p.x, p.y).value_or(p.z);
        } else if (!s->grid().empty()) {
            p.z = placement_height(*s, obj_id, p, center.z);
        }
        pos = bridge::vec_to_legacy(p);
        return true;
    };

    const bool water = is_water_class(mc);
    if ((water || is_road_vehicle_class(mc)) && !s->roads().edges().empty()) {
        if (const auto road_pt = s->roads().nearest(center, water, radius)) {
            if ((!water || placement_terrain(*s, mc, road_pt->point)) && !has_overlap_xy(blockers, road_pt->point)) {
                return finish(road_pt->point);
            }
        }
    }

    if (const auto found = search_free_ring(*s, mc, center, radius, obj_r, blockers)) {
        return finish(*found);
    }
    // Keep arbitrarily distant script coordinates out of the grid's integer cell conversion.
    const auto& grid = s->grid();
    const auto origin = grid.origin();
    if (!grid.empty() && center.x >= origin.x - radius && center.y >= origin.y - radius &&
        center.x <= origin.x + static_cast<float>(grid.width()) * grid.cell_size() + radius &&
        center.y <= origin.y + static_cast<float>(grid.height()) * grid.cell_size() + radius) {
        if (const auto nearest = grid.nearest_passable(mc, center, radius)) {
            if ((!water || placement_terrain(*s, mc, *nearest)) && !has_overlap_xy(blockers, *nearest)) {
                return finish(*nearest);
            }
        }
    }
    return false;
}

// **likely**: collects objects within XY bounding radius + margin matching actor_types.
bool GetPotentialCollisions(Actor* actor, ActorList& out_list, float margin, unsigned int actor_types) {
    auto clear_out = [&]() {
        std::tie(out_list.oe_list_id_, out_list.oe_list_gen_) = bridge::alloc_list({});
        return false;
    };
    if (!bridge::valid_ptr(actor)) {
        return clear_out();
    }
    sim::ObjectId obj_id;
    std::uint32_t obj_slot = sim::World::kNoSlot;
    sim::Simulation* s = bound_object(*actor, obj_id, obj_slot);
    if (!s || !(margin >= 0.0f) || !std::isfinite(margin)) {
        return clear_out();
    }
    const Vec3 origin = s->world().position(obj_slot);
    const float obj_r = s->world().radius_xy(obj_slot);

    std::vector<bridge::HandleItem> items;
    for (std::uint32_t slot = 0; slot < s->world().size(); ++slot) {
        if (slot == obj_slot) {
            continue;
        }
        const std::uint32_t flags = s->world().flags(slot);
        if ((flags & (sim::kHidden | sim::kInVehicle | sim::kInHouse)) != 0) {
            continue;
        }
        const auto type_bit = static_cast<unsigned int>(bridge::actor_type_of(s->world().kind(slot)));
        if ((actor_types & type_bit) == 0) {
            continue;
        }
        const float max_dist = obj_r + margin + s->world().radius_xy(slot);
        if (sim::distance_sq_xy(origin, s->world().position(slot)) <= max_dist * max_dist) {
            items.push_back({bridge::kObject, s->world().id(slot).value});
        }
    }
    const bool any = !items.empty();
    std::tie(out_list.oe_list_id_, out_list.oe_list_gen_) = bridge::alloc_list(std::move(items));
    return any;
}

} // namespace Game

} // namespace oe::legacy_api
