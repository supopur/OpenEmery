// Water and air: landing stages, diving, boats, rescue helicopters and bridge points
// (docs/sim.md, "Water and air"). Everything the original does that is not documented is
// marked likely.
#include "movement_rules.hpp"
#include "simulation_names.hpp"
#include "oe/model/liquid.hpp"
#include "oe/model/vehicle_type.hpp"
#include "oe/sim/boat_launch.hpp"
#include "oe/sim/crew.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <numbers>
#include <string_view>
#include <type_traits>
#include <utility>

namespace oe::sim {
namespace {

constexpr float kRopeReach = 30;      // horizontal gap between the aircraft and its target
constexpr float kHoistSeconds = 3;     // likely
constexpr float kEngineerSeconds = 2;  // before the engineer leaves the passenger seat
constexpr float kFollowDistance = 400; // preferred following distance
constexpr float kFollowArrival = 1000;
constexpr float kBridgePointRadius = 300;

// Use the grid's copy. The caller that loaded the terrain table need not
// keep the source data alive as scripts change the map.
const model::TerrainType* area_type(const NavGrid& grid, const std::string& name) {
    const auto& types = grid.types();
    const auto found = std::find_if(types.begin(), types.end(), [&](const auto& t) {
        return detail::equal_ci(t.name, name);
    });
    return found == types.end() ? nullptr : &*found;
}

ObjectId engineer_passenger(const Simulation& sim, ObjectId vehicle) {
    const auto& world = sim.world();
    if (const auto* m = world.mover(vehicle)) {
        for (const ObjectId id : m->passengers) {
            const auto slot = world.slot(id);
            if (slot != World::kNoSlot &&
                (has_person_task(sim.unit(id), kEngineerTask) ||
                 has_crew_command(world, slot, sim.compat_rules(), "repair_commands", {"Repair"}))) return id;
        }
    }
    return kNoObject;
}

bool starts_with_ci(std::string_view s, std::string_view prefix) {
    if (s.size() < prefix.size()) {
        return false;
    }
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(s[i])) != std::tolower(static_cast<unsigned char>(prefix[i]))) {
            return false;
        }
    }
    return true;
}

} // namespace

void Simulation::build_water_air(const model::Map& map) {
    inactive_liquids_.clear();
    liquid_names_.clear();
    liquid_surfaces_.clear();
    for (std::size_t i = 0; i < map.entities.size(); ++i) {
        const auto& e = map.entities[i];
        if (e.kind == model::MapEntityKind::Liquid && e.area && e.area->points.size() >= 2)
            liquid_surfaces_.push_back({static_cast<std::uint32_t>(i), model::liquid_surface(e)});
        if (e.kind == model::MapEntityKind::Liquid && !e.name.empty())
            liquid_names_.emplace_back(static_cast<std::uint32_t>(i), e.name);
    }
    landing_stages_.clear();
    bridge_points_.clear();
    for (const auto& e : map.entities) {
        if (e.kind == model::MapEntityKind::WaitingPoint && e.waiting && (e.waiting->type == 6 || e.waiting->type == 7)) {
            LandingStage s;
            s.id = e.id;
            s.name = e.name;
            s.centre = e.waiting->centre;
            s.direction = e.waiting->direction;
            s.radius = e.waiting->radius;
            s.trailer = e.waiting->type == 6;
            s.active = e.waiting->active;
            s.click_radius = e.waiting->click_radius > 0 ? e.waiting->click_radius : s.radius;
            landing_stages_.push_back(std::move(s));
            continue;
        }
        // An oriented installation volume gives both banks. Keep support
        // for named point markers on maps without explicit bridge geometry.
        if (e.kind == model::MapEntityKind::Volume && e.points.size() == 2) {
            const auto a = e.points.front(), b = e.points.back();
            if (distance_xy(a, b) > 0 && distance_xy(a, b) <= 200000) {
                bridge_points_.push_back({e.id, e.name, (a + b) * 0.5f, a, b, false, e.reference,
                                          e.widths.empty() ? 0.0f : e.widths.front()});
            }
            continue;
        }
        if (e.kind == model::MapEntityKind::Decal || e.kind == model::MapEntityKind::Street ||
            e.kind == model::MapEntityKind::Path) {
            continue;
        }
        if (starts_with_ci(e.name, "bridge_install") || starts_with_ci(e.name, "bridgeinstall") ||
            starts_with_ci(e.name, "bridge install")) {
            Vec3 c;
            if (e.area && !e.area->points.empty()) {
                for (const Vec3& p : e.area->points) {
                    c = c + p;
                }
                c = c * (1.0f / static_cast<float>(e.area->points.size()));
            } else if (!e.points.empty()) {
                c = e.points[0];
            } else if (e.bounds) {
                c = (e.bounds->min + e.bounds->max) * 0.5f;
            }
            bridge_points_.push_back({e.id, e.name, c, c, c});
        }
    }
    const auto& env = map.environment;
    const auto d = env.current_direction;
    const float len = std::hypot(d.x, d.y, d.z);
    if (len > 0 && std::isfinite(len) && std::isfinite(env.current_max) &&
        env.current_min >= 0 && env.current_max >= env.current_min) {
        current_direction_ = d * (1 / len);
        current_against_ = env.current_min;
        current_along_ = env.current_max;
    }
    refresh_water_areas();
    refresh_water_clearance();
}

void Simulation::refresh_water_clearance() {
    // The top of the simulation's vehicle collision box is 150 units above the origin.
    for (std::uint32_t c = 0; c < grid_.width() * grid_.height(); ++c) {
        if (!grid_.water_under_street(c)) continue;
        const Vec3 at = grid_.cell_center(c);
        const auto water = water_height(at.x, at.y);
        const auto deck = grid_.deck_height(at.x, at.y);
        // A slipway slopes below the liquid, a bridge crosses above it.
        // A boat can pass over the first or fit under the second.
        grid_.set_water_clearance(c, water && deck && (*deck < *water || *deck >= *water + 150));
    }
}

