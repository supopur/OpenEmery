// Unit actions and queries: moving, turning, waiting, flying, houses, vehicles
// (docs/legacy/scripts.md, "Engine functions to implement first", chains 1 and 2;
// docs/sim.md, "Unit actions"). Every action becomes a sim command.
#include "api/bridge.hpp"

#include "host_hooks.hpp"
#include "legacy_api.hpp"
#include "oe/script/script_report.hpp"
#include "oe/sim/hand_reach.hpp"
#include "oe/sim/pull.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <numbers>
#include <optional>
#include <string>
#include <tuple>

namespace oe::legacy_api {
namespace {

using sim::operator+;
using sim::operator-;
using sim::operator*;

// Gaps (world units) between a target and where a unit stands to work at it. The
// original's distances are unknown; these look right with the base game's units.
constexpr float kAnyGap = 30;
constexpr float kTreatGap = 40;
constexpr float kDoorGap = 60;
constexpr float kCraneStandOff = 0.65f; // share of the crane's reach a flatbed keeps from its load
constexpr float kHoseStandOff = 0.7f;   // share of the hose or cannon range a unit stands off
// Installing a bridge: close enough to stay where the truck stands, the room it takes before
// the bank to approach, and how far from those points it looks for ground to stand on. **likely**
constexpr float kBridgeInstallReach = 400;
constexpr float kBridgeApproachRoom = 270;
constexpr float kBridgeApproachSearch = 150;
constexpr float kMegaphoneGap = 200;
constexpr float kHouseSafeGap = 600;
constexpr float kHoseGap = 40; // at a hydrant or a vehicle's hose connector

sim::Simulation* bound(const Actor& a, sim::ObjectId& id) {
    sim::Simulation* s = bridge::simulation();
    id = bridge::as_object(a);
    return s && id ? s : nullptr;
}

const sim::Mover* mover_of(const Actor& a) {
    sim::ObjectId id;
    sim::Simulation* s = bound(a, id);
    return s ? s->world().mover(id) : nullptr;
}

bool inflating_pad(const Actor& a) {
    sim::ObjectId id;
    const auto* s = bound(a, id);
    const auto* pad = s ? s->jumppad(id) : nullptr;
    return pad && pad->state == sim::JumpPad::State::Installing && pad->ready_at > 0;
}

oe::Vec3 world_pos(const sim::Simulation& s, sim::ObjectId id) {
    const std::uint32_t slot = s.world().slot(id);
    return slot != sim::World::kNoSlot ? s.world().position(slot) : oe::Vec3{};
}

bool is_kind(const sim::Simulation& s, sim::ObjectId id, sim::ObjectKind k) {
    const std::uint32_t slot = s.world().slot(id);
    return slot != sim::World::kNoSlot && s.world().kind(slot) == k;
}

// The point a unit standing at `from` goes to for `tp` at the world object `target`.
oe::Vec3 target_point(const sim::Simulation& s, sim::ObjectId target, oe::Vec3 from, TargetPoint tp,
                      float reach) {
    using model::DoorUse;
    const oe::Vec3 centre = world_pos(s, target);
    const sim::Mover* m = s.world().mover(target);
    // From in front of or behind a vehicle (for the engine and the rear door).
    auto along = [&](float sign) {
        const float h = m ? m->heading : 0.0f;
        return centre + oe::Vec3{std::cos(h), std::sin(h), 0} * (sign * 1e4f);
    };
    auto door = [&](DoorUse use, oe::Vec3 fallback_from) {
        if (auto p = s.door_point(target, use, from, false, kDoorGap)) {
            return *p;
        }
        return s.approach_point(target, fallback_from, kDoorGap);
    };
    switch (tp) {
    case TARGET_EQUIPMENTDOOR:
    case TARGET_SHEARSDOOR:
        return door(DoorUse::Equipment, from);
    case TARGET_PASSENGERDOOR:
        return door(DoorUse::Person, from);
    case TARGET_LOADUP: {
        // The flatbed works from beside the wreck. Driving up to the rear
        // door can put the truck's centre inside the collision footprint.
        const float distance = sim::distance_xy(from, centre);
        const float stand_off = sim::kCraneReach * kCraneStandOff;
        if (distance <= stand_off) return from;
        auto point = centre + (from - centre) * (stand_off / distance);
        point.z = s.ground_height(point.x, point.y);
        return point;
    }
    case TARGET_REARDOOR:
    case TARGET_UNLOAD:
        return door(DoorUse::Special, along(-1));
    case TARGET_ENTRANCEDOOR:
        if (auto p = s.door_point(target, DoorUse::None, from, true, kDoorGap)) {
            return *p;
        }
        return s.approach_point(target, from, kDoorGap);
    case TARGET_DLK_BASKET_BASE:
        return s.basket_base_position(target);
    case TARGET_DLK_BASKET:
        return s.basket_position(target);
    case TARGET_ENGINE:
        return s.approach_point(target, along(1), 0);
    case TARGET_ENGINE_EXTINGUISH:
        return s.approach_point(target, along(1), reach);
    case TARGET_EXTINGUISH:
    case TARGET_EXTINGUISH_PERSON:
    case TARGET_DLK_EXTINGUISH:
        return s.approach_point(target, from, reach);
    case TARGET_TREATMENT:
    case TARGET_TOUCHPERSON:
        return s.approach_point(target, from, kTreatGap);
    case TARGET_HOUSE_SAFE_DISTANCE:
        return s.approach_point(target, from, kHouseSafeGap);
    case TARGET_FLAME_EFFECT:
        return centre;
    case TARGET_OBJECTSURFACE:
        return s.approach_point(target, from, kAnyGap);
    case TARGET_FREE_CONNECTOR:
    case TARGET_FIREHOSE_HOOKUP:
        // A vehicle: the free connector nearest to the caller (or the one its hose is on).
        if (s.connector_count(target) > 0) {
            std::int32_t k = s.free_connector(target, from);
            if (k < 0) {
                for (const sim::Hose& h : s.hoses()) {
                    if (h.source == target && sim::distance_xy(world_pos(s, h.holder), from) < 1) {
                        k = h.connector;
                    }
                }
            }
            if (auto p = s.connector_stand_point(target, k, kHoseGap)) {
                return *p;
            }
        }
        return s.approach_point(target, from, kHoseGap);
    default:
        return s.approach_point(target, from, kAnyGap);
    }
}

// The point for `tp` at a target actor (an object or a fire) for `caller`.
oe::Vec3 target_point_of(const Actor& target, const Actor* caller, TargetPoint tp) {
    sim::Simulation* s = bridge::simulation();
    if (!s) {
        return {};
    }
    const sim::ObjectId tid = bridge::as_object(target);
    const sim::ObjectId cid = bridge::valid_ptr(caller) ? bridge::as_object(*caller) : sim::kNoObject;
    const auto& fp = s->fire().params();
    const float full_reach = [&] {
        if (is_kind(*s, cid, sim::ObjectKind::Vehicle)) return fp.cannon_range;
        if (const auto* h = s->hose_of(cid); h && h->size != sim::HoseSize::None) {
            return s->nozzle_reach(*h);
        }
        return sim::hand_reach(fp, s->hose_of(cid));
    }();
    const float reach = full_reach * kHoseStandOff;
    const bool extinguish_tp = tp == TARGET_EXTINGUISH || tp == TARGET_EXTINGUISH_PERSON ||
                               tp == TARGET_ENGINE_EXTINGUISH || tp == TARGET_DLK_EXTINGUISH;
    if (tid) {
        const oe::Vec3 from = cid ? world_pos(*s, cid) : world_pos(*s, tid);
        if (extinguish_tp && cid) {
            const std::uint32_t ts = s->world().slot(tid);
            const float dist_sq = ts != sim::World::kNoSlot ? s->range_distance_sq(ts, from)
                                                            : sim::distance_sq_xy(from, world_pos(*s, tid));
            const sim::Mover* cm = s->world().mover(cid);
            if (dist_sq <= full_reach * full_reach &&
                (!cm || s->can_extinguish_at(*cm, from, tid, sim::kNoFire))) {
                return from;
            }
        }
        if (tp == TARGET_MEGAPHONE_DISTANCE && cid) {
            // Stand outside the two footprints, with room for the final turn.
            const auto& w = s->world();
            const auto centre = world_pos(*s, tid);
            auto direction = from - centre;
            direction.z = 0;
            const auto distance = sim::length_xy(direction);
            const float gap = w.radius_xy(w.slot(tid)) + w.radius_xy(w.slot(cid)) + kMegaphoneGap;
            const auto offset = distance > 0 ? direction * (gap / distance) : oe::Vec3{gap, 0, 0};
            // Search alternately to either side, keeping the same talking range.
            for (int i = 0; i < 16; ++i) {
                const int step = (i % 2 ? 1 : -1) * ((i + 1) / 2);
                const auto angle = static_cast<float>(step) * std::numbers::pi_v<float> / 8;
                auto p = centre + oe::Vec3{std::cos(angle) * offset.x - std::sin(angle) * offset.y,
                                           std::sin(angle) * offset.x + std::cos(angle) * offset.y, 0};
                if (!s->grid().empty() && !s->grid().passable(sim::MoverClass::Squad, p.x, p.y)) continue;
                p.z = s->ground_height(p.x, p.y);
                if (!s->open_house_at(p)) return p;
            }
            return from;
        }
        return target_point(*s, tid, from, tp, reach);
    }
    if (const sim::FireId fid = bridge::as_fire(target)) {
        const auto info = s->fire().fire(fid);
        if (!info) {
            return {};
        }
        if (!cid || tp == TARGET_FLAME_EFFECT || tp == TARGET_OBJECTSURFACE) {
            return info->position;
        }
        // In reach of the fire, on the caller's side.
        const oe::Vec3 from = world_pos(*s, cid);
        const float d = sim::distance_xy(from, info->position);
        const sim::Mover* cm = s->world().mover(cid);
        if (extinguish_tp && d <= full_reach &&
            (!cm || s->can_extinguish_at(*cm, from, info->object, fid))) {
            return from;
        }
        oe::Vec3 p = d > reach && d > 1 ? info->position + (from - info->position) * (reach / d) : from;
        p.z = s->ground_height(p.x, p.y);
        return p;
    }
    return {};
}

template <class C> void push(C c) {
    bridge::execute(std::move(c));
}

bool house_entrance_unlocked(const sim::Simulation& s, sim::ObjectId house, const model::UnitPrototype*& out_u) {
    out_u = s.unit(house);
    if (!out_u || !out_u->has_ground_entrance()) return false;
    const auto* d = out_u->entrance_door();
    const auto& doors = s.world().house_state(house).doors;
    const auto it = d ? doors.find(d->id) : doors.end();
    const bool locked = (s.object_flags(house) & static_cast<std::uint32_t>(OF_LOCKED)) != 0 ||
                        (it != doors.end() && it->second.second);
    return !locked;
}

sim::ObjectId resolve_target_house(const sim::Simulation& s, const Actor* target, oe::Vec3 point) {
    if (bridge::valid_ptr(target)) {
        if (const sim::ObjectId tid = bridge::as_object(*target)) {
            if (is_kind(s, tid, sim::ObjectKind::OpenHouse)) return tid;
            if (const sim::Mover* tm = s.world().mover(tid); tm && tm->house) return tm->house;
            return s.open_house_at(point);
        }
        if (const sim::FireId fid = bridge::as_fire(*target)) {
            if (const auto info = s.fire().fire(fid);
                info && info->object && is_kind(s, info->object, sim::ObjectKind::OpenHouse) && info->inside) {
                return info->object;
            }
            return s.open_house_at(point);
        }
    }
    return s.open_house_at(point);
}

void push_move_raw(const sim::Simulation& s, sim::ObjectId id, ActionInsertMode mode, oe::Vec3 target, bool keep) {
    if (is_kind(s, id, sim::ObjectKind::Person) && s.hose_of(id)) {
        push(sim::cmd::MoveWithHose{id, target, bridge::insert_mode(mode), keep});
    } else {
        push(sim::cmd::MoveTo{id, target, bridge::insert_mode(mode), keep});
    }
}

void push_move(const Actor& self, ActionInsertMode mode, oe::Vec3 target, const Actor* target_actor = nullptr,
               std::optional<TargetPoint> interaction = {}) {
    sim::ObjectId id;
    const auto* s = bound(self, id);
    if (!s) return;
    // A player's order moving its own unit keeps what the unit is doing (sustained.cpp).
    const bool keep = id == bridge::order_unit();
    if (target_actor && interaction == TARGET_FOLLOW) {
        const auto* vessel = s->world().mover(id);
        const auto follow = bridge::as_object(*target_actor);
        if (vessel && follow && (vessel->params.mover_class == sim::MoverClass::Boat ||
                                 vessel->params.mover_class == sim::MoverClass::Ship)) {
            push(sim::cmd::MoveTo{id, target, bridge::insert_mode(mode), keep, 0, follow});
            return;
        }
    }
    const sim::Mover* m = is_kind(*s, id, sim::ObjectKind::Person) ? s->world().mover(id) : nullptr;
    if (m && target_actor && !m->vehicle && (mode == ACTION_NEWLIST || mode == ACTION_APPEND)) {
        sim::ObjectId from = m->house;
        if (mode == ACTION_APPEND) {
            for (const auto& a : m->actions) {
                if (a.type == sim::Action::Type::EnterHouse) from = a.other;
                else if (a.type == sim::Action::Type::LeaveHouse) from = sim::kNoObject;
            }
        }
        // An indoor prop can overlap another building in plan view. A crew
        // already beside it should work on this floor, not cross a doorway.
        if (from && from == m->house && interaction == TARGET_OBJECTSURFACE) {
            const auto prop = bridge::as_object(*target_actor);
            const auto here = world_pos(*s, id);
            if (prop && is_kind(*s, prop, sim::ObjectKind::Object) &&
                sim::within_pull_reach(s->world(), prop, here)) {
                target.z = here.z;
                push_move_raw(*s, id, mode, target, keep);
                return;
            }
        }
        const bool extinguish_move = interaction == TARGET_EXTINGUISH ||
                                     interaction == TARGET_EXTINGUISH_PERSON ||
                                     interaction == TARGET_ENGINE_EXTINGUISH ||
                                     interaction == TARGET_DLK_EXTINGUISH ||
                                     interaction == TARGET_HOUSE_SAFE_DISTANCE;
        sim::ObjectId into = interaction == TARGET_MEGAPHONE_DISTANCE
                                 ? sim::kNoObject : resolve_target_house(*s, target_actor, target);
        if (extinguish_move && into) {
            const sim::ObjectId tid = bridge::as_object(*target_actor);
            const sim::FireId fid = bridge::as_fire(*target_actor);
            const bool hose_or_outside =
                s->hose_of(id) != nullptr || (m->equipment & model::kEquipFireHose) != 0 ||
                interaction == TARGET_ENGINE_EXTINGUISH || interaction == TARGET_DLK_EXTINGUISH ||
                interaction == TARGET_HOUSE_SAFE_DISTANCE;
            bool allow_inside = false;
            if (!hose_or_outside) {
                if (fid) {
                    const auto info = s->fire().fire(fid);
                    allow_inside = info && info->inside && info->object == into && s->open_house_at(target) == into;
                } else if (tid == into && is_kind(*s, tid, sim::ObjectKind::OpenHouse)) {
                    allow_inside = s->fire().is_burning_inside(tid) && !s->fire().is_burning_outside(tid) &&
                                   s->open_house_at(target) == into;
                }
            }
            if (!allow_inside) {
                into = sim::kNoObject;
            }
        }
        if (into != from) {
            const oe::Vec3 here = world_pos(*s, id);
            bool chained = false;
            ActionInsertMode next_mode = mode;
            oe::Vec3 approach_from = here;
            if (from) {
                const auto* left = s->unit(from);
                const auto out_door = s->door_point(from, model::DoorUse::None, here, true, -kDoorGap);
                if (out_door && left && left->has_ground_entrance()) {
                    push_move_raw(*s, id, next_mode, *out_door, keep);
                    next_mode = ACTION_APPEND;
                    approach_from = *out_door;
                }
                push(sim::cmd::LeaveHouse{id, from, bridge::insert_mode(next_mode)});
                next_mode = ACTION_APPEND;
                chained = true;
            }
            if (into) {
                const model::UnitPrototype* u = nullptr;
                if (house_entrance_unlocked(*s, into, u)) {
                    if (const auto into_door = s->door_point(into, model::DoorUse::None, approach_from, true, kDoorGap)) {
                        push_move_raw(*s, id, next_mode, *into_door, keep);
                        push(sim::cmd::EnterHouse{id, into, bridge::insert_mode(ACTION_APPEND)});
                        next_mode = ACTION_APPEND;
                        chained = true;
                    }
                }
            }
            if (chained) {
                push_move_raw(*s, id, next_mode, target, keep);
                return;
            }
        }
    }
    push_move_raw(*s, id, mode, target, keep);
}

void push_enter_house(const Actor& self, ActionInsertMode mode, sim::ObjectId house) {
    if (const sim::ObjectId id = bridge::as_object(self); id && house) {
        push(sim::cmd::EnterHouse{id, house, bridge::insert_mode(mode)});
    }
}

std::vector<bridge::HandleItem> person_items(const std::vector<sim::ObjectId>& ids) {
    std::vector<bridge::HandleItem> out;
    out.reserve(ids.size());
    for (const sim::ObjectId id : ids) {
        out.push_back({bridge::kObject, id.value});
    }
    return out;
}

PersonList make_person_list(std::vector<bridge::HandleItem> items) {
    PersonList l;
    std::tie(l.oe_list_id_, l.oe_list_gen_) = bridge::alloc_list(std::move(items));
    return l;
}

OpenHouse house_handle(sim::ObjectId id) {
    OpenHouse h;
    if (id) {
        h.oe_id_ = id.value;
        h.oe_kind_ = bridge::kObject;
    }
    return h;
}

} // namespace

// --- Actor -------------------------------------------------------------------

Vector Actor::GetTargetPoint(Actor* caller, TargetPoint tp) {
    return bridge::vec_to_legacy(target_point_of(*this, caller, tp));
}

Vector Actor::GetTargetPoint(Actor& caller, TargetPoint tp) {
    return GetTargetPoint(&caller, tp);
}

// --- GameObject: actions -----------------------------------------------------

// The bool of PushActionMove is unknown (docs/legacy/scripts.md, "Open questions"):
// accepted and ignored.
void GameObject::PushActionMove(ActionInsertMode mode, const Vector& target, bool) {
    push_move(*this, mode, bridge::vec_from_legacy(target));
}

void GameObject::PushActionMove(ActionInsertMode mode, Actor* target, TargetPoint tp, bool) {
    if (!bridge::valid_ptr(target)) {
        return;
    }
    if (bridge::as_object(*target) || bridge::as_fire(*target)) {
        push_move(*this, mode, target_point_of(*target, this, tp), target, tp);
    } else if (target->IsValid()) {
        push_move(*this, mode, bridge::vec_from_legacy(target->GetPosition()), target);
    }
}

void GameObject::PushActionMove(ActionInsertMode mode, int target_id, TargetPoint tp, bool flag) {
    if (target_id <= 0) {
        return;
    }
    if (tp == TARGET_UNLOAD_TFMB) {
        sim::ObjectId id;
        const auto* s = bound(*this, id);
        if (!s) return;
        if (const auto* stage = s->trailer_stage(static_cast<std::uint32_t>(target_id))) {
            push(sim::cmd::MoveTo{id, stage->centre, bridge::insert_mode(mode), false, stage->id});
            return;
        }
        script::report_rejected("PushActionMove: no usable trailer stage " + std::to_string(target_id));
        return;
    }
    if (tp == TARGET_INSTALL_FGRB) {
        sim::ObjectId id;
        const auto* s = bound(*this, id);
        if (!s) return;
        const auto truck = s->world().position(s->world().slot(id));
        for (const auto& site : s->bridge_points()) {
            if (site.id != static_cast<std::uint32_t>(target_id)) continue;
            const auto bank = site.nearer_bank(truck);
            // The end of the span can be on the last dry cell. Leave
            // room for the truck's front without exceeding installation reach.
            const float length = sim::distance_xy(bank, site.centre);
            const auto offset = truck - bank;
            if (std::hypot(offset.x, offset.y, offset.z) <= kBridgeInstallReach) {
                push_move(*this, mode, truck);
                return;
            }
            const auto approach = length > 1 ? bank + (bank - site.centre) * (kBridgeApproachRoom / length) : bank;
            auto stand = s->grid().nearest_passable(sim::MoverClass::SquadCar, approach, kBridgeApproachSearch);
            if (!stand) stand = s->grid().nearest_passable(sim::MoverClass::SquadCar, bank, kBridgeInstallReach);
            push_move(*this, mode, stand.value_or(bank));
            return;
        }
        script::report_rejected("PushActionMove: no bridge site " + std::to_string(target_id));
        return;
    }
    Actor* target = bridge::borrow_actor(bridge::kObject, static_cast<std::uint32_t>(target_id));
    PushActionMove(mode, target, tp, flag);
}

// The float of PushActionTurnTo (1, 20, 0.4 in scripts) is unknown: ignored.
void GameObject::PushActionTurnTo(ActionInsertMode mode, Actor* target, float) {
    const sim::ObjectId id = bridge::as_object(*this);
    if (!id || !bridge::valid_ptr(target)) return;
    if (const auto other = bridge::as_object(*target)) {
        sim::cmd::PushOrder turn;
        turn.object = id;
        turn.kind = sim::OrderKind::TurnToActor;
        turn.target = other;
        turn.point = bridge::vec_from_legacy(target->GetPosition());
        turn.insert = bridge::insert_mode(mode);
        push(turn);
    } else if (bridge::as_fire(*target)) {
        push(sim::cmd::TurnTo{id, bridge::vec_from_legacy(target->GetPosition()), bridge::insert_mode(mode)});
    }
}

void GameObject::PushActionTurnTo(ActionInsertMode mode, const Vector& target, float) {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        push(sim::cmd::TurnTo{id, bridge::vec_from_legacy(target), bridge::insert_mode(mode)});
    }
}

