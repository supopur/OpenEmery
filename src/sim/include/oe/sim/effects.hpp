#pragma once
// Effects a script places in the world (OEEffect, docs/sim.md "Script effects"): smoke, steam,
// dust, sparks, flames and lights. Looks only; nothing in the simulation reacts to them.

#include "oe/core/math.hpp"
#include "oe/model/fire.hpp"
#include "oe/sim/ids.hpp"

#include <cstddef>
#include <cstdint>

namespace oe::sim {

inline constexpr std::size_t kMaxEffects = 256;
inline constexpr float kMaxEffectSize = 1000;        // particles' radius, world units
inline constexpr float kMinLightRadius = 10;
inline constexpr float kMaxLightRadius = 10000;
inline constexpr float kMaxLightStrength = 10;       // particles: at most 1
inline constexpr float kMaxEffectOffset = 5000;      // from the object it is attached to
inline constexpr float kMaxEffectSeconds = 1000000;

// One effect as a view needs it (Snapshot::effects).
struct ScriptEffect {
    std::uint32_t id = 0;
    model::PlacedKind kind = model::PlacedKind::Smoke;
    bool tinted = false; // a script set the colour (a light's always is)
    ObjectId object{};   // attached to it, or none
    Vec3 position;       // in the world, or the offset in the object's frame
    Vec3 color;          // 0 .. 1
    float size = 50;     // particles' radius; a light's range
    float strength = 1;
    bool operator==(const ScriptEffect&) const = default;
};

// The simulation's record: what a view gets and when it ends (simulated seconds; infinity: never).
struct PlacedScriptEffect {
    ScriptEffect shown;
    double end = 0;
};

} // namespace oe::sim
