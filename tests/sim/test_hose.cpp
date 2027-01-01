// What mods add to hoses: points, settings, collisions, pressure and loose hoses
// (docs/sim.md, "Hose shape, pressure and collisions").
#include "oe/sim/hose.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace oe;
using namespace oe::sim;

namespace {

SimSetup setup() {
    SimSetup s;
    s.vehicle_sizes["car.e4p"] = {600, 200};
    model::UnitPrototype hydrant;
    hydrant.hydrant = true;
    s.units["hydrant.e4p"] = hydrant;
    s.hoses.hose_length = 3000;
    return s;
}

// Whether the simulation took the command.
template <class C> bool tell(Simulation& sim, C command) {
    sim.take_rejection();
    sim.execute(std::move(command));
    return sim.take_rejection().empty();
}

cmd::HoseOrder order(HoseOperation op, std::uint32_t hose, int index = 0, Vec3 point = {}) {
    cmd::HoseOrder c;
    c.operation = op;
    c.hose = hose;
    c.index = index;
    c.point = point;
    return c;
}
cmd::HoseOrder named(HoseOperation op, std::uint32_t hose, int index, const char* name, float value) {
    auto c = order(op, hose, index);
    c.name = name;
    c.value = value;
    return c;
}

std::uint32_t loose(Simulation& sim, Vec3 from, Vec3 to, int points) {
    auto c = order(HoseOperation::Create, 0, 0, from);
    c.other = to;
    REQUIRE(tell(sim, c));
    const std::uint32_t id = sim.last_hose();
    for (int i = 1; i <= points; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(points + 1);
        REQUIRE(tell(sim, order(HoseOperation::AddPoint, id, 0, from + (to - from) * t)));
    }
    return id;
}

void run(Simulation& sim, float seconds) {
    for (int i = 0; i < static_cast<int>(seconds / sim.dt()); ++i) sim.tick();
}

// Whether the way of the hose passes through a box around the origin's x axis.
bool crosses(const Simulation& sim, const Hose& h, Vec3 centre, float half_x, float half_y) {
    std::vector<Vec3> way{*sim.hose_start(h)};
    way.insert(way.end(), h.path.begin(), h.path.end());
    way.push_back(*sim.hose_end(h));
    for (std::size_t i = 1; i < way.size(); ++i) {
        for (int k = 0; k <= 50; ++k) {
            const Vec3 p = way[i - 1] + (way[i] - way[i - 1]) * (static_cast<float>(k) / 50);
            if (std::abs(p.x - centre.x) < half_x && std::abs(p.y - centre.y) < half_y) return true;
        }
    }
    return false;
}

} // namespace

TEST_CASE("sim hose: a hidden stand-in feeds the inlet of its linked splitter") {
    auto settings = setup();
    auto& fixture = settings.units["manifold"];
    fixture.connectors = {{-6, -12, 9}, {-6, -36, 9}, {1, -24, 9}};
    auto& body = fixture.doors.emplace_back();
    body.position = {-12, -24, 3};
    body.front = {-1, 0, 0};
    bool attached = true;
    SUBCASE("a wheeled pump uses the script's position") {
        fixture.wheels = 4;
        attached = false;
    }
    SUBCASE("a portable splitter faces across the map") {}
    Simulation sim(settings);
    const auto source = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Object, "hydrant.e4p", "", {}, 0, kNoPlayer});
    const auto holder = sim.world().next_id();
    const Vec3 at{1000, 0, -8};
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "", at, kPi / 2, kNoPlayer});
    sim.execute(cmd::SetEquipment{holder, model::kEquipFireHose});
    sim.execute(cmd::ConnectHose{holder, source, -1});
    const auto target = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "manifold", "", {1000, 35, 0}, kPi / 2, kNoPlayer});
    sim.execute(cmd::SetUserData{holder, static_cast<int>(target.value)});
    REQUIRE(sim.hose_of(holder));
    CHECK(sim.hose_end(*sim.hose_of(holder)) == at); // visible, still in hand

    sim.execute(cmd::SetHidden{holder, true});
    sim.tick();
    Snapshot snap;
    sim.write_snapshot(snap);
    REQUIRE(snap.hoses.size() == 1);
    const auto& line = snap.hoses[0];
    CHECK_FALSE(line.in_hand);
    CHECK(line.holder == holder);
    CHECK(line.source == source);
    CHECK(line.to == sim.hose_of(holder)->laid_to);
    CHECK(sim.world().position(sim.world().slot(holder)) == at);
    if (attached) {
        CHECK(line.to.x == doctest::Approx(1024));
        CHECK(line.to.y == doctest::Approx(3));
        CHECK(line.to.z == doctest::Approx(3));
    } else {
        CHECK(line.to == at);
    }
    sim.execute(cmd::SetPosition{target, {1200, 35, 0}});
    CHECK(sim.hose_end(*sim.hose_of(holder)) == at); // no stretch to a distant object
    sim.execute(cmd::Remove{target});
    CHECK(sim.hose_end(*sim.hose_of(holder)) == at);
}