// Glides straight into the place and rotation of `target` at `speed` m/s (as SetSpeed takes
// it: the base game's missions move planes at 50 and 100, falling waggons at 2 to 10),
// through anything in the way. The last float (3.5 and 7 in the base game's mission 14, KH
// once thought of passing distance / speed) is unknown: ignored.
void GameObject::PushActionMoveToPoint(ActionInsertMode mode, GameObject* target, float speed, float) {
    const sim::ObjectId id = bridge::as_object(*this);
    const sim::ObjectId to = bridge::valid_ptr(target) ? bridge::as_object(*target) : sim::ObjectId{};
    if (id && to && std::isfinite(speed)) {
        push(sim::cmd::MoveToPoint{id, to, std::max(0.0f, speed) * bridge::kUnitsPerScriptSpeed,
                                   bridge::insert_mode(mode)});
    }
}

void GameObject::PushActionWait(ActionInsertMode mode, float seconds) {
    if (const sim::ObjectId id = bridge::as_object(*this); id && std::isfinite(seconds)) {
        push(sim::cmd::Wait{id, std::max(0.0f, seconds), bridge::insert_mode(mode)});
    }
}

// The landing direction is likely in degrees (GetValidLandingAngle); negative: any.
void GameObject::PushActionFlyTo(ActionInsertMode mode, const Vector& target, bool land, float direction) {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        const float heading = std::isfinite(direction) && direction >= 0
                                  ? std::fmod(direction, 360.0f) * std::numbers::pi_v<float> / 180.0f
                                  : -1.0f;
        push(sim::cmd::FlyTo{id, bridge::vec_from_legacy(target), land, heading, bridge::insert_mode(mode)});
    }
}

