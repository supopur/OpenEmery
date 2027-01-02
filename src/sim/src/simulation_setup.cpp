#include "oe/sim/simulation.hpp"
#include "simulation_names.hpp"
#include "simulation_placement.hpp"
#include "movement_rules.hpp"
#include "oe/sim/vec.hpp"
#include "street_height.hpp"
#include "vehicle_geometry.hpp"
#include "walk_batch.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace oe::sim {

using detail::equal_ci;
using detail::script_can_find;
using detail::lower_ascii;
using detail::house_extent;
using detail::kind_of;
using detail::footprint;
using detail::assign_radii;
using detail::rotate;
using detail::kBlockedPerson;
using detail::kTurnRadius;
using detail::terrain_of;

namespace {

// Some vehicle units are small stationary controls. Keep their measured dimensions
// while bounding bad data and keeping both axes usable for collision sweeps.
void set_vehicle_size(MoverParams& p, std::pair<float, float> size) {
    p.length = std::isfinite(size.first) && size.first > 0 ? std::clamp(size.first, 1.f, 3000.f) : 50.f;
    p.width = std::isfinite(size.second) && size.second > 0 ? std::clamp(size.second, 1.f, 600.f) : 30.f;
}

} // namespace

MoverParams Simulation::default_params(ObjectKind kind) {
    MoverParams p;
    if (kind == ObjectKind::Vehicle) {
        // Placeholders until the vehicle specs are read (docs/sim.md, "Units and speeds").
        p.mover_class = MoverClass::Car;
        p.max_speed = 500;
        p.acceleration = 220;
        p.deceleration = 500;
        p.turn_rate = 0;
        p.turn_radius = kTurnRadius;
        p.length = 240;
        p.width = 110;
    }
    return p;
}

Simulation::Simulation(const SimSetup& setup) : setup_(setup), money_(setup.money) {
    dt_ = 1.0f / static_cast<float>(std::clamp(setup.tick_rate, 1, 1000));
    base_dt_ = dt_;
    rng_ = setup.seed * 6364136223846793005ull + 1442695040888963407ull;
    fire_.build(world_, std::move(setup_.fire));
    apply_rules();
    // Flat ground without a map: the area a standard map has (docs/formats/e4m.md).
    init_weather(-16384.0f, -16384.0f, 16384.0f, 16384.0f, {});
    if (setup_.freeplay_params) {
        freeplay_.init(*setup_.freeplay_params, setup_.seed);
        if (setup_.freeplay) {
            if (auto drivers = setup_.compat.lists.find("amok_drivers"); drivers != setup_.compat.lists.end()) {
                for (const auto& path : drivers->second) ensure_prototype(path);
            }
            time_of_day_ = setup_.freeplay_params->start_time_seconds;
            const float factor = setup_.freeplay_params->time_speed_factor;
            day_speed_ = std::isfinite(factor) ? std::clamp(24.0f * factor, 0.0f, 10000.0f) : 24.0f;
        }
    }
}

Vec3 Simulation::MapPath::vehicle_point(std::size_t i, bool forward) const {
    return lane.empty() ? points[i] : points[i] + lane[i] * (forward ? 1.f : -1.f);
}

// Build the lane once. The path can cross, share or leave a street, and its own
// offsets can put two traffic streams on different lanes of that same street.
static std::vector<Vec3> path_lane(const model::MapEntity& path) {
    const auto& points = path.points;
    const auto& offsets = path.widths;
    const std::size_t n = points.size();
    const bool loop = path.path_mode == 2;
    if (n < 2 || offsets.size() != (loop ? n : n - 1)) return {};
    std::vector<Vec3> lane(n);
    const auto width = [&](std::size_t i) {
        const float w = offsets[i];
        return w >= 0 && w <= 1024 ? w : 0.f;
    };
    for (std::size_t i = 0; i < n; ++i) {
        const auto prev = i == 0 ? n - 1 : i - 1;
        const Vec3 in = i == 0 && !loop ? Vec3{} : right_of(points[prev], points[i]);
        const Vec3 out = i + 1 == n && !loop ? Vec3{} : right_of(points[i], points[(i + 1) % n]);
        if (length_xy(in) == 0) {
            if (i < offsets.size()) lane[i] = out * width(i);
        } else if (length_xy(out) == 0) {
            lane[i] = in * width(prev);
        } else {
            // Bisect the corner. Blend changes in width through the vertex and
            // limit the extension at hairpins where the offset lines diverge.
            const float dot = in.x * out.x + in.y * out.y;
            lane[i] = (in + out) * ((width(prev) + width(i)) * 0.5f / std::max(0.5f, 1 + dot));
        }
    }
    return lane;
}

