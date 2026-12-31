#include "oe/sim/simulation.hpp"
#include "simulation_names.hpp"
#include "movement_rules.hpp"
#include "oe/sim/vec.hpp"
#include "command_checks.hpp"

#include <algorithm>
#include <cmath>
#include <type_traits>

namespace oe::sim {

using detail::equal_ci;
using detail::reset_route;

bool Simulation::apply_movement_orders(const CommandMessage& msg) {
    using Commands = CommandSet<
        cmd::MoveTo, cmd::PushOrder, cmd::ExecuteCommand, cmd::FollowPath, cmd::Pursue, cmd::Escape,
        cmd::SetObjectPath, cmd::RemoveFromRouter, cmd::SetSpawnPointEnabled, cmd::SetCurrentPathSpeed,
        cmd::SetPathPaused, cmd::SetPathOnFinishDeleteObject, cmd::Wait, cmd::RotateTarget, cmd::TurnTo,
        cmd::MoveToPoint, cmd::EnterVehicle, cmd::LeaveVehicle, cmd::Flee, cmd::ClearActions, cmd::FlyTo,
        cmd::EnterHouse, cmd::LeaveHouse, cmd::PutInVehicle, cmd::ReturnToBase, cmd::DeleteOwner>;
    const CommandChecks checks{*this, msg};
    return Commands::visit(
        [&](const auto& c) {
            using T = std::decay_t<decltype(c)>;
            if constexpr (std::is_same_v<T, cmd::MoveTo>) {
                if (!std::isfinite(c.target.x) || !std::isfinite(c.target.y) || !std::isfinite(c.target.z)) {
                    checks.reject("invalid target");
                } else if (checks.check_mover(c.object)) {
                    Action a = make_action(Action::Type::Move);
                    a.target = c.target;
                    const auto& mover = *world_.mover(c.object);
                    if (c.landing_stage) {
                        const auto* stage = trailer_stage(c.landing_stage);
                        const auto bank = stage ? landing_point(*stage, -0.7f) : std::nullopt;
                        if (!bank || !mover.ground_vehicle() || c.follow) {
                            checks.reject("unusable trailer stage");
                            return true;
                        }
                        a.path = stage->id;
                        a.target = *bank;
                    }
                    if (c.follow) {
                        const auto cls = mover.params.mover_class;
                        if ((cls != MoverClass::Boat && cls != MoverClass::Ship) ||
                            c.follow == c.object || !world_.exists(c.follow)) {
                            checks.reject("invalid water rescue target");
                            return true;
                        }
                        a.other = c.follow;
                    }
                    // At a bridge a height says over or under it; make it the ground meant.
                    if (under_bridge_possible(a.target.x, a.target.y)) a.target.z = ground_height_near(a.target);
                    prepare_move(*world_.mover(c.object), c.keep_action, c.insert);
                    push_action(c.object, a, c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::PushOrder>) {
                const bool needs_target = c.kind == OrderKind::Negotiate || c.kind == OrderKind::AskPerson ||
                                          c.kind == OrderKind::EvacuatePerson || c.kind == OrderKind::PickUp ||
                                          c.kind == OrderKind::Pull || c.kind == OrderKind::LoadUp ||
                                          c.kind == OrderKind::LiftWithCrane || c.kind == OrderKind::Follow ||
                                          c.kind == OrderKind::TurnToActor || c.kind == OrderKind::Repair;
                const bool scripted = c.kind == OrderKind::Jump || c.kind == OrderKind::Repair;
                if ((!scripted || checks.system_only()) && checks.check_mover(c.object)) {
                    if (c.target && !checks.check(c.target)) {
                        // rejected by check
                    } else if (needs_target && !c.target) {
                        checks.reject("the order needs a target");
                    } else if (!std::isfinite(c.value) || !std::isfinite(c.point.x) || !std::isfinite(c.point.y) ||
                               !std::isfinite(c.point.z) || c.halt_type > 2 || c.text.size() > 255) {
                        checks.reject("bad order");
                    } else if (c.kind == OrderKind::LoadUp && c.flag_a) {
                        if (checks.system_only()) {
                            Mover& carrier = *world_.mover(c.object);
                            const auto slot = world_.slot(c.target);
                            if (!is_transporter(c.object) || !world_.mover(c.target) ||
                                world_.owner(carrier.slot) != world_.owner(slot) ||
                                distance_xy(world_.position(carrier.slot), world_.position(slot)) > kCraneReach ||
                                !attach_load(carrier, c.target)) {
                                checks.reject("cannot attach initial vehicle load");
                            }
                        }
                    } else if (c.kind == OrderKind::TurnToActor) {
                        Action a = make_action(Action::Type::TurnTo);
                        a.other = c.target;
                        a.target = c.point;
                        push_action(c.object, a, c.insert);
                    } else {
                        Action a = make_action(Action::Type::Order);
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
                    checks.reject("invalid map target");
                } else if (checks.check(c.object)) {
                    world_.ensure_mover(c.object, default_params(world_.kind(world_.slot(c.object))));
                    Action a = make_action(Action::Type::ExecuteCommand);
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
            } else if constexpr (std::is_same_v<T, cmd::FollowPath>) {
                if (checks.check_mover(c.object)) {
                    const auto path = find_path_index(c.path, c.options.id);
                    if (!path) {
                        checks.reject("no path named '" + c.path + "'");
                    } else {
                        Action a = make_action(Action::Type::FollowPath);
                        a.path = *path;
                        a.mode = static_cast<std::uint8_t>(c.options.direction);
                        a.value = c.options.speed;
                        push_action(c.object, a, c.insert);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::Pursue>) {
                if (checks.check_mover(c.object) && checks.check(c.target)) {
                    Action a = make_action(Action::Type::Pursue);
                    a.other = c.target;
                    a.target = world_.position(world_.slot(c.target));
                    push_action(c.object, a, c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::Escape>) {
                if (checks.check_mover(c.object)) {
                    Action a = make_action(Action::Type::Evade);
                    a.value = std::max(0.0f, c.seconds);
                    push_action(c.object, a, c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetObjectPath>) {
                if (checks.system_only() && checks.check(c.object)) {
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
                        m.actions.front().mode == static_cast<std::uint8_t>(c.options.direction)) return true;
                    // Ordinary patrols separately queue a FollowPath action.
                    if (!m.actions.empty() && m.actions.front().assigned_track) {
                        reset_route(m);
                        m.speed = 0;
                    }
                    std::erase_if(m.actions, [](const Action& a) { return a.assigned_track; });
                    const bool staged = mission_running() && mission_.status.cutscene && world_.owner(s) == kNoPlayer;
                    const bool train = m.vehicle_like() && m.params.mover_class == MoverClass::TrackVehicle;
                    if (path && (staged || train || drifting)) {
                        Action a = make_action(Action::Type::FollowPath);
                        a.assigned_track = true;
                        a.path = *path;
                        a.value = m.object_path_speed;
                        a.mode = static_cast<std::uint8_t>(c.options.direction);
                        push_action(c.object, a, ActionInsert::Append);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::RemoveFromRouter>) {
                if (checks.system_only() && checks.check(c.object)) {
                    unrouted_.insert(c.object.value);
                    set_in_pathfinder(c.object, false);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetSpawnPointEnabled>) {
                if (checks.system_only()) {
                    for (Spawner& sp : spawners_) {
                        if (!sp.removed && equal_ci(sp.name, c.name)) {
                            sp.enabled = c.enabled;
                        }
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::SetCurrentPathSpeed>) {
                if (checks.system_only() && checks.check(c.object) && std::isfinite(c.speed) && c.speed >= 0 &&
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
                if (checks.system_only() && checks.check(c.object)) {
                    const std::uint32_t s = world_.slot(c.object);
                    world_.ensure_mover(c.object, default_params(world_.kind(s))).path_paused = c.paused;
                }
            } else if constexpr (std::is_same_v<T, cmd::SetPathOnFinishDeleteObject>) {
                if (checks.system_only() && c.path_index < paths_.size()) {
                    paths_[c.path_index].on_finish_delete_object = c.delete_on_finish;
                }
            } else if constexpr (std::is_same_v<T, cmd::Wait>) {
                // Any object can wait and run commands: scripts drive loops on hidden
                // helper objects (BFERF and KH sirens).
                if (checks.check(c.object)) {
                    world_.ensure_mover(c.object, default_params(world_.kind(world_.slot(c.object))));
                    Action a = make_action(Action::Type::Wait);
                    a.mode = static_cast<std::uint8_t>(c.kind);
                    a.value = c.kind == cmd::WaitKind::Nop ? 0.0f : std::max(0.0f, c.seconds);
                    a.agent = c.effect;
                    push_action(c.object, a, c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::RotateTarget>) {
                if (checks.system_only() && checks.check(c.object) && checks.check(c.target) && std::isfinite(c.seconds) &&
                    std::isfinite(c.radians.x) && std::isfinite(c.radians.y) && std::isfinite(c.radians.z)) {
                    // A placed door is ordinary scenery until a script animates it.
                    for (const ObjectId id : {c.object, c.target}) {
                        world_.ensure_mover(id, default_params(world_.kind(world_.slot(id))));
                    }
                    Action a = make_action(Action::Type::RotateTarget);
                    a.other = c.target;
                    a.target = c.radians;
                    a.value = c.seconds;
                    push_action(c.object, a, c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::TurnTo>) {
                if (checks.check_mover(c.object)) {
                    Action a = make_action(Action::Type::TurnTo);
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
                if (checks.system_only() && checks.check(c.object)) {
                    world_.ensure_mover(c.object, default_params(world_.kind(world_.slot(c.object))));
                    Action a = make_action(Action::Type::MoveToPoint);
                    a.other = c.target;
                    a.value = std::isfinite(c.speed) ? std::max(0.0f, c.speed) : 0.0f;
                    push_action(c.object, a, c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::EnterVehicle>) {
                if (checks.check_mover(c.person)) {
                    const std::uint32_t ps = world_.slot(c.person), vs = world_.slot(c.vehicle);
                    if (world_.kind(ps) != ObjectKind::Person || vs == World::kNoSlot ||
                        world_.kind(vs) != ObjectKind::Vehicle) {
                        checks.reject("a person enters a vehicle");
                    } else {
                        Action a = make_action(Action::Type::EnterVehicle);
                        a.other = c.vehicle;
                        push_action(c.person, a, c.insert);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::LeaveVehicle>) {
                if (checks.check_mover(c.person)) {
                    push_action(c.person, make_action(Action::Type::LeaveVehicle), c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::Flee>) {
                if (checks.check_mover(c.object)) {
                    Action a = make_action(Action::Type::Flee);
                    a.target = c.from;
                    a.value = std::max(0.0f, c.radius);
                    push_action(c.object, a, c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::ClearActions>) {
                if (checks.check_mover(c.object)) {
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
            } else if constexpr (std::is_same_v<T, cmd::FlyTo>) {
                if (checks.check_mover(c.object)) {
                    Action a = make_action(Action::Type::Fly);
                    a.target = c.target;
                    a.land = c.land;
                    a.value = c.heading;
                    push_action(c.object, a, c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::EnterHouse>) {
                if (checks.check_mover(c.person)) {
                    const std::uint32_t hs = world_.slot(c.house);
                    if (world_.kind(world_.slot(c.person)) != ObjectKind::Person || hs == World::kNoSlot ||
                        (world_.kind(hs) != ObjectKind::House && world_.kind(hs) != ObjectKind::OpenHouse)) {
                        checks.reject("a person enters a house");
                    } else {
                        Action a = make_action(Action::Type::EnterHouse);
                        a.other = c.house;
                        push_action(c.person, a, c.insert);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::LeaveHouse>) {
                if (checks.check_mover(c.person)) {
                    Action a = make_action(Action::Type::LeaveHouse);
                    a.other = c.house;
                    push_action(c.person, a, c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::PutInVehicle>) {
                if (checks.check_mover(c.object)) {
                    const std::uint32_t vs = world_.slot(c.vehicle);
                    if (vs == World::kNoSlot || world_.kind(vs) != ObjectKind::Vehicle) {
                        checks.reject("a person is put into a vehicle");
                    } else {
                        Action a = make_action(Action::Type::PutInVehicle);
                        a.other = c.vehicle;
                        a.subject = c.person;
                        push_action(c.object, a, c.insert);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::ReturnToBase>) {
                if (checks.check_mover(c.object)) {
                    push_action(c.object, make_action(Action::Type::ReturnToBase), c.insert);
                }
            } else if constexpr (std::is_same_v<T, cmd::DeleteOwner>) {
                // Any object has an action list in the original (doors, barriers, props).
                if (checks.check(c.object)) {
                    world_.ensure_mover(c.object, default_params(world_.kind(world_.slot(c.object))));
                    Action a = make_action(Action::Type::DeleteOwner);
                    if (std::isfinite(c.delay) && c.delay >= 0) {
                        a.mode = 1;
                        a.value = c.delay;
                    }
                    push_action(c.object, a, c.insert);
                }
            }
            return true;
        },
        msg.command, false);
}

} // namespace oe::sim