void GameObject::PushActionEnterHouse(ActionInsertMode mode, Actor* house) {
    if (bridge::valid_ptr(house)) {
        push_enter_house(*this, mode, bridge::as_object(*house));
    }
}

void GameObject::PushActionEnterHouse(ActionInsertMode mode, int house_id) {
    if (house_id > 0) {
        push_enter_house(*this, mode,
                         bridge::as_object(*bridge::borrow_actor(bridge::kObject, static_cast<std::uint32_t>(house_id))));
    }
}

void GameObject::PushActionLeaveHouse(ActionInsertMode mode, Actor* house) {
    const sim::ObjectId id = bridge::as_object(*this);
    const sim::ObjectId hid = bridge::valid_ptr(house) ? bridge::as_object(*house) : sim::kNoObject;
    // Only an omitted house means "leave the current house".
    if (house && (!hid || !bridge::simulation() || !bridge::simulation()->world().exists(hid))) return;
    if (id) {
        push(sim::cmd::LeaveHouse{id, hid, bridge::insert_mode(mode)});
    }
}

void GameObject::PushActionEnterCar(ActionInsertMode mode, Actor* car) {
    const sim::ObjectId id = bridge::as_object(*this);
    const sim::ObjectId vid = bridge::valid_ptr(car) ? bridge::as_object(*car) : sim::kNoObject;
    if (id && vid) {
        push(sim::cmd::EnterVehicle{id, vid, bridge::insert_mode(mode)});
    }
}

