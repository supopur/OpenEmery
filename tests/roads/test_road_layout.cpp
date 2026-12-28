// Junctions, the ways through them, traffic routes, the preview, and what the game gets.
#include "road_test_maps.hpp"

#include "oe/model/map.hpp"
#include "oe/roads/expand.hpp"
#include "oe/roads/preview.hpp"
#include "oe/roads/routes.hpp"

#include <algorithm>
#include <cmath>

using namespace oe;
using namespace oe::roads;
using model::ApproachRule;
using model::JunctionControl;
using model::MapEntityKind;

namespace {

model::Map map_with(RoadNetwork roads) {
    model::Map map;
    map.terrain = {65, 65, 256, {-8192, -8192}, std::vector<float>(65 * 65)};
    map.roads = std::move(roads);
    return map;
}

void open_ends(RoadNetwork& roads) {
    for (auto& n : roads.nodes) {
        if (segments_at(roads, n.id).size() != 1) continue;
        n.gate.on = true;
        n.gate.cars = {{"car", 1}};
        n.gate.people = {{"person", 1}};
    }
}

std::size_t entities(const model::Map& map, MapEntityKind kind) {
    return static_cast<std::size_t>(std::count_if(map.entities.begin(), map.entities.end(),
                                                  [&](const auto& e) { return e.kind == kind; }));
}

} // namespace

TEST_CASE("road layout: a wider or added lane leaves the other direction and the centre line in place") {
    RoadStyle even = test::style();
    even.lanes.assign(2, model::RoadLane{});
    for (auto& l : even.lanes) l.kind = LaneKind::Car, l.width = 3.5f;
    even.lanes[0].direction = -1, even.lanes[1].direction = 1;
    RoadStyle wide = even, more = even;
    wide.lanes[0].width = 5;
    more.lanes.insert(more.lanes.begin(), model::RoadLane(even.lanes[0]));
    const Section e = Section::of(even.lanes), w = Section::of(wide.lanes), m = Section::of(more.lanes);
    CHECK(e.edges[1] == doctest::Approx(0));
    CHECK(w.edges[1] == doctest::Approx(0));
    CHECK(w.edges[2] == doctest::Approx(e.edges[2]));
    CHECK(w.edges[0] == doctest::Approx(-5 * kMetre));
    CHECK(m.edges[2] == doctest::Approx(0));
    CHECK(m.edges[3] == doctest::Approx(e.edges[2]));

    // One road after the other: the lane that did not change runs straight on.
    RoadNetwork roads;
    test::stroke(roads, {0, 0}, {3000, 0}, even);
    test::stroke(roads, {3000, 0}, {6000, 0}, wide);
    const Layout l = lay_out(roads, test::flat);
    int seen = 0;
    for (const LaneRun& run : l.lanes) {
        if (run.segment && run.strip != 1) continue;
        if (!run.segment && l.lanes[run.from].strip != 1) continue;
        ++seen;
        for (const auto& p : run.points) CHECK(std::abs(p.y) == doctest::Approx(e.middle(1)).epsilon(0.01));
    }
    CHECK(seen == 3);

    // Turned round it is the same road; a median lies on the line; one way: along the middle.
    Lanes back = wide.lanes;
    reverse(back);
    CHECK(Section::of(back).edges[1] == doctest::Approx(0));
    RoadStyle parted = wide;
    model::RoadLane median;
    median.kind = LaneKind::Median, median.width = 2, median.direction = 0;
    parted.lanes.insert(parted.lanes.begin() + 1, median);
    CHECK(Section::of(parted.lanes).middle(1) == doctest::Approx(0));
    for (auto& lane : wide.lanes) lane.direction = 1;
    CHECK(Section::of(wide.lanes).left() == doctest::Approx(-Section::of(wide.lanes).right()));
}