TEST_CASE("sim hose: scripts add, move, pin, smooth and resample points") {
    Simulation sim(setup());
    const auto id = loose(sim, {0, 0, 0}, {1000, 0, 0}, 4);
    const Hose& h = *sim.hose(id);
    REQUIRE(h.path.size() == 4);
    REQUIRE(h.segments.size() == 5);
    REQUIRE(tell(sim, order(HoseOperation::MovePoint, id, 1, {400, 300, 0})));
    CHECK(h.path[1].y == doctest::Approx(300));
    REQUIRE(tell(sim, order(HoseOperation::InsertPoint, id, 0, {100, 0, 0})));
    CHECK(h.path.size() == 5);
    auto pin = order(HoseOperation::Pin, id, 2);
    pin.flag = true;
    REQUIRE(tell(sim, pin));
    const float before = sim.hose_laid(h);
    auto smooth = order(HoseOperation::Smooth, id, 3);
    smooth.value = 0.5f;
    REQUIRE(tell(sim, smooth));
    CHECK(h.path[2].y == doctest::Approx(300)); // pinned
    CHECK(sim.hose_laid(h) < before + 1);
    auto resample = order(HoseOperation::Resample, id);
    resample.value = 50;
    REQUIRE(tell(sim, resample));
    CHECK(h.path.size() > 15);
    CHECK(h.segments.size() == h.path.size() + 1);
    CHECK(std::ranges::any_of(h.segments, &HoseSegment::pinned));
    CHECK_FALSE(tell(sim, order(HoseOperation::MovePoint, id, 500, {})));
    CHECK_FALSE(tell(sim, order(HoseOperation::AddPoint, 999, 0, {})));
    REQUIRE(tell(sim, order(HoseOperation::ClearPoints, id)));
    CHECK(h.path.empty());
    CHECK(h.segments.size() == 1);
    REQUIRE(tell(sim, order(HoseOperation::Remove, id)));
    CHECK(sim.hose(id) == nullptr);
}

TEST_CASE("sim hose: collisions lead it round a standing vehicle and back when it leaves") {
    Simulation sim(setup());
    const ObjectId car = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car.e4p", "", {1000, 20, 0}, 0, kNoPlayer});
    const auto id = loose(sim, {0, 0, 0}, {2000, 0, 0}, 7);
    run(sim, 1);
    const Hose& h = *sim.hose(id);
    CHECK(h.path.size() == 7); // off by default
    CHECK(crosses(sim, h, {1000, 20, 0}, 290, 90));
    REQUIRE(tell(sim, named(HoseOperation::Set, id, 0, "collide", 1)));
    run(sim, 1);
    CHECK_FALSE(crosses(sim, h, {1000, 20, 0}, 295, 95));
    CHECK(h.segments.size() == h.path.size() + 1);
    // At rest nothing changes any more.
    const auto version = h.version;
    run(sim, 2);
    CHECK(h.version == version);
    // One piece may go through.
    sim.execute(cmd::Remove{car});
    run(sim, 1);
    CHECK(h.version != version);
    CHECK(std::ranges::none_of(h.segments, &HoseSegment::corner));
}

TEST_CASE("sim hose: pressure runs along it, valves hold it back, and at rest it costs nothing") {
    Simulation sim(setup());
    const auto id = loose(sim, {0, 0, 0}, {6000, 0, 0}, 11);
    REQUIRE(tell(sim, named(HoseOperation::Set, id, 0, "pressure", 1)));
    REQUIRE(tell(sim, named(HoseOperation::Set, id, 0, "fill_speed", 1500)));
    const Hose& h = *sim.hose(id);
    run(sim, 1);
    CHECK(h.segments.front().fill == doctest::Approx(1));
    CHECK(h.segments.back().fill == doctest::Approx(0));
    CHECK_FALSE(h.charged);
    run(sim, 8);
    CHECK(h.charged);
    CHECK(h.segments.back().bar == doctest::Approx(8).epsilon(0.05));
    const auto version = h.version;
    run(sim, 2);
    CHECK(h.steady);
    CHECK(h.version == version);
    // A shut valve in the middle: full before it, empty behind it.
    REQUIRE(tell(sim, named(HoseOperation::SetSegment, id, 6, "valve", 0)));
    run(sim, 10);
    CHECK(h.segments[5].bar > 7);
    CHECK(h.segments[8].fill == doctest::Approx(0));
    CHECK_FALSE(h.charged);
    Snapshot snap;
    sim.write_snapshot(snap);
    REQUIRE(snap.hoses.size() == 1);
    REQUIRE(snap.hoses[0].segments.size() == h.segments.size());
    CHECK(snap.hoses[0].segments[2].round == 255);
    CHECK(snap.hoses[0].segments[9].round == 0);
    // Held by a script.
    REQUIRE(tell(sim, named(HoseOperation::SetSegment, id, 8, "pressure", 5)));
    run(sim, 6);
    CHECK(h.segments.back().bar == doctest::Approx(5).epsilon(0.05));
}

