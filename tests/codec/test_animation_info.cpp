// Specs/animationinfo.xml: which person clips loop and which play once (docs/formats/vmo.md).
#include "oe/codec/legacy/units.hpp"
#include "oe/codec/legacy/vmo.hpp"

#include <doctest/doctest.h>

#include <string>

using namespace oe;

TEST_CASE("animation info: one-shot and looping person clips") {
    const std::string xml = R"(<?xml version="1.0" encoding="utf-8"?>
<animationinfo>
	<adultset>
		<animation name="idle" mode="1" speed="1.0" />
		<animation name="PutObj03_b" mode="0" speed="0.5" />
		<animation name="nomode" speed="-1" />
		<animation mode="0" />
	</adultset>
</animationinfo>)";
    const Bytes data(xml.begin(), xml.end());
    auto info = codec::legacy::read_clip_playback(data);
    REQUIRE(info.ok());
    CHECK(info->size() == 3);
    CHECK(info->at("idle").loop);
    CHECK_FALSE(info->at("putobj03_b").loop); // keyed in lower case
    CHECK(info->at("nomode").loop);
    CHECK(info->at("putobj03_b").speed == 0.5f);
    CHECK(info->at("nomode").speed == 1);

    const std::string bad = "<terrains/>";
    CHECK_FALSE(codec::legacy::read_clip_playback(Bytes(bad.begin(), bad.end())).ok());

    model::AnimationClip lift;
    lift.name = "putobj03_B";
    lift.key_times_ms = {0, 1000};
    lift.key_bounds.resize(2);
    lift.tracks.push_back({"anchor", {Mat4{}, Mat4{}}});
    const auto set = codec::legacy::write_vmo({{lift}}, codec::legacy::VmoVariant::Int32Bounds);
    REQUIRE(set);
    const auto read = [&](const std::string& path) -> std::optional<Bytes> {
        if (path == "mod:Specs/animationinfo.xml") return data;
        if (path == "mod:Models/Persons/adult_anim.vmo") return *set;
        return {};
    };
    const auto profiles = codec::legacy::equipment_profiles(read, {}, {});
    CHECK(profiles.actions.clip_seconds.at("putobj03_b") == 2);
    CHECK(profiles.jump_pad.lift == 2);
}
