// Person state set by scripts (resistance, upgrade level, blood puddle, auto heal distance),
// carrying notes, equipment location, rescue dogs and object-flag queries (Stage S4). Queries
// read the simulation; every change is a sim command.
#include "api/bridge.hpp"

#include "legacy_api.hpp"

#include <algorithm>
#include <cmath>

namespace oe::legacy_api {
namespace {

constexpr std::uint32_t kFlagHidden = 8192; // OF_HIDDEN

const sim::PersonState* state_of(const Actor& a) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(a);
    return s && id ? s->persons().find(id) : nullptr;
}

void set_value(const Actor& a, sim::PersonValue what, float value) {
    if (const sim::ObjectId id = bridge::as_object(a); id && state_of(a) && std::isfinite(value)) {
        bridge::execute(sim::cmd::SetPersonValue{id, what, value});
    }
}

// The flags scripts see: the prototype's (or as set), and hidden as the world has it.
std::uint32_t flags_at(const sim::Simulation& s, std::uint32_t slot) {
    const sim::ObjectId id = s.world().id(slot);
    std::uint32_t f = s.object_flags(id);
    if (s.world().flags(slot) & sim::kHidden) {
        f |= kFlagHidden;
    }
    return f;
}

// Objects with all bits of `flag` set; `normal_only` leaves out hidden objects and houses.
int count_with_flag(int flag, bool normal_only) {
    const sim::Simulation* s = bridge::simulation();
    if (!s || flag == 0) {
        return 0;
    }
    const auto bits = static_cast<std::uint32_t>(flag);
    const sim::World& w = s->world();
    int n = 0;
    for (std::uint32_t slot = 0; slot < w.size(); ++slot) {
        if ((flags_at(*s, slot) & bits) != bits) {
            continue;
        }
        if (normal_only && ((w.flags(slot) & sim::kHidden) || w.kind(slot) == sim::ObjectKind::House ||
                            w.kind(slot) == sim::ObjectKind::OpenHouse)) {
            continue;
        }
        ++n;
    }
    return n;
}

} // namespace

// --- Person: state -------------------------------------------------------------

// **likely**: comatose is the state between injured and dead (PERSONSTATE_COMATOSE): injured,
// alive, with less than a fifth of the life left.
bool Person::IsComatose() const {
    const sim::PersonState* p = state_of(*this);
    return p && p->comatose();
}

void Person::SetBloodPuddle(bool on) {
    set_value(*this, sim::PersonValue::BloodPuddle, on ? 1.0f : 0.0f);
}

void Person::Revive() {
    set_value(*this, sim::PersonValue::Revive, 0.0f);
}

bool Person::SetResistance(InjuryReason reason, float value) {
    const int r = static_cast<int>(reason);
    const sim::ObjectId id = bridge::as_object(*this);
    if (!id || !state_of(*this) || r < 0 || r >= sim::kInjuryReasonCount || !std::isfinite(value)) {
        return false;
    }
    bridge::execute(sim::cmd::SetPersonResistance{id, static_cast<sim::InjuryReason>(r), value});
    return true;
}

void Person::SetUpgradeLevel(int level) {
    set_value(*this, sim::PersonValue::UpgradeLevel, static_cast<float>(level));
}

void Person::SetAutoHealDistance(float distance) {
    set_value(*this, sim::PersonValue::AutoHealDistance, distance);
}

// Heat dose and smoke taken so far go back to nothing (mission 12's jump).
void Person::ClearReceivedEnergies() {
    if (const sim::ObjectId id = bridge::as_object(*this); id && state_of(*this)) {
        bridge::execute(sim::cmd::SetFireValue{id, {}, sim::FireValue::ClearReceivedEnergies, 0.0f});
    }
}

// **likely**: Carried(on, _, carrier) notes that the person is (not) carried by `carrier`; the
// second flag (an animation switch) is ignored. Without a carrier only "off" does anything.
void Person::Carried(bool on, bool, GameObject* carrier) {
    const sim::ObjectId id = bridge::as_object(*this);
    if (!id || !state_of(*this)) {
        return;
    }
    const sim::ObjectId cid = bridge::valid_ptr(carrier) ? bridge::as_object(*carrier) : sim::kNoObject;
    if (on && !cid) {
        return;
    }
    bridge::execute(sim::cmd::SetCarried{id, cid, on});
}

