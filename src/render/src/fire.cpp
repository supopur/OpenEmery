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
constexpr std::uint32_t kMaxLod = 5;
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
    plastic.flame_core = {1.0f, 0.52f, 0.08f};
    plastic.flame_tip = {0.72f, 0.06f, 0.006f};
    plastic.flame_brightness = 2.3f;
    plastic.flame_absorption = 0.24f;
    plastic.flame_height = 2.0f;
    plastic.smoke_color = {0.042f, 0.040f, 0.039f};
    plastic.smoke_opacity = 0.82f;
    plastic.smoke_rise = 1.15f;
    plastic.smoke_size = 1.35f;
    plastic.smoke_start = 0.40f;
    plastic.embers = 0.25f;
    plastic.light_color = {1.0f, 0.38f, 0.09f};

    FireLook& liquid = l[static_cast<int>(FireType::Liquid)];
    liquid.flame_core = {1.0f, 0.76f, 0.18f};
    liquid.flame_tip = {0.88f, 0.11f, 0.01f};
    liquid.flame_brightness = 2.9f;
    liquid.flame_absorption = 0.22f;
    liquid.flame_height = 2.5f;
    liquid.flame_density = 1.25f;
    liquid.flame_spread = 1.0f;
    liquid.flame_speed = 1.2f;
    liquid.smoke_color = {0.036f, 0.034f, 0.033f};
    liquid.smoke_opacity = 0.85f;
    liquid.smoke_rise = 1.4f;
    liquid.smoke_size = 1.55f;
    liquid.smoke_start = 0.42f;
    liquid.embers = 0.1f;
    liquid.light_color = {1.0f, 0.48f, 0.14f};
    liquid.light_power = 1.5f;
    liquid.flicker = 0.38f;
    liquid.flicker_speed = 1.6f;
    liquid.haze = 0.75f;

    FireLook& gas = l[static_cast<int>(FireType::Gas)];
    gas.flame_core = {1.0f, 0.82f, 0.34f};
    gas.flame_tip = {1.0f, 0.36f, 0.04f};
    gas.flame_base = {0.08f, 0.48f, 1.55f};
    gas.flame_brightness = 2.4f;
    gas.flame_absorption = 0.04f;
    gas.flame_height = 2.7f;
    gas.flame_density = 0.9f;
    gas.flame_spread = 0.38f;
    gas.flame_speed = 2.0f;
    gas.smoke_color = {0.6f, 0.6f, 0.6f};
    gas.smoke_opacity = 0.03f;
    gas.embers = 0;
    gas.light_color = {1.0f, 0.64f, 0.32f};
    gas.light_power = 1.2f;
    gas.flicker = 0.2f;
    gas.flicker_speed = 3.0f;
    gas.haze = 0.75f;

    FireLook& electrical = l[static_cast<int>(FireType::Electrical)];
    electrical.flame_core = {1.0f, 0.68f, 0.16f};
    electrical.flame_tip = {0.85f, 0.15f, 0.02f};
    electrical.flame_base = {0.20f, 0.68f, 1.9f};
    electrical.flame_brightness = 2.1f;
    electrical.flame_absorption = 0.14f;
    electrical.flame_height = 1.3f;
    electrical.flame_density = 0.55f;
    electrical.flame_spread = 0.65f;
    electrical.smoke_color = {0.12f, 0.13f, 0.16f};
    electrical.smoke_opacity = 0.62f;
    electrical.smoke_start = 0.42f;
    electrical.embers = 0.25f;
    electrical.sparks = 3.2f;
    electrical.spark_color = {0.55f, 0.85f, 1.0f};
    electrical.light_color = {0.65f, 0.82f, 1.0f};
    electrical.flicker = 0.85f;
    electrical.flicker_speed = 4.0f;
    electrical.haze = 0.35f;

    FireLook& vegetation = l[static_cast<int>(FireType::Vegetation)];
    vegetation.flame_core = {1.0f, 0.74f, 0.16f};
    vegetation.flame_tip = {0.92f, 0.18f, 0.015f};
    vegetation.flame_brightness = 2.4f;
    vegetation.flame_absorption = 0.12f;
    vegetation.flame_height = 2.3f;
    vegetation.flame_density = 0.9f;
    vegetation.flame_spread = 0.9f;
    vegetation.flame_speed = 1.35f;
    vegetation.smoke_color = {0.52f, 0.49f, 0.44f};
    vegetation.smoke_opacity = 0.52f;
    vegetation.smoke_rise = 1.15f;
    vegetation.smoke_size = 1.35f;
    vegetation.smoke_start = 0.50f;
    vegetation.embers = 4.0f;
    vegetation.flicker = 0.55f;
    vegetation.flicker_speed = 1.8f;

    FireLook& metal = l[static_cast<int>(FireType::Metal)];
    metal.flame_core = {0.95f, 0.98f, 1.0f};
    metal.flame_tip = {1.0f, 0.86f, 0.52f};
    metal.flame_brightness = 3.4f;
    metal.flame_absorption = 0.0f;
    metal.flame_height = 1.15f;
    metal.flame_density = 0.65f;
    metal.flame_spread = 0.55f;
    metal.smoke_color = {0.78f, 0.78f, 0.77f};
    metal.smoke_opacity = 0.68f;
    metal.smoke_size = 1.25f;
    metal.smoke_start = 0.42f;
    metal.embers = 0.4f;
    metal.sparks = 3.5f;
    metal.spark_color = {1.0f, 0.96f, 0.85f};
    metal.light_color = {0.95f, 0.97f, 1.0f};
    metal.light_power = 2.4f;
    metal.flicker = 0.5f;
    metal.flicker_speed = 2.2f;
    metal.haze = 0.5f;
    return l;
}

const std::array<FireLook, model::kFireTypeCount> kLooks = make_looks();

