// Bank robberies and hostage taking share the approach and the armed standoff.
#include "oe/sim/simulation.hpp"

#include "oe/model/vehicle_type.hpp"
#include "oe/sim/queries.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace oe::sim {
namespace {
constexpr std::uint32_t kMegaphone = 1u << 10;
constexpr std::uint32_t kLocked = 1u << 1;
constexpr float kDeliveryRadius = 25 * 50;
constexpr float kInitialDemandSeconds = 300;

double deadline(double now, float seconds) {
    return std::isfinite(seconds) && seconds > 0 ? now + seconds : 0;
}

bool available(const Simulation& sim, ObjectId house) {
    const auto& world = sim.world();
    const auto slot = world.slot(house);
    const auto* u = sim.unit(house);
    return slot != World::kNoSlot && !(world.flags(slot) & (kHidden | kUnplaced)) &&
           !(sim.object_flags(house) & kLocked) && !sim.fire().is_burning(house) &&
           !sim.fire().destroyed(house) && u && u->entrance_door() && u->has_ground_entrance();
}
} // namespace

void Simulation::start_hostage_taking(const model::FreeplayEventDef& def) {
    const bool bank = def.name == "EFPBankRobbery";
    auto& pending = bank ? freeplay_.bank_scene : freeplay_.hostage_scene;
    if (pending) return;
    const float range = def.param_float("MaxDistance", 50) * 50;
    if (!std::isfinite(range) || range <= 0) return;

    std::vector<ObjectId> houses;
    for (std::uint32_t s = 0; s < world_.size(); ++s) {
        if (world_.kind(s) != ObjectKind::OpenHouse || world_.owner(s) != kNoPlayer ||
            !same_command_name(world_.name(s), bank ? "bank" : "hostages")) continue;
        const auto house = world_.id(s);
        if (!available(*this, house) || (freeplay_.window && freeplay_.window->house == house)) continue;
        unsigned count = 0;
        bool marker = false;
        for (const auto& m : world_.movers()) {
            if (m.house != house || !event_civilian(m.id, house)) continue;
            ++count;
            marker |= same_command_name(world_.name(m.slot), "house_person");
        }
        // The base map has a single designated resident per site. There is no
        // indoor pedestrian traffic yet to supply the second person there.
        if (count >= (bank ? 1u : 2u) || marker) houses.push_back(house);
    }
    if (houses.empty()) return;

    const auto labels = setup_.compat.lists.find("house_robbers");
    ObjectId suspect, house;
    std::size_t candidates = 0;
    for (const auto& p : persons_.all()) {
        if (!event_civilian(p.id) || freeplay_.reserved_for_rescue(p.id)) continue;
        if (labels != setup_.compat.lists.end()) {
            const auto* u = unit(p.id);
            if (!u || std::ranges::none_of(labels->second, [&](const auto& label) {
                    return same_command_name(u->label, label);
                })) continue;
        }
        const auto* m = world_.mover(p.id);
        if (std::ranges::any_of(m->actions, [](const auto& a) {
                return a.type == Action::Type::EnterHouse || a.type == Action::Type::LeaveHouse;
            })) continue;
        ObjectId nearby;
        std::size_t count = 0;
        for (const auto id : houses) {
            const auto d = world_.position(m->slot) - world_.position(world_.slot(id));
            if (std::hypot(d.x, d.y, d.z) < range && rng_index(freeplay_.rng, ++count) == 0) nearby = id;
        }
        if (nearby && rng_index(freeplay_.rng, ++candidates) == 0) {
            suspect = p.id;
            house = nearby;
        }
    }
    if (!suspect) return;
    const auto front = house_door_point(house, unit(house)->entrance_door()->id, 60);
    if (!front) return;
    auto& scene = pending.emplace();
    scene.suspect = suspect;
    scene.house = house;
    scene.definition = def;
    scene.deadline = time() + 60;
    apply(CommandMessage{kSystemPlayer, cmd::MoveTo{suspect, *front}});
    scene.approach = action_serial_;
    apply(CommandMessage{kSystemPlayer, cmd::EnterHouse{suspect, house, ActionInsert::Append}});
    scene.entry = action_serial_;
}

