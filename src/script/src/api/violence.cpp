// Violence: weapons, shots, fists, thrown things, aiming (docs/legacy/scripts.md, "Gangsters";
// docs/sim.md, "Violence"). Every action becomes a sim command; the settings change the
// object's combat state (sim::World::combat); queries read the simulation. Nothing is kept here.
#include "api/bridge.hpp"

#include "legacy_api.hpp"

#include <cmath>

namespace oe::legacy_api {
namespace {


sim::ObjectId target_id(Actor* target) {
    return bridge::valid_ptr(target) ? bridge::as_object(*target) : sim::kNoObject;
}

void set_combat(const Actor& a, sim::CombatValue what, float value, sim::ObjectId target = sim::kNoObject) {
    if (const sim::ObjectId id = bridge::as_object(a); id && std::isfinite(value)) {
        bridge::execute(sim::cmd::SetCombat{id, what, value, target});
    }
}

void throw_at(const GameObject& who, ActionInsertMode mode, const Vector& at, sim::ThrowKind kind, float power,
              float radius) {
    if (const sim::ObjectId id = bridge::as_object(who)) {
        bridge::execute(sim::cmd::ThrowAction{id, bridge::vec_from_legacy(at), kind,
                                              std::isfinite(power) ? power : 0.0f,
                                              std::isfinite(radius) ? radius : 0.0f, bridge::insert_mode(mode)});
    }
}

} // namespace

// --- GameObject: actions -----------------------------------------------------------

void GameObject::PushActionEquipWeapon(ActionInsertMode mode, bool draw) {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        bridge::execute(sim::cmd::EquipWeapon{id, draw, bridge::insert_mode(mode)});
    }
}

void GameObject::PushActionShoot(ActionInsertMode mode, Actor* target) {
    const sim::ObjectId id = bridge::as_object(*this), tid = target_id(target);
    if (id && tid) {
        bridge::execute(sim::cmd::Shoot{id, tid, bridge::insert_mode(mode)});
    }
}

// The target by its ID (**likely**: what GetID returns).
void GameObject::PushActionShoot(ActionInsertMode mode, int target) {
    const sim::ObjectId id = bridge::as_object(*this);
    if (id && target > 0) {
        bridge::execute(sim::cmd::Shoot{id, sim::ObjectId{static_cast<std::uint32_t>(target)},
                                        bridge::insert_mode(mode)});
    }
}

// The bool: fight to the end, until the opponent is down (**likely**; without it a few rounds).
void GameObject::PushActionFistFight(ActionInsertMode mode, Actor* target, bool to_the_end) {
    const sim::ObjectId id = bridge::as_object(*this), tid = target_id(target);
    if (id && tid) {
        bridge::execute(sim::cmd::FistFight{id, tid, to_the_end, bridge::insert_mode(mode)});
    }
}

// What a person throws with PushActionThrow is the flash grenade it holds (Throw.script).
void GameObject::PushActionThrow(ActionInsertMode mode, const Vector& at) {
    throw_at(*this, mode, at, sim::ThrowKind::Grenade, 0, 0);
}

// The float is the stone's damage (**likely**).
void GameObject::PushActionThrowStone(ActionInsertMode mode, const Vector& at, float power) {
    throw_at(*this, mode, at, sim::ThrowKind::Stone, power, 0);
}

// The floats are the molotov's power (the heat it adds, 1000 to 150000 in the scripts) and the
// radius of its fire in world units (**likely**).
void GameObject::PushActionThrowMolotov(ActionInsertMode mode, const Vector& at, float power, float radius) {
    throw_at(*this, mode, at, sim::ThrowKind::Molotov, power, radius);
}

void GameObject::PushActionPrepareAim(ActionInsertMode mode) {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        bridge::execute(sim::cmd::AimAction{id, false, bridge::insert_mode(mode)});
    }
}

void GameObject::PushActionAimEnd(ActionInsertMode mode) {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        bridge::execute(sim::cmd::AimAction{id, true, bridge::insert_mode(mode)});
    }
}

bool GameObject::IsAiming() const {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(*this);
    return s && id && s->is_aiming(id);
}

// --- Person: settings and queries ----------------------------------------------------

