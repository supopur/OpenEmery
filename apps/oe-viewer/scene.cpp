#include "scene.hpp"
#include "oe/sim/snapshot.hpp"
#include "oe/sim/world.hpp"
#include "pick_shapes.hpp"
#include "flat_map.hpp"

#include "map_surfaces.hpp"

#include "oe/codec/native/prototype.hpp"
#include "oe/core/parallel.hpp"
#include "oe/codec/native/baked.hpp"
#include "oe/codec/legacy/e4m.hpp"
#include "oe/render/floor_tiles.hpp"
#include "oe/render/daylight.hpp"
#include "oe/render/script_camera.hpp"
#include "oe/render/math.hpp"
#include "oe/render/terrain.hpp"
#include "oe/render/terrain_lod.hpp"
#include "oe/render/water_mask.hpp"
#include "oe/render/texture_decode.hpp"
#include "oe/vfs/path.hpp"

#include <algorithm>
#include <string_view>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <unordered_set>

namespace oe::viewer {
namespace {

// Footprint (units squared) of a static part that counts as a building or other big scenery for
// the snow overlay: 250 x 250 units, 4 x 4 m.
constexpr float kSnowFootprint = 250.0f * 250.0f;

using render::operator*;
using render::operator+;
using render::operator-;

// ASCII case ignored, without a copy: asked every frame for every animated part.
bool same_name(std::string_view a, std::string_view b) {
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    return std::equal(a.begin(), a.end(), b.begin(), b.end(),
                      [&lower](char x, char y) { return lower(x) == lower(y); });
}

constexpr float kDegrees = std::numbers::pi_v<float> / 180.0f;
constexpr Aabb kEmpty{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};

Aabb transform_bounds(const Aabb& b, const Mat4& m) {
    Aabb out = kEmpty;
    for (int i = 0; i < 8; ++i) {
        const Vec3 c{i & 1 ? b.max.x : b.min.x, i & 2 ? b.max.y : b.min.y, i & 4 ? b.max.z : b.min.z};
        const Vec3 p = render::transform_point(m, c);
        out.min = {std::min(out.min.x, p.x), std::min(out.min.y, p.y), std::min(out.min.z, p.z)};
        out.max = {std::max(out.max.x, p.x), std::max(out.max.y, p.y), std::max(out.max.z, p.z)};
    }
    return out;
}

Aabb merge(const Aabb& a, const Aabb& b) {
    return {{std::min(a.min.x, b.min.x), std::min(a.min.y, b.min.y), std::min(a.min.z, b.min.z)},
            {std::max(a.max.x, b.max.x), std::max(a.max.y, b.max.y), std::max(a.max.z, b.max.z)}};
}

// Preview floors sit under the tyres. A helper child can be metres below
// the body (e.g. the hidden warning signs on FUBMP's MTW).
Aabb preview_bounds(GpuAssets& gpu, const Prototype& prototype) {
    Aabb bounds = kEmpty;
    float tyres = kEmpty.min.z;
    for (const auto& part : prototype.parts) {
        const GpuModel& g = gpu.model(*part.model);
        const auto box = transform_bounds(g.bounds, part.transform * g.local);
        bounds = merge(bounds, box);
        if (part.wheel && part.initially_visible() && (part.burn_states & 1))
            tyres = std::min(tyres, box.min.z);
    }
    if (tyres < bounds.max.z) bounds.min.z = tyres;
    return bounds;
}

// Largest difference between the corners of two boxes.
float box_distance(const Aabb& a, const Aabb& b) {
    return std::max({std::abs(a.min.x - b.min.x), std::abs(a.min.y - b.min.y), std::abs(a.min.z - b.min.z),
                     std::abs(a.max.x - b.max.x), std::abs(a.max.y - b.max.y), std::abs(a.max.z - b.max.z)});
}

Mat3 transposed(const Mat3& m) {
    Mat3 t;
    for (std::size_t i = 0; i < 3; ++i) {
        for (std::size_t j = 0; j < 3; ++j) {
            t.m[i][j] = m.m[j][i];
        }
    }
    return t;
}

bool is_bind_clip(const std::string& name) {
    return name == "BindPose" || name == "BoneReference";
}

// The camera looks at `bounds` from the front left and above.
void frame_bounds(Scene& scene, const Aabb& b) {
    const float radius = std::max(1.0f, render::length(b.max - b.min) * 0.5f);
    scene.camera.look_along(35 * kDegrees, 20 * kDegrees);
    scene.camera.frame_sphere((b.min + b.max) * 0.5f, radius);
    scene.zoom_min = radius * 0.05f;
    scene.zoom_max = radius * 50;
}

std::vector<render::RayMaterialSource> ray_materials(const CpuModel& model) {
    std::vector<render::RayMaterialSource> materials;
    materials.reserve(model.textures.size());
    for (const auto& t : model.textures) {
        render::RayMaterialSource source;
        if (!t) {
            source.average = Vec3{1, 1, 1}; // the material's colour alone
        } else {
            source.texture = t->pixels ? t->pixels->small().get() : nullptr; // enough for a ray, always there
            source.image = t->image ? &*t->image : nullptr;
        }
        materials.push_back(source);
    }
    return materials;
}

// A floor tile as the tracer keeps it: a small copy, since the map's texture does not stay.
std::shared_ptr<const model::Image> ray_tile(const model::Texture& tile) {
    constexpr std::uint32_t kSide = 64;
    auto image = std::make_shared<model::Image>();
    image->width = image->height = kSide;
    image->rgba.assign(std::size_t{kSide} * kSide * 4, 255);
    for (std::uint32_t y = 0; y < kSide; ++y) {
        for (std::uint32_t x = 0; x < kSide; ++x) {
            const auto colour = render::ray_texel(tile, {(static_cast<float>(x) + 0.5f) / kSide,
                                                         (static_cast<float>(y) + 0.5f) / kSide});
            if (!colour) return nullptr;
            const float linear[3] = {colour->x, colour->y, colour->z};
            for (std::size_t c = 0; c < 3; ++c) {
                image->rgba[(std::size_t{y} * kSide + x) * 4 + c] =
                    static_cast<std::uint8_t>(std::sqrt(std::clamp(linear[c], 0.0f, 1.0f)) * 255 + 0.5f);
            }
        }
    }
    return image;
}

// A ground under the models, to catch their shadows.
void add_ground(drivers::Renderer& renderer, Scene& scene, const Aabb& bounds) {
    const float r = std::max(render::length(bounds.max - bounds.min), 1.0f) * 3;
    const Vec3 c = (bounds.min + bounds.max) * 0.5f;
    const float z = bounds.min.z;
    render::RenderMesh ground;
    const Vec3 corners[4] = {
        {c.x - r, c.y - r, z}, {c.x + r, c.y - r, z}, {c.x + r, c.y + r, z}, {c.x - r, c.y + r, z}};
    for (const Vec3& p : corners) {
        ground.vertices.push_back({p, {0, 0, 1}, {0, 0}, 0xff8c9496});
    }
    ground.indices = {0, 1, 2, 0, 2, 3};
    ground.submeshes.push_back({0, 6, 0});
    ground.materials.emplace_back();
    ground.bounds = {{c.x - r, c.y - r, z}, {c.x + r, c.y + r, z}};
    if (auto mesh = renderer.create_mesh(ground)) {
        scene.instances.add(*mesh, Mat4{}, ground.bounds);
        scene.preview_floor = true;
        render::RayMaterialSource colour;
        colour.average = Vec3{0.26f, 0.28f, 0.29f};
        scene.ray_models.set(*mesh, render::make_ray_model(
                                        std::make_shared<render::RenderMesh>(std::move(ground)), {colour}));
    }
    scene.shadow_bounds = {{c.x - r, c.y - r, z - 10}, {c.x + r, c.y + r, bounds.max.z + r}};
}

// The time gradient a view is lit by (render/daylight.hpp).
void load_daylight(AssetLoader& loader, const std::string& name, Scene& scene) {
    const auto texture = loader.texture("mod:" + name);
    if (!texture || !texture->ok()) {
        loader.warn("time gradient not found: " + name);
        return;
    }
    scene.time_gradient = texture->picture();
    scene.day_cycle = render::day_cycle(*scene.time_gradient);
    scene.sun_cycle = render::sun_cycle(*scene.time_gradient);
}

// Model and lineup views with --time-of-day: the base game's common gradient.
void view_daylight(AssetLoader& loader, const ViewOptions& view, Scene& scene) {
    if (view.daylight && view.time_of_day) {
        load_daylight(loader, "Textures/Timegradients/timegradient_satur.tga", scene);
        scene.day_seconds = *view.time_of_day;
    }
}

} // namespace

void Scene::ray_register(std::uint32_t mesh, const std::shared_ptr<const CpuModel>& model) {
    if (!ray_models.find(mesh)) {
        const std::shared_ptr<const render::RenderMesh> geometry(model, &model->render);
        ray_models.set(mesh, render::make_ray_model(geometry, ray_materials(*model), model));
    }
}

void Scene::ray_register(std::uint32_t mesh, render::RenderMesh&& posed, const CpuModel& model) {
    // The textures stay with the copy of their owners, whatever happens to the model.
    auto textures = std::make_shared<std::vector<std::shared_ptr<const CpuTexture>>>(model.textures);
    ray_models.set(mesh, render::make_ray_model(std::make_shared<render::RenderMesh>(std::move(posed)),
                                                ray_materials(model), std::move(textures)));
}

std::vector<bool> children_left_off(const Prototype& p, model::MapObjectKind kind,
                                    const std::vector<std::uint32_t>& children) {
    std::vector<bool> off;
    if (p.vehicle) {
        return off; // all there (docs/formats/e4m.md "Object children")
    }
    for (std::size_t i = 0; i < p.parts.size(); ++i) {
        const PrototypePart& part = p.parts[i];
        if (part.child >= 0 && !model::child_on_at_start(kind, children, static_cast<std::uint32_t>(part.child),
                                                         part.child_instantiated, p.squad_member)) {
            off.resize(p.parts.size(), false);
            off[i] = true;
        }
    }
    return off;
}

bool Scene::ladder_part(std::string_view name) {
    return name == "base" || name == "basket" || name == "cannon" ||
           (name.size() == 2 && name[0] == 'l' && name[1] >= '1' && name[1] <= '4');
}

// In the vehicle's space, from rest: slides and tilts the sections, lifts the basket (which stays
// level) and turns everything about the base.
Mat4 Scene::ladder_transform(const sim::LadderPose& pose, std::string_view name) {
    const Mat4 turn = render::translation(pose.axis) * render::affine(sim::rotation_z(pose.turn), {}) *
                      render::translation(pose.axis * -1.0f);
    if (name == "basket" || name == "cannon") {
        return turn * render::translation(pose.lift);
    }
    if (name == "base") {
        return turn;
    }
    // Four sections: the first stays, the last goes all the way out.
    const float out = pose.extension * static_cast<float>(name[1] - '1') / 3.0f;
    const float c = std::cos(pose.elevation), s = std::sin(pose.elevation);
    Mat3 tilt;
    tilt.m[0][0] = c;
    tilt.m[0][2] = -s;
    tilt.m[2][0] = s;
    tilt.m[2][2] = c;
    return turn * render::affine(tilt, pose.shoulder) *
           render::translation(Vec3{out, 0, 0} - pose.shoulder);
}

Mat4 Scene::crane_transform(const sim::CranePose& pose, const Part& part) {
    const Vec3 origin = render::transform_point(part.offset, {0, 0, 0});
    float length = 0;
    if (part.model) { // from the origin to the outer end, along the boom
        const Aabb box = transform_bounds(part.model->render.bounds, part.offset);
        const bool back = pose.rig.hook.x < pose.rig.foot.x;
        length = back ? origin.x - box.min.x : box.max.x - origin.x;
    }
    return sim::crane_transform(pose, part.attachment, origin, length);
}

std::optional<render::InstanceSet::Id> Scene::place(GpuAssets& gpu, const Prototype& p, const Mat4& world,
                                                    bool dynamic, std::vector<Part>* parts,
                                                    const std::vector<bool>* hidden, bool acquired) {
    std::optional<render::InstanceSet::Id> first;
    const std::size_t first_part = parts ? parts->size() : 0;
    const bool vehicle = p.vehicle;
    const bool has_ceiling = std::ranges::any_of(p.parts, &PrototypePart::ceiling);
    const bool building = !dynamic && !p.movable && (p.house || has_ceiling);
    for (std::size_t index = 0; index < p.parts.size(); ++index) {
        const PrototypePart& part = p.parts[index];
        const GpuModel& g = acquired ? gpu.held(*part.model) : gpu.model(*part.model);
        if (!g.placeholder) ray_register(g.mesh, part.model);
        const auto mobility = dynamic || p.movable || part.model->skinned ? render::Mobility::Dynamic
                                                                          : render::Mobility::Static;
        const Mat4 offset = part.transform * g.local;
        // The rigid vertex shader uses the otherwise unused palette index as a vehicle tag.
        const auto palette = vehicle && !part.model->skinned ? render::kRigidVehicle : g.bone_base;
        const auto id = instances.add(g.mesh, world * offset, g.bounds, palette, mobility, p.casts_shadow);
        // Snow (docs/presentation.md "Weather"): ground, roads and the roofs of big static objects take
        // the weather grid's snow; people and vehicles have their own (vehicles get theirs from the
        // simulation view), props, small things and building interiors none. "Big" is a footprint of
        // about 4 x 4 m: the prototypes carry no type to tell a building from a prop with.
        const Vec3 extent = g.bounds.max - g.bounds.min;
        if (mobility == render::Mobility::Dynamic || extent.x * extent.y < kSnowFootprint ||
            (has_ceiling && !part.ceiling) || part.model->render.ground) {
            instances.set_snow(id, 0.0f);
        } else {
            // Buildings: snow and wet, no puddles; a house's windows may also reflect.
            instances.set_snow(id, p.house ? render::kSnowOnHouse : render::kSnowOnScenery);
        }
        // Without the map's word (something created during the game), a vehicle has all its
        // children, instantiated or not (AUBMP's ladders; scripts switch off what they do not
        // want). A person's start off: a paramedic's stretcher or a firefighter's ladder shows
        // once a script switches it on.
        const bool off = hidden ? (index < hidden->size() && (*hidden)[index])
                                : (!vehicle && part.child >= 0 && !part.child_instantiated);
        // Mark the ground beneath a building roof as sheltered so terrain/floors inside stay dry
        // and snow-free even when an open house's ceiling is hidden.
        if (building && mobility == render::Mobility::Static && (part.burn_states & 1) &&
            (part.ceiling || (!has_ceiling && !off && part.initially_visible() && part.door == 0 && !part.wheel) ||
             part.model->render.ground)) {
            if (!water_mask && terrain) {
                water_mask = render::make_shelter_mask(*terrain);
            }
            if (water_mask) {
                render::stamp_shelter_mesh(*water_mask, part.model->render, world * offset);
            }
        }
        if (p.light_setup && assets::mesh_light(part, *p.light_setup)) instances.set_mesh_light(id, false, 0);
        if (off || !part.initially_visible() || !(part.burn_states & 1)) {
            instances.set_visible(id, false); // kept, so the parts stay in step with the prototype's
        }
        if (parts) {
            Part placed{id, offset, part.model.get(), part.child, !off};
            placed.burn_visible = (part.burn_states & 1) != 0;
            placed.tracks = part.tracks;
            placed.door = part.door;
            if (!part.model->mesh.morph_animations.empty() || part.attachment == "cannon" ||
                ladder_part(part.attachment) || sim::crane_part(part.attachment)) {
                placed.attachment = part.attachment;
            }
            if (!part.model->mesh.morph_animations.empty()) {
                placed.morph_assets = &gpu;
            }
            if (part.wheel) {
                const Vec3 mid = (g.bounds.min + g.bounds.max) * 0.5f;
                const Vec3 size = g.bounds.max - g.bounds.min;
                placed.wheel = true;
                placed.hub = render::transform_point(offset, mid);
                placed.radius = std::max({size.x, size.y, size.z}) * 0.5f;
            }
            parts->push_back(placed);
        }
        if (!first) {
            first = id;
        }
    }
    // Which wheels steer: the front axle, the wheels furthest forward (the prototypes' Steering
    // flag is not to be relied on).
    if (parts) {
        float min_x = 1e30f, max_x = -1e30f;
        for (std::size_t k = first_part; k < parts->size(); ++k) {
            if ((*parts)[k].wheel) {
                min_x = std::min(min_x, (*parts)[k].hub.x);
                max_x = std::max(max_x, (*parts)[k].hub.x);
            }
        }
        const float front_from = max_x - 0.25f * (max_x - min_x);
        for (std::size_t k = first_part; k < parts->size(); ++k) {
            Part& w = (*parts)[k];
            w.steers = w.wheel && max_x - min_x > 20 && w.hub.x >= front_from;
        }
    }
    return first;
}

void Scene::door_pose(drivers::Renderer& renderer, const Part& part, float openness, bool opening) {
    const auto& model = *part.model;
    const auto clip = [&](std::string_view name) -> const model::MorphAnimation* {
        for (const auto& anim : model.mesh.morph_animations) {
            if (vfs::fold_case(anim.name) == name && !anim.keys.empty()) return &anim;
        }
        return nullptr;
    };
    const auto* still = openness <= 0 ? clip("closed") : openness >= 1 ? clip("opened") : nullptr;
    const auto* anim = still ? still : clip(opening ? "open" : "close");
    if (anim) {
        morph_pose(renderer, *part.morph_assets, part.id, model, *anim,
                   still ? 0 : opening ? openness : 1 - openness);
    }
}

// Call only after switching the instance to a different mesh. Other instances
// at the same sample retain their own reference.
void Scene::release_pose(drivers::Renderer& renderer, render::InstanceSet::Id id) {
    auto entry = animated_meshes.find(id);
    if (entry == animated_meshes.end()) return;
    auto* model = entry->second ? entry->second->model : nullptr;
    animated_meshes.erase(entry);
    auto pool = pose_pool.find(model);
    if (pool == pose_pool.end()) return;
    std::erase_if(pool->second, [&](const Pose& pose) {
        if (pose.use_count() != 1) return false;
        renderer.destroy_mesh(pose->mesh);
        ray_models.erase(pose->mesh);
        return true;
    });
    if (pool->second.empty()) pose_pool.erase(pool);
}

void Scene::set_dents(drivers::Renderer& renderer, GpuAssets& gpu, const Part& part,
                      std::span<const render::Dent> dents) {
    const auto known = dented_meshes.find(part.id);
    const bool posed = animated_meshes.contains(part.id);
    if (dents.empty() || posed) {
        if (known == dented_meshes.end()) return;
        const auto old = known->second.mesh;
        dented_meshes.erase(known);
        if (!old) return;
        if (!posed && part.model) {
            const GpuModel& g = gpu.model(*part.model);
            instances.replace_geometry(part.id, g.mesh, g.bounds);
        }
        renderer.destroy_mesh(*old);
        ray_models.erase(*old);
        return;
    }
    // Rolling parts are moved as a whole (render::dented_wheel).
    if (!part.model || part.model->skinned || part.wheel) return;
    if (known != dented_meshes.end() && known->second.model == part.model &&
        std::ranges::equal(known->second.dents, dents)) {
        return;
    }
    const GpuModel& g = gpu.model(*part.model);
    if (g.placeholder) return;
    DentedMesh made{part.model, {dents.begin(), dents.end()}, std::nullopt};
    if (auto mesh = render::dent_mesh(part.model->render, part.offset, dents)) {
        gpu.bind_materials(*mesh, *part.model);
        if (auto handle = renderer.create_mesh(*mesh, true)) {
            made.mesh = *handle;
            instances.replace_geometry(part.id, *handle, mesh->bounds);
            ray_register(*handle, std::move(*mesh), *part.model);
        }
    }
    DentedMesh& entry = dented_meshes[part.id];
    if (entry.mesh) {
        if (!made.mesh) instances.replace_geometry(part.id, g.mesh, g.bounds);
        renderer.destroy_mesh(*entry.mesh);
        ray_models.erase(*entry.mesh);
    }
    entry = std::move(made);
}

// Keep one buffer per simultaneous pose, independent of animation length.
// Keep the index buffer fixed, including for thin, rapidly moving rotor blades.
void Scene::morph_pose(drivers::Renderer& renderer, GpuAssets& gpu, render::InstanceSet::Id id,
                       const CpuModel& model, const model::MorphAnimation& clip, double phase, bool loop) {
    const auto [frame, time_ms] = render::morph_pose_sample(clip, phase, loop);
    if (auto it = animated_meshes.find(id);
        it != animated_meshes.end() && it->second && it->second->model != &model) {
        // Keep a valid rest pose even if the replacement allocation fails.
        instances.set_mesh(id, gpu.model(model).mesh);
        release_pose(renderer, id);
    }
    auto& current = animated_meshes[id];
    auto& pool = pose_pool[&model];
    if (current && current.use_count() == 2) { // the pool's and this instance's: nobody else shows it
        // Changing an instance's mesh makes the whole set sort again, so it keeps its own.
        if (current->clip != &clip || current->frame != frame) {
            render::apply_morph(model.mesh, clip, time_ms, current->vertices, morph_scratch_);
            renderer.update_vertices(current->mesh, current->vertices);
            current->ray_dirty = true;
            current->frame = frame;
            current->clip = &clip;
        }
        instances.set_mesh(id, current->mesh);
        return;
    }
    for (const auto& pose : pool) {
        if (pose->clip == &clip && pose->frame == frame) {
            current = pose;
            instances.set_mesh(id, pose->mesh);
            return;
        }
    }

    // Only the pool holds it: never rewrite a buffer another instance still needs.
    for (const auto& pose : pool) {
        if (pose.use_count() != 1)
            continue;
        render::apply_morph(model.mesh, clip, time_ms, pose->vertices, morph_scratch_);
        renderer.update_vertices(pose->mesh, pose->vertices);
        pose->ray_dirty = true;
        pose->frame = frame;
        pose->clip = &clip;
        current = pose;
        instances.set_mesh(id, pose->mesh);
        return;
    }
    render::RenderMesh mesh = model.render;
    render::apply_morph(model.mesh, clip, time_ms, mesh.vertices, morph_scratch_);
    gpu.bind_materials(mesh, model);
    if (auto result = renderer.create_mesh(mesh, true)) {
        current = std::make_shared<AnimatedMesh>(AnimatedMesh{&model, &clip, frame, *result, mesh.vertices});
        pool.push_back(current);
        instances.set_mesh(id, *result);
        ray_register(*result, std::move(mesh), model);
    }
}

void Scene::animate(drivers::Renderer& renderer, GpuAssets& gpu, const CpuModel& model,
                    render::InstanceSet::Id instance, const std::string& clip) {
    animated_ = &model;
    clips_.clear();
    current_ = 0;
    if (model.skinned) {
        const std::size_t bones = model.mesh.bones.size();
        auto palette = renderer.allocate_bones(static_cast<std::uint32_t>(bones));
        if (!palette) {
            notes.push_back(model.path + ": " + palette.error().message);
            animated_ = nullptr;
            return;
        }
        palette_ = *palette;
        instances.set_bone_base(instance, palette_);
        bind_local_.assign(bones, Mat4{});
        local_.assign(bones, Mat4{});
        world_.assign(bones, Mat4{});
        bool have_bind = false;
        for (const auto* set : model.animation_sets) {
            for (const auto& c : set->clips) {
                auto tracks = render::match_tracks(model.mesh.bones, c);
                if (std::count(tracks.begin(), tracks.end(), -1) != 0) {
                    continue;
                }
                if (!have_bind) { // the first clip of the most specific set is the bind pose
                    render::sample_clip(c, tracks, 0, bind_local_);
                    have_bind = true;
                }
                const bool dup = std::any_of(clips_.begin(), clips_.end(),
                                             [&](const Clip& x) { return x.name == c.name; });
                if (!dup) {
                    clips_.push_back({c.name, &c, std::move(tracks), nullptr});
                }
            }
        }
        if (clips_.empty()) {
            notes.push_back("no animation fits the skeleton of " + model.path);
        }
    } else if (!model.mesh.morph_animations.empty()) {
        // A dynamic copy of the mesh, drawn in place of the shared one.
        render::RenderMesh mesh = model.render;
        gpu.bind_materials(mesh, model);
        auto dynamic = renderer.create_mesh(mesh, true);
        if (!dynamic) {
            notes.push_back(model.path + ": " + dynamic.error().message);
            animated_ = nullptr;
            return;
        }
        morph_mesh_ = *dynamic;
        instances.set_mesh(instance, morph_mesh_);
        ray_register(morph_mesh_, std::move(mesh), model);
        vertices_ = model.render.vertices;
        for (const auto& m : model.mesh.morph_animations) {
            clips_.push_back({m.name, nullptr, {}, &m});
        }
    }
    if (clips_.empty()) {
        return;
    }
    auto find = [&](const std::string& name) {
        for (std::size_t i = 0; i < clips_.size(); ++i) {
            if (vfs::fold_case(clips_[i].name) == vfs::fold_case(name)) {
                return static_cast<int>(i);
            }
        }
        return -1;
    };
    int pick = clip.empty() ? find("walk") : find(clip);
    if (!clip.empty() && pick < 0) {
        notes.push_back("clip '" + clip + "' not found; see --list-clips");
    }
    for (std::size_t i = 0; pick < 0 && i < clips_.size(); ++i) {
        if (!is_bind_clip(clips_[i].name)) {
            pick = static_cast<int>(i);
        }
    }
    current_ = static_cast<std::size_t>(std::max(pick, 0));
    notes.push_back("playing '" + clips_[current_].name + "' (" + std::to_string(clips_.size()) + " clips)");
}

void Scene::preview_animation(drivers::Renderer& renderer, GpuAssets& gpu, const CpuModel* model,
                              render::InstanceSet::Id instance) {
    if (!model || (!model->skinned && model->mesh.morph_animations.empty())) {
        animated_ = nullptr;
        clips_.clear();
    } else if (model != animated_) {
        animate(renderer, gpu, *model, instance, {});
    } else if (!clips_.empty()) {
        if (model->skinned) {
            instances.set_bone_base(instance, palette_);
        } else {
            instances.set_mesh(instance, morph_mesh_);
        }
    }
}

double Scene::clip_duration() const {
    if (clips_.empty()) {
        return 0;
    }
    const auto& clip = clips_[current_];
    return clip.skeletal ? render::clip_duration_ms(*clip.skeletal) : render::morph_duration_ms(*clip.morph);
}

std::vector<std::string> Scene::clip_names() const {
    std::vector<std::string> out;
    for (const auto& c : clips_) {
        out.push_back(c.name);
    }
    return out;
}

std::string Scene::clip_label() const {
    return clips_.empty() ? std::string() : clips_[current_].name;
}

void Scene::next_clip(int step) {
    if (clips_.empty()) {
        return;
    }
    const auto n = static_cast<long>(clips_.size());
    current_ = static_cast<std::size_t>(((static_cast<long>(current_) + step) % n + n) % n);
}

void Scene::update(drivers::Renderer& renderer, double time_ms) {
    if (!animated_ || clips_.empty()) {
        return;
    }
    const Clip& c = clips_[current_];
    if (c.skeletal) {
        const double d = render::clip_duration_ms(*c.skeletal);
        std::copy(bind_local_.begin(), bind_local_.end(), local_.begin());
        render::sample_clip(*c.skeletal, c.tracks, d > 0 ? std::fmod(time_ms, d) : 0.0, local_);
        render::pose_bones(animated_->mesh.bones, animated_->bone_order, local_, world_, pose_scratch_);
        renderer.update_bones(palette_, world_);
    } else if (c.morph) {
        render::apply_morph(animated_->mesh, *c.morph, time_ms, vertices_, morph_scratch_);
        renderer.update_vertices(morph_mesh_, vertices_);
        ray_models.update_vertices(morph_mesh_, vertices_);
    }
}

void Scene::focus_ground(float x, float y) {
    camera.pivot.x = x;
    camera.pivot.y = y;
    if (terrain && std::isfinite(x) && std::isfinite(y)) {
        camera.pivot.z = render::terrain_height(*terrain, x, y).value_or(camera.pivot.z);
    }
}

void Scene::control(const drivers::InputFrame& in, float dt, bool simulating, Vec2 edge) {
    const Vec3 previous = camera.pivot;
    using drivers::Key;
    // The viewer is a game view: upright, short of straight down and up, panning over the ground.
    const auto turn = [this](float yaw, float pitch) {
        camera.look_along(camera.yaw() + yaw, std::clamp(camera.pitch() + pitch, -1.5f, 1.5f));
    };
    if ((simulating ? in.middle_button : in.left_button) && (in.mouse_dx != 0 || in.mouse_dy != 0)) {
        turn(in.mouse_dx * 0.005f, in.mouse_dy * 0.005f);
    }
    // Alt / Option + two fingers on a touchpad: towards where they go, up to the sky.
    if (in.scroll_turn_x != 0 || in.scroll_turn_y != 0) {
        constexpr float kStep = 0.03f; // radians
        turn(in.scroll_turn_x * kStep, -in.scroll_turn_y * kStep);
    }
    if (in.right_button || (!simulating && in.middle_button)) {
        const float units = camera.distance * 0.0015f; // per pixel
        camera.slide(-in.mouse_dx * units, in.mouse_dy * units);
    }
    const float speed = camera.distance * (in.is_held(Key::Shift) ? 2.5f : 0.8f) * dt;
    using C = model::Control;
    const auto held = [&](C action) { return in.controls.is_held(action); };
    if (simulating) {
        const float horizontal = static_cast<float>(held(C::Right) - held(C::Left));
        const float vertical = static_cast<float>(held(C::Up) - held(C::Down));
        const bool rotate = held(C::ToggleRotate);
        if (!rotate) camera.slide(horizontal * speed, vertical * speed);
        // A key already moving this axis takes precedence over the pointer.
        if (horizontal != 0) edge.x = 0;
        if (vertical != 0) edge.y = 0;
        if (terrain && edge != Vec2{}) render::scroll_map_camera(camera, edge, *terrain);
        const float tilt = static_cast<float>(held(C::TiltCamDown) - held(C::TiltCamUp)) +
                           (rotate ? vertical : 0);
        if (tilt != 0 || (rotate && horizontal != 0))
            turn(rotate ? horizontal * 1.5f * dt : 0, tilt * dt);
    } else {
        camera.slide(
            ((in.is_held(Key::D) || in.is_held(Key::Right)) - (in.is_held(Key::A) || in.is_held(Key::Left))) *
                speed,
            ((in.is_held(Key::W) || in.is_held(Key::Up)) - (in.is_held(Key::S) || in.is_held(Key::Down))) *
                speed);
    }
    if (camera.pivot.x != previous.x || camera.pivot.y != previous.y) {
        focus_ground(camera.pivot.x, camera.pivot.y);
    }
    if (const int turning = simulating ? held(C::RotateRight) - held(C::RotateLeft)
                                       : in.is_held(Key::E) - in.is_held(Key::Q);
        turning != 0) {
        turn(static_cast<float>(turning) * 1.5f * dt, 0);
    }
    float zoom = in.wheel;
    zoom += static_cast<float>(
                (simulating ? held(C::ZoomIn) : in.is_held(Key::R) || in.is_held(Key::PageUp)) -
                (simulating ? held(C::ZoomOut) : in.is_held(Key::F) || in.is_held(Key::PageDown))) *
            4 * dt;
    if (zoom != 0) {
        camera.zoom(std::pow(0.88f, zoom), zoom_min, zoom_max);
    }
}

void Scene::advance_sun(float dt) {
    sun_azimuth = std::fmod(sun_azimuth + sun_speed * dt, 360.0f);
    time_s += dt;
}

void Scene::apply_view_options(const ViewOptions& view) {
    apply_camera_option(view);
    shadows.configure(view.shadows);
    sun_azimuth = view.sun_azimuth;
    sun_elevation = view.sun_elevation;
    sun_speed = view.sun_speed;
    shadow_debug = view.shadow_debug;
    water = view.water;
    overlays = view.overlays;
}

render::FrameParams Scene::frame(float aspect) const {
    render::FrameParams p = lighting;
    // The sun (light 0) from azimuth and elevation; dimmer and warmer near the horizon.
    const float az = sun_azimuth * kDegrees, el = sun_elevation * kDegrees;
    p.lights[0].direction = {-std::cos(el) * std::cos(az), -std::cos(el) * std::sin(az), -std::sin(el)};
    const float low = std::clamp(std::sin(el) * 3.0f, 0.0f, 1.0f);
    p.lights[0].color = lighting.lights[0].color * low;
    p.view = camera.view();
    p.projection = camera.projection(aspect);
    p.eye = camera.eye();
    p.time = time_s;
    if (daylight_enabled && time_gradient) {
        render::apply_daylight(p, *time_gradient, day_seconds);
    }
    p.water_quality = static_cast<std::uint8_t>(water);
    p.overlays = overlays;
    return p;
}

const render::DrawList& Scene::visible(float aspect) {
    const Mat4 vp = camera.projection(aspect) * camera.view();
    instances.cull(render::frustum_from(vp), list_);
    return list_;
}

const render::ShadowFrame* Scene::shadow_frame(float aspect, std::uint32_t height, double dt) {
    const render::FrameParams f = frame(aspect);
    render::ShadowView v;
    v.sun_direction = f.lights[0].direction;
    v.eye = camera.eye();
    v.focus = camera.pivot;
    v.pixel_angle = 2 * std::tan(camera.lens_fov() * 0.5f) / static_cast<float>(std::max(height, 1u));
    // The nearest ground in view: along the lowest ray of the view, from the eye's height.
    const float eye_height = camera.eye().z - camera.pivot.z;
    const float lowest =
        std::min(camera.pitch() + camera.lens_fov() * 0.5f, std::numbers::pi_v<float> * 0.5f);
    // A very long lens sees nothing near its far eye.
    const float nearest = camera.eye_distance() * (camera.orthographic ? 0.9f : 0.1f);
    v.near_distance = std::max(nearest, eye_height / std::max(std::sin(lowest), 0.1f));
    v.dt = dt;
    v.view_frustum = render::frustum_from(camera.projection(aspect) * camera.view());
    v.use_view_frustum = true;
    v.light_index = 0;
    v.debug_view = shadow_debug ? 1 : 0;
    shadows.set_world_bounds(shadow_bounds);
    shadows.prepare(v, instances, shadow_frame_);
    return shadow_frame_.quality == render::ShadowQuality::Off ? nullptr : &shadow_frame_;
}

void Scene::apply_camera_option(const ViewOptions& view) {
    if (!view.camera) {
        return;
    }
    const auto& v = *view.camera;
    camera.pivot = {v[0], v[1], v[2]};
    if (v[2] == 0) {
        focus_ground(v[0], v[1]);
    }
    camera.look_along(v[3] * kDegrees, v[4] * kDegrees);
    camera.distance = v[5];
}

Result<void> load_model_view(AssetLoader& loader, GpuAssets& gpu, drivers::Renderer& renderer,
                             const std::string& path, const ViewOptions& view, Scene& scene) {
    // A prototype named ".e4p" may have only its native or baked file.
    scene.look.load(loader, renderer, {});
    if (!loader.vfs().exists(path) && !loader.vfs().exists(codec::native::native_prototype_path(path)) &&
        !loader.vfs().exists(codec::native::baked_prototype_path(path))) {
        return make_error("not found");
    }
    return load_prototype_view(loader, gpu, renderer, loader.prototype(path), path, view, scene);
}

Result<void> load_prototype_view(AssetLoader& loader, GpuAssets& gpu, drivers::Renderer& renderer,
                                 std::shared_ptr<const Prototype> proto, const std::string& path,
                                 const ViewOptions& view, Scene& scene) {
    if (!view.allow_empty_model && proto->status == Prototype::Status::NoModel) {
        return make_error("the prototype has no model to show");
    }
    Aabb bounds = kEmpty;
    if (view.allow_empty_model && proto->status != Prototype::Status::Ok) {
        bounds = {{-50, -50, 0}, {50, 50, 100}};
        scene.notes.push_back("No model to preview");
    } else if (proto->status == Prototype::Status::Broken) {
        const GpuModel box = gpu.placeholder({{-50, -50, 0}, {50, 50, 100}});
        scene.instances.add(box.mesh, box.local, box.bounds);
        bounds = transform_bounds(box.bounds, box.local);
        scene.notes.push_back("cannot load " + path + "; showing a placeholder (see the warnings)");
    } else {
        const auto first = scene.place(gpu, *proto, Mat4{});
        // The main model is animated if it can be.
        const CpuModel& main = *proto->parts.front().model;
        if (first && (main.skinned || !main.mesh.morph_animations.empty())) {
            scene.animate(renderer, gpu, main, *first, view.clip);
            // The body nodes from one skin share the animated palette in the model viewer.
            if (const auto source = main.source.lock(); main.skinned && source) {
                for (std::size_t i = 1; i < std::min(source->nodes.size(), proto->parts.size()); ++i) {
                    scene.preview_animation(renderer, gpu, &main,
                                            *first + static_cast<render::InstanceSet::Id>(i));
                }
            }
        }
        bounds = preview_bounds(gpu, *proto);
    }
    view_daylight(loader, view, scene);
    if (view.ground) {
        add_ground(renderer, scene, bounds);
    } else {
        scene.shadow_bounds = bounds;
    }
    scene.world_bounds = bounds;
    frame_bounds(scene, bounds);
    scene.apply_view_options(view);
    return {};
}

Result<std::vector<LineupItem>> load_lineup_view(AssetLoader& loader, GpuAssets& gpu,
                                                 drivers::Renderer& renderer, const std::string& folders,
                                                 const ViewOptions& view, Scene& scene) {
    std::vector<std::string> prefixes;
    struct Placement {
        std::string file;
        float x = 0, y = 0, yaw = 0; // degrees
    };
    std::vector<Placement> placed;
    for (std::size_t at = 0; at <= folders.size();) {
        const std::size_t comma = std::min(folders.find(',', at), folders.size());
        const std::string token = folders.substr(at, comma - at);
        at = comma + 1;
        if (const auto mark = token.find('@'); mark != std::string::npos) {
            Placement p{token.substr(0, mark)};
            if (std::sscanf(token.c_str() + mark + 1, "%f:%f:%f", &p.x, &p.y, &p.yaw) < 2) {
                return make_error("expected <prototype>@x:y[:yaw], got " + token);
            }
            placed.push_back(std::move(p));
            continue;
        }
        std::string folder = vfs::fold_case(token);
        std::replace(folder.begin(), folder.end(), '\\', '/');
        if (const auto colon = folder.find(':'); colon != std::string::npos) {
            folder.erase(0, colon + 1);
        }
        if (!folder.empty()) {
            prefixes.push_back(folder.back() == '/' ? folder : folder + "/");
        }
    }
    // Vehicles only: parts (doors, wheels) are placed by their vehicle.
    std::vector<std::string> files;
    for (const std::string& file : loader.vfs().list()) {
        std::string folded = vfs::fold_case(file);
        std::replace(folded.begin(), folded.end(), '\\', '/');
        const bool inside = std::any_of(prefixes.begin(), prefixes.end(),
                                        [&](const std::string& p) { return folded.starts_with(p); });
        const std::string name = folded.substr(folded.find_last_of('/') + 1);
        if (inside && name.ends_with(".e4p") && name.find("_door") == std::string::npos &&
            name.find("_d0") == std::string::npos && name.find("wheel") == std::string::npos) {
            files.push_back(file);
        }
    }
    std::sort(files.begin(), files.end());
    struct Found {
        std::shared_ptr<const Prototype> prototype;
        Aabb bounds;
    };
    std::vector<Found> found;
    Vec3 cell{0, 0, 0};
    for (const std::string& file : files) {
        auto proto = loader.prototype("mod:" + file);
        const bool blue =
            std::any_of(proto->lights.begin(), proto->lights.end(), [](const PrototypeLights& set) {
                return std::any_of(set.lights.begin(), set.lights.end(),
                                   [](const model::Light& l) { return l.group == model::LightGroup::Blue; });
            });
        if (proto->status != Prototype::Status::Ok || !blue) {
            continue;
        }
        const Aabb b = preview_bounds(gpu, *proto);
        cell = {std::max(cell.x, b.max.x - b.min.x), std::max(cell.y, b.max.y - b.min.y), 0};
        found.push_back({std::move(proto), b});
    }
    if (found.empty() && placed.empty()) {
        return make_error("no vehicle with blue lights in " + folders);
    }
    // Room between them: ground light reaches a few metres.
    cell = {cell.x + 200, cell.y + 260, 0};
    const auto columns =
        static_cast<std::size_t>(std::ceil(std::sqrt(static_cast<double>(found.size()) * 0.9)));
    std::vector<LineupItem> items;
    Aabb all = kEmpty;
    for (std::size_t i = 0; i < found.size(); ++i) {
        const Aabb& b = found[i].bounds;
        const Vec3 at{static_cast<float>(i % columns) * cell.x - (b.min.x + b.max.x) * 0.5f,
                      static_cast<float>(i / columns) * cell.y - (b.min.y + b.max.y) * 0.5f, -b.min.z};
        const Mat4 world = render::translation(at);
        const auto first = scene.place(gpu, *found[i].prototype, world);
        all = merge(all, transform_bounds(b, world));
        items.push_back({found[i].prototype, world, first.value_or(0)});
        std::printf("lineup: %s\n", found[i].prototype->path.c_str());
    }
    for (const Placement& p : placed) {
        auto proto = loader.prototype(p.file);
        if (proto->status != Prototype::Status::Ok) {
            return make_error("cannot load " + p.file);
        }
        const Aabb b = preview_bounds(gpu, *proto);
        const float c = std::cos(p.yaw * kDegrees), s = std::sin(p.yaw * kDegrees);
        Mat4 world{};
        world.m[0][0] = c, world.m[0][1] = -s, world.m[0][3] = p.x;
        world.m[1][0] = s, world.m[1][1] = c, world.m[1][3] = p.y;
        world.m[2][3] = -b.min.z;
        const auto first = scene.place(gpu, *proto, world);
        all = merge(all, transform_bounds(b, world));
        items.push_back({std::move(proto), world, first.value_or(0)});
    }
    view_daylight(loader, view, scene);
    add_ground(renderer, scene, all);
    scene.world_bounds = all;
    frame_bounds(scene, all);
    scene.camera.look_along(20 * kDegrees, 42 * kDegrees);
    scene.camera.distance *= 0.75f;
    scene.apply_view_options(view);
    scene.notes.push_back("lineup: " + std::to_string(items.size()) + " vehicles with blue lights");
    return items;
}

Result<LightStress> add_light_stress(AssetLoader& loader, GpuAssets& gpu, std::size_t count, bool worst,
                                     Scene& scene) {
    const char* const five_corona = "mod:Prototypes/Vehicles/__RD_FEUERWEHR/RTW_BFE_FW_182_2.e4p";
    const std::vector<const char*> reference = {
        "mod:Prototypes/Vehicles/Ambulance/nef.e4p", "mod:Prototypes/Vehicles/Police/stw.e4p",
        "mod:Prototypes/Vehicles/__ Feuerwehr/LF_08_1.e4p",
        "mod:Prototypes/Vehicles/__RD_LANDKREIS/KTW_DRK_1.e4p", five_corona};
    std::vector<std::shared_ptr<const Prototype>> vehicles;
    for (const char* path : reference) {
        if ((worst && std::string_view(path) != five_corona) || !loader.vfs().exists(path)) {
            continue; // the mods' vehicles are there only with the mods
        }
        if (auto p = loader.prototype(path); p->status == Prototype::Status::Ok) {
            vehicles.push_back(std::move(p));
        }
    }
    if (vehicles.empty()) {
        return make_error(
            "--light-stress: none of the reference vehicles is there (--light-worst needs BFERF)");
    }
    const auto person = loader.prototype("mod:Prototypes/Persons/Fire Department/firefighternorm.e4p");

    const auto ground = [&](float x, float y) {
        if (!scene.terrain || scene.terrain->width < 2 || scene.terrain->height < 2) {
            return scene.camera.pivot.z;
        }
        const model::Heightfield& t = *scene.terrain;
        const auto at = [&](float v, float origin, std::uint32_t n) {
            return std::clamp((v - origin) / t.spacing, 0.0f, static_cast<float>(n - 1) - 0.001f);
        };
        const float fx = at(x, t.origin.x, t.width), fy = at(y, t.origin.y, t.height);
        const auto c = static_cast<std::size_t>(fx), r = static_cast<std::size_t>(fy);
        const float u = fx - static_cast<float>(c), v = fy - static_cast<float>(r);
        const float* h = t.heights.data() + r * t.width + c;
        return (h[0] * (1 - u) + h[1] * u) * (1 - v) + (h[t.width] * (1 - u) + h[t.width + 1] * u) * v;
    };

    constexpr float kAlong = 650, kAcross = 340; // vehicles face +X
    const auto columns =
        static_cast<std::size_t>(std::max(1.0, std::round(std::sqrt(static_cast<double>(count) * 0.55))));
    const std::size_t rows = (count + columns - 1) / columns;
    LightStress stress;
    stress.half = {static_cast<float>(columns) * kAlong * 0.5f, static_cast<float>(rows) * kAcross * 0.5f};
    stress.center = {scene.camera.pivot.x, scene.camera.pivot.y,
                     ground(scene.camera.pivot.x, scene.camera.pivot.y)};
    const auto put = [&](const std::shared_ptr<const Prototype>& p, float x, float y) {
        const Mat4 world = render::affine(Mat3{}, {x, y, ground(x, y)});
        const auto first = scene.place(gpu, *p, world, true);
        stress.items.push_back({p, world, first.value_or(0)});
    };
    for (std::size_t i = 0; i < count; ++i) {
        const float x = stress.center.x - stress.half.x + (static_cast<float>(i % columns) + 0.5f) * kAlong;
        const float y =
            stress.center.y - stress.half.y +
            (static_cast<float>(i / columns) + 0.5f) * kAcross; // NOLINT(bugprone-integer-division)
        put(vehicles[i % vehicles.size()], x, y);
        if (i % 6 == 0 && person->status == Prototype::Status::Ok) {
            put(person, x + 300, y + 130);
        }
    }
    scene.notes.push_back("light stress: " + std::to_string(count) + " vehicles of " +
                          std::to_string(vehicles.size()) + " kinds");
    return stress;
}

Result<void> MapStream::start(AssetLoader& loader, GpuAssets& gpu, drivers::Renderer& renderer,
                              const std::string& path, const ViewOptions& view, Scene& scene) {
    std::optional<model::TerrainTexture> floor;
    auto map = server::read_map(loader.vfs(), path, &floor);
    if (!map) {
        return map.error();
    }
    return start(loader, gpu, renderer, *map, path, view, scene, floor ? &*floor : nullptr);
}

Result<void> MapStream::start(AssetLoader& loader, GpuAssets& gpu, drivers::Renderer& renderer,
                              const model::Map& source, const std::string& path, const ViewOptions& view,
                              Scene& scene, const model::TerrainTexture* floor) {
    loader_ = &loader;
    gpu_ = &gpu;
    renderer_ = &renderer;
    const model::Map* map = &source;
    scene.look.load(loader, renderer, path);

    // Terrain: one mesh per chunk, textured with its floor texture tile.
    const model::GridSize grid = model::terrain_chunks(map->terrain);
    auto chunks = render::build_terrain(map->terrain, grid);
    if (!chunks) {
        return make_error("the terrain cannot be split into " + std::to_string(grid.x) + " x " +
                          std::to_string(grid.y) + " chunks");
    }
    std::vector<std::uint32_t> tiles;
    std::vector<std::int32_t> chunk_tiles;
    std::vector<std::shared_ptr<const model::Image>> ray_tiles; // as `tiles`, for ray tracing
    const auto use = [&](const model::TerrainTexture& texture) {
        // Each chunk's picture with a border of its neighbours' texels and mip levels of its own, so that
        // filtering runs across the chunks. Streamed: far ground keeps only its small levels on the GPU.
        if (texture.chunks == grid) {
            auto set = render::build_floor_tiles(texture.tiles, texture.chunk_tiles, grid.x, grid.y, 0);
            if (set) {
                std::vector<std::shared_ptr<const model::Texture>> shared;
                shared.reserve(set->tiles.size());
                for (auto& tile : set->tiles) {
                    shared.push_back(std::make_shared<const model::Texture>(std::move(tile)));
                }
                bool whole = true;
                for (const auto& tile : shared) {
                    auto handle = renderer.create_streamed_texture(render::keep_texture(tile));
                    whole = whole && handle.ok();
                    tiles.push_back(handle ? *handle : gpu.checker_texture());
                    ray_tiles.push_back(ray_tile(*tile));
                }
                if (whole) {
                    chunk_tiles.assign(grid.count(), -1);
                    for (std::size_t c = 0; c < grid.count(); ++c) {
                        if (set->chunk_tile[c] != render::kNoFloorTile) {
                            chunk_tiles[c] = static_cast<std::int32_t>(set->chunk_tile[c]);
                        }
                    }
                    scene.ground_uv_scale = set->uv_scale;
                    scene.ground_uv_offset = set->uv_offset;
                    return;
                }
                tiles.clear(); // no block compression here: the old way decodes the tiles
                ray_tiles.clear();
            }
        }
        for (const auto& tile : texture.tiles) {
            // A tile with its own mip levels (a native floor, D-127) goes to the GPU as it is, still
            // block-compressed. A legacy tile has none: it is decoded so that the GPU builds them.
            Result<std::uint32_t> handle = make_error("decode");
            if (tile.mip_levels > 1) {
                handle = renderer.create_texture(tile);
            }
            if (!handle) {
                handle = renderer.create_texture(render::decode_texture(tile));
            }
            tiles.push_back(handle ? *handle : gpu.checker_texture());
        }
        // A floor made for another size than the terrain's lies at its first chunk, the north-west corner.
        chunk_tiles.assign(grid.count(), -1);
        for (std::uint32_t y = 0; y < std::min(grid.y, texture.chunks.y); ++y) {
            for (std::uint32_t x = 0; x < std::min(grid.x, texture.chunks.x); ++x) {
                chunk_tiles[std::size_t{y} * grid.x + x] = texture.chunk_tiles[std::size_t{y} * texture.chunks.x + x];
            }
        }
        for (const auto& tile : texture.tiles) {
            ray_tiles.push_back(ray_tile(tile));
        }
    };
    if (floor) {
        use(*floor);
    } else if (const auto own = loader.floor_texture(map->floor_texture)) {
        use(*own); // released at the end of this branch, once the GPU has the tiles
    }
    const auto has_tile = [&](std::size_t c) {
        return c < chunk_tiles.size() && chunk_tiles[c] >= 0 && static_cast<std::size_t>(chunk_tiles[c]) < tiles.size();
    };
    parallel_for(
        chunks->size(),
        [&](std::size_t c) {
            auto& chunk = (*chunks)[c];
            if (has_tile(c)) {
                const float s = scene.ground_uv_scale, o = scene.ground_uv_offset;
                for (auto& v : chunk.vertices) {
                    v.uv = {v.uv.x * s + o, v.uv.y * s + o};
                }
            }
            render::add_terrain_lods(chunk, (map->terrain.width - 1) / grid.x);
        },
        16);
    const auto floor_maps = gpu.material_maps(path);
    for (std::size_t c = 0; c < chunks->size(); ++c) {
        auto& chunk = (*chunks)[c];
        auto& maps = chunk.materials[0].maps;
        maps = gpu.material_maps(path + ".materials/" + std::to_string(c));
        if (maps.surface == render::kNoTexture && maps.response == render::kNoTexture) {
            maps = floor_maps;
            const float step_x = 1.0f / static_cast<float>(grid.x), step_y = 1.0f / static_cast<float>(grid.y);
            maps.uv = {step_x, step_y, static_cast<float>(c % grid.x) * step_x,
                       static_cast<float>(c / grid.x) * step_y}; // NOLINT(bugprone-integer-division)
            maps.clamp_uv = true;
        }
        chunk.materials[0].texture = gpu.checker_texture();
        // Plain ground where there are no floor tiles, so that what is on it shows.
        if (is_flat_map(path) || (!floor && map->floor_texture.empty())) {
            chunk.materials[0].texture = render::kNoTexture;
            chunk.materials[0].color = {0.16f, 0.17f, 0.15f, 1};
        }
        if (has_tile(c)) {
            chunk.materials[0].texture = tiles[static_cast<std::size_t>(chunk_tiles[c])];
            chunk.materials[0].clamp_texture = true;
            const float s = scene.ground_uv_scale, o = scene.ground_uv_offset;
            // The material maps lie on the chunk itself, without the border.
            maps.uv.x /= s;
            maps.uv.y /= s;
            maps.uv.z -= maps.uv.x * o;
            maps.uv.w -= maps.uv.y * o;
        }
        if (auto mesh = renderer.create_mesh(chunk)) {
            const auto instance = scene.instances.add(*mesh, Mat4{}, chunk.bounds);
            if (view.editable_surfaces) {
                scene.editable_ground.emplace(c, Scene::GroundChunk{instance, *mesh, false, chunk.materials[0]});
            }
            // Rays see the drawn ground itself.
            render::RayMaterialSource colour;
            std::shared_ptr<const model::Image> picture;
            if (chunk.materials[0].texture == render::kNoTexture) {
                colour.average = Vec3{1, 1, 1}; // the material's colour alone
            } else if (c < chunk_tiles.size() && chunk_tiles[c] >= 0 &&
                       static_cast<std::size_t>(chunk_tiles[c]) < ray_tiles.size()) {
                picture = ray_tiles[static_cast<std::size_t>(chunk_tiles[c])];
                colour.image = picture.get();
            }
            scene.ray_models.set(*mesh, render::make_ray_model(
                                            std::make_shared<render::RenderMesh>(std::move(chunk)), {colour},
                                            std::move(picture)));
        } else {
            loader.warn("terrain chunk: " + mesh.error().message);
        }
    }

    scene.terrain = map->terrain;
    scene.water_mask = render::build_water_mask(*map);
    if (view.daylight && !map->time_gradient.empty()) {
        load_daylight(loader, map->time_gradient, scene);
        scene.day_forced = view.time_of_day.has_value();
        scene.day_seconds = view.time_of_day.value_or(map->start_time.value_or(12 * 3600.0));
    }

    // Water, decals and detail polygons.
    if (!view.editable_surfaces) {
        scene.liquid_instances = add_map_surfaces(loader, gpu, renderer, *map, scene.instances, scene.notes,
                                                  nullptr, nullptr, &scene.ray_models).liquid_instances;
    }

    // Centre previews and maps without a usable starting view.
    const auto& t = map->terrain;
    const float cx = t.origin.x + static_cast<float>(t.width - 1) * t.spacing * 0.5f;
    const float cy = t.origin.y + static_cast<float>(t.height - 1) * t.spacing * 0.5f;
    scene.camera.pivot = {cx, cy, render::terrain_height(t, cx, cy).value_or(0)};
    scene.camera.look_along(0, 50 * kDegrees);
    scene.camera.distance = 6000;
    if (view.use_map_camera) {
        if (const auto start = codec::legacy::map_start_camera(*map)) {
            render::set_map_camera(scene.camera, *start, t);
        }
    }
    scene.zoom_min = 1;
    scene.zoom_max = 60000;
    if (view.editable_surfaces) { // the editor shows any map as a whole
        const float side = static_cast<float>(std::max(map->terrain.width, map->terrain.height)) * map->terrain.spacing;
        scene.zoom_max = std::max(scene.zoom_max, side * 1.5f);
    }
    scene.lighting.fog_start = 30000;
    scene.lighting.fog_end = 80000;
    scene.apply_view_options(view);
    scene.world_bounds = scene.instances.bounds();
    // Shadows: the terrain's area, from below it to well above the tallest buildings.
    scene.shadow_bounds = scene.world_bounds;
    scene.shadow_bounds.min.z -= 500;
    scene.shadow_bounds.max.z += 10000;

    // Objects, and their prototypes requested nearest first.
    simulated_ = view.simulated;
    objects_.reserve(map->objects.size());
    for (const auto& obj : map->objects) {
        const auto index = static_cast<std::uint32_t>(objects_.size());
        const bool mover =
            obj.kind == model::MapObjectKind::Vehicle || obj.kind == model::MapObjectKind::Person;
        const bool named = !obj.name.empty() && vfs::fold_case(obj.name) != "unnamed";
        objects_.push_back({obj.rotation, obj.position, obj.bounds, obj.id, mover,
                            simulated_ && (mover || named || obj.kind == model::MapObjectKind::OpenHouse),
                            obj.kind == model::MapObjectKind::Person,
                            obj.kind == model::MapObjectKind::OpenHouse, obj.children, {}});
        if (objects_.back().open_house) {
            for (const auto& marker : obj.extra.children) {
                if (marker.name == "oe_separate_control")
                    objects_.back().separate_controls.push_back(marker.get_int("id").value_or(-1));
            }
        }
        const auto [group, fresh] = group_of_.try_emplace(asset_key(obj.prototype), 0);
        if (fresh) {
            group->second = streaming_.add();
            sources_.emplace_back().path = obj.prototype;
        }
        sources_[group->second].objects.push_back(index);
        objects_[index].group = group->second;
        extent_ = merge(extent_, obj.bounds);
        constexpr float kLeastRadius = 50; // half of a car: maps without stored bounds
        streaming_.add_place(group->second, obj.position,
                             std::max(render::length(obj.bounds.max - obj.bounds.min) * 0.5f, kLeastRadius));
    }
    placements_.resize(objects_.size());
    streaming_.budget = view.model_budget;
    stream(scene, true);
    started_ = true;
    return {};
}

void MapStream::track_all() {
    for (Object& o : objects_) {
        o.tracked = true;
    }
}

void MapStream::track(const std::vector<std::uint32_t>& ids) {
    const std::unordered_set<std::uint32_t> wanted(ids.begin(), ids.end());
    for (Object& o : objects_) {
        o.tracked = o.tracked || wanted.contains(o.id);
    }
}

void MapStream::keep_groups() {
    groups_kept_ = true;
    for (Group group = 0; group < sources_.size(); ++group) {
        const auto& objects = sources_[group].objects;
        if (std::any_of(objects.begin(), objects.end(),
                        [&](std::uint32_t i) { return objects_[i].tracked; })) {
            streaming_.pin(group);
        }
    }
}

void MapStream::pin_prototype(const std::string& key) {
    if (const auto it = group_of_.find(key); it != group_of_.end()) {
        streaming_.pin(it->second);
    }
}

void MapStream::stream(Scene& scene, bool whole) {
    load_.clear();
    drop_.clear();
    streaming_.update(scene.camera.eye(), gpu_->bytes(), whole, load_, drop_);
    for (const Group group : drop_) {
        drop_group(group, scene);
    }
    for (const Group group : load_) {
        loader_->request(sources_[group].path);
    }
}

MapStream::StreamStats MapStream::stream_stats() {
    return {streaming_.size(),   streaming_.loaded(), streaming_.loads(), streaming_.drops(),
            gpu_ ? gpu_->bytes() : 0, streaming_.budget,   std::exchange(worst_pump_ms_, 0.0)};
}

void MapStream::pick_scenery(Vec3 origin, Vec3 direction,
                             std::vector<PickHit>& hits) const {
    constexpr float limit = 1e9f;
    pick_grid_.visit(origin, direction, limit, [&](std::size_t index) {
        const Scenery& s = scenery_[index];
        if (!s.prototype || hidden_.contains(s.id) || !render::ray_box(origin, direction, s.box, limit)) {
            return;
        }
        float nearest = limit;
        std::int32_t door = 0;
        // The collision shapes where the prototype has them, else its triangles. An open house's
        // physics box only covers its floor, so test its drawn parts (walls, roof, floor) instead.
        const bool shaped = !s.open_house && !s.prototype->collision.empty();
        if (shaped) {
            const Vec3 position{s.world.m[0][3], s.world.m[1][3], s.world.m[2][3]};
            Mat3 rotation;
            for (int r = 0; r < 3; ++r) {
                for (int c = 0; c < 3; ++c) {
                    rotation.m[r][c] = s.world.m[r][c];
                }
            }
            nearest = ray_shapes(origin, direction, s.prototype->collision, position, rotation, limit);
        }
        const auto* object = placed_object(s.id);
        for (std::size_t p = 0; !shaped && p < s.prototype->parts.size(); ++p) {
            if ((p < s.hidden_parts.size() && s.hidden_parts[p]) ||
                (s.prototype->parts[p].ceiling && roofless_.contains(s.id))) {
                continue; // a child the map leaves off is not there
            }
            const auto& part = s.prototype->parts[p];
            const auto* active = object && p < object->parts.size() ? &object->parts[p] : nullptr;
            if (active ? active->burn_visible : (part.burn_states & 1) != 0) {
                const auto* model = active ? active->model : part.model.get();
                const auto local = p < s.posed.size() && part.scriptable() ? s.posed[p]
                                   : active ? active->door_pose(part.transform) : part.transform;
                const float hit = render::ray_mesh(origin, direction, model->render, s.world * local, nearest);
                if (hit < nearest) {
                    nearest = hit;
                    door = s.open_house ? part.door : 0;
                }
            }
        }
        if (nearest < limit) {
            hits.emplace_back(nearest, s.id, door);
        }
    });
}

std::vector<std::pair<std::uint32_t, Aabb>> MapStream::pick_boxes() const {
    std::vector<std::pair<std::uint32_t, Aabb>> out;
    out.reserve(scenery_.size());
    for (const Scenery& s : scenery_) {
        out.emplace_back(s.id, s.box);
    }
    return out;
}

MapStream::StaticObject MapStream::static_object(std::size_t index) const {
    const Scenery& s = scenery_[index];
    return {s.id, s.prototype ? sources_[s.group].prototype : nullptr, s.world, s.open_house};
}

bool MapStream::pump(Scene& scene, double budget_ms) {
    if (!started_) {
        return false;
    }
    if (!groups_kept_) {
        keep_groups();
    }
    const auto t0 = std::chrono::steady_clock::now();
    const auto spent = [&] {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    };
    scene.instances.set_changes_can_wait(settled_);
    stream(scene, !settled_);
    if (ready_next_ >= ready_.size()) {
        ready_.clear();
        ready_next_ = 0;
        loader_->take_finished(ready_);
    }
    while (ready_next_ < ready_.size()) {
        const std::shared_ptr<const Prototype> loaded = ready_[ready_next_];
        const Prototype& p = *loaded;
        const std::string key = asset_key(p.path);
        const auto found = group_of_.find(key);
        const bool wanted =
            found != group_of_.end() && streaming_.state(found->second) == render::ModelStreaming::State::Coming;
        if (wanted && !streaming_.pinned(found->second) &&
            ((simulated_ && p.movable) || p.status != Prototype::Status::Ok ||
             std::any_of(p.parts.begin(), p.parts.end(), [](const PrototypePart& part) {
                 return part.model->skinned || !part.model->mesh.morph_animations.empty();
             }))) {
            streaming_.pin(found->second);
        }
        const bool droppable = wanted && !streaming_.pinned(found->second);
        if (droppable && !upload(p, budget_ms, t0)) {
            break; // goes on with its next model in the next frame
        }
        ++ready_next_;
        uploaded_parts_ = 0;
        if (p.movable && (simulated_ || spawn_waiting_.contains(key))) {
            movable_[key] = loaded;
        }
        if (auto sw = spawn_waiting_.find(key); sw != spawn_waiting_.end()) {
            const std::vector<std::uint32_t> ids = std::move(sw->second);
            spawn_waiting_.erase(sw);
            for (const auto id : ids) {
                place_spawn(id, p, scene);
            }
        }
        if (!wanted) {
            continue;
        }
        Source& source = sources_[found->second];
        if (droppable && !source.lit && (!p.lights.empty() || p.light_setup)) {
            auto lit = std::make_shared<Prototype>(p);
            for (PrototypePart& part : lit->parts) {
                auto shape = std::make_shared<CpuModel>();
                shape->render.bounds = part.model->render.bounds;
                part.model = std::move(shape);
            }
            source.lit = std::move(lit);
        }
        const Prototype* lit = source.lit ? source.lit.get() : loaded.get();
        const std::uint64_t before = gpu_->bytes();
        for (const std::uint32_t index : source.objects) {
            if (source.placed) {
                return_object(index, p, scene);
            } else {
                place_object(index, loaded, scene, droppable ? lit : nullptr);
                ++placed_;
            }
        }
        source.placed = true;
        source.prototype = loaded;
        // As if nothing shared its models: what dropping it frees at most.
        std::uint64_t bytes = 0;
        if (droppable) {
            for (const PrototypePart& part : p.parts) {
                bytes += GpuAssets::bytes_of(*part.model);
                for (const auto& texture : part.model->textures) {
                    bytes += texture && texture->pixels ? 2 * texture->pixels->kept_bytes() : 0;
                }
            }
        } else {
            bytes = gpu_->bytes() - before;
        }
        streaming_.finished(found->second, bytes);
        if (budget_ms > 0 && spent() > budget_ms) {
            break;
        }
    }
    if (!settled_ && ready_next_ >= ready_.size() && streaming_.settled()) {
        settled_ = true;
        streaming_.in_flight = 16; // few enough that they are still wanted when they arrive
        loader_->set_streaming(!streaming_.complete());
    }
    scene.instances.set_changes_can_wait(false);
    worst_pump_ms_ = std::max(worst_pump_ms_, spent());
    return done();
}

bool MapStream::upload(const Prototype& p, double budget_ms, std::chrono::steady_clock::time_point since) {
    // One use per part, given back in drop_group().
    while (uploaded_parts_ < p.parts.size()) {
        if (budget_ms > 0 &&
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - since).count() > budget_ms) {
            return false;
        }
        gpu_->acquire(*p.parts[uploaded_parts_++].model);
    }
    return true;
}

