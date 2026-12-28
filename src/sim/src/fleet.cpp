// Free play's fleet (fleet.hpp, docs/sim.md "Purchase"): owned vehicles, the base's room, buying,
// selling and the vehicles sent in.
#include "oe/sim/fleet.hpp"

#include "oe/model/freeplay.hpp"
#include "oe/model/ui.hpp"
#include "oe/sim/simulation.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace oe::sim {
namespace {

char lower(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool equal_ci(std::string_view a, std::string_view b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return lower(x) == lower(y); });
}

std::int32_t money_value(double v) {
    if (!std::isfinite(v) || v <= 0) {
        return 0;
    }
    return static_cast<std::int32_t>(std::min(std::round(v), static_cast<double>(std::numeric_limits<std::int32_t>::max())));
}

} // namespace

std::int32_t Fleet::owned_total() const {
    std::int64_t n = 0;
    for (const FleetUnit& u : units) {
        n += u.owned;
    }
    return static_cast<std::int32_t>(std::min<std::int64_t>(n, std::numeric_limits<std::int32_t>::max()));
}

const FleetUnit* Fleet::find(std::string_view unit) const {
    for (const FleetUnit& u : units) {
        if (equal_ci(u.unit, unit)) {
            return &u;
        }
    }
    return nullptr;
}

FleetUnit* Fleet::find(std::string_view unit) {
    return const_cast<FleetUnit*>(static_cast<const Fleet&>(*this).find(unit));
}

bool Fleet::available(std::string_view unit) const {
    return std::none_of(unavailable.begin(), unavailable.end(),
                        [&](const std::string& name) { return equal_ci(name, unit); });
}

Fleet make_fleet(const model::UnitCatalog& catalog, const model::FreeplayParams& params,
                 std::span<const model::FreeplayBaseVehicle> base) {
    Fleet fleet;
    fleet.active = true;
    fleet.parking = std::max(0, params.max_parking_space);
    for (const model::UnitEntry& u : catalog.units) {
        if (!u.vehicle || u.prototype.empty() || u.hidden || fleet.units.size() == kMaxFleetUnits) {
            continue;
        }
        FleetUnit f;
        f.unit = u.id;
        const std::string key = model::unit_prototype_key(u.prototype);
        bool listed = false;
        for (const model::FreeplayBaseVehicle& b : base) {
            if (model::unit_prototype_key(b.prototype) == key) {
                listed = true;
                f.owned = std::clamp(f.owned + b.count, 0, kMaxFleetCount);
            }
        }
        // A zero count permits buying. An absent vehicle is outside this mode's fleet.
        if (!listed) continue;
        const double cost = static_cast<double>(u.price) * static_cast<double>(params.buy_factor);
        f.buy_price = money_value(cost);
        f.sell_price = money_value(static_cast<double>(f.buy_price) * static_cast<double>(params.sell_factor));
        fleet.units.push_back(std::move(f));
    }
    return fleet;
}

std::int32_t Simulation::fleet_deployed(std::string_view unit) const {
    std::int32_t n = 0;
    for (const auto& [object, name] : fleet_links_) {
        if (equal_ci(name, unit) && world_.exists(object)) {
            ++n;
        }
    }
    return n;
}

