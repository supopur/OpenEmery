// OpenEmery OEMap namespace (api/openemery/map.json): areas, paths and spawners made while the
// game runs (docs/modding/openemery-api.md). The simulation does all of it; these only ask it
// and send commands. A NULL or unknown name, or a command the simulation refuses, gives false,
// zero or "".
#include "api/bridge.hpp"

#include "legacy_api.hpp"

#include <algorithm>
#include <optional>
#include <string>

namespace oe::legacy_api::OEMap {
namespace {

bool ready(const char* name) { return bridge::simulation() && name && *name; }

// The first area of this name that is there.
std::optional<std::size_t> area_index(const char* name) {
    if (!ready(name)) {
        return std::nullopt;
    }
    const sim::Simulation& s = *bridge::simulation();
    for (std::size_t i = 0; i < s.num_virtual_objects(); ++i) {
        if (s.virtual_object_alive(i) && bridge::equal_ci(s.virtual_object_name(i), name)) {
            return i;
        }
    }
    return std::nullopt;
}

const sim::Simulation::MapPath* path_of(const char* name) {
    return ready(name) ? bridge::simulation()->find_map_path(name) : nullptr;
}

std::optional<sim::Simulation::SpawnerState> spawner_of(const char* name) {
    if (!ready(name)) {
        return std::nullopt;
    }
    return bridge::simulation()->spawner_state(name);
}

template <class C> bool send(const char* name, C command) {
    return ready(name) && bridge::try_execute(std::move(command));
}

std::string text(const char* s) { return s ? s : ""; }

} // namespace

bool CreateCircle(const char* name, const Vector& centre, float radius) {
    return send(name, sim::cmd::CreateArea{text(name), true, bridge::vec_from_legacy(centre), {}, radius});
}

bool CreateBox(const char* name, const Vector& a, const Vector& b) {
    return send(name, sim::cmd::CreateArea{text(name), false, bridge::vec_from_legacy(a),
                                           bridge::vec_from_legacy(b), 0.0f});
}

bool RemoveArea(const char* name) {
    return send(name, sim::cmd::RemoveArea{text(name)});
}

bool HasArea(const char* name) { return area_index(name).has_value(); }

bool SetAreaTerrain(const char* name, const char* terrain) {
    if (!terrain || !area_index(name)) {
        return false;
    }
    // Every area of the name, as a mod's gate made of several.
    const sim::Simulation& s = *bridge::simulation();
    bool accepted = true;
    for (std::size_t i = 0; i < s.num_virtual_objects(); ++i) {
        if (s.virtual_object_alive(i) && bridge::equal_ci(s.virtual_object_name(i), name)) {
            accepted = bridge::try_execute(sim::cmd::SetAreaTerrain{static_cast<std::uint32_t>(i), terrain}) &&
                       accepted;
        }
    }
    return accepted;
}

const char* GetAreaTerrain(const char* name) {
    const auto area = area_index(name);
    if (!area) {
        return "";
    }
    return bridge::intern_name(bridge::simulation()->virtual_object_terrain(*area));
}

bool CreatePath(const char* name) { return send(name, sim::cmd::CreatePath{text(name)}); }

bool AddPathPoint(const char* name, const Vector& point) {
    return send(name, sim::cmd::AddPathPoint{text(name), bridge::vec_from_legacy(point)});
}

bool SetPathLoop(const char* name, bool loop) { return send(name, sim::cmd::SetPathLoop{text(name), loop}); }

bool RemovePath(const char* name) { return send(name, sim::cmd::RemovePath{text(name)}); }

bool HasPath(const char* name) { return path_of(name) != nullptr; }

bool IsPathLoop(const char* name) {
    const auto* path = path_of(name);
    return path && path->mode == 2;
}

int GetPathPointCount(const char* name) {
    const auto* path = path_of(name);
    return path ? static_cast<int>(path->points.size()) : 0;
}

bool CreateSpawner(const char* name, const char* path, float interval, int limit) {
    return path && send(name, sim::cmd::CreateSpawner{text(name), path, interval, limit});
}

bool AddSpawnPrototype(const char* name, const char* prototype, float weight) {
    return prototype && send(name, sim::cmd::AddSpawnPrototype{text(name), prototype, weight});
}

bool SetSpawnerEnabled(const char* name, bool on) {
    return spawner_of(name) && bridge::try_execute(sim::cmd::SetSpawnPointEnabled{name, on});
}

bool SetSpawnerInterval(const char* name, float seconds) {
    return send(name, sim::cmd::SetSpawnerInterval{text(name), seconds});
}

bool SetSpawnerLimit(const char* name, int limit) {
    return send(name, sim::cmd::SetSpawnerLimit{text(name), limit});
}

bool RemoveSpawner(const char* name) { return send(name, sim::cmd::RemoveSpawner{text(name)}); }

bool HasSpawner(const char* name) { return spawner_of(name).has_value(); }

bool IsSpawnerEnabled(const char* name) {
    const auto sp = spawner_of(name);
    return sp && sp->enabled;
}

float GetSpawnerInterval(const char* name) {
    const auto sp = spawner_of(name);
    return sp ? sp->interval : 0.0f;
}

int GetSpawnerLimit(const char* name) {
    const auto sp = spawner_of(name);
    return sp ? sp->limit : 0;
}

const char* GetSpawnerPath(const char* name) {
    const auto sp = spawner_of(name);
    return sp ? bridge::intern_name(sp->path) : "";
}

} // namespace oe::legacy_api::OEMap