TEST_CASE("road layout: from every arm of a crossroads there is a way to every other") {
    const RoadNetwork roads = test::cross();
    const Layout layout = lay_out(roads, test::flat);
    const Junction& j = *layout.junction(test::middle_node(roads));
    REQUIRE(j.arms.size() == 4);
    bool reached[4][4] = {};
    for (const LaneRun& l : layout.lanes) {
        if (l.segment || l.from_junction == kNone || l.arm_from >= 4 || l.arm_to >= 4) continue;
        if (l.kind == LaneKind::Car && layout.junctions[l.from_junction].node == j.node) reached[l.arm_from][l.arm_to] = true;
    }
    for (int a = 0; a < 4; ++a) {
        for (int b = 0; b < 4; ++b) {
            CAPTURE(a);
            CAPTURE(b);
            if (a != b) CHECK(reached[a][b]);
        }
    }
}

TEST_CASE("road layout: lanes linked by hand go only where the links say") {
    RoadNetwork roads = test::cross();
    const auto node = test::middle_node(roads);
    const Layout before = lay_out(roads, test::flat);
    const auto way = std::find_if(before.lanes.begin(), before.lanes.end(), [&](const LaneRun& l) {
        return !l.segment && l.from != kNone && l.kind == LaneKind::Car && before.junctions[l.from_junction].node == node;
    });
    REQUIRE(way != before.lanes.end());
    const LaneRun &from = before.lanes[way->from], &to = before.lanes[way->to];
    roads.node(node)->links = {{from.segment, from.strip, to.segment, to.strip}};
    const Layout after = lay_out(roads, test::flat);
    const auto lane = after.lane(from.segment, from.strip);
    REQUIRE(lane != kNone);
    REQUIRE(after.lanes[lane].next.size() == 1);
    const LaneRun& only = after.lanes[after.lanes[lane].next.front()];
    CHECK(after.lanes[only.to].segment == to.segment);
    CHECK(after.lanes[only.to].strip == to.strip);
}

TEST_CASE("road layout: signs hold for their direction from where they stand") {
    RoadNetwork roads;
    const auto id = test::stroke(roads, {0, 0}, {8000, 0}).segments.front();
    auto& s = *roads.segment(id);
    s.speed = 50;
    s.signs = {{model::RoadSignKind::Speed, 0.5f, 1, 30}, {model::RoadSignKind::NoOvertaking, 0.25f, 1, 0}};
    CHECK(speed_at(s, 1, 0.4f) == 50);
    CHECK(speed_at(s, 1, 0.6f) == 30);
    CHECK(speed_at(s, -1, 0.6f) == 50);
    CHECK_FALSE(overtaking_at(s, 1, 0.5f));
    CHECK_FALSE(closed_to_traffic(s, 1));
    s.signs.push_back({model::RoadSignKind::NoEntry, 0, 1, 0});
    CHECK(closed_to_traffic(s, 1));
    CHECK_FALSE(closed_to_traffic(s, -1));
}

TEST_CASE("road expansion: streets, routes, stop lines and rules for the game") {
    RoadNetwork roads = test::cross();
    open_ends(roads);
    const auto node = test::middle_node(roads);
    roads.node(node)->control = JunctionControl::Signals;
    model::Map map = map_with(roads);
    expand(map);
    CHECK(entities(map, MapEntityKind::Street) == 4);
    CHECK(entities(map, MapEntityKind::Path) >= 12); // each end to the three others
    CHECK(entities(map, MapEntityKind::SpawnPoint) >= 12);
    REQUIRE(map.road_junctions.size() == 1);
    const auto& j = map.road_junctions.front();
    CHECK(j.node == node);
    CHECK(j.control == JunctionControl::Signals);
    CHECK(j.arms.size() == 4);
    CHECK(j.phases.size() == 4);
    CHECK(j.green.size() >= 2);
    for (const auto& a : j.arms) {
        CHECK(a.group >= 0);
        // The stop line lies in front of the junction, on the way in.
        CHECK((j.centre.x - a.stop.x) * a.inward.x + (j.centre.y - a.stop.y) * a.inward.y > 100);
    }
    std::size_t lines = 0;
    for (const auto& e : map.entities) lines += e.name == stop_line_name(node, lines);
    CHECK(lines == 4);
    for (const auto& e : map.entities) {
        if (e.kind != MapEntityKind::Path || !e.road) continue;
        CHECK(e.road->limits.size() == e.points.size() - 1);
        CHECK(e.road->passes.size() == e.points.size() - 1);
    }
    // Made anew, it is the same.
    model::Map again = map_with(roads);
    expand(again);
    CHECK(again.entities.size() == map.entities.size());
    CHECK(again.road_junctions == map.road_junctions);
}