// `lit`: the prototype's lights without its models if it may be dropped (then its models are
// acquired), else null.
void MapStream::place_object(std::uint32_t index, const std::shared_ptr<const Prototype>& loaded, Scene& scene,
                             const Prototype* lit) {
    const Prototype& p = *loaded;
    Placement& placement = placements_[index];
    const Object& obj = objects_[index];
    if (spawn_key_.contains(obj.id)) return; // it has another prototype by now (spawn)
    const Mat4 world = render::affine(obj.rotation, obj.position);
    note_particles(obj.id, p, obj.children);
    PlacedObject* mover = nullptr; // tracked, mover or not
    if (obj.tracked && p.status != Prototype::Status::NoModel) {
        mover = &tracked_.emplace_back();
        placed_index_[obj.id] = tracked_.size() - 1;
        mover->map_id = obj.id;
        mover->index = index;
        mover->mover = obj.mover;
        mover->world = world;
        mover->prototype = &p;
    }
    if (p.status == Prototype::Status::Broken) {
        // A box where the map says the object is.
        const GpuModel box = gpu_->placeholder(obj.bounds);
        const auto id =
            scene.instances.add(box.mesh, box.local, box.bounds, 0,
                                obj.mover ? render::Mobility::Dynamic : render::Mobility::Static);
        if (mover) {
            mover->parts.push_back({id, render::inverse_rigid(world) * box.local});
        }
        ++placeholders_;
    } else if (p.status == Prototype::Status::Ok) {
        // Children the map leaves off (KH's closed hydrants: no open lid).
        const auto kind = obj.person ? model::MapObjectKind::Person : model::MapObjectKind::Object;
        std::vector<bool> hidden = children_left_off(p, kind, obj.children);
        // Named controls in open houses get their own placement for picking.
        const auto& controls = obj.separate_controls;
        for (std::size_t i = 0; i < p.parts.size(); ++i) {
            if (p.parts[i].child >= 0 &&
                std::find(controls.begin(), controls.end(), p.parts[i].child) != controls.end()) {
                hidden.resize(p.parts.size(), false);
                hidden[i] = true;
            }
        }
        const auto first = scene.place(*gpu_, p, world, obj.mover, mover ? &mover->parts : nullptr, &hidden,
                                       lit != nullptr);
        placement.first = first.value_or(0);
        placement.parts = first ? static_cast<std::uint32_t>(p.parts.size()) : 0;
        Stationary* fixed = obj.mover ? nullptr : &stationary_[obj.id];
        if (fixed) {
            fixed->world = world;
            fixed->prototype = &p;
            fixed->first = first;
            fixed->parts = placement.parts;
            if (std::ranges::any_of(p.parts, &PrototypePart::scriptable)) {
                fixed->parent_off = hidden;
                for (std::size_t i = 0; i < p.parts.size(); ++i) {
                    if (!p.parts[i].initially_visible()) {
                        hidden.resize(p.parts.size(), false);
                        hidden[i] = true;
                    }
                }
            }
            if (!mover && (!p.lights.empty() || p.light_setup))
                fixed->lamp = lit_.size();
        }
        if (!mover && (!p.lights.empty() || p.light_setup)) {
            lit_.push_back({lit ? lit : &p, world, obj.mover, placement.first});
        }
        // The stored rotation is checked against the stored world bounds
        // both ways round, to report which convention fits (docs/formats/e4m.md).
        Aabb local = kEmpty;
        for (const auto& part : p.parts) {
            local = merge(local, transform_bounds(part.model->render.bounds, part.transform));
        }
        const Aabb shape = transform_bounds(local, world);
        if (fixed && shape.max.z - shape.min.z > 40.0f) {
            fixed->scenery = scenery_.size();
            placement.scenery = static_cast<std::uint32_t>(scenery_.size());
            const auto cell = pick_grid_.add(scenery_.size(), shape);
            scenery_.push_back({shape, world, &p, obj.id, std::move(hidden), obj.open_house, local, cell, obj.group});
        }
        const float size = render::length(obj.bounds.max - obj.bounds.min);
        if (size > 1) {
            const float tolerance = 2 + size * 0.02f;
            const bool rows = box_distance(transform_bounds(local, world), obj.bounds) < tolerance;
            const bool columns =
                box_distance(
                    transform_bounds(local, render::affine(transposed(obj.rotation), obj.position)),
                    obj.bounds) < tolerance;
            // Only objects where the two readings differ tell them apart.
            checked_ += rows != columns;
            fits_rows_ += rows && !columns;
            fits_columns_ += columns && !rows;
        }
    }
    if (const auto late = late_.find(obj.id); late != late_.end()) {
        const Late change = std::move(late->second);
        late_.erase(late);
        if (change.world) {
            move_scenery(scene, obj.id, *change.world);
        }
        switch_scenery_children(scene, obj.id, change.on, change.off);
    }
}

