#include "oe/materials/convert.hpp"

#include "oe/codec/image/block.hpp"
#include "oe/codec/image/dds.hpp"
#include "oe/codec/image/exr.hpp"
#include "oe/codec/image/image.hpp"
#include "oe/codec/native/material.hpp"
#include "oe/core/parallel.hpp"
#include "oe/render/texture_decode.hpp"
#include "oe/render/texture_streaming.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <utility>

namespace oe::materials {
namespace {

using model::MapRef;
using model::SurfaceMaterial;

constexpr std::string_view kVersion = "oe-material-1"; // raise it when the textures change
constexpr std::size_t kMaxFile = std::size_t{1} << 30;

std::uint8_t byte(float v) { return static_cast<std::uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); }
float unit(std::uint8_t v) { return static_cast<float>(v) / 255.0f; }
std::uint8_t normal_byte(float v) {
    return static_cast<std::uint8_t>(std::clamp(v * 127.0f + 128.0f, 1.0f, 255.0f) + 0.5f);
}
float normal_value(std::uint8_t v) { return std::clamp((static_cast<float>(v) - 128.0f) / 127.0f, -1.0f, 1.0f); }

float to_linear(float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); }
float to_srgb(float v) { return v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f; }

// For rows of a picture; a small one is not worth threads.
template <typename Fn> void rows(std::uint32_t count, std::uint32_t width, Fn&& fn) {
    if (std::uint64_t{count} * width < 128 * 128) {
        for (std::size_t y = 0; y < count; ++y) fn(y);
    } else {
        parallel_for(count, fn, 16);
    }
}

Result<codec::image::ImageSize> size_of(ByteView data) {
    if (codec::image::is_exr(data)) return codec::image::exr_size(data);
    if (codec::image::is_dds(data)) {
        const auto dds = codec::image::read_dds(data);
        if (!dds) return dds.error();
        return codec::image::ImageSize{dds->width, dds->height};
    }
    return codec::image::image_size(data);
}

// Bilinear, repeating at the edges as the picture does.
model::Image resample(const model::Image& in, std::uint32_t w, std::uint32_t h) {
    if (in.width == w && in.height == h) return in;
    model::Image out{w, h, {}};
    out.rgba.resize(std::size_t{w} * h * 4);
    rows(h, w, [&](std::size_t y) {
        const float fy = (static_cast<float>(y) + 0.5f) * static_cast<float>(in.height) / static_cast<float>(h) - 0.5f;
        const float y0f = std::floor(fy), ty = fy - y0f;
        const auto wrap = [](float v, std::uint32_t n) {
            const auto i = static_cast<std::int64_t>(v) % static_cast<std::int64_t>(n);
            return static_cast<std::size_t>(i < 0 ? i + n : i);
        };
        const std::size_t y0 = wrap(y0f, in.height), y1 = (y0 + 1) % in.height;
        for (std::size_t x = 0; x < w; ++x) {
            const float fx =
                (static_cast<float>(x) + 0.5f) * static_cast<float>(in.width) / static_cast<float>(w) - 0.5f;
            const float x0f = std::floor(fx), tx = fx - x0f;
            const std::size_t x0 = wrap(x0f, in.width), x1 = (x0 + 1) % in.width;
            for (std::size_t c = 0; c < 4; ++c) {
                const auto at = [&](std::size_t px, std::size_t py) {
                    return static_cast<float>(in.rgba[(py * in.width + px) * 4 + c]);
                };
                const float top = at(x0, y0) * (1 - tx) + at(x1, y0) * tx;
                const float low = at(x0, y1) * (1 - tx) + at(x1, y1) * tx;
                out.rgba[(y * w + x) * 4 + c] = static_cast<std::uint8_t>(top * (1 - ty) + low * ty + 0.5f);
            }
        }
    });
    return out;
}

using Grey = std::vector<std::uint8_t>;

// A material's pictures at one size. An empty vector: it has no such map.
struct Pixels {
    std::uint32_t width = 0, height = 0;
    std::vector<std::uint8_t> color;  // RGBA, sRGB
    std::vector<std::uint8_t> normal; // XY, two bytes a pixel, +Y up
    Grey roughness, metallic, occlusion, height_map, emission;
    std::size_t count() const { return std::size_t{width} * height; }
};

