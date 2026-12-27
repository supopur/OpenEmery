// Vision raw textures (.tex). Layout: docs/formats/tex.md.

#include "oe/codec/legacy/tex.hpp"

#include <string>

namespace oe::codec::legacy {

namespace {
constexpr std::size_t kHeaderSize = 19;
} // namespace

Result<model::Texture> read_tex(ByteView data, TexInfo* info) {
    if (data.size() < kHeaderSize || data[17] != 'V' || data[18] != 'T') {
        return make_error("not a Vision texture (no \"VT\" tag)");
    }
    ByteReader r(data);
    const std::uint16_t width = *r.u16();
    const std::uint16_t height = *r.u16();
    const std::uint16_t flags = *r.u16();
    const std::uint8_t subtype = data[6];
    const std::uint8_t bpp = data[11];
    bool constants_ok = data[7] == 1;
    for (const std::size_t i : {8u, 9u, 10u, 12u, 13u, 14u, 15u, 16u}) {
        constants_ok = constants_ok && data[i] == 0;
    }
    if (!constants_ok || flags > 1) {
        return make_error("Vision texture header differs from every known file");
    }
    if (!((bpp == 24 && subtype == 1) || (bpp == 16 && subtype == 9))) {
        return make_error("unknown Vision texture pixel format (sub-type " + std::to_string(subtype) + ", " +
                          std::to_string(bpp) + " bits)");
    }
    if (width == 0 || height == 0) {
        return make_error("Vision texture has no pixels");
    }
    const std::size_t pixels = std::size_t{width} * height;
    const std::size_t size = pixels * (bpp / 8u);
    if (data.size() != kHeaderSize + size) {
        return make_error("Vision texture is " + std::to_string(data.size()) + " bytes, expected " +
                          std::to_string(kHeaderSize + size));
    }
    const ByteView src = data.subspan(kHeaderSize);
    model::Texture t;
    t.width = width;
    t.height = height;
    if (bpp == 16) {
        t.format = model::PixelFormat::R16;
        t.data = Bytes(src.begin(), src.end());
    } else {
        // Channel order is unknown (see the doc); read B, G, R as in .tga and .xff.
        t.format = model::PixelFormat::Rgba8;
        Bytes& out = t.data.edit();
        out.resize(pixels * 4);
        for (std::size_t i = 0; i < pixels; ++i) {
            out[4 * i + 0] = src[3 * i + 2];
            out[4 * i + 1] = src[3 * i + 1];
            out[4 * i + 2] = src[3 * i + 0];
            out[4 * i + 3] = 255;
        }
    }
    if (info != nullptr) {
        info->flags = flags;
    }
    return t;
}

} // namespace oe::codec::legacy
