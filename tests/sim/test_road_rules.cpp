// Vehicles and people on a road network (road_rules.cpp, docs/sim.md "Road rules").
#include "../roads/road_test_maps.hpp"

#include "oe/model/map.hpp"
#include "oe/roads/expand.hpp"
#include "oe/sim/simulation.hpp"

#include <algorithm>
#include <cmath>
#include <set>

using namespace oe;
using namespace oe::sim;
using model::ApproachRule;
using model::JunctionControl;
namespace rt = oe::roads::test;

namespace {

model::Map map_of(const model::RoadNetwork& roads) {
    model::Map map;
    map.terrain = {129, 129, 128, {-8192, -8192}, std::vector<float>(129 * 129)};
    map.roads = roads;
    roads::expand(map);
    return map;
}

void car(model::Map& map, std::uint32_t id, Vec3 at, float heading) {
    model::MapObject o;
    o.kind = model::MapObjectKind::Vehicle;
    o.id = id;
    o.position = at;
    o.rotation = rotation_z(heading);
    o.bounds = {at - Vec3{110, 45, 0}, at + Vec3{110, 45, 150}};
    map.objects.push_back(o);
}

Vec3 position_of(const Simulation& sim, std::uint32_t id) {
    return sim.world().position(sim.world().slot(ObjectId{id}));
}

void open_ends(model::RoadNetwork& roads, float interval, bool people = false) {
    for (auto& n : roads.nodes) {
        if (roads::segments_at(roads, n.id).size() != 1) continue;
        n.gate.on = true;
        n.gate.interval = interval;
        n.gate.limit = 12;
        n.gate.cars = {{"car", 1}};
        if (people) {
            n.gate.people = {{"person", 1}};
            n.gate.people_interval = 6;
        }
    }
}

SimSetup with_traffic() {
    SimSetup setup;
    setup.traffic = true;
    setup.vehicle_sizes["car"] = {220, 90};
    return setup;
}

struct Flow {
    std::set<std::uint32_t> through; // vehicles that came out on the other side
    float fastest = 0;
    int overlaps = 0;
};

// Runs the map's own traffic and watches it at the junction in the middle.
Flow flow(Simulation& sim, float seconds) {
    Flow out;
    std::set<std::uint32_t> inside;
    for (int i = 0; i < static_cast<int>(seconds / sim.dt()); ++i) {
        sim.tick();
        std::vector<const Mover*> here;
        for (const auto& m : sim.world().movers()) {
            if (!m.vehicle_like()) continue;
            const Vec3 p = sim.world().position(m.slot);
            out.fastest = std::max(out.fastest, m.speed);
            const float d = std::hypot(p.x, p.y);
            if (d < 300) {
                inside.insert(m.id.value);
                here.push_back(&m);
            } else if (d > 1500 && inside.contains(m.id.value)) {
                out.through.insert(m.id.value);
            }
        }
        for (std::size_t a = 0; a < here.size(); ++a) {
            for (std::size_t b = a + 1; b < here.size(); ++b) {
                const Vec3 d = sim.world().position(here[a]->slot) - sim.world().position(here[b]->slot);
                out.overlaps += std::hypot(d.x, d.y) < 60;
            }
        }
    }
    return out;
}

} // namespace

TEST_CASE("road rules: traffic gets through a crossroads under every control") {
    for (const auto control : {JunctionControl::None, JunctionControl::RightHand, JunctionControl::Priority,
                               JunctionControl::AllWayStop, JunctionControl::Signals}) {
        for (const bool left : {false, true}) {
            CAPTURE(static_cast<int>(control));
            CAPTURE(left);
            auto roads = rt::cross(rt::style(), 6000);
            roads.node(rt::middle_node(roads))->control = control;
            roads::set_left_hand(roads, left);
            open_ends(roads, 8);
            Simulation sim(map_of(roads), with_traffic());
            const Flow f = flow(sim, 90);
            CHECK(f.through.size() >= 8);
            CHECK(f.overlaps == 0);
        }
    }
}

