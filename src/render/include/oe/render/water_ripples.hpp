#pragma once

#include "oe/render/water.hpp"

#include <array>
#include <cstdint>

namespace oe::render {

// A bit per wave in each world-space tile. Matches Water in water.frag.
struct RippleGrid {
    struct Wave {
        // High wake segments use centre = start xyz, end age and
        // shape = displacement xy, start age, negative half beam.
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
    void begin(double time, WaterQuality quality = WaterQuality::Low);
    void swimmer(std::uint32_t id, Vec3 at, bool struggling);
    void hull(std::uint32_t id, Vec3 at, Vec2 forward, float half_length, float half_width, float speed);
    const RippleGrid* finish();

  private:
    struct Pulse {
        RippleGrid::Wave wave;
        double born = 0;
        float speed = 0;
    };
    struct Track {
        double start = 0, seen = -1;
        Vec3 origin{}, previous{};
        std::uint32_t id = 0;
    };
    void trail(std::uint32_t id, Vec3 bow, float beam, float speed);
    void store(RippleGrid::Wave wave, float speed);
    void pulse(std::uint32_t id, RippleGrid::Wave wave, float speed, double period);
    WaterQuality quality_ = WaterQuality::Off;
    std::array<Track, RippleGrid::kCapacity> tracks_{};
    RippleGrid grid_;
    std::array<Pulse, RippleGrid::kCapacity> pulses_{};
    unsigned first_ = 0, count_ = 0, bows_ = 0;
    double now_ = -1, last_ = -1;
};

} // namespace oe::render
