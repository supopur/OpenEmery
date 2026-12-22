// Gliding and parking (docs/sim.md "Gliding and parking"): MoveToPoint glides a unit into the
// place and rotation of a marker, Simulation::nearest_free_place finds where it may stand.
// What KH's Ctrl+right-click parking does with them: drive to the marker as far as the way
// goes, glide the rest, then move to the nearest free place facing the marker's way.
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"
#include "sim_test_maps.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>

using namespace oe;
using namespace oe::sim;

namespace {

model::UnitPrototype unit_of(model::MoverClass cls, bool collision = true) {
    model::UnitPrototype u;
    u.mover_class = cls;
    u.passengers = 2;
    u.collision = collision;
    return u;
}

// A 300 x 120 ambulance, a truck of the same size, and a marker of that size that collides
// with nothing (as KH's pos_maker.e4p, Collision = 0).
SimSetup parking_setup() {
    SimSetup s;
    s.units["rtw.e4p"] = unit_of(model::MoverClass::Truck);
    s.units["truck.e4p"] = unit_of(model::MoverClass::Truck);
    s.units["maker.e4p"] = unit_of(model::MoverClass::Car, false);
    for (const char* p : {"rtw.e4p", "truck.e4p", "maker.e4p"}) {
        s.vehicle_sizes[p] = {300, 120};
    }
    return s;
}

ObjectId spawn(Simulation& sim, ObjectKind kind, const char* proto, const char* name, Vec3 at, float heading = 0) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, proto, name, at, heading, kNoPlayer});
    return id;
}

Vec3 pos(const Simulation& sim, ObjectId id) {
    return sim.world().position(sim.world().slot(id));
}

float heading(const Simulation& sim, ObjectId id) {
    return sim.world().mover(id)->heading;
}

// What the glide looked like: the largest step and turn of one tick while it ran.
struct Glide {
    float max_step = 0, max_turn = 0;
    bool done = false;
};

Glide run_park(Simulation& sim, ObjectId unit, float seconds) {
    Glide g;
    const auto ticks = static_cast<int>(seconds / sim.dt());
    for (int i = 0; i < ticks; ++i) {
        const Mover* m = sim.world().mover(unit);
        const bool gliding = !m->actions.empty() && m->actions.front().type == Action::Type::MoveToPoint;
        const Vec3 before = pos(sim, unit);
        const float h = heading(sim, unit);
        sim.tick();
        if (gliding) {
            const Vec3 d = pos(sim, unit) - before;
            g.max_step = std::max(g.max_step, std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z));
            g.max_turn = std::max(g.max_turn, std::abs(wrap_angle(heading(sim, unit) - h)));
        }
        if (sim.world().mover(unit)->actions.empty()) {
            g.done = true;
            break;
        }
    }
    return g;
}

// KH's parking without its scripts: drive to the marker, then glide into its place and
// rotation (command_frei: PushActionMove, then PushActionMoveToPoint to the marker).
void order_park(Simulation& sim, ObjectId unit, ObjectId marker, float glide_speed) {
    sim.execute(cmd::MoveTo{unit, pos(sim, marker), ActionInsert::NewList});
    sim.execute(cmd::MoveToPoint{unit, marker, glide_speed, ActionInsert::Append});
}

bool overlaps_xy(Vec3 a, float ha, Vec3 b, float hb, float half_len_a, float half_len_b) {
    // Two boxes facing along X: overlap on both axes.
    return std::abs(a.x - b.x) < half_len_a + half_len_b && std::abs(a.y - b.y) < ha + hb;
}

} // namespace