void Simulation::refresh_water_areas() {
    water_areas_.clear();
    dive_area_ = false;
    for (std::uint32_t i = 0; i < virtual_areas_.size(); ++i) {
        const auto& area = virtual_areas_[i];
        if (area.removed || area.terrain.empty()) continue;
        const auto* t = area_type(grid_, area.terrain);
        if (!t) continue;
        const bool dive = t->speed_of(MoverClass::Diver) > 0;
        const bool vessel = t->speed_of(MoverClass::Boat) > 0 || t->speed_of(MoverClass::Ship) > 0;
        if (dive || (vessel && t->speed_of(MoverClass::Car) == 0)) {
            water_areas_.push_back({i, dive});
            dive_area_ |= dive;
        }
    }
    // A grid-only map has no virtual terrain. Its water type supplies the diver mask.
    if (water_areas_.empty() && !grid_.empty() && grid_.types()[NavGrid::kWater].speed_of(MoverClass::Diver) > 0) {
        for (std::uint32_t c = 0; c < grid_.width() * grid_.height() && !dive_area_; ++c)
            dive_area_ = grid_.type_of_cell(c) == NavGrid::kWater;
    }
}

std::optional<float> Simulation::water_height(float x, float y) const {
    std::optional<float> top;
    for (const auto& liquid : liquid_surfaces_) {
        if (!liquid_active(liquid.entity)) continue;
        if (const auto z = liquid.surface.height(x, y); z && (!top || *z > *top)) top = *z;
    }
    return top;
}

float Simulation::water_speed_factor(Vec3 direction) const {
    if (current_against_ == 1 && current_along_ == 1) return 1;
    const float len = std::hypot(direction.x, direction.y, direction.z);
    if (!(len > 0)) return 1;
    const auto d = current_direction_;
    const float cosine = (direction.x * d.x + direction.y * d.y + direction.z * d.z) / len;
    const float angle = std::acos(std::clamp(cosine, -1.0f, 1.0f)) * (2 / std::numbers::pi_v<float>);
    return angle < 1 ? std::lerp(current_along_, 1.f, angle) : std::lerp(1.f, current_against_, angle - 1);
}

// --- Queries ------------------------------------------------------------------------

Vec3 LandingStage::point(float factor) const {
    return centre + direction * (factor * radius);
}

const LandingStage* Simulation::stage_at(bool trailer, Vec3 point, bool click) const {
    const LandingStage* best = nullptr;
    float nearest = 0;
    for (const auto& stage : landing_stages_) {
        if (!stage.active || stage.trailer != trailer || !(stage.radius > 0)) continue;
        const Vec3 delta = point - stage.centre;
        const float distance = std::hypot(delta.x, delta.y, delta.z);
        if (distance <= (click ? stage.click_radius : stage.radius) && (!best || distance < nearest)) {
            nearest = distance;
            best = &stage;
        }
    }
    return best;
}

const LandingStage* Simulation::trailer_stage(std::uint32_t id) const {
    for (const auto& stage : landing_stages_) {
        if (stage.id == id && stage.active && stage.trailer) return &stage;
    }
    return nullptr;
}

std::optional<Vec3> Simulation::landing_point(const LandingStage& stage, float factor) const {
    if (!stage.active || !(stage.radius > 0) || !std::isfinite(factor)) return std::nullopt;
    const Vec3 point = stage.point(factor);
    const auto cls = factor > 0 ? MoverClass::Boat : MoverClass::SquadCar;
    auto stand = grid_.nearest_passable(cls, point, std::min(stage.radius, 600.f));
    if (!stand || distance_xy(*stand, stage.centre) > stage.radius) return std::nullopt;
    if (factor > 0) stand->z = water_height(stand->x, stand->y).value_or(stage.centre.z);
    return stand;
}

Simulation::CrewExit Simulation::crew_exit(ObjectId vehicle, ObjectId person) const {
    const auto* carrier = world_.mover(vehicle);
    const auto* crew = world_.mover(person);
    if (!carrier || !crew || crew->vehicle != vehicle || carrier->airborne) return CrewExit::Blocked;
    const auto cls = carrier->params.mover_class;
    if (cls != MoverClass::Boat && cls != MoverClass::Ship &&
        vehicle_type(vehicle) != model::vehicle_type::kRescueBoat) {
        return CrewExit::Door;
    }
    // A normal door exit also takes a carried patient out. Keep them aboard
    // for the landing stage transfer instead of dropping them into the water.
    const auto* state = persons_.find(person);
    if (!state || state->carrying || state->carried_by || !world_.find_command(crew->slot, "Dive")) {
        return CrewExit::Blocked;
    }
    // Fuchsburg gives Dive to boat crews too. Its Dive.CheckPossible requires
    // this extra qualification, which the base game does not declare.
    const auto& lists = compat_rules().lists;
    if (const auto it = lists.find("diver_markers"); command_loaded_ && it != lists.end()) {
        bool qualified_only = false;
        for (const auto& marker : it->second) {
            if (!command_loaded_(marker)) continue;
            if (world_.find_command(crew->slot, marker)) return CrewExit::Swim;
            qualified_only = true;
        }
        if (qualified_only) return CrewExit::Blocked;
    }
    return CrewExit::Swim;
}

