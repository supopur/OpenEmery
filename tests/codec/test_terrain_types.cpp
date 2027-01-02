#include "oe/codec/legacy/terrain_types.hpp"

#include <doctest/doctest.h>

#include <string>

using namespace oe;

TEST_CASE("terrain types: classes and speed factors") {
    const std::string xml = R"(<?xml version="1.0" encoding="utf-8"?>
<terrains>
	<terrain name="Barricade">
		<car value="0.0" />
		<airplane value="1.0" />
	</terrain>
	<terrain name="Land">
		<car value="0.5" />
		<offroad value=1.0" />
		<Civilian value="1" />
		<hovercraft value="1" />
		<squad value="fast" />
	</terrain>
</terrains>)";
    auto types = codec::legacy::read_terrain_types(ByteView(reinterpret_cast<const std::uint8_t*>(xml.data()), xml.size()));
    REQUIRE(types.ok());
    REQUIRE(types->types.size() == 2);
    const auto* land = types->find("LAND");
    REQUIRE(land);
    CHECK(land->speed_of(model::MoverClass::Car) == doctest::Approx(0.5));
    CHECK(land->speed_of(model::MoverClass::Offroad) == doctest::Approx(1));
    CHECK(land->speed_of(model::MoverClass::Civilian) == doctest::Approx(1));
    CHECK(land->speed_of(model::MoverClass::Squad) == 0);  // not a number
    CHECK(land->speed_of(model::MoverClass::Truck) == 0);  // not listed
    CHECK(types->find("Barricade")->speed_of(model::MoverClass::Airplane) == doctest::Approx(1));
    CHECK_FALSE(types->find("Water"));

    const std::string bad = "<terrains><terrain";
    CHECK_FALSE(codec::legacy::read_terrain_types(ByteView(reinterpret_cast<const std::uint8_t*>(bad.data()), bad.size())).ok());
}
