#pragma once
// Terrain types: how fast each class of mover crosses an area of a given type.
//
// Areas of the map (virtual objects) name a terrain type; the type says, for each
// class of mover, a speed factor: 0 means the class may not enter, 1 full speed.

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace oe::model {

// Classes of movers. The values are those of the legacy script API's TerrainClass.
enum class MoverClass : std::uint8_t {
    Anything,
    Car,
    Truck,
    Offroad,
    TrackVehicle,
    Boat,
    Ship,
    Diver,
    Airplane,
    Civilian,
    Squad,
    SquadCar,
    HeliLanding,
    Animal,
    VirtualFloor,
    Traffic,
    Count
};

inline constexpr std::size_t kMoverClassCount = static_cast<std::size_t>(MoverClass::Count);

struct TerrainType {
    std::string name;
    std::array<float, kMoverClassCount> speed{}; // per MoverClass; 0: may not enter

    float speed_of(MoverClass c) const { return speed[static_cast<std::size_t>(c)]; }
    bool operator==(const TerrainType&) const = default;
};

struct TerrainTypes {
    std::vector<TerrainType> types;

    // The type with this name (ASCII case ignored), or nullptr.
    const TerrainType* find(std::string_view name) const;
    bool operator==(const TerrainTypes&) const = default;
};

} // namespace oe::model