// The actor names the car (EmptyCar passes the vehicle); a person leaves its own.
void GameObject::PushActionLeaveCar(ActionInsertMode mode, Actor*) {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        push(sim::cmd::LeaveVehicle{id, bridge::insert_mode(mode)});
    }
}

// Puts the person the caller leads (a prisoner, a dog) into the car.
void GameObject::PushActionPutInCar(ActionInsertMode mode, Actor* car) {
    const sim::ObjectId id = bridge::as_object(*this);
    const sim::ObjectId vid = bridge::valid_ptr(car) ? bridge::as_object(*car) : sim::kNoObject;
    if (id && vid) {
        push(sim::cmd::PutInVehicle{id, vid, sim::kNoObject, bridge::insert_mode(mode)});
    }
}

void GameObject::PushActionReturnToBase(ActionInsertMode mode) {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        push(sim::cmd::ReturnToBase{id, bridge::insert_mode(mode)});
    }
}

void GameObject::PushActionDeleteOwner(ActionInsertMode mode) {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        push(sim::cmd::DeleteOwner{id, bridge::insert_mode(mode)});
    }
}

// One queued action. The fade and final flag are still unmodelled.
void GameObject::PushActionDisappear(ActionInsertMode mode, float seconds, float, bool) {
    const sim::ObjectId id = bridge::as_object(*this);
    if (!id || !std::isfinite(seconds)) {
        return;
    }
    push(sim::cmd::DeleteOwner{id, bridge::insert_mode(mode), std::max(0.0f, seconds)});
}

