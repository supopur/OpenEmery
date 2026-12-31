#pragma once
// A map's water, decals and detail polygons, for the renderer (D-030, D-031).
//
// Knows the original game's rules for them (docs/formats/e4m.md): a liquid names
// an effect of the shader library (shader.vsf) whose first pass gives its texture
// and how that texture scrolls; a decal's vertices are offsets from a position in
// its placement block; a detail polygon's texture is a file in Textures/Detailpoly,
// repeated by a factor stored with the polygon. Moves into the assets layer later.

#include "oe/render/overlays.hpp"
#include "assets.hpp"

#include "oe/render/ray_lighting.hpp"
#include "oe/drivers/renderer.hpp"
#include "oe/model/map.hpp"
#include "oe/render/instances.hpp"

#include <string>
#include <vector>

namespace oe::viewer {

struct MapSurfaceCounts {
    std::vector<std::pair<std::uint32_t, render::InstanceSet::Id>> liquid_instances;
    std::size_t liquids = 0, liquid_meshes = 0;
    std::size_t decals = 0, details = 0, overlay_triangles = 0, overlay_batches = 0;
};

// Only the editor needs to replace an individual surface without reloading the scene.
struct EditableSurface {
    std::vector<render::InstanceSet::Id> slots;
    std::vector<std::uint32_t> handles;
    bool pooled = true; // initial geometry shares static blocks, replacements can be released
    void clear(drivers::Renderer& renderer, render::InstanceSet& instances);
};

// An editor material as it lies on the ground: what the renderer draws, and in `ground` how it is laid out.
render::Material ground_look(AssetLoader& loader, GpuAssets& gpu, const std::string& name,
                             render::GroundMaterial& ground);

// Builds the map's surfaces and adds them to `instances` as static instances that
// cast no shadow; gives the renderer the terrain's heights for the water's depth.
// Problems are logged through the loader and skipped.
MapSurfaceCounts
add_map_surfaces(AssetLoader& loader, GpuAssets& gpu, drivers::Renderer& renderer, const model::Map& map,
                 render::InstanceSet& instances, std::vector<std::string>& notes,
                 EditableSurface* surface = nullptr, const model::MapEntity* entity = nullptr,
                 render::RayRegistry* rays = nullptr);

} // namespace oe::viewer
