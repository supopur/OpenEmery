#include "oe/render/texture_decode.hpp"
#include "oe/render/ray_scene.hpp"
#include "oe/model/map.hpp"
#include "oe/render/math.hpp"
#include "oe/render/mesh.hpp"
#include "oe/render/ray_ao.hpp"

#include <doctest/doctest.h>

#include <vector>
#include <algorithm>
#include <limits>

using namespace oe;
using namespace oe::render;

TEST_CASE("sky occlusion bakes by tiles and again where the scenery changes") {
    const model::Heightfield terrain{2, 2, 511, {-100, 50}, {10, 10, 10, 10}};
    RayOcclusion grid;
    CHECK_FALSE(grid.reset(terrain, 32));
    CHECK(grid.empty());
    REQUIRE(grid.reset(terrain, 256));
    CHECK(grid.side() == 64);
    CHECK(grid.origin().x == -100);
    CHECK(grid.cells().front().x == 10);
    CHECK(grid.dirty_tiles() == 4);
    float hit = -1;
    const RayDistances distances = [&](std::span<const Vec3> origins, std::span<const Vec3> directions, float,
                                       std::span<float> out) {
        CHECK(origins.size() == directions.size());
        CHECK(origins.front().z > 10);
        std::fill(out.begin(), out.end(), hit);
        return true;
    };
    REQUIRE(grid.bake(1, {}, distances));
    CHECK(grid.dirty_tiles() == 3);
    REQUIRE(grid.bake(8, {}, distances));
    CHECK(grid.dirty_tiles() == 0);
    CHECK(grid.cells()[100].y == 0);
    std::vector<RayStaticItem> items{{7, {0, 0, 0, 10}}};
    grid.set_statics(items);
    CHECK(grid.dirty_tiles() == 4);
    hit = 240; // the falloff distance counts half
    REQUIRE(grid.bake(4, {}, distances));
    CHECK(grid.cells()[100].y == doctest::Approx(0.5f));
    items = {{7, {0, 0, 0, 10}}};
    grid.set_statics(items);
    CHECK(grid.dirty_tiles() == 0);
}

TEST_CASE("cut-outs read the alpha of RGBA and BC3 textures") {
    const model::Texture rgba{model::PixelFormat::Rgba8, 2, 1,
                              std::vector<std::uint8_t>{0, 0, 0, 0, 0, 0, 0, 255}};
    CHECK(ray_texel_alpha(rgba, {0.25f, 0.5f}) == 0.0f);
    CHECK(ray_texel_alpha(rgba, {0.75f, 0.5f}) == 1.0f);
    model::Texture bc3{model::PixelFormat::Bc3, 4, 4, std::vector<std::uint8_t>(16, 0)};
    bc3.data.edit()[0] = 255; // alpha0; every texel takes it
    CHECK(ray_texel_alpha(bc3, {0.5f, 0.5f}) == 1.0f);
}

TEST_CASE("reflection texels wrap negative UVs, select the BC block and reject truncated levels") {
    model::Texture texture{model::PixelFormat::Bc1, 8, 4,
                           std::vector<std::uint8_t>{0, 248, 0, 0, 0, 0, 0, 0, 224, 7, 0, 0, 0, 0, 0, 0}};
    const auto image = decode_texture(texture);
    const auto green = ray_texel(texture, {-0.25f, 1.0f});
    REQUIRE(green);
    CHECK(green->y == 1);
    CHECK(green->x == 0);
    CHECK(green == ray_texel(image, {0.75f, 0.0f}));
    const auto red = ray_texel(texture, {0, 0});
    REQUIRE(red);
    CHECK(red->x == 1);
    texture.data.edit().pop_back();
    CHECK_FALSE(ray_texel(texture, {0.75f, 0}));
    CHECK_FALSE(ray_texel(image, {std::numeric_limits<float>::quiet_NaN(), 0}));
}

TEST_CASE("camera rays recover visible points and orient back faces towards the eye") {
    const Vec3 eye{0, 0, 10};
    const auto projection = perspective_reverse_z(1.0f, 2.0f, 0.1f);
    const auto ray = camera_ray(Mat4{}, projection, eye, {0.5f, 0.5f});
    const auto hit = ray_surface(ray, {-5, -5, 0}, {0, 5, 0}, {5, -5, 0});
    CHECK(hit.distance == doctest::Approx(10));
    CHECK(hit.normal.z == doctest::Approx(1));
    CHECK(hit.point.z == doctest::Approx(0));
    const auto corner = camera_ray(Mat4{}, projection, eye, {1, 0});
    CHECK(corner.direction.y > 0);
    CHECK(corner.direction.x == doctest::Approx(2 * corner.direction.y));
}

TEST_CASE("ray geometry follows blended bone poses and retains unweighted vertices") {
    SkinnedVertex v{};
    v.influence[0] = {1, 0, 0, 0};
    CHECK(ray_vertex(v, {}).x == 1);
    v.influence[0].w = 0.25f;
    v.influence[1] = {1, 0, 0, 0.75f};
    v.bones[1] = 1;
    const float palette[] = {1, 0, 0, 4, 0, 1, 0, 0, 0, 0, 1, 0,
                             1, 0, 0, 8, 0, 1, 0, 0, 0, 0, 1, 0};
    CHECK(ray_vertex(v, palette).x == doctest::Approx(8));
}
