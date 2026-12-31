#pragma once
// Ground painted with materials in the editor (docs/formats/native-map.md "Painted ground", D-199). Native
// maps only. For each material a weight per sample of a grid finer than the terrain's; what no weight
// covers shows the map's floor.

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace oe::model {

inline constexpr int kPaintSide = 64;       // samples along a chunk of 2048 units
inline constexpr float kPaintStep = 32;     // world units between them (0.49 m)
inline constexpr std::size_t kPaintSamples = std::size_t{kPaintSide} * kPaintSide;
inline constexpr std::size_t kMaxPaintLayers = 64;
inline constexpr std::int32_t kMaxPaintChunk = 512; // either way from the world's origin

// Chunk (x, y) owns the samples at ((x * 64 + column) * 32, (y * 64 + row) * 32), rows from the lowest Y.
using PaintChunk = std::pair<std::int32_t, std::int32_t>;
using PaintTile = std::vector<std::uint8_t>; // kPaintSamples weights; 255: only this material

struct PaintLayer {
    std::uint32_t id = 0; // never 0
    std::string material; // an .oemat.toml file of the mod
    std::map<PaintChunk, PaintTile> tiles;
    bool operator==(const PaintLayer&) const = default;
};

// The weights of a sample add up to at most 255. Later layers lie on earlier ones.
struct GroundPaint {
    std::vector<PaintLayer> layers;
    bool empty() const { return layers.empty(); }
    bool operator==(const GroundPaint&) const = default;
};

} // namespace oe::model
