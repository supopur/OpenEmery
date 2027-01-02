// Police and carrying orders (Action::Type::Order, docs/sim.md "Police orders"). Estimated
// distances and times are marked in the documentation.
#include "oe/model/vehicle_type.hpp"
#include "oe/sim/pull.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"
#include "movement_rules.hpp"
#include "walk_vehicle.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace oe::sim {

namespace {

constexpr float kFollowReach = 150;    // a follower counts as there from this far (bodies keep apart)
constexpr float kFollowReplan = 200;   // the followed one moved this far: plan again
constexpr float kHaltHold = 0.5f;      // seconds a unit stays held; renewed every tick
constexpr float kTalkReach = 100;      // horizontal edge gap to the negotiation target
constexpr float kMegaphoneReach = 225; // open houses
constexpr float kAskReach = 50;
constexpr float kAskSeconds = 2.5f;        // upper bound while the talk animation runs
constexpr float kScoutReach = 750;
constexpr float kOpenLaptop = 1.5f;
constexpr float kScan = 3.5f;          // from laptop deployment, including opening
constexpr float kAreaEffect = 3;    // lifetime of the stock scan effect
constexpr float kRepairRate = 50;      // energy per simulation second
constexpr float kRepairReach = 100;    // gap between the worker and vehicle footprints
constexpr float kEvacuateRadius = 800; // evacuating without a house: people this close to the unit
constexpr float kHoistReach = 600;     // a flying unit takes one person aboard from this far
using detail::kPickUpReach;
constexpr float kDropGap = 80;         // objects are put down this far in front
constexpr float kPullGap = 60;         // a dragged object trails this far behind the person's edge (**likely**)
constexpr float kFlatbedLift = 60;     // a vehicle on a flatbed or trailer sits this high above it (**likely**)
constexpr float kCraneLift = 220;      // hook travel height relative to the crane
constexpr float kDefaultHalfLength = 250; // objects without a bounding radius: used for spacing loads and waggons
constexpr float kJumpSpeed = 400;       // units per second across the ground
constexpr float kJumpShortest = 0.5f;   // seconds in the air at least, so a hop is seen
constexpr float kJumpLongest = 2.0f;    // and at most, however far the script aims
constexpr float kJumpHeight = 80;       // top of the arc above the straight line

bool civilian(const PersonSystem& persons, ObjectId id) {
    const PersonState* p = persons.find(id);
    return p && p->role == PersonRole::Civilian && !p->injured && !p->dead && !p->carried_by;
}

// Keep tracking the target's centre for replanning, but walk up to the body of a vehicle.
Vec3 interaction_spot(const Simulation& sim, const Mover* target, Vec3 centre, Vec3 from,
                      float gap = detail::kWalkCorner) {
    return target && target->ground_vehicle() ? sim.approach_point(target->id, from, gap) : centre;
}

} // namespace