// **likely**: a person can enter a decontamination vehicle (DekonP) while one has a free
// seat, or a free transport place when the person carries someone.
bool Person::CanEnterDekonP() {
    const sim::Simulation* s = bridge::simulation();
    const sim::PersonState* p = state_of(*this);
    if (!s || !p) {
        return false;
    }
    for (const sim::Mover& v : s->world().movers()) {
        const sim::World& w = s->world();
        if (w.kind(v.slot) != sim::ObjectKind::Vehicle) {
            continue;
        }
        const model::UnitPrototype* u = s->unit(v.id);
        if (!u || u->type != VT_FIREFIGHTERS_DEKONP) {
            continue;
        }
        if (v.passengers.size() < v.max_passengers &&
            (!(p->carrying || p->carried_by) || v.transports.size() < v.max_transports)) {
            return true;
        }
    }
    return false;
}

// SetObjectToEquipmentLocation(object, true) attaches the object to the person (it goes where
// the person goes); false puts it down in front of the person. **likely**: the original
// attaches it to a bone of the person's hand.
bool Person::SetObjectToEquipmentLocation(GameObject& object, bool attach) {
    const sim::Simulation* s = bridge::simulation();
    const sim::ObjectId pid = bridge::as_object(*this);
    const sim::ObjectId oid = bridge::as_object(object);
    if (!s || !pid || !oid || pid == oid || !state_of(*this)) {
        return false;
    }
    const std::uint32_t os = s->world().slot(oid);
    if (os == sim::World::kNoSlot || s->world().kind(os) == sim::ObjectKind::Person ||
        s->world().kind(os) == sim::ObjectKind::House || s->world().kind(os) == sim::ObjectKind::OpenHouse) {
        return false;
    }
    bridge::execute(sim::cmd::AttachObject{oid, pid, attach});
    return true;
}

// --- Dogs ------------------------------------------------------------------------

// **likely**: the caller whistles; with a target dog that one comes, else the nearest free one.
void GameObject::PushActionCallDog(ActionInsertMode mode, Actor* target) {
    const sim::ObjectId self = bridge::as_object(*this);
    if (!self) {
        return;
    }
    sim::ObjectId dog = bridge::valid_ptr(target) ? bridge::as_object(*target) : sim::kNoObject;
    if (dog == self) {
        dog = sim::kNoObject; // calling "itself" means any free dog
    }
    bridge::execute(sim::cmd::CallDog{self, dog, bridge::insert_mode(mode)});
}

void GameObject::PushActionDogSearch(ActionInsertMode mode) {
    if (const sim::ObjectId self = bridge::as_object(*this)) {
        bridge::execute(sim::cmd::DogSearch{self, bridge::insert_mode(mode)});
    }
}

// **likely**: digging is the dog standing still for `seconds` (no animation yet).
void GameObject::PushActionDogDig(ActionInsertMode mode, float seconds) {
    if (const sim::ObjectId self = bridge::as_object(*this); self && std::isfinite(seconds)) {
        bridge::execute(sim::cmd::Wait{self, std::max(0.0f, seconds), bridge::insert_mode(mode),
                                      sim::cmd::WaitKind::DogDig});
    }
}

// --- Game --------------------------------------------------------------------------

namespace Game {

bool ExistsFreeRescueDog() {
    const sim::Simulation* s = bridge::simulation();
    return s && s->exists_free_rescue_dog();
}

bool ExistsPickableAnimal() {
    const sim::Simulation* s = bridge::simulation();
    if (!s) {
        return false;
    }
    const sim::World& w = s->world();
    for (std::uint32_t slot = 0; slot < w.size(); ++slot) {
        if (w.kind(slot) != sim::ObjectKind::Person || (w.flags(slot) & sim::kHidden)) {
            continue;
        }
        const sim::PersonState* ps = s->persons().find(w.id(slot));
        if (ps && ps->role == sim::PersonRole::Animal && ps->dead && !ps->carried_by) {
            return true;
        }
    }
    return false;
}

// **likely**: "normal" objects leave out hidden ones and buildings.
bool ExistsNormalObjectWithFlagSet(int flag) {
    return count_with_flag(flag, true) > 0;
}

bool ExistsObjectWithFlagSet(int flag) {
    return count_with_flag(flag, false) > 0;
}

int GetNrObjectsWithFlagSet(int flag) {
    return count_with_flag(flag, false);
}

} // namespace Game

} // namespace oe::legacy_api
