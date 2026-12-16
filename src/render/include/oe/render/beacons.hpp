#pragma once
// Where a rotating beacon points and which step a pattern is in, from the game's clock: every
// client agrees, and nothing is worked out for what is not seen.

#include "oe/model/light_setup.hpp"

#include <cstdint>
#include <span>
#include <string_view>

namespace oe::render {

// Degrees from the vehicle's front, positive to the left, `t` seconds on the vehicle's pattern
// clock. `controls`: what scripts set (sorted by name, "" for all); `offset`: what was added to
// the game time to get `t` (frozen beacons are held by the game time).
float beacon_angle(const model::Beacon& beacon, std::span<const model::BeaconControl> controls, double t,
                   double offset = 0);

// The pattern's repeats a second, a multiple of 1/1024 so that the clock can wrap at 1024 s.
float pattern_frequency(float bpm, std::uint32_t steps);

// The step of the pattern at time `t`.
std::uint32_t pattern_step(float bpm, std::uint32_t steps, double t);

// The pattern clock's offset of a vehicle that is not synced: by the object, the same everywhere.
double pattern_offset(std::uint32_t object);

} // namespace oe::render
