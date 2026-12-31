#include "map_surfaces.hpp"
#include "paint_surfaces.hpp"
#include "road_surfaces.hpp"

#include "oe/codec/legacy/vsf.hpp"
#include "oe/codec/native/material.hpp"
#include "oe/core/parallel.hpp"
#include "oe/render/lights.hpp"
#include "oe/render/overlays.hpp"
#include "oe/render/terrain.hpp"
#include "oe/render/terrain_lod.hpp"
#include "oe/render/texture_decode.hpp"
#include "oe/render/water.hpp"
#include "oe/vfs/path.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <unordered_map>

namespace oe::viewer {
namespace {

// World size one repeat of a liquid's texture covers (our choice: the original's
// mapping of polygon to texture coordinates is not known).
constexpr float kLiquidTextureSize = 1024;
// Linear luminance of the water's body color on average: the liquid textures are
// dark (their mean is 0.01 to 0.06 in linear terms) because the original lit them
// twice over (modulate2x) and added an environment pass on top.
constexpr float kWaterBodyLuminance = 0.07f;

std::optional<std::vector<std::uint8_t>> from_hex(const std::string& s) {
    if (s.size() % 2 != 0) {
        return std::nullopt;
    }
    std::vector<std::uint8_t> out(s.size() / 2);
    auto nibble = [](char c) -> int {
        return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
    };
    for (std::size_t i = 0; i < out.size(); ++i) {
        const int hi = nibble(s[2 * i]), lo = nibble(s[2 * i + 1]);
        if (hi < 0 || lo < 0) {
            return std::nullopt;
        }
        out[i] = static_cast<std::uint8_t>(hi * 16 + lo);
    }
    return out;
}

// Little-endian float `index` of a raw hex block in `extra`.
std::optional<float> extra_float(const model::PropertyNode& extra, const char* key, std::size_t index) {
    const auto hex = extra.get_string(key);
    if (!hex) {
        return std::nullopt;
    }
    const auto bytes = from_hex(*hex);
    if (!bytes || bytes->size() < (index + 1) * 4) {
        return std::nullopt;
    }
    float f = 0;
    std::memcpy(&f, bytes->data() + index * 4, 4);
    return std::isfinite(f) ? std::optional<float>(f) : std::nullopt;
}

// How a detail polygon is blended, from its record.
model::DetailBlend blend_of(const model::PropertyNode& extra) {
    const auto bytes = from_hex(extra.get_string("b20").value_or(""));
    if (!bytes || bytes->size() < model::kDetailBlendAt + 4) {
        return model::DetailBlend::Detail;
    }
    std::uint32_t stored = 0;
    std::memcpy(&stored, bytes->data() + model::kDetailBlendAt, 4);
    return model::detail_blend(stored);
}

std::vector<float> parse_floats(const std::string& s) {
    std::vector<float> out;
    const char* p = s.c_str();
    while (*p) {
        char* end = nullptr;
        const float f = std::strtof(p, &end);
        if (end == p) {
            ++p;
            continue;
        }
        out.push_back(f);
        p = end;
    }
    return out;
}

// What the shader library says about a liquid effect: its texture and how the
// texture's two layers scroll (repeats per second).
struct LiquidLook {
    std::string texture;
    Vec4 scroll{0.01f, 0.005f, -0.005f, -0.01f};
};

class ShaderLibrary {
  public:
    explicit ShaderLibrary(AssetLoader& loader) {
        auto data = loader.read("shader.vsf");
        if (!data) {
            loader.warn("shader.vsf not found: liquids get a default look");
            return;
        }
        auto doc = codec::legacy::read_vsf(*data);
        if (!doc) {
            loader.warn("shader.vsf: " + doc.error().message);
            return;
        }
        for (const auto& node : doc->root.children) {
            if (const auto name = node.get_string("name")) {
                if (node.name == "SHADER") {
                    shaders_[*name] = node;
                } else if (node.name == "EFFECT") {
                    effects_[*name] = node;
                }
            }
        }
    }

