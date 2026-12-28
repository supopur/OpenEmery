// Police, evacuation and carrying actions (Stage S4): halting and redirecting traffic, talking to
// people, sending people away, hoisting people, tags, picking up and dropping objects. Every
// action becomes a sim::cmd::PushOrder; queries read sim::World (docs/sim.md "Police orders").
#include "api/bridge.hpp"

#include "legacy_api.hpp"

#include <algorithm>
#include <cmath>
#include <tuple>

namespace oe::legacy_api {
namespace {

using sim::OrderKind;

sim::ObjectId target_id(const Actor* target) {
    return bridge::valid_ptr(target) ? bridge::as_object(*target) : sim::kNoObject;
}

void push_order(const Actor& self, ActionInsertMode mode, OrderKind kind, sim::ObjectId target = sim::kNoObject,
                oe::Vec3 point = {}, float value = 0, std::uint32_t halt_type = 0, bool a = false, bool b = false,
                const char* text = nullptr) {
    const sim::ObjectId id = bridge::as_object(self);
    if (!id) {
        return;
    }
    sim::cmd::PushOrder c;
    c.object = id;
    c.kind = kind;
    c.target = target;
    c.point = point;
    c.value = value;
    c.halt_type = halt_type;
    c.flag_a = a;
    c.flag_b = b;
    if (text) {
        c.text = text;
    }
    c.insert = bridge::insert_mode(mode);
    bridge::execute(std::move(c));
}

const sim::Mover* mover_of(const Actor& a) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(a);
    return s && id ? s->world().mover(id) : nullptr;
}

const sim::PersonState* person_of(const Actor& a) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(a);
    return s && id ? s->persons().find(id) : nullptr;
}

} // namespace

// --- GameObject: police and evacuation ------------------------------------------

// Stops nearby civilians, approaching vehicles or both within `radius` until another order replaces it
// (the Stop command pushes a tag with NEWLIST).
void GameObject::PushActionHalt(ActionInsertMode mode, float radius, HaltType type) {
    const int t = static_cast<int>(type);
    if (std::isfinite(radius) && t >= 0 && t <= 2) {
        push_order(*this, mode, OrderKind::Halt, sim::kNoObject, {}, radius, static_cast<std::uint32_t>(t));
    }
}

// Turns approaching traffic back until another order replaces it.
void GameObject::PushActionRedirect(ActionInsertMode mode) {
    push_order(*this, mode, OrderKind::Redirect);
}

// **likely**: lets a stopped vehicle go and sends it back the way it came. The two flags (3.script
// passes true, true) are kept but not used.
void GameObject::PushActionRedirectCar(ActionInsertMode mode, bool a, bool b) {
    push_order(*this, mode, OrderKind::RedirectCar, sim::kNoObject, {}, 0, 0, a, b);
}

void GameObject::PushActionNegotiate(ActionInsertMode mode, Actor* target) {
    if (const sim::ObjectId t = target_id(target)) {
        push_order(*this, mode, OrderKind::Negotiate, t);
    }
}

void GameObject::PushActionAskPerson(ActionInsertMode mode, Actor* target) {
    // Reject a non-person before NEWLIST could discard the caller's current orders.
    if (bridge::valid_ptr(target) && person_of(*target))
        push_order(*this, mode, OrderKind::AskPerson, target_id(target));
}

void GameObject::PushActionRepair(ActionInsertMode mode, Actor* target) {
    if (const sim::ObjectId t = target_id(target)) {
        push_order(*this, mode, OrderKind::Repair, t);
    }
}

// A person walks up to the object and uses it (**likely**: nothing more happens by itself,
// the mission script reacts to the action).
void GameObject::PushActionUse(ActionInsertMode mode, Actor* target) {
    if (const sim::ObjectId t = target_id(target)) {
        push_order(*this, mode, OrderKind::Use, t);
    }
}

// A vehicle chases the target (sim "Pursuits"). **likely**: a person walks after it until within
// the first distance (at least a body's reach); the second distance is not used.
void GameObject::PushActionMoveFollow(ActionInsertMode mode, Actor* target, float distance, float) {
    const sim::ObjectId t = target_id(target);
    if (!t || !std::isfinite(distance)) {
        return;
    }
    if (const sim::Mover* m = mover_of(*this); m && m->vehicle_like()) {
        bridge::execute(sim::cmd::Pursue{bridge::as_object(*this), t, bridge::insert_mode(mode)});
    } else {
        push_order(*this, mode, OrderKind::Follow, t, {}, distance);
    }
}

void GameObject::PushActionScoutHouse(ActionInsertMode mode, Actor* house) {
    if (const sim::ObjectId target = target_id(house)) {
        push_order(*this, mode, OrderKind::ScoutHouse, target);
    }
}

void GameObject::PushActionScoutArea(ActionInsertMode mode) {
    push_order(*this, mode, OrderKind::ScoutHouse); // no house selects the area scan
}

