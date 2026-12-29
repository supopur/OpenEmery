#pragma once

#include "oe/render/math.hpp"

#include <algorithm>
#include <chrono>

namespace oe::viewer::detail {

inline const Mat4 kHidden = render::translation({0, 0, -1e7f}); // far below the map: culled

inline double clock_seconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

inline constexpr Aabb kEmptyPickBounds{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};

inline void include_pick_point(Aabb& bounds, Vec3 point) {
    bounds.min = {std::min(bounds.min.x, point.x), std::min(bounds.min.y, point.y),
                  std::min(bounds.min.z, point.z)};
    bounds.max = {std::max(bounds.max.x, point.x), std::max(bounds.max.y, point.y),
                  std::max(bounds.max.z, point.z)};
}

inline void include_pick_box(Aabb& bounds, const Aabb& part, const Mat4& local) {
    for (int i = 0; i < 8; ++i) {
        const Vec3 corner{(i & 1) ? part.max.x : part.min.x, (i & 2) ? part.max.y : part.min.y,
                          (i & 4) ? part.max.z : part.min.z};
        include_pick_point(bounds, render::transform_point(local, corner));
    }
}

} // namespace oe::viewer::detail
