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

bool NightWindows::begin(const MapStream& stream) {
    constexpr std::size_t kWorthABatch = 32;
    if (!batches_.empty() && stream.static_count() - seen_ + missed_.size() < kWorthABatch) {
        return false;
    }
    std::vector<std::size_t> look = std::move(missed_);
    missed_.clear();
    for (; seen_ < stream.static_count(); ++seen_) {
        look.push_back(seen_);
    }
    search_ = std::make_shared<Search>();
    for (const std::size_t index : look) {
        MapStream::StaticObject o = stream.static_object(index);
        if (!o.prototype) {
            missed_.push_back(index);
        } else if (!o.open_house && o.prototype->house && !o.prototype->parts.empty()) {
            // Only closed houses get painted-window glow (not trees, street props, or open houses with
            // interiors).
            search_->objects.push_back(std::move(o));
        }
    }
    std::unordered_set<const Prototype*> seen;
    for (const MapStream::StaticObject& o : search_->objects) {
        if (seen.insert(o.prototype.get()).second) {
            search_->todo.push_back(o.prototype.get());
        }
    }
    stats_.prototypes += search_->todo.size();
    return batches_.empty() || !search_->objects.empty();
}

void NightWindows::Search::run() {
    const auto start = std::chrono::steady_clock::now();
    assets::OpeningFinder finder; // knows textures by address: only for as long as `objects` holds them
    std::vector<assets::OpeningPart> parts;
    for (const Prototype* prototype : todo) {
        parts.clear();
        for (const PrototypePart& part : prototype->parts) {
            if (part.door != 0 || part.ceiling || part.wheel || (part.child >= 0 && !part.child_instantiated)) {
                continue;
            }
            parts.push_back({part.model.get(), part.transform});
        }
        assets::ObjectOpenings openings = assets::find_object_openings(finder, parts, kMaxWindowsPerPrototype);
        if (openings.ready && !openings.list.empty()) {
            Found& f = found[prototype];
            f.list = std::move(openings.list);
            f.lo = openings.lo;
        }
        ++looked;
    }
    ms = ms_since(start);
    done.store(true, std::memory_order_release);
}

