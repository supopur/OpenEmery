#include "oe/codec/image/block.hpp"
#include "oe/codec/image/image.hpp"
#include "oe/materials/ball.hpp"
#include "oe/materials/convert.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <map>

using namespace oe;

namespace {
Bytes picture(std::uint32_t w, std::uint32_t h, std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a = 255) {
    model::Image image{w, h, {}};
    for (std::size_t i = 0; i < std::size_t{w} * h; ++i) image.rgba.insert(image.rgba.end(), {r, g, b, a});
    return codec::image::write_png(image).value();
}
struct Files {
    std::map<std::string, Bytes> all;
    materials::FileReader reader() const {
        return [this](const std::string& path) -> Result<Bytes> {
            const auto it = all.find(path);
            return it == all.end() ? Result<Bytes>(make_error("not found")) : Result<Bytes>(it->second);
        };
    }
};
} // namespace

TEST_CASE("material textures are packed in the standard layout") {
    Files f;
    f.all["c.png"] = picture(64, 32, 200, 100, 50);
    f.all["n.png"] = picture(64, 32, 128, 255, 128); // leans to +Y
    f.all["arm.png"] = picture(64, 32, 250, 60, 120);
    f.all["h.png"] = picture(32, 16, 30, 30, 30);
    model::SurfaceMaterial m;
    m.base_color = {"c.png", 0};
    m.normal = {"n.png", 0};
    m.occlusion = {"arm.png", 'r'};
    m.roughness = {"arm.png", 'g'};
    m.metallic = {"arm.png", 'b'};
    m.height = {"h.png", 0};
    const auto set = materials::convert(m, f.reader(), {}, 4096, 0, false);
    REQUIRE(set);
    CHECK(set->warnings.empty());
    CHECK(set->source_side == 64);
    REQUIRE((set->color && set->surface && set->response));
    CHECK(set->color->width == 64);
    CHECK(set->color->height == 32);
    CHECK(set->color->mip_levels == 7);
    CHECK(set->color->data[0] == 200);
    CHECK(set->surface->data[1] > 250);
    CHECK(set->response->data[0] == 250);
    CHECK(set->response->data[1] == 60);
    CHECK(set->response->data[2] == 120);
    CHECK(set->response->data[3] == 30);
    m.normal_directx = true;
    m.gloss = true;
    const auto flipped = materials::convert(m, f.reader(), {}, 4096, 0, false);
    REQUIRE(flipped);
    CHECK(flipped->surface->data[1] < 5);
    CHECK(flipped->response->data[1] == 195);
}

TEST_CASE("material textures are compressed and tell their layout by the format") {
    Files f;
    f.all["c.png"] = picture(16, 16, 10, 200, 90);
    f.all["n.png"] = picture(16, 16, 128, 128, 255);
    model::SurfaceMaterial m;
    m.base_color = {"c.png", 0};
    m.normal = {"n.png", 0};
    auto set = materials::convert(m, f.reader());
    REQUIRE(set);
    CHECK(set->color->format == model::PixelFormat::Bc7);
    CHECK(set->surface->format == model::PixelFormat::Bc5);
    m.emission = {"c.png", 'g'};
    set = materials::convert(m, f.reader());
    REQUIRE(set);
    CHECK(set->surface->format == model::PixelFormat::Bc7);
    std::vector<std::uint8_t> px(16 * 16 * 4);
    codec::image::decode_blocks(model::PixelFormat::Bc7, set->response->data.data(), 16, 16, px.data());
    CHECK(std::abs(px[2] - 200) <= 2);
}

TEST_CASE("a material never becomes larger than it can show") {
    model::SurfaceMaterial m;
    m.size_m[0] = m.size_m[1] = 2;
    CHECK(materials::target_side(m, 16384) == 1024);
    CHECK(materials::target_side(m, 16384, 0.3f) == 512);
    CHECK(materials::target_side(m, 256) == 256);
    m.size_m[0] = 100;
    CHECK(materials::target_side(m, 16384) == 4096);
    m.resolution = 8192;
    CHECK(materials::target_side(m, 16384) == 8192);
}

TEST_CASE("averaged normals make a material rougher from afar") {
    model::Image n{4, 4, {}};
    for (int i = 0; i < 16; ++i) {
        const bool left = (i % 2) == 0;
        n.rgba.insert(n.rgba.end(), {static_cast<std::uint8_t>(left ? 40 : 215), 128, 200, 255});
    }
    Files f;
    f.all["n.png"] = codec::image::write_png(n).value();
    f.all["r.png"] = picture(4, 4, 40, 40, 40);
    model::SurfaceMaterial m;
    m.normal = {"n.png", 0};
    m.roughness = {"r.png", 0};
    const auto set = materials::convert(m, f.reader(), {}, 4096, 0, false);
    REQUIRE(set);
    CHECK(set->response->data[1] == 40);
    CHECK(set->response->data[4 * 4 * 4 + 1] > 80);
}

