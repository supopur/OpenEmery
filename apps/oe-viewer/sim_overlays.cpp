#include "sim_view.hpp"
#include "sim_view_common.hpp"
#include "pick_shapes.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace oe::viewer {
using detail::clock_seconds;
using detail::kHidden;

namespace {

using namespace oe::render; // vector operators

constexpr std::size_t kRouteSegments = 512; // route line capacity
constexpr std::size_t kDispatchSides = 32;
constexpr std::size_t kOverlayQuads = kRouteSegments + 2 * kDispatchSides;
constexpr std::size_t kRings = 64;          // selection markers
constexpr std::size_t kSelectorVariants = 2; // normal and busy
constexpr float kLift = 15; // overlay lines above the ground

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

// Camera-local coordinates: +Y up, -Z through the lens. Narrow square beams keep
// the wireframe visible edge-on and use the same depth test as the rest of the map.
render::RenderMesh camera_mesh(std::uint32_t colour) {
    render::RenderMesh mesh;
    const auto beam = [&](Vec3 a, Vec3 b) {
        const Vec3 axis = normalize(b - a);
        const Vec3 side = normalize(cross(axis, std::abs(axis.z) < 0.9f ? Vec3{0, 0, 1} : Vec3{0, 1, 0}));
        const Vec3 up = cross(axis, side);
        const Vec3 ring[] = {side + up, up - side, (side + up) * -1, side - up};
        for (int i = 0; i < 4; ++i) {
            const Vec3 u = ring[i] * 5, v = ring[(i + 1) % 4] * 5;
            for (const Vec3 p : {a + u, a + v, b + v, b + u})
                mesh.vertices.push_back({p, normalize(u + v), {}, colour});
        }
    };
    const auto corner = [](int i) {
        return Vec3{i & 1 ? 80.f : -80.f, i & 2 ? 80.f : -80.f, i & 4 ? 80.f : -80.f};
    };
    for (int i = 0; i < 8; ++i)
        for (int bit : {1, 2, 4})
            if (!(i & bit)) beam(corner(i), corner(i | bit));
    const Vec3 tip{0, 0, -340};
    beam({}, tip);
    for (Vec3 tail : {Vec3{60, 0, -240}, {-60, 0, -240}, {0, 60, -240}, {0, -60, -240}})
        beam(tip, tail);
    quad_indices(mesh.indices, mesh.vertices.size() / 4);
    mesh.materials.emplace_back().unlit = true;
    mesh.submeshes.push_back({0, static_cast<std::uint32_t>(mesh.indices.size()), 0});
    mesh.bounds = render::compute_bounds(mesh.vertices);
    return mesh;
}

std::optional<Mat4> marker_pose(const net::CameraMarker& pose) {
    if (!(length(pose.eye) < 1000000) || !(length(pose.forward) < 2) || !(length(pose.up) < 2) ||
        !(length(cross(pose.forward, pose.up)) > 0.001f)) return {};
    return render::inverse_rigid(render::look_at(pose.eye, pose.eye + pose.forward, pose.up));
}

} // namespace

void SimView::update_cameras(drivers::Renderer& renderer, Scene& scene, const GameLink::View& view) {
    camera_labels_.clear();
    const auto& client = link_->client();
    const auto& latest = client.cameras(*view.latest);
    const auto& previous = view.previous ? client.cameras(*view.previous) : latest;
    for (const auto& [id, instance] : camera_instances_) {
        if (!show_players_ || std::none_of(latest.begin(), latest.end(), [&](const auto& p) {
                return p.player.value == id && marker_pose(p).has_value();
            }))
            scene.instances.set_visible(instance, false);
    }
    if (!show_players_) return;
    constexpr std::uint32_t colours[] = {0xffffcf55, 0xff56ddff, 0xff84ed68, 0xffbb78ff, 0xffed8bca, 0xff7185ff};
    for (const auto& peer : latest) {
        const auto id = peer.player.value;
        auto pose = marker_pose(peer);
        if (!pose || !id || id > sim::kMaxPlayerId || peer.player == client.player()) continue;
        const auto colour = colours[(id - 1) % std::size(colours)];
        const auto from = std::find_if(previous.begin(), previous.end(),
                                       [&](const auto& p) { return p.player == peer.player; });
        if (from != previous.end() && length(from->eye - peer.eye) < 2500) {
            if (const auto start = marker_pose(*from))
                *pose = render::interpolate_rigid(*start, *pose, std::clamp(view.alpha, 0.f, 1.f));
        }
        auto it = camera_instances_.find(id);
        if (it == camera_instances_.end()) {
            const auto mesh = camera_mesh(colour);
            const auto handle = renderer.create_mesh(mesh);
            if (!handle) continue;
            const auto instance = scene.instances.add(*handle, *pose, mesh.bounds, 0, render::Mobility::Dynamic, false);
            camera_instances_.emplace(id, instance);
        } else {
            scene.instances.set_transform(it->second, *pose);
            scene.instances.set_visible(it->second, true);
        }
        camera_labels_.push_back({peer.name, render::transform_point(*pose, {}), colour});
    }
}

