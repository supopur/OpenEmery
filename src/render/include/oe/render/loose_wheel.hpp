#pragma once
// A wheel torn off in a crash (docs/presentation.md "Dents"): it rolls away on its own, slows down,
// tips over and comes to lie flat. Looks only: made and moved on the client, nothing here touches
// the simulation (D-093).

#include "oe/core/math.hpp"

#include <cstdint>
#include <functional>

namespace oe::render {

struct LooseWheelStart {
    Vec3 hub;              // world space
    float heading = 0;     // the way it rolls, radians
    float speed = 300;     // world units per second
    float radius = 14;
    float half_width = 5;
    std::uint32_t seed = 0;
};

class LooseWheel {
  public:
    using Ground = std::function<float(float x, float y)>;

    LooseWheel(const LooseWheelStart& start, Ground ground);

    void advance(float seconds);
    bool resting() const { return resting_; }
    // For a wheel whose hub is the origin and whose axle is the Y axis.
    Mat4 pose() const;

  private:
    void step(float dt);

    Ground ground_;
    Vec3 hub_;             // world space
    float radius_, half_width_;
    float heading_, speed_;
    float rolled_ = 0;     // radians about the axle
    float lean_, tipping_ = 0; // radians from upright, and per second
    float hop_, rising_;   // above where it would touch the ground, and per second
    bool resting_ = false;
};

} // namespace oe::render