// An action that does nothing: with ACTION_NEWLIST it stops what the object was doing.
void GameObject::PushActionNOP(ActionInsertMode mode) {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        push(sim::cmd::Wait{id, 0.0f, bridge::insert_mode(mode), sim::cmd::WaitKind::Nop});
    }
}

void GameObject::PushActionSwitchAnim(ActionInsertMode mode, const char* animation) {
    if (const sim::ObjectId id = bridge::as_object(*this); id && animation) {
        push(sim::cmd::SwitchAnim{id, animation, bridge::insert_mode(mode)});
    }
}

void GameObject::ClearActions() {
    sim::ObjectId id;
    if (sim::Simulation* s = bound(*this, id); s && s->world().mover(id)) {
        push(sim::cmd::ClearActions{id});
    }
}

// --- GameObject: action queries ----------------------------------------------

bool GameObject::IsMoving() const {
    const sim::Mover* m = mover_of(*this);
    // A queued destination alone does not count. OpenEmery signs reverse speed.
    return m && std::abs(m->speed) > 0.0f;
}

// Parking is a flag independent of the current speed.
bool Vehicle::IsParking() const {
    const sim::ObjectId id = bridge::as_object(*this);
    if (!id) {
        return false;
    }
    const auto found = bridge::parking().find(id.value);
    if (found != bridge::parking().end()) return found->second;
    const auto* mover = mover_of(*this);
    if (!mover || mover->initially_parked) return mover != nullptr;
    // A new vehicle is not parked. **Likely**: one that a script left standing without a driver, a
    // way to go or an owner is, or the wrecks of callouts could not be towed.
    const sim::Simulation* s = bridge::simulation();
    return s && mover->parked_from >= 0 && s->time() >= mover->parked_from && mover->speed == 0 &&
           mover->actions.empty() && mover->passengers.empty() && mover->object_path < 0 &&
           s->world().owner(mover->slot) == sim::kNoPlayer;
}

void Vehicle::SetParking(bool on) {
    if (bridge::refused_in_hook("Vehicle::SetParking")) return;
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        bridge::parking()[id.value] = on;
    }
}

bool GameObject::HasAnyAction() const {
    return GetNumActions() != 0;
}

