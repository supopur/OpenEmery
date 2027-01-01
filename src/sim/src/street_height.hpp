#pragma once

#include "oe/sim/nav_grid.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cmath>
#include <span>

namespace oe::sim::detail {

inline constexpr float kBridge = 20; // a street deck this far above the terrain is a bridge or a ramp

inline float terrain_of(const model::Heightfield& t, float x, float y) {
    if (t.width < 2 || t.height < 2 || t.spacing <= 0) {
        return 0;
    }
    const float fx = std::clamp((x - t.origin.x) / t.spacing, 0.0f, static_cast<float>(t.width - 1));
    const float fy = std::clamp((y - t.origin.y) / t.spacing, 0.0f, static_cast<float>(t.height - 1));
    const auto c = std::min(static_cast<std::uint32_t>(fx), t.width - 2);
    const auto r = std::min(static_cast<std::uint32_t>(fy), t.height - 2);
    const float u = fx - static_cast<float>(c), v = fy - static_cast<float>(r);
    const float* h = t.heights.data() + std::size_t{r} * t.width + c;
    return (h[0] * (1 - u) + h[1] * u) * (1 - v) + (h[t.width] * (1 - u) + h[t.width + 1] * u) * v;
}

// Some streets keep the old height of a whole flat district after the ground was lowered
// (AUBMP harbour). Correct only a constant, low offset over dry, level ground. Sample between
// points as well: both ends of a real bridge can be on the banks at the same height.
inline float street_height_offset(const model::Heightfield& t, const NavGrid& grid, std::span<const Vec3> points) {
    if (points.size() < 2 || t.width < 2 || t.height < 2 || !(t.spacing > 0) ||
        t.heights.size() < std::size_t{t.width} * t.height) {
        return 0;
    }
    const Vec3 start = points.front();
    if (!grid.cell_at(start.x, start.y)) return 0;
    const float ground = terrain_of(t, start.x, start.y);
    const float offset = start.z - ground;
    if (!(offset > kBridge && offset <= 80)) return 0;

    const float step = std::min(grid.cell_size(), t.spacing) * 0.5f;
    for (std::size_t i = 1; i < points.size(); ++i) {
        const Vec3 a = points[i - 1], b = points[i];
        const float samples = std::ceil(distance_xy(a, b) / step);
        if (!(samples <= 4096)) return 0;
        const int n = std::max(1, static_cast<int>(samples));
        for (int j = i == 1 ? 0 : 1; j <= n; ++j) {
            const Vec3 p = lerp(a, b, static_cast<float>(j) / static_cast<float>(n));
            const auto cell = grid.cell_at(p.x, p.y);
            if (!cell || grid.water_cell(*cell) || grid.water_under_street(*cell) ||
                std::abs(p.z - start.z) > 1 || std::abs(terrain_of(t, p.x, p.y) - ground) > 1) {
                return 0;
            }
        }
    }
    return offset;
}

} // namespace oe::sim::detail