// Civilians within `radius` of the point run away from it.
void GameObject::PushActionSendPeople(ActionInsertMode mode, float radius, const Vector& point) {
    if (std::isfinite(radius) && radius >= 0) {
        push_order(*this, mode, OrderKind::SendPeople, sim::kNoObject, bridge::vec_from_legacy(point), radius);
    }
}

// A flying unit takes the civilians of the house (NULL: those around it) aboard.
void GameObject::PushActionEvacuate(ActionInsertMode mode, Actor* house) {
    push_order(*this, mode, OrderKind::Evacuate, target_id(house));
}

void GameObject::PushActionEvacuatePerson(ActionInsertMode mode, Actor* person) {
    if (const sim::ObjectId t = target_id(person)) {
        push_order(*this, mode, OrderKind::EvacuatePerson, t);
    }
}

// Reports the tag as event::ActionTag when the action is reached. The mission's OnActionTag
// hook does not exist yet: the event is all there is.
void GameObject::PushActionTag(ActionInsertMode mode, const char* tag) {
    if (tag && std::char_traits<char>::length(tag) < 256) {
        push_order(*this, mode, OrderKind::Tag, sim::kNoObject, {}, 0, 0, false, false, tag);
    }
}

// --- GameObject: carrying -----------------------------------------------------------

void GameObject::PushActionPickUp(ActionInsertMode mode, Actor* target) {
    if (const sim::ObjectId t = target_id(target)) {
        push_order(*this, mode, OrderKind::PickUp, t);
    }
}

void GameObject::PushActionRiotPickUp(ActionInsertMode mode, Actor* target) {
    PushActionPickUp(mode, target);
}

void GameObject::PushActionDrop(ActionInsertMode mode) {
    push_order(*this, mode, OrderKind::Drop);
}

// Objects picked up (not persons carried: Person::IsCarryingPerson).
GameObjectList GameObject::GetCarriedObjects() {
    std::vector<bridge::HandleItem> items;
    if (const sim::Mover* m = mover_of(*this)) {
        for (const sim::ObjectId id : m->carried_objects) {
            items.push_back({bridge::kObject, id.value});
        }
    }
    GameObjectList l;
    std::tie(l.oe_list_id_, l.oe_list_gen_) = bridge::alloc_list(std::move(items));
    return l;
}

bool GameObject::IsCarryingObjects() const {
    const sim::Mover* m = mover_of(*this);
    return m && !m->carried_objects.empty();
}

bool GameObject::IsRoadblock() const {
    const sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(*this);
    return s && id && s->is_roadblock(id);
}

namespace Game {

bool ExistsInstalledRoadblock() {
    const auto* s = bridge::simulation();
    return s && s->mission_counter_positive("Installed Roadblocks");
}

} // namespace Game

// --- Vehicle, Person -------------------------------------------------------------------

// Set while an officer holds the vehicle or a requested diversion is blocked.
bool Vehicle::WasStoppedByRoadblock() const {
    const sim::Mover* m = mover_of(*this);
    return m && m->stopped_by_roadblock;
}

void Vehicle::SetVehicleRole(VehicleType type) {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        bridge::execute(sim::cmd::SetVehicleRole{id, static_cast<std::int32_t>(type)});
    }
}

void Person::SetDisableGangsterSymbol(bool disable) {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        bridge::execute(sim::cmd::SetPersonValue{id, sim::PersonValue::GangsterSymbolDisabled, disable ? 1.0f : 0.0f});
    }
}

bool Person::GetDisableGangsterSymbol() {
    const sim::PersonState* p = person_of(*this);
    return p && p->gangster_symbol_disabled;
}

} // namespace oe::legacy_api