int GameObject::GetNumActions() const {
    const sim::Mover* m = mover_of(*this);
    return (m ? static_cast<int>(m->actions.size()) : 0) + (inflating_pad(*this) ? 1 : 0);
}

bool GameObject::IsCurrentAction(const char* name) const {
    if (!name) return false;
    if (inflating_pad(*this)) return bridge::equal_ci(name, "EActionJumppadBlowup");
    const sim::Mover* m = mover_of(*this);
    if (!m || m->actions.empty()) return false;
    const sim::Action& a = m->actions.front();
    // A sustained attack continues to draw water during a move.
    if (m->sustained && (m->sustained->type == sim::Action::Type::Cool ||
                         m->sustained->type == sim::Action::Type::Extinguish) &&
        bridge::equal_ci(sim::action_class_name(*m->sustained), name)) return true;
    // EActionFindPath (**likely**): walking or driving to a point, which scripts also test
    // as EActionMove.
    return bridge::equal_ci(sim::action_class_name(a), name) ||
           (a.custom && bridge::equal_ci(a.custom->name, name)) ||
           (a.type == sim::Action::Type::Move && bridge::equal_ci(name, "EActionFindPath"));
}

// --- Person ------------------------------------------------------------------

int Person::GetEnteredCarID() const {
    const sim::Mover* m = mover_of(*this);
    return m && m->vehicle ? static_cast<int>(m->vehicle.value) : -1;
}

int Person::GetEnteredHouseID() const {
    sim::ObjectId id;
    const auto* s = bound(*this, id);
    const auto* m = s ? s->world().mover(id) : nullptr;
    if (!m) return -1;
    if (m->house) return static_cast<int>(m->house.value);

    // The sim clears membership before OnPostAction. The exit target is still in parameter 0.
    const auto* call = script::detail::current_mission_call();
    if (call && call->kind == sim::MissionCall::Kind::PostAction && call->object == id &&
        call->name == "EActionLeaveHouse" && call->params[0] > 0) {
        const sim::ObjectId house{static_cast<std::uint32_t>(call->params[0])};
        if (s->world().exists(house)) return call->params[0];
    }
    return -1;
}

// --- Vehicle -----------------------------------------------------------------

VehicleType Vehicle::GetVehicleType() const {
    sim::ObjectId id;
    sim::Simulation* s = bound(*this, id);
    return s ? static_cast<VehicleType>(s->vehicle_type(id)) : VT_NOSQUAD;
}

bool Vehicle::IsOnGround() const {
    sim::ObjectId id;
    const auto* s = bound(*this, id);
    return s && sim::helicopter_on_ground(*s, id);
}

int Vehicle::GetNumPassengers() const {
    const sim::Mover* m = mover_of(*this);
    return m ? static_cast<int>(m->passengers.size()) : 0;
}

PersonList Vehicle::GetPassengers() const {
    const sim::Mover* m = mover_of(*this);
    return make_person_list(m ? person_items(m->passengers) : std::vector<bridge::HandleItem>{});
}

// Some commands receive the vehicle as Actor* and pass the new person by address.
bool Actor::AddPassenger(Person* person) {
    sim::ObjectId id;
    const auto* s = bound(*this, id);
    if (!s || !is_kind(*s, id, sim::ObjectKind::Vehicle) || !bridge::valid_ptr(person)) {
        return false;
    }
    return Vehicle(this).AddPassenger(*person);
}

bool Vehicle::AddPassenger(Person& person) {
    const sim::ObjectId vehicle = bridge::as_object(*this);
    const sim::ObjectId p = bridge::as_object(person);
    sim::Simulation* s = bridge::simulation();
    if (!s || !vehicle || !p) {
        return false;
    }
    bridge::execute(sim::cmd::AddPassenger{vehicle, p});
    const sim::Mover* m = s->world().mover(p);
    return m && m->vehicle == vehicle;
}

int Vehicle::GetFreePassengers() const {
    const sim::Mover* m = mover_of(*this);
    return m && m->max_passengers > m->passengers.size()
               ? static_cast<int>(m->max_passengers - m->passengers.size())
               : 0;
}

bool Vehicle::IsDecontaminating() const {
    const auto* s = bridge::simulation();
    return s && s->is_decontaminating(bridge::as_object(*this));
}

int Vehicle::GetNumTransported() const {
    const sim::Mover* m = mover_of(*this);
    return m ? static_cast<int>(m->transports.size()) : 0;
}

PersonList Vehicle::GetTransports() const {
    const sim::Mover* m = mover_of(*this);
    return make_person_list(m ? person_items(m->transports) : std::vector<bridge::HandleItem>{});
}

int Vehicle::GetFreeTransports() const {
    const sim::Mover* m = mover_of(*this);
    return m && m->max_transports > m->transports.size()
               ? static_cast<int>(m->max_transports - m->transports.size())
               : 0;
}

namespace {

PersonList crew_by_type(std::initializer_list<PersonType> types) {
    std::vector<bridge::HandleItem> people;
    const auto* s = bridge::simulation();
    if (!s) return {};
    for (const auto& p : s->persons().all()) {
        if (p.role != sim::PersonRole::Squad || !s->world().exists(p.id)) continue;
        Person person;
        person.oe_kind_ = bridge::kObject;
        person.oe_id_ = p.id.value;
        if (std::ranges::find(types, person.GetPersonType()) != types.end()) {
            people.push_back({bridge::kObject, p.id.value});
        }
    }
    return make_person_list(std::move(people));
}

bool free_vehicle(std::initializer_list<VehicleType> types, int crew, int transport) {
    const auto* s = bridge::simulation();
    if (!s || crew < 0 || transport < 0) return false;
    for (const auto& m : s->world().movers()) {
        if (s->world().kind(m.slot) != sim::ObjectKind::Vehicle || m.loaded_on ||
            (s->world().flags(m.slot) & (sim::kHidden | sim::kUnplaced))) continue;
        if (std::ranges::find(types, static_cast<VehicleType>(s->vehicle_type(m.id))) == types.end()) continue;
        if (s->fire().destroyed(m.id)) continue;
        if (m.passengers.size() + static_cast<std::size_t>(crew) <= m.max_passengers &&
            m.transports.size() + static_cast<std::size_t>(transport) <= m.max_transports) return true;
    }
    return false;
}

} // namespace

