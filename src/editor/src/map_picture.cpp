#include "oe/editor/map_picture.hpp"

#include "oe/codec/image/dds.hpp"
#include "oe/codec/image/image.hpp"
#include "oe/model/texture.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace oe::editor {
namespace {

using Rgb = std::array<float, 3>;

struct Pixels {
    std::uint32_t width = 0, height = 0;
    std::vector<Rgb> rgb; // 0..255
};

Pixels read(const model::Image& image) {
    Pixels p{image.width, image.height, {}};
    p.rgb.resize(std::size_t{image.width} * image.height);
    for (std::size_t i = 0; i < p.rgb.size(); ++i) {
        const float a = static_cast<float>(image.rgba[i * 4 + 3]) / 255;
        for (std::size_t c = 0; c < 3; ++c) { // on black, as the canvas is
            p.rgb[i][c] = static_cast<float>(image.rgba[i * 4 + c]) * a;
        }
    }
    return p;
}

// Scales to `width` x `height`: each target pixel is the average of the source pixels under it
// (box filter); where the source is smaller, the nearest four, weighted (bilinear).
Pixels scale(const Pixels& in, std::uint32_t width, std::uint32_t height) {
    Pixels out{width, height, std::vector<Rgb>(std::size_t{width} * height)};
    const double sx = static_cast<double>(in.width) / width, sy = static_cast<double>(in.height) / height;
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            Rgb sum{0, 0, 0};
            if (sx >= 1 && sy >= 1) {
                const auto x0 = static_cast<std::uint32_t>(x * sx), y0 = static_cast<std::uint32_t>(y * sy);
                const auto x1 = std::min(in.width, std::max(x0 + 1, static_cast<std::uint32_t>(std::ceil((x + 1) * sx))));
                const auto y1 = std::min(in.height, std::max(y0 + 1, static_cast<std::uint32_t>(std::ceil((y + 1) * sy))));
                for (std::uint32_t v = y0; v < y1; ++v) {
                    for (std::uint32_t u = x0; u < x1; ++u) {
                        for (std::size_t c = 0; c < 3; ++c) {
                            sum[c] += in.rgb[std::size_t{v} * in.width + u][c];
                        }
                    }
                }
                const float n = static_cast<float>((x1 - x0) * (y1 - y0));
                for (float& c : sum) {
                    c /= n;
                }
            } else {
                const double fx = std::clamp((x + 0.5) * sx - 0.5, 0.0, in.width - 1.0);
                const double fy = std::clamp((y + 0.5) * sy - 0.5, 0.0, in.height - 1.0);
                const auto u0 = static_cast<std::uint32_t>(fx), v0 = static_cast<std::uint32_t>(fy);
                const auto u1 = std::min(u0 + 1, in.width - 1), v1 = std::min(v0 + 1, in.height - 1);
                const auto tx = static_cast<float>(fx - u0), ty = static_cast<float>(fy - v0);
                for (std::size_t c = 0; c < 3; ++c) {
                    const float top = in.rgb[std::size_t{v0} * in.width + u0][c] * (1 - tx) + in.rgb[std::size_t{v0} * in.width + u1][c] * tx;
                    const float bottom = in.rgb[std::size_t{v1} * in.width + u0][c] * (1 - tx) + in.rgb[std::size_t{v1} * in.width + u1][c] * tx;
                    sum[c] = top * (1 - ty) + bottom * ty;
                }
            }
            out.rgb[std::size_t{y} * width + x] = sum;
        }
    }
    return out;
}

float clamp255(float v) {
    return std::clamp(v, 0.0f, 255.0f);
}

