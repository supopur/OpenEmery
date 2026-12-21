#pragma once

#include "oe/core/math.hpp"

#include <array>

namespace oe::sim::detail {

std::array<float, 3> to_recast(Vec3 point);
Vec3 from_recast(const float point[3]);

} // namespace oe::sim::detail
