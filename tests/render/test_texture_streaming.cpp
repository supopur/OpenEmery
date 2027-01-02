#include "oe/render/texture_streaming.hpp"
#include "oe/render/texture_decode.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

using namespace oe;

TEST_CASE("texture streaming: mip chain, texture size on a surface, wanted level") {
    model::Image image{4, 2, std::vector<std::uint8_t>(4 * 2 * 4, 200)};
    const model::Texture t = render::with_mips(image);
    CHECK(t.mip_levels == 3);
    REQUIRE(t.data.size() == (8 + 2 + 1) * 4);
    CHECK(t.data[t.data.size() - 1] == 200);
    CHECK(render::with_mips(model::Image{}).data.empty());

    // A 100 x 100 square that shows its texture 2 x 2 times: one repeat covers 50.
    render::RenderMesh mesh;
    for (const auto& [x, y] : {std::pair{0.0f, 0.0f}, {100.0f, 0.0f}, {100.0f, 100.0f}}) {
        render::Vertex v;
        v.position = {x, y, 0};
        v.uv = {x / 50, y / 50};
        mesh.vertices.push_back(v);
    }
    mesh.indices = {0, 1, 2};
    CHECK(render::texture_world_size(mesh, {0, 3, 0}) == doctest::Approx(50));
    CHECK(render::texture_world_size(mesh, {0, 0, 0}) == 0);

    CHECK(render::wanted_texture_level(4096, 5000) == 0);
    CHECK(render::wanted_texture_level(4096, 1024) == 2);
    CHECK(render::wanted_texture_level(4096, 1000) == 2);
    CHECK(render::wanted_texture_level(4096, 10) == 8); // 16 texels
    CHECK(render::wanted_texture_level(4096, 0) == 12);
}

TEST_CASE("translucency follows the cover UVs on a shared atlas") {
    model::Texture atlas{model::PixelFormat::Rgba8, 3, 1,
                         std::vector<std::uint8_t>{0, 0, 0, 255, 0, 0, 0, 128, 0, 0, 0, 0}};
    render::RenderMesh mesh;
    mesh.vertices.resize(3);
    mesh.vertices[0].uv = {0.1f, 0};
    mesh.vertices[1].uv = {-0.5f, 0};
    mesh.vertices[2].uv = {0.9f, 0};
    mesh.indices = {0, 0, 0, 1, 1, 1, 2, 2, 2};
    CHECK(render::translucent_triangles(mesh, {0, 3, 0}, atlas).empty());
    CHECK(render::translucent_triangles(mesh, {3, 3, 1}, atlas) == std::vector<std::uint32_t>{3});
    CHECK(render::translucent_triangles(mesh, {6, 3, 2}, atlas).empty());
    CHECK(render::translucent_triangles(mesh, {0, 9, 0}, atlas).empty());
    // The top level of a compressed atlas uses the same UVs, even with a solid lower mip.
    model::Texture bc{model::PixelFormat::Bc2, 4, 4, std::vector<std::uint8_t>(32, 255), 2};
    bc.data.edit()[1] = 0xf8;
    CHECK(render::translucent_triangles(mesh, {3, 3, 1}, bc).size() == 1);
    bc.format = model::PixelFormat::Bc3;
    bc.data.edit()[1] = 128;
    bc.data.edit()[2] = 1 << 6; // texel 2 uses alpha endpoint 1
    bc.data.edit()[3] = 0;
    CHECK(render::translucent_triangles(mesh, {3, 3, 1}, bc).size() == 1);
    CHECK(render::translucent_triangles(mesh, {0, 3, 0}, bc).empty());
    atlas.data.edit().pop_back();
    CHECK(render::translucent_triangles(mesh, {3, 3, 1}, atlas).empty());
}

