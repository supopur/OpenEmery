#pragma once
// Overlays: textured geometry that lies on other surfaces and is blended over them,
// such as a map's decals (road markings, stains) and detail polygons (painted
// ground: grass, sidewalk, gravel). See docs/formats/e4m.md and D-031.
//
// A map has thousands of them, each a few triangles. They never move, so they are
// merged once into large world-space meshes: one per (layer, texture, cell of a
// coarse grid). A frame then draws one call per batch in view, whatever the number
// of decals, and the grid lets culling skip the parts of the map out of view.

#include "oe/core/math.hpp"
#include "oe/core/result.hpp"
#include "oe/model/mesh.hpp"
#include "oe/render/mesh.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace oe::model { struct Heightfield; }

namespace oe::render {

// An explicit albedo replaces the legacy detail multiplier. A world-space
// repeat keeps adjoining polygons aligned, including across batch boundaries.
struct GroundMaterial {
    std::string albedo;
    float period = 0;
    float period_v = 0; // across; 0: as `period`
    float degrees = 0;
    float opacity = 1;
    bool conform = false;
    float relief = 2; // MaterialMaps::relief
    bool solid = false; // opaque: triangles that are nowhere faded go into batches with MaterialMaps::solid
};

Result<GroundMaterial> read_ground_material(std::string_view text);

class OverlayBatcher {
  public:
    // `cell_size`: world size of the grid cells that batches are split by.
    explicit OverlayBatcher(float cell_size = 8192) : cell_size_(cell_size) {}

    // Adds the triangles of `mesh` (all its materials), moved by `offset`, with the
    // renderer texture `texture`. Layers are drawn in increasing order (detail
    // polygons below decals). UVs are multiplied by `uv_scale`; vertex colors
    // (0xAARRGGBB) become the vertex color, alpha included. Triangles with bad
    // indices or non-finite positions are skipped.
    void add(const model::Mesh& mesh, Vec3 offset, std::uint32_t texture, std::uint8_t layer,
             float uv_scale = 1, const GroundMaterial* replacement = nullptr,
             const model::Heightfield* terrain = nullptr);

    // The batches: one mesh each, one submesh and one material (alpha Blend,
    // the texture, `layer`), positions in world space.
    std::vector<RenderMesh> build() const;

    std::size_t triangles() const { return triangles_; }
    std::size_t pieces() const { return pieces_; }
    // Triangles that should have followed the terrain but are too large for it: left as authored.
    std::size_t unconformed() const { return unconformed_; }

  private:
    using Key = std::tuple<std::uint8_t, std::uint32_t, bool, std::int32_t, std::int32_t>; // layer, texture, blended, cell
    float cell_size_;
    std::map<Key, RenderMesh> batches_;
    std::size_t triangles_ = 0, pieces_ = 0, unconformed_ = 0;
};

} // namespace oe::render
