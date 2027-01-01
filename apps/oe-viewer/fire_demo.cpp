// --fire, --fire-demo: fire effects driven by hand. See fire_demo.hpp.

#include "fire_demo.hpp"

#include "oe/codec/legacy/particle.hpp"
#include "oe/render/texture_decode.hpp"
#include "oe/vfs/path.hpp"
#include "oe/render/culling.hpp"
#include "oe/render/math.hpp"
#include "oe/render/terrain.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace oe::viewer {
namespace {

using render::operator+;
using render::operator-;
using render::operator*;

constexpr float kMaxObjectRadius = 2500; // larger spheres are terrain chunks or whole blocks
constexpr float kMinObjectRadius = 60;

const char* type_name(model::FireType t) {
    switch (t) {
    case model::FireType::Solid:
        return "solid";
    case model::FireType::Plastic:
        return "plastic";
    case model::FireType::Liquid:
        return "liquid";
    case model::FireType::Gas:
        return "gas";
    case model::FireType::Electrical:
        return "electrical";
    case model::FireType::Vegetation:
        return "vegetation";
    case model::FireType::Metal:
        return "metal";
    }
    return "?";
}

float next01(std::uint32_t& s) {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return static_cast<float>(s >> 8) * (1.0f / 16777216.0f);
}

struct Ray {
    Vec3 origin, direction;
};

Ray ray_at(const Scene& scene, float x, float y, std::uint32_t width, std::uint32_t height) {
    const auto& cam = scene.camera;
    const Vec3 eye = cam.eye();
    const Vec3 forward = cam.forward(), right = cam.right(), up = cam.up();
    const float aspect = static_cast<float>(width) / static_cast<float>(std::max(height, 1u));
    const float tan_half = std::tan(cam.lens_fov() * 0.5f);
    const float nx = 2 * x / static_cast<float>(std::max(width, 1u)) - 1;
    const float ny = 1 - 2 * y / static_cast<float>(std::max(height, 1u));
    return {eye, render::normalize(forward + right * (nx * tan_half * aspect) + up * (ny * tan_half))};
}

} // namespace

void FireDemo::load_effects(AssetLoader& loader, drivers::Renderer& renderer, bool own_fires) {
    // All layers draw together. Leave a two-pixel gutter between neighbouring sprites.
    constexpr std::uint32_t tile_size = 128, width = tile_size * 16;
    model::Image atlas{width, width, std::vector<std::uint8_t>(width * width * 4)};
    std::unordered_map<std::string, std::uint32_t> tiles;
    auto library = std::make_shared<render::ParticleLibrary>();
    library->fires = !own_fires;
    for (const auto& file : loader.vfs().list()) {
        auto key = vfs::fold_case(file);
        std::replace(key.begin(), key.end(), '\\', '/');
        if (!key.starts_with("emitters/") || !key.ends_with(".xml") || key.find('/', 9) != key.npos) continue;
        auto bytes = loader.read(file);
        if (!bytes || bytes->size() > 2 * 1024 * 1024) continue;
        auto effect = codec::legacy::read_particle_effect(*bytes);
        if (!effect) continue;
        const std::string name = key.substr(9, key.size() - 13);
        for (auto& layer : *effect) {
            const auto path = vfs::fold_case(layer.texture);
            auto it = tiles.find(path);
            if (it == tiles.end()) {
                if (tiles.size() >= 256) continue;
                const auto t = loader.texture(layer.texture);
                if (!t || !t->ok()) continue;
                const auto image = t->picture();
                if (!image.valid() || !image.width || !image.height) continue;
                const auto tile = static_cast<std::uint32_t>(tiles.size());
                it = tiles.emplace(path, tile).first;
                constexpr auto side = tile_size - 4;
                for (std::uint32_t y = 0; y < side; ++y) {
                    const auto row = (tile / 16 * tile_size + y + 2) * width + tile % 16 * tile_size + 2;
                    const std::size_t src = static_cast<std::size_t>(y * image.height / side) * image.width;
                    for (std::uint32_t x = 0; x < side; ++x) {
                        std::copy_n(image.rgba.data() + 4 * (src + x * image.width / side), 4,
                                    atlas.rgba.data() + 4 * (row + x));
                    }
                }
            }
            library->add(name, std::move(layer), it->second);
        }
    }
    if (library->profiles.empty()) return;
    if (const auto handle = renderer.create_texture(atlas, true)) {
        library->atlas = *handle;
        std::fprintf(stderr, "fire: %zu effects, %zu layers, %zu sprites\n",
                     library->effects.size(), library->profiles.size(), tiles.size());
        effects_.set_library(std::move(library));
    }
}

