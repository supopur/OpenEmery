#pragma once
// A mod's own action (OEAction, docs/sim.md "Actions of mods"): the unit walks within reach of a
// target, turns to it and works for a while with a clip. The entry in the queue is
// Action::Type::Custom; src/sim/src/custom_action.cpp runs it.

#include "oe/sim/ids.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace oe::sim {

inline constexpr std::size_t kMaxCustomActions = 1024; // pushed and not yet reported as ended
inline constexpr std::size_t kMaxCustomActionName = 64;     // bytes; also the clip's name
inline constexpr std::size_t kMaxCustomActionCallback = 128; // bytes
inline constexpr float kMaxCustomActionSeconds = 86400;
inline constexpr float kMaxCustomActionReach = 10000; // world units

// What the callback hears (OEAction::ActionState).
enum class CustomActionEvent : std::uint8_t { Started, Finished, Cancelled };

// Shared by the queued action and the simulation's record of it, which outlives the queue entry
// by the time it takes to report its end.
struct CustomAction {
    std::string name;
    std::string callback; // "": none
    std::uint32_t script = 0;
    std::int32_t user = 0;
    ObjectId target;      // none: kNoObject
    float seconds = 0;    // of work; 0: until finished or cancelled
    float reach = 0;      // world units from the target's bounding circle; 0: no walking
    bool working = false; // it has arrived and turned, at least once
    bool told_started = false;
    bool finished = false; // removed from the queue as done, not as cancelled
};

struct CustomActionRecord {
    ObjectId unit;
    std::shared_ptr<CustomAction> state;
};

} // namespace oe::sim
