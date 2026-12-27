#include "oe/codec/image/bc1.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

// stb is third-party code: compile it here only, without our warning flags.
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#elif defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#define STB_DXT_IMPLEMENTATION
#define STB_DXT_STATIC
#include <stb_dxt.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif

namespace oe::codec::image {
namespace {

constexpr std::uint32_t kMaxSide = 16384;
constexpr std::size_t kEncodeSteps = 16384; // entries of the linear -> sRGB table

// 8-bit sRGB -> linear light, 0 to 1.
const std::array<float, 256>& to_linear_table() {
    static const std::array<float, 256> table = [] {
        std::array<float, 256> t{};
        for (std::size_t i = 0; i < 256; ++i) {
            const double c = static_cast<double>(i) / 255.0;
            t[i] = static_cast<float>(c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4));
        }
        return t;
    }();
    return table;
}

// Linear light 0 to 1 -> 8-bit sRGB through a table fine enough for the dark end (a step of 6e-5
// is far below one sRGB code anywhere).
const std::array<std::uint8_t, kEncodeSteps + 1>& to_srgb_table() {
    static const std::array<std::uint8_t, kEncodeSteps + 1> table = [] {
        std::array<std::uint8_t, kEncodeSteps + 1> t{};
        for (std::size_t i = 0; i <= kEncodeSteps; ++i) {
            const double v = static_cast<double>(i) / static_cast<double>(kEncodeSteps);
            const double c = v <= 0.0031308 ? v * 12.92 : 1.055 * std::pow(v, 1.0 / 2.4) - 0.055;
            t[i] = static_cast<std::uint8_t>(std::lround(std::clamp(c, 0.0, 1.0) * 255.0));
        }
        return t;
    }();
    return table;
}

std::uint8_t srgb_of(float linear) {
    const float v = std::clamp(linear, 0.0f, 1.0f) * static_cast<float>(kEncodeSteps) + 0.5f;
    return to_srgb_table()[static_cast<std::size_t>(v)];
}

// One level of RGBA8 as blocks, row of blocks after row of blocks: BC1 (8 bytes a block, alpha
// ignored) or, with `alpha`, BC3 (16 bytes: the alpha block, then the colours).
void encode_level(const std::uint8_t* rgba, std::uint32_t width, std::uint32_t height, bool high_quality,
                  std::uint8_t* out, bool alpha = false) {
    const std::uint32_t blocks_x = (width + 3) / 4, blocks_y = (height + 3) / 4;
    const int mode = high_quality ? STB_DXT_HIGHQUAL : STB_DXT_NORMAL;
    std::uint8_t block[64];
    for (std::uint32_t by = 0; by < blocks_y; ++by) {
        for (std::uint32_t bx = 0; bx < blocks_x; ++bx) {
            for (std::uint32_t y = 0; y < 4; ++y) {
                const std::uint32_t sy = std::min(by * 4 + y, height - 1);
                for (std::uint32_t x = 0; x < 4; ++x) {
                    const std::uint32_t sx = std::min(bx * 4 + x, width - 1);
                    std::uint8_t* d = block + (y * 4 + x) * 4;
                    std::memcpy(d, rgba + (std::size_t{sy} * width + sx) * 4, 4);
                    if (!alpha) {
                        d[3] = 255; // stb_dxt wants a constant alpha, and we store none
                    }
                }
            }
            stb_compress_dxt_block(out, block, alpha ? 1 : 0, mode);
            out += alpha ? 16 : 8;
        }
    }
}

} // namespace

