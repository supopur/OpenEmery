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

} // namespace oe::render
