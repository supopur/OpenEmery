#include "roof_view.hpp"

#include "scene_parts.hpp"

#include "oe/render/math.hpp"
#include "oe/render/removed_part.hpp"
#include "oe/render/roof_cut.hpp"

#include <algorithm>

namespace oe::viewer {

using render::operator*;
using render::operator-;

namespace {

const Mat4 kAway = render::translation({0, 0, -1e7f}); // far below the map: culled
constexpr float kFar = 1e30f;
constexpr Aabb kNothing{{kFar, kFar, kFar}, {-kFar, -kFar, -kFar}};

void include(Aabb& box, const Aabb& of, const Mat4& m) {
    for (int c = 0; c < 8; ++c) {
        const Vec3 p = render::transform_point(
            m, {(c & 1) ? of.max.x : of.min.x, (c & 2) ? of.max.y : of.min.y, (c & 4) ? of.max.z : of.min.z});
        box.min = {std::min(box.min.x, p.x), std::min(box.min.y, p.y), std::min(box.min.z, p.z)};
        box.max = {std::max(box.max.x, p.x), std::max(box.max.y, p.y), std::max(box.max.z, p.z)};
    }
}

} // namespace

void RoofCuts::prepare(drivers::Renderer& renderer, GpuAssets& gpu, Scene& scene, const MapStream& stream,
                       const MapStream::PlacedObject& vehicle, const sim::VehicleParts& now,
                       const sim::VehicleParts* before, std::span<const render::Dent> dents, double time) {
    current_ = nullptr;
    const auto roof_entry = std::ranges::find(now.parts, model::ScenePart::Kind::Roof, &sim::RemovedPart::kind);
    if (roof_entry == now.parts.end() || !vehicle.prototype) {
        return;
    }
    const sim::RemovedPart* roof = &*roof_entry;
    if (roof->start > time && before) {
        const auto was = std::ranges::find(before->parts, roof->name, &sim::RemovedPart::name);
        if (was != before->parts.end()) {
            roof = &*was;
        }
    }
    const auto& prototype = vehicle.prototype->parts;
    const std::size_t count = std::min(vehicle.parts.size(), prototype.size());
    Aabb body = kNothing;
    models_.clear();
    for (std::size_t i = 0; i < count; ++i) {
        const Scene::Part& part = vehicle.parts[i];
        const bool rigid = part.model && !part.model->skinned && !part.wheel;
        if (rigid && part.child_on && prototype[i].model) {
            include(body, prototype[i].model->render.bounds, part.offset); // the undamaged model
        }
        // What came off before the roof did is not cut.
        const bool gone = std::ranges::any_of(now.parts, [&](const sim::RemovedPart& r) {
            return r.kind != model::ScenePart::Kind::Roof && r.start <= roof->start && is_removed(r, part, prototype[i]);
        });
        models_.emplace_back(part.model, rigid && part.burn_visible && !gone);
    }
    if (body.min.x > body.max.x) {
        return;
    }
    const float height = body.min.z + std::clamp(roof->height, 0.0f, 1.0f) * (body.max.z - body.min.z);
    Vehicle& state = vehicles_[vehicle.map_id];
    state.seen = true;
    if (state.prototype != vehicle.prototype || state.height != height || state.models != models_ ||
        !std::ranges::equal(state.dents, dents)) {
        release(renderer, gpu, scene, stream, vehicle.map_id, state);
        state.prototype = vehicle.prototype;
        state.height = height;
        state.models = models_;
        state.dents.assign(dents.begin(), dents.end());
        build(renderer, gpu, scene, vehicle, body, state);
    }
    if (state.box.min.x <= state.box.max.x) {
        render::PartMove move;
        move.base = render::affine(roof->base_rotation, roof->base_position);
        move.from_offset = roof->from_offset;
        move.to_offset = roof->to_offset;
        move.from_heading = roof->from_heading;
        move.to_heading = roof->to_heading;
        move.ground = roof->ground;
        move.start = roof->start;
        move.seconds = roof->seconds;
        move.lay = roof->lay || roof->fall; // a roof does not tip over an edge
        state.moved = render::removed_part_transform(move, state.box, time);
    }
    current_ = &state;
}

void RoofCuts::build(drivers::Renderer& renderer, GpuAssets& gpu, Scene& scene,
                     const MapStream::PlacedObject& vehicle, const Aabb& body, Vehicle& state) {
    const auto& prototype = vehicle.prototype->parts;
    state.box = kNothing;
    // The interior goes into the body: the largest of the vehicle's own parts.
    std::size_t main = models_.size();
    float largest = 0;
    for (std::size_t i = 0; i < models_.size(); ++i) {
        const Scene::Part& part = vehicle.parts[i];
        if (!models_[i].second || part.child >= 0 || part.door != 0 || !prototype[i].attachment.empty()) {
            continue;
        }
        const Vec3 size = part.model->render.bounds.max - part.model->render.bounds.min;
        if (const float volume = size.x * size.y * size.z; volume > largest) {
            largest = volume;
            main = i;
        }
    }
    for (std::size_t i = 0; i < models_.size(); ++i) {
        const Scene::Part& part = vehicle.parts[i];
        if (!models_[i].second) {
            continue;
        }
        const GpuModel& g = gpu.model(*part.model);
        if (g.placeholder) {
            continue;
        }
        std::optional<render::RenderMesh> dented;
        if (!state.dents.empty()) {
            dented = render::dent_mesh(part.model->render, part.offset, state.dents);
        }
        const render::RenderMesh& source = dented ? *dented : part.model->render;
        Aabb reach = kNothing;
        include(reach, source.bounds, part.offset);
        if (reach.max.z <= state.height) {
            continue;
        }
        Part made;
        made.index = i;
        made.id = part.id;
        made.offset = part.offset;
        if (reach.min.z >= state.height) {
            made.whole = true;
            include(state.box, source.bounds, part.offset);
            state.parts.push_back(made);
            continue;
        }
        render::RoofCut halves = render::cut_roof(source, part.offset, state.height);
        if (!halves.above) {
            continue;
        }
        // A posed door would replace the cut mesh with the whole one.
        if (scene.animated_meshes.contains(part.id)) {
            scene.instances.set_mesh(part.id, g.mesh);
            scene.release_pose(renderer, part.id);
        }
        Aabb cabin = kNothing;
        include(cabin, halves.above->bounds, part.offset);
        include(state.box, halves.above->bounds, part.offset);
        if (halves.below) {
            gpu.bind_materials(*halves.below, *part.model);
            render::RenderMesh traced = *halves.below; // rays see the body without its interior
            if (i == main) {
                render::add_car_interior(*halves.below, part.offset, body, cabin, state.height);
            }
            if (auto handle = renderer.create_mesh(*halves.below, true)) {
                made.below = *handle;
                scene.instances.replace_geometry(part.id, *handle, halves.below->bounds);
                scene.ray_register(*handle, std::move(traced), *part.model);
            }
        }
        gpu.bind_materials(*halves.above, *part.model);
        render::RenderMesh traced = *halves.above;
        render::add_roof_lining(*halves.above);
        if (auto handle = renderer.create_mesh(*halves.above, true)) {
            made.above = *handle;
            const auto tag = vehicle.prototype->vehicle ? render::kRigidVehicle : g.bone_base;
            if (spare_.empty()) {
                made.piece = scene.instances.add(*handle, kAway, halves.above->bounds, tag, render::Mobility::Dynamic,
                                                 vehicle.prototype->casts_shadow);
            } else {
                made.piece = spare_.back();
                spare_.pop_back();
                scene.instances.replace_geometry(*made.piece, *handle, halves.above->bounds, kAway);
                scene.instances.set_bone_base(*made.piece, tag);
                scene.instances.set_casts_shadow(*made.piece, vehicle.prototype->casts_shadow);
            }
            scene.ray_register(*handle, std::move(traced), *part.model);
        }
        state.parts.push_back(made);
    }
}

const Mat4* RoofCuts::world(std::size_t part) const {
    if (current_) {
        for (const Part& p : current_->parts) {
            if (p.index == part && p.whole) {
                return &current_->moved;
            }
        }
    }
    return nullptr;
}

bool RoofCuts::cut(std::size_t part) const {
    return current_ && std::ranges::any_of(current_->parts, [part](const Part& p) { return p.index == part && !p.whole; });
}

void RoofCuts::place(Scene& scene, float snow) {
    if (!current_) {
        return;
    }
    for (const Part& p : current_->parts) {
        if (!p.piece) {
            continue;
        }
        const bool shown = scene.instances.drawable(p.id).has_value();
        scene.instances.set_visible(*p.piece, shown);
        scene.instances.set_snow(*p.piece, snow);
        scene.instances.set_transform(*p.piece, current_->moved * p.offset);
    }
}

void RoofCuts::release(drivers::Renderer& renderer, GpuAssets& gpu, Scene& scene, const MapStream& stream,
                       std::uint32_t vehicle, Vehicle& state) {
    const auto* placed = stream.placed_object(vehicle);
    for (const Part& p : state.parts) {
        if (p.below) {
            // Back to the part's own mesh: dented if it is, else the model it shows now. A despawned
            // vehicle's instances are intact again and wait for the next of its prototype.
            const CpuModel* model = nullptr;
            if (placed && p.index < placed->parts.size() && placed->parts[p.index].id == p.id) {
                model = placed->parts[p.index].model;
            } else if (state.prototype && p.index < state.prototype->parts.size()) {
                model = state.prototype->parts[p.index].model.get();
            }
            if (model) {
                const GpuModel& g = gpu.model(*model);
                const auto dented = scene.dented_meshes.find(p.id);
                const bool bent = dented != scene.dented_meshes.end() && dented->second.mesh;
                scene.instances.replace_geometry(p.id, bent ? *dented->second.mesh : g.mesh, g.bounds);
            }
            renderer.destroy_mesh(*p.below);
            scene.ray_models.erase(*p.below);
        }
        if (p.piece) {
            scene.instances.set_visible(*p.piece, false);
            spare_.push_back(*p.piece);
        }
        if (p.above) {
            renderer.destroy_mesh(*p.above);
            scene.ray_models.erase(*p.above);
        }
    }
    state.parts.clear();
}

void RoofCuts::end_frame(drivers::Renderer& renderer, GpuAssets& gpu, Scene& scene, const MapStream& stream) {
    current_ = nullptr;
    for (auto it = vehicles_.begin(); it != vehicles_.end();) {
        if (!it->second.seen) {
            release(renderer, gpu, scene, stream, it->first, it->second);
            it = vehicles_.erase(it);
        } else {
            it->second.seen = false;
            ++it;
        }
    }
}

} // namespace oe::viewer
