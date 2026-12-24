// Casualties: health, injuries, life, treatment, carrying (docs/legacy/scripts.md, "Engine
// functions to implement first", chain 3; docs/sim.md, "Casualties"). Queries read
// sim::PersonSystem; changes and actions become sim commands.
#include "api/bridge.hpp"
#include "oe/sim/person_presence.hpp"

#include "legacy_api.hpp"

#include <cmath>

namespace oe::legacy_api {
namespace {

const sim::PersonState* state_of(const Actor& a) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(a);
    return s && id ? s->persons().find(id) : nullptr;
}

const sim::Mover* mover_of(sim::ObjectId id) {
    sim::Simulation* s = bridge::simulation();
    return s && id ? s->world().mover(id) : nullptr;
}

sim::InjuryReason reason_of(InjuryReason r) {
    const int v = static_cast<int>(r);
    return v >= 0 && v < sim::kInjuryReasonCount ? static_cast<sim::InjuryReason>(v) : sim::InjuryReason::Unknown;
}

void set_value(const Actor& a, sim::PersonValue what, float value) {
    if (const sim::ObjectId id = bridge::as_object(a); id && std::isfinite(value)) {
        bridge::execute(sim::cmd::SetPersonValue{id, what, value});
    }
}

void contaminate(const Actor& a, ContaminationType type, bool on) {
    const int t = static_cast<int>(type);
    if (const sim::ObjectId id = bridge::as_object(a); id && t >= 0 && t <= 2) {
        bridge::execute(sim::cmd::Contaminate{id, static_cast<sim::cmd::ContaminationKind>(t), on});
    }
}

void contamination_area(const Actor& source, int kind, float radius, sim::cmd::AreaOperation operation) {
    if (kind < 0 || kind > 2 || !std::isfinite(radius) || radius < 0) return;
    if (const auto id = bridge::as_object(source)) {
        bridge::execute(sim::cmd::ContaminationArea{id, static_cast<sim::cmd::ContaminationKind>(kind),
                                                     radius, operation});
    }
}

// Injured persons scripts can still reach: not inside a vehicle and not carried.
bool reachable_casualty(const sim::PersonState& p) {
    const sim::Mover* m = mover_of(p.id);
    return p.injured && !p.carried_by && !(m && m->vehicle);
}

} // namespace

// --- Person: state -------------------------------------------------------------

bool GameObject::HasBlockedPerson() {
    const auto* s = bridge::simulation();
    return s && s->has_blocked_person(bridge::as_object(*this));
}

void GameObject::CheckContamination(int kind, float radius) {
    contamination_area(*this, kind, radius, sim::cmd::AreaOperation::Check);
}

void GameObject::SetContaminationArea(ContaminationType kind, float radius) {
    contamination_area(*this, static_cast<int>(kind), radius, sim::cmd::AreaOperation::Set);
}

void GameObject::RemoveContaminationArea() {
    contamination_area(*this, 0, 0, sim::cmd::AreaOperation::Remove);
}

float Person::GetLife() const {
    const sim::PersonState* p = state_of(*this);
    return p ? p->life : 0.0f;
}

void Person::SetLife(float life) {
    set_value(*this, sim::PersonValue::Life, life);
}

float Person::GetMaxLife() {
    const sim::PersonState* p = state_of(*this);
    return p ? p->max_life : 0.0f;
}

void Person::SetMaxLife(float life) {
    set_value(*this, sim::PersonValue::MaxLife, life);
}

float Person::GetHealth() const {
    const sim::PersonState* p = state_of(*this);
    return p ? p->health : 0.0f;
}

void Person::SetHealth(float health) {
    set_value(*this, sim::PersonValue::Health, health);
}

float Person::GetMaxHealth() const {
    const sim::PersonState* p = state_of(*this);
    return p ? p->max_health : 0.0f;
}

void Person::SetMaxHealth(float health) {
    set_value(*this, sim::PersonValue::MaxHealth, health);
}

void Person::SetInjuredLifeDrain(float drain) {
    set_value(*this, sim::PersonValue::InjuredLifeDrain, drain);
}

float Person::GetInjuredLifeDrain() {
    const sim::PersonState* p = state_of(*this);
    return p ? p->injured_drain : 0.0f;
}

void Person::SetMedicalLifeGain(float gain) {
    set_value(*this, sim::PersonValue::MedicalLifeGain, gain);
}

float Person::GetMedicalLifeGain() {
    const sim::PersonState* p = state_of(*this);
    return p ? p->medical_gain : 0.0f;
}

bool Person::Heal(float amount) {
    const auto* p = state_of(*this);
    if (!p || p->dead || !std::isfinite(amount) || amount < 0) return false;
    const bool injured = p->injured;
    const float before = injured ? p->life : p->health;
    const float limit = injured ? p->max_life : p->max_health;
    if (before >= limit) return false;
    if (amount == 0) return injured;
    bridge::execute(sim::cmd::HealPerson{p->id, amount});
    return injured ? GetLife() < limit : GetHealth() > before;
}

