// Game-level queries and settings: mode, time/time-of-day, terrain/water queries,
// actor lookup, string table lookup, prefix helper, and global event frequency factor.
#include "api/bridge.hpp"
#include "host_hooks.hpp"

#include "legacy_api.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>

namespace oe::legacy_api {

namespace Game {

bool LoadMap(const char* path) {
    return path && oe::script::detail::request_map(path);
}

bool IsFreeplay() {
    sim::Simulation* s = bridge::simulation();
    return s ? s->is_freeplay() : false;
}

bool IsMultiplayer() {
    const auto* s = bridge::simulation();
    return s && s->is_multiplayer();
}

float GetTime() {
    sim::Simulation* s = bridge::simulation();
    return s ? static_cast<float>(s->time()) : 0.0f;
}

void GetTime(int& hours, int& minutes, int& seconds) {
    sim::Simulation* s = bridge::simulation();
    if (!s) {
        hours = 0;
        minutes = 0;
        seconds = 0;
        return;
    }
    int total = static_cast<int>(std::floor(s->time_of_day())) % 86400;
    if (total < 0) {
        total += 86400;
    }
    hours = total / 3600;
    minutes = (total % 3600) / 60;
    seconds = total % 60;
}

void SetTime(int hours, int minutes, int seconds) {
    const std::int64_t total = std::int64_t{hours} * 3600 + std::int64_t{minutes} * 60 + seconds;
    std::int64_t wrapped = total % 86400;
    if (wrapped < 0) {
        wrapped += 86400;
    }
    bridge::execute(sim::cmd::SetTimeOfDay{static_cast<float>(wrapped)});
}

float GetLastTickDuration() {
    sim::Simulation* s = bridge::simulation();
    return s ? s->dt() : 0.0f;
}

bool HasNamePrefix(const char* name, const char* prefix) {
    if (!name || !prefix) {
        return false;
    }
    return bridge::starts_with_ci(name, prefix);
}

Actor GetActor(int id) {
    Actor out;
    sim::Simulation* s = bridge::simulation();
    if (!s || id <= 0) {
        return out;
    }
    const auto raw = static_cast<std::uint32_t>(id);
    if (raw > bridge::kTriggerIdBase && raw - bridge::kTriggerIdBase <= s->num_triggers()) {
        out.oe_kind_ = bridge::kTrigger;
        out.oe_id_ = raw - bridge::kTriggerIdBase;
        return out;
    }
    if (raw > bridge::kPathIdBase && raw - bridge::kPathIdBase <= s->paths().size()) {
        out.oe_kind_ = bridge::kPath;
        out.oe_id_ = raw - bridge::kPathIdBase;
        return out;
    }
    if (raw > bridge::kFireIdBase) {
        const sim::FireId fire{raw - bridge::kFireIdBase};
        if (s->fire().fire(fire)) {
            out.oe_kind_ = bridge::kFire;
            out.oe_id_ = fire.value;
            return out;
        }
    }
    // Virtual objects have their own range of ids (Actor::GetID): scripts keep one in a plain
    // int and look the place up again later.
    if (raw > bridge::kAreaIdBase && raw - bridge::kAreaIdBase <= s->num_virtual_objects()) {
        out.oe_kind_ = bridge::kArea;
        out.oe_id_ = raw - bridge::kAreaIdBase;
        return out;
    }
    if (raw > bridge::kSpawnIdBase && raw - bridge::kSpawnIdBase <= s->num_spawn_points()) {
        out.oe_kind_ = bridge::kSpawn;
        out.oe_id_ = raw - bridge::kSpawnIdBase;
        return out;
    }
    if (s->world().exists(sim::ObjectId{raw})) {
        out.oe_kind_ = bridge::kObject;
        out.oe_id_ = raw;
        return out;
    }
    return out;
}

float GetGroundHeight(float x, float y) {
    sim::Simulation* s = bridge::simulation();
    return s ? s->ground_height(x, y) : 0.0f;
}

float GetFloorHeight(float x, float y) {
    // **likely**: Simulation::ground_height includes street/bridge decks and terrain;
    // building roofs and walkable object floors are not tracked separately yet.
    sim::Simulation* s = bridge::simulation();
    return s ? s->ground_height(x, y) : 0.0f;
}

bool IsWater(const Vector& pos, bool /*checkDeepWater*/) {
    // **likely**: NavGrid::water_cell checks (Boat && !Car), which excludes bridges;
    // shallow vs deep water is not distinguished separately by NavGrid yet.
    sim::Simulation* s = bridge::simulation();
    if (!s) {
        return false;
    }
    if (const auto cell = s->grid().cell_at(pos.x, pos.y)) {
        return s->grid().water_cell(*cell);
    }
    return false;
}

bool GetGameString(const char* name, char* buffer, int max_length) {
    if (!name || !buffer || max_length <= 0) {
        return false;
    }
    // **likely**: returns the key itself in `buffer` when the host's lookup hook is unset
    // or finds nothing (mods compare output to the key to detect missing entries), and
    // returns whether an entry was found.
    const std::optional<std::string> found = script::detail::game_string(name);
    const std::string_view text = found ? std::string_view(*found) : std::string_view(name);
    const auto size = script::detail::output_buffer_size(buffer, static_cast<std::size_t>(max_length));
    const std::size_t n = std::min(text.size(), size - 1);
    if (n > 0) {
        std::memcpy(buffer, text.data(), n);
    }
    buffer[n] = '\0';
    return found.has_value();
}

float GetGlobalEventFrequencyFactor() {
    const sim::Simulation* s = bridge::simulation();
    return s ? s->event_frequency_factor() : 1.0f;
}

void SetGlobalEventFrequencyFactor(float factor) {
    if (bridge::simulation()) {
        bridge::execute(sim::cmd::SetEventFrequency{factor});
    }
}

} // namespace Game
} // namespace oe::legacy_api