void FireDemo::configure(render::FireQuality quality, std::uint32_t demo_fires, FireTestConfig test) {
    quality_ = quality;
    test_ = test;
    demo_fires_ = test_.enabled ? 0 : demo_fires;
    effects_.settings().quality = quality;
    if (test_.event) {
        next_test_event_ = *test_.event == model::FireEventKind::Arc ? 49.65 : 49.4;
    }
}

void FireDemo::clear(Scene& scene) {
    for (const Burning& b : burning_) {
        for (auto id : b.parts) {
            scene.instances.set_burn(id, 0, 0);
        }
    }
    burning_.clear();
    hoses_.clear();
    hose_fire_.clear();
    pending_events_.clear();
    test_ = {};
    knockdown_seconds_ = 12;
}

void FireDemo::restart() {
    constexpr float kWarmSeconds = 10; // smoke columns are grown by then
    effects_.reset(kWarmSeconds);
    frame_.clear();
    pending_events_.clear();
    last_time_ = 0;
}

void FireDemo::start_test(Scene& scene, const FireTestConfig& test) {
    clear(scene);
    test_ = test;
    test_.enabled = true;
    test_event_fired_ = false;
    next_test_event_ = 0; // at once, then every 5 s
    demo_started_ = false;
    start_demo(scene);
}

void FireDemo::hose_all(const Scene& scene, std::optional<model::AgentKind> agent, bool spray) {
    hoses_.clear();
    hose_fire_.clear();
    if (!agent) {
        return;
    }
    for (std::size_t i = 0; i < burning_.size() && hoses_.size() < 16; ++i) {
        const Burning& b = burning_[i];
        if (b.out) {
            continue;
        }
        model::AgentStream s;
        s.id = next_id_++;
        s.kind = *agent;
        s.spray = spray ? 1.0f : 0.0f;
        const Vec3 c{b.sphere.x, b.sphere.y, b.sphere.z};
        // As the U key: from the ground towards the camera; extinguishers from closer.
        Vec3 toward = scene.camera.eye() - c;
        toward.z = 0;
        toward = render::normalize(toward);
        const bool extinguisher = *agent == model::AgentKind::Powder || *agent == model::AgentKind::CO2;
        const Vec3 n = c + toward * ((b.sphere.w + 600) * (extinguisher ? 0.4f : 1.0f));
        s.nozzle = {n.x, n.y, ground(scene, n.x, n.y, c.z) + 60};
        s.target = c;
        hoses_.push_back(s);
        hose_fire_.push_back(i);
    }
}

float FireDemo::ground(const Scene& scene, float x, float y, float fallback) const {
    if (scene.terrain) {
        if (auto h = render::terrain_height(*scene.terrain, x, y)) {
            return *h;
        }
    }
    return fallback;
}

void FireDemo::ignite(Scene& scene, render::InstanceSet::Id id, model::FireType type) {
    Burning b;
    b.sphere = scene.instances.sphere(id);
    b.type = type;
    const Vec3 c{b.sphere.x, b.sphere.y, b.sphere.z};
    const float r = b.sphere.w;
    scene.instances.find_inside(c, r * 0.9f, r, b.parts);
    if (std::find(b.parts.begin(), b.parts.end(), id) == b.parts.end()) {
        b.parts.push_back(id);
    }
    // Several fires over a large object, as the original's fire children are.
    const float g = ground(scene, c.x, c.y, c.z - r * 0.5f);
    const float top = std::max(g + 40, c.z + r * 0.4f);
    const int n = std::clamp(static_cast<int>(r / 220), 1, 6);
    for (int i = 0; i < n; ++i) {
        model::FireEmitter e;
        e.id = next_id_++;
        const float a = next01(rng_) * 6.2831853f;
        const float d = n == 1 ? 0 : r * (0.15f + 0.35f * next01(rng_));
        const float x = c.x + std::cos(a) * d, y = c.y + std::sin(a) * d;
        const float base = ground(scene, x, y, g);
        e.position = {x, y, n == 1 ? base : base + (top - base) * next01(rng_) * 0.7f};
        e.radius = std::clamp(r * (n == 1 ? 0.45f : 0.28f), 30.0f, 260.0f);
        e.type = type;
        e.intensity = 0;
        e.smoke = 0.6f;
        b.emitters.push_back(e);
    }
    burning_.push_back(std::move(b));
}