TEST_CASE("material layers mix by mask and height") {
    Files f;
    f.all["a.png"] = picture(8, 8, 255, 0, 0);
    f.all["b.png"] = picture(8, 8, 0, 0, 255);
    model::Image half{8, 8, {}};
    for (int i = 0; i < 64; ++i) {
        const auto v = static_cast<std::uint8_t>(i % 8 < 4 ? 0 : 255);
        half.rgba.insert(half.rgba.end(), {v, v, v, 255});
    }
    f.all["m.png"] = codec::image::write_png(half).value();
    model::SurfaceMaterial top;
    top.base_color = {"b.png", 0};
    model::SurfaceMaterial m;
    m.type = model::MaterialType::Layered;
    m.base_color = {"a.png", 0};
    m.layers.push_back({"top", {"m.png", 0}, 1, 0});
    const auto lookup = [&](const std::string&) { return Result<model::SurfaceMaterial>(top); };
    const auto set = materials::convert(m, f.reader(), lookup, 4096, 0, false);
    REQUIRE(set);
    CHECK(set->color->data[0] == 255);
    CHECK(set->color->data[7 * 4] == 0);
    CHECK(set->color->data[7 * 4 + 2] == 255);
    CHECK(materials::drawn_values(m).roughness_max == 1.0f);
}

TEST_CASE("a material with missing or broken pictures still converts") {
    Files f;
    f.all["c.png"] = picture(8, 8, 1, 2, 3);
    f.all["bad.png"] = Bytes{1, 2, 3};
    model::SurfaceMaterial m;
    m.base_color = {"c.png", 0};
    m.normal = {"gone.png", 0};
    m.roughness = {"bad.png", 0};
    const auto set = materials::convert(m, f.reader());
    REQUIRE(set);
    CHECK(set->color);
    CHECK_FALSE(set->surface);
    CHECK(set->warnings.size() == 2);
}

TEST_CASE("the material fingerprint follows pictures and not sliders") {
    Files f;
    f.all["c.png"] = picture(8, 8, 1, 2, 3);
    model::SurfaceMaterial m;
    m.base_color = {"c.png", 0};
    const auto first = materials::fingerprint(m, f.reader());
    CHECK(first.size() == 32);
    m.roughness_value = 0.9f;
    CHECK(materials::fingerprint(m, f.reader()) == first);
    f.all["c.png"] = picture(8, 8, 1, 2, 4);
    CHECK(materials::fingerprint(m, f.reader()) != first);
    m.base_color.path = "gone.png";
    CHECK(materials::fingerprint(m, f.reader()).empty());
}

TEST_CASE("the material ball is drawn on a clear ground") {
    model::SurfaceMaterial m;
    m.color = {1, 0.1f, 0.1f, 1};
    const auto ball = materials::draw_ball(m, {}, 64);
    REQUIRE(ball.width == 64);
    CHECK(ball.rgba[3] == 0);
    const std::size_t mid = (32 * 64 + 32) * 4;
    CHECK(ball.rgba[mid + 3] == 255);
    CHECK(ball.rgba[mid] > ball.rgba[mid + 1]);
    CHECK(materials::baked_file("Materials/A.oemat.toml", materials::Part::Surface) ==
          "Materials/A.oemat.baked/surface.dds");
}

TEST_CASE("a seamless material's edges meet") {
    model::Image ramp{64, 64, {}};
    for (int i = 0; i < 64 * 64; ++i) {
        const auto v = static_cast<std::uint8_t>((i % 64) * 4);
        ramp.rgba.insert(ramp.rgba.end(), {v, v, v, 255});
    }
    Files f;
    f.all["c.png"] = codec::image::write_png(ramp).value();
    model::SurfaceMaterial m;
    m.base_color = {"c.png", 0};
    const auto step = [&] {
        const auto set = materials::convert(m, f.reader(), {}, 4096, 0, false);
        REQUIRE(set);
        const std::size_t row = 32 * 64 * 4;
        return std::abs(set->color->data[row] - set->color->data[row + 63 * 4]);
    };
    CHECK(step() > 200);
    m.seamless = true;
    CHECK(step() < 12);
}
