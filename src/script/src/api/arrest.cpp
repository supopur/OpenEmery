// Arresting and linking persons (Stage S4, docs/legacy/scripts.md chain 5). An arrested
// person is held by the officer and copies its position and rotation at a fixed offset
// (docs/legacy/behaviour.md). Queries read sim::PersonSystem; actions become sim commands.
#include "api/bridge.hpp"

#include "legacy_api.hpp"

namespace oe::legacy_api {
namespace {

const sim::PersonState* state_of(const Actor& a) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(a);
    return s && id ? s->persons().find(id) : nullptr;
}

sim::ObjectId target_id(const Actor* a) {
    return bridge::valid_ptr(a) ? bridge::as_object(*a) : sim::kNoObject;
}

} // namespace

// --- Person: queries -------------------------------------------------------------

// The person this one holds (an arrest or a link), not one it carries.
bool Person::IsLinkedWithPerson() const {
    const sim::PersonState* p = state_of(*this);
    if (!p) {
        return false;
    }
    if (p->leading) {
        return true;
    }
    const sim::Simulation* s = bridge::simulation();
    if (!s) {
        return false;
    }
    for (const sim::Mover& m : s->world().movers()) {
        if (m.linked == p->id) {
            return true;
        }
    }
    return false;
}

bool Person::IsLinkedWithContaminatedPerson() const {
    sim::Simulation* s = bridge::simulation();
    const sim::PersonState* p = state_of(*this);
    const sim::PersonState* t = s && p && p->leading ? s->persons().find(p->leading) : nullptr;
    return t && t->contamination != 0;
}

PersonState Person::GetState() const {
    const sim::PersonState* p = state_of(*this);
    if (!p) {
        return PERSONSTATE_NORMAL;
    }
    if (p->comatose()) return PERSONSTATE_COMATOSE;
    if (p->dead) return PERSONSTATE_DEAD;
    // A drowning person counts as injured: IsInjured() is GetState() > 0 in the
    // original, and the Lift scripts ask it before they look for a diver.
    return p->injured || p->drowning() ? PERSONSTATE_INJURED : PERSONSTATE_NORMAL;
}

// True while this person is arrested and not released (also inside the police car).
bool Person::IsArrested() const {
    const sim::PersonState* p = state_of(*this);
    return p && p->arrested;
}

// The person this officer holds, or an invalid one.
Person Person::GetArrested() const {
    Person out;
    if (const sim::PersonState* p = state_of(*this); p && p->leading) {
        out.oe_id_ = p->leading.value;
        out.oe_kind_ = bridge::kObject;
    }
    return out;
}

// -1 without one (like GetEnteredCarID).
int Person::GetArrestedID() {
    const sim::PersonState* p = state_of(*this);
    return p && p->leading ? static_cast<int>(p->leading.value) : -1;
}

// --- Actions -----------------------------------------------------------------------

// `fight` (the base game sets it for gangsters) is passed on; by default the arrest still just
// happens, as play observation of the original says (sim::ArrestRules::fight_flag_resists).
void GameObject::PushActionArrest(ActionInsertMode mode, Actor* target, bool fight) {
    const sim::ObjectId self = bridge::as_object(*this);
    const sim::ObjectId tid = target_id(target);
    if (self && tid) {
        bridge::execute(sim::cmd::Arrest{self, tid, false, bridge::insert_mode(mode), fight});
    }
}

void GameObject::PushActionRelease(ActionInsertMode mode) {
    if (const sim::ObjectId self = bridge::as_object(*this)) {
        bridge::execute(sim::cmd::Release{self, bridge::insert_mode(mode)});
    }
}

// Links the person to the caller without arresting it (scripted scenes).
void GameObject::PushActionLinkPerson(ActionInsertMode mode, Person* person) {
    const sim::ObjectId self = bridge::as_object(*this);
    const sim::ObjectId tid = target_id(person);
    if (self && tid) {
        bridge::execute(sim::cmd::Arrest{self, tid, true, bridge::insert_mode(mode)});
    }
}

// **likely**: the base game uses it on a vehicle to unstrap a stretcher (UnfastenPerson);
// stretchers are not modelled, so only a person caller does something: it lets go.
void GameObject::PushActionUnfastenPerson(ActionInsertMode mode) {
    const sim::ObjectId self = bridge::as_object(*this);
    sim::Simulation* s = bridge::simulation();
    if (self && s && s->persons().find(self)) {
        bridge::execute(sim::cmd::Release{self, bridge::insert_mode(mode), true});
    }
}

} // namespace oe::legacy_api
