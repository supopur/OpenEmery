#include "oe/render/culling.hpp"

#include <cmath>
#include <limits>

namespace oe::render {

Frustum frustum_from(const Mat4& vp) {
    // Clip-space conditions -w <= x <= w, -w <= y <= w, 0 <= z <= w, each a plane
    // made from the rows of the matrix (Gribb and Hartmann).
    auto row = [&](int r) { return Vec4{vp.m[r][0], vp.m[r][1], vp.m[r][2], vp.m[r][3]}; };
    auto add = [](Vec4 a, Vec4 b) { return Vec4{a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w}; };
    auto sub = [](Vec4 a, Vec4 b) { return Vec4{a.x - b.x, a.y - b.y, a.z - b.z, a.w - b.w}; };
    const Vec4 r0 = row(0), r1 = row(1), r2 = row(2), r3 = row(3);
    Frustum f{{add(r3, r0), sub(r3, r0), add(r3, r1), sub(r3, r1), r2, sub(r3, r2)}};
    for (Vec4& p : f.planes) {
        const float l = std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z);
        if (l > 0) {
            p = {p.x / l, p.y / l, p.z / l, p.w / l};
        } else {
            p = {0, 0, 0, 1}; // degenerate (the far plane of an infinite projection): accepts all
        }
    }
    return f;
}

float ViewCut::pixels(Vec3 center, float radius, float margin) const {
    constexpr float kHuge = std::numeric_limits<float>::infinity();
    if (focal <= 0) {
        return kHuge;
    }
    if (!sphere_visible(frustum, center, radius + margin)) {
        return 0;
    }
    const float x = center.x - eye.x, y = center.y - eye.y, z = center.z - eye.z;
    const float distance = std::sqrt(x * x + y * y + z * z) - radius;
    return distance > 1 ? 2 * radius * focal / distance : kHuge;
}

float pose_interval_ms(float pixels) {
    return pixels >= 40   ? 0.0f
           : pixels >= 20 ? 25.0f
           : pixels >= 10 ? 50.0f
           : pixels > 0   ? 100.0f
                          : std::numeric_limits<float>::infinity();
}

} // namespace oe::render
