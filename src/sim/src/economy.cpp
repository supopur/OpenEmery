// What scripts change of free play's money and fleet (`namespace OEEconomy`) and the values mods
// keep between games (`namespace OEProfile`): the commands, and the events MoneyChanged,
// UnitBought and UnitSold (docs/sim.md "Economy and profile").
#include "oe/sim/simulation.hpp"

#include <algorithm>
#include <limits>
#include <utility>

namespace oe::sim {
namespace {

char lower(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool equal_ci(std::string_view a, std::string_view b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return lower(x) == lower(y); });
}

std::int32_t to_int32(std::int64_t v) {
    return static_cast<std::int32_t>(std::clamp<std::int64_t>(v, std::numeric_limits<std::int32_t>::min(),
                                                              std::numeric_limits<std::int32_t>::max()));
}

} // namespace

void Simulation::raise_economy_event(const char* name, std::int32_t value, std::int32_t change,
                                     std::string text, PlayerId player) {
    EventBus& bus = world_.events();
    if (!bus.has_subscribers(name)) {
        return;
    }
    ScriptEvent ev;
    ev.name = name;
    ev.user = value;
    ev.extra = change;
    ev.text = std::move(text);
    if (player != kSystemPlayer) {
        ev.player = player;
    }
    bus.raise(std::move(ev));
}

void Simulation::set_money(std::int64_t money) {
    const std::int32_t old = money_;
    money_ = to_int32(money);
    if (money_ != old) {
        raise_economy_event("MoneyChanged", money_, to_int32(std::int64_t{money_} - old), {});
    }
}

bool Simulation::is_unit_id(std::string_view name) const {
    return unit_ids_.empty() ||
           std::any_of(unit_ids_.begin(), unit_ids_.end(), [&](const std::string& id) { return equal_ci(id, name); });
}

DataOwner Simulation::profile_owner(std::string_view mod) const {
    for (std::size_t i = 0; i < profile_mods_.size(); ++i) {
        if (profile_mods_[i].id == mod) {
            return DataOwner::profile(static_cast<std::uint32_t>(i + 1));
        }
    }
    return DataOwner::profile(0);
}

std::vector<std::pair<std::string, DataValue>> Simulation::profile_values(std::size_t index) const {
    std::vector<std::pair<std::string, DataValue>> out;
    if (index >= profile_mods_.size()) {
        return out;
    }
    const DataStore& data = world_.data();
    const DataOwner owner = DataOwner::profile(static_cast<std::uint32_t>(index + 1));
    for (const std::string_view key : data.keys(owner)) {
        DataValue value;
        if (data.get(owner, key, value)) {
            out.emplace_back(std::string(key), std::move(value));
        }
    }
    return out;
}

void Simulation::continue_economy_from(const Simulation& previous) {
    fleet_.unavailable = previous.fleet_.unavailable;
    ++fleet_version_;
    unit_ids_ = previous.unit_ids_;
    // Through the command, so that only what differs from the loaded files counts as a change.
    for (std::size_t i = 0; i < previous.profile_mod_count(); ++i) {
        for (auto& [key, value] : previous.profile_values(i)) {
            apply(CommandMessage{kSystemPlayer,
                                 cmd::SetProfileData{previous.profile_mod_name(i), key, std::move(value)}});
        }
    }
}

bool Simulation::apply_economy(const CommandMessage& msg) {
    const Command& command = msg.command;
    const auto* owned = command.get_if<cmd::SetFleetOwned>();
    const auto* price = command.get_if<cmd::SetFleetPrice>();
    const auto* available = command.get_if<cmd::SetUnitAvailable>();
    const auto* set = command.get_if<cmd::SetProfileData>();
    const auto* remove = command.get_if<cmd::RemoveProfileData>();
    if (!owned && !price && !available && !set && !remove) {
        return false;
    }
    const auto reject = [&](std::string why) {
        events_.push_back(event::CommandRejected{msg.issuer, static_cast<std::uint16_t>(command.index()),
                                                 std::move(why)});
        return true;
    };
    if (msg.issuer != kSystemPlayer) {
        return reject("only the game may do this");
    }
    if (owned || price) {
        FleetUnit* unit = fleet_.find(owned ? owned->unit : price->unit);
        if (!fleet_.active || !unit) {
            return reject("no such unit in the fleet");
        }
        if (owned) {
            std::erase_if(fleet_links_, [this](const auto& link) { return !world_.exists(link.first); });
            if (owned->count < 0 || owned->count > kMaxFleetCount || owned->count < fleet_deployed(unit->unit)) {
                return reject("bad number of vehicles");
            }
            unit->owned = owned->count;
        } else {
            if (price->cost < 0 || price->sale < 0) {
                return reject("a price below zero");
            }
            unit->buy_price = price->cost;
            unit->sell_price = price->sale;
        }
        ++fleet_version_;
    } else if (available) {
        const std::string& name = available->unit;
        if (name.empty() || name.size() > kMaxFleetUnitName) {
            return reject("bad unit name");
        }
        if (!is_unit_id(name)) {
            return reject("no such unit");
        }
        const auto found = std::find_if(fleet_.unavailable.begin(), fleet_.unavailable.end(),
                                        [&](const std::string& other) { return equal_ci(other, name); });
        if (available->available && found != fleet_.unavailable.end()) {
            fleet_.unavailable.erase(found);
            ++fleet_version_;
        } else if (!available->available && found == fleet_.unavailable.end()) {
            if (fleet_.unavailable.size() >= kMaxFleetUnits) {
                return reject("too many units out of service");
            }
            fleet_.unavailable.push_back(name);
            ++fleet_version_;
        }
    } else if (set) {
        const std::string mod = profile_mod_id(set->mod);
        DataOwner owner = profile_owner(mod);
        const bool known = owner.id != 0;
        if (!known) {
            if (profile_mods_.size() >= kMaxProfileMods) {
                return reject("too many mods keep values");
            }
            owner = DataOwner::profile(static_cast<std::uint32_t>(profile_mods_.size() + 1));
        }
        DataStore& data = world_.data();
        if (const DataStatus status = data.check_set(owner, set->key, set->value); status != DataStatus::Ok) {
            return reject("profile '" + set->key.substr(0, kMaxDataKeyLength) + "': " + data_status_text(status));
        }
        DataValue old;
        if (data.get(owner, set->key, old) && old == set->value) {
            return true;
        }
        if (!known) {
            profile_mods_.push_back({mod, 0});
        }
        data.set(owner, set->key, set->value);
        ++profile_mods_[owner.id - 1].changes;
    } else {
        const DataOwner owner = profile_owner(profile_mod_id(remove->mod));
        if (owner.id != 0 && world_.data().remove(owner, remove->key)) {
            ++profile_mods_[owner.id - 1].changes;
        }
    }
    return true;
}

} // namespace oe::sim
