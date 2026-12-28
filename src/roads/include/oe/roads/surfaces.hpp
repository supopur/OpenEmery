#pragma once
// What a road looks like: triangles with the names of built-in textures (textures.hpp).

#include "oe/model/mesh.hpp"
#include "oe/roads/layout.hpp"

#include <string>
#include <vector>

namespace oe::roads {

struct SurfacePiece {
    std::string texture; // "oe:road/asphalt"
    bool marking = false; // drawn over the others
    bool bridge = false;  // solid and in the air; the others follow the ground
    model::Mesh mesh;
};

// `index`: in Layout::segments and Layout::junctions.
std::vector<SurfacePiece> segment_surface(const model::RoadNetwork& roads, const Layout& layout,
                                          std::size_t index, const Ground& ground);
std::vector<SurfacePiece> junction_surface(const model::RoadNetwork& roads, const Layout& layout,
                                           std::size_t index, const Ground& ground);

// The line that is drawn on the right of a strip at a place along the segment (0..1).
model::LaneLine line_at(const model::RoadSegment& segment, std::size_t strip, float t);

} // namespace oe::roads