PersonList Game::GetDoctors() { return crew_by_type({PT_DOCTOR}); }
PersonList Game::GetParamedics() { return crew_by_type({PT_PARAMEDIC}); }
PersonList Game::GetFirefighters() {
    return crew_by_type({PT_FIREFIGHTER_NORMAL, PT_FIREFIGHTER_MASK, PT_FIREFIGHTER_ABC});
}

bool Game::ExistsFreeVehicle(VehicleType a, int crew, int transport) {
    return free_vehicle({a}, crew, transport);
}
bool Game::ExistsFreeVehicle(VehicleType a, VehicleType b, int crew, int transport) {
    return free_vehicle({a, b}, crew, transport);
}
bool Game::ExistsFreeVehicle(VehicleType a, VehicleType b, VehicleType c, int crew, int transport) {
    return free_vehicle({a, b, c}, crew, transport);
}
bool Game::ExistsFreeVehicle(VehicleType a, VehicleType b, VehicleType c, VehicleType d, int crew, int transport) {
    return free_vehicle({a, b, c, d}, crew, transport);
}
bool Game::ExistsFreeFMB() {
    const auto* s = bridge::simulation();
    return s && s->mission_counter_positive("Free FMB");
}

bool Game::ExistsFreeTFMB() {
    const auto* s = bridge::simulation();
    return s && s->mission_counter_positive("Free TFMB");
}

// --- PersonList --------------------------------------------------------------

PersonList::PersonList() = default;

PersonList::PersonList(const char* name) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !name) {
        return;
    }
    std::vector<bridge::HandleItem> items;
    for (const auto slot : s->world().named_slots(name)) {
        if (s->world().kind(slot) == sim::ObjectKind::Person) {
            items.push_back({bridge::kObject, s->world().id(slot).value});
        }
    }
    std::tie(oe_list_id_, oe_list_gen_) = bridge::alloc_list(std::move(items));
}

// Everyone on the map with that role (KH's call manager picks its casualties and witnesses
// from the civilians).
PersonList::PersonList(PersonRole role) {
    sim::Simulation* s = bridge::simulation();
    if (!s) {
        return;
    }
    std::vector<bridge::HandleItem> items;
    for (std::uint32_t slot = 0; slot < s->world().size(); ++slot) {
        if (s->world().kind(slot) != sim::ObjectKind::Person) {
            continue;
        }
        const sim::PersonState* p = s->persons().find(s->world().id(slot));
        if (p && static_cast<int>(p->role) == static_cast<int>(role)) {
            items.push_back({bridge::kObject, s->world().id(slot).value});
        }
    }
    std::tie(oe_list_id_, oe_list_gen_) = bridge::alloc_list(std::move(items));
}

PersonList::~PersonList() = default;

int PersonList::GetNumPersons() const {
    const auto* items = bridge::read_list(oe_list_id_, oe_list_gen_);
    return items ? static_cast<int>(items->size()) : 0;
}

Person* PersonList::GetPerson(int index) const {
    const auto* items = bridge::read_list(oe_list_id_, oe_list_gen_);
    if (!items || index < 0 || static_cast<std::size_t>(index) >= items->size()) {
        return bridge::borrow_person(sim::kNoObject);
    }
    return bridge::borrow_person(sim::ObjectId{(*items)[static_cast<std::size_t>(index)].id});
}

// --- VehicleList -------------------------------------------------------------

VehicleList::VehicleList() = default;

VehicleList::VehicleList(const char* name) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !name) {
        return;
    }
    std::vector<bridge::HandleItem> items;
    for (const auto slot : s->world().named_slots(name)) {
        if (s->world().kind(slot) == sim::ObjectKind::Vehicle) {
            items.push_back({bridge::kObject, s->world().id(slot).value});
        }
    }
    std::tie(oe_list_id_, oe_list_gen_) = bridge::alloc_list(std::move(items));
}

VehicleList::VehicleList(VehicleType from, VehicleType to) {
    sim::Simulation* s = bridge::simulation();
    if (!s) {
        return;
    }
    const int lo = static_cast<int>(from);
    const int hi = static_cast<int>(to);
    std::vector<bridge::HandleItem> items;
    for (std::uint32_t slot = 0; slot < s->world().size(); ++slot) {
        if (s->world().kind(slot) != sim::ObjectKind::Vehicle) {
            continue;
        }
        const sim::ObjectId id = s->world().id(slot);
        const int vt = s->vehicle_type(id);
        if (vt >= lo && vt <= hi) {
            items.push_back({bridge::kObject, id.value});
        }
    }
    std::tie(oe_list_id_, oe_list_gen_) = bridge::alloc_list(std::move(items));
}

VehicleList::~VehicleList() = default;

int VehicleList::GetNumVehicles() const {
    const auto* items = bridge::read_list(oe_list_id_, oe_list_gen_);
    return items ? static_cast<int>(items->size()) : 0;
}

Vehicle* VehicleList::GetVehicle(int index) const {
    const auto* items = bridge::read_list(oe_list_id_, oe_list_gen_);
    if (!items) return bridge::borrow_vehicle(sim::kNoObject);
    if (index < 0 || static_cast<std::size_t>(index) >= items->size()) {
        return nullptr;
    }
    return bridge::borrow_vehicle(sim::ObjectId{(*items)[static_cast<std::size_t>(index)].id});
}

// --- Game, Input, Commands ---------------------------------------------------

Vector Game::GetCommandPos() {
    return bridge::vec_to_legacy(bridge::command_pos());
}

bool Input::PriorityKeyPressed() {
    return bridge::priority_key();
}