void touch_up(Pixels& p, const PictureLook& look) {
    const float brightness = look.brightness / 100 * 255;
    const float contrast = 1 + look.contrast / 100;
    const float saturation = 1 + look.saturation / 100;
    for (Rgb& c : p.rgb) {
        const float grey = 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2];
        for (float& v : c) {
            v = grey + (v - grey) * saturation;
            v = (v - 128) * contrast + 128 + brightness;
            v = clamp255(v);
        }
    }
    if (!look.sharpen) {
        return;
    }
    // Unsharp mask, radius one pixel: the pixel plus half of what it has over its neighbours.
    const Pixels source = p;
    for (std::uint32_t y = 0; y < p.height; ++y) {
        for (std::uint32_t x = 0; x < p.width; ++x) {
            Rgb around{0, 0, 0};
            float n = 0;
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    const auto u = static_cast<std::int64_t>(x) + dx, v = static_cast<std::int64_t>(y) + dy;
                    if ((dx || dy) && u >= 0 && v >= 0 && u < p.width && v < p.height) {
                        for (std::size_t c = 0; c < 3; ++c) {
                            around[c] += source.rgb[static_cast<std::size_t>(v) * p.width + static_cast<std::size_t>(u)][c];
                        }
                        n += 1;
                    }
                }
            }
            Rgb& out = p.rgb[std::size_t{y} * p.width + x];
            for (std::size_t c = 0; c < 3; ++c) {
                const float blur = n > 0 ? around[c] / n : source.rgb[std::size_t{y} * p.width + x][c];
                out[c] = clamp255(source.rgb[std::size_t{y} * p.width + x][c] * 1.5f - blur * 0.5f);
            }
        }
    }
}

// One 4 x 4 block as DXT1: the two colours furthest apart along the block's biggest spread, rounded
// to 5-6-5, and for each pixel the nearest of the four colours between them.
void encode_block(const std::array<std::array<std::uint8_t, 3>, 16>& px, std::uint8_t* out) {
    std::array<std::uint8_t, 3> low = px[0], high = px[0];
    for (int c = 0; c < 3; ++c) {
        for (const auto& p : px) {
            low[static_cast<std::size_t>(c)] = std::min(low[static_cast<std::size_t>(c)], p[static_cast<std::size_t>(c)]);
            high[static_cast<std::size_t>(c)] = std::max(high[static_cast<std::size_t>(c)], p[static_cast<std::size_t>(c)]);
        }
    }
    const auto pack = [](const std::array<std::uint8_t, 3>& c) {
        return static_cast<std::uint16_t>(((c[0] >> 3) << 11) | ((c[1] >> 2) << 5) | (c[2] >> 3));
    };
    const auto unpack = [](std::uint16_t v) {
        const int r = (v >> 11) & 31, g = (v >> 5) & 63, b = v & 31;
        return std::array<int, 3>{(r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)};
    };
    std::uint16_t c0 = pack(high), c1 = pack(low);
    if (c0 < c1) {
        std::swap(c0, c1); // c0 > c1: the four-colour mode, no transparency
    }
    std::uint32_t indices = 0;
    if (c0 == c1) { // flat: all pixels the first colour (index 0)
        out[0] = static_cast<std::uint8_t>(c0);
        out[1] = static_cast<std::uint8_t>(c0 >> 8);
        out[2] = static_cast<std::uint8_t>(c1);
        out[3] = static_cast<std::uint8_t>(c1 >> 8);
        out[4] = out[5] = out[6] = out[7] = 0;
        return;
    }
    const auto a = unpack(c0), b = unpack(c1);
    std::array<std::array<int, 3>, 4> palette{};
    for (int c = 0; c < 3; ++c) {
        palette[0][static_cast<std::size_t>(c)] = a[static_cast<std::size_t>(c)];
        palette[1][static_cast<std::size_t>(c)] = b[static_cast<std::size_t>(c)];
        palette[2][static_cast<std::size_t>(c)] = (2 * a[static_cast<std::size_t>(c)] + b[static_cast<std::size_t>(c)]) / 3;
        palette[3][static_cast<std::size_t>(c)] = (a[static_cast<std::size_t>(c)] + 2 * b[static_cast<std::size_t>(c)]) / 3;
    }
    for (std::size_t i = 0; i < 16; ++i) {
        int best = 0, best_distance = 1 << 30;
        for (int k = 0; k < 4; ++k) {
            int d = 0;
            for (std::size_t c = 0; c < 3; ++c) {
                const int diff = px[i][c] - palette[static_cast<std::size_t>(k)][c];
                d += diff * diff;
            }
            if (d < best_distance) {
                best_distance = d;
                best = k;
            }
        }
        indices |= static_cast<std::uint32_t>(best) << (2 * i);
    }
    out[0] = static_cast<std::uint8_t>(c0);
    out[1] = static_cast<std::uint8_t>(c0 >> 8);
    out[2] = static_cast<std::uint8_t>(c1);
    out[3] = static_cast<std::uint8_t>(c1 >> 8);
    for (std::size_t i = 0; i < 4; ++i) {
        out[4 + i] = static_cast<std::uint8_t>(indices >> (8 * i));
    }
}

} // namespace