MapGeometry MapGeometry::build(const model::Map& map, const model::TerrainTypes* terrain_types, float cell) {
    MapGeometry g;
    g.terrain = map.terrain;
    g.grid = NavGrid::build(map, {cell, terrain_types});
    RoadGraph::Options ro;
    ro.grid = &g.grid;
    g.roads = RoadGraph::build(map, ro);
    return g;
}

namespace {

// The terrain, or a bridge's deck: a street cell's height counts only where the street runs
// clearly above the terrain. A street at grade follows the terrain, which is what is drawn;
// its cells hold one height each, and stepping from cell to cell put vehicles and people
// above and below the ground.
float ground_height_of(const model::Heightfield& t, const NavGrid& grid, float x, float y) {
    const auto deck = grid.deck_height(x, y);
    if (t.width < 2 || t.height < 2 || t.spacing <= 0) {
        return deck.value_or(0);
    }
    const float terrain = terrain_of(t, x, y);
    if (!deck) {
        return terrain;
    }
    const auto cell = grid.cell_at(x, y);
    const bool over_water = cell && (grid.water_cell(*cell) || grid.water_under_street(*cell)); // a street there is a bridge however low
    return *deck > terrain + detail::kBridge || over_water ? *deck : terrain;
}

// How far under the terrain a height may be and still mean the ground under a bridge (rounding,
// nav mesh voxels). Lower is a height nobody set, such as a script's 0 on a hill.
constexpr float kBelowGround = 50;

bool two_levels(const model::Heightfield& t, const NavGrid& grid, float x, float y) {
    const auto deck = grid.deck_height(x, y);
    return deck && t.width >= 2 && t.height >= 2 && t.spacing > 0 && *deck > terrain_of(t, x, y) + kUnderBridge;
}

float ground_height_near_of(const model::Heightfield& t, const NavGrid& grid, Vec3 at) {
    if (two_levels(t, grid, at.x, at.y)) {
        const float deck = *grid.deck_height(at.x, at.y), terrain = terrain_of(t, at.x, at.y);
        if (at.z < deck - kUnderBridge && at.z >= terrain - kBelowGround) {
            return terrain;
        }
    }
    return ground_height_of(t, grid, at.x, at.y);
}

} // namespace

float MapGeometry::ground_height(float x, float y) const {
    return ground_height_of(terrain, grid, x, y);
}

float MapGeometry::ground_height_near(Vec3 at) const {
    return ground_height_near_of(terrain, grid, at);
}

bool MapGeometry::under_bridge_possible(float x, float y) const {
    return two_levels(terrain, grid, x, y);
}

std::optional<Vec3> MapGeometry::ground_hit(Vec3 origin, Vec3 direction, float step, float far) const {
    // The surface a ray at height `from` can meet at x, y: a deck it is above, else the terrain.
    const auto surface = [&](Vec3 p, float from) {
        if (two_levels(terrain, grid, p.x, p.y) && from < *grid.deck_height(p.x, p.y)) {
            return terrain_of(terrain, p.x, p.y);
        }
        return ground_height(p.x, p.y);
    };
    Vec3 prev = origin;
    for (float t = step; t < far; t += step) {
        const Vec3 p = origin + direction * t;
        if (p.z <= surface(p, prev.z)) {
            Vec3 lo = prev, hi = p; // lo above the ground, hi below
            for (int i = 0; i < 20; ++i) {
                const Vec3 mid = (lo + hi) * 0.5f;
                (mid.z <= surface(mid, prev.z) ? hi : lo) = mid;
            }
            return Vec3{hi.x, hi.y, surface(hi, prev.z)};
        }
        prev = p;
    }
    return std::nullopt;
}