void Simulation::update_hostage_entry(std::optional<FreeplayState::HostageScene>& pending) {
    auto& scene = *pending;
    const auto guard = scene.suspect, house = scene.house;
    const auto* m = world_.mover(guard);
    const bool own = m && !m->actions.empty() && (m->actions.front().serial == scene.approach ||
                                                  m->actions.front().serial == scene.entry);
    if (!m || !available(*this, house) || time() >= scene.deadline || !event_civilian(guard, m->house) ||
        (m->house != house && !own)) {
        if (own) apply(CommandMessage{kSystemPlayer, cmd::ClearActions{guard}});
        pending.reset();
        return;
    }
    if (m->house != house) return;
    for (const auto& p : persons_.all()) {
        if (p.id != guard && !freeplay_.reserved_for_rescue(p.id) && event_civilian(p.id, house))
            scene.residents.push_back({p.id, p.behaviour});
    }
    if (scene.residents.empty()) {
        apply(CommandMessage{kSystemPlayer, cmd::LeaveHouse{guard, house}});
        pending.reset();
        return;
    }

    for (const auto& h : scene.residents) {
        apply(CommandMessage{kSystemPlayer, cmd::ClearActions{h.person}});
        apply(CommandMessage{kSystemPlayer, cmd::SetPersonBehaviour{
            h.person, cmd::BehaviourSetting::Behaviour, kBehaviourCivilianHostage, false, {}}});
    }
    apply(CommandMessage{kSystemPlayer, cmd::SetPersonValue{guard, PersonValue::Role,
                                                            static_cast<float>(PersonRole::Gangster)}});
    apply(CommandMessage{kSystemPlayer, cmd::SetPersonBehaviour{
        guard, cmd::BehaviourSetting::Behaviour, static_cast<float>(GangsterBehaviour::GuardHostage),
        false, {}}});
    apply(CommandMessage{kSystemPlayer, cmd::SetEquipment{guard, model::kEquipPistol}});
    const auto target = world_.position(world_.slot(scene.residents.front().person));
    apply(CommandMessage{kSystemPlayer, cmd::TurnTo{guard, target}});
    apply(CommandMessage{kSystemPlayer, cmd::SwitchAnim{guard, "pistoltarget", ActionInsert::Append}});
    const bool bank = scene.definition.name == "EFPBankRobbery";
    scene.deadline = deadline(time(), bank ? scene.definition.param_float("TimeInBank", 15)
                                           : kInitialDemandSeconds);
    scene.added_megaphone = !bank && !(object_flags(house) & kMegaphone);
    if (scene.added_megaphone)
        apply(CommandMessage{kSystemPlayer, cmd::SetObjectFlags{house, object_flags(house) | kMegaphone}});
    scene.event = announce_freeplay_event(scene.definition, guard, world_.position(world_.slot(house)));
    if (!scene.event) {
        release_hostages(scene);
        pending.reset();
    }
}

void Simulation::release_hostages(FreeplayState::HostageScene& scene) {
    for (const auto& h : scene.residents) {
        const auto* p = persons_.find(h.person);
        if (p && !p->dead && p->role == PersonRole::Civilian && p->behaviour == kBehaviourCivilianHostage) {
            apply(CommandMessage{kSystemPlayer, cmd::SetPersonBehaviour{
                p->id, cmd::BehaviourSetting::Behaviour, static_cast<float>(h.previous_behaviour), false, {}}});
        }
    }
    if (scene.added_megaphone && world_.exists(scene.house)) {
        const auto flags = object_flags(scene.house) & ~kMegaphone;
        apply(CommandMessage{kSystemPlayer, cmd::SetObjectFlags{scene.house, flags}});
    }
    scene.residents.clear();
    scene.added_megaphone = false;
}