void SimView::build_road_overlay(drivers::Renderer& renderer, Scene& scene) {
    render::Material m;
    m.unlit = true;
    // Route and selection markers: one dynamic mesh, rewritten every frame.
    render::RenderMesh dyn;
    const std::size_t quads = kOverlayQuads + kSelectorVariants * kRings;
    dyn.vertices.assign(quads * 4, render::Vertex{});
    quad_indices(dyn.indices, kOverlayQuads);
    dyn.materials.push_back(m);
    dyn.submeshes.push_back({0, static_cast<std::uint32_t>(dyn.indices.size()), 0});

    // Resolve through the mounted assets. A transparent mod override intentionally
    // removes the marker, and a missing texture must never draw an opaque square.
    const auto texture = [&](const std::string& name) {
        const auto image = loader_->texture("mod:Textures/" + name + ".dds");
        if (image && image->ok()) {
            const auto all = image->texture();
            const auto handle = all ? renderer.create_texture(*all)
                                               : renderer.create_texture(image->picture());
            if (handle) return *handle;
        }
        return render::kNoTexture;
    };
    const auto player = link_->client().player().value;
    const auto normal = lan_ && player ? texture("selector_m" + std::to_string(1 + (player - 1) % 4))
                                       : texture("selector");
    const auto busy = texture("selector_busy");
    for (const auto handle : {normal, busy == render::kNoTexture ? normal : busy}) {
        render::Material marker;
        marker.unlit = true;
        marker.alpha = render::AlphaMode::Blend;
        marker.texture = handle;
        const auto material = static_cast<std::uint32_t>(dyn.materials.size());
        dyn.materials.push_back(marker);
        if (handle == render::kNoTexture) continue;
        const auto start = static_cast<std::uint32_t>(dyn.indices.size());
        for (std::uint32_t i = 0; i < kRings; ++i) {
            const auto v = static_cast<std::uint32_t>((kOverlayQuads + (material - 1) * kRings + i) * 4);
            dyn.indices.insert(dyn.indices.end(), {v, v + 1, v + 2, v, v + 2, v + 3});
        }
        dyn.submeshes.push_back({start, static_cast<std::uint32_t>(kRings * 6), material});
    }
    dyn.bounds = scene.world_bounds;
    dyn.bounds.min.z -= 1000;
    dyn.bounds.max.z += 5000;
    if (auto handle = renderer.create_mesh(dyn, true)) {
        route_mesh_ = *handle;
        route_instance_ =
            scene.instances.add(*handle, Mat4{}, dyn.bounds, 0, render::Mobility::Dynamic, false);
        route_vertices_ = std::move(dyn.vertices);
    }

    const auto& roads = link_->roads();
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
    mesh.materials.push_back(m);
    mesh.submeshes.push_back({0, static_cast<std::uint32_t>(mesh.indices.size()), 0});
    mesh.bounds = render::compute_bounds(mesh.vertices);
    if (auto handle = renderer.create_mesh(mesh)) {
        roads_instance_ =
            scene.instances.add(*handle, kHidden, mesh.bounds, 0, render::Mobility::Dynamic, false);
    } else {
        scene.notes.push_back("road overlay: " + handle.error().message);
    }
}

