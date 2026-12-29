#include "sim_view.hpp"
#include "sim_view_common.hpp"
#include "pick_shapes.hpp"
#include "oe/render/math.hpp"

#include <algorithm>
#include <cmath>

namespace oe::viewer {
using namespace oe::render;
using detail::include_pick_box;
using detail::kEmptyPickBounds;

SimView::Ray SimView::ray_at(const Scene& scene, float x, float y, std::uint32_t width,
                             std::uint32_t height) const {
    const auto& cam = scene.camera;
    const Vec3 eye = cam.eye();
    const Vec3 forward = cam.forward(), right = cam.right(), up = cam.up();
    const float aspect = static_cast<float>(width) / static_cast<float>(std::max(height, 1u));
    const float tan_half = std::tan(cam.lens_fov() * 0.5f);
    const float nx = 2 * x / static_cast<float>(std::max(width, 1u)) - 1;
    const float ny = 1 - 2 * y / static_cast<float>(std::max(height, 1u));
    const Vec2 centre{static_cast<float>(width) * 0.5f, static_cast<float>(height) * 0.5f};
    return {eye, normalize(forward + right * (nx * tan_half * aspect) + up * (ny * tan_half)),
            forward, right, up, {x, y}, centre, centre.y / tan_half};
}

std::optional<Vec2> SimView::Ray::project(Vec3 point) const {
    const Vec3 v = point - origin;
    const float z = dot(v, forward);
    if (!(z > 1)) return {};
    const float x = centre.x + focal * dot(v, right) / z;
    const float y = centre.y - focal * dot(v, up) / z;
    if (!std::isfinite(x) || !std::isfinite(y)) return {};
    return Vec2{x, y};
}

std::optional<SimView::Ray::ProjectedBox> SimView::Ray::project_box(const PickBox& box) const {
    const auto world = render::affine(box.rotation, box.position);
    const Vec3 h = box.shape.half;
    ProjectedBox result;
    for (unsigned i = 0; i < 8; ++i) {
        const Vec3 corner{(i & 1) ? h.x : -h.x, (i & 2) ? h.y : -h.y, (i & 4) ? h.z : -h.z};
        const auto p = project(render::transform_point(world, box.shape.centre + corner));
        if (!p) return {};
        result.corners[i] = *p;
        if (i == 0) result.bounds = {*p, *p};
        auto& b = result.bounds;
        b.min = {std::min(b.min.x, p->x), std::min(b.min.y, p->y)};
        b.max = {std::max(b.max.x, p->x), std::max(b.max.y, p->y)};
    }
    return result;
}

std::optional<Vec3> SimView::ground_hit(const Ray& ray) const {
    constexpr float kStep = 25, kFar = 150000;
    Vec3 prev = ray.origin;
    for (float t = kStep; t < kFar; t += kStep) {
        const Vec3 p = ray.origin + ray.direction * t;
        if (p.z <= link_->ground_height(p.x, p.y)) {
            Vec3 lo = prev, hi = p; // lo above the ground, hi below
            for (int i = 0; i < 20; ++i) {
                const Vec3 mid = (lo + hi) * 0.5f;
                (mid.z <= link_->ground_height(mid.x, mid.y) ? hi : lo) = mid;
            }
            return Vec3{hi.x, hi.y, link_->ground_height(hi.x, hi.y)};
        }
        prev = p;
    }
    return std::nullopt;
}

namespace {

// A crash model can include debris far from the chassis. The enclosing box is only
// a broad phase. Test visible parts at the transforms used for the last drawn frame.
float vehicle_hit(const Scene& scene, const MapStream::PlacedObject* object, Vec3 origin, Vec3 direction,
                  float box_hit, float limit) {
    if (!object) return box_hit;
    bool has_mesh = false;
    float nearest = limit;
    for (const auto& part : object->parts) {
        if (!part.model || part.model->render.indices.empty()) continue;
        has_mesh = true;
        const auto instance = scene.instances.drawable(part.id);
        if (!instance) continue;
        Mat4 world;
        for (std::size_t row = 0; row < 3; ++row) {
            std::copy_n(instance->gpu.rows[row], 4, world.m[row].begin());
        }
        nearest = render::ray_mesh(origin, direction, part.model->render, world, nearest);
    }
    return has_mesh ? nearest : box_hit; // placeholders have no triangles
}

} // namespace

const SimView::PickBox* SimView::pick_box(sim::ObjectId id) const {
    const auto it = pick_boxes_.find(id.value);
    return it != pick_boxes_.end() ? &it->second : nullptr;
}

sim::ObjectId SimView::unit_hits(const Ray& ray, const sim::Snapshot& snapshot, const Scene& scene,
                                 const MapStream& stream, PickHits& hits) const {
    float nearest = 1e9f;
    sim::ObjectId unit;
    net::PersonHit people;
    for (const auto& o : snapshot.objects) {
        const bool can_select = selectable(&o);
        if ((o.flags & (sim::kHidden | sim::kInVehicle)) || (o.pose.bits & sim::kPoseStretcher) ||
            (selected_.empty() && !can_select)) {
            continue;
        }
        const PickBox* box = pick_box(o.id);
        if (!box) {
            continue;
        }
        // Selection gets a generous screen-space hit for one person. Orders still use
        // actual ray intersections, including objects behind the selection candidate.
        if (can_select && !people.multiple && !is_vehicle(o.id)) {
            const auto projected = ray.project_box(*box);
            if (projected && projected->bounds.contains(ray.cursor)) people.add(o.id);
        }
        constexpr float limit = 1e9f;
        float t = ray_shapes(ray.origin, ray.direction, std::span{&box->shape, 1},
                             box->position, box->rotation, limit);
        if (vehicle_mesh_picking_ && t < limit && is_vehicle(o.id)) {
            t = vehicle_hit(scene, stream.placed_object(o.id.value), ray.origin, ray.direction, t, limit);
        }
        if (t < nearest && can_select) { // snapshot order breaks ties by id
            nearest = t;
            unit = o.id;
        }
        if (t < limit && !selected_.empty()) {
            hits.emplace_back(t, o.id.value);
        }
    }
    return people.resolve(unit);
}

SimView::Aim SimView::aim_at(const Ray& ray, const sim::Snapshot& snapshot, const Scene& scene,
                             const MapStream& stream) const {
    Aim aim;
    PickHits hits;
    aim.unit = unit_hits(ray, snapshot, scene, stream, hits);
    const auto ground = ground_hit(ray);
    aim.has_ground = ground.has_value();
    aim.floor = ground.value_or(Vec3{});
    aim.point = aim.floor;
    if (selected_.empty()) {
        return aim;
    }
    stream.pick_scenery(ray.origin, ray.direction, hits);
    for (const sim::FireEmitter& e : snapshot.fire_emitters) {
        const sim::ObjectState* burning = e.object ? snapshot.find(e.object) : nullptr;
        if (!e.object || e.inside || hidden_objects_.contains(e.object.value) ||
            (burning && (burning->flags & (sim::kHidden | sim::kInVehicle)))) {
            continue;
        }
        const float radius = std::max(e.size, 60.0f);
        const Vec3 centre = e.position + Vec3{0, 0, radius};
        const Vec3 rel = centre - ray.origin;
        const float along = dot(rel, ray.direction);
        const Vec3 across = rel - ray.direction * along;
        const float depth = radius * radius - dot(across, across);
        if (along > 0 && depth > 0) {
            hits.emplace_back(std::max(0.0f, along - std::sqrt(depth)), e.object.value);
        }
    }
    std::sort(hits.begin(), hits.end());
    for (const auto& [distance, raw_id, door] : hits) {
        const sim::ObjectId id{raw_id};
        if (!aim.id) {
            aim.id = id;
            aim.door = door;
            aim.scenery = true; // resolve a contextual target, with ground as a fallback
            const auto* state = snapshot.find(id);
            aim.point = state ? state->position : ray.origin + ray.direction * distance;
        } else if (id != aim.id && std::find(aim.behind.begin(), aim.behind.end(), id) == aim.behind.end()) {
            aim.behind.push_back(id);
            if (aim.behind.size() == net::kMaxClickBehind) {
                break;
            }
        }
    }
    return aim;
}

bool SimView::pointer_matches(const Aim& aim) const {
    return pointer_request_.click.target == aim.id && pointer_request_.click.door == aim.door &&
           pointer_request_.click.behind == aim.behind &&
           pointer_request_.units == selected_ && pointer_request_.command == current_ &&
           pointer_request_.keys == keys_;
}

SimView::Hovered SimView::effective_hover(const Aim& aim, const sim::Snapshot& snapshot) const {
    const net::PointerHits hits{aim.unit, pointer_matches(aim) ? pointer_target_ : sim::kNoObject};
    const auto id = hits.highlight(!current_.empty() && current_left_click_);
    return {id, id && !snapshot.find(id), hits};
}

SimView::Hovered SimView::hovered(const Scene& scene, const MapStream& stream, float x, float y,
                                  std::uint32_t width, std::uint32_t height) const {
    const GameLink::View view = link_->view();
    if (!view.latest) {
        return {};
    }
    const Ray ray = ray_at(scene, x, y, width, height);
    const Aim aim = aim_at(ray, *view.latest, scene, stream);
    return effective_hover(aim, *view.latest);
}

bool SimView::selectable(const sim::ObjectState* o) const {
    if (!o || (o->flags & (sim::kHidden | sim::kNotSelectable | sim::kInVehicle | sim::kCarried)) != 0 ||
        (o->pose.bits & sim::kPoseStretcher)) {
        return false; // pick the carrier when the two people overlap
    }
    if (o->flags & (sim::kInjured | sim::kDead | sim::kPublicSelection))
        return true;
    if (!(o->flags & sim::kPlayerUnit))
        return false;
    if (!lan_)
        return true;
    const auto* unit = link_->client().object(o->id);
    return unit && link_->client().welcome().can_select_owner(unit->owner);
}

void SimView::pick(sim::ObjectId hit, const sim::Snapshot& snapshot, net::SelectClick mode, const Ray& ray,
                   const MapStream& stream, const net::SelectionRect* drag) {
    const net::SelectionRect screen{{0, 0}, {2 * ray.centre.x, 2 * ray.centre.y}};
    std::vector<net::SelectableUnit> units;
    for (const auto& o : snapshot.objects) {
        if (!drag && mode != net::SelectClick::SameType && o.id != hit) continue;
        if (!selectable(&o)) continue;
        const PickBox* box = pick_box(o.id);
        if (!box) continue;
        bool inside = false;
        if (drag || mode == net::SelectClick::SameType) {
            const auto origin = ray.project(box->position);
            inside = origin && (drag ? *drag : screen).contains(*origin);
            if (!inside && drag) {
                // Use the prototype's physics bounds for edge crossings. Models without
                // collision shapes fall back to their visible bounds.
                PickBox bounds = *box;
                const auto* placed = stream.placed_object(o.id.value);
                if (placed && placed->prototype && !placed->prototype->collision.empty()) {
                    Aabb local = kEmptyPickBounds;
                    for (const auto& shape : placed->prototype->collision) {
                        include_pick_box(local, {shape.half * -1, shape.half},
                                         render::affine(shape.rotation, shape.centre));
                    }
                    bounds.shape.centre = (local.min + local.max) * 0.5f;
                    bounds.shape.half = (local.max - local.min) * 0.5f;
                }
                const auto projected = ray.project_box(bounds);
                inside = projected && drag->touches_box(projected->corners);
            } else if (!inside) {
                const auto projected = ray.project_box(*box);
                inside = projected && screen.overlaps(projected->bounds);
            }
        }
        const UnitInfo* info = unit(o.id);
        units.push_back({o.id, info ? std::string_view{info->prototype} : std::string_view{}, inside,
                         is_vehicle(o.id), o.vehicle_type, o.equipment,
                         (o.flags & (sim::kInjured | sim::kDead)) != 0});
    }
    selected_ = drag ? net::drag_selection(selected_, mode == net::SelectClick::Toggle, units)
                     : net::click_selection(selected_, hit, mode, units);
    link_->watch(selected_.empty() ? sim::kNoObject : selected_.front());
}

} // namespace oe::viewer
