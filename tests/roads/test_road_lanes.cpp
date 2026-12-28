// Single lanes: from a lane of one road to a lane of another, without whole roads meeting.
#include "road_test_maps.hpp"

#include "oe/model/map.hpp"
#include "oe/roads/expand.hpp"
#include "oe/roads/preview.hpp"

#include <algorithm>
#include <cmath>
#include <set>

using namespace oe;
using namespace oe::roads;
using model::ApproachRule;

namespace {

RoadStyle one_way_style(int lanes) {
    RoadStyle s = test::style();
    model::RoadLane lane;
    lane.width = 3.5f;
    lane.direction = 1;
    s.lanes.assign(static_cast<std::size_t>(lanes), lane);
    return s;
}

LanePlace place(const RoadNetwork& roads, Vec2 at) {
    const Layout l = lay_out(roads, test::flat);
    std::optional<LanePlace> best;
    float far = 1e30f;
    for (const SegmentShape& shape : l.segments) {
        const auto near = shape.line.nearest(at);
        const auto p = lane_place(roads, l, shape.id, near.s, near.side);
        if (p && distance(p->point, at) < far) {
            far = distance(p->point, at);
            best = p;
        }
    }
    REQUIRE(best);
    return *best;
}

// The big road runs east along y = 0 with three lanes; a slip road of one lane from (-6000, -3000) runs into its
// right one.
struct SlipRoad {
    RoadNetwork roads;
    Drawn lane;
};
SlipRoad slip_road() {
    SlipRoad out;
    test::stroke(out.roads, {-8000, 0}, {8000, 0}, one_way_style(3));
    LaneDraw d;
    d.to = place(out.roads, {1000, -175});
    d.points = {{{-6000, -3000}, 0}, {{-2500, -1200}, 0}, {d.to->point, 0}};
    d.style = one_way_style(1);
    const auto made = draw(out.roads, d);
    REQUIRE_MESSAGE(made.ok(), (made ? std::string{} : made.error().message));
    out.lane = *made;
    return out;
}

// How far the lane's end lies from the middle of the lane it hangs on.
float off(const RoadNetwork& roads, std::uint32_t node) {
    for (const auto& l : roads.node(node)->links) {
        if (!holds_a_lane(roads, l, node)) continue;
        const model::RoadSegment *a = roads.segment(l.from), *b = roads.segment(l.to);
        const bool first = (a->a == node && a->end_a.on) || (a->b == node && a->end_b.on);
        const auto &single = first ? *a : *b, &road = first ? *b : *a;
        const std::uint32_t strip = first ? l.to_lane : l.from_lane;
        const Curve c = curve_of(roads, single), r = curve_of(roads, road);
        const Vec2 end = single.a == node ? c.p0 : c.p3;
        const bool at_a = road.a == node;
        const Vec2 along = r.tangent(at_a ? 0.0f : 1.0f);
        return distance(end, (at_a ? r.p0 : r.p3) + right_of(along) * Section::of(road.lanes).middle(strip));
    }
    return 1e30f;
}

void open_ends(RoadNetwork& roads) {
    for (auto& n : roads.nodes) {
        if (segments_at(roads, n.id).size() != 1) continue;
        n.gate.on = true;
        n.gate.cars = {{"car", 1}};
    }
}

} // namespace

TEST_CASE("roads: a single lane runs into one lane of a road and leaves the road whole") {
    const SlipRoad s = slip_road();
    CHECK(off(s.roads, s.lane.last) < 1);
    const Layout l = lay_out(s.roads, test::flat);
    const Junction& j = *l.junction(s.lane.last);
    CHECK(j.arms.size() == 3);
    CHECK_FALSE(j.real());
    CHECK(j.merges);
    for (const Arm& a : j.arms) {
        CHECK(a.trim < 1); // nothing is cut out of the road
        if (a.single) CHECK(a.rule == ApproachRule::Yield);
        if (!a.single && a.lanes_in) CHECK(a.rule == ApproachRule::Priority);
    }
    // Its lane goes to the right lane only, and each lane of the road goes straight on.
    int ways = 0;
    for (const LaneRun& way : l.lanes) {
        if (way.segment || way.from == kNone || way.to == kNone || way.from_junction != l.junction_of.at(s.lane.last)) continue;
        ++ways;
        if (l.lanes[way.from].segment == s.lane.segments.back()) CHECK(l.lanes[way.to].strip == 2);
        else CHECK(l.lanes[way.from].strip == l.lanes[way.to].strip);
    }
    CHECK(ways == 4);
}

