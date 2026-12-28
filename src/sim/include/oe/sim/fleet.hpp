#pragma once
// Free play's fleet (docs/sim.md "Purchase"): which vehicles the players own, how many of each are
// on the map, the room at the base and what buying and selling cost. The players share it, as they
// share the money. It changes only through commands: cmd::SetFleet (the game, when free play
// starts), cmd::BuyUnit and cmd::SellUnit (a player, checked here) and cmd::DeployUnit (the game,
// when a bought vehicle is sent in). Scripts change it too (`namespace OEEconomy`, economy.cpp):
// cmd::SetFleetOwned, cmd::SetFleetPrice and cmd::SetUnitAvailable. Snapshot::fleet carries it
// to the clients.

#include "oe/sim/ids.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace oe::model {
struct UnitCatalog;
struct FreeplayParams;
struct FreeplayBaseVehicle;
} // namespace oe::model

namespace oe::sim {

// Limits on what a command may set (the base game has 37 vehicles, BFERF a few hundred).
inline constexpr std::size_t kMaxFleetUnits = 2048;
inline constexpr std::int32_t kMaxFleetCount = 100000;
inline constexpr std::size_t kMaxFleetUnitName = 128;

// One vehicle type of the vehicle list.
struct FleetUnit {
    std::string unit;           // model::UnitEntry::id, as the catalogue spells it
    std::int32_t owned = 0;     // bought (or owned from the start)
    std::int32_t deployed = 0;  // on the map now; filled in snapshots (cmd::SetFleet ignores it)
    std::int32_t buy_price = 0;  // "Cost Price": the unit's price times BuyFactor
    std::int32_t sell_price = 0; // "Sale Price": the cost price times SellFactor (**likely**)
    bool operator==(const FleetUnit&) const = default;
};

struct Fleet {
    // Off: no fleet (missions, maps that are not free play, a mod without freeplaybase.xml):
    // every unit of the catalogue can be sent without owning it, as before.
    bool active = false;
    std::int32_t parking = 0; // MaxParkingSpace: how many vehicles the base holds
    std::vector<FleetUnit> units;
    // Units (UnitEntry ids, fleet or not, vehicles or persons) a script took out of service: they
    // can be neither bought nor sent in. Kept when cmd::SetFleet replaces the fleet.
    std::vector<std::string> unavailable{};

    // False if a script took the unit out of service (ASCII case ignored).
    bool available(std::string_view unit) const;
    // Vehicles owned, of all types.
    std::int32_t owned_total() const;
    // "Free Spaces": parking spaces not taken by an owned vehicle (**confirmed**: 35 - 24 = 11 at
    // the base game's start).
    std::int32_t free_spaces() const { return parking - owned_total(); }
    // The unit (ASCII case ignored), or nullptr.
    const FleetUnit* find(std::string_view unit) const;
    FleetUnit* find(std::string_view unit);
    bool operator==(const Fleet&) const = default;
};

// The fleet free play starts with: one entry per vehicle of the catalogue that free play offers
// (a prototype, not hidden), owned as Specs/freeplaybase*.xml says (matched by prototype, case
// and slashes ignored), with its cost price (price x BuyFactor) and sale price (cost price x
// SellFactor), both rounded to whole money. `parking` is MaxParkingSpace.
Fleet make_fleet(const model::UnitCatalog& catalog, const model::FreeplayParams& params,
                 std::span<const model::FreeplayBaseVehicle> base);

} // namespace oe::sim
