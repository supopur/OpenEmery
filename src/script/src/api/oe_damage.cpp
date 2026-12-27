// OpenEmery OEDamage namespace (api/openemery/damage.json): dents, crushed doors and debris
// of vehicles (docs/modding/openemery-api.md). The engine only bends and reports: what a dent
// means for the people inside is the mod's rule. A NULL, removed or non-vehicle object, or a
// command the simulation refuses, gives false or zero.
#include "api/vehicle_ref.hpp"

#include "legacy_api.hpp"
#include "oe/sim/scene.hpp"

#include <cstddef>
#include <vector>

namespace oe::legacy_api::OEDamage {
namespace {

std::size_t dent_count(sim::ObjectId id) {
    const auto* dents = id ? bridge::simulation()->dents(id) : nullptr;
    return dents ? dents->size() : 0;
}

oe::model::DoorCrush crush_of(GameObject* v) {
    const sim::ObjectId id = vehicle_ref(v);
    return id ? bridge::simulation()->door_crush(id) : oe::model::DoorCrush{};
}

} // namespace

bool Dent(GameObject* v, const Vector& point, const Vector& direction, float depth) {
    const sim::ObjectId id = vehicle_ref(v);
    if (!id) {
        return false;
    }
    const auto* before = bridge::simulation()->dents(id);
    const std::vector<sim::Dent> old = before ? *before : std::vector<sim::Dent>{};
    bridge::execute(sim::cmd::DentVehicle{id, bridge::vec_from_legacy(point), bridge::vec_from_legacy(direction),
                                          depth});
    const auto* after = bridge::simulation()->dents(id);
    return after && *after != old; // refused, or too shallow to add anything: unchanged
}

int GetDentCount(GameObject* v) {
    return static_cast<int>(dent_count(vehicle_ref(v)));
}

bool Repair(GameObject* v) {
    const sim::ObjectId id = vehicle_ref(v);
    if (!id) {
        return false;
    }
    const sim::VehicleParts* removed = bridge::simulation()->removed_parts(id);
    if (dent_count(id) == 0 && (!removed || removed->parts.empty())) {
        return false;
    }
    return bridge::try_execute(sim::cmd::RepairVehicle{id});
}

float GetDoorPush(GameObject* v) {
    return crush_of(v).push;
}

float GetDoorShorten(GameObject* v) {
    return crush_of(v).shorten;
}

bool ThrowDebris(GameObject* v, const Vector& point, const Vector& out, float strength) {
    const sim::ObjectId id = vehicle_ref(v);
    return id && bridge::try_execute(sim::cmd::ThrowDebris{id, bridge::vec_from_legacy(point),
                                                           bridge::vec_from_legacy(out), strength});
}

} // namespace oe::legacy_api::OEDamage
