#include "hose_view.hpp"

#include "oe/render/math.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

namespace oe::viewer {
namespace {

using render::length;
using render::normalize;
using render::operator+;
using render::operator-;
using render::operator*;

constexpr float kWidth = 9; // legacy hose and native C profile
constexpr float kNear = 2500, kMid = 6000; // Auto: tube closer than this
constexpr const char* kCoupling = "mod:Prototypes/Objects/Equipment/firehose_connector01.e4p";
constexpr std::size_t kMaxHoses = 256;

std::uint64_t mix(std::uint64_t h, float v) {
    return (h ^ static_cast<std::uint64_t>(static_cast<std::int64_t>(std::lround(v)))) * 0x100000001b3ull;
}

const Mat4 kAway = render::affine(Mat3{}, {0, 0, -1.0e7f});

} // namespace

void HoseView::start(AssetLoader& loader, drivers::Renderer& renderer, Scene& scene) {
    const auto picture = loader.texture("mod:Textures/firehose.dds");
    if (picture && picture->ok()) {
        const auto all = picture->texture();
        auto handle = all ? renderer.create_texture(*all)
                                       : renderer.create_texture(picture->picture());
        if (handle) {
            texture_ = *handle;
            return;
        }
    }
    scene.notes.push_back("hoses: no Textures/firehose.dds, drawn plain");
}

render::HoseShape HoseView::shape(std::size_t lod) const {
    render::HoseShape s;
    s.width = kWidth;
    if (lod == 0) {
        s.sides = 8, s.spacing = 25, s.samples = 128;
    } else if (lod == 1) {
        s.sides = 4, s.spacing = 45, s.samples = 80;
    } else {
        s.sides = 0, s.spacing = 45, s.samples = 80;
    }
    return s;
}

std::optional<HoseView::Slot> HoseView::take_slot(drivers::Renderer& renderer, Scene& scene, std::size_t lod, std::uint32_t color) {
    auto& pool = free_[lod];
    if (auto match = std::ranges::find(pool, color, &Slot::color); match != pool.end()) {
        const Slot slot = *match;
        pool.erase(match);
        return slot;
    }
    const render::HoseShape s = shape(lod);
    render::RenderMesh mesh;
    mesh.vertices.assign(render::hose_vertex_count(s), render::Vertex{});
    mesh.indices = render::hose_indices(s);
    render::Material material;
    material.texture = texture_;
    if (texture_ == render::kNoTexture) {
        material.color = {0.5f, 0.47f, 0.4f, 1};
    }
    if (color) {
        material.texture = render::kNoTexture;
        auto channel = [&](int shift) { return static_cast<float>((color >> shift) & 255) / 255; };
        material.color = {channel(16), channel(8), channel(0), 1};
    }
    mesh.materials.push_back(material);
    mesh.submeshes.push_back({0, static_cast<std::uint32_t>(mesh.indices.size()), 0});
    mesh.bounds = scene.world_bounds;
    mesh.bounds.min.z -= 1000;
    mesh.bounds.max.z += 5000;
    auto handle = renderer.create_mesh(mesh, true);
    if (!handle) {
        return std::nullopt;
    }
    const auto instance =
        scene.instances.add(*handle, kAway, mesh.bounds, 0, render::Mobility::Dynamic, false);
    render::RayMaterialSource colour;
    colour.average = material.texture == render::kNoTexture ? Vec3{1, 1, 1} : Vec3{0.4f, 0.38f, 0.33f};
    scene.ray_models.set(*handle, render::make_ray_model(std::make_shared<render::RenderMesh>(std::move(mesh)),
                                                         {colour}));
    return Slot{*handle, instance, color};
}

void HoseView::one(drivers::Renderer& renderer, Scene& scene, MapStream& stream,
                   const sim::Snapshot::HoseLine& line, const std::unordered_map<std::uint32_t, Vec3>& hands,
                   Vec3 eye) {
    const float width = line.size == sim::HoseSize::D ? kWidth * 25 / 42 :
                        line.size == sim::HoseSize::B ? kWidth * 75 / 42 : kWidth;
    const float lift = width * 0.5f + 1; // lies on the ground
    const bool hydrant = line.connector < 0;

    control_.clear();
    Vec3 from = line.from;
    if (hydrant) {
        from.z += 30; // its outlet
    }
    control_.push_back(from);
    for (const Vec3& p : line.path) {
        control_.push_back(p + Vec3{0, 0, lift});
    }
    const auto hand = hands.find(line.holder.value);
    // Without a holder to draw (a splitter's stand-in) it lies flat into what stands there.
    const Vec3 end = !line.in_hand          ? line.to + Vec3{0, 0, lift}
                     : hand != hands.end() ? hand->second
                                           : line.to + Vec3{0, 0, 40};
    const Vec3 last = line.path.empty() ? line.from : line.path.back();
    const Vec3 back{last.x - line.to.x, last.y - line.to.y, 0};
    const float away = length(back);
    // Rises to the hands gradually, from the ground a couple of steps behind the holder.
    if (line.in_hand && away > 70) {
        const float far = std::min(110.0f, away * 0.8f);
        control_.push_back(line.to + back * (far / away) + Vec3{0, 0, lift});
        const float rise = std::max(0.0f, end.z - line.to.z - lift);
        control_.push_back(line.to + back * (38 / away) + Vec3{0, 0, lift + rise * 0.45f});
    }
    control_.push_back(end);

    float nearest = 1.0e9f;
    for (const Vec3& p : control_) {
        nearest = std::min(nearest, length(p - eye));
    }
    std::size_t lod = 2;
    if (style_ == Style::Tube) {
        lod = 0;
    } else if (style_ == Style::Auto) {
        lod = nearest < kNear ? 0 : nearest < kMid ? 1 : 2;
    }

    Shown& shown = shown_[line.id];
    shown.seen = true;
    std::uint64_t signature = 0xcbf29ce484222325ull + lod * 7919;
    for (const Vec3& p : control_) {
        signature = mix(mix(mix(signature, p.x), p.y), p.z);
    }
    if (shown.lod != lod) {
        if (shown.lod < kLods) {
            scene.instances.set_transform(shown.slot.instance, kAway);
            free_[shown.lod].push_back(shown.slot);
            shown.lod = kLods;
        }
        const auto slot = take_slot(renderer, scene, lod, line.color);
        if (!slot) {
            return;
        }
        shown.slot = *slot;
        shown.lod = lod;
        shown.signature = 0;
        scene.instances.set_transform(slot->instance, Mat4{});
    }
    if (shown.signature == signature) {
        return;
    }
    shown.signature = signature;
    ++rebuilds_;
    render::HoseShape s = shape(lod);
    s.width = width;
    render::sample_hose(control_, s.spacing, s.samples, samples_);
    vertices_.resize(render::hose_vertex_count(s));
    render::build_hose(samples_, s, vertices_);
    renderer.update_vertices(shown.slot.mesh, vertices_);
    scene.ray_models.update_vertices(shown.slot.mesh, vertices_);

    // The coupling at the source, turned along the hose.
    if (!shown.coupling) {
        shown.coupling = stream.take_attachment(kCoupling, scene);
    }
    if (shown.coupling && samples_.size() > 1) {
        const Vec3 way = samples_[1] - samples_[0];
        const float yaw = std::atan2(way.y, way.x);
        Mat3 turn;
        turn.m[0][0] = std::cos(yaw), turn.m[0][1] = -std::sin(yaw);
        turn.m[1][0] = std::sin(yaw), turn.m[1][1] = std::cos(yaw);
        scene.instances.set_transform(shown.coupling->id, render::affine(turn, from) * shown.coupling->offset);
    }
    // And one at the far end, so the hose ends in a fitting and not in an open pipe.
    if (!shown.nozzle) {
        shown.nozzle = stream.take_attachment(kCoupling, scene);
    }
    if (shown.nozzle && samples_.size() > 1) {
        const Vec3 tip = samples_.back();
        const Vec3 way = tip - samples_[samples_.size() - 2];
        const float flat = std::hypot(way.x, way.y), whole = std::max(length(way), 0.001f);
        const float c = flat > 0.001f ? way.x / flat : 1.0f, s_ = flat > 0.001f ? way.y / flat : 0.0f;
        const float up = way.z / whole, along = flat / whole;
        Mat3 turn; // x along the hose, y sideways, z = x cross y
        turn.m[0][0] = c * along, turn.m[0][1] = -s_, turn.m[0][2] = -c * up;
        turn.m[1][0] = s_ * along, turn.m[1][1] = c, turn.m[1][2] = -s_ * up;
        turn.m[2][0] = up, turn.m[2][1] = 0, turn.m[2][2] = along;
        scene.instances.set_transform(shown.nozzle->id, render::affine(turn, tip) * shown.nozzle->offset);
    }
}

// Made-up hoses: walks that wander from points around `centre`, the far ends moving.
void HoseView::add_stress(Vec3 centre) {
    stress_lines_.resize(std::min<std::size_t>(stress_, kMaxHoses));
    const auto side = static_cast<std::uint32_t>(std::ceil(std::sqrt(static_cast<float>(stress_lines_.size()))));
    for (std::uint32_t i = 0; i < stress_lines_.size(); ++i) {
        auto& line = stress_lines_[i];
        line.id = 1000000 + i;
        line.holder = sim::kNoObject;
        line.connector = 0;
        const float half = static_cast<float>(side) * 0.5f;
        const Vec3 origin = centre + Vec3{(static_cast<float>(i % side) - half) * 260,
                                          (static_cast<float>(i / side) - half) * 260, 0};
        const auto grounded = [&](Vec3 q) {
            if (ground_) {
                q.z = ground_(q.x, q.y);
            }
            return q;
        };
        line.from = grounded(origin) + Vec3{0, 0, 50};
        line.path.clear();
        Vec3 at = origin;
        float heading = static_cast<float>(i);
        for (int k = 0; k < 20; ++k) {
            heading += std::sin(static_cast<float>(k + i) * 1.7f) * 0.8f;
            at = grounded(at + Vec3{std::cos(heading), std::sin(heading), 0} * 120);
            line.path.push_back(at);
        }
        const float phase = static_cast<float>(frames_) * 0.05f + static_cast<float>(i);
        line.to = grounded(at + Vec3{80 + std::sin(phase) * 30, std::cos(phase) * 30, 0});
    }
}

void HoseView::draw(drivers::Renderer& renderer, Scene& scene, MapStream& stream,
                    const std::vector<sim::Snapshot::HoseLine>& hoses,
                    const std::unordered_map<std::uint32_t, Vec3>& hands, Vec3 eye) {
    const auto began = std::chrono::steady_clock::now();
    ++frames_;
    for (std::size_t i = 0; i < hoses.size() && i < kMaxHoses; ++i) {
        one(renderer, scene, stream, hoses[i], hands, eye);
    }
    if (stress_ > 0) {
        add_stress(scene.camera.pivot);
        for (const auto& line : stress_lines_) {
            one(renderer, scene, stream, line, hands, eye);
        }
    }
    for (auto it = shown_.begin(); it != shown_.end();) {
        Shown& shown = it->second;
        if (shown.seen) {
            shown.seen = false;
            ++it;
            continue;
        }
        if (shown.lod < kLods) {
            scene.instances.set_transform(shown.slot.instance, kAway);
            free_[shown.lod].push_back(shown.slot);
        }
        for (const auto& fitting : {shown.coupling, shown.nozzle}) {
            if (fitting) {
                stream.give_back_attachment(kCoupling, *fitting, scene);
            }
        }
        it = shown_.erase(it);
    }
    micros_ += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - began).count();
}

std::string HoseView::summary() const {
    std::size_t lods[kLods] = {};
    for (const auto& [id, shown] : shown_) {
        if (shown.lod < kLods) {
            ++lods[shown.lod];
        }
    }
    const double frames = static_cast<double>(std::max<std::uint64_t>(frames_, 1));
    char text[200];
    std::snprintf(text, sizeof text,
                  "hoses: %zu (tube8 %zu, tube4 %zu, strip %zu), %.1f rebuilt and %.0f us CPU per frame",
                  shown_.size(), lods[0], lods[1], lods[2], static_cast<double>(rebuilds_) / frames,
                  micros_ / frames);
    return text;
}

} // namespace oe::viewer
