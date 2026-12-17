#include "oe/sim/lod.hpp"

#include <algorithm>
#include <cmath>

namespace oe::sim {

namespace {
constexpr float kUnitCell = 1024;

std::uint64_t cell_key(Vec3 p) {
    const auto cx = static_cast<std::int32_t>(std::floor(p.x / kUnitCell));
    const auto cy = static_cast<std::int32_t>(std::floor(p.y / kUnitCell));
    return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(cy)) << 32) | static_cast<std::uint32_t>(cx);
}
} // namespace

void LodMap::add_unit(Vec3 position, float full, float reduced) {
    const std::uint64_t key = cell_key(position);
    if (std::find(unit_cells_.begin(), unit_cells_.end(), key) != unit_cells_.end()) {
        return; // a unit in this cell already counts; the radii cover the difference
    }
    unit_cells_.push_back(key);
    interests_.push_back({position, full, reduced});
}

LodTier LodMap::tier_at(Vec3 p, LodTier previous, float hysteresis) const {
    // The most detailed tier any interest asks for. The hysteresis widens the radius of the
    // tier the object has, so a border does not flap.
    const float full_grow = previous == LodTier::Full ? 1.0f + hysteresis : 1.0f;
    const float reduced_grow = previous != LodTier::Coarse ? 1.0f + hysteresis : 1.0f;
    LodTier best = LodTier::Coarse;
    for (const LodInterest& i : interests_) {
        const float dx = p.x - i.position.x, dy = p.y - i.position.y;
        const float d2 = dx * dx + dy * dy;
        const float f = i.full * full_grow;
        if (d2 < f * f) {
            return LodTier::Full;
        }
        const float r = i.reduced * reduced_grow;
        if (d2 < r * r) {
            best = LodTier::Reduced;
        }
    }
    return best;
}

} // namespace oe::sim
