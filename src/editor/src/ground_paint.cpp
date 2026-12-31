#include "oe/editor/ground_paint.hpp"

#include <algorithm>
#include <cmath>

namespace oe::editor {
namespace {

using namespace model;
constexpr int kNothing = 4; // of 255: rounding, not bare ground

PaintChunk chunk_of(int x, int y) {
    const auto down = [](int v) { return v >= 0 ? v / kPaintSide : -((kPaintSide - 1 - v) / kPaintSide); };
    return {down(x), down(y)};
}
std::size_t sample_of(int x, int y, PaintChunk c) {
    return static_cast<std::size_t>((y - c.second * kPaintSide) * kPaintSide + x - c.first * kPaintSide);
}
const PaintLayer* find_layer(const GroundPaint& paint, std::uint32_t id) {
    const auto at = std::find_if(paint.layers.begin(), paint.layers.end(), [&](const auto& l) { return l.id == id; });
    return at == paint.layers.end() ? nullptr : &*at;
}
PaintChange::Layers list(const GroundPaint& paint) {
    PaintChange::Layers out;
    for (const auto& l : paint.layers) out.emplace_back(l.id, l.material);
    return out;
}

} // namespace

PaintStroke::PaintStroke(GroundPaint before, std::string material)
    : before_(std::move(before)), paint_(before_), target_(paint_.layers.size()) {
    if (material.empty()) return;
    std::uint32_t id = 0;
    for (std::size_t i = 0; i < paint_.layers.size(); ++i) {
        id = std::max(id, paint_.layers[i].id);
        if (paint_.layers[i].material == material) {
            target_ = i;
            return;
        }
    }
    if (paint_.layers.size() >= kMaxPaintLayers) {
        ok_ = false;
        return;
    }
    paint_.layers.push_back({id + 1, std::move(material), {}});
}

void PaintStroke::sweep(const Heightfield& field, Vec3 a, Vec3 b, const GroundBrush& brush) {
    const float r = brush.radius;
    if (!ok_ || !(r > 0) || r > kMaxGroundBrush || field.width < 2 || field.height < 2 || !(field.spacing > 0) ||
        !std::isfinite(a.x + a.y + b.x + b.y)) {
        return;
    }
    const auto range = [&](float p, float q, float origin, std::uint32_t count) {
        const float end = origin + field.spacing * static_cast<float>(count - 1);
        const float lowest = -static_cast<float>(kMaxPaintChunk) * kPaintSide * kPaintStep;
        const float low = std::max({std::min(p, q) - r, origin, lowest});
        const float high = std::min({std::max(p, q) + r, end, -lowest - kPaintStep});
        return std::pair{static_cast<int>(std::ceil(low / kPaintStep)), static_cast<int>(std::floor(high / kPaintStep))};
    };
    const auto [left, right] = range(a.x, b.x, field.origin.x, field.width);
    const auto [bottom, top] = range(a.y, b.y, field.origin.y, field.height);
    const float dx = b.x - a.x, dy = b.y - a.y, squared = dx * dx + dy * dy;
    for (int y = bottom; y <= top; ++y) {
        for (int x = left; x <= right; ++x) {
            const float px = static_cast<float>(x) * kPaintStep - a.x, py = static_cast<float>(y) * kPaintStep - a.y;
            const float t = squared > 0 ? std::clamp((px * dx + py * dy) / squared, 0.f, 1.f) : 0;
            const float d = std::hypot(px - t * dx, py - t * dy) / r;
            if (d > 1) continue;
            const float u = brush.hardness >= 1 ? 1 : std::clamp((1 - d) / (1 - brush.hardness), 0.f, 1.f);
            const float cover = std::clamp(u * u * (3 - 2 * u) * brush.opacity, 0.f, 1.f);
            const PaintChunk chunk = chunk_of(x, y);
            const std::size_t i = sample_of(x, y, chunk);
            auto& touched = touched_[chunk];
            touched.resize(kPaintSamples);
            if (cover <= touched[i]) continue;
            touched[i] = cover;

            // Always from what was there before the stroke.
            int sum = 0, others = 0;
            for (std::size_t l = 0; l < paint_.layers.size(); ++l) {
                int w = 0;
                if (l < before_.layers.size()) {
                    const auto tile = before_.layers[l].tiles.find(chunk);
                    if (tile != before_.layers[l].tiles.end()) w = tile->second[i];
                }
                sum += w;
                if (l == target_) continue;
                const int left_of_it = static_cast<int>(std::lround(static_cast<float>(w) * (1 - cover)));
                others += left_of_it;
                if (w) {
                    paint_.layers[l].tiles.at(chunk)[i] = static_cast<std::uint8_t>(left_of_it);
                }
            }
            if (target_ < paint_.layers.size()) {
                auto& tile = paint_.layers[target_].tiles[chunk];
                tile.resize(kPaintSamples);
                // The weights fill up exactly where no floor showed, whatever the rounding.
                const float bare = 255 - sum <= kNothing ? 0 : static_cast<float>(255 - sum) * (1 - cover);
                tile[i] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(255 - bare)) - others, 0, 255));
            }
            // The samples at a chunk's low edges are corners of the chunks before it as well.
            const bool west = x == chunk.first * kPaintSide, south = y == chunk.second * kPaintSide;
            changed_.insert(chunk);
            if (west) changed_.insert({chunk.first - 1, chunk.second});
            if (south) changed_.insert({chunk.first, chunk.second - 1});
            if (west && south) changed_.insert({chunk.first - 1, chunk.second - 1});
        }
    }
}

