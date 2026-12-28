#pragma once
// Joint scenes: several people working on a vehicle, person, object or house in step
// (docs/sim.md "Joint scenes"). Read
// from a mod's `OpenEmery/scenes.toml` by codec/native, run by the sim, drawn by the client.

#include "oe/core/math.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace oe::model {

inline constexpr std::size_t kMaxScenes = 64;
inline constexpr std::size_t kMaxSceneRoles = 8;
inline constexpr std::size_t kMaxScenePhases = 16;
inline constexpr std::size_t kMaxSceneParts = 4;
inline constexpr std::size_t kMaxSceneName = 64; // bytes; also role, part, phase, clip and child names
inline constexpr float kMinSceneSeconds = 0.1f;
inline constexpr float kMaxSceneSeconds = 120.0f;
inline constexpr float kMaxSceneOffset = 2000.0f; // world units, each component

// Positions and offsets are relative to the object worked on: x forward along its heading, z up, and
// - anchored at the object: y left, from its origin;
// - anchored at the door: y outward, away from the vehicle's side (so a file fits a door on
//   either side), from the door's position.
struct SceneRole {
    std::string name;
    std::uint32_t equipment = 0; // model::Equipment bit the person must hold; 0: none
    Vec3 at;                     // where the role stands until a phase moves a part
    bool from_door = false;      // `at` is anchored at the door (the first one of use Person)
    bool operator==(const SceneRole&) const = default;
};

// A piece of the vehicle that a scene takes off.
struct ScenePart {
    enum class Kind : std::uint8_t {
        Door,  // the first door of use Person; its offsets are anchored at the door (y outward)
        Roof,  // cut out of the body above `height`
        Child, // an entry of the prototype's Children list, by name
    };
    std::string name;
    Kind kind = Kind::Door;
    std::string child;    // Kind::Child: the entry's name, ASCII lower case
    float height = 0.66f; // Kind::Roof: the cut, as a share of the vehicle's height (0.05 to 0.95)
    bool operator==(const ScenePart&) const = default;
};

struct ScenePhase {
    std::string name;
    float seconds = 1;
    // One clip per role, in the order of SceneDef::roles; "" means idle.
    std::vector<std::string> clips;
    int part = -1; // index into SceneDef::parts; -1: nothing moves
    // Where the part is at the end of the phase: an offset from its place on the vehicle (not
    // from the last phase), in the part's anchor. Every role moves along by the same
    // horizontal change. Without `has_to` the part stays where the last phase left it.
    bool has_to = false;
    Vec3 to;
    bool lay = false; // ends flat on the ground (`to.z` is then not used)
    std::string event; // raised to scripts ("SceneEvent") at the end of the phase; empty: none
    // The part drops by itself and ends flat on the ground right beside its place: nobody moves
    // along. `has_to`, `to` and `lay` are not used.
    bool fall = false;
    // By role (empty: none): where the role walks during the phase, in a straight line, in the
    // role's own anchor; it is there at the end. Not in a phase that carries a part.
    std::vector<std::optional<Vec3>> stand;
    bool operator==(const ScenePhase&) const = default;
};

// What a scene works on.
enum class SceneOn : std::uint8_t {
    Vehicle,
    Person, // alive and staying where it is
    Object,
    House,  // open or not
};

struct SceneDef {
    std::string name;
    SceneOn on = SceneOn::Vehicle; // parts and door anchors are for vehicles only
    std::vector<SceneRole> roles; // 1 to kMaxSceneRoles
    std::vector<ScenePart> parts; // 0 to kMaxSceneParts
    std::vector<ScenePhase> phases; // 1 to kMaxScenePhases, run in order
    bool operator==(const SceneDef&) const = default;
};

} // namespace oe::model
