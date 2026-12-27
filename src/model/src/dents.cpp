#include "oe/model/dents.hpp"

#include <algorithm>
#include <cmath>

namespace oe::model {
namespace {

// Choices to tune, in world units (62.5 to the metre). Waves must stay much longer than the edges
// render/dents.cpp leaves (4 units), else the metal looks torn instead of bent.
constexpr float kBaseRadius = 34;     // of the dented patch, plus its depth
constexpr float kFlatPart = 0.35f;    // of the radius is pushed in evenly
constexpr float kRelief = 0.24f;      // uneven push, part of the depth
constexpr float kBuckle = 0.2f;       // height of the ridges, part of the depth
constexpr float kMaxBuckle = 6.5f;    // and at most
constexpr float kBuckleBase = 26;     // behind the struck face the ridges fade out over this
constexpr float kSideways = 0.7f;     // of the ridges' height, the bodywork also shifts sideways

Vec3 operator+(Vec3 a, Vec3 b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
Vec3 operator-(Vec3 a, Vec3 b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
Vec3 operator*(Vec3 a, float s) {
    return {a.x * s, a.y * s, a.z * s};
}
float dot(Vec3 a, Vec3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
float length(Vec3 a) {
    return std::sqrt(dot(a, a));
}
Vec3 cross(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

// Smooth waves between -1 and 1. Bumps over the struck face, about half a metre apart.
float relief(float side, float up, float phase) {
    return 0.6f * std::sin(0.15f * side + 0.8f * std::sin(0.08f * up + phase) + phase) +
           0.4f * std::sin(0.19f * up - 0.07f * side + 2.3f * phase);
}

// Ridges across the blow, like a bonnet that folds up: `along` is the way in, `other` across it.
float ridges(float along, float other, float phase) {
    return 0.75f * std::sin(0.25f * along + 0.9f * std::sin(0.05f * other + phase) + 1.7f * phase) +
           0.25f * std::sin(0.43f * along - 0.11f * other + 2.9f * phase);
}

// `rest` is the undamaged point, `p` where earlier blows have moved it. The push first, only as far
// as it goes beyond the earlier ones (two blows side by side are not twice as deep), then the
// ridges in the pushed metal. Each step moves points along one axis and keeps their order there, so
// a surface does not pass through another.
Vec3 apply(const Dent& d, Vec3 rest, Vec3 p) {
    const Vec3 sideways = cross(d.direction, Vec3{0, 0, 1});
    const float radius = dent_radius(d);
    const float reach = kDentReach * d.depth;
    const auto across = [&](float side, float up) {
        const float r = std::sqrt(side * side + up * up) / radius;
        const float t = std::clamp((1 - r) / (1 - kFlatPart), 0.0f, 1.0f);
        return t * t * (3 - 2 * t);
    };
    const Vec3 from = rest - d.point;
    const float depth_in = dot(from, d.direction);
    const float patch = across(dot(from, sideways), from.z);
    if (patch <= 0 || depth_in >= reach) {
        return p;
    }
    const float phase = 0.31f * d.point.x + 0.47f * d.point.y;
    const float left = depth_in <= 0 ? 1.0f : 1 - depth_in / reach;
    const float push = d.depth * patch * left * left * (1 + kRelief * relief(dot(from, sideways), from.z, phase));
    const float more = push - std::max(dot(p - rest, d.direction), 0.0f);
    if (more <= 0) {
        return p;
    }
    const Vec3 rel = p - d.point;
    const float along = dot(rel, d.direction) + more;
    float side = dot(rel, sideways);
    float up = rel.z;
    const float behind = std::max(along - d.depth, 0.0f) / (kBuckleBase + d.depth);
    if (behind < 1) {
        // `left` lets the ridges end with the push at the dent's reach.
        const float height =
            std::min(kBuckle * d.depth, kMaxBuckle) * (1 - behind) * (1 - behind) * left * (more / push);
        up += height * across(side, up) * ridges(along, side, phase);
        side += kSideways * height * across(side, up) * ridges(along, up, phase + 2);
    }
    return d.point + d.direction * along + sideways * side + Vec3{0, 0, up};
}

// The opening of a person door.
constexpr float kOpeningLength = 62;
constexpr float kOpeningBottom = 0.2f; // of the body's height
constexpr float kOpeningTop = 0.75f;
constexpr int kAlong = 6; // samples, front to rear
constexpr int kUp = 4;    // and bottom to top

} // namespace

float dent_radius(const Dent& d) {
    return kBaseRadius + d.depth;
}

bool dent_usable(const Dent& d) {
    const float l = length(d.direction);
    return d.depth > 0 && std::isfinite(d.depth) && std::isfinite(l) && std::abs(l - 1) < 0.01f &&
           std::isfinite(length(d.point));
}

Vec3 dented_point(std::span<const Dent> dents, Vec3 p) {
    const Vec3 rest = p;
    for (const Dent& d : dents) {
        if (dent_usable(d)) {
            p = apply(d, rest, p);
        }
    }
    return p;
}

DoorCrush door_crush(std::span<const Dent> dents, Vec3 hinge, float half_width, float height) {
    DoorCrush out;
    const float side = hinge.y > 0 ? 1.0f : -1.0f;
    for (int k = 0; k < kUp; ++k) {
        const float share = kOpeningBottom + (kOpeningTop - kOpeningBottom) * static_cast<float>(k) / (kUp - 1);
        float front = 0, rear = 0;
        for (int i = 0; i < kAlong; ++i) {
            const Vec3 rest{hinge.x - kOpeningLength * static_cast<float>(i) / (kAlong - 1), side * half_width,
                            height * share};
            const Vec3 bent = dented_point(dents, rest);
            out.push = std::max(out.push, side * (rest.y - bent.y));
            if (i == 0) {
                front = bent.x;
            }
            rear = bent.x;
        }
        out.shorten = std::max(out.shorten, kOpeningLength - (front - rear));
    }
    return out;
}

} // namespace oe::model
