#include "oe/render/texture_decode.hpp"
#include "oe/render/texture_streaming.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace oe::render {
namespace {

using Rgba = std::array<std::uint8_t, 4>;

Rgba rgb565(std::uint16_t c) {
    const auto r = static_cast<std::uint8_t>((c >> 11 & 0x1f) * 255 / 31);
    const auto g = static_cast<std::uint8_t>((c >> 5 & 0x3f) * 255 / 63);
    const auto b = static_cast<std::uint8_t>((c & 0x1f) * 255 / 31);
    return {r, g, b, 255};
}

std::uint8_t mix(int a, int b, int wa, int wb, int div) {
    return static_cast<std::uint8_t>((a * wa + b * wb) / div);
}

// Colour part of a BC block (8 bytes) into 16 pixels. `force_four` = BC2/BC3, which
// always use the four-colour mode.
void decode_color(const std::uint8_t* p, bool force_four, Rgba out[16]) {
    const auto c0 = static_cast<std::uint16_t>(p[0] | p[1] << 8);
    const auto c1 = static_cast<std::uint16_t>(p[2] | p[3] << 8);
    Rgba pal[4] = {rgb565(c0), rgb565(c1), {}, {}};
    if (c0 > c1 || force_four) {
        for (int i = 0; i < 3; ++i) {
            pal[2][i] = mix(pal[0][i], pal[1][i], 2, 1, 3);
            pal[3][i] = mix(pal[0][i], pal[1][i], 1, 2, 3);
        }
        pal[2][3] = pal[3][3] = 255;
    } else {
        for (int i = 0; i < 3; ++i) {
            pal[2][i] = mix(pal[0][i], pal[1][i], 1, 1, 2);
        }
        pal[2][3] = 255;
        pal[3] = {0, 0, 0, 0};
    }
    const std::uint32_t bits = p[4] | p[5] << 8 | p[6] << 16 | static_cast<std::uint32_t>(p[7]) << 24;
    for (int i = 0; i < 16; ++i) {
        out[i] = pal[bits >> (2 * i) & 3];
    }
}

unsigned wrap(float value, unsigned size) {
    return std::min(static_cast<unsigned>((value - std::floor(value)) * static_cast<float>(size)), size - 1);
}

Vec3 linear(const std::uint8_t* pixel) {
    // Square approximation to sRGB for the low-resolution lighting grid.
    const auto channel = [](float c) { return c * c / (255 * 255); };
    return {channel(pixel[0]), channel(pixel[1]), channel(pixel[2])};
}

bool has_top_level(const model::Texture& t) {
    return t.width && t.height && t.width <= 65536 && t.height <= 65536 &&
           t.data.size() >= model::texture_level_size(t.format, t.width, t.height);
}

bool sampleable(unsigned w, unsigned h, Vec2 uv) {
    return w && h && w <= 65536 && h <= 65536 && std::isfinite(uv.x) && std::isfinite(uv.y);
}

} // namespace

namespace {

std::optional<Rgba> raw_texel(const model::Image& image, Vec2 uv) {
    if (!sampleable(image.width, image.height, uv) ||
        image.rgba.size() < std::size_t{image.width} * image.height * 4) return {};
    const std::uint8_t* p =
        &image.rgba[(std::size_t{wrap(uv.y, image.height)} * image.width + wrap(uv.x, image.width)) * 4];
    return Rgba{p[0], p[1], p[2], p[3]};
}

// A single BC2 or BC3 alpha value, without decoding the colour block.
std::uint8_t block_alpha(model::PixelFormat format, const std::uint8_t* b, unsigned at) {
    if (format == model::PixelFormat::Bc2) {
        return static_cast<std::uint8_t>((b[at / 2] >> (4 * (at % 2)) & 0xf) * 17);
    }
    const int a0 = b[0], a1 = b[1];
    std::uint64_t bits = 0;
    for (int i = 0; i < 6; ++i) {
        bits |= std::uint64_t{b[2 + i]} << (8 * i);
    }
    const int code = static_cast<int>(bits >> (3 * at) & 7);
    int alpha = code == 0 ? a0 : a1;
    if (code >= 2) {
        if (a0 > a1) {
            alpha = ((8 - code) * a0 + (code - 1) * a1) / 7;
        } else {
            alpha = code == 6 ? 0 : code == 7 ? 255 : ((6 - code) * a0 + (code - 1) * a1) / 5;
        }
    }
    return static_cast<std::uint8_t>(alpha);
}

// One sample of a level no larger than 64 texels a side, decoding only the addressed block.
std::optional<Rgba> raw_texel(const model::Texture& texture, Vec2 uv) {
    using enum model::PixelFormat;
    unsigned w = texture.width, h = texture.height;
    if (!sampleable(w, h, uv)) return {};
    std::size_t offset = 0;
    for (unsigned i = 1; i < texture.mip_levels && (w > 64 || h > 64); ++i) {
        offset += model::texture_level_size(texture.format, w, h);
        w = std::max(w / 2, 1u);
        h = std::max(h / 2, 1u);
    }
    const auto size = model::texture_level_size(texture.format, w, h);
    if (offset > texture.data.size() || size > texture.data.size() - offset) return {};
    const auto x = wrap(uv.x, w), y = wrap(uv.y, h);
    const auto* level = texture.data.data() + offset;
    if (texture.format == Rgba8) {
        const std::uint8_t* p = level + (std::size_t{y} * w + x) * 4;
        return Rgba{p[0], p[1], p[2], p[3]};
    }
    if (texture.format != Bc1 && texture.format != Bc2 && texture.format != Bc3) return {};
    const auto block = std::size_t{y / 4} * ((w + 3) / 4) + x / 4;
    const unsigned at = (y % 4) * 4 + x % 4;
    Rgba pixels[16];
    const bool separate = texture.format != Bc1;
    const std::uint8_t* b = level + block * (separate ? 16 : 8);
    decode_color(separate ? b + 8 : b, separate, pixels);
    Rgba out = pixels[at];
    if (separate) out[3] = block_alpha(texture.format, b, at);
    return out;
}

} // namespace

