#include "oe/codec/image/block.hpp"

#include "oe/core/parallel.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <mutex>

// Third-party headers, without our warning flags. The encoders are compiled in oe_bc (cmake/Dependencies.cmake).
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
#pragma GCC diagnostic ignored "-Wold-style-cast"
#pragma GCC diagnostic ignored "-Wunused-function"
#elif defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#include <bc7enc.h>
#define BCDEC_STATIC
#define BCDEC_IMPLEMENTATION
#include <bcdec.h>
#include <rgbcx.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif

namespace oe::codec::image {

Result<model::Texture> encode_blocks(const model::Texture& rgba, model::PixelFormat format, bool colour) {
    using model::PixelFormat;
    if (rgba.format != PixelFormat::Rgba8 || rgba.width == 0 || rgba.height == 0 || rgba.width > 16384 ||
        rgba.height > 16384 || rgba.mip_levels == 0 ||
        rgba.mip_levels > static_cast<std::uint32_t>(std::bit_width(std::max(rgba.width, rgba.height))) ||
        (format != PixelFormat::Bc5 && format != PixelFormat::Bc7)) {
        return make_error("an RGBA8 mip chain and BC5 or BC7 are needed");
    }
    static std::once_flag once;
    std::call_once(once, [] {
        bc7enc_compress_block_init();
        rgbcx::init();
    });
    std::size_t in_size = 0, out_size = 0;
    for (std::uint32_t l = 0; l < rgba.mip_levels; ++l) {
        const std::uint32_t w = std::max(1u, rgba.width >> l), h = std::max(1u, rgba.height >> l);
        in_size += model::texture_level_size(PixelFormat::Rgba8, w, h);
        out_size += model::texture_level_size(format, w, h);
    }
    if (rgba.data.size() != in_size) {
        return make_error("the texture's data does not fit its size");
    }
    bc7enc_compress_block_params params;
    bc7enc_compress_block_params_init(&params);
    params.m_max_partitions = 16; // most of the quality for a fraction of the time
    if (colour) {
        bc7enc_compress_block_params_init_perceptual_weights(&params);
    } else {
        bc7enc_compress_block_params_init_linear_weights(&params);
    }
    model::Texture out{format, rgba.width, rgba.height, {}, rgba.mip_levels};
    std::vector<std::uint8_t>& blocks = out.data.edit();
    blocks.resize(out_size);
    const std::uint8_t* from = rgba.data.data();
    std::uint8_t* to = blocks.data();
    for (std::uint32_t l = 0; l < rgba.mip_levels; ++l) {
        const std::uint32_t w = std::max(1u, rgba.width >> l), h = std::max(1u, rgba.height >> l);
        const std::uint32_t across = (w + 3) / 4, down = (h + 3) / 4;
        const auto row = [&](std::size_t by) {
            std::uint8_t block[64];
            for (std::uint32_t bx = 0; bx < across; ++bx) {
                for (std::uint32_t y = 0; y < 4; ++y) {
                    const std::size_t sy = std::min(static_cast<std::uint32_t>(by) * 4 + y, h - 1);
                    for (std::uint32_t x = 0; x < 4; ++x) {
                        const std::size_t sx = std::min(bx * 4 + x, w - 1);
                        std::memcpy(block + (y * 4 + x) * 4, from + (sy * w + sx) * 4, 4);
                    }
                }
                std::uint8_t* at = to + (by * across + bx) * 16;
                if (format == PixelFormat::Bc5) {
                    rgbcx::encode_bc5(at, block, 0, 1, 4);
                } else {
                    bc7enc_compress_block(at, block, &params);
                }
            }
        };
        if (down < 8) {
            for (std::size_t by = 0; by < down; ++by) row(by);
        } else {
            parallel_for(down, row, 4);
        }
        from += model::texture_level_size(PixelFormat::Rgba8, w, h);
        to += model::texture_level_size(format, w, h);
    }
    return out;
}

void decode_blocks(model::PixelFormat format, const std::uint8_t* blocks, std::uint32_t width,
                   std::uint32_t height, std::uint8_t* rgba) {
    for (std::uint32_t y = 0; y < height; y += 4) {
        for (std::uint32_t x = 0; x < width; x += 4, blocks += 16) {
            std::uint8_t pixels[64];
            if (format == model::PixelFormat::Bc5) {
                std::uint8_t two[32];
                bcdec_bc5(blocks, two, 8);
                for (std::size_t i = 0; i < 16; ++i) {
                    pixels[i * 4] = two[i * 2];
                    pixels[i * 4 + 1] = two[i * 2 + 1];
                    pixels[i * 4 + 2] = 0;
                    pixels[i * 4 + 3] = 255;
                }
            } else {
                bcdec_bc7(blocks, pixels, 16);
            }
            for (std::uint32_t row = 0; row < 4 && y + row < height; ++row) {
                std::memcpy(rgba + (std::size_t{y + row} * width + x) * 4, pixels + row * 16,
                            std::size_t{std::min(4u, width - x)} * 4);
            }
        }
    }
}

} // namespace oe::codec::image
