#pragma once
// Light state of an object (vehicle lights, traffic lights): what scripts switch with
// EnableBlueLights, EnableBlinker and so on, and what driving switches by itself (brake lights
// while slowing down, blinkers before a turn). Only switches live here; nothing flashes in the
// sim (the renderer evaluates the flash). The renderer and audio read it from the World or the
// Snapshot.

#include "oe/model/light.hpp"
#include "oe/model/light_setup.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace oe::sim {

// What cmd::SetLight changes. Only append: the value is part of the encoded command.
enum class LightKind : std::uint8_t {
    Blue,        // emergency beacons (value 0/1)
    Head,        // headlights (0/1)
    Brake,       // brake lights (0/1); the API's EnableBreakLights is the same
    Special,     // special lights, e.g. warning flashers of a special vehicle (0/1)
    Blinker,     // 0 none, 1 left, 2 right, 3 both (BlinkerLightType)
    TrafficLight, // 0 none, 1 green, 2 yellow, 3 red (TrafficLightType)
    Work,        // work light / floodlight (Vehicle::IsLightOn), 0/1
    Searchlight, // searchlight (Vehicle::IsSearchlightOn), 0/1
};
inline constexpr std::uint8_t kLightKindCount = 8;
inline constexpr std::size_t kMaxDisabledLights = 1024; // per object
inline constexpr std::size_t kMaxGroupsOn = 32;          // sidecar light groups on, per object
inline constexpr std::size_t kMaxBeaconControls = 16;    // per object

// What cmd::SetBeacon does. Only append: the value is part of the encoded command.
enum class BeaconOp : std::uint8_t {
    Angle,    // hold at a degrees
    Sweep,    // back and forth between a and b degrees
    Speed,    // a turns a minute (sweeping: the same angular speed)
    Freeze,   // hold where it is now
    Unfreeze, // go on
    Reset,    // as the prototype's sidecar says
};
inline constexpr std::uint8_t kBeaconOpCount = 6;

// How a responding vehicle (blue lights on, Mover::response) drives. All values **likely**:
// the maintainer only described the behaviour (docs/legacy/behaviour.md "Responding").
struct ResponseRules {
    float siren_off_distance = 2500.0f; // to the end of the route: the siren goes off (world units)
    float approach_speed = 0.6f;        // share of top speed from there on
};
inline constexpr ResponseRules kResponseRules;

// Bit of a light group in LightState::groups().
constexpr std::uint16_t light_bit(model::LightGroup g) {
    return static_cast<std::uint16_t>(1u << static_cast<unsigned>(g));
}

// Rules the driving applies without a script (docs/sim.md, "Lights"). All values **likely**.
struct DrivingLightRules {
    float brake_share = 0.25f;     // slowing by more than this share of the braking power: brake lights
    float brake_hold = 0.4f;       // seconds they stay on after that
    float blinker_distance = 1500; // world units before a turn
    float blinker_turn = 0.95f;    // radians: a turn this sharp within blinker_span
    float blinker_span = 500;      // world units
    float blinker_hold = 1.5f;     // seconds the blinker stays on after the last sight of the turn
};
inline constexpr DrivingLightRules kDrivingLightRules;

struct LightState {
    bool blue = false;
    bool head = false;
    bool brake = false; // scripts
    bool special = false;
    bool work = false;
    bool searchlight = false;
    std::uint8_t blinker = 0; // scripts: BlinkerLightType
    std::uint8_t traffic = 0;
    bool auto_brake = false;    // driving
    std::uint8_t auto_blinker = 0; // driving
    bool auto_head = false;        // driving at night
    // The tick each group of groups() was switched on: flash patterns start there.
    std::array<std::uint64_t, model::kLightGroupCount> since{};
    std::vector<std::uint32_t> disabled; // light ids switched off (SetLightEnabled), sorted
    // Extensions of a vehicle with a light sidecar (cmd::SetLightGroup, SetBeacon, SetLightSync).
    // The sim does not read the sidecar: it keeps the names, the renderer matches them.
    std::vector<std::string> groups_on;          // sorted
    std::vector<model::BeaconControl> beacons;   // sorted by beacon name; "" is all of them
    std::uint8_t sync = 0;                       // 0: as the sidecar says, 1: off, 2: on

    std::uint8_t blinking() const { return blinker != 0 ? blinker : auto_blinker; }

    // The groups that are lit now (light_bit of each). Standard lights have no switch and no bit;
    // nor have the work light and the searchlight (no light type).
    std::uint16_t groups() const {
        using model::LightGroup;
        std::uint16_t g = 0;
        g |= blue ? light_bit(LightGroup::Blue) : 0;
        g |= head || auto_head ? light_bit(LightGroup::Head) : 0;
        g |= brake || auto_brake ? light_bit(LightGroup::Brake) : 0;
        g |= special ? light_bit(LightGroup::Special) : 0;
        g |= traffic == 1 ? light_bit(LightGroup::TrafficGreen) : 0;
        g |= traffic == 2 ? light_bit(LightGroup::TrafficYellow) : 0;
        g |= traffic == 3 ? light_bit(LightGroup::TrafficRed) : 0;
        g |= blinking() & 1 ? light_bit(LightGroup::BlinkerLeft) : 0;
        g |= blinking() & 2 ? light_bit(LightGroup::BlinkerRight) : 0;
        return g;
    }

    // Records `tick` for the groups switched on since `before` (an earlier groups()). Left and right
    // blinkers start together, so that hazard lights flash in step.
    void switched(std::uint16_t before, std::uint64_t tick) {
        const std::uint16_t now = groups();
        const std::uint16_t blinkers =
            light_bit(model::LightGroup::BlinkerLeft) | light_bit(model::LightGroup::BlinkerRight);
        std::uint16_t started = now & static_cast<std::uint16_t>(~before);
        if ((now & blinkers) != (before & blinkers)) {
            started |= now & blinkers;
        }
        for (std::uint32_t i = 0; i < model::kLightGroupCount; ++i) {
            if (started & (1u << i)) {
                since[i] = tick;
            }
        }
    }

    bool any() const {
        return blue || head || brake || special || work || searchlight || blinker != 0 || traffic != 0 ||
               extended();
    }
    bool extended() const { return !groups_on.empty() || !beacons.empty() || sync != 0; }
};

} // namespace oe::sim
