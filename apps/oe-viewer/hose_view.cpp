#include "hose_view.hpp"

#include "oe/render/math.hpp"

#include <algorithm>
#include <array>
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

constexpr std::array<float, 3> kFar{2500, 6000, 14000}; // Auto: where the next coarser shape begins
constexpr float kPartLength = 1500;            // about so much hose in one mesh
constexpr std::size_t kPartPoints = 100;       // and at most so many points
constexpr std::uint32_t kMinSamples = 16, kMaxSamples = 256; // of a mesh; powers of two between
constexpr std::uint32_t kLodChanges = 8;       // parts changing only their shape, a frame
constexpr const char* kCoupling = "mod:Prototypes/Objects/Equipment/firehose_connector01.e4p";
constexpr std::size_t kMaxHoses = 1024;

std::uint64_t mix(std::uint64_t h, float v) {
    return (h ^ static_cast<std::uint64_t>(static_cast<std::int64_t>(std::lround(v)))) * 0x100000001b3ull;
}

float distance_to(const Aabb& box, Vec3 p) {
    const Vec3 d{std::max({box.min.x - p.x, 0.0f, p.x - box.max.x}),
                 std::max({box.min.y - p.y, 0.0f, p.y - box.max.y}),
                 std::max({box.min.z - p.z, 0.0f, p.z - box.max.z})};
    return length(d);
}

std::uint32_t rgba(std::uint32_t rgb) {
    return (rgb >> 16 & 255) | (rgb & 0xff00) | (rgb & 255) << 16 | 0xff000000;
}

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

std::size_t HoseView::wanted_lod(const Part& part, Vec3 eye) const {
    if (style_ != Style::Auto) {
        return style_ == Style::Tube ? 0 : 2;
    }
    const float away = distance_to(part.bounds, eye);
    const auto at = [](float d) {
        std::size_t lod = 0;
        while (lod < kFar.size() && d >= kFar[lod]) ++lod;
        return lod;
    };
    // It keeps its shape until the camera is clearly past the border.
    if (part.lod < kLods && part.lod >= at(away * 0.9f) && part.lod <= at(away * 1.1f)) {
        return part.lod;
    }
    return at(away);
}

render::HoseShape HoseView::shape(const sim::HoseLook& look, float width, std::size_t lod) const {
    static constexpr std::array<float, kLods> kSpacing{1, 1.8f, 3, 6};
    const auto sides = static_cast<std::uint32_t>(std::clamp(look.sides, 3, 32));
    render::HoseShape s;
    s.width = width;
    s.sides = lod == 0 ? sides : lod == 1 ? std::max(3u, sides / 2) : 0;
    s.spacing = std::max(look.spacing, 1.0f) * kSpacing[lod];
    s.samples = std::clamp(static_cast<std::uint32_t>(std::max(look.samples, 2)), 2u, kMaxSamples);
    s.curve = look.curve;
    s.flat_height = look.flat_height;
    return s;
}