TEST_CASE("parking: a vehicle parks at an off-road spot facing the marked way") {
    auto map = test::flat_map();
    test::add_street(map, {{-1800, -1000, 0}, {1800, -1000, 0}}, 150, "street");
    Simulation sim(map, parking_setup());
    const ObjectId rtw = spawn(sim, ObjectKind::Vehicle, "rtw.e4p", "rtw", {-1500, -1000, 0});
    // 600 units off the street, facing north-west.
    const Vec3 spot{1200, -400, 0};
    const float marked = 2.0f;
    const ObjectId marker = spawn(sim, ObjectKind::Vehicle, "maker.e4p", "maker_1", spot, marked);

    // Slow, as KH glides the last metres (0.3 m/s): the rotation still takes its time.
    order_park(sim, rtw, marker, 18.75f);
    const Glide g = run_park(sim, rtw, 120);
    REQUIRE(g.done);
    CHECK(distance_xy(pos(sim, rtw), spot) < 0.5f);
    CHECK(std::abs(wrap_angle(heading(sim, rtw) - marked)) < 0.01f);
    const Mat3& r = sim.world().rotation(sim.world().slot(rtw));
    CHECK(r.m[0][0] == doctest::Approx(std::cos(marked)).epsilon(0.001));
    CHECK(r.m[1][0] == doctest::Approx(std::sin(marked)).epsilon(0.001));
    CHECK((sim.world().flags(sim.world().slot(rtw)) & kUpright) != 0);
    // A glide, not a jump: at most the glide's speed a tick, and at most half a turn a second.
    CHECK(g.max_step <= 18.75f * sim.dt() + 0.01f);
    CHECK(g.max_turn <= kPi * sim.dt() + 0.001f);
    CHECK(sim.world().mover(rtw)->speed == 0);
    // The spot is free: the parking check leaves it there.
    CHECK(sim.place_free(rtw, spot, marked));
    const auto settled = sim.nearest_free_place(rtw, spot, marked, 500);
    REQUIRE(settled);
    CHECK(distance_xy(*settled, spot) < 0.01f);
}

TEST_CASE("parking: a glide cannot cross open water") {
    auto map = test::flat_map();
    // Water from y = 0 to y = 300 across the whole map, no bridge: no way to the north.
    test::set_area(map, 0, 128, 255, 146, 253);
    Simulation sim(map, parking_setup());
    const ObjectId rtw = spawn(sim, ObjectKind::Vehicle, "rtw.e4p", "rtw", {0, -800, 0}, kPi / 2);
    const Vec3 spot{200, 800, 0};
    const ObjectId marker = spawn(sim, ObjectKind::Vehicle, "maker.e4p", "maker_1", spot, 0);

    order_park(sim, rtw, marker, 600);
    const Glide g = run_park(sim, rtw, 30);
    REQUIRE(g.done);
    CHECK(pos(sim, rtw).y < 0);
    CHECK(g.max_step <= 600 * sim.dt() + 0.01f);
    CHECK(g.max_turn <= kPi * sim.dt() + 0.001f);
}

TEST_CASE("parking: a spot inside something ends at the nearest free place") {
    auto map = test::flat_map();
    // Water west of x = -1024.
    test::set_area(map, 0, 0, 63, 255, 253);
    // A house 400 x 200 around (1000, 1000).
    model::MapObject house;
    house.kind = model::MapObjectKind::House;
    house.id = 50;
    house.name = "house";
    house.position = {1000, 1000, 0};
    house.bounds = {{800, 900, 0}, {1200, 1100, 500}};
    map.objects.push_back(house);
    Simulation sim(map, parking_setup());
    const ObjectId rtw = spawn(sim, ObjectKind::Vehicle, "rtw.e4p", "rtw", {0, -1500, 0});
    const ObjectId truck = spawn(sim, ObjectKind::Vehicle, "truck.e4p", "truck", {0, 1000, 0});
    const ObjectId marker = spawn(sim, ObjectKind::Vehicle, "maker.e4p", "maker_1", {500, -500, 0});
    REQUIRE(sim.world().mover(truck));

    SUBCASE("inside a building") {
        const Vec3 in{1000, 1000, 0};
        CHECK_FALSE(sim.place_free(rtw, in, 0));
        const auto p = sim.nearest_free_place(rtw, in, 0, 500);
        REQUIRE(p);
        CHECK(sim.place_free(rtw, *p, 0));
        // Out past the house's long side (100 + 60 away), not round its end (200 + 150).
        CHECK_FALSE(overlaps_xy(*p, 60, {1000, 1000, 0}, 100, 150, 200));
        CHECK(distance_xy(*p, in) >= 160);
        CHECK(distance_xy(*p, in) <= 160 + 25 + 1);
    }
    SUBCASE("on top of another vehicle") {
        const Vec3 on{50, 1030, 0};
        CHECK_FALSE(sim.place_free(rtw, on, 0));
        const auto p = sim.nearest_free_place(rtw, on, 0, 500);
        REQUIRE(p);
        CHECK(sim.place_free(rtw, *p, 0));
        CHECK_FALSE(overlaps_xy(*p, 60, {0, 1000, 0}, 60, 150, 150));
        CHECK(distance_xy(*p, on) <= 90 + 25 + 1); // 90 north clears the truck
    }
    SUBCASE("half in the water") {
        const Vec3 wet{-1050, 0, 0};
        CHECK_FALSE(sim.place_free(rtw, wet, 0));
        const auto p = sim.nearest_free_place(rtw, wet, 0, 500);
        REQUIRE(p);
        CHECK(sim.place_free(rtw, *p, 0));
        CHECK(p->x > -1024 + 100); // the back of the ambulance on land too
        CHECK(sim.grid().passable(MoverClass::Truck, p->x - 135, p->y));
    }
    SUBCASE("a marker that collides with nothing is no obstacle") {
        const Vec3 at = pos(sim, marker);
        CHECK(sim.place_free(rtw, at, 0));
        const auto p = sim.nearest_free_place(rtw, at, 0, 500);
        REQUIRE(p);
        CHECK(distance_xy(*p, at) < 0.01f);
    }
    SUBCASE("no free place near enough") {
        CHECK_FALSE(sim.nearest_free_place(rtw, {1000, 1000, 0}, 0, 100));
    }
    SUBCASE("a high-speed glide cannot enter a house") {
        const ObjectId inside = spawn(sim, ObjectKind::Object, "", "maker_2", {1000, 1000, 0}, 0);
        sim.execute(cmd::MoveToPoint{rtw, inside, 2000, ActionInsert::NewList});
        REQUIRE(run_park(sim, rtw, 10).done);
        CHECK(pos(sim, rtw).y < 900);
        const auto p = sim.nearest_free_place(rtw, {1000, 1000, 0}, heading(sim, rtw), 500);
        REQUIRE(p);
        sim.execute(cmd::SetPosition{rtw, *p});
        CHECK(sim.place_free(rtw, pos(sim, rtw), heading(sim, rtw)));
    }
}

