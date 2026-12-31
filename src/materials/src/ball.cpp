#include "oe/materials/ball.hpp"

#include "oe/render/math.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace oe::materials {
namespace {

using render::operator*;
using render::operator+;
using render::operator-;

Vec3 mul(Vec3 a, Vec3 b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }
float dot3(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 unit3(Vec3 v) { return v * (1.0f / std::sqrt(std::max(dot3(v, v), 1e-12f))); }
Vec3 mix3(Vec3 a, Vec3 b, float t) { return a * (1 - t) + b * t; }
float linear(float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); }
float srgb(float v) { return v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f; }
float step01(float a, float b, float v) {
    const float t = std::clamp((v - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}

// Level 0 of an RGBA8 texture, bilinear and repeating.
Vec4 sample(const std::optional<model::Texture>& t, float u, float v, Vec4 without) {
    if (!t || t->format != model::PixelFormat::Rgba8 || t->width == 0 || t->height == 0 ||
        t->data.size() < std::size_t{t->width} * t->height * 4) {
        return without;
    }
    u = (u - std::floor(u)) * static_cast<float>(t->width);
    v = (v - std::floor(v)) * static_cast<float>(t->height);
    const auto x0 = static_cast<std::size_t>(u) % t->width, y0 = static_cast<std::size_t>(v) % t->height;
    const std::size_t x1 = (x0 + 1) % t->width, y1 = (y0 + 1) % t->height;
    const float fx = u - std::floor(u), fy = v - std::floor(v);
    const std::uint8_t* d = t->data.data();
    float out[4];
    for (std::size_t c = 0; c < 4; ++c) {
        const auto at = [&](std::size_t x, std::size_t y) { return static_cast<float>(d[(y * t->width + x) * 4 + c]); };
        out[c] = ((at(x0, y0) * (1 - fx) + at(x1, y0) * fx) * (1 - fy) + (at(x0, y1) * (1 - fx) + at(x1, y1) * fx) * fy) /
                 255.0f;
    }
    return {out[0], out[1], out[2], out[3]};
}

// A photographer's room: pale above, dark below, two soft boxes. Blurred by the roughness.
Vec3 room(Vec3 d, float rough) {
    const float up = d.z * 0.5f + 0.5f;
    Vec3 c = mix3({0.10f, 0.10f, 0.11f}, {0.62f, 0.66f, 0.72f}, step01(0.5f - 0.5f * rough - 0.08f, 0.6f + 0.4f * rough, up));
    const auto box = [&](Vec3 at, float size, float power) {
        const float a = dot3(d, at), soft = 0.02f + rough * 0.6f;
        return step01(size - soft, size + soft * 0.4f, a) * power / (1 + 6 * rough);
    };
    const float light = box(unit3({-0.55f, -0.55f, 0.75f}), 0.93f, 7.0f) + box(unit3({0.9f, 0.1f, 0.35f}), 0.95f, 3.0f);
    return c + Vec3{light, light, light};
}

Vec3 highlight(Vec3 n, Vec3 v, Vec3 l, float rough, Vec3 f0) {
    const float nl = std::max(dot3(n, l), 0.0f), nv = std::max(dot3(n, v), 0.001f);
    const Vec3 h = unit3(l + v);
    const float nh = std::max(dot3(n, h), 0.0f), a = rough * rough, a2 = a * a;
    const float d = nh * nh * (a2 - 1) + 1;
    const float vis = nl * std::sqrt(nv * nv * (1 - a2) + a2) + nv * std::sqrt(nl * nl * (1 - a2) + a2);
    const float g = std::min(nl * a2 / std::max(2 * d * d * vis, 1e-5f), 20.0f);
    const float f = std::pow(1 - std::max(dot3(v, h), 0.0f), 5.0f);
    return mix3(f0, {1, 1, 1}, f) * g;
}

} // namespace

model::Image draw_ball(const model::SurfaceMaterial& given, const TextureSet& set, std::uint32_t size, float repeats) {
    size = std::clamp(size, 8u, 2048u);
    const model::SurfaceMaterial m = drawn_values(given);
    const bool emissive = emissive_layout(m);
    model::Image out{size, size, {}};
    out.rgba.assign(std::size_t{size} * size * 4, 0);
    const Vec3 view{0, -1, 0}; // towards the eye
    const Vec3 key = unit3({-0.55f, -0.65f, 0.7f});
    const Vec3 tint{linear(m.color.x), linear(m.color.y), linear(m.color.z)};
    const Vec3 glow = Vec3{linear(m.emission_color.x), linear(m.emission_color.y), linear(m.emission_color.z)} *
                      m.emission_strength;
    const float ior = (m.ior - 1) / (m.ior + 1), f0 = ior * ior;
    const float depth = m.height_cm * 0.01f / std::max(m.size_m[0], 0.02f);
    const float edge = 1.0f / static_cast<float>(size);
    constexpr int kAcross = 2; // samples a side of a pixel
    for (std::uint32_t py = 0; py < size; ++py) {
        for (std::uint32_t px = 0; px < size; ++px) {
            Vec3 sum{};
            float covered = 0;
            for (int s = 0; s < kAcross * kAcross; ++s) {
                const float ox = (static_cast<float>(s % kAcross) + 0.5f) / kAcross;
                const float oy = (static_cast<float>(s / kAcross) + 0.5f) / kAcross;
                const float x = ((static_cast<float>(px) + ox) * edge * 2 - 1) * 1.03f;
                const float z = (1 - (static_cast<float>(py) + oy) * edge * 2) * 1.03f;
                const float r2 = x * x + z * z;
                if (r2 >= 1) continue;
                const Vec3 ball{x, -std::sqrt(1 - r2), z};
                const Vec3 right = unit3({-ball.y, ball.x, 0}); // along +U
                const Vec3 up{ball.y * right.z - ball.z * right.y, ball.z * right.x - ball.x * right.z,
                              ball.x * right.y - ball.y * right.x};
                float u = std::atan2(ball.x, -ball.y) / std::numbers::pi_v<float> * repeats;
                float v = -std::asin(std::clamp(ball.z, -1.0f, 1.0f)) / std::numbers::pi_v<float> * repeats;
                Vec4 data = sample(set.response, u, v, emissive ? Vec4{1, 1, 0, 0.04f} : Vec4{1, 1, 1, 0.5f});
                Vec4 surface = sample(set.surface, u, v, {128.0f / 255, 128.0f / 255, 0.5f, 1});
                if (!m.height.empty() && depth > 0) {
                    const float h = (emissive ? surface.z : data.w) - m.height_level;
                    const float facing = std::max(dot3(ball, view), 0.35f);
                    u += h * depth * dot3(view, right) / facing;
                    v -= h * depth * dot3(view, up) / facing;
                    data = sample(set.response, u, v, data);
                    surface = sample(set.surface, u, v, surface);
                }
                const Vec4 color = sample(set.color, u, v, {1, 1, 1, 1});
                const float nx = (surface.x * 255 - 128) / 127 * m.normal_strength;
                const float ny = (surface.y * 255 - 128) / 127 * m.normal_strength;
                const Vec3 n = unit3(right * nx + up * ny + ball * std::sqrt(std::max(1 - nx * nx - ny * ny, 0.02f)));
                const float map_rough = emissive ? surface.w : data.y;
                float rough = m.roughness.empty() ? m.roughness_value
                                                  : m.roughness_min + (m.roughness_max - m.roughness_min) * map_rough;
                rough = std::clamp(rough, 0.05f, 1.0f);
                const float metal = m.metallic_value * (m.metallic.empty() ? 1.0f : emissive ? data.x : data.z);
                const float shade = 1 - (1 - (emissive ? data.y : data.x)) * m.occlusion_strength;
                const Vec3 base = mul({linear(color.x), linear(color.y), linear(color.z)}, tint);
                const Vec3 spec0 = mix3({f0, f0, f0}, base, metal);
                const float grazing = std::pow(1 - std::max(dot3(n, view), 0.0f), 5.0f);
                const Vec3 fresnel = mix3(spec0, {std::max(1 - rough, spec0.x), std::max(1 - rough, spec0.y),
                                                  std::max(1 - rough, spec0.z)}, grazing);
                const Vec3 mirror = n * (2 * dot3(n, view)) - view;
                const float lambert = std::max(dot3(n, key), 0.0f);
                const Vec3 light = room(n, 1) * 0.8f + Vec3{1.7f, 1.65f, 1.55f} * lambert;
                Vec3 c = mul(base, light) * ((1 - metal) * shade);
                if (m.translucency > 0) c = c + base * (m.translucency * 0.5f * std::max(-dot3(n, key) + 0.4f, 0.0f));
                c = c + mul(room(mirror, rough), fresnel) * shade + highlight(n, view, key, rough, spec0) * 1.7f;
                if (m.coat > 0) {
                    const float f = m.coat * (0.04f + 0.96f * std::pow(1 - std::max(dot3(ball, view), 0.0f), 5.0f));
                    const Vec3 over = ball * (2 * dot3(ball, view)) - view;
                    c = c * (1 - f) + room(over, m.coat_roughness) * f +
                        highlight(ball, view, key, std::max(m.coat_roughness, 0.05f), {0.04f, 0.04f, 0.04f}) * m.coat;
                }
                c = c + glow * (m.emission.empty() ? 1.0f : data.z);
                float alpha = 1;
                if (m.alpha_mode != model::MaterialAlpha::Opaque) {
                    alpha = color.w * m.color.w;
                    if (m.alpha_mode == model::MaterialAlpha::Cutout) alpha = alpha >= m.alpha_cutoff ? 1.0f : 0.0f;
                    else alpha = std::max(alpha, std::min(fresnel.x + grazing, 1.0f));
                }
                sum = sum + c * alpha;
                covered += alpha;
            }
            if (covered <= 0) continue;
            const Vec3 c = sum * (1 / covered);
            std::uint8_t* to = out.rgba.data() + (std::size_t{py} * size + px) * 4;
            const float parts[3] = {c.x, c.y, c.z};
            for (std::size_t i = 0; i < 3; ++i) { // a soft shoulder instead of a hard cut
                const float t = parts[i] < 0.7f ? parts[i] : 0.7f + 0.3f * (1 - std::exp(-(parts[i] - 0.7f) / 0.3f));
                to[i] = static_cast<std::uint8_t>(std::clamp(srgb(std::max(t, 0.0f)), 0.0f, 1.0f) * 255 + 0.5f);
            }
            to[3] = static_cast<std::uint8_t>(covered / (kAcross * kAcross) * 255 + 0.5f);
        }
    }
    return out;
}

} // namespace oe::materials
