// The fast PNG path (codec::image::read_png_fast) against stb_image, byte for byte.
#include "oe/codec/image/image.hpp"

#include <doctest/doctest.h>

#include <zlib.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <vector>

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
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_NO_STDIO
#include <stb_image.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif

using namespace oe;

namespace {

void put32(Bytes& out, std::uint32_t v) {
    for (int shift = 24; shift >= 0; shift -= 8) {
        out.push_back(static_cast<std::uint8_t>(v >> shift));
    }
}

void chunk(Bytes& out, const char (&type)[5], const std::uint8_t* data, std::size_t size) {
    put32(out, static_cast<std::uint32_t>(size));
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), data, data + size);
    put32(out, 0); // the CRC is not checked
}

struct Spec {
    std::uint32_t width = 1, height = 1;
    int color = 6;       // PNG colour type
    int filter = -1;     // -1: a different one on every row
    bool trns = false;
    int palette = 7;     // entries
    int idat_parts = 1;
    int depth = 8;
};

Bytes make_png(const Spec& s, unsigned seed) {
    const std::size_t channels = s.color == 2 ? 3 : s.color == 4 ? 2 : s.color == 6 ? 4 : 1;
    const std::size_t bpp = channels * static_cast<std::size_t>(s.depth / 8);
    const std::size_t bytes = s.width * bpp;
    std::srand(seed);
    std::vector<std::uint8_t> pixels(bytes * s.height);
    for (auto& v : pixels) {
        // Few values, so that keys of tRNS occur and Paeth has ties.
        v = static_cast<std::uint8_t>(std::rand() % 3 == 0 ? std::rand() % 256 : (std::rand() % 4) * 85);
        if (s.color == 3) {
            v = static_cast<std::uint8_t>(v % (s.palette + 2)); // some past the palette's end
        }
    }
    Bytes raw;
    for (std::size_t y = 0; y < s.height; ++y) {
        const int filter = s.filter >= 0 ? s.filter : static_cast<int>((y + seed) % 5);
        raw.push_back(static_cast<std::uint8_t>(filter));
        for (std::size_t i = 0; i < bytes; ++i) {
            const int x = pixels[y * bytes + i];
            const int a = i >= bpp ? pixels[y * bytes + i - bpp] : 0;
            const int b = y > 0 ? pixels[(y - 1) * bytes + i] : 0;
            const int c = i >= bpp && y > 0 ? pixels[(y - 1) * bytes + i - bpp] : 0;
            int guess = 0;
            if (filter == 1) {
                guess = a;
            } else if (filter == 2) {
                guess = b;
            } else if (filter == 3) {
                guess = (a + b) / 2;
            } else if (filter == 4) {
                const int p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
                guess = pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
            }
            raw.push_back(static_cast<std::uint8_t>(x - guess));
        }
    }
    uLongf packed_size = compressBound(static_cast<uLong>(raw.size()));
    Bytes packed(packed_size);
    REQUIRE(compress2(packed.data(), &packed_size, raw.data(), static_cast<uLong>(raw.size()), 6) == Z_OK);
    packed.resize(packed_size);

    Bytes out{0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    Bytes header;
    put32(header, s.width);
    put32(header, s.height);
    header.insert(header.end(), {static_cast<std::uint8_t>(s.depth), static_cast<std::uint8_t>(s.color), 0, 0, 0});
    chunk(out, "IHDR", header.data(), header.size());
    if (s.color == 3) {
        Bytes palette;
        for (int i = 0; i < s.palette * 3; ++i) {
            palette.push_back(static_cast<std::uint8_t>(i * 37 + 11));
        }
        chunk(out, "PLTE", palette.data(), palette.size());
    }
    if (s.trns) {
        // Palette: alphas. Grey and RGB: the key colour, two bytes a channel.
        Bytes t;
        if (s.color == 3) {
            t = {0, 128, 255};
        } else {
            for (std::size_t i = 0; i < channels; ++i) {
                t.insert(t.end(), {0, 85});
            }
        }
        chunk(out, "tRNS", t.data(), t.size());
    }
    const std::size_t part = packed.size() / static_cast<std::size_t>(s.idat_parts) + 1;
    for (std::size_t at = 0; at < packed.size(); at += part) {
        chunk(out, "IDAT", packed.data() + at, std::min(part, packed.size() - at));
    }
    chunk(out, "IEND", nullptr, 0);
    return out;
}

void check_as_stb(const Bytes& png) {
    int w = 0, h = 0, comp = 0;
    stbi_uc* reference = stbi_load_from_memory(png.data(), static_cast<int>(png.size()), &w, &h, &comp, 4);
    REQUIRE(reference != nullptr);
    const auto fast = codec::image::read_png_fast(png);
    REQUIRE(fast.has_value());
    CHECK(fast->width == static_cast<std::uint32_t>(w));
    CHECK(fast->height == static_cast<std::uint32_t>(h));
    const std::vector<std::uint8_t> expected(reference, reference + std::size_t(w) * std::size_t(h) * 4);
    stbi_image_free(reference);
    CHECK(fast->rgba == expected);
}

} // namespace

