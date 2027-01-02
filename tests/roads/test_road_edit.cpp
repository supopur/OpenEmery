// Editing a road network: what the tools of oe-editor do to it.
#include "road_test_maps.hpp"

#include <cmath>

using namespace oe;
using namespace oe::roads;
using model::LaneKind;

TEST_CASE("roads: a road drawn across another makes a junction") {
    RoadNetwork roads;
    test::stroke(roads, {-4000, 0}, {4000, 0});
    CHECK(roads.segments.size() == 1);
    const Drawn second = test::stroke(roads, {0, -4000}, {0, 4000});
    CHECK(second.junctions == 1);
    CHECK(roads.segments.size() == 4);
    CHECK(roads.nodes.size() == 5);
    CHECK(segments_at(roads, test::middle_node(roads)).size() == 4);
}

TEST_CASE("roads: a road drawn from the side of another splits it") {
    RoadNetwork roads;
    test::stroke(roads, {-4000, 0}, {4000, 0});
    test::stroke(roads, {1000, 20}, {1000, 4000});
    CHECK(roads.segments.size() == 3);
    CHECK(segments_at(roads, node_near(roads, {1000, 0}, 100)).size() == 3);
}

TEST_CASE("roads: a bridge passes over without a junction") {
    RoadNetwork roads;
    test::stroke(roads, {-4000, 0}, {4000, 0});
    const Drawn bridge = test::stroke(roads, {0, -4000}, {0, 4000}, test::style(), 8);
    CHECK(bridge.junctions == 0);
    CHECK(roads.segments.size() == 2);
}

TEST_CASE("roads: an overlapping deck node does not hide the underpass when snapping") {
    RoadNetwork roads;
    const auto under = test::stroke(roads, {-1500, 0}, {1500, 0});
    const auto bridge = test::stroke(roads, {0, -1500}, {0, 1500}, test::style(), 6);
    const auto deck = split(roads, bridge.segments.front(), 0.5f, true, test::flat);
    REQUIRE(deck != 0);
    const Vec2 pointer{0, 20}; // on the bridge centreline, just off the underpass centreline
    const Snap lower = snap(roads, pointer, {}, Vec2{1000, 1000}, {}, {test::flat, 0});
    CHECK(lower.kind == Snap::Kind::Segment);
    CHECK(lower.segment == under.segments.front());
    CHECK(snap(roads, pointer, {}, {}, {}, {test::flat, 6 * kMetre}).node == deck);
    CHECK(snap(roads, pointer, {}, {}, {}, {test::flat, 0, deck}).node == deck);
}

TEST_CASE("roads: bridge tracing follows a supported deck only from the upper approach") {
    // A six-metre cutting, with the road under the bridge a little off centre.
    const Ground ground = [](float x, float) { return std::abs(x) < 600 ? -200.0f : 100.0f; };
    const SurfaceHeight deck = [](Vec3 p) -> std::optional<float> {
        if (std::abs(p.y) > 200) return {};
        return 100.0f;
    };
    const Vec3 bank{-900, 0, 100};
    const Vec2 middle{0, 0};
    const float lift = deck_lift(bank, middle, ground, deck);
    REQUIRE(lift == doctest::Approx(6));
    CHECK(deck_lift({0, -900, -200}, middle, ground, deck) == 0);
    CHECK(deck_lift(bank, middle, ground, [](Vec3) { return std::nullopt; }) == 0);
    CHECK(deck_lift(bank, middle, ground, [](Vec3) { return 200.0f; }) == 0);
    CHECK(deck_lift(bank, middle, ground, [](Vec3 p) { return std::abs(p.y) < 20 ? 100.0f : -200.0f; }) == 0);
    CHECK(deck_lift(bank, middle, ground, [](Vec3 p) { return p.x > -100 ? 100.0f : -200.0f; }) == 0);

    RoadNetwork roads;
    Draw upper;
    upper.ground = ground;
    upper.curve = straight(flat(bank), middle);
    upper.style = test::style();
    upper.lift_to = lift;
    const auto under = test::stroke(roads, {-400, -1500}, {-400, 1500});
    const auto preview = stroke_shape(roads, upper);
    CHECK(height_at(preview, 500, {-400, 0}, ground) == doctest::Approx(100));
    CHECK(check(roads, upper).empty()); // no climb, although the lift changes by 6 m in 18 m
    Draw ramp = upper;
    ramp.ground = test::flat;
    CHECK(check(roads, ramp) == "Too steep");
    const auto made = draw(roads, upper);
    REQUIRE(made.ok());
    CHECK(made->junctions == 0);
    CHECK(roads.node(made->last)->lift == doctest::Approx(6));
    CHECK(roads.node(under.first)->lift == 0);
    CHECK(lay_out(roads, ground).loose.empty());
    // Inserting a point keeps the height of the deck, not half the end node's lift.
    const auto node = split(roads, made->segments.front(), 0.5f, true, ground);
    REQUIRE(roads.node(node));
    CHECK(roads.node(node)->lift == doctest::Approx(6));
}

