// Behaviour, fleeing and nearby squads of persons (docs/sim.md, "Behaviour and fleeing";
// docs/legacy/behaviour.md). Queries read sim::PersonState and the world; changes are sim commands.
#include "api/bridge.hpp"

#include "legacy_api.hpp"

#include <cmath>

namespace oe::legacy_api {
namespace {

const sim::PersonState* state_of(const Actor& a) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(a);
    return s && id ? s->persons().find(id) : nullptr;
}

void set(const Actor& a, sim::cmd::BehaviourSetting what, float value = 0, bool flag = false,
         const char* text = nullptr) {
    if (const sim::ObjectId id = bridge::as_object(a); id && std::isfinite(value)) {
        bridge::execute(sim::cmd::SetPersonBehaviour{id, what, value, flag, text ? text : ""});
    }
}

// Highest PersonBehaviour number that makes sense for a role (the enum numbers per role overlap).
int max_behaviour(sim::PersonRole role) {
    switch (role) {
    case sim::PersonRole::Civilian: return 6;
    case sim::PersonRole::Squad: return 4;
    case sim::PersonRole::Gangster: return 9;
    default: return 12;
    }
}

// True if a person of the squad (not inside a vehicle) is within `range` of `self`.
bool squad_near(const Person& self, float range, int squad_type) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId me = bridge::as_object(self);
    if (!s || !me || !(range >= 0)) {
        return false;
    }
    const sim::World& w = s->world();
    const std::uint32_t slot = w.slot(me);
    if (slot == sim::World::kNoSlot) {
        return false;
    }
    const oe::Vec3 at = w.position(slot);
    for (const sim::PersonState& p : s->persons().all()) {
        if (p.id == me || p.role != sim::PersonRole::Squad || p.dead || (squad_type && p.squad_type != squad_type)) {
            continue;
        }
        const sim::Mover* m = w.mover(p.id);
        if (!m || m->vehicle) {
            continue;
        }
        const oe::Vec3 d = w.position(m->slot);
        if (std::hypot(d.x - at.x, d.y - at.y) <= range) {
            return true;
        }
    }
    return false;
}

} // namespace

bool Person::SetBehaviour(PersonBehaviour behaviour) {
    const sim::PersonState* p = state_of(*this);
    const int b = static_cast<int>(behaviour);
    if (!p || b < 0 || b > max_behaviour(p->role)) {
        return false;
    }
    set(*this, sim::cmd::BehaviourSetting::Behaviour, static_cast<float>(b));
    return true;
}

PersonBehaviour Person::GetBehaviour() const {
    const sim::PersonState* p = state_of(*this);
    return static_cast<PersonBehaviour>(p ? p->behaviour : 0);
}

void Person::SetFleeing(bool fleeing, bool panic) {
    set(*this, sim::cmd::BehaviourSetting::Fleeing, panic ? 1.0f : 0.0f, fleeing);
}

bool Person::IsFleeing() const {
    const sim::PersonState* p = state_of(*this);
    return p && p->fleeing;
}

void Person::SetEscapePath(const char* path) {
    set(*this, sim::cmd::BehaviourSetting::EscapePath, 0, false, path);
}

void Person::SetStandardPath(const char* path) {
    set(*this, sim::cmd::BehaviourSetting::StandardPath, 0, false, path);
}

void Person::SetCivilsFleeing(bool fleeing) {
    set(*this, sim::cmd::BehaviourSetting::CivilsFleeing, 0, fleeing);
}

void Person::SetCivilsFleeRange(float range) {
    set(*this, sim::cmd::BehaviourSetting::CivilsFleeRange, range);
}

void Person::SetNeverResort(bool never) {
    set(*this, sim::cmd::BehaviourSetting::NeverResort, 0, never);
}

bool Person::GetNeverResort() const {
    const sim::PersonState* p = state_of(*this);
    return p && p->never_resort;
}

bool Person::IsResorting() const {
    const sim::PersonState* p = state_of(*this);
    return p && p->resorting;
}

void Person::StopMovement() {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        bridge::execute(sim::cmd::StopMovement{id});
    }
}

bool Person::SetEnteredHouseID(int house) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !state_of(*this)) {
        return false;
    }
    if (house > 0) {
        const std::uint32_t hs = s->world().slot(sim::ObjectId{static_cast<std::uint32_t>(house)});
        if (hs == sim::World::kNoSlot) {
            return false;
        }
        const sim::ObjectKind k = s->world().kind(hs);
        if (k != sim::ObjectKind::House && k != sim::ObjectKind::OpenHouse) {
            return false;
        }
    }
    const auto id = house > 0 ? sim::ObjectId{static_cast<std::uint32_t>(house)} : sim::kNoObject;
    bridge::execute(sim::cmd::SetPersonBehaviour{bridge::as_object(*this),
                                                sim::cmd::BehaviourSetting::EnteredHouse, 0, false, {}, id});
    return true;
}

void Person::SetIdleAnimation() {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        // Let the current equipment select the idle, also after a later equipment change.
        bridge::execute(sim::cmd::SwitchAnim{id, {}, sim::ActionInsert::Insert});
    }
}

void Person::SetInjuredAnimation() {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        bridge::execute(sim::cmd::SwitchAnim{id, "layingwounded01", sim::ActionInsert::Insert});
    }
}

bool Person::IsSquadInRange(float range) const {
    return squad_near(*this, range, 0);
}

bool Person::IsPoliceSquadInRange(float range) const {
    return squad_near(*this, range, 2);
}

bool Person::IsSquadCarInRange(float range) const {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId me = bridge::as_object(*this);
    if (!s || !me || !(range >= 0)) {
        return false;
    }
    const sim::World& w = s->world();
    const std::uint32_t slot = w.slot(me);
    if (slot == sim::World::kNoSlot) {
        return false;
    }
    const oe::Vec3 at = w.position(slot);
    for (const sim::Mover& v : w.movers()) {
        // A vehicle the players command (not traffic).
        const std::uint32_t f = w.flags(v.slot);
        if (!v.vehicle_like() || !(f & sim::kCommandable) || (f & (sim::kTraffic | sim::kHidden))) {
            continue;
        }
        const oe::Vec3 d = w.position(v.slot);
        if (std::hypot(d.x - at.x, d.y - at.y) <= range) {
            return true;
        }
    }
    return false;
}

} // namespace oe::legacy_api
