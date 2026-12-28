#pragma once
// What was actually lost to damage, for the script event `Damaged` (docs/sim.md "Damage
// events"). The fire and person systems and the shots note it where they take it, only while
// somebody listens; it is server only and never replicated.

#include "oe/sim/ids.hpp"
#include "oe/sim/vec.hpp"

#include <cstdint>
#include <functional>

namespace oe::sim {

// `Damaged`'s GetInt(). 0 to 7 are the InjuryReason numbers.
enum class DamageCause : std::uint8_t {
    Unknown = 0, // a script
    Fire = 1,    // heat and burning
    Shot = 2,
    Energy = 3,
    Drown = 4,
    ContamAtomic = 5,
    ContamChemical = 6,
    ContamBiological = 7,
    Fists = 8,
    Thrown = 9,
    Smoke = 10,
    Shock = 11,
    Blast = 12,
};

// The Damage hook (hooks.hpp) as the systems that take health see it: how much of `amount` may
// be taken. `seconds` is what a continuous amount covers (0: the tick).
using DamageGate = std::function<float(ObjectId object, ObjectId attacker, std::uint8_t cause, float amount,
                                       bool continuous, float seconds, Vec3 point)>;

// Who and what is doing the damage right now; the system that takes it reads it.
struct DamageSource {
    bool hit = false; // one blow or order: reported even when nothing is lost
    ObjectId attacker{};
    std::uint8_t cause = 0; // DamageCause; 0 in persons: the InjuryReason of the call
    std::uint8_t zone = 0;  // HitZone of a shot
    bool continuous = false; // small steps: added up, reported at most once a second
    Vec3 point{};
    float seconds = 0; // what a continuous amount covers, for the Damage hook (0: the tick)
};

namespace event {
struct DamageDone {
    ObjectId object;
    ObjectId attacker;
    float amount = 0; // health, life or energy lost
    std::uint8_t cause = 0;
    std::uint8_t zone = 0;
    bool continuous = false;
    Vec3 point{};
};
} // namespace event

} // namespace oe::sim
