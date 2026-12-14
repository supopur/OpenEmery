#pragma once
// The math of positional sound: distance attenuation, stereo panning, Doppler
// shift and the nearest point of an area. Pure functions, used by the mixer on
// the audio thread (none of them allocates) and tested on their own.
//
// Coordinates are world units, Z up, like the rest of the engine.

#include "oe/core/math.hpp"

#include <span>

namespace oe::audio {

// Where the sound is heard from.
struct Listener {
    Vec3 position;
    Vec3 velocity; // world units per second, for Doppler
    Vec3 forward{0, 1, 0};
    Vec3 up{0, 0, 1};
};

// How a positional voice gets quieter with distance.
struct Attenuation {
    float min_distance = 200;  // full volume up to this distance
    float max_distance = 6000; // silent from here (the original's soundMaxDistance)
    float rolloff = 1;         // 1: inverse distance (half volume at twice min_distance)
};

// Gain at `distance`: 1 up to min_distance, then inverse distance
// min / (min + rolloff * (d - min)), faded smoothly to 0 over the last quarter
// before max_distance, so that distant voices cost nothing.
float distance_gain(float distance, const Attenuation& a) noexcept;

struct StereoGains {
    float left = 0, right = 0;
};

// Equal-power panning: pan -1 is fully left, +1 fully right, 0 gives both
// channels 1/sqrt(2), so loudness stays the same across the stereo field.
StereoGains pan_gains(float pan) noexcept;

// Pan of a source as heard by the listener: the sine of its angle to the right of
// the forward direction (sources above, below, in front or behind are centred).
float pan_of(const Listener& l, Vec3 source) noexcept;

// Frequency factor of a moving source heard by a moving listener (> 1: higher).
// `speed_of_sound` in world units per second; `scale` exaggerates (> 1) or damps
// the effect. Speeds towards each other are capped at half the speed of sound and
// the result is clamped to [0.5, 2].
float doppler_factor(Vec3 source, Vec3 source_velocity, const Listener& l, float speed_of_sound,
                     float scale = 1) noexcept;

// The point of a polygon (ground area, in X and Y) nearest to `p`: p itself if
// it is inside. `inside` tells which. The polygon is closed implicitly.
Vec2 nearest_point_in_polygon(std::span<const Vec2> polygon, Vec2 p, bool* inside = nullptr) noexcept;

} // namespace oe::audio