std::optional<Vec3> ray_texel(const model::Image& image, Vec2 uv) {
    const auto t = raw_texel(image, uv);
    return t ? std::optional<Vec3>(linear(t->data())) : std::nullopt;
}

std::optional<Vec3> ray_texel(const model::Texture& texture, Vec2 uv) {
    const auto t = raw_texel(texture, uv);
    return t ? std::optional<Vec3>(linear(t->data())) : std::nullopt;
}

std::optional<float> ray_texel_alpha(const model::Image& image, Vec2 uv) {
    const auto t = raw_texel(image, uv);
    return t ? std::optional<float>(static_cast<float>((*t)[3]) / 255) : std::nullopt;
}

std::optional<float> ray_texel_alpha(const model::Texture& texture, Vec2 uv) {
    const auto t = raw_texel(texture, uv);
    return t ? std::optional<float>(static_cast<float>((*t)[3]) / 255) : std::nullopt;
}

namespace {

// Visit the top level without allocating a decoded image. Stop at the first rejected pixel.
template <class Visit> bool visit_blocks(const model::Texture& t, Visit visit) {
    const std::size_t block_bytes = t.format == model::PixelFormat::Bc1 ? 8 : 16;
    const std::uint32_t bw = (t.width + 3) / 4;
    const std::uint32_t bh = (t.height + 3) / 4;
    for (std::uint32_t by = 0; by < bh; ++by) {
        for (std::uint32_t bx = 0; bx < bw; ++bx) {
            const std::uint8_t* b = t.data.data() + (std::size_t{by} * bw + bx) * block_bytes;
            Rgba px[16];
            if (t.format == model::PixelFormat::Bc1) {
                decode_color(b, false, px);
            } else {
                decode_color(b + 8, true, px);
                if (t.format == model::PixelFormat::Bc2) {
                    for (int i = 0; i < 16; ++i) {
                        px[i][3] = static_cast<std::uint8_t>((b[i / 2] >> (4 * (i % 2)) & 0xf) * 17);
                    }
                } else { // Bc3
                    const int a0 = b[0], a1 = b[1];
                    int pal[8] = {a0, a1};
                    if (a0 > a1) {
                        for (int i = 1; i < 7; ++i) {
                            pal[i + 1] = ((7 - i) * a0 + i * a1) / 7;
                        }
                    } else {
                        for (int i = 1; i < 5; ++i) {
                            pal[i + 1] = ((5 - i) * a0 + i * a1) / 5;
                        }
                        pal[6] = 0;
                        pal[7] = 255;
                    }
                    std::uint64_t bits = 0;
                    for (int i = 0; i < 6; ++i) {
                        bits |= std::uint64_t{b[2 + i]} << (8 * i);
                    }
                    for (int i = 0; i < 16; ++i) {
                        px[i][3] = static_cast<std::uint8_t>(pal[bits >> (3 * i) & 7]);
                    }
                }
            }
            for (int i = 0; i < 16; ++i) {
                const std::uint32_t x = bx * 4 + static_cast<std::uint32_t>(i % 4);
                const std::uint32_t y = by * 4 + static_cast<std::uint32_t>(i / 4);
                if (x < t.width && y < t.height && !visit(x, y, px[i])) {
                    return false;
                }
            }
        }
    }
    return true;
}

} // namespace

