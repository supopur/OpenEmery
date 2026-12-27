#include "oe/render/water_mask.hpp"

#include <algorithm>

namespace oe::render {

std::optional<WaterMask> build_water_mask(const model::Map& map) {
    const model::Heightfield& hf = map.terrain;
    const model::GridSize cells = model::cell_grid_size(map);
    if (!cells.count() || hf.width < 2 || hf.height < 2 || !(hf.spacing > 0.0f) ||
        std::none_of(map.cell_grid.begin(), map.cell_grid.end(),
                     [](std::uint8_t v) { return v == kAreaGridWater; })) {
        return std::nullopt;
    }
    WaterMask m;
    m.width = cells.x;
    m.height = cells.y;
    m.origin_x = hf.origin.x;
    m.origin_y = hf.origin.y;
    m.size_x = static_cast<float>(hf.width - 1) * hf.spacing; // as sim::NavGrid reads the grid
    m.size_y = static_cast<float>(hf.height - 1) * hf.spacing;
    m.bytes.resize(map.cell_grid.size());
    for (std::size_t i = 0; i < m.bytes.size(); ++i) {
        m.bytes[i] = map.cell_grid[i] == kAreaGridWater ? 255 : 0;
    }
    return m;
}

} // namespace oe::render