TEST_CASE("sim hose: a valve and a loss stay one when points come and go") {
    Simulation sim(setup());
    const auto id = loose(sim, {0, 0, 0}, {2000, 0, 0}, 1);
    const Hose& h = *sim.hose(id);
    const auto shut = [&] {
        return std::count_if(h.segments.begin(), h.segments.end(), [](const HoseSegment& s) { return s.valve < 1; });
    };
    const auto loss = [&] {
        float sum = 0;
        for (const HoseSegment& s : h.segments) sum += s.loss;
        return sum;
    };
    REQUIRE(tell(sim, named(HoseOperation::SetSegment, id, 0, "valve", 0)));
    REQUIRE(tell(sim, named(HoseOperation::SetSegment, id, 0, "loss", 2)));
    auto resample = order(HoseOperation::Resample, id);
    resample.value = 80;
    REQUIRE(tell(sim, resample));
    REQUIRE(h.segments.size() > 20);
    CHECK(shut() == 1);
    CHECK(h.segments.front().valve == 0);
    CHECK(loss() == doctest::Approx(2));
    REQUIRE(tell(sim, order(HoseOperation::ClearPoints, id)));
    REQUIRE(h.segments.size() == 1);
    CHECK(h.segments.front().valve == 0);
    CHECK(loss() == doctest::Approx(2));
    REQUIRE(tell(sim, order(HoseOperation::AddPoint, id, 0, {1000, 300, 0})));
    CHECK(shut() == 1);
    CHECK(h.segments.front().valve == 0);
    CHECK(loss() == doctest::Approx(2));
}

TEST_CASE("sim hose: settings of one hose and one piece are checked and can be reset") {
    Simulation sim(setup());
    const auto id = loose(sim, {0, 0, 0}, {1000, 0, 0}, 3);
    const Hose& h = *sim.hose(id);
    REQUIRE(tell(sim, named(HoseOperation::Set, id, 0, "tube_sides", 16)));
    CHECK(h.tuning.tube_sides == 16);
    run(sim, 0.2f);
    CHECK(h.look.sides == 16);
    CHECK_FALSE(tell(sim, named(HoseOperation::Set, id, 0, "tube_sides", 1000)));
    CHECK_FALSE(tell(sim, named(HoseOperation::Set, id, 0, "nonsense", 1)));
    REQUIRE(tell(sim, cmd::SetRule{"hose.draw_spacing", 10}));
    run(sim, 0.2f);
    CHECK(h.look.spacing == doctest::Approx(10));
    CHECK(h.look.sides == 16); // its own stays
    REQUIRE(tell(sim, named(HoseOperation::Reset, id, 0, "", 0)));
    CHECK(h.tuning.tube_sides == 8);
    REQUIRE(tell(sim, named(HoseOperation::SetSegment, id, 1, "roundness", 0.2f)));
    REQUIRE(tell(sim, named(HoseOperation::SetSegment, id, 1, "color", 0xff0000)));
    CHECK_FALSE(tell(sim, named(HoseOperation::SetSegment, id, 1, "roundness", 2)));
    CHECK_FALSE(tell(sim, named(HoseOperation::SetSegment, id, 9, "roundness", 1)));
    run(sim, 0.2f);
    REQUIRE(h.looks.size() == 4);
    CHECK(h.looks[1].color == 0xff0000);
    REQUIRE(tell(sim, order(HoseOperation::ResetSegment, id, -1)));
    run(sim, 0.2f);
    CHECK(h.looks.empty());
}

