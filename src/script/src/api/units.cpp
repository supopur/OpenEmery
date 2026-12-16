// Unit actions and queries: moving, turning, waiting, flying, houses, vehicles
// (docs/legacy/scripts.md, "Engine functions to implement first", chains 1 and 2;
// docs/sim.md, "Unit actions"). Every action becomes a sim command.
#include "api/bridge.hpp"

#include "legacy_api.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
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
constexpr float kMegaphoneGap = 400;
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

oe::Vec3 world_pos(const sim::Simulation& s, sim::ObjectId id) {
    const std::uint32_t slot = s.world().slot(id);
    return slot != sim::World::kNoSlot ? s.world().position(slot) : oe::Vec3{};
}

bool is_kind(const sim::Simulation& s, sim::ObjectId id, sim::ObjectKind k) {
    const std::uint32_t slot = s.world().slot(id);
    return slot != sim::World::kNoSlot && s.world().kind(slot) == k;
}

// The point a unit standing at `from` goes to for `tp` at the world object `target`.
oe::Vec3 target_point(const sim::Simulation& s, sim::ObjectId target, oe::Vec3 from, TargetPoint tp) {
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
    const float reach = s.fire().params().hand_range * 0.7f;
    switch (tp) {
    case TARGET_EQUIPMENTDOOR:
    case TARGET_SHEARSDOOR:
        return door(DoorUse::Equipment, from);
    case TARGET_PASSENGERDOOR:
        return door(DoorUse::Person, from);
    case TARGET_REARDOOR:
    case TARGET_LOADUP:
    case TARGET_UNLOAD:
        return door(DoorUse::Special, along(-1));
    case TARGET_ENTRANCEDOOR:
        if (auto p = s.door_point(target, DoorUse::None, from, true, kDoorGap)) {
            return *p;
        }
        return s.approach_point(target, from, kDoorGap);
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
    case TARGET_MEGAPHONE_DISTANCE:
        return s.approach_point(target, from, kMegaphoneGap);
    case TARGET_HOUSE_SAFE_DISTANCE:
        return s.approach_point(target, from, kHouseSafeGap);
    case TARGET_FLAME_EFFECT:
    case TARGET_OBJECTSURFACE:
        return centre;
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
    if (tid) {
        const oe::Vec3 from = cid ? world_pos(*s, cid) : world_pos(*s, tid);
        return target_point(*s, tid, from, tp);
    }
    if (const sim::FireId fid = bridge::as_fire(target)) {
        const auto info = s->fire().fire(fid);
        if (!info) {
            return {};
        }
        if (!cid || tp == TARGET_FLAME_EFFECT || tp == TARGET_OBJECTSURFACE) {
            return info->position;
        }
        // In hand reach of the fire, on the caller's side.
        const oe::Vec3 from = world_pos(*s, cid);
        const float d = sim::distance_xy(from, info->position);
        const float reach = s->fire().params().hand_range * 0.7f;
        oe::Vec3 p = d > reach && d > 1 ? info->position + (from - info->position) * (reach / d) : from;
        p.z = s->ground_height(p.x, p.y);
        return p;
    }
    return {};
}

template <class C> void push(C c) {
    bridge::execute(std::move(c));
}

void push_move(const Actor& self, ActionInsertMode mode, oe::Vec3 target) {
    if (const sim::ObjectId id = bridge::as_object(self)) {
        push(sim::cmd::MoveTo{id, target, bridge::insert_mode(mode)});
    }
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

// Engine action class names (IsCurrentAction), as scripts spell them.
const char* order_class(std::uint8_t kind) {
    static constexpr const char* kNames[sim::kOrderKindCount] = {
        "EActionHalt",   "EActionRedirect",       "EActionRedirectCar", "EActionNegotiate",
        "EActionAskPerson", "EActionSendPeople", "EActionEvacuate",    "EActionEvacuatePerson",
        "EActionTag",    "EActionPickUp",         "EActionDrop",
        // likely names; no script tests them
        "EActionPull",   "EActionStopPulling",    "EActionLoadUp",      "EActionUnload",
        "EActionLiftWithCrane", "EActionDropWithCrane", "EActionPutInBase"};
    return kind < sim::kOrderKindCount ? kNames[kind] : "";
}

// Names of ladder actions (IsCurrentAction); **likely**, no script tests them.
const char* ladder_class(std::uint8_t op) {
    static constexpr const char* kNames[sim::kLadderOpCount] = {
        "EActionBasketUp", "EActionBasketDown", "EActionEnterBasket", "EActionStopUseCannon", "EActionWaterOn",
        "EActionWaterOff", "EActionInstall",    "EActionDeinstall",   "EActionMoveBucket"};
    return op < sim::kLadderOpCount ? kNames[op] : "";
}

const char* action_class(const sim::Action& action) {
    using T = sim::Action::Type;
    const sim::Action::Type t = action.type;
    switch (t) {
    case T::Order: return order_class(action.mode);
    case T::Ladder: return ladder_class(action.mode);
    case T::Move: return "EActionMove";
    case T::FollowPath: return "EActionUsePath";
    case T::Wait: return "EActionWait";
    case T::TurnTo: return "EActionTurnTo";
    case T::EnterVehicle: return "EActionEnterCar";
    case T::LeaveVehicle: return "EActionLeaveCar";
    case T::Flee: return "EActionFlee";
    case T::Pursue: return "EActionMove";
    case T::Evade: return "EActionUsePath";
    case T::Extinguish: return "EActionExtinguish";
    case T::Fly: return "EActionFlyTo";
    case T::EnterHouse: return "EActionEnterHouse";
    case T::LeaveHouse: return "EActionLeaveHouse";
    case T::PutInVehicle: return "EActionPutInCar";
    case T::ReturnToBase: return "EActionReturnToBase";
    case T::DeleteOwner: return "EActionDeleteOwner";
    case T::SwitchAnim: return "EActionSwitchAnim";
    case T::GetEquipment: return "EActionGetEquipment";
    case T::RemoveEquipment: return "EActionRemoveEquipment";
    case T::UseEquipment: return "EActionUseEquipment";
    case T::CheckFreeConnector: return "EActionCheckFreeConnector";
    case T::MoveWithHose: return "EActionMoveWithHose";
    case T::Cool: return "EActionCool";
    case T::TurnBase: return "EActionTurnBase";
    case T::Heal: return "EActionTreatPerson"; // as BFERF and KH test it
    case T::Lift: return "EActionLiftPerson";  // likely; no script tests it
    case T::UnloadPerson: return "EActionUnloadPerson";
    case T::ExecuteCommand: return "EActionExecuteCommand";
    case T::Arrest: return "EActionArrestPerson";
    case T::Release: return "EActionRelease"; // likely
    case T::CallDog: return "EActionCallDog";     // likely names; no script tests them
    case T::DogSearch: return "EActionDogSearch";
    case T::EquipWeapon: return "EActionEquipWeapon"; // likely; no script tests it
    case T::Shoot: return "EActionShoot";             // as Aim.script tests it
    case T::FistFight: return "EActionFistFight";     // likely
    case T::Throw: return "EActionThrow";             // likely
    case T::PrepareAim: return "EActionPrepareAim";   // likely
    case T::AimEnd: return "EActionAimEnd";           // likely
    case T::LightOn: return "EActionLightOn";         // likely
    case T::ShowHide: return "EActionShowHide";       // likely; no script tests it
    case T::WaterAir: { // likely names; no script tests them
        static constexpr const char* kWater[sim::kWaterAirKindCount] = {
            "EActionDive", "EActionEmptyBoat", "EActionLiftWithRope", "EActionLetDownEngineer", "EActionHeliFollow"};
        return action.mode < sim::kWaterAirKindCount ? kWater[action.mode] : "";
    }
    }
    return "";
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
    if (bridge::valid_ptr(target) && (bridge::as_object(*target) || bridge::as_fire(*target))) {
        push_move(*this, mode, target_point_of(*target, this, tp));
    }
}

void GameObject::PushActionMove(ActionInsertMode mode, int target_id, TargetPoint tp, bool flag) {
    if (target_id <= 0) {
        return;
    }
    Actor* target = bridge::borrow_actor(bridge::kObject, static_cast<std::uint32_t>(target_id));
    PushActionMove(mode, target, tp, flag);
}

// The float of PushActionTurnTo (1, 20, 0.4 in scripts) is unknown: ignored.
void GameObject::PushActionTurnTo(ActionInsertMode mode, Actor* target, float) {
    const sim::ObjectId id = bridge::as_object(*this);
    if (id && bridge::valid_ptr(target) && (bridge::as_object(*target) || bridge::as_fire(*target))) {
        push(sim::cmd::TurnTo{id, bridge::vec_from_legacy(target->GetPosition()), bridge::insert_mode(mode)});
    }
}

void GameObject::PushActionTurnTo(ActionInsertMode mode, const Vector& target, float) {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        push(sim::cmd::TurnTo{id, bridge::vec_from_legacy(target), bridge::insert_mode(mode)});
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
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        const sim::ObjectId hid = bridge::valid_ptr(house) ? bridge::as_object(*house) : sim::kNoObject;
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

// **likely**: the flags after the first time (fade, how) are not used.
void GameObject::PushActionDisappear(ActionInsertMode mode, float seconds, float, bool) {
    const sim::ObjectId id = bridge::as_object(*this);
    if (!id || !std::isfinite(seconds)) {
        return;
    }
    const sim::cmd::Wait wait{id, std::max(0.0f, seconds), bridge::insert_mode(mode)};
    // Insert modes put the newest action first, so there the wait goes in last.
    if (mode == ACTION_APPEND || mode == ACTION_NEWLIST) {
        push(wait);
        push(sim::cmd::DeleteOwner{id, bridge::insert_mode(ACTION_APPEND)});
    } else {
        push(sim::cmd::DeleteOwner{id, bridge::insert_mode(mode)});
        push(wait);
    }
}

// An action that does nothing: with ACTION_NEWLIST it stops what the object was doing.
void GameObject::PushActionNOP(ActionInsertMode mode) {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        push(sim::cmd::Wait{id, 0.0f, bridge::insert_mode(mode)});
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
    return m && (m->speed != 0 || (!m->actions.empty() && (m->actions.front().type == sim::Action::Type::Move ||
                                                            m->actions.front().type == sim::Action::Type::Fly ||
                                                            m->actions.front().type == sim::Action::Type::FollowPath)));
}

bool GameObject::HasAnyAction() const {
    const sim::Mover* m = mover_of(*this);
    return m && !m->actions.empty();
}

int GameObject::GetNumActions() const {
    const sim::Mover* m = mover_of(*this);
    return m ? static_cast<int>(m->actions.size()) : 0;
}

bool GameObject::IsCurrentAction(const char* name) const {
    const sim::Mover* m = mover_of(*this);
    return m && name && !m->actions.empty() && bridge::equal_ci(action_class(m->actions.front()), name);
}

// --- Person ------------------------------------------------------------------

int Person::GetEnteredCarID() const {
    const sim::Mover* m = mover_of(*this);
    return m && m->vehicle ? static_cast<int>(m->vehicle.value) : -1;
}

int Person::GetEnteredHouseID() const {
    const sim::Mover* m = mover_of(*this);
    return m && m->house ? static_cast<int>(m->house.value) : -1;
}

// --- Vehicle -----------------------------------------------------------------

VehicleType Vehicle::GetVehicleType() const {
    sim::ObjectId id;
    sim::Simulation* s = bound(*this, id);
    const model::UnitPrototype* u = s && is_kind(*s, id, sim::ObjectKind::Vehicle) ? s->unit(id) : nullptr;
    return u ? static_cast<VehicleType>(u->type) : VT_NOSQUAD;
}

bool Vehicle::IsOnGround() const {
    const sim::Mover* m = mover_of(*this);
    return !m || !m->airborne;
}

int Vehicle::GetNumPassengers() const {
    const sim::Mover* m = mover_of(*this);
    return m ? static_cast<int>(m->passengers.size()) : 0;
}

PersonList Vehicle::GetPassengers() const {
    const sim::Mover* m = mover_of(*this);
    return make_person_list(m ? person_items(m->passengers) : std::vector<bridge::HandleItem>{});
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

// --- PersonList --------------------------------------------------------------

PersonList::PersonList() = default;

PersonList::PersonList(const char* name) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !name) {
        return;
    }
    std::vector<bridge::HandleItem> items;
    for (std::uint32_t slot = 0; slot < s->world().size(); ++slot) {
        if (s->world().kind(slot) == sim::ObjectKind::Person && bridge::equal_ci(s->world().name(slot), name)) {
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
    for (std::uint32_t slot = 0; slot < s->world().size(); ++slot) {
        if (s->world().kind(slot) == sim::ObjectKind::Vehicle &&
            bridge::equal_ci(s->world().name(slot), name)) {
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
        const model::UnitPrototype* u = s->unit(id);
        const int vt = u ? static_cast<int>(u->type) : static_cast<int>(VT_NOSQUAD);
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
    if (!items || index < 0 || static_cast<std::size_t>(index) >= items->size()) {
        return bridge::borrow_vehicle(sim::kNoObject);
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
// (Game::GetCommandPos); a click on an open house with an entrance means inside it.
MoveResult Commands::CheckMoveConditions(GameObject* caller, Actor* target, int) {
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
        return mr;
    }
    const oe::Vec3 here = world_pos(*s, cid);
    const sim::ObjectId tid = bridge::valid_ptr(target) ? bridge::as_object(*target) : sim::kNoObject;
    sim::ObjectId into = tid && is_kind(*s, tid, sim::ObjectKind::OpenHouse) ? tid : sim::kNoObject;
    std::optional<oe::Vec3> into_door;
    if (into) {
        into_door = s->door_point(into, model::DoorUse::None, here, true, kDoorGap);
        if (!into_door) {
            into = sim::kNoObject; // no entrance: walk up to it
        }
    }
    const sim::ObjectId from = m->house;
    if (into == from) {
        return mr; // within one house, or outside
    }
    if (from) {
        const auto out_door = s->door_point(from, model::DoorUse::None, here, true, -kDoorGap);
        mr.Intermediate1 = bridge::vec_to_legacy(out_door.value_or(here));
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