void MapStream::note_particles(std::uint32_t id, const Prototype& p, const std::vector<std::uint32_t>& children) {
    if (p.particles.empty()) {
        particles_.erase(id);
        return;
    }
    ParticleObject o;
    for (const PrototypeParticles& e : p.particles) {
        o.on.push_back(e.child < 0 || e.child_instantiated ||
                       std::ranges::find(children, static_cast<std::uint32_t>(e.child)) != children.end());
    }
    o.particles = p.particles;
    particles_[id] = std::move(o);
}

void MapStream::return_object(std::uint32_t index, const Prototype& p, Scene& scene) {
    const Placement& placement = placements_[index];
    const std::uint32_t id = objects_[index].id;
    if (placement.parts != p.parts.size()) {
        return; // its file changed meanwhile
    }
    if (const auto fixed = stationary_.find(id); fixed != stationary_.end()) {
        fixed->second.prototype = &p;
    }
    if (placement.scenery < scenery_.size()) {
        scenery_[placement.scenery].prototype = &p;
    }
    for (std::uint32_t i = 0; i < placement.parts; ++i) {
        const GpuModel& g = gpu_->held(*p.parts[i].model);
        if (!g.placeholder) {
            scene.ray_register(g.mesh, p.parts[i].model);
        }
        scene.instances.unpark(placement.first + i, g.mesh);
    }
    if (const auto late = late_.find(id); late != late_.end()) {
        const Late change = std::move(late->second);
        late_.erase(late);
        if (change.world) {
            move_scenery(scene, id, *change.world);
        }
        switch_scenery_children(scene, id, change.on, change.off);
    }
}

