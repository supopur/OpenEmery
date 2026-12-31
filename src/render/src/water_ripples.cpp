#include "oe/render/water_ripples.hpp"

#include <algorithm>
#include <cmath>

namespace oe::render {
namespace {
constexpr double kLife = 2.25;
constexpr double kTrailLife = 4.5; // also in water.frag
constexpr double kSample = 0.24;
constexpr unsigned kCapacity = RippleGrid::kCapacity;

bool valid(Vec3 p) {
    return std::abs(p.x) < 1e8f && std::abs(p.y) < 1e8f && std::abs(p.z) < 1e8f;
}
} // namespace

void WaterRipples::begin(double time, WaterQuality quality) {
    last_ = now_;
    now_ = std::isfinite(time) ? time : 0;
    bows_ = 0;
    if (now_ < last_ || quality_ != quality) {
        tracks_ = {};
        quality_ = quality;
        count_ = 0;
        last_ = -1;
    }
    const double life = quality_ == WaterQuality::High ? kTrailLife : kLife;
    while (count_ && now_ - pulses_[first_].born >= life) {
        first_ = (first_ + 1) % kCapacity;
        --count_;
    }
}

void WaterRipples::pulse(std::uint32_t id, RippleGrid::Wave wave, float speed, double period) {
    // Offset the strokes of neighbouring swimmers. A slow frame can skip a stroke,
    // but never sends a burst of missed strokes at the latest position.
    const double phase = (id * 2654435761u >> 16) / 65536.0;
    if (last_ >= 0 && std::floor(now_ / period + phase) == std::floor(last_ / period + phase)) return;
    store(wave, speed);
}

void WaterRipples::store(RippleGrid::Wave wave, float speed) {
    if (count_ == kCapacity) {
        first_ = (first_ + 1) % kCapacity;
        --count_;
    }
    pulses_[(first_ + count_++) % kCapacity] = {wave, now_, speed};
}

void WaterRipples::swimmer(std::uint32_t id, Vec3 at, bool struggling) {
    if (quality_ == WaterQuality::Off || !valid(at)) return;
    pulse(id, {{at.x, at.y, at.z, 7}, {1, 0, 0, struggling ? 1.15f : 0.8f}},
          struggling ? 68.f : 54.f, struggling ? 0.49 : 0.86);
}

// Sample the interpolated bow on a fixed clock. The unfinished interval follows
// the hull up to the current frame. Once closed, both endpoints stay in the water.
void WaterRipples::trail(std::uint32_t id, Vec3 bow, float beam, float speed) {
    auto* track = &tracks_[0];
    for (auto& t : tracks_) {
        if (t.seen >= 0 && t.id == id) {
            track = &t;
            break;
        }
        if (t.seen < track->seen) track = &t;
    }
    auto& t = *track;
    const double dt = now_ - t.seen;
    const float dx = bow.x - t.previous.x, dy = bow.y - t.previous.y;
    const float limit = 3 * beam + static_cast<float>(dt) * std::max(700.f, 2 * speed);
    // Never join placements, teleports, or positions separated by a visibility gap.
    // Fast-forward can span several samples in one real frame. Fill only
    // continuous movement and never replay more than one trail lifetime.
    if (t.id != id || t.seen < 0 || t.seen != last_ || dt >= kTrailLife ||
        std::abs(bow.z - t.previous.z) > 40 ||
        dx * dx + dy * dy > limit * limit) {
        t = {now_, now_, bow, bow, id};
        return;
    }
    const auto emit = [&](Vec3 end, double time, bool close) {
        const float x = end.x - t.origin.x, y = end.y - t.origin.y;
        if (x * x + y * y < 1 || time <= t.start) return;
        RippleGrid::Wave segment{{t.origin.x, t.origin.y, t.origin.z, static_cast<float>(now_ - time)},
                                 {x, y, static_cast<float>(now_ - t.start), -beam}};
        if (close) {
            store(segment, 0);
        } else if (bows_ < kCapacity) {
            grid_.waves[bows_++] = segment;
        }
    };
    while (dt > 0 && t.start + kSample > t.start && t.start + kSample <= now_) {
        const double time = t.start + kSample;
        const float f = static_cast<float>((time - t.seen) / dt);
        const Vec3 point{t.previous.x + f * dx, t.previous.y + f * dy,
                         t.previous.z + f * (bow.z - t.previous.z)};
        emit(point, time, true);
        t.origin = point;
        t.start = time;
    }
    emit(bow, now_, false);
    t.previous = bow;
    t.seen = now_;
}

void WaterRipples::hull(std::uint32_t id, Vec3 at, Vec2 forward, float half_length, float half_width,
                        float speed) {
    if (quality_ == WaterQuality::Off || !valid(at) || !std::isfinite(speed) ||
        !std::isfinite(half_length) || !std::isfinite(half_width))
        return;
    const float norm = std::sqrt(forward.x * forward.x + forward.y * forward.y);
    if (!(norm > 0.01f) || !std::isfinite(norm)) return;
    const float x = forward.x / norm, y = forward.y / norm;
    const float beam = std::clamp(half_width, 12.f, 180.f);
    const float length = std::clamp(half_length, beam, 600.f);
    const float power = std::clamp(speed / 350.f, 0.f, 1.f);
    if (quality_ == WaterQuality::High) {
        trail(id, {at.x + x * length * 0.85f, at.y + y * length * 0.85f, at.z}, beam, speed);
        if (speed > 50) return;
    } else if (power > 0 && bows_ < kCapacity) {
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
    if (!count_ && !bows_) return nullptr;
    unsigned n = 0;
    for (unsigned i = 0; i < count_ && bows_ + n < kCapacity; ++i) {
        const auto& p = pulses_[(first_ + count_ - 1 - i) % kCapacity];
        const float age = static_cast<float>(now_ - p.born);
        const bool segment = p.wave.shape.w < 0;
        if (segment ? age + p.wave.centre.w >= kTrailLife : age >= kLife) continue;
        auto& wave = grid_.waves[bows_ + n++];
        wave = p.wave;
        if (segment) {
            wave.centre.w += age;
            wave.shape.z += age;
            continue;
        }
        wave.centre.w += age * p.speed;
        const float fade = 1 - age / static_cast<float>(kLife);
        wave.shape.w *= fade * fade;
    }

    if (!n && !bows_) return nullptr;

    // Only the occupied rectangle needs tiles. Include the whole wake, even
    // when it runs diagonally or its two arms spread beyond the stern.
    constexpr auto side = RippleGrid::kSide;
    std::array<Vec4, kCapacity> bounds;
    float left = 1e9f, bottom = 1e9f, right = -1e9f, top = -1e9f;
    for (unsigned i = 0; i < bows_ + n; ++i) {
        const auto& [c, s] = grid_.waves[i];
        const bool bow = s.w < 0;
        float x = c.x, y = c.y, dx, dy;
        if (bow && quality_ == WaterQuality::High) {
            // Oriented strip including the overlap at each end. Match trail_wave.
            x += s.x * 0.5f;
            y += s.y * 0.5f;
            const float length = std::sqrt(s.x * s.x + s.y * s.y);
            const float along = 0.5f + 48 / length;
            const float across = (-s.w + 45 + 145 * s.z) / length;
            dx = std::abs(s.x) * along + std::abs(s.y) * across + 2;
            dy = std::abs(s.y) * along + std::abs(s.x) * across + 2;
        } else {
            const float half = bow ? c.w * 0.5f : s.z;
            if (bow) {
                x -= half * s.x;
                y -= half * s.y;
            }
            const float r = bow ? s.z + 0.35f * c.w : c.w;
            dx = half * std::abs(s.x) + r + 4;
            dy = half * std::abs(s.y) + r + 4;
        }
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
