#pragma once
// Campaign mission state: objectives, named timers, countdown, world counters, and
// trigger activation (docs/sim.md "Missions"). All state lives in Simulation and
// changes only through sim commands.

#include "oe/sim/ids.hpp"
#include "oe/sim/vec.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace oe::sim {

struct MissionObjective {
    std::string key;
    std::string comment;
    std::string hint;
    bool accomplished = false;
    bool failed = false;
    bool operator==(const MissionObjective&) const = default;
};

struct MissionTimer {
    std::string name;
    float duration_seconds = 0.0f;
    std::uint64_t due_tick = 0;
    std::uint32_t interval_ticks = 0; // 0 = single-shot
    std::uint64_t paused_remaining_ticks = 0;
    bool paused = false;
};

struct MissionCountdown {
    bool active = false;
    std::int32_t remaining_seconds = 0;
    std::uint32_t tick_accum = 0;
    Vec3 color{1.0f, 1.0f, 1.0f};
    bool operator==(const MissionCountdown&) const = default;
};

struct MissionState {
    std::vector<MissionObjective> objectives;
    std::vector<MissionTimer> timers;
    MissionCountdown countdown;
    std::unordered_map<std::string, std::int32_t> counter_offsets;
    std::unordered_map<std::string, std::int32_t> counter_overrides;
    std::uint32_t comment_ticks = 0;
};

} // namespace oe::sim
