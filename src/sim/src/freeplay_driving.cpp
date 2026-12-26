// Free play vehicle crimes share the pursuit, but have different entry and recovery conditions.
#include "oe/sim/simulation.hpp"

#include "oe/model/vehicle_type.hpp"
#include "vehicle_geometry.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace oe::sim {
namespace {
constexpr float kAnywhere = std::numeric_limits<float>::infinity();
constexpr std::uint32_t kTransportable = 16;

void collect_pedestrians(const World& world, const Mover& car, std::vector<QueryHit>& hits) {
    const auto at = world.position(car.slot);
    const auto box = mover_box(at, car);
    QueryFilter filter;
    filter.kinds = kQueryPersons;
    query_radius(world, at, box.half_length + box.half_width + 100, filter, hits);
    std::erase_if(hits, [&](const auto& hit) {
        const auto* m = world.mover(hit.id);
        if (!m || m->vehicle || m->house || (world.flags(m->slot) & (kHidden | kUnplaced))) return true;
        const auto point = world.position(m->slot);
        return std::abs(point.z - at.z) > 100 || !overlaps(box, mover_box(point, *m));
    });
}
} // namespace

void Simulation::start_vehicle_crime(const model::FreeplayEventDef& def) {
    const bool theft = def.name == "EFPEventCarTheft";
    const auto list = setup_.compat.lists.find(theft ? "car_thieves" : "amok_drivers");
    if (list == setup_.compat.lists.end() || list->second.empty()) return;
    const auto in_bounds = [&](std::uint32_t slot) {
        const auto at = world_.position(slot);
        if (!std::isfinite(at.x) || !std::isfinite(at.y)) return false;
        const auto cell = grid_.cell_at(at.x, at.y);
        return grid_.empty() || (cell && grid_.open_type(*cell) != NavGrid::kOutside);
    };
    std::vector<ObjectId> cars;
    for (const auto& m : world_.movers()) {
        if (available_getaway(m, theft) && (theft || in_bounds(m.slot))) cars.push_back(m.id);
    }
    if (cars.empty()) return;
    if (theft) {
        if (freeplay_.car_theft) return;
        const float radius = def.param_float("MaxRadius", 50);
        if (!std::isfinite(radius) || radius <= 0) return;
        // Give each eligible pedestrian one draw, even beside several marked cars.
        ObjectId thief, car;
        std::size_t count = 0;
        for (const auto& p : persons_.all()) {
            if (freeplay_.reserved_for_rescue(p.id) || !event_civilian(p.id)) continue;
            const auto* prototype = unit(p.id);
            if (!prototype || std::ranges::none_of(list->second, [&](const auto& label) {
                    return same_command_name(prototype->label, label);
                })) continue;
            const auto slot = world_.slot(p.id);
            if (!in_bounds(slot)) continue;
            const auto near = std::ranges::find_if(cars, [&](ObjectId id) {
                const auto other = world_.slot(id);
                const float reach = radius + world_.radius_xy(slot) + world_.radius_xy(other);
                return distance_sq_xy(world_.position(slot), world_.position(other)) < reach * reach;
            });
            if (near != cars.end() && rng_index(freeplay_.rng, ++count) == 0) {
                thief = p.id;
                car = *near;
            }
        }
        if (!car) return;
        const auto* vehicle = world_.mover(car);
        const auto path = nearest_event_path(world_.position(vehicle->slot), "carthief", kAnywhere);
        if (!path) return;
        const auto seats = vehicle->max_passengers;
        apply(CommandMessage{kSystemPlayer, cmd::SetMaxPassengers{car, 1}});
        apply(CommandMessage{kSystemPlayer, cmd::EnterVehicle{thief, car}});
        const auto& queue = world_.mover(thief)->actions;
        if (queue.empty() || queue.front().type != Action::Type::EnterVehicle ||
            queue.front().other != car) {
            apply(CommandMessage{kSystemPlayer, cmd::SetMaxPassengers{car, seats}});
            return;
        }
        freeplay_.car_theft = FreeplayState::CarTheft{car, thief, def, *path, seats, queue.front().serial,
                                                     time() + 30};
        return;
    }

    const float limit = def.param_float("MaxPathDistance", 1000);
    if (!std::isfinite(limit) || limit <= 0) return;
    const auto car = cars[rng_index(freeplay_.rng, cars.size())];
    const auto at = world_.position(world_.slot(car));
    const auto path = nearest_event_path(at, "amokdrivepath", limit, true);
    const auto foot = nearest_event_path(at, "escapepath", kAnywhere);
    if (!path || !foot) return;
    const auto& prototype = list->second[rng_index(freeplay_.rng, list->second.size())];
    if (prototype.empty()) return;
    if (setup_.load_prototype && std::ranges::none_of(setup_.units, [&](const auto& entry) {
            return same_command_name(entry.first, prototype);
        })) return;
    const auto driver = world_.next_id();
    apply(CommandMessage{kSystemPlayer, cmd::Spawn{ObjectKind::Person, prototype, "", at, 0, kNoPlayer}});
    if (!world_.mover(driver)) return;
    const auto seats = world_.mover(car)->max_passengers;
    apply(CommandMessage{kSystemPlayer, cmd::SetMaxPassengers{car, 1}});
    apply(CommandMessage{kSystemPlayer, cmd::AddPassenger{car, driver}});
    if (world_.mover(driver)->vehicle != car) {
        apply(CommandMessage{kSystemPlayer, cmd::SetMaxPassengers{car, seats}});
        apply(CommandMessage{kSystemPlayer, cmd::Remove{driver}});
        return;
    }
    dispatch_getaway(def, car, driver, *path, foot);
}

