#pragma once
// The boom of a recovery crane (docs/sim.md "Crane"): it raises, turns and telescopes over the load,
// lowers its hook, lifts, and sets the load down the same way. Only cranes whose prototype has the
// parts `arm` and `hook` have one; others lift and drop at once. Speeds are choices to tune: the
// original's are unknown.

#include "oe/core/math.hpp"
#include "oe/sim/aerial.hpp"
#include "oe/sim/ids.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace oe::sim {

inline constexpr auto kCraneMotor = "mod:Audio/FX/Vehicles/crane01.wav";
inline constexpr auto kCraneWinch = "mod:Audio/FX/Vehicles/Winch01.wav";
inline constexpr auto kCraneHooked = "mod:Audio/FX/misc/klonk01.wav";
inline constexpr auto kCraneSetDown = "mod:Audio/FX/destruction/klonk02.wav";

// How the parts lie at rest, in the vehicle's space. The boom points from the foot to the hook, which
// is backwards on some trucks (LA's heavy rescue).
struct CraneRig {
    Vec3 axis; // what the base turns about (z 0)
    Vec3 foot; // what the boom tilts about
    Vec3 hook; // the hook's origin; the boom's tip is above it, as high as the foot
    bool operator==(const CraneRig&) const = default;
};

struct CranePose {
    float turn = 0;      // radians to the left
    float elevation = 0; // radians up
    float extension = 0; // units the last section is out; the others share it
    float drop = 0;      // units of cable let out beyond the rest position
    CraneRig rig;

    float length() const;     // of the boom at rest
    Vec3 tip() const;         // of the boom, in the vehicle's space
    Vec3 hook() const;        // the hook's origin, in the vehicle's space
    std::vector<JointPose> joints() const;
    static std::optional<CranePose> from(std::span<const JointPose> joints);
};
CranePose lerp(const CranePose& a, const CranePose& b, float t);

// Turn, elevation and extension that bring the hook over `point` (vehicle's space) with the hook able to
// go as high as `height`. A place too near the foot gets the steepest boom there is.
CranePose aim_crane(const CraneRig& rig, Vec3 point, float height);

// The parts: `base`, `arm` (the fixed section), `arm4`, `arm3`, `arm2` (the tip) and `hook`, as the stock
// crane and those of the known mods name them.
bool crane_part(std::string_view name);
// Where a part goes from its place at rest, in the vehicle's space. `length`: of the part along the
// boom, 0 if unknown; a section pulled out farther than it is long is stretched instead of coming off.
Mat4 crane_transform(const CranePose& pose, std::string_view part, Vec3 origin = {}, float length = 0);

struct CraneState {
    CranePose pose;
    std::array<float, 4> speed{}; // of turn, elevation, extension and drop
    ObjectId load;                // on the hook
    float load_top = 0;           // the hook's origin is this far above the load's
    float load_heading = 0;       // of the load, relative to the boom
    Mat3 load_tilt;               // its rotation when hooked, relative to its heading
    Vec3 slack;                   // where it was from below the hook, gone soon after
    float hooked = 0;             // seconds on the hook
    float idle = 0;               // seconds without work
    std::uint64_t worked = 0;     // the tick an action last moved it
    std::uint32_t sound = 0;      // the motor or winch it is heard by
    bool winch = false;           // which of them
};

} // namespace oe::sim