// Likely eligibility for AskPerson. Mission scripts can still veto the order.
bool Person::CanBeAsked() const {
    const auto* p = state_of(*this);
    if (!p || p->role != sim::PersonRole::Civilian || p->rescue_dog || p->injured || p->dead ||
        p->arrested || p->carried_by) {
        return false;
    }
    const auto* m = mover_of(p->id);
    return !m || !m->vehicle;
}

bool Person::IsInjured() const {
    const sim::PersonState* p = state_of(*this);
    // Lift checks IsInjured before it asks whether a diver is needed.
    return p && (p->injured || p->drowning());
}

bool Person::IsDead() const {
    const sim::PersonState* p = state_of(*this);
    return p && p->dead;
}

bool Person::IsWoundedSquad() const {
    const sim::PersonState* p = state_of(*this);
    return p && p->wounded_squad();
}

InjuryReason Person::GetInjuryReason() const {
    const sim::PersonState* p = state_of(*this);
    return p ? static_cast<InjuryReason>(p->reason) : INJUREREASON_UNKNOWN;
}

float Person::GetResistance(InjuryReason reason) const {
    const sim::PersonState* p = state_of(*this);
    const int r = static_cast<int>(reason);
    return p && r >= 0 && r < sim::kInjuryReasonCount ? p->resistance[static_cast<std::size_t>(r)] : 0.0f;
}

bool Person::IsDrowning() const {
    const sim::PersonState* p = state_of(*this);
    return p && p->drowning();
}

bool Person::IsHealing() const {
    // Scripts ask the patient: "is someone treating it already" (heal.script, mission 1).
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(*this);
    return s && id && s->being_treated(id);
}

bool Person::IsBeingHealed() const {
    return IsHealing();
}

bool Person::IsClassified() const {
    const sim::PersonState* p = state_of(*this);
    return p && p->classified;
}

void Person::SetClassified(bool classified) {
    set_value(*this, sim::PersonValue::Classified, classified ? 1.0f : 0.0f);
}

PersonRole Person::GetRole() const {
    const sim::PersonState* p = state_of(*this);
    return p ? static_cast<PersonRole>(p->role) : ROLE_UNKNOWN;
}

void Person::SetRole(PersonRole role) {
    set_value(*this, sim::PersonValue::Role, static_cast<float>(static_cast<int>(role)));
}

bool Person::IsParamedicTeam() const {
    const sim::PersonState* p = state_of(*this);
    return p && p->paramedic_team;
}

bool Person::IsRescueDog() const {
    const sim::PersonState* p = state_of(*this);
    return p && p->rescue_dog;
}

bool Person::IsContaminated() const {
    const sim::PersonState* p = state_of(*this);
    return p && p->contamination != 0;
}

bool Person::IsContaminated(ContaminationType type) const {
    const sim::PersonState* p = state_of(*this);
    const int t = static_cast<int>(type);
    return p && t >= 0 && t <= 2 && (p->contamination & (1u << t)) != 0;
}

// --- Person: carrying ------------------------------------------------------------

bool Person::IsCarryingPerson() const {
    const sim::PersonState* p = state_of(*this);
    return p && p->carrying;
}

bool Person::IsCarryingContaminatedPerson() const {
    sim::Simulation* s = bridge::simulation();
    const sim::PersonState* p = state_of(*this);
    const sim::PersonState* c = s && p && p->carrying ? s->persons().find(p->carrying) : nullptr;
    return c && c->contamination != 0;
}

bool Person::IsCarried() const {
    const sim::PersonState* p = state_of(*this);
    return p && p->carried_by;
}

Person Person::GetCarried() const {
    Person out;
    if (const sim::PersonState* p = state_of(*this); p && p->carrying) {
        out.oe_id_ = p->carrying.value;
        out.oe_kind_ = bridge::kObject;
    }
    return out;
}

bool GameObject::IsCarried() const {
    const sim::PersonState* p = state_of(*this);
    return p && p->carried_by;
}

bool GameObject::IsCarryingAnything() const {
    // A person carried, or objects picked up. Vehicles' loads (towing, cranes) are not modelled yet.
    const sim::PersonState* p = state_of(*this);
    if (p && p->carrying) {
        return true;
    }
    return IsCarryingObjects();
}

// --- Person: changes -------------------------------------------------------------

void Person::Hurt(InjuryReason reason, float amount) {
    if (const sim::ObjectId id = bridge::as_object(*this); id && std::isfinite(amount) && amount > 0) {
        bridge::execute(sim::cmd::HurtPerson{id, reason_of(reason), amount});
    }
}

void Person::Injure(InjuryReason reason, bool) {
    // The bool's meaning is unknown (scripts pass true or a float); it is ignored.
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        bridge::execute(sim::cmd::InjurePerson{id, reason_of(reason)});
    }
}

void Person::Kill(InjuryReason reason) {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        bridge::execute(sim::cmd::KillPerson{id, reason_of(reason)});
    }
}