namespace oe::legacy_api::Game {

// How fast the day passes: **likely** clock seconds per second (Montana fits its shift into
// the hours left with it).
void SetTimeSpeed(int speed) {
    bridge::execute(sim::cmd::SetDaySpeed{static_cast<float>(speed)});
}

int GetTimeSpeed() {
    const sim::Simulation* s = bridge::simulation();
    return s ? static_cast<int>(s->day_speed()) : 1;
}

float UnitsToMeters(float units) {
    return units * 0.02f;
}

float MetersToUnits(float meters) {
    return meters * 50.0f;
}

namespace {

bool exists_open_house(bool want_ground_entrance) {
    const sim::Simulation* s = bridge::simulation();
    if (!s) {
        return false;
    }
    const sim::World& w = s->world();
    for (std::uint32_t slot = 0; slot < w.size(); ++slot) {
        if (w.kind(slot) != sim::ObjectKind::OpenHouse || (w.flags(slot) & sim::kHidden) != 0) {
            continue;
        }
        const sim::ObjectId id = w.id(slot);
        const auto* u = s->unit(id);
        if (!u || u->has_ground_entrance() != want_ground_entrance) {
            continue;
        }
        if (s->fire().max_energy(id) > 0.0f && s->fire().energy(id) <= 0.0f) {
            continue;
        }
        return true;
    }
    return false;
}

bool has_active_fire_target(const sim::Simulation& s, const sim::World& w, std::uint32_t slot, sim::ObjectId id) {
    return w.kind(slot) == sim::ObjectKind::Vehicle ? !s.fire().destroyed(id)
                                                    : s.fire().num_active_fire_children(id) > 0;
}

} // namespace

bool ExistsAccessibleHouse() {
    return exists_open_house(true);
}

bool ExistsFreeDLKInstallPosition() {
    return exists_open_house(false);
}

bool ExistsCutableObject() {
    const sim::Simulation* s = bridge::simulation();
    if (!s) {
        return false;
    }
    const sim::World& w = s->world();
    for (std::uint32_t slot = 0; slot < w.size(); ++slot) {
        if ((w.flags(slot) & sim::kHidden) != 0) {
            continue;
        }
        const sim::ObjectId id = w.id(slot);
        if ((s->object_flags(id) & OF_CUTABLE) != 0) {
            return true;
        }
    }
    return false;
}

bool ExistsCoolableobject() {
    const sim::Simulation* s = bridge::simulation();
    if (!s) {
        return false;
    }
    const sim::World& w = s->world();
    for (std::uint32_t slot = 0; slot < w.size(); ++slot) {
        if ((w.flags(slot) & sim::kHidden) != 0) {
            continue;
        }
        const sim::ObjectId id = w.id(slot);
        if ((s->object_flags(id) & OF_COOLABLE) != 0 && !s->fire().is_burning(id) &&
            has_active_fire_target(*s, w, slot, id)) {
            return true;
        }
    }
    return false;
}

bool ExistsExtinguishableObject() {
    const sim::Simulation* s = bridge::simulation();
    if (!s) {
        return false;
    }
    const sim::World& w = s->world();
    for (std::uint32_t slot = 0; slot < w.size(); ++slot) {
        if ((w.flags(slot) & sim::kHidden) != 0) {
            continue;
        }
        const sim::ObjectId id = w.id(slot);
        if (s->fire().is_burning(id) && has_active_fire_target(*s, w, slot, id)) {
            return true;
        }
    }
    return false;
}

bool ExistsLockedHouse() {
    const sim::Simulation* s = bridge::simulation();
    if (!s) {
        return false;
    }
    const sim::World& w = s->world();
    for (std::uint32_t slot = 0; slot < w.size(); ++slot) {
        if (w.kind(slot) != sim::ObjectKind::OpenHouse || (w.flags(slot) & sim::kHidden) != 0) {
            continue;
        }
        const sim::ObjectId id = w.id(slot);
        const auto& doors = w.house_state(id).doors;
        for (const auto& [door_id, state] : doors) {
            if (state.second) {
                return true;
            }
        }
    }
    return false;
}

bool ExistsAskablePerson() {
    const sim::Simulation* s = bridge::simulation();
    if (!s) {
        return false;
    }
    const sim::World& w = s->world();
    for (std::uint32_t slot = 0; slot < w.size(); ++slot) {
        if (w.kind(slot) != sim::ObjectKind::Person || (w.flags(slot) & sim::kHidden) != 0) {
            continue;
        }
        const sim::PersonState* p = s->persons().find(w.id(slot));
        if (p && p->can_be_asked && !p->dead && !p->injured && !p->arrested) {
            return true;
        }
    }
    return false;
}

bool ExistsFreeDLK() {
    const sim::Simulation* s = bridge::simulation();
    if (!s) {
        return false;
    }
    const sim::World& w = s->world();
    for (std::uint32_t slot = 0; slot < w.size(); ++slot) {
        if (w.kind(slot) != sim::ObjectKind::Vehicle || (w.flags(slot) & sim::kHidden) != 0) {
            continue;
        }
        const sim::ObjectId id = w.id(slot);
        const auto* u = s->unit(id);
        if (!u || u->type != VT_FIREFIGHTERS_DLK || s->fire().destroyed(id)) {
            continue;
        }
        const sim::LadderState& l = w.ladder(id);
        if (!l.basket_person) {
            return true;
        }
    }
    return false;
}

bool ExistsRepairableCar() {
    const sim::Simulation* s = bridge::simulation();
    if (!s) {
        return false;
    }
    const sim::World& w = s->world();
    for (std::uint32_t slot = 0; slot < w.size(); ++slot) {
        if (w.kind(slot) != sim::ObjectKind::Vehicle || (w.flags(slot) & sim::kHidden) != 0) {
            continue;
        }
        const sim::ObjectId id = w.id(slot);
        const auto* u = s->unit(id);
        if (!u) {
            continue;
        }
        const auto vt = static_cast<VehicleType>(u->type);
        if (vt == VT_NOSQUAD || (vt >= VT_TAXI && vt <= VT_TV_HELI)) {
            continue;
        }
        const float max_e = s->fire().max_energy(id);
        const float e = s->fire().energy(id);
        if (!s->fire().destroyed(id) && !s->fire().exploded(id) && max_e > 0.0f && e > 0.1f * max_e && e < max_e) {
            return true;
        }
    }
    return false;
}

} // namespace oe::legacy_api::Game
