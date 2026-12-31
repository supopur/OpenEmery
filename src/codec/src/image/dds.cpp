#include "oe/codec/image/dds.hpp"

#include "oe/codec/image/block.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <string>

namespace oe::codec::image {
namespace {

constexpr std::uint32_t kHeaderSize = 124;
constexpr std::uint32_t kFlagMipCount = 0x20000; // DDSD_MIPMAPCOUNT
constexpr std::uint32_t kPfAlphaPixels = 0x1;    // DDPF_ALPHAPIXELS
constexpr std::uint32_t kPfAlpha = 0x2;          // DDPF_ALPHA (alpha-only)
constexpr std::uint32_t kPfFourCc = 0x4;         // DDPF_FOURCC
constexpr std::uint32_t kPfRgb = 0x40;           // DDPF_RGB
constexpr std::uint32_t kPfLuminance = 0x20000;  // DDPF_LUMINANCE

constexpr std::uint32_t fourcc(const char (&s)[5]) {
    return std::uint32_t(std::uint8_t(s[0])) | std::uint32_t(std::uint8_t(s[1])) << 8 |
           std::uint32_t(std::uint8_t(s[2])) << 16 | std::uint32_t(std::uint8_t(s[3])) << 24;
}

// One channel of an uncompressed pixel: bit mask, its shift and its maximum value.
struct Channel {
    std::uint32_t mask = 0;
    int shift = 0;
    std::uint32_t max = 0;

