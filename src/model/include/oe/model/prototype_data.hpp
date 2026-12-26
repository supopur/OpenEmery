#pragma once
// What the simulation needs from one prototype, read when a unit is first made from it
// (sim::SimSetup::load_prototype). Format-free: the legacy codec fills it.

#include "oe/model/collision.hpp"
#include "oe/model/fire_data.hpp"
#include "oe/model/unit.hpp"

#include <optional>
#include <vector>
#include <utility>

namespace oe::model {

struct PrototypeData {
    std::optional<UnitPrototype> unit;
    std::optional<FirePrototype> fire;
    std::optional<std::pair<float, float>> size; // length (along the heading) and width
    std::vector<CollisionShape> airframe; // local shapes for helicopter landing clearance
};

} // namespace oe::model
