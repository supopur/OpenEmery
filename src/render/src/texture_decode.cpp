#include "oe/render/texture_decode.hpp"

#include <algorithm>
#include <array>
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

} // namespace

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
                if (x < t.width && y < t.height) {
                    std::memcpy(&img.rgba[(std::size_t{y} * t.width + x) * 4], px[i].data(), 4);
                }
            }
        }
    }
    return img;
}

} // namespace oe::render