bool Simulation::start_order(Mover& m, Action& a) {
    const auto kind = static_cast<OrderKind>(a.mode);
    const bool inside = m.vehicle || m.house;
    switch (kind) {
    case OrderKind::TurnToActor: // converted to Action::Type::TurnTo on submission
        return false;
    case OrderKind::Halt:
    case OrderKind::Redirect:
    case OrderKind::SendPeople:
        if (inside || m.vehicle_like()) return false;
        // These orders replace the walk and signal from a standstill, even mid-stride.
        m.speed = 0;
        if (kind == OrderKind::Halt) a.path = animation_index(a.agent == 1 ? "stopvehicle" : "stopperson");
        if (kind == OrderKind::Redirect) a.path = animation_index("sendvehicle");
        if (kind == OrderKind::SendPeople) a.path = animation_index("sendperson");
        ++m.anim_serial;
        return true;
    case OrderKind::RedirectCar: {
        if (!m.ground_vehicle() || inside) return false;
        m.halted_time = 0;
        m.stopped_by_roadblock = false;
        m.redirect_retry = 0;
        return true;
    }
    case OrderKind::Repair:
        if (inside || !persons_.find(m.id)) return false;
        if (const auto lamp = freeplay_.failed_traffic_lights.find(a.other);
            lamp != freeplay_.failed_traffic_lights.end()) {
            a.rounds = lamp->second;
        }
        // A vehicle has a single repair in progress. Multiple workers cannot multiply its gain.
        for (const Mover& other : world_.movers()) {
            if (other.id == m.id || other.actions.empty()) continue;
            const auto& job = other.actions.front();
            if (job.type == Action::Type::Order && job.mode == a.mode && job.other == a.other && job.phase)
                return false;
        }
        return true;
    case OrderKind::ScoutHouse:
    case OrderKind::Negotiate:
    case OrderKind::AskPerson:
        return !m.vehicle && persons_.find(m.id) && m.id != a.other;
    case OrderKind::Evacuate:
        return m.vehicle_like() && !m.vehicle && m.max_transports > 0;
    case OrderKind::EvacuatePerson:
        return m.vehicle_like() && !m.vehicle && m.max_transports > 0 && persons_.find(a.other);
    case OrderKind::Tag:
        return true;
    case OrderKind::Jump: {
        const auto* p = persons_.find(m.id);
        if (inside || !p || p->injured || p->carried_by) return false;
        const Vec3 from = world_.position(m.slot);
        if (water_at(a.target)) {
            a.target.z = water_height(a.target.x, a.target.y).value_or(ground_height(a.target.x, a.target.y));
            if (auto free = free_stand_spot(m, a.target)) a.target = *free;
        }
        a.timer = 0;
        a.value = std::clamp(distance_xy(from, a.target) / kJumpSpeed, kJumpShortest, kJumpLongest);
        a.power = from.z;
        m.speed = 0;
        return true;
    }
    case OrderKind::Use: {
        const std::uint32_t ts = world_.slot(a.other);
        if (m.vehicle || m.vehicle_like() || ts == World::kNoSlot || a.other == m.id) {
            return false;
        }
        a.target = world_.position(ts);
        // TARGET_USE can take the engineer indoors to reach a switch (the oil rig in Mission 12).
        if (m.house && !in_building(m.house, a.target, false)) return false;
        if (const auto* crossing = failed_crossing(a.other)) {
            a.timer = 10;
            a.rounds = crossing->event;
        } else if (const auto lamp = freeplay_.failed_traffic_lights.find(a.other);
                   lamp != freeplay_.failed_traffic_lights.end()) {
            a.rounds = lamp->second;
            a.timer = 10;
        } else if (const auto& fault = freeplay_.electrical; fault && !fault->repaired && fault->box == a.other) {
            a.timer = 4;
            a.rounds = fault->event;
        }
        if (a.rounds && m.equipment != model::kEquipThwCase) return false;
        a.value = kPickUpReach + world_.radius_xy(ts);
        const Vec3 from = world_.position(m.slot);
        return distance_xy(from, a.target) <= a.value ||
               plan_walk(m, from, interaction_spot(*this, world_.mover(a.other), a.target, from));
    }
    case OrderKind::Follow: {
        const std::uint32_t ts = world_.slot(a.other);
        if (inside || m.vehicle_like() || ts == World::kNoSlot || a.other == m.id) {
            return false;
        }
        a.target = world_.position(ts);
        // The theft needs actual contact. Ordinary followers leave more room.
        if (!freeplay_.pickpocket || freeplay_.pickpocket->action != a.serial)
            a.value = std::max(a.value, kFollowReach);
        const Vec3 from = world_.position(m.slot);
        const Mover* target = world_.mover(a.other);
        return distance_xy(from, interaction_spot(*this, target, a.target, from, 0)) <= a.value ||
               plan_move(m, interaction_spot(*this, target, a.target, from));
    }
    case OrderKind::PickUp: {
        const std::uint32_t ts = world_.slot(a.other);
        return !inside && ts != World::kNoSlot && a.other != m.id && !(world_.flags(ts) & kHidden) &&
               m.carried_objects.empty();
    }
    case OrderKind::Drop:
        return !m.carried_objects.empty();
    case OrderKind::Pull: {
        const std::uint32_t ts = world_.slot(a.other);
        // Open houses can contain pullable furniture, such as the seat
        // trapping a casualty in the wrecked aircraft in Mission 11.
        return persons_.find(m.id) && !m.vehicle && !m.pulling && !m.linked && ts != World::kNoSlot &&
               a.other != m.id && !(world_.flags(ts) & kHidden);
    }
    case OrderKind::StopPull:
        return static_cast<bool>(m.pulling);
    case OrderKind::LoadUp:
    case OrderKind::LiftWithCrane: {
        if (kind == OrderKind::LiftWithCrane) {
            if (auto marked = world_.water_air(a.other).marked_object) a.other = marked;
            if (!crane_can_take(m.id, a.other)) return false;
        }
        const std::uint32_t ts = world_.slot(a.other);
        return m.vehicle_like() && !inside && ts != World::kNoSlot && a.other != m.id &&
               !(world_.flags(ts) & kHidden);
    }
    case OrderKind::Unload:
    case OrderKind::DropWithCrane:
        if (kind == OrderKind::DropWithCrane && !crane_can_drop(m.id, a.target))
            return false;
        if (!m.vehicle_like() || m.carried_objects.empty()) return false;
        a.other = m.carried_objects.front(); // still needed after detach_load for OnPostAction
        return true;
    case OrderKind::PutInBase:
        return true;
    }
    return false;
}

bool Simulation::recovery_crane(ObjectId id) const {
    if (vehicle_type(id) == model::vehicle_type::kBkf) return true;
    const auto slot = world_.slot(id);
    if (slot == World::kNoSlot || world_.kind(slot) != ObjectKind::Vehicle) return false;
    const auto it = setup_.compat.lists.find("crane_prototypes");
    return it != setup_.compat.lists.end() && std::ranges::any_of(it->second, [&](const auto& path) {
        return same_command_name(world_.prototype(slot), path);
    });
}

bool Simulation::crane_can_take(ObjectId crane, ObjectId load) const {
    const auto* carrier = world_.mover(crane);
    const auto slot = world_.slot(load);
    if (!carrier || !recovery_crane(crane) || !carrier->carried_objects.empty() ||
        slot == World::kNoSlot || crane == load || (world_.flags(slot) & (kHidden | kUnplaced)) ||
        world_.ladder(crane).busy || fire_.destroyed(crane)) return false;
    const auto* cargo = world_.mover(load);
    const auto at = world_.position(carrier->slot), target = world_.position(slot);
    constexpr float max_pickup_rise = 350;
    return !(cargo && cargo->loaded_on) && target.z <= at.z + max_pickup_rise &&
           distance_xy(at, target) <= kCraneReach;
}