Simulation::Simulation(const model::Map& map, const SimSetup& setup) : Simulation(setup) {
    default_message_group_ = map.preset;
    for (const auto& group : map.groups) {
        if (!group.members.empty()) reply_groups_.emplace(lower_ascii(group.name), group.members);
    }
    MapGeometry geometry = MapGeometry::build(map, setup.terrain_types, setup.grid_cell);
    terrain_ = std::move(geometry.terrain);
    grid_ = std::move(geometry.grid);
    roads_ = std::move(geometry.roads);
    build_junctions(map);
    if (terrain_.width >= 2 && terrain_.height >= 2 && terrain_.spacing > 0) {
        // A legacy map has the default environment, so it starts clear.
        const model::MapEnvironment& env = map.environment;
        WeatherValues start;
        start.rain = env.rain;
        start.snow = env.snow;
        start.storm = env.storm_intensity;
        init_weather(terrain_.origin.x, terrain_.origin.y,
                     terrain_.origin.x + static_cast<float>(terrain_.width - 1) * terrain_.spacing,
                     terrain_.origin.y + static_cast<float>(terrain_.height - 1) * terrain_.spacing, start);
    }
    if (!grid_.empty()) { // about 32 cells of the spatial index across the map
        const auto across = static_cast<float>(std::max(grid_.width(), grid_.height())) * grid_.cell_size();
        world_.set_spatial_cell_size(across / 32);
    }
    for (const auto& e : map.entities) {
        if (e.kind == model::MapEntityKind::VirtualObject && e.area && e.area->points.size() >= 3) {
            add_virtual_area(e.name, e.area->points, e.reference);
            if (e.bounds) {
                virtual_areas_.back().low.z = e.bounds->min.z;
                virtual_areas_.back().high.z = e.bounds->max.z;
            }
        }
        if (e.kind == model::MapEntityKind::SpawnPoint) {
            spawn_points_.push_back({e.name, e.points.empty() ? Vec3{} : e.points.front()});
        }
        if (e.kind == model::MapEntityKind::Trigger && e.area && e.area->points.size() >= 3) {
            const auto filter = static_cast<std::uint32_t>(e.extra.get_int("flags").value_or(6));
            triggers_.push_back({e.name, e.area->points, true, e.reference, filter, e.bounds});
        }
        if (e.kind == model::MapEntityKind::Path && !e.points.empty()) {
            const auto mode = static_cast<std::uint8_t>(std::min<std::uint32_t>(e.path_mode, 3));
            const float speed = e.extra.get_float("speed").value_or(5.f);
            paths_.push_back({e.name, e.points, mode, false, path_lane(e), std::isfinite(speed) ? speed : 0, {}, {}});
            if (e.road) {
                paths_.back().limits = e.road->limits;
                paths_.back().passes = e.road->passes;
            }
        }
    }
    std::vector<std::pair<ObjectId, std::uint32_t>> on_paths;
    std::vector<std::pair<std::size_t, Aabb>> interiors;
    std::vector<ObjectId> residents;
    std::vector<ObjectId> map_ids;
    map_ids.reserve(map.objects.size());
    for (const auto& o : map.objects) {
        World::ObjectSpec spec;
        spec.id = ObjectId{o.id};
        spec.kind = kind_of(o.kind);
        spec.name = o.name;
        spec.prototype = o.prototype;
        spec.position = o.position;
        spec.rotation = o.rotation;
        // A placement saves its own command list, even when empty. Only newly spawned
        // objects start from the prototype defaults. Active children grant commands below.
        spec.commands = o.commands;
        const bool is_mover = spec.kind == ObjectKind::Vehicle || spec.kind == ObjectKind::Person;
        MoverParams p;
        if (is_mover) {
            p = setup.mover_params                 ? setup.mover_params(o)
                : spec.kind == ObjectKind::Vehicle ? vehicle_params(o.prototype)
                                                   : default_params(spec.kind);
            if (!setup.mover_params && spec.kind == ObjectKind::Vehicle &&
                !setup.vehicle_sizes.contains(lower_ascii(o.prototype))) {
                if (auto f = footprint(o.bounds, heading_of(o.rotation))) {
                    set_vehicle_size(p, *f);
                }
            }
        }
        assign_radii(spec, &o.bounds, is_mover ? &p : nullptr);
        ObjectId id = world_.create(spec);
        if (!id) { // a duplicate id: give it a fresh one
            spec.id = kNoObject;
            id = world_.create(spec);
        }
        map_ids.push_back(id);
        if (const auto quiet = setup.compat.lists.find("quiet_particles");
            id && !o.name.empty() && quiet != setup.compat.lists.end()) {
            const std::string name = lower_ascii(o.name);
            if (std::ranges::any_of(quiet->second, [&](std::string_view pattern) {
                    const auto star = pattern.find('*');
                    if (star == std::string_view::npos) return name.starts_with(pattern);
                    return name.size() >= pattern.size() - 1 && name.starts_with(pattern.substr(0, star)) &&
                           name.ends_with(pattern.substr(star + 1));
                })) {
                particles_[id.value] = false;
            }
        }
        if (id && spec.kind == ObjectKind::Person && (o.object_flags & kBlockedPerson)) {
            object_flags_[id] = object_flags(id) | kBlockedPerson;
        }
        if (id && spec.kind == ObjectKind::Object && o.object_flags) {
            // Static props can have mission-specific interactions on individual placements.
            object_flags_[id] = o.object_flags;
        }
        if (id && spec.kind == ObjectKind::OpenHouse) {
            // Map instances can change both accessibility and the entrance lock.
            if (o.object_flags) object_flags_[id] = o.object_flags;
            initialize_house_doors(id);
        }
        // A map can switch on optional attachments per placement. Record
        // only departures from the prototype before granting child commands.
        if (id && !o.children.empty()) {
            if (const auto* u = unit(id)) {
                for (const auto& child : u->children) {
                    if (!child.instantiate && !child.name.empty() && child.id >= 0 &&
                        model::child_on_at_start(o, static_cast<std::uint32_t>(child.id), false)) {
                        world_.edit_anim_state(id).children[lower_ascii(child.name)] = true;
                    }
                }
            }
        }
        apply_prototype_features(id);
        const std::vector<model::CollisionShape>* shapes = nullptr;
        if (const auto it = setup.collision.find(lower_ascii(o.prototype));
            it != setup.collision.end() && !is_mover && !it->second.empty()) {
            shapes = &it->second;
        }
        if (id && shapes) {
            const float ground = ground_height(o.position.x, o.position.y);
            const std::string proto_lower = lower_ascii(o.prototype);
            const bool is_bridge_infra = proto_lower.find("bridges") != std::string::npos &&
                                         proto_lower.find("collapsed") == std::string::npos;
            for (const model::CollisionShape& shape : *shapes) {
                const Obstacle box = obstacle_of(shape, o.position, o.rotation, id);
                aerial_obstacles_.add(box);
                // Bridge roadway/abutment shapes under or across a street must not block driving.
                if (is_bridge_infra && !grid_.empty() &&
                    grid_.road_share({box.x, box.y, 0}, box.half_length, box.half_width, box.heading) > 0.2f) {
                    continue;
                }
                // In a vehicle's way: not under the road and not above its roof.
                if (box.z_max > ground + 30 && box.z_min < ground + 150 &&
                    !surface_lets_in(o.prototype,
                                     {MoverClass::Car, MoverClass::Truck, MoverClass::SquadCar})) {
                    static_obstacles_.add(box);
                }
            }
        }
        if (id && (spec.kind == ObjectKind::House || spec.kind == ObjectKind::OpenHouse)) {
            const std::size_t before = building_footprints_.size();
            add_building_footprint(id, o.bounds, heading_of(o.rotation));
            if (spec.kind == ObjectKind::OpenHouse) {
                if (building_footprints_.size() > before) interiors.emplace_back(before, o.bounds);
                if (const auto it = setup_.interior_meshes.find(lower_ascii(o.prototype));
                    it != setup_.interior_meshes.end() && !it->second.empty()) {
                    interior_houses_.insert(id.value);
                }
            }
            // A prototype with collisions switched off also has an empty
            // shape list. Keep the outline for range queries but do not
            // turn it into a solid wall for parking and walking.
            const auto* building = unit(id);
            if (building_footprints_.size() > before && (shapes || (building && !building->collision))) {
                building_footprints_.back().shaped = true; // rely on the explicit collision data
            } else if (building_footprints_.size() > before) {
                const Footprint& f = building_footprints_.back();
                aerial_obstacles_.add({f.x, f.y, f.half_length, f.half_width, f.heading,
                                       o.bounds.min.z, o.bounds.max.z, id});
                static_obstacles_.add({f.x, f.y, house_extent(f.half_length), house_extent(f.half_width), f.heading,
                                       o.bounds.min.z, o.bounds.max.z, id});
            }
        }
        if (!is_mover) {
            continue;
        }
        Mover& m = world_.ensure_mover(id, p);
        if (spec.kind == ObjectKind::Vehicle) {
            init_unit(m, o.prototype);
            m.initially_parked = o.parked;
        } else {
            const std::optional<model::PersonTraits> traits =
                setup.person_traits ? setup.person_traits(o) : std::nullopt;
            add_person(id, o.prototype, traits ? &*traits : nullptr, false);
            // A visible map casualty may never receive an injury or reveal command.
            if (setup.freeplay && traits && traits->injured) freeplay_.casualty_placements.emplace(id, false);
            if (o.path.empty() && !equal_ci(o.name, "notinhouse")) residents.push_back(id);
            // A mission may wait for a click before promoting a civilian to a squad
            // member. Only offer inspection, and only for commands on this placement.
            if (const auto* person = persons_.find(id);
                !setup.multiplayer && !setup.freeplay && !o.commands.empty() && person &&
                person->role == PersonRole::Civilian) {
                world_.set_flags(m.slot, world_.flags(m.slot) | kPublicSelection);
            }
        }
        // The original starts placed units at multiplayer index zero (our host). Allow
        // inspection of map controls such as dispatch panels without granting orders.
        // Check the squad role before assigning an owner: even wrecks can have map commands.
        if (setup.multiplayer && !o.commands.empty() && is_player_unit(id)) {
            world_.set_owner(m.slot, kHostPlayer);
            world_.set_flags(m.slot, world_.flags(m.slot) | kPublicSelection);
        }
        if (setup.start_placed_paths && !o.path.empty()) {
            for (std::uint32_t i = 0; i < paths_.size(); ++i) {
                if (equal_ci(paths_[i].name, o.path)) {
                    on_paths.emplace_back(id, i);
                    break;
                }
            }
        }
    }
    // Resolve stationary residents after both sides have loaded, before the mission
    // queries them. Street traffic and placements named notinhouse stay outside.
    for (const auto& [index, bounds] : interiors) {
        const auto& floor = building_footprints_[index];
        const float c = std::cos(floor.heading), s = std::sin(floor.heading);
        for (const auto id : residents) {
            auto* m = world_.mover(id);
            if (!m || m->house) continue;
            const auto at = world_.position(m->slot);
            const float dx = at.x - floor.x, dy = at.y - floor.y;
            // Keep the outside edge clear. The saved box may cover only the floor.
            if (std::abs(dx * c + dy * s) <= floor.half_length - 15 &&
                std::abs(dy * c - dx * s) <= floor.half_width - 15 &&
                at.z >= bounds.min.z - 15 && at.z <= bounds.max.z + 15) {
                m->house = floor.id;
                m->house_entry = HouseEntry::Placed;
                world_.set_flags(m->slot, world_.flags(m->slot) | kInHouse);
            }
        }
    }
    add_obstacles(map, map_ids);
    for (const auto& [id, path] : on_paths) {
        Action a;
        a.type = Action::Type::FollowPath;
        a.path = path;
        push_action(id, a, ActionInsert::NewList);
    }
    build_spawners(map);
    // Maps can seed a traffic stream with cars already partway along its path.
    // These have map IDs and consume no spawn slots. A named one is the mission's: it stays.
    for (const auto& [id, path] : on_paths) {
        Mover* m = world_.mover(id);
        if (!m || !m->ground_vehicle() || is_player_unit(id) || script_can_find(world_.name(m->slot))) {
            continue;
        }
        // A placed car has no source ID. Only inherit a speed if the route is unambiguous.
        bool stream = false;
        std::optional<float> speed;
        for (const auto& sp : spawners_) {
            if (!sp.vehicles || sp.path != path) continue;
            stream = true;
            if (!sp.enabled) continue;
            if (speed && *speed != sp.vehicle_speed) {
                speed.reset();
                break;
            }
            speed = sp.vehicle_speed;
        }
        if (!stream) continue;
        if (!setup.mover_params && !m->initially_parked && speed && *speed > 0) {
            m->params.max_speed = m->default_max_speed = *speed;
        }
        m->traffic = true;
        world_.set_flags(m->slot, world_.flags(m->slot) | kTraffic);
        traffic_.push_back({id, kNoSpawner, {}});
    }
    build_signals(map);
    build_water_air(map);
    // A grid-only river needs no per-placement search data.
    const bool named_dive = !setup_.terrain_types && std::ranges::any_of(virtual_areas_, [](const VirtualArea& area) {
        return equal_ci(area.terrain, "Diver");
    });
    if (dive_area_ && (!water_areas_.empty() || named_dive)) {
        for (std::size_t i = 0; i < map.objects.size(); ++i) {
            const auto& o = map.objects[i];
            if (!map_ids[i] || (o.kind != model::MapObjectKind::Object && o.kind != model::MapObjectKind::Vehicle) ||
                !(o.bounds.max.z > o.bounds.min.z) || !dive_site(o.position)) continue;
            // The authored box is in world coordinates. Save the offset so the
            // upper extent follows a sunken wreck as it settles on the bottom.
            const auto& up = o.rotation.m[2];
            dive_placements_[map_ids[i]] = {{up[0], up[1], up[2]}, o.bounds.max.z - o.position.z};
        }
    }
    // The delegated constructor built fires for an empty world; now for the map's objects.
    for (std::uint32_t s = 0; s < world_.size(); ++s) {
        fire_.add_object(world_, world_.id(s));
    }
    if (setup_.freeplay) hide_event_layouts(map, map_ids);
    for (const auto& [placement, child, active, burning] : setup.initial_fires) {
        if (placement >= map_ids.size()) continue;
        const ObjectId id = map_ids[placement];
        // An empty fire ID would ignite an arbitrary child of the object.
        if (const FireId fire = fire_.fire_child(id, child)) {
            if (!active) {
                execute(cmd::SetFireValue{id, fire, FireValue::Active, 0});
            } else if (burning) {
                if (setup_.freeplay && (world_.flags(world_.slot(id)) & kHidden)) {
                    freeplay_.pending_fires[id].push_back(fire);
                } else {
                    execute(cmd::Ignite{id, fire});
                }
            }
        }
    }
    legacy_scoring_ = map.legacy_scoring;
    if (!setup_.freeplay && !map.conditions.empty()) {
        conditions_ = map.conditions;
        execute(cmd::SetMissionActive{true});
    }
    if (setup_.freeplay && setup_.freeplay_params) init_freeplay_trains();
    bind_auto_gates();
    // Resolve forward references before scripts run. The director owns both sides of
    // hidden ccar layouts and links their occupants only when it activates a scene.
    // Scripted scenes can instead hide just the wreck, leaving its patient aboard.
    for (std::size_t i = 0; i < map.objects.size(); ++i) {
        const auto& wreck = map.objects[i];
        const auto id = map_ids[i];
        if (wreck.kind != model::MapObjectKind::Vehicle || !id) continue;
        const bool has_link = (wreck.object_flags & 1u) && !wreck.linked_object.empty();
        if (setup_.freeplay && (!has_link || (world_.flags(world_.slot(id)) & kHidden))) continue;
        if (has_link) {
            const auto patient = world_.find_by_name(wreck.linked_object);
            if (patient && world_.kind(world_.slot(patient)) == ObjectKind::Person &&
                (!setup_.freeplay || !(world_.flags(world_.slot(patient)) & kHidden))) {
                execute(cmd::SetEnclosedPerson{id, patient});
            }
        }
        // Missions can also place empty wrecks. In free play keep unrelated parked
        // vehicles out of recovery orders, even if they have the same placement flags.
        if (setup_.freeplay && !world_.mover(id)->enclosed_person) continue;
        constexpr std::uint32_t kRecoveryFlags = 16u | 2048u;
        if (const auto flags = wreck.object_flags & kRecoveryFlags) object_flags_[id] = object_flags(id) | flags;
    }
    std::vector<WalkRect> footprints;
    for (const auto& entry : walk_obstacles_) {
        const auto& obstacle = entry.second;
        if (obstacle.in) {
            footprints.insert(footprints.end(), obstacle.rects.begin(), obstacle.rects.end());
        }
    }
    std::vector<NavMesh::WalkMesh> interior_meshes;
    if (!setup_.interior_meshes.empty()) {
        for (std::size_t i = 0; i < map.objects.size(); ++i) {
            const auto& o = map.objects[i];
            if (kind_of(o.kind) != ObjectKind::OpenHouse || !map_ids[i] ||
                !interior_houses_.contains(map_ids[i].value)) {
                continue;
            }
            const auto it = setup_.interior_meshes.find(lower_ascii(o.prototype));
            if (it == setup_.interior_meshes.end()) {
                continue;
            }
            for (const auto& part : it->second) {
                NavMesh::WalkMesh world_mesh;
                world_mesh.vertices.reserve(part.vertices.size());
                for (const Vec3& v : part.vertices) {
                    world_mesh.vertices.push_back(o.position + rotate(o.rotation, v));
                }
                world_mesh.indices = part.indices;
                world_mesh.walkable = part.walkable;
                interior_meshes.push_back(std::move(world_mesh));
            }
        }
    }
    nav_mesh_ = NavMesh::build(map, {setup.terrain_types, footprints, interior_meshes});
    if (!nav_mesh_.empty()) {
        walk_batch_ = std::make_shared<WalkBatch>();
        nav_scratch_ = std::make_unique<NavMeshScratch>();
    } else if (!interior_houses_.empty()) {
        // No navmesh was built to enforce interior walls: restore footprint/shape obstacles
        // for open houses so they do not become walk-through.
        for (const Footprint& f : building_footprints_) {
            if (!f.shaped && interior_houses_.contains(f.id.value)) {
                add_walk_obstacle(f.id, {f.x, f.y, house_extent(f.half_length), house_extent(f.half_width), f.heading});
            }
        }
        for (std::size_t i = 0; i < map.objects.size(); ++i) {
            const auto& o = map.objects[i];
            if (kind_of(o.kind) != ObjectKind::OpenHouse || !map_ids[i] ||
                !interior_houses_.contains(map_ids[i].value)) {
                continue;
            }
            if (const auto found = setup_.collision.find(lower_ascii(o.prototype));
                found != setup_.collision.end() && !found->second.empty()) {
                add_walk_shapes(map_ids[i], found->second);
            }
        }
        interior_houses_.clear();
    }
}

