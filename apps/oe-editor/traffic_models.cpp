#include "traffic_models.hpp"

#include "oe/render/math.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace oe::editor_app {

using render::operator*;

namespace {

using Kind = roads::Preview::Kind;
constexpr float kMetre = model::kRoadUnitsPerMetre;

// How many different ones of a kind are loaded: enough to look mixed, few enough to be there at once.
constexpr std::size_t kMost[] = {18, 4, 10, 8}; // by Kind

std::optional<Kind> kind_of(std::string_view folder, std::string_view name) {
    for (const char* part : {"door", "wheel", "driver", "super", "anim", "_m0", "_m1", "contam"}) {
        if (name.find(part) != std::string_view::npos) return std::nullopt; // parts and mission versions
    }
    if (folder == "civil - cars") return Kind::Car;
    if (folder == "civil - trucks") {
        if (name.find("bus") != std::string_view::npos) return Kind::Bus;
        return name.starts_with("tractor") || name.starts_with("convoy") ? std::nullopt : std::optional(Kind::Truck);
    }
    if (folder == "civil - special" && name.starts_with("civil")) return Kind::Car;
    if (folder == "police" || folder == "ambulance" || folder == "fire department") return Kind::Emergency;
    return std::nullopt;
}

Mat3 columns(Vec3 x, Vec3 y, Vec3 z) {
    return {{{{x.x, y.x, z.x}, {x.y, y.y, z.y}, {x.z, y.z, z.z}}}};
}

} // namespace

TrafficModels::TrafficModels(MapView& view) : view_(view) {}

void TrafficModels::collect() {
    collected_ = true;
    constexpr std::string_view kRoot = "prototypes/vehicles/";
    std::array<std::vector<std::string>, std::size(kMost)> found;
    for (const std::string& path : view_.files().list()) {
        const std::string key = viewer::asset_key(path);
        const std::size_t slash = key.rfind('/');
        if (!key.starts_with(kRoot) || !key.ends_with(".e4p") || slash < kRoot.size()) continue;
        if (const auto kind = kind_of(std::string_view(key).substr(kRoot.size(), slash - kRoot.size()),
                                      std::string_view(key).substr(slash + 1))) {
            found[static_cast<std::size_t>(*kind)].push_back(path);
        }
    }
    for (std::size_t k = 0; k < found.size(); ++k) {
        auto& list = found[k];
        std::sort(list.begin(), list.end());
        const std::size_t n = std::min(list.size(), kMost[k]); // spread over the types and colours
        for (std::size_t i = 0; i < n; ++i) {
            wanted_.push_back({static_cast<Kind>(k), list[i * list.size() / n]});
        }
    }
}