TEST_CASE("roads: a lane leaves a road from the middle of a lane and comes back into another") {
    RoadNetwork roads;
    test::stroke(roads, {-8000, 0}, {8000, 0}, one_way_style(3));
    LaneDraw d;
    d.from = place(roads, {-4000, -175});
    d.to = place(roads, {4000, 0});
    d.points = {{d.from->point, 0}, {{0, -1500}, 0}, {d.to->point, 0}};
    const auto made = draw(roads, d);
    REQUIRE_MESSAGE(made.ok(), (made ? std::string{} : made.error().message));
    CHECK(roads.segments.size() == 5);
    CHECK(off(roads, made->first) < 1);
    CHECK(off(roads, made->last) < 1);
    const Layout l = lay_out(roads, test::flat);
    // Where it leaves, the traffic has the choice; nobody has to give way.
    const std::uint32_t at = l.junction_of.at(made->first);
    CHECK_FALSE(l.junctions[at].ruled());
    std::size_t ways = 0;
    for (const LaneRun& way : l.lanes) ways += !way.segment && way.from != kNone && way.to != kNone && way.from_junction == at;
    CHECK(ways == 4);
}

TEST_CASE("roads: a single lane drawn against the traffic is driven with it") {
    RoadNetwork roads;
    test::stroke(roads, {-8000, 0}, {8000, 0}, one_way_style(3));
    LaneDraw d;
    d.from = place(roads, {4000, -175}); // begins where it will end
    d.to = place(roads, {-4000, -175});
    d.points = {{d.from->point, 0}, {{0, -1500}, 0}, {d.to->point, 0}};
    { // both are cut in the middle, so the way that bends less is taken
        RoadNetwork two = roads;
        const auto made = draw(two, d);
        REQUIRE_MESSAGE(made.ok(), (made ? std::string{} : made.error().message));
        CHECK(two.segment(made->segments.front())->lanes.front().direction == -1);
        CHECK(off(two, made->first) < 1);
        CHECK(off(two, made->last) < 1);
    }
    // From the start of a road backwards: what is drawn arrives there.
    LaneDraw back;
    back.from = place(roads, {-8000, -175});
    REQUIRE(back.from->node != 0);
    back.points = {{back.from->point, 0}, {{-12000, -1500}, 0}};
    const auto made = draw(roads, back);
    REQUIRE_MESSAGE(made.ok(), (made ? std::string{} : made.error().message));
    CHECK(roads.segment(made->segments.front())->lanes.front().direction == -1);
    CHECK(off(roads, made->first) < 1);
}

TEST_CASE("roads: a single lane stays on its lane when the road changes") {
    SlipRoad s = slip_road();
    const std::uint32_t node = s.lane.last;
    const auto road_in = [&] {
        for (const auto id : segments_at(s.roads, node)) {
            if (id != s.lane.segments.back()) return id;
        }
        return 0u;
    };
    SUBCASE("moved") {
        move_node(s.roads, node, {1500, 600});
    }
    SUBCASE("wider") {
        for (const auto id : segments_at(s.roads, node)) {
            if (id == s.lane.segments.back()) continue;
            auto lanes = s.roads.segment(id)->lanes;
            lanes.back().width = 6;
            set_lanes(s.roads, id, lanes);
        }
    }
    SUBCASE("a lane more on the left") {
        for (const auto id : segments_at(s.roads, node)) {
            if (id == s.lane.segments.back()) continue;
            auto lanes = s.roads.segment(id)->lanes;
            lanes.insert(lanes.begin(), lanes.front());
            set_lanes(s.roads, id, lanes);
        }
    }
    SUBCASE("cut elsewhere") {
        split(s.roads, road_in(), 0.5f, true);
    }
    SUBCASE("the single lane is cut") {
        split(s.roads, s.lane.segments.back(), 0.5f, true);
    }
    hold_lanes(s.roads);
    tidy(s.roads);
    CHECK(off(s.roads, node) < 1);
}

