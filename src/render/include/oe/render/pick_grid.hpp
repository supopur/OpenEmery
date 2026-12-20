#pragma once
// Broad phase for picking scenery as it streams in. Each placement belongs to one
// cell. Its entire extent contributes to the cell's box, including overhangs.
#include "oe/core/math.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <map>
#include <utility>
#include <vector>

namespace oe::render {

// Where a ray enters a box, if it does before `limit`.
inline bool ray_box(Vec3 origin, Vec3 direction, const Aabb& box, float limit) {
    float near = 0, far = limit;
    const float o[3] = {origin.x, origin.y, origin.z}, d[3] = {direction.x, direction.y, direction.z};
    const float lo[3] = {box.min.x, box.min.y, box.min.z}, hi[3] = {box.max.x, box.max.y, box.max.z};
    for (int k = 0; k < 3; ++k) {
        if (std::abs(d[k]) < 1e-8f) {
            if (o[k] < lo[k] || o[k] > hi[k]) {
                return false;
            }
            continue;
        }
        float a = (lo[k] - o[k]) / d[k], b = (hi[k] - o[k]) / d[k];
        if (a > b) {
            std::swap(a, b);
        }
        near = std::max(near, a);
        far = std::min(far, b);
        if (near > far) {
            return false;
        }
    }
    return true;
}

class PickGrid {
  public:
    std::size_t add(std::size_t index, const Aabb& box) {
        const auto coord = [](float x) { return std::isfinite(x) ? std::floor(x / 1600.f) : 0.f; };
        auto [it, fresh] = lookup_.try_emplace(std::pair{coord(box.min.x), coord(box.min.y)}, cells_.size());
        if (fresh) {
            cells_.push_back({box, {}});
        }
        const auto cell = it->second;
        expand(cell, box);
        cells_[cell].items.push_back(index);
        return cell;
    }

    // A script moved a prop. Retain the old extent too, as it may cover other items.
    void expand(std::size_t cell, const Aabb& box) {
        auto& b = cells_[cell].bounds;
        b.min = {std::min(b.min.x, box.min.x), std::min(b.min.y, box.min.y), std::min(b.min.z, box.min.z)};
        b.max = {std::max(b.max.x, box.max.x), std::max(b.max.y, box.max.y), std::max(b.max.z, box.max.z)};
    }

    template <class Fn> void visit(Vec3 origin, Vec3 direction, float limit, Fn hit) const {
        for (const Cell& cell : cells_) {
            if (ray_box(origin, direction, cell.bounds, limit)) {
                for (auto index : cell.items) {
                    hit(index);
                }
            }
        }
    }

  private:
    struct Cell {
        Aabb bounds;
        std::vector<std::size_t> items;
    };
    std::map<std::pair<float, float>, std::size_t> lookup_;
    std::vector<Cell> cells_;
};

} // namespace oe::render
