#include "scene_parts.hpp"

#include "oe/render/math.hpp"
#include "oe/render/removed_part.hpp"

#include <algorithm>

namespace oe::viewer {

bool is_removed(const sim::RemovedPart& removed, const Scene::Part& part, const PrototypePart& prototype) {
    using Kind = model::ScenePart::Kind;
    switch (removed.kind) {
    case Kind::Door: return removed.door != 0 && part.door == removed.door;
    case Kind::Child:
        return !removed.child.empty() && prototype.child >= 0 && prototype.attachment == removed.child;
    default: return false;
    }
}

void PartRemovals::pose(const sim::VehicleParts& now, const sim::VehicleParts* before,
                        const MapStream::PlacedObject& vehicle, double time) {
    of_part_.clear();
    worlds_.clear();
    if (!vehicle.prototype) {
        return;
    }
    const auto& prototype = vehicle.prototype->parts;
    const std::size_t count = std::min(vehicle.parts.size(), prototype.size());
    of_part_.assign(count, -1);
    for (const sim::RemovedPart& latest : now.parts) {
        const sim::RemovedPart* removed = &latest;
        if (latest.start > time && before) {
            const auto was = std::ranges::find(before->parts, latest.name, &sim::RemovedPart::name);
            if (was != before->parts.end()) {
                removed = &*was;
            }
        }
        // One box round every model of the part, so that they stay together.
        constexpr float kFar = 1e30f;
        Aabb box{{kFar, kFar, kFar}, {-kFar, -kFar, -kFar}};
        for (std::size_t i = 0; i < count; ++i) {
            const Scene::Part& part = vehicle.parts[i];
            if (!part.model || !is_removed(*removed, part, prototype[i])) {
                continue;
            }
            of_part_[i] = static_cast<int>(worlds_.size());
            const Aabb& b = part.model->render.bounds;
            for (int c = 0; c < 8; ++c) {
                const Vec3 p = render::transform_point(
                    part.offset, {(c & 1) ? b.max.x : b.min.x, (c & 2) ? b.max.y : b.min.y,
                                  (c & 4) ? b.max.z : b.min.z});
                box.min = {std::min(box.min.x, p.x), std::min(box.min.y, p.y), std::min(box.min.z, p.z)};
                box.max = {std::max(box.max.x, p.x), std::max(box.max.y, p.y), std::max(box.max.z, p.z)};
            }
        }
        if (box.min.x > box.max.x) {
            continue; // the vehicle has no such part
        }
        render::PartMove move;
        move.base = render::affine(removed->base_rotation, removed->base_position);
        move.from_offset = removed->from_offset;
        move.to_offset = removed->to_offset;
        move.from_heading = removed->from_heading;
        move.to_heading = removed->to_heading;
        move.ground = removed->ground;
        move.start = removed->start;
        move.seconds = removed->seconds;
        move.lay = removed->lay;
        move.fall = removed->fall;
        worlds_.push_back(render::removed_part_transform(move, box, time));
    }
}

const sim::SceneActor* scene_actor(const sim::Snapshot& latest, const sim::Snapshot& previous,
                                   sim::ObjectId person, double time) {
    const auto in = [person](const std::vector<sim::SceneActor>& actors) -> const sim::SceneActor* {
        const auto it = std::ranges::lower_bound(actors, person, {}, &sim::SceneActor::id);
        return it != actors.end() && it->id == person ? &*it : nullptr;
    };
    const sim::SceneActor* now = in(latest.scene_actors);
    if (now && now->start > time) {
        return in(previous.scene_actors);
    }
    return now;
}

} // namespace oe::viewer
