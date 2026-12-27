#pragma once
// Dents in rigid models: where the metal round a blow goes. A pure function of the position in
// the vehicle, so what is drawn (render/dents.hpp) and what the simulation decides from it
// (Simulation::door_crush) agree.

#include "oe/core/math.hpp"

#include <span>

namespace oe::model {

// One blow, in the vehicle's space (+X forward, Z up).
struct Dent {
    Vec3 point;      // on the side of the undamaged vehicle's box
    Vec3 direction;  // unit length, level, into the vehicle
    float depth = 0; // how far the middle is pushed in, world units
    bool operator==(const Dent&) const = default;
};

// Depths into the vehicle until nothing moves; above 2.5 the metal behind never passes through
// what is in front of it.
inline constexpr float kDentReach = 3.6f;

// Of the dented patch, around the blow's line.
float dent_radius(const Dent& dent);
// Whether the dent bends anything: a positive depth, a unit direction, finite numbers.
bool dent_usable(const Dent& dent);
// Where a point of the undamaged vehicle ends up.
Vec3 dented_point(std::span<const Dent> dents, Vec3 p);

// What dents did to a door's opening, world units.
struct DoorCrush {
    float push = 0;    // how far its frame is pushed towards the vehicle's centre line
    float shorten = 0; // how much shorter it is along the vehicle
};

// The opening runs backwards from the hinge (the door's position), from 0.2 to 0.75 of the
// body's height, on the hinge's side of a body `half_width` wide each way.
DoorCrush door_crush(std::span<const Dent> dents, Vec3 hinge, float half_width, float height);

} // namespace oe::model