// Free play maps hold the scenes of the engine's car accidents ready-made: wrecks `ccar_<n>`,
// debris, oil and props `ccard_<n>`, people `ccarp_<n>` (BFERF also `ccars_<n>`), many injured.
// The original hides them when a free play game starts (Em4.exe names the prefixes; BFERF's
// tutorial, not a free play map, hides "ccar" itself). docs/sim.md "Free play start".
void Simulation::hide_event_layouts(const model::Map& map, const std::vector<ObjectId>& ids) {
    for (std::size_t i = 0; i < map.objects.size(); ++i) {
        const auto& o = map.objects[i];
        const ObjectId id = ids[i];
        if (id && o.kind == model::MapObjectKind::Person && equal_ci(o.name, "person_suicide_window")) {
            freeplay_.window_markers.push_back(id);
            apply(CommandMessage{kSystemPlayer, cmd::SetHidden{id, true}});
            continue;
        }
        if (!id || o.name.size() < 4 || !equal_ci(o.name.substr(0, 4), "ccar")) {
            continue;
        }
        const auto slot = world_.slot(id);
        world_.set_flags(slot, world_.flags(slot) | kHidden);
        set_in_pathfinder(id, false);
        const auto name = lower_ascii(o.name);
        const auto prefix = name.substr(0, name.find('_'));
        if (prefix != "ccar" && prefix != "ccard" && prefix != "ccarp" && prefix != "ccars") {
            continue;
        }
        const auto start = prefix.size() + 1;
        const auto end = name.find_first_not_of("0123456789", start);
        if (start >= name.size() || end == start) {
            continue;
        }
        const auto key = name.substr(start, end - start);
        auto& scene = freeplay_.layouts[key];
        scene.key = key;
        auto& placement = scene.placements.emplace_back();
        placement.current = id;
        auto& spec = placement.spec;
        spec.kind = world_.kind(slot);
        spec.name = o.name;
        spec.prototype = o.prototype;
        spec.position = o.position;
        spec.rotation = o.rotation;
        spec.flags = world_.flags(slot);
        spec.radius = world_.radius(slot);
        spec.radius_xy = world_.radius_xy(slot);
        for (const auto& command : world_.commands(slot)) {
            spec.commands.push_back(command.name);
        }
        if (const Mover* mover = world_.mover(id)) {
            placement.params = mover->params;
        }
        if (spec.kind == ObjectKind::Person) {
            placement.blocked_person = (o.object_flags & kBlockedPerson) != 0;
            if (setup_.person_traits) placement.traits = setup_.person_traits(o);
        }
        // As for scripted wrecks, an old link string without OF_PERSON_ENCLOSED
        // neither traps a patient nor turns vehicle-shaped scenery into a wreck.
        const bool enclosed = (o.object_flags & 1u) && !o.linked_object.empty();
        if (o.kind == model::MapObjectKind::Person) {
            scene.people.push_back(id);
        } else if (o.kind == model::MapObjectKind::Vehicle &&
                   (prefix == "ccar" || (o.object_flags & 16u) || enclosed)) {
            if (prefix == "ccar") {
                scene.primary = id;
            }
            scene.wrecks.push_back({id, enclosed ? o.linked_object : std::string{}, o.object_flags});
        } else {
            scene.props.push_back(id); // includes vehicle-shaped scenery without OF_TRANSPORTABLE
        }
    }
    std::erase_if(freeplay_.layouts, [](const auto& entry) { return !entry.second.primary; });
}