// A confiscated police car goes back to the player who had it, if it is still there.
void Simulation::return_getaway_car(FreeplayState::HostageScene& scene) {
    const auto car = scene.getaway;
    scene.getaway = {};
    if (const auto* guard = world_.mover(scene.suspect);
        car && guard && std::ranges::any_of(guard->actions, [car](const Action& action) {
            return action.type == Action::Type::EnterVehicle && action.other == car;
        })) {
        apply(CommandMessage{kSystemPlayer, cmd::ClearActions{scene.suspect}});
    }
    if (!car || !world_.exists(car)) return;
    const auto& before = scene.getaway_before;
    if (const auto* guard = world_.mover(scene.suspect); guard && guard->vehicle == car)
        apply(CommandMessage{kSystemPlayer, cmd::RemovePassenger{car, scene.suspect}});
    apply(CommandMessage{kSystemPlayer, cmd::ClearActions{car}});
    apply(CommandMessage{kSystemPlayer, cmd::SetObjectPath{car, ""}});
    apply(CommandMessage{kSystemPlayer, cmd::SetCombat{car, CombatValue::AutoShoot,
                                                       before.auto_shoot ? 1.f : 0.f, kNoObject}});
    apply(CommandMessage{kSystemPlayer, cmd::SetVehicleRole{car, before.role}});
    apply(CommandMessage{kSystemPlayer, cmd::SetMaxPassengers{car, before.seats}});
    apply(CommandMessage{kSystemPlayer, cmd::SetCombat{car, CombatValue::Rifle, before.rifle ? 1.f : 0.f,
                                                       kNoObject}});
    apply(CommandMessage{kSystemPlayer, cmd::SetCommandable{car, before.commandable}});
    apply(CommandMessage{kSystemPlayer, cmd::SetOwner{car, before.owner}});
}

void Simulation::negotiate_hostages(ObjectId house) {
    auto& scene = freeplay_.hostage_scene;
    if (!scene || !scene->event || scene->house != house || scene->residents.empty() || scene->negotiated) return;
    scene->negotiated = true;
    apply(CommandMessage{kSystemPlayer, cmd::ShowMessage{MessageKind::Ticker, kNoObject, "ID_FLIGHT_CAR",
                                                         -1.f, {1, 1, 1}}});
    scene->deadline = deadline(time(), scene->definition.param_float("TimeFlightCar", kInitialDemandSeconds));
}

