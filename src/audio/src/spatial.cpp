#include "oe/audio/spatial.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace oe::audio {
namespace {

Vec3 sub(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
float length(Vec3 a) { return std::sqrt(dot(a, a)); }

} // namespace

float distance_gain(float distance, const Attenuation& a) noexcept {
    const float min_d = std::max(a.min_distance, 1e-3f);
    const float max_d = std::max(a.max_distance, min_d);
    if (!(distance > min_d)) { // also NaN
        return 1;
    }
    if (distance >= max_d) {
        return 0;
    }
    float g = min_d / (min_d + std::max(a.rolloff, 0.0f) * (distance - min_d));
    const float fade_start = std::max(min_d, max_d * 0.75f);
    if (distance > fade_start) {
        const float t = (distance - fade_start) / (max_d - fade_start);
        g *= 1 - t * t * (3 - 2 * t); // smoothstep down to 0
    }
    return g;
}

StereoGains pan_gains(float pan) noexcept {
    const float p = std::isfinite(pan) ? std::clamp(pan, -1.0f, 1.0f) : 0.0f;
    const float angle = (p + 1) * (std::numbers::pi_v<float> / 4);
    return {std::cos(angle), std::sin(angle)};
}

float pan_of(const Listener& l, Vec3 source) noexcept {
    const Vec3 d = sub(source, l.position);
    const float dist = length(d);
    Vec3 right = cross(l.forward, l.up);
    const float rl = length(right);
    if (dist < 1e-4f || rl < 1e-6f) {
        return 0;
    }
    return std::clamp(dot(d, right) / (dist * rl), -1.0f, 1.0f);
}

float doppler_factor(Vec3 source, Vec3 source_velocity, const Listener& l, float speed_of_sound,
                     float scale) noexcept {
    const Vec3 to_listener = sub(l.position, source);
    const float dist = length(to_listener);
    if (dist < 1e-4f || !(speed_of_sound > 0) || !(scale > 0)) {
        return 1;
    }
    const float c = speed_of_sound;
    const float limit = c * 0.5f;
    // Speeds along the line from source to listener, positive towards the listener
    // for the source and away from the source for the listener.
    const float vs = std::clamp(dot(source_velocity, to_listener) / dist * scale, -limit, limit);
    const float vl = std::clamp(dot(l.velocity, to_listener) / dist * scale, -limit, limit);
    const float f = (c - vl) / (c - vs);
    return std::isfinite(f) ? std::clamp(f, 0.5f, 2.0f) : 1.0f;
}

Vec2 nearest_point_in_polygon(std::span<const Vec2> poly, Vec2 p, bool* inside) noexcept {
    const std::size_t n = poly.size();
    bool in = false;
    float best = INFINITY;
    Vec2 nearest = p;
    for (std::size_t i = 0, j = n ? n - 1 : 0; i < n; j = i++) {
        const Vec2 a = poly[j], b = poly[i];
        // Even-odd rule.
        if ((b.y > p.y) != (a.y > p.y) && p.x < (a.x - b.x) * (p.y - b.y) / (a.y - b.y) + b.x) {
            in = !in;
        }
        const float ex = b.x - a.x, ey = b.y - a.y;
        const float len2 = ex * ex + ey * ey;
        float t = len2 > 0 ? ((p.x - a.x) * ex + (p.y - a.y) * ey) / len2 : 0;
        t = std::clamp(t, 0.0f, 1.0f);
        const Vec2 q{a.x + t * ex, a.y + t * ey};
        const float d2 = (q.x - p.x) * (q.x - p.x) + (q.y - p.y) * (q.y - p.y);
        if (d2 < best) {
            best = d2;
            nearest = q;
        }
    }
    if (inside) {
        *inside = in && n >= 3;
    }
    return in && n >= 3 ? p : nearest;
}

} // namespace oe::audio
