#pragma once

#include "oe/core/math.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace oe::model {

// Render and simulation share the exact same triangles, including where river outlines
// cross themselves or the water slopes between points.
struct WaterSurface {
    std::vector<Vec3> vertices;
    std::vector<std::uint32_t> indices;
    Vec3 low{}, high{};

    std::optional<float> height(float x, float y) const;
};

std::vector<std::uint32_t> triangulate_polygon(std::span<const Vec3> points);
WaterSurface water_surface(std::span<const Vec3> points);

} // namespace oe::model