TEST_CASE("parking: only the game glides units, and a missing target ends the glide") {
    Simulation sim(parking_setup());
    const ObjectId rtw = spawn(sim, ObjectKind::Vehicle, "rtw.e4p", "rtw", {0, 0, 0});
    const ObjectId marker = spawn(sim, ObjectKind::Vehicle, "maker.e4p", "maker_1", {500, 0, 0});
    sim.submit(CommandMessage{PlayerId{1}, cmd::MoveToPoint{rtw, marker, 100}});
    sim.tick();
    CHECK(sim.world().mover(rtw)->actions.empty());
    CHECK(pos(sim, rtw).x == doctest::Approx(0));

    sim.execute(cmd::MoveToPoint{rtw, marker, 100});
    sim.tick();
    CHECK(pos(sim, rtw).x > 0);
    sim.execute(cmd::Remove{marker});
    sim.tick();
    CHECK(sim.world().mover(rtw)->actions.empty());
    CHECK(sim.world().mover(rtw)->speed == 0);

    // Speed 0: there at once.
    const ObjectId other = spawn(sim, ObjectKind::Object, "", "spot", {-300, 200, 0});
    sim.execute(cmd::MoveToPoint{rtw, other, 0});
    sim.tick();
    CHECK(distance_xy(pos(sim, rtw), {-300, 200, 0}) < 0.01f);
}

TEST_CASE("parking: an extreme search radius stops at the placement limit") {
    Simulation sim(test::flat_map(), parking_setup());
    const ObjectId rtw = spawn(sim, ObjectKind::Vehicle, "rtw.e4p", "rtw", {});
    CHECK_FALSE(sim.nearest_free_place(rtw, {10000, 0, 0}, 0, 1e30f));
}

TEST_CASE("parking: a one-tick glide cannot tunnel through a blocker") {
    Simulation sim(parking_setup());
    const auto car = spawn(sim, ObjectKind::Vehicle, "rtw.e4p", "car", {-1200, 0, 0});
    const auto marker = spawn(sim, ObjectKind::Vehicle, "maker.e4p", "goal", {1200, 0, 0});
    SUBCASE("vehicle") { spawn(sim, ObjectKind::Vehicle, "truck.e4p", "truck", {}); }
    SUBCASE("pedestrian") { spawn(sim, ObjectKind::Person, "pedestrian", "person", {}); }
    sim.execute(cmd::MoveToPoint{car, marker, 60000, ActionInsert::NewList});
    sim.tick();
    CHECK(pos(sim, car).x < -150);
    CHECK(sim.world().mover(car)->actions.empty());
}