bool Simulation::apply_fleet(const CommandMessage& msg) {
    if (apply_economy(msg)) {
        return true;
    }
    const Command& command = msg.command;
    const auto* set = command.get_if<cmd::SetFleet>();
    const auto* buy = command.get_if<cmd::BuyUnit>();
    const auto* sell = command.get_if<cmd::SellUnit>();
    const auto* deploy = command.get_if<cmd::DeployUnit>();
    if (!set && !buy && !sell && !deploy) {
        return false;
    }
    const auto reject = [&](std::string why) {
        events_.push_back(event::CommandRejected{msg.issuer, static_cast<std::uint16_t>(command.index()),
                                                 std::move(why)});
        return true;
    };
    if ((set || deploy) && msg.issuer != kSystemPlayer) {
        return reject("only the game may do this");
    }
    // Vehicles that left the game no longer count.
    std::erase_if(fleet_links_, [this](const auto& link) { return !world_.exists(link.first); });

    if (set) {
        if (set->fleet.units.size() > kMaxFleetUnits) {
            return reject("fleet too long");
        }
        ++fleet_version_;
        auto unavailable = std::move(fleet_.unavailable); // a script's, not part of the command
        fleet_ = set->fleet;
        fleet_.unavailable = std::move(unavailable);
        fleet_.parking = std::clamp(fleet_.parking, 0, kMaxFleetCount);
        for (FleetUnit& u : fleet_.units) {
            u.unit.resize(std::min(u.unit.size(), kMaxFleetUnitName));
            u.owned = std::clamp(u.owned, 0, kMaxFleetCount);
            u.deployed = 0;
            u.buy_price = std::max(0, u.buy_price);
            u.sell_price = std::max(0, u.sell_price);
        }
        return true;
    }
    const std::string& name = buy ? buy->unit : sell ? sell->unit : deploy->unit;
    FleetUnit* unit = fleet_.find(name);
    if (!fleet_.active) {
        // Without a fleet nothing is owned: a vehicle sent in is not counted (DeployUnit is
        // harmless), buying and selling are not offered.
        return deploy ? true : reject("no fleet");
    }
    if (!unit) {
        return reject("no such unit in the fleet");
    }
    if (buy) {
        if (!fleet_.available(unit->unit)) {
            return reject("not available");
        }
        if (fleet_.free_spaces() <= 0) {
            return reject("no free parking space");
        }
        if (unit->owned >= kMaxFleetCount) {
            return reject("too many");
        }
        if (money_ < unit->buy_price) {
            return reject("not enough money");
        }
        set_money(std::int64_t{money_} - unit->buy_price);
        ++unit->owned;
        ++fleet_version_;
        raise_economy_event("UnitBought", 0, 0, unit->unit, msg.issuer);
    } else if (sell) {
        if (unit->owned - fleet_deployed(unit->unit) <= 0) {
            return reject("none at the base");
        }
        --unit->owned;
        ++fleet_version_;
        set_money(std::int64_t{money_} + unit->sell_price);
        raise_economy_event("UnitSold", 0, 0, unit->unit, msg.issuer);
    } else {
        if (!world_.exists(deploy->object)) {
            return reject("no such object");
        }
        if (std::any_of(fleet_links_.begin(), fleet_links_.end(),
                        [&](const auto& link) { return link.first == deploy->object; })) {
            return reject("already deployed");
        }
        if (fleet_deployed(unit->unit) >= unit->owned) {
            return reject("none at the base");
        }
        fleet_links_.emplace_back(deploy->object, unit->unit);
    }
    return true;
}

void Simulation::write_fleet(Snapshot& out) const {
    // The deployed counts now; the view is rebuilt only when they or the fleet changed.
    std::vector<std::int32_t> deployed(fleet_.units.size(), 0);
    for (const auto& [object, name] : fleet_links_) {
        if (!world_.exists(object)) {
            continue;
        }
        for (std::size_t i = 0; i < fleet_.units.size(); ++i) {
            if (equal_ci(fleet_.units[i].unit, name)) {
                ++deployed[i];
                break;
            }
        }
    }
    bool same = fleet_view_ && fleet_view_version_ == fleet_version_ && fleet_view_->units.size() == deployed.size();
    for (std::size_t i = 0; same && i < deployed.size(); ++i) {
        same = fleet_view_->units[i].deployed == deployed[i];
    }
    if (!same) {
        Fleet view = fleet_;
        for (std::size_t i = 0; i < view.units.size(); ++i) {
            view.units[i].deployed = deployed[i];
        }
        fleet_view_ = std::make_shared<const Fleet>(std::move(view));
        fleet_view_version_ = fleet_version_;
    }
    out.fleet = fleet_view_;
}

} // namespace oe::sim