// Few enough for the junction: nobody waits so long that it has to be taken away.
TEST_CASE("road rules: ordinary traffic never gets stuck at a crossroads") {
    for (const auto control : {JunctionControl::Auto, JunctionControl::AllWayStop, JunctionControl::Signals}) {
        CAPTURE(static_cast<int>(control));
        auto roads = rt::cross(rt::style(), 3000);
        roads.node(rt::middle_node(roads))->control = control;
        open_ends(roads, 20);
        Simulation sim(map_of(roads), with_traffic());
        std::uint32_t stuck = 0, arrived = 0;
        for (int i = 0; i < static_cast<int>(180 / sim.dt()); ++i) {
            sim.tick();
            stuck += sim.stats().traffic_stuck;
            arrived += sim.stats().traffic_arrived;
        }
        CHECK(stuck == 0);
        CHECK(arrived >= 20);
    }
}

TEST_CASE("road rules: ordinary traffic keeps to the limit") {
    auto style = rt::style();
    style.speed = 30;
    auto roads = rt::cross(style, 6000);
    open_ends(roads, 6);
    Simulation sim(map_of(roads), with_traffic());
    const Flow f = flow(sim, 40);
    CHECK(f.fastest > 100);
    CHECK(f.fastest <= 30 * model::kRoadUnitsPerKmh * 1.05f);
}

// 50 km/h on the ground, though the prototypes' own top speeds are slower than that.
TEST_CASE("road rules: ordinary traffic reaches the limit") {
    model::RoadNetwork roads;
    rt::stroke(roads, {-7000, 0}, {7000, 0});
    roads.segments.front().speed = 50;
    open_ends(roads, 6);
    Simulation sim(map_of(roads), with_traffic());
    float fastest = 0;
    for (int i = 0; i < static_cast<int>(30 / sim.dt()); ++i) {
        sim.tick();
        for (const auto& m : sim.world().movers()) fastest = std::max(fastest, m.speed);
    }
    CHECK(fastest > 48 / 3.6f * 50);
    CHECK(fastest < 53 / 3.6f * 50);
}

TEST_CASE("road rules: an ordered vehicle drives round the block, not up a one-way street") {
    auto single = rt::style();
    roads::set_one_way(single.lanes, true, 1);
    model::RoadNetwork roads;
    rt::stroke(roads, {-2000, 0}, {2000, 0}, single); // eastwards only
    rt::stroke(roads, {-2000, 0}, {-2000, 2000});
    rt::stroke(roads, {-2000, 2000}, {2000, 2000});
    rt::stroke(roads, {2000, 2000}, {2000, 0});
    for (const bool west : {false, true}) {
        CAPTURE(west);
        auto map = map_of(roads);
        car(map, 7, {west ? 2000.0f : -2000.0f, 900, 0}, -1.5707963f);
        Simulation sim(map, SimSetup{});
        sim.execute(cmd::MoveTo{ObjectId{7}, {west ? -2000.0f : 2000.0f, 900, 0}});
        sim.tick();
        for (int i = 0; i < 40 && sim.world().mover(ObjectId{7})->route.size() < 3; ++i) sim.tick();
        float lowest = 1e30f;
        for (const auto& p : sim.world().mover(ObjectId{7})->route) lowest = std::min(lowest, p.position.y);
        CHECK((west ? lowest > 500 : lowest < 100));
    }
}