TEST_CASE("road expansion: a map without roads stays as it is") {
    model::Map map = map_with({});
    expand(map);
    CHECK(map.entities.empty());
    CHECK(map.road_junctions.empty());
}

TEST_CASE("road expansion: routes keep to one-way streets") {
    RoadStyle single = test::style();
    set_one_way(single.lanes, true, 1);
    RoadNetwork roads;
    test::stroke(roads, {-4000, 0}, {4000, 0}, single);
    open_ends(roads);
    model::Map map = map_with(roads);
    expand(map);
    int driven = 0;
    for (const auto& e : map.entities) {
        if (e.kind != MapEntityKind::Path || !e.road) continue;
        ++driven;
        CHECK(e.points.front().x < e.points.back().x);
    }
    CHECK(driven == 1);
}

TEST_CASE("road expansion: keeping left puts the traffic on the left") {
    for (const bool left : {false, true}) {
        CAPTURE(left);
        RoadNetwork roads;
        test::stroke(roads, {-4000, 0}, {4000, 0});
        set_left_hand(roads, left);
        open_ends(roads);
        model::Map map = map_with(roads);
        expand(map);
        for (const auto& e : map.entities) {
            if (e.kind != MapEntityKind::Path || !e.road) continue;
            const bool east = e.points.back().x > e.points.front().x;
            const float right = east ? -e.points.front().y : e.points.front().y;
            CHECK((left ? right < -20 : right > 20));
        }
    }
}

TEST_CASE("road preview: traffic flows through a crossroads of every kind and stays apart") {
    for (const auto control : {JunctionControl::None, JunctionControl::RightHand, JunctionControl::Priority,
                               JunctionControl::AllWayStop, JunctionControl::Signals}) {
        CAPTURE(static_cast<int>(control));
        RoadNetwork roads = test::cross(test::style(), 8000);
        roads.node(test::middle_node(roads))->control = control;
        const Layout layout = lay_out(roads, test::flat);
        for (const float density : {9.0f, 14.0f, 17.0f, 20.0f}) { // each another course of events
            CAPTURE(density);
            Preview preview(roads, layout, density);
            if (density > 14) preview.set_fleet({{Preview::Kind::Car, 200}, {Preview::Kind::Bus, 600}, {Preview::Kind::Truck, 480}});
            float travelled = 0, longest = 0;
            for (int i = 0; i < 15 * 240; ++i) { // the last 200 of 240 seconds count
                preview.step(1.0f / 15);
                for (const auto& v : preview.vehicles()) longest = std::max(longest, v.waited);
                if (i < 15 * 40) continue;
                for (const auto& v : preview.vehicles()) travelled += v.speed / 15;
            }
            REQUIRE_FALSE(preview.vehicles().empty());
            const float mean = travelled / 200 / static_cast<float>(preview.vehicles().size());
            CHECK(mean > 1.5f * kMetre);
            CHECK(longest < 90); // nobody is locked for good
            for (const auto& v : preview.vehicles()) {
                CHECK(std::isfinite(v.position.x));
                for (const auto& o : preview.vehicles()) {
                    if (o.id <= v.id || o.lane != v.lane || std::abs(o.side - v.side) > 60) continue;
                    CHECK(std::abs(o.s - v.s) > std::min(o.length, v.length) * 0.5f);
                }
            }
        }
    }
}
