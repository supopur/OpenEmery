#include "oe/render/terrain_lod.hpp"

#include "oe/model/map.hpp"
#include "oe/render/mesh_lod.hpp"
#include "oe/render/mesh_order.hpp"
#include "oe/render/mesh_simplify.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <memory>
#include <vector>

namespace oe::render {
namespace {

// A flat terrain chunk's bounding sphere, across: what mesh_lod_level measures.
constexpr float kChunkDiameter = model::kTerrainChunkSize * 1.41421356f;

struct Cell {
    std::uint32_t x = 0, y = 0;
    bool operator==(const Cell&) const = default;
};
Cell middle(Cell a, Cell b) {
    return {(a.x + b.x) / 2, (a.y + b.y) / 2};
}

// A square of 2^k cells cut into right triangles, each halved again and again at the middle of its
// long side. A triangle and its neighbour across the long side are halved together, so there are no gaps.
class HalvedSquare {
  public:
    HalvedSquare(const std::vector<Vertex>& vertices, std::uint32_t cells)
        : vertices_(vertices), cells_(cells), error_(vertices.size()) {
        // From the smallest triangles up: a middle's error is at least that of the middles that need it.
        for (std::uint32_t size = 1; size <= 2u * static_cast<std::uint32_t>(std::countr_zero(cells)); ++size) {
            const auto depth = 2 * static_cast<std::uint32_t>(std::countr_zero(cells)) - size;
            measure({0, 0}, {cells, cells}, {cells, 0}, depth);
            measure({cells, cells}, {0, 0}, {0, cells}, depth);
        }
    }

    // The triangles (counter-clockwise from above) of the coarsest cut within `error`.
    std::vector<std::uint32_t> cut(float error) const {
        std::vector<std::uint32_t> out;
        cut({0, 0}, {cells_, cells_}, {cells_, 0}, error, out);
        cut({cells_, cells_}, {0, 0}, {0, cells_}, error, out);
        return out;
    }

    Cell cell(std::uint32_t vertex) const { return {vertex % (cells_ + 1), vertex / (cells_ + 1)}; }

  private:
    std::uint32_t at(Cell c) const { return c.y * (cells_ + 1) + c.x; }
    static bool smallest(Cell a, Cell apex) {
        const auto far = [](std::uint32_t p, std::uint32_t q) { return p > q ? p - q : q - p; };
        return far(a.x, apex.x) + far(a.y, apex.y) <= 1;
    }

    // The triangles `depth` halvings below this one.
    void measure(Cell a, Cell b, Cell apex, std::uint32_t depth) {
        const Cell m = middle(a, b);
        if (depth > 0) {
            measure(apex, a, m, depth - 1);
            measure(b, apex, m, depth - 1);
            return;
        }
        if (m == a || m == b) {
            return;
        }
        float& e = error_[at(m)];
        e = std::max(e, std::abs((vertices_[at(a)].position.z + vertices_[at(b)].position.z) * 0.5f -
                                 vertices_[at(m)].position.z));
        if (!smallest(a, apex)) {
            e = std::max({e, error_[at(middle(a, apex))], error_[at(middle(b, apex))]});
        }
    }

    void cut(Cell a, Cell b, Cell apex, float error, std::vector<std::uint32_t>& out) const {
        const Cell m = middle(a, b);
        if (!smallest(a, apex) && error_[at(m)] > error) {
            cut(apex, a, m, error, out);
            cut(b, apex, m, error, out);
            return;
        }
        const Vec3 pa = vertices_[at(a)].position, pb = vertices_[at(b)].position,
                   pc = vertices_[at(apex)].position;
        const bool ccw = (pb.x - pa.x) * (pc.y - pa.y) - (pb.y - pa.y) * (pc.x - pa.x) > 0;
        out.insert(out.end(), {at(a), ccw ? at(b) : at(apex), ccw ? at(apex) : at(b)});
    }