bool Simulation::crane_can_drop(ObjectId crane, Vec3 point) const {
    const auto* carrier = world_.mover(crane);
    return carrier && recovery_crane(crane) && !carrier->carried_objects.empty() &&
           !world_.ladder(crane).busy && !fire_.destroyed(crane) && std::isfinite(point.z) &&
           distance_xy(world_.position(carrier->slot), point) <= kCraneReach &&
           crane_spot_free(carrier->carried_objects.front(), point);
}

bool Simulation::is_transporter(ObjectId id) const {
    const auto role = vehicle_type(id);
    return role == model::vehicle_type::kThwTrailer || role == model::vehicle_type::kBoatTrailer;
}

// Puts `load` on `carrier` (one load at a time, **likely**): it rides above it and cannot act.
bool Simulation::attach_load(Mover& carrier, ObjectId load) {
    const std::uint32_t ls = world_.slot(load);
    if (ls == World::kNoSlot || load == carrier.id || !carrier.carried_objects.empty() ||
        (world_.flags(ls) & kHidden)) {
        return false;
    }
    Mover* lm = world_.mover(load);
    if (lm && lm->loaded_on) {
        return false;
    }
    if (lm && vehicle_type(carrier.id) == model::vehicle_type::kBoatTrailer) {
        if (!lm->passengers.empty() || !lm->transports.empty() || lm->stretcher_patient ||
            !lm->carried_objects.empty()) return false;
        world_.set_flags(ls, (world_.flags(ls) | kNotSelectable) & ~kCommandable);
        deselect_all(ls);
    }
    if (const auto marker = world_.water_air(load).dive_marker; marker && world_.exists(marker))
        doomed_.push_back(marker);
    carrier.carried_objects.push_back(load);
    if (lm) {
        lm->loaded_on = carrier.id;
        lm->speed = 0;
        if (lm->pulling) {
            lm->pulling = kNoObject;
        }
    }
    return true;
}

void Simulation::detach_load(Mover& carrier, ObjectId load, Vec3 spot) {
    carrier.carried_objects.erase(std::remove(carrier.carried_objects.begin(), carrier.carried_objects.end(), load),
                                  carrier.carried_objects.end());
    const std::uint32_t ls = world_.slot(load);
    if (ls == World::kNoSlot) {
        return;
    }
    // A launch supplies the boat's waterline. The ground below is the riverbed.
    if (vehicle_type(carrier.id) != model::vehicle_type::kBoatTrailer)
        spot.z = ground_height_near({spot.x, spot.y, world_.position(carrier.slot).z});
    world_.set_position(ls, spot);
    float heading = carrier.heading;
    if (const CraneState* boom = crane(carrier.id); boom && boom->load == load) {
        heading = wrap_angle(carrier.heading + boom->pose.turn + boom->load_heading); // as it hung
        world_.set_rotation(ls, rotation_z(heading));
    } else {
        world_.set_rotation(ls, world_.rotation(carrier.slot));
    }
    move_walk_obstacle(load);
    fire_.relocate(world_, load);
    if (Mover* lm = world_.mover(load)) {
        lm->loaded_on = kNoObject;
        lm->heading = heading;
        // **likely**: a vehicle that was put on a flatbed was made unusable by the script; it
        // is usable again when it rolls off.
        if (lm->vehicle_like() && is_transporter(carrier.id)) {
            auto flags = world_.flags(ls) | kCommandable;
            if (vehicle_type(carrier.id) == model::vehicle_type::kBoatTrailer) flags &= ~kNotSelectable;
            world_.set_flags(ls, flags);
        }
    }
}

void Simulation::couple_waggon(const cmd::SetTrainWaggon& c) {
    Mover* train = world_.mover(c.train);
    const std::uint32_t ws = world_.slot(c.waggon);
    if (!train || ws == World::kNoSlot || c.train == c.waggon) {
        return;
    }
    auto& list = train->waggons;
    const auto it = std::find(list.begin(), list.end(), c.waggon);
    if (!c.on) {
        if (it != list.end()) {
            list.erase(it);
        }
        return;
    }
    if (it != list.end() || (world_.flags(ws) & kHidden)) {
        return;
    }
    for (const Mover& o : world_.movers()) { // a waggon belongs to one train
        if (std::find(o.waggons.begin(), o.waggons.end(), c.waggon) != o.waggons.end()) {
            return;
        }
    }
    list.push_back(c.waggon);
}