void SimView::update_route_overlay(drivers::Renderer& renderer, Scene& scene, const sim::Snapshot& snapshot) {
    (void)scene;
    if (!route_instance_) {
        return;
    }
    std::fill(route_vertices_.begin(), route_vertices_.end(), render::Vertex{});
    render::Vertex* v = route_vertices_.data();
    if (route_overlay_) {
        const auto& r = snapshot.watched_route;
        for (std::size_t i = 1; i < r.size() && i <= kRouteSegments; ++i) {
            strip(v, r[i - 1] + Vec3{0, 0, kLift + 5}, r[i] + Vec3{0, 0, kLift + 5}, 18, rgba(255, 40, 40));
            v += 4;
        }
    }
    // Click feedback for a dispatch the server accepted, independent of the debug route.
    // Approximate the red ring and centre dot in reference frame 092305.
    if (dispatch_marker_until_ > clock_seconds()) {
        v = route_vertices_.data() + kRouteSegments * 4;
        const Vec3 centre = dispatch_point_ + Vec3{0, 0, kLift};
        Vec3 prev{1, 0, 0};
        for (std::size_t i = 1; i <= kDispatchSides; ++i) {
            const float a = 2 * std::numbers::pi_v<float> * static_cast<float>(i) / kDispatchSides;
            const Vec3 next{std::cos(a), std::sin(a), 0};
            const auto vertex = [&](Vec3 offset) {
                *v++ = {centre + offset, {0, 0, 1}, {}, rgba(255, 55, 55)};
            };
            vertex(prev * 42);
            vertex(prev * 57);
            vertex(next * 57);
            vertex(next * 42);
            vertex({});
            vertex(prev * 18);
            vertex(next * 18);
            vertex({});
            prev = next;
        }
    }
    // Rotate around the centre as in the selector material. Rotate the quad so that
    // the texture never wraps at the margins, including on custom square selectors.
    const float angle = static_cast<float>(std::fmod(snapshot.time, 72.0)) * (std::numbers::pi_v<float> / 36);
    const Vec3 right{std::cos(angle), std::sin(angle), 0};
    const Vec3 up{-right.y, right.x, 0};
    std::array<std::size_t, kSelectorVariants> used{};
    for (const auto id : selected_) {
        const auto* o = snapshot.find(id);
        const auto* box = pick_box(id);
        if (!o || !box || (o->flags & (sim::kHidden | sim::kInVehicle))) continue;
        const std::size_t variant = (o->flags & sim::kBusy) ? 1 : 0;
        if (used[variant] >= kRings) continue;
        const auto quad = kOverlayQuads + variant * kRings + used[variant]++;
        v = route_vertices_.data() + quad * 4;
        // The visible part of the stock 128-pixel selector spans about 104 pixels.
        const float h = (is_vehicle(id) ? 190.0f : 60.0f) * (128.0f / 104.0f);
        const Vec3 c = box->position + Vec3{0, 0, 8};
        const Vec3 x = right * h, y = up * h;
        v[0] = {c - x - y, {0, 0, 1}, {0, 1}};
        v[1] = {c + x - y, {0, 0, 1}, {1, 1}};
        v[2] = {c + x + y, {0, 0, 1}, {1, 0}};
        v[3] = {c - x + y, {0, 0, 1}, {0, 0}};
    }
    // Mission markers also work on scenery and script-created points without a pick box.
    const auto guidance = [&](const auto& o) {
        if (!(o.flags & sim::kHighlighted) || (o.flags & (sim::kHidden | sim::kInVehicle))) return;
        if (used[0] >= kRings) return;
        v = route_vertices_.data() + (kOverlayQuads + used[0]++) * 4;
        const Vec3 c = o.position + Vec3{0, 0, 12};
        const float radius = 65.f + 10.f * std::sin(static_cast<float>(snapshot.time) * 5.f);
        const Vec3 x = right * radius, y = up * radius;
        v[0] = {c - x - y, {0, 0, 1}, {0, 1}};
        v[1] = {c + x - y, {0, 0, 1}, {1, 1}};
        v[2] = {c + x + y, {0, 0, 1}, {1, 0}};
        v[3] = {c - x + y, {0, 0, 1}, {0, 0}};
    };
    if (snapshot.mission.active && snapshot.mission.result == sim::MissionResult::Running) {
        for (const auto& o : snapshot.objects) guidance(o);
        for (const auto& o : link_->client().objects()) {
            if (!o.moves && (o.flags & sim::kHighlighted) && !snapshot.find(o.id)) guidance(o);
        }
    }
    renderer.update_vertices(route_mesh_, route_vertices_);
}

void SimView::show_roads(Scene& scene, bool show) {
    overlay_ = show;
    if (roads_instance_) {
        scene.instances.set_transform(*roads_instance_, overlay_ ? Mat4{} : kHidden);
    }
}

} // namespace oe::viewer