void Simulation::update_car_theft() {
    const auto& scene = *freeplay_.car_theft;
    const auto* driver = world_.mover(scene.thief);
    const auto* car = world_.mover(scene.car);
    const auto* p = persons_.find(scene.thief);
    const bool boarding = driver && !driver->actions.empty() &&
                          driver->actions.front().serial == scene.boarding;
    if (boarding && car && time() < scene.deadline && available_getaway(*car, true) &&
        event_civilian(scene.thief)) return;
    if (!scene.boarding && driver && car && p && !p->dead && !p->injured && !p->arrested &&
        driver->vehicle == scene.car && !fire_.destroyed(scene.car) && !fire_.is_burning(scene.car) &&
        !car->passengers.empty() && car->passengers.front() == scene.thief && !is_player_unit(scene.car)) {
        auto& parking = freeplay_.theft_parking[scene.car];
        const auto slot = car->slot;
        parking.spec = {{}, ObjectKind::Vehicle, world_.name(slot), world_.prototype(slot),
                        world_.position(slot), world_.rotation(slot), kNoPlayer, world_.flags(slot),
                        world_.radius(slot), world_.radius_xy(slot), {}};
        for (const auto& command : world_.commands(slot)) parking.spec.commands.push_back(command.name);
        parking.params = car->params;
        parking.seats = scene.seats;
        dispatch_getaway(scene.definition, scene.car, scene.thief, scene.path, std::nullopt);
    } else {
        if (boarding) apply(CommandMessage{kSystemPlayer, cmd::ClearActions{scene.thief}});
        if (car && car->max_passengers == 1)
            apply(CommandMessage{kSystemPlayer, cmd::SetMaxPassengers{scene.car, scene.seats}});
    }
    freeplay_.car_theft.reset();
}

void Simulation::dispatch_getaway(const model::FreeplayEventDef& def, ObjectId car, ObjectId driver,
                                   std::uint32_t path, std::optional<std::uint32_t> foot_path) {
    const auto behaviour = foot_path ? GangsterBehaviour::CivilUnarmed : GangsterBehaviour::AttackSquad;
    apply(CommandMessage{kSystemPlayer, cmd::SetPersonValue{driver, PersonValue::Role,
                                                            static_cast<float>(PersonRole::Gangster)}});
    apply(CommandMessage{kSystemPlayer, cmd::SetPersonBehaviour{driver, cmd::BehaviourSetting::Behaviour,
                                                                static_cast<float>(behaviour), false, {}}});
    if (foot_path) {
        apply(CommandMessage{kSystemPlayer, cmd::SetPersonBehaviour{driver, cmd::BehaviourSetting::EscapePath,
                                                                    0, false, paths_[*foot_path].name}});
    }
    apply(CommandMessage{kSystemPlayer, cmd::SetVehicleRole{car, model::vehicle_type::kGangsterGetaway}});
    const auto id = announce_freeplay_event(def, car, world_.position(world_.slot(car)));
    if (id) start_getaway_route(id, car, driver, path, foot_path);
}