std::array<AgentLook, model::kAgentKindCount> make_agent_looks() {
    std::array<AgentLook, model::kAgentKindCount> l{};
    AgentLook& water = l[static_cast<std::size_t>(model::AgentKind::Water)];
    water.opacity = 0.36f;
    water.size0 = 9;
    water.size1 = 50;
    water.scatter = 35;
    water.particles = 256;
    water.spray_scatter = 5.5f;
    water.spray_size = 2.0f;
    water.fire_cloud_opacity = 0.55f;
    water.fire_cloud_size = 280;

    AgentLook& foam = l[static_cast<std::size_t>(model::AgentKind::Foam)];
    foam.color = {0.95f, 0.95f, 0.92f};
    foam.opacity = 0.68f;
    foam.speed = 1100;
    foam.size0 = 12;
    foam.size1 = 68;
    foam.scatter = 45;
    foam.stretch = 0.012f;
    foam.particles = 256;
    foam.cloud_color = {0.95f, 0.95f, 0.93f};
    foam.cloud_opacity = 0.28f;
    foam.cloud_size = 110;
    foam.cloud_rise = 10;
    foam.fire_cloud_opacity = 0.35f;
    foam.fire_cloud_size = 200;
    foam.fire_cloud_rise = 90;
    foam.blanket = 1;

    AgentLook& powder = l[static_cast<std::size_t>(model::AgentKind::Powder)];
    powder.color = {0.95f, 0.95f, 0.97f};
    powder.opacity = 0.52f;
    powder.speed = 750;
    powder.gravity = 0.08f;
    powder.size0 = 22;
    powder.size1 = 160;
    powder.scatter = 110;
    powder.stretch = 0;
    powder.particles = 128;
    powder.spray_scatter = 2;
    powder.spray_size = 1.5f;
    powder.cloud_color = {0.93f, 0.93f, 0.94f};
    powder.cloud_opacity = 0.62f;
    powder.cloud_size = 280;
    powder.cloud_rise = 15;
    powder.cloud_lifetime = 5;
    powder.fire_cloud_opacity = 0.68f;
    powder.fire_cloud_size = 340;
    powder.fire_cloud_rise = 60;
    powder.fire_cloud_lifetime = 5;

    AgentLook& co2 = l[static_cast<std::size_t>(model::AgentKind::CO2)];
    co2.color = {0.97f, 0.98f, 1.0f};
    co2.opacity = 0.48f;
    co2.speed = 850;
    co2.gravity = -0.05f;
    co2.size0 = 14;
    co2.size1 = 130;
    co2.scatter = 85;
    co2.stretch = 0;
    co2.particles = 128;
    co2.spray_scatter = 2;
    co2.spray_size = 1.5f;
    co2.cloud_color = {0.97f, 0.98f, 1.0f};
    co2.cloud_opacity = 0.28f;
    co2.cloud_size = 180;
    co2.cloud_rise = -10;
    co2.cloud_lifetime = 1.5f;
    co2.fire_cloud_opacity = 0.34f;
    co2.fire_cloud_size = 220;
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

float smoke_height(float u, float v, std::uint32_t seed) {
    const float r = std::sqrt(u * u + v * v);
    const float n1 = fbm((u + 1.0f) * 1.8f, (v + 1.0f) * 1.8f, 4, seed, 4);
    const float b1 = 1.0f - std::abs(fbm((u + 1.0f) * 2.6f, (v + 1.0f) * 2.6f, 4, seed + 17u, 4) * 2.0f - 1.0f);
    const float b2 = 1.0f - std::abs(fbm((u + 1.0f) * 5.2f, (v + 1.0f) * 5.2f, 6, seed + 31u, 3) * 2.0f - 1.0f);
    const float lobes = 0.35f * n1 + 0.40f * b1 + 0.25f * b2;
    const float radial = smoothstep(0.96f, 0.14f, r + (n1 - 0.5f) * 0.38f + (0.5f - b1) * 0.16f);
    return radial * (0.28f + 0.78f * lobes);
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
                float grey = 1, alpha = 0, rr = 0.5f, gg = 0.5f, bb = 0.5f;
                bool color_channels = false;
                const auto tex = static_cast<ParticleTexture>(l);
                switch (tex) {
                case ParticleTexture::FlameA:
                case ParticleTexture::FlameB: {
                    // Turbulent sheet of flame: grounded wide base tapering into sharp
                    // licking tongues, R = temperature, G = crisp filament ribs, A = coverage.
                    color_channels = true;
                    const std::uint32_t seed = tex == ParticleTexture::FlameA ? 11u : 23u;
                    const float h = (v + 1.0f) * 0.5f; // 0 bottom .. 1 top
                    const float wx = fbm((u + 1.0f) * 2.4f, (v + 1.0f) * 1.5f, 4, seed, 4) - 0.5f;
                    const float wy = fbm((u + 1.0f) * 2.4f, (v + 1.0f) * 2.0f, 4, seed + 7u, 4) - 0.5f;
                    const float u_w = u + wx * (0.22f + 0.42f * h);
                    const float h_w = std::clamp(h + wy * 0.18f, 0.0f, 1.0f);
                    const float fil = fbm((u_w + 1.0f) * 4.2f, h_w * 2.6f, 6, seed + 19u, 5);
                    const float fil2 = fbm((u_w + 1.0f) * 7.5f, h_w * 4.5f, 8, seed + 41u, 4);
                    const float ridge = 1.0f - std::abs(fil * 2.0f - 1.0f);
                    const float tongue = 0.42f * fil + 0.58f * ridge * ridge;
                    const float width = 0.68f * std::pow(std::max(0.0f, 1.0f - h * 0.85f), 0.55f);
                    const float d = std::abs(u_w) / std::max(width, 0.08f);
                    const float radial = smoothstep(1.0f, 0.12f, d);
                    const float v_env = smoothstep(0.01f, 0.14f, h) * smoothstep(0.99f, 0.55f, h);
                    const float border = smoothstep(1.0f, 0.86f, std::max(std::abs(u), std::abs(v)));
                    const float mask_field = radial * v_env * (0.35f + 0.95f * tongue);
                    alpha = std::clamp(smoothstep(0.22f, 0.58f, mask_field) * border, 0.0f, 1.0f);
                    rr = std::clamp(smoothstep(0.92f, 0.05f, d) * std::pow(std::max(0.0f, 1.0f - h * 0.72f), 0.85f) *
                                        (0.45f + 0.75f * tongue),
                                    0.0f, 1.0f);
                    gg = std::clamp(0.2f + 0.8f * tongue * fil2 * 1.4f, 0.0f, 1.0f);
                    bb = 0.0f;
                    break;
                }
                case ParticleTexture::SmokeA:
                case ParticleTexture::SmokeB: {
                    // Billowing puff: R = ambient cavity (lobes vs crevices), GB = tangent normal XY
                    // from finite differences on the heightfield, A = curly coverage.
                    color_channels = true;
                    const std::uint32_t seed = tex == ParticleTexture::SmokeA ? 37u : 53u;
                    const float h0 = smoke_height(u, v, seed);
                    const float eps = 2.0f * inv;
                    const float dhx = smoke_height(u + eps, v, seed) - smoke_height(u - eps, v, seed);
                    const float dhy = smoke_height(u, v + eps, seed) - smoke_height(u, v - eps, seed);
                    const float border = smoothstep(1.0f, 0.88f, std::max(std::abs(u), std::abs(v)));
                    alpha = std::clamp(smoothstep(0.06f, 0.48f, h0) * border, 0.0f, 1.0f);
                    rr = std::clamp(0.22f + 0.78f * h0, 0.0f, 1.0f);
                    gg = std::clamp(0.5f - dhx * 3.2f, 0.0f, 1.0f);
                    bb = std::clamp(0.5f - dhy * 3.2f, 0.0f, 1.0f);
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
                    color_channels = true;
                    const float e = 0.08f;
                    const float n0 = fbm((u + 1) * 3, (v + 1) * 3, 6, 71u, 3);
                    const float nx = fbm((u + e + 1) * 3, (v + 1) * 3, 6, 71u, 3);
                    const float ny = fbm((u + 1) * 3, (v + e + 1) * 3, 6, 71u, 3);
                    const float fade = smoothstep(1.0f, 0.3f, r);
                    rr = 0.5f + std::clamp((nx - n0) / e * 0.35f, -0.5f, 0.5f) * fade;
                    gg = 0.5f + std::clamp((ny - n0) / e * 0.35f, -0.5f, 0.5f) * fade;
                    bb = 0.5f;
                    alpha = fade;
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
                case ParticleTexture::Pool: {
                    // A puddle of blood: a lobed outline with a crisp edge (it lies thick), a little
                    // darker towards the middle where it is deepest; grey is the shade, alpha the cover.
                    const float a = std::atan2(v, u);
                    const float lobes = 0.10f * std::sin(a * 3 + 0.7f) + 0.07f * std::sin(a * 5 + 2.1f) +
                                        0.05f * std::sin(a * 8 + 4.0f);
                    const float n = fbm((u + 1) * 2.5f, (v + 1) * 2.5f, 5, 131u, 4);
                    const float edge = r / (0.78f + lobes + (n - 0.5f) * 0.25f);
                    alpha = smoothstep(1.0f, 0.93f, edge);
                    grey = 0.72f + 0.28f * smoothstep(0.2f, 1.0f, edge) - 0.08f * n;
                    break;
                }
                case ParticleTexture::Drops: {
                    // A few drops of blood: one larger round drop and smaller ones scattered around it.
                    float cover = 0;
                    for (std::uint32_t d = 0; d < 7; ++d) {
                        const float cx = d == 0 ? 0 : (hash01(d * 7u + 3u) * 2 - 1) * 0.65f;
                        const float cy = d == 0 ? 0 : (hash01(d * 7u + 5u) * 2 - 1) * 0.65f;
                        const float rad = d == 0 ? 0.32f : 0.06f + 0.12f * hash01(d * 7u + 1u);
                        const float dist = std::sqrt((u - cx) * (u - cx) + (v - cy) * (v - cy));
                        cover = std::max(cover, smoothstep(rad, rad * 0.8f, dist));
                    }
                    alpha = cover * smoothstep(1.0f, 0.9f, r);
                    grey = 0.85f;
                    break;
                }
                case ParticleTexture::Hole: {
                    // A bullet hole: a black core, a ring of chipped surface (lighter), cracks out of it.
                    const float a = std::atan2(v, u);
                    const float n = fbm((u + 1) * 4, (v + 1) * 4, 8, 151u, 3);
                    const float core = smoothstep(0.17f, 0.12f, r + (n - 0.5f) * 0.05f);
                    const float chip = smoothstep(0.55f, 0.25f, r + (n - 0.5f) * 0.3f);
                    const float cracks = std::pow(std::abs(std::sin(a * 3.5f + n * 3)), 24.0f) *
                                         smoothstep(0.9f, 0.3f, r);
                    alpha = std::max(core, std::max(chip * 0.45f, cracks * 0.6f));
                    grey = core > 0.5f ? 0.05f : 0.35f + 0.4f * chip;
                    break;
                }
                case ParticleTexture::Crack: {
                    // Cracked glass round a hole: radial cracks and a few rings, white (the light it
                    // scatters), with a small dark hole in the middle.
                    const float a = std::atan2(v, u);
                    const float n = fbm((u + 1) * 3, (v + 1) * 3, 6, 171u, 3);
                    float radial = 0;
                    for (std::uint32_t k = 0; k < 9; ++k) {
                        const float at = hash01(k * 13u + 7u) * 6.2831853f;
                        const float da = std::remainder(a - at - (n - 0.5f) * r * 0.8f, 6.2831853f);
                        radial = std::max(radial, smoothstep(0.035f, 0.0f, std::abs(da) * r) *
                                                      smoothstep(0.75f + 0.25f * hash01(k + 91u), 0.1f, r));
                    }
                    const float rings = smoothstep(0.02f, 0.0f, std::abs(r - 0.28f - (n - 0.5f) * 0.1f)) +
                                        0.6f * smoothstep(0.02f, 0.0f, std::abs(r - 0.52f - (n - 0.5f) * 0.15f));
                    const float hole = smoothstep(0.06f, 0.04f, r);
                    alpha = std::clamp(std::max(radial, rings * 0.8f) + hole, 0.0f, 1.0f) * smoothstep(1.0f, 0.85f, r);
                    grey = hole > 0.5f ? 0.05f : 1.0f;
                    break;
                }
                }
                std::uint8_t* p = &img.rgba[(std::size_t{y} * size + x) * 4];
                if (color_channels) {
                    p[0] = static_cast<std::uint8_t>(std::lround(std::clamp(rr, 0.0f, 1.0f) * 255));
                    p[1] = static_cast<std::uint8_t>(std::lround(std::clamp(gg, 0.0f, 1.0f) * 255));
                    p[2] = static_cast<std::uint8_t>(std::lround(std::clamp(bb, 0.0f, 1.0f) * 255));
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

void ParticleLibrary::add(const std::string& name, model::ParticleLayer layer, std::uint32_t tile) {
    if (tile >= 256 || profiles.size() >= 8192 || layer.limit == 0 || layer.rate <= 0 ||
        layer.lifetime <= 0) return;
    const auto index = static_cast<std::uint32_t>(profiles.size());
    auto& p = profiles.emplace_back();
    float distance = 0;
    for (unsigned i = 0; i < 16; ++i) {
        const float t = static_cast<float>(i) / 15;
        if (i) distance += (layer.speed.sample(t) + layer.speed.sample(static_cast<float>(i - 1) / 15)) / 30;
        const auto& c = layer.color;
        p.color[i] = {c[0].sample(t), c[1].sample(t), c[2].sample(t), c[3].sample(t)};
        p.motion[i] = {layer.size.sample(t), distance,
                       std::lerp(layer.size_variation, layer.end_variation, t),
                       std::lerp(layer.spin, layer.spin_end, t)};
    }
    p.variation = {layer.spin_variation, layer.spin_end_variation, layer.speed_variation,
                   layer.random_angle ? 1.0f : 0.0f};
    // Continuous emitters recycle their oldest particle. Even the coarsest LOD
    // retains one particle, whose age may span a full birth interval at that LOD.
    float age = layer.lifetime + layer.lifetime_variation;
    if (layer.continuous) {
        age = std::min(age, static_cast<float>(std::max(layer.limit, 1u << kMaxLod)) / layer.rate);
    }
    // The heading can rotate the spread and velocity around Z, but gravity stays
    // in world space. Bound its sweep once, not by a sphere in every direction.
    float size = 0, speed = 0;
    for (unsigned i = 0; i < 16; ++i) {
        size = std::max(size, p.motion[i].x + std::abs(p.motion[i].z));
        speed = std::max(speed, std::abs(layer.speed.sample(static_cast<float>(i) / 15)));
    }
    const float travel = (speed + std::abs(layer.speed_variation)) * age;
    const auto xy = [](Vec3 v) { return std::hypot(v.x, v.y); };
    const float horizontal = xy(layer.radius) + travel * (xy(layer.direction) + xy(layer.spread));
    const float vertical = std::abs(layer.radius.z) +
                           travel * (std::abs(layer.direction.z) + std::abs(layer.spread.z));
    const Vec3 drift = layer.gravity * (0.5f * age * age);
    Aabb box{{std::min(0.0f, drift.x) - horizontal, std::min(0.0f, drift.y) - horizontal,
              std::min(0.0f, drift.z) - vertical},
             {std::max(0.0f, drift.x) + horizontal, std::max(0.0f, drift.y) + horizontal,
              std::max(0.0f, drift.z) + vertical}};
    if (layer.collision == 2 && box.min.z + layer.center.z < 0) {
        // particles.vert reflects below-ground displacement at the emitter's height.
        box.max.z = std::max(box.max.z, -0.3f * (box.min.z + layer.center.z) - layer.center.z);
        box.min.z = -layer.center.z;
    }
    // At low detail the billboard can grow to twice its diameter.
    effects[name].push_back({std::move(layer), index, tile, box, std::numbers::sqrt2_v<float> * size});
}

namespace {

bool layer_visible(const Frustum& view, Vec3 origin, const ParticleLibrary::Layer& layer) {
    const Vec3 lo = origin + layer.travel.min, hi = origin + layer.travel.max;
    for (const auto& plane : view.planes) {
        const Vec3 corner{plane.x > 0 ? hi.x : lo.x, plane.y > 0 ? hi.y : lo.y, plane.z > 0 ? hi.z : lo.z};
        if (dot({plane.x, plane.y, plane.z}, corner) + plane.w < -layer.radius) {
            return false;
        }
    }
    return true;
}

} // namespace

bool FireEffects::add_effect(const std::string& name, std::uint32_t seed, Vec3 position, float heading,
                             const FireView& view, std::uint32_t group, float age, Vec3 jet, float flow, Vec2 widths) {
    const auto it = library_->effects.find(name);
    if (it == library_->effects.end() || it->second.empty()) return false;
    const auto& layers = it->second;
    if (age < 0) {
        const auto key = (std::uint64_t{seed} << 32) | layers.front().profile;
        auto& start = starts_.try_emplace(key, Start{now_ - warm_, true}).first->second;
        start.active = true;
        age = static_cast<float>(std::max(0.0, now_ - start.time));
    }
    const float span = length(jet);
    const bool stream = span > 1;
    const Vec3 mid = position + jet * 0.5f;
    // Hose jets follow the nozzle and target rather than the layer's gravity.
    if (stream && !sphere_visible(view.frustum, mid, 1600 + span * 0.5f)) return true;
    const float distance = length(mid - view.eye);
    const float cs = std::cos(heading), sn = std::sin(heading);
    const auto rotate = [&](Vec3 v) { return Vec3{v.x * cs - v.y * sn, v.x * sn + v.y * cs, v.z}; };
    std::uint8_t order = 0;
    for (const auto& layer : layers) {
        const auto& l = layer.spec;
        const float life = stream ? std::clamp(span / 1400.0f, 0.2f, 2.5f) : l.lifetime;
        const float variation = stream ? 0.0f : l.lifetime_variation;
        float elapsed = age - l.delay;
        if (elapsed < 0 || (settings_.quality == FireQuality::Low && (l.detail > 1 || l.haze))) continue;
        const Vec3 origin = position + rotate(l.center);
        if (!stream && !layer_visible(view.frustum, origin, layer)) continue;
        // Distribute the layer over the whole flight. A faster authored birth
        // rate would recycle the last droplet before it reached the target.
        const float rate = stream ? static_cast<float>(l.limit) / life : l.rate;
        const float duration = static_cast<float>(l.limit) / rate;
        if (!l.continuous) {
            if (l.restart >= 0) elapsed = std::fmod(elapsed, duration + l.restart);
            if (elapsed > duration + life + variation) continue;
        }
        const auto count = l.continuous
            ? std::min(l.limit, static_cast<std::uint32_t>(std::ceil((life + variation) * rate)))
            : l.limit;
        const auto hash = particle_hash(seed ^ (layer.profile + 1) * 0x9e3779b9u);
        auto& p = push(ParticleKind::Authored, hash, count, distance, group, order++);
        p.lifetime = life;
        p.burst = !l.continuous;
        p.lod = lod_for(std::max({600.0f, span, length(l.radius)}), distance, view);
        const auto flags = (p.burst ? kFlagBurst : 0u) | (l.additive ? 2u : 0u) | (l.haze ? 4u : 0u) |
                           (l.flip_u ? 8u : 0u) | (l.flip_v ? 16u : 0u) | (l.alignment == 3 ? 32u : 0u) |
                           (stream ? 64u : 0u) | (l.collision == 2 ? 128u : 0u);
        p.e.misc[3] = bits(flags);
        p.e.timing[1] = elapsed;
        p.e.timing[2] = 1.0f / rate;
        p.e.timing[3] = std::clamp(flow, 0.0f, 1.0f);
        set4(p.e.origin, origin, variation);
        set4(p.e.velocity, l.direction, static_cast<float>(l.shape));
        set4(p.e.accel, l.gravity, l.prewarm || stream ? life + variation : elapsed);
        set4(p.e.light, cs, sn, static_cast<float>(layer.profile), static_cast<float>(layer.tile));
        set4(p.e.extra, l.radius, 0);
        set4(p.e.wall, l.spread, l.world ? 1.0f : 0.0f);
        set4(p.e.color0, jet, position.z);
        if (stream) set4(p.e.color1, widths.x, widths.y, 0, 0);
        p.e.shape[0] = 1.0f;
        frame_.haze |= l.haze;
    }
    return true;
}

// --- FireEffects -------------------------------------------------------------

FireEffects::FireEffects(FireSettings settings)
    : settings_(settings), looks_(kLooks), agent_looks_(kAgentLooks) {}

void FireEffects::reset(float warm_seconds) {
    warm_ = warm_seconds;
    starts_.clear();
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
    return std::min(kMaxLod, static_cast<std::uint32_t>(std::log2(factor / std::max(pixels, 1e-3f)) + 0.5f));
}

void FireEffects::add_vent(const model::FireEmitter& f, const FireView& view, std::uint32_t group) {
    const FireLook& look = looks_[static_cast<std::size_t>(f.type) < looks_.size() ? static_cast<std::size_t>(f.type) : 0];
    const Vec3 n = normalize(Vec3{f.vent_normal.x, f.vent_normal.y, 0});
    const float width = std::clamp(f.vent_width, 20.0f, 600.0f);
    const float height = std::clamp(f.vent_height, 20.0f, 400.0f);
    const float intensity = std::clamp(f.intensity, 0.0f, 1.0f);
    const float smoke = std::clamp(f.smoke, 0.0f, 1.0f);
    // Flames come out once the room is well alight; before that it glows and smokes.
    const float s = smoothstep(0.22f, 0.85f, intensity);
    // The plume's scale: the opening's height (Law: flames reach one to two opening heights above
    // the lintel and project about two thirds of it), growing with the fire.
    const float g = std::clamp(height, 40.0f, 300.0f) / 150.0f * (0.6f + 0.6f * s);
    const Vec3 top = f.position + Vec3{0, 0, height * 0.5f};
    const float reach = 260 * g + 3000; // smoke column, for the bounds
    if (!sphere_visible(view.frustum, top + Vec3{0, 0, reach * 0.3f}, reach * 0.6f + width)) {
        return;
    }
    ++stats_.fires_visible;
    const float distance = length(f.position - view.eye);
    const std::uint32_t seed = particle_hash(f.id * 2654435761u + 0x2345671u);
    const Vec3 wind = settings_.wind;
    const std::uint32_t base_lod = lod_for(std::max(height * 3 * g, width), distance, view);
    const float wscale = std::sqrt(std::clamp(width / 80.0f, 0.5f, 4.0f));

    // Smoke pours from the top of the opening, climbs the facade, then leaves it with the wind:
    // grey while the room only smoulders, black once it burns.
    if (smoke > 0.02f && intensity > 0.02f && look.smoke_opacity > 0) {
        const std::uint32_t full = pow2_floor(40 * wscale * (0.6f + 0.8f * intensity));
        Pending& p = push(ParticleKind::Smoke, seed ^ 0x51u, full, distance, group, 0);
        p.lod = base_lod;
        const float drag = 0.45f;
        const float rise = 140 + 160 * intensity;
        set4(p.e.origin, top + n * 12.0f - Vec3{0, 0, height * 0.12f}, 10);
        set4(p.e.velocity, n * (50 + 60 * s) + Vec3{0, 0, rise * 0.5f}, 30);
        set4(p.e.accel, wind * drag + Vec3{0, 0, rise * drag} - n * (25 * drag), drag);
        const float size0 = width * 0.55f + 30, size1 = width * 2.2f + 420 * (0.5f + intensity);
        set4(p.e.shape, size0, size1, 0, 0);
        const Vec3 c = look.smoke_color * (1.7f - 1.25f * s);
        const float opacity = std::min(0.92f, look.smoke_opacity * (0.55f + 0.6f * smoke) * (0.55f + 0.6f * intensity));
        set4(p.e.color0, c * 0.6f, opacity);
        set4(p.e.color1, c * 1.15f, 0);
        set4(p.e.light, look.light_color * (look.flame_brightness * 0.35f * (0.3f + 0.7f * intensity)), 0.3f);
        set4(p.e.wall, n, width * 0.4f);
        p.e.extra[0] = height * 0.1f;
        p.e.extra[1] = 0.25f;
        p.e.misc[3] = bits(kFlagTexB);
        p.lifetime = 7.5f;
        p.e.timing[3] = std::clamp(0.35f + 0.65f * intensity, 0.0f, 1.0f);
    }
    // A soft light in front of the opening: the bed of the flames, and the glow of the room.
    if (settings_.quality == FireQuality::High && intensity > 0.05f) {
        Pending& p = push(ParticleKind::Glow, seed ^ 0x61u, 1, distance, group, 1);
        set4(p.e.origin, top + n * (20 + 30 * g), 0);
        const float size = width * 1.6f + height * (1.0f + 1.5f * s);
        set4(p.e.shape, size, size, 1, 1);
        const Vec3 c = look.light_color * (0.05f * look.flame_brightness * look.light_power * (0.3f * intensity + 0.7f * s));
        set4(p.e.color0, c, 0);
        set4(p.e.color1, c, 0);
        set4(p.e.light, 0, 0, 0, look.flicker);
        p.e.extra[1] = look.flicker_speed;
        p.e.timing[3] = 1;
        p.e.misc[3] = bits(kFlagBurst);
        p.burst = true;
        p.burst_age = 0.5f;
        p.lifetime = 1;
    }
    // Flames: out of the upper part of the opening (the hot layer leaves above the neutral plane),
    // outwards first, then bent up by buoyancy and pulled back against the wall above. Closed-form
    // motion with drag k: the projection peaks at about 0.4 of the opening height times g, the tips
    // reach about 1.6 heights above the lintel at full strength.
    if (s > 0.01f) {
        // Few large overlapping tongues make one flame body; many small ones would look like confetti.
        const std::uint32_t full = pow2_floor(48 * wscale * (0.5f + 0.5f * s) * look.flame_density);
        Pending& p = push(ParticleKind::Flame, seed ^ 0x71u, full, distance, group, 2);
        p.lod = base_lod;
        const float k = 2.5f;
        set4(p.e.origin, f.position + Vec3{0, 0, height * 0.18f} - n * 6.0f, 10);
        set4(p.e.velocity, n * (450 * g) + Vec3{0, 0, 60 * g}, 28 * g);
        set4(p.e.accel, wind * (0.5f * k) + Vec3{0, 0, 1000 * g} - n * (380 * g), k);
        const float size = std::clamp(std::max(width * 1.1f, height * 0.6f), 40.0f, 170.0f) * (0.7f + 0.45f * s);
        set4(p.e.shape, size, size * 0.8f, 0, 0);
        const float b = look.flame_brightness * (0.55f + 0.45f * s);
        set4(p.e.color0, look.flame_core * b, look.flame_absorption);
        set4(p.e.color1, look.flame_tip * b, 0);
        set4(p.e.light, look.flame_base * b, 0.25f);
        set4(p.e.wall, n, width * 0.35f);
        p.e.extra[0] = height * 0.22f;
        p.e.extra[1] = look.flicker_speed;
        p.e.extra[2] = look.flicker;
        p.e.misc[3] = bits(kFlagTexB);
        p.lifetime = 0.85f;
        p.e.timing[3] = 0.3f + 0.7f * s; // intermittent tongues while it grows, steady when developed
    }
    // Embers carried up the facade.
    if (s > 0.3f && look.embers > 0) {
        const std::uint32_t full = pow2_floor(8 * wscale * s * look.embers);
        Pending& p = push(ParticleKind::Ember, seed ^ 0x81u, full, distance, group, 3);
        p.lod = base_lod;
        set4(p.e.origin, top + n * 30.0f, 10);
        set4(p.e.velocity, n * 60.0f + Vec3{0, 0, 240 * g + 80}, 90);
        set4(p.e.accel, wind * 0.9f + Vec3{0, 0, -15}, 0.8f);
        set4(p.e.shape, 6.0f, 2.6f, 0, 0);
        set4(p.e.color0, Vec3{1.0f, 0.45f, 0.08f} * 9, 0);
        set4(p.e.color1, Vec3{0.8f, 0.12f, 0.01f} * 3, 0);
        set4(p.e.light, 0, 0, 0, 1.8f);
        set4(p.e.wall, n, width * 0.4f);
        p.lifetime = 3.0f;
        p.e.timing[3] = 1;
    }
    // Heat haze above the tongues.
    if (settings_.quality == FireQuality::High && look.haze > 0 && s > 0.3f && base_lod < 3) {
        Pending& p = push(ParticleKind::Haze, seed ^ 0xa1u, 4, distance, group, 5);
        p.lod = base_lod;
        set4(p.e.origin, top + n * (40 * g) + Vec3{0, 0, 120 * g}, 10);
        set4(p.e.velocity, Vec3{0, 0, 200 * g}, 30);
        set4(p.e.accel, wind * 0.5f, 0.5f);
        set4(p.e.shape, width, width * 1.8f + 100, 0, 0);
        const float hz = look.haze * s;
        set4(p.e.color0, hz, hz, 0, 0);
        set4(p.e.color1, 0, 0, 0, 0);
        p.lifetime = 1.4f;
        p.e.timing[3] = 1;
        frame_.haze = true;
    }
}

void FireEffects::add_fire(const model::FireEmitter& f, const FireView& view, std::uint32_t group) {
    if (authored_fires()) {
        // Made once: a name over 15 characters would otherwise take a heap string per fire and frame.
        static const std::string kSmoking = "smokingobj01", kTreeLarge = "burningtree01b",
                                 kTreeSmall = "burningtree01a", kOil = "burningoil03",
                                 kObjectLarge = "burningobject03b", kObjectSmall = "burningobject03a";
        const std::string& fallback = f.intensity <= 0 ? kSmoking :
            f.type == FireType::Vegetation ? (f.intensity >= 0.9f ? kTreeLarge : kTreeSmall) :
            f.type == FireType::Liquid ? kOil :
            f.intensity >= 0.9f ? kObjectLarge : kObjectSmall;
        const bool found = add_effect(f.effect.empty() ? fallback : f.effect, f.id, f.position, f.heading,
                                      view, group);
        if (found) {
            if (sphere_visible(view.frustum, f.position, 1300)) ++stats_.fires_visible;
            return;
        }
    }
    if (f.vent_normal.x * f.vent_normal.x + f.vent_normal.y * f.vent_normal.y > 0.25f) {
        add_vent(f, view, group);
        return;
    }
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
        set4(p.e.origin, f.position + Vec3{0, 0, flame_h * look.smoke_start}, radius * 0.65f);
        set4(p.e.velocity, Vec3{0, 0, rise * 0.6f}, rise * 0.22f);
        set4(p.e.accel, wind * drag + Vec3{0, 0, rise * 0.4f * drag}, drag);
        const float size0 = radius * 1.25f * look.smoke_size, size1 = (radius * 3.8f + 160) * look.smoke_size;
        set4(p.e.shape, size0, size1, 0, 0);
        const Vec3 c = look.smoke_color;
        const float opacity = look.smoke_opacity * (0.35f + 0.65f * smoke);
        set4(p.e.color0, c * 0.5f, opacity);
        set4(p.e.color1, c * 1.25f, 0);
        set4(p.e.light, fire_light * (f.inside ? 1.4f : 1.0f), 0.35f);
        p.e.extra[0] = flame_h * 0.3f;
        p.e.extra[1] = 0.35f;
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
        const Vec3 c = look.light_color * (0.045f * look.flame_brightness * look.light_power * intensity *
                                           (f.inside ? 1.5f : 1.0f));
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
        const std::uint32_t full = pow2_floor(32 * scale * look.flame_density);
        Pending& p = push(ParticleKind::Flame, seed ^ 0x71u, full, distance, group, 2);
        p.lod = base_lod;
        const float lifetime = (0.65f + 0.25f * std::sqrt(radius / 50)) / std::max(look.flame_speed, 0.2f);
        const float rise = flame_h / lifetime * 1.35f;
        set4(p.e.origin, f.position, radius * look.flame_spread);
        set4(p.e.velocity, Vec3{0, 0, rise * 0.45f}, rise * 0.14f);
        set4(p.e.accel, wind * 0.45f + Vec3{0, 0, rise * 1.35f}, 0.65f);
        const float size =
            std::max(radius * 1.15f * (0.6f + 0.4f * look.flame_spread), 24.0f) * (0.65f + 0.35f * intensity);
        set4(p.e.shape, size, size * 0.72f, 0, 0);
        const float b = look.flame_brightness * (0.45f + 0.55f * intensity);
        set4(p.e.color0, look.flame_core * b, look.flame_absorption);
        set4(p.e.color1, look.flame_tip * b, 0);
        set4(p.e.light, look.flame_base * b, 0.7f);
        p.e.extra[0] = radius * 0.08f;
        p.e.extra[1] = look.flicker_speed;
        p.e.extra[2] = look.flicker;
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
        set4(p.e.shape, radius * 0.7f, radius * 0.45f, 0, 0);
        const float b = look.flame_brightness * intensity;
        set4(p.e.color0, look.flame_core * b, look.flame_absorption);
        set4(p.e.color1, look.flame_tip * b, 0);
        set4(p.e.light, 0, 0, 0, 0.6f);
        p.e.extra[1] = look.flicker_speed;
        p.e.extra[2] = look.flicker;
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
        const float rise = 130 + flame_h * 0.65f;
        set4(p.e.origin, f.position + Vec3{0, 0, flame_h * 0.3f}, radius * 0.85f);
        set4(p.e.velocity, Vec3{0, 0, rise}, rise * 0.55f);
        set4(p.e.accel, wind * 0.9f + Vec3{0, 0, -15}, 0.8f);
        set4(p.e.shape, 6.5f, 2.8f, 0, 0);
        set4(p.e.color0, Vec3{1.0f, 0.45f, 0.08f} * 9, 0);
        set4(p.e.color1, Vec3{0.8f, 0.12f, 0.01f} * 3, 0);
        set4(p.e.light, 0, 0, 0, 1.8f);
        continuous(p, 3.2f);
        p.e.timing[3] = 1;
    }
    if (look.sparks * intensity > 0.05f) {
        const std::uint32_t full = pow2_floor(16 * scale * look.sparks * intensity);
        Pending& p = push(ParticleKind::Spark, seed ^ 0x91u, full, distance, group, 4);
        p.lod = base_lod;
        set4(p.e.origin, f.position + Vec3{0, 0, flame_h * 0.35f}, radius * 0.35f);
        set4(p.e.velocity, Vec3{0, 0, 170}, 390);
        set4(p.e.accel, Vec3{0, 0, kGravity}, 0.5f);
        set4(p.e.shape, 4.5f, 2.0f, 0, 0);
        set4(p.e.color0, look.spark_color * 16, 0);
        set4(p.e.color1, Vec3{look.spark_color.x * 4.0f, look.spark_color.y * 2.2f, look.spark_color.z}, 0);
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
    if (authored_fires() && (s.extinguisher || s.kind == model::AgentKind::CO2 || s.kind == model::AgentKind::Powder)) {
        const auto d = s.target - s.nozzle;
        if (add_effect("useextinguish", seed, s.nozzle, std::atan2(d.y, d.x), view, group, -1, {}, s.flow)) {
            return;
        }
    }
    const float spray = std::clamp(s.spray, 0.0f, 1.0f);
    const float flow = std::clamp(s.flow, 0.0f, 1.0f);
    // A ballistic arc from the nozzle that lands on the target after `flight` seconds;
    // a spray leaves slower and spreads.
    const float speed = std::max(look.speed * (1.0f - 0.45f * spray), 50.0f);
    const float flight = std::clamp(span / speed, 0.25f, 2.5f);
    const float g = kGravity * look.gravity;
    const Vec3 v0 = (s.target - s.nozzle) * (1.0f / flight) - Vec3{0, 0, 0.5f * g * flight};
    if (authored_fires() && s.kind == model::AgentKind::Water &&
        add_effect("waterjet01", seed, s.nozzle, 0, view, group, -1, s.target - s.nozzle, flow,
                   {s.start_width, s.end_width})) {
        add_effect("watersplashes01", seed ^ 71u, s.target, 0, view, group, -1, {}, flow);
        return;
    }
    Pending& p = push(ParticleKind::Spray, seed, pow2_floor(static_cast<float>(std::max<std::uint32_t>(look.particles, 1))), distance,
                      group, 6);
    p.lod = lod;
    set4(p.e.origin, s.nozzle, 3);
    const float scatter = look.scatter * (1.0f + (look.spray_scatter - 1.0f) * spray);
    set4(p.e.velocity, v0, scatter);
    set4(p.e.accel, Vec3{0, 0, g}, 0);
    const float size1 = look.size1 * (1.0f + (look.spray_size - 1.0f) * spray);
    set4(p.e.shape, s.start_width >= 0 ? s.start_width : look.size0, s.end_width >= 0 ? s.end_width : size1, 0, 0);
    const float opacity = look.opacity * (1.0f - 0.30f * spray);
    set4(p.e.color0, look.color, opacity);
    set4(p.e.color1, look.color, opacity * (s.kind == model::AgentKind::CO2 ? 0.08f : 0.35f));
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
    Pending& c = push(ParticleKind::Smoke, seed ^ 0x5u, on_fire ? 48u : 24u, distance, group, 7);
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
    if (authored_fires() && ev.kind == model::FireEventKind::Explosion &&
        add_effect(ev.type == FireType::Plastic ? "explosioncar01" : "explosionbig01",
                   particle_hash(static_cast<std::uint32_t>(b.start * 1000.0)), ev.position, 0, view, group, age)) {
        return;
    }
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
    case model::FireEventKind::RotorDust: {
        if (library_ && add_effect("helidust01", particle_hash(ev.source), ev.position, 0, view, group, age))
            return;
        // A small, short-lived dust cloud for maps without an authored emitter.
        if (age >= 3) return;
        Pending& dust = burst(ParticleKind::Smoke, 48, 0, 0.8f, 2.2f);
        set4(dust.e.origin, ev.position, 90);
        set4(dust.e.velocity, Vec3{0, 0, 60}, 160);
        set4(dust.e.accel, settings_.wind * 0.25f, 0.6f);
        set4(dust.e.shape, 30, 450, 2.2f, 0);
        set4(dust.e.color0, Vec3{0.51f, 0.47f, 0.41f}, 0.09f);
        set4(dust.e.color1, Vec3{0.67f, 0.63f, 0.57f}, 0);
        return;
    }
    case model::FireEventKind::AirDrop:
        if (authored_fires()) add_effect("watercloud01", seed, ev.position + Vec3{0, 0, 350}, 0, view, group, age);
        return;
    case model::FireEventKind::Explosion: {
        Pending& smoke = burst(ParticleKind::Smoke, 64, 0, 0.08f, 9);
        set4(smoke.e.origin, ev.position + Vec3{0, 0, r * 0.35f}, r * 0.65f);
        set4(smoke.e.velocity, Vec3{0, 0, r * 1.6f}, r * 2.6f);
        set4(smoke.e.accel, settings_.wind * 0.4f + Vec3{0, 0, r * 0.1f}, 0.9f);
        set4(smoke.e.shape, r * 1.8f, r * 4.5f, 9, 0);
        set4(smoke.e.color0, Vec3{0.035f, 0.032f, 0.030f}, 0.95f);
        set4(smoke.e.color1, Vec3{0.18f, 0.17f, 0.16f}, 0);
        set4(smoke.e.light, look.light_color * 2.5f, 0.4f);
        smoke.e.misc[3] = bits(kFlagBurst | kFlagTexB);
        Pending& fire = burst(ParticleKind::Flame, 48, 1, 0.10f, 1.1f);
        set4(fire.e.origin, ev.position + Vec3{0, 0, r * 0.25f}, r * 0.35f);
        set4(fire.e.velocity, Vec3{0, 0, r * 1.6f}, r * 4.0f);
        set4(fire.e.accel, Vec3{0, 0, r * 1.4f}, 2.8f);
        set4(fire.e.shape, r * 1.1f, r * 1.8f, 1.1f, 0);
        set4(fire.e.color0, Vec3{1.0f, 0.82f, 0.28f} * 4.2f, 0.16f);
        set4(fire.e.color1, Vec3{0.85f, 0.12f, 0.015f} * 1.4f, 0);
        set4(fire.e.light, 0, 0, 0, 0.5f);
        fire.e.extra[1] = 1.5f;
        fire.e.extra[2] = 0.4f;
        fire.e.misc[3] = bits(kFlagBurst | kFlagTexB);
        Pending& sparks = burst(ParticleKind::Spark, 64, 2, 0.05f, 1.6f);
        set4(sparks.e.origin, ev.position + Vec3{0, 0, r * 0.3f}, r * 0.2f);
        set4(sparks.e.velocity, Vec3{0, 0, r * 2}, r * 6);
        set4(sparks.e.accel, Vec3{0, 0, kGravity}, 0.4f);
        set4(sparks.e.shape, 6, 3, 1.6f, 0);
        set4(sparks.e.color0, Vec3{1.0f, 0.85f, 0.45f} * 14, 0);
        set4(sparks.e.color1, Vec3{1.0f, 0.3f, 0.05f} * 4, 0);
        sparks.e.extra[2] = 0.05f;
        Pending& debris = burst(ParticleKind::Debris, 32, 3, 0.05f, 2.5f);
        set4(debris.e.origin, ev.position + Vec3{0, 0, r * 0.3f}, r * 0.3f);
        set4(debris.e.velocity, Vec3{0, 0, r * 3}, r * 4);
        set4(debris.e.accel, Vec3{0, 0, kGravity}, 0.1f);
        set4(debris.e.shape, r * 0.08f + 4, r * 0.08f + 4, 2.5f, 0);
        set4(debris.e.color0, Vec3{0.05f, 0.045f, 0.04f}, 1);
        set4(debris.e.color1, Vec3{0.05f, 0.045f, 0.04f}, 1);
        debris.e.extra[1] = 6;
        Pending& flash = burst(ParticleKind::Glow, 1, 4, 0, 0.6f);
        set4(flash.e.origin, ev.position + Vec3{0, 0, r * 0.5f}, 0);
        set4(flash.e.shape, r * 6, r * 8, 0.6f, 0);
        set4(flash.e.color0, Vec3{1.0f, 0.65f, 0.25f} * 1.4f, 0);
        set4(flash.e.color1, Vec3{1.0f, 0.4f, 0.1f} * 0, 0);
        if (settings_.quality == FireQuality::High) {
            Pending& shock = burst(ParticleKind::Haze, 8, 5, 0.05f, 0.5f);
            set4(shock.e.origin, ev.position + Vec3{0, 0, r * 0.5f}, r * 0.2f);
            set4(shock.e.velocity, Vec3{}, r * 5);
            set4(shock.e.shape, r * 1.5f, r * 5.5f, 0.5f, 0);
            set4(shock.e.color0, 1.3f, 1.3f, 0, 0);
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
        set4(embers.e.shape, 6, 2.5f, 4, 0);
        set4(embers.e.color0, Vec3{1.0f, 0.5f, 0.1f} * 10, 0);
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
        Pending& fire = burst(ParticleKind::Flame, 48, 0, 0.4f, 1.4f);
        set4(fire.e.origin, ev.position, r * 0.6f);
        set4(fire.e.velocity, Vec3{0, 0, r * 1.5f}, r * 2.0f);
        set4(fire.e.accel, Vec3{0, 0, r * 2}, 1.5f);
        set4(fire.e.shape, r * 1.0f, r * 0.8f, 1.4f, 0);
        set4(fire.e.color0, look.flame_core * (look.flame_brightness * 1.2f), look.flame_absorption);
        set4(fire.e.color1, look.flame_tip * look.flame_brightness, 0);
        set4(fire.e.light, 0, 0, 0, 0.6f);
        fire.e.extra[1] = 1.5f;
        fire.e.extra[2] = 0.5f;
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
        Pending& fire = burst(ParticleKind::Flame, 48, 0, 0.20f, 1.4f);
        set4(fire.e.origin, ev.position, r * 0.45f);
        set4(fire.e.velocity, Vec3{0, 0, r * 3.8f}, r * 2.0f);
        set4(fire.e.accel, Vec3{0, 0, r * 1.0f}, 1.2f);
        set4(fire.e.shape, r * 0.9f, r * 1.35f, 1.4f, 0);
        set4(fire.e.color0, Vec3{1.0f, 0.75f, 0.20f} * 3.6f, 0.16f);
        set4(fire.e.color1, Vec3{0.85f, 0.14f, 0.02f} * 1.2f, 0);
        set4(fire.e.light, 0, 0, 0, 0.7f);
        fire.e.extra[1] = 1.6f;
        fire.e.extra[2] = 0.5f;
        fire.e.misc[3] = bits(kFlagBurst | kFlagTexB);
        Pending& steam = burst(ParticleKind::Smoke, 32, 1, 0.25f, 4);
        set4(steam.e.origin, ev.position + Vec3{0, 0, r * 0.6f}, r * 0.5f);
        set4(steam.e.velocity, Vec3{0, 0, r * 2.6f}, r * 1.2f);
        set4(steam.e.accel, settings_.wind * 0.5f, 0.8f);
        set4(steam.e.shape, r * 0.7f, r * 3.2f, 4, 0);
        set4(steam.e.color0, Vec3{0.88f, 0.88f, 0.90f}, 0.65f);
        set4(steam.e.color1, look.smoke_color, 0);
        set4(steam.e.light, look.light_color * 2.5f, 0.3f);
        steam.e.misc[3] = bits(kFlagBurst | kFlagTexB);
        Pending& drops = burst(ParticleKind::Ember, 64, 2, 0.08f, 2.2f);
        set4(drops.e.origin, ev.position + Vec3{0, 0, r * 0.5f}, r * 0.4f);
        set4(drops.e.velocity, Vec3{0, 0, r * 3.4f}, r * 3.4f);
        set4(drops.e.accel, Vec3{0, 0, kGravity}, 0.25f);
        set4(drops.e.shape, 18, 8, 2.2f, 0);
        set4(drops.e.color0, Vec3{1.0f, 0.55f, 0.08f} * 14, 0);
        set4(drops.e.color1, Vec3{0.8f, 0.14f, 0.02f} * 4, 0);
        set4(drops.e.light, 0, 0, 0, 0.5f);
        break;
    }
    case model::FireEventKind::Arc: {
        // Water on live equipment: a blue-white flash, a shower of sparks, a puff of
        // acrid smoke.
        Pending& flash = burst(ParticleKind::Glow, 1, 0, 0, 0.35f);
        set4(flash.e.origin, ev.position + Vec3{0, 0, r * 0.3f}, 0);
        set4(flash.e.shape, r * 4.5f, r * 6, 0.35f, 0);
        set4(flash.e.color0, Vec3{0.35f, 0.72f, 1.0f} * 5.2f, 0);
        set4(flash.e.color1, Vec3{0.35f, 0.72f, 1.0f} * 0, 0);
        Pending& sparks = burst(ParticleKind::Spark, 96, 1, 0.20f, 1.0f);
        set4(sparks.e.origin, ev.position + Vec3{0, 0, r * 0.2f}, r * 0.15f);
        set4(sparks.e.velocity, Vec3{0, 0, r * 2.2f}, r * 6.0f);
        set4(sparks.e.accel, Vec3{0, 0, kGravity}, 0.5f);
        set4(sparks.e.shape, 7, 3, 1.0f, 0);
        set4(sparks.e.color0, Vec3{0.45f, 0.82f, 1.0f} * 18, 0);
        set4(sparks.e.color1, Vec3{0.9f, 0.6f, 0.3f} * 3, 0);
        sparks.e.extra[2] = 0.075f;
        Pending& smoke = burst(ParticleKind::Smoke, 24, 2, 0.3f, 4);
        set4(smoke.e.origin, ev.position + Vec3{0, 0, r * 0.2f}, r * 0.3f);
        set4(smoke.e.velocity, Vec3{0, 0, r * 0.9f}, r * 0.6f);
        set4(smoke.e.accel, settings_.wind * 0.5f, 0.6f);
        set4(smoke.e.shape, r * 0.6f, r * 2.4f, 4, 0);
        set4(smoke.e.color0, Vec3{0.10f, 0.11f, 0.13f}, 0.65f);
        set4(smoke.e.color1, Vec3{0.22f, 0.23f, 0.25f}, 0);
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

// A script's smoke, steam, dust, sparks or flames (OEEffect): one continuous emitter of the kinds
// above. No glow, haze, scorch mark or light comes with it.
void FireEffects::add_placed(const model::PlacedEffect& p, const FireView& view, std::uint32_t group) {
    const float radius = std::clamp(p.size, 1.0f, 1000.0f);
    const float amount = std::clamp(p.strength, 0.0f, 1.0f);
    if (amount <= 0 || p.kind == model::PlacedKind::Light) {
        return;
    }
    const bool column = p.kind == model::PlacedKind::Smoke || p.kind == model::PlacedKind::Steam;
    const float height = column ? 40 * radius + 1500 : radius * 6 + 300;
    if (!sphere_visible(view.frustum, p.position + Vec3{0, 0, height * 0.4f}, height * 0.7f + radius * 2)) {
        return;
    }
    const float distance = length(p.position - view.eye);
    const std::uint32_t seed = particle_hash(p.id * 2654435761u + 0x0effec7u);
    const float scale = std::sqrt(radius / 50.0f);
    const Vec3 wind = settings_.wind;
    // The colour a script gave is used as it is; without one, the kind's own two ends.
    const auto from = [&p](Vec3 own) { return p.tinted ? p.color : own; };
    const auto emit = [&](ParticleKind kind, float count, float size, float lifetime) -> Pending& {
        Pending& e = push(kind, seed, pow2_floor(count), distance, group, 0);
        e.lod = lod_for(size, distance, view);
        e.lifetime = lifetime;
        e.e.timing[3] = amount;
        return e;
    };
    switch (p.kind) {
    case model::PlacedKind::Smoke:
    case model::PlacedKind::Steam:
    case model::PlacedKind::Dust: {
        const bool steam = p.kind == model::PlacedKind::Steam, dust = p.kind == model::PlacedKind::Dust;
        const float size0 = radius * (steam ? 1.2f : 1.25f);
        const float size1 = steam ? radius * 3 + 80 : dust ? radius * 2.5f + 60 : radius * 3.8f + 160;
        const float rise = (steam ? 260.0f : dust ? 40.0f : 180.0f) * scale;
        const float drag = steam ? 0.6f : dust ? 1.2f : 0.35f;
        const float opacity = steam ? 0.38f : dust ? 0.5f : 0.58f;
        const Vec3 own = steam ? Vec3{0.85f, 0.87f, 0.90f} : dust ? Vec3{0.42f, 0.36f, 0.28f}
                                                              : Vec3{0.20f, 0.18f, 0.16f};
        Pending& e = emit(ParticleKind::Smoke, 48 * scale, size1, steam || dust ? 3.5f : 9.0f);
        set4(e.e.origin, p.position, radius * 0.65f);
        set4(e.e.velocity, Vec3{0, 0, rise * 0.6f}, dust ? 80 * scale : rise * 0.22f);
        set4(e.e.accel, wind * (dust ? drag * 0.4f : drag) + Vec3{0, 0, dust ? -10.0f : rise * 0.4f * drag}, drag);
        set4(e.e.shape, size0, size1, 0, 0);
        set4(e.e.color0, from(own * 0.5f), opacity);
        set4(e.e.color1, from(own * 1.25f), 0);
        set4(e.e.light, 0, 0, 0, 0.35f);
        e.e.extra[0] = radius * (dust ? 0.2f : 0.6f);
        e.e.extra[1] = 0.35f;
        e.e.misc[3] = bits(kFlagTexB);
        break;
    }
    case model::PlacedKind::Sparks: {
        Pending& e = emit(ParticleKind::Spark, 32 * scale, std::max(radius * 4, 100.0f), 0.9f);
        set4(e.e.origin, p.position, radius * 0.35f);
        set4(e.e.velocity, Vec3{0, 0, 170}, 390);
        set4(e.e.accel, Vec3{0, 0, kGravity}, 0.5f);
        set4(e.e.shape, 4.5f, 2.0f, 0, 0);
        set4(e.e.color0, from({1.0f, 0.85f, 0.5f}) * 16, 0);
        set4(e.e.color1, from({1.0f, 0.35f, 0.08f}) * 4, 0);
        e.e.extra[2] = 0.06f;
        break;
    }
    case model::PlacedKind::Flames: {
        const FireLook& look = default_fire_look(model::FireType::Solid);
        const float lifetime = 0.65f + 0.25f * scale;
        const float rise = radius * look.flame_height / lifetime * 1.35f;
        const float size = std::max(radius * 1.15f * (0.6f + 0.4f * look.flame_spread), 24.0f);
        Pending& e = emit(ParticleKind::Flame, 32 * scale, radius * look.flame_height, lifetime);
        set4(e.e.origin, p.position, radius * look.flame_spread);
        set4(e.e.velocity, Vec3{0, 0, rise * 0.45f}, rise * 0.14f);
        set4(e.e.accel, wind * 0.45f + Vec3{0, 0, rise * 1.35f}, 0.65f);
        set4(e.e.shape, size, size * 0.72f, 0, 0);
        set4(e.e.color0, from(look.flame_core) * look.flame_brightness, look.flame_absorption);
        set4(e.e.color1, from(look.flame_tip) * look.flame_brightness, 0);
        set4(e.e.light, 0, 0, 0, 0.7f);
        e.e.extra[0] = radius * 0.08f;
        e.e.extra[1] = look.flicker_speed;
        e.e.extra[2] = look.flicker;
        e.e.misc[3] = bits(kFlagTexB);
        break;
    }
    case model::PlacedKind::Light:
        break;
    }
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
    for (const auto& p : fires.placed) {
        if (p.kind != model::PlacedKind::Light || p.strength <= 0) {
            continue;
        }
        FireLight l;
        l.placed = true;
        l.range = std::max(p.size, 10.0f);
        l.position = p.position;
        // The script's colour, scaled so that strength 1 lights a surface a quarter of the range away
        // about fully whatever the range.
        l.color = p.color * (p.strength * l.range * l.range / 16);
        const float d = length(l.position - view.focus);
        if (d > l.range + 8000) {
            continue;
        }
        l.score = std::max({l.color.x, l.color.y, l.color.z}) / (1 + (d / l.range) * (d / l.range));
        candidates_.push_back(l);
    }
    std::sort(candidates_.begin(), candidates_.end(),
              [](const FireLight& a, const FireLight& b) { return a.score > b.score; });
    const float merge2 = settings_.light_merge_distance * settings_.light_merge_distance;
    for (const auto& c : candidates_) {
        bool merged = false;
        for (std::uint32_t i = 0; i < light_count_; ++i) {
            const Vec3 d = c.position - lights_[i].position;
            if (!c.placed && !lights_[i].placed && dot(d, d) < merge2) {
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
    frame_.library = library_;
    now_ = time;
    std::erase_if(starts_, [](const auto& pair) { return !pair.second.active; });
    for (auto& pair : starts_) pair.second.active = false;
    stats_ = {};
    frame_.time = static_cast<float>(std::fmod(time, 4096.0));
    stats_.fires = static_cast<std::uint32_t>(fires.emitters.size());
    const auto burst_time = [&](const model::FireEvent& ev) {
        return ev.kind == model::FireEventKind::RotorDust && fires.simulation_time >= 0
                   ? fires.simulation_time : time;
    };
    for (const auto& ev : fires.events) {
        if (ev.kind == model::FireEventKind::RotorDust) {
            std::erase_if(bursts_, [&](const Burst& b) {
                return b.event.kind == ev.kind && b.event.source == ev.source;
            });
        }
        bursts_.push_back({ev, burst_time(ev) - ev.age});
    }
    // Bursts end when their longest particles have died.
    std::erase_if(bursts_, [&](const Burst& b) {
        return burst_time(b.event) - b.start >= model::kBurstLifetime;
    });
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
        const float grown = warm_ > 0 ? warm_ : dt;
        it->amount = std::min(1.0f, it->amount + grown * std::clamp(f.intensity, 0.0f, 1.0f) / 40.0f);
        it->active = true;
    }

    update_blankets(fires, dt);

    std::uint32_t group = 0;
    if (library_) {
        if (fires.simulation_time >= 0) now_ = fires.simulation_time;
        for (const auto& scan : fires.scans)
            add_effect("minescan", particle_hash(scan.source), scan.position, 0, view, group++);
        for (const auto& a : fires.authored)
            if (a.effect) add_effect(*a.effect, particle_hash(a.source), a.position, a.heading, view, group++);
        now_ = time;
    }
    if (settings_.quality == FireQuality::Off) {
        light_count_ = 0;
        for (const auto& b : bursts_) {
            if (b.event.kind == model::FireEventKind::RotorDust) add_burst(b, view, burst_time(b.event), group++);
        }
        finish(time);
        return;
    }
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
        add_burst(b, view, burst_time(b.event), group++);
    }
    for (const auto& p : fires.placed) {
        add_placed(p, view, group++);
    }
    choose_lights(fires, view, time);
    finish(time);
}

void FireEffects::finish(double time) {
    warm_ = 0; // of reset(): only the first update() after it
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
        if (p.e.misc[0] == static_cast<float>(ParticleKind::Authored)) {
            const float spacing = p.e.timing[2] * static_cast<float>(1u << p.lod);
            p.e.timing[2] = spacing;
            if (!p.burst) {
                const double births = static_cast<double>(p.e.timing[1]) / spacing;
                const double newest = std::floor(births);
                p.e.timing[0] = bits(static_cast<std::uint32_t>(static_cast<std::uint64_t>(newest)));
                p.e.timing[1] = static_cast<float>(births - newest);
            }
        } else if (p.burst) {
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
