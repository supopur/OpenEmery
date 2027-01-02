#include "view_lights.hpp"

#include "oe/render/math.hpp"
#include "oe/render/texture_decode.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <vector>

namespace oe::viewer {
namespace {

// Hero maps that moving vehicles' emergency shadows may take (they are drawn every frame too).
constexpr std::uint32_t kMovingFromHeroes = 2;
// Linear radiance scale of linked mesh lenses in the enhanced look, matching kEmissivePeakRadiance
// in gpu_lights.cpp so default-intensity (1.0) LEDs pass the bloom threshold and tone-map as emitters.
constexpr float kMeshLightRadiance = 4.0f;

} // namespace

bool ViewLights::parse(const std::string& list, std::uint16_t& groups, bool& enhanced,
                       std::vector<std::string>& group_names) {
    using G = model::LightGroup;
    const auto bit = [](G g) { return static_cast<std::uint16_t>(1u << static_cast<unsigned>(g)); };
    const std::pair<const char*, std::uint16_t> names[] = {
        {"blue", bit(G::Blue)},
        {"head", bit(G::Head)},
        {"brake", bit(G::Brake)},
        {"special", bit(G::Special)},
        {"left", bit(G::BlinkerLeft)},
        {"right", bit(G::BlinkerRight)},
        {"hazard", static_cast<std::uint16_t>(bit(G::BlinkerLeft) | bit(G::BlinkerRight))},
        {"green", bit(G::TrafficGreen)},
        {"yellow", bit(G::TrafficYellow)},
        {"red", bit(G::TrafficRed)},
        {"search", kForcedSearch},
    };
    std::size_t at = 0;
    while (at <= list.size()) {
        const std::size_t comma = std::min(list.find(',', at), list.size());
        const std::string word = list.substr(at, comma - at);
        at = comma + 1;
        if (word.empty()) {
            continue;
        }
        if (word == "legacy" || word == "enhanced") {
            enhanced = word == "enhanced";
            continue;
        }
        if (word.starts_with("group:") && word.size() > 6) {
            group_names.push_back(word.substr(6));
            continue;
        }
        if (word.starts_with("stage") || word.starts_with("ta_")) {
            group_names.push_back(word);
            continue;
        }
        const auto* found =
            std::find_if(std::begin(names), std::end(names), [&](const auto& n) { return word == n.first; });
        if (found == std::end(names)) {
            return false;
        }
        groups |= found->second;
    }
    return true;
}

void ViewLights::begin(AssetLoader& loader, const render::Camera& camera, float aspect, std::uint32_t height,
                       double time, double frame_time, bool night) {
    loader_ = &loader;
    frustum_ = render::frustum_from(render::operator*(camera.projection(aspect), camera.view()));
    builder_.begin(library_, &frustum_, time, frame_time, night);
    builder_.set_flash_speed(flash_speed);
    builder_.set_view(camera.eye(), 0.5f * static_cast<float>(height) / std::tan(camera.lens_fov() / 2));
    builder_.set_beacons(beacons);
    builder_.set_original_vehicle_lights(original_vehicle_lights);
    builder_.set_windows_replaced(window_replaces_);
    builder_.set_shadow_casters(emergency_shadows);
    builder_.set_ray_lights(ray_lights, camera.pivot);
}

void ViewLights::add(const Prototype& prototype, const Mat4& world, render::LightSwitches switches,
                     bool fixed, bool has_switches, std::optional<MeshInstances> meshes) {
    const render::LightObjectGpu* object = nullptr;
    auto it = sets_.find(&prototype);
    if (it == sets_.end()) {
        it = sets_.emplace(&prototype, bake(prototype)).first;
    }
    if (it->second) {
        // Static fixtures (including runway lamps and open-house floors) can
        // use Head instead of Standard. A script's explicit switches win.
        if (fixed && !has_switches && builder_.frame().night) {
            switches.groups |= 1u << static_cast<unsigned>(model::LightGroup::Head);
        }
        switches.groups |= forced_groups;
        if (!forced_names.empty()) {
            names_.assign(switches.on_groups.begin(), switches.on_groups.end());
            names_.insert(names_.end(), forced_names.begin(), forced_names.end());
            switches.on_groups = names_;
        }
        object = builder_.add(*it->second, world, switches,
                              fixed && enhanced && lamp_frame_ && lamp_frame_->strength > 0);
    }
    if (!meshes || !prototype.light_setup || prototype.light_setup->surfaces.empty())
        return;
    const auto found = links_.find(&prototype);
    if (found == links_.end())
        return;
    for (const auto& link : found->second) {
        float level = 0;
        if (object) {
            for (const auto record : link.records) {
                level = std::max(level, render::linked_light_level(builder_.frame(), *object, record));
            }
        }
        if (!meshes->slots.empty() && link.part >= meshes->slots.size())
            continue;
        const auto id = meshes->slots.empty() ? meshes->first + link.part : meshes->slots[link.part];
        const float scale = enhanced ? kMeshLightRadiance : 1.0f;
        meshes->instances.set_mesh_light(id, level > 0, level * link.intensity * scale);
    }
}

const render::LampFrame* ViewLights::lamps(AssetLoader& loader, const MapStream& stream,
                                           render::InstanceSet& instances, bool night, double dt, bool all,
                                           std::span<const std::uint32_t> hidden) {
    lamp_frame_ = nullptr;
    if (!enhanced || no_lamps || !stream.done()) {
        return nullptr;
    }
    loader_ = &loader;
    const bool fresh = lamp_stream_ != &stream || window_reach_new_;
    // A streamed map brings more lamps as the camera flies: now and then they join.
    constexpr double kLampsJoin = 2;
    lamp_age_ += dt;
    const bool grown = lamp_objects_ != stream.lit_objects().size() && lamp_age_ >= kLampsJoin;
    if (fresh || grown || window_baked_ != window_serial_ || !std::ranges::equal(lamp_hidden_, hidden)) {
        if (!stream.complete()) {
            lamp_extent_ = stream.extent();
        }
        if (grown) {
            lamp_map_.refresh();
        }
        lamp_objects_ = stream.lit_objects().size();
        lamp_age_ = 0;
        lamp_stream_ = &stream;
        lamp_hidden_.assign(hidden.begin(), hidden.end());
        std::vector<render::SurfaceLightGpu> found;
        for (const auto& object : stream.lit_objects()) {
            if (!object.mover) {
                collect_lamps(object.prototype, object.world, found);
            }
        }
        for (const auto& object : stream.placed_objects()) {
            if (!object.mover &&
                !(object.map_id != 0 && std::binary_search(hidden.begin(), hidden.end(), object.map_id))) {
                collect_lamps(object.prototype, object.world, found);
            }
        }
        bake_lamps(found, instances, fresh);
    }
    lamp_frame_ = lamp_map_.lamps().empty() ? nullptr : lamp_map_.prepare(instances, night, dt, all);
    return lamp_frame_;
}

const render::LampFrame* ViewLights::lamps(AssetLoader& loader, std::span<const MapStream::LitObject> objects,
                                           const void* source, std::uint64_t revision,
                                           render::InstanceSet& instances, bool night, double dt, bool all) {
    lamp_frame_ = nullptr;
    if (!enhanced || no_lamps) {
        return nullptr;
    }
    loader_ = &loader;
    const bool fresh = lamp_stream_ != source || window_reach_new_;
    if (fresh || lamp_revision_ != revision || window_baked_ != window_serial_) {
        lamp_stream_ = source;
        lamp_revision_ = revision;
        std::vector<render::SurfaceLightGpu> found;
        for (const MapStream::LitObject& object : objects) {
            collect_lamps(object.prototype, object.world, found);
        }
        bake_lamps(found, instances, fresh);
    }
    lamp_frame_ = lamp_map_.lamps().empty() ? nullptr : lamp_map_.prepare(instances, night, dt, all);
    return lamp_frame_;
}

void ViewLights::collect_lamps(const Prototype* prototype, const Mat4& world,
                               std::vector<render::SurfaceLightGpu>& out) {
    if (!prototype || prototype->lights.empty()) {
        return;
    }
    auto known = sets_.find(prototype);
    if (known == sets_.end()) {
        known = sets_.emplace(prototype, bake(*prototype)).first;
    }
    if (known->second) {
        library_.night_lamps(*known->second, world, out, !window_replaces_);
    }
}

void ViewLights::bake_lamps(const std::vector<render::SurfaceLightGpu>& found, render::InstanceSet& instances,
                            bool fresh) {
    window_baked_ = window_serial_;
    window_reach_new_ = false;
    std::vector<render::LampGpu> lamps;
    lamps.reserve(found.size() + window_lamps_.size());
    for (const render::SurfaceLightGpu& l : found) {
        lamps.push_back({{l.position[0], l.position[1], l.position[2]},
                         l.range,
                         {l.color[0], l.color[1], l.color[2]},
                         0});
    }
    lamps.insert(lamps.end(), window_lamps_.begin(), window_lamps_.end());
    if (fresh) { // the map covers what the lamps reach, not the far scenery
        const Aabb scene = instances.bounds();
        Aabb reach{{1e30f, 1e30f, scene.min.z}, {-1e30f, -1e30f, scene.max.z}};
        for (const render::LampGpu& l : lamps) {
            reach.min.x = std::min(reach.min.x, l.position[0] - l.range);
            reach.min.y = std::min(reach.min.y, l.position[1] - l.range);
            reach.max.x = std::max(reach.max.x, l.position[0] + l.range);
            reach.max.y = std::max(reach.max.y, l.position[1] + l.range);
        }
        if (window_reach_.min.x < window_reach_.max.x) { // where lit windows may stand, lit now or not
            reach.min.x = std::min(reach.min.x, window_reach_.min.x);
            reach.min.y = std::min(reach.min.y, window_reach_.min.y);
            reach.max.x = std::max(reach.max.x, window_reach_.max.x);
            reach.max.y = std::max(reach.max.y, window_reach_.max.y);
        }
        if (lamp_extent_.min.x < lamp_extent_.max.x) {
            reach.min = {std::min(reach.min.x, lamp_extent_.min.x), std::min(reach.min.y, lamp_extent_.min.y),
                         std::min(reach.min.z, lamp_extent_.min.z)};
            reach.max = {std::max(reach.max.x, lamp_extent_.max.x), std::max(reach.max.y, lamp_extent_.max.y),
                         std::max(reach.max.z, lamp_extent_.max.z)};
        }
        lamp_map_.reset(reach); // empty without lamps
    }
    lamp_map_.set_lamps(std::move(lamps));
}

void ViewLights::set_window_lamps(std::span<const render::LampGpu> ground_lamps, const Aabb& reach,
                                  std::uint64_t revision, bool replace_legacy) {
    if (revision != window_revision_ || replace_legacy != window_replaces_) {
        window_lamps_.assign(ground_lamps.begin(), ground_lamps.end());
        window_revision_ = revision;
        window_replaces_ = replace_legacy;
        ++window_serial_;
    }
    if (!(reach == window_reach_)) {
        window_reach_ = reach;
        window_reach_new_ = reach.min.x < reach.max.x; // the map made before did not cover it
    }
}

void ViewLights::end() {
    builder_.end(parts, enhanced, original_headlights);
}

const render::LightFrame* ViewLights::frame() const {
    return builder_.frame().empty() ? nullptr : &builder_.frame();
}

const render::EmergencyShadowFrame* ViewLights::vehicle_shadows(render::InstanceSet& instances, Vec3 focus,
                                                                bool all) {
    if (!enhanced || !shadows) {
        return nullptr;
    }
    // Moving vehicles use the maps the hero lights leave, and may take two from the lamps.
    const std::uint32_t taken = std::min(heroes_.frame().count, render::kEmergencyMoving);
    emergency_.moving_limit = std::max(render::kEmergencyMoving - taken, kMovingFromHeroes);
    return &emergency_.prepare(instances, builder_, focus, builder_.time(), all);
}

std::optional<std::uint32_t> ViewLights::bake(const Prototype& prototype) {
    if (prototype.lights.empty() && !prototype.light_setup) {
        return std::nullopt;
    }
    // The model's box tells which way each lamp faces.
    Aabb bounds{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
    for (const PrototypePart& part : prototype.parts) {
        const Aabb& b = part.model->render.bounds;
        for (int corner = 0; corner < 8; ++corner) {
            const Vec3 p = render::transform_point(part.transform, {corner & 1 ? b.max.x : b.min.x,
                                                                    corner & 2 ? b.max.y : b.min.y,
                                                                    corner & 4 ? b.max.z : b.min.z});
            bounds.min = {std::min(bounds.min.x, p.x), std::min(bounds.min.y, p.y),
                          std::min(bounds.min.z, p.z)};
            bounds.max = {std::max(bounds.max.x, p.x), std::max(bounds.max.y, p.y),
                          std::max(bounds.max.z, p.z)};
        }
    }
    std::vector<render::PlacedLights> placed;
    for (const PrototypeLights& l : prototype.lights) {
        placed.push_back({&l.lights, l.transform, l.attachment, l.default_enabled});
    }
    render::LightFixture fixture;
    fixture.scenery = !prototype.movable && !prototype.vehicle && !prototype.native;
    fixture.peak = prototype.light_peak;
    const auto set = library_.add(
        placed, bounds,
        [this](render::LightTextureKind kind, const std::string& name) { return image(kind, name); },
        prototype.light_setup.get(), fixture);
    if (prototype.light_setup && !prototype.light_setup->surfaces.empty()) {
        auto& links = links_[&prototype];
        for (std::uint32_t i = 0; i < prototype.parts.size(); ++i) {
            const auto* surface = assets::mesh_light(prototype.parts[i], *prototype.light_setup);
            if (!surface)
                continue;
            auto& link = links.emplace_back(MeshLink{i, surface->intensity, {}});
            if (set) {
                for (const auto& [id, record] : library_.set(*set).linked_records) {
                    if (surface->light == id)
                        link.records.push_back(record);
                }
            }
        }
    }
    return set;
}

const render::HeroFrame* ViewLights::heroes(render::InstanceSet& instances,
                                            std::span<const render::Searchlight> searchlights, Vec3 focus,
                                            double dt, bool all) {
    if (!enhanced) {
        return nullptr;
    }
    const std::span<const render::LampGpu> lamps =
        lamp_frame_ ? std::span(lamp_map_.lamps()) : std::span<const render::LampGpu>{};
    const float strength = lamp_frame_ ? lamp_frame_->strength : 0.0f;
    heroes_.limit =
        std::min(hero_limit, render::kMaxHeroLights - std::min(emergency_.moving(), kMovingFromHeroes));
    const auto start = std::chrono::steady_clock::now();
    const render::HeroFrame& heroes =
        heroes_.prepare(instances, searchlights, lamps, strength, focus, dt, all, shadows);
    hero_cpu_ms_ =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    return &heroes;
}

const model::Image* ViewLights::image(render::LightTextureKind kind, const std::string& name) {
    const char* folder = kind == render::LightTextureKind::Corona     ? "mod:Textures/Coronas/"
                         : kind == render::LightTextureKind::Lightmap ? "mod:Textures/Lightmaps/"
                                                                      : "mod:Textures/";
    std::string file = folder + name;
    // As the original: another image format of the same name if this one is not there.
    if (!loader_->vfs().exists(file)) {
        const std::string stem = file.substr(0, file.find_last_of('.'));
        for (const char* extension : {".dds", ".tga", ".png"}) {
            if (loader_->vfs().exists(stem + extension)) {
                file = stem + extension;
                break;
            }
        }
    }
    const auto texture = loader_->texture(file);
    if (!texture || !texture->ok()) {
        return nullptr;
    }
    decoded_ = texture->picture();
    return decoded_.valid() ? &decoded_ : nullptr;
}

} // namespace oe::viewer