// Pictures whose left and right (or top and bottom) edges do not match: near the edges show the same
// picture shifted by half, which runs through there. One axis after the other, all maps with the same
// weights; the higher of two places wins, so that stones are not cut through softly.
void make_seamless(Pixels& p) {
    for (const bool sideways : {true, false}) {
        const std::uint32_t length = sideways ? p.width : p.height;
        const Pixels from = p;
        rows(p.height, p.width, [&](std::size_t y) {
            for (std::size_t x = 0; x < p.width; ++x) {
                const std::size_t along = sideways ? x : y;
                const float middle = std::abs((static_cast<float>(along) + 0.5f) / static_cast<float>(length) - 0.5f) * 2;
                float w = std::clamp((middle - 0.5f) / 0.45f, 0.0f, 1.0f); // 0 in the middle half, 1 at the edge
                if (w <= 0) continue;
                const std::size_t there = (along + length / 2) % length;
                const std::size_t i = y * p.width + x, k = sideways ? y * p.width + there : there * p.width + x;
                if (w < 1) {
                    const float rise = from.height_map.empty()
                                           ? unit(from.color.empty() ? 128 : from.color[k * 4 + 1]) -
                                                 unit(from.color.empty() ? 128 : from.color[i * 4 + 1])
                                           : unit(from.height_map[k]) - unit(from.height_map[i]);
                    const float t = std::clamp((w + rise * 0.6f * std::min(w, 1 - w) * 2 - 0.5f) / 0.3f + 0.5f, 0.0f, 1.0f);
                    w = t * t * (3 - 2 * t);
                }
                const auto mix = [w](std::uint8_t a, std::uint8_t b) {
                    return static_cast<std::uint8_t>(static_cast<float>(a) * (1 - w) + static_cast<float>(b) * w + 0.5f);
                };
                const auto blend = [&](std::vector<std::uint8_t>& to, const std::vector<std::uint8_t>& of, std::size_t n) {
                    if (of.empty()) return;
                    for (std::size_t c = 0; c < n; ++c) to[i * n + c] = mix(of[i * n + c], of[k * n + c]);
                };
                blend(p.color, from.color, 4);
                blend(p.normal, from.normal, 2);
                blend(p.roughness, from.roughness, 1);
                blend(p.metallic, from.metallic, 1);
                blend(p.occlusion, from.occlusion, 1);
                blend(p.height_map, from.height_map, 1);
                blend(p.emission, from.emission, 1);
            }
        });
    }
}

struct Reading {
    const FileReader& read;
    const MaterialLookup& lookup;
    std::vector<std::string>& warnings;

    void warn(const std::string& text) const {
        if (warnings.size() < 64) warnings.push_back(text);
    }

    // The longest side of the material's pictures, from their headers.
    std::uint32_t source_side(const SurfaceMaterial& m, codec::image::ImageSize& shape) const {
        std::uint32_t side = 0;
        for (const MapRef* map : {&m.base_color, &m.normal, &m.roughness, &m.metallic, &m.height, &m.occlusion,
                                  &m.alpha, &m.emission}) {
            if (map->empty()) continue;
            const auto data = read(map->path);
            if (!data) continue;
            const auto size = size_of(*data);
            if (!size || std::max(size->width, size->height) > kMaxSourceSide) continue;
            if (side == 0) shape = *size; // the base colour's proportions
            side = std::max({side, size->width, size->height});
        }
        return side;
    }

    std::optional<model::Image> picture(const MapRef& map, bool colour, std::uint32_t w, std::uint32_t h) const {
        if (map.empty()) return std::nullopt;
        const auto data = read(map.path);
        if (!data) {
            warn(map.path + ": " + data.error().message);
            return std::nullopt;
        }
        auto image = read_picture(*data, colour, std::max(w, h));
        if (!image) {
            warn(map.path + ": " + image.error().message);
            return std::nullopt;
        }
        return resample(*image, w, h);
    }

    Grey grey(const MapRef& map, std::uint32_t w, std::uint32_t h, bool alpha = false) const {
        const auto image = picture(map, false, w, h);
        if (!image) return {};
        std::size_t c = map.channel == 'g' ? 1 : map.channel == 'b' ? 2 : map.channel == 'a' ? 3 : 0;
        if (alpha && map.channel == 0) { // an opacity picture that is all in its own alpha
            bool flat = true;
            for (std::size_t i = 4; flat && i < image->rgba.size(); i += 4) flat = image->rgba[i] == image->rgba[0];
            if (flat) c = 3;
        }
        Grey out(std::size_t{w} * h);
        for (std::size_t i = 0; i < out.size(); ++i) out[i] = image->rgba[i * 4 + c];
        return out;
    }

