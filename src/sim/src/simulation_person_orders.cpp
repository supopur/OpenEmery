#include "oe/sim/simulation.hpp"
#include "movement_rules.hpp"
#include "command_checks.hpp"

#include <cmath>
#include <type_traits>

namespace oe::sim {

using detail::kPutDown;

bool Simulation::apply_person_orders(const CommandMessage& msg) {
    using Commands = CommandSet<
        cmd::ReceivePersonEnergy, cmd::HurtPerson, cmd::InjurePerson, cmd::KillPerson, cmd::HealPerson,
        cmd::SetPersonValue, cmd::ContaminationArea, cmd::ContaminationByObject, cmd::Contaminate,
        cmd::Expose, cmd::Heal, cmd::Lift, cmd::Arrest, cmd::Release, cmd::UnloadPerson,
        cmd::SetPersonResistance, cmd::AttachObject, cmd::SetTrainWaggon, cmd::HitchVehicle,
        cmd::SetHitchAxle, cmd::SetCarried, cmd::CallDog,
        cmd::DogSearch>;
    const CommandChecks checks{*this, msg};
    return Commands::visit(
        [&](const auto& c) {
            using T = std::decay_t<decltype(c)>;
            if constexpr (std::is_same_v<T, cmd::ReceivePersonEnergy>) {
                if (checks.system_only() && checks.check(c.person)) {
                    fire_.receive_person_energy(c.person, c.is_water, c.amount, fire_events_);
                }
            } else if constexpr (std::is_same_v<T, cmd::HurtPerson>) {
                if (checks.system_only() && checks.check(c.person)) {
                    persons_.damage_source().hit = true;
                    persons_.hurt(c.person, c.reason, c.amount, person_events_);
                    persons_.damage_source() = {};
                }
            } else if constexpr (std::is_same_v<T, cmd::InjurePerson>) {
                if (checks.system_only() && checks.check(c.person)) {
                    if (const auto* p = persons_.find(c.person); setup_.freeplay && p && !p->injured)
                        freeplay_.casualty_placements.try_emplace(c.person, false);
                    persons_.injure(c.person, c.reason, person_events_);
                }
            } else if constexpr (std::is_same_v<T, cmd::KillPerson>) {
                if (checks.system_only() && checks.check(c.person)) {
                    persons_.kill(c.person, c.reason, person_events_);
                }
            } else if constexpr (std::is_same_v<T, cmd::HealPerson>) {
                if (checks.system_only() && checks.check(c.person)) {
                    persons_.heal(c.person, c.amount, person_events_);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetPersonValue>) {
                if (checks.system_only() && checks.check(c.person)) {
                    PersonState* p = persons_.find(c.person);
                    const float life = p ? p->life : 0;
                    const bool drowning = p && p->role == PersonRole::Drowning;
                    persons_.set_value(c.person, c.what, c.value);
                    // Changing into the drowning role starts a real casualty. Repeated calls
                    // must not restart the patient's life or send further injury events.
                    if (c.what == PersonValue::Role && !drowning && p && p->drowning()) {
                        persons_.injure(c.person, InjuryReason::Drown, person_events_);
                    }
                    // A script raising the life of a patient inside a vehicle treats it there
                    // (BFERF's BehandelnRTW).
                    if (c.what == PersonValue::Life && p && p->injured && !p->dead && p->life > life) {
                        const Mover* m = world_.mover(c.person);
                        if (m && m->vehicle) p->tended = true;
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::ContaminationArea>) {
                if (checks.system_only() && checks.check(c.source)) {
                    if (!std::isfinite(c.radius) || c.radius < 0 || c.kind > cmd::ContaminationKind::Biological ||
                        c.operation > cmd::AreaOperation::Remove) {
                        checks.reject("invalid contamination area");
                    } else if (c.operation == cmd::AreaOperation::Check) {
                        expose_nearby(c);
                    } else if (c.operation == cmd::AreaOperation::Remove) {
                        contamination_areas_.erase(c.source);
                    } else {
                        contamination_areas_[c.source] = c;
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::ContaminationByObject>) {
                if (checks.system_only() && checks.check(c.emitter) && (!c.source || checks.check(c.source))) {
                    if (!std::isfinite(c.radius) || c.radius < 0 || c.kind > cmd::ContaminationKind::Biological ||
                        c.insert > ActionInsert::ReplaceFirst) {
                        checks.reject("invalid contamination emitter");
                    } else {
                        world_.ensure_mover(c.emitter, default_params(world_.kind(world_.slot(c.emitter))));
                        Action a = make_action(Action::Type::ContaminationByObject);
                        a.other = c.source;
                        a.mode = static_cast<std::uint8_t>(c.kind);
                        a.radius = c.radius;
                        push_action(c.emitter, a, c.insert);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::Contaminate> || std::is_same_v<T, cmd::Expose>) {
                if (checks.system_only() && checks.check(c.person)) {
                    if (c.kind > cmd::ContaminationKind::Biological) {
                        checks.reject("invalid contamination kind");
                    } else if constexpr (std::is_same_v<T, cmd::Expose>) {
                        expose(c.person, c.kind);
                    } else {
                        const auto bit = static_cast<std::uint8_t>(1u << static_cast<unsigned>(c.kind));
                        persons_.contaminate(c.person, bit, c.on);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::Heal> || std::is_same_v<T, cmd::Lift>) {
                if (checks.check_mover(c.object)) {
                    // A doctor inside an ambulance treats its patient by clicking the vehicle
                    // (BFERF's heal.script; the action finds the patient when it starts).
                    bool vehicle_target = false;
                    if constexpr (std::is_same_v<T, cmd::Heal>) {
                        const Mover* tv = world_.mover(c.target);
                        vehicle_target = tv && tv->vehicle_like();
                    }
                    if (!persons_.find(c.object) || (!persons_.find(c.target) && !vehicle_target) ||
                        c.object == c.target) {
                        checks.reject("a person acts on another person");
                    } else {
                        Action a = make_action(std::is_same_v<T, cmd::Heal> ? Action::Type::Heal : Action::Type::Lift);
                        a.other = c.target;
                        if constexpr (std::is_same_v<T, cmd::Heal>) {
                            a.mode = c.keep_alive ? 1 : 0;
                        }
                        push_action(c.object, a, c.insert);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::Arrest>) {
                if (checks.check_mover(c.object)) {
                    if (!persons_.find(c.object) || !persons_.find(c.target) || c.object == c.target) {
                        checks.reject("a person arrests another person");
                    } else {
                        Action a = make_action(Action::Type::Arrest);
                        a.other = c.target;
                        a.mode = c.link_only ? 1 : 0;
                        a.agent = c.fight ? 1 : 0;
                        push_action(c.object, a, c.insert);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::Release>) {
                if (checks.check_mover(c.object)) {
                    Action a = make_action(Action::Type::Release);
                    a.mode = c.unfasten ? 1 : 0;
                    push_action(c.object, a, c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::UnloadPerson>) {
                if (checks.check_mover(c.object)) {
                    push_action(c.object, make_action(Action::Type::UnloadPerson), c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetPersonResistance>) {
                if (checks.system_only() && checks.check(c.person)) {
                    persons_.set_resistance(c.person, c.reason, c.value);
                }
            } else if constexpr (std::is_same_v<T, cmd::AttachObject>) {
                if (checks.system_only() && checks.check(c.object) && checks.check(c.person)) {
                    const std::uint32_t os = world_.slot(c.object), ps = world_.slot(c.person);
                    if (c.object == c.person || world_.kind(os) == ObjectKind::Person ||
                        world_.kind(os) == ObjectKind::House || world_.kind(os) == ObjectKind::OpenHouse ||
                        world_.kind(ps) != ObjectKind::Person) {
                        checks.reject("an object is attached to a person");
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
                if (checks.system_only() && checks.check(c.train) && checks.check(c.waggon)) {
                    couple_waggon(c);
                }
            } else if constexpr (std::is_same_v<T, cmd::HitchVehicle>) {
                if (checks.system_only() && checks.check(c.follower) && (!c.on || checks.check(c.leader))) {
                    if (const char* why = hitch_vehicle(c)) checks.reject(why);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetHitchAxle>) {
                if (checks.system_only() && checks.check(c.follower)) {
                    if (const char* why = set_hitch_axle(c)) checks.reject(why);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetCarried>) {
                if (checks.system_only() && checks.check(c.person)) {
                    PersonState* p = persons_.find(c.person);
                    PersonState* carrier = c.carrier ? persons_.find(c.carrier) : nullptr;
                    if (!p || (c.on && (!carrier || carrier == p || carrier->carrying || p->carried_by))) {
                        checks.reject("a free person is carried by another");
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
                if (checks.check_mover(c.object)) {
                    if (!persons_.find(c.object)) {
                        checks.reject("a person calls a dog");
                    } else {
                        Action a = make_action(Action::Type::CallDog);
                        a.other = c.dog;
                        a.value = 30; // gives up after this many seconds
                        push_action(c.object, a, c.insert);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::DogSearch>) {
                if (checks.check_mover(c.object)) {
                    const PersonState* p = persons_.find(c.object);
                    if (!p || !p->rescue_dog) {
                        checks.reject("only a rescue dog searches");
                    } else {
                        push_action(c.object, make_action(Action::Type::DogSearch), c.insert);
                    }
                }
            }
            return true;
        },
        msg.command, false);
}

} // namespace oe::sim