void MapStream::drop_group(Group group, Scene& scene) {
    Source& source = sources_[group];
    const std::shared_ptr<const Prototype> prototype = std::move(source.prototype);
    if (!prototype) {
        return;
    }
    for (const std::uint32_t index : source.objects) {
        const Placement& placement = placements_[index];
        for (std::uint32_t i = 0; i < placement.parts; ++i) {
            scene.instances.park(placement.first + i);
        }
        if (const auto fixed = stationary_.find(objects_[index].id); fixed != stationary_.end()) {
            fixed->second.prototype = nullptr;
        }
        if (placement.scenery < scenery_.size()) {
            scenery_[placement.scenery].prototype = nullptr;
        }
    }
    GpuAssets::Freed freed;
    for (const PrototypePart& part : prototype->parts) {
        gpu_->release(*part.model, freed);
    }
    for (const std::uint32_t mesh : freed.meshes) {
        scene.ray_models.erase(mesh);
    }
    for (const CpuTexture* texture : freed.textures) {
        loader_->forget(*texture);
    }
    for (const CpuModel* model : freed.models) {
        loader_->forget(*model);
    }
    loader_->forget(*prototype);
    // Giving large blocks back to the system takes time: not on this thread.
    loader_->run([last = prototype] {});
}

Mat4 Scene::Part::door_pose(const Mat4& rest) const {
    return door_phase > 0 && tracks ? tracks->front().sample(door_phase) * rest : rest;
}