TEST_CASE("fast PNG decoding equals stb for every colour type, filter and tRNS") {
    unsigned seed = 1;
    for (const int color : {0, 2, 3, 4, 6}) {
        for (int filter = -1; filter <= 4; ++filter) {
            for (const std::uint32_t width : {1u, 2u, 3u, 5u, 16u, 17u, 67u}) {
                for (const std::uint32_t height : {1u, 2u, 11u}) {
                    Spec s;
                    s.color = color;
                    s.filter = filter;
                    s.width = width;
                    s.height = height;
                    s.idat_parts = static_cast<int>(seed % 4 + 1);
                    CAPTURE(color);
                    CAPTURE(filter);
                    CAPTURE(width);
                    CAPTURE(height);
                    check_as_stb(make_png(s, ++seed));
                    if (color == 0 || color == 2 || color == 3) {
                        s.trns = true;
                        check_as_stb(make_png(s, ++seed));
                    }
                }
            }
        }
    }
}

TEST_CASE("fast PNG decoding leaves other and damaged files to stb") {
    using codec::image::read_png_fast;
    Spec s;
    s.width = 8;
    s.height = 8;
    const Bytes good = make_png(s, 3);
    REQUIRE(read_png_fast(good).has_value());
    CHECK_FALSE(read_png_fast(ByteView(good).first(good.size() - 20)).has_value());
    CHECK_FALSE(read_png_fast(ByteView(good).first(7)).has_value());
    s.depth = 16;
    const Bytes wide = make_png(s, 4);
    CHECK_FALSE(read_png_fast(wide).has_value());
    CHECK(codec::image::read_image(wide).ok());
    s.depth = 8;
    s.filter = 0;
    Bytes larger = make_png(s, 5);
    larger[23] = 9; // the header now says more rows than the data holds
    CHECK_FALSE(read_png_fast(larger).has_value());
}

TEST_CASE("shrink averages, keeps the proportions and leaves small pictures alone") {
    model::Image image{4, 2, {}};
    for (int i = 0; i < 8; ++i) {
        const auto v = static_cast<std::uint8_t>(i * 10);
        image.rgba.insert(image.rgba.end(), {v, v, v, 255});
    }
    const model::Image half = codec::image::shrink(image, 2, 2);
    REQUIRE(half.width == 2);
    REQUIRE(half.height == 1);
    CHECK(half.rgba == std::vector<std::uint8_t>{25, 25, 25, 255, 45, 45, 45, 255});
    CHECK(codec::image::shrink(image, 4, 9).rgba == image.rgba);
    const model::Image thin = codec::image::shrink(image, 1, 1);
    CHECK((thin.width == 1 && thin.height == 1 && thin.rgba.size() == 4));
}
