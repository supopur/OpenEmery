// The slush map: tracks fill where vehicles drive and fade (oe/render/slush_map.hpp).
#include "oe/render/slush_map.hpp"
#include "oe/render/water_mask.hpp"

#include <doctest/doctest.h>

using namespace oe::render;

TEST_CASE("slush: a map covers the rectangle in texels of its size, within the side limit") {
    SlushMap map;
    map.init(-1000, -2000, 4000, 2000);
    CHECK(map.width() == 16);
    CHECK(map.height() == 8);
    CHECK(map.cell() == doctest::Approx(250.0f));
    SlushParams coarse;
    coarse.max_side = 8;
    map.init(0, 0, 4000, 2000, coarse);
    CHECK(map.width() == 8);
    CHECK(map.cell() == doctest::Approx(500.0f));
    map.init(0, 0, 0, 100);
    CHECK(map.empty());
    map.drive(0, 0, 500, 1.0f); // nothing to do, no crash
    CHECK(map.at(0, 0) == 0.0f);
}

TEST_CASE("slush: a vehicle driving leaves slush under and beside it, a slow or distant one none") {
    SlushMap map;
    map.init(0, 0, 4000, 4000);
    for (int i = 0; i < 40; ++i) {
        map.drive(1000, 1000, 400, 0.05f); // two seconds at full speed
    }
    CHECK(map.at(1000, 1000) > 0.9f);
    CHECK(map.at(1100, 1000) > 0.1f);  // beside it
    CHECK(map.at(1000, 2500) == 0.0f); // far away
    SlushMap slow;
    slow.init(0, 0, 4000, 4000);
    for (int i = 0; i < 100; ++i) {
        slow.drive(1000, 1000, 10, 0.05f); // creeping or standing
    }
    CHECK(slow.at(1000, 1000) == 0.0f);
    CHECK(map.at(-500, 1000) == 0.0f); // outside the map
}

TEST_CASE("slush: tracks fade back to nothing over minutes, the bytes follow and report a change") {
    SlushMap map;
    map.init(0, 0, 4000, 4000);
    map.drive(500, 500, 400, 2.0f);
    CHECK_FALSE(map.take_changed());
    map.fade(0.6f);
    CHECK(map.take_changed()); // the bytes were renewed
    CHECK(map.any());
    CHECK(map.data()[2 * map.width() + 2] > 200);
    CHECK_FALSE(map.take_changed());
    for (int i = 0; i < 60; ++i) {
        map.fade(5.0f); // 300 s
    }
    CHECK(map.at(500, 500) == 0.0f);
    CHECK_FALSE(map.any());
    CHECK(map.take_changed());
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