TEST_CASE("only textures with texels below one half have cutouts") {
    const auto texture = [](model::PixelFormat format, std::vector<std::uint8_t> data) {
        return model::Texture{format, 4, 4, std::move(data), 1};
    };
    using F = model::PixelFormat;
    std::vector<std::uint8_t> rgba(64);
    CHECK(render::invisible_placeholder(texture(F::Rgba8, rgba)));
    rgba.back() = 1;
    CHECK_FALSE(render::invisible_placeholder(texture(F::Rgba8, rgba)));
    CHECK_FALSE(render::invisible_placeholder(texture(F::Rgba8, {})));
    // Tiny dummy pictures can have RGB data. Protect larger artwork with an unused alpha channel.
    rgba.back() = 0;
    rgba.front() = 255;
    CHECK(render::invisible_placeholder(texture(F::Rgba8, rgba)));
    model::Texture artwork{F::Rgba8, 128, 128, std::vector<std::uint8_t>(128 * 128 * 4)};
    CHECK(render::invisible_placeholder(artwork));
    artwork.data.edit()[0] = 255;
    CHECK_FALSE(render::invisible_placeholder(artwork));
    CHECK_FALSE(render::has_cutout_artwork(artwork));
    artwork.data.edit()[7] = 255;
    CHECK(render::has_cutout_artwork(artwork));
    CHECK_FALSE(render::has_cutout_artwork(texture(F::Rgba8, {})));
    std::fill(rgba.begin(), rgba.end(), 255);
    CHECK_FALSE(render::has_cutouts(texture(F::Rgba8, rgba)));
    rgba[7] = 128;
    CHECK_FALSE(render::has_cutouts(texture(F::Rgba8, rgba)));
    rgba[7] = 127;
    CHECK(render::has_cutouts(texture(F::Rgba8, rgba)));
    CHECK(render::invisible_placeholder(texture(F::Bc1, {1, 0, 2, 0, 255, 255, 255, 255})));
    CHECK_FALSE(render::invisible_placeholder(texture(F::Bc1, {1, 0, 2, 0, 255, 255, 255, 254})));
    CHECK(render::has_cutout_artwork(texture(F::Bc1, {1, 0, 2, 0, 255, 255, 255, 254})));
    CHECK_FALSE(render::has_cutout_artwork(texture(F::Bc1, {2, 0, 1, 0, 255, 255, 255, 254})));
    auto digits = std::vector<std::uint8_t>(16, 0);
    digits[0] = 0xf0;
    CHECK(render::has_cutout_artwork(texture(F::Bc2, digits)));
    CHECK_FALSE(render::has_cutout_artwork(model::Texture{F::Bc2, 1, 1, digits}));
    digits[0] = 0x0f;
    CHECK_FALSE(render::carries_shine_mask(model::Texture{F::Bc2, 1, 1, digits}));
    CHECK(render::carries_shine_mask(model::Texture{F::Bc2, 2, 1, digits}));
    CHECK(render::carries_shine_mask(model::Texture{F::Bc2, 1, 2, digits}));
    for (const auto format : {F::Bc2, F::Bc3}) {
        CHECK(render::invisible_placeholder(texture(format, std::vector<std::uint8_t>(16))));
        CHECK_FALSE(render::invisible_placeholder(texture(format, std::vector<std::uint8_t>(16, 255))));
    }
    // BC1: index 3 is transparent only when the first colour is not above the second.
    CHECK_FALSE(render::has_cutouts(texture(F::Bc1, {2, 0, 1, 0, 0xff, 0xff, 0xff, 0xff})));
    CHECK(render::has_cutouts(texture(F::Bc1, {1, 0, 2, 0, 0, 0, 0xc0, 0})));
    CHECK_FALSE(render::has_cutouts(texture(F::Bc1, {1, 0, 2, 0, 0x99, 0x66, 0x18, 0})));
    CHECK_FALSE(render::has_cutouts(texture(F::Bc2, std::vector<std::uint8_t>(16, 0x88))));
    CHECK(render::has_cutouts(texture(F::Bc2, std::vector<std::uint8_t>(16, 0x78))));
    // BC3: unused low steps do not count, used ones do.
    std::vector<std::uint8_t> bc3(16, 0);
    bc3[0] = 255;
    CHECK_FALSE(render::has_cutouts(texture(F::Bc3, bc3))); // every index 0: opaque
    CHECK_FALSE(render::carries_shine_mask(texture(F::Bc3, bc3)));
    bc3[2] = 1;
    CHECK(render::has_cutouts(texture(F::Bc3, bc3))); // index 1: alpha 0
    CHECK(render::carries_shine_mask(texture(F::Bc3, bc3)));
    CHECK(render::has_cutout_artwork(texture(F::Bc3, bc3)));
    bc3[2] = 8; // only the second column is transparent
    CHECK_FALSE(render::carries_shine_mask(model::Texture{F::Bc3, 1, 4, bc3}));
    CHECK(render::carries_shine_mask(model::Texture{F::Bc3, 2, 4, bc3}));
    bc3[0] = bc3[1] = 200;
    CHECK_FALSE(render::has_cutouts(texture(F::Bc3, bc3)));
    bc3[2] = 6;
    CHECK(render::has_cutouts(texture(F::Bc3, bc3))); // equal ends: 6 is transparent
    CHECK(render::carries_shine_mask(texture(F::Bc3, bc3)));
    std::fill(bc3.begin() + 2, bc3.begin() + 8, 255);
    CHECK_FALSE(render::carries_shine_mask(texture(F::Bc3, bc3))); // all select constant 255
    bc3[0] = bc3[1] = 255;
    bc3[2] = 6;
    CHECK(render::carries_shine_mask(texture(F::Bc3, bc3)));
}

