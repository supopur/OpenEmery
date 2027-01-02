#include "oe/sim/simulation.hpp"
#include "simulation_placement.hpp"
#include "movement_rules.hpp"
#include "flight_rules.hpp"
#include "oe/model/vehicle_type.hpp"
#include "oe/sim/hand_reach.hpp"
#include "oe/sim/vec.hpp"
#include "vehicle_geometry.hpp"
#include "walk_batch.hpp"
#include "walk_vehicle.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace oe::sim {

using detail::rotate;
using detail::kEntryLane;
using detail::kPersonSpacing;
using detail::kPersonReach;
using detail::reset_route;
using detail::departure_point;
using detail::rotor_wait;

namespace {

constexpr float kExitGate = 500;           // a way out this near an entry lane's start is that lane's gate
constexpr float kExitReached = 50;         // a vehicle this close to the way out has arrived
constexpr float kDogSearchRange = 4000; // a searching dog finds casualties this near (likely)


// A crane's lift whose load already hangs: only the raising is left (phases Hook and Raise of crane_lift_step).
bool lifted(const Action& a) {
    return a.type == Action::Type::Order && static_cast<OrderKind>(a.mode) == OrderKind::LiftWithCrane &&
           a.phase >= 4;
}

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
        return (order == OrderKind::LiftWithCrane && !lifted(a)) || order == OrderKind::LoadUp ||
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

} // namespace