    const std::vector<Vertex>& vertices_;
    std::uint32_t cells_;
    std::vector<float> error_;
};

// Walls hanging down from the outer edges.
void add_skirts(const RenderMesh& mesh, const HalvedSquare& square, std::uint32_t cells, float drop,
                std::vector<std::uint32_t>& triangles, MeshLodData& extra) {
    std::vector<std::uint32_t> lowered(mesh.vertices.size(), 0);
    const auto below = [&](std::uint32_t v) {
        if (lowered[v] == 0) {
            lowered[v] = static_cast<std::uint32_t>(mesh.vertices.size() + extra.vertices.size());
            extra.vertices.push_back(mesh.vertices[v]);
            extra.vertices.back().position.z -= drop;
        }
        return lowered[v];
    };
    const std::size_t count = triangles.size();
    for (std::size_t i = 0; i < count; i += 3) {
        for (std::size_t k = 0; k < 3; ++k) {
            const std::uint32_t p = triangles[i + k], q = triangles[i + (k + 1) % 3];
            const Cell a = square.cell(p), b = square.cell(q);
            if ((a.x == b.x && (a.x == 0 || a.x == cells)) || (a.y == b.y && (a.y == 0 || a.y == cells))) {
                const std::uint32_t p2 = below(p), q2 = below(q);
                triangles.insert(triangles.end(), {p, p2, q2, p, q2, q});
            }
        }
    }
}

// Appends a level's triangles; false if it saves too little over the finer one.
bool add_level(const RenderMesh& mesh, MeshLods& lods, unsigned level, std::span<const std::uint32_t> triangles,
               std::size_t finer) {
    if (triangles.empty() || triangles.size() * 10 > finer * 8) {
        return false;
    }
    const Submesh part{static_cast<std::uint32_t>(mesh.indices.size() + lods.extra.indices.size()),
                       static_cast<std::uint32_t>(triangles.size()), mesh.submeshes[0].material};
    lods.extra.indices.insert(lods.extra.indices.end(), triangles.begin(), triangles.end());
    lods.levels[level - 1] = {part};
    lods.whole[level - 1] = {part.first_index, part.index_count, 0};
    return true;
}

} // namespace

float ground_lod_error(unsigned level) {
    // mesh_lod_level: the first level begins at eight times medium_px, each further one at half of that.
    const float starts_px = MeshLodThresholds{}.medium_px * 8 / static_cast<float>(1u << (level - 1));
    return 0.5f * kChunkDiameter / starts_px;
}

void add_terrain_lods(RenderMesh& chunk, std::uint32_t cells) {
    if (!std::has_single_bit(cells) || cells < 2 || chunk.submeshes.size() != 1 ||
        chunk.vertices.size() != std::size_t{cells + 1} * (cells + 1)) {
        return;
    }
    const HalvedSquare square(chunk.vertices, cells);
    auto lods = std::make_shared<MeshLods>();
    lods->contiguous = true;
    lods->size = kChunkDiameter;
    std::size_t finer = chunk.indices.size();
    for (unsigned level = 1; level <= kMeshLods; ++level) {
        const float error = ground_lod_error(level);
        auto triangles = square.cut(error);
        const std::size_t vertices = lods->extra.vertices.size();
        add_skirts(chunk, square, cells, 4 * error, triangles, lods->extra);
        order_for_cache(triangles,
                        static_cast<std::uint32_t>(chunk.vertices.size() + lods->extra.vertices.size()));
        if (add_level(chunk, *lods, level, triangles, finer)) {
            finer = triangles.size();
        } else {
            lods->extra.vertices.resize(vertices);
        }
    }
    order_for_cache(chunk.indices, static_cast<std::uint32_t>(chunk.vertices.size()));
    chunk.allow_lod = true;
    chunk.lods = std::move(lods);
}

void add_ground_lods(RenderMesh& batch) {
    if (batch.submeshes.size() != 1 || batch.submeshes[0].first_index != 0 ||
        batch.submeshes[0].index_count != batch.indices.size() || batch.indices.size() < 3 * 64) {
        return;
    }
    auto lods = std::make_shared<MeshLods>();
    // As the renderer finds it (casts_whole says no for blended ones as well): one run of indices.
    lods->contiguous = casts_whole(batch);
    lods->size = kChunkDiameter;
    std::vector<std::uint32_t> triangles = batch.indices;
    std::size_t finer = triangles.size();
    for (unsigned level = 1; level <= kMeshLods; ++level) {
        SimplifyParams params;
        params.max_error = ground_lod_error(level) * 0.5f; // it adds up over the levels
        params.max_uv_error = std::min(0.25f, static_cast<float>(1u << level) / 128);
        triangles = simplify(batch.vertices, triangles, params);
        if (add_level(batch, *lods, level, triangles, finer)) {
            finer = triangles.size();
        }
    }
    batch.allow_lod = true;
    batch.lods = std::move(lods);
}

} // namespace oe::render