bool Input::LShiftPressed() {
    return bridge::left_shift().load(std::memory_order_relaxed);
}

// How a unit gets to the clicked point (MoveTo): straight there, or through the doors
// of the buildings it leaves and enters. The target point is the clicked point
// (Game::GetCommandPos); a click on an open house with an entrance means inside it. For a
// person already inside, the point decides: within that house it stays, else it leaves.
MoveResult Commands::CheckMoveConditions(GameObject* caller, Actor* target, int child) {
    MoveResult mr;
    mr.Mode = MOVE_ABORT;
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId cid = s && bridge::valid_ptr(caller) ? bridge::as_object(*caller) : sim::kNoObject;
    const sim::Mover* m = cid ? s->world().mover(cid) : nullptr;
    if (!m || m->vehicle) {
        return mr;
    }
    const oe::Vec3 goal = bridge::command_pos();
    mr.Target = bridge::vec_to_legacy(goal);
    mr.Mode = MOVE_TO_POSITION;
    if (!is_kind(*s, cid, sim::ObjectKind::Person)) {
        // MoveTo inserts these actions before the drive. A new list must
        // not interrupt the supports or strand someone in the basket.
        if (s->vehicle_type(cid) == VT_FIREFIGHTERS_DLK) {
            const auto& ladder = s->world().ladder(cid);
            if (ladder.busy || ladder.basket_moving || ladder.basket_person) {
                mr.Mode = MOVE_ABORT;
            } else {
                mr.UnInstall = ladder.installed;
                mr.BasketDown = ladder.basket_up;
            }
        }
        return mr;
    }
    const oe::Vec3 here = world_pos(*s, cid);
    const sim::ObjectId tid = bridge::valid_ptr(target) ? bridge::as_object(*target) : sim::kNoObject;
    // A vehicle is an interaction target, not walkable ground. A queued
    // boarding command will choose its own door, independent of the last click.
    if (!m->house && tid && is_kind(*s, tid, sim::ObjectKind::Vehicle)) {
        mr.Mode = MOVE_ABORT;
        return mr;
    }
    // A solid surface can reject a walk while still accepting an interaction.
    // Unknown surfaces keep the existing ground fallback.
    // So does a closed house: BFERF's stretcher crew fetches a patient by a click on one, and its
    // MoveTo (200) would outrank EnterHouse (110).
    if (!m->house && tid && (is_kind(*s, tid, sim::ObjectKind::Object) || is_kind(*s, tid, sim::ObjectKind::House))) {
        const auto* object = s->unit(tid);
        if (object && !object->surface_terrain.empty()) {
            for (const auto& terrain : s->grid().types()) {
                if (sim::same_command_name(terrain.name, object->surface_terrain)) {
                    if (terrain.speed_of(m->params.mover_class) <= 0) {
                        mr.Mode = MOVE_ABORT;
                    }
                    break;
                }
            }
        }
    }
    sim::ObjectId into = resolve_target_house(*s, target, goal);
    std::optional<oe::Vec3> into_door;
    if (into) {
        const model::UnitPrototype* u = nullptr;
        const bool unlocked = house_entrance_unlocked(*s, into, u);
        if (!u || (tid == into && u->house_door(child)) || (into != m->house && !unlocked)) {
            mr.Mode = MOVE_ABORT;
            return mr;
        }
        into_door = s->door_point(into, model::DoorUse::None, here, true, kDoorGap);
        if (!into_door && into != m->house) {
            mr.Mode = MOVE_ABORT;
            return mr;
        }
    }
    const sim::ObjectId from = m->house;
    if (from && (!into || into == from)) {
        into = s->in_building(from, goal, tid == from) ? from : sim::kNoObject;
    }
    if (into == from) {
        return mr; // within one house, or outside
    }
    if (from) {
        const auto out_door = s->door_point(from, model::DoorUse::None, here, true, -kDoorGap);
        // Without a ground entrance to walk to, LeaveHouse lets them out from where they stand.
        const auto* left = s->unit(from);
        const bool walk_out = out_door && left && left->has_ground_entrance();
        mr.Intermediate1 = bridge::vec_to_legacy(walk_out ? *out_door : here);
        mr.LeaveHouse = house_handle(from);
        if (into) {
            mr.Mode = MOVE_HOUSE_TO_HOUSE;
            mr.Intermediate2 = bridge::vec_to_legacy(*into_door);
            mr.EnterHouse = house_handle(into);
        } else {
            mr.Mode = MOVE_HOUSE_TO_POSITION;
        }
        return mr;
    }
    mr.Mode = MOVE_INTO_HOUSE;
    if (!s->in_building(into, goal)) { // clicked a part that overhangs: stop inside the door
        if (const auto inside = s->door_point(into, model::DoorUse::None, here, true, -kDoorGap)) {
            mr.Target = bridge::vec_to_legacy(*inside);
        }
    }
    mr.Intermediate1 = bridge::vec_to_legacy(*into_door);
    mr.EnterHouse = house_handle(into);
    return mr;
}

// Whether the person could get into any vehicle at all: it is in none, and a vehicle
// of the same owner has a free seat. Which persons may enter which vehicles is up to
// EnterCar's CheckTarget.
bool Commands::IsEnterCarPossible(GameObject* caller) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId cid = s && bridge::valid_ptr(caller) ? bridge::as_object(*caller) : sim::kNoObject;
    const sim::Mover* m = cid ? s->world().mover(cid) : nullptr;
    if (!m || m->vehicle || !is_kind(*s, cid, sim::ObjectKind::Person)) {
        return false;
    }
    const sim::PlayerId owner = s->world().owner(s->world().slot(cid));
    for (const sim::Mover& v : s->world().movers()) {
        if (v.max_passengers > v.passengers.size() && s->world().kind(v.slot) == sim::ObjectKind::Vehicle &&
            s->world().owner(v.slot) == owner) {
            return true;
        }
    }
    return false;
}

} // namespace oe::legacy_api
