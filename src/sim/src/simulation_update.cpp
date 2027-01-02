#include "oe/sim/simulation.hpp"
#include "simulation_animation.hpp"
#include "simulation_placement.hpp"
#include "movement_rules.hpp"
#include "flight_rules.hpp"
#include "oe/model/vehicle_type.hpp"
#include "oe/sim/vec.hpp"
#include "vehicle_geometry.hpp"
#include "walk_vehicle.hpp"

#include <algorithm>
#include <cmath>

namespace oe::sim {

using detail::rotate;
using detail::kGiveUpTime;
using detail::departure_point;
using detail::rotor_wait;

namespace {

constexpr float kHeliVerticalRate = 600;
constexpr float kHeliFlareHeight = 500;
constexpr float kHeliMinDescent = 100;
constexpr float kHeliLandingTurn = 6;
constexpr float kClimbRate = 300;        // flying units: height change per second
constexpr float kFlyTurnRate = 2;        // flying units: radians per second
constexpr float kKeptActionWalk = 0.6f;  // share of its speed a person walks at while it keeps an action

bool above_landing_surface(const Simulation& sim, const Mover& aircraft, Vec3 pos) {
    const auto role = sim.vehicle_type(aircraft.id);
    const bool helicopter = is_service_helicopter(role) || role == model::vehicle_type::kTvHeli;
    return pos.z > sim.landing_height(pos) + (helicopter ? kHeliGroundClearance : 1.f);
}

} // namespace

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
    m.airborne = above_landing_surface(*this, m, pos);
    place(m, pos);
    world_.set_rotation(m.slot, rotation_z(m.heading));
    world_.set_flags(m.slot, (world_.flags(m.slot) | kUpright) & ~kAirborne);
    if (m.airborne) {
        world_.set_flags(m.slot, world_.flags(m.slot) | kAirborne);
    }
    return done;
}