std::optional<HoseView::Slot> HoseView::take_slot(drivers::Renderer& renderer, Scene& scene, std::uint32_t sides,
                                                  std::uint32_t samples, std::uint32_t color) {
    const auto match = std::ranges::find_if(free_, [&](const Slot& s) {
        return s.sides == sides && s.samples == samples && s.color == color;
    });
    if (match != free_.end()) {
        const Slot slot = *match;
        *match = free_.back();
        free_.pop_back();
        scene.instances.set_visible(slot.instance, true);
        return slot;
    }
    render::HoseShape s;
    s.sides = sides;
    s.samples = samples;
    render::RenderMesh mesh;
    mesh.vertices.assign(render::hose_vertex_count(s), render::Vertex{});
    mesh.indices = render::hose_indices(s);
    render::Material material;
    material.texture = color ? render::kNoTexture : texture_;
    if (color == 0 && texture_ == render::kNoTexture) {
        material.color = {0.5f, 0.47f, 0.4f, 1};
    } else if (color && color != kPlain) {
        const auto channel = [&](int shift) { return static_cast<float>((color >> shift) & 255) / 255; };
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
        scene.instances.add(*handle, Mat4{}, mesh.bounds, 0, render::Mobility::Dynamic, false);
    render::RayMaterialSource colour;
    colour.average = material.texture == render::kNoTexture ? Vec3{1, 1, 1} : Vec3{0.4f, 0.38f, 0.33f};
    scene.ray_models.set(*handle, render::make_ray_model(std::make_shared<render::RenderMesh>(std::move(mesh)),
                                                         {colour}));
    return Slot{*handle, instance, sides, samples, color};
}

void HoseView::give_back(Scene& scene, Part& part) {
    if (part.slot) {
        scene.instances.set_visible(part.slot->instance, false);
        free_.push_back(*part.slot);
        part.slot.reset();
    }
    part.lod = kLods;
}

// Moves the drawn points toward those of the simulation, which come only with its ticks. Only while
// water rushes in: a holder's walk just adds points. True while there is still some way to go.
bool HoseView::ease(Shown& shown, const sim::Snapshot::HoseLine& line) const {
    const bool surging = shown.easing ||
                         std::ranges::any_of(line.segments, [](const auto& s) { return s.sway > 0; });
    bool far = false;
    if (shown.built && surging && shown.path.size() == line.path.size()) {
        const float share = 1 - std::exp(-step_ * 16);
        for (std::size_t i = 0; i < line.path.size(); ++i) {
            const Vec3 way = line.path[i] - shown.path[i];
            const float left = length(way);
            if (left > 200) { // another hose, not the same one a tick later
                far = false;
                break;
            }
            shown.path[i] = shown.path[i] + way * share;
            far = far || left > 0.5f;
        }
    }
    if (!far) {
        shown.path = line.path;
    }
    return far;
}

// The points the hose runs through, from the source to the hand.
void HoseView::trace(const sim::Snapshot::HoseLine& line, const std::vector<Vec3>& path, float width, Vec3 from, Vec3 end) {
    const float lift = width * 0.5f + 1; // lies on the ground
    control_.clear();
    piece_.clear();
    laid_.clear();
    const auto add = [&](Vec3 p, std::size_t piece, bool must = false) {
        if (!control_.empty() && length(p - control_.back()) <= 1) {
            if (must) control_.back() = p;
            return;
        }
        laid_.push_back(control_.empty() ? 0 : laid_.back() + length(p - control_.back()));
        control_.push_back(p);
        piece_.push_back(static_cast<std::uint32_t>(piece));
    };
    add(from, 0);
    for (std::size_t i = 0; i < path.size(); ++i) {
        add(path[i] + Vec3{0, 0, lift}, i);
    }
    const Vec3 last = path.empty() ? line.from : path.back();
    const Vec3 back{last.x - line.to.x, last.y - line.to.y, 0};
    const float away = length(back);
    // Rises to the hands gradually, from the ground a couple of steps behind the holder.
    if (line.in_hand && away > 70) {
        const float far = std::min(110.0f, away * 0.8f);
        add(line.to + back * (far / away) + Vec3{0, 0, lift}, line.path.size());
        const float rise = std::max(0.0f, end.z - line.to.z - lift);
        add(line.to + back * (38 / away) + Vec3{0, 0, lift + rise * 0.45f}, line.path.size());
    }
    add(end, line.path.size(), true);
}

// Fills the mesh of the part between two points of control_, in the shape of part.lod.
void HoseView::build(drivers::Renderer& renderer, Scene& scene, const sim::Snapshot::HoseLine& line, float width,
                     Part& part, std::size_t first, std::size_t last) {
    const auto look_at = [&](std::size_t interval) { // of the way from point `interval` to the next
        const std::size_t piece = piece_[std::min(interval + 1, piece_.size() - 1)];
        return piece < line.segments.size() ? line.segments[piece] : sim::HoseSegmentLook{};
    };
    bool plain = true, coloured = false;
    part.sways = false;
    for (std::size_t i = first; i < last && !line.segments.empty(); ++i) {
        const auto look = look_at(i);
        plain = plain && look == sim::HoseSegmentLook{};
        coloured = coloured || look.color >= 0;
        part.sways = part.sways || look.sway > 0;
    }
    const bool sways = part.sways && part.lod < 2;
    render::HoseShape s = shape(line.look, width, part.lod);
    render::sample_hose_part(control_, first, last, s, !plain, samples_);
    if (samples_.empty()) {
        return;
    }
    std::uint32_t capacity = kMinSamples;
    while (capacity < samples_.size()) capacity *= 2;
    const std::uint32_t color = coloured ? kPlain : line.color;
    if (part.slot && (part.slot->sides != s.sides || part.slot->color != color || part.slot->samples < capacity ||
                      part.slot->samples > capacity * 2)) {
        const std::size_t lod = part.lod;
        give_back(scene, part);
        part.lod = lod;
    }
    if (!part.slot) {
        part.slot = take_slot(renderer, scene, s.sides, capacity, color);
        if (!part.slot) {
            part.lod = kLods;
            return;
        }
    }
    s.samples = part.slot->samples;

    points_.clear();
    cross_.clear();
    // Beside a coloured piece the others are plain too, about as light as the picture.
    const std::uint32_t own = rgba(line.color ? line.color : texture_ == render::kNoTexture ? 0x807866 : 0xd0cdc0);
    for (const render::HoseSample& sample : samples_) {
        Vec3 at = sample.at;
        if (!plain) {
            const auto interval = std::min(static_cast<std::size_t>(sample.along), control_.size() - 2);
            const float f = sample.along - static_cast<float>(interval);
            const auto here = look_at(interval);
            // Halfway to the neighbouring piece where they meet.
            const auto other = f < 0.5f ? (interval > 0 ? look_at(interval - 1) : here)
                                        : (interval + 2 < control_.size() ? look_at(interval + 1) : here);
            const float part_of = std::abs(f - 0.5f);
            const auto blend = [&](float a, float b) { return a + (b - a) * part_of; };
            const auto wide = [&](const sim::HoseSegmentLook& l) { return l.width > 0 ? l.width : width; };
            render::HoseCross c;
            c.width = blend(wide(here), wide(other));
            c.round = blend(here.round, other.round) / 255;
            c.color = !coloured ? 0xffffffff : here.color >= 0 ? rgba(static_cast<std::uint32_t>(here.color)) : own;
            cross_.push_back(c);
            if (sways) {
                const float ends = std::min({1.0f, sample.along, static_cast<float>(control_.size() - 1) - sample.along});
                const Vec3 a = control_[interval], b = control_[interval + 1];
                const float laid = laid_[interval] + (laid_[interval + 1] - laid_[interval]) * f;
                const Vec3 way = b - a;
                const float flat = std::max(std::hypot(way.x, way.y), 0.01f);
                const float off = blend(here.sway, other.sway) * std::max(ends, 0.0f) *
                                  std::sin(laid * 0.03f - clock_ * 14);
                at = at + Vec3{way.y / flat, -way.x / flat, 0} * off;
            }
        }
        points_.push_back(at);
    }
    render::HoseJoin join;
    join.first_way = render::hose_way(control_, first, s.curve);
    join.last_way = render::hose_way(control_, last, s.curve);
    // Large numbers would lose the texture's precision; whole repeats are not seen.
    const float start = std::floor(laid_[first] / (width * 4));
    join.v_from = laid_[first] / (width * 4) - start;
    join.v_to = laid_[last] / (width * 4) - start;
    vertices_.resize(render::hose_vertex_count(s));
    render::build_hose(points_, cross_, join, s, vertices_);
    renderer.update_vertices(part.slot->mesh, vertices_);
    scene.ray_models.update_vertices(part.slot->mesh, vertices_);
    Aabb bounds{points_.front(), points_.front()};
    float widest = width;
    for (const auto& c : cross_) widest = std::max(widest, c.width);
    for (const Vec3& p : points_) {
        bounds.min = {std::min(bounds.min.x, p.x), std::min(bounds.min.y, p.y), std::min(bounds.min.z, p.z)};
        bounds.max = {std::max(bounds.max.x, p.x), std::max(bounds.max.y, p.y), std::max(bounds.max.z, p.z)};
    }
    bounds.min = bounds.min - Vec3{widest, widest, widest};
    bounds.max = bounds.max + Vec3{widest, widest, widest};
    scene.instances.replace_geometry(part.slot->instance, part.slot->mesh, bounds);
    ++rebuilds_;
}

void HoseView::one(drivers::Renderer& renderer, Scene& scene, MapStream& stream,
                   const sim::Snapshot::HoseLine& line, const std::unordered_map<std::uint32_t, Vec3>& hands,
                   Vec3 eye) {
    const float width = line.look.width * (line.size == sim::HoseSize::D   ? 25.0f / 42
                                           : line.size == sim::HoseSize::B ? 75.0f / 42
                                                                           : 1.0f);
    Vec3 from = line.from;
    if (line.connector < 0) {
        from.z += 30; // the hydrant's outlet
    }
    const auto hand = hands.find(line.holder.value);
    // Without a holder to draw (a splitter's stand-in) it lies flat into what stands there.
    const Vec3 end = !line.in_hand          ? line.to + Vec3{0, 0, width * 0.5f + 1}
                     : hand != hands.end() ? hand->second
                                           : line.to + Vec3{0, 0, 40};

    Shown& shown = shown_[line.id];
    shown.seen = true;
    const auto near = [](Vec3 a, Vec3 b) { return length(a - b) < 0.5f; };
    const bool same = shown.built && shown.version == line.version && shown.in_hand == line.in_hand &&
                      near(shown.from, from) && near(shown.to, line.to) && near(shown.end, end);
    if (!same || shown.easing) {
        shown.easing = ease(shown, line);
    } else {
        // At rest: only what the camera or the water changes.
        const bool work = std::ranges::any_of(shown.parts, [&](const Part& p) {
            return !p.slot || (p.sways && p.lod < 2) || (lod_changes_ < kLodChanges && wanted_lod(p, eye) != p.lod);
        });
        if (!work) {
            return;
        }
    }
    trace(line, shown.path, width, from, end);
    if (control_.size() < 2) {
        for (Part& p : shown.parts) give_back(scene, p);
        shown.parts.clear();
        return;
    }
    std::size_t count = 0;
    for (std::size_t first = 0; first + 1 < control_.size(); ++count) {
        std::size_t last = first + 1;
        while (last + 1 < control_.size() && laid_[last] - laid_[first] < kPartLength && last - first < kPartPoints) {
            ++last;
        }
        if (count >= shown.parts.size()) {
            shown.parts.emplace_back();
        }
        Part& part = shown.parts[count];
        // With the neighbours that shape its ends.
        const std::size_t a = first == 0 ? 0 : first - 1, b = std::min(last + 1, control_.size() - 1);
        part.bounds = {control_[first], control_[first]};
        for (std::size_t i = first; i <= last; ++i) {
            const Vec3 p = control_[i];
            part.bounds.min = {std::min(part.bounds.min.x, p.x), std::min(part.bounds.min.y, p.y),
                               std::min(part.bounds.min.z, p.z)};
            part.bounds.max = {std::max(part.bounds.max.x, p.x), std::max(part.bounds.max.y, p.y),
                               std::max(part.bounds.max.z, p.z)};
        }
        const auto sign = [&](std::size_t lod) {
            // Far away small movements are not seen.
            const float grain = lod < 2 ? 1.0f : lod == 2 ? 0.25f : 0.1f;
            std::uint64_t h = 0xcbf29ce484222325ull;
            for (std::size_t i = a; i <= b; ++i) {
                const Vec3 p = control_[i];
                h = mix(mix(mix(h, p.x * grain), p.y * grain), p.z * grain);
                if (piece_[i] < line.segments.size()) {
                    const auto& l = line.segments[piece_[i]];
                    h = mix(mix(mix(mix(h, l.width * 10), l.round), l.sway * 10), static_cast<float>(l.color));
                }
            }
            const auto& k = line.look;
            for (const float v : {width * 10, k.spacing * 10, static_cast<float>(k.samples),
                                  static_cast<float>(k.sides), k.curve * 100, k.flat_height * 100,
                                  laid_[first] * 0.2f, static_cast<float>(b - a)}) {
                h = mix(h, v);
            }
            return h;
        };
        std::size_t lod = wanted_lod(part, eye);
        const bool moved = !part.slot || part.signature != sign(part.lod);
        if (!moved && lod != part.lod && ++lod_changes_ > kLodChanges) {
            lod = part.lod; // in one of the next frames
        }
        if (moved || lod != part.lod || (part.sways && part.lod < 2)) {
            part.lod = lod;
            build(renderer, scene, line, width, part, first, last);
            part.signature = sign(lod);
        }
        first = last;
    }
    for (std::size_t i = count; i < shown.parts.size(); ++i) {
        give_back(scene, shown.parts[i]);
    }
    shown.parts.resize(count);
    if (!same) {
        fittings(scene, stream, shown, from);
    }
    shown.version = line.version;
    shown.from = from;
    shown.to = line.to;
    shown.end = end;
    shown.in_hand = line.in_hand;
    shown.built = true;
}

void HoseView::fittings(Scene& scene, MapStream& stream, Shown& shown, Vec3 from) {
    // The coupling at the source, turned along the hose.
    if (!shown.coupling) {
        shown.coupling = stream.take_attachment(kCoupling, scene);
    }
    if (shown.coupling) {
        const Vec3 way = render::hose_way(control_, 0);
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
    if (shown.nozzle) {
        const Vec3 tip = control_.back();
        const Vec3 way = render::hose_way(control_, control_.size() - 1);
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
    if (!stress_lines_.empty()) {
        for (std::uint32_t i = 0; i < stress_lines_.size(); ++i) {
            const float phase = static_cast<float>(frames_) * 0.05f + static_cast<float>(i);
            auto& line = stress_lines_[i];
            line.to = line.path.back() + Vec3{80 + std::sin(phase) * 30, std::cos(phase) * 30, 0};
        }
        return;
    }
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
        for (int k = 0; k < 50; ++k) {
            heading += std::sin(static_cast<float>(k + i) * 1.7f) * 0.8f;
            at = grounded(at + Vec3{std::cos(heading), std::sin(heading), 0} * 120);
            line.path.push_back(at);
        }
        line.to = at + Vec3{80, 0, 0};
    }
}

void HoseView::draw(drivers::Renderer& renderer, Scene& scene, MapStream& stream,
                    const std::vector<sim::Snapshot::HoseLine>& hoses,
                    const std::unordered_map<std::uint32_t, Vec3>& hands, Vec3 eye) {
    const auto began = std::chrono::steady_clock::now();
    ++frames_;
    lod_changes_ = 0;
    const float before = clock_;
    clock_ = static_cast<float>(std::fmod(
        now_.value_or(std::chrono::duration<double>(began.time_since_epoch()).count()), 1000.0));
    step_ = std::clamp(clock_ - before, 0.0f, 0.25f);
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
        for (Part& part : shown.parts) {
            give_back(scene, part);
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
    std::size_t lods[kLods] = {}, parts = 0;
    for (const auto& [id, shown] : shown_) {
        for (const Part& part : shown.parts) {
            if (part.lod < kLods) {
                ++lods[part.lod];
                ++parts;
            }
        }
    }
    const double frames = static_cast<double>(std::max<std::uint64_t>(frames_, 1));
    char text[240];
    std::snprintf(text, sizeof text,
                  "hoses: %zu in %zu parts (fine %zu, coarse %zu, strip %zu, far %zu), %.1f parts rebuilt and "
                  "%.0f us CPU per frame",
                  shown_.size(), parts, lods[0], lods[1], lods[2], lods[3],
                  static_cast<double>(rebuilds_) / frames, micros_ / frames);
    return text;
}

} // namespace oe::viewer
