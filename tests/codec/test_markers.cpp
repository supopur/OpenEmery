// Position marker files (.oemarkers.toml): the path beside an asset, a round trip and refused input.

#include "oe/codec/native/markers.hpp"

#include <doctest/doctest.h>

#include <string>

using namespace oe;
namespace native = oe::codec::native;

TEST_CASE("markers: the file is named after the asset") {
    CHECK(native::marker_path("mod:Prototypes\\Vehicles\\a.e4p") == "mod:Prototypes/Vehicles/a.oemarkers.toml");
    CHECK(native::marker_path("Maps/first/map.toml") == "Maps/first.oemarkers.toml");
    CHECK(native::marker_path("Maps.old/m01") == "Maps.old/m01.oemarkers.toml");
}

TEST_CASE("markers: what is written reads back the same") {
    native::Markers markers(2);
    markers[0].name = "Seat_1";
    markers[0].position = {1.5f, -2, 3};
    markers[0].yaw = 90;
    markers[1].name = "Locker \"left\"";
    markers[1].roll = 10;
    markers[1].tilt = -5;
    markers[1].scale = {2, 0.5f, 1.25f};
    markers[1].door = "door_l";
    markers[1].equipment = {{"hose", 2}, {"axe", 65535}};
    markers[1].hidden = markers[1].locked = true;
    const auto read = native::read_markers(native::write_markers(markers));
    REQUIRE(read.ok());
    CHECK(*read == markers);

    const auto empty = native::read_markers(native::write_markers({}));
    REQUIRE(empty.ok());
    CHECK(empty->empty());
}

TEST_CASE("markers: bad files are refused") {
    const auto refused = [](const std::string& rows) {
        return !native::read_markers("schema = 1\n" + rows).ok();
    };
    const std::string row = "[[marker]]\nname = \"a\"\nx = 0\ny = 0\nz = 0\nyaw = 0\n";
    CHECK_FALSE(refused(row));
    CHECK(refused(""));
    CHECK(refused(row + row)); // one name twice
    CHECK(refused("[[marker]]\nname = \"\"\nx = 0\ny = 0\nz = 0\nyaw = 0\n"));
    CHECK(refused("[[marker]]\nname = \"a\"\nx = 0\ny = 0\nz = 0\n")); // no yaw
    CHECK(refused(row + "scale_x = 0\n"));
    CHECK(refused(row + "hidden = 1\n"));
    CHECK(refused(row + "equipment = { hose = 0 }\n"));
    CHECK(refused(row + "equipment = { hose = 65536 }\n"));
    CHECK_FALSE(native::read_markers("schema = 2\nmarker = []\n").ok());
    CHECK_FALSE(native::read_markers(std::string(1024 * 1024 + 1, ' ')).ok());
}
