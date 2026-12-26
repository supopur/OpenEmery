#include "oe/sim/water.hpp"
#include <doctest/doctest.h>
#include <cmath>

using namespace oe::sim;
namespace {
constexpr ObjectId a{1}, b{2}, c{3}, x{4}, y{5};
struct Circuit {
    WaterNetwork network;
    std::map<ObjectId, WaterTank> tanks;
    void add(ObjectId id, float capacity, SupplyType type = SupplyType::Pump) {
        auto& t = tanks[id];
        t.vehicle = id;
        t.capacity = t.litres = capacity;
        t.pressure = 10;
        t.rated_flow = 2000;
        network.nodes[id].type = type;
        network.nodes[id].enabled = true;
    }
    void open(ObjectId source, ObjectId holder, float rate, float mix = 0) {
        auto& s = network.streams[holder];
        s.source = source;
        s.mixture = mix;
        s.demand.diameter = .042f;
        s.demand.nozzle = {rate, 6, 0, false};
    }
    void tick(float seconds = 1) { network.solve(tanks, seconds); }
};
} // namespace

TEST_CASE("water supply limits intake to real demand and rejects recirculation") {
    Circuit f;
    f.add(a, 100);
    f.add(b, 100);
    f.add(c, 0, SupplyType::Distributor);
    REQUIRE(f.network.link(a, b, 400));
    REQUIRE(f.network.link(b, c, 400));
    CHECK_FALSE(f.network.link(c, a, 400));
    CHECK(f.network.link(a, b, 400));
    CHECK(f.network.nodes[b].inputs.size() == 1);
    f.open(c, x, 180);
    f.tick();
    CHECK(f.tanks[a].litres == doctest::Approx(97));
    CHECK(f.tanks[b].litres == 100);
    CHECK(f.tanks[b].flow == doctest::Approx(180));
    f.network.unlink(c, b);
    f.tick();
    CHECK(f.tanks[a].litres == doctest::Approx(97));
    CHECK(f.network.streams[x].demand.delivered == 0);
    f.network.remove(b);
    f.tick();
    CHECK(f.network.nodes.size() == 2);
}

TEST_CASE("water supply splits the last litre across two outlets and cannot draw twice") {
    Circuit f;
    f.add(a, 1);
    f.add(b, 0, SupplyType::Distributor);
    f.add(c, 0, SupplyType::Distributor);
    REQUIRE(f.network.link(a, b, 400));
    REQUIRE(f.network.link(a, c, 400));
    f.open(b, x, 235);
    f.open(c, y, 235);
    f.tick();
    CHECK(f.tanks[a].litres == 0);
    CHECK(f.tanks[b].flow == doctest::Approx(30));
    CHECK(f.tanks[c].flow == doctest::Approx(30));
    f.tick();
    CHECK(f.tanks[b].flow == 0);
    CHECK(f.tanks[c].flow == 0);
}

TEST_CASE("water supply uses external feeds, elevation and pressure losses") {
    Circuit f;
    f.add(a, 0, SupplyType::External);
    f.add(b, 100);
    f.tanks[b].litres = 0;
    REQUIRE(f.network.link(a, b, 1800));
    f.open(b, x, 600);
    f.tick();
    CHECK(f.tanks[b].litres == doctest::Approx(20));
    f.network.nodes[b].inputs[0].rise = 200;
    f.network.streams[x].demand.length = 250;
    f.tick();
    CHECK(f.network.nodes[b].intake == 0);
    CHECK(f.tanks[b].flow > 0);
    CHECK(f.tanks[b].flow < 600);
    CHECK(f.network.streams[x].demand.pressure < 6);
    f.network.nodes[b].enabled = false;
    f.tick();
    CHECK(f.tanks[b].flow == 0);
}

TEST_CASE("foam exhaustion scales just the foam discharges and keeps fractional litres") {
    Circuit f;
    f.add(a, 10000);
    f.tanks[a].foam_capacity = f.tanks[a].foam = 0.1f;
    f.open(a, x, 120, .1f);
    f.open(a, y, 60);
    f.tick();
    // 120 L of solution per minute, 6 of them concentrate from the foam tank.
    CHECK(std::abs(f.tanks[a].litres - 9998.1f) < .001f);
    CHECK(f.tanks[a].foam == doctest::Approx(0));
    CHECK(f.network.streams[x].demand.delivered == doctest::Approx(60));
    f.tick();
    CHECK(f.tanks[a].flow == doctest::Approx(60));
    for (int i = 0; i < 1200; ++i)
        f.tick(.05f);
    CHECK(std::abs(f.tanks[a].litres - 9937.1f) < .001f);
}

TEST_CASE("water supply includes independent pumps registered after startup") {
    Circuit f;
    f.add(a, 200);
    f.tick();
    f.add(b, 200);
    f.open(b, x, 120);
    f.tick();
    CHECK(f.network.nodes[b].charged);
    CHECK(f.tanks[b].litres == doctest::Approx(198));
    CHECK(f.tanks[a].litres == 200);
}