std::optional<Vec4> MapStream::object_sphere(const Scene& scene, std::uint32_t id) const {
    std::optional<Vec4> all;
    const auto include = [&](render::InstanceSet::Id part) {
        const Vec4 s = scene.instances.sphere(part);
        if (!all) {
            all = s;
            return;
        }
        const float x = s.x - all->x, y = s.y - all->y, z = s.z - all->z;
        all->w = std::max(all->w, std::sqrt(x * x + y * y + z * z) + s.w);
    };
    if (const auto* placed = placed_object(id)) {
        for (const auto& part : placed->parts) {
            include(part.id);
        }
    } else if (const auto it = stationary_.find(id); it != stationary_.end() && it->second.first) {
        for (std::uint32_t i = 0; i < it->second.parts; ++i) {
            include(*it->second.first + i);
        }
    }
    return all;
}

void MapStream::pose_object(drivers::Renderer& renderer, Scene& scene, const sim::ChildStates& states,
                            double elapsed) {
    if (!loader_) return;
    const auto id = states.id.value;
    const auto& animation = states.animation;
    const auto& rotor = loader_->compat().rotor_animations;
    const auto pose = [&](render::InstanceSet::Id instance, const auto& part, bool initially_on) {
        const auto& model = *part.model;
        if (model.mesh.morph_animations.empty()) return;
        // A roll-off truck can carry a dozen alternative container meshes. Pose
        // only the enabled ones, including a container switched on this frame.
        if (part.child >= 0 && std::ranges::find(states.on, part.child) == states.on.end() &&
            (!initially_on || std::ranges::find(states.off, part.child) != states.off.end())) return;
        if (!render::follows_object_animation(model.mesh, !part.attachment.empty(), rotor, part.child)) return;
        for (const auto& clip : model.mesh.morph_animations) {
            if (clip.keys.empty() || !same_name(clip.name, animation)) continue;
            const bool loop = same_name(animation, rotor.loop);
            const double duration = render::morph_duration_ms(clip) -
                                    (loop ? 0 : clip.keys.back().duration_ms);
            const double phase = duration > 0 ? elapsed * 1000 / duration : 0;
            scene.morph_pose(renderer, *gpu_, instance, model, clip, phase, loop);
            return;
        }
        scene.instances.set_mesh(instance, gpu_->held(model).mesh);
        scene.release_pose(renderer, instance);
    };
    if (const auto* placed = placed_object(id)) {
        for (const auto& part : placed->parts) {
            if (part.morph_assets) pose(part.id, part, part.child_on);
        }
    } else if (const auto it = stationary_.find(id);
               it != stationary_.end() && it->second.first && it->second.prototype) {
        const auto& fixed = it->second;
        const auto& parts = fixed.prototype->parts;
        for (std::size_t i = 0; i < parts.size(); ++i) {
            const auto& part = parts[i];
            if (part.model)
                pose(*fixed.first + static_cast<render::InstanceSet::Id>(i), part,
                     i >= fixed.parent_off.size() || !fixed.parent_off[i]);
        }
    }
}