    Pixels pixels(const SurfaceMaterial& m, std::uint32_t w, std::uint32_t h) const {
        Pixels out;
        out.width = w;
        out.height = h;
        if (auto image = picture(m.base_color, true, w, h)) {
            out.color = std::move(image->rgba);
            if (m.alpha_mode == model::MaterialAlpha::Opaque) {
                for (std::size_t i = 3; i < out.color.size(); i += 4) out.color[i] = 255;
            }
        }
        if (Grey alpha = grey(m.alpha, w, h, true); !alpha.empty() && m.alpha_mode != model::MaterialAlpha::Opaque) {
            if (out.color.empty()) out.color.assign(alpha.size() * 4, 255);
            for (std::size_t i = 0; i < alpha.size(); ++i) out.color[i * 4 + 3] = alpha[i];
        }
        if (const auto image = picture(m.normal, false, w, h)) {
            out.normal.resize(out.count() * 2);
            for (std::size_t i = 0; i < out.count(); ++i) {
                // Pictures say 0.5 is flat; 127.5 lies between two bytes, so go through the value.
                const float x = unit(image->rgba[i * 4]) * 2 - 1, y = unit(image->rgba[i * 4 + 1]) * 2 - 1;
                out.normal[i * 2] = normal_byte(std::abs(x) < 0.005f ? 0 : x);
                out.normal[i * 2 + 1] = normal_byte(std::abs(y) < 0.005f ? 0 : m.normal_directx ? -y : y);
            }
        }
        out.roughness = grey(m.roughness, w, h);
        if (m.gloss) {
            for (auto& v : out.roughness) v = static_cast<std::uint8_t>(255 - v);
        }
        out.metallic = grey(m.metallic, w, h);
        out.occlusion = grey(m.occlusion, w, h);
        out.height_map = grey(m.height, w, h);
        out.emission = grey(m.emission, w, h);
        if (m.seamless) make_seamless(out);
        return out;
    }
};

// The values of a layer become part of its pictures.
void bake_values(Pixels& p, const SurfaceMaterial& m) {
    const std::size_t n = p.count();
    const bool had_color = !p.color.empty();
    if (!had_color) p.color.assign(n * 4, 255);
    const float tint[3] = {to_linear(m.color.x), to_linear(m.color.y), to_linear(m.color.z)};
    std::array<std::array<std::uint8_t, 256>, 3> table;
    for (std::size_t c = 0; c < 3; ++c) {
        for (std::size_t v = 0; v < 256; ++v) {
            table[c][v] = byte(to_srgb(std::min(to_linear(static_cast<float>(v) / 255.0f) * tint[c], 1.0f)));
        }
    }
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t c = 0; c < 3; ++c) p.color[i * 4 + c] = table[c][p.color[i * 4 + c]];
        p.color[i * 4 + 3] = byte(unit(p.color[i * 4 + 3]) * m.color.w);
    }
    if (p.normal.empty()) {
        p.normal.assign(n * 2, 128);
    } else if (m.normal_strength != 1) {
        for (auto& v : p.normal) v = normal_byte(std::clamp(normal_value(v) * m.normal_strength, -1.0f, 1.0f));
    }
    const auto each = [n](Grey& g, float without, auto&& change) {
        if (g.empty()) {
            g.assign(n, byte(without));
        } else {
            for (auto& v : g) v = byte(change(unit(v)));
        }
    };
    each(p.roughness, m.roughness_value,
         [&](float v) { return m.roughness_min + (m.roughness_max - m.roughness_min) * v; });
    each(p.metallic, m.metallic_value, [&](float v) { return v * m.metallic_value; });
    each(p.occlusion, 1, [&](float v) { return 1 - (1 - v) * m.occlusion_strength; });
    each(p.height_map, 0.5f, [](float v) { return v; });
}

float smooth(float v) {
    v = std::clamp(v, 0.0f, 1.0f);
    return v * v * (3 - 2 * v);
}