    // The first fallback's first shader: the original's best quality.
    std::optional<LiquidLook> liquid(const std::string& effect) const {
        auto e = effects_.find(effect);
        if (e == effects_.end()) {
            return std::nullopt;
        }
        for (const auto& p : e->second.properties) {
            if (!p.key.starts_with("FALLBACK")) {
                continue;
            }
            const std::string list = model::to_string(p.value);
            auto s = shaders_.find(list.substr(0, list.find(',')));
            if (s == shaders_.end()) {
                return std::nullopt;
            }
            LiquidLook look;
            std::vector<Vec2> scrolls;
            for (const auto& stage : s->second.children) {
                const auto tex = stage.get_string("textureindex");
                if (!tex || stage.get_string("texgen_s")) { // texture coordinates from normals: lighting, not the liquid
                    continue;
                }
                const auto q1 = tex->find('"');
                const auto q2 = q1 == std::string::npos ? q1 : tex->find('"', q1 + 1);
                if (q2 == std::string::npos) {
                    continue;
                }
                if (look.texture.empty()) {
                    look.texture = tex->substr(q1 + 1, q2 - q1 - 1);
                }
                if (const auto scroll = stage.get_string("texturescroll")) {
                    const auto v = parse_floats(*scroll);
                    if (v.size() >= 2) {
                        scrolls.push_back({v[0], v[1]});
                    }
                }
            }
            if (look.texture.empty()) {
                return std::nullopt;
            }
            if (!scrolls.empty()) {
                const Vec2 b = scrolls.size() > 1 ? scrolls[1] : Vec2{-scrolls[0].y, scrolls[0].x};
                look.scroll = {scrolls[0].x, scrolls[0].y, b.x, b.y};
            }
            return look;
        }
        return std::nullopt;
    }

