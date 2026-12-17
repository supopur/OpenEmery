// The slush map: tracks fill where vehicles drive and fade (oe/render/slush_map.hpp).
#include "oe/render/slush_map.hpp"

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