void add_layers(Pixels& base, const SurfaceMaterial& m, const Reading& reading) {
    bake_values(base, m);
    for (const auto& layer : m.layers) {
        const auto found = reading.lookup ? reading.lookup(layer.material)
                                          : Result<SurfaceMaterial>(make_error("layers cannot be read here"));
        if (!found) {
            reading.warn(layer.material + ": " + found.error().message);
            continue;
        }
        if (!found->layers.empty()) reading.warn(layer.material + ": its own layers are left out");
        // How often it repeats within one repeat of the base: whole times, or its edge would show.
        const auto times = [&](int axis) {
            const float r = m.size_m[axis] / std::max(found->size_m[axis], 0.01f);
            return static_cast<std::uint32_t>(std::clamp(std::round(r), 1.0f, 16.0f));
        };
        const std::uint32_t rx = times(0), ry = times(1);
        Pixels top = reading.pixels(*found, std::max(base.width / rx, 4u), std::max(base.height / ry, 4u));
        bake_values(top, *found);
        const Grey mask = reading.grey(layer.mask, base.width, base.height);
        rows(base.height, base.width, [&](std::size_t y) {
            for (std::size_t x = 0; x < base.width; ++x) {
                const std::size_t i = y * base.width + x;
                const std::size_t k = (y % top.height) * top.width + x % top.width;
                const float w = layer.amount * (mask.empty() ? 1.0f : unit(mask[i]));
                if (w <= 0) continue;
                // Height blending: what is higher at this spot wins, within a soft band.
                const float below = unit(base.height_map[i]) + (1 - w) * 1.2f, above = unit(top.height_map[k]) + w * 1.2f - 0.1f;
                const float by_height = smooth((above - below) / 0.3f + 0.5f);
                const float t = w >= 1 && mask.empty() && layer.height_blend == 0
                                    ? 1.0f
                                    : w + (by_height - w) * layer.height_blend;
                const auto mix = [t](std::uint8_t& to, std::uint8_t from) {
                    to = static_cast<std::uint8_t>(static_cast<float>(to) * (1 - t) + static_cast<float>(from) * t + 0.5f);
                };
                for (std::size_t c = 0; c < 4; ++c) mix(base.color[i * 4 + c], top.color[k * 4 + c]);
                for (std::size_t c = 0; c < 2; ++c) mix(base.normal[i * 2 + c], top.normal[k * 2 + c]);
                mix(base.roughness[i], top.roughness[k]);
                mix(base.metallic[i], top.metallic[k]);
                mix(base.occlusion[i], top.occlusion[k]);
                mix(base.height_map[i], top.height_map[k]);
            }
        });
    }
}

struct DataChains {
    model::Texture surface, response;
};