void FireDemo::explode(Vec3 position, float radius, model::FireType type) {
    pending_events_.push_back({model::FireEventKind::Explosion, position, radius, type});
}

void FireDemo::start_demo(Scene& scene) {
    if (demo_started_) {
        return;
    }
    if (test_.enabled) {
        demo_started_ = true;
        knockdown_seconds_ = 1e9f;
        const Vec3 target = scene.camera.pivot;
        auto add_test_fire = [&](model::FireType t, float x, float y, std::size_t index) {
            const float z = ground(scene, x, y, target.z);
            constexpr float kTestRadius = 90.0f;
            Burning b;
            b.sphere = {x, y, z, kTestRadius};
            b.type = t;
            b.growth = 1.0f;
            model::FireEmitter e;
            e.id = next_id_++;
            e.position = {x, y, z};
            e.radius = kTestRadius;
            e.type = t;
            e.intensity = 1.0f;
            e.smoke = 0.85f;
            b.emitters.push_back(e);
            burning_.push_back(std::move(b));
            if (test_.all_types) {
                std::printf("fire-test: [%zu] %s at %.1f,%.1f,%.1f radius %.0f\n", index, type_name(t), x, y,
                            z, kTestRadius);
            } else {
                std::printf("fire-test: %s at %.1f,%.1f,%.1f radius %.0f\n", type_name(t), x, y, z,
                            kTestRadius);
            }
            std::fflush(stdout);
        };
        if (test_.all_types) {
            static constexpr model::FireType kAllTypes[] = {
                model::FireType::Solid, model::FireType::Plastic,    model::FireType::Liquid,
                model::FireType::Gas,   model::FireType::Electrical, model::FireType::Vegetation,
                model::FireType::Metal};
            constexpr float kSpacing = 600.0f;
            for (std::size_t i = 0; i < std::size(kAllTypes); ++i) {
                const float x = target.x + (static_cast<float>(i) - 3.0f) * kSpacing;
                add_test_fire(kAllTypes[i], x, target.y, i);
            }
        } else if (test_.has_fire || test_.agent) {
            add_test_fire(test_.type, target.x, target.y, 0);
        }
        if (test_.agent && !burning_.empty()) {
            const model::AgentKind kind = *test_.agent;
            const float reach =
                (kind == model::AgentKind::Powder || kind == model::AgentKind::CO2) ? 350.0f : 650.0f;
            const Vec3 c{burning_[0].sphere.x, burning_[0].sphere.y, burning_[0].sphere.z};
            model::AgentStream s;
            s.id = next_id_++;
            s.kind = kind;
            s.spray = test_.agent_spray ? 1.0f : 0.0f;
            const float nx = c.x + reach;
            const float ny = c.y - reach * 0.35f;
            s.nozzle = {nx, ny, ground(scene, nx, ny, c.z) + 65.0f};
            s.target = {c.x, c.y, c.z + 25.0f};
            s.flow = 1.0f;
            hoses_.push_back(s);
            hose_fire_.push_back(0);
            std::printf("fire-test: agent %s on %s at %.1f,%.1f,%.1f\n",
                        kind == model::AgentKind::Water    ? (s.spray > 0 ? "water spray" : "water jet")
                        : kind == model::AgentKind::Foam   ? "foam"
                        : kind == model::AgentKind::Powder ? "powder"
                                                           : "CO2",
                        type_name(burning_[0].type), c.x, c.y, c.z);
            std::fflush(stdout);
        }
        return;
    }
    if (demo_fires_ == 0) {
        return;
    }
    demo_started_ = true;
    // Objects of house to car size in the middle half of the map (where the
    // benchmark's camera flies), spread out: one per cell of a grid.
    const Aabb b = scene.world_bounds;
    const float cx = (b.min.x + b.max.x) * 0.5f, cy = (b.min.y + b.max.y) * 0.5f;
    const float hx = (b.max.x - b.min.x) * 0.3f, hy = (b.max.y - b.min.y) * 0.3f;
    const auto cells = static_cast<std::uint32_t>(std::ceil(std::sqrt(static_cast<float>(demo_fires_) * 2)));
    std::vector<render::InstanceSet::Id> candidates;
    std::vector<std::pair<float, render::InstanceSet::Id>> best(cells * cells, {1e30f, 0});
    std::vector<bool> have(cells * cells, false);
    scene.instances.find_inside({cx, cy, (b.min.z + b.max.z) * 0.5f}, std::max(hx, hy) * 1.5f, 1200,
                                candidates);
    for (auto id : candidates) {
        const Vec4 s = scene.instances.sphere(id);
        if (s.w < 120 || std::abs(s.x - cx) > hx || std::abs(s.y - cy) > hy) {
            continue;
        }
        const auto gx = std::min(
            cells - 1, static_cast<std::uint32_t>((s.x - cx + hx) / (2 * hx) * static_cast<float>(cells)));
        const auto gy = std::min(
            cells - 1, static_cast<std::uint32_t>((s.y - cy + hy) / (2 * hy) * static_cast<float>(cells)));
        const std::uint32_t cell = gy * cells + gx;
        // Prefer the object nearest the cell's centre.
        const float ccx = cx - hx + (static_cast<float>(gx) + 0.5f) * 2 * hx / static_cast<float>(cells);
        const float ccy = cy - hy + (static_cast<float>(gy) + 0.5f) * 2 * hy / static_cast<float>(cells);
        const float d = std::hypot(s.x - ccx, s.y - ccy);
        if (d < best[cell].first) {
            best[cell] = {d, id};
            have[cell] = true;
        }
    }
    std::vector<render::InstanceSet::Id> chosen;
    for (std::size_t i = 0; i < best.size(); ++i) {
        if (have[i]) {
            chosen.push_back(best[i].second);
        }
    }
    // Spread the choice over the grid, then light them; types in turn, mostly solid.
    static constexpr model::FireType kTypes[] = {model::FireType::Solid,      model::FireType::Solid,
                                                 model::FireType::Plastic,    model::FireType::Solid,
                                                 model::FireType::Vegetation, model::FireType::Liquid,
                                                 model::FireType::Solid,      model::FireType::Electrical,
                                                 model::FireType::Gas,        model::FireType::Metal};
    const std::size_t step =
        std::max<std::size_t>(1, chosen.size() / std::max<std::uint32_t>(1, demo_fires_));
    std::uint32_t lit = 0;
    for (std::size_t i = 0; i < chosen.size() && lit < demo_fires_; i += step, ++lit) {
        ignite(scene, chosen[i], kTypes[lit % std::size(kTypes)]);
        // Start them developed to different degrees.
        Burning& f = burning_.back();
        f.growth = 0.5f + 0.5f * next01(rng_);
        f.burn = 0.2f + 0.5f * next01(rng_);
        if (lit < 4 && std::getenv("OE_FIRE_VERBOSE")) {
            std::fprintf(stderr, "fire %u: %s at %.0f,%.0f,%.0f radius %.0f\n", lit, type_name(f.type),
                         f.sphere.x, f.sphere.y, f.sphere.z, f.sphere.w);
        }
    }
    std::fprintf(stderr, "fire demo: %u fires lit on %zu candidate objects\n", lit, chosen.size());
    // OE_FIRE_DEMO_AGENTS=1: agents on some fires from the start (for screenshots):
    // water on the first fuel fire (flare-ups), a water spray on the first electrical
    // fire (arcs), foam, powder and CO2 on the first three others.
    if (std::getenv("OE_FIRE_DEMO_AGENTS")) {
        knockdown_seconds_ = 120; // keep them burning for a while to watch
        bool liquid = false, electrical = false;
        std::uint32_t others = 0;
        static constexpr model::AgentKind kOthers[] = {model::AgentKind::Foam, model::AgentKind::Powder,
                                                       model::AgentKind::CO2};
        for (std::size_t i = 0; i < burning_.size(); ++i) {
            Burning& fb = burning_[i];
            model::AgentStream s;
            s.id = next_id_++;
            float reach = fb.sphere.w + 600;
            if (fb.type == model::FireType::Liquid && !liquid) {
                liquid = true;
            } else if (fb.type == model::FireType::Electrical && !electrical) {
                electrical = true;
                s.spray = 1;
            } else if (others < std::size(kOthers) && fb.type != model::FireType::Liquid &&
                       fb.type != model::FireType::Electrical) {
                s.kind = kOthers[others++];
                reach = s.kind == model::AgentKind::Foam ? reach : fb.sphere.w + 250;
            } else {
                continue;
            }
            const Vec3 c{fb.sphere.x, fb.sphere.y, fb.sphere.z};
            const Vec3 n = c + Vec3{-0.7f, -0.7f, 0} * reach;
            s.nozzle = {n.x, n.y, ground(scene, n.x, n.y, c.z) + 60};
            s.target = c;
            fb.growth = 1;
            hoses_.push_back(s);
            hose_fire_.push_back(i);
            std::fprintf(stderr, "agent %s on %s fire at %.0f,%.0f,%.0f\n",
                         s.kind == model::AgentKind::Water    ? (s.spray > 0 ? "water spray" : "water jet")
                         : s.kind == model::AgentKind::Foam   ? "foam"
                         : s.kind == model::AgentKind::Powder ? "powder"
                                                              : "CO2",
                         type_name(fb.type), c.x, c.y, c.z);
        }
    }
}

