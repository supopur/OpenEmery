#pragma once
// Keys and tracks: one animatable value over time, and the speed curve of a clip.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace oe::studio {

// A scalar uses [0], a vector or colour [0..2], a quaternion (x, y, z, w) all four.
using Value = std::array<float, 4>;

// How the way from a key to the next one goes. Smooth starts and ends gently and passes through the keys
// between without stopping; a speed curve's rests at every key.
enum class Ease : std::uint8_t { Hold, Linear, In, Out, Smooth, Bezier };

// Bezier handle in the unit square of a segment: x is the share of its time, y of its change.
struct Handle {
    float x = 0, y = 0;
    bool operator==(const Handle&) const = default;
};

struct Key {
    double time = 0;
    Value value{};
    Ease ease = Ease::Smooth; // of the segment that starts here
    Handle out{1.0f / 3, 0};  // Bezier: of the segment that starts here
    Handle in{2.0f / 3, 1};   // Bezier: of the segment that ends here
    bool operator==(const Key&) const = default;
};

// How a value is blended between keys.
enum class ValueKind : std::uint8_t {
    Linear,   // numbers, vectors and linear colours
    Step,     // switches and counts: the last key's value
    Log,      // focal length, focus distance, f-stop: in logarithms
    Position, // centripetal Catmull-Rom through the keys
    Rotation, // quaternions, the short way, smooth over keys
    Azimuth,  // degrees, the short way round
};

struct Track {
    std::string id;
    std::vector<Key> keys; // by time, no two at the same time
    bool operator==(const Track&) const = default;
};

inline constexpr double kSameTime = 1e-4; // keys closer than this are one

// Progress 0..1 of the value after the share `u` (0..1) of the segment from `a` to `b`.
float eased(const Key& a, const Key& b, float u);

// The track at `time`; before the first and after the last key its value; empty: no keys.
std::optional<Value> sample(const Track& track, ValueKind kind, double time);

// Inserts or replaces (within kSameTime) keeping the order.
void insert_key(Track& track, const Key& key);
// False if there is no key at `time`.
bool erase_key(Track& track, double time);

// --- The speed curve: replay seconds per output second (first component), 1 without keys. Never
// below 0, so replay time never goes back.
double speed_at(const Track& speed, double time);
// The exact integral of the speed from 0 to `time`.
double speed_integral(const Track& speed, double time);
// The first time >= 0 at which the integral reaches `distance`; empty: it never does.
std::optional<double> time_of_integral(const Track& speed, double distance);

} // namespace oe::studio