// Mips of the data maps. Values are averaged as they are, normals as vectors: where a mip averages
// different directions away, the roughness grows by what was lost (Toksvig), or far surfaces would shine.
DataChains data_chains(const Pixels& p, bool emissive) {
    const auto levels = static_cast<std::uint32_t>(std::bit_width(std::max(p.width, p.height)));
    std::size_t total = 0;
    for (std::uint32_t l = 0; l < levels; ++l) {
        total += std::size_t{std::max(1u, p.width >> l)} * std::max(1u, p.height >> l) * 4;
    }
    DataChains out{{model::PixelFormat::Rgba8, p.width, p.height, {}, levels},
                   {model::PixelFormat::Rgba8, p.width, p.height, {}, levels}};
    std::uint8_t* surface = (out.surface.data.edit().resize(total), out.surface.data.edit().data());
    std::uint8_t* response = (out.response.data.edit().resize(total), out.response.data.edit().data());

    struct Texel {
        float n[3], rough2, metallic, occlusion, height, emission;
    };
    const auto from_pixels = [&](std::size_t i) {
        Texel t{};
        t.n[0] = p.normal.empty() ? 0 : normal_value(p.normal[i * 2]);
        t.n[1] = p.normal.empty() ? 0 : normal_value(p.normal[i * 2 + 1]);
        t.n[2] = std::sqrt(std::max(0.0f, 1 - t.n[0] * t.n[0] - t.n[1] * t.n[1]));
        // Without a map the value 1 is what the renderer's slider multiplies.
        const float r = p.roughness.empty() ? 1.0f : unit(p.roughness[i]);
        t.rough2 = r * r;
        t.metallic = p.metallic.empty() ? 1.0f : unit(p.metallic[i]);
        t.occlusion = p.occlusion.empty() ? 1.0f : unit(p.occlusion[i]);
        t.height = p.height_map.empty() ? 0.5f : unit(p.height_map[i]);
        t.emission = p.emission.empty() ? 0.0f : unit(p.emission[i]);
        return t;
    };
    const auto put = [&](std::uint8_t* s, std::uint8_t* r, const Texel& t) {
        const float len = std::sqrt(t.n[0] * t.n[0] + t.n[1] * t.n[1] + t.n[2] * t.n[2]);
        const float inv = len > 1e-4f ? 1 / len : 0;
        const float lost = std::clamp((1 - std::min(len, 1.0f)) / std::max(len, 0.2f), 0.0f, 1.0f);
        const float rough = std::sqrt(std::min(t.rough2 + lost, 1.0f));
        s[0] = normal_byte(t.n[0] * inv);
        s[1] = normal_byte(t.n[1] * inv);
        if (emissive) {
            s[2] = byte(t.height);
            s[3] = byte(rough);
            r[0] = byte(t.metallic);
            r[1] = byte(t.occlusion);
            r[2] = byte(t.emission);
            r[3] = byte(0.04f);
        } else {
            s[2] = 0;
            s[3] = 255;
            r[0] = byte(t.occlusion);
            r[1] = byte(rough);
            r[2] = byte(t.metallic);
            r[3] = byte(t.height);
        }
    };
    rows(p.height, p.width, [&](std::size_t y) {
        for (std::size_t i = y * p.width; i < (y + 1) * p.width; ++i) {
            const Texel t = from_pixels(i);
            put(surface + i * 4, response + i * 4, t);
        }
    });
    std::vector<Texel> above, here;
    std::uint32_t w = p.width, h = p.height;
    for (std::uint32_t l = 1; l < levels; ++l) {
        surface += std::size_t{w} * h * 4;
        response += std::size_t{w} * h * 4;
        const std::uint32_t nw = std::max(1u, w / 2), nh = std::max(1u, h / 2);
        here.resize(std::size_t{nw} * nh);
        const std::size_t right = w > 1 ? 1 : 0, below = h > 1 ? w : 0;
        rows(nh, nw, [&](std::size_t y) {
            for (std::size_t x = 0; x < nw; ++x) {
                const std::size_t i = std::min<std::size_t>(y * 2, h - 1) * w + std::min<std::size_t>(x * 2, w - 1);
                Texel sum{};
                for (const std::size_t k : {i, i + right, i + below, i + below + right}) {
                    const Texel t = l == 1 ? from_pixels(k) : above[k];
                    for (std::size_t c = 0; c < 3; ++c) sum.n[c] += t.n[c] * 0.25f;
                    sum.rough2 += t.rough2 * 0.25f;
                    sum.metallic += t.metallic * 0.25f;
                    sum.occlusion += t.occlusion * 0.25f;
                    sum.height += t.height * 0.25f;
                    sum.emission += t.emission * 0.25f;
                }
                here[y * nw + x] = sum;
                put(surface + (y * nw + x) * 4, response + (y * nw + x) * 4, sum);
            }
        });
        std::swap(above, here);
        w = nw;
        h = nh;
    }
    return out;
}

class Hash {
  public:
    void add(ByteView data) {
        add_number(data.size());
        std::size_t at = 0;
        for (; at + 8 <= data.size(); at += 8) {
            std::uint64_t v = 0;
            std::memcpy(&v, data.data() + at, 8);
            step(v);
        }
        std::uint64_t rest = 0;
        for (; at < data.size(); ++at) rest = rest << 8 | data[at];
        step(rest);
    }
    void add(std::string_view text) { add(ByteView(reinterpret_cast<const std::uint8_t*>(text.data()), text.size())); }
    void add_number(std::uint64_t v) { step(v); }
    std::string text() const {
        std::string out;
        for (const std::uint64_t v : {a_ ^ (b_ >> 29), b_ ^ (a_ >> 31)}) {
            for (int shift = 60; shift >= 0; shift -= 4) out += "0123456789abcdef"[(v >> shift) & 15];
        }
        return out;
    }

  private:
    void step(std::uint64_t v) {
        a_ = std::rotl((a_ ^ v) * 0x9e3779b97f4a7c15ull, 29);
        b_ = std::rotl(b_ + v, 31) * 0xc2b2ae3d27d4eb4full ^ a_;
    }
    std::uint64_t a_ = 0x243f6a8885a308d3ull, b_ = 0x13198a2e03707344ull;
};