void Simulation::start_getaway_route(std::int32_t event, ObjectId car, ObjectId driver, std::uint32_t path,
                                     std::optional<std::uint32_t> foot_path) {
    cmd::PathOptions options;
    options.id = path + 1;
    apply(CommandMessage{kSystemPlayer, cmd::SetObjectPath{car, paths_[path].name, options}});
    apply(CommandMessage{kSystemPlayer,
                         cmd::FollowPath{car, paths_[path].name, ActionInsert::NewList, options}});
    freeplay_.getaways.emplace(event, FreeplayState::Getaway{car, driver, foot_path, action_serial_,
                                                            false, false, {}});
}

bool Simulation::remove_dead_after_delay(ObjectId suspect, double& fail_at) {
    const auto* m = world_.mover(suspect);
    const auto* p = persons_.find(suspect);
    if (!m || !p) return true;
    if (fail_at < 0) {
        const float wait = setup_.freeplay_params->cleanup.wait_min;
        fail_at = time() + 0.9 * std::max(0.f, wait);
    }
    if (time() < fail_at || m->vehicle || p->carried_by || p->led_by || (world_.flags(m->slot) & kHidden))
        return false;
    apply(CommandMessage{kSystemPlayer, cmd::Remove{suspect}});
    return true;
}

bool Simulation::getaway_finished(FreeplayState::Getaway& scene, bool& success) {
    auto* car = world_.mover(scene.car);
    const auto* m = world_.mover(scene.driver);
    const auto* p = persons_.find(scene.driver);
    if (car && freeplay_.hostage_scene && freeplay_.hostage_scene->getaway == scene.car &&
        (!m || m->vehicle != scene.car || !p || p->dead || p->injured || car->gave_up) &&
        world_.combat(scene.car).auto_shoot) {
        apply(CommandMessage{kSystemPlayer, cmd::SetCombat{scene.car, CombatValue::AutoShoot, 0, kNoObject}});
    }
    if (car && car->gave_up && car->object_path >= 0)
        apply(CommandMessage{kSystemPlayer, cmd::SetObjectPath{scene.car, ""}});
    if (car && scene.foot_path && (!m || m->vehicle != scene.car || car->gave_up)) {
        freeplay_.wrecks.insert(scene.car);
        const auto flags = object_flags(scene.car);
        if (!(flags & kTransportable))
            apply(CommandMessage{kSystemPlayer, cmd::SetObjectFlags{scene.car, flags | kTransportable}});
    }
    if (!m || !p) {
        success = scene.captured || freeplay_.rescued.contains(scene.driver);
        // A reckless driver can leave casualties and a car for the recovery service.
        if (scene.foot_path && (car || std::ranges::any_of(scene.casualties, [&](ObjectId id) {
                const auto* victim = persons_.find(id);
                return world_.exists(id) && victim && (victim->injured || victim->dead) &&
                       !freeplay_.rescued.contains(id);
            }))) return false;
        return true;
    }
    if (p->dead) {
        scene.captured = false;
        success = false;
        return remove_dead_after_delay(scene.driver, scene.fail_at);
    }
    if (p->arrested || (m->vehicle && m->vehicle != scene.car && is_player_unit(m->vehicle))) {
        scene.captured = true;
        return false;
    }
    if (scene.captured || p->injured || p->carried_by || p->led_by) return false;
    if (!m->vehicle && !scene.on_foot) {
        scene.on_foot = true;
        if (car && !car->actions.empty() && car->actions.front().serial == scene.route)
            apply(CommandMessage{kSystemPlayer, cmd::ClearActions{scene.car}});
        if (scene.foot_path) {
            start_thief_escape(scene.driver, GangsterBehaviour::CivilUnarmed, scene.foot_path);
            scene.route = action_serial_;
        }
    }
    if (!car || scene.on_foot) return false;
    if (car->gave_up || car->actions.empty() || fire_.destroyed(scene.car)) {
        if (!car->gave_up) bail_out(*car);
        return false;
    }
    if (scene.foot_path && std::abs(car->speed) > 0) {
        auto& hits = incident_hits_;
        collect_pedestrians(world_, *car, hits);
        for (const auto& hit : hits) {
            const auto* person = persons_.find(hit.id);
            if (!person || person->dead || person->injured || person->carried_by ||
                person->role == PersonRole::Gangster) continue;
            apply(CommandMessage{kSystemPlayer, cmd::InjurePerson{hit.id, InjuryReason::Energy}});
            scene.casualties.push_back(hit.id);
        }
    }
    return false;
}

} // namespace oe::sim
