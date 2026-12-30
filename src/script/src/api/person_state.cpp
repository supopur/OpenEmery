// Person state set by scripts (resistance, upgrade level, blood puddle, auto heal distance),
// carrying notes, equipment location, rescue dogs and object-flag queries (Stage S4). Queries
// read the simulation; every change is a sim command.
#include "api/bridge.hpp"

#include "legacy_api.hpp"
#include "oe/model/fire.hpp"
#include "oe/sim/mission_flags.hpp"

#include <algorithm>
#include <cmath>
#include <string>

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

bool has_flag_target(int flag, bool normal) {
    const auto* s = bridge::simulation();
    if (!s) return false;
    for (const auto& entry : sim::kMissionFlags) {
        if (entry.bit == static_cast<std::uint32_t>(flag))
            return s->mission_counter_positive(normal ? entry.normal : entry.all);
    }
    return false;
}

} // namespace

// --- Person: state -------------------------------------------------------------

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

// Eligibility depends on the entrant and their companion. The boarding action
// checks the target vehicle's remaining capacity when they arrive.
bool Person::CanEnterDekonP() {
    const auto* s = bridge::simulation();
    const auto* p = state_of(*this);
    if (!s || !p) return false;
    const auto slot = s->world().slot(p->id);
    if (slot == sim::World::kNoSlot) return false;
    const bool hose = s->world().find_command(slot, "AttachFireHose") != nullptr;
    if (hose && !p->contamination) return false;
    const auto companion = p->carrying ? p->carrying : p->leading;
    if (!companion) return true;
    if (hose || s->world().find_command(slot, "Arrest")) return false;
    const auto* other = s->persons().find(companion);
    return other && other->contamination;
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

// **likely**: the owner works on for `seconds` in the animation it has, in a cloud of the named
// emitter. BFERF spreads and sweeps absorbent with `cardust01`, the only one the known mods use.
void GameObject::PushActionEmitParticles(ActionInsertMode mode, const char* emitter, float seconds) {
    const sim::ObjectId self = bridge::as_object(*this);
    if (!self || !std::isfinite(seconds)) return;
    std::string name = emitter ? emitter : "";
    std::ranges::transform(name, name.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
    const auto has = [&](const char* part) { return name.find(part) != std::string::npos; };
    const auto kind = has("smoke")                  ? model::PlacedKind::Smoke
                      : has("steam")                ? model::PlacedKind::Steam
                      : has("spark")                ? model::PlacedKind::Sparks
                      : has("fire") || has("flame") ? model::PlacedKind::Flames
                                                    : model::PlacedKind::Dust;
    bridge::execute(sim::cmd::Wait{self, std::max(0.0f, seconds), bridge::insert_mode(mode),
                                  sim::cmd::WaitKind::EmitParticles, static_cast<std::uint8_t>(kind)});
}

// --- Game --------------------------------------------------------------------------

namespace Game {

bool ExistsFreeRescueDog() {
    const sim::Simulation* s = bridge::simulation();
    return s && s->mission_counter_positive("Free rescue dogs");
}

bool ExistsPickableAnimal() {
    const sim::Simulation* s = bridge::simulation();
    return s && s->mission_counter_positive("PickableAnimal");
}

bool ExistsNormalObjectWithFlagSet(int flag) {
    return has_flag_target(flag, true);
}

bool ExistsObjectWithFlagSet(int flag) {
    return has_flag_target(flag, false);
}

int GetNrObjectsWithFlagSet(int flag) {
    // This query scans the current objects and accepts a mask of alternatives.
    const auto* s = bridge::simulation();
    if (!s || !flag) return 0;
    int count = 0;
    for (std::uint32_t slot = 0; slot < s->world().size(); ++slot) {
        if (flags_at(*s, slot) & static_cast<std::uint32_t>(flag)) ++count;
    }
    return count;
}

} // namespace Game

} // namespace oe::legacy_api
