#pragma once
// Small synthetic maps for the simulation tests.

#include "oe/model/map.hpp"

#include <string>
#include <vector>

namespace oe::sim::test {

// Flat ground at z = 0, 4096 x 4096 units centred on the origin, no area grid.
inline model::Map flat_map() {
    model::Map m;
    m.terrain.width = 65;
    m.terrain.height = 65;
    m.terrain.spacing = 64;
    m.terrain.origin = {-2048, -2048};
    m.terrain.heights.assign(65 * 65, 0.0f);
    return m;
}

inline void add_street(model::Map& m, std::vector<Vec3> points, float width, std::string name = "street") {
    model::MapEntity e;
    e.kind = model::MapEntityKind::Street;
    e.id = static_cast<std::uint32_t>(1000 + m.entities.size());
    e.name = std::move(name);
    e.widths.assign(points.size(), width);
    e.widths.back() = 0;
    e.points = std::move(points);
    m.entities.push_back(std::move(e));
}

// The 256 x 256 area grid, all land (254), with a rectangle of `value` (cells, row 0 at -Y).
inline void set_area(model::Map& m, std::uint32_t c0, std::uint32_t r0, std::uint32_t c1, std::uint32_t r1,
                     std::uint8_t value) {
    if (m.cell_grid.size() != 256 * 256) {
        m.cell_grid.assign(256 * 256, 254);
    }
    for (auto r = r0; r <= r1; ++r) {
        for (auto c = c0; c <= c1; ++c) {
            m.cell_grid[r * 256 + c] = value;
        }
    }
}

// A cross of two streets meeting at the origin, a side street that ends on the
// first one at x = 800 (a T junction), and an unconnected street far away.
inline model::Map cross_map() {
    model::Map m = flat_map();
    add_street(m, {{-1500, 0, 0}, {0, 20, 0}, {1500, 0, 0}}, 150, "east-west");
    add_street(m, {{0, -1500, 0}, {0, 1500, 0}}, 150, "north-south");
    add_street(m, {{800, 1000, 0}, {800, 60, 0}}, 120, "side");
    add_street(m, {{-1800, 1800, 0}, {-1200, 1800, 0}}, 100, "alone");
    return m;
}

} // namespace oe::sim::test
