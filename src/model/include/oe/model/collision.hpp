#pragma once
// The collision shapes of a prototype: what stands in the way of vehicles and people and what
// the pointer can hit. In the prototype's own space; an object puts them in the world with its
// position and rotation (world = position + rotation * local).

#include "oe/core/math.hpp"

#include <cstdint>

namespace oe::model {

struct CollisionShape {
    enum class Type : std::uint8_t { Box, Sphere, Cylinder };
    Type type = Type::Box;
    Vec3 centre;
    Vec3 half;     // box: half the sides; sphere: all the radius; cylinder: radius, radius, half length
    Mat3 rotation; // of the shape's axes (a cylinder stands along its Z)
    bool operator==(const CollisionShape&) const = default;
};

} // namespace oe::model
