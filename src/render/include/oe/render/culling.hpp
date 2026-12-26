#pragma once
// View frustum tests for culling.

#include "oe/core/math.hpp"

namespace oe::render {

// The planes of a view frustum, a*x + b*y + c*z + d >= 0 inside, normalized so
// that (a, b, c) has unit length. With an infinite far plane (reversed-depth
// projection) the far plane never rejects anything.
struct Frustum {
    Vec4 planes[6];
};

// Frustum of a view-projection matrix (row-major, column vectors) in the clip
// space of math.hpp: x, y in -w..w, depth 0..w.
Frustum frustum_from(const Mat4& view_projection);

// True if a sphere touches the inside of the frustum (conservative).
inline bool sphere_visible(const Frustum& f, Vec3 center, float radius) {
    for (const Vec4& p : f.planes) {
        if (p.x * center.x + p.y * center.y + p.z * center.z + p.w < -radius) {
            return false;
        }
    }
    return true;
}

// What of the world a frame shows and how large: whether something is worth animating.
struct ViewCut {
    Frustum frustum{};
    Vec3 eye{};
    float focal = 0; // pixels a unit covers at distance 1; 0: everything is seen

    // Diameter in pixels of a sphere, 0 out of view. `margin` widens the test only: what stands just
    // outside may still throw its shadow into the picture.
    float pixels(Vec3 center, float radius, float margin = 0) const;
};

// Milliseconds a skeleton may keep its pose, by its size on screen: 0 for every frame. Out of view
// (0 pixels) it is not posed at all: infinity.
float pose_interval_ms(float pixels);

} // namespace oe::render