namespace oe::legacy_api::OEPolice {

// Appended, so a script can have the car wait first.
bool Escape(GameObject* car, float seconds) {
    if (!bridge::valid_ptr(car) || !std::isfinite(seconds) || seconds < 0.0f) {
        return false;
    }
    const sim::ObjectId id = bridge::as_object(*car);
    return id && bridge::try_execute(sim::cmd::Escape{id, seconds, sim::ActionInsert::Append});
}

// A ballistic vest: the share (0..1) of a torso hit's damage it stops; 0 takes it off
// (docs/sim.md "Violence").
bool SetVest(Person* person, float protection) {
    if (!bridge::valid_ptr(person) || !std::isfinite(protection)) {
        return false;
    }
    const sim::ObjectId id = bridge::as_object(*person);
    return id && person_of(*person) &&
           bridge::try_execute(sim::cmd::SetPersonValue{id, sim::PersonValue::Vest, std::clamp(protection, 0.0f, 1.0f)});
}

float GetVest(Person* person) {
    const sim::PersonState* p = bridge::valid_ptr(person) ? person_of(*person) : nullptr;
    return p ? p->vest : 0.0f;
}

// Which long gun the person's EQUIP_RIFLE is: OEPolice::LONGGUN_RIFLE (a marksman's rifle, the
// default, aimed kneeling), LONGGUN_SMG (a submachine gun) or LONGGUN_CARBINE (a light assault rifle
// such as the G36; shoots as the rifle). The light ones aim standing. Not the model.
bool SetLongGun(Person* person, int kind) {
    if (!bridge::valid_ptr(person)) {
        return false;
    }
    const sim::ObjectId id = bridge::as_object(*person);
    const float value = static_cast<float>(std::clamp(kind, 0, 2));
    return id && person_of(*person) &&
           bridge::try_execute(sim::cmd::SetPersonValue{id, sim::PersonValue::LongGun, value});
}

int GetLongGun(Person* person) {
    const sim::PersonState* p = bridge::valid_ptr(person) ? person_of(*person) : nullptr;
    return p ? static_cast<int>(p->long_gun) : 0;
}

// Health per second the person loses to a gunshot wound (life while injured); 0 stops it.
bool SetBleeding(Person* person, float per_second) {
    if (!bridge::valid_ptr(person) || !std::isfinite(per_second)) {
        return false;
    }
    const sim::ObjectId id = bridge::as_object(*person);
    return id && person_of(*person) &&
           bridge::try_execute(sim::cmd::SetPersonValue{id, sim::PersonValue::Bleeding, std::max(0.0f, per_second)});
}

float GetBleeding(Person* person) {
    const sim::PersonState* p = bridge::valid_ptr(person) ? person_of(*person) : nullptr;
    return p ? p->bleeding : 0.0f;
}

// --- Arrests and fights (docs/sim.md "Arrests and fights", docs/modding/openemery-api.md) ---------

namespace {

sim::ObjectId person_id(GameObject* person) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::valid_ptr(person) ? bridge::as_object(*person) : sim::kNoObject;
    return s && id && s->persons().find(id) ? id : sim::kNoObject;
}

const sim::PersonState* person_state(GameObject* person) {
    const sim::ObjectId id = person_id(person);
    return id ? bridge::simulation()->persons().find(id) : nullptr;
}

bool set_arrest(GameObject* person, sim::ArrestValue what, float value) {
    const sim::ObjectId id = person_id(person);
    return id && bridge::try_execute(sim::cmd::SetArrestValue{id, what, value});
}

} // namespace

// `modes`: RESIST_* bits it picks from when it resists (0 or RESIST_ANY: any).
bool SetArrestResistance(GameObject* person, float chance, int modes) {
    if (!std::isfinite(chance)) {
        return false;
    }
    const bool chance_set = set_arrest(person, sim::ArrestValue::ResistChance, chance);
    const bool modes_set =
        set_arrest(person, sim::ArrestValue::ResistModes, static_cast<float>(modes & sim::kResistAny));
    return chance_set && modes_set;
}

float GetArrestResistance(GameObject* person) {
    const sim::PersonState* p = person_state(person);
    return p ? p->resist_chance : 0.0f;
}

// ARREST_*: what it does at its next arrest, whatever its chance says (ARREST_ROLL: the chance again).
bool SetArrestOutcome(GameObject* person, int outcome) {
    return set_arrest(person, sim::ArrestValue::NextOutcome, static_cast<float>(outcome));
}

// An officer is walking up to arrest it or taking hold of it (not yet leading it).
bool IsBeingArrested(GameObject* person) {
    const sim::ObjectId id = person_id(person);
    return id && bridge::simulation()->arresting_officer(id);
}

// That officer, or an invalid object.
GameObject* GetArrestingOfficer(GameObject* person) {
    const sim::ObjectId id = person_id(person);
    return bridge::borrow_game_object(id ? bridge::simulation()->arresting_officer(id) : sim::kNoObject);
}

// Hands up for `seconds`: it drops what it does and is arrested without resisting; 0 ends it.
bool GiveUp(GameObject* person, float seconds) {
    const sim::PersonState* p = person_state(person);
    if (!p || (seconds > 0 && p->injured)) { // the injured cannot put their hands up
        return false;
    }
    return set_arrest(person, sim::ArrestValue::GiveUp, std::max(0.0f, seconds));
}

bool HasGivenUp(GameObject* person) {
    const sim::PersonState* p = person_state(person);
    return p && p->gave_up > 0;
}

// STRUGGLE_*: what it does in an arrest or a fist fight now.
int GetStruggle(GameObject* person) {
    const sim::ObjectId id = person_id(person);
    return id ? static_cast<int>(bridge::simulation()->struggle_of(id)) : 0;
}

// An Escape is waiting or under way (it is the car's evade action).
bool IsEscaping(GameObject* car) {
    const sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = s && bridge::valid_ptr(car) ? bridge::as_object(*car) : sim::kNoObject;
    const sim::Mover* m = id ? s->world().mover(id) : nullptr;
    return m && std::any_of(m->actions.begin(), m->actions.end(),
                            [](const sim::Action& a) { return a.type == sim::Action::Type::Evade; });
}

// What SetArrestOutcome holds for its next arrest; ARREST_ROLL (0) when nothing does.
int GetArrestOutcome(GameObject* person) {
    const sim::PersonState* p = person_state(person);
    return p ? static_cast<int>(p->next_outcome) : 0;
}

} // namespace oe::legacy_api::OEPolice