    explicit Channel(std::uint32_t m) : mask(m) {
        if (m != 0) {
            shift = std::countr_zero(m);
            max = m >> shift;
        }
    }
    std::uint8_t get(std::uint32_t pixel, std::uint8_t fallback) const {
        if (max == 0) {
            return fallback;
        }
        const std::uint32_t v = (pixel & mask) >> shift;
        return static_cast<std::uint8_t>((std::uint64_t{v} * 255 + max / 2) / max);
    }
};

std::uint32_t level_side(std::uint32_t side, std::uint32_t level) {
    return std::max<std::uint32_t>(1, side >> level);
}

} // namespace

bool is_dds(ByteView data) noexcept {
    return data.size() >= 4 && std::memcmp(data.data(), "DDS ", 4) == 0;
}

Result<model::Texture> read_dds(ByteView data, std::shared_ptr<const void> owner) {
    if (!is_dds(data)) {
        return make_error("not a DDS file");
    }
    ByteReader r(data);
    r.skip(4);
    const auto size = r.u32();
    const auto flags = r.u32();
    const auto height = r.u32();
    const auto width = r.u32();
    r.skip(8); // pitch or linear size, depth
    const auto mip_count = r.u32();
    r.skip(44); // reserved
    r.skip(4);  // pixel format size
    const auto pf_flags = r.u32();
    const auto four = r.u32();
    const auto bits = r.u32();
    const auto rmask = r.u32();
    const auto gmask = r.u32();
    const auto bmask = r.u32();
    const auto amask = r.u32();
    if (!size || !amask || *size != kHeaderSize) {
        return make_error("DDS header is truncated or has the wrong size");
    }
    if (*width == 0 || *height == 0 || *width > 16384 || *height > 16384) {
        return make_error("DDS size " + std::to_string(*width) + "x" + std::to_string(*height) +
                          " out of range");
    }
    std::size_t offset = 4 + kHeaderSize;

    model::Texture t;
    t.width = *width;
    t.height = *height;
    std::uint32_t levels = (*flags & kFlagMipCount) && *mip_count > 0 ? *mip_count : 1;
    levels = std::min<std::uint32_t>(levels, std::bit_width(std::max(*width, *height)));

    // Pixel layout: either a block-compressed format, or masks for an uncompressed one.
    bool compressed = false;
    std::uint32_t pixel_bits = 0;
    std::uint32_t masks[4] = {*rmask, *gmask, *bmask, *amask};
    if (*pf_flags & kPfFourCc) {
        std::uint32_t cc = *four;
        if (cc == fourcc("DX10")) {
            ByteReader x(data.subspan(offset));
            const auto dxgi = x.u32();
            const auto dim = x.u32();
            if (!dim) {
                return make_error("DDS DX10 header is truncated");
            }
            offset += 20;
            switch (*dxgi) {
            case 71:
            case 72:
                cc = fourcc("DXT1");
                break;
            case 74:
            case 75:
                cc = fourcc("DXT3");
                break;
            case 77:
            case 78:
                cc = fourcc("DXT5");
                break;
            case 83:
                cc = fourcc("ATI2");
                break;
            case 98:
            case 99:
                cc = fourcc("BC7 ");
                break;
            case 28:
            case 29:
                cc = 0, pixel_bits = 32, masks[0] = 0xff, masks[1] = 0xff00, masks[2] = 0xff0000,
                masks[3] = 0xff000000;
                break;
            case 87:
            case 91:
                cc = 0, pixel_bits = 32, masks[0] = 0xff0000, masks[1] = 0xff00, masks[2] = 0xff,
                masks[3] = 0xff000000;
                break;
            default:
                return make_error("unsupported DDS DXGI format " + std::to_string(*dxgi));
            }
        }
        if (cc == fourcc("DXT1")) {
            t.format = model::PixelFormat::Bc1, compressed = true;
        } else if (cc == fourcc("DXT2") || cc == fourcc("DXT3")) {
            t.format = model::PixelFormat::Bc2, compressed = true;
        } else if (cc == fourcc("DXT4") || cc == fourcc("DXT5")) {
            t.format = model::PixelFormat::Bc3, compressed = true;
        } else if (cc == fourcc("ATI2") || cc == fourcc("BC5U")) {
            t.format = model::PixelFormat::Bc5, compressed = true;
        } else if (cc == fourcc("BC7 ")) { // only from the DX10 header above
            t.format = model::PixelFormat::Bc7, compressed = true;
        } else if (cc != 0) {
            char name[5] = {char(cc & 0xff), char(cc >> 8 & 0xff), char(cc >> 16 & 0xff), char(cc >> 24), 0};
            return make_error(std::string("unsupported DDS compression '") + name + "'");
        }
    } else if (*pf_flags & (kPfRgb | kPfLuminance | kPfAlpha)) {
        pixel_bits = *bits;
        if (pixel_bits != 8 && pixel_bits != 16 && pixel_bits != 24 && pixel_bits != 32) {
            return make_error("unsupported DDS pixel size of " + std::to_string(pixel_bits) + " bits");
        }
        if (!(*pf_flags & kPfAlphaPixels) && !(*pf_flags & kPfAlpha)) {
            masks[3] = 0; // e.g. X8R8G8B8: the top byte is padding
        }
        if (*pf_flags & kPfLuminance) {
            masks[1] = masks[2] = masks[0]; // grey: R = G = B
        }
    } else {
        return make_error("DDS pixel format has neither FourCC nor RGB masks");
    }

    ByteView body = data.subspan(std::min(offset, data.size()));
    if (compressed) {
        std::size_t total = 0;
        std::uint32_t complete = 0;
        for (std::uint32_t l = 0; l < levels; ++l) {
            const std::size_t n =
                model::texture_level_size(t.format, level_side(t.width, l), level_side(t.height, l));
            if (total + n > body.size()) {
                break;
            }
            total += n;
            ++complete;
        }
        if (complete == 0) {
            return make_error("DDS data is shorter than its first mip level");
        }
        t.mip_levels = complete;
        const ByteView levels_data = body.first(total);
        t.data = owner ? model::PixelData(levels_data, std::move(owner))
                       : model::PixelData(Bytes(levels_data.begin(), levels_data.end()));
        return t;
    }

    // Uncompressed: convert every complete level to RGBA8.
    const Channel ch[4] = {Channel(masks[0]), Channel(masks[1]), Channel(masks[2]), Channel(masks[3])};
    const std::size_t bytes_pp = pixel_bits / 8;
    std::size_t pos = 0;
    Bytes& pixels = t.data.edit();
    t.format = model::PixelFormat::Rgba8;
    t.mip_levels = 0;
    for (std::uint32_t l = 0; l < levels; ++l) {
        const std::size_t w = level_side(t.width, l);
        const std::size_t h = level_side(t.height, l);
        const std::size_t n = w * h * bytes_pp;
        if (pos + n > body.size()) {
            break;
        }
        const std::size_t base = pixels.size();
        pixels.resize(base + w * h * 4);
        for (std::size_t i = 0; i < w * h; ++i) {
            std::uint32_t px = 0;
            for (std::size_t b = 0; b < bytes_pp; ++b) {
                px |= std::uint32_t(body[pos + i * bytes_pp + b]) << (8 * b);
            }
            std::uint8_t* out = &pixels[base + i * 4];
            out[0] = ch[0].get(px, 0);
            out[1] = ch[1].get(px, 0);
            out[2] = ch[2].get(px, 0);
            out[3] = ch[3].get(px, 255);
        }
        pos += n;
        ++t.mip_levels;
    }
    if (t.mip_levels == 0) {
        return make_error("DDS data is shorter than its first mip level");
    }
    return t;
}

namespace {

// The colour part of a 4 x 4 block (BC1, and the second half of BC2 and BC3) into `out`, 16 RGBA.
void decode_colours(const std::uint8_t* block, bool bc1, std::uint8_t* out) {
    const unsigned c0 = block[0] | (block[1] << 8), c1 = block[2] | (block[3] << 8);
    std::uint8_t colours[4][4];
    const auto expand = [](unsigned c, std::uint8_t* rgba) {
        const unsigned r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
        rgba[0] = static_cast<std::uint8_t>((r << 3) | (r >> 2));
        rgba[1] = static_cast<std::uint8_t>((g << 2) | (g >> 4));
        rgba[2] = static_cast<std::uint8_t>((b << 3) | (b >> 2));
        rgba[3] = 255;
    };
    expand(c0, colours[0]);
    expand(c1, colours[1]);
    const bool three = bc1 && c0 <= c1; // the fourth colour is then see-through black
    for (int k = 0; k < 3; ++k) {
        const int a = colours[0][k], b = colours[1][k];
        colours[2][k] = static_cast<std::uint8_t>(three ? (a + b) / 2 : (2 * a + b) / 3);
        colours[3][k] = static_cast<std::uint8_t>(three ? 0 : (a + 2 * b) / 3);
    }
    colours[2][3] = 255;
    colours[3][3] = three ? 0 : 255;
    for (int i = 0; i < 16; ++i) {
        const unsigned index = (block[4 + i / 4] >> ((i % 4) * 2)) & 3;
        std::copy_n(colours[index], 4, out + i * 4);
    }
}

void decode_alpha(const std::uint8_t* block, bool bc3, std::uint8_t* out) {
    if (!bc3) { // BC2: 4 bits per pixel
        for (int i = 0; i < 16; ++i) {
            const unsigned a = (block[i / 2] >> ((i % 2) * 4)) & 15;
            out[i * 4 + 3] = static_cast<std::uint8_t>(a * 17);
        }
        return;
    }
    const int a0 = block[0], a1 = block[1];
    int alpha[8] = {a0, a1};
    for (int i = 1; i < 7; ++i) {
        alpha[i + 1] = a0 > a1 ? ((7 - i) * a0 + i * a1) / 7 : i < 5 ? ((5 - i) * a0 + i * a1) / 5 : 0;
    }
    if (a0 <= a1) {
        alpha[7] = 255;
    }
    std::uint64_t indices = 0;
    for (int i = 0; i < 6; ++i) {
        indices |= std::uint64_t{block[2 + i]} << (8 * i);
    }
    for (int i = 0; i < 16; ++i) {
        out[i * 4 + 3] = static_cast<std::uint8_t>(alpha[(indices >> (3 * i)) & 7]);
    }
}

} // namespace

Result<model::Image> decode_level(const model::Texture& texture, std::uint32_t min_size) {
    using model::PixelFormat;
    const PixelFormat format = texture.format;
    if (texture.width == 0 || texture.height == 0 || format == PixelFormat::R16) {
        return make_error("nothing to show");
    }
    if (texture.width > 16384 || texture.height > 16384) {
        return make_error("texture too large");
    }
    std::uint32_t level = 0;
    std::size_t offset = 0;
    std::uint32_t width = texture.width, height = texture.height;
    while (level + 1 < texture.mip_levels && std::max(width, height) / 2 >= min_size) {
        offset += model::texture_level_size(format, width, height);
        width = std::max(1u, width / 2);
        height = std::max(1u, height / 2);
        ++level;
    }
    const std::size_t bytes = model::texture_level_size(format, width, height);
    if (offset > texture.data.size() || bytes > texture.data.size() - offset) {
        return make_error("texture data shorter than its mip levels");
    }
    model::Image image{width, height, std::vector<std::uint8_t>(std::size_t{width} * height * 4)};
    const std::uint8_t* data = texture.data.data() + offset;
    if (format == PixelFormat::Rgba8) {
        std::copy_n(data, bytes, image.rgba.begin());
        return image;
    }
    if (format == PixelFormat::Bc5 || format == PixelFormat::Bc7) {
        decode_blocks(format, data, width, height, image.rgba.data());
        return image;
    }
    const std::size_t block_bytes = format == PixelFormat::Bc1 ? 8 : 16;
    for (std::uint32_t y = 0; y < height; y += 4) {
        for (std::uint32_t x = 0; x < width; x += 4) {
            std::uint8_t pixels[64];
            decode_colours(data + (block_bytes - 8), format == PixelFormat::Bc1, pixels);
            if (format != PixelFormat::Bc1) {
                decode_alpha(data, format == PixelFormat::Bc3, pixels);
            }
            data += block_bytes;
            for (std::uint32_t row = 0; row < 4 && y + row < height; ++row) {
                std::copy_n(pixels + row * 16, std::min(4u, width - x) * 4,
                            image.rgba.data() + (std::size_t{y + row} * width + x) * 4);
            }
        }
    }
    return image;
}

Result<Bytes> write_dds_bc(const model::Texture& texture) {
    const bool extended = texture.format == model::PixelFormat::Bc5 || texture.format == model::PixelFormat::Bc7;
    if ((texture.format != model::PixelFormat::Bc1 && texture.format != model::PixelFormat::Bc3 && !extended) ||
        texture.width == 0 || texture.height == 0 ||
        texture.width > 16384 || texture.height > 16384 || texture.mip_levels == 0 ||
        texture.mip_levels > 15) {
        return make_error("not a BC1, BC3, BC5 or BC7 texture");
    }
    std::size_t expected = 0;
    for (std::uint32_t level = 0; level < texture.mip_levels; ++level) {
        expected += model::texture_level_size(texture.format, std::max(1u, texture.width >> level),
                                              std::max(1u, texture.height >> level));
    }
    if (texture.data.size() != expected) {
        return make_error("the texture's data does not fit its size");
    }
    Bytes out;
    out.reserve(148 + texture.data.size());
    const auto u32 = [&](std::uint32_t v) {
        for (int shift = 0; shift < 32; shift += 8) {
            out.push_back(static_cast<std::uint8_t>(v >> shift));
        }
    };
    const bool mips = texture.mip_levels > 1;
    out.insert(out.end(), {'D', 'D', 'S', ' '});
    u32(124);
    u32(0x1 | 0x2 | 0x4 | 0x1000 | 0x80000 | (mips ? 0x20000 : 0)); // caps, size, format, linear size
    u32(texture.height);
    u32(texture.width);
    u32(static_cast<std::uint32_t>(model::texture_level_size(texture.format, texture.width, texture.height)));
    u32(0); // depth
    u32(mips ? texture.mip_levels : 0);
    for (int i = 0; i < 11; ++i) {
        u32(0);
    }
    u32(32);  // of the pixel format
    u32(0x4); // four character code
    const bool bc1 = texture.format == model::PixelFormat::Bc1;
    if (extended) {
        out.insert(out.end(), {'D', 'X', '1', '0'});
    } else {
        out.insert(out.end(), {'D', 'X', 'T', static_cast<std::uint8_t>(bc1 ? '1' : '5')});
    }
    for (int i = 0; i < 5; ++i) {
        u32(0);
    }
    u32(0x1000 | (mips ? 0x400008 : 0));
    for (int i = 0; i < 4; ++i) {
        u32(0);
    }
    if (extended) { // DXGI format, 2D, no flags, one picture, alpha as it is
        for (const std::uint32_t v : {texture.format == model::PixelFormat::Bc5 ? 83u : 98u, 3u, 0u, 1u, 0u}) {
            u32(v);
        }
    }
    out.insert(out.end(), texture.data.begin(), texture.data.end());
    return out;
}

} // namespace oe::codec::image
