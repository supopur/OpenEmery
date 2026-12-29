#include "oe/sim/simulation.hpp"

#include "oe/model/vehicle_type.hpp"

#include "oe/sim/pull.hpp"
#include "oe/sim/queries.hpp"
#include "oe/sim/hand_reach.hpp"
#include "oe/sim/vec.hpp"
#include "vehicle_geometry.hpp"
#include "walk_batch.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <iterator>
#include <limits>
#include <numbers>
#include <string_view>
#include <utility>

namespace oe::sim {
namespace {

using Clock = std::chrono::steady_clock;

std::optional<Vec3> departure_point(const SimSetup& setup, MoverClass cls) {
    if (cls == MoverClass::Boat || cls == MoverClass::Ship) return setup.water_base;
    if (cls == MoverClass::Airplane && setup.air_base) return setup.air_base;
    return setup.base;
}

double ms_since(Clock::time_point t) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t).count();
}

constexpr std::uint32_t kBlockedPerson = 1u << 31;
constexpr double kSecondsPerDay = 86400.0;

double wrap_time_of_day(double seconds) {
    if (!std::isfinite(seconds)) {
        return 0.0;
    }
    double s = std::fmod(seconds, kSecondsPerDay);
    if (s < 0.0) {
        s += kSecondsPerDay;
    }
    return s;
}

bool equal_ci(const std::string& a, const std::string& b) {
    auto l = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [&](char x, char y) { return l(x) == l(y); });
}

// A script finds a placed object by its name; the editor writes "Unnamed" for none.
bool script_can_find(const std::string& name) {
    return !name.empty() && !equal_ci(name, "Unnamed");
}

// Leave door approaches clear without erasing narrow buildings.
float house_extent(float half) {
    return half - std::min(40.f, half * .25f);
}

ObjectKind kind_of(model::MapObjectKind k) {
    switch (k) {
    case model::MapObjectKind::House: return ObjectKind::House;
    case model::MapObjectKind::OpenHouse: return ObjectKind::OpenHouse;
    case model::MapObjectKind::Vehicle: return ObjectKind::Vehicle;
    case model::MapObjectKind::Person: return ObjectKind::Person;
    case model::MapObjectKind::Object: break;
    }
    return ObjectKind::Object;
}

// Footprint of a vehicle from its world bounds and heading: the box whose rotated
// outline fits the bounds. Near 45 degrees the two are not separable; then nullopt.
std::optional<std::pair<float, float>> footprint(const Aabb& b, float heading) {
    const float ex = (b.max.x - b.min.x) * 0.5f, ey = (b.max.y - b.min.y) * 0.5f;
    const float c = std::abs(std::cos(heading)), s = std::abs(std::sin(heading));
    const float det = c * c - s * s;
    if (std::abs(det) < 0.3f || ex <= 0 || ey <= 0) {
        return std::nullopt;
    }
    const float half_l = (c * ex - s * ey) / det, half_w = (c * ey - s * ex) / det;
    if (half_l <= 0 || half_w <= 0) {
        return std::nullopt;
    }
    return std::pair{half_l * 2, half_w * 2};
}

void assign_radii(World::ObjectSpec& spec, const Aabb* bounds, const MoverParams* params) {
    if (bounds) {
        const float dx = bounds->max.x - bounds->min.x;
        const float dy = bounds->max.y - bounds->min.y;
        const float dz = bounds->max.z - bounds->min.z;
        if (dx >= 0 && dy >= 0 && dz >= 0 && (dx > 0 || dy > 0 || dz > 0)) {
            spec.radius = 0.5f * std::sqrt(dx * dx + dy * dy + dz * dz);
            spec.radius_xy = 0.5f * std::hypot(dx, dy);
            return;
        }
    }
    if (spec.kind == ObjectKind::Vehicle && params) {
        spec.radius_xy = 0.5f * std::hypot(params->length, params->width);
        spec.radius = spec.radius_xy;
    } else if (spec.kind == ObjectKind::Person) {
        spec.radius = 20.0f;
        spec.radius_xy = 20.0f;
    }
}

// A compat.toml list names a part of this prototype path (ASCII, case ignored).
bool contains_listed(const model::CompatRules& compat, const char* key, std::string_view prototype) {
    const auto list = compat.lists.find(key);
    if (list == compat.lists.end()) return false;
    const auto same = [](char x, char y) {
        const auto fold = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
        return fold(x) == fold(y);
    };
    return std::ranges::any_of(list->second, [&](const std::string& part) {
        return !part.empty() && !std::ranges::search(prototype, part, same).empty();
    });
}

void fold_ascii(std::string& text) {
    for (char& c : text) {
        c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    }
}

std::string lower_ascii(std::string s) {
    fold_ascii(s);
    return s;
}

// Vehicle placement and script queries look up the same long paths many times.
// Only the iterator escapes this call. Workers never share the folding buffer.
auto find_prototype(const auto& index, const std::string& path) {
    if (path.size() > 4096) return index.find(lower_ascii(path));
    thread_local std::string key;
    key.assign(path);
    fold_ascii(key);
    return index.find(key);
}

constexpr float kTrafficStuck = 30;      // seconds standing before stuck NPC traffic is removed
constexpr float kTrafficBlockedStuck = 60; // the same behind another vehicle: that queue may yet move
constexpr float kStuckGroundVehicle = 800; // this far from the anchor is progress (a wedged car shunts)
constexpr float kStuckGroundPerson = 300;  // the same for a pedestrian
constexpr float kQueueSpeed = 50;          // slower than this behind a roadblock is waiting, not being stuck
constexpr float kDeadlockWait = 12;        // seconds two vehicles block each other before one is removed
constexpr std::size_t kMaxQueueWalk = 256; // vehicles walked to find a queue's head, more than a road holds
constexpr float kVesselWait = 5;           // seconds a vessel gives way before it passes through the other
constexpr float kExitGate = 500;           // a way out this near an entry lane's start is that lane's gate
constexpr float kExitReached = 50;         // a vehicle this close to the way out has arrived
constexpr float kDoorCloseVolume = 0.3f;   // a door is quieter than engines and sirens
constexpr float kSpawnClear = 500;       // a vehicle spawns only with no vehicle this close to the start
constexpr float kJamTime = 20;           // seconds hardly moving before passing through (gridlock, last resort)
constexpr float kPhaseTime = 15;         // seconds before a stuck player vehicle drives through others
constexpr float kPhaseLeast = 3;         // at least this long, to get moving into what holds it
constexpr float kPhaseLimit = 30;        // and for how long at most
constexpr float kGrip = kDefaultCornerGrip; // sideways acceleration on curves, units/s^2
constexpr float kChaseGrip = 900;        // the same in a chase: harder on the tyres
constexpr float kCreep = 60;             // speed up to something on the lane that may yet be passed
constexpr float kTrackGain = 2.5f;       // lane following: how hard the front is steered back onto the lane
constexpr float kReverseReach = 1200;   // a point at most this far behind is driven to backwards
constexpr float kTurnRadius = 180;      // every vehicle's turning circle (ours: good enough for all sizes)
constexpr float kGiveUpTime = 4;         // seconds hardly moving near the goal before giving up there
constexpr float kGiveUpMin = 400;        // "near the goal": 1.5 vehicle lengths, at least this
constexpr float kGiveUpMax = 800;        // and at most this
constexpr float kMakeWayLimit = 20;      // seconds traffic stands for a siren before creeping on
constexpr float kGhostTime = 3;          // seconds of passing through a driving blocker
constexpr float kMaxOffroad = 1500;      // vehicles leave the road for targets at most this far from it
constexpr std::uint8_t kEntryLane = 1; // Move action mode for the map's approach lane
constexpr float kDirectDrive = 800;      // closer targets are driven to straight if the ground allows
constexpr float kRoadReach = 4000;       // how far a vehicle looks for a road to join
constexpr std::uint32_t kGridBudget = 150000; // cells a walk search may expand
// Use the mounted model's timeline, with stock estimates for name-only prototypes.
// Use the service fleet's timings when a prototype declares a matching clip.
float rotor_wait(const model::UnitPrototype* unit, std::int32_t role, bool starting,
                 const model::RotorAnimations& clips) {
    if (unit) {
        const float seconds = starting ? unit->rotor_start_seconds : unit->rotor_stop_seconds;
        if (seconds > 0 && std::isfinite(seconds)) return seconds;
    }
    if (!unit || std::ranges::find(unit->animations, starting ? clips.start : clips.stop) == unit->animations.end())
        return 0.5f;
    if (starting) return 3;
    namespace vt = model::vehicle_type;
    switch (role) {
    case vt::kAmbulanceRhc:
    case vt::kPoliceHeli: return 5.101f;
    case vt::kThwRescueHeli: return 7.501f;
    case vt::kTvHeli: return 2.934f;
    default: return 0.5f;
    }
}

constexpr float kHeliVerticalRate = 600;
constexpr float kHeliFlareHeight = 500;
constexpr float kHeliMinDescent = 100;
constexpr float kHeliLandingTurn = 6;
constexpr float kClimbRate = 300;        // flying units: height change per second
constexpr float kFlyTurnRate = 2;        // flying units: radians per second
constexpr std::uint32_t kEntranceLocked = 1u << 1;
constexpr float kPersonSpacing = 45;     // people getting out stand at least this far apart
constexpr float kDoorwayWait = 5;        // seconds somebody waits for room behind a door
constexpr float kPersonReach = 150;      // treating or lifting a person: from at most this far
constexpr std::int32_t kDoctorPersonType = 12; // legacy PersonType of the emergency doctor
constexpr float kKeptActionWalk = 0.6f;  // share of its speed a person walks at while it keeps an action
constexpr float kDogSearchRange = 4000; // a searching dog finds casualties this near (likely)
constexpr float kPutDown = 60;           // a carried person is put down this far in front

Vec3 rotate(const Mat3& r, Vec3 v) {
    return {r.m[0][0] * v.x + r.m[0][1] * v.y + r.m[0][2] * v.z, r.m[1][0] * v.x + r.m[1][1] * v.y + r.m[1][2] * v.z,
            r.m[2][0] * v.x + r.m[2][1] * v.y + r.m[2][2] * v.z};
}

} // namespace

const ObjectState* Snapshot::find(ObjectId id) const {
    const auto it = std::lower_bound(objects.begin(), objects.end(), id,
                                     [](const ObjectState& s, ObjectId v) { return s.id < v; });
    return it != objects.end() && it->id == id ? &*it : nullptr;
}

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
constexpr float kBridge = 20; // a street deck this far above the terrain is a bridge or a ramp
constexpr float kTunnel = 80; // a street this far below the terrain is a tunnel/underpass

float terrain_of(const model::Heightfield& t, float x, float y) {
    if (t.width < 2 || t.height < 2 || t.spacing <= 0) {
        return 0;
    }
    const float fx = std::clamp((x - t.origin.x) / t.spacing, 0.0f, static_cast<float>(t.width - 1));
    const float fy = std::clamp((y - t.origin.y) / t.spacing, 0.0f, static_cast<float>(t.height - 1));
    const auto c = std::min(static_cast<std::uint32_t>(fx), t.width - 2);
    const auto r = std::min(static_cast<std::uint32_t>(fy), t.height - 2);
    const float u = fx - static_cast<float>(c), v = fy - static_cast<float>(r);
    const float* h = t.heights.data() + std::size_t{r} * t.width + c;
    return (h[0] * (1 - u) + h[1] * u) * (1 - v) + (h[t.width] * (1 - u) + h[t.width + 1] * u) * v;
}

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
    return *deck > terrain + kBridge || over_water ? *deck : terrain;
}

} // namespace

float MapGeometry::ground_height(float x, float y) const {
    return ground_height_of(terrain, grid, x, y);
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
                    p.length = std::clamp(f->first, 50.0f, 3000.0f);
                    p.width = std::clamp(f->second, 30.0f, 600.0f);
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
            if (shapes && building_footprints_.size() > before) {
                building_footprints_.back().shaped = true; // walkers go by its walls
            }
            if (!shapes && building_footprints_.size() > before) {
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
        if (m && m->ground_vehicle() && !is_player_unit(id) && !script_can_find(world_.name(m->slot)) &&
            std::ranges::any_of(spawners_, [path](const Spawner& sp) { return sp.vehicles && sp.path == path; })) {
            m->traffic = true;
            world_.set_flags(m->slot, world_.flags(m->slot) | kTraffic);
            traffic_.push_back({id, kNoSpawner, {}});
        }
    }
    build_signals(map);
    build_water_air(map);
    // The delegated constructor built fires for an empty world; now for the map's objects.
    for (std::uint32_t s = 0; s < world_.size(); ++s) {
        fire_.add_object(world_, world_.id(s));
    }
    for (const auto& [placement, child, active, burning] : setup.initial_fires) {
        if (placement >= map_ids.size()) continue;
        const ObjectId id = map_ids[placement];
        // An empty fire ID would ignite an arbitrary child of the object.
        if (const FireId fire = fire_.fire_child(id, child)) {
            if (!active) {
                execute(cmd::SetFireValue{id, fire, FireValue::Active, 0});
            } else if (burning) {
                execute(cmd::Ignite{id, fire});
            }
        }
    }
    legacy_scoring_ = map.legacy_scoring;
    if (!setup_.freeplay && !map.conditions.empty()) {
        conditions_ = map.conditions;
        execute(cmd::SetMissionActive{true});
    }
    if (setup_.freeplay) {
        hide_event_layouts(map, map_ids);
        if (setup_.freeplay_params) init_freeplay_trains();
    }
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

namespace {

// Ignore bounds without collision shapes for plants (their bounds are the crown),
// road and rail pieces, signs and poles, parts of other things, effects and helpers (likely; the
// prototypes' "router collision" flag is not read yet, docs/sim.md "People: the nav grid").
constexpr std::string_view kWalkThrough[] = {
    "trees", "bushes", "plants", "particles", "objectchildren", "housechildren", "vehicleparts",
    "dummy", "debris", "street", "highway", "bridges", "railway", "signs", "verkehrszeichen",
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

// Only the fallback grid needs walls widened to span coarse cell centres.
void update_walk_grid(NavGrid& grid, NavMesh::WalkRect r, bool add) {
    if (std::max(r.half_length, r.half_width) >= 100) {
        r.half_length = std::max(r.half_length, 40.f);
        r.half_width = std::max(r.half_width, 40.f);
    }
    if (add) {
        grid.add_obstacle({r.x, r.y, 0}, r.half_length, r.half_width, r.heading);
    } else {
        grid.remove_obstacle({r.x, r.y, 0}, r.half_length, r.half_width, r.heading);
    }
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
        const auto found = setup_.collision.find(lower_ascii(o.prototype));
        const bool shaped = found != setup_.collision.end() && !found->second.empty();
        if (shaped) {
            add_walk_shapes(ids[i], found->second);
            continue;
        }
        if (building) {
            continue; // already covered by the building footprint
        }
        const Aabb& b = o.bounds;
        const float dz = b.max.z - b.min.z;
        if (!std::isfinite(dz) || dz < 80 || !std::isfinite(b.min.x) || !std::isfinite(b.max.y)) {
            continue;
        }
        const std::string folder = lower_ascii(o.prototype);
        if (std::any_of(std::begin(kWalkThrough), std::end(kWalkThrough),
                        [&](std::string_view w) { return folder.find(w) != std::string::npos; })) {
            continue;
        }
        const Vec3 centre{(b.min.x + b.max.x) * 0.5f, (b.min.y + b.max.y) * 0.5f, 0};
        if (b.min.z > ground_height(centre.x, centre.y) + 80) {
            continue; // hangs above the ground (a roof, a sign, a bridge deck)
        }
        const auto [half_l, half_w, heading] = rect_in_bounds(b, heading_of(o.rotation));
        if (half_l > 1500 || half_w > 1500 || grid_.road_share(centre, half_l, half_w, heading) > 0.2f) {
            continue;
        }
        add_walk_obstacle(ids[i], {centre.x, centre.y, half_l, half_w, heading});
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
        if (spec.kind == ObjectKind::Person && setup_.person_traits) {
            placement.traits = setup_.person_traits(o);
        }
        if (o.kind == model::MapObjectKind::Person) {
            scene.people.push_back(id);
        } else if (o.kind == model::MapObjectKind::Vehicle &&
                   (prefix == "ccar" || (o.object_flags & 16u) || !o.linked_object.empty())) {
            if (prefix == "ccar") {
                scene.primary = id;
            }
            scene.wrecks.push_back({id, o.linked_object, o.object_flags});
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
        p.length = std::clamp(it->second.first, 50.0f, 3000.0f);
        p.width = std::clamp(it->second.second, 30.0f, 600.0f);
    }
    if (const auto it = setup_.units.find(key); it != setup_.units.end() && it->second.speed > 0) {
        // unit.xml / vehicles.xml nominal speed (e.g. 120 for NEF/STW) -> world units/s:
        // nominal * (10/9) * (1/9) * 50 = nominal * (500 / 81).
        p.max_speed = it->second.speed * (500.0f / 81.0f);
        p.acceleration = std::max(p.acceleration, p.max_speed * 0.55f);
    }
    return p;
}

float Simulation::random01() {
    rng_ = rng_ * 6364136223846793005ull + 1442695040888963407ull;
    return static_cast<float>(rng_ >> 40) / static_cast<float>(1u << 24);
}

void Simulation::build_spawners(const model::Map& map) {
    for (const auto& e : map.entities) {
        if (e.kind != model::MapEntityKind::SpawnPoint) {
            continue;
        }
        const std::string& path_name = e.reference.empty() ? e.name : e.reference;
        const auto it = std::find_if(paths_.begin(), paths_.end(),
                                     [&](const MapPath& p) { return equal_ci(p.name, path_name); });
        if (it == paths_.end() || it->points.size() < 2) {
            continue; // spawn points without a path are for scripts
        }
        Spawner s;
        s.path = static_cast<std::uint32_t>(it - paths_.begin());
        s.vehicles = e.spawn.kind == 1;
        s.interval = std::max(1.0f, e.spawn.interval);
        s.limit = std::max(1.0f, e.spawn.limit);
        for (const auto& c : e.spawns) {
            if (c.weight > 0 && !c.prototype.empty()) {
                s.choices.push_back(c);
                s.total_weight += c.weight;
            }
        }
        if (s.choices.empty()) {
            continue;
        }
        s.name = e.name;
        s.enabled = e.spawn.active; // inactive ones wait for a script
        if (s.enabled) {
            s.timer = random01() * std::min(s.interval, 10.0f); // the first ones soon, not all at once
        }
        spawners_.push_back(std::move(s));
    }
}

float Simulation::ground_height(float x, float y) const {
    return ground_height_of(terrain_, grid_, x, y);
}

float Simulation::terrain_height(float x, float y) const {
    return terrain_.width >= 2 ? terrain_of(terrain_, x, y) : ground_height(x, y);
}

// --- Players --------------------------------------------------------------------

std::vector<ObjectId> Simulation::group(std::int32_t group) const {
    const auto it = groups_.find(context_player().value);
    if (it == groups_.end() || group < 1 || group > kGroupCount) {
        return {};
    }
    return it->second[static_cast<std::size_t>(group - 1)];
}

const Simulation::PlayerView& Simulation::view_of(PlayerId player) const {
    const auto it = views_.find(player.value);
    return it == views_.end() ? default_view_ : it->second;
}

Simulation::PlayerView& Simulation::edit_view(PlayerId player) {
    return views_.try_emplace(player.value, default_view_).first->second;
}

bool Simulation::is_selected(ObjectId object, PlayerId player) const {
    return (world_.selection_mask(object) & World::player_mask(player)) != 0;
}

void Simulation::set_selected(std::uint32_t slot, PlayerId player, bool selected) {
    if (player == kNoPlayer || player.value > kMaxPlayerId) {
        return;
    }
    const auto mask = world_.selection_mask(world_.id(slot));
    const auto bit = World::player_mask(player);
    world_.set_selection_mask(slot, selected ? mask | bit : mask & ~bit);
}

void Simulation::deselect_all(std::uint32_t slot) {
    world_.set_selection_mask(slot, 0);
}

void Simulation::remove_player(PlayerId player, bool keep_groups) {
    // Removing the last player from a mask erases its entry.
    std::vector<ObjectId> selection;
    world_.for_each_selected(player, [&](ObjectId id) { selection.push_back(id); });
    for (const ObjectId id : selection) {
        set_selected(world_.slot(id), player, false);
    }
    if (!keep_groups)
        groups_.erase(player.value);
    views_.erase(player.value);
}

bool Simulation::may_command(PlayerId player, ObjectId object, std::string* reason) const {
    const std::uint32_t s = world_.slot(object);
    std::string why;
    if (s == World::kNoSlot) {
        why = "no such object";
    } else if (player == kSystemPlayer) {
        // the game itself
    } else if (setup_.control) {
        why = setup_.control(player, world_, s);
    } else if (setup_.policy == ControlPolicy::Owner && world_.owner(s) != player) {
        why = "owned by another player";
    }
    if (reason) {
        *reason = why;
    }
    return why.empty();
}

namespace {

constexpr std::int32_t kThwRecoveryType = 100;  // VT_THW_FGRR_RL

// Squad vehicle types of the legacy VehicleType (likely; the same set as the script API's
// is_squad_vehicle): no traffic (taxi, bus, driver car), no getaway car, no TV helicopter.
bool squad_vehicle_type(std::int32_t t) {
    namespace vt = model::vehicle_type;
    return (t > vt::kNone && t <= vt::kAmbulanceRtw && t != vt::kPoliceGetaway) || t == kThwRecoveryType ||
           t == vt::kThwTrailer || t == vt::kThwRescueHeli || t == vt::kFireSquad || t == vt::kPoliceSquad ||
           t == vt::kEvacuationAircraft || t == vt::kAllSquadVehicles;
}

// A script can turn an ordinary traffic car into a getaway before police give chase.
// After the occupants bail out, the marker belongs to the fleeing people instead.
bool occupied_getaway(const Simulation& sim, const Mover& m) {
    return (!m.passengers.empty() || !m.transports.empty()) &&
           sim.vehicle_type(m.id) == model::vehicle_type::kGangsterGetaway;
}

} // namespace

bool Simulation::is_player_unit(ObjectId object) const {
    const std::uint32_t s = world_.slot(object);
    if (s == World::kNoSlot) {
        return false;
    }
    return (world_.flags(s) & kCommandable) || world_.owner(s) != kNoPlayer || is_squad_unit(object);
}

bool Simulation::is_squad_unit(ObjectId object) const {
    const auto s = world_.slot(object);
    if (s == World::kNoSlot) return false;
    switch (world_.kind(s)) {
    case ObjectKind::Person: {
        const PersonState* p = persons_.find(object);
        return p && p->role == PersonRole::Squad;
    }
    case ObjectKind::Vehicle: {
        // Types 100 (THW recovery) and 200 (GTF) without wheels are things a mod made a vehicle of
        // so that scripts can treat them so: KH's standpipe, hydrant, splitter and alarm panels.
        // They are not units (play observation, 2026-12-17); the base game's vehicles of those types
        // all have wheels.
        const std::string& prototype = world_.prototype(s);
        auto it = unit_type_cache_.find(prototype);
        if (it == unit_type_cache_.end()) {
            const model::UnitPrototype* u = unit(object);
            std::int32_t type = u ? u->type : 0;
            namespace vt = model::vehicle_type;
            if (u && u->wheels == 0 && (type == kThwRecoveryType || type == vt::kFireSquad)) {
                type = -1;
            }
            it = unit_type_cache_.emplace(prototype, type).first;
        }
        if (it->second < 0) {
            return false;
        }
        if (const Mover* m = world_.mover(object); m && m->role >= 0) {
            return squad_vehicle_type(m->role); // a script may have changed it
        }
        return squad_vehicle_type(it->second);
    }
    default:
        return false;
    }
}

bool Simulation::selectable_by(PlayerId player, ObjectId object) const {
    const std::uint32_t s = world_.slot(object);
    if (s == World::kNoSlot || (world_.flags(s) & kNotSelectable)) {
        return false;
    }
    if (world_.flags(s) & kHidden) {
        // Mods hide command vehicles that serve as dispatch panels. A script
        // selects the panel and stores it in the player's recall group.
        if (world_.kind(s) != ObjectKind::Vehicle || !(world_.flags(s) & kCommandable)) {
            return false;
        }
        if (player == kSystemPlayer)
            return true;
        const auto groups = groups_.find(player.value);
        return may_command(player, object) && groups != groups_.end() &&
               std::any_of(groups->second.begin(), groups->second.end(), [&](const auto& group) {
                   return std::find(group.begin(), group.end(), object) != group.end();
               });
    }
    if (player == kSystemPlayer) {
        return true; // scripts select what they like
    }
    if (world_.flags(s) & kPublicSelection) {
        return player.value > 0 && player.value <= kMaxPlayerId;
    }
    if (is_player_unit(object)) {
        return may_command(player, object);
    }
    const PersonState* p = persons_.find(object);
    return p && (p->injured || p->dead); // a downed person: to see its health
}

// --- Commands -------------------------------------------------------------------

bool Simulation::allowed(PlayerId issuer, ObjectId object, std::string& reason) const {
    const std::uint32_t s = world_.slot(object);
    if (s == World::kNoSlot) {
        reason = "no such object";
        return false;
    }
    if (issuer == kSystemPlayer) {
        return true;
    }
    if ((world_.flags(s) & kCommandable) == 0) {
        reason = "not commandable";
        return false;
    }
    return may_command(issuer, object, &reason);
}

namespace {

// Only the front can refuse replacement. An explicit ClearActions bypasses this check.
bool protected_action(const Action& a) {
    using T = Action::Type;
    switch (a.type) {
    case T::AimEnd:
    case T::EnterVehicle:
    case T::LeaveVehicle:
    case T::EnterHouse:
    case T::LeaveHouse:
    case T::GetEquipment:
    case T::Lift:
    case T::LightOn:
    case T::UnloadPerson: return true;
    case T::Arrest: return a.mode == 1; // LinkPerson
    case T::WaterAir: return static_cast<WaterAirKind>(a.mode) == WaterAirKind::Dive;
    case T::Order: {
        const auto order = static_cast<OrderKind>(a.mode);
        return order == OrderKind::LiftWithCrane || order == OrderKind::LoadUp ||
               order == OrderKind::Pull || order == OrderKind::Unload;
    }
    case T::Ladder: {
        const auto op = static_cast<LadderOp>(a.mode);
        return op == LadderOp::BasketDown || op == LadderOp::BasketUp || op == LadderOp::Install ||
               op == LadderOp::Deinstall;
    }
    default: return false;
    }
}

void reset_route(Mover& m) {
    m.parking = {};
    m.route.clear();
    m.next = 0;
    m.planning = 0;
}

} // namespace

void Simulation::abort_actions(const Mover& m) {
    if (!mission_running()) return;
    for (const auto& a : m.actions) {
        if (a.has_run) queue_action_call(MissionCall::Kind::AbortAction, m, a);
    }
}

void Simulation::push_action(ObjectId id, Action action, ActionInsert insert) {
    Mover* m = world_.mover(id);
    if (!m || insert > ActionInsert::ReplaceFirst) return;
    auto& q = m->actions;
    if (q.empty() && insert == ActionInsert::InsertBeforeLast) return;
    if (!q.empty() && q.front().auto_extinguish) insert = ActionInsert::ReplaceFirst;
    const bool replacing = insert == ActionInsert::NewList || insert == ActionInsert::ReplaceFirst;
    if (replacing && !q.empty() && protected_action(q.front())) {
        // A running script command that gives a unit a new list twice (BFERF's quick attack:
        // "leave the engine, fetch the hose", then "walk to the outlet") would lose the second
        // one: it goes after what the same command queued.
        if (insert != ActionInsert::NewList || !executing_command_ || q.front().serial <= command_serial_) return;
        insert = ActionInsert::Append;
    }

    if (m->sustained && !walking_action(action.type)) {
        end_sustained(*m, false); // another order than walking: the kept action ends
    }
    if (replacing && !q.empty() && q.front().type == Action::Type::Move && action.type != Action::Type::Move &&
        m->response != Response::None) {
        world_.events().raise({"ResponseInterrupted", id, {}, 0, 0, 0.0f, {}, 0});
    }
    m->traffic_arrived = false;
    m->traffic_failed = false;
    action.serial = ++action_serial_;
    m->auto_spray_held = false; // something else to do ends a Stop
    if (insert == ActionInsert::NewList) {
        if (water_jobs_.contains(id)) clear_water_job(id);
        // Keep the map's entry lane when a player picks a destination
        // while the vehicle is still outside the road network.
        if (action.type == Action::Type::Move && !q.empty() && q.front().type == Action::Type::Move &&
            q.front().started && q.front().mode == kEntryLane) {
            for (std::size_t i = 1; i < q.size(); ++i) {
                if (q[i].has_run) queue_action_call(MissionCall::Kind::AbortAction, *m, q[i]);
            }
            q.resize(1);
            q.push_back(std::move(action));
            return;
        }
        abort_actions(*m);
        if (executing_command_ == id) {
            // The command can still inspect the old list. Further inserts may go before this
            // boundary and will then disappear with the old prefix when the command returns.
            deferred_list_ = action.serial;
            q.push_back(std::move(action));
            return;
        }
        q.clear();
    }
    if (q.empty()) {
        reset_route(*m);
        q.push_back(std::move(action));
        return;
    }
    switch (insert) {
    case ActionInsert::Append: q.push_back(std::move(action)); break;
    case ActionInsert::InsertAfterFirst: q.insert(q.begin() + 1, std::move(action)); break;
    case ActionInsert::InsertBeforeLast:
        if (q.size() > 1) {
            q.insert(q.end() - 1, std::move(action));
            break;
        }
        [[fallthrough]];
    case ActionInsert::Insert:
        // Replan on resume, but remember that the displaced action may need an abort.
        q.front().started = false;
        q.front().pre_checked = false;
        q.insert(q.begin(), std::move(action));
        reset_route(*m);
        break;
    case ActionInsert::ReplaceFirst:
        queue_action_call(MissionCall::Kind::PostAction, *m, q.front());
        action.pre_checked = q.front().started;
        q.front() = std::move(action);
        reset_route(*m);
        break;
    case ActionInsert::NewList: break; // handled above
    }
}

void Simulation::move_group(const cmd::MoveGroup& c) {
    // Spots on rings around the target, nearest objects to the nearest spots.
    std::vector<std::pair<float, ObjectId>> order;
    for (ObjectId id : c.objects) {
        if (const std::uint32_t s = world_.slot(id); s != World::kNoSlot && world_.mover(id)) {
            order.emplace_back(distance_sq_xy(world_.position(s), c.target), id);
        }
    }
    std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::size_t index = 0;
    for (std::size_t ring = 0; index < order.size(); ++ring) {
        const std::size_t count = ring == 0 ? 1 : ring * 6;
        for (std::size_t k = 0; k < count && index < order.size(); ++k, ++index) {
            const Mover* m = world_.mover(order[index].second);
            const float spacing = m->vehicle_like() ? std::max(m->params.length, 250.0f) * 1.2f : 90.0f;
            const float angle = 2 * kPi * static_cast<float>(k) / static_cast<float>(count);
            Vec3 spot = c.target + Vec3{std::cos(angle), std::sin(angle), 0} * (spacing * static_cast<float>(ring));
            const auto cls = m->params.mover_class;
            if (auto p = m->vehicle_like() || nav_mesh_.empty()
                             ? grid_.nearest_passable(cls, spot, spacing * 2)
                             : nav_mesh_.nearest_passable(cls, spot, spacing * 2, *nav_scratch_)) {
                spot = *p;
            }
            Action a;
            a.type = Action::Type::Move;
            a.target = m->ground_vehicle() ? c.target : spot;
            push_action(order[index].second, a, c.insert);
        }
    }
}

namespace {

// Switches a sidecar group on or off (kept sorted); "" off: all. False: too many on.
bool set_light_group(LightState& l, const std::string& group, bool on) {
    if (group.empty()) {
        l.groups_on.clear();
        return true;
    }
    if (on && traffic_advisor(group) != TrafficControl::None) {
        std::erase_if(l.groups_on, [](const auto& name) { return traffic_advisor(name) != TrafficControl::None; });
    }
    const auto it = std::lower_bound(l.groups_on.begin(), l.groups_on.end(), group);
    const bool there = it != l.groups_on.end() && *it == group;
    if (on && !there) {
        if (l.groups_on.size() >= kMaxGroupsOn) {
            return false;
        }
        l.groups_on.insert(it, group);
    } else if (!on && there) {
        l.groups_on.erase(it);
    }
    return true;
}

void change_beacon(model::BeaconControl& b, const cmd::SetBeacon& c, double now) {
    switch (c.op) {
    case BeaconOp::Angle:
        b.has_angle = true;
        b.angle = std::clamp(c.a, -360.0f, 360.0f);
        b.frozen = false;
        break;
    case BeaconOp::Sweep:
        b.has_sweep = true;
        b.sweep_min = std::clamp(std::min(c.a, c.b), -360.0f, 360.0f);
        b.sweep_max = std::clamp(std::max(c.a, c.b), -360.0f, 360.0f);
        b.has_angle = b.frozen = false;
        break;
    case BeaconOp::Speed:
        b.has_rpm = true;
        b.rpm = std::clamp(c.a, -1200.0f, 1200.0f);
        break;
    case BeaconOp::Freeze:
        if (!b.frozen) {
            b.frozen = true;
            b.frozen_at = now;
        }
        break;
    case BeaconOp::Unfreeze:
        b.frozen = false;
        b.has_angle = false;
        break;
    case BeaconOp::Reset: break;
    }
}

// A command for "" also applies to every beacon set by name, and Reset then forgets all. False:
// too many beacons set.
bool set_beacon(LightState& l, const cmd::SetBeacon& c, double now) {
    if (c.op == BeaconOp::Reset) {
        std::erase_if(l.beacons, [&](const model::BeaconControl& b) { return c.beacon.empty() || b.beacon == c.beacon; });
        return true;
    }
    auto it = std::lower_bound(l.beacons.begin(), l.beacons.end(), c.beacon,
                               [](const model::BeaconControl& b, const std::string& name) { return b.beacon < name; });
    if (it == l.beacons.end() || it->beacon != c.beacon) {
        if (l.beacons.size() >= kMaxBeaconControls) {
            return false;
        }
        // A beacon set by name starts from what was said for all of them.
        model::BeaconControl fresh;
        if (!l.beacons.empty() && l.beacons.front().beacon.empty()) {
            fresh = l.beacons.front();
        }
        fresh.beacon = c.beacon;
        it = l.beacons.insert(it, std::move(fresh));
    }
    if (c.beacon.empty()) {
        for (model::BeaconControl& b : l.beacons) {
            change_beacon(b, c, now);
        }
    } else {
        change_beacon(*it, c, now);
    }
    return true;
}

} // namespace

void Simulation::apply(const CommandMessage& msg) {
    struct Mute { // what a command changes at once asks no hook (D-184)
        int& count;
        explicit Mute(int& n) : count(n) { ++count; }
        ~Mute() { --count; }
    } mute{hook_mute_};
    if (apply_hooks(msg) ||
        apply_runtime_map(msg) || apply_equipment(msg) || apply_violence(msg) || apply_arrest(msg) || apply_ladder(msg) || apply_water_air(msg) ||
        apply_physics(msg) || apply_vehicle(msg) || apply_scene(msg) || apply_custom_action(msg) || apply_sounds(msg) || apply_data(msg) || apply_tags(msg) || apply_timers(msg) ||
        apply_events(msg) || apply_script_ui(msg) || apply_freeplay(msg) || apply_callouts(msg) || apply_weather(msg) || apply_look(msg) || apply_effects(msg) ||
        apply_presentation(msg) || apply_mission(msg) || apply_fleet(msg)) {
        return;
    }
    std::string reason;
    auto reject = [&](std::string why) {
        rejection_ = why;
        events_.push_back(event::CommandRejected{msg.issuer, static_cast<std::uint16_t>(msg.command.index()),
                                                 std::move(why)});
    };
    auto check = [&](ObjectId id) {
        if (!allowed(msg.issuer, id, reason)) {
            reject(reason);
            return false;
        }
        return true;
    };
    auto check_mover = [&](ObjectId id) {
        if (!check(id)) {
            return false;
        }
        if (!world_.mover(id)) {
            reject("the object cannot act");
            return false;
        }
        return true;
    };
    auto system_only = [&] {
        if (msg.issuer != kSystemPlayer) {
            reject("only the game may do this");
            return false;
        }
        return true;
    };
    auto action = [](Action::Type t) {
        Action a;
        a.type = t;
        return a;
    };

    msg.command.visit(
        [&](const auto& c) {
            using T = std::decay_t<decltype(c)>;
            if constexpr (std::is_same_v<T, cmd::AerialOrder>) {
                if (system_only() && !aerial_order(c)) rejection_ = "aerial order refused";
            } else if constexpr (std::is_same_v<T, cmd::WaterOrder>) {
                if (!system_only()) return;
                if ((c.operation == WaterOperation::Feed || c.operation == WaterOperation::Stream) &&
                    (!may_command(c.player, c.vehicle, &reason) || !may_command(c.player, c.person, &reason))) {
                    rejection_ = "water connection: " + reason;
                    events_.push_back(event::CommandRejected{c.player, static_cast<std::uint16_t>(msg.command.index()),
                                                             rejection_});
                    return;
                }
                if (!water_order(c)) rejection_ = "water order refused";
            } else if constexpr (std::is_same_v<T, cmd::MoveTo>) {
                if (!std::isfinite(c.target.x) || !std::isfinite(c.target.y) || !std::isfinite(c.target.z)) {
                    reject("invalid target");
                } else if (check_mover(c.object)) {
                    Action a = action(Action::Type::Move);
                    a.target = c.target;
                    prepare_move(*world_.mover(c.object), c.keep_action, c.insert);
                    push_action(c.object, a, c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::ReceivePersonEnergy>) {
                if (system_only() && check(c.person)) {
                    fire_.receive_person_energy(c.person, c.is_water, c.amount, fire_events_);
                }
            } else if constexpr (std::is_same_v<T, cmd::HurtPerson>) {
                if (system_only() && check(c.person)) {
                    persons_.damage_source().hit = true;
                    persons_.hurt(c.person, c.reason, c.amount, person_events_);
                    persons_.damage_source() = {};
                }
            } else if constexpr (std::is_same_v<T, cmd::InjurePerson>) {
                if (system_only() && check(c.person)) {
                    persons_.injure(c.person, c.reason, person_events_);
                }
            } else if constexpr (std::is_same_v<T, cmd::KillPerson>) {
                if (system_only() && check(c.person)) {
                    persons_.kill(c.person, c.reason, person_events_);
                }
            } else if constexpr (std::is_same_v<T, cmd::HealPerson>) {
                if (system_only() && check(c.person)) {
                    persons_.heal(c.person, c.amount, person_events_);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetPersonValue>) {
                if (system_only() && check(c.person)) {
                    persons_.set_value(c.person, c.what, c.value);
                }
            } else if constexpr (std::is_same_v<T, cmd::ContaminationArea>) {
                if (system_only() && check(c.source)) {
                    if (!std::isfinite(c.radius) || c.radius < 0 || c.kind > cmd::ContaminationKind::Biological ||
                        c.operation > cmd::AreaOperation::Remove) {
                        reject("invalid contamination area");
                    } else if (c.operation == cmd::AreaOperation::Check) {
                        expose_nearby(c);
                    } else if (c.operation == cmd::AreaOperation::Remove) {
                        contamination_areas_.erase(c.source);
                    } else {
                        contamination_areas_[c.source] = c;
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::ContaminationByObject>) {
                if (system_only() && check(c.emitter) && (!c.source || check(c.source))) {
                    if (!std::isfinite(c.radius) || c.radius < 0 || c.kind > cmd::ContaminationKind::Biological ||
                        c.insert > ActionInsert::ReplaceFirst) {
                        reject("invalid contamination emitter");
                    } else {
                        world_.ensure_mover(c.emitter, default_params(world_.kind(world_.slot(c.emitter))));
                        Action a = action(Action::Type::ContaminationByObject);
                        a.other = c.source;
                        a.mode = static_cast<std::uint8_t>(c.kind);
                        a.radius = c.radius;
                        push_action(c.emitter, a, c.insert);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::Contaminate> || std::is_same_v<T, cmd::Expose>) {
                if (system_only() && check(c.person)) {
                    if (c.kind > cmd::ContaminationKind::Biological) {
                        reject("invalid contamination kind");
                    } else if constexpr (std::is_same_v<T, cmd::Expose>) {
                        expose(c.person, c.kind);
                    } else {
                        const auto bit = static_cast<std::uint8_t>(1u << static_cast<unsigned>(c.kind));
                        persons_.contaminate(c.person, bit, c.on);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::Heal> || std::is_same_v<T, cmd::Lift>) {
                if (check_mover(c.object)) {
                    // A doctor inside an ambulance treats its patient by clicking the vehicle
                    // (BFERF's heal.script; the action finds the patient when it starts).
                    bool vehicle_target = false;
                    if constexpr (std::is_same_v<T, cmd::Heal>) {
                        const Mover* tv = world_.mover(c.target);
                        vehicle_target = tv && tv->vehicle_like();
                    }
                    if (!persons_.find(c.object) || (!persons_.find(c.target) && !vehicle_target) ||
                        c.object == c.target) {
                        reject("a person acts on another person");
                    } else {
                        Action a = action(std::is_same_v<T, cmd::Heal> ? Action::Type::Heal : Action::Type::Lift);
                        a.other = c.target;
                        if constexpr (std::is_same_v<T, cmd::Heal>) {
                            a.mode = c.keep_alive ? 1 : 0;
                        }
                        push_action(c.object, a, c.insert);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::Arrest>) {
                if (check_mover(c.object)) {
                    if (!persons_.find(c.object) || !persons_.find(c.target) || c.object == c.target) {
                        reject("a person arrests another person");
                    } else {
                        Action a = action(Action::Type::Arrest);
                        a.other = c.target;
                        a.mode = c.link_only ? 1 : 0;
                        a.agent = c.fight ? 1 : 0;
                        push_action(c.object, a, c.insert);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::Release>) {
                if (check_mover(c.object)) {
                    Action a = action(Action::Type::Release);
                    a.mode = c.unfasten ? 1 : 0;
                    push_action(c.object, a, c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::UnloadPerson>) {
                if (check_mover(c.object)) {
                    push_action(c.object, action(Action::Type::UnloadPerson), c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetPersonResistance>) {
                if (system_only() && check(c.person)) {
                    persons_.set_resistance(c.person, c.reason, c.value);
                }
            } else if constexpr (std::is_same_v<T, cmd::AttachObject>) {
                if (system_only() && check(c.object) && check(c.person)) {
                    const std::uint32_t os = world_.slot(c.object), ps = world_.slot(c.person);
                    if (c.object == c.person || world_.kind(os) == ObjectKind::Person ||
                        world_.kind(os) == ObjectKind::House || world_.kind(os) == ObjectKind::OpenHouse ||
                        world_.kind(ps) != ObjectKind::Person) {
                        reject("an object is attached to a person");
                    } else if (c.on) {
                        attached_[c.object] = c.person;
                        world_.set_position(os, world_.position(ps));
                    } else if (attached_.erase(c.object) > 0) {
                        // Put down in front of the person.
                        Vec3 at = world_.position(ps);
                        if (const Mover* pm = world_.mover(c.person)) {
                            at = at + Vec3{std::cos(pm->heading), std::sin(pm->heading), 0} * kPutDown;
                        }
                        at.z = ground_height(at.x, at.y);
                        world_.set_position(os, at);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::SetTrainWaggon>) {
                if (system_only() && check(c.train) && check(c.waggon)) {
                    couple_waggon(c);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetCarried>) {
                if (system_only() && check(c.person)) {
                    PersonState* p = persons_.find(c.person);
                    PersonState* carrier = c.carrier ? persons_.find(c.carrier) : nullptr;
                    if (!p || (c.on && (!carrier || carrier == p || carrier->carrying || p->carried_by))) {
                        reject("a free person is carried by another");
                    } else if (c.on) {
                        carrier->carrying = c.person;
                        p->carried_by = c.carrier;
                        if (Mover* cm = world_.mover(c.carrier)) {
                            cm->linked = c.person;
                        }
                        world_.set_flags(world_.slot(c.person), world_.flags(world_.slot(c.person)) | kCarried);
                        begin_stretcher(c.carrier);
                    } else if (p->carried_by) {
                        const ObjectId from = p->carried_by;
                        if (PersonState* old = persons_.find(from); old && old->carrying == c.person) {
                            old->carrying = kNoObject;
                        }
                        if (Mover* cm = world_.mover(from); cm && cm->linked == c.person) {
                            cm->linked = kNoObject;
                        }
                        p->carried_by = kNoObject;
                        world_.set_flags(world_.slot(c.person), world_.flags(world_.slot(c.person)) & ~kCarried);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::CallDog>) {
                if (check_mover(c.object)) {
                    if (!persons_.find(c.object)) {
                        reject("a person calls a dog");
                    } else {
                        Action a = action(Action::Type::CallDog);
                        a.other = c.dog;
                        a.value = 30; // gives up after this many seconds
                        push_action(c.object, a, c.insert);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::DogSearch>) {
                if (check_mover(c.object)) {
                    const PersonState* p = persons_.find(c.object);
                    if (!p || !p->rescue_dog) {
                        reject("only a rescue dog searches");
                    } else {
                        push_action(c.object, action(Action::Type::DogSearch), c.insert);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::PushOrder>) {
                const bool needs_target = c.kind == OrderKind::Negotiate || c.kind == OrderKind::AskPerson ||
                                          c.kind == OrderKind::EvacuatePerson || c.kind == OrderKind::PickUp ||
                                          c.kind == OrderKind::Pull || c.kind == OrderKind::LoadUp ||
                                          c.kind == OrderKind::LiftWithCrane || c.kind == OrderKind::Follow ||
                                          c.kind == OrderKind::TurnToActor || c.kind == OrderKind::Repair;
                const bool scripted = c.kind == OrderKind::Jump || c.kind == OrderKind::Repair;
                if ((!scripted || system_only()) && check_mover(c.object)) {
                    if (c.target && !check(c.target)) {
                        // rejected by check
                    } else if (needs_target && !c.target) {
                        reject("the order needs a target");
                    } else if (!std::isfinite(c.value) || !std::isfinite(c.point.x) || !std::isfinite(c.point.y) ||
                               !std::isfinite(c.point.z) || c.halt_type > 2 || c.text.size() > 255) {
                        reject("bad order");
                    } else if (c.kind == OrderKind::LoadUp && c.flag_a) {
                        if (system_only()) {
                            Mover& carrier = *world_.mover(c.object);
                            const auto slot = world_.slot(c.target);
                            if (!is_transporter(c.object) || !world_.mover(c.target) ||
                                world_.owner(carrier.slot) != world_.owner(slot) ||
                                distance_xy(world_.position(carrier.slot), world_.position(slot)) > kCraneReach ||
                                !attach_load(carrier, c.target)) {
                                reject("cannot attach initial vehicle load");
                            }
                        }
                    } else if (c.kind == OrderKind::TurnToActor) {
                        Action a = action(Action::Type::TurnTo);
                        a.other = c.target;
                        a.target = c.point;
                        push_action(c.object, a, c.insert);
                    } else {
                        Action a = action(Action::Type::Order);
                        a.mode = static_cast<std::uint8_t>(c.kind);
                        a.agent = static_cast<std::uint8_t>(c.halt_type);
                        a.other = c.target;
                        a.target = c.point;
                        a.value = std::max(0.0f, c.value);
                        a.path = (c.flag_a ? 1u : 0u) | (c.flag_b ? 2u : 0u);
                        // Preserve the path before a scripted U-turn replaces its action.
                        const auto& queue = world_.mover(c.object)->actions;
                        if (c.kind == OrderKind::RedirectCar && !queue.empty() &&
                            queue.front().type == Action::Type::FollowPath && queue.front().started &&
                            (c.insert == ActionInsert::NewList || c.insert == ActionInsert::ReplaceFirst)) {
                            a.rounds = static_cast<std::int32_t>(queue.front().path + 1);
                        }
                        a.command = c.text;
                        push_action(c.object, a, c.insert);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::ExecuteCommand>) {
                using MapKind = cmd::MapTarget::Kind;
                const auto map = c.map_target;
                if (map.kind != MapKind::None &&
                    (c.target || c.fire || c.has_pos ||
                     (map.kind == MapKind::Area ? !virtual_object_alive(map.index)
                                                : map.kind != MapKind::Spawn || !spawn_point_alive(map.index)))) {
                    reject("invalid map target");
                } else if (check(c.object)) {
                    world_.ensure_mover(c.object, default_params(world_.kind(world_.slot(c.object))));
                    Action a = action(Action::Type::ExecuteCommand);
                    a.script_player = msg.issuer == kSystemPlayer ? script_player_ : msg.issuer;
                    a.command = c.command;
                    a.other = c.target;
                    a.fire = c.fire;
                    a.target = c.target_pos;
                    a.has_pos = c.has_pos;
                    a.child_id = c.child_id;
                    a.check_target = c.check_target;
                    a.mode = static_cast<std::uint8_t>(map.kind);
                    a.path = map.index;
                    push_action(c.object, a, c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetGameSpeed>) {
                game_speed_ = std::clamp(c.speed, 0.0f, 8.0f);
            } else if constexpr (std::is_same_v<T, cmd::SetTimeOfDay>) {
                if (system_only()) {
                    time_of_day_ = wrap_time_of_day(c.seconds);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetDaySpeed>) {
                if (system_only() && std::isfinite(c.speed)) {
                    day_speed_ = std::clamp(c.speed, 0.0f, 10000.0f);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetMoverClass>) {
                if (system_only() && check(c.object) && c.mover_class < model::kMoverClassCount) {
                    const auto terrain = static_cast<MoverClass>(c.mover_class);
                    const auto kind = world_.kind(world_.slot(c.object));
                    if (kind == ObjectKind::Object && (terrain == MoverClass::Boat || terrain == MoverClass::Ship)) {
                        // Flood debris becomes movable before the script gives it a path.
                        world_.ensure_mover(c.object, default_params(kind)).params.mover_class = terrain;
                    } else if (check_mover(c.object)) {
                        world_.mover(c.object)->params.mover_class = terrain;
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::SetAreaTerrain>) {
                wait_for_routes();
                if (system_only()) {
                    if (c.area < virtual_areas_.size() && virtual_areas_[c.area].made) {
                        if (virtual_areas_[c.area].removed || !set_made_area_terrain(c.area, c.terrain)) {
                            reject("no such area or terrain type '" + c.terrain + "'");
                        }
                    } else if (c.area >= virtual_areas_.size() ||
                        !grid_.set_area_terrain(virtual_areas_[c.area].polygon, c.terrain)) {
                        reject("no such area or terrain type '" + c.terrain + "'");
                    } else {
                        auto& area = virtual_areas_[c.area];
                        area.terrain = c.terrain;
                        if (!nav_mesh_.empty() && !nav_mesh_.set_area_terrain(area.polygon, c.terrain)) {
                            // Detour has a finite area table. Never serve stale paths on overflow.
                            nav_mesh_ = {};
                        }
                        // A flood can activate a whole harbour after its local dive sites.
                        // Preserve the sites in both routing representations.
                        if (equal_ci(c.terrain, "Deep Water")) {
                            for (const auto& site : virtual_areas_) {
                                if (site.made || !equal_ci(site.terrain, "Diver")) continue;
                                grid_.set_area_terrain(site.polygon, site.terrain);
                                if (!nav_mesh_.empty() && !nav_mesh_.set_area_terrain(site.polygon, site.terrain)) {
                                    nav_mesh_ = {};
                                }
                            }
                        }
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::SetDayCycle>) {
                if (system_only()) {
                    day_cycle_ = model::DayCycle{c.night_from, c.night_to};
                }
            } else if constexpr (std::is_same_v<T, cmd::SetTrafficEnabled>) {
                if (system_only()) {
                    setup_.traffic = c.enabled;
                }
            } else if constexpr (std::is_same_v<T, cmd::CloseRoad>) {
                if (system_only() && !close_road(c)) {
                    reject("no road there, or too many closures");
                }
            } else if constexpr (std::is_same_v<T, cmd::OpenRoad>) {
                if (system_only() && !open_road(c.closure)) {
                    reject("no such road closure");
                }
            } else if constexpr (std::is_same_v<T, cmd::SetSignalPhase>) {
                if (system_only() && !set_signal_phase(c)) {
                    reject("no such signal or phase, or its lights do not run by themselves");
                }
            } else if constexpr (std::is_same_v<T, cmd::SetSignalMode>) {
                if (system_only() && !set_signal_mode(c)) {
                    reject("no such signal or mode");
                }
            } else if constexpr (std::is_same_v<T, cmd::SetHouseState>) {
                if (system_only() && check(c.object) &&
                    world_.kind(world_.slot(c.object)) == ObjectKind::OpenHouse) {
                    set_house_door(c.object, c.door, c.open, c.locked);
                }
            } else if constexpr (std::is_same_v<T, cmd::ShowCeiling>) {
                if (system_only() && check(c.object) &&
                    world_.kind(world_.slot(c.object)) == ObjectKind::OpenHouse) {
                    // Squad members inside keep the roof off whatever a script releases or closes:
                    // nothing would reopen it over them.
                    const bool occupied = std::ranges::any_of(world_.movers(), [&](const Mover& m) {
                        return m.house == c.object && reveals_house(m);
                    });
                    if (c.op == cmd::CeilingOp::Show) {
                        world_.edit_house_state(c.object).ceiling_hidden = !c.show;
                        std::erase_if(closing_houses_, [&](const auto& h) { return h.first == c.object; });
                        if (!c.show) {
                            set_cutaway(c.object, true, c.operate_entrance);
                        } else if (!occupied) {
                            if (c.close_now) {
                                set_cutaway(c.object, false, c.operate_entrance);
                            } else { // closes with the next roof update
                                closing_houses_.emplace_back(c.object, c.operate_entrance);
                            }
                        }
                    } else if (c.op == cmd::CeilingOp::Close) {
                        if (!occupied) set_cutaway(c.object, false, true);
                    } else {
                        set_cutaway(c.object, occupied || world_.house_state(c.object).ceiling_hidden, true);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::SetPersonBehaviour>) {
                if (system_only() && check(c.person) && persons_.find(c.person)) {
                    apply_behaviour(c);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetCrowd>) {
                if (system_only()) {
                    apply_crowd(c);
                }
            } else if constexpr (std::is_same_v<T, cmd::StopMovement>) {
                if (check_mover(c.object)) {
                    Mover* m = world_.mover(c.object);
                    if (m->sustained) {
                        end_sustained(*m, false); // Stop ends a kept action too
                    }
                    if (m->response != Response::None) {
                        world_.events().raise({"ResponseInterrupted", c.object, {}, 0, 0, 0.0f, {}, 0});
                    }
                    m->actions.clear();
                    m->route.clear();
                    m->next = 0;
                    m->speed = 0;
                    if (msg.issuer != kSystemPlayer || script_player_ != kNoPlayer) m->auto_spray_held = true;
                    if (PersonState* p = persons_.find(c.object)) {
                        p->fleeing = false; // a stopped person does not run on
                        p->resorting = false;
                    }
                }
            }
            // A new chain: MSVC nests each `else if` and stops at 128 blocks (C1061).
            if constexpr (std::is_same_v<T, cmd::SetMoney>) {
                if (system_only()) {
                    set_money(c.amount);
                }
            } else if constexpr (std::is_same_v<T, cmd::AddMoney>) {
                if (system_only()) {
                    set_money(std::int64_t{money_} + c.amount);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetGroup>) {
                if (c.group < 1 || c.group > kGroupCount) {
                    reject("no group " + std::to_string(c.group));
                } else {
                    auto& g = groups_[player_of(msg.issuer).value][static_cast<std::size_t>(c.group - 1)];
                    std::vector<ObjectId> members;
                    for (const ObjectId id : c.objects) {
                        if (world_.exists(id) &&
                            (msg.issuer == kSystemPlayer || selectable_by(msg.issuer, id)) &&
                            std::find(members.begin(), members.end(), id) == members.end()) {
                            members.push_back(id);
                        }
                    }
                    g = std::move(members);
                }
            } else if constexpr (std::is_same_v<T, cmd::MoveGroup>) {
                cmd::MoveGroup allowed_group = c;
                std::erase_if(allowed_group.objects, [&](ObjectId id) { return !check_mover(id); });
                move_group(allowed_group);
            } else if constexpr (std::is_same_v<T, cmd::FollowPath>) {
                if (check_mover(c.object)) {
                    const auto path = find_path_index(c.path, c.options.id);
                    if (!path) {
                        reject("no path named '" + c.path + "'");
                    } else {
                        Action a = action(Action::Type::FollowPath);
                        a.path = *path;
                        a.mode = static_cast<std::uint8_t>(c.options.direction);
                        a.value = c.options.speed;
                        push_action(c.object, a, c.insert);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::Pursue>) {
                if (check_mover(c.object) && check(c.target)) {
                    Action a = action(Action::Type::Pursue);
                    a.other = c.target;
                    a.target = world_.position(world_.slot(c.target));
                    push_action(c.object, a, c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::Escape>) {
                if (check_mover(c.object)) {
                    Action a = action(Action::Type::Evade);
                    a.value = std::max(0.0f, c.seconds);
                    push_action(c.object, a, c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetObjectPath>) {
                if (system_only() && check(c.object)) {
                    const std::uint32_t s = world_.slot(c.object);
                    const auto path = find_path_index(c.path, c.options.id);
                    Mover& m = world_.ensure_mover(c.object, default_params(world_.kind(s)));
                    m.object_path = path ? static_cast<std::int32_t>(*path) : -1;
                    m.object_path_speed = path && std::isfinite(c.options.speed) ? std::max(0.0f, c.options.speed) : 0;
                    m.object_path_forward = c.options.direction == cmd::PathDirection::Map
                                                ? !path || paths_[*path].mode != 1
                                                : c.options.direction == cmd::PathDirection::Forward;
                    // A flood current carries swimmers and floating objects. Reassigning
                    // the current when a barrel starts smoking must not rewind its path.
                    const auto* person = persons_.find(c.object);
                    const bool drifting = world_.owner(s) == kNoPlayer &&
                                          (m.params.mover_class == MoverClass::Boat ||
                                           m.params.mover_class == MoverClass::Ship ||
                                           (person && person->drowning()));
                    if (drifting && path && !m.actions.empty() && m.actions.front().assigned_track &&
                        m.actions.front().path == *path &&
                        m.actions.front().mode == static_cast<std::uint8_t>(c.options.direction)) return;
                    // Ordinary patrols separately queue a FollowPath action.
                    if (!m.actions.empty() && m.actions.front().assigned_track) {
                        reset_route(m);
                        m.speed = 0;
                    }
                    std::erase_if(m.actions, [](const Action& a) { return a.assigned_track; });
                    const bool staged = mission_running() && mission_.status.cutscene && world_.owner(s) == kNoPlayer;
                    const bool train = m.vehicle_like() && m.params.mover_class == MoverClass::TrackVehicle;
                    if (path && (staged || train || drifting)) {
                        Action a = action(Action::Type::FollowPath);
                        a.assigned_track = true;
                        a.path = *path;
                        a.value = m.object_path_speed;
                        a.mode = static_cast<std::uint8_t>(c.options.direction);
                        push_action(c.object, a, ActionInsert::Append);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::RemoveFromRouter>) {
                if (system_only() && check(c.object)) {
                    unrouted_.insert(c.object.value);
                    set_in_pathfinder(c.object, false);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetSpawnPointEnabled>) {
                if (system_only()) {
                    for (Spawner& sp : spawners_) {
                        if (!sp.removed && equal_ci(sp.name, c.name)) {
                            sp.enabled = c.enabled;
                        }
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::SetCurrentPathSpeed>) {
                if (system_only() && check(c.object) && std::isfinite(c.speed) && c.speed >= 0 &&
                    std::isfinite(c.step)) {
                    Mover* m = world_.mover(c.object);
                    if (m && !m->actions.empty() && m->actions.front().type == Action::Type::FollowPath) {
                        Action& path = m->actions.front();
                        path.path_speed_step = c.step;
                        path.path_speed_target = c.speed;
                        if (c.step == 0) {
                            path.path_stopped = c.speed == 0;
                            path.value = c.speed;
                            if (path.assigned_track) m->object_path_speed = c.speed;
                            else if (path.started && c.speed > 0) m->params.max_speed = c.speed;
                        }
                    } else if (m && c.step == 0) {
                        m->object_path_speed = c.speed;
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::SetPathPaused>) {
                if (system_only() && check(c.object)) {
                    const std::uint32_t s = world_.slot(c.object);
                    world_.ensure_mover(c.object, default_params(world_.kind(s))).path_paused = c.paused;
                }
            } else if constexpr (std::is_same_v<T, cmd::SetPathOnFinishDeleteObject>) {
                if (system_only() && c.path_index < paths_.size()) {
                    paths_[c.path_index].on_finish_delete_object = c.delete_on_finish;
                }
            } else if constexpr (std::is_same_v<T, cmd::Wait>) {
                // Any object can wait and run commands: scripts drive loops on hidden
                // helper objects (BFERF and KH sirens).
                if (check(c.object)) {
                    world_.ensure_mover(c.object, default_params(world_.kind(world_.slot(c.object))));
                    Action a = action(Action::Type::Wait);
                    a.mode = static_cast<std::uint8_t>(c.kind);
                    a.value = c.kind == cmd::WaitKind::Nop ? 0.0f : std::max(0.0f, c.seconds);
                    push_action(c.object, a, c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::ReceivePersonEnergy>) {
                if (system_only() && check(c.person)) {
                    fire_.receive_person_energy(c.person, c.is_water, c.amount, fire_events_);
                }
            } else if constexpr (std::is_same_v<T, cmd::RotateTarget>) {
                if (system_only() && check(c.object) && check(c.target) && std::isfinite(c.seconds) &&
                    std::isfinite(c.radians.x) && std::isfinite(c.radians.y) && std::isfinite(c.radians.z)) {
                    // A placed door is ordinary scenery until a script animates it.
                    for (const ObjectId id : {c.object, c.target}) {
                        world_.ensure_mover(id, default_params(world_.kind(world_.slot(id))));
                    }
                    Action a = action(Action::Type::RotateTarget);
                    a.other = c.target;
                    a.target = c.radians;
                    a.value = c.seconds;
                    push_action(c.object, a, c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::TurnTo>) {
                if (check_mover(c.object)) {
                    Action a = action(Action::Type::TurnTo);
                    a.target = c.target;
                    // A script may queue the initial facing right after placing a vehicle in a tight bay.
                    // Keep the exemption on that action alone, even if it runs for many ticks.
                    if (msg.issuer == kSystemPlayer && newly_placed_vehicles_.erase(c.object.value)) {
                        a.mode = 1;
                    }
                    push_action(c.object, a, c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::MoveToPoint>) {
                // Scripts only: it goes through buildings (docs/sim.md "Gliding and parking").
                if (system_only() && check(c.object)) {
                    world_.ensure_mover(c.object, default_params(world_.kind(world_.slot(c.object))));
                    Action a = action(Action::Type::MoveToPoint);
                    a.other = c.target;
                    a.value = std::isfinite(c.speed) ? std::max(0.0f, c.speed) : 0.0f;
                    push_action(c.object, a, c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::ReceivePersonEnergy>) {
                if (system_only() && check(c.person)) {
                    fire_.receive_person_energy(c.person, c.is_water, c.amount, fire_events_);
                }
            } else if constexpr (std::is_same_v<T, cmd::EnterVehicle>) {
                if (check_mover(c.person)) {
                    const std::uint32_t ps = world_.slot(c.person), vs = world_.slot(c.vehicle);
                    if (world_.kind(ps) != ObjectKind::Person || vs == World::kNoSlot ||
                        world_.kind(vs) != ObjectKind::Vehicle) {
                        reject("a person enters a vehicle");
                    } else {
                        Action a = action(Action::Type::EnterVehicle);
                        a.other = c.vehicle;
                        push_action(c.person, a, c.insert);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::LeaveVehicle>) {
                if (check_mover(c.person)) {
                    push_action(c.person, action(Action::Type::LeaveVehicle), c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::Flee>) {
                if (check_mover(c.object)) {
                    Action a = action(Action::Type::Flee);
                    a.target = c.from;
                    a.value = std::max(0.0f, c.radius);
                    push_action(c.object, a, c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::ReceivePersonEnergy>) {
                if (system_only() && check(c.person)) {
                    fire_.receive_person_energy(c.person, c.is_water, c.amount, fire_events_);
                }
            } else if constexpr (std::is_same_v<T, cmd::ClearActions>) {
                if (check_mover(c.object)) {
                    if (water_jobs_.contains(c.object)) clear_water_job(c.object);
                    Mover* m = world_.mover(c.object);
                    if (m->sustained) {
                        end_sustained(*m, false);
                    }
                    if (m->response != Response::None) {
                        world_.events().raise({"ResponseInterrupted", c.object, {}, 0, 0, 0.0f, {}, 0});
                    }
                    abort_actions(*m);
                    m->actions.clear();
                    reset_route(*m);
                    if (executing_command_ == c.object) deferred_list_ = 0;
                    // A player's Stop, directly or through a command script.
                    if (msg.issuer != kSystemPlayer || script_player_ != kNoPlayer) m->auto_spray_held = true;
                }
            } else if constexpr (std::is_same_v<T, cmd::SetPosition>) {
                if (check(c.object)) {
                    Mover& m = world_.ensure_mover(c.object, default_params(world_.kind(world_.slot(c.object))));
                    m.route.clear();
                    m.next = 0;
                    if (!m.actions.empty()) {
                        m.actions.front().started = false;
                    }
                    if (world_.position(m.slot) != c.position) {
                        for (auto& pad : jumppads_) {
                            if (pad.object == c.object) pad.house = {};
                        }
                    }
                    world_.set_position(m.slot, c.position);
                    m.staged_in_building = false;
                    // Scripts can stage a suspect at the exact origin of the closed
                    // building identified by their user data. Keep script access but
                    // exclude the actor from play until their next real placement.
                    const auto ref = world_.user_data(m.slot);
                    const auto* person = persons_.find(c.object);
                    if (ref > 0 && !m.house && person && person->role == PersonRole::Gangster &&
                        !person->dead && !person->injured && !person->arrested) {
                        const auto house = world_.slot(ObjectId{static_cast<std::uint32_t>(ref)});
                        if (house != World::kNoSlot && world_.kind(house) == ObjectKind::House &&
                            world_.position(house) == c.position) {
                            m.staged_in_building = true;
                            world_.set_flags(m.slot, world_.flags(m.slot) | kUnplaced);
                            return;
                        }
                    }
                    move_walk_obstacle(c.object);
                    fire_.relocate(world_, c.object);
                    if (world_.flags(m.slot) & kUnplaced) {
                        if (msg.issuer == kSystemPlayer && m.ground_vehicle()) {
                            newly_placed_vehicles_.insert(c.object.value);
                        }
                        world_.set_flags(m.slot, world_.flags(m.slot) & ~kUnplaced);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::SetHeading>) {
                if (check(c.object)) {
                    Mover& m = world_.ensure_mover(c.object, default_params(world_.kind(world_.slot(c.object))));
                    m.heading = wrap_angle(c.heading);
                    world_.set_rotation(m.slot, rotation_z(m.heading));
                    move_walk_obstacle(c.object);
                    world_.set_flags(m.slot, world_.flags(m.slot) | kUpright);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetRotation>) {
                if (system_only() && check(c.object)) {
                    const std::uint32_t s = world_.slot(c.object);
                    const Mat3 r{{{{c.row0.x, c.row0.y, c.row0.z},
                                   {c.row1.x, c.row1.y, c.row1.z},
                                   {c.row2.x, c.row2.y, c.row2.z}}}};
                    world_.set_rotation(s, r);
                    move_walk_obstacle(c.object);
                    const bool upright = r.m[2][2] > 0.999f;
                    world_.set_flags(s, upright ? world_.flags(s) | kUpright : world_.flags(s) & ~kUpright);
                    if (Mover* m = world_.mover(c.object)) {
                        m->heading = heading_of(r);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::SetMaxSpeed>) {
                if (check_mover(c.object)) {
                    Mover* m = world_.mover(c.object);
                    m->params.max_speed = c.speed > 0 ? c.speed : m->default_max_speed;
                }
            } else if constexpr (std::is_same_v<T, cmd::SetHidden>) {
                if (check(c.object)) {
                    if (!c.hidden) {
                        if (const Mover* mv = world_.mover(c.object); mv && (mv->vehicle || mv->loaded_on)) {
                            return; // passengers and loaded units stay hidden until they disembark
                        }
                    }
                    const std::uint32_t s = world_.slot(c.object);
                    const std::uint32_t f = world_.flags(s);
                    world_.set_flags(s, c.hidden ? f | kHidden : f & ~kHidden);
                    set_in_pathfinder(c.object, !c.hidden);
                    if (c.hidden) {
                        if (world_.lights(c.object).blue) {
                            world_.events().raise({"ResponseInterrupted", c.object, {}, 0, 0, 0.0f, {}, 0});
                        }
                        deselect_all(s);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::SetCameraLimit>) {
                if (system_only() && std::isfinite(c.z) && c.z >= 0) {
                    (c.upper ? camera_max_z_ : camera_min_z_) = c.z;
                }
            } else if constexpr (std::is_same_v<T, cmd::SetCamera>) {
                if (system_only() && std::isfinite(c.eye.x) && std::isfinite(c.eye.y) && std::isfinite(c.eye.z)) {
                    const auto jump = [&](PlayerView& v) {
                        release_script_camera(v); // put somewhere: no follow or turn goes on
                        v.jump_eye = v.eye = c.eye;
                        ++v.jumps;
                    };
                    // The player a script answers, or everybody (a mission's camera).
                    if (script_player_ != kNoPlayer) {
                        jump(edit_view(script_player_));
                    } else {
                        jump(default_view_);
                        for (auto& [player, v] : views_) {
                            jump(v);
                        }
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::ReportCamera>) {
                PlayerView& v = edit_view(player_of(msg.issuer));
                v.eye = c.eye;
                v.forward = c.forward;
                v.up = c.up;
                v.reported = true;
            } else if constexpr (std::is_same_v<T, cmd::ShowHide>) {
                // Any object, as for DeleteOwner: scripts hide helpers and new units.
                if (check(c.object)) {
                    world_.ensure_mover(c.object, default_params(world_.kind(world_.slot(c.object))));
                    Action a = action(Action::Type::ShowHide);
                    a.value = c.hidden ? 1.0f : 0.0f;
                    push_action(c.object, a, c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetSelected>) {
                // Selection includes inspection. Orders check control separately.
                const std::uint32_t slot = world_.slot(c.object);
                if (slot == World::kNoSlot) {
                    reject("no such object");
                } else if (c.selected) {
                    if (selectable_by(msg.issuer == kSystemPlayer ? kSystemPlayer : player_of(msg.issuer),
                                      c.object)) {
                        const PlayerId p = player_of(msg.issuer);
                        if (msg.issuer != kSystemPlayer && mission_running() && !is_selected(c.object, p)) {
                            MissionCall call;
                            call.kind = MissionCall::Kind::UnitSelected;
                            call.player = p;
                            call.object = c.object;
                            if (call_mission(call) || !world_.exists(c.object)) return;
                        }
                        set_selected(world_.slot(c.object), p, true);
                        world_.events().raise(
                            {"Selected", c.object, {}, static_cast<std::int32_t>(p.value), 0, 0.0f, {}, 0});
                    }
                } else if (msg.issuer == kSystemPlayer && script_player_ == kNoPlayer) {
                    const bool was = is_selected(c.object, kNoPlayer);
                    deselect_all(slot); // the game's own scripts: nobody keeps it
                    if (was) {
                        world_.events().raise({"Deselected", c.object, {}, 0, 0, 0.0f, {}, 0});
                    }
                } else {
                    const PlayerId p = player_of(msg.issuer);
                    const bool was = is_selected(c.object, p);
                    set_selected(slot, p, false);
                    if (was) {
                        world_.events().raise({"Deselected", c.object, {}, static_cast<std::int32_t>(p.value),
                                               0, 0.0f, {}, 0});
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::SetSelectable>) {
                if (system_only() && check(c.object)) {
                    const std::uint32_t s = world_.slot(c.object);
                    const std::uint32_t f = world_.flags(s);
                    world_.set_flags(s, c.selectable ? f & ~kNotSelectable : f | kNotSelectable);
                    if (!c.selectable) {
                        deselect_all(s);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::SetObjectsSelectable>) {
                if (system_only()) {
                    objects_selectable_ = c.selectable;
                }
            } else if constexpr (std::is_same_v<T, cmd::SetFirePosition>) {
                if (system_only()) {
                    fire_.set_position(c.fire, c.position);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetCommandable>) {
                if (system_only() && check(c.object)) {
                    const std::uint32_t s = world_.slot(c.object);
                    const auto flags = world_.flags(s) | kCommandabilitySet;
                    world_.set_flags(s, c.commandable ? flags | kCommandable : flags & ~kCommandable);
                }
            } else if constexpr (std::is_same_v<T, cmd::AssignCommand>) {
                if (system_only() && check(c.object) && !c.name.empty()) {
                    const std::uint32_t s = world_.slot(c.object);
                    if (ObjectCommand* o = world_.find_command(s, c.name)) {
                        o->from_child = false;
                    } else {
                        world_.commands(s).push_back({c.name, true});
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::RemoveCommand>) {
                if (system_only() && check(c.object)) {
                    std::erase_if(world_.commands(world_.slot(c.object)),
                                  [&](const ObjectCommand& o) { return same_command_name(o.name, c.name); });
                }
            }
            // A new chain: MSVC nests each `else if` and stops at 128 blocks (C1061).
            if constexpr (std::is_same_v<T, cmd::EnableCommand>) {
                if (system_only() && check(c.object)) {
                    if (ObjectCommand* o = world_.find_command(world_.slot(c.object), c.name)) {
                        o->enabled = c.enabled;
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::DisableAllCommands>) {
                if (system_only() && check(c.object)) {
                    for (ObjectCommand& o : world_.commands(world_.slot(c.object))) {
                        o.enabled = false;
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::AddPassenger>) {
                if (system_only() && check(c.vehicle) && check(c.person) &&
                    world_.kind(world_.slot(c.person)) == ObjectKind::Person &&
                    world_.kind(world_.slot(c.vehicle)) == ObjectKind::Vehicle) {
                    Mover& p = world_.ensure_mover(c.person, default_params(ObjectKind::Person));
                    Mover* v = world_.mover(c.vehicle); // after ensure_mover: it may move movers
                    if (v && !p.vehicle && v->passengers.size() < v->max_passengers) {
                        const std::uint32_t vs = world_.slot(c.vehicle);
                        p.actions.clear();
                        v->passengers.push_back(p.id);
                        p.vehicle = c.vehicle;
                        p.speed = 0;
                        world_.set_flags(p.slot, world_.flags(p.slot) | kHidden | kInVehicle);
                        world_.set_position(p.slot, world_.position(vs));
                        events_.push_back(event::EnteredVehicle{p.id, c.vehicle});
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::RemovePassenger>) {
                if (system_only() && check(c.vehicle) && check(c.person)) {
                    Mover* v = world_.mover(c.vehicle);
                    Mover* p = world_.mover(c.person);
                    if (v && p && p->vehicle == c.vehicle && std::erase(v->passengers, c.person) > 0) {
                        p->vehicle = kNoObject;
                        world_.set_flags(p->slot, world_.flags(p->slot) & ~(kHidden | kInVehicle | kUnplaced));
                        events_.push_back(event::LeftVehicle{p->id, c.vehicle});
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::AddTransport>) {
                if (system_only() && check(c.vehicle) && check(c.person) &&
                    world_.kind(world_.slot(c.person)) == ObjectKind::Person &&
                    world_.kind(world_.slot(c.vehicle)) == ObjectKind::Vehicle) {
                    Mover& p = world_.ensure_mover(c.person, default_params(ObjectKind::Person));
                    Mover* v = world_.mover(c.vehicle);
                    if (v && !p.vehicle && v->transports.size() < v->max_transports) {
                        const std::uint32_t vs = world_.slot(c.vehicle);
                        p.actions.clear();
                        v->transports.push_back(p.id);
                        p.vehicle = c.vehicle;
                        p.speed = 0;
                        world_.set_flags(p.slot, world_.flags(p.slot) | kHidden | kInVehicle);
                        world_.set_position(p.slot, world_.position(vs));
                        events_.push_back(event::EnteredVehicle{p.id, c.vehicle});
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::RemoveTransport>) {
                if (system_only() && check(c.vehicle) && check(c.person)) {
                    Mover* v = world_.mover(c.vehicle);
                    Mover* p = world_.mover(c.person);
                    if (v && p && p->vehicle == c.vehicle && std::erase(v->transports, c.person) > 0) {
                        p->vehicle = kNoObject;
                        world_.set_flags(p->slot, world_.flags(p->slot) & ~(kHidden | kInVehicle | kUnplaced));
                        events_.push_back(event::LeftVehicle{p->id, c.vehicle});
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::SetMaxPassengers>) {
                if (system_only() && check(c.vehicle) &&
                    world_.kind(world_.slot(c.vehicle)) == ObjectKind::Vehicle) {
                    const std::uint32_t vs = world_.slot(c.vehicle);
                    Mover& v = world_.ensure_mover(c.vehicle, vehicle_params(world_.prototype(vs)));
                    v.max_passengers =
                        c.force ? c.max : std::max<std::uint32_t>(c.max, static_cast<std::uint32_t>(v.passengers.size()));
                }
            } else if constexpr (std::is_same_v<T, cmd::SetMaxTransports>) {
                if (system_only() && check(c.vehicle) &&
                    world_.kind(world_.slot(c.vehicle)) == ObjectKind::Vehicle) {
                    const std::uint32_t vs = world_.slot(c.vehicle);
                    Mover& v = world_.ensure_mover(c.vehicle, vehicle_params(world_.prototype(vs)));
                    v.max_transports =
                        c.force ? c.max : std::max<std::uint32_t>(c.max, static_cast<std::uint32_t>(v.transports.size()));
                }
            } else if constexpr (std::is_same_v<T, cmd::SetVehicleRole>) {
                if (system_only() && check(c.vehicle) &&
                    world_.kind(world_.slot(c.vehicle)) == ObjectKind::Vehicle) {
                    const std::uint32_t vs = world_.slot(c.vehicle);
                    const auto previous = vehicle_type(c.vehicle);
                    auto& vehicle = world_.ensure_mover(c.vehicle, vehicle_params(world_.prototype(vs)));
                    vehicle.role = c.type;
                    if (previous != c.type && (previous == model::vehicle_type::kGangsterGetaway ||
                                               c.type == model::vehicle_type::kGangsterGetaway)) {
                        vehicle.gave_up = false;
                        vehicle.bail_time = vehicle.chase_time = vehicle.stall_time = 0;
                    }
                    if (!is_dekon(c.vehicle)) decontamination_elapsed_.erase(c.vehicle);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetEnclosedPerson>) {
                if (system_only() && check(c.vehicle) && check(c.person) &&
                    world_.kind(world_.slot(c.vehicle)) == ObjectKind::Vehicle &&
                    world_.kind(world_.slot(c.person)) == ObjectKind::Person) {
                    const std::uint32_t vs = world_.slot(c.vehicle);
                    Mover& v = world_.ensure_mover(c.vehicle, vehicle_params(world_.prototype(vs)));
                    Mover* patient = world_.mover(c.person);
                    if (!patient || patient->vehicle || v.enclosed_person) return;
                    patient->vehicle = c.vehicle;
                    world_.set_position(patient->slot, world_.position(vs));
                    world_.set_flags(patient->slot, world_.flags(patient->slot) | kHidden | kInVehicle);
                    v.enclosed_person = c.person;
                    object_flags_[c.vehicle] = object_flags(c.vehicle) | 1u; // OF_PERSON_ENCLOSED
                }
            } else if constexpr (std::is_same_v<T, cmd::RemoveEnclosedPerson>) {
                if (system_only() && check(c.vehicle) &&
                    world_.kind(world_.slot(c.vehicle)) == ObjectKind::Vehicle) {
                    if (Mover* v = world_.mover(c.vehicle)) {
                        Mover* patient = world_.mover(v->enclosed_person);
                        if (patient && patient->vehicle == c.vehicle) {
                            patient->vehicle = kNoObject;
                            world_.set_flags(patient->slot, world_.flags(patient->slot) & ~(kHidden | kInVehicle));
                        }
                        v->enclosed_person = kNoObject;
                    }
                    object_flags_[c.vehicle] = object_flags(c.vehicle) & ~1u; // OF_PERSON_ENCLOSED
                }
            } else if constexpr (std::is_same_v<T, cmd::ChangePrototype>) {
                if (system_only() && check(c.object) && !c.prototype.empty()) {
                    ensure_prototype(c.prototype);
                    const std::uint32_t s = world_.slot(c.object);
                    world_.set_prototype(s, c.prototype);
                    world_.set_model(s, {});
                    adopt_prototype(c.object, c.prototype);
                    refresh_handling(c.object);
                    std::erase_if(dents_, [&](const VehicleDents& d) { return d.id == c.object; }); // another body
                    release_vehicle_body(c.object);
                    if (!scene_runs_.empty() || !scene_parts_.empty() || !scenes_done_.empty()) {
                        forget_scene_vehicle(c.object);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::ChangeModel>) {
                if (system_only() && check(c.object) && !c.model.empty()) {
                    world_.set_model(world_.slot(c.object), c.model);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetUserData>) {
                if (system_only() && check(c.object)) {
                    world_.set_user_data(world_.slot(c.object), c.value);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetOwner>) {
                if (system_only() && check(c.object)) {
                    const auto slot = world_.slot(c.object);
                    const auto previous = world_.owner(slot);
                    const bool was_public = (world_.flags(slot) & kPublicSelection) != 0;
                    if (was_public) {
                        world_.set_flags(slot, world_.flags(slot) & ~kPublicSelection);
                    }
                    world_.set_owner(slot, c.owner);
                    if (setup_.policy != ControlPolicy::Owner || (!was_public && previous == c.owner)) return;
                    if (was_public || setup_.control) {
                        // A transfer can revoke several players' rights, including a disconnected
                        // player's saved groups. Keep selections that the new owner still shares.
                        auto mask = world_.selection_mask(c.object);
                        for (auto bits = mask; bits; bits &= bits - 1) {
                            const PlayerId player{static_cast<std::uint32_t>(std::countr_zero(bits))};
                            if (!may_command(player, c.object)) mask &= ~World::player_mask(player);
                        }
                        world_.set_selection_mask(slot, mask);
                        for (auto& [seat, groups] : groups_) {
                            if (!may_command(PlayerId{seat}, c.object)) {
                                for (auto& group : groups) std::erase(group, c.object);
                            }
                        }
                    } else if (previous != kNoPlayer) {
                        set_selected(slot, previous, false);
                        if (auto it = groups_.find(previous.value); it != groups_.end()) {
                            for (auto& group : it->second)
                                std::erase(group, c.object);
                        }
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::SetResponse>) {
                if (check_mover(c.object)) {
                    Mover* mv = world_.mover(c.object);
                    mv->response = c.response;
                    mv->response_approached = false;
                    LightState& l = world_.edit_lights(c.object);
                    const std::uint16_t before = l.groups();
                    l.blue = c.response != Response::None;
                    l.switched(before, tick_);
                }
            } else if constexpr (std::is_same_v<T, cmd::Spawn>) {
                if (system_only()) {
                    World::ObjectSpec spec;
                    spec.kind = c.kind;
                    spec.name = c.name;
                    spec.prototype = c.prototype;
                    spec.position = c.position;
                    spec.rotation = rotation_z(c.heading);
                    spec.owner = c.owner;
                    spec.flags = kUpright;
                    if (c.unplaced) {
                        spec.flags |= kUnplaced;
                    }
                    ensure_prototype(c.prototype);
                    spec.commands = prototype_commands(c.prototype);
                    const bool is_mover = c.kind == ObjectKind::Vehicle || c.kind == ObjectKind::Person;
                    MoverParams p;
                    if (is_mover) {
                        p = c.kind == ObjectKind::Vehicle ? vehicle_params(c.prototype)
                                                          : default_params(c.kind);
                        if (c.kind == ObjectKind::Person && c.owner != kNoPlayer) {
                            p.mover_class = MoverClass::Squad;
                        }
                    }
                    assign_radii(spec, nullptr, is_mover ? &p : nullptr);
                    const ObjectId id = world_.create(spec);
                    if (id && spec.kind == ObjectKind::OpenHouse) initialize_house_doors(id);
                    apply_prototype_features(id);
                    if (is_mover) {
                        Mover& m = world_.ensure_mover(id, p);
                        m.heading = wrap_angle(c.heading);
                        if (c.kind == ObjectKind::Vehicle) {
                            init_unit(m, c.prototype);
                        } else {
                            add_person(id, c.prototype, nullptr, c.owner != kNoPlayer);
                        }
                    }
                    if (id && !is_mover && !grid_.empty()) {
                        const auto shapes = setup_.collision.find(lower_ascii(c.prototype));
                        if (shapes != setup_.collision.end()) {
                            wait_for_routes();
                            add_walk_shapes(id, shapes->second);
                        }
                    }
                    fire_.add_object(world_, id);
                    created_.push_back(id); // objects too: BFERF's triage tags are drawn
                    events_.push_back(event::Spawned{id});
                }
            } else if constexpr (std::is_same_v<T, cmd::Remove>) {
                if (system_only() && check(c.object)) {
                    remove_object(c.object);
                }
            } else if constexpr (std::is_same_v<T, cmd::Ignite>) {
                if (system_only()) {
                    fire_.ignite(world_, c.object, c.fire, c.heat, fire_events_);
                }
            } else if constexpr (std::is_same_v<T, cmd::StopBurning>) {
                if (system_only()) {
                    fire_.stop_burning(c.object, c.fire, fire_events_);
                }
            } else if constexpr (std::is_same_v<T, cmd::ExtinguishAll>) {
                if (system_only()) {
                    fire_.extinguish_all(fire_events_);
                }
            } else if constexpr (std::is_same_v<T, cmd::Extinguish>) {
                if (system_only()) {
                    const std::uint32_t bs = c.by ? world_.slot(c.by) : World::kNoSlot;
                    const Vec3 by_pos = bs != World::kNoSlot ? world_.position(bs) : Vec3{};
                    fire_.extinguish(c.object, c.fire, c.agent, c.amount,
                                     bs != World::kNoSlot ? &by_pos : nullptr, c.by, fire_events_);
                }
            } else if constexpr (std::is_same_v<T, cmd::Explode>) {
                if (system_only() && check(c.object)) {
                    fire_.explode(world_, c.object, c.force, fire_events_);
                }
            } else if constexpr (std::is_same_v<T, cmd::ExplodeAt>) {
                if (system_only()) {
                    fire_.explode_at(c.position, c.force > 0 ? c.force : fire_.params().explosion_default_force,
                                     c.radius, kNoObject, fire_events_);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetFireValue>) {
                if (system_only() && !fire_.set_value(world_, c.object, c.fire, c.what, c.value, fire_events_)) {
                    reject("no such fire or value");
                }
            } else if constexpr (std::is_same_v<T, cmd::SetWind>) {
                if (system_only()) {
                    // The weather's wind is the fire's: one wind, set at once.
                    const float len = std::sqrt(c.direction.x * c.direction.x + c.direction.y * c.direction.y);
                    const float speed = std::isfinite(c.speed) ? std::max(0.0f, c.speed) : 0.0f;
                    if (len > 1e-6f && std::isfinite(len)) {
                        weather_.set_wind_now(c.direction.x / len * speed, c.direction.y / len * speed);
                    } else {
                        weather_.set_wind_now(speed, 0.0f);
                    }
                    sync_wind();
                }
            } else if constexpr (std::is_same_v<T, cmd::SetFireParam>) {
                if (system_only() && !fire_.set_param(c.name, c.value)) {
                    reject("no fire parameter named '" + c.name + "'");
                }
            } else if constexpr (std::is_same_v<T, cmd::SetRule>) {
                if (system_only() && !set_rule(c.name, c.value)) {
                    reject("no rule named '" + c.name + "' or a bad value");
                }
            } else if constexpr (std::is_same_v<T, cmd::ExtinguishAction>) {
                if (check_mover(c.object)) {
                    Action a = action(Action::Type::Extinguish);
                    a.other = c.target;
                    a.fire = c.fire;
                    a.target = c.point;
                    a.value = std::max(0.0f, c.rate);
                    a.agent = static_cast<std::uint8_t>(c.agent);
                    a.mode = static_cast<std::uint8_t>(c.mode);
                    a.plain_order = c.plain_order;
                    push_action(c.object, a, c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::ReceivePersonEnergy>) {
                if (system_only() && check(c.person)) {
                    fire_.receive_person_energy(c.person, c.is_water, c.amount, fire_events_);
                }
            } else if constexpr (std::is_same_v<T, cmd::FlyTo>) {
                if (check_mover(c.object)) {
                    Action a = action(Action::Type::Fly);
                    a.target = c.target;
                    a.land = c.land;
                    a.value = c.heading;
                    push_action(c.object, a, c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::EnterHouse>) {
                if (check_mover(c.person)) {
                    const std::uint32_t hs = world_.slot(c.house);
                    if (world_.kind(world_.slot(c.person)) != ObjectKind::Person || hs == World::kNoSlot ||
                        (world_.kind(hs) != ObjectKind::House && world_.kind(hs) != ObjectKind::OpenHouse)) {
                        reject("a person enters a house");
                    } else {
                        Action a = action(Action::Type::EnterHouse);
                        a.other = c.house;
                        push_action(c.person, a, c.insert);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::LeaveHouse>) {
                if (check_mover(c.person)) {
                    Action a = action(Action::Type::LeaveHouse);
                    a.other = c.house;
                    push_action(c.person, a, c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::PutInVehicle>) {
                if (check_mover(c.object)) {
                    const std::uint32_t vs = world_.slot(c.vehicle);
                    if (vs == World::kNoSlot || world_.kind(vs) != ObjectKind::Vehicle) {
                        reject("a person is put into a vehicle");
                    } else {
                        Action a = action(Action::Type::PutInVehicle);
                        a.other = c.vehicle;
                        a.subject = c.person;
                        push_action(c.object, a, c.insert);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::ReturnToBase>) {
                if (check_mover(c.object)) {
                    push_action(c.object, action(Action::Type::ReturnToBase), c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::DeleteOwner>) {
                // Any object has an action list in the original (doors, barriers, props).
                if (check(c.object)) {
                    world_.ensure_mover(c.object, default_params(world_.kind(world_.slot(c.object))));
                    Action a = action(Action::Type::DeleteOwner);
                    if (std::isfinite(c.delay) && c.delay >= 0) {
                        a.mode = 1;
                        a.value = c.delay;
                    }
                    push_action(c.object, a, c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetLight>) {
                if (!check(c.object)) return;
                const bool player_switch = c.kind == LightKind::Blue && c.value <= 1 &&
                                           world_.kind(world_.slot(c.object)) == ObjectKind::Vehicle;
                if (player_switch || system_only()) {
                    LightState& l = world_.edit_lights(c.object);
                    const std::uint16_t before = l.groups();
                    // Blue lights on mean the vehicle is responding (emergency driving);
                    // off, normal driving. A siren (LightsAndSiren) stays as it is.
                    if (c.kind == LightKind::Blue && c.value <= 1) {
                        if (Mover* mv = world_.mover(c.object)) {
                            const Response active =
                                setup_.blue_lights_full_response ? Response::LightsAndSiren : Response::Lights;
                            if (c.value != 0 &&
                                (mv->response == Response::None ||
                                 (setup_.blue_lights_full_response && mv->response == Response::Lights))) {
                                mv->response = active;
                                mv->response_approached = false;
                            } else if (c.value == 0) {
                                if (mv->response != Response::None) {
                                    world_.events().raise({"ResponseInterrupted", c.object, {}, 0, 0, 0.0f, {}, 0});
                                }
                                mv->response = Response::None;
                                mv->response_approached = false;
                            }
                        }
                    }
                    const bool two_state = c.kind != LightKind::Blinker && c.kind != LightKind::TrafficLight;
                    if (c.value > (two_state ? 1u : 3u)) {
                        reject("bad light value");
                    } else {
                        switch (c.kind) {
                        case LightKind::Blue: l.blue = c.value != 0; break;
                        case LightKind::Head: l.head = c.value != 0; break;
                        case LightKind::Brake: l.brake = c.value != 0; break;
                        case LightKind::Special: {
                            l.special = c.value != 0;
                            // The game's searchlight commands switch a helicopter's special
                            // lights and ask IsSearchlightOn (**likely** one and the same).
                            const Mover* flyer = world_.mover(c.object);
                            if (flyer && flyer->params.mover_class == MoverClass::Airplane) {
                                l.searchlight = l.special;
                            }
                            break;
                        }
                        case LightKind::Blinker: l.blinker = static_cast<std::uint8_t>(c.value); break;
                        case LightKind::TrafficLight: l.traffic = static_cast<std::uint8_t>(c.value); break;
                        case LightKind::Work: l.work = c.value != 0; break;
                        case LightKind::Searchlight: l.searchlight = c.value != 0; break;
                        }
                        l.switched(before, tick_);
                        if (l.groups() != before) {
                            world_.events().raise(
                                {"LightChanged", c.object, {}, static_cast<std::int32_t>(c.kind), 0, 0.0f, {}, 0});
                        }
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::SetLightEnabled>) {
                if (system_only() && check(c.object)) {
                    LightState& l = world_.edit_lights(c.object);
                    const auto it = std::lower_bound(l.disabled.begin(), l.disabled.end(), c.light);
                    const bool off = it != l.disabled.end() && *it == c.light;
                    if (!c.enabled && !off) {
                        if (l.disabled.size() >= kMaxDisabledLights) {
                            reject("too many lights switched off");
                        } else {
                            l.disabled.insert(it, c.light);
                        }
                    } else if (c.enabled && off) {
                        l.disabled.erase(it);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::SetLightGroup>) {
                if (system_only() && check(c.object)) {
                    if (c.group.size() > model::kMaxLightName || (c.group.empty() && c.on)) {
                        reject("bad light group name");
                    } else if (!set_light_group(world_.edit_lights(c.object), c.group, c.on)) {
                        reject("too many light groups on");
                    } else {
                        world_.events().raise({"LightChanged", c.object, {}, -1, c.on ? 1 : 0, 0.0f, c.group, 0});
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::SetBeacon>) {
                if (system_only() && check(c.object)) {
                    if (c.beacon.size() > model::kMaxLightName) {
                        reject("bad beacon name");
                    } else if (!set_beacon(world_.edit_lights(c.object), c, static_cast<double>(tick_) * dt_)) {
                        reject("too many beacons set");
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::SetLightSync>) {
                if (system_only() && check(c.object)) {
                    world_.edit_lights(c.object).sync = c.sync ? 2 : 1;
                }
            } else if constexpr (std::is_same_v<T, cmd::LightOnAction>) {
                if (system_only() && check(c.object)) {
                    world_.ensure_mover(c.object, default_params(world_.kind(world_.slot(c.object))));
                    Action a = action(Action::Type::LightOn);
                    a.value = c.on ? 1.0f : 0.0f;
                    push_action(c.object, a, c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::SwitchAnim>) {
                if (check(c.object)) {
                    world_.ensure_mover(c.object, default_params(world_.kind(world_.slot(c.object))));
                    Action a = action(Action::Type::SwitchAnim);
                    a.path = animation_index(c.animation);
                    if (std::isfinite(c.duration) && c.duration >= 0) {
                        a.value = c.duration;
                        if (a.value == 0 && world_.kind(world_.slot(c.object)) == ObjectKind::Person) {
                            const auto& lengths = setup_.person_actions.clip_seconds;
                            if (const auto it = lengths.find(lower_ascii(c.animation)); it != lengths.end())
                                a.value = it->second;
                        }
                        a.mode = a.value > 0 ? 1 : 2; // temporary override or no known timeline
                    }
                    push_action(c.object, a, c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetObjectAnimation>) {
                if (check(c.object)) {
                    AnimState& st = world_.edit_anim_state(c.object);
                    Mover* m = world_.mover(c.object);
                    if (m) m->rotor_animation = false;
                    if (c.op == cmd::AnimOp::SetTime) {
                        if (std::isfinite(c.time) && !st.animation.empty()) {
                            st.started = time();
                            st.time = std::max(0.0f, c.time);
                            st.has_time = true;
                            st.playing = c.flag;
                        }
                    } else {
                        st.started = time();
                        st.animation = c.op == cmd::AnimOp::Play ? c.animation : std::string{};
                        st.time = 0;
                        st.has_time = false;
                        st.playing = true;
                        if (m) {
                            m->animation = animation_index(st.animation);
                            ++m->anim_serial;
                        }
                    }
                }
            }
            if constexpr (std::is_same_v<T, cmd::SetChildEnabled>) {
                if (check(c.object)) {
                    const model::UnitPrototype* u = unit(c.object);
                    const std::string key = lower_ascii(c.child);
                    const model::UnitChild* matched = nullptr;
                    if (u) {
                        for (const model::UnitChild& ch : u->children) {
                            if (lower_ascii(ch.name) == key) {
                                matched = &ch;
                                break;
                            }
                        }
                    }
                    if (matched) {
                        auto& anim = world_.edit_anim_state(c.object);
                        anim.children[key] = c.enabled;
                        const std::uint32_t slot = world_.slot(c.object);
                        if (slot != World::kNoSlot && !matched->commands.empty()) {
                            auto& cmds = world_.commands(slot);
                            if (c.enabled) {
                                for (const std::string& name : matched->commands) {
                                    const bool has = std::any_of(cmds.begin(), cmds.end(), [&](const ObjectCommand& oc) {
                                        return lower_ascii(oc.name) == lower_ascii(name);
                                    });
                                    if (!has) {
                                        cmds.push_back({name, true, true});
                                    }
                                }
                            } else {
                                auto kept_elsewhere = [&](const std::string& name) {
                                    const std::string lo = lower_ascii(name);
                                    for (const std::string& rc : u->commands) {
                                        if (lower_ascii(rc) == lo) {
                                            return true;
                                        }
                                    }
                                    for (const model::UnitChild& other : u->children) {
                                        if (&other == matched || other.name.empty() || !child_active(c.object, other.name)) {
                                            continue;
                                        }
                                        for (const std::string& oc : other.commands) {
                                            if (lower_ascii(oc) == lo) {
                                                return true;
                                            }
                                        }
                                    }
                                    return false;
                                };
                                for (const std::string& name : matched->commands) {
                                    if (kept_elsewhere(name)) {
                                        continue;
                                    }
                                    const std::string lo = lower_ascii(name);
                                    std::erase_if(cmds, [&](const ObjectCommand& oc) {
                                        return oc.from_child && lower_ascii(oc.name) == lo;
                                    });
                                }
                            }
                        }
                        if (!c.enabled) {
                            const std::string prefix = key + "/";
                            std::erase_if(anim.doors, [&](const auto& kv) {
                                return kv.first == key || kv.first.starts_with(prefix);
                            });
                            if (!matched->siren.empty() && siren_sound(c.object).empty()) {
                                const std::string siren_lo = lower_ascii(matched->siren);
                                std::erase_if(sounds_, [&](const ScriptSound& s) {
                                    return s.object == c.object && lower_ascii(s.path) == siren_lo;
                                });
                            }
                        }
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::PlayDoorAnimation>) {
                if (!check(c.object)) return;
                const model::UnitPrototype* u = unit(c.object);
                const std::string key = lower_ascii(c.door);
                bool known = key.empty();
                if (u && key.rfind("type:", 0) == 0) {
                    const int use = std::atoi(key.c_str() + 5);
                    known = std::any_of(u->doors.begin(), u->doors.end(), [&](const model::UnitDoor& d) {
                        return static_cast<int>(d.use) == use && child_active(c.object, d.attachment);
                    });
                } else if (u && !key.empty()) {
                    known = std::ranges::find(u->animations, key) != u->animations.end() ||
                            std::any_of(u->doors.begin(), u->doors.end(), [&](const model::UnitDoor& d) {
                                return lower_ascii(d.name) == key && child_active(c.object, d.attachment);
                            }) ||
                            std::any_of(u->children.begin(), u->children.end(), [&](const model::UnitChild& ch) {
                                return lower_ascii(ch.name) == key && child_active(c.object, ch.name);
                            });
                }
                if (known && std::isfinite(c.duration)) {
                    auto& doors = world_.edit_anim_state(c.object).doors;
                    const auto motion = std::make_pair(c.object, key);
                    float pose = c.open ? 0.0f : 1.0f;
                    if (const auto it = doors.find(key); it != doors.end()) {
                        const auto& old = it->second;
                        const float t = old.duration > 0
                            ? std::clamp(static_cast<float>(time() - old.started) / old.duration, 0.0f, 1.0f)
                            : 1.0f;
                        pose = std::lerp(old.start_pose, old.open ? 1.0f : 0.0f, t);
                        if (moving_doors_.contains(motion)) {
                            if (old.open == c.open) return;
                            world_.events().raise({"AnimationInterrupted", c.object, old.person,
                                                   old.open ? 1 : 0, 0, pose, key, 0});
                        }
                    }
                    const float remaining = c.open ? 1.0f - pose : pose;
                    const float duration = std::max(0.0f, c.duration) * remaining;
                    doors[key] = DoorAnimation{c.open, duration, time(), c.person, pose};
                    moving_doors_[motion] = time() + duration;
                }
            } else if constexpr (std::is_same_v<T, cmd::PlaceInRightHand>) {
                if (check(c.person) && world_.kind(world_.slot(c.person)) == ObjectKind::Person) {
                    Mover& m = world_.ensure_mover(c.person, default_params(ObjectKind::Person));
                    m.hand_model = animation_index(c.model);
                }
            }
        });
}

// --- Actions --------------------------------------------------------------------

void Simulation::finish_action(Mover& m, bool success) {
    if (m.actions.empty()) return;
    const Action& a = m.actions.front();
    // Mission scripts can keep a successful action, and a queued command can edit its own list.
    // Wait until it is safe for those scripts to spawn or remove movers.
    if (success && (mission_running() || (a.type == Action::Type::ExecuteCommand && command_handler_))) {
        action_completions_.emplace_back(m.id, a.serial);
        return;
    }
    if (!success) queue_action_call(MissionCall::Kind::AbortAction, m, a);
    remove_finished_action(m, 0, success);
}

void Simulation::remove_finished_action(Mover& m, std::size_t index, bool success) {
    const Action& done = m.actions[index];
    if (success && done.custom) done.custom->finished = true;
    if (success && freeplay_.car_theft && freeplay_.car_theft->boarding == done.serial)
        freeplay_.car_theft->boarding = 0;
    if (freeplay_.pickpocket && freeplay_.pickpocket->action == done.serial) {
        if (success) freeplay_.pickpocket->action = 0;
        else freeplay_.pickpocket.reset();
    }
    if (freeplay_.water && freeplay_.water->approach == done.serial) {
        if (success) freeplay_.water->approach = 0;
        else freeplay_.water.reset();
    }
    if (freeplay_.track) {
        if (freeplay_.track->approach == done.serial) {
            if (success) freeplay_.track->approach = 0;
            else freeplay_.track.reset();
        }
    }
    if (success && done.type == Action::Type::Order && static_cast<OrderKind>(done.mode) == OrderKind::Negotiate) {
        if (freeplay_.track) negotiate_track_rescue(done.other);
        negotiate_hostages(done.other);
        negotiate_window_rescue(done.other);
    }
    if (success && done.type == Action::Type::Order && done.rounds > 0 &&
        (static_cast<OrderKind>(done.mode) == OrderKind::Use ||
         static_cast<OrderKind>(done.mode) == OrderKind::Repair)) {
        if (auto* crossing = failed_crossing(done.other); crossing && crossing->event == done.rounds) {
            crossing->repaired = true;
        } else if (const auto lamp = freeplay_.failed_traffic_lights.find(done.other);
                   lamp != freeplay_.failed_traffic_lights.end() && lamp->second == done.rounds) {
            // A second worker finishing late cannot repair a new failure at the same lamp.
            repair_traffic_light(done.other);
        } else if (const auto& fault = freeplay_.electrical;
                   fault && fault->box == done.other && fault->event == done.rounds) {
            disarm_electrical_box();
        }
    }
    // Only commit departures once post-action callbacks have accepted completion.
    if (success && done.type == Action::Type::DeleteOwner) {
        doomed_.push_back(m.id);
    } else if (success && done.type == Action::Type::ReturnToBase) {
        for (const ObjectId patient : m.transports) {
            rescue_patient(patient);
        }
        if (m.stretcher_patient) rescue_patient(m.stretcher_patient);
        for (const ObjectId load : m.carried_objects) {
            if (auto it = freeplay_.breakdowns.find(load); it != freeplay_.breakdowns.end()) {
                it->second.recovered = true;
            }
            // Campaign scripts count the wreck leaving via OnMissionLeft.
            if (freeplay_.wrecks.contains(load) || mission_running() ||
                (vehicle_type(m.id) == model::vehicle_type::kBoatTrailer &&
                 vehicle_type(load) == model::vehicle_type::kRescueBoat)) {
                doomed_.push_back(load);
            }
        }
        doomed_.push_back(m.id);
    } else if (success && done.type == Action::Type::FollowPath && done.path < paths_.size()) {
        const auto& path = paths_[done.path];
        m.traffic_arrived = m.traffic && m.actions.size() == 1 && world_.owner(m.slot) == kNoPlayer;
        // An event route takes the getaway and its occupants off the map together.
        const bool escaped = std::ranges::any_of(freeplay_.getaways, [&](const auto& entry) {
            const auto& scene = entry.second;
            if (scene.captured || scene.route != done.serial) return false;
            if (scene.on_foot) return scene.driver == m.id;
            return scene.car == m.id && std::ranges::find(m.passengers, scene.driver) != m.passengers.end();
        });
        bool left_on_foot = false;
        for (auto* scene : {&freeplay_.bank_scene, &freeplay_.hostage_scene}) {
            if (*scene && (*scene)->suspect == m.id && (*scene)->escape_route == done.serial) {
                (*scene)->escaped = true;
                left_on_foot = true;
            }
        }
        if (escaped || left_on_foot || path.on_finish_delete_object) doomed_.push_back(m.id);
        if (mission_running()) {
            MissionCall call;
            call.kind = MissionCall::Kind::PathFinished;
            call.name = path.name;
            call.object = m.id;
            queue_mission_call(std::move(call));
        }
    }
    if (!success && done.type == Action::Type::FollowPath && m.traffic && m.actions.size() == 1 &&
        world_.owner(m.slot) == kNoPlayer) {
        m.traffic_failed = true;
    }
    events_.push_back(event::ActionFinished{
        m.id, done.type, success,
        static_cast<std::uint8_t>(done.type == Action::Type::Order ? done.mode + 1 : 0), done.other});
    m.actions.erase(m.actions.begin() + static_cast<std::ptrdiff_t>(index));
    if (index != 0) return; // the script inserted a different front
    reset_route(m);
    if (!m.actions.empty()) {
        m.actions.front().started = false;
        m.actions.front().pre_checked = false;
    } else if (m.sustained) {
        resume_sustained(m); // the walk is over: what it kept goes on from here
    }
}

void Simulation::dispatch_action_completions() {
    // Every script boundary invalidates references. Even a replacement with an identical
    // action must not inherit the decision for its predecessor.
    for (std::size_t i = 0; i < action_completions_.size(); ++i) {
        const auto [id, serial] = action_completions_[i];
        Mover* m = world_.mover(id);
        if (!m) continue;
        const auto find = [&] { return std::ranges::find(m->actions, serial, &Action::serial); };
        const auto current = find();
        if (current == m->actions.end()) continue;
        bool released_witness = false;
        if (current->type == Action::Type::ExecuteCommand && command_handler_) {
            const auto* person = persons_.find(id);
            const bool hostage = person && person->role == PersonRole::Civilian &&
                                 person->behaviour == kBehaviourCivilianHostage;
            const Action& a = *current;
            const ScriptCommandCall call{id, a.command, a.other, a.fire, a.target, a.has_pos, a.child_id,
                                         a.check_target, {static_cast<cmd::MapTarget::Kind>(a.mode), a.path}};
            executing_command_ = id;
            command_serial_ = action_serial_;
            const PlayerId previous_player = std::exchange(script_player_, a.script_player);
            command_handler_(call);
            if (hostage) {
                const auto* after = persons_.find(id);
                released_witness = after && after->behaviour == 0;
            }
            script_player_ = previous_player;
            executing_command_ = kNoObject;
            world_.events().raise({"CommandExecuted", id, call.target, call.child_id, 0, 0.0f,
                                   call.command, 0});
            dispatch_mission_calls(); // aborts from a nested NewList precede the command's post
        }
        const auto boundary = std::exchange(deferred_list_, 0);
        m = world_.mover(id);
        if (!m) continue;
        bool keep = false;
        if (mission_running()) {
            const auto it = find();
            if (it != m->actions.end()) {
                keep = call_mission(action_call(MissionCall::Kind::PostAction, *m, *it)) == 1;
                m = world_.mover(id);
                if (!m) continue;
            }
        }
        const auto done = find();
        if (done != m->actions.end()) {
            if (keep && !boundary) {
                done->started = false;
                done->pre_checked = false;
                if (done == m->actions.begin()) reset_route(*m);
            } else {
                remove_finished_action(*m, static_cast<std::size_t>(done - m->actions.begin()), true);
            }
        }
        if (boundary) {
            auto& q = m->actions;
            auto first = std::ranges::find(q, boundary, &Action::serial);
            if (first != q.end()) {
                // A released hostage's command may queue an unchecked command on itself (to resume
                // walking) right before a new list of only animations and pauses. That command then
                // runs after the list: the person finishes talking before walking away.
                if (released_witness && first != q.begin() && first->type == Action::Type::SwitchAnim) {
                    const auto prev = first - 1;
                    if (prev->serial > command_serial_ && prev->type == Action::Type::ExecuteCommand &&
                        prev->other == id && !prev->check_target &&
                        std::all_of(first, q.end(), [](const Action& a) {
                            return a.type == Action::Type::SwitchAnim || a.type == Action::Type::Wait;
                        })) {
                        std::rotate(prev, first, q.end());
                        first = prev;
                    }
                }
                q.erase(q.begin(), first);
                reset_route(*m);
            }
        }
    }
    action_completions_.clear();
}

void Simulation::initialize_house_doors(ObjectId house) {
    const auto* u = unit(house);
    if (!u) return;
    const auto* entrance = u->entrance_door();
    if (entrance && (object_flags(house) & kEntranceLocked)) {
        set_house_door(house, entrance->id, false, true);
    }
    for (const auto& leaf : u->doors) {
        if (!leaf.initially_locked || leaf.entrance || !leaf.attachment.empty()) continue;
        if (entrance && leaf.group && leaf.group == entrance->group) continue;
        set_house_door(house, leaf.id, false, true);
    }
}

void Simulation::set_house_door(ObjectId house, int child, bool open, bool locked) {
    const auto* u = unit(house);
    const auto* door = u ? u->house_door(child) : nullptr;
    if (!door) return;
    const auto* entrance = u->entrance_door();
    if (entrance && (entrance == door || (door->group && door->group == entrance->group))) {
        const auto flags = object_flags(house);
        object_flags_[house] = locked ? flags | kEntranceLocked : flags & ~kEntranceLocked;
    }
    auto& doors = world_.edit_house_state(house).doors;
    for (const auto& leaf : u->doors) {
        if (&leaf == door || (door->group && leaf.group == door->group && leaf.attachment.empty())) {
            auto& state = doors[leaf.id];
            if (state.first != open) {
                auto& motion = world_.edit_anim_state(house).doors["house:" + std::to_string(leaf.id)];
                const float t = motion.duration > 0
                    ? std::clamp(static_cast<float>(time() - motion.started) / motion.duration, 0.f, 1.f)
                    : 1.f;
                const float pose = std::lerp(motion.start_pose, motion.open ? 1.f : 0.f, t);
                motion = DoorAnimation{open, 0.25f, time(), {}, pose};
            }
            state = {open, locked};
        }
    }
}

void Simulation::set_cutaway(ObjectId house, bool open, bool operate_entrance) {
    const auto slot = world_.slot(house);
    if (slot == World::kNoSlot || world_.kind(slot) != ObjectKind::OpenHouse) return;
    const auto flags = world_.flags(slot);
    const auto& state = world_.house_state(house);
    if (((flags & kRoofOff) != 0) == open || (!open && state.ceiling_hidden)) return;
    world_.set_flags(slot, open ? flags | kRoofOff : flags & ~kRoofOff);
    const auto* u = unit(house);
    if (const auto* d = u ? u->entrance_door() : nullptr; operate_entrance && d) {
        const auto it = state.doors.find(d->id);
        if (it == state.doors.end() || !it->second.second) set_house_door(house, d->id, open, false);
    }
}

bool Simulation::reveals_house(const Mover& m) const {
    const auto* p = persons_.find(m.id);
    return !m.vehicle && p && p->role == PersonRole::Squad && !p->injured && !p->dead;
}

void Simulation::update_roofs() {
    // Reconcile on membership changes. Reapplying every tick would undo a script's
    // explicit close or a release that deliberately leaves the interior visible.
    std::vector<ObjectId> occupied, scouted;
    for (Mover& m : world_.movers()) {
        // Track the current actions so removal, injury and cancellation also release the view.
        if (!m.actions.empty()) {
            const auto& a = m.actions.front();
            if (a.type == Action::Type::Order && a.mode == static_cast<std::uint8_t>(OrderKind::ScoutHouse) &&
                a.phase == 4 && std::ranges::find(scouted, a.other) == scouted.end())
                scouted.push_back(a.other);
        }
        if (!m.house) continue;
        if (!world_.exists(m.house)) {
            m.house = kNoObject;
            world_.set_flags(m.slot, world_.flags(m.slot) & ~kInHouse);
        } else if (reveals_house(m) && std::ranges::find(occupied, m.house) == occupied.end()) {
            occupied.push_back(m.house);
            if (std::ranges::find(occupied_houses_, m.house) == occupied_houses_.end())
                set_cutaway(m.house, true, true);
        }
    }
    for (ObjectId house : occupied_houses_) {
        if (std::ranges::find(occupied, house) == occupied.end()) set_cutaway(house, false, true);
    }
    // Releases a script asked not to close at once (ShowCeiling(true, ..., false)).
    for (const auto& [house, operate_entrance] : closing_houses_) {
        if (std::ranges::find(occupied, house) == occupied.end()) set_cutaway(house, false, operate_entrance);
    }
    closing_houses_.clear();
    for (ObjectId house : scouted_houses_) {
        if (std::ranges::find(scouted, house) == scouted.end() &&
            std::ranges::find(occupied, house) == occupied.end()) set_cutaway(house, false, false);
    }
    for (ObjectId house : scouted) set_cutaway(house, true, false);
    scouted_houses_.swap(scouted);
    occupied_houses_.swap(occupied);
}

bool Simulation::in_building(ObjectId building, Vec3 point, bool picked) const {
    const std::uint32_t slot = world_.slot(building);
    const bool known = std::ranges::any_of(building_footprints_,
                                           [&](const Footprint& f) { return f.id == building; });
    return slot != World::kNoSlot && (known ? range_distance_sq(slot, point) <= 0.0f : picked);
}

ObjectId Simulation::open_house_at(Vec3 point) const {
    for (const Footprint& f : building_footprints_) {
        const std::uint32_t slot = world_.slot(f.id);
        if (slot != World::kNoSlot && world_.kind(slot) == ObjectKind::OpenHouse && in_building(f.id, point, false)) {
            return f.id;
        }
    }
    return kNoObject;
}

float Simulation::range_distance_sq(std::uint32_t slot, Vec3 from) const {
    const ObjectKind kind = world_.kind(slot);
    if (kind == ObjectKind::House || kind == ObjectKind::OpenHouse) {
        const ObjectId id = world_.id(slot);
        for (const Footprint& f : building_footprints_) {
            if (f.id != id) {
                continue;
            }
            const float dx = from.x - f.x, dy = from.y - f.y;
            const float c = std::cos(f.heading), s = std::sin(f.heading);
            const float along = std::max(0.0f, std::abs(dx * c + dy * s) - f.half_length);
            const float across = std::max(0.0f, std::abs(dy * c - dx * s) - f.half_width);
            return along * along + across * across;
        }
    }
    return distance_sq_xy(from, world_.position(slot));
}

void Simulation::place(Mover& m, Vec3 position) {
    world_.set_position(m.slot, position);
}

// --- Units ------------------------------------------------------------------------

const model::UnitPrototype* Simulation::unit(ObjectId id) const {
    const std::uint32_t s = world_.slot(id);
    if (s == World::kNoSlot || setup_.units.empty()) {
        return nullptr;
    }
    const auto it = find_prototype(setup_.units, world_.prototype(s));
    return it != setup_.units.end() ? &it->second : nullptr;
}

void Simulation::ensure_prototype(const std::string& prototype) {
    if (!setup_.load_prototype || prototype.empty()) {
        return;
    }
    std::string key = lower_ascii(prototype);
    if (!requested_prototypes_.insert(key).second) {
        return;
    }
    const bool known_unit = setup_.units.contains(key);
    model::PrototypeData data = setup_.load_prototype(prototype);
    if (data.fire) {
        fire_.add_prototype(key, std::move(*data.fire));
    }
    if (data.size) {
        setup_.vehicle_sizes.emplace(key, *data.size);
    }
    if (!data.airframe.empty()) setup_.collision.try_emplace(key, std::move(data.airframe));
    if (data.unit && !known_unit) {
        setup_.units.emplace(std::move(key), std::move(*data.unit));
    }
}

std::vector<std::string> Simulation::prototype_commands(const std::string& prototype) const {
    const auto it = setup_.units.find(lower_ascii(prototype));
    return it != setup_.units.end() ? it->second.commands : std::vector<std::string>{};
}

// Register equipment placed as scenery and grant commands from active attachments.
void Simulation::apply_prototype_features(ObjectId id) {
    const model::UnitPrototype* u = unit(id);
    const std::uint32_t slot = world_.slot(id);
    if (!u || slot == World::kNoSlot) return;
    if (u->jumppad && world_.kind(slot) == ObjectKind::Object) ensure_jumppad(id);
    for (const model::UnitChild& child : u->children) {
        if (child.name.empty() || !child_active(id, child.name)) {
            continue;
        }
        for (const std::string& name : child.commands) {
            if (!name.empty() && !world_.find_command(slot, name)) {
                world_.commands(slot).push_back({name, true, true});
            }
        }
    }
}

// The new prototype's commands replace all the old ones, assigned ones too (KH re-adds the one
// it wants to keep), and a person takes its role: volunteers become crew, a crew member the
// machinist. A prototype nothing is known about leaves both as they are.
void Simulation::adopt_prototype(ObjectId id, const std::string& prototype) {
    const auto it = setup_.units.find(lower_ascii(prototype));
    if (it == setup_.units.end() || !it->second.jumppad) {
        if (const auto* pad = jumppad(id); pad && pad->state == JumpPad::State::Deinstalling) {
            apply(CommandMessage{kSystemPlayer, cmd::SetObjectAnimation{id, cmd::AnimOp::Stop, {}}});
        }
        std::erase_if(jumppads_, [id](const JumpPad& pad) { return pad.object == id; });
    }
    if (it == setup_.units.end()) return;
    std::vector<ObjectCommand>& commands = world_.commands(world_.slot(id));
    commands.clear();
    for (const std::string& name : it->second.commands) {
        const bool known = std::any_of(commands.begin(), commands.end(),
                                       [&](const ObjectCommand& c) { return same_command_name(c.name, name); });
        if (!name.empty() && !known) {
            commands.push_back({name, true});
        }
    }
    apply_prototype_features(id);
    if (it->second.person) {
        persons_.change_prototype(id, *it->second.person);
    }
    if (Mover* m = world_.mover(id)) {
        m->collides = it->second.collision;
    }
}

void Simulation::init_unit(Mover& m, const std::string& prototype) {
    m.max_passengers = 4;
    m.max_transports = 0;
    m.collides = true;
    const auto it = setup_.units.find(lower_ascii(prototype));
    if (it == setup_.units.end()) {
        return;
    }
    const model::UnitPrototype& u = it->second;
    m.collides = u.collision;
    if (u.passengers >= 0) {
        m.max_passengers = static_cast<std::uint32_t>(u.passengers);
    }
    if (u.transports >= 0) {
        m.max_transports = static_cast<std::uint32_t>(u.transports);
    }
    // Cache the spelling used by this aircraft so each descent step can
    // look up the shapes without allocating a lower-case prototype path.
    if (u.flying() && prototype != it->first && !setup_.collision.contains(prototype)) {
        const auto shapes = setup_.collision.find(it->first);
        if (shapes != setup_.collision.end()) setup_.collision.emplace(prototype, shapes->second);
    }
    // Watercraft, like aircraft, must bypass parking and land vehicle planning.
    if (u.flying() || u.mover_class == MoverClass::Boat || u.mover_class == MoverClass::Ship) {
        m.params.mover_class = u.mover_class;
    }
}

bool Simulation::jumppad_clear(Vec3 pos, const Mat3& rotation, ObjectId ignore, ObjectId installer) {
    for (const auto& shape : setup_.jump_pad.shapes) {
        const auto pad = obstacle_of(shape, pos, rotation, {});
        const auto hits = [&](const Obstacle& box) {
            return box.z_min < pad.z_max && pad.z_min < box.z_max && overlaps(pad, box);
        };
        bool blocked = false;
        aerial_obstacles_.near(pad.x, pad.y, pad.half_length + pad.half_width, [&](const Obstacle& box) {
            if (box.id != ignore && hits(box)) blocked = true;
        });
        if (blocked) return false;
        for (const auto& other : jumppads_) {
            if (other.object == ignore) continue;
            const auto s = world_.slot(other.object);
            if (s == World::kNoSlot || world_.flags(s) & (kHidden | kUnplaced)) continue;
            for (const auto& part : setup_.jump_pad.shapes) {
                if (hits(obstacle_of(part, world_.position(s), world_.rotation(s), other.object))) return false;
            }
        }
        QueryFilter filter;
        filter.kinds = kQueryPersons | kQueryVehicles;
        const float reach = std::max({300.f, world_.spatial().max_reach(SpatialGroup::Vehicle),
                                     world_.spatial().max_reach(SpatialGroup::Person)});
        query_radius(world_, {pad.x, pad.y, pos.z}, pad.half_length + pad.half_width + reach, filter, pad_hits_);
        for (const auto& hit : pad_hits_) {
            const auto* mover = world_.mover(hit.id);
            if (!mover) continue;
            const auto& m = *mover;
            if (m.id == ignore || m.id == installer || !m.collides || m.vehicle || m.loaded_on || m.house ||
                (world_.flags(m.slot) & (kHidden | kUnplaced | kInVehicle))) continue;
            const auto at = world_.position(m.slot);
            if (world_.kind(m.slot) == ObjectKind::Person) {
                if (const auto* p = persons_.find(m.id); p && p->arrested) continue;
                if (at.z >= pad.z_max || at.z + setup_.jump_pad.person_height <= pad.z_min) continue;
                const Vec3 local = rotate(rotation_z(-pad.heading), {at.x - pad.x, at.y - pad.y, 0});
                const float dx = std::max(0.f, std::abs(local.x) - pad.half_length);
                const float dy = std::max(0.f, std::abs(local.y) - pad.half_width);
                const float r = world_.radius_xy(m.slot);
                if (dx * dx + dy * dy < r * r) return false;
            } else if (m.vehicle_like()) {
                const auto it = find_prototype(setup_.collision, world_.prototype(m.slot));
                if (it != setup_.collision.end() && !it->second.empty()) {
                    for (const auto& part : it->second) {
                        if (hits(obstacle_of(part, at, world_.rotation(m.slot), m.id))) return false;
                    }
                } else if (hits({at.x, at.y, m.params.length / 2, m.params.width / 2, m.heading,
                                 at.z, at.z + m.params.width, m.id})) return false;
            }
        }
    }
    return true;
}

std::optional<Vec3> Simulation::jumppad_target(ObjectId house) const {
    const auto slot = world_.slot(house);
    if (slot == World::kNoSlot || world_.kind(slot) != ObjectKind::OpenHouse) return std::nullopt;
    const auto* u = unit(house);
    if (!u || !u->jumppad_target) return std::nullopt;
    const Vec3 point = world_.position(slot) + rotate(world_.rotation(slot), *u->jumppad_target);
    if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z)) return std::nullopt;
    return point;
}

std::optional<Vec3> Simulation::house_door_point(ObjectId house, int child, float offset) const {
    const auto* u = unit(house);
    const auto* door = u ? u->house_door(child) : nullptr;
    if (!door) return std::nullopt;
    Vec3 local{};
    int count = 0;
    for (const auto& leaf : u->doors) {
        if (&leaf == door || (door->group && leaf.group == door->group && leaf.attachment.empty())) {
            local = local + leaf.position + leaf.front * offset;
            ++count;
        }
    }
    const auto slot = world_.slot(house);
    const Vec3 mean = local * (1.0f / static_cast<float>(count));
    const Vec3 point = world_.position(slot) + rotate(world_.rotation(slot), mean);
    if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z)) return std::nullopt;
    return point;
}

std::optional<Vec3> Simulation::door_point(ObjectId object, model::DoorUse use, Vec3 from, bool entrance,
                                            float gap) const {
    const model::UnitPrototype* u = unit(object);
    const std::uint32_t s = world_.slot(object);
    if (!u || s == World::kNoSlot) {
        return std::nullopt;
    }
    if (entrance) {
        const auto* d = u->entrance_door();
        return d ? house_door_point(object, d->id, gap) : std::nullopt;
    }
    const Mover* mv = world_.mover(object);
    const float half_l = mv && mv->params.length > 0 ? mv->params.length * 0.5f : 0.0f;
    const float half_w = mv && mv->params.width > 0 ? mv->params.width * 0.5f : 0.0f;
    const Mat3& r = world_.rotation(s);
    const Vec3 origin = world_.position(s);
    std::optional<Vec3> best;
    float best_d = 0;
    for (const model::UnitDoor& d : u->doors) {
        if (!child_active(object, d.attachment)) {
            continue;
        }
        if (use != model::DoorUse::None && d.use != use) {
            continue;
        }
        // Outward: across the side the door is on (vehicles: the side of the box it is
        // nearest to; other objects: away from the centre).
        Vec3 out{d.position.x, d.position.y, 0};
        if (half_l > 0 && half_w > 0) {
            out = std::abs(d.position.x) / half_l > std::abs(d.position.y) / half_w
                      ? Vec3{d.position.x < 0 ? -1.0f : 1.0f, 0, 0}
                      : Vec3{0, d.position.y < 0 ? -1.0f : 1.0f, 0};
        } else if (const float len = length_xy(out); len > 1) {
            out = out * (1 / len);
        } else {
            out = {1, 0, 0};
        }
        Vec3 p = origin + rotate(r, d.position) + rotate(r, out) * gap;
        p.z = ground_height(p.x, p.y);
        const float dist = distance_sq_xy(p, from);
        if (!best || dist < best_d) {
            best = p;
            best_d = dist;
        }
    }
    return best;
}

Vec3 Simulation::approach_point(ObjectId object, Vec3 from, float gap) const {
    const std::uint32_t s = world_.slot(object);
    if (s == World::kNoSlot) {
        return from;
    }
    const Vec3 centre = world_.position(s);
    const Mover* mv = world_.mover(object);
    Vec3 p;
    if (mv && mv->vehicle_like()) {
        // The nearest point of the vehicle's box, pushed out by `gap`.
        const float h = mv->heading, c = std::cos(h), sn = std::sin(h);
        const Vec3 rel = from - centre;
        const float lx = rel.x * c + rel.y * sn, ly = -rel.x * sn + rel.y * c;
        const float hl = mv->params.length * 0.5f, hw = mv->params.width * 0.5f;
        float px = std::clamp(lx, -hl, hl), py = std::clamp(ly, -hw, hw);
        if (std::abs(lx) <= hl && std::abs(ly) <= hw) { // `from` inside: out across the nearest side
            if (hl - std::abs(lx) < hw - std::abs(ly)) {
                px = lx < 0 ? -hl : hl;
            } else {
                py = ly < 0 ? -hw : hw;
            }
        }
        float ox = lx - px, oy = ly - py;
        const float olen = std::sqrt(ox * ox + oy * oy);
        if (olen > 0.5f) {
            ox /= olen;
            oy /= olen;
        } else {
            ox = std::abs(px) >= hl ? (px < 0 ? -1.0f : 1.0f) : 0.0f;
            oy = ox == 0 ? (py < 0 ? -1.0f : 1.0f) : 0.0f;
        }
        px += ox * gap;
        py += oy * gap;
        p = centre + Vec3{px * c - py * sn, px * sn + py * c, 0};
    } else {
        const float radius = world_.kind(s) == ObjectKind::Person ? 25.0f : 50.0f;
        Vec3 dir = from - centre;
        dir.z = 0;
        const float len = length_xy(dir);
        dir = len > 1 ? dir * (1 / len) : Vec3{1, 0, 0};
        p = centre + dir * (radius + gap);
    }
    p.z = ground_height(p.x, p.y);
    return p;
}

Vec3 Simulation::vehicle_door(const Mover& v, Vec3 from, bool rear) const {
    if (rear) {
        if (auto p = door_point(v.id, model::DoorUse::Special, from)) {
            return *p;
        }
        const Vec3 forward{std::cos(v.heading), std::sin(v.heading), 0};
        Vec3 back = world_.position(v.slot) - forward * (v.params.length * 0.5f + 50);
        back.z = ground_height(back.x, back.y);
        return back;
    }
    if (auto p = door_point(v.id, model::DoorUse::Person, from)) {
        return *p;
    }
    // No door known: the right-hand side, the middle.
    const float h = v.heading;
    Vec3 door = world_.position(v.slot) + Vec3{std::sin(h), -std::cos(h), 0} * (v.params.width * 0.5f + 50);
    door.z = ground_height(door.x, door.y);
    return door;
}

void Simulation::swing_door(const Mover& v, Vec3 at, bool rear) {
    const auto* u = unit(v.id);
    if (!u) return;
    const Vec3 d = at - world_.position(v.slot);
    const float c = std::cos(v.heading), s = std::sin(v.heading);
    const Vec3 local{d.x * c + d.y * s, -d.x * s + d.y * c, 0};
    const auto nearest = [&](model::DoorUse use) {
        const model::UnitDoor* best = nullptr;
        for (const model::UnitDoor& door : u->doors) {
            if (door.use == use && (door.attachment.empty() || child_active(v.id, door.attachment)) &&
                (!best || distance_xy(door.position, local) < distance_xy(best->position, local))) {
                best = &door;
            }
        }
        return best;
    };
    const model::UnitDoor* used = rear ? nearest(model::DoorUse::Special) : nullptr;
    if (!used) used = nearest(model::DoorUse::Person);
    if (!used) return;
    auto& doors = world_.edit_anim_state(v.id).doors;
    for (const model::UnitDoor& leaf : u->doors) {
        if (&leaf == used || (used->group && leaf.group == used->group)) {
            // No events: scripts did not ask for this, it is only what one sees.
            doors["swing:" + std::to_string(leaf.id)] = DoorAnimation{true, 0.25f, time(), {}, 0, 0.45f};
        }
    }
}

// The injured person in the vehicle `m` sits in that a treatment ordered on `target` (the vehicle
// or one of its people) is for: the named one, or the living injured one with the least life.
ObjectId Simulation::patient_inside(const Mover& m, ObjectId target) const {
    const Mover* v = world_.mover(m.vehicle);
    if (!v || (target != m.vehicle && !std::count(v->transports.begin(), v->transports.end(), target) &&
               !std::count(v->passengers.begin(), v->passengers.end(), target))) {
        return kNoObject;
    }
    const auto treatable = [&](ObjectId id) {
        const PersonState* p = persons_.find(id);
        return p && id != m.id && !p->dead && (p->injured || p->wounded_squad() || p->bleeding > 0);
    };
    if (target != m.vehicle) {
        return treatable(target) ? target : kNoObject;
    }
    ObjectId best;
    float least = 0;
    for (const auto* inside : {&v->transports, &v->passengers}) {
        for (const ObjectId id : *inside) {
            if (treatable(id) && (!best || persons_.find(id)->life < least)) {
                best = id;
                least = persons_.find(id)->life;
            }
        }
    }
    return best;
}

// A stretcher goes in and out at the back (likely: BFERF's entercar sends its stretcher teams to
// the ambulance's rear point POS_G2, and its emptycar puts them there before they get out).
bool Simulation::uses_rear_door(const Mover& person) const {
    const PersonState* p = persons_.find(person.id);
    if (!p) {
        return false;
    }
    if (p->paramedic_team) {
        return true;
    }
    const Mover* v = world_.mover(person.vehicle);
    return v && std::find(v->transports.begin(), v->transports.end(), person.id) != v->transports.end();
}

std::uint32_t Simulation::animation_index(const std::string& name) {
    if (name.empty()) {
        return 0;
    }
    for (std::uint32_t i = 1; i < animations_.size(); ++i) {
        if (equal_ci(animations_[i], name)) {
            return i;
        }
    }
    animations_.push_back(name);
    return static_cast<std::uint32_t>(animations_.size() - 1);
}

const std::string& Simulation::animation_name(std::uint32_t index) const {
    return index < animations_.size() ? animations_[index] : animations_[0];
}

bool Simulation::fly(Mover& m, Action& a) {
    Vec3 pos = world_.position(m.slot);
    const float ground_here = landing_height(pos);
    const float cruise = std::max(ground_here, landing_height(a.target)) + kFlyHeight;
    const bool going_around = a.type == Action::Type::Fly && a.phase == kFlightGoAround;
    const float climb = (going_around ? kHeliVerticalRate : kClimbRate) * dt_;
    const auto previous_heading = m.heading;
    const float d = distance_xy(pos, a.target);
    bool done = false;
    if (d > 1) {
        if (pos.z < ground_here + kFlyHeight * 0.5f) { // take off first
            pos.z = std::min(cruise, pos.z + climb);
            m.speed = 0;
        } else {
            const float desired = heading_to(pos, a.target);
            const float err = wrap_angle(desired - m.heading);
            m.heading = wrap_angle(m.heading + std::clamp(err, -kFlyTurnRate * dt_, kFlyTurnRate * dt_));
            // Slow down to stop at the target.
            const float stop_speed = std::sqrt(2 * m.params.deceleration * d);
            m.speed = std::min({m.params.max_speed, m.speed + m.params.acceleration * dt_, stop_speed});
            const float step = std::min(d, std::max(m.speed, 1.0f) * dt_);
            pos.x += (a.target.x - pos.x) * (step / d);
            pos.y += (a.target.y - pos.y) * (step / d);
            pos.z += std::clamp(cruise - pos.z, -climb, climb);
        }
    } else {
        m.speed = 0;
        pos.x = a.target.x;
        pos.y = a.target.y;
        const bool landing = a.land && !going_around;
        const bool descending = landing && a.phase == kFlightDescending;
        const float goal_z = landing ? ground_here : cruise;
        float vertical_step = climb;
        if (descending) {
            // Ease the last 500 units of the approach.
            const float scaled = (pos.z - goal_z) * kHeliVerticalRate / kHeliFlareHeight;
            vertical_step = std::clamp(scaled, kHeliMinDescent, kHeliVerticalRate) * dt_;
        }
        bool facing = true;
        if (landing && !descending && a.value >= 0) {
            const float err = wrap_angle(a.value - m.heading);
            const float turn = kFlyTurnRate * dt_;
            m.heading = wrap_angle(m.heading + std::clamp(err, -turn, turn));
            facing = std::abs(err) <= turn;
        }
        Vec3 next = pos;
        next.z += std::clamp(goal_z - pos.z, -vertical_step, vertical_step);
        if (std::abs(goal_z - next.z) < 0.5f) next.z = goal_z;
        // Test the next pose before moving. Traffic below us can clear while
        // we descend, and a suspended object may block only one altitude.
        if (descending && !helicopter_pose_clear(m, next, m.heading, MoverClass::HeliLanding)) {
            // Hold above crossing traffic. A persistent obstruction calls for a go-around.
            a.timer += dt_;
            if (a.timer >= kGiveUpTime) a.phase = kFlightGoAround;
        } else if (going_around && !helicopter_pose_clear(m, next, m.heading, MoverClass::Airplane)) {
            done = true; // trapped between obstacles, hold the last safe position
        } else {
            if (descending) a.timer = 0;
            pos = next;
            done = pos.z == goal_z && facing;
        }
    }
    if ((a.type == Action::Type::Move || a.phase == kFlightCruising) &&
        !helicopter_pose_clear(m, pos, m.heading, MoverClass::Airplane)) {
        const auto here = world_.position(m.slot);
        // Having climbed over an obstruction, settle back to normal hover
        // height if possible. Never climb again just because descent is blocked.
        if (d <= 1 && !a.land && here.z > cruise && pos.z < here.z) {
            m.heading = previous_heading;
            return true;
        }
        // Keep the extra clearance while passing over the obstacle. Otherwise
        // climb in place and retry the original destination on the next step.
        pos.z = here.z;
        if (here.z <= cruise || !helicopter_pose_clear(m, pos, m.heading, MoverClass::Airplane)) {
            m.speed = 0;
            m.heading = previous_heading;
            pos = here;
            pos.z += climb;
            if (pos.z > cruise + kFlyHeight ||
                !helicopter_pose_clear(m, pos, m.heading, MoverClass::Airplane)) {
                if ((a.timer += dt_) < kGiveUpTime) return false;
                a.phase = kFlightGoAround;
                return true;
            }
        }
        done = false;
    }
    // The timer counts one continuous block, also on a Move action flown by an aircraft.
    if (a.type == Action::Type::Move || a.phase == kFlightCruising)
        a.timer = 0;
    const auto role = vehicle_type(m.id);
    const bool helicopter = is_service_helicopter(role) || role == model::vehicle_type::kTvHeli;
    m.airborne = pos.z > landing_height(pos) + (helicopter ? kHeliGroundClearance : 1.f);
    place(m, pos);
    world_.set_rotation(m.slot, rotation_z(m.heading));
    world_.set_flags(m.slot, (world_.flags(m.slot) | kUpright) & ~kAirborne);
    if (m.airborne) {
        world_.set_flags(m.slot, world_.flags(m.slot) | kAirborne);
    }
    return done;
}

// Both off-map transport and a scripted hospital handoff count as a rescue in free play.
void Simulation::rescue_patient(ObjectId patient) {
    if (!setup_.freeplay || !setup_.freeplay_params) {
        return;
    }
    const PersonState* ps = persons_.find(patient);
    if (!ps || !ps->injured || ps->dead || !freeplay_.rescued.insert(patient).second) {
        return;
    }
    if (const auto reward = setup_.freeplay_params->injured_saved_reward; reward && *reward != 0) {
        apply(CommandMessage{kSystemPlayer, cmd::AddMoney{*reward}});
    }
}

void Simulation::remove_object(ObjectId id) {
    if (!world_.exists(id)) {
        return;
    }
    if (hooks_.mask != 0) {
        hooks_.forget(id);
    }
    if (const auto* p = persons_.find(id); p && p->led_by) {
        if (auto* leader = world_.mover(p->led_by); leader && leader->linked == id) leader->linked = {};
        if (auto* leader = persons_.find(p->led_by); leader && leader->leading == id) leader->leading = {};
    }
    if (const auto* pad = house_jumppad(id)) {
        remove_object(pad->object);
    }
    std::erase_if(jumppads_, [id](const JumpPad& pad) { return pad.object == id; });
    if (Mover* m = world_.mover(id)) {
        // A load is not part of its carrier: it stays where the carrier was, free again.
        const Vec3 at = world_.position(m->slot);
        const std::vector<ObjectId> loads = m->vehicle_like() ? m->carried_objects : std::vector<ObjectId>{};
        for (const ObjectId load : loads) {
            detach_load(*m, load, at);
        }
        // Its passengers go with it (World::remove): report them too.
        if (m->stretcher_patient) events_.push_back(event::Removed{m->stretcher_patient});
        for (const auto* inside : {&m->passengers, &m->transports}) {
            for (ObjectId p : *inside) {
                events_.push_back(event::Removed{p});
            }
        }
    }
    if (!scene_runs_.empty() || !scene_parts_.empty() || !scenes_done_.empty()) {
        forget_scene_vehicle(id);
    }
    set_in_pathfinder(id, false);
    walk_obstacles_.erase(id.value);
    if (!effects_.empty()) {
        forget_effects(id);
    }
    world_.remove(id);
    events_.push_back(event::Removed{id});
}

void Simulation::remove_doomed() {
    for (const ObjectId id : doomed_) {
        remove_object(id);
    }
    doomed_.clear();
}

bool Simulation::start_action(Mover& m, Action& a) {
    const Vec3 pos = world_.position(m.slot);
    const bool inside = static_cast<bool>(m.vehicle);
    if (a.type == Action::Type::TurnTo && aerial(m.id) && aerial(m.id)->active()) return false;
    // A ladder (or crane) that is set up stays put until its outriggers are in.
    if (m.vehicle_like() && (world_.ladder(m.id).installed ||
                              (aerial(m.id) && (aerial(m.id)->active() || hose_of(m.id))))) {
        switch (a.type) {
        case Action::Type::Move:
        case Action::Type::Fly:
        case Action::Type::FollowPath:
        case Action::Type::ReturnToBase:
        case Action::Type::Pursue:
        case Action::Type::MoveToPoint:
            return false;
        default:
            break;
        }
    }
    // A vehicle with hoses on its connectors stays put (HoseRules::vehicle_drives_with_hoses).
    if (m.vehicle_like() && (!setup_.hoses.vehicle_drives_with_hoses || water_tank(m.id))) {
        switch (a.type) {
        case Action::Type::Move:
        case Action::Type::Fly:
        case Action::Type::FollowPath:
        case Action::Type::ReturnToBase:
        case Action::Type::Pursue:
        case Action::Type::MoveToPoint:
            if ((water_tank(m.id) && water_tank(m.id)->attendant) || hose_at(m.id)) {
                return false;
            }
            break;
        default:
            break;
        }
    }
    switch (a.type) {
    case Action::Type::GetEquipment:
    case Action::Type::RemoveEquipment:
    case Action::Type::UseEquipment:
    case Action::Type::CheckFreeConnector:
    case Action::Type::TurnBase:
        return start_equipment(m, a);
    case Action::Type::Move:
    case Action::Type::MoveWithHose:
        if (m.params.mover_class == MoverClass::Airplane) {
            return !inside; // flies there (update)
        }
        if (inside) {
            return false;
        }
        if (!m.vehicle_like() && !m.house) {
            // People sent to one point (a script's crowd, a click on someone) stand side by side.
            const auto planned = walk_batch_ ? walk_batch_->planned_target(m, pos, a.target) : std::nullopt;
            const auto spot = planned ? (*planned != a.target ? planned : std::nullopt) : free_stand_spot(m, a.target);
            if (spot && plan_move(m, *spot)) {
                a.target = *spot;
                return true;
            }
        }
        // The map defines this whole approach, including the stretch outside navigation.
        // Match both ends so an ordinary order cannot drive straight to an arbitrary target.
        if (a.type == Action::Type::Move && m.vehicle_like()) {
            a.mode = 0;
            for (const auto& [from, to] : setup_.entry_lanes) {
                if (distance_sq_xy(pos, from) < 1 && distance_sq_xy(a.target, to) < 1) {
                    a.mode = kEntryLane;
                    m.route = {{pos, 0, false}, {a.target, 0, false}};
                    m.next = 1;
                    return true;
                }
            }
            if (m.ground_vehicle() && !m.traffic) {
                if (grid_.passable(m.params.mover_class, a.target.x, a.target.y)) {
                    if (const auto entry = road_entry(m, pos)) {
                        a.mode = kRoadEntry;
                        m.route = {{pos, 0, false}, {*entry, 0, false}};
                        m.next = 1;
                        // A marker beside the road may need a turn around buildings or parked units.
                        if (std::abs(wrap_angle(heading_to(pos, *entry) - m.heading)) > 0.5f) {
                            recover_vehicle(m);
                        }
                        return true;
                    }
                }
                m.parking = parking_slot(m, a);
                // A command already in reach can request the current position.
                // Do not route a stationary vehicle out to the road and back.
                if (distance_sq_xy(pos, m.parking.point) < 1) {
                    reset_route(m);
                    return true;
                }
                return plan_move(m, m.parking.point);
            }
        }
        return plan_move(m, a.target);
    case Action::Type::Fly: {
        if (inside || m.params.mover_class != MoverClass::Airplane) return false;
        const auto role = vehicle_type(m.id);
        const bool helicopter = is_service_helicopter(role) || role == model::vehicle_type::kTvHeli;
        if (helicopter && pos.z <= landing_height(pos) + kHeliGroundClearance &&
            (!a.land || distance_xy(pos, a.target) > 1)) {
            a.phase = kFlightStarting;
            a.timer = rotor_wait(unit(m.id), role, true, setup_.compat.rotor_animations);
            m.speed = 0;
        } else {
            a.phase = kFlightCruising;
        }
        return true;
    }
    case Action::Type::EnterHouse: {
        const std::uint32_t hs = world_.slot(a.other);
        if (in_basket(m)) { // from the basket at its house, through an upper window
            const LadderState& ls = world_.ladder(m.vehicle);
            return hs != World::kNoSlot && ls.installed && ls.basket_up && !ls.basket_moving &&
                   ls.install_target == a.other;
        }
        a.phase = 0;
        a.timer = 0;    // cross_house: the wait at a crowded doorway
        return !inside; // cross_house also cancels dependent moves if the target vanished
    }
    case Action::Type::LeaveHouse:
        a.phase = 0;
        a.timer = 0;
        if (!a.other) a.other = m.house;
        return !m.vehicle;
    case Action::Type::PutInVehicle: {
        const Mover* v = world_.mover(a.other);
        if (inside || !v || m.vehicle_like()) {
            return false;
        }
        // The script may already have walked to the rear loading point. Do
        // not then send the escort around the vehicle to a crew door. On
        // vehicles without a rear door the target is just behind the body.
        constexpr float gap = 60;
        auto rear = door_point(v->id, model::DoorUse::Special, pos, false, gap);
        if (!rear) {
            const Vec3 forward{std::cos(v->heading), std::sin(v->heading), 0};
            rear = world_.position(v->slot) - forward * (v->params.length * 0.5f + gap);
        }
        if (distance_xy(pos, *rear) <= gap) {
            reset_route(m);
            return true;
        }
        return plan_walk(m, pos, vehicle_door(*v, pos)) || plan_walk(m, pos, world_.position(v->slot));
    }
    case Action::Type::ReturnToBase: {
        if (world_.kind(m.slot) == ObjectKind::Vehicle) {
            apply(CommandMessage{kSystemPlayer, cmd::SetLight{m.id, LightKind::Blue, 0}});
        }
        const auto exit = departure_point(setup_, m.params.mover_class);
        if (inside || !exit || m.params.mover_class == MoverClass::Airplane) {
            return !inside; // leaves at once, or flies there (update)
        }
        // An arrival lane and the adjacent exit form a gate. At the map edge
        // their endpoints can both be off the road grid. A vehicle already at
        // that gate need not plan an impossible U-turn across the two lanes.
        const float to_exit = distance_xy(pos, *exit);
        const auto gate = [&](const auto& lane) {
            return distance_xy(lane.first, *exit) <= kExitGate && distance_xy(pos, lane.first) <= kExitGate;
        };
        const bool at_gate = to_exit <= kExitGate && std::ranges::any_of(setup_.entry_lanes, gate);
        if (m.ground_vehicle() && (to_exit <= kExitReached || at_gate)) {
            reset_route(m);
            return true;
        }
        return plan_move(m, *exit);
    }
    case Action::Type::DeleteOwner:
    case Action::Type::SwitchAnim:
    case Action::Type::LightOn:
    case Action::Type::ExecuteCommand:
    case Action::Type::ShowHide:
        return true;
    case Action::Type::Order:
        return start_order(m, a);
    case Action::Type::Pursue:
        return !inside && m.vehicle_like() && m.params.mover_class != MoverClass::Airplane &&
               world_.slot(a.other) != World::kNoSlot && a.other != m.id;
    case Action::Type::Evade:
        return !inside && m.vehicle_like();
    case Action::Type::Ladder:
        return start_ladder(m, a);
    case Action::Type::EquipWeapon:
    case Action::Type::Shoot:
    case Action::Type::FistFight:
    case Action::Type::Throw:
    case Action::Type::PrepareAim:
    case Action::Type::AimEnd:
        return start_violence(m, a);
    case Action::Type::WaterAir:
        return start_water_air(m, a);
    case Action::Type::Heal:
    case Action::Type::Lift:
    case Action::Type::Arrest: {
        if (a.type == Action::Type::Heal && inside) {
            // Inside a vehicle: its patient, named or by the vehicle (the worst off first).
            const ObjectId patient = patient_inside(m, a.other);
            if (!patient) {
                return false;
            }
            a.other = patient;
            return true;
        }
        const std::uint32_t ts = world_.slot(a.other);
        const PersonState* t = persons_.find(a.other);
        const PersonState* me = persons_.find(m.id);
        const Mover* tm = world_.mover(a.other);
        const bool at_window = inside && a.type == Action::Type::Arrest && a.mode == 1 && in_basket(m) &&
                               world_.ladder(m.vehicle).basket_up && !world_.ladder(m.vehicle).basket_moving;
        if ((inside && !at_window) || m.vehicle_like() || !me || !t || ts == World::kNoSlot ||
            a.other == m.id || t->carried_by ||
            t->led_by || (tm && tm->vehicle)) {
            return false;
        }
        if (a.type == Action::Type::Arrest && (t->dead || (tm && tm->vehicle_like()) || me->leading || me->led_by ||
                                               me->carrying || me->carried_by ||
                                               (t->arrest_by && t->arrest_by != m.id))) {
            return false;
        }
        if (a.type == Action::Type::Lift && (me->carrying || me->carried_by || !(t->injured || t->drowning()))) {
            return false;
        }
        if (a.type == Action::Type::Heal && (t->dead || !(t->injured || t->wounded_squad() || t->bleeding > 0))) {
            return false;
        }
        if (at_window) return true; // never walk out of the basket
        // Out of reach: walk up to the person first (the scripts usually did).
        const Vec3 tp = world_.position(ts);
        const float reach = a.type == Action::Type::Arrest ? setup_.arrest.reach : kPersonReach;
        if (distance_xy(pos, tp) > reach) {
            const Vec3 spot = approach_point(a.other, pos, reach * 0.5f);
            return plan_walk(m, pos, spot) || plan_walk(m, pos, tp);
        }
        return true;
    }
    case Action::Type::UnloadPerson: {
        const PersonState* me = persons_.find(m.id);
        return !inside && me && me->carrying;
    }
    case Action::Type::Release: {
        if (a.mode == 1) return !inside && m.vehicle_like() && m.stretcher_patient;
        const PersonState* me = persons_.find(m.id);
        return !inside && me && me->leading;
    }
    case Action::Type::CallDog:
        if (!a.other) a.other = nearest_free_dog(pos, world_.owner(m.slot));
        return !inside && !m.linked && a.other != m.id && dog_is_free(a.other) &&
               may_call_dog(world_.owner(m.slot), a.other);
    case Action::Type::DogSearch: {
        // Runs to the nearest casualty that is still on the ground (likely: the original's dogs
        // find the trapped by smell; here the injured within kDogSearchRange).
        ObjectId best;
        float best_d = kDogSearchRange;
        for (const PersonState& t : persons_.all()) {
            const std::uint32_t ts = world_.slot(t.id);
            const Mover* tm = world_.mover(t.id);
            if (t.id == m.id || !t.injured || t.carried_by || ts == World::kNoSlot || (tm && tm->vehicle)) {
                continue;
            }
            if (const float d = distance_xy(pos, world_.position(ts)); d < best_d) {
                best_d = d;
                best = t.id;
            }
        }
        if (!best || inside) {
            return false;
        }
        a.other = best;
        const Vec3 tp = world_.position(world_.slot(best));
        if (distance_xy(pos, tp) <= kPersonReach) {
            return true;
        }
        const Vec3 spot = approach_point(best, pos, kPersonReach * 0.5f);
        return plan_walk(m, pos, spot) || plan_walk(m, pos, tp);
    }
    case Action::Type::Flee: {
        if (inside || m.vehicle_like()) {
            return false;
        }
        if (a.mode == 1 && a.path < paths_.size() && paths_[a.path].points.size() >= 2) {
            m.path_direction = paths_[a.path].mode == 1 ? -1 : 1;
            plan_path(m, paths_[a.path]); // legacy: along the escape path
            return !m.route.empty();
        }
        const std::optional<Vec3> spot = distance_xy(pos, a.target) > a.value + setup_.behaviour.safe_margin
                                             ? std::optional<Vec3>(pos) // already safe: nowhere to go
                                             : safe_spot(m, pos, a.target, a.value);
        return spot && plan_walk(m, pos, *spot);
    }
    case Action::Type::FollowPath: {
        if (inside || a.path >= paths_.size() || paths_[a.path].points.empty()) {
            return false;
        }
        const auto direction = static_cast<cmd::PathDirection>(a.mode);
        const bool backwards = direction == cmd::PathDirection::Map ? paths_[a.path].mode == 1
                                                                    : direction == cmd::PathDirection::Backward;
        m.path_direction = backwards ? -1 : 1;
        if (!a.assigned_track && a.value > 0 && std::isfinite(a.value)) {
            m.params.max_speed = a.value;
        }
        plan_path(m, paths_[a.path]);
        return !m.route.empty();
    }
    case Action::Type::EnterVehicle: {
        const std::uint32_t vs = world_.slot(a.other);
        const Mover* v = world_.mover(a.other);
        if (inside || vs == World::kNoSlot || !v || m.vehicle_like()) {
            return false;
        }
        if (m.equipment != 0 && !setup_.hoses.enter_vehicle_with_equipment) {
            return false; // put the equipment away first
        }
        // Scripts often walk the unit to a specific door (e.g. driver's door or rear POS_G2)
        // before queuing EnterCar; if already within boarding reach, board from where they stand.
        if (distance_xy(pos, approach_point(v->id, pos, 0)) <= 120.0f) {
            reset_route(m);
            return true;
        }
        const PersonState* person = persons_.find(m.id);
        const bool treatment = is_dekon(v->id) && person &&
                               (person->contamination || person->carrying || person->leading);
        return plan_walk(m, pos, vehicle_door(*v, pos, treatment || uses_rear_door(m))) ||
               plan_walk(m, pos, world_.position(vs));
    }
    case Action::Type::LeaveVehicle: {
        Mover* v = world_.mover(m.vehicle);
        if (!inside || !v || v->airborne || v->enclosed_person == m.id || v->stretcher_patient == m.id) {
            return false;
        }
        const Vec3 vp = world_.position(v->slot);
        Vec3 door = vehicle_door(*v, vp, uses_rear_door(m));
        constexpr float kBodyGap = 8; // closer to a body than this counts as in it; gaps are narrow
        const auto in_body = [&](const Mover& o, Vec3 spot) {
            const Vec3 op = world_.position(o.slot);
            const float cos_h = std::cos(o.heading), sin_h = std::sin(o.heading);
            const float local_x = (spot.x - op.x) * cos_h + (spot.y - op.y) * sin_h;
            const float local_y = -(spot.x - op.x) * sin_h + (spot.y - op.y) * cos_h;
            return std::abs(op.z - spot.z) <= 300 && std::abs(local_x) < o.params.length * 0.5f + kBodyGap &&
                   std::abs(local_y) < o.params.width * 0.5f + kBodyGap;
        };
        // A door set well into the body puts its spot inside it: out across the nearest side.
        if (in_body(*v, door)) {
            door = approach_point(m.vehicle, door, 30);
        }
        // People getting out one after another stand side by side along the vehicle, in
        // further rows where there is no room, and on the other side if a neighbour is in the
        // way. Spots are compared after snapping to walkable ground, which can bring several
        // to one place and does not know about vehicles.
        const Vec3 along{std::cos(v->heading), std::sin(v->heading), 0};
        const float out_x = door.x - vp.x, out_y = door.y - vp.y;
        const float out_len = std::max(1.0f, std::hypot(out_x, out_y));
        const Vec3 away{out_x / out_len, out_y / out_len, 0};
        const auto walkable = [&](Vec3 spot) {
            const auto cls = m.params.mover_class;
            const auto p = nav_mesh_.empty() ? grid_.nearest_passable(cls, spot, 300)
                                             : nav_mesh_.nearest_passable(cls, spot, 300, *nav_scratch_);
            return p ? *p : spot;
        };
        const auto taken = [&](Vec3 spot) {
            return std::any_of(world_.movers().begin(), world_.movers().end(), [&](const Mover& o) {
                if (o.vehicle_like()) {
                    return in_body(o, spot);
                }
                return o.id != m.id && !o.vehicle && distance_xy(world_.position(o.slot), spot) < kPersonSpacing;
            });
        };
        // The door's mirror image in the vehicle's long axis, for the other side.
        const float ahead = out_x * along.x + out_y * along.y;
        const Vec3 mirrored{vp.x + 2 * ahead * along.x - out_x, vp.y + 2 * ahead * along.y - out_y, door.z};
        const Vec3 mirrored_away = along * (2 * (away.x * along.x + away.y * along.y)) - away;
        Vec3 stand = walkable(door);
        for (int k = 0; k < 72 && taken(stand); ++k) {
            const bool other_side = k >= 36;
            const float shift = static_cast<float>((k % 12 + 1) / 2) * kPersonSpacing * (k % 2 == 1 ? 1.0f : -1.0f);
            const float row = static_cast<float>(k % 36 / 12) * kPersonSpacing;
            const Vec3 from_door = other_side ? mirrored : door;
            const Vec3 outward = other_side ? mirrored_away : away;
            if (const Vec3 spot = walkable(from_door + along * shift + outward * row); !taken(spot)) {
                stand = spot;
            }
        }
        door = stand;
        door.z = ground_height(door.x, door.y);
        swing_door(*v, door, uses_rear_door(m));
        const ObjectId vehicle = m.vehicle;
        a.other = vehicle; // EActionLeaveCar still needs the source after the person is outside.
        // A carried person leaves in the same action, still carried. An escort
        // link (an officer leading a suspect) is separate and ends at boarding.
        if (PersonState* me = persons_.find(m.id)) {
            if (me->carrying) {
                Mover* carried = world_.mover(me->carrying);
                PersonState* other = persons_.find(me->carrying);
                if (carried && other && other->carried_by == m.id && carried->vehicle == vehicle &&
                    std::erase(v->transports, carried->id) > 0) {
                    carried->vehicle = kNoObject;
                    m.linked = carried->id;
                    world_.set_position(carried->slot, door);
                    const auto flags = world_.flags(carried->slot);
                    world_.set_flags(carried->slot, (flags & ~(kHidden | kInVehicle | kUnplaced)) | kCarried);
                    events_.push_back(event::LeftVehicle{carried->id, vehicle});
                }
            }
            // A script may instead order the carried person out independently.
            if (me->carried_by) {
                auto* carrier = persons_.find(me->carried_by);
                if (carrier && carrier->carrying == m.id) carrier->carrying = kNoObject;
                if (auto* mover = world_.mover(me->carried_by); mover && mover->linked == m.id)
                    mover->linked = kNoObject;
                me->carried_by = kNoObject;
            }
        }
        std::erase(v->passengers, m.id);
        std::erase(v->transports, m.id);
        m.vehicle = kNoObject;
        world_.set_position(m.slot, door);
        world_.set_flags(m.slot, world_.flags(m.slot) & ~(kHidden | kInVehicle | kUnplaced | kCarried));
        events_.push_back(event::LeftVehicle{m.id, vehicle});
        return true;
    }
    case Action::Type::ContaminationByObject:
    case Action::Type::Wait:
    case Action::Type::TurnTo:
    case Action::Type::Scene:
        return true;
    case Action::Type::Custom:
        a.phase = 0; // after an interruption it walks up again
        a.rounds = 0;
        return a.custom != nullptr;
    case Action::Type::RotateTarget:
        return world_.exists(a.other);
    case Action::Type::MoveToPoint: // to a place that is there, not its own
        return a.other != m.id && world_.slot(a.other) != World::kNoSlot;
    case Action::Type::OperatePump:
    case Action::Type::CoupleHose:
    case Action::Type::UncoupleHose:
        return !inside && water_jobs_.contains(m.id);
    case Action::Type::Extinguish:
    case Action::Type::Cool: {
        if (auto* hose = hose_of(m.id); hose && hose->size != HoseSize::None) return !inside;
        const bool basket = in_basket(m); // a person at a ladder's cannon works from the basket
        if (inside && !m.vehicle_like() && !basket) {
            return false;
        }
        const auto mode = static_cast<ExtinguishMode>(a.mode);
        Vec3 goal = a.target;
        if (mode != ExtinguishMode::Air) {
            const std::uint32_t ts = world_.slot(a.other);
            if (a.fire) {
                const auto f = fire_.fire(a.fire);
                if (!f) {
                    return false;
                }
                goal = f->position;
            } else if (ts == World::kNoSlot) {
                return false;
            } else {
                goal = world_.position(ts);
            }
        }
        a.target = goal;
        const float reach = mode == ExtinguishMode::Cannon ? fire_.params().cannon_range
                                                           : hand_reach(fire_.params(), hose_of(m.id));
        if (basket) { // it cannot walk: the target must be in reach of the cannon
            return distance_xy(pos, goal) <= fire_.params().cannon_range;
        }
        // The aircraft flies the approach itself. A ground route here would
        // send it through vehicle steering and snap it to the terrain.
        if (mode == ExtinguishMode::Air) return m.params.mover_class == MoverClass::Airplane;
        const float d = distance_xy(pos, goal);
        if (d > reach) {
            const Vec3 spot = d > 1 ? goal + (pos - goal) * ((reach * 0.8f) / d) : goal;
            const auto cls = m.params.mover_class;
            if (cls == MoverClass::Ship || cls == MoverClass::Boat) {
                // A shore fire can have an approach point deep on land. Pick
                // navigable water in cannon range, never a spot across the bank.
                if (grid_.passable(cls, spot.x, spot.y) && plan_move(m, spot)) return true;
                const auto near = grid_.nearest_passable(cls, goal, reach);
                return near && plan_move(m, *near);
            }
            return plan_move(m, spot);
        }
        return true;
    }
    }
    return false;
}

bool Simulation::plan_move(Mover& m, Vec3 target) {
    // Asked again while its search runs (a follow, a repeated order): the search stands.
    if (m.planning && !m.route.empty() && distance_xy(m.plan_target, target) < 150) {
        return true;
    }
    m.planning = 0;
    const Vec3 pos = world_.position(m.slot);
    if (m.params.mover_class == MoverClass::Airplane) { // aircraft ignore roads and ground
        m.route = {{pos, 0, false}, {target, 0, false}};
        m.next = 1;
        if (PathPlan* plan = begin_plan(m, PathPlanner::Air, pos, target)) {
            plan->log.push_back("Aircraft: straight line, roads and ground are ignored.");
            end_plan(plan, m, true, 0);
        }
        return true;
    }
    return m.vehicle_like() ? plan_vehicle(m, pos, target) : plan_walk(m, pos, target);
}

std::optional<Vec3> Simulation::free_stand_spot(const Mover& m, Vec3 target, std::span<const Vec3> extra_spots) {
    constexpr int kRings = 6; // up to 270 units out: room for 127 people
    const float reach = static_cast<float>(kRings + 1) * kPersonSpacing;
    // Where the other people near the target are: the end of their walk, or where they stand.
    // People walking somewhere else (a path, fleeing, following) are only passing by.
    stand_spots_.clear();
    for (const Vec3 q : extra_spots) {
        if (distance_sq_xy(q, target) <= reach * reach) {
            stand_spots_.push_back(q);
        }
    }
    for (const Mover& o : world_.movers()) {
        if (o.id == m.id || o.id == m.linked || o.vehicle_like() || o.vehicle || o.house || o.loaded_on ||
            world_.kind(o.slot) != ObjectKind::Person ||
            (world_.flags(o.slot) & (kHidden | kInVehicle | kInHouse | kUnplaced)) != 0) {
            continue;
        }
        if (const PersonState* p = persons_.find(o.id); p && (p->carried_by || p->led_by)) {
            continue; // goes where the one carrying or leading it goes
        }
        Vec3 at;
        const Action* front = o.actions.empty() ? nullptr : &o.actions.front();
        if (front && front->started && o.route.size() >= 2 &&
            (front->type == Action::Type::Move || front->type == Action::Type::MoveWithHose)) {
            at = o.route.back().position;
        } else if (o.speed == 0) {
            at = world_.position(o.slot);
        } else {
            continue;
        }
        if (distance_sq_xy(at, target) <= reach * reach) {
            stand_spots_.push_back(at);
        }
    }
    const float gap_sq = kPersonSpacing * kPersonSpacing;
    const auto free = [&](Vec3 spot) {
        return std::none_of(stand_spots_.begin(), stand_spots_.end(),
                            [&](Vec3 q) { return distance_sq_xy(q, spot) < gap_sq; });
    };
    if (free(target)) {
        return std::nullopt;
    }
    // Rings around the target, kPersonSpacing apart; on the nearest ring with room, the spot
    // nearest the walker, so people coming from one side fill that side first.
    const Vec3 from = world_.position(m.slot);
    const MoverClass cls = m.params.mover_class;
    for (int ring = 1; ring <= kRings; ++ring) {
        const int count = 6 * ring;
        const float radius = kPersonSpacing * static_cast<float>(ring);
        const float turn = ring % 2 == 1 ? 0.5f : 0.0f; // odd rings half a step round: no spokes
        std::optional<Vec3> best;
        float best_d = 0;
        for (int k = 0; k < count; ++k) {
            const float angle = 2 * kPi * (static_cast<float>(k) + turn) / static_cast<float>(count);
            Vec3 spot{target.x + radius * std::cos(angle), target.y + radius * std::sin(angle), target.z};
            if (!m.house) spot.z = ground_height(spot.x, spot.y);
            const bool passable = nav_mesh_.empty() ? grid_.empty() || grid_.passable(cls, spot.x, spot.y)
                                                    : nav_mesh_.speed(cls, spot.x, spot.y, *nav_scratch_) > 0;
            if (!passable || !free(spot)) {
                continue;
            }
            const float d = distance_sq_xy(from, spot);
            if (!best || d < best_d) {
                best = spot;
                best_d = d;
            }
        }
        if (best) {
            return best;
        }
    }
    return std::nullopt;
}

bool Simulation::plan_vehicle(Mover& m, Vec3 from, Vec3 target) {
    const auto t0 = Clock::now();
    ++stats_.routes_planned;
    const MoverClass cls = m.params.mover_class;
    const bool water = cls == MoverClass::Boat || cls == MoverClass::Ship;
    target.z = water ? from.z : ground_height(target.x, target.y);
    m.route.clear();
    m.next = 1;
    m.ghost_time = 0;
    m.ghost_total = 0;
    m.phasing_time = -1;
    m.recovery_delay = 0;
    m.recovery_tries = 0;
    m.stranded_time = 0;
    m.rerouted = false;
    m.jam_time = 0;
    m.blocked_time = 0;
    m.backing = false;
    m.yield_time = 0;
    m.lane_check = 0;
    m.lane_free = 1e30f;
    const float distance = distance_xy(from, target);
    const bool reverse = !water && !m.traffic && !m.chasing && distance < kReverseReach &&
                         std::abs(m.speed) < 80 &&
                         std::abs(wrap_angle(heading_to(from, target) - (m.heading + kPi))) < 1.2f;
    const bool local = distance < kDirectDrive || reverse;
    bool direct_ok = vehicle_line_passable(cls, from, target);
    if (direct_ok && m.id && !water &&
        (local || (!m.traffic && roads_.nodes().empty()))) {
        gather_standing(m, standing_, true);
        direct_ok = sweep_free(m, from, target, standing_, touching(m, standing_));
    }
    const std::uint8_t user = m.id ? road_user(m) : probe_road_user_;
    if (direct_ok) {
        std::vector<std::uint8_t> scratch;
        if (const auto* shut = closures_for(user, from, scratch)) {
            direct_ok = !drives_closed(from, target, *shut, user) && !on_closed_road(target, *shut, user);
        }
    }
    PathPlan* plan = begin_plan(m, PathPlanner::Vehicle, from, target);
    auto note = [&](std::string text) {
        if (plan) {
            plan->log.push_back(std::move(text));
        }
    };
    auto done = [&](bool ok) {
        const double ms = ms_since(t0);
        stats_.planning_ms += ms;
        end_plan(plan, m, ok, ms);
        return ok;
    };
    auto straight = [&] {
        m.route = {{from, 0, !water}, {target, 0, !water}};
        return done(true);
    };
    if (plan) {
        note("Target " + std::to_string(static_cast<int>(distance_xy(from, target))) + " units away.");
        note(direct_ok ? "Straight line to it is passable." : "Straight line to it is blocked.");
    }
    if (water) {
        // Flooded areas and rivers need not have an authored waterway. Use
        // the class-specific grid, keeping the hull at its launch elevation.
        if (direct_ok) return straight();
        const auto goal = grid_.nearest_passable(cls, target, 600);
        if (!goal) {
            note("No navigable water near the target.");
            return done(false);
        }
        expanded_.clear();
        if (grid_.find_path(cls, from, *goal, grid_scratch_, walk_points_, kGridBudget,
                            plan ? &expanded_ : nullptr)) {
            if (plan) sample_explored(*plan, expanded_, true);
            note("Follows navigable water to the target or its nearest bank.");
            m.route.push_back({from, 0, false});
            for (auto point : walk_points_) {
                point.z = from.z;
                m.route.push_back({point, 0, false});
            }
            return done(true);
        }
        // Bridge decks can interrupt water cells along an authored channel.
        // Never invoke the land vehicle detour or unstuck planner on a failed search.
        const auto start = roads_.nearest(from, true, kRoadReach, m.heading);
        const auto end = roads_.nearest(*goal, true, kMaxOffroad);
        if (!start || !end || !grid_.line_passable(cls, from, start->point) ||
            !grid_.line_passable(cls, end->point, *goal) ||
            !roads_.find_route(*start, *end, road_search_.scratch, road_search_.points, m.heading)) {
            note("No connected water route.");
            return done(false);
        }
        note("Follows a mapped waterway between navigable stretches.");
        m.route.push_back({from, 0, false});
        for (const auto& point : road_search_.points) {
            // Waterways are shared by both classes, but ships cannot
            // inherit a smaller boat's access to shallow water.
            const Vec3 last = m.route.back().position;
            const Vec3 next{point.position.x, point.position.y, from.z};
            const float length = distance_xy(last, next);
            const int steps = std::max(1, static_cast<int>(std::ceil(length / (grid_.cell_size() * 0.5f))));
            for (int i = 1; i <= steps; ++i) {
                const auto q = lerp(last, next, static_cast<float>(i) / static_cast<float>(steps));
                if (!grid_.passable(cls, q.x, q.y) && !grid_.deck_height(q.x, q.y)) {
                    m.route.clear();
                    note("The channel crosses terrain this vessel cannot enter.");
                    return done(false);
                }
            }
            m.route.push_back({next, 0, false});
        }
        m.route.push_back({*goal, 0, false});
        return done(true);
    }
    if (local && direct_ok) {
        note(reverse ? "Clear behind: back directly to the target." : "Nearby target: drive straight.");
        return straight();
    }
    if (direct_ok && roads_.nodes().empty()) {
        note("No road network: drive straight.");
        return straight();
    }
    if (plans_in_background(m)) {
        // Keep the action alive while drive() waits for the real route.
        m.route = {{from, 0, true}, {from, 0, true}};
        submit_plan(m, target, direct_ok, plan);
        stats_.planning_ms += ms_since(t0);
        return true;
    }
    // Distance probes skip detours, lane checks and joining ahead. No live obstacles needed.
    PlanView view = m.id ? plan_view(m) : PlanView{};
    view.road_user = user;
    return done(search_vehicle(m, from, target, direct_ok, plan, view, road_search_));
}

// A street can be drawn down a planted median. Check both strips in short
// sections so the spatial query stays local and follows changes in deck height.
static void mark_divided_roads(Mover& m, const ObstacleSet& obstacles) {
    if (obstacles.empty()) return;
    for (std::size_t i = 0; i + 1 < m.route.size(); ++i) {
        auto& leg = m.route[i];
        if (leg.half_width < m.params.width || leg.lanes.known) continue;
        const Vec3 a = leg.position, b = m.route[i + 1].position;
        const float length = distance_xy(a, b);
        if (length < 1) continue;
        const Vec3 shift = right_of(a, b) * (leg.half_width * 0.5f);
        const float heading = heading_to(a, b);
        const int steps = static_cast<int>(std::min(1024.f, std::ceil(length / 500)));
        for (int j = 0; j < steps; ++j) {
            const Vec3 q = lerp(a, b, (static_cast<float>(j) + 0.5f) / static_cast<float>(steps));
            Obstacle strip{q.x, q.y, length / (2 * static_cast<float>(steps)), m.params.width * 0.5f,
                           heading, q.z + 30, q.z + 150, {}};
            if (!obstacles.blocked(strip)) continue;
            strip.x += shift.x;
            strip.y += shift.y;
            if (!obstacles.blocked(strip)) {
                leg.divided = true;
                break;
            }
        }
    }
}

bool Simulation::search_open_vehicle(Mover& m, Vec3 from, Vec3 target, bool direct_ok, PathPlan* plan,
                                     const PlanView& view, RoadSearch& search, bool not_ahead) const {
    const MoverClass cls = m.params.mover_class;
    const bool water = cls == MoverClass::Boat || cls == MoverClass::Ship;
    std::vector<std::uint32_t> closed;
    auto note = [&](std::string text) {
        if (plan) {
            plan->log.push_back(std::move(text));
        }
    };
    // From the street the vehicle faces along, and preferably on in the way it faces (no U-turn
    // first, no start along a crossing street in the middle of a junction).
    auto start = roads_.nearest(from, water, kRoadReach, m.heading);
    auto goal = roads_.nearest(target, water, 1e9f);
    if (m.id && !m.traffic && !m.chasing && !water) {
        // The nearest street may lie behind the yard's wall and its gate on another one.
        if (start) {
            start = access(m, from, *start, view, plan);
        }
        if (goal) {
            goal = access(m, target, *goal, view, plan);
        }
    }
    search.expanded.clear();
    std::uint32_t not_out = RoadGraph::kNone, not_in = RoadGraph::kNone;
    if (not_ahead && start) {
        const auto& e = roads_.edges()[start->edge];
        const Vec3 along = roads_.nodes()[e.b] - roads_.nodes()[e.a];
        not_out = along.x * std::cos(m.heading) + along.y * std::sin(m.heading) > 0 ? e.b : e.a;
    }
    // Road closures: the search does not take closed edges. An end of the route on one is
    // refused, unless it is at a junction: then the closed edge is not driven along.
    std::vector<std::uint8_t> open_scratch;
    const std::uint8_t user = view.road_user;
    const auto* shut = closures_for(user, from, open_scratch);
    bool goal_shut = false;
    if (shut && start && goal) {
        const auto far_end = [&](const RoadGraph::Place& at) {
            const auto& e = roads_.edges()[at.edge];
            return at.t < 0.5f ? e.b : e.a;
        };
        if ((*shut)[start->edge] & user) {
            not_out = far_end(*start);
        }
        if ((*shut)[goal->edge] & user) {
            goal_shut = on_closed_road(goal->point, *shut, user);
            not_in = far_end(*goal);
        }
    }
    const bool routed = start && goal && !goal_shut &&
                        roads_.find_route(*start, *goal, search.scratch, search.points, m.heading,
                                          plan ? &search.expanded : nullptr, &closed, not_out, not_in,
                                          m.siren_call() || m.chasing ? 2.0f : 8.0f, shut, user);
    if (not_ahead && !routed) {
        return false; // there is no other way
    }
    if (plan) {
        if (!start) {
            note("No " + std::string(water ? "waterway" : "road") + " within " +
                 std::to_string(static_cast<int>(kRoadReach)) + " of the vehicle.");
        } else {
            note("Joins the network " + std::to_string(static_cast<int>(start->distance)) + " units away.");
        }
        if (goal) {
            note("The network's nearest point to the target is " +
                 std::to_string(static_cast<int>(goal->distance)) + " units from it.");
        }
        sample_explored(*plan, search.expanded, false);
        note("Road search expanded " + std::to_string(plan->explored_total) + " nodes.");
    }
    // Only closed roads lead there: no way, rather than one along the verge beside them.
    if (!routed && shut && !direct_ok && start && goal &&
        roads_.find_route(*start, *goal, search.scratch, search.points, m.heading)) {
        note("The only way there is along a closed road: does not go.");
        m.route.clear();
        return false;
    }
    if (!routed) {
        if (!direct_ok || (m.id && !water && !m.traffic &&
                           !sweep_free(m, from, target, view.standing, view.touched))) {
            m.route = {{from, 0, true}, {from, 0, true}};
            detour(m, target, plan, view);
            const bool moved = distance_xy(m.route.back().position, from) > 1;
            // Only vehicles and people shut it in: set off anyway, it gets unstuck on the way.
            if (!moved && view.may_pass && sweep_free(m, from, target, ObstacleSet{}, view.touched)) {
                note("Shut in: drive straight and get unstuck.");
                m.route = {{from, 0, true}, {target, 0, true}};
                return true;
            }
            if (!moved) {
                m.route.clear();
                note("No road route and no way round: the order fails.");
            }
            return moved;
        }
        note("No road route: drive straight.");
        m.route = {{from, 0, true}, {target, 0, true}};
        return true;
    }
    if (plan) {
        for (const auto& point : search.points) {
            plan->raw.push_back(point.position);
        }
    }
    constexpr int kRoadTries = 6;
    for (int attempt = 0;; ++attempt) {
        // Onto the road (if not on it), along it, then off-road to the target if it is
        // close enough to the road and the ground allows; otherwise park at the road's
        // nearest point (docs/legacy/engine.md, "Movement and navigation"). A vehicle beside the
        // road joins it ahead (join_ahead).
        const bool beside = start->distance > 30;
        if (beside) {
            m.route.push_back({from, 0, true});
        }
        for (std::size_t i = 0; i < search.points.size(); ++i) {
            const auto& p = search.points[i];
            // Nodes a few units apart (a crossing split into several, a join's stub) only make the
            // route zigzag in the junction: keep one.
            if (!m.route.empty() && i + 1 < search.points.size() && distance_xy(m.route.back().position, p.position) < 30) {
                continue;
            }
            m.route.push_back({p.position, p.half_width, false});
            LegLanes& lanes = m.route.back().lanes;
            lanes = p.lanes;
            m.route.back().divided = lanes.divided;
            // A unit under way to a call has the bus or emergency lane to itself.
            if (lanes.priority < LegLanes::kNone && (m.siren_call() || m.response != Response::None)) {
                if (!lanes.can_pass()) lanes.passing = lanes.usual;
                lanes.usual = lanes.priority;
            }
        }
        if (m.id && !water) mark_divided_roads(m, static_obstacles_);
        const auto beside_median = [&] {
            if (m.route.size() < 3 || !m.route[1].divided) return false;
            const auto& road = m.route[1];
            const Vec3 right = right_of(road.position, m.route[2].position);
            const Vec3 delta = from - road.position;
            const float across = delta.x * right.x + delta.y * right.y;
            return across > 0 && across <= road.half_width && distance_xy(from, road.position) <= road.half_width;
        };
        if (beside && beside_median()) {
            m.route.erase(m.route.begin());
            note("Already in the lane beside a blocked centre line.");
        } else if (beside && join_ahead(m, view)) {
            note("The road's nearest point is beside or behind: joins it further ahead.");
        }
        if (goal->distance > 30 && goal->distance <= kMaxOffroad && vehicle_line_passable(cls, goal->point, target)) {
            // Turn onto a reserved shoulder gradually. A perpendicular last leg
            // puts the spot inside the turning circle and the car stops in its lane.
            if (m.parking.serial && distance_sq_xy(m.parking.point, target) < 1 &&
                goal->distance <= roads_.edges()[goal->edge].half_width && m.route.size() >= 2) {
                const auto& prev = m.route[m.route.size() - 2];
                const float length = distance_xy(prev.position, goal->point);
                if (prev.half_width > 0 && length > 250) {
                    const float lead = std::min(length * 0.8f, std::max(500.0f, m.params.length * 2));
                    const Vec3 entry = lerp(goal->point, prev.position, lead / length);
                    if (vehicle_line_passable(cls, entry, target)) m.route.back().position = entry;
                }
            }
            m.route.back().ground = true;
            m.route.back().half_width = 0;
            m.route.push_back({target, 0, true});
            note("Leaves the road for the last stretch to the target.");
        } else if (goal->distance > kMaxOffroad) {
            note("The target is more than " + std::to_string(static_cast<int>(kMaxOffroad)) +
                 " off the road: parks at the road's nearest point.");
        } else if (goal->distance > 30) {
            note("The ground to the target is blocked: parks at the road's nearest point.");
        }
        if (m.route.size() < 2) {
            m.route.insert(m.route.begin(), {from, 0, true});
        }
        // Traffic is a snapshot, not a road closure. If it prevents a complete plan,
        // retry the original street route against permanent obstacles before closing an edge.
        std::vector<Waypoint> streets;
        if (!view.vehicles.empty() && !m.traffic && !m.chasing && !water) {
            streets = m.route;
        }
        detour(m, target, plan, view);
        // A narrow pontoon can replace the full road: centre the route over it before a lane
        // offset steers over the edge.
        const bool driven = m.id && !m.traffic && !m.chasing && !water;
        if (driven) centre_over_narrow_decks(m.route, kUsualLane);
        auto in_the_way = clear_road(m, plan, view);
        if (in_the_way && !streets.empty()) {
            note("Retries the street route with live traffic avoidance while driving.");
            m.route = std::move(streets);
            m.next = 1;
            PlanView fixed;
            fixed.here = view.here;
            fixed.touched = view.touched;
            fixed.spent = view.spent;
            detour(m, target, plan, fixed);
            if (driven) centre_over_narrow_decks(m.route, kUsualLane);
            in_the_way = clear_road(m, plan, fixed);
            view.spent = fixed.spent;
        }
        // Setting off to the side or backwards: the turn onto the road is planned round what stands
        // there. Steering found it by trial, shunting against the walls beside the car.
        const auto depart = [&] {
            if (!m.id || m.traffic || m.chasing || water || m.route.size() < 2 || m.route.front().gear != 0) {
                return;
            }
            Vec3 on = m.route[1].position;
            for (std::size_t i = 1; i + 1 < m.route.size() && distance_xy(from, on) < 250 && m.route[i].gear == 0; ++i) {
                on = m.route[i + 1].position;
            }
            if (std::abs(wrap_angle(heading_to(from, on) - m.heading)) > 0.9f) {
                m.next = 1;
                search_recovery(m, plan, view, true);
            }
        };
        if (!in_the_way) {
            depart();
            return true;
        }
        const auto edge = roads_.nearest(*in_the_way, water, kRoadReach);
        constexpr std::uint32_t kEnough = 60000; // poses: about half a second
        if (attempt < kRoadTries && edge && view.spent < kEnough) {
            // Its own street or the target's is blocked one way: the other way along it is left.
            const auto& e = roads_.edges()[edge->edge];
            if (edge->edge == start->edge && search.points.size() > 2) {
                not_out = distance_xy(roads_.nodes()[e.a], search.points[1].position) < 1 ? e.a : e.b;
            } else if (edge->edge == goal->edge && search.points.size() > 2) {
                not_in = distance_xy(roads_.nodes()[e.a], search.points[search.points.size() - 2].position) < 1 ? e.a : e.b;
            } else {
                closed.push_back(edge->edge);
            }
            if (roads_.find_route(*start, *goal, search.scratch, search.points, m.heading, nullptr, &closed,
                                  not_out, not_in, m.siren_call() || m.chasing ? 2.0f : 8.0f, shut, user)) {
                note("No way round there: tries another road.");
                m.route.clear();
                continue;
            }
        }
        // As near as it gets: up to what is in the way.
        std::size_t leg = 0;
        float nearest = 1e30f, at = 0;
        for (std::size_t i = 0; i + 1 < m.route.size(); ++i) {
            const Vec3 a = m.route[i].position, b = m.route[i + 1].position;
            const float length = distance_xy(a, b);
            const float t = length > 1 ? std::clamp(((in_the_way->x - a.x) * (b.x - a.x) +
                                                     (in_the_way->y - a.y) * (b.y - a.y)) / (length * length), 0.0f, 1.0f)
                                       : 0.0f;
            const float d = distance_xy(lerp(a, b, t), *in_the_way);
            if (d < nearest - 1) {
                nearest = d;
                leg = i;
                at = length * t;
            }
        }
        float back = m.params.length * 0.5f + 200;
        while (leg > 0 && at < back) {
            back -= at;
            --leg;
            at = distance_xy(m.route[leg].position, m.route[leg + 1].position);
        }
        if (at - back > 1 && m.route[leg].gear == 0) {
            const Vec3 a = m.route[leg].position, b = m.route[leg + 1].position;
            const Vec3 stop = lerp(a, b, (at - back) / std::max(1.0f, distance_xy(a, b)));
            if (distance_xy(from, stop) > 400 && distance_xy(stop, target) + 200 < distance_xy(from, target)) {
                m.route.resize(leg + 1);
                m.route.push_back({stop, 0, m.route.back().ground});
                note("The way is obstructed and there is no other: goes as near as it can.");
                depart();
                return true;
            }
        }
        note("The way is obstructed and there is no other: does not go.");
        m.route.clear();
        return false;
    }
}

bool Simulation::plan_walk(Mover& m, Vec3 from, Vec3 target) {
    const auto t0 = Clock::now();
    ++stats_.routes_planned;
    // What this walk leads up to: the first action after its own move that is not a turn, pause or
    // animation, which scripts put in between.
    const Action* purpose = nullptr;
    const bool moving = !m.actions.empty() && m.actions.front().type == Action::Type::Move;
    for (std::size_t i = moving ? 1 : 0; i < m.actions.size() && !purpose; ++i) {
        const auto type = m.actions[i].type;
        if (type != Action::Type::TurnTo && type != Action::Type::Wait && type != Action::Type::SwitchAnim) {
            purpose = &m.actions[i];
        }
    }
    // A surface approach can project onto a different floor or the far side
    // of an obstacle. Keep a worker who can already grab the object in place.
    if (moving && purpose && purpose->type == Action::Type::Order &&
        purpose->mode == static_cast<std::uint8_t>(OrderKind::Pull) &&
        within_pull_reach(world_, purpose->other, from) &&
        within_pull_reach(world_, purpose->other, {target.x, target.y, from.z})) {
        m.route = {{from, 0, false}};
        m.next = 1;
        return true;
    }
    // Dive orders queue a normal move first. A diver on land uses the squad
    // terrain class, which would otherwise snap this leg back onto the shore.
    const auto diving = static_cast<std::uint8_t>(WaterAirKind::Dive);
    const bool dive = moving && purpose && purpose->type == Action::Type::WaterAir &&
                      purpose->mode == diving && is_submergible(target);
    // A diver swims on the surface for a drowning victim, and can replan as the casualty drifts.
    // Deep water allows surface travel but only dive sites allow submerging.
    const PersonState* swimmer =
        purpose && purpose->type == Action::Type::Lift ? persons_.find(purpose->other) : nullptr;
    const auto casualty = swimmer && swimmer->drowning() ? world_.slot(swimmer->id) : World::kNoSlot;
    const bool swim = casualty != World::kNoSlot && grid_.passable(MoverClass::Boat, target.x, target.y);
    const MoverClass cls = dive ? MoverClass::Diver : swim ? MoverClass::Boat : m.params.mover_class;
    m.route.clear();
    m.next = 1;
    bool ok = false;
    PathPlan* plan = begin_plan(m, PathPlanner::Walk, from, target);
    auto note = [&](std::string text) {
        if (plan) {
            plan->log.push_back(std::move(text));
        }
    };
    expanded_.clear();
    // Inside a building without an interior mesh the walk grid does not apply: walk straight.
    const bool house_mesh = m.house && interior_houses_.contains(m.house.value) && !nav_mesh_.empty();
    const bool use_grid = !m.house && (dive || swim || nav_mesh_.empty());
    auto goal = use_grid ? grid_.nearest_passable(cls, target, 600) : std::optional<Vec3>{};
    if (m.house && !house_mesh) {
        walk_points_ = {target};
        ok = true;
        note("Inside a building: walk straight.");
    } else if (!use_grid) {
        Vec3 walk_target = target;
        if (house_mesh) {
            walk_target.z = from.z;
        }
        ok = walk_batch_->route(nav_mesh_, m, from, walk_target, *nav_scratch_, walk_points_, /*allow_partial=*/true);
        if (plan) {
            note(ok ? "Detour funnel: " + std::to_string(walk_points_.size()) + " points."
                    : "Detour found no complete walkable path.");
        }
    } else if (goal) {
        if (distance_xy(*goal, target) > grid_.cell_size()) {
            note("The target is not passable: aims " +
                 std::to_string(static_cast<int>(distance_xy(*goal, target))) + " units beside it.");
        }
        // Standing on an obstacle (next to a wall, just out of a building): from the nearest
        // spot people may stand on.
        Vec3 start = from;
        if (!grid_.passable(cls, from.x, from.y)) {
            start = grid_.nearest_passable(cls, from, 1200).value_or(from);
            note("Stands on impassable ground: starts from the nearest passable cell.");
        }
        const bool found = grid_.find_path(cls, start, *goal, grid_scratch_, walk_points_, kGridBudget,
                                           plan ? &expanded_ : nullptr);
        if (plan) {
            sample_explored(*plan, expanded_, true);
            if (found && expanded_.empty()) {
                note("The target is in line of sight: no search needed.");
            } else {
                note("Grid A* expanded " + std::to_string(plan->explored_total) + " cells (budget " +
                     std::to_string(kGridBudget) + ").");
            }
            if (found && !expanded_.empty()) {
                for (const std::uint32_t cell : grid_scratch_.cells) {
                    Vec3 at = grid_.cell_center(cell);
                    at.z = ground_height(at.x, at.y);
                    plan->raw.push_back(at);
                }
                note("Shortened by line of sight: " + std::to_string(grid_scratch_.cells.size()) +
                     " cells to " + std::to_string(walk_points_.size()) + " points.");
            } else if (!found) {
                note(expanded_.size() >= kGridBudget ? "The search ran out of its budget."
                                                     : "No path: the target is cut off.");
            }
        }
        if (found) {
            if (distance_xy(start, from) > 1) {
                walk_points_.insert(walk_points_.begin(), start);
            }
            ok = true;
        }
    }
    if (!ok && use_grid && grid_.empty()) {
        walk_points_ = {target};
        ok = true;
        note("No navigation data: walk straight.");
    }
    if (!goal && use_grid) {
        note("No passable cell within 600 units of the target.");
    }
    if (ok) {
        const bool on_ground = !swim && !m.house;
        m.route.push_back({from, 0, on_ground});
        for (std::size_t i = 0; i < walk_points_.size(); ++i) {
            Vec3 p = walk_points_[i];
            if (!m.house) {
                p.z = swim ? world_.position(casualty).z : ground_height(p.x, p.y);
            } else if (house_mesh && i + 1 == walk_points_.size()) {
                if (const auto snapped = nav_mesh_.nearest_passable(cls, p, 60, *nav_scratch_)) {
                    p.z = snapped->z;
                }
            }
            m.route.push_back({p, 0, on_ground});
        }
    }
    const double ms = ms_since(t0);
    stats_.planning_ms += ms;
    end_plan(plan, m, ok, ms);
    return ok;
}

void Simulation::plan_path(Mover& m, const MapPath& path) {
    const Vec3 pos = world_.position(m.slot);
    const std::size_t n = path.points.size();
    const bool forward = m.path_direction > 0;
    if (!m.actions.empty() && m.actions.front().assigned_track) {
        m.route.clear();
        for (std::size_t i = 0; i < n; ++i) {
            m.route.push_back({path.points[forward ? i : n - 1 - i], 0, false});
        }
        if (n && path.mode == 2) m.route.push_back(m.route.front());
        m.next = 1;
        Action& run = m.actions.front();
        // Keep driving beyond the last point until the rear cars clear the map.
        for (const auto& train : freeplay_.trains) {
            if (train.run == run.serial) {
                m.route.push_back({train.exit, 0, false});
                break;
            }
        }
        // What drifts on the water is already where the current finds it. Trains and staged
        // actors start at the track entrance.
        const auto* drifter = persons_.find(m.id);
        const auto run_class = m.params.mover_class;
        const bool afloat = run_class == MoverClass::Boat || run_class == MoverClass::Ship ||
                            (drifter && drifter->drowning());
        const bool stored = (world_.flags(m.slot) & (kHidden | kUnplaced)) ||
                            (!grid_.empty() && !grid_.cell_at(pos.x, pos.y));
        if (run.phase == 0 && (!afloat || stored)) {
            if (n) place(m, m.route.front().position);
            run.phase = 1;
        } else {
            run.phase = 1;
            // Join the nearest stretch (also when resumed after an inserted action).
            float best = std::numeric_limits<float>::max();
            for (std::size_t i = 0; i + 1 < m.route.size(); ++i) {
                const Vec3 a = m.route[i].position, d = m.route[i + 1].position - a;
                const float length2 = d.x * d.x + d.y * d.y;
                const float t = length2 > 0
                    ? std::clamp(((pos.x - a.x) * d.x + (pos.y - a.y) * d.y) / length2, 0.0f, 1.0f)
                    : 0.0f;
                const float distance = distance_xy(pos, a + d * t);
                if (distance < best) {
                    best = distance;
                    m.next = static_cast<std::uint32_t>(i + 1);
                }
            }
        }
        return;
    }
    const bool authored_lane = m.vehicle_like() && !path.lane.empty();
    const auto point = [&](std::size_t i) {
        return authored_lane ? path.vehicle_point(i, forward) : path.points[i];
    };
    std::size_t nearest = 0;
    for (std::size_t i = 1; i < n; ++i) {
        if (distance_sq_xy(pos, point(i)) < distance_sq_xy(pos, point(nearest))) {
            nearest = i;
        }
    }
    m.route.clear();
    m.route.push_back({pos, 0, false});
    // Scripted patrols can run entirely outside the terrain. Do not project
    // such segments onto the map edge, even if a nearby polygon is available.
    const auto off_map = [&](Vec3 a, Vec3 b) {
        const auto origin = grid_.origin();
        return std::max(a.x, b.x) < origin.x || std::max(a.y, b.y) < origin.y ||
               std::min(a.x, b.x) >= origin.x + static_cast<float>(grid_.width()) * grid_.cell_size() ||
               std::min(a.y, b.y) >= origin.y + static_cast<float>(grid_.height()) * grid_.cell_size();
    };
    const bool loop = path.mode == 2;
    const auto count = loop ? n : (forward ? n - nearest : nearest + 1);
    // A vehicle already level with the nearest point or past it, and beside the path (spawned
    // in its lane), joins the line where it is. A leg sideways to that point is never passed:
    // the vehicle flips to and fro on it where it stands.
    std::size_t first = 0;
    if (m.vehicle_like() && count > 1) {
        const Vec3 a = point(nearest), b = point((nearest + (forward ? 1 : n - 1)) % n);
        const float dx = b.x - a.x, dy = b.y - a.y, len = std::hypot(dx, dy);
        if (len > 1) {
            const float along = ((pos.x - a.x) * dx + (pos.y - a.y) * dy) / len;
            const float beside = std::abs((pos.x - a.x) * dy - (pos.y - a.y) * dx) / len;
            if (along > -50 && along < len && beside < 600) {
                m.route.front().position = lerp(a, b, std::max(along, 0.0f) / len);
                first = loop ? 0 : 1; // a loop already starts with the point after the nearest
            }
        }
    }
    const auto* person = m.vehicle_like() ? nullptr : persons_.find(m.id);
    const bool escape = (person && (person->role == PersonRole::Gangster || person->fleeing)) ||
                        (!m.actions.empty() && m.actions.front().type == Action::Type::Flee);
    unsigned missed = 0;
    for (std::size_t k = first; k < count; ++k) {
        const auto offset = loop ? k + 1 : k;
        Vec3 to = point((nearest + (forward ? offset : n - offset)) % n);
        const Vec3 from = m.route.back().position;
        // Escape paths can end far beyond the playable area. Route to the exit
        // on its boundary rather than drawing a straight line through the last block.
        if (escape && !loop && k + 1 == count && !grid_.empty()) {
            const auto inside = [&](Vec3 p) {
                const auto cell = grid_.cell_at(p.x, p.y);
                return cell && grid_.open_type(*cell) != NavGrid::kOutside;
            };
            if (inside(from) && !inside(to)) {
                Vec3 end = from;
                for (int step = 0; step < 20; ++step) {
                    const Vec3 mid = lerp(end, to, 0.5f);
                    if (inside(mid)) end = mid;
                    else to = mid;
                }
                to = end;
            }
        }
        // Preserve authored points and heights on clear stretches. A path can join
        // from far away or cross a wall added since the path was drawn.
        const bool house_mesh = m.house && interior_houses_.contains(m.house.value) && !nav_mesh_.empty();
        if (m.vehicle_like() || (m.house && !house_mesh) || (!escape && nav_mesh_.empty()) || off_map(from, to) ||
            walk_clear(m, from, to)) {
            const std::size_t leg = nearest + offset; // ends at this point
            if (m.vehicle_like() && forward && leg > 0 && leg - 1 < path.limits.size()) {
                LegLanes& lanes = m.route.back().lanes; // driven as drawn: only the limit and where to overtake
                lanes.known = true;
                lanes.left_hand = left_hand_;
                lanes.limit = path.limits[leg - 1];
                const float pass = leg - 1 < path.passes.size() ? path.passes[leg - 1] : 0;
                lanes.passing = pass != 0 ? pass : LegLanes::kNone;
            }
            m.route.push_back({to, 0, false});
            missed = 0;
            continue;
        }
        const bool reached =
            nav_mesh_.empty()
                ? grid_.find_path(m.params.mover_class, from, to, grid_scratch_, walk_points_, kGridBudget)
                : walk_batch_->route(nav_mesh_, m, from, to, *nav_scratch_, walk_points_);
        if (!reached) {
            // A waypoint can project into a closed courtyard. Try rejoining
            // beyond it from the last reachable point, never skip the end.
            if (k + 1 < count && ++missed <= 3) {
                continue;
            }
            if (escape) {
                // A failed escape must not cross a wall or report a successful map exit.
                m.route.clear();
                m.next = 0;
                return;
            }
            // No way round: the path is authored, so walk it as drawn. Dropping the route
            // left many of the base game's pedestrians standing where they start.
            m.route.push_back({to, 0, false});
            missed = 0;
            continue;
        }
        missed = 0;
        for (auto walk_point : walk_points_) {
            m.route.back().ground = !m.house;
            if (!m.house) {
                walk_point.z = ground_height(walk_point.x, walk_point.y);
            }
            m.route.push_back({walk_point, 0, false});
        }
    }
    m.next = 1;
    if (m.vehicle_like() && !authored_lane) {
        set_path_lanes(m.route);
        mark_divided_roads(m, static_obstacles_);
    }
    if (PathPlan* plan = begin_plan(m, PathPlanner::MapPath, pos, m.route.back().position)) {
        plan->log.push_back("Follows the map path \"" + path.name + "\" from its nearest point.");
        end_plan(plan, m, true, 0);
    }
}

// Fallback for paths without authored offsets. A
// segment that lies on a street's centre line gets the street's width (the lane
// offset comes from it). A path drawn off the centre is followed as drawn.
void Simulation::set_path_lanes(std::vector<Waypoint>& route) const {
    for (std::size_t i = 0; i + 1 < route.size(); ++i) {
        const Vec3 a = route[i].position, b = route[i + 1].position;
        if (distance_xy(a, b) < 1) {
            continue;
        }
        const Vec3 mid = (a + b) * 0.5f;
        const auto on = roads_.nearest(mid, false, 400);
        if (!on) {
            continue;
        }
        const RoadEdge& e = roads_.edges()[on->edge];
        const Vec3 ea = roads_.nodes()[e.a], eb = roads_.nodes()[e.b];
        const Vec3 along{eb.x - ea.x, eb.y - ea.y, 0}, dir{b.x - a.x, b.y - a.y, 0};
        const float cos_angle = std::abs(along.x * dir.x + along.y * dir.y) /
                                std::max(1e-3f, std::hypot(along.x, along.y) * std::hypot(dir.x, dir.y));
        if (on->distance < e.half_width * 0.3f && cos_angle > 0.9f) {
            route[i].half_width = e.half_width;
        }
    }
}

// --- Movement -------------------------------------------------------------------

namespace {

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
        const Vec3 p = world_.position(v.slot);
        const auto cx = static_cast<std::uint32_t>(static_cast<std::int32_t>(std::floor(p.x / kVehicleCell)) + 1024);
        const auto cy = static_cast<std::uint32_t>(static_cast<std::int32_t>(std::floor(p.y / kVehicleCell)) + 1024);
        vehicle_cells_.emplace_back((cy << 16) | (cx & 0xffff), i);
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
        return ground_height(x, y);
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

bool Simulation::vessel_must_wait(Mover& m, Vec3 to, float old_heading) {
    if (!m.collides) return false;
    const Vec3 from = world_.position(m.slot);
    const Obstacle now = vehicle_box(from, old_heading, m.params);
    const Obstacle next = vehicle_box(to, m.heading, m.params);
    ObjectId blocker;
    const auto check = [&](const SpatialIndex::Entry& e) {
        if (world_.flags(e.slot) & (kHidden | kInVehicle | kInHouse | kUnplaced)) return;
        const auto index = world_.mover_index(e.slot);
        if (index == World::kNoSlot) return;
        const Mover& other = world_.movers()[index];
        const auto cls = other.params.mover_class;
        if (other.id == m.id || (cls != MoverClass::Boat && cls != MoverClass::Ship) || other.loaded_on ||
            other.vehicle || !other.collides || tows(m, other.id)) return;
        const Obstacle body = mover_box(world_.position(e.slot), other);
        if (body.z_max <= next.z_min || body.z_min >= next.z_max || !overlaps(next, body)) return;
        // Hulls that already overlap may part, never press further together.
        if (overlaps(now, body) && overlap_depth(next, body) <= overlap_depth(now, body)) return;
        if (!blocker || other.id < blocker) blocker = other.id;
    };
    const auto& index = world_.spatial();
    const float range = std::hypot(next.half_length, next.half_width) +
                        std::max(200.f, index.max_reach(SpatialGroup::Vehicle));
    index.for_box(SpatialGroup::Vehicle, to.x - range, to.y - range, to.x + range, to.y + range, check);

    // The one it gave up waiting for: pass it until the hulls are clear.
    if (m.ghost_time > 0) {
        m.ghost_time = std::max(0.0f, m.ghost_time - dt_);
        if (blocker == m.ghost_through) {
            m.ghost_time = std::max(m.ghost_time, dt_);
            return false;
        }
    }
    if (!blocker) {
        m.blocker = kNoObject;
        m.blocked_time = 0;
        return false;
    }
    m.blocker = blocker;
    m.blocked_time += dt_;
    if (m.blocked_time < kVesselWait) return true;
    // Two vessels meeting head on would both wait for ever.
    m.ghost_through = blocker;
    m.ghost_time = dt_;
    m.blocked_time = 0;
    return false;
}

bool Simulation::drive(Mover& m) {
    m.running = false;
    if (m.planning) {
        m.speed = 0; // its route is still being searched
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
        const float speed = m.object_path_speed > 0 ? m.object_path_speed : m.params.max_speed;
        m.speed = track ? speed : std::min(speed, std::max(m.speed, 0.f) + m.params.acceleration * dt_);
        float remaining = m.speed * dt_;
        const float old_heading = m.heading;
        const auto old_next = m.next;
        while (m.next < r.size()) {
            const Vec3 to = r[m.next].position;
            const float length = distance_xy(pos, to);
            if (length > 0) m.heading = heading_to(pos, to);
            if (length > remaining) {
                pos = lerp(pos, to, remaining / length);
                break;
            }
            pos = to;
            remaining -= length;
            ++m.next;
        }
        if (afloat && !track && vessel_must_wait(m, pos, old_heading)) {
            m.speed = 0;
            m.heading = old_heading;
            m.next = old_next;
            return false;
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
    // Sideways grip: the speed a curve allows is sqrt(grip * radius). A chase drives harder.
    const float own_grip = m.handling.corner_grip > 0 ? m.handling.corner_grip : kGrip;
    const float grip = chasing ? own_grip * (kChaseGrip / kGrip) : own_grip;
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
    auto offset_point = [&](std::size_t seg, float t) { // seg: index of the segment's first point
        const Vec3 a = r[seg].position, b = r[seg + 1].position;
        const Vec3 q = lerp(a, b, t);
        return q + right_of(a, b) * (r[seg].lane_distance(lane) + m.lane_offset);
    };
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
    const Vec3 end = offset_point(r.size() - 2, 1);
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
    // The lane ahead as a curve: the lane lines of two legs meet where they cross (on a right
    // turn before the junction's middle, on a left turn after it), and each corner is rounded
    // with the vehicle's turning circle, so it starts turning before the corner instead of
    // running on to the middle of the junction and swinging round from there. It reaches at
    // least the braking distance, so the speed for the curves on it is known in time.
    LanePath lane_path;
    const float lane_reach = std::max(look + 3 * turn_radius + 600, brake + 300);
    std::size_t lane_last = seg; // the last route point the lane curve went round
    {
        auto put = [&](Vec3 q) { lane_path.put(q); };
        Vec3 last = offset_point(seg, t_now);
        put(last);
        float along = 0;
        for (std::size_t k = seg + 1;
             k < stop && along < lane_reach && lane_path.n + 12 < LanePath::kMax; ++k) {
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
            const Vec3 at = offset_point(stop - 1, 1);
            put(at);
            if (stop + 1 < r.size()) {
                const float on = std::isfinite(r[stop].heading) ? r[stop].heading
                                                                : heading_to(r[stop - 1].position, r[stop].position);
                put(at + Vec3{std::cos(on), std::sin(on), 0} * 600.0f);
            }
        }
    }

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
        float remaining = following_path ? distance_xy(pos, offset_point(seg, 1)) : lane_path.length();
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

    if (stop + 1 < r.size() && !following_path) { // slow enough to begin the manoeuvre
        float rest = distance_xy(pos, offset_point(seg, 1));
        for (std::size_t k = seg + 1; k < stop && rest < brake; ++k) {
            rest += distance_xy(r[k].position, r[k + 1].position);
        }
        const float begin = r[stop].gear < 0 ? 60.0f : 300.0f;
        corner_limit = std::min(corner_limit, std::sqrt(begin * begin + 2 * decel * rest));
    }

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
    // Stuck just short of the goal (the spot is taken, a queue ahead): give up there,
    // it counts as arrived, rather than wait, shunt or push through.
    if (!following_path && m.jam_time > kGiveUpTime && m.ghost_time <= 0 &&
        to_end < std::clamp(p.length * 1.5f, kGiveUpMin, kGiveUpMax)) {
        m.speed = 0;
        m.reverse_time = 0;
        m.jam_time = 0;
        return true;
    }
    // The way on lies behind (out of a parking space, a turn on the road): a three-point turn,
    // backing up with the nose swinging round, instead of a wide loop.
    // A player's vehicle side-on to its route (a "T") does the same.
    const bool ordered = (is_player_unit(m.id) && !chasing && !following_path) || evading;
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
            const Vec3 ahead = lane_path.direction_at(along + std::clamp(v * 0.12f, 10.0f, 120.0f));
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

        // Speed: top speed, less for sharp steering, corners, the end, and vehicles ahead.
        float target = top * std::clamp(1 - std::abs(steer) / (chasing ? 2.2f : 1.6f), chasing ? 0.25f : 0.15f, 1.0f);
        if (std::abs(err) > (chasing ? 1.5f : 1.2f)) {
            target = std::min(target, 60.0f); // nearly behind: slow, so it turns on the spot or backs up
        }
        target = std::min(target, corner_limit);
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
        m.speed = m.speed < target ? std::min(target, m.speed + accel * dt)
                                   : std::max(target, m.speed - decel * dt);
    }

    // Hardly moving (backing up counts as not moving: shunting is no progress).
    if (std::abs(m.speed) < 100 || m.reverse_time > 0) {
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

bool Simulation::walk_clear(const Mover& m, Vec3 from, Vec3 to) const {
    const auto cls = m.params.mover_class;
    return nav_mesh_.empty() ? grid_.empty() || grid_.line_passable(cls, from, to)
                             : nav_mesh_.line_passable(cls, from, to, *nav_scratch_);
}

std::optional<Vec3> Simulation::walk_aim(Mover& m, Vec3 pos) {
    // The box nobody walks a straight way through, and where the way round turns. The first is
    // inside what outside_vehicles keeps a walker out of, at a corner too, so a walker is never
    // inside it; the sizes are fixed, so a step along a way does not change which way is shortest.
    constexpr float kBlock = 12, kCorner = 22, kReached = 8;
    constexpr float kGiveUp = 20; // seconds of going round before going straight through
    constexpr std::size_t kMost = 6;
    if (m.house || vehicle_cells_.empty()) {
        return std::nullopt;
    }
    // NPCs look every fourth tick, staggered, and keep their corner in between.
    const bool npc = m.traffic || !is_player_unit(m.id);
    if (npc && (tick_ + m.id.value) % 4 != 0) {
        if (!m.avoiding) {
            return std::nullopt;
        }
        if (distance_xy(pos, m.avoid) > kReached && walk_clear(m, pos, m.avoid)) {
            return m.avoid;
        } // at the corner: look now
    }
    const float elapsed = dt_ * (npc ? 4.0f : 1.0f);
    m.avoiding = false;
    auto& r = m.route;
    struct Box {
        Vec3 centre;
        float c, s, hl, hw;
        Vec3 local(Vec3 q) const {
            return {(q.x - centre.x) * c + (q.y - centre.y) * s, -(q.x - centre.x) * s + (q.y - centre.y) * c, 0};
        }
        float outside(Vec3 q) const {
            const Vec3 l = local(q);
            return std::max(std::abs(l.x) - hl, std::abs(l.y) - hw);
        }
        // Whether the straight way from p to q goes through the box grown by `margin`.
        bool blocks(Vec3 p, Vec3 q, float margin) const {
            const Vec3 a = local(p), b = local(q);
            float t0 = 0, t1 = 1;
            for (const auto& [from, d, half] : {std::array<float, 3>{a.x, b.x - a.x, hl + margin},
                                                std::array<float, 3>{a.y, b.y - a.y, hw + margin}}) {
                if (std::abs(d) < 1e-4f) {
                    if (std::abs(from) >= half) {
                        return false;
                    }
                    continue;
                }
                float u = (-half - from) / d, v = (half - from) / d;
                if (u > v) {
                    std::swap(u, v);
                }
                t0 = std::max(t0, u);
                t1 = std::min(t1, v);
            }
            return t0 < t1 - 1e-3f;
        }
    };
    std::array<Box, kMost> boxes;
    std::size_t count = 0;
    for_each_vehicle_near(pos, [&](const Mover& o) {
        const Vec3 op = world_.position(o.slot);
        if (count == kMost || std::abs(op.z - pos.z) > 300 ||
            distance_xy(pos, op) > o.params.length * 0.5f + 350) {
            return;
        }
        const Box box{op, std::cos(o.heading), std::sin(o.heading), o.params.length * 0.5f,
                      o.params.width * 0.5f};
        // A route point under the vehicle is passed over; the last one is where it is going.
        while (m.next + 1 < r.size() && box.outside(r[m.next].position) < kCorner &&
               walk_clear(m, pos, r[m.next + 1].position)) {
            ++m.next;
        }
        boxes[count++] = box;
    });
    const Vec3 goal = r[m.next].position;
    // Going to a vehicle (its door, someone in it) or already in it: that one is no obstacle.
    std::size_t kept = 0;
    for (std::size_t k = 0; k < count; ++k) {
        if (boxes[k].outside(pos) > kBlock && boxes[k].outside(goal) > kBlock + 1) {
            boxes[kept++] = boxes[k];
        }
    }
    count = kept;
    const auto clear = [&](Vec3 p, Vec3 q) {
        for (std::size_t k = 0; k < count; ++k) {
            if (boxes[k].blocks(p, q, kBlock)) {
                return false;
            }
        }
        return true;
    };
    std::optional<Vec3> aim;
    if (!clear(pos, goal)) {
        // The shortest way over the boxes' corners (Dijkstra; at most 4 * kMost + 2 points).
        std::array<Vec3, 4 * kMost + 2> node{};
        std::size_t n = 0;
        node[n++] = pos;
        node[n++] = goal;
        for (std::size_t k = 0; k < count; ++k) {
            const Box& b = boxes[k];
            for (const float sx : {-1.0f, 1.0f}) {
                for (const float sy : {-1.0f, 1.0f}) {
                    const float x = sx * (b.hl + kCorner), y = sy * (b.hw + kCorner);
                    const Vec3 q{b.centre.x + x * b.c - y * b.s, b.centre.y + x * b.s + y * b.c, pos.z};
                    // The vehicle can move away mid-detour. Keep a clear return
                    // to the route even if this corner becomes the last one.
                    bool free = walk_clear(m, q, goal);
                    for (std::size_t other = 0; other < count && free; ++other) {
                        free = boxes[other].outside(q) > kBlock;
                    }
                    if (free) {
                        node[n++] = q;
                    }
                }
            }
        }
        std::array<float, 4 * kMost + 2> cost;
        std::array<std::size_t, 4 * kMost + 2> from{};
        std::array<bool, 4 * kMost + 2> done{};
        cost.fill(1e30f);
        cost[0] = 0;
        for (;;) {
            std::size_t best = n;
            for (std::size_t k = 0; k < n; ++k) {
                if (!done[k] && cost[k] < 1e30f && (best == n || cost[k] < cost[best])) {
                    best = k;
                }
            }
            if (best == n || best == 1) {
                break;
            }
            done[best] = true;
            for (std::size_t k = 1; k < n; ++k) {
                const float c = cost[best] + distance_xy(node[best], node[k]);
                if (!done[k] && c < cost[k] && clear(node[best], node[k]) &&
                    walk_clear(m, node[best], node[k])) {
                    cost[k] = c;
                    from[k] = best;
                }
            }
        }
        if (cost[1] < 1e30f) {
            // The first point of the way that is not where the walker stands.
            std::array<std::size_t, 4 * kMost + 2> way{};
            std::size_t length = 0;
            for (std::size_t k = 1; k != 0; k = from[k]) {
                way[length++] = k;
            }
            while (length > 1 && distance_xy(pos, node[way[length - 1]]) <= kReached &&
                   walk_clear(m, pos, node[way[length - 2]])) {
                --length;
            }
            if (way[length - 1] != 1) {
                aim = node[way[length - 1]];
            }
        }
    }
    m.avoid_time = std::max(0.0f, m.avoid_time + (aim ? elapsed : -0.5f * elapsed));
    if (m.avoid_time > kGiveUp) {
        m.avoid_time = std::min(m.avoid_time, kGiveUp * 1.5f); // boxed in: straight on for a while
        return std::nullopt;
    }
    if (aim) {
        m.avoid = *aim;
        m.avoiding = true;
    }
    return aim;
}

Vec3 Simulation::past_people(const Mover& m, Vec3 pos, Vec3 next) const {
    constexpr float kApart = 45;
    // NPCs pass through each other: a crowd is many, and it shows little.
    if (m.house || m.traffic || !is_player_unit(m.id)) {
        return next;
    }
    const float step = distance_xy(pos, next);
    if (step < 0.01f) {
        return next;
    }
    const Vec3 forward{(next.x - pos.x) / step, (next.y - pos.y) / step, 0};
    const auto cx = static_cast<std::int32_t>(std::floor(pos.x / kVehicleCell)) + 1024;
    const auto cy = static_cast<std::int32_t>(std::floor(pos.y / kVehicleCell)) + 1024;
    float push = 0;
    const auto& movers = world_.movers();
    for (std::int32_t dy = -1; dy <= 1; ++dy) {
        for (std::int32_t dx = -1; dx <= 1; ++dx) {
            const std::uint32_t key =
                (static_cast<std::uint32_t>(cy + dy) << 16) | (static_cast<std::uint32_t>(cx + dx) & 0xffff);
            auto it = std::lower_bound(people_cells_.begin(), people_cells_.end(), std::pair{key, 0u});
            for (; it != people_cells_.end() && it->first == key; ++it) {
                const Mover& o = movers[it->second];
                if (o.id == m.id || o.id == m.linked || o.linked == m.id) {
                    continue;
                }
                const Vec3 rel = world_.position(o.slot) - next;
                const float ahead = rel.x * forward.x + rel.y * forward.y;
                const float side = rel.x * forward.y - rel.y * forward.x; // + on the right
                if (ahead > 0 && ahead < kApart && std::abs(side) < kApart) {
                    push = side >= 0 ? -1.0f : 1.0f; // head on: to the left, both of them
                }
            }
        }
    }
    const Vec3 aside{next.x + forward.y * push * step * 0.7f, next.y - forward.x * push * step * 0.7f, next.z};
    if (push != 0 && walk_clear(m, pos, aside) &&
        (m.next >= m.route.size() || walk_clear(m, aside, m.route[m.next].position))) {
        return aside;
    }
    return next;
}

Vec3 Simulation::outside_vehicles(const Mover& m, Vec3 from, Vec3 next) const {
    constexpr float kRadius = 18; // a walker is round: it slides round a vehicle's corners
    // In a house, or given up on going round: straight on, so nobody stays stuck for good.
    if (m.house || m.route.empty() || vehicle_cells_.empty() || m.avoid_time > 20) {
        return next;
    }
    const Vec3 goal = m.route.back().position;
    for_each_vehicle_near(next, [&](const Mover& o) {
        const Vec3 op = world_.position(o.slot);
        if (std::abs(op.z - next.z) > 300) {
            return;
        }
        const float c = std::cos(o.heading), s = std::sin(o.heading);
        const float hl = o.params.length * 0.5f, hw = o.params.width * 0.5f;
        const auto local = [&](Vec3 q) {
            return Vec3{(q.x - op.x) * c + (q.y - op.y) * s, -(q.x - op.x) * s + (q.y - op.y) * c, 0};
        };
        const auto outside = [&](Vec3 q) { return std::max(std::abs(q.x) - hl, std::abs(q.y) - hw); };
        // Going to this vehicle (its door, someone in it), or already in it: let through.
        if (outside(local(goal)) < kRadius + 10 || outside(local(from)) < 0) {
            return;
        }
        Vec3 q = local(next);
        const float cx = std::clamp(q.x, -hl, hl), cy = std::clamp(q.y, -hw, hw);
        const float dx = q.x - cx, dy = q.y - cy;
        const float d = std::sqrt(dx * dx + dy * dy);
        if (d >= kRadius) {
            return;
        }
        if (d > 0.01f) {
            q = {cx + dx / d * kRadius, cy + dy / d * kRadius, 0};
        } else if (hl - std::abs(q.x) < hw - std::abs(q.y)) {
            q.x = std::copysign(hl + kRadius, q.x);
        } else {
            q.y = std::copysign(hw + kRadius, q.y);
        }
        const Vec3 out{op.x + q.x * c - q.y * s, op.y + q.x * s + q.y * c, next.z};
        if (walk_clear(m, from, out) &&
            (m.next >= m.route.size() || walk_clear(m, out, m.route[m.next].position))) {
            next = out;
        }
    });
    return next;
}

bool Simulation::walk(Mover& m, float factor) {
    auto& r = m.route;
    if (r.size() < 2 || m.next >= r.size()) {
        m.speed = 0;
        return true;
    }
    if (!freeplay_.trains.empty() && waits_at_crossing(m)) {
        m.speed = 0;
        return false;
    }
    if (!crossings_.empty() && waits_at_kerb(m, world_.position(m.slot))) {
        m.speed = 0;
        return false;
    }
    Vec3 pos = world_.position(m.slot);
    const MoverParams& p = m.params;
    const float dt = dt_;
    const bool run = factor >= 1 && runs_now(m);
    m.running = run || factor > 1; // fleeing, chasing or catching up can request a faster pace
    if (run) {
        factor = std::max(factor, setup_.behaviour.run_factor);
    }
    if (m.equipment == model::kEquipShears || m.equipment == model::kEquipChainsaw) {
        factor *= 0.75f;
    }
    if (m.pulling) {
        factor *= 0.5f;
    }
    m.speed = std::min(p.max_speed * factor, m.speed + p.acceleration * dt);
    float step = m.speed * dt;
    const Vec3 began = pos;
    const auto original_next = m.next;
    if (const auto aim = walk_aim(m, pos)) {
        // Round a vehicle: towards its corner, the route point waits.
        const float d = distance_xy(pos, *aim);
        if (d > 0.01f) {
            const float err = wrap_angle(heading_to(pos, *aim) - m.heading);
            m.heading = wrap_angle(m.heading + std::clamp(err, -p.turn_rate * dt, p.turn_rate * dt));
            const float t = std::min(1.0f, step / d);
            pos.x += (aim->x - pos.x) * t;
            pos.y += (aim->y - pos.y) * t;
        }
        step = -1;
    }
    // Walk through as many route points as this step reaches.
    while (step >= 0 && m.next < r.size()) {
        const Vec3 target = r[m.next].position;
        const float d = distance_xy(pos, target);
        if (d > 0.01f) {
            const float desired = heading_to(pos, target);
            const float err = wrap_angle(desired - m.heading);
            m.heading = wrap_angle(m.heading + std::clamp(err, -p.turn_rate * dt, p.turn_rate * dt));
        }
        if (step < d) {
            const float t = step / d;
            pos.x += (target.x - pos.x) * t;
            pos.y += (target.y - pos.y) * t;
            break;
        }
        step -= d;
        pos.x = target.x;
        pos.y = target.y;
        ++m.next;
    }
    pos = outside_vehicles(m, began, past_people(m, began, pos));
    if (!freeplay_.trains.empty() && grid_.rail_gate_blocks(p.mover_class, pos) &&
        !grid_.rail_gate_blocks(p.mover_class, began) && waits_at_crossing(m, pos)) {
        m.next = original_next;
        m.speed = 0;
        return false;
    }
    const std::size_t seg = std::min<std::size_t>(m.next, r.size() - 1) - 1;
    if (r[seg].ground) {
        pos.z = ground_height(pos.x, pos.y);
    } else {
        const Vec3 a = r[seg].position, b = r[seg + 1].position;
        const float len = distance_xy(a, b);
        pos.z = len > 0 ? a.z + (b.z - a.z) * std::clamp(distance_xy(a, pos) / len, 0.0f, 1.0f) : b.z;
    }
    place(m, pos);
    world_.set_rotation(m.slot, rotation_z(m.heading));
    world_.set_flags(m.slot, world_.flags(m.slot) | kUpright);
    if (m.next >= r.size()) {
        m.speed = 0;
        return true;
    }
    return false;
}

void Simulation::cross_house(Mover& m, Action& a) {
    const bool entering = a.type == Action::Type::EnterHouse;
    if (!entering) {
        if (!m.house) { // already outside: the rest of the order stands
            m.speed = 0;
            finish_action(m, false);
            return;
        }
        if (!a.other) {
            a.other = m.house;
        }
    }
    const ObjectId house = a.other;
    const auto fail = [&] {
        // The rest of the route assumes the person reached the opposite side.
        m.speed = 0;
        while (m.actions.size() > 1 && (m.actions[1].type == Action::Type::Move ||
               m.actions[1].type == Action::Type::EnterHouse || m.actions[1].type == Action::Type::LeaveHouse)) {
            remove_finished_action(m, 1, false);
        }
        finish_action(m, false);
    };
    if (!house || !world_.exists(house) || (entering && m.house) || (!entering && house != m.house)) return fail();
    const auto* u = unit(house);
    const auto* d = u ? u->entrance_door() : nullptr;
    const Vec3 here = world_.position(m.slot);
    const auto done = [&] {
        m.house = entering ? house : kNoObject;
        m.house_entry = entering ? HouseEntry::Door : HouseEntry::Assigned;
        const auto flags = world_.flags(m.slot);
        world_.set_flags(m.slot, entering ? flags | kInHouse : flags & ~kInHouse);
        finish_action(m, true);
    };
    // Getting out never strands anybody: where there is no walking through the door (no ground
    // entrance, put inside by a script far from it), they appear outside it at once.
    const auto leave_at_once = [&] {
        if (auto out = door_point(house, model::DoorUse::None, here, true)) {
            out->z = ground_height(out->x, out->y);
            world_.set_position(m.slot, *out);
        }
        done();
    };
    if (entering && in_basket(m)) {
        leave_basket(m);
        if (const auto inside = door_point(house, model::DoorUse::None, here, true, -60))
            world_.set_position(m.slot, *inside);
    } else if (!d) {
        return done(); // nothing to walk through (a plain house): only the membership changes
    } else {
        if (!u->has_ground_entrance()) return entering ? fail() : leave_at_once();
        const auto& doors = world_.house_state(house).doors;
        const auto it = doors.find(d->id);
        const bool locked = it != doors.end() && it->second.second;
        if (locked && entering) return fail(); // from inside, a locked door still lets people out
        const float gap = entering ? 60.0f : -60.0f;
        const auto start = house_door_point(house, d->id, gap);
        const auto end = house_door_point(house, d->id, -gap);
        if (!start || !end) return entering ? fail() : leave_at_once();
        if (!a.phase) {
            const float reach = (entering ? 50 : 100) + world_.radius_xy(m.slot);
            if (distance_xy(here, *start) > reach) return entering ? fail() : leave_at_once();
            // The exterior grid can mark the entire interior as a building obstacle.
            // Try nearby points on the same side, reserving each walker's destination.
            const Vec3 axis = *end - *start;
            const Vec3 side = Vec3{-axis.y, axis.x, 0} * (kPersonSpacing / std::max(1.0f, length_xy(axis)));
            const auto free = [&](Vec3 spot) {
                if (!entering) {
                    const auto cls = m.params.mover_class;
                    if (nav_mesh_.empty()) {
                        if (!grid_.empty() && !grid_.passable(cls, spot.x, spot.y)) return false;
                    } else if (nav_mesh_.speed(cls, spot.x, spot.y, *nav_scratch_) <= 0) {
                        return false;
                    }
                }
                for (const Mover& o : world_.movers()) {
                    if (o.id == m.id || o.id == m.linked || o.vehicle ||
                        (world_.flags(o.slot) & (kHidden | kInVehicle | kCarried))) continue;
                    const bool crossing = !o.actions.empty() && o.actions.front().type == a.type &&
                                          o.actions.front().other == house && !o.route.empty();
                    if (!crossing && o.house != (entering ? house : kNoObject)) continue;
                    const Vec3 at = crossing ? o.route.back().position : world_.position(o.slot);
                    if (distance_xy(at, spot) < kPersonSpacing) return false;
                }
                return true;
            };
            const auto cross = [&](Vec3 spot) {
                if (!entering) spot.z = ground_height(spot.x, spot.y);
                m.route = {{here}, {spot}};
                m.next = 1;
                a.phase = 1;
                a.timer = 0.25f;
                if (!locked) set_house_door(house, d->id, true, false);
            };
            for (int shift : {0, 1, -1, 2, -2}) {
                const Vec3 spot = *end + side * static_cast<float>(shift);
                if (!free(spot)) continue;
                cross(spot);
                break;
            }
            if (!a.phase) {
                // Every spot is taken: wait for room, and rather stand close than drop the order.
                m.speed = 0;
                a.timer += dt_;
                if (a.timer < kDoorwayWait) return;
                cross(*end);
            }
        }
        a.timer -= dt_;
        if (a.timer > 0 || !walk(m, 1)) return;
        // A non-squad person does not keep the roof off, so update_roofs() will not close
        // the door it opened to cross; close it here unless a squad member is inside.
        if (!reveals_house(m) && !locked && it != doors.end() && it->second.first &&
            !world_.house_state(house).ceiling_hidden) {
            const bool revealed = std::ranges::any_of(world_.movers(), [&](const Mover& o) {
                return o.house == house && reveals_house(o);
            });
            if (!revealed) set_house_door(house, d->id, false, false);
        }
    }
    done();
}

void Simulation::update(Mover& m) {
    // Objects picked up ride along with the carrier (a vehicle's load is placed in tick()).
    if (!m.vehicle_like()) {
        for (const ObjectId o : m.carried_objects) {
            if (const std::uint32_t os = world_.slot(o); os != World::kNoSlot) {
                world_.set_position(os, world_.position(m.slot));
            }
        }
    }
    if (m.loaded_on) { // on a flatbed, a trailer or a crane hook: it cannot act
        m.actions.clear();
        m.route.clear();
        m.next = 0;
        m.speed = 0;
        return;
    }
    const bool released = !m.actions.empty() && m.actions.front().type == Action::Type::Order &&
                          m.actions.front().mode == static_cast<std::uint8_t>(OrderKind::RedirectCar);
    if (m.halted_time > 0 && !released) { // a policeman holds it: it stands, its actions wait
        m.halted_time -= dt_;
        m.speed = 0;
        m.idle_time = 0;
        return;
    }
    if (m.actions.empty() && m.sustained) {
        resume_sustained(m); // nothing to walk to (any more): the kept action takes the front
    }
    if (m.actions.empty()) {
        if (m.speed != 0) {
            m.speed = 0;
        }
        return;
    }
    Action& a = m.actions.front();
    const bool basket_work = a.type == Action::Type::Ladder || a.type == Action::Type::Extinguish ||
                             a.type == Action::Type::Cool || a.type == Action::Type::TurnBase ||
                             a.type == Action::Type::EnterHouse || (a.type == Action::Type::Arrest && a.mode == 1);
    if (m.vehicle && a.type != Action::Type::LeaveVehicle && a.type != Action::Type::Wait &&
        a.type != Action::Type::DeleteOwner && a.type != Action::Type::SwitchAnim &&
        a.type != Action::Type::ExecuteCommand && a.type != Action::Type::ShowHide && a.type != Action::Type::Heal &&
        !(basket_work && in_basket(m))) {
        // Inside a vehicle: only getting out, waiting, animating, going away, treating a patient
        // in there (the Heal start checks that).
        finish_action(m, false);
        return;
    }
    if (!m.vehicle_like() && a.type != Action::Type::LeaveVehicle && a.type != Action::Type::Wait &&
        a.type != Action::Type::DeleteOwner && a.type != Action::Type::SwitchAnim &&
        a.type != Action::Type::ShowHide) {
        if (const PersonState* p = persons_.find(m.id);
            p && (p->injured || p->carried_by || p->led_by || p->arrest_by || p->gave_up > 0)) {
            // SendDog queues the handler's release and the dog's search together. The dog
            // may tick first, while it is still walking at heel.
            if (a.type == Action::Type::DogSearch && p->led_by) {
                const Mover* handler = world_.mover(p->led_by);
                if (handler && !handler->actions.empty() &&
                    handler->actions.front().type == Action::Type::Release) {
                    return;
                }
            }
            finish_action(m, false); // lying injured, carried, held or given up: no walking, no work
            return;
        }
    }
    if (m.sustained) {
        sustained_step(m); // beside the walk (the queue holds only walking while one is kept)
    }
    if (!a.started) {
        if (mission_running() && !a.pre_checked) return; // a new front since mission_pre_actions()
        a.started = true;
        if (!start_action(m, a)) {
            finish_action(m, false);
            return;
        }
    }
    a.has_run = true;
    switch (a.type) {
    case Action::Type::GetEquipment:
    case Action::Type::RemoveEquipment:
    case Action::Type::UseEquipment:
    case Action::Type::CheckFreeConnector:
    case Action::Type::TurnBase:
        equipment_step(m, a);
        break;
    case Action::Type::Cool:
        cool_step(m, a);
        break;
    case Action::Type::EquipWeapon:
    case Action::Type::Shoot:
    case Action::Type::FistFight:
    case Action::Type::Throw:
    case Action::Type::PrepareAim:
    case Action::Type::AimEnd:
        violence_step(m, a);
        break;
    case Action::Type::WaterAir:
        water_air_step(m, a);
        break;
    case Action::Type::Move:
    case Action::Type::MoveWithHose:
        // Only followers need to check for a vacancy. Stagger the checks, and
        // never restart a search merely because a passing car occupies the spot.
        if (m.parking.trailing && m.parking.serial == a.serial && !m.planning &&
            (tick_ + m.id.value) % 10 == 0) {
            const auto next = parking_slot(m, a);
            const auto along = [&](Vec3 p) {
                const Vec3 delta = p - a.target;
                return std::abs(delta.x * m.parking.direction.x + delta.y * m.parking.direction.y);
            };
            if (along(next.point) + 50 < along(m.parking.point)) {
                m.parking = next;
                if (!plan_move(m, next.point)) {
                    finish_action(m, false);
                    break;
                }
            }
        }
        if (m.params.mover_class == MoverClass::Airplane ? fly(m, a)
            : m.vehicle_like()                          ? drive(m)
                                                        : walk(m, m.sustained ? kKeptActionWalk : 1.0f)) {
            if (a.type == Action::Type::Move && a.mode == kRoadEntry) {
                // Keep one action and its original destination across both legs.
                a.mode = 0;
                m.parking = parking_slot(m, a);
                if (!plan_move(m, m.parking.point)) finish_action(m, false);
            } else {
                finish_action(m, true);
            }
        }
        break;
    case Action::Type::Fly: {
        if (a.phase == kFlightStarting || a.phase == kFlightStopping) {
            a.timer -= dt_;
            if (a.timer > 0) break;
            if (a.phase == kFlightStopping) {
                finish_action(m, true);
                break;
            }
            a.phase = kFlightCruising;
        }
        const auto role = vehicle_type(m.id);
        const bool helicopter = is_service_helicopter(role) || role == model::vehicle_type::kTvHeli;
        if (helicopter && a.land && a.phase == kFlightCruising) {
            const auto at = world_.position(m.slot);
            if (distance_xy(at, a.target) <= 1) {
                m.speed = 0;
                const Vec3 site{at.x, at.y, landing_height(at)};
                if (at.z <= site.z + 1) {
                    finish_action(m, true);
                    break;
                }
                a.timer = 0;
                const auto fits = [&](float heading) {
                    return helicopter_pose_clear(m, site, heading, MoverClass::HeliLanding);
                };
                // The script supplies a fallback axis. Keep the approach heading
                // when it fits. Otherwise try the nearer end of that axis first.
                a.phase = kFlightDescending;
                if (a.value >= 0 && !fits(m.heading)) {
                    const float error = std::abs(wrap_angle(a.value - m.heading));
                    if (error > kPi / 2) a.value = wrap_angle(a.value + kPi);
                    if (!fits(a.value)) a.value = wrap_angle(a.value + kPi);
                    if (fits(a.value)) a.phase = kFlightTurning;
                }
            }
        }
        if (a.phase == kFlightTurning) {
            const float error = wrap_angle(a.value - m.heading);
            const float turn = kHeliLandingTurn * dt_;
            const float next = wrap_angle(m.heading + std::clamp(error, -turn, turn));
            if (!helicopter_pose_clear(m, world_.position(m.slot), next, MoverClass::Airplane)) {
                auto higher = world_.position(m.slot);
                higher.z += kClimbRate * dt_;
                if (higher.z <= landing_height(higher) + 2 * kFlyHeight &&
                    helicopter_pose_clear(m, higher, m.heading, MoverClass::Airplane)) {
                    place(m, higher);
                    a.timer = 0;
                } else if ((a.timer += dt_) >= kGiveUpTime) {
                    finish_action(m, false);
                }
                break;
            }
            a.timer = 0;
            m.heading = next;
            world_.set_rotation(m.slot, rotation_z(m.heading));
            if (std::abs(error) <= turn) a.phase = kFlightDescending;
            break;
        }
        if (!fly(m, a)) break;
        if (a.phase == kFlightDescending) {
            a.phase = kFlightStopping;
            a.timer = rotor_wait(unit(m.id), role, false, setup_.compat.rotor_animations);
        } else {
            finish_action(m, a.phase != kFlightGoAround);
        }
        break;
    }
    case Action::Type::EnterHouse:
    case Action::Type::LeaveHouse:
        cross_house(m, a);
        break;
    case Action::Type::PutInVehicle: {
        if (!walk(m, 1)) {
            break;
        }
        Mover* v = world_.mover(a.other);
        const ObjectId pid = a.subject ? a.subject : m.linked;
        Mover* p = world_.mover(pid);
        const std::uint32_t ps = world_.slot(pid);
        if (!v || !p || ps == World::kNoSlot || world_.kind(ps) != ObjectKind::Person || p->vehicle ||
            p->vehicle_like() || v->transports.size() >= v->max_transports ||
            distance_xy(world_.position(m.slot), world_.position(v->slot)) > v->params.length * 0.5f + 200) {
            finish_action(m, false);
            break;
        }
        put_in_transport(*v, pid);
        if (m.linked == pid) {
            m.linked = kNoObject;
        }
        finish_action(m, true);
        break;
    }
    case Action::Type::ReturnToBase: {
        bool there = true;
        if (const auto exit = departure_point(setup_, m.params.mover_class)) {
            if (m.params.mover_class == MoverClass::Airplane) {
                Action fly_to = a;
                fly_to.target = *exit;
                fly_to.land = false;
                there = fly(m, fly_to);
            } else {
                there = m.vehicle_like() ? drive(m) : walk(m, 1);
            }
        }
        if (there) {
            // A load may have caught fire again on the road. Keep the tow vehicle
            // here until the fire is out instead of deleting a burning load.
            for (const ObjectId load : m.carried_objects) {
                if (freeplay_.breakdowns.contains(load) && fire_.is_burning(load)) {
                    finish_action(m, false);
                    return;
                }
            }
            finish_action(m, true);
        }
        break;
    }
    case Action::Type::DeleteOwner:
        if (a.mode == 1) {
            a.value -= dt_;
            if (a.value > 0) break;
        }
        finish_action(m, true);
        break;
    case Action::Type::SwitchAnim:
        // Replacing a walk must not leave the legs moving throughout the clip or its following wait.
        if (world_.kind(m.slot) == ObjectKind::Person) m.speed = 0;
        if (a.mode == 1) { // InterruptAnim: shown while it is at the front (write_snapshot)
            if (a.phase == 0) {
                a.phase = 1;
                ++m.anim_serial;
            }
            a.value -= dt_;
            if (a.value <= 0) {
                finish_action(m, true);
            }
            break;
        }
        m.animation = a.path;
        if (world_.kind(m.slot) != ObjectKind::Person) {
            auto& st = world_.edit_anim_state(m.id);
            st.animation = animation_name(a.path);
            st.started = time();
            st.time = 0;
            st.has_time = false;
            st.playing = true;
        }
        ++m.anim_serial;
        finish_action(m, true);
        break;
    case Action::Type::ShowHide: {
        const std::uint32_t f = world_.flags(m.slot);
        world_.set_flags(m.slot, a.value != 0 ? f | kHidden : f & ~kHidden);
        set_in_pathfinder(m.id, a.value == 0);
        if (a.value != 0) {
            deselect_all(m.slot);
        }
        finish_action(m, true);
        break;
    }
    case Action::Type::LightOn: {
        // **likely**: the work light of any vehicle; a flying unit's is its searchlight.
        LightState& l = world_.edit_lights(m.id);
        l.work = a.value != 0;
        if (m.params.mover_class == MoverClass::Airplane) {
            l.searchlight = l.work;
        }
        finish_action(m, true);
        break;
    }
    case Action::Type::Flee:
        if (walk(m, 2.2f)) {
            finish_action(m, true);
        }
        break;
    case Action::Type::FollowPath: {
        if (m.path_paused) break;
        if (a.path_speed_step != 0) {
            float current = m.params.max_speed;
            if (a.assigned_track && m.object_path_speed > 0) current = m.object_path_speed;
            if (a.path_stopped) current = 0;
            const float next = current + a.path_speed_step;
            const bool reached = a.path_speed_step > 0 ? next >= a.path_speed_target : next <= a.path_speed_target;
            a.value = reached ? a.path_speed_target : next;
            if (reached) a.path_speed_step = 0;
            a.path_stopped = a.value == 0;
            if (a.assigned_track) m.object_path_speed = a.value;
            else if (!a.path_stopped) m.params.max_speed = a.value;
        }
        if (a.path_stopped) {
            m.speed = 0;
            break;
        }
        if (!((m.vehicle_like() || a.assigned_track) ? drive(m) : walk(m, 1))) {
            break;
        }
        const MapPath& path = paths_[a.path];
        if (path.mode == 2 || path.mode == 3) {
            if (path.mode == 3) {
                m.path_direction = static_cast<std::int8_t>(-m.path_direction);
                a.mode = static_cast<std::uint8_t>(m.path_direction > 0 ? cmd::PathDirection::Forward
                                                                      : cmd::PathDirection::Backward);
            }
            plan_path(m, path); // round again, or back
            if (m.route.empty()) {
                finish_action(m, false);
            }
        } else {
            finish_action(m, true);
        }
        break;
    }
    case Action::Type::ContaminationByObject:
        contamination_step(m, a);
        break;
    case Action::Type::Wait:
        if (world_.kind(m.slot) == ObjectKind::Person) m.speed = 0;
        a.value -= dt_;
        if (a.value <= 0) {
            finish_action(m, true);
        }
        break;
    case Action::Type::RotateTarget: {
        Mover* target = world_.mover(a.other);
        if (!target) {
            finish_action(m, false);
            break;
        }
        // Keep the remaining turn on the action so an interrupted turn can resume.
        const bool done = a.value <= dt_;
        const Vec3 delta = done ? a.target : a.target * (dt_ / a.value);
        Mat3 r = world_.rotation(target->slot);
        const auto turn = [&](int i, int j, float angle) {
            if (angle == 0) return;
            const float c = std::cos(angle), s = std::sin(angle);
            for (int k = 0; k < 3; ++k) {
                const float x = r.m[i][k], y = r.m[j][k];
                r.m[i][k] = c * x - s * y;
                r.m[j][k] = s * x + c * y;
            }
        };
        turn(1, 2, delta.x);
        turn(2, 0, delta.y);
        turn(0, 1, delta.z);
        // A scripted transform can orient a newly placed vehicle in a tight bay.
        // Intermediate poses need not be driveable (unlike TurnTo).
        target->heading = heading_of(r);
        world_.set_rotation(target->slot, r);
        const auto flags = world_.flags(target->slot);
        world_.set_flags(target->slot, r.m[2][2] > 0.999f ? flags | kUpright : flags & ~kUpright);
        a.target = a.target - delta;
        a.value -= dt_;
        if (done) finish_action(m, true);
        break;
    }
    case Action::Type::TurnTo: {
        if (world_.kind(m.slot) == ObjectKind::Person) m.speed = 0;
        const float err = wrap_angle(heading_to(world_.position(m.slot), a.target) - m.heading);
        const float rate = m.vehicle_like() ? 1.5f : m.params.turn_rate;
        const float heading = wrap_angle(m.heading + std::clamp(err, -rate * dt_, rate * dt_));
        const Vec3 at = world_.position(m.slot);
        if (a.mode == 0 && m.ground_vehicle() && collides(m, at, at, heading)) {
            finish_action(m, false);
            break;
        }
        m.heading = heading;
        world_.set_rotation(m.slot, rotation_z(m.heading));
        world_.set_flags(m.slot, world_.flags(m.slot) | kUpright);
        if (std::abs(err) < 0.02f) {
            finish_action(m, true);
        }
        break;
    }
    case Action::Type::EnterVehicle: {
        if (!walk(m, 1)) {
            break;
        }
        const ObjectId vehicle_id = a.other;
        Mover* v = world_.mover(vehicle_id);
        const std::uint32_t vs = world_.slot(vehicle_id);
        if (!v || vs == World::kNoSlot) {
            finish_action(m, false);
            break;
        }
        const float reach = v->params.length * 0.5f + 200;
        if (distance_xy(world_.position(m.slot), world_.position(vs)) > reach) {
            if (++a.tries > 3) { // the vehicle drove off
                finish_action(m, false);
            } else {
                a.started = false;
            }
            break;
        }
        PersonState* me = persons_.find(m.id);
        if (me && is_dekon(vehicle_id) && (me->contamination || me->carrying || me->leading)) {
            const bool boarded = board_dekon(*v, m, *me);
            finish_action(m, boarded);
            break;
        }
        const ObjectId carried = me ? me->carrying : kNoObject;
        if (v->passengers.size() >= v->max_passengers ||
            (carried && v->transports.size() >= v->max_transports)) {
            finish_action(m, false);
            break;
        }
        if (carried) { // the person carried goes into a transport place (a stretcher)
            put_in_transport(*v, carried);
            // A paramedic team still carries its patient on the stretcher inside: BFERF's
            // VCmdHospital asks a passenger IsCarryingPerson and reads its "...injured.e4p"
            // (likely, docs/legacy/animations.md "Paramedic team"). LeaveVehicle keeps the pair together.
            PersonState* team = persons_.find(m.id);
            PersonState* patient = persons_.find(carried);
            if (team && patient && team->paramedic_team) {
                team->carrying = carried;
                patient->carried_by = m.id;
            }
        }
        swing_door(*v, world_.position(m.slot), uses_rear_door(m));
        v->passengers.push_back(m.id);
        m.vehicle = vehicle_id;
        m.house = kNoObject;
        m.speed = 0;
        world_.set_flags(m.slot, (world_.flags(m.slot) | kHidden | kInVehicle) & ~kInHouse);
        world_.set_position(m.slot, world_.position(vs));
        events_.push_back(event::EnteredVehicle{m.id, vehicle_id});
        finish_action(m, true);
        break;
    }
    case Action::Type::LeaveVehicle:
        finish_action(m, true); // done when it started
        break;
    case Action::Type::Extinguish:
        extinguish_step(m, a);
        break;
    case Action::Type::OperatePump:
    case Action::Type::CoupleHose:
    case Action::Type::UncoupleHose:
        water_step(m, a);
        break;
    case Action::Type::Heal:
        heal_step(m, a);
        break;
    case Action::Type::Lift:
        lift_step(m, a);
        break;
    case Action::Type::UnloadPerson: {
        const PersonState* me = persons_.find(m.id);
        if (me && me->paramedic_team && me->carrying) {
            if (!a.phase) {
                a.phase = 1;
                a.timer = 0.8f;
                m.speed = 0;
                return;
            }
            a.timer -= dt_;
            if (a.timer > 0) {
                return;
            }
        }
        drop_carried(m);
        finish_action(m, true);
        break;
    }
    case Action::Type::Arrest:
        arrest_step(m, a);
        break;
    case Action::Type::Release:
        if (a.mode == 1) {
            auto* patient = world_.mover(m.stretcher_patient);
            if (!patient || patient->vehicle != m.id ||
                vehicle_type(m.id) != model::vehicle_type::kThwRescueHeli ||
                !helicopter_on_ground(*this, m.id)) {
                finish_action(m, false);
                break;
            }
            Vec3 spot = world_.position(m.slot) + rotate(world_.rotation(m.slot), {33, -55, 35});
            spot = grid_.nearest_passable(MoverClass::Civilian, spot, 50).value_or(spot);
            spot.z = landing_height(spot);
            if ((!grid_.empty() && !grid_.passable(MoverClass::Civilian, spot.x, spot.y)) ||
                std::abs(spot.z - world_.position(m.slot).z) > 50) {
                finish_action(m, false);
                break;
            }
            patient->vehicle = kNoObject;
            m.stretcher_patient = kNoObject;
            world_.set_position(patient->slot, spot);
            const auto flags = world_.flags(patient->slot) & ~(kHidden | kInVehicle | kUnplaced);
            world_.set_flags(patient->slot, flags);
            events_.push_back(event::LeftVehicle{patient->id, m.id});
        } else {
            release_led(m, true);
        }
        finish_action(m, true);
        break;
    case Action::Type::CallDog:
        call_dog_step(m, a);
        break;
    case Action::Type::DogSearch:
        if (m.next < m.route.size() && !walk(m, 1)) {
            break;
        }
        m.route.clear();
        m.next = 0;
        finish_action(m, true);
        break;
    case Action::Type::Order:
        order_step(m, a);
        break;
    case Action::Type::Pursue:
        pursue_step(m, a);
        break;
    case Action::Type::Evade:
        evade_step(m, a);
        break;
    case Action::Type::Ladder:
        ladder_step(m, a);
        break;
    case Action::Type::MoveToPoint:
        glide_step(m, a);
        break;
    case Action::Type::ExecuteCommand:
        finish_action(m, true);
        break;
    case Action::Type::Scene: // scene.cpp ends it
        m.speed = 0;
        break;
    case Action::Type::Custom:
        custom_step(m, a);
        break;
    }
}

void Simulation::extinguish_step(Mover& m, Action& a) {
    if (a.auto_extinguish) {
        const Hose* hose = m.vehicle_like() ? nullptr : hose_of(m.id);
        const float reach = m.vehicle_like() ? fire_.params().cannon_range
                            : hose && hose->size != HoseSize::None ? nozzle_reach(*hose)
                                                                  : hand_reach(fire_.params(), hose);
        const auto fire = fire_.fire(a.fire);
        const Vec3 at = world_.position(m.slot);
        if (!can_auto_extinguish(m) || !fire || !fire->burning || !world_.exists(a.other) ||
            (world_.flags(world_.slot(a.other)) & kHidden) ||
            distance_xy(at, fire->position) > reach ||
            !line_of_sight(world_, at, fire->position)) {
            finish_action(m, true);
            return;
        }
        a.target = fire->position;
    }
    if (static_cast<ExtinguishMode>(a.mode) == ExtinguishMode::Air) {
        if (!fly(m, a)) return;
    } else if (water_attack(m, a)) {
        return;
    }
    // Still on the way into reach.
    if (m.next < m.route.size()) {
        const bool there = m.vehicle_like() ? drive(m) : walk(m, 1);
        if (!there) {
            return;
        }
        m.route.clear();
        m.next = 0;
    }
    const auto mode = static_cast<ExtinguishMode>(a.mode);
    const auto agent = static_cast<Agent>(std::min<std::uint8_t>(a.agent, kAgentCount - 1));
    const Vec3 pos = world_.position(m.slot);
    if (mode == ExtinguishMode::Air) {
        events_.push_back(event::AirDrop{a.target});
        const float drop = a.value > 0.0f ? a.value : fire_.params().air_drop_litres;
        fire_.extinguish_area(a.target, fire_.params().air_radius, agent, drop, fire_events_);
        if (fire_.params().agents_enabled < 0.5f || fire_.params().agents[static_cast<std::size_t>(agent)].cools >= 0.5f) {
            weather_.wet_area(a.target.x, a.target.y, fire_.params().air_radius, drop); // a load of water
        }
        finish_action(m, true);
        return;
    }
    if (!a.fire && !world_.exists(a.other)) {
        finish_action(m, false);
        return;
    }
    // Keep cooling what was put out but could flare up again. When agents are off,
    // every agent behaves as cooling Class-A water.
    const bool agent_cools =
        fire_.params().agents_enabled < 0.5f || fire_.params().agents[static_cast<std::size_t>(agent)].cools >= 0.5f;
    const bool need = fire_.needs_extinguish(a.fire ? kNoObject : a.other, a.fire, agent_cools);
    if (!need) {
        finish_action(m, true);
        return;
    }
    // A hose that is not connected gives no water.
    if (!draw_water(m)) {
        finish_action(m, false);
        return;
    }
    // Face the fire, then deliver.
    if (!m.vehicle_like()) {
        m.heading = heading_to(pos, a.target);
        world_.set_rotation(m.slot, rotation_z(m.heading));
        world_.set_flags(m.slot, world_.flags(m.slot) | kUpright);
    }
    m.speed = 0;
    const float energy = mode == ExtinguishMode::Cannon ? 25.0f
                       : fire_.original() && (m.equipment & model::kEquipFireExtinguisher) ? 12.5f
                                                                                          : 20.0f;
    const float fallback = mode == ExtinguishMode::Cannon && !fire_.original()
                               ? fire_.params().legacy_cannon_flow
                               : energy * fire_.params().legacy_flow_per_energy;
    const float rate = a.value > 0.0f ? a.value : fallback;
    bool burning = a.fire ? fire_.fire(a.fire).value_or(FireSystem::FireInfo{}).heat_release > 0.0f
                          : fire_.is_burning(a.other);
    add_jet(m, mode, agent, rate, a.target, burning);
    fire_.extinguish(a.fire ? kNoObject : a.other, a.fire, agent, rate * dt_, &pos, m.id, fire_events_);
}

void Simulation::take_fire_events() {
    for (auto& e : fire_events_) {
        // A destroyed vehicle stops moving, turns off its lights and ejects/injures anyone inside.
        if (const auto* dest = std::get_if<event::Destroyed>(&e)) {
            const std::uint32_t vs = world_.slot(dest->object);
            if (vs != World::kNoSlot && world_.kind(vs) == ObjectKind::Vehicle) {
                world_.edit_lights(dest->object) = LightState{};
                if (Mover* m = world_.mover(dest->object)) {
                    if (m->sustained) {
                        end_sustained(*m, false);
                    }
                    m->actions.clear();
                    m->route.clear();
                    m->next = 0;
                    m->speed = 0;
                    const Vec3 vpos = world_.position(vs);
                    std::vector<ObjectId> inside;
                    inside.insert(inside.end(), m->passengers.begin(), m->passengers.end());
                    inside.insert(inside.end(), m->transports.begin(), m->transports.end());
                    m->passengers.clear();
                    m->transports.clear();
                    if (m->stretcher_patient) {
                        inside.push_back(m->stretcher_patient);
                        m->stretcher_patient = kNoObject;
                    }
                    for (const ObjectId pid : inside) {
                        if (Mover* pm = world_.mover(pid)) {
                            pm->vehicle = kNoObject;
                            world_.set_flags(pm->slot, world_.flags(pm->slot) & ~(kHidden | kInVehicle | kUnplaced));
                            Vec3 spot = grid_.nearest_passable(pm->params.mover_class, vpos, 200).value_or(vpos);
                            spot.z = ground_height(spot.x, spot.y);
                            world_.set_position(pm->slot, spot);
                            events_.push_back(event::LeftVehicle{pid, dest->object});
                        }
                        persons_.damage_source() = {true, {}, static_cast<std::uint8_t>(DamageCause::Fire)};
                        persons_.injure(pid, InjuryReason::Fire, person_events_);
                        persons_.damage_source() = {};
                    }
                }
            }
        }
        // A collapsed building loses its standing walls. Separately placed
        // rubble owns its own footprint and can be cleared independently.
        if (const auto* collapse = std::get_if<event::Collapsed>(&e)) {
            auto obstacle = walk_obstacles_.extract(collapse->object.value);
            if (obstacle && obstacle.mapped().in) {
                wait_for_routes();
                for (const auto& r : obstacle.mapped().rects) {
                    update_walk_grid(grid_, r, false);
                    nav_mesh_.remove_obstacle(r);
                }
            }
        }
        // A person the fire system brings down is injured (life drains from now on).
        if (const auto* inj = std::get_if<event::Injured>(&e)) {
            const InjuryReason reason = inj->cause == InjuryCause::Shock || inj->cause == InjuryCause::Blast
                                            ? InjuryReason::Energy
                                            : InjuryReason::Fire;
            constexpr std::array<DamageCause, 4> kCauses{DamageCause::Fire, DamageCause::Smoke, DamageCause::Shock,
                                                         DamageCause::Blast}; // by InjuryCause
            DamageSource source = fire_.harm(inj->object);
            source.hit = true;
            source.continuous = false;
            source.cause = static_cast<std::uint8_t>(kCauses[static_cast<std::size_t>(inj->cause)]);
            persons_.damage_source() = source;
            persons_.injure(inj->object, reason, person_events_);
            persons_.damage_source() = {};
            if (hooks_.has(HookKind::Injure)) {
                if (const PersonState* p = persons_.find(inj->object); p && !p->injured) {
                    fire_.stand_up(inj->object); // a hook kept them on their feet
                    continue;
                }
            }
        }
        std::visit([&](auto& ev) { events_.push_back(ev); }, e);
    }
    fire_events_.clear();
    take_person_events();
}

void Simulation::take_person_events() {
    if (!person_events_.empty()) check_water_jobs();
    for (auto& e : person_events_) {
        // Who goes down stops what it was doing and lets go of whom it carried.
        if (const auto* inj = std::get_if<event::PersonInjured>(&e)) {
            if (Mover* m = world_.mover(inj->object)) {
                arrest_interrupted(*m);
                if (m->sustained) {
                    end_sustained(*m, false);
                }
                if (!m->vehicle) {
                    m->actions.clear();
                    m->route.clear();
                    m->next = 0;
                    m->speed = 0;
                }
                drop_carried(*m);
            }
        }
        std::visit([&](auto& ev) { events_.push_back(ev); }, e);
    }
    person_events_.clear();
}

// --- Casualties -------------------------------------------------------------------

void Simulation::add_person(ObjectId id, const std::string& prototype, const model::PersonTraits* traits,
                            bool squad) {
    const auto it = setup_.units.find(lower_ascii(prototype));
    const model::PersonPrototype* proto =
        it != setup_.units.end() && it->second.person ? &*it->second.person : nullptr;
    persons_.add(id, proto, traits, squad);
    if (auto* person = persons_.find(id)) {
        if (traits) person->message_group = traits->message_group;
        refresh_witness(*person);
    }
    if (proto && !proto->paramedic_team && !proto->rescue_dog &&
        (it->second.type == kDoctorPersonType || world_.find_command(world_.slot(id), "Heal") ||
         contains_listed(setup_.compat, "person_doctor_prototypes", prototype))) {
        if (auto* p = persons_.find(id); p && p->role == PersonRole::Squad) {
            p->auto_heal_distance = kPersonReach;
        }
    }
}

bool Simulation::being_treated(ObjectId person) const {
    const PersonState* p = persons_.find(person);
    return p && persons_.being_treated(*p, tick_);
}

void Simulation::drop_carried(Mover& carrier) {
    PersonState* me = persons_.find(carrier.id);
    if (!me || !me->carrying) {
        return;
    }
    const ObjectId pid = me->carrying;
    me->carrying = kNoObject;
    if (carrier.linked == pid) {
        carrier.linked = kNoObject;
    }
    PersonState* p = persons_.find(pid);
    const std::uint32_t ps = world_.slot(pid);
    if (!p || ps == World::kNoSlot) {
        return;
    }
    p->carried_by = kNoObject;
    const Vec3 at = world_.position(carrier.slot);
    Vec3 spot = at + Vec3{std::cos(carrier.heading), std::sin(carrier.heading), 0} * kPutDown;
    if (Mover* pm = world_.mover(pid)) {
        if (auto q = grid_.nearest_passable(pm->params.mover_class, spot, 200)) {
            spot = *q;
        }
        pm->heading = carrier.heading;
    }
    spot.z = ground_height(spot.x, spot.y);
    world_.set_position(ps, spot);
    world_.set_rotation(ps, rotation_z(carrier.heading));
    world_.set_flags(ps, world_.flags(ps) & ~kCarried);
}

void Simulation::put_in_transport(Mover& v, ObjectId person) {
    Mover* p = world_.mover(person);
    const std::uint32_t ps = world_.slot(person);
    if (!p || ps == World::kNoSlot) {
        return;
    }
    if (PersonState* st = persons_.find(person); st && st->carried_by) {
        if (PersonState* carrier = persons_.find(st->carried_by)) {
            carrier->carrying = kNoObject;
        }
        if (Mover* cm = world_.mover(st->carried_by); cm && cm->linked == person) {
            cm->linked = kNoObject;
        }
        st->carried_by = kNoObject;
    }
    if (PersonState* st = persons_.find(person); st && st->led_by) {
        if (Mover* om = world_.mover(st->led_by)) {
            release_led(*om, false); // stays arrested, sits in the car
        }
    }
    v.transports.push_back(person);
    p->vehicle = v.id;
    p->house = kNoObject;
    p->actions.clear();
    p->route.clear();
    p->next = 0;
    p->speed = 0;
    world_.set_flags(ps, (world_.flags(ps) | kHidden | kInVehicle) & ~(kInHouse | kCarried));
    world_.set_position(ps, world_.position(v.slot));
    events_.push_back(event::EnteredVehicle{person, v.id});
}

void Simulation::heal_step(Mover& m, Action& a) {
    if (m.next < m.route.size()) { // still walking up
        if (!walk(m, 1)) {
            return;
        }
        m.route.clear();
        m.next = 0;
    }
    PersonState* t = persons_.find(a.other);
    const Mover* tm = world_.mover(a.other);
    const std::uint32_t ts = world_.slot(a.other);
    // In the same vehicle: the patient on its stretcher, the doctor beside it.
    const bool together = tm && m.vehicle && tm->vehicle == m.vehicle;
    if (!t || ts == World::kNoSlot || t->dead || (!together && (t->carried_by || (tm && tm->vehicle)))) {
        finish_action(m, false);
        return;
    }
    const bool keep_alive = a.mode != 0;
    if ((!t->injured && !t->wounded_squad() && t->bleeding <= 0) || (t->injured && t->stable && !keep_alive)) {
        finish_action(m, true); // done: back to full life (or health), the bleeding stopped
        return;
    }
    if (together) {
        persons_.treat(*t, m.id, keep_alive, tick_);
        return;
    }
    const Vec3 pos = world_.position(m.slot), tp = world_.position(ts);
    if (distance_xy(pos, tp) > kPersonReach * 1.5f) {
        if (++a.tries > 3) {
            finish_action(m, false);
        } else {
            a.started = false; // walk up again
        }
        return;
    }
    m.speed = 0;
    m.heading = heading_to(pos, tp);
    world_.set_rotation(m.slot, rotation_z(m.heading));
    world_.set_flags(m.slot, world_.flags(m.slot) | kUpright);
    persons_.treat(*t, m.id, keep_alive, tick_);
}

bool Simulation::has_blocked_person(ObjectId object) const {
    const auto slot = world_.slot(object);
    if (slot == World::kNoSlot || (world_.flags(slot) & (kHidden | kUnplaced))) return false;
    const auto center = world_.position(slot);
    const float radius = world_.radius_xy(slot);
    if (radius <= 0) return false;
    QueryFilter filter;
    filter.kinds = kQueryPersons;
    filter.exclude = object;
    std::vector<QueryHit> hits;
    query_radius(world_, center, radius, filter, hits);
    for (const auto& hit : hits) {
        if (!(object_flags(hit.id) & kBlockedPerson)) continue;
        const auto* p = persons_.find(hit.id);
        const auto* mover = world_.mover(hit.id);
        if (p && !p->carried_by && mover && !mover->vehicle &&
            std::abs(world_.position(mover->slot).z - center.z) <= world_.radius(slot)) {
            return true;
        }
    }
    return false;
}

void Simulation::update_idle_doctors() {
    const auto interval = static_cast<std::uint32_t>(std::lround(12.0f / base_dt_));
    QueryFilter filter;
    filter.kinds = kQueryPersons;
    filter.movers_only = true;
    std::vector<QueryHit> nearby;
    std::vector<ObjectId> assigned;
    for (auto& doctor : persons_.all()) {
        if (doctor.auto_heal_distance <= 0) continue;
        const auto* mover = world_.mover(doctor.id);
        if (!mover || doctor.injured || doctor.carried_by || doctor.carrying || doctor.led_by ||
            doctor.arrested || mover->vehicle || !mover->actions.empty() ||
            (world_.flags(mover->slot) & (kHidden | kUnplaced))) {
            doctor.idle_ticks = 0;
            continue;
        }
        if (++doctor.idle_ticks < interval) continue;
        doctor.idle_ticks = 0;
        if (const auto* heal = world_.find_command(mover->slot, "Heal"); heal && !heal->enabled) continue;
        query_radius(world_, world_.position(mover->slot), doctor.auto_heal_distance, filter, nearby);
        for (const auto& hit : nearby) {
            const auto* p = persons_.find(hit.id);
            if (!p || !p->injured || p->dead || p->stable || p->carried_by || p->led_by ||
                persons_.being_treated(*p, tick_)) continue;
            const auto* target = world_.mover(hit.id);
            if (!target || target->vehicle || target->house != mover->house) continue;
            if (std::find(assigned.begin(), assigned.end(), hit.id) != assigned.end()) continue;
            apply(CommandMessage{kSystemPlayer, cmd::Heal{doctor.id, hit.id, false, ActionInsert::Append}});
            assigned.push_back(hit.id);
            break;
        }
    }
}

bool Simulation::may_call_dog(PlayerId player, ObjectId dog) const {
    const auto slot = world_.slot(dog);
    return slot != World::kNoSlot &&
           (world_.owner(slot) == kNoPlayer || may_command(player, dog));
}

bool Simulation::dog_is_free(ObjectId dog) const {
    const PersonState* p = dog ? persons_.find(dog) : nullptr;
    const Mover* dm = p ? world_.mover(dog) : nullptr;
    constexpr std::uint32_t kHiddenObject = 1u << 13;
    return p && p->rescue_dog && !p->injured && !p->dead && !p->carried_by && !p->arrested && !p->led_by &&
           dm && !dm->vehicle && !(world_.flags(dm->slot) & (kHidden | kUnplaced)) &&
           !(object_flags(dog) & kHiddenObject);
}

ObjectId Simulation::nearest_free_dog(Vec3 from, PlayerId caller) const {
    ObjectId best;
    float best_d = 0;
    for (const PersonState& p : persons_.all()) {
        if (!p.rescue_dog || !dog_is_free(p.id) || !may_call_dog(caller, p.id)) {
            continue;
        }
        const float d = distance_xy(from, world_.position(world_.slot(p.id)));
        if (!best || d < best_d) {
            best = p.id;
            best_d = d;
        }
    }
    return best;
}

ObjectId Simulation::attached_to(ObjectId object) const {
    const auto it = attached_.find(object);
    return it == attached_.end() ? kNoObject : it->second;
}

// The caller whistles: a free rescue dog runs to it and is linked once it is there.
void Simulation::call_dog_step(Mover& m, Action& a) {
    const Vec3 pos = world_.position(m.slot);
    PersonState* handler = persons_.find(m.id);
    if (!handler || m.linked || (a.value -= dt_) <= 0 || !dog_is_free(a.other) ||
        !may_call_dog(world_.owner(m.slot), a.other)) {
        finish_action(m, false);
        return;
    }
    Mover* dm = world_.mover(a.other);
    if (distance_xy(world_.position(dm->slot), pos) <= kPersonReach * 1.5f) {
        // The script's GetArrested and Release use the same two-way link as an escort.
        handler->leading = a.other;
        if (auto* dog = persons_.find(a.other)) {
            dog->led_by = m.id;
        }
        m.linked = a.other;
        dm->actions.clear();
        dm->route.clear();
        dm->next = 0;
        dm->speed = 0;
        finish_action(m, true);
        return;
    }
    a.timer -= dt_;
    if (a.mode == 0 || (dm->actions.empty() && a.timer <= 0)) {
        a.timer = 1; // bound retries when there is no path to the handler
        a.mode = 1;
        Action go;
        go.type = Action::Type::Move;
        go.target = pos;
        push_action(a.other, go, ActionInsert::NewList);
    }
}

// A drowning civilian can drift on a path until picked up. Once out of the
// water the survivor needs normal treatment and transport.
void Simulation::rescue_from_water(PersonState& person) {
    constexpr std::uint32_t kFlotsam = 4096;
    if (object_flags(person.id) & kFlotsam) {
        object_flags_[person.id] = object_flags(person.id) & ~kFlotsam;
    }
    world_.edit_water_air(person.id).inside_water = 0;
    if (person.drowning()) {
        person.role = PersonRole::Civilian;
        persons_.injure(person.id, InjuryReason::Drown, person_events_);
    }
}

void Simulation::lift_step(Mover& m, Action& a) {
    if (m.next < m.route.size()) {
        if (!walk(m, 1)) {
            return;
        }
        m.route.clear();
        m.next = 0;
    }
    PersonState* me = persons_.find(m.id);
    PersonState* t = persons_.find(a.other);
    Mover* tm = world_.mover(a.other);
    const std::uint32_t ts = world_.slot(a.other);
    if (!me || !t || ts == World::kNoSlot || me->carrying || t->carried_by || (tm && tm->vehicle) ||
        !(t->injured || t->drowning())) {
        finish_action(m, false);
        return;
    }
    if (distance_xy(world_.position(m.slot), world_.position(ts)) > kPersonReach * 1.5f) {
        if (++a.tries > 3) {
            finish_action(m, false);
        } else {
            a.started = false;
        }
        return;
    }
    if (!a.phase) {
        a.phase = 1;
        a.timer = 0.8f;
        m.speed = 0;
        return;
    }
    a.timer -= dt_;
    if (a.timer > 0) {
        return;
    }
    if (t->drowning()) rescue_from_water(*t);
    me->carrying = a.other;
    t->carried_by = m.id;
    m.linked = a.other;
    m.speed = 0;
    if (tm) {
        tm->actions.clear();
        tm->route.clear();
        tm->next = 0;
        tm->speed = 0;
        tm->house = m.house;
        tm->house_entry = m.house_entry;
    }
    world_.set_flags(ts, (world_.flags(ts) | kCarried) & ~kInHouse);
    world_.set_position(ts, world_.position(m.slot));
    finish_action(m, true);
    begin_stretcher(m.id);
}

// A paramedic team carrying a casualty becomes its "<prototype>injured.e4p", the team with the
// casualty on its stretcher (paramedic.e4p -> paramedicinjured.e4p), as the original does: KH's
// VCmdHospital reads these names from a carrying team. Without such a prototype it stays as it is.
void Simulation::begin_stretcher(ObjectId team) {
    const PersonState* p = persons_.find(team);
    const std::uint32_t s = world_.slot(team);
    if (!p || !p->paramedic_team || !p->carrying || s == World::kNoSlot || stretcher_teams_.contains(team)) {
        return;
    }
    const std::string original = world_.prototype(s);
    if (original.size() < 4 || lower_ascii(original.substr(original.size() - 4)) != ".e4p") {
        return;
    }
    std::string loaded = original.substr(0, original.size() - 4) + "injured.e4p";
    ensure_prototype(loaded);
    if (!setup_.units.contains(lower_ascii(loaded))) {
        return;
    }
    StretcherTeam before{original, world_.commands(s)};
    apply(CommandMessage{kSystemPlayer, cmd::ChangePrototype{team, std::move(loaded)}});
    stretcher_teams_.emplace(team, std::move(before));
}

// A team that carries nobody any more (put down, loaded into a vehicle, its casualty gone)
// becomes its own prototype again, with the commands it had before.
void Simulation::update_stretchers() {
    for (auto it = stretcher_teams_.begin(); it != stretcher_teams_.end();) {
        const PersonState* p = persons_.find(it->first);
        if (!p || world_.slot(it->first) == World::kNoSlot) {
            it = stretcher_teams_.erase(it);
            continue;
        }
        if (!p->carrying) {
            const ObjectId team = it->first;
            StretcherTeam before = std::move(it->second);
            it = stretcher_teams_.erase(it);
            apply(CommandMessage{kSystemPlayer, cmd::ChangePrototype{team, std::move(before.prototype)}});
            // The commands it had before lifting, also those a script assigned or disabled.
            world_.commands(world_.slot(team)) = std::move(before.commands);
            continue;
        }
        ++it;
    }
}

void Simulation::note_refusal(std::size_t first_event) {
    for (std::size_t i = first_event; rejection_.empty() && i < events_.size(); ++i) {
        if (const auto* no = std::get_if<event::CommandRejected>(&events_[i])) {
            rejection_ = no->reason.empty() ? "refused" : no->reason;
        }
    }
}

void Simulation::execute(const CommandMessage& message) {
    // Events of commands applied between ticks go out with the next tick's events.
    // A script callback inside apply() may execute() again: only the outermost call swaps.
    // Inside a hook only the commands the bridge allows come here; the engine may be walking
    // the fire events, so they stay where they are.
    if (in_hook_) {
        events_.swap(early_events_);
        const std::size_t before = events_.size();
        apply(message);
        note_refusal(before);
        events_.swap(early_events_);
        return;
    }
    const bool outer = execute_depth_++ == 0;
    if (outer) events_.swap(early_events_);
    const std::size_t before = events_.size();
    apply(message);
    // Not every module notes its refusals: a script's call must still hear of them.
    note_refusal(before);
    ++hook_mute_;
    take_fire_events(); // and the persons' events
    --hook_mute_;
    if (outer) events_.swap(early_events_);
    --execute_depth_;
}

// --- Traffic ----------------------------------------------------------------------

void Simulation::run_spawners() {
    for (std::uint32_t i = 0; i < spawners_.size(); ++i) {
        Spawner& sp = spawners_[i];
        // The map's spawners need NPC traffic switched on; a mod's run whenever it enables them.
        if (!sp.enabled || (!sp.made && !setup_.traffic) || sp.choices.empty() ||
            paths_[sp.path].points.size() < 2) {
            continue;
        }
        sp.timer -= dt_;
        if (sp.timer > 0 || static_cast<float>(sp.alive) >= sp.limit) {
            continue;
        }
        // Free play's time of day thins or thickens the traffic (<timezones>).
        const float busy = sp.made ? 1.0f : freeplay_time_factor(sp.vehicles ? "vehicletraffic" : "persontraffic");
        if (busy <= 0.0f) {
            sp.timer = sp.interval;
            continue;
        }
        const MapPath& path = paths_[sp.path];
        const bool backward = path.mode == 1;
        const std::size_t n = path.points.size();
        const auto point = [&](std::size_t index) {
            return sp.vehicles ? path.vehicle_point(index, !backward) : path.points[index];
        };
        const Vec3 start = point(backward ? n - 1 : 0);
        const Vec3 toward = point(backward ? n - 2 : 1);
        Vec3 at = start;
        if (sp.vehicles && path.lane.empty()) {
            if (const auto on = roads_.nearest(start, false, 400);
                on && on->distance < roads_.edges()[on->edge].half_width * 0.3f) {
                at = start + right_of(start, toward) * (roads_.edges()[on->edge].half_width * 0.5f);
            }
        }
        if (sp.vehicles) {
            bool clear = true;
            // The driving index holds offsets from before remove_doomed(). The live spatial
            // index also sees vehicles added by earlier spawners in this tick.
            const auto check_vehicle = [&](const SpatialIndex::Entry& e) {
                const auto mi = world_.mover_index(e.slot);
                if (!clear || mi == World::kNoSlot || (world_.flags(e.slot) & (kHidden | kInVehicle))) {
                    return;
                }
                const Mover& o = world_.movers()[mi];
                if (o.vehicle_like() && o.collides && !o.loaded_on && !o.vehicle &&
                    distance_sq_xy(world_.position(e.slot), at) < kSpawnClear * kSpawnClear) {
                    clear = false;
                }
            };
            world_.spatial().for_box(SpatialGroup::Vehicle, at.x - kSpawnClear, at.y - kSpawnClear,
                                     at.x + kSpawnClear, at.y + kSpawnClear, check_vehicle);
            if (!clear) {
                sp.timer = 1; // try again in a second
                continue;
            }
        }
        float pick = random01() * sp.total_weight;
        const model::MapSpawnChoice* choice = &sp.choices.back();
        for (const auto& c : sp.choices) {
            if (pick < c.weight) {
                choice = &c;
                break;
            }
            pick -= c.weight;
        }
        World::ObjectSpec spec;
        spec.kind = sp.vehicles ? ObjectKind::Vehicle : ObjectKind::Person;
        spec.prototype = choice->prototype;
        spec.position = at;
        const float heading = heading_to(start, toward);
        spec.rotation = rotation_z(heading);
        spec.flags = kUpright | kTraffic;
        spec.commands = prototype_commands(spec.prototype);
        const MoverParams p = sp.vehicles ? vehicle_params(spec.prototype) : default_params(spec.kind);
        if (sp.vehicles) {
            Mover candidate;
            candidate.params = p;
            candidate.heading = heading;
            if (collides(candidate, at, at, heading)) {
                sp.timer = 1;
                continue;
            }
        }
        assign_radii(spec, nullptr, &p);
        const ObjectId id = world_.create(spec);
        if (!id) {
            continue;
        }
        apply_prototype_features(id);
        Mover& m = world_.ensure_mover(id, p);
        m.heading = heading;
        m.traffic = true;
        Action a;
        a.type = Action::Type::FollowPath;
        a.path = sp.path;
        push_action(id, a, ActionInsert::NewList);
        traffic_.push_back({id, i, spec.prototype});
        ++sp.alive;
        ++stats_.traffic_spawned;
        fire_.add_object(world_, id);
        if (!sp.vehicles) {
            add_person(id, spec.prototype, nullptr, false);
        }
        events_.push_back(event::Spawned{id});
        sp.timer = sp.interval / busy;
    }
}

bool Simulation::held_by_roadblock(const Mover& m) const {
    const Mover* cur = &m;
    // Brent's cycle detection: a ring of blockers is walked about once, not to the bound.
    const Mover* mark = cur;
    std::size_t power = 1, steps = 0;
    for (std::size_t hop = 0; cur && hop < kMaxQueueWalk; ++hop) {
        if (cur->stopped_by_roadblock) return true;
        cur = cur->blocker != cur->id ? world_.mover(cur->blocker) : nullptr;
        if (cur == mark) break;
        if (++steps == power) {
            mark = cur;
            power *= 2;
            steps = 0;
        }
    }
    return false;
}

void Simulation::retire_traffic() {
    // Stuck: not far enough from where it was for kTrafficStuck seconds, so shunting to and
    // fro in a junction counts as standing.
    const auto stuck = [&](Mover& m) {
        const Vec3 pos = world_.position(m.slot);
        // A car wedged against a wall backs off a few lengths now and then: more ground for one.
        if (m.idle_time <= 0 ||
            distance_xy(pos, m.idle_anchor) > (m.vehicle_like() ? kStuckGroundVehicle : kStuckGroundPerson)) {
            m.idle_anchor = pos;
            m.idle_time = dt_;
            return false;
        }
        // Whoever waits its turn at the junctions of a road network is in a queue, not stuck.
        const bool turn = has_road_rules_ && m.vehicle_like() && m.reverse_time <= 0 && (m.queued || m.speed > kQueueSpeed);
        m.idle_time += turn ? dt_ * 0.25f : dt_;
        const float timeout = m.vehicle_like() && m.blocker ? kTrafficBlockedStuck : kTrafficStuck;
        return m.idle_time > timeout && m.idle_time > timeout + signal_wait_at(pos);
    };
    // Only NPC traffic that is still just that: no owner, and its one action the path it was
    // given. A vehicle a script ordered, pathed or gave to a player is never removed.
    const auto untouched = [&](const Mover& m) {
        return world_.owner(m.slot) == kNoPlayer && m.actions.size() == 1 &&
               m.actions.front().type == Action::Type::FollowPath && m.object_path < 0;
    };
    // Waiting for the police is not being stuck: the time starts over once let go.
    const auto hopeless = [&](Mover& m) {
        if (std::abs(m.speed) < kQueueSpeed && held_by_roadblock(m)) {
            m.idle_time = 0;
            return false;
        }
        return stuck(m);
    };
    // Two crossing streams can each see the other as the next car ahead. Once
    // both have exhausted their chance to back out, remove just one of the pair.
    const auto deadlocked = [&](const Mover& m) {
        if (!m.blocker || m.blocked_time < kDeadlockWait || m.waiting_area || m.making_way || m.halted_time > 0) {
            return false;
        }
        const auto* other = world_.mover(m.blocker);
        // The driver with priority may creep a few units every time it tries again.
        return other && other->traffic && other->blocker == m.id && other->idle_time >= kDeadlockWait &&
               other->blocked_time >= 1 && !other->waiting_area && !other->path_paused && !other->stopped_by_roadblock &&
               other->halted_time <= 0 && untouched(*other);
    };
    auto untrack = [&](std::size_t k) {
        auto& t = traffic_[k];
        if (t.spawner < spawners_.size()) --spawners_[t.spawner].alive;
        if (k + 1 < traffic_.size()) {
            t = std::move(traffic_.back());
        }
        traffic_.pop_back();
    };
    for (std::size_t k = 0; k < traffic_.size();) {
        TrafficObject& t = traffic_[k];
        Mover* m = world_.mover(t.id);
        if (m && freeplay_.breakdowns.contains(t.id)) {
            ++k; // stopped for recovery, not at the end of the traffic path
            continue;
        }
        if (m && !m->vehicle_like()) {
            const auto* person = persons_.find(m->id);
            // Recruits can idle between orders. An injury also clears the pedestrian's
            // route, but the casualty needs to remain in the world for rescue.
            if (person && (person->role == PersonRole::Squad || person->injured)) {
                // Spawned people still need their prototype in client snapshots after leaving traffic.
                if (t.spawner < spawners_.size()) created_.push_back(t.id);
                m->traffic = m->traffic_arrived = m->traffic_failed = false;
                world_.set_flags(m->slot, world_.flags(m->slot) & ~kTraffic);
                untrack(k);
                continue;
            }
            // An interrupted or unreachable route is not a suspect's escape.
            if (person && person->role == PersonRole::Gangster && !m->traffic_arrived) {
                ++k;
                continue;
            }
        }
        // Keep traffic actors through the gap between arrival and the director opening a call.
        if (m && ((freeplay_.car_theft && freeplay_.car_theft->thief == t.id) ||
                  (freeplay_.pickpocket && freeplay_.pickpocket->suspect == t.id) ||
                  (freeplay_.hostage_scene && freeplay_.hostage_scene->suspect == t.id) ||
                  (freeplay_.bank_scene && freeplay_.bank_scene->suspect == t.id) ||
                  freeplay_.reserved_for_rescue(t.id))) {
            ++k;
            continue;
        }
        // A stopped event actor is still needed for arrest, rescue or pursuit resolution.
        if (m && m->actions.empty() && (!freeplay_.active_events.empty()) &&
            (std::ranges::any_of(freeplay_.active_events, [&](const auto& e) { return e.target == t.id; }) ||
             (freeplay_.bank_scene && std::ranges::any_of(freeplay_.bank_scene->residents,
                 [&](const auto& h) { return h.person == t.id; })) ||
             (freeplay_.hostage_scene && std::ranges::any_of(freeplay_.hostage_scene->residents,
                 [&](const auto& h) { return h.person == t.id; })) ||
             std::ranges::any_of(freeplay_.casualties, [&](const auto& group) {
                 return std::ranges::find(group.second, t.id) != group.second.end();
             }))) {
            ++k;
            continue;
        }
        bool drop = m == nullptr; // removed by a command
        if (m && m->actions.empty() && (!m->vehicle_like() || m->traffic_arrived)) {
            drop = true; // the end of its path
            ++stats_.traffic_arrived;
        } else if (m && m->actions.empty() && m->traffic_failed) {
            drop = true; // its path cannot be driven
            ++stats_.traffic_stuck;
        } else if (m && untouched(*m) &&
                   ((!m->path_paused && !m->stopped_by_roadblock && deadlocked(*m)) || hopeless(*m))) {
            // Hopelessly stuck: NPC traffic only, never player units, a script's, or held by a roadblock.
            drop = true;
            ++stats_.traffic_stuck;
        }
        if (!drop) {
            ++k;
            continue;
        }
        remove_object(t.id); // nothing if a command already removed it
        untrack(k);
    }
    // Placed NPC vehicles driving the map path the map gave them go too, when unnamed (a
    // script finds a placed object by its name); never a player's units, never parked ones (no
    // path to follow), never one a script ordered, never one held by a roadblock.
    stuck_scratch_.clear();
    for (auto& m : world_.movers()) {
        if (!m.vehicle_like() || (world_.flags(m.slot) & kTraffic) || !untouched(m)) {
            continue;
        }
        if (script_can_find(world_.name(m.slot))) {
            continue;
        }
        if (hopeless(m)) {
            stuck_scratch_.push_back(m.id);
        }
    }
    for (const ObjectId id : stuck_scratch_) {
        remove_object(id);
        ++stats_.traffic_stuck;
    }
}

void Simulation::count_pose_events() {
    for (const Event& e : events_) {
        if (const auto* shot = std::get_if<event::ShotFired>(&e)) {
            if (Mover* m = world_.mover(shot->shooter)) {
                ++m->pose_shots;
            }
            if (Mover* m = shot->hit ? world_.mover(shot->hit) : nullptr) {
                ++m->pose_hits;
            }
        } else if (const auto* fist = std::get_if<event::FistHit>(&e)) {
            if (Mover* m = world_.mover(fist->attacker)) {
                ++m->pose_blows;
            }
            if (Mover* m = world_.mover(fist->victim)) {
                ++m->pose_hits;
            }
        } else if (const auto* thrown = std::get_if<event::ThingThrown>(&e)) {
            if (Mover* m = world_.mover(thrown->thrower)) {
                ++m->pose_throws;
            }
        }
    }
}

// What a mover's pose needs (PoseState) from its front action, its aim and its counters.
namespace {
void set_bit(PoseState& pose, PoseBit bit) {
    pose.bits = static_cast<std::uint16_t>(pose.bits | bit);
}
} // namespace

bool Simulation::has_person_clip(std::string_view name) const {
    return setup_.person_actions.clip_seconds.contains(lower_ascii(std::string(name)));
}

std::uint32_t Simulation::action_clip(const Mover& m) {
    if (m.actions.empty() || !m.actions.front().started) return 0;
    const auto& a = m.actions.front();
    switch (a.type) {
    case Action::Type::SwitchAnim: return a.mode == 1 ? a.path : 0;
    case Action::Type::OperatePump: return a.path;
    case Action::Type::Custom: return a.phase == kCustomWorking ? a.path : 0;
    case Action::Type::UseEquipment: return a.phase == 1 ? a.path : 0;
    case Action::Type::Order:
        switch (static_cast<OrderKind>(a.mode)) {
        case OrderKind::Halt:
        case OrderKind::Redirect:
        case OrderKind::SendPeople: return a.path;
        case OrderKind::PickUp: return a.phase >= 2 ? a.path : 0;
        case OrderKind::ScoutHouse:
        case OrderKind::Use:
        case OrderKind::Repair: return a.phase != 0 ? a.path : 0;
        default: return 0;
        }
    default: return 0;
    }
}

void Simulation::write_pose(const Mover& m, ObjectState& s) const {
    PoseState& pose = s.pose;
    pose = {};
    pose.shots = m.pose_shots;
    pose.blows = m.pose_blows;
    pose.hits = m.pose_hits;
    pose.throws = m.pose_throws;
    pose.anim_serial = m.anim_serial;
    if (m.running && m.speed > 0) {
        set_bit(pose, kPoseRunning);
    }
    if (!m.actions.empty()) {
        const Action& a = m.actions.front();
        pose.other = a.other;
        pose.mode = a.mode;
        pose.agent = a.agent;
        pose.phase = a.phase;
        if (a.type == Action::Type::Shoot) {
            set_bit(pose, kPoseAimAt);
        } else if (const auto clip = action_clip(m)) {
            s.animation = clip;
            set_bit(pose, kPoseActionClip);
        }
    }
    const CombatState& cs = world_.combat(m.id);
    if (!(pose.bits & kPoseAimAt) && cs.aim_target && cs.aim_until >= tick_) {
        // Between shots, or shooting while it does something else: still pointing the weapon.
        set_bit(pose, kPoseAimAt);
        pose.other = cs.aim_target;
    }
    const PersonState* ps = persons_.find(m.id);
    if (ps && ps->long_gun != LongGun::Rifle) {
        set_bit(pose, kPoseLightGun); // the MP5 and G36 aim standing
    } else if (cs.aiming) {
        set_bit(pose, kPoseKneel);
    }
}

void Simulation::write_person_pose(const PersonState& p, PoseState& pose) const {
    // A dog walks beside its handler. Neither actor uses the prisoner escort pose.
    if (p.led_by && !p.rescue_dog) {
        set_bit(pose, kPoseLed);
        pose.other = p.led_by; // it does nothing else while held
    }
    if (p.carried_by && stretcher_teams_.contains(p.carried_by)) {
        set_bit(pose, kPoseStretcher);
    }
    if (const auto* held = p.leading ? persons_.find(p.leading) : nullptr; held && !held->rescue_dog) {
        set_bit(pose, kPoseLeading);
        if (!pose.other) {
            pose.other = p.leading;
        }
    }
    if (p.role == PersonRole::Civilian) {
        if (p.behaviour == 2) { // BEHAVIOUR_CIVILIAN_HOSTAGE
            set_bit(pose, kPoseHostage);
        }
        if (p.behaviour == 6 || p.fleeing) { // BEHAVIOUR_CIVILIAN_PANIC
            set_bit(pose, kPosePanic);
        }
    } else if (p.role == PersonRole::Gangster) {
        set_bit(pose, kPoseGangster);
    } else if (p.role == PersonRole::Squad && p.squad_type == 2) {
        set_bit(pose, kPosePolice);
    }
}

void Simulation::remember_fire_events() {
    for (const Event& e : events_) {
        const bool show = std::holds_alternative<event::AirDrop>(e) ||
                          std::holds_alternative<event::RotorDust>(e) ||
                          std::holds_alternative<event::Exploded>(e) || std::holds_alternative<event::Collapsed>(e) ||
                          std::holds_alternative<event::Flashover>(e) || std::holds_alternative<event::FlaredUp>(e) ||
                          (std::holds_alternative<event::ThingThrown>(e) &&
                           std::get<event::ThingThrown>(e).kind == ThrowKind::Molotov);
        if (show) {
            recent_fire_events_.push_back({++event_seq_, e});
        }
        const bool combat = std::holds_alternative<event::ShotFired>(e) || std::holds_alternative<event::FistHit>(e) ||
                            std::holds_alternative<event::PersonInjured>(e) ||
                            std::holds_alternative<event::PersonDied>(e) ||
                            std::holds_alternative<event::VehicleDebris>(e);
        if (combat) {
            recent_combat_events_.push_back({++event_seq_, e});
        }
    }
    // The last 64: they are rare, and a view reads them within a second.
    constexpr std::size_t keep = 64;
    if (recent_fire_events_.size() > keep) {
        recent_fire_events_.erase(recent_fire_events_.begin(),
                                  recent_fire_events_.end() - static_cast<std::ptrdiff_t>(keep));
    }
    // Shots come faster (an active shooter, a shoot-out): the last 128, about a second of a big fight.
    constexpr std::size_t keep_combat = 128;
    if (recent_combat_events_.size() > keep_combat) {
        recent_combat_events_.erase(recent_combat_events_.begin(),
                                    recent_combat_events_.end() - static_cast<std::ptrdiff_t>(keep_combat));
    }
}

void Simulation::refresh_walk_mesh() {
    if (!nav_mesh_.has_dirty_tiles()) {
        return;
    }
    wait_for_routes();
    if (!nav_mesh_.rebuild_dirty_tiles() || nav_mesh_.empty()) {
        return;
    }
    if (!walk_batch_) {
        walk_batch_ = std::make_shared<WalkBatch>();
        nav_scratch_ = std::make_unique<NavMeshScratch>();
    }
    // A gate can close across a route already being walked. Restart only
    // orders whose remaining segments cross a rebuilt tile and have become impassable.
    for (auto& m : world_.movers()) {
        if (m.vehicle_like() || m.house || m.actions.empty() || !m.actions.front().started ||
            (m.actions.front().type != Action::Type::Move && m.actions.front().type != Action::Type::MoveWithHose &&
             m.actions.front().type != Action::Type::FollowPath && m.actions.front().type != Action::Type::Flee)) {
            continue;
        }
        auto from = world_.position(m.slot);
        for (auto i = m.next; i < m.route.size(); ++i) {
            const auto to = m.route[i].position;
            // Walkers stand a little off the mesh now and then: that alone is no reason.
            if (nav_mesh_.rebuilt_touches(from, to) &&
                !nav_mesh_.line_passable(
                    m.params.mover_class,
                    nav_mesh_.nearest_passable(m.params.mover_class, from, 32, *nav_scratch_).value_or(from), to,
                    *nav_scratch_)) {
                m.actions.front().started = false;
                m.route.clear();
                break;
            }
            from = to;
        }
    }
}

void Simulation::prepare_walk_batch() {
    if (!walk_batch_) {
        return;
    }
    walk_batch_->begin(world_.size());
    if (nav_mesh_.empty()) {
        return;
    }
    const auto eligible = [&](const Mover& m) {
        if (m.actions.empty() || m.actions.front().started || m.vehicle_like() || m.vehicle || m.house ||
            m.params.mover_class == MoverClass::Airplane ||
            (world_.flags(m.slot) & (kInVehicle | kInHouse)) != 0) {
            return false;
        }
        const auto type = m.actions.front().type;
        return type == Action::Type::Move || type == Action::Type::MoveWithHose;
    };
    std::size_t count = 0;
    for (const Mover& m : world_.movers()) {
        if (eligible(m) && ++count >= 2) {
            break;
        }
    }
    if (count < 2) {
        return;
    }
    walk_batch_spots_.clear();
    for (const Mover& m : world_.movers()) {
        if (!eligible(m)) {
            continue;
        }
        const Vec3 from = world_.position(m.slot);
        const Vec3 order_target = m.actions.front().target;
        const auto spot = free_stand_spot(m, order_target, walk_batch_spots_);
        const Vec3 target = spot.value_or(order_target);
        walk_batch_spots_.push_back(target);
        walk_batch_->add(m.slot, m.id, m.params.mover_class, from, order_target, target);
    }
    walk_batch_->run(nav_mesh_, *nav_scratch_);
}

void Simulation::tick() {
    struct Remember { // the tick's events are final when it returns, paused or not
        Simulation& sim;
        ~Remember() {
            sim.count_pose_events();
            sim.remember_fire_events();
        }
    } remember{*this};
    const auto t0 = Clock::now();
    stats_ = {};
    events_.clear();
    jets_.clear();
    events_.swap(early_events_);
    applying_.swap(pending_);
    pending_.clear();
    ++hook_mute_;
    for (const auto& c : applying_) {
        apply(c);
    }
    resolve_explosions();
    take_fire_events(); // and the persons' events
    --hook_mute_;
    if (hooks_.mask != 0 && tick_ % 1024 == 0) {
        hooks_.expire(tick_);
    }
    stats_.commands = static_cast<std::uint32_t>(applying_.size());
    applying_.clear();
    stats_.commands_ms = ms_since(t0);
    run_ui_inputs(); // clicks on script-made elements, paused or not
    if (game_speed_ <= 0 || menu_pause_) { // paused: commands apply, time stands still
        update_roofs();
        // Events of commands applied now are still dispatched now, not lost to the next clear.
        if (mission_running() && mission_.update_on_pause) {
            MissionCall call;
            call.kind = MissionCall::Kind::Update;
            (void)call_mission(call);
        }
        mission_events();
        dispatch_mission_calls();
        queue_sim_events();
        dispatch_events();
        dispatch_custom_actions();
        refresh_walk_mesh();
        newly_placed_vehicles_.clear();
        stats_.total_ms = ms_since(t0);
        return;
    }

    const auto t1 = Clock::now();
    // Scripts' timers first: a timer of n ticks runs after n of them were simulated, and what
    // its callback changes counts from this tick on.
    auto lap = Clock::now(); // quick profile: time since the last lap goes to one phase
    const auto take = [&lap](double& into) {
        const auto now = Clock::now();
        into += std::chrono::duration<double, std::milli>(now - lap).count();
        lap = now;
    };
    run_timers();
    take(stats_.timers_ms);
    update_signals();
    // Evaluate persistent sources once before the mission reads its counters.
    // Otherwise an initially exposed group looks clean for the first state check.
    for (auto it = contamination_areas_.begin(); it != contamination_areas_.end();) {
        if (!world_.exists(it->first)) {
            it = contamination_areas_.erase(it);
        } else {
            expose_nearby(it->second);
            ++it;
        }
    }

    begin_mission_tick();
    update_jumppads();
    update_decontamination();
    update_idle_doctors();
    dispatch_mission_calls(); // deliver replacement and abort notifications before the next pre
    mission_pre_actions();
    take(stats_.mission_ms);
    update_lod();
    build_vehicle_index();
    take(stats_.lod_ms);
    apply_plans();
    replan_for_closures();
    take(stats_.step_ms);
    auto_combat();
    update_gangsters(); // gangster behaviours, crowds, active shooters: their attacks start this tick
    update_pursuits();
    take(stats_.combat_ms);
    auto& movers = world_.movers();
    check_water_jobs();
    update_aerials();
    refresh_walk_mesh();
    prepare_walk_batch();
    update_traffic_controls();
    const bool scan_fires = tick_ % scan_ticks() == 0;
    for (auto& m : movers) {
        if (!bodies_.empty() && vehicle_body_moving(m.id)) {
            continue; // vehicle_body.cpp moves it
        }
        if (scan_fires && m.actions.empty() && m.speed == 0 && !m.sustained) {
            auto_extinguish(m);
        }
        if (!m.actions.empty() || m.speed != 0 || m.sustained) {
            ++stats_.moving;
            step_mover(m);
        }
    }
    take(stats_.step_ms);
    submit_water();
    // Carried people go with their carrier. A carry inside a vehicle ends when the two are no
    // longer in the same one (one got out or was taken out).
    for (PersonState& p : persons_.all()) {
        if (!p.carried_by) {
            continue;
        }
        Mover* pm = world_.mover(p.id);
        const Mover* cm = world_.mover(p.carried_by);
        if (pm && cm && pm->vehicle != cm->vehicle) {
            if (PersonState* carrier = persons_.find(p.carried_by); carrier && carrier->carrying == p.id) {
                carrier->carrying = kNoObject;
            }
            p.carried_by = kNoObject;
            continue;
        }
        const std::uint32_t ps = world_.slot(p.id), cs = world_.slot(p.carried_by);
        if (ps != World::kNoSlot && cs != World::kNoSlot) {
            if (pm && cm && pm->house != cm->house) {
                pm->house = cm->house;
                pm->house_entry = cm->house_entry;
                const auto flags = world_.flags(ps);
                world_.set_flags(ps, cm->house ? flags | kInHouse : flags & ~kInHouse);
            }
            world_.set_position(ps, world_.position(cs));
            world_.set_rotation(ps, world_.rotation(cs));
        }
    }
    take(stats_.carry_ms);
    update_stretchers();
    // Held people stand in front of their officer, those taken hold of stand still, those who
    // gave up count down (struggle.cpp).
    update_struggles();
    // Attached objects go with their person (the equipment location); gone people drop them.
    for (auto it = attached_.begin(); it != attached_.end();) {
        const std::uint32_t os = world_.slot(it->first), ps = world_.slot(it->second);
        if (os == World::kNoSlot || ps == World::kNoSlot) {
            it = attached_.erase(it);
            continue;
        }
        world_.set_position(os, world_.position(ps));
        ++it;
    }
    // Passengers and transported people ride along.
    for (auto& v : movers) {
        if (v.stretcher_patient) {
            if (const auto* patient = world_.mover(v.stretcher_patient))
                world_.set_position(patient->slot, world_.position(v.slot));
        }
        for (const auto* inside : {&v.passengers, &v.transports}) {
            for (ObjectId pid : *inside) {
                if (const std::uint32_t ps = world_.slot(pid); ps != World::kNoSlot) {
                    world_.set_position(ps, world_.position(v.slot));
                }
            }
        }
    }
    follow_tow();
    update_roofs();
    dispatch_action_completions();
    // OnMissionLeft while what leaves (and who is in it) can still be asked about.
    if (mission_running()) {
        for (const ObjectId id : doomed_) {
            const Mover* m = world_.mover(id);
            if (!m || m->actions.empty() || m->actions.front().type != Action::Type::DeleteOwner) {
                MissionCall call;
                call.kind = MissionCall::Kind::MissionLeft;
                call.object = id;
                queue_mission_call(call);
                if (m) {
                    if (m->stretcher_patient) {
                        call.object = m->stretcher_patient;
                        queue_mission_call(call);
                    }
                    for (const auto* inside : {&m->passengers, &m->transports}) {
                        for (const ObjectId p : *inside) {
                            call.object = p;
                            queue_mission_call(call);
                        }
                    }
                }
            }
        }
        dispatch_mission_calls();
    }
    take(stats_.mission_ms);
    remove_doomed();
    check_water_jobs();
    finish_water();
    update_driving_lights();
    update_ladders();
    update_hoses();
    take(stats_.equipment_ms);
    // Traffic: new vehicles and persons first, then those done or stuck leave.
    if (setup_.traffic || !spawners_.empty()) {
        run_spawners();
    }
    retire_traffic();
    take(stats_.traffic_ms);
    stats_.movement_ms = ms_since(t1);
    update_weather(); // this tick's jets are known, the fire model reads the weather next
    const auto t2 = Clock::now();
    // An opening sequence can run for minutes before the player gets control.
    // Leave placed fires visible and dispatch scripted events, but hold their simulation.
    if (!(mission_.opening_cutscene && mission_.status.cutscene)) {
        fire_.update(world_, dt_, fire_events_);
    }
    resolve_explosions();
    take_fire_events();
    stats_.fire_ms = ms_since(t2);
    take(stats_.fire_ms_unused);
    persons_.update(world_, fire_, tick_, dt_, person_events_);
    update_contamination(); // injury loss precedes exposure damage, so a new casualty drains next tick
    take_person_events();
    take(stats_.persons_ms);
    {
        const auto t3 = Clock::now();
        physics_events_.clear();
        update_vehicle_bodies(); // after the driving code, which stops idle vehicles
        physics_.update(world_, terrain_, dt_, physics_events_);
        take_vehicle_impacts();
        for (const auto& e : physics_events_.physics) {
            events_.push_back(e);
        }
        for (const auto& e : physics_events_.contacts) {
            events_.push_back(e);
        }
        stats_.bodies = static_cast<std::uint32_t>(physics_.body_count());
        stats_.physics_ms = ms_since(t3);
    }
    if (!scene_runs_.empty()) {
        update_scenes(); // after fire and persons: who is hurt no longer helps
    }
    take(stats_.fire_ms_unused);
    update_behaviour();
    take(stats_.behaviour_ms);
    // Only natural clock advances pay earnings. Setting the time is a jump.
    constexpr double noon = 12 * 3600;
    const double next_time = time_of_day_ + static_cast<double>(dt_) * day_speed_;
    if (setup_.freeplay && setup_.freeplay_params && !freeplay_.over && time_of_day_ < noon && next_time >= noon) {
        const auto& params = *setup_.freeplay_params;
        const auto room = static_cast<std::int64_t>(params.max_budget) - money_;
        if (params.earnings > 0 && room > 0) {
            const auto income = static_cast<std::int32_t>(std::min<std::int64_t>(params.earnings, room));
            apply(CommandMessage{kSystemPlayer, cmd::AddMoney{income}});
        }
    }
    time_of_day_ = wrap_time_of_day(next_time);
    newly_placed_vehicles_.clear();
    ++tick_;
    // Only unfinished animations need a tick. Finished poses remain in the snapshot.
    std::vector<ObjectId> closed_vehicle_doors;
    std::erase_if(moving_doors_, [&](const auto& entry) {
        const auto& [id, name] = entry.first;
        if (!world_.exists(id)) return true;
        if (time() < entry.second) return false;
        const auto state = world_.anim_states().find(id);
        if (state == world_.anim_states().end()) return true;
        const auto& doors = state->second.doors;
        if (const auto it = doors.find(name); it != doors.end()) {
            const auto& d = it->second;
            const char* event = name.empty() ? "AnimationFinished" : (d.open ? "DoorOpened" : "DoorClosed");
            world_.events().raise({event, id, d.person, d.open ? 1 : 0, 0, d.duration, name, 0});
            if (!name.empty() && !d.open && world_.kind(world_.slot(id)) == ObjectKind::Vehicle) {
                const Mover* mv = world_.mover(id);
                const bool road_vehicle = !mv || (mv->params.mover_class != MoverClass::Airplane &&
                                                  mv->params.mover_class != MoverClass::Boat &&
                                                  mv->params.mover_class != MoverClass::Ship &&
                                                  mv->params.mover_class != MoverClass::HeliLanding);
                const model::UnitPrototype* u = unit(id);
                const bool is_door = name.rfind("type:", 0) == 0 ||
                                     (u && std::any_of(u->doors.begin(), u->doors.end(), [&](const model::UnitDoor& door) {
                                         return lower_ascii(door.name) == name;
                                     }));
                if (road_vehicle && is_door && std::ranges::find(closed_vehicle_doors, id) == closed_vehicle_doors.end()) {
                    closed_vehicle_doors.push_back(id);
                }
            }
        }
        return true;
    });
    if (!setup_.compat.door_close_sound.empty()) {
        for (const ObjectId id : closed_vehicle_doors) {
            const Vec3 at = world_.position(world_.slot(id));
            apply(CommandMessage{kSystemPlayer,
                                 cmd::PlaySound{setup_.compat.door_close_sound, at, true, false, kDoorCloseVolume, id}});
        }
    }
    update_sounds(); // after everything moved
    update_area_events();
    update_script_camera(); // before the mission, which hears of a move that ended
    take(stats_.sound_ms);
    update_mission();
    update_freeplay();
    resolve_explosions();
    run_callouts();
    take(stats_.mission_ms);
    queue_sim_events();
    dispatch_events();
    dispatch_custom_actions();
    take(stats_.events_ms);
    stats_.total_ms = ms_since(t0);
}

// Brake lights while slowing down and blinkers before a turn, without any script
// (docs/sim.md, "Lights").
void Simulation::update_driving_lights() {
    const DrivingLightRules& rules = setup_.driving_lights;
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
        const bool murk = freeplay_.weather.fog > 0.1f || freeplay_.weather.hail ||
                          weather_.now().rain > 0.3f || weather_.now().snow > 0.1f;
        const bool head = (night() || murk) && (m.traffic || !m.passengers.empty());
        const std::uint8_t blinker = m.blinker_hold > 0 ? m.blinker_side : 0;
        const LightState& current = world_.lights(m.id);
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

void Simulation::write_lights(Snapshot& out) const {
    auto& lights = out.lights.refill();
    out.searchlights.clear();
    for (const auto& [id, l] : world_.light_states()) {
        if (l.searchlight && world_.exists(id)) {
            out.searchlights.push_back({id, follow_target(id)});
        }
    }
    std::sort(out.searchlights.begin(), out.searchlights.end(),
              [](const SearchlightState& a, const SearchlightState& b) { return a.id < b.id; });
    std::size_t n = 0;
    for (const auto& [id, l] : world_.light_states()) {
        const std::uint16_t groups = l.groups();
        if ((groups == 0 && l.disabled.empty() && !l.extended()) || !world_.exists(id)) {
            continue;
        }
        if (n == lights.size()) {
            lights.emplace_back();
        }
        ObjectLights& o = lights[n++];
        o.id = id;
        o.groups = groups;
        for (std::uint32_t g = 0; g < model::kLightGroupCount; ++g) {
            o.since[g] = static_cast<double>(l.since[g]) * dt_;
        }
        o.disabled.assign(l.disabled.begin(), l.disabled.end());
        o.on_groups.assign(l.groups_on.begin(), l.groups_on.end());
        o.beacons.assign(l.beacons.begin(), l.beacons.end());
        o.sync = l.sync;
    }
    lights.resize(n);
    std::sort(lights.begin(), lights.end(),
              [](const ObjectLights& a, const ObjectLights& b) { return a.id < b.id; });
}

void Simulation::write_snapshot(Snapshot& out) const {
    out.tick = tick_;
    out.time = time();
    out.time_of_day = time_of_day_;
    out.night = night();
    out.event_frequency_factor = freeplay_.event_frequency_factor;
    out.freeplay = setup_.freeplay;
    out.freeplay_score = freeplay_.score;
    out.freeplay_events = freeplay_.active_events;
    out.freeplay_tasks = freeplay_.tasks_view;
    out.freeplay_over = freeplay_.over;
    out.script_audio = script_audio_;
    out.weather = freeplay_.weather;
    if (time() < freeplay_.hail_until) {
        out.weather.hail = true;
        out.weather.rain = 0.25f;
    }
    out.weather_now = weather_.now();
    out.weather_target = weather_.target();
    out.weather_grids = weather_.view();
    write_vehicle_snow(out);
    out.look_overrides = look_overrides_;
    write_effects(out);
    out.mission_objectives = mission_.objectives;
    out.mission_countdown = mission_.countdown;
    out.mission = mission_.status;
    const auto& movers = world_.movers();
    out.objects.resize(movers.size());
    for (std::size_t i = 0; i < movers.size(); ++i) {
        const Mover& m = movers[i];
        ObjectState& s = out.objects[i];
        s.id = m.id;
        s.flags = world_.flags(m.slot) | (m.actions.empty() ? 0u : static_cast<std::uint32_t>(kBusy)) |
                  (is_player_unit(m.id) ? static_cast<std::uint32_t>(kPlayerUnit) : 0u);
        // Under a roof: map residents and people who walked in. A script's "virtual house" people stand out in the
        // world, and a casualty stays in sight to be found.
        const auto house_slot = m.house && m.house_entry != HouseEntry::Assigned
                                    ? world_.slot(m.house) : World::kNoSlot;
        const PersonState* indoors = house_slot != World::kNoSlot ? persons_.find(m.id) : nullptr;
        if ((s.flags & kUnplaced) || (house_slot != World::kNoSlot &&
            world_.kind(house_slot) == ObjectKind::OpenHouse && !(world_.flags(house_slot) & kRoofOff) &&
            !(indoors && (indoors->injured || indoors->dead)))) {
            s.flags |= kHidden;
        }
        s.position = world_.position(m.slot);
        if (m.vehicle && !(s.flags & kUnplaced)) {
            const auto* carrier = world_.mover(m.vehicle);
            if (carrier && !carrier->actions.empty() && !(world_.flags(carrier->slot) & (kHidden | kUnplaced))) {
                const auto& job = carrier->actions.front();
                if (job.type == Action::Type::WaterAir && job.subject == m.id && job.timer > 0 &&
                    static_cast<WaterAirKind>(job.mode) == WaterAirKind::LetDownEngineer) {
                    const auto from = world_.position(carrier->slot);
                    const float t = std::clamp(1 - job.value / job.timer, 0.f, 1.f);
                    s.position = {std::lerp(from.x, job.target.x, t), std::lerp(from.y, job.target.y, t),
                                  std::lerp(from.z, job.target.z, t)};
                    s.flags = (s.flags & ~(kHidden | kInVehicle | kCommandable)) | kNotSelectable | kBusy;
                }
            }
        }
        s.heading = m.heading;
        s.speed = m.speed;
        s.rotation = world_.rotation(m.slot);
        s.equipment = equipment(m.id);
        s.vehicle_type = (s.flags & kPlayerUnit) && world_.kind(m.slot) == ObjectKind::Vehicle
                             ? vehicle_type(m.id)
                             : 0;
        if (occupied_getaway(*this, m) || (!m.actions.empty() && m.actions.front().type == Action::Type::Evade))
            s.flags |= kFleeingSuspect;
        s.animation = m.animation;
        s.hand_model = m.hand_model;
        s.action = m.actions.empty() ? 0 : static_cast<std::uint8_t>(static_cast<int>(m.actions.front().type) + 1);
        s.sustained = m.sustained ? static_cast<std::uint8_t>(static_cast<int>(m.sustained->type) + 1) : 0;
        write_pose(m, s);
        s.health = 1;
        if (world_.kind(m.slot) == ObjectKind::Vehicle && !m.gave_up && !m.actions.empty() &&
            m.actions.front().type == Action::Type::Evade)
            s.flags |= kFleeingSuspect;
        if (world_.kind(m.slot) == ObjectKind::Vehicle && fire_.is_smoking(m.id) && !fire_.is_burning(m.id))
            s.flags |= kSmoking;
        if (const PersonState* p = persons_.find(m.id)) {
            const float limit = p->injured ? p->max_life : p->max_health;
            const float value = p->injured ? p->life : p->health;
            s.health = limit > 0 ? std::clamp(value / limit, 0.f, 1.f) : 0.f;
            s.flags |= p->dead ? kDead : p->injured ? kInjured : 0u;
            if (p->injured && p->animal_casualty()) s.flags |= kAnimalCasualty;
            if (p->role == PersonRole::Gangster && p->fleeing && !p->arrested && !p->dead && !p->injured)
                s.flags |= kFleeingSuspect;
            if (p->dying > 0) {
                s.flags |= kDying;
                s.health = std::clamp(p->dying / persons_.rules().revival_reserve, 0.0f, 1.0f);
            }
            s.flags |= p->carried_by ? kCarried : 0u;
            s.patient = p->carrying;
            write_person_pose(*p, s.pose);
        } else if (const float max_energy = fire_.max_energy(m.id); max_energy > 0) {
            s.health = std::clamp(fire_.energy(m.id) / max_energy, 0.0f, 1.0f);
        }
    }
    // Objects a script created and never moved (BFERF's triage tags): where they are, to be drawn.
    bool added = false;
    for (const ObjectId id : created_) {
        const std::uint32_t slot = world_.slot(id);
        if (slot == World::kNoSlot || world_.mover(id)) {
            continue;
        }
        ObjectState& s = out.objects.emplace_back();
        s.id = id;
        s.flags = world_.flags(slot);
        if (s.flags & kUnplaced) s.flags |= kHidden;
        s.position = world_.position(slot);
        s.rotation = world_.rotation(slot);
        s.health = 1;
        added = true;
    }
    if (added) {
        std::sort(out.objects.begin(), out.objects.end(),
                  [](const ObjectState& a, const ObjectState& b) { return a.id < b.id; });
    }
    // Who treats whom this tick.
    for (const PersonState& p : persons_.all()) {
        if (p.healer && persons_.being_treated(p, tick_)) {
            const auto it = std::lower_bound(out.objects.begin(), out.objects.end(), p.healer,
                                             [](const ObjectState& o, ObjectId id) { return o.id < id; });
            if (it != out.objects.end() && it->id == p.healer) {
                it->patient = p.id;
            }
        }
    }
    write_struggles(out); // arrests and fist fights, for drawing
    if (!animation_names_ || animation_names_->size() != animations_.size()) {
        animation_names_ = std::make_shared<const std::vector<std::string>>(animations_);
    }
    out.animation_names = animation_names_;
    write_lights(out);
    out.game_speed = game_speed_;
    out.money = money_;
    write_fleet(out);
    out.camera_min_z = camera_min_z_;
    out.camera_max_z = camera_max_z_;
    out.traffic_enabled = setup_.traffic;
    out.kind_counts.fill(0);
    for (std::size_t s = 0; s < world_.size(); ++s) {
        const auto k = static_cast<std::size_t>(world_.kind(static_cast<std::uint32_t>(s)));
        if (k < out.kind_counts.size()) {
            ++out.kind_counts[k];
        }
    }
    out.events.clear(); // DamageDone is for scripts only
    std::ranges::copy_if(events_, std::back_inserter(out.events),
                         [](const Event& e) { return !std::holds_alternative<event::DamageDone>(e); });
    auto& spawned = out.spawned.refill();
    spawned.clear();
    for (const auto& t : traffic_) {
        if (t.spawner >= spawners_.size()) continue; // already placed on the map
        spawned.push_back({t.id, t.prototype, {}, world_.mover(t.id) && world_.mover(t.id)->vehicle_like()});
    }
    for (const ObjectId id : created_) {
        const std::uint32_t s = world_.slot(id);
        if (s != World::kNoSlot) {
            spawned.push_back({id, world_.prototype(s), world_.name(s), world_.kind(s) == ObjectKind::Vehicle});
        }
    }
    std::sort(spawned.begin(), spawned.end(),
              [](const Snapshot::Spawned& a, const Snapshot::Spawned& b) { return a.id < b.id; });
    fire_.write_emitters(out.fire_emitters);
    // Nothing is to be seen of what a callout has not revealed yet.
    std::erase_if(out.fire_emitters, [&](const FireEmitter& e) { return callouts_.hides(e.object); });
    fire_.write_burn_amounts(out.burn_amounts);
    fire_.write_ignition_progress(out.ignition_progress);
    out.wind_direction = fire_.wind_direction();
    out.sounds.assign(sounds_.begin(), sounds_.end());
    // An unplaced helper owns the lifetime only. Clients interpolate the sample's
    // own positions instead of looking up the helper at the origin.
    for (auto& sound : out.sounds) {
        const auto slot = world_.slot(sound.object);
        if (slot != World::kNoSlot && (world_.flags(slot) & kUnplaced)) sound.object = {};
    }
    out.wind_speed = fire_.wind_speed();
    out.data = world_.data().view();
    out.tags = world_.tag_view();
    out.timers = world_.timers().view(dt_);
    out.script_events = world_.events().view();
    out.config = world_.config().view();
    out.callouts = callouts_.view();
    write_hoses(out.hoses.refill());
    out.water_tanks.clear();
    for (const auto& [id, tank] : water_tanks_) out.water_tanks.push_back(tank);
    std::ranges::sort(out.water_tanks, {}, &WaterTank::vehicle);
    out.agent_jets.assign(jets_.begin(), jets_.end());
    out.recent_fire_events.assign(recent_fire_events_.begin(), recent_fire_events_.end());
    out.recent_combat_events.assign(recent_combat_events_.begin(), recent_combat_events_.end());
    out.blood.clear();
    for (const PersonState& p : persons_.all()) {
        if (p.bleeding > 0 || p.blood_puddle) {
            out.blood.push_back({p.id, p.bleeding, p.blood_puddle});
        }
    }
    std::sort(out.blood.begin(), out.blood.end(),
              [](const BloodState& a, const BloodState& b) { return a.id < b.id; });
    out.vehicle_dents = dents_;
    write_scenes(out);
    // Children scripts switched (in id order: anims_ is a map).
    auto& children = out.child_states.refill();
    children.clear();
    for (const auto& [id, anim] : world_.anim_states()) {
        const model::UnitPrototype* u = anim.children.empty() && anim.doors.empty() ? nullptr : unit(id);
        const auto* rig = aerial(id);
        const bool mesh = anim.started >= 0 && world_.kind(world_.slot(id)) != ObjectKind::Person;
        if (!u && anim.doors.empty() && !rig && !mesh) continue;
        ChildStates states{id, {}, {}, {}};
        if (mesh) {
            states.animation = anim.animation;
            states.started = anim.started;
            states.offset = anim.time;
            states.playing = anim.playing;
        }
        if (rig && rig->active()) {
            states.lift = rig->lift;
            states.joints = rig->joints();
        }
        // A vehicle's doors go out one by one as "door:<child id>", whatever a script named them by.
        const bool vehicle = world_.kind(world_.slot(id)) == ObjectKind::Vehicle;
        for (const bool swings : {false, true})
        for (const auto& [key, d] : anim.doors) {
            if (key.starts_with("swing:") != swings) continue;
            const DoorMotion motion{key, d.start_pose, d.open, d.started, d.duration, d.hold};
            if (key.starts_with("swing:")) {
                const std::string door = "door:" + key.substr(6);
                // Not over one that a script holds open; a script's shut door gives way.
                const auto other = std::find_if(states.doors.begin(), states.doors.end(),
                                                [&](const DoorMotion& o) { return o.attachment == door; });
                DoorMotion swung = motion;
                swung.attachment = door;
                if (other == states.doors.end()) {
                    states.doors.push_back(swung);
                } else if (!other->open) {
                    *other = swung;
                }
                continue;
            }
            states.doors.push_back(motion);
            if (!vehicle || !u || key.empty()) continue;
            for (const model::UnitDoor& leaf : u->doors) {
                if (key == "type:" + std::to_string(static_cast<int>(leaf.use)) || key == lower_ascii(leaf.name)) {
                    states.doors.push_back(motion);
                    states.doors.back().attachment = "door:" + std::to_string(leaf.id);
                    // Hinged doors swing briskly, whatever time the script gave; cargo ramps do not.
                    if (leaf.use != model::DoorUse::Special) {
                        states.doors.back().duration = std::min(d.duration, 0.35f);
                    }
                }
            }
        }
        if (u) for (const model::UnitChild& c : u->children) {
            const auto it = anim.children.find(lower_ascii(c.name));
            if (it != anim.children.end()) {
                (it->second ? states.on : states.off).push_back(c.id);
            }
        }
        if (mesh || !states.on.empty() || !states.off.empty() || !states.doors.empty() ||
            !states.joints.empty()) {
            children.push_back(std::move(states));
        }
    }
    write_player(kHostPlayer, watched_, out);
    out.fire_stats = fire_.stats();
    if (fire_params_requested_) {
        out.fire_params = fire_.params();
        fire_params_requested_ = false;
    } else {
        out.fire_params.reset();
    }
}

void Simulation::write_player(PlayerId player, ObjectId watched, Snapshot& out) const {
    const PlayerView& view = view_of(player);
    out.camera_jump = view.jumps;
    out.camera_jump_eye = view.jump_eye;
    out.script_camera = view.camera;
    const auto groups = groups_.find(player.value);
    for (std::size_t g = 0; g < out.groups.size(); ++g) {
        if (groups == groups_.end()) {
            out.groups[g].clear();
        } else {
            out.groups[g].assign(groups->second[g].begin(), groups->second[g].end());
        }
    }
    out.selected.clear();
    world_.for_each_selected(player, [&](ObjectId id) { out.selected.push_back(id); });
    std::sort(out.selected.begin(), out.selected.end());
    // A message about an object is for its owner (everybody, if it has none).
    out.messages.clear();
    for (const TextMessage& m : messages_) {
        const std::uint32_t s = m.object ? world_.slot(m.object) : World::kNoSlot;
        if (s == World::kNoSlot || world_.owner(s) == kNoPlayer || world_.owner(s) == player) {
            out.messages.push_back(m);
        }
    }
    out.script_ui = world_.script_ui().view(player);
    out.watched = watched;
    out.watched_route.clear();
    if (const Mover* m = world_.mover(watched)) {
        if (m->next < m->route.size()) {
            out.watched_route.push_back(world_.position(m->slot));
            for (std::size_t i = m->next; i < m->route.size(); ++i) {
                out.watched_route.push_back(m->route[i].position);
            }
        }
    }
    fire_.write_object_fires(watched, out.watched_fires);
    out.watched_heat_dose = watched ? fire_.heat_dose(watched) : 0.0f;
    out.watched_smoke_fed = watched ? fire_.smoke_fed(watched) : 0.0f;
}

void interpolate(const ObjectState& a, const ObjectState& b, float t, Vec3& position, Mat3& rotation) {
    position = lerp(a.position, b.position, t);
    if ((a.flags & kUpright) && (b.flags & kUpright)) {
        rotation = rotation_z(a.heading + wrap_angle(b.heading - a.heading) * t);
        return;
    }
    // Tilted (a vehicle on a slope): blend the forward and up axes and square them again. A
    // big jump (placed, turned by a script) is not blended.
    const Vec3 xa{a.rotation.m[0][0], a.rotation.m[1][0], a.rotation.m[2][0]};
    const Vec3 xb{b.rotation.m[0][0], b.rotation.m[1][0], b.rotation.m[2][0]};
    const Vec3 za{a.rotation.m[0][2], a.rotation.m[1][2], a.rotation.m[2][2]};
    const Vec3 zb{b.rotation.m[0][2], b.rotation.m[1][2], b.rotation.m[2][2]};
    auto dot = [](Vec3 u, Vec3 v) { return u.x * v.x + u.y * v.y + u.z * v.z; };
    if (dot(xa, xb) < 0.8f || dot(za, zb) < 0.8f) {
        rotation = t < 0.5f ? a.rotation : b.rotation;
        return;
    }
    auto normalize = [&](Vec3 v) { return v * (1 / std::sqrt(std::max(dot(v, v), 1e-12f))); };
    const Vec3 x = normalize(lerp(xa, xb, t));
    Vec3 z = lerp(za, zb, t);
    z = normalize(z - x * dot(z, x));
    const Vec3 y{z.y * x.z - z.z * x.y, z.z * x.x - z.x * x.z, z.x * x.y - z.y * x.x};
    for (int i = 0; i < 3; ++i) {
        const float xi = i == 0 ? x.x : i == 1 ? x.y : x.z;
        const float yi = i == 0 ? y.x : i == 1 ? y.y : y.z;
        const float zi = i == 0 ? z.x : i == 1 ? z.y : z.z;
        rotation.m[i] = {xi, yi, zi};
    }
}

} // namespace oe::sim