TEST_CASE("roads: bridge tracing keeps a bank-to-bank span separate in either drawing order") {
    RoadNetwork roads;
    Draw across, below;
    across.ground = below.ground = [](float x, float) { return std::abs(x) < 600 ? 0.0f : 300.0f; };
    across.style = below.style = test::style();
    across.curve = straight({-1000, 0}, {1000, 0});
    below.curve = straight({-400, -1500}, {-400, 1500});
    const SurfaceHeight deck = [](Vec3) { return 300.0f; };
    SUBCASE("deck first") {
        find_deck(roads, across, deck);
        const auto first = draw(roads, across);
        REQUIRE(first.ok());
        CHECK(first->segments.size() == 2);
        find_deck(roads, below, deck);
        CHECK(below.deck_t == 0);
        const auto next = draw(roads, below);
        REQUIRE(next.ok());
        CHECK(next->junctions == 0);
    }
    SUBCASE("underpass first") {
        REQUIRE(draw(roads, below).ok());
        find_deck(roads, across, deck);
        const auto next = draw(roads, across);
        REQUIRE(next.ok());
        CHECK(next->junctions == 0);
    }
    SUBCASE("a depression alone or a single high object is not a bridge") {
        find_deck(roads, across, [](Vec3) { return 0.0f; });
        CHECK(across.deck_t == 0);
        find_deck(roads, across, [](Vec3 p) { return std::abs(p.x) < 100 ? 300.0f : 0.0f; });
        CHECK(across.deck_t == 0);
        return;
    }
    SUBCASE("a manual height stays set") {
        across.lift_from = across.lift_to = 1.25f;
        find_deck(roads, across, deck);
        CHECK(across.deck_t == 0);
        const auto made = draw(roads, across);
        REQUIRE(made.ok());
        CHECK(roads.node(made->first)->lift == doctest::Approx(1.25));
        CHECK(roads.node(made->last)->lift == doctest::Approx(1.25));
        return;
    }
    REQUIRE(roads.segments.size() == 3);
    const auto centre = node_near(roads, {0, 0}, 1);
    REQUIRE(roads.node(centre));
    CHECK(roads.node(centre)->lift == doctest::Approx(6));
    CHECK(segments_at(roads, centre).size() == 2);
    const Layout layout = lay_out(roads, across.ground);
    CHECK(layout.loose.empty());
    int levels = 0;
    for (const SegmentShape& shape : layout.segments) {
        const Vec2 at{-400, 0};
        const auto near = shape.line.nearest(at);
        if (near.distance < 1) {
            const bool upper = std::abs(shape.line.direction(near.s).x) > 0.9f;
            CHECK(height_at(shape, near.s, at, across.ground) == doctest::Approx(upper ? 300 : 0));
            ++levels;
        }
    }
    CHECK(levels == 2);
    REQUIRE_FALSE(layout.lanes.empty());
    for (const LaneRun& lane : layout.lanes) {
        if (!lane.segment) continue;
        const auto* shape = layout.shape(lane.segment);
        REQUIRE(shape);
        const bool upper = std::abs(shape->line.direction(0).x) > 0.9f;
        REQUIRE_FALSE(lane.points.empty());
        for (const Vec3 p : lane.points) CHECK(p.z == doctest::Approx(upper ? 300 : 0));
    }
}

