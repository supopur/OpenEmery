#pragma once
// Water and air: landing stages, diving, boats, rescue helicopters, bridges (docs/sim.md,
// "Water and air"). State of the world; it changes through commands (cmd::WaterAirAction,
// cmd::SetWaterAir).

#include "oe/core/math.hpp"
#include "oe/sim/ids.hpp"

#include <cstdint>
#include <optional>
#include <string>

namespace oe::sim {

inline constexpr std::uint8_t kDiveDescend = 1, kDiveSubmerged = 2, kDiveSurface = 3;

class Simulation;

// Only the police, medical and technical helicopters expose landing and stretcher state.
bool is_service_helicopter(std::int32_t type);
bool helicopter_on_ground(const Simulation& sim, ObjectId id);

// Flight, script ground tests and the rotor controller agree on liftoff.
inline constexpr float kHeliGroundClearance = 15;

// Stages of a Fly action, shared with the rotor animation and sound updates.
inline constexpr std::uint8_t kFlightStarting = 3;
inline constexpr std::uint8_t kFlightCruising = 4;
inline constexpr std::uint8_t kFlightTurning = 6;
inline constexpr std::uint8_t kFlightDescending = 7;
inline constexpr std::uint8_t kFlightStopping = 8;
inline constexpr std::uint8_t kFlightGoAround = 9;

// What cmd::WaterAirAction asks an object to do.
enum class WaterAirKind : std::uint8_t {
    Dive,            // a diver goes under for `value` seconds
    EmptyBoat,       // a boat puts everyone ashore
    LiftWithRope,    // a helicopter hoists `target` (a person) up
    LetDownEngineer, // a helicopter lowers its engineer on the rope
    HeliFollow,      // a helicopter follows `target` until given another order
    CrossBridge,     // cross an installed span by its map ID
};
inline constexpr std::uint8_t kWaterAirKindCount = 6;

// A value of an object's WaterAirState that cmd::SetWaterAir changes.
enum class WaterAirValue : std::uint8_t {
    InsideWater,    // 0 or 1; overrides what the position says (GameObject::SetInsideWater)
    Floatage,       // GameObject::SetFloatage
    BridgeEmpty,    // 0 or 1: a bridge layer has laid its bridge
    IsBridge,       // 0 or 1: the object is a laid bridge
    EngineerOnBoard, // override the crew query (0 or 1), or resume checking passenger commands (-1)
    StreamStartWidth, StreamEndWidth,
};
inline constexpr std::uint8_t kWaterAirValueCount = 7;

// The water and air state of one object (World::water_air). Defaults for objects never changed.
struct WaterAirState {
    float stream_start_width = -1, stream_end_width = -1;
    std::int8_t inside_water = -1; // -1: from the position, 0 or 1: as set
    ObjectId dive_marker{}; // paired marker of a submerged object
    ObjectId marked_object{}; // inverse link, used when a crane targets the buoy
    float floatage = 1; // cumulative multiplier on displaced water mass
    bool bridge_empty = false;
    bool is_bridge = false;
    std::optional<std::uint32_t> bridge_point; // site linked to a launched pontoon section
    std::int8_t engineer_on_board = -1; // -1 scans the passenger commands, 0 or 1 overrides the query
};

// A landing stage of the map (a waiting point of type 6 or 7).
struct LandingStage {
    std::uint32_t id = 0; // the map entity's id
    std::string name;
    Vec3 centre;
    Vec3 direction; // towards the water
    float radius = 0;
    bool active = true;
    bool trailer = false; // for the boat trailer (TFMB); otherwise for the rescue boat (FMB)
    float click_radius = 0;

    // Authored point, before any navigation or free-place search.
    Vec3 point(float factor) const;
};

// A place where a bridge layer can lay its bridge.
struct BridgePoint {
    std::uint32_t id = 0;
    std::string name;
    Vec3 centre;
    Vec3 start{}, end{}; // banks when supplied by the map
    bool installed = false;
    std::string segment_prototype{}; // the map's own floating section; empty: compat.bridge_segment
    float half_width = 0;            // of the deck, from the map's record; 0: not given

    float distance_to_span(Vec3 point) const;
    Vec3 nearer_bank(Vec3 point) const;
};

} // namespace oe::sim
