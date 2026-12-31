#include "oe/render/ground_paint.hpp"

#include <algorithm>
#include <array>
#include <set>

namespace oe::render {
namespace {

using namespace model;
constexpr int kCorners = kPaintSide + 1;
constexpr float kBelow = -1e5f;  // under any ground
constexpr float kLap = 1;        // pieces that cover reach this far under each other: no hairline gaps
constexpr int kNothing = 4;      // of 255: rounding, not bare ground

// Greedy rectangles over the cells marked in `mask`, which is used up.
template <class Emit> void rectangles(std::vector<std::uint8_t>& mask, Emit emit) {
    const auto at = [&](int x, int y) -> std::uint8_t& {
        return mask[static_cast<std::size_t>(y * kPaintSide + x)];
    };
    for (int y = 0; y < kPaintSide; ++y) {
        for (int x = 0; x < kPaintSide; ++x) {
            if (!at(x, y)) continue;
            int right = x + 1, top = y + 1;
            while (right < kPaintSide && at(right, y)) ++right;
            const auto whole_row = [&](int row) {
                for (int i = x; i < right; ++i) {
                    if (!at(i, row)) return false;
                }
                return true;
            };
            while (top < kPaintSide && whole_row(top)) ++top;
            for (int j = y; j < top; ++j) {
                for (int i = x; i < right; ++i) at(i, j) = 0;
            }
            emit(x, y, right, top);
        }
    }
}

void add_quad(Mesh& mesh, Vec2 low, Vec2 high, const std::array<std::uint32_t, 4>& alpha) {
    const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
    const Vec2 at[4] = {low, {high.x, low.y}, high, {low.x, high.y}};
    for (std::size_t i = 0; i < 4; ++i) {
        MeshVertex v{};
        v.position = {at[i].x, at[i].y, kBelow};
        v.normal = {0, 0, 1};
        mesh.vertices.push_back(v);
        mesh.vertex_colors.push_back(alpha[i] << 24 | 0xffffffu);
    }
    // Cut along the diagonal of the terrain's own cells.
    for (const auto& corners : {std::array<std::uint32_t, 3>{0, 1, 2}, std::array<std::uint32_t, 3>{0, 2, 3}}) {
        MeshTriangle t{};
        for (std::size_t k = 0; k < 3; ++k) t.vertices[k] = first + corners[k];
        t.material = 0;
        mesh.triangles.push_back(t);
    }
}

} // namespace

std::vector<PaintedPiece> painted_pieces(const GroundPaint& paint, PaintChunk chunk) {
    // The layers with a tile here or in the chunks that own the far corners.
    std::vector<std::size_t> used;
    std::vector<std::vector<std::uint8_t>> weights;
    for (std::size_t l = 0; l < paint.layers.size(); ++l) {
        const auto& tiles = paint.layers[l].tiles;
        std::vector<std::uint8_t> w;
        for (int dy = 0; dy < 2; ++dy) {
            for (int dx = 0; dx < 2; ++dx) {
                const auto tile = tiles.find({chunk.first + dx, chunk.second + dy});
                if (tile == tiles.end() || tile->second.size() != kPaintSamples) continue;
                w.resize(std::size_t{kCorners} * kCorners);
                for (int y = dy * kPaintSide; y < (dy ? kCorners : kPaintSide); ++y) {
                    for (int x = dx * kPaintSide; x < (dx ? kCorners : kPaintSide); ++x) {
                        w[static_cast<std::size_t>(y * kCorners + x)] = tile->second[static_cast<std::size_t>(
                            (y - dy * kPaintSide) * kPaintSide + x - dx * kPaintSide)];
                    }
                }
            }
        }
        if (std::any_of(w.begin(), w.end(), [](std::uint8_t v) { return v != 0; })) {
            used.push_back(l);
            weights.push_back(std::move(w));
        }
    }
    std::vector<PaintedPiece> out;
    if (used.empty()) return out;

    // Weights to the opacity of each layer drawn over those below it: w / (bare ground + weights up to it).
    // Where only higher layers are, it stays opaque beneath them, so that no floor shows between two materials.
    std::vector<std::vector<std::uint8_t>> alpha(used.size());
    for (auto& a : alpha) a.resize(weights[0].size());
    for (std::size_t i = 0; i < weights[0].size(); ++i) {
        int sum = 0;
        for (const auto& w : weights) sum += w[i];
        int below = 255 - sum <= kNothing ? 0 : 255 - sum;
        for (std::size_t l = 0; l < used.size(); ++l) {
            const int w = weights[l][i];
            below += w;
            alpha[l][i] = static_cast<std::uint8_t>(below == 0 ? 255 : (w * 255 + below / 2) / below);
        }
    }
    const float x0 = static_cast<float>(chunk.first) * kPaintSide * kPaintStep;
    const float y0 = static_cast<float>(chunk.second) * kPaintSide * kPaintStep;
    const auto place = [&](int x, int y, float lap) {
        return Vec2{x0 + static_cast<float>(x) * kPaintStep + lap, y0 + static_cast<float>(y) * kPaintStep + lap};
    };
    std::vector<std::uint8_t> hidden(kPaintSamples); // cells that a higher layer covers
    out.resize(used.size());
    for (std::size_t l = used.size(); l-- > 0;) {
        PaintedPiece& piece = out[l];
        piece.layer = used[l];
        piece.mesh.materials.resize(1);
        std::vector<std::uint8_t> solid(kPaintSamples);
        for (int y = 0; y < kPaintSide; ++y) {
            for (int x = 0; x < kPaintSide; ++x) {
                const auto cell = static_cast<std::size_t>(y * kPaintSide + x);
                const auto c = static_cast<std::size_t>(y * kCorners + x);
                const std::array<std::size_t, 4> corners{c, c + 1, c + kCorners + 1, c + kCorners};
                if (hidden[cell] || std::none_of(corners.begin(), corners.end(),
                                                 [&](std::size_t i) { return weights[l][i] != 0; })) {
                    continue;
                }
                std::array<std::uint32_t, 4> a{};
                for (std::size_t k = 0; k < 4; ++k) a[k] = alpha[l][corners[k]];
                if (a == std::array<std::uint32_t, 4>{255, 255, 255, 255}) {
                    solid[cell] = hidden[cell] = 1;
                } else {
                    add_quad(piece.mesh, place(x, y, 0), place(x + 1, y + 1, 0), a);
                }
            }
        }
        rectangles(solid, [&](int left, int bottom, int right, int top) {
            add_quad(piece.mesh, place(left, bottom, -kLap), place(right, top, kLap), {255, 255, 255, 255});
        });
    }
    std::erase_if(out, [](const PaintedPiece& p) { return p.mesh.triangles.empty(); });
    return out;
}

std::vector<PaintChunk> painted_chunks(const GroundPaint& paint) {
    std::set<PaintChunk> all;
    for (const PaintLayer& layer : paint.layers) {
        for (const auto& [chunk, tile] : layer.tiles) {
            for (int dy = 0; dy < 2; ++dy) {
                for (int dx = 0; dx < 2; ++dx) all.insert({chunk.first - dx, chunk.second - dy});
            }
        }
    }
    return {all.begin(), all.end()};
}

} // namespace oe::render