std::uint32_t wanted_side(const SurfaceMaterial& m, float world_size_m) {
    if (m.resolution != 0) return std::clamp(m.resolution, 4u, kMaxSide);
    const float metres = world_size_m > 0 ? world_size_m : std::max(m.size_m[0], m.size_m[1]);
    const float pixels = std::clamp(metres * static_cast<float>(kPixelsPerMetre), 1.0f, 65536.0f);
    return std::clamp(std::bit_ceil(static_cast<std::uint32_t>(pixels)), kMinSide, kUsualSide);
}

bool hash_material(Hash& hash, const SurfaceMaterial& m, const FileReader& read, const MaterialLookup& lookup,
                   bool values, int depth) {
    for (const MapRef* map : {&m.base_color, &m.normal, &m.roughness, &m.metallic, &m.height, &m.occlusion, &m.alpha,
                              &m.emission}) {
        hash.add_number(static_cast<std::uint64_t>(map->channel) << 1 | (map->empty() ? 0u : 1u));
        if (map->empty()) continue;
        const auto data = read(map->path);
        if (!data) return false;
        hash.add(ByteView(*data));
    }
    hash.add_number((m.normal_directx ? 1u : 0u) | (m.gloss ? 2u : 0u) | (m.seamless ? 8u : 0u) |
                    (m.alpha_mode == model::MaterialAlpha::Opaque ? 4u : 0u));
    if (values || !m.layers.empty()) { // they are in the pictures
        SurfaceMaterial plain = m;
        plain.layers.clear();
        hash.add(codec::native::write_material(plain, {}));
    }
    for (const auto& layer : m.layers) {
        hash.add_number(std::bit_cast<std::uint32_t>(layer.amount));
        hash.add_number(std::bit_cast<std::uint32_t>(layer.height_blend));
        hash.add_number(static_cast<std::uint64_t>(layer.mask.channel));
        if (!layer.mask.empty()) {
            const auto mask = read(layer.mask.path);
            if (!mask) return false;
            hash.add(ByteView(*mask));
        }
        if (depth > 0) break;
        const auto found = lookup ? lookup(layer.material) : Result<SurfaceMaterial>(make_error("no lookup"));
        if (!found || !hash_material(hash, *found, read, lookup, true, depth + 1)) return false;
    }
    return true;
}

} // namespace

std::uint64_t TextureSet::bytes() const {
    std::uint64_t n = 0;
    for (const auto* t : {&color, &surface, &response}) {
        if (*t) n += (*t)->data.size();
    }
    return n;
}

std::uint32_t target_side(const SurfaceMaterial& material, std::uint32_t source_side, float world_size_m) {
    return std::min(wanted_side(material, world_size_m), source_side);
}

bool emissive_layout(const SurfaceMaterial& material) { return !material.emission.empty(); }

SurfaceMaterial drawn_values(const SurfaceMaterial& material) {
    SurfaceMaterial out = material;
    if (!material.layers.empty()) {
        out.color = {1, 1, 1, 1};
        out.roughness_min = 0;
        out.roughness_max = out.metallic_value = out.occlusion_strength = out.normal_strength = 1;
        // Say that there are maps, whatever the base had of its own.
        const MapRef made{"(layers)", 0};
        out.base_color = out.normal = out.roughness = out.metallic = out.occlusion = out.height = made;
    }
    return out;
}

Result<model::Image> read_picture(ByteView data, bool colour, std::uint32_t max_side) {
    max_side = std::max(max_side, 1u);
    if (data.size() > kMaxFile) return make_error("larger than 1 GiB");
    if (codec::image::is_exr(data)) return codec::image::read_exr(data, colour, max_side);
    if (codec::image::is_dds(data)) {
        auto dds = codec::image::read_dds(data);
        if (!dds) return dds.error();
        if (std::max(dds->width, dds->height) > kMaxSourceSide) return make_error("larger than 16384 on a side");
        const auto all = std::make_shared<const model::Texture>(std::move(*dds));
        std::uint32_t level = 0;
        while (level + 1 < all->mip_levels && (std::max(all->width, all->height) >> level) > max_side) ++level;
        level = render::usable_texture_level(*all, level);
        model::Image image = render::decode_texture(level == 0 ? *all : render::texture_from_level(all, level));
        if (!image.valid() || image.width == 0) return make_error("cannot decode the DDS picture");
        return codec::image::shrink(std::move(image), max_side, max_side);
    }
    const auto size = codec::image::image_size(data);
    if (!size) return size.error();
    if (size->width > kMaxSourceSide || size->height > kMaxSourceSide) return make_error("larger than 16384 on a side");
    auto image = codec::image::read_image(data);
    if (!image) return image;
    return codec::image::shrink(std::move(*image), max_side, max_side);
}