// Everything that follows something else: dragged objects trail their person, loads sit on
// their vehicle, waggons line up behind their train.
void Simulation::follow_tow() {
    std::vector<std::pair<ObjectId, ObjectId>> moving_scenery; // object and optional carrier
    std::vector<ObjectId> dragged; // moved this tick
    for (Mover& m : world_.movers()) {
        if (!m.pulling && m.waggons.empty() && m.carried_objects.empty()) {
            continue;
        }
        const Vec3 at = world_.position(m.slot);
        const Vec3 dir{std::cos(m.heading), std::sin(m.heading), 0};
        if (m.pulling) {
            const std::uint32_t ts = world_.slot(m.pulling);
            const PersonState* p = persons_.find(m.id);
            if (ts == World::kNoSlot || m.vehicle || (p && (p->injured || p->dead || p->carried_by || p->led_by))) {
                m.pulling = kNoObject; // gone, or the person can no longer drag
            } else {
                const float gap = std::max(world_.radius_xy(ts), 0.0f) + kPullGap;
                Vec3 spot = at - dir * gap;
                spot.z = m.house ? world_.position(ts).z : ground_height_near({spot.x, spot.y, at.z});
                const auto rotation = rotation_z(m.heading);
                if (world_.position(ts) != spot || world_.rotation(ts) != rotation) {
                    world_.set_position(ts, spot);
                    world_.set_rotation(ts, rotation);
                    dragged.push_back(m.pulling);
                    fire_.relocate(world_, m.pulling);
                }
                if (Mover* t = world_.mover(m.pulling)) {
                    t->heading = m.heading;
                    t->speed = 0;
                    t->actions.clear();
                    t->route.clear();
                    t->next = 0;
                } else {
                    moving_scenery.emplace_back(m.pulling, kNoObject);
                }
            }
        }
        if (!m.waggons.empty()) {
            float dist = 0;
            float previous = world_.radius_xy(m.slot) > 0 ? world_.radius_xy(m.slot) : kDefaultHalfLength;
            for (auto it = m.waggons.begin(); it != m.waggons.end();) {
                const std::uint32_t ws = world_.slot(*it);
                if (ws == World::kNoSlot) {
                    it = m.waggons.erase(it);
                    continue;
                }
                const float r = world_.radius_xy(ws) > 0 ? world_.radius_xy(ws) : kDefaultHalfLength;
                dist += previous + r;
                previous = r;
                world_.set_position(ws, at - dir * dist);
                world_.set_rotation(ws, rotation_z(m.heading));
                if (Mover* w = world_.mover(*it)) {
                    w->heading = m.heading;
                    w->speed = 0;
                }
                ++it;
            }
        }
        if (m.vehicle_like() && !m.carried_objects.empty()) {
            const float lift = recovery_crane(m.id) ? kCraneLift : kFlatbedLift;
            const auto hanging = crane_load_pose(m); // on the hook of a crane with a boom
            for (auto it = m.carried_objects.begin(); it != m.carried_objects.end();) {
                const std::uint32_t ls = world_.slot(*it);
                if (ls == World::kNoSlot) {
                    it = m.carried_objects.erase(it);
                    continue;
                }
                const Vec3 spot = hanging ? hanging->first : at + Vec3{0, 0, lift};
                const auto rotation = hanging ? hanging->second : world_.rotation(m.slot);
                if (world_.position(ls) != spot || world_.rotation(ls) != rotation) {
                    world_.set_position(ls, spot);
                    world_.set_rotation(ls, rotation);
                    if (walk_obstacles_.contains(it->value)) dragged.push_back(*it);
                    fire_.relocate(world_, *it);
                }
                if (Mover* l = world_.mover(*it)) {
                    l->heading = hanging ? heading_of(rotation) : m.heading;
                } else {
                    moving_scenery.emplace_back(*it, m.id);
                }
                ++it;
            }
        }
    }
    refresh_dragged_obstacles(dragged);
    // Include dragged and lifted scenery in snapshots from the first successful grab.
    // Inserting into the sorted mover list invalidates references in the loop above.
    for (const auto& [id, carrier] : moving_scenery) {
        auto& mover = world_.ensure_mover(id, default_params(world_.kind(world_.slot(id))));
        mover.loaded_on = carrier;
    }
}

// Rebuilding walk mesh tiles is far too slow to do every tick: a dragged object's obstacle
// follows in steps, and catches up once the object rests or is let go.
void Simulation::refresh_dragged_obstacles(const std::vector<ObjectId>& dragged) {
    constexpr float kDistance = 64, kAngle = 0.35f;
    for (const ObjectId id : dragged) {
        const auto it = walk_obstacles_.find(id.value);
        const std::uint32_t slot = world_.slot(id);
        if (it == walk_obstacles_.end() || slot == World::kNoSlot) continue;
        const Mat3& r = world_.rotation(slot);
        if (distance_xy(it->second.position, world_.position(slot)) > kDistance ||
            std::abs(wrap_angle(std::atan2(r.m[1][0], r.m[0][0]) - it->second.heading)) > kAngle) {
            move_walk_obstacle(id);
        }
        if (std::ranges::find(stale_obstacles_, id) == stale_obstacles_.end()) stale_obstacles_.push_back(id);
    }
    std::erase_if(stale_obstacles_, [&](ObjectId id) {
        if (std::ranges::find(dragged, id) != dragged.end()) return false;
        const auto it = walk_obstacles_.find(id.value);
        const std::uint32_t slot = world_.slot(id);
        if (it != walk_obstacles_.end() && slot != World::kNoSlot &&
            it->second.position != world_.position(slot)) {
            move_walk_obstacle(id);
        }
        return true;
    });
}

