// Fire effects without a GPU. See oe/render/fire.hpp.

#include "oe/render/fire.hpp"

#include "oe/render/math.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <numbers>

namespace oe::render {
namespace {

using model::FireType;

constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kGravity = -9.81f * 50; // world units (about 50 per metre) per second squared

float bits(std::uint32_t u) {
    return std::bit_cast<float>(u);
}

void set4(float* d, float x, float y, float z, float w) {
    d[0] = x;
    d[1] = y;
    d[2] = z;
    d[3] = w;
}
void set4(float* d, Vec3 v, float w) {
    set4(d, v.x, v.y, v.z, w);
}

std::uint32_t pow2_floor(float v) {
    if (v < 1) {
        return 1;
    }
    return std::bit_floor(static_cast<std::uint32_t>(std::min(v, 65536.0f)));
}

// The built-in looks. Placeholders by eye; docs/fire-research.md will replace them.
std::array<FireLook, model::kFireTypeCount> make_looks() {
    std::array<FireLook, model::kFireTypeCount> l{};
    FireLook& solid = l[static_cast<int>(FireType::Solid)];
    solid = FireLook{};

    FireLook& plastic = l[static_cast<int>(FireType::Plastic)];
    plastic.flame_core = {1.0f, 0.55f, 0.16f};
    plastic.flame_tip = {0.85f, 0.18f, 0.02f};
    plastic.flame_brightness = 1.9f;
    plastic.smoke_color = {0.075f, 0.07f, 0.066f};
    plastic.smoke_opacity = 0.6f;
    plastic.smoke_size = 1.2f;
    plastic.embers = 0.4f;
    plastic.light_color = {1.0f, 0.42f, 0.12f};

    FireLook& liquid = l[static_cast<int>(FireType::Liquid)];
    liquid.flame_core = {1.0f, 0.7f, 0.25f};
    liquid.flame_tip = {0.95f, 0.22f, 0.03f};
    liquid.flame_brightness = 2.6f;
    liquid.flame_height = 3.0f;
    liquid.flame_density = 1.4f;
    liquid.smoke_color = {0.065f, 0.06f, 0.056f};
    liquid.smoke_opacity = 0.65f;
    liquid.smoke_rise = 1.3f;
    liquid.smoke_size = 1.4f;
    liquid.embers = 0.2f;
    liquid.light_power = 1.5f;
    liquid.flicker = 0.25f;
    liquid.haze = 1.4f;

    FireLook& gas = l[static_cast<int>(FireType::Gas)];
    gas.flame_core = {0.95f, 0.85f, 0.7f};
    gas.flame_tip = {1.0f, 0.45f, 0.1f};
    gas.flame_base = {0.15f, 0.35f, 1.6f};
    gas.flame_brightness = 4;
    gas.flame_height = 2.6f;
    gas.smoke_color = {0.5f, 0.5f, 0.5f};
    gas.smoke_opacity = 0.12f;
    gas.embers = 0;
    gas.light_color = {1.0f, 0.62f, 0.32f};
    gas.light_power = 1.2f;
    gas.flicker = 0.12f;
    gas.flicker_speed = 2.5f;
    gas.haze = 1.6f;

    FireLook& electrical = l[static_cast<int>(FireType::Electrical)];
    electrical.flame_core = {1.0f, 0.75f, 0.45f};
    electrical.flame_tip = {0.8f, 0.3f, 0.08f};
    electrical.flame_brightness = 2.5f;
    electrical.flame_height = 1.4f;
    electrical.flame_density = 0.6f;
    electrical.smoke_color = {0.16f, 0.16f, 0.17f};
    electrical.smoke_opacity = 0.6f;
    electrical.embers = 0.3f;
    electrical.sparks = 1.5f;
    electrical.light_color = {0.75f, 0.8f, 1.0f};
    electrical.flicker = 0.8f;
    electrical.flicker_speed = 3;

    FireLook& vegetation = l[static_cast<int>(FireType::Vegetation)];
    vegetation.flame_core = {1.0f, 0.66f, 0.24f};
    vegetation.flame_tip = {0.95f, 0.3f, 0.05f};
    vegetation.flame_height = 2.6f;
    vegetation.smoke_color = {0.5f, 0.48f, 0.44f};
    vegetation.smoke_opacity = 0.5f;
    vegetation.smoke_size = 1.3f;
    vegetation.embers = 2.5f;
    vegetation.flicker = 0.45f;

    FireLook& metal = l[static_cast<int>(FireType::Metal)];
    metal.flame_core = {1.0f, 1.0f, 0.95f};
    metal.flame_tip = {1.0f, 0.85f, 0.6f};
    metal.flame_brightness = 7;
    metal.flame_height = 1.2f;
    metal.flame_density = 0.7f;
    metal.smoke_color = {0.75f, 0.75f, 0.74f};
    metal.smoke_opacity = 0.6f;
    metal.embers = 0.5f;
    metal.sparks = 2;
    metal.light_color = {1.0f, 0.95f, 0.9f};
    metal.light_power = 2;
    metal.flicker = 0.5f;
    metal.flicker_speed = 2;
    return l;
}

const std::array<FireLook, model::kFireTypeCount> kLooks = make_looks();

std::array<AgentLook, model::kAgentKindCount> make_agent_looks() {
    std::array<AgentLook, model::kAgentKindCount> l{};
    // Water: the default (old mods only use water): a clear, slightly blue jet that
    // breaks into droplets, white steam on fire.
    AgentLook& foam = l[static_cast<std::size_t>(model::AgentKind::Foam)];
    foam.color = {0.95f, 0.95f, 0.92f};
    foam.opacity = 0.6f;
    foam.speed = 1100;
    foam.size0 = 10;
    foam.size1 = 55;
    foam.stretch = 0.015f;
    foam.cloud_color = {0.95f, 0.95f, 0.93f};
    foam.cloud_opacity = 0.2f;
    foam.cloud_size = 90;
    foam.cloud_rise = 10;
    foam.fire_cloud_opacity = 0.3f; // foam smothers: less steam than water
    foam.fire_cloud_size = 180;
    foam.fire_cloud_rise = 90;
    foam.blanket = 1;
    AgentLook& powder = l[static_cast<std::size_t>(model::AgentKind::Powder)];
    powder.color = {0.95f, 0.95f, 0.97f};
    powder.opacity = 0.32f;
    powder.speed = 700;
    powder.gravity = 0.1f;
    powder.size0 = 15;
    powder.size1 = 120;
    powder.scatter = 90;
    powder.stretch = 0;
    powder.particles = 64;
    powder.spray_scatter = 2;
    powder.spray_size = 1.5f;
    powder.cloud_color = {0.93f, 0.93f, 0.94f};
    powder.cloud_opacity = 0.45f; // a thick white cloud that hangs
    powder.cloud_size = 240;
    powder.cloud_rise = 15;
    powder.cloud_lifetime = 5;
    powder.fire_cloud_opacity = 0.5f;
    powder.fire_cloud_size = 300;
    powder.fire_cloud_rise = 60;
    powder.fire_cloud_lifetime = 5;
    AgentLook& co2 = l[static_cast<std::size_t>(model::AgentKind::CO2)];
    co2.color = {0.97f, 0.98f, 1.0f};
    co2.opacity = 0.28f;
    co2.speed = 800;
    co2.gravity = -0.05f; // cold gas sinks a little... but the jet carries it; snow-white
    co2.size0 = 12;
    co2.size1 = 110;
    co2.scatter = 70;
    co2.stretch = 0;
    co2.particles = 64;
    co2.spray_scatter = 2;
    co2.spray_size = 1.5f;
    co2.cloud_color = {0.97f, 0.98f, 1.0f};
    co2.cloud_opacity = 0.18f; // vanishes quickly
    co2.cloud_size = 160;
    co2.cloud_rise = -10;
    co2.cloud_lifetime = 1.5f;
    co2.fire_cloud_opacity = 0.22f;
    co2.fire_cloud_size = 200;
    co2.fire_cloud_rise = 20;
    co2.fire_cloud_lifetime = 1.8f;
    return l;
}

const std::array<AgentLook, model::kAgentKindCount> kAgentLooks = make_agent_looks();

// Value noise for textures: smooth, tileable over `period` cells.
float hash01(std::uint32_t x) {
    return static_cast<float>(particle_hash(x) >> 8) * (1.0f / 16777216.0f);
}
float lattice(int x, int y, int period, std::uint32_t seed) {
    x = ((x % period) + period) % period;
    y = ((y % period) + period) % period;
    return hash01(static_cast<std::uint32_t>(x) * 73856093u ^ static_cast<std::uint32_t>(y) * 19349663u ^ seed);
}
float value_noise(float x, float y, int period, std::uint32_t seed) {
    const int xi = static_cast<int>(std::floor(x)), yi = static_cast<int>(std::floor(y));
    const float fx = x - static_cast<float>(xi), fy = y - static_cast<float>(yi);
    const float sx = fx * fx * (3 - 2 * fx), sy = fy * fy * (3 - 2 * fy);
    const float a = lattice(xi, yi, period, seed), b = lattice(xi + 1, yi, period, seed);
    const float c = lattice(xi, yi + 1, period, seed), d = lattice(xi + 1, yi + 1, period, seed);
    return (a + (b - a) * sx) + ((c + (d - c) * sx) - (a + (b - a) * sx)) * sy;
}
float fbm(float x, float y, int period, std::uint32_t seed, int octaves) {
    float sum = 0, amp = 0.5f, norm = 0;
    for (int o = 0; o < octaves; ++o) {
        sum += amp * value_noise(x, y, period, seed + static_cast<std::uint32_t>(o) * 1013u);
        norm += amp;
        x *= 2;
        y *= 2;
        period *= 2;
        amp *= 0.5f;
    }
    return sum / norm;
}

float smoothstep(float a, float b, float x) {
    const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}

} // namespace

const char* to_string(FireQuality quality) {
    switch (quality) {
    case FireQuality::Off:
        return "off";
    case FireQuality::Low:
        return "low";
    case FireQuality::High:
        return "high";
    }
    return "?";
}

const FireLook& default_fire_look(model::FireType type) {
    const auto i = static_cast<std::size_t>(type);
    return kLooks[i < kLooks.size() ? i : 0];
}

const AgentLook& default_agent_look(model::AgentKind kind) {
    const auto i = static_cast<std::size_t>(kind);
    return kAgentLooks[i < kAgentLooks.size() ? i : 0];
}

std::uint32_t particle_hash(std::uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

ParticleAge continuous_particle(const ParticleEmitterGpu& e, std::uint32_t index) {
    const std::uint32_t newest = std::bit_cast<std::uint32_t>(e.timing[0]);
    const std::uint32_t lod = static_cast<std::uint32_t>(e.extra[3]);
    ParticleAge a;
    a.birth = (newest - index) << lod; // in units of the finest level (wraps)
    a.age = (e.timing[1] + static_cast<float>(index)) * e.timing[2];
    return a;
}

float fire_flicker(double time, std::uint32_t seed, float strength, float speed) {
    const float p1 = hash01(seed) * 6.283f, p2 = hash01(seed + 1) * 6.283f, p3 = hash01(seed + 2) * 6.283f;
    const double t = time * speed;
    // Incommensurate frequencies: no visible period.
    const float s = 0.5f * static_cast<float>(std::sin(t * 2 * kPi * 1.13 + p1)) +
                    0.3f * static_cast<float>(std::sin(t * 2 * kPi * 2.71 + p2)) +
                    0.2f * static_cast<float>(std::sin(t * 2 * kPi * 6.37 + p3));
    return 1 + strength * s;
}

std::vector<model::Image> build_particle_textures(std::uint32_t size) {
    std::vector<model::Image> layers(kParticleTextureLayers);
    const float inv = 1.0f / static_cast<float>(size);
    for (std::uint32_t l = 0; l < kParticleTextureLayers; ++l) {
        model::Image& img = layers[l];
        img.width = img.height = size;
        img.rgba.assign(std::size_t{size} * size * 4, 0);
        for (std::uint32_t y = 0; y < size; ++y) {
            for (std::uint32_t x = 0; x < size; ++x) {
                // u right, v up, both -1..1 (row 0 is the top of the image).
                const float u = (static_cast<float>(x) + 0.5f) * inv * 2 - 1;
                const float v = 1 - (static_cast<float>(y) + 0.5f) * inv * 2;
                const float r = std::sqrt(u * u + v * v);
                float grey = 1, alpha = 0, rr = 0.5f, gg = 0.5f;
                const auto tex = static_cast<ParticleTexture>(l);
                switch (tex) {
                case ParticleTexture::FlameA:
                case ParticleTexture::FlameB: {
                    // A tongue of flame: wide at the bottom, pointed at the top, torn
                    // by noise; grey = heat (bright core), alpha = coverage.
                    const std::uint32_t seed = tex == ParticleTexture::FlameA ? 11u : 23u;
                    const float n = fbm((u + 1) * 3, (v + 1) * 2.5f, 6, seed, 4);
                    const float h = (v + 1) * 0.5f; // 0 bottom .. 1 top
                    const float width = 0.75f * std::pow(std::max(0.0f, 1 - h), 0.7f) + 0.05f;
                    const float d = std::abs(u + (n - 0.5f) * 0.5f * h) / width;
                    const float body = smoothstep(1.0f, 0.35f, d) * smoothstep(0.0f, 0.15f, h + 0.05f);
                    const float torn = smoothstep(0.25f, 0.6f, n + 0.35f * (1 - h));
                    alpha = std::clamp(body * torn, 0.0f, 1.0f);
                    grey = std::clamp(0.35f + 0.65f * smoothstep(1.0f, 0.0f, d) * (1 - 0.6f * h), 0.0f, 1.0f);
                    break;
                }
                case ParticleTexture::SmokeA:
                case ParticleTexture::SmokeB: {
                    // A billowing puff: a soft disc with fractal edges and inner shading.
                    const std::uint32_t seed = tex == ParticleTexture::SmokeA ? 37u : 53u;
                    const float n = fbm((u + 1) * 2, (v + 1) * 2, 4, seed, 5);
                    const float edge = r + (n - 0.5f) * 0.55f;
                    alpha = smoothstep(0.95f, 0.35f, edge);
                    grey = std::clamp(0.55f + 0.45f * (n - 0.5f) * 2 + 0.25f * v, 0.25f, 1.0f);
                    break;
                }
                case ParticleTexture::Dot: {
                    const float g = std::exp(-r * r * 9);
                    alpha = g * smoothstep(1.0f, 0.8f, r);
                    grey = 1;
                    break;
                }
                case ParticleTexture::Haze: {
                    // Signed offsets from noise gradients, faded towards the edge.
                    const float e = 0.08f;
                    const float n0 = fbm((u + 1) * 3, (v + 1) * 3, 6, 71u, 3);
                    const float nx = fbm((u + e + 1) * 3, (v + 1) * 3, 6, 71u, 3);
                    const float ny = fbm((u + 1) * 3, (v + e + 1) * 3, 6, 71u, 3);
                    const float fade = smoothstep(1.0f, 0.3f, r);
                    rr = 0.5f + std::clamp((nx - n0) / e * 0.35f, -0.5f, 0.5f) * fade;
                    gg = 0.5f + std::clamp((ny - n0) / e * 0.35f, -0.5f, 0.5f) * fade;
                    alpha = fade;
                    grey = 0;
                    break;
                }
                case ParticleTexture::Scorch: {
                    // Soot: dense in the middle, blotchy towards an irregular edge.
                    const float n = fbm((u + 1) * 3, (v + 1) * 3, 6, 97u, 5);
                    const float edge = r + (n - 0.5f) * 0.6f;
                    alpha = smoothstep(0.95f, 0.2f, edge) * (0.75f + 0.25f * n);
                    grey = 0.05f + 0.1f * n;
                    break;
                }
                case ParticleTexture::Streak: {
                    // A thin vertical streak (sparks, water jets), soft ends.
                    const float across = std::exp(-u * u * 40);
                    const float along = smoothstep(1.0f, 0.6f, std::abs(v));
                    alpha = across * along;
                    grey = 1;
                    break;
                }
                }
                std::uint8_t* p = &img.rgba[(std::size_t{y} * size + x) * 4];
                if (tex == ParticleTexture::Haze) {
                    p[0] = static_cast<std::uint8_t>(std::lround(std::clamp(rr, 0.0f, 1.0f) * 255));
                    p[1] = static_cast<std::uint8_t>(std::lround(std::clamp(gg, 0.0f, 1.0f) * 255));
                    p[2] = 128;
                } else {
                    const auto g = static_cast<std::uint8_t>(std::lround(std::clamp(grey, 0.0f, 1.0f) * 255));
                    p[0] = p[1] = p[2] = g;
                }
                p[3] = static_cast<std::uint8_t>(std::lround(std::clamp(alpha, 0.0f, 1.0f) * 255));
            }
        }
    }
    return layers;
}

// --- FireEffects -------------------------------------------------------------

FireEffects::FireEffects(FireSettings settings)
    : settings_(settings), looks_(kLooks), agent_looks_(kAgentLooks) {}

void FireEffects::reset() {
    bursts_.clear();
    scorches_.clear();
    blankets_.clear();
    frame_.clear();
    light_count_ = 0;
    stats_ = {};
}

void FireEffects::set_sky(const FrameParams& frame) {
    frame_.ambient = frame.sky_ambient;
    for (std::uint32_t i = 0; i < frame.light_count && i < kMaxLights; ++i) {
        if (frame.lights[i].type == Light::Type::Directional) {
            frame_.sun_direction = normalize(frame.lights[i].direction);
            frame_.sun_color = frame.lights[i].color;
            break;
        }
    }
}

FireEffects::Pending& FireEffects::push(ParticleKind kind, std::uint32_t seed, std::uint32_t full,
                                        float distance, std::uint32_t group, std::uint8_t order) {
    Pending& p = pending_.emplace_back();
    std::memset(&p.e, 0, sizeof p.e);
    p.e.misc[0] = static_cast<float>(kind);
    p.e.misc[1] = bits(seed);
    p.distance = distance;
    p.full = full;
    p.group = group;
    p.order = order;
    return p;
}

std::uint32_t FireEffects::lod_for(float size, float distance, const FireView& view) const {
    // Full detail while the effect is at least ~160 pixels tall; one halving per
    // halving of its size on screen.
    const float pixels = size * view.pixels_per_unit_at_1 / std::max(distance, 1.0f);
    const float factor = settings_.quality == FireQuality::Low ? 320.0f : 160.0f;
    if (pixels >= factor) {
        return 0;
    }
    return std::min<std::uint32_t>(5, static_cast<std::uint32_t>(std::log2(factor / std::max(pixels, 1e-3f)) + 0.5f));
}

void FireEffects::add_fire(const model::FireEmitter& f, const FireView& view, std::uint32_t group) {
    const FireLook& look = looks_[static_cast<std::size_t>(f.type) < looks_.size() ? static_cast<std::size_t>(f.type) : 0];
    const float radius = std::max(f.radius, 5.0f);
    const float intensity = std::clamp(f.intensity, 0.0f, 1.0f);
    const float smoke = std::clamp(f.smoke, 0.0f, 1.0f);
    const float flame_h = radius * look.flame_height * (0.35f + 0.65f * intensity) * (f.inside ? 0.5f : 1.0f);
    const float column = 40 * radius * look.smoke_rise + 1500; // how far up the smoke goes (bounds)
    const Vec3 up_center = f.position + Vec3{0, 0, column * 0.4f};
    if (!sphere_visible(view.frustum, up_center, column * 0.7f + radius * 2)) {
        return;
    }
    ++stats_.fires_visible;
    const float distance = length(f.position - view.eye);
    const std::uint32_t seed = particle_hash(f.id * 2654435761u + 0x1234567u);
    const Vec3 fire_light = look.light_color * (look.flame_brightness * 0.25f * (0.3f + 0.7f * intensity));
    const float scale = std::sqrt(radius / 50.0f); // particle counts grow with the square root of size
    const Vec3 wind = settings_.wind;
    const std::uint32_t base_lod = lod_for(std::max(flame_h, radius * 2), distance, view);

    auto continuous = [](Pending& p, float lifetime) { p.lifetime = lifetime; };

    // Smoke first (behind the flames in drawing order).
    if (smoke > 0.02f && look.smoke_opacity > 0) {
        const std::uint32_t full = pow2_floor(48 * scale * (0.5f + smoke) * look.smoke_size);
        Pending& p = push(ParticleKind::Smoke, seed ^ 0x51u, full, distance, group, 0);
        p.lod = base_lod;
        const float rise = 180 * look.smoke_rise * std::sqrt(radius / 50) * (0.5f + 0.5f * intensity);
        const float drag = 0.35f;
        set4(p.e.origin, f.position + Vec3{0, 0, flame_h * 0.6f}, radius * 0.6f);
        set4(p.e.velocity, Vec3{0, 0, rise * 0.6f}, rise * 0.2f);
        set4(p.e.accel, wind * drag + Vec3{0, 0, rise * 0.4f * drag}, drag);
        const float size0 = radius * 1.2f * look.smoke_size, size1 = (radius * 3.5f + 150) * look.smoke_size;
        set4(p.e.shape, size0, size1, 0, 0);
        const Vec3 c = look.smoke_color;
        const float opacity = look.smoke_opacity * (0.35f + 0.65f * smoke);
        set4(p.e.color0, c * 0.6f, opacity);
        set4(p.e.color1, c * 1.1f, 0);
        set4(p.e.light, fire_light * (f.inside ? 1.4f : 1.0f), 0.25f);
        p.e.extra[0] = flame_h * 0.3f;
        p.e.extra[1] = 0.25f;
        p.e.misc[3] = bits(kFlagTexB);
        continuous(p, 9.0f * std::sqrt(look.smoke_rise));
        p.e.timing[3] = std::clamp(0.3f + 0.7f * smoke, 0.0f, 1.0f);
    }
    // Glow: one soft light around the fire.
    if (settings_.quality == FireQuality::High && intensity > 0.05f) {
        Pending& p = push(ParticleKind::Glow, seed ^ 0x61u, 1, distance, group, 1);
        set4(p.e.origin, f.position + Vec3{0, 0, flame_h * 0.35f}, 0);
        const float size = radius * 3.5f + flame_h * 1.5f;
        set4(p.e.shape, size, size, 1, 1);
        const Vec3 c = look.light_color * (0.06f * look.flame_brightness * intensity * (f.inside ? 1.5f : 1.0f));
        set4(p.e.color0, c, 0);
        set4(p.e.color1, c, 0);
        set4(p.e.light, 0, 0, 0, look.flicker);
        p.e.extra[1] = look.flicker_speed;
        p.e.timing[3] = 1;
        p.e.misc[3] = bits(kFlagBurst);
        p.burst = true; // a burst of one that never ages
        p.burst_age = 0.5f;
        p.lifetime = 1;
    }
    // Flames.
    if (intensity > 0.02f && !f.inside) {
        const std::uint32_t full = pow2_floor(64 * scale * look.flame_density);
        Pending& p = push(ParticleKind::Flame, seed ^ 0x71u, full, distance, group, 2);
        p.lod = base_lod;
        const float lifetime = 0.55f + 0.25f * std::sqrt(radius / 50);
        const float rise = flame_h / lifetime * 1.4f;
        set4(p.e.origin, f.position, radius * 0.75f);
        set4(p.e.velocity, Vec3{0, 0, rise * 0.4f}, rise * 0.15f);
        set4(p.e.accel, wind * 0.6f + Vec3{0, 0, rise * 1.6f}, 0.6f);
        const float size = std::max(radius * 0.8f, 18.0f) * (0.6f + 0.4f * intensity);
        set4(p.e.shape, size, size * 0.35f, 0, 0);
        const float b = look.flame_brightness * (0.4f + 0.6f * intensity);
        set4(p.e.color0, look.flame_core * b, 0);
        set4(p.e.color1, look.flame_tip * (b * 0.5f), 0);
        set4(p.e.light, look.flame_base * b, 0.6f);
        p.e.extra[0] = radius * 0.1f;
        p.e.extra[1] = 1.2f;
        p.e.misc[3] = bits(kFlagTexB);
        continuous(p, lifetime);
        p.e.timing[3] = 0.5f + 0.5f * intensity;
    } else if (f.inside && intensity > 0.02f) {
        // Burning inside: a few flames licking out of openings.
        Pending& p = push(ParticleKind::Flame, seed ^ 0x72u, pow2_floor(8 * scale), distance, group, 2);
        p.lod = base_lod;
        set4(p.e.origin, f.position, radius * 0.5f);
        set4(p.e.velocity, Vec3{0, 0, radius}, radius * 0.3f);
        set4(p.e.accel, wind * 0.6f + Vec3{0, 0, radius * 2}, 0.6f);
        set4(p.e.shape, radius * 0.6f, radius * 0.2f, 0, 0);
        const float b = look.flame_brightness * intensity;
        set4(p.e.color0, look.flame_core * b, 0);
        set4(p.e.color1, look.flame_tip * (b * 0.5f), 0);
        set4(p.e.light, 0, 0, 0, 0.6f);
        p.e.misc[3] = bits(kFlagTexB);
        continuous(p, 0.6f);
        p.e.timing[3] = intensity;
    }
    // Embers and sparks.
    const float ember_amount = look.embers * intensity;
    if (ember_amount > 0.05f) {
        const std::uint32_t full = pow2_floor(16 * scale * ember_amount);
        Pending& p = push(ParticleKind::Ember, seed ^ 0x81u, full, distance, group, 3);
        p.lod = base_lod;
        const float rise = 120 + flame_h * 0.6f;
        set4(p.e.origin, f.position + Vec3{0, 0, flame_h * 0.3f}, radius * 0.8f);
        set4(p.e.velocity, Vec3{0, 0, rise}, rise * 0.5f);
        set4(p.e.accel, wind * 0.8f + Vec3{0, 0, -20}, 0.8f);
        set4(p.e.shape, 4, 2, 0, 0);
        set4(p.e.color0, Vec3{1.0f, 0.45f, 0.1f} * 12, 0);
        set4(p.e.color1, Vec3{0.8f, 0.12f, 0.01f} * 4, 0);
        set4(p.e.light, 0, 0, 0, 1.5f);
        continuous(p, 3.0f);
        p.e.timing[3] = 1;
    }
    if (look.sparks * intensity > 0.05f) {
        const std::uint32_t full = pow2_floor(16 * scale * look.sparks * intensity);
        Pending& p = push(ParticleKind::Spark, seed ^ 0x91u, full, distance, group, 4);
        p.lod = base_lod;
        set4(p.e.origin, f.position + Vec3{0, 0, flame_h * 0.4f}, radius * 0.3f);
        set4(p.e.velocity, Vec3{0, 0, 150}, 350);
        set4(p.e.accel, Vec3{0, 0, kGravity}, 0.5f);
        set4(p.e.shape, 3, 1.5f, 0, 0);
        set4(p.e.color0, Vec3{1.0f, 0.9f, 0.7f} * 20, 0);
        set4(p.e.color1, Vec3{1.0f, 0.4f, 0.1f} * 6, 0);
        p.e.extra[2] = 0.06f; // stretch: seconds of motion the streak shows
        continuous(p, 0.9f);
        p.e.timing[3] = 1;
    }
    // Heat haze above the flames.
    if (settings_.quality == FireQuality::High && look.haze > 0 && intensity > 0.1f && base_lod < 4) {
        const std::uint32_t full = pow2_floor(8 * scale);
        Pending& p = push(ParticleKind::Haze, seed ^ 0xa1u, full, distance, group, 5);
        p.lod = base_lod;
        set4(p.e.origin, f.position + Vec3{0, 0, flame_h * 0.7f}, radius * 0.6f);
        set4(p.e.velocity, Vec3{0, 0, flame_h * 0.8f}, flame_h * 0.1f);
        set4(p.e.accel, wind * 0.5f, 0.5f);
        set4(p.e.shape, radius * 1.5f + flame_h * 0.5f, radius * 2.5f + flame_h, 0, 0);
        const float s = look.haze * intensity;
        set4(p.e.color0, s, s, 0, 0);
        set4(p.e.color1, 0, 0, 0, 0);
        continuous(p, 1.6f);
        p.e.timing[3] = 1;
        frame_.haze = true;
    }
}

void FireEffects::add_stream(const model::AgentStream& s, const FireView& view, std::uint32_t group) {
    const Vec3 mid = (s.nozzle + s.target) * 0.5f;
    const float span = length(s.target - s.nozzle);
    if (span < 1 || s.flow <= 0.01f || !sphere_visible(view.frustum, mid, span * 0.6f + 300)) {
        return;
    }
    const auto ki = static_cast<std::size_t>(s.kind);
    const AgentLook& look = agent_looks_[ki < agent_looks_.size() ? ki : 0];
    const float distance = length(mid - view.eye);
    const std::uint32_t seed = particle_hash(s.id * 0x9E3779B9u + 0x777u);
    const std::uint32_t lod = lod_for(span, distance, view);
    const float spray = std::clamp(s.spray, 0.0f, 1.0f);
    const float flow = std::clamp(s.flow, 0.0f, 1.0f);
    // A ballistic arc from the nozzle that lands on the target after `flight` seconds;
    // a spray leaves slower and spreads.
    const float speed = std::max(look.speed * (1.0f - 0.45f * spray), 50.0f);
    const float flight = std::clamp(span / speed, 0.25f, 2.5f);
    const float g = kGravity * look.gravity;
    const Vec3 v0 = (s.target - s.nozzle) * (1.0f / flight) - Vec3{0, 0, 0.5f * g * flight};
    Pending& p = push(ParticleKind::Spray, seed, pow2_floor(static_cast<float>(std::max<std::uint32_t>(look.particles, 1))), distance,
                      group, 6);
    p.lod = lod;
    set4(p.e.origin, s.nozzle, 3);
    const float scatter = look.scatter * (1.0f + (look.spray_scatter - 1.0f) * spray);
    set4(p.e.velocity, v0, scatter);
    set4(p.e.accel, Vec3{0, 0, g}, 0);
    const float size1 = look.size1 * (1.0f + (look.spray_size - 1.0f) * spray);
    set4(p.e.shape, look.size0, size1, 0, 0);
    const float opacity = look.opacity * (1.0f - 0.6f * spray); // a mist is thin
    set4(p.e.color0, look.color, opacity);
    set4(p.e.color1, look.color, opacity * 0.2f);
    p.e.extra[2] = look.stretch * (1.0f - spray);
    p.lifetime = flight;
    p.e.timing[3] = flow;
    // The cloud where it lands: steam for water on fire.
    const bool on_fire = s.hits_fire;
    const float c_opacity = on_fire ? look.fire_cloud_opacity : look.cloud_opacity;
    if (c_opacity <= 0) {
        return;
    }
    const float c_size = on_fire ? look.fire_cloud_size : look.cloud_size;
    const float c_rise = on_fire ? look.fire_cloud_rise : look.cloud_rise;
    const float c_life = on_fire ? look.fire_cloud_lifetime : look.cloud_lifetime;
    const Vec3 c_color = on_fire && look.blanket <= 0 && s.kind == model::AgentKind::Water
                             ? Vec3{0.9f, 0.91f, 0.93f}
                             : look.cloud_color;
    Pending& c = push(ParticleKind::Smoke, seed ^ 0x5u, on_fire ? 32u : 16u, distance, group, 7);
    c.lod = lod;
    set4(c.e.origin, s.target, 30 + 60 * spray);
    set4(c.e.velocity, Vec3{0, 0, c_rise}, 40 + 40 * spray);
    set4(c.e.accel, settings_.wind * 0.5f + Vec3{0, 0, c_rise * 0.4f}, 0.5f);
    set4(c.e.shape, c_size * 0.15f, c_size * (1.0f + 0.5f * spray), 0, 0);
    set4(c.e.color0, c_color, c_opacity);
    set4(c.e.color1, c_color, 0);
    set4(c.e.light, 0, 0, 0, 0.3f);
    c.e.misc[3] = bits(kFlagTexB);
    c.lifetime = c_life;
    c.e.timing[3] = flow;
}

void FireEffects::add_burst(const Burst& b, const FireView& view, double time, std::uint32_t group) {
    const model::FireEvent& ev = b.event;
    const float age = static_cast<float>(time - b.start);
    const float r = std::max(ev.radius, 20.0f);
    if (!sphere_visible(view.frustum, ev.position + Vec3{0, 0, r * 2}, r * 6 + 500)) {
        return;
    }
    const float distance = length(ev.position - view.eye);
    const std::uint32_t seed = particle_hash(static_cast<std::uint32_t>(b.start * 1000.0) ^ 0xb00bu);
    const std::uint32_t lod = lod_for(r * 2, distance, view);
    const FireLook& look = looks_[static_cast<std::size_t>(ev.type) < looks_.size() ? static_cast<std::size_t>(ev.type) : 0];
    auto burst = [&](ParticleKind kind, std::uint32_t full, std::uint8_t order, float spread_s, float lifetime) -> Pending& {
        Pending& p = push(kind, seed ^ (order * 0x1001u), full, distance, group, order);
        p.lod = lod;
        p.e.misc[3] = bits(kFlagBurst);
        p.e.timing[3] = 1;
        p.e.shape[2] = lifetime;
        p.burst = true;
        p.burst_age = age;
        p.spread = spread_s;
        p.lifetime = lifetime;
        return p;
    };
    switch (ev.kind) {
    case model::FireEventKind::Explosion: {
        Pending& smoke = burst(ParticleKind::Smoke, 64, 0, 0.6f, 9);
        set4(smoke.e.origin, ev.position + Vec3{0, 0, r * 0.3f}, r * 0.5f);
        set4(smoke.e.velocity, Vec3{0, 0, r * 1.2f}, r * 1.5f);
        set4(smoke.e.accel, settings_.wind * 0.4f + Vec3{0, 0, r * 0.1f}, 0.9f);
        set4(smoke.e.shape, r * 0.8f, r * 3.5f, 9, 0);
        set4(smoke.e.color0, Vec3{0.06f, 0.055f, 0.05f}, 0.85f);
        set4(smoke.e.color1, Vec3{0.2f, 0.19f, 0.18f}, 0);
        set4(smoke.e.light, look.light_color * 3, 0.4f);
        smoke.e.misc[3] = bits(kFlagBurst | kFlagTexB);
        Pending& fire = burst(ParticleKind::Flame, 64, 1, 0.12f, 1.1f);
        set4(fire.e.origin, ev.position + Vec3{0, 0, r * 0.2f}, r * 0.3f);
        set4(fire.e.velocity, Vec3{0, 0, r * 1.5f}, r * 4.0f);
        set4(fire.e.accel, Vec3{0, 0, r * 1.5f}, 3.0f);
        set4(fire.e.shape, r * 0.9f, r * 1.6f, 1.1f, 0);
        set4(fire.e.color0, Vec3{1.0f, 0.75f, 0.35f} * 14, 0);
        set4(fire.e.color1, Vec3{0.8f, 0.2f, 0.03f} * 3, 0);
        set4(fire.e.light, 0, 0, 0, 0.5f);
        fire.e.misc[3] = bits(kFlagBurst | kFlagTexB);
        Pending& sparks = burst(ParticleKind::Spark, 64, 2, 0.05f, 1.6f);
        set4(sparks.e.origin, ev.position + Vec3{0, 0, r * 0.3f}, r * 0.2f);
        set4(sparks.e.velocity, Vec3{0, 0, r * 2}, r * 6);
        set4(sparks.e.accel, Vec3{0, 0, kGravity}, 0.4f);
        set4(sparks.e.shape, 5, 3, 1.6f, 0);
        set4(sparks.e.color0, Vec3{1.0f, 0.85f, 0.5f} * 25, 0);
        set4(sparks.e.color1, Vec3{1.0f, 0.3f, 0.05f} * 5, 0);
        sparks.e.extra[2] = 0.05f;
        Pending& debris = burst(ParticleKind::Debris, 32, 3, 0.05f, 2.5f);
        set4(debris.e.origin, ev.position + Vec3{0, 0, r * 0.3f}, r * 0.3f);
        set4(debris.e.velocity, Vec3{0, 0, r * 3}, r * 4);
        set4(debris.e.accel, Vec3{0, 0, kGravity}, 0.1f);
        set4(debris.e.shape, r * 0.08f + 4, r * 0.08f + 4, 2.5f, 0);
        set4(debris.e.color0, Vec3{0.05f, 0.045f, 0.04f}, 1);
        set4(debris.e.color1, Vec3{0.05f, 0.045f, 0.04f}, 1);
        debris.e.extra[1] = 6;
        Pending& flash = burst(ParticleKind::Glow, 1, 4, 0, 0.7f);
        set4(flash.e.origin, ev.position + Vec3{0, 0, r * 0.5f}, 0);
        set4(flash.e.shape, r * 7, r * 9, 0.7f, 0);
        set4(flash.e.color0, Vec3{1.0f, 0.7f, 0.35f} * 3, 0);
        set4(flash.e.color1, Vec3{1.0f, 0.4f, 0.1f} * 0, 0);
        if (settings_.quality == FireQuality::High) {
            Pending& shock = burst(ParticleKind::Haze, 8, 5, 0.05f, 0.6f);
            set4(shock.e.origin, ev.position + Vec3{0, 0, r * 0.5f}, r * 0.2f);
            set4(shock.e.velocity, Vec3{}, r * 6);
            set4(shock.e.shape, r * 2, r * 8, 0.6f, 0);
            set4(shock.e.color0, 4, 4, 0, 0);
            frame_.haze = true;
        }
        break;
    }
    case model::FireEventKind::Collapse: {
        Pending& dust = burst(ParticleKind::Smoke, 64, 0, 1.0f, 10);
        set4(dust.e.origin, ev.position + Vec3{0, 0, 20}, r * 0.8f);
        set4(dust.e.velocity, Vec3{0, 0, r * 0.4f}, r * 1.6f);
        set4(dust.e.accel, settings_.wind * 0.5f, 0.7f);
        set4(dust.e.shape, r * 0.6f, r * 2.8f, 10, 0);
        set4(dust.e.color0, Vec3{0.32f, 0.29f, 0.25f}, 0.8f);
        set4(dust.e.color1, Vec3{0.4f, 0.37f, 0.33f}, 0);
        set4(dust.e.light, look.light_color * 2, 0.3f);
        dust.e.misc[3] = bits(kFlagBurst | kFlagTexB);
        Pending& embers = burst(ParticleKind::Ember, 64, 1, 0.8f, 4);
        set4(embers.e.origin, ev.position + Vec3{0, 0, 30}, r * 0.8f);
        set4(embers.e.velocity, Vec3{0, 0, 300}, 250);
        set4(embers.e.accel, settings_.wind + Vec3{0, 0, -30}, 0.8f);
        set4(embers.e.shape, 5, 2, 4, 0);
        set4(embers.e.color0, Vec3{1.0f, 0.5f, 0.1f} * 14, 0);
        set4(embers.e.color1, Vec3{0.8f, 0.12f, 0.01f} * 3, 0);
        set4(embers.e.light, 0, 0, 0, 1.5f);
        Pending& debris = burst(ParticleKind::Debris, 32, 2, 0.4f, 1.5f);
        set4(debris.e.origin, ev.position + Vec3{0, 0, r * 0.8f}, r * 0.6f);
        set4(debris.e.velocity, Vec3{0, 0, 0}, r * 0.6f);
        set4(debris.e.accel, Vec3{0, 0, kGravity}, 0.1f);
        set4(debris.e.shape, r * 0.07f + 4, r * 0.07f + 4, 1.5f, 0);
        set4(debris.e.color0, Vec3{0.06f, 0.05f, 0.045f}, 1);
        set4(debris.e.color1, Vec3{0.06f, 0.05f, 0.045f}, 1);
        debris.e.extra[1] = 4;
        break;
    }
    case model::FireEventKind::Flashover: {
        Pending& fire = burst(ParticleKind::Flame, 64, 0, 0.4f, 1.4f);
        set4(fire.e.origin, ev.position, r * 0.6f);
        set4(fire.e.velocity, Vec3{0, 0, r * 1.5f}, r * 2.0f);
        set4(fire.e.accel, Vec3{0, 0, r * 2}, 1.5f);
        set4(fire.e.shape, r * 0.8f, r * 0.5f, 1.4f, 0);
        set4(fire.e.color0, look.flame_core * (look.flame_brightness * 1.6f), 0);
        set4(fire.e.color1, look.flame_tip * look.flame_brightness, 0);
        set4(fire.e.light, 0, 0, 0, 0.6f);
        fire.e.misc[3] = bits(kFlagBurst | kFlagTexB);
        Pending& smoke = burst(ParticleKind::Smoke, 32, 1, 1.0f, 6);
        set4(smoke.e.origin, ev.position + Vec3{0, 0, r}, r * 0.6f);
        set4(smoke.e.velocity, Vec3{0, 0, r * 1.2f}, r * 0.6f);
        set4(smoke.e.accel, settings_.wind * 0.4f, 0.5f);
        set4(smoke.e.shape, r * 0.8f, r * 3, 6, 0);
        set4(smoke.e.color0, look.smoke_color * 0.5f, 0.8f);
        set4(smoke.e.color1, look.smoke_color, 0);
        set4(smoke.e.light, look.light_color * 3, 0.3f);
        smoke.e.misc[3] = bits(kFlagBurst | kFlagTexB);
        break;
    }
    case model::FireEventKind::FlareUp: {
        // Water flashing to steam under burning fat throws the fuel up as burning
        // droplets: a tall fireball, white steam, falling burning drops.
        Pending& fire = burst(ParticleKind::Flame, 64, 0, 0.35f, 1.4f);
        set4(fire.e.origin, ev.position, r * 0.4f);
        set4(fire.e.velocity, Vec3{0, 0, r * 3.5f}, r * 2.0f);
        set4(fire.e.accel, Vec3{0, 0, r * 1.0f}, 1.2f);
        set4(fire.e.shape, r * 0.6f, r * 1.0f, 1.4f, 0);
        set4(fire.e.color0, look.flame_core * (look.flame_brightness * 0.9f), 0);
        set4(fire.e.color1, look.flame_tip * (look.flame_brightness * 0.6f), 0);
        set4(fire.e.light, 0, 0, 0, 0.7f);
        fire.e.misc[3] = bits(kFlagBurst | kFlagTexB);
        Pending& steam = burst(ParticleKind::Smoke, 32, 1, 0.4f, 4);
        set4(steam.e.origin, ev.position + Vec3{0, 0, r * 0.5f}, r * 0.5f);
        set4(steam.e.velocity, Vec3{0, 0, r * 2.5f}, r * 1.2f);
        set4(steam.e.accel, settings_.wind * 0.5f, 0.8f);
        set4(steam.e.shape, r * 0.6f, r * 3.0f, 4, 0);
        set4(steam.e.color0, Vec3{0.85f, 0.85f, 0.86f}, 0.5f);
        set4(steam.e.color1, look.smoke_color, 0);
        set4(steam.e.light, look.light_color * 3, 0.3f);
        steam.e.misc[3] = bits(kFlagBurst | kFlagTexB);
        Pending& drops = burst(ParticleKind::Ember, 64, 2, 0.2f, 2.2f);
        set4(drops.e.origin, ev.position + Vec3{0, 0, r * 0.5f}, r * 0.4f);
        set4(drops.e.velocity, Vec3{0, 0, r * 3.0f}, r * 3.0f);
        set4(drops.e.accel, Vec3{0, 0, kGravity}, 0.3f);
        set4(drops.e.shape, 8, 4, 2.2f, 0);
        set4(drops.e.color0, Vec3{1.0f, 0.55f, 0.12f} * 16, 0);
        set4(drops.e.color1, Vec3{0.8f, 0.15f, 0.02f} * 4, 0);
        set4(drops.e.light, 0, 0, 0, 0.5f);
        break;
    }
    case model::FireEventKind::Arc: {
        // Water on live equipment: a blue-white flash, a shower of sparks, a puff of
        // acrid smoke.
        Pending& flash = burst(ParticleKind::Glow, 1, 0, 0, 0.35f);
        set4(flash.e.origin, ev.position, 0);
        set4(flash.e.shape, r * 4, r * 5, 0.35f, 0);
        set4(flash.e.color0, Vec3{0.6f, 0.75f, 1.0f} * 6, 0);
        set4(flash.e.color1, Vec3{0.6f, 0.75f, 1.0f} * 0, 0);
        Pending& sparks = burst(ParticleKind::Spark, 64, 1, 0.3f, 1.0f);
        set4(sparks.e.origin, ev.position, r * 0.1f);
        set4(sparks.e.velocity, Vec3{0, 0, r * 1.5f}, r * 5);
        set4(sparks.e.accel, Vec3{0, 0, kGravity}, 0.5f);
        set4(sparks.e.shape, 4, 2, 1.0f, 0);
        set4(sparks.e.color0, Vec3{0.75f, 0.85f, 1.0f} * 30, 0);
        set4(sparks.e.color1, Vec3{1.0f, 0.5f, 0.15f} * 5, 0);
        sparks.e.extra[2] = 0.04f;
        Pending& smoke = burst(ParticleKind::Smoke, 16, 2, 0.4f, 4);
        set4(smoke.e.origin, ev.position, r * 0.3f);
        set4(smoke.e.velocity, Vec3{0, 0, r * 0.8f}, r * 0.5f);
        set4(smoke.e.accel, settings_.wind * 0.5f, 0.6f);
        set4(smoke.e.shape, r * 0.5f, r * 2.0f, 4, 0);
        set4(smoke.e.color0, Vec3{0.2f, 0.2f, 0.21f}, 0.5f);
        set4(smoke.e.color1, Vec3{0.3f, 0.3f, 0.31f}, 0);
        smoke.e.misc[3] = bits(kFlagBurst | kFlagTexB);
        break;
    }
    }
}

void FireEffects::add_scorch(const Scorch& sc, const FireView& view, std::uint32_t group) {
    if (sc.amount <= 0.01f) {
        return;
    }
    add_mark(particle_hash(sc.id ^ 0x5c0u), sc.position, sc.radius * (0.6f + 0.8f * sc.amount), Vec3{},
             std::min(1.0f, sc.amount * 1.5f) * 0.75f, view, group);
}

void FireEffects::add_mark(std::uint32_t seed, Vec3 position, float radius, Vec3 color, float alpha,
                           const FireView& view, std::uint32_t group) {
    if (alpha <= 0.005f || !sphere_visible(view.frustum, position, radius * 2)) {
        return;
    }
    const float distance = length(position - view.eye);
    Pending& p = push(ParticleKind::Scorch, seed, 1, distance, group, 0);
    set4(p.e.origin, position, 0);
    set4(p.e.shape, radius, radius, 1, 1);
    set4(p.e.color0, color, alpha);
    p.e.misc[3] = bits(kFlagBurst);
    p.burst = true;
    p.burst_age = 0.5f;
    p.lifetime = 1;
    p.e.timing[3] = 1;
}

void FireEffects::update_blankets(const model::FireFrame& fires, float dt) {
    const float cell = std::max(settings_.blanket_cell, 1.0f);
    for (auto& b : blankets_) {
        b.amount -= dt / std::max(b.life, 1.0f); // decays unless fed below
    }
    for (const auto& st : fires.streams) {
        const auto ki = static_cast<std::size_t>(st.kind);
        const AgentLook& look = agent_looks_[ki < agent_looks_.size() ? ki : 0];
        if (look.blanket <= 0 || st.flow <= 0.01f) {
            continue;
        }
        const auto cx = static_cast<std::int64_t>(std::floor(st.target.x / cell));
        const auto cy = static_cast<std::int64_t>(std::floor(st.target.y / cell));
        const std::int64_t key = (cx << 32) ^ (cy & 0xFFFFFFFF);
        auto it = std::find_if(blankets_.begin(), blankets_.end(), [&](const Blanket& b) { return b.key == key; });
        if (it == blankets_.end()) {
            if (blankets_.size() >= settings_.max_blankets) {
                it = std::min_element(blankets_.begin(), blankets_.end(),
                                      [](const Blanket& a, const Blanket& b) { return a.amount < b.amount; });
                *it = Blanket{};
            } else {
                it = blankets_.insert(blankets_.end(), Blanket{});
            }
            it->key = key;
            it->position = st.target;
        }
        const float spray = std::clamp(st.spray, 0.0f, 1.0f);
        it->color = look.blanket_color;
        it->life = look.blanket_life;
        it->radius = std::max(it->radius, cell * (0.7f + 0.6f * spray));
        it->amount = std::min(1.0f, it->amount + dt * (std::clamp(st.flow, 0.0f, 1.0f) * look.blanket /
                                                       std::max(look.blanket_seconds, 0.1f) + 1.0f / it->life));
    }
    std::erase_if(blankets_, [](const Blanket& b) { return b.amount <= 0; });
}

void FireEffects::choose_lights(const model::FireFrame& fires, const FireView& view, double time) {
    light_count_ = 0;
    if (settings_.quality == FireQuality::Off) {
        return;
    }
    const std::uint32_t budget = std::min<std::uint32_t>(
        settings_.quality == FireQuality::High ? settings_.lights_high : settings_.lights_low,
        static_cast<std::uint32_t>(lights_.size()));
    candidates_.clear();
    for (const auto& f : fires.emitters) {
        const FireLook& look = looks_[static_cast<std::size_t>(f.type) < looks_.size() ? static_cast<std::size_t>(f.type) : 0];
        const float intensity = std::clamp(f.intensity, 0.0f, 1.0f);
        if (intensity <= 0.02f) {
            continue;
        }
        const float radius = std::max(f.radius, 5.0f);
        FireLight l;
        const float power = look.light_power * intensity * radius * 600 * (f.inside ? 0.6f : 1.0f);
        l.position = f.position + Vec3{0, 0, radius * look.flame_height * 0.4f};
        l.color = look.light_color * power;
        l.range = std::clamp(radius * 14 * std::sqrt(intensity), 300.0f, 4000.0f);
        const float d = length(l.position - view.focus);
        if (d > l.range + 8000) {
            continue;
        }
        l.score = power / (1 + (d / l.range) * (d / l.range));
        // The light's flicker seed: the fire's id (kept in range via the hash).
        l.color = l.color * fire_flicker(time, f.id, look.flicker, look.flicker_speed);
        candidates_.push_back(l);
    }
    for (const auto& b : bursts_) {
        const float age = static_cast<float>(time - b.start);
        const auto kind = b.event.kind;
        const bool arc = kind == model::FireEventKind::Arc;
        if ((kind != model::FireEventKind::Explosion && kind != model::FireEventKind::FlareUp && !arc) ||
            age > (arc ? 0.35f : 0.8f)) {
            continue;
        }
        FireLight l;
        const float r = std::max(b.event.radius, 20.0f);
        const float k = arc ? std::exp(-age * 9) * (0.6f + 0.4f * std::sin(age * 90.0f))
                            : std::exp(-age * (kind == model::FireEventKind::FlareUp ? 3.0f : 5.0f));
        l.position = b.event.position + Vec3{0, 0, r * 0.6f};
        l.color = (arc ? Vec3{0.6f, 0.75f, 1.0f} * 0.5f : Vec3{1.0f, 0.65f, 0.3f}) * (r * r * 60 * k);
        l.range = std::clamp(r * 25, 500.0f, 8000.0f);
        const float d = length(l.position - view.focus);
        l.score = 1e12f * k / (1 + d / l.range); // explosions first
        candidates_.push_back(l);
    }
    std::sort(candidates_.begin(), candidates_.end(),
              [](const FireLight& a, const FireLight& b) { return a.score > b.score; });
    const float merge2 = settings_.light_merge_distance * settings_.light_merge_distance;
    for (const auto& c : candidates_) {
        bool merged = false;
        for (std::uint32_t i = 0; i < light_count_; ++i) {
            const Vec3 d = c.position - lights_[i].position;
            if (dot(d, d) < merge2) {
                // One light for nearby fires: the sum of their light, its range widened.
                lights_[i].color = lights_[i].color + c.color;
                lights_[i].range = std::max(lights_[i].range, c.range) + std::sqrt(dot(d, d)) * 0.5f;
                merged = true;
                break;
            }
        }
        if (!merged) {
            if (light_count_ >= budget) {
                continue; // weaker distant fires go without a light of their own
            }
            lights_[light_count_++] = c;
        }
    }
    stats_.lights = light_count_;
}

void FireEffects::add_lights(FrameParams& frame) const {
    for (std::uint32_t i = 0; i < light_count_ && frame.light_count < kMaxLights; ++i) {
        Light& l = frame.lights[frame.light_count++];
        l.type = Light::Type::Point;
        l.position = lights_[i].position;
        l.color = lights_[i].color;
        l.range = lights_[i].range;
    }
}

void FireEffects::update(const model::FireFrame& fires, const FireView& view, double time, float dt) {
    frame_.clear();
    pending_.clear();
    stats_ = {};
    frame_.time = static_cast<float>(std::fmod(time, 4096.0));
    stats_.fires = static_cast<std::uint32_t>(fires.emitters.size());
    for (const auto& ev : fires.events) {
        bursts_.push_back({ev, time});
    }
    // Bursts end when their longest particles have died.
    std::erase_if(bursts_, [&](const Burst& b) { return time - b.start > 12.0; });
    stats_.bursts = static_cast<std::uint32_t>(bursts_.size());

    // Scorch marks grow under burning fires and stay after they go out.
    for (auto& s : scorches_) {
        s.active = false;
    }
    for (const auto& f : fires.emitters) {
        if (f.inside) {
            continue;
        }
        auto it = std::find_if(scorches_.begin(), scorches_.end(), [&](const Scorch& s) { return s.id == f.id; });
        if (it == scorches_.end()) {
            if (scorches_.size() >= settings_.max_scorches) {
                // Replace the faintest mark.
                it = std::min_element(scorches_.begin(), scorches_.end(),
                                      [](const Scorch& a, const Scorch& b) { return a.amount < b.amount; });
                *it = Scorch{};
            } else {
                it = scorches_.insert(scorches_.end(), Scorch{});
            }
            it->id = f.id;
        }
        it->position = f.position;
        it->radius = std::max(it->radius, std::max(f.radius, 5.0f) * 1.1f);
        it->amount = std::min(1.0f, it->amount + dt * std::clamp(f.intensity, 0.0f, 1.0f) / 40.0f);
        it->active = true;
    }

    update_blankets(fires, dt);

    if (settings_.quality == FireQuality::Off) {
        light_count_ = 0;
        return;
    }
    std::uint32_t group = 0;
    for (const auto& s : scorches_) {
        add_scorch(s, view, group++);
    }
    for (const auto& b : blankets_) {
        // Thins out at the end of its life; the noise of the mark texture breaks it up.
        add_mark(particle_hash(static_cast<std::uint32_t>(b.key ^ (b.key >> 32)) ^ 0xf0a3u), b.position,
                 b.radius * (0.5f + 0.5f * b.amount), b.color, std::min(1.0f, b.amount * 2.0f) * 0.9f, view,
                 group++);
    }
    for (const auto& f : fires.emitters) {
        add_fire(f, view, group++);
    }
    for (const auto& s : fires.streams) {
        add_stream(s, view, group++);
    }
    for (const auto& b : bursts_) {
        add_burst(b, view, time, group++);
    }
    choose_lights(fires, view, time);
    finish(time);
}

void FireEffects::finish(double time) {
    // Budget: coarsen the farthest emitters until the particles fit.
    const std::uint32_t budget = settings_.quality == FireQuality::High ? settings_.budget_high : settings_.budget_low;
    auto blocks_of = [](const Pending& p) {
        const std::uint32_t n = std::max<std::uint32_t>(1, p.full >> p.lod);
        return (n + kParticleBlock - 1) / kParticleBlock;
    };
    std::uint64_t total = 0, wanted = 0;
    for (const auto& p : pending_) {
        total += blocks_of(p);
        wanted += (p.full + kParticleBlock - 1) / kParticleBlock * kParticleBlock;
    }
    stats_.wanted = static_cast<std::uint32_t>(std::min<std::uint64_t>(wanted, 0xffffffffu));
    order_.resize(pending_.size());
    for (std::uint32_t i = 0; i < order_.size(); ++i) {
        order_[i] = i;
    }
    // Far to near; within a group (one fire) in its fixed layer order.
    std::sort(order_.begin(), order_.end(), [&](std::uint32_t a, std::uint32_t b) {
        const Pending &pa = pending_[a], &pb = pending_[b];
        const bool scorch_a = pa.e.misc[0] == static_cast<float>(ParticleKind::Scorch);
        const bool scorch_b = pb.e.misc[0] == static_cast<float>(ParticleKind::Scorch);
        if (scorch_a != scorch_b) {
            return scorch_a; // marks on surfaces first, under every particle
        }
        if (scorch_a && pa.e.color0[0] != pb.e.color0[0]) {
            return pa.e.color0[0] < pb.e.color0[0]; // soot (black) under foam
        }
        if (pa.group != pb.group) {
            if (pa.distance != pb.distance) {
                return pa.distance > pb.distance;
            }
            return pa.group < pb.group;
        }
        return pa.order < pb.order;
    });
    const std::uint64_t budget_blocks = budget / kParticleBlock;
    if (total > budget_blocks) {
        stats_.budget_limited = true;
        // Coarsen from the farthest, a level at a time, sweeping until it fits.
        for (int sweep = 0; sweep < 8 && total > budget_blocks; ++sweep) {
            for (std::uint32_t idx : order_) {
                Pending& p = pending_[idx];
                if (p.full >> p.lod <= 1) {
                    continue;
                }
                const std::uint32_t before = blocks_of(p);
                ++p.lod;
                total -= before - blocks_of(p);
                if (total <= budget_blocks) {
                    break;
                }
            }
        }
        // Still too many: drop the farthest emitters.
        for (std::uint32_t idx : order_) {
            if (total <= budget_blocks) {
                break;
            }
            Pending& p = pending_[idx];
            total -= blocks_of(p);
            p.full = 0;
        }
    }
    for (std::uint32_t idx : order_) {
        Pending& p = pending_[idx];
        if (p.full == 0) {
            continue;
        }
        const std::uint32_t n = std::max<std::uint32_t>(1, p.full >> p.lod);
        p.e.shape[2] = p.lifetime;
        if (p.burst) {
            p.e.timing[1] = p.burst_age;
            p.e.timing[2] = p.spread / static_cast<float>(n);
        } else {
            // Births so far at this level's rate; particle 0 is the newest.
            const double births = time * static_cast<double>(n) / p.lifetime;
            const double newest = std::floor(births);
            p.e.timing[0] = bits(static_cast<std::uint32_t>(static_cast<std::uint64_t>(newest) & 0xffffffffu));
            p.e.timing[1] = static_cast<float>(births - newest);
            p.e.timing[2] = p.lifetime / static_cast<float>(n);
        }
        p.e.extra[3] = static_cast<float>(p.lod);
        p.e.shape[3] = static_cast<float>(n);
        // Coarser levels draw fewer, slightly larger particles to keep the volume.
        const float grow = std::sqrt(static_cast<float>(std::max<std::uint32_t>(1, p.full)) / static_cast<float>(n));
        if (grow > 1 && p.e.misc[0] != static_cast<float>(ParticleKind::Scorch)) {
            const float g = std::min(grow, 2.0f);
            p.e.shape[0] *= g;
            p.e.shape[1] *= g;
        }
        const auto first_block = static_cast<std::uint32_t>(frame_.blocks.size());
        p.e.misc[2] = static_cast<float>(first_block);
        const auto emitter = static_cast<std::uint32_t>(frame_.emitters.size());
        frame_.emitters.push_back(p.e);
        for (std::uint32_t b = 0; b < (n + kParticleBlock - 1) / kParticleBlock; ++b) {
            frame_.blocks.push_back(emitter);
        }
    }
    frame_.particles = static_cast<std::uint32_t>(frame_.blocks.size()) * kParticleBlock;
    stats_.emitters = static_cast<std::uint32_t>(frame_.emitters.size());
    stats_.particles = frame_.particles;
}

} // namespace oe::render