void MapStream::pose_door(Scene& scene, std::uint32_t id, const std::string& channel, float phase) {
    const auto it = placed_index_.find(id);
    if (it == placed_index_.end()) return;
    auto& placed = tracked_[it->second];
    for (auto& part : placed.parts) {
        if (part.door_phase == phase || !part.tracks || part.tracks->front().channel != channel) continue;
        part.door_phase = phase;
        if (!hidden_.contains(id))
            scene.instances.set_transform(part.id, placed.world * part.door_pose(part.offset));
    }
}

void MapStream::dent_object(Scene& scene, std::uint32_t id, std::span<const render::Dent> dents) {
    const auto it = placed_index_.find(id);
    if (it == placed_index_.end()) return;
    for (const auto& part : tracked_[it->second].parts) {
        scene.set_dents(*renderer_, *gpu_, part, dents);
    }
}

bool mesh_children_visible(const PrototypePart& part, std::span<const std::int32_t> on,
                           std::span<const std::int32_t> off) {
    const auto visible = [&](const model::MeshChild& node) {
        return !node.id || (node.enabled ? std::ranges::find(off, node.id) == off.end()
                                         : std::ranges::find(on, node.id) != on.end());
    };
    return visible(part.mesh_child) && std::ranges::all_of(part.mounts, visible);
}

