#pragma once
// Ground painted with materials on the screen (docs/presentation.md "Ground materials").

#include "map_surfaces.hpp"

#include "oe/model/ground_paint.hpp"

#include <map>
#include <span>
#include <vector>

namespace oe::viewer {

class PaintSurfaces {
  public:
    PaintSurfaces(AssetLoader& loader, GpuAssets& gpu, drivers::Renderer& renderer) :
        loader_(loader), gpu_(gpu), renderer_(renderer) {}

    // All of it in few meshes, for playing.
    void build(const model::GroundPaint& paint, const model::Heightfield& terrain, render::InstanceSet& instances);
    // For the editor: makes these chunks again, each with meshes of its own.
    void update(const model::GroundPaint& paint, const model::Heightfield& terrain, render::InstanceSet& instances,
                std::span<const model::PaintChunk> chunks);

  private:
    std::vector<render::RenderMesh> meshes(const model::GroundPaint& paint, const model::Heightfield& terrain,
                                           std::span<const model::PaintChunk> chunks);
    AssetLoader& loader_;
    GpuAssets& gpu_;
    drivers::Renderer& renderer_;
    std::map<model::PaintChunk, EditableSurface> items_;
};

} // namespace oe::viewer
