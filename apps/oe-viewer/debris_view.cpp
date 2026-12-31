#include "debris_view.hpp"

#include "oe/render/math.hpp"

#include <algorithm>
#include <cmath>

namespace oe::viewer {

using render::operator+;
using render::operator-;
using render::operator*;

void DebrisView::update(const sim::Snapshot& previous, const sim::Snapshot& latest, const sim::Snapshot& shown,
                       const GameLink& link, const MapStream& stream, Scene& scene, drivers::Renderer& renderer,
                       float seconds) {
    for (Heap& h : heaps_) {
        if (h.debris && h.debris->advance(seconds)) {
            renderer.update_vertices(h.mesh, h.debris->mesh().vertices);
        }
    }
    std::uint64_t newest = last_seq_;
    for (const sim::NumberedEvent& n : shown.recent_combat_events) {
        if (n.seq <= last_seq_) {
            continue;
        }
        newest = std::max(newest, n.seq);
        // The first frame shows none of those from before it (a join).
        if (const auto* e = std::get_if<sim::event::VehicleDebris>(&n.event); e && seen_) {
            spill(*e, n.seq, previous, latest, link, stream, scene, renderer);
        }
    }
    last_seq_ = newest;
    seen_ = true;
}

void DebrisView::restart(Scene& scene) {
    for (Heap& h : heaps_) {
        h.debris.reset();
        scene.instances.set_visible(h.instance, false);
    }
    used_ = 0;
    last_seq_ = 0;
    seen_ = false;
}

void DebrisView::spill(const sim::event::VehicleDebris& e, std::uint64_t seq, const sim::Snapshot& previous,
                      const sim::Snapshot& latest, const GameLink& link, const MapStream& stream, Scene& scene,
                      drivers::Renderer& renderer) {
    const sim::ObjectState* car = latest.find(e.vehicle);
    const auto* placed = stream.placed_object(e.vehicle.value);
    if (!car || !placed || placed->parts.empty() || !placed->parts.front().model || !stream.gpu()) {
        return;
    }
    const Scene::Part& part = placed->parts.front();
    const Mat4 world = render::affine(car->rotation, car->position);
    const Vec3 forward = render::normalize(render::transform_direction(world, {1, 0, 0}));
    render::CrashHit hit;
    hit.point = e.point;
    hit.out = render::normalize(Vec3{e.out.x, e.out.y, 0});
    if (const sim::ObjectState* before = previous.find(e.vehicle); before && latest.time > previous.time) {
        hit.velocity = (car->position - before->position) * static_cast<float>(1 / (latest.time - previous.time));
    }
    hit.strength = e.strength;
    hit.width = part.model->render.bounds.max.y - part.model->render.bounds.min.y;
    // Struck at the front or rear, or in a side.
    hit.end = std::abs(render::dot(hit.out, forward)) >
              std::abs(render::dot(hit.out, render::normalize(Vec3{-forward.y, forward.x, 0})));
    hit.seed = static_cast<std::uint32_t>(seq * 2654435761u) ^ e.vehicle.value;
    auto debris = std::make_unique<render::CrashDebris>(
        hit, part.model->render, world * part.offset,
        [&link](float x, float y) { return link.ground_height(x, y); });

    render::RenderMesh mesh = debris->mesh();
    stream.gpu()->bind_materials(mesh, *part.model);
    const auto handle = renderer.create_mesh(mesh, true);
    if (!handle) {
        return;
    }
    const Mat4 at = render::translation(debris->origin());
    if (used_ == heaps_.size() && used_ < kMaxHeaps) {
        Heap h;
        h.instance = scene.instances.add(*handle, at, mesh.bounds, 0, render::Mobility::Dynamic, true);
        scene.instances.set_snow(h.instance, 0.0f);
        heaps_.push_back(std::move(h));
        next_ = used_++;
    } else {
        next_ = used_ < kMaxHeaps ? used_++ : (next_ + 1) % kMaxHeaps;
        Heap& h = heaps_[next_];
        scene.instances.replace_geometry(h.instance, *handle, mesh.bounds, at);
        scene.instances.set_visible(h.instance, true);
        renderer.destroy_mesh(h.mesh);
    }
    heaps_[next_].debris = std::move(debris);
    heaps_[next_].mesh = *handle;
}

} // namespace oe::viewer