void picture_fit(std::uint32_t sw, std::uint32_t sh, std::uint32_t& width, std::uint32_t& height) {
    if (sw == 0 || sh == 0) {
        width = height = 1;
        return;
    }
    const double k = std::min(static_cast<double>(kPictureFitWidth) / sw, static_cast<double>(kPictureFitHeight) / sh);
    width = std::clamp<std::uint32_t>(static_cast<std::uint32_t>(std::lround(sw * k)), 1, kPictureFitWidth);
    height = std::clamp<std::uint32_t>(static_cast<std::uint32_t>(std::lround(sh * k)), 1, kPictureFitHeight);
}

model::Image make_picture(const model::Image& source, const PictureLook& look) {
    model::Image out;
    out.width = out.height = kPictureSize;
    out.rgba.assign(std::size_t{kPictureSize} * kPictureSize * 4, 0);
    for (std::size_t i = 3; i < out.rgba.size(); i += 4) {
        out.rgba[i] = 255;
    }
    if (!source.valid() || source.width == 0 || source.height == 0) {
        return out;
    }
    std::uint32_t w = 0, h = 0;
    picture_fit(source.width, source.height, w, h);
    Pixels scaled = scale(read(source), w, h);
    touch_up(scaled, look);
    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            for (std::size_t c = 0; c < 3; ++c) {
                out.rgba[(std::size_t{y} * kPictureSize + x) * 4 + c] =
                    static_cast<std::uint8_t>(std::lround(scaled.rgb[std::size_t{y} * w + x][c]));
            }
        }
    }
    return out;
}

bool is_picture(const model::Image& image) {
    return image.valid() && image.width > 0 && image.height > 0 && image.width <= 16384 &&
           image.height <= 16384;
}

model::Image native_picture(const model::Image& source, const PictureLook& look) {
    if (!is_picture(source)) {
        return {};
    }
    auto pixels = read(source);
    touch_up(pixels, look);
    model::Image out{source.width, source.height, std::vector<std::uint8_t>(source.rgba.size(), 255)};
    for (std::size_t i = 0; i < pixels.rgb.size(); ++i) {
        for (std::size_t c = 0; c < 3; ++c) {
            out.rgba[i * 4 + c] = static_cast<std::uint8_t>(std::lround(pixels.rgb[i][c]));
        }
    }
    return out;
}

Result<Bytes> picture_png(const model::Image& picture) {
    if (!is_picture(picture)) {
        return make_error("invalid map picture (each side must be 1 to 16384 pixels)");
    }
    return codec::image::write_png(picture);
}

Result<Bytes> picture_dds(const model::Image& picture) {
    if (!is_picture(picture)) {
        return make_error("invalid map picture (each side must be 1 to 16384 pixels)");
    }
    model::Texture t;
    t.format = model::PixelFormat::Bc1;
    t.width = picture.width;
    t.height = picture.height;
    const auto columns = (picture.width + 3) / 4, rows = (picture.height + 3) / 4;
    t.mip_levels = 1;
    Bytes& blocks = t.data.edit();
    blocks.assign(std::size_t{columns} * rows * 8, 0);
    for (std::uint32_t by = 0; by < rows; ++by) {
        for (std::uint32_t bx = 0; bx < columns; ++bx) {
            std::array<std::array<std::uint8_t, 3>, 16> block{};
            for (std::uint32_t k = 0; k < 16; ++k) {
                // Complete partial BC1 blocks by extending their last row or column.
                const auto y = std::min(picture.height - 1, by * 4 + k / 4);
                const auto x = std::min(picture.width - 1, bx * 4 + k % 4);
                const std::size_t at = (std::size_t{y} * picture.width + x) * 4;
                block[k] = {picture.rgba[at], picture.rgba[at + 1], picture.rgba[at + 2]};
            }
            encode_block(block, &blocks[(std::size_t{by} * columns + bx) * 8]);
        }
    }
    return codec::image::write_dds_bc(t);
}

} // namespace oe::editor