int Person::GetAimTargetID() const {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(*this);
    const sim::ObjectId t = s && id ? s->aim_target(id) : sim::kNoObject;
    return t ? static_cast<int>(t.value) : -1;
}

void Person::SetShootRange(float metres) {
    if (GetRole() == ROLE_GANGSTER) {
        set_combat(*this, sim::CombatValue::Range, metres * bridge::kShootRangeScale);
    }
}

void Person::SetShootPower(float power) {
    if (GetRole() == ROLE_GANGSTER) set_combat(*this, sim::CombatValue::Power, power);
}

// The interval between shots in milliseconds (GUARDS_SHOOT_FREQUENCY = 2000 in mission 6).
void Person::SetShootFrequency(float milliseconds) {
    if (GetRole() == ROLE_GANGSTER) {
        set_combat(*this, sim::CombatValue::Interval, std::trunc(milliseconds) / 1000.0f);
    }
}

void Person::SetStoneThrowLifeDuration(float seconds) {
    set_combat(*this, sim::CombatValue::StoneLife, seconds);
}

void Person::SetPrimaryTarget(GameObject* target) {
    set_combat(*this, sim::CombatValue::PrimaryTarget, 0, target_id(target));
}

void Person::SetShootAtPsychologist(bool on) {
    set_combat(*this, sim::CombatValue::ShootAtPsychologist, on ? 1.0f : 0.0f);
}

void Person::EnableAutoTarget(bool on) {
    set_combat(*this, sim::CombatValue::AutoTarget, on ? 1.0f : 0.0f);
}

// On the way in, `pos` is where the throw goes; if the person must come closer first, it gets
// the place to stand and the call is true (Throw.script walks there, then throws).
bool Person::GetThrowPosition(Vector& pos) const {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(*this);
    if (!s || !id) {
        return false;
    }
    if (const auto spot = s->throw_position(id, bridge::vec_from_legacy(pos))) {
        pos = bridge::vec_to_legacy(*spot);
        return true;
    }
    return false;
}

bool Person::GetThrowPosition(float& x, float& y, float& z) {
    Vector v(x, y, z);
    if (!static_cast<const Person*>(this)->GetThrowPosition(v)) {
        return false;
    }
    x = v.x;
    y = v.y;
    z = v.z;
    return true;
}

// --- Vehicle -----------------------------------------------------------------------

void Vehicle::EnableAutoTarget(bool on) {
    set_combat(*this, sim::CombatValue::AutoTarget, on ? 1.0f : 0.0f);
}

// A getaway car gets a rifle for its crew to shoot with; false if it has one (or is not a car).
bool Vehicle::AddRifleToGetawayCar() {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(*this);
    const std::uint32_t slot = (s && id) ? s->world().slot(id) : sim::World::kNoSlot;
    if (slot == sim::World::kNoSlot || s->world().kind(slot) != sim::ObjectKind::Vehicle ||
        s->world().combat(id).has_rifle) {
        return false;
    }
    set_combat(*this, sim::CombatValue::Rifle, 1);
    return true;
}

// Whether the car fires by itself (on by default once it has a rifle). The result is true if the
// car has a rifle, so that the setting applies (**likely**).
bool Vehicle::SetAutoShoot(bool on) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(*this);
    if (!s || !id) {
        return false;
    }
    set_combat(*this, sim::CombatValue::AutoShoot, on ? 1.0f : 0.0f);
    return s->world().combat(id).has_rifle;
}

// The getaway car fires while driving. Leave the movement queue
// alone and prefer the requested target within the supplied range.
void Vehicle::ShootOutOfGetawayCar(GameObject* target, float range) {
    const auto id = target_id(target);
    if (!id || !std::isfinite(range) || range <= 0 || !bridge::is_kind(*this, sim::ObjectKind::Vehicle)) return;
    set_combat(*this, sim::CombatValue::PrimaryTarget, 0, id);
    set_combat(*this, sim::CombatValue::Range, range);
}

bool Vehicle::GetAutoShoot() const {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(*this);
    if (!s || !id) {
        return false;
    }
    const sim::CombatState& c = s->world().combat(id);
    return c.has_rifle && c.auto_shoot;
}

} // namespace oe::legacy_api
