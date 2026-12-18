#pragma once
// The collision shapes of a prototype (<PhysicsObject>, docs/formats/e4p.md "Collision shapes").

#include "oe/model/collision.hpp"
#include "oe/model/property_tree.hpp"

#include <vector>

namespace oe::codec::legacy {

// Empty when the prototype has none or its `Collision` attribute is 0. Attached children (doors,
// wheels) are not included.
std::vector<model::CollisionShape> collision_shapes(const model::PropertyDocument& doc);

} // namespace oe::codec::legacy