TEST_CASE("roads: bridge tracing does not reuse an underpass node for a junction above it") {
    RoadNetwork roads;
    const auto under = test::stroke(roads, {0, 0}, {1600, 1600});
    test::stroke(roads, {0, -1500}, {0, 1500}, test::style(), 6);
    const auto across = test::stroke(roads, {-1500, 0}, {1500, 0}, test::style(), 6);
    REQUIRE(across.segments.size() == 2);
    const auto above = roads.segment(across.segments.front())->b;
    CHECK(above != under.first);
    CHECK(roads.node(above)->lift == doctest::Approx(6));
    CHECK(segments_at(roads, above).size() == 4);
    CHECK(segments_at(roads, under.first).size() == 1);
}

TEST_CASE("roads: a refused road leaves the network as it was") {
    RoadNetwork roads = test::cross();
    const RoadNetwork before = roads;
    Draw d;
    d.from = d.to = Snap{};
    d.from.point = {2000, 2000};
    d.to.point = {2010, 2000};
    d.curve = straight(d.from.point, d.to.point);
    d.style = test::style();
    CHECK_FALSE(draw(roads, d).ok());
    CHECK_FALSE(check(roads, d).empty());
    CHECK(roads == before);
}

TEST_CASE("roads: removing a road takes the nodes that nothing uses") {
    RoadNetwork roads;
    const auto id = test::stroke(roads, {0, 0}, {4000, 0}).segments.front();
    remove_segment(roads, id);
    CHECK(roads.empty());
}

TEST_CASE("roads: moving a node takes its roads along") {
    RoadNetwork roads = test::cross();
    const auto node = test::middle_node(roads);
    move_node(roads, node, {300, 200});
    CHECK(roads.node(node)->position == Vec2{300, 200});
    for (const auto id : segments_at(roads, node)) {
        const auto& s = *roads.segment(id);
        const Curve c = curve_of(roads, s);
        const Vec2 end = s.a == node ? c.at(0) : c.at(1);
        CHECK(std::hypot(end.x - 300, end.y - 200) < 1);
    }
}

TEST_CASE("roads: lanes go up and down by one and never vanish") {
    for (const int hand : {1, -1}) {
        CAPTURE(hand);
        Lanes lanes = test::style().lanes;
        if (hand < 0) mirror(lanes);
        const int ahead = count(lanes, LaneKind::Car, 1);
        REQUIRE(add_lane(lanes, 1, hand));
        CHECK(count(lanes, LaneKind::Car, 1) == ahead + 1);
        REQUIRE(remove_lane(lanes, 1, hand));
        CHECK(count(lanes, LaneKind::Car, 1) == ahead);
        for (int i = 0; i < 20; ++i) {
            remove_lane(lanes, 1, hand);
            remove_lane(lanes, -1, hand);
        }
        CHECK(count(lanes, LaneKind::Car, 0) >= 1);
        for (int i = 0; i < 100; ++i) add_lane(lanes, 1, hand);
        CHECK(lanes.size() <= kMaxLanes);
    }
}

TEST_CASE("roads: every strip of the toolbar goes on and off again") {
    for (const LaneKind kind : {LaneKind::Sidewalk, LaneKind::Verge, LaneKind::Parking, LaneKind::Bike, LaneKind::Bus,
                                LaneKind::Emergency, LaneKind::Shoulder, LaneKind::Median}) {
        CAPTURE(lane_name(kind));
        Lanes lanes = test::style().lanes;
        set_strip(lanes, kind, false, 1);
        CHECK_FALSE(has_strip(lanes, kind));
        const Lanes without = lanes;
        set_strip(lanes, kind, true, 1);
        CHECK(has_strip(lanes, kind));
        set_strip(lanes, kind, false, 1);
        CHECK(lanes == without);
    }
}

