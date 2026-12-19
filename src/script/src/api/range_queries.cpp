// Range, spatial, and reachability queries for GameObject, Vehicle, and Game
// (docs/sim.md; Stage S2).
#include "api/bridge.hpp"

#include "legacy_api.hpp"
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

// A person asking for room is only in the way of other people: they walk and stand inside the
// round footprint of a vehicle or object (walls are the grid's business), and a firefighter
// beside an engine must find room to put something down.
bool has_overlap_xy(const sim::Simulation& s, sim::ObjectId ignore_id, Vec3 pos, float radius_xy) {
    const bool person = s.world().exists(ignore_id) &&
                        s.world().kind(s.world().slot(ignore_id)) == sim::ObjectKind::Person;
    for (std::uint32_t slot = 0; slot < s.world().size(); ++slot) {
        if (s.world().id(slot) == ignore_id || (person && s.world().kind(slot) != sim::ObjectKind::Person)) {
            continue;
        }
        const std::uint32_t flags = s.world().flags(slot);
        if ((flags & (sim::kHidden | sim::kInVehicle | sim::kInHouse)) != 0) {
            continue;
        }
        const float other_r = s.world().radius_xy(slot);
        const float min_dist = radius_xy + other_r;
        if (min_dist <= 0.0f) {
            continue;
        }
        if (sim::distance_sq_xy(pos, s.world().position(slot)) < min_dist * min_dist) {
            return true;
        }
    }
    return false;
}

bool position_is_free(const sim::Simulation& s, sim::ObjectId ignore_id, sim::MoverClass mc, Vec3 pos,
                      float obj_radius, bool check_collision) {
    if (!s.grid().empty() && !s.grid().passable(mc, pos.x, pos.y)) {
        return false;
    }
    if (check_collision && has_overlap_xy(s, ignore_id, pos, obj_radius)) {
        return false;
    }
    return true;
}

std::optional<Vec3> search_free_ring(const sim::Simulation& s, sim::ObjectId ignore_id, sim::MoverClass mc,
                                     Vec3 center, float max_radius, float obj_radius,
                                     bool check_collision) {
    if (position_is_free(s, ignore_id, mc, center, obj_radius, check_collision)) {
        return center;
    }
    if (!(max_radius > 0.0f)) {
        return std::nullopt;
    }
    const float step = std::max(16.0f, std::min(max_radius, std::max(obj_radius, 32.0f)));
    constexpr int kDirections = 12;
    constexpr float kTwoPi = 6.28318530717958647692f;
    for (float r = step; r <= max_radius + 0.5f * step; r += step) {
        const float clamped_r = std::min(r, max_radius);
        for (int i = 0; i < kDirections; ++i) {
            const float angle = (kTwoPi * static_cast<float>(i)) / static_cast<float>(kDirections);
            const Vec3 candidate{center.x + clamped_r * std::cos(angle),
                                 center.y + clamped_r * std::sin(angle), center.z};
            if (position_is_free(s, ignore_id, mc, candidate, obj_radius, check_collision)) {
                return candidate;
            }
        }
        if (clamped_r >= max_radius) {
            break;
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
        if (slot == caller_slot) {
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
        if (slot == caller_slot) {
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

// **likely**: finds the nearest reachable road/waterway/grid point to target for this vehicle.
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
        if (!s->grid().empty()) {
            p.z = s->ground_height(p.x, p.y);
        }
        out_pos = bridge::vec_to_legacy(p);
        return true;
    };

    if (is_air_class(mc)) {
        return finish(target_pos);
    }

    const bool water = is_water_class(mc);
    if ((water || is_road_vehicle_class(mc)) && !s->roads().edges().empty()) {
        const auto dst = s->roads().nearest(target_pos, water, 1e6f);
        if (dst) {
            if (const auto src = s->roads().nearest(vehi_pos, water, 1e6f)) {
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
    const auto found = search_free_ring(*s, obj_id, mc, center, radius, obj_r, true);
    if (!found) {
        return false;
    }
    Vec3 out = *found;
    if (!s->grid().empty()) {
        out.z = s->ground_height(out.x, out.y);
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
    sim::ObjectId obj_id;
    sim::MoverClass mc;
    float obj_r;
    extract_object_info(*s, obj, obj_id, mc, obj_r);
    const Vec3 center = bridge::vec_from_legacy(pos);

    auto finish = [&](Vec3 p) {
        if (!s->grid().empty()) {
            p.z = s->ground_height(p.x, p.y);
        }
        pos = bridge::vec_to_legacy(p);
        return true;
    };

    const bool water = is_water_class(mc);
    if ((water || is_road_vehicle_class(mc)) && !s->roads().edges().empty()) {
        if (const auto road_pt = s->roads().nearest(center, water, radius)) {
            if (!check_collision || !has_overlap_xy(*s, obj_id, road_pt->point, obj_r)) {
                return finish(road_pt->point);
            }
        }
    }

    if (const auto found = search_free_ring(*s, obj_id, mc, center, radius, obj_r, check_collision)) {
        return finish(*found);
    }
    if (!s->grid().empty()) {
        if (const auto nearest = s->grid().nearest_passable(mc, center, radius)) {
            if (!check_collision || !has_overlap_xy(*s, obj_id, *nearest, obj_r)) {
                return finish(*nearest);
            }
        }
    }
    return false;
}

// **likely**: collects objects within XY bounding radius + margin matching actor_types.
bool GetPotentialCollisions(Actor* actor, ActorList& out_list, float margin, unsigned int actor_types) {
    if (!bridge::valid_ptr(actor)) {
        return false;
    }
    sim::ObjectId obj_id;
    std::uint32_t obj_slot = sim::World::kNoSlot;
    sim::Simulation* s = bound_object(*actor, obj_id, obj_slot);
    if (!s || !(margin >= 0.0f) || !std::isfinite(margin)) {
        return false;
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
