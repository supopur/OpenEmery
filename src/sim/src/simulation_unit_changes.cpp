#include "oe/sim/simulation.hpp"
#include "simulation_names.hpp"
#include "simulation_placement.hpp"
#include "oe/model/vehicle_type.hpp"
#include "oe/sim/vec.hpp"
#include "command_checks.hpp"

#include <algorithm>
#include <bit>
#include <type_traits>

namespace oe::sim {

namespace {
// Seconds a vehicle made at run time stands before it can count as parked (Mover::parked_from).
constexpr double kParkedAfter = 1;
} // namespace

using detail::lower_ascii;
using detail::assign_radii;

bool Simulation::apply_unit_changes(const CommandMessage& msg) {
    using Commands = CommandSet<
        cmd::AddPassenger, cmd::RemovePassenger, cmd::AddTransport, cmd::RemoveTransport,
        cmd::SetMaxPassengers, cmd::SetMaxTransports, cmd::SetVehicleRole, cmd::SetEnclosedPerson,
        cmd::RemoveEnclosedPerson, cmd::ChangePrototype, cmd::ChangeModel, cmd::SetUserData, cmd::SetOwner,
        cmd::SetResponse, cmd::Spawn, cmd::Remove>;
    const CommandChecks checks{*this, msg};
    return Commands::visit(
        [&](const auto& c) {
            using T = std::decay_t<decltype(c)>;
            if constexpr (std::is_same_v<T, cmd::AddPassenger>) {
                if (checks.system_only() && checks.check(c.vehicle) && checks.check(c.person) &&
                    world_.kind(world_.slot(c.person)) == ObjectKind::Person &&
                    world_.kind(world_.slot(c.vehicle)) == ObjectKind::Vehicle) {
                    Mover& p = world_.ensure_mover(c.person, default_params(ObjectKind::Person));
                    Mover* v = world_.mover(c.vehicle); // after ensure_mover: it may move movers
                    if (v && !p.vehicle && v->passengers.size() < v->max_passengers) {
                        const std::uint32_t vs = world_.slot(c.vehicle);
                        for (const auto& action : p.actions) leave_dive(p, action);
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
                if (checks.system_only() && checks.check(c.vehicle) && checks.check(c.person)) {
                    Mover* v = world_.mover(c.vehicle);
                    Mover* p = world_.mover(c.person);
                    if (v && p && p->vehicle == c.vehicle && std::erase(v->passengers, c.person) > 0) {
                        p->vehicle = kNoObject;
                        world_.set_flags(p->slot, world_.flags(p->slot) & ~(kHidden | kInVehicle | kUnplaced));
                        events_.push_back(event::LeftVehicle{p->id, c.vehicle});
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::AddTransport>) {
                if (checks.system_only() && checks.check(c.vehicle) && checks.check(c.person) &&
                    world_.kind(world_.slot(c.person)) == ObjectKind::Person &&
                    world_.kind(world_.slot(c.vehicle)) == ObjectKind::Vehicle) {
                    Mover& p = world_.ensure_mover(c.person, default_params(ObjectKind::Person));
                    Mover* v = world_.mover(c.vehicle);
                    if (v && !p.vehicle && v->transports.size() < v->max_transports) {
                        const std::uint32_t vs = world_.slot(c.vehicle);
                        for (const auto& action : p.actions) leave_dive(p, action);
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
                if (checks.system_only() && checks.check(c.vehicle) && checks.check(c.person)) {
                    Mover* v = world_.mover(c.vehicle);
                    Mover* p = world_.mover(c.person);
                    if (v && p && p->vehicle == c.vehicle && std::erase(v->transports, c.person) > 0) {
                        p->vehicle = kNoObject;
                        // Taken off a team's stretcher too, so that it can be lifted at once.
                        if (PersonState* st = persons_.find(c.person); st && st->carried_by) {
                            if (PersonState* team = persons_.find(st->carried_by); team && team->carrying == c.person) {
                                team->carrying = kNoObject;
                            }
                            if (Mover* cm = world_.mover(st->carried_by); cm && cm->linked == c.person) {
                                cm->linked = kNoObject;
                            }
                            st->carried_by = kNoObject;
                            world_.set_flags(p->slot, world_.flags(p->slot) & ~kCarried);
                        }
                        world_.set_flags(p->slot, world_.flags(p->slot) & ~(kHidden | kInVehicle | kUnplaced));
                        events_.push_back(event::LeftVehicle{p->id, c.vehicle});
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::SetMaxPassengers>) {
                if (checks.system_only() && checks.check(c.vehicle) &&
                    world_.kind(world_.slot(c.vehicle)) == ObjectKind::Vehicle) {
                    const std::uint32_t vs = world_.slot(c.vehicle);
                    Mover& v = world_.ensure_mover(c.vehicle, vehicle_params(world_.prototype(vs)));
                    v.max_passengers =
                        c.force ? c.max : std::max<std::uint32_t>(c.max, static_cast<std::uint32_t>(v.passengers.size()));
                }
            } else if constexpr (std::is_same_v<T, cmd::SetMaxTransports>) {
                if (checks.system_only() && checks.check(c.vehicle) &&
                    world_.kind(world_.slot(c.vehicle)) == ObjectKind::Vehicle) {
                    const std::uint32_t vs = world_.slot(c.vehicle);
                    Mover& v = world_.ensure_mover(c.vehicle, vehicle_params(world_.prototype(vs)));
                    v.max_transports =
                        c.force ? c.max : std::max<std::uint32_t>(c.max, static_cast<std::uint32_t>(v.transports.size()));
                }
            } else if constexpr (std::is_same_v<T, cmd::SetVehicleRole>) {
                if (checks.system_only() && checks.check(c.vehicle) &&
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
                if (checks.system_only() && checks.check(c.vehicle) && checks.check(c.person) &&
                    world_.kind(world_.slot(c.vehicle)) == ObjectKind::Vehicle &&
                    world_.kind(world_.slot(c.person)) == ObjectKind::Person) {
                    const std::uint32_t vs = world_.slot(c.vehicle);
                    Mover& v = world_.ensure_mover(c.vehicle, vehicle_params(world_.prototype(vs)));
                    Mover* patient = world_.mover(c.person);
                    if (!patient || patient->vehicle || v.enclosed_person) return true;
                    patient->vehicle = c.vehicle;
                    world_.set_position(patient->slot, world_.position(vs));
                    world_.set_flags(patient->slot, world_.flags(patient->slot) | kHidden | kInVehicle);
                    v.enclosed_person = c.person;
                    object_flags_[c.vehicle] = object_flags(c.vehicle) | 1u; // OF_PERSON_ENCLOSED
                }
            } else if constexpr (std::is_same_v<T, cmd::RemoveEnclosedPerson>) {
                if (checks.system_only() && checks.check(c.vehicle) &&
                    world_.kind(world_.slot(c.vehicle)) == ObjectKind::Vehicle) {
                    if (Mover* v = world_.mover(c.vehicle)) {
                        Mover* patient = world_.mover(v->enclosed_person);
                        if (patient && patient->vehicle == c.vehicle) {
                            patient->vehicle = kNoObject;
                            auto flags = world_.flags(patient->slot) & ~(kHidden | kInVehicle);
                            // Direct release can be the patient's first real placement.
                            if ((flags & kUnplaced) && v->ground_vehicle() &&
                                !(world_.flags(v->slot) & kUnplaced)) {
                                world_.set_position(patient->slot, world_.position(v->slot));
                                flags &= ~kUnplaced;
                            }
                            world_.set_flags(patient->slot, flags);
                            if (setup_.freeplay && v->ground_vehicle())
                                freeplay_.casualty_placements[patient->id] = true;
                        }
                        v->enclosed_person = kNoObject;
                    }
                    object_flags_[c.vehicle] = object_flags(c.vehicle) & ~1u; // OF_PERSON_ENCLOSED
                }
            } else if constexpr (std::is_same_v<T, cmd::ChangePrototype>) {
                if (checks.system_only() && checks.check(c.object) && !c.prototype.empty()) {
                    ensure_prototype(c.prototype);
                    const std::uint32_t s = world_.slot(c.object);
                    if (world_.prototype(s) != c.prototype) {
                        fire_.change_body_material(c.object, c.prototype);
                        dive_placements_.erase(c.object);
                        if (!world_.anim_state(c.object).transforms.empty())
                            world_.edit_anim_state(c.object).transforms.clear();
                    }
                    world_.set_prototype(s, c.prototype);
                    world_.set_model(s, {});
                    adopt_prototype(c.object, c.prototype);
                    if (world_.mover(c.object) && !created_by_command(c.object) &&
                        std::ranges::find(reshaped_, c.object) == reshaped_.end()) {
                        reshaped_.push_back(c.object);
                    }
                    refresh_handling(c.object);
                    std::erase_if(dents_, [&](const VehicleDents& d) { return d.id == c.object; }); // another body
                    release_vehicle_body(c.object);
                    if (!scene_runs_.empty() || !scene_parts_.empty() || !scenes_done_.empty()) {
                        forget_scene_vehicle(c.object);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::ChangeModel>) {
                if (checks.system_only() && checks.check(c.object) && !c.model.empty()) {
                    dive_placements_.erase(c.object);
                    world_.set_model(world_.slot(c.object), c.model);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetUserData>) {
                if (checks.system_only() && checks.check(c.object)) {
                    world_.set_user_data(world_.slot(c.object), c.value);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetOwner>) {
                if (checks.system_only() && checks.check(c.object)) {
                    const auto slot = world_.slot(c.object);
                    const auto previous = world_.owner(slot);
                    const bool was_public = (world_.flags(slot) & kPublicSelection) != 0;
                    if (was_public) {
                        world_.set_flags(slot, world_.flags(slot) & ~kPublicSelection);
                    }
                    world_.set_owner(slot, c.owner);
                    if (setup_.policy != ControlPolicy::Owner || (!was_public && previous == c.owner)) return true;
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
                if (checks.check_mover(c.object)) {
                    Mover* mv = world_.mover(c.object);
                    mv->response = c.response;
                    mv->response_approached = false;
                    LightState& l = world_.edit_lights(c.object);
                    const std::uint16_t before = l.groups();
                    l.blue = c.response != Response::None;
                    l.switched(before, tick_);
                }
            } else if constexpr (std::is_same_v<T, cmd::Spawn>) {
                if (checks.system_only()) {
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
                            m.parked_from = time() + kParkedAfter;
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
                if (checks.system_only() && checks.check(c.object)) {
                    remove_object(c.object);
                }
            }
            return true;
        },
        msg.command, false);
}

} // namespace oe::sim
