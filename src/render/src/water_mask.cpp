#include "oe/render/water_mask.hpp"

#include "oe/model/liquid.hpp"
#include "oe/render/math.hpp"

#include <algorithm>
#include <cmath>

namespace oe::render {
namespace {

constexpr float kNoHeight = -1e30f;

template <class Fn>
void rasterize_triangle_xy(std::uint32_t width, std::uint32_t height, float origin_x, float origin_y, float size_x,
                           float size_y, Vec3 a, Vec3 b, Vec3 c, Fn&& visit) {
    const float area = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
    if (std::abs(area) < 1e-4f) {
        return;
    }
    const float inv_area = 1.0f / area;
    const float dx = size_x / static_cast<float>(width);
    const float dy = size_y / static_cast<float>(height);
    const float min_x = std::min({a.x, b.x, c.x});
    const float max_x = std::max({a.x, b.x, c.x});
    const float min_y = std::min({a.y, b.y, c.y});
    const float max_y = std::max({a.y, b.y, c.y});
    const int x0 = std::max(0, static_cast<int>(std::floor((min_x - origin_x) / dx)));
    const int x1 = std::min(static_cast<int>(width) - 1, static_cast<int>(std::floor((max_x - origin_x) / dx)));
    const int y0 = std::max(0, static_cast<int>(std::floor((min_y - origin_y) / dy)));
    const int y1 = std::min(static_cast<int>(height) - 1, static_cast<int>(std::floor((max_y - origin_y) / dy)));
    for (int y = y0; y <= y1; ++y) {
        const float py = origin_y + (static_cast<float>(y) + 0.5f) * dy;
        const std::size_t row = static_cast<std::size_t>(y) * width;
        for (int x = x0; x <= x1; ++x) {
            const float px = origin_x + (static_cast<float>(x) + 0.5f) * dx;
            const float w0 = ((b.x - px) * (c.y - py) - (c.x - px) * (b.y - py)) * inv_area;
            const float w1 = ((c.x - px) * (a.y - py) - (a.x - px) * (c.y - py)) * inv_area;
            const float w2 = 1.0f - w0 - w1;
            if (w0 >= -1e-4f && w1 >= -1e-4f && w2 >= -1e-4f) {
                visit(row + static_cast<std::size_t>(x), w0 * a.z + w1 * b.z + w2 * c.z);
            }
        }
    }
}

WaterMask make_empty_mask(const model::Heightfield& hf, std::uint32_t width, std::uint32_t height) {
    WaterMask m;
    m.width = width;
    m.height = height;
    m.origin_x = hf.origin.x;
    m.origin_y = hf.origin.y;
    m.size_x = static_cast<float>(hf.width - 1) * hf.spacing; // as sim::NavGrid reads the grid
    m.size_y = static_cast<float>(hf.height - 1) * hf.spacing;
    const std::size_t count = std::size_t{width} * height;
    m.bytes.assign(count, 0);
    m.shelter.assign(count, 0);
    return m;
}

} // namespace

std::optional<WaterMask> make_shelter_mask(const model::Heightfield& terrain) {
    if (terrain.width < 2 || terrain.height < 2 || !(terrain.spacing > 0.0f)) {
        return std::nullopt;
    }
    return make_empty_mask(terrain, kGroundMaskMinSize, kGroundMaskMinSize);
}

std::optional<WaterMask> build_water_mask(const model::Map& map) {
    const model::Heightfield& hf = map.terrain;
    const model::GridSize cells = model::cell_grid_size(map);
    if (!cells.count() || hf.width < 2 || hf.height < 2 || !(hf.spacing > 0.0f) ||
        std::none_of(map.cell_grid.begin(), map.cell_grid.end(),
                     [](std::uint8_t v) { return v == kAreaGridWater; })) {
        return std::nullopt;
    }
    const std::uint32_t width = std::max(cells.x, kGroundMaskMinSize);
    const std::uint32_t height = std::max(cells.y, kGroundMaskMinSize);
    WaterMask m = make_empty_mask(hf, width, height);
    for (std::uint32_t y = 0; y < height; ++y) {
        const std::uint32_t sy = static_cast<std::uint32_t>(std::uint64_t{y} * cells.y / height);
        for (std::uint32_t x = 0; x < width; ++x) {
            const std::uint32_t sx = static_cast<std::uint32_t>(std::uint64_t{x} * cells.x / width);
            if (map.cell_grid[std::size_t{sy} * cells.x + sx] == kAreaGridWater) {
                m.bytes[std::size_t{y} * width + x] = 255;
            }
        }
    }

    // Rasterize liquid surface heights so bridges above water keep snow and wetness.
    const std::size_t count = std::size_t{width} * height;
    std::vector<float> hz(count, kNoHeight);
    bool any_liquid = false;
    for (const model::MapEntity& e : map.entities) {
        if (e.kind != model::MapEntityKind::Liquid || !e.area) {
            continue;
        }
        const model::WaterSurface surf = model::liquid_surface(e);
        for (std::size_t i = 0; i + 2 < surf.indices.size(); i += 3) {
            const Vec3 a = surf.vertices[surf.indices[i]];
            const Vec3 b = surf.vertices[surf.indices[i + 1]];
            const Vec3 c = surf.vertices[surf.indices[i + 2]];
            rasterize_triangle_xy(width, height, m.origin_x, m.origin_y, m.size_x, m.size_y, a, b, c,
                                  [&](std::size_t idx, float z) {
                                      hz[idx] = std::max(hz[idx], z);
                                      any_liquid = true;
                                  });
        }
    }
    if (any_liquid) {
        // Dilate valid water heights across shorelines and adjacent land so bilinear filtering
        // at the water's edge never blends with an empty cell.
        std::vector<float> next = hz;
        for (int pass = 0; pass < 8; ++pass) {
            bool changed = false;
            for (std::uint32_t y = 0; y < height; ++y) {
                const std::uint32_t y0 = y > 0 ? y - 1 : 0;
                const std::uint32_t y1 = y + 1 < height ? y + 1 : height - 1;
                for (std::uint32_t x = 0; x < width; ++x) {
                    const std::size_t idx = std::size_t{y} * width + x;
                    if (hz[idx] > kNoHeight * 0.5f) {
                        continue;
                    }
                    const std::uint32_t x0 = x > 0 ? x - 1 : 0;
                    const std::uint32_t x1 = x + 1 < width ? x + 1 : width - 1;
                    float best = kNoHeight;
                    for (std::uint32_t ny = y0; ny <= y1; ++ny) {
                        for (std::uint32_t nx = x0; nx <= x1; ++nx) {
                            best = std::max(best, hz[std::size_t{ny} * width + nx]);
                        }
                    }
                    if (best > kNoHeight * 0.5f) {
                        next[idx] = best;
                        changed = true;
                    }
                }
            }
            hz.swap(next);
            if (!changed) {
                break;
            }
        }
        float z_min = 1e30f, z_max = -1e30f;
        for (float z : hz) {
            if (z > kNoHeight * 0.5f) {
                z_min = std::min(z_min, z);
                z_max = std::max(z_max, z);
            }
        }
        if (z_min <= z_max) {
            m.z_min = z_min;
            m.z_span = std::max(z_max - z_min, 1.0f);
            m.water_z.assign(count, 255);
            for (std::size_t i = 0; i < count; ++i) {
                if (hz[i] > kNoHeight * 0.5f) {
                    const float t = std::clamp((hz[i] - m.z_min) / m.z_span, 0.0f, 1.0f);
                    m.water_z[i] = static_cast<std::uint8_t>(std::lround(t * 255.0f));
                }
            }
        }
    }
    return m;
}

void stamp_shelter_mesh(WaterMask& mask, const RenderMesh& mesh, const Mat4& world) {
    if (mask.width == 0 || mask.height == 0 || !(mask.size_x > 0.0f) || !(mask.size_y > 0.0f) ||
        mesh.vertices.empty() || mesh.indices.empty()) {
        return;
    }
    const std::size_t count = std::size_t{mask.width} * mask.height;
    if (mask.shelter.size() != count) {
        mask.shelter.assign(count, 0);
    }
    auto stamp_range = [&](std::uint32_t first, std::uint32_t index_count) {
        const std::uint32_t end = std::min<std::uint32_t>(first + index_count,
                                                          static_cast<std::uint32_t>(mesh.indices.size()));
        for (std::uint32_t i = first; i + 2 < end; i += 3) {
            const std::uint32_t i0 = mesh.indices[i];
            const std::uint32_t i1 = mesh.indices[i + 1];
            const std::uint32_t i2 = mesh.indices[i + 2];
            if (i0 >= mesh.vertices.size() || i1 >= mesh.vertices.size() || i2 >= mesh.vertices.size()) {
                continue;
            }
            const Vec3 a = transform_point(world, mesh.vertices[i0].position);
            const Vec3 b = transform_point(world, mesh.vertices[i1].position);
            const Vec3 c = transform_point(world, mesh.vertices[i2].position);
            rasterize_triangle_xy(mask.width, mask.height, mask.origin_x, mask.origin_y, mask.size_x, mask.size_y, a,
                                  b, c, [&](std::size_t idx, float) { mask.shelter[idx] = 255; });
        }
    };
    if (mesh.submeshes.empty()) {
        stamp_range(0, static_cast<std::uint32_t>(mesh.indices.size()));
    } else {
        for (const Submesh& sub : mesh.submeshes) {
            if (sub.material < mesh.materials.size() && mesh.materials[sub.material].alpha != AlphaMode::Opaque) {
                continue;
            }
            stamp_range(sub.first_index, sub.index_count);
        }
    }
}

} // namespace oe::render