MoverParams Simulation::vehicle_params(const std::string& prototype) const {
    MoverParams p = default_params(ObjectKind::Vehicle);
    const std::string key = lower_ascii(prototype);
    if (const auto it = setup_.vehicle_sizes.find(key); it != setup_.vehicle_sizes.end()) {
        set_vehicle_size(p, it->second);
    }
    if (const auto it = setup_.vehicle_centers.find(key); it != setup_.vehicle_centers.end()) {
        if (std::isfinite(it->second.first)) p.center_x = it->second.first;
        if (std::isfinite(it->second.second)) p.center_y = it->second.second;
    }
    if (const auto it = setup_.units.find(key); it != setup_.units.end() && it->second.speed > 0) {
        // unit.xml / vehicles.xml nominal speed (e.g. 120 for NEF/STW) -> world units/s:
        // nominal * (10/9) * (1/9) * 50 = nominal * (500 / 81).
        p.max_speed = it->second.speed * (500.0f / 81.0f);
        p.acceleration = std::max(p.acceleration, p.max_speed * 0.55f);
    }
    return p;
}

float Simulation::ground_height(float x, float y) const {
    return ground_height_of(terrain_, grid_, x, y);
}

float Simulation::ground_height_near(Vec3 at) const {
    return ground_height_near_of(terrain_, grid_, at);
}

bool Simulation::under_bridge_possible(float x, float y) const {
    return two_levels(terrain_, grid_, x, y);
}

float Simulation::terrain_height(float x, float y) const {
    return terrain_.width >= 2 ? terrain_of(terrain_, x, y) : ground_height(x, y);
}

} // namespace oe::sim