FireDemo::Burning* FireDemo::fire_under(const Scene& scene, Vec3 origin, Vec3 dir) {
    const auto hit = scene.instances.pick(origin, dir, kMaxObjectRadius);
    if (!hit) {
        return nullptr;
    }
    for (auto& b : burning_) {
        if (std::find(b.parts.begin(), b.parts.end(), hit->id) != b.parts.end()) {
            return &b;
        }
    }
    return nullptr;
}

void FireDemo::control(const drivers::InputFrame& in, Scene& scene, std::uint32_t width,
                       std::uint32_t height) {
    if (!enabled()) {
        return;
    }
    const Ray ray = ray_at(scene, in.mouse_x, in.mouse_y, width, height);
    if (in.was_pressed(drivers::Key::M)) {
        next_type_ = static_cast<model::FireType>((static_cast<int>(next_type_) + 1) % model::kFireTypeCount);
        std::fprintf(stderr, "fire: next fire is %s\n", type_name(next_type_));
    }
    if (in.was_pressed(drivers::Key::X)) {
        if (Burning* b = fire_under(scene, ray.origin, ray.direction); b && !b->out) {
            b->out = true; // put out at once
        } else if (auto hit = scene.instances.pick(ray.origin, ray.direction, kMaxObjectRadius);
                   hit && hit->sphere.w >= kMinObjectRadius * 0.5f) {
            ignite(scene, hit->id, next_type_);
            std::fprintf(stderr, "fire: %s fire on an object of radius %.0f\n", type_name(next_type_),
                         hit->sphere.w);
        }
    }
    if (in.was_pressed(drivers::Key::C)) {
        // At the object or ground under the cursor.
        Vec3 p;
        if (auto hit = scene.instances.pick(ray.origin, ray.direction, kMaxObjectRadius)) {
            p = ray.origin + ray.direction * hit->distance;
        } else {
            p = scene.camera.pivot;
        }
        p.z = std::max(p.z, ground(scene, p.x, p.y, p.z));
        explode(p, 180, next_type_);
    }
    if (in.was_pressed(drivers::Key::U)) {
        Burning* b = fire_under(scene, ray.origin, ray.direction);
        if (b) {
            const auto index = static_cast<std::size_t>(b - burning_.data());
            auto it = std::find(hose_fire_.begin(), hose_fire_.end(), index);
            if (it != hose_fire_.end()) {
                // Next agent: water jet, water spray, foam, powder, CO2, then off.
                model::AgentStream& h = hoses_[static_cast<std::size_t>(it - hose_fire_.begin())];
                if (h.kind == model::AgentKind::Water && h.spray == 0) {
                    h.spray = 1;
                } else if (h.kind == model::AgentKind::Water) {
                    h.spray = 0;
                    h.kind = model::AgentKind::Foam;
                } else if (h.kind == model::AgentKind::Foam) {
                    h.kind = model::AgentKind::Powder;
                    h.nozzle = h.target + (h.nozzle - h.target) * 0.4f; // an extinguisher: closer
                } else if (h.kind == model::AgentKind::Powder) {
                    h.kind = model::AgentKind::CO2;
                } else {
                    hoses_.erase(hoses_.begin() + (it - hose_fire_.begin()));
                    hose_fire_.erase(it);
                }
            } else {
                model::AgentStream s;
                s.id = next_id_++;
                s.kind = model::AgentKind::Water;
                const Vec3 c{b->sphere.x, b->sphere.y, b->sphere.z};
                // The nozzle on the ground towards the camera, a few metres away.
                Vec3 toward = scene.camera.eye() - c;
                toward.z = 0;
                toward = render::normalize(toward);
                const Vec3 n = c + toward * (b->sphere.w + 600);
                s.nozzle = {n.x, n.y, ground(scene, n.x, n.y, c.z) + 60};
                s.target = c;
                hoses_.push_back(s);
                hose_fire_.push_back(index);
            }
        }
    }
}

