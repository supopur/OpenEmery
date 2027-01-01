// OpenEmery OELights namespace (api/openemery/lights.json): the light groups and beacons of a
// vehicle with a light sidecar (docs/modding/vehicle-lights.md). The simulation keeps the
// names and settings; every change goes through a command (sim::cmd::SetLightGroup,
// SetBeacon, SetLightSync). Traffic advisor groups also direct traffic on the server.
#include "api/bridge.hpp"

#include "legacy_api.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

namespace oe::legacy_api {
namespace {

sim::ObjectId object_id(const GameObject* obj) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !bridge::valid_ptr(obj)) {
        return sim::kNoObject;
    }
    const sim::ObjectId id = bridge::as_object(*obj);
    return id && s->world().exists(id) ? id : sim::kNoObject;
}

// Keep one byte beyond the limit. The command rejects an overlong path instead
// of switching a different group or beacon whose name happens to be its prefix.
std::string name_of(const char* name) {
    std::string_view v = name ? std::string_view(name) : std::string_view();
    return std::string(v.substr(0, model::kMaxLightName + 1));
}

bool beacon(const GameObject* obj, sim::BeaconOp op, const char* name, float a = 0, float b = 0) {
    const sim::ObjectId id = object_id(obj);
    return id && bridge::try_execute(sim::cmd::SetBeacon{id, name_of(name), op, a, b});
}

// What a script set for this beacon, or else for all of them, that has `flag`.
const model::BeaconControl* beacon_control(const GameObject* obj, const char* name,
                                           bool model::BeaconControl::*flag) {
    const sim::ObjectId id = object_id(obj);
    if (!id) {
        return nullptr;
    }
    const std::string wanted = name_of(name);
    const model::BeaconControl* all = nullptr;
    for (const model::BeaconControl& c : bridge::simulation()->world().lights(id).beacons) {
        if (c.beacon == wanted) {
            return c.*flag ? &c : nullptr;
        }
        if (c.beacon.empty() && c.*flag) {
            all = &c;
        }
    }
    return all;
}

} // namespace

namespace OELights {

bool SetResponse(GameObject* obj, bool blue, bool siren) {
    const sim::ObjectId id = object_id(obj);
    if (!id) {
        return false;
    }
    const auto mode = !blue ? sim::Response::None
                            : (siren ? sim::Response::LightsAndSiren : sim::Response::Lights);
    return bridge::try_execute(sim::cmd::SetResponse{id, mode});
}

bool SetGroup(GameObject* obj, const char* group, bool on) {
    const std::string name = name_of(group);
    const sim::ObjectId id = object_id(obj);
    return id && !name.empty() && bridge::try_execute(sim::cmd::SetLightGroup{id, name, on});
}

bool HasGroup(GameObject* obj, const char* group) {
    const sim::ObjectId id = object_id(obj);
    const model::UnitPrototype* unit = id ? bridge::simulation()->unit(id) : nullptr;
    return unit && std::binary_search(unit->light_groups.begin(), unit->light_groups.end(), name_of(group));
}

bool IsGroupOn(GameObject* obj, const char* group) {
    const sim::ObjectId id = object_id(obj);
    if (!id) {
        return false;
    }
    const auto& on = bridge::simulation()->world().lights(id).groups_on;
    return std::binary_search(on.begin(), on.end(), name_of(group));
}

bool AllOff(GameObject* obj) {
    const sim::ObjectId id = object_id(obj);
    return id && bridge::try_execute(sim::cmd::SetLightGroup{id, {}, false});
}

bool SetBeaconSweep(GameObject* obj, float min_degrees, float max_degrees, const char* name) {
    return beacon(obj, sim::BeaconOp::Sweep, name, min_degrees, max_degrees);
}

bool SetBeaconSpeed(GameObject* obj, float rpm, const char* name) {
    return beacon(obj, sim::BeaconOp::Speed, name, rpm);
}

bool SetBeaconAngle(GameObject* obj, float degrees, const char* name) {
    return beacon(obj, sim::BeaconOp::Angle, name, degrees);
}

bool FreezeBeacon(GameObject* obj, bool frozen, const char* name) {
    return beacon(obj, frozen ? sim::BeaconOp::Freeze : sim::BeaconOp::Unfreeze, name);
}

bool ResetBeacon(GameObject* obj, const char* name) {
    return beacon(obj, sim::BeaconOp::Reset, name);
}

bool SetSync(GameObject* obj, bool sync) {
    const sim::ObjectId id = object_id(obj);
    return id && bridge::try_execute(sim::cmd::SetLightSync{id, sync});
}

// `name` as SetBeacon* takes it; NULL or "": any beacon at all.
bool HasBeacon(GameObject* obj, const char* name) {
    const sim::ObjectId id = object_id(obj);
    const model::UnitPrototype* unit = id ? bridge::simulation()->unit(id) : nullptr;
    if (!unit) {
        return false;
    }
    const std::string n = name_of(name);
    return n.empty() ? !unit->beacons.empty()
                     : std::binary_search(unit->beacons.begin(), unit->beacons.end(), n);
}

int GroupCount(GameObject* obj) {
    const sim::ObjectId id = object_id(obj);
    const model::UnitPrototype* unit = id ? bridge::simulation()->unit(id) : nullptr;
    return unit ? static_cast<int>(unit->light_groups.size()) : 0;
}

const char* GroupName(GameObject* obj, int index) {
    const sim::ObjectId id = object_id(obj);
    const model::UnitPrototype* unit = id ? bridge::simulation()->unit(id) : nullptr;
    const bool there = unit && index >= 0 && static_cast<std::size_t>(index) < unit->light_groups.size();
    return bridge::intern_name(there ? std::string_view(unit->light_groups[index]) : std::string_view());
}

// Turns a minute a script set; 0 when none did (the sidecar's own speed then applies).
float GetBeaconSpeed(GameObject* obj, const char* name) {
    const model::BeaconControl* c = beacon_control(obj, name, &model::BeaconControl::has_rpm);
    return c ? c->rpm : 0.0f;
}

bool IsBeaconFrozen(GameObject* obj, const char* name) {
    return beacon_control(obj, name, &model::BeaconControl::frozen) != nullptr;
}

// SetSync's setting: -1 as the sidecar says, 0 off, 1 on.
int GetSync(GameObject* obj) {
    const sim::ObjectId id = object_id(obj);
    return id ? static_cast<int>(bridge::simulation()->world().lights(id).sync) - 1 : -1;
}

} // namespace OELights
} // namespace oe::legacy_api