static Mat4 node_pose(const model::MeshChild& node, std::span<const sim::ChildTransform> transforms,
                      const Mat4& rest) {
    if (!node.id || transforms.empty())
        return rest;
    const auto it = std::ranges::lower_bound(transforms, node.id, {}, &sim::ChildTransform::id);
    if (it == transforms.end() || it->id != node.id)
        return rest;
    const Vec3 r = it->rotation * kDegrees;
    const auto rotation = render::axis_angle({0, 0, 1}, r.z) * render::axis_angle({0, 1, 0}, r.y) *
                          render::axis_angle({1, 0, 0}, r.x);
    return render::matrix_from(rotation, node.origin + it->offset) * render::translation(node.origin * -1.f) *
           rest;
}

Mat4 mesh_child_pose(const PrototypePart& part, std::span<const sim::ChildTransform> transforms,
                     const Mat4& rest) {
    auto local = node_pose(part.mesh_child, transforms, rest);
    for (const auto& mount : part.mounts)
        local = node_pose(mount, transforms, local);
    return local;
}

void MapStream::switch_scenery_children(Scene& scene, std::uint32_t id, std::span<const std::int32_t> on,
                                         std::span<const std::int32_t> off,
                                         std::span<const sim::ChildTransform> transforms) {
    const auto it = stationary_.find(id);
    if (!complete() && (it == stationary_.end() || !it->second.prototype)) { // not loaded: later
        Late& late = late_[id];
        const auto add = [](std::span<const std::int32_t> from, std::vector<std::int32_t>& to,
                            std::vector<std::int32_t>& other) {
            for (const std::int32_t child : from) {
                std::erase(other, child);
                if (std::ranges::find(to, child) == to.end()) {
                    to.push_back(child);
                }
            }
        };
        add(on, late.on, late.off);
        add(off, late.off, late.on);
        return;
    }
    if (it == stationary_.end() || !it->second.first) return;
    const auto& fixed = it->second;
    const auto& parts = fixed.prototype->parts;
    const auto* placed = placed_object(id);
    const auto burn = placed ? placed->burnt : 0;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const auto& part = parts[i];
        if (part.child < 0 && !part.scriptable())
            continue;
        const bool parent_on = part.child >= 0 && std::ranges::find(on, part.child) != on.end();
        const bool parent_off = part.child >= 0 && std::ranges::find(off, part.child) != off.end();
        if (!part.scriptable() && !parent_on && !parent_off)
            continue;
        const bool initial = i >= fixed.parent_off.size() || !fixed.parent_off[i];
        const bool enabled = (parent_on || (initial && !parent_off)) &&
                             mesh_children_visible(part, on, off);
        // Scene::place assigns contiguous IDs, even for unnamed scenery.
        const auto instance = *fixed.first + static_cast<render::InstanceSet::Id>(i);
        scene.instances.set_visible(instance, enabled && (part.burn_states & (1u << burn)));
        const auto moved = [&](const model::MeshChild& node) {
            return node.id && std::ranges::binary_search(transforms, node.id, {}, &sim::ChildTransform::id);
        };
        if (enabled && (moved(part.mesh_child) || std::ranges::any_of(part.mounts, moved)) &&
            !hidden_.contains(id) && !(part.ceiling && roofless_.contains(id))) {
            const Mat4 rest = placed && i < placed->parts.size() ? placed->parts[i].door_pose(part.transform)
                                                                 : part.transform;
            const Mat4 local = mesh_child_pose(part, transforms, rest);
            // Avoid repeatedly invalidating cached shadows of a stationary part.
            const auto pose = fixed.world * local * gpu_->held(*part.model).local;
            const auto current = scene.instances.drawable(instance);
            bool same = current.has_value();
            for (std::size_t row = 0; same && row < 3; ++row) {
                same = std::ranges::equal(current->gpu.rows[row], pose.m[row]);
            }
            if (!same)
                scene.instances.set_transform(instance, pose);
            if (fixed.scenery) {
                auto& s = scenery_[*fixed.scenery];
                if (s.posed.empty()) {
                    s.posed.reserve(parts.size());
                    for (const auto& sibling : parts)
                        s.posed.push_back(sibling.transform);
                }
                if (s.posed[i] != local) {
                    s.posed[i] = local;
                    s.local = merge(s.local, transform_bounds(part.model->render.bounds, local));
                    s.box = transform_bounds(s.local, s.world);
                    pick_grid_.expand(s.cell, s.box);
                }
            }
        }
        if (fixed.scenery) {
            auto& hidden = scenery_[*fixed.scenery].hidden_parts;
            if (hidden.empty()) hidden.resize(parts.size(), false);
            hidden[i] = !enabled;
        }
    }
}

