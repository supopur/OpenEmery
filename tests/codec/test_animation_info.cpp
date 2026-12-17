// Specs/animationinfo.xml: which person clips loop and which play once (docs/formats/vmo.md).
#include "oe/codec/legacy/units.hpp"

#include <doctest/doctest.h>

#include <string>

using namespace oe;

TEST_CASE("animation info: one-shot and looping person clips") {
    const std::string xml = R"(<?xml version="1.0" encoding="utf-8"?>
<animationinfo>
	<adultset>
		<animation name="idle" mode="1" speed="1.0" />
		<animation name="PutObj03_b" mode="0" speed="1.0" />
		<animation name="nomode" speed="1.0" />
		<animation mode="0" />
	</adultset>
</animationinfo>)";
    auto loops = codec::legacy::read_clip_loops(ByteView(reinterpret_cast<const std::uint8_t*>(xml.data()), xml.size()));
    REQUIRE(loops.ok());
    CHECK(loops->size() == 3);
    CHECK(loops->at("idle"));
    CHECK_FALSE(loops->at("putobj03_b")); // keyed in lower case
    CHECK(loops->at("nomode"));

    const std::string bad = "<terrains/>";
    CHECK_FALSE(codec::legacy::read_clip_loops(ByteView(reinterpret_cast<const std::uint8_t*>(bad.data()), bad.size())).ok());
}
