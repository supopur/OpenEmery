#include "oe/render/water_ripples.hpp"

#include <algorithm>
#include <cmath>

namespace oe::render {
namespace {
constexpr double kLife = 2.25;
constexpr unsigned kCapacity = RippleGrid::kCapacity;

bool valid(Vec3 p) {
    return std::abs(p.x) < 1e8f && std::abs(p.y) < 1e8f && std::abs(p.z) < 1e8f;
}
} // namespace

void WaterRipples::begin(double time) {
    last_ = now_;
    now_ = std::isfinite(time) ? time : 0;
    bows_ = 0;
    if (now_ < last_) {
        count_ = 0;
        last_ = -1;
    }
    while (count_ && now_ - pulses_[first_].born >= kLife) {
        first_ = (first_ + 1) % kCapacity;
        --count_;
    }
}

void WaterRipples::pulse(std::uint32_t id, RippleGrid::Wave wave, float speed, double period) {
    // Offset the strokes of neighbouring swimmers. A slow frame can skip a stroke,
    // but never sends a burst of missed strokes at the latest position.
    const double phase = (id * 2654435761u >> 16) / 65536.0;
    if (last_ >= 0 && std::floor(now_ / period + phase) == std::floor(last_ / period + phase)) return;
    if (count_ == kCapacity) {
        first_ = (first_ + 1) % kCapacity;
        --count_;
    }
    pulses_[(first_ + count_++) % kCapacity] = {wave, now_, speed};
}

void WaterRipples::swimmer(std::uint32_t id, Vec3 at, bool struggling) {
    if (!valid(at)) return;
    pulse(id, {{at.x, at.y, at.z, 7}, {1, 0, 0, struggling ? 1.15f : 0.8f}},
          struggling ? 68.f : 54.f, struggling ? 0.49 : 0.86);
}

void WaterRipples::hull(std::uint32_t id, Vec3 at, Vec2 forward, float half_length, float half_width,
                        float speed) {
    if (!valid(at) || !std::isfinite(speed) || !std::isfinite(half_length) || !std::isfinite(half_width))
        return;
    const float norm = std::sqrt(forward.x * forward.x + forward.y * forward.y);
    if (!(norm > 0.01f) || !std::isfinite(norm)) return;
    const float x = forward.x / norm, y = forward.y / norm;
    const float beam = std::clamp(half_width, 12.f, 180.f);
    const float length = std::clamp(half_length, beam, 600.f);
    const float power = std::clamp(speed / 350.f, 0.f, 1.f);
    if (power > 0 && bows_ < kCapacity) {
        const float bow = length * 0.85f;
        grid_.waves[bows_++] = {{at.x + x * bow, at.y + y * bow, at.z, length * 2 + 580 * power},
                                {x, y, beam, -power}};
    }
    // A moored hull laps along its whole waterline. Under way the prop wash
    // breaks off behind the stern and spreads along the actual path travelled.
    if (speed > 50) {
        pulse(id, {{at.x - x * length, at.y - y * length, at.z, beam * 0.6f},
                   {x, y, 0, 0.7f * power}}, 90, 0.24);
    } else {
        pulse(id, {{at.x, at.y, at.z, beam}, {x, y, length - beam, 0.42f}}, 55, 1.4);
    }
}

const RippleGrid* WaterRipples::finish() {
    const unsigned n = std::min(count_, kCapacity - bows_);
    if (!n && !bows_) return nullptr;
    for (unsigned i = 0; i < n; ++i) {
        const auto& p = pulses_[(first_ + count_ - 1 - i) % kCapacity];
        auto& wave = grid_.waves[bows_ + i];
        wave = p.wave;
        const float age = static_cast<float>(now_ - p.born);
        wave.centre.w += age * p.speed;
        const float fade = 1 - age / static_cast<float>(kLife);
        wave.shape.w *= fade * fade;
    }

    // Only the occupied rectangle needs tiles. Include the whole wake, even
    // when it runs diagonally or its two arms spread beyond the stern.
    constexpr auto side = RippleGrid::kSide;
    std::array<Vec4, kCapacity> bounds;
    float left = 1e9f, bottom = 1e9f, right = -1e9f, top = -1e9f;
    for (unsigned i = 0; i < bows_ + n; ++i) {
        const auto& [c, s] = grid_.waves[i];
        const bool bow = s.w < 0;
        const float half = bow ? c.w * 0.5f : s.z;
        const float x = bow ? c.x - half * s.x : c.x;
        const float y = bow ? c.y - half * s.y : c.y;
        const float r = bow ? s.z + 0.35f * c.w : c.w;
        const float dx = half * std::abs(s.x) + r + 4, dy = half * std::abs(s.y) + r + 4;
        bounds[i] = {x - dx, y - dy, x + dx, y + dy};
        left = std::min(left, x - dx);
        bottom = std::min(bottom, y - dy);
        right = std::max(right, x + dx);
        top = std::max(top, y + dy);
    }
    grid_.transform = {left, bottom, side / (right - left), side / (top - bottom)};
    grid_.masks.fill(0);
    const auto tile = [](float t) { return static_cast<unsigned>(std::clamp(t, 0.f, float(side - 1))); };
    for (unsigned i = 0; i < bows_ + n; ++i) {
        const auto b = bounds[i];
        const unsigned x0 = tile((b.x - left) * grid_.transform.z), x1 = tile((b.z - left) * grid_.transform.z);
        const unsigned y0 = tile((b.y - bottom) * grid_.transform.w), y1 = tile((b.w - bottom) * grid_.transform.w);
        for (unsigned y = y0; y <= y1; ++y)
            for (unsigned x = x0; x <= x1; ++x) grid_.masks[y * side + x] |= 1u << i;
    }
    return &grid_;
}

} // namespace oe::render