void MapStream::move_scenery(Scene& scene, std::uint32_t id, const Mat4& world) {
    auto it = stationary_.find(id);
    if (!complete() && (it == stationary_.end() || !it->second.prototype)) {
        late_[id].world = world;
        return;
    }
    if (it == stationary_.end() || it->second.world == world) return;
    Stationary& fixed = it->second;
    fixed.world = world;
    if (fixed.scenery) {
        auto& s = scenery_[*fixed.scenery];
        s.world = world;
        s.box = transform_bounds(s.local, world);
        pick_grid_.expand(s.cell, s.box);
    }
    if (fixed.lamp) lit_[*fixed.lamp].world = world;
    if (auto slot = placed_index_.find(id); slot != placed_index_.end()) {
        auto& placed = tracked_[slot->second];
        placed.world = world;
        for (std::size_t i = 0; i < placed.parts.size(); ++i) {
            const auto& part = placed.parts[i];
            if (!hidden_.contains(id) && !(roofless_.contains(id) && placed.prototype->parts[i].ceiling)) {
                scene.instances.set_transform(part.id, world * part.door_pose(part.offset));
            }
        }
    } else if (fixed.first) {
        // Scene::place adds one contiguous run of instance IDs even for unnamed scenery.
        auto instance = *fixed.first;
        for (const auto& part : fixed.prototype->parts) {
            scene.instances.set_transform(instance++, world * part.transform * gpu_->held(*part.model).local);
        }
    }
}

void MapStream::spawn(std::uint32_t id, const std::string& prototype, Scene& scene) {
    if (!started_ || spawn_key_.contains(id)) {
        return;
    }
    const std::string key = asset_key(prototype);
    spawn_key_.emplace(id, key);
    if (const auto it = movable_.find(key); it != movable_.end()) {
        place_spawn(id, *it->second, scene);
        return;
    }
    auto& list = spawn_waiting_[key];
    const auto group = group_of_.find(key);
    if (list.empty() &&
        (group == group_of_.end() || streaming_.state(group->second) != render::ModelStreaming::State::Coming)) {
        loader_->request(prototype); // what the map asked for brings the others
    }
    list.push_back(id);
}

void MapStream::place_spawn(std::uint32_t id, const Prototype& p, Scene& scene) {
    const auto key = spawn_key_.find(id);
    if (key == spawn_key_.end()) {
        return; // dropped while its prototype loaded
    }
    if (const auto before = placed_index_.find(id); before != placed_index_.end()) {
        // The map placed it and a script gave it another prototype: the old look goes for good.
        PlacedObject& old = tracked_[before->second];
        for (const auto& part : old.parts) {
            if (part.morph_assets) {
                scene.instances.set_mesh(part.id, gpu_->model(*part.model).mesh);
                scene.release_pose(*renderer_, part.id);
            }
            scene.instances.set_transform(part.id, render::translation({0, 0, -1e7f}));
        }
        old = {};
        free_spawns_.push_back(before->second);
        placed_index_.erase(before);
    }
    std::size_t slot = tracked_.size();
    if (free_spawns_.empty()) {
        tracked_.emplace_back();
    } else {
        slot = free_spawns_.back();
        free_spawns_.pop_back();
    }
    PlacedObject& o = tracked_[slot];
    o.map_id = id;
    o.mover = true;
    o.prototype = &p;
    note_particles(id, p, {});
    auto& pool = spawn_pool_[key->second];
    if (!pool.empty()) {
        o.parts = std::move(pool.back());
        pool.pop_back();
    } else if (p.status == Prototype::Status::Ok) {
        scene.place(*gpu_, p, Mat4{}, true, &o.parts);
    }
    placed_index_[id] = slot;
}

void MapStream::show_burnt(const PlacedObject& object, std::uint8_t stage, Scene& scene) {
    PlacedObject& o = tracked_[static_cast<std::size_t>(&object - tracked_.data())];
    if (!o.prototype || o.parts.size() != o.prototype->parts.size()) {
        return; // a placeholder
    }
    if (stage && stage == o.burnt) {
        return;
    }
    for (std::size_t i = 0; i < o.parts.size(); ++i) {
        const PrototypePart& part = o.prototype->parts[i];
        for (const std::string* path : {&part.half_burnt, &part.full_burnt}) {
            if (!path->empty() && burnt_requested_.insert(*path).second) {
                loader_->request(*path);
            }
        }
        if (stage == o.burnt) {
            continue;
        }
        const std::string& path = stage >= 2 && !part.full_burnt.empty() ? part.full_burnt : part.half_burnt;
        std::shared_ptr<const CpuModel> source = part.model;
        if (stage > 0 && !path.empty()) {
            const auto burnt = loader_->prototype(path); // cached; the model lives as long as the loader
            if (burnt && burnt->status == Prototype::Status::Ok && !burnt->parts.empty()) {
                source = burnt->parts.front().model;
            }
        }
        const CpuModel* model = source.get();
        auto& placed = o.parts[i];
        placed.burn_visible = (part.burn_states & (1u << stage)) != 0;
        scene.instances.set_visible(placed.id,
                                    placed.child_on && part.initially_visible() && placed.burn_visible);
        if (placed.model != model) {
            const GpuModel& g = gpu_->model(*model);
            if (!g.placeholder) {
                scene.instances.replace_geometry(placed.id, g.mesh, g.bounds);
                scene.release_pose(*renderer_, placed.id);
                placed.morph_assets = model->mesh.morph_animations.empty() ? nullptr : gpu_;
                // A rigid vehicle part keeps its tag (see place()).
                const bool tagged = o.prototype->vehicle && !model->skinned;
                scene.instances.set_bone_base(placed.id, tagged ? render::kRigidVehicle : g.bone_base);
                placed.model = model;
                scene.ray_register(g.mesh, source);
            }
        }
        scene.instances.set_burn_stage(placed.id, placed.model == part.model.get() ? stage : 0);
    }
    o.burnt = stage;
}

void MapStream::despawn(std::uint32_t id, Scene& scene) {
    const auto key = spawn_key_.find(id);
    if (key == spawn_key_.end()) {
        return;
    }
    if (const auto e = placed_index_.find(id); e != placed_index_.end()) {
        PlacedObject& o = tracked_[e->second];
        show_burnt(o, 0, scene);                                // the parts are reused for an intact one
        const Mat4 hidden = render::translation({0, 0, -1e7f}); // far below the map: culled
        for (const auto& part : o.parts) {
            scene.set_dents(*renderer_, *gpu_, part, {});
            if (part.morph_assets) {
                scene.instances.set_mesh(part.id, gpu_->model(*part.model).mesh);
                scene.release_pose(*renderer_, part.id);
            }
            scene.instances.set_burn(part.id, 0); // the next owner starts intact
            scene.instances.set_transform(part.id, hidden);
        }
        spawn_pool_[key->second].push_back(std::move(o.parts));
        o = {};
        free_spawns_.push_back(e->second);
        placed_index_.erase(e);
    } else if (auto w = spawn_waiting_.find(key->second); w != spawn_waiting_.end()) {
        std::erase(w->second, id);
    }
    spawn_key_.erase(key);
    particles_.erase(id);
}

std::optional<Scene::Part> MapStream::take_attachment(const std::string& prototype, Scene& scene) {
    if (!started_) {
        return std::nullopt;
    }
    const std::string key = asset_key(prototype);
    if (auto& pool = attachment_pool_[key]; !pool.empty()) {
        Scene::Part p = pool.back();
        pool.pop_back();
        return p;
    }
    auto [it, fresh] = attachment_protos_.try_emplace(key);
    if (fresh) {
        pin_prototype(key);
        it->second = attachment_prototype(prototype);
    }
    const Prototype* p = it->second.get();
    if (!p || p->status != Prototype::Status::Ok || p->parts.empty()) {
        return std::nullopt;
    }
    std::vector<Scene::Part> parts;
    Prototype one = *p;
    one.parts.resize(1);
    scene.place(*gpu_, one, render::translation({0, 0, -1e7f}), true, &parts);
    if (parts.empty()) {
        return std::nullopt;
    }
    return parts.front();
}

std::shared_ptr<const Prototype> MapStream::attachment_prototype(const std::string& path) const {
    const std::string folded = vfs::fold_case(path);
    if (!folded.ends_with(".v3o")) {
        return loader_->prototype(path);
    }
    std::string full = path;
    const auto parsed = vfs::parse(path);
    if (parsed.device.empty()) {
        full = vfs::fold_case(parsed.path).starts_with("models/") ? "mod:" + parsed.path
                                                                  : "mod:Models/Objects/" + parsed.path;
    }
    auto model = loader_->model(full);
    if (!model) {
        return nullptr;
    }
    auto p = std::make_shared<Prototype>();
    p->path = full;
    p->movable = true;
    p->parts.push_back({std::move(model), Mat4::identity()});
    return p;
}

void MapStream::give_back_attachment(const std::string& prototype, Scene::Part part, Scene& scene) {
    if (part.morph_assets && scene.animated_meshes.contains(part.id)) {
        scene.instances.set_mesh(part.id, part.morph_assets->held(*part.model).mesh);
        scene.release_pose(*renderer_, part.id);
    }
    scene.instances.set_transform(part.id, render::translation({0, 0, -1e7f}));
    attachment_pool_[asset_key(prototype)].push_back(part);
}

void MapStream::finish(Scene& scene) const {
    scene.notes.push_back("placed " + std::to_string(placed_) + " objects (" + std::to_string(placeholders_) +
                          " as placeholder boxes)");
    if (!streaming_.complete()) {
        scene.notes.push_back("model streaming: " + std::to_string(streaming_.loaded()) + " of " +
                              std::to_string(streaming_.size()) + " prototypes loaded, " +
                              std::to_string(gpu_->bytes() >> 20) + " of " +
                              std::to_string(streaming_.budget >> 20) + " MB");
    }
    scene.notes.push_back("rotation check: of " + std::to_string(checked_) +
                          " objects whose stored bounds fit only one reading of the rotation, " +
                          std::to_string(fits_rows_) + " fit it as rows, " + std::to_string(fits_columns_) +
                          " as columns");
}

} // namespace oe::viewer
