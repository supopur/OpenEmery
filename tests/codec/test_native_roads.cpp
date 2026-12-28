// network/roads.toml of the native map.
#include "oe/codec/native/map.hpp"

#include <doctest/doctest.h>

using namespace oe;
using codec::native::FileSet;
using codec::native::NativeMap;

namespace {

model::RoadNetwork network() {
    model::RoadNetwork r;
    r.left_hand = true;
    model::RoadNode a, b;
    a.id = 1;
    a.position = {-100.5f, 0.1f};
    a.lift = 4;
    b.id = 2;
    b.position = {4000, 25};
    b.corner = 6.5f;
    b.control = model::JunctionControl::Signals;
    b.walk_signals = model::Choice::Off;
    b.approaches = {{3, model::ApproachRule::Stop, model::Choice::On, 22, 1}};
    b.links = {{3, 1, 0, 0}, {3, 2, 3, 1}};
    b.gate.on = true;
    b.gate.interval = 7;
    b.gate.cars = {{"mod:Prototypes/Vehicles/a.e4p", 2.5f}, {"mod:Prototypes/Vehicles/b.e4p", 1}};
    b.gate.people = {{"mod:Prototypes/Persons/c.e4p", 1}};
    model::RoadSegment s;
    s.id = 3;
    s.a = 1;
    s.b = 2;
    s.handle_a = {1200, 300};
    s.handle_b = {2600, -300};
    s.end_b = {true, {12.5f, -80}};
    s.name = "High \"Street\"";
    s.speed = 70;
    s.surface = model::RoadSurface::Cobble;
    s.overtaking = model::Choice::Off;
    model::RoadLane left, right;
    left.kind = model::LaneKind::Bus;
    left.width = 3.25f;
    left.direction = 1;
    left.turns = model::kTurnLeft | model::kTurnStraight;
    left.line = model::LaneLine::Solid;
    right.kind = model::LaneKind::Car;
    right.width = 3;
    right.direction = -1;
    s.lanes = {left, right};
    s.signs = {{model::RoadSignKind::Speed, 0.25f, 1, 30}, {model::RoadSignKind::NoEntry, 0, -1, 30}};
    r.nodes = {a, b};
    r.segments = {s};
    return r;
}

} // namespace

TEST_CASE("native roads: a network reads back the same, in the same bytes") {
    NativeMap map;
    map.map.terrain = {3, 3, 50, {0, 0}, std::vector<float>(9)};
    map.map.roads = network();
    const auto files = codec::native::write_map(map);
    REQUIRE(files.ok());
    REQUIRE(files->contains("network/roads.toml"));
    const auto back = codec::native::read_map(*files);
    REQUIRE_MESSAGE(back.ok(), (back ? std::string{} : back.error().message));
    CHECK(back->map.roads == map.map.roads);
    const auto again = codec::native::write_map(*back);
    REQUIRE(again.ok());
    CHECK(again->at("network/roads.toml") == files->at("network/roads.toml"));
}

TEST_CASE("native roads: a map without roads has no file for them") {
    NativeMap map;
    map.map.terrain = {3, 3, 50, {0, 0}, std::vector<float>(9)};
    const auto files = codec::native::write_map(map);
    REQUIRE(files.ok());
    CHECK_FALSE(files->contains("network/roads.toml"));
}

TEST_CASE("native roads: a segment to a node that is not there is an error, not a crash") {
    NativeMap map;
    map.map.terrain = {3, 3, 50, {0, 0}, std::vector<float>(9)};
    map.map.roads = network();
    auto files = codec::native::write_map(map);
    REQUIRE(files.ok());
    Bytes& bytes = files->at("network/roads.toml");
    std::string text(bytes.begin(), bytes.end());
    const auto at = text.find("b = 2");
    REQUIRE(at != std::string::npos);
    text.replace(at, 5, "b = 9");
    bytes.assign(text.begin(), text.end());
    CHECK_FALSE(codec::native::read_map(*files).ok());
}
