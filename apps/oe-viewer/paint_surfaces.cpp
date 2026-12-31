#include "paint_surfaces.hpp"

#include "road_surfaces.hpp" // the order of the ground's layers

#include "oe/core/parallel.hpp"
#include "oe/render/ground_paint.hpp"
#include "oe/render/overlays.hpp"
#include "oe/render/terrain_lod.hpp"

namespace oe::viewer {

std::vector<render::RenderMesh> PaintSurfaces::meshes(const model::GroundPaint& paint,
                                                      const model::Heightfield& terrain,
                                                      std::span<const model::PaintChunk> chunks) {
    std::vector<std::vector<render::PaintedPiece>> pieces(chunks.size());
    const auto cut = [&](std::size_t i) { pieces[i] = render::painted_pieces(paint, chunks[i]); };
    if (chunks.size() > 8) {
        parallel_for(chunks.size(), cut);
    } else {
        for (std::size_t i = 0; i < chunks.size(); ++i) cut(i);
    }
    // The batches are told apart by the layer's number, which stands in for the texture.
    render::OverlayBatcher overlays;
    std::map<std::size_t, std::pair<render::Material, render::GroundMaterial>> worn;
    for (const auto& chunk : pieces) {
        for (const auto& piece : chunk) {
            auto [at, fresh] = worn.try_emplace(piece.layer);
            auto& [look, ground] = at->second;
            if (fresh) {
                look = ground_look(loader_, gpu_, paint.layers[piece.layer].material, ground);
            }
            overlays.add(piece.mesh, {}, static_cast<std::uint32_t>(piece.layer), kPaintLayer, 1, &ground, &terrain);
        }
    }
    auto out = overlays.build();
    for (auto& mesh : out) {
        auto& material = mesh.materials[0];
        const auto layer = material.texture;
        const bool solid = material.maps.solid;
        material = worn.at(layer).first;
        material.alpha = render::AlphaMode::Blend;
        material.layer = kPaintLayer;
        material.maps.solid = solid;
        material.maps.order = static_cast<std::uint8_t>(layer);
    }
    return out;
}

void PaintSurfaces::build(const model::GroundPaint& paint, const model::Heightfield& terrain,
                          render::InstanceSet& instances) {
    if (paint.empty()) {
        return;
    }
    auto all = meshes(paint, terrain, render::painted_chunks(paint));
    parallel_for(all.size(), [&](std::size_t i) { render::add_ground_lods(all[i]); });
    for (const auto& mesh : all) {
        const auto handle = renderer_.create_mesh(mesh);
        if (!handle) {
            loader_.warn("painted ground: " + handle.error().message);
            continue;
        }
        instances.add(*handle, Mat4{}, mesh.bounds, 0, render::Mobility::Static, false);
    }
}

void PaintSurfaces::update(const model::GroundPaint& paint, const model::Heightfield& terrain,
                           render::InstanceSet& instances, std::span<const model::PaintChunk> chunks) {
    for (const auto& chunk : chunks) {
        auto item = items_.find(chunk);
        if (item != items_.end()) {
            item->second.clear(renderer_, instances);
        }
        for (const auto& mesh : meshes(paint, terrain, {&chunk, 1})) {
            if (mesh.indices.empty()) continue;
            const auto handle = renderer_.create_mesh(mesh, true);
            if (!handle) {
                loader_.warn("painted ground: " + handle.error().message);
                continue;
            }
            if (item == items_.end()) {
                item = items_.try_emplace(chunk).first;
                item->second.pooled = false; // every mesh here is one that can be given back
            }
            EditableSurface& surface = item->second;
            const auto i = surface.handles.size();
            if (i == surface.slots.size()) {
                surface.slots.push_back(
                    instances.add(*handle, Mat4{}, mesh.bounds, 0, render::Mobility::Static, false));
            } else {
                instances.replace_geometry(surface.slots[i], *handle, mesh.bounds, Mat4{});
                instances.set_visible(surface.slots[i], true);
            }
            surface.handles.push_back(*handle);
        }
    }
}

} // namespace oe::viewer
