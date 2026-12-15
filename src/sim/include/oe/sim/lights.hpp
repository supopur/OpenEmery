#pragma once
// Light state of an object (vehicle lights, traffic lights): what scripts switch with
// EnableBlueLights, EnableBlinker and so on. The renderer and audio read it from the World.

#include <cstdint>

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

struct LightState {
    bool blue = false;
    bool head = false;
    bool brake = false;
    bool special = false;
    bool work = false;
    bool searchlight = false;
    std::uint8_t blinker = 0;
    std::uint8_t traffic = 0;

    bool any() const {
        return blue || head || brake || special || work || searchlight || blinker != 0 || traffic != 0;
    }
};

} // namespace oe::sim