bool has_cutout_artwork(const model::Texture& t) {
    if (!has_top_level(t)) return false;
    bool clear = false, solid = false;
    const auto more = [&](std::uint8_t alpha) {
        clear |= alpha < 16;
        solid |= alpha > 239;
        return !(clear && solid);
    };
    if (t.format == model::PixelFormat::Rgba8) {
        const auto end = model::texture_level_size(t.format, t.width, t.height);
        for (std::size_t i = 3; i < end; i += 4) {
            if (!more(t.data[i])) return true;
        }
        return false;
    }
    if (t.format != model::PixelFormat::Bc1 && t.format != model::PixelFormat::Bc2 &&
        t.format != model::PixelFormat::Bc3) return false;
    return !visit_blocks(t, [&](unsigned, unsigned, const Rgba& p) { return more(p[3]); });
}

bool invisible_placeholder(const model::Texture& t) {
    if (!has_top_level(t)) {
        return false;
    }
    // Small dummy textures sometimes retain colour under zero alpha. On larger pictures
    // (e.g. building facades) an unused zero alpha channel can accompany real artwork.
    const bool small = std::max(t.width, t.height) <= 64;
    if (t.format == model::PixelFormat::Rgba8) {
        const auto size = model::texture_level_size(t.format, t.width, t.height);
        for (std::size_t i = small ? 3 : 0; i < size; i += small ? 4 : 1) {
            if (t.data[i]) return false;
        }
        return true;
    }
    if (t.format != model::PixelFormat::Bc1 && t.format != model::PixelFormat::Bc2 &&
        t.format != model::PixelFormat::Bc3) {
        return false;
    }
    return visit_blocks(t, [small](unsigned, unsigned, const Rgba& p) {
        return small ? p[3] == 0 : p == Rgba{};
    });
}

std::vector<std::uint32_t> translucent_triangles(const RenderMesh& mesh, const Submesh& sm,
                                                 const model::Texture& t, bool explicit_opacity) {
    using enum model::PixelFormat;
    if ((t.format != Rgba8 && t.format != Bc2 && t.format != Bc3) || !has_top_level(t) ||
        sm.first_index > mesh.indices.size() || sm.index_count > mesh.indices.size() - sm.first_index ||
        sm.index_count % 3 != 0 || sm.index_count > UINT32_MAX - sm.first_index) {
        return {};
    }
    // Sample triangle centres with repeat addressing. Ignore near-binary alpha.
    const auto texel = [](double uv, std::uint32_t size) {
        return std::min(static_cast<std::uint32_t>((uv - std::floor(uv)) * size), size - 1);
    };
    const std::size_t count = sm.index_count / 3;
    std::vector<std::uint32_t> glass;
    for (std::size_t i = 0; i < count; ++i) {
        double u = 0, v = 0;
        for (std::size_t j = 0; j < 3; ++j) {
            const auto index = mesh.indices[sm.first_index + 3 * i + j];
            if (index >= mesh.vertices.size()) return {};
            u += mesh.vertices[index].uv.x;
            v += mesh.vertices[index].uv.y;
        }
        if (!std::isfinite(u) || !std::isfinite(v)) return {};
        const auto x = texel(u / 3, t.width), y = texel(v / 3, t.height);
        const auto block = std::size_t{y / 4} * ((t.width + 3) / 4) + x / 4;
        const auto alpha = t.format == Rgba8
                               ? t.data[4 * (std::size_t{y} * t.width + x) + 3]
                               : block_alpha(t.format, t.data.data() + block * 16, (y % 4) * 4 + x % 4);
        if (alpha >= 16 && alpha <= 239) {
            glass.push_back(static_cast<std::uint32_t>(sm.first_index + 3 * i));
        }
    }
    // A cover can share its material with many more lamp and housing triangles.
    // For a minority require at least eight hits and 1/16 of the surface to reject stray edges.
    if (!explicit_opacity && glass.size() <= count / 2 && (glass.size() < 8 || glass.size() * 16 < count))
        return {};
    return glass;
}

model::Image decode_texture(const model::Texture& t) {
    model::Image img;
    const std::size_t need = model::texture_level_size(t.format, t.width, t.height);
    if (t.width == 0 || t.height == 0 || t.data.size() < need) {
        return img;
    }
    img.width = t.width;
    img.height = t.height;
    img.rgba.resize(std::size_t{t.width} * t.height * 4);
    if (t.format == model::PixelFormat::Rgba8) {
        std::memcpy(img.rgba.data(), t.data.data(), img.rgba.size());
        return img;
    }
    if (t.format != model::PixelFormat::Bc1 && t.format != model::PixelFormat::Bc2 &&
        t.format != model::PixelFormat::Bc3) {
        return {};
    }
    visit_blocks(t, [&](unsigned x, unsigned y, const Rgba& pixel) {
        std::memcpy(&img.rgba[(std::size_t{y} * t.width + x) * 4], pixel.data(), 4);
        return true;
    });
    return img;
}

} // namespace oe::render
