#include "loading_view.hpp"

#include "oe/codec/legacy/ui.hpp"
#include "oe/codec/legacy/units.hpp"
#include "oe/model/vehicle_type.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <numbers>
#include <utility>
#include <vector>

namespace oe::viewer {
namespace {

namespace type = model::vehicle_type;
constexpr std::int32_t kTypes[] = {type::kTlf,          type::kLf,           type::kTurntableLadder,
                                   type::kRw,           type::kAmbulanceRtw, type::kAmbulanceNef,
                                   type::kAmbulanceItw, type::kPoliceCar,    type::kPoliceMtw};
constexpr float kPi = std::numbers::pi_v<float>;
constexpr double kTurnSeconds = 16;                    // once around
constexpr Vec3 kBackground{0.0048f, 0.0063f, 0.0076f}; // linear, the menus' dark

Aabb box_of(const PrototypePart& part) {
    const Aabb& b = part.model->render.bounds;
    Aabb out{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
    for (int i = 0; i < 8; ++i) {
        const Vec3 c =
            render::transform_point(part.transform, {i & 1 ? b.max.x : b.min.x, i & 2 ? b.max.y : b.min.y,
                                                     i & 4 ? b.max.z : b.min.z});
        out.min = {std::min(out.min.x, c.x), std::min(out.min.y, c.y), std::min(out.min.z, c.z)};
        out.max = {std::max(out.max.x, c.x), std::max(out.max.y, c.y), std::max(out.max.z, c.z)};
    }
    return out;
}

// Longer than high: a mast or a crate may have a vehicle's type too.
bool looks_like_vehicle(const Prototype& p) {
    if (p.status != Prototype::Status::Ok || p.parts.empty()) {
        return false;
    }
    const Aabb b = box_of(p.parts.front());
    return std::max(b.max.x - b.min.x, b.max.y - b.min.y) > (b.max.z - b.min.z) * 1.2f;
}

} // namespace

// The vehicle as it drives. Mods hang things on it that a script shows later (a bottle in the grass,
// cones on the road): under or beside it they would lift the ground away from the wheels.
std::shared_ptr<const Prototype> as_driven(const std::shared_ptr<const Prototype>& p, Aabb* bounds) {
    if (p->status != Prototype::Status::Ok || p->parts.empty()) {
        return p;
    }
    auto out = std::make_shared<Prototype>(*p);
    const Aabb body = box_of(out->parts.front());
    if (bounds) *bounds = body;
    const float slack = (body.max.z - body.min.z) * 0.15f;
    bool main = true; // the body itself stays
    std::erase_if(out->parts, [&](const PrototypePart& part) {
        if (std::exchange(main, false)) {
            return false;
        }
        const Aabb b = box_of(part);
        // Match Scene::place: a vehicle carries its ordinary Children even with Instantiate off.
        // A long attachment may reach the body even when its centre lies beyond the bumper.
        if ((!p->vehicle && part.child >= 0 && !part.child_instantiated) || b.max.z < body.min.z ||
            b.max.x < body.min.x - slack || b.min.x > body.max.x + slack ||
            b.max.y < body.min.y - slack || b.min.y > body.max.y + slack) return true;
        // Frame the visible geometry, not the much larger spheres used for culling.
        if (bounds && part.initially_visible() && (part.burn_states & 1)) {
            auto& [lo, hi] = *bounds;
            lo = {std::min(lo.x, b.min.x), std::min(lo.y, b.min.y), std::min(lo.z, b.min.z)};
            hi = {std::max(hi.x, b.max.x), std::max(hi.y, b.max.y), std::max(hi.z, b.max.z)};
        }
        return false;
    });
    return out;
}

std::string LoadingView::choose(AssetLoader& loader, std::uint32_t pick) {
    const codec::legacy::FileReader read = [&loader](const std::string& p) { return loader.read(p); };
    const auto catalog = codec::legacy::load_unit_catalog(loader.vfs().list(), read, nullptr, 0);
    std::vector<const model::UnitEntry*> units;
    for (const auto& u : catalog.units) {
        if (u.vehicle && !u.hidden && !u.prototype.empty()) {
            units.push_back(&u);
        }
    }
    std::string any;
    int tried = 0; // each look at a model takes its time
    for (std::size_t i = 0; i < units.size() && tried < 5; ++i) {
        const std::string& path = units[(pick + i) % units.size()]->prototype;
        const auto data = codec::legacy::prototype_data(read, path);
        if (data.unit && data.unit->mover_class != model::MoverClass::Airplane &&
            std::find(std::begin(kTypes), std::end(kTypes), data.unit->type) != std::end(kTypes)) {
            if (looks_like_vehicle(*loader.prototype(path))) {
                return path;
            }
            any = any.empty() ? path : any;
            ++tried;
        }
    }
    return any;
}

Result<void> LoadingView::open(AssetLoader& loader, GpuAssets& gpu, drivers::Renderer& renderer,
                               const std::string& prototype) {
    loader_ = &loader;
    vehicle_ = as_driven(loader.prototype(prototype));
    ViewOptions view;
    view.daylight = false;
    if (auto loaded = load_prototype_view(loader, gpu, renderer, vehicle_, prototype, view, scene_);
        !loaded) {
        return loaded;
    }
    const Aabb& b = scene_.world_bounds;
    radius_ =
        std::max(1.0f, render::length({b.max.x - b.min.x, b.max.y - b.min.y, b.max.z - b.min.z}) * 0.5f);
    scene_.camera.pivot = {(b.min.x + b.max.x) * 0.5f, (b.min.y + b.max.y) * 0.5f,
                           (b.min.z + b.max.z) * 0.5f};
    scene_.camera.pivot.z += radius_ * 0.02f;
    scene_.camera.fov = 0.42f; // a long lens: the vehicle stays in proportion
    auto shadows = render::ShadowConfig::for_quality(render::ShadowQuality::High);
    shadows.tile_budget = 1024; // one vehicle: all at once
    scene_.shadows.configure(shadows);
    lights_.emergency_shadows = render::LightFrameBuilder::ShadowCasters::All;
    std::vector<std::string> names;
    bool enhanced = true;
    (void)ViewLights::parse("head", lights_.forced_groups, enhanced, names);
    return {};
}

render::FrameParams LoadingView::frame(double seconds, double dt, bool emergency, std::uint32_t width,
                                       std::uint32_t height) {
    const float aspect = static_cast<float>(width) / static_cast<float>(std::max(1u, height));
    const float turn = static_cast<float>(seconds / kTurnSeconds) * 2 * kPi;
    scene_.camera.look_along(0.75f * kPi + turn, 0.16f);
    // The whole vehicle fits at every angle, also in a narrow window.
    scene_.camera.distance = radius_ / std::sin(0.21f) * 0.98f / std::min(1.0f, aspect / 1.6f);
    scene_.time_s = seconds;
    std::vector<std::string> names;
    bool enhanced = true;
    lights_.forced_groups = 0;
    (void)ViewLights::parse(emergency ? "head,blue" : "head", lights_.forced_groups, enhanced, names);

    auto p = scene_.frame(aspect);
    // A studio at night: a lamp above that puts the vehicle's shadow under it, a weaker one from
    // the camera's side for the flanks, and the vehicle's own.
    const Vec3 eye = scene_.camera.eye(), at = scene_.camera.pivot;
    const Vec3 view = render::normalize(Vec3{at.x - eye.x, at.y - eye.y, 0});
    p.light_count = 2;
    p.lights[0].direction = render::normalize(Vec3{0.28f, -0.34f, -1}); // still, so its shadow is kept
    p.lights[0].color = {0.72f, 0.78f, 0.88f};
    p.lights[1].direction = render::normalize(Vec3{view.x + view.y * 0.6f, view.y - view.x * 0.6f, -0.12f});
    p.lights[1].color = {0.55f, 0.58f, 0.64f};
    p.sky_ambient = {0.09f, 0.1f, 0.12f};
    p.ground_ambient = {0.03f, 0.03f, 0.035f};
    p.background = kBackground;
    p.fog_start = scene_.camera.distance + radius_ * 0.8f;
    p.fog_end = scene_.camera.distance + radius_ * 3.2f;
    p.bloom = 1;
    p.wetness = 0.45f;
    p.smaa = render::smaa_params(render::SmaaQuality::High);

    lights_.begin(*loader_, scene_.camera, aspect, height, seconds, dt, true);
    lights_.add(*vehicle_, Mat4{}, {}, false, false, ViewLights::MeshInstances{scene_.instances});
    lights_.end();
    p.object_lights = lights_.frame();
    list_ = &scene_.visible(aspect);
    render::ShadowView v;
    v.sun_direction = p.lights[0].direction;
    v.eye = eye;
    v.focus = at;
    v.pixel_angle = 2 * std::tan(scene_.camera.lens_fov() * 0.5f) / static_cast<float>(std::max(height, 1u));
    v.near_distance = scene_.camera.eye_distance() * 0.1f;
    v.dt = dt;
    v.light_index = 0;
    scene_.shadows.set_world_bounds(scene_.shadow_bounds);
    scene_.shadows.prepare(v, scene_.instances, own_shadows_);
    shadows_ = own_shadows_.quality == render::ShadowQuality::Off ? nullptr : &own_shadows_;
    p.vehicle_shadows = lights_.vehicle_shadows(scene_.instances, scene_.camera.pivot, true);
    return p;
}

} // namespace oe::viewer