bool Simulation::standoff_finished(FreeplayState::HostageScene& scene, bool& success) {
    const auto guard = scene.suspect;
    const auto* m = world_.mover(guard);
    const auto* p = persons_.find(guard);
    const bool bank = scene.definition.name == "EFPBankRobbery";
    success = true;
    if (scene.escaped) {
        success = false;
        return true;
    }
    if (!scene.residents.empty()) {
        success = world_.exists(scene.house) && std::ranges::all_of(scene.residents, [&](const auto& h) {
            const auto* resident = persons_.find(h.person);
            return resident && !resident->dead;
        });
    }
    if (!m || !p) {
        success = success && freeplay_.rescued.contains(guard);
        return true;
    }
    if (!success) {
        if (m->house && !p->dead && !p->injured && !p->arrested && !p->led_by && !p->carried_by)
            apply(CommandMessage{kSystemPlayer, cmd::LeaveHouse{guard, m->house}});
        return true;
    }
    if (bank && p->dead) {
        release_hostages(scene);
        success = false;
        return remove_dead_after_delay(guard, scene.fail_at);
    }
    if (p->dead || p->arrested) return true;
    if (p->injured || p->led_by || p->carried_by) {
        release_hostages(scene);
        scene.deadline = 0;
        return false;
    }

    constexpr float anywhere = std::numeric_limits<float>::infinity();
    const Vec3 at = world_.position(m->slot);
    // If a script removes the delivery before boarding, the suspect still has a way out.
    const bool lost_car = scene.getaway && !m->vehicle &&
                          (!world_.exists(scene.getaway) || fire_.destroyed(scene.getaway) || time() >= scene.board_until);
    if (bank || lost_car || scene.escape_route) {
        if (lost_car || (scene.deadline > 0 && time() >= scene.deadline)) {
            return_getaway_car(scene);
            scene.deadline = 0;
            release_hostages(scene);
            const auto path = nearest_event_path(at, "escapepath", anywhere);
            start_thief_escape(guard, GangsterBehaviour::AttackSquad, path);
            scene.escape_route = action_serial_;
        } else if (scene.residents.empty() && !m->house && !m->vehicle && !p->fleeing &&
                   (m->actions.empty() || m->actions.front().serial == scene.escape_route)) {
            apply(CommandMessage{kSystemPlayer, cmd::SetPersonBehaviour{
                guard, cmd::BehaviourSetting::Fleeing, 0, true, {}}});
        }
        return false;
    }

    if (scene.getaway) {
        if (m->vehicle == scene.getaway) {
            if (const auto path = nearest_event_path(at, "carescapepath", anywhere)) {
                if (world_.combat(scene.getaway).has_rifle)
                    apply(CommandMessage{kSystemPlayer, cmd::SetCombat{
                        scene.getaway, CombatValue::AutoShoot, 1, kNoObject}});
                start_getaway_route(scene.event, scene.getaway, guard, *path, std::nullopt);
            }
        } else if (m->actions.empty() && !m->vehicle && time() >= scene.retry_at) {
            scene.retry_at = time() + 1;
            // Retry an interrupted walk without replacing a script's orders.
            if (m->house) apply(CommandMessage{kSystemPlayer, cmd::LeaveHouse{guard, m->house}});
            apply(CommandMessage{kSystemPlayer, cmd::EnterVehicle{guard, scene.getaway, ActionInsert::Append}});
        }
        return false;
    }
    if (scene.deadline <= 0) return false;
    if (time() >= scene.deadline) {
        success = false;
        apply(CommandMessage{kSystemPlayer, cmd::SetCombat{guard, CombatValue::ShootAtPsychologist, 1, {}}});
        auto insert = ActionInsert::NewList;
        for (const auto& h : scene.residents) {
            const auto* resident = world_.mover(h.person);
            const auto* person = persons_.find(h.person);
            if (!resident || resident->house != scene.house || !person || person->injured) continue;
            apply(CommandMessage{kSystemPlayer, cmd::Shoot{guard, h.person, insert}});
            insert = ActionInsert::Append;
            apply(CommandMessage{kSystemPlayer, cmd::Wait{guard, 2, insert}});
        }
        apply(CommandMessage{kSystemPlayer, cmd::LeaveHouse{guard, scene.house, insert}});
        return true;
    }

    QueryFilter filter;
    filter.kinds = kQueryVehicles;
    auto& nearby = incident_hits_;
    query_radius(world_, at, kDeliveryRadius, filter, nearby);
    for (const auto& hit : nearby) {
        if (vehicle_type(hit.id) != model::vehicle_type::kPoliceGetaway) continue;
        const auto* car = world_.mover(hit.id);
        if (!car || !car->ground_vehicle() || car->moving() ||
            !car->passengers.empty() || !car->transports.empty() || car->stretcher_patient || car->enclosed_person || car->loaded_on ||
            (world_.flags(car->slot) & (kHidden | kUnplaced)) || fire_.destroyed(hit.id) ||
            fire_.is_burning(hit.id)) continue;
        // Don't confiscate a unit on a map with no usable exit.
        if (!nearest_event_path(at, "carescapepath", anywhere)) break;
        scene.getaway = hit.id;
        scene.board_until = time() + 60;
        scene.retry_at = time() + 1;
        scene.getaway_before = {world_.owner(car->slot), car->max_passengers, car->role,
                                (world_.flags(car->slot) & kCommandable) != 0, world_.combat(hit.id).has_rifle,
                                world_.combat(hit.id).auto_shoot};
        scene.deadline = 0;
        release_hostages(scene);
        apply(CommandMessage{kSystemPlayer, cmd::SetVehicleRole{hit.id, model::vehicle_type::kGangsterGetaway}});
        const auto* u = unit(hit.id);
        if (u && std::ranges::any_of(u->children, [](const auto& child) {
                return same_command_name(child.name, "rifle");
            })) {
            apply(CommandMessage{kSystemPlayer, cmd::SetCombat{hit.id, CombatValue::Rifle, 1, kNoObject}});
        }
        apply(CommandMessage{kSystemPlayer, cmd::SetMaxPassengers{hit.id, 1}});
        apply(CommandMessage{kSystemPlayer, cmd::SetCommandable{hit.id, false}});
        apply(CommandMessage{kSystemPlayer, cmd::SetOwner{hit.id, kNoPlayer}});
        apply(CommandMessage{kSystemPlayer, cmd::SetPersonBehaviour{guard, cmd::BehaviourSetting::Behaviour,
            static_cast<float>(GangsterBehaviour::AttackSquad), false, {}}});
        apply(CommandMessage{kSystemPlayer, cmd::SetEquipment{guard, model::kEquipNone}});
        apply(CommandMessage{kSystemPlayer, cmd::LeaveHouse{guard, scene.house}});
        apply(CommandMessage{kSystemPlayer, cmd::EnterVehicle{guard, hit.id, ActionInsert::Append}});
        break;
    }
    return false;
}
} // namespace oe::sim