void NightWindows::build(AssetLoader& loader, drivers::Renderer& renderer, Scene& scene,
                         const std::string& map_name) {
    const auto start = std::chrono::steady_clock::now();
    Batch& batch = *batches_.emplace_back(std::make_unique<Batch>());
    render::NightWindowSet& set = batch.set;
    set.reset(map_name, scene.day_cycle);
    std::vector<render::WindowRect> rects;
    for (const MapStream::StaticObject& object : search_->objects) {
        const auto it = search_->found.find(object.prototype.get());
        if (it == search_->found.end()) {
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
        if (set.add_building(object.id, rects) > 0) {
            ++stats_.buildings;
        }
    }
    set.build();
    set.set_dark_buildings(dark_);
    stats_.windows += set.window_count();
    stats_.doors += set.door_count();
    stats_.cells += set.cells().size();

    // One dynamic overlay mesh per cell: four vertices a window, the colour and the light in the
    // vertex colour, which update() rewrites when a window's light changes.
    render::Material material;
    material.alpha = render::AlphaMode::Blend;
    material.unlit = true;
    material.color = {kGlowScale, kGlowScale, kGlowScale, 1};
    material.layer = kOverlayLayer;
    if (batches_.size() == 1) {
        const model::Image glow{kGlowSize, kGlowSize, render::window_glow_image(kGlowSize)};
        if (auto texture = renderer.create_texture(glow, true)) {
            glow_ = *texture;
        } else {
            loader.warn("night windows: glow texture: " + texture.error().message);
        }
    }
    material.texture = glow_;
    batch.draws.assign(set.cells().size(), {});
    for (std::size_t i = 0; i < set.cells().size(); ++i) {
        const render::NightWindowSet::Cell& cell = set.cells()[i];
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
        CellDraw& d = batch.draws[i];
        d.mesh = *handle;
        d.instance = scene.instances.add(*handle, Mat4{}, cell.bounds, 0, render::Mobility::Static, false);
        d.ok = true;
        scene.instances.set_visible(d.instance, false); // shown while any window is lit
    }
    set.mark_taken();
    stats_.find_ms += search_->ms + ms_since(start);
    stats_.prototypes_done += search_->todo.size();
    stats_.ready = true;
    state_ = State::Waiting;
    // Letting go of the houses' models may free a lot: not on this thread.
    loader.run([last = std::move(search_)] {});
    search_.reset();
}

void NightWindows::update(AssetLoader& loader, drivers::Renderer& renderer, Scene& scene, const MapStream& stream,
                          const std::string& map_name, const render::NightWindowSettings& settings,
                          const std::unordered_set<std::uint32_t>* burnt, ViewLights* lights, bool at_once) {
    // Windows are part of the better look, and need a time of day to follow.
    const bool wanted = settings.on && lights != nullptr && scene.daylight_enabled && scene.time_gradient;
    constexpr std::uint32_t kLookAgain = 120; // frames
    if (state_ == State::Waiting && wanted && stream.done()) {
        if (batches_.empty()) {
            begin(stream);
            state_ = State::Finding;
            if (at_once) {
                search_->run();
            } else {
                loader.run([search = search_] { search->run(); });
            }
        } else if (stream.static_count() != seen_ && ++wait_ >= kLookAgain) {
            wait_ = 0;
            if (begin(stream)) {
                state_ = State::Finding;
                loader.run([search = search_] { search->run(); });
            }
        }
    }
    if (state_ == State::Finding && search_->done.load(std::memory_order_acquire)) {
        build(loader, renderer, scene, map_name);
    }
    if (batches_.empty()) {
        return;
    }
    if (burnt && !std::ranges::equal(*burnt, burnt_seen_)) {
        burnt_seen_.assign(burnt->begin(), burnt->end());
        dark_ = burnt_seen_;
        std::sort(dark_.begin(), dark_.end());
        for (const auto& batch : batches_) {
            batch->set.set_dark_buildings(dark_);
        }
    }
    render::NightWindowSettings s = settings;
    s.on = wanted;
    stats_.lit = 0;
    std::uint64_t revision = 0;
    for (const auto& batch : batches_) {
        render::NightWindowSet& set = batch->set;
        if (set.update(scene.day_seconds, s)) {
            for (std::size_t i = 0; i < batch->draws.size() && i < set.cells().size(); ++i) {
                if (batch->draws[i].ok && set.cells()[i].changed) {
                    renderer.update_vertices(batch->draws[i].mesh, set.cells()[i].vertices);
                }
            }
            set.mark_taken();
        }
        if (const bool lit = set.lit(); lit != batch->shown) {
            batch->shown = lit;
            for (const CellDraw& d : batch->draws) {
                if (d.ok) {
                    scene.instances.set_visible(d.instance, lit);
                }
            }
        }
        stats_.lit += set.lit_count();
        revision += set.ground_revision();
    }
    const render::NightWindowSet& first = batches_.front()->set;
    if (batches_.size() > 1 && revision != ground_revision_) {
        ground_.clear();
        for (const auto& batch : batches_) {
            ground_.insert(ground_.end(), batch->set.ground_lamps().begin(), batch->set.ground_lamps().end());
        }
        ground_revision_ = revision;
    }
    const std::vector<render::LampGpu>& ground = batches_.size() > 1 ? ground_ : first.ground_lamps();
    if (lights) { // a no-op until something changed
        // On a streamed map the lamp map covers all of it, so later houses need no larger one.
        lights->set_window_lamps(ground, first.ground_reach(), revision, wanted);
    }
    stats_.ground_lamps = ground.size();
}

} // namespace oe::viewer
