#pragma once
// Hoses beyond the original's rules (docs/sim.md "Hose shape, pressure and collisions"): the
// numbers a mod sets in OpenEmery/rules.toml ([hose]) and per hose with `namespace OEHose`, and
// what each piece of a hose keeps. Everything is off or neutral by default.

#include "oe/core/math.hpp"
#include "oe/sim/ids.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace oe::sim {

// The settings a hose has. The rules `hose.<name>` hold them for every hose; Hose::overrides
// changes single ones for one hose. A new field gets an entry in hose.cpp's table and in rules.cpp.
struct HoseTuning {
    // Shape: how the way of the holder is recorded.
    float point_spacing = 120;    // world units between two points
    std::int32_t max_points = 64; // recorded points at most
    float smoothing = 0;          // 0..1: how far a new point draws the one before it straight
    // Look: goes to the clients with the hose.
    float width = 9;                 // of a legacy hose or a native C line; B and D in proportion
    float draw_spacing = 25;         // between the rings of the drawn mesh, near the camera
    std::int32_t draw_samples = 128; // rings at most
    std::int32_t tube_sides = 8;
    float curve = 1;                 // 0: straight from point to point, 1: a smooth curve
    float flat_height = 0.3f;        // height of an empty hose, as a share of a full one's
    float round_bar = 3;             // pressure at which it is fully round
    // Pressure along the hose.
    bool pressure = false;
    float source_bar = 8;      // what a hydrant or a vehicle without native water gives
    float fill_speed = 1500;   // world units a second the water runs into an empty hose
    float drain_seconds = 5;   // a hose without supply empties in this time
    float friction = 1;        // times the friction loss of the real bore
    float kink_angle = 0;      // a bend sharper than this many degrees is a kink; 0: never
    float kink_loss = 1;       // bar lost in a kink
    float nozzle_bar = 1;      // no water comes out below this
    // Surge: what the water does to the hose while it rushes in (needs `pressure`).
    bool surge = false;
    float surge_straighten = 0.5f; // 0..1: how hard the filling hose pulls its bends open
    float surge_jerk = 12;         // world units it is thrown sideways at 8 bar
    float surge_seconds = 1;       // until it lies still again behind the front of the water
    // Collisions with the map.
    bool collide = false;
    bool collide_vehicles = true; // also with standing vehicles
    float collide_margin = 8;     // distance kept from obstacles
    float collide_height = 60;    // things that begin higher above the hose are passed under
};

// A setting of HoseTuning by name; numbers for all types (switches: 0 or 1).
std::optional<std::uint8_t> find_hose_setting(std::string_view name);
float hose_setting(const HoseTuning& tuning, std::uint8_t setting);
void set_hose_setting(HoseTuning& tuning, std::uint8_t setting, float value);

// The piece of a hose that ends at the point with the same index; the last one ends at the holder.
struct HoseSegment {
    // Set by scripts; the values here mean "as the hose".
    float width = 0;      // world units
    float roundness = -1; // 0 flat .. 1 round, whatever the pressure
    float pressure = -1;  // bar, held at this value
    float valve = 1;      // 0 shut .. 1 open
    float loss = 0;       // bar
    float friction = -1;  // factor
    float straighten = -1; // as surge_straighten
    float jerk = -1;      // as surge_jerk
    float color = -1;     // 0xRRGGBB
    float collide = -1;   // 0 or 1
    // The point at its end.
    bool pinned = false;  // the engine leaves it where it is
    bool corner = false;  // put there to lead the hose round an obstacle; made anew each time
    // Water in it.
    float fill = 0;       // 0..1
    float bar = 0;        // while water flows
    float still = 0;      // the same without friction
    float surge = 0;      // 1 while the water runs into it, then down to 0
    // Measured when the points change (Simulation::measure_hose).
    float length = 0, rise = 0;
    bool kink = false;    // a sharp bend where it begins

    // With the same settings, not pinned.
    HoseSegment copy() const {
        HoseSegment s = *this;
        s.pinned = s.corner = false;
        return s;
    }
    // A valve and a loss sit where the piece begins: when it is cut, only the first part keeps them,
    // and when its end point goes, the next piece takes them over.
    void clear_fittings() {
        valve = 1;
        loss = 0;
    }
    void take_fittings(const HoseSegment& gone) {
        valve = std::min(valve, gone.valve);
        loss = std::min(loss + gone.loss, 100.0f);
    }
};

// Segment settings by name, for scripts.
bool valid_segment_value(std::string_view name, float value);
bool set_segment_value(HoseSegment& segment, std::string_view name, float value); // false: unknown or bad
std::optional<float> segment_value(const HoseSegment& segment, std::string_view name);

// An end of a hose without a holder: a place, or one relative to an object.
struct HoseEnd {
    ObjectId object;
    Vec3 offset;
};

enum class HoseOperation : std::uint8_t {
    Create,       // a loose hose from `point` to `other`
    Remove,       // takes a hose away (one that is held comes off)
    Anchor,       // end `index` (0, 1) of a loose hose: at `point`, relative to `object` if there is one
    AddPoint,     // `point` before the holder; flag: on the ground
    InsertPoint,  // `point` before point `index`
    MovePoint,
    RemovePoint,
    ClearPoints,
    Pin,          // flag: point `index` stays where it is
    Manual,       // flag: the holder's walk no longer changes the points
    Smooth,       // `value` 0..1, `index` passes
    Resample,     // points every `value` units
    Route,        // points along a person's way from the last point to `point`
    Avoid,        // once round the obstacles it lies in; the points stay
    Length,       // `value` units: how far it reaches
    Set,          // `name`, `value` for this hose
    Reset,        // `name`, or all when empty
    SetSegment,   // segment `index`: `name`, `value`
    ResetSegment, // segment `index`, or all when -1
};

// How a hose is drawn (Snapshot::HoseLine).
struct HoseLook {
    float width = 9, spacing = 25;
    std::int32_t samples = 128, sides = 8;
    float curve = 1, flat_height = 0.3f;
    bool operator==(const HoseLook&) const = default;
};
struct HoseSegmentLook {
    float width = 0;           // 0: HoseLook::width
    std::uint8_t round = 255;  // 0 flat .. 255 round
    float sway = 0;            // world units sideways
    std::int32_t color = -1;   // 0xRRGGBB instead of the hose's picture
    bool operator==(const HoseSegmentLook&) const = default;
};

// Nothing changed (indices of points).
inline constexpr std::size_t kNoHosePoint = static_cast<std::size_t>(-1);
inline constexpr std::size_t kMaxHosePoints = 512; // also with those scripts add
inline constexpr std::size_t kMaxLooseHoses = 256;

} // namespace oe::sim