TEST_CASE("roads: a single lane outlives the road it hung on") {
    SlipRoad s = slip_road();
    const Vec2 end = curve_of(s.roads, *s.roads.segment(s.lane.segments.back())).p3;
    std::vector<std::uint32_t> road;
    for (const auto id : segments_at(s.roads, s.lane.last)) {
        if (id != s.lane.segments.back()) road.push_back(id);
    }
    for (const auto id : road) remove_segment(s.roads, id);
    tidy(s.roads);
    const auto* left = s.roads.segment(s.lane.segments.back());
    REQUIRE(left);
    CHECK_FALSE(left->end_b.on);
    CHECK(distance(curve_of(s.roads, *left).p3, end) < 1);
}

TEST_CASE("roads: lanes that face each other are refused and nothing changes") {
    RoadNetwork roads;
    test::stroke(roads, {-8000, 0}, {-2000, 0}, one_way_style(2));
    test::stroke(roads, {8000, 0}, {2000, 0}, one_way_style(2));
    const RoadNetwork before = roads;
    LaneDraw d;
    d.from = place(roads, {-2000, 90});
    d.to = place(roads, {2000, 90});
    d.points = {{d.from->point, 0}, {d.to->point, 0}};
    CHECK_FALSE(draw(roads, d).ok());
    CHECK(roads == before);
}

TEST_CASE("road preview: traffic merges from a single lane and nobody is locked") {
    SlipRoad s = slip_road();
    open_ends(s.roads);
    const Layout l = lay_out(s.roads, test::flat);
    for (const float density : {9.0f, 16.0f}) {
        CAPTURE(density);
        Preview preview(s.roads, l, density);
        std::set<std::uint32_t> joined;
        float longest = 0;
        int touching = 0;
        for (int i = 0; i < 15 * 200; ++i) {
            preview.step(1.0f / 15);
            for (const auto& v : preview.vehicles()) {
                longest = std::max(longest, v.waited);
                if (l.lanes[v.lane].segment == s.lane.segments.back()) joined.insert(v.id);
                for (const auto& o : preview.vehicles()) {
                    touching += o.id > v.id && std::hypot(o.position.x - v.position.x, o.position.y - v.position.y) < 50;
                }
            }
        }
        CHECK(joined.size() >= 5);
        CHECK(longest < 60);
        CHECK(touching == 0);
    }
}

TEST_CASE("road expansion: a merge is a junction for the game, with a stop line for who joins") {
    model::Map map;
    map.terrain = {129, 129, 128, {-8192, -8192}, std::vector<float>(129 * 129)};
    const SlipRoad s = slip_road();
    map.roads = s.roads;
    expand(map);
    REQUIRE(map.road_junctions.size() == 1);
    const auto& j = map.road_junctions.front();
    CHECK(j.control == model::JunctionControl::Priority);
    CHECK(std::count_if(j.arms.begin(), j.arms.end(), [](const auto& a) { return a.rule == ApproachRule::Yield; }) == 1);
}

// What was traced as a road of one lane is taken on from its open end.
TEST_CASE("roads: the open end of a one-lane road connects to a lane, and traffic takes it") {
    RoadNetwork roads;
    test::stroke(roads, {-8000, 0}, {8000, 0}, one_way_style(3));
    const auto slip = test::stroke(roads, {-7000, -3000}, {-3000, -1500}, one_way_style(1));
    LaneDraw d;
    d.from = place(roads, {-3000, -1500});
    REQUIRE(d.from->node == slip.last);
    d.to = place(roads, {1000, -175});
    d.points = {{d.from->point, 0}, {d.to->point, 0}};
    const auto made = draw(roads, d);
    REQUIRE_MESSAGE(made.ok(), (made ? std::string{} : made.error().message));
    open_ends(roads);
    const Layout l = lay_out(roads, test::flat);
    Preview preview(roads, l, 12);
    std::set<std::uint32_t> before, after;
    for (int i = 0; i < 15 * 180; ++i) {
        preview.step(1.0f / 15);
        for (const auto& v : preview.vehicles()) {
            if (l.lanes[v.lane].segment == slip.segments.front()) before.insert(v.id);
            if (v.position.x > 1500 && before.contains(v.id)) after.insert(v.id);
        }
    }
    CHECK(after.size() >= 4);
}