std::optional<Vec3> launch_target(const Simulation& sim, const LandingStage& stage) {
    if (!stage.active || !stage.trailer || !(stage.click_radius > 0) || sim.grid().empty()) return std::nullopt;
    const auto desired = stage.point(0.7f);
    const auto candidate = [&](Vec3 p) -> std::optional<Vec3> {
        p.z = sim.water_height(p.x, p.y).value_or(stage.centre.z);
        const auto* match = sim.stage_at(true, p, true);
        if (!match || match->id != stage.id || !sim.water_at(p)) return std::nullopt;
        return p;
    };
    if (const auto click = candidate(desired)) return click;
    // The logical water area can end short of the painted river or a
    // bridge deck can cover the nominal click. Search on both sides of
    // the ramp at half-cell intervals, bounded even on oversized maps.
    const auto step = std::max(sim.grid().cell_size() * 0.5f, stage.click_radius / 16);
    std::optional<Vec3> best;
    float distance = 0;
    for (int y = -16; y <= 16; ++y) {
        for (int x = -16; x <= 16; ++x) {
            const auto p = stage.centre + Vec3{static_cast<float>(x) * step, static_cast<float>(y) * step, 0};
            const auto d = distance_sq_xy(p, desired);
            if ((best && d >= distance) || distance_xy(p, stage.centre) > stage.click_radius) continue;
            if (const auto click = candidate(p)) {
                best = click;
                distance = d;
            }
        }
    }
    return best;
}

bool Simulation::landing_stage_free(const LandingStage& stage) const {
    if (!stage.active) return false;
    for (std::uint32_t s = 0; s < world_.size(); ++s) {
        if (world_.kind(s) == ObjectKind::Vehicle && distance_xy(world_.position(s), stage.centre) < stage.radius) {
            return false;
        }
    }
    return true;
}

float BridgePoint::distance_to_span(Vec3 point) const {
    const auto offset = point - start;
    const auto span = end - start;
    const auto length_sq = span.x * span.x + span.y * span.y + span.z * span.z;
    const auto dot = offset.x * span.x + offset.y * span.y + offset.z * span.z;
    const auto closest = length_sq > 0 ? span * std::clamp(dot / length_sq, 0.f, 1.f) : Vec3{};
    const auto d = offset - closest;
    return std::hypot(d.x, d.y, d.z);
}

Vec3 BridgePoint::nearer_bank(Vec3 point) const {
    const auto a = point - start, b = point - end;
    return std::hypot(a.x, a.y, a.z) <= std::hypot(b.x, b.y, b.z) ? start : end;
}

const BridgePoint* Simulation::bridge_point(std::uint32_t id) const {
    const auto it = std::ranges::find(bridge_points_, id, &BridgePoint::id);
    return it != bridge_points_.end() ? &*it : nullptr;
}

bool Simulation::bridge_in_use(const BridgePoint& point) const {
    // The active action owns the crossing. Interrupting or removing the
    // actor releases the reservation even when no completion callback runs.
    return std::ranges::any_of(world_.movers(), [&](const Mover& m) {
        if (m.actions.empty()) return false;
        const auto& a = m.actions.front();
        return a.type == Action::Type::WaterAir && a.mode == static_cast<std::uint8_t>(WaterAirKind::CrossBridge) &&
               a.started && a.phase && a.path == point.id;
    });
}

bool Simulation::bridge_point_free(const BridgePoint& point) const {
    if (point.installed) return false;
    for (std::uint32_t s = 0; s < world_.size(); ++s) {
        const auto& state = world_.water_air(world_.id(s));
        if (!state.is_bridge) continue;
        if (state.bridge_point ? *state.bridge_point == point.id :
            point.distance_to_span(world_.position(s)) < kBridgePointRadius) return false;
    }
    return true;
}

const LandingStage* Simulation::nearest_landing_stage(bool trailer, Vec3 p, float reach, bool free_only) const {
    const LandingStage* best = nullptr;
    float best_d = 0;
    for (const LandingStage& s : landing_stages_) {
        const float d = distance_xy(p, s.centre);
        if (!s.active || s.trailer != trailer || d > s.radius + reach || (free_only && !landing_stage_free(s))) {
            continue;
        }
        if (!best || d < best_d) {
            best = &s;
            best_d = d;
        }
    }
    return best;
}

std::optional<std::uint32_t> Simulation::dive_site(Vec3 p) const {
    const auto contains = [&](const VirtualArea& area) {
        return p.x >= area.low.x && p.x <= area.high.x && p.y >= area.low.y && p.y <= area.high.y &&
               point_in_area(area.polygon, p);
    };
    for (const auto site : water_areas_) {
        if (site.dive && contains(virtual_areas_[site.index])) return site.index;
    }
    // A map loaded without a terrain table can still name a search area for
    // callbacks. Traversability and admission to Dive then come from the grid.
    if (!setup_.terrain_types) {
        for (std::uint32_t i = 0; i < virtual_areas_.size(); ++i) {
            const auto& area = virtual_areas_[i];
            if (!area.removed && same_command_name(area.terrain, "Diver") && contains(area))
                return i;
        }
    }
    return std::nullopt;
}

bool Simulation::is_submergible(Vec3 p) const {
    if (water_areas_.empty())
        return grid_.speed(MoverClass::Diver, p.x, p.y) > 0 && grid_.speed(MoverClass::Car, p.x, p.y) == 0;
    return dive_site(p).has_value();
}

