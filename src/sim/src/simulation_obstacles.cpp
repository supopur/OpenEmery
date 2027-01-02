#include "oe/sim/simulation.hpp"
#include "simulation_animation.hpp"
#include "simulation_names.hpp"
#include "simulation_placement.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <string_view>

namespace oe::sim {

using detail::update_walk_grid;
using detail::lower_ascii;
using detail::house_extent;
using detail::kind_of;
using detail::footprint;

namespace {

// Ignore bounds without collision shapes for plants (their bounds are the crown),
// road and rail pieces, signs and poles, parts of other things, effects and helpers (likely; the
// prototypes' "router collision" flag is not read yet, docs/sim.md "People: the nav grid").
constexpr std::string_view kWalkThrough[] = {
    "trees", "bushes", "plants", "particles", "objectchildren", "housechildren", "vehicleparts",
    "dummy", "debris", "highway", "bridges", "railway", "signs", "verkehrszeichen",
    "lanterns", "_lsa", "equipment"};

// The rectangle whose turned outline fits world bounds: half length, half width and heading.
// Near 45 degrees the two cannot be told apart: the square inside the bounds.
std::array<float, 3> rect_in_bounds(const Aabb& b, float heading) {
    const float ex = (b.max.x - b.min.x) * 0.5f, ey = (b.max.y - b.min.y) * 0.5f;
    const float c = std::abs(std::cos(heading)), s = std::abs(std::sin(heading));
    const float det = c * c - s * s;
    const float half_l = std::abs(det) >= 0.3f ? (c * ex - s * ey) / det : 0.0f;
    const float half_w = std::abs(det) >= 0.3f ? (c * ey - s * ex) / det : 0.0f;
    if (half_l > 0 && half_w > 0) {
        return {half_l, half_w, heading};
    }
    const float half = std::min(ex, ey) * std::numbers::sqrt2_v<float> * 0.5f;
    return {half, half, kPi / 4};
}

} // namespace

bool Simulation::surface_lets_in(const std::string& prototype,
                                 std::initializer_list<MoverClass> movers) const {
    const auto it = setup_.units.find(lower_ascii(prototype));
    if (it == setup_.units.end() || !setup_.terrain_types) {
        return false;
    }
    const model::TerrainType* type = setup_.terrain_types->find(it->second.surface_terrain);
    return type && std::ranges::all_of(movers, [type](MoverClass c) { return type->speed_of(c) > 0; });
}

bool Simulation::helicopter_pose_clear(const Mover& m, Vec3 point, float heading, MoverClass cls,
                                       float margin) const {
    const Vec3 current = world_.position(m.slot);
    const bool lifting = cls == MoverClass::Airplane && point.z > current.z &&
                         point.x == current.x && point.y == current.y && heading == m.heading;
    // Landing uses the entire aircraft, including offset parts such as the tail.
    // The parking test projects all vehicles onto the ground and misses overhead obstacles.
    const auto clear = [&](Obstacle box) {
        box.half_length += margin;
        box.half_width += margin;
        box.z_min -= margin;
        box.z_max += margin;
        // On vertical ascent only the newly swept volume can introduce a
        // collision. Let an aircraft lift away from existing pad overlaps.
        if (lifting) box.z_min = std::max(box.z_min, box.z_max - (point.z - current.z));
        const float radius = std::hypot(box.half_length, box.half_width);
        bool hit = false;
        aerial_obstacles_.near(box.x, box.y, radius, [&](const Obstacle& o) {
            if (hit || o.id == m.id || (lifting && o.z_min < box.z_min) || o.z_max <= box.z_min || o.z_min >= box.z_max || !overlaps(box, o))
                return;
            const auto slot = world_.slot(o.id);
            hit = slot != World::kNoSlot && !surface_lets_in(world_.prototype(slot), {cls});
        });
        if (hit) return false;
        const auto& spatial = world_.spatial();
        for (auto group : {SpatialGroup::Person, SpatialGroup::Vehicle}) {
            // Include the largest supported vehicle even for spawns without map bounds.
            const float size = group == SpatialGroup::Person ? 20.f : 1600.f;
            const float range = radius + std::max(size, spatial.max_reach(group));
            spatial.for_box(group, box.x - range, box.y - range, box.x + range, box.y + range,
                            [&](const SpatialIndex::Entry& e) {
                if (hit || e.slot == m.slot || (world_.flags(e.slot) &
                    (kHidden | kInVehicle | kInHouse | kUnplaced))) return;
                const auto* other = world_.mover(world_.id(e.slot));
                if (!other || !other->collides || other->loaded_on || other->vehicle) return;
                const auto pos = world_.position(e.slot);
                const bool vehicle = group == SpatialGroup::Vehicle;
                const float top = pos.z + (vehicle ? 175.f : 90.f);
                if (top <= box.z_min || pos.z >= box.z_max || (lifting && pos.z < box.z_min)) return;
                const float length = vehicle ? other->params.length / 2 : 18.f;
                const float width = vehicle ? other->params.width / 2 : 18.f;
                hit = overlaps(box, {pos.x, pos.y, length, width, other->heading, pos.z, top, other->id});
            });
            if (hit) return false;
        }
        return true;
    };
    const auto shapes = setup_.collision.find(world_.prototype(m.slot));
    if (shapes == setup_.collision.end() || shapes->second.empty()) {
        return clear({point.x, point.y, m.params.length / 2, m.params.width / 2, heading,
                      point.z, point.z + 175, m.id});
    }
    const auto rotation = rotation_z(heading);
    return std::ranges::all_of(shapes->second, [&](const auto& shape) {
        return clear(obstacle_of(shape, point, rotation, m.id));
    });
}

void Simulation::add_walk_obstacle(ObjectId object, WalkRect r) {
    const auto slot = world_.slot(object);
    if (slot == World::kNoSlot || !(r.half_length > 0 && r.half_width > 0) ||
        surface_lets_in(world_.prototype(slot), {MoverClass::Civilian, MoverClass::Squad})) {
        return;
    }
    auto& obstacle = walk_obstacles_[object.value];
    obstacle.position = world_.position(slot);
    obstacle.heading = heading_of(world_.rotation(slot));
    obstacle.rects.push_back(r);
    obstacle.in = !(world_.flags(slot) & kHidden) && !unrouted_.contains(object.value);
    if (obstacle.in) {
        update_walk_grid(grid_, r, true);
        nav_mesh_.add_obstacle(r);
    }
}

void Simulation::add_walk_shapes(ObjectId object, const std::vector<model::CollisionShape>& shapes) {
    const auto slot = world_.slot(object);
    if (slot == World::kNoSlot) {
        return;
    }
    const auto pos = world_.position(slot);
    const float ground = ground_height(pos.x, pos.y);
    for (const auto& shape : shapes) {
        const auto box = obstacle_of(shape, pos, world_.rotation(slot), object);
        if (box.z_max > ground + 30 && box.z_min < ground + 150) {
            add_walk_obstacle(object, {box.x, box.y, box.half_length, box.half_width, box.heading});
        }
    }
}

void Simulation::move_walk_obstacle(ObjectId object) {
    auto it = walk_obstacles_.find(object.value);
    if (it == walk_obstacles_.end()) {
        return;
    }
    wait_for_routes();
    auto& obstacle = it->second;
    const auto slot = world_.slot(object);
    const auto pos = world_.position(slot);
    const float heading = heading_of(world_.rotation(slot));
    const float angle = heading - obstacle.heading;
    const float c = std::cos(angle), s = std::sin(angle);
    for (auto& r : obstacle.rects) {
        if (obstacle.in) {
            update_walk_grid(grid_, r, false);
            nav_mesh_.remove_obstacle(r);
        }
        const float dx = r.x - obstacle.position.x, dy = r.y - obstacle.position.y;
        r.x = pos.x + dx * c - dy * s;
        r.y = pos.y + dx * s + dy * c;
        r.heading += angle;
        if (obstacle.in) {
            update_walk_grid(grid_, r, true);
            nav_mesh_.add_obstacle(r);
        }
    }
    obstacle.position = pos;
    obstacle.heading = heading;
}

void Simulation::set_in_pathfinder(ObjectId object, bool in) {
    in = in && !unrouted_.contains(object.value); // showing it does not put it back
    const auto slot = world_.slot(object);
    if (slot != World::kNoSlot &&
        (world_.kind(slot) == ObjectKind::Vehicle || world_.kind(slot) == ObjectKind::Person)) {
        return; // Only the standing snapshot contains movers. It filters hidden ones.
    }
    if (in && detail::open_pose(world_.anim_state(object).animation) &&
        detail::gate_panel(world_, setup_, object)) {
        in = false; // showing a raised gate must not restore the closed panel
    }
    wait_for_routes();
    aerial_obstacles_.set_enabled(object, in);
    static_obstacles_.set_enabled(object, in);
    const auto it = walk_obstacles_.find(object.value);
    if (it == walk_obstacles_.end() || it->second.in == in) {
        return;
    }
    it->second.in = in;
    for (const WalkRect& r : it->second.rects) {
        update_walk_grid(grid_, r, in);
        if (in) {
            nav_mesh_.add_obstacle(r);
        } else {
            nav_mesh_.remove_obstacle(r);
        }
    }
}

void Simulation::add_obstacles(const model::Map& map, const std::vector<ObjectId>& ids) {
    if (grid_.empty()) {
        return;
    }
    for (const Footprint& f : building_footprints_) {
        if (!f.shaped && !interior_houses_.contains(f.id.value)) {
            add_walk_obstacle(f.id, {f.x, f.y, house_extent(f.half_length), house_extent(f.half_width), f.heading});
        }
    }
    // With collision shapes, only those stop people: a station's walls, not its hall.
    for (std::size_t i = 0; i < map.objects.size(); ++i) {
        const auto& o = map.objects[i];
        const ObjectKind kind = kind_of(o.kind);
        const bool building = kind == ObjectKind::House || kind == ObjectKind::OpenHouse;
        if (!building && kind != ObjectKind::Object) {
            continue;
        }
        if (kind == ObjectKind::OpenHouse && ids[i] && interior_houses_.contains(ids[i].value)) {
            continue; // open house interior walls/floors are rasterized into nav_mesh_
        }
        const std::string key = lower_ascii(o.prototype);
        const auto found = setup_.collision.find(key);
        const bool shaped = found != setup_.collision.end() && !found->second.empty();
        if (shaped) {
            add_walk_shapes(ids[i], found->second);
            continue;
        }
        if (building) {
            continue; // already covered by the building footprint
        }
        if (surface_lets_in(o.prototype, {MoverClass::Civilian, MoverClass::Squad})) {
            continue; // prototype explicitly lets people walk through (e.g. station doors)
        }
        const Aabb& b = o.bounds;
        const float dz = b.max.z - b.min.z;
        if (!std::isfinite(dz) || dz < 80 || !std::isfinite(b.min.x) || !std::isfinite(b.max.x) ||
            !std::isfinite(b.min.y) || !std::isfinite(b.max.y)) {
            continue;
        }
        if (std::any_of(std::begin(kWalkThrough), std::end(kWalkThrough),
                        [&](std::string_view w) { return key.find(w) != std::string::npos; })) {
            continue;
        }
        const auto unit = setup_.units.find(key);
        if (unit != setup_.units.end() && !unit->second.collision) {
            continue; // An explicitly disabled collision also produces an empty shape list.
        }
        const Vec3 centre{(b.min.x + b.max.x) * 0.5f, (b.min.y + b.max.y) * 0.5f, 0};
        const float ground = ground_height(centre.x, centre.y);
        if (b.min.z > ground + 80) {
            continue; // hangs above the ground (a roof, a sign, a bridge deck)
        }
        const auto [half_l, half_w, heading] = rect_in_bounds(b, heading_of(o.rotation));
        if (half_l > 1500 || half_w > 1500) {
            continue;
        }
        if (key.find("street") != std::string::npos) {
            // Only infer a fixed, ground-level panel among street pieces. With an imported
            // empty shape list but no retained unit we cannot rule out Collision=0.
            const bool missing_flags = found != setup_.collision.end() && unit == setup_.units.end();
            const bool animated = unit != setup_.units.end() && !unit->second.animations.empty();
            const auto [thin, span] = std::minmax(half_l, half_w);
            const bool panel = thin > 0 && thin <= 32 && span >= 64 && span >= 4 * thin;
            if (missing_flags || animated || !panel || b.min.z > ground + 24 || b.max.z < ground + 60) {
                continue;
            }
            // A thin panel can sit between every cell centre. Probe the road, not just
            // the panel's centre line, without inflating the actual mesh footprint.
            const float reach =
                grid_.cell_size() * 0.5f * (std::abs(std::cos(heading)) + std::abs(std::sin(heading)));
            if (grid_.road_share(centre, half_l + reach, half_w + reach, heading) > 0) {
                continue;
            }
        } else if (grid_.road_share(centre, half_l, half_w, heading) > 0.2f) {
            continue;
        }
        add_walk_obstacle(ids[i], {centre.x, centre.y, half_l, half_w, heading});
    }
}

} // namespace oe::sim
