#pragma once
// The roads of a native map on the screen: what oe::roads makes of the network, as meshes.
// On the ground they are overlays that follow the terrain; bridges are solid.

#include "map_surfaces.hpp"

#include "oe/model/road.hpp"
#include "oe/roads/layout.hpp"
#include "oe/roads/surfaces.hpp"

#include <unordered_map>
#include <vector>

namespace oe::viewer {

// Overlay layers, from the ground up: 0 the detail polygons that multiply it, then painted ground, the
// polygons with a colour of their own, roads, and the decals over them.
inline constexpr std::uint8_t kPaintLayer = 1, kPolygonLayer = 2, kRoadLayer = 3, kRoadMarkingLayer = 4,
                              kDecalLayer = 5;
// Sorts the detail polygons that only darken into batches of their own; drawn with layer 0.
inline constexpr std::uint8_t kModulateLayer = 6;

class RoadSurfaces {
  public:
    RoadSurfaces(AssetLoader& loader, GpuAssets& gpu, drivers::Renderer& renderer) :
        loader_(loader), gpu_(gpu), renderer_(renderer) {}

    // All roads at once in few meshes, for playing.
    void build(const model::RoadNetwork& roads, const model::Heightfield& terrain, render::InstanceSet& instances);
    // For the editor: a segment or junction has meshes of its own, and only those that an edit
    // changed are made again. `all`: the ground has changed.
    void update(const model::RoadNetwork& roads, const roads::Layout& layout, const model::Heightfield& terrain,
                render::InstanceSet& instances, bool all = false);

  private:
    std::vector<render::RenderMesh> meshes(const std::vector<const std::vector<roads::SurfacePiece>*>& pieces,
                                           const model::Heightfield& terrain, bool lods);
    AssetLoader& loader_;
    GpuAssets& gpu_;
    drivers::Renderer& renderer_;
    std::unordered_map<std::uint32_t, EditableSurface> items_; // ids of segments and nodes never meet
    model::RoadNetwork shown_;
};

} // namespace oe::viewer