bool Simulation::water_at(Vec3 point, bool check_deep_water) const {
    if (!std::isfinite(point.z)) return false;
    const auto cell = grid_.cell_at(point.x, point.y);
    if (!cell) return false;
    if (water_areas_.empty()) {
        if (!grid_.water_cell(*cell) && !grid_.water_under_street(*cell)) return false;
    } else {
        const auto contains = [&](const WaterArea& site) {
            const auto& a = virtual_areas_[site.index];
            if (point.x < a.low.x || point.x > a.high.x || point.y < a.low.y || point.y > a.high.y)
                return false;
            if (!check_deep_water && a.low.z < a.high.z && !(a.low.z < point.z && point.z < a.high.z))
                return false;
            // A custom site that permits cars can be dived at but is not water for Game::IsWater.
            if (site.dive) {
                const auto* t = area_type(grid_, a.terrain);
                if (!t || t->speed_of(MoverClass::Car) > 0) return false;
            }
            return point_in_area(a.polygon, point);
        };
        if (!std::any_of(water_areas_.begin(), water_areas_.end(), contains)) return false;
    }
    // A flooded crossing is water. Only a road above it separates the two levels.
    if (const auto deck = grid_.deck_height(point.x, point.y); deck && point.z >= *deck - 50) {
        const auto surface = water_height(point.x, point.y);
        if (!surface || *deck > *surface) return false;
    }
    return true;
}

bool Simulation::inside_water(ObjectId object) const {
    const WaterAirState& st = world_.water_air(object);
    if (st.inside_water >= 0) {
        return st.inside_water != 0;
    }
    const std::uint32_t s = world_.slot(object);
    if (s == World::kNoSlot || grid_.empty() || (world_.flags(s) & (kInVehicle | kCarried))) {
        return false;
    }
    const Vec3 p = world_.position(s);
    // At sea, maps can use the coarse water mask beyond the polygons.
    // A ship can sail there (Mission 12). The mask must not widen a
    // virtual object's exact boundary for Game::IsWater.
    const auto cell = grid_.cell_at(p.x, p.y);
    const bool open_water = cell && grid_.type_of_cell(*cell) == NavGrid::kWater;
    if (!open_water && !water_at(p)) return false;
    // An object can stand on a roof in the flood area. Only a surface above
    // the liquid supports it out of the water. Submerged props do not.
    const auto surface = water_height(p.x, p.y);
    const float level = surface.value_or(terrain_height(p.x, p.y));
    if (p.z > level + 20) {
        const auto support = engineer_support(p + Vec3{0, 0, 20});
        if (support && *support > level) return false;
    }
    if (world_.kind(s) != ObjectKind::Vehicle) return true;
    // A high trestle may overhang the river with no deck under the vehicle's centre.
    // On maps with no liquid mesh keep the terrain-relative clearance for deep riverbeds.
    return p.z <= surface.value_or(level + 800);
}

std::int32_t Simulation::vehicle_type(ObjectId object) const {
    const std::uint32_t s = world_.slot(object);
    if (s == World::kNoSlot || world_.kind(s) != ObjectKind::Vehicle) {
        return 0;
    }
    if (const Mover* m = world_.mover(object); m && m->role >= 0) {
        return m->role;
    }
    const model::UnitPrototype* u = unit(object);
    return u ? u->type : 0;
}

bool is_service_helicopter(std::int32_t type) {
    namespace vt = model::vehicle_type;
    return type == vt::kPoliceHeli || type == vt::kAmbulanceRhc || type == vt::kThwRescueHeli;
}

bool helicopter_on_ground(const Simulation& sim, ObjectId id) {
    if (!is_service_helicopter(sim.vehicle_type(id))) return false;
    const auto at = sim.world().position(sim.world().slot(id));
    return at.z <= sim.landing_height(at) + kHeliGroundClearance;
}

bool Simulation::has_engineer_on_board(ObjectId vehicle) const {
    const auto slot = world_.slot(vehicle);
    if (slot == World::kNoSlot || world_.kind(slot) != ObjectKind::Vehicle) return false;
    const auto override_value = world_.water_air(vehicle).engineer_on_board;
    if (override_value >= 0) return override_value != 0;
    return bool(engineer_passenger(*this, vehicle));
}

ObjectId Simulation::follow_target(ObjectId vehicle) const {
    const Mover* m = world_.mover(vehicle);
    if (!m || m->actions.empty()) {
        return kNoObject;
    }
    const Action& a = m->actions.front();
    return a.type == Action::Type::WaterAir && a.mode == static_cast<std::uint8_t>(WaterAirKind::HeliFollow) &&
                   world_.exists(a.other)
               ? a.other
               : kNoObject;
}

float Simulation::landing_height(Vec3 point) const {
    float z = ground_height(point.x, point.y);
    // Flat decks have a solid shape as well as a terrain class. Do not snap an
    // aircraft underneath one up onto it, or onto an ordinary building roof.
    const Obstacle centre{point.x, point.y, 0, 0, 0, 0, 0, {}};
    aerial_obstacles_.near(point.x, point.y, 0, [&](const Obstacle& o) {
        if (o.z_max <= z || o.z_max > point.z || !overlaps(o, centre)) return;
        const auto slot = world_.slot(o.id);
        if (slot != World::kNoSlot && surface_lets_in(world_.prototype(slot), {MoverClass::HeliLanding}))
            z = o.z_max;
    });
    return z;
}

