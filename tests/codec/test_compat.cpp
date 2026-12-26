// OpenEmery/compat.toml (oe/codec/native/compat.hpp).
#include "oe/codec/native/compat.hpp"

#include <doctest/doctest.h>

#include <string>
#include <vector>

using namespace oe;
using codec::native::apply_compat;
using codec::native::built_in_compat;
using codec::native::built_in_compat_text;

TEST_CASE("compat rules: every field is read") {
    model::CompatRules r;
    const auto read = apply_compat(R"(
bridge_segment = "mod:segment.e4p"
bridge_segment_length = 200
bridge_segment_height = 12.5
deployed_jumppad = "mod:pad"
packed_jumppad = "mod:folded"
door_close_sound = "mod:door.wav"
[default_transports]
400 = 8
[max_open_events]
SomeEvent = 2
[lists]
names = ["a", "b"]
[squad]
engine = "e"
ambulance = "a"
helicopter = "h"
firefighter = "f"
paramedic = "p"
[[collapse]]
mission = "M"
trigger = "drum"
trigger_prototype = "drum_01"
victim = "man"
debris = "rock"
debris_prototype = "falling"
at_trigger_prototype = "part02"
)",
                                   r);
    REQUIRE(read);
    CHECK(read->empty());
    CHECK(r.bridge_segment == "mod:segment.e4p");
    CHECK(r.bridge_segment_length == 200);
    CHECK(r.bridge_segment_height == 12.5f);
    CHECK(r.deployed_jumppad == "mod:pad");
    CHECK(r.packed_jumppad == "mod:folded");
    CHECK(r.door_close_sound == "mod:door.wav");
    CHECK(r.default_transports.at(400) == 8);
    CHECK(r.max_open_events.at("SomeEvent") == 2);
    CHECK(r.lists.at("names") == std::vector<std::string>{"a", "b"});
    CHECK(r.squad.engine == "e");
    CHECK(r.squad.paramedic == "p");
    REQUIRE(r.collapses.size() == 1);
    CHECK(r.collapses[0].mission == "M");
    CHECK(r.collapses[0].trigger == "drum");
    CHECK(r.collapses[0].victim == "man");
    CHECK(r.collapses[0].debris_prototype == "falling");
    CHECK(r.collapses[0].at_trigger_prototype == "part02");
}

TEST_CASE("compat rules: bad values change nothing and are warned about, bad TOML fails") {
    model::CompatRules r;
    r.bridge_segment = "kept";
    r.lists["names"] = {"a"};
    r.collapses.push_back({"M", "drum", "", "", "rock", "", ""});
    const auto read = apply_compat(R"(
bridge_segment = 5
bridge_segment_length = -1
lists = 3
collapse = 3
[default_transports]
truck = 4
400 = -2
401 = "many"
402 = 1
)",
                                   r);
    REQUIRE(read);
    CHECK(read->size() == 7);
    CHECK(r.bridge_segment == "kept");
    CHECK(r.bridge_segment_length == 0);
    CHECK(r.lists.at("names") == std::vector<std::string>{"a"});
    CHECK(r.collapses.size() == 1);
    CHECK(r.default_transports.size() == 1);
    CHECK(r.default_transports.at(402) == 1);

    const auto collapses = apply_compat(R"(collapse = [1, { mission = "M" }])", r);
    REQUIRE(collapses);
    CHECK(collapses->size() == 2);
    CHECK(r.collapses.empty()); // the list it sets replaces the one below

    CHECK_FALSE(apply_compat("bridge_segment = ", r).ok());
    CHECK_FALSE(apply_compat(std::string(300 * 1024, '#'), r).ok());
    CHECK(r.bridge_segment == "kept");
}

TEST_CASE("compat rules: a file lies over the rules below it key by key") {
    model::CompatRules r = built_in_compat();
    const model::CompatRules& below = built_in_compat();
    CHECK_FALSE(below.deployed_jumppad.empty());
    const auto read = apply_compat(R"(
door_close_sound = "mod:other.wav"
[default_transports]
401 = 2
[lists]
person_scout_prototypes = []
my_list = ["x"]
[squad]
engine = "mine"
)",
                                   r);
    REQUIRE(read);
    CHECK(read->empty());
    CHECK(r.door_close_sound == "mod:other.wav");
    CHECK(r.bridge_segment == below.bridge_segment);
    CHECK(r.default_transports.at(400) == below.default_transports.at(400));
    CHECK(r.default_transports.at(401) == 2);
    CHECK(r.lists.at("person_scout_prototypes").empty());
    CHECK(r.lists.at("my_list") == std::vector<std::string>{"x"});
    CHECK(r.lists.at("campaign_sirens") == below.lists.at("campaign_sirens"));
    CHECK(r.squad.engine == "mine");
    CHECK(r.squad.ambulance == below.squad.ambulance);
    CHECK(r.collapses.size() == below.collapses.size());
}

TEST_CASE("compat rules: the built-in file reads without a warning") {
    model::CompatRules r;
    const auto read = apply_compat(built_in_compat_text(), r);
    REQUIRE(read);
    CHECK(read->empty());
    CHECK_FALSE(r.bridge_segment.empty());
    CHECK_FALSE(r.door_close_sound.empty());
    CHECK(r.bridge_segment_length > 0);
    CHECK_FALSE(r.default_transports.empty());
    CHECK_FALSE(r.collapses.empty());
    CHECK_FALSE(r.squad.paramedic.empty());
    CHECK(r.lists.at("campaign_voice_banks").size() == 4);
}
