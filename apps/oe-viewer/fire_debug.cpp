#include "fire_debug.hpp"

#include "oe/render/math.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>

namespace oe::viewer {
namespace {

using namespace oe::render;

constexpr std::size_t kMaxQuads = 4096;
constexpr std::size_t kCircleSegs = 12;

std::uint32_t rgba(std::uint8_t r, std::uint8_t g, std::uint8_t b) {
    return static_cast<std::uint32_t>(r) | (static_cast<std::uint32_t>(g) << 8) |
           (static_cast<std::uint32_t>(b) << 16) | 0xff000000u;
}

std::uint32_t heat_color(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    const auto g = static_cast<std::uint8_t>(220.0f * (1.0f - 0.7f * t));
    const auto b = static_cast<std::uint8_t>(40.0f * (1.0f - t));
    return rgba(255, g, b);
}

std::uint32_t dose_color(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return rgba(static_cast<std::uint8_t>(40 + 215 * t), static_cast<std::uint8_t>(220 - 40 * t),
                static_cast<std::uint8_t>(255 * (1.0f - t)));
}

void write_quad(std::vector<render::Vertex>& verts, std::size_t& used, Vec3 p0, Vec3 p1, Vec3 p2, Vec3 p3,
                std::uint32_t color) {
    if (used + 4 > verts.size()) {
        return;
    }
    const Vec3 p[4] = {p0, p1, p2, p3};
    for (int i = 0; i < 4; ++i) {
        render::Vertex& v = verts[used + static_cast<std::size_t>(i)];
        v = {};
        v.position = p[i];
        v.normal = {0, 0, 1};
        v.color = color;
    }
    used += 4;
}

void write_flat_strip(std::vector<render::Vertex>& verts, std::size_t& used, Vec3 a, Vec3 b, float width,
                      std::uint32_t color) {
    Vec3 side{b.y - a.y, a.x - b.x, 0};
    const float len = std::sqrt(side.x * side.x + side.y * side.y);
    side = len > 0 ? side * (width * 0.5f / len) : Vec3{width * 0.5f, 0, 0};
    write_quad(verts, used, a - side, a + side, b + side, b - side, color);
}

void write_pillar(std::vector<render::Vertex>& verts, std::size_t& used, Vec3 base, float height, float width,
                  std::uint32_t color) {
    const Vec3 top = base + Vec3{0, 0, std::max(10.0f, height)};
    const Vec3 sx{width * 0.5f, 0, 0};
    const Vec3 sy{0, width * 0.5f, 0};
    write_quad(verts, used, base - sx, base + sx, top + sx, top - sx, color);
    write_quad(verts, used, base - sy, base + sy, top + sy, top - sy, color);
}

void write_ring(std::vector<render::Vertex>& verts, std::size_t& used, Vec3 center, float radius, float width,
                std::uint32_t color, float arc_fraction = 1.0f) {
    const std::size_t segs =
        std::max<std::size_t>(1, static_cast<std::size_t>(std::ceil(kCircleSegs * std::clamp(arc_fraction, 0.0f, 1.0f))));
    for (std::size_t k = 0; k < segs; ++k) {
        const float a0 = 2.0f * std::numbers::pi_v<float> * static_cast<float>(k) / kCircleSegs;
        const float a1 = 2.0f * std::numbers::pi_v<float> * static_cast<float>(k + 1) / kCircleSegs;
        write_flat_strip(verts, used, center + Vec3{std::cos(a0), std::sin(a0), 0} * radius,
                         center + Vec3{std::cos(a1), std::sin(a1), 0} * radius, width, color);
    }
}

const Mat4 kHidden = render::translation({0, 0, -1e7f});
constexpr float kAimRadius = 200.0f; // how near the cursor's ray a fire point counts

} // namespace

void FireDebug::prepare_setup(AssetLoader& loader, const model::Map& map, sim::SimSetup& setup, Scene& scene) {
    if (auto base_xml = loader.read("base:Specs/materials.xml")) {
        if (auto m = codec::legacy::read_fire_materials(*base_xml)) {
            base_materials_ = std::move(m->materials);
        }
    }
    if (auto xml = loader.read("Specs/materials.xml")) {
        if (auto m = codec::legacy::read_fire_materials(*xml)) {
            materials_ = std::move(m->materials);
        } else {
            scene.notes.push_back("Specs/materials.xml: " + m.error().message);
        }
    }
    setup.fire.materials = materials_ ? &*materials_ : nullptr;
    setup.fire.base_materials = base_materials_ ? &*base_materials_ : nullptr;
    setup.fire.prototypes = codec::legacy::fire_prototypes([&](const std::string& p) { return loader.read(p); }, map);
    setup.fire.map_fires = codec::legacy::map_fire_objects(map);
    scene.notes.push_back("fire: " + std::to_string(materials_ ? materials_->materials.size() : 0) +
                          " materials, " + std::to_string(setup.fire.prototypes.size()) + " prototypes, " +
                          std::to_string(setup.fire.map_fires.size()) + " map fires");
}

void FireDebug::init(const sim::World& world, const sim::FireSystem& fire, drivers::Renderer& renderer, Scene& scene) {
    targets_.clear();
    pos_by_id_.clear();
    for (std::uint32_t s = 0; s < world.size(); ++s) {
        const sim::ObjectId id = world.id(s);
        if (!fire.has_fire(id)) {
            continue;
        }
        const Vec3 p = world.position(s);
        pos_by_id_.emplace(id.value, p);
        float radius = 140.0f;
        if (const sim::FireId own = fire.own_fire(id)) {
            if (const auto info = fire.fire(own)) {
                radius = std::max(radius, info->inner_radius);
            }
        }
        const std::size_t nc = fire.num_fire_children(id);
        for (std::size_t k = 0; k < nc; ++k) {
            if (const auto info = fire.fire(fire.fire_child(id, k))) {
                radius = std::max(radius, info->inner_radius);
            }
        }
        const bool movable = world.mover_index(s) != sim::World::kNoSlot ||
                             world.kind(s) == sim::ObjectKind::Vehicle ||
                             world.kind(s) == sim::ObjectKind::Person;
        // Something that stands still is aimed at by its fire points: a building's are spread over
        // its walls and floors, so N lights the spot under the cursor and not the bush beside it.
        if (!movable && nc > 0) {
            for (std::size_t k = 0; k < nc; ++k) {
                const sim::FireId child = fire.fire_child(id, k);
                if (const auto info = fire.fire(child)) {
                    targets_.push_back({id, child, info->position, std::max(kAimRadius, info->inner_radius), false});
                }
            }
            continue;
        }
        targets_.push_back({id, sim::kNoFire, p, radius, movable});
    }
    for (const sim::FireId fid : fire.map_fires()) {
        if (const auto info = fire.fire(fid)) {
            targets_.push_back({sim::kNoObject, fid, info->position, std::max(100.0f, info->inner_radius), false});
        }
    }

    render::RenderMesh dyn;
    dyn.vertices.assign(kMaxQuads * 4, render::Vertex{});
    dyn.indices.reserve(kMaxQuads * 12);
    for (std::uint32_t q = 0; q < kMaxQuads; ++q) {
        const std::uint32_t v = q * 4;
        dyn.indices.insert(dyn.indices.end(), {v, v + 1, v + 2, v, v + 2, v + 3, v, v + 2, v + 1, v, v + 3, v + 2});
    }
    render::Material m;
    m.unlit = true;
    dyn.materials.push_back(m);
    dyn.submeshes.push_back({0, static_cast<std::uint32_t>(dyn.indices.size()), 0});
    dyn.bounds = scene.world_bounds;
    dyn.bounds.min.z -= 1000;
    dyn.bounds.max.z += 5000;
    if (auto handle = renderer.create_mesh(dyn, true)) {
        mesh_ = *handle;
        instance_ = scene.instances.add(*handle, Mat4{}, dyn.bounds, 0, render::Mobility::Dynamic, false);
        vertices_ = std::move(dyn.vertices);
    } else {
        scene.notes.push_back("fire debug overlay: " + handle.error().message);
    }
}

void FireDebug::handle_input(const drivers::InputFrame& in, Vec3 ray_origin, Vec3 ray_dir,
                             std::optional<Vec3> ground_hit, const sim::Snapshot& snapshot,
                             sim::SimRunner& runner) {
    if (in.was_pressed(drivers::Key::P)) {
        visible_ = !visible_;
    }
    if (in.was_pressed(drivers::Key::C) && ground_hit) {
        runner.submit(sim::cmd::ExplodeAt{*ground_hit + Vec3{0, 0, 30.0f}, 1000.0f, 0.0f});
    }
    if (!in.was_pressed(drivers::Key::N)) {
        return;
    }
    ignite_at(ray_origin, ray_dir, ground_hit, snapshot, runner);
}

bool FireDebug::ignite_at(Vec3 ray_origin, Vec3 ray_dir, std::optional<Vec3> ground_hit,
                          const sim::Snapshot& snapshot, sim::SimRunner& runner) {
    sim::ObjectId best_obj;
    sim::FireId best_fire;
    float best_score = 1.0f;

    for (const Target& t : targets_) {
        Vec3 pos = t.position;
        if (t.movable) {
            const sim::ObjectState* s = snapshot.find(t.object);
            if (!s || (s->flags & (sim::kHidden | sim::kInVehicle))) {
                continue;
            }
            pos = s->position;
        }
        // A fire point is where it is; an object's origin lies on the ground.
        const Vec3 centre = t.fire ? pos : pos + Vec3{0, 0, 80.0f};
        const Vec3 rel = centre - ray_origin;
        const float along = dot(rel, ray_dir);
        if (along > 0.0f) {
            const float off = length(rel - ray_dir * along);
            const float score = off / std::max(120.0f, t.radius);
            if (score < best_score) {
                best_score = score;
                best_obj = t.object;
                best_fire = t.fire;
            }
        }
    }

    if (!best_obj && !best_fire && ground_hit) {
        float best_d = 400.0f;
        for (const Target& t : targets_) {
            Vec3 pos = t.position;
            if (t.movable) {
                const sim::ObjectState* s = snapshot.find(t.object);
                if (!s || (s->flags & (sim::kHidden | sim::kInVehicle))) {
                    continue;
                }
                pos = s->position;
            }
            const float d = std::hypot(pos.x - ground_hit->x, pos.y - ground_hit->y);
            if (d < best_d) {
                best_d = d;
                best_obj = t.object;
                best_fire = t.fire;
            }
        }
    }

    if (best_obj || best_fire) {
        runner.submit(sim::cmd::Ignite{best_obj, best_fire, 0.0f});
        last_ignited_ = best_obj;
        return true;
    }
    return false;
}

void FireDebug::update(drivers::Renderer& renderer, Scene& scene, const sim::Snapshot& snapshot) {
    if (!instance_) {
        return;
    }
    scene.instances.set_transform(*instance_, visible_ ? Mat4{} : kHidden);
    if (!visible_) {
        return;
    }
    std::fill(vertices_.begin(), vertices_.end(), render::Vertex{});
    std::size_t used = 0;

    // 1. Burning emitters: ground ring (size) + heat-release pillar + smoke halo.
    for (const sim::FireEmitter& e : snapshot.fire_emitters) {
        const Vec3 c = e.position + Vec3{0, 0, 18.0f};
        const float r = std::max(55.0f, e.size);
        const std::uint32_t col = heat_color(std::clamp(e.heat_release / 10.0f, 0.0f, 1.0f));
        write_ring(vertices_, used, c, r, 14.0f, col);
        const float bar_h = 60.0f + std::min(1200.0f, e.heat_release * 45.0f);
        write_pillar(vertices_, used, c, bar_h, 24.0f, col);
        if (e.smoke > 0.05f) {
            write_ring(vertices_, used, c + Vec3{0, 0, 10.0f}, r + 35.0f, 10.0f, rgba(160, 165, 175));
        }
    }

    // 2. Unignited heated targets: ignition dose arc & thermometer pillar.
    for (const sim::IgnitionProgress& p : snapshot.ignition_progress) {
        const Vec3 c = p.position + Vec3{0, 0, 16.0f};
        const std::uint32_t col = dose_color(p.dose);
        write_ring(vertices_, used, c, 90.0f, 12.0f, col, p.dose);
        write_pillar(vertices_, used, c, 20.0f + 220.0f * p.dose, 16.0f, col);
    }

    // 3. Burn status on damaged/burnt objects.
    for (const sim::BurnAmount& b : snapshot.burn_amounts) {
        Vec3 pos{};
        if (const sim::ObjectState* s = snapshot.find(b.object)) {
            pos = s->position;
        } else if (const auto it = pos_by_id_.find(b.object.value); it != pos_by_id_.end()) {
            pos = it->second;
        } else {
            continue;
        }
        const std::uint32_t col =
            b.status == sim::BurnStatus::FullBurned ? rgba(70, 70, 75) : rgba(235, 150, 40);
        write_ring(vertices_, used, pos + Vec3{0, 0, 12.0f}, 115.0f, 10.0f + 10.0f * b.amount, col);
    }

    renderer.update_vertices(mesh_, vertices_);
}

std::string FireDebug::status(const sim::Snapshot& snapshot) const {
    if (snapshot.fire_emitters.empty() && snapshot.ignition_progress.empty() && snapshot.burn_amounts.empty()) {
        return visible_ ? ", N ignite, P fire overlay" : "";
    }
    float total_mw = 0.0f;
    for (const auto& e : snapshot.fire_emitters) {
        total_mw += e.heat_release;
    }
    char buf[128];
    std::snprintf(buf, sizeof buf, ", fire %zu (%.1f MW), heating %zu, burnt %zu%s",
                  snapshot.fire_emitters.size(), static_cast<double>(total_mw),
                  snapshot.ignition_progress.size(), snapshot.burn_amounts.size(),
                  visible_ ? "" : " [hidden]");
    return buf;
}

} // namespace oe::viewer