namespace {

bool usable(const model::Image& image) {
    return image.valid() && image.width != 0 && image.height != 0 && image.width <= kMaxSide &&
           image.height <= kMaxSide;
}

std::uint32_t chain_levels(const model::Image& image) {
    return static_cast<std::uint32_t>(std::bit_width(std::max(image.width, image.height)));
}

std::size_t chain_size(const model::Image& image, std::uint32_t first, std::uint32_t levels) {
    std::size_t total = 0;
    for (std::uint32_t l = first; l < levels; ++l) {
        total += model::texture_level_size(model::PixelFormat::Bc1, std::max(1u, image.width >> l),
                                           std::max(1u, image.height >> l));
    }
    return total;
}

// Levels 1 to `levels` - 1 of the chain, written to `at`.
void encode_lower(const model::Image& image, const Bc1Options& options, std::uint32_t levels,
                  std::uint8_t* at) {
    // The next levels from the one above: a copy of 8-bit pixels (Srgb) or linear floats.
    std::uint32_t w = image.width, h = image.height;
    std::vector<std::uint8_t> bytes;  // Srgb: the level above
    std::vector<float> linear;        // LinearLight: the level above, three floats a pixel
    std::vector<std::uint8_t> level;  // the level being made, as RGBA8 for the encoder
    const bool in_linear = options.filter == MipFilter::LinearLight;
    if (levels > 1) {
        if (in_linear) {
            const auto& table = to_linear_table();
            linear.resize(std::size_t{w} * h * 3);
            for (std::size_t i = 0; i < std::size_t{w} * h; ++i) {
                for (std::size_t c = 0; c < 3; ++c) {
                    linear[i * 3 + c] = table[image.rgba[i * 4 + c]];
                }
            }
        } else {
            bytes = image.rgba;
        }
    }
    for (std::uint32_t l = 1; l < levels; ++l) {
        const std::uint32_t nw = std::max(1u, w >> 1), nh = std::max(1u, h >> 1);
        level.assign(std::size_t{nw} * nh * 4, 255);
        std::vector<float> next_linear;
        if (in_linear) {
            next_linear.resize(std::size_t{nw} * nh * 3);
        }
        for (std::uint32_t y = 0; y < nh; ++y) {
            const std::uint32_t y0 = std::min(y * 2, h - 1), y1 = std::min(y * 2 + 1, h - 1);
            for (std::uint32_t x = 0; x < nw; ++x) {
                const std::uint32_t x0 = std::min(x * 2, w - 1), x1 = std::min(x * 2 + 1, w - 1);
                const std::size_t p[4] = {std::size_t{y0} * w + x0, std::size_t{y0} * w + x1,
                                          std::size_t{y1} * w + x0, std::size_t{y1} * w + x1};
                const std::size_t o = std::size_t{y} * nw + x;
                for (std::size_t c = 0; c < 3; ++c) {
                    if (in_linear) {
                        const float mean =
                            (linear[p[0] * 3 + c] + linear[p[1] * 3 + c] + linear[p[2] * 3 + c] +
                             linear[p[3] * 3 + c]) *
                            0.25f;
                        next_linear[o * 3 + c] = mean;
                        level[o * 4 + c] = srgb_of(mean);
                    } else {
                        const unsigned sum = bytes[p[0] * 4 + c] + bytes[p[1] * 4 + c] + bytes[p[2] * 4 + c] +
                                             bytes[p[3] * 4 + c];
                        level[o * 4 + c] = static_cast<std::uint8_t>((sum + 2) / 4);
                    }
                }
            }
        }
        encode_level(level.data(), nw, nh, options.high_quality, at);
        at += model::texture_level_size(model::PixelFormat::Bc1, nw, nh);
        if (in_linear) {
            linear = std::move(next_linear);
        } else {
            bytes = level;
        }
        w = nw;
        h = nh;
    }
}

} // namespace

Result<model::Texture> encode_bc1(const model::Image& image, const Bc1Options& options) {
    if (!usable(image)) {
        return make_error("an image of 1 to 16384 pixels on a side is needed");
    }
    const std::uint32_t levels = options.mips ? chain_levels(image) : 1;

    model::Texture out;
    out.format = model::PixelFormat::Bc1;
    out.width = image.width;
    out.height = image.height;
    out.mip_levels = levels;
    std::vector<std::uint8_t>& blocks = out.data.edit();
    blocks.resize(chain_size(image, 0, levels));

    // Level 0 from the picture as it is, never through a round trip.
    encode_level(image.rgba.data(), image.width, image.height, options.high_quality, blocks.data());
    encode_lower(image, options, levels, blocks.data() + chain_size(image, 0, 1));
    return out;
}

Result<std::vector<std::uint8_t>> encode_bc1_lower_levels(const model::Image& image, const Bc1Options& options) {
    if (!usable(image)) {
        return make_error("an image of 1 to 16384 pixels on a side is needed");
    }
    const std::uint32_t levels = chain_levels(image);
    std::vector<std::uint8_t> out(chain_size(image, 1, levels));
    encode_lower(image, options, levels, out.data());
    return out;
}

Result<model::Texture> encode_bc_levels(const model::Texture& rgba, model::PixelFormat format,
                                        bool high_quality) {
    if (rgba.format != model::PixelFormat::Rgba8 || rgba.width == 0 || rgba.height == 0 ||
        rgba.width > kMaxSide || rgba.height > kMaxSide || rgba.mip_levels == 0 ||
        rgba.mip_levels > static_cast<std::uint32_t>(std::bit_width(std::max(rgba.width, rgba.height))) ||
        (format != model::PixelFormat::Bc1 && format != model::PixelFormat::Bc3)) {
        return make_error("an RGBA8 mip chain and BC1 or BC3 are needed");
    }
    std::size_t in_size = 0, out_size = 0;
    for (std::uint32_t l = 0; l < rgba.mip_levels; ++l) {
        const std::uint32_t w = std::max(1u, rgba.width >> l), h = std::max(1u, rgba.height >> l);
        in_size += model::texture_level_size(model::PixelFormat::Rgba8, w, h);
        out_size += model::texture_level_size(format, w, h);
    }
    if (rgba.data.size() != in_size) {
        return make_error("the texture's data does not fit its size");
    }
    model::Texture out;
    out.format = format;
    out.width = rgba.width;
    out.height = rgba.height;
    out.mip_levels = rgba.mip_levels;
    out.data.edit().resize(out_size);
    const std::uint8_t* from = rgba.data.data();
    std::uint8_t* to = out.data.edit().data();
    for (std::uint32_t l = 0; l < rgba.mip_levels; ++l) {
        const std::uint32_t w = std::max(1u, rgba.width >> l), h = std::max(1u, rgba.height >> l);
        encode_level(from, w, h, high_quality, to, format == model::PixelFormat::Bc3);
        from += model::texture_level_size(model::PixelFormat::Rgba8, w, h);
        to += model::texture_level_size(format, w, h);
    }
    return out;
}

} // namespace oe::codec::image