void Simulation::order_step(Mover& m, Action& a) {
    const auto kind = static_cast<OrderKind>(a.mode);
    const Vec3 pos = world_.position(m.slot);
    switch (kind) {
    case OrderKind::TurnToActor: // converted to Action::Type::TurnTo on submission
        finish_action(m, false);
        break;
    case OrderKind::Halt:
        // Vehicles obey the officer before movement (traffic_control.cpp).
        if (a.agent != 1) {
            for (Mover& o : world_.movers()) {
                if (!o.vehicle_like() && o.id != m.id && !o.vehicle && !(world_.flags(o.slot) & kHidden) &&
                    distance_xy(world_.position(o.slot), pos) <= a.value) {
                    const auto* p = persons_.find(o.id);
                    if (!p || p->dead || p->injured || p->carried_by) continue;
                    // Mission 9 reacts to an attempted halt even when the looter refuses.
                    if (p->role != PersonRole::Civilian && p->role != PersonRole::Gangster) continue;
                    if (accepts_signal(m, o.id, MissionCall::Kind::Halt) && p->role == PersonRole::Civilian)
                        o.halted_time = kHaltHold;
                }
            }
        }
        break;
    case OrderKind::Redirect:
        break;
    case OrderKind::RedirectCar:
        if (!a.phase) {
            if (m.redirect_retry > 0) break;
            if (!redirect_vehicle(m, TrafficControl::Closed, nullptr)) {
                m.speed = 0;
                m.redirect_retry = 0.75f;
                break;
            }
            a.phase = 1;
        }
        if (drive(m)) {
            finish_action(m, true);
        }
        break;
    case OrderKind::Repair: {
        const auto slot = world_.slot(a.other);
        const auto lamp = freeplay_.failed_traffic_lights.find(a.other);
        const bool traffic_light = lamp != freeplay_.failed_traffic_lights.end() && lamp->second == a.rounds;
        if (slot == World::kNoSlot || (world_.flags(slot) & (kHidden | kUnplaced)) ||
            fire_.destroyed(a.other) || fire_.exploded(a.other) ||
            (!traffic_light && (world_.kind(slot) != ObjectKind::Vehicle || fire_.energy(a.other) <= 0))) {
            finish_action(m, false);
            break;
        }
        m.speed = 0;
        const auto play = [&](std::uint8_t phase, const char* clip, float length) {
            a.phase = phase;
            a.path = animation_index(clip);
            ++m.anim_serial;
            a.timer = length;
        };
        if ((m.equipment && m.equipment != model::kEquipThwCase) || hose_of(m.id) ||
            (traffic_light && m.equipment != model::kEquipThwCase) ||
            distance_xy(pos, world_.position(slot)) >
                world_.radius_xy(m.slot) + world_.radius_xy(slot) + kRepairReach) {
            finish_action(m, false);
            break;
        }
        if (a.phase == 0) {
            play(1, "putobj", setup_.person_actions.put_toolbag);
        } else if (a.phase == 3) {
            if (traffic_light || fire_.energy(a.other) >= fire_.max_energy(a.other)) {
                play(4, "putobj", setup_.person_actions.put_toolbag);
            }
        } else {
            a.timer -= dt_;
            if (a.timer <= 0.00001f) {
                if (a.phase == 1) {
                    play(2, "putobj_b", setup_.person_actions.lift_toolbag);
                } else if (a.phase == 2) {
                    play(3, "useobjmidloop", 0);
                } else if (a.phase == 4) {
                    play(5, "putobj_b", setup_.person_actions.lift_toolbag);
                } else {
                    if (!traffic_light) {
                        fire_.set_value(world_, a.other, {}, FireValue::Smoking, 0, fire_events_);
                    }
                    finish_action(m, true);
                    break;
                }
            }
        }
        if (!traffic_light && fire_.energy(a.other) < fire_.max_energy(a.other)) {
            const float energy = std::min(fire_.max_energy(a.other), fire_.energy(a.other) + kRepairRate * dt_);
            fire_.set_value(world_, a.other, {}, FireValue::Energy, energy, fire_events_);
        }
        break;
    }
    case OrderKind::ScoutHouse: {
        // House scans keep checking reach. An area scan has no target to hold open.
        if (a.other) {
            const auto slot = world_.slot(a.other);
            if (slot == World::kNoSlot || world_.kind(slot) != ObjectKind::OpenHouse ||
                distance_xy(pos, world_.position(slot)) >
                    world_.radius_xy(m.slot) + world_.radius_xy(slot) + kScoutReach) {
                finish_action(m, false);
                break;
            }
        }
        m.speed = 0;
        if (!a.phase) {
            a.phase = 1;
            a.path = animation_index("scout_sitdown");
            ++m.anim_serial;
            a.timer = 0;
        } else {
            a.timer += dt_;
            if (a.phase == 1 && a.timer >= setup_.person_actions.scout_sit) {
                a.phase = 2;
                a.timer = 0;
            } else if (a.phase == 2 && a.timer > kOpenLaptop) {
                a.phase = 3;
                a.path = animation_index("scout_work");
                if (setup_.scout_laptop_seconds > 0) {
                    apply(CommandMessage{kSystemPlayer, cmd::PlaySound{setup_.scout_laptop, pos, true, false,
                                                                     setup_.scout_laptop_seconds, {}}});
                }
                ++m.anim_serial;
            } else if (a.phase == 3 && a.timer > kScan) {
                a.phase = a.other ? 4 : kScoutAreaPhase;
                a.timer = 0;
            } else if ((a.phase == kScoutAreaPhase || (a.phase == 4 && m.actions.size() > 1)) &&
                       a.timer >= kAreaEffect) {
                a.phase = 6;
                a.timer = 0;
                a.path = animation_index("scout_standup");
                ++m.anim_serial;
            } else if (a.phase == 6 && a.timer >= setup_.person_actions.scout_stand) {
                finish_action(m, true);
            }
        }
        break;
    }
    case OrderKind::Negotiate:
    case OrderKind::AskPerson: {
        const auto slot = world_.slot(a.other);
        if (slot == World::kNoSlot) {
            finish_action(m, false);
            break;
        }
        const bool ask = kind == OrderKind::AskPerson;
        const bool person = world_.kind(slot) == ObjectKind::Person;
        const float reach = ask ? kAskReach : person ? kTalkReach : kMegaphoneReach;
        if ((!person && world_.kind(slot) != ObjectKind::OpenHouse) ||
            (!a.phase && distance_xy(pos, world_.position(slot)) >
                world_.radius_xy(m.slot) + world_.radius_xy(slot) + reach)) {
            finish_action(m, false);
            break;
        }
        if (!a.phase) {
            if (ask) {
                const auto* witness = persons_.find(a.other);
                if (!witness || !witness->can_be_asked || witness->role == PersonRole::Gangster) {
                    finish_action(m, false);
                    break;
                }
                if (world_.owner(slot) == kNoPlayer) {
                    apply(CommandMessage{kSystemPlayer, cmd::TurnTo{a.other, pos, ActionInsert::Insert}});
                    apply(CommandMessage{kSystemPlayer, cmd::Wait{a.other, 5, ActionInsert::InsertAfterFirst}});
                }
                a.timer = kAskSeconds;
                show_reply(*witness, m.id);
                if (m.equipment == model::kEquipMegaphone)
                    apply(CommandMessage{kSystemPlayer, cmd::SetEquipment{m.id, 0}});
            } else {
                if ((m.equipment && m.equipment != model::kEquipMegaphone) || hose_of(m.id)) {
                    finish_action(m, false);
                    break;
                }
                const std::uint32_t item = person ? 0u : model::kEquipMegaphone;
                apply(CommandMessage{kSystemPlayer, cmd::SetEquipment{m.id, item}});
                a.timer = person ? 3.0f : 5.0f;
            }
            a.phase = 1;
            m.speed = 0;
        }
        if (ask) {
            if ((a.timer -= dt_) < -0.00001f) finish_action(m, true);
        } else {
            a.timer -= dt_;
            if (a.timer <= 0.00001f) finish_action(m, true);
        }
        break;
    }
    case OrderKind::SendPeople: {
        std::vector<ObjectId> people;
        for (const Mover& o : world_.movers()) {
            if (!o.vehicle_like() && !o.vehicle && !o.house && o.id != m.id && civilian(persons_, o.id) &&
                distance_xy(world_.position(o.slot), a.target) <= a.value) {
                people.push_back(o.id);
            }
        }
        for (const ObjectId id : people) {
            Action flee;
            flee.type = Action::Type::Flee;
            flee.target = a.target;
            flee.value = a.value;
            push_action(id, flee, ActionInsert::NewList);
        }
        finish_action(m, true);
        break;
    }
    case OrderKind::Evacuate:
    case OrderKind::EvacuatePerson: {
        std::vector<ObjectId> people;
        if (kind == OrderKind::EvacuatePerson) {
            const Mover* t = world_.mover(a.other);
            if (t && !t->vehicle && persons_.find(a.other) &&
                distance_xy(world_.position(t->slot), pos) <= kHoistReach) {
                people.push_back(a.other);
            }
        } else {
            for (const Mover& o : world_.movers()) {
                if (o.vehicle_like() || o.vehicle || o.id == m.id) {
                    continue;
                }
                const PersonState* p = persons_.find(o.id);
                if (!p || p->role == PersonRole::Squad || p->role == PersonRole::Animal || p->dead) {
                    continue;
                }
                const bool wanted = a.other ? o.house == a.other
                                            : !o.house && distance_xy(world_.position(o.slot), pos) <= kEvacuateRadius;
                if (wanted) {
                    people.push_back(o.id);
                }
            }
        }
        bool all = !people.empty();
        for (const ObjectId id : people) {
            if (m.transports.size() >= m.max_transports) {
                all = false;
                break;
            }
            put_in_transport(m, id);
        }
        finish_action(m, all);
        break;
    }
    case OrderKind::Follow: {
        const std::uint32_t ts = world_.slot(a.other);
        const Mover* t = world_.mover(a.other);
        if (ts == World::kNoSlot || (world_.flags(ts) & kHidden) || (t && (t->vehicle || t->house))) {
            m.route.clear();
            m.next = 0;
            finish_action(m, false);
            break;
        }
        const Vec3 there = world_.position(ts);
        // A long vehicle's centre can be out of reach even at its bumper.
        const Vec3 nearest = interaction_spot(*this, t, there, pos, 0);
        if (distance_xy(pos, nearest) <= a.value) {
            m.route.clear();
            m.next = 0;
            finish_action(m, true);
            break;
        }
        const bool catching_up = freeplay_.pickpocket && freeplay_.pickpocket->action == a.serial;
        const float pace = catching_up || distance_xy(pos, there) > 600 ? 1.6f
                           : distance_xy(pos, there) > 300             ? 1.3f
                                                                      : 1.f;
        const bool walked = m.next >= m.route.size() || walk(m, pace);
        if (walked || distance_xy(there, a.target) > kFollowReplan) {
            a.target = there;
            if (!plan_move(m, interaction_spot(*this, t, there, world_.position(m.slot)))) {
                finish_action(m, false);
            }
        }
        break;
    }
    case OrderKind::Use: {
        const std::uint32_t ts = world_.slot(a.other);
        if (ts == World::kNoSlot || (a.rounds && m.equipment != model::kEquipThwCase)) {
            finish_action(m, false);
            break;
        }
        if (distance_xy(pos, world_.position(ts)) <= a.value || m.next >= m.route.size() || walk(m, 1)) {
            // Where the walk grid ends short of the object (a switch on a wall) it is used from there.
            if (a.phase == 0 && a.timer > 0 && m.equipment == model::kEquipThwCase) {
                a.phase = 1;
                a.path = animation_index("useobjmidloop");
                ++m.anim_serial;
            }
            m.route.clear();
            m.next = 0;
            m.speed = 0;
            a.timer -= dt_;
            if (a.timer <= 0) finish_action(m, true);
        }
        break;
    }
    case OrderKind::Jump: {
        const float remaining = a.value - a.timer;
        a.timer += dt_;
        if (a.timer < a.value) {
            Vec3 at = pos + (a.target - pos) * (dt_ / remaining);
            const float t = a.timer / a.value;
            at.z = std::lerp(a.power, a.target.z, t) + 4.0f * kJumpHeight * t * (1.0f - t);
            world_.set_position(m.slot, at);
            break;
        }
        if (water_at(a.target)) {
            if (const auto surface = water_height(a.target.x, a.target.y)) a.target.z = *surface;
        }
        world_.set_position(m.slot, a.target);
        if (auto* p = persons_.find(m.id)) {
            p->fleeing = p->resorting = false;
            if (inside_water(m.id) && setup_.splash_seconds > 0) {
                apply(CommandMessage{kSystemPlayer, cmd::PlaySound{setup_.splash_sound, a.target, true, false,
                                                                  setup_.splash_seconds, {}}});
            }
            if (p->role == PersonRole::Civilian && !world_.find_command(m.slot, "Dive") && inside_water(m.id)) {
                p->role = PersonRole::Drowning;
                persons_.injure(m.id, InjuryReason::Drown, person_events_);
            }
        }
        finish_action(m, true);
        break;
    }
    case OrderKind::Tag:
        events_.push_back(event::ActionTag{m.id, a.command});
        finish_action(m, true);
        break;
    case OrderKind::PickUp: {
        if (a.phase == 3) { // the cushion is already in hand while the firefighter stands up
            a.timer -= dt_;
            if (a.timer <= 0.00001f) finish_action(m, true);
            break;
        }
        const auto pad = std::ranges::find(jumppads_, a.other, &JumpPad::object);
        if (pad != jumppads_.end()) {
            pickup_jumppad(m, a, *pad);
            break;
        }
        if (a.phase != 0) { // the cushion changed prototype during packing
            finish_action(m, false);
            break;
        }
        const std::uint32_t ts = world_.slot(a.other);
        if (ts == World::kNoSlot || distance_xy(world_.position(ts), pos) > kPickUpReach) {
            finish_action(m, false);
            break;
        }
        const bool rescuing = vehicle_type(m.id) == model::vehicle_type::kRescueBoat;
        if (PersonState* p = persons_.find(a.other); p && rescuing) {
            const Mover* target = world_.mover(a.other);
            if (!target || target->vehicle || p->carried_by || (world_.flags(ts) & kHidden) ||
                m.transports.size() >= m.max_transports) {
                finish_action(m, false);
                break;
            }
            rescue_from_water(*p);
            put_in_transport(m, a.other);
            finish_action(m, true);
            break;
        }
        if (is_roadblock(a.other)) {
            if (world_.kind(m.slot) != ObjectKind::Person || m.equipment || hose_of(m.id)) {
                finish_action(m, false);
                break;
            }
            std::erase(roadblocks_, a.other);
            remove_object(a.other);
            m.equipment = model::kEquipRoadblock;
            finish_action(m, true);
            break;
        }
        if (Mover* t = world_.mover(a.other)) {
            t->actions.clear();
            t->route.clear();
            t->next = 0;
            t->speed = 0;
        }
        world_.set_flags(ts, world_.flags(ts) | kHidden);
        set_in_pathfinder(a.other, false);
        m.carried_objects.push_back(a.other);
        finish_action(m, true);
        break;
    }
    case OrderKind::Drop: {
        const Vec3 dir{std::cos(m.heading), std::sin(m.heading), 0};
        Vec3 spot = pos + dir * kDropGap;
        for (const ObjectId id : m.carried_objects) {
            if (const std::uint32_t os = world_.slot(id); os != World::kNoSlot) {
                spot.z = ground_height_near({spot.x, spot.y, pos.z});
                world_.set_position(os, spot);
                world_.set_flags(os, world_.flags(os) & ~kHidden);
                set_in_pathfinder(id, true);
            }
        }
        m.carried_objects.clear();
        finish_action(m, true);
        break;
    }
    case OrderKind::Pull: {
        if (!within_pull_reach(world_, a.other, pos)) {
            finish_action(m, false);
            break;
        }
        m.pulling = a.other;
        finish_action(m, true);
        break;
    }
    case OrderKind::StopPull:
        m.pulling = kNoObject;
        finish_action(m, true);
        break;
    case OrderKind::LoadUp:
    case OrderKind::LiftWithCrane: {
        // A vehicle that is not a transporter put on one (a dozer on its trailer, a boat's trailer
        // loads the boat) is the load; otherwise the caller takes the target.
        if (kind == OrderKind::LiftWithCrane && a.phase > 1) { // the boom is at work
            if (const auto rig = crane_rig(m.id)) {
                crane_lift_step(m, a, *rig);
            } else {
                finish_action(m, false);
            }
            break;
        }
        const bool caller_is_load = kind == OrderKind::LoadUp && m.vehicle_like() && is_transporter(a.other) &&
                                    !is_transporter(m.id);
        Mover* carrier = caller_is_load ? world_.mover(a.other) : &m;
        const ObjectId load = caller_is_load ? m.id : a.other;
        const std::uint32_t ls = world_.slot(load);
        if (!carrier || ls == World::kNoSlot ||
            (kind == OrderKind::LiftWithCrane && !crane_can_take(m.id, load)) ||
            (freeplay_.breakdowns.contains(load) && fire_.is_burning(load)) ||
            (kind == OrderKind::LoadUp && world_.mover(load) && world_.mover(load)->enclosed_person) ||
            distance_xy(world_.position(carrier->slot), world_.position(ls)) > kCraneReach) {
            finish_action(m, false);
            break;
        }
        // The first lift deploys the outriggers. Resume the lift through the
        // normal queue so a moved or removed target is checked again.
        if (kind == OrderKind::LiftWithCrane && !world_.ladder(m.id).installed) {
            const Mover* cargo = world_.mover(load);
            if (a.phase || !m.carried_objects.empty() || (cargo && cargo->loaded_on)) {
                finish_action(m, false);
                break;
            }
            a.phase = 1;
            cmd::PushLadder install{m.id, LadderOp::Install, m.id, {}};
            install.insert = ActionInsert::Insert;
            apply(CommandMessage{kSystemPlayer, install});
            break;
        }
        if (kind == OrderKind::LiftWithCrane) {
            if (const auto rig = crane_rig(m.id)) {
                crane_lift_step(m, a, *rig);
                break;
            }
        }
        if (!attach_load(*carrier, load)) {
            finish_action(m, false);
            break;
        }
        finish_action(m, true);
        break;
    }
    case OrderKind::Unload:
    case OrderKind::DropWithCrane: {
        const bool at_point = kind == OrderKind::DropWithCrane;
        const bool launch = kind == OrderKind::Unload && (a.path & 1u);
        if (launch) {
            const auto* stage = stage_at(true, a.target, false);
            if (vehicle_type(m.id) != model::vehicle_type::kBoatTrailer || !stage ||
                m.carried_objects.size() != 1 || vehicle_type(m.carried_objects.front()) != model::vehicle_type::kRescueBoat ||
                landing_point(*stage, 0.7f) != a.target) {
                finish_action(m, false);
                break;
            }
            const auto delta = pos - stage->centre;
            const auto facing = std::cos(m.heading) * stage->direction.x + std::sin(m.heading) * stage->direction.y;
            if (std::hypot(delta.x, delta.y, delta.z) > stage->radius || facing > 0) {
                finish_action(m, false);
                break;
            }
            // A blocker may have arrived after the trailer set off. Search
            // from the authored launch point and keep the load if it fails.
            const auto spot = nearest_free_place(m.carried_objects.front(), stage->point(0.7f), m.heading, 120);
            if (!spot) {
                finish_action(m, false);
                break;
            }
            a.target = *spot;
        }
        if (at_point) {
            const CraneState* boom = crane(m.id);
            const auto rig = boom && boom->load ? crane_rig(m.id) : std::nullopt;
            if (rig) {
                if (!crane_drop_step(m, a, *rig)) break;
                crane_noise(m, kCraneSetDown, 1);
            } else if (!crane_can_drop(m.id, a.target)) {
                finish_action(m, false);
                break;
            }
        }
        const Vec3 dir{std::cos(m.heading), std::sin(m.heading), 0};
        const float mine = world_.radius_xy(m.slot) > 0 ? world_.radius_xy(m.slot) : kDefaultHalfLength;
        const std::vector<ObjectId> loads = m.carried_objects;
        for (const ObjectId id : loads) {
            const std::uint32_t ls = world_.slot(id);
            if (ls == World::kNoSlot) {
                m.carried_objects.erase(std::remove(m.carried_objects.begin(), m.carried_objects.end(), id),
                                        m.carried_objects.end());
                continue;
            }
            const float theirs = world_.radius_xy(ls) > 0 ? world_.radius_xy(ls) : kDefaultHalfLength;
            detach_load(m, id, (at_point || launch) ? a.target : pos - dir * (mine + theirs + kDropGap));
            // Scripts can prepare a load's physics before recovery and wait
            // for the body to settle after a crane drop. We lower directly to
            // the ground, so the body starts at rest at the new location.
            if (at_point && physics_.find(id)) {
                execute(cmd::SetPhysics{id, PhysicsValue::Simulating, 1, {}});
                execute(cmd::SetPhysics{id, PhysicsValue::Position, 0, world_.position(ls)});
                execute(cmd::SetPhysics{id, PhysicsValue::Frozen, 1, {}});
            }
        }
        finish_action(m, true);
        break;
    }
    case OrderKind::PutInBase: {
        bool any = false;
        if (const PersonState* me = persons_.find(m.id); me && me->carrying) {
            // LA-style hospitals send the team back to the ambulance. End the carry now
            // so EnterVehicle cannot put the delivered patient back in a transport seat.
            const ObjectId patient = me->carrying;
            apply(CommandMessage{kSystemPlayer, cmd::SetCarried{patient, m.id, false}});
            rescue_patient(patient);
            doomed_.push_back(patient);
            any = true;
        } else if (me && me->leading && !(persons_.find(me->leading) && persons_.find(me->leading)->rescue_dog)) {
            const ObjectId held = me->leading;
            release_led(m, false);
            doomed_.push_back(held);
            any = true;
        }
        for (auto it = m.transports.begin(); it != m.transports.end();) {
            const PersonState* t = persons_.find(*it);
            if (t && t->arrested) { // **likely**: only prisoners are taken to the base
                doomed_.push_back(*it);
                it = m.transports.erase(it);
                any = true;
            } else {
                ++it;
            }
        }
        finish_action(m, any);
        break;
    }
    }
}

} // namespace oe::sim
