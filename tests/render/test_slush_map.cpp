// The slush map: tracks fill where vehicles drive and fade (oe/render/slush_map.hpp).
#include "oe/render/slush_map.hpp"
#include "oe/render/water_mask.hpp"

#include <doctest/doctest.h>
#include <limits>

using namespace oe::render;

TEST_CASE("slush: wheel paths stay distinct across tile boundaries and bends") {
    SlushMap map;
    map.init(-384, -384, 768, 768);
    CHECK(map.width() == 128);
    CHECK_FALSE(map.any());
    for (float y : {-45.0f, 45.0f}) {
        map.track(-110, y, 100, y, 22);
        map.track(100, y, 180, y + 80, 22);
        for (int x = -100; x <= 100; ++x) {
            CHECK(map.at(static_cast<float>(x), y) > 200);
            CHECK(map.at(static_cast<float>(x), 0) == 0);
        }
        CHECK(map.at(140, y + 40) > 200);
    }
    const auto revision = map.revision();
    map.track(100, 45, -110, 45, 22);
    CHECK(map.revision() == revision);
}

TEST_CASE("slush: idle wheels, teleports and invalid coordinates leave no tracks") {
    SlushMap map;
    map.track(10, 10, 20, 20, 20);
    map.init(0, 0, 100000, 100000);
    CHECK(map.width() == 4096);
    map.track(50, 50, 50, 50, 20);
    map.track(50, 50, 1000, 50, 20);
    map.track(-100, -100, -200, -100, 20);
    map.track(50, 50, std::numeric_limits<float>::quiet_NaN(), 50, 20);
    CHECK_FALSE(map.any());
    CHECK(map.revision() == 0);
}

TEST_CASE("slush: only driven tiles get storage and fading retires them") {
    SlushMap map;
    map.init(0, 0, 768, 768);
    map.track(60, 63, 180, 63, 20);
    REQUIRE(map.tiles().size() == 4);
    CHECK(map.tiles()[0].pixels != nullptr);
    CHECK(map.tiles()[1].pixels == nullptr);
    const auto revision = map.revision();
    map.fade(0.01f);
    CHECK(map.revision() == revision);
    map.fade(119.99f);
    CHECK(map.at(99, 63) == 127);
    map.fade(121);
    CHECK_FALSE(map.any());
    CHECK(map.tiles()[0].pixels == nullptr);
    CHECK(map.tiles()[0].revision > revision);
    CHECK(map.at(99, 63) == 0);
}

TEST_CASE("water mask: the area grid's water, over the terrain's rectangle") {
    oe::model::Map map;
    map.terrain.width = 65;
    map.terrain.height = 65;
    map.terrain.spacing = 64;
    map.terrain.origin = {-2048, -2048};
    CHECK_FALSE(build_water_mask(map)); // no area grid
    map.cell_grid.assign(256 * 256, 254);
    CHECK_FALSE(build_water_mask(map)); // no water in it
    for (std::size_t r = 100; r < 110; ++r) {
        for (std::size_t c = 0; c < 256; ++c) {
            map.cell_grid[r * 256 + c] = 253; // a river across the map
        }
    }
    map.cell_grid[5] = 255; // outside the play area is not water
    const auto mask = build_water_mask(map);
    REQUIRE(mask);
    CHECK(mask->width == 256);
    CHECK(mask->height == 256);
    CHECK(mask->origin_x == doctest::Approx(-2048.0f));
    CHECK(mask->size_x == doctest::Approx(4096.0f));
    CHECK(mask->bytes[105 * 256 + 7] == 255);
    CHECK(mask->bytes[50 * 256 + 7] == 0);
    CHECK(mask->bytes[5] == 0);
}