bool TrafficModels::load(roads::Preview& preview) {
    if (!collected_) collect();
    std::erase_if(wanted_, [&](const Wanted& w) {
        const auto p = view_.prototype_ready(w.path);
        if (!p) return false;
        if (p->status != assets::Prototype::Status::Ok) return true;
        std::vector<viewer::Scene::Part> parts;
        view_.place_extra(*p, parts);
        Aabb box{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
        int wheels = 0;
        float front = -1e30f, back = 1e30f;
        for (const auto& part : parts) {
            view_.scene().instances.set_visible(part.id, false);
            if (part.wheel) {
                ++wheels;
                front = std::max(front, part.hub.x), back = std::min(back, part.hub.x);
            }
            if (!part.model || !part.child_on) continue;
            const Aabb& b = part.model->render.bounds;
            for (int i = 0; i < 8; ++i) {
                const Vec3 q = render::transform_point(
                    part.offset, {i & 1 ? b.max.x : b.min.x, i & 2 ? b.max.y : b.min.y, i & 4 ? b.max.z : b.min.z});
                box.min = {std::min(box.min.x, q.x), std::min(box.min.y, q.y), std::min(box.min.z, q.z)};
                box.max = {std::max(box.max.x, q.x), std::max(box.max.y, q.y), std::max(box.max.z, q.z)};
            }
        }
        const float length = box.max.x - box.min.x;
        // Helicopters, boats and loose parts have no wheels.
        if (wheels >= 3 && length > 2 * kMetre && length < 20 * kMetre) {
            Model m;
            m.prototype = p;
            m.origin = {(box.min.x + box.max.x) / 2, 0, box.min.z};
            m.wheelbase = front - back;
            m.copies.push_back(std::move(parts));
            models_.push_back(std::move(m));
            fleet_.push_back({w.kind, length});
        }
        return true;
    });
    if (!wanted_.empty()) return false;
    if (preview.fleet().size() != fleet_.size()) preview.set_fleet(fleet_);
    return true;
}

void TrafficModels::show(const roads::Preview& preview, float dt) {
    ++frame_;
    auto& instances = view_.scene().instances;
    for (Model& m : models_) m.used = 0;
    for (const auto& v : preview.vehicles()) {
        if (!drawn(v)) continue;
        Model& m = models_[v.model];
        if (m.used == m.copies.size()) {
            m.copies.emplace_back();
            view_.place_extra(*m.prototype, m.copies.back());
        }
        auto& parts = m.copies[m.used++];
        Motion& motion = motion_[v.id];
        const bool fresh = motion.frame == 0;
        motion.frame = frame_;
        motion.turned = std::fmod(motion.turned + v.speed * dt, 1000 * kMetre);
        if (!fresh && dt > 0 && v.speed > 0.5f * kMetre) {
            const float turn = std::remainder(v.heading - motion.heading, 2 * std::numbers::pi_v<float>);
            const float steer = std::clamp(std::atan(turn / dt * m.wheelbase / v.speed), -0.6f, 0.6f);
            motion.steer += (steer - motion.steer) * std::min(1.0f, dt * 8);
        }
        motion.heading = v.heading;

        const float c = std::cos(v.heading), s = std::sin(v.heading), cp = std::cos(v.pitch), sp = std::sin(v.pitch);
        const Mat3 facing = columns({c * cp, s * cp, sp}, {-s, c, 0}, {-c * sp, -s * sp, cp});
        const Mat4 world = render::affine(facing, v.position) * render::translation({-m.origin.x, -m.origin.y, -m.origin.z});
        for (const auto& part : parts) {
            if (part.wheel && part.radius > 1) {
                const float spin = std::fmod(motion.turned / part.radius, 2 * std::numbers::pi_v<float>);
                const float steer = part.steers ? motion.steer : 0;
                const Mat3 rolls = columns({std::cos(spin), 0, -std::sin(spin)}, {0, 1, 0}, {std::sin(spin), 0, std::cos(spin)});
                const Mat3 steers = columns({std::cos(steer), std::sin(steer), 0}, {-std::sin(steer), std::cos(steer), 0}, {0, 0, 1});
                instances.set_transform(part.id, world * render::affine(steers, part.hub) * render::affine(rolls, {}) *
                                                     render::translation({-part.hub.x, -part.hub.y, -part.hub.z}) * part.offset);
            } else {
                instances.set_transform(part.id, world * part.offset);
            }
            instances.set_visible(part.id, part.child_on && part.burn_visible);
        }
    }
    for (Model& m : models_) {
        for (std::size_t i = m.used; i < m.shown; ++i) {
            for (const auto& part : m.copies[i]) instances.set_visible(part.id, false);
        }
        m.shown = m.used;
    }
    std::erase_if(motion_, [&](const auto& x) { return x.second.frame != frame_; });
}

void TrafficModels::hide() {
    for (Model& m : models_) {
        for (std::size_t i = 0; i < m.shown; ++i) {
            for (const auto& part : m.copies[i]) view_.scene().instances.set_visible(part.id, false);
        }
        m.shown = 0;
    }
    motion_.clear();
}

} // namespace oe::editor_app
