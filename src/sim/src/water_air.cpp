// Water and air: landing stages, diving, boats, rescue helicopters and bridge points
// (docs/sim.md, "Water and air"). Everything the original does that is not documented is
// marked likely.
#include "oe/model/vehicle_type.hpp"
#include "oe/sim/crew.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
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
    dive_area_ = false;
    for (std::uint32_t c = 0; c < grid_.width() * grid_.height() && !dive_area_; ++c) {
        dive_area_ = grid_.types()[grid_.type_of_cell(c)].speed_of(MoverClass::Diver) > 0;
    }
}

// --- Queries ------------------------------------------------------------------------

std::optional<Vec3> Simulation::landing_point(const LandingStage& stage, float factor) const {
    if (!stage.active || !(stage.radius > 0) || !std::isfinite(factor)) return std::nullopt;
    const float len = std::hypot(stage.direction.x, stage.direction.y);
    Vec3 point = stage.centre;
    if (len > 0.0001f) {
        point.x += stage.direction.x / len * factor * stage.radius;
        point.y += stage.direction.y / len * factor * stage.radius;
    }
    const auto cls = factor > 0 ? MoverClass::Boat : MoverClass::SquadCar;
    auto stand = grid_.nearest_passable(cls, point, std::min(stage.radius, 600.f));
    if (!stand || distance_xy(*stand, stage.centre) > stage.radius) return std::nullopt;
    return stand;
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

bool Simulation::bridge_point_free(const BridgePoint& point) const {
    if (point.installed) return false;
    for (std::uint32_t s = 0; s < world_.size(); ++s) {
        if (world_.water_air(world_.id(s)).is_bridge &&
            distance_xy(world_.position(s), point.centre) < kBridgePointRadius) {
            return false;
        }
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

bool Simulation::is_submergible(Vec3 p) const {
    return !grid_.empty() && grid_.speed(MoverClass::Diver, p.x, p.y) > 0 && grid_.speed(MoverClass::Car, p.x, p.y) == 0;
}

bool Simulation::water_at(Vec3 point) const {
    const auto cell = grid_.cell_at(point.x, point.y);
    if (!cell || !grid_.water_cell(*cell))
        return false;
    // On a bridge there is no water; under it there is.
    if (const auto deck = grid_.deck_height(point.x, point.y); deck && point.z >= *deck - 50)
        return false;
    // The flood footprint can extend under a raised casualty. Only discount
    // the water when a solid surface separates the person from it.
    if (point.z > terrain_height(point.x, point.y) + 20) {
        const auto support = engineer_support(point + Vec3{0, 0, 20});
        if (support && *support > terrain_height(point.x, point.y)) return false;
    }
    return true;
}

bool Simulation::inside_water(ObjectId object) const {
    const WaterAirState& st = world_.water_air(object);
    if (st.inside_water >= 0) {
        return st.inside_water != 0;
    }
    const std::uint32_t s = world_.slot(object);
    if (s == World::kNoSlot || grid_.empty()) {
        return false;
    }
    const Vec3 p = world_.position(s);
    if (!water_at(p)) return false;
    // A wreck on a high trestle may overhang the river with no road deck
    // under its centre. Allow for deep riverbeds until surface heights are known.
    return world_.kind(s) != ObjectKind::Vehicle || p.z <= terrain_height(p.x, p.y) + 800;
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
                        case WaterAirValue::Floatage: st.floatage = c.value; break;
                        case WaterAirValue::BridgeEmpty: st.bridge_empty = c.value != 0; break;
                        case WaterAirValue::IsBridge: st.is_bridge = c.value != 0; break;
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
    case WaterAirKind::Dive:
        return persons_.find(m.id) && !m.vehicle && is_submergible(pos);
    case WaterAirKind::EmptyBoat:
        return m.vehicle_like();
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

void Simulation::water_air_step(Mover& m, Action& a) {
    const Vec3 pos = world_.position(m.slot);
    switch (static_cast<WaterAirKind>(a.mode)) {
    case WaterAirKind::Dive:
        world_.edit_water_air(m.id).inside_water = 1;
        a.value -= dt_;
        if (a.value <= 0) {
            world_.edit_water_air(m.id).inside_water = -1;
            // A completed dive identifies the closest occupied wreck for the
            // crane. Approximate the search by a small circle around the diver.
            a.other = kNoObject;
            float best = 250.0f;
            for (const auto& wreck : world_.movers()) {
                if (!wreck.enclosed_person || wreck.loaded_on || (world_.flags(wreck.slot) & kHidden)) continue;
                const float distance = distance_xy(pos, world_.position(wreck.slot));
                if (distance < best && inside_water(wreck.id)) {
                    a.other = wreck.id;
                    best = distance;
                }
            }
            if (a.other) {
                constexpr std::uint32_t kRecoverable = 2048;
                object_flags_[a.other] = object_flags(a.other) | kRecoverable;
            }
            finish_action(m, true);
        }
        break;
    case WaterAirKind::EmptyBoat: {
        std::vector<ObjectId> out = m.passengers;
        out.insert(out.end(), m.transports.begin(), m.transports.end());
        // Find the bank before clearing either list. A failed approach must
        // leave the people on board, even when the next queued action runs.
        const auto shore = grid_.nearest_passable(MoverClass::Squad, pos, 800);
        if (!shore) {
            finish_action(m, false);
            break;
        }
        m.passengers.clear();
        m.transports.clear();
        float angle = 0;
        for (const ObjectId p : out) {
            Mover* pm = world_.mover(p);
            if (!pm) {
                continue;
            }
            pm->vehicle = kNoObject;
            world_.set_flags(pm->slot, world_.flags(pm->slot) & ~(kHidden | kInVehicle | kUnplaced));
            const auto around = *shore + Vec3{std::cos(angle) * 100, std::sin(angle) * 100, 0};
            Vec3 spot = grid_.nearest_passable(MoverClass::Squad, around, 150).value_or(*shore);
            spot.z = ground_height(spot.x, spot.y);
            world_.set_position(pm->slot, spot);
            angle += 1.0f;
            events_.push_back(event::LeftVehicle{p, m.id});
        }
        finish_action(m, true);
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
        if (person->drowning()) rescue_from_water(*person);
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
        const bool aloft = above > kHeliGroundClearance;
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