namespace {

// Traced with the draw tool from `a` to the lane at `b`.
struct Traced {
    Draw stroke;
    std::optional<roads::Slip> slip;
};
Traced trace(const RoadNetwork& roads, Vec2 a, Vec2 b, const RoadStyle& style) {
    SnapOptions options;
    options.angle = options.guides = false;
    Traced out;
    out.stroke.from = snap(roads, a, options);
    out.stroke.to = snap(roads, b, options);
    out.stroke.curve = straight(out.stroke.from.point, out.stroke.to.point);
    out.stroke.style = style;
    const auto lane = [&](const Snap& at, Vec2 p) {
        return at.node || at.segment ? std::optional(place(roads, p)) : std::nullopt;
    };
    out.slip = roads::slip(roads, out.stroke, lane(out.stroke.from, a), lane(out.stroke.to, b));
    return out;
}

} // namespace

TEST_CASE("roads: a lane traced onto a road at a low angle merges and does not cut it open") {
    for (const bool leaves : {false, true}) {
        RoadNetwork roads;
        test::stroke(roads, {-8000, 0}, {8000, 0}, one_way_style(3));
        RoadStyle style = one_way_style(1);
        style.speed = 80;
        const Vec2 away = leaves ? Vec2{6000, -1500} : Vec2{-6000, -1500}, on{0, -175};
        const Traced t = leaves ? trace(roads, on, away, style) : trace(roads, away, on, style);
        REQUIRE(t.slip);
        const auto made = draw(roads, t.stroke, *t.slip);
        REQUIRE(made.ok());
        const std::uint32_t node = leaves ? made->first : made->last;
        CHECK(off(roads, node) < 1);
        CHECK(roads.segment(made->segments.front())->speed == 80);
        const Layout l = lay_out(roads, test::flat);
        CHECK_FALSE(l.junction(node)->real());
        for (const Arm& a : l.junction(node)->arms) CHECK(a.trim < 1);
        // The road is still one road, on both sides of the lane that hangs on it.
        const auto main = segment_near(roads, {-7000, 0}, 100);
        REQUIRE(main);
        CHECK(whole_road(roads, main->segment).size() == 2);
        CHECK(whole_road(roads, made->segments.front()).size() == 1);
    }
}

TEST_CASE("roads: a traced lane goes on from the last stretch into the lane it merges with") {
    RoadNetwork roads;
    test::stroke(roads, {-8000, 0}, {8000, 0}, one_way_style(3));
    const Drawn before = test::stroke(roads, {-7000, -4000}, {-5000, -1500}, one_way_style(1));
    const Traced t = trace(roads, {-5000, -1500}, {0, -175}, one_way_style(1));
    REQUIRE(t.slip);
    const auto made = draw(roads, t.stroke, *t.slip);
    REQUIRE(made.ok());
    CHECK(made->first == before.last);
    CHECK(segments_at(roads, before.last).size() == 2);
    CHECK(roads.nodes.size() == 5);
    CHECK(whole_road(roads, made->segments.front()).size() == 2);
}

TEST_CASE("roads: a lane that meets a road steeply, against its traffic or at its end is no slip road") {
    RoadNetwork roads;
    test::stroke(roads, {-8000, 0}, {8000, 0}, one_way_style(3));
    CHECK_FALSE(trace(roads, {-1000, -4000}, {0, -175}, one_way_style(1)).slip);
    CHECK_FALSE(trace(roads, {6000, -1500}, {0, -175}, one_way_style(1)).slip);
    CHECK_FALSE(trace(roads, {-6000, -1500}, {0, -175}, one_way_style(2)).slip);
    CHECK_FALSE(trace(roads, {8000, 0}, {12000, 200}, one_way_style(1)).slip);
}