TEST_CASE("roads: one way and back keeps the number of lanes") {
    Lanes lanes = test::style().lanes;
    const int all = count(lanes, LaneKind::Car, 0);
    set_one_way(lanes, true, 1);
    CHECK(one_way(lanes));
    CHECK(count(lanes, LaneKind::Car, 1) == all);
    set_one_way(lanes, false, 1);
    CHECK_FALSE(one_way(lanes));
    CHECK(count(lanes, LaneKind::Car, 0) == all);
}

TEST_CASE("roads: keeping left and right again changes nothing") {
    RoadNetwork roads = test::cross();
    const RoadNetwork before = roads;
    set_left_hand(roads, true);
    CHECK(roads.left_hand);
    CHECK_FALSE(roads == before);
    set_left_hand(roads, false);
    CHECK(roads == before);
}

TEST_CASE("roads: a roundabout replaces the junction") {
    RoadNetwork roads = test::cross();
    RoadStyle ring = test::style();
    const auto made = roundabout(roads, {0, 0}, roundabout_radius(roads, {0, 0}, ring), ring);
    REQUIRE(made.ok());
    CHECK(made->segments.size() == 4); // one from road to road
    for (const auto id : made->segments) CHECK(one_way(roads.segment(id)->lanes));
    CHECK(node_near(roads, {0, 0}, 100) == 0);
    int threes = 0;
    for (const auto& n : roads.nodes) threes += segments_at(roads, n.id).size() == 3;
    CHECK(threes == 4);
    CHECK(lay_out(roads, test::flat).problems.empty());
}

TEST_CASE("roads: a roundabout over the end of a road leaves nothing inside") {
    const float radius = 20 * kMetre;
    for (float past = -4; past <= 8; past += 1) { // metres the road ends past the ring
        CAPTURE(past);
        RoadNetwork roads;
        Draw road;
        road.style = test::style();
        road.from.point = {-80 * kMetre, 0}, road.to.point = {radius + past * kMetre, 0};
        road.curve = straight(road.from.point, road.to.point);
        REQUIRE(draw(roads, road).ok());
        const auto made = roundabout(roads, {0, 0}, radius, test::style());
        REQUIRE(made.ok());
        for (const auto& s : roads.segments) {
            CHECK(distance(curve_of(roads, s).at(0.5f), {0, 0}) > radius * 0.9f);
        }
        CHECK(lay_out(roads, test::flat).problems.empty());
    }
}

TEST_CASE("roads: a roundabout of the least size has room for every preset") {
    for (const auto& group : presets()) {
        for (const auto& p : group.presets) {
            CAPTURE(p.id);
            for (const bool left : {false, true}) {
                RoadNetwork roads = test::cross(RoadStyle::of(p, 1), 8000);
                set_left_hand(roads, left);
                const RoadStyle style = RoadStyle::of(p, hand_of(left));
                const auto made = roundabout(roads, {0, 0}, roundabout_radius(roads, {0, 0}, style), style);
                REQUIRE_MESSAGE(made.ok(), (made ? std::string{} : made.error().message));
                const Layout layout = lay_out(roads, test::flat);
                for (const auto& problem : layout.problems) MESSAGE(p.id << ": " << problem.text);
                CHECK(layout.problems.empty());
            }
        }
    }
}

TEST_CASE("roads: every preset can be drawn and crossed") {
    for (const auto& group : presets()) {
        for (const auto& p : group.presets) {
            CAPTURE(p.id);
            const RoadNetwork roads = test::cross(RoadStyle::of(p, 1), 8000);
            const Layout layout = lay_out(roads, test::flat);
            CHECK(layout.segments.size() == 4);
            for (const auto& problem : layout.problems) MESSAGE(p.id << ": " << problem.text);
            CHECK(layout.problems.empty());
        }
    }
}

