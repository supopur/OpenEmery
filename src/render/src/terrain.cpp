#include "oe/render/terrain.hpp"

#include "oe/render/math.hpp"

#include <algorithm>
#include <cmath>

namespace oe::render {

std::optional<std::vector<RenderMesh>> build_terrain(const model::Heightfield& field,
                                                     std::uint32_t chunks_per_side,
                                                     std::span<const std::uint8_t> dirty) {
    const std::uint32_t w = field.width;
    const std::uint32_t h = field.height;
    if (w < 2 || h < 2 || chunks_per_side == 0 || field.heights.size() != std::size_t{w} * h ||
        (w - 1) % chunks_per_side != 0 || (h - 1) % chunks_per_side != 0) {
        return std::nullopt;
    }
    const std::uint32_t cells_x = (w - 1) / chunks_per_side;
    const std::uint32_t cells_y = (h - 1) / chunks_per_side;
    auto height_at = [&](std::uint32_t col, std::uint32_t row) {
        return field.heights[std::size_t{row} * w + col];
    };
    auto normal_at = [&](std::uint32_t col, std::uint32_t row) {
        const float l = height_at(col > 0 ? col - 1 : col, row);
        const float r = height_at(col + 1 < w ? col + 1 : col, row);
        const float d = height_at(col, row > 0 ? row - 1 : row);
        const float u = height_at(col, row + 1 < h ? row + 1 : row);
        const float sx =
            static_cast<float>((col + 1 < w ? col + 1 : col) - (col > 0 ? col - 1 : col)) * field.spacing;
        const float sy =
            static_cast<float>((row + 1 < h ? row + 1 : row) - (row > 0 ? row - 1 : row)) * field.spacing;
        return normalize(Vec3{-(r - l) / sx, -(u - d) / sy, 1});
    };

    const std::uint32_t n = chunks_per_side;
    if (!dirty.empty() && dirty.size() != std::size_t{n} * n) return std::nullopt;
    std::vector<RenderMesh> chunks(std::size_t{n} * n);
    for (std::uint32_t crow = 0; crow < n; ++crow) {
        for (std::uint32_t ccol = 0; ccol < n; ++ccol) {
            if (!dirty.empty() && !dirty[std::size_t{crow} * n + ccol]) continue;
            RenderMesh& mesh = chunks[std::size_t{crow} * n + ccol];
            mesh.materials.resize(1);
            // Chunk row 0 is at +Y: the highest sample rows of the heightfield.
            const std::uint32_t row1 = (h - 1) - crow * cells_y; // +Y edge
            const std::uint32_t row0 = row1 - cells_y;           // -Y edge
            const std::uint32_t col0 = ccol * cells_x;
            const std::uint32_t base = 0;
            for (std::uint32_t r = row0; r <= row1; ++r) {
                for (std::uint32_t c = col0; c <= col0 + cells_x; ++c) {
                    Vertex v;
                    v.position = {field.origin.x + static_cast<float>(c) * field.spacing,
                                  field.origin.y + static_cast<float>(r) * field.spacing, height_at(c, r)};
                    v.normal = normal_at(c, r);
                    v.uv = {static_cast<float>(c - col0) / static_cast<float>(cells_x),
                            static_cast<float>(row1 - r) / static_cast<float>(cells_y)};
                    mesh.vertices.push_back(v);
                }
            }
            const std::uint32_t stride = cells_x + 1;
            for (std::uint32_t r = 0; r < cells_y; ++r) {
                for (std::uint32_t c = 0; c < cells_x; ++c) {
                    const std::uint32_t i00 = base + r * stride + c;
                    const std::uint32_t i10 = i00 + 1;
                    const std::uint32_t i01 = i00 + stride;
                    const std::uint32_t i11 = i01 + 1;
                    // Counter-clockwise seen from above (+Z).
                    mesh.indices.insert(mesh.indices.end(), {i00, i10, i11, i00, i11, i01});
                }
            }
            mesh.submeshes.push_back({0, static_cast<std::uint32_t>(mesh.indices.size()), 0});
            mesh.bounds = compute_bounds(mesh.vertices);
        }
    }
    return chunks;
}

std::optional<float> terrain_height(const model::Heightfield& field, float x, float y) {
    if (field.width < 2 || field.height < 2 || field.spacing <= 0 ||
        field.heights.size() != std::size_t{field.width} * field.height) {
        return std::nullopt;
    }
    const float fx = (x - field.origin.x) / field.spacing;
    const float fy = (y - field.origin.y) / field.spacing;
    if (fx < 0 || fy < 0 || fx > static_cast<float>(field.width - 1) ||
        fy > static_cast<float>(field.height - 1)) {
        return std::nullopt;
    }
    const auto c = std::min(static_cast<std::uint32_t>(fx), field.width - 2);
    const auto r = std::min(static_cast<std::uint32_t>(fy), field.height - 2);
    const float tx = fx - static_cast<float>(c);
    const float ty = fy - static_cast<float>(r);
    auto at = [&](std::uint32_t cc, std::uint32_t rr) {
        return field.heights[std::size_t{rr} * field.width + cc];
    };
    const float a = at(c, r) + (at(c + 1, r) - at(c, r)) * tx;
    const float b = at(c, r + 1) + (at(c + 1, r + 1) - at(c, r + 1)) * tx;
    return a + (b - a) * ty;
}

} // namespace oe::render
