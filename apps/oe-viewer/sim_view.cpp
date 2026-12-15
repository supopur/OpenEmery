#include "sim_view.hpp"

#include "oe/codec/legacy/e4m.hpp"
#include "oe/codec/legacy/terrain_types.hpp"
#include "oe/codec/legacy/vehicle_sizes.hpp"
#include "oe/render/math.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <numbers>
#include <random>

namespace oe::viewer {
namespace {

using namespace oe::render; // vector operators

constexpr std::size_t kRouteSegments = 512; // route line capacity
constexpr std::size_t kRings = 64;          // selection markers
constexpr std::size_t kRingSegments = 20;
constexpr float kLift = 15;                 // overlay lines above the ground

std::uint32_t rgba(std::uint8_t r, std::uint8_t g, std::uint8_t b) {
    return static_cast<std::uint32_t>(r) | (static_cast<std::uint32_t>(g) << 8) |
           (static_cast<std::uint32_t>(b) << 16) | 0xff000000u;
}

// A flat strip from a to b, `width` wide, as four vertices (a quad) written at `out`.
void strip(render::Vertex* out, Vec3 a, Vec3 b, float width, std::uint32_t color) {
    Vec3 side{b.y - a.y, a.x - b.x, 0};
    const float len = std::sqrt(side.x * side.x + side.y * side.y);
    side = len > 0 ? side * (width * 0.5f / len) : Vec3{width * 0.5f, 0, 0};
    const Vec3 p[4] = {a - side, a + side, b + side, b - side};
    for (int i = 0; i < 4; ++i) {
        out[i] = {};
        out[i].position = p[i];
        out[i].normal = {0, 0, 1};
        out[i].color = color;
    }
}

void quad_indices(std::vector<std::uint32_t>& indices, std::size_t quads) {
    indices.clear();
    for (std::uint32_t q = 0; q < quads; ++q) {
        const std::uint32_t v = q * 4;
        // Both windings, so that the strips show from above and below.
        indices.insert(indices.end(), {v, v + 1, v + 2, v, v + 2, v + 3, v, v + 2, v + 1, v, v + 3, v + 2});
    }
}

const Mat4 kHidden = render::translation({0, 0, -1e7f}); // far below the map: culled

// The world rectangle the minimap picture shows: the bounding box of the map's
// outer boundary polygon (likely, docs/formats/ui-xml.md "Minimap"); without one,
// the whole terrain.
std::array<float, 4> minimap_bounds_of(const model::Map& map) {
    const auto& t = map.terrain;
    std::array<float, 4> bounds{t.origin.x, t.origin.y,
                                t.origin.x + static_cast<float>(std::max<std::uint32_t>(t.width, 2) - 1) * t.spacing,
                                t.origin.y + static_cast<float>(std::max<std::uint32_t>(t.height, 2) - 1) * t.spacing};
    if (!map.boundaries.empty() && map.boundaries.front().points.size() >= 3) {
        bounds = {1e30f, 1e30f, -1e30f, -1e30f};
        for (const auto& p : map.boundaries.front().points) {
            bounds[0] = std::min(bounds[0], p.x);
            bounds[1] = std::min(bounds[1], p.y);
            bounds[2] = std::max(bounds[2], p.x);
            bounds[3] = std::max(bounds[3], p.y);
        }
    }
    if (!(bounds[2] > bounds[0]) || !(bounds[3] > bounds[1])) {
        bounds = {-16384, -16384, 16384, 16384};
    }
    return bounds;
}

} // namespace

SimView::~SimView() {
    if (runner_) {
        runner_->stop();
    }
}

Result<void> SimView::start(AssetLoader& loader, drivers::Renderer& renderer, const std::string& map_path,
                            Scene& scene, bool traffic) {
    auto data = loader.read(map_path);
    if (!data) {
        return make_error("not found");
    }
    auto map = codec::legacy::read_e4m(*data);
    if (!map) {
        return map.error();
    }
    if (auto xml = loader.read("Specs/terrain.xml")) {
        if (auto types = codec::legacy::read_terrain_types(*xml)) {
            terrain_types_ = std::move(*types);
        } else {
            scene.notes.push_back("Specs/terrain.xml: " + types.error().message);
        }
    }
    sim::SimSetup setup;
    setup.terrain_types = terrain_types_ ? &*terrain_types_ : nullptr;
    setup.traffic = traffic;
    setup.money = start_money_;
    minimap_bounds_ = minimap_bounds_of(*map);
    setup.vehicle_sizes = codec::legacy::vehicle_sizes([&](const std::string& p) { return loader.read(p); }, *map);
    fire_debug_.prepare_setup(loader, *map, setup, scene);
    for (const auto& o : map->objects) {
        std::string folded = o.name;
        std::transform(folded.begin(), folded.end(), folded.begin(),
                       [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
        if (!folded.empty() && folded != "unnamed") {
            named_ids_.push_back(o.id);
        }
    }
    std::sort(named_ids_.begin(), named_ids_.end());
    auto simulation = std::make_unique<sim::Simulation>(*map, setup);
    for (const auto& m : simulation->world().movers()) {
        movers_at_start_.push_back({m.id, simulation->world().position(m.slot), m.vehicle_like(),
                                    std::binary_search(named_ids_.begin(), named_ids_.end(), m.id.value)});
        if (m.vehicle_like()) {
            vehicle_ids_.push_back(m.id.value);
        }
        units_[m.id.value] = {simulation->world().prototype(m.slot), simulation->world().name(m.slot),
                              m.vehicle_like()};
    }
    std::sort(vehicle_ids_.begin(), vehicle_ids_.end());
    const auto& roads = simulation->roads();
    scene.notes.push_back("simulation: " + std::to_string(movers_at_start_.size()) + " movers (" +
                          std::to_string(vehicle_ids_.size()) + " vehicles), roads " +
                          std::to_string(roads.streets()) + " streets, " + std::to_string(roads.edges().size()) +
                          " edges, " + std::to_string(roads.components()) + " connected parts");
    fire_debug_.init(simulation->world(), simulation->fire(), renderer, scene);
    runner_ = std::make_unique<sim::SimRunner>(std::move(simulation));
    build_road_overlay(renderer, scene);
    runner_->start();
    return {};
}

const SimView::UnitInfo* SimView::unit(sim::ObjectId id) const {
    const auto it = units_.find(id.value);
    return it == units_.end() ? nullptr : &it->second;
}

bool SimView::select_by_name(const std::string& name) {
    auto fold = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(),
                       [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
        return s;
    };
    const std::string want = fold(name);
    std::uint32_t best = 0;
    for (const auto& [id, info] : units_) {
        if (fold(info.name) == want && (best == 0 || id < best)) {
            best = id;
        }
    }
    if (best == 0) {
        return false;
    }
    selected_ = {sim::ObjectId{best}};
    if (runner_) {
        runner_->submit(sim::cmd::SetHidden{sim::ObjectId{best}, false});
    }
    return true;
}

bool SimView::is_vehicle(sim::ObjectId id) const {
    return std::binary_search(vehicle_ids_.begin(), vehicle_ids_.end(), id.value);
}

// STOPGAP: see docs/sim.md, "Temporary stopgaps". Remove with the script host.
void SimView::hide_named(Scene& scene) {
    if (!runner_) {
        return;
    }
    hide_named_ = true;
    for (const auto& m : movers_at_start_) {
        if (m.named) {
            runner_->submit(sim::cmd::SetHidden{m.id, true});
        }
    }
    scene.notes.push_back("simulation: " + std::to_string(named_ids_.size()) +
                          " named objects hidden (callout assets; the freeplay scripts hide them)");
}

SimView::Ray SimView::ray_at(const Scene& scene, float x, float y, std::uint32_t width,
                             std::uint32_t height) const {
    const auto& cam = scene.camera;
    const Vec3 eye = cam.eye();
    const Vec3 forward = normalize(cam.target - eye);
    Vec3 right = cross(forward, Vec3{0, 0, 1});
    right = length(right) > 1e-6f ? normalize(right) : Vec3{1, 0, 0};
    const Vec3 up = cross(right, forward);
    const float aspect = static_cast<float>(width) / static_cast<float>(std::max(height, 1u));
    const float tan_half = std::tan(cam.vertical_fov * 0.5f);
    const float nx = 2 * x / static_cast<float>(std::max(width, 1u)) - 1;
    const float ny = 1 - 2 * y / static_cast<float>(std::max(height, 1u));
    return {eye, normalize(forward + right * (nx * tan_half * aspect) + up * (ny * tan_half))};
}

std::optional<Vec3> SimView::ground_hit(const Ray& ray) const {
    constexpr float kStep = 25, kFar = 150000;
    Vec3 prev = ray.origin;
    for (float t = kStep; t < kFar; t += kStep) {
        const Vec3 p = ray.origin + ray.direction * t;
        if (p.z <= runner_->ground_height(p.x, p.y)) {
            Vec3 lo = prev, hi = p; // lo above the ground, hi below
            for (int i = 0; i < 20; ++i) {
                const Vec3 mid = (lo + hi) * 0.5f;
                (mid.z <= runner_->ground_height(mid.x, mid.y) ? hi : lo) = mid;
            }
            return Vec3{hi.x, hi.y, runner_->ground_height(hi.x, hi.y)};
        }
        prev = p;
    }
    return std::nullopt;
}

void SimView::pick(const Ray& ray, const sim::Snapshot& snapshot, bool add) {
    // The object nearest to the ray, measured against its size.
    sim::ObjectId best;
    float best_score = 1;
    for (const auto& o : snapshot.objects) {
        if (o.flags & (sim::kHidden | sim::kInVehicle)) {
            continue;
        }
        const bool vehicle = is_vehicle(o.id);
        const Vec3 centre = o.position + Vec3{0, 0, vehicle ? 90.0f : 80.0f};
        const Vec3 rel = centre - ray.origin;
        const float along = dot(rel, ray.direction);
        if (along <= 0) {
            continue;
        }
        const float off = length(rel - ray.direction * along);
        const float score = off / (vehicle ? 170.0f : 70.0f);
        if (score < best_score) {
            best_score = score;
            best = o.id;
        }
    }
    const auto it = std::find(selected_.begin(), selected_.end(), best);
    if (!best) {
        if (!add) {
            selected_.clear(); // a click on empty ground
        }
    } else if (it != selected_.end()) {
        selected_.erase(it); // a click on a selected unit
    } else {
        if (!add) {
            selected_.clear();
        }
        selected_.push_back(best);
    }
    runner_->watch(selected_.empty() ? sim::kNoObject : selected_.front());
}

void SimView::frame(const drivers::InputFrame& in, MapStream& stream, Scene& scene,
                    drivers::Renderer& renderer, std::uint32_t width, std::uint32_t height) {
    if (!runner_) {
        return;
    }
    const auto view = runner_->view();
    if (!view.latest) {
        return;
    }
    const sim::Snapshot& latest = *view.latest;
    const sim::Snapshot& previous = view.previous ? *view.previous : latest;

    if (in.left_clicked) {
        pick(ray_at(scene, in.mouse_x, in.mouse_y, width, height), latest, in.is_held(drivers::Key::Shift));
    }
    if (in.right_clicked && !selected_.empty()) {
        if (auto target = ground_hit(ray_at(scene, in.mouse_x, in.mouse_y, width, height))) {
            if (selected_.size() == 1) {
                runner_->submit(sim::cmd::MoveTo{selected_.front(), *target});
            } else {
                runner_->submit(sim::cmd::MoveGroup{selected_, *target});
            }
        }
    }
    if (in.was_pressed(drivers::Key::G)) {
        show_roads(scene, !overlay_);
    }
    const auto cursor_ray = ray_at(scene, in.mouse_x, in.mouse_y, width, height);
    fire_debug_.handle_input(in, cursor_ray.origin, cursor_ray.direction, ground_hit(cursor_ray), latest, *runner_);
    fire_debug_.update(renderer, scene, latest);
    // Traffic spawned and removed since the last frame.
    traffic_now_.clear();
    for (const auto& t : latest.spawned) {
        traffic_now_.push_back(t.id.value);
    }
    std::sort(traffic_now_.begin(), traffic_now_.end());
    for (const auto& t : latest.spawned) {
        if (!std::binary_search(shown_traffic_.begin(), shown_traffic_.end(), t.id.value)) {
            stream.spawn(t.id.value, t.prototype, scene);
            units_[t.id.value] = {t.prototype, {}, false};
        }
    }
    for (const auto id : shown_traffic_) {
        if (!std::binary_search(traffic_now_.begin(), traffic_now_.end(), id)) {
            stream.despawn(id, scene);
        }
    }
    shown_traffic_.swap(traffic_now_);
    stream.pump(scene, 2); // places spawned objects whose prototype has loaded

    // Move the placed vehicles and persons to their interpolated states.
    const auto& placed = stream.placed_objects();
    for (; hide_named_ && hidden_upto_ < placed.size(); ++hidden_upto_) {
        const auto& o = placed[hidden_upto_];
        if (!o.mover && std::binary_search(named_ids_.begin(), named_ids_.end(), o.map_id)) {
            for (const auto& part : o.parts) {
                scene.instances.set_transform(part.id, kHidden);
            }
        }
    }
    for (std::size_t i = 0; i < placed.size(); ++i) {
        if (!placed[i].mover) {
            continue;
        }
        const sim::ObjectId id{placed[i].map_id};
        const sim::ObjectState* b = latest.find(id);
        if (!b || (b->flags & (sim::kHidden | sim::kInVehicle))) { // removed or not to be seen
            for (const auto& part : placed[i].parts) {
                scene.instances.set_transform(part.id, kHidden);
            }
            continue;
        }
        const sim::ObjectState* a = previous.find(id);
        Vec3 position = b->position;
        Mat3 rotation = b->rotation;
        if (a && !(a->flags & sim::kHidden)) {
            sim::interpolate(*a, *b, view.alpha, position, rotation);
        }
        const Mat4 world = render::affine(rotation, position);
        for (const auto& part : placed[i].parts) {
            scene.instances.set_transform(part.id, world * part.offset);
        }
    }
    update_route_overlay(renderer, scene, latest);
}

void SimView::build_road_overlay(drivers::Renderer& renderer, Scene& scene) {
    const auto& roads = runner_->roads();
    if (roads.edges().empty()) {
        return;
    }
    render::RenderMesh mesh;
    const std::uint32_t centre = rgba(255, 210, 40), side = rgba(40, 220, 255), water = rgba(60, 120, 255);
    for (const auto& e : roads.edges()) {
        Vec3 a = roads.nodes()[e.a], b = roads.nodes()[e.b];
        a.z += kLift;
        b.z += kLift;
        render::Vertex v[4];
        strip(v, a, b, 14, e.water ? water : centre);
        mesh.vertices.insert(mesh.vertices.end(), v, v + 4);
        if (e.half_width > 0) { // the street's edges, from the stored width
            Vec3 n{b.y - a.y, a.x - b.x, 0};
            const float len = std::sqrt(n.x * n.x + n.y * n.y);
            if (len > 0) {
                n = n * (e.half_width / len);
                strip(v, a + n, b + n, 8, side);
                mesh.vertices.insert(mesh.vertices.end(), v, v + 4);
                strip(v, a - n, b - n, 8, side);
                mesh.vertices.insert(mesh.vertices.end(), v, v + 4);
            }
        }
    }
    quad_indices(mesh.indices, mesh.vertices.size() / 4);
    render::Material m;
    m.unlit = true;
    mesh.materials.push_back(m);
    mesh.submeshes.push_back({0, static_cast<std::uint32_t>(mesh.indices.size()), 0});
    mesh.bounds = render::compute_bounds(mesh.vertices);
    if (auto handle = renderer.create_mesh(mesh)) {
        roads_instance_ = scene.instances.add(*handle, kHidden, mesh.bounds, 0, render::Mobility::Dynamic, false);
    } else {
        scene.notes.push_back("road overlay: " + handle.error().message);
    }

    // Route and selection markers: one dynamic mesh, rewritten every frame.
    render::RenderMesh dyn;
    const std::size_t quads = kRouteSegments + kRings * kRingSegments;
    dyn.vertices.assign(quads * 4, render::Vertex{});
    quad_indices(dyn.indices, quads);
    dyn.materials.push_back(m);
    dyn.submeshes.push_back({0, static_cast<std::uint32_t>(dyn.indices.size()), 0});
    dyn.bounds = scene.world_bounds;
    dyn.bounds.min.z -= 1000;
    dyn.bounds.max.z += 5000;
    if (auto handle = renderer.create_mesh(dyn, true)) {
        route_mesh_ = *handle;
        route_instance_ = scene.instances.add(*handle, Mat4{}, dyn.bounds, 0, render::Mobility::Dynamic, false);
        route_vertices_ = std::move(dyn.vertices);
    }
}

void SimView::update_route_overlay(drivers::Renderer& renderer, Scene& scene, const sim::Snapshot& snapshot) {
    (void)scene;
    if (!route_instance_) {
        return;
    }
    std::fill(route_vertices_.begin(), route_vertices_.end(), render::Vertex{});
    render::Vertex* v = route_vertices_.data();
    const auto& r = snapshot.watched_route;
    for (std::size_t i = 1; i < r.size() && i <= kRouteSegments; ++i) {
        strip(v, r[i - 1] + Vec3{0, 0, kLift + 5}, r[i] + Vec3{0, 0, kLift + 5}, 18, rgba(255, 40, 40));
        v += 4;
    }
    v = route_vertices_.data() + kRouteSegments * 4;
    for (std::size_t s = 0; s < selected_.size() && s < kRings; ++s) {
        const sim::ObjectState* o = snapshot.find(selected_[s]);
        if (!o || (o->flags & sim::kHidden)) {
            continue;
        }
        const float radius = is_vehicle(selected_[s]) ? 190.0f : 60.0f;
        for (std::size_t k = 0; k < kRingSegments; ++k) {
            const float a0 = 2 * std::numbers::pi_v<float> * static_cast<float>(k) / kRingSegments;
            const float a1 = 2 * std::numbers::pi_v<float> * static_cast<float>(k + 1) / kRingSegments;
            const Vec3 c = o->position + Vec3{0, 0, 8};
            strip(v + k * 4, c + Vec3{std::cos(a0), std::sin(a0), 0} * radius,
                  c + Vec3{std::cos(a1), std::sin(a1), 0} * radius, 10, rgba(60, 255, 90));
        }
        v += kRingSegments * 4;
    }
    renderer.update_vertices(route_mesh_, route_vertices_);
}

void SimView::show_roads(Scene& scene, bool show) {
    overlay_ = show;
    if (roads_instance_) {
        scene.instances.set_transform(*roads_instance_, overlay_ ? Mat4{} : kHidden);
    }
}

std::string SimView::status() const {
    if (!runner_) {
        return {};
    }
    const auto stats = runner_->last_stats();
    const auto view = runner_->view();
    char text[256];
    std::snprintf(text, sizeof text, "sim tick %llu %.2f ms, %u moving, %zu selected%s%s",
                  static_cast<unsigned long long>(view.latest ? view.latest->tick : 0), stats.total_ms,
                  stats.moving, selected_.size(), overlay_ ? ", roads shown" : "",
                  view.latest ? fire_debug_.status(*view.latest).c_str() : "");
    return text;
}

} // namespace oe::viewer