void FireDemo::update(Scene& scene, float aspect, std::uint32_t height, double time, float dt) {
    frame_.clear();
    if (!enabled()) {
        return;
    }
    for (std::size_t h = 0; h < hoses_.size(); ++h) {
        if (hose_fire_[h] < burning_.size()) {
            burning_[hose_fire_[h]].water = 1;
        }
    }
    for (std::size_t i = 0; i < burning_.size(); ++i) {
        Burning& b = burning_[i];
        if (test_.enabled) {
            b.growth = 1.0f;
            b.burn = 0.0f;
            b.water = 0.0f;
        } else {
            // Develops over about 30 s, chars the object over about 3 minutes, dies down
            // when it has burned out or water has been on it long enough.
            if (b.out || b.burn >= 1) {
                b.growth = std::max(0.0f, b.growth - dt / 15);
            } else if (b.water > 0) {
                b.growth = std::max(0.0f, b.growth - dt / knockdown_seconds_ * b.water);
                if (b.growth <= 0) {
                    b.out = true;
                }
            } else {
                b.growth = std::min(1.0f, b.growth + dt / 30);
            }
            b.burn = std::min(1.0f, b.burn + dt * b.growth / 180);
            b.water = 0;
        }
        if (!b.collapsed && b.burn >= 0.95f && b.sphere.w > 300) {
            b.collapsed = true;
            pending_events_.push_back(
                {model::FireEventKind::Collapse,
                 {b.sphere.x, b.sphere.y, ground(scene, b.sphere.x, b.sphere.y, b.sphere.z)},
                 b.sphere.w * 0.8f,
                 b.type});
        }
        for (auto id : b.parts) {
            scene.instances.set_burn(id, b.burn, b.growth);
        }
        if (b.growth <= 0.01f) {
            continue;
        }
        for (const auto& e : b.emitters) {
            model::FireEmitter f = e;
            if (!test_.enabled) {
                f.intensity =
                    b.growth *
                    (0.75f + 0.25f * std::sin(static_cast<float>(time) * 0.3f + static_cast<float>(e.id)));
                f.smoke = std::clamp(0.4f + 0.6f * b.growth + (b.water > 0 ? 0.3f : 0.0f), 0.0f, 1.0f);
            }
            frame_.emitters.push_back(f);
        }
    }
    for (std::size_t h = 0; h < hoses_.size(); ++h) {
        model::AgentStream s = hoses_[h];
        s.hits_fire = hose_fire_[h] < burning_.size() && burning_[hose_fire_[h]].growth > 0.05f;
        frame_.streams.push_back(s);
        // Stand-in reactions (the logic decides these for real): water on a fuel fire
        // flares up, water on an electrical fire arcs.
        if (!test_.enabled && s.hits_fire && s.kind == model::AgentKind::Water && time >= next_reaction_) {
            const Burning& b = burning_[hose_fire_[h]];
            const Vec3 at{b.sphere.x, b.sphere.y, ground(scene, b.sphere.x, b.sphere.y, b.sphere.z) + 40};
            if (b.type == model::FireType::Liquid) {
                pending_events_.push_back(
                    {model::FireEventKind::FlareUp, at, std::min(b.sphere.w, 250.0f), b.type});
                next_reaction_ = time + 4 + 3 * next01(rng_);
            } else if (b.type == model::FireType::Electrical) {
                pending_events_.push_back({model::FireEventKind::Arc, at + Vec3{0, 0, 60}, 60, b.type});
                next_reaction_ = time + 1 + 2 * next01(rng_);
            }
        }
    }
    if (test_.enabled && test_.event && time >= next_test_event_) {
        const Vec3 t = scene.camera.pivot;
        const float z = ground(scene, t.x, t.y, t.z);
        const auto kind = *test_.event;
        const float r = kind == model::FireEventKind::Arc ? 80.0f : 150.0f;
        pending_events_.push_back({kind, {t.x, t.y, z + 25.0f}, r, test_.type});
        if (!test_event_fired_) {
            std::printf("fire-test: event %s (%s) at %.1f,%.1f,%.1f radius %.0f\n",
                        kind == model::FireEventKind::Explosion ? "explosion"
                        : kind == model::FireEventKind::FlareUp ? "flareup"
                                                                : "arc",
                        type_name(test_.type), t.x, t.y, z + 25.0f, r);
            std::fflush(stdout);
            test_event_fired_ = true;
        }
        next_test_event_ = time + 5.0;
    }
    // Demo: an explosion now and then at one of the fires.
    if (!test_.enabled && demo_started_ && time >= next_demo_explosion_ && !burning_.empty()) {
        next_demo_explosion_ = time + 10 + 10 * next01(rng_);
        const Burning& b =
            burning_[static_cast<std::size_t>(next01(rng_) * static_cast<float>(burning_.size())) %
                     burning_.size()];
        explode({b.sphere.x, b.sphere.y, ground(scene, b.sphere.x, b.sphere.y, b.sphere.z) + 50}, 160,
                b.type);
    }
    frame_.events.swap(pending_events_);
    pending_events_.clear();
    update_effects(scene, aspect, height, time, dt);
}

