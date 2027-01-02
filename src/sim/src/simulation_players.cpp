#include "oe/sim/simulation.hpp"
#include "oe/model/vehicle_type.hpp"

#include <algorithm>

namespace oe::sim {

// --- Players --------------------------------------------------------------------

std::vector<ObjectId> Simulation::group(std::int32_t group) const {
    const auto it = groups_.find(context_player().value);
    if (it == groups_.end() || group < 1 || group > kGroupCount) {
        return {};
    }
    return it->second[static_cast<std::size_t>(group - 1)];
}

const Simulation::PlayerView& Simulation::view_of(PlayerId player) const {
    const auto it = views_.find(player.value);
    return it == views_.end() ? default_view_ : it->second;
}

Simulation::PlayerView& Simulation::edit_view(PlayerId player) {
    return views_.try_emplace(player.value, default_view_).first->second;
}

bool Simulation::is_selected(ObjectId object, PlayerId player) const {
    return (world_.selection_mask(object) & World::player_mask(player)) != 0;
}

void Simulation::set_selected(std::uint32_t slot, PlayerId player, bool selected) {
    if (player == kNoPlayer || player.value > kMaxPlayerId) {
        return;
    }
    const auto mask = world_.selection_mask(world_.id(slot));
    const auto bit = World::player_mask(player);
    world_.set_selection_mask(slot, selected ? mask | bit : mask & ~bit);
}

void Simulation::deselect_all(std::uint32_t slot) {
    world_.set_selection_mask(slot, 0);
}

void Simulation::remove_player(PlayerId player, bool keep_groups) {
    // Removing the last player from a mask erases its entry.
    std::vector<ObjectId> selection;
    world_.for_each_selected(player, [&](ObjectId id) { selection.push_back(id); });
    for (const ObjectId id : selection) {
        set_selected(world_.slot(id), player, false);
    }
    if (!keep_groups)
        groups_.erase(player.value);
    views_.erase(player.value);
}

bool Simulation::may_command(PlayerId player, ObjectId object, std::string* reason) const {
    const std::uint32_t s = world_.slot(object);
    std::string why;
    if (s == World::kNoSlot) {
        why = "no such object";
    } else if (player == kSystemPlayer) {
        // the game itself
    } else if (const auto* p = persons_.find(object); p && (p->injured || p->dead)) {
        why = "person is down";
    } else if (setup_.control) {
        why = setup_.control(player, world_, s);
    } else if (setup_.policy == ControlPolicy::Owner && world_.owner(s) != player) {
        why = "owned by another player";
    }
    if (reason) {
        *reason = why;
    }
    return why.empty();
}

namespace {

constexpr std::int32_t kThwRecoveryType = 100;  // VT_THW_FGRR_RL

// Squad vehicle types of the legacy VehicleType (likely; the same set as the script API's
// is_squad_vehicle): no traffic (taxi, bus, driver car), no getaway car, no TV helicopter.
bool squad_vehicle_type(std::int32_t t) {
    namespace vt = model::vehicle_type;
    return (t > vt::kNone && t <= vt::kAmbulanceRtw && t != vt::kPoliceGetaway) || t == kThwRecoveryType ||
           t == vt::kThwTrailer || t == vt::kThwRescueHeli || t == vt::kFireSquad || t == vt::kPoliceSquad ||
           t == vt::kEvacuationAircraft || t == vt::kAllSquadVehicles;
}

} // namespace

bool Simulation::is_player_unit(ObjectId object) const {
    const std::uint32_t s = world_.slot(object);
    if (s == World::kNoSlot) {
        return false;
    }
    return (world_.flags(s) & kCommandable) || world_.owner(s) != kNoPlayer || is_squad_unit(object);
}

bool Simulation::is_squad_unit(ObjectId object) const {
    const auto s = world_.slot(object);
    if (s == World::kNoSlot) return false;
    switch (world_.kind(s)) {
    case ObjectKind::Person: {
        const PersonState* p = persons_.find(object);
        return p && p->role == PersonRole::Squad;
    }
    case ObjectKind::Vehicle: {
        // Types 100 (THW recovery) and 200 (GTF) without wheels are things a mod made a vehicle of
        // so that scripts can treat them so: KH's standpipe, hydrant, splitter and alarm panels.
        // They are not units (play observation, 2026-12-17); the base game's vehicles of those types
        // all have wheels.
        const std::string& prototype = world_.prototype(s);
        auto it = unit_type_cache_.find(prototype);
        if (it == unit_type_cache_.end()) {
            const model::UnitPrototype* u = unit(object);
            std::int32_t type = u ? u->type : 0;
            namespace vt = model::vehicle_type;
            if (u && u->wheels == 0 && (type == kThwRecoveryType || type == vt::kFireSquad)) {
                type = -1;
            }
            it = unit_type_cache_.emplace(prototype, type).first;
        }
        if (it->second < 0) {
            return false;
        }
        if (const Mover* m = world_.mover(object); m && m->role >= 0) {
            return squad_vehicle_type(m->role); // a script may have changed it
        }
        return squad_vehicle_type(it->second);
    }
    default:
        return false;
    }
}

bool Simulation::selectable_by(PlayerId player, ObjectId object) const {
    const std::uint32_t s = world_.slot(object);
    if (s == World::kNoSlot || (world_.flags(s) & kNotSelectable)) {
        return false;
    }
    if (world_.flags(s) & kHidden) {
        // Mods hide command vehicles that serve as dispatch panels. A script
        // selects the panel and stores it in the player's recall group.
        // Spawned squad-typed panels (e.g. BFERF/KH's Leitstelle_KH) are hidden
        // without an explicit SetCommandable(true).
        const bool commandable = (world_.flags(s) & kCommandable) ||
                                 (!(world_.flags(s) & kCommandabilitySet) && is_squad_unit(object));
        if (world_.kind(s) != ObjectKind::Vehicle || !commandable) {
            return false;
        }
        if (player == kSystemPlayer)
            return true;
        const auto groups = groups_.find(player.value);
        return may_command(player, object) && groups != groups_.end() &&
               std::any_of(groups->second.begin(), groups->second.end(), [&](const auto& group) {
                   return std::find(group.begin(), group.end(), object) != group.end();
               });
    }
    if (player == kSystemPlayer) {
        return true; // scripts select what they like
    }
    if (world_.flags(s) & kPublicSelection) {
        return player.value > 0 && player.value <= kMaxPlayerId;
    }
    // A vehicle a script made uncommandable is busy (an ambulance treating a patient).
    if (world_.kind(s) == ObjectKind::Vehicle && (world_.flags(s) & kCommandabilitySet) &&
        !(world_.flags(s) & kCommandable)) {
        return false;
    }
    // A fallen squad member can still be inspected like any other casualty.
    if (const auto* p = persons_.find(object); p && (p->injured || p->dead)) {
        return player.value > 0 && player.value <= kMaxPlayerId;
    }
    return is_player_unit(object) && may_command(player, object);
}

// --- Commands -------------------------------------------------------------------

bool Simulation::allowed(PlayerId issuer, ObjectId object, std::string& reason) const {
    const std::uint32_t s = world_.slot(object);
    if (s == World::kNoSlot) {
        reason = "no such object";
        return false;
    }
    if (issuer == kSystemPlayer) {
        return true;
    }
    if ((world_.flags(s) & kCommandable) == 0) {
        reason = "not commandable";
        return false;
    }
    return may_command(issuer, object, &reason);
}

} // namespace oe::sim
