#pragma once

#include "oe/core/math.hpp"

#include <array>
#include <cstdint>

namespace oe::render {

// A bit per wave in each world-space tile. Matches Water in water.frag.
struct RippleGrid {
    struct Wave {
        Vec4 centre; // xyz origin, w outer radius or wake length
        Vec4 shape;  // xy direction, z half segment or beam radius, w amplitude (negative for bow waves)
    };
    static constexpr unsigned kSide = 16, kCapacity = 32;
    Vec4 transform; // xy origin, zw world to tile scale
    std::array<std::uint32_t, kSide * kSide> masks{};
    std::array<Wave, kCapacity> waves{};
};

// Client-side, in interpolated simulation time. Pulses stay where they were shed,
// including after a turn, dive, pickup or stop. No heap storage or simulation writes.
class WaterRipples {
  public:
    void begin(double time);
    void swimmer(std::uint32_t id, Vec3 at, bool struggling);
    void hull(std::uint32_t id, Vec3 at, Vec2 forward, float half_length, float half_width, float speed);
    const RippleGrid* finish();

  private:
    struct Pulse {
        RippleGrid::Wave wave;
        double born = 0;
        float speed = 0;
    };
    void pulse(std::uint32_t id, RippleGrid::Wave wave, float speed, double period);
    RippleGrid grid_;
    std::array<Pulse, RippleGrid::kCapacity> pulses_{};
    unsigned first_ = 0, count_ = 0, bows_ = 0;
    double now_ = -1, last_ = -1;
};

} // namespace oe::render
