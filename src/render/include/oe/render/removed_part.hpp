#pragma once
// Where a part taken off a vehicle is drawn (docs/presentation.md "Removed parts and crews"): the
// vehicle's own mesh, moved off the car and, if asked, laid flat on the ground. Pure maths.

#include "oe/core/math.hpp"

namespace oe::render {

struct PartMove {
    Mat4 base; // the vehicle when the part came off (rigid)
    Vec3 from_offset, to_offset; // world axes, from the part's place on the vehicle
    float from_heading = 0, to_heading = 0; // radians about the vertical through the part's middle
    float ground = 0;                       // world z where it lands (lay)
    double start = 0;                       // simulated seconds
    float seconds = 0;                      // 0: at `to`
    bool lay = false;
    // Tips over its lower outer edge and ends flat, outer face down, on `ground` (`lay` is ignored).
    bool fall = false;
};

// How far along the move is at `time`, 0 to 1.
float part_move_progress(double start, float seconds, double time);

// Takes the place of the vehicle's transform for one part: the part's instance is at
// result * (its place in the vehicle). `box`: the part's bounds in vehicle space. With `lay` the
// thinnest axis of the box turns up (the face away from the vehicle's middle on top) and the box
// ends with its lowest point at `ground`.
// With `fall` the part turns about its lower edge on the side away from the vehicle's middle line
// (vehicle y), slowly at first, while that edge drops to the ground, and bounces once.
Mat4 removed_part_transform(const PartMove& move, const Aabb& box, double time);

} // namespace oe::render