Result<TextureSet> convert(const SurfaceMaterial& m, const FileReader& read, const MaterialLookup& lookup,
                           std::uint32_t max_side, float world_size_m, bool compress) {
    static std::mutex one_at_a_time;
    static std::mutex small_ones; // previews need not wait for a 16K picture
    const std::scoped_lock lock(max_side <= 512 ? small_ones : one_at_a_time);
    TextureSet out;
    const Reading reading{read, lookup, out.warnings};
    codec::image::ImageSize shape{};
    out.source_side = reading.source_side(m, shape);
    for (const auto& layer : m.layers) { // a base of values alone takes the size of what lies on it
        if (out.source_side != 0 || !lookup) break;
        if (const auto found = lookup(layer.material)) out.source_side = reading.source_side(*found, shape);
    }
    if (out.source_side == 0) {
        // Values only, or nothing that can be read: warn about the latter.
        (void)reading.pixels(m, 4, 4);
        return out;
    }
    std::uint32_t side = std::min(target_side(m, out.source_side, world_size_m), std::max(max_side, 4u));
    side = std::max(side / 4 * 4, 4u);
    const float longest = static_cast<float>(std::max(shape.width, shape.height));
    const auto fit = [&](std::uint32_t v) {
        const float s = static_cast<float>(v) / longest * static_cast<float>(side);
        return std::max(static_cast<std::uint32_t>(s / 4.0f + 0.5f) * 4, 4u); // whole blocks
    };
    Pixels p = reading.pixels(m, fit(shape.width), fit(shape.height));
    if (!m.layers.empty()) add_layers(p, m, reading);

    const auto pack = [&](model::Texture&& t, model::PixelFormat format, bool colour,
                          std::optional<model::Texture>& to) -> Result<void> {
        if (!compress) {
            to = std::move(t);
            return {};
        }
        auto blocks = codec::image::encode_blocks(t, format, colour);
        if (!blocks) return blocks.error();
        to = std::move(*blocks);
        return {};
    };
    if (!p.color.empty()) {
        model::Texture chain = render::with_mips(model::Image{p.width, p.height, std::move(p.color)});
        p.color.clear();
        if (auto r = pack(std::move(chain), model::PixelFormat::Bc7, true, out.color); !r) return r.error();
    }
    const bool emissive = emissive_layout(m);
    const bool any_data = !p.roughness.empty() || !p.metallic.empty() || !p.occlusion.empty() || !p.height_map.empty();
    if (emissive || any_data || !p.normal.empty()) {
        DataChains data = data_chains(p, emissive);
        if (emissive || !p.normal.empty()) {
            if (auto r = pack(std::move(data.surface), emissive ? model::PixelFormat::Bc7 : model::PixelFormat::Bc5,
                              false, out.surface);
                !r) {
                return r.error();
            }
        }
        // With a normal map alone too: its mips tell how much rougher the surface looks from afar.
        if (auto r = pack(std::move(data.response), model::PixelFormat::Bc7, false, out.response); !r) return r.error();
    }
    return out;
}

std::string fingerprint(const SurfaceMaterial& material, const FileReader& read, const MaterialLookup& lookup,
                        float world_size_m) {
    Hash hash;
    hash.add(kVersion);
    hash.add_number(wanted_side(material, world_size_m));
    if (!hash_material(hash, material, read, lookup, false, 0)) return {};
    return hash.text();
}

std::string baked_file(const std::string& material, Part part) {
    std::string stem = material;
    if (codec::native::is_material_path(stem)) stem.resize(stem.size() - codec::native::kMaterialSuffix.size());
    static constexpr const char* kNames[] = {"color", "surface", "response"};
    return stem + ".oemat.baked/" + kNames[static_cast<std::size_t>(part)] + ".dds";
}

} // namespace oe::materials