TEST_CASE("sim hose: a loose hose follows the objects it is fixed to and goes with them") {
    Simulation sim(setup());
    const ObjectId car = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car.e4p", "", {500, 0, 0}, 0, kNoPlayer});
    const auto id = loose(sim, {0, 0, 0}, {1000, 0, 0}, 0);
    auto fix = order(HoseOperation::Anchor, id, 1, {0, 50, 0});
    fix.object = car;
    REQUIRE(tell(sim, fix));
    REQUIRE(sim.hose_end(*sim.hose(id)));
    CHECK(sim.hose_end(*sim.hose(id))->y == doctest::Approx(50));
    sim.execute(cmd::Remove{car});
    run(sim, 0.5f);
    CHECK(sim.hose(id) == nullptr);
}

TEST_CASE("sim hose: snapshots share the list while no hose changes") {
    Simulation sim(setup());
    loose(sim, {0, 0, 0}, {1000, 0, 0}, 3);
    const auto second = loose(sim, {0, 500, 0}, {1000, 500, 0}, 3);
    run(sim, 0.5f);
    Snapshot a, b, c;
    sim.write_snapshot(a);
    run(sim, 0.5f);
    sim.write_snapshot(b);
    REQUIRE(a.hoses.size() == 2);
    CHECK(&a.hoses.front() == &b.hoses.front());
    sim.execute(order(HoseOperation::MovePoint, second, 0, {250, 700, 0}));
    run(sim, 0.2f);
    sim.write_snapshot(c);
    CHECK(c.hoses[1].path[0].y == doctest::Approx(700));
    CHECK(c.hoses[1].version != a.hoses[1].version);
    CHECK(a.hoses[1].path[0].y == doctest::Approx(500));
    CHECK(c.hoses[0] == a.hoses[0]);
}

TEST_CASE("sim hose: water rushing in straightens the hose and then lets it rest") {
    SimSetup s = setup();
    s.hoses.line.pressure = true;
    s.hoses.line.fill_speed = 1000;
    s.hoses.line.source_bar = 0; // dry until later
    const auto bays = [&](bool surge, float straighten) {
        s.hoses.line.surge = surge;
        s.hoses.line.surge_straighten = straighten;
        auto sim = std::make_unique<Simulation>(s);
        const auto id = loose(*sim, {0, 0, 0}, {900, 0, 0}, 0);
        for (int i = 1; i <= 8; ++i) {
            const float y = i % 2 ? 150.0f : -150.0f;
            REQUIRE(tell(*sim, order(HoseOperation::AddPoint, id, 0, {100.0f * static_cast<float>(i), y, 0})));
        }
        auto even = order(HoseOperation::Resample, id);
        even.value = 60;
        REQUIRE(tell(*sim, even));
        run(*sim, 0.5f);
        return sim;
    };
    const auto length = [](const Simulation& sim) { return sim.hose_laid(sim.hoses().front()); };
    // Sum of the turns at the points: large for tight bends.
    const auto bend = [](const Simulation& sim) {
        const auto& p = sim.hoses().front().path;
        double sum = 0;
        for (std::size_t i = 1; i + 1 < p.size(); ++i) {
            const Vec3 a = p[i] - p[i - 1], b = p[i + 1] - p[i];
            const double turn = std::atan2(a.x * b.y - a.y * b.x, a.x * b.x + a.y * b.y);
            sum += turn * turn;
        }
        return sum;
    };
    auto calm = bays(false, 0.5f), wild = bays(true, 0.5f), stiff = bays(true, 0);
    const float laid = length(*wild);
    const double tight = bend(*wild);
    for (auto* sim : {calm.get(), wild.get(), stiff.get()}) {
        REQUIRE(tell(*sim, cmd::SetRule{"hose.source_bar", 8}));
    }
    run(*wild, 0.5f);
    const Hose& h = wild->hoses().front();
    CHECK(h.surging);
    REQUIRE_FALSE(h.looks.empty());
    CHECK(h.looks.front().sway > 0);
    CHECK(h.looks.back().sway == 0); // the water is not there yet
    for (auto* sim : {calm.get(), wild.get(), stiff.get()}) run(*sim, 8);
    CHECK(h.charged);
    CHECK_FALSE(h.surging);
    CHECK(h.steady);
    CHECK(bend(*wild) < tight * 0.5);
    CHECK(length(*wild) < laid * 0.8f); // the slack is taken up, but not all of it
    CHECK(length(*wild) > 950);
    CHECK(std::ranges::all_of(h.looks, [](const HoseSegmentLook& l) { return l.sway == 0; }));
    CHECK(bend(*calm) == doctest::Approx(tight));
    CHECK(bend(*stiff) == doctest::Approx(tight));
    const auto version = h.version;
    run(*wild, 1);
    CHECK(h.version == version);
}
