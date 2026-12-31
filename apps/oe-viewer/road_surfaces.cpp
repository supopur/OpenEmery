#include "road_surfaces.hpp"

#include "oe/codec/native/material.hpp"
#include "oe/core/parallel.hpp"
#include "oe/render/terrain_lod.hpp"
#include "oe/render/overlays.hpp"
#include "oe/roads/expand.hpp"
#include "oe/roads/textures.hpp"

#include <map>
#include <set>

namespace oe::viewer {

std::vector<render::RenderMesh>
RoadSurfaces::meshes(const std::vector<const std::vector<roads::SurfacePiece>*>& all, const model::Heightfield& terrain,
                     bool lods) {
    render::OverlayBatcher overlays;
    render::GroundMaterial ground;
    ground.conform = true;
    std::map<std::pair<bool, std::string>, model::Mesh> solid; // of bridges, by marking and texture
    std::unordered_map<std::uint32_t, render::MaterialMaps> maps;
    const auto texture = [&](const std::string& name) {
        const auto cpu = loader_.texture(name);
        const auto handle = gpu_.texture(cpu.get());
        if (cpu->ok() && handle != gpu_.checker_texture()) {
            maps.try_emplace(handle, gpu_.material_maps(cpu->path));
        }
        return handle;
    };
    // A mod's material for a surface: Materials/Roads/<name>.oemat.toml (docs/modding/roads.md). Its number
    // stands in for a texture while the pieces are batched.
    constexpr std::uint32_t kMadeIds = 0x40000000u;
    std::vector<render::Material> made;
    struct Worn {
        std::uint32_t id = 0;
        float uv_scale = 1;
        bool solid = false;
    };
    std::map<std::string, std::optional<Worn>> worn;
    const auto material_of = [&](const std::string& name) -> const std::optional<Worn>& {
        const auto [slot, fresh] = worn.try_emplace(name);
        if (fresh && roads::is_road_texture(name)) {
            const std::string file = "Materials/Roads/" + name.substr(roads::kTexturePrefix.size()) +
                                     std::string(codec::native::kMaterialSuffix);
            if (loader_.vfs().exists(file)) {
                if (const auto material = loader_.material(file); material->ok) {
                    render::Material look = gpu_.material(material);
                    look.shading = render::Shading::Surface;
                    look.maps.ground = true;
                    const float repeat = name == roads::kPaving ? 2.0f : 4.0f; // metres, of the pieces' UVs
                    slot->second = Worn{kMadeIds + static_cast<std::uint32_t>(made.size()),
                                        repeat / std::max(material->source.size_m[0], 0.02f),
                                        look.maps.pbr && look.alpha == render::AlphaMode::Opaque && look.color.w >= 1};
                    made.push_back(look);
                }
            }
        }
        return slot->second;
    };
    const auto wear = [&](render::Material& to, std::uint32_t id) {
        const auto alpha = to.alpha;
        const auto layer = to.layer;
        const bool was_solid = to.maps.solid;
        to = made[id - kMadeIds];
        to.maps.solid = was_solid;
        to.alpha = alpha;
        to.layer = layer;
    };
    for (const auto* pieces : all) {
        for (const roads::SurfacePiece& p : *pieces) {
            if (!p.bridge) {
                const auto& own = material_of(p.texture);
                ground.solid = own && own->solid;
                overlays.add(p.mesh, {}, own ? own->id : texture(p.texture),
                             p.marking ? kRoadMarkingLayer : kRoadLayer, own ? own->uv_scale : 1, &ground, &terrain);
                continue;
            }
            model::Mesh& to = solid[{p.marking, p.texture}];
            const auto first = static_cast<std::uint32_t>(to.vertices.size());
            to.vertices.insert(to.vertices.end(), p.mesh.vertices.begin(), p.mesh.vertices.end());
            for (model::MeshTriangle t : p.mesh.triangles) {
                for (auto& v : t.vertices) {
                    v += first;
                }
                t.material = 0;
                to.triangles.push_back(t);
            }
            if (to.materials.empty()) {
                to.materials.emplace_back();
            }
        }
    }
    auto out = overlays.build();
    if (lods) {
        parallel_for(out.size(), [&](std::size_t i) { render::add_ground_lods(out[i]); });
    }
    for (auto& [key, mesh] : solid) {
        render::RenderMesh m = render::build_render_mesh(mesh);
        m.ground = true;
        const auto& own = material_of(key.second);
        if (own) {
            for (auto& v : m.vertices) {
                v.uv = {v.uv.x * own->uv_scale, v.uv.y * own->uv_scale};
            }
        }
        for (auto& material : m.materials) {
            material.texture = own ? own->id : texture(key.second);
            material.alpha = key.first ? render::AlphaMode::Blend : render::AlphaMode::Opaque;
            material.layer = key.first ? kRoadMarkingLayer : 0;
        }
        out.push_back(std::move(m));
    }
    for (auto& m : out) {
        for (auto& material : m.materials) {
            if (material.texture != render::kNoTexture && material.texture >= kMadeIds) {
                wear(material, material.texture);
            } else if (const auto it = maps.find(material.texture); it != maps.end()) {
                material.maps = it->second;
            }
        }
    }
    return out;
}

void RoadSurfaces::build(const model::RoadNetwork& roads, const model::Heightfield& terrain,
                         render::InstanceSet& instances) {
    if (roads.empty()) {
        return;
    }
    const auto ground = roads::ground_of(terrain);
    const roads::Layout layout = roads::lay_out(roads, ground);
    const std::size_t n = layout.segments.size();
    std::vector<std::vector<roads::SurfacePiece>> made(n + layout.junctions.size());
    parallel_for(made.size(), [&](std::size_t i) {
        made[i] = i < n ? roads::segment_surface(roads, layout, i, ground)
                        : roads::junction_surface(roads, layout, i - n, ground);
    });
    std::vector<const std::vector<roads::SurfacePiece>*> all;
    for (const auto& m : made) {
        all.push_back(&m);
    }
    for (const auto& m : meshes(all, terrain, true)) {
        const auto handle = renderer_.create_mesh(m);
        if (!handle) {
            loader_.warn("roads: " + handle.error().message);
            continue;
        }
        instances.add(*handle, Mat4{}, m.bounds, 0, render::Mobility::Static,
                      !m.materials.empty() && m.materials[0].alpha == render::AlphaMode::Opaque);
    }
}

void RoadSurfaces::update(const model::RoadNetwork& roads, const roads::Layout& layout,
                          const model::Heightfield& terrain, render::InstanceSet& instances, bool all) {
    std::set<std::uint32_t> dirty;
    if (all || roads.left_hand != shown_.left_hand) {
        for (const auto& n : roads.nodes) dirty.insert(n.id);
        for (const auto& s : roads.segments) dirty.insert(s.id);
    } else {
        std::unordered_map<std::uint32_t, const model::RoadNode*> nodes;
        std::unordered_map<std::uint32_t, const model::RoadSegment*> segments;
        for (const auto& n : shown_.nodes) nodes[n.id] = &n;
        for (const auto& s : shown_.segments) segments[s.id] = &s;
        for (const auto& n : roads.nodes) {
            const auto it = nodes.find(n.id);
            if (it == nodes.end() || !(*it->second == n)) dirty.insert(n.id);
            if (it != nodes.end()) nodes.erase(it);
        }
        for (const auto& s : roads.segments) {
            const auto it = segments.find(s.id);
            if (it == segments.end() || !(*it->second == s)) {
                dirty.insert({s.id, s.a, s.b});
                if (it != segments.end()) dirty.insert({it->second->a, it->second->b});
            }
            if (it != segments.end()) segments.erase(it);
        }
        for (const auto& [id, s] : segments) dirty.insert({s->a, s->b}); // what is gone leaves its junctions changed
        // A junction reaches into its segments, and those carry its lanes to the next one.
        for (int ring = 0; ring < 2 && !dirty.empty(); ++ring) {
            std::set<std::uint32_t> more;
            for (const auto& s : roads.segments) {
                if (dirty.contains(s.a) || dirty.contains(s.b)) more.insert({s.id, s.a, s.b});
            }
            dirty.merge(more);
        }
    }
    std::set<std::uint32_t> there;
    for (const auto& n : roads.nodes) there.insert(n.id);
    for (const auto& s : roads.segments) there.insert(s.id);
    for (auto& [id, item] : items_) {
        if (!there.contains(id)) {
            item.clear(renderer_, instances);
        }
    }
    const auto ground = roads::ground_of(terrain);
    struct Work {
        std::uint32_t id;
        std::size_t index;
        bool segment;
        std::vector<roads::SurfacePiece> pieces;
    };
    std::vector<Work> work;
    for (std::size_t i = 0; i < roads.segments.size(); ++i) {
        if (dirty.contains(roads.segments[i].id)) work.push_back({roads.segments[i].id, i, true, {}});
    }
    for (std::size_t i = 0; i < roads.nodes.size(); ++i) {
        if (dirty.contains(roads.nodes[i].id)) work.push_back({roads.nodes[i].id, i, false, {}});
    }
    const auto make = [&](std::size_t i) {
        Work& w = work[i];
        w.pieces = w.segment ? roads::segment_surface(roads, layout, w.index, ground)
                             : roads::junction_surface(roads, layout, w.index, ground);
    };
    if (work.size() > 32) { // threads cost more than a few pieces do
        parallel_for(work.size(), make);
    } else {
        for (std::size_t i = 0; i < work.size(); ++i) make(i);
    }
    for (Work& w : work) {
        auto [it, fresh] = items_.try_emplace(w.id);
        EditableSurface& item = it->second;
        if (fresh) {
            item.pooled = false; // every mesh here is one that can be given back
        }
        item.clear(renderer_, instances);
        for (const auto& m : meshes({&w.pieces}, terrain, false)) {
            if (m.indices.empty()) continue;
            const auto handle = renderer_.create_mesh(m, true);
            if (!handle) {
                loader_.warn("roads: " + handle.error().message);
                continue;
            }
            const auto i = item.handles.size();
            if (i == item.slots.size()) {
                item.slots.push_back(
                    instances.add(*handle, Mat4{}, m.bounds, 0, render::Mobility::Static, false));
            } else {
                instances.replace_geometry(item.slots[i], *handle, m.bounds, Mat4{});
                instances.set_visible(item.slots[i], true);
            }
            item.handles.push_back(*handle);
        }
    }
    shown_ = roads;
}

} // namespace oe::viewer