float Simulation::valid_landing_angle(ObjectId vehicle, ObjectId clicked, Vec3 p) const {
    const auto* heli = world_.mover(vehicle);
    if (!heli || !is_service_helicopter(vehicle_type(vehicle)) ||
        !std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return -1;
    const auto cls = MoverClass::HeliLanding;
    if (clicked && setup_.terrain_types) {
        const auto slot = world_.slot(clicked);
        if (slot == World::kNoSlot || !surface_lets_in(world_.prototype(slot), {cls})) return -1;
    } else if (!grid_.empty() && !grid_.passable(cls, p.x, p.y)) {
        return -1;
    }
    // Leave room around each shape when accepting the order. The approach
    // itself checks the actual pose, without this extra clearance.
    constexpr float margin = 8;
    for (const int degrees : {0, 45, 90, 135}) {
        if (helicopter_pose_clear(*heli, p, static_cast<float>(degrees) * kPi / 180, cls, margin))
            return static_cast<float>(degrees);
    }
    return -1;
}

std::optional<float> Simulation::engineer_support(Vec3 point) const {
    std::optional<float> height;
    if (grid_.empty() || grid_.passable(MoverClass::Civilian, point.x, point.y))
        height = ground_height(point.x, point.y);
    if (auto deck = grid_.deck_height(point.x, point.y); deck && *deck <= point.z)
        height = deck;
    // A roof may support the crew without being a helicopter landing pad.
    constexpr float radius = 18;
    aerial_obstacles_.near(point.x, point.y, radius, [&](Obstacle box) {
        if (box.z_max > point.z || (height && box.z_max <= *height) ||
            box.half_length < radius || box.half_width < radius) return;
        const auto slot = world_.slot(box.id);
        if (slot == World::kNoSlot || fire_.destroyed(box.id) ||
            (world_.flags(slot) & (kHidden | kUnplaced))) return;
        box.half_length -= radius;
        box.half_width -= radius;
        if (!overlaps(box, {point.x, point.y, 0, 0, 0, 0, 0, {}})) return;
        const auto kind = world_.kind(slot);
        if (kind == ObjectKind::House || kind == ObjectKind::OpenHouse ||
            surface_lets_in(world_.prototype(slot), {MoverClass::Civilian}))
            height = box.z_max;
    });
    return height;
}

bool Simulation::valid_engineer_drop(ObjectId vehicle, Vec3 p) const {
    const auto* heli = world_.mover(vehicle);
    if (!heli || vehicle_type(vehicle) != model::vehicle_type::kThwRescueHeli ||
        !has_engineer_on_board(vehicle) || !std::isfinite(p.x) || !std::isfinite(p.y)) return false;
    p.z = world_.position(heli->slot).z;
    return engineer_support(p).has_value();
}

bool Simulation::bridge_layer_empty(ObjectId vehicle) const {
    return world_.water_air(vehicle).bridge_empty;
}

// --- Commands -----------------------------------------------------------------------

bool Simulation::apply_water_air(const CommandMessage& msg) {
    using WaterAirCommands = CommandSet<cmd::WaterAirAction, cmd::SetWaterAir>;
    return WaterAirCommands::visit(
        [&](const auto& c) {
            using T = std::decay_t<decltype(c)>;
            if constexpr (!WaterAirCommands::contains<T>) {
                return false;
            } else {
                auto reject = [&](std::string why) {
                    events_.push_back(event::CommandRejected{
                        msg.issuer, static_cast<std::uint16_t>(msg.command.index()), std::move(why)});
                };
                if constexpr (std::is_same_v<T, cmd::WaterAirAction>) {
                    std::string reason;
                    if (!allowed(msg.issuer, c.object, reason)) {
                        reject(reason);
                    } else if (!world_.mover(c.object)) {
                        reject("the object cannot act");
                    } else if (!std::isfinite(c.value)) {
                        reject("not a number");
                    } else {
                        Action a;
                        a.type = Action::Type::WaterAir;
                        a.mode = static_cast<std::uint8_t>(c.kind);
                        if (c.kind == WaterAirKind::CrossBridge) a.path = c.bridge_point;
                        a.other = c.target;
                        a.value = std::max(0.0f, c.value);
                        push_action(c.object, a, c.insert);
                    }
                } else {
                    if (msg.issuer != kSystemPlayer) {
                        reject("only the game may do this");
                    } else if (!world_.exists(c.object) || !std::isfinite(c.value)) {
                        reject("no such object");
                    } else {
                        WaterAirState& st = world_.edit_water_air(c.object);
                        switch (c.what) {
                        case WaterAirValue::InsideWater: st.inside_water = c.value < 0 ? -1 : (c.value != 0 ? 1 : 0); break;
                        case WaterAirValue::Floatage:
                            if (c.value < 0 || !std::isfinite(st.floatage * c.value))
                                reject("invalid floatage factor");
                            else
                                st.floatage *= c.value;
                            break;
                        case WaterAirValue::BridgeEmpty: st.bridge_empty = c.value != 0; break;
                        case WaterAirValue::IsBridge:
                            st.is_bridge = c.value != 0;
                            if (!st.is_bridge) st.bridge_point.reset();
                            break;
                        case WaterAirValue::StreamStartWidth: st.stream_start_width = c.value; break;
                        case WaterAirValue::StreamEndWidth: st.stream_end_width = c.value; break;
                        case WaterAirValue::EngineerOnBoard:
                            st.engineer_on_board = c.value < 0 ? -1 : (c.value != 0 ? 1 : 0);
                            break;
                        }
                    }
                }
                return true;
            }
        },
        msg.command, false);
}

// --- Actions ------------------------------------------------------------------------

bool Simulation::start_water_air(Mover& m, Action& a) {
    const Vec3 pos = world_.position(m.slot);
    const bool flier = m.params.mover_class == MoverClass::Airplane;
    switch (static_cast<WaterAirKind>(a.mode)) {
    case WaterAirKind::CrossBridge: {
        const auto* site = bridge_point(a.path);
        if (!site || !site->installed || site->start == site->end ||
            m.vehicle || m.loaded_on || m.house || (!m.ground_vehicle() && !persons_.find(m.id))) return false;
        a.phase = 0;
        a.target = site->nearer_bank(pos);
        return true;
    }
    case WaterAirKind::Dive:
        return persons_.find(m.id) && !m.vehicle && inside_water(m.id) && is_submergible(pos);
    case WaterAirKind::EmptyBoat:
        return vehicle_type(m.id) == model::vehicle_type::kRescueBoat;
    case WaterAirKind::LiftWithRope: {
        const Mover* t = world_.mover(a.other);
        if (!flier || !t || !persons_.find(a.other) || t->vehicle || t->vehicle_like() ||
            (t->house && !a.agent) || m.stretcher_patient) return false;
        const auto type = vehicle_type(m.id);
        if (type == model::vehicle_type::kThwRescueHeli) return has_engineer_on_board(m.id);
        return type == model::vehicle_type::kAmbulanceRhc;
    }
    case WaterAirKind::LetDownEngineer: {
        if (!flier) return false;
        a.subject = engineer_passenger(*this, m.id);
        if (!a.subject) return false;
        a.target = pos;
        auto support = engineer_support(pos);
        if (!support) {
            const auto nearby = grid_.nearest_passable(MoverClass::Civilian, pos, 200);
            if (!nearby) return false;
            a.target = {nearby->x, nearby->y, pos.z};
            support = engineer_support(a.target);
            if (!support) return false;
        }
        a.target.z = *support;
        a.timer = a.value = kEngineerSeconds;
        if (!valid_engineer_drop(m.id, a.target) || pos.z < a.target.z || pos.z - a.target.z > kFlyHeight)
            return false;
        // A walkable cell below a gantry is not necessarily reachable from above.
        const auto mid = (pos + a.target) * 0.5f;
        const float reach = distance_xy(pos, a.target) * 0.5f + 18;
        const Obstacle corridor{mid.x, mid.y, reach, 18, heading_to(pos, a.target), a.target.z, pos.z, m.id};
        bool clear = true;
        aerial_obstacles_.near(mid.x, mid.y, reach + 18, [&](const Obstacle& o) {
            if (o.id != m.id && o.z_max > corridor.z_min && o.z_min < corridor.z_max && overlaps(corridor, o))
                clear = false;
        });
        return clear;
    }
    case WaterAirKind::HeliFollow:
        return flier && a.other != m.id && world_.exists(a.other);
    }
    return false;
}

namespace {
constexpr std::uint32_t kRecoverable = 2048;
} // namespace

void Simulation::leave_dive(const Mover& m, const Action& a) {
    if (a.type != Action::Type::WaterAir || static_cast<WaterAirKind>(a.mode) != WaterAirKind::Dive ||
        !a.phase) return;
    if (a.phase == kDiveSubmerged && !m.vehicle && !m.loaded_on &&
        !hidden_actors_.contains(m.id) && !(object_flags(m.id) & kObjectHidden))
        world_.set_flags(m.slot, world_.flags(m.slot) & ~kHidden);
    if (!a.agent && world_.water_air(m.id).inside_water == 1) world_.edit_water_air(m.id).inside_water = -1;
}

void Simulation::mark_dive_target(Action& a, Vec3 pos) {
    a.other = a.subject = kNoObject;
    const auto site = dive_site(pos);
    // In a mapped site, the area itself determines which wrecks can be marked. A grid-only
    // map has no search polygon, so use the nearest occupied wreck in the local water.
    float best = 250;
    for (std::uint32_t slot = 0; slot < world_.size(); ++slot) {
        const auto kind = world_.kind(slot);
        if ((kind != ObjectKind::Vehicle && kind != ObjectKind::Object) ||
            (world_.flags(slot) & (kHidden | kUnplaced))) continue;
        const auto at = world_.position(slot);
        const auto id = world_.id(slot);
        if (site) {
            const auto& area = virtual_areas_[*site];
            if (at.x < area.low.x || at.y < area.low.y || at.x > area.high.x || at.y > area.high.y ||
                !is_in_virtual_object(*site, at)) continue;
            if (same_command_name(world_.name(slot), "fgrr_signal")) {
                a.other = kNoObject;
                return;
            }
            // Bubble effects over a wreck have an origin below the surface but
            // unbounded map extents. They cannot fit under the site's ceiling.
            if (a.other || !std::isfinite(world_.radius(slot))) continue;
            if (area.high.z > area.low.z) {
                float top = at.z;
                const auto& up = world_.rotation(slot).m[2];
                if (const auto placed = dive_placements_.find(id); placed != dive_placements_.end() &&
                    placed->second.vertical == Vec3{up[0], up[1], up[2]}) {
                    top += placed->second.top_offset;
                } else if (const auto shapes = setup_.collision.find(detail::lower_ascii(world_.prototype(slot)));
                           shapes != setup_.collision.end()) {
                    for (const auto& shape : shapes->second)
                        top = std::max(top, obstacle_of(shape, at, world_.rotation(slot), id).z_max);
                }
                if (top > area.high.z) continue;
            }
        }
        const Mover* mover = world_.mover(id);
        if ((mover && mover->loaded_on) || vehicle_type(id) == model::vehicle_type::kRescueBoat) continue;
        if (site) {
            if (inside_water(id)) a.other = id;
        } else if (mover && mover->enclosed_person && distance_xy(pos, at) < best && inside_water(id)) {
            a.other = id;
            best = distance_xy(pos, at);
        }
    }
    if (!a.other) return;
    object_flags_[a.other] = object_flags(a.other) | kRecoverable;
    if (setup_.dive_marker.empty() || !site) return;
    auto& wreck = world_.edit_water_air(a.other);
    if (world_.exists(wreck.dive_marker)) {
        a.subject = wreck.dive_marker;
        return;
    }
    auto at = world_.position(world_.slot(a.other));
    at.z = water_height(at.x, at.y).value_or(pos.z);
    const auto marker = world_.next_id();
    apply(CommandMessage{kSystemPlayer, cmd::Spawn{ObjectKind::Object, setup_.dive_marker,
                                                  "fgrr_signal", at, 0, kNoPlayer}});
    if (world_.exists(marker)) {
        a.subject = marker;
        wreck.dive_marker = marker;
        world_.edit_water_air(marker).marked_object = a.other;
        object_flags_[marker] = object_flags(marker) | kRecoverable;
    }
}

void Simulation::water_air_step(Mover& m, Action& a) {
    const Vec3 pos = world_.position(m.slot);
    switch (static_cast<WaterAirKind>(a.mode)) {
    case WaterAirKind::CrossBridge: {
        const auto* site = bridge_point(a.path);
        if (!site || !site->installed) {
            finish_action(m, false);
            break;
        }
        if (!a.phase) {
            if (bridge_in_use(*site)) break;
            if (!plan_move(m, a.target)) {
                finish_action(m, false);
                break;
            }
            a.phase = 1;
        }
        if (!(m.vehicle_like() ? drive(m) : walk(m, 1))) break;
        const auto at = world_.position(m.slot);
        const float reach = std::max(grid_.cell_size(), m.params.width * 0.5f);
        const bool reached = distance_xy(at, a.target) <= reach && std::abs(at.z - a.target.z) < kUnderBridge;
        if (!reached || a.phase == 2) {
            finish_action(m, reached);
            break;
        }
        // Keep to the installed span, even when a different road would win
        // a second route search. Use the normal collision-aware motion down it.
        const auto goal = a.target == site->start ? site->end : site->start;
        const float half_width = (m.vehicle_like() ? m.params.width : detail::kPersonSpacing) * 0.5f;
        const Obstacle corridor{site->centre.x, site->centre.y, distance_xy(site->start, site->end) * 0.5f,
                                half_width, heading_to(a.target, goal), std::min(a.target.z, goal.z),
                                std::max(a.target.z, goal.z) + kUnderBridge, m.id};
        bool blocked = false;
        static_obstacles_.near(corridor.x, corridor.y, corridor.half_length + half_width, [&](const Obstacle& o) {
            if (o.id != m.id && o.z_max > corridor.z_min && o.z_min < corridor.z_max &&
                !world_.water_air(o.id).is_bridge && overlaps(corridor, o)) blocked = true;
        });
        if (blocked) break;
        a.phase = 2;
        a.target = goal;
        m.route = {{at}, {goal}};
        if (m.vehicle_like()) m.route.front().gear = 1;
        m.next = 1;
        break;
    }
    case WaterAirKind::Dive: {
        const auto clip = [&](const char* name) {
            const auto& times = setup_.person_actions.clip_seconds;
            const auto it = times.find(name);
            a.timer = it != times.end() ? it->second : 0;
            a.path = animation_index(name);
            ++m.anim_serial;
        };
        if (!a.phase) {
            const auto* person = persons_.find(m.id);
            if (!person || person->carrying || m.linked || (world_.flags(m.slot) & kHidden)) {
                finish_action(m, false);
                break;
            }
            // Remember a prior explicit override. A temporary dive must not remove one.
            a.agent = world_.water_air(m.id).inside_water == 1;
            world_.edit_water_air(m.id).inside_water = 1;
            a.phase = kDiveDescend;
            clip("diverdown");
            if (setup_.dive_seconds > 0)
                apply(CommandMessage{kSystemPlayer, cmd::PlaySound{setup_.dive_sound, pos, true, false,
                                                                  setup_.dive_seconds, {}}});
        }
        // Carry tick overshoot through phases so absent clips cost no artificial waiting time.
        a.timer -= dt_;
        if (a.timer > 0) break;
        if (a.phase == kDiveDescend) {
            a.phase = kDiveSubmerged;
            a.path = 0;
            world_.set_flags(m.slot, world_.flags(m.slot) | kHidden);
            a.timer += a.value;
            if (a.timer > 0) break;
        }
        if (a.phase == kDiveSubmerged) {
            const float overshoot = a.timer;
            a.phase = kDiveSurface;
            refresh_visibility(m.id);
            clip("diverup");
            a.timer += overshoot;
            if (setup_.splash_seconds > 0)
                apply(CommandMessage{kSystemPlayer, cmd::PlaySound{setup_.splash_sound, pos, true, false,
                                                                  setup_.splash_seconds, {}}});
            if (inside_water(m.id) && is_submergible(pos)) mark_dive_target(a, pos);
            if (a.timer > 0) break;
        }
        finish_action(m, true);
        break;
    }
    case WaterAirKind::EmptyBoat: {
        const auto failed_unload = [&] {
            finish_action(m, false);
            if (m.passengers.empty() && m.transports.empty()) return;
            // A transfer can end in DeleteOwner, which removes passengers
            // with the hull. Cancel the sequence if someone is still aboard.
            abort_actions(m);
            m.actions.clear();
        };
        const auto* stage = stage_at(false, pos, false);
        if (!stage) stage = stage_at(true, pos, false);
        if (!stage) {
            failed_unload();
            break;
        }
        // Each person gets a separate free-place search at the selected bank.
        // Leave the remaining seats occupied if there is no more space.
        const Vec3 shore = stage->point(-0.8f);
        std::vector<ObjectId> out = m.passengers;
        out.insert(out.end(), m.transports.begin(), m.transports.end());
        for (const ObjectId p : out) {
            auto* pm = world_.mover(p);
            if (!pm || pm->vehicle != m.id) continue; // already left with a carrier
            const auto place = free_places(p, {&shore, 1}, shore, pm->heading, 200, 0, 0, true).front();
            if (!place) break;
            disembark_at(*pm, m, *place);
        }
        if (m.passengers.empty() && m.transports.empty()) finish_action(m, true);
        else failed_unload();
        break;
    }
    case WaterAirKind::LiftWithRope: {
        Mover* t = world_.mover(a.other);
        auto* person = persons_.find(a.other);
        const auto type = vehicle_type(m.id);
        const bool technical = type == model::vehicle_type::kThwRescueHeli;
        if (!t || !person || t->vehicle || (t->house && !a.agent) || person->carried_by ||
            (world_.flags(t->slot) & kUnplaced) || ((world_.flags(t->slot) & kHidden) && !t->house) ||
            person->led_by || m.stretcher_patient ||
            (technical ? !has_engineer_on_board(m.id) : type != model::vehicle_type::kAmbulanceRhc)) {
            finish_action(m, false);
            break;
        }
        // The script supplies the approach. A failed pickup must not start another flight.
        const float gap = distance_xy(pos, world_.position(t->slot)) -
                          world_.radius_xy(m.slot) - world_.radius_xy(t->slot);
        const float height = pos.z - world_.position(t->slot).z;
        if (gap > kRopeReach || height < 0 || height > kFlyHeight + kHeliGroundClearance) {
            finish_action(m, false);
            break;
        }
        if (a.phase == 0) {
            a.phase = 1;
            a.timer = kHoistSeconds;
        }
        a.timer -= dt_;
        if (a.timer > 0) break;
        if (technical) {
            m.stretcher_patient = t->id;
        } else if (m.transports.size() < m.max_transports) {
            m.transports.push_back(t->id);
        } else {
            finish_action(m, false);
            break;
        }
        if (person->role == PersonRole::Drowning || inside_water(person->id)) rescue_from_water(*person);
        // Whatever they were doing ends: nobody stays carried, led or hose in hand behind them.
        abort_actions(*t);
        if (t->sustained) end_sustained(*t, false);
        drop_carried(*t);
        release_led(*t, false);
        disconnect_hose(t->id);
        t->actions.clear();
        t->route.clear();
        t->next = 0;
        if (t->house) {
            apply_behaviour(cmd::SetPersonBehaviour{t->id, cmd::BehaviourSetting::EnteredHouse, 0, false, {}});
        }
        t->vehicle = m.id;
        t->speed = 0;
        world_.set_flags(t->slot, world_.flags(t->slot) | kHidden | kInVehicle);
        world_.set_position(t->slot, pos);
        events_.push_back(event::EnteredVehicle{t->id, m.id});
        finish_action(m, true);
        break;
    }
    case WaterAirKind::LetDownEngineer:
        // Keep the seat until touchdown. Cancellation must not strand someone in mid-air.
        if (engineer_passenger(*this, m.id) != a.subject || !valid_engineer_drop(m.id, a.target) ||
            distance_xy(pos, a.target) > 200 || pos.z < a.target.z || pos.z - a.target.z > kFlyHeight) {
            finish_action(m, false);
            break;
        }
        a.value -= dt_;
        if (a.value <= 0) {
            const auto support = engineer_support({a.target.x, a.target.y, pos.z});
            if (!support || std::abs(*support - a.target.z) > 1) {
                finish_action(m, false);
                break;
            }
            apply(CommandMessage{kSystemPlayer, cmd::RemovePassenger{m.id, a.subject}});
            world_.set_position(world_.slot(a.subject), a.target);
            world_.edit_water_air(m.id).engineer_on_board = -1;
            finish_action(m, true);
        }
        break;
    case WaterAirKind::HeliFollow: {
        const std::uint32_t ts = world_.slot(a.other);
        if (ts == World::kNoSlot) {
            finish_action(m, false);
            break;
        }
        const Vec3 tp = world_.position(ts);
        const float distance = distance_xy(pos, tp);
        const float above = pos.z - landing_height(pos);
        const bool aloft = m.airborne && above > kHeliGroundClearance;
        if (!a.phase && aloft && distance <= kFollowArrival) {
            a.phase = 1;
            MissionCall call;
            call.kind = MissionCall::Kind::HeliReachedFollowTarget;
            call.object = m.id;
            call.other = a.other;
            queue_mission_call(std::move(call));
        }
        // A police helicopter stops a chase once it is properly up over it, not as it lifts off.
        // An empty car still waiting at a bank or hostage scene is not a chase.
        const auto* pursued = world_.mover(a.other);
        const bool tracking = setup_.freeplay && above >= kFlyHeight * 0.5f && distance <= kFollowArrival &&
            vehicle_type(m.id) == model::vehicle_type::kPoliceHeli &&
            vehicle_type(a.other) == model::vehicle_type::kGangsterGetaway &&
            pursued && !pursued->gave_up && !pursued->passengers.empty() &&
            (pursued->chasing || pursued->speed > 0) && can_see(m.id, a.other);
        a.timer = tracking ? a.timer + dt_ : 0;
        if (tracking && a.timer >= 1.f) {
            const auto car = a.other;
            m.speed = 0;
            apply(CommandMessage{kSystemPlayer, cmd::ClearActions{m.id}});
            apply(CommandMessage{kSystemPlayer, cmd::ClearActions{car}});
            if (auto* target = world_.mover(car); target && !target->gave_up) bail_out(*target);
            return;
        }
        if (above < kFlyHeight - kHeliGroundClearance || distance > kFollowDistance) {
            Action f;
            f.type = Action::Type::Fly;
            f.phase = kFlightCruising;
            f.target = tp;
            f.value = -1;
            fly(m, f);
        } else {
            m.speed = 0;
        }
        break;
    }
    }
}

} // namespace oe::sim
