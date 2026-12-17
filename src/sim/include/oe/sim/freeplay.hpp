#pragma once
// Script-less freeplay director and active event tracking (docs/sim.md "Freeplay").

#include "oe/model/freeplay.hpp"
#include "oe/sim/ids.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <random>
#include <set>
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

// The free play weather as clients see it: the state the mode's <climate> is in or changing
// to, over `change_seconds`. An empty name: no weather is modelled.
struct WeatherState {
    std::string name;
    float fog = 0;
    float fog_red = 1, fog_green = 1, fog_blue = 1;
    float rain = 0;
    float storm = 0;
    float storm_speed = 0;
    float flash = 0;
    float change_seconds = 0;
    bool operator==(const WeatherState&) const = default;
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
    bool over = false; // a challenge is lost
    WeatherState weather;
    double weather_until = 0.0;               // sim time of the next change
    std::map<ObjectId, double> cleanup_due;   // wrecks and bodies: when they may be removed
    // Casualty events: the people each director event must get rescued (by event id), who
    // left the map alive in a vehicle sent home, and who of them died (docs/sim.md
    // "Free play casualties"). Kept by the server only.
    std::map<std::int32_t, std::vector<ObjectId>> casualties;
    std::set<ObjectId> rescued;
    std::set<ObjectId> died;

    void init(const model::FreeplayParams& params, std::uint32_t fallback_seed) {
        rng.seed(params.seed != 0 ? params.seed : (fallback_seed != 0 ? fallback_seed : 1u));
        event_frequency_factor = params.global_event_frequency_factor;
        last_event_time = 0.0;
        next_min_gap = 0.0f;
        first_spawned = false;
        next_event_id = 1;
        score = 0;
        active_events.clear();
        over = false;
        weather = {};
        weather_until = 0.0;
        cleanup_due.clear();
        casualties.clear();
        rescued.clear();
        died.clear();
    }
};

} // namespace oe::sim
