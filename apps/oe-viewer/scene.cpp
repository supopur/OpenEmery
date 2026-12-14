#include "scene.hpp"

#include "oe/codec/legacy/e4m.hpp"
#include "oe/render/animation.hpp"
#include "oe/render/math.hpp"
#include "oe/render/terrain.hpp"
#include "oe/render/texture_decode.hpp"
#include "oe/vfs/path.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace oe::viewer {
namespace {

using render::operator*;
using render::operator+;
using render::operator-;

constexpr float kDegrees = std::numbers::pi_v<float> / 180.0f;

Aabb transform_bounds(const Aabb& b, const Mat4& m) {
    Aabb out{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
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

constexpr Aabb kEmpty{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};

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
    const Vec3 center = (b.min + b.max) * 0.5f;
    const float radius = std::max(1.0f, render::length(b.max - b.min) * 0.5f);
    scene.camera.target = center;
    scene.camera.yaw = 35 * kDegrees;
    scene.camera.pitch = 20 * kDegrees;
    scene.camera.distance = radius / std::sin(scene.camera.vertical_fov * 0.5f);
    scene.zoom_min = radius * 0.05f;
    scene.zoom_max = radius * 50;
}

} // namespace

std::size_t Scene::instance_count() const {
    std::size_t n = 0;
    for (const auto& [mesh, list] : instances_) {
        n += list.size();
    }
    return n;
}

void Scene::animate(const Model* model, const std::vector<const model::SkeletalAnimationSet*>& sets,
                    const std::string& clip) {
    animated_ = model;
    clips_.clear();
    current_ = 0;
    vertices_ = model->render.vertices;
    if (model->skinned) {
        bind_local_.assign(model->mesh.bones.size(), Mat4{});
        bool have_bind = false;
        for (const auto* set : sets) {
            for (const auto& c : set->clips) {
                auto tracks = render::match_tracks(model->mesh.bones, c);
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
            notes.push_back("no animation fits the skeleton of " + model->path);
        }
    } else {
        for (const auto& m : model->mesh.morph_animations) {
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
        std::vector<Mat4> local = bind_local_;
        render::sample_clip(*c.skeletal, c.tracks, d > 0 ? std::fmod(time_ms, d) : 0.0, local);
        const auto world = render::bone_world_transforms(animated_->mesh.bones, local);
        render::skin(animated_->mesh, world, vertices_);
    } else if (c.morph) {
        render::apply_morph(animated_->mesh, *c.morph, time_ms, vertices_);
    }
    renderer.update_vertices(animated_->gpu_mesh, vertices_);
}

void Scene::control(const drivers::InputFrame& in, float dt) {
    using drivers::Key;
    if (in.left_button) {
        camera.yaw += in.mouse_dx * 0.005f;
        camera.pitch = std::clamp(camera.pitch + in.mouse_dy * 0.005f, -1.5f, 1.5f);
    }
    const float pan = camera.distance * 0.0015f;
    if (in.right_button || in.middle_button) {
        camera.pan(-in.mouse_dx * pan, in.mouse_dy * pan);
    }
    const float speed = camera.distance * (in.is_held(Key::Shift) ? 2.5f : 0.8f) * dt;
    camera.pan(
        ((in.is_held(Key::D) || in.is_held(Key::Right)) - (in.is_held(Key::A) || in.is_held(Key::Left))) *
            speed,
        ((in.is_held(Key::W) || in.is_held(Key::Up)) - (in.is_held(Key::S) || in.is_held(Key::Down))) *
            speed);
    camera.yaw += static_cast<float>(in.is_held(Key::E) - in.is_held(Key::Q)) * 1.5f * dt;
    float zoom = in.wheel;
    zoom += static_cast<float>((in.is_held(Key::R) || in.is_held(Key::PageUp)) -
                               (in.is_held(Key::F) || in.is_held(Key::PageDown))) *
            4 * dt;
    camera.distance = std::clamp(camera.distance * std::pow(0.88f, zoom), zoom_min, zoom_max);
}

render::FrameParams Scene::frame(float aspect) const {
    render::FrameParams p = lighting;
    p.view = camera.view();
    p.projection = camera.projection(aspect);
    p.eye = camera.eye();
    return p;
}

std::span<const drivers::DrawBatch> Scene::batches() {
    batches_.clear();
    for (const auto& [mesh, list] : instances_) {
        batches_.push_back({mesh, list});
    }
    return batches_;
}

void Scene::apply_camera_option(const ViewOptions& view) {
    if (!view.camera) {
        return;
    }
    const auto& v = *view.camera;
    camera.target = {v[0], v[1], v[2]};
    camera.yaw = v[3] * kDegrees;
    camera.pitch = v[4] * kDegrees;
    camera.distance = v[5];
}

Result<void> load_model_view(Assets& assets, const std::string& path, const ViewOptions& view, Scene& scene) {
    std::vector<PrototypePart> parts;
    if (vfs::fold_case(path).ends_with(".e4p")) {
        parts = assets.prototype(path);
    } else if (const Model* m = assets.model(path)) {
        parts.push_back({m, Mat4{}});
    }
    if (parts.empty()) {
        return make_error(assets.warnings.empty() ? "nothing to show" : assets.warnings.back());
    }
    // The main model is animated if it can be: load a dynamic copy of it.
    const Model* main = parts.front().model;
    const Model* animated = nullptr;
    if (main->skinned || !main->mesh.morph_animations.empty()) {
        animated = assets.model(main->path, true);
    }
    Aabb bounds = kEmpty;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const Model* m = i == 0 && animated ? animated : parts[i].model;
        scene.add_instance(m->gpu_mesh, parts[i].transform);
        bounds = merge(bounds, transform_bounds(m->mesh.bounds, parts[i].transform));
    }
    if (animated) {
        scene.animate(animated, assets.animations_for(*animated), view.clip);
    }
    frame_bounds(scene, bounds);
    scene.apply_camera_option(view);
    return {};
}

Result<void> load_map(Assets& assets, drivers::Renderer& renderer, const std::string& path,
                      const ViewOptions& view, Scene& scene) {
    auto data = assets.read(path);
    if (!data) {
        return make_error("not found");
    }
    auto map = codec::legacy::read_e4m(*data);
    if (!map) {
        return map.error();
    }

    // Terrain, one chunk per floor texture tile.
    auto terrain = render::build_terrain(map->terrain, 16);
    if (!terrain) {
        return make_error("the terrain cannot be split into 16 x 16 chunks");
    }
    if (auto eft_data = assets.read(map->floor_texture)) {
        if (auto eft = codec::legacy::read_eft(*eft_data)) {
            std::vector<std::uint32_t> tiles;
            for (const auto& tile : eft->tiles) {
                // Decoded so that the GPU can build mipmaps (the file has none).
                auto handle = renderer.create_texture(render::decode_texture(tile));
                tiles.push_back(handle ? *handle : render::kNoTexture);
            }
            for (std::size_t c = 0; c < eft->chunk_tiles.size() && c < terrain->materials.size(); ++c) {
                const std::int32_t t = eft->chunk_tiles[c];
                if (t >= 0 && static_cast<std::size_t>(t) < tiles.size()) {
                    terrain->materials[c].texture = tiles[static_cast<std::size_t>(t)];
                }
            }
        } else {
            scene.notes.push_back(map->floor_texture + ": " + eft.error().message);
        }
    } else {
        scene.notes.push_back("floor texture not found: " + map->floor_texture);
    }
    auto terrain_mesh = renderer.create_mesh(*terrain);
    if (!terrain_mesh) {
        return terrain_mesh.error();
    }
    scene.add_instance(*terrain_mesh, Mat4{});

    // Placed objects. The stored rotation is checked against the stored world
    // bounds both ways round, to report which convention fits (docs/formats/e4m.md).
    std::size_t checked = 0, fits_rows = 0, fits_columns = 0;
    for (const auto& obj : map->objects) {
        const auto& parts = assets.prototype(obj.prototype);
        if (parts.empty()) {
            continue;
        }
        const Mat4 world = render::affine(obj.rotation, obj.position);
        Aabb local = kEmpty;
        for (const auto& part : parts) {
            scene.add_instance(part.model->gpu_mesh, world * part.transform);
            local = merge(local, transform_bounds(part.model->render.bounds, part.transform));
        }
        const float size = render::length(obj.bounds.max - obj.bounds.min);
        if (size > 1) {
            const float tolerance = 2 + size * 0.02f;
            const bool rows = box_distance(transform_bounds(local, world), obj.bounds) < tolerance;
            const bool columns =
                box_distance(transform_bounds(local, render::affine(transposed(obj.rotation), obj.position)),
                             obj.bounds) < tolerance;
            // Only objects where the two readings differ tell them apart.
            checked += rows != columns;
            fits_rows += rows && !columns;
            fits_columns += columns && !rows;
        }
    }
    scene.notes.push_back("rotation check: of " + std::to_string(checked) +
                          " objects whose stored bounds fit only one reading of the rotation, " +
                          std::to_string(fits_rows) + " fit it as rows, " + std::to_string(fits_columns) +
                          " as columns");

    // Start above the middle of the map, looking north at an angle like the game's camera.
    const auto& t = map->terrain;
    const float cx = t.origin.x + static_cast<float>(t.width - 1) * t.spacing * 0.5f;
    const float cy = t.origin.y + static_cast<float>(t.height - 1) * t.spacing * 0.5f;
    scene.camera.target = {cx, cy, render::terrain_height(t, cx, cy).value_or(0)};
    scene.camera.yaw = 0;
    scene.camera.pitch = 50 * kDegrees;
    scene.camera.distance = 6000;
    scene.zoom_min = 50;
    scene.zoom_max = 60000;
    scene.lighting.fog_start = 30000;
    scene.lighting.fog_end = 80000;
    scene.apply_camera_option(view);
    return {};
}

} // namespace oe::viewer