PaintChange PaintStroke::change() const {
    GroundPaint kept = paint_;
    for (auto& layer : kept.layers) {
        std::erase_if(layer.tiles, [](const auto& tile) {
            return std::all_of(tile.second.begin(), tile.second.end(), [](std::uint8_t w) { return w == 0; });
        });
    }
    std::erase_if(kept.layers, [](const PaintLayer& l) { return l.tiles.empty(); });
    return paint_change(before_, kept);
}

PaintChange paint_change(const GroundPaint& before, const GroundPaint& after) {
    PaintChange out;
    out.before = list(before);
    out.after = list(after);
    for (const auto& layer : before.layers) {
        const PaintLayer* now = find_layer(after, layer.id);
        for (const auto& [chunk, tile] : layer.tiles) {
            const auto at = now ? now->tiles.find(chunk) : layer.tiles.end();
            if (!now || at == now->tiles.end()) {
                out.tiles.push_back({layer.id, chunk, tile, {}});
            } else if (at->second != tile) {
                out.tiles.push_back({layer.id, chunk, tile, at->second});
            }
        }
    }
    for (const auto& layer : after.layers) {
        const PaintLayer* was = find_layer(before, layer.id);
        for (const auto& [chunk, tile] : layer.tiles) {
            if (!was || !was->tiles.contains(chunk)) out.tiles.push_back({layer.id, chunk, {}, tile});
        }
    }
    return out;
}

std::string painted_material(const GroundPaint& paint, Vec3 at) {
    if (!(std::abs(at.x) < 1e7f && std::abs(at.y) < 1e7f)) return {};
    const int x = static_cast<int>(std::lround(at.x / kPaintStep)), y = static_cast<int>(std::lround(at.y / kPaintStep));
    const PaintChunk chunk = chunk_of(x, y);
    int most = 0, sum = 0;
    std::string out;
    for (const auto& layer : paint.layers) {
        const auto tile = layer.tiles.find(chunk);
        if (tile == layer.tiles.end()) continue;
        const int w = tile->second[sample_of(x, y, chunk)];
        sum += w;
        if (w > most) most = w, out = layer.material;
    }
    return most >= 255 - sum ? out : std::string();
}

} // namespace oe::editor