void Person::Contaminate(ContaminationType type) {
    contaminate(*this, type, true);
}

void Person::Decontaminate(ContaminationType type) {
    contaminate(*this, type, false);
}

void Person::ExposeContamination(ContaminationType type) {
    const int kind = static_cast<int>(type);
    if (const auto id = bridge::as_object(*this); id && kind >= 0 && kind <= 2) {
        bridge::execute(sim::cmd::Expose{id, static_cast<sim::cmd::ContaminationKind>(kind)});
    }
}

// --- Actions -----------------------------------------------------------------------

void GameObject::PushActionContaminationByObject(ActionInsertMode mode, GameObject* source,
                                                 ContaminationType type, float radius) {
    const auto emitter = bridge::as_object(*this);
    const int kind = static_cast<int>(type);
    if (!emitter || kind < 0 || kind > 2 || !std::isfinite(radius) || radius < 0) return;
    const auto id = bridge::valid_ptr(source) ? bridge::as_object(*source) : sim::kNoObject;
    if (source && !id) return;
    bridge::execute(sim::cmd::ContaminationByObject{emitter, id, static_cast<sim::cmd::ContaminationKind>(kind),
                                                    radius, bridge::insert_mode(mode)});
}

void GameObject::PushActionHeal(ActionInsertMode mode, Actor* target, bool keep_alive) {
    const sim::ObjectId self = bridge::as_object(*this);
    const sim::ObjectId tid = bridge::valid_ptr(target) ? bridge::as_object(*target) : sim::kNoObject;
    if (self && tid) {
        bridge::execute(sim::cmd::Heal{self, tid, keep_alive, bridge::insert_mode(mode)});
    }
}

void GameObject::PushActionLift(ActionInsertMode mode, Actor* target) {
    const sim::ObjectId self = bridge::as_object(*this);
    const sim::ObjectId tid = bridge::valid_ptr(target) ? bridge::as_object(*target) : sim::kNoObject;
    if (self && tid) {
        bridge::execute(sim::cmd::Lift{self, tid, bridge::insert_mode(mode)});
    }
}

void GameObject::PushActionUnloadPerson(ActionInsertMode mode) {
    if (const sim::ObjectId self = bridge::as_object(*this)) {
        bridge::execute(sim::cmd::UnloadPerson{self, bridge::insert_mode(mode)});
    }
}

// --- Game ----------------------------------------------------------------------------

namespace Game {

bool ExistsInjuredPerson() {
    sim::Simulation* s = bridge::simulation();
    if (!s) {
        return false;
    }
    for (const sim::PersonState& p : s->persons().all()) {
        if (reachable_casualty(p)) {
            return true;
        }
    }
    return false;
}

bool ExistsNonInjuredPerson() {
    sim::Simulation* s = bridge::simulation();
    if (!s) {
        return false;
    }
    for (const sim::PersonState& p : s->persons().all()) {
        if (!p.injured && p.role != sim::PersonRole::Squad && p.role != sim::PersonRole::Animal) {
            return true;
        }
    }
    return false;
}

bool ExistsDrowningPerson() {
    sim::Simulation* s = bridge::simulation();
    if (!s) {
        return false;
    }
    for (const sim::PersonState& p : s->persons().all()) {
        if (p.drowning() && !p.carried_by) {
            return true;
        }
    }
    return false;
}

bool ExistsWoundedSquad() {
    sim::Simulation* s = bridge::simulation();
    if (!s) {
        return false;
    }
    for (const sim::PersonState& p : s->persons().all()) {
        if (p.wounded_squad()) {
            return true;
        }
    }
    return false;
}

int GetNumInjuredPersonNotOnTransport(bool with_dead) {
    sim::Simulation* s = bridge::simulation();
    if (!s) {
        return 0;
    }
    int n = 0;
    for (const sim::PersonState& p : s->persons().all()) {
        if (!p.injured || (!with_dead && p.dead)) continue;
        const auto& world = s->world();
        const auto slot = world.slot(p.id);
        if (slot == sim::World::kNoSlot) continue;
        const auto* m = world.mover(p.id);
        if (m && m->vehicle) {
            // Being trapped inside a wreck does not count as transport.
            const auto* vehicle = world.mover(m->vehicle);
            if (!vehicle || vehicle->enclosed_person != p.id || sim::in_hidden_wreck(world, *m)) continue;
        } else if ((world.flags(slot) & sim::kHidden) && !p.carried_by && !(m && m->house)) {
            continue;
        }
        ++n;
    }
    return n;
}

} // namespace Game

// --- Model in the right hand -------------------------------------------------

void Person::PlaceObjectInRightHand(const char* model) {
    if (const sim::ObjectId id = bridge::as_object(*this); id && model) {
        bridge::execute(sim::cmd::PlaceInRightHand{id, model});
    }
}

void Person::RemoveObjectInRightHand() {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        bridge::execute(sim::cmd::PlaceInRightHand{id, {}});
    }
}

} // namespace oe::legacy_api
