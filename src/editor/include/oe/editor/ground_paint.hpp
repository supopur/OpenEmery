#pragma once
// The material brush of the terrain tools (docs/editor.md "Terrain"), without an interface.

#include "oe/editor/command_stack.hpp"
#include "oe/core/math.hpp"
#include "oe/model/ground_paint.hpp"
#include "oe/model/map.hpp"

#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace oe::editor {

inline constexpr float kMinGroundBrush = 32.5f, kMaxGroundBrush = 80 * 65.0f; // radius: 0.5 to 80 m

struct GroundBrush {
    float radius = 400, hardness = 0.35f, opacity = 1; // as editor::Brush
};

// What one edit changed: the list of layers and the tiles, before and after (empty: not there).
struct PaintChange {
    struct Tile {
        std::uint32_t layer = 0;
        model::PaintChunk chunk;
        model::PaintTile before, after;
    };
    using Layers = std::vector<std::pair<std::uint32_t, std::string>>; // id and material, in drawing order
    Layers before, after;
    std::vector<Tile> tiles;
    bool empty() const { return before == after && tiles.empty(); }
};
PaintChange paint_change(const model::GroundPaint& before, const model::GroundPaint& after);
std::unique_ptr<Command> set_paint(PaintChange change, std::string label);

// One drag of the brush. Each sample remembers the strongest touch, so passing again in the same drag adds
// nothing, and the result does not depend on how fast the pointer moved.
class PaintStroke {
  public:
    // `material` empty: wipes to the map's floor.
    PaintStroke(model::GroundPaint before, std::string material);
    // False: there is no room for another material.
    bool ok() const { return ok_; }
    // From a to b, on the ground of `field`.
    void sweep(const model::Heightfield& field, Vec3 a, Vec3 b, const GroundBrush& brush);
    const model::GroundPaint& paint() const { return paint_; }
    // The chunks whose look has changed since the last call.
    std::set<model::PaintChunk> take_changed() { return std::exchange(changed_, {}); }
    // Without the layers and tiles that hold nothing any more.
    PaintChange change() const;

  private:
    model::GroundPaint before_, paint_;
    std::size_t target_ = 0; // its layer in paint_; layers.size(): none
    std::map<model::PaintChunk, std::vector<float>> touched_;
    std::set<model::PaintChunk> changed_;
    bool ok_ = true;
};

// The material that covers most of the ground there, "" for the map's floor.
std::string painted_material(const model::GroundPaint& paint, Vec3 at);

} // namespace oe::editor