  private:
    std::unordered_map<std::string, model::PropertyNode> shaders_, effects_;
};

float srgb_to_linear(float c) {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

// Per-channel scale that turns the liquid texture into the water's body color: the
// texture's hue where it has one, a natural river green-blue where it is nearly grey
// (the dark liquids), at the body luminance kWaterBodyLuminance.
Vec4 water_tint(const CpuTexture& t) {
    model::Image img = t.picture();
    if (img.rgba.empty()) {
        return {1, 1, 1, 1};
    }
    double sum[3] = {0, 0, 0};
    std::size_t n = 0;
    for (std::size_t i = 0; i + 3 < img.rgba.size(); i += 4 * 7) {
        for (int c = 0; c < 3; ++c) {
            sum[c] += srgb_to_linear(img.rgba[i + c] / 255.0f);
        }
        ++n;
    }
    float mean[3];
    for (int c = 0; c < 3; ++c) {
        mean[c] = std::max(static_cast<float>(sum[c] / static_cast<double>(std::max<std::size_t>(n, 1))), 1e-4f);
    }
    const float hi = std::max({mean[0], mean[1], mean[2]});
    const float lo = std::min({mean[0], mean[1], mean[2]});
    const float saturation = 1 - lo / hi;
    const float own = std::clamp((saturation - 0.15f) / 0.45f, 0.0f, 1.0f);
    constexpr float kRiver[3] = {0.32f, 0.62f, 0.58f}; // hue of a clear river, linear
    float hue[3];
    for (int c = 0; c < 3; ++c) {
        hue[c] = own * (mean[c] / hi) + (1 - own) * kRiver[c];
    }
    const float luma = 0.2126f * hue[0] + 0.7152f * hue[1] + 0.0722f * hue[2];
    Vec4 tint{1, 1, 1, 1};
    float* out[3] = {&tint.x, &tint.y, &tint.z};
    for (int c = 0; c < 3; ++c) {
        *out[c] = std::clamp(hue[c] * kWaterBodyLuminance / luma / mean[c], 0.0f, 200.0f);
    }
    return tint;
}

} // namespace

render::Material ground_look(AssetLoader& loader, GpuAssets& gpu, const std::string& name,
                             render::GroundMaterial& ground) {
    const auto material = loader.material(name);
    render::Material look = gpu.material(material);
    ground.albedo = name;
    ground.period = material->source.size_m[0] * render::kUnitsPerMetre;
    ground.period_v = material->source.size_m[1] * render::kUnitsPerMetre;
    ground.degrees = material->source.rotation;
    ground.conform = true;
    ground.solid = look.maps.pbr && look.alpha == render::AlphaMode::Opaque && look.color.w >= 1 &&
                   look.shading == render::Shading::Surface;
    look.shading = render::Shading::Surface;
    look.maps.ground = true;
    return look;
}

void EditableSurface::clear(drivers::Renderer& renderer, render::InstanceSet& instances) {
    for (std::size_t i = 0; i < handles.size(); ++i) {
        instances.set_visible(slots[i], false);
        if (!pooled) {
            renderer.destroy_mesh(handles[i]);
        }
    }
    pooled = false;
    handles.clear();
}

MapSurfaceCounts add_map_surfaces(AssetLoader& loader, GpuAssets& gpu, drivers::Renderer& renderer,
                                  const model::Map& map, render::InstanceSet& instances,
                                  std::vector<std::string>& notes, EditableSurface* surface,
                                  const model::MapEntity* entity,
                                  render::RayRegistry* rays) {
    MapSurfaceCounts counts;
    const auto entities = entity ? std::span(entity, 1) : std::span(map.entities);
    if (!entity) {
        if (auto r = renderer.set_terrain_heights(render::build_height_texture(map.terrain)); !r) {
            loader.warn("terrain heights for water: " + r.error().message);
        }
    }
    std::uint32_t added = 0; // the last mesh add_mesh made
    render::InstanceSet::Id added_instance{};
    auto add_mesh = [&](const render::RenderMesh& mesh, const char* what) {
        if (mesh.indices.empty()) {
            return false;
        }
        auto handle = renderer.create_mesh(mesh, surface && !surface->pooled);
        if (!handle) {
            loader.warn(std::string(what) + ": " + handle.error().message);
            return false;
        }
        added = *handle;
        if (surface) {
            const auto i = surface->handles.size();
            if (i == surface->slots.size()) {
                surface->slots.push_back(instances.add(*handle, Mat4{}, mesh.bounds, 0,
                                                       render::Mobility::Static, false));
            } else {
                instances.replace_geometry(surface->slots[i], *handle, mesh.bounds, Mat4{});
                instances.set_visible(surface->slots[i], true);
            }
            surface->handles.push_back(*handle);
        } else {
            added_instance = instances.add(*handle, Mat4{}, mesh.bounds, 0, render::Mobility::Static, false);
        }
        return true;
    };

    // Water.
    std::optional<ShaderLibrary> library;
    const bool verbose = std::getenv("OE_VIEWER_VERBOSE") != nullptr;
    for (const auto& e : entities) {
        if (e.kind != model::MapEntityKind::Liquid || !e.area) {
            continue;
        }
        ++counts.liquids;
        if (!library) {
            library.emplace(loader);
        }
        const auto look = library->liquid(e.reference);
        std::string texture_path = look ? look->texture : "Textures/liquid0.dds";
        std::replace(texture_path.begin(), texture_path.end(), '\\', '/');
        if (!look) {
            loader.warn("liquid effect '" + e.reference + "' not in shader.vsf; drawn with " + texture_path);
        }
        auto cpu = loader.texture(texture_path);
        render::RenderMesh mesh = render::build_water_mesh(e, kLiquidTextureSize);
        if (mesh.indices.empty()) {
            loader.warn("liquid '" + e.name + "' has no area");
            continue;
        }
        auto& m = mesh.materials[0];
        m.shading = render::Shading::Water;
        m.texture = gpu.texture(cpu.get());
        if (cpu->ok()) m.maps = gpu.material_maps(cpu->path);
        m.color = water_tint(*cpu);
        m.scroll = look ? look->scroll : LiquidLook{}.scroll;
        if (add_mesh(mesh, "liquid")) {
            ++counts.liquid_meshes;
            if (!surface && !entity) {
                const auto index = static_cast<std::uint32_t>(&e - map.entities.data());
                counts.liquid_instances.emplace_back(index, added_instance);
            }
            if (rays) {
                // Reflections see water; its colour is the material's tint.
                render::RayMaterialSource colour;
                colour.average = Vec3{1, 1, 1};
                rays->set(added, render::make_ray_model(
                                     std::make_shared<render::RenderMesh>(std::move(mesh)), {colour}));
            }
        }
        if (verbose) {
            // Research: the water level against the terrain under the polygon.
            float lowest = 1e30f;
            for (const auto& p : e.area->points) {
                lowest = std::min(lowest, render::terrain_height(map.terrain, p.x, p.y).value_or(1e30f));
            }
            notes.push_back("liquid '" + e.name + "' " + e.reference + ": level " +
                            std::to_string(mesh.bounds.min.z) + ".." + std::to_string(mesh.bounds.max.z) +
                            ", terrain at its points from " + std::to_string(lowest) +
                            (e.widths.size() == 2 ? ", half-width " + std::to_string(e.widths[0] + e.widths[1])
                                                  : ", closed outline"));
        }
    }

    // Old multiply layers, lit ground replacements, then decals.
    render::OverlayBatcher overlays;
    struct Replacement {
        render::GroundMaterial material;
        std::uint32_t texture;
    };
    std::unordered_map<std::string, std::optional<Replacement>> replacements;
    std::size_t replaced = 0;
    std::unordered_map<std::string, std::uint32_t> textures;
    std::unordered_map<std::uint32_t, render::MaterialMaps> maps;
    const auto replacement_for = [&](const std::string& path) -> const std::optional<Replacement>& {
        auto [slot, fresh] = replacements.try_emplace(asset_key(path));
        if (!fresh) return slot->second;
        const auto file = path + ".material";
        auto layers = loader.vfs().read_layers(file);
        for (auto it = layers.rbegin(); it != layers.rend(); ++it) {
            if (!it->data) {
                loader.warn(file + ": " + it->data.error().message);
                continue;
            }
            const auto& data = *it->data;
            auto mat =
                render::read_ground_material({reinterpret_cast<const char*>(data.data()), data.size()});
            if (!mat) {
                loader.warn(file + ": " + mat.error().message);
                continue;
            }
            const auto cpu = loader.texture(mat->albedo);
            const auto texture = gpu.texture(cpu.get());
            if (!cpu->ok() || texture == gpu.checker_texture() || texture == render::kNoTexture) {
                loader.warn(file + ": unavailable albedo " + mat->albedo);
                continue;
            }
            auto pair = gpu.material_maps(cpu->path);
            pair.relief = mat->relief;
            maps.insert_or_assign(texture, pair);
            slot->second = Replacement{std::move(*mat), texture};
            break;
        }
        return slot->second;
    };
    auto texture_of = [&](const std::string& path, const std::string& fallback) {
        const std::string key = asset_key(path);
        if (auto it = textures.find(key); it != textures.end()) {
            return it->second;
        }
        auto cpu = loader.vfs().exists(path) || fallback.empty() ? loader.texture(path) : loader.texture(fallback);
        const std::uint32_t handle = gpu.texture(cpu.get());
        // Missing textures all share the checker: their material maps must not.
        if (cpu->ok() && handle != gpu.checker_texture()) {
            maps.emplace(handle, gpu.material_maps(cpu->path));
        }
        textures.emplace(key, handle);
        return handle;
    };
    // Polygons with a material of the editor. Two may use the same texture with different values (or none at
    // all), so the batches are told apart by numbers that no texture has.
    constexpr std::uint32_t kMadeIds = 0x40000000u;
    std::vector<render::Material> made;
    struct Laid {
        std::uint32_t id;
        render::GroundMaterial ground;
    };
    std::unordered_map<std::string, Laid> laid;
    // One of another scale is another one: where they overlap, the later polygon has to win as a whole.
    const auto laid_for = [&](const std::string& name, float scale) -> const Laid& {
        auto [slot, fresh] = laid.try_emplace(asset_key(name) + "|" + std::to_string(scale));
        if (!fresh) return slot->second;
        const render::Material look = ground_look(loader, gpu, name, slot->second.ground);
        slot->second.id = kMadeIds + static_cast<std::uint32_t>(made.size());
        made.push_back(look);
        return slot->second;
    };
    for (const auto& e : entities) {
        if (!e.mesh || e.mesh->materials.empty()) {
            continue;
        }
        if (e.kind == model::MapEntityKind::DetailPolygon &&
            codec::native::is_material_path(e.mesh->materials[0].texture)) {
            // Laid by the world, so that neighbours continue each other; the polygon's own factor scales it.
            const float scale = extra_float(e.extra, "b20", 4).value_or(1);
            const Laid& found = laid_for(e.mesh->materials[0].texture, scale);
            render::GroundMaterial ground = found.ground;
            if (scale > 0.01f && scale < 100) {
                ground.period *= scale;
                ground.period_v *= scale;
            }
            overlays.add(*e.mesh, {}, found.id, kPolygonLayer, 1, &ground, &map.terrain);
            ++counts.details;
            continue;
        }
        if (e.kind == model::MapEntityKind::DetailPolygon) {
            const std::string& name = e.mesh->materials[0].texture;
            const auto path = "Textures/Detailpoly/" + name;
            const auto& replacement = replacement_for(path);
            const auto tex = replacement ? replacement->texture : texture_of(path, "Textures/" + name);
            // The last float of the 20-byte block: how often the texture repeats (likely).
            const float repeat = extra_float(e.extra, "b20", 4).value_or(1);
            // Layer 0 multiplies the ground twice, kPolygonLayer draws lit color (the Blend mode and
            // replacements). kModulateLayer multiplies once, together with layer 0.
            const auto blend = blend_of(e.extra);
            const std::uint8_t layer = replacement || blend == model::DetailBlend::Blend ? kPolygonLayer
                                       : blend == model::DetailBlend::Modulate           ? kModulateLayer
                                                                                         : 0;
            overlays.add(*e.mesh, {}, tex, layer, repeat > 0 && repeat < 1000 ? repeat : 1,
                         replacement ? &replacement->material : nullptr, &map.terrain);
            if (replacement) ++replaced;
            ++counts.details;
        } else if (e.kind == model::MapEntityKind::Decal) {
            // Vertices are offsets from the position in floats 3..5 of the placement block.
            const auto x = extra_float(e.extra, "placement", 3);
            const auto y = extra_float(e.extra, "placement", 4);
            const auto z = extra_float(e.extra, "placement", 5);
            if (!x || !y || !z) {
                loader.warn("decal '" + e.name + "' has no placement");
                continue;
            }
            overlays.add(*e.mesh, {*x, *y, *z}, texture_of(e.mesh->materials[0].texture, ""), kDecalLayer);
            ++counts.decals;
        }
    }
    counts.overlay_triangles = overlays.triangles();
    auto batches = overlays.build();
    if (!entity) { // the editor makes single ones anew while they are edited
        parallel_for(batches.size(), [&](std::size_t i) { render::add_ground_lods(batches[i]); });
    }
    for (auto& batch : batches) {
        auto& material = batch.materials[0];
        if (material.texture >= kMadeIds && material.texture - kMadeIds < made.size()) {
            const std::uint8_t layer = material.layer;
            const bool solid = material.maps.solid;
            material = made[material.texture - kMadeIds];
            material.alpha = render::AlphaMode::Blend;
            material.layer = layer;
            material.maps.solid = solid;
        } else if (auto it = maps.find(material.texture); it != maps.end()) {
            material.maps = it->second;
        }
        if (batch.materials[0].layer == 0) {
            batch.materials[0].shading = render::Shading::Detail;
        } else if (batch.materials[0].layer == kModulateLayer) {
            batch.materials[0].shading = render::Shading::Modulate;
        }
        counts.overlay_batches += add_mesh(batch, "overlay batch") ? 1 : 0;
    }
    if (entity) {
        return counts;
    }
    PaintSurfaces(loader, gpu, renderer).build(map.paint, map.terrain, instances);
    RoadSurfaces(loader, gpu, renderer).build(map.roads, map.terrain, instances);
    if (overlays.unconformed()) {
        notes.push_back("ground materials: " + std::to_string(overlays.unconformed()) +
                        " triangles are too large to follow the terrain");
    }
    if (replaced) notes.push_back("ground materials: " + std::to_string(replaced) + " replaced polygons");
    notes.push_back("water: " + std::to_string(counts.liquid_meshes) + " of " + std::to_string(counts.liquids) +
                    " liquids; overlays: " + std::to_string(counts.details) + " detail polygons and " +
                    std::to_string(counts.decals) + " decals, " + std::to_string(counts.overlay_triangles) +
                    " triangles in " + std::to_string(counts.overlay_batches) + " batches");
    return counts;
}

} // namespace oe::viewer
