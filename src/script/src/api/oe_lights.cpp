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

// A group or beacon name; too long ones are cut to what never matches.
std::string name_of(const char* name) {
    std::string_view v = name ? std::string_view(name) : std::string_view();
    return std::string(v.substr(0, model::kMaxLightName));
}

void beacon(const GameObject* obj, sim::BeaconOp op, const char* name, float a = 0, float b = 0) {
    if (const sim::ObjectId id = object_id(obj)) {
        bridge::execute(sim::cmd::SetBeacon{id, name_of(name), op, a, b});
    }
}

} // namespace

namespace OELights {

void SetResponse(GameObject* obj, bool blue, bool siren) {
    if (const sim::ObjectId id = object_id(obj)) {
        const auto mode = !blue ? sim::Response::None
                                : (siren ? sim::Response::LightsAndSiren : sim::Response::Lights);
        bridge::execute(sim::cmd::SetResponse{id, mode});
    }
}

void SetGroup(GameObject* obj, const char* group, bool on) {
    const std::string name = name_of(group);
    if (const sim::ObjectId id = object_id(obj); id && !name.empty()) {
        bridge::execute(sim::cmd::SetLightGroup{id, name, on});
    }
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

void AllOff(GameObject* obj) {
    if (const sim::ObjectId id = object_id(obj)) {
        bridge::execute(sim::cmd::SetLightGroup{id, {}, false});
    }
}

void SetBeaconSweep(GameObject* obj, float min_degrees, float max_degrees, const char* name) {
    beacon(obj, sim::BeaconOp::Sweep, name, min_degrees, max_degrees);
}

void SetBeaconSpeed(GameObject* obj, float rpm, const char* name) {
    beacon(obj, sim::BeaconOp::Speed, name, rpm);
}

void SetBeaconAngle(GameObject* obj, float degrees, const char* name) {
    beacon(obj, sim::BeaconOp::Angle, name, degrees);
}

void FreezeBeacon(GameObject* obj, bool frozen, const char* name) {
    beacon(obj, frozen ? sim::BeaconOp::Freeze : sim::BeaconOp::Unfreeze, name);
}

void ResetBeacon(GameObject* obj, const char* name) {
    beacon(obj, sim::BeaconOp::Reset, name);
}

void SetSync(GameObject* obj, bool sync) {
    if (const sim::ObjectId id = object_id(obj)) {
        bridge::execute(sim::cmd::SetLightSync{id, sync});
    }
}

} // namespace OELights
} // namespace oe::legacy_api