namespace {

// The plain form of with_mips, a pixel at a time.
std::vector<std::uint8_t> plain_mips(const model::Image& image) {
    std::array<float, 256> linear{};
    std::array<std::uint8_t, 4096> srgb{};
    for (std::size_t i = 0; i < linear.size(); ++i) {
        const float c = static_cast<float>(i) / 255.0f;
        linear[i] = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
    }
    for (std::size_t i = 0; i < srgb.size(); ++i) {
        const float l = static_cast<float>(i) / 4095.0f;
        const float c = l <= 0.0031308f ? l * 12.92f : 1.055f * std::pow(l, 1.0f / 2.4f) - 0.055f;
        srgb[i] = static_cast<std::uint8_t>(c * 255.0f + 0.5f);
    }
    std::vector<std::uint8_t> out = image.rgba;
    std::size_t from = 0;
    std::uint32_t w = image.width, h = image.height;
    while (w > 1 || h > 1) {
        const std::size_t to = out.size();
        const std::uint32_t nw = std::max(1u, w / 2), nh = std::max(1u, h / 2);
        out.resize(to + std::size_t{nw} * nh * 4);
        for (std::uint32_t y = 0; y < nh; ++y) {
            for (std::uint32_t x = 0; x < nw; ++x) {
                const std::uint32_t x0 = std::min(x * 2, w - 1), x1 = std::min(x * 2 + 1, w - 1);
                const std::uint32_t y0 = std::min(y * 2, h - 1), y1 = std::min(y * 2 + 1, h - 1);
                const std::size_t s[4] = {from + (std::size_t{y0} * w + x0) * 4, from + (std::size_t{y0} * w + x1) * 4,
                                          from + (std::size_t{y1} * w + x0) * 4, from + (std::size_t{y1} * w + x1) * 4};
                std::uint8_t* px = &out[to + (std::size_t{y} * nw + x) * 4];
                for (std::size_t c = 0; c < 3; ++c) {
                    const float mean = (linear[out[s[0] + c]] + linear[out[s[1] + c]] + linear[out[s[2] + c]] +
                                        linear[out[s[3] + c]]) *
                                       0.25f;
                    px[c] = srgb[static_cast<std::size_t>(mean * 4095.0f + 0.5f)];
                }
                px[3] = static_cast<std::uint8_t>(
                    (out[s[0] + 3] + out[s[1] + 3] + out[s[2] + 3] + out[s[3] + 3] + 2) / 4);
            }
        }
        from = to;
        w = nw;
        h = nh;
    }
    return out;
}

} // namespace

TEST_CASE("mip chains equal the plain filter for odd, thin and square pictures") {
    const std::pair<std::uint32_t, std::uint32_t> sizes[] = {{1, 1}, {1, 9}, {9, 1},  {2, 2},
                                                             {5, 3}, {3, 5}, {33, 20}, {64, 64}};
    std::uint32_t state = 1;
    for (const auto& size : sizes) {
        const std::uint32_t width = size.first, height = size.second;
        model::Image image{width, height, std::vector<std::uint8_t>(std::size_t{width} * height * 4)};
        for (auto& v : image.rgba) {
            state = state * 1103515245u + 12345u;
            v = static_cast<std::uint8_t>(state >> 16);
        }
        CAPTURE(width);
        CAPTURE(height);
        CHECK(render::with_mips(image).data == plain_mips(image));
    }
}

TEST_CASE("cutouts are found anywhere in a large uncompressed texture") {
    model::Texture t{model::PixelFormat::Rgba8, 64, 48, std::vector<std::uint8_t>(64 * 48 * 4, 255), 1};
    CHECK_FALSE(render::has_cutouts(t));
    for (const std::size_t pixel : {std::size_t{0}, std::size_t{1023}, std::size_t{1024}, std::size_t{64 * 48 - 1}}) {
        t.data.edit()[pixel * 4 + 3] = 127;
        CHECK(render::has_cutouts(t));
        t.data.edit()[pixel * 4 + 3] = 128;
        CHECK_FALSE(render::has_cutouts(t));
    }
}

TEST_CASE("texture streaming: levels of a texture share its pixels until they are changed") {
    const auto all = std::make_shared<const model::Texture>(
        render::with_mips(model::Image{8, 8, std::vector<std::uint8_t>(8 * 8 * 4, 90)}));
    CHECK(render::texture_bytes_from(*all, 0) == all->data.size());
    model::Texture part = render::texture_from_level(all, 1);
    CHECK(part.width == 4);
    CHECK(part.mip_levels == all->mip_levels - 1);
    CHECK(part.data.shared());
    CHECK(part.data.data() == all->data.data() + 8 * 8 * 4);
    CHECK(part.data.size() == all->data.size() - 8 * 8 * 4);
    part.data.edit()[0] = 1;
    CHECK_FALSE(part.data.shared());
    CHECK(all->data[8 * 8 * 4] == 90);
    CHECK(part.data[0] == 1);

    // Blocks must stay whole: 12 x 12 halves to 6 x 6, which is no first level.
    const model::Texture blocks{model::PixelFormat::Bc1, 12, 12, {}, 4};
    CHECK(render::usable_texture_level(blocks, 2) == 0);
    CHECK(render::usable_texture_level({model::PixelFormat::Bc1, 16, 16, {}, 5}, 9) == 2);
    CHECK(render::usable_texture_level({model::PixelFormat::Rgba8, 12, 12, {}, 4}, 2) == 2);
}