TEST_CASE("roads: a point anywhere on a road holds to it, not only near its middle") {
    RoadNetwork roads;
    test::stroke(roads, {-3000, 0}, {3000, 0}, test::style("street"));
    const float lane = Section::of(roads.segments.front().lanes).kerb_right - 20;
    SnapOptions close;
    close.reach = 20;
    for (const float side : {lane, -lane}) {
        const Snap s = snap(roads, {500, side}, close);
        CHECK(s.kind == Snap::Kind::Segment);
        CHECK(s.point.x == doctest::Approx(500).epsilon(0.01));
        CHECK(std::abs(s.point.y) < 1);
    }
    CHECK(snap(roads, {500, 2000}, close).kind == Snap::Kind::Free);
    CHECK(snap(roads, {2900, lane}, close).kind == Snap::Kind::Node); // close to its end
    // Drawn from a lane it is a junction.
    Draw d;
    d.from = snap(roads, {500, lane}, close);
    d.to = snap(roads, {500, 3000}, close);
    d.curve = straight(d.from.point, d.to.point);
    d.style = test::style("street");
    REQUIRE(draw(roads, d).ok());
    CHECK(segments_at(roads, node_near(roads, {500, 0}, 50)).size() == 3);
    CHECK(lay_out(roads, test::flat).loose.empty());
    // What starts on a road gets away from it at a low angle.
    CHECK(snap(roads, {1500, lane}, close, Vec2{500, 0}).kind != Snap::Kind::Segment);
}

TEST_CASE("roads: roads that only lie on each other are found and joined") {
    const RoadStyle with = test::style("street");
    const auto add = [&](RoadNetwork& r, Vec2 a, Vec2 b, float lift = 0) {
        const auto na = add_node(r, a, lift), nb = add_node(r, b, lift);
        return add_segment(r, na, nb, straight(a, b), with);
    };
    SUBCASE("an end on a road") {
        RoadNetwork roads;
        add(roads, {-3000, 0}, {3000, 0});
        add(roads, {0, 60}, {0, 3000});
        const auto found = loose_places(roads);
        REQUIRE(found.size() == 1);
        CHECK(found.front().node != 0);
        const auto node = connect(roads, found.front());
        CHECK(segments_at(roads, node).size() == 3);
        CHECK(loose_places(roads).empty());
    }
    SUBCASE("two that cross") {
        RoadNetwork roads;
        add(roads, {-3000, 0}, {3000, 0});
        add(roads, {0, -3000}, {0, 3000});
        const auto found = loose_places(roads);
        REQUIRE(found.size() == 1);
        CHECK(found.front().node == 0);
        CHECK(segments_at(roads, connect(roads, found.front())).size() == 4);
        CHECK(loose_places(roads).empty());
    }
    SUBCASE("a bridge is none") {
        RoadNetwork roads;
        add(roads, {-3000, 0}, {3000, 0});
        add(roads, {0, -3000}, {0, 3000}, 6);
        CHECK(loose_places(roads).empty());
    }
}

TEST_CASE("roads: a smoothed node has one direction, and the curve no visible corners") {
    RoadNetwork roads;
    const RoadStyle with = test::style("street");
    const Vec2 p[]{{0, 0}, {2000, 0}, {3500, 1500}, {3500, 4000}};
    std::uint32_t n[4];
    for (int i = 0; i < 4; ++i) n[i] = add_node(roads, p[i]);
    for (int i = 0; i < 3; ++i) add_segment(roads, n[i], n[i + 1], straight(p[i], p[i + 1]), with);
    smooth_node(roads, n[1]);
    smooth_node(roads, n[2]);
    for (int i = 0; i < 2; ++i) {
        const Vec2 in = curve_of(roads, roads.segments[static_cast<std::size_t>(i)]).tangent(1);
        const Vec2 on = curve_of(roads, roads.segments[static_cast<std::size_t>(i) + 1]).tangent(0);
        CHECK(dot(in, on) > 0.9999f);
    }
    const Layout l = lay_out(roads, test::flat);
    CHECK(l.segments[0].end == doctest::Approx(l.segments[0].line.length())); // and is not cut back there
    CHECK(l.segments[1].start == doctest::Approx(0));
    for (const LaneRun& lane : l.lanes) {
        const auto& q = lane.line.points();
        for (std::size_t i = 1; i + 1 < q.size(); ++i) {
            CHECK(dot(unit(q[i] - q[i - 1]), unit(q[i + 1] - q[i])) > std::cos(0.105f)); // 6 degrees
        }
    }
    corner_node(roads, n[1]);
    CHECK(dot(curve_of(roads, roads.segments[0]).tangent(1), Vec2{1, 0}) > 0.9999f);
}