void FireDemo::update_from_frame(Scene& scene, const model::FireFrame& frame, float aspect,
                                 std::uint32_t height, double time, float dt) {
    if (enabled()) {
        frame_ = frame;
    } else {
        frame_.clear();
        frame_.simulation_time = frame.simulation_time;
        frame_.scans = frame.scans;
        frame_.authored = frame.authored;
        for (const auto& event : frame.events) {
            if (event.kind == model::FireEventKind::RotorDust) frame_.events.push_back(event);
        }
    }
    update_effects(scene, aspect, height, time, dt);
}

void FireDemo::update_effects(Scene& scene, float aspect, std::uint32_t height, double time, float dt) {
    render::FireView view;
    view.eye = scene.camera.eye();
    view.focus = scene.camera.pivot;
    view.frustum = render::frustum_from(scene.camera.projection(aspect) * scene.camera.view());
    view.pixels_per_unit_at_1 = static_cast<float>(height) / (2 * std::tan(scene.camera.lens_fov() * 0.5f));
    effects_.set_sky(scene.frame(aspect));
    const double dt_since = last_time_ > 0 ? time - last_time_ : dt;
    last_time_ = time;
    effects_.update(frame_, view, time, static_cast<float>(dt_since));
}

void FireDemo::apply(render::FrameParams& frame) const {
    frame.particles = &effects_.particles();
    if (enabled()) effects_.add_lights(frame);
}

std::string FireDemo::status() const {
    const auto& s = effects_.stats();
    char buf[160];
    std::snprintf(buf, sizeof buf, "fire %s: %u fires (%u in view), %u particles%s, %u lights | next %s",
                  render::to_string(quality_), s.fires, s.fires_visible, s.particles,
                  s.budget_limited ? " (budget)" : "", s.lights, type_name(next_type_));
    return buf;
}

} // namespace oe::viewer
