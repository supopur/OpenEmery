#include "night_windows.hpp"

#include "oe/render/math.hpp"

#include <algorithm>
#include <chrono>

namespace oe::viewer {
namespace {

// The glow quads are an overlay (blended over the facade, unlit) whose colour is scaled up so that a
// bright window passes 1 and bleeds into the bloom: the vertices carry half of the window's colour
// times the brightness setting (night_windows.cpp in render), the material twice again.
constexpr float kGlowScale = 3.6f;
constexpr std::uint32_t kGlowSize = 32;
constexpr std::uint8_t kOverlayLayer = 7; // over the decals and detail polygons
constexpr std::size_t kMaxWindowsPerPrototype = 1024;

double ms_since(std::chrono::steady_clock::time_point t) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
}

} // namespace

void NightWindows::begin(const MapStream& stream) {
    objects_ = stream.static_objects();
    // Only closed houses get painted-window glow (not trees, street props, or open houses with interiors).
    std::erase_if(objects_, [](const MapStream::StaticObject& o) {
        return o.open_house || !o.prototype || !o.prototype->house || o.prototype->parts.empty();
    });
    todo_.clear();
    next_ = 0;
    found_.clear();
    std::unordered_set<const Prototype*> seen;
    for (const MapStream::StaticObject& o : objects_) {
        if (seen.insert(o.prototype).second) {
            todo_.push_back(o.prototype);
        }
    }
    stats_ = {};
    stats_.prototypes = todo_.size();
    state_ = State::Finding;
}

bool NightWindows::find(double budget_ms) {
    const auto start = std::chrono::steady_clock::now();
    std::vector<assets::OpeningPart> parts;
    while (next_ < todo_.size()) {
        const Prototype* prototype = todo_[next_++];
        parts.clear();
        for (const PrototypePart& part : prototype->parts) {
            if (part.door != 0 || part.ceiling || part.wheel || (part.child >= 0 && !part.child_instantiated)) {
                continue;
            }
            parts.push_back({part.model.get(), part.transform});
        }
        assets::ObjectOpenings openings = assets::find_object_openings(finder_, parts, kMaxWindowsPerPrototype);
        if (openings.ready && !openings.list.empty()) {
            Found& f = found_[prototype];
            f.list = std::move(openings.list);
            f.lo = openings.lo;
        }
        ++stats_.prototypes_done;
        if (budget_ms > 0 && ms_since(start) > budget_ms) {
            break;
        }
    }
    stats_.find_ms += ms_since(start);
    return next_ >= todo_.size();
}

void NightWindows::build(AssetLoader& loader, drivers::Renderer& renderer, Scene& scene,
                         const std::string& map_name) {
    const auto start = std::chrono::steady_clock::now();
    set_.reset(map_name, scene.day_cycle);
    std::vector<render::WindowRect> rects;
    for (const MapStream::StaticObject& object : objects_) {
        const auto it = found_.find(object.prototype);
        if (it == found_.end()) {
            continue;
        }
        const Found& f = it->second;
        rects.clear();
        for (const assets::Opening& o : f.list) {
            render::WindowRect r;
            r.center = render::transform_point(object.world, o.center);
            Vec3 n = render::transform_direction(object.world, o.normal);
            n = render::normalize(Vec3{n.x, n.y, 0});
            r.normal = n;
            r.half_width = 0.5f * o.width;
            r.half_height = 0.5f * o.height;
            r.above_base = o.center.z - f.lo.z;
            rects.push_back(r);
        }
        if (set_.add_building(object.id, rects) > 0) {
            ++stats_.buildings;
        }
    }
    set_.build();
    stats_.windows = set_.window_count();
    stats_.doors = set_.door_count();
    stats_.cells = set_.cells().size();

    // One dynamic overlay mesh per cell: four vertices a window, the colour and the light in the
    // vertex colour, which update() rewrites when a window's light changes.
    render::Material material;
    material.alpha = render::AlphaMode::Blend;
    material.unlit = true;
    material.color = {kGlowScale, kGlowScale, kGlowScale, 1};
    material.layer = kOverlayLayer;
    const model::Image glow{kGlowSize, kGlowSize, render::window_glow_image(kGlowSize)};
    if (auto texture = renderer.create_texture(glow, true)) {
        material.texture = *texture;
    } else {
        loader.warn("night windows: glow texture: " + texture.error().message);
    }
    draws_.assign(set_.cells().size(), {});
    for (std::size_t i = 0; i < set_.cells().size(); ++i) {
        const render::NightWindowSet::Cell& cell = set_.cells()[i];
        render::RenderMesh mesh;
        mesh.vertices = cell.vertices;
        mesh.indices = cell.indices;
        mesh.submeshes.push_back({0, static_cast<std::uint32_t>(cell.indices.size()), 0});
        mesh.materials.push_back(material);
        mesh.bounds = cell.bounds;
        auto handle = renderer.create_mesh(mesh, true);
        if (!handle) {
            loader.warn("night windows: " + handle.error().message);
            continue;
        }
        CellDraw& d = draws_[i];
        d.mesh = *handle;
        d.instance = scene.instances.add(*handle, Mat4{}, cell.bounds, 0, render::Mobility::Static, false);
        d.ok = true;
        scene.instances.set_visible(d.instance, false); // shown while any window is lit
    }
    set_.mark_taken();
    stats_.find_ms += ms_since(start);
    stats_.ready = true;
    state_ = State::Ready;
    objects_.clear();
    objects_.shrink_to_fit();
    found_.clear();
}

void NightWindows::update(AssetLoader& loader, drivers::Renderer& renderer, Scene& scene, const MapStream& stream,
                          const std::string& map_name, const render::NightWindowSettings& settings,
                          const std::unordered_set<std::uint32_t>* burnt, ViewLights* lights, double budget_ms) {
    // Windows are part of the better look, and need a time of day to follow.
    const bool wanted = settings.on && lights != nullptr && scene.daylight_enabled && scene.time_gradient;
    if (state_ == State::Waiting) {
        if (!wanted || !stream.done()) {
            return;
        }
        begin(stream);
    }
    if (state_ == State::Finding) {
        if (!wanted) {
            return; // paused until it is wanted again
        }
        if (!find(budget_ms)) {
            return;
        }
        build(loader, renderer, scene, map_name);
    }
    if (burnt && !std::ranges::equal(*burnt, burnt_seen_)) {
        burnt_seen_.assign(burnt->begin(), burnt->end());
        auto ids = burnt_seen_;
        std::sort(ids.begin(), ids.end());
        set_.set_dark_buildings(std::move(ids));
    }
    render::NightWindowSettings s = settings;
    s.on = wanted;
    if (set_.update(scene.day_seconds, s)) {
        for (std::size_t i = 0; i < draws_.size() && i < set_.cells().size(); ++i) {
            if (draws_[i].ok && set_.cells()[i].changed) {
                renderer.update_vertices(draws_[i].mesh, set_.cells()[i].vertices);
            }
        }
        set_.mark_taken();
    }
    const bool lit = set_.lit();
    if (lit != shown_) {
        shown_ = lit;
        for (const CellDraw& d : draws_) {
            if (d.ok) {
                scene.instances.set_visible(d.instance, lit);
            }
        }
    }
    if (lights) { // a no-op until something changed
        lights->set_window_lamps(set_.ground_lamps(), set_.ground_reach(), set_.ground_revision(), wanted);
    }
    stats_.lit = set_.lit_count();
    stats_.ground_lamps = set_.ground_lamps().size();
}

} // namespace oe::viewer
