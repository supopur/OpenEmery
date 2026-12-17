#pragma once
// Script-less freeplay director and active event tracking (docs/sim.md "Freeplay").

#include "oe/model/freeplay.hpp"
#include "oe/sim/ids.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <random>
#include <span>
#include <string>
#include <vector>

namespace oe::sim {

// std::uniform_*_distribution gives different numbers on libc++, libstdc++ and MSVC; the
// engines of std::mt19937 do not. Map the raw output ourselves so a seed means the same
// everywhere. Shared by the director and the script callouts (callouts.hpp).
inline double rng_unit(std::mt19937& rng) {
    return static_cast<double>(rng()) / 4294967296.0; // [0, 1)
}
inline std::size_t rng_index(std::mt19937& rng, std::size_t count) {
    return std::min(count - 1, static_cast<std::size_t>(rng_unit(rng) * static_cast<double>(count)));
}
// An index picked by its weight (all >= 0, their sum > 0; `weights` not empty).
inline std::size_t rng_weighted(std::mt19937& rng, std::span<const double> weights) {
    double total = 0;
    for (const double w : weights) {
        total += w;
    }
    double r = rng_unit(rng) * total;
    for (std::size_t i = 0; i < weights.size(); ++i) {
        r -= weights[i];
        if (r <= 0.0 && weights[i] > 0) {
            return i;
        }
    }
    return weights.size() - 1;
}

struct ActiveFreeplayEvent {
    std::int32_t id = 0;
    std::string key;
    Vec3 position;
    std::string type;
    ObjectId target; // primary world object for auto-completion; kNoObject for script ShowEvent
    std::int32_t worth = 0;
    bool operator==(const ActiveFreeplayEvent&) const = default;
};

struct FreeplayState {
    std::mt19937 rng{1};
    double last_event_time = 0.0;
    float next_min_gap = 0.0f;
    bool first_spawned = false;
    std::int32_t next_event_id = 1;
    float event_frequency_factor = 1.0f;
    std::int32_t score = 0;
    std::vector<ActiveFreeplayEvent> active_events;

    void init(const model::FreeplayParams& params, std::uint32_t fallback_seed) {
        rng.seed(params.seed != 0 ? params.seed : (fallback_seed != 0 ? fallback_seed : 1u));
        event_frequency_factor = params.global_event_frequency_factor;
        last_event_time = 0.0;
        next_min_gap = 0.0f;
        first_spawned = false;
        next_event_id = 1;
        score = 0;
        active_events.clear();
    }
};

} // namespace oe::sim