void Simulation::abort_actions(const Mover& m) {
    for (const auto& a : m.actions) leave_dive(m, a);
    if (!mission_running()) return;
    for (const auto& a : m.actions) {
        // An order given while the load rises (put it down there) ends the lift as done, not aborted.
        if (a.has_run) queue_action_call(lifted(a) ? MissionCall::Kind::PostAction : MissionCall::Kind::AbortAction, m, a);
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
            if (!m->vehicle_like() && world_.find_command(m->slot, "Dive") && water_at(c.target)) {
                const auto site = dive_site(c.target);
                if (!water_at(spot) || (site && !is_in_virtual_object(*site, spot))) spot = c.target;
                spot.z = water_height(spot.x, spot.y).value_or(c.target.z);
            } else if (auto p = m->vehicle_like() || nav_mesh_.empty()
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
    leave_dive(m, done);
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
            // Scripted tows need not belong to a Freeplay event. Only deliver empty,
            // transportable vehicles this way, not equipment riding on the same flatbed.
            constexpr std::uint32_t kTransportable = 16u; // OF_TRANSPORTABLE
            const Mover* cargo = world_.mover(load);
            const bool tow = vehicle_type(m.id) == model::vehicle_type::kTowTruck && cargo &&
                             world_.kind(cargo->slot) == ObjectKind::Vehicle &&
                             (object_flags(load) & kTransportable) && !cargo->enclosed_person &&
                             cargo->passengers.empty() && cargo->transports.empty() &&
                             !cargo->stretcher_patient && !fire_.is_burning(load);
            // Campaign scripts count the wreck leaving via OnMissionLeft.
            if (freeplay_.wrecks.contains(load) || mission_running() || tow ||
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
            // Offer the script the burning object, retaining the chosen fire child
            // for the automatic range and visibility checks after it queues an attack.
            const FireId automatic = a.auto_extinguish ? a.fire : FireId{};
            current->auto_extinguish = false;
            const ScriptCommandCall call{id, a.command, a.other, automatic ? FireId{} : a.fire, a.target,
                                         a.has_pos, a.child_id, a.check_target,
                                         {static_cast<cmd::MapTarget::Kind>(a.mode), a.path}};
            executing_command_ = id;
            command_serial_ = action_serial_;
            const PlayerId previous_player = std::exchange(script_player_, a.script_player);
            command_handler_(call);
            if (automatic) {
                if (auto* actor = world_.mover(id)) {
                    auto& q = actor->actions;
                    const auto attack = std::find_if(q.begin(), q.end(), [&](const Action& queued) {
                        return queued.serial > command_serial_ && queued.type == Action::Type::Extinguish &&
                               queued.other == call.target;
                    });
                    if (attack != q.end()) {
                        if (!attack->fire) attack->fire = automatic;
                        attack->auto_extinguish = true;
                        // The manual command may start with a walk to an attack position.
                        // Idle targeting has already checked reach and sight from here.
                        // Let the delivery action face the fire without relocating a hose.
                        const auto first = std::ranges::find(q, deferred_list_, &Action::serial);
                        if (first < attack && std::all_of(first, attack, [](const Action& step) {
                                return step.type == Action::Type::Move || step.type == Action::Type::TurnTo ||
                                       step.type == Action::Type::MoveWithHose;
                            })) deferred_list_ = attack->serial;
                    }
                }
            }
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

void Simulation::disembark_at(Mover& m, Mover& v, Vec3 door) {
    const ObjectId vehicle = m.vehicle;
    // A carried person leaves in the same action, still carried. An escort
    // link (an officer leading a suspect) is separate and ends at boarding.
    if (PersonState* me = persons_.find(m.id)) {
        if (me->carrying) {
            Mover* carried = world_.mover(me->carrying);
            PersonState* other = persons_.find(me->carrying);
            if (carried && other && other->carried_by == m.id && carried->vehicle == vehicle &&
                std::erase(v.transports, carried->id) > 0) {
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
    std::erase(v.passengers, m.id);
    std::erase(v.transports, m.id);
    m.vehicle = kNoObject;
    world_.set_position(m.slot, door);
    world_.set_flags(m.slot, world_.flags(m.slot) & ~(kHidden | kInVehicle | kUnplaced | kCarried));
    events_.push_back(event::LeftVehicle{m.id, vehicle});
}

bool Simulation::start_action(Mover& m, Action& a) {
    const Vec3 pos = world_.position(m.slot);
    const bool inside = static_cast<bool>(m.vehicle);
    const auto in_body = [&](const Mover& v, Vec3 spot) {
        const Vec3 at = world_.position(v.slot);
        return std::abs(at.z - spot.z) <= 300 &&
               detail::WalkBox(at, v).outside(spot) < detail::kWalkRadius;
    };
    // A recessed door can leave even its offset point inside the body.
    const auto outside_door = [&](const Mover& v, Vec3 door) {
        return in_body(v, door) ? approach_point(v.id, door, 30) : door;
    };
    const auto walk_to_door = [&](const Mover& v, bool rear) {
        const Vec3 door = outside_door(v, vehicle_door(v, pos, rear));
        // If the door is cut off, try the side facing the walker, never the vehicle centre.
        return plan_walk(m, pos, door) || plan_walk(m, pos, approach_point(v.id, pos, detail::kWalkCorner));
    };
    if (a.type == Action::Type::TurnTo && aerial(m.id) && aerial(m.id)->active()) return false;
    const bool moves = a.type == Action::Type::Move || a.type == Action::Type::Fly ||
                       a.type == Action::Type::FollowPath || a.type == Action::Type::ReturnToBase ||
                       a.type == Action::Type::Pursue || a.type == Action::Type::MoveToPoint ||
                       (a.type == Action::Type::WaterAir &&
                        static_cast<WaterAirKind>(a.mode) == WaterAirKind::CrossBridge);
    if (moves && m.vehicle_like()) {
        // A ladder or crane stays put until its outriggers are in.
        if (world_.ladder(m.id).installed || (aerial(m.id) && (aerial(m.id)->active() || hose_of(m.id))))
            return false;
        const auto* tank = water_tank(m.id);
        if ((!setup_.hoses.vehicle_drives_with_hoses || tank) && ((tank && tank->attendant) || hose_at(m.id)))
            return false;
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
            if (a.path) {
                if (!trailer_stage(a.path)) return false;
                a.phase = 0;
            }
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
        if (distance_xy(pos, outside_door(*v, *rear)) <= gap) {
            reset_route(m);
            return true;
        }
        return walk_to_door(*v, false);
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
        // Decontamination comes before treatment (maintainer, docs/legacy/behaviour.md "Contamination").
        if (a.type == Action::Type::Heal && t->contamination) {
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
        bool searching_hidden = false;
        for (const PersonState& t : persons_.all()) {
            const std::uint32_t ts = world_.slot(t.id);
            const Mover* tm = world_.mover(t.id);
            if (t.id == m.id || !t.injured || t.carried_by || ts == World::kNoSlot || (tm && tm->vehicle)) {
                continue;
            }
            // Search for undiscovered casualties before revisiting a
            // patient that the dog has already found.
            const float d = distance_xy(pos, world_.position(ts));
            if (d >= kDogSearchRange) continue;
            const bool hidden = (object_flags(t.id) & (1u << 13)) != 0;
            if (hidden != searching_hidden ? hidden : d < best_d) {
                searching_hidden = hidden;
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
        return walk_to_door(*v, treatment || uses_rear_door(m));
    }
    case Action::Type::LeaveVehicle: {
        Mover* v = world_.mover(m.vehicle);
        if (!inside || !v || v->enclosed_person == m.id || v->stretcher_patient == m.id) {
            return false;
        }
        // A script can queue LeaveCar directly, and commands can change while waiting.
        const auto exit = crew_exit(v->id, m.id);
        if (exit == CrewExit::Blocked) return false;
        const bool swim = exit == CrewExit::Swim;
        const Vec3 vp = world_.position(v->slot);
        Vec3 door = outside_door(*v, vehicle_door(*v, vp, uses_rear_door(m)));
        if (swim) door.z = vp.z;
        // People getting out one after another stand side by side along the vehicle, in
        // further rows where there is no room, and on the other side if a neighbour is in the
        // way. Spots are compared after snapping to walkable ground, which can bring several
        // to one place and does not know about vehicles.
        const Vec3 along{std::cos(v->heading), std::sin(v->heading), 0};
        const float out_x = door.x - vp.x, out_y = door.y - vp.y;
        const float out_len = std::max(1.0f, std::hypot(out_x, out_y));
        const Vec3 away{out_x / out_len, out_y / out_len, 0};
        const auto exit_spot = [&](Vec3 spot) -> std::optional<Vec3> {
            if (swim) {
                spot.z = water_height(spot.x, spot.y).value_or(vp.z);
                if (!water_at(spot) || (!grid_.passable(MoverClass::Boat, spot.x, spot.y) &&
                                        !grid_.passable(MoverClass::Diver, spot.x, spot.y))) {
                    return std::nullopt;
                }
            } else {
                if (!nav_mesh_.empty() || !grid_.empty()) {
                    const auto cls = m.params.mover_class;
                    const auto p = nav_mesh_.empty()
                                       ? grid_.nearest_passable(cls, spot, 300)
                                       : nav_mesh_.nearest_passable(cls, spot, 300, *nav_scratch_);
                    if (!p) return std::nullopt;
                    spot = *p;
                }
                spot.z = ground_height_near({spot.x, spot.y, vp.z});
            }
            if (in_body(*v, spot)) return std::nullopt;
            for (const Mover& o : world_.movers()) {
                if (o.id == v->id || o.id == m.id || o.vehicle || o.loaded_on || o.house ||
                    (world_.flags(o.slot) & (kHidden | kInVehicle | kUnplaced | kCarried))) continue;
                if (o.vehicle_like()) {
                    if (o.collides && in_body(o, spot)) return std::nullopt;
                } else if (distance_xy(world_.position(o.slot), spot) < kPersonSpacing) {
                    return std::nullopt;
                }
            }
            return spot;
        };
        // The door's mirror image in the vehicle's long axis, for the other side.
        const float ahead = out_x * along.x + out_y * along.y;
        const Vec3 mirrored{vp.x + 2 * ahead * along.x - out_x, vp.y + 2 * ahead * along.y - out_y, door.z};
        const Vec3 mirrored_away = along * (2 * (away.x * along.x + away.y * along.y)) - away;
        auto stand = exit_spot(door);
        // Between parallel cars the normal step out can be too long even
        // when there is room to stand at the door. Try that before shifting
        // along the vehicle or sending the passenger to the other side.
        if (!swim && !stand) stand = exit_spot(approach_point(m.vehicle, door, detail::kWalkCorner));
        for (int k = 1; k < 72 && !stand; ++k) {
            const bool other_side = k >= 36;
            const float shift = static_cast<float>((k % 12 + 1) / 2) * kPersonSpacing * (k % 2 == 1 ? 1.0f : -1.0f);
            const float row = static_cast<float>(k % 36 / 12) * kPersonSpacing;
            const Vec3 from_door = other_side ? mirrored : door;
            const Vec3 outward = other_side ? mirrored_away : away;
            stand = exit_spot(from_door + along * shift + outward * row);
        }
        if (!stand) return false;
        if (!swim) swing_door(*v, *stand, uses_rear_door(m));
        a.other = m.vehicle; // EActionLeaveCar still needs the source after the person is outside.
        disembark_at(m, *v, *stand);
        return true;
    }
    case Action::Type::ContaminationByObject:
    case Action::Type::Wait:
    case Action::Type::TurnTo:
        if (a.other && (m.params.mover_class == MoverClass::Boat || m.params.mover_class == MoverClass::Ship)) {
            const auto target = world_.slot(a.other);
            if (target == World::kNoSlot) return false;
            a.target = world_.position(target);
        }
        return true;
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
        const bool basket = in_basket(m); // a person at a ladder's cannon works from the basket
        if (inside && !m.vehicle_like() && !basket) {
            return false;
        }
        const auto mode = static_cast<ExtinguishMode>(a.mode);
        if (mode != ExtinguishMode::Air && !can_extinguish_at(m, pos, a.other, a.fire)) {
            return false;
        }
        if (auto* hose = hose_of(m.id); hose && hose->size != HoseSize::None) return !inside;
        Vec3 goal = a.target;
        std::uint32_t ts = World::kNoSlot;
        if (mode != ExtinguishMode::Air) {
            ts = world_.slot(a.other);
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
        const float d = a.fire ? distance_xy(pos, goal) : std::sqrt(range_distance_sq(ts, pos));
        if (d > reach) {
            if (a.auto_extinguish) return false;
            const auto cls = m.params.mover_class;
            if (cls == MoverClass::Ship || cls == MoverClass::Boat) {
                const Vec3 spot = d > 1 ? goal + (pos - goal) * ((reach * 0.8f) / d) : goal;
                // A shore fire can have an approach point deep on land. Pick
                // navigable water in cannon range, never a spot across the bank.
                if (grid_.passable(cls, spot.x, spot.y) && plan_move(m, spot)) return true;
                const auto near = grid_.nearest_passable(cls, goal, reach);
                return near && plan_move(m, *near);
            }
            const float cd = distance_xy(pos, goal);
            Vec3 spot = (!a.fire && ts != World::kNoSlot &&
                         (world_.kind(ts) == ObjectKind::House || world_.kind(ts) == ObjectKind::OpenHouse))
                            ? approach_point(a.other, pos, reach * 0.8f)
                            : (cd > 1 ? goal + (pos - goal) * ((reach * 0.8f) / cd) : goal);
            if (!m.vehicle_like() && !m.house && open_house_at(spot)) {
                const Vec3 dir = cd > 1 ? (pos - goal) * (1.0f / cd) : Vec3{1, 0, 0};
                bool found = false;
                for (int i = 0; i < 16 && !found; ++i) {
                    const int step = (i % 2 ? 1 : -1) * ((i + 1) / 2);
                    const float angle = static_cast<float>(step) * kPi / 8.0f;
                    const Vec3 rot{std::cos(angle) * dir.x - std::sin(angle) * dir.y,
                                   std::sin(angle) * dir.x + std::cos(angle) * dir.y, 0};
                    Vec3 cand = goal + rot * (reach * 0.8f);
                    cand.z = ground_height(cand.x, cand.y);
                    if (!open_house_at(cand) && grid_.passable(cls, cand.x, cand.y)) {
                        spot = cand;
                        found = true;
                    }
                }
                if (!found) return false;
            }
            return plan_move(m, spot);
        }
        return true;
    }
    }
    return false;
}

} // namespace oe::sim