TEST_CASE("road rules: vehicles keep left where the map says so") {
    for (const bool left : {false, true}) {
        CAPTURE(left);
        model::RoadNetwork roads;
        rt::stroke(roads, {-6000, 0}, {6000, 0});
        roads::set_left_hand(roads, left);
        auto map = map_of(roads);
        car(map, 7, {-4000, left ? 80.0f : -80.0f, 0}, 0);
        Simulation sim(map, SimSetup{});
        sim.execute(cmd::MoveTo{ObjectId{7}, {4000, 0, 0}});
        float side = 0;
        int seen = 0;
        for (int i = 0; i < 400; ++i) {
            sim.tick();
            const Vec3 p = position_of(sim, 7);
            if (std::abs(p.x) < 1500) {
                side += p.y;
                ++seen;
            }
        }
        REQUIRE(seen > 0);
        side /= static_cast<float>(seen);
        CHECK((left ? side > 40 : side < -40));
    }
}

TEST_CASE("road rules: vehicles stop for people on a crossing") {
    auto roads = rt::cross(rt::style(), 6000);
    const auto node = rt::middle_node(roads);
    roads.node(node)->control = JunctionControl::RightHand;
    for (const auto id : roads::segments_at(roads, node)) roads::approach(roads, node, id).crossing = model::Choice::On;
    open_ends(roads, 6, true);
    auto map = map_of(roads);
    Simulation sim(map, with_traffic());
    REQUIRE(sim.road_crossings().size() == 4);
    int crossed = 0, hit = 0;
    std::set<std::uint32_t> through;
    for (int i = 0; i < 2400; ++i) {
        sim.tick();
        for (const auto& c : sim.road_crossings()) crossed += !c.people.empty();
        for (const auto& p : sim.world().movers()) {
            if (p.vehicle_like()) {
                if (std::hypot(position_of(sim, p.id.value).x, position_of(sim, p.id.value).y) < 200) through.insert(p.id.value);
                continue;
            }
            const Vec3 at = sim.world().position(p.slot);
            for (const auto& v : sim.world().movers()) {
                if (!v.vehicle_like() || v.speed < 100) continue;
                const Vec3 d = at - sim.world().position(v.slot);
                const float ahead = d.x * std::cos(v.heading) + d.y * std::sin(v.heading);
                const float beside = d.x * std::sin(v.heading) - d.y * std::cos(v.heading);
                hit += std::abs(ahead) < 100 && std::abs(beside) < 40;
            }
        }
    }
    CHECK(crossed > 0);
    CHECK(hit == 0);
    CHECK(through.size() >= 6);
}

// A slip road of one lane into the right lane of a one-way road.
TEST_CASE("road rules: traffic from a single lane merges and nobody gets stuck") {
    auto big = rt::style();
    model::RoadLane lane;
    lane.width = 3.5f;
    lane.direction = 1;
    big.lanes = {lane, lane, lane};
    model::RoadNetwork roads;
    rt::stroke(roads, {-7000, 0}, {7000, 0}, big);
    const auto layout = roads::lay_out(roads, rt::flat);
    const auto& shape = layout.segments.front();
    const auto to = roads::lane_place(roads, layout, shape.id, shape.line.length() * 0.5f, 175);
    REQUIRE(to);
    roads::LaneDraw d;
    d.to = to;
    d.points = {{{-6000, -3000}, 0}, {{-3000, -1200}, 0}, {to->point, 0}};
    d.style = big;
    const auto made = roads::draw(roads, d);
    REQUIRE_MESSAGE(made.ok(), (made ? std::string{} : made.error().message));
    open_ends(roads, 12);
    Simulation sim(map_of(roads), with_traffic());
    std::uint32_t stuck = 0, arrived = 0;
    std::set<std::uint32_t> joined, passed;
    for (int i = 0; i < static_cast<int>(180 / sim.dt()); ++i) {
        sim.tick();
        stuck += sim.stats().traffic_stuck;
        arrived += sim.stats().traffic_arrived;
        for (const auto& m : sim.world().movers()) {
            const Vec3 p = sim.world().position(m.slot);
            if (p.y < -900) joined.insert(m.id.value);
            if (p.x > 1500 && joined.contains(m.id.value)) passed.insert(m.id.value);
        }
    }
    CHECK(stuck == 0);
    CHECK(passed.size() >= 6);
    CHECK(arrived >= 14);
}
