#pragma once
// Identifiers of the simulation.

#include <compare>
#include <cstdint>
#include <functional>

namespace oe::sim {

// Stable id of a world object. Objects placed on a map keep the id the map gives
// them (the legacy script API returns it from GetID); objects created while the
// game runs get ids above every map id. Ids are never reused. 0 is no object.
struct ObjectId {
    std::uint32_t value = 0;

    explicit operator bool() const { return value != 0; }
    auto operator<=>(const ObjectId&) const = default;
};

inline constexpr ObjectId kNoObject{};

// A player (or another source of commands) as the control policy sees it.
struct PlayerId {
    std::uint32_t value = 0;
    auto operator<=>(const PlayerId&) const = default;
};

// Commands from the game itself: map logic, scripts, the viewer. Never refused by the control policy.
inline constexpr PlayerId kSystemPlayer{0xffffffffu};
// Nobody: objects without an owner.
inline constexpr PlayerId kNoPlayer{0};
// The highest player number (docs/multiplayer.md "Players").
inline constexpr std::uint32_t kMaxPlayerId = 63;

enum class ObjectKind : std::uint8_t { Object, House, OpenHouse, Vehicle, Person };

} // namespace oe::sim

template <> struct std::hash<oe::sim::ObjectId> {
    std::size_t operator()(oe::sim::ObjectId id) const noexcept { return std::hash<std::uint32_t>{}(id.value); }
};

namespace oe::sim {

// Stable id of a fire: one place that burns (a fire child of an object, an object's
// own fire, or a FireObject of the map). Never reused. 0 is no fire.
struct FireId {
    std::uint32_t value = 0;

    explicit operator bool() const { return value != 0; }
    auto operator<=>(const FireId&) const = default;
};

inline constexpr FireId kNoFire{};

} // namespace oe::sim

template <> struct std::hash<oe::sim::FireId> {
    std::size_t operator()(oe::sim::FireId id) const noexcept { return std::hash<std::uint32_t>{}(id.value); }
};
