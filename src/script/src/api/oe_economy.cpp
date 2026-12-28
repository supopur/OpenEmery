// OpenEmery OEEconomy namespace (api/openemery/economy.json): money, free play's fleet and the end
// of free play (docs/modding/openemery-api.md, docs/sim.md "Economy and profile"). Reads ask the
// simulation; writes are commands. A NULL or unknown unit gives false, 0 or "".
#include "api/bridge.hpp"

#include "legacy_api.hpp"

#include <cstddef>
#include <string_view>

namespace oe::legacy_api::OEEconomy {
namespace {

// The unit in the fleet, or null (no simulation, no fleet, no such unit).
const sim::FleetUnit* fleet_unit(const char* unit) {
    const sim::Simulation* s = bridge::simulation();
    return s && unit && s->fleet().active ? s->fleet().find(unit) : nullptr;
}

// A name a command may carry.
bool named(const char* unit) {
    return bridge::simulation() && unit && *unit != '\0' &&
           std::string_view(unit).size() <= sim::kMaxFleetUnitName;
}

} // namespace

int GetMoney() {
    const sim::Simulation* s = bridge::simulation();
    return s ? s->money() : 0;
}

bool AddMoney(int amount) {
    return bridge::simulation() && bridge::try_execute(sim::cmd::AddMoney{amount});
}

bool Spend(int amount) {
    const sim::Simulation* s = bridge::simulation();
    return s && amount >= 0 && s->money() >= amount && bridge::try_execute(sim::cmd::AddMoney{-amount});
}

bool HasFleet() {
    const sim::Simulation* s = bridge::simulation();
    return s && s->fleet().active;
}

int UnitCount() {
    return HasFleet() ? static_cast<int>(bridge::simulation()->fleet().units.size()) : 0;
}

const char* UnitId(int index) {
    if (index < 0 || index >= UnitCount()) {
        return "";
    }
    return bridge::intern_name(bridge::simulation()->fleet().units[static_cast<std::size_t>(index)].unit);
}

int GetOwned(const char* unit) {
    const sim::FleetUnit* u = fleet_unit(unit);
    return u ? u->owned : 0;
}

int GetDeployed(const char* unit) {
    const sim::FleetUnit* u = fleet_unit(unit);
    return u ? bridge::simulation()->fleet_deployed(u->unit) : 0;
}

int GetPrice(const char* unit) {
    const sim::FleetUnit* u = fleet_unit(unit);
    return u ? u->buy_price : 0;
}

int GetSalePrice(const char* unit) {
    const sim::FleetUnit* u = fleet_unit(unit);
    return u ? u->sell_price : 0;
}

bool Buy(const char* unit) {
    return named(unit) && bridge::try_execute(sim::cmd::BuyUnit{unit});
}

bool Sell(const char* unit) {
    return named(unit) && bridge::try_execute(sim::cmd::SellUnit{unit});
}

bool SetOwned(const char* unit, int count) {
    return named(unit) && bridge::try_execute(sim::cmd::SetFleetOwned{unit, count});
}

bool SetPrice(const char* unit, int cost, int sale) {
    return named(unit) && bridge::try_execute(sim::cmd::SetFleetPrice{unit, cost, sale});
}

bool SetUnitAvailable(const char* unit, bool available) {
    return named(unit) && bridge::try_execute(sim::cmd::SetUnitAvailable{unit, available});
}

bool IsUnitAvailable(const char* unit) {
    if (!named(unit)) {
        return false;
    }
    const sim::Simulation& s = *bridge::simulation();
    return s.is_unit_id(unit) && s.fleet().available(unit);
}

bool EndFreeplay() {
    const sim::Simulation* s = bridge::simulation();
    return s && s->is_freeplay() && !s->freeplay_over() && bridge::try_execute(sim::cmd::EndFreeplay{true});
}

bool IsFreeplayOver() {
    const sim::Simulation* s = bridge::simulation();
    return s && s->freeplay_over();
}

} // namespace oe::legacy_api::OEEconomy