TEST_CASE("roads: what is drawn goes on from a road's end without the road snap") {
    RoadNetwork roads;
    test::stroke(roads, {0, 0}, {3000, 0}, test::style("street"));
    SnapOptions off;
    off.roads = off.angle = off.guides = false;
    off.reach = 75;
    CHECK(snap(roads, {3040, 30}, off).kind == Snap::Kind::Node);
    CHECK(snap(roads, {2950, 100}, off).kind == Snap::Kind::Node); // on the road, close to its end
    CHECK(snap(roads, {1500, 10}, off).kind == Snap::Kind::Free);
    off.nodes = false;
    CHECK(snap(roads, {3040, 30}, off).kind == Snap::Kind::Free);
}

TEST_CASE("roads: two ends side by side are found and joined") {
    RoadNetwork roads;
    const auto add = [&](Vec2 a, Vec2 b) {
        const auto na = add_node(roads, a), nb = add_node(roads, b);
        add_segment(roads, na, nb, straight(a, b), test::style("street"));
    };
    add({0, 0}, {3000, 0});
    add({3040, 20}, {6000, 0});
    const auto found = loose_places(roads);
    REQUIRE(found.size() == 1);
    const auto node = connect(roads, found.front());
    CHECK(segments_at(roads, node).size() == 2);
    CHECK(roads.segments.size() == 2);
    CHECK(loose_places(roads).empty());
}

TEST_CASE("roads: a roundabout is as small as asked, on open ground and on a crossroads") {
    RoadStyle ring = test::style();
    ring.lanes.assign(1, model::RoadLane{});
    ring.lanes.front().direction = 1;
    ring.lanes.front().width = 3.75f;
    RoadNetwork open;
    CHECK(roundabout_radius(open, {0, 0}, ring) < 9 * kMetre);
    CHECK(roundabout(open, {0, 0}, 5 * kMetre, ring).ok());
    CHECK_FALSE(roundabout(open, {5000, 0}, 4 * kMetre, ring).ok());
    RoadStyle road = ring; // as painted: a lane each way, nothing drawn
    road.surface = model::RoadSurface::Hidden;
    road.lanes.push_back(road.lanes.front());
    road.lanes.front().direction = -1;
    ring.surface = model::RoadSurface::Hidden;
    for (const float radius : {5.0f, 6.5f, 8.0f, 10.0f}) {
        CAPTURE(radius);
        RoadNetwork roads = test::cross(road);
        const auto made = roundabout(roads, {0, 0}, radius * kMetre, ring);
        REQUIRE_MESSAGE(made.ok(), (made ? std::string{} : made.error().message));
        CHECK(made->segments.size() == 4);
        for (const auto id : made->segments) {
            CHECK(distance(curve_of(roads, *roads.segment(id)).at(0.5f), {0, 0}) == doctest::Approx(radius * kMetre).epsilon(0.02));
        }
        const Layout layout = lay_out(roads, test::flat);
        for (const auto& problem : layout.problems) MESSAGE(radius << ": " << problem.text);
        CHECK(layout.problems.empty());
    }
}

TEST_CASE("roads: the whole road goes to the next junctions") {
    RoadNetwork roads = test::cross();
    const auto id = segment_near(roads, {2000, 0}, 100)->segment;
    split(roads, id, 0.3f, true);
    split(roads, id, 0.5f, true);
    CHECK(whole_road(roads, id).size() == 3);
    CHECK(whole_road(roads, segment_near(roads, {0, 2000}, 100)->segment).size() == 1);
    CHECK(whole_road(roads, 999).empty());
}