void Simulation::turn_step(Mover& m, Action& a, float goal) {
    if (world_.kind(m.slot) == ObjectKind::Person) m.speed = 0;
    const float err = wrap_angle(goal - m.heading);
    const float rate = m.vehicle_like() ? detail::kVehicleTurnRate : m.params.turn_rate;
    const float heading = wrap_angle(m.heading + std::clamp(err, -rate * dt_, rate * dt_));
    const Vec3 at = world_.position(m.slot);
    const auto cls = m.params.mover_class;
    if ((cls == MoverClass::Boat || cls == MoverClass::Ship) && vessel_hits_shore(m, at, m.heading, heading)) {
        finish_action(m, false);
        return;
    }
    if (a.mode == 0 && m.ground_vehicle() && collides(m, at, at, heading)) {
        // Scripts straighten a vehicle in its station bay, between walls and neighbours. It
        // turns through what is in the way when it fits once turned, or when it already
        // stands in something; only a turn into something is given up.
        Mover turned = m; // collides() sweeps from the mover's own heading
        turned.heading = goal;
        if (collides(turned, at, at, turned.heading) && !collides(m, at, at, m.heading)) {
            finish_action(m, false);
            return;
        }
        a.mode = 1; // decided once, for the whole turn
    }
    m.heading = heading;
    world_.set_rotation(m.slot, rotation_z(m.heading));
    world_.set_flags(m.slot, world_.flags(m.slot) | kUpright);
    if (std::abs(err) < 0.02f) {
        finish_action(m, true);
    }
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
    if (!m.vehicle_like() && m.avoid_time >= detail::kWalkGiveUp) {
        // Never disable collision to finish a blocked walk. Abort at the action
        // boundary, not inside walk(), whose callers still hold a reference to a.
        m.speed = 0;
        finish_action(m, false);
        return;
    }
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
            p && ((p->injured && !(p->drowning() && a.type == Action::Type::FollowPath && a.assigned_track)) ||
                  p->carried_by || p->led_by || p->arrest_by || p->gave_up > 0)) {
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
    // SetPosition can put an aircraft in the air or back on a pad between flight steps.
    // Keep the flag used by crew_exit and the snapshot in sync with the boarding check.
    const auto grounded_for_boarding = [this](Mover& vehicle) {
        if (vehicle.params.mover_class == MoverClass::Airplane) {
            const bool airborne = above_landing_surface(*this, vehicle, world_.position(vehicle.slot));
            if (airborne != vehicle.airborne) {
                vehicle.airborne = airborne;
                const auto flags = world_.flags(vehicle.slot);
                world_.set_flags(vehicle.slot, airborne ? flags | kAirborne : flags & ~kAirborne);
            }
        }
        return !vehicle.airborne;
    };
    if (!a.started) {
        if (mission_running() && !a.pre_checked) return; // a new front since mission_pre_actions()
        a.started = true;
        // Check before planning the walk, including boarding from a nearby door.
        if (a.type == Action::Type::EnterVehicle || a.type == Action::Type::PutInVehicle) {
            auto* vehicle = world_.mover(a.other);
            if (!vehicle || !grounded_for_boarding(*vehicle)) {
                finish_action(m, false);
                return;
            }
        }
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
        if (a.type == Action::Type::Move && a.path && a.phase == 1) {
            const auto* stage = trailer_stage(a.path);
            if (!stage) {
                finish_action(m, false);
                break;
            }
            // The stage arrow points into the water. Position the rear of the
            // carrier along it before the mod reads the transformed child.
            turn_step(m, a, std::atan2(-stage->direction.y, -stage->direction.x));
            break;
        }
        if (a.type == Action::Type::Move && a.other &&
            (m.params.mover_class == MoverClass::Boat || m.params.mover_class == MoverClass::Ship)) {
            const auto target = world_.slot(a.other);
            if (target == World::kNoSlot || world_.flags(target) & (kHidden | kInVehicle)) {
                finish_action(m, false);
                break;
            }
            const Vec3 now = world_.position(target);
            // A swimmer alongside the bow is close enough to turn and pick
            // up. Pursuing their exact centre would keep circling a drifter
            // or drive the hull over them before the pickup gets its turn.
            const auto next = std::find_if(m.actions.begin() + 1, m.actions.end(), [](const Action& order) {
                return order.type != Action::Type::TurnTo;
            });
            if (next != m.actions.end() && next->type == Action::Type::Order &&
                next->mode == static_cast<std::uint8_t>(OrderKind::PickUp) && next->other == a.other &&
                distance_xy(world_.position(m.slot), now) <=
                    std::min(detail::kPickUpReach, 0.5f * m.params.length + world_.radius_xy(target))) {
                m.speed = 0;
                finish_action(m, true);
                break;
            }
            // Refresh a drifting pickup target after it leaves the planned destination cell.
            if (distance_xy(a.target, now) >= grid_.cell_size()) {
                a.target = now;
                if (!plan_move(m, now)) {
                    finish_action(m, false);
                    break;
                }
            }
        }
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
            } else if (a.type == Action::Type::Move && a.path) {
                const auto* stage = trailer_stage(a.path);
                if (!stage || distance_xy(world_.position(m.slot), stage->centre) > stage->radius) {
                    finish_action(m, false);
                    break;
                }
                m.speed = 0;
                a.phase = 1;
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
        if (!v || !grounded_for_boarding(*v) || !p || ps == World::kNoSlot ||
            world_.kind(ps) != ObjectKind::Person || p->vehicle ||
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
        if (world_.kind(m.slot) != ObjectKind::Person &&
            detail::start_object_animation(world_, setup_, m.id, animation_name(a.path), time())) {
            set_in_pathfinder(m.id, !(world_.flags(m.slot) & kHidden));
        }
        ++m.anim_serial;
        finish_action(m, true);
        break;
    case Action::Type::ShowHide: {
        hide_actor(m.id, a.value != 0);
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
        if (a.mode == static_cast<std::uint8_t>(cmd::WaitKind::EmitParticles)) keep_work_dust(m, a);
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
    case Action::Type::TurnTo:
        turn_step(m, a, heading_to(world_.position(m.slot), a.target));
        break;
    case Action::Type::EnterVehicle: {
        if (!walk(m, 1)) {
            break;
        }
        const ObjectId vehicle_id = a.other;
        Mover* v = world_.mover(vehicle_id);
        const std::uint32_t vs = world_.slot(vehicle_id);
        if (!v || vs == World::kNoSlot || !grounded_for_boarding(*v)) {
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
        // A script may have seated this very prisoner with AddTransport during the walk.
        // End the hold as PutInVehicle would, without loading the same person twice.
        if (me && me->leading && std::ranges::find(v->transports, me->leading) != v->transports.end()) {
            release_led(m, false);
        }
        const ObjectId carried = me ? me->carrying : kNoObject;
        // The last transport place can fill during the walk. Never board the escort
        // alone: that would break the hold and leave the prisoner outside. A rescue
        // dog boards by a separate order.
        const ObjectId led = me && !carried ? me->leading : kNoObject;
        const auto* companion = persons_.find(led);
        const bool escort = companion && !companion->rescue_dog;
        if (v->passengers.size() >= v->max_passengers ||
            ((carried || escort) && v->transports.size() >= v->max_transports)) {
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
        } else if (escort) {
            put_in_transport(*v, led);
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
        if (const auto* patient = world_.mover(a.other);
            patient && distance_xy(world_.position(m.slot), world_.position(patient->slot)) <= detail::kPersonReach) {
            constexpr std::uint32_t hidden = 1u << 13;
            if (object_flags(a.other) & hidden) object_flags_[a.other] = object_flags(a.other) & ~hidden;
        }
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

} // namespace oe::sim
